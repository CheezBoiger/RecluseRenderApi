#include "VulkanDevice.hpp"
#include "VulkanAdapter.hpp"
#include "VulkanSwapchain.hpp"
#include "VulkanContext.hpp"
#include "VulkanFrameProcess.hpp"
#include "VulkanHdr.hpp"

#include <Recluse/Messaging.hpp>
#include <Recluse/Utility.hpp>

#include <list>
#include <map>
#include <tuple>
#include <atomic>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace Recluse {
namespace RenderApi {
namespace Vulkan {

std::map<VulkanDevice*, std::list<VulkanFrameProcess*>> g_frameProcessMap;

namespace
{
std::atomic<U64> nextDescriptorLayoutId{1};
std::atomic<SamplerId> nextSamplerId{1};
std::atomic<U64> nextPersistentTableId{1};

bool matchesTableLayout(const std::vector<DescriptorTableLayout>& entries, const PipelineLayout& layout)
{
    if (entries.size() != layout.numBinds())
        return false;
    std::map<uint, uint> offsets;
    uint resourceOffset = 0;
    uint samplerOffset = 0;
    for (uint i = 0; i < entries.size(); ++i)
    {
        const auto& entry = entries[i];
        const auto bind = layout.getBind(i);
        uint& tableOffset = entry.type == DescriptorType_Sampler ? samplerOffset : resourceOffset;
        const uint binding = offsets[entry.space] + entry.offset;
        if (bind.type != entry.type || bind.dimension != entry.dimension || bind.space != entry.space ||
            bind.binding != binding || bind.descriptorCount != entry.numDescriptors || bind.tableOffset != tableOffset)
            return false;
        offsets[entry.space] = binding + entry.numDescriptors;
        tableOffset += entry.numDescriptors;
    }
    return true;
}

bool buildDescriptorBindings(const DescriptorTableLayout* entries, size_t count,
    const VkPhysicalDeviceLimits& limits, const VkPhysicalDeviceAccelerationStructurePropertiesKHR* asLimits,
    std::vector<std::vector<VkDescriptorSetLayoutBinding>>& sets)
{
    if (count && !entries)
        return false;
    std::map<uint, U64> offsets;
    U64 resourceCount = 0;
    U64 samplerCount = 0;
    U64 uniformBuffers = 0;
    U64 storageBuffers = 0;
    U64 sampledImages = 0;
    U64 storageImages = 0;
    U64 accelerationStructures = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const DescriptorTableLayout& entry = entries[i];
        if (entry.space >= limits.maxBoundDescriptorSets || entry.numDescriptors == 0)
            return false;

        const bool image = entry.dimension >= ResourceViewDimension_1D &&
            entry.dimension <= ResourceViewDimension_CubeArray;
        const bool buffer = entry.dimension == ResourceViewDimension_Buffer;
        const bool accelerationStructure = entry.dimension == ResourceViewDimension_RayTraceAccelerationStructure;
        switch (entry.type)
        {
            case DescriptorType_ConstantBuffer:
                if (!buffer) return false;
                break;
            case DescriptorType_ShaderResource:
                if (!buffer && !image && !(accelerationStructure && asLimits)) return false;
                break;
            case DescriptorType_UnorderedAccess:
                if (!buffer && !image) return false;
                break;
            case DescriptorType_Sampler:
                if (entry.dimension != ResourceViewDimension_Unknown) return false;
                break;
            default:
                return false;
        }

        const U64 bindingIndex = offsets[entry.space] + entry.offset;
        const U64 nextOffset = bindingIndex + entry.numDescriptors;
        U64& tableCount = entry.type == DescriptorType_Sampler ? samplerCount : resourceCount;
        tableCount += entry.numDescriptors;
        if (bindingIndex > std::numeric_limits<uint32_t>::max() ||
            nextOffset > std::numeric_limits<uint32_t>::max() ||
            tableCount > std::numeric_limits<uint32_t>::max())
            return false;
        offsets[entry.space] = nextOffset;

        if (sets.size() <= entry.space)
            sets.resize(entry.space + 1);
        VkDescriptorSetLayoutBinding binding = {};
        binding.binding = static_cast<uint32_t>(bindingIndex);
        binding.descriptorType = Descriptor::resolveType(entry.type, entry.dimension);
        binding.descriptorCount = entry.numDescriptors;
        binding.stageFlags = VK_SHADER_STAGE_ALL;
        switch (binding.descriptorType)
        {
            case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER: uniformBuffers += entry.numDescriptors; break;
            case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER: storageBuffers += entry.numDescriptors; break;
            case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE: sampledImages += entry.numDescriptors; break;
            case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE: storageImages += entry.numDescriptors; break;
            case VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR: accelerationStructures += entry.numDescriptors; break;
            default: break;
        }
        sets[entry.space].push_back(binding);
    }
    return (!accelerationStructures || (asLimits &&
            accelerationStructures <= asLimits->maxPerStageDescriptorAccelerationStructures &&
            accelerationStructures <= asLimits->maxDescriptorSetAccelerationStructures)) &&
        uniformBuffers <= limits.maxPerStageDescriptorUniformBuffers &&
        uniformBuffers <= limits.maxDescriptorSetUniformBuffers &&
        storageBuffers <= limits.maxPerStageDescriptorStorageBuffers &&
        storageBuffers <= limits.maxDescriptorSetStorageBuffers &&
        sampledImages <= limits.maxPerStageDescriptorSampledImages &&
        sampledImages <= limits.maxDescriptorSetSampledImages &&
        storageImages <= limits.maxPerStageDescriptorStorageImages &&
        storageImages <= limits.maxDescriptorSetStorageImages &&
        samplerCount <= limits.maxPerStageDescriptorSamplers &&
        samplerCount <= limits.maxDescriptorSetSamplers &&
        resourceCount <= limits.maxPerStageResources;
}

bool supportsDescriptorBindings(VkDevice device, const std::vector<std::vector<VkDescriptorSetLayoutBinding>>& sets)
{
    for (const auto& bindings : sets)
    {
        VkDescriptorSetLayoutCreateInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        info.bindingCount = static_cast<uint32_t>(bindings.size());
        info.pBindings = bindings.data();
        VkDescriptorSetLayoutSupport support = {};
        support.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_SUPPORT;
        vkGetDescriptorSetLayoutSupport(device, &info, &support);
        if (!support.supported)
            return false;
    }
    return true;
}
}

VulkanDevice::VulkanDevice(VulkanAdapter* adapter, VkDevice device, 
    const QueueIndices& queueIndices, 
    Bool enablePipelineCaching, 
    const char* pipelineCacheFilePath,
    Bool enableRayTracing,
    Bool enableHdrMetadata)
    : m_device(device)
    , m_adapter(adapter)
    , m_enableRayTracing(enableRayTracing)
    , m_queueIndices(queueIndices)
    , m_graphicsQueue(VK_NULL_HANDLE)
    , m_computeQueue(VK_NULL_HANDLE)
    , m_copyQueue(VK_NULL_HANDLE)
    , m_pipelineSystem(adapter, device, enablePipelineCaching, pipelineCacheFilePath)
{
    R_ASSERT(m_device != VK_NULL_HANDLE);
    if (enableHdrMetadata)
    {
        m_setHdrMetadata = reinterpret_cast<PFN_vkSetHdrMetadataEXT>(
            vkGetDeviceProcAddr(m_device, "vkSetHdrMetadataEXT"));
        if (!m_setHdrMetadata)
            R_ERROR("Vulkan", "Enabled HDR metadata extension has no entry point.");
    }

    if (m_adapter)
    {
        m_allocator.initialize(m_device, m_adapter->getMemoryProperties(),
            VulkanAdapter::gatherProperties(m_adapter->get()).limits.maxMemoryAllocationCount);
    }

    if (m_queueIndices.graphics.familyIndex != VulkanDevice::QueueProperties::kBadIndex)
    {
        vkGetDeviceQueue(m_device, m_queueIndices.graphics.familyIndex, m_queueIndices.graphics.queueIndex, &m_graphicsQueue);
    }

    if (m_queueIndices.compute.familyIndex != VulkanDevice::QueueProperties::kBadIndex)
    {
        vkGetDeviceQueue(m_device, m_queueIndices.compute.familyIndex, m_queueIndices.compute.queueIndex, &m_computeQueue);
    }

    if (m_queueIndices.copy.familyIndex != VulkanDevice::QueueProperties::kBadIndex)
    {
        vkGetDeviceQueue(m_device, m_queueIndices.copy.familyIndex, m_queueIndices.copy.queueIndex, &m_copyQueue);
    }
}

VulkanDevice::~VulkanDevice()
{
    m_device = VK_NULL_HANDLE;
}

void VulkanDevice::release()
{
    auto processes = g_frameProcessMap.find(this);
    if (processes != g_frameProcessMap.end())
    {
        for (VulkanFrameProcess* process : processes->second)
        {
            process->release();
            delete process;
        }
        g_frameProcessMap.erase(processes);
    }
    if (m_device)
    {
        VkResult result = vkDeviceWaitIdle(m_device);
        if (result != VK_SUCCESS)
            R_ERROR("Vulkan", "Failed to wait before releasing device resources (VkResult %d).", result);
        m_persistentSets.clear();
        for (auto& pool : m_persistentPools)
            pool.release(m_device);
        m_persistentPools.clear();
        for (auto& swapchain : m_swapchainMap)
            swapchain.second.release();
        m_swapchainMap.clear();
        for (Resource* resource : m_resourceMap)
            delete resource;
        m_resourceMap.clear();
        for (const RetiredResource& retired : m_retiredResources)
            delete retired.resource;
        m_retiredResources.clear();
        m_trackedFrames.clear();
        for (VulkanAccelerationStructure* structure : m_accelerationStructures)
            delete structure;
        m_accelerationStructures.clear();
        for (const auto& sampler : m_samplers)
            vkDestroySampler(m_device, sampler.second, nullptr);
        m_samplers.clear();
    }
    m_pipelineSystem.release(m_device, m_allocator);
    if (m_device)
        m_allocator.release();
    m_descriptorSetLayoutSystem.release(m_device);
    m_descriptorLayouts.clear();
    if (m_device)
    {
        vkDestroyDevice(m_device, nullptr);
    }
    m_device = VK_NULL_HANDLE;
}

AccelerationStructure* VulkanDevice::createAccelerationStructure(const AccelerationStructureDescription& description)
{
    const U32 allowedFlags = AccelerationStructureBuildFlags_AllowUpdate |
        AccelerationStructureBuildFlags_PreferFastTrace | AccelerationStructureBuildFlags_PreferFastBuild;
    if (!m_enableRayTracing || (description.flags & ~allowedFlags) ||
        ((description.flags & AccelerationStructureBuildFlags_PreferFastTrace) &&
         (description.flags & AccelerationStructureBuildFlags_PreferFastBuild)) ||
        (description.type != AccelerationStructureType_BottomLevel &&
         description.type != AccelerationStructureType_TopLevel))
    {
        R_ERROR("Vulkan", "Invalid acceleration structure description or ray tracing is disabled.");
        return nullptr;
    }

    const auto getSizes = reinterpret_cast<PFN_vkGetAccelerationStructureBuildSizesKHR>(
        vkGetDeviceProcAddr(m_device, "vkGetAccelerationStructureBuildSizesKHR"));
    const auto create = reinterpret_cast<PFN_vkCreateAccelerationStructureKHR>(
        vkGetDeviceProcAddr(m_device, "vkCreateAccelerationStructureKHR"));
    const auto destroy = reinterpret_cast<PFN_vkDestroyAccelerationStructureKHR>(
        vkGetDeviceProcAddr(m_device, "vkDestroyAccelerationStructureKHR"));
    const auto getAddress = reinterpret_cast<PFN_vkGetAccelerationStructureDeviceAddressKHR>(
        vkGetDeviceProcAddr(m_device, "vkGetAccelerationStructureDeviceAddressKHR"));
    if (!getSizes || !create || !destroy || !getAddress)
    {
        R_ERROR("Vulkan", "Required acceleration structure entry points are unavailable.");
        return nullptr;
    }
    VkPhysicalDeviceAccelerationStructurePropertiesKHR asProperties = {};
    asProperties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR;
    VkPhysicalDeviceProperties2 properties = {};
    properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    properties.pNext = &asProperties;
    vkGetPhysicalDeviceProperties2(m_adapter->get(), &properties);

    const bool top = description.type == AccelerationStructureType_TopLevel;
    if ((top && (!description.maxInstanceCount || description.geometryCount || description.geometries ||
                 description.maxInstanceCount > asProperties.maxInstanceCount)) ||
        (!top && (!description.geometryCount || !description.geometries || description.maxInstanceCount ||
                  description.geometryCount > asProperties.maxGeometryCount)))
    {
        R_ERROR("Vulkan", "Invalid acceleration structure geometry or instance capacity.");
        return nullptr;
    }
    std::vector<VkAccelerationStructureGeometryKHR> geometries(top ? 1 : description.geometryCount);
    std::vector<U32> counts(geometries.size());
    U64 primitiveTotal = 0;
    if (top)
    {
        geometries[0].sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
        geometries[0].geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
        geometries[0].geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
        counts[0] = description.maxInstanceCount;
    }
    else
    {
        VkFormatProperties formatProperties = {};
        vkGetPhysicalDeviceFormatProperties(m_adapter->get(), VK_FORMAT_R32G32B32_SFLOAT, &formatProperties);
        if (!(formatProperties.bufferFeatures & VK_FORMAT_FEATURE_ACCELERATION_STRUCTURE_VERTEX_BUFFER_BIT_KHR))
        {
            R_ERROR("Vulkan", "Triangle vertex format does not support acceleration structure builds.");
            return nullptr;
        }
        for (U32 i = 0; i < description.geometryCount; ++i)
        {
            const auto& input = description.geometries[i];
            const U32 allowedGeometryFlags = AccelerationStructureGeometryFlags_Opaque |
                AccelerationStructureGeometryFlags_NoDuplicateAnyHit;
            const U32 elementCount = input.indices ? input.indexCount : input.vertexCount;
            if (input.vertexFormat != ResourceFormat_R32G32B32_Float ||
                input.vertexCount < 3 || input.vertexStrideBytes < 12 ||
                (input.vertexStrideBytes & 3) || !elementCount || elementCount % 3 ||
                (!input.indices && (input.indexCount || input.indexOffsetBytes)) ||
                (input.indices && input.indexType != IndexType_Unsigned16 && input.indexType != IndexType_Unsigned32) ||
                (input.flags & ~allowedGeometryFlags))
            {
                R_ERROR("Vulkan", "Invalid acceleration structure triangle capacity.");
                return nullptr;
            }
            auto& geometry = geometries[i];
            geometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
            geometry.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
            if (input.flags & AccelerationStructureGeometryFlags_Opaque)
                geometry.flags |= VK_GEOMETRY_OPAQUE_BIT_KHR;
            if (input.flags & AccelerationStructureGeometryFlags_NoDuplicateAnyHit)
                geometry.flags |= VK_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT_KHR;
            auto& triangles = geometry.geometry.triangles;
            triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
            triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
            triangles.vertexStride = input.vertexStrideBytes;
            triangles.maxVertex = input.vertexCount - 1;
            triangles.indexType = input.indices
                ? (input.indexType == IndexType_Unsigned16 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32)
                : VK_INDEX_TYPE_NONE_KHR;
            counts[i] = elementCount / 3;
            primitiveTotal += counts[i];
        }
        if (primitiveTotal > asProperties.maxPrimitiveCount)
        {
            R_ERROR("Vulkan", "Acceleration structure primitive capacity exceeds the device limit.");
            return nullptr;
        }
    }

    VkAccelerationStructureBuildGeometryInfoKHR build = {};
    build.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    build.type = top ? VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR : VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    if (description.flags & AccelerationStructureBuildFlags_AllowUpdate)
        build.flags |= VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR;
    if (description.flags & AccelerationStructureBuildFlags_PreferFastTrace)
        build.flags |= VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    if (description.flags & AccelerationStructureBuildFlags_PreferFastBuild)
        build.flags |= VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR;
    build.geometryCount = static_cast<U32>(geometries.size());
    build.pGeometries = geometries.data();
    VkAccelerationStructureBuildSizesInfoKHR sizes = {};
    sizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
    getSizes(m_device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &build, counts.data(), &sizes);
    if (!sizes.accelerationStructureSize || !sizes.buildScratchSize)
    {
        R_ERROR("Vulkan", "Failed to query acceleration structure build sizes.");
        return nullptr;
    }
    std::unique_ptr<VulkanAccelerationStructure> structure(new VulkanAccelerationStructure(m_device, m_allocator));
    structure->type = description.type;
    structure->flags = description.flags;
    structure->maxInstanceCount = description.maxInstanceCount;
    structure->buildScratchSize = sizes.buildScratchSize;
    structure->updateScratchSize = sizes.updateScratchSize;
    if (!top)
        structure->geometries.assign(description.geometries, description.geometries + description.geometryCount);

    const auto families = getQueueFamilyIndices();
    VkBufferCreateInfo bufferInfo = {};
    bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size = sizes.accelerationStructureSize;
    bufferInfo.usage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    bufferInfo.sharingMode = families.size() > 1 ? VK_SHARING_MODE_CONCURRENT : VK_SHARING_MODE_EXCLUSIVE;
    if (families.size() > 1)
    {
        bufferInfo.queueFamilyIndexCount = static_cast<U32>(families.size());
        bufferInfo.pQueueFamilyIndices = families.data();
    }
    VkResult result = vkCreateBuffer(m_device, &bufferInfo, nullptr, &structure->buffer);
    if (result == VK_SUCCESS)
        result = m_allocator.allocateBuffer(structure->buffer, ResourceMemoryUsage_Default, structure->allocation, true);
    if (result != VK_SUCCESS)
    {
        R_ERROR("Vulkan", "Failed to create acceleration structure backing buffer (VkResult %d).", result);
        return nullptr;
    }
    VkAccelerationStructureCreateInfoKHR createInfo = {};
    createInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
    createInfo.buffer = structure->buffer;
    createInfo.size = sizes.accelerationStructureSize;
    createInfo.type = build.type;
    result = create(m_device, &createInfo, nullptr, &structure->handle);
    if (result != VK_SUCCESS)
    {
        R_ERROR("Vulkan", "Failed to create acceleration structure (VkResult %d).", result);
        return nullptr;
    }
    VkAccelerationStructureDeviceAddressInfoKHR addressInfo = {};
    addressInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR;
    addressInfo.accelerationStructure = structure->handle;
    structure->address = getAddress(m_device, &addressInfo);
    if (!structure->address)
    {
        R_ERROR("Vulkan", "Failed to obtain acceleration structure device address.");
        return nullptr;
    }
    structure->descriptor.viewType = ResourceViewType_ShaderResource;
    structure->descriptor.dimension = ResourceViewDimension_RayTraceAccelerationStructure;
    structure->descriptor.handle = reinterpret_cast<Descriptor::ViewHandle>(structure->handle);
    structure->descriptor.accelerationStructure = structure.get();
    std::lock_guard<std::mutex> lock(m_resourceMutex);
    m_accelerationStructures.insert(structure.get());
    return structure.release();
}

ResultCode VulkanDevice::freeAccelerationStructure(AccelerationStructure* accelerationStructure)
{
    if (!accelerationStructure)
        return RecluseResult_NullPtrExcept;
    collectRetiredResources();
    std::unique_lock<std::mutex> lock(m_resourceMutex);
    auto it = std::find_if(m_accelerationStructures.begin(), m_accelerationStructures.end(),
        [accelerationStructure](VulkanAccelerationStructure* value) { return value == accelerationStructure; });
    if (it == m_accelerationStructures.end())
        return RecluseResult_NotFound;
    if (!m_trackedFrames.empty())
    {
        R_ERROR("Vulkan", "Cannot free an acceleration structure while frames are in flight.");
        return RecluseResult_Failed;
    }
    VulkanAccelerationStructure* structure = *it;
    for (const auto& table : m_persistentResources)
        for (ResourceView view : table.second.entries)
            if (view == reinterpret_cast<ResourceView>(&structure->descriptor))
            {
                R_ERROR("Vulkan", "Cannot free an acceleration structure referenced by a persistent table.");
                return RecluseResult_Failed;
            }
    m_accelerationStructures.erase(it);
    lock.unlock();
    delete structure;
    return RecluseResult_Ok;
}

Resource* VulkanDevice::createResource(const Resource::Description& description,
    void* pInitialData, uint initialSizeBytes)
{
    const uint resourceId = VulkanResource::makeResourceId();
    if (resourceId == ResourceId::kBadId)
        return nullptr;
    const std::vector<uint32_t> familyIndices = getQueueFamilyIndices();
    if (description.type == ResourceType_Texture2D)
    {
        const VkFormat format = getVulkanFormat(description.format);
        const ResourceUsageFlags allowed = ResourceUsage_ShaderResource | ResourceUsage_UnorderedAccess |
            ResourceUsage_RenderTarget | ResourceUsage_DepthStencil;
        if (!description.width || !description.height || !description.depthOrArraySize ||
            format == VK_FORMAT_UNDEFINED || (description.usage & ~allowed) ||
            !(description.usage & allowed) || pInitialData || initialSizeBytes ||
            (description.memoryUsage != ResourceMemoryUsage_Default &&
             description.memoryUsage != ResourceMemoryUsage_Immutable))
        {
            R_ERROR("Vulkan", "Unsupported or invalid 2D texture description.");
            return nullptr;
        }
        VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        if (description.usage & ResourceUsage_ShaderResource) usage |= VK_IMAGE_USAGE_SAMPLED_BIT;
        if (description.usage & ResourceUsage_UnorderedAccess) usage |= VK_IMAGE_USAGE_STORAGE_BIT;
        if (description.usage & ResourceUsage_RenderTarget) usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        if (description.usage & ResourceUsage_DepthStencil) usage |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
        // Square textures with at least six layers may be viewed as cubemaps.
        const VkImageCreateFlags flags = description.width == description.height && description.depthOrArraySize >= 6
            ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0;
        VkImageFormatProperties formatProperties = {};
        VkResult result = vkGetPhysicalDeviceImageFormatProperties(m_adapter->get(), format,
            VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL, usage, flags, &formatProperties);
        if (result != VK_SUCCESS || description.width > formatProperties.maxExtent.width ||
            description.height > formatProperties.maxExtent.height ||
            description.depthOrArraySize > formatProperties.maxArrayLayers)
        {
            R_ERROR("Vulkan", "Unsupported 2D texture format or dimensions (VkResult %d).", result);
            return nullptr;
        }
        VkImageCreateInfo imageInfo = {};
        imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        imageInfo.flags = flags;
        imageInfo.imageType = VK_IMAGE_TYPE_2D;
        imageInfo.format = format;
        imageInfo.extent = { description.width, description.height, 1 };
        imageInfo.mipLevels = 1;
        imageInfo.arrayLayers = description.depthOrArraySize;
        imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
        imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
        imageInfo.usage = usage;
        imageInfo.sharingMode = familyIndices.size() > 1 ? VK_SHARING_MODE_CONCURRENT : VK_SHARING_MODE_EXCLUSIVE;
        if (familyIndices.size() > 1)
        {
            imageInfo.queueFamilyIndexCount = static_cast<uint32_t>(familyIndices.size());
            imageInfo.pQueueFamilyIndices = familyIndices.data();
        }
        imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VkImage image = VK_NULL_HANDLE;
        result = vkCreateImage(m_device, &imageInfo, nullptr, &image);
        if (result != VK_SUCCESS)
        {
            R_ERROR("Vulkan", "Failed to create image (VkResult %d).", result);
            return nullptr;
        }
        Allocation allocation;
        result = m_allocator.allocateImage(image, description.memoryUsage, allocation);
        if (result != VK_SUCCESS)
        {
            // Memory held by finished frames may not have been reclaimed yet.
            collectRetiredResources();
            result = m_allocator.allocateImage(image, description.memoryUsage, allocation);
        }
        if (result != VK_SUCCESS)
        {
            R_ERROR("Vulkan", "Failed to allocate image memory (VkResult %d).", result);
            vkDestroyImage(m_device, image, nullptr);
            return nullptr;
        }
        VulkanResource* resource = new VulkanResource(m_device, image, { resourceId });
        resource->setDescription(description);
        resource->setInitialResourceState(ResourceState_Undefined);
        resource->adoptMemory(&m_allocator, allocation, false);
        std::lock_guard<std::mutex> lock(m_resourceMutex);
        m_resourceMap.insert(resource);
        return resource;
    }

    const ResourceUsageFlags allowedBufferUsage = ResourceUsage_VertexBuffer | ResourceUsage_IndexBuffer |
        ResourceUsage_ConstantBuffer | ResourceUsage_ShaderResource | ResourceUsage_UnorderedAccess |
        ResourceUsage_IndirectBuffer | ResourceUsage_AccelerationStructureBuildInput;
    if (description.type != ResourceType_Buffer || description.width == 0 ||
        (description.usage & ~allowedBufferUsage) ||
        ((description.usage & ResourceUsage_AccelerationStructureBuildInput) && !m_enableRayTracing) ||
        (initialSizeBytes && (!pInitialData || initialSizeBytes > description.width)) ||
        (pInitialData && !initialSizeBytes))
    {
        R_ERROR("Vulkan", "Unsupported or invalid resource description or initial data.");
        return nullptr;
    }

    VkBufferUsageFlags usage = 0;
    if (description.usage & ResourceUsage_VertexBuffer) usage |= VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    if (description.usage & ResourceUsage_IndexBuffer) usage |= VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
    if (description.usage & ResourceUsage_ConstantBuffer) usage |= VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
    if (description.usage & (ResourceUsage_ShaderResource | ResourceUsage_UnorderedAccess))
        usage |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    if (description.usage & ResourceUsage_IndirectBuffer) usage |= VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
    const bool deviceAddress = (description.usage & ResourceUsage_AccelerationStructureBuildInput) != 0;
    if (deviceAddress)
        usage |= VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    usage |= VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;

    const bool hostVisible = description.memoryUsage == ResourceMemoryUsage_Dynamic ||
        description.memoryUsage == ResourceMemoryUsage_Staging ||
        description.memoryUsage == ResourceMemoryUsage_Readback;
    if (description.memoryUsage >= ResourceMemoryUsage_Count ||
        (initialSizeBytes && !hostVisible))
    {
        R_ERROR("Vulkan", "Initial buffer data requires host-visible memory.");
        return nullptr;
    }

    VkBufferCreateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    info.size = description.width;
    info.usage = usage;
    info.sharingMode = familyIndices.size() > 1 ? VK_SHARING_MODE_CONCURRENT : VK_SHARING_MODE_EXCLUSIVE;
    if (familyIndices.size() > 1)
    {
        info.queueFamilyIndexCount = static_cast<uint32_t>(familyIndices.size());
        info.pQueueFamilyIndices = familyIndices.data();
    }
    VkBuffer buffer = VK_NULL_HANDLE;
    VkResult result = vkCreateBuffer(m_device, &info, nullptr, &buffer);
    if (result != VK_SUCCESS)
    {
        R_ERROR("Vulkan", "Failed to create buffer (VkResult %d).", result);
        return nullptr;
    }
    Allocation allocation;
    result = m_allocator.allocateBuffer(buffer, description.memoryUsage, allocation, deviceAddress);
    if (result != VK_SUCCESS)
    {
        collectRetiredResources();
        result = m_allocator.allocateBuffer(buffer, description.memoryUsage, allocation, deviceAddress);
    }
    if (result != VK_SUCCESS)
    {
        R_ERROR("Vulkan", "Failed to allocate buffer memory (VkResult %d).", result);
        vkDestroyBuffer(m_device, buffer, nullptr);
        return nullptr;
    }
    VulkanResource* resource = new VulkanResource(m_device, buffer, { resourceId });
    resource->setDescription(description);
    resource->adoptMemory(&m_allocator, allocation, hostVisible);
    if (initialSizeBytes)
    {
        void* mapped = resource->map({0, initialSizeBytes});
        if (!mapped)
        {
            delete resource;
            return nullptr;
        }
        std::memcpy(mapped, pInitialData, initialSizeBytes);
        resource->unmap(mapped, {0, initialSizeBytes});
    }
    std::lock_guard<std::mutex> lock(m_resourceMutex);
    m_resourceMap.insert(resource);
    return resource;
}

DescriptorLayoutHandle VulkanDevice::createDescriptorLayout(const DescriptorTableLayout* entries, uint count)
{
    std::vector<std::vector<VkDescriptorSetLayoutBinding>> sets;
    const VkPhysicalDeviceLimits limits = VulkanAdapter::gatherProperties(m_adapter->get()).limits;
    VkPhysicalDeviceAccelerationStructurePropertiesKHR asLimits = {};
    asLimits.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR;
    VkPhysicalDeviceProperties2 properties = {};
    properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    properties.pNext = &asLimits;
    if (m_enableRayTracing) vkGetPhysicalDeviceProperties2(m_adapter->get(), &properties);
    if (!buildDescriptorBindings(entries, count, limits, m_enableRayTracing ? &asLimits : nullptr, sets) || !supportsDescriptorBindings(m_device, sets))
    {
        R_ERROR("Vulkan", "Invalid descriptor layout.");
        return {};
    }

    DescriptorLayoutHandle handle;
    handle.value = nextDescriptorLayoutId.fetch_add(1);
    std::vector<DescriptorTableLayout> copy;
    if (count)
        copy.assign(entries, entries + count);
    m_descriptorLayouts.emplace(handle.value, std::move(copy));
    return handle;
}

ResultCode VulkanDevice::freeDescriptorLayout(DescriptorLayoutHandle layout)
{
    return m_descriptorLayouts.erase(layout.value) ? RecluseResult_Ok : RecluseResult_NotFound;
}

PersistentResourceTable VulkanDevice::createPersistentResourceTable(DescriptorLayoutHandle layout, const ResourceView* views, uint count)
{
    auto it = m_descriptorLayouts.find(layout.value);
    if (it == m_descriptorLayouts.end() || !views || !count)
    {
        R_ERROR("Vulkan", "Invalid persistent resource table description.");
        return {};
    }
    uint index = 0;
    for (const auto& entry : it->second)
    {
        if (entry.type == DescriptorType_Sampler)
            continue;
        for (uint i = 0; i < entry.numDescriptors; ++i)
        {
            if (index >= count)
            {
                R_ERROR("Vulkan", "Persistent resource table has the wrong number of entries.");
                return {};
            }
            const Descriptor* view = findResourceView(views[index++]);
            const ResourceViewType expected = entry.type == DescriptorType_ConstantBuffer ? ResourceViewType_ConstantBuffer :
                entry.type == DescriptorType_ShaderResource ? ResourceViewType_ShaderResource : ResourceViewType_UnorderedAccess;
            if (!view || view->viewType != expected || view->dimension != entry.dimension ||
                (!view->accelerationStructure && m_resourceMap.find(view->resource) == m_resourceMap.end()))
            {
                R_ERROR("Vulkan", "Persistent resource table contains an incompatible view.");
                return {};
            }
        }
    }
    if (index != count)
    {
        R_ERROR("Vulkan", "Persistent resource table has the wrong number of entries.");
        return {};
    }
    PersistentResourceTable handle{nextPersistentTableId.fetch_add(1)};
    if (!handle.isValid()) return {};
    m_persistentResources.emplace(handle.value, PersistentTableData<ResourceView>{it->second, std::vector<ResourceView>(views, views + count)});
    return handle;
}

PersistentSamplerTable VulkanDevice::createPersistentSamplerTable(DescriptorLayoutHandle layout, const SamplerId* samplers, uint count)
{
    auto it = m_descriptorLayouts.find(layout.value);
    if (it == m_descriptorLayouts.end() || !samplers || !count)
    {
        R_ERROR("Vulkan", "Invalid persistent sampler table description.");
        return {};
    }
    uint expected = 0;
    for (const auto& entry : it->second)
        if (entry.type == DescriptorType_Sampler)
            expected += entry.numDescriptors;
    if (count != expected)
    {
        R_ERROR("Vulkan", "Persistent sampler table has the wrong number of entries.");
        return {};
    }
    for (uint i = 0; i < count; ++i)
        if (!getSampler(samplers[i]))
        {
            R_ERROR("Vulkan", "Persistent sampler table contains an invalid sampler.");
            return {};
        }
    PersistentSamplerTable handle{nextPersistentTableId.fetch_add(1)};
    if (!handle.isValid()) return {};
    m_persistentSamplers.emplace(handle.value, PersistentTableData<SamplerId>{it->second, std::vector<SamplerId>(samplers, samplers + count)});
    return handle;
}

ResultCode VulkanDevice::freePersistentResourceTable(PersistentResourceTable table)
{
    std::lock_guard<std::mutex> lock(m_persistentMutex);
    auto it = m_persistentResources.find(table.value);
    if (it == m_persistentResources.end()) return RecluseResult_NotFound;
    VkResult result = vkDeviceWaitIdle(m_device);
    if (result != VK_SUCCESS)
    {
        R_ERROR("Vulkan", "Failed to wait before releasing persistent table (VkResult %d).", result);
        return RecluseResult_Failed;
    }
    if (releasePersistentDescriptorSets(table.value) != VK_SUCCESS)
        return RecluseResult_Failed;
    m_persistentResources.erase(it);
    return RecluseResult_Ok;
}

ResultCode VulkanDevice::freePersistentSamplerTable(PersistentSamplerTable table)
{
    std::lock_guard<std::mutex> lock(m_persistentMutex);
    auto it = m_persistentSamplers.find(table.value);
    if (it == m_persistentSamplers.end()) return RecluseResult_NotFound;
    VkResult result = vkDeviceWaitIdle(m_device);
    if (result != VK_SUCCESS)
    {
        R_ERROR("Vulkan", "Failed to wait before releasing persistent table (VkResult %d).", result);
        return RecluseResult_Failed;
    }
    if (releasePersistentDescriptorSets(table.value) != VK_SUCCESS)
        return RecluseResult_Failed;
    m_persistentSamplers.erase(it);
    return RecluseResult_Ok;
}

VkResult VulkanDevice::releasePersistentDescriptorSets(U64 tableId)
{
    for (auto it = m_persistentSets.begin(); it != m_persistentSets.end();)
    {
        if (!tableId || it->first[0] == tableId || it->first[1] == tableId)
        {
            VkResult result = freePersistentDescriptorSetsLocked(it->second.poolIndex, it->second.sets);
            if (result != VK_SUCCESS) return result;
            it = m_persistentSets.erase(it);
        }
        else
            ++it;
    }
    return VK_SUCCESS;
}

bool VulkanDevice::findPersistentDescriptorSets(const PersistentDescriptorKey& key, std::vector<VkDescriptorSet>& setsOut) const
{
    std::lock_guard<std::mutex> lock(m_persistentMutex);
    auto it = m_persistentSets.find(key);
    if (it == m_persistentSets.end())
        return false;
    setsOut = it->second.sets;
    return true;
}

VkResult VulkanDevice::allocatePersistentDescriptorSets(const DescriptorPool::Description& description, uint count,
    const VkDescriptorSetLayout* layouts, std::vector<VkDescriptorSet>& sets, size_t& poolIndex) const
{
    std::lock_guard<std::mutex> lock(m_persistentMutex);
    sets.resize(count);
    for (size_t i = 0; i < m_persistentPools.size(); ++i)
    {
        VkResult result = m_persistentPools[i].allocate(m_device, count, layouts, sets.data());
        if (result == VK_SUCCESS) { poolIndex = i; return result; }
        if (result != VK_ERROR_OUT_OF_POOL_MEMORY && result != VK_ERROR_FRAGMENTED_POOL) return result;
    }
    DescriptorPool::Description capacity = description;
    const auto batch = [](uint demand) { return demand <= ~0u / 64u ? demand * 64u : demand; };
    capacity.maxSets = batch(std::max(count, 1u));
    capacity.numUniformBuffers = batch(description.numUniformBuffers);
    capacity.numStorageBuffers = batch(description.numStorageBuffers);
    capacity.numSampledImages = batch(description.numSampledImages);
    capacity.numStorageImages = batch(description.numStorageImages);
    capacity.numSamplers = batch(description.numSamplers);
    capacity.numAccelerationStructures = batch(description.numAccelerationStructures);
    DescriptorPool pool;
    VkResult result = pool.initialize(m_device, capacity, DescriptorPoolType_Dynamic);
    if (result == VK_SUCCESS) result = pool.allocate(m_device, count, layouts, sets.data());
    if (result != VK_SUCCESS) { pool.release(m_device); return result; }
    poolIndex = m_persistentPools.size();
    m_persistentPools.emplace_back(std::move(pool));
    return VK_SUCCESS;
}

VkResult VulkanDevice::freePersistentDescriptorSets(size_t poolIndex, std::vector<VkDescriptorSet>& sets) const
{
    std::lock_guard<std::mutex> lock(m_persistentMutex);
    return freePersistentDescriptorSetsLocked(poolIndex, sets);
}

VkResult VulkanDevice::freePersistentDescriptorSetsLocked(size_t poolIndex, std::vector<VkDescriptorSet>& sets) const
{
    VkResult result = m_persistentPools[poolIndex].free(m_device, static_cast<uint>(sets.size()), sets.data());
    if (result != VK_SUCCESS)
        R_ERROR("Vulkan", "Failed to free persistent descriptor sets (VkResult %d).", result);
    return result;
}

void VulkanDevice::storePersistentDescriptorSets(PersistentDescriptorKey key, size_t poolIndex, std::vector<VkDescriptorSet>& sets) const
{
    std::lock_guard<std::mutex> lock(m_persistentMutex);
    auto existing = m_persistentSets.find(key);
    if (existing != m_persistentSets.end())
    {
        freePersistentDescriptorSetsLocked(poolIndex, sets);
        sets = existing->second.sets;
        return;
    }
    PersistentDescriptorAllocation allocation;
    allocation.poolIndex = poolIndex;
    allocation.sets = sets;
    m_persistentSets.emplace(std::move(key), std::move(allocation));
}

size_t VulkanDevice::persistentDescriptorPoolCount() const
{
    std::lock_guard<std::mutex> lock(m_persistentMutex);
    return m_persistentPools.size();
}

bool VulkanDevice::getPersistentResourceTable(PersistentResourceTable table, const PipelineLayout& layout, std::vector<ResourceView>& views) const
{
    auto it = m_persistentResources.find(table.value);
    if (it == m_persistentResources.end() || !matchesTableLayout(it->second.layout, layout))
        return false;
    views = it->second.entries;
    return true;
}

bool VulkanDevice::getPersistentSamplerTable(PersistentSamplerTable table, const PipelineLayout& layout, std::vector<SamplerId>& samplers) const
{
    auto it = m_persistentSamplers.find(table.value);
    if (it == m_persistentSamplers.end() || !matchesTableLayout(it->second.layout, layout))
        return false;
    samplers = it->second.entries;
    return true;
}

SamplerId VulkanDevice::createSampler(const SamplerDescription& description)
{
    const VkPhysicalDeviceLimits limits = VulkanAdapter::gatherProperties(m_adapter->get()).limits;
    const auto validAddress = [](SamplerAddressMode mode) {
        return mode >= SamplerAddressMode_Repeat && mode <= SamplerAddressMode_ClampToBorder;
    };
    if (!validAddress(description.addressModeU) || !validAddress(description.addressModeV) ||
        !validAddress(description.addressModeW) ||
        (description.magFilter != Filter_Linear && description.magFilter != Filter_Nearest) ||
        (description.minFilter != Filter_Linear && description.minFilter != Filter_Nearest) ||
        (description.mipMapMode != SamplerMipMapMode_Linear &&
         description.mipMapMode != SamplerMipMapMode_Nearest) ||
        description.compareOp < CompareOp_Never || description.compareOp > CompareOp_Always ||
        description.borderColor < BorderColor_TransparentBlack || description.borderColor > BorderColor_OpaqueWhite ||
        !std::isfinite(description.minLod) || !std::isfinite(description.maxLod) ||
        !std::isfinite(description.mipLodBias) || !std::isfinite(description.maxAnisotropy) ||
        description.minLod > description.maxLod ||
        std::abs(description.mipLodBias) > limits.maxSamplerLodBias ||
        description.maxAnisotropy < 0 || description.maxAnisotropy > 1)
    {
        R_ERROR("Vulkan", "Invalid or unsupported sampler description.");
        return 0;
    }

    static const VkSamplerAddressMode addresses[] = {
        VK_SAMPLER_ADDRESS_MODE_REPEAT, VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT,
        VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER
    };
    static const VkBorderColor borders[] = {
        VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK, VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK,
        VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE
    };
    VkSamplerCreateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    info.magFilter = description.magFilter == Filter_Linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    info.minFilter = description.minFilter == Filter_Linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    info.mipmapMode = description.mipMapMode == SamplerMipMapMode_Linear
        ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    info.addressModeU = addresses[description.addressModeU];
    info.addressModeV = addresses[description.addressModeV];
    info.addressModeW = addresses[description.addressModeW];
    info.mipLodBias = description.mipLodBias;
    info.maxAnisotropy = 1.0f;
    info.compareEnable = description.compareEnable;
    info.compareOp = static_cast<VkCompareOp>(description.compareOp);
    info.minLod = description.minLod;
    info.maxLod = description.maxLod;
    info.borderColor = borders[description.borderColor];
    VkSampler sampler = VK_NULL_HANDLE;
    VkResult result = vkCreateSampler(m_device, &info, nullptr, &sampler);
    if (result != VK_SUCCESS)
    {
        R_ERROR("Vulkan", "Failed to create sampler (VkResult %d).", result);
        return 0;
    }
    SamplerId id = nextSamplerId.fetch_add(1);
    if (!id)
    {
        R_ERROR("Vulkan", "Sampler handle space exhausted.");
        vkDestroySampler(m_device, sampler, nullptr);
        return 0;
    }
    m_samplers.emplace(id, sampler);
    return id;
}

ResultCode VulkanDevice::freeSampler(SamplerId sampler)
{
    auto it = m_samplers.find(sampler);
    if (it == m_samplers.end())
        return RecluseResult_NotFound;
    for (const auto& table : m_persistentSamplers)
        if (std::find(table.second.entries.begin(), table.second.entries.end(), sampler) != table.second.entries.end())
        {
            R_ERROR("Vulkan", "Cannot free a sampler referenced by a persistent table.");
            return RecluseResult_Failed;
        }
    VkResult result = vkDeviceWaitIdle(m_device);
    if (result != VK_SUCCESS)
    {
        R_ERROR("Vulkan", "Failed to wait before freeing sampler (VkResult %d).", result);
        return RecluseResult_Failed;
    }
    vkDestroySampler(m_device, it->second, nullptr);
    m_samplers.erase(it);
    return RecluseResult_Ok;
}

const Descriptor* VulkanDevice::findResourceView(ResourceView view, U64 frameSerial) const
{
    if (!view)
        return nullptr;
    {
        std::lock_guard<std::mutex> lock(m_resourceMutex);
        for (Resource* resource : m_resourceMap)
        {
            const Descriptor* descriptor = static_cast<VulkanResource*>(resource)->findView(view);
            if (descriptor)
                return descriptor;
        }
        for (const VulkanAccelerationStructure* structure : m_accelerationStructures)
            if (reinterpret_cast<ResourceView>(&structure->descriptor) == view)
                return &structure->descriptor;
        for (const RetiredResource& retired : m_retiredResources)
        {
            if (retired.serial < frameSerial)
                continue;
            const Descriptor* descriptor = static_cast<VulkanResource*>(retired.resource)->findView(view);
            if (descriptor)
                return descriptor;
        }
    }
    for (const auto& swapchain : m_swapchainMap)
    {
        const Descriptor* descriptor = swapchain.second.findResourceView(view);
        if (descriptor)
            return descriptor;
    }
    return nullptr;
}

Pipeline VulkanDevice::createPipeline(const PipelineDescription& description)
{
    const DescriptorTableLayout* layouts = nullptr;
    size_t tables = 0;
    if (description.layoutHandle.isValid())
    {
        auto it = m_descriptorLayouts.find(description.layoutHandle.value);
        if (it == m_descriptorLayouts.end())
        {
            R_ERROR("Vulkan", "Descriptor layout handle is invalid or belongs to another device.");
            return Pipeline();
        }
        layouts = it->second.data();
        tables = it->second.size();
    }
    else
    {
        if (description.layout.sizeBytes % sizeof(DescriptorTableLayout) != 0)
        {
            R_ERROR("Vulkan", "Descriptor layout size is invalid.");
            return Pipeline();
        }
        layouts = reinterpret_cast<const DescriptorTableLayout*>(description.layout.handle);
        tables = description.layout.sizeBytes / sizeof(DescriptorTableLayout);
    }
    std::vector<std::vector<VkDescriptorSetLayoutBinding>> bindings;
    const VkPhysicalDeviceLimits limits = VulkanAdapter::gatherProperties(m_adapter->get()).limits;
    VkPhysicalDeviceAccelerationStructurePropertiesKHR asLimits = {};
    asLimits.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR;
    VkPhysicalDeviceProperties2 properties = {};
    properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    properties.pNext = &asLimits;
    if (m_enableRayTracing) vkGetPhysicalDeviceProperties2(m_adapter->get(), &properties);
    if (!buildDescriptorBindings(layouts, tables, limits, m_enableRayTracing ? &asLimits : nullptr, bindings) || !supportsDescriptorBindings(m_device, bindings))
    {
        R_ERROR("Vulkan", "Invalid descriptor layout.");
        return Pipeline();
    }
    std::vector<DescriptorSetLayout::Id> setLayoutIds;
    std::vector<VkDescriptorSetLayout> descriptorSetLayouts;
    for (const auto& setBindings : bindings)
    {
        setLayoutIds.push_back(m_descriptorSetLayoutSystem.createSetLayout(m_device, 
            setBindings.data(), static_cast<uint>(setBindings.size())));
        descriptorSetLayouts.push_back(m_descriptorSetLayoutSystem.get(setLayoutIds.back()));
        if (descriptorSetLayouts.back() == VK_NULL_HANDLE)
        {
            R_ERROR("Vulkan", "Failed to create descriptor set layout.");
            return Pipeline();
        }
    }
    
    PipelineSystem::Description desc = { };
    desc.pipelineDesc = &description;
    desc.layouts = descriptorSetLayouts.data();
    desc.numLayouts = descriptorSetLayouts.size();
    desc.ids = setLayoutIds.data();
    desc.entries = layouts;
    desc.numEntries = static_cast<uint>(tables);

    PipelineId id = m_pipelineSystem.createPipeline(m_device, m_adapter->get(), m_allocator, desc, description.allowCaching);
    Pipeline pipeline(id);
    return pipeline;
}

ResultCode VulkanDevice::querySwapchainCapabilities(WindowHandle window, Swapchain::Capabilities& capabilities,
    ResourceUsageFlags usage)
{
    capabilities = {};
    if (!window || !m_graphicsQueue)
    {
        R_ERROR("Vulkan", "Swapchain capability query requires a window and a graphics queue.");
        return RecluseResult_InvalidArgs;
    }
    auto* context = getAdapter()->getContext();
    const VkSurfaceKHR surface = context->makeSurface(window);
    if (!surface)
    {
        R_ERROR("Vulkan", "Swapchain capability query could not create a surface.");
        return RecluseResult_Failed;
    }
    return querySurfaceCapabilities(m_adapter->get(), surface, graphicsQueueFamily(),
        context->supportsExtendedColorSpaces(), m_setHdrMetadata != nullptr, usage, capabilities);
}

Swapchain* VulkanDevice::createSwapchain(const Swapchain::Description& description)
{
    if (!description.windowHandle || !m_graphicsQueue)
    {
        R_ERROR("Vulkan", "Swapchain creation requires a window and a graphics queue.");
        return nullptr;
    }
    VkSurfaceKHR surface = getAdapter()->getContext()->makeSurface(description.windowHandle);
    if (!surface)
    {
        R_ERROR("Vulkan", "Swapchain surface is unavailable.");
        return nullptr;
    }
    auto it = m_swapchainMap.find(surface);
    if (it == m_swapchainMap.end())
    {
        m_swapchainMap.emplace(
            std::piecewise_construct,
            std::forward_as_tuple(surface),
            std::forward_as_tuple(this, surface, description));
        auto created = m_swapchainMap.find(surface);
        if (!created->second.isValid())
        {
            created->second.release();
            m_swapchainMap.erase(created);
            R_ERROR("Vulkan", "Failed to initialize swapchain.");
            return nullptr;
        }
        return &created->second;
    }
    R_ERROR("Vulkan", "A swapchain already exists for this surface.");
    return nullptr;
}

bool VulkanDevice::ownsSwapchain(const Swapchain* swapchain) const
{
    for (const auto& entry : m_swapchainMap)
        if (&entry.second == swapchain)
            return true;
    return false;
}

ResultCode VulkanDevice::freeSwapchain(Swapchain* swapchain)
{
    if (!swapchain) return RecluseResult_NullPtrExcept;
    if (!ownsSwapchain(swapchain)) return RecluseResult_NotFound;
    VulkanSwapchain* native = dynamic_cast<VulkanSwapchain*>(swapchain);
    if (native)
    {
        VkSurfaceKHR surface = native->getSurface();
        auto it = m_swapchainMap.find(surface);
        if (it != m_swapchainMap.end())
        {
            VkResult result = vkDeviceWaitIdle(m_device);
            if (result != VK_SUCCESS)
            {
                R_ERROR("Vulkan", "Failed to wait before freeing swapchain (VkResult %d).", result);
                return RecluseResult_Failed;
            }
            it->second.release();
            m_swapchainMap.erase(it);
            return RecluseResult_Ok;
        }
    }
    return RecluseResult_NotFound;
}

ResultCode VulkanDevice::freePipeline(Pipeline pipeline)
{
    if (!pipeline.isValid())
        return RecluseResult_InvalidArgs;
    return m_pipelineSystem.destroyPipeline(m_device, m_allocator, pipeline.getId()) ? RecluseResult_Ok : RecluseResult_NotFound;
}

Fence VulkanDevice::createFence()
{
    R_ASSERT(m_device);
    VkFenceCreateInfo info = { };
    VkFence fence = internalCreateFence(info);
    return reinterpret_cast<Fence>(fence);
}

ResultCode VulkanDevice::freeFence(Fence fence)
{
    if (fence == 0) return RecluseResult_NullPtrExcept;
    VkFence vkfence = reinterpret_cast<VkFence>(fence);
    internalFreeFence(vkfence);
    return RecluseResult_Ok;
}

VkFence VulkanDevice::internalCreateFence(const VkFenceCreateInfo& ci)
{
    VkFence fence = VK_NULL_HANDLE;
    VkResult result = vkCreateFence(m_device, &ci, nullptr, &fence);
    R_ASSERT(result == VK_SUCCESS);
    return fence;
}

void VulkanDevice::internalFreeFence(VkFence fence)
{
    R_ASSERT(m_device != VK_NULL_HANDLE);
    R_ASSERT(fence != VK_NULL_HANDLE);

    vkDestroyFence(m_device, fence, nullptr);
}

FrameProcess* VulkanDevice::createFrameProcess(const FrameProcess::Description& description)
{
    if (!description.maxFramesInFlight || !description.numCommandListJobThreads)
    {
        R_ERROR("Vulkan", "Frame processing requires at least one frame and one worker thread.");
        return nullptr;
    }
    auto& it = g_frameProcessMap[this];
    
    it.push_back(new VulkanFrameProcess(this, m_queueIndices, description));

    return it.back();
}

ResultCode VulkanDevice::freeFrameProcess(FrameProcess* frameProcess)
{
    VulkanFrameProcess* nativeProcess = dynamic_cast<VulkanFrameProcess*>(frameProcess);
    if (nativeProcess)
    {
        for (auto& it = g_frameProcessMap[this].begin(); it != g_frameProcessMap[this].end(); ++it)
        {
            if (nativeProcess == *it)
            {
                if (!submissionFailed() && nativeProcess->hasUnprocessedFrames())
                {
                    R_ERROR("Vulkan", "Cannot free a frame process with unprocessed frames.");
                    return RecluseResult_Failed;
                }
                g_frameProcessMap[this].erase(it);
                nativeProcess->release();
                delete nativeProcess;
                collectRetiredResources();
                return RecluseResult_Ok;
            }   
        }
    }
    return RecluseResult_NotFound;
}

ResultCode VulkanDevice::processFrame(FrameHandle frame)
{
    if (frame == 0) return RecluseResult_NullPtrExcept;
    if (submissionFailed())
    {
        R_ERROR("Vulkan", "Cannot submit a frame after an unrecoverable frame submission failure.");
        return RecluseResult_Failed;
    }
    bool owned = false;
    for (const VulkanFrameProcess* process : g_frameProcessMap[this])
        if (process->ownsFrame(frame))
        {
            owned = true;
            break;
        }
    if (!owned)
    {
        R_ERROR("Vulkan", "Frame handle does not belong to this device.");
        return RecluseResult_InvalidArgs;
    }
    FrameStream* stream = reinterpret_cast<FrameStream*>(frame);
    if (stream->processed || !stream->awaitingProcessing)
    {
        R_ERROR("Vulkan", "Frame has not ended or has already been submitted.");
        return RecluseResult_Failed;
    }
    stream->processed = true;
    stream->awaitingProcessing = false;

    // Report whatever was submitted, even when returning early.
    struct SubmissionReport
    {
        VulkanDevice* device;
        FrameStream* stream;
        ~SubmissionReport()
        {
            device->submitTrackedFrame(stream->serial, stream->submittedFences);
            device->collectRetiredResources();
        }
    } report{ this, stream };

    UPtr address = stream->baseAddress;
    const UPtr endAddress = address + stream->sizeBytes;

    while (address < endAddress)
    {
        uint sizeBytes = 0;
        VulkanFrameProcess::SubmitType submitType = *reinterpret_cast<VulkanFrameProcess::SubmitType*>(address);
        address += sizeof(VulkanFrameProcess::SubmitType);

        switch (submitType)
        {
            case VulkanFrameProcess::SubmitType_CommandBuffers:
            {
                SequentialBufferReader reader(address);
                const uint numCommandLists              = *reader.consume<uint>();
                const uint numWaitSemaphores            = *reader.consume<uint>();
                const uint numSignalSemaphores          = *reader.consume<uint>();
                const CommandQueueType commandQueueType = *reader.consume<CommandQueueType>();
                UPtr data                               = *reader.consume<UPtr>();
                const VkFence fence                     = *reader.consume<VkFence>();

                SequentialBufferReader dataReader(data);
                VkCommandBuffer* pCommandBuffers        = dataReader.consume<VkCommandBuffer>(numCommandLists);
                VkPipelineStageFlags* pWaitFlags        = dataReader.consume<VkPipelineStageFlags>(std::max(1u, numCommandLists));
                VkSemaphore* pWaitSemaphores            = dataReader.consume<VkSemaphore>(VulkanFrameProcess::kNumMaxWaitSemaphores);
                VkSemaphore* pSignalSemaphores          = dataReader.consume<VkSemaphore>(VulkanFrameProcess::kNumMaxSignalSemaphores);
                
                VkSubmitInfo submitInfo         = { };
                submitInfo.sType                = VK_STRUCTURE_TYPE_SUBMIT_INFO;
                submitInfo.commandBufferCount   = numCommandLists;
                submitInfo.pCommandBuffers      = pCommandBuffers;
                submitInfo.pWaitDstStageMask    = pWaitFlags;
                submitInfo.waitSemaphoreCount   = numWaitSemaphores;
                submitInfo.signalSemaphoreCount = numSignalSemaphores;
                submitInfo.pSignalSemaphores    = pSignalSemaphores;
                submitInfo.pWaitSemaphores      = pWaitSemaphores;

                VkQueue queue = queryQueue(commandQueueType);
                VkResult result = VK_SUCCESS;
                {
                    std::lock_guard<std::mutex> lock(m_queueMutex);
                    result = vkQueueSubmit(queue, 1, &submitInfo, fence);
                }
                if (result != VK_SUCCESS)
                {
                    R_ERROR("Vulkan", "Queue submission failed (VkResult %d).", result);
                    invalidateSubmissionState();
                    return RecluseResult_Failed;
                }
                stream->submittedFences.push_back(fence);
                address += reader.bytesRead();
                break;
            }
            case VulkanFrameProcess::SubmitType_Present:
            {
                VkPresentInfoKHR* info  = reinterpret_cast<VkPresentInfoKHR*>(address);
                VkQueue queue           = queryQueue(CommandQueueType_Graphics);

                VkResult result = VK_SUCCESS;
                {
                    std::lock_guard<std::mutex> lock(m_queueMutex);
                    result = vkQueuePresentKHR(queue, info);
                }
                if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR)
                {
                    R_ERROR("Vulkan", "Queue presentation failed (VkResult %d).", result);
                    return RecluseResult_Failed;
                }
                address += sizeof(VkPresentInfoKHR);
                break;
            }
            case VulkanFrameProcess::SubmitType_Sync:
            {
                SequentialBufferReader reader(address);
                const CommandQueueType signalingQueue   = static_cast<CommandQueueType>(*reader.consume<uint>());
                reader.consume<uint>();
                reader.consume<uint>();
                const CommandQueueType waitingQueue     = *reader.consume<CommandQueueType>();
                const VkSemaphore* semaphore            = reinterpret_cast<const VkSemaphore*>(*reader.consume<UPtr>());
                const VkFence fence                     = *reader.consume<VkFence>();

                // The signal covers all earlier work on its queue, and the wait all later work on its own,
                // so neither needs command buffers.
                VkSubmitInfo signalInfo         = { };
                signalInfo.sType                = VK_STRUCTURE_TYPE_SUBMIT_INFO;
                signalInfo.signalSemaphoreCount = 1;
                signalInfo.pSignalSemaphores    = semaphore;
                const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
                VkSubmitInfo waitInfo           = { };
                waitInfo.sType                  = VK_STRUCTURE_TYPE_SUBMIT_INFO;
                waitInfo.waitSemaphoreCount     = 1;
                waitInfo.pWaitSemaphores        = semaphore;
                waitInfo.pWaitDstStageMask      = &waitStage;

                VkResult result = VK_SUCCESS;
                {
                    std::lock_guard<std::mutex> lock(m_queueMutex);
                    result = vkQueueSubmit(queryQueue(signalingQueue), 1, &signalInfo, VK_NULL_HANDLE);
                    if (result == VK_SUCCESS)
                        result = vkQueueSubmit(queryQueue(waitingQueue), 1, &waitInfo, fence);
                }
                if (result != VK_SUCCESS)
                {
                    R_ERROR("Vulkan", "Queue synchronization failed (VkResult %d).", result);
                    invalidateSubmissionState();
                    return RecluseResult_Failed;
                }
                stream->submittedFences.push_back(fence);
                address += reader.bytesRead();
                break;
            }
            default:
                R_ERROR("Vulkan", "Unknown packet in the frame stream.");
                return RecluseResult_Failed;
        }
    }
    return RecluseResult_Ok;
}

