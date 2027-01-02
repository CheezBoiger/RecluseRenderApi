#include <Recluse/RenderApi/Context.hpp>
#include <Recluse/RenderApi/Adapter.hpp>
#include <Recluse/RenderApi/Resource.hpp>

#include <Recluse/System/Window.hpp>
#include <Recluse/System/Input.hpp>
#include <Recluse/Logger.hpp>
#include <Recluse/Time.hpp>

#include <Platform/Vulkan/VulkanDevice.hpp>
#include <Platform/Vulkan/VulkanFrameProcess.hpp>
#include <Platform/Vulkan/VulkanAdapter.hpp>
#include <Platform/Vulkan/VulkanContext.hpp>

#include <gtest/gtest.h>
#include <memory>
#include <chrono>
#include <cmath>
#include <cstring>
#include <thread>
#include <algorithm>
#include <array>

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
const uint32_t rotatingBoxTaskShader[] =
#include "RotatingBoxTask.inc"
;
const uint32_t rotatingBoxMeshShader[] =
#include "RotatingBoxMesh.inc"
;
const uint32_t rotatingRayBoxShader[] =
#include "RotatingRayBoxRgen.inc"
;
const uint32_t raySceneRaygenShader[] =
#include "RaySceneRgen.inc"
;
const uint32_t raySceneMissShader[] =
#include "RaySceneRmiss.inc"
;
const uint32_t raySceneClosestHitShader[] =
#include "RaySceneRchit.inc"
;
const uint32_t rayBoxPresentShader[] =
#include "RayBoxPresentFrag.inc"
;
const uint32_t rayBoxReadbackShader[] =
#include "RayBoxReadback.inc"
;
const uint32_t checkerboardPhongVertexShader[] =
#include "CheckerboardPhongVert.inc"
;
const uint32_t checkerboardPhongFragmentShader[] =
#include "CheckerboardPhongFrag.inc"
;
const uint32_t staticBundleSceneVertexShader[] =
#include "StaticBundleSceneVert.inc"
;
const uint32_t staticBundleShadowVertexShader[] =
#include "StaticBundleShadowVert.inc"
;
const uint32_t staticBundleSceneFragmentShader[] =
#include "StaticBundleSceneFrag.inc"
;
const uint32_t mandelbrotShader[] =
#include "MandelbrotComp.inc"
;
const uint32_t refractionRaygenShader[] =
#include "RefractionSceneRgen.inc"
;
const uint32_t refractionClosestHitShader[] =
#include "RefractionSceneRchit.inc"
;
const uint32_t environmentMapVertexShader[] =
#include "EnvironmentMapVert.inc"
;
const uint32_t environmentMapFragmentShader[] =
#include "EnvironmentMapFrag.inc"
;
const uint32_t environmentSkyFragmentShader[] =
#include "EnvironmentSkyFrag.inc"
;

// Matches the View constant block in Mandelbrot.comp.
struct MandelbrotView
{
    float center[2];
    float halfHeight;
    int32_t maxIterations;
};

// depth 0 shows the whole set; depth 1 is magnified 5000x, which is about the limit of float precision.
MandelbrotView mandelbrotViewAt(float depth)
{
    const float start[2] = { -0.6f, 0.0f };
    const float target[2] = { -0.743643887f, 0.131825904f };
    const float scale = std::pow(5000.0f, -depth);
    MandelbrotView view = {};
    // Scaling the center offset with the view keeps the target at a fixed screen position.
    view.center[0] = target[0] + (start[0] - target[0]) * scale;
    view.center[1] = target[1] + (start[1] - target[1]) * scale;
    view.halfHeight = 1.25f * scale;
    view.maxIterations = 200 + static_cast<int32_t>(800.0f * depth);
    return view;
}

// CPU reference for Mandelbrot.comp.
std::array<uint8_t, 3> mandelbrotReference(const MandelbrotView& view, U32 x, U32 y, U32 width, U32 height)
{
    const float spacing = 2.0f * view.halfHeight / float(height);
    const float cx = view.center[0] + (float(x) + 0.5f - 0.5f * float(width)) * spacing;
    const float cy = view.center[1] + (0.5f * float(height) - float(y) - 0.5f) * spacing;
    float zx = 0.0f, zy = 0.0f;
    int32_t iteration = 0;
    while (iteration < view.maxIterations && zx * zx + zy * zy <= 65536.0f)
    {
        const float next = zx * zx - zy * zy + cx;
        zy = 2.0f * zx * zy + cy;
        zx = next;
        ++iteration;
    }
    std::array<uint8_t, 3> color = {};
    const float lengthSquared = zx * zx + zy * zy;
    if (lengthSquared > 65536.0f)
    {
        const float smoothIteration = float(iteration) + 1.0f - std::log2(0.5f * std::log2(lengthSquared));
        const float phase[3] = { 0.0f, 0.6f, 1.0f };
        for (U32 channel = 0; channel < 3; ++channel)
            color[channel] = static_cast<uint8_t>(std::lround(255.0f * (0.5f + 0.5f * std::cos(3.0f + 0.15f * smoothIteration + phase[channel]))));
    }
    return color;
}

// Fraction of sampled RGBA8 pixels which agree with the CPU reference.
float mandelbrotMatchingFraction(const std::vector<uint8_t>& pixels, const MandelbrotView& view, U32 width, U32 height)
{
    U32 samples = 0, matches = 0;
    for (U32 y = 0; y < height; y += 4)
        for (U32 x = 0; x < width; x += 4)
        {
            const auto expected = mandelbrotReference(view, x, y, width, height);
            const uint8_t* pixel = &pixels[(y * width + x) * 4];
            bool match = true;
            for (U32 channel = 0; channel < 3; ++channel)
                match = match && std::abs(int(pixel[channel]) - int(expected[channel])) <= 8;
            matches += match;
            ++samples;
        }
    return float(matches) / float(samples);
}

Resource::Description copyBufferDescription(U32 width, ResourceMemoryUsage memoryUsage)
{
    Resource::Description description = {};
    description.type = ResourceType_Buffer;
    description.width = width;
    description.memoryUsage = memoryUsage;
    return description;
}

std::vector<uint8_t> readBack(Resource* resource, U32 sizeBytes)
{
    std::vector<uint8_t> result;
    uint8_t* mapped = static_cast<uint8_t*>(resource->map({ 0, sizeBytes }));
    if (mapped)
    {
        result.assign(mapped, mapped + sizeBytes);
        resource->unmap(mapped, { 0, 0 });
    }
    return result;
}

struct PhongVertex { float position[3]; float normal[3]; float uv[2]; };

struct Mesh
{
    U32 indexCount;
    U32 firstIndex;
    U32 vertexOffset;
};

// Appends a (columns x rows) quad grid, whose vertices come from evaluate(u, v) with u, v in [0, 1].
template<typename Evaluate>
void appendGrid(std::vector<PhongVertex>& vertices, std::vector<U16>& indices, Mesh& mesh,
    U32 columns, U32 rows, Evaluate evaluate)
{
    const U32 first = static_cast<U32>(vertices.size()) - mesh.vertexOffset;
    for (U32 row = 0; row <= rows; ++row)
        for (U32 column = 0; column <= columns; ++column)
            vertices.push_back(evaluate(float(column) / columns, float(row) / rows));
    for (U32 row = 0; row < rows; ++row)
        for (U32 column = 0; column < columns; ++column)
        {
            const U32 a = first + row * (columns + 1) + column;
            const U32 b = a + columns + 1;
            for (U32 index : { a, a + 1, b, b, a + 1, b + 1 })
                indices.push_back(static_cast<U16>(index));
            mesh.indexCount += 6;
        }
}

Mesh beginMesh(const std::vector<PhongVertex>& vertices, const std::vector<U16>& indices)
{
    return { 0, static_cast<U32>(indices.size()), static_cast<U32>(vertices.size()) };
}

Mesh appendBox(std::vector<PhongVertex>& vertices, std::vector<U16>& indices, float halfSize)
{
    Mesh mesh = beginMesh(vertices, indices);
    for (U32 face = 0; face < 6; ++face)
    {
        const U32 axis = face / 2;
        const float sign = face % 2 ? 1.0f : -1.0f;
        appendGrid(vertices, indices, mesh, 1, 1, [&](float u, float v)
            {
                PhongVertex vertex = {};
                vertex.position[axis] = sign * halfSize;
                vertex.position[(axis + 1) % 3] = (2.0f * u - 1.0f) * halfSize;
                vertex.position[(axis + 2) % 3] = (2.0f * v - 1.0f) * halfSize;
                vertex.normal[axis] = sign;
                vertex.uv[0] = u;
                vertex.uv[1] = v;
                return vertex;
            });
    }
    return mesh;
}

Mesh appendSphere(std::vector<PhongVertex>& vertices, std::vector<U16>& indices, float radius)
{
    constexpr float kPi = 3.14159265f;
    Mesh mesh = beginMesh(vertices, indices);
    appendGrid(vertices, indices, mesh, 48, 24, [&](float u, float v)
        {
            const float theta = 2.0f * kPi * u, phi = kPi * v;
            const float n[] = { std::sin(phi) * std::cos(theta), std::cos(phi), std::sin(phi) * std::sin(theta) };
            // Twice as many repeats around as from pole to pole keeps the squares square.
            return PhongVertex { { radius * n[0], radius * n[1], radius * n[2] }, { n[0], n[1], n[2] }, { 2.0f * u, v } };
        });
    return mesh;
}

Mesh appendTorus(std::vector<PhongVertex>& vertices, std::vector<U16>& indices, float majorRadius, float minorRadius)
{
    constexpr float kPi = 3.14159265f;
    Mesh mesh = beginMesh(vertices, indices);
    appendGrid(vertices, indices, mesh, 64, 24, [&](float u, float v)
        {
            const float theta = 2.0f * kPi * u, phi = 2.0f * kPi * v;
            const float n[] = { std::cos(phi) * std::cos(theta), std::sin(phi), std::cos(phi) * std::sin(theta) };
            const float ring = majorRadius + minorRadius * std::cos(phi);
            return PhongVertex { { ring * std::cos(theta), minorRadius * std::sin(phi), ring * std::sin(theta) },
                { n[0], n[1], n[2] }, { 4.0f * u, v } };
        });
    return mesh;
}

constexpr float kTorusMajorRadius = 1.2f; // Also in RefractionScene.rchit.
constexpr float kTorusMinorRadius = 0.45f;
constexpr float kPlaneHalfSize = 8.0f;

// meshes[0] is the floor plane and meshes[1] the torus.
void appendPlaneAndTorus(std::vector<PhongVertex>& vertices, std::vector<U16>& indices, Mesh (&meshes)[2])
{
    meshes[0] = beginMesh(vertices, indices);
    appendGrid(vertices, indices, meshes[0], 1, 1, [](float u, float v) {
        return PhongVertex { { (u * 2 - 1) * kPlaneHalfSize, 0, (v * 2 - 1) * kPlaneHalfSize }, { 0, 1, 0 }, { u, v } };
    });
    meshes[1] = appendTorus(vertices, indices, kTorusMajorRadius, kTorusMinorRadius);
}

// Object-to-world transform of a torus which spins and tumbles above the plane.
void torusTransform(float time, float (&transform)[3][4])
{
    const float spin = 0.8f * time, tilt = -0.9f + 0.4f * std::sin(0.9f * time);
    const float cs = std::cos(spin), ss = std::sin(spin), ct = std::cos(tilt), st = std::sin(tilt);
    const float result[3][4] = {
        { cs, ss * st, ss * ct, 0 },
        { 0, ct, -st, 1.8f + 0.12f * std::sin(1.5f * time) },
        { -ss, cs * st, cs * ct, 0 }
    };
    std::memcpy(transform, result, sizeof(result));
}

