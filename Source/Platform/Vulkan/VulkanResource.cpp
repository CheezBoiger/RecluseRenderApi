// 
#include "VulkanResource.hpp"
#include <Recluse/Threading/Threading.hpp>
#include <Recluse/Serialization/Hasher.hpp>
#include <Recluse/Messaging.hpp>
#include <Shared/ResourceState.hpp>

#include <utility>

namespace Recluse {
namespace RenderApi {
namespace Vulkan {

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
    if (m_type != None)
        Database::removeResourceState(getId());
    releaseOwned();
}

void VulkanResource::releaseOwned()
{
    if (m_mappedBase)
        vkUnmapMemory(m_device, m_ownedMemory);
    for (const auto& it : m_views)
    {
        if (isImage())
        {
            VkImageView view = it.second.getAs<VkImageView>();
            vkDestroyImageView(m_device, view, nullptr);
        }
    }
    m_views.clear();
    m_constantBufferViews.clear();
    if (m_ownedMemory)
    {
        if (isBuffer())
            vkDestroyBuffer(m_device, getAs<VkBuffer>(), nullptr);
        else if (isImage())
            vkDestroyImage(m_device, getAs<VkImage>(), nullptr);
        vkFreeMemory(m_device, m_ownedMemory, nullptr);
    }
    m_ownedMemory = VK_NULL_HANDLE;
    m_mappedBase = nullptr;
    m_mappedPointer = nullptr;
}

void* VulkanResource::map(const MapRange& range)
{
    if (!isBuffer() || !m_hostVisible || !m_ownedMemory || m_mappedBase ||
        range.offset > m_description.width ||
        range.sizeBytes == 0 || range.sizeBytes > m_description.width - range.offset)
    {
        R_ERROR("Vulkan", "Invalid resource mapping request.");
        return nullptr;
    }
    VkResult result = vkMapMemory(m_device, m_ownedMemory, 0, VK_WHOLE_SIZE, 0, &m_mappedBase);
    if (result != VK_SUCCESS)
    {
        R_ERROR("Vulkan", "Failed to map resource memory (VkResult %d).", result);
        m_mappedBase = nullptr;
        return nullptr;
    }
    m_mappedPointer = static_cast<char*>(m_mappedBase) + range.offset;
    return m_mappedPointer;
}

ResultCode VulkanResource::unmap(const void* ptr, const MapRange& range)
{
    if (!m_mappedBase || ptr != m_mappedPointer)
    {
        R_ERROR("Vulkan", "Invalid resource unmap request.");
        return RecluseResult_InvalidArgs;
    }
    vkUnmapMemory(m_device, m_ownedMemory);
    m_mappedBase = nullptr;
    m_mappedPointer = nullptr;
    return RecluseResult_Ok;
}

ResourceView VulkanResource::asView(const ResourceViewDescription& description)
{
    R_ASSERT_FORMAT(description.type != ResourceViewType_ConstantBuffer, "Use asCbv() to create a constant buffer view.");
    if (description.type != ResourceViewType_ShaderResource &&
        description.type != ResourceViewType_UnorderedAccess &&
        description.type != ResourceViewType_RenderTarget &&
        description.type != ResourceViewType_DepthStencil)
    {
        R_ERROR("Vulkan", "Invalid resource view type.");
        return 0;
    }
    if (isBuffer())
    {
        const uint elementSize = getElementSizeBytes(getVulkanFormat(description.format));
        const U64 offset = U64(description.buffer.offsetElements) * elementSize;
        const U64 size = U64(description.buffer.numElements) * elementSize;
        if (description.dimension != ResourceViewDimension_Buffer ||
            getVulkanFormat(description.format) == VK_FORMAT_UNDEFINED || !size ||
            offset > m_description.width || size > m_description.width - offset ||
            (description.type != ResourceViewType_ShaderResource &&
             description.type != ResourceViewType_UnorderedAccess) ||
            (description.type == ResourceViewType_ShaderResource &&
             !(m_description.usage & ResourceUsage_ShaderResource)) ||
            (description.type == ResourceViewType_UnorderedAccess &&
             !(m_description.usage & ResourceUsage_UnorderedAccess)))
        {
            R_ERROR("Vulkan", "Invalid buffer view.");
            return 0;
        }
    }
    else if (isImage() && m_ownedMemory)
    {
        const ResourceUsageFlags requiredUsage =
            description.type == ResourceViewType_ShaderResource ? ResourceUsage_ShaderResource :
            description.type == ResourceViewType_UnorderedAccess ? ResourceUsage_UnorderedAccess :
            description.type == ResourceViewType_RenderTarget ? ResourceUsage_RenderTarget :
            ResourceUsage_DepthStencil;
        if (!(m_description.usage & requiredUsage) || description.format != m_description.format ||
            (description.dimension != ResourceViewDimension_2D &&
             description.dimension != ResourceViewDimension_2DArray) ||
            description.texture.baseMipLevel != 0 || description.texture.mipLevelCount != 1 ||
            !description.texture.arrayLayerCount ||
            description.texture.baseArrayLayer >= m_description.depthOrArraySize ||
            description.texture.arrayLayerCount > m_description.depthOrArraySize - description.texture.baseArrayLayer ||
            (description.dimension == ResourceViewDimension_2D && description.texture.arrayLayerCount != 1))
        {
            R_ERROR("Vulkan", "Invalid image view.");
            return 0;
        }
    }
    std::array<U32, 7> id = {};
    id[0] = description.type;
    id[1] = description.dimension;
    id[2] = description.format;
    if (isBuffer())
    {
        id[3] = description.buffer.offsetElements;
        id[4] = description.buffer.numElements;
    }
    else
    {
        id[3] = description.texture.baseMipLevel;
        id[4] = description.texture.mipLevelCount;
        id[5] = description.texture.baseArrayLayer;
        id[6] = description.texture.arrayLayerCount;
    }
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
            VkResult result = vkCreateImageView(m_device, &viewCi, nullptr, &view);
            if (result != VK_SUCCESS)
            {
                R_ERROR("Vulkan", "Failed to create image view (VkResult %d).", result);
                return 0;
            }
            
            Descriptor descriptor = { };
            descriptor.viewType = description.type;
            descriptor.dimension = description.dimension;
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
            descriptor.dimension = description.dimension;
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
    if (!isBuffer() || !(m_description.usage & ResourceUsage_ConstantBuffer) ||
        !sizeBytes || offsetBytes > m_description.width || sizeBytes > m_description.width - offsetBytes)
    {
        R_ERROR("Vulkan", "Invalid constant buffer view.");
        return 0;
    }
    const auto id = std::make_pair(offsetBytes, sizeBytes);
    auto it = m_constantBufferViews.find(id);
    if (it == m_constantBufferViews.end())
    {
        if (isBuffer())
        {
            BufferView view = { };
            view.offset = offsetBytes;
            view.sizeBytes = sizeBytes;

            Descriptor descriptor = { };
            descriptor.viewType = ResourceViewType_ConstantBuffer;
            descriptor.dimension = ResourceViewDimension_Buffer;
            *(BufferView*)(&descriptor.handle) = view;
            descriptor.format = getDefaultFormat();
            descriptor.resource = this;
            m_constantBufferViews.insert(std::make_pair(id, descriptor));
            it = m_constantBufferViews.find(id);
        }
    }
    return reinterpret_cast<ResourceView>(&it->second);
}

ResourceView VulkanResource::defaultView()
{
    return 0;
}

const Descriptor* VulkanResource::findView(ResourceView view) const
{
    for (const auto& entry : m_views)
        if (reinterpret_cast<ResourceView>(&entry.second) == view)
            return &entry.second;
    for (const auto& entry : m_constantBufferViews)
        if (reinterpret_cast<ResourceView>(&entry.second) == view)
            return &entry.second;
    return nullptr;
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
    return Database::allocateResourceId();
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
        , m_constantBufferViews(std::move(other.m_constantBufferViews))
        , m_ownedMemory(other.m_ownedMemory)
        , m_hostVisible(other.m_hostVisible)
        , m_mappedBase(other.m_mappedBase)
        , m_mappedPointer(other.m_mappedPointer)
    {
        for (auto& view : m_views)
            view.second.resource = this;
        for (auto& view : m_constantBufferViews)
            view.second.resource = this;
        other.m_ownedMemory = VK_NULL_HANDLE;
        other.m_mappedBase = nullptr;
        other.m_mappedPointer = nullptr;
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
            if (m_type != None)
                Database::removeResourceState(getId());
            releaseOwned();
            Resource::operator=(other);
            m_device = other.m_device;
            m_type = other.m_type;
            m_initialResourceState = other.m_initialResourceState;
            m_memoryAllocation = other.m_memoryAllocation;
            m_description = other.m_description;
            m_handle = other.m_handle;
            m_views = std::move(other.m_views);
            m_constantBufferViews = std::move(other.m_constantBufferViews);
            m_ownedMemory = other.m_ownedMemory;
            m_hostVisible = other.m_hostVisible;
            m_mappedBase = other.m_mappedBase;
            m_mappedPointer = other.m_mappedPointer;
            for (auto& view : m_views)
                view.second.resource = this;
            for (auto& view : m_constantBufferViews)
                view.second.resource = this;
            other.m_ownedMemory = VK_NULL_HANDLE;
            other.m_mappedBase = nullptr;
            other.m_mappedPointer = nullptr;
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