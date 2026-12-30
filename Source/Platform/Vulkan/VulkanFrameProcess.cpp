//
#include "VulkanFrameProcess.hpp"
#include "VulkanSwapchain.hpp"

#include <Shared/CommandOps.hpp>

#include <Recluse/Utility.hpp>
#include <functional>
#include <chrono>
#include <thread>

namespace Recluse {
namespace RenderApi {
namespace Vulkan {

VulkanFrameProcess::VulkanFrameProcess(VulkanDevice* device, const VulkanDevice::QueueIndices& queueIndices, const FrameProcess::Description& description)
    : m_maxFramesInFlight(description.maxFramesInFlight)
    , m_currentFrameIndex(0)
    , m_device(device)
    , m_workerPool(description.numCommandListJobThreads)
    , m_queueIndices(queueIndices)
{
    initialize();
}

void VulkanFrameProcess::beginFrame(const FrameDescription& frameDescription)
{
    uint frameIndex = incrementFrameIndex();
    VkDevice device = m_device->get();

    vkWaitForFences(device, 1, &m_frames[frameIndex].fence, true, UINT64_MAX);
    vkResetFences(device, 1, &m_frames[frameIndex].fence);

    Frame& frame = m_frames[frameIndex];
    frame.reset(device);

    if (frameDescription.swapchain)
    {
        VulkanSwapchain* swapchain = dynamic_cast<VulkanSwapchain*>(frameDescription.swapchain);
        swapchain->aquireNextFrameIndex(frame.frameSemaphore);
        m_swapchainRef = swapchain;
    }
}

void CommandPoolContext::reset(VkDevice device)
{
    R_ASSERT(device != VK_NULL_HANDLE);
    primary.reset(device);
    secondary.reset(device);
}

void ThreadContext::reset(VkDevice device)
{
    for (auto& poolIt : commandPools)
    {
        poolIt.second.reset(device);
    }

    for (auto& pool : descriptorPoolContext.dynamic)
    {
        pool.reset(device);
    }
}

void Frame::reset(VkDevice device)
{
    frameStream.baseAddress = frameMemory.get_base_address();
    frameStream.sizeBytes   = 0;

    frameMemory.clear();
    scratch.clear();
    globalContext.secondaryCommandBufferMap.clear();

    for (auto& it : threadContexts)
    {
        it.second.reset(device);
    }
}

FrameHandle VulkanFrameProcess::endFrame()
{
    uint frameIndex = currentFrameIndex();
    Frame& frame = m_frames[frameIndex];

    fillWaitSemaphores(frame, CommandQueueType_Graphics, nullptr, 0);

    if (m_swapchainRef)
    {
        fillSignalSemaphores(frame, CommandQueueType_Graphics, nullptr, 0);

        fillPresent(frame, m_swapchainRef);
    }

    FrameHandle handle = reinterpret_cast<FrameHandle>(&frame.frameStream);

    // Reset the swapchain link.
    m_swapchainRef = nullptr;

    // Wait for the thread pool to finish encoding all command lists.
    m_workerPool.waitIdle();

    return handle;
}

void VulkanFrameProcess::fillWaitSemaphores(Frame& frame, CommandQueueType type, VkSemaphore* semaphores, uint numSemaphores)
{
    UPtr addr = frame.frameStream.baseAddress;
    const UPtr endAddr = addr + frame.frameStream.sizeBytes;
    if (addr < endAddr)
    {
        // TODO: We should definitely make structures for these, as the pointer logic is atrocious.
        SequentialBufferReader reader(addr);
        VkFence* fence  = reader.consume<VkFence>(1, sizeof(SubmitType) + sizeof(uint) * 3 + sizeof(CommandQueueType) + sizeof(UPtr));;
        *fence          = frame.fence;

        if (m_swapchainRef)
        {
            uint* waitSemaphoreCount        = reinterpret_cast<uint*>(addr + sizeof(SubmitType) + sizeof(uint));
            const uint commandBufferCount   = *reinterpret_cast<uint*>(addr + sizeof(SubmitType));
            UPtr data                       = *reinterpret_cast<UPtr*>(addr + sizeof(SubmitType) + sizeof(uint) * 3 + sizeof(CommandQueueType));
            VkSemaphore* waitSemaphorePtr   = reinterpret_cast<VkSemaphore*>(data + sizeof(VkCommandBuffer) * commandBufferCount + 
                                                sizeof(VkPipelineStageFlags) * commandBufferCount);
            waitSemaphorePtr[*waitSemaphoreCount] = frame.frameSemaphore;
            *waitSemaphoreCount             += 1;
        }
    }
}

void VulkanFrameProcess::fillSignalSemaphores(Frame& frame, CommandQueueType type, VkSemaphore* semaphores, uint numSemaphores)
{
    UPtr addr = frame.frameStream.baseAddress;
    const UPtr endAddr = addr + frame.frameStream.sizeBytes;
    if (frame.frameStream.sizeBytes != 0)
    {
        while (addr < endAddr)
        {
            const uint sizeBytes = sizeof(SubmitType) + sizeof(uint) * 3 + sizeof(CommandQueueType) + sizeof(UPtr) + sizeof(VkFence) * kNumMaxSignalFences;
            if ((addr + sizeBytes) >= endAddr)
                break;
            addr += sizeBytes;
        }
        uint* numSignalSemaphores           = reinterpret_cast<uint*>(addr + sizeof(SubmitType) + sizeof(uint) * 2);
        const uint commandBufferCount       = *reinterpret_cast<uint*>(addr + sizeof(SubmitType));
        // TODO: We should definitely make structures for these, as the pointer logic is atrocious.
        UPtr data                           = *reinterpret_cast<UPtr*>(addr + sizeof(SubmitType) + sizeof(uint) * 3 + sizeof(CommandQueueType));
        VkSemaphore* waitSemaphorePtr       = reinterpret_cast<VkSemaphore*>(data + sizeof(VkCommandBuffer) * commandBufferCount + 
                                                sizeof(VkPipelineStageFlags) * commandBufferCount);
        VkSemaphore* signalSemaphorePtr     = reinterpret_cast<VkSemaphore*>(data + sizeof(VkCommandBuffer) * commandBufferCount + 
                                                sizeof(VkPipelineStageFlags) * commandBufferCount + sizeof(VkSemaphore) * kNumMaxWaitSemaphores);
        signalSemaphorePtr[*numSignalSemaphores] = m_swapchainRef->currentSignalSemaphore();
        *numSignalSemaphores                += 1;
    }
}

void VulkanFrameProcess::fillPresent(Frame& frame, VulkanSwapchain* swapchain)
{
    const uint submitSizeBytes      = sizeof(SubmitType) + sizeof(VkPresentInfoKHR);
    const uint scratchSizeBytes     = sizeof(VkSwapchainKHR) + sizeof(uint) + sizeof(VkSemaphore);

    PacketBuilder builder(frame.frameMemory.allocate(submitSizeBytes));
    builder.write<SubmitType>(SubmitType_Present);

    VkPresentInfoKHR* info  = builder.write<VkPresentInfoKHR>();

    PacketBuilder swapchainBuilder(frame.scratch.allocate(scratchSizeBytes));

    VkSwapchainKHR* swapchainOut    = swapchainBuilder.write<VkSwapchainKHR>(swapchain->get());
    uint* imageIndex                = swapchainBuilder.write<uint>(swapchain->currentImageIndex());
    VkSemaphore* semaphore          = swapchainBuilder.write<VkSemaphore>(swapchain->currentSignalSemaphore());

    info->sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    info->pImageIndices = imageIndex;
    info->swapchainCount = 1;
    info->pSwapchains = swapchainOut;
    info->pWaitSemaphores = semaphore;
    info->waitSemaphoreCount = 1;

    frame.frameStream.sizeBytes += submitSizeBytes;
}

ResultCode VulkanFrameProcess::onSubmitCommandLists(CommandQueueType type, CommandList** lists, uint numLists)
{
    if (numLists == 0) return RecluseResult_Ok;

    Frame& frame = m_frames[currentFrameIndex()];
    ResultCode result = RecluseResult_Ok;

    uint totalSecondaryCommandBufferCount = 0;
    for (uint i = 0; i < numLists; ++i)
    {
        totalSecondaryCommandBufferCount += lists[i]->getNumChunks();
    }

    struct Submittal {
        SubmitType          type;
        CommandQueueType    queueType;
        uint                numCommandLists;
        uint                numWaitSemaphores;
        uint                numSignalSemaphores;
        UPtr                data;
        VkFence             fence;
    };
    
    const uint submitBytes = sizeof(SubmitType) + sizeof(uint) * 3 + sizeof(CommandQueueType) + sizeof(UPtr) + sizeof(VkFence) * kNumMaxSignalFences;
    const uint scratchSizeBytes = sizeof(VkCommandBuffer) * numLists + 
        sizeof(VkPipelineStageFlags) * numLists +
        sizeof(VkSemaphore) * kNumMaxWaitSemaphores + sizeof(VkSemaphore) * kNumMaxSignalSemaphores;

    // scratch data allocation.

    PacketBuilder dataPacket(frame.scratch.allocate(scratchSizeBytes));
    UPtr startDataAddress = dataPacket.raw();

    auto func = [&] (Frame& frame, uint familyIndex, VkCommandBuffer* commandbufferOut, CommandStreamChunk chunk) -> void {
        ThreadContext& threadContext = frame.threadContexts[getCurrentThreadId()];
        CommandPoolContext& commandPoolContext = threadContext.commandPools[familyIndex];
        VkDevice device = m_device->get();
        VkCommandBuffer cmdBuffer = commandPoolContext.obtainCommandBuffer(device, chunk.type, chunk.instance);  

        VulkanCommandListEncoder encoder(device);
        StateTracker tracker = { frame.globalContext, cmdBuffer, commandPoolContext, 
            threadContext.descriptorPoolContext,
            m_device->getPipelineSystem(), m_device->getLayoutSystem() };
        encoder(chunk, tracker);

        if (commandbufferOut)
            *commandbufferOut = cmdBuffer;

        if (chunk.type == CommandType_Bundle)
        {                
            // If it is a bundle, we need to store the command buffer in the frame's secondary command buffer map.
            ScopedLock _lock(frame.globalContext.secondaryCommandBufferMutex);
            auto it = frame.globalContext.secondaryCommandBufferMap.find(chunk.id);
            if (it == frame.globalContext.secondaryCommandBufferMap.end())
            {
                frame.globalContext.secondaryCommandBufferMap[chunk.id] = cmdBuffer;
            }
        }  
    };

    for (uint i = 0; i < numLists ; ++i)
    {
        const CommandStreamChunk* chunks    = lists[i]->getChunks();
        const uint numChunks                = lists[i]->getNumChunks();

        // Submit each bundle chunk to the thread pool for encoding. This should be submitted first, as the primary command list
        // will be recording after all bundles are encoded.
        for (uint chunkIndex = 0; chunkIndex < numChunks; ++chunkIndex)
        {
            m_workerPool.submitTask(func, std::ref(frame), queryFamilyIndex(type), nullptr, chunks[chunkIndex]);
        }

        VkCommandBuffer* out = dataPacket.write<VkCommandBuffer>(nullptr);
        m_workerPool.submitTask(func, std::ref(frame), queryFamilyIndex(type), out, lists[i]->getPrimaryChunk());
    }

    for (uint i = 0; i < numLists; ++i)
    {
        const CommandStreamChunk& chunk = lists[i]->getPrimaryChunk();
        if (chunk.type == CommandType_Primary)
            dataPacket.write<VkPipelineStageFlags>(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    }

    PacketBuilder packet(frame.frameMemory.allocate(submitBytes));

    SubmitType* submitType          = packet.write(SubmitType_CommandBuffers);
    uint* submitNumCommandLists     = packet.write(numLists);
    uint* submitWaitSemaphores      = packet.write(0u);
    uint* submitSignalSemaphores    = packet.write(0u);
    CommandQueueType* queueType     = packet.write(type);
    UPtr* dataAddress               = packet.write<UPtr>(startDataAddress);
    VkFence* fence                  = packet.write<VkFence>(VK_NULL_HANDLE);

    frame.frameStream.sizeBytes += submitBytes;

    return result;
}

uint VulkanFrameProcess::queryFamilyIndex(CommandQueueType type)
{
    uint familyIndex = 0;
    switch (type)
    {
        case CommandQueueType_Copy:
            familyIndex = m_queueIndices.copy.familyIndex;
            break;
        case CommandQueueType_Compute:
            familyIndex = m_queueIndices.compute.familyIndex;
            break;
        case CommandQueueType_Graphics:
        default:
            familyIndex = m_queueIndices.graphics.familyIndex;
            break;
    };
    return familyIndex;
}

void VulkanFrameProcess::release()
{
    R_ASSERT(m_device);
    VkDevice device = m_device->get();

    m_workerPool.stop();

    for (uint i = 0; i < m_frames.size(); ++i)
    {
        Frame& frame = m_frames[i];
    
        if (frame.fence)
            vkDestroyFence(device, frame.fence, nullptr);
        frame.fence = nullptr;

        if (frame.frameSemaphore)
            vkDestroySemaphore(device, frame.frameSemaphore, nullptr);
        frame.frameSemaphore = nullptr;

        for (auto& it : frame.threadContexts)
        {
            it.second.release(device);
        }
    }
}

void CommandPoolContext::initialize(VkDevice device, uint familyIndex)
{
    primary.initialize(device, VK_COMMAND_BUFFER_LEVEL_PRIMARY, familyIndex);
    secondary.initialize(device, VK_COMMAND_BUFFER_LEVEL_SECONDARY, familyIndex);
}

void CommandPoolContext::CommandPool::initialize(VkDevice device, VkCommandBufferLevel level, uint familyIndex)
{
    VkCommandPoolCreateInfo commandPoolCi = { };
    commandPoolCi.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    commandPoolCi.queueFamilyIndex = familyIndex;
    commandPoolCi.flags = 0;
    VkResult result = vkCreateCommandPool(device, &commandPoolCi, nullptr, &pool[PoolType_Dynamic]);
    R_ASSERT(result == VK_SUCCESS);

    commandPoolCi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    result = vkCreateCommandPool(device, &commandPoolCi, nullptr, &pool[PoolType_Persistent]);

    this->level = level;
    R_ASSERT(result == VK_SUCCESS);

}

void CommandPoolContext::CommandPool::release(VkDevice device)
{
    if (!device) return;
    if (!commandbuffers.empty())
    {
        vkFreeCommandBuffers(device, pool[PoolType_Dynamic],
            commandbuffers.size(), commandbuffers.data());
    }

    if (!persistentCommandBuffers.empty())
    {
        persistentCommandBuffers.for_each([&](CommandList::Id id, VkCommandBuffer it) {
            vkFreeCommandBuffers(device, pool[PoolType_Persistent], 1, &it);
        });
        //for (auto& it : persistentCommandBuffers)
        //{
        //    vkFreeCommandBuffers(device, 
        //        pool[PoolType_Persistent], 1, &it.second);
        //}
    }

    for (uint i = 0; i < PoolType_Count; ++i)
        vkDestroyCommandPool(device, pool[i], nullptr);
}

void CommandPoolContext::release(VkDevice device)
{
    if (!device) return;
    primary.release(device);
    secondary.release(device);
}

void VulkanFrameProcess::initialize()
{
    if (!m_device) return;
    
    m_workerPool.start();

    m_frames.resize(m_maxFramesInFlight);
    
    VkDevice device = m_device->get();

    for (uint i = 0; i < m_frames.size(); ++i)
    {
        Frame& frame = m_frames[i];

        VkFenceCreateInfo fenceCi   = { };
        fenceCi.sType               = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        fenceCi.flags               = VK_FENCE_CREATE_SIGNALED_BIT;
        vkCreateFence(device, &fenceCi, nullptr, &frame.fence);

        VkSemaphoreCreateInfo semaphoreCi   = { };
        semaphoreCi.sType                   = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        vkCreateSemaphore(device, &semaphoreCi, nullptr, &frame.frameSemaphore);

        for (uint i = 0; i < m_workerPool.getWorkerCount(); ++i)
        {
            ThreadContext& threadContext = frame.threadContexts[m_workerPool.getWorkerId(i)];
            threadContext.initialize(device, m_queueIndices);
        }
    }
}

ResultCode VulkanFrameProcess::waitIdle()
{
    m_workerPool.waitIdle();
    VkDevice device = m_device->get();
    VkResult result = vkDeviceWaitIdle(device);
    R_ASSERT(result == VK_SUCCESS);
    return result == VK_SUCCESS ? RecluseResult_Ok : RecluseResult_Failed;
}

ResultCode VulkanFrameProcess::waitForFences(Fence* fences, uint numFences)
{
    return RecluseResult_NoImpl;
}

ResultCode VulkanFrameProcess::signalFences(Fence* fences, uint numFences)
{
    return RecluseResult_NoImpl;
}

VkCommandBuffer* CommandPoolContext::obtainCommandBuffers(VkDevice device, CommandType type, Instance instance, uint numBuffers)
{
    VkCommandBuffer* result = nullptr;
    if (type == CommandType_Primary)
    {
        if (instance == Instance_Dynamic)
        {
            result = primary.obtainCommandBuffers(device, numBuffers, 2);
        } 
    }
    else if (type == CommandType_Bundle)
    {
        if (instance == Instance_Dynamic)
        {
            result = secondary.obtainCommandBuffers(device, numBuffers, 2);
        }
    }
    return result;
}

VkCommandBuffer* CommandPoolContext::CommandPool::obtainCommandBuffers(VkDevice device, uint numRequested, uint numOverflowCount)
{
    VkResult result = VK_SUCCESS;
    if (numRequested == 0) return nullptr;

    if ((numRequested + currentCbIndex) >= commandbuffers.size())
    {
        commandbuffers.resize(commandbuffers.size() + numRequested + numOverflowCount);

        VkCommandBufferAllocateInfo info = { };
        info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        info.commandPool = pool[PoolType_Dynamic];
        info.commandBufferCount = numRequested + numOverflowCount; // Overflowing buffers also need to be allocated.
        info.level = level;

        result = vkAllocateCommandBuffers(device, &info, &commandbuffers[currentCbIndex]);
    }

    VkCommandBuffer* buffers = nullptr;

    if (result == VK_SUCCESS)
    {
        buffers = &commandbuffers[currentCbIndex];
        currentCbIndex += numRequested;
    }

    return buffers;
}

VkCommandBuffer CommandPoolContext::obtainCommandBuffer(VkDevice device, CommandType type, Instance instance)
{
    VkCommandBuffer cmdBuffer = nullptr;
    VkCommandBuffer* result = obtainCommandBuffers(device, type, instance, 1);
    if (result) 
        cmdBuffer = *result;
    return cmdBuffer;
}

VkCommandBuffer CommandPoolContext::CommandPool::obtainPersistentCommandBuffer(VkDevice device, CommandList::Id id)
{
    if (!persistentCommandBuffers.contains(id))
    {

        VkCommandBuffer buffer = VK_NULL_HANDLE;
        VkCommandBufferAllocateInfo allocateIf = { };
        allocateIf.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        allocateIf.commandPool = pool[PoolType_Persistent];
        allocateIf.level = level;
        allocateIf.pNext = nullptr;
        allocateIf.commandBufferCount = 1;
        
        VkResult result = vkAllocateCommandBuffers(device, &allocateIf, &buffer);
        R_ASSERT(result == VK_SUCCESS);
        persistentCommandBuffers.insert(id, std::move(buffer));
    }
    return persistentCommandBuffers.refer(id);
}

void CommandPoolContext::CommandPool::reset(VkDevice device)
{
    currentCbIndex = 0;

    VkResult result = vkResetCommandPool(device, pool[PoolType_Dynamic], VK_COMMAND_POOL_RESET_RELEASE_RESOURCES_BIT);
    R_ASSERT(result == VK_SUCCESS);
    persistentCommandBuffers.update_tick();

    persistentCommandBuffers.check(1, 10, [&](CommandList::Id id, VkCommandBuffer buffer) {
        R_VERBOSE("Vulkan", "Releasing persistent command buffer.");
        vkFreeCommandBuffers(device, pool[PoolType_Persistent], 1, &buffer);
    });
}

void ThreadContext::initialize(VkDevice device, const VulkanDevice::QueueIndices& queueIndices)
{
    auto createPoolFn = [&](uint familyIndex) -> void {
        if (familyIndex == VulkanDevice::QueueProperties::kBadIndex)
            return;
        auto it = commandPools.find(familyIndex);
        if (it == commandPools.end())
        {
            CommandPoolContext pool = { };
            pool.initialize(device, familyIndex);
            commandPools[familyIndex] = pool;
        }
    };

    createPoolFn(queueIndices.graphics.familyIndex);
    createPoolFn(queueIndices.compute.familyIndex);
    createPoolFn(queueIndices.copy.familyIndex);

    DescriptorPool::Description description = { };
    description.maxSets = 1000;
    description.numUniformBuffers = 1000;
    description.numCombinedImageSamplers = 1000;
    description.numSampledImages = 1000;
    description.numSamplers = 1000;
    description.numStorageBuffers = 1000;
    description.numStorageImages = 1000;
    descriptorPoolContext.dynamic.push_back(DescriptorPool());
    descriptorPoolContext.dynamic.back().initialize(device, description, DescriptorPoolType_Static);
}

void ThreadContext::release(VkDevice device)
{
    for (auto& it : commandPools)
    {
        it.second.release(device);
    }
    commandPools.clear();

    for (auto& pool : descriptorPoolContext.dynamic)
    {
        pool.release(device);
    }
    descriptorPoolContext.dynamic.clear();
}
} // Vulkan
} // RenderApi
} // Recluse