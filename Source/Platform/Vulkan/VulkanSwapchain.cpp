//
#include "VulkanSwapchain.hpp"
#include "VulkanDevice.hpp"
#include "VulkanAdapter.hpp"
#include "VulkanInstance.hpp"
#include "VulkanContext.hpp"
#include "VulkanHdr.hpp"
#include <Recluse/Messaging.hpp>
#include <algorithm>

namespace Recluse {
namespace RenderApi {
namespace Vulkan {

ResultCode querySurfaceCapabilities(VkPhysicalDevice physicalDevice, VkSurfaceKHR surface,
    uint32_t graphicsQueueFamily, bool extendedColorSpaces, bool hdrMetadata,
    ResourceUsageFlags usage, Swapchain::Capabilities& output)
{
    output = {};
    const auto fail = [](const char* operation, VkResult result) {
        R_ERROR("Vulkan", "%s (VkResult %d).", operation, result);
        return RecluseResult_Failed;
    };
    VkBool32 supportsPresent = VK_FALSE;
    VkResult result = vkGetPhysicalDeviceSurfaceSupportKHR(physicalDevice, graphicsQueueFamily, surface, &supportsPresent);
    if (result != VK_SUCCESS || !supportsPresent)
        return fail("Graphics queue cannot present to this surface", result);
    VkSurfaceCapabilitiesKHR capabilities = {};
    result = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice, surface, &capabilities);
    if (result != VK_SUCCESS)
        return fail("Failed to query surface capabilities", result);
    if (!(capabilities.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT))
        return RecluseResult_Ok;

    std::vector<VkSurfaceFormatKHR> formats;
    for (uint attempt = 0; attempt < 3; ++attempt)
    {
        uint32_t count = 0;
        result = vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice, surface, &count, nullptr);
        if (result != VK_SUCCESS)
            return fail("Failed to query surface format count", result);
        if (!count)
            return RecluseResult_Ok;
        formats.resize(count);
        result = vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice, surface, &count, formats.data());
        formats.resize(count);
        if (result != VK_INCOMPLETE)
            break;
    }
    if (result != VK_SUCCESS)
        return fail("Failed to enumerate surface formats", result);
    if (formats.size() == 1 && formats[0].format == VK_FORMAT_UNDEFINED)
    {
        const VkColorSpaceKHR space = formats[0].colorSpace;
        formats.clear();
        for (uint format = ResourceFormat_R8G8B8A8_Unorm; format <= ResourceFormat_B10G10R10A2_Unorm; ++format)
        {
            const VkFormat native = getVulkanFormat(static_cast<ResourceFormat>(format));
            if (native != VK_FORMAT_UNDEFINED)
                formats.push_back({ native, space });
        }
    }
    const bool sampled = (usage & ResourceUsage_ShaderResource) &&
        (capabilities.supportedUsageFlags & VK_IMAGE_USAGE_SAMPLED_BIT);
    const VkFormatFeatureFlags required = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT |
        (sampled ? VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT : 0);
    for (const auto& candidate : formats)
    {
        const auto format = getResourceFormat(candidate.format);
        const auto space = getColorSpace(candidate.colorSpace);
        if (format == ResourceFormat_Unknown || space == ColorSpace_Unknown ||
            (space != ColorSpace_Srgb && (!extendedColorSpaces || !Swapchain::isHdrFormatPair(format, space))))
            continue;
        VkFormatProperties properties = {};
        vkGetPhysicalDeviceFormatProperties(physicalDevice, candidate.format, &properties);
        if ((properties.optimalTilingFeatures & required) != required)
            continue;
        const auto duplicate = std::find_if(output.formats.begin(), output.formats.end(), [&](const Swapchain::SurfaceFormat& pair) {
            return pair.format == format && pair.colorSpace == space;
        });
        if (duplicate == output.formats.end())
            output.formats.push_back({ format, space });
    }
    output.supportsHdrMetadata = hdrMetadata && std::any_of(output.formats.begin(), output.formats.end(),
        [](const Swapchain::SurfaceFormat& pair) { return pair.colorSpace == ColorSpace_Hdr10; });
    return RecluseResult_Ok;
}

const Descriptor* VulkanSwapchain::findResourceView(ResourceView view) const
{
    for (const VulkanResource& resource : m_imageResources)
    {
        const Descriptor* descriptor = resource.findView(view);
        if (descriptor)
            return descriptor;
    }
    return nullptr;
}

