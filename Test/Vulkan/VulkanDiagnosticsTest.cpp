#include <Recluse/RenderApi/Context.hpp>
#include <Platform/Vulkan/VulkanContext.hpp>
#include <gtest/gtest.h>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

using namespace Recluse;
using namespace Recluse::RenderApi;

TEST(VulkanDiagnostics, DeliversGenericSeverityAndUserData)
{
    struct Capture
    {
        std::mutex mutex;
        std::vector<Context::DiagnosticSeverity> severities;
        std::vector<std::string> messages;
    } capture;
    Context::Description description = {};
    description.applicationName = "DiagnosticsTest";
    description.engineName = "RecluseRenderApiTest";
    description.diagnosticUserData = &capture;
    description.diagnosticCallback = [](Context::DiagnosticSeverity severity, const char* id,
        const char* message, void* user) {
        if (std::string(id) != "RecluseDiagnosticsTest")
            return;
        auto& output = *static_cast<Capture*>(user);
        std::lock_guard<std::mutex> lock(output.mutex);
        output.severities.push_back(severity);
        output.messages.emplace_back(message);
    };
    auto destroy = [](Context* value) { if (value) Context::free(value); };
    std::unique_ptr<Context, decltype(destroy)> context(Context::create(Api::Vulkan, description), destroy);
    if (!context || !context->isValid())
        GTEST_SKIP() << "Vulkan context unavailable.";
    EXPECT_FALSE(context->isValidationEnabled());
    const auto instance = static_cast<Vulkan::VulkanContext*>(context.get())->getInstance();
    const auto submit = reinterpret_cast<PFN_vkSubmitDebugUtilsMessageEXT>(
        vkGetInstanceProcAddr(instance, "vkSubmitDebugUtilsMessageEXT"));
    if (!submit)
        GTEST_SKIP() << "Vulkan debug diagnostics unavailable.";
    VkDebugUtilsMessengerCallbackDataEXT data = {};
    data.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CALLBACK_DATA_EXT;
    data.pMessageIdName = "RecluseDiagnosticsTest";
    data.pMessage = "Generic diagnostic callback test";
    for (const auto severity : { VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT,
        VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT, VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT })
        submit(instance, severity, VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT, &data);
    context.reset();
    ASSERT_EQ(capture.severities.size(), 3u);
    EXPECT_EQ(capture.severities[0], Context::DiagnosticSeverity::Info);
    EXPECT_EQ(capture.severities[1], Context::DiagnosticSeverity::Warning);
    EXPECT_EQ(capture.severities[2], Context::DiagnosticSeverity::Error);
    ASSERT_EQ(capture.messages.size(), 3u);
    for (const auto& message : capture.messages)
        EXPECT_EQ(message, "Generic diagnostic callback test");
}
