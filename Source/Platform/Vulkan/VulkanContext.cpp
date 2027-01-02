//
#include <Recluse/Messaging.hpp>
#include <Recluse/Math/MathCommons.hpp>
#include <Recluse/Serialization/Hasher.hpp>

#include "SupportGraph.hpp"
#include "VulkanContext.hpp"
#include "VulkanAdapter.hpp"

#include <vector>
#include <tuple>
#include <algorithm>

namespace Recluse {
namespace RenderApi {
namespace Vulkan {

static std::map<VulkanContext*, std::map<VkPhysicalDevice, VulkanAdapter>> m_adapterMap;
static uint kContextCounter = 0;

VKAPI_ATTR VkBool32 VKAPI_CALL VulkanContext::debugCallback(
    VkDebugUtilsMessageSeverityFlagBitsEXT      severity,
    VkDebugUtilsMessageTypeFlagsEXT             messageTypes,
    const VkDebugUtilsMessengerCallbackDataEXT* pCallbackData,
    void*                                       pUserData)
{
    auto* context = static_cast<VulkanContext*>(pUserData);
    if (context && context->m_diagnosticCallback)
    {
        const auto level = severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT ? DiagnosticSeverity::Error :
            severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT ? DiagnosticSeverity::Warning : DiagnosticSeverity::Info;
        context->m_diagnosticCallback(level, pCallbackData->pMessageIdName ? pCallbackData->pMessageIdName : "",
            pCallbackData->pMessage ? pCallbackData->pMessage : "", context->m_diagnosticUserData);
    }
    if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)
    {
        R_ERROR("Vulkan", "%s: %s", pCallbackData->pMessageIdName, pCallbackData->pMessage);
    }
    else if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT)
    {
        R_WARN("Vulkan", "%s: %s", pCallbackData->pMessageIdName, pCallbackData->pMessage);
    }
    else if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT)
    {
        R_INFO("Vulkan", "%s: %s", pCallbackData->pMessageIdName, pCallbackData->pMessage);
    }
    return VK_FALSE;
}

static uint32_t queryMaxVulkanVersion() {
    // vkEnumerateInstanceVersion is a core 1.1 function.
    // Fetch its pointer dynamically in case the loader or driver is Vulkan 1.0.
    static PFN_vkEnumerateInstanceVersion pfnEnumerateInstanceVersion = nullptr;

    if (!pfnEnumerateInstanceVersion)
        pfnEnumerateInstanceVersion = (PFN_vkEnumerateInstanceVersion) vkGetInstanceProcAddr(nullptr, "vkEnumerateInstanceVersion");

    if (!pfnEnumerateInstanceVersion) {
        // Function doesn't exist; driver/loader only supports Vulkan 1.0
        return VK_API_VERSION_1_0;
    }

    uint32_t apiVersion = VK_API_VERSION_1_0;
    VkResult result = pfnEnumerateInstanceVersion(&apiVersion);
    if (result != VK_SUCCESS) {
        return VK_API_VERSION_1_0;
    }
    return apiVersion;
}

static std::vector<const char*> enumerateAndCheckLayers(const Context::Description& description)
{
    std::vector<const char*> layerOptions;

    // Load the layer options.
    if (description.enableValidation)
        layerOptions.push_back("VK_LAYER_KHRONOS_validation");

    if (description.enableApiDump)
        layerOptions.push_back("VK_LAYER_LUNARG_api_dump");

    uint32_t layerCount = 0;
    VkResult result = vkEnumerateInstanceLayerProperties(&layerCount, nullptr);
    R_ASSERT(result == VK_SUCCESS);
    std::vector<VkLayerProperties> properties(layerCount);
    vkEnumerateInstanceLayerProperties(&layerCount, properties.data());
    R_ASSERT(result == VK_SUCCESS);

    for (uint i = 0; i < layerOptions.size(); ++i)
    {
        const char* layer = layerOptions[i];
        Bool found = false;

        for (uint j = 0; j < layerCount; ++j)
        {
            VkLayerProperties& props = properties[j];
            if (strcmp(props.layerName, layer) == 0)
            {
                found = true;
                break;
            }
        }

        if (!found)
        {
            // If not found, remove
            layerOptions.erase(layerOptions.begin() + i);
            --i;
        }
    }

    return layerOptions;
}