VulkanSwapchain::VulkanSwapchain(VulkanDevice* device, VkSurfaceKHR surface, const Swapchain::Description& description)
    : m_swapchain(VK_NULL_HANDLE)
    , m_description(description)
    , m_requestedDescription(description)
    , m_device(VK_NULL_HANDLE)
    , m_surface(surface)
    , m_currentImageIndex(0)
    , m_physicalDevice(VK_NULL_HANDLE)
    , m_graphicsQueueFamily(device->graphicsQueueFamily())
    , m_extendedColorSpaces(device->getAdapter()->getContext()->supportsExtendedColorSpaces())
    , m_setHdrMetadata(device->getSetHdrMetadata())
{
    R_ASSERT(device);
    m_device = device->get();
    m_physicalDevice = device->getAdapter()->get();

    if (initialize() != RecluseResult_Ok)
        release();
}

VulkanSwapchain::~VulkanSwapchain()
{
    // Do nothing
}

ResultCode VulkanSwapchain::initialize()
{
    const auto fail = [](const char* operation, VkResult result) {
        R_ERROR("Vulkan", "%s (VkResult %d).", operation, result);
        return RecluseResult_Failed;
    };
    if (!m_device || !m_physicalDevice || !m_surface || !m_requestedDescription.renderWidth ||
        !m_requestedDescription.renderHeight || !m_requestedDescription.numFrames)
        return fail("Invalid swapchain description or handles", VK_ERROR_INITIALIZATION_FAILED);

    VkBool32 supportsPresent = VK_FALSE;
    VkResult result = vkGetPhysicalDeviceSurfaceSupportKHR(m_physicalDevice, m_graphicsQueueFamily,
        m_surface, &supportsPresent);
    if (result != VK_SUCCESS || !supportsPresent)
        return fail("Graphics queue cannot present to this surface", result);
    VkSurfaceCapabilitiesKHR capabilities = {};
    result = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(m_physicalDevice, m_surface, &capabilities);
    if (result != VK_SUCCESS)
        return fail("Failed to query surface capabilities", result);
    if (!(capabilities.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT))
        return fail("Surface cannot be used as a render target", VK_ERROR_FORMAT_NOT_SUPPORTED);

    Swapchain::Capabilities outputCapabilities;
    if (querySurfaceCapabilities(m_physicalDevice, m_surface, m_graphicsQueueFamily, m_extendedColorSpaces,
        m_setHdrMetadata != nullptr, m_requestedDescription.usage, outputCapabilities) != RecluseResult_Ok)
        return RecluseResult_Failed;
    Swapchain::SurfaceFormat selected = {};
    Bool fellBack = false;
    if (!Swapchain::selectSurfaceFormat(m_requestedDescription, outputCapabilities, selected, fellBack))
        return fail("Requested swapchain format/color space is invalid or unsupported", VK_ERROR_FORMAT_NOT_SUPPORTED);
    if (fellBack)
        R_WARN("Vulkan", "HDR output is unavailable; using explicitly permitted SDR fallback.");
    else if (m_requestedDescription.format != ResourceFormat_Unknown && selected.format != m_requestedDescription.format)
        R_WARN("Vulkan", "Requested SDR format is unavailable; using a supported SDR format.");
    const bool sampled = (m_requestedDescription.usage & ResourceUsage_ShaderResource) &&
        (capabilities.supportedUsageFlags & VK_IMAGE_USAGE_SAMPLED_BIT);

    std::vector<VkPresentModeKHR> modes;
    for (uint attempt = 0; attempt < 3; ++attempt)
    {
        uint32_t count = 0;
        result = vkGetPhysicalDeviceSurfacePresentModesKHR(m_physicalDevice, m_surface, &count, nullptr);
        if (result != VK_SUCCESS || !count)
            return fail("Failed to query surface present modes", result);
        modes.resize(count);
        result = vkGetPhysicalDeviceSurfacePresentModesKHR(m_physicalDevice, m_surface, &count, modes.data());
        modes.resize(count);
        if (result != VK_INCOMPLETE)
            break;
    }
    if (result != VK_SUCCESS)
        return fail("Failed to enumerate surface present modes", result);
    VkPresentModeKHR presentMode = VK_PRESENT_MODE_FIFO_KHR;
    switch (m_requestedDescription.presentMode)
    {
        case PresentMode_Immediate: presentMode = VK_PRESENT_MODE_IMMEDIATE_KHR; break;
        case PresentMode_TripleBuffering: presentMode = VK_PRESENT_MODE_MAILBOX_KHR; break;
        case PresentMode_VSync: break;
        default: return fail("Invalid present mode", VK_ERROR_INITIALIZATION_FAILED);
    }
    if (std::find(modes.begin(), modes.end(), presentMode) == modes.end())
        presentMode = VK_PRESENT_MODE_FIFO_KHR;

    VkSwapchainCreateInfoKHR info = {};
    info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    info.surface = m_surface;
    info.imageFormat = getVulkanFormat(selected.format);
    getVulkanColorSpace(selected.colorSpace, info.imageColorSpace);
    info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | (sampled ? VK_IMAGE_USAGE_SAMPLED_BIT : 0);
    info.preTransform = capabilities.currentTransform;
    for (const auto alpha : { VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
                             VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR, VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR })
        if (capabilities.supportedCompositeAlpha & alpha)
        {
            info.compositeAlpha = alpha;
            break;
        }
    info.presentMode = presentMode;
    info.imageArrayLayers = 1;
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.clipped = VK_TRUE;
    info.imageExtent = capabilities.currentExtent;
    if (info.imageExtent.width == UINT32_MAX)
    {
        info.imageExtent.width = Math::clamp(m_requestedDescription.renderWidth,
            capabilities.minImageExtent.width, capabilities.maxImageExtent.width);
        info.imageExtent.height = Math::clamp(m_requestedDescription.renderHeight,
            capabilities.minImageExtent.height, capabilities.maxImageExtent.height);
    }
    if (!info.imageExtent.width || !info.imageExtent.height)
        return fail("Surface is minimized or has zero extent", VK_ERROR_OUT_OF_DATE_KHR);
    info.minImageCount = Math::maximum(m_requestedDescription.numFrames, capabilities.minImageCount);
    if (capabilities.maxImageCount)
        info.minImageCount = Math::minimum(info.minImageCount, capabilities.maxImageCount);
    result = vkCreateSwapchainKHR(m_device, &info, nullptr, &m_swapchain);
    if (result != VK_SUCCESS)
        return fail("Failed to create swapchain", result);

    m_description = m_requestedDescription;
    m_description.format = selected.format;
    m_description.colorSpace = selected.colorSpace;
    m_description.usage = ResourceUsage_RenderTarget | (sampled ? ResourceUsage_ShaderResource : 0);
    if (m_requestedDescription.usage & ~m_description.usage)
        R_WARN("Vulkan", "Surface does not support all requested swapchain usages; see the actual description.");
    m_description.renderWidth = info.imageExtent.width;
    m_description.renderHeight = info.imageExtent.height;
    m_description.presentMode = presentMode == VK_PRESENT_MODE_IMMEDIATE_KHR ? PresentMode_Immediate :
        presentMode == VK_PRESENT_MODE_MAILBOX_KHR ? PresentMode_TripleBuffering : PresentMode_VSync;
    const ResultCode resourceResult = initializeSwapchainResources();
    if (resourceResult != RecluseResult_Ok)
        return resourceResult;
    if (m_hasHdrMetadata && m_description.colorSpace == ColorSpace_Hdr10)
        return setHdrMetadata(m_hdrMetadata);
    return RecluseResult_Ok;
}

