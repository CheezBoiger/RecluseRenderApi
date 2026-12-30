#include "VulkanDevice.hpp"
#include "VulkanAdapter.hpp"
#include "VulkanSwapchain.hpp"
#include "VulkanContext.hpp"
#include "VulkanFrameProcess.hpp"

#include <Recluse/Messaging.hpp>
#include <Recluse/Utility.hpp>

#include <list>
#include <map>
#include <tuple>

namespace Recluse {
namespace RenderApi {
namespace Vulkan {

std::map<VulkanDevice*, std::list<VulkanFrameProcess*>> g_frameProcessMap;

VulkanDevice::VulkanDevice(VulkanAdapter* adapter, VkDevice device, 
    const QueueIndices& queueIndices, 
    Bool enablePipelineCaching, 
    const char* pipelineCacheFilePath)
    : m_device(device)
    , m_adapter(adapter)
    , m_queueIndices(queueIndices)
    , m_graphicsQueue(VK_NULL_HANDLE)
    , m_computeQueue(VK_NULL_HANDLE)
    , m_copyQueue(VK_NULL_HANDLE)
    , m_pipelineSystem(adapter, device, enablePipelineCaching, pipelineCacheFilePath)
{
    R_ASSERT(m_device != VK_NULL_HANDLE);

    if (m_queueIndices.graphics.familyIndex != VulkanDevice::QueueProperties::kBadIndex)
    {
        vkGetDeviceQueue(m_device, m_queueIndices.graphics.familyIndex, m_queueIndices.graphics.queueIndex, &m_graphicsQueue);
    }

    if (m_queueIndices.compute.familyIndex != VulkanDevice::QueueProperties::kBadIndex)
    {
        vkGetDeviceQueue(m_device, m_queueIndices.compute.familyIndex, m_queueIndices.compute.queueIndex, &m_computeQueue);
    }

    if (m_queueIndices.copy.familyIndex != VulkanDevice::QueueProperties::kBadIndex)
    {
        vkGetDeviceQueue(m_device, m_queueIndices.copy.familyIndex, m_queueIndices.copy.queueIndex, &m_copyQueue);
    }
}

VulkanDevice::~VulkanDevice()
{
    m_device = VK_NULL_HANDLE;
}

void VulkanDevice::release()
{
    m_pipelineSystem.release(m_device);
    if (m_device)
    {
        vkDestroyDevice(m_device, nullptr);
    }
    m_device = VK_NULL_HANDLE;
}

Resource* VulkanDevice::createResource(const Resource::Description& description,
    void* pInitialData, uint initialSizeBytes)
{
    return nullptr;
}

Pipeline VulkanDevice::createPipeline(const PipelineDescription& description)
{
    const size_t tables = description.layout.sizeBytes / sizeof(DescriptorTableLayout);
    const DescriptorTableLayout* layouts = reinterpret_cast<const DescriptorTableLayout*>(description.layout.handle);
    std::map<uint, std::vector<VkDescriptorSetLayoutBinding>> bindings;
    std::map<uint, uint> bindOffset;
    std::vector<DescriptorSetLayout::Id> setLayoutIds;
    std::vector<VkDescriptorSetLayout> descriptorSetLayouts;

    for (uint tableIdx = 0; tableIdx < tables; ++tableIdx)
    {
        const DescriptorTableLayout& tableLayout = layouts[tableIdx];
        auto it = bindings.find(tableLayout.space);
        if (it == bindings.end()) 
        {
            bindings.insert(std::make_pair(tableLayout.space, std::vector<VkDescriptorSetLayoutBinding>{ }));
            bindOffset.insert(std::make_pair(tableLayout.space, 0));
        }

        VkDescriptorSetLayoutBinding binding = { };
        binding.descriptorType = Descriptor::resolveType(tableLayout.type, tableLayout.dimension);
        binding.descriptorCount = tableLayout.numDescriptors;
        binding.binding = bindOffset[tableLayout.space] + tableLayout.offset;
        binding.stageFlags = VK_SHADER_STAGE_ALL;

        bindOffset[tableLayout.space] += tableLayout.offset + tableLayout.numDescriptors;
    }

    for (auto it = bindings.begin(); it != bindings.end(); ++it)
    {
        setLayoutIds.push_back(m_descriptorSetLayoutSystem.createSetLayout(m_device, 
            it->second.data(), it->second.size()));
        descriptorSetLayouts.push_back(m_descriptorSetLayoutSystem.get(setLayoutIds.back()));
    }
    
    PipelineSystem::Description desc = { };
    desc.pipelineDesc = &description;
    desc.layouts = descriptorSetLayouts.data();
    desc.numLayouts = descriptorSetLayouts.size();
    desc.ids = setLayoutIds.data();

    PipelineId id = m_pipelineSystem.createPipeline(m_device, desc, description.allowCaching);
    Pipeline pipeline(id);
    R_ASSERT(pipeline.isValid());
    return pipeline;
}

Swapchain* VulkanDevice::createSwapchain(const Swapchain::Description& description)
{
    VkSurfaceKHR surface = getAdapter()->getContext()->makeSurface(description.windowHandle);
    auto it = m_swapchainMap.find(surface);
    if (it == m_swapchainMap.end())
    {
        m_swapchainMap.emplace(
            std::piecewise_construct,
            std::forward_as_tuple(surface),
            std::forward_as_tuple(this, surface, description));
        return &m_swapchainMap[surface];
    }
    return nullptr;
}

ResultCode VulkanDevice::freeSwapchain(Swapchain* swapchain)
{
    if (!swapchain) return RecluseResult_NullPtrExcept;
    VulkanSwapchain* native = dynamic_cast<VulkanSwapchain*>(swapchain);
    if (native)
    {
        VkSurfaceKHR surface = native->getSurface();
        auto it = m_swapchainMap.find(surface);
        if (it != m_swapchainMap.end())
        {
            it->second.release();
            m_swapchainMap.erase(it);
            return RecluseResult_Ok;
        }
    }
    return RecluseResult_NotFound;
}

ResultCode VulkanDevice::freePipeline(Pipeline pipeline)
{
    return pipeline.isValid() ? RecluseResult_Ok : RecluseResult_NoImpl;
}

Fence VulkanDevice::createFence()
{
    R_ASSERT(m_device);
    VkFenceCreateInfo info = { };
    VkFence fence = internalCreateFence(info);
    return reinterpret_cast<Fence>(fence);
}

ResultCode VulkanDevice::freeFence(Fence fence)
{
    if (fence == 0) return RecluseResult_NullPtrExcept;
    VkFence vkfence = reinterpret_cast<VkFence>(fence);
    internalFreeFence(vkfence);
    return RecluseResult_Ok;
}

VkFence VulkanDevice::internalCreateFence(const VkFenceCreateInfo& ci)
{
    VkFence fence = VK_NULL_HANDLE;
    VkResult result = vkCreateFence(m_device, &ci, nullptr, &fence);
    R_ASSERT(result == VK_SUCCESS);
    return fence;
}

void VulkanDevice::internalFreeFence(VkFence fence)
{
    R_ASSERT(m_device != VK_NULL_HANDLE);
    R_ASSERT(fence != VK_NULL_HANDLE);

    vkDestroyFence(m_device, fence, nullptr);
}

FrameProcess* VulkanDevice::createFrameProcess(const FrameProcess::Description& description)
{
    auto& it = g_frameProcessMap[this];
    
    it.push_back(new VulkanFrameProcess(this, m_queueIndices, description));

    return it.back();
}

ResultCode VulkanDevice::freeFrameProcess(FrameProcess* frameProcess)
{
    VulkanFrameProcess* nativeProcess = dynamic_cast<VulkanFrameProcess*>(frameProcess);
    if (nativeProcess)
    {
        for (auto& it = g_frameProcessMap[this].begin(); it != g_frameProcessMap[this].end(); ++it)
        {
            if (nativeProcess == *it)
            {
                g_frameProcessMap[this].erase(it);
                nativeProcess->release();
                delete nativeProcess;
                return RecluseResult_Ok;
            }   
        }
    }
    return RecluseResult_NotFound;
}

ResultCode VulkanDevice::processFrame(FrameHandle frame)
{
    if (frame == 0) return RecluseResult_NullPtrExcept;
    
    FrameStream* stream = reinterpret_cast<FrameStream*>(frame);
    UPtr address = stream->baseAddress;
    const UPtr endAddress = address + stream->sizeBytes;

    while (address < endAddress)
    {
        uint sizeBytes = 0;
        VulkanFrameProcess::SubmitType submitType = *reinterpret_cast<VulkanFrameProcess::SubmitType*>(address);
        address += sizeof(VulkanFrameProcess::SubmitType);

        switch (submitType)
        {
            case VulkanFrameProcess::SubmitType_CommandBuffers:
            {
                SequentialBufferReader reader(address);
                const uint numCommandLists              = *reader.consume<uint>();
                const uint numWaitSemaphores            = *reader.consume<uint>();
                const uint numSignalSemaphores          = *reader.consume<uint>();
                const CommandQueueType commandQueueType = *reader.consume<CommandQueueType>();
                UPtr data                               = *reader.consume<UPtr>();
                const VkFence fence                     = *reader.consume<VkFence>();

                SequentialBufferReader dataReader(data);
                VkCommandBuffer* pCommandBuffers        = dataReader.consume<VkCommandBuffer>(numCommandLists);
                VkPipelineStageFlags* pWaitFlags        = dataReader.consume<VkPipelineStageFlags>(numCommandLists);
                VkSemaphore* pWaitSemaphores            = dataReader.consume<VkSemaphore>(VulkanFrameProcess::kNumMaxWaitSemaphores);
                VkSemaphore* pSignalSemaphores          = dataReader.consume<VkSemaphore>(VulkanFrameProcess::kNumMaxSignalSemaphores);
                
                VkSubmitInfo submitInfo         = { };
                submitInfo.sType                = VK_STRUCTURE_TYPE_SUBMIT_INFO;
                submitInfo.commandBufferCount   = numCommandLists;
                submitInfo.pCommandBuffers      = pCommandBuffers;
                submitInfo.pWaitDstStageMask    = pWaitFlags;
                submitInfo.waitSemaphoreCount   = numWaitSemaphores;
                submitInfo.signalSemaphoreCount = numSignalSemaphores;
                submitInfo.pSignalSemaphores    = pSignalSemaphores;
                submitInfo.pWaitSemaphores      = pWaitSemaphores;

                VkQueue queue = queryQueue(commandQueueType);
                vkQueueSubmit(queue, 1, &submitInfo, fence);
                address += reader.bytesRead();
                break;
            }
            case VulkanFrameProcess::SubmitType_Present:
            {
                VkPresentInfoKHR* info  = reinterpret_cast<VkPresentInfoKHR*>(address);
                VkQueue queue           = queryQueue(CommandQueueType_Graphics);

                VkResult result = vkQueuePresentKHR(queue, info);
                switch (result)
                {
                    case VK_ERROR_OUT_OF_DATE_KHR:
                        break;
                    case VK_SUBOPTIMAL_KHR:
                        break;
                }
                address += sizeof(VkPresentInfoKHR);
                break;
            }
            case VulkanFrameProcess::SubmitType_Sync:
            default:
                address += 8;
        }
    }
    return RecluseResult_Ok;
}

VkQueue VulkanDevice::queryQueue(CommandQueueType queueType)
{
    switch (queueType)
    {
        case CommandQueueType_Compute: 
            return m_computeQueue;
        case CommandQueueType_Copy:
            return m_copyQueue;
        case CommandQueueType_Graphics:
        default: return m_graphicsQueue;
    }
    return VK_NULL_HANDLE;
}

ResultCode VulkanDevice::freeResource(Resource* resource)
{
    if (!resource) return RecluseResult_NullPtrExcept;
    return RecluseResult_Ok;
}
} // Vulkan
} // RenderApi 
} // Recluse