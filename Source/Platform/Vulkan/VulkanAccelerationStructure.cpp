#include "VulkanAccelerationStructure.hpp"
#include <Recluse/Messaging.hpp>

namespace Recluse {
namespace RenderApi {
namespace Vulkan {

VulkanAccelerationStructure::VulkanAccelerationStructure(VkDevice device, VulkanAllocator& allocator)
    : device(device), allocator(allocator)
{
}

VulkanAccelerationStructure::~VulkanAccelerationStructure()
{
    if (handle)
    {
        const auto destroy = reinterpret_cast<PFN_vkDestroyAccelerationStructureKHR>(
            vkGetDeviceProcAddr(device, "vkDestroyAccelerationStructureKHR"));
        if (destroy)
            destroy(device, handle, nullptr);
    }
    if (buffer)
        vkDestroyBuffer(device, buffer, nullptr);
    allocator.free(allocation);
}

ResourceView VulkanAccelerationStructure::asView()
{
    if (type != AccelerationStructureType_TopLevel)
    {
        R_ERROR("Vulkan", "Only top-level acceleration structures have shader views.");
        return 0;
    }
    return reinterpret_cast<ResourceView>(&descriptor);
}

} // Vulkan
} // RenderApi
} // Recluse
