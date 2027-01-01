#include <Recluse/RenderApi/Context.hpp>
#include <Recluse/RenderApi/CommandList.hpp>
#include <Platform/Vulkan/VulkanDevice.hpp>
#include <Platform/Vulkan/VulkanContext.hpp>

#include <gtest/gtest.h>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

using namespace Recluse;
using namespace Recluse::RenderApi;

namespace {

const U32 raygen[] =
#include "AccelerationStructureTestRgen.inc"
;
const U32 miss[] =
#include "AccelerationStructureTestRmiss.inc"
;
const U32 closestHit[] =
#include "AccelerationStructureTestRchit.inc"
;

ShaderDescription shader(const U32* data, U32 size)
{
    ShaderDescription description = {};
    description.byteCode = reinterpret_cast<const char*>(data);
    description.byteCodeSizeBytes = size;
    description.entryPoint = "main";
    return description;
}

class VulkanAccelerationInputTest : public ::testing::Test
{
protected:
    bool initialize(bool rayTracing)
    {
        U32 layerCount = 0;
        if (vkEnumerateInstanceLayerProperties(&layerCount, nullptr) != VK_SUCCESS)
            return false;
        std::vector<VkLayerProperties> layers(layerCount);
        if (vkEnumerateInstanceLayerProperties(&layerCount, layers.data()) != VK_SUCCESS)
            return false;
        bool validationAvailable = false;
        for (const auto& layer : layers)
            if (std::strcmp(layer.layerName, "VK_LAYER_KHRONOS_validation") == 0)
                validationAvailable = true;
        if (!validationAvailable)
            return false;
        Context::Description contextDescription = {};
        contextDescription.applicationName = "AccelerationInputTest";
        contextDescription.engineName = "RecluseRenderApiTests";
        contextDescription.enableValidation = true;
        context = Context::create(Api::Vulkan, contextDescription);
        if (!context || !context->isValid())
            return false;
        instance = static_cast<Vulkan::VulkanContext*>(context)->getInstance();
        const auto createMessenger = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT"));
        destroyMessenger = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT"));
        if (!createMessenger || !destroyMessenger)
            return false;
        VkDebugUtilsMessengerCreateInfoEXT messengerInfo = {};
        messengerInfo.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
        messengerInfo.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        messengerInfo.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
            VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        messengerInfo.pUserData = this;
        messengerInfo.pfnUserCallback = [](VkDebugUtilsMessageSeverityFlagBitsEXT,
            VkDebugUtilsMessageTypeFlagsEXT, const VkDebugUtilsMessengerCallbackDataEXT* data, void* user) -> VkBool32 {
            auto* self = static_cast<VulkanAccelerationInputTest*>(user);
            std::lock_guard<std::mutex> lock(self->validationMutex);
            self->validationErrors.emplace_back(data->pMessage ? data->pMessage : "Unknown validation error");
            return VK_FALSE;
        };
        if (createMessenger(instance, &messengerInfo, nullptr, &messenger) != VK_SUCCESS)
            return false;
        const u32 count = context->enumerateAdapterInformation(nullptr, 0);
        if (!count)
            return false;
        std::vector<Adapter::Information> adapters(count);
        context->enumerateAdapterInformation(adapters.data(), count);
        adapter = context->createAdapter(adapters.front().index);
        if (!adapter)
            return false;
        CommandQueueType queue = CommandQueueType_Graphics;
        Device::Description description = {};
        description.enableRayTracing = rayTracing;
        description.queueTypes = &queue;
        description.queueTypeCount = 1;
        device = adapter->createDevice(description);
        return device != nullptr;
    }

    void TearDown() override
    {
        if (device) adapter->freeDevice(device);
        if (adapter) context->freeAdapter(adapter);
        if (messenger) destroyMessenger(instance, messenger, nullptr);
        if (context) Context::free(context);
        for (const auto& error : validationErrors)
            ADD_FAILURE() << error;
    }

