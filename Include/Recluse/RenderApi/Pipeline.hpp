#ifndef RECLUSE_RENDER_API_PIPELINE_HPP
#define RECLUSE_RENDER_API_PIPELINE_HPP

#pragma once 

#include <Recluse/Types.hpp>
#include <Recluse/RenderApi/Common.hpp>

#include <vector>

namespace Recluse {
namespace RenderApi {

enum PipelineType
{
    PipelineType_Graphics,
    PipelineType_Mesh,
    PipelineType_Compute,
    PipelineType_RayTrace,
};

enum Semantic
{
    Semantic_Position,
    Semantic_Normal,
    Semantic_Texcoord,
    Semantic_Binormal,
    Semantic_Tangent,
    Semantic_Color,
    Semantic_TessFactor
};

enum LogicOp 
{
    LogicOp_Clear,
    LogicOp_And,
    LogicOp_AndReverse,
    LogicOp_Copy,
    LogicOp_AndInverted,
    LogicOp_NoOp,
    LogicOp_Xor,
    LogicOp_Or,
    LogicOp_Nor,
    LogicOp_Equivalent,
    LogicOp_Invert,
    LogicOp_OrReverse,
    LogicOp_CopyInverted,
    LogicOp_OrInverted,
    LogicOp_Nand,
    LogicOp_Set
};

enum BlendFactor 
{
    BlendFactor_Zero,
    BlendFactor_One,
    BlendFactor_SourceColor,
    BlendFactor_OneMinusSourceColor,
    BlendFactor_DestinationColor,
    BlendFactor_OneMinusDestinationColor,
    BlendFactor_SourceAlpha,
    BlendFactor_OneMinusSourceAlpha,
    BlendFactor_DestinationAlpha,
    BlendFactor_OneMinusDestinationAlpha,
    BlendFactor_ConstantColor,
    BlendFactor_OneMinusConstantColor,
    BlendFactor_ConstantAlpha,
    BlendFactor_OneMinusConstantAlpha,
    BlendFactor_SourceAlphaSaturate,
    BlendFactor_SourceOneColor,
    BlendFactor_OneMinusSourceOneColor,
    BlendFactor_SourceOneAlpha,
    BlendFactor_OneMinusSourceOneAlpha
};

enum BlendOp 
{
    BlendOp_Add,
    BlendOp_Subtract,
    BlendOp_ReverseSubtract,
    BlendOp_Min,
    BlendOp_Max    
};

enum StencilOp 
{
    StencilOp_Keep,
    StencilOp_Zero,
    StencilOp_Replace,
    StencilOp_IncrementAndClamp,
    StencilOp_DecrementAndClamp,
    StencilOp_Invert,
    StencilOp_IncrementAndWrap,
    StencilOp_DecrementAndWrap
};

enum ColorComponent 
{
    Color_None = 0,
    Color_R = 0x1,
    Color_G = 0x2, 
    Color_B = 0x4,
    Color_A = 0x8,
    Color_Rgb = (Color_R | Color_G | Color_B),
    Color_Rgba = (Color_Rgb | Color_A)
};

typedef U32 ColorComponentMaskFlags;

enum FrontFace 
{
    FrontFace_CounterClockwise,
    FrontFace_Clockwise
};

enum PolygonMode 
{
    PolygonMode_Fill,
    PolygonMode_Line,
    PolygonMode_Point
};

enum CullMode 
{
    CullMode_None,
    CullMode_Front,
    CullMode_Back,
    CullMode_FrontAndBack
};

enum SamplerAddressMode 
{
    SamplerAddressMode_Repeat,
    SamplerAddressMode_MirroredRepeat,
    SamplerAddressMode_ClampToEdge,
    SamplerAddressMode_ClampToBorder,
    SamplerAddressMode_MirrorClampToEdge
};


enum Filter 
{
    // Defines linear filtering
    Filter_Linear,
    // Defines nearest neighbor filtering.
    Filter_Nearest,
    // Defines cubic filtering.
    Filter_Cubic
};


enum SamplerMipMapMode 
{
    // Nearest neighbor interpolation for mip maps.
    SamplerMipMapMode_Nearest,
    // Linear interpolation for mip maps.
    SamplerMipMapMode_Linear
};

enum CompareOp 
{
    CompareOp_Never,
    CompareOp_Less,
    CompareOp_Equal,
    CompareOp_LessOrEqual,
    CompareOp_Greater,
    CompareOp_NotEqual,
    CompareOp_GreaterOrEqual,
    CompareOp_Always
};

enum BorderColor
{
    BorderColor_TransparentBlack,
    BorderColor_OpaqueBlack,
    BorderColor_OpaqueWhite
};

struct SamplerDescription 
{
    SamplerAddressMode  addressModeU;
    SamplerAddressMode  addressModeV;
    SamplerAddressMode  addressModeW;
    F32                 minLod;
    F32                 maxLod;
    Filter              magFilter;
    Filter              minFilter;
    CompareOp           compareOp;
    SamplerMipMapMode   mipMapMode;
    F32                 maxAnisotropy;
    F32                 mipLodBias;
    BorderColor         borderColor;
    Bool                compareEnable = false;
};

struct RenderTargetBlendState 
{
    B32                     blendEnable;
    BlendFactor             srcColorBlendFactor;
    BlendFactor             dstColorBlendFactor;
    BlendOp                 colorBlendOp;
    BlendFactor             srcAlphaBlendFactor;
    BlendFactor             dstAlphaBlendFactor;
    BlendOp                 alphaBlendOp;
   ColorComponentMaskFlags  colorWriteMask;
};

struct StencilOpState
{
    StencilOp   failOp;
    StencilOp   passOp;
    StencilOp   depthFailOp;
    CompareOp   compareOp;
};

struct DepthStencil 
{
    B8              depthBoundsTestEnable;
    B8              depthTestEnable;
    B8              stencilTestEnable;
    B8              depthWriteEnable;
    U8              stencilReadMask;
    U8              stencilWriteMask;
    U8              stencilReference;
    F32             minDepthBounds;
    F32             maxDepthBounds;
    CompareOp       depthCompareOp;
    StencilOpState  front;
    StencilOpState  back;
};

struct RasterState 
{
    CullMode    cullMode;
    FrontFace   frontFace;
    PolygonMode polygonMode;
    F32         lineWidth = 1.0f;
    F32         depthBiasClamp;
    F32         depthBiasConstantFactor;
    F32         depthBiasSlopFactor;
    B32         depthClampEnable : 1, 
                depthBiasEnable : 1;
};

struct BlendState 
{
    B32     logicOpEnable;
    LogicOp logicOp;
    F32     blendConstants[4];
    RenderTargetBlendState attachments[8];
};

struct TessellationState 
{
    U32 numControlPoints;
};

struct VertexAttribute 
{
    enum 
    { 
        // Append the offset for the given attibute based on the previous attribute.
        OffsetAppend = 0xffffffff 
    };
    // Location/input slot that defines the vertex attribute in the vertex shader.
    union {
        U32             location;
        U32             slot;
    };
    U32             offsetBytes;             // offset within the vertex attribute.
    ResourceFormat  format;

