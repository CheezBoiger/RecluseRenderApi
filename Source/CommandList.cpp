//
#include <Recluse/RenderApi/CommandList.hpp>
#include <Recluse/RenderApi/Pipeline.hpp>
#include <Recluse/Threading/Threading.hpp>
#include <Recluse/RenderApi/Resource.hpp>
#include <Recluse/Messaging.hpp>

#include "Shared/CommandOps.hpp"

#include <cstring>

namespace Recluse {
namespace RenderApi {

static CommandList::Id kIdCounter = 0;
static MutexGuard idCounterGuard("RenderCommandListMutexCounter");

static CommandList::Id allocateCommandListId()
{
    // Get the id.
    ScopedLock _(idCounterGuard);
    return kIdCounter++;
}

CommandList::CommandList(memory_arena& arena, size_t listSizeBytes, size_t resourceSizeBytes)
    : m_id(kBadId)
    , m_status(CommandListStatus_Reset)
    , m_arena(arena)
    , m_renderPassAddress(0ull)
{
    m_id = allocateCommandListId();
    UPtr ptr = (UPtr)m_arena.allocate(listSizeBytes);
    R_ASSERT_FORMAT(ptr != 0, "Failed to allocate command memory for command list.");
    m_commandAllocator.initialize(ptr, listSizeBytes);

    ptr = (UPtr)m_arena.allocate(resourceSizeBytes);
    R_ASSERT_FORMAT(ptr != 0, "Failed to allocate resource memory for command list.");
    m_resourceAllocator.initialize(ptr, resourceSizeBytes);
}

void CommandList::begin(const CommandList::BeginDescription& beginDescription)
{
    R_ASSERT(m_status != CommandListStatus_Recording);
    R_ASSERT_FORMAT(m_primaryChunk.sizeBytes == 0, "Primary chunk is not empty, must be reset before recording!");
    if (m_primaryChunk.sizeBytes != 0) return;
    if (m_status == CommandListStatus_Recording) return;

    const size_t sizeBytes = sizeof(CommandHeader);

    CommandHeader* command = (CommandHeader*)m_commandAllocator.allocate(sizeBytes, 1u);
    command->opcode = CommandOpcode_Begin;
    command->size = 0;

    // Make a chunk and store for processing.
    CommandStreamChunk chunk;
    chunk.baseAddress   = (UPtr)command;
    chunk.sizeBytes     = sizeBytes;
    chunk.instance      = beginDescription.instance;
    chunk.type          = beginDescription.type;
    chunk.id            = m_id;

    m_status = CommandListStatus_Recording;

    m_primaryChunk = chunk;
}

void CommandList::end()
{
    R_ASSERT(m_status == CommandListStatus_Recording);
    if (m_status != CommandListStatus_Recording || m_labelDepth != 0)
    {
        R_ERROR("RenderApi", "Cannot end command list while not recording or with open debug labels.");
        return;
    }
    CommandHeader* command = (CommandHeader*)m_commandAllocator.allocate(sizeof(CommandHeader), 1u);
    command->opcode = CommandOpcode_End;
    command->size = 0;

    m_status = CommandListStatus_Ready;

    m_primaryChunk.sizeBytes += sizeof(CommandHeader);
}

void CommandList::beginLabel(const char* label, const F32 color[4])
{
    if (m_status != CommandListStatus_Recording || !label || !color || m_labelDepth == std::numeric_limits<U32>::max())
    {
        R_ERROR("RenderApi", "Invalid debug label or command list is not recording.");
        return;
    }
    const size_t length = std::strlen(label) + 1;
    char* snapshot = static_cast<char*>(m_resourceAllocator.allocate(length, 1));
    if (!snapshot)
    {
        R_ERROR("RenderApi", "Failed to allocate debug label storage.");
        return;
    }
    std::memcpy(snapshot, label, length);
    CommandHeader* header = static_cast<CommandHeader*>(m_commandAllocator.allocate(CommandHeader::dataSize<BeginLabelCommand>(), 1u));
    if (!header)
    {
        R_ERROR("RenderApi", "Failed to allocate debug label command.");
        return;
    }
    header->opcode = CommandOpcode_BeginLabel;
    header->size = sizeof(BeginLabelCommand);
    BeginLabelCommand* command = CommandHeader::dataOffset<BeginLabelCommand>(header);
    command->label = snapshot;
    std::memcpy(command->color, color, sizeof(command->color));
    m_primaryChunk.sizeBytes += CommandHeader::dataSize<BeginLabelCommand>();
    ++m_labelDepth;
}

void CommandList::endLabel()
{
    if (m_status != CommandListStatus_Recording || m_labelDepth == 0)
    {
        R_ERROR("RenderApi", "No open debug label on a recording command list.");
        return;
    }
    CommandHeader* header = static_cast<CommandHeader*>(m_commandAllocator.allocate(sizeof(CommandHeader), 1u));
    if (!header)
    {
        R_ERROR("RenderApi", "Failed to allocate debug label command.");
        return;
    }
    header->opcode = CommandOpcode_EndLabel;
    header->size = 0;
    m_primaryChunk.sizeBytes += sizeof(CommandHeader);
    --m_labelDepth;
}

void CommandList::dispatch(U32 x, U32 y, U32 z)
{
    CommandHeader* header = (CommandHeader*)m_commandAllocator.allocate(CommandHeader::dataSize<DispatchCommand>(), 1u);
    header->opcode = CommandOpcode_Dispatch;
    header->size = sizeof(DispatchCommand);

    DispatchCommand* command = CommandHeader::dataOffset<DispatchCommand>(header);
    command->x = x;
    command->y = y;
    command->z = z;

    m_primaryChunk.sizeBytes += CommandHeader::dataSize<DispatchCommand>();
}

void CommandList::copyBuffer(Resource* destination, Resource* source, U64 sizeBytes, U64 destinationOffset, U64 sourceOffset)
{
    CommandHeader* header = (CommandHeader*)m_commandAllocator.allocate(CommandHeader::dataSize<CopyBufferCommand>(), 1u);
    header->opcode = CommandOpcode_CopyBuffer;
    header->size = sizeof(CopyBufferCommand);
    CopyBufferCommand* command = CommandHeader::dataOffset<CopyBufferCommand>(header);
    command->destination = destination;
    command->source = source;
    command->sizeBytes = sizeBytes;
    command->destinationOffset = destinationOffset;
    command->sourceOffset = sourceOffset;
    m_primaryChunk.sizeBytes += CommandHeader::dataSize<CopyBufferCommand>();
}

void CommandList::copyResource(Resource* destination, Resource* source)
{
    CommandHeader* header = (CommandHeader*)m_commandAllocator.allocate(CommandHeader::dataSize<CopyResourceCommand>(), 1u);
    header->opcode = CommandOpcode_CopyResource;
    header->size = sizeof(CopyResourceCommand);
    CopyResourceCommand* command = CommandHeader::dataOffset<CopyResourceCommand>(header);
    command->destination = destination;
    command->source = source;
    m_primaryChunk.sizeBytes += CommandHeader::dataSize<CopyResourceCommand>();
}

ResourceView CommandList::allocateConstantBuffer(U32 sizeBytes, void** data)
{
    constexpr U32 kMaxSizeBytes = 64 * 1024;
    if (data)
        *data = nullptr;
    if (m_status != CommandListStatus_Recording || !data || !sizeBytes || sizeBytes > kMaxSizeBytes)
    {
        R_ERROR("RenderApi", "Invalid constant buffer allocation, or the command list is not recording.");
        return 0;
    }
    void* memory = m_resourceAllocator.allocate(sizeBytes, 16);
    if (!memory)
    {
        R_ERROR("RenderApi", "Failed to allocate constant buffer memory.");
        return 0;
    }

    CommandHeader* header = (CommandHeader*)m_commandAllocator.allocate(CommandHeader::dataSize<AllocateConstantBufferCommand>(), 1u);
    header->opcode = CommandOpcode_AllocateConstantBuffer;
    header->size = sizeof(AllocateConstantBufferCommand);
    AllocateConstantBufferCommand* command = CommandHeader::dataOffset<AllocateConstantBufferCommand>(header);
    command->data = memory;
    command->sizeBytes = sizeBytes;
    m_primaryChunk.sizeBytes += CommandHeader::dataSize<AllocateConstantBufferCommand>();

    *data = memory;
    return kCommandConstantBufferViewBit | reinterpret_cast<UPtr>(memory);
}

ResourceView CommandList::allocateConstantBuffer(const void* constBufData, U32 sizeBytes)
{
    if (!constBufData)
    {
        R_ERROR("RenderApi", "Constant buffer data is null.");
        return 0;
    }
    void* data = nullptr;
    const ResourceView view = allocateConstantBuffer(sizeBytes, &data);
    if (view)
        std::memcpy(data, constBufData, sizeBytes);
    return view;
}

void CommandList::dispatchMesh(U32 x, U32 y, U32 z)
{
    CommandHeader* header = (CommandHeader*)m_commandAllocator.allocate(CommandHeader::dataSize<DispatchCommand>(), 1u);
    header->opcode = CommandOpcode_DispatchMesh;
    header->size = sizeof(DispatchCommand);
    DispatchCommand* command = CommandHeader::dataOffset<DispatchCommand>(header);
    command->x = x;
    command->y = y;
    command->z = z;
    m_primaryChunk.sizeBytes += CommandHeader::dataSize<DispatchCommand>();
}

void CommandList::dispatchRays(U32 width, U32 height, U32 depth)
{
    CommandHeader* header = (CommandHeader*)m_commandAllocator.allocate(CommandHeader::dataSize<DispatchCommand>(), 1u);
    header->opcode = CommandOpcode_DispatchRays;
    header->size = sizeof(DispatchCommand);
    DispatchCommand* command = CommandHeader::dataOffset<DispatchCommand>(header);
    command->x = width;
    command->y = height;
    command->z = depth;
    m_primaryChunk.sizeBytes += CommandHeader::dataSize<DispatchCommand>();
}

ResultCode CommandList::recordAccelerationStructureBuild(AccelerationStructure* destination, const void* input,
    U32 count, U32 elementSize, U16 alignment, Bool topLevel, Bool update)
{
    if (m_status != CommandListStatus_Recording || m_primaryChunk.type != CommandType_Primary ||
        isInRenderPass() || !destination || !input || !count ||
        U64(count) * elementSize > std::numeric_limits<U32>::max())
    {
        R_ERROR("RenderApi", "Invalid acceleration structure build command.");
        return RecluseResult_InvalidArgs;
    }
    const U64 bytes = U64(count) * elementSize;
    void* snapshot = m_resourceAllocator.allocate(bytes, alignment);
    if (!snapshot)
    {
        R_ERROR("RenderApi", "Failed to allocate acceleration structure build input snapshot.");
        return RecluseResult_Failed;
    }
    std::memcpy(snapshot, input, static_cast<size_t>(bytes));
    CommandHeader* header = static_cast<CommandHeader*>(
        m_commandAllocator.allocate(CommandHeader::dataSize<BuildAccelerationStructureCommand>(), 1u));
    if (!header)
    {
        R_ERROR("RenderApi", "Failed to allocate acceleration structure build command.");
        return RecluseResult_Failed;
    }
    header->opcode = CommandOpcode_BuildAccelerationStructure;
    header->size = sizeof(BuildAccelerationStructureCommand);
    auto* command = CommandHeader::dataOffset<BuildAccelerationStructureCommand>(header);
    command->destination = destination;
    command->input = snapshot;
    command->count = count;
    command->topLevel = topLevel;
    command->update = update;
    m_primaryChunk.sizeBytes += CommandHeader::dataSize<BuildAccelerationStructureCommand>();
    return RecluseResult_Ok;
}

ResultCode CommandList::buildBottomLevelAccelerationStructure(AccelerationStructure* destination,
    const AccelerationStructureTriangles* geometries, U32 geometryCount, Bool update)
{
    return recordAccelerationStructureBuild(destination, geometries, geometryCount,
        sizeof(*geometries), alignof(AccelerationStructureTriangles), false, update);
}

ResultCode CommandList::buildTopLevelAccelerationStructure(AccelerationStructure* destination,
    const AccelerationStructureInstance* instances, U32 instanceCount, Bool update)
{
    return recordAccelerationStructureBuild(destination, instances, instanceCount,
        sizeof(*instances), alignof(AccelerationStructureInstance), true, update);
}

void CommandList::bindResourceTable(void* resourceTablePtr, uint sizeBytes, Instance instance)
{
    void* snapshot = nullptr;
    if (!resourceTablePtr || !sizeBytes)
    {
        R_ERROR("RenderApi", "Cannot bind an empty resource table.");
    }
    else
    {
        snapshot = m_resourceAllocator.allocate(sizeBytes, alignof(ResourceView));
        if (!snapshot)
            R_ERROR("RenderApi", "Failed to allocate resource table snapshot.");
        else
            std::memcpy(snapshot, resourceTablePtr, sizeBytes);
    }
    CommandHeader* header = (CommandHeader*)m_commandAllocator.allocate(CommandHeader::dataSize<BindResourceTableCommand>(), 1u);
    header->opcode = CommandOpcode_BindResourceTable;
    header->size = sizeof(BindResourceTableCommand);

    BindResourceTableCommand* command = CommandHeader::dataOffset<BindResourceTableCommand>(header);
    command->resourceTablePtr = reinterpret_cast<UPtr>(snapshot);
    command->sizeBytes = sizeBytes;
    command->instance = instance;

    m_primaryChunk.sizeBytes += CommandHeader::dataSize<BindResourceTableCommand>();
}

void CommandList::bindSamplerTable(void*samplerTablePtr, uint sizeBytes, Instance instance)
{
    void* snapshot = nullptr;
    if (!samplerTablePtr || !sizeBytes)
    {
        R_ERROR("RenderApi", "Cannot bind an empty sampler table.");
    }
    else
    {
        snapshot = m_resourceAllocator.allocate(sizeBytes, alignof(SamplerId));
        if (!snapshot)
            R_ERROR("RenderApi", "Failed to allocate sampler table snapshot.");
        else
            std::memcpy(snapshot, samplerTablePtr, sizeBytes);
    }
    CommandHeader* header = (CommandHeader*)m_commandAllocator.allocate(CommandHeader::dataSize<BindSamplerTableCommand>(), 1u);
    header->opcode = CommandOpcode_BindSamplerTable;
    header->size = sizeof(BindSamplerTableCommand);

    BindSamplerTableCommand* command = CommandHeader::dataOffset<BindSamplerTableCommand>(header);
    command->samplerTablePtr = reinterpret_cast<UPtr>(snapshot);
    command->sizeBytes = sizeBytes;
    command->instance = instance;

    m_primaryChunk.sizeBytes += CommandHeader::dataSize<BindSamplerTableCommand>();
}

void CommandList::bindResourceTable(PersistentResourceTable table)
{
    CommandHeader* header = (CommandHeader*)m_commandAllocator.allocate(CommandHeader::dataSize<BindPersistentTableCommand>(), 1u);
    header->opcode = CommandOpcode_BindPersistentResourceTable;
    header->size = sizeof(BindPersistentTableCommand);
    CommandHeader::dataOffset<BindPersistentTableCommand>(header)->handle = table.value;
    m_primaryChunk.sizeBytes += CommandHeader::dataSize<BindPersistentTableCommand>();
}

void CommandList::bindSamplerTable(PersistentSamplerTable table)
{
    CommandHeader* header = (CommandHeader*)m_commandAllocator.allocate(CommandHeader::dataSize<BindPersistentTableCommand>(), 1u);
    header->opcode = CommandOpcode_BindPersistentSamplerTable;
    header->size = sizeof(BindPersistentTableCommand);
    CommandHeader::dataOffset<BindPersistentTableCommand>(header)->handle = table.value;
    m_primaryChunk.sizeBytes += CommandHeader::dataSize<BindPersistentTableCommand>();
}

void CommandList::bindPipeline(const Pipeline& pipeline)
{
    CommandHeader* header = (CommandHeader*)m_commandAllocator.allocate(CommandHeader::dataSize<BindPipelineCommand>(), 1u);
    header->opcode = CommandOpcode_BindPipeline;
    header->size = sizeof(BindPipelineCommand);

    BindPipelineCommand* command = CommandHeader::dataOffset<BindPipelineCommand>(header);
    command->pipeline = pipeline.getId();

    m_primaryChunk.sizeBytes += CommandHeader::dataSize<BindPipelineCommand>();
}

void CommandList::bindVertexBuffer(U32 binding, Resource* buffer, U64 offsetBytes)
{
    CommandHeader* header = (CommandHeader*)m_commandAllocator.allocate(CommandHeader::dataSize<BindVertexBufferCommand>(), 1u);
    header->opcode = CommandOpcode_BindVertexBuffer;
    header->size = sizeof(BindVertexBufferCommand);
    auto* command = CommandHeader::dataOffset<BindVertexBufferCommand>(header);
    command->buffer = buffer;
    command->offsetBytes = offsetBytes;
    command->binding = binding;
    m_primaryChunk.sizeBytes += CommandHeader::dataSize<BindVertexBufferCommand>();
}

void CommandList::bindIndexBuffer(Resource* buffer, IndexType type, U64 offsetBytes)
{
    CommandHeader* header = (CommandHeader*)m_commandAllocator.allocate(CommandHeader::dataSize<BindIndexBufferCommand>(), 1u);
    header->opcode = CommandOpcode_BindIndexBuffer;
    header->size = sizeof(BindIndexBufferCommand);
    auto* command = CommandHeader::dataOffset<BindIndexBufferCommand>(header);
    command->buffer = buffer;
    command->offsetBytes = offsetBytes;
    command->type = type;
    m_primaryChunk.sizeBytes += CommandHeader::dataSize<BindIndexBufferCommand>();
}

void CommandList::setViewport(const Viewport& viewport)
{
    CommandHeader* header = (CommandHeader*)m_commandAllocator.allocate(CommandHeader::dataSize<SetViewportCommand>(), 1u);
    header->opcode = CommandOpcode_SetViewport;
    header->size = sizeof(SetViewportCommand);

    SetViewportCommand* command = CommandHeader::dataOffset<SetViewportCommand>(header);
    command->viewport = viewport;

    m_primaryChunk.sizeBytes += CommandHeader::dataSize<SetViewportCommand>();
}

void CommandList::setScissor(const Rect& scissor)
{
    CommandHeader* header = (CommandHeader*)m_commandAllocator.allocate(CommandHeader::dataSize<SetScissorCommand>(), 1u);
    header->opcode = CommandOpcode_SetScissor;
    header->size = sizeof(SetScissorCommand);

    SetScissorCommand* command = CommandHeader::dataOffset<SetScissorCommand>(header);
    command->scissor = scissor;

    m_primaryChunk.sizeBytes += CommandHeader::dataSize<SetScissorCommand>();
}

void CommandList::bindRenderTargets(ResourceView* renderTargets, uint numRenderTargets, ResourceView depthStencil)
{
    const Bool hasDepthStencil = (depthStencil != 0 ? 1 : 0);

    const uint dataSizeBytes = sizeof(BindRenderTargetsHeader) +
        sizeof(RenderPassAttachment) * (numRenderTargets) +
        sizeof(RenderPassAttachment) * hasDepthStencil;

    const uint sizeBytes = sizeof(CommandHeader) + dataSizeBytes;

    CommandHeader* header = (CommandHeader*)m_commandAllocator.allocate(sizeBytes, 1u);
    header->opcode = CommandOpcode_BindRenderTargets;
    header->size = dataSizeBytes;

    BindRenderTargetsHeader* renderTargetsHeader = CommandHeader::dataOffset<BindRenderTargetsHeader>(header);
    renderTargetsHeader->numRenderTargets = numRenderTargets;
    renderTargetsHeader->hasDepthStencil = hasDepthStencil;
    renderTargetsHeader->flags = BindRenderTargetsHeader::Flag_ContentsInline;
    renderTargetsHeader->reserved = 0;

    RenderPassAttachment* viewId = reinterpret_cast<RenderPassAttachment*>((UPtr)renderTargetsHeader + sizeof(BindRenderTargetsHeader));
    for (uint i = 0; i < numRenderTargets; ++i)
    {
        viewId[i].view = renderTargets[i];
        viewId[i].loadOp = LoadOp_Load;
        viewId[i].storeOp = StoreOp_Store;
        viewId[i].clearColor[0] = 0.0f;
        viewId[i].clearColor[1] = 0.0f;
        viewId[i].clearColor[2] = 0.0f;
        viewId[i].clearColor[3] = 0.0f;
    }

    if (hasDepthStencil)
    {
        viewId[numRenderTargets].view = depthStencil;
        viewId[numRenderTargets].loadOp = LoadOp_Load;
        viewId[numRenderTargets].storeOp = StoreOp_Store;
        viewId[numRenderTargets].clearColor[0] = 0.0f;
        viewId[numRenderTargets].clearColor[1] = 0.0f;
        viewId[numRenderTargets].clearColor[2] = 0.0f;
        viewId[numRenderTargets].clearColor[3] = 0.0f;
    }

    if (numRenderTargets + hasDepthStencil > 0)
        m_renderPassAddress = reinterpret_cast<UPtr>(renderTargetsHeader);
    else
        m_renderPassAddress = 0ull;

    m_primaryChunk.sizeBytes += sizeBytes;
}

void CommandList::drawIndexedInstanced(uint indexCount, uint instanceCount, uint firstIndex, I32 baseVertex, uint firstInstance)
{
    CommandHeader* header = (CommandHeader*)m_commandAllocator.allocate(CommandHeader::dataSize<DrawIndexedInstancedCommand>(), 1u);
    header->opcode = CommandOpcode_DrawIndexedInstanced;
    header->size = sizeof(DrawIndexedInstancedCommand);

    DrawIndexedInstancedCommand* command = CommandHeader::dataOffset<DrawIndexedInstancedCommand>(header);
    command->baseVertex = baseVertex;
    command->indexCount = indexCount;
    command->instanceCount = instanceCount;
    command->startIndex = firstIndex;
    command->startInstance = firstInstance;

    m_primaryChunk.sizeBytes += CommandHeader::dataSize<DrawIndexedInstancedCommand>();
}

void CommandList::drawInstanced(uint vertexCount, uint instanceCount, uint baseVertex, uint baseInstance)
{
    CommandHeader* header = (CommandHeader*)m_commandAllocator.allocate(CommandHeader::dataSize<DrawInstancedCommand>(), 1u);
    header->opcode = CommandOpcode_DrawInstanced;
    header->size = sizeof(DrawInstancedCommand);

    DrawInstancedCommand* command = CommandHeader::dataOffset<DrawInstancedCommand>(header);
    command->baseInstance = baseInstance;
    command->baseVertex = baseVertex;
    command->instanceCount = instanceCount;
    command->vertexCount = vertexCount;
    
    m_primaryChunk.sizeBytes += CommandHeader::dataSize<DrawInstancedCommand>();
}

void CommandList::drawIndexedInstancedIndirect(Resource* buffer, U64 offset, U32 drawCount, U32 stride)
{
    CommandHeader* header = (CommandHeader*)m_commandAllocator.allocate(CommandHeader::dataSize<DrawIndirectCommand>(), 1u);
    header->opcode = CommandOpcode_DrawIndexedInstancedIndirect;
    header->size = sizeof(DrawIndirectCommand);
    DrawIndirectCommand* command = CommandHeader::dataOffset<DrawIndirectCommand>(header);
    command->buffer = buffer;
    command->offset = offset;
    command->drawCount = drawCount;
    command->stride = stride;
    m_primaryChunk.sizeBytes += CommandHeader::dataSize<DrawIndirectCommand>();
}

void CommandList::drawInstancedIndirect(Resource* buffer, U64 offset, U32 drawCount, U32 stride)
{
    CommandHeader* header = (CommandHeader*)m_commandAllocator.allocate(CommandHeader::dataSize<DrawIndirectCommand>(), 1u);
    header->opcode = CommandOpcode_DrawInstancedIndirect;
    header->size = sizeof(DrawIndirectCommand);
    DrawIndirectCommand* command = CommandHeader::dataOffset<DrawIndirectCommand>(header);
    command->buffer = buffer;
    command->offset = offset;
    command->drawCount = drawCount;
    command->stride = stride;
    m_primaryChunk.sizeBytes += CommandHeader::dataSize<DrawIndirectCommand>();
}

void CommandList::dispatchMeshIndirect(Resource* buffer, U64 offset)
{
    CommandHeader* header = (CommandHeader*)m_commandAllocator.allocate(CommandHeader::dataSize<DispatchMeshIndirectCommand>(), 1u);
    header->opcode = CommandOpcode_DispatchMeshIndirect;
    header->size = sizeof(DispatchMeshIndirectCommand);
    DispatchMeshIndirectCommand* command = CommandHeader::dataOffset<DispatchMeshIndirectCommand>(header);
    command->buffer = buffer;
    command->offset = offset;
    m_primaryChunk.sizeBytes += CommandHeader::dataSize<DispatchMeshIndirectCommand>();
}

void CommandList::transitionResources(ResourceTransition* transitions, uint numTransitions)
{
    // TODO: Make database from the top level. not for native API, that handles resource transition state tracking.

    R_ASSERT_FORMAT(m_primaryChunk.type != CommandType::CommandType_Bundle, "Bundles should not transition resources! Skipping.");
    if (m_primaryChunk.type == CommandType_Bundle) return;
    if (numTransitions == 0) return;

    const uint dataSizeBytes = sizeof(BarrierTransitionHeader) + sizeof(Transition) * numTransitions;
    const uint sizeBytes = sizeof(CommandHeader) + 
        dataSizeBytes;
    
    CommandHeader* header = (CommandHeader*)m_commandAllocator.allocate(sizeBytes, 1u);
    header->opcode = CommandOpcode_BarrierTransition;
    header->size = dataSizeBytes;

    BarrierTransitionHeader* barrierHeader = CommandHeader::dataOffset<BarrierTransitionHeader>(header);
    barrierHeader->numTransitions = numTransitions;
    
    UPtr offset = reinterpret_cast<UPtr>(barrierHeader) + sizeof(BarrierTransitionHeader);

    for (uint i = 0; i < numTransitions; ++i)
    {
        Transition* transition = reinterpret_cast<Transition*>(offset + sizeof(Transition) * i);
        auto it = m_localResourceStateMap.find(transitions[i].resource->getId().value);
        if (it == m_localResourceStateMap.end())
        {
            LocalResourceState localState;
            localState.initialState = ResourceState_Unknown;
            localState.currentState = localState.initialState;
            m_localResourceStateMap[transitions[i].resource->getId().value] = localState;
            it = m_localResourceStateMap.find(transitions[i].resource->getId().value);
            // Initial Transition state is unknown, so we need to store the transition in the initial transitions list.
            m_initialTransitions.push_back((UPtr)transition);
        }
        transition->resource = transitions[i].resource;
        transition->oldState = it->second.currentState;
        transition->newState = transitions[i].newState;
        it->second.currentState = transitions[i].newState;
    }
    
    m_primaryChunk.sizeBytes += sizeBytes; 
}

void CommandList::transition(Resource* resource, ResourceState resourceState)
{
    ResourceTransition trans;
    trans.newState = resourceState;
    trans.resource = resource;
    transitionResources(&trans, 1);
}

void CommandList::executeBundles(CommandList** bundles, uint numBundles)
{
    if (numBundles == 0) return;

    const uint dataSizeBytes = sizeof(BundlesHeader)
        + sizeof(CommandList*) * numBundles;
    const uint sizeBytes = sizeof(CommandHeader) + dataSizeBytes; 

    CommandHeader* header = (CommandHeader*)m_commandAllocator.allocate(sizeBytes, 1u);
    header->opcode = CommandOpcode_ExecuteBundles;
    header->size = dataSizeBytes;

    BundlesHeader* bundleHeader = CommandHeader::dataOffset<BundlesHeader>(header);
    bundleHeader->numBundles = numBundles;
    
    UPtr offset = reinterpret_cast<UPtr>(bundleHeader) + sizeof(BundlesHeader);

    for (uint i = 0; i < numBundles; ++i)
    {
        CommandList* bundleList = bundles[i];

        CommandList** datList = reinterpret_cast<CommandList**>(offset + sizeof(CommandList*) * i);
        *datList = bundleList;
        m_chunks.push_back(bundleList->getPrimaryChunk());

        // Store the copy with the in render pass flag.
        if (isInRenderPass())
        {
            m_chunks.back().flags |= CommandStreamChunk::Flag_InRenderPass;
            m_chunks.back().inheritanceDataAddress = m_renderPassAddress;
        }
        else
            m_chunks.back().flags &= ~CommandStreamChunk::Flag_InRenderPass;
    }

    if (isInRenderPass())
    {
        BindRenderTargetsHeader* rtHeader = reinterpret_cast<BindRenderTargetsHeader*>(m_renderPassAddress);
        rtHeader->flags |= BindRenderTargetsHeader::Flag_InheritsBundles;
    }
    
    m_primaryChunk.sizeBytes += sizeBytes;
}

void CommandList::clearRenderTarget(uint renderTargetIndex, const F32 clearColor[4], const Rect& rect)
{
    CommandHeader* header = (CommandHeader*)m_commandAllocator.allocate(CommandHeader::dataSize<ClearRenderTargetHeader>(), 1u);
    header->opcode = CommandOpcode_ClearRenderTarget;
    header->size = sizeof(ClearRenderTargetHeader);
    
    ClearRenderTargetHeader* clearRenderTargetHeader = CommandHeader::dataOffset<ClearRenderTargetHeader>(header);
    clearRenderTargetHeader->clearColor[0] = clearColor[0];
    clearRenderTargetHeader->clearColor[1] = clearColor[1];
    clearRenderTargetHeader->clearColor[2] = clearColor[2];
    clearRenderTargetHeader->clearColor[3] = clearColor[3];
    
    clearRenderTargetHeader->rect = rect;
    clearRenderTargetHeader->renderTargetIndex = renderTargetIndex;

    m_primaryChunk.sizeBytes += CommandHeader::dataSize<ClearRenderTargetHeader>();
}

void CommandList::clearDepthStencil(ClearFlags clearFlags, F32 clearDepth, U8 clearStencil, const Rect& rect)
{
    CommandHeader* header = (CommandHeader*)m_commandAllocator.allocate(CommandHeader::dataSize<ClearDepthStencilHeader>(), 1u);
    header->opcode = CommandOpcode_ClearDepthStencil;
    header->size = sizeof(ClearDepthStencilHeader);

    ClearDepthStencilHeader* clearDepthStencilHeader = CommandHeader::dataOffset<ClearDepthStencilHeader>(header);
    clearDepthStencilHeader->rect = rect;
    clearDepthStencilHeader->clearFlags = clearFlags;
    clearDepthStencilHeader->clearDepth = clearDepth;
    clearDepthStencilHeader->clearStencil = clearStencil;

    m_primaryChunk.sizeBytes += CommandHeader::dataSize<ClearDepthStencilHeader>();
}

void CommandList::reset()
{
    R_ASSERT_FORMAT(m_primaryChunk.instance != Instance_Static, "Cannot reset a command list that is static!");
    R_ASSERT_FORMAT(m_status != CommandListStatus_Recording, "Cannot reset a command list that is recording!");

    if (m_primaryChunk.instance == Instance_Dynamic)
    {
        m_commandAllocator.reset();
        m_resourceAllocator.reset();
        m_localResourceStateMap.clear();
        m_initialTransitions.clear();
        m_chunks.clear();
        m_status = CommandListStatus_Reset;
        m_renderPassAddress = false;
        m_labelDepth = 0;

        m_primaryChunk.baseAddress = 0;
        m_primaryChunk.sizeBytes = 0;
    }
}


const CommandStreamChunk* CommandList::getChunks() const
{
    return m_chunks.data();
}

CommandList::CommandList(CommandList&& other)
    : m_id(other.m_id)
    , m_status(other.m_status)
    , m_arena(other.m_arena)
    , m_commandAllocator(std::move(other.m_commandAllocator))
    , m_resourceAllocator(std::move(other.m_resourceAllocator))
    , m_primaryChunk(other.m_primaryChunk)
    , m_chunks(std::move(other.m_chunks))
    , m_renderPassAddress(other.m_renderPassAddress)
    , m_labelDepth(other.m_labelDepth)
{
    other.m_labelDepth                  = 0;
    other.m_id                          = kBadId;
    other.m_status                      = CommandListStatus_Reset;
    other.m_primaryChunk.baseAddress    = 0;
    other.m_primaryChunk.sizeBytes      = 0;
}

CommandList& CommandList::operator=(CommandList&& other)
{
    if (this != &other)
    {
        m_id                    = other.m_id;
        m_status                = other.m_status;
        m_arena                 = other.m_arena;
        m_commandAllocator      = std::move(other.m_commandAllocator);
        m_resourceAllocator     = std::move(other.m_resourceAllocator);
        m_primaryChunk          = other.m_primaryChunk;
        m_chunks                = std::move(other.m_chunks);
        m_renderPassAddress     = other.m_renderPassAddress;
        m_labelDepth            = other.m_labelDepth;
        other.m_labelDepth      = 0;
        other.m_id              = kBadId;
        other.m_status          = CommandListStatus_Reset;
        other.m_primaryChunk.baseAddress    = 0;
        other.m_primaryChunk.sizeBytes      = 0;
    }
    return *this;
}

Bool CommandList::isInResourceState(Resource* resource, ResourceState state) const
{
    if (!resource) return false;
    auto it = m_localResourceStateMap.find(resource->getId().value);
    if (it != m_localResourceStateMap.end())
    {
        return state == it->second.currentState;
    }
    return false;
}
} // RenderApi
} // Recluse