void VulkanSwapchain::release()
{
    destroySwapchainResources();

    if (m_swapchain)
    {
        vkDestroySwapchainKHR(m_device, m_swapchain, nullptr);
    }

    m_swapchain = VK_NULL_HANDLE;
}

ResultCode VulkanSwapchain::onRebuild(const Swapchain::Description& description)
{
    if (description.windowHandle != m_requestedDescription.windowHandle ||
        !description.renderWidth || !description.renderHeight || !description.numFrames)
    {
        R_ERROR("Vulkan", "Invalid swapchain rebuild description.");
        return RecluseResult_InvalidArgs;
    }
    const VkResult result = vkDeviceWaitIdle(m_device);
    if (result != VK_SUCCESS)
    {
        R_ERROR("Vulkan", "Failed to wait before rebuilding swapchain (VkResult %d).", result);
        return RecluseResult_Failed;
    }
    release();
    m_requestedDescription = description;
    m_currentImageIndex = 0;
    const ResultCode initialized = initialize();
    if (initialized != RecluseResult_Ok)
        release();
    return initialized;
}

Resource* VulkanSwapchain::currentBackbuffer()
{
    return backBuffer(currentImageIndex());
}

Swapchain::Description VulkanSwapchain::getDescription()
{
    return m_description;
}

