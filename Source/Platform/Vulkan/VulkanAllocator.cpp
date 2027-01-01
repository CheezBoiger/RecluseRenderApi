//
#include "VulkanAllocator.hpp"

#include <Recluse/Messaging.hpp>

#include <algorithm>

namespace Recluse {
namespace RenderApi {
namespace Vulkan {
namespace {

// The strategies treat a null address as failure, so offsets are tracked from a non-zero base.
// It is aligned far beyond any memory alignment requirement.
const UPtr          kVirtualBaseAddress     = 1ull << 40;
const VkDeviceSize  kMinAllocationBytes     = 256;
const VkDeviceSize  kMinBlockBytes          = 1ull << 20;
const VkDeviceSize  kDeviceBlockBytes       = 256ull << 20;
const VkDeviceSize  kHostBlockBytes         = 64ull << 20;

VkDeviceSize floorPowerOf2(VkDeviceSize value)
{
    VkDeviceSize result = 1;
    while ((result << 1) <= value)
        result <<= 1;
    return result;
}

bool isOutOfMemory(VkResult result)
{
    return result == VK_ERROR_OUT_OF_DEVICE_MEMORY || result == VK_ERROR_OUT_OF_HOST_MEMORY;
}
} // namespace


VkResult HeapInstance::initialize(VkDevice device, VkDeviceSize totalHeapSize, bool hostVisible)
{
    VkMemoryAllocateFlagsInfo flags = { };
    flags.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO;
    flags.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
    VkMemoryAllocateInfo allocateInfo   = { };
    allocateInfo.sType                  = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocateInfo.pNext                  = m_tiling == MemoryTiling_LinearDeviceAddress ? &flags : nullptr;
    allocateInfo.memoryTypeIndex        = m_memoryTypeIndex;
    allocateInfo.allocationSize         = totalHeapSize;

    VkResult result = vkAllocateMemory(device, &allocateInfo, nullptr, &m_memoryHandle);
    if (result != VK_SUCCESS)
        return result;

    // Vulkan only allows a memory object to be mapped once, so the whole block stays mapped.
    if (hostVisible)
    {
        result = vkMapMemory(device, m_memoryHandle, 0, VK_WHOLE_SIZE, 0, &m_mappedData);
        if (result != VK_SUCCESS)
        {
            release(device);
            return result;
        }
    }

    m_allocator.initialize(kVirtualBaseAddress, totalHeapSize);
    return VK_SUCCESS;
}

void HeapInstance::release(VkDevice device)
{
    // Freeing memory implicitly unmaps it.
    if (m_memoryHandle != VK_NULL_HANDLE)
        vkFreeMemory(device, m_memoryHandle, nullptr);

    m_memoryHandle  = VK_NULL_HANDLE;
    m_mappedData    = nullptr;
    m_allocator.cleanUp();
}

bool HeapInstance::allocate(VkDeviceSize sizeBytes, VkDeviceSize alignment, Allocation& output)
{
    // Buddy blocks are aligned to their own size, so growing the request satisfies the alignment.
    const VkDeviceSize request = std::max(std::max(sizeBytes, alignment), kMinAllocationBytes);
    void* address = m_allocator.allocate(request);
    if (!address)
        return false;

    output.memory           = m_memoryHandle;
    output.blockAddress     = reinterpret_cast<UPtr>(address);
    output.offsetBytes      = output.blockAddress - kVirtualBaseAddress;
    output.sizeBytes        = sizeBytes;
    output.mappedData       = m_mappedData ? static_cast<char*>(m_mappedData) + output.offsetBytes : nullptr;
    output.heap             = this;
    output.memoryTypeIndex  = m_memoryTypeIndex;
    ++m_allocationCount;
    return true;
}

void HeapInstance::free(const Allocation& allocation)
{
    m_allocator.free(reinterpret_cast<void*>(allocation.blockAddress));
    R_ASSERT(m_allocator.get_last_error() == RecluseResult_Ok);
    --m_allocationCount;
}


void VulkanAllocator::initialize(VkDevice device, const VkPhysicalDeviceMemoryProperties& properties, U32 maxAllocationCount)
{
    m_device                = device;
    m_properties            = properties;
    m_maxAllocationCount    = maxAllocationCount;
}

void VulkanAllocator::release()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& pools : m_pools)
    {
        for (Pool& pool : pools)
        {
            for (auto& heap : pool)
            {
                if (!heap->isEmpty())
                    R_ERROR("Vulkan", "Releasing a memory block which still has live allocations.");
                heap->release(m_device);
                --m_deviceMemoryCount;
            }
            pool.clear();
        }
    }
    if (m_dedicatedCount)
        R_ERROR("Vulkan", "%u dedicated memory allocations were never freed.", m_dedicatedCount);
    m_device = VK_NULL_HANDLE;
}

VkResult VulkanAllocator::allocateBuffer(VkBuffer buffer, ResourceMemoryUsage usage, Allocation& output, bool deviceAddress)
{
    VkMemoryDedicatedRequirements dedicated = { };
    dedicated.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS;
    VkMemoryRequirements2 requirements = { };
    requirements.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2;
    requirements.pNext = &dedicated;
    VkBufferMemoryRequirementsInfo2 info = { };
    info.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_REQUIREMENTS_INFO_2;
    info.buffer = buffer;
    vkGetBufferMemoryRequirements2(m_device, &info, &requirements);

    Request request = { };
    request.requirements        = requirements.memoryRequirements;
    request.dedicatedInfo.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO;
    request.dedicatedInfo.buffer = buffer;
    request.requiresDedicated   = dedicated.requiresDedicatedAllocation;
    request.prefersDedicated    = dedicated.prefersDedicatedAllocation;
    request.usage               = usage;
    request.tiling              = deviceAddress ? MemoryTiling_LinearDeviceAddress : MemoryTiling_Linear;

    VkResult result = allocate(request, output);
    if (result != VK_SUCCESS)
        return result;

    result = vkBindBufferMemory(m_device, buffer, output.memory, output.offsetBytes);
    if (result != VK_SUCCESS)
        free(output);
    return result;
}

VkResult VulkanAllocator::allocateImage(VkImage image, ResourceMemoryUsage usage, Allocation& output)
{
    VkMemoryDedicatedRequirements dedicated = { };
    dedicated.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS;
    VkMemoryRequirements2 requirements = { };
    requirements.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2;
    requirements.pNext = &dedicated;
    VkImageMemoryRequirementsInfo2 info = { };
    info.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2;
    info.image = image;
    vkGetImageMemoryRequirements2(m_device, &info, &requirements);

    Request request = { };
    request.requirements        = requirements.memoryRequirements;
    request.dedicatedInfo.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO;
    request.dedicatedInfo.image = image;
    request.requiresDedicated   = dedicated.requiresDedicatedAllocation;
    request.prefersDedicated    = dedicated.prefersDedicatedAllocation;
    request.usage               = usage;
    request.tiling              = MemoryTiling_Optimal;

    VkResult result = allocate(request, output);
    if (result != VK_SUCCESS)
        return result;

    result = vkBindImageMemory(m_device, image, output.memory, output.offsetBytes);
    if (result != VK_SUCCESS)
        free(output);
    return result;
}

std::vector<U32> VulkanAllocator::findMemoryTypes(U32 memoryTypeBits, ResourceMemoryUsage usage) const
{
    VkMemoryPropertyFlags required  = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    VkMemoryPropertyFlags preferred = 0;
    VkMemoryPropertyFlags avoided   = 0;
    switch (usage)
    {
        case ResourceMemoryUsage_Dynamic:
            preferred   = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
            break;
        case ResourceMemoryUsage_Staging:
            avoided     = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
            break;
        case ResourceMemoryUsage_Readback:
            preferred   = VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
            break;
        default:
            required    = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
            avoided     = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
            break;
    }

    const VkMemoryPropertyFlags unsupported = VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT | VK_MEMORY_PROPERTY_PROTECTED_BIT;
    std::vector<U32> types;
    for (U32 i = 0; i < m_properties.memoryTypeCount; ++i)
    {
        const VkMemoryPropertyFlags flags = m_properties.memoryTypes[i].propertyFlags;
        if ((memoryTypeBits & (1u << i)) && (flags & required) == required && !(flags & unsupported))
            types.push_back(i);
    }

    const auto score = [&](U32 type) {
        const VkMemoryPropertyFlags flags = m_properties.memoryTypes[type].propertyFlags;
        return ((flags & preferred) ? 1 : 0) - ((flags & avoided) ? 1 : 0);
    };
    std::stable_sort(types.begin(), types.end(), [&](U32 a, U32 b) { return score(a) > score(b); });
    return types;
}

VkDeviceSize VulkanAllocator::preferredBlockSize(U32 memoryTypeIndex) const
{
    const VkMemoryType& type        = m_properties.memoryTypes[memoryTypeIndex];
    const VkDeviceSize heapSize     = m_properties.memoryHeaps[type.heapIndex].size;
    const VkDeviceSize target       = (type.propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) ? kHostBlockBytes : kDeviceBlockBytes;
    return floorPowerOf2(std::max(std::min(target, heapSize / 8), kMinBlockBytes));
}

VkResult VulkanAllocator::allocate(const Request& request, Allocation& output)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    VkResult result = VK_ERROR_FEATURE_NOT_PRESENT;
    // Fall back to the next compatible memory type when a heap is exhausted.
    for (U32 type : findMemoryTypes(request.requirements.memoryTypeBits, request.usage))
    {
        result = allocateFromType(request, type, output);
        if (!isOutOfMemory(result))
            break;
    }
    return result;
}

