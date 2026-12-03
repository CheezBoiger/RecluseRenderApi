#ifndef RECLUSE_D3D12_CONTEXT_HPP
#define RECLUSE_D3D12_CONTEXT_HPP

#pragma once

#include <Recluse/RenderApi/Context.hpp>

#include "D3D12Commons.hpp"

namespace Recluse {
namespace RenderApi {
namespace D3D12 {

class D3D12Context : public Context
{
public:
    D3D12Context();
    virtual ~D3D12Context();

    D3D12Context(const D3D12Context&) = delete;
    D3D12Context& operator=(const D3D12Context&) = delete;

    

    u32             enumerateAdapterInformation(Adapter::Information* adapterInformation, u32 maxAdapters) override;
    Adapter*        createAdapter(uint index) override;
    ResultCode      freeAdapter(Adapter* adapter) override;

private:
    IDXGIFactory1* m_factory;
};

} // D3D12
} // RenderApi
} // Recluse
#endif // RECLUSE_D3D12_CONTEXT_HPP