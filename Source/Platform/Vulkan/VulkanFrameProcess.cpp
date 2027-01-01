//
#include "VulkanFrameProcess.hpp"
#include "VulkanSwapchain.hpp"
#include "VulkanAdapter.hpp"

#include <Shared/CommandOps.hpp>

#include <Recluse/Utility.hpp>
#include <functional>
#include <chrono>
#include <thread>
#include <atomic>
#include <algorithm>

namespace Recluse {
namespace RenderApi {
namespace Vulkan {

VulkanFrameProcess::VulkanFrameProcess(VulkanDevice* device, const VulkanDevice::QueueIndices& queueIndices, const FrameProcess::Description& description)
    : m_maxFramesInFlight(description.maxFramesInFlight)
    , m_currentFrameIndex(0)
    , m_device(device)
    , m_workerPool(description.numCommandListJobThreads)
    , m_queueIndices(queueIndices)
    , m_swapchainRef(nullptr)
{
    initialize();
}

void VulkanFrameProcess::beginFrame(const FrameDescription& frameDescription)
{
    if (m_device->submissionFailed())
    {
        R_ERROR("Vulkan", "Cannot begin a frame after an unrecoverable frame submission failure.");
        return;
    }
    if (m_frameReady)
    {
        R_ERROR("Vulkan", "Cannot begin a frame while another frame is active.");
        return;
    }
    m_frameReady = false;
    uint frameIndex = (m_currentFrameIndex + 1) % m_maxFramesInFlight;
    VkDevice device = m_device->get();

    Frame& frame = m_frames[frameIndex];
    if (frame.frameStream.awaitingProcessing)
    {
        R_ERROR("Vulkan", "Cannot recycle a frame that has not been submitted to the device.");
        return;
    }
    if (frameDescription.swapchain && !m_device->ownsSwapchain(frameDescription.swapchain))
    {
        R_ERROR("Vulkan", "The swapchain does not belong to this device.");
        return;
    }
    if (!frame.frameStream.submittedFences.empty())
    {
        VkResult result = vkWaitForFences(device, static_cast<uint32_t>(frame.frameStream.submittedFences.size()),
            frame.frameStream.submittedFences.data(), VK_TRUE, UINT64_MAX);
        if (result != VK_SUCCESS)
        {
            R_ERROR("Vulkan", "Failed to wait before resetting frame resources (VkResult %d).", result);
            return;
        }
    }

    m_device->retireTrackedFrame(frame.frameStream.serial);
    m_device->collectRetiredResources();
    releaseAccelerationBuildBuffers(frame);
    frame.reset(device);
    m_currentFrameIndex = frameIndex;

    if (frameDescription.swapchain)
    {
        VulkanSwapchain* swapchain = static_cast<VulkanSwapchain*>(frameDescription.swapchain);
        VkResult result = swapchain->acquireNextFrameIndex(frame.frameSemaphore);
        if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR)
        {
            R_ERROR("Vulkan", "Failed to acquire swapchain image (VkResult %d).", result);
            return;
        }
        m_swapchainRef = swapchain;
    }
    frame.frameStream.serial = m_device->beginTrackedFrame();
    m_frameReady = true;
}

AccelerationBuildBuffer VulkanFrameProcess::allocateAccelerationBuildBuffer(VkDeviceSize sizeBytes,
    VkDeviceSize alignment, bool hostVisible)
{
    std::lock_guard<std::mutex> lock(m_transientMutex);
    if (!m_frameReady || !sizeBytes || !alignment || (alignment & (alignment - 1)) ||
        sizeBytes > UINT64_MAX - (alignment - 1))
    {
        R_ERROR("Vulkan", "Invalid acceleration build buffer allocation.");
        return {};
    }
    AccelerationBuildBuffer buffer;
    const auto families = m_device->getQueueFamilyIndices();
    VkBufferCreateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    info.size = sizeBytes + alignment - 1;
    info.usage = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
        (hostVisible ? VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR : VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    info.sharingMode = families.size() > 1 ? VK_SHARING_MODE_CONCURRENT : VK_SHARING_MODE_EXCLUSIVE;
    if (families.size() > 1)
    {
        info.queueFamilyIndexCount = static_cast<U32>(families.size());
        info.pQueueFamilyIndices = families.data();
    }
    VkDevice device = m_device->get();
    VkResult result = vkCreateBuffer(device, &info, nullptr, &buffer.buffer);
    if (result == VK_SUCCESS)
        result = m_device->getAllocator().allocateBuffer(buffer.buffer,
            hostVisible ? ResourceMemoryUsage_Dynamic : ResourceMemoryUsage_Default, buffer.allocation, true);
    if (result != VK_SUCCESS)
    {
        R_ERROR("Vulkan", "Failed to allocate acceleration build buffer (VkResult %d).", result);
        if (buffer.buffer) vkDestroyBuffer(device, buffer.buffer, nullptr);
        return {};
    }
    VkBufferDeviceAddressInfo addressInfo = {};
    addressInfo.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
    addressInfo.buffer = buffer.buffer;
    const auto getAddress = reinterpret_cast<PFN_vkGetBufferDeviceAddressKHR>(
        vkGetDeviceProcAddr(device, "vkGetBufferDeviceAddressKHR"));
    const VkDeviceAddress base = getAddress ? getAddress(device, &addressInfo) : 0;
    if (!base || base > UINT64_MAX - (alignment - 1) || (hostVisible && !buffer.allocation.mappedData))
    {
        R_ERROR("Vulkan", "Failed to obtain acceleration build buffer address or mapping.");
        vkDestroyBuffer(device, buffer.buffer, nullptr);
        m_device->getAllocator().free(buffer.allocation);
        return {};
    }
    buffer.address = (base + alignment - 1) & ~(alignment - 1);
    if (hostVisible)
        buffer.mappedData = static_cast<char*>(buffer.allocation.mappedData) + (buffer.address - base);
    m_frames[currentFrameIndex()].accelerationBuildBuffers.push_back(buffer);
    return buffer;
}

void VulkanFrameProcess::releaseAccelerationBuildBuffers(Frame& frame)
{
    for (auto& buffer : frame.accelerationBuildBuffers)
    {
        vkDestroyBuffer(m_device->get(), buffer.buffer, nullptr);
        m_device->getAllocator().free(buffer.allocation);
    }
    frame.accelerationBuildBuffers.clear();
}

TransientAllocation VulkanFrameProcess::allocateTransient(VkDeviceSize sizeBytes, VkDeviceSize alignment)
{
    std::lock_guard<std::mutex> lock(m_transientMutex);
    if (!m_frameReady)
    {
        R_ERROR("Vulkan", "Transient memory can only be allocated during an active frame.");
        return { };
    }
    return m_frames[currentFrameIndex()].transient.allocate(m_device->get(), m_device->getAllocator(),
        m_device->getQueueFamilyIndices(), sizeBytes, alignment);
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
    for (VkFence fence : frameStream.fences)
        vkDestroyFence(device, fence, nullptr);
    frameStream.fences.clear();
    frameStream.submittedFences.clear();
    frameStream.processed = false;
    frameStream.awaitingProcessing = false;
    frameStream.baseAddress = frameMemory.get_base_address();
    frameStream.sizeBytes   = 0;
    numQueueSemaphoresUsed  = 0;

    frameMemory.clear();
    scratch.clear();
    transient.reset();
    globalContext.secondaryCommandBufferMap.clear();

    for (auto& it : threadContexts)
    {
        it.second.reset(device);
    }
}

FrameHandle VulkanFrameProcess::endFrame()
{
    if (!m_frameReady)
    {
        R_ERROR("Vulkan", "Cannot end a frame that was not started successfully.");
        return 0;
    }
    uint frameIndex = currentFrameIndex();
    Frame& frame = m_frames[frameIndex];

    if (m_swapchainRef)
    {
        if (!ensureGraphicsSubmission(frame))
        {
            m_device->invalidateSubmissionState();
            m_device->retireTrackedFrame(frame.frameStream.serial);
            m_frameReady = false;
            m_swapchainRef = nullptr;
            return 0;
        }
        fillWaitSemaphores(frame, CommandQueueType_Graphics, nullptr, 0);
        fillSignalSemaphores(frame, CommandQueueType_Graphics, nullptr, 0);
        fillPresent(frame, m_swapchainRef);
    }
    m_frameReady = false;

    FrameHandle handle = reinterpret_cast<FrameHandle>(&frame.frameStream);
    frame.frameStream.awaitingProcessing = true;

    // Reset the swapchain link.
    m_swapchainRef = nullptr;

    // Wait for the thread pool to finish encoding all command lists.
    m_workerPool.waitIdle();

    return handle;
}

bool VulkanFrameProcess::ownsFrame(FrameHandle handle) const
{
    for (const Frame& frame : m_frames)
        if (reinterpret_cast<FrameHandle>(&frame.frameStream) == handle)
            return true;
    return false;
}

bool VulkanFrameProcess::hasUnprocessedFrames() const
{
    if (m_frameReady)
        return true;
    for (const Frame& frame : m_frames)
        if (frame.frameStream.awaitingProcessing)
            return true;
    return false;
}

bool VulkanFrameProcess::ensureGraphicsSubmission(Frame& frame)
{
    const uint packetSize = sizeof(SubmitType) + sizeof(uint) * 3 + sizeof(CommandQueueType) + sizeof(UPtr) + sizeof(VkFence) * kNumMaxSignalFences;
    UPtr address = frame.frameStream.baseAddress;
    const UPtr end = address + frame.frameStream.sizeBytes;
    for (; address < end; address += packetSize)
    {
        const auto queue = *reinterpret_cast<CommandQueueType*>(address + sizeof(SubmitType) + sizeof(uint) * 3);
        if (*reinterpret_cast<SubmitType*>(address) == SubmitType_CommandBuffers && queue == CommandQueueType_Graphics)
            return true;
    }

    if (!m_emptyFrameList)
    {
        m_emptyFrameArena.reset(new memory_arena(R_KB(16)));
        m_emptyFrameList.reset(new CommandList(*m_emptyFrameArena, R_KB(4), R_KB(4)));
    }
    else
    {
        m_emptyFrameList->reset();
    }
    m_emptyFrameList->begin();
    Resource* image = m_swapchainRef->currentBackbuffer();
    m_emptyFrameList->transition(image, ResourceState_Present);
    m_emptyFrameList->end();
    CommandList* lists[] = { m_emptyFrameList.get() };
    if (submitCommandLists(CommandQueueType_Graphics, lists, 1) != RecluseResult_Ok)
    {
        R_ERROR("Vulkan", "Failed to encode the empty swapchain frame.");
        return false;
    }
    return true;
}

void VulkanFrameProcess::fillWaitSemaphores(Frame& frame, CommandQueueType type, VkSemaphore* semaphores, uint numSemaphores)
{
    UPtr addr = frame.frameStream.baseAddress;
    const UPtr endAddr = addr + frame.frameStream.sizeBytes;
    const uint sizeBytes = sizeof(SubmitType) + sizeof(uint) * 3 + sizeof(CommandQueueType) + sizeof(UPtr) + sizeof(VkFence) * kNumMaxSignalFences;
    for (; addr < endAddr; addr += sizeBytes)
    {
        const auto queue = *reinterpret_cast<CommandQueueType*>(addr + sizeof(SubmitType) + sizeof(uint) * 3);
        if (*reinterpret_cast<SubmitType*>(addr) == SubmitType_CommandBuffers && queue == type)
        {
            uint* waitSemaphoreCount        = reinterpret_cast<uint*>(addr + sizeof(SubmitType) + sizeof(uint));
            const uint commandBufferCount   = *reinterpret_cast<uint*>(addr + sizeof(SubmitType));
            UPtr data                       = *reinterpret_cast<UPtr*>(addr + sizeof(SubmitType) + sizeof(uint) * 3 + sizeof(CommandQueueType));
            VkSemaphore* waitSemaphorePtr   = reinterpret_cast<VkSemaphore*>(data + sizeof(VkCommandBuffer) * commandBufferCount + 
                                                sizeof(VkPipelineStageFlags) * std::max(1u, commandBufferCount));
            waitSemaphorePtr[*waitSemaphoreCount] = frame.frameSemaphore;
            *waitSemaphoreCount             += 1;
            break;
        }
    }
}

void VulkanFrameProcess::fillSignalSemaphores(Frame& frame, CommandQueueType type, VkSemaphore* semaphores, uint numSemaphores)
{
    UPtr addr = frame.frameStream.baseAddress;
    const UPtr endAddr = addr + frame.frameStream.sizeBytes;
    const uint sizeBytes = sizeof(SubmitType) + sizeof(uint) * 3 + sizeof(CommandQueueType) + sizeof(UPtr) + sizeof(VkFence) * kNumMaxSignalFences;
    UPtr lastGraphics = 0;
    for (; addr < endAddr; addr += sizeBytes)
    {
        const auto queue = *reinterpret_cast<CommandQueueType*>(addr + sizeof(SubmitType) + sizeof(uint) * 3);
        if (*reinterpret_cast<SubmitType*>(addr) == SubmitType_CommandBuffers && queue == type)
            lastGraphics = addr;
    }
    if (lastGraphics)
    {
        addr = lastGraphics;
        uint* numSignalSemaphores           = reinterpret_cast<uint*>(addr + sizeof(SubmitType) + sizeof(uint) * 2);
        const uint commandBufferCount       = *reinterpret_cast<uint*>(addr + sizeof(SubmitType));
        // TODO: We should definitely make structures for these, as the pointer logic is atrocious.
        UPtr data                           = *reinterpret_cast<UPtr*>(addr + sizeof(SubmitType) + sizeof(uint) * 3 + sizeof(CommandQueueType));
        VkSemaphore* waitSemaphorePtr       = reinterpret_cast<VkSemaphore*>(data + sizeof(VkCommandBuffer) * commandBufferCount + 
                                                sizeof(VkPipelineStageFlags) * std::max(1u, commandBufferCount));
        VkSemaphore* signalSemaphorePtr     = reinterpret_cast<VkSemaphore*>(data + sizeof(VkCommandBuffer) * commandBufferCount + 
                                                sizeof(VkPipelineStageFlags) * std::max(1u, commandBufferCount) + sizeof(VkSemaphore) * kNumMaxWaitSemaphores);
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
    if (m_device->submissionFailed())
    {
        R_ERROR("Vulkan", "Cannot encode command lists after an unrecoverable frame submission failure.");
        return RecluseResult_Failed;
    }
    if (!m_frameReady)
    {
        R_ERROR("Vulkan", "Cannot submit command lists outside an active frame.");
        return RecluseResult_Failed;
    }
    if (!m_device->queryQueue(type) || queryFamilyIndex(type) == VulkanDevice::QueueProperties::kBadIndex)
    {
        R_ERROR("Vulkan", "Requested command queue is invalid or unavailable.");
        return RecluseResult_InvalidArgs;
    }
    for (uint i = 0; i < numLists; ++i)
    {
        if (lists[i]->getStatus() != CommandListStatus_Ready ||
            lists[i]->getPrimaryChunk().type != CommandType_Primary)
        {
            R_ERROR("Vulkan", "Only closed primary command lists can be submitted.");
            return RecluseResult_InvalidArgs;
        }
    }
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
    std::atomic<bool> encodingFailed(false);
    std::mutex buildStateMutex;
    std::unordered_map<VulkanAccelerationStructure*, AccelerationBuildState> pendingBuildStates;

    uint32_t familyCount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(m_device->getAdapter()->get(), &familyCount, nullptr);
    std::vector<VkQueueFamilyProperties> families(familyCount);
    vkGetPhysicalDeviceQueueFamilyProperties(m_device->getAdapter()->get(), &familyCount, families.data());
    const VkQueueFlags queueFlags = families[queryFamilyIndex(type)].queueFlags;

    auto func = [&] (Frame& frame, uint familyIndex, VkCommandBuffer* commandbufferOut, CommandStreamChunk chunk) -> void {
        ThreadContext& threadContext = frame.threadContexts[getCurrentThreadId()];
        CommandPoolContext& commandPoolContext = threadContext.commandPools[familyIndex];
        VkDevice device = m_device->get();
        VkCommandBuffer cmdBuffer = commandPoolContext.obtainCommandBuffer(device, chunk.type, chunk.instance);  

        VulkanCommandListEncoder encoder(device);
        StateTracker tracker = { frame.globalContext, cmdBuffer, commandPoolContext, 
            threadContext.descriptorPoolContext,
            m_device->getPipelineSystem(), m_device->getLayoutSystem(), *m_device, familyIndex,
            frame.frameStream.serial, *this, queueFlags };
        if (!cmdBuffer || encoder(chunk, tracker) != VK_SUCCESS)
            encodingFailed.store(true);
        else
        {
            std::lock_guard<std::mutex> lock(buildStateMutex);
            for (const auto& state : encoder.buildStates())
                if (!pendingBuildStates.emplace(state.first, state.second).second)
                    encodingFailed.store(true);
        }

        if (commandbufferOut)
            *commandbufferOut = cmdBuffer;

        if (chunk.type == CommandType_Bundle)
        {                
            ScopedLock _lock(frame.globalContext.secondaryCommandBufferMutex);
            frame.globalContext.secondaryCommandBufferMap[chunk.id] = cmdBuffer;
        }  
    };

    frame.globalContext.secondaryCommandBufferMap.clear();
    for (uint i = 0; i < numLists ; ++i)
    {
        const CommandStreamChunk* chunks    = lists[i]->getChunks();
        const uint numChunks                = lists[i]->getNumChunks();

        for (uint chunkIndex = 0; chunkIndex < numChunks; ++chunkIndex)
        {
            m_workerPool.submitTask(func, std::ref(frame), queryFamilyIndex(type), nullptr, chunks[chunkIndex]);
        }
    }

    m_workerPool.waitIdle();
    if (encodingFailed.load())
    {
        R_ERROR("Vulkan", "Bundle encoding failed.");
        return RecluseResult_Failed;
    }

    for (uint i = 0; i < numLists; ++i)
    {
        VkCommandBuffer* out = dataPacket.write<VkCommandBuffer>(nullptr);
        m_workerPool.submitTask(func, std::ref(frame), queryFamilyIndex(type), out, lists[i]->getPrimaryChunk());
    }

    for (uint i = 0; i < numLists; ++i)
    {
        const CommandStreamChunk& chunk = lists[i]->getPrimaryChunk();
        if (chunk.type == CommandType_Primary)
            dataPacket.write<VkPipelineStageFlags>(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    }

    m_workerPool.waitIdle();
    if (encodingFailed.load())
    {
        R_ERROR("Vulkan", "Command list encoding failed.");
        return RecluseResult_Failed;
    }

    VkFenceCreateInfo fenceInfo = {};
    fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    VkFence submitFence = VK_NULL_HANDLE;
    VkResult fenceResult = vkCreateFence(m_device->get(), &fenceInfo, nullptr, &submitFence);
    if (fenceResult != VK_SUCCESS)
    {
        R_ERROR("Vulkan", "Failed to create submission fence (VkResult %d).", fenceResult);
        return RecluseResult_Failed;
    }
    frame.frameStream.fences.push_back(submitFence);
    PacketBuilder packet(frame.frameMemory.allocate(submitBytes));

    SubmitType* submitType          = packet.write(SubmitType_CommandBuffers);
    uint* submitNumCommandLists     = packet.write(numLists);
    uint* submitWaitSemaphores      = packet.write(0u);
    uint* submitSignalSemaphores    = packet.write(0u);
    CommandQueueType* queueType     = packet.write(type);
    UPtr* dataAddress               = packet.write<UPtr>(startDataAddress);
    VkFence* fence                  = packet.write<VkFence>(submitFence);

    frame.frameStream.sizeBytes += submitBytes;

    for (const auto& state : pendingBuildStates)
    {
        std::lock_guard<std::mutex> lock(state.first->stateMutex);
        state.first->built = true;
        state.first->buildState = state.second;
    }
    return result;
}

ResultCode VulkanFrameProcess::waitForQueue(CommandQueueType waitingQueue, CommandQueueType signalingQueue)
{
    if (m_device->submissionFailed() || !m_frameReady)
    {
        R_ERROR("Vulkan", "Queue waits can only be recorded during an active frame.");
        return RecluseResult_Failed;
    }
    if (!m_device->queryQueue(waitingQueue) || !m_device->queryQueue(signalingQueue))
    {
        R_ERROR("Vulkan", "Requested command queue is invalid or unavailable.");
        return RecluseResult_InvalidArgs;
    }

    Frame& frame = m_frames[currentFrameIndex()];
    VkDevice device = m_device->get();
    if (frame.numQueueSemaphoresUsed == frame.queueSemaphores.size())
    {
        VkSemaphoreCreateInfo semaphoreInfo = {};
        semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        VkSemaphore semaphore = VK_NULL_HANDLE;
        VkResult result = vkCreateSemaphore(device, &semaphoreInfo, nullptr, &semaphore);
        if (result != VK_SUCCESS)
        {
            R_ERROR("Vulkan", "Failed to create queue semaphore (VkResult %d).", result);
            return RecluseResult_Failed;
        }
        frame.queueSemaphores.push_back(semaphore);
    }
    VkFenceCreateInfo fenceInfo = {};
    fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    VkFence fence = VK_NULL_HANDLE;
    VkResult fenceResult = vkCreateFence(device, &fenceInfo, nullptr, &fence);
    if (fenceResult != VK_SUCCESS)
    {
        R_ERROR("Vulkan", "Failed to create submission fence (VkResult %d).", fenceResult);
        return RecluseResult_Failed;
    }
    frame.frameStream.fences.push_back(fence);

    PacketBuilder data(frame.scratch.allocate(sizeof(VkSemaphore)));
    const UPtr semaphoreAddress = data.raw();
    data.write<VkSemaphore>(frame.queueSemaphores[frame.numQueueSemaphoresUsed++]);

    // Same size as a command buffer packet, so that the stream can be walked with a fixed stride.
    const uint packetBytes = sizeof(SubmitType) + sizeof(uint) * 3 + sizeof(CommandQueueType) + sizeof(UPtr) + sizeof(VkFence) * kNumMaxSignalFences;
    PacketBuilder packet(frame.frameMemory.allocate(packetBytes));
    packet.write(SubmitType_Sync);
    packet.write(static_cast<uint>(signalingQueue));
    packet.write(0u);
    packet.write(0u);
    packet.write(waitingQueue);
    packet.write<UPtr>(semaphoreAddress);
    packet.write<VkFence>(fence);
    frame.frameStream.sizeBytes += packetBytes;
    return RecluseResult_Ok;
}

uint VulkanFrameProcess::queryFamilyIndex(CommandQueueType type)
{
    uint familyIndex = VulkanDevice::QueueProperties::kBadIndex;
    switch (type)
    {
        case CommandQueueType_Copy:
            familyIndex = m_queueIndices.copy.familyIndex;
            break;
        case CommandQueueType_Compute:
            familyIndex = m_queueIndices.compute.familyIndex;
            break;
        case CommandQueueType_Graphics:
            familyIndex = m_queueIndices.graphics.familyIndex;
            break;
        default:
            break;
    };
    return familyIndex;
}

void VulkanFrameProcess::release()
{
    R_ASSERT(m_device);
    VkDevice device = m_device->get();

    m_workerPool.stop();
    VkResult waitResult = vkDeviceWaitIdle(device);
    if (waitResult != VK_SUCCESS)
        R_ERROR("Vulkan", "Failed to wait before releasing frame resources (VkResult %d).", waitResult);

    for (uint i = 0; i < m_frames.size(); ++i)
    {
        Frame& frame = m_frames[i];

        m_device->retireTrackedFrame(frame.frameStream.serial);
        for (VkFence fence : frame.frameStream.fences)
            vkDestroyFence(device, fence, nullptr);
        frame.transient.release(device, m_device->getAllocator());
        releaseAccelerationBuildBuffers(frame);

        if (frame.frameSemaphore)
            vkDestroySemaphore(device, frame.frameSemaphore, nullptr);
        frame.frameSemaphore = nullptr;

        for (VkSemaphore semaphore : frame.queueSemaphores)
            vkDestroySemaphore(device, semaphore, nullptr);
        frame.queueSemaphores.clear();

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
    if (result != VK_SUCCESS)
        R_ERROR("Vulkan", "Failed to wait for the device (VkResult %d).", result);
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
        result = primary.obtainCommandBuffers(device, numBuffers, 2);
    }
    else if (type == CommandType_Bundle)
    {
        result = secondary.obtainCommandBuffers(device, numBuffers, 2);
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