struct Float3 { float x, y, z; };
Float3 operator+(Float3 a, Float3 b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
Float3 operator-(Float3 a, Float3 b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
Float3 operator*(Float3 a, float s) { return { a.x * s, a.y * s, a.z * s }; }
float dot(Float3 a, Float3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Float3 normalize(Float3 a) { return a * (1.0f / std::sqrt(dot(a, a))); }

constexpr U32 kEnvironmentFaceSize = 128;

// Each cube face (+X, -X, +Y, -Y, +Z, -Z) is a checkerboard with its own color.
std::array<uint8_t, 3> environmentColor(U32 face, float s, float t)
{
    const uint8_t base[6][3] = {
        { 230, 60, 50 }, { 40, 200, 210 }, { 70, 120, 240 }, { 150, 100, 50 }, { 60, 200, 70 }, { 220, 80, 200 }
    };
    const bool dark = (static_cast<int>(s * 8) + static_cast<int>(t * 8)) & 1;
    std::array<uint8_t, 3> color = {};
    for (U32 channel = 0; channel < 3; ++channel)
        color[channel] = dark ? base[face][channel] / 2 : base[face][channel];
    return color;
}

// CPU reference for a cube map lookup, following the Vulkan face selection rules.
std::array<uint8_t, 3> sampleEnvironment(Float3 d, U32* selectedFace = nullptr)
{
    const float ax = std::fabs(d.x), ay = std::fabs(d.y), az = std::fabs(d.z);
    U32 face;
    float sc, tc, major;
    if (ax >= ay && ax >= az)
    {
        face = d.x > 0 ? 0 : 1; major = ax; sc = d.x > 0 ? -d.z : d.z; tc = -d.y;
    }
    else if (ay >= az)
    {
        face = d.y > 0 ? 2 : 3; major = ay; sc = d.x; tc = d.y > 0 ? d.z : -d.z;
    }
    else
    {
        face = d.z > 0 ? 4 : 5; major = az; sc = d.z > 0 ? d.x : -d.x; tc = -d.y;
    }
    if (selectedFace)
        *selectedFace = face;
    return environmentColor(face, 0.5f * (sc / major + 1.0f), 0.5f * (tc / major + 1.0f));
}

// Sphere traces a ray against the torus, both in object space.
bool intersectTorus(Float3 origin, Float3 direction, Float3& normal)
{
    float distance = 0.0f;
    for (U32 step = 0; step < 256 && distance < 30.0f; ++step)
    {
        const Float3 p = origin + direction * distance;
        const float radial = std::sqrt(p.x * p.x + p.z * p.z);
        const float q = radial - kTorusMajorRadius;
        const float surface = std::sqrt(q * q + p.y * p.y) - kTorusMinorRadius;
        if (surface < 0.0001f)
        {
            normal = normalize(p - Float3 { p.x, 0, p.z } * (kTorusMajorRadius / radial));
            return true;
        }
        distance += surface;
    }
    return false;
}

int colorDifference(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b, U32 pixel)
{
    int difference = 0;
    for (U32 channel = 0; channel < 3; ++channel)
        difference = std::max(difference, std::abs(int(a[pixel * 4 + channel]) - int(b[pixel * 4 + channel])));
    return difference;
}

class VulkanPipelineTest : public ::testing::Test
{
protected:
    void runRotatingBox(bool mesh);
    bool initializeDevice(Bool enableMeshShaders = false, Bool enableRayTracing = false, Bool enableValidation = false,
        Bool enablePipelineCaching = false, Bool enableDebugMarkers = false)
    {
        Context::Description contextDescription = {};
        contextDescription.applicationName = "PipelineTests";
        contextDescription.engineName = "RecluseRenderApiTests";
        contextDescription.enableValidation = enableValidation;
        contextDescription.enableDebugMarkers = enableDebugMarkers;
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
        deviceDescription.enablePipelineCaching = enablePipelineCaching;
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

TEST_F(VulkanPipelineTest, SubmitsNestedLabelsInStaticListsAndBundles)
{
    if (!initializeDevice(false, false, true, false, true))
        GTEST_SKIP() << "Vulkan device is unavailable.";
    const auto* nativeContext = static_cast<Vulkan::VulkanContext*>(context);
    if (!nativeContext->beginDebugLabel() || !nativeContext->endDebugLabel())
        GTEST_SKIP() << "Vulkan debug labels are unavailable.";
    FrameProcess::Description description = {};
    description.maxFramesInFlight = 2;
    description.numCommandListJobThreads = 2;
    frameProcess = device->createFrameProcess(description);
    ASSERT_NE(frameProcess, nullptr);
    memory_arena arena(R_MB(32));
    CommandList bundle(arena, R_MB(2), R_MB(1));
    CommandList list(arena, R_MB(2), R_MB(1));
    const F32 color[] = { 0.2f, 0.4f, 0.6f, 1.0f };
    bundle.begin({ CommandType_Bundle, Instance_Static });
    bundle.beginLabel("bundle", color);
    bundle.endLabel();
    bundle.end();
    CommandList* bundles[] = { &bundle };
    list.begin({ CommandType_Primary, Instance_Static });
    list.beginLabel("outer", color);
    list.beginLabel("inner", color);
    list.executeBundles(bundles, 1);
    list.endLabel();
    list.endLabel();
    list.end();
    CommandList* lists[] = { &list };
    for (int i = 0; i < 2; ++i)
    {
        frameProcess->beginFrame({});
        ASSERT_EQ(frameProcess->submitCommandLists(CommandQueueType_Graphics, lists, 1), RecluseResult_Ok);
        ASSERT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
    }
    EXPECT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);
}

TEST_F(VulkanPipelineTest, SubmitsLabelsWhenMarkersAreDisabled)
{
    if (!initializeDevice(false, false, true))
        GTEST_SKIP() << "Vulkan device is unavailable.";
    const auto* nativeContext = static_cast<Vulkan::VulkanContext*>(context);
    EXPECT_EQ(nativeContext->beginDebugLabel(), nullptr);
    EXPECT_EQ(nativeContext->endDebugLabel(), nullptr);
    FrameProcess::Description description = {};
    description.maxFramesInFlight = 1;
    description.numCommandListJobThreads = 1;
    frameProcess = device->createFrameProcess(description);
    ASSERT_NE(frameProcess, nullptr);
    memory_arena arena(R_MB(16));
    CommandList list(arena);
    const F32 color[] = { 1, 0, 0, 1 };
    list.begin();
    list.beginLabel("disabled", color);
    list.endLabel();
    list.end();
    CommandList* lists[] = { &list };
    frameProcess->beginFrame({});
    ASSERT_EQ(frameProcess->submitCommandLists(CommandQueueType_Graphics, lists, 1), RecluseResult_Ok);
    ASSERT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
    EXPECT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);
}

TEST_F(VulkanPipelineTest, CreateComputePipeline)
{
    if (!initializeDevice())
        GTEST_SKIP() << "Vulkan device is unavailable for pipeline tests.";

    auto* nativeDevice = static_cast<Vulkan::VulkanDevice*>(device);
    EXPECT_EQ(nativeDevice->getPipelineSystem().getCache(), VK_NULL_HANDLE);
    PipelineDescription description(PipelineType_Compute, "ComputePipelineTest");
    description.allowCaching = false;
    description.info.compute.cs = makeShaderDescription(VulkanTestShaders::compute, sizeof(VulkanTestShaders::compute));

    Pipeline pipeline = device->createPipeline(description);
    ASSERT_TRUE(pipeline.isValid());
    EXPECT_NE(pipeline.getId(), 0u);
}

TEST_F(VulkanPipelineTest, CreatesPipelineCacheWhenEnabled)
{
    if (!initializeDevice(false, false, false, true))
        GTEST_SKIP() << "Vulkan device is unavailable for pipeline tests.";

    auto* nativeDevice = static_cast<Vulkan::VulkanDevice*>(device);
    const VkPipelineCache cache = nativeDevice->getPipelineSystem().getCache();
    ASSERT_NE(cache, VK_NULL_HANDLE);
    size_t size = 0;
    EXPECT_EQ(vkGetPipelineCacheData(nativeDevice->get(), cache, &size, nullptr), VK_SUCCESS);
}

TEST_F(VulkanPipelineTest, ComputePipelineCacheReportsReuse)
{
    if (!initializeDevice(false, false, false, true))
        GTEST_SKIP() << "Vulkan device is unavailable for pipeline tests.";

    auto* nativeDevice = static_cast<Vulkan::VulkanDevice*>(device);
    auto* nativeAdapter = static_cast<Vulkan::VulkanAdapter*>(adapter);
    VkPhysicalDeviceProperties properties = {};
    vkGetPhysicalDeviceProperties(nativeAdapter->get(), &properties);
    if (properties.apiVersion < VK_API_VERSION_1_3)
        GTEST_SKIP() << "Pipeline creation feedback requires Vulkan 1.3.";

    const VkPipelineCache cache = nativeDevice->getPipelineSystem().getCache();
    ASSERT_NE(cache, VK_NULL_HANDLE);
    PipelineDescription description(PipelineType_Compute, "ComputePipelineCacheTest");
    description.allowCaching = true;
    description.info.compute.cs = makeShaderDescription(VulkanTestShaders::compute, sizeof(VulkanTestShaders::compute));
    Pipeline pipeline = device->createPipeline(description);
    ASSERT_TRUE(pipeline.isValid());
    const auto nativePipeline = nativeDevice->getPipelineSystem().getPipeline(pipeline.getId());
    ASSERT_TRUE(nativePipeline.isValid());

    VkShaderModuleCreateInfo moduleInfo = {};
    moduleInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    moduleInfo.codeSize = sizeof(VulkanTestShaders::compute);
    moduleInfo.pCode = VulkanTestShaders::compute;
    VkShaderModule module = VK_NULL_HANDLE;
    ASSERT_EQ(vkCreateShaderModule(nativeDevice->get(), &moduleInfo, nullptr, &module), VK_SUCCESS);

    VkPipelineCreationFeedback feedback = {};
    VkPipelineCreationFeedbackCreateInfo feedbackInfo = {};
    feedbackInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_CREATION_FEEDBACK_CREATE_INFO;
    feedbackInfo.pPipelineCreationFeedback = &feedback;
    VkComputePipelineCreateInfo pipelineInfo = {};
    pipelineInfo.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    pipelineInfo.pNext = &feedbackInfo;
    pipelineInfo.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    pipelineInfo.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    pipelineInfo.stage.module = module;
    pipelineInfo.stage.pName = "main";
    pipelineInfo.layout = nativePipeline.layout->getHandle();
    VkPipelineCacheCreateInfo cacheInfo = {};
    cacheInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
    VkPipelineCache controlCache = VK_NULL_HANDLE;
    const VkResult cacheResult = vkCreatePipelineCache(nativeDevice->get(), &cacheInfo, nullptr, &controlCache);
    if (cacheResult != VK_SUCCESS)
    {
        vkDestroyShaderModule(nativeDevice->get(), module, nullptr);
        FAIL() << "Failed to create control cache: " << cacheResult;
    }
    const auto createProbe = [&](VkPipelineCache probeCache, VkPipelineCreationFeedback& output) {
        output = {};
        feedbackInfo.pPipelineCreationFeedback = &output;
        VkPipeline probe = VK_NULL_HANDLE;
        const VkResult result = vkCreateComputePipelines(nativeDevice->get(), probeCache, 1, &pipelineInfo, nullptr, &probe);
        if (probe != VK_NULL_HANDLE)
            vkDestroyPipeline(nativeDevice->get(), probe, nullptr);
        return result;
    };
    VkPipelineCreationFeedback warmupFeedback = {}, controlFeedback = {};
    const VkResult result = createProbe(cache, feedback);
    const VkResult warmupResult = createProbe(controlCache, warmupFeedback);
    const VkResult controlResult = createProbe(controlCache, controlFeedback);
    vkDestroyPipelineCache(nativeDevice->get(), controlCache, nullptr);
    vkDestroyShaderModule(nativeDevice->get(), module, nullptr);
    ASSERT_EQ(result, VK_SUCCESS);
    ASSERT_EQ(warmupResult, VK_SUCCESS);
    ASSERT_EQ(controlResult, VK_SUCCESS);
    ASSERT_EQ(device->freePipeline(pipeline), RecluseResult_Ok);

    const VkPipelineCreationFeedbackFlags hitFlags = VK_PIPELINE_CREATION_FEEDBACK_VALID_BIT |
        VK_PIPELINE_CREATION_FEEDBACK_APPLICATION_PIPELINE_CACHE_HIT_BIT;
    if (!(warmupFeedback.flags & VK_PIPELINE_CREATION_FEEDBACK_VALID_BIT) ||
        (warmupFeedback.flags & VK_PIPELINE_CREATION_FEEDBACK_APPLICATION_PIPELINE_CACHE_HIT_BIT) ||
        (controlFeedback.flags & hitFlags) != hitFlags)
        GTEST_SKIP() << "Driver feedback cannot distinguish a cold cache from a warmed cache.";
    EXPECT_EQ(feedback.flags & hitFlags, hitFlags);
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
    list.bindPipeline(pipeline);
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
    list.bindPipeline(pipeline);
    list.bindResourceTable(views, sizeof(views));
    list.dispatch(1, 1, 1);
    views[0] = secondInput->asCbv(0, 16);
    views[1] = views[0];
    views[2] = secondOutput->asView(outputView);
    list.bindResourceTable(views, sizeof(views));
    list.bindPipeline(extendedPipeline);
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
    list.bindPipeline(pipeline);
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
    list.bindPipeline(pipeline);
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
        list.bindPipeline(pipeline);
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
            lists[queue]->bindPipeline(pipeline);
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
    ASSERT_EQ(device->freePersistentResourceTable(persistentTables[0]), RecluseResult_Ok);
    {
        CommandList survivor(arena);
        survivor.begin();
        survivor.bindPipeline(pipeline);
        survivor.bindResourceTable(persistentTables[1]);
        survivor.dispatch(1, 1, 1);
        survivor.end();
        CommandList* lists[] = { &survivor };
        frameProcess->beginFrame({});
        ASSERT_EQ(frameProcess->submitCommandLists(CommandQueueType_Compute, lists, 1), RecluseResult_Ok);
        ASSERT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
        ASSERT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);
    }
    for (uint i = 1; i < 8; ++i)
        EXPECT_EQ(device->freePersistentResourceTable(persistentTables[i]), RecluseResult_Ok);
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


TEST_F(VulkanPipelineTest, GrowsAndReusesPersistentDescriptorPools)
{
    if (!initializeDevice(false, false, true))
        GTEST_SKIP() << "Vulkan device or validation layer is unavailable.";
    DescriptorTableLayout entry = { DescriptorType_ConstantBuffer, ResourceViewDimension_Buffer, 0, 0, 1 };
    DescriptorLayoutHandle layout = device->createDescriptorLayout(&entry, 1);
    ASSERT_TRUE(layout.isValid());
    PipelineDescription description(PipelineType_Compute);
    description.layoutHandle = layout;
    description.info.compute.cs = makeShaderDescription(VulkanTestShaders::compute, sizeof(VulkanTestShaders::compute));
    Pipeline pipeline = device->createPipeline(description);
    ASSERT_TRUE(pipeline.isValid());
    auto* nativeDevice = static_cast<Vulkan::VulkanDevice*>(device);
    const auto nativePipeline = nativeDevice->getPipelineSystem().getPipeline(pipeline.getId());
    Vulkan::DescriptorPool::Description demand = {};
    demand.maxSets = 1;
    demand.numUniformBuffers = demand.numStorageBuffers = demand.numSampledImages =
        demand.numStorageImages = demand.numSamplers = 1;
    std::vector<Vulkan::VulkanDevice::PersistentDescriptorAllocation> allocations(130);
    {
        for (auto& allocation : allocations)
            ASSERT_EQ(nativeDevice->allocatePersistentDescriptorSets(demand, 1, nativePipeline.layout->natives(),
                allocation.sets, allocation.poolIndex), VK_SUCCESS);
        const size_t poolCount = nativeDevice->persistentDescriptorPoolCount();
        EXPECT_GT(poolCount, 1u);
        EXPECT_LT(poolCount, allocations.size());
        const auto survivingSets = allocations.back().sets;
        for (size_t i = 0; i < 64; ++i)
            ASSERT_EQ(nativeDevice->freePersistentDescriptorSets(allocations[i].poolIndex, allocations[i].sets), VK_SUCCESS);
        for (size_t i = 0; i < 64; ++i)
            ASSERT_EQ(nativeDevice->allocatePersistentDescriptorSets(demand, 1, nativePipeline.layout->natives(),
                allocations[i].sets, allocations[i].poolIndex), VK_SUCCESS);
        EXPECT_EQ(nativeDevice->persistentDescriptorPoolCount(), poolCount);
        EXPECT_EQ(allocations.back().sets, survivingSets);
        for (auto& allocation : allocations)
            ASSERT_EQ(nativeDevice->freePersistentDescriptorSets(allocation.poolIndex, allocation.sets), VK_SUCCESS);
    }
    EXPECT_EQ(device->freePipeline(pipeline), RecluseResult_Ok);
    EXPECT_EQ(device->freeDescriptorLayout(layout), RecluseResult_Ok);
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
        list.bindPipeline(writePipeline);
        list.bindResourceTable(&writeView, sizeof(writeView));
        list.dispatch(1, 1, 1);
        list.transition(texture, ResourceState_ShaderResource);
        list.bindPipeline(samplePipeline);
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
        std::vector<VkDescriptorSet> sets;
        ASSERT_TRUE(nativeDevice->findPersistentDescriptorSets(cacheKey, sets));
        if (cachedSets.empty())
            cachedSets = sets;
        else
            EXPECT_EQ(sets, cachedSets);
    }
    list.reset();
    list.begin();
    list.bindPipeline(writePipeline);
    list.bindResourceTable(persistentViews);
    list.dispatch(1, 1, 1);
    list.end();
    frameProcess->beginFrame({});
    EXPECT_EQ(frameProcess->submitCommandLists(CommandQueueType_Compute, lists, 1), RecluseResult_Failed);
    EXPECT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
    EXPECT_EQ(device->freePersistentResourceTable(persistentViews), RecluseResult_Ok);
    {
        std::vector<VkDescriptorSet> sets;
        EXPECT_FALSE(nativeDevice->findPersistentDescriptorSets(cacheKey, sets));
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
    bundle.bindPipeline(drawPipeline);
    bundle.bindResourceTable(&bundleInputView, sizeof(bundleInputView));
    bundle.drawInstanced(3, 1, 0, 0);
    bundle.end();
    CommandList list(arena);
    list.begin();
    list.transition(image, ResourceState_RenderTarget);
    list.bindRenderTargets(&targetView, 1);
    list.setViewport({ 0, 0, 1, 1, 0, 1 });
    list.setScissor({ 0, 0, 1, 1 });
    list.bindPipeline(drawPipeline);
    list.bindResourceTable(&inputView, sizeof(inputView));
    list.drawInstanced(3, 1, 0, 0);
    CommandList* bundles[] = { &bundle };
    list.executeBundles(bundles, 1);
    list.transition(image, ResourceState_ShaderResource);
    list.bindPipeline(samplePipeline);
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

TEST_F(VulkanPipelineTest, IndirectDrawsRenderAndRejectInvalidArguments)
{
    if (!initializeDevice(false, false, true))
        GTEST_SKIP() << "Vulkan device or validation layer is unavailable.";

    PipelineDescription graphics(PipelineType_Graphics);
    graphics.info.graphics.vs = makeShaderDescription(descriptorDrawVertexShader, sizeof(descriptorDrawVertexShader));
    graphics.info.graphics.ps = makeShaderDescription(VulkanTestShaders::fragment, sizeof(VulkanTestShaders::fragment));
    graphics.info.graphics.numColorAttachments = 1;
    graphics.info.graphics.colorAttachmentFormats[0] = ResourceFormat_R8G8B8A8_Unorm;
    Pipeline pipeline = device->createPipeline(graphics);
    ASSERT_TRUE(pipeline.isValid());

    Resource::Description description = {};
    description.type = ResourceType_Buffer;
    description.width = 72;
    description.memoryUsage = ResourceMemoryUsage_Dynamic;
    description.usage = ResourceUsage_IndirectBuffer;
    U32 arguments[18] = { 0, 0, 0, 0, 3, 1, 0, 0, 0, 0, 0, 0, 0, 3, 1, 0, 0, 0 };
    Resource* indirect = device->createResource(description);
    ASSERT_NE(indirect, nullptr);
    Resource::Description uploadDescription = copyBufferDescription(sizeof(arguments), ResourceMemoryUsage_Dynamic);
    Resource* upload = device->createResource(uploadDescription, arguments, sizeof(arguments));
    ASSERT_NE(upload, nullptr);
    description.width = 6;
    description.usage = ResourceUsage_IndexBuffer;
    U16 indices[] = { 0, 1, 2 };
    Resource* index = device->createResource(description, indices, sizeof(indices));
    ASSERT_NE(index, nullptr);
    description.type = ResourceType_Texture2D;
    description.width = description.height = 4;
    description.depthOrArraySize = 1;
    description.format = ResourceFormat_R8G8B8A8_Unorm;
    description.usage = ResourceUsage_RenderTarget;
    description.memoryUsage = ResourceMemoryUsage_Default;
    Resource* image = device->createResource(description);
    ASSERT_NE(image, nullptr);
    ResourceViewDescription view = {};
    view.type = ResourceViewType_RenderTarget;
    view.dimension = ResourceViewDimension_2D;
    view.format = description.format;
    view.texture.mipLevelCount = view.texture.arrayLayerCount = 1;
    ResourceView target = image->asView(view);
    ASSERT_NE(target, 0u);
    Resource* readback = device->createResource(copyBufferDescription(64, ResourceMemoryUsage_Readback));
    ASSERT_NE(readback, nullptr);
    FrameProcess::Description frameDescription = {};
    frameDescription.maxFramesInFlight = 1;
    frameDescription.numCommandListJobThreads = 1;
    frameProcess = device->createFrameProcess(frameDescription);
    ASSERT_NE(frameProcess, nullptr);
    memory_arena arena(R_MB(16));
    CommandList list(arena);
    CommandList* lists[] = { &list };
    VkPhysicalDeviceFeatures features = {};
    auto* nativeDevice = static_cast<Vulkan::VulkanDevice*>(device);
    vkGetPhysicalDeviceFeatures(nativeDevice->getAdapter()->get(), &features);
    for (U32 mode = 0; mode < 12; ++mode)
    {
        if ((mode == 8 || mode == 9) && !features.multiDrawIndirect) continue;
        if (mode) list.reset();
        list.begin();
        list.transition(upload, ResourceState_CopySource);
        list.transition(indirect, ResourceState_CopyDestination);
        list.copyBuffer(indirect, upload);
        list.transition(indirect, ResourceState_IndirectBuffer);
        list.transition(image, ResourceState_RenderTarget);
        list.bindRenderTargets(&target, 1);
        const float clear[] = { 0, 0, 0, 1 };
        list.clearRenderTarget(0, clear, { 0, 0, 4, 4 });
        list.setViewport({ 0, 0, 4, 4, 0, 1 });
        list.setScissor({ 0, 0, 4, 4 });
        list.bindPipeline(pipeline);
        if (mode == 1 || mode == 7 || mode == 9) list.bindIndexBuffer(index, IndexType_Unsigned16);
        switch (mode)
        {
            case 0: list.drawInstancedIndirect(indirect, 16, 1, 0); break;
            case 1: list.drawIndexedInstancedIndirect(indirect, 52, 1, 0); break;
            case 2: list.drawInstancedIndirect(nullptr, 0, 1, 0); break;
            case 3: list.drawInstancedIndirect(index, 0, 1, 0); break;
            case 4: list.drawInstancedIndirect(indirect, 2, 1, 0); break;
            case 5: list.drawInstancedIndirect(indirect, 60, 1, 0); break;
            case 6: list.drawInstancedIndirect(indirect, 0, 2, 12); break;
            case 7: list.drawIndexedInstancedIndirect(indirect, 56, 1, 0); break;
            case 8: list.drawInstancedIndirect(indirect, 0, 2, 16); break;
            case 9: list.drawIndexedInstancedIndirect(indirect, 32, 2, 20); break;
            case 10: list.drawIndexedInstancedIndirect(indirect, 52, 1, 0); break;
            case 11: list.drawInstancedIndirect(indirect, 0, 2, 17); break;
        }
        if (mode < 2 || mode == 8 || mode == 9)
        {
            list.transition(image, ResourceState_CopySource);
            list.transition(readback, ResourceState_CopyDestination);
            list.copyResource(readback, image);
        }
        list.end();
        frameProcess->beginFrame({});
        EXPECT_EQ(frameProcess->submitCommandLists(CommandQueueType_Graphics, lists, 1),
            (mode < 2 || mode == 8 || mode == 9) ? RecluseResult_Ok : RecluseResult_Failed) << mode;
        EXPECT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
        if (mode < 2 || mode == 8 || mode == 9)
        {
            ASSERT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);
            const auto pixels = readBack(readback, 64);
            ASSERT_EQ(pixels.size(), 64u);
            EXPECT_EQ(pixels[0], 255u) << mode;
            EXPECT_EQ(pixels[1], 255u) << mode;
            EXPECT_EQ(pixels[2], 255u) << mode;
        }
    }
    EXPECT_EQ(device->freeResource(indirect), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(upload), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(index), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(image), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(readback), RecluseResult_Ok);
    EXPECT_EQ(device->freePipeline(pipeline), RecluseResult_Ok);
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

void VulkanPipelineTest::runRotatingBox(bool mesh)
{
    if (!initializeDevice(mesh, false, true))
        GTEST_SKIP() << "Vulkan device, validation layer, or requested mesh/task shader support is unavailable.";
    auto windowDeleter = [](Window* window) { if (window) Window::destroy(window); };
    std::unique_ptr<Window, decltype(windowDeleter)> window(
        Window::create(mesh ? "Rotating mesh box" : "Rotating indexed box", 0, 0, 640, 480), windowDeleter);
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
    PipelineDescription meshDescription(PipelineType_Mesh);
    meshDescription.layoutHandle = layout;
    meshDescription.info.mesh.as = makeShaderDescription(rotatingBoxTaskShader, sizeof(rotatingBoxTaskShader));
    meshDescription.info.mesh.ms = makeShaderDescription(rotatingBoxMeshShader, sizeof(rotatingBoxMeshShader));
    meshDescription.info.mesh.ps = makeShaderDescription(rotatingBoxFragmentShader, sizeof(rotatingBoxFragmentShader));
    meshDescription.info.mesh.numColorAttachments = 1;
    meshDescription.info.mesh.colorAttachmentFormats[0] = actual.format;
    meshDescription.info.mesh.rasterState = &raster;
    meshDescription.info.mesh.depthStencilState = &depthStencil;
    meshDescription.info.mesh.depthStencilFormat = ResourceFormat_D32_Float;
    Pipeline pipeline = device->createPipeline(mesh ? meshDescription : graphics);
    ASSERT_TRUE(pipeline.isValid());
    DepthStencil noDepth = depthStencil;
    noDepth.depthTestEnable = false;
    noDepth.depthWriteEnable = false;
    graphics.info.graphics.depthStencilState = &noDepth;
    meshDescription.info.mesh.depthStencilState = &noDepth;
    Pipeline noDepthPipeline = device->createPipeline(mesh ? meshDescription : graphics);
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
    list.bindPipeline(pipeline);
    list.bindResourceTable(&uniformViews[0], sizeof(ResourceView));
    if (mesh)
        list.dispatchMesh(1, 1, 1);
    else
    {
        list.bindVertexBuffer(0, vertexBuffer, sizeof(Vertex));
        list.bindIndexBuffer(indexBuffer32, IndexType_Unsigned32, sizeof(U32));
        list.drawIndexedInstanced(36, 1, 1, -1, 0);
    }
    list.transition(image, ResourceState_ShaderResource);
    list.bindPipeline(samplePipeline);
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
        if (mesh)
        {
            float parameters[] = { 1, 0, 1, mode == 0 ? 1.0f : 0.0f };
            mapped = uniforms[0]->map({0, sizeof(parameters)});
            ASSERT_NE(mapped, nullptr);
            std::memcpy(mapped, parameters, sizeof(parameters));
            ASSERT_EQ(uniforms[0]->unmap(mapped, {0, sizeof(parameters)}), RecluseResult_Ok);
        }
        list.reset();
        list.begin();
        list.transition(image, ResourceState_RenderTarget);
        list.transition(depthImages[0], ResourceState_DepthStencilWrite);
        list.bindRenderTargets(&target, 1, depthViews[0]);
        list.clearRenderTarget(0, clear, {0, 0, 1, 1});
        list.clearDepthStencil(ClearFlag_Depth, 1.0f, 0, {0, 0, 1, 1});
        list.setViewport({0, 0, 1, 1, 0, 1});
        list.setScissor({0, 0, 1, 1});
        list.bindPipeline(mode == 0 ? pipeline : noDepthPipeline);
        list.bindResourceTable(&uniformViews[0], sizeof(ResourceView));
        if (mesh)
            list.dispatchMesh(1, 1, 1);
        else
        {
            list.bindVertexBuffer(0, vertexBuffer, sizeof(Vertex));
            list.bindIndexBuffer(indexBuffer32, IndexType_Unsigned32, sizeof(U32));
            list.drawIndexedInstanced(mode == 0 ? 6 : 36, 1, 1, -1, 0);
        }
        list.transition(image, ResourceState_ShaderResource);
        list.bindPipeline(samplePipeline);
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
        list.bindPipeline(pipeline);
        list.bindResourceTable(&uniformViews[slot], sizeof(ResourceView));
        if (mesh)
            list.dispatchMesh(1, 1, 1);
        else
        {
            list.bindVertexBuffer(0, vertexBuffer, sizeof(Vertex));
            list.bindIndexBuffer(indexBuffer16, IndexType_Unsigned16, sizeof(U16));
            list.drawIndexedInstanced(36, 1, 1, -1, 0);
        }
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
    list.bindPipeline(pipeline);
    list.bindResourceTable(&uniformViews[0], sizeof(ResourceView));
    if (mesh)
        list.dispatchMesh(1, 1, 1);
    else
    {
        list.bindVertexBuffer(0, vertexBuffer, sizeof(Vertex));
        list.bindIndexBuffer(indexBuffer16, IndexType_Unsigned16, sizeof(U16));
        list.drawIndexedInstanced(36, 1, 1, -1, 0);
    }
    list.transition(image, ResourceState_ShaderResource);
    list.bindPipeline(samplePipeline);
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

TEST_F(VulkanPipelineTest, RendersCheckerboardPrimitivesWithPhongLighting)
{
    if (!initializeDevice(false, false, true))
        GTEST_SKIP() << "Vulkan device or validation layer is unavailable.";
    auto windowDeleter = [](Window* window) { if (window) Window::destroy(window); };
    std::unique_ptr<Window, decltype(windowDeleter)> window(
        Window::create("Checkerboard Phong primitives", 0, 0, 800, 600), windowDeleter);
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
    const U32 width = actual.renderWidth, height = actual.renderHeight;

    std::vector<PhongVertex> vertices;
    std::vector<U16> indices;
    constexpr U32 kObjectCount = 3;
    const Mesh meshes[kObjectCount] = {
        appendSphere(vertices, indices, 1.1f),
        appendBox(vertices, indices, 0.8f),
        appendTorus(vertices, indices, 0.85f, 0.38f)
    };
    const float offsets[kObjectCount] = { -2.7f, 0.0f, 2.7f };
    const float tilts[kObjectCount] = { 0.4f, 0.5f, 0.9f };

    Resource::Description buffer = {};
    buffer.type = ResourceType_Buffer;
    buffer.memoryUsage = ResourceMemoryUsage_Dynamic;
    buffer.usage = ResourceUsage_VertexBuffer;
    buffer.width = static_cast<U32>(vertices.size() * sizeof(PhongVertex));
    Resource* vertexBuffer = device->createResource(buffer, vertices.data(), buffer.width);
    ASSERT_NE(vertexBuffer, nullptr);
    buffer.usage = ResourceUsage_IndexBuffer;
    buffer.width = static_cast<U32>(indices.size() * sizeof(U16));
    Resource* indexBuffer = device->createResource(buffer, indices.data(), buffer.width);
    ASSERT_NE(indexBuffer, nullptr);

    constexpr U32 kTextureSize = 64, kSquareSize = 8;
    std::vector<uint32_t> texels(kTextureSize * kTextureSize);
    for (U32 y = 0; y < kTextureSize; ++y)
        for (U32 x = 0; x < kTextureSize; ++x)
            texels[y * kTextureSize + x] = (x / kSquareSize + y / kSquareSize) % 2 ? 0xff30c820u : 0xffe6e6e6u;
    const U32 textureBytes = static_cast<U32>(texels.size() * sizeof(uint32_t));
    Resource* staging = device->createResource(copyBufferDescription(textureBytes, ResourceMemoryUsage_Staging), texels.data(), textureBytes);
    ASSERT_NE(staging, nullptr);
    Resource::Description textureDescription = {};
    textureDescription.type = ResourceType_Texture2D;
    textureDescription.width = textureDescription.height = kTextureSize;
    textureDescription.depthOrArraySize = 1;
    textureDescription.format = ResourceFormat_R8G8B8A8_Unorm;
    textureDescription.usage = ResourceUsage_ShaderResource;
    Resource* texture = device->createResource(textureDescription);
    ASSERT_NE(texture, nullptr);
    ASSERT_EQ(device->copyResource(texture, staging), RecluseResult_Ok);
    ResourceViewDescription textureViewDescription = {};
    textureViewDescription.type = ResourceViewType_ShaderResource;
    textureViewDescription.dimension = ResourceViewDimension_2D;
    textureViewDescription.format = textureDescription.format;
    textureViewDescription.texture.mipLevelCount = 1;
    textureViewDescription.texture.arrayLayerCount = 1;
    const ResourceView textureView = texture->asView(textureViewDescription);
    ASSERT_NE(textureView, 0u);
    SamplerDescription samplerDescription = {};
    samplerDescription.addressModeU = samplerDescription.addressModeV = samplerDescription.addressModeW = SamplerAddressMode_Repeat;
    samplerDescription.magFilter = samplerDescription.minFilter = Filter_Nearest;
    samplerDescription.mipMapMode = SamplerMipMapMode_Nearest;
    samplerDescription.compareOp = CompareOp_Never;
    const SamplerId sampler = device->createSampler(samplerDescription);
    ASSERT_NE(sampler, 0u);

    // One constant buffer per object, per frame in flight.
    struct ObjectConstants { float rotation[4]; float placement[4]; };
    buffer.usage = ResourceUsage_ConstantBuffer;
    buffer.width = sizeof(ObjectConstants);
    Resource* uniforms[2][kObjectCount] = {};
    ResourceView resourceTables[2][kObjectCount][2] = {};
    for (U32 slot = 0; slot < 2; ++slot)
        for (U32 object = 0; object < kObjectCount; ++object)
        {
            uniforms[slot][object] = device->createResource(buffer);
            ASSERT_NE(uniforms[slot][object], nullptr);
            resourceTables[slot][object][0] = uniforms[slot][object]->asCbv(0, sizeof(ObjectConstants));
            resourceTables[slot][object][1] = textureView;
            ASSERT_NE(resourceTables[slot][object][0], 0u);
        }
    const auto updateUniforms = [&](U32 slot, float spin)
    {
        for (U32 object = 0; object < kObjectCount; ++object)
        {
            const ObjectConstants constants = {
                { std::cos(spin), std::sin(spin), float(width) / float(height), 0 },
                { offsets[object], std::cos(tilts[object]), std::sin(tilts[object]), 0 }
            };
            void* mapped = uniforms[slot][object]->map({0, sizeof(constants)});
            ASSERT_NE(mapped, nullptr);
            std::memcpy(mapped, &constants, sizeof(constants));
            ASSERT_EQ(uniforms[slot][object]->unmap(mapped, {0, sizeof(constants)}), RecluseResult_Ok);
        }
    };

    DescriptorTableLayout entries[] = {
        { DescriptorType_ConstantBuffer, ResourceViewDimension_Buffer, 0, 0, 1 },
        { DescriptorType_ShaderResource, ResourceViewDimension_2D, 0, 0, 1 },
        { DescriptorType_Sampler, ResourceViewDimension_Unknown, 0, 0, 1 }
    };
    DescriptorLayoutHandle layout = device->createDescriptorLayout(entries, 3);
    ASSERT_TRUE(layout.isValid());
    VertexAttribute attributes[3] = {};
    attributes[0].location = 0;
    attributes[0].format = ResourceFormat_R32G32B32_Float;
    attributes[1].location = 1;
    attributes[1].offsetBytes = offsetof(PhongVertex, normal);
    attributes[1].format = ResourceFormat_R32G32B32_Float;
    attributes[2].location = 2;
    attributes[2].offsetBytes = offsetof(PhongVertex, uv);
    attributes[2].format = ResourceFormat_R32G32_Float;
    VertexInputLayout inputLayout = {};
    inputLayout.numVertexBindings = 1;
    inputLayout.vertexBindings[0] = { 0, sizeof(PhongVertex), InputRate_PerVertex, attributes, 3 };
    RasterState raster = {};
    raster.cullMode = CullMode_None;
    raster.frontFace = FrontFace_Clockwise;
    raster.polygonMode = PolygonMode_Fill;
    raster.lineWidth = 1.0f;
    DepthStencil depthStencil = {};
    depthStencil.depthTestEnable = true;
    depthStencil.depthWriteEnable = true;
    depthStencil.depthCompareOp = CompareOp_Less;
    depthStencil.maxDepthBounds = 1.0f;
    PipelineDescription graphics(PipelineType_Graphics);
    graphics.layoutHandle = layout;
    graphics.info.graphics.vs = makeShaderDescription(checkerboardPhongVertexShader, sizeof(checkerboardPhongVertexShader));
    graphics.info.graphics.ps = makeShaderDescription(checkerboardPhongFragmentShader, sizeof(checkerboardPhongFragmentShader));
    graphics.info.graphics.numColorAttachments = 1;
    graphics.info.graphics.colorAttachmentFormats[0] = actual.format;
    graphics.info.graphics.vertexInputLayout = &inputLayout;
    graphics.info.graphics.rasterState = &raster;
    graphics.info.graphics.depthStencilState = &depthStencil;
    graphics.info.graphics.depthStencilFormat = ResourceFormat_D32_Float;
    graphics.info.graphics.topology = Topology_TriangleList;
    Pipeline pipeline = device->createPipeline(graphics);
    ASSERT_TRUE(pipeline.isValid());

    // Offscreen target, which is read back to verify the image.
    Resource::Description targetDescription = textureDescription;
    targetDescription.width = width;
    targetDescription.height = height;
    targetDescription.format = actual.format;
    targetDescription.usage = ResourceUsage_RenderTarget;
    Resource* target = device->createResource(targetDescription);
    ASSERT_NE(target, nullptr);
    ResourceViewDescription targetViewDescription = textureViewDescription;
    targetViewDescription.type = ResourceViewType_RenderTarget;
    targetViewDescription.format = actual.format;
    const ResourceView targetView = target->asView(targetViewDescription);
    ASSERT_NE(targetView, 0u);
    const U32 readbackBytes = width * height * 4;
    Resource* readback = device->createResource(copyBufferDescription(readbackBytes, ResourceMemoryUsage_Readback));
    ASSERT_NE(readback, nullptr);

    Resource::Description depthDescription = targetDescription;
    depthDescription.format = ResourceFormat_D32_Float;
    depthDescription.usage = ResourceUsage_DepthStencil;
    ResourceViewDescription depthViewDescription = targetViewDescription;
    depthViewDescription.type = ResourceViewType_DepthStencil;
    depthViewDescription.format = depthDescription.format;
    Resource* depthImages[2] = {};
    ResourceView depthViews[2] = {};
    for (U32 i = 0; i < 2; ++i)
    {
        depthImages[i] = device->createResource(depthDescription);
        ASSERT_NE(depthImages[i], nullptr);
        depthViews[i] = depthImages[i]->asView(depthViewDescription);
        ASSERT_NE(depthViews[i], 0u);
    }

    FrameProcess::Description frameDescription = {};
    frameDescription.maxFramesInFlight = 2;
    frameDescription.numCommandListJobThreads = 1;
    frameProcess = device->createFrameProcess(frameDescription);
    ASSERT_NE(frameProcess, nullptr);
    memory_arena arena(R_MB(16));
    CommandList list(arena);
    CommandList* lists[] = { &list };
    const auto recordScene = [&](Resource* color, ResourceView colorView, U32 slot)
    {
        const float clear[] = { 0, 0, 0, 1 };
        const float w = float(width), h = float(height);
        list.transition(texture, ResourceState_ShaderResource);
        list.transition(color, ResourceState_RenderTarget);
        list.transition(depthImages[slot], ResourceState_DepthStencilWrite);
        list.bindRenderTargets(&colorView, 1, depthViews[slot]);
        list.clearRenderTarget(0, clear, {0, 0, w, h});
        list.clearDepthStencil(ClearFlag_Depth, 1.0f, 0, {0, 0, w, h});
        list.setViewport({0, 0, w, h, 0, 1});
        list.setScissor({0, 0, w, h});
        list.bindPipeline(pipeline);
        list.bindVertexBuffer(0, vertexBuffer, 0);
        list.bindIndexBuffer(indexBuffer, IndexType_Unsigned16, 0);
        list.bindSamplerTable(const_cast<SamplerId*>(&sampler), sizeof(sampler));
        for (U32 object = 0; object < kObjectCount; ++object)
        {
            list.bindResourceTable(resourceTables[slot][object], sizeof(resourceTables[slot][object]));
            list.drawIndexedInstanced(meshes[object].indexCount, 1, meshes[object].firstIndex, meshes[object].vertexOffset, 0);
        }
    };

    updateUniforms(0, 0.7f);
    list.begin();
    recordScene(target, targetView, 0);
    list.transition(target, ResourceState_CopySource);
    list.transition(readback, ResourceState_CopyDestination);
    list.copyResource(readback, target);
    list.end();
    frameProcess->beginFrame({});
    ASSERT_EQ(frameProcess->submitCommandLists(CommandQueueType_Graphics, lists, 1), RecluseResult_Ok);
    ASSERT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
    ASSERT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);

    const std::vector<uint8_t> pixels = readBack(readback, readbackBytes);
    ASSERT_EQ(pixels.size(), readbackBytes);
    // Each object occupies its own third of the image. Green is the second channel in both RGBA and BGRA.
    const char* names[kObjectCount] = { "sphere", "box", "torus" };
    for (U32 object = 0; object < kObjectCount; ++object)
    {
        U32 whitePixels = 0, greenPixels = 0;
        int darkest = 255, brightest = 0;
        for (U32 y = 0; y < height; ++y)
            for (U32 x = object * width / kObjectCount; x < (object + 1) * width / kObjectCount; ++x)
            {
                const uint8_t* pixel = &pixels[(y * width + x) * 4];
                const int green = pixel[1], other = std::max(pixel[0], pixel[2]);
                if (green == 0)
                    continue;
                if (other * 2 < green)
                    ++greenPixels;
                else if (other * 4 > green * 3)
                {
                    ++whitePixels;
                    darkest = std::min(darkest, green);
                    brightest = std::max(brightest, green);
                }
            }
        EXPECT_GT(whitePixels, 500u) << names[object] << " is missing the light checker squares.";
        EXPECT_GT(greenPixels, 500u) << names[object] << " is missing the green checker squares.";
        EXPECT_GT(brightest - darkest, 80) << names[object] << " does not vary in brightness with the light.";
    }
    EXPECT_EQ(pixels[1], 0u) << "The background should remain cleared.";

    // Each box face is flat, and shows no highlight at this angle, so its light squares have one brightness.
    // Three faces are visible. Other values mean that triangles are mixing vertices between faces.
    std::vector<U32> histogram(256);
    U32 boxLightPixels = 0;
    for (U32 y = 0; y < height; ++y)
        for (U32 x = width / kObjectCount; x < 2 * width / kObjectCount; ++x)
        {
            const uint8_t* pixel = &pixels[(y * width + x) * 4];
            if (pixel[0] == pixel[1] && pixel[1] == pixel[2] && pixel[1] != 0)
            {
                ++histogram[pixel[1]];
                ++boxLightPixels;
            }
        }
    std::sort(histogram.rbegin(), histogram.rend());
    EXPECT_GT(histogram[0] + histogram[1] + histogram[2], boxLightPixels * 95 / 100) << "The box faces are not flat.";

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
        const U32 slot = frames % 2;
        updateUniforms(slot, 0.7f + std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count());
        Resource* backbuffer = swapchain->currentBackbuffer();
        const ResourceView backbufferView = backbuffer->asView(targetViewDescription);
        ASSERT_NE(backbufferView, 0u);
        list.reset();
        list.begin();
        recordScene(backbuffer, backbufferView, slot);
        list.transition(backbuffer, ResourceState_Present);
        list.end();
        ASSERT_EQ(frameProcess->submitCommandLists(CommandQueueType_Graphics, lists, 1), RecluseResult_Ok);
        ASSERT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
        ++frames;
    }
    EXPECT_GT(frames, 1u);
    ASSERT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);

    for (auto& slot : uniforms)
        for (Resource* uniform : slot)
            EXPECT_EQ(device->freeResource(uniform), RecluseResult_Ok);
    for (Resource* resource : { vertexBuffer, indexBuffer, staging, texture, target, readback, depthImages[0], depthImages[1] })
        EXPECT_EQ(device->freeResource(resource), RecluseResult_Ok);
    EXPECT_EQ(device->freeSampler(sampler), RecluseResult_Ok);
    EXPECT_EQ(device->freePipeline(pipeline), RecluseResult_Ok);
    EXPECT_EQ(device->freeDescriptorLayout(layout), RecluseResult_Ok);
}

TEST_F(VulkanPipelineTest, StaticBundlesAnimateShadowedPrimitives)
{
    if (!initializeDevice(false, false, true))
        GTEST_SKIP() << "Vulkan device or validation layer is unavailable.";
    auto windowDeleter = [](Window* window) { if (window) Window::destroy(window); };
    std::unique_ptr<Window, decltype(windowDeleter)> window(
        Window::create("Static bundles: moving primitives and shadows", 0, 0, 960, 640), windowDeleter);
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
    const U32 width = actual.renderWidth, height = actual.renderHeight;
    static constexpr U32 kShadowSize = 1024, kGroups = 3, kPerGroup = 4, kObjects = kGroups * kPerGroup + 1;

    std::vector<PhongVertex> vertices;
    std::vector<U16> indices;
    const Mesh meshes[] = {
        appendBox(vertices, indices, 0.65f),
        appendSphere(vertices, indices, 0.8f),
        appendTorus(vertices, indices, 0.6f, 0.24f)
    };
    Mesh plane = beginMesh(vertices, indices);
    appendGrid(vertices, indices, plane, 1, 1, [](float u, float v)
        { return PhongVertex { { (u * 2 - 1) * 7, -1.4f, (v * 2 - 1) * 7 }, { 0, 1, 0 }, { u, v } }; });
    Resource::Description buffer = copyBufferDescription(static_cast<U32>(vertices.size() * sizeof(PhongVertex)), ResourceMemoryUsage_Dynamic);
    buffer.usage = ResourceUsage_VertexBuffer;
    Resource* vertexBuffer = device->createResource(buffer, vertices.data(), buffer.width);
    ASSERT_NE(vertexBuffer, nullptr);
    buffer.width = static_cast<U32>(indices.size() * sizeof(U16));
    buffer.usage = ResourceUsage_IndexBuffer;
    Resource* indexBuffer = device->createResource(buffer, indices.data(), buffer.width);
    ASSERT_NE(indexBuffer, nullptr);

    Resource::Description imageDescription = {};
    imageDescription.type = ResourceType_Texture2D;
    imageDescription.width = width;
    imageDescription.height = height;
    imageDescription.depthOrArraySize = 1;
    imageDescription.format = actual.format;
    imageDescription.usage = ResourceUsage_RenderTarget;
    Resource* target = device->createResource(imageDescription);
    ASSERT_NE(target, nullptr);
    ResourceViewDescription viewDescription = {};
    viewDescription.type = ResourceViewType_RenderTarget;
    viewDescription.dimension = ResourceViewDimension_2D;
    viewDescription.format = actual.format;
    viewDescription.texture.mipLevelCount = 1;
    viewDescription.texture.arrayLayerCount = 1;
    ResourceView targetView = target->asView(viewDescription);
    ASSERT_NE(targetView, 0u);
    Resource* depthImages[2] = {}, *shadowImages[2] = {};
    ResourceView depthViews[2] = {}, shadowDepthViews[2] = {}, shadowSampleViews[2] = {};
    for (U32 slot = 0; slot < 2; ++slot)
    {
        imageDescription.width = width;
        imageDescription.height = height;
        imageDescription.format = ResourceFormat_D32_Float;
        imageDescription.usage = ResourceUsage_DepthStencil;
        depthImages[slot] = device->createResource(imageDescription);
        ASSERT_NE(depthImages[slot], nullptr);
        viewDescription.type = ResourceViewType_DepthStencil;
        viewDescription.format = imageDescription.format;
        depthViews[slot] = depthImages[slot]->asView(viewDescription);
        ASSERT_NE(depthViews[slot], 0u);
        imageDescription.width = imageDescription.height = kShadowSize;
        imageDescription.usage = static_cast<ResourceUsage>(ResourceUsage_DepthStencil | ResourceUsage_ShaderResource);
        shadowImages[slot] = device->createResource(imageDescription);
        ASSERT_NE(shadowImages[slot], nullptr);
        shadowDepthViews[slot] = shadowImages[slot]->asView(viewDescription);
        viewDescription.type = ResourceViewType_ShaderResource;
        shadowSampleViews[slot] = shadowImages[slot]->asView(viewDescription);
        ASSERT_NE(shadowDepthViews[slot], 0u);
        ASSERT_NE(shadowSampleViews[slot], 0u);
    }
    SamplerDescription samplerDescription = {};
    samplerDescription.addressModeU = samplerDescription.addressModeV = samplerDescription.addressModeW = SamplerAddressMode_ClampToEdge;
    samplerDescription.minFilter = samplerDescription.magFilter = Filter_Nearest;
    samplerDescription.mipMapMode = SamplerMipMapMode_Nearest;
    SamplerId sampler = device->createSampler(samplerDescription);
    ASSERT_NE(sampler, 0u);

    DescriptorTableLayout entries[] = {
        { DescriptorType_ConstantBuffer, ResourceViewDimension_Buffer, 0, 0, 1 },
        { DescriptorType_ShaderResource, ResourceViewDimension_2D, 0, 0, 1 },
        { DescriptorType_Sampler, ResourceViewDimension_Unknown, 0, 0, 1 }
    };
    DescriptorLayoutHandle sceneLayout = device->createDescriptorLayout(entries, 3);
    DescriptorLayoutHandle shadowLayout = device->createDescriptorLayout(entries, 1);
    ASSERT_TRUE(sceneLayout.isValid());
    ASSERT_TRUE(shadowLayout.isValid());
    VertexAttribute attributes[2] = {};
    attributes[0].location = 0;
    attributes[0].format = ResourceFormat_R32G32B32_Float;
    attributes[1].location = 1;
    attributes[1].offsetBytes = offsetof(PhongVertex, normal);
    attributes[1].format = ResourceFormat_R32G32B32_Float;
    VertexInputLayout inputLayout = {};
    inputLayout.numVertexBindings = 1;
    inputLayout.vertexBindings[0] = { 0, sizeof(PhongVertex), InputRate_PerVertex, attributes, 2 };
    VertexInputLayout shadowInputLayout = inputLayout;
    shadowInputLayout.vertexBindings[0].numVertexAttributes = 1;
    RasterState raster = {};
    raster.cullMode = CullMode_None;
    raster.frontFace = FrontFace_Clockwise;
    raster.polygonMode = PolygonMode_Fill;
    raster.lineWidth = 1.0f;
    DepthStencil depthStencil = {};
    depthStencil.depthTestEnable = depthStencil.depthWriteEnable = true;
    depthStencil.depthCompareOp = CompareOp_Less;
    depthStencil.maxDepthBounds = 1.0f;
    PipelineDescription graphics(PipelineType_Graphics);
    graphics.layoutHandle = sceneLayout;
    graphics.info.graphics.vs = makeShaderDescription(staticBundleSceneVertexShader, sizeof(staticBundleSceneVertexShader));
    graphics.info.graphics.ps = makeShaderDescription(staticBundleSceneFragmentShader, sizeof(staticBundleSceneFragmentShader));
    graphics.info.graphics.numColorAttachments = 1;
    graphics.info.graphics.colorAttachmentFormats[0] = actual.format;
    graphics.info.graphics.vertexInputLayout = &inputLayout;
    graphics.info.graphics.rasterState = &raster;
    graphics.info.graphics.depthStencilState = &depthStencil;
    graphics.info.graphics.depthStencilFormat = ResourceFormat_D32_Float;
    graphics.info.graphics.topology = Topology_TriangleList;
    Pipeline scenePipeline = device->createPipeline(graphics);
    ASSERT_TRUE(scenePipeline.isValid());
    graphics.layoutHandle = shadowLayout;
    graphics.info.graphics.vs = makeShaderDescription(staticBundleShadowVertexShader, sizeof(staticBundleShadowVertexShader));
    graphics.info.graphics.ps = {};
    graphics.info.graphics.numColorAttachments = 0;
    graphics.info.graphics.vertexInputLayout = &shadowInputLayout;
    Pipeline shadowPipeline = device->createPipeline(graphics);
    ASSERT_TRUE(shadowPipeline.isValid());

    FrameProcess::Description frameDescription = {};
    frameDescription.maxFramesInFlight = 2;
    frameDescription.numCommandListJobThreads = 3;
    frameProcess = device->createFrameProcess(frameDescription);
    ASSERT_NE(frameProcess, nullptr);
    memory_arena arena(R_MB(32));
    struct ObjectConstants { float placement[4]; float parameters[4]; float tint[4]; };
    ObjectConstants* constants[2][2][kObjects] = {};
    std::array<std::unique_ptr<CommandList>, kGroups> shadowBundles[2];
    std::array<std::unique_ptr<CommandList>, kGroups + 1> sceneBundles[2];
    std::vector<CommandStreamChunk> originalChunks;
    std::vector<std::vector<uint8_t>> originalCommands;
    const auto recordBundle = [&](CommandList& bundle, U32 slot, bool shadow, U32 group)
    {
        bundle.begin({ CommandType_Bundle, Instance_Static });
        const float w = shadow ? float(kShadowSize) : float(width), h = shadow ? float(kShadowSize) : float(height);
        bundle.setViewport({ 0, 0, w, h, 0, 1 });
        bundle.setScissor({ 0, 0, w, h });
        bundle.bindPipeline(shadow ? shadowPipeline : scenePipeline);
        bundle.bindVertexBuffer(0, vertexBuffer, 0);
        bundle.bindIndexBuffer(indexBuffer, IndexType_Unsigned16, 0);
        if (!shadow)
            bundle.bindSamplerTable(&sampler, sizeof(sampler), Instance_Static);
        const U32 first = group * kPerGroup;
        const U32 count = group == kGroups ? 1 : kPerGroup;
        const Mesh& mesh = group == kGroups ? plane : meshes[group];
        for (U32 i = first; i < first + count; ++i)
        {
            void* data = nullptr;
            ResourceView table[] = { bundle.allocateConstantBuffer(sizeof(ObjectConstants), &data), shadowSampleViews[slot] };
            ASSERT_NE(table[0], 0u);
            ASSERT_NE(data, nullptr);
            constants[slot][shadow ? 1 : 0][i] = static_cast<ObjectConstants*>(data);
            bundle.bindResourceTable(table, sizeof(ResourceView) * (shadow ? 1 : 2), Instance_Static);
            bundle.drawIndexedInstanced(mesh.indexCount, 1, mesh.firstIndex, mesh.vertexOffset, 0);
        }
        bundle.end();
        ASSERT_NE(bundle.getId(), CommandList::kBadId);
        for (const auto& chunk : originalChunks)
            ASSERT_NE(bundle.getId(), chunk.id) << "Each bundle needs a distinct command-list ID.";
        originalChunks.push_back(bundle.getPrimaryChunk());
        const auto& chunk = bundle.getPrimaryChunk();
        const auto* commands = reinterpret_cast<const uint8_t*>(chunk.baseAddress);
        originalCommands.emplace_back(commands, commands + chunk.sizeBytes);
    };
    for (U32 slot = 0; slot < 2; ++slot)
    {
        for (U32 group = 0; group < kGroups; ++group)
        {
            shadowBundles[slot][group].reset(new CommandList(arena, R_KB(16), R_KB(8)));
            ASSERT_NO_FATAL_FAILURE(recordBundle(*shadowBundles[slot][group], slot, true, group));
        }
        for (U32 group = 0; group <= kGroups; ++group)
        {
            sceneBundles[slot][group].reset(new CommandList(arena, R_KB(16), R_KB(8)));
            ASSERT_NO_FATAL_FAILURE(recordBundle(*sceneBundles[slot][group], slot, false, group));
        }
    }
    const auto updateConstants = [&](U32 slot, float time, bool shadows)
    {
        const float colors[kGroups][3] = { {0.85f, 0.22f, 0.12f}, {0.16f, 0.7f, 0.28f}, {0.15f, 0.35f, 0.9f} };
        for (U32 i = 0; i < kObjects; ++i)
        {
            ObjectConstants value = {};
            value.parameters[1] = float(width) / float(height);
            value.parameters[2] = shadows ? 1.0f : 0.0f;
            value.placement[3] = 1.0f;
            if (i == kObjects - 1)
                value.tint[0] = value.tint[1] = value.tint[2] = 0.65f;
            else
            {
                const U32 group = i / kPerGroup, column = i % kPerGroup;
                const float phase = float(i) * 0.7f;
                value.placement[0] = (float(column) - 1.5f) * 2.7f + 0.35f * std::sin(time + phase);
                value.placement[1] = 0.2f + 0.3f * std::sin(time * 1.7f + phase);
                value.placement[2] = (float(group) - 1.0f) * 3.0f + 0.3f * std::cos(time + phase);
                value.parameters[0] = time + phase;
                value.parameters[3] = group == 2 ? 0.7f + 0.3f * std::sin(time + phase) : 0.3f;
                std::copy_n(colors[group], 3, value.tint);
            }
            *constants[slot][0][i] = value;
            if (i != kObjects - 1)
                *constants[slot][1][i] = value;
        }
    };

    const U32 colorBytes = width * height * 4, shadowBytes = kShadowSize * kShadowSize * sizeof(float);
    Resource* colorReadback = device->createResource(copyBufferDescription(colorBytes, ResourceMemoryUsage_Readback));
    Resource* shadowReadback = device->createResource(copyBufferDescription(shadowBytes, ResourceMemoryUsage_Readback));
    ASSERT_NE(colorReadback, nullptr);
    ASSERT_NE(shadowReadback, nullptr);
    CommandList list(arena);
    CommandList* lists[] = { &list };
    U32 frameNumber = 0;
    const auto recordScene = [&](U32 slot, Resource* color, ResourceView colorView, int omittedGroup, bool readback)
    {
        list.reset();
        list.begin();
        list.transition(shadowImages[slot], ResourceState_DepthStencilWrite);
        list.bindRenderTargets(nullptr, 0, shadowDepthViews[slot]);
        list.clearDepthStencil(ClearFlag_Depth, 1, 0, {0, 0, float(kShadowSize), float(kShadowSize)});
        CommandList* casters[kGroups] = {};
        U32 casterCount = 0;
        for (U32 group = 0; group < kGroups; ++group)
            if (int(group) != omittedGroup) casters[casterCount++] = shadowBundles[slot][group].get();
        list.executeBundles(casters, casterCount);
        list.transition(shadowImages[slot], ResourceState_ShaderResource);
        list.transition(color, ResourceState_RenderTarget);
        list.transition(depthImages[slot], ResourceState_DepthStencilWrite);
        list.bindRenderTargets(&colorView, 1, depthViews[slot]);
        const float clear[] = {0.03f, 0.04f, 0.06f, 1};
        const Rect extent = {0, 0, float(width), float(height)};
        list.clearRenderTarget(0, clear, extent);
        list.clearDepthStencil(ClearFlag_Depth, 1, 0, extent);
        CommandList* visible[kGroups + 1] = {};
        U32 visibleCount = 0;
        for (U32 group = 0; group <= kGroups; ++group)
            if (int(group) != omittedGroup) visible[visibleCount++] = sceneBundles[slot][group].get();
        list.executeBundles(visible, visibleCount);
        if (readback)
        {
            list.transition(color, ResourceState_CopySource);
            list.transition(colorReadback, ResourceState_CopyDestination);
            list.copyResource(colorReadback, color);
            list.transition(shadowImages[slot], ResourceState_CopySource);
            list.transition(shadowReadback, ResourceState_CopyDestination);
            list.copyResource(shadowReadback, shadowImages[slot]);
        }
        else
            list.transition(color, ResourceState_Present);
        list.end();
    };
    const auto renderOffscreen = [&](float time, bool shadows, int omittedGroup, std::vector<uint8_t>& pixels, std::vector<float>& depths)
    {
        frameProcess->beginFrame({});
        const U32 slot = ++frameNumber % 2;
        updateConstants(slot, time, shadows);
        recordScene(slot, target, targetView, omittedGroup, true);
        ASSERT_EQ(frameProcess->submitCommandLists(CommandQueueType_Graphics, lists, 1), RecluseResult_Ok);
        ASSERT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
        ASSERT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);
        void* mapped = colorReadback->map({0, colorBytes});
        ASSERT_NE(mapped, nullptr);
        pixels.resize(colorBytes);
        std::memcpy(pixels.data(), mapped, colorBytes);
        ASSERT_EQ(colorReadback->unmap(mapped, {0, 0}), RecluseResult_Ok);
        mapped = shadowReadback->map({0, shadowBytes});
        ASSERT_NE(mapped, nullptr);
        depths.resize(kShadowSize * kShadowSize);
        std::memcpy(depths.data(), mapped, shadowBytes);
        ASSERT_EQ(shadowReadback->unmap(mapped, {0, 0}), RecluseResult_Ok);
    };
    std::vector<uint8_t> first, unshadowed, changed;
    std::vector<float> firstDepths, depths;
    ASSERT_NO_FATAL_FAILURE(renderOffscreen(0, true, -1, first, firstDepths));
    ASSERT_NO_FATAL_FAILURE(renderOffscreen(0, true, -1, changed, depths));
    EXPECT_EQ(std::memcmp(first.data(), changed.data(), colorBytes), 0) << "Both frame slots must replay the same scene.";
    EXPECT_EQ(std::memcmp(firstDepths.data(), depths.data(), shadowBytes), 0) << "Both frame slots must replay the same shadow pass.";
    ASSERT_NO_FATAL_FAILURE(renderOffscreen(0, false, -1, unshadowed, depths));
    U32 shadowedPlanePixels = 0, litPlanePixels = 0;
    for (U32 i = 0; i < colorBytes; i += 4)
    {
        if (unshadowed[i] == unshadowed[i + 1] && unshadowed[i + 1] == unshadowed[i + 2] && unshadowed[i] > 100)
        {
            if (int(unshadowed[i]) - first[i] > 25) ++shadowedPlanePixels;
            if (std::abs(int(unshadowed[i]) - first[i]) < 3) ++litPlanePixels;
        }
    }
    EXPECT_GT(shadowedPlanePixels, 500u) << "The plane must receive shadows from the mesh bundles.";
    EXPECT_GT(litPlanePixels, 5000u) << "The shadow pass must not darken the entire plane.";
    U32 coveredDepths = 0, clearDepths = 0, invalidDepths = 0;
    for (float depth : firstDepths)
    {
        if (!std::isfinite(depth) || depth < 0 || depth > 1) ++invalidDepths;
        else if (depth < 0.99f) ++coveredDepths;
        else ++clearDepths;
    }
    EXPECT_EQ(invalidDepths, 0u);
    EXPECT_GT(coveredDepths, 1000u);
    EXPECT_GT(clearDepths, 10000u);
    for (U32 group = 0; group <= kGroups; ++group)
    {
        ASSERT_NO_FATAL_FAILURE(renderOffscreen(0, true, int(group), changed, depths));
        U32 different = 0;
        for (U32 i = 0; i < colorBytes; i += 4)
            if (std::abs(int(first[i]) - changed[i]) + std::abs(int(first[i + 1]) - changed[i + 1]) + std::abs(int(first[i + 2]) - changed[i + 2]) > 30)
                ++different;
        EXPECT_GT(different, 500u) << "Scene bundle " << group << " did not contribute to the scene.";
        if (group < kGroups)
        {
            U32 differentDepths = 0;
            for (U32 i = 0; i < depths.size(); ++i)
                if (std::abs(firstDepths[i] - depths[i]) > 0.002f) ++differentDepths;
            EXPECT_GT(differentDepths, 200u) << "Mesh bundle " << group << " did not cast shadows.";
        }
    }
    ASSERT_NO_FATAL_FAILURE(renderOffscreen(1.5f, true, -1, changed, depths));
    U32 movingPixels = 0, movingDepths = 0;
    for (U32 i = 0; i < colorBytes; i += 4)
        if (std::abs(int(first[i]) - changed[i]) + std::abs(int(first[i + 1]) - changed[i + 1]) + std::abs(int(first[i + 2]) - changed[i + 2]) > 30)
            ++movingPixels;
    for (U32 i = 0; i < depths.size(); ++i)
        if (std::abs(firstDepths[i] - depths[i]) > 0.002f) ++movingDepths;
    EXPECT_GT(movingPixels, 1000u) << "Updating constants must animate the recorded static bundles.";
    EXPECT_GT(movingDepths, 1000u) << "The shadow casters must move with the visible meshes.";

    const auto start = std::chrono::steady_clock::now();
    U32 frames = 0;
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
        const U32 slot = ++frameNumber % 2;
        updateConstants(slot, std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count(), true);
        Resource* backbuffer = swapchain->currentBackbuffer();
        viewDescription.type = ResourceViewType_RenderTarget;
        viewDescription.format = actual.format;
        ResourceView backbufferView = backbuffer->asView(viewDescription);
        ASSERT_NE(backbufferView, 0u);
        recordScene(slot, backbuffer, backbufferView, -1, false);
        ASSERT_EQ(frameProcess->submitCommandLists(CommandQueueType_Graphics, lists, 1), RecluseResult_Ok);
        ASSERT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
        ++frames;
    }
    EXPECT_GT(frames, 1u);
    ASSERT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);
    U32 chunkIndex = 0;
    const auto checkUnchanged = [&](const CommandList& bundle)
    {
        const CommandStreamChunk& original = originalChunks[chunkIndex];
        const auto current = bundle.getPrimaryChunk();
        EXPECT_EQ(current.baseAddress, original.baseAddress);
        ASSERT_EQ(current.sizeBytes, original.sizeBytes);
        EXPECT_EQ(current.instance, Instance_Static);
        EXPECT_EQ(std::memcmp(reinterpret_cast<const void*>(current.baseAddress), originalCommands[chunkIndex].data(), current.sizeBytes), 0)
            << "Static bundles must remain recorded while their constants change.";
        ++chunkIndex;
    };
    for (U32 slot = 0; slot < 2; ++slot)
    {
        for (const auto& bundle : shadowBundles[slot]) checkUnchanged(*bundle);
        for (const auto& bundle : sceneBundles[slot]) checkUnchanged(*bundle);
    }
    for (Resource* resource : {vertexBuffer, indexBuffer, target, colorReadback, shadowReadback, depthImages[0], depthImages[1], shadowImages[0], shadowImages[1]})
        EXPECT_EQ(device->freeResource(resource), RecluseResult_Ok);
    EXPECT_EQ(device->freeSampler(sampler), RecluseResult_Ok);
    EXPECT_EQ(device->freePipeline(scenePipeline), RecluseResult_Ok);
    EXPECT_EQ(device->freePipeline(shadowPipeline), RecluseResult_Ok);
    EXPECT_EQ(device->freeDescriptorLayout(sceneLayout), RecluseResult_Ok);
    EXPECT_EQ(device->freeDescriptorLayout(shadowLayout), RecluseResult_Ok);
}