VkResult VulkanAllocator::allocateFromType(const Request& request, U32 memoryTypeIndex, Allocation& output)
{
    const VkDeviceSize sizeBytes    = request.requirements.size;
    const VkDeviceSize alignment    = request.requirements.alignment;
    const VkDeviceSize blockSize    = preferredBlockSize(memoryTypeIndex);
    const bool fitsBlock            = std::max(sizeBytes, alignment) <= blockSize / 2;

    // A preference for dedicated memory is ignored when close to the allocation limit.
    if (request.requiresDedicated || !fitsBlock ||
        (request.prefersDedicated && m_deviceMemoryCount < m_maxAllocationCount / 2))
        return allocateDedicated(request, memoryTypeIndex, output);

    Pool& pool = m_pools[memoryTypeIndex][request.tiling];
    for (auto& heap : pool)
        if (heap->allocate(sizeBytes, alignment, output))
            return VK_SUCCESS;

    if (m_deviceMemoryCount >= m_maxAllocationCount)
        return VK_ERROR_TOO_MANY_OBJECTS;

    const bool hostVisible = m_properties.memoryTypes[memoryTypeIndex].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
    const VkDeviceSize minimum = std::max(std::max(sizeBytes, alignment), kMinAllocationBytes);
    // Try smaller blocks when memory is running low.
    for (VkDeviceSize size = blockSize; size >= minimum; size >>= 1)
    {
        std::unique_ptr<HeapInstance> heap(new HeapInstance(memoryTypeIndex, request.tiling));
        const VkResult result = heap->initialize(m_device, size, hostVisible);
        if (isOutOfMemory(result))
            continue;
        if (result != VK_SUCCESS)
            return result;
        ++m_deviceMemoryCount;
        const bool allocated = heap->allocate(sizeBytes, alignment, output);
        pool.push_back(std::move(heap));
        return allocated ? VK_SUCCESS : VK_ERROR_OUT_OF_DEVICE_MEMORY;
    }
    return allocateDedicated(request, memoryTypeIndex, output);
}

