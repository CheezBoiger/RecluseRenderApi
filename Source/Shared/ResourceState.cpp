//
#include "ResourceState.hpp"
#include <unordered_map>
#include <atomic>
#include <mutex>
#include <Recluse/Messaging.hpp>

namespace Recluse {
namespace RenderApi {
namespace Database {
static std::unordered_map<uint, ResourceState> g_resourceStates;
static std::mutex g_resourceStatesMutex;
static std::atomic<U64> g_nextResourceId{16};

uint allocateResourceId()
{
    const U64 id = g_nextResourceId.fetch_add(1, std::memory_order_relaxed);
    if (id >= ResourceId::kBadId)
    {
        R_ERROR("RenderApi", "Resource identifiers are exhausted.");
        return ResourceId::kBadId;
    }
    return static_cast<uint>(id);
}


ResourceState obtainResourceState(ResourceId id)
{
    std::lock_guard<std::mutex> lock(g_resourceStatesMutex);
    auto it = g_resourceStates.find(id.value);
    if (it != g_resourceStates.end()) {
        return it->second;
    }
    return ResourceState_Unknown;
}


void setResourceState(ResourceId id, ResourceState state)
{
    std::lock_guard<std::mutex> lock(g_resourceStatesMutex);
    g_resourceStates[id.value] = state;
}

void removeResourceState(ResourceId id)
{
    std::lock_guard<std::mutex> lock(g_resourceStatesMutex);
    g_resourceStates.erase(id.value);
}
} // Database

ResourceState Resource::getResourceState() const
{
    return Database::obtainResourceState(getId());
}
} // RenderApi
} // Recluse