TEST_F(VulkanPipelineTest, ComputeMandelbrotZoomsInAndOut)
{
    if (!initializeDevice(false, false, true))
        GTEST_SKIP() << "Vulkan validation is unavailable.";
    auto windowDeleter = [](Window* window) { if (window) Window::destroy(window); };
    std::unique_ptr<Window, decltype(windowDeleter)> window(
        Window::create("Compute Mandelbrot zoom", 0, 0, 640, 480), windowDeleter);
    if (!window) GTEST_SKIP() << "Window system is unavailable.";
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
    const uint32_t width = actual.renderWidth, height = actual.renderHeight;

    DescriptorTableLayout computeEntries[] = {
        { DescriptorType_ConstantBuffer, ResourceViewDimension_Buffer, 0, 0, 1 },
        { DescriptorType_UnorderedAccess, ResourceViewDimension_2D, 0, 0, 1 }
    };
    DescriptorLayoutHandle computeLayout = device->createDescriptorLayout(computeEntries, 2);
    ASSERT_TRUE(computeLayout.isValid());
    PipelineDescription compute(PipelineType_Compute);
    compute.layoutHandle = computeLayout;
    compute.info.compute.cs = makeShaderDescription(mandelbrotShader, sizeof(mandelbrotShader));
    Pipeline computePipeline = device->createPipeline(compute);
    ASSERT_TRUE(computePipeline.isValid());

    DescriptorTableLayout presentEntries[] = {
        { DescriptorType_ShaderResource, ResourceViewDimension_2D, 0, 0, 1 },
        { DescriptorType_Sampler, ResourceViewDimension_Unknown, 0, 0, 1 }
    };
    DescriptorLayoutHandle presentLayout = device->createDescriptorLayout(presentEntries, 2);
    ASSERT_TRUE(presentLayout.isValid());
    PipelineDescription present(PipelineType_Graphics);
    present.layoutHandle = presentLayout;
    present.info.graphics.vs = makeShaderDescription(descriptorDrawVertexShader, sizeof(descriptorDrawVertexShader));
    present.info.graphics.ps = makeShaderDescription(rayBoxPresentShader, sizeof(rayBoxPresentShader));
    present.info.graphics.numColorAttachments = 1;
    present.info.graphics.colorAttachmentFormats[0] = actual.format;
    present.info.graphics.topology = Topology_TriangleList;
    Pipeline presentPipeline = device->createPipeline(present);
    ASSERT_TRUE(presentPipeline.isValid());

    Resource::Description imageDescription = {};
    imageDescription.type = ResourceType_Texture2D;
    imageDescription.width = width;
    imageDescription.height = height;
    imageDescription.depthOrArraySize = 1;
    imageDescription.format = ResourceFormat_R8G8B8A8_Unorm;
    imageDescription.usage = static_cast<ResourceUsage>(ResourceUsage_UnorderedAccess | ResourceUsage_ShaderResource);
    Resource* image = device->createResource(imageDescription);
    ASSERT_NE(image, nullptr);
    const U32 imageBytes = width * height * 4;
    Resource* readback = device->createResource(copyBufferDescription(imageBytes, ResourceMemoryUsage_Readback));
    ASSERT_NE(readback, nullptr);
    ResourceViewDescription view = {};
    view.type = ResourceViewType_UnorderedAccess;
    view.dimension = ResourceViewDimension_2D;
    view.format = imageDescription.format;
    view.texture.mipLevelCount = 1;
    view.texture.arrayLayerCount = 1;
    ResourceView storageView = image->asView(view);
    view.type = ResourceViewType_ShaderResource;
    ResourceView sampledView = image->asView(view);
    ASSERT_NE(storageView, 0u);
    ASSERT_NE(sampledView, 0u);
    SamplerId sampler = device->createSampler({});
    ASSERT_NE(sampler, 0u);

    FrameProcess::Description frameDescription = {};
    frameDescription.maxFramesInFlight = 2;
    frameDescription.numCommandListJobThreads = 1;
    frameProcess = device->createFrameProcess(frameDescription);
    ASSERT_NE(frameProcess, nullptr);
    memory_arena arena(R_MB(16));
    CommandList list(arena);
    CommandList* lists[] = { &list };

    auto recordMandelbrot = [&](const MandelbrotView& constants)
    {
        ResourceView table[] = { list.allocateConstantBuffer(&constants, sizeof(constants)), storageView };
        list.transition(image, ResourceState_UnorderedAccess);
        list.bindPipeline(computePipeline);
        list.bindResourceTable(table, sizeof(table));
        list.dispatch((width + 7) / 8, (height + 7) / 8, 1);
    };

    auto renderAndReadBack = [&](float depth)
    {
        list.reset();
        list.begin();
        recordMandelbrot(mandelbrotViewAt(depth));
        list.transition(image, ResourceState_CopySource);
        list.transition(readback, ResourceState_CopyDestination);
        list.copyResource(readback, image);
        list.end();
        frameProcess->beginFrame({});
        EXPECT_EQ(frameProcess->submitCommandLists(CommandQueueType_Graphics, lists, 1), RecluseResult_Ok);
        EXPECT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
        EXPECT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);
        return readBack(readback, imageBytes);
    };

    auto matchingFraction = [&](const std::vector<uint8_t>& pixels, float depth)
    {
        return mandelbrotMatchingFraction(pixels, mandelbrotViewAt(depth), width, height);
    };

    const auto initial = renderAndReadBack(0.0f);
    const auto zoomed = renderAndReadBack(1.0f);
    const auto restored = renderAndReadBack(0.0f);
    ASSERT_EQ(initial.size(), imageBytes);
    ASSERT_EQ(zoomed.size(), imageBytes);
    // Float rounding may differ between CPU and GPU for chaotic pixels along the boundary.
    EXPECT_GT(matchingFraction(initial, 0.0f), 0.98f);
    EXPECT_GT(matchingFraction(zoomed, 1.0f), 0.98f);
    EXPECT_NE(initial, zoomed) << "Zooming in should change the picture.";
    EXPECT_EQ(initial, restored) << "Zooming back out should restore the picture.";

    // Zoom in for four seconds, then back out for four seconds.
    constexpr float duration = 8.0f;
    const auto start = std::chrono::steady_clock::now();
    uint frames = 0;
    float elapsed = 0.0f;
    while (elapsed < duration && !window->shouldClose())
    {
        pollEvents();
        elapsed = std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count();
        if (window->isMinimized()) { std::this_thread::sleep_for(std::chrono::milliseconds(10)); continue; }
        const float phase = std::max(0.0f, 1.0f - std::abs(2.0f * elapsed / duration - 1.0f));
        const float depth = phase * phase * (3.0f - 2.0f * phase);
        FrameProcess::FrameDescription frame = {};
        frame.swapchain = swapchain.get();
        frameProcess->beginFrame(frame);
        Resource* backbuffer = swapchain->currentBackbuffer();
        view.type = ResourceViewType_RenderTarget;
        view.format = actual.format;
        ResourceView target = backbuffer->asView(view);
        ASSERT_NE(target, 0u);
        list.reset();
        list.begin();
        recordMandelbrot(mandelbrotViewAt(depth));
        list.transition(image, ResourceState_ShaderResource);
        list.transition(backbuffer, ResourceState_RenderTarget);
        list.bindRenderTargets(&target, 1);
        list.setViewport({0, 0, float(width), float(height), 0, 1});
        list.setScissor({0, 0, float(width), float(height)});
        list.bindPipeline(presentPipeline);
        list.bindResourceTable(&sampledView, sizeof(sampledView));
        list.bindSamplerTable(&sampler, sizeof(sampler));
        list.drawInstanced(3, 1, 0, 0);
        list.transition(backbuffer, ResourceState_Present);
        list.end();
        ASSERT_EQ(frameProcess->submitCommandLists(CommandQueueType_Graphics, lists, 1), RecluseResult_Ok);
        ASSERT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
        ASSERT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);
        ++frames;
    }
    EXPECT_GT(frames, 1u);

    EXPECT_EQ(device->freeResource(image), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(readback), RecluseResult_Ok);
    EXPECT_EQ(device->freeSampler(sampler), RecluseResult_Ok);
    EXPECT_EQ(device->freePipeline(computePipeline), RecluseResult_Ok);
    EXPECT_EQ(device->freePipeline(presentPipeline), RecluseResult_Ok);
    EXPECT_EQ(device->freeDescriptorLayout(computeLayout), RecluseResult_Ok);
    EXPECT_EQ(device->freeDescriptorLayout(presentLayout), RecluseResult_Ok);
}