VkQueue VulkanDevice::queryQueue(CommandQueueType queueType)
{
    switch (queueType)
    {
        case CommandQueueType_Compute: 
            return m_computeQueue;
        case CommandQueueType_Copy:
            return m_copyQueue;
        case CommandQueueType_Graphics:
            return m_graphicsQueue;
        default:
            return VK_NULL_HANDLE;
    }
    return VK_NULL_HANDLE;
}

MemoryStatistics VulkanDevice::getMemoryStatistics() const
{
    return m_allocator.getStatistics();
}

std::vector<uint32_t> VulkanDevice::getQueueFamilyIndices() const
{
    std::vector<uint32_t> familyIndices;
    for (uint32_t family : {m_queueIndices.graphics.familyIndex, m_queueIndices.compute.familyIndex,
        m_queueIndices.copy.familyIndex})
    {
        if (family != QueueProperties::kBadIndex &&
            std::find(familyIndices.begin(), familyIndices.end(), family) == familyIndices.end())
            familyIndices.push_back(family);
    }
    return familyIndices;
}

U64 VulkanDevice::beginTrackedFrame()
{
    std::lock_guard<std::mutex> lock(m_resourceMutex);
    m_trackedFrames[++m_frameSerial] = { };
    return m_frameSerial;
}

void VulkanDevice::submitTrackedFrame(U64 serial, const std::vector<VkFence>& fences)
{
    std::lock_guard<std::mutex> lock(m_resourceMutex);
    auto it = m_trackedFrames.find(serial);
    if (it != m_trackedFrames.end())
    {
        it->second.submitted = true;
        it->second.fences = fences;
    }
}

