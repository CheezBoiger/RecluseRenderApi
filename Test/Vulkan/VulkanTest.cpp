#include <Recluse/RenderApi/Context.hpp>
#include <Recluse/RenderApi/Adapter.hpp>
#include <Recluse/RenderApi/Resource.hpp>

#include <Recluse/System/Window.hpp>
#include <Recluse/System/Input.hpp>
#include <Recluse/Logger.hpp>
#include <Recluse/Time.hpp>

#include <Platform/Vulkan/VulkanDevice.hpp>

#include <gtest/gtest.h>
#include <memory>
#include <chrono>
#include <cmath>
#include <cstring>
#include <thread>

#include "VulkanPipelineTestShaders.hpp"

using namespace Recluse;
using namespace Recluse::RenderApi;

namespace
{
const uint32_t descriptorLayoutShader[] =
#include "DescriptorLayoutTest.inc"
;
const uint32_t descriptorImageWriteShader[] =
#include "DescriptorImageWrite.inc"
;
const uint32_t descriptorImageSampleShader[] =
#include "DescriptorImageSample.inc"
;
const uint32_t descriptorDrawVertexShader[] =
#include "DescriptorDrawVert.inc"
;
const uint32_t descriptorDrawFragmentShader[] =
#include "DescriptorDrawFrag.inc"
;
const uint32_t rotatingBoxVertexShader[] =
#include "RotatingBoxVert.inc"
;
const uint32_t rotatingBoxFragmentShader[] =
#include "RotatingBoxFrag.inc"
;

class VulkanPipelineTest : public ::testing::Test
{
protected:
    bool initializeDevice(Bool enableMeshShaders = false, Bool enableRayTracing = false, Bool enableValidation = false)
    {
        Context::Description contextDescription = {};
        contextDescription.applicationName = "PipelineTests";
        contextDescription.engineName = "RecluseRenderApiTests";
        contextDescription.enableValidation = enableValidation;
        context = Context::create(Api::Vulkan, contextDescription);
        if (!context || !context->isValid())
            return false;

        std::vector<Adapter::Information> adapters;
        const u32 adapterCount = context->enumerateAdapterInformation(nullptr, 0);
        if (adapterCount == 0)
            return false;
        adapters.resize(adapterCount);
        context->enumerateAdapterInformation(adapters.data(), adapterCount);
        adapter = context->createAdapter(adapters.front().index);
        if (!adapter)
            return false;

        CommandQueueType queues[] = {
            CommandQueueType_Compute,
            CommandQueueType_Graphics,
            CommandQueueType_Copy
        };
        Device::Description deviceDescription = {};
        deviceDescription.queueTypes = queues;
        deviceDescription.queueTypeCount = static_cast<u32>(sizeof(queues) / sizeof(queues[0]));
        deviceDescription.enableMeshShaders = enableMeshShaders;
        deviceDescription.enableRayTracing = enableRayTracing;
        device = adapter->createDevice(deviceDescription);
        return device != nullptr;
    }

    void TearDown() override
    {
        if (frameProcess && device)
        {
            frameProcess->waitIdle();
            device->freeFrameProcess(frameProcess);
        }
        if (device && adapter)
            adapter->freeDevice(device);
        if (adapter && context)
            context->freeAdapter(adapter);
        if (context)
            Context::free(context);
    }

    Context* context = nullptr;
    Adapter* adapter = nullptr;
    Device* device = nullptr;
    FrameProcess* frameProcess = nullptr;
};

ShaderDescription makeShaderDescription(const uint32_t* code, size_t codeSize)
{
    ShaderDescription shader;
    shader.byteCode = reinterpret_cast<const char*>(code);
    shader.byteCodeSizeBytes = static_cast<U32>(codeSize);
    shader.entryPoint = "main";
    return shader;
}
}

TEST_F(VulkanPipelineTest, CreateComputePipeline)
{
    if (!initializeDevice())
        GTEST_SKIP() << "Vulkan device is unavailable for pipeline tests.";

    PipelineDescription description(PipelineType_Compute, "ComputePipelineTest");
    description.allowCaching = false;
    description.info.compute.cs = makeShaderDescription(VulkanTestShaders::compute, sizeof(VulkanTestShaders::compute));

    Pipeline pipeline = device->createPipeline(description);
    ASSERT_TRUE(pipeline.isValid());
    EXPECT_NE(pipeline.getId(), 0u);
}

TEST_F(VulkanPipelineTest, DescriptorLayoutHandleCopiesInputAndCanBeFreed)
{
    if (!initializeDevice(false, false, true))
        GTEST_SKIP() << "Vulkan device or validation layer is unavailable for pipeline tests.";

    DescriptorTableLayout entries[] = {
        { DescriptorType_ConstantBuffer, ResourceViewDimension_Buffer, 2, 1, 2 },
        { DescriptorType_Sampler, ResourceViewDimension_Unknown, 0, 0, 1 },
        { DescriptorType_UnorderedAccess, ResourceViewDimension_Buffer, 2, 1, 1 }
    };
    DescriptorLayoutHandle handle = device->createDescriptorLayout(entries, 3);
    ASSERT_TRUE(handle.isValid());
    entries[0].numDescriptors = 0;

    PipelineDescription description(PipelineType_Compute, "DescriptorLayoutTest");
    description.layoutHandle = handle;
    description.info.compute.cs = makeShaderDescription(descriptorLayoutShader, sizeof(descriptorLayoutShader));
    Pipeline pipeline = device->createPipeline(description);
    ASSERT_TRUE(pipeline.isValid());
    Pipeline secondPipeline = device->createPipeline(description);
    ASSERT_TRUE(secondPipeline.isValid());
    ASSERT_EQ(device->freeDescriptorLayout(handle), RecluseResult_Ok);
    EXPECT_FALSE(device->createPipeline(description).isValid());
    EXPECT_EQ(device->freePipeline(pipeline), RecluseResult_Ok);
    EXPECT_EQ(device->freePipeline(pipeline), RecluseResult_NotFound);
    EXPECT_EQ(device->freePipeline(secondPipeline), RecluseResult_Ok);

}

TEST_F(VulkanPipelineTest, RejectInvalidDescriptorLayouts)
{
    if (!initializeDevice())
        GTEST_SKIP() << "Vulkan device is unavailable for pipeline tests.";

    EXPECT_FALSE(device->createDescriptorLayout(nullptr, 1).isValid());
    DescriptorTableLayout entry = {
        DescriptorType_ConstantBuffer, ResourceViewDimension_2D, 0, 0, 1
    };
    EXPECT_FALSE(device->createDescriptorLayout(&entry, 1).isValid());
    entry.dimension = ResourceViewDimension_Buffer;
    entry.numDescriptors = 0;
    EXPECT_FALSE(device->createDescriptorLayout(&entry, 1).isValid());
    entry.numDescriptors = 1;
    entry.space = ~0u;
    EXPECT_FALSE(device->createDescriptorLayout(&entry, 1).isValid());
    entry.space = 0;
    entry.offset = ~0u;
    EXPECT_FALSE(device->createDescriptorLayout(&entry, 1).isValid());
    entry.offset = 0;
    entry.numDescriptors = ~0u;
    EXPECT_FALSE(device->createDescriptorLayout(&entry, 1).isValid());

    PipelineDescription description(PipelineType_Compute);
    description.layout.handle = &entry;
    description.layout.sizeBytes = sizeof(entry) - 1;
    EXPECT_FALSE(device->createPipeline(description).isValid());
}

TEST_F(VulkanPipelineTest, CreateMapAndFreeHostVisibleBuffer)
{
    if (!initializeDevice())
        GTEST_SKIP() << "Vulkan device is unavailable.";

    Resource::Description description = {};
    description.type = ResourceType_Buffer;
    description.width = 64;
    description.memoryUsage = ResourceMemoryUsage_Dynamic;
    description.usage = static_cast<ResourceUsage>(ResourceUsage_ConstantBuffer | ResourceUsage_ShaderResource);
    uint32_t initial[] = { 17, 29, 42, 99 };
    Resource* resource = device->createResource(description, initial, sizeof(initial));
    ASSERT_NE(resource, nullptr);
    void* mapped = resource->map({4, 8});
    ASSERT_NE(mapped, nullptr);
    auto* words = static_cast<uint32_t*>(mapped);
    EXPECT_EQ(words[0], 29u);
    EXPECT_EQ(words[1], 42u);
    words[1] = 123;
    EXPECT_EQ(resource->unmap(mapped, {4, 8}), RecluseResult_Ok);
    mapped = resource->map({0, 16});
    ASSERT_NE(mapped, nullptr);
    EXPECT_EQ(static_cast<uint32_t*>(mapped)[2], 123u);
    EXPECT_EQ(resource->unmap(mapped, {0, 16}), RecluseResult_Ok);
    EXPECT_NE(resource->asCbv(0, 16), 0u);
    EXPECT_EQ(device->freeResource(resource), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(resource), RecluseResult_NotFound);
}

TEST_F(VulkanPipelineTest, CreateAndFreeSampler)
{
    if (!initializeDevice())
        GTEST_SKIP() << "Vulkan device is unavailable.";
    SamplerDescription description = {};
    description.addressModeU = SamplerAddressMode_Repeat;
    description.addressModeV = SamplerAddressMode_ClampToEdge;
    description.addressModeW = SamplerAddressMode_ClampToBorder;
    description.magFilter = Filter_Linear;
    description.minFilter = Filter_Nearest;
    description.mipMapMode = SamplerMipMapMode_Linear;
    description.maxLod = 4;
    SamplerId sampler = device->createSampler(description);
    ASSERT_NE(sampler, 0u);
    EXPECT_EQ(device->freeSampler(sampler), RecluseResult_Ok);
    EXPECT_EQ(device->freeSampler(sampler), RecluseResult_NotFound);
    description.maxAnisotropy = 8;
    EXPECT_EQ(device->createSampler(description), 0u);
}

TEST_F(VulkanPipelineTest, ResourceIdsRemainUniqueAcrossDeviceRecreation)
{
    uint previousId = ResourceId::kBadId;
    for (uint iteration = 0; iteration < 2; ++iteration)
    {
        if (!initializeDevice())
            GTEST_SKIP() << "Vulkan device is unavailable.";
        Resource::Description description = {};
        description.type = ResourceType_Buffer;
        description.width = 16;
        description.memoryUsage = ResourceMemoryUsage_Dynamic;
        description.usage = ResourceUsage_ConstantBuffer;
        Resource* resource = device->createResource(description);
        ASSERT_NE(resource, nullptr);
        EXPECT_NE(resource->getId().value, previousId);
        previousId = resource->getId().value;
        ASSERT_EQ(device->freeResource(resource), RecluseResult_Ok);
        ASSERT_EQ(adapter->freeDevice(device), RecluseResult_Ok);
        device = nullptr;
        ASSERT_EQ(context->freeAdapter(adapter), RecluseResult_Ok);
        adapter = nullptr;
        ASSERT_EQ(Context::free(context), RecluseResult_Ok);
        context = nullptr;
    }
}

