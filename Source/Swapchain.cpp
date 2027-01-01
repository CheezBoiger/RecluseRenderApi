//
#include <Recluse/RenderApi/Swapchain.hpp>

#include "Shared/ResourceState.hpp"
#include <Recluse/Messaging.hpp>
#include <cmath>

namespace Recluse {
namespace RenderApi {

Bool Swapchain::isHdrFormatPair(ResourceFormat format, ColorSpace space)
{
    return (space == ColorSpace_Hdr10 &&
        (format == ResourceFormat_R10G10B10A2_Unorm || format == ResourceFormat_B10G10R10A2_Unorm)) ||
        (space == ColorSpace_ScRgb && format == ResourceFormat_R16G16B16A16_Float);
}

Bool Swapchain::isSdrFormatPair(ResourceFormat format, ColorSpace space)
{
    return space == ColorSpace_Srgb && (format == ResourceFormat_R8G8B8A8_Unorm ||
        format == ResourceFormat_B8G8R8A8_Unorm || format == ResourceFormat_B8G8R8A8_Srgb);
}

Bool Swapchain::selectSurfaceFormat(const Description& request, const Capabilities& capabilities,
    SurfaceFormat& selected, Bool& fellBack)
{
    selected = {};
    fellBack = false;
    const ColorSpace space = request.colorSpace == ColorSpace_Unknown ? ColorSpace_Srgb : request.colorSpace;
    const bool hdr = space == ColorSpace_Hdr10 || space == ColorSpace_ScRgb;
    if ((space != ColorSpace_Srgb && !hdr) ||
        (hdr && !isHdrFormatPair(request.format, space)) ||
        request.format < ResourceFormat_Unknown || request.format > ResourceFormat_B10G10R10A2_Unorm)
        return false;
    for (const auto& candidate : capabilities.formats)
    {
        if (request.format != ResourceFormat_Unknown && candidate.format == request.format &&
            candidate.colorSpace == space)
        {
            selected = candidate;
            return true;
        }
    }
    if (hdr && !request.allowSdrFallback)
        return false;
    for (const auto& candidate : capabilities.formats)
    {
        if (isSdrFormatPair(candidate.format, candidate.colorSpace))
        {
            selected = candidate;
            fellBack = hdr;
            return true;
        }
    }
    return false;
}

Bool Swapchain::validateHdrMetadata(const HdrMetadata& metadata)
{
    const auto validChromaticity = [](const F32* xy) {
        return std::isfinite(xy[0]) && std::isfinite(xy[1]) &&
            xy[0] >= 0 && xy[1] > 0 && xy[0] + xy[1] <= 1;
    };
    return validChromaticity(metadata.redPrimary) && validChromaticity(metadata.greenPrimary) &&
        validChromaticity(metadata.bluePrimary) && validChromaticity(metadata.whitePoint) &&
        std::isfinite(metadata.maxLuminance) && std::isfinite(metadata.minLuminance) &&
        std::isfinite(metadata.maxContentLightLevel) && std::isfinite(metadata.maxFrameAverageLightLevel) &&
        metadata.minLuminance >= 0 && metadata.maxLuminance > metadata.minLuminance &&
        metadata.maxLuminance <= 10000 && metadata.maxContentLightLevel >= 0 &&
        metadata.maxContentLightLevel <= 10000 && metadata.maxFrameAverageLightLevel >= 0 &&
        metadata.maxFrameAverageLightLevel <= metadata.maxContentLightLevel;
}

ResultCode Swapchain::setHdrMetadata(const HdrMetadata&)
{
    R_ERROR("RenderApi", "HDR metadata is not supported by this backend.");
    return RecluseResult_Failed;
}

ResultCode Swapchain::rebuild(const Swapchain::Description& description)
{
    ResultCode result = onRebuild(description);
    if (result == RecluseResult_Ok)
    {
        const Description actual = getDescription();
        for (uint idx = 0; idx < actual.numFrames; ++idx)
        {
            Resource* swapchainResource = backBuffer(idx);
            if (!swapchainResource)
            {
                R_ERROR("RenderApi", "Rebuilt swapchain has an unavailable backbuffer.");
                return RecluseResult_Failed;
            }
            Database::setResourceState(swapchainResource->getId(), ResourceState_Unknown);
        }
    }
    return result;
}
} // RenderApi
} // Recluse