// With a dedicated transfer family, the copy queue supports neither graphics nor shader stages.
TEST_F(VulkanPipelineTest, CopyQueueTransitionsAndCopiesImage)
{
    if (!initializeDevice(false, false, true))
        GTEST_SKIP() << "Vulkan validation is unavailable.";
    const U32 size = 64, imageBytes = size * size * 4;
    Resource::Description imageDescription = {};
    imageDescription.type = ResourceType_Texture2D;
    imageDescription.width = size;
    imageDescription.height = size;
    imageDescription.depthOrArraySize = 1;
    imageDescription.format = ResourceFormat_R8G8B8A8_Unorm;
    imageDescription.usage = static_cast<ResourceUsage>(ResourceUsage_ShaderResource | ResourceUsage_RenderTarget);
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
    Resource* readbacks[2] = {};
    for (auto& readback : readbacks)
    {
        readback = device->createResource(copyBufferDescription(imageBytes, ResourceMemoryUsage_Readback));
        ASSERT_NE(readback, nullptr);
    }

    FrameProcess::Description frameDescription = {};
    frameDescription.maxFramesInFlight = 1;
    frameDescription.numCommandListJobThreads = 1;
    frameProcess = device->createFrameProcess(frameDescription);
    ASSERT_NE(frameProcess, nullptr);

    memory_arena arena(R_MB(32));
    CommandList clear(arena, R_KB(64), R_KB(16));
    CommandList copy(arena, R_KB(64), R_KB(16));
    CommandList verify(arena, R_KB(64), R_KB(16));
    auto submit = [&](CommandQueueType queue, CommandList& list)
    {
        CommandList* lists[] = { &list };
        return frameProcess->submitCommandLists(queue, lists, 1);
    };

    frameProcess->beginFrame({});
    float green[4] = { 0, 1, 0, 1 };
    clear.begin();
    clear.transition(image, ResourceState_RenderTarget);
    clear.bindRenderTargets(&target, 1);
    clear.clearRenderTarget(0, green, { 0, 0, float(size), float(size) });
    clear.end();
    ASSERT_EQ(submit(CommandQueueType_Graphics, clear), RecluseResult_Ok);

    ASSERT_EQ(frameProcess->waitForQueue(CommandQueueType_Copy, CommandQueueType_Graphics), RecluseResult_Ok);
    copy.begin();
    copy.transition(image, ResourceState_CopySource);
    copy.transition(readbacks[0], ResourceState_CopyDestination);
    copy.copyResource(readbacks[0], image);
    copy.transition(image, ResourceState_ShaderResource);
    copy.end();
    ASSERT_EQ(submit(CommandQueueType_Copy, copy), RecluseResult_Ok);

    ASSERT_EQ(frameProcess->waitForQueue(CommandQueueType_Graphics, CommandQueueType_Copy), RecluseResult_Ok);
    verify.begin();
    verify.transition(image, ResourceState_CopySource);
    verify.transition(readbacks[1], ResourceState_CopyDestination);
    verify.copyResource(readbacks[1], image);
    verify.end();
    ASSERT_EQ(submit(CommandQueueType_Graphics, verify), RecluseResult_Ok);
    ASSERT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
    ASSERT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);

    for (Resource* readback : readbacks)
    {
        const auto pixels = readBack(readback, imageBytes);
        ASSERT_EQ(pixels.size(), imageBytes);
        for (U32 i = 0; i < imageBytes; i += 4)
        {
            ASSERT_EQ(pixels[i], 0);
            ASSERT_EQ(pixels[i + 1], 255);
        }
    }
    for (Resource* resource : { image, readbacks[0], readbacks[1] })
        EXPECT_EQ(device->freeResource(resource), RecluseResult_Ok);
}

TEST_F(VulkanPipelineTest, AsyncComputeSynchronizesWithGraphicsQueue)
{
    if (!initializeDevice(false, false, true))
        GTEST_SKIP() << "Vulkan validation is unavailable.";
    auto windowDeleter = [](Window* window) { if (window) Window::destroy(window); };
    std::unique_ptr<Window, decltype(windowDeleter)> window(
        Window::create("Async compute Mandelbrot", 0, 0, 640, 480), windowDeleter);
    if (!window) GTEST_SKIP() << "Window system is unavailable.";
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
    const uint32_t width = actual.renderWidth, height = actual.renderHeight;

    DescriptorTableLayout computeEntries[] = {
        { DescriptorType_ConstantBuffer, ResourceViewDimension_Buffer, 0, 0, 1 },
        { DescriptorType_UnorderedAccess, ResourceViewDimension_2D, 0, 0, 1 }
    };
    DescriptorLayoutHandle computeLayout = device->createDescriptorLayout(computeEntries, 2);
    ASSERT_TRUE(computeLayout.isValid());
    PipelineDescription compute(PipelineType_Compute);
    compute.layoutHandle = computeLayout;
    compute.info.compute.cs = makeShaderDescription(mandelbrotShader, sizeof(mandelbrotShader));
    Pipeline computePipeline = device->createPipeline(compute);
    ASSERT_TRUE(computePipeline.isValid());

    DescriptorTableLayout presentEntries[] = {
        { DescriptorType_ShaderResource, ResourceViewDimension_2D, 0, 0, 1 },
        { DescriptorType_Sampler, ResourceViewDimension_Unknown, 0, 0, 1 }
    };
    DescriptorLayoutHandle presentLayout = device->createDescriptorLayout(presentEntries, 2);
    ASSERT_TRUE(presentLayout.isValid());
    PipelineDescription present(PipelineType_Graphics);
    present.layoutHandle = presentLayout;
    present.info.graphics.vs = makeShaderDescription(descriptorDrawVertexShader, sizeof(descriptorDrawVertexShader));
    present.info.graphics.ps = makeShaderDescription(rayBoxPresentShader, sizeof(rayBoxPresentShader));
    present.info.graphics.numColorAttachments = 1;
    present.info.graphics.colorAttachmentFormats[0] = actual.format;
    present.info.graphics.topology = Topology_TriangleList;
    Pipeline presentPipeline = device->createPipeline(present);
    ASSERT_TRUE(presentPipeline.isValid());

    // One image per frame in flight.
    Resource::Description imageDescription = {};
    imageDescription.type = ResourceType_Texture2D;
    imageDescription.width = width;
    imageDescription.height = height;
    imageDescription.depthOrArraySize = 1;
    imageDescription.format = ResourceFormat_R8G8B8A8_Unorm;
    imageDescription.usage = static_cast<ResourceUsage>(
        ResourceUsage_UnorderedAccess | ResourceUsage_ShaderResource | ResourceUsage_RenderTarget);
    ResourceViewDescription view = {};
    view.dimension = ResourceViewDimension_2D;
    view.format = imageDescription.format;
    view.texture.mipLevelCount = 1;
    view.texture.arrayLayerCount = 1;
    Resource* images[2] = {};
    ResourceView storageViews[2] = {}, sampledViews[2] = {}, targetViews[2] = {};
    for (U32 slot = 0; slot < 2; ++slot)
    {
        images[slot] = device->createResource(imageDescription);
        ASSERT_NE(images[slot], nullptr);
        view.type = ResourceViewType_UnorderedAccess;
        storageViews[slot] = images[slot]->asView(view);
        view.type = ResourceViewType_ShaderResource;
        sampledViews[slot] = images[slot]->asView(view);
        view.type = ResourceViewType_RenderTarget;
        targetViews[slot] = images[slot]->asView(view);
        ASSERT_NE(storageViews[slot], 0u);
        ASSERT_NE(sampledViews[slot], 0u);
        ASSERT_NE(targetViews[slot], 0u);
    }
    const float depths[] = { 0.0f, 0.5f, 1.0f };
    const U32 imageBytes = width * height * 4;
    Resource* readbacks[3] = {};
    for (auto& readback : readbacks)
    {
        readback = device->createResource(copyBufferDescription(imageBytes, ResourceMemoryUsage_Readback));
        ASSERT_NE(readback, nullptr);
    }
    SamplerId sampler = device->createSampler({});
    ASSERT_NE(sampler, 0u);

    FrameProcess::Description frameDescription = {};
    frameDescription.maxFramesInFlight = 2;
    frameDescription.numCommandListJobThreads = 2;
    frameProcess = device->createFrameProcess(frameDescription);
    ASSERT_NE(frameProcess, nullptr);
    EXPECT_EQ(frameProcess->waitForQueue(CommandQueueType_Graphics, CommandQueueType_Compute), RecluseResult_Failed)
        << "Queue waits need an active frame.";

    auto recordMandelbrot = [&](CommandList& list, U32 slot, float depth)
    {
        const MandelbrotView constants = mandelbrotViewAt(depth);
        ResourceView table[] = { list.allocateConstantBuffer(&constants, sizeof(constants)), storageViews[slot] };
        list.transition(images[slot], ResourceState_UnorderedAccess);
        list.bindPipeline(computePipeline);
        list.bindResourceTable(table, sizeof(table));
        list.dispatch((width + 7) / 8, (height + 7) / 8, 1);
    };

    auto submit = [&](CommandQueueType queue, CommandList& list)
    {
        CommandList* lists[] = { &list };
        return frameProcess->submitCommandLists(queue, lists, 1);
    };

    // Pass one image back and forth between the queues, with no CPU waits in between:
    // graphics clears it, async compute draws over it, and graphics copies the result out.
    memory_arena arena(R_MB(32));
    {
        std::vector<std::unique_ptr<CommandList>> lists;
        auto beginList = [&]() -> CommandList&
        {
            lists.emplace_back(new CommandList(arena, R_KB(64), R_KB(16)));
            lists.back()->begin();
            return *lists.back();
        };
        frameProcess->beginFrame({});
        EXPECT_EQ(frameProcess->waitForQueue(static_cast<CommandQueueType>(99), CommandQueueType_Compute), RecluseResult_InvalidArgs);
        for (U32 i = 0; i < 3; ++i)
        {
            CommandList& clear = beginList();
            float red[4] = { 1, 0, 0, 1 };
            clear.transition(images[0], ResourceState_RenderTarget);
            clear.bindRenderTargets(&targetViews[0], 1);
            clear.clearRenderTarget(0, red, { 0, 0, float(width), float(height) });
            clear.end();
            ASSERT_EQ(submit(CommandQueueType_Graphics, clear), RecluseResult_Ok);

            ASSERT_EQ(frameProcess->waitForQueue(CommandQueueType_Compute, CommandQueueType_Graphics), RecluseResult_Ok);
            CommandList& draw = beginList();
            recordMandelbrot(draw, 0, depths[i]);
            draw.end();
            ASSERT_EQ(submit(CommandQueueType_Compute, draw), RecluseResult_Ok);

            ASSERT_EQ(frameProcess->waitForQueue(CommandQueueType_Graphics, CommandQueueType_Compute), RecluseResult_Ok);
            CommandList& copy = beginList();
            copy.transition(images[0], ResourceState_CopySource);
            copy.transition(readbacks[i], ResourceState_CopyDestination);
            copy.copyResource(readbacks[i], images[0]);
            copy.end();
            ASSERT_EQ(submit(CommandQueueType_Graphics, copy), RecluseResult_Ok);
        }
        ASSERT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
        ASSERT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);
    }
    for (U32 i = 0; i < 3; ++i)
    {
        const auto pixels = readBack(readbacks[i], imageBytes);
        ASSERT_EQ(pixels.size(), imageBytes);
        EXPECT_GT(mandelbrotMatchingFraction(pixels, mandelbrotViewAt(depths[i]), width, height), 0.98f)
            << "Graphics did not see the async compute result of round trip " << i;
    }

    // Animate with two frames in flight, synchronizing only on the GPU.
    CommandList computeLists[2] = { CommandList(arena, R_KB(64), R_KB(16)), CommandList(arena, R_KB(64), R_KB(16)) };
    CommandList graphicsLists[2] = { CommandList(arena, R_KB(64), R_KB(16)), CommandList(arena, R_KB(64), R_KB(16)) };
    const auto start = std::chrono::steady_clock::now();
    uint frames = 0;
    float elapsed = 0.0f;
    while (elapsed < 3.0f && !window->shouldClose())
    {
        pollEvents();
        elapsed = std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count();
        if (window->isMinimized()) { std::this_thread::sleep_for(std::chrono::milliseconds(10)); continue; }
        const U32 slot = frames % 2;
        FrameProcess::FrameDescription frame = {};
        frame.swapchain = swapchain.get();
        frameProcess->beginFrame(frame);

        CommandList& computeList = computeLists[slot];
        computeList.reset();
        computeList.begin();
        recordMandelbrot(computeList, slot, std::min(elapsed / 3.0f, 1.0f));
        computeList.end();
        ASSERT_EQ(submit(CommandQueueType_Compute, computeList), RecluseResult_Ok);
        ASSERT_EQ(frameProcess->waitForQueue(CommandQueueType_Graphics, CommandQueueType_Compute), RecluseResult_Ok);

        Resource* backbuffer = swapchain->currentBackbuffer();
        view.type = ResourceViewType_RenderTarget;
        view.format = actual.format;
        ResourceView target = backbuffer->asView(view);
        ASSERT_NE(target, 0u);
        CommandList& list = graphicsLists[slot];
        list.reset();
        list.begin();
        list.transition(images[slot], ResourceState_ShaderResource);
        list.transition(backbuffer, ResourceState_RenderTarget);
        list.bindRenderTargets(&target, 1);
        list.setViewport({0, 0, float(width), float(height), 0, 1});
        list.setScissor({0, 0, float(width), float(height)});
        list.bindPipeline(presentPipeline);
        list.bindResourceTable(&sampledViews[slot], sizeof(sampledViews[slot]));
        list.bindSamplerTable(&sampler, sizeof(sampler));
        list.drawInstanced(3, 1, 0, 0);
        list.transition(backbuffer, ResourceState_Present);
        list.end();
        ASSERT_EQ(submit(CommandQueueType_Graphics, list), RecluseResult_Ok);
        ASSERT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
        ++frames;
    }
    EXPECT_GT(frames, 2u);
    ASSERT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);

    for (Resource* resource : { images[0], images[1], readbacks[0], readbacks[1], readbacks[2] })
        EXPECT_EQ(device->freeResource(resource), RecluseResult_Ok);
    EXPECT_EQ(device->freeSampler(sampler), RecluseResult_Ok);
    EXPECT_EQ(device->freePipeline(computePipeline), RecluseResult_Ok);
    EXPECT_EQ(device->freePipeline(presentPipeline), RecluseResult_Ok);
    EXPECT_EQ(device->freeDescriptorLayout(computeLayout), RecluseResult_Ok);
    EXPECT_EQ(device->freeDescriptorLayout(presentLayout), RecluseResult_Ok);
}