static std::vector<const char*> enumerateAndCheckExtensions(const Context::Description& description, uint32_t apiVersion)
{
    std::vector<const char*> extensionOptions {
        VK_KHR_SURFACE_EXTENSION_NAME,
        VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME,
#if defined(RECLUSE_WINDOWS)
        VK_KHR_WIN32_SURFACE_EXTENSION_NAME,
#endif
    };
    
    if (apiVersion < VK_API_VERSION_1_1)
    {
        // These extensions are redudant, but required if vulkan api version is < 1.1
        extensionOptions.push_back(VK_KHR_DEVICE_GROUP_CREATION_EXTENSION_NAME);
        extensionOptions.push_back(VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME);
    }

    if (description.enableDebugMarkers ||
        (apiVersion >= VK_API_VERSION_1_1 && (description.enableValidation || description.diagnosticCallback)))
        extensionOptions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    if (apiVersion < VK_API_VERSION_1_1 && (description.enableValidation || description.diagnosticCallback))
        extensionOptions.push_back(VK_EXT_DEBUG_REPORT_EXTENSION_NAME);

    std::vector<VkExtensionProperties> properties;
    uint32_t propertyCount = 0;
    VkResult result = vkEnumerateInstanceExtensionProperties(nullptr, &propertyCount, nullptr);
    R_ASSERT(result == VK_SUCCESS);
    properties.resize(propertyCount);
    result = vkEnumerateInstanceExtensionProperties(nullptr, &propertyCount, properties.data());
    R_ASSERT(result == VK_SUCCESS);

    for (uint i = 0; i < extensionOptions.size(); ++i)
    {
        const char* ext = extensionOptions[i];
        Bool found = false;
        for (uint j = 0;  j < propertyCount; ++j)
        {
            VkExtensionProperties& property = properties[j];
            if (strcmp(property.extensionName, ext) == 0)
            {
                found = true;
                break;
            }
        }

        if (!found)
        {
            extensionOptions.erase(extensionOptions.begin() + i);
            --i;
        }
    }
    R_ASSERT(result == VK_SUCCESS);
    

    return extensionOptions;
}

VulkanContext::VulkanContext(const Description& description, uint apiVersion)
    : Context(Api::Vulkan, ++kContextCounter)
    , m_instance(VK_NULL_HANDLE)
    , m_totalPhysicalDevices(0)
    , m_vulkanApiVersion(apiVersion)
    , pfnCreateDebugUtilsMessengerEXT(VK_NULL_HANDLE)
    , pfnDestroyDebugUtilsMessengerEXT(VK_NULL_HANDLE)
    , m_debugMessenger(VK_NULL_HANDLE)
{
    // Let's check the vulkan driver api version
    uint32_t maxVulkanVersion = queryMaxVulkanVersion();
    if (m_vulkanApiVersion > maxVulkanVersion)
    {
        R_WARN("Vulkan", "Requested vulkan version (v%d_%d) is not available, setting to max available (v%d_%d)",
            VK_VERSION_MAJOR(m_vulkanApiVersion), 
            VK_VERSION_MINOR(m_vulkanApiVersion), 
            VK_VERSION_MAJOR(maxVulkanVersion), 
            VK_VERSION_MINOR(maxVulkanVersion));
        m_vulkanApiVersion = maxVulkanVersion;
    }
    R_INFO("Vulkan", "Using Vulkan version %d_%d_%d.", 
        VK_VERSION_MAJOR(m_vulkanApiVersion), VK_VERSION_MINOR(m_vulkanApiVersion), VK_VERSION_PATCH(m_vulkanApiVersion));
    initialize(description);
}

