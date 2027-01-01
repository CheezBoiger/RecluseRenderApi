#ifndef RECLUSE_RENDER_API_ACCELERATION_STRUCTURE_HPP
#define RECLUSE_RENDER_API_ACCELERATION_STRUCTURE_HPP

#include <Recluse/RenderApi/Common.hpp>

namespace Recluse {
namespace RenderApi {

class Resource;
class AccelerationStructure;

enum AccelerationStructureType
{
    AccelerationStructureType_BottomLevel,
    AccelerationStructureType_TopLevel,
};

enum AccelerationStructureBuildFlags
{
    AccelerationStructureBuildFlags_None = 0,
    AccelerationStructureBuildFlags_AllowUpdate = 1 << 0,
    AccelerationStructureBuildFlags_PreferFastTrace = 1 << 1,
    AccelerationStructureBuildFlags_PreferFastBuild = 1 << 2,
};

enum AccelerationStructureGeometryFlags
{
    AccelerationStructureGeometryFlags_None = 0,
    AccelerationStructureGeometryFlags_Opaque = 1 << 0,
    AccelerationStructureGeometryFlags_NoDuplicateAnyHit = 1 << 1,
};

struct AccelerationStructureTriangles
{
    Resource* vertices = nullptr;
    U64 vertexOffsetBytes = 0;
    U32 vertexStrideBytes = 0;
    U32 vertexCount = 0;
    ResourceFormat vertexFormat = ResourceFormat_R32G32B32_Float;
    Resource* indices = nullptr;
    U64 indexOffsetBytes = 0;
    U32 indexCount = 0;
    IndexType indexType = IndexType_Unsigned32;
    U32 flags = AccelerationStructureGeometryFlags_None;
};

enum AccelerationStructureInstanceFlags
{
    AccelerationStructureInstanceFlags_None = 0,
    AccelerationStructureInstanceFlags_DisableTriangleCulling = 1 << 0,
    AccelerationStructureInstanceFlags_FlipTriangleFacing = 1 << 1,
    AccelerationStructureInstanceFlags_ForceOpaque = 1 << 2,
    AccelerationStructureInstanceFlags_ForceNonOpaque = 1 << 3,
};

struct AccelerationStructureInstance
{
    // Row-major 3x4 object-to-world transform.
    F32 transform[3][4] = {};
    AccelerationStructure* bottomLevel = nullptr;
    U32 instanceId = 0;
    U32 mask = 0xff;
    U32 hitGroupOffset = 0;
    U32 flags = AccelerationStructureInstanceFlags_None;
};

struct AccelerationStructureDescription
{
    AccelerationStructureType type = AccelerationStructureType_BottomLevel;
    U32 flags = AccelerationStructureBuildFlags_None;
    // BLAS geometry layout and capacities; ignored for TLAS.
    const AccelerationStructureTriangles* geometries = nullptr;
    U32 geometryCount = 0;
    // Maximum instance count for TLAS; ignored for BLAS.
    U32 maxInstanceCount = 0;
};

class AccelerationStructure
{
public:
    virtual ~AccelerationStructure() { }
    // Only top-level structures have a shader-resource view; zero means failure.
    virtual ResourceView asView() = 0;
};

} // RenderApi
} // Recluse
#endif