VkResult VulkanSwapchain::acquireNextFrameIndex(VkSemaphore waitSemaphore)
{
    if (!isValid())
    {
        R_ERROR("Vulkan", "Cannot acquire an image from an invalid swapchain.");
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    VkResult result = vkAcquireNextImageKHR(m_device, m_swapchain, UINT64_MAX, waitSemaphore, nullptr, &m_currentImageIndex);

    if (result == VK_ERROR_OUT_OF_DATE_KHR)
    {
        if (rebuild(m_requestedDescription) != RecluseResult_Ok)
            return result;
        result = vkAcquireNextImageKHR(m_device, m_swapchain, UINT64_MAX, waitSemaphore, nullptr, &m_currentImageIndex);
    }
    return result;
}

ResultCode VulkanSwapchain::initializeSwapchainResources()
{
    VkResult result                         = VK_SUCCESS;

    std::vector<VkImage> images;

    {
        uint swapchainImageCount = 0;
        result = vkGetSwapchainImagesKHR(m_device, m_swapchain, &swapchainImageCount, nullptr);
        if (result != VK_SUCCESS || !swapchainImageCount)
        {
            R_ERROR("Vulkan", "Failed to query swapchain images (VkResult %d).", result);
            return RecluseResult_Failed;
        }
        images.resize(swapchainImageCount);
        m_imageResources.reserve(swapchainImageCount);

        result = vkGetSwapchainImagesKHR(m_device, m_swapchain, &swapchainImageCount, images.data());
        if (result != VK_SUCCESS)
        {
            R_ERROR("Vulkan", "Failed to retrieve swapchain images (VkResult %d).", result);
            return RecluseResult_Failed;
        }
        images.resize(swapchainImageCount);
    }

    m_description.numFrames = static_cast<uint>(images.size());
    m_signalSemaphores.resize(images.size());
    for (VkSemaphore& semaphore : m_signalSemaphores)
    {
        VkSemaphoreCreateInfo semaphoreCi = { };
        semaphoreCi.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        result = vkCreateSemaphore(m_device, &semaphoreCi, nullptr, &semaphore);
        if (result != VK_SUCCESS)
        {
            R_ERROR("Vulkan", "Failed to create swapchain semaphore (VkResult %d).", result);
            return RecluseResult_Failed;
        }
    }

    for (uint i = 0; i < images.size(); ++i)
    {
        // Make the handlers.
        const uint resourceId = VulkanResource::makeResourceId();
        if (resourceId == ResourceId::kBadId)
        {
            R_ERROR("Vulkan", "Failed to allocate swapchain resource ID.");
            return RecluseResult_Failed;
        }
        m_imageResources.emplace_back(m_device, images[i], ResourceId{ resourceId });
        // The resource database isn't aware of the new resource state transition. so we will need to figure out 
        // a way to reset it/.
        Resource::Description desc = { };
        desc.width = m_description.renderWidth;
        desc.height = m_description.renderHeight;
        desc.depthOrArraySize = 1;
        desc.format = m_description.format;
        desc.type = ResourceType_Texture2D;
        desc.usage = static_cast<ResourceUsage>(m_description.usage);
        m_imageResources[i].setDescription(desc);
    }
    return RecluseResult_Ok;
}

void VulkanSwapchain::destroySwapchainResources()
{
    for (VkSemaphore semaphore : m_signalSemaphores)
    {
        if (semaphore)
            vkDestroySemaphore(m_device, semaphore, nullptr);

        // We don't call vkDestroyImage on image resources, as these images are managed by the swapchain,
        // they will be cleaned up when it is destroyed. Here we will just nullify our handle to it.
    }

    m_imageResources.clear();
    m_signalSemaphores.clear();
}

Resource* VulkanSwapchain::backBuffer(uint idx)
{
    if (idx >= m_imageResources.size())
    {
        R_ERROR("Vulkan", "Swapchain backbuffer index is invalid.");
        return nullptr;
    }
    return &m_imageResources[idx];
}

ResultCode VulkanSwapchain::setHdrMetadata(const HdrMetadata& metadata)
{
    if (!Swapchain::validateHdrMetadata(metadata))
    {
        R_ERROR("Vulkan", "Invalid HDR mastering/content-light metadata.");
        return RecluseResult_InvalidArgs;
    }
    if (!isValid() || m_description.colorSpace != ColorSpace_Hdr10 || !m_setHdrMetadata)
    {
        R_ERROR("Vulkan", "HDR metadata requires an HDR10 swapchain and VK_EXT_hdr_metadata.");
        return RecluseResult_Failed;
    }
    VkHdrMetadataEXT native = {};
    native.sType = VK_STRUCTURE_TYPE_HDR_METADATA_EXT;
    native.displayPrimaryRed = { metadata.redPrimary[0], metadata.redPrimary[1] };
    native.displayPrimaryGreen = { metadata.greenPrimary[0], metadata.greenPrimary[1] };
    native.displayPrimaryBlue = { metadata.bluePrimary[0], metadata.bluePrimary[1] };
    native.whitePoint = { metadata.whitePoint[0], metadata.whitePoint[1] };
    native.maxLuminance = metadata.maxLuminance;
    native.minLuminance = metadata.minLuminance;
    native.maxContentLightLevel = metadata.maxContentLightLevel;
    native.maxFrameAverageLightLevel = metadata.maxFrameAverageLightLevel;
    m_setHdrMetadata(m_device, 1, &m_swapchain, &native);
    m_hdrMetadata = metadata;
    m_hasHdrMetadata = true;
    return RecluseResult_Ok;
}
} // Vulkan
} // RenderApi 
} // Recluse