TEST_F(VulkanPipelineTest, RejectsCrossDeviceDescriptorObjects)
{
    if (!initializeDevice(false, false, true))
        GTEST_SKIP() << "Vulkan device or validation layer is unavailable.";
    CommandQueueType queue = CommandQueueType_Compute;
    Device::Description secondDescription = {};
    secondDescription.queueTypes = &queue;
    secondDescription.queueTypeCount = 1;
    Device* second = adapter->createDevice(secondDescription);
    ASSERT_NE(second, nullptr);
    DescriptorTableLayout entries[] = {
        { DescriptorType_ConstantBuffer, ResourceViewDimension_Buffer, 0, 0, 1 },
        { DescriptorType_Sampler, ResourceViewDimension_Unknown, 0, 0, 1 }
    };
    DescriptorLayoutHandle firstLayout = device->createDescriptorLayout(entries, 2);
    DescriptorLayoutHandle secondLayout = second->createDescriptorLayout(entries, 2);
    ASSERT_TRUE(firstLayout.isValid());
    ASSERT_TRUE(secondLayout.isValid());
    PipelineDescription description(PipelineType_Compute);
    description.layoutHandle = firstLayout;
    description.info.compute.cs = makeShaderDescription(VulkanTestShaders::compute, sizeof(VulkanTestShaders::compute));
    EXPECT_FALSE(second->createPipeline(description).isValid());
    EXPECT_EQ(second->freeDescriptorLayout(firstLayout), RecluseResult_NotFound);

    Resource::Description buffer = {};
    buffer.type = ResourceType_Buffer;
    buffer.width = 16;
    buffer.memoryUsage = ResourceMemoryUsage_Dynamic;
    buffer.usage = ResourceUsage_ConstantBuffer;
    Resource* resource = device->createResource(buffer);
    ASSERT_NE(resource, nullptr);
    ResourceView view = resource->asCbv(0, 16);
    ASSERT_NE(view, 0u);
    SamplerId sampler = device->createSampler({});
    ASSERT_NE(sampler, 0u);
    EXPECT_FALSE(second->createPersistentResourceTable(secondLayout, &view, 1).isValid());
    EXPECT_FALSE(second->createPersistentSamplerTable(secondLayout, &sampler, 1).isValid());
    EXPECT_EQ(second->freeSampler(sampler), RecluseResult_NotFound);
    FrameProcess::Description frameDescription = {};
    frameDescription.maxFramesInFlight = 1;
    frameDescription.numCommandListJobThreads = 1;
    FrameProcess* secondFrame = second->createFrameProcess(frameDescription);
    ASSERT_NE(secondFrame, nullptr);
    secondFrame->beginFrame({});
    FrameHandle foreignFrame = secondFrame->endFrame();
    ASSERT_NE(foreignFrame, 0u);
    EXPECT_EQ(device->processFrame(foreignFrame), RecluseResult_InvalidArgs);
    EXPECT_EQ(second->processFrame(foreignFrame), RecluseResult_Ok);
    EXPECT_EQ(second->freeFrameProcess(secondFrame), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(resource), RecluseResult_Ok);
    EXPECT_EQ(device->freeSampler(sampler), RecluseResult_Ok);
    EXPECT_EQ(device->freeDescriptorLayout(firstLayout), RecluseResult_Ok);
    EXPECT_EQ(second->freeDescriptorLayout(secondLayout), RecluseResult_Ok);
    EXPECT_EQ(adapter->freeDevice(second), RecluseResult_Ok);
}

TEST_F(VulkanPipelineTest, DeviceReleaseRetiresOwnedFrameAndDescriptorResources)
{
    if (!initializeDevice(false, false, true))
        GTEST_SKIP() << "Vulkan device or validation layer is unavailable.";
    CommandQueueType queue = CommandQueueType_Compute;
    Device::Description otherDescription = {};
    otherDescription.queueTypes = &queue;
    otherDescription.queueTypeCount = 1;
    Device* other = adapter->createDevice(otherDescription);
    ASSERT_NE(other, nullptr);
    DescriptorTableLayout entry = { DescriptorType_ConstantBuffer, ResourceViewDimension_Buffer, 0, 0, 1 };
    DescriptorLayoutHandle layout = other->createDescriptorLayout(&entry, 1);
    ASSERT_TRUE(layout.isValid());
    Resource::Description buffer = {};
    buffer.type = ResourceType_Buffer;
    buffer.width = 16;
    buffer.memoryUsage = ResourceMemoryUsage_Dynamic;
    buffer.usage = ResourceUsage_ConstantBuffer;
    Resource* resource = other->createResource(buffer);
    ASSERT_NE(resource, nullptr);
    ResourceView view = resource->asCbv(0, 16);
    ASSERT_NE(view, 0u);
    PersistentResourceTable table = other->createPersistentResourceTable(layout, &view, 1);
    ASSERT_TRUE(table.isValid());
    PipelineDescription pipelineDescription(PipelineType_Compute);
    pipelineDescription.layoutHandle = layout;
    pipelineDescription.info.compute.cs = makeShaderDescription(VulkanTestShaders::compute, sizeof(VulkanTestShaders::compute));
    Pipeline pipeline = other->createPipeline(pipelineDescription);
    ASSERT_TRUE(pipeline.isValid());
    FrameProcess::Description frameDescription = {};
    frameDescription.maxFramesInFlight = 1;
    frameDescription.numCommandListJobThreads = 1;
    FrameProcess* process = other->createFrameProcess(frameDescription);
    ASSERT_NE(process, nullptr);
    memory_arena arena(R_MB(16));
    CommandList list(arena);
    list.begin();
    list.bindPipeline(&pipeline);
    list.bindResourceTable(table);
    list.dispatch(1, 1, 1);
    list.end();
    CommandList* lists[] = { &list };
    process->beginFrame({});
    ASSERT_EQ(process->submitCommandLists(CommandQueueType_Compute, lists, 1), RecluseResult_Ok);
    ASSERT_EQ(other->processFrame(process->endFrame()), RecluseResult_Ok);
    EXPECT_EQ(adapter->freeDevice(other), RecluseResult_Ok);
}

TEST_F(VulkanPipelineTest, CreateAndViewTexture)
{
    if (!initializeDevice())
        GTEST_SKIP() << "Vulkan device is unavailable.";
    Resource::Description description = {};
    description.type = ResourceType_Texture2D;
    description.width = 16;
    description.height = 8;
    description.depthOrArraySize = 1;
    description.format = ResourceFormat_R8G8B8A8_Unorm;
    description.usage = static_cast<ResourceUsage>(ResourceUsage_ShaderResource | ResourceUsage_UnorderedAccess);
    Resource* texture = device->createResource(description);
    ASSERT_NE(texture, nullptr);
    ResourceViewDescription view = {};
    view.type = ResourceViewType_ShaderResource;
    view.dimension = ResourceViewDimension_2D;
    view.format = description.format;
    view.texture.mipLevelCount = 1;
    view.texture.arrayLayerCount = 1;
    EXPECT_NE(texture->asView(view), 0u);
    view.texture.mipLevelCount = 2;
    EXPECT_EQ(texture->asView(view), 0u);
    uint32_t initialPixel = 0;
    EXPECT_EQ(device->createResource(description, &initialPixel, sizeof(initialPixel)), nullptr);
    description.memoryUsage = ResourceMemoryUsage_Readback;
    EXPECT_EQ(device->createResource(description), nullptr);
    EXPECT_EQ(device->freeResource(texture), RecluseResult_Ok);
}

TEST_F(VulkanPipelineTest, DispatchReadsDescriptorTable)
{
    if (!initializeDevice(false, false, true))
        GTEST_SKIP() << "Vulkan device or validation layer is unavailable.";
    DescriptorTableLayout entries[] = {
        { DescriptorType_ConstantBuffer, ResourceViewDimension_Buffer, 2, 1, 2 },
        { DescriptorType_UnorderedAccess, ResourceViewDimension_Buffer, 2, 1, 1 }
    };
    DescriptorLayoutHandle layout = device->createDescriptorLayout(entries, 2);
    ASSERT_TRUE(layout.isValid());
    PipelineDescription description(PipelineType_Compute);
    description.layoutHandle = layout;
    description.info.compute.cs = makeShaderDescription(descriptorLayoutShader, sizeof(descriptorLayoutShader));
    Pipeline pipeline = device->createPipeline(description);
    ASSERT_TRUE(pipeline.isValid());

    DescriptorTableLayout extendedEntries[] = {
        entries[0], entries[1],
        { DescriptorType_Sampler, ResourceViewDimension_Unknown, 3, 0, 1 }
    };
    DescriptorLayoutHandle extendedLayout = device->createDescriptorLayout(extendedEntries, 3);
    ASSERT_TRUE(extendedLayout.isValid());
    description.layoutHandle = extendedLayout;
    Pipeline extendedPipeline = device->createPipeline(description);
    ASSERT_TRUE(extendedPipeline.isValid());

    Resource::Description bufferDescription = {};
    bufferDescription.type = ResourceType_Buffer;
    bufferDescription.width = 16;
    bufferDescription.memoryUsage = ResourceMemoryUsage_Dynamic;
    bufferDescription.usage = ResourceUsage_ConstantBuffer;
    uint32_t initial[4] = { 12345, 0, 0, 0 };
    Resource* input = device->createResource(bufferDescription, initial, sizeof(initial));
    ASSERT_NE(input, nullptr);
    initial[0] = 6789;
    Resource* secondInput = device->createResource(bufferDescription, initial, sizeof(initial));
    ASSERT_NE(secondInput, nullptr);
    bufferDescription.usage = ResourceUsage_UnorderedAccess;
    Resource* output = device->createResource(bufferDescription);
    ASSERT_NE(output, nullptr);
    Resource* secondOutput = device->createResource(bufferDescription);
    ASSERT_NE(secondOutput, nullptr);

    ResourceViewDescription outputView = {};
    outputView.type = ResourceViewType_UnorderedAccess;
    outputView.dimension = ResourceViewDimension_Buffer;
    outputView.format = ResourceFormat_R32_Uint;
    outputView.buffer.numElements = 4;
    ResourceView views[] = { input->asCbv(0, 16), input->asCbv(0, 16), output->asView(outputView) };
    ASSERT_NE(views[0], 0u);
    ASSERT_NE(views[2], 0u);
    SamplerDescription samplerDescription = {};
    SamplerId sampler = device->createSampler(samplerDescription);
    ASSERT_NE(sampler, 0u);

    FrameProcess::Description frameDescription = {};
    frameDescription.maxFramesInFlight = 2;
    frameDescription.numCommandListJobThreads = 2;
    frameProcess = device->createFrameProcess(frameDescription);
    ASSERT_NE(frameProcess, nullptr);
    memory_arena arena(R_MB(16));
    CommandList list(arena);
    list.begin({ CommandType_Primary, Instance_Static });
    list.bindPipeline(&pipeline);
    list.bindResourceTable(views, sizeof(views));
    list.dispatch(1, 1, 1);
    views[0] = secondInput->asCbv(0, 16);
    views[1] = views[0];
    views[2] = secondOutput->asView(outputView);
    list.bindResourceTable(views, sizeof(views));
    list.bindPipeline(&extendedPipeline);
    list.bindSamplerTable(&sampler, sizeof(sampler));
    list.dispatch(1, 1, 1);
    list.end();
    CommandList* lists[] = { &list };
    for (uint frame = 0; frame < 3; ++frame)
    {
        frameProcess->beginFrame({});
        ASSERT_EQ(frameProcess->submitCommandLists(CommandQueueType_Compute, lists, 1), RecluseResult_Ok);
        ASSERT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
    }
    ASSERT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);
    void* mapped = output->map({0, 16});
    ASSERT_NE(mapped, nullptr);
    EXPECT_EQ(static_cast<uint32_t*>(mapped)[0], 12345u);
    EXPECT_EQ(output->unmap(mapped, {0, 16}), RecluseResult_Ok);
    mapped = secondOutput->map({0, 16});
    ASSERT_NE(mapped, nullptr);
    EXPECT_EQ(static_cast<uint32_t*>(mapped)[0], 6789u);
    EXPECT_EQ(secondOutput->unmap(mapped, {0, 16}), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(input), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(secondInput), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(output), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(secondOutput), RecluseResult_Ok);
    EXPECT_EQ(device->freeSampler(sampler), RecluseResult_Ok);
    EXPECT_EQ(device->freePipeline(pipeline), RecluseResult_Ok);
    EXPECT_EQ(device->freePipeline(extendedPipeline), RecluseResult_Ok);
    EXPECT_EQ(device->freeDescriptorLayout(layout), RecluseResult_Ok);
    EXPECT_EQ(device->freeDescriptorLayout(extendedLayout), RecluseResult_Ok);
}

