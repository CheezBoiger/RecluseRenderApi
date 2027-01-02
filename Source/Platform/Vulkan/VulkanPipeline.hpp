//
#ifndef RECLUSE_VULKAN_PIPELINE_HPP
#define RECLUSE_VULKAN_PIPELINE_HPP 

#pragma once

#include <Recluse/RenderApi/Pipeline.hpp>
#include <Recluse/Utility.hpp>

#include "VulkanDescriptorPool.hpp"
#include "VulkanCommon.hpp"
#include "VulkanAllocator.hpp"

#include <unordered_map>
#include <map>
#include <tuple>

namespace Recluse {
namespace RenderApi {
namespace Vulkan {

class VulkanAdapter;

class PipelineLayout
{
public:
    typedef std::vector<DescriptorSetLayout::Id> Id;
    typedef std::tuple<DescriptorSetLayout::Id, VkDescriptorSetLayout> SetLayout;
    
    struct Description {
        
    };

    PipelineLayout(VkPipelineLayout layout = VK_NULL_HANDLE) : m_handle(layout) {}
    PipelineLayout(VkPipelineLayout layout, const VkDescriptorSetLayout* natives,
        const DescriptorSetLayout::Id* ids, uint count,
        const DescriptorTableLayout* entries, uint entryCount);
    void release(VkDevice device) {
        if (m_handle != VK_NULL_HANDLE) {
            vkDestroyPipelineLayout(device, m_handle, nullptr);
            m_handle = VK_NULL_HANDLE;
        }
    }

    uint numSets() const { return m_nativeLayouts.size(); }
    VkPipelineLayout getHandle() const { return m_handle; }
    const VkDescriptorSetLayout* natives() const { return m_nativeLayouts.data(); }
    DescriptorSetLayout::Id setId(uint i) const { return m_layoutIds[i]; }
    DescriptorSetLayout::Bind getBind(uint i) const { return m_tableBinds[i]; }
    uint numBinds() const { return static_cast<uint>(m_tableBinds.size()); }

private:
    VkPipelineLayout m_handle;
    std::vector<DescriptorSetLayout::Bind> m_tableBinds;
    std::vector<VkDescriptorSetLayout> m_nativeLayouts;
    std::vector<DescriptorSetLayout::Id> m_layoutIds;
};

struct PipelineHandle {
    typedef U64 Id;
    VkPipeline pipeline;
    PipelineType type;

    void release(VkDevice device) {
        if (pipeline != VK_NULL_HANDLE) {
            vkDestroyPipeline(device, pipeline, nullptr);
            pipeline = VK_NULL_HANDLE;
        }
    }
};


struct PipelineData
{
    VkPipeline          pipeline;
    PipelineLayout*     layout;
    PipelineLayout::Id  layoutId;
    VkPipelineBindPoint bindPoint;
    PipelineType type = PipelineType_Graphics;
    bool hasTaskShader = false;
    VkBuffer shaderTable = VK_NULL_HANDLE;
    Allocation shaderTableMemory;
    VkStridedDeviceAddressRegionKHR raygen = {}, miss = {}, hit = {};

    PipelineData(VkPipeline p = VK_NULL_HANDLE, PipelineLayout* l = nullptr, PipelineLayout::Id lid = {})
        : pipeline(p), layout(l), layoutId(lid) {}

    void release(VkDevice device, VulkanAllocator& allocator) {
        if (shaderTable) vkDestroyBuffer(device, shaderTable, nullptr);
        shaderTable = VK_NULL_HANDLE;
        allocator.free(shaderTableMemory);
        if (pipeline != VK_NULL_HANDLE) {
            vkDestroyPipeline(device, pipeline, nullptr);
            pipeline = VK_NULL_HANDLE;
        }
    }
};


struct PipelineOut
{
    VkPipeline handle = VK_NULL_HANDLE;
    PipelineLayout* layout = nullptr;
    VkPipelineBindPoint bindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    PipelineType type = PipelineType_Graphics;
    bool hasTaskShader = false;
    VkStridedDeviceAddressRegionKHR raygen = {}, miss = {}, hit = {};
    Bool isValid() const { return (handle != VK_NULL_HANDLE) && (layout != nullptr); }
};


class PipelineSystem
{
public:
    static const uint32_t pipelineCacheVersion;
    static VkPipelineBindPoint resolveBindPoint(PipelineType type) noexcept;

