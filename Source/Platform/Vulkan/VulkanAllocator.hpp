#ifndef RECLUSE_VULKAN_ALLOCATOR_HPP
#define RECLUSE_VULKAN_ALLOCATOR_HPP

#include "VulkanCommon.hpp"
#include <Recluse/Memory/Allocator.hpp>
#include <Recluse/Memory/BuddyAllocationStrategy.hpp>
#include <Recluse/Memory/LinearAllocationStrategy.hpp>

#include <array>
#include <memory>
#include <mutex>
#include <vector>

namespace Recluse {
namespace RenderApi {
namespace Vulkan {

class HeapInstance;

// Buffers (linear) and optimal tiled images are kept in separate blocks, so that
// bufferImageGranularity never has to be considered between neighboring allocations.
enum MemoryTiling
{
    MemoryTiling_Linear,
    MemoryTiling_LinearDeviceAddress,
    MemoryTiling_Optimal,
    MemoryTiling_Count,
};

struct Allocation
{
    VkDeviceMemory      memory          = VK_NULL_HANDLE;
    VkDeviceSize        offsetBytes     = 0;
    VkDeviceSize        sizeBytes       = 0;
    void*               mappedData      = nullptr;  // Already offset. Null if the memory is not host visible.
    HeapInstance*       heap            = nullptr;  // Null for dedicated allocations.
    UPtr                blockAddress    = 0;
    U32                 memoryTypeIndex = 0;

    bool isValid() const { return memory != VK_NULL_HANDLE; }
    bool isDedicated() const { return isValid() && !heap; }
};

struct MemoryStatistics
{
    U32 deviceMemoryCount;      // Live VkDeviceMemory objects, limited by maxMemoryAllocationCount.
    U32 blockCount;
    U32 dedicatedCount;
    U32 suballocationCount;
};

// A single VkDeviceMemory block, suballocated with a buddy strategy.
class HeapInstance
{
public:
    HeapInstance(U32 memoryTypeIndex, MemoryTiling tiling)
        : m_memoryTypeIndex(memoryTypeIndex)
        , m_tiling(tiling)
    { }

    HeapInstance(const HeapInstance&) = delete;
    HeapInstance& operator=(const HeapInstance&) = delete;

    // totalHeapSize must be a power of two.
    VkResult        initialize(VkDevice device, VkDeviceSize totalHeapSize, bool hostVisible);
    void            release(VkDevice device);

    bool            allocate(VkDeviceSize sizeBytes, VkDeviceSize alignment, Allocation& output);
    void            free(const Allocation& allocation);

    bool            isEmpty() const { return m_allocationCount == 0; }
    U32             getAllocationCount() const { return m_allocationCount; }
    U32             getMemoryTypeIndex() const { return m_memoryTypeIndex; }
    MemoryTiling    getTiling() const { return m_tiling; }

private:
    VkDeviceMemory                  m_memoryHandle      = VK_NULL_HANDLE;
    void*                           m_mappedData        = nullptr;
    U32                             m_memoryTypeIndex;
    MemoryTiling                    m_tiling;
    U32                             m_allocationCount   = 0;
    allocator_t<BuddyStrategy>      m_allocator;
};

// Device wide memory allocator. Thread safe.
class VulkanAllocator
{
public:
    void                initialize(VkDevice device, const VkPhysicalDeviceMemoryProperties& properties, U32 maxAllocationCount);
    void                release();

    // Allocate memory for the object, and bind it.
    VkResult            allocateBuffer(VkBuffer buffer, ResourceMemoryUsage usage, Allocation& output,
                            bool deviceAddress = false);
    VkResult            allocateImage(VkImage image, ResourceMemoryUsage usage, Allocation& output);

    // The object bound to the allocation must already be destroyed.
    void                free(Allocation& allocation);

    MemoryStatistics    getStatistics() const;

private:
    struct Request
    {
        VkMemoryRequirements            requirements;
        VkMemoryDedicatedAllocateInfo   dedicatedInfo;
        bool                            requiresDedicated;
        bool                            prefersDedicated;
        ResourceMemoryUsage             usage;
        MemoryTiling                    tiling;
    };

    VkResult                allocate(const Request& request, Allocation& output);
    VkResult                allocateFromType(const Request& request, U32 memoryTypeIndex, Allocation& output);
    VkResult                allocateDedicated(const Request& request, U32 memoryTypeIndex, Allocation& output);
    std::vector<U32>        findMemoryTypes(U32 memoryTypeBits, ResourceMemoryUsage usage) const;
    VkDeviceSize            preferredBlockSize(U32 memoryTypeIndex) const;

    typedef std::vector<std::unique_ptr<HeapInstance>> Pool;

    VkDevice                                                            m_device = VK_NULL_HANDLE;
    VkPhysicalDeviceMemoryProperties                                    m_properties = { };
    U32                                                                 m_maxAllocationCount = 0;
    U32                                                                 m_deviceMemoryCount = 0;
    U32                                                                 m_dedicatedCount = 0;
    std::array<std::array<Pool, MemoryTiling_Count>, VK_MAX_MEMORY_TYPES> m_pools;
    mutable std::mutex                                                  m_mutex;
};

struct TransientAllocation
{
    VkBuffer        buffer      = VK_NULL_HANDLE;
    VkDeviceSize    offsetBytes = 0;
    void*           mappedData  = nullptr;

    bool isValid() const { return buffer != VK_NULL_HANDLE; }
};

// Linear allocator of host visible buffer memory, for data which only lives as long as one frame.
// Not thread safe.
class TransientAllocator
{
public:
    static const VkDeviceSize kDefaultBlockSizeBytes = 4ull * 1024ull * 1024ull;

    TransientAllocation     allocate(VkDevice device, VulkanAllocator& allocator, const std::vector<uint32_t>& familyIndices,
                                VkDeviceSize sizeBytes, VkDeviceSize alignment);
    // Only call once the GPU no longer reads any of the allocations.
    void                    reset();
    void                    release(VkDevice device, VulkanAllocator& allocator);

private:
    struct Block
    {
        VkBuffer                        buffer = VK_NULL_HANDLE;
        Allocation                      memory;
        allocator_t<LinearStrategy>     linear;
    };

    std::vector<std::unique_ptr<Block>> m_blocks;
};
} // Vulkan
} // RenderApi
} // Recluse
#endif // RECLUSE_VULKAN_ALLOCATOR_HPP