TEST_F(VulkanPipelineTest, GrowsTransientDescriptorPools)
{
    if (!initializeDevice(false, false, true))
        GTEST_SKIP() << "Vulkan device or validation layer is unavailable.";
    DescriptorTableLayout entries[] = {
        { DescriptorType_ConstantBuffer, ResourceViewDimension_Buffer, 2, 1, 2 },
        { DescriptorType_UnorderedAccess, ResourceViewDimension_Buffer, 2, 1, 1 }
    };
    DescriptorLayoutHandle layout = device->createDescriptorLayout(entries, 2);
    ASSERT_TRUE(layout.isValid());
    PipelineDescription description(PipelineType_Compute);
    description.layoutHandle = layout;
    description.info.compute.cs = makeShaderDescription(descriptorLayoutShader, sizeof(descriptorLayoutShader));
    Pipeline pipeline = device->createPipeline(description);
    ASSERT_TRUE(pipeline.isValid());

    Resource::Description buffer = {};
    buffer.type = ResourceType_Buffer;
    buffer.width = 16;
    buffer.memoryUsage = ResourceMemoryUsage_Dynamic;
    buffer.usage = ResourceUsage_ConstantBuffer;
    uint32_t data[4] = { 1357, 0, 0, 0 };
    Resource* input = device->createResource(buffer, data, sizeof(data));
    ASSERT_NE(input, nullptr);
    ResourceView inputView = input->asCbv(0, 16);
    ASSERT_NE(inputView, 0u);

    const uint count = 340;
    buffer.memoryUsage = ResourceMemoryUsage_Readback;
    buffer.usage = ResourceUsage_UnorderedAccess;
    std::vector<Resource*> outputs(count);
    for (Resource*& output : outputs)
    {
        output = device->createResource(buffer);
        ASSERT_NE(output, nullptr);
    }
    ResourceViewDescription outputView = {};
    outputView.type = ResourceViewType_UnorderedAccess;
    outputView.dimension = ResourceViewDimension_Buffer;
    outputView.format = ResourceFormat_R32_Uint;
    outputView.buffer.numElements = 4;

    FrameProcess::Description frameDescription = {};
    frameDescription.maxFramesInFlight = 2;
    frameDescription.numCommandListJobThreads = 1;
    frameProcess = device->createFrameProcess(frameDescription);
    ASSERT_NE(frameProcess, nullptr);
    memory_arena arena(R_MB(16));
    CommandList list(arena);
    list.begin();
    list.bindPipeline(&pipeline);
    for (uint i = 0; i < count; ++i)
    {
        ResourceView views[] = { inputView, inputView, outputs[i]->asView(outputView) };
        ASSERT_NE(views[2], 0u);
        list.bindResourceTable(views, sizeof(views));
        list.dispatch(1, 1, 1);
    }
    list.end();
    frameProcess->beginFrame({});
    CommandList* lists[] = { &list };
    ASSERT_EQ(frameProcess->submitCommandLists(CommandQueueType_Compute, lists, 1), RecluseResult_Ok);
    ASSERT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
    ASSERT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);
    for (Resource* output : outputs)
    {
        void* mapped = output->map({0, 16});
        ASSERT_NE(mapped, nullptr);
        EXPECT_EQ(*static_cast<const uint32_t*>(mapped), 1357u);
        EXPECT_EQ(output->unmap(mapped, {0, 16}), RecluseResult_Ok);
        EXPECT_EQ(device->freeResource(output), RecluseResult_Ok);
    }
    EXPECT_EQ(device->freeResource(input), RecluseResult_Ok);
    EXPECT_EQ(device->freePipeline(pipeline), RecluseResult_Ok);
    EXPECT_EQ(device->freeDescriptorLayout(layout), RecluseResult_Ok);
}

TEST_F(VulkanPipelineTest, RejectInvalidDescriptorViewDuringEncoding)
{
    if (!initializeDevice())
        GTEST_SKIP() << "Vulkan device is unavailable.";
    DescriptorTableLayout entries[] = {
        { DescriptorType_ConstantBuffer, ResourceViewDimension_Buffer, 2, 1, 2 },
        { DescriptorType_UnorderedAccess, ResourceViewDimension_Buffer, 2, 1, 1 }
    };
    DescriptorLayoutHandle layout = device->createDescriptorLayout(entries, 2);
    ASSERT_TRUE(layout.isValid());
    PipelineDescription description(PipelineType_Compute);
    description.layoutHandle = layout;
    description.info.compute.cs = makeShaderDescription(descriptorLayoutShader, sizeof(descriptorLayoutShader));
    Pipeline pipeline = device->createPipeline(description);
    ASSERT_TRUE(pipeline.isValid());

    FrameProcess::Description frameDescription = {};
    frameDescription.maxFramesInFlight = 2;
    frameDescription.numCommandListJobThreads = 2;
    frameProcess = device->createFrameProcess(frameDescription);
    ASSERT_NE(frameProcess, nullptr);
    memory_arena arena(R_MB(16));
    CommandList list(arena);
    ResourceView views[] = { 1, 2, 3 };
    list.begin();
    list.bindPipeline(&pipeline);
    list.bindResourceTable(views, sizeof(views));
    list.dispatch(1, 1, 1);
    list.end();
    frameProcess->beginFrame({});
    CommandList* lists[] = { &list };
    EXPECT_EQ(frameProcess->submitCommandLists(CommandQueueType_Compute, lists, 1), RecluseResult_Failed);
    EXPECT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
    EXPECT_EQ(device->freePipeline(pipeline), RecluseResult_Ok);
    EXPECT_EQ(device->freeDescriptorLayout(layout), RecluseResult_Ok);
}

TEST_F(VulkanPipelineTest, RejectsInvalidTableSnapshotsInsteadOfReusingPreviousBindings)
{
    if (!initializeDevice())
        GTEST_SKIP() << "Vulkan device is unavailable.";
    PipelineDescription description(PipelineType_Compute);
    description.info.compute.cs = makeShaderDescription(VulkanTestShaders::compute, sizeof(VulkanTestShaders::compute));
    Pipeline pipeline = device->createPipeline(description);
    ASSERT_TRUE(pipeline.isValid());
    FrameProcess::Description frameDescription = {};
    frameDescription.maxFramesInFlight = 2;
    frameDescription.numCommandListJobThreads = 1;
    frameProcess = device->createFrameProcess(frameDescription);
    ASSERT_NE(frameProcess, nullptr);
    memory_arena arena(R_MB(16));
    CommandList list(arena, R_MB(8), 16);
    for (uint mode = 0; mode < 3; ++mode)
    {
        if (mode)
            list.reset();
        list.begin();
        list.bindPipeline(&pipeline);
        ResourceView resource = 1;
        SamplerId sampler = 1;
        if (mode == 0)
        {
            list.bindResourceTable(&resource, sizeof(resource));
            list.bindResourceTable(nullptr, 0);
        }
        else if (mode == 1)
        {
            list.bindSamplerTable(&sampler, sizeof(sampler));
            list.bindSamplerTable(nullptr, 0);
        }
        else
        {
            ResourceView resources[3] = { 1, 1, 1 };
            list.bindResourceTable(resources, sizeof(resources));
        }
        list.end();
        frameProcess->beginFrame({});
        CommandList* lists[] = { &list };
        EXPECT_EQ(frameProcess->submitCommandLists(CommandQueueType_Compute, lists, 1), RecluseResult_Failed);
        EXPECT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
    }
    EXPECT_EQ(device->freePipeline(pipeline), RecluseResult_Ok);
}

TEST_F(VulkanPipelineTest, RetiresMultipleQueueSubmissions)
{
    if (!initializeDevice(false, false, true))
        GTEST_SKIP() << "Vulkan device or validation layer is unavailable.";
    DescriptorTableLayout entries[] = {
        { DescriptorType_ConstantBuffer, ResourceViewDimension_Buffer, 2, 1, 2 },
        { DescriptorType_UnorderedAccess, ResourceViewDimension_Buffer, 2, 1, 1 }
    };
    DescriptorLayoutHandle layout = device->createDescriptorLayout(entries, 2);
    ASSERT_TRUE(layout.isValid());
    PipelineDescription description(PipelineType_Compute);
    description.layoutHandle = layout;
    description.info.compute.cs = makeShaderDescription(descriptorLayoutShader, sizeof(descriptorLayoutShader));
    Pipeline pipeline = device->createPipeline(description);
    ASSERT_TRUE(pipeline.isValid());

    Resource::Description buffer = {};
    buffer.type = ResourceType_Buffer;
    buffer.width = 16;
    buffer.memoryUsage = ResourceMemoryUsage_Dynamic;
    buffer.usage = ResourceUsage_ConstantBuffer;
    uint32_t data[4] = { 2468, 0, 0, 0 };
    Resource* input = device->createResource(buffer, data, sizeof(data));
    ASSERT_NE(input, nullptr);
    ResourceView inputView = input->asCbv(0, 16);
    ASSERT_NE(inputView, 0u);
    buffer.memoryUsage = ResourceMemoryUsage_Readback;
    buffer.usage = ResourceUsage_UnorderedAccess;
    Resource* outputs[8] = {};
    for (auto& output : outputs)
    {
        output = device->createResource(buffer);
        ASSERT_NE(output, nullptr);
    }

    FrameProcess::Description frameDescription = {};
    frameDescription.maxFramesInFlight = 2;
    frameDescription.numCommandListJobThreads = 2;
    frameProcess = device->createFrameProcess(frameDescription);
    ASSERT_NE(frameProcess, nullptr);
    ResourceViewDescription viewDescription = {};
    viewDescription.type = ResourceViewType_UnorderedAccess;
    viewDescription.dimension = ResourceViewDimension_Buffer;
    viewDescription.format = ResourceFormat_R32_Uint;
    viewDescription.buffer.numElements = 4;
    PersistentResourceTable persistentTables[8] = {};
    for (uint i = 0; i < 8; ++i)
    {
        ResourceView views[] = { inputView, inputView, outputs[i]->asView(viewDescription) };
        ASSERT_NE(views[2], 0u);
        persistentTables[i] = device->createPersistentResourceTable(layout, views, 3);
        ASSERT_TRUE(persistentTables[i].isValid());
    }
    memory_arena arena(R_MB(32));
    for (uint frame = 0; frame < 4; ++frame)
    {
        arena.clear();
        CommandList computeList(arena);
        CommandList graphicsList(arena);
        CommandList* lists[] = { &computeList, &graphicsList };
        frameProcess->beginFrame({});
        for (uint queue = 0; queue < 2; ++queue)
        {
            ResourceView views[] = { inputView, inputView, outputs[frame * 2 + queue]->asView(viewDescription) };
            ASSERT_NE(views[2], 0u);
            lists[queue]->begin();
            lists[queue]->bindPipeline(&pipeline);
            if (frame % 2 == 0)
                lists[queue]->bindResourceTable(persistentTables[frame * 2 + queue]);
            else
                lists[queue]->bindResourceTable(views, sizeof(views));
            lists[queue]->dispatch(1, 1, 1);
            lists[queue]->end();
            if (frame != 2)
                ASSERT_EQ(frameProcess->submitCommandLists(queue == 0 ? CommandQueueType_Compute : CommandQueueType_Graphics,
                    &lists[queue], 1), RecluseResult_Ok);
        }
        if (frame == 2)
            ASSERT_EQ(frameProcess->submitCommandLists(CommandQueueType_Compute, lists, 2), RecluseResult_Ok);
        FrameHandle handle = frameProcess->endFrame();
        ASSERT_EQ(device->processFrame(handle), RecluseResult_Ok);
        EXPECT_EQ(device->processFrame(handle), RecluseResult_Failed);
    }
    frameProcess->beginFrame({});
    ASSERT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
    ASSERT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);
    for (PersistentResourceTable table : persistentTables)
        EXPECT_EQ(device->freePersistentResourceTable(table), RecluseResult_Ok);
    for (Resource* output : outputs)
    {
        void* mapped = output->map({0, 16});
        ASSERT_NE(mapped, nullptr);
        EXPECT_EQ(static_cast<uint32_t*>(mapped)[0], 2468u);
        EXPECT_EQ(output->unmap(mapped, {0, 16}), RecluseResult_Ok);
        EXPECT_EQ(device->freeResource(output), RecluseResult_Ok);
    }
    EXPECT_EQ(device->freeResource(input), RecluseResult_Ok);
    EXPECT_EQ(device->freePipeline(pipeline), RecluseResult_Ok);
    EXPECT_EQ(device->freeDescriptorLayout(layout), RecluseResult_Ok);
}

TEST_F(VulkanPipelineTest, RejectsInvalidFrameProcessConfiguration)
{
    if (!initializeDevice())
        GTEST_SKIP() << "Vulkan device is unavailable.";
    FrameProcess::Description description = {};
    EXPECT_EQ(device->createFrameProcess(description), nullptr);
    description.maxFramesInFlight = 2;
    EXPECT_EQ(device->createFrameProcess(description), nullptr);
    description.maxFramesInFlight = 0;
    description.numCommandListJobThreads = 1;
    EXPECT_EQ(device->createFrameProcess(description), nullptr);
}

TEST_F(VulkanPipelineTest, RejectsUnprocessedFrameReuseAndInvalidHandles)
{
    if (!initializeDevice())
        GTEST_SKIP() << "Vulkan device is unavailable.";
    FrameProcess::Description description = {};
    description.maxFramesInFlight = 1;
    description.numCommandListJobThreads = 1;
    frameProcess = device->createFrameProcess(description);
    ASSERT_NE(frameProcess, nullptr);
    EXPECT_EQ(device->processFrame(static_cast<FrameHandle>(1)), RecluseResult_InvalidArgs);
    frameProcess->beginFrame({});
    FrameHandle first = frameProcess->endFrame();
    ASSERT_NE(first, 0u);
    EXPECT_EQ(device->freeFrameProcess(frameProcess), RecluseResult_Failed);
    frameProcess->beginFrame({});
    EXPECT_EQ(frameProcess->endFrame(), 0u);
    EXPECT_EQ(device->processFrame(first), RecluseResult_Ok);
    EXPECT_EQ(device->processFrame(first), RecluseResult_Failed);
    frameProcess->beginFrame({});
    FrameHandle second = frameProcess->endFrame();
    ASSERT_NE(second, 0u);
    EXPECT_EQ(device->processFrame(second), RecluseResult_Ok);
}

