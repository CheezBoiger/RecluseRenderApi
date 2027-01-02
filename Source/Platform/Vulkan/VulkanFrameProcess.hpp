#ifndef RECLUSE_VULKAN_FRAME_PROCESS_HPP
#define RECLUSE_VULKAN_FRAME_PROCESS_HPP

#pragma once

#include <Recluse/Threading/ThreadPool.hpp>
#include <Recluse/RenderApi/Device.hpp>
#include <Recluse/Structures/LifetimeCache.hpp>
#include <Recluse/Memory/MemoryArena.hpp>
#include <Recluse/Threading/Threading.hpp>

#include "VulkanCommon.hpp"
#include "VulkanDevice.hpp"
#include "VulkanResource.hpp"
#include "VulkanDescriptorPool.hpp"
#include "VulkanPipeline.hpp"

#include <vector>
#include <memory>

namespace Recluse {
namespace RenderApi {
namespace Vulkan {

class VulkanSwapchain;
class VulkanFrameProcess;

struct CommandPoolContext
{
    struct CommandPool
    {
        enum PoolType {
            PoolType_Dynamic,
            PoolType_Persistent,
            PoolType_Count,
        };

        VkCommandPool                   pool[PoolType_Count];
        lifetime_cache<CommandList::Id, VkCommandBuffer> persistentCommandBuffers;
        std::vector<VkCommandBuffer> commandbuffers;
        uint currentCbIndex;
        VkCommandBufferLevel level;

        void                        initialize(VkDevice device, VkCommandBufferLevel level, uint familyIndex);
        void                        reset(VkDevice device);
        void                        release(VkDevice device);
        VkCommandBuffer*            obtainCommandBuffers(VkDevice device, 
                                            uint numRequested, uint numOverflowCount);
        VkCommandBuffer             obtainPersistentCommandBuffer(VkDevice device, CommandList::Id id);
            
    };

    CommandPool            primary;
    CommandPool            secondary;


    void initialize(VkDevice device, uint familyIndex);
    void release(VkDevice device);
    void reset(VkDevice device);

    VkCommandBuffer                 obtainCommandBuffer(VkDevice device, 
                                        CommandType type, Instance instance);
    VkCommandBuffer*                obtainCommandBuffers(VkDevice device, 
                                        CommandType type, Instance instance, uint numBuffers);
        
private:
};

struct DescriptorPoolContext
{
    std::vector<DescriptorPool> dynamic;
};

struct ThreadContext
{
    DescriptorPoolContext descriptorPoolContext;
    std::map<VulkanDevice::QueueProperties::Index, CommandPoolContext> commandPools;
    void initialize(VkDevice device, const VulkanDevice::QueueIndices& queueIndices);
    void release(VkDevice device);
    void reset(VkDevice device);
};

struct FrameStream
{
    UPtr baseAddress;
    uint sizeBytes;
    std::vector<VkFence> fences;
    std::vector<VkFence> submittedFences;
    bool processed = false;
    bool awaitingProcessing = false;
    U64 serial = 0;
};

struct AccelerationBuildBuffer
{
    VkBuffer buffer = VK_NULL_HANDLE;
    Allocation allocation;
    VkDeviceAddress address = 0;
    void* mappedData = nullptr;
};

struct GlobalContext
{
    MutexGuard                                                      secondaryCommandBufferMutex;
    std::map<CommandList::Id, VkCommandBuffer>                      secondaryCommandBufferMap;
};

struct Frame
{
    arena_allocator<R_KB(4), false, 0>                              scratch;
    arena_allocator<R_KB(4), false, 0>                              frameMemory;
    FrameStream                                                     frameStream;
    std::map<U64, ThreadContext>                                    threadContexts;
    VkSemaphore                                                     frameSemaphore;
    // Used by waitForQueue, and reused once the frame's fences are signaled.
    std::vector<VkSemaphore>                                        queueSemaphores;
    uint                                                            numQueueSemaphoresUsed = 0;
    GlobalContext globalContext;
    TransientAllocator                                              transient;
    std::vector<AccelerationBuildBuffer>                            accelerationBuildBuffers;
    void                                                            reset(VkDevice device);
};

struct StateTracker
{
    GlobalContext&                      global;
    VkCommandBuffer                     commandbuffer;
    CommandPoolContext&                 commandPoolContext;
    DescriptorPoolContext&              descriptorPoolContext;
    const PipelineSystem&               pipelineSystem;
    const DescriptorSetLayoutSystem&    descriptorSetLayoutSystem;
    const VulkanDevice&                 device;
    uint                                queueFamilyIndex;
    U64                                 frameSerial;
    VulkanFrameProcess&                 frameProcess;
    VkQueueFlags                        queueFlags;
};

class VulkanCommandListEncoder
{
public:
    VulkanCommandListEncoder(VkDevice device) 
        : m_device(device)
        , m_isInRenderPass(false)
    { }