VkResult VulkanAllocator::allocateDedicated(const Request& request, U32 memoryTypeIndex, Allocation& output)
{
    if (m_deviceMemoryCount >= m_maxAllocationCount)
        return VK_ERROR_TOO_MANY_OBJECTS;

    VkMemoryAllocateFlagsInfo flags = { };
    flags.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO;
    flags.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
    VkMemoryDedicatedAllocateInfo dedicated = request.dedicatedInfo;
    flags.pNext = &dedicated;
    VkMemoryAllocateInfo allocateInfo   = { };
    allocateInfo.sType                  = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocateInfo.pNext                  = request.tiling == MemoryTiling_LinearDeviceAddress
        ? static_cast<const void*>(&flags) : static_cast<const void*>(&dedicated);
    allocateInfo.memoryTypeIndex        = memoryTypeIndex;
    allocateInfo.allocationSize         = request.requirements.size;

    Allocation allocation;
    VkResult result = vkAllocateMemory(m_device, &allocateInfo, nullptr, &allocation.memory);
    if (result != VK_SUCCESS)
        return result;

    if (m_properties.memoryTypes[memoryTypeIndex].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)
    {
        result = vkMapMemory(m_device, allocation.memory, 0, VK_WHOLE_SIZE, 0, &allocation.mappedData);
        if (result != VK_SUCCESS)
        {
            vkFreeMemory(m_device, allocation.memory, nullptr);
            return result;
        }
    }

    allocation.sizeBytes        = request.requirements.size;
    allocation.memoryTypeIndex  = memoryTypeIndex;
    output = allocation;
    ++m_deviceMemoryCount;
    ++m_dedicatedCount;
    return VK_SUCCESS;
}