TEST_F(VulkanPipelineTest, RejectsInvalidQueueAndUnsubmittableLists)
{
    if (!initializeDevice())
        GTEST_SKIP() << "Vulkan device is unavailable.";
    FrameProcess::Description description = {};
    description.maxFramesInFlight = 1;
    description.numCommandListJobThreads = 1;
    frameProcess = device->createFrameProcess(description);
    ASSERT_NE(frameProcess, nullptr);
    memory_arena arena(R_MB(32));
    CommandList primary(arena);
    CommandList bundle(arena);
    primary.begin();
    bundle.begin({ CommandType_Bundle, Instance_Static });
    bundle.end();
    CommandList* lists[] = { &primary };
    frameProcess->beginFrame({});
    EXPECT_EQ(frameProcess->submitCommandLists(CommandQueueType_Compute, lists, 1), RecluseResult_InvalidArgs);
    primary.end();
    EXPECT_EQ(frameProcess->submitCommandLists(static_cast<CommandQueueType>(99), lists, 1), RecluseResult_InvalidArgs);
    lists[0] = &bundle;
    EXPECT_EQ(frameProcess->submitCommandLists(CommandQueueType_Compute, lists, 1), RecluseResult_InvalidArgs);
    lists[0] = &primary;
    EXPECT_EQ(frameProcess->submitCommandLists(CommandQueueType_Compute, lists, 1), RecluseResult_Ok);
    EXPECT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
}

TEST_F(VulkanPipelineTest, RejectsInvalidRenderTargetView)
{
    if (!initializeDevice())
        GTEST_SKIP() << "Vulkan device is unavailable.";
    FrameProcess::Description description = {};
    description.maxFramesInFlight = 2;
    description.numCommandListJobThreads = 1;
    frameProcess = device->createFrameProcess(description);
    ASSERT_NE(frameProcess, nullptr);
    memory_arena arena(R_MB(16));
    CommandList list(arena);
    ResourceView invalidView = 1;
    list.begin();
    list.bindRenderTargets(&invalidView, 1);
    list.end();
    frameProcess->beginFrame({});
    CommandList* lists[] = { &list };
    EXPECT_EQ(frameProcess->submitCommandLists(CommandQueueType_Graphics, lists, 1), RecluseResult_Failed);
    EXPECT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
}

TEST_F(VulkanPipelineTest, CreatesViewsForEverySwapchainImage)
{
    if (!initializeDevice(false, false, true))
        GTEST_SKIP() << "Vulkan device or validation layer is unavailable.";
    auto windowDeleter = [](Window* window) { if (window) Window::destroy(window); };
    std::unique_ptr<Window, decltype(windowDeleter)> window(
        Window::create("SwapchainViewTest", 0, 0, 64, 64), windowDeleter);
    if (!window)
        GTEST_SKIP() << "Window system is unavailable.";
    Swapchain::Description description = {};
    description.renderWidth = window->getWidth();
    description.renderHeight = window->getHeight();
    description.format = ResourceFormat_R8G8B8A8_Unorm;
    description.numFrames = 2;
    description.presentMode = Swapchain::PresentMode_VSync;
    description.windowHandle = window->getNativeHandle();
    auto swapchainDeleter = [this](Swapchain* swapchain) { if (swapchain) device->freeSwapchain(swapchain); };
    std::unique_ptr<Swapchain, decltype(swapchainDeleter)> swapchain(device->createSwapchain(description), swapchainDeleter);
    ASSERT_NE(swapchain, nullptr);
    ASSERT_TRUE(swapchain->isValid());
    CommandQueueType queue = CommandQueueType_Graphics;
    Device::Description otherDescription = {};
    otherDescription.queueTypes = &queue;
    otherDescription.queueTypeCount = 1;
    Device* other = adapter->createDevice(otherDescription);
    ASSERT_NE(other, nullptr);
    FrameProcess::Description otherFrameDescription = {};
    otherFrameDescription.maxFramesInFlight = 1;
    otherFrameDescription.numCommandListJobThreads = 1;
    FrameProcess* otherFrame = other->createFrameProcess(otherFrameDescription);
    ASSERT_NE(otherFrame, nullptr);
    FrameProcess::FrameDescription foreign = {};
    foreign.swapchain = swapchain.get();
    otherFrame->beginFrame(foreign);
    EXPECT_EQ(otherFrame->endFrame(), 0u);
    EXPECT_EQ(other->freeSwapchain(swapchain.get()), RecluseResult_NotFound);
    otherFrame->beginFrame({});
    EXPECT_EQ(other->processFrame(otherFrame->endFrame()), RecluseResult_Ok);
    EXPECT_EQ(other->freeFrameProcess(otherFrame), RecluseResult_Ok);
    EXPECT_EQ(adapter->freeDevice(other), RecluseResult_Ok);
    const Swapchain::Description actual = swapchain->getDescription();
    ASSERT_GT(actual.numFrames, 0u);
    for (uint i = 0; i < actual.numFrames; ++i)
    {
        Resource* image = swapchain->backBuffer(i);
        ASSERT_NE(image, nullptr);
        ResourceViewDescription view = {};
        view.type = ResourceViewType_RenderTarget;
        view.dimension = ResourceViewDimension_2D;
        view.format = actual.format;
        view.texture.mipLevelCount = 1;
        view.texture.arrayLayerCount = 1;
        EXPECT_NE(image->asView(view), 0u);
    }

    FrameProcess::Description frameDescription = {};
    frameDescription.maxFramesInFlight = 2;
    frameDescription.numCommandListJobThreads = 1;
    frameProcess = device->createFrameProcess(frameDescription);
    ASSERT_NE(frameProcess, nullptr);
    FrameProcess::FrameDescription frame = {};
    frame.swapchain = swapchain.get();
    frameProcess->beginFrame(frame);
    Resource* image = swapchain->currentBackbuffer();
    ASSERT_NE(image, nullptr);
    ResourceViewDescription view = {};
    view.type = ResourceViewType_RenderTarget;
    view.dimension = ResourceViewDimension_2D;
    view.format = actual.format;
    view.texture.mipLevelCount = 1;
    view.texture.arrayLayerCount = 1;
    ResourceView target = image->asView(view);
    ASSERT_NE(target, 0u);
    memory_arena arena(R_MB(32));
    CommandList computeList(arena);
    computeList.begin();
    computeList.end();
    CommandList* computeLists[] = { &computeList };
    ASSERT_EQ(frameProcess->submitCommandLists(CommandQueueType_Compute, computeLists, 1), RecluseResult_Ok);
    CommandList list(arena);
    list.begin();
    list.transition(image, ResourceState_RenderTarget);
    list.bindRenderTargets(&target, 1);
    float clearColor[4] = { 0, 0, 0, 1 };
    list.clearRenderTarget(0, clearColor,
        { 0, 0, static_cast<float>(actual.renderWidth), static_cast<float>(actual.renderHeight) });
    list.transition(image, ResourceState_Present);
    list.end();
    CommandList* lists[] = { &list };
    ASSERT_EQ(frameProcess->submitCommandLists(CommandQueueType_Graphics, lists, 1), RecluseResult_Ok);
    ASSERT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
    for (uint i = 0; i < 4; ++i)
    {
        frameProcess->beginFrame(frame);
        ASSERT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
    }
    ASSERT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);
    ASSERT_EQ(device->freeFrameProcess(frameProcess), RecluseResult_Ok);
    frameProcess = nullptr;
}


TEST_F(VulkanPipelineTest, DispatchWritesAndSamplesImage)
{
    if (!initializeDevice(false, false, true))
        GTEST_SKIP() << "Vulkan device or validation layer is unavailable.";
    DescriptorTableLayout writeEntries[] = {
        { DescriptorType_UnorderedAccess, ResourceViewDimension_2D, 0, 0, 1 }
    };
    DescriptorTableLayout sampleEntries[] = {
        { DescriptorType_ShaderResource, ResourceViewDimension_2D, 0, 0, 1 },
        { DescriptorType_Sampler, ResourceViewDimension_Unknown, 0, 0, 1 },
        { DescriptorType_UnorderedAccess, ResourceViewDimension_Buffer, 0, 0, 1 }
    };
    DescriptorLayoutHandle writeLayout = device->createDescriptorLayout(writeEntries, 1);
    DescriptorLayoutHandle sampleLayout = device->createDescriptorLayout(sampleEntries, 3);
    ASSERT_TRUE(writeLayout.isValid());
    ASSERT_TRUE(sampleLayout.isValid());
    PipelineDescription description(PipelineType_Compute);
    description.layoutHandle = writeLayout;
    description.info.compute.cs = makeShaderDescription(descriptorImageWriteShader, sizeof(descriptorImageWriteShader));
    Pipeline writePipeline = device->createPipeline(description);
    description.layoutHandle = sampleLayout;
    description.info.compute.cs = makeShaderDescription(descriptorImageSampleShader, sizeof(descriptorImageSampleShader));
    Pipeline samplePipeline = device->createPipeline(description);
    ASSERT_TRUE(writePipeline.isValid());
    ASSERT_TRUE(samplePipeline.isValid());

    Resource::Description textureDescription = {};
    textureDescription.type = ResourceType_Texture2D;
    textureDescription.width = textureDescription.height = textureDescription.depthOrArraySize = 1;
    textureDescription.format = ResourceFormat_R8G8B8A8_Unorm;
    textureDescription.usage = static_cast<ResourceUsage>(ResourceUsage_UnorderedAccess | ResourceUsage_ShaderResource);
    Resource* texture = device->createResource(textureDescription);
    ASSERT_NE(texture, nullptr);
    ResourceViewDescription imageView = {};
    imageView.type = ResourceViewType_UnorderedAccess;
    imageView.dimension = ResourceViewDimension_2D;
    imageView.format = textureDescription.format;
    imageView.texture.mipLevelCount = 1;
    imageView.texture.arrayLayerCount = 1;
    ResourceView writeView = texture->asView(imageView);
    imageView.type = ResourceViewType_ShaderResource;
    ResourceView sampleView = texture->asView(imageView);
    ASSERT_NE(writeView, 0u);
    ASSERT_NE(sampleView, 0u);
    Resource::Description outputDescription = {};
    outputDescription.type = ResourceType_Buffer;
    outputDescription.width = 16;
    outputDescription.memoryUsage = ResourceMemoryUsage_Readback;
    outputDescription.usage = ResourceUsage_UnorderedAccess;
    Resource* output = device->createResource(outputDescription);
    ASSERT_NE(output, nullptr);
    ResourceViewDescription bufferView = {};
    bufferView.type = ResourceViewType_UnorderedAccess;
    bufferView.dimension = ResourceViewDimension_Buffer;
    bufferView.format = ResourceFormat_R32_Uint;
    bufferView.buffer.numElements = 4;
    ResourceView readViews[] = { sampleView, output->asView(bufferView) };
    SamplerDescription samplerDescription = {};
    SamplerId sampler = device->createSampler(samplerDescription);
    ASSERT_NE(readViews[1], 0u);
    ASSERT_NE(sampler, 0u);
    EXPECT_FALSE(device->createPersistentResourceTable(sampleLayout, readViews, 1).isValid());
    EXPECT_FALSE(device->createPersistentSamplerTable(sampleLayout, &sampler, 2).isValid());
    ResourceView invalidViews[] = { writeView, readViews[1] };
    EXPECT_FALSE(device->createPersistentResourceTable(sampleLayout, invalidViews, 2).isValid());
    PersistentResourceTable persistentViews = device->createPersistentResourceTable(sampleLayout, readViews, 2);
    PersistentSamplerTable persistentSampler = device->createPersistentSamplerTable(sampleLayout, &sampler, 1);
    ASSERT_TRUE(persistentViews.isValid());
    ASSERT_TRUE(persistentSampler.isValid());
    EXPECT_EQ(device->freeResource(output), RecluseResult_Failed);
    EXPECT_EQ(device->freeSampler(sampler), RecluseResult_Failed);
    auto* nativeDevice = static_cast<Vulkan::VulkanDevice*>(device);
    const auto nativePipeline = nativeDevice->getPipelineSystem().getPipeline(samplePipeline.getId());
    ASSERT_TRUE(nativePipeline.isValid());
    Vulkan::VulkanDevice::PersistentDescriptorKey cacheKey = { persistentViews.value, persistentSampler.value };
    for (uint i = 0; i < nativePipeline.layout->numSets(); ++i)
        cacheKey.push_back(nativePipeline.layout->setId(i));
    std::vector<VkDescriptorSet> cachedSets;
    readViews[0] = 0;
    readViews[1] = 0;
    ASSERT_EQ(device->freeDescriptorLayout(sampleLayout), RecluseResult_Ok);

    FrameProcess::Description frameDescription = {};
    frameDescription.maxFramesInFlight = 2;
    frameDescription.numCommandListJobThreads = 2;
    frameProcess = device->createFrameProcess(frameDescription);
    ASSERT_NE(frameProcess, nullptr);
    memory_arena arena(R_MB(16));
    CommandList list(arena);
    CommandList* lists[] = { &list };
    for (uint frame = 0; frame < 4; ++frame)
    {
        if (frame) list.reset();
        list.begin();
        list.transition(texture, ResourceState_UnorderedAccess);
        list.bindPipeline(&writePipeline);
        list.bindResourceTable(&writeView, sizeof(writeView));
        list.dispatch(1, 1, 1);
        list.transition(texture, ResourceState_ShaderResource);
        list.bindPipeline(&samplePipeline);
        list.bindResourceTable(persistentViews);
        if (frame == 1)
            list.bindSamplerTable(&sampler, sizeof(sampler));
        else
            list.bindSamplerTable(persistentSampler);
        list.dispatch(1, 1, 1);
        list.end();
        frameProcess->beginFrame({});
        ASSERT_EQ(frameProcess->submitCommandLists(CommandQueueType_Compute, lists, 1), RecluseResult_Ok);
        ASSERT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
        std::lock_guard<std::mutex> lock(nativeDevice->persistentDescriptorMutex());
        const auto* sets = nativeDevice->findPersistentDescriptorSets(cacheKey);
        ASSERT_NE(sets, nullptr);
        if (cachedSets.empty())
            cachedSets = *sets;
        else
            EXPECT_EQ(*sets, cachedSets);
    }
    list.reset();
    list.begin();
    list.bindPipeline(&writePipeline);
    list.bindResourceTable(persistentViews);
    list.dispatch(1, 1, 1);
    list.end();
    frameProcess->beginFrame({});
    EXPECT_EQ(frameProcess->submitCommandLists(CommandQueueType_Compute, lists, 1), RecluseResult_Failed);
    EXPECT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
    EXPECT_EQ(device->freePersistentResourceTable(persistentViews), RecluseResult_Ok);
    {
        std::lock_guard<std::mutex> lock(nativeDevice->persistentDescriptorMutex());
        EXPECT_EQ(nativeDevice->findPersistentDescriptorSets(cacheKey), nullptr);
    }
    EXPECT_EQ(device->freePersistentSamplerTable(persistentSampler), RecluseResult_Ok);
    EXPECT_EQ(device->freePersistentResourceTable(persistentViews), RecluseResult_NotFound);
    EXPECT_EQ(device->freePersistentSamplerTable(persistentSampler), RecluseResult_NotFound);
    ASSERT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);
    void* mapped = output->map({0, 16});
    ASSERT_NE(mapped, nullptr);
    EXPECT_EQ(static_cast<uint32_t*>(mapped)[0], 0x3f800000u);
    EXPECT_EQ(output->unmap(mapped, {0, 16}), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(texture), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(output), RecluseResult_Ok);
    EXPECT_EQ(device->freeSampler(sampler), RecluseResult_Ok);
    EXPECT_EQ(device->freePipeline(writePipeline), RecluseResult_Ok);
    EXPECT_EQ(device->freePipeline(samplePipeline), RecluseResult_Ok);
    EXPECT_EQ(device->freeDescriptorLayout(writeLayout), RecluseResult_Ok);
}

