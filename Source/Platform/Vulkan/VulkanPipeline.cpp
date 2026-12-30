//
#include "VulkanPipeline.hpp"
#include "VulkanAdapter.hpp"

#include <Recluse/Filesystem/Filesystem.hpp>
#include <Recluse/Messaging.hpp>

namespace Recluse {
namespace RenderApi {
namespace Vulkan {

const uint32_t PipelineSystem::pipelineCacheVersion = 1;

PipelineSystem::PipelineSystem(PipelineSystem&& other)
    : m_pipelineCache(std::move(other.m_pipelineCache))
{
    m_pipelineLayouts = std::move(other.m_pipelineLayouts);
    m_pipelines = std::move(other.m_pipelines); 
}

PipelineSystem& PipelineSystem::operator=(PipelineSystem&& other)
{
    if (this != &other)
    {
        m_pipelineLayouts = std::move(other.m_pipelineLayouts);
        m_pipelines = std::move(other.m_pipelines);
        m_pipelineCache = std::move(other.m_pipelineCache);
    }
    return *this;
}

void PipelineSystem::release(VkDevice device)
{
    for (auto& it : m_pipelines)
    {
        it.second.release(device);
    }
    m_pipelines.clear();

    for (auto& it : m_pipelineLayouts)
    {
        it.second.get().release(device);
    }
    m_pipelineLayouts.clear();
    
    if (m_pipelineCache != VK_NULL_HANDLE)
    {
        vkDestroyPipelineCache(device, m_pipelineCache, nullptr);
        m_pipelineCache = VK_NULL_HANDLE;
    }
}

Bool PipelineSystem::destroyPipeline(VkDevice device, PipelineId id)
{
    auto it = m_pipelines.find(id);
    if (it != m_pipelines.end())
    {
        PipelineLayout::Id id = it->second.layoutId;
        it->second.release(device);
        m_pipelines.erase(it);
        if (m_pipelineLayouts[id].release() == 0)
        {
            m_pipelineLayouts[id].get().release(device);
            m_pipelineLayouts.erase(id);
        }
        return true;
    }
    return false;
}

PipelineId PipelineSystem::createPipeline(VkDevice device, const Description& description, Bool cache)
{
    PipelineId id(0);
    PipelineLayout::Id pipelineLayoutId = 0;
    PipelineLayout* layout = nullptr;

    for (uint i = 0; i < description.numLayouts; ++i) 
    {
        pipelineLayoutId = combineHash64(pipelineLayoutId, recluseHashFast(&description.ids[i], sizeof(DescriptorSetLayout::Id)));
    }
    auto it = m_pipelineLayouts.find(pipelineLayoutId);
    if (it != m_pipelineLayouts.end())
    {
        it->second.add();
        layout = &it->second.get();
    }
    else 
    {
        VkPipelineLayout l = createPipelineLayout(device, description);
        m_pipelineLayouts.emplace(std::make_pair(pipelineLayoutId, PipelineLayout{ l }));
        layout = &m_pipelineLayouts.find(pipelineLayoutId)->second.get();
    }
    
    switch (description.pipelineDesc->info.type)
    {
        case PipelineType_Compute:
        case PipelineType_Graphics:
        case PipelineType_Mesh:
        case PipelineType_RayTrace:
        default: break;
    }
    return id;
}

ResultCode PipelineSystem::createPipelineCache(VulkanAdapter* adapter, VkDevice device)
{
    if (m_pipelineCache != VK_NULL_HANDLE)
        return RecluseResult_InvalidArgs;

    FileBufferData buffer;
    ResultCode err = File::readFrom(&buffer, m_pipelineCacheFilePath, File::NullTerminate);
    Bool valid = false;

    if (err == RecluseResult_Ok)
    {
        CacheHeader header = { };
        memcpy(&header, buffer.data(), sizeof(CacheHeader));
        VkPhysicalDeviceProperties props = VulkanAdapter::gatherProperties(adapter->get());

        valid = isCacheCompatible(header, props);
    }

    // Create the pipeline cache. If none exists, create an empty cache.
    VkPipelineCacheCreateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
    info.pNext = nullptr;
    info.flags = 0;
    info.initialDataSize = valid ? buffer.size() : 0;
    info.pInitialData = valid ? buffer.data() : nullptr;

    VkResult result = vkCreatePipelineCache(device, &info, nullptr, &m_pipelineCache);

    return result;
}

Bool PipelineSystem::isCacheCompatible(const CacheHeader& header, const VkPhysicalDeviceProperties& props)
{
    for (size_t i = 0; i < VK_UUID_SIZE; ++ i)
    {
        if (header.pipelineUUID[i] != props.pipelineCacheUUID[i])
            return false;
    }
    return header.version == pipelineCacheVersion;
}

VkPipelineLayout PipelineSystem::createPipelineLayout(VkDevice device, const Description& desc)
{
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipelineLayoutCreateInfo layoutCi = { };
    layoutCi.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layoutCi.setLayoutCount = desc.numLayouts;
    layoutCi.pSetLayouts = desc.layouts;
    layoutCi.flags = 0;
    VkResult result = vkCreatePipelineLayout(device, &layoutCi, nullptr, &layout);
    R_ASSERT(result == VK_SUCCESS);
    return layout;
}
} // Vulkan
} // RenderApi
} // Recluse