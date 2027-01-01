//
#pragma once

#include "VulkanCommon.hpp"
#include <Recluse/RenderApi/Pipeline.hpp>

#include <unordered_map>
#include <tuple>

namespace Recluse {
namespace RenderApi {
namespace Vulkan {

class VulkanResource;
class VulkanAccelerationStructure;

typedef struct Descriptor
{
    typedef U64 ViewHandle;
    static_assert(sizeof(ViewHandle) <= sizeof(ResourceView), "ViewHandle should be same size as ResourceView");

    ResourceViewType viewType;
    ResourceViewDimension dimension;
    ResourceFormat format;
    ViewHandle handle;
    VulkanResource* resource;
    VulkanAccelerationStructure* accelerationStructure;

    template<typename Type>
    Type getAs() const { return reinterpret_cast<Type>(handle); }

    static VkDescriptorType         resolveType(DescriptorType type, ResourceViewDimension dimension);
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
        uint numAccelerationStructures = 0;
    };

    DescriptorPool()
        : m_pool(VK_NULL_HANDLE)
        , m_type(DescriptorPoolType_Static) { }
    ~DescriptorPool();

    DescriptorPool(DescriptorPool&& pool) noexcept;
    DescriptorPool& operator=(DescriptorPool&& pool) noexcept;

    DescriptorPool(const DescriptorPool& p) noexcept = delete;
    DescriptorPool& operator=(const DescriptorPool& p) noexcept = delete;

    VkResult initialize(VkDevice device, const Description& desc, DescriptorPoolType type);
    VkResult release(VkDevice device);

    VkResult reset(VkDevice device);
    VkResult free(VkDevice device, uint numSets, VkDescriptorSet* sets);

    VkResult allocate(VkDevice device, uint numSets, const VkDescriptorSetLayout* layoutIn, VkDescriptorSet* setsOut);
    
private:
    VkDescriptorPool m_pool;
    DescriptorPoolType m_type;
};

class DescriptorSetLayout
{
public:
    typedef Hash64 Id;

    struct Bind 
    {
        DescriptorType type;
        ResourceViewDimension dimension;
        uint space;
        uint binding;
        uint descriptorCount;
        uint tableOffset;
    };
};

class DescriptorSetLayoutSystem
{
public:

    DescriptorSetLayout::Id createSetLayout(VkDevice device, const VkDescriptorSetLayoutBinding* layoutBinds, uint numBinds);
    ResultCode              release(VkDevice device);
    VkDescriptorSetLayout   get(DescriptorSetLayout::Id id) const;

private:
    struct Entry
    {
        std::vector<VkDescriptorSetLayoutBinding> bindings;
        VkDescriptorSetLayout layout;
    };
    std::unordered_map<DescriptorSetLayout::Id, Entry> m_layouts;
    DescriptorSetLayout::Id m_nextId = 1;
};
} // Vulkan
} // RenderApi
} // Recluse