TEST_F(VulkanPipelineTest, RotatingIndexedBox)
{
    runRotatingBox(false);
}

TEST_F(VulkanPipelineTest, RotatingMeshBox)
{
    runRotatingBox(true);
}

TEST_F(VulkanPipelineTest, RayTracedPrimitivesCastShadows)
{
    if (!initializeDevice(false, true, true))
        GTEST_SKIP() << "Vulkan validation or ray tracing pipeline support is unavailable.";
    auto windowDeleter = [](Window* window) { if (window) Window::destroy(window); };
    std::unique_ptr<Window, decltype(windowDeleter)> window(
        Window::create("Ray traced primitives and shadows", 0, 0, 800, 600), windowDeleter);
    if (!window) GTEST_SKIP() << "Window system is unavailable.";
    window->setToCenter();
    window->show();
    Swapchain::Description swapchainDescription = {};
    swapchainDescription.renderWidth = window->getWidth();
    swapchainDescription.renderHeight = window->getHeight();
    swapchainDescription.format = ResourceFormat_R8G8B8A8_Unorm;
    swapchainDescription.numFrames = 2;
    swapchainDescription.presentMode = Swapchain::PresentMode_VSync;
    swapchainDescription.windowHandle = window->getNativeHandle();
    auto swapchainDeleter = [this](Swapchain* value) { if (value) device->freeSwapchain(value); };
    std::unique_ptr<Swapchain, decltype(swapchainDeleter)> swapchain(device->createSwapchain(swapchainDescription), swapchainDeleter);
    ASSERT_NE(swapchain, nullptr);
    ASSERT_TRUE(swapchain->isValid());
    const auto actual = swapchain->getDescription();
    const U32 width = actual.renderWidth, height = actual.renderHeight;
    const U32 pixelCount = width * height, readbackBytes = pixelCount * sizeof(U32);

    std::vector<PhongVertex> vertices;
    std::vector<U16> indices;
    Mesh meshes[4];
    meshes[0] = beginMesh(vertices, indices);
    appendGrid(vertices, indices, meshes[0], 1, 1, [](float u, float v) {
        return PhongVertex { { (u * 2 - 1) * 8, 0, (v * 2 - 1) * 8 }, { 0, 1, 0 }, { u, v } };
    });
    meshes[1] = appendBox(vertices, indices, 0.65f);
    meshes[2] = appendSphere(vertices, indices, 0.65f);
    meshes[3] = appendTorus(vertices, indices, 0.6f, 0.24f);
    Resource::Description buffer = {};
    buffer.type = ResourceType_Buffer;
    buffer.memoryUsage = ResourceMemoryUsage_Dynamic;
    buffer.usage = ResourceUsage_AccelerationStructureBuildInput;
    buffer.width = static_cast<U32>(vertices.size() * sizeof(PhongVertex));
    Resource* vertexBuffer = device->createResource(buffer, vertices.data(), buffer.width);
    ASSERT_NE(vertexBuffer, nullptr);
    buffer.width = static_cast<U32>(indices.size() * sizeof(U16));
    Resource* indexBuffer = device->createResource(buffer, indices.data(), buffer.width);
    ASSERT_NE(indexBuffer, nullptr);

    AccelerationStructureTriangles geometries[4] = {};
    AccelerationStructure* bottom[4] = {};
    for (U32 i = 0; i < 4; ++i)
    {
        auto& geometry = geometries[i];
        geometry.vertices = vertexBuffer;
        geometry.vertexOffsetBytes = U64(meshes[i].vertexOffset) * sizeof(PhongVertex);
        geometry.vertexCount = (i == 3 ? static_cast<U32>(vertices.size()) : meshes[i + 1].vertexOffset) - meshes[i].vertexOffset;
        geometry.vertexStrideBytes = sizeof(PhongVertex);
        geometry.indices = indexBuffer;
        geometry.indexOffsetBytes = U64(meshes[i].firstIndex) * sizeof(U16);
        geometry.indexCount = meshes[i].indexCount;
        geometry.indexType = IndexType_Unsigned16;
        geometry.flags = AccelerationStructureGeometryFlags_Opaque;
        AccelerationStructureDescription description = {};
        description.geometries = &geometry;
        description.geometryCount = 1;
        bottom[i] = device->createAccelerationStructure(description);
        ASSERT_NE(bottom[i], nullptr);
    }
    AccelerationStructureDescription topDescription = {};
    topDescription.type = AccelerationStructureType_TopLevel;
    topDescription.flags = AccelerationStructureBuildFlags_AllowUpdate;
    topDescription.maxInstanceCount = 7;
    AccelerationStructure* top = device->createAccelerationStructure(topDescription);
    ASSERT_NE(top, nullptr);
    AccelerationStructureInstance instances[7] = {};
    const float positions[7][3] = {
        { 0, 0, 0 }, { -2.35f, 0.65f, -1.4f }, { -2.65f, 0.65f, 2.0f },
        { 0, 0.65f, -1.4f }, { 0, 0.65f, 2.0f },
        { 2.35f, 0.24f, -1.4f }, { 2.65f, 0.24f, 2.0f }
    };
    for (U32 i = 0; i < 7; ++i)
    {
        instances[i].bottomLevel = bottom[i == 0 ? 0 : (i + 1) / 2];
        for (U32 axis = 0; axis < 3; ++axis)
        {
            instances[i].transform[axis][axis] = 1;
            instances[i].transform[axis][3] = positions[i][axis];
        }
        instances[i].instanceId = i + 1;
        instances[i].flags = AccelerationStructureInstanceFlags_DisableTriangleCulling;
    }
    auto animateInstances = [&](float time)
    {
        for (U32 i = 1; i < 7; ++i)
        {
            const float phase = float(i) * 0.7f;
            const float angle = time * (0.5f + 0.1f * float(i));
            const float c = std::cos(angle), s = std::sin(angle);
            instances[i].transform[0][0] = c;
            instances[i].transform[0][2] = s;
            instances[i].transform[2][0] = -s;
            instances[i].transform[2][2] = c;
            instances[i].transform[0][3] = positions[i][0] + 0.45f * (std::sin(time + phase) - std::sin(phase));
            instances[i].transform[1][3] = positions[i][1] + 0.15f * (1.0f - std::cos(time * 1.2f));
            instances[i].transform[2][3] = positions[i][2] + 0.4f * std::sin(time * 0.8f);
        }
    };

    DescriptorTableLayout rayEntries[] = {
        { DescriptorType_ShaderResource, ResourceViewDimension_RayTraceAccelerationStructure, 0, 0, 1 },
        { DescriptorType_UnorderedAccess, ResourceViewDimension_2D, 0, 0, 1 },
        { DescriptorType_UnorderedAccess, ResourceViewDimension_Buffer, 0, 0, 1 }
    };
    DescriptorLayoutHandle rayLayout = device->createDescriptorLayout(rayEntries, 3);
    ASSERT_TRUE(rayLayout.isValid());
    PipelineDescription ray(PipelineType_RayTrace);
    ray.layoutHandle = rayLayout;
    ray.info.raytrace.raygen = makeShaderDescription(raySceneRaygenShader, sizeof(raySceneRaygenShader));
    ray.info.raytrace.miss = makeShaderDescription(raySceneMissShader, sizeof(raySceneMissShader));
    ray.info.raytrace.closesthit = makeShaderDescription(raySceneClosestHitShader, sizeof(raySceneClosestHitShader));
    ray.info.raytrace.maxRecursionDepth = 1;
    Pipeline rayPipeline = device->createPipeline(ray);
    ASSERT_TRUE(rayPipeline.isValid());
    DescriptorTableLayout presentEntries[] = {
        { DescriptorType_ShaderResource, ResourceViewDimension_2D, 0, 0, 1 },
        { DescriptorType_Sampler, ResourceViewDimension_Unknown, 0, 0, 1 }
    };
    DescriptorLayoutHandle presentLayout = device->createDescriptorLayout(presentEntries, 2);
    ASSERT_TRUE(presentLayout.isValid());
    PipelineDescription present(PipelineType_Graphics);
    present.layoutHandle = presentLayout;
    present.info.graphics.vs = makeShaderDescription(descriptorDrawVertexShader, sizeof(descriptorDrawVertexShader));
    present.info.graphics.ps = makeShaderDescription(rayBoxPresentShader, sizeof(rayBoxPresentShader));
    present.info.graphics.numColorAttachments = 1;
    present.info.graphics.colorAttachmentFormats[0] = actual.format;
    present.info.graphics.topology = Topology_TriangleList;
    Pipeline presentPipeline = device->createPipeline(present);
    ASSERT_TRUE(presentPipeline.isValid());

    Resource::Description imageDescription = {};
    imageDescription.type = ResourceType_Texture2D;
    imageDescription.width = width;
    imageDescription.height = height;
    imageDescription.depthOrArraySize = 1;
    imageDescription.format = ResourceFormat_R8G8B8A8_Unorm;
    imageDescription.usage = static_cast<ResourceUsage>(ResourceUsage_UnorderedAccess | ResourceUsage_ShaderResource);
    Resource* image = device->createResource(imageDescription);
    ASSERT_NE(image, nullptr);
    ResourceViewDescription imageView = {};
    imageView.type = ResourceViewType_UnorderedAccess;
    imageView.dimension = ResourceViewDimension_2D;
    imageView.format = imageDescription.format;
    imageView.texture.mipLevelCount = 1;
    imageView.texture.arrayLayerCount = 1;
    ResourceView storageView = image->asView(imageView);
    imageView.type = ResourceViewType_ShaderResource;
    ResourceView sampledView = image->asView(imageView);
    ASSERT_NE(storageView, 0u);
    ASSERT_NE(sampledView, 0u);
    buffer.width = readbackBytes;
    buffer.memoryUsage = ResourceMemoryUsage_Readback;
    buffer.usage = ResourceUsage_UnorderedAccess;
    Resource* metadata = device->createResource(buffer);
    Resource* imageReadback = device->createResource(copyBufferDescription(readbackBytes, ResourceMemoryUsage_Readback));
    ASSERT_NE(metadata, nullptr);
    ASSERT_NE(imageReadback, nullptr);
    ResourceViewDescription metadataView = {};
    metadataView.type = ResourceViewType_UnorderedAccess;
    metadataView.dimension = ResourceViewDimension_Buffer;
    metadataView.format = ResourceFormat_R32_Uint;
    metadataView.buffer.numElements = pixelCount;
    ResourceView rayViews[] = { top->asView(), storageView, metadata->asView(metadataView) };
    for (ResourceView view : rayViews) ASSERT_NE(view, 0u);
    SamplerId sampler = device->createSampler({});
    ASSERT_NE(sampler, 0u);
    FrameProcess::Description frameDescription = {};
    frameDescription.maxFramesInFlight = 2;
    frameDescription.numCommandListJobThreads = 1;
    frameProcess = device->createFrameProcess(frameDescription);
    ASSERT_NE(frameProcess, nullptr);
    memory_arena arena(R_MB(16));
    CommandList list(arena);
    CommandList* lists[] = { &list };
    std::vector<uint8_t> images[3], hits[3];
    for (U32 pass = 0; pass < 4; ++pass)
    {
        if (pass) list.reset();
        for (U32 i = 1; i < 7; ++i) instances[i].mask = pass == 1 ? 0 : 0xff;
        if (pass == 3) animateInstances(1.6f);
        list.begin();
        if (!pass)
            for (U32 i = 0; i < 4; ++i)
                ASSERT_EQ(list.buildBottomLevelAccelerationStructure(bottom[i], &geometries[i], 1), RecluseResult_Ok);
        ASSERT_EQ(list.buildTopLevelAccelerationStructure(top, instances, 7, pass != 0), RecluseResult_Ok);
        list.transition(image, ResourceState_UnorderedAccess);
        list.transition(metadata, ResourceState_UnorderedAccess);
        list.bindPipeline(rayPipeline);
        list.bindResourceTable(rayViews, sizeof(rayViews));
        list.dispatchRays(width, height, 1);
        if (pass != 2)
        {
            list.transition(image, ResourceState_CopySource);
            list.transition(imageReadback, ResourceState_CopyDestination);
            list.copyResource(imageReadback, image);
        }
        else
            list.transition(image, ResourceState_ShaderResource);
        list.end();
        frameProcess->beginFrame({});
        ASSERT_EQ(frameProcess->submitCommandLists(CommandQueueType_Graphics, lists, 1), RecluseResult_Ok);
        ASSERT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
        ASSERT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);
        if (pass != 2)
        {
            const U32 result = pass == 3 ? 2 : pass;
            images[result] = readBack(imageReadback, readbackBytes);
            hits[result] = readBack(metadata, readbackBytes);
            ASSERT_EQ(images[result].size(), readbackBytes);
            ASSERT_EQ(hits[result].size(), readbackBytes);
        }
    }
    U32 hitCounts[8] = {}, visiblePixels[8] = {}, movedPixels[8] = {};
    U32 planeShadowsRemoved = 0, brighterShadows = 0, highlights = 0, movedShadows = 0;
    U32 minimumDiffuse[8], maximumDiffuse[8] = {}, minimumBrightness[8], maximumBrightness[8] = {};
    std::fill(std::begin(minimumDiffuse), std::end(minimumDiffuse), 255u);
    std::fill(std::begin(minimumBrightness), std::end(minimumBrightness), 765u);
    const float colorSum[8] = { 0, 0.55f + 0.57f + 0.60f, 0.85f + 0.20f + 0.16f,
        0.90f + 0.53f + 0.12f, 0.16f + 0.48f + 0.90f, 0.18f + 0.75f + 0.40f,
        0.67f + 0.26f + 0.82f, 0.12f + 0.72f + 0.74f };
    for (U32 pixel = 0; pixel < pixelCount; ++pixel)
    {
        U32 original = 0, unoccluded = 0, moved = 0;
        std::memcpy(&original, &hits[0][pixel * sizeof(U32)], sizeof(U32));
        std::memcpy(&unoccluded, &hits[1][pixel * sizeof(U32)], sizeof(U32));
        std::memcpy(&moved, &hits[2][pixel * sizeof(U32)], sizeof(U32));
        const U32 id = original & 0xff;
        ASSERT_LT(id, 8u);
        const U32 movedId = moved & 0xff;
        ASSERT_LT(movedId, 8u);
        if (id >= 2 && movedId != id) ++movedPixels[id];
        if (id == 1 && movedId == 1 && ((original ^ moved) & 0x100)) ++movedShadows;
        ++hitCounts[id];
        const U32 diffuse = (original >> 16) & 0xff;
        minimumDiffuse[id] = std::min(minimumDiffuse[id], diffuse);
        maximumDiffuse[id] = std::max(maximumDiffuse[id], diffuse);
        const U32 brightness = U32(images[0][pixel * 4]) + images[0][pixel * 4 + 1] + images[0][pixel * 4 + 2];
        minimumBrightness[id] = std::min(minimumBrightness[id], brightness);
        maximumBrightness[id] = std::max(maximumBrightness[id], brightness);
        if (brightness > 30) ++visiblePixels[id];
        if (id && float(brightness) > colorSum[id] * (0.16f * 255.0f + 0.84f * diffuse) + 15.0f)
            ++highlights;
        if (id == 1 && (original & 0x100) && (unoccluded & 0xff) == 1 && !(unoccluded & 0x100))
        {
            ++planeShadowsRemoved;
            U32 before = 0, after = 0;
            for (U32 channel = 0; channel < 3; ++channel)
            {
                before += images[0][pixel * 4 + channel];
                after += images[1][pixel * 4 + channel];
            }
            if (after > before + 15) ++brighterShadows;
        }
    }
    EXPECT_GT(hitCounts[0], 100u) << "Background rays must miss.";
    for (U32 id = 1; id < 8; ++id)
    {
        EXPECT_GT(hitCounts[id], 100u) << "Instance " << id << " is not hit.";
        EXPECT_GT(visiblePixels[id], 100u) << "Instance " << id << " is not visible in the image.";
    }
    EXPECT_GT(maximumDiffuse[4], minimumDiffuse[4] + 20u) << "Sphere lighting should vary with its normal.";
    EXPECT_GT(maximumDiffuse[6], minimumDiffuse[6] + 20u) << "Torus lighting should vary with its normal.";
    EXPECT_GT(maximumBrightness[4], minimumBrightness[4] + 30u) << "Sphere pixels should reflect the lighting.";
    EXPECT_GT(maximumBrightness[6], minimumBrightness[6] + 30u) << "Torus pixels should reflect the lighting.";
    EXPECT_GT(highlights, 20u) << "The rendered image should contain Phong specular highlights.";
    EXPECT_GT(planeShadowsRemoved, 100u) << "Removing the objects should remove their plane shadows.";
    EXPECT_GT(brighterShadows, 100u) << "Removing occluders should brighten the shadowed plane.";
    for (U32 id = 2; id < 8; ++id)
        EXPECT_GT(movedPixels[id], 20u) << "Instance " << id << " should move in the ray-traced image.";
    EXPECT_GT(movedShadows, 20u) << "Moving the instances should move their plane shadows.";

    const auto start = std::chrono::steady_clock::now();
    U32 frames = 0;
    std::vector<uint8_t> animatedHits;
    while (std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count() < 3.0f && !window->shouldClose())
    {
        pollEvents();
        if (window->isMinimized()) { std::this_thread::sleep_for(std::chrono::milliseconds(10)); continue; }
        FrameProcess::FrameDescription frame = {};
        frame.swapchain = swapchain.get();
        frameProcess->beginFrame(frame);
        Resource* backbuffer = swapchain->currentBackbuffer();
        imageView.type = ResourceViewType_RenderTarget;
        imageView.format = actual.format;
        ResourceView target = backbuffer->asView(imageView);
        ASSERT_NE(target, 0u);
        const float elapsed = std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count();
        animateInstances(elapsed);
        list.reset();
        list.begin();
        ASSERT_EQ(list.buildTopLevelAccelerationStructure(top, instances, 7, true), RecluseResult_Ok);
        list.transition(image, ResourceState_UnorderedAccess);
        list.transition(metadata, ResourceState_UnorderedAccess);
        list.bindPipeline(rayPipeline);
        list.bindResourceTable(rayViews, sizeof(rayViews));
        list.dispatchRays(width, height, 1);
        list.transition(image, ResourceState_ShaderResource);
        list.transition(backbuffer, ResourceState_RenderTarget);
        list.bindRenderTargets(&target, 1);
        list.setViewport({ 0, 0, float(width), float(height), 0, 1 });
        list.setScissor({ 0, 0, float(width), float(height) });
        list.bindPipeline(presentPipeline);
        list.bindResourceTable(&sampledView, sizeof(sampledView));
        list.bindSamplerTable(&sampler, sizeof(sampler));
        list.drawInstanced(3, 1, 0, 0);
        list.transition(backbuffer, ResourceState_Present);
        list.end();
        ASSERT_EQ(frameProcess->submitCommandLists(CommandQueueType_Graphics, lists, 1), RecluseResult_Ok);
        ASSERT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
        ASSERT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);
        if (animatedHits.empty() && elapsed >= 1.0f)
            animatedHits = readBack(metadata, readbackBytes);
        ++frames;
    }
    EXPECT_GT(frames, 1u);
    ASSERT_EQ(animatedHits.size(), readbackBytes);
    U32 animatedMovedPixels[8] = {}, animatedMovedShadows = 0;
    for (U32 pixel = 0; pixel < pixelCount; ++pixel)
    {
        U32 original = 0, animated = 0;
        std::memcpy(&original, &hits[0][pixel * sizeof(U32)], sizeof(U32));
        std::memcpy(&animated, &animatedHits[pixel * sizeof(U32)], sizeof(U32));
        const U32 id = original & 0xff, animatedId = animated & 0xff;
        ASSERT_LT(animatedId, 8u);
        if (id >= 2 && animatedId != id) ++animatedMovedPixels[id];
        if (id == 1 && animatedId == 1 && ((original ^ animated) & 0x100)) ++animatedMovedShadows;
    }
    for (U32 id = 2; id < 8; ++id)
        EXPECT_GT(animatedMovedPixels[id], 20u) << "Instance " << id << " should move during presentation.";
    EXPECT_GT(animatedMovedShadows, 20u) << "Shadows should move during presentation.";
    EXPECT_EQ(device->freeAccelerationStructure(top), RecluseResult_Ok);
    for (AccelerationStructure* structure : bottom) EXPECT_EQ(device->freeAccelerationStructure(structure), RecluseResult_Ok);
    for (Resource* resource : { vertexBuffer, indexBuffer, image, metadata, imageReadback })
        EXPECT_EQ(device->freeResource(resource), RecluseResult_Ok);
    EXPECT_EQ(device->freeSampler(sampler), RecluseResult_Ok);
    EXPECT_EQ(device->freePipeline(rayPipeline), RecluseResult_Ok);
    EXPECT_EQ(device->freePipeline(presentPipeline), RecluseResult_Ok);
    EXPECT_EQ(device->freeDescriptorLayout(rayLayout), RecluseResult_Ok);
    EXPECT_EQ(device->freeDescriptorLayout(presentLayout), RecluseResult_Ok);
}

