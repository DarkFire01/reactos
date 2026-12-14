/*
 * PROJECT:     shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Opens folder windows through the ExplorerFrame launcher
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "shelldesktop.h"

WINE_DEFAULT_DEBUG_CHANNEL(desktop);

/* {1F849CCE-2546-4B9F-B03E-4004781BDC40} */
static const CLSID CLSID_ExplorerFrameLauncher =
    { 0x1f849cce, 0x2546, 0x4b9f, { 0xb0, 0x3e, 0x40, 0x04, 0x78, 0x1b, 0xdc, 0x40 } };

/* {5AC8C8F7-1CC7-46CB-8D7D-3CF14B64868C} */
static const IID IID_IExplorerFrameLauncher =
    { 0x5ac8c8f7, 0x1cc7, 0x46cb, { 0x8d, 0x7d, 0x3c, 0xf1, 0x4b, 0x64, 0x86, 0x8c } };

/* Launcher interface implemented by ExplorerFrame's CLSID_ExplorerLauncher */
struct IExplorerFrameLauncher : public IUnknown
{
    STDMETHOD(ShowWindowInHost)(
        _In_ REFCLSID clsidHost,
        _In_ PCIDLIST_ABSOLUTE pidlTarget,
        _In_ DWORD dwFlags,
        _In_ POINT ptPosition,
        _In_ int nShow) PURE;
    STDMETHOD(ShowWindowUsingDefaultPolicy)(
        _In_opt_ IUnknown *punkSite,
        _In_ PCIDLIST_ABSOLUTE pidlTarget,
        _In_ DWORD dwFlags,
        _In_ POINT ptPosition,
        _In_ int nShow) PURE;
    STDMETHOD(ShowWindowUsingDefaultPolicyAtRect)(
        _In_ PCIDLIST_ABSOLUTE pidlTarget,
        _In_ DWORD dwFlags,
        _In_ const RECT *prc,
        _In_ int nShow) PURE;
};

/**
 * @brief Shows a folder in an ExplorerFrame window, reusing an open window of
 *        the same folder unless SHELL_LAUNCH_NEWWINDOW is set.
 */
HRESULT
WINAPI
SHELL_OpenFolderWindow(
    _In_opt_ IUnknown *punkSite,
    _In_ PCIDLIST_ABSOLUTE pidl,
    _In_ DWORD dwLaunchFlags)
{
    CComPtr<IExplorerFrameLauncher> pLauncher;
    HRESULT hr = CoCreateInstance(CLSID_ExplorerFrameLauncher,
                                  NULL,
                                  CLSCTX_INPROC_SERVER,
                                  IID_IExplorerFrameLauncher,
                                  reinterpret_cast<void **>(&pLauncher));
    if (FAILED(hr))
    {
        ERR("ExplorerFrame launcher unavailable: 0x%08lx\n", hr);
        return hr;
    }

    /* The window opens on the monitor the user is working on */
    POINT pt = { 0, 0 };
    GetCursorPos(&pt);

    return pLauncher->ShowWindowUsingDefaultPolicy(punkSite, pidl, dwLaunchFlags, pt, SW_SHOWNORMAL);
}
