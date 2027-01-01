#include <Recluse/RenderApi/Context.hpp>
#include <Recluse/RenderApi/Adapter.hpp>
#include <Recluse/RenderApi/Resource.hpp>
#include <Recluse/RenderApi/Device.hpp>
#include <Recluse/System/Window.hpp>
#include <Platform/Vulkan/VulkanHdr.hpp>
#include <gtest/gtest.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

using namespace Recluse;
using namespace Recluse::RenderApi;
using namespace Recluse::RenderApi::Vulkan;

namespace {
const uint32_t hdrVertex[] = {
#include "HdrOutputVert.inc"
};
const uint32_t hdrFragment[] = {
#include "HdrOutputFrag.inc"
};

Swapchain::HdrMetadata metadata()
{
    return {{0.708f, 0.292f}, {0.170f, 0.797f}, {0.131f, 0.046f},
        {0.3127f, 0.3290f}, 1000.0f, 0.005f, 1000.0f, 400.0f};
}

Swapchain::Description request(ResourceFormat format, ColorSpace space)
{
    Swapchain::Description desc = {};
    desc.format = format;
    desc.colorSpace = space;
    return desc;
}

ShaderDescription shader(const uint32_t* words, size_t size)
{
    ShaderDescription result;
    result.byteCode = reinterpret_cast<const char*>(words);
    result.byteCodeSizeBytes = static_cast<U32>(size);
    result.entryPoint = "main";
    return result;
}

class VulkanHdrTest : public ::testing::Test
{
protected:
    bool initialize()
    {
        Context::Description desc = {};
        desc.applicationName = "HdrTests";
        desc.engineName = "RecluseRenderApiTests";
        desc.enableValidation = true;
        desc.diagnosticUserData = this;
        desc.diagnosticCallback = [](Context::DiagnosticSeverity severity, const char*, const char* message, void* user) {
            if (severity != Context::DiagnosticSeverity::Error)
                return;
            auto* self = static_cast<VulkanHdrTest*>(user);
            std::lock_guard<std::mutex> lock(self->validationMutex);
            self->validationErrors.emplace_back(message);
        };
        context = Context::create(Api::Vulkan, desc);
        if (!context || !context->isValid()) return false;
        if (!context->isValidationEnabled()) {
            unavailable = "Backend validation or diagnostic delivery unavailable";
            return false;
        }
        U32 count = context->enumerateAdapterInformation(nullptr, 0);
        if (!count) return false;
        std::vector<Adapter::Information> adapters(count);
        context->enumerateAdapterInformation(adapters.data(), count);
        adapter = context->createAdapter(adapters.front().index);
        if (!adapter) return false;
        CommandQueueType queues[] = { CommandQueueType_Graphics, CommandQueueType_Compute, CommandQueueType_Copy };
        Device::Description deviceDesc = {};
        deviceDesc.queueTypes = queues;
        deviceDesc.queueTypeCount = 3;
        device = adapter->createDevice(deviceDesc);
        return device != nullptr;
    }
    void TearDown() override
    {
        if (frames && device) { frames->waitIdle(); device->freeFrameProcess(frames); }
        if (device && adapter) adapter->freeDevice(device);
        if (adapter && context) context->freeAdapter(adapter);
        if (context) Context::free(context);
        for (const auto& error : validationErrors) ADD_FAILURE() << error;
    }
    Context* context = nullptr;
    Adapter* adapter = nullptr;
    Device* device = nullptr;
    FrameProcess* frames = nullptr;
    const char* unavailable = "Vulkan graphics device unavailable";
    std::mutex validationMutex;
    std::vector<std::string> validationErrors;
};

double pqReference(double nits)
{
    const double m1 = 2610.0 / 16384, m2 = 2523.0 / 32;
    const double c1 = 3424.0 / 4096, c2 = 2413.0 / 128, c3 = 2392.0 / 128;
    double p = std::pow(std::fmax(0.0, std::fmin(1.0, nits / 10000.0)), m1);
    return std::pow((c1 + c2 * p) / (1 + c3 * p), m2);
}

float halfToFloat(uint16_t h)
{
    const int sign = (h & 0x8000) ? -1 : 1;
    const int exponent = (h >> 10) & 31;
    const int fraction = h & 1023;
    if (!exponent) return sign * std::ldexp(static_cast<float>(fraction), -24);
    if (exponent == 31) return fraction ? std::numeric_limits<float>::quiet_NaN() : sign * std::numeric_limits<float>::infinity();
    return sign * std::ldexp(static_cast<float>(1024 + fraction), exponent - 25);
}
}