TEST_F(VulkanPipelineTest, DrawReadsDescriptorTable)
{
    if (!initializeDevice(false, false, true))
        GTEST_SKIP() << "Vulkan device or validation layer is unavailable.";

    DescriptorTableLayout drawEntry = { DescriptorType_ConstantBuffer, ResourceViewDimension_Buffer, 0, 0, 1 };
    DescriptorTableLayout sampleEntries[] = {
        { DescriptorType_ShaderResource, ResourceViewDimension_2D, 0, 0, 1 },
        { DescriptorType_Sampler, ResourceViewDimension_Unknown, 0, 0, 1 },
        { DescriptorType_UnorderedAccess, ResourceViewDimension_Buffer, 0, 0, 1 }
    };
    DescriptorLayoutHandle drawLayout = device->createDescriptorLayout(&drawEntry, 1);
    DescriptorLayoutHandle sampleLayout = device->createDescriptorLayout(sampleEntries, 3);
    ASSERT_TRUE(drawLayout.isValid());
    ASSERT_TRUE(sampleLayout.isValid());

    PipelineDescription graphics(PipelineType_Graphics);
    graphics.layoutHandle = drawLayout;
    graphics.info.graphics.vs = makeShaderDescription(descriptorDrawVertexShader, sizeof(descriptorDrawVertexShader));
    graphics.info.graphics.ps = makeShaderDescription(descriptorDrawFragmentShader, sizeof(descriptorDrawFragmentShader));
    graphics.info.graphics.numColorAttachments = 1;
    graphics.info.graphics.colorAttachmentFormats[0] = ResourceFormat_R8G8B8A8_Unorm;
    Pipeline drawPipeline = device->createPipeline(graphics);
    ASSERT_TRUE(drawPipeline.isValid());
    PipelineDescription compute(PipelineType_Compute);
    compute.layoutHandle = sampleLayout;
    compute.info.compute.cs = makeShaderDescription(descriptorImageSampleShader, sizeof(descriptorImageSampleShader));
    Pipeline samplePipeline = device->createPipeline(compute);
    ASSERT_TRUE(samplePipeline.isValid());

    Resource::Description inputDescription = {};
    inputDescription.type = ResourceType_Buffer;
    inputDescription.width = 16;
    inputDescription.memoryUsage = ResourceMemoryUsage_Dynamic;
    inputDescription.usage = ResourceUsage_ConstantBuffer;
    float inputData[4] = { 1.0f, 0, 0, 0 };
    Resource* input = device->createResource(inputDescription, inputData, sizeof(inputData));
    ASSERT_NE(input, nullptr);
    ResourceView inputView = input->asCbv(0, 16);
    ASSERT_NE(inputView, 0u);
    inputData[0] = 0.0f;
    Resource* bundleInput = device->createResource(inputDescription, inputData, sizeof(inputData));
    ASSERT_NE(bundleInput, nullptr);
    ResourceView bundleInputView = bundleInput->asCbv(0, 16);
    ASSERT_NE(bundleInputView, 0u);

    Resource::Description imageDescription = {};
    imageDescription.type = ResourceType_Texture2D;
    imageDescription.width = imageDescription.height = imageDescription.depthOrArraySize = 1;
    imageDescription.format = ResourceFormat_R8G8B8A8_Unorm;
    imageDescription.usage = static_cast<ResourceUsage>(ResourceUsage_RenderTarget | ResourceUsage_ShaderResource);
    Resource* image = device->createResource(imageDescription);
    ASSERT_NE(image, nullptr);
    ResourceViewDescription imageView = {};
    imageView.type = ResourceViewType_RenderTarget;
    imageView.dimension = ResourceViewDimension_2D;
    imageView.format = imageDescription.format;
    imageView.texture.mipLevelCount = 1;
    imageView.texture.arrayLayerCount = 1;
    ResourceView targetView = image->asView(imageView);
    imageView.type = ResourceViewType_ShaderResource;
    ResourceView sampledView = image->asView(imageView);
    ASSERT_NE(targetView, 0u);
    ASSERT_NE(sampledView, 0u);

    Resource::Description outputDescription = {};
    outputDescription.type = ResourceType_Buffer;
    outputDescription.width = 16;
    outputDescription.memoryUsage = ResourceMemoryUsage_Readback;
    outputDescription.usage = ResourceUsage_UnorderedAccess;
    Resource* output = device->createResource(outputDescription);
    ASSERT_NE(output, nullptr);
    ResourceViewDescription outputView = {};
    outputView.type = ResourceViewType_UnorderedAccess;
    outputView.dimension = ResourceViewDimension_Buffer;
    outputView.format = ResourceFormat_R32_Uint;
    outputView.buffer.numElements = 4;
    ResourceView sampleViews[] = { sampledView, output->asView(outputView) };
    ASSERT_NE(sampleViews[1], 0u);
    SamplerId sampler = device->createSampler({});
    ASSERT_NE(sampler, 0u);

    FrameProcess::Description frameDescription = {};
    frameDescription.maxFramesInFlight = 2;
    frameDescription.numCommandListJobThreads = 1;
    frameProcess = device->createFrameProcess(frameDescription);
    ASSERT_NE(frameProcess, nullptr);
    memory_arena arena(R_MB(32));
    CommandList bundle(arena);
    bundle.begin({ CommandType_Bundle, Instance_Static });
    bundle.setViewport({ 0, 0, 1, 1, 0, 1 });
    bundle.setScissor({ 0, 0, 1, 1 });
    bundle.bindPipeline(&drawPipeline);
    bundle.bindResourceTable(&bundleInputView, sizeof(bundleInputView));
    bundle.drawInstanced(3, 1, 0, 0);
    bundle.end();
    CommandList list(arena);
    list.begin();
    list.transition(image, ResourceState_RenderTarget);
    list.bindRenderTargets(&targetView, 1);
    list.setViewport({ 0, 0, 1, 1, 0, 1 });
    list.setScissor({ 0, 0, 1, 1 });
    list.bindPipeline(&drawPipeline);
    list.bindResourceTable(&inputView, sizeof(inputView));
    list.drawInstanced(3, 1, 0, 0);
    CommandList* bundles[] = { &bundle };
    list.executeBundles(bundles, 1);
    list.transition(image, ResourceState_ShaderResource);
    list.bindPipeline(&samplePipeline);
    list.bindResourceTable(sampleViews, sizeof(sampleViews));
    list.bindSamplerTable(&sampler, sizeof(sampler));
    list.dispatch(1, 1, 1);
    list.end();
    CommandList* lists[] = { &list };
    for (uint frame = 0; frame < 3; ++frame)
    {
        frameProcess->beginFrame({});
        ASSERT_EQ(frameProcess->submitCommandLists(CommandQueueType_Graphics, lists, 1), RecluseResult_Ok);
        ASSERT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
    }
    ASSERT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);
    void* mapped = output->map({0, 16});
    ASSERT_NE(mapped, nullptr);
    EXPECT_EQ(static_cast<uint32_t*>(mapped)[0], 0u);
    EXPECT_EQ(output->unmap(mapped, {0, 16}), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(input), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(bundleInput), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(image), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(output), RecluseResult_Ok);
    EXPECT_EQ(device->freeSampler(sampler), RecluseResult_Ok);
    EXPECT_EQ(device->freePipeline(drawPipeline), RecluseResult_Ok);
    EXPECT_EQ(device->freePipeline(samplePipeline), RecluseResult_Ok);
    EXPECT_EQ(device->freeDescriptorLayout(drawLayout), RecluseResult_Ok);
    EXPECT_EQ(device->freeDescriptorLayout(sampleLayout), RecluseResult_Ok);
}