TEST_F(VulkanPipelineTest, RayTracedAnimatedTorusRefraction)
{
    if (!initializeDevice(false, true, true))
        GTEST_SKIP() << "Vulkan validation or ray tracing pipeline support is unavailable.";
    auto windowDeleter = [](Window* window) { if (window) Window::destroy(window); };
    std::unique_ptr<Window, decltype(windowDeleter)> window(
        Window::create("Ray traced refraction", 0, 0, 800, 600), windowDeleter);
    if (!window) GTEST_SKIP() << "Window system is unavailable.";
    window->setToCenter();
    window->show();
    Swapchain::Description swapchainDescription = {};
    swapchainDescription.renderWidth = window->getWidth();
    swapchainDescription.renderHeight = window->getHeight();
    swapchainDescription.format = ResourceFormat_R8G8B8A8_Unorm;
    swapchainDescription.numFrames = 2;
    swapchainDescription.presentMode = Swapchain::PresentMode_VSync;
    swapchainDescription.windowHandle = window->getNativeHandle();
    auto swapchainDeleter = [this](Swapchain* value) { if (value) device->freeSwapchain(value); };
    std::unique_ptr<Swapchain, decltype(swapchainDeleter)> swapchain(device->createSwapchain(swapchainDescription), swapchainDeleter);
    ASSERT_NE(swapchain, nullptr);
    ASSERT_TRUE(swapchain->isValid());
    const auto actual = swapchain->getDescription();
    const U32 width = actual.renderWidth, height = actual.renderHeight;
    const U32 pixelCount = width * height, readbackBytes = pixelCount * sizeof(U32);

    std::vector<PhongVertex> vertices;
    std::vector<U16> indices;
    Mesh meshes[2];
    appendPlaneAndTorus(vertices, indices, meshes);
    Resource::Description buffer = {};
    buffer.type = ResourceType_Buffer;
    buffer.memoryUsage = ResourceMemoryUsage_Dynamic;
    buffer.usage = ResourceUsage_AccelerationStructureBuildInput;
    buffer.width = static_cast<U32>(vertices.size() * sizeof(PhongVertex));
    Resource* vertexBuffer = device->createResource(buffer, vertices.data(), buffer.width);
    ASSERT_NE(vertexBuffer, nullptr);
    buffer.width = static_cast<U32>(indices.size() * sizeof(U16));
    Resource* indexBuffer = device->createResource(buffer, indices.data(), buffer.width);
    ASSERT_NE(indexBuffer, nullptr);

    AccelerationStructureTriangles geometries[2] = {};
    AccelerationStructure* bottom[2] = {};
    for (U32 i = 0; i < 2; ++i)
    {
        auto& geometry = geometries[i];
        geometry.vertices = vertexBuffer;
        geometry.vertexOffsetBytes = U64(meshes[i].vertexOffset) * sizeof(PhongVertex);
        geometry.vertexCount = (i == 1 ? static_cast<U32>(vertices.size()) : meshes[1].vertexOffset) - meshes[i].vertexOffset;
        geometry.vertexStrideBytes = sizeof(PhongVertex);
        geometry.indices = indexBuffer;
        geometry.indexOffsetBytes = U64(meshes[i].firstIndex) * sizeof(U16);
        geometry.indexCount = meshes[i].indexCount;
        geometry.indexType = IndexType_Unsigned16;
        geometry.flags = AccelerationStructureGeometryFlags_Opaque;
        AccelerationStructureDescription description = {};
        description.geometries = &geometry;
        description.geometryCount = 1;
        bottom[i] = device->createAccelerationStructure(description);
        ASSERT_NE(bottom[i], nullptr);
    }
    AccelerationStructureDescription topDescription = {};
    topDescription.type = AccelerationStructureType_TopLevel;
    topDescription.flags = AccelerationStructureBuildFlags_AllowUpdate;
    topDescription.maxInstanceCount = 2;
    AccelerationStructure* top = device->createAccelerationStructure(topDescription);
    ASSERT_NE(top, nullptr);
    AccelerationStructureInstance instances[2] = {};
    for (U32 i = 0; i < 2; ++i)
    {
        instances[i].bottomLevel = bottom[i];
        for (U32 axis = 0; axis < 3; ++axis)
            instances[i].transform[axis][axis] = 1;
        instances[i].instanceId = i + 1;
        instances[i].mask = 0xff;
        instances[i].flags = AccelerationStructureInstanceFlags_DisableTriangleCulling;
    }

    DescriptorTableLayout rayEntries[] = {
        { DescriptorType_ShaderResource, ResourceViewDimension_RayTraceAccelerationStructure, 0, 0, 1 },
        { DescriptorType_UnorderedAccess, ResourceViewDimension_2D, 0, 0, 1 },
        { DescriptorType_UnorderedAccess, ResourceViewDimension_Buffer, 0, 0, 1 },
        { DescriptorType_ConstantBuffer, ResourceViewDimension_Buffer, 0, 0, 1 }
    };
    DescriptorLayoutHandle rayLayout = device->createDescriptorLayout(rayEntries, 4);
    ASSERT_TRUE(rayLayout.isValid());
    PipelineDescription ray(PipelineType_RayTrace);
    ray.layoutHandle = rayLayout;
    ray.info.raytrace.raygen = makeShaderDescription(refractionRaygenShader, sizeof(refractionRaygenShader));
    ray.info.raytrace.miss = makeShaderDescription(raySceneMissShader, sizeof(raySceneMissShader));
    ray.info.raytrace.closesthit = makeShaderDescription(refractionClosestHitShader, sizeof(refractionClosestHitShader));
    ray.info.raytrace.maxRecursionDepth = 1;
    Pipeline rayPipeline = device->createPipeline(ray);
    ASSERT_TRUE(rayPipeline.isValid());
    DescriptorTableLayout presentEntries[] = {
        { DescriptorType_ShaderResource, ResourceViewDimension_2D, 0, 0, 1 },
        { DescriptorType_Sampler, ResourceViewDimension_Unknown, 0, 0, 1 }
    };
    DescriptorLayoutHandle presentLayout = device->createDescriptorLayout(presentEntries, 2);
    ASSERT_TRUE(presentLayout.isValid());
    PipelineDescription present(PipelineType_Graphics);
    present.layoutHandle = presentLayout;
    present.info.graphics.vs = makeShaderDescription(descriptorDrawVertexShader, sizeof(descriptorDrawVertexShader));
    present.info.graphics.ps = makeShaderDescription(rayBoxPresentShader, sizeof(rayBoxPresentShader));
    present.info.graphics.numColorAttachments = 1;
    present.info.graphics.colorAttachmentFormats[0] = actual.format;
    present.info.graphics.topology = Topology_TriangleList;
    Pipeline presentPipeline = device->createPipeline(present);
    ASSERT_TRUE(presentPipeline.isValid());

    Resource::Description imageDescription = {};
    imageDescription.type = ResourceType_Texture2D;
    imageDescription.width = width;
    imageDescription.height = height;
    imageDescription.depthOrArraySize = 1;
    imageDescription.format = ResourceFormat_R8G8B8A8_Unorm;
    imageDescription.usage = static_cast<ResourceUsage>(ResourceUsage_UnorderedAccess | ResourceUsage_ShaderResource);
    Resource* image = device->createResource(imageDescription);
    ASSERT_NE(image, nullptr);
    ResourceViewDescription imageView = {};
    imageView.type = ResourceViewType_UnorderedAccess;
    imageView.dimension = ResourceViewDimension_2D;
    imageView.format = imageDescription.format;
    imageView.texture.mipLevelCount = 1;
    imageView.texture.arrayLayerCount = 1;
    const ResourceView storageView = image->asView(imageView);
    imageView.type = ResourceViewType_ShaderResource;
    const ResourceView sampledView = image->asView(imageView);
    ASSERT_NE(storageView, 0u);
    ASSERT_NE(sampledView, 0u);
    buffer.width = readbackBytes;
    buffer.memoryUsage = ResourceMemoryUsage_Readback;
    buffer.usage = ResourceUsage_UnorderedAccess;
    Resource* metadata = device->createResource(buffer);
    Resource* imageReadback = device->createResource(copyBufferDescription(readbackBytes, ResourceMemoryUsage_Readback));
    ASSERT_NE(metadata, nullptr);
    ASSERT_NE(imageReadback, nullptr);
    ResourceViewDescription metadataViewDescription = {};
    metadataViewDescription.type = ResourceViewType_UnorderedAccess;
    metadataViewDescription.dimension = ResourceViewDimension_Buffer;
    metadataViewDescription.format = ResourceFormat_R32_Uint;
    metadataViewDescription.buffer.numElements = pixelCount;
    const ResourceView metadataView = metadata->asView(metadataViewDescription);
    const ResourceView sceneView = top->asView();
    ASSERT_NE(metadataView, 0u);
    ASSERT_NE(sceneView, 0u);
    SamplerId sampler = device->createSampler({});
    ASSERT_NE(sampler, 0u);
    FrameProcess::Description frameDescription = {};
    frameDescription.maxFramesInFlight = 2;
    frameDescription.numCommandListJobThreads = 1;
    frameProcess = device->createFrameProcess(frameDescription);
    ASSERT_NE(frameProcess, nullptr);
    memory_arena arena(R_MB(16));
    CommandList list(arena);
    CommandList* lists[] = { &list };

    // Matches the Glass constant block in RefractionScene.rgen.
    struct GlassConstants { float tint[4]; float indexOfRefraction; float specularStrength; float padding[2]; };
    const GlassConstants glass = { { 0.85f, 0.97f, 0.92f, 1 }, 1.5f, 0.8f, {} };
    const GlassConstants invisibleGlass = { { 1, 1, 1, 1 }, 1.0f, 0.0f, {} };

    bool built = false;
    const auto recordTrace = [&](float time, const GlassConstants& constants, bool showTorus)
    {
        torusTransform(time, instances[1].transform);
        instances[1].mask = showTorus ? 0xff : 0;
        if (!built)
            for (U32 i = 0; i < 2; ++i)
                ASSERT_EQ(list.buildBottomLevelAccelerationStructure(bottom[i], &geometries[i], 1), RecluseResult_Ok);
        ASSERT_EQ(list.buildTopLevelAccelerationStructure(top, instances, 2, built), RecluseResult_Ok);
        built = true;
        list.transition(image, ResourceState_UnorderedAccess);
        list.transition(metadata, ResourceState_UnorderedAccess);
        list.bindPipeline(rayPipeline);
        ResourceView table[] = { sceneView, storageView, metadataView,
            list.allocateConstantBuffer(&constants, sizeof(constants)) };
        list.bindResourceTable(table, sizeof(table));
        list.dispatchRays(width, height, 1);
    };

    enum { Refracted, Invisible, Hidden, Moved, PassCount };
    std::vector<uint8_t> images[PassCount], hits[PassCount];
    for (U32 pass = 0; pass < PassCount; ++pass)
    {
        list.reset();
        list.begin();
        recordTrace(pass == Moved ? 1.6f : 0.0f, pass == Invisible ? invisibleGlass : glass, pass != Hidden);
        list.transition(image, ResourceState_CopySource);
        list.transition(imageReadback, ResourceState_CopyDestination);
        list.copyResource(imageReadback, image);
        list.end();
        frameProcess->beginFrame({});
        ASSERT_EQ(frameProcess->submitCommandLists(CommandQueueType_Graphics, lists, 1), RecluseResult_Ok);
        ASSERT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
        ASSERT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);
        images[pass] = readBack(imageReadback, readbackBytes);
        hits[pass] = readBack(metadata, readbackBytes);
        ASSERT_EQ(images[pass].size(), readbackBytes);
        ASSERT_EQ(hits[pass].size(), readbackBytes);
    }

    U32 torusPixels = 0, bentPixels = 0, planeThroughTorus = 0, enteredAndLeft = 0;
    U32 unchangedByInvisibleGlass = 0, movedPixels = 0;
    for (U32 pixel = 0; pixel < pixelCount; ++pixel)
    {
        U32 refracted = 0, moved = 0;
        std::memcpy(&refracted, &hits[Refracted][pixel * sizeof(U32)], sizeof(U32));
        std::memcpy(&moved, &hits[Moved][pixel * sizeof(U32)], sizeof(U32));
        if (colorDifference(images[Invisible], images[Hidden], pixel) <= 2)
            ++unchangedByInvisibleGlass;
        if (((refracted & 0xff) == 2) != ((moved & 0xff) == 2))
            ++movedPixels;
        if ((refracted & 0xff) != 2)
            continue;
        ++torusPixels;
        if (((refracted >> 8) & 0xff) == 1)
            ++planeThroughTorus;
        if ((refracted >> 16) >= 2)
            ++enteredAndLeft;
        if (colorDifference(images[Refracted], images[Hidden], pixel) > 30)
            ++bentPixels;
    }
    EXPECT_GT(torusPixels, pixelCount / 20) << "The torus should cover part of the image.";
    EXPECT_GT(unchangedByInvisibleGlass, pixelCount / 1000 * 998)
        << "Glass with an index of refraction of one must be invisible.";
    EXPECT_GT(bentPixels, torusPixels * 3 / 10) << "Refraction should distort what is behind the torus.";
    EXPECT_GT(planeThroughTorus, torusPixels / 4) << "The plane should be visible through the torus.";
    EXPECT_GT(enteredAndLeft, torusPixels * 8 / 10) << "Rays should pass into and out of the glass.";
    EXPECT_GT(movedPixels, pixelCount / 50) << "The torus should move.";

    const auto start = std::chrono::steady_clock::now();
    U32 frames = 0;
    while (std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count() < 3.0f && !window->shouldClose())
    {
        pollEvents();
        if (window->isMinimized()) { std::this_thread::sleep_for(std::chrono::milliseconds(10)); continue; }
        FrameProcess::FrameDescription frame = {};
        frame.swapchain = swapchain.get();
        frameProcess->beginFrame(frame);
        Resource* backbuffer = swapchain->currentBackbuffer();
        imageView.type = ResourceViewType_RenderTarget;
        imageView.format = actual.format;
        ResourceView target = backbuffer->asView(imageView);
        ASSERT_NE(target, 0u);
        list.reset();
        list.begin();
        recordTrace(std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count(), glass, true);
        list.transition(image, ResourceState_ShaderResource);
        list.transition(backbuffer, ResourceState_RenderTarget);
        list.bindRenderTargets(&target, 1);
        list.setViewport({ 0, 0, float(width), float(height), 0, 1 });
        list.setScissor({ 0, 0, float(width), float(height) });
        list.bindPipeline(presentPipeline);
        list.bindResourceTable(const_cast<ResourceView*>(&sampledView), sizeof(sampledView));
        list.bindSamplerTable(&sampler, sizeof(sampler));
        list.drawInstanced(3, 1, 0, 0);
        list.transition(backbuffer, ResourceState_Present);
        list.end();
        ASSERT_EQ(frameProcess->submitCommandLists(CommandQueueType_Graphics, lists, 1), RecluseResult_Ok);
        ASSERT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
        ASSERT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);
        ++frames;
    }
    EXPECT_GT(frames, 1u);
    EXPECT_EQ(device->freeAccelerationStructure(top), RecluseResult_Ok);
    for (AccelerationStructure* structure : bottom) EXPECT_EQ(device->freeAccelerationStructure(structure), RecluseResult_Ok);
    for (Resource* resource : { vertexBuffer, indexBuffer, image, metadata, imageReadback })
        EXPECT_EQ(device->freeResource(resource), RecluseResult_Ok);
    EXPECT_EQ(device->freeSampler(sampler), RecluseResult_Ok);
    EXPECT_EQ(device->freePipeline(rayPipeline), RecluseResult_Ok);
    EXPECT_EQ(device->freePipeline(presentPipeline), RecluseResult_Ok);
    EXPECT_EQ(device->freeDescriptorLayout(rayLayout), RecluseResult_Ok);
    EXPECT_EQ(device->freeDescriptorLayout(presentLayout), RecluseResult_Ok);
}

