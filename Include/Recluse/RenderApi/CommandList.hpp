#ifndef RECLUSE_RENDER_API_RENDER_COMMANDLIST_HPP
#define RECLUSE_RENDER_API_RENDER_COMMANDLIST_HPP

#pragma once

#include <Recluse/RenderApi/Common.hpp>
#include <Recluse/Types.hpp>
#include <Recluse/Memory/MemoryArena.hpp>
#include <Recluse/RenderApi/Resource.hpp>
#include <Recluse/RenderApi/AccelerationStructure.hpp>

#include <RecluseRenderApi_exports.hpp>

#include <unordered_map>

namespace Recluse {
namespace RenderApi {

class Device;
class Pipeline;
class Resource;
class FrameProcess;

enum Instance : u8 
{ 
    // Command instance is dynamic, and is intended to be submitted once only per frame.
    // Should be reset after every use or frame.
    Instance_Dynamic, 
    // Command instance is static, and is intended to be recorded once and used for multiple 
    // submittals.
    Instance_Static 
};

enum CommandType : u8 
{
    // Command list is a primary list type. 
    CommandType_Primary, 
    // Command list type is a bundle, to be submitted and executed by a primary command list.
    CommandType_Bundle 
};

enum CommandListStatus
{
    CommandListStatus_Reset,
    CommandListStatus_Pending,
    CommandListStatus_Recording = CommandListStatus_Pending,
    CommandlistStatus_Closed,
    CommandListStatus_Ready = CommandlistStatus_Closed,
};

struct LocalResourceState
{
    ResourceState initialState;
    ResourceState currentState;
};

// Chunk defines the base and size of a chunk of commands.
struct CommandStreamChunk
{
    enum Flag : u8 {
        Flag_None = 0,
        Flag_InRenderPass = (1 << 0),
    };
    typedef u8 Flags;
    UPtr                baseAddress    = 0;
    U32                 sizeBytes      = 0;
    u16                 id;                 // Id of the command list that this chunk belongs to.
    Flags               flags;              // Flags for the chunk, such as if it is in a render pass or not.

    CommandType         type     : 2;       // Type of command list that this chunk belongs to.
    Instance            instance : 2;       // Instance of command list that this chunk belongs to.
    b8                  reserved : 4;       // Reserved for future use.
    UPtr                inheritanceDataAddress = 0;  // Address of the inheritance data for this chunk, if it is a bundle.
};

struct ResourceTransition
{
    Resource* resource;
    ResourceState newState;
};


struct BindingInput
{
    void* ptr;
    uint sizeBytes;
};

struct DrawInstancedIndirectArguments
{
    U32 vertexCount, instanceCount, firstVertex, firstInstance;
};

struct DrawIndexedInstancedIndirectArguments
{
    U32 indexCount, instanceCount, firstIndex;
    I32 baseVertex;
    U32 firstInstance;
};

struct DispatchMeshIndirectArguments
{
    U32 x, y, z;
};

// CommandList is actually a recorder, which handles command list generation from the application.
// This list is then processed by specific platforms without needing to do too many 
// vtable lookups per drawcall.
// The command list is not thread safe, and should be reset when it is dynamic.
class RecluseRenderApi_PUBLIC_API CommandList
{
public:

    typedef U16 Id;
    static const Id kBadId = ~0;

    struct BeginDescription
    {
        CommandType type;
        Instance instance;
    };

    CommandList(memory_arena& arena, size_t listSizeBytes = megabytes(8), size_t resourceSizeBytes = megabytes(2));

    CommandList(const CommandList&) = delete;
    CommandList& operator=(const CommandList&) = delete;

    CommandList(CommandList&& other);
    CommandList& operator=(CommandList&& other);

    void begin(const BeginDescription& beginDescription = { CommandType_Primary, Instance_Dynamic });
    void end();

    void clearRenderTarget(uint renderTargetIndex, const F32 clearColor[4], const Rect& rect);
    void clearDepthStencil(ClearFlags clearFlags, F32 clearDepth, U8 clearStencil, const Rect& rect); 

    void transitionResources(ResourceTransition* transitions, uint numTransitions);
    void transition(Resource* resource, ResourceState newState);

