/*
 * PROJECT:     ReactOS File Browser
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Opens a folder window in its own process when no shell is running
 * COPYRIGHT:   Copyright 2014 Giannis Adamopoulos
 *              Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <windows.h>
#include <shobjidl.h>
#include <shlobj.h>
#include <shlwapi.h>

/* {93A56381-E0CD-485A-B60E-67819E12F81B} */
static const CLSID CLSID_FrameExplorerHost =
    { 0x93a56381, 0xe0cd, 0x485a, { 0xb6, 0x0e, 0x67, 0x81, 0x9e, 0x12, 0xf8, 0x1b } };

/* {50A87BAA-5F79-4C31-B6B3-28F6F2D097E6} */
static const IID IID_IFrameExplorerHost =
    { 0x50a87baa, 0x5f79, 0x4c31, { 0xb6, 0xb3, 0x28, 0xf6, 0xf2, 0xd0, 0x97, 0xe6 } };

#define FRAME_LAUNCH_SELECTITEM 0x00000004
#define FRAME_LAUNCH_EXPLORE    0x00000008

/* Host interface of ExplorerFrame's common explorer host */
struct IFrameExplorerHost : public IUnknown
{
    STDMETHOD(ShowWindow)(
        _In_ PCIDLIST_ABSOLUTE pidl,
        _In_ DWORD dwFlags,
        _In_ POINT pt,
        _In_ int nShow) PURE;
    STDMETHOD(ShowWindowAtRect)(
        _In_ PCIDLIST_ABSOLUTE pidl,
        _In_ DWORD dwFlags,
        _In_ const RECT *prc,
        _In_ int nShow) PURE;
};

/**
 * @brief Splits the next comma or space separated token off the command line.
 */
static
PWSTR
NextToken(
    _Inout_ PWSTR *ppszCursor)
{
    PWSTR psz = *ppszCursor;
    while (*psz == L' ' || *psz == L',')
        psz++;

    if (!*psz)
        return NULL;

    PWSTR pszToken = psz;
    if (*psz == L'"')
    {
        pszToken = ++psz;
        while (*psz && *psz != L'"')
            psz++;
    }
    else
    {
        while (*psz && *psz != L',')
            psz++;
    }

    if (*psz)
        *psz++ = UNICODE_NULL;

    *ppszCursor = psz;
    StrTrimW(pszToken, L" ");
    return pszToken;
}

/**
 * @brief Reads the target folder and the launch flags from the command line.
 */
static
PIDLIST_ABSOLUTE
ParseCommandLine(
    _Out_ DWORD *pdwFlags)
{
    PIDLIST_ABSOLUTE pidl = NULL;
    PWSTR pszArgs = StrDupW(PathGetArgsW(GetCommandLineW()));
    PWSTR pszCursor = pszArgs;
    PWSTR pszToken;

    *pdwFlags = 0;
    if (!pszArgs)
        return NULL;

    while ((pszToken = NextToken(&pszCursor)) != NULL)
    {
        if (*pszToken == L'/')
        {
            if (!StrCmpIW(pszToken, L"/e"))
                *pdwFlags |= FRAME_LAUNCH_EXPLORE;
            else if (!StrCmpIW(pszToken, L"/select"))
                *pdwFlags |= FRAME_LAUNCH_SELECTITEM;
            continue;
        }

        if (!pidl && *pszToken)
            SHParseDisplayName(pszToken, NULL, &pidl, 0, NULL);
    }

    LocalFree(pszArgs);
    return pidl;
}

int
WINAPI
wWinMain(
    _In_ HINSTANCE hInstance,
    _In_opt_ HINSTANCE hPrevInstance,
    _In_ LPWSTR pszCmdLine,
    _In_ int nShowCmd)
{
    HRESULT hrOle = OleInitialize(NULL);
    DWORD dwFlags;
    PIDLIST_ABSOLUTE pidl = ParseCommandLine(&dwFlags);
    if (!pidl)
        SHGetSpecialFolderLocation(NULL, CSIDL_DRIVES, &pidl);

    /* Browser threads hold this reference until their windows close */
    LONG cRefs = 0;
    IUnknown *punkProcessRef = NULL;
    HRESULT hr = SHCreateThreadRef(&cRefs, &punkProcessRef);
    if (SUCCEEDED(hr))
    {
        SHSetInstanceExplorer(punkProcessRef);

        IFrameExplorerHost *pHost = NULL;
        hr = CoCreateInstance(CLSID_FrameExplorerHost,
                              NULL,
                              CLSCTX_INPROC_SERVER,
                              IID_IFrameExplorerHost,
                              reinterpret_cast<void **>(&pHost));
        if (SUCCEEDED(hr))
        {
            POINT pt = { 0, 0 };
            GetCursorPos(&pt);
            hr = pHost->ShowWindow(pidl, dwFlags, pt, SW_SHOWNORMAL);
            pHost->Release();
        }

        punkProcessRef->Release();

        /* Pump messages until every folder window of this process is gone */
        while (SUCCEEDED(hr) && InterlockedCompareExchange(&cRefs, 0, 0) > 0)
        {
            MSG msg;
            MsgWaitForMultipleObjects(0, NULL, FALSE, 1000, QS_ALLINPUT);
            while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }

        SHSetInstanceExplorer(NULL);
    }

    ILFree(pidl);
    if (SUCCEEDED(hrOle))
        OleUninitialize();

    return SUCCEEDED(hr) ? 0 : 1;
}
