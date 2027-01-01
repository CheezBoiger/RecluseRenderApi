//
#include <Recluse/RenderApi/Device.hpp>

#include "Shared/CommandOps.hpp"
#include "Shared/ResourceState.hpp"
#include <Recluse/Messaging.hpp>

namespace Recluse {
namespace RenderApi {

ResultCode Device::querySwapchainCapabilities(WindowHandle, Swapchain::Capabilities& capabilities, ResourceUsageFlags)
{
    capabilities = {};
    R_ERROR("RenderApi", "Swapchain capability queries are not supported by this backend.");
    return RecluseResult_NoImpl;
}

AccelerationStructure* Device::createAccelerationStructure(const AccelerationStructureDescription&)
{
    R_ERROR("RenderApi", "Acceleration structures are not supported by this backend.");
    return nullptr;
}

ResultCode Device::freeAccelerationStructure(AccelerationStructure*)
{
    R_ERROR("RenderApi", "Acceleration structures are not supported by this backend.");
    return RecluseResult_NoImpl;
}

ResultCode FrameProcess::submitCommandLists(CommandQueueType type, CommandList** lists, uint numCommandLists)
{
    if (numCommandLists && !lists)
        return RecluseResult_NullPtrExcept;
    std::unordered_map<uint, ResourceState> pendingStates;
    for (uint i = 0; i < numCommandLists; ++i)
    {
        if (!lists[i]) return RecluseResult_NullPtrExcept;
        // Processing initial transitions for initial resources.
        const std::vector<UPtr>& initialTransitions = lists[i]->m_initialTransitions;
        for (uint j = 0; j < initialTransitions.size(); ++j)
        {
            Transition* transition = (Transition*)initialTransitions[j];
            if (!transition) continue;
            Resource* resource = transition->resource;
            if (!resource) continue;
            auto pending = pendingStates.find(resource->getId().value);
            ResourceState globalCurrentState = pending == pendingStates.end()
                ? Database::obtainResourceState(resource->getId()) : pending->second;
            auto it = lists[i]->m_localResourceStateMap.find(resource->getId().value);
            if (it != lists[i]->m_localResourceStateMap.end())
            {
                transition->oldState = globalCurrentState;
            }
        }

        const std::unordered_map<uint, LocalResourceState>& localResourceStateMap = lists[i]->m_localResourceStateMap;
        for (auto& it : localResourceStateMap)
            pendingStates[it.first] = it.second.currentState;
    }

    ResultCode result = onSubmitCommandLists(type, lists, numCommandLists);
    if (result == RecluseResult_Ok)
        for (const auto& state : pendingStates)
            Database::setResourceState({state.first}, state.second);
    return result;
}
} // RenderApi
} // Recluse