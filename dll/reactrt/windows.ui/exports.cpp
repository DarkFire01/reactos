/*
 * PROJECT:     ReactOS Windows.UI
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Window id conversion, COM entry points and the input source creation exports
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.ui.hpp"

/* Kind of input source the control exports make */
#define CW_INPUT_COMPONENT 1

/* A window id is the 32 bit window handle, sign extended */
extern "C"
HRESULT
WINAPI
GetWindowIdFromWindow(
    _In_ HWND Window,
    _Out_ UINT64 *WindowId)
{
    *WindowId = (UINT64)(INT64)(INT32)(LONG_PTR)Window;
    return S_OK;
}

extern "C"
HRESULT
WINAPI
GetWindowFromWindowId(
    _In_ UINT64 WindowId,
    _Out_ HWND *Window)
{
    *Window = (HWND)(LONG_PTR)(INT32)WindowId;
    return S_OK;
}

/* PSFactoryBuffer Windows registers for the handlers in uiproxy.idl */
extern "C" CLSID CLSID_WindowsUIProxyStub =
    { 0x144c71f2, 0x7f10, 0x4ab2, { 0xbb, 0x07, 0xc3, 0x8f, 0x5b, 0x9a, 0xe0, 0x5e } };

extern "C"
HRESULT
WINAPI
WindowsUiProxyDllGetClassObject(
    _In_ REFCLSID Class,
    _In_ REFIID Iid,
    _Outptr_ void **Object);

/* The proxy factory is the only class this module hands out through COM */
extern "C"
HRESULT
WINAPI
DllGetClassObject(
    _In_ REFCLSID Class,
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    if (IsEqualCLSID(Class, CLSID_WindowsUIProxyStub))
        return WindowsUiProxyDllGetClassObject(Class, Iid, Object);

    *Object = nullptr;
    return CLASS_E_CLASSNOTAVAILABLE;
}

/* The classes are registered by the registry inf, so there is nothing more to write */
extern "C"
HRESULT
WINAPI
DllRegisterServer(VOID)
{
    return S_OK;
}

extern "C"
HRESULT
WINAPI
DllUnregisterServer(VOID)
{
    return S_OK;
}

extern "C"
HRESULT
WINAPI
PrivateCreateCoreInput(
    _In_ ULONG Kind,
    _In_ ULONG PointerKinds,
    _In_ ULONG Options,
    _In_ REFIID Iid,
    _Outptr_ void **Source)
{
    return CwCreateCoreInput(Kind, PointerKinds, nullptr, Options, Iid, Source, nullptr);
}

extern "C"
HRESULT
WINAPI
PrivateCreateCoreInputEx(
    _In_ ULONG Kind,
    _In_ ULONG PointerKinds,
    _In_opt_ IUnknown *Owner,
    _In_ ULONG Options,
    _In_ REFIID Iid,
    _Outptr_opt_ void **Source)
{
    if (!Source || !Owner)
        return E_POINTER;
    return CwCreateCoreInput(Kind, PointerKinds, Owner, Options, Iid, Source, nullptr);
}

extern "C"
HRESULT
WINAPI
CreateControlInput(
    _In_ REFIID Iid,
    _Outptr_opt_ void **Source)
{
    if (!Source)
        return E_POINTER;
    return CwCreateCoreInput(CW_INPUT_COMPONENT, 0, nullptr, 0, Iid, Source, nullptr);
}

extern "C"
HRESULT
WINAPI
CreateControlInputEx(
    _In_opt_ IUnknown *Owner,
    _In_ REFIID Iid,
    _Outptr_opt_ void **Source)
{
    if (!Source || !Owner)
        return E_POINTER;
    return CwCreateCoreInput(CW_INPUT_COMPONENT, 0, Owner, 0, Iid, Source, nullptr);
}

extern "C"
HRESULT
WINAPI
PrivateCreateCoreInputWithHwnd(
    _In_opt_ HWND Window,
    _In_ REFIID Iid,
    _Outptr_opt_ void **Source)
{
    if (!Source || !Window)
        return E_POINTER;
    return CwCreateCoreInput(CW_INPUT_COMPONENT, 0, nullptr, 0, Iid, Source, Window);
}

/* The site that lets a CoreWindow live inside a component's window */
extern "C"
HRESULT
WINAPI
PrivateCreateCoreWindowSite(
    _In_ IInspectable *Host,
    _In_ REFIID Iid,
    _Outptr_ void **Site)
{
    return CwCreateCoreWindowSite(Host, Iid, Site);
}

/* Points desktop input at a composition visual, or clears it when both arguments are NULL */
extern "C"
HRESULT
WINAPI
PrivateConfigureDesktopVisual(
    _In_opt_ IInspectable *Visual,
    _In_opt_ const LUID *Adapter)
{
    return CwConfigureDesktopVisual(Visual, Adapter);
}
