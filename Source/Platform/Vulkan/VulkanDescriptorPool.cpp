//
#pragma once

#include "VulkanCommon.hpp"
#include "VulkanAllocator.hpp"
#include "VulkanDescriptorPool.hpp"

#include <Recluse/Math/MathCommons.hpp>

namespace Recluse {
namespace RenderApi {
namespace Vulkan {

VkImageAspectFlags Descriptor::resolveImageAspectFlags(VkFormat originalFormat, ResourceFormat requestedFormat)
{
    VkImageAspectFlags aspect = Vulkan::getImageAspectFlags(originalFormat);
    switch (requestedFormat)
    {
        case Recluse::RenderApi::ResourceFormat_R24_Unorm_X8_Typeless:
            aspect = VK_IMAGE_ASPECT_DEPTH_BIT;
            break;
        case Recluse::RenderApi::ResourceFormat_X24_Typeless_S8_Uint:
            aspect = VK_IMAGE_ASPECT_STENCIL_BIT;
            break;
    }
    return aspect;
}

VkResult DescriptorPool::initialize(VkDevice device, const Description& description, DescriptorPoolType type)
{
    R_ASSERT(m_pool == VK_NULL_HANDLE);

    VkDescriptorPoolCreateInfo poolCi = { };
    poolCi.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolCi.maxSets = description.maxSets;
    poolCi.flags = type == DescriptorPoolType_Dynamic ? VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT :  0;
    
    static const uint kSize = 5;
    VkDescriptorPoolSize descriptorSizes[kSize];
    descriptorSizes[0].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    descriptorSizes[0].descriptorCount = description.numUniformBuffers;

    descriptorSizes[1].type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    descriptorSizes[1].descriptorCount = description.numStorageBuffers;
    
    descriptorSizes[2].type = VK_DESCRIPTOR_TYPE_SAMPLER;
    descriptorSizes[2].descriptorCount = description.numSamplers;
    
    descriptorSizes[3].type = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    descriptorSizes[3].descriptorCount = description.numStorageImages;
    
    descriptorSizes[4].type = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    descriptorSizes[4].descriptorCount = description.numSampledImages;

    poolCi.poolSizeCount = kSize;
    poolCi.pPoolSizes = descriptorSizes;

    VkResult result = vkCreateDescriptorPool(device, &poolCi, nullptr, &m_pool);
    if (result == VK_SUCCESS)
        m_type = type;
    return result;
}

VkResult DescriptorPool::release(VkDevice device)
{
    if (m_pool)
        vkDestroyDescriptorPool(device, m_pool, nullptr);
    m_pool = VK_NULL_HANDLE;
    return VK_SUCCESS;
}

DescriptorPool::~DescriptorPool()
{
}

DescriptorPool::DescriptorPool(DescriptorPool&& pool) noexcept
    : m_pool(pool.m_pool)
    , m_type(pool.m_type)
{
    pool.m_pool = VK_NULL_HANDLE;
}

DescriptorPool& DescriptorPool::operator=(DescriptorPool&& other) noexcept
{
    m_pool          = other.m_pool;
    m_type          = other.m_type;
    other.m_pool    = VK_NULL_HANDLE;
    return (*this);
}

VkResult DescriptorPool::allocate(VkDevice device, uint numSets, const VkDescriptorSetLayout* layouts, VkDescriptorSet* setsOut)
{
    R_ASSERT(m_pool != VK_NULL_HANDLE);
    if (numSets == 0) return VK_ERROR_INITIALIZATION_FAILED;
    VkDescriptorSetAllocateInfo info = { };
    info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    info.descriptorPool = m_pool;
    info.descriptorSetCount = numSets;
    info.pSetLayouts = layouts;
    info.pNext = nullptr;

    VkResult result = vkAllocateDescriptorSets(device, &info, setsOut);
    return result;
}

VkResult DescriptorPool::free(VkDevice device, uint numSets, VkDescriptorSet* sets)
{
    R_ASSERT(m_type == DescriptorPoolType_Dynamic);
    VkResult result = vkFreeDescriptorSets(device, m_pool, numSets, sets);
    
    return result;
}

VkResult DescriptorPool::reset(VkDevice device)
{
    R_ASSERT(m_pool != VK_NULL_HANDLE);
    VkResult result = vkResetDescriptorPool(device, m_pool, 0);
    return result;
}

DescriptorSetLayout::Id DescriptorSetLayoutSystem::createSetLayout(VkDevice device, const VkDescriptorSetLayoutBinding* layoutBinds, uint numBinds)
{
    for (const auto& entry : m_layouts)
    {
        if (entry.second.bindings.size() != numBinds)
            continue;
        bool equal = true;
        for (uint i = 0; i < numBinds; ++i)
        {
            const auto& a = entry.second.bindings[i];
            const auto& b = layoutBinds[i];
            if (a.binding != b.binding || a.descriptorType != b.descriptorType ||
                a.descriptorCount != b.descriptorCount || a.stageFlags != b.stageFlags ||
                a.pImmutableSamplers != b.pImmutableSamplers)
            {
                equal = false;
                break;
            }
        }
        if (equal)
            return entry.first;
    }

    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkDescriptorSetLayoutCreateInfo info = { };
    info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    info.bindingCount = numBinds;
    info.pBindings = layoutBinds;
    VkResult result = vkCreateDescriptorSetLayout(device, &info, nullptr, &setLayout);
    if (result != VK_SUCCESS)
        return 0;

    DescriptorSetLayout::Id id = m_nextId++;
    Entry entry = {};
    if (numBinds)
        entry.bindings.assign(layoutBinds, layoutBinds + numBinds);
    entry.layout = setLayout;
    m_layouts.emplace(id, std::move(entry));
    return id;
}

ResultCode DescriptorSetLayoutSystem::release(VkDevice device)
{
    for (auto it = m_layouts.begin(); it != m_layouts.end(); ++it)
    {
        vkDestroyDescriptorSetLayout(device, it->second.layout, nullptr);
    }
    m_layouts.clear();
    return RecluseResult_Ok;
}

VkDescriptorSetLayout DescriptorSetLayoutSystem::get(DescriptorSetLayout::Id id) const
{
    auto it = m_layouts.find(id);
    return it != m_layouts.end() ? it->second.layout : VK_NULL_HANDLE;
}

VkDescriptorType Descriptor::resolveType(DescriptorType bindType, ResourceViewDimension dimension)
{
    VkDescriptorType type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;

    switch (bindType) 
    {
        case DescriptorType_ConstantBuffer:         
            type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; 
            break;
        case DescriptorType_Sampler:                
            type = VK_DESCRIPTOR_TYPE_SAMPLER; 
            break;
        case DescriptorType_ShaderResource:
            if (dimension == ResourceViewDimension_Buffer)
                type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
#if defined(RECLUSE_RAYTRACING_HEADER)
            else if (dimension == ResourceViewDimension_RayTraceAccelerationStructure)
                type = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
#endif
            else
                type = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE; 
            break;
        case DescriptorType_UnorderedAccess:        
            if (dimension == ResourceViewDimension_Buffer)
                type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
#if defined(RECLUSE_RAYTRACING_HEADER)
            else if (dimension == ResourceViewDimension_RayTraceAccelerationStructure)
                type = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
#endif
            else
                type = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            break;
        default: break;
    }

    return type;
}
} // Vulkan
} // RenderApi
} // Recluse