    // Semantics are more geared towards hlsl, which will need to be used.
    // Ensure that you provide the proper semantic conventions.
    Semantic        semantic;
    U32             semanticIndex;
    
};

// VertexBinding identifies one vertex data unit, within a vertex buffer.
// Each VertexBinding identifies a vertex buffer each.
struct VertexBinding 
{
    // Binding index, which is maxed between 0, to (VertexInputLayout_BindingCount - 1)
    U32                 binding;
    U32                 stride;                         // Data Step rate between consecutive elements, in bytes. If 0, will use tight packing of vertex.
    InputRate           inputRate;
    VertexAttribute*    pVertexAttributes;
    U32                 numVertexAttributes;
};


struct VertexInputLayout 
{
    enum { VertexInputLayout_BindingCount = 16 };
    enum { VertexLayout_Null = 0xffffffff };
    VertexBinding   vertexBindings[VertexInputLayout_BindingCount];
    U32             numVertexBindings;
};

// Entries are processed in array order. For each space, binding starts at zero;
// an entry uses binding + offset, then advances binding by offset + numDescriptors.
// Each entry describes one binding, with numDescriptors array elements.
struct DescriptorTableLayout
{
    DescriptorType type;
    ResourceViewDimension dimension;
    uint space;
    uint offset;
    uint numDescriptors;
};

// A device-owned descriptor layout. Zero is the invalid handle.
struct DescriptorLayoutHandle
{
    U64 value = 0;
    bool isValid() const { return value != 0; }
};

struct PushConstantLayout
{
    uint space;
    uint offset;
    uint sizeBytes;
};

struct Input
{
    DescriptorTableLayout layouts[2] = { 
        { DescriptorType_ConstantBuffer, ResourceViewDimension_Buffer, 0, 0, 1 },
        { DescriptorType_ShaderResource, ResourceViewDimension_2D, 0, 0, 1 }
    };
};

struct ShaderDescription
{
    ShaderDescription()
        : byteCode(nullptr)
        , byteCodeSizeBytes(0)
        , entryPoint(nullptr)
    {}
    const char* byteCode;
    U32 byteCodeSizeBytes;
    const char* entryPoint;
};

// LayoutHandle requires an array of BindLayout types,
// Or at least an object with layout types.
struct DescriptorLayout
{
    typedef void* Handle;
    Handle handle;
    uint sizeBytes;
};

struct PipelineDescription
{
    struct Data 
    {
        Data(PipelineType type = PipelineType_Graphics, const char* name = nullptr) 
            : name(name)
            , type(type)
            , graphics()
            , compute()
            , raytrace()
            , mesh()
        {
            graphics.topology = Topology_TriangleList;
            graphics.sampleCount = SampleCount_1;
            graphics.numColorAttachments = 0;
            graphics.depthStencilFormat = ResourceFormat_Unknown;
            for (U32 i = 0; i < 8; ++i)
                graphics.colorAttachmentFormats[i] = ResourceFormat_Unknown;

            mesh.sampleCount = graphics.sampleCount;
            mesh.numColorAttachments = 0;
            mesh.depthStencilFormat = ResourceFormat_Unknown;
            mesh.depthStencilState = nullptr;
            mesh.rasterState = nullptr;
            mesh.blendState = nullptr;
            for (U32 i = 0; i < 8; ++i)
                mesh.colorAttachmentFormats[i] = ResourceFormat_Unknown;
            raytrace.maxRecursionDepth = 1;
        }