    struct Description {
        const PipelineDescription* pipelineDesc;
        const VkDescriptorSetLayout* layouts;
        const DescriptorSetLayout::Id* ids;
        uint numLayouts;
        const DescriptorTableLayout* entries;
        uint numEntries;
    };

    PipelineSystem(VulkanAdapter* adapter, VkDevice device, Bool enableCaching = false, const char* cacheFilePath = nullptr)
        : m_pipelineCache(VK_NULL_HANDLE)
        , m_enablePipelineCaching(enableCaching)
        , m_pipelineCacheFilePath(cacheFilePath ? cacheFilePath : "") {
        if (m_enablePipelineCaching) {
            createPipelineCache(adapter, device);
        }
    }

    PipelineSystem(const PipelineSystem&) = delete;
    PipelineSystem& operator=(const PipelineSystem&) = delete;

    PipelineSystem(PipelineSystem&& other) noexcept;
    PipelineSystem& operator=(PipelineSystem&& other) noexcept;

    void        release(VkDevice device, VulkanAllocator& allocator);

    PipelineId  createPipeline(VkDevice device, VkPhysicalDevice physicalDevice, VulkanAllocator& allocator, const Description& desc, Bool cache);
    Bool        destroyPipeline(VkDevice device, VulkanAllocator& allocator, PipelineId id);

    ResultCode  cachePipeline(PipelineId id, Pipeline::StreamChunk* chunk);
    ResultCode  uncachePipeline(PipelineId id, Pipeline::StreamChunk* chunk);

    Bool        hasPipeline(PipelineId id) const { return m_pipelines.find(id) != m_pipelines.end(); }
    VkPipelineCache getCache() const { return m_pipelineCache; }

    PipelineOut getPipeline(PipelineId id) const {
        auto it = m_pipelines.find(id);
        if (it != m_pipelines.end()) {
            return { it->second.pipeline, it->second.layout, it->second.bindPoint, it->second.type, it->second.hasTaskShader,
                it->second.raygen, it->second.miss, it->second.hit };
        }
        return { VK_NULL_HANDLE, nullptr };
    }
private:
    struct CacheHeader {
        uint8_t pipelineUUID[VK_UUID_SIZE];
        uint32_t version;
    };
    ResultCode createPipelineCache(VulkanAdapter* adapter, VkDevice device);
    Bool isCacheCompatible(const CacheHeader& header, const VkPhysicalDeviceProperties& props);
    VkPipelineLayout createPipelineLayout(VkDevice device, const Description& description);

    VkPipeline createGraphicsPipeline(VkDevice device, const PipelineDescription::Data& description, VkPipelineLayout layout);
    VkPipeline createComputePipeline(VkDevice device, const PipelineDescription::Data& description, VkPipelineLayout layout);
    VkPipeline createRaytracePipeline(VkDevice device, const PipelineDescription::Data& description, VkPipelineLayout layout);
    VkPipeline createMeshPipeline(VkDevice device, const PipelineDescription::Data& description, VkPipelineLayout layout);

    std::map<PipelineLayout::Id, ref_t<PipelineLayout>>                       m_pipelineLayouts;
    std::unordered_map<PipelineId, PipelineData>                              m_pipelines;

    VkPipelineCache m_pipelineCache;
    Bool m_enablePipelineCaching;
    std::string m_pipelineCacheFilePath;
};
} // Vulkan
} // RenderApi
} // Recluse
#endif // RECLUSE_VULKAN_PIPELINE_HPP