void VulkanDevice::retireTrackedFrame(U64 serial)
{
    std::lock_guard<std::mutex> lock(m_resourceMutex);
    m_trackedFrames.erase(serial);
}

void VulkanDevice::collectRetiredResources()
{
    std::vector<Resource*> finished;
    {
        std::lock_guard<std::mutex> lock(m_resourceMutex);
        for (auto it = m_trackedFrames.begin(); it != m_trackedFrames.end();)
        {
            const TrackedFrame& frame = it->second;
            const bool completed = frame.submitted && std::all_of(frame.fences.begin(), frame.fences.end(),
                [this](VkFence fence) { return vkGetFenceStatus(m_device, fence) == VK_SUCCESS; });
            it = completed ? m_trackedFrames.erase(it) : std::next(it);
        }
        const U64 oldestPending = m_trackedFrames.empty() ? ~0ull : m_trackedFrames.begin()->first;
        auto end = std::remove_if(m_retiredResources.begin(), m_retiredResources.end(),
            [&](const RetiredResource& retired) {
                if (retired.serial >= oldestPending)
                    return false;
                finished.push_back(retired.resource);
                return true;
            });
        m_retiredResources.erase(end, m_retiredResources.end());
    }
    for (Resource* resource : finished)
        delete resource;
}

bool VulkanDevice::ownsResource(Resource* resource, U64 frameSerial) const
{
    std::lock_guard<std::mutex> lock(m_resourceMutex);
    if (m_resourceMap.find(resource) != m_resourceMap.end())
        return true;
    return std::any_of(m_retiredResources.begin(), m_retiredResources.end(),
        [=](const RetiredResource& retired) { return retired.resource == resource && retired.serial >= frameSerial; });
}

