#ifndef RECLUSE_VULKAN_COPY_HPP
#define RECLUSE_VULKAN_COPY_HPP

#pragma once

#include "VulkanResource.hpp"

namespace Recluse {
namespace RenderApi {
namespace Vulkan {

// Images must already be in the transfer layouts. Both return false without recording
// anything if the copy is invalid.
bool recordBufferCopy(VkCommandBuffer commandBuffer, VulkanResource* destination, VulkanResource* source,
    U64 sizeBytes, U64 destinationOffset, U64 sourceOffset);
// Copies between any combination of buffers and images. Image data in buffers is tightly packed.
bool recordResourceCopy(VkCommandBuffer commandBuffer, VulkanResource* destination, VulkanResource* source);
} // Vulkan
} // RenderApi
} // Recluse
#endif // RECLUSE_VULKAN_COPY_HPP