    Context* context = nullptr;
    Adapter* adapter = nullptr;
    Device* device = nullptr;
    VkInstance instance = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
    PFN_vkDestroyDebugUtilsMessengerEXT destroyMessenger = nullptr;
    std::mutex validationMutex;
    std::vector<std::string> validationErrors;
};

TEST_F(VulkanAccelerationInputTest, RequiresRayTracingToBeEnabled)
{
    if (!initialize(false))
        GTEST_SKIP() << "A Vulkan device with validation is unavailable.";
    Resource::Description description = {};
    description.type = ResourceType_Buffer;
    description.memoryUsage = ResourceMemoryUsage_Dynamic;
    description.width = 4096;
    description.usage = ResourceUsage_AccelerationStructureBuildInput;
    EXPECT_EQ(device->createResource(description), nullptr);
    AccelerationStructureDescription top = {};
    top.type = AccelerationStructureType_TopLevel;
    top.maxInstanceCount = 1;
    EXPECT_EQ(device->createAccelerationStructure(top), nullptr);
    DescriptorTableLayout entry = {
        DescriptorType_ShaderResource, ResourceViewDimension_RayTraceAccelerationStructure, 0, 0, 1
    };
    EXPECT_FALSE(device->createDescriptorLayout(&entry, 1).isValid());
}

TEST_F(VulkanAccelerationInputTest, ShaderTablesUseAllocatorAndReleaseWithPipelines)
{
    if (!initialize(true))
        GTEST_SKIP() << "A Vulkan device with ray tracing and validation is unavailable.";

    DescriptorTableLayout entries[] = {
        {DescriptorType_ShaderResource, ResourceViewDimension_RayTraceAccelerationStructure, 0, 0, 1},
        {DescriptorType_UnorderedAccess, ResourceViewDimension_Buffer, 0, 0, 1}
    };
    DescriptorLayoutHandle layout = device->createDescriptorLayout(entries, 2);
    ASSERT_TRUE(layout.isValid());
    PipelineDescription description(PipelineType_RayTrace);
    description.allowCaching = false;
    description.layoutHandle = layout;
    description.info.raytrace.raygen = shader(raygen, sizeof(raygen));
    description.info.raytrace.miss = shader(miss, sizeof(miss));
    description.info.raytrace.closesthit = shader(closestHit, sizeof(closestHit));
    description.info.raytrace.maxRecursionDepth = 1;

    auto* native = static_cast<Vulkan::VulkanDevice*>(device);
    const auto before = native->getMemoryStatistics();
    Pipeline first = device->createPipeline(description);
    ASSERT_TRUE(first.isValid());
    Pipeline second = device->createPipeline(description);
    ASSERT_TRUE(second.isValid());
    const auto allocated = native->getMemoryStatistics();
    EXPECT_EQ(allocated.suballocationCount + allocated.dedicatedCount,
        before.suballocationCount + before.dedicatedCount + 2);

    EXPECT_EQ(device->freePipeline(first), RecluseResult_Ok);
    const auto afterFree = native->getMemoryStatistics();
    EXPECT_EQ(afterFree.suballocationCount + afterFree.dedicatedCount,
        before.suballocationCount + before.dedicatedCount + 1);
    // Leave the second pipeline alive to exercise device shutdown ordering under validation.
}

TEST_F(VulkanAccelerationInputTest, DeviceAddressesUseCompatibleMemoryForBothAllocationPaths)
{
    if (!initialize(true))
        GTEST_SKIP() << "A Vulkan device with ray tracing and validation is unavailable.";

    Resource::Description description = {};
    description.type = ResourceType_Buffer;
    description.memoryUsage = ResourceMemoryUsage_Dynamic;
    description.width = 4096;
    description.usage = ResourceUsage_VertexBuffer;
    Resource* ordinary = device->createResource(description);
    ASSERT_NE(ordinary, nullptr);
    description.usage = static_cast<ResourceUsage>(ResourceUsage_VertexBuffer | ResourceUsage_AccelerationStructureBuildInput);
    U32 initialData[] = {1, 2, 3, 4};
    Resource* small = device->createResource(description, initialData, sizeof(initialData));
    ASSERT_NE(small, nullptr);
    void* mapped = small->map({0, sizeof(initialData)});
    ASSERT_NE(mapped, nullptr);
    EXPECT_EQ(std::memcmp(mapped, initialData, sizeof(initialData)), 0);
    EXPECT_EQ(small->unmap(mapped, {0, sizeof(initialData)}), RecluseResult_Ok);
    Resource* secondSmall = device->createResource(description);
    ASSERT_NE(secondSmall, nullptr);
    description.width = 40u * 1024u * 1024u;
    Resource* large = device->createResource(description);
    ASSERT_NE(large, nullptr);

    auto* nativeDevice = static_cast<Vulkan::VulkanDevice*>(device);
    auto* ordinaryBuffer = static_cast<Vulkan::VulkanResource*>(ordinary);
    auto* smallBuffer = static_cast<Vulkan::VulkanResource*>(small);
    auto* secondSmallBuffer = static_cast<Vulkan::VulkanResource*>(secondSmall);
    auto* largeBuffer = static_cast<Vulkan::VulkanResource*>(large);
    EXPECT_NE(ordinaryBuffer->getMemory().memory, smallBuffer->getMemory().memory);
    EXPECT_TRUE(largeBuffer->getMemory().isDedicated());
    const auto getAddress = reinterpret_cast<PFN_vkGetBufferDeviceAddressKHR>(
        vkGetDeviceProcAddr(nativeDevice->get(), "vkGetBufferDeviceAddressKHR"));
    ASSERT_NE(getAddress, nullptr);
    if (!smallBuffer->getMemory().isDedicated() && !secondSmallBuffer->getMemory().isDedicated())
    {
        EXPECT_EQ(smallBuffer->getMemory().memory, secondSmallBuffer->getMemory().memory);
        EXPECT_NE(smallBuffer->getMemory().offsetBytes, secondSmallBuffer->getMemory().offsetBytes);
    }
    for (auto* buffer : {smallBuffer, secondSmallBuffer, largeBuffer})
    {
        VkBufferDeviceAddressInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
        info.buffer = buffer->getAs<VkBuffer>();
        EXPECT_NE(getAddress(nativeDevice->get(), &info), 0u);
    }

    EXPECT_EQ(device->freeResource(large), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(secondSmall), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(small), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(ordinary), RecluseResult_Ok);
}

TEST_F(VulkanAccelerationInputTest, CreatesAndReleasesAccelerationStructureStorage)
{
    if (!initialize(true))
        GTEST_SKIP() << "A Vulkan device with ray tracing and validation is unavailable.";

    AccelerationStructureTriangles geometry = {};
    geometry.vertexCount = 3;
    geometry.vertexStrideBytes = 12;
    AccelerationStructureDescription bottom = {};
    bottom.flags = AccelerationStructureBuildFlags_AllowUpdate;
    bottom.geometries = &geometry;
    bottom.geometryCount = 1;
    AccelerationStructure* blas = device->createAccelerationStructure(bottom);
    ASSERT_NE(blas, nullptr);
    auto* nativeBlas = static_cast<Vulkan::VulkanAccelerationStructure*>(blas);
    EXPECT_NE(nativeBlas->handle, VK_NULL_HANDLE);
    EXPECT_NE(nativeBlas->address, 0u);
    EXPECT_GT(nativeBlas->buildScratchSize, 0u);
    EXPECT_EQ(blas->asView(), 0u);

    AccelerationStructureDescription top = {};
    top.type = AccelerationStructureType_TopLevel;
    top.flags = AccelerationStructureBuildFlags_AllowUpdate;
    top.maxInstanceCount = 2;
    AccelerationStructure* tlas = device->createAccelerationStructure(top);
    ASSERT_NE(tlas, nullptr);
    auto* nativeTlas = static_cast<Vulkan::VulkanAccelerationStructure*>(tlas);
    EXPECT_NE(nativeTlas->handle, VK_NULL_HANDLE);
    EXPECT_NE(nativeTlas->address, 0u);
    EXPECT_GT(nativeTlas->buildScratchSize, 0u);
    const ResourceView view = tlas->asView();
    ASSERT_NE(view, 0u);
    DescriptorTableLayout entry = {
        DescriptorType_ShaderResource, ResourceViewDimension_RayTraceAccelerationStructure, 0, 0, 1
    };
    DescriptorLayoutHandle layout = device->createDescriptorLayout(&entry, 1);
    ASSERT_TRUE(layout.isValid());
    entry.type = DescriptorType_UnorderedAccess;
    EXPECT_FALSE(device->createDescriptorLayout(&entry, 1).isValid());
    PersistentResourceTable table = device->createPersistentResourceTable(layout, &view, 1);
    ASSERT_TRUE(table.isValid());
    EXPECT_EQ(device->freeAccelerationStructure(tlas), RecluseResult_Failed);
    EXPECT_EQ(device->freePersistentResourceTable(table), RecluseResult_Ok);
    EXPECT_EQ(device->freeDescriptorLayout(layout), RecluseResult_Ok);
    EXPECT_EQ(device->freeAccelerationStructure(tlas), RecluseResult_Ok);
    EXPECT_EQ(device->freeAccelerationStructure(blas), RecluseResult_Ok);
}

TEST_F(VulkanAccelerationInputTest, RejectsInvalidAccelerationStructureDescriptions)
{
    if (!initialize(true))
        GTEST_SKIP() << "A Vulkan device with ray tracing and validation is unavailable.";
    AccelerationStructureTriangles geometry = {};
    geometry.vertexCount = 3;
    geometry.vertexStrideBytes = 12;
    AccelerationStructureDescription description = {};
    EXPECT_EQ(device->createAccelerationStructure(description), nullptr);
    description.geometryCount = 1;
    description.geometries = &geometry;
    geometry.vertexCount = 4;
    EXPECT_EQ(device->createAccelerationStructure(description), nullptr);
    geometry.vertexCount = 3;
    geometry.vertexStrideBytes = 8;
    EXPECT_EQ(device->createAccelerationStructure(description), nullptr);
    geometry.vertexStrideBytes = 12;
    description.flags = AccelerationStructureBuildFlags_PreferFastBuild |
        AccelerationStructureBuildFlags_PreferFastTrace;
    EXPECT_EQ(device->createAccelerationStructure(description), nullptr);
    description = {};
    description.type = AccelerationStructureType_TopLevel;
    EXPECT_EQ(device->createAccelerationStructure(description), nullptr);
}

TEST_F(VulkanAccelerationInputTest, BuildsBindsAndUpdatesTriangleScene)
{
    if (!initialize(true))
        GTEST_SKIP() << "A Vulkan device with ray tracing and validation is unavailable.";

    float vertices[] = {-0.6f, -0.6f, 0, 0.6f, -0.6f, 0, 0, 0.6f, 0};
    Resource::Description vertexDescription = {};
    vertexDescription.type = ResourceType_Buffer;
    vertexDescription.width = sizeof(vertices);
    vertexDescription.memoryUsage = ResourceMemoryUsage_Dynamic;
    vertexDescription.usage = ResourceUsage_AccelerationStructureBuildInput;
    Resource* vertexBuffer = device->createResource(vertexDescription, vertices, sizeof(vertices));
    ASSERT_NE(vertexBuffer, nullptr);
    U16 indices[] = {0, 1, 2};
    Resource::Description indexDescription = vertexDescription;
    indexDescription.width = sizeof(indices);
    Resource* indexBuffer = device->createResource(indexDescription, indices, sizeof(indices));
    ASSERT_NE(indexBuffer, nullptr);
    Resource::Description resultDescription = {};
    resultDescription.type = ResourceType_Buffer;
    resultDescription.width = 3 * sizeof(U32);
    resultDescription.memoryUsage = ResourceMemoryUsage_Readback;
    resultDescription.usage = ResourceUsage_UnorderedAccess;
    Resource* result = device->createResource(resultDescription);
    ASSERT_NE(result, nullptr);

    AccelerationStructureTriangles geometry = {};
    geometry.vertices = vertexBuffer;
    geometry.vertexCount = 3;
    geometry.vertexStrideBytes = 12;
    geometry.flags = AccelerationStructureGeometryFlags_Opaque;
    AccelerationStructureTriangles indexedGeometry = geometry;
    indexedGeometry.indices = indexBuffer;
    indexedGeometry.indexCount = 3;
    indexedGeometry.indexType = IndexType_Unsigned16;
    AccelerationStructureDescription bottom = {};
    bottom.flags = AccelerationStructureBuildFlags_AllowUpdate;
    bottom.geometries = &indexedGeometry;
    bottom.geometryCount = 1;
    AccelerationStructure* blas = device->createAccelerationStructure(bottom);
    ASSERT_NE(blas, nullptr);
    bottom.geometries = &geometry;
    AccelerationStructure* nonIndexedBlas = device->createAccelerationStructure(bottom);
    ASSERT_NE(nonIndexedBlas, nullptr);
    AccelerationStructureDescription top = {};
    top.type = AccelerationStructureType_TopLevel;
    top.flags = AccelerationStructureBuildFlags_AllowUpdate;
    top.maxInstanceCount = 2;
    AccelerationStructure* tlas = device->createAccelerationStructure(top);
    ASSERT_NE(tlas, nullptr);
    AccelerationStructureInstance instances[2] = {};
    for (U32 i = 0; i < 2; ++i)
    {
        instances[i].bottomLevel = i == 0 ? blas : nonIndexedBlas;
        instances[i].transform[0][0] = 1;
        instances[i].transform[1][1] = 1;
        instances[i].transform[2][2] = 1;
        instances[i].transform[0][3] = i == 0 ? -2.0f : 2.0f;
        instances[i].instanceId = i == 0 ? 11 : 22;
        instances[i].flags = AccelerationStructureInstanceFlags_DisableTriangleCulling;
    }

    DescriptorTableLayout entries[] = {
        {DescriptorType_ShaderResource, ResourceViewDimension_RayTraceAccelerationStructure, 0, 0, 1},
        {DescriptorType_UnorderedAccess, ResourceViewDimension_Buffer, 0, 0, 1}
    };
    DescriptorLayoutHandle layout = device->createDescriptorLayout(entries, 2);
    ASSERT_TRUE(layout.isValid());
    PipelineDescription pipelineDescription(PipelineType_RayTrace);
    pipelineDescription.allowCaching = false;
    pipelineDescription.layoutHandle = layout;
    pipelineDescription.info.raytrace.raygen = shader(raygen, sizeof(raygen));
    pipelineDescription.info.raytrace.miss = shader(miss, sizeof(miss));
    pipelineDescription.info.raytrace.closesthit = shader(closestHit, sizeof(closestHit));
    pipelineDescription.info.raytrace.maxRecursionDepth = 1;
    Pipeline pipeline = device->createPipeline(pipelineDescription);
    ASSERT_TRUE(pipeline.isValid());
    ResourceViewDescription outputDescription = {};
    outputDescription.type = ResourceViewType_UnorderedAccess;
    outputDescription.dimension = ResourceViewDimension_Buffer;
    outputDescription.format = ResourceFormat_R32_Uint;
    outputDescription.buffer.numElements = 3;
    ResourceView views[] = {tlas->asView(), result->asView(outputDescription)};
    ASSERT_NE(views[0], 0u);
    ASSERT_NE(views[1], 0u);
    PersistentResourceTable table = device->createPersistentResourceTable(layout, views, 2);
    ASSERT_TRUE(table.isValid());
    FrameProcess::Description frameDescription = {};
    frameDescription.maxFramesInFlight = 2;
    frameDescription.numCommandListJobThreads = 1;
    FrameProcess* process = device->createFrameProcess(frameDescription);
    ASSERT_NE(process, nullptr);
    memory_arena arena(R_MB(48));
    CommandList staticList(arena);
    CommandList list(arena);
    CommandList unbuiltList(arena);
    CommandList* lists[] = {nullptr};
    unbuiltList.begin();
    unbuiltList.bindPipeline(pipeline);
    unbuiltList.bindResourceTable(table);
    unbuiltList.dispatchRays(3, 1, 1);
    unbuiltList.end();
    lists[0] = &unbuiltList;
    process->beginFrame({});
    EXPECT_EQ(process->submitCommandLists(CommandQueueType_Graphics, lists, 1), RecluseResult_Failed);
    ASSERT_EQ(device->processFrame(process->endFrame()), RecluseResult_Ok);
    const U32 expected[3][3] = {{11, 0, 22}, {0, 11, 22}, {0, 0, 0}};
    for (U32 pass = 0; pass < 3; ++pass)
    {
        if (pass > 1)
            list.reset();
        CommandList& current = pass == 0 ? staticList : list;
        lists[0] = &current;
        if (pass == 1)
            instances[0].transform[0][3] = 0;
        if (pass == 2)
        {
            for (U32 i = 0; i < 3; ++i)
                vertices[i * 3] += 5.0f;
            void* mapped = vertexBuffer->map({0, sizeof(vertices)});
            ASSERT_NE(mapped, nullptr);
            std::memcpy(mapped, vertices, sizeof(vertices));
            ASSERT_EQ(vertexBuffer->unmap(mapped, {0, sizeof(vertices)}), RecluseResult_Ok);
        }
        current.begin({CommandType_Primary, pass == 0 ? Instance_Static : Instance_Dynamic});
        if (pass != 1)
        {
            ASSERT_EQ(current.buildBottomLevelAccelerationStructure(blas, &indexedGeometry, 1, pass != 0), RecluseResult_Ok);
            ASSERT_EQ(current.buildBottomLevelAccelerationStructure(nonIndexedBlas, &geometry, 1, pass != 0), RecluseResult_Ok);
        }
        ASSERT_EQ(current.buildTopLevelAccelerationStructure(tlas, instances, 2, pass != 0), RecluseResult_Ok);
        current.bindPipeline(pipeline);
        if (pass == 1)
            current.bindResourceTable(table);
        else
            current.bindResourceTable(views, sizeof(views));
        current.dispatchRays(3, 1, 1);
        current.end();
        process->beginFrame({});
        ASSERT_EQ(process->submitCommandLists(CommandQueueType_Graphics, lists, 1), RecluseResult_Ok);
        EXPECT_EQ(device->freeAccelerationStructure(blas), RecluseResult_Failed);
        ASSERT_EQ(device->processFrame(process->endFrame()), RecluseResult_Ok);
        if (pass == 0)
        {
            auto* native = static_cast<Vulkan::VulkanDevice*>(device);
            const auto first = native->getMemoryStatistics();
            process->beginFrame({});
            ASSERT_EQ(process->submitCommandLists(CommandQueueType_Graphics, lists, 1), RecluseResult_Ok);
            const auto second = native->getMemoryStatistics();
            EXPECT_GE(second.suballocationCount + second.dedicatedCount,
                first.suballocationCount + first.dedicatedCount + 4);
            ASSERT_EQ(device->processFrame(process->endFrame()), RecluseResult_Ok);
        }
        ASSERT_EQ(process->waitIdle(), RecluseResult_Ok);
        void* mapped = result->map({0, resultDescription.width});
        ASSERT_NE(mapped, nullptr);
        const auto* output = static_cast<const U32*>(mapped);
        for (U32 i = 0; i < 3; ++i)
            EXPECT_EQ(output[i], expected[pass][i]) << "pass " << pass << " ray " << i;
        ASSERT_EQ(result->unmap(mapped, {0, resultDescription.width}), RecluseResult_Ok);
    }
    EXPECT_EQ(device->freeFrameProcess(process), RecluseResult_Ok);
    EXPECT_EQ(device->freePersistentResourceTable(table), RecluseResult_Ok);
    EXPECT_EQ(device->freePipeline(pipeline), RecluseResult_Ok);
    EXPECT_EQ(device->freeDescriptorLayout(layout), RecluseResult_Ok);
    EXPECT_EQ(device->freeAccelerationStructure(tlas), RecluseResult_Ok);
    EXPECT_EQ(device->freeAccelerationStructure(nonIndexedBlas), RecluseResult_Ok);
    EXPECT_EQ(device->freeAccelerationStructure(blas), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(result), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(vertexBuffer), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(indexBuffer), RecluseResult_Ok);
}

TEST_F(VulkanAccelerationInputTest, RejectsInvalidBuildsAndUpdates)
{
    if (!initialize(true))
        GTEST_SKIP() << "A Vulkan device with ray tracing and validation is unavailable.";
    float vertices[18] = {};
    Resource::Description resourceDescription = {};
    resourceDescription.type = ResourceType_Buffer;
    resourceDescription.width = sizeof(vertices);
    resourceDescription.memoryUsage = ResourceMemoryUsage_Dynamic;
    resourceDescription.usage = ResourceUsage_AccelerationStructureBuildInput;
    Resource* vertexBuffer = device->createResource(resourceDescription, vertices, sizeof(vertices));
    ASSERT_NE(vertexBuffer, nullptr);
    AccelerationStructureTriangles geometry = {};
    geometry.vertices = vertexBuffer;
    geometry.vertexCount = 6;
    geometry.vertexStrideBytes = 12;
    AccelerationStructureDescription bottom = {};
    bottom.flags = AccelerationStructureBuildFlags_AllowUpdate;
    bottom.geometries = &geometry;
    bottom.geometryCount = 1;
    AccelerationStructure* blas = device->createAccelerationStructure(bottom);
    ASSERT_NE(blas, nullptr);
    AccelerationStructureDescription top = {};
    top.type = AccelerationStructureType_TopLevel;
    top.maxInstanceCount = 1;
    AccelerationStructure* tlas = device->createAccelerationStructure(top);
    ASSERT_NE(tlas, nullptr);
    AccelerationStructureInstance instance = {};
    instance.bottomLevel = blas;
    instance.transform[0][0] = instance.transform[1][1] = instance.transform[2][2] = 1;

    FrameProcess::Description frameDescription = {};
    frameDescription.maxFramesInFlight = 1;
    frameDescription.numCommandListJobThreads = 1;
    FrameProcess* process = device->createFrameProcess(frameDescription);
    ASSERT_NE(process, nullptr);
    memory_arena arena(R_MB(16));
    CommandList list(arena);
    CommandList* lists[] = {&list};
    for (U32 mode = 0; mode < 4; ++mode)
    {
        if (mode) list.reset();
        list.begin();
        if (mode == 0)
            ASSERT_EQ(list.buildBottomLevelAccelerationStructure(blas, &geometry, 1, true), RecluseResult_Ok);
        else if (mode == 1)
            ASSERT_EQ(list.buildTopLevelAccelerationStructure(tlas, &instance, 1), RecluseResult_Ok);
        else if (mode == 2)
        {
            AccelerationStructureTriangles invalid = geometry;
            invalid.vertexOffsetBytes = 4;
            ASSERT_EQ(list.buildBottomLevelAccelerationStructure(blas, &invalid, 1), RecluseResult_Ok);
        }
        else
        {
            ASSERT_EQ(list.buildBottomLevelAccelerationStructure(blas, &geometry, 1), RecluseResult_Ok);
            AccelerationStructureInstance invalid = instance;
            invalid.mask = 0x100;
            ASSERT_EQ(list.buildTopLevelAccelerationStructure(tlas, &invalid, 1), RecluseResult_Ok);
        }
        list.end();
        process->beginFrame({});
        EXPECT_EQ(process->submitCommandLists(CommandQueueType_Graphics, lists, 1), RecluseResult_Failed) << mode;
        EXPECT_EQ(device->processFrame(process->endFrame()), RecluseResult_Ok);
    }
    list.reset();
    list.begin();
    ASSERT_EQ(list.buildBottomLevelAccelerationStructure(blas, &geometry, 1, true), RecluseResult_Ok);
    list.end();
    process->beginFrame({});
    EXPECT_EQ(process->submitCommandLists(CommandQueueType_Graphics, lists, 1), RecluseResult_Failed)
        << "A failed list must not mark its partially encoded BLAS as built.";
    EXPECT_EQ(device->processFrame(process->endFrame()), RecluseResult_Ok);

    list.reset();
    list.begin();
    ASSERT_EQ(list.buildBottomLevelAccelerationStructure(blas, &geometry, 1), RecluseResult_Ok);
    list.end();
    process->beginFrame({});
    ASSERT_EQ(process->submitCommandLists(CommandQueueType_Graphics, lists, 1), RecluseResult_Ok);
    ASSERT_EQ(device->processFrame(process->endFrame()), RecluseResult_Ok);
    ASSERT_EQ(process->waitIdle(), RecluseResult_Ok);
    list.reset();
    list.begin();
    AccelerationStructureTriangles changed = geometry;
    changed.vertexCount = 3;
    ASSERT_EQ(list.buildBottomLevelAccelerationStructure(blas, &changed, 1, true), RecluseResult_Ok);
    list.end();
    process->beginFrame({});
    EXPECT_EQ(process->submitCommandLists(CommandQueueType_Graphics, lists, 1), RecluseResult_Failed);
    EXPECT_EQ(device->processFrame(process->endFrame()), RecluseResult_Ok);
    EXPECT_EQ(device->freeFrameProcess(process), RecluseResult_Ok);
    EXPECT_EQ(device->freeAccelerationStructure(tlas), RecluseResult_Ok);
    EXPECT_EQ(device->freeAccelerationStructure(blas), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(vertexBuffer), RecluseResult_Ok);
}

TEST_F(VulkanAccelerationInputTest, BuildsWith32BitIndices)
{
    if (!initialize(true))
        GTEST_SKIP() << "A Vulkan device with ray tracing and validation is unavailable.";
    float vertices[] = {-1, -1, 0, 1, -1, 0, 0, 1, 0};
    U32 indices[] = {0, 1, 2};
    Resource::Description description = {};
    description.type = ResourceType_Buffer;
    description.memoryUsage = ResourceMemoryUsage_Dynamic;
    description.usage = ResourceUsage_AccelerationStructureBuildInput;
    description.width = sizeof(vertices);
    Resource* vertexBuffer = device->createResource(description, vertices, sizeof(vertices));
    ASSERT_NE(vertexBuffer, nullptr);
    description.width = sizeof(indices);
    Resource* indexBuffer = device->createResource(description, indices, sizeof(indices));
    ASSERT_NE(indexBuffer, nullptr);
    AccelerationStructureTriangles geometry = {};
    geometry.vertices = vertexBuffer;
    geometry.vertexCount = 3;
    geometry.vertexStrideBytes = 12;
    geometry.indices = indexBuffer;
    geometry.indexCount = 3;
    geometry.indexType = IndexType_Unsigned32;
    AccelerationStructureDescription bottom = {};
    bottom.geometries = &geometry;
    bottom.geometryCount = 1;
    AccelerationStructure* blas = device->createAccelerationStructure(bottom);
    ASSERT_NE(blas, nullptr);
    FrameProcess::Description frameDescription = {};
    frameDescription.maxFramesInFlight = 1;
    frameDescription.numCommandListJobThreads = 1;
    FrameProcess* process = device->createFrameProcess(frameDescription);
    ASSERT_NE(process, nullptr);
    memory_arena arena(R_MB(16));
    CommandList list(arena);
    list.begin();
    ASSERT_EQ(list.buildBottomLevelAccelerationStructure(blas, &geometry, 1), RecluseResult_Ok);
    list.end();
    CommandList* lists[] = {&list};
    process->beginFrame({});
    ASSERT_EQ(process->submitCommandLists(CommandQueueType_Graphics, lists, 1), RecluseResult_Ok);
    ASSERT_EQ(device->processFrame(process->endFrame()), RecluseResult_Ok);
    ASSERT_EQ(process->waitIdle(), RecluseResult_Ok);
    EXPECT_EQ(device->freeFrameProcess(process), RecluseResult_Ok);
    EXPECT_EQ(device->freeAccelerationStructure(blas), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(indexBuffer), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(vertexBuffer), RecluseResult_Ok);
}

} // namespace
