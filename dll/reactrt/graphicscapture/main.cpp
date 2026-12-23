/*
 * PROJECT:     ReactOS Windows.Graphics.Capture
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Activation entry points of GraphicsCapture.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "graphicscapture.hpp"

namespace
{
    const rt::ClassEntry CaptureClasses[] = {
        { L"Windows.Graphics.Capture.Direct3D11CaptureFramePool", GcCreateFramePoolFactory },
        { L"Windows.Graphics.Capture.GraphicsCaptureAccess", GcCreateAccessFactory },
        { L"Windows.Graphics.Capture.GraphicsCaptureItem", GcCreateItemFactory },
        { L"Windows.Graphics.Capture.GraphicsCaptureSession", GcCreateSessionFactory },
    };
}

extern "C"
HRESULT
WINAPI
DllGetActivationFactory(
    _In_ HSTRING ClassId,
    _Outptr_ IActivationFactory **Factory)
{
    return rt::GetActivationFactory(CaptureClasses, ClassId, Factory);
}

extern "C"
HRESULT
WINAPI
DllCanUnloadNow(VOID)
{
    return rt::CanUnloadNow();
}