void VulkanContext::initialize(const Description& description)
{
    VkApplicationInfo applicationInfo       = { };
    VkInstanceCreateInfo instanceCreateInfo = { };

    applicationInfo.sType                       = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    applicationInfo.pEngineName                 = description.engineName;
    applicationInfo.pApplicationName            = description.applicationName;
    applicationInfo.apiVersion                  = getApiVersion();
    applicationInfo.applicationVersion          = VK_MAKE_VERSION(0, 1, 0);
    applicationInfo.engineVersion               = VK_MAKE_VERSION(0, 1, 0);

    m_diagnosticCallback = description.diagnosticCallback;
    m_diagnosticUserData = description.diagnosticUserData;
    std::vector<const char*> layers             = enumerateAndCheckLayers(description);
    m_validationEnabled = description.enableValidation && std::find_if(layers.begin(), layers.end(),
        [](const char* name) { return strcmp(name, "VK_LAYER_KHRONOS_validation") == 0; }) != layers.end();
    if (description.enableValidation && !m_validationEnabled)
        R_WARN("Vulkan", "Requested validation layer is unavailable.");
    std::vector<const char*> extensions         = enumerateAndCheckExtensions(description, getApiVersion());
    m_extendedColorSpaces = std::find_if(extensions.begin(), extensions.end(),
        [](const char* name) { return strcmp(name, VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME) == 0; }) != extensions.end();
    
    instanceCreateInfo.sType                    = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    instanceCreateInfo.pApplicationInfo         = &applicationInfo;
    instanceCreateInfo.enabledLayerCount        = layers.size();
    instanceCreateInfo.ppEnabledLayerNames      = layers.data();
    instanceCreateInfo.enabledExtensionCount    = extensions.size();
    instanceCreateInfo.ppEnabledExtensionNames  = extensions.data();
    instanceCreateInfo.flags                    = 0;
    VkDebugUtilsMessengerCreateInfoEXT diagnostics = {};
    const bool debugUtilsEnabled = std::find_if(extensions.begin(), extensions.end(),
        [](const char* name) { return strcmp(name, VK_EXT_DEBUG_UTILS_EXTENSION_NAME) == 0; }) != extensions.end();
    if (debugUtilsEnabled && (description.enableValidation || m_diagnosticCallback))
    {
        diagnostics.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
        diagnostics.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT |
            VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT;
        diagnostics.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
            VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT;
        diagnostics.pfnUserCallback = debugCallback;
        diagnostics.pUserData = this;
        instanceCreateInfo.pNext = &diagnostics;
    }
    
    VkResult result = vkCreateInstance(&instanceCreateInfo, nullptr, &m_instance);
    if (result != VK_SUCCESS)
    {
        R_ERROR("Vulkan", "Failed to created instance, error code=%d", result);
        m_instance = nullptr;
    }
    else
    {
        // Query physical devices ahead of time.
        VkResult result = vkEnumeratePhysicalDevices(m_instance, &m_totalPhysicalDevices, nullptr);
        R_ASSERT(result == VK_SUCCESS);

        if (debugUtilsEnabled)
            queryCallbacks();

        if (description.enableDebugMarkers)
        {
            if (debugUtilsEnabled)
            {
                m_beginDebugLabel = reinterpret_cast<PFN_vkCmdBeginDebugUtilsLabelEXT>(vkGetInstanceProcAddr(m_instance, "vkCmdBeginDebugUtilsLabelEXT"));
                m_endDebugLabel = reinterpret_cast<PFN_vkCmdEndDebugUtilsLabelEXT>(vkGetInstanceProcAddr(m_instance, "vkCmdEndDebugUtilsLabelEXT"));
            }
            if (!m_beginDebugLabel || !m_endDebugLabel)
            {
                m_beginDebugLabel = nullptr;
                m_endDebugLabel = nullptr;
                R_WARN("Vulkan", "Requested debug markers are unavailable.");
            }
        }

        if (description.enableValidation || m_diagnosticCallback)
        {
            if (debugUtilsEnabled)
                registerValidationCallback();
            else
                R_WARN("Vulkan", "Requested diagnostic delivery is unavailable.");
        }
    }
}

