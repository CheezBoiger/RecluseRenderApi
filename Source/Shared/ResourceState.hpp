#ifndef RECLUSE_RESOURCE_STATE_HPP
#define RECLUSE_RESOURCE_STATE_HPP

#pragma once

#include <Recluse/RenderApi/Common.hpp>
#include <Recluse/RenderApi/Resource.hpp>
#include <Recluse/Types.hpp>

namespace Recluse {
namespace RenderApi {

namespace Database {

ResourceState   obtainResourceState(ResourceId id);
RecluseRenderApi_PUBLIC_API void setResourceState(ResourceId id, ResourceState state);
RecluseRenderApi_PUBLIC_API uint allocateResourceId();
RecluseRenderApi_PUBLIC_API void removeResourceState(ResourceId id);

} // Database
} // RenderApi
} // Recluse
#endif // RECLUSE_RESOURCE_STATE_HPP