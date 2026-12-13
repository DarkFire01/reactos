/*
 * PROJECT:     ReactOS shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Shell classes the desktop process serves to other processes
 */

#include "shelldesktop.h"
#include <exdisp.h>
#include "localserver.h"

WINE_DEFAULT_DEBUG_CHANNEL(desktop);

EXTERN_C HRESULT WINAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, LPVOID *ppv);

/* Class factories ExplorerFrame registers for the window list and the browser window */
static const CLSID SHELL32_ClsidShellWindowsCF =
    {0xd92bd3b9, 0x99a0, 0x4334, {0xa4, 0x97, 0x11, 0xbc, 0xb0, 0x93, 0xe9, 0xd2}};
static const CLSID SHELL32_ClsidShellBrowserWindowCF =
    {0x5da8fe1f, 0xf485, 0x4516, {0xbe, 0x06, 0x42, 0x6b, 0x0d, 0xdd, 0xf5, 0x55}};

/* How long a caller waits for the desktop to start serving a class */
#define SHELL32_LOCAL_SERVER_TIMEOUT 10000

typedef struct _SHELL32_LOCAL_SERVER
{
    const CLSID *Clsid;
    const CLSID *Factory;  /* NULL when shell32 itself provides the class */
    BOOL Agile;
} SHELL32_LOCAL_SERVER;

static const SHELL32_LOCAL_SERVER g_LocalServers[] =
{
    { &CLSID_ShellWindows, &SHELL32_ClsidShellWindowsCF, FALSE },
    { &CLSID_ShellBrowserWindow, &SHELL32_ClsidShellBrowserWindowCF, FALSE },
};

/* Registration cookies of the classes the desktop serves, touched only on the desktop thread */
static DWORD g_LocalServerCookies[_countof(g_LocalServers)];

static
INT
SHELL32_FindLocalServer(
    _In_ REFCLSID rclsid)
{
    INT Index;

    for (Index = 0; Index < (INT)_countof(g_LocalServers); Index++)
    {
        if (IsEqualCLSID(rclsid, *g_LocalServers[Index].Clsid))
            return Index;
    }
    return -1;
}

/**
 * Registers the class object of a table entry for other processes. A factory that
 * hands out a class factory of its own has that one registered instead.
 */
static
HRESULT
SHELL32_RegisterLocalServer(
    _In_ INT Index,
    _Out_ DWORD *Cookie)
{
    const SHELL32_LOCAL_SERVER *Entry = &g_LocalServers[Index];
    CComPtr<IClassFactory> Factory;
    CComPtr<IUnknown> Inner;
    IUnknown *Registered;
    DWORD Flags;
    HRESULT hr;

    *Cookie = 0;
    if (Entry->Factory)
        hr = CoCreateInstance(*Entry->Factory, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARG(IClassFactory, &Factory));
    else
        hr = DllGetClassObject(*Entry->Clsid, IID_PPV_ARG(IClassFactory, &Factory));
    if (FAILED(hr))
        return hr;

    Registered = Factory;
    if (SUCCEEDED(Factory->CreateInstance(NULL, IID_IClassFactory, (void **)&Inner)))
        Registered = Inner;

    Flags = REGCLS_MULTIPLEUSE;
    if (Entry->Agile)
        Flags |= REGCLS_AGILE;
    return CoRegisterClassObject(*Entry->Clsid, Registered, CLSCTX_LOCAL_SERVER, Flags, Cookie);
}

/** Desktop side of WM_DESKTOP_LOCAL_SERVER. */
LRESULT
SHELL32_DesktopLocalServer(
    _In_ BOOL Serve,
    _In_ LPARAM Index)
{
    DWORD Cookie;

    if (Index < 0 || Index >= (LPARAM)_countof(g_LocalServers))
        return FALSE;

    if (!Serve)
    {
        if (g_LocalServerCookies[Index])
        {
            CoRevokeClassObject(g_LocalServerCookies[Index]);
            g_LocalServerCookies[Index] = 0;
        }
        return TRUE;
    }

    if (g_LocalServerCookies[Index])
        return TRUE;

    if (FAILED(SHELL32_RegisterLocalServer((INT)Index, &Cookie)))
    {
        WARN("Cannot serve local server %ld\n", (LONG)Index);
        return FALSE;
    }
    g_LocalServerCookies[Index] = Cookie;
    return TRUE;
}