TEST_F(VulkanPipelineTest, EnvironmentMappedAnimatedTorus)
{
    if (!initializeDevice(false, false, true))
        GTEST_SKIP() << "Vulkan device or validation layer is unavailable.";
    auto windowDeleter = [](Window* window) { if (window) Window::destroy(window); };
    std::unique_ptr<Window, decltype(windowDeleter)> window(
        Window::create("Cube map environment mapping", 0, 0, 800, 600), windowDeleter);
    if (!window) GTEST_SKIP() << "Window system is unavailable.";
    window->setToCenter();
    window->show();
    Swapchain::Description swapchainDescription = {};
    swapchainDescription.renderWidth = window->getWidth();
    swapchainDescription.renderHeight = window->getHeight();
    swapchainDescription.format = ResourceFormat_R8G8B8A8_Unorm;
    swapchainDescription.numFrames = 2;
    swapchainDescription.presentMode = Swapchain::PresentMode_VSync;
    swapchainDescription.windowHandle = window->getNativeHandle();
    auto swapchainDeleter = [this](Swapchain* value) { if (value) device->freeSwapchain(value); };
    std::unique_ptr<Swapchain, decltype(swapchainDeleter)> swapchain(device->createSwapchain(swapchainDescription), swapchainDeleter);
    ASSERT_NE(swapchain, nullptr);
    ASSERT_TRUE(swapchain->isValid());
    const auto actual = swapchain->getDescription();
    ASSERT_EQ(actual.format, ResourceFormat_R8G8B8A8_Unorm);
    const U32 width = actual.renderWidth, height = actual.renderHeight;
    const U32 pixelCount = width * height, readbackBytes = pixelCount * sizeof(U32);

    std::vector<PhongVertex> vertices;
    std::vector<U16> indices;
    Mesh meshes[2];
    appendPlaneAndTorus(vertices, indices, meshes);
    Resource::Description buffer = {};
    buffer.type = ResourceType_Buffer;
    buffer.memoryUsage = ResourceMemoryUsage_Dynamic;
    buffer.usage = ResourceUsage_VertexBuffer;
    buffer.width = static_cast<U32>(vertices.size() * sizeof(PhongVertex));
    Resource* vertexBuffer = device->createResource(buffer, vertices.data(), buffer.width);
    ASSERT_NE(vertexBuffer, nullptr);
    buffer.usage = ResourceUsage_IndexBuffer;
    buffer.width = static_cast<U32>(indices.size() * sizeof(U16));
    Resource* indexBuffer = device->createResource(buffer, indices.data(), buffer.width);
    ASSERT_NE(indexBuffer, nullptr);

    // The cube map faces are the six layers of a square texture.
    std::vector<uint8_t> faces;
    faces.reserve(size_t(kEnvironmentFaceSize) * kEnvironmentFaceSize * 4 * 6);
    for (U32 face = 0; face < 6; ++face)
        for (U32 y = 0; y < kEnvironmentFaceSize; ++y)
            for (U32 x = 0; x < kEnvironmentFaceSize; ++x)
            {
                const auto color = environmentColor(face,
                    (x + 0.5f) / kEnvironmentFaceSize, (y + 0.5f) / kEnvironmentFaceSize);
                faces.insert(faces.end(), { color[0], color[1], color[2], uint8_t(255) });
            }
    buffer.usage = static_cast<ResourceUsage>(0);
    buffer.width = static_cast<U32>(faces.size());
    Resource* staging = device->createResource(buffer, faces.data(), buffer.width);
    ASSERT_NE(staging, nullptr);
    Resource::Description cubeDescription = {};
    cubeDescription.type = ResourceType_Texture2D;
    cubeDescription.width = cubeDescription.height = kEnvironmentFaceSize;
    cubeDescription.depthOrArraySize = 6;
    cubeDescription.format = ResourceFormat_R8G8B8A8_Unorm;
    cubeDescription.usage = ResourceUsage_ShaderResource;
    Resource* cube = device->createResource(cubeDescription);
    ASSERT_NE(cube, nullptr);
    ASSERT_EQ(device->copyResource(cube, staging), RecluseResult_Ok);
    ResourceViewDescription cubeViewDescription = {};
    cubeViewDescription.type = ResourceViewType_ShaderResource;
    cubeViewDescription.dimension = ResourceViewDimension_Cube;
    cubeViewDescription.format = cubeDescription.format;
    cubeViewDescription.texture.mipLevelCount = 1;
    cubeViewDescription.texture.arrayLayerCount = 5;
    EXPECT_EQ(cube->asView(cubeViewDescription), 0u) << "A cube view needs exactly six layers.";
    cubeViewDescription.texture.arrayLayerCount = 6;
    const ResourceView cubeView = cube->asView(cubeViewDescription);
    ASSERT_NE(cubeView, 0u);
    SamplerDescription samplerDescription = {};
    samplerDescription.addressModeU = samplerDescription.addressModeV = samplerDescription.addressModeW = SamplerAddressMode_ClampToEdge;
    samplerDescription.magFilter = samplerDescription.minFilter = Filter_Linear;
    samplerDescription.mipMapMode = SamplerMipMapMode_Nearest;
    samplerDescription.compareOp = CompareOp_Never;
    const SamplerId sampler = device->createSampler(samplerDescription);
    ASSERT_NE(sampler, 0u);

    DescriptorTableLayout entries[] = {
        { DescriptorType_ConstantBuffer, ResourceViewDimension_Buffer, 0, 0, 1 },
        { DescriptorType_ShaderResource, ResourceViewDimension_Cube, 0, 0, 1 },
        { DescriptorType_Sampler, ResourceViewDimension_Unknown, 0, 0, 1 }
    };
    DescriptorLayoutHandle layout = device->createDescriptorLayout(entries, 3);
    ASSERT_TRUE(layout.isValid());
    VertexAttribute attributes[2] = {};
    attributes[0].location = 0;
    attributes[0].format = ResourceFormat_R32G32B32_Float;
    attributes[1].location = 1;
    attributes[1].offsetBytes = offsetof(PhongVertex, normal);
    attributes[1].format = ResourceFormat_R32G32B32_Float;
    VertexInputLayout inputLayout = {};
    inputLayout.numVertexBindings = 1;
    inputLayout.vertexBindings[0] = { 0, sizeof(PhongVertex), InputRate_PerVertex, attributes, 2 };
    RasterState raster = {};
    raster.cullMode = CullMode_None;
    raster.frontFace = FrontFace_Clockwise;
    raster.polygonMode = PolygonMode_Fill;
    raster.lineWidth = 1.0f;
    DepthStencil depthStencil = {};
    depthStencil.depthTestEnable = true;
    depthStencil.depthWriteEnable = true;
    depthStencil.depthCompareOp = CompareOp_Less;
    depthStencil.maxDepthBounds = 1.0f;
    PipelineDescription graphics(PipelineType_Graphics);
    graphics.layoutHandle = layout;
    graphics.info.graphics.vs = makeShaderDescription(environmentMapVertexShader, sizeof(environmentMapVertexShader));
    graphics.info.graphics.ps = makeShaderDescription(environmentMapFragmentShader, sizeof(environmentMapFragmentShader));
    graphics.info.graphics.numColorAttachments = 1;
    graphics.info.graphics.colorAttachmentFormats[0] = actual.format;
    graphics.info.graphics.vertexInputLayout = &inputLayout;
    graphics.info.graphics.rasterState = &raster;
    graphics.info.graphics.depthStencilState = &depthStencil;
    graphics.info.graphics.depthStencilFormat = ResourceFormat_D32_Float;
    graphics.info.graphics.topology = Topology_TriangleList;
    Pipeline meshPipeline = device->createPipeline(graphics);
    ASSERT_TRUE(meshPipeline.isValid());
    DepthStencil noDepth = depthStencil;
    noDepth.depthTestEnable = false;
    noDepth.depthWriteEnable = false;
    graphics.info.graphics.vs = makeShaderDescription(descriptorDrawVertexShader, sizeof(descriptorDrawVertexShader));
    graphics.info.graphics.ps = makeShaderDescription(environmentSkyFragmentShader, sizeof(environmentSkyFragmentShader));
    graphics.info.graphics.vertexInputLayout = nullptr;
    graphics.info.graphics.depthStencilState = &noDepth;
    Pipeline skyPipeline = device->createPipeline(graphics);
    ASSERT_TRUE(skyPipeline.isValid());

    Resource::Description targetDescription = cubeDescription;
    targetDescription.width = width;
    targetDescription.height = height;
    targetDescription.depthOrArraySize = 1;
    targetDescription.usage = ResourceUsage_RenderTarget;
    Resource* target = device->createResource(targetDescription);
    ASSERT_NE(target, nullptr);
    ResourceViewDescription targetViewDescription = cubeViewDescription;
    targetViewDescription.type = ResourceViewType_RenderTarget;
    targetViewDescription.dimension = ResourceViewDimension_2D;
    targetViewDescription.texture.arrayLayerCount = 1;
    const ResourceView targetView = target->asView(targetViewDescription);
    ASSERT_NE(targetView, 0u);
    Resource::Description depthDescription = targetDescription;
    depthDescription.format = ResourceFormat_D32_Float;
    depthDescription.usage = ResourceUsage_DepthStencil;
    Resource* depth = device->createResource(depthDescription);
    ASSERT_NE(depth, nullptr);
    ResourceViewDescription depthViewDescription = targetViewDescription;
    depthViewDescription.type = ResourceViewType_DepthStencil;
    depthViewDescription.format = depthDescription.format;
    const ResourceView depthView = depth->asView(depthViewDescription);
    ASSERT_NE(depthView, 0u);
    Resource* readback = device->createResource(copyBufferDescription(readbackBytes, ResourceMemoryUsage_Readback));
    ASSERT_NE(readback, nullptr);

    FrameProcess::Description frameDescription = {};
    frameDescription.maxFramesInFlight = 2;
    frameDescription.numCommandListJobThreads = 1;
    frameProcess = device->createFrameProcess(frameDescription);
    ASSERT_NE(frameProcess, nullptr);
    memory_arena arena(R_MB(16));
    CommandList list(arena);
    CommandList* lists[] = { &list };

    // Matches the Scene constant block in the environment shaders.
    struct SceneConstants { float model[3][4]; float position[4], right[4], up[4], forward[4], view[4]; };
    const Float3 camera = { 0, 4, -6.5f };
    const Float3 forward = normalize(Float3 { 0, 0.8f, 0 } - camera);
    const Float3 right = normalize(Float3 { forward.z, 0, -forward.x });
    const Float3 up = { forward.y * right.z - forward.z * right.y, forward.z * right.x - forward.x * right.z,
        forward.x * right.y - forward.y * right.x };
    const float tanHalfFov = 0.466307658f;
    constexpr float kFloorReflectivity = 0.25f;
    const SceneConstants view = { { { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 } },
        { camera.x, camera.y, camera.z, 1 }, { right.x, right.y, right.z, 0 }, { up.x, up.y, up.z, 0 },
        { forward.x, forward.y, forward.z, 0 }, { float(width), float(height), tanHalfFov, kFloorReflectivity } };

    const auto recordScene = [&](Resource* color, ResourceView colorView, float time)
    {
        const float clear[] = { 0, 0, 0, 1 };
        const float w = float(width), h = float(height);
        SceneConstants torus = view;
        torusTransform(time, torus.model);
        torus.view[3] = 1.0f;
        list.transition(cube, ResourceState_ShaderResource);
        list.transition(color, ResourceState_RenderTarget);
        list.transition(depth, ResourceState_DepthStencilWrite);
        list.bindRenderTargets(&colorView, 1, depthView);
        list.clearRenderTarget(0, clear, { 0, 0, w, h });
        list.clearDepthStencil(ClearFlag_Depth, 1.0f, 0, { 0, 0, w, h });
        list.setViewport({ 0, 0, w, h, 0, 1 });
        list.setScissor({ 0, 0, w, h });
        ResourceView planeTable[] = { list.allocateConstantBuffer(&view, sizeof(view)), cubeView };
        ResourceView torusTable[] = { list.allocateConstantBuffer(&torus, sizeof(torus)), cubeView };
        list.bindPipeline(skyPipeline);
        list.bindSamplerTable(const_cast<SamplerId*>(&sampler), sizeof(sampler));
        list.bindResourceTable(planeTable, sizeof(planeTable));
        list.drawInstanced(3, 1, 0, 0);
        list.bindPipeline(meshPipeline);
        list.bindVertexBuffer(0, vertexBuffer, 0);
        list.bindIndexBuffer(indexBuffer, IndexType_Unsigned16, 0);
        list.bindSamplerTable(const_cast<SamplerId*>(&sampler), sizeof(sampler));
        list.bindResourceTable(planeTable, sizeof(planeTable));
        list.drawIndexedInstanced(meshes[0].indexCount, 1, meshes[0].firstIndex, meshes[0].vertexOffset, 0);
        list.bindResourceTable(torusTable, sizeof(torusTable));
        list.drawIndexedInstanced(meshes[1].indexCount, 1, meshes[1].firstIndex, meshes[1].vertexOffset, 0);
    };

    const float times[2] = { 0.0f, 1.6f };
    std::vector<uint8_t> images[2];
    for (U32 pass = 0; pass < 2; ++pass)
    {
        list.reset();
        list.begin();
        recordScene(target, targetView, times[pass]);
        list.transition(target, ResourceState_CopySource);
        list.transition(readback, ResourceState_CopyDestination);
        list.copyResource(readback, target);
        list.end();
        frameProcess->beginFrame({});
        ASSERT_EQ(frameProcess->submitCommandLists(CommandQueueType_Graphics, lists, 1), RecluseResult_Ok);
        ASSERT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
        ASSERT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);
        images[pass] = readBack(readback, readbackBytes);
        ASSERT_EQ(images[pass].size(), readbackBytes);

        // Compare sampled pixels with rays cast on the CPU.
        float model[3][4];
        torusTransform(times[pass], model);
        const auto toObject = [&](Float3 v) {
            return Float3 { model[0][0] * v.x + model[1][0] * v.y + model[2][0] * v.z,
                model[0][1] * v.x + model[1][1] * v.y + model[2][1] * v.z,
                model[0][2] * v.x + model[1][2] * v.y + model[2][2] * v.z };
        };
        const auto toWorld = [&](Float3 v) {
            return Float3 { model[0][0] * v.x + model[0][1] * v.y + model[0][2] * v.z,
                model[1][0] * v.x + model[1][1] * v.y + model[1][2] * v.z,
                model[2][0] * v.x + model[2][1] * v.y + model[2][2] * v.z };
        };
        const Float3 objectCamera = toObject(camera - Float3 { model[0][3], model[1][3], model[2][3] });
        enum { Sky, Floor, Torus, SurfaceCount };
        struct Reference { U32 surface; U32 face; std::array<uint8_t, 3> color; };
        // Casts the ray through an image position. Returns false at the torus silhouette.
        const auto trace = [&](float px, float py, Reference& result)
        {
            const float sx = px / width * 2 - 1, sy = py / height * 2 - 1;
            const Float3 direction = normalize(forward + right * (sx * tanHalfFov * width / height)
                - up * (sy * tanHalfFov));
            result = { Sky, 0, sampleEnvironment(direction) };
            Float3 normal = {};
            if (intersectTorus(objectCamera, toObject(direction), normal))
            {
                normal = toWorld(normal);
                // Tessellation matters where the ray grazes the torus.
                if (std::fabs(dot(direction, normal)) < 0.3f)
                    return false;
                result.surface = Torus;
                result.color = sampleEnvironment(direction - normal * (2 * dot(direction, normal)), &result.face);
                return true;
            }
            if (direction.y >= 0)
                return true;
            const Float3 hit = camera - direction * (camera.y / direction.y);
            if (std::fabs(hit.x) >= kPlaneHalfSize || std::fabs(hit.z) >= kPlaneHalfSize)
                return true;
            result.surface = Floor;
            const auto reflection = sampleEnvironment({ direction.x, -direction.y, direction.z });
            const int cell = static_cast<int>(std::floor(hit.x)) + static_cast<int>(std::floor(hit.z));
            const float albedo = (cell & 1) == 0 ? 0.80f : 0.15f;
            for (U32 channel = 0; channel < 3; ++channel)
                result.color[channel] = static_cast<uint8_t>(std::lround(255 * albedo * (1 - kFloorReflectivity)
                    + reflection[channel] * kFloorReflectivity));
            return true;
        };
        const auto similar = [](const uint8_t* a, const std::array<uint8_t, 3>& b)
        {
            for (U32 channel = 0; channel < 3; ++channel)
                if (std::abs(int(a[channel]) - int(b[channel])) > 12)
                    return false;
            return true;
        };
        U32 samples[SurfaceCount] = {}, matches[SurfaceCount] = {}, faceSamples[6] = {};
        for (U32 y = 1; y < height; y += 3)
            for (U32 x = 1; x < width; x += 3)
            {
                Reference expected = {};
                if (!trace(x + 0.5f, y + 0.5f, expected))
                    continue;
                // Only compare away from color edges, which linear filtering blends over a few pixels.
                // The curved mirror minifies the cube map, so its edges are sharp and closely spaced.
                bool edge = false;
                const float margin = expected.surface == Torus ? 1.5f : 4.0f;
                const float offsets[4][2] = { { -margin, 0 }, { margin, 0 }, { 0, -margin }, { 0, margin } };
                for (const auto& offset : offsets)
                {
                    Reference neighbor = {};
                    edge = edge || !trace(x + 0.5f + offset[0], y + 0.5f + offset[1], neighbor) ||
                        neighbor.surface != expected.surface || !similar(neighbor.color.data(), expected.color);
                }
                if (edge)
                    continue;
                if (expected.surface == Torus)
                    ++faceSamples[expected.face];
                ++samples[expected.surface];
                matches[expected.surface] += similar(&images[pass][(y * width + x) * 4], expected.color);
            }
        const char* names[SurfaceCount] = { "sky", "floor", "torus" };
        for (U32 surface = 0; surface < SurfaceCount; ++surface)
        {
            EXPECT_GT(samples[surface], 500u) << names[surface] << " is not visible at time " << times[pass];
            EXPECT_GT(matches[surface], samples[surface] * 95 / 100)
                << names[surface] << " does not match the cube map at time " << times[pass];
        }
        EXPECT_GE(std::count_if(std::begin(faceSamples), std::end(faceSamples), [](U32 count) { return count > 50; }), 3)
            << "The torus should reflect several cube faces.";
    }
    U32 changedPixels = 0;
    for (U32 pixel = 0; pixel < pixelCount; ++pixel)
        if (colorDifference(images[0], images[1], pixel) > 30)
            ++changedPixels;
    EXPECT_GT(changedPixels, pixelCount / 50) << "The torus should move.";

    const auto start = std::chrono::steady_clock::now();
    U32 frames = 0;
    while (std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count() < 3.0f && !window->shouldClose())
    {
        pollEvents();
        if (window->isMinimized()) { std::this_thread::sleep_for(std::chrono::milliseconds(10)); continue; }
        FrameProcess::FrameDescription frame = {};
        frame.swapchain = swapchain.get();
        frameProcess->beginFrame(frame);
        Resource* backbuffer = swapchain->currentBackbuffer();
        const ResourceView backbufferView = backbuffer->asView(targetViewDescription);
        ASSERT_NE(backbufferView, 0u);
        list.reset();
        list.begin();
        recordScene(backbuffer, backbufferView,
            std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count());
        list.transition(backbuffer, ResourceState_Present);
        list.end();
        ASSERT_EQ(frameProcess->submitCommandLists(CommandQueueType_Graphics, lists, 1), RecluseResult_Ok);
        ASSERT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
        ASSERT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);
        ++frames;
    }
    EXPECT_GT(frames, 1u);

    for (Resource* resource : { vertexBuffer, indexBuffer, staging, cube, target, depth, readback })
        EXPECT_EQ(device->freeResource(resource), RecluseResult_Ok);
    EXPECT_EQ(device->freeSampler(sampler), RecluseResult_Ok);
    EXPECT_EQ(device->freePipeline(meshPipeline), RecluseResult_Ok);
    EXPECT_EQ(device->freePipeline(skyPipeline), RecluseResult_Ok);
    EXPECT_EQ(device->freeDescriptorLayout(layout), RecluseResult_Ok);
}

TEST_F(VulkanPipelineTest, RotatingRayTracedBox)
{
    if (!initializeDevice(false, true, true))
        GTEST_SKIP() << "Vulkan validation or ray tracing pipeline support is unavailable.";
    auto windowDeleter = [](Window* window) { if (window) Window::destroy(window); };
    std::unique_ptr<Window, decltype(windowDeleter)> window(
        Window::create("Rotating ray traced box", 0, 0, 640, 480), windowDeleter);
    if (!window) GTEST_SKIP() << "Window system is unavailable.";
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
    const uint32_t width = actual.renderWidth, height = actual.renderHeight;

    DescriptorTableLayout rayEntries[] = {
        { DescriptorType_ConstantBuffer, ResourceViewDimension_Buffer, 0, 0, 1 },
        { DescriptorType_UnorderedAccess, ResourceViewDimension_2D, 0, 0, 1 }
    };
    DescriptorLayoutHandle rayLayout = device->createDescriptorLayout(rayEntries, 2);
    ASSERT_TRUE(rayLayout.isValid());
    PipelineDescription ray(PipelineType_RayTrace);
    ray.layoutHandle = rayLayout;
    ray.info.raytrace.raygen = makeShaderDescription(rotatingRayBoxShader, sizeof(rotatingRayBoxShader));
    Pipeline rayPipeline = device->createPipeline(ray);
    ASSERT_TRUE(rayPipeline.isValid());

    DescriptorTableLayout presentEntries[] = {
        { DescriptorType_ShaderResource, ResourceViewDimension_2D, 0, 0, 1 },
        { DescriptorType_Sampler, ResourceViewDimension_Unknown, 0, 0, 1 }
    };
    DescriptorLayoutHandle presentLayout = device->createDescriptorLayout(presentEntries, 2);
    ASSERT_TRUE(presentLayout.isValid());
    PipelineDescription present(PipelineType_Graphics);
    present.layoutHandle = presentLayout;
    present.info.graphics.vs = makeShaderDescription(descriptorDrawVertexShader, sizeof(descriptorDrawVertexShader));
    present.info.graphics.ps = makeShaderDescription(rayBoxPresentShader, sizeof(rayBoxPresentShader));
    present.info.graphics.numColorAttachments = 1;
    present.info.graphics.colorAttachmentFormats[0] = actual.format;
    present.info.graphics.topology = Topology_TriangleList;
    Pipeline presentPipeline = device->createPipeline(present);
    ASSERT_TRUE(presentPipeline.isValid());
    DescriptorTableLayout readEntries[] = {
        { DescriptorType_ShaderResource, ResourceViewDimension_2D, 0, 0, 1 },
        { DescriptorType_Sampler, ResourceViewDimension_Unknown, 0, 0, 1 },
        { DescriptorType_UnorderedAccess, ResourceViewDimension_Buffer, 0, 0, 1 }
    };
    DescriptorLayoutHandle readLayout = device->createDescriptorLayout(readEntries, 3);
    ASSERT_TRUE(readLayout.isValid());
    PipelineDescription compute(PipelineType_Compute);
    compute.layoutHandle = readLayout;
    compute.info.compute.cs = makeShaderDescription(rayBoxReadbackShader, sizeof(rayBoxReadbackShader));
    Pipeline readPipeline = device->createPipeline(compute);
    ASSERT_TRUE(readPipeline.isValid());

    Resource::Description description = {};
    description.type = ResourceType_Buffer;
    description.width = 16;
    description.memoryUsage = ResourceMemoryUsage_Dynamic;
    description.usage = ResourceUsage_ConstantBuffer;
    float rotation[] = {1, 0, float(width) / float(height), 0};
    Resource* uniform = device->createResource(description, rotation, sizeof(rotation));
    ASSERT_NE(uniform, nullptr);
    description.width = 16;
    description.memoryUsage = ResourceMemoryUsage_Readback;
    description.usage = ResourceUsage_UnorderedAccess;
    Resource* readback = device->createResource(description);
    ASSERT_NE(readback, nullptr);
    ResourceViewDescription readView = {};
    readView.type = ResourceViewType_UnorderedAccess;
    readView.dimension = ResourceViewDimension_Buffer;
    readView.format = ResourceFormat_R32_Uint;
    readView.buffer.numElements = 4;
    ResourceView outputView = readback->asView(readView);
    ASSERT_NE(outputView, 0u);
    Resource::Description imageDescription = {};
    imageDescription.type = ResourceType_Texture2D;
    imageDescription.width = width;
    imageDescription.height = height;
    imageDescription.depthOrArraySize = 1;
    imageDescription.format = ResourceFormat_R8G8B8A8_Unorm;
    imageDescription.usage = static_cast<ResourceUsage>(ResourceUsage_UnorderedAccess | ResourceUsage_ShaderResource);
    Resource* image = device->createResource(imageDescription);
    ASSERT_NE(image, nullptr);
    ResourceViewDescription view = {};
    view.type = ResourceViewType_UnorderedAccess;
    view.dimension = ResourceViewDimension_2D;
    view.format = imageDescription.format;
    view.texture.mipLevelCount = 1;
    view.texture.arrayLayerCount = 1;
    ResourceView storageView = image->asView(view);
    view.type = ResourceViewType_ShaderResource;
    ResourceView sampledView = image->asView(view);
    ASSERT_NE(storageView, 0u);
    ASSERT_NE(sampledView, 0u);
    SamplerId sampler = device->createSampler({});
    ASSERT_NE(sampler, 0u);
    FrameProcess::Description frameDescription = {};
    frameDescription.maxFramesInFlight = 2;
    frameDescription.numCommandListJobThreads = 1;
    frameProcess = device->createFrameProcess(frameDescription);
    ASSERT_NE(frameProcess, nullptr);
    memory_arena arena(R_MB(16));
    CommandList list(arena);
    CommandList* lists[] = { &list };
    ResourceView rayViews[] = { uniform->asCbv(0, 16), storageView };
    ResourceView readViews[] = { sampledView, outputView };
    ASSERT_NE(rayViews[0], 0u);
    {
        uint32_t centerPixels[2] = {};
        for (uint32_t i = 0; i < 2; ++i)
        {
            rotation[0] = std::cos(float(i));
            rotation[1] = std::sin(float(i));
            void* mapped = uniform->map({0, sizeof(rotation)});
            ASSERT_NE(mapped, nullptr);
            std::memcpy(mapped, rotation, sizeof(rotation));
            ASSERT_EQ(uniform->unmap(mapped, {0, sizeof(rotation)}), RecluseResult_Ok);
            if (i) list.reset();
            list.begin();
            list.transition(image, ResourceState_UnorderedAccess);
            list.bindPipeline(rayPipeline);
            list.bindResourceTable(rayViews, sizeof(rayViews));
            list.dispatchRays(width, height, 1);
            list.transition(image, ResourceState_ShaderResource);
            list.bindPipeline(readPipeline);
            list.bindResourceTable(readViews, sizeof(readViews));
            list.bindSamplerTable(&sampler, sizeof(sampler));
            list.dispatch(1, 1, 1);
            list.end();
            frameProcess->beginFrame({});
            ASSERT_EQ(frameProcess->submitCommandLists(CommandQueueType_Graphics, lists, 1), RecluseResult_Ok);
            ASSERT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
            ASSERT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);
            mapped = readback->map({0, 16});
            ASSERT_NE(mapped, nullptr);
            const auto* pixels = static_cast<const uint32_t*>(mapped);
            EXPECT_EQ(pixels[0] & 0x00ffffffu, 0u) << "A corner ray should miss the box.";
            centerPixels[i] = pixels[1] & 0x00ffffffu;
            EXPECT_NE(centerPixels[i], 0u) << "The center ray should hit the box.";
            ASSERT_EQ(readback->unmap(mapped, {0, 16}), RecluseResult_Ok);
        }
        EXPECT_NE(centerPixels[0], centerPixels[1]) << "Rotating the box should change its center pixel.";
        const uint32_t firstBlue = (centerPixels[0] >> 16) & 0xffu;
        EXPECT_GE(firstBlue, 45u);
        EXPECT_LE(firstBlue, 57u) << "The center ray must shade the nearer box face, not the far face.";

        const auto start = std::chrono::steady_clock::now();
        uint frames = 0;
        while (std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count() < 3.0f && !window->shouldClose())
        {
            pollEvents();
            if (window->isMinimized()) { std::this_thread::sleep_for(std::chrono::milliseconds(10)); continue; }
            const float angle = std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count();
            rotation[0] = std::cos(angle);
            rotation[1] = std::sin(angle);
            void* mapped = uniform->map({0, sizeof(rotation)});
            ASSERT_NE(mapped, nullptr);
            std::memcpy(mapped, rotation, sizeof(rotation));
            ASSERT_EQ(uniform->unmap(mapped, {0, sizeof(rotation)}), RecluseResult_Ok);
            FrameProcess::FrameDescription frame = {};
            frame.swapchain = swapchain.get();
            frameProcess->beginFrame(frame);
            Resource* backbuffer = swapchain->currentBackbuffer();
            view.type = ResourceViewType_RenderTarget;
            view.format = actual.format;
            ResourceView target = backbuffer->asView(view);
            ASSERT_NE(target, 0u);
            list.reset();
            list.begin();
            list.transition(image, ResourceState_UnorderedAccess);
            list.bindPipeline(rayPipeline);
            list.bindResourceTable(rayViews, sizeof(rayViews));
            list.dispatchRays(width, height, 1);
            list.transition(image, ResourceState_ShaderResource);
            list.transition(backbuffer, ResourceState_RenderTarget);
            list.bindRenderTargets(&target, 1);
            list.setViewport({0, 0, float(width), float(height), 0, 1});
            list.setScissor({0, 0, float(width), float(height)});
            list.bindPipeline(presentPipeline);
            list.bindResourceTable(&sampledView, sizeof(sampledView));
            list.bindSamplerTable(&sampler, sizeof(sampler));
            list.drawInstanced(3, 1, 0, 0);
            list.transition(backbuffer, ResourceState_Present);
            list.end();
            ASSERT_EQ(frameProcess->submitCommandLists(CommandQueueType_Graphics, lists, 1), RecluseResult_Ok);
            ASSERT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
            ASSERT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);
            ++frames;
        }
        EXPECT_GT(frames, 1u);
        EXPECT_GE(std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count(), 3.0f);
    }
    EXPECT_EQ(device->freeResource(image), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(uniform), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(readback), RecluseResult_Ok);
    EXPECT_EQ(device->freeSampler(sampler), RecluseResult_Ok);
    EXPECT_EQ(device->freePipeline(rayPipeline), RecluseResult_Ok);
    EXPECT_EQ(device->freePipeline(presentPipeline), RecluseResult_Ok);
    EXPECT_EQ(device->freePipeline(readPipeline), RecluseResult_Ok);
    EXPECT_EQ(device->freeDescriptorLayout(rayLayout), RecluseResult_Ok);
    EXPECT_EQ(device->freeDescriptorLayout(presentLayout), RecluseResult_Ok);
    EXPECT_EQ(device->freeDescriptorLayout(readLayout), RecluseResult_Ok);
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

TEST_F(VulkanPipelineTest, MeshIndirectDispatchAndValidation)
{
    if (!initializeDevice(true, false, true))
        GTEST_SKIP() << "Vulkan validation or mesh/task shader support is unavailable.";
    DescriptorTableLayout entry = { DescriptorType_ConstantBuffer, ResourceViewDimension_Buffer, 0, 0, 1 };
    DescriptorLayoutHandle layout = device->createDescriptorLayout(&entry, 1);
    ASSERT_TRUE(layout.isValid());
    RasterState raster = {};
    raster.cullMode = CullMode_None;
    raster.frontFace = FrontFace_Clockwise;
    raster.polygonMode = PolygonMode_Fill;
    raster.lineWidth = 1.0f;
    PipelineDescription mesh(PipelineType_Mesh);
    mesh.layoutHandle = layout;
    mesh.info.mesh.as = makeShaderDescription(rotatingBoxTaskShader, sizeof(rotatingBoxTaskShader));
    mesh.info.mesh.ms = makeShaderDescription(rotatingBoxMeshShader, sizeof(rotatingBoxMeshShader));
    mesh.info.mesh.ps = makeShaderDescription(rotatingBoxFragmentShader, sizeof(rotatingBoxFragmentShader));
    mesh.info.mesh.rasterState = &raster;
    mesh.info.mesh.numColorAttachments = 1;
    mesh.info.mesh.colorAttachmentFormats[0] = ResourceFormat_R8G8B8A8_Unorm;
    Pipeline pipeline = device->createPipeline(mesh);
    ASSERT_TRUE(pipeline.isValid());
    Resource::Description description = {};
    description.type = ResourceType_Buffer;
    description.width = 28;
    description.memoryUsage = ResourceMemoryUsage_Dynamic;
    description.usage = ResourceUsage_IndirectBuffer;
    U32 arguments[] = { 0, 1, 1, 1, 0, 0, 0 };
    Resource* indirect = device->createResource(description, arguments, sizeof(arguments));
    ASSERT_NE(indirect, nullptr);
    description.type = ResourceType_Texture2D;
    description.width = description.height = 16;
    description.depthOrArraySize = 1;
    description.format = ResourceFormat_R8G8B8A8_Unorm;
    description.usage = ResourceUsage_RenderTarget;
    description.memoryUsage = ResourceMemoryUsage_Default;
    Resource* image = device->createResource(description);
    ASSERT_NE(image, nullptr);
    ResourceViewDescription view = {};
    view.type = ResourceViewType_RenderTarget;
    view.dimension = ResourceViewDimension_2D;
    view.format = description.format;
    view.texture.mipLevelCount = view.texture.arrayLayerCount = 1;
    ResourceView target = image->asView(view);
    ASSERT_NE(target, 0u);
    Resource* readback = device->createResource(copyBufferDescription(16 * 16 * 4, ResourceMemoryUsage_Readback));
    ASSERT_NE(readback, nullptr);
    FrameProcess::Description frameDescription = {};
    frameDescription.maxFramesInFlight = 1;
    frameDescription.numCommandListJobThreads = 1;
    frameProcess = device->createFrameProcess(frameDescription);
    ASSERT_NE(frameProcess, nullptr);
    memory_arena arena(R_MB(16));
    CommandList list(arena);
    CommandList* lists[] = { &list };
    for (U32 mode = 0; mode < 5; ++mode)
    {
        if (mode) list.reset();
        list.begin();
        list.transition(indirect, ResourceState_IndirectBuffer);
        if (mode != 3)
        {
            list.transition(image, ResourceState_RenderTarget);
            list.bindRenderTargets(&target, 1);
        }
        if (mode != 3)
        {
            const float clear[] = { 0, 0, 0, 1 };
            list.clearRenderTarget(0, clear, { 0, 0, 16, 16 });
        }
        list.setViewport({ 0, 0, 16, 16, 0, 1 });
        list.setScissor({ 0, 0, 16, 16 });
        list.bindPipeline(pipeline);
        const float constants[] = { 1, 0, 1, 0 };
        ResourceView uniform = list.allocateConstantBuffer(constants, sizeof(constants));
        list.bindResourceTable(&uniform, sizeof(uniform));
        list.dispatchMeshIndirect(mode == 2 ? nullptr : indirect, mode == 1 ? 20 : (mode == 4 ? 16 : 4));
        if (mode == 0 || mode == 4)
        {
            list.transition(image, ResourceState_CopySource);
            list.transition(readback, ResourceState_CopyDestination);
            list.copyResource(readback, image);
        }
        list.end();
        frameProcess->beginFrame({});
        EXPECT_EQ(frameProcess->submitCommandLists(CommandQueueType_Graphics, lists, 1),
            (mode == 0 || mode == 4) ? RecluseResult_Ok : RecluseResult_Failed) << mode;
        EXPECT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
        if (mode == 0 || mode == 4)
        {
            ASSERT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);
            const auto pixels = readBack(readback, 16 * 16 * 4);
            ASSERT_EQ(pixels.size(), 16u * 16u * 4u);
            U32 colored = 0;
            for (size_t i = 0; i < pixels.size(); i += 4)
                colored += (pixels[i] || pixels[i + 1] || pixels[i + 2]) ? 1 : 0;
            if (mode == 0) EXPECT_GT(colored, 0u);
            else EXPECT_EQ(colored, 0u);
        }
    }
    ASSERT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(indirect), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(image), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(readback), RecluseResult_Ok);
    EXPECT_EQ(device->freePipeline(pipeline), RecluseResult_Ok);
    EXPECT_EQ(device->freeDescriptorLayout(layout), RecluseResult_Ok);
}

