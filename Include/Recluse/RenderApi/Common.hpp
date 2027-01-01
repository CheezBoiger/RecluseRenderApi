// Recluse Render Api.
#ifndef RECLUSE_RENDER_API_COMMON_HPP
#define RECLUSE_RENDER_API_COMMON_HPP

#pragma once

#include <Recluse/Types.hpp>

// Vendor IDs
#define NVIDIA_VENDOR_ID        0x10DE
#define INTEL_VENDOR_ID         0x8086
#define AMD_VENDOR_ID           0x1022
#define MSFT_VENDOR_ID          0x1414
#define QUALCOMM_VENDOR_ID      0x5143

namespace Recluse {
namespace RenderApi {

// Note: Identifers are NOT unique, they are potentially different per app run. 
// do not save them and use on the next run.

typedef U32     PipelineId;
typedef U32     SamplerId;

typedef U64     ResourceView;
typedef UPtr    Fence;
typedef void*   WindowHandle;

struct PersistentResourceTable
{
    U64 value = 0;
    bool isValid() const { return value != 0; }
};

struct PersistentSamplerTable
{
    U64 value = 0;
    bool isValid() const { return value != 0; }
};

class ResourceId
{
public:
    typedef uint Type;
    static const uint kBadId = ~0;
     Type value = kBadId;

    bool operator==(const ResourceId& other) const { return value == other.value; }
    bool operator!=(const ResourceId& other) const { return value != other.value; }
    bool operator<(const ResourceId& other) const { return value < other.value; }
    bool operator>(const ResourceId& other) const { return value > other.value; }
};

enum class Api : u32
{
    Unknown,
    Direct3D11,
    Direct3D12,
    Vulkan,
    OpenGL,
    SoftwareRaster,
    SoftwareRaytrace,
};

enum ResourceFormat
{
    ResourceFormat_Unknown,
    ResourceFormat_R8G8B8A8_Unorm,
    ResourceFormat_R16G16B16A16_Float,
    ResourceFormat_R11G11B10_Float,
    ResourceFormat_D32_Float,
    ResourceFormat_R32_Float,
    ResourceFormat_D16_Unorm,
    ResourceFormat_D24_Unorm_S8_Uint,
    ResourceFormat_D32_Float_S8_Uint,
    ResourceFormat_R24_Unorm_X8_Typeless,
    ResourceFormat_X24_Typeless_S8_Uint,
    ResourceFormat_R16G16_Float,
    ResourceFormat_B8G8R8A8_Srgb,
    ResourceFormat_R32G32B32A32_Float,
    ResourceFormat_R32G32B32A32_Uint,
    ResourceFormat_R8_Uint,
    ResourceFormat_R32G32_Float,
    ResourceFormat_R32G32_Uint,
    ResourceFormat_R16_Uint,
    ResourceFormat_R16_Float,
    ResourceFormat_B8G8R8A8_Unorm,
    ResourceFormat_R32G32B32_Float,
    ResourceFormat_R32_Uint,
    ResourceFormat_R32_Int,
    ResourceFormat_BC1_Unorm,
    ResourceFormat_BC2_Unorm,
    ResourceFormat_BC3_Unorm,
    ResourceFormat_BC4_Unorm,
    ResourceFormat_BC5_Unorm,
    ResourceFormat_BC7_Unorm,
    ResourceFormat_R10G10B10A2_Unorm,
    ResourceFormat_B10G10R10A2_Unorm,
};

enum ColorSpace
{
    ColorSpace_Unknown, // Legacy default: SDR sRGB nonlinear presentation.
    ColorSpace_Srgb,
    ColorSpace_Hdr10,   // BT.2020 primaries and ST.2084 (PQ), packed RGB10A2 UNORM.
    ColorSpace_ScRgb,   // Extended linear sRGB, RGBA16 float; 1.0 corresponds to 80 nits.
};


enum ResourceType
{
    ResourceType_Unknown,
    ResourceType_Buffer,
    ResourceType_Texture1D,
    ResourceType_Texture2D,
    ResourceType_Texture3D,
};


enum ResourceMemoryUsage
{
    // Default is the default memory usage for the resource. This is typically GPU local memory, allowed to be written to by the GPU, but not CPU.
    ResourceMemoryUsage_Default,
    // Immutable is memory that is allocated on the GPU and initialized once, but cannot be written to by the CPU or GPU. 
    // This is typically used for resources that are static and do not change.
    ResourceMemoryUsage_Immutable,
    // Dynamic is memory that is allocated on the CPU and can be written to by the CPU. This is typically used for resources that change often.
    // Readable by the GPU, not writable. Should not be read by the CPU.
    ResourceMemoryUsage_Dynamic,
    // Staging is memory that is allocated on the CPU and can be written to by the CPU. This is typically used for resources that are transferring data from CPU to GPU.
    ResourceMemoryUsage_Staging,
    // Readback is memory that is readable by the CPU. Typically used for resources that are transferring data from GPU to CPU.
    ResourceMemoryUsage_Readback,

