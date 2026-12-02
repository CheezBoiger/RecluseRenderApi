// 
#include "VulkanResource.hpp"
#include <Recluse/Threading/Threading.hpp>
#include <Recluse/Serialization/Hasher.hpp>

#include <utility>

namespace Recluse {
namespace RenderApi {
namespace Vulkan {

static MutexGuard resourceCounterMutex = { };
static uint kResourceCounter = 0;

VkMemoryRequirements VulkanResource::queryBufferMemoryRequirements(VkDevice device, VkBuffer buffer)
{
    //
    VkMemoryRequirements requirements = { };
    vkGetBufferMemoryRequirements(device, buffer, &requirements);
    return requirements;
}

VkMemoryRequirements VulkanResource::queryImageMemoryRequirements(VkDevice device, VkImage image)
{
    //
    VkMemoryRequirements requirements = { };
    vkGetImageMemoryRequirements(device, image, &requirements);
    return requirements;
}

VkMemoryRequirements2 VulkanResource::queryDeviceBufferMemoryRequirements(VkDevice device, const VkBufferCreateInfo& createCi)
{
    VkMemoryRequirements2 memoryRequirements = { };
    VkDeviceBufferMemoryRequirements bufferRequirements = { };
    
    bufferRequirements.sType = VK_STRUCTURE_TYPE_DEVICE_BUFFER_MEMORY_REQUIREMENTS;
    bufferRequirements.pCreateInfo = &createCi;

    vkGetDeviceBufferMemoryRequirements(device, &bufferRequirements, &memoryRequirements);

    return memoryRequirements;
}

VkMemoryRequirements2 VulkanResource::queryDeviceImageMemoryRequirements(VkDevice device, const VkImageCreateInfo& createCi)
{
    VkMemoryRequirements2 memoryRequirements = { };
    VkDeviceImageMemoryRequirements imageRequirements = { };
    
    imageRequirements.sType = VK_STRUCTURE_TYPE_DEVICE_IMAGE_MEMORY_REQUIREMENTS;
    imageRequirements.pCreateInfo = &createCi;
    imageRequirements.planeAspect = VK_IMAGE_ASPECT_NONE; // This value is ignored unless pCreateInfo->tiling is VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT
    
    vkGetDeviceImageMemoryRequirements(device, &imageRequirements, &memoryRequirements);

    return memoryRequirements;
}

VulkanResource::~VulkanResource()
{
    for (const auto& it : m_views)
    {
        if (it.second.resource->isImage())
        {
            VkImageView view = it.second.getAs<VkImageView>();
            vkDestroyImageView(m_device, view, nullptr);
        }
    }
    m_views.clear();
}

void* VulkanResource::map(const MapRange& range)
{
    return nullptr;
}

ResultCode VulkanResource::unmap(const void* ptr, const MapRange& range)
{
    return RecluseResult_NoImpl;
}

ResourceView VulkanResource::asView(const ResourceViewDescription& description)
{
    R_ASSERT_FORMAT(description.type != ResourceViewType_ConstantBuffer, "Use asCbv() to create a constant buffer view.");
    ViewId id = recluseHash32(&description, sizeof(const ResourceViewDescription));
    auto it = m_views.find(id);

    if (it == m_views.end())
    {
        if (isImage())
        {
            VkImageViewCreateInfo viewCi = { };
            viewCi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            viewCi.format = Vulkan::getVulkanFormat(description.format);
            viewCi.viewType = Vulkan::getViewTypeFromDimension(description.dimension);
            viewCi.image = getAs<VkImage>();
            viewCi.flags = 0;
            viewCi.pNext = nullptr;
            viewCi.components.r = VK_COMPONENT_SWIZZLE_R;
            viewCi.components.g = VK_COMPONENT_SWIZZLE_G;
            viewCi.components.b = VK_COMPONENT_SWIZZLE_B;
            viewCi.components.a = VK_COMPONENT_SWIZZLE_A;
            viewCi.subresourceRange.aspectMask = Descriptor::resolveImageAspectFlags(getDefaultViewFormat(), description.format);
            viewCi.subresourceRange.levelCount = description.texture.mipLevelCount;
            viewCi.subresourceRange.baseMipLevel = description.texture.baseMipLevel;
            viewCi.subresourceRange.baseArrayLayer = description.texture.baseArrayLayer;
            viewCi.subresourceRange.layerCount = description.texture.arrayLayerCount;
            VkImageView view = VK_NULL_HANDLE;
            vkCreateImageView(m_device, &viewCi, nullptr, &view);
            
            Descriptor descriptor = { };
            descriptor.viewType = description.type;
            descriptor.handle = reinterpret_cast<Descriptor::ViewHandle>(view);
            descriptor.format = description.format;
            descriptor.resource = this;

            m_views.insert(std::make_pair(id, descriptor));
            it = m_views.find(id);
        } 
        else if (isBuffer())
        {
            // Storage buffer view is the same as a regular buffer view, so we can just use the same descriptor type for both.
            BufferView view = { };
            const uint elementSizeBytes = getElementSizeBytes(getVulkanFormat(description.format));
            view.offset = description.buffer.offsetElements * elementSizeBytes;
            view.sizeBytes = description.buffer.numElements * elementSizeBytes;

            Descriptor descriptor = { };
            descriptor.viewType = description.type;
            *(BufferView*)(&descriptor.handle) = view;
            descriptor.format = description.format;
            descriptor.resource = this;
            m_views.insert(std::make_pair(id, descriptor));
            it = m_views.find(id);
        }
    }
    R_ASSERT(it != m_views.end());
    return reinterpret_cast<ResourceView>(&it->second);
}

ResourceView VulkanResource::asCbv(uint offsetBytes, uint sizeBytes)
{
    R_ASSERT(isBuffer());
    ViewId id = combineHash32(recluseHash32(&offsetBytes, sizeof(uint)), recluseHash32(&sizeBytes, sizeof(uint)));
    auto it = m_views.find(id);
    if (it == m_views.end())
    {
        if (isBuffer())
        {
            BufferView view = { };
            view.offset = offsetBytes;
            view.sizeBytes = sizeBytes;

            Descriptor descriptor = { };
            descriptor.viewType = ResourceViewType_ConstantBuffer;
            *(BufferView*)(&descriptor.handle) = view;
            descriptor.format = getDefaultFormat();
            descriptor.resource = this;
            m_views.insert(std::make_pair(id, descriptor));
            it = m_views.find(id);  
        }
    }
    return reinterpret_cast<ResourceView>(&it->second);
}

ResourceView VulkanResource::defaultView()
{
    return 0;
}

ResourceState VulkanResource::getInitialResourceState() const
{
    return m_initialResourceState;
}

const Resource::Description& VulkanResource::getDescription() const
{
    return m_description;
}

uint VulkanResource::makeResourceId()
{
    ScopedLock _(resourceCounterMutex);
    return kNumFirstReservedIdentifers + kResourceCounter++;
}

