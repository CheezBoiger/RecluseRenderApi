//
#include "VulkanPipeline.hpp"
#include "VulkanAdapter.hpp"

#include <Recluse/Filesystem/Filesystem.hpp>
#include <Recluse/Messaging.hpp>

#include <cstring>

namespace Recluse {
namespace RenderApi {
namespace Vulkan {

PipelineLayout::PipelineLayout(VkPipelineLayout layout, const VkDescriptorSetLayout* natives,
    const DescriptorSetLayout::Id* ids, uint count, const DescriptorTableLayout* entries, uint entryCount)
    : m_handle(layout)
{
    if (count)
    {
        m_nativeLayouts.assign(natives, natives + count);
        m_layoutIds.assign(ids, ids + count);
    }
    std::vector<uint> offsets(count, 0);
    uint resourceOffset = 0;
    uint samplerOffset = 0;
    for (uint i = 0; i < entryCount; ++i)
    {
        const DescriptorTableLayout& entry = entries[i];
        uint& tableOffset = entry.type == DescriptorType_Sampler ? samplerOffset : resourceOffset;
        const uint binding = offsets[entry.space] + entry.offset;
        m_tableBinds.push_back({entry.type, entry.dimension, entry.space, binding,
            entry.numDescriptors, tableOffset});
        offsets[entry.space] = binding + entry.numDescriptors;
        tableOffset += entry.numDescriptors;
    }
}

const uint32_t PipelineSystem::pipelineCacheVersion = 1;

VkPipelineBindPoint PipelineSystem::resolveBindPoint(PipelineType type) noexcept
{
    switch (type)
    {
        case PipelineType_Graphics:
        case PipelineType_Mesh:
            return VK_PIPELINE_BIND_POINT_GRAPHICS;
        case PipelineType_RayTrace:
            return VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR;
        case PipelineType_Compute:
        default:
            return VK_PIPELINE_BIND_POINT_COMPUTE;
    }
}

PipelineSystem::PipelineSystem(PipelineSystem&& other) noexcept
    : m_pipelineCache(std::move(other.m_pipelineCache))
    , m_enablePipelineCaching(other.m_enablePipelineCaching)
{
    m_pipelineLayouts = std::move(other.m_pipelineLayouts);
    m_pipelines = std::move(other.m_pipelines); 
}

PipelineSystem& PipelineSystem::operator=(PipelineSystem&& other) noexcept
{
    if (this != &other)
    {
        m_pipelineLayouts = std::move(other.m_pipelineLayouts);
        m_pipelines = std::move(other.m_pipelines);
        m_pipelineCache = std::move(other.m_pipelineCache);
        m_enablePipelineCaching = other.m_enablePipelineCaching;
    }
    return *this;
}

void PipelineSystem::release(VkDevice device, VulkanAllocator& allocator)
{
    for (auto& it : m_pipelines)
    {
        it.second.release(device, allocator);
    }
    m_pipelines.clear();

    for (auto& it : m_pipelineLayouts)
    {
        it.second.get().release(device);
    }
    m_pipelineLayouts.clear();
    
    if (m_pipelineCache != VK_NULL_HANDLE)
    {
        vkDestroyPipelineCache(device, m_pipelineCache, nullptr);
        m_pipelineCache = VK_NULL_HANDLE;
    }
}

Bool PipelineSystem::destroyPipeline(VkDevice device, VulkanAllocator& allocator, PipelineId id)
{
    auto it = m_pipelines.find(id);
    if (it != m_pipelines.end())
    {
        PipelineLayout::Id id = it->second.layoutId;
        it->second.release(device, allocator);
        m_pipelines.erase(it);
        R_VERBOSE(R_VULKAN_CHANNEL_NAME, "Freed pipeline.");
        if (m_pipelineLayouts[id].release() == 0)
        {
            m_pipelineLayouts[id].get().release(device);
            m_pipelineLayouts.erase(id);
            R_VERBOSE(R_VULKAN_CHANNEL_NAME, "Freed pipeline layout.");
        }
        return true;
    }
    return false;
}

static bool createRayShaderTable(VkDevice device, VkPhysicalDevice physical, VulkanAllocator& allocator, const PipelineDescription::Data& desc, PipelineData& data)
{
    const auto getHandles = reinterpret_cast<PFN_vkGetRayTracingShaderGroupHandlesKHR>(vkGetDeviceProcAddr(device, "vkGetRayTracingShaderGroupHandlesKHR"));
    const auto getAddress = reinterpret_cast<PFN_vkGetBufferDeviceAddressKHR>(vkGetDeviceProcAddr(device, "vkGetBufferDeviceAddressKHR"));
    if (!getHandles || !getAddress) return false;
    VkPhysicalDeviceRayTracingPipelinePropertiesKHR rayProperties = {};
    rayProperties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_PROPERTIES_KHR;
    VkPhysicalDeviceProperties2 properties = {};
    properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    properties.pNext = &rayProperties;
    vkGetPhysicalDeviceProperties2(physical, &properties);
    const VkDeviceSize alignment = rayProperties.shaderGroupBaseAlignment;
    const VkDeviceSize handleAlignment = rayProperties.shaderGroupHandleAlignment;
    if (!alignment || !handleAlignment || !rayProperties.shaderGroupHandleSize) return false;
    const VkDeviceSize stride = (rayProperties.shaderGroupHandleSize + handleAlignment - 1) / handleAlignment * handleAlignment;
    const VkDeviceSize spacing = (stride + alignment - 1) / alignment * alignment;
    if (stride > rayProperties.maxShaderGroupStride) return false;
    const bool hasMiss = desc.raytrace.miss.byteCode != nullptr;
    const bool hasHit = desc.raytrace.closesthit.byteCode || desc.raytrace.anyhit.byteCode || desc.raytrace.intersection.byteCode;
    const uint32_t count = 1u + uint32_t(hasMiss) + uint32_t(hasHit);
    std::vector<unsigned char> handles(size_t(count) * rayProperties.shaderGroupHandleSize);
    if (getHandles(device, data.pipeline, 0, count, handles.size(), handles.data()) != VK_SUCCESS) return false;
    VkBufferCreateInfo buffer = {};
    buffer.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    buffer.size = spacing * (count - 1) + stride + alignment - 1;
    buffer.usage = VK_BUFFER_USAGE_SHADER_BINDING_TABLE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    uint32_t familyCount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &familyCount, nullptr);
    std::vector<VkQueueFamilyProperties> families(familyCount);
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &familyCount, families.data());
    std::vector<uint32_t> computeFamilies;
    for (uint32_t i = 0; i < familyCount; ++i)
        if (families[i].queueFlags & VK_QUEUE_COMPUTE_BIT) computeFamilies.push_back(i);
    buffer.sharingMode = computeFamilies.size() > 1 ? VK_SHARING_MODE_CONCURRENT : VK_SHARING_MODE_EXCLUSIVE;
    if (computeFamilies.size() > 1)
    {
        buffer.queueFamilyIndexCount = static_cast<uint32_t>(computeFamilies.size());
        buffer.pQueueFamilyIndices = computeFamilies.data();
    }
    if (vkCreateBuffer(device, &buffer, nullptr, &data.shaderTable) != VK_SUCCESS) return false;
    const VkResult allocationResult = allocator.allocateBuffer(data.shaderTable, ResourceMemoryUsage_Dynamic, data.shaderTableMemory, true);
    if (allocationResult != VK_SUCCESS)
    {
        R_ERROR("Vulkan", "Failed to allocate shader binding table memory (VkResult %d).", allocationResult);
        return false;
    }
    if (!data.shaderTableMemory.mappedData)
    {
        R_ERROR("Vulkan", "Shader binding table memory is not mapped.");
        return false;
    }
    VkBufferDeviceAddressInfo addressInfo = {};
    addressInfo.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
    addressInfo.buffer = data.shaderTable;
    const VkDeviceAddress address = getAddress(device, &addressInfo);
    if (!address) return false;
    const VkDeviceSize offset = (alignment - address % alignment) % alignment;
    for (uint32_t i = 0; i < count; ++i)
        std::memcpy(static_cast<unsigned char*>(data.shaderTableMemory.mappedData) + offset + i * spacing,
            handles.data() + size_t(i) * rayProperties.shaderGroupHandleSize, rayProperties.shaderGroupHandleSize);
    uint32_t index = 0;
    data.raygen = {address + offset + spacing * index++, stride, stride};
    if (hasMiss) data.miss = {address + offset + spacing * index++, stride, stride};
    if (hasHit) data.hit = {address + offset + spacing * index++, stride, stride};
    return true;
}

PipelineId PipelineSystem::createPipeline(VkDevice device, VkPhysicalDevice physicalDevice, VulkanAllocator& allocator, const Description& description, Bool cache)
{
    PipelineId id(~PipelineId(0));
    PipelineLayout::Id pipelineLayoutId;
    PipelineLayout* layout = nullptr;
    VkPipeline pipeline = VK_NULL_HANDLE;

    const auto supportsColorAttachments = [&](const ResourceFormat* formats, uint count, const BlendState* blend) {
        if (count > 8)
            return false;
        for (uint i = 0; i < count; ++i)
        {
            const VkFormat format = getVulkanFormat(formats[i]);
            if (format == VK_FORMAT_UNDEFINED)
                return false;
            VkFormatProperties properties = {};
            vkGetPhysicalDeviceFormatProperties(physicalDevice, format, &properties);
            VkFormatFeatureFlags required = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT;
            if (blend && blend->attachments[i].blendEnable)
                required |= VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT;
            if ((properties.optimalTilingFeatures & required) != required)
                return false;
        }
        return true;
    };
    const auto& info = description.pipelineDesc->info;
    if ((info.type == PipelineType_Graphics &&
         !supportsColorAttachments(info.graphics.colorAttachmentFormats, info.graphics.numColorAttachments,
             info.graphics.blendState)) ||
        (info.type == PipelineType_Mesh &&
         !supportsColorAttachments(info.mesh.colorAttachmentFormats, info.mesh.numColorAttachments,
             info.mesh.blendState)))
    {
        R_ERROR("Vulkan", "Pipeline color attachment format or blending is unsupported.");
        return id;
    }

    pipelineLayoutId.push_back(description.numLayouts);
    for (uint i = 0; i < description.numLayouts; ++i)
    {
        pipelineLayoutId.push_back(description.ids[i]);
    }
    pipelineLayoutId.push_back(description.numEntries);
    for (uint i = 0; i < description.numEntries; ++i)
    {
        const DescriptorTableLayout& entry = description.entries[i];
        pipelineLayoutId.push_back(entry.type);
        pipelineLayoutId.push_back(entry.dimension);
        pipelineLayoutId.push_back(entry.space);
        pipelineLayoutId.push_back(entry.offset);
        pipelineLayoutId.push_back(entry.numDescriptors);
    }

    auto it = m_pipelineLayouts.find(pipelineLayoutId);
    if (it != m_pipelineLayouts.end())
    {
        it->second.add();
        layout = &it->second.get();
    }
    else 
    {
        VkPipelineLayout l = createPipelineLayout(device, description);
        if (l == VK_NULL_HANDLE)
            return id;
        m_pipelineLayouts.emplace(std::make_pair(pipelineLayoutId,
            PipelineLayout{ l, description.layouts, description.ids, description.numLayouts,
                description.entries, description.numEntries }));
        layout = &m_pipelineLayouts.find(pipelineLayoutId)->second.get();
    }
    
    switch (description.pipelineDesc->info.type)
    {
        case PipelineType_Compute:
            pipeline = createComputePipeline(device, description.pipelineDesc->info, layout->getHandle());
            break;
        case PipelineType_Graphics:
            pipeline = createGraphicsPipeline(device, description.pipelineDesc->info, layout->getHandle());
            break;
        case PipelineType_Mesh:
            pipeline = createMeshPipeline(device, description.pipelineDesc->info, layout->getHandle());
            break;
        case PipelineType_RayTrace:
            pipeline = createRaytracePipeline(device, description.pipelineDesc->info, layout->getHandle());
            break;
        default: break;
    }
    PipelineData pipelineData = {};
    pipelineData.pipeline = pipeline;
    pipelineData.bindPoint = resolveBindPoint(description.pipelineDesc->info.type);
    pipelineData.type = description.pipelineDesc->info.type;
    pipelineData.hasTaskShader = pipelineData.type == PipelineType_Mesh && description.pipelineDesc->info.mesh.as.byteCode != nullptr;
    pipelineData.layoutId = pipelineLayoutId;
    pipelineData.layout = layout;
    if (pipeline && pipelineData.type == PipelineType_RayTrace &&
        !createRayShaderTable(device, physicalDevice, allocator, description.pipelineDesc->info, pipelineData))
    {
        R_ERROR("Vulkan", "Failed to create ray tracing shader binding table.");
        pipelineData.release(device, allocator);
        pipeline = VK_NULL_HANDLE;
    }
    if (pipeline)
    {
        static PipelineId counter = 0;
        id = ++counter;
        m_pipelines.insert(std::make_pair(id, std::move(pipelineData)));
    }
    else if (m_pipelineLayouts[pipelineLayoutId].release() == 0)
    {
        m_pipelineLayouts[pipelineLayoutId].get().release(device);
        m_pipelineLayouts.erase(pipelineLayoutId);
    }
    return id;
}

ResultCode PipelineSystem::createPipelineCache(VulkanAdapter* adapter, VkDevice device)
{
    if (m_pipelineCache != VK_NULL_HANDLE)
        return RecluseResult_InvalidArgs;

    FileBufferData buffer;
    ResultCode err = File::readFrom(&buffer, m_pipelineCacheFilePath, File::NullTerminate);
    Bool valid = false;

    if (err == RecluseResult_Ok)
    {
        CacheHeader header = { };
        memcpy(&header, buffer.data(), sizeof(CacheHeader));
        VkPhysicalDeviceProperties props = VulkanAdapter::gatherProperties(adapter->get());

        valid = isCacheCompatible(header, props);
    }

    // Create the pipeline cache. If none exists, create an empty cache.
    VkPipelineCacheCreateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
    info.pNext = nullptr;
    info.flags = 0;
    info.initialDataSize = valid ? buffer.size() : 0;
    info.pInitialData = valid ? buffer.data() : nullptr;

    VkResult result = vkCreatePipelineCache(device, &info, nullptr, &m_pipelineCache);

    return result;
}

Bool PipelineSystem::isCacheCompatible(const CacheHeader& header, const VkPhysicalDeviceProperties& props)
{
    for (size_t i = 0; i < VK_UUID_SIZE; ++ i)
    {
        if (header.pipelineUUID[i] != props.pipelineCacheUUID[i])
            return false;
    }
    return header.version == pipelineCacheVersion;
}

VkPipelineLayout PipelineSystem::createPipelineLayout(VkDevice device, const Description& desc)
{
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipelineLayoutCreateInfo layoutCi = { };
    layoutCi.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layoutCi.setLayoutCount = desc.numLayouts;
    layoutCi.pSetLayouts = desc.layouts;
    layoutCi.flags = 0;
    VkResult result = vkCreatePipelineLayout(device, &layoutCi, nullptr, &layout);
    if (result != VK_SUCCESS)
        R_ERROR("Vulkan", "Failed to create pipeline layout (VkResult %d).", result);
    return layout;
}

VkPipeline PipelineSystem::createComputePipeline(VkDevice device, const PipelineDescription::Data& description, VkPipelineLayout layout)
{
    if (!description.compute.cs.byteCode || description.compute.cs.byteCodeSizeBytes == 0 ||
        description.compute.cs.byteCodeSizeBytes % sizeof(uint32_t) != 0)
    {
        R_ASSERT(false);
        return VK_NULL_HANDLE;
    }

    std::vector<uint32_t> codeWords(description.compute.cs.byteCodeSizeBytes / sizeof(uint32_t));
    std::memcpy(codeWords.data(), description.compute.cs.byteCode, description.compute.cs.byteCodeSizeBytes);

    VkShaderModuleCreateInfo moduleCi = {};
    moduleCi.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    moduleCi.codeSize = description.compute.cs.byteCodeSizeBytes;
    moduleCi.pCode = codeWords.data();
    VkShaderModule module = VK_NULL_HANDLE;
    VkResult result = vkCreateShaderModule(device, &moduleCi, nullptr, &module);
    if (result != VK_SUCCESS)
    {
        R_ASSERT(false);
        return VK_NULL_HANDLE;
    }

    VkComputePipelineCreateInfo computePipelineCi = {};
    computePipelineCi.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    computePipelineCi.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    computePipelineCi.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    computePipelineCi.stage.module = module;
    computePipelineCi.stage.pName = description.compute.cs.entryPoint
        ? description.compute.cs.entryPoint
        : "main";
    computePipelineCi.layout = layout;

    VkPipeline pipeline = VK_NULL_HANDLE;
    result = vkCreateComputePipelines(device, m_pipelineCache, 1, &computePipelineCi, nullptr, &pipeline);
    vkDestroyShaderModule(device, module, nullptr);
    R_ASSERT(result == VK_SUCCESS);
    return result == VK_SUCCESS ? pipeline : VK_NULL_HANDLE;
}

VkPipeline PipelineSystem::createRaytracePipeline(VkDevice device, const PipelineDescription::Data& description, VkPipelineLayout layout)
{
    const auto& raytrace = description.raytrace;
    if (!raytrace.raygen.byteCode || raytrace.maxRecursionDepth == 0)
    {
        R_ASSERT(false);
        return VK_NULL_HANDLE;
    }

    VkPipelineShaderStageCreateInfo stages[5] = {};
    std::vector<VkShaderModule> shaderModules;
    std::vector<VkRayTracingShaderGroupCreateInfoKHR> groups;

    auto addShaderStage = [&](const ShaderDescription& shader, VkShaderStageFlagBits stage) -> int32_t {
        if (!shader.byteCode)
            return VK_SHADER_UNUSED_KHR;
        if (shader.byteCodeSizeBytes == 0 || shader.byteCodeSizeBytes % sizeof(uint32_t) != 0)
            return -2;

        std::vector<uint32_t> codeWords(shader.byteCodeSizeBytes / sizeof(uint32_t));
        std::memcpy(codeWords.data(), shader.byteCode, shader.byteCodeSizeBytes);

        VkShaderModuleCreateInfo moduleCi = {};
        moduleCi.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        moduleCi.codeSize = shader.byteCodeSizeBytes;
        moduleCi.pCode = codeWords.data();
        VkShaderModule module = VK_NULL_HANDLE;
        if (vkCreateShaderModule(device, &moduleCi, nullptr, &module) != VK_SUCCESS)
            return -2;

        const uint32_t stageIndex = static_cast<uint32_t>(shaderModules.size());
        shaderModules.push_back(module);
        stages[stageIndex].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[stageIndex].stage = stage;
        stages[stageIndex].module = module;
        stages[stageIndex].pName = shader.entryPoint ? shader.entryPoint : "main";
        return static_cast<int32_t>(stageIndex);
    };

    auto destroyShaderModules = [&]() {
        for (VkShaderModule module : shaderModules)
            vkDestroyShaderModule(device, module, nullptr);
        shaderModules.clear();
    };

    const int32_t raygenIndex = addShaderStage(raytrace.raygen, VK_SHADER_STAGE_RAYGEN_BIT_KHR);
    const int32_t missIndex = addShaderStage(raytrace.miss, VK_SHADER_STAGE_MISS_BIT_KHR);
    const int32_t closestHitIndex = addShaderStage(raytrace.closesthit, VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR);
    const int32_t anyHitIndex = addShaderStage(raytrace.anyhit, VK_SHADER_STAGE_ANY_HIT_BIT_KHR);
    const int32_t intersectionIndex = addShaderStage(raytrace.intersection, VK_SHADER_STAGE_INTERSECTION_BIT_KHR);
    if (raygenIndex < 0 || missIndex == -2 || closestHitIndex == -2 || anyHitIndex == -2 || intersectionIndex == -2)
    {
        destroyShaderModules();
        R_ASSERT(false);
        return VK_NULL_HANDLE;
    }

    VkRayTracingShaderGroupCreateInfoKHR raygenGroup = {};
    raygenGroup.sType = VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR;
    raygenGroup.type = VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR;
    raygenGroup.generalShader = static_cast<uint32_t>(raygenIndex);
    raygenGroup.closestHitShader = VK_SHADER_UNUSED_KHR;
    raygenGroup.anyHitShader = VK_SHADER_UNUSED_KHR;
    raygenGroup.intersectionShader = VK_SHADER_UNUSED_KHR;
    groups.push_back(raygenGroup);

    if (missIndex >= 0)
    {
        VkRayTracingShaderGroupCreateInfoKHR missGroup = {};
        missGroup.sType = VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR;
        missGroup.type = VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR;
        missGroup.generalShader = static_cast<uint32_t>(missIndex);
        missGroup.closestHitShader = VK_SHADER_UNUSED_KHR;
        missGroup.anyHitShader = VK_SHADER_UNUSED_KHR;
        missGroup.intersectionShader = VK_SHADER_UNUSED_KHR;
        groups.push_back(missGroup);
    }

    if (closestHitIndex >= 0 || anyHitIndex >= 0 || intersectionIndex >= 0)
    {
        if (intersectionIndex >= 0 && closestHitIndex < 0 && anyHitIndex < 0)
        {
            destroyShaderModules();
            R_ASSERT(false);
            return VK_NULL_HANDLE;
        }
        VkRayTracingShaderGroupCreateInfoKHR hitGroup = {};
        hitGroup.sType = VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR;
        hitGroup.type = intersectionIndex >= 0
            ? VK_RAY_TRACING_SHADER_GROUP_TYPE_PROCEDURAL_HIT_GROUP_KHR
            : VK_RAY_TRACING_SHADER_GROUP_TYPE_TRIANGLES_HIT_GROUP_KHR;
        hitGroup.generalShader = VK_SHADER_UNUSED_KHR;
        hitGroup.closestHitShader = closestHitIndex >= 0 ? static_cast<uint32_t>(closestHitIndex) : VK_SHADER_UNUSED_KHR;
        hitGroup.anyHitShader = anyHitIndex >= 0 ? static_cast<uint32_t>(anyHitIndex) : VK_SHADER_UNUSED_KHR;
        hitGroup.intersectionShader = intersectionIndex >= 0 ? static_cast<uint32_t>(intersectionIndex) : VK_SHADER_UNUSED_KHR;
        groups.push_back(hitGroup);
    }

    VkRayTracingPipelineCreateInfoKHR pipelineCi = {};
    pipelineCi.sType = VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CREATE_INFO_KHR;
    pipelineCi.stageCount = static_cast<uint32_t>(shaderModules.size());
    pipelineCi.pStages = stages;
    pipelineCi.groupCount = static_cast<uint32_t>(groups.size());
    pipelineCi.pGroups = groups.data();
    pipelineCi.maxPipelineRayRecursionDepth = raytrace.maxRecursionDepth;
    pipelineCi.layout = layout;

    PFN_vkCreateRayTracingPipelinesKHR createRayTracingPipelines =
        reinterpret_cast<PFN_vkCreateRayTracingPipelinesKHR>(vkGetDeviceProcAddr(device, "vkCreateRayTracingPipelinesKHR"));
    if (!createRayTracingPipelines)
    {
        destroyShaderModules();
        R_ASSERT(false);
        return VK_NULL_HANDLE;
    }

    VkPipeline pipeline = VK_NULL_HANDLE;
    VkResult result = createRayTracingPipelines(device, VK_NULL_HANDLE, m_pipelineCache, 1, &pipelineCi, nullptr, &pipeline);
    destroyShaderModules();
    R_ASSERT(result == VK_SUCCESS);
    return result == VK_SUCCESS ? pipeline : VK_NULL_HANDLE;
}

VkPipeline PipelineSystem::createGraphicsPipeline(VkDevice device, const PipelineDescription::Data& description, VkPipelineLayout layout)
{
    VkPipeline pipeline = VK_NULL_HANDLE;

    std::vector<VkVertexInputBindingDescription> bindingDescs;
    std::vector<VkVertexInputAttributeDescription> attribDescs;
    if (description.graphics.vertexInputLayout)
    {
        const VertexInputLayout& inputLayout = *description.graphics.vertexInputLayout;
        bindingDescs.reserve(inputLayout.numVertexBindings);
        for (U32 bindingIndex = 0; bindingIndex < inputLayout.numVertexBindings; ++bindingIndex)
        {
            const VertexBinding& binding = inputLayout.vertexBindings[bindingIndex];
            VkVertexInputBindingDescription bindingDesc = {};
            bindingDesc.binding = binding.binding;
            bindingDesc.inputRate = binding.inputRate == InputRate_PerInstance
                ? VK_VERTEX_INPUT_RATE_INSTANCE
                : VK_VERTEX_INPUT_RATE_VERTEX;

            U32 packedStride = 0;
            U32 previousAttributeEnd = 0;
            if (binding.pVertexAttributes)
            {
                attribDescs.reserve(attribDescs.size() + binding.numVertexAttributes);
                for (U32 attributeIndex = 0; attributeIndex < binding.numVertexAttributes; ++attributeIndex)
                {
                    const VertexAttribute& attribute = binding.pVertexAttributes[attributeIndex];
                    const VkFormat format = getVulkanFormat(attribute.format);
                    const U32 offset = attribute.offsetBytes == VertexAttribute::OffsetAppend
                        ? previousAttributeEnd
                        : attribute.offsetBytes;

                    VkVertexInputAttributeDescription attributeDesc = {};
                    attributeDesc.location = attribute.location;
                    attributeDesc.binding = binding.binding;
                    attributeDesc.format = format;
                    attributeDesc.offset = offset;
                    attribDescs.push_back(attributeDesc);

                    const U32 attributeSize = getElementSizeBytes(format);
                    previousAttributeEnd = offset + attributeSize;
                    packedStride += attributeSize;
                }
            }
            bindingDesc.stride = binding.stride == 0 ? packedStride : binding.stride;
            bindingDescs.push_back(bindingDesc);
        }
    }

    VkPrimitiveTopology topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    switch (description.graphics.topology)
    {
        case Topology_PointList:             topology = VK_PRIMITIVE_TOPOLOGY_POINT_LIST; break;
        case Topology_LineList:              topology = VK_PRIMITIVE_TOPOLOGY_LINE_LIST; break;
        case Topology_LineStrip:             topology = VK_PRIMITIVE_TOPOLOGY_LINE_STRIP; break;
        case Topology_TriangleList:          topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST; break;
        case Topology_TriangleStrip:         topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP; break;
        case Topology_TriangleFan:           topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN; break;
        case Topology_LineListAdjacency:     topology = VK_PRIMITIVE_TOPOLOGY_LINE_LIST_WITH_ADJACENCY; break;
        case Topology_LineStripAdjacency:    topology = VK_PRIMITIVE_TOPOLOGY_LINE_STRIP_WITH_ADJACENCY; break;
        case Topology_TriangleListAdjacency: topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST_WITH_ADJACENCY; break;
        case Topology_TriangleStripAdjacency:topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP_WITH_ADJACENCY; break;
        case Topology_PatchList:             topology = VK_PRIMITIVE_TOPOLOGY_PATCH_LIST; break;
        default:                             R_ASSERT(false); return VK_NULL_HANDLE;
    }

    VkPipelineInputAssemblyStateCreateInfo inputAssembly = {};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = topology;
    inputAssembly.primitiveRestartEnable = VK_FALSE;

    VkPipelineVertexInputStateCreateInfo vertexInput = {};
    vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertexInput.vertexBindingDescriptionCount = static_cast<uint32_t>(bindingDescs.size());
    vertexInput.pVertexBindingDescriptions = bindingDescs.empty() ? nullptr : bindingDescs.data();
    vertexInput.vertexAttributeDescriptionCount = static_cast<uint32_t>(attribDescs.size());
    vertexInput.pVertexAttributeDescriptions = attribDescs.empty() ? nullptr : attribDescs.data();

    const RasterState* rasterState = description.graphics.rasterState;
    VkPipelineRasterizationStateCreateInfo rasterization = {};
    rasterization.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterization.depthClampEnable = rasterState && rasterState->depthClampEnable;
    rasterization.rasterizerDiscardEnable = VK_FALSE;
    rasterization.polygonMode = rasterState
        ? static_cast<VkPolygonMode>(rasterState->polygonMode)
        : VK_POLYGON_MODE_FILL;
    rasterization.cullMode = rasterState
        ? static_cast<VkCullModeFlags>(rasterState->cullMode)
        : VK_CULL_MODE_NONE;
    rasterization.frontFace = rasterState
        ? static_cast<VkFrontFace>(rasterState->frontFace)
        : VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterization.depthBiasEnable = rasterState && rasterState->depthBiasEnable;
    rasterization.depthBiasConstantFactor = rasterState ? rasterState->depthBiasConstantFactor : 0.0f;
    rasterization.depthBiasClamp = rasterState ? rasterState->depthBiasClamp : 0.0f;
    rasterization.depthBiasSlopeFactor = rasterState ? rasterState->depthBiasSlopFactor : 0.0f;
    rasterization.lineWidth = rasterState ? rasterState->lineWidth : 1.0f;

    VkPipelineTessellationStateCreateInfo tessellation = {};
    tessellation.sType = VK_STRUCTURE_TYPE_PIPELINE_TESSELLATION_STATE_CREATE_INFO;
    tessellation.patchControlPoints = description.graphics.tessellationState
        ? description.graphics.tessellationState->numControlPoints
        : 0;

    VkPipelineColorBlendAttachmentState blendAttachments[8] = {};
    const BlendState* blendState = description.graphics.blendState;
    if (description.graphics.numColorAttachments > 8)
    {
        R_ASSERT(false);
        return VK_NULL_HANDLE;
    }
    for (uint32_t i = 0; i < description.graphics.numColorAttachments; ++i)
    {
        blendAttachments[i].colorWriteMask = VK_COLOR_COMPONENT_R_BIT |
            VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        if (blendState)
        {
            const RenderTargetBlendState& attachment = blendState->attachments[i];
            blendAttachments[i].blendEnable = attachment.blendEnable;
            blendAttachments[i].srcColorBlendFactor = static_cast<VkBlendFactor>(attachment.srcColorBlendFactor);
            blendAttachments[i].dstColorBlendFactor = static_cast<VkBlendFactor>(attachment.dstColorBlendFactor);
            blendAttachments[i].colorBlendOp = static_cast<VkBlendOp>(attachment.colorBlendOp);
            blendAttachments[i].srcAlphaBlendFactor = static_cast<VkBlendFactor>(attachment.srcAlphaBlendFactor);
            blendAttachments[i].dstAlphaBlendFactor = static_cast<VkBlendFactor>(attachment.dstAlphaBlendFactor);
            blendAttachments[i].alphaBlendOp = static_cast<VkBlendOp>(attachment.alphaBlendOp);
            blendAttachments[i].colorWriteMask = static_cast<VkColorComponentFlags>(attachment.colorWriteMask);
        }
    }
    VkPipelineColorBlendStateCreateInfo colorBlend = {};
    colorBlend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlend.logicOpEnable = blendState && blendState->logicOpEnable;
    colorBlend.logicOp = blendState
        ? static_cast<VkLogicOp>(blendState->logicOp)
        : VK_LOGIC_OP_COPY;
    colorBlend.attachmentCount = description.graphics.numColorAttachments;
    colorBlend.pAttachments = description.graphics.numColorAttachments ? blendAttachments : nullptr;
    if (blendState)
    {
        for (uint32_t i = 0; i < 4; ++i)
            colorBlend.blendConstants[i] = blendState->blendConstants[i];
    }

    const DepthStencil* depthStencilState = description.graphics.depthStencilState;
    VkPipelineDepthStencilStateCreateInfo depthStencil = {};
    depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depthStencil.depthTestEnable = depthStencilState && depthStencilState->depthTestEnable;
    depthStencil.depthWriteEnable = depthStencilState && depthStencilState->depthWriteEnable;
    depthStencil.depthCompareOp = depthStencilState
        ? static_cast<VkCompareOp>(depthStencilState->depthCompareOp)
        : VK_COMPARE_OP_ALWAYS;
    depthStencil.depthBoundsTestEnable = depthStencilState && depthStencilState->depthBoundsTestEnable;
    depthStencil.stencilTestEnable = depthStencilState && depthStencilState->stencilTestEnable;
    if (depthStencilState)
    {
        const auto convertStencilState = [depthStencilState](const StencilOpState& state) {
            VkStencilOpState result = {};
            result.failOp = static_cast<VkStencilOp>(state.failOp);
            result.passOp = static_cast<VkStencilOp>(state.passOp);
            result.depthFailOp = static_cast<VkStencilOp>(state.depthFailOp);
            result.compareOp = static_cast<VkCompareOp>(state.compareOp);
            result.compareMask = depthStencilState->stencilReadMask;
            result.writeMask = depthStencilState->stencilWriteMask;
            result.reference = depthStencilState->stencilReference;
            return result;
        };
        depthStencil.front = convertStencilState(depthStencilState->front);
        depthStencil.back = convertStencilState(depthStencilState->back);
        depthStencil.minDepthBounds = depthStencilState->minDepthBounds;
        depthStencil.maxDepthBounds = depthStencilState->maxDepthBounds;
    }
    else
    {
        depthStencil.front = {};
        depthStencil.back = {};
        depthStencil.minDepthBounds = 0.0f;
        depthStencil.maxDepthBounds = 1.0f;
    }

    // Viewport and scissor are dynamic; only their counts are baked into the pipeline.
    VkPipelineViewportStateCreateInfo viewportState = {};
    viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1;
    viewportState.scissorCount = 1;

    const VkDynamicState dynamicStates[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dynamicState = {};
    dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamicState.dynamicStateCount = 2;
    dynamicState.pDynamicStates = dynamicStates;

    const SampleCount sampleCount = description.graphics.sampleCount;
    VkSampleCountFlagBits vkSampleCount = VK_SAMPLE_COUNT_1_BIT;
    if (sampleCount >= SampleCount_1 && sampleCount <= SampleCount_64)
        vkSampleCount = static_cast<VkSampleCountFlagBits>(1u << static_cast<uint32_t>(sampleCount));

    VkPipelineMultisampleStateCreateInfo multisample = {};
    multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisample.rasterizationSamples = vkSampleCount;
    multisample.sampleShadingEnable = VK_FALSE;
    multisample.minSampleShading = 1.0f;
    multisample.pSampleMask = nullptr;
    multisample.alphaToCoverageEnable = VK_FALSE;
    multisample.alphaToOneEnable = VK_FALSE;

    VkPipelineShaderStageCreateInfo shaderStages[5] = {};
    std::vector<VkShaderModule> shaderModules;
    auto addShaderStage = [&](const ShaderDescription& shader, VkShaderStageFlagBits stage) -> Bool {
        if (!shader.byteCode)
            return true;
        if (shader.byteCodeSizeBytes == 0 || shader.byteCodeSizeBytes % sizeof(uint32_t) != 0)
            return false;

        std::vector<uint32_t> codeWords(shader.byteCodeSizeBytes / sizeof(uint32_t));
        std::memcpy(codeWords.data(), shader.byteCode, shader.byteCodeSizeBytes);

        VkShaderModuleCreateInfo moduleCi = {};
        moduleCi.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        moduleCi.codeSize = shader.byteCodeSizeBytes;
        moduleCi.pCode = codeWords.data();
        VkShaderModule module = VK_NULL_HANDLE;
        VkResult moduleResult = vkCreateShaderModule(device, &moduleCi, nullptr, &module);
        if (moduleResult != VK_SUCCESS)
            return false;

        shaderModules.push_back(module);
        VkPipelineShaderStageCreateInfo& stageInfo = shaderStages[shaderModules.size() - 1];
        stageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stageInfo.stage = stage;
        stageInfo.module = module;
        stageInfo.pName = shader.entryPoint ? shader.entryPoint : "main";
        return true;
    };

    if (!addShaderStage(description.graphics.vs, VK_SHADER_STAGE_VERTEX_BIT) ||
        !addShaderStage(description.graphics.hs, VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT) ||
        !addShaderStage(description.graphics.ds, VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT) ||
        !addShaderStage(description.graphics.gs, VK_SHADER_STAGE_GEOMETRY_BIT) ||
        !addShaderStage(description.graphics.ps, VK_SHADER_STAGE_FRAGMENT_BIT) ||
        shaderModules.empty() ||
        ((description.graphics.hs.byteCode != nullptr) != (description.graphics.ds.byteCode != nullptr)) ||
        ((description.graphics.topology == Topology_PatchList) != (description.graphics.tessellationState != nullptr)))
    {
        for (VkShaderModule module : shaderModules)
            vkDestroyShaderModule(device, module, nullptr);
        R_ASSERT(false);
        return VK_NULL_HANDLE;
    }

    if (description.graphics.numColorAttachments > 8)
    {
        for (VkShaderModule module : shaderModules)
            vkDestroyShaderModule(device, module, nullptr);
        R_ASSERT(false);
        return VK_NULL_HANDLE;
    }

    VkFormat colorAttachmentFormats[8] = {};
    for (U32 i = 0; i < description.graphics.numColorAttachments; ++i)
    {
        colorAttachmentFormats[i] = getVulkanFormat(description.graphics.colorAttachmentFormats[i]);
        if (colorAttachmentFormats[i] == VK_FORMAT_UNDEFINED)
        {
            for (VkShaderModule module : shaderModules)
                vkDestroyShaderModule(device, module, nullptr);
            R_ASSERT(false);
            return VK_NULL_HANDLE;
        }
    }

    const VkFormat depthStencilFormat = getVulkanFormat(description.graphics.depthStencilFormat);
    VkPipelineRenderingCreateInfo renderingInfo = {};
    renderingInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    renderingInfo.colorAttachmentCount = description.graphics.numColorAttachments;
    renderingInfo.pColorAttachmentFormats = description.graphics.numColorAttachments ? colorAttachmentFormats : nullptr;
    renderingInfo.depthAttachmentFormat = depthStencilFormat;
    switch (description.graphics.depthStencilFormat)
    {
        case ResourceFormat_D24_Unorm_S8_Uint:
        case ResourceFormat_D32_Float_S8_Uint:
            renderingInfo.stencilAttachmentFormat = depthStencilFormat;
            break;
        default:
            renderingInfo.stencilAttachmentFormat = VK_FORMAT_UNDEFINED;
            break;
    }

    VkGraphicsPipelineCreateInfo pipelineCi = {};
    pipelineCi.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineCi.pNext = &renderingInfo;
    pipelineCi.stageCount = static_cast<uint32_t>(shaderModules.size());
    pipelineCi.pStages = shaderStages;
    pipelineCi.pVertexInputState = &vertexInput;
    pipelineCi.pInputAssemblyState = &inputAssembly;
    pipelineCi.pTessellationState = description.graphics.tessellationState ? &tessellation : nullptr;
    pipelineCi.pViewportState = &viewportState;
    pipelineCi.pRasterizationState = &rasterization;
    pipelineCi.pMultisampleState = &multisample;
    pipelineCi.pDepthStencilState = &depthStencil;
    pipelineCi.pColorBlendState = &colorBlend;
    pipelineCi.pDynamicState = &dynamicState;
    pipelineCi.layout = layout;
    pipelineCi.subpass = 0;
    pipelineCi.basePipelineHandle = VK_NULL_HANDLE;
    pipelineCi.basePipelineIndex = -1;

    VkResult result = vkCreateGraphicsPipelines(device, m_pipelineCache, 1, &pipelineCi, nullptr, &pipeline);
    for (VkShaderModule module : shaderModules)
        vkDestroyShaderModule(device, module, nullptr);
    R_ASSERT(result == VK_SUCCESS);
    if (result != VK_SUCCESS)
        return VK_NULL_HANDLE;

    return pipeline;
}

VkPipeline PipelineSystem::createMeshPipeline(VkDevice device, const PipelineDescription::Data& description, VkPipelineLayout layout)
{
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkPipelineShaderStageCreateInfo shaderStages[3] = {};
    std::vector<VkShaderModule> shaderModules;

    auto addShaderStage = [&](const ShaderDescription& shader, VkShaderStageFlagBits stage) -> Bool {
        if (!shader.byteCode)
            return true;
        if (shader.byteCodeSizeBytes == 0 || shader.byteCodeSizeBytes % sizeof(uint32_t) != 0)
            return false;

        std::vector<uint32_t> codeWords(shader.byteCodeSizeBytes / sizeof(uint32_t));
        std::memcpy(codeWords.data(), shader.byteCode, shader.byteCodeSizeBytes);

        VkShaderModuleCreateInfo moduleCi = {};
        moduleCi.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        moduleCi.codeSize = shader.byteCodeSizeBytes;
        moduleCi.pCode = codeWords.data();
        VkShaderModule module = VK_NULL_HANDLE;
        if (vkCreateShaderModule(device, &moduleCi, nullptr, &module) != VK_SUCCESS)
            return false;

        shaderModules.push_back(module);
        VkPipelineShaderStageCreateInfo& stageInfo = shaderStages[shaderModules.size() - 1];
        stageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stageInfo.stage = stage;
        stageInfo.module = module;
        stageInfo.pName = shader.entryPoint ? shader.entryPoint : "main";
        return true;
    };

    if (!addShaderStage(description.mesh.as, VK_SHADER_STAGE_TASK_BIT_EXT) ||
        !addShaderStage(description.mesh.ms, VK_SHADER_STAGE_MESH_BIT_EXT) ||
        !addShaderStage(description.mesh.ps, VK_SHADER_STAGE_FRAGMENT_BIT) ||
        !description.mesh.ms.byteCode || !description.mesh.ps.byteCode)
    {
        for (VkShaderModule module : shaderModules)
            vkDestroyShaderModule(device, module, nullptr);
        R_ASSERT(false);
        return VK_NULL_HANDLE;
    }

    const RasterState* rasterState = description.mesh.rasterState;
    VkPipelineRasterizationStateCreateInfo rasterization = {};
    rasterization.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterization.depthClampEnable = rasterState && rasterState->depthClampEnable;
    rasterization.rasterizerDiscardEnable = VK_FALSE;
    rasterization.polygonMode = rasterState ? static_cast<VkPolygonMode>(rasterState->polygonMode) : VK_POLYGON_MODE_FILL;
    rasterization.cullMode = rasterState ? static_cast<VkCullModeFlags>(rasterState->cullMode) : VK_CULL_MODE_NONE;
    rasterization.frontFace = rasterState ? static_cast<VkFrontFace>(rasterState->frontFace) : VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterization.depthBiasEnable = rasterState && rasterState->depthBiasEnable;
    rasterization.depthBiasConstantFactor = rasterState ? rasterState->depthBiasConstantFactor : 0.0f;
    rasterization.depthBiasClamp = rasterState ? rasterState->depthBiasClamp : 0.0f;
    rasterization.depthBiasSlopeFactor = rasterState ? rasterState->depthBiasSlopFactor : 0.0f;
    rasterization.lineWidth = rasterState ? rasterState->lineWidth : 1.0f;

    const SampleCount sampleCount = description.mesh.sampleCount;
    VkSampleCountFlagBits vkSampleCount = VK_SAMPLE_COUNT_1_BIT;
    if (sampleCount >= SampleCount_1 && sampleCount <= SampleCount_64)
        vkSampleCount = static_cast<VkSampleCountFlagBits>(1u << static_cast<uint32_t>(sampleCount));
    VkPipelineMultisampleStateCreateInfo multisample = {};
    multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisample.rasterizationSamples = vkSampleCount;
    multisample.minSampleShading = 1.0f;

    const DepthStencil* depthStencilState = description.mesh.depthStencilState;
    VkPipelineDepthStencilStateCreateInfo depthStencil = {};
    depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depthStencil.depthTestEnable = depthStencilState && depthStencilState->depthTestEnable;
    depthStencil.depthWriteEnable = depthStencilState && depthStencilState->depthWriteEnable;
    depthStencil.depthCompareOp = depthStencilState ? static_cast<VkCompareOp>(depthStencilState->depthCompareOp) : VK_COMPARE_OP_ALWAYS;
    depthStencil.depthBoundsTestEnable = depthStencilState && depthStencilState->depthBoundsTestEnable;
    depthStencil.stencilTestEnable = depthStencilState && depthStencilState->stencilTestEnable;
    depthStencil.minDepthBounds = depthStencilState ? depthStencilState->minDepthBounds : 0.0f;
    depthStencil.maxDepthBounds = depthStencilState ? depthStencilState->maxDepthBounds : 1.0f;
    if (depthStencilState)
    {
        const auto convertStencilState = [depthStencilState](const StencilOpState& state) {
            VkStencilOpState result = {};
            result.failOp = static_cast<VkStencilOp>(state.failOp);
            result.passOp = static_cast<VkStencilOp>(state.passOp);
            result.depthFailOp = static_cast<VkStencilOp>(state.depthFailOp);
            result.compareOp = static_cast<VkCompareOp>(state.compareOp);
            result.compareMask = depthStencilState->stencilReadMask;
            result.writeMask = depthStencilState->stencilWriteMask;
            result.reference = depthStencilState->stencilReference;
            return result;
        };
        depthStencil.front = convertStencilState(depthStencilState->front);
        depthStencil.back = convertStencilState(depthStencilState->back);
    }

    VkPipelineColorBlendAttachmentState blendAttachments[8] = {};
    if (description.mesh.numColorAttachments > 8)
    {
        for (VkShaderModule module : shaderModules)
            vkDestroyShaderModule(device, module, nullptr);
        R_ASSERT(false);
        return VK_NULL_HANDLE;
    }
    const BlendState* blendState = description.mesh.blendState;
    for (U32 i = 0; i < description.mesh.numColorAttachments; ++i)
    {
        blendAttachments[i].colorWriteMask = VK_COLOR_COMPONENT_R_BIT |
            VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        if (blendState)
        {
            const RenderTargetBlendState& attachment = blendState->attachments[i];
            blendAttachments[i].blendEnable = attachment.blendEnable;
            blendAttachments[i].srcColorBlendFactor = static_cast<VkBlendFactor>(attachment.srcColorBlendFactor);
            blendAttachments[i].dstColorBlendFactor = static_cast<VkBlendFactor>(attachment.dstColorBlendFactor);
            blendAttachments[i].colorBlendOp = static_cast<VkBlendOp>(attachment.colorBlendOp);
            blendAttachments[i].srcAlphaBlendFactor = static_cast<VkBlendFactor>(attachment.srcAlphaBlendFactor);
            blendAttachments[i].dstAlphaBlendFactor = static_cast<VkBlendFactor>(attachment.dstAlphaBlendFactor);
            blendAttachments[i].alphaBlendOp = static_cast<VkBlendOp>(attachment.alphaBlendOp);
            blendAttachments[i].colorWriteMask = static_cast<VkColorComponentFlags>(attachment.colorWriteMask);
        }
    }
    VkPipelineColorBlendStateCreateInfo colorBlend = {};
    colorBlend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlend.logicOpEnable = blendState && blendState->logicOpEnable;
    colorBlend.logicOp = blendState ? static_cast<VkLogicOp>(blendState->logicOp) : VK_LOGIC_OP_COPY;
    colorBlend.attachmentCount = description.mesh.numColorAttachments;
    colorBlend.pAttachments = description.mesh.numColorAttachments ? blendAttachments : nullptr;
    if (blendState)
    {
        for (uint32_t i = 0; i < 4; ++i)
            colorBlend.blendConstants[i] = blendState->blendConstants[i];
    }

    VkPipelineViewportStateCreateInfo viewportState = {};
    viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1;
    viewportState.scissorCount = 1;

    const VkDynamicState dynamicStates[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dynamicState = {};
    dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamicState.dynamicStateCount = 2;
    dynamicState.pDynamicStates = dynamicStates;

    VkFormat colorAttachmentFormats[8] = {};
    for (U32 i = 0; i < description.mesh.numColorAttachments; ++i)
    {
        colorAttachmentFormats[i] = getVulkanFormat(description.mesh.colorAttachmentFormats[i]);
        if (colorAttachmentFormats[i] == VK_FORMAT_UNDEFINED)
        {
            for (VkShaderModule module : shaderModules)
                vkDestroyShaderModule(device, module, nullptr);
            R_ASSERT(false);
            return VK_NULL_HANDLE;
        }
    }
    const VkFormat depthStencilFormat = getVulkanFormat(description.mesh.depthStencilFormat);
    VkPipelineRenderingCreateInfo renderingInfo = {};
    renderingInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    renderingInfo.colorAttachmentCount = description.mesh.numColorAttachments;
    renderingInfo.pColorAttachmentFormats = description.mesh.numColorAttachments ? colorAttachmentFormats : nullptr;
    renderingInfo.depthAttachmentFormat = depthStencilFormat;
    renderingInfo.stencilAttachmentFormat =
        description.mesh.depthStencilFormat == ResourceFormat_D24_Unorm_S8_Uint ||
        description.mesh.depthStencilFormat == ResourceFormat_D32_Float_S8_Uint
        ? depthStencilFormat : VK_FORMAT_UNDEFINED;

    VkGraphicsPipelineCreateInfo pipelineCi = {};
    pipelineCi.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineCi.pNext = &renderingInfo;
    pipelineCi.stageCount = static_cast<uint32_t>(shaderModules.size());
    pipelineCi.pStages = shaderStages;
    pipelineCi.pViewportState = &viewportState;
    pipelineCi.pRasterizationState = &rasterization;
    pipelineCi.pMultisampleState = &multisample;
    pipelineCi.pDepthStencilState = &depthStencil;
    pipelineCi.pColorBlendState = &colorBlend;
    pipelineCi.pDynamicState = &dynamicState;
    pipelineCi.layout = layout;
    pipelineCi.basePipelineHandle = VK_NULL_HANDLE;
    pipelineCi.basePipelineIndex = -1;

    VkResult result = vkCreateGraphicsPipelines(device, m_pipelineCache, 1, &pipelineCi, nullptr, &pipeline);
    for (VkShaderModule module : shaderModules)
        vkDestroyShaderModule(device, module, nullptr);
    R_ASSERT(result == VK_SUCCESS);
    return result == VK_SUCCESS ? pipeline : VK_NULL_HANDLE;
}
} // Vulkan
} // RenderApi
} // Recluse
