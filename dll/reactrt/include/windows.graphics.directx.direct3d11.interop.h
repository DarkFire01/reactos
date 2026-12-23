/*
 * PROJECT:     ReactOS Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Direct3D 11 objects behind Windows.Graphics.DirectX.Direct3D11 interfaces
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <inspectable.h>
#include <dxgi.h>

#ifdef __cplusplus
extern "C" {
#endif

HRESULT
WINAPI
CreateDirect3D11DeviceFromDXGIDevice(
    _In_ IDXGIDevice *dxgiDevice,
    _COM_Outptr_ IInspectable **graphicsDevice);

HRESULT
WINAPI
CreateDirect3D11SurfaceFromDXGISurface(
    _In_ IDXGISurface *dgxiSurface,
    _COM_Outptr_ IInspectable **graphicsSurface);

#ifdef __cplusplus
}

namespace Windows::Graphics::DirectX::Direct3D11
{
    /* The DXGI or Direct3D 11 object a runtime device or surface wraps */
    struct __declspec(uuid("a9b3d012-3df2-4ee3-b8d1-8695f457d3c1")) __declspec(novtable) IDirect3DDxgiInterfaceAccess : public IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE GetInterface(REFIID iid, _COM_Outptr_ void **p) = 0;
    };
}
#endif
