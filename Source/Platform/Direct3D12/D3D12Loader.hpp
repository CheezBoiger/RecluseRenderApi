//
#ifndef RECLUSE_D3D12_LOADER_HPP
#define RECLUSE_D3D12_LOADER_HPP
#pragma once

#include <Recluse/RenderApi/Context.hpp>

#include <RecluseRenderApi_exports.hpp>

extern "C" {
RecluseRenderApi_PUBLIC_API Recluse::RenderApi::Context*    createContext(const Recluse::RenderApi::Context::Description& description);
RecluseRenderApi_PUBLIC_API Recluse::ResultCode             freeContext(Recluse::RenderApi::Context* context);
} 

#endif // RECLUSE_D3D12_LOADER_HPP