TEST_F(VulkanPipelineTest, RejectsInvalidMeshDispatch)
{
    if (!initializeDevice(true, false, true))
        GTEST_SKIP() << "Vulkan validation or mesh/task shader support is unavailable.";
    DescriptorTableLayout entry = { DescriptorType_ConstantBuffer, ResourceViewDimension_Buffer, 0, 0, 1 };
    DescriptorLayoutHandle layout = device->createDescriptorLayout(&entry, 1);
    ASSERT_TRUE(layout.isValid());
    PipelineDescription mesh(PipelineType_Mesh);
    mesh.layoutHandle = layout;
    mesh.info.mesh.as = makeShaderDescription(rotatingBoxTaskShader, sizeof(rotatingBoxTaskShader));
    mesh.info.mesh.ms = makeShaderDescription(rotatingBoxMeshShader, sizeof(rotatingBoxMeshShader));
    mesh.info.mesh.ps = makeShaderDescription(rotatingBoxFragmentShader, sizeof(rotatingBoxFragmentShader));
    mesh.info.mesh.numColorAttachments = 1;
    mesh.info.mesh.colorAttachmentFormats[0] = ResourceFormat_R8G8B8A8_Unorm;
    Pipeline meshPipeline = device->createPipeline(mesh);
    ASSERT_TRUE(meshPipeline.isValid());
    PipelineDescription graphics(PipelineType_Graphics);
    graphics.info.graphics.vs = makeShaderDescription(VulkanTestShaders::vertex, sizeof(VulkanTestShaders::vertex));
    graphics.info.graphics.ps = makeShaderDescription(VulkanTestShaders::fragment, sizeof(VulkanTestShaders::fragment));
    graphics.info.graphics.numColorAttachments = 1;
    graphics.info.graphics.colorAttachmentFormats[0] = ResourceFormat_R8G8B8A8_Unorm;
    Pipeline graphicsPipeline = device->createPipeline(graphics);
    ASSERT_TRUE(graphicsPipeline.isValid());
    Resource::Description description = {};
    description.type = ResourceType_Texture2D;
    description.width = description.height = description.depthOrArraySize = 1;
    description.format = ResourceFormat_R8G8B8A8_Unorm;
    description.usage = ResourceUsage_RenderTarget;
    Resource* image = device->createResource(description);
    ASSERT_NE(image, nullptr);
    ResourceViewDescription view = {};
    view.type = ResourceViewType_RenderTarget;
    view.dimension = ResourceViewDimension_2D;
    view.format = description.format;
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
    for (uint mode = 0; mode < 5; ++mode)
    {
        if (mode) list.reset();
        list.begin();
        if (mode != 0)
        {
            list.transition(image, ResourceState_RenderTarget);
            list.bindRenderTargets(&target, 1);
        }
        list.bindPipeline(mode == 1 ? graphicsPipeline : meshPipeline);
        if (mode == 3)
            list.drawInstanced(3, 1, 0, 0);
        else if (mode == 2)
            list.dispatchMesh(~0u, 1, 1);
        else
            list.dispatchMesh(1, 1, 1);
        list.end();
        frameProcess->beginFrame({});
        EXPECT_EQ(frameProcess->submitCommandLists(CommandQueueType_Graphics, lists, 1), RecluseResult_Failed) << mode;
        EXPECT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
    }
    ASSERT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(image), RecluseResult_Ok);
    EXPECT_EQ(device->freePipeline(meshPipeline), RecluseResult_Ok);
    EXPECT_EQ(device->freePipeline(graphicsPipeline), RecluseResult_Ok);
    EXPECT_EQ(device->freeDescriptorLayout(layout), RecluseResult_Ok);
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

    Pipeline firstPipeline = device->createPipeline(description);
    ASSERT_TRUE(firstPipeline.isValid());
    Pipeline pipeline = device->createPipeline(description);
    ASSERT_TRUE(pipeline.isValid());
    EXPECT_NE(pipeline.getId(), 0u);
    FrameProcess::Description frameDescription = {};
    frameDescription.maxFramesInFlight = 1;
    frameDescription.numCommandListJobThreads = 1;
    frameProcess = device->createFrameProcess(frameDescription);
    ASSERT_NE(frameProcess, nullptr);
    memory_arena arena(R_MB(16));
    CommandList list(arena);
    list.begin();
    list.bindPipeline(pipeline);
    list.dispatchRays(1, 1, 1);
    list.end();
    CommandList* lists[] = { &list };
    frameProcess->beginFrame({});
    ASSERT_EQ(frameProcess->submitCommandLists(CommandQueueType_Compute, lists, 1), RecluseResult_Ok);
    ASSERT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
    ASSERT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);
    EXPECT_EQ(device->freePipeline(pipeline), RecluseResult_Ok);
    EXPECT_EQ(device->freePipeline(firstPipeline), RecluseResult_Ok);
}

TEST_F(VulkanPipelineTest, RejectsInvalidRayDispatch)
{
    if (!initializeDevice(false, true, true))
        GTEST_SKIP() << "Vulkan validation or ray tracing pipeline support is unavailable.";
    PipelineDescription ray(PipelineType_RayTrace);
    ray.info.raytrace.raygen = makeShaderDescription(rotatingRayBoxShader, sizeof(rotatingRayBoxShader));
    DescriptorTableLayout entries[] = {
        { DescriptorType_ConstantBuffer, ResourceViewDimension_Buffer, 0, 0, 1 },
        { DescriptorType_UnorderedAccess, ResourceViewDimension_2D, 0, 0, 1 }
    };
    DescriptorLayoutHandle layout = device->createDescriptorLayout(entries, 2);
    ASSERT_TRUE(layout.isValid());
    ray.layoutHandle = layout;
    Pipeline rayPipeline = device->createPipeline(ray);
    ASSERT_TRUE(rayPipeline.isValid());
    PipelineDescription compute(PipelineType_Compute);
    compute.info.compute.cs = makeShaderDescription(VulkanTestShaders::compute, sizeof(VulkanTestShaders::compute));
    Pipeline computePipeline = device->createPipeline(compute);
    ASSERT_TRUE(computePipeline.isValid());
    FrameProcess::Description description = {};
    description.maxFramesInFlight = 1;
    description.numCommandListJobThreads = 1;
    frameProcess = device->createFrameProcess(description);
    ASSERT_NE(frameProcess, nullptr);
    memory_arena arena(R_MB(16));
    CommandList list(arena);
    CommandList* lists[] = { &list };
    for (uint mode = 0; mode < 4; ++mode)
    {
        if (mode) list.reset();
        list.begin();
        if (mode == 1) list.bindPipeline(computePipeline);
        if (mode >= 2) list.bindPipeline(rayPipeline);
        list.dispatchRays(mode == 2 ? ~0u : 1u, 1, 1);
        list.end();
        frameProcess->beginFrame({});
        EXPECT_EQ(frameProcess->submitCommandLists(CommandQueueType_Graphics, lists, 1), RecluseResult_Failed) << mode;
        EXPECT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
    }
    ASSERT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);
    EXPECT_EQ(device->freePipeline(rayPipeline), RecluseResult_Ok);
    EXPECT_EQ(device->freePipeline(computePipeline), RecluseResult_Ok);
    EXPECT_EQ(device->freeDescriptorLayout(layout), RecluseResult_Ok);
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
        if (window->shouldClose())
            break;
        i++;

        if (i == 100)
        {
            window->close();
            break;
        }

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
        EXPECT_EQ(frameProcessor->submitCommandLists(CommandQueueType_Graphics, commandlists, 2), RecluseResult_Ok);
        ResultCode result = device->processFrame(frameProcessor->endFrame());
        EXPECT_EQ(result, RecluseResult_Ok);
        if (result != RecluseResult_Ok)
            break;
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

TEST_F(VulkanPipelineTest, SuballocatesMoreBuffersThanTheAllocationLimit)
{
    if (!initializeDevice(false, false, true))
        GTEST_SKIP() << "Vulkan device or validation layer is unavailable.";
    auto* native = static_cast<Vulkan::VulkanDevice*>(device);

    Resource::Description description = {};
    description.type = ResourceType_Buffer;
    description.width = 256;
    description.usage = ResourceUsage_VertexBuffer;
    for (ResourceMemoryUsage usage : { ResourceMemoryUsage_Default, ResourceMemoryUsage_Dynamic })
    {
        description.memoryUsage = usage;
        std::vector<Resource*> buffers(5000);
        for (Resource*& buffer : buffers)
        {
            buffer = device->createResource(description);
            ASSERT_NE(buffer, nullptr);
        }
        const Vulkan::MemoryStatistics statistics = native->getMemoryStatistics();
        EXPECT_GE(statistics.suballocationCount, 5000u);
        EXPECT_LT(statistics.deviceMemoryCount, 16u);
        for (Resource* buffer : buffers)
            ASSERT_EQ(device->freeResource(buffer), RecluseResult_Ok);
        EXPECT_EQ(native->getMemoryStatistics().suballocationCount, 0u);
    }
}

TEST_F(VulkanPipelineTest, SuballocatedBuffersKeepTheirContents)
{
    if (!initializeDevice(false, false, true))
        GTEST_SKIP() << "Vulkan device or validation layer is unavailable.";

    Resource::Description description = {};
    description.type = ResourceType_Buffer;
    description.memoryUsage = ResourceMemoryUsage_Dynamic;
    description.usage = ResourceUsage_ConstantBuffer;
    std::vector<Resource*> buffers(64);
    for (u32 i = 0; i < buffers.size(); ++i)
    {
        description.width = 16 + i * 48;
        std::vector<uint8_t> data(description.width, static_cast<uint8_t>(i));
        buffers[i] = device->createResource(description, data.data(), description.width);
        ASSERT_NE(buffers[i], nullptr);
    }
    // Reuse the holes left behind by every other buffer.
    for (u32 i = 0; i < buffers.size(); i += 2)
    {
        ASSERT_EQ(device->freeResource(buffers[i]), RecluseResult_Ok);
        description.width = 16 + i * 48;
        std::vector<uint8_t> data(description.width, static_cast<uint8_t>(i));
        buffers[i] = device->createResource(description, data.data(), description.width);
        ASSERT_NE(buffers[i], nullptr);
    }
    // All mapped at once, although they share memory blocks.
    std::vector<uint8_t*> mapped(buffers.size());
    for (u32 i = 0; i < buffers.size(); ++i)
    {
        mapped[i] = static_cast<uint8_t*>(buffers[i]->map({ 0, 16 + i * 48 }));
        ASSERT_NE(mapped[i], nullptr);
    }
    for (u32 i = 0; i < buffers.size(); ++i)
    {
        EXPECT_EQ(mapped[i][0], i);
        EXPECT_EQ(mapped[i][16 + i * 48 - 1], i);
        EXPECT_EQ(buffers[i]->unmap(mapped[i], { 0, 16 + i * 48 }), RecluseResult_Ok);
        EXPECT_EQ(device->freeResource(buffers[i]), RecluseResult_Ok);
    }
}

TEST_F(VulkanPipelineTest, FreedResourcesOutliveFramesInFlight)
{
    if (!initializeDevice(false, false, true))
        GTEST_SKIP() << "Vulkan device or validation layer is unavailable.";
    auto* native = static_cast<Vulkan::VulkanDevice*>(device);

    FrameProcess::Description frameDescription = {};
    frameDescription.maxFramesInFlight = 2;
    frameDescription.numCommandListJobThreads = 1;
    frameProcess = device->createFrameProcess(frameDescription);
    ASSERT_NE(frameProcess, nullptr);

    Resource::Description description = {};
    description.type = ResourceType_Buffer;
    description.width = 256;
    description.usage = ResourceUsage_VertexBuffer;

    frameProcess->beginFrame({});
    Resource* buffer = device->createResource(description);
    ASSERT_NE(buffer, nullptr);
    ASSERT_EQ(device->freeResource(buffer), RecluseResult_Ok);
    EXPECT_EQ(device->freeResource(buffer), RecluseResult_NotFound);
    // The frame has not been submitted, so the memory must still be held.
    EXPECT_EQ(native->getMemoryStatistics().suballocationCount, 1u);
    ASSERT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
    ASSERT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);
    native->collectRetiredResources();
    EXPECT_EQ(native->getMemoryStatistics().suballocationCount, 0u);
}

TEST_F(VulkanPipelineTest, AllocatesTransientMemoryPerFrame)
{
    if (!initializeDevice(false, false, true))
        GTEST_SKIP() << "Vulkan device or validation layer is unavailable.";

    FrameProcess::Description frameDescription = {};
    frameDescription.maxFramesInFlight = 2;
    frameDescription.numCommandListJobThreads = 1;
    frameProcess = device->createFrameProcess(frameDescription);
    ASSERT_NE(frameProcess, nullptr);
    auto* native = static_cast<Vulkan::VulkanFrameProcess*>(frameProcess);

    EXPECT_FALSE(native->allocateTransient(64, 16).isValid());
    for (u32 frame = 0; frame < 6; ++frame)
    {
        frameProcess->beginFrame({});
        const Vulkan::TransientAllocation first = native->allocateTransient(100, 256);
        const Vulkan::TransientAllocation second = native->allocateTransient(100, 256);
        const Vulkan::TransientAllocation large = native->allocateTransient(8u << 20, 16);
        ASSERT_TRUE(first.isValid() && second.isValid() && large.isValid());
        EXPECT_EQ(first.offsetBytes, 0u);
        EXPECT_EQ(second.offsetBytes, 256u);
        std::memset(large.mappedData, static_cast<int>(frame), 8u << 20);
        ASSERT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
    }
    // Blocks are reused, rather than accumulated.
    EXPECT_LE(static_cast<Vulkan::VulkanDevice*>(device)->getMemoryStatistics().suballocationCount +
        static_cast<Vulkan::VulkanDevice*>(device)->getMemoryStatistics().dedicatedCount, 4u);
}

namespace {
Resource::Description copyTextureDescription(ResourceFormat format)
{
    Resource::Description description = {};
    description.type = ResourceType_Texture2D;
    description.width = 32;
    description.height = 16;
    description.depthOrArraySize = 2;
    description.format = format;
    description.memoryUsage = ResourceMemoryUsage_Default;
    description.usage = ResourceUsage_ShaderResource;
    return description;
}
} // namespace

TEST_F(VulkanPipelineTest, CopiesStagingDataThroughDeviceOnlyResources)
{
    if (!initializeDevice(false, false, true))
        GTEST_SKIP() << "Vulkan device or validation layer is unavailable.";
    constexpr U32 kSize = 32 * 16 * 2 * 4;
    std::vector<uint8_t> data(kSize);
    for (U32 i = 0; i < kSize; ++i)
        data[i] = static_cast<uint8_t>(i * 7);

    Resource* staging = device->createResource(copyBufferDescription(kSize, ResourceMemoryUsage_Staging), data.data(), kSize);
    Resource* buffer = device->createResource(copyBufferDescription(kSize, ResourceMemoryUsage_Default));
    Resource* texture = device->createResource(copyTextureDescription(ResourceFormat_R8G8B8A8_Unorm));
    Resource* textureCopy = device->createResource(copyTextureDescription(ResourceFormat_R8G8B8A8_Unorm));
    Resource* readback = device->createResource(copyBufferDescription(kSize, ResourceMemoryUsage_Readback));
    ASSERT_TRUE(staging && buffer && texture && textureCopy && readback);

    ASSERT_EQ(device->copyResource(buffer, staging), RecluseResult_Ok);
    ASSERT_EQ(device->copyResource(texture, buffer), RecluseResult_Ok);
    ASSERT_EQ(device->copyResource(textureCopy, texture), RecluseResult_Ok);
    ASSERT_EQ(device->copyResource(readback, textureCopy), RecluseResult_Ok);
    EXPECT_EQ(readBack(readback, kSize), data);
    // A texture's first copy sets its state, which later copies restore.
    EXPECT_EQ(texture->getResourceState(), ResourceState_CopyDestination);

    ASSERT_EQ(device->copyBuffer(readback, buffer, 16, 0, 32), RecluseResult_Ok);
    const std::vector<uint8_t> partial = readBack(readback, 16);
    EXPECT_TRUE(std::equal(partial.begin(), partial.end(), data.begin() + 32));

    Resource* tooSmall = device->createResource(copyBufferDescription(16, ResourceMemoryUsage_Default));
    EXPECT_NE(device->copyResource(tooSmall, staging), RecluseResult_Ok);
    EXPECT_NE(device->copyResource(tooSmall, texture), RecluseResult_Ok);
    EXPECT_NE(device->copyResource(texture, texture), RecluseResult_Ok);
    EXPECT_NE(device->copyBuffer(buffer, staging, 16, kSize - 8), RecluseResult_Ok);
    EXPECT_NE(device->copyBuffer(buffer, texture), RecluseResult_Ok);
    EXPECT_NE(device->copyResource(buffer, nullptr), RecluseResult_Ok);
}

TEST_F(VulkanPipelineTest, RecordsCopiesInCommandLists)
{
    if (!initializeDevice(false, false, true))
        GTEST_SKIP() << "Vulkan device or validation layer is unavailable.";
    constexpr U32 kSize = 32 * 16 * 2 * 4;
    std::vector<uint8_t> data(kSize);
    for (U32 i = 0; i < kSize; ++i)
        data[i] = static_cast<uint8_t>(i * 13);

    Resource* staging = device->createResource(copyBufferDescription(kSize, ResourceMemoryUsage_Staging), data.data(), kSize);
    Resource* buffer = device->createResource(copyBufferDescription(kSize, ResourceMemoryUsage_Default));
    Resource* texture = device->createResource(copyTextureDescription(ResourceFormat_R8G8B8A8_Unorm));
    Resource* readback = device->createResource(copyBufferDescription(kSize, ResourceMemoryUsage_Readback));
    ASSERT_TRUE(staging && buffer && texture && readback);

    FrameProcess::Description frameDescription = {};
    frameDescription.maxFramesInFlight = 2;
    frameDescription.numCommandListJobThreads = 1;
    frameProcess = device->createFrameProcess(frameDescription);
    ASSERT_NE(frameProcess, nullptr);

    memory_arena arena(R_MB(16));
    CommandList list(arena);
    list.begin();
    list.transition(staging, ResourceState_CopySource);
    list.transition(buffer, ResourceState_CopyDestination);
    list.copyBuffer(buffer, staging);
    list.transition(buffer, ResourceState_CopySource);
    list.transition(texture, ResourceState_CopyDestination);
    list.copyResource(texture, buffer);
    list.transition(texture, ResourceState_CopySource);
    list.transition(readback, ResourceState_CopyDestination);
    list.copyResource(readback, texture);
    list.end();

    CommandList* lists[] = { &list };
    frameProcess->beginFrame({});
    ASSERT_EQ(frameProcess->submitCommandLists(CommandQueueType_Graphics, lists, 1), RecluseResult_Ok);
    ASSERT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
    ASSERT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);
    EXPECT_EQ(readBack(readback, kSize), data);
}

TEST_F(VulkanPipelineTest, DispatchReadsCommandListConstantBuffers)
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

    Resource::Description bufferDescription = {};
    bufferDescription.type = ResourceType_Buffer;
    bufferDescription.width = 16;
    bufferDescription.memoryUsage = ResourceMemoryUsage_Readback;
    bufferDescription.usage = ResourceUsage_UnorderedAccess;
    Resource* output = device->createResource(bufferDescription);
    Resource* bundleOutput = device->createResource(bufferDescription);
    ASSERT_TRUE(output && bundleOutput);
    ResourceViewDescription outputView = {};
    outputView.type = ResourceViewType_UnorderedAccess;
    outputView.dimension = ResourceViewDimension_Buffer;
    outputView.format = ResourceFormat_R32_Uint;
    outputView.buffer.numElements = 4;

    FrameProcess::Description frameDescription = {};
    frameDescription.maxFramesInFlight = 2;
    frameDescription.numCommandListJobThreads = 2;
    frameProcess = device->createFrameProcess(frameDescription);
    ASSERT_NE(frameProcess, nullptr);

    memory_arena arena(R_MB(32));
    CommandList list(arena);
    CommandList bundle(arena);
    const uint32_t bundleConstants[4] = { 777, 0, 0, 0 };
    bundle.begin({ CommandType_Bundle, Instance_Static });
    bundle.bindPipeline(pipeline);
    const ResourceView bundleConstantView = bundle.allocateConstantBuffer(bundleConstants, sizeof(bundleConstants));
    ResourceView bundleViews[] = { bundleConstantView, bundleConstantView, bundleOutput->asView(outputView) };
    bundle.bindResourceTable(bundleViews, sizeof(bundleViews));
    bundle.dispatch(1, 1, 1);
    bundle.end();

    list.begin({ CommandType_Primary, Instance_Static });
    list.bindPipeline(pipeline);
    void* data = nullptr;
    const ResourceView constantView = list.allocateConstantBuffer(16, &data);
    ASSERT_NE(constantView, 0u);
    ResourceView views[] = { constantView, constantView, output->asView(outputView) };
    list.bindResourceTable(views, sizeof(views));
    list.dispatch(1, 1, 1);
    CommandList* bundles[] = { &bundle };
    list.executeBundles(bundles, 1);
    list.end();

    CommandList* lists[] = { &list };
    // Constants are read at submission, so a static list can be updated between frames.
    for (const uint32_t value : { 1234u, 5678u, 9012u })
    {
        const uint32_t constants[4] = { value, 0, 0, 0 };
        std::memcpy(data, constants, sizeof(constants));
        frameProcess->beginFrame({});
        ASSERT_EQ(frameProcess->submitCommandLists(CommandQueueType_Compute, lists, 1), RecluseResult_Ok);
        ASSERT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
        ASSERT_EQ(frameProcess->waitIdle(), RecluseResult_Ok);
        uint32_t* mapped = static_cast<uint32_t*>(output->map({ 0, 16 }));
        ASSERT_NE(mapped, nullptr);
        EXPECT_EQ(mapped[0], value);
        EXPECT_EQ(output->unmap(mapped, { 0, 0 }), RecluseResult_Ok);
    }
    uint32_t* mapped = static_cast<uint32_t*>(bundleOutput->map({ 0, 16 }));
    ASSERT_NE(mapped, nullptr);
    EXPECT_EQ(mapped[0], 777u);
    EXPECT_EQ(bundleOutput->unmap(mapped, { 0, 0 }), RecluseResult_Ok);

    // Another list cannot use the view.
    CommandList other(arena);
    other.begin();
    other.bindPipeline(pipeline);
    other.bindResourceTable(views, sizeof(views));
    other.dispatch(1, 1, 1);
    other.end();
    CommandList* otherLists[] = { &other };
    frameProcess->beginFrame({});
    EXPECT_EQ(frameProcess->submitCommandLists(CommandQueueType_Compute, otherLists, 1), RecluseResult_Failed);
    EXPECT_EQ(device->processFrame(frameProcess->endFrame()), RecluseResult_Ok);
    EXPECT_EQ(device->freePipeline(pipeline), RecluseResult_Ok);
}
