#ifndef RECLUSE_RENDER_API_RENDER_SWAPCHAIN_HPP
#define RECLUSE_RENDER_API_RENDER_SWAPCHAIN_HPP

#pragma once

#include <Recluse/Types.hpp>

#include <Recluse/RenderApi/Common.hpp>
#include <Recluse/RenderApi/Queue.hpp>

#include <RecluseRenderApi_exports.hpp>
#include <vector>

namespace Recluse {
namespace RenderApi {

class Resource;

class Swapchain : public IApiObject
{
public:
    enum PresentMode
    {
        PresentMode_Immediate,
        PresentMode_NoVSync = PresentMode_Immediate,
        // Vertical Synchronization
        PresentMode_VSync,
        PresentMode_DoubleBuffering = PresentMode_VSync,
        PresentMode_TripleBuffering
    };

    struct Description
    {
        uint                renderWidth;    // The width of the swapchain image.
        uint                renderHeight;   // The height of the swapchain image.
        ResourceFormat      format;         // Format for the swapchain.
        ColorSpace          colorSpace;     // Desired color space.
        uint                numFrames;      // The number of swapchain images/frames.
        WindowHandle        windowHandle;   // The window handle that the swapchain will be presenting to.
        ResourceUsageFlags  usage;          // Swapchain usages, if they are supported.
        PresentMode         presentMode;
        // Explicit HDR requests are strict unless SDR fallback is opted into.
        Bool                allowSdrFallback = false;
    };

    struct HdrMetadata
    {
        F32 redPrimary[2];
        F32 greenPrimary[2];
        F32 bluePrimary[2];
        F32 whitePoint[2];
        // Luminance and content-light values are in cd/m^2 (nits).
        F32 maxLuminance;
        F32 minLuminance;
        F32 maxContentLightLevel;
        F32 maxFrameAverageLightLevel;
    };

    struct SurfaceFormat
    {
        ResourceFormat format;
        ColorSpace colorSpace;
    };

    struct Capabilities
    {
        // Renderable format/color-space pairs for this window and requested usage.
        std::vector<SurfaceFormat> formats;
        Bool supportsHdrMetadata = false;
    };

    // Pure policy helpers; capability queries and native conversions belong to the backend.
    RecluseRenderApi_PUBLIC_API static Bool isHdrFormatPair(ResourceFormat format, ColorSpace colorSpace);
    RecluseRenderApi_PUBLIC_API static Bool isSdrFormatPair(ResourceFormat format, ColorSpace colorSpace);
    RecluseRenderApi_PUBLIC_API static Bool selectSurfaceFormat(const Description& request,
        const Capabilities& capabilities, SurfaceFormat& selected, Bool& fellBack);
    RecluseRenderApi_PUBLIC_API static Bool validateHdrMetadata(const HdrMetadata& metadata);
    virtual Bool supportsHdrMetadata() const { return false; }
    RecluseRenderApi_PUBLIC_API virtual ResultCode setHdrMetadata(const HdrMetadata& metadata);

    RecluseFramework_PUBLIC_API ResultCode                          rebuild(const Description& description);
    // Get the current backbuffer.
    virtual Resource*                   currentBackbuffer() = 0;

    // Index a back buffer.
    virtual Resource*                   backBuffer(uint index) = 0;
    virtual Description                 getDescription() = 0;

protected:
    virtual ResultCode                  onRebuild(const Description& description) = 0;
};
} // RenderApi
} // Recluse
#endif // RECLUSE_RENDER_API_RENDER_SWAPCHAIN_HPP