TEST(VulkanHdrMapping, PackedFormatsAndColorSpacesRoundTrip)
{
    const std::array<std::pair<ResourceFormat, VkFormat>, 3> formats = {{
        {ResourceFormat_R10G10B10A2_Unorm, VK_FORMAT_A2B10G10R10_UNORM_PACK32},
        {ResourceFormat_B10G10R10A2_Unorm, VK_FORMAT_A2R10G10B10_UNORM_PACK32},
        {ResourceFormat_R16G16B16A16_Float, VK_FORMAT_R16G16B16A16_SFLOAT}}};
    for (const auto& pair : formats) {
        EXPECT_EQ(getVulkanFormat(pair.first), pair.second);
        EXPECT_EQ(getResourceFormat(pair.second), pair.first);
        EXPECT_EQ(getElementSizeBytes(pair.second), pair.first == ResourceFormat_R16G16B16A16_Float ? 8u : 4u);
    }
    for (const auto& pair : std::array<std::pair<ColorSpace, VkColorSpaceKHR>, 3>{{
        {ColorSpace_Srgb, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
        {ColorSpace_Hdr10, VK_COLOR_SPACE_HDR10_ST2084_EXT},
        {ColorSpace_ScRgb, VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT}}}) {
        VkColorSpaceKHR native = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
        EXPECT_TRUE(getVulkanColorSpace(pair.first, native));
        EXPECT_EQ(native, pair.second);
        EXPECT_EQ(getColorSpace(native), pair.first);
    }
    VkColorSpaceKHR native;
    EXPECT_TRUE(getVulkanColorSpace(ColorSpace_Unknown, native));
    EXPECT_EQ(native, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR);
    EXPECT_FALSE(getVulkanColorSpace(static_cast<ColorSpace>(999), native));
    EXPECT_EQ(getColorSpace(static_cast<VkColorSpaceKHR>(999)), ColorSpace_Unknown);
}

TEST(HdrSelection, StrictFallbackAndDefaults)
{
    const Swapchain::SurfaceFormat sdr = {ResourceFormat_B8G8R8A8_Unorm, ColorSpace_Srgb};
    const Swapchain::SurfaceFormat hdr = {ResourceFormat_R10G10B10A2_Unorm, ColorSpace_Hdr10};
    const Swapchain::SurfaceFormat scrgb = {ResourceFormat_R16G16B16A16_Float, ColorSpace_ScRgb};
    Swapchain::SurfaceFormat selected = {};
    Bool fallback = true;
    auto desc = request(ResourceFormat_R10G10B10A2_Unorm, ColorSpace_Hdr10);
    EXPECT_FALSE(Swapchain::selectSurfaceFormat(desc, {}, selected, fallback));
    EXPECT_EQ(selected.format, ResourceFormat_Unknown);
    EXPECT_FALSE(fallback);
    EXPECT_FALSE(Swapchain::selectSurfaceFormat(desc, {{sdr}}, selected, fallback));
    EXPECT_FALSE(Swapchain::selectSurfaceFormat(desc, {{scrgb}}, selected, fallback));
    ASSERT_TRUE(Swapchain::selectSurfaceFormat(desc, {{sdr, hdr, scrgb}}, selected, fallback));
    EXPECT_FALSE(fallback);
    EXPECT_EQ(selected.format, hdr.format);
    EXPECT_EQ(selected.colorSpace, hdr.colorSpace);
    desc.allowSdrFallback = true;
    ASSERT_TRUE(Swapchain::selectSurfaceFormat(desc, {{scrgb, sdr}}, selected, fallback));
    EXPECT_TRUE(fallback);
    EXPECT_EQ(selected.format, sdr.format);
    EXPECT_EQ(selected.colorSpace, sdr.colorSpace);
    EXPECT_FALSE(Swapchain::selectSurfaceFormat(desc, {{scrgb}}, selected, fallback));
    desc = request(ResourceFormat_R16G16B16A16_Float, ColorSpace_ScRgb);
    ASSERT_TRUE(Swapchain::selectSurfaceFormat(desc, {{hdr, scrgb}}, selected, fallback));
    EXPECT_EQ(selected.format, scrgb.format);
    EXPECT_FALSE(fallback);
    desc.format = ResourceFormat_R10G10B10A2_Unorm;
    EXPECT_FALSE(Swapchain::selectSurfaceFormat(desc, {{hdr, scrgb}}, selected, fallback));
    desc = request(ResourceFormat_R8G8B8A8_Unorm, ColorSpace_Unknown);
    ASSERT_TRUE(Swapchain::selectSurfaceFormat(desc, {{sdr}}, selected, fallback));
    EXPECT_FALSE(fallback);
    EXPECT_EQ(selected.colorSpace, ColorSpace_Srgb);
    desc = {};
    ASSERT_TRUE(Swapchain::selectSurfaceFormat(desc, {{hdr, sdr}}, selected, fallback));
    EXPECT_EQ(selected.format, sdr.format);
    EXPECT_EQ(selected.colorSpace, sdr.colorSpace);
    EXPECT_FALSE(fallback);
    desc.format = static_cast<ResourceFormat>(999);
    EXPECT_FALSE(Swapchain::selectSurfaceFormat(desc, {{sdr}}, selected, fallback));
    desc = request(ResourceFormat_Unknown, ColorSpace_Hdr10);
    desc.allowSdrFallback = true;
    EXPECT_FALSE(Swapchain::selectSurfaceFormat(desc, {{hdr, sdr}}, selected, fallback));
    desc = request(ResourceFormat_R8G8B8A8_Unorm, static_cast<ColorSpace>(999));
    EXPECT_FALSE(Swapchain::selectSurfaceFormat(desc, {{sdr}}, selected, fallback));
}

TEST(HdrMetadata, ValidatesChromaticitiesAndLuminance)
{
    auto m = metadata();
    EXPECT_TRUE(Swapchain::validateHdrMetadata(m));
    m.redPrimary[0] = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(Swapchain::validateHdrMetadata(m));
    m = metadata(); m.whitePoint[1] = 0;
    EXPECT_FALSE(Swapchain::validateHdrMetadata(m));
    m = metadata(); m.bluePrimary[0] = 1;
    EXPECT_FALSE(Swapchain::validateHdrMetadata(m));
    m = metadata(); m.minLuminance = -1;
    EXPECT_FALSE(Swapchain::validateHdrMetadata(m));
    m = metadata(); m.minLuminance = m.maxLuminance;
    EXPECT_FALSE(Swapchain::validateHdrMetadata(m));
    m = metadata(); m.maxLuminance = 10001;
    EXPECT_FALSE(Swapchain::validateHdrMetadata(m));
    m = metadata(); m.maxContentLightLevel = std::numeric_limits<float>::infinity();
    EXPECT_FALSE(Swapchain::validateHdrMetadata(m));
    m = metadata(); m.maxFrameAverageLightLevel = 1001;
    EXPECT_FALSE(Swapchain::validateHdrMetadata(m));
}

TEST_F(VulkanHdrTest, OffscreenOutputEncodesAndPreservesChannels)
{
    if (!initialize()) GTEST_SKIP() << unavailable;
    DescriptorTableLayout entry = {DescriptorType_ConstantBuffer, ResourceViewDimension_Buffer, 0, 0, 1};
    const auto layout = device->createDescriptorLayout(&entry, 1);
    ASSERT_TRUE(layout.isValid());
    FrameProcess::Description frameDesc = {};
    frameDesc.maxFramesInFlight = 1;
    frameDesc.numCommandListJobThreads = 1;
    frames = device->createFrameProcess(frameDesc);
    ASSERT_NE(frames, nullptr);
    // Unequal channels catch reversed packed-format channel ordering. White spans defined luminances.
    const std::array<std::array<float, 3>, 6> inputs = {{{80, 80, 80}, {1000, 1000, 1000},
        {1000, 200, 30}, {0, 0, 0}, {-40, 0, 80}, {10000, 10000, 10000}}};
    for (ResourceFormat format : {ResourceFormat_R10G10B10A2_Unorm,
        ResourceFormat_B10G10R10A2_Unorm, ResourceFormat_R16G16B16A16_Float})
    {
        SCOPED_TRACE(static_cast<int>(format));
        PipelineDescription graphics(PipelineType_Graphics);
        graphics.layoutHandle = layout;
        graphics.info.graphics.vs = shader(hdrVertex, sizeof(hdrVertex));
        graphics.info.graphics.ps = shader(hdrFragment, sizeof(hdrFragment));
        graphics.info.graphics.numColorAttachments = 1;
        graphics.info.graphics.colorAttachmentFormats[0] = format;
        Pipeline pipeline = device->createPipeline(graphics);
        ASSERT_TRUE(pipeline.isValid());
        Resource::Description targetDesc = {};
        targetDesc.type = ResourceType_Texture2D;
        targetDesc.width = targetDesc.height = targetDesc.depthOrArraySize = 1;
        targetDesc.format = format;
        targetDesc.usage = ResourceUsage_RenderTarget;
        Resource* target = device->createResource(targetDesc);
        ASSERT_NE(target, nullptr);
        ResourceViewDescription viewDesc = {};
        viewDesc.type = ResourceViewType_RenderTarget;
        viewDesc.dimension = ResourceViewDimension_2D;
        viewDesc.format = format;
        viewDesc.texture.mipLevelCount = 1; viewDesc.texture.arrayLayerCount = 1;
        ResourceView targetView = target->asView(viewDesc);
        ASSERT_NE(targetView, 0u);
        const U32 bytes = format == ResourceFormat_R16G16B16A16_Float ? 8 : 4;
        Resource::Description readDesc = {};
        readDesc.type = ResourceType_Buffer;
        readDesc.width = bytes;
        readDesc.memoryUsage = ResourceMemoryUsage_Readback;
        Resource* readback = device->createResource(readDesc);
        ASSERT_NE(readback, nullptr);
        for (const auto& rgb : inputs)
        {
            SCOPED_TRACE(::testing::Message() << rgb[0] << "," << rgb[1] << "," << rgb[2]);
            float constants[8] = {rgb[0], rgb[1], rgb[2], 0,
                format == ResourceFormat_R16G16B16A16_Float ? 0.0f : 1.0f, 0, 0, 0};
            Resource::Description uniformDesc = {};
            uniformDesc.type = ResourceType_Buffer;
            uniformDesc.width = sizeof(constants);
            uniformDesc.memoryUsage = ResourceMemoryUsage_Dynamic;
            uniformDesc.usage = ResourceUsage_ConstantBuffer;
            Resource* uniform = device->createResource(uniformDesc, constants, sizeof(constants));
            ASSERT_NE(uniform, nullptr);
            ResourceView uniformView = uniform->asCbv(0, sizeof(constants));
            ASSERT_NE(uniformView, 0u);
            memory_arena arena(R_MB(16));
            CommandList list(arena);
            list.begin();
            list.transition(target, ResourceState_RenderTarget);
            list.bindRenderTargets(&targetView, 1);
            list.setViewport({0, 0, 1, 1, 0, 1});
            list.setScissor({0, 0, 1, 1});
            list.bindPipeline(pipeline);
            list.bindResourceTable(&uniformView, sizeof(uniformView));
            list.drawInstanced(3, 1, 0, 0);
            list.transition(target, ResourceState_CopySource);
            list.transition(readback, ResourceState_CopyDestination);
            list.copyResource(readback, target);
            list.end();
            frames->beginFrame({});
            CommandList* lists[] = {&list};
            ASSERT_EQ(frames->submitCommandLists(CommandQueueType_Graphics, lists, 1), RecluseResult_Ok);
            ASSERT_EQ(device->processFrame(frames->endFrame()), RecluseResult_Ok);
            ASSERT_EQ(frames->waitIdle(), RecluseResult_Ok);
            void* mapped = readback->map({0, bytes});
            ASSERT_NE(mapped, nullptr);
            if (format == ResourceFormat_R16G16B16A16_Float)
            {
                uint16_t values[4]; std::memcpy(values, mapped, sizeof(values));
                for (int c = 0; c < 3; ++c)
                    EXPECT_NEAR(halfToFloat(values[c]), rgb[c] / 80.0, 0.01);
                EXPECT_FLOAT_EQ(halfToFloat(values[3]), 1.0f);
                if (rgb[0] == 1000) EXPECT_GT(halfToFloat(values[0]), 1.0f);
                if (rgb[0] == -40) EXPECT_FLOAT_EQ(halfToFloat(values[0]), -0.5f);
            }
            else
            {
                uint32_t packed; std::memcpy(&packed, mapped, sizeof(packed));
                const double matrix[3][3] = {{0.627404, 0.329283, 0.043313},
                    {0.069097, 0.919540, 0.011362}, {0.016391, 0.088013, 0.895595}};
                for (int c = 0; c < 3; ++c)
                {
                    double nits = 0;
                    for (int i = 0; i < 3; ++i) nits += matrix[c][i] * rgb[i];
                    int shift = 10 * (format == ResourceFormat_R10G10B10A2_Unorm ? c : 2 - c);
                    EXPECT_NEAR(static_cast<double>((packed >> shift) & 1023),
                        std::round(pqReference(nits) * 1023), 2.0);
                }
                EXPECT_EQ(packed >> 30, 3u);
            }
            EXPECT_EQ(readback->unmap(mapped, {0, 0}), RecluseResult_Ok);
            EXPECT_EQ(device->freeResource(uniform), RecluseResult_Ok);
        }
        EXPECT_EQ(device->freeResource(readback), RecluseResult_Ok);
        EXPECT_EQ(device->freeResource(target), RecluseResult_Ok);
        EXPECT_EQ(device->freePipeline(pipeline), RecluseResult_Ok);
    }
    EXPECT_EQ(device->freeDescriptorLayout(layout), RecluseResult_Ok);
}

TEST_F(VulkanHdrTest, SdrRebuildAndStrictFallback)
{
    if (!initialize()) GTEST_SKIP() << unavailable;
    auto destroyWindow = [](Window* p) { if (p) Window::destroy(p); };
    std::unique_ptr<Window, decltype(destroyWindow)> window(Window::create("HDR presentation test", 0, 0, 64, 64), destroyWindow);
    if (!window) GTEST_SKIP() << "Window system unavailable.";
    Swapchain::Capabilities available;
    available.formats.push_back({ ResourceFormat_R10G10B10A2_Unorm, ColorSpace_Hdr10 });
    available.supportsHdrMetadata = true;
    EXPECT_EQ(device->querySwapchainCapabilities(nullptr, available), RecluseResult_InvalidArgs);
    EXPECT_TRUE(available.formats.empty());
    EXPECT_FALSE(available.supportsHdrMetadata);
    ASSERT_EQ(device->querySwapchainCapabilities(window->getNativeHandle(), available), RecluseResult_Ok);
    ASSERT_FALSE(available.formats.empty());
    for (const auto& pair : available.formats)
    {
        EXPECT_NE(pair.format, ResourceFormat_Unknown);
        EXPECT_NE(pair.colorSpace, ColorSpace_Unknown);
    }
    if (available.supportsHdrMetadata)
        EXPECT_TRUE(std::any_of(available.formats.begin(), available.formats.end(),
            [](const Swapchain::SurfaceFormat& pair) { return pair.colorSpace == ColorSpace_Hdr10; }));
    auto desc = request(ResourceFormat_R8G8B8A8_Unorm, ColorSpace_Unknown);
    desc.renderWidth = window->getWidth(); desc.renderHeight = window->getHeight();
    desc.numFrames = 2; desc.presentMode = Swapchain::PresentMode_VSync;
    desc.windowHandle = window->getNativeHandle();
    auto defaultFormat = desc;
    defaultFormat.format = ResourceFormat_Unknown;
    Swapchain* defaultChain = device->createSwapchain(defaultFormat);
    ASSERT_NE(defaultChain, nullptr);
    const auto defaultActual = defaultChain->getDescription();
    EXPECT_EQ(defaultActual.colorSpace, ColorSpace_Srgb);
    EXPECT_TRUE(Swapchain::isSdrFormatPair(defaultActual.format, defaultActual.colorSpace));
    ASSERT_EQ(device->freeSwapchain(defaultChain), RecluseResult_Ok);
    Swapchain* chain = device->createSwapchain(desc);
    ASSERT_NE(chain, nullptr) << "A usable SDR swapchain is required for the regression.";
    auto actual = chain->getDescription();
    EXPECT_EQ(actual.colorSpace, ColorSpace_Srgb);
    EXPECT_EQ(chain->setHdrMetadata(metadata()), RecluseResult_Failed);
    ASSERT_GT(actual.numFrames, 0u);
    for (U32 i = 0; i < actual.numFrames; ++i)
    {
        auto* image = chain->backBuffer(i);
        ASSERT_NE(image, nullptr);
        ResourceViewDescription view = {};
        view.type = ResourceViewType_RenderTarget; view.dimension = ResourceViewDimension_2D;
        view.format = actual.format; view.texture.mipLevelCount = 1; view.texture.arrayLayerCount = 1;
        EXPECT_NE(image->asView(view), 0u);
    }
    for (U32 i = 0; i < actual.numFrames; ++i)
    {
        ResourceViewDescription wrong = {};
        wrong.type = ResourceViewType_RenderTarget; wrong.dimension = ResourceViewDimension_2D;
        wrong.format = ResourceFormat_R16G16B16A16_Float;
        wrong.texture.mipLevelCount = 1; wrong.texture.arrayLayerCount = 1;
        EXPECT_EQ(chain->backBuffer(i)->asView(wrong), 0u);
    }
    desc.allowSdrFallback = true;
    ASSERT_EQ(chain->rebuild(desc), RecluseResult_Ok);
    actual = chain->getDescription();
    EXPECT_TRUE(actual.allowSdrFallback);
    EXPECT_EQ(actual.colorSpace, ColorSpace_Srgb);
    EXPECT_EQ(actual.renderWidth, desc.renderWidth);
    EXPECT_EQ(actual.renderHeight, desc.renderHeight);
    ASSERT_GT(actual.numFrames, 0u);
    for (U32 i = 0; i < actual.numFrames; ++i)
    {
        Resource* image = chain->backBuffer(i); ASSERT_NE(image, nullptr);
        ResourceViewDescription view = {}; view.type = ResourceViewType_RenderTarget;
        view.dimension = ResourceViewDimension_2D; view.format = actual.format;
        view.texture.mipLevelCount = 1; view.texture.arrayLayerCount = 1;
        EXPECT_NE(image->asView(view), 0u);
    }
    for (const auto& pair : available.formats)
    {
        if (!Swapchain::isSdrFormatPair(pair.format, pair.colorSpace) || pair.format == actual.format) continue;
        auto alternative = desc;
        alternative.format = pair.format;
        ASSERT_EQ(chain->rebuild(alternative), RecluseResult_Ok);
        actual = chain->getDescription();
        EXPECT_EQ(actual.format, pair.format);
        EXPECT_EQ(actual.colorSpace, ColorSpace_Srgb);
        ASSERT_GT(actual.numFrames, 0u);
        for (U32 i = 0; i < actual.numFrames; ++i)
        {
            Resource* image = chain->backBuffer(i); ASSERT_NE(image, nullptr);
            ResourceViewDescription view = {}; view.type = ResourceViewType_RenderTarget;
            view.dimension = ResourceViewDimension_2D; view.format = actual.format;
            view.texture.mipLevelCount = 1; view.texture.arrayLayerCount = 1;
            EXPECT_NE(image->asView(view), 0u);
        }
        break;
    }
    ASSERT_EQ(device->freeSwapchain(chain), RecluseResult_Ok);

    for (auto wanted : {request(ResourceFormat_R10G10B10A2_Unorm, ColorSpace_Hdr10),
                        request(ResourceFormat_B10G10R10A2_Unorm, ColorSpace_Hdr10),
                        request(ResourceFormat_R16G16B16A16_Float, ColorSpace_ScRgb)})
    {
        wanted.renderWidth = desc.renderWidth; wanted.renderHeight = desc.renderHeight;
        wanted.numFrames = desc.numFrames; wanted.presentMode = desc.presentMode; wanted.windowHandle = desc.windowHandle;
        SCOPED_TRACE(static_cast<int>(wanted.format));
        Swapchain::SurfaceFormat selected = {}; Bool fellBack = false;
        if (Swapchain::selectSurfaceFormat(wanted, available, selected, fellBack)) continue;
        EXPECT_EQ(device->createSwapchain(wanted), nullptr);
        wanted.allowSdrFallback = true;
        chain = device->createSwapchain(wanted);
        ASSERT_NE(chain, nullptr);
        const auto fallbackDescription = chain->getDescription();
        EXPECT_EQ(fallbackDescription.colorSpace, ColorSpace_Srgb);
        EXPECT_TRUE(Swapchain::isSdrFormatPair(fallbackDescription.format, fallbackDescription.colorSpace));
        EXPECT_FALSE(chain->supportsHdrMetadata());
        EXPECT_EQ(chain->setHdrMetadata(metadata()), RecluseResult_Failed);
        ASSERT_EQ(device->freeSwapchain(chain), RecluseResult_Ok);
    }
}

TEST_F(VulkanHdrTest, SurfaceNegotiationDrawRebuildAndMetadata)
{
    if (!initialize()) GTEST_SKIP() << unavailable;
    auto destroyWindow = [](Window* p) { if (p) Window::destroy(p); };
    std::unique_ptr<Window, decltype(destroyWindow)> window(Window::create("HDR presentation test", 0, 0, 64, 64), destroyWindow);
    if (!window) GTEST_SKIP() << "Window system unavailable.";
    Swapchain::Capabilities available;
    ASSERT_EQ(device->querySwapchainCapabilities(window->getNativeHandle(), available), RecluseResult_Ok);
    ASSERT_FALSE(available.formats.empty());
    auto desc = request(ResourceFormat_R8G8B8A8_Unorm, ColorSpace_Unknown);
    desc.renderWidth = window->getWidth(); desc.renderHeight = window->getHeight();
    desc.numFrames = 2; desc.presentMode = Swapchain::PresentMode_VSync;
    desc.windowHandle = window->getNativeHandle();
    Swapchain* chain = device->createSwapchain(desc);
    ASSERT_NE(chain, nullptr) << "A usable SDR swapchain is required for the regression.";
    auto actual = chain->getDescription();
    EXPECT_EQ(actual.colorSpace, ColorSpace_Srgb);
    EXPECT_EQ(chain->setHdrMetadata(metadata()), RecluseResult_Failed);
    ASSERT_GT(actual.numFrames, 0u);
    for (U32 i = 0; i < actual.numFrames; ++i)
    {
        auto* image = chain->backBuffer(i);
        ASSERT_NE(image, nullptr);
        ResourceViewDescription view = {};
        view.type = ResourceViewType_RenderTarget; view.dimension = ResourceViewDimension_2D;
        view.format = actual.format; view.texture.mipLevelCount = 1; view.texture.arrayLayerCount = 1;
        EXPECT_NE(image->asView(view), 0u);
    }
    ASSERT_EQ(device->freeSwapchain(chain), RecluseResult_Ok);

    DescriptorTableLayout entry = {DescriptorType_ConstantBuffer, ResourceViewDimension_Buffer, 0, 0, 1};
    auto layout = device->createDescriptorLayout(&entry, 1);
    ASSERT_TRUE(layout.isValid());
    float constants[8] = {400, 200, 80, 0, 1, 0, 0, 0};
    Resource::Description uniformDesc = {};
    uniformDesc.type = ResourceType_Buffer; uniformDesc.width = sizeof(constants);
    uniformDesc.memoryUsage = ResourceMemoryUsage_Dynamic; uniformDesc.usage = ResourceUsage_ConstantBuffer;
    Resource* uniform = device->createResource(uniformDesc, constants, sizeof(constants));
    ASSERT_NE(uniform, nullptr);
    auto uniformView = uniform->asCbv(0, sizeof(constants));
    ASSERT_NE(uniformView, 0u);
    FrameProcess::Description frameDesc = {}; frameDesc.maxFramesInFlight = 2; frameDesc.numCommandListJobThreads = 1;
    frames = device->createFrameProcess(frameDesc);
    ASSERT_NE(frames, nullptr);
    U32 modes = 0;
    for (auto wanted : {request(ResourceFormat_R10G10B10A2_Unorm, ColorSpace_Hdr10),
                        request(ResourceFormat_B10G10R10A2_Unorm, ColorSpace_Hdr10),
                        request(ResourceFormat_R16G16B16A16_Float, ColorSpace_ScRgb)})
    {
        wanted.renderWidth = desc.renderWidth; wanted.renderHeight = desc.renderHeight;
        wanted.numFrames = desc.numFrames; wanted.presentMode = desc.presentMode; wanted.windowHandle = desc.windowHandle;
        SCOPED_TRACE(static_cast<int>(wanted.format));
        Swapchain::SurfaceFormat selected = {}; Bool fallback = false;
        const bool advertised = Swapchain::selectSurfaceFormat(wanted, available, selected, fallback);
        if (!advertised) continue;
        ++modes;
        constants[4] = wanted.colorSpace == ColorSpace_Hdr10 ? 1.0f : 0.0f;
        void* uniformData = uniform->map({0, sizeof(constants)});
        ASSERT_NE(uniformData, nullptr);
        std::memcpy(uniformData, constants, sizeof(constants));
        ASSERT_EQ(uniform->unmap(uniformData, {0, sizeof(constants)}), RecluseResult_Ok);
        chain = device->createSwapchain(wanted);
        ASSERT_NE(chain, nullptr) << "Advertised HDR format must create successfully.";
        actual = chain->getDescription();
        ASSERT_EQ(actual.format, wanted.format);
        ASSERT_EQ(actual.colorSpace, wanted.colorSpace);
        ASSERT_GT(actual.numFrames, 0u);
        for (U32 i = 0; i < actual.numFrames; ++i)
        {
            auto* image = chain->backBuffer(i); ASSERT_NE(image, nullptr);
            ResourceViewDescription view = {}; view.type = ResourceViewType_RenderTarget;
            view.dimension = ResourceViewDimension_2D; view.format = actual.format;
            view.texture.mipLevelCount = 1; view.texture.arrayLayerCount = 1;
            EXPECT_NE(image->asView(view), 0u);
        }
        EXPECT_EQ(chain->supportsHdrMetadata(), wanted.colorSpace == ColorSpace_Hdr10 && available.supportsHdrMetadata);
        const auto metadataResult = chain->setHdrMetadata(metadata());
        if (chain->supportsHdrMetadata())
            EXPECT_EQ(metadataResult, RecluseResult_Ok);
        else EXPECT_EQ(metadataResult, RecluseResult_Failed) << "HDR metadata unsupported for this output mode.";
        auto invalid = metadata(); invalid.maxLuminance = -1;
        EXPECT_EQ(chain->setHdrMetadata(invalid), RecluseResult_InvalidArgs);
        PipelineDescription graphics(PipelineType_Graphics); graphics.layoutHandle = layout;
        graphics.info.graphics.vs = shader(hdrVertex, sizeof(hdrVertex));
        graphics.info.graphics.ps = shader(hdrFragment, sizeof(hdrFragment));
        graphics.info.graphics.numColorAttachments = 1; graphics.info.graphics.colorAttachmentFormats[0] = actual.format;
        Pipeline pipeline = device->createPipeline(graphics); ASSERT_TRUE(pipeline.isValid());
        FrameProcess::FrameDescription frame = {}; frame.swapchain = chain;
        frames->beginFrame(frame);
        Resource* image = chain->currentBackbuffer(); ASSERT_NE(image, nullptr);
        ResourceViewDescription view = {}; view.type = ResourceViewType_RenderTarget;
        view.dimension = ResourceViewDimension_2D; view.format = actual.format;
        view.texture.mipLevelCount = 1; view.texture.arrayLayerCount = 1;
        ResourceView rtv = image->asView(view); ASSERT_NE(rtv, 0u);
        memory_arena arena(R_MB(16)); CommandList list(arena); list.begin();
        list.transition(image, ResourceState_RenderTarget); list.bindRenderTargets(&rtv, 1);
        list.setViewport({0, 0, float(actual.renderWidth), float(actual.renderHeight), 0, 1});
        list.setScissor({0, 0, float(actual.renderWidth), float(actual.renderHeight)});
        list.bindPipeline(pipeline); list.bindResourceTable(&uniformView, sizeof(uniformView));
        list.drawInstanced(3, 1, 0, 0); list.transition(image, ResourceState_Present); list.end();
        CommandList* lists[] = {&list};
        ASSERT_EQ(frames->submitCommandLists(CommandQueueType_Graphics, lists, 1), RecluseResult_Ok);
        ASSERT_EQ(device->processFrame(frames->endFrame()), RecluseResult_Ok);
        ASSERT_EQ(frames->waitIdle(), RecluseResult_Ok);
        // Force a same-size mode change, then restore the advertised HDR mode.
        ASSERT_EQ(chain->rebuild(desc), RecluseResult_Ok);
        EXPECT_EQ(chain->getDescription().colorSpace, ColorSpace_Srgb);
        ASSERT_EQ(chain->rebuild(wanted), RecluseResult_Ok);
        actual = chain->getDescription();
        EXPECT_EQ(actual.colorSpace, wanted.colorSpace);
        EXPECT_EQ(actual.format, wanted.format);
        for (U32 i = 0; i < actual.numFrames; ++i)
        {
            Resource* rebuiltImage = chain->backBuffer(i);
            ASSERT_NE(rebuiltImage, nullptr);
            EXPECT_NE(rebuiltImage->asView(view), 0u);
        }
        frames->beginFrame(frame);
        image = chain->currentBackbuffer();
        ASSERT_NE(image, nullptr);
        rtv = image->asView(view);
        ASSERT_NE(rtv, 0u);
        memory_arena rebuiltArena(R_MB(16));
        CommandList rebuiltList(rebuiltArena);
        rebuiltList.begin();
        rebuiltList.transition(image, ResourceState_RenderTarget);
        rebuiltList.bindRenderTargets(&rtv, 1);
        rebuiltList.setViewport({0, 0, float(actual.renderWidth), float(actual.renderHeight), 0, 1});
        rebuiltList.setScissor({0, 0, float(actual.renderWidth), float(actual.renderHeight)});
        rebuiltList.bindPipeline(pipeline);
        rebuiltList.bindResourceTable(&uniformView, sizeof(uniformView));
        rebuiltList.drawInstanced(3, 1, 0, 0);
        rebuiltList.transition(image, ResourceState_Present);
        rebuiltList.end();
        CommandList* rebuiltLists[] = {&rebuiltList};
        ASSERT_EQ(frames->submitCommandLists(CommandQueueType_Graphics, rebuiltLists, 1), RecluseResult_Ok);
        ASSERT_EQ(device->processFrame(frames->endFrame()), RecluseResult_Ok);
        ASSERT_EQ(frames->waitIdle(), RecluseResult_Ok);
        ASSERT_EQ(device->freePipeline(pipeline), RecluseResult_Ok);
        ASSERT_EQ(device->freeSwapchain(chain), RecluseResult_Ok);
    }
    EXPECT_EQ(device->freeResource(uniform), RecluseResult_Ok);
    EXPECT_EQ(device->freeDescriptorLayout(layout), RecluseResult_Ok);
    if (!modes) GTEST_SKIP() << "No renderable HDR presentation pair for this window.";
}
