#ifndef RECLUSE_RENDER_API_RENDER_DEVICE_HPP
#define RECLUSE_RENDER_API_RENDER_DEVICE_HPP

#include <Recluse/Types.hpp>

#include <Recluse/RenderApi/Common.hpp>
#include <Recluse/RenderApi/Swapchain.hpp>
#include <Recluse/RenderApi/Pipeline.hpp>
#include <Recluse/RenderApi/Resource.hpp>
#include <Recluse/RenderApi/AccelerationStructure.hpp>
#include <Recluse/RenderApi/Queue.hpp>

namespace Recluse {
namespace RenderApi {

class Queue;
class CommandList;

typedef UPtr FrameHandle;

// FrameProcess is an object that handles the process of a frame, essential for 
// managing the structure of the overall rendering process.
class FrameProcess
{
public:

    struct FrameDescription
    {
        // The swapchain to process.
        Swapchain* swapchain = nullptr;
    };

    struct Description
    {
        // The max number of frames that can be in process on the device.
        uint maxFramesInFlight;

        // The number of threads that can process a certain number of command lists at a time.
        // Usually intended to work in parallel as much as possible.
        uint numCommandListJobThreads;
    };

    // Submit command lists to the frame process, must be called while frame has begun processing.
    RecluseRenderApi_PUBLIC_API ResultCode  submitCommandLists(CommandQueueType type, CommandList** lists, uint numCommandLists);

    // Begins a frame to process.
    virtual void                            beginFrame(const FrameDescription& frameDescription) = 0;

    // Ends a frame and returns a handle for Device::processFrame. Process
    // handles in recording order before reusing a frame slot or freeing this
    // process. A handle becomes invalid when its frame slot is recycled.
    virtual FrameHandle                     endFrame() = 0;

    // Makes command lists submitted to waitingQueue after this call wait on the GPU for
    // everything previously submitted to signalingQueue, including work from earlier frames.
    // Without this, work on different queues is unordered and may overlap. Call it while a
    // frame has begun; it does not stall the CPU.
    virtual ResultCode                      waitForQueue(CommandQueueType waitingQueue, CommandQueueType signalingQueue) = 0;

    // Waits for any fences in the process.
    virtual ResultCode                      waitForFences(Fence* fences, uint numFences) = 0;

    // 
    virtual ResultCode                      signalFences(Fence* fences, uint numFences) = 0;
    
    virtual ResultCode                      waitIdle() = 0;

protected:
    virtual ResultCode                      onSubmitCommandLists(CommandQueueType type, CommandList** lists, uint numCommandLists) = 0;
};

// Device is the logical instance that is created by the physical device itself (the adapter.)
class Device
{
public:
    struct Description
    {
        B32                 enableMeshShaders : 1;
        B32                 enableRayTracing : 1;
        B32                 enableVariableRateShading : 1;
        B32                 enableSamplerFeedback : 1;
        B32                 enablePipelineCaching : 1;
        B32                 reserved : 23;
        CommandQueueType*   queueTypes;
        u32                 queueTypeCount;
        const char*         pipelineCacheFilePath;
    };

    virtual ~Device() { }

    virtual FrameProcess*   createFrameProcess(const FrameProcess::Description& description = { }) = 0;
    // Vulkan supports buffers and single-mip 2D textures. Initial data currently
    // requires a host-visible buffer; fill textures and device-only buffers by copying
    // from a staging buffer (copyResource).
    virtual Resource*       createResource(const Resource::Description& description, void* pInitialData = nullptr, uint initialSizeBytes = 0) = 0;
    // Returns null when unsupported or when the description is invalid.
    virtual RecluseRenderApi_PUBLIC_API AccelerationStructure* createAccelerationStructure(const AccelerationStructureDescription& description);
    virtual RecluseRenderApi_PUBLIC_API ResultCode freeAccelerationStructure(AccelerationStructure* accelerationStructure);
    virtual Pipeline        createPipeline(const PipelineDescription& description) = 0;

    // Entries are copied. The handle can be freed after pipeline creation.
    virtual DescriptorLayoutHandle createDescriptorLayout(const DescriptorTableLayout* entries, uint count) = 0;
    virtual ResultCode      freeDescriptorLayout(DescriptorLayoutHandle layout) = 0;

    // Immutable device-owned snapshots. Their complete layout must match the
    // pipeline. Keep each table alive until all referencing command lists have
    // been encoded and submitted; freeing a table waits for GPU completion.
    // Referenced resources and samplers cannot be freed while the table exists.
    // Vulkan does not permit swapchain views in persistent tables. Externally
    // synchronize table creation and destruction with encoding and submission.
    virtual PersistentResourceTable createPersistentResourceTable(DescriptorLayoutHandle layout, const ResourceView* views, uint count) = 0;
    virtual PersistentSamplerTable createPersistentSamplerTable(DescriptorLayoutHandle layout, const SamplerId* samplers, uint count) = 0;
    virtual ResultCode      freePersistentResourceTable(PersistentResourceTable table) = 0;
    virtual ResultCode      freePersistentSamplerTable(PersistentSamplerTable table) = 0;

    // Zero is an invalid sampler. Keep it alive until command encoding and GPU use finish.
    virtual SamplerId       createSampler(const SamplerDescription& description) = 0;
    virtual ResultCode      freeSampler(SamplerId sampler) = 0;

    virtual Fence           createFence() = 0;

    // Query current window capabilities without creating a swapchain. Empty formats
    // means no renderable presentation pairs; errors clear the output and are reported.
    // Requery after display/settings changes; creation can still fail if capabilities change.
    virtual RecluseRenderApi_PUBLIC_API ResultCode querySwapchainCapabilities(WindowHandle window,
        Swapchain::Capabilities& capabilities, ResourceUsageFlags usage = ResourceUsage_RenderTarget);

    // Create a swapchain for presentation. Requires a created queue for this.
    virtual Swapchain*      createSwapchain(const Swapchain::Description& description) = 0;

    // Keep a swapchain alive until all frames referring to it are submitted.
    virtual ResultCode      freeSwapchain(Swapchain* swapchain) = 0;
    // The caller must wait until encoding and GPU use of the pipeline finish.
    virtual ResultCode      freePipeline(Pipeline pipeline) = 0;

    virtual ResultCode      freeFrameProcess(FrameProcess* frameProcess) = 0;
    virtual ResultCode      freeFence(Fence fence) = 0;
    // The caller must wait for CPU-side command encoding to finish before freeing.
    virtual ResultCode      freeResource(Resource* resource) = 0;
    
    // Immediate copies, which need no command list and return once the GPU has finished, so
    // staging resources can be freed right away. Resource states are handled internally; see
    // CommandList::copyResource for the supported combinations. The resources must not be in use
    // by the GPU or by submitted frames that are still to be processed. During a frame, prefer
    // the CommandList copies, which do not stall.
    // Do not call while another thread is waiting for the device to become idle.
    virtual ResultCode      copyBuffer(Resource* destination, Resource* source, U64 sizeBytes = 0,
        U64 destinationOffset = 0, U64 sourceOffset = 0) = 0;
    virtual ResultCode      copyResource(Resource* destination, Resource* source) = 0;

    virtual ResultCode      processFrame(FrameHandle frame) = 0;
    
};
} // RenderApi
} // Recluse
#endif // RECLUSE_RENDER_API_RENDER_DEVICE_HPP