VulkanAccelerationStructure* VulkanDevice::findAccelerationStructure(AccelerationStructure* structure) const
{
    std::lock_guard<std::mutex> lock(m_resourceMutex);
    auto it = std::find_if(m_accelerationStructures.begin(), m_accelerationStructures.end(),
        [structure](VulkanAccelerationStructure* value) { return value == structure; });
    return it == m_accelerationStructures.end() ? nullptr : *it;
}

ResultCode VulkanDevice::freeResource(Resource* resource)
{
    if (!resource) return RecluseResult_NullPtrExcept;
    std::unique_lock<std::mutex> lock(m_resourceMutex);
    auto it = m_resourceMap.find(resource);
    if (it == m_resourceMap.end())
        return RecluseResult_NotFound;
    for (const auto& table : m_persistentResources)
        for (ResourceView view : table.second.entries)
            if (static_cast<VulkanResource*>(resource)->findView(view))
            {
                R_ERROR("Vulkan", "Cannot free a resource referenced by a persistent table.");
                return RecluseResult_Failed;
            }
    m_resourceMap.erase(it);
    // Destroyed once every frame begun so far has finished on the GPU.
    m_retiredResources.push_back({ m_frameSerial, resource });
    lock.unlock();
    collectRetiredResources();
    return RecluseResult_Ok;
}
} // Vulkan
} // RenderApi 
} // Recluse