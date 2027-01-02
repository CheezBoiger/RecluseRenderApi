//
#include <Recluse/Arch.hpp>
#include <Recluse/Math/MathCommons.hpp>

#include "VulkanFrameProcess.hpp"
#include "VulkanSwapchain.hpp"
#include "VulkanAdapter.hpp"
#include "VulkanContext.hpp"
#include "VulkanCopy.hpp"

#include <Shared/CommandOps.hpp>

#include <array>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace Recluse {
namespace RenderApi {
namespace Vulkan {

VkResult VulkanCommandListEncoder::encode(const CommandStreamChunk& chunk, StateTracker& tracker)
{
    static const std::array<CommandEncodeFn, CommandOpcode_Count> instructionTable = []
    {
        std::array<CommandEncodeFn, CommandOpcode_Count> table = { };
        table[CommandOpcode_Begin] = &VulkanCommandListEncoder::encodeBegin;
        table[CommandOpcode_End] = &VulkanCommandListEncoder::encodeEnd;
        table[CommandOpcode_BeginLabel] = &VulkanCommandListEncoder::encodeBeginLabel;
        table[CommandOpcode_EndLabel] = &VulkanCommandListEncoder::encodeEndLabel;
        table[CommandOpcode_BarrierTransition] = &VulkanCommandListEncoder::encodeBarrierTransition;
        table[CommandOpcode_ExecuteBundles] = &VulkanCommandListEncoder::encodeExecuteBundles;
        table[CommandOpcode_ClearRenderTarget] = &VulkanCommandListEncoder::encodeClearRenderTarget;
        table[CommandOpcode_ClearDepthStencil] = &VulkanCommandListEncoder::encodeClearDepthStencil;
        table[CommandOpcode_BindRenderTargets] = &VulkanCommandListEncoder::encodeBindRenderTargets;
        table[CommandOpcode_BindPipeline] = &VulkanCommandListEncoder::encodeBindPipeline;
        table[CommandOpcode_BindResourceTable] = &VulkanCommandListEncoder::encodeBindResourceTable;
        table[CommandOpcode_BindSamplerTable] = &VulkanCommandListEncoder::encodeBindSamplerTable;
        table[CommandOpcode_BindPersistentResourceTable] = &VulkanCommandListEncoder::encodeBindPersistentResourceTable;
        table[CommandOpcode_BindPersistentSamplerTable] = &VulkanCommandListEncoder::encodeBindPersistentSamplerTable;
        table[CommandOpcode_Dispatch] = &VulkanCommandListEncoder::encodeDispatch;
        table[CommandOpcode_DispatchMesh] = &VulkanCommandListEncoder::encodeDispatchMesh;
        table[CommandOpcode_DispatchRays] = &VulkanCommandListEncoder::encodeDispatchRays;
        table[CommandOpcode_BuildAccelerationStructure] = &VulkanCommandListEncoder::encodeBuildAccelerationStructure;
        table[CommandOpcode_DrawInstanced] = &VulkanCommandListEncoder::encodeDraw;
        table[CommandOpcode_DrawIndexedInstanced] = &VulkanCommandListEncoder::encodeDrawIndexed;
        table[CommandOpcode_DrawInstancedIndirect] = &VulkanCommandListEncoder::encodeDrawIndirect;
        table[CommandOpcode_DrawIndexedInstancedIndirect] = &VulkanCommandListEncoder::encodeDrawIndexedIndirect;
        table[CommandOpcode_DispatchMeshIndirect] = &VulkanCommandListEncoder::encodeDispatchMeshIndirect;
        table[CommandOpcode_BindVertexBuffer] = &VulkanCommandListEncoder::encodeBindVertexBuffer;
        table[CommandOpcode_BindIndexBuffer] = &VulkanCommandListEncoder::encodeBindIndexBuffer;
        table[CommandOpcode_SetViewport] = &VulkanCommandListEncoder::encodeSetViewport;
        table[CommandOpcode_SetScissor] = &VulkanCommandListEncoder::encodeSetScissor;
        table[CommandOpcode_CopyBuffer] = &VulkanCommandListEncoder::encodeCopyBuffer;
        table[CommandOpcode_AllocateConstantBuffer] = &VulkanCommandListEncoder::encodeAllocateConstantBuffer;
        table[CommandOpcode_CopyResource] = &VulkanCommandListEncoder::encodeCopyResource;
        return table;
    }();

    UPtr address = chunk.baseAddress;
    const UPtr endAddress = chunk.baseAddress + chunk.sizeBytes;

    while (address < endAddress)
    {
        CommandHeader* header = reinterpret_cast<CommandHeader*>(address);
        const size_t opcode = static_cast<size_t>(header->opcode);
        if (opcode < instructionTable.size() && instructionTable[opcode] != nullptr)
        {
            (this->*instructionTable[opcode])(chunk, address, tracker);
            if (m_result != VK_SUCCESS)
                return m_result;
        }

        address += CommandHeader::packetSizeBytes(header);
    }
    return VK_SUCCESS;
}

void VulkanCommandListEncoder::encodeBuildAccelerationStructure(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker)
{
    const auto* command = reinterpret_cast<const BuildAccelerationStructureCommand*>(address + sizeof(CommandHeader));
    auto fail = [&]() {
        R_ERROR("Vulkan", "Invalid acceleration structure build or update.");
        m_result = VK_ERROR_INITIALIZATION_FAILED;
    };
    auto* destination = tracker.device.findAccelerationStructure(command->destination);
    if (!destination || chunk.type != CommandType_Primary || m_isInRenderPass ||
        command->topLevel != (destination->type == AccelerationStructureType_TopLevel) ||
        !command->input || !command->count)
    {
        fail();
        return;
    }
    U32 queueCount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(tracker.device.getAdapter()->get(), &queueCount, nullptr);
    std::vector<VkQueueFamilyProperties> queues(queueCount);
    vkGetPhysicalDeviceQueueFamilyProperties(tracker.device.getAdapter()->get(), &queueCount, queues.data());
    if (tracker.queueFamilyIndex >= queueCount || !(queues[tracker.queueFamilyIndex].queueFlags & VK_QUEUE_COMPUTE_BIT))
    {
        fail();
        return;
    }
    const auto buildFunction = reinterpret_cast<PFN_vkCmdBuildAccelerationStructuresKHR>(
        vkGetDeviceProcAddr(m_device, "vkCmdBuildAccelerationStructuresKHR"));
    const auto getBufferAddress = reinterpret_cast<PFN_vkGetBufferDeviceAddressKHR>(
        vkGetDeviceProcAddr(m_device, "vkGetBufferDeviceAddressKHR"));
    if (!buildFunction || !getBufferAddress)
    {
        fail();
        return;
    }
    const auto priorState = [&](VulkanAccelerationStructure* structure, AccelerationBuildState& state) {
        auto local = m_buildStates.find(structure);
        if (local != m_buildStates.end())
        {
            state = local->second;
            return true;
        }
        std::lock_guard<std::mutex> lock(structure->stateMutex);
        if (!structure->built)
            return false;
        state = structure->buildState;
        return true;
    };
    AccelerationBuildState previous;
    if (command->update &&
        (!(destination->flags & AccelerationStructureBuildFlags_AllowUpdate) || !priorState(destination, previous)))
    {
        fail();
        return;
    }
    VkPhysicalDeviceAccelerationStructurePropertiesKHR properties = {};
    properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR;
    VkPhysicalDeviceProperties2 physicalProperties = {};
    physicalProperties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    physicalProperties.pNext = &properties;
    vkGetPhysicalDeviceProperties2(tracker.device.getAdapter()->get(), &physicalProperties);
    std::vector<VkAccelerationStructureGeometryKHR> geometries(command->topLevel ? 1 : command->count);
    std::vector<VkAccelerationStructureBuildRangeInfoKHR> ranges(geometries.size());
    AccelerationBuildState current;
    if (command->topLevel)
    {
        if (command->count > destination->maxInstanceCount)
        {
            fail();
            return;
        }
        const auto* instances = static_cast<const AccelerationStructureInstance*>(command->input);
        const VkDeviceSize bytes = VkDeviceSize(command->count) * sizeof(VkAccelerationStructureInstanceKHR);
        AccelerationBuildBuffer upload = tracker.frameProcess.allocateAccelerationBuildBuffer(bytes, 16, true);
        if (!upload.buffer)
        {
            fail();
            return;
        }
        auto* nativeInstances = static_cast<VkAccelerationStructureInstanceKHR*>(upload.mappedData);
        for (U32 i = 0; i < command->count; ++i)
        {
            const auto& input = instances[i];
            auto* bottom = tracker.device.findAccelerationStructure(input.bottomLevel);
            AccelerationBuildState ignored;
            const U32 allowedFlags = AccelerationStructureInstanceFlags_DisableTriangleCulling |
                AccelerationStructureInstanceFlags_FlipTriangleFacing | AccelerationStructureInstanceFlags_ForceOpaque |
                AccelerationStructureInstanceFlags_ForceNonOpaque;
            if (!bottom || bottom->type != AccelerationStructureType_BottomLevel || !priorState(bottom, ignored) ||
                input.instanceId > 0xffffff || input.hitGroupOffset > 0xffffff || input.mask > 0xff ||
                (input.flags & ~allowedFlags) ||
                ((input.flags & AccelerationStructureInstanceFlags_ForceOpaque) &&
                 (input.flags & AccelerationStructureInstanceFlags_ForceNonOpaque)))
            {
                fail();
                return;
            }
            VkAccelerationStructureInstanceKHR instance = {};
            for (U32 row = 0; row < 3; ++row)
                for (U32 column = 0; column < 4; ++column)
                {
                    if (!std::isfinite(input.transform[row][column]))
                    {
                        fail();
                        return;
                    }
                    instance.transform.matrix[row][column] = input.transform[row][column];
                }
            instance.instanceCustomIndex = input.instanceId;
            instance.mask = input.mask;
            instance.instanceShaderBindingTableRecordOffset = input.hitGroupOffset;
            if (input.flags & AccelerationStructureInstanceFlags_DisableTriangleCulling)
                instance.flags |= VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
            if (input.flags & AccelerationStructureInstanceFlags_FlipTriangleFacing)
                instance.flags |= VK_GEOMETRY_INSTANCE_TRIANGLE_FLIP_FACING_BIT_KHR;
            if (input.flags & AccelerationStructureInstanceFlags_ForceOpaque)
                instance.flags |= VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR;
            if (input.flags & AccelerationStructureInstanceFlags_ForceNonOpaque)
                instance.flags |= VK_GEOMETRY_INSTANCE_FORCE_NO_OPAQUE_BIT_KHR;
            instance.accelerationStructureReference = bottom->address;
            nativeInstances[i] = instance;
        }
        auto& geometry = geometries[0];
        geometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
        geometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
        geometry.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
        geometry.geometry.instances.data.deviceAddress = upload.address;
        ranges[0].primitiveCount = command->count;
        current.primitiveCounts.push_back(command->count);
    }
    else
    {
        if (command->count != destination->geometries.size())
        {
            fail();
            return;
        }
        const auto* inputs = static_cast<const AccelerationStructureTriangles*>(command->input);
        for (U32 i = 0; i < command->count; ++i)
        {
            const auto& input = inputs[i];
            const auto& capacity = destination->geometries[i];
            if (!tracker.device.ownsResource(input.vertices, tracker.frameSerial) ||
                (input.indices && !tracker.device.ownsResource(input.indices, tracker.frameSerial)) ||
                !!input.indices != !!capacity.indices || input.vertexCount < 3 ||
                input.vertexCount > capacity.vertexCount || input.vertexStrideBytes != capacity.vertexStrideBytes ||
                input.vertexFormat != capacity.vertexFormat || input.flags != capacity.flags ||
                (input.indices && (input.indexType != capacity.indexType || !input.indexCount ||
                                   input.indexCount > capacity.indexCount)) ||
                (!input.indices && (input.indexCount || input.indexOffsetBytes)))
            {
                fail();
                return;
            }
            auto* vertices = static_cast<VulkanResource*>(input.vertices);
            const U64 vertexBytes = U64(input.vertexCount - 1) * input.vertexStrideBytes + 12;
            if (!vertices->isBuffer() || !(vertices->getDescription().usage & ResourceUsage_AccelerationStructureBuildInput) ||
                (input.vertexOffsetBytes & 3) || input.vertexOffsetBytes > vertices->getWidth() ||
                vertexBytes > vertices->getWidth() - input.vertexOffsetBytes)
            {
                fail();
                return;
            }
            const U32 elementCount = input.indices ? input.indexCount : input.vertexCount;
            if (elementCount % 3)
            {
                fail();
                return;
            }
            VkBufferDeviceAddressInfo vertexAddress = {};
            vertexAddress.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
            vertexAddress.buffer = vertices->getAs<VkBuffer>();
            const VkDeviceAddress vertexBase = getBufferAddress(m_device, &vertexAddress);
            if (!vertexBase)
            {
                fail();
                return;
            }
            auto& geometry = geometries[i];
            geometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
            geometry.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
            if (input.flags & AccelerationStructureGeometryFlags_Opaque) geometry.flags |= VK_GEOMETRY_OPAQUE_BIT_KHR;
            if (input.flags & AccelerationStructureGeometryFlags_NoDuplicateAnyHit) geometry.flags |= VK_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT_KHR;
            auto& triangles = geometry.geometry.triangles;
            triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
            triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
            triangles.vertexData.deviceAddress = vertexBase + input.vertexOffsetBytes;
            triangles.vertexStride = input.vertexStrideBytes;
            triangles.maxVertex = input.vertexCount - 1;
            triangles.indexType = VK_INDEX_TYPE_NONE_KHR;
            if (input.indices)
            {
                auto* indices = static_cast<VulkanResource*>(input.indices);
                const U32 elementSize = input.indexType == IndexType_Unsigned16 ? 2 : 4;
                const U64 indexBytes = U64(input.indexCount) * elementSize;
                if (!indices->isBuffer() || !(indices->getDescription().usage & ResourceUsage_AccelerationStructureBuildInput) ||
                    input.indexOffsetBytes % elementSize || input.indexOffsetBytes > indices->getWidth() ||
                    indexBytes > indices->getWidth() - input.indexOffsetBytes)
                {
                    fail();
                    return;
                }
                VkBufferDeviceAddressInfo indexAddress = {};
                indexAddress.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
                indexAddress.buffer = indices->getAs<VkBuffer>();
                const VkDeviceAddress indexBase = getBufferAddress(m_device, &indexAddress);
                if (!indexBase)
                {
                    fail();
                    return;
                }
                triangles.indexType = elementSize == 2 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
                triangles.indexData.deviceAddress = indexBase + input.indexOffsetBytes;
            }
            ranges[i].primitiveCount = elementCount / 3;
            current.primitiveCounts.push_back(ranges[i].primitiveCount);
            current.vertexCounts.push_back(input.vertexCount);
            current.indexBuffers.push_back(input.indices);
            current.indexOffsets.push_back(input.indices ? input.indexOffsetBytes : 0);
        }
    }
    if (command->update && (previous.primitiveCounts != current.primitiveCounts ||
                            previous.vertexCounts != current.vertexCounts ||
                            previous.indexBuffers != current.indexBuffers ||
                            previous.indexOffsets != current.indexOffsets))
    {
        fail();
        return;
    }
    const VkDeviceSize scratchSize = command->update ? destination->updateScratchSize : destination->buildScratchSize;
    AccelerationBuildBuffer scratch = tracker.frameProcess.allocateAccelerationBuildBuffer(
        scratchSize, properties.minAccelerationStructureScratchOffsetAlignment, false);
    if (!scratch.buffer)
    {
        fail();
        return;
    }
    flushBarriers(tracker);
    VkMemoryBarrier before = {};
    before.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    before.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_HOST_WRITE_BIT;
    before.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR |
        VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR | VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(tracker.commandbuffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_HOST_BIT,
        VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, 0, 1, &before, 0, nullptr, 0, nullptr);
    VkAccelerationStructureBuildGeometryInfoKHR info = {};
    info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    info.type = command->topLevel ? VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR : VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    if (destination->flags & AccelerationStructureBuildFlags_AllowUpdate) info.flags |= VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR;
    if (destination->flags & AccelerationStructureBuildFlags_PreferFastBuild) info.flags |= VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR;
    if (destination->flags & AccelerationStructureBuildFlags_PreferFastTrace) info.flags |= VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    info.mode = command->update ? VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR : VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    info.srcAccelerationStructure = command->update ? destination->handle : VK_NULL_HANDLE;
    info.dstAccelerationStructure = destination->handle;
    info.geometryCount = static_cast<U32>(geometries.size());
    info.pGeometries = geometries.data();
    info.scratchData.deviceAddress = scratch.address;
    const VkAccelerationStructureBuildRangeInfoKHR* rangePointer = ranges.data();
    buildFunction(tracker.commandbuffer, 1, &info, &rangePointer);
    VkMemoryBarrier after = {};
    after.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    after.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    after.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR | VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(tracker.commandbuffer, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
        VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &after, 0, nullptr, 0, nullptr);
    m_buildStates[destination] = std::move(current);
}

void VulkanCommandListEncoder::encodeBeginLabel(const CommandStreamChunk&, UPtr address, StateTracker& tracker)
{
    const auto begin = tracker.device.getAdapter()->getContext()->beginDebugLabel();
    if (begin)
    {
        if (!barriers.empty())
            flushBarriers(tracker);
        const auto* command = CommandHeader::dataOffset<BeginLabelCommand>(reinterpret_cast<void*>(address));
        VkDebugUtilsLabelEXT label = {};
        label.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT;
        label.pLabelName = command->label;
        std::memcpy(label.color, command->color, sizeof(label.color));
        begin(tracker.commandbuffer, &label);
    }
}

void VulkanCommandListEncoder::encodeEndLabel(const CommandStreamChunk&, UPtr, StateTracker& tracker)
{
    const auto end = tracker.device.getAdapter()->getContext()->endDebugLabel();
    if (end)
    {
        if (!barriers.empty())
            flushBarriers(tracker);
        end(tracker.commandbuffer);
    }
}

void VulkanCommandListEncoder::encodeBegin(const CommandStreamChunk& chunk, UPtr, StateTracker& tracker)
{
    VkCommandBufferBeginInfo beginInfo = { };
    VkCommandBufferInheritanceInfo inheritanceInfo = { };
    VkCommandBufferInheritanceRenderingInfo renderingInfo = { };
    VkFormat formats[8] = { };

    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (chunk.type == CommandType_Bundle)
    {
        if (chunk.flags & CommandStreamChunk::Flag_InRenderPass)
        {
            beginInfo.flags |= VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT;
            inheritanceInfo.pNext = &renderingInfo;
            renderingInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO;
            BindRenderTargetsHeader* rtHeader = reinterpret_cast<BindRenderTargetsHeader*>(chunk.inheritanceDataAddress);
            if (!rtHeader || rtHeader->numRenderTargets > 8)
            {
                R_ERROR("Vulkan", "Invalid bundle render target inheritance.");
                m_result = VK_ERROR_INITIALIZATION_FAILED;
                return;
            }
            renderingInfo.colorAttachmentCount = rtHeader->numRenderTargets;
            renderingInfo.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

            const RenderPassAttachment* views = reinterpret_cast<const RenderPassAttachment*>(reinterpret_cast<UPtr>(rtHeader) + sizeof(BindRenderTargetsHeader));
            for (uint i = 0; i < rtHeader->numRenderTargets; ++i)
            {
                ResourceView view = views[i].view;
                const Descriptor* descriptor = tracker.device.findResourceView(view, tracker.frameSerial);
                if (!descriptor || descriptor->viewType != ResourceViewType_RenderTarget)
                {
                    R_ERROR("Vulkan", "Invalid bundle render target view.");
                    m_result = VK_ERROR_INITIALIZATION_FAILED;
                    return;
                }
                formats[i] = Vulkan::getVulkanFormat(descriptor->format);
            }

            renderingInfo.pColorAttachmentFormats = formats;
            if (rtHeader->hasDepthStencil)
            {
                ResourceView depthStencilView = views[rtHeader->numRenderTargets].view;
                const Descriptor* descriptor = tracker.device.findResourceView(depthStencilView, tracker.frameSerial);
                if (!descriptor || descriptor->viewType != ResourceViewType_DepthStencil)
                {
                    R_ERROR("Vulkan", "Invalid bundle depth-stencil view.");
                    m_result = VK_ERROR_INITIALIZATION_FAILED;
                    return;
                }
                VkFormat format = Vulkan::getVulkanFormat(descriptor->format);
                VkImageAspectFlags aspects = Vulkan::getImageAspectFlags(format);
                if (aspects & VK_IMAGE_ASPECT_DEPTH_BIT)
                    renderingInfo.depthAttachmentFormat = format;
                if (aspects & VK_IMAGE_ASPECT_STENCIL_BIT)
                    renderingInfo.stencilAttachmentFormat = format;
            }
        }

        beginInfo.pInheritanceInfo = &inheritanceInfo;
        inheritanceInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO;
        inheritanceInfo.renderPass = VK_NULL_HANDLE;
        inheritanceInfo.subpass = 0;
        inheritanceInfo.framebuffer = VK_NULL_HANDLE;
    }
    else
    {
        beginInfo.pInheritanceInfo = nullptr;
    }

    m_result = vkBeginCommandBuffer(tracker.commandbuffer, &beginInfo);
}

void VulkanCommandListEncoder::encodeEnd(const CommandStreamChunk& chunk, UPtr, StateTracker& tracker)
{
    endRenderPass(tracker);
    flushBarriers(tracker);
    if (chunk.type == CommandType_Primary)
    {
        // Waiting on a fence doesn't make GPU writes visible to the host, such as shader writes
        // to mappable buffers. This also covers the writes of executed bundles.
        VkMemoryBarrier barrier = { };
        barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(tracker.commandbuffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_HOST_BIT,
            0, 1, &barrier, 0, nullptr, 0, nullptr);
    }
    m_result = vkEndCommandBuffer(tracker.commandbuffer);
}

// Queues can't name stages or accesses they don't support. A resource moving to or from such a use
// is synchronized by waitForQueue, so the barrier only has to chain with that wait.
static VkPipelineStageFlags getQueueStage(VkQueueFlags queueFlags, VkAccessFlags& access)
{
    constexpr VkAccessFlags graphicsAccess = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
        VK_ACCESS_INDEX_READ_BIT | VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT;
    constexpr VkAccessFlags transferQueueAccess = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT |
        VK_ACCESS_HOST_READ_BIT | VK_ACCESS_HOST_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    VkAccessFlags unsupported = 0;
    if (!(queueFlags & VK_QUEUE_GRAPHICS_BIT))
        unsupported = (queueFlags & VK_QUEUE_COMPUTE_BIT) ? graphicsAccess : ~transferQueueAccess;
    if (access & unsupported)
    {
        access &= ~unsupported;
        return VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    }
    return getDestinationPipelineStage(access);
}

void VulkanCommandListEncoder::encodeBarrierTransition(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker)
{
    R_ASSERT_FORMAT(chunk.type == CommandType_Primary, "Barriers can only be executed on primary command lists! Command list id=%d", chunk.id);
    if (chunk.type == CommandType_Bundle)
    {
        R_ERROR("Vulkan", "Bundles can not have barriers! Barriers must be executed on primary command lists!");
        return;
    }
    if (!barriers.empty())
        flushBarriers(tracker);

    BarrierTransitionHeader* transitionHeader = reinterpret_cast<BarrierTransitionHeader*>(address + sizeof(CommandHeader));
    const uint numTransitions = transitionHeader->numTransitions;
    Transition* transitions = reinterpret_cast<Transition*>(reinterpret_cast<UPtr>(transitionHeader) + sizeof(BarrierTransitionHeader));
    for (uint i = 0; i < numTransitions; ++i)
    {
        const Transition& transition = transitions[i];
        if (transition.oldState == transition.newState) continue;

        VulkanResource* nativeResource = static_cast<VulkanResource*>(transition.resource);
        if (nativeResource->isImage())
        {
            VkImageMemoryBarrier memoryBarrier = { };
            memoryBarrier.oldLayout = getImageLayout(transition.oldState);
            memoryBarrier.newLayout = getImageLayout(transition.newState);
            memoryBarrier.image = nativeResource->getAs<VkImage>();
            memoryBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            memoryBarrier.srcAccessMask = getDesiredResourceStateAccessMask(transition.oldState);
            memoryBarrier.dstAccessMask = getDesiredResourceStateAccessMask(transition.newState);
            memoryBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            memoryBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            memoryBarrier.subresourceRange.aspectMask = getImageAspectFlags(nativeResource->getDefaultViewFormat());
            memoryBarrier.subresourceRange.baseArrayLayer = 0;
            memoryBarrier.subresourceRange.baseMipLevel = 0;
            memoryBarrier.subresourceRange.layerCount = nativeResource->getDescription().depthOrArraySize;
            memoryBarrier.subresourceRange.levelCount = 1;

            VkPipelineStageFlags srcPipelineStage = getQueueStage(tracker.queueFlags, memoryBarrier.srcAccessMask);
            VkPipelineStageFlags dstPipelineStage = getQueueStage(tracker.queueFlags, memoryBarrier.dstAccessMask);
            barriers[{ srcPipelineStage, dstPipelineStage }].imageBarriers.push_back(memoryBarrier);
        }
        else
        {
            VkBufferMemoryBarrier memoryBarrier = { };
            memoryBarrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
            memoryBarrier.srcAccessMask = getDesiredResourceStateAccessMask(transition.oldState);
            memoryBarrier.dstAccessMask = getDesiredResourceStateAccessMask(transition.newState);
            memoryBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            memoryBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            memoryBarrier.offset = 0;
            memoryBarrier.size = VK_WHOLE_SIZE;
            memoryBarrier.buffer = nativeResource->getAs<VkBuffer>();
            VkPipelineStageFlags srcPipelineStage = getQueueStage(tracker.queueFlags, memoryBarrier.srcAccessMask);
            VkPipelineStageFlags dstPipelineStage = getQueueStage(tracker.queueFlags, memoryBarrier.dstAccessMask);
            barriers[{ srcPipelineStage, dstPipelineStage }].bufferBarriers.push_back(memoryBarrier);
        }
    }
}

void VulkanCommandListEncoder::encodeExecuteBundles(const CommandStreamChunk&, UPtr address, StateTracker& tracker)
{
    BundlesHeader* bundlesHeader = reinterpret_cast<BundlesHeader*>(address + sizeof(CommandHeader));
    const uint numBundles = bundlesHeader->numBundles;
    CommandList** bundles = reinterpret_cast<CommandList**>(reinterpret_cast<UPtr>(bundlesHeader) + sizeof(BundlesHeader));

    std::vector<VkCommandBuffer> bundleBuffers(numBundles);
    for (uint i = 0; i < numBundles; ++i)
    {
        CommandList* bundleList = bundles[i];
        VkCommandBuffer secondary = nullptr;
        {
            ScopedLock _lock(tracker.global.secondaryCommandBufferMutex);
            auto it = tracker.global.secondaryCommandBufferMap.find(bundleList->getId());
            if (it != tracker.global.secondaryCommandBufferMap.end())
                secondary = it->second;
        }
        if (!secondary)
        {
            R_ERROR("Vulkan", "Bundle command buffer was not encoded.");
            m_result = VK_ERROR_INITIALIZATION_FAILED;
            return;
        }
        bundleBuffers[i] = secondary;
    }
    vkCmdExecuteCommands(tracker.commandbuffer, numBundles, bundleBuffers.data());
}

void VulkanCommandListEncoder::encodeClearRenderTarget(const CommandStreamChunk&, UPtr address, StateTracker& tracker)
{
    ClearRenderTargetHeader* clearHeader = reinterpret_cast<ClearRenderTargetHeader*>(address + sizeof(CommandHeader));

    VkClearAttachment clearAttachment = { };
    clearAttachment.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    clearAttachment.colorAttachment = clearHeader->renderTargetIndex;
    clearAttachment.clearValue.color.float32[0] = clearHeader->clearColor[0];
    clearAttachment.clearValue.color.float32[1] = clearHeader->clearColor[1];
    clearAttachment.clearValue.color.float32[2] = clearHeader->clearColor[2];
    clearAttachment.clearValue.color.float32[3] = clearHeader->clearColor[3];

    VkClearRect clearRect = { };
    clearRect.baseArrayLayer = 0;
    clearRect.layerCount = 1;
    clearRect.rect.offset.x = clearHeader->rect.x;
    clearRect.rect.offset.y = clearHeader->rect.y;
    clearRect.rect.extent.width = clearHeader->rect.width;
    clearRect.rect.extent.height = clearHeader->rect.height;

    vkCmdClearAttachments(tracker.commandbuffer, 1, &clearAttachment, 1, &clearRect);
}

void VulkanCommandListEncoder::encodeClearDepthStencil(const CommandStreamChunk&, UPtr address, StateTracker& tracker)
{
    const auto* command = reinterpret_cast<const ClearDepthStencilHeader*>(address + sizeof(CommandHeader));
    VkImageAspectFlags aspects = 0;
    if (command->clearFlags & ClearFlag_Depth) aspects |= VK_IMAGE_ASPECT_DEPTH_BIT;
    if (command->clearFlags & ClearFlag_Stencil) aspects |= VK_IMAGE_ASPECT_STENCIL_BIT;
    const Rect& rect = command->rect;
    const bool validRect = rect.x >= 0 && rect.y >= 0 && rect.width >= 1 && rect.height >= 1 &&
        static_cast<double>(rect.x) <= INT32_MAX && static_cast<double>(rect.y) <= INT32_MAX &&
        static_cast<double>(rect.x) + rect.width <= m_renderExtent.width &&
        static_cast<double>(rect.y) + rect.height <= m_renderExtent.height;
    if (!isInRenderPass() || !aspects || (aspects & ~m_depthStencilAspects) || !validRect ||
        (command->clearFlags & ~(ClearFlag_Depth | ClearFlag_Stencil)) ||
        ((aspects & VK_IMAGE_ASPECT_DEPTH_BIT) && !(command->clearDepth >= 0.0f && command->clearDepth <= 1.0f)))
    {
        R_ERROR("Vulkan", "Invalid depth-stencil clear or missing attachment.");
        m_result = VK_ERROR_INITIALIZATION_FAILED;
        return;
    }
    VkClearAttachment attachment = {};
    attachment.aspectMask = aspects;
    attachment.clearValue.depthStencil = { command->clearDepth, command->clearStencil };
    VkClearRect clearRect = {};
    clearRect.rect.offset = { static_cast<int32_t>(rect.x), static_cast<int32_t>(rect.y) };
    clearRect.rect.extent = { static_cast<uint32_t>(rect.width), static_cast<uint32_t>(rect.height) };
    clearRect.layerCount = 1;
    vkCmdClearAttachments(tracker.commandbuffer, 1, &attachment, 1, &clearRect);
}

void VulkanCommandListEncoder::encodeBindRenderTargets(const CommandStreamChunk&, UPtr address, StateTracker& tracker)
{
    BindRenderTargetsHeader* renderTargetsHeader = reinterpret_cast<BindRenderTargetsHeader*>(address + sizeof(CommandHeader));
    if (renderTargetsHeader->numRenderTargets == 0 && renderTargetsHeader->hasDepthStencil == 0)
    {
        return;
    }

    endRenderPass(tracker);
    flushBarriers(tracker);
    beginRenderPass(tracker, address);
}

void VulkanCommandListEncoder::encodeBindPipeline(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker)
{
    BindPipelineCommand* pipelineCommand = reinterpret_cast<BindPipelineCommand*>(address + sizeof(CommandHeader));
    const PipelineId id = pipelineCommand->pipeline;
    PipelineOut pipelineOut = tracker.pipelineSystem.getPipeline(id);
    if (!pipelineOut.isValid())
    {
        R_ERROR("Vulkan", "Cannot bind an invalid pipeline.");
        m_result = VK_ERROR_INITIALIZATION_FAILED;
        return;
    }
    if (m_currentPipeline.layout != pipelineOut.layout || m_currentPipeline.bindPoint != pipelineOut.bindPoint)
    {
        const PipelineLayout& next = *pipelineOut.layout;
        uint resourceCount = 0, samplerCount = 0;
        for (uint i = 0; i < next.numBinds(); ++i)
        {
            const auto bind = next.getBind(i);
            (bind.type == DescriptorType_Sampler ? samplerCount : resourceCount) += bind.descriptorCount;
        }
        std::vector<ResourceView> resources(resourceCount, 0);
        std::vector<SamplerId> samplers(samplerCount, 0);
        if (m_currentPipeline.isValid())
        {
            const PipelineLayout& previous = *m_currentPipeline.layout;
            uint compatibleSets = 0;
            while (compatibleSets < previous.numSets() && compatibleSets < next.numSets() &&
                previous.setId(compatibleSets) == next.setId(compatibleSets))
                ++compatibleSets;
            for (uint i = 0; i < next.numBinds(); ++i)
            {
                const auto target = next.getBind(i);
                if (target.space >= compatibleSets) continue;
                for (uint j = 0; j < previous.numBinds(); ++j)
                {
                    const auto source = previous.getBind(j);
                    if (source.space != target.space || source.binding != target.binding ||
                        source.type != target.type || source.dimension != target.dimension ||
                        source.descriptorCount != target.descriptorCount)
                        continue;
                    if (target.type == DescriptorType_Sampler &&
                        source.tableOffset + source.descriptorCount <= m_samplerTable.size())
                        std::copy_n(m_samplerTable.begin() + source.tableOffset, source.descriptorCount,
                            samplers.begin() + target.tableOffset);
                    else if (target.type != DescriptorType_Sampler &&
                        source.tableOffset + source.descriptorCount <= m_resourceTable.size())
                        std::copy_n(m_resourceTable.begin() + source.tableOffset, source.descriptorCount,
                            resources.begin() + target.tableOffset);
                    break;
                }
            }
        }
        m_resourceTable = std::move(resources);
        m_samplerTable = std::move(samplers);
        m_persistentResourceTable = 0;
        m_persistentSamplerTable = 0;
        m_descriptorsDirty = true;
    }
    vkCmdBindPipeline(tracker.commandbuffer, pipelineOut.bindPoint, pipelineOut.handle);
    // Make sure we hold onto the pipeline we just bound.
    m_currentPipeline = pipelineOut;
}

void VulkanCommandListEncoder::encodeAllocateConstantBuffer(const CommandStreamChunk&, UPtr address, StateTracker& tracker)
{
    const auto* command = reinterpret_cast<const AllocateConstantBufferCommand*>(address + sizeof(CommandHeader));
    const VkPhysicalDeviceLimits limits = VulkanAdapter::gatherProperties(tracker.device.getAdapter()->get()).limits;
    TransientAllocation allocation;
    if (command->sizeBytes <= limits.maxUniformBufferRange)
        allocation = tracker.frameProcess.allocateTransient(command->sizeBytes,
            std::max<VkDeviceSize>(limits.minUniformBufferOffsetAlignment, 16));
    if (!allocation.isValid())
    {
        R_ERROR("Vulkan", "Failed to allocate a command list constant buffer.");
        m_result = VK_ERROR_INITIALIZATION_FAILED;
        return;
    }
    std::memcpy(allocation.mappedData, command->data, command->sizeBytes);
    m_constantBuffers[kCommandConstantBufferViewBit | reinterpret_cast<UPtr>(command->data)] =
        { allocation.buffer, allocation.offsetBytes, command->sizeBytes };
}

void VulkanCommandListEncoder::encodeBindResourceTable(const CommandStreamChunk&, UPtr address, StateTracker&)
{
    const auto* command = reinterpret_cast<const BindResourceTableCommand*>(address + sizeof(CommandHeader));
    if (!m_currentPipeline.isValid() || !command->resourceTablePtr || command->sizeBytes % sizeof(ResourceView))
    {
        R_ERROR("Vulkan", "Invalid resource table or no bound pipeline.");
        m_result = VK_ERROR_INITIALIZATION_FAILED;
        return;
    }
    const auto* entries = reinterpret_cast<const ResourceView*>(command->resourceTablePtr);
    m_resourceTable.assign(entries, entries + command->sizeBytes / sizeof(ResourceView));
    m_persistentResourceTable = 0;
    m_descriptorsDirty = true;
}

void VulkanCommandListEncoder::encodeBindSamplerTable(const CommandStreamChunk&, UPtr address, StateTracker&)
{
    const auto* command = reinterpret_cast<const BindSamplerTableCommand*>(address + sizeof(CommandHeader));
    if (!m_currentPipeline.isValid() || !command->samplerTablePtr || command->sizeBytes % sizeof(SamplerId))
    {
        R_ERROR("Vulkan", "Invalid sampler table or no bound pipeline.");
        m_result = VK_ERROR_INITIALIZATION_FAILED;
        return;
    }
    const auto* entries = reinterpret_cast<const SamplerId*>(command->samplerTablePtr);
    m_samplerTable.assign(entries, entries + command->sizeBytes / sizeof(SamplerId));
    m_persistentSamplerTable = 0;
    m_descriptorsDirty = true;
}

void VulkanCommandListEncoder::encodeBindPersistentResourceTable(const CommandStreamChunk&, UPtr address, StateTracker& tracker)
{
    const auto* command = reinterpret_cast<const BindPersistentTableCommand*>(address + sizeof(CommandHeader));
    if (!m_currentPipeline.isValid() ||
        !tracker.device.getPersistentResourceTable({command->handle}, *m_currentPipeline.layout, m_resourceTable))
    {
        R_ERROR("Vulkan", "Invalid or incompatible persistent resource table.");
        m_result = VK_ERROR_INITIALIZATION_FAILED;
        return;
    }
    m_persistentResourceTable = command->handle;
    m_descriptorsDirty = true;
}

void VulkanCommandListEncoder::encodeBindPersistentSamplerTable(const CommandStreamChunk&, UPtr address, StateTracker& tracker)
{
    const auto* command = reinterpret_cast<const BindPersistentTableCommand*>(address + sizeof(CommandHeader));
    if (!m_currentPipeline.isValid() ||
        !tracker.device.getPersistentSamplerTable({command->handle}, *m_currentPipeline.layout, m_samplerTable))
    {
        R_ERROR("Vulkan", "Invalid or incompatible persistent sampler table.");
        m_result = VK_ERROR_INITIALIZATION_FAILED;
        return;
    }
    m_persistentSamplerTable = command->handle;
    m_descriptorsDirty = true;
}

bool VulkanCommandListEncoder::bindDescriptors(StateTracker& tracker)
{
    if (!m_currentPipeline.isValid())
    {
        R_ERROR("Vulkan", "Draw or dispatch requires a bound pipeline.");
        m_result = VK_ERROR_INITIALIZATION_FAILED;
        return false;
    }
    if (!m_descriptorsDirty)
        return true;
    const PipelineLayout& layout = *m_currentPipeline.layout;
    if (layout.numSets() == 0)
    {
        m_descriptorsDirty = false;
        return true;
    }

    uint resourceCount = 0, samplerCount = 0;
    DescriptorPool::Description poolDescription = {};
    for (uint i = 0; i < layout.numBinds(); ++i)
    {
        const auto binding = layout.getBind(i);
        uint& count = binding.type == DescriptorType_Sampler ? samplerCount : resourceCount;
        count += binding.descriptorCount;
        switch (Descriptor::resolveType(binding.type, binding.dimension))
        {
            case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
                poolDescription.numUniformBuffers += binding.descriptorCount; break;
            case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:
                poolDescription.numStorageBuffers += binding.descriptorCount; break;
            case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
                poolDescription.numSampledImages += binding.descriptorCount; break;
            case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:
                poolDescription.numStorageImages += binding.descriptorCount; break;
            case VK_DESCRIPTOR_TYPE_SAMPLER:
                poolDescription.numSamplers += binding.descriptorCount; break;
            case VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR:
                poolDescription.numAccelerationStructures += binding.descriptorCount; break;
            default: break;
        }
    }
    if (m_resourceTable.size() != resourceCount || m_samplerTable.size() != samplerCount)
    {
        R_ERROR("Vulkan", "Descriptor table size does not match the bound pipeline layout.");
        m_result = VK_ERROR_INITIALIZATION_FAILED;
        return false;
    }
    for (uint i = 0; i < layout.numBinds(); ++i)
    {
        const auto binding = layout.getBind(i);
        if (binding.dimension != ResourceViewDimension_RayTraceAccelerationStructure)
            continue;
        for (uint element = 0; element < binding.descriptorCount; ++element)
        {
            const Descriptor* descriptor = tracker.device.findResourceView(
                m_resourceTable[binding.tableOffset + element], tracker.frameSerial);
            if (!descriptor || !descriptor->accelerationStructure)
            {
                R_ERROR("Vulkan", "Acceleration structure descriptor is invalid.");
                m_result = VK_ERROR_INITIALIZATION_FAILED;
                return false;
            }
            auto* structure = descriptor->accelerationStructure;
            if (m_buildStates.find(structure) == m_buildStates.end())
            {
                std::lock_guard<std::mutex> lock(structure->stateMutex);
                if (!structure->built)
                {
                    R_ERROR("Vulkan", "Cannot use an acceleration structure before it has been built.");
                    m_result = VK_ERROR_INITIALIZATION_FAILED;
                    return false;
                }
            }
        }
    }

    const bool persistent = (resourceCount == 0 || m_persistentResourceTable) &&
        (samplerCount == 0 || m_persistentSamplerTable) &&
        (m_persistentResourceTable || m_persistentSamplerTable);
    const uint minimumPoolSize = persistent ? 1u : 1000u;
    poolDescription.maxSets = std::max(minimumPoolSize, layout.numSets());
    poolDescription.numUniformBuffers = std::max(minimumPoolSize, poolDescription.numUniformBuffers);
    poolDescription.numStorageBuffers = std::max(minimumPoolSize, poolDescription.numStorageBuffers);
    poolDescription.numSampledImages = std::max(minimumPoolSize, poolDescription.numSampledImages);
    poolDescription.numStorageImages = std::max(minimumPoolSize, poolDescription.numStorageImages);
    poolDescription.numSamplers = std::max(minimumPoolSize, poolDescription.numSamplers);
    if (poolDescription.numAccelerationStructures)
        poolDescription.numAccelerationStructures = std::max(minimumPoolSize, poolDescription.numAccelerationStructures);
    VulkanDevice::PersistentDescriptorKey cacheKey;
    std::vector<VkDescriptorSet> sets;
    if (persistent)
    {
        cacheKey = {m_persistentResourceTable, m_persistentSamplerTable};
        for (uint i = 0; i < layout.numSets(); ++i)
            cacheKey.push_back(layout.setId(i));
        if (tracker.device.findPersistentDescriptorSets(cacheKey, sets))
        {
            vkCmdBindDescriptorSets(tracker.commandbuffer, m_currentPipeline.bindPoint, layout.getHandle(),
                0, static_cast<uint32_t>(sets.size()), sets.data(), 0, nullptr);
            m_descriptorsDirty = false;
            return true;
        }
    }

    sets.assign(layout.numSets(), VK_NULL_HANDLE);
    size_t persistentPoolIndex = 0;
    struct SetCleanup
    {
        const VulkanDevice& device;
        std::vector<VkDescriptorSet>& sets;
        size_t& poolIndex;
        bool active = false;
        ~SetCleanup() { if (active) device.freePersistentDescriptorSets(poolIndex, sets); }
    } cleanup{tracker.device, sets, persistentPoolIndex};
    VkResult result = VK_ERROR_OUT_OF_POOL_MEMORY;
    if (persistent)
    {
        result = tracker.device.allocatePersistentDescriptorSets(poolDescription, layout.numSets(), layout.natives(), sets, persistentPoolIndex);
        cleanup.active = result == VK_SUCCESS;
    }
    else
    {
        for (auto& pool : tracker.descriptorPoolContext.dynamic)
        {
            result = pool.allocate(m_device, layout.numSets(), layout.natives(), sets.data());
            if (result == VK_SUCCESS) break;
            if (result != VK_ERROR_OUT_OF_POOL_MEMORY && result != VK_ERROR_FRAGMENTED_POOL) break;
        }
        if (result == VK_ERROR_OUT_OF_POOL_MEMORY || result == VK_ERROR_FRAGMENTED_POOL)
        {
            tracker.descriptorPoolContext.dynamic.emplace_back();
            auto& pool = tracker.descriptorPoolContext.dynamic.back();
            result = pool.initialize(m_device, poolDescription, DescriptorPoolType_Static);
            if (result == VK_SUCCESS)
                result = pool.allocate(m_device, layout.numSets(), layout.natives(), sets.data());
            else
                tracker.descriptorPoolContext.dynamic.pop_back();
        }
    }
    if (result != VK_SUCCESS)
    {
        R_ERROR("Vulkan", "Failed to allocate descriptor sets (VkResult %d).", result);
        m_result = result;
        return false;
    }

    std::vector<VkWriteDescriptorSet> writes;
    std::vector<VkDescriptorBufferInfo> buffers;
    std::vector<VkDescriptorImageInfo> images;
    std::vector<VkAccelerationStructureKHR> accelerationStructures;
    std::vector<VkWriteDescriptorSetAccelerationStructureKHR> accelerationWrites;
    writes.reserve(resourceCount + samplerCount);
    buffers.reserve(resourceCount);
    images.reserve(resourceCount + samplerCount);
    accelerationStructures.reserve(resourceCount);
    accelerationWrites.reserve(resourceCount);
    const VkPhysicalDeviceLimits limits = VulkanAdapter::gatherProperties(tracker.device.getAdapter()->get()).limits;
    for (uint i = 0; i < layout.numBinds(); ++i)
    {
        const auto binding = layout.getBind(i);
        const VkDescriptorType descriptorType = Descriptor::resolveType(binding.type, binding.dimension);
        for (uint element = 0; element < binding.descriptorCount; ++element)
        {
            VkWriteDescriptorSet write = {};
            write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            write.dstSet = sets[binding.space];
            write.dstBinding = binding.binding;
            write.dstArrayElement = element;
            write.descriptorCount = 1;
            write.descriptorType = descriptorType;
            if (binding.type == DescriptorType_Sampler)
            {
                VkSampler sampler = tracker.device.getSampler(m_samplerTable[binding.tableOffset + element]);
                if (!sampler)
                {
                    R_ERROR("Vulkan", "Descriptor table contains an invalid sampler.");
                    m_result = VK_ERROR_INITIALIZATION_FAILED;
                    return false;
                }
                images.push_back({});
                images.back().sampler = sampler;
                write.pImageInfo = &images.back();
            }
            else if (m_resourceTable[binding.tableOffset + element] & kCommandConstantBufferViewBit)
            {
                const auto found = m_constantBuffers.find(m_resourceTable[binding.tableOffset + element]);
                if (found == m_constantBuffers.end() || binding.type != DescriptorType_ConstantBuffer ||
                    binding.dimension != ResourceViewDimension_Buffer)
                {
                    R_ERROR("Vulkan", "Command list constant buffers can only be bound as constant buffers by the list which allocated them.");
                    m_result = VK_ERROR_INITIALIZATION_FAILED;
                    return false;
                }
                buffers.push_back(found->second);
                write.pBufferInfo = &buffers.back();
            }
            else
            {
                const Descriptor* descriptor = tracker.device.findResourceView(m_resourceTable[binding.tableOffset + element], tracker.frameSerial);
                const ResourceViewType expected = binding.type == DescriptorType_ConstantBuffer ? ResourceViewType_ConstantBuffer :
                    binding.type == DescriptorType_ShaderResource ? ResourceViewType_ShaderResource : ResourceViewType_UnorderedAccess;
                if (!descriptor || descriptor->viewType != expected || descriptor->dimension != binding.dimension ||
                    (!descriptor->resource && !descriptor->accelerationStructure) ||
                    (descriptor->resource && descriptor->resource->getDevice() != m_device) ||
                    (descriptor->accelerationStructure && descriptor->accelerationStructure->device != m_device))
                {
                    R_ERROR("Vulkan", "Descriptor table contains an incompatible resource view.");
                    m_result = VK_ERROR_INITIALIZATION_FAILED;
                    return false;
                }
                if (descriptor->accelerationStructure)
                {
                    accelerationStructures.push_back(descriptor->accelerationStructure->handle);
                    VkWriteDescriptorSetAccelerationStructureKHR accelerationWrite = {};
                    accelerationWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
                    accelerationWrite.accelerationStructureCount = 1;
                    accelerationWrite.pAccelerationStructures = &accelerationStructures.back();
                    accelerationWrites.push_back(accelerationWrite);
                    write.pNext = &accelerationWrites.back();
                }
                else if (descriptor->resource->isBuffer())
                {
                    BufferView view = {};
                    std::memcpy(&view, &descriptor->handle, sizeof(view));
                    const VkDeviceSize alignment = descriptorType == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                        ? limits.minUniformBufferOffsetAlignment : limits.minStorageBufferOffsetAlignment;
                    const VkDeviceSize maxRange = descriptorType == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                        ? limits.maxUniformBufferRange : limits.maxStorageBufferRange;
                    if (!view.sizeBytes || view.sizeBytes > maxRange || (alignment && view.offset % alignment))
                    {
                        R_ERROR("Vulkan", "Buffer descriptor range or alignment is invalid.");
                        m_result = VK_ERROR_INITIALIZATION_FAILED;
                        return false;
                    }
                    buffers.push_back({descriptor->resource->getAs<VkBuffer>(), view.offset, view.sizeBytes});
                    write.pBufferInfo = &buffers.back();
                }
                else
                {
                    images.push_back({});
                    images.back().imageView = descriptor->getAs<VkImageView>();
                    images.back().imageLayout = binding.type == DescriptorType_UnorderedAccess
                        ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                    write.pImageInfo = &images.back();
                }
            }
            writes.push_back(write);
        }
    }
    vkUpdateDescriptorSets(m_device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
    if (persistent)
    {
        // Publish only after the sets are fully written; this may swap in sets another thread cached first.
        tracker.device.storePersistentDescriptorSets(std::move(cacheKey), persistentPoolIndex, sets);
        cleanup.active = false;
    }
    vkCmdBindDescriptorSets(tracker.commandbuffer, m_currentPipeline.bindPoint, layout.getHandle(),
        0, layout.numSets(), sets.data(), 0, nullptr);
    m_descriptorsDirty = false;
    return true;
}

void VulkanCommandListEncoder::encodeDispatch(const CommandStreamChunk&, UPtr address, StateTracker& tracker)
{
    if (m_currentPipeline.bindPoint != VK_PIPELINE_BIND_POINT_COMPUTE || !bindDescriptors(tracker))
    {
        if (m_result == VK_SUCCESS)
        {
            R_ERROR("Vulkan", "Dispatch requires a compute pipeline.");
            m_result = VK_ERROR_INITIALIZATION_FAILED;
        }
        return;
    }
    flushBarriers(tracker);
    const auto* command = reinterpret_cast<const DispatchCommand*>(address + sizeof(CommandHeader));
    vkCmdDispatch(tracker.commandbuffer, command->x, command->y, command->z);
}

bool VulkanCommandListEncoder::prepareCopy(const CommandStreamChunk& chunk, StateTracker& tracker,
    Resource* destination, Resource* source)
{
    if ((chunk.type == CommandType_Bundle && (chunk.flags & CommandStreamChunk::Flag_InRenderPass)) ||
        !tracker.device.ownsResource(destination, tracker.frameSerial) ||
        !tracker.device.ownsResource(source, tracker.frameSerial))
    {
        R_ERROR("Vulkan", "Copies require resources owned by this device, outside a render-pass bundle.");
        m_result = VK_ERROR_INITIALIZATION_FAILED;
        return false;
    }
    flushBarriers(tracker);
    return true;
}

void VulkanCommandListEncoder::encodeCopyBuffer(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker)
{
    const auto* command = reinterpret_cast<const CopyBufferCommand*>(address + sizeof(CommandHeader));
    if (prepareCopy(chunk, tracker, command->destination, command->source) &&
        !recordBufferCopy(tracker.commandbuffer, static_cast<VulkanResource*>(command->destination),
            static_cast<VulkanResource*>(command->source), command->sizeBytes,
            command->destinationOffset, command->sourceOffset))
    {
        m_result = VK_ERROR_INITIALIZATION_FAILED;
    }
}

void VulkanCommandListEncoder::encodeCopyResource(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker)
{
    const auto* command = reinterpret_cast<const CopyResourceCommand*>(address + sizeof(CommandHeader));
    if (prepareCopy(chunk, tracker, command->destination, command->source) &&
        !recordResourceCopy(tracker.commandbuffer, static_cast<VulkanResource*>(command->destination),
            static_cast<VulkanResource*>(command->source)))
    {
        m_result = VK_ERROR_INITIALIZATION_FAILED;
    }
}

void VulkanCommandListEncoder::encodeDispatchRays(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker)
{
    if ((chunk.type == CommandType_Bundle && (chunk.flags & CommandStreamChunk::Flag_InRenderPass)) ||
        !m_currentPipeline.isValid() || m_currentPipeline.type != PipelineType_RayTrace)
    {
        R_ERROR("Vulkan", "Ray dispatch requires a ray tracing pipeline outside a render-pass bundle.");
        m_result = VK_ERROR_INITIALIZATION_FAILED;
        return;
    }
    auto trace = reinterpret_cast<PFN_vkCmdTraceRaysKHR>(vkGetDeviceProcAddr(m_device, "vkCmdTraceRaysKHR"));
    if (!trace || !m_currentPipeline.raygen.deviceAddress)
    {
        R_ERROR("Vulkan", "Ray tracing dispatch is unavailable.");
        m_result = VK_ERROR_INITIALIZATION_FAILED;
        return;
    }
    uint32_t familyCount = 0;
    const VkPhysicalDevice physical = tracker.device.getAdapter()->get();
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &familyCount, nullptr);
    std::vector<VkQueueFamilyProperties> families(familyCount);
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &familyCount, families.data());
    if (tracker.queueFamilyIndex >= familyCount || !(families[tracker.queueFamilyIndex].queueFlags & VK_QUEUE_COMPUTE_BIT))
    {
        R_ERROR("Vulkan", "Ray dispatch requires a compute-capable queue.");
        m_result = VK_ERROR_INITIALIZATION_FAILED;
        return;
    }
    VkPhysicalDeviceRayTracingPipelinePropertiesKHR rayProperties = {};
    rayProperties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_PROPERTIES_KHR;
    VkPhysicalDeviceProperties2 properties = {};
    properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    properties.pNext = &rayProperties;
    vkGetPhysicalDeviceProperties2(tracker.device.getAdapter()->get(), &properties);
    const auto* command = reinterpret_cast<const DispatchCommand*>(address + sizeof(CommandHeader));
    const uint64_t xy = uint64_t(command->x) * command->y;
    if (command->x > uint64_t(properties.properties.limits.maxComputeWorkGroupCount[0]) * properties.properties.limits.maxComputeWorkGroupSize[0] ||
        command->y > uint64_t(properties.properties.limits.maxComputeWorkGroupCount[1]) * properties.properties.limits.maxComputeWorkGroupSize[1] ||
        command->z > uint64_t(properties.properties.limits.maxComputeWorkGroupCount[2]) * properties.properties.limits.maxComputeWorkGroupSize[2] ||
        (command->z && xy > rayProperties.maxRayDispatchInvocationCount / command->z))
    {
        R_ERROR("Vulkan", "Ray dispatch dimensions exceed device limits.");
        m_result = VK_ERROR_INITIALIZATION_FAILED;
        return;
    }
    flushBarriers(tracker);
    if (!bindDescriptors(tracker)) return;
    const VkStridedDeviceAddressRegionKHR callable = {};
    trace(tracker.commandbuffer, &m_currentPipeline.raygen, &m_currentPipeline.miss, &m_currentPipeline.hit,
        &callable, command->x, command->y, command->z);
}

void VulkanCommandListEncoder::encodeDispatchMesh(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker)
{
    if ((!isInRenderPass() && !(chunk.type == CommandType_Bundle && (chunk.flags & CommandStreamChunk::Flag_InRenderPass))) ||
        !m_currentPipeline.isValid() || m_currentPipeline.type != PipelineType_Mesh)
    {
        R_ERROR("Vulkan", "Mesh dispatch requires an active render pass and a mesh pipeline.");
        m_result = VK_ERROR_INITIALIZATION_FAILED;
        return;
    }
    auto drawMeshTasks = reinterpret_cast<PFN_vkCmdDrawMeshTasksEXT>(vkGetDeviceProcAddr(m_device, "vkCmdDrawMeshTasksEXT"));
    if (!drawMeshTasks)
    {
        R_ERROR("Vulkan", "Mesh shader dispatch is not enabled on this device.");
        m_result = VK_ERROR_INITIALIZATION_FAILED;
        return;
    }
    VkPhysicalDeviceMeshShaderPropertiesEXT meshProperties = {};
    meshProperties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_PROPERTIES_EXT;
    VkPhysicalDeviceProperties2 properties = {};
    properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    properties.pNext = &meshProperties;
    vkGetPhysicalDeviceProperties2(tracker.device.getAdapter()->get(), &properties);
    const auto* command = reinterpret_cast<const DispatchCommand*>(address + sizeof(CommandHeader));
    const uint32_t* limits = m_currentPipeline.hasTaskShader ? meshProperties.maxTaskWorkGroupCount : meshProperties.maxMeshWorkGroupCount;
    const uint32_t total = m_currentPipeline.hasTaskShader ? meshProperties.maxTaskWorkGroupTotalCount : meshProperties.maxMeshWorkGroupTotalCount;
    if (command->x > limits[0] || command->y > limits[1] || command->z > limits[2] ||
        (command->z && static_cast<uint64_t>(command->x) * command->y > total / command->z))
    {
        R_ERROR("Vulkan", "Mesh dispatch workgroup count exceeds device limits.");
        m_result = VK_ERROR_INITIALIZATION_FAILED;
        return;
    }
    if (bindDescriptors(tracker))
        drawMeshTasks(tracker.commandbuffer, command->x, command->y, command->z);
}

void VulkanCommandListEncoder::encodeDraw(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker)
{
    if (!isInRenderPass() && !(chunk.type == CommandType_Bundle && (chunk.flags & CommandStreamChunk::Flag_InRenderPass)))
    {
        R_ERROR("Vulkan", "Draw requires an active render pass.");
        m_result = VK_ERROR_INITIALIZATION_FAILED;
        return;
    }
    if (m_currentPipeline.type != PipelineType_Graphics || !bindDescriptors(tracker))
    {
        if (m_result == VK_SUCCESS)
        {
            R_ERROR("Vulkan", "Draw requires a graphics pipeline.");
            m_result = VK_ERROR_INITIALIZATION_FAILED;
        }
        return;
    }
    const auto* command = reinterpret_cast<const DrawInstancedCommand*>(address + sizeof(CommandHeader));
    vkCmdDraw(tracker.commandbuffer, command->vertexCount, command->instanceCount, command->baseVertex, command->baseInstance);
}

bool VulkanCommandListEncoder::validateIndirectBuffer(StateTracker& tracker, Resource* resource, U64 offset,
    U32 count, U32 stride, U32 argumentSize)
{
    if (!tracker.device.ownsResource(resource, tracker.frameSerial))
    {
        R_ERROR("Vulkan", "Indirect commands require a buffer owned by this device.");
        m_result = VK_ERROR_INITIALIZATION_FAILED;
        return false;
    }
    auto* buffer = static_cast<VulkanResource*>(resource);
    const U64 size = buffer->getDescription().width;
    if (!buffer->isBuffer() || !(buffer->getDescription().usage & ResourceUsage_IndirectBuffer) ||
        offset % 4 || offset >= size ||
        (count > 1 && (stride % 4 || stride < argumentSize)) ||
        (count && (U64(count - 1) * stride + argumentSize > size - offset)))
    {
        R_ERROR("Vulkan", "Invalid indirect buffer usage, offset, stride, or range.");
        m_result = VK_ERROR_INITIALIZATION_FAILED;
        return false;
    }
    return true;
}

void VulkanCommandListEncoder::encodeIndirectDraw(const CommandStreamChunk& chunk, UPtr address,
    StateTracker& tracker, bool indexed)
{
    if (!(tracker.queueFlags & VK_QUEUE_GRAPHICS_BIT) ||
        (!isInRenderPass() && !(chunk.type == CommandType_Bundle && (chunk.flags & CommandStreamChunk::Flag_InRenderPass))) ||
        !m_currentPipeline.isValid() || m_currentPipeline.type != PipelineType_Graphics ||
        (indexed && !m_indexElementSize))
    {
        R_ERROR("Vulkan", "Indirect draw requires a graphics queue, render pass, graphics pipeline, and an index buffer when indexed.");
        m_result = VK_ERROR_INITIALIZATION_FAILED;
        return;
    }
    const auto* command = reinterpret_cast<const DrawIndirectCommand*>(address + sizeof(CommandHeader));
    const U32 argumentSize = indexed ? sizeof(VkDrawIndexedIndirectCommand) : sizeof(VkDrawIndirectCommand);
    if (!validateIndirectBuffer(tracker, command->buffer, command->offset, command->drawCount, command->stride, argumentSize))
        return;
    VkPhysicalDeviceFeatures features = {};
    vkGetPhysicalDeviceFeatures(tracker.device.getAdapter()->get(), &features);
    const auto limits = VulkanAdapter::gatherProperties(tracker.device.getAdapter()->get()).limits;
    if (command->drawCount > limits.maxDrawIndirectCount || (command->drawCount > 1 && !features.multiDrawIndirect))
    {
        R_ERROR("Vulkan", "Indirect draw count exceeds device capabilities.");
        m_result = VK_ERROR_INITIALIZATION_FAILED;
        return;
    }
    if (!bindDescriptors(tracker)) return;
    const VkBuffer buffer = static_cast<VulkanResource*>(command->buffer)->getAs<VkBuffer>();
    if (indexed)
        vkCmdDrawIndexedIndirect(tracker.commandbuffer, buffer, command->offset, command->drawCount, command->stride);
    else
        vkCmdDrawIndirect(tracker.commandbuffer, buffer, command->offset, command->drawCount, command->stride);
}

void VulkanCommandListEncoder::encodeDrawIndirect(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker)
{
    encodeIndirectDraw(chunk, address, tracker, false);
}

void VulkanCommandListEncoder::encodeDrawIndexedIndirect(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker)
{
    encodeIndirectDraw(chunk, address, tracker, true);
}

void VulkanCommandListEncoder::encodeDispatchMeshIndirect(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker)
{
    if (!(tracker.queueFlags & VK_QUEUE_GRAPHICS_BIT) ||
        (!isInRenderPass() && !(chunk.type == CommandType_Bundle && (chunk.flags & CommandStreamChunk::Flag_InRenderPass))) ||
        !m_currentPipeline.isValid() || m_currentPipeline.type != PipelineType_Mesh)
    {
        R_ERROR("Vulkan", "Indirect mesh dispatch requires a graphics queue, render pass, and mesh pipeline.");
        m_result = VK_ERROR_INITIALIZATION_FAILED;
        return;
    }
    const auto drawMeshTasks = reinterpret_cast<PFN_vkCmdDrawMeshTasksIndirectEXT>(
        vkGetDeviceProcAddr(m_device, "vkCmdDrawMeshTasksIndirectEXT"));
    if (!drawMeshTasks)
    {
        R_ERROR("Vulkan", "Indirect mesh dispatch is not enabled on this device.");
        m_result = VK_ERROR_INITIALIZATION_FAILED;
        return;
    }
    const auto* command = reinterpret_cast<const DispatchMeshIndirectCommand*>(address + sizeof(CommandHeader));
    if (!validateIndirectBuffer(tracker, command->buffer, command->offset, 1, 0, sizeof(VkDrawMeshTasksIndirectCommandEXT)) ||
        !bindDescriptors(tracker))
        return;
    drawMeshTasks(tracker.commandbuffer, static_cast<VulkanResource*>(command->buffer)->getAs<VkBuffer>(),
        command->offset, 1, sizeof(VkDrawMeshTasksIndirectCommandEXT));
}

static_assert(sizeof(DrawInstancedIndirectArguments) == sizeof(VkDrawIndirectCommand), "Indirect draw layout mismatch.");
static_assert(sizeof(DrawIndexedInstancedIndirectArguments) == sizeof(VkDrawIndexedIndirectCommand), "Indexed indirect draw layout mismatch.");
static_assert(sizeof(DispatchMeshIndirectArguments) == sizeof(VkDrawMeshTasksIndirectCommandEXT), "Indirect mesh layout mismatch.");

void VulkanCommandListEncoder::encodeBindVertexBuffer(const CommandStreamChunk&, UPtr address, StateTracker& tracker)
{
    const auto* command = reinterpret_cast<const BindVertexBufferCommand*>(address + sizeof(CommandHeader));
    const auto limits = VulkanAdapter::gatherProperties(tracker.device.getAdapter()->get()).limits;
    if (!tracker.device.ownsResource(command->buffer, tracker.frameSerial) || command->binding >= limits.maxVertexInputBindings)
    {
        R_ERROR("Vulkan", "Invalid vertex buffer or binding index.");
        m_result = VK_ERROR_INITIALIZATION_FAILED;
        return;
    }
    auto* buffer = static_cast<VulkanResource*>(command->buffer);
    if (!buffer->isBuffer() || !(buffer->getDescription().usage & ResourceUsage_VertexBuffer) ||
        command->offsetBytes >= buffer->getDescription().width)
    {
        R_ERROR("Vulkan", "Invalid vertex buffer usage or offset.");
        m_result = VK_ERROR_INITIALIZATION_FAILED;
        return;
    }
    VkBuffer native = buffer->getAs<VkBuffer>();
    VkDeviceSize offset = command->offsetBytes;
    vkCmdBindVertexBuffers(tracker.commandbuffer, command->binding, 1, &native, &offset);
}

void VulkanCommandListEncoder::encodeBindIndexBuffer(const CommandStreamChunk&, UPtr address, StateTracker& tracker)
{
    const auto* command = reinterpret_cast<const BindIndexBufferCommand*>(address + sizeof(CommandHeader));
    if (!tracker.device.ownsResource(command->buffer, tracker.frameSerial) ||
        (command->type != IndexType_Unsigned16 && command->type != IndexType_Unsigned32))
    {
        R_ERROR("Vulkan", "Invalid index buffer or index type.");
        m_result = VK_ERROR_INITIALIZATION_FAILED;
        return;
    }
    auto* buffer = static_cast<VulkanResource*>(command->buffer);
    const U32 elementSize = command->type == IndexType_Unsigned16 ? 2 : 4;
    if (!buffer->isBuffer() || !(buffer->getDescription().usage & ResourceUsage_IndexBuffer) ||
        command->offsetBytes >= buffer->getDescription().width || command->offsetBytes % elementSize)
    {
        R_ERROR("Vulkan", "Invalid index buffer usage or offset.");
        m_result = VK_ERROR_INITIALIZATION_FAILED;
        return;
    }
    vkCmdBindIndexBuffer(tracker.commandbuffer, buffer->getAs<VkBuffer>(), command->offsetBytes,
        elementSize == 2 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
    m_indexBufferSize = buffer->getDescription().width;
    m_indexBufferOffset = command->offsetBytes;
    m_indexElementSize = elementSize;
}

void VulkanCommandListEncoder::encodeDrawIndexed(const CommandStreamChunk& chunk, UPtr address, StateTracker& tracker)
{
    if (!isInRenderPass() && !(chunk.type == CommandType_Bundle && (chunk.flags & CommandStreamChunk::Flag_InRenderPass)))
    {
        R_ERROR("Vulkan", "Indexed draw requires an active render pass.");
        m_result = VK_ERROR_INITIALIZATION_FAILED;
        return;
    }
    const auto* command = reinterpret_cast<const DrawIndexedInstancedCommand*>(address + sizeof(CommandHeader));
    if (!m_indexElementSize || (U64(command->startIndex) + command->indexCount) * m_indexElementSize >
        m_indexBufferSize - m_indexBufferOffset)
    {
        R_ERROR("Vulkan", "Indexed draw exceeds the bound index buffer or no index buffer is bound.");
        m_result = VK_ERROR_INITIALIZATION_FAILED;
        return;
    }
    if (m_currentPipeline.type != PipelineType_Graphics || !bindDescriptors(tracker))
    {
        if (m_result == VK_SUCCESS)
        {
            R_ERROR("Vulkan", "Indexed draw requires a graphics pipeline.");
            m_result = VK_ERROR_INITIALIZATION_FAILED;
        }
        return;
    }
    vkCmdDrawIndexed(tracker.commandbuffer, command->indexCount, command->instanceCount,
        command->startIndex, command->baseVertex, command->startInstance);
}

void VulkanCommandListEncoder::encodeSetViewport(const CommandStreamChunk&, UPtr address, StateTracker& tracker)
{
    const Viewport& viewport = reinterpret_cast<SetViewportCommand*>(address + sizeof(CommandHeader))->viewport;

    VkViewport vkViewport = { };
    vkViewport.x = viewport.x;
    vkViewport.y = viewport.y;
    vkViewport.width = viewport.width;
    vkViewport.height = viewport.height;
    vkViewport.minDepth = viewport.minDepth;
    vkViewport.maxDepth = viewport.maxDepth;

    vkCmdSetViewport(tracker.commandbuffer, 0, 1, &vkViewport);
}

void VulkanCommandListEncoder::encodeSetScissor(const CommandStreamChunk&, UPtr address, StateTracker& tracker)
{
    const Rect& scissor = reinterpret_cast<SetScissorCommand*>(address + sizeof(CommandHeader))->scissor;

    VkRect2D vkScissor = { };
    vkScissor.offset.x = static_cast<int32_t>(scissor.x);
    vkScissor.offset.y = static_cast<int32_t>(scissor.y);
    vkScissor.extent.width = static_cast<uint32_t>(scissor.width);
    vkScissor.extent.height = static_cast<uint32_t>(scissor.height);

    vkCmdSetScissor(tracker.commandbuffer, 0, 1, &vkScissor);
}

void VulkanCommandListEncoder::endRenderPass(StateTracker& tracker)
{
    if (isInRenderPass())
    {
        vkCmdEndRendering(tracker.commandbuffer);
        setInRenderPass(false);
        m_depthStencilAspects = 0;
        m_renderExtent = {};
    }
}

void VulkanCommandListEncoder::beginRenderPass(StateTracker& tracker, UPtr renderpassAddress)
{
    BindRenderTargetsHeader* renderTargetsHeader = (BindRenderTargetsHeader*)(renderpassAddress + sizeof(CommandHeader));
    if (renderTargetsHeader->numRenderTargets == 0 && renderTargetsHeader->hasDepthStencil == 0)
    {
        return;
    }
    if (renderTargetsHeader->numRenderTargets > 8)
    {
        R_ERROR("Vulkan", "Too many render targets.");
        m_result = VK_ERROR_INITIALIZATION_FAILED;
        return;
    }
    VkRenderingInfo renderingInfo = { };
    renderingInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    renderingInfo.colorAttachmentCount = renderTargetsHeader->numRenderTargets;
    renderingInfo.layerCount = 1;
    renderingInfo.renderArea.offset.x = 0;
    renderingInfo.renderArea.offset.y = 0;
    renderingInfo.flags = 0;

    if (renderTargetsHeader->flags & BindRenderTargetsHeader::Flag_InheritsBundles)
        renderingInfo.flags |= VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT;
    if (renderTargetsHeader->flags & BindRenderTargetsHeader::Flag_ContentsInline)
        renderingInfo.flags |= VK_RENDERING_CONTENTS_INLINE_BIT_KHR;

    VkRenderingAttachmentInfo colorAttachments[8] = { };
    VkRenderingAttachmentInfo depthAttachment = { };
    VkRenderingAttachmentInfo stencilAttachment = { };
    
    RenderPassAttachment* viewId = reinterpret_cast<RenderPassAttachment*>((UPtr)renderTargetsHeader + sizeof(BindRenderTargetsHeader));
    VkExtent2D extent = { UINT32_MAX, UINT32_MAX };
    for (uint i = 0; i < renderTargetsHeader->numRenderTargets; ++i)
    {
        const Descriptor* nativeView = tracker.device.findResourceView(viewId[i].view, tracker.frameSerial);
        if (!nativeView || nativeView->viewType != ResourceViewType_RenderTarget)
        {
            R_ERROR("Vulkan", "Invalid render target view.");
            m_result = VK_ERROR_INITIALIZATION_FAILED;
            return;
        }
        colorAttachments[i].sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        colorAttachments[i].imageView = nativeView->getAs<VkImageView>();
        colorAttachments[i].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        colorAttachments[i].loadOp = Vulkan::getAttachmentLoadOp(viewId[i].loadOp);
        colorAttachments[i].storeOp = Vulkan::getAttachmentStoreOp(viewId[i].storeOp);

        std::copy_n(viewId[i].clearColor, 4, colorAttachments[i].clearValue.color.float32);
        extent.width = std::min(extent.width, nativeView->resource->getWidth());
        extent.height = std::min(extent.height, nativeView->resource->getHeight());
    }

    if (renderTargetsHeader->hasDepthStencil)
    {
        const Descriptor* nativeView = tracker.device.findResourceView(viewId[renderTargetsHeader->numRenderTargets].view, tracker.frameSerial);
        if (!nativeView || nativeView->viewType != ResourceViewType_DepthStencil)
        {
            R_ERROR("Vulkan", "Invalid depth-stencil view.");
            m_result = VK_ERROR_INITIALIZATION_FAILED;
            return;
        }
        depthAttachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        depthAttachment.imageView = nativeView->getAs<VkImageView>();
        depthAttachment.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        depthAttachment.loadOp = Vulkan::getAttachmentLoadOp(viewId[renderTargetsHeader->numRenderTargets].loadOp);
        depthAttachment.storeOp = Vulkan::getAttachmentStoreOp(viewId[renderTargetsHeader->numRenderTargets].storeOp);
        stencilAttachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        stencilAttachment.imageView = nativeView->getAs<VkImageView>();
        stencilAttachment.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        stencilAttachment.loadOp = Vulkan::getAttachmentLoadOp(viewId[renderTargetsHeader->numRenderTargets].loadOp);
        stencilAttachment.storeOp = Vulkan::getAttachmentStoreOp(viewId[renderTargetsHeader->numRenderTargets].storeOp);
        VkImageAspectFlags aspects = Vulkan::getImageAspectFlags(Vulkan::getVulkanFormat(nativeView->format));
        m_depthStencilAspects = aspects;
        if (aspects & VK_IMAGE_ASPECT_DEPTH_BIT)
            renderingInfo.pDepthAttachment = &depthAttachment;
        if (aspects & VK_IMAGE_ASPECT_STENCIL_BIT)
            renderingInfo.pStencilAttachment = &stencilAttachment;

        extent.width = std::min(extent.width, nativeView->resource->getWidth());
        extent.height = std::min(extent.height, nativeView->resource->getHeight());
    }

    renderingInfo.renderArea.extent = extent;
    renderingInfo.pColorAttachments = colorAttachments;

    vkCmdBeginRendering(tracker.commandbuffer, &renderingInfo);
    m_renderExtent = extent;
    setInRenderPass(true);
}

void VulkanCommandListEncoder::flushBarriers(StateTracker& tracker)
{
    endRenderPass(tracker);

    for (auto& it : barriers)
    {
        PipelineStage stage = it.first;
        vkCmdPipelineBarrier(tracker.commandbuffer,
            stage.srcStageFlags, stage.dstStageFlags, VK_DEPENDENCY_BY_REGION_BIT, 
            0, nullptr,
             it.second.bufferBarriers.size(), it.second.bufferBarriers.data(), 
            it.second.imageBarriers.size(), it.second.imageBarriers.data());
        it.second.imageBarriers.clear();
        it.second.bufferBarriers.clear();
    }
    barriers.clear();
}
} // Vulkan
} // RenderApi
} // Recluse