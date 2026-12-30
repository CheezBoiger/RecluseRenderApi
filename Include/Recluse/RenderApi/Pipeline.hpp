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

struct DescriptorTableLayout 
{
    DescriptorType type;
    ResourceViewDimension dimension;
    uint space;
    uint offset;
    uint numDescriptors;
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
        , entryPoint(nullptr)
    {}
    const char* byteCode;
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
            , graphics() {}

        const char* name;
        PipelineType type;
        union {
            struct { 
                ShaderDescription vs; 
                ShaderDescription ds; 
                ShaderDescription hs; 
                ShaderDescription gs; 
                ShaderDescription ps; 
            } graphics;
            struct { 
                ShaderDescription cs; 
            } compute;
            struct {
                ShaderDescription anyhit;
                ShaderDescription closesthit;
                ShaderDescription miss;
                ShaderDescription intersection;
            } raytrace;
            struct {
                ShaderDescription as;
                ShaderDescription ms;
                ShaderDescription ps;
            } mesh;
        };
    };

    PipelineDescription(PipelineType t = PipelineType_Graphics, const char* name = nullptr)
        : layout({})
        , info(t, name)
    { }

    DescriptorLayout layout;
    Data info;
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