#include <Recluse/RenderApi/CommandList.hpp>
#include <Shared/CommandOps.hpp>
#include <gtest/gtest.h>

using namespace Recluse;
using namespace Recluse::RenderApi;

namespace {
class TestAccelerationStructure : public AccelerationStructure
{
public:
    ResourceView asView() override { return 0; }
};
}

TEST(AccelerationStructureCommandTest, CapturesIndependentBuildInputs)
{
    memory_arena arena(R_MB(16));
    CommandList list(arena);
    TestAccelerationStructure blas;
    TestAccelerationStructure tlas;
    AccelerationStructureTriangles geometry[2] = {};
    geometry[0].vertexCount = 3;
    geometry[1].vertexCount = 6;
    AccelerationStructureInstance instance = {};
    instance.bottomLevel = &blas;
    instance.instanceId = 17;
    instance.transform[0][3] = 4;

    list.begin({CommandType_Primary, Instance_Static});
    EXPECT_EQ(list.buildBottomLevelAccelerationStructure(&blas, geometry, 2), RecluseResult_Ok);
    EXPECT_EQ(list.buildTopLevelAccelerationStructure(&tlas, &instance, 1, true), RecluseResult_Ok);
    geometry[0].vertexCount = 99;
    instance.instanceId = 42;
    instance.transform[0][3] = 8;
    list.end();

    auto* header = reinterpret_cast<CommandHeader*>(list.getPrimaryChunk().baseAddress + sizeof(CommandHeader));
    ASSERT_EQ(header->opcode, CommandOpcode_BuildAccelerationStructure);
    auto* build = CommandHeader::dataOffset<BuildAccelerationStructureCommand>(header);
    EXPECT_EQ(build->destination, &blas);
    EXPECT_FALSE(build->topLevel);
    EXPECT_FALSE(build->update);
    ASSERT_EQ(build->count, 2u);
    const auto* capturedGeometry = static_cast<const AccelerationStructureTriangles*>(build->input);
    EXPECT_EQ(capturedGeometry[0].vertexCount, 3u);
    EXPECT_EQ(capturedGeometry[1].vertexCount, 6u);

    header = reinterpret_cast<CommandHeader*>(reinterpret_cast<UPtr>(header) + CommandHeader::packetSizeBytes(header));
    ASSERT_EQ(header->opcode, CommandOpcode_BuildAccelerationStructure);
    build = CommandHeader::dataOffset<BuildAccelerationStructureCommand>(header);
    EXPECT_EQ(build->destination, &tlas);
    EXPECT_TRUE(build->topLevel);
    EXPECT_TRUE(build->update);
    ASSERT_EQ(build->count, 1u);
    const auto* capturedInstance = static_cast<const AccelerationStructureInstance*>(build->input);
    EXPECT_EQ(capturedInstance->bottomLevel, &blas);
    EXPECT_EQ(capturedInstance->instanceId, 17u);
    EXPECT_FLOAT_EQ(capturedInstance->transform[0][3], 4.0f);
}

TEST(AccelerationStructureCommandTest, RejectsInvalidRecordingWithoutAddingACommand)
{
    memory_arena arena(R_MB(16));
    CommandList list(arena);
    TestAccelerationStructure structure;
    AccelerationStructureTriangles geometry = {};
    EXPECT_EQ(list.buildBottomLevelAccelerationStructure(&structure, &geometry, 1), RecluseResult_InvalidArgs);
    list.begin();
    const U32 initialSize = list.getPrimaryChunk().sizeBytes;
    EXPECT_EQ(list.buildBottomLevelAccelerationStructure(nullptr, &geometry, 1), RecluseResult_InvalidArgs);
    EXPECT_EQ(list.buildBottomLevelAccelerationStructure(&structure, nullptr, 1), RecluseResult_InvalidArgs);
    EXPECT_EQ(list.buildBottomLevelAccelerationStructure(&structure, &geometry, 0), RecluseResult_InvalidArgs);
    EXPECT_EQ(list.buildBottomLevelAccelerationStructure(&structure, &geometry, ~0u), RecluseResult_InvalidArgs);
    EXPECT_EQ(list.getPrimaryChunk().sizeBytes, initialSize);
    list.end();
}

TEST(AccelerationStructureCommandTest, ReportsSnapshotAllocationFailure)
{
    memory_arena arena(R_MB(1));
    CommandList list(arena, 4096, 16);
    TestAccelerationStructure structure;
    AccelerationStructureTriangles geometry = {};
    list.begin();
    const U32 initialSize = list.getPrimaryChunk().sizeBytes;
    EXPECT_EQ(list.buildBottomLevelAccelerationStructure(&structure, &geometry, 1), RecluseResult_Failed);
    EXPECT_EQ(list.getPrimaryChunk().sizeBytes, initialSize);
    list.end();
}
