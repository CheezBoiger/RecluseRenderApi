#ifndef RECLUSE_VULKAN_DEVICE_HPP
#define RECLUSE_VULKAN_DEVICE_HPP

#pragma once

#include "VulkanCommon.hpp"
#include "VulkanSwapchain.hpp"
#include "VulkanResource.hpp"
#include "VulkanAllocator.hpp"
#include "VulkanPipeline.hpp"
#include "VulkanDescriptorPool.hpp"

#include <Recluse/RenderApi/Adapter.hpp>
#include <Recluse/RenderApi/Device.hpp>

#include <RecluseRenderApi_exports.hpp>
#include <vector>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <mutex>
#include <atomic>

namespace Recluse {
namespace RenderApi {
namespace Vulkan {

class VulkanAdapter;

class RecluseRenderApi_PUBLIC_API VulkanDevice : public Device
{
public:
    struct QueueProperties
    {
        typedef uint Index;
        const static Index kBadIndex = ~0;
        Index familyIndex = kBadIndex;
        Index queueIndex = kBadIndex;
    };

    struct QueueIndices
    {
        QueueProperties graphics;
        QueueProperties compute;
        QueueProperties copy;
    };

    VulkanDevice(VulkanAdapter* adapter = nullptr, 
        VkDevice device = VK_NULL_HANDLE, 
        const QueueIndices& indices = { }, 
        Bool enablePipelineCaching = false, 
        const char* pipelineCacheFilePath = nullptr);

    ~VulkanDevice();

    VulkanDevice(const VulkanDevice&) = delete;
    VulkanDevice& operator=(const VulkanDevice&) = delete;
    
    VulkanDevice(VulkanDevice&&) = default;
    VulkanDevice& operator=(VulkanDevice&&) = default;

    virtual Resource*       createResource(const Resource::Description& description, 
        void* pInitialData, uint initialSizeBytes) override;
    virtual Pipeline        createPipeline(const PipelineDescription& description) override;
    virtual DescriptorLayoutHandle createDescriptorLayout(const DescriptorTableLayout* entries, uint count) override;
    virtual ResultCode      freeDescriptorLayout(DescriptorLayoutHandle layout) override;
    virtual PersistentResourceTable createPersistentResourceTable(DescriptorLayoutHandle layout, const ResourceView* views, uint count) override;
    virtual PersistentSamplerTable createPersistentSamplerTable(DescriptorLayoutHandle layout, const SamplerId* samplers, uint count) override;
    virtual ResultCode      freePersistentResourceTable(PersistentResourceTable table) override;
    virtual ResultCode      freePersistentSamplerTable(PersistentSamplerTable table) override;
    virtual SamplerId       createSampler(const SamplerDescription& description) override;
    virtual ResultCode      freeSampler(SamplerId sampler) override;
    virtual Fence           createFence() override;

    // Create a swapchain for presentation. Requires a created queue for this.
    virtual Swapchain*      createSwapchain(const Swapchain::Description& description) override;

    virtual ResultCode      freeSwapchain(Swapchain* swapchain) override;
    virtual ResultCode      freePipeline(Pipeline pipeline) override;
    virtual ResultCode      freeFence(Fence fence) override;
    virtual ResultCode      freeResource(Resource* resource) override;

    virtual FrameProcess*   createFrameProcess(const FrameProcess::Description& description) override;
    virtual ResultCode      freeFrameProcess(FrameProcess* frameProcess) override;
    virtual ResultCode      processFrame(FrameHandle frame) override;

    VkDevice                operator()() const { return m_device; }
    VkDevice                get() const { return m_device; }

    VulkanAdapter*          getAdapter() const { return m_adapter; }
    
    void                    release();

    VkQueue                 queryQueue(CommandQueueType queueType);
    bool                    ownsSwapchain(const Swapchain* swapchain) const;
    bool                    submissionFailed() const { return m_submissionFailed.load(); }
    void                    invalidateSubmissionState() { m_submissionFailed.store(true); }

    VkFence                 internalCreateFence(const VkFenceCreateInfo& ci); 
    void                    internalFreeFence(VkFence fence);

    const PipelineSystem&             getPipelineSystem() { return m_pipelineSystem; }
    const DescriptorSetLayoutSystem&  getLayoutSystem() { return m_descriptorSetLayoutSystem; }
    VkSampler               getSampler(SamplerId sampler) const {
        auto it = m_samplers.find(sampler);
        return it == m_samplers.end() ? VK_NULL_HANDLE : it->second;
    }
    const Descriptor*       findResourceView(ResourceView view) const;
    bool ownsResource(Resource* resource) const { return m_resourceMap.find(resource) != m_resourceMap.end(); }
    bool getPersistentResourceTable(PersistentResourceTable table, const PipelineLayout& layout, std::vector<ResourceView>& views) const;
    bool getPersistentSamplerTable(PersistentSamplerTable table, const PipelineLayout& layout, std::vector<SamplerId>& samplers) const;
    struct PersistentDescriptorAllocation {
        DescriptorPool pool;
        std::vector<VkDescriptorSet> sets;
    };
    using PersistentDescriptorKey = std::vector<U64>;
    std::mutex& persistentDescriptorMutex() const { return m_persistentMutex; }
    const std::vector<VkDescriptorSet>* findPersistentDescriptorSets(const PersistentDescriptorKey& key) const;
    void storePersistentDescriptorSets(PersistentDescriptorKey key, DescriptorPool&& pool, std::vector<VkDescriptorSet>&& sets) const;

private:
    VkDevice                m_device;
    VulkanAdapter*          m_adapter;

    // Individual FamilyInfo Maps.
    QueueIndices            m_queueIndices;

    VkQueue                 m_graphicsQueue;
    VkQueue                 m_computeQueue;
    VkQueue                 m_copyQueue;
    std::atomic<bool>       m_submissionFailed{false};

    std::map<VkSurfaceKHR, VulkanSwapchain>         m_swapchainMap;
    std::unordered_set<Resource*>                   m_resourceMap;
    std::unordered_map<SamplerId, VkSampler>        m_samplers;
    std::unordered_map<U64, std::vector<DescriptorTableLayout>> m_descriptorLayouts;
    template<typename T> struct PersistentTableData {
        std::vector<DescriptorTableLayout> layout;
        std::vector<T> entries;
    };
    std::unordered_map<U64, PersistentTableData<ResourceView>> m_persistentResources;
    std::unordered_map<U64, PersistentTableData<SamplerId>> m_persistentSamplers;
    mutable std::mutex m_persistentMutex;
    mutable std::map<PersistentDescriptorKey, PersistentDescriptorAllocation> m_persistentSets;
    void releasePersistentDescriptorSets(U64 tableId);

    PipelineSystem                                  m_pipelineSystem;
    DescriptorSetLayoutSystem                       m_descriptorSetLayoutSystem;
};
} // Vulkan
} // RenderApi
} // Recluse
#endif // RECLUSE_VULKAN_DEVICE_HPP