void VulkanContext::queryCallbacks()
{
    if (m_vulkanApiVersion >= VK_API_VERSION_1_1)
    {
        pfnCreateDebugUtilsMessengerEXT = (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(m_instance, "vkCreateDebugUtilsMessengerEXT");
        pfnDestroyDebugUtilsMessengerEXT = (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(m_instance, "vkDestroyDebugUtilsMessengerEXT");
    }
}

void VulkanContext::registerValidationCallback()
{
    if (m_vulkanApiVersion >= VK_API_VERSION_1_1)
    {
        if (!pfnCreateDebugUtilsMessengerEXT || !pfnDestroyDebugUtilsMessengerEXT)
        {
            R_WARN("Vulkan", "Debug diagnostics are unavailable.");
            return;
        }
        VkDebugUtilsMessengerCreateInfoEXT createInfo = { };
        createInfo.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
        createInfo.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT 
            | VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT 
            | VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT;
        createInfo.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT 
            | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT
            | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT;
        createInfo.pfnUserCallback = debugCallback;
        createInfo.pUserData = this;

        VkResult result = pfnCreateDebugUtilsMessengerEXT(m_instance, &createInfo, nullptr, &m_debugMessenger);
        if (result != VK_SUCCESS)
        {
            R_ERROR("Vulkan", "Debug messenger failed to register! Validation can not be done!");            
        }
    }
}

void VulkanContext::unregisterValidationCallback()
{
    if (m_vulkanApiVersion >= VK_API_VERSION_1_1 && m_debugMessenger)
    {
        pfnDestroyDebugUtilsMessengerEXT(m_instance, m_debugMessenger, nullptr);
        m_debugMessenger = nullptr;
    }
}

VulkanContext::~VulkanContext()
{
    unregisterValidationCallback();
    destroy();
}

u32 VulkanContext::enumerateAdapterInformation(Adapter::Information* adapterInformation, u32 maxAdapters)
{
    uint32_t deviceCount = m_totalPhysicalDevices;

    if (deviceCount == 0) // We shouldn't need to re-query again...
    {
        VkResult result = vkEnumeratePhysicalDevices(m_instance, &deviceCount, nullptr);
        m_totalPhysicalDevices = deviceCount;
        R_ASSERT(result == VK_SUCCESS);
    }

    if (maxAdapters != 0)
    {
        deviceCount = Math::minimum(m_totalPhysicalDevices, maxAdapters);

        std::vector<VkPhysicalDevice> physicalDevices(deviceCount);
        VkResult result = vkEnumeratePhysicalDevices(m_instance, &deviceCount, physicalDevices.data());

        R_ASSERT(result == VK_SUCCESS);

        for (uint i = 0; i < maxAdapters; ++i)
        {
            VkPhysicalDeviceProperties properties = VulkanAdapter::gatherProperties(physicalDevices[i]);
            adapterInformation[i] = VulkanAdapter::gatherInformation(properties, i);
        }
    }
    
    return deviceCount;
}

Adapter* VulkanContext::createAdapter(uint adapter)
{
    R_ASSERT(m_instance != VK_NULL_HANDLE);

    Adapter* nativeAdapter = nullptr;
    if (m_totalPhysicalDevices != 0)
    {
        std::vector<VkPhysicalDevice> devices{m_totalPhysicalDevices};
        VkResult result = vkEnumeratePhysicalDevices(m_instance, &m_totalPhysicalDevices, devices.data());
        R_ASSERT(adapter < m_totalPhysicalDevices);
        R_ASSERT(result == VK_SUCCESS);

        // Early out if we asked for an index that overlaps the total number of physical devices..
        if (adapter >= m_totalPhysicalDevices)
            return nullptr;

        VkPhysicalDevice device = devices[adapter];
        auto it = m_adapterMap[this].find(device);
        if (it == m_adapterMap[this].end())
        {
            m_adapterMap[this].emplace(
                std::piecewise_construct,
                std::forward_as_tuple(devices[adapter]),
                std::forward_as_tuple(this, devices[adapter]));
            it = m_adapterMap[this].find(device);
        }
        nativeAdapter = &it->second;        
    }
    return nativeAdapter;
}

ResultCode VulkanContext::freeAdapter(Adapter* adapter)
{
    if (!adapter) return RecluseResult_NullPtrExcept;
    VulkanAdapter* vulkanAdapter = dynamic_cast<VulkanAdapter*>(adapter);
    if (vulkanAdapter)
    {
        auto it = m_adapterMap[this].find(vulkanAdapter->get());
        if (it != m_adapterMap[this].end())
        {
            m_adapterMap[this].erase(it);
            return RecluseResult_Ok;
        }
    }
    return RecluseResult_NotFound;
}

Bool VulkanContext::isValid() const
{
    return (m_instance != VK_NULL_HANDLE);
}

VkSurfaceKHR VulkanContext::makeSurface(WindowHandle handle)
{
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkResult result = VK_SUCCESS;
    
   if (!handle) return surface;

    auto it = m_surfaceMap.find(handle);
    if (it == m_surfaceMap.end())
    {
#if defined(RECLUSE_WINDOWS)
        VkWin32SurfaceCreateInfoKHR ci = { };
        ci.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
        ci.hinstance = GetModuleHandle(NULL);
        ci.hwnd = (HWND)handle;
        ci.pNext = nullptr;
        result = vkCreateWin32SurfaceKHR(m_instance, &ci, nullptr, &surface);
#elif defined(RECLUSE_LINUX)
        // No impl, yet...
#else
        // should error on there.
#endif
        // Store it once finished.
        if (result == VK_SUCCESS)
            m_surfaceMap.insert(std::make_pair(handle, surface));
        else
            R_ERROR("Vulkan", "Failed to create window surface (VkResult %d).", result);
    }
    else
    {
        surface = it->second;
    }

    return surface;
}

void VulkanContext::cleanUpSurfaces()
{
    for (auto& it : m_surfaceMap)
    {
        vkDestroySurfaceKHR(m_instance, it.second, nullptr);
    }
    m_surfaceMap.clear();
}

ResultCode VulkanContext::destroy()
{
    cleanUpSurfaces();
    if (m_instance)
    {
        vkDestroyInstance(m_instance, nullptr);
    }

    m_instance = VK_NULL_HANDLE;
    m_totalPhysicalDevices = 0;
    return RecluseResult_Ok;
}
} // Vulkan
} // RenderApi
} // Recluse