    void drawIndexedInstanced(uint indexCount, uint instanceCount, uint firstIndex, I32 baseVertex, uint firstInstance);
    void drawInstanced(uint vertexCount, uint instanceCount, uint baseVertex, uint baseInstance);
    void dispatch(U32 x, U32 y, U32 z);
    void dispatchMesh(U32 x, U32 y, U32 z);
    // Bind a ray tracing pipeline and its descriptor tables before dispatching.
    void dispatchRays(U32 width, U32 height, U32 depth);

    // Arrays are copied into list storage. Resources and structures must remain
    // alive through encoding and GPU completion. Updates are in-place.
    ResultCode buildBottomLevelAccelerationStructure(AccelerationStructure* destination,
        const AccelerationStructureTriangles* geometries, U32 geometryCount, Bool update = false);
    ResultCode buildTopLevelAccelerationStructure(AccelerationStructure* destination,
        const AccelerationStructureInstance* instances, U32 instanceCount, Bool update = false);

    // Copies require the source to be in ResourceState_CopySource and the destination in
    // ResourceState_CopyDestination, and both to remain alive through encoding and GPU use.
    // A sizeBytes of zero copies the rest of the source buffer.
    void copyBuffer(Resource* destination, Resource* source, U64 sizeBytes = 0, U64 destinationOffset = 0, U64 sourceOffset = 0);
    // Copies whole resources: buffer to buffer, image to image, or between a buffer and an image.
    // Image data in buffers is tightly packed, one array layer after another.
    void copyResource(Resource* destination, Resource* source);

    // Indirect buffers need ResourceUsage_IndirectBuffer and ResourceState_IndirectBuffer,
    // and must remain alive through encoding and GPU completion. Offsets are 4-byte aligned.
    // For multiple draws, stride is 4-byte aligned and at least the argument size; Vulkan
    // additionally requires multiDrawIndirect support and drawCount <= maxDrawIndirectCount.
    // Argument contents, including draw ranges and mesh workgroup limits, must be valid on the GPU.
    // On Vulkan, nonzero firstInstance requires the drawIndirectFirstInstance feature.
    void drawIndexedInstancedIndirect(Resource* buffer, U64 offset, U32 drawCount, U32 stride);
    void drawInstancedIndirect(Resource* buffer, U64 offset, U32 drawCount, U32 stride);
    void dispatchIndirect(Resource* buffer, U64 offset);
    // Executes one DispatchMeshIndirectArguments record.
    void dispatchMeshIndirect(Resource* buffer, U64 offset);

    // Bind render targets to the command list. This will bind the render targets to the command list, and will also bind the depth stencil if provided.
    void bindRenderTargets(ResourceView* renderTargets, U32 numRenderTargets, ResourceView depthStencil = 0);

    // Begin a render pass. This will begin a render pass, and will also bind the render targets and depth stencil if provided.
    void beginRenderPass();
    void endRenderPass();

    void bindPipeline(const Pipeline& pipeline);

    // Buffers must have the corresponding usage and remain alive through encoding and GPU use.
    void bindVertexBuffer(U32 binding, Resource* buffer, U64 offsetBytes = 0);
    void bindIndexBuffer(Resource* buffer, IndexType type, U64 offsetBytes = 0);

    // Viewport and scissor are dynamic pipeline state, and must both be set before drawing.
    // Bundles do not inherit them from the primary list, so a bundle that draws must set its own.
    void setViewport(const Viewport& viewport);
    void setScissor(const Rect& scissor);

    // Copies the table bytes into command-list storage. Snapshots last until
    // reset, including when instance is Static. Views and samplers must outlive
    // encoding and GPU use.
    void bindResourceTable(void* resourceTablePtr, uint sizeBytes, Instance instance = Instance_Dynamic);
    void bindSamplerTable(void* samplerTablePtr, uint sizeBytes, Instance instance = Instance_Dynamic);  // Binds a sampler table to the command list.
    // Persistent handles must remain valid through encoding and submission.
    void bindResourceTable(PersistentResourceTable table);
    void bindSamplerTable(PersistentSamplerTable table);

    void executeBundles(CommandList** bundles, U32 numBundles);

