#include <iostream>
#include <cstring>

#include <Recluse/RenderApi/Context.hpp>
#include <Recluse/RenderApi/CommandList.hpp>
#include <Recluse/Logger.hpp>

#include <gtest/gtest.h>

#include <Shared/CommandOps.hpp>

using namespace std;

using namespace Recluse;
using namespace Recluse::RenderApi;

TEST(CommandListTest, SimpleCommand)
{
    memory_arena arena(R_MB(16));
    CommandList list(arena);

    list.begin();
    list.end();

    const CommandStreamChunk& chunk = list.getPrimaryChunk();

    uint offsetBytes = 0;
    UPtr cursor = chunk.baseAddress;

    CommandHeader* header = reinterpret_cast<CommandHeader*>(cursor);
    EXPECT_EQ(header->opcode, CommandOpcode_Begin);
    EXPECT_EQ(header->size, 0);

    cursor += sizeof(CommandHeader);

    header = reinterpret_cast<CommandHeader*>(cursor);
    EXPECT_EQ(header->opcode, CommandOpcode_End);
    EXPECT_EQ(header->size, 0);

    EXPECT_EQ(chunk.sizeBytes, 8);
    list.reset();

    EXPECT_EQ(list.getNumChunks(), 0);
}

TEST(CommandListTest, NestedLabelsCaptureSnapshotsAndBalance)
{
    memory_arena arena(R_MB(16));
    CommandList list(arena);
    char name[] = "outer";
    F32 color[] = { 0.1f, 0.2f, 0.3f, 0.4f };
    list.begin();
    list.endLabel();
    list.beginLabel(nullptr, color);
    list.beginLabel(name, nullptr);
    list.beginLabel(name, color);
    name[0] = 'X';
    color[0] = 0.9f;
    list.beginLabel("inner", color);
    list.endLabel();
    list.end();
    EXPECT_EQ(list.getStatus(), CommandListStatus_Recording);
    list.endLabel();
    list.endLabel();
    list.end();
    ASSERT_EQ(list.getStatus(), CommandListStatus_Ready);

    UPtr cursor = list.getPrimaryChunk().baseAddress + sizeof(CommandHeader);
    auto* header = reinterpret_cast<CommandHeader*>(cursor);
    ASSERT_EQ(header->opcode, CommandOpcode_BeginLabel);
    ASSERT_EQ(header->size, sizeof(BeginLabelCommand));
    auto* label = CommandHeader::dataOffset<BeginLabelCommand>(header);
    EXPECT_STREQ(label->label, "outer");
    EXPECT_FLOAT_EQ(label->color[0], 0.1f);
    EXPECT_FLOAT_EQ(label->color[3], 0.4f);
    cursor += CommandHeader::packetSizeBytes(header);
    header = reinterpret_cast<CommandHeader*>(cursor);
    ASSERT_EQ(header->opcode, CommandOpcode_BeginLabel);
    label = CommandHeader::dataOffset<BeginLabelCommand>(header);
    EXPECT_STREQ(label->label, "inner");
    EXPECT_FLOAT_EQ(label->color[0], 0.9f);
    cursor += CommandHeader::packetSizeBytes(header);
    for (int i = 0; i < 2; ++i)
    {
        header = reinterpret_cast<CommandHeader*>(cursor);
        ASSERT_EQ(header->opcode, CommandOpcode_EndLabel);
        EXPECT_EQ(header->size, 0);
        cursor += CommandHeader::packetSizeBytes(header);
    }
    header = reinterpret_cast<CommandHeader*>(cursor);
    ASSERT_EQ(header->opcode, CommandOpcode_End);
    EXPECT_EQ(cursor + sizeof(CommandHeader), list.getPrimaryChunk().baseAddress + list.getPrimaryChunk().sizeBytes);

    list.reset();
    list.begin();
    list.beginLabel("after reset", color);
    list.endLabel();
    list.end();
    EXPECT_EQ(list.getStatus(), CommandListStatus_Ready);
}

TEST(CommandListTest, MovingOpenLabelPreservesNesting)
{
    memory_arena arena(R_MB(32));
    CommandList original(arena);
    const F32 color[] = { 1, 0, 0, 1 };
    original.begin();
    original.beginLabel("scope", color);
    CommandList moved(std::move(original));
    moved.endLabel();
    moved.end();
    EXPECT_EQ(moved.getStatus(), CommandListStatus_Ready);
}

