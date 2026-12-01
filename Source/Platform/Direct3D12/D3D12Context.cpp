//
#include "D3D12Context.hpp"

namespace Recluse {
namespace RenderApi {
namespace D3D12 {


u32 D3D12Context::enumerateAdapterInformation(Adapter::Information* adapterInformation, u32 maxAdapters)
{
    return 0;
}

Adapter* D3D12Context::createAdapter(uint index)
{
    return nullptr;
}

ResultCode D3D12Context::freeAdapter(Adapter* adapter)
{
    return RecluseResult_NoImpl;
}
} // D3D12
} // RenderApi
} // Recluse