TEST_F(VulkanPipelineTest, RejectsInvalidGeometryBufferBindings)
{
    if (!initializeDevice(false, false, true))
        GTEST_SKIP() << "Vulkan device or validation layer is unavailable.";
    Resource::Description description = {};
    description.type = ResourceType_Buffer;
    description.width = 16;
    description.memoryUsage = ResourceMemoryUsage_Dynamic;
    description.usage = ResourceUsage_VertexBuffer;
    Resource* vertex = device->createResource(description);
    ASSERT_NE(vertex, nullptr);
    description.usage = ResourceUsage_IndexBuffer;
    Resource* index = device->createResource(description);
    ASSERT_NE(index, nullptr);
    Resource::Description imageDescription = {};
    imageDescription.type = ResourceType_Texture2D;
    imageDescription.width = imageDescription.height = imageDescription.depthOrArraySize = 1;
    imageDescription.format = ResourceFormat_R8G8B8A8_Unorm;
    imageDescription.usage = ResourceUsage_RenderTarget;
    Resource* image = device->createResource(imageDescription);
    ASSERT_NE(image, nullptr);
    ResourceViewDescription view = {};
    view.type = ResourceViewType_RenderTarget;
    view.dimension = ResourceViewDimension_2D;
    view.format = imageDescription.format;
    view.texture.mipLevelCount = 1;
    view.texture.arrayLayerCount = 1;
    ResourceView target = image->asView(view);
    ASSERT_NE(target, 0u);
    FrameProcess::Description frameDescription = {};
    frameDescription.maxFramesInFlight = 1;
    frameDescription.numCommandListJobThreads = 1;
    frameProcess = device->createFrameProcess(frameDescription);
    ASSERT_NE(frameProcess, nullptr);
    memory_arena arena(R_MB(16));
    CommandList list(arena);
    CommandList* lists[] = { &list };
    for (uint mode = 0; mode < 9; ++mode)
    {
        if (mode) list.reset();
        list.begin();
        switch (mode)
        {
            case 0: list.bindVertexBuffer(0, nullptr); break;
            case 1: list.bindVertexBuffer(0, index); break;
            case 2: list.bindVertexBuffer(0, vertex, 16); break;
            case 3: list.bindIndexBuffer(nullptr, IndexType_Unsigned16); break;
            case 4: list.bindIndexBuffer(vertex, IndexType_Unsigned16); break;
            case 5: list.bindIndexBuffer(index, IndexType_Unsigned32, 2); break;
            case 6: list.bindIndexBuffer(index, static_cast<IndexType>(99)); break;
            case 7:
            case 8:
                list.transition(image, ResourceState_RenderTarget);
                list.bindRenderTargets(&target, 1);
                if (mode == 8) list.bindIndexBuffer(index, IndexType_Unsigned32);
                list.drawIndexedInstanced(5, 1, 0, 0, 0);
                break;
        }
        list.end();
        frameProcess->beginFrame({});
        EXPECT_EQ(frameProcess->submitCommandLists(CommandQueueType_Graphics, lists, 1), RecluseResult_Failed);
        EXPECT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
    }
    EXPECT_EQ(device->freeResource(vertex), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(index), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(image), RecluseResult_Ok);
}

TEST_F(VulkanPipelineTest, RejectsInvalidDepthStencilClears)
{
    if (!initializeDevice(false, false, true))
        GTEST_SKIP() << "Vulkan device or validation layer is unavailable.";
    Resource::Description description = {};
    description.type = ResourceType_Texture2D;
    description.width = description.height = description.depthOrArraySize = 1;
    description.format = ResourceFormat_R8G8B8A8_Unorm;
    description.usage = ResourceUsage_RenderTarget;
    Resource* color = device->createResource(description);
    ASSERT_NE(color, nullptr);
    description.format = ResourceFormat_D32_Float;
    description.usage = ResourceUsage_DepthStencil;
    Resource* depth = device->createResource(description);
    ASSERT_NE(depth, nullptr);
    ResourceViewDescription view = {};
    view.type = ResourceViewType_RenderTarget;
    view.dimension = ResourceViewDimension_2D;
    view.format = ResourceFormat_R8G8B8A8_Unorm;
    view.texture.mipLevelCount = view.texture.arrayLayerCount = 1;
    ResourceView colorView = color->asView(view);
    view.type = ResourceViewType_DepthStencil;
    view.format = ResourceFormat_D32_Float;
    ResourceView depthView = depth->asView(view);
    ASSERT_NE(colorView, 0u);
    ASSERT_NE(depthView, 0u);
    FrameProcess::Description frameDescription = {};
    frameDescription.maxFramesInFlight = 1;
    frameDescription.numCommandListJobThreads = 1;
    frameProcess = device->createFrameProcess(frameDescription);
    ASSERT_NE(frameProcess, nullptr);
    memory_arena arena(R_MB(16));
    CommandList list(arena);
    CommandList* lists[] = { &list };
    for (uint mode = 0; mode < 8; ++mode)
    {
        if (mode) list.reset();
        list.begin();
        if (mode != 0)
        {
            list.transition(color, ResourceState_RenderTarget);
            if (mode != 1) list.transition(depth, ResourceState_DepthStencilWrite);
            list.bindRenderTargets(&colorView, 1, mode == 1 ? 0 : depthView);
        }
        switch (mode)
        {
            case 2: list.clearDepthStencil(ClearFlag_Stencil, 1.0f, 0, {0, 0, 1, 1}); break;
            case 3: list.clearDepthStencil(ClearFlag_None, 1.0f, 0, {0, 0, 1, 1}); break;
            case 4: list.clearDepthStencil(ClearFlag_Color, 1.0f, 0, {0, 0, 1, 1}); break;
            case 5: list.clearDepthStencil(ClearFlag_Depth, 1.1f, 0, {0, 0, 1, 1}); break;
            case 6: list.clearDepthStencil(ClearFlag_Depth, 1.0f, 0, {-1, 0, 1, 1}); break;
            case 7: list.clearDepthStencil(ClearFlag_Depth, 1.0f, 0, {0, 0, 2, 1}); break;
            default: list.clearDepthStencil(ClearFlag_Depth, 1.0f, 0, {0, 0, 1, 1}); break;
        }
        list.end();
        frameProcess->beginFrame({});
        EXPECT_EQ(frameProcess->submitCommandLists(CommandQueueType_Graphics, lists, 1), RecluseResult_Failed) << mode;
        EXPECT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
    }
    ASSERT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(color), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(depth), RecluseResult_Ok);
}

