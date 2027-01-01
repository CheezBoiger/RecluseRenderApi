//
#include "VulkanCopy.hpp"
#include "VulkanDevice.hpp"

#include <Shared/ResourceState.hpp>

#include <Recluse/Messaging.hpp>

namespace Recluse {
namespace RenderApi {
namespace Vulkan {
namespace {

// Size of a tightly packed image in a buffer. Zero if buffer copies are not supported for the format.
U64 packedImageSizeBytes(const Resource::Description& description)
{
    U64 blockBytes = 0;
    U64 blockExtent = 1;
    switch (getVulkanFormat(description.format))
    {
        case VK_FORMAT_R8_UINT:
            blockBytes = 1; break;
        case VK_FORMAT_D16_UNORM:
            blockBytes = 2; break;
        case VK_FORMAT_R8G8B8A8_UNORM:
        case VK_FORMAT_A2B10G10R10_UNORM_PACK32:
        case VK_FORMAT_A2R10G10B10_UNORM_PACK32:
        case VK_FORMAT_B8G8R8A8_UNORM:
        case VK_FORMAT_B8G8R8A8_SRGB:
        case VK_FORMAT_B10G11R11_UFLOAT_PACK32:
        case VK_FORMAT_R16G16_SFLOAT:
        case VK_FORMAT_R32_SFLOAT:
        case VK_FORMAT_R32_UINT:
        case VK_FORMAT_R32_SINT:
        case VK_FORMAT_D32_SFLOAT:
            blockBytes = 4; break;
        case VK_FORMAT_R16G16B16A16_SFLOAT:
        case VK_FORMAT_R32G32_SFLOAT:
        case VK_FORMAT_R32G32_UINT:
            blockBytes = 8; break;
        case VK_FORMAT_R32G32B32_SFLOAT:
            blockBytes = 12; break;
        case VK_FORMAT_R32G32B32A32_SFLOAT:
        case VK_FORMAT_R32G32B32A32_UINT:
            blockBytes = 16; break;
        case VK_FORMAT_BC1_RGBA_UNORM_BLOCK:
        case VK_FORMAT_BC4_UNORM_BLOCK:
            blockBytes = 8; blockExtent = 4; break;
        case VK_FORMAT_BC2_UNORM_BLOCK:
        case VK_FORMAT_BC3_UNORM_BLOCK:
        case VK_FORMAT_BC5_UNORM_BLOCK:
        case VK_FORMAT_BC7_UNORM_BLOCK:
            blockBytes = 16; blockExtent = 4; break;
        default:
            return 0;
    }
    return ((description.width + blockExtent - 1) / blockExtent) *
        ((description.height + blockExtent - 1) / blockExtent) * description.depthOrArraySize * blockBytes;
}

// Make the results visible to the CPU, if the buffer can be mapped.
void makeHostReadable(VkCommandBuffer commandBuffer, const VulkanResource* buffer)
{
    if (!buffer->getMemory().mappedData)
        return;
    VkMemoryBarrier barrier = { };
    barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
        0, 1, &barrier, 0, nullptr, 0, nullptr);
}

VkImageSubresourceLayers subresourceLayers(const VulkanResource* image)
{
    VkImageSubresourceLayers layers = { };
    layers.aspectMask = getImageAspectFlags(image->getDefaultViewFormat());
    layers.layerCount = image->getDescription().depthOrArraySize;
    return layers;
}

void transitionImage(VkCommandBuffer commandBuffer, VulkanResource* image,
    VkImageLayout oldLayout, VkImageLayout newLayout)
{
    VkImageMemoryBarrier barrier = { };
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    barrier.oldLayout = oldLayout;
    barrier.newLayout = newLayout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image->getAs<VkImage>();
    barrier.subresourceRange.aspectMask = getImageAspectFlags(image->getDefaultViewFormat());
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = image->getDescription().depthOrArraySize;
    vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
        0, 0, nullptr, 0, nullptr, 1, &barrier);
}

// Orders an immediate copy against the work submitted before it, or after it.
void fullBarrier(VkCommandBuffer commandBuffer, bool beforeCopy)
{
    VkMemoryBarrier barrier = { };
    barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    barrier.srcAccessMask = beforeCopy ? VK_ACCESS_MEMORY_WRITE_BIT : VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    vkCmdPipelineBarrier(commandBuffer,
        beforeCopy ? VK_PIPELINE_STAGE_ALL_COMMANDS_BIT : VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &barrier, 0, nullptr, 0, nullptr);
}
} // namespace

bool recordBufferCopy(VkCommandBuffer commandBuffer, VulkanResource* destination, VulkanResource* source,
    U64 sizeBytes, U64 destinationOffset, U64 sourceOffset)
{
    if (destination == source || !destination->isBuffer() || !source->isBuffer())
    {
        R_ERROR("Vulkan", "Buffer copies require two different buffers.");
        return false;
    }
    const U64 sourceSize = source->getDescription().width;
    const U64 destinationSize = destination->getDescription().width;
    if (!sizeBytes && sourceOffset < sourceSize)
        sizeBytes = sourceSize - sourceOffset;
    if (!sizeBytes || sourceOffset > sourceSize || sizeBytes > sourceSize - sourceOffset ||
        destinationOffset > destinationSize || sizeBytes > destinationSize - destinationOffset)
    {
        R_ERROR("Vulkan", "Buffer copy is out of bounds.");
        return false;
    }
    const VkBufferCopy region = { sourceOffset, destinationOffset, sizeBytes };
    vkCmdCopyBuffer(commandBuffer, source->getAs<VkBuffer>(), destination->getAs<VkBuffer>(), 1, &region);
    makeHostReadable(commandBuffer, destination);
    return true;
}

bool recordResourceCopy(VkCommandBuffer commandBuffer, VulkanResource* destination, VulkanResource* source)
{
    if (destination == source)
    {
        R_ERROR("Vulkan", "Cannot copy a resource to itself.");
        return false;
    }
    if (source->isBuffer() && destination->isBuffer())
        return recordBufferCopy(commandBuffer, destination, source, 0, 0, 0);

    const Resource::Description& from = source->getDescription();
    const Resource::Description& to = destination->getDescription();
    if (source->isImage() && destination->isImage())
    {
        if (from.width != to.width || from.height != to.height || from.depthOrArraySize != to.depthOrArraySize ||
            source->getDefaultViewFormat() != destination->getDefaultViewFormat())
        {
            R_ERROR("Vulkan", "Image copies require matching dimensions and formats.");
            return false;
        }
        VkImageCopy region = { };
        region.srcSubresource = subresourceLayers(source);
        region.dstSubresource = subresourceLayers(destination);
        region.extent = { from.width, from.height, 1 };
        vkCmdCopyImage(commandBuffer, source->getAs<VkImage>(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            destination->getAs<VkImage>(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        return true;
    }

    VulkanResource* image = source->isImage() ? source : destination;
    VulkanResource* buffer = source->isImage() ? destination : source;
    const U64 imageSizeBytes = packedImageSizeBytes(image->getDescription());
    if (!image->isImage() || !buffer->isBuffer() || !imageSizeBytes ||
        buffer->getDescription().width < imageSizeBytes)
    {
        R_ERROR("Vulkan", "Unsupported image format, or the buffer is too small for the image.");
        return false;
    }
    VkBufferImageCopy region = { };
    region.imageSubresource = subresourceLayers(image);
    region.imageExtent = { image->getDescription().width, image->getDescription().height, 1 };
    if (image == destination)
    {
        vkCmdCopyBufferToImage(commandBuffer, buffer->getAs<VkBuffer>(), image->getAs<VkImage>(),
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    }
    else
    {
        vkCmdCopyImageToBuffer(commandBuffer, image->getAs<VkImage>(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            buffer->getAs<VkBuffer>(), 1, &region);
        makeHostReadable(commandBuffer, buffer);
    }
    return true;
}

ResultCode VulkanDevice::submitImmediate(const std::function<bool(VkCommandBuffer)>& record)
{
    // Graphics first, as it is the only queue type which can copy depth images.
    VkQueue queue = m_graphicsQueue;
    uint32_t familyIndex = m_queueIndices.graphics.familyIndex;
    if (!queue)
    {
        queue = m_computeQueue;
        familyIndex = m_queueIndices.compute.familyIndex;
    }
    if (!queue)
    {
        queue = m_copyQueue;
        familyIndex = m_queueIndices.copy.familyIndex;
    }
    if (!queue)
        return RecluseResult_Failed;

    VkCommandPool pool = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
    ResultCode resultCode = RecluseResult_Failed;

    VkCommandPoolCreateInfo poolInfo = { };
    poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    poolInfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    poolInfo.queueFamilyIndex = familyIndex;
    VkFenceCreateInfo fenceInfo = { };
    fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;

    if (vkCreateCommandPool(m_device, &poolInfo, nullptr, &pool) == VK_SUCCESS &&
        vkCreateFence(m_device, &fenceInfo, nullptr, &fence) == VK_SUCCESS)
    {
        VkCommandBufferAllocateInfo allocateInfo = { };
        allocateInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        allocateInfo.commandPool = pool;
        allocateInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocateInfo.commandBufferCount = 1;
        VkCommandBufferBeginInfo beginInfo = { };
        beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;

        if (vkAllocateCommandBuffers(m_device, &allocateInfo, &commandBuffer) == VK_SUCCESS &&
            vkBeginCommandBuffer(commandBuffer, &beginInfo) == VK_SUCCESS &&
            record(commandBuffer) &&
            vkEndCommandBuffer(commandBuffer) == VK_SUCCESS)
        {
            VkSubmitInfo submitInfo = { };
            submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
            submitInfo.commandBufferCount = 1;
            submitInfo.pCommandBuffers = &commandBuffer;
            VkResult result = VK_SUCCESS;
            {
                std::lock_guard<std::mutex> lock(m_queueMutex);
                result = vkQueueSubmit(queue, 1, &submitInfo, fence);
            }
            if (result == VK_SUCCESS)
                result = vkWaitForFences(m_device, 1, &fence, VK_TRUE, UINT64_MAX);
            if (result == VK_SUCCESS)
                resultCode = RecluseResult_Ok;
            else
                R_ERROR("Vulkan", "Immediate submission failed (VkResult %d).", result);
        }
    }

    vkDestroyFence(m_device, fence, nullptr);
    vkDestroyCommandPool(m_device, pool, nullptr);
    return resultCode;
}

ResultCode VulkanDevice::copyBuffer(Resource* destination, Resource* source, U64 sizeBytes,
    U64 destinationOffset, U64 sourceOffset)
{
    if (!ownsResource(destination) || !ownsResource(source))
        return RecluseResult_NotFound;
    return submitImmediate([&](VkCommandBuffer commandBuffer)
        {
            fullBarrier(commandBuffer, true);
            if (!recordBufferCopy(commandBuffer, static_cast<VulkanResource*>(destination),
                    static_cast<VulkanResource*>(source), sizeBytes, destinationOffset, sourceOffset))
                return false;
            fullBarrier(commandBuffer, false);
            return true;
        });
}

ResultCode VulkanDevice::copyResource(Resource* destination, Resource* source)
{
    if (!ownsResource(destination) || !ownsResource(source))
        return RecluseResult_NotFound;

    struct Image
    {
        VulkanResource* resource;
        VkImageLayout   copyLayout;
        ResourceState   copyState;
        ResourceState   previousState;
    };
    std::vector<Image> images;
    VulkanResource* nativeDestination = static_cast<VulkanResource*>(destination);
    VulkanResource* nativeSource = static_cast<VulkanResource*>(source);
    if (nativeSource->isImage())
        images.push_back({ nativeSource, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            ResourceState_CopySource, source->getResourceState() });
    if (nativeDestination->isImage() && destination != source)
        images.push_back({ nativeDestination, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            ResourceState_CopyDestination, destination->getResourceState() });

    const ResultCode result = submitImmediate([&](VkCommandBuffer commandBuffer)
        {
            fullBarrier(commandBuffer, true);
            for (const Image& image : images)
                transitionImage(commandBuffer, image.resource,
                    getImageLayout(image.previousState), image.copyLayout);
            if (!recordResourceCopy(commandBuffer, nativeDestination, nativeSource))
                return false;
            // Images that were never used have no layout to return to, so they stay as they are.
            for (const Image& image : images)
                if (getImageLayout(image.previousState) != VK_IMAGE_LAYOUT_UNDEFINED)
                    transitionImage(commandBuffer, image.resource,
                        image.copyLayout, getImageLayout(image.previousState));
            fullBarrier(commandBuffer, false);
            return true;
        });

    if (result == RecluseResult_Ok)
    {
        for (const Image& image : images)
            if (getImageLayout(image.previousState) == VK_IMAGE_LAYOUT_UNDEFINED)
                Database::setResourceState(image.resource->getId(), image.copyState);
    }
    return result;
}
} // Vulkan
} // RenderApi
} // Recluse