TEST(CommandListTest, TableBindingsCaptureIndependentSnapshots)
{
    memory_arena arena(R_MB(16));
    CommandList list(arena);
    ResourceView resources[] = { 11, 22 };
    SamplerId samplers[] = { 33, 44 };

    list.begin();
    list.bindResourceTable(resources, sizeof(resources));
    list.bindSamplerTable(samplers, sizeof(samplers), Instance_Static);
    resources[0] = 55;
    samplers[0] = 66;
    list.bindResourceTable(resources, sizeof(resources));
    list.end();

    UPtr cursor = list.getPrimaryChunk().baseAddress + sizeof(CommandHeader);
    CommandHeader* header = reinterpret_cast<CommandHeader*>(cursor);
    ASSERT_EQ(header->opcode, CommandOpcode_BindResourceTable);
    auto* first = CommandHeader::dataOffset<BindResourceTableCommand>(header);
    EXPECT_EQ(first->sizeBytes, sizeof(resources));
    EXPECT_EQ(reinterpret_cast<const ResourceView*>(first->resourceTablePtr)[0], 11u);
    EXPECT_EQ(reinterpret_cast<const ResourceView*>(first->resourceTablePtr)[1], 22u);

    cursor += CommandHeader::packetSizeBytes(header);
    header = reinterpret_cast<CommandHeader*>(cursor);
    ASSERT_EQ(header->opcode, CommandOpcode_BindSamplerTable);
    auto* sampler = CommandHeader::dataOffset<BindSamplerTableCommand>(header);
    EXPECT_EQ(sampler->instance, Instance_Static);
    EXPECT_EQ(reinterpret_cast<const SamplerId*>(sampler->samplerTablePtr)[0], 33u);
    EXPECT_EQ(reinterpret_cast<const SamplerId*>(sampler->samplerTablePtr)[1], 44u);

    cursor += CommandHeader::packetSizeBytes(header);
    header = reinterpret_cast<CommandHeader*>(cursor);
    ASSERT_EQ(header->opcode, CommandOpcode_BindResourceTable);
    auto* second = CommandHeader::dataOffset<BindResourceTableCommand>(header);
    EXPECT_EQ(reinterpret_cast<const ResourceView*>(second->resourceTablePtr)[0], 55u);
    EXPECT_NE(first->resourceTablePtr, second->resourceTablePtr);
}

TEST(CommandListTest, RecordsIndexedBufferBindings)
{
    memory_arena arena(R_MB(16));
    CommandList list(arena);
    list.begin();
    list.bindVertexBuffer(3, nullptr, 24);
    list.bindIndexBuffer(nullptr, IndexType_Unsigned32, 12);
    list.drawIndexedInstanced(36, 2, 4, -7, 5);
    list.end();

    UPtr cursor = list.getPrimaryChunk().baseAddress + sizeof(CommandHeader);
    auto* header = reinterpret_cast<CommandHeader*>(cursor);
    ASSERT_EQ(header->opcode, CommandOpcode_BindVertexBuffer);
    const auto* vertex = CommandHeader::dataOffset<BindVertexBufferCommand>(header);
    EXPECT_EQ(vertex->buffer, nullptr);
    EXPECT_EQ(vertex->binding, 3u);
    EXPECT_EQ(vertex->offsetBytes, 24u);
    cursor += CommandHeader::packetSizeBytes(header);
    header = reinterpret_cast<CommandHeader*>(cursor);
    ASSERT_EQ(header->opcode, CommandOpcode_BindIndexBuffer);
    const auto* index = CommandHeader::dataOffset<BindIndexBufferCommand>(header);
    EXPECT_EQ(index->buffer, nullptr);
    EXPECT_EQ(index->type, IndexType_Unsigned32);
    EXPECT_EQ(index->offsetBytes, 12u);
    cursor += CommandHeader::packetSizeBytes(header);
    header = reinterpret_cast<CommandHeader*>(cursor);
    ASSERT_EQ(header->opcode, CommandOpcode_DrawIndexedInstanced);
    const auto* draw = CommandHeader::dataOffset<DrawIndexedInstancedCommand>(header);
    EXPECT_EQ(draw->indexCount, 36u);
    EXPECT_EQ(draw->instanceCount, 2u);
    EXPECT_EQ(draw->startIndex, 4u);
    EXPECT_EQ(draw->baseVertex, -7);
    EXPECT_EQ(draw->startInstance, 5u);
}

