/*
 * PROJECT:     ReactOS Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Making Windows.Graphics.Capture items from window and monitor handles
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <windows.graphics.capture.h>

#ifdef __cplusplus
/* What the GraphicsCaptureItem activation factory answers besides its statics */
struct __declspec(uuid("3628e81b-3cac-4c60-b7f4-23ce0e0c3356")) __declspec(novtable) IGraphicsCaptureItemInterop : public IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE CreateForWindow(HWND window, REFIID riid, _COM_Outptr_ void **result) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateForMonitor(HMONITOR monitor, REFIID riid, _COM_Outptr_ void **result) = 0;
};
#endif
