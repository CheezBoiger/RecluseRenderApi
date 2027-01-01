#ifndef RECLUSE_VULKAN_ACCELERATION_STRUCTURE_HPP
#define RECLUSE_VULKAN_ACCELERATION_STRUCTURE_HPP

#include "VulkanAllocator.hpp"
#include "VulkanDescriptorPool.hpp"
#include <Recluse/RenderApi/AccelerationStructure.hpp>
#include <vector>
#include <mutex>

namespace Recluse {
namespace RenderApi {
namespace Vulkan {

struct AccelerationBuildState
{
    std::vector<U32> primitiveCounts;
    std::vector<U32> vertexCounts;
    std::vector<Resource*> indexBuffers;
    std::vector<U64> indexOffsets;
};

class VulkanAccelerationStructure : public AccelerationStructure
{
public:
    VulkanAccelerationStructure(VkDevice device, VulkanAllocator& allocator);
    ~VulkanAccelerationStructure() override;

    ResourceView asView() override;

    VkDevice device;
    VulkanAllocator& allocator;
    VkBuffer buffer = VK_NULL_HANDLE;
    Allocation allocation;
    VkAccelerationStructureKHR handle = VK_NULL_HANDLE;
    VkDeviceAddress address = 0;
    VkDeviceSize buildScratchSize = 0;
    VkDeviceSize updateScratchSize = 0;
    AccelerationStructureType type = AccelerationStructureType_BottomLevel;
    U32 flags = 0;
    U32 maxInstanceCount = 0;
    std::vector<AccelerationStructureTriangles> geometries;
    Descriptor descriptor = {};
    mutable std::mutex stateMutex;
    bool built = false;
    AccelerationBuildState buildState;
};

} // Vulkan
} // RenderApi
} // Recluse
#endif