TEST(CommandListTest, RecordsIndirectCommands)
{
    memory_arena arena(R_MB(16));
    CommandList list(arena);
    list.begin();
    list.drawInstancedIndirect(nullptr, 12, 3, 32);
    list.drawIndexedInstancedIndirect(nullptr, 44, 2, 24);
    list.dispatchMeshIndirect(nullptr, 100);
    list.end();

    UPtr cursor = list.getPrimaryChunk().baseAddress + sizeof(CommandHeader);
    auto* header = reinterpret_cast<CommandHeader*>(cursor);
    ASSERT_EQ(header->opcode, CommandOpcode_DrawInstancedIndirect);
    ASSERT_EQ(header->size, sizeof(DrawIndirectCommand));
    auto* draw = CommandHeader::dataOffset<DrawIndirectCommand>(header);
    EXPECT_EQ(draw->buffer, nullptr);
    EXPECT_EQ(draw->offset, 12u);
    EXPECT_EQ(draw->drawCount, 3u);
    EXPECT_EQ(draw->stride, 32u);
    cursor += CommandHeader::packetSizeBytes(header);
    header = reinterpret_cast<CommandHeader*>(cursor);
    ASSERT_EQ(header->opcode, CommandOpcode_DrawIndexedInstancedIndirect);
    ASSERT_EQ(header->size, sizeof(DrawIndirectCommand));
    draw = CommandHeader::dataOffset<DrawIndirectCommand>(header);
    EXPECT_EQ(draw->buffer, nullptr);
    EXPECT_EQ(draw->offset, 44u);
    EXPECT_EQ(draw->drawCount, 2u);
    EXPECT_EQ(draw->stride, 24u);
    cursor += CommandHeader::packetSizeBytes(header);
    header = reinterpret_cast<CommandHeader*>(cursor);
    ASSERT_EQ(header->opcode, CommandOpcode_DispatchMeshIndirect);
    ASSERT_EQ(header->size, sizeof(DispatchMeshIndirectCommand));
    const auto* mesh = CommandHeader::dataOffset<DispatchMeshIndirectCommand>(header);
    EXPECT_EQ(mesh->buffer, nullptr);
    EXPECT_EQ(mesh->offset, 100u);
    cursor += CommandHeader::packetSizeBytes(header);
    header = reinterpret_cast<CommandHeader*>(cursor);
    EXPECT_EQ(header->opcode, CommandOpcode_End);
    EXPECT_EQ(cursor + sizeof(CommandHeader), list.getPrimaryChunk().baseAddress + list.getPrimaryChunk().sizeBytes);
}

TEST(CommandListTest, RecordsRayDispatch)
{
    memory_arena arena(R_MB(16));
    CommandList list(arena);
    list.begin();
    list.dispatchRays(640, 480, 2);
    list.end();
    auto* header = reinterpret_cast<CommandHeader*>(list.getPrimaryChunk().baseAddress + sizeof(CommandHeader));
    ASSERT_EQ(header->opcode, CommandOpcode_DispatchRays);
    ASSERT_EQ(header->size, sizeof(DispatchCommand));
    const auto* command = CommandHeader::dataOffset<DispatchCommand>(header);
    EXPECT_EQ(command->x, 640u);
    EXPECT_EQ(command->y, 480u);
    EXPECT_EQ(command->z, 2u);
}

TEST(CommandListTest, AllocatesConstantBuffers)
{
    memory_arena arena(R_MB(16));
    CommandList list(arena);
    void* data = nullptr;
    EXPECT_EQ(list.allocateConstantBuffer(16, &data), 0u);

    list.begin();
    const U32 values[] = { 1, 2, 3, 4 };
    const ResourceView copied = list.allocateConstantBuffer(values, sizeof(values));
    const ResourceView written = list.allocateConstantBuffer(16, &data);
    EXPECT_NE(copied, 0u);
    EXPECT_NE(written, copied);
    ASSERT_NE(data, nullptr);
    EXPECT_EQ(reinterpret_cast<UPtr>(data) % 16, 0u);
    EXPECT_EQ(list.allocateConstantBuffer(0, &data), 0u);
    EXPECT_EQ(data, nullptr);
    EXPECT_EQ(list.allocateConstantBuffer(64 * 1024 + 1, &data), 0u);
    EXPECT_EQ(list.allocateConstantBuffer(nullptr, 16), 0u);
    list.end();

    auto* header = reinterpret_cast<CommandHeader*>(list.getPrimaryChunk().baseAddress + sizeof(CommandHeader));
    ASSERT_EQ(header->opcode, CommandOpcode_AllocateConstantBuffer);
    const auto* command = CommandHeader::dataOffset<AllocateConstantBufferCommand>(header);
    EXPECT_EQ(command->sizeBytes, sizeof(values));
    EXPECT_NE(command->data, static_cast<const void*>(values));
    EXPECT_EQ(std::memcmp(command->data, values, sizeof(values)), 0);
}

TEST(CommandListTest, AllocateTypedTables)
{
    struct alignas(16) ResourceTable { ResourceView views[2]; };
    struct SamplerTable { SamplerId samplers[2]; };

    memory_arena arena(R_MB(16));
    CommandList list(arena);
    ResourceTable* resources = list.allocateResourceTable<ResourceTable>(2);
    SamplerTable* samplers = list.allocateSamplerTable<SamplerTable>();
    ASSERT_NE(resources, nullptr);
    ASSERT_NE(samplers, nullptr);
    EXPECT_EQ(reinterpret_cast<UPtr>(resources) % alignof(ResourceTable), 0u);
    resources[0].views[0] = 1;
    resources[1].views[1] = 2;
    samplers->samplers[1] = 3;
    EXPECT_EQ(resources[0].views[0], 1u);
    EXPECT_EQ(resources[1].views[1], 2u);
    EXPECT_EQ(samplers->samplers[1], 3u);
}