VOID
SHELL32_DesktopRevokeLocalServers(VOID)
{
    LPARAM Index;

    for (Index = 0; Index < (LPARAM)_countof(g_LocalServers); Index++)
        SHELL32_DesktopLocalServer(FALSE, Index);
}

/**
 * Asks the desktop to serve the class. A rundll32 host serves it itself when there
 * is no desktop or the desktop could not, and keeps serving until it is told to quit.
 */
static
VOID
SHELL32_CreateDesktopLocalServer(
    _In_ REFCLSID rclsid,
    _In_ BOOL RunDll)
{
    DWORD_PTR Result = 0;
    DWORD Cookie;
    HWND Desktop;
    INT Index;
    MSG Msg;

    Index = SHELL32_FindLocalServer(rclsid);
    if (Index < 0)
        return;

    Desktop = GetShellWindow();
    if (Desktop && SendMessageTimeoutW(Desktop, WM_DESKTOP_LOCAL_SERVER, TRUE, Index,
                                       SMTO_ABORTIFHUNG | SMTO_BLOCK, SHELL32_LOCAL_SERVER_TIMEOUT, &Result))
    {
        if (!RunDll || Result)
            return;
    }
    else if (!RunDll)
    {
        return;
    }

    if (g_LocalServers[Index].Agile)
        CoInitializeEx(NULL, COINIT_MULTITHREADED);
    else
        CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    if (SUCCEEDED(SHELL32_RegisterLocalServer(Index, &Cookie)))
    {
        while (GetMessageW(&Msg, NULL, 0, 0))
        {
            TranslateMessage(&Msg);
            DispatchMessageW(&Msg);
        }
        CoRevokeClassObject(Cookie);
    }
    CoUninitialize();
}

/* Processes below medium integrity may not reach the desktop's servers */
static
BOOL
SHELL32_IsLowIntegrityProcess(VOID)
{
    BYTE Buffer[sizeof(TOKEN_MANDATORY_LABEL) + SECURITY_MAX_SID_SIZE];
    TOKEN_MANDATORY_LABEL *Label = (TOKEN_MANDATORY_LABEL *)Buffer;
    HANDLE Token;
    DWORD Size;
    DWORD Level;
    BOOL Low = FALSE;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
        return FALSE;

    if (GetTokenInformation(Token, TokenIntegrityLevel, Label, sizeof(Buffer), &Size) &&
        IsValidSid(Label->Label.Sid) && *GetSidSubAuthorityCount(Label->Label.Sid))
    {
        Level = *GetSidSubAuthority(Label->Label.Sid, *GetSidSubAuthorityCount(Label->Label.Sid) - 1);
        Low = (Level < SECURITY_MANDATORY_MEDIUM_RID);
    }
    CloseHandle(Token);
    return Low;
}

/*************************************************************************
 *  SHELL32_SHCreateLocalServer
 *
 * Makes sure the desktop serves the class, then creates it out of process.
 */
EXTERN_C
HRESULT
WINAPI
SHCreateLocalServer(
    _In_ REFCLSID rclsid,
    _In_ DWORD dwClsContext,
    _In_ REFIID riid,
    _Outptr_ void **ppv)
{
    if (SHELL32_IsLowIntegrityProcess())
    {
        *ppv = NULL;
        return E_ACCESSDENIED;
    }

    SHELL32_CreateDesktopLocalServer(rclsid, FALSE);
    return CoCreateInstance(rclsid, NULL, dwClsContext | CLSCTX_LOCAL_SERVER, riid, ppv);
}

/*************************************************************************
 *  SHCreateLocalServerRunDll
 *
 * LocalServer32 entry of the shell classes: rundll32 shell32.dll,SHCreateLocalServerRunDll {clsid}
 */
EXTERN_C
VOID
WINAPI
SHCreateLocalServerRunDll(
    _In_opt_ HWND hwnd,
    _In_opt_ HINSTANCE hInstance,
    _In_ LPSTR pszCmdLine,
    _In_ INT nCmdShow)
{
    GUID Clsid = GUID_NULL;

    UNREFERENCED_PARAMETER(hwnd);
    UNREFERENCED_PARAMETER(hInstance);
    UNREFERENCED_PARAMETER(nCmdShow);

    if (pszCmdLine && GUIDFromStringA(pszCmdLine, &Clsid))
        SHELL32_CreateDesktopLocalServer(Clsid, TRUE);
}