    VkResult encode(const CommandStreamChunk& chunk, StateTracker& tracker);
    VkResult operator()(const CommandStreamChunk& chunk, StateTracker& tracker) { return encode(chunk, tracker); }
    const std::unordered_map<VulkanAccelerationStructure*, AccelerationBuildState>& buildStates() const { return m_buildStates; }
private:
    using CommandEncodeFn = void (VulkanCommandListEncoder::*)(const CommandStreamChunk&, UPtr, StateTracker&);

    void encodeBegin(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker);
    void encodeEnd(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker);
    void encodeBeginLabel(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker);
    void encodeEndLabel(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker);
    void encodeBarrierTransition(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker);
    void encodeExecuteBundles(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker);
    void encodeClearRenderTarget(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker);
    void encodeClearDepthStencil(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker);
    void encodeBindRenderTargets(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker);
    void encodeBindPipeline(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker);
    void encodeBindResourceTable(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker);
    void encodeBindSamplerTable(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker);
    void encodeBindPersistentResourceTable(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker);
    void encodeBindPersistentSamplerTable(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker);
    void encodeDispatch(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker);
    void encodeDispatchMesh(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker);
    void encodeDispatchRays(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker);
    void encodeBuildAccelerationStructure(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker);
    void encodeDraw(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker);
    void encodeDrawIndexed(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker);
    void encodeDrawIndirect(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker);
    void encodeDrawIndexedIndirect(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker);
    void encodeDispatchMeshIndirect(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker);
    void encodeIndirectDraw(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker, bool indexed);
    bool validateIndirectBuffer(StateTracker& tracker, Resource* resource, U64 offset, U32 count, U32 stride, U32 argumentSize);
    void encodeBindVertexBuffer(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker);
    void encodeBindIndexBuffer(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker);
    void encodeSetViewport(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker);
    void encodeSetScissor(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker);

    void encodeCopyBuffer(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker);
    void encodeAllocateConstantBuffer(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker);
    void encodeCopyResource(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker);

    bool prepareCopy(const CommandStreamChunk& chunk, StateTracker& tracker, Resource* destination, Resource* source);
    void flushBarriers(StateTracker& tracker);
    bool bindDescriptors(StateTracker& tracker);

    void endRenderPass(StateTracker& tracker);
    void beginRenderPass(StateTracker& tracker, UPtr renderpassAddress);
    Bool isInRenderPass() const { return m_isInRenderPass; }
    void setInRenderPass(Bool inRenderPass) { m_isInRenderPass = inRenderPass; }

    VkDevice m_device;
    Bool m_isInRenderPass;
    PipelineOut m_currentPipeline;
    std::vector<ResourceView> m_resourceTable;
    // Constant buffers allocated by the command list being encoded.
    std::unordered_map<ResourceView, VkDescriptorBufferInfo> m_constantBuffers;
    std::unordered_map<VulkanAccelerationStructure*, AccelerationBuildState> m_buildStates;
    std::vector<SamplerId> m_samplerTable;
    U64 m_persistentResourceTable = 0;
    U64 m_persistentSamplerTable = 0;
    bool m_descriptorsDirty = true;
    VkResult m_result = VK_SUCCESS;
    VkImageAspectFlags m_depthStencilAspects = 0;
    VkExtent2D m_renderExtent = {};
    U64 m_indexBufferSize = 0;
    U64 m_indexBufferOffset = 0;
    U32 m_indexElementSize = 0;