    VulkanResource::VulkanResource(VulkanResource&& other) noexcept
        : Resource(other.getId())
        , m_device(other.m_device)
        , m_type(other.m_type)
        , m_initialResourceState(other.m_initialResourceState)
        , m_memoryAllocation(other.m_memoryAllocation)
        , m_description(other.m_description)
        , m_handle(other.m_handle)
        , m_views(std::move(other.m_views))
    {
        other.m_device = VK_NULL_HANDLE;
        other.m_type = None;
        other.m_initialResourceState = ResourceState_Unknown;
        other.m_memoryAllocation = { };
        other.m_description = { };
        other.m_handle = nullptr;
    }

    VulkanResource& VulkanResource::operator=(VulkanResource&& other) noexcept
    {
        if (this != &other)
        {
            m_device = other.m_device;
            m_type = other.m_type;
            m_initialResourceState = other.m_initialResourceState;
            m_memoryAllocation = other.m_memoryAllocation;
            m_description = other.m_description;
            m_handle = other.m_handle;
            m_views = std::move(other.m_views);
            other.m_device = VK_NULL_HANDLE;
            other.m_type = None;
            other.m_initialResourceState = ResourceState_Unknown;
            other.m_memoryAllocation = { };
            other.m_description = { };
            other.m_handle = nullptr;
        }
        return *this;
    }
} // Vulkan
} // RenderApi 
} // Recluse