void VulkanAllocator::free(Allocation& allocation)
{
    if (!allocation.isValid())
        return;

    std::lock_guard<std::mutex> lock(m_mutex);
    if (allocation.isDedicated())
    {
        vkFreeMemory(m_device, allocation.memory, nullptr);
        --m_deviceMemoryCount;
        --m_dedicatedCount;
    }
    else
    {
        HeapInstance* heap = allocation.heap;
        heap->free(allocation);

        // Keep one empty block per pool around, to avoid thrashing vkAllocateMemory.
        if (heap->isEmpty())
        {
            Pool& pool = m_pools[heap->getMemoryTypeIndex()][heap->getTiling()];
            const bool hasOtherEmpty = std::any_of(pool.begin(), pool.end(),
                [heap](const std::unique_ptr<HeapInstance>& other) { return other.get() != heap && other->isEmpty(); });
            if (hasOtherEmpty)
            {
                heap->release(m_device);
                --m_deviceMemoryCount;
                pool.erase(std::find_if(pool.begin(), pool.end(),
                    [heap](const std::unique_ptr<HeapInstance>& other) { return other.get() == heap; }));
            }
        }
    }
    allocation = Allocation();
}

MemoryStatistics VulkanAllocator::getStatistics() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    MemoryStatistics statistics = { };
    statistics.deviceMemoryCount    = m_deviceMemoryCount;
    statistics.dedicatedCount       = m_dedicatedCount;
    for (const auto& pools : m_pools)
    {
        for (const Pool& pool : pools)
        {
            statistics.blockCount += static_cast<U32>(pool.size());
            for (const auto& heap : pool)
                statistics.suballocationCount += heap->getAllocationCount();
        }
    }
    return statistics;
}


TransientAllocation TransientAllocator::allocate(VkDevice device, VulkanAllocator& allocator,
    const std::vector<uint32_t>& familyIndices, VkDeviceSize sizeBytes, VkDeviceSize alignment)
{
    if (!sizeBytes || !alignment || (alignment & (alignment - 1)) || alignment > 0x8000)
    {
        R_ERROR("Vulkan", "Invalid transient allocation request.");
        return { };
    }

    const auto allocateFrom = [&](Block& block) {
        TransientAllocation output;
        void* address = block.linear.allocate(sizeBytes, static_cast<U16>(alignment));
        if (address)
        {
            output.buffer       = block.buffer;
            output.offsetBytes  = reinterpret_cast<UPtr>(address) - kVirtualBaseAddress;
            output.mappedData   = static_cast<char*>(block.memory.mappedData) + output.offsetBytes;
        }
        return output;
    };

    for (auto& block : m_blocks)
    {
        const TransientAllocation output = allocateFrom(*block);
        if (output.isValid())
            return output;
    }

    std::unique_ptr<Block> block(new Block());
    VkBufferCreateInfo info = { };
    info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    info.size = std::max(sizeBytes, kDefaultBlockSizeBytes);
    info.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
        VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
        VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    info.sharingMode = familyIndices.size() > 1 ? VK_SHARING_MODE_CONCURRENT : VK_SHARING_MODE_EXCLUSIVE;
    if (familyIndices.size() > 1)
    {
        info.queueFamilyIndexCount = static_cast<uint32_t>(familyIndices.size());
        info.pQueueFamilyIndices = familyIndices.data();
    }
    VkResult result = vkCreateBuffer(device, &info, nullptr, &block->buffer);
    if (result == VK_SUCCESS)
        result = allocator.allocateBuffer(block->buffer, ResourceMemoryUsage_Dynamic, block->memory);
    if (result != VK_SUCCESS)
    {
        R_ERROR("Vulkan", "Failed to create a transient buffer (VkResult %d).", result);
        if (block->buffer)
            vkDestroyBuffer(device, block->buffer, nullptr);
        return { };
    }
    block->linear.initialize(kVirtualBaseAddress, info.size);
    m_blocks.push_back(std::move(block));
    return allocateFrom(*m_blocks.back());
}

void TransientAllocator::reset()
{
    for (auto& block : m_blocks)
        block->linear.reset();
}

void TransientAllocator::release(VkDevice device, VulkanAllocator& allocator)
{
    for (auto& block : m_blocks)
    {
        vkDestroyBuffer(device, block->buffer, nullptr);
        allocator.free(block->memory);
    }
    m_blocks.clear();
}
} // Vulkan
} // RenderApi
} // Recluse
