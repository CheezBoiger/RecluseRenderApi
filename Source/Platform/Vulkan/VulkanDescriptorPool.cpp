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

ResultCode DescriptorPool::initialize(VkDevice device, const Description& description, DescriptorPoolType type)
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
    return result == VK_SUCCESS ? RecluseResult_Ok : RecluseResult_Failed;
}

ResultCode DescriptorPool::release(VkDevice device)
{
    if (m_pool)
        vkDestroyDescriptorPool(device, m_pool, nullptr);
    m_pool = VK_NULL_HANDLE;
    return RecluseResult_Ok;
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

ResultCode DescriptorPool::allocate(VkDevice device, uint numSets, VkDescriptorSetLayout* layouts, VkDescriptorSet* setsOut)
{
    R_ASSERT(m_pool != VK_NULL_HANDLE);
    if (numSets == 0) return RecluseResult_InvalidArgs;
    VkDescriptorSetAllocateInfo info = { };
    info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    info.descriptorPool = m_pool;
    info.descriptorSetCount = numSets;
    info.pSetLayouts = layouts;
    info.pNext = nullptr;

    VkResult result = vkAllocateDescriptorSets(device, &info, setsOut);
    return result == VK_SUCCESS ? RecluseResult_Ok : RecluseResult_Failed;
}

ResultCode DescriptorPool::free(VkDevice device, uint numSets, VkDescriptorSet* sets)
{
    R_ASSERT(m_type == DescriptorPoolType_Dynamic);
    VkResult result = vkFreeDescriptorSets(device, m_pool, numSets, sets);
    
    return result == VK_SUCCESS ? RecluseResult_Ok : RecluseResult_Failed;
}

ResultCode DescriptorPool::reset(VkDevice device)
{
    R_ASSERT(m_pool != VK_NULL_HANDLE);
    VkResult result = vkResetDescriptorPool(device, m_pool, 0);
    return result == VK_SUCCESS ? RecluseResult_Ok : RecluseResult_Failed;
}
} // Vulkan
} // RenderApi
} // Recluse