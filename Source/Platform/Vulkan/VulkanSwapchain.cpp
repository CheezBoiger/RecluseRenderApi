//
#include "VulkanSwapchain.hpp"
#include "VulkanDevice.hpp"
#include "VulkanAdapter.hpp"
#include "VulkanInstance.hpp"

namespace Recluse {
namespace RenderApi {
namespace Vulkan {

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
    , m_device(VK_NULL_HANDLE)
    , m_surface(surface)
    , m_currentImageIndex(0)
    , m_physicalDevice(VK_NULL_HANDLE)
{
    R_ASSERT(device);
    m_device = device->get();
    m_physicalDevice = device->getAdapter()->get();

    initialize();   
    initializeSwapchainResources();
}

VulkanSwapchain::~VulkanSwapchain()
{
    // Do nothing
}

void VulkanSwapchain::initialize()
{
    if (!m_device) return;
    if (!m_physicalDevice) return;
    if (!m_surface) return;

    VkPhysicalDevice physicalDevice                             = m_physicalDevice;
    VkSurfaceCapabilitiesKHR surfaceCapabilities                = { };
    VkFormat requestedSurfaceFormat                             = getVulkanFormat(m_description.format);
    VkColorSpaceKHR requestedColorSpace                         = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR; //m_description.colorSpace;
    VkColorSpaceKHR colorSpace                                  = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    VkFormat actualFormat                                       = VK_FORMAT_UNDEFINED;
    VkImageUsageFlags imageUsageFlags                           = 0;
    VkPresentModeKHR presentMode                                = VK_PRESENT_MODE_FIFO_KHR;

    switch (m_description.presentMode)
    {
        case PresentMode_Immediate:
            presentMode = VK_PRESENT_MODE_IMMEDIATE_KHR;
            break;
        case PresentMode_TripleBuffering:
            presentMode = VK_PRESENT_MODE_MAILBOX_KHR;
            break;
        default:
        case PresentMode_DoubleBuffering:
            presentMode = VK_PRESENT_MODE_FIFO_KHR;
            break;
    }

    VkResult result = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice, m_surface, &surfaceCapabilities);
    R_ASSERT(result == VK_SUCCESS);
    
    {
        std::vector<VkSurfaceFormatKHR> compatibleSurfaceFormats    = { };
        uint surfaceFormatCount = 0;
        result = vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice, m_surface, &surfaceFormatCount, nullptr);
        R_ASSERT(result == VK_SUCCESS);
        compatibleSurfaceFormats.resize(surfaceFormatCount);
        result = vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice, m_surface, &surfaceFormatCount, compatibleSurfaceFormats.data());
        R_ASSERT(result == VK_SUCCESS);

        for (uint i = 0; i < compatibleSurfaceFormats.size(); ++i)
        {
            const VkSurfaceFormatKHR& surfaceFormat = compatibleSurfaceFormats[i];
            if (requestedSurfaceFormat == surfaceFormat.format &&
                requestedColorSpace == surfaceFormat.colorSpace)
            {
                actualFormat = surfaceFormat.format;
                colorSpace = surfaceFormat.colorSpace;
                break;            
            }
        }

        if (actualFormat == VK_FORMAT_UNDEFINED)
        {
            // Default to the first surface format.
            actualFormat = compatibleSurfaceFormats[0].format;
            colorSpace = compatibleSurfaceFormats[0].colorSpace;
        }
    }

