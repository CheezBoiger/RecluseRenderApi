//
#pragma once

#include "VulkanCommon.hpp"

namespace Recluse {
namespace RenderApi {
namespace Vulkan {

class VulkanResource;

typedef struct Descriptor
{
    typedef U64 ViewHandle;
    static_assert(sizeof(ViewHandle) <= sizeof(ResourceView), "ViewHandle should be same size as ResourceView");

    ResourceViewType viewType;
    ResourceFormat format;
    ViewHandle handle;
    VulkanResource* resource;

    template<typename Type>
    Type getAs() const { return reinterpret_cast<Type>(handle); }

    static VkImageAspectFlags       resolveImageAspectFlags(VkFormat originalFormat, ResourceFormat requestedFormat);
} Descriptor;

enum DescriptorPoolType
{
    DescriptorPoolType_Static,
    DescriptorPoolType_Dynamic,
};

class DescriptorPool
{
public:
    struct Description
    {
        uint numUniformBuffers;
        uint numCombinedImageSamplers;
        uint numSampledImages;
        uint numStorageImages;
        uint numStorageBuffers;
        uint numSamplers;
        uint maxSets;
    };

    ResultCode initialize(VkDevice device, const Description& desc, DescriptorPoolType type);
    ResultCode release(VkDevice device);

    ResultCode reset(VkDevice device);
    ResultCode free(uint numSets, VkDescriptorSet* sets);

    ResultCode allocate(uint numSets, VkDescriptorSetLayout* layoutIn, VkDescriptorSet* setsOut);
    
private:
    VkDescriptorPool m_pool;
};
} // Vulkan
} // RenderApi
} // Recluse