    // Not to be used by application
    ResourceMemoryUsage_Count,
};

enum ResourceUsage
{
    ResourceUsage_VertexBuffer          = (1 << 0),
    ResourceUsage_IndexBuffer           = (1 << 1),
    ResourceUsage_RenderTarget          = (1 << 2),
    ResourceUsage_ShaderResource        = (1 << 3),
    ResourceUsage_ConstantBuffer        = (1 << 4),
    ResourceUsage_IndirectBuffer        = (1 << 5),
    ResourceUsage_DepthStencil          = (1 << 6),
    ResourceUsage_UnorderedAccess       = (1 << 7),
    ResourceUsage_AccelerationStructure = (1 << 8),
    // Buffer data consumed when building an acceleration structure.
    ResourceUsage_AccelerationStructureBuildInput = (1 << 9)
};

typedef U32 ResourceUsageFlags;

struct DescriptorSet
{
public:
    
};

enum ResourceState
{
    // Unknown states are states in which the application does not know, or care about the state the resource is in.
    ResourceState_Unknown,
    ResourceState_Undefined = ResourceState_Unknown,
    ResourceState_Common,
    ResourceState_VertexBuffer,
    ResourceState_IndexBuffer,
    ResourceState_RenderTarget,
    ResourceState_ShaderResource,
    ResourceState_ConstantBuffer,
    ResourceState_TransferDestination,
    ResourceState_CopyDestination = ResourceState_TransferDestination,
    ResourceState_TransferSource,
    ResourceState_CopySource = ResourceState_TransferSource,
    ResourceState_IndirectBuffer,
    ResourceState_DepthStencilReadOnly,
    ResourceState_DepthStencilWrite,
    ResourceState_UnorderedAccess,
    ResourceState_Present,
};

enum ResourceViewType
{
    ResourceViewType_Unknown,
    ResourceViewType_RenderTarget,
    ResourceViewType_DepthStencil,
    ResourceViewType_ShaderResource,
    ResourceViewType_UnorderedAccess,
    ResourceViewType_ConstantBuffer,
    ResourceViewType_Count,
};

enum ResourceViewDimension
{
    ResourceViewDimension_Unknown,
    ResourceViewDimension_Buffer,
    ResourceViewDimension_1D,
    ResourceViewDimension_1DArray,
    ResourceViewDimension_2D,
    ResourceViewDimension_2DArray,
    ResourceViewDimension_3D,
    ResourceViewDimension_Cube,
    ResourceViewDimension_CubeArray,
    ResourceViewDimension_RayTraceAccelerationStructure,
};

struct ResourceViewDescription
{
    ResourceViewType        type;
    ResourceViewDimension   dimension;
    ResourceFormat          format;
    union {
        struct {
            u8                      baseMipLevel;
            u8                      mipLevelCount;
            u16                     baseArrayLayer;
            u16                     arrayLayerCount;
        } texture;
        struct {
            u32                     offsetElements;
            u32                     numElements;
        } buffer;
    };
};

enum CommandQueueType
{
    // Graphics queue. This is default.
    CommandQueueType_Graphics,
    // Asyncronous compute queue type.
    CommandQueueType_Compute,
    // Asyncronous copy queue type.
    CommandQueueType_Copy,
};

enum IndexType 
{
    IndexType_Unsigned16,
    IndexType_Unsigned32
};

enum LoadOp
{
    LoadOp_Discard,
    LoadOp_Load,
    LoadOp_Clear,
};

enum StoreOp
{
    StoreOp_Discard,
    StoreOp_Store,
};

struct RenderPassAttachment
{
    ResourceView    view;
    LoadOp          loadOp;
    StoreOp         storeOp;
    F32             clearColor[4];
};

struct Viewport 
{
    F32 x;
    F32 y;
    F32 width;
    F32 height;
    F32 minDepth;
    F32 maxDepth;
};

// Rectangle structure.
// x is the offset of the rectangle in x position
// y is the offset of the rectangle in y position
// width is the overall width extent of the rectangle.
// height is the overall height extent of the rectangle.
struct Rect 
{
    F32 x, 
        y, 
        width, 
        height;
};


enum ClearFlag
{
    ClearFlag_None = 0,
    ClearFlag_Color = 0x001,
    ClearFlag_Depth = 0x002,
    ClearFlag_Stencil = 0x004
};

typedef U32 ClearFlags;

enum ShaderType
{
    ShaderType_None = -1,
    ShaderType_Vertex = 0,
    ShaderType_Hull,
    ShaderType_TessellationControl      = ShaderType_Hull,
    ShaderType_Domain,
    ShaderType_TessellationEvaluation   = ShaderType_Domain,
    ShaderType_Geometry,
    ShaderType_Pixel,
    ShaderType_Fragment                 = ShaderType_Pixel,
    ShaderType_RayGeneration,
    ShaderType_RayClosestHit,
    ShaderType_RayAnyHit,
    ShaderType_RayIntersect,
    ShaderType_RayMiss,
    ShaderType_Amplification,
    ShaderType_Task                     = ShaderType_Amplification,
    ShaderType_Mesh,
    ShaderType_Compute,
    ShaderType_Count
};

enum ShaderStage 
{
    ShaderStage_None                     = (ShaderType_None),
    ShaderStage_Vertex                   = (1<<ShaderType_Vertex),
    ShaderStage_Hull                     = (1<<ShaderType_Hull),
    ShaderStage_TessellationControl      = ShaderStage_Hull,
    ShaderStage_Domain                   = (1<<ShaderType_Domain),
    ShaderStage_TessellationEvaluation   = ShaderStage_Domain,
    ShaderStage_Geometry                 = (1<<ShaderType_Geometry),
    ShaderStage_Pixel                    = (1<<ShaderType_Pixel),
    ShaderStage_Fragment                 = ShaderStage_Pixel,
    ShaderStage_RayGeneration            = (1<<ShaderType_RayGeneration),
    ShaderStage_RayClosestHit            = (1<<ShaderType_RayClosestHit),
    ShaderStage_RayAnyHit                = (1<<ShaderType_RayAnyHit),
    ShaderStage_RayIntersect             = (1<<ShaderType_RayIntersect),
    ShaderStage_RayMiss                  = (1<<ShaderType_RayMiss),
    ShaderStage_Amplification            = (1<<ShaderType_Amplification),
    ShaderStage_Task                     = ShaderStage_Amplification,
    ShaderStage_Mesh                     = (1<<ShaderType_Mesh),
    ShaderStage_Compute                  = (1<<ShaderType_Compute),
    ShaderStage_All                      = (0xFFFFFFFF)
};

enum DescriptorType
{
    DescriptorType_Unknown,
    DescriptorType_ShaderResource,
    DescriptorType_ConstantBuffer,
    DescriptorType_UnorderedAccess,
    DescriptorType_Sampler,
    DescriptorType_Count,
};

enum InputRate
{
    InputRate_PerVertex,
    InputRate_PerInstance,
};

enum Topology
{
    Topology_PointList,
    Topology_LineList,
    Topology_LineStrip,
    Topology_TriangleList,
    Topology_TriangleStrip,
    Topology_TriangleFan,
    Topology_LineListAdjacency,
    Topology_LineStripAdjacency,
    Topology_TriangleListAdjacency,
    Topology_TriangleStripAdjacency,
    Topology_PatchList
};

enum SampleCount
{
    SampleCount_1,
    SampleCount_2,
    SampleCount_4,
    SampleCount_8,
    SampleCount_16,
    SampleCount_32,
    SampleCount_64
};

typedef U32 ShaderStageFlags;

struct IApiObject
{
public:
    // Checks of the object is valid.
    virtual Bool isValid() const = 0;
};
} // RenderApi
} // Recluse
#endif // RECLUSE_RENDER_API_COMMON_HPP