TEST_F(VulkanPipelineTest, RotatingIndexedBox)
{
    if (!initializeDevice(false, false, true))
        GTEST_SKIP() << "Vulkan device or validation layer is unavailable.";
    auto windowDeleter = [](Window* window) { if (window) Window::destroy(window); };
    std::unique_ptr<Window, decltype(windowDeleter)> window(
        Window::create("Rotating indexed box", 0, 0, 640, 480), windowDeleter);
    if (!window)
        GTEST_SKIP() << "Window system is unavailable.";
    window->setToCenter();
    window->show();
    Swapchain::Description swapchainDescription = {};
    swapchainDescription.renderWidth = window->getWidth();
    swapchainDescription.renderHeight = window->getHeight();
    swapchainDescription.format = ResourceFormat_R8G8B8A8_Unorm;
    swapchainDescription.numFrames = 2;
    swapchainDescription.presentMode = Swapchain::PresentMode_VSync;
    swapchainDescription.windowHandle = window->getNativeHandle();
    auto swapchainDeleter = [this](Swapchain* swapchain) { if (swapchain) device->freeSwapchain(swapchain); };
    std::unique_ptr<Swapchain, decltype(swapchainDeleter)> swapchain(device->createSwapchain(swapchainDescription), swapchainDeleter);
    ASSERT_NE(swapchain, nullptr);
    ASSERT_TRUE(swapchain->isValid());
    const auto actual = swapchain->getDescription();

    struct Vertex { float position[3]; float color[3]; };
    Vertex vertices[] = {
        {{0, 0, 0}, {0, 0, 0}},
        {{-1, -1, -1}, {0.3f, 0.2f, 0.9f}}, {{1, -1, -1}, {1, 0.2f, 0.5f}},
        {{1, 1, -1}, {1, 1, 0.2f}}, {{-1, 1, -1}, {0.3f, 1, 0.5f}},
        {{-1, -1, 1}, {0.5f, 0.2f, 1}}, {{1, -1, 1}, {1, 0.5f, 0.2f}},
        {{1, 1, 1}, {1, 1, 0.7f}}, {{-1, 1, 1}, {0.5f, 1, 1}}
    };
    U16 indices16[] = {
        0, 0, 1, 4, 3, 1, 3, 2, 5, 6, 7, 5, 7, 8,
        1, 5, 8, 1, 8, 4, 2, 3, 7, 2, 7, 6,
        1, 2, 6, 1, 6, 5, 4, 8, 7, 4, 7, 3
    };
    U32 indices32[sizeof(indices16) / sizeof(indices16[0])] = {};
    for (size_t i = 0; i < sizeof(indices32) / sizeof(indices32[0]); ++i)
        indices32[i] = indices16[i];
    Resource::Description buffer = {};
    buffer.type = ResourceType_Buffer;
    buffer.memoryUsage = ResourceMemoryUsage_Dynamic;
    buffer.usage = ResourceUsage_VertexBuffer;
    buffer.width = sizeof(vertices);
    Resource* vertexBuffer = device->createResource(buffer, vertices, sizeof(vertices));
    ASSERT_NE(vertexBuffer, nullptr);
    buffer.usage = ResourceUsage_IndexBuffer;
    buffer.width = sizeof(indices16);
    Resource* indexBuffer16 = device->createResource(buffer, indices16, sizeof(indices16));
    ASSERT_NE(indexBuffer16, nullptr);
    buffer.width = sizeof(indices32);
    Resource* indexBuffer32 = device->createResource(buffer, indices32, sizeof(indices32));
    ASSERT_NE(indexBuffer32, nullptr);
    buffer.usage = ResourceUsage_ConstantBuffer;
    buffer.width = 16;
    float initialRotation[] = { 1, 0, 1, 0 };
    Resource* uniforms[2] = {
        device->createResource(buffer, initialRotation, sizeof(initialRotation)),
        device->createResource(buffer, initialRotation, sizeof(initialRotation))
    };
    ASSERT_NE(uniforms[0], nullptr);
    ASSERT_NE(uniforms[1], nullptr);
    ResourceView uniformViews[] = { uniforms[0]->asCbv(0, 16), uniforms[1]->asCbv(0, 16) };
    ASSERT_NE(uniformViews[0], 0u);
    ASSERT_NE(uniformViews[1], 0u);

    DescriptorTableLayout entry = { DescriptorType_ConstantBuffer, ResourceViewDimension_Buffer, 0, 0, 1 };
    DescriptorLayoutHandle layout = device->createDescriptorLayout(&entry, 1);
    ASSERT_TRUE(layout.isValid());
    VertexAttribute attributes[2] = {};
    attributes[0].location = 0;
    attributes[0].format = ResourceFormat_R32G32B32_Float;
    attributes[1].location = 1;
    attributes[1].offsetBytes = sizeof(float) * 3;
    attributes[1].format = ResourceFormat_R32G32B32_Float;
    VertexInputLayout inputLayout = {};
    inputLayout.numVertexBindings = 1;
    inputLayout.vertexBindings[0] = { 0, sizeof(Vertex), InputRate_PerVertex, attributes, 2 };
    RasterState raster = {};
    raster.cullMode = CullMode_None;
    raster.frontFace = FrontFace_Clockwise;
    raster.polygonMode = PolygonMode_Fill;
    raster.lineWidth = 1.0f;

    DepthStencil depthStencil = {};
    depthStencil.depthTestEnable = true;
    depthStencil.depthWriteEnable = true;
    depthStencil.depthCompareOp = CompareOp_Less;
    depthStencil.stencilTestEnable = false;
    depthStencil.minDepthBounds = 0.0f;
    depthStencil.maxDepthBounds = 1.0f;
    depthStencil.depthBoundsTestEnable = false;

    PipelineDescription graphics(PipelineType_Graphics);
    graphics.layoutHandle = layout;
    graphics.info.graphics.vs = makeShaderDescription(rotatingBoxVertexShader, sizeof(rotatingBoxVertexShader));
    graphics.info.graphics.ps = makeShaderDescription(rotatingBoxFragmentShader, sizeof(rotatingBoxFragmentShader));
    graphics.info.graphics.numColorAttachments = 1;
    graphics.info.graphics.colorAttachmentFormats[0] = actual.format;
    graphics.info.graphics.vertexInputLayout = &inputLayout;
    graphics.info.graphics.rasterState = &raster;
    graphics.info.graphics.depthStencilState = &depthStencil;
    graphics.info.graphics.depthStencilFormat = ResourceFormat_D32_Float;
    graphics.info.graphics.topology = Topology_TriangleList;
    Pipeline pipeline = device->createPipeline(graphics);
    ASSERT_TRUE(pipeline.isValid());
    DepthStencil noDepth = depthStencil;
    noDepth.depthTestEnable = false;
    noDepth.depthWriteEnable = false;
    graphics.info.graphics.depthStencilState = &noDepth;
    Pipeline noDepthPipeline = device->createPipeline(graphics);
    ASSERT_TRUE(noDepthPipeline.isValid());

    DescriptorTableLayout sampleEntries[] = {
        { DescriptorType_ShaderResource, ResourceViewDimension_2D, 0, 0, 1 },
        { DescriptorType_Sampler, ResourceViewDimension_Unknown, 0, 0, 1 },
        { DescriptorType_UnorderedAccess, ResourceViewDimension_Buffer, 0, 0, 1 }
    };
    DescriptorLayoutHandle sampleLayout = device->createDescriptorLayout(sampleEntries, 3);
    ASSERT_TRUE(sampleLayout.isValid());
    PipelineDescription compute(PipelineType_Compute);
    compute.layoutHandle = sampleLayout;
    compute.info.compute.cs = makeShaderDescription(descriptorImageSampleShader, sizeof(descriptorImageSampleShader));
    Pipeline samplePipeline = device->createPipeline(compute);
    ASSERT_TRUE(samplePipeline.isValid());
    Resource::Description imageDescription = {};
    imageDescription.type = ResourceType_Texture2D;
    imageDescription.width = imageDescription.height = imageDescription.depthOrArraySize = 1;
    imageDescription.format = actual.format;
    imageDescription.usage = static_cast<ResourceUsage>(ResourceUsage_RenderTarget | ResourceUsage_ShaderResource);
    Resource* image = device->createResource(imageDescription);
    ASSERT_NE(image, nullptr);
    ResourceViewDescription imageView = {};
    imageView.type = ResourceViewType_RenderTarget;
    imageView.dimension = ResourceViewDimension_2D;
    imageView.format = actual.format;
    imageView.texture.mipLevelCount = 1;
    imageView.texture.arrayLayerCount = 1;
    ResourceView target = image->asView(imageView);
    imageView.type = ResourceViewType_ShaderResource;
    ResourceView sampled = image->asView(imageView);
    ASSERT_NE(target, 0u);
    ASSERT_NE(sampled, 0u);
    Resource::Description depthDescription = {};
    depthDescription.type = ResourceType_Texture2D;
    depthDescription.width = depthDescription.height = depthDescription.depthOrArraySize = 1;
    depthDescription.format = ResourceFormat_D32_Float;
    depthDescription.usage = ResourceUsage_DepthStencil;
    Resource* depthImages[3] = { device->createResource(depthDescription), nullptr, nullptr };
    depthDescription.width = actual.renderWidth;
    depthDescription.height = actual.renderHeight;
    depthImages[1] = device->createResource(depthDescription);
    depthImages[2] = device->createResource(depthDescription);
    ResourceView depthViews[3] = {};
    ResourceViewDescription depthViewDescription = {};
    depthViewDescription.type = ResourceViewType_DepthStencil;
    depthViewDescription.dimension = ResourceViewDimension_2D;
    depthViewDescription.format = depthDescription.format;
    depthViewDescription.texture.mipLevelCount = 1;
    depthViewDescription.texture.arrayLayerCount = 1;
    for (uint i = 0; i < 3; ++i)
    {
        ASSERT_NE(depthImages[i], nullptr);
        depthViews[i] = depthImages[i]->asView(depthViewDescription);
        ASSERT_NE(depthViews[i], 0u);
    }
    buffer.usage = ResourceUsage_UnorderedAccess;
    buffer.memoryUsage = ResourceMemoryUsage_Readback;
    Resource* output = device->createResource(buffer);
    ASSERT_NE(output, nullptr);
    ResourceViewDescription outputView = {};
    outputView.type = ResourceViewType_UnorderedAccess;
    outputView.dimension = ResourceViewDimension_Buffer;
    outputView.format = ResourceFormat_R32_Uint;
    outputView.buffer.numElements = 4;
    ResourceView sampleViews[] = { sampled, output->asView(outputView) };
    ASSERT_NE(sampleViews[1], 0u);
    SamplerId sampler = device->createSampler({});
    ASSERT_NE(sampler, 0u);

    FrameProcess::Description frameDescription = {};
    frameDescription.maxFramesInFlight = 2;
    frameDescription.numCommandListJobThreads = 2;
    frameProcess = device->createFrameProcess(frameDescription);
    ASSERT_NE(frameProcess, nullptr);
    memory_arena arena(R_MB(16));
    CommandList list(arena);
    CommandList* lists[] = { &list };
    const float clear[] = { 0, 0, 0, 1 };
    list.begin();
    list.transition(image, ResourceState_RenderTarget);
    list.transition(depthImages[0], ResourceState_DepthStencilWrite);
    list.bindRenderTargets(&target, 1, depthViews[0]);
    list.clearRenderTarget(0, clear, {0, 0, 1, 1});
    list.clearDepthStencil(ClearFlag_Depth, 1.0f, 0, {0, 0, 1, 1});
    list.setViewport({0, 0, 1, 1, 0, 1});
    list.setScissor({0, 0, 1, 1});
    list.bindPipeline(&pipeline);
    list.bindResourceTable(&uniformViews[0], sizeof(ResourceView));
    list.bindVertexBuffer(0, vertexBuffer, sizeof(Vertex));
    list.bindIndexBuffer(indexBuffer32, IndexType_Unsigned32, sizeof(U32));
    list.drawIndexedInstanced(36, 1, 1, -1, 0);
    list.transition(image, ResourceState_ShaderResource);
    list.bindPipeline(&samplePipeline);
    list.bindResourceTable(sampleViews, sizeof(sampleViews));
    list.bindSamplerTable(&sampler, sizeof(sampler));
    list.dispatch(1, 1, 1);
    list.end();
    frameProcess->beginFrame({});
    ASSERT_EQ(frameProcess->submitCommandLists(CommandQueueType_Graphics, lists, 1), RecluseResult_Ok);
    ASSERT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
    ASSERT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);
    void* mapped = output->map({0, 16});
    ASSERT_NE(mapped, nullptr);
    const uint32_t firstPixel = *static_cast<const uint32_t*>(mapped);
    EXPECT_GT(firstPixel, 0u) << "The box did not cover the center pixel.";
    EXPECT_EQ(output->unmap(mapped, {0, 16}), RecluseResult_Ok);

    uint32_t comparisonPixels[2] = {};
    for (uint mode = 0; mode < 2; ++mode)
    {
        list.reset();
        list.begin();
        list.transition(image, ResourceState_RenderTarget);
        list.transition(depthImages[0], ResourceState_DepthStencilWrite);
        list.bindRenderTargets(&target, 1, depthViews[0]);
        list.clearRenderTarget(0, clear, {0, 0, 1, 1});
        list.clearDepthStencil(ClearFlag_Depth, 1.0f, 0, {0, 0, 1, 1});
        list.setViewport({0, 0, 1, 1, 0, 1});
        list.setScissor({0, 0, 1, 1});
        list.bindPipeline(mode == 0 ? &pipeline : &noDepthPipeline);
        list.bindResourceTable(&uniformViews[0], sizeof(ResourceView));
        list.bindVertexBuffer(0, vertexBuffer, sizeof(Vertex));
        list.bindIndexBuffer(indexBuffer32, IndexType_Unsigned32, sizeof(U32));
        list.drawIndexedInstanced(mode == 0 ? 6 : 36, 1, 1, -1, 0);
        list.transition(image, ResourceState_ShaderResource);
        list.bindPipeline(&samplePipeline);
        list.bindResourceTable(sampleViews, sizeof(sampleViews));
        list.bindSamplerTable(&sampler, sizeof(sampler));
        list.dispatch(1, 1, 1);
        list.end();
        frameProcess->beginFrame({});
        ASSERT_EQ(frameProcess->submitCommandLists(CommandQueueType_Graphics, lists, 1), RecluseResult_Ok);
        ASSERT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
        ASSERT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);
        mapped = output->map({0, 16});
        ASSERT_NE(mapped, nullptr);
        comparisonPixels[mode] = *static_cast<const uint32_t*>(mapped);
        ASSERT_EQ(output->unmap(mapped, {0, 16}), RecluseResult_Ok);
    }
    EXPECT_EQ(firstPixel, comparisonPixels[0]) << "Far faces must not overwrite the nearer face.";
    EXPECT_NE(firstPixel, comparisonPixels[1]) << "The test must detect disabled depth testing.";

    const auto start = std::chrono::steady_clock::now();
    uint frames = 0;
    while (std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count() < 3.0f && !window->shouldClose())
    {
        pollEvents();
        if (window->isMinimized())
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }
        FrameProcess::FrameDescription frame = {};
        frame.swapchain = swapchain.get();
        frameProcess->beginFrame(frame);
        const uint slot = frames % 2;
        const float angle = std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count();
        float rotation[] = { std::cos(angle), std::sin(angle), float(actual.renderWidth) / float(actual.renderHeight), 0 };
        mapped = uniforms[slot]->map({0, sizeof(rotation)});
        ASSERT_NE(mapped, nullptr);
        std::memcpy(mapped, rotation, sizeof(rotation));
        ASSERT_EQ(uniforms[slot]->unmap(mapped, {0, sizeof(rotation)}), RecluseResult_Ok);
        Resource* backbuffer = swapchain->currentBackbuffer();
        imageView.type = ResourceViewType_RenderTarget;
        ResourceView backbufferView = backbuffer->asView(imageView);
        ASSERT_NE(backbufferView, 0u);
        list.reset();
        list.begin();
        list.transition(backbuffer, ResourceState_RenderTarget);
        list.transition(depthImages[slot + 1], ResourceState_DepthStencilWrite);
        list.bindRenderTargets(&backbufferView, 1, depthViews[slot + 1]);
        const float width = float(actual.renderWidth), height = float(actual.renderHeight);
        list.clearRenderTarget(0, clear, {0, 0, width, height});
        list.clearDepthStencil(ClearFlag_Depth, 1.0f, 0, {0, 0, width, height});
        list.setViewport({0, 0, width, height, 0, 1});
        list.setScissor({0, 0, width, height});
        list.bindPipeline(&pipeline);
        list.bindResourceTable(&uniformViews[slot], sizeof(ResourceView));
        list.bindVertexBuffer(0, vertexBuffer, sizeof(Vertex));
        list.bindIndexBuffer(indexBuffer16, IndexType_Unsigned16, sizeof(U16));
        list.drawIndexedInstanced(36, 1, 1, -1, 0);
        list.transition(backbuffer, ResourceState_Present);
        list.end();
        ASSERT_EQ(frameProcess->submitCommandLists(CommandQueueType_Graphics, lists, 1), RecluseResult_Ok);
        ASSERT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
        ++frames;
    }
    EXPECT_GT(frames, 1u);
    EXPECT_GE(std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count(), 3.0f)
        << "The window was closed before the animation finished.";
    ASSERT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);
    float rotated[] = { std::cos(1.0f), std::sin(1.0f), 1, 0 };
    mapped = uniforms[0]->map({0, sizeof(rotated)});
    ASSERT_NE(mapped, nullptr);
    std::memcpy(mapped, rotated, sizeof(rotated));
    ASSERT_EQ(uniforms[0]->unmap(mapped, {0, sizeof(rotated)}), RecluseResult_Ok);
    list.reset();
    list.begin();
    list.transition(image, ResourceState_RenderTarget);
    list.transition(depthImages[0], ResourceState_DepthStencilWrite);
    list.bindRenderTargets(&target, 1, depthViews[0]);
    list.clearRenderTarget(0, clear, {0, 0, 1, 1});
    list.clearDepthStencil(ClearFlag_Depth, 1.0f, 0, {0, 0, 1, 1});
    list.setViewport({0, 0, 1, 1, 0, 1});
    list.setScissor({0, 0, 1, 1});
    list.bindPipeline(&pipeline);
    list.bindResourceTable(&uniformViews[0], sizeof(ResourceView));
    list.bindVertexBuffer(0, vertexBuffer, sizeof(Vertex));
    list.bindIndexBuffer(indexBuffer16, IndexType_Unsigned16, sizeof(U16));
    list.drawIndexedInstanced(36, 1, 1, -1, 0);
    list.transition(image, ResourceState_ShaderResource);
    list.bindPipeline(&samplePipeline);
    list.bindResourceTable(sampleViews, sizeof(sampleViews));
    list.bindSamplerTable(&sampler, sizeof(sampler));
    list.dispatch(1, 1, 1);
    list.end();
    frameProcess->beginFrame({});
    ASSERT_EQ(frameProcess->submitCommandLists(CommandQueueType_Graphics, lists, 1), RecluseResult_Ok);
    ASSERT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
    ASSERT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);
    mapped = output->map({0, 16});
    ASSERT_NE(mapped, nullptr);
    const uint32_t rotatedPixel = *static_cast<const uint32_t*>(mapped);
    EXPECT_GT(rotatedPixel, 0u) << "The rotated box did not cover the center pixel.";
    EXPECT_NE(rotatedPixel, firstPixel) << "Rotating the box did not change the rendered pixel.";
    EXPECT_EQ(output->unmap(mapped, {0, 16}), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(output), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(image), RecluseResult_Ok);
    for (Resource* depthImage : depthImages)
        EXPECT_EQ(device->freeResource(depthImage), RecluseResult_Ok);
    EXPECT_EQ(device->freeSampler(sampler), RecluseResult_Ok);
    for (Resource* uniform : uniforms)
        EXPECT_EQ(device->freeResource(uniform), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(vertexBuffer), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(indexBuffer16), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(indexBuffer32), RecluseResult_Ok);
    EXPECT_EQ(device->freePipeline(pipeline), RecluseResult_Ok);
    EXPECT_EQ(device->freePipeline(noDepthPipeline), RecluseResult_Ok);
    EXPECT_EQ(device->freePipeline(samplePipeline), RecluseResult_Ok);
    EXPECT_EQ(device->freeDescriptorLayout(layout), RecluseResult_Ok);
    EXPECT_EQ(device->freeDescriptorLayout(sampleLayout), RecluseResult_Ok);
}