        const char* name;
        PipelineType type;
        struct {
                ShaderDescription   vs; 
                ShaderDescription   ds; 
                ShaderDescription   hs; 
                ShaderDescription   gs; 
                ShaderDescription   ps;
                Topology            topology;
                SampleCount         sampleCount;
                U32                 numColorAttachments;
                ResourceFormat      colorAttachmentFormats[8];
                ResourceFormat      depthStencilFormat;
                VertexInputLayout*  vertexInputLayout;
                DepthStencil*       depthStencilState;
                RasterState*        rasterState;
                BlendState*         blendState;
                TessellationState*  tessellationState;
        } graphics;
        struct {
            ShaderDescription cs;
        } compute;
        struct {
            ShaderDescription raygen;
            ShaderDescription anyhit;
            ShaderDescription closesthit;
            ShaderDescription miss;
            ShaderDescription intersection;
            U32 maxRecursionDepth;
        } raytrace;
        struct {
            ShaderDescription as;
            ShaderDescription ms;
            ShaderDescription ps;
            SampleCount         sampleCount;
            U32                 numColorAttachments;
            ResourceFormat      colorAttachmentFormats[8];
            ResourceFormat      depthStencilFormat;
            DepthStencil*       depthStencilState;
            RasterState*        rasterState;
            BlendState*         blendState;
        } mesh;
    };

    PipelineDescription(PipelineType t = PipelineType_Graphics, const char* name = nullptr)
        : layout({})
        , info(t, name)
        , layoutHandle({})
        , allowCaching(false)
    { }

    DescriptorLayout layout;
    Data info;
    // When valid, this takes precedence over the legacy layout array. Resource
    // and sampler tables each follow their entries' original order.
    DescriptorLayoutHandle layoutHandle;
    Bool allowCaching;
};


class Pipeline
{
    static const PipelineId kBadId = ~0;
public:

    struct StreamChunk
    {
        std::vector<u8> bytecode;
    };

    Pipeline(PipelineId id = kBadId) : m_id(id) { }
    ~Pipeline() { }

    PipelineId getId() const { return m_id; }

    bool isValid() const { return m_id != kBadId; }

    bool operator==(const Pipeline& other) const { return m_id == other.m_id; }
    bool operator!=(const Pipeline& other) const { return m_id != other.m_id; }

private:
    PipelineId m_id;
};
} // RenderApi
} // Recluse
#endif // RECLUSE_RENDER_API_PIPELINE_HPP