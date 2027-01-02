#ifndef RECLUSE_VULKAN_DEVICE_HPP
#define RECLUSE_VULKAN_DEVICE_HPP

#pragma once

#include "VulkanCommon.hpp"
#include "VulkanSwapchain.hpp"
#include "VulkanResource.hpp"
#include "VulkanAllocator.hpp"
#include "VulkanAccelerationStructure.hpp"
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
#include <functional>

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
        const char* pipelineCacheFilePath = nullptr,
        Bool enableRayTracing = false,
        Bool enableHdrMetadata = false);

    ~VulkanDevice();

    VulkanDevice(const VulkanDevice&) = delete;
    VulkanDevice& operator=(const VulkanDevice&) = delete;
    
    VulkanDevice(VulkanDevice&&) = default;
    VulkanDevice& operator=(VulkanDevice&&) = default;

    virtual Resource*       createResource(const Resource::Description& description, 
        void* pInitialData, uint initialSizeBytes) override;
    AccelerationStructure* createAccelerationStructure(const AccelerationStructureDescription& description) override;
    ResultCode freeAccelerationStructure(AccelerationStructure* accelerationStructure) override;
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

    ResultCode querySwapchainCapabilities(WindowHandle window, Swapchain::Capabilities& capabilities,
        ResourceUsageFlags usage = ResourceUsage_RenderTarget) override;

    // Create a swapchain for presentation. Requires a created queue for this.
    virtual Swapchain*      createSwapchain(const Swapchain::Description& description) override;

    virtual ResultCode      freeSwapchain(Swapchain* swapchain) override;
    virtual ResultCode      freePipeline(Pipeline pipeline) override;
    virtual ResultCode      freeFence(Fence fence) override;
    virtual ResultCode      freeResource(Resource* resource) override;

    virtual FrameProcess*   createFrameProcess(const FrameProcess::Description& description) override;
    virtual ResultCode      freeFrameProcess(FrameProcess* frameProcess) override;
    virtual ResultCode      processFrame(FrameHandle frame) override;
    virtual ResultCode      copyBuffer(Resource* destination, Resource* source, U64 sizeBytes = 0,
        U64 destinationOffset = 0, U64 sourceOffset = 0) override;
    virtual ResultCode      copyResource(Resource* destination, Resource* source) override;

    VulkanAllocator&        getAllocator() { return m_allocator; }
    virtual MemoryStatistics getMemoryStatistics() const;
    std::vector<uint32_t>   getQueueFamilyIndices() const;

    // Frame tracking, used to defer the destruction of freed resources until the GPU is done with them.
    U64                     beginTrackedFrame();
    void                    submitTrackedFrame(U64 serial, const std::vector<VkFence>& fences);
    // Must be called before the fences of a submitted frame are destroyed.
    void                    retireTrackedFrame(U64 serial);
    void                    collectRetiredResources();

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
    // Freed resources are still found while encoding a frame that was begun before they were freed.
    const Descriptor*       findResourceView(ResourceView view, U64 frameSerial = ~0ull) const;
    bool                    ownsResource(Resource* resource, U64 frameSerial = ~0ull) const;
    VulkanAccelerationStructure* findAccelerationStructure(AccelerationStructure* structure) const;
    bool getPersistentResourceTable(PersistentResourceTable table, const PipelineLayout& layout, std::vector<ResourceView>& views) const;
    bool getPersistentSamplerTable(PersistentSamplerTable table, const PipelineLayout& layout, std::vector<SamplerId>& samplers) const;
    struct PersistentDescriptorAllocation {
        size_t poolIndex = 0;
        std::vector<VkDescriptorSet> sets;
    };
    using PersistentDescriptorKey = std::vector<U64>;
    // The persistent descriptor cache and its pools are synchronized internally; callers never hold the lock.
    // Copies the cached sets into setsOut. Returns false when the key is not cached.
    bool findPersistentDescriptorSets(const PersistentDescriptorKey& key, std::vector<VkDescriptorSet>& setsOut) const;
    VkResult allocatePersistentDescriptorSets(const DescriptorPool::Description& description, uint count,
        const VkDescriptorSetLayout* layouts, std::vector<VkDescriptorSet>& sets, size_t& poolIndex) const;
    VkResult freePersistentDescriptorSets(size_t poolIndex, std::vector<VkDescriptorSet>& sets) const;
    // Caches fully written sets. If another thread cached the key first, the given sets are freed and
    // replaced with the cached ones, so the caller can always bind what it holds afterwards.
    void storePersistentDescriptorSets(PersistentDescriptorKey key, size_t poolIndex, std::vector<VkDescriptorSet>& sets) const;
    size_t persistentDescriptorPoolCount() const;

private:
    friend class VulkanSwapchain;
    PFN_vkSetHdrMetadataEXT getSetHdrMetadata() const { return m_setHdrMetadata; }
    uint32_t graphicsQueueFamily() const { return m_queueIndices.graphics.familyIndex; }

    // Records and submits a one-off command buffer, then waits for the GPU to finish it.
    ResultCode              submitImmediate(const std::function<bool(VkCommandBuffer)>& record);

    std::mutex              m_queueMutex;   // Queues require external synchronization.
    VkDevice                m_device;
    VulkanAdapter*          m_adapter;
    Bool                    m_enableRayTracing;
    PFN_vkSetHdrMetadataEXT  m_setHdrMetadata = nullptr;

    // Individual FamilyInfo Maps.
    QueueIndices            m_queueIndices;

    VkQueue                 m_graphicsQueue;
    VkQueue                 m_computeQueue;
    VkQueue                 m_copyQueue;
    std::atomic<bool>       m_submissionFailed{false};

    std::map<VkSurfaceKHR, VulkanSwapchain>         m_swapchainMap;
    std::unordered_set<Resource*>                   m_resourceMap;
    std::unordered_set<VulkanAccelerationStructure*> m_accelerationStructures;

    struct RetiredResource {
        U64         serial;     // Last frame which may reference the resource.
        Resource*   resource;
    };
    struct TrackedFrame {
        bool                    submitted = false;
        std::vector<VkFence>    fences;
    };
    VulkanAllocator                                 m_allocator;
    std::vector<RetiredResource>                    m_retiredResources;
    std::map<U64, TrackedFrame>                     m_trackedFrames;
    U64                                             m_frameSerial = 0;
    mutable std::mutex                              m_resourceMutex;    // Guards the resources and tracked frames.
    std::unordered_map<SamplerId, VkSampler>        m_samplers;
    std::unordered_map<U64, std::vector<DescriptorTableLayout>> m_descriptorLayouts;
    template<typename T> struct PersistentTableData {
        std::vector<DescriptorTableLayout> layout;
        std::vector<T> entries;
    };
    std::unordered_map<U64, PersistentTableData<ResourceView>> m_persistentResources;
    std::unordered_map<U64, PersistentTableData<SamplerId>> m_persistentSamplers;
    // Guards the persistent tables' descriptor cache and pools. Leaf lock: never take other locks while holding it.
    mutable std::mutex m_persistentMutex;
    mutable std::map<PersistentDescriptorKey, PersistentDescriptorAllocation> m_persistentSets;
    mutable std::vector<DescriptorPool> m_persistentPools;
    // The functions below require m_persistentMutex to be held.
    VkResult releasePersistentDescriptorSets(U64 tableId);
    VkResult freePersistentDescriptorSetsLocked(size_t poolIndex, std::vector<VkDescriptorSet>& sets) const;

    PipelineSystem                                  m_pipelineSystem;
    DescriptorSetLayoutSystem                       m_descriptorSetLayoutSystem;
};
} // Vulkan
} // RenderApi
} // Recluse
#endif // RECLUSE_VULKAN_DEVICE_HPP