    {
        std::vector<VkPresentModeKHR> compatiblePresentModes        = { };
        uint presentModeCount = 0;
        result = vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice, m_surface, &presentModeCount, nullptr);
        R_ASSERT(result == VK_SUCCESS);
        compatiblePresentModes.resize(presentModeCount);
        result = vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice, m_surface, &presentModeCount, compatiblePresentModes.data());
        R_ASSERT(result == VK_SUCCESS);
    
        Bool isSupported = false;
        for (uint i = 0; i < presentModeCount; ++ i)
        {
            VkPresentModeKHR mode = compatiblePresentModes[i];
            if (presentMode == mode)
            {
                isSupported = true;
                break;
            }
        }

        if (!isSupported)
        {
            // the present mode requested is not compatible with the surface, use default instead.
            presentMode = compatiblePresentModes[0];
        }
    }

    ResourceUsageFlags actualUsageFlags = 0;

    // Should be standard.
    if (surfaceCapabilities.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)
    {
        imageUsageFlags |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        actualUsageFlags |= ResourceUsage_RenderTarget;
    }

    if (m_description.usage & ResourceUsage_ShaderResource)
    {
        if (surfaceCapabilities.supportedUsageFlags & VK_IMAGE_USAGE_SAMPLED_BIT)
        {
            imageUsageFlags |= VK_IMAGE_USAGE_SAMPLED_BIT;
            actualUsageFlags |= ResourceUsage_ShaderResource;
        }
    }

    VkSwapchainCreateInfoKHR swapchainCi    = { };
    swapchainCi.sType                       = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    swapchainCi.surface                     = m_surface;
    swapchainCi.presentMode                 = presentMode;
    swapchainCi.imageFormat                 = actualFormat;
    swapchainCi.imageColorSpace             = colorSpace;
    swapchainCi.imageUsage                  = imageUsageFlags;
    swapchainCi.preTransform                = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    swapchainCi.compositeAlpha              = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    swapchainCi.imageArrayLayers            = 1;
    swapchainCi.oldSwapchain                = m_swapchain ? m_swapchain : VK_NULL_HANDLE;
    swapchainCi.clipped                     = VK_TRUE;
    swapchainCi.imageExtent.width           = Math::clamp(m_description.renderWidth, surfaceCapabilities.minImageExtent.width, surfaceCapabilities.maxImageExtent.width);
    swapchainCi.imageExtent.height          = Math::clamp(m_description.renderHeight, surfaceCapabilities.minImageExtent.height, surfaceCapabilities.maxImageExtent.height);
    swapchainCi.minImageCount               = Math::maximum(m_description.numFrames, surfaceCapabilities.minImageCount);
    if (surfaceCapabilities.maxImageCount != 0)
        swapchainCi.minImageCount = Math::minimum(swapchainCi.minImageCount, surfaceCapabilities.maxImageCount);
    swapchainCi.pQueueFamilyIndices         = nullptr;
    swapchainCi.queueFamilyIndexCount       = 0;
 
    result = vkCreateSwapchainKHR(m_device, &swapchainCi, nullptr, &m_swapchain);

    if (result == VK_SUCCESS)
    {
        m_description.format        = getResourceFormat(actualFormat);
        m_description.usage         = actualUsageFlags;
        m_description.renderWidth   = swapchainCi.imageExtent.width;
        m_description.renderHeight  = swapchainCi.imageExtent.height;
        m_description.numFrames     = swapchainCi.minImageCount;
    }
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
    VkSurfaceCapabilitiesKHR capabilities = { };
    VkResult result = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(m_physicalDevice, m_surface, &capabilities);
    R_ASSERT(result == VK_SUCCESS);
    const uint32_t renderWidth = capabilities.currentExtent.width;
    const uint32_t renderHeight = capabilities.currentExtent.height;

    if (renderWidth == 0 || renderHeight == 0)
        return RecluseResult_InvalidArgs;

    if (renderWidth != description.renderWidth ||
        renderHeight != description.renderHeight)
    {
        m_description = description;
        vkDeviceWaitIdle(m_device);
        release();
        initialize();
        initializeSwapchainResources();
        m_currentImageIndex = 0;
    }
    return RecluseResult_Ok;
}

Resource* VulkanSwapchain::currentBackbuffer()
{
    return &m_imageResources[currentImageIndex()];
}

Swapchain::Description VulkanSwapchain::getDescription()
{
    return m_description;
}

VkResult VulkanSwapchain::acquireNextFrameIndex(VkSemaphore waitSemaphore)
{
    VkResult result = vkAcquireNextImageKHR(m_device, m_swapchain, UINT64_MAX, waitSemaphore, nullptr, &m_currentImageIndex);

    if (result == VK_ERROR_OUT_OF_DATE_KHR)
    {
        if (rebuild(m_description) != RecluseResult_Ok)
            return result;
        result = vkAcquireNextImageKHR(m_device, m_swapchain, UINT64_MAX, waitSemaphore, nullptr, &m_currentImageIndex);
    }
    return result;
}

void VulkanSwapchain::initializeSwapchainResources()
{
    if (!m_device) return;

    VkResult result                         = VK_SUCCESS;

    std::vector<VkImage> images;

    {
        uint swapchainImageCount = 0;
        result = vkGetSwapchainImagesKHR(m_device, m_swapchain, &swapchainImageCount, nullptr);
        R_ASSERT(result == VK_SUCCESS);
 
        images.resize(swapchainImageCount);
        m_imageResources.reserve(swapchainImageCount);

        vkGetSwapchainImagesKHR(m_device, m_swapchain, &swapchainImageCount, images.data());
        R_ASSERT(result == VK_SUCCESS);
    }

    m_description.numFrames = static_cast<uint>(images.size());
    m_signalSemaphores.resize(images.size());
    for (VkSemaphore& semaphore : m_signalSemaphores)
    {
        VkSemaphoreCreateInfo semaphoreCi = { };
        semaphoreCi.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        result = vkCreateSemaphore(m_device, &semaphoreCi, nullptr, &semaphore);
        R_ASSERT(result == VK_SUCCESS);
    }

    for (uint i = 0; i < images.size(); ++i)
    {
        // Make the handlers.
        const uint resourceId = VulkanResource::makeResourceId();
        if (resourceId == ResourceId::kBadId)
        {
            release();
            return;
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
}

void VulkanSwapchain::destroySwapchainResources()
{
    for (uint i = 0; i < m_description.numFrames; ++i)
    {
        vkDestroySemaphore(m_device, m_signalSemaphores[i], nullptr);

        // We don't call vkDestroyImage on image resources, as these images are managed by the swapchain,
        // they will be cleaned up when it is destroyed. Here we will just nullify our handle to it.
    }

    m_imageResources.clear();
    m_signalSemaphores.clear();
}

Resource* VulkanSwapchain::backBuffer(uint idx)
{
    R_ASSERT(idx < m_description.numFrames);
    if (idx >= m_description.numFrames) return nullptr;
    return &m_imageResources[idx];
}
} // Vulkan
} // RenderApi 
} // Recluse