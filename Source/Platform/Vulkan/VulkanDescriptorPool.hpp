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

typedef struct BufferView
{
    U32 offset;
    U32 sizeBytes;
} BufferView;

enum DescriptorPoolType
{
    // Pool is statically allocated, and freed as a whole, rather than individually.
    DescriptorPoolType_Static,
    // Pool allows dynamic allocation and freeing, which can be prone to memory fragmentation, 
    // and slightly slower performance if allocated/freed often.
    DescriptorPoolType_Dynamic,
};

class DescriptorPool
{
public:
    struct Description
    {
        uint numUniformBuffers = 0;
        uint numCombinedImageSamplers = 0;
        uint numSampledImages;
        uint numStorageImages;
        uint numStorageBuffers;
        uint numSamplers;
        uint maxSets;
    };

    DescriptorPool()
        : m_pool(VK_NULL_HANDLE)
        , m_type(DescriptorPoolType_Static) { }
    ~DescriptorPool();

    DescriptorPool(DescriptorPool&& pool) noexcept;
    DescriptorPool& operator=(DescriptorPool&& pool) noexcept;

    DescriptorPool(const DescriptorPool& p) noexcept = delete;
    DescriptorPool& operator=(const DescriptorPool& p) noexcept = delete;

    ResultCode initialize(VkDevice device, const Description& desc, DescriptorPoolType type);
    ResultCode release(VkDevice device);

    ResultCode reset(VkDevice device);
    ResultCode free(VkDevice device, uint numSets, VkDescriptorSet* sets);

    ResultCode allocate(VkDevice device, uint numSets, VkDescriptorSetLayout* layoutIn, VkDescriptorSet* setsOut);
    
private:
    VkDescriptorPool m_pool;
    DescriptorPoolType m_type;
};
} // Vulkan
} // RenderApi
} // Recluse