//
#include "VulkanCommon.hpp"

namespace Recluse {
namespace RenderApi {
namespace Vulkan {

VkFormat getVulkanFormat(ResourceFormat format) 
{
    switch (format) 
    {
        case ResourceFormat_R10G10B10A2_Unorm:
            return VK_FORMAT_A2B10G10R10_UNORM_PACK32;
        case ResourceFormat_B10G10R10A2_Unorm:
            return VK_FORMAT_A2R10G10B10_UNORM_PACK32;
        case ResourceFormat_B8G8R8A8_Srgb:
            return VK_FORMAT_B8G8R8A8_SRGB;
        case ResourceFormat_R8G8B8A8_Unorm:
            return VK_FORMAT_R8G8B8A8_UNORM;
        case ResourceFormat_R16G16B16A16_Float:
            return VK_FORMAT_R16G16B16A16_SFLOAT;
        case ResourceFormat_R11G11B10_Float:
            return VK_FORMAT_B10G11R11_UFLOAT_PACK32;
        case ResourceFormat_D32_Float:
            return VK_FORMAT_D32_SFLOAT;
        case ResourceFormat_R32_Float:
            return VK_FORMAT_R32_SFLOAT;
        case ResourceFormat_D24_Unorm_S8_Uint:
            return VK_FORMAT_D24_UNORM_S8_UINT;
        case ResourceFormat_R16G16_Float:
            return VK_FORMAT_R16G16_SFLOAT;
        case ResourceFormat_R32G32B32A32_Float:
            return VK_FORMAT_R32G32B32A32_SFLOAT;
        case ResourceFormat_R32G32B32A32_Uint:
            return VK_FORMAT_R32G32B32A32_UINT;
        case ResourceFormat_R32G32_Float:
            return VK_FORMAT_R32G32_SFLOAT;
        case ResourceFormat_R32G32_Uint:
            return VK_FORMAT_R32G32_UINT;
        case ResourceFormat_D32_Float_S8_Uint:
            return VK_FORMAT_D32_SFLOAT_S8_UINT;
        case ResourceFormat_R8_Uint:
            return VK_FORMAT_R8_UINT;
        case ResourceFormat_B8G8R8A8_Unorm:
            return VK_FORMAT_B8G8R8A8_UNORM;
        case ResourceFormat_R32G32B32_Float:
            return VK_FORMAT_R32G32B32_SFLOAT;
        case ResourceFormat_R32_Uint:
            return VK_FORMAT_R32_UINT;
        case ResourceFormat_R32_Int:
            return VK_FORMAT_R32_SINT;
        case ResourceFormat_BC1_Unorm:
            return VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
        case ResourceFormat_BC2_Unorm:
            return VK_FORMAT_BC2_UNORM_BLOCK;
        case ResourceFormat_BC3_Unorm:
            return VK_FORMAT_BC3_UNORM_BLOCK;
        case ResourceFormat_BC4_Unorm:
            return VK_FORMAT_BC4_UNORM_BLOCK;
        case ResourceFormat_BC5_Unorm:
            return VK_FORMAT_BC5_UNORM_BLOCK;
        case ResourceFormat_BC7_Unorm:
            return VK_FORMAT_BC7_UNORM_BLOCK;
        case ResourceFormat_R24_Unorm_X8_Typeless:
            return VK_FORMAT_D24_UNORM_S8_UINT;
        case ResourceFormat_X24_Typeless_S8_Uint:
            return VK_FORMAT_D24_UNORM_S8_UINT;
        case ResourceFormat_D16_Unorm:
            return VK_FORMAT_D16_UNORM;
        default:
            return VK_FORMAT_UNDEFINED;
    }
}


ResourceFormat getResourceFormat(VkFormat format)
{
    switch (format)
    {
        case VK_FORMAT_A2B10G10R10_UNORM_PACK32:
            return ResourceFormat_R10G10B10A2_Unorm;
        case VK_FORMAT_A2R10G10B10_UNORM_PACK32:
            return ResourceFormat_B10G10R10A2_Unorm;
        case VK_FORMAT_R8G8B8A8_UNORM:
            return ResourceFormat_R8G8B8A8_Unorm;
        case VK_FORMAT_R16G16B16A16_SFLOAT:
            return ResourceFormat_R16G16B16A16_Float;
        case VK_FORMAT_B10G11R11_UFLOAT_PACK32:
            return ResourceFormat_R11G11B10_Float;
        case VK_FORMAT_D32_SFLOAT:
            return ResourceFormat_D32_Float;
        case VK_FORMAT_R32_SFLOAT:
            return ResourceFormat_R32_Float;
        case VK_FORMAT_D24_UNORM_S8_UINT:
            return ResourceFormat_D24_Unorm_S8_Uint;
        case VK_FORMAT_D32_SFLOAT_S8_UINT:
            return ResourceFormat_D32_Float_S8_Uint;
        case VK_FORMAT_R16G16_SFLOAT:
            return ResourceFormat_R16G16_Float;
        case VK_FORMAT_B8G8R8A8_SRGB:
            return ResourceFormat_B8G8R8A8_Srgb;
        case VK_FORMAT_R32G32B32A32_SFLOAT:
            return ResourceFormat_R32G32B32A32_Float;
        case VK_FORMAT_R32G32B32A32_UINT:
            return ResourceFormat_R32G32B32A32_Uint;
        case VK_FORMAT_R8_UINT:
            return ResourceFormat_R8_Uint;
        case VK_FORMAT_R32G32_SFLOAT:
            return ResourceFormat_R32G32_Float;
        case VK_FORMAT_R32G32_UINT:
            return ResourceFormat_R32G32_Uint;
        case VK_FORMAT_R16_UINT:
            return ResourceFormat_R16_Uint;
        case VK_FORMAT_R16_SFLOAT:
            return ResourceFormat_R16_Uint;
        case VK_FORMAT_B8G8R8A8_UNORM:
            return ResourceFormat_B8G8R8A8_Unorm;
        case VK_FORMAT_R32G32B32_SFLOAT:
            return ResourceFormat_R32G32B32_Float;
        case VK_FORMAT_R32_UINT:
            return ResourceFormat_R32_Uint;
        case VK_FORMAT_R32_SINT:
            return ResourceFormat_R32_Int;
        case VK_FORMAT_D16_UNORM:
            return ResourceFormat_D16_Unorm;
        case VK_FORMAT_BC1_RGBA_UNORM_BLOCK:
            return ResourceFormat_BC1_Unorm;
        case VK_FORMAT_BC2_UNORM_BLOCK:
            return ResourceFormat_BC2_Unorm;
        case VK_FORMAT_BC3_UNORM_BLOCK:
            return ResourceFormat_BC3_Unorm;
        case VK_FORMAT_BC4_UNORM_BLOCK:
            return ResourceFormat_BC4_Unorm;
        case VK_FORMAT_BC5_UNORM_BLOCK:
            return ResourceFormat_BC5_Unorm;
        case VK_FORMAT_BC7_UNORM_BLOCK:
            return ResourceFormat_BC7_Unorm;
        default:
            return ResourceFormat_Unknown;
    }
}


uint getElementSizeBytes(VkFormat format)
{
    switch (format)
    {
        case VK_FORMAT_A2B10G10R10_UNORM_PACK32:
        case VK_FORMAT_A2R10G10B10_UNORM_PACK32:
            return 4;
        case VK_FORMAT_R8G8B8A8_UNORM:
        case VK_FORMAT_B8G8R8A8_SRGB:
        case VK_FORMAT_B8G8R8A8_UNORM:
            return 4;
        case VK_FORMAT_R16G16B16A16_SFLOAT:
            return 8;
        case VK_FORMAT_D32_SFLOAT:
            return 4;
        case VK_FORMAT_R32_SFLOAT:
            return 4;
        case VK_FORMAT_D24_UNORM_S8_UINT:
            return 4;
        case VK_FORMAT_D32_SFLOAT_S8_UINT:
            return 5;
        case VK_FORMAT_R16G16_SFLOAT:
            return 4;
        case VK_FORMAT_R32G32B32A32_SFLOAT:
            return 16;
        case VK_FORMAT_R32G32B32A32_UINT:
            return 16;
        case VK_FORMAT_R32G32_SFLOAT:
            return 8;
        case VK_FORMAT_R32G32_UINT:
            return 8;
        case VK_FORMAT_R16_UINT:
            return 2;
        case VK_FORMAT_R16_SFLOAT:
            return 2;
        case VK_FORMAT_R8G8_UINT:
            return 2;
        case VK_FORMAT_R8G8_SINT:
            return 2;
        case VK_FORMAT_R8G8_UNORM:
            return 2;
        case VK_FORMAT_R8G8_SRGB:
            return 2;
        case VK_FORMAT_R32G32B32_SFLOAT:
            return 12;
        case VK_FORMAT_R32_UINT:
            return 4;
        case VK_FORMAT_R32_SINT:
            return 4;
        case VK_FORMAT_D16_UNORM:
            return 2;
        case VK_FORMAT_R8_UNORM:
        case VK_FORMAT_R8_UINT:
        case VK_FORMAT_R8_SINT:
        case VK_FORMAT_R8_SRGB:
            return 1;
        case VK_FORMAT_BC1_RGBA_UNORM_BLOCK:
        case VK_FORMAT_BC2_UNORM_BLOCK:
        case VK_FORMAT_BC3_UNORM_BLOCK:
        case VK_FORMAT_BC4_UNORM_BLOCK:
        case VK_FORMAT_BC5_UNORM_BLOCK:
        case VK_FORMAT_BC7_UNORM_BLOCK:
            return 16;
        default:
            return 1;
    }
    return 0;
}

VkImageLayout getImageLayout(ResourceState state)
{
    switch (state) 
    {
        case ResourceState_Common:                 return VK_IMAGE_LAYOUT_GENERAL;
        case ResourceState_UnorderedAccess:        return VK_IMAGE_LAYOUT_GENERAL;
        case ResourceState_ShaderResource:         return VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        case ResourceState_CopyDestination:        return VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        case ResourceState_CopySource:             return VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        case ResourceState_RenderTarget:           return VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        case ResourceState_DepthStencilReadOnly:   return VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        case ResourceState_DepthStencilWrite:      return VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        case ResourceState_Present:                return VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        default: return VK_IMAGE_LAYOUT_UNDEFINED;
    }
}

VkImageAspectFlags       getImageAspectFlags(VkFormat format)
{
    VkImageAspectFlags flags = VK_IMAGE_ASPECT_COLOR_BIT; 
    // If we have depth and stencil, check here.
    switch (format)
    {
        case VK_FORMAT_X8_D24_UNORM_PACK32:
        case VK_FORMAT_D16_UNORM:
        case VK_FORMAT_D32_SFLOAT:
            flags = VK_IMAGE_ASPECT_DEPTH_BIT;
            break;
        case VK_FORMAT_D32_SFLOAT_S8_UINT:
        case VK_FORMAT_D24_UNORM_S8_UINT:
        case VK_FORMAT_D16_UNORM_S8_UINT:
            flags = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
            break;
        case VK_FORMAT_S8_UINT:
            flags = VK_IMAGE_ASPECT_STENCIL_BIT;
            break;
    }

    return flags;
}

VkImageViewType          getViewTypeFromDimension(ResourceViewDimension dimension)
{
    switch (dimension)
    {
        case ResourceViewDimension_1D: return VK_IMAGE_VIEW_TYPE_1D;
        case ResourceViewDimension_1DArray: return VK_IMAGE_VIEW_TYPE_1D_ARRAY;
        case ResourceViewDimension_2D: return VK_IMAGE_VIEW_TYPE_2D;
        case ResourceViewDimension_2DArray: return VK_IMAGE_VIEW_TYPE_2D_ARRAY;
        case ResourceViewDimension_3D: return VK_IMAGE_VIEW_TYPE_3D;
        case ResourceViewDimension_Cube: return VK_IMAGE_VIEW_TYPE_CUBE;
        case ResourceViewDimension_CubeArray: return VK_IMAGE_VIEW_TYPE_CUBE_ARRAY;
        default: return VK_IMAGE_VIEW_TYPE_MAX_ENUM;
    }
}

VkAttachmentLoadOp       getAttachmentLoadOp(LoadOp loadOp)
{
    switch (loadOp)
    {
    case LoadOp_Load: return VK_ATTACHMENT_LOAD_OP_LOAD;
    case LoadOp_Clear: return VK_ATTACHMENT_LOAD_OP_CLEAR;
    case LoadOp_Discard: 
    default:
        return VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    }
}
VkAttachmentStoreOp      getAttachmentStoreOp(StoreOp storeOp)
{
    switch (storeOp)
    {
        case StoreOp_Store: return VK_ATTACHMENT_STORE_OP_STORE;
        case StoreOp_Discard: 
        default:
            return VK_ATTACHMENT_STORE_OP_DONT_CARE;
    }
}
} // Vulkan
} // RenderApi 
} // Recluse