TEST_F(VulkanPipelineTest, CreateGraphicsPipeline)
{
    if (!initializeDevice())
        GTEST_SKIP() << "Vulkan device is unavailable for pipeline tests.";

    PipelineDescription description(PipelineType_Graphics, "GraphicsPipelineTest");
    description.allowCaching = false;
    description.info.graphics.vs = makeShaderDescription(VulkanTestShaders::vertex, sizeof(VulkanTestShaders::vertex));
    description.info.graphics.ps = makeShaderDescription(VulkanTestShaders::fragment, sizeof(VulkanTestShaders::fragment));
    description.info.graphics.numColorAttachments = 1;
    description.info.graphics.colorAttachmentFormats[0] = ResourceFormat_R8G8B8A8_Unorm;

    Pipeline pipeline = device->createPipeline(description);
    ASSERT_TRUE(pipeline.isValid());
    EXPECT_NE(pipeline.getId(), 0u);
}

TEST_F(VulkanPipelineTest, CreateMeshPipeline)
{
    if (!initializeDevice(true))
        GTEST_SKIP() << "A Vulkan device with mesh shader support is unavailable.";

    PipelineDescription description(PipelineType_Mesh, "MeshPipelineTest");
    description.allowCaching = false;
    description.info.mesh.ms = makeShaderDescription(VulkanTestShaders::mesh, sizeof(VulkanTestShaders::mesh));
    description.info.mesh.ps = makeShaderDescription(VulkanTestShaders::fragment, sizeof(VulkanTestShaders::fragment));
    description.info.mesh.numColorAttachments = 1;
    description.info.mesh.colorAttachmentFormats[0] = ResourceFormat_R8G8B8A8_Unorm;

    Pipeline pipeline = device->createPipeline(description);
    ASSERT_TRUE(pipeline.isValid());
    EXPECT_NE(pipeline.getId(), 0u);
}

TEST_F(VulkanPipelineTest, CreateRayTracingPipeline)
{
    if (!initializeDevice(false, true))
        GTEST_SKIP() << "A Vulkan device with ray tracing pipeline support is unavailable.";

    PipelineDescription description(PipelineType_RayTrace, "RayTracingPipelineTest");
    description.allowCaching = false;
    description.info.raytrace.raygen = makeShaderDescription(VulkanTestShaders::raygen, sizeof(VulkanTestShaders::raygen));
    description.info.raytrace.miss = makeShaderDescription(VulkanTestShaders::miss, sizeof(VulkanTestShaders::miss));
    description.info.raytrace.closesthit = makeShaderDescription(VulkanTestShaders::closesthit, sizeof(VulkanTestShaders::closesthit));
    description.info.raytrace.maxRecursionDepth = 1;

    Pipeline pipeline = device->createPipeline(description);
    ASSERT_TRUE(pipeline.isValid());
    EXPECT_NE(pipeline.getId(), 0u);
}

TEST(VulkanTest, SimpleTest)
{
    Context::Description description = { };
    description.applicationName = "Test";
    description.engineName = "TestEngine";
    description.enableValidation = true;
    Context* context = Context::create(Api::Vulkan, description);

    ASSERT_NE(context, nullptr);
    EXPECT_NE(context->isValid(), false);

    ResultCode result = Context::free(context);

    EXPECT_EQ(result, RecluseResult_Ok);
}

TEST(VulkanTest, EnumerateDevices)
{
    Context::Description description = { };
    description.applicationName = "Test";
    description.engineName = "TestEngine";
    Context* context = Context::create(Api::Vulkan, description);

    ASSERT_NE(context, nullptr);
    EXPECT_NE(context->isValid(), false);

    std::vector<Adapter::Information> info;
    u32 count = context->enumerateAdapterInformation(nullptr, 0);
    EXPECT_NE(count, 0);
    info.resize(count);
    context->enumerateAdapterInformation(info.data(), count);

    for (uint i = 0; i < count; ++i)
    {
        EXPECT_NE(info[i].vendorId, 0);
        EXPECT_GE(info[i].index, 0);
        EXPECT_LE(info[i].index, count-1);
        EXPECT_NE(info[i].type, Adapter::Type_Unknown);
    }

    ResultCode result = Context::free(context);

    EXPECT_EQ(result, RecluseResult_Ok);
}

TEST(VulkanTest, CreateAdapter)
{
    Context* context = nullptr;
    Adapter* adapter = nullptr;
    {
        Context::Description description = { };
        description.applicationName = "Test";
        description.engineName = "TestEngine";
        description.enableValidation = true;
        context = Context::create(Api::Vulkan, description);
        ASSERT_NE(context, nullptr);
    }

    {
        std::vector<Adapter::Information> info;
        u32 count = context->enumerateAdapterInformation(nullptr, 0);
        EXPECT_NE(count, 0);
        info.resize(count);
        context->enumerateAdapterInformation(info.data(), count);
        uint index = -1;
        for (uint i = 0; i < count; ++i)
        {
            if (info[i].type == Adapter::Type_Discrete || info[i].type == Adapter::Type_Integrated)
            {
                index = info[i].index;
                break;
            }
        }

        ASSERT_NE(index, (uint)-1);
        
        adapter = context->createAdapter(index);
    }

    ASSERT_NE(adapter, nullptr);
    EXPECT_EQ(adapter->isValid(), true);
    ASSERT_EQ(context->freeAdapter(adapter), RecluseResult_Ok);
    Context::free(context);
}

TEST(VulkanTest, CreateDevice)
{
    LogSystem::initializeLoggingSystem();
    RealtimeTick::initializeWatch(1, 0);

    Window* window = Window::create("Test", 0, 0, 960, 620);
    ASSERT_NE(window, nullptr);

    window->setToCenter();
    window->show();
    Context* context = nullptr;
    Adapter* adapter = nullptr;
    {
        Context::Description description = { };
        description.applicationName = "Test";
        description.engineName = "TestEngine";
        description.enableValidation = true;
        context = Context::create(Api::Vulkan, description);
        ASSERT_NE(context, nullptr);
    }

    {
        std::vector<Adapter::Information> info;
        u32 count = context->enumerateAdapterInformation(nullptr, 0);
        EXPECT_NE(count, 0);
        info.resize(count);
        context->enumerateAdapterInformation(info.data(), count);
        uint index = -1;
        for (uint i = 0; i < count; ++i)
        {
            if (info[i].type == Adapter::Type_Discrete || info[i].type == Adapter::Type_Integrated)
            {
                index = info[i].index;
                break;
            }
        }

        ASSERT_NE(index, (uint)-1);
        
        adapter = context->createAdapter(index);
    }

    ASSERT_NE(adapter, nullptr);
    EXPECT_EQ(adapter->isValid(), true);

    Device::Description deviceDesc = { };
    CommandQueueType queues[] = { CommandQueueType_Compute, CommandQueueType_Graphics, CommandQueueType_Copy };
    deviceDesc.queueTypes = queues;
    deviceDesc.queueTypeCount = 3;
    deviceDesc.enableMeshShaders = true;
    Device* device = adapter->createDevice(deviceDesc);
    EXPECT_NE(device, nullptr); 

    Swapchain::Description swapchainDesc = { };
    swapchainDesc.renderWidth = window->getWidth();
    swapchainDesc.renderHeight = window->getHeight();
    swapchainDesc.format = ResourceFormat_R8G8B8A8_Unorm;
    swapchainDesc.numFrames = 3;
    swapchainDesc.usage = 0;
    swapchainDesc.presentMode = Swapchain::PresentMode_VSync;
    swapchainDesc.windowHandle = window->getNativeHandle();
    
    Swapchain* swapchain = device->createSwapchain(swapchainDesc);
    EXPECT_NE(swapchain, nullptr);

    FrameProcess::Description desc = { };
    desc.maxFramesInFlight = 2;
    desc.numCommandListJobThreads = 2;
    FrameProcess* frameProcessor = device->createFrameProcess(desc);
    ASSERT_NE(frameProcessor, nullptr);

    int i = 0;
    memory_arena arena(R_MB(64));
    
    while (!window->shouldClose())
    {
        RealtimeTick::updateWatch(1, 0);
        RealtimeTick tick = RealtimeTick::getTick(0);

        R_WARN("Frame", "Delta: %f fps", 1.0f / tick.delta());
        pollEvents();
        i++;

        if (i == 100)
            window->close();

        if (window->isMinimized())
            continue;

        //// Swapchain    
        FrameProcess::FrameDescription frameDescription;
        frameDescription.swapchain = swapchain;

        frameProcessor->beginFrame(frameDescription);

        arena.clear();

        CommandList bundle(arena);
        CommandList commandlist0(arena);
        CommandList commandlist1(arena);
        commandlist0.reset();
        commandlist1.reset();

        commandlist0.begin({ CommandType_Primary, Instance_Dynamic });

        commandlist0.end();

        commandlist1.begin({ CommandType_Primary, Instance_Dynamic });
        commandlist1.transition(swapchain->currentBackbuffer(), ResourceState_RenderTarget);
        ResourceViewDescription desc = { };
        desc.type = ResourceViewType_RenderTarget;
        desc.texture.mipLevelCount = 1;
        desc.texture.baseMipLevel = 0;
        desc.texture.baseArrayLayer = 0;
        desc.texture.arrayLayerCount = 1;
        desc.dimension = ResourceViewDimension_2D;
        desc.format = ResourceFormat_R8G8B8A8_Unorm;
        ResourceView rtv = swapchain->currentBackbuffer()->asView(desc);
        commandlist1.bindRenderTargets(&rtv, 1);
        const f32 backbufferWidth = (f32)swapchain->currentBackbuffer()->getDescription().width;
        const f32 backbufferHeight = (f32)swapchain->currentBackbuffer()->getDescription().height;
        commandlist1.setViewport({ 0.0f, 0.0f, backbufferWidth, backbufferHeight, 0.0f, 1.0f });
        commandlist1.setScissor({ 0.0f, 0.0f, backbufferWidth, backbufferHeight });
        f32 clearColor[4] = { 0.0f, 0.5f, 0.5f, 1.0f };
        commandlist1.clearRenderTarget(0, clearColor, { 0, 0, (f32)swapchain->currentBackbuffer()->getDescription().width, (f32)swapchain->currentBackbuffer()->getDescription().height });
        bundle.reset();
        bundle.begin({ CommandType_Bundle, Instance_Dynamic });
        bundle.end();
        CommandList* bundles[] = { &bundle };
        commandlist1.executeBundles(bundles, 1);
        commandlist1.transition(swapchain->currentBackbuffer(), ResourceState_Present);
        commandlist1.end();

        CommandList* commandlists[] = { &commandlist0, &commandlist1 };
        frameProcessor->submitCommandLists(CommandQueueType_Graphics, commandlists, 2);
        device->processFrame(frameProcessor->endFrame());
    }

    frameProcessor->waitIdle();

    EXPECT_EQ(device->freeFrameProcess(frameProcessor), RecluseResult_Ok);
    EXPECT_EQ(device->freeSwapchain(swapchain), RecluseResult_Ok);
    EXPECT_EQ(adapter->freeDevice(device), RecluseResult_Ok);
    ASSERT_EQ(context->freeAdapter(adapter), RecluseResult_Ok);
    Context::free(context);
    Window::destroy(window);
    LogSystem::destroyLoggingSystem();
}