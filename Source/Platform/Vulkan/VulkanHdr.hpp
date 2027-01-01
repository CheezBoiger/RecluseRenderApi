#ifndef RECLUSE_VULKAN_HDR_HPP
#define RECLUSE_VULKAN_HDR_HPP
#pragma once

#include "VulkanCommon.hpp"
#include <Recluse/RenderApi/Swapchain.hpp>

namespace Recluse {
namespace RenderApi {
namespace Vulkan {

inline bool getVulkanColorSpace(ColorSpace space, VkColorSpaceKHR& result)
{
    switch (space)
    {
        case ColorSpace_Unknown:
        case ColorSpace_Srgb: result = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR; return true;
        case ColorSpace_Hdr10: result = VK_COLOR_SPACE_HDR10_ST2084_EXT; return true;
        case ColorSpace_ScRgb: result = VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT; return true;
        default: return false;
    }
}

inline ColorSpace getColorSpace(VkColorSpaceKHR space)
{
    switch (space)
    {
        case VK_COLOR_SPACE_SRGB_NONLINEAR_KHR: return ColorSpace_Srgb;
        case VK_COLOR_SPACE_HDR10_ST2084_EXT: return ColorSpace_Hdr10;
        case VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT: return ColorSpace_ScRgb;
        default: return ColorSpace_Unknown;
    }
}

ResultCode querySurfaceCapabilities(VkPhysicalDevice physicalDevice, VkSurfaceKHR surface,
    uint32_t graphicsQueueFamily, bool extendedColorSpaces, bool hdrMetadata,
    ResourceUsageFlags usage, Swapchain::Capabilities& output);

} // Vulkan
} // RenderApi
} // Recluse
#endif