    // Labels and RGBA colors are copied. Scopes may nest, but must be balanced before end().
    // Vulkan emits them when Context::Description::enableDebugMarkers is enabled and supported.
    void beginLabel(const char* label, const F32 color[4]);
    void endLabel();

    // Allocates a constant buffer of at most 64 KB from command list memory, and returns a view for
    // resource tables bound by this list (not by other lists or bundles). It is valid until reset.
    // Write the constants through data before submitting the list, as they are copied to GPU
    // visible memory at submission. Static lists copy them again on every submission.
    // Returns zero on failure.
    ResourceView allocateConstantBuffer(U32 sizeBytes, void** data);
    // As above, initialized with a copy of constBufData.
    ResourceView allocateConstantBuffer(const void* constBufData, U32 sizeBytes);
    
    // Allocate a resource table for the command list. This is a table of resources that can be bound to the command list.
    // The allocation is temporary, and will be freed when the command list is reset. The resource table is used to bind resources to the command list.
    template<typename ResourceTableType>
    ResourceTableType* allocateResourceTable(U32 numTables = 1)
    {
        static_assert(alignof(ResourceTableType) <= 65535, "Resource table alignment is too large.");
        return static_cast<ResourceTableType*>(m_resourceAllocator.allocate(
            static_cast<U64>(numTables) * sizeof(ResourceTableType), static_cast<U16>(alignof(ResourceTableType))));
    }

    // Sampler table is a table of samplers that can be bound to the command list.
    // The allocation is temporary, and will be freed when the command list is reset. The sampler table is used to bind samplers to the command list.
    template<typename SamplerTableType>
    SamplerTableType* allocateSamplerTable(U32 numTables = 1)
    {
        static_assert(alignof(SamplerTableType) <= 65535, "Sampler table alignment is too large.");
        return static_cast<SamplerTableType*>(m_resourceAllocator.allocate(
            static_cast<U64>(numTables) * sizeof(SamplerTableType), static_cast<U16>(alignof(SamplerTableType))));
    }
    
    // Reset the command list, and free all resources allocated by the command list.
    void reset();

    Id getId() const { return m_id; }

    // Get the command list chunk
    const CommandStreamChunk& getPrimaryChunk() const { return m_primaryChunk; }

    // Gets the stream chunk to process. This is the raw bytes of the stream consisting of 
    // all commands that have been recorded.
    const CommandStreamChunk* getChunks() const;

    // Get the number of chunks that his command list holds.
    uint getNumChunks() const { return m_chunks.size(); }

    CommandListStatus getStatus() const { return m_status; }

    // Check if the resource is in the specified state.
    Bool isInResourceState(Resource* resource, ResourceState state) const;

private:
    friend class FrameProcess;

    ResultCode recordAccelerationStructureBuild(AccelerationStructure* destination, const void* input,
        U32 count, U32 elementSize, U16 alignment, Bool topLevel, Bool update);
    Bool isInRenderPass() const { return m_renderPassAddress != 0ull; }

    // 256 KB is a good preinitial size, and should be cautiously used for mainly
    // drawcalls. If we exceed so much, it is better to optimize the game itself, in order 
    // to reduce these calls. (batching would be highly beneficial.)
    LinearAllocator m_commandAllocator;
    std::vector<UPtr> m_initialTransitions; // Barrier addresses for resource transitions. This is used to track the addresses of the barriers that have been recorded in the command list.

    // Resource allocator for managing resources within the command list. This is static, for any resizing
    // we will need to reallocate the resource allocator as well. (Any existing handles
    // will be invalidated if it resizes.)
    LinearAllocator m_resourceAllocator;

    std::unordered_map<uint, LocalResourceState> m_localResourceStateMap;

    CommandStreamChunk m_primaryChunk;  // Primary chunk of the command list. This is the main chunk that holds all commands.

    // Chunk defines the overall size of the command list. These are bundles stored.
    std::vector<CommandStreamChunk> m_chunks;

    // Render command list id.
    Id m_id;

    // RenderPass address.
    UPtr m_renderPassAddress;

    U32 m_labelDepth = 0;

    // status of the command list.
    CommandListStatus m_status;

    memory_arena& m_arena;
};
} // RenderApi
} // Recluse
#endif // RECLUSE_RENDER_API_RENDER_COMMANDLIST_HPP