    struct PipelineStage
    {
        VkPipelineStageFlags srcStageFlags;
        VkPipelineStageFlags dstStageFlags;
            
        bool operator==(const PipelineStage& stage) const 
        {
            return (srcStageFlags == stage.srcStageFlags) && (dstStageFlags == stage.dstStageFlags);
        }
        
        bool operator!=(const PipelineStage& stage) const
        {
            return !(*this == stage);
        }

        bool operator()(const PipelineStage& stage) const 
        {
            return (*this == stage);
        }
    };

    struct PipelineStageHasher
    {
        size_t operator()(const PipelineStage& key) const {
            return ((std::hash<uint32_t>()(key.srcStageFlags) ^ (std::hash<uint32_t>()(key.srcStageFlags) << 1)) >> 1);
        }
    };

    struct Barriers
    {
        std::vector<VkImageMemoryBarrier> imageBarriers;
        std::vector<VkBufferMemoryBarrier> bufferBarriers;

        Barriers() : imageBarriers(), bufferBarriers() { }
    };

    std::unordered_map<PipelineStage, Barriers, PipelineStageHasher>   barriers;
};

class VulkanFrameProcess : public FrameProcess
{
    class CommandPool;
public:
    static const uint kNumMaxSignalSemaphores   = 1;
    static const uint kNumMaxWaitSemaphores     = 1;
    static const uint kNumMaxSignalFences       = 1;

    enum SubmitType 
    {
        SubmitType_CommandBuffers,
        SubmitType_Present,
        SubmitType_Sync,
    };

    VulkanFrameProcess(VulkanDevice* device = nullptr, const VulkanDevice::QueueIndices& queueIndices = { }, const FrameProcess::Description& description = { });

    void                        beginFrame(const FrameDescription& frame) override;
    FrameHandle                 endFrame() override;

    ResultCode                  onSubmitCommandLists(CommandQueueType type, CommandList** lists, uint numLists) override;
    ResultCode                  waitForQueue(CommandQueueType waitingQueue, CommandQueueType signalingQueue) override;
    ResultCode                  waitForFences(Fence* fences, uint numFences) override;
    ResultCode                  signalFences(Fence* fences, uint numFences) override;
    ResultCode                  waitIdle() override;
    void                        release();
    bool                        ownsFrame(FrameHandle handle) const;
    bool                        hasUnprocessedFrames() const;

    // Host visible memory which is only valid for the active frame. Thread safe.
    virtual TransientAllocation allocateTransient(VkDeviceSize sizeBytes, VkDeviceSize alignment);
    AccelerationBuildBuffer allocateAccelerationBuildBuffer(VkDeviceSize sizeBytes, VkDeviceSize alignment, bool hostVisible);

private:
    void releaseAccelerationBuildBuffers(Frame& frame);

    uint currentFrameIndex() const { return m_currentFrameIndex; }

    void initialize();
    uint queryFamilyIndex(CommandQueueType type);
    void fillPresent(Frame& frame, VulkanSwapchain* swapchain);
    void fillWaitSemaphores(Frame& frame, CommandQueueType type, VkSemaphore* semaphores, uint numSemaphores);
    void fillSignalSemaphores(Frame& frame, CommandQueueType type, VkSemaphore* semaphores, uint numSemaphores);
    bool ensureGraphicsSubmission(Frame& frame);

    std::vector<Frame>                  m_frames;
    uint                                m_currentFrameIndex;
    uint                                m_maxFramesInFlight;
    ThreadPool                          m_workerPool;
    VulkanDevice*                       m_device;
    VulkanDevice::QueueIndices          m_queueIndices;
    VulkanSwapchain*                    m_swapchainRef;
    bool                                m_frameReady = false;
    std::mutex                          m_transientMutex;
    std::unique_ptr<memory_arena>       m_emptyFrameArena;
    std::unique_ptr<CommandList>        m_emptyFrameList;
};
} // Vulkan
} // RenderApi
} // Recluse
#endif // RECLUSE_VULKAN_FRAME_PROCESS_HPP