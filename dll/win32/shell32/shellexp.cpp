/*
 * PROJECT:     shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Shell exports used by the Windows 10 and 11 explorer
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"
#include <propvarutil.h>
#include <propkey.h>

WINE_DEFAULT_DEBUG_CHANNEL(shell);

/* SHChangeNotifyRegisterThread states */
typedef enum _SHELL_CN_THREAD_STATUS
{
    ShellCnThreadEnable = 0,
    ShellCnThreadDisable = 1
} SHELL_CN_THREAD_STATUS;

/* Explorer server mode that marks the desktop process */
#define SHELL_SERVER_MODE_DESKTOP   3

/* Tray message that loads or unloads an in-process service object */
#define SHELL_TRAY_LOAD_INPROC      (WM_USER + 0xEE)

/* Flags carried with the service object request */
#define SHELL_INPROC_DISABLE        2
#define SHELL_INPROC_ENABLE         3

static LONG g_ShellServerMode;
static LONG g_ShellExplorerState;
static DWORD g_ShellThreadFlagsSlot = TLS_OUT_OF_INDEXES;
static DWORD g_ShellChangeThreadSlot = TLS_OUT_OF_INDEXES;
static DWORD g_ShellIconCacheSlot = TLS_OUT_OF_INDEXES;

typedef struct _SHELL_INPROC_REQUEST
{
    CLSID Clsid;
    DWORD Flags;
} SHELL_INPROC_REQUEST;

typedef HANDLE (WINAPI *PFN_SHELL_ALLOC_SHARED)(LPCVOID, DWORD, DWORD);
typedef BOOL (WINAPI *PFN_SHELL_FREE_SHARED)(HANDLE, DWORD);

/* Session control object that ends the remote session */
static const CLSID CLSID_ShellSessionControl =
    { 0xf9bcb2f0, 0x7df0, 0x4a39, { 0x93, 0x2e, 0xbd, 0xef, 0x29, 0xdf, 0xb1, 0x6b } };

struct DECLSPEC_UUID("3d941c1a-a204-4435-a8a1-d91ed05896a5") DECLSPEC_NOVTABLE
IShellSessionControl : public IUnknown
{
    STDMETHOD(Disconnect)(_In_ DWORD dwFlags) PURE;
};

static const IID IID_IShellSessionControl =
    { 0x3d941c1a, 0xa204, 0x4435, { 0xa8, 0xa1, 0xd9, 0x1e, 0xd0, 0x58, 0x96, 0xa5 } };

#ifndef RRF_SUBKEY_WOW6464KEY
#define RRF_SUBKEY_WOW6464KEY   0x00010000
#endif

/* Parent relative name meant for display */
#define SHELL_SIGDN_PARENTRELATIVEFORUI ((SIGDN)0x80094001)

/* NONCLIENTMETRICSW layout before Vista; winuser.h hides it without wingdi.h */
typedef struct _SHELL_NONCLIENT_METRICS
{
    UINT cbSize;
    INT iBorderWidth;
    INT iScrollWidth;
    INT iScrollHeight;
    INT iCaptionWidth;
    INT iCaptionHeight;
    LOGFONTW lfCaptionFont;
    INT iSmCaptionWidth;
    INT iSmCaptionHeight;
    LOGFONTW lfSmCaptionFont;
    INT iMenuWidth;
    INT iMenuHeight;
    LOGFONTW lfMenuFont;
    LOGFONTW lfStatusFont;
    LOGFONTW lfMessageFont;
} SHELL_NONCLIENT_METRICS;

/* Allocates a slot once; a losing thread frees its own */
static
DWORD
ShellLazyTlsSlot(
    _Inout_ DWORD *pdwSlot)
{
    DWORD dwSlot = *pdwSlot;

    if (dwSlot == TLS_OUT_OF_INDEXES)
    {
        DWORD dwNew = TlsAlloc();
        if (dwNew != TLS_OUT_OF_INDEXES)
        {
            dwSlot = (DWORD)InterlockedCompareExchange((LONG *)pdwSlot, (LONG)dwNew, (LONG)TLS_OUT_OF_INDEXES);
            if (dwSlot == TLS_OUT_OF_INDEXES)
                dwSlot = dwNew;
            else
                TlsFree(dwNew);
        }
    }
    return dwSlot;
}

static
HRESULT
ShellResultFromLastError(VOID)
{
    DWORD dwError = GetLastError();

    return dwError ? HRESULT_FROM_WIN32(dwError) : S_OK;
}

/* Shared memory goes through shcore so Windows explorer can lock it */
static
FARPROC
ShellCoreProc(
    _In_ WORD wOrdinal)
{
    HMODULE hShcore = GetModuleHandleW(L"shcore.dll");

    return hShcore ? GetProcAddress(hShcore, MAKEINTRESOURCEA(wOrdinal)) : NULL;
}

/*************************************************************************
 * SHCloseDesktopHandle        [SHELL32.206]
 */
EXTERN_C
ULONG
WINAPI
SHCloseDesktopHandle(
    _In_ HANDLE hDesktop)
{
    if (!hDesktop)
        return 0;
    return static_cast<IShellBrowser *>(hDesktop)->Release();
}

/* A full screen topmost foreground window can veto session changes */
static
HWND
ShellShutdownHookWindow(VOID)
{
    HWND hwnd = GetForegroundWindow();
    MONITORINFO mi = { sizeof(mi) };
    RECT rcWindow, rcCover;
    HMONITOR hMonitor;

    if (!hwnd || !IsWindowVisible(hwnd))
        return NULL;
    if (!(GetWindowLongW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST))
        return NULL;

    hMonitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    if (!hMonitor || !GetMonitorInfoW(hMonitor, &mi))
        return NULL;

    SetRectEmpty(&rcWindow);
    SetRectEmpty(&rcCover);
    GetWindowRect(hwnd, &rcWindow);
    IntersectRect(&rcCover, &rcWindow, &mi.rcMonitor);
    return EqualRect(&rcCover, &mi.rcMonitor) ? hwnd : NULL;
}

static
BOOL
ShellShutdownHookHandled(
    _In_z_ PCWSTR pszMessage)
{
    HWND hwndHook = ShellShutdownHookWindow();
    DWORD_PTR dwResult = 0;
    UINT uMsg;

    if (!hwndHook)
        return FALSE;

    uMsg = RegisterWindowMessageW(pszMessage);
    if (!uMsg)
        return FALSE;

    if (!SendMessageTimeoutW(hwndHook, uMsg, 0, 0, SMTO_ABORTIFHUNG, 1000, &dwResult))
        return FALSE;
    return dwResult == (DWORD_PTR)-1;
}

/*************************************************************************
 * DisconnectWindowsDialog        [SHELL32.254]
 */
EXTERN_C
DWORD
WINAPI
DisconnectWindowsDialog(
    _In_opt_ HWND hwndParent)
{
    CComPtr<IShellSessionControl> pSession;

    UNREFERENCED_PARAMETER(hwndParent);

    if (ShellShutdownHookHandled(L"ShellShutdown_Disconnect"))
        return 0;

    if (SUCCEEDED(CoCreateInstance(CLSID_ShellSessionControl, NULL, CLSCTX_INPROC_SERVER,
                                   IID_PPV_ARG(IShellSessionControl, &pSession))))
    {
        pSession->Disconnect(0);
    }
    return 0;
}

/*************************************************************************
 * SHRegisterDarwinLink        [SHELL32.731]
 *
 * Retired on Windows 11; the export reports failure and does nothing.
 */
EXTERN_C
BOOL
WINAPI
SHRegisterDarwinLink(
    _In_opt_ LPCITEMIDLIST pidl,
    _In_opt_ PCWSTR pszDarwinId,
    _In_ BOOL fUpdate)
{
    UNREFERENCED_PARAMETER(pidl);
    UNREFERENCED_PARAMETER(pszDarwinId);
    UNREFERENCED_PARAMETER(fUpdate);
    return FALSE;
}

/*************************************************************************
 * SHEnableServiceObject        [SHELL32.@]
 */
EXTERN_C
HRESULT
WINAPI
SHEnableServiceObject(
    _In_ REFCLSID rclsid,
    _In_ BOOL fEnable)
{
    PFN_SHELL_ALLOC_SHARED pfnAlloc = (PFN_SHELL_ALLOC_SHARED)ShellCoreProc(182);
    PFN_SHELL_FREE_SHARED pfnFree = (PFN_SHELL_FREE_SHARED)ShellCoreProc(187);
    SHELL_INPROC_REQUEST Request;
    DWORD dwTrayProcess = 0;
    HANDLE hShared;
    HWND hwndTray;

    hwndTray = FindWindowW(L"Shell_TrayWnd", NULL);
    if (!hwndTray)
        return HRESULT_FROM_WIN32(ERROR_SERVICE_NOT_ACTIVE);

    Request.Clsid = rclsid;
    Request.Flags = fEnable ? SHELL_INPROC_ENABLE : SHELL_INPROC_DISABLE;
    GetWindowThreadProcessId(hwndTray, &dwTrayProcess);

    hShared = pfnAlloc ? pfnAlloc(&Request, sizeof(Request), dwTrayProcess) : NULL;
    if (!hShared)
        return E_OUTOFMEMORY;

    if (PostMessageW(hwndTray, SHELL_TRAY_LOAD_INPROC, GetCurrentProcessId(), (LPARAM)hShared))
        return S_OK;

    if (pfnFree)
        pfnFree(hShared, dwTrayProcess);
    return E_UNEXPECTED;
}

/*************************************************************************
 * SetExplorerServerMode        [SHELL32.899]
 */
EXTERN_C
HRESULT
WINAPI
SetExplorerServerMode(
    _In_ INT iMode)
{
    InterlockedExchange(&g_ShellServerMode, iMode);
    return S_OK;
}

/*************************************************************************
 * IsDesktopExplorerProcess        [SHELL32.942]
 */
EXTERN_C
BOOL
WINAPI
IsDesktopExplorerProcess(VOID)
{
    return g_ShellServerMode == SHELL_SERVER_MODE_DESKTOP;
}

/* The host list also names rdpinit.exe, but that entry never matches there */
static
BOOL
ShellIsShellExecutable(
    _In_z_ PCWSTR pszPath)
{
    static PCWSTR const s_ShellImages[] =
    {
        L"%SystemRoot%\\explorer.exe",
        L"%SystemRoot%\\ppishell.exe"
    };
    WCHAR szImage[MAX_PATH];
    UINT i;

    for (i = 0; i < _countof(s_ShellImages); i++)
    {
        if (ExpandEnvironmentStringsW(s_ShellImages[i], szImage, _countof(szImage)) &&
            CompareStringOrdinal(pszPath, -1, szImage, -1, TRUE) == CSTR_EQUAL)
        {
            return TRUE;
        }
    }
    return FALSE;
}

/*************************************************************************
 * IsProcessAnExplorer        [SHELL32.941]
 */
EXTERN_C
BOOL
WINAPI
IsProcessAnExplorer(VOID)
{
    WCHAR szModule[MAX_PATH];
    LONG lState = g_ShellExplorerState;

    if (!lState)
    {
        lState = 2;
        if (GetModuleFileNameW(NULL, szModule, _countof(szModule)) && ShellIsShellExecutable(szModule))
            lState = 1;
        InterlockedExchange(&g_ShellExplorerState, lState);
    }
    return lState == 1;
}

/*************************************************************************
 * SetThreadFlagsStub        [SHELL32.904]
 */
EXTERN_C
HRESULT
WINAPI
SetThreadFlagsStub(
    _In_ DWORD dwMask,
    _In_ DWORD dwFlags)
{
    DWORD dwSlot = ShellLazyTlsSlot(&g_ShellThreadFlagsSlot);
    DWORD_PTR dwCurrent;
    HRESULT hr;

    if (dwSlot == TLS_OUT_OF_INDEXES)
        return E_FAIL;

    SetLastError(ERROR_SUCCESS);
    dwCurrent = (DWORD_PTR)TlsGetValue(dwSlot);
    hr = ShellResultFromLastError();
    if (SUCCEEDED(hr))
        TlsSetValue(dwSlot, (PVOID)((dwCurrent & ~(DWORD_PTR)dwMask) | (DWORD_PTR)dwFlags));
    return hr;
}

/*************************************************************************
 * GetThreadFlagsStub        [SHELL32.905]
 */
EXTERN_C
HRESULT
WINAPI
GetThreadFlagsStub(
    _In_ DWORD dwMask,
    _Out_ DWORD *pdwFlags)
{
    DWORD_PTR dwCurrent;
    HRESULT hr;

    *pdwFlags = 0;
    if (g_ShellThreadFlagsSlot == TLS_OUT_OF_INDEXES)
        return S_OK;

    SetLastError(ERROR_SUCCESS);
    dwCurrent = (DWORD_PTR)TlsGetValue(g_ShellThreadFlagsSlot);
    hr = ShellResultFromLastError();
    if (SUCCEEDED(hr))
        *pdwFlags = (DWORD)dwCurrent & dwMask;
    return hr;
}

/*************************************************************************
 * FreeThreadIconCache        [SHELL32.906]
 *
 * Drops the icon cache object this thread keeps, if it has one.
 */
EXTERN_C
HRESULT
WINAPI
FreeThreadIconCache(VOID)
{
    IUnknown *punkCache;

    if (g_ShellIconCacheSlot == TLS_OUT_OF_INDEXES)
        return S_FALSE;

    punkCache = (IUnknown *)TlsGetValue(g_ShellIconCacheSlot);
    if (!punkCache)
        return S_FALSE;

    TlsSetValue(g_ShellIconCacheSlot, NULL);
    punkCache->Release();
    return S_OK;
}

/*************************************************************************
 * SHKnownFolderFromCSIDLStub        [SHELL32.833]
 */
EXTERN_C
HRESULT
WINAPI
SHKnownFolderFromCSIDL(
    _In_ INT csidl,
    _Out_ KNOWNFOLDERID *pkfid)
{
    static const struct
    {
        INT Csidl;
        const KNOWNFOLDERID *Id;
    } s_FolderMap[] =
    {
        { CSIDL_DESKTOP, &FOLDERID_Desktop },
        { CSIDL_DESKTOPDIRECTORY, &FOLDERID_Desktop },
        { CSIDL_PROGRAMS, &FOLDERID_Programs },
        { CSIDL_COMMON_DESKTOPDIRECTORY, &FOLDERID_PublicDesktop },
        { CSIDL_WINDOWS, &FOLDERID_Windows },
        { CSIDL_SYSTEM, &FOLDERID_System },
        { CSIDL_PERSONAL, &FOLDERID_Documents },
        { CSIDL_STARTMENU, &FOLDERID_StartMenu },
        { CSIDL_COMMON_STARTMENU, &FOLDERID_CommonStartMenu },
        { CSIDL_COMMON_PROGRAMS, &FOLDERID_CommonPrograms },
        { CSIDL_BITBUCKET, &FOLDERID_RecycleBinFolder },
        { CSIDL_FAVORITES, &FOLDERID_Favorites },
        { CSIDL_FONTS, &FOLDERID_Fonts },
        { CSIDL_RECENT, &FOLDERID_Recent },
        { CSIDL_PROFILE, &FOLDERID_Profile },
        { CSIDL_MYMUSIC, &FOLDERID_Music },
        { CSIDL_MYVIDEO, &FOLDERID_Videos },
        { CSIDL_MYPICTURES, &FOLDERID_Pictures },
        { CSIDL_CDBURN_AREA, &FOLDERID_CDBurning },
        { CSIDL_INTERNET, &FOLDERID_InternetFolder },
        { CSIDL_LOCAL_APPDATA, &FOLDERID_LocalAppData },
        { CSIDL_SYSTEMX86, &FOLDERID_SystemX86 },
        { CSIDL_CONTROLS, &FOLDERID_ControlPanelFolder },
        { CSIDL_NETWORK, &FOLDERID_NetworkFolder },
        { CSIDL_DRIVES, &FOLDERID_ComputerFolder },
        { CSIDL_APPDATA, &FOLDERID_RoamingAppData },
        { CSIDL_PRINTERS, &FOLDERID_PrintersFolder },
        { CSIDL_SENDTO, &FOLDERID_SendTo },
        { CSIDL_COMMON_FAVORITES, &FOLDERID_Favorites },
        { CSIDL_NETHOOD, &FOLDERID_NetHood },
        { CSIDL_PRINTHOOD, &FOLDERID_PrintHood },
        { CSIDL_TEMPLATES, &FOLDERID_Templates },
        { CSIDL_COMMON_STARTUP, &FOLDERID_CommonStartup },
        { CSIDL_COMMON_ALTSTARTUP, &FOLDERID_CommonStartup },
        { CSIDL_COMMON_APPDATA, &FOLDERID_ProgramData },
        { CSIDL_COMMON_TEMPLATES, &FOLDERID_CommonTemplates },
        { CSIDL_COMMON_DOCUMENTS, &FOLDERID_PublicDocuments },
        { CSIDL_INTERNET_CACHE, &FOLDERID_InternetCache },
        { CSIDL_COOKIES, &FOLDERID_Cookies },
        { CSIDL_HISTORY, &FOLDERID_History },
        { CSIDL_PROGRAM_FILESX86, &FOLDERID_ProgramFilesX86 },
        { CSIDL_PROGRAM_FILES_COMMONX86, &FOLDERID_ProgramFilesCommonX86 },
        { CSIDL_PROGRAM_FILES, &FOLDERID_ProgramFiles },
        { CSIDL_PROGRAM_FILES_COMMON, &FOLDERID_ProgramFilesCommon },
        { CSIDL_ADMINTOOLS, &FOLDERID_AdminTools },
        { CSIDL_COMMON_ADMINTOOLS, &FOLDERID_CommonAdminTools },
        { CSIDL_COMMON_PICTURES, &FOLDERID_PublicPictures },
        { CSIDL_COMMON_MUSIC, &FOLDERID_PublicMusic },
        { CSIDL_COMMON_VIDEO, &FOLDERID_PublicVideos },
        { CSIDL_RESOURCES, &FOLDERID_ResourceDir },
        { CSIDL_RESOURCES_LOCALIZED, &FOLDERID_LocalizedResourcesDir },
        { CSIDL_COMMON_OEM_LINKS, &FOLDERID_CommonOEMLinks },
        { CSIDL_COMPUTERSNEARME, &FOLDERID_NetworkFolder },
        { CSIDL_CONNECTIONS, &FOLDERID_ConnectionsFolder },
        { CSIDL_STARTUP, &FOLDERID_Startup },
        { CSIDL_ALTSTARTUP, &FOLDERID_Startup }
    };
    INT csidlBase = csidl & ~CSIDL_FLAG_MASK;
    UINT i;

    *pkfid = GUID_NULL;
    for (i = 0; i < _countof(s_FolderMap); i++)
    {
        if (s_FolderMap[i].Csidl == csidlBase)
        {
            *pkfid = *s_FolderMap[i].Id;
            break;
        }
    }
    return IsEqualGUID(*pkfid, GUID_NULL) ? E_INVALIDARG : S_OK;
}

/* Builds "name (parent)" for a path that has a parent folder */
static
HRESULT
ShellPathDisplayNameAlloc(
    _In_z_ PCWSTR pszPath,
    _Outptr_ PWSTR *ppszName)
{
    WCHAR szFormat[32];
    CComHeapPtr<WCHAR> pszCopy;
    CStringW strResult;
    PWSTR pszSplit;
    HRESULT hr;

    *ppszName = NULL;
    hr = SHStrDupW(pszPath, &pszCopy);
    if (FAILED(hr))
        return hr;

    pszSplit = PathFindFileNameW(pszCopy);
    while (pszSplit > pszCopy && *pszSplit != L'\\')
        pszSplit -= 1;

    if (pszSplit > pszCopy)
    {
        *pszSplit = UNICODE_NULL;
        if (!LoadStringW(shell32_hInstance, IDS_PATH_DISPLAY_NAME, szFormat, _countof(szFormat)))
            StringCchCopyW(szFormat, _countof(szFormat), L"%s (%s)");
        strResult.Format(szFormat, pszSplit + 1, (PCWSTR)pszCopy);
    }
    else
    {
        strResult = pszPath;
    }

    return SHStrDupW(strResult, ppszName);
}

/*************************************************************************
 * PathGetPathDisplayName        [SHELL32.840]
 */
EXTERN_C
HRESULT
WINAPI
PathGetPathDisplayName(
    _In_z_ PCWSTR pszPath,
    _Out_writes_(cchName) PWSTR pszName,
    _In_ UINT cchName)
{
    CComHeapPtr<WCHAR> pszAlloc;
    HRESULT hr;

    *pszName = UNICODE_NULL;
    hr = ShellPathDisplayNameAlloc(pszPath, &pszAlloc);
    if (SUCCEEDED(hr))
        hr = StringCchCopyW(pszName, cchName, pszAlloc);
    return hr;
}

/* Measures text in the menu font; height covers at least the menu line */
static
BOOL
ShellMeasureMenuText(
    _In_z_ PCWSTR pszText,
    _Out_ SIZE *psize)
{
    SHELL_NONCLIENT_METRICS ncm;
    HFONT hFont, hOldFont;
    BOOL bOk = FALSE;
    HDC hdc;

    psize->cx = 0;
    psize->cy = 0;
    hdc = GetDC(NULL);
    if (!hdc)
        return FALSE;

    ZeroMemory(&ncm, sizeof(ncm));
    ncm.cbSize = sizeof(ncm);
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0))
    {
        hFont = CreateFontIndirectW(&ncm.lfMenuFont);
        if (hFont)
        {
            hOldFont = (HFONT)SelectObject(hdc, hFont);
            GetTextExtentPointW(hdc, pszText, lstrlenW(pszText), psize);
            psize->cy = max(psize->cy, ncm.iMenuHeight);
            SelectObject(hdc, hOldFont);
            DeleteObject(hFont);
            bOk = TRUE;
        }
    }
    ReleaseDC(NULL, hdc);
    return bOk;
}

/*************************************************************************
 * MeasureMenuItem        [SHELL32.829]
 */
EXTERN_C
BOOL
WINAPI
MeasureMenuItem(
    _Inout_ MEASUREITEMSTRUCT *pmis,
    _In_z_ PCWSTR pszText,
    _In_ BOOL fSubMenu,
    _In_opt_ HIMAGELIST himl)
{
    INT cxIcon = 0, cyIcon = 0, cxArrow = 0;
    SIZE sizeText;

    if (!ShellMeasureMenuText(pszText, &sizeText))
        return FALSE;

    if (himl && ImageList_GetIconSize(himl, &cxIcon, &cyIcon))
        cxIcon += 6;

    pmis->itemHeight = max(sizeText.cy, GetSystemMetrics(SM_CYSMICON) + 3);
    if (fSubMenu)
        cxArrow = GetSystemMetrics(SM_CXSMICON);
    pmis->itemWidth = cxIcon + 12 + cxArrow + sizeText.cx;
    return TRUE;
}

/*************************************************************************
 * SetWindowRelaunchProperties        [SHELL32.893]
 */
EXTERN_C
HRESULT
WINAPI
SetWindowRelaunchProperties(
    _In_ HWND hwnd,
    _In_opt_ PCWSTR pszAppID,
    _In_opt_ PCWSTR pszRelaunchCommand,
    _In_opt_ PCWSTR pszRelaunchIcon,
    _In_opt_ PCWSTR pszRelaunchName,
    _In_ BOOL fPreventPinning)
{
    const PROPERTYKEY *Keys[] =
    {
        &PKEY_AppUserModel_PreventPinning,
        &PKEY_AppUserModel_RelaunchCommand,
        &PKEY_AppUserModel_RelaunchIconResource,
        &PKEY_AppUserModel_RelaunchDisplayNameResource,
        &PKEY_AppUserModel_ID
    };
    PCWSTR Values[] = { NULL, pszRelaunchCommand, pszRelaunchIcon, pszRelaunchName, pszAppID };
    CComPtr<IPropertyStore> pStore;
    PROPVARIANT pv;
    HRESULT hr;
    UINT i;

    hr = SHGetPropertyStoreForWindow(hwnd, IID_PPV_ARG(IPropertyStore, &pStore));
    if (FAILED(hr))
        return hr;

    for (i = 0; i < _countof(Keys) && SUCCEEDED(hr); i++)
    {
        PropVariantInit(&pv);
        if (Values[i])
        {
            hr = InitPropVariantFromString(Values[i], &pv);
        }
        else if (i == 0 && fPreventPinning)
        {
            pv.vt = VT_BOOL;
            pv.boolVal = VARIANT_TRUE;
        }

        if (SUCCEEDED(hr))
        {
            hr = pStore->SetValue(*Keys[i], pv);
            PropVariantClear(&pv);
        }
    }

    /* On failure every relaunch property is removed again */
    if (FAILED(hr))
    {
        PropVariantInit(&pv);
        for (i = 0; i < _countof(Keys); i++)
            pStore->SetValue(*Keys[i], pv);
    }
    return hr;
}

static
HRESULT
ShellSetPreferredDropEffect(
    _In_ IDataObject *pdo,
    _In_ DWORD dwEffect)
{
    FORMATETC fmt = { (CLIPFORMAT)RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECTW), NULL,
                      DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
    STGMEDIUM medium = { TYMED_HGLOBAL };
    DWORD *pdwEffect;
    HRESULT hr;

    medium.hGlobal = GlobalAlloc(GPTR, sizeof(*pdwEffect));
    if (!medium.hGlobal)
        return E_OUTOFMEMORY;

    pdwEffect = (DWORD *)medium.hGlobal;
    *pdwEffect = dwEffect;
    hr = pdo->SetData(&fmt, &medium, TRUE);
    if (FAILED(hr))
        GlobalFree(medium.hGlobal);
    return hr;
}

/*************************************************************************
 * SHDoDragDropWithPreferredEffect        [SHELL32.884]
 */
EXTERN_C
HRESULT
WINAPI
SHDoDragDropWithPreferredEffect(
    _In_opt_ HWND hwnd,
    _In_opt_ IShellFolder *psf,
    _In_ LPCITEMIDLIST pidl,
    _In_ DWORD dwPreferredEffect,
    _Out_opt_ DWORD *pdwEffect)
{
    CComPtr<IShellFolder> pFolder;
    CComPtr<IDataObject> pData;
    CComPtr<IDragSourceHelper> pHelper;
    LPCITEMIDLIST pidlChild = NULL;
    SFGAOF sfgao = SFGAO_CANCOPY | SFGAO_CANMOVE | SFGAO_CANLINK;
    DWORD dwAllowed, dwResult;
    HRESULT hr = S_OK;

    if (psf)
    {
        pFolder = psf;
        pidlChild = pidl;
    }
    else
    {
        hr = SHBindToParent(pidl, IID_PPV_ARG(IShellFolder, &pFolder), &pidlChild);
    }

    if (!pFolder)
        return hr;

    pFolder->GetAttributesOf(1, &pidlChild, &sfgao);
    hr = pFolder->GetUIObjectOf(NULL, 1, &pidlChild, IID_IDataObject, NULL, (void **)&pData);
    if (FAILED(hr))
        return hr;

    dwAllowed = sfgao & (DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK);
    if (dwAllowed & dwPreferredEffect)
        ShellSetPreferredDropEffect(pData, dwPreferredEffect);

    if (SUCCEEDED(CoCreateInstance(CLSID_DragDropHelper, NULL, CLSCTX_INPROC_SERVER,
                                   IID_PPV_ARG(IDragSourceHelper, &pHelper))))
    {
        pHelper->InitializeFromWindow(hwnd, NULL, pData);
    }

    dwResult = dwAllowed;
    hr = SHDoDragDrop(hwnd, pData, NULL, dwAllowed, &dwResult);
    if (pdwEffect)
        *pdwEffect = dwResult;
    return hr;
}

static
BOOL
ShellIsEduMode(VOID)
{
    static LONG s_lEduMode = -1;
    DWORD dwValue = 0, cbValue = sizeof(dwValue);
    LONG lMode = s_lEduMode;

    if (lMode < 0)
    {
        lMode = 0;
        if (RegGetValueW(HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Windows\\CurrentVersion\\SharedPC",
                         L"EduSharedPCMode", RRF_RT_REG_DWORD | RRF_SUBKEY_WOW6464KEY, NULL,
                         &dwValue, &cbValue) == ERROR_SUCCESS && dwValue == 1)
        {
            lMode = 1;
        }
        InterlockedExchange(&s_lEduMode, lMode);
    }
    return lMode == 1;
}

/* Items shown by the search folders report the restriction against their parent */
static
BOOL
ShellIsSearchResultItem(
    _In_ IShellItem *psi)
{
    static const CLSID s_SearchFolders[] =
    {
        { 0xb2952b16, 0x0e07, 0x4e5a, { 0xb9, 0x93, 0x58, 0xc5, 0x2c, 0xb9, 0x4c, 0xae } },
        { 0x1bef2128, 0x2f96, 0x4500, { 0xba, 0x7c, 0x09, 0x8d, 0xc0, 0x04, 0x9c, 0xb2 } },
        { 0x04731b67, 0xd933, 0x450a, { 0x90, 0xe6, 0x4a, 0xcd, 0x2e, 0x94, 0x08, 0xfe } }
    };
    CComPtr<IShellItem> pParent;
    CComPtr<IPersist> pPersist;
    CLSID clsid;
    UINT i;

    if (FAILED(psi->GetParent(&pParent)))
        return FALSE;
    if (FAILED(pParent->BindToHandler(NULL, BHID_SFObject, IID_PPV_ARG(IPersist, &pPersist))))
        return FALSE;
    if (FAILED(pPersist->GetClassID(&clsid)))
        return FALSE;

    for (i = 0; i < _countof(s_SearchFolders); i++)
    {
        if (IsEqualCLSID(clsid, s_SearchFolders[i]))
            return TRUE;
    }
    return FALSE;
}

/*************************************************************************
 * ReportNavigationRestriction        [SHELL32.945]
 */
EXTERN_C
HRESULT
WINAPI
ReportNavigationRestriction(
    _In_ IShellItem *psi,
    _In_opt_ HWND hwndOwner)
{
    WCHAR szTitle[128], szFormat[256];
    CComHeapPtr<WCHAR> pszName;
    CStringW strText;
    HRESULT hr;
    PWSTR pch;

    if (!LoadStringW(shell32_hInstance, IDS_NAV_RESTRICTED_TITLE, szTitle, _countof(szTitle)))
        return E_FAIL;

    if (ShellIsSearchResultItem(psi))
    {
        CComPtr<IShellItem> pParent;

        hr = psi->GetParent(&pParent);
        if (SUCCEEDED(hr))
            hr = pParent->GetDisplayName(SHELL_SIGDN_PARENTRELATIVEFORUI, &pszName);
    }
    else
    {
        hr = psi->GetDisplayName(SIGDN_DESKTOPABSOLUTEEDITING, &pszName);
    }
    if (FAILED(hr))
        return hr;

    /* A percent sign in the name must not reach the formatter */
    for (pch = pszName; *pch; pch++)
    {
        if (*pch == L'%')
            *pch = L' ';
    }

    if (!LoadStringW(shell32_hInstance, ShellIsEduMode() ? IDS_NAV_RESTRICTED_ORG : IDS_NAV_RESTRICTED_TEXT,
                     szFormat, _countof(szFormat)))
    {
        return E_FAIL;
    }

    strText.Format(szFormat, (PCWSTR)pszName);
    MessageBoxW(hwndOwner, strText, szTitle, MB_ICONEXCLAMATION);
    return S_OK;
}

EXTERN_C HWND ShellCnGetServerWindow(VOID);

/* Per-thread change client proxy */
typedef struct _SHELL_CN_PROXY
{
    LONG cRef;
    LONG cBusy;
    HDSA hdsaClients;
    HANDLE hDrained;
} SHELL_CN_PROXY, *PSHELL_CN_PROXY;

static
VOID
ShellCnProxyRelease(
    _In_ PSHELL_CN_PROXY pProxy)
{
    if (InterlockedDecrement(&pProxy->cRef) != 0)
        return;

    if (pProxy->hDrained)
        CloseHandle(pProxy->hDrained);
    if (pProxy->hdsaClients)
        DSA_Destroy(pProxy->hdsaClients);
    TlsSetValue(g_ShellChangeThreadSlot, NULL);
    LocalFree(pProxy);
}

/* Returns the thread proxy with a reference, creating it when asked */
static
PSHELL_CN_PROXY
ShellCnProxyGet(
    _In_ BOOL bCreate)
{
    DWORD dwSlot = ShellLazyTlsSlot(&g_ShellChangeThreadSlot);
    PSHELL_CN_PROXY pProxy;

    if (dwSlot == TLS_OUT_OF_INDEXES)
        return NULL;

    pProxy = (PSHELL_CN_PROXY)TlsGetValue(dwSlot);
    if (pProxy)
    {
        InterlockedIncrement(&pProxy->cRef);
        return pProxy;
    }
    if (!bCreate)
        return NULL;

    pProxy = (PSHELL_CN_PROXY)LocalAlloc(LPTR, sizeof(*pProxy));
    if (!pProxy)
        return NULL;

    pProxy->hdsaClients = DSA_Create(sizeof(ULONG), 4);
    if (!pProxy->hdsaClients)
    {
        LocalFree(pProxy);
        return NULL;
    }
    pProxy->cRef = 1;
    TlsSetValue(dwSlot, pProxy);
    return pProxy;
}

/* Pumps sent messages until hEvent is signaled or dwTimeout runs out */
static
DWORD
ShellCnWaitSentMessages(
    _In_ HANDLE hEvent,
    _In_ DWORD dwTimeout)
{
    DWORD dwStart = GetTickCount();
    DWORD dwLeft = dwTimeout;
    DWORD dwResult;
    MSG msg;

    for (;;)
    {
        dwResult = MsgWaitForMultipleObjectsEx(1, &hEvent, dwLeft, QS_SENDMESSAGE, 0);
        if (dwResult != WAIT_OBJECT_0 + 1)
            break;

        PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE | PM_QS_SENDMESSAGE);
        if (WaitForSingleObject(hEvent, 0) == WAIT_OBJECT_0)
            return WAIT_OBJECT_0;
        if (GetTickCount() - dwStart > dwTimeout)
            return WAIT_TIMEOUT;
        dwLeft = dwTimeout - (GetTickCount() - dwStart);
    }
    return dwResult;
}

/* Records a registration made for a window owned by this thread */
EXTERN_C
VOID
ShellCnProxyAddClient(
    _In_ ULONG nRegID)
{
    PSHELL_CN_PROXY pProxy = ShellCnProxyGet(TRUE);

    if (!pProxy)
        return;

    if (DSA_InsertItem(pProxy->hdsaClients, DA_LAST, &nRegID) != -1)
    {
        InterlockedIncrement(&pProxy->cRef);
        pProxy->cBusy++;
    }
    ShellCnProxyRelease(pProxy);
}

/* Drops a registration of this thread, signaling once none are left */
EXTERN_C
VOID
ShellCnProxyRemoveClient(
    _In_ ULONG nRegID)
{
    PSHELL_CN_PROXY pProxy = ShellCnProxyGet(FALSE);
    INT iItem;

    if (!pProxy)
        return;

    for (iItem = 0; iItem < DSA_GetItemCount(pProxy->hdsaClients); iItem++)
    {
        if (*(ULONG *)DSA_GetItemPtr(pProxy->hdsaClients, iItem) != nRegID)
            continue;

        DSA_DeleteItem(pProxy->hdsaClients, iItem);
        pProxy->cBusy--;
        if (pProxy->hDrained && DSA_GetItemCount(pProxy->hdsaClients) == 0)
            SetEvent(pProxy->hDrained);
        ShellCnProxyRelease(pProxy);
        break;
    }
    ShellCnProxyRelease(pProxy);
}

/*************************************************************************
 * SHChangeNotifyRegisterThread        [SHELL32.@]
 *
 * Keeps the thread change proxy alive while the thread pumps messages and
 * lets outstanding deregistrations finish before the thread goes away.
 */
EXTERN_C
VOID
WINAPI
SHChangeNotifyRegisterThread(
    _In_ SHELL_CN_THREAD_STATUS Status)
{
    PSHELL_CN_PROXY pProxy = ShellCnProxyGet(Status == ShellCnThreadEnable);
    DWORD_PTR dwResult;
    HWND hwndServer;

    if (!pProxy)
        return;

    if (Status == ShellCnThreadEnable)
    {
        pProxy->cBusy++;
        if (!pProxy->hDrained)
            pProxy->hDrained = CreateEventW(NULL, TRUE, FALSE, NULL);
        InterlockedIncrement(&pProxy->cRef);
    }
    else if (pProxy->cBusy > 0)
    {
        pProxy->cBusy--;
        if (pProxy->cBusy == 0 && DSA_GetItemCount(pProxy->hdsaClients) > 0)
        {
            if (pProxy->hDrained)
                ResetEvent(pProxy->hDrained);

            hwndServer = ShellCnGetServerWindow();
            if (hwndServer)
                SendMessageTimeoutW(hwndServer, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 1000, &dwResult);

            if (pProxy->hDrained &&
                ShellCnWaitSentMessages(pProxy->hDrained, 5000) == WAIT_TIMEOUT)
            {
                CloseHandle(pProxy->hDrained);
                pProxy->hDrained = NULL;
            }
        }
        ShellCnProxyRelease(pProxy);
    }
    ShellCnProxyRelease(pProxy);
}

/* Binds the folder above the last ID of pidl, starting at psfRoot or the desktop */
static
HRESULT
ShellBindToIDListParent(
    _In_opt_ IShellFolder *psfRoot,
    _In_ LPCITEMIDLIST pidl,
    _In_opt_ IBindCtx *pbc,
    _In_ REFIID riid,
    _Outptr_ void **ppv,
    _Outptr_opt_ LPCITEMIDLIST *ppidlLast)
{
    HRESULT hr;

    *ppv = NULL;
    if (ppidlLast)
        *ppidlLast = NULL;
    if (!pidl)
        return E_INVALIDARG;

    if (psfRoot && (ILIsEmpty(pidl) || ILIsEmpty(ILGetNext(pidl))))
    {
        hr = psfRoot->QueryInterface(riid, ppv);
    }
    else
    {
        CComPtr<IShellFolder> pRoot;
        CComHeapPtr<ITEMIDLIST> pidlParent(ILClone(pidl));

        if (!pidlParent)
            return E_OUTOFMEMORY;
        ILRemoveLastID(pidlParent);

        if (psfRoot)
            hr = psfRoot->QueryInterface(IID_PPV_ARG(IShellFolder, &pRoot));
        else
            hr = SHGetDesktopFolder(&pRoot);

        if (SUCCEEDED(hr))
        {
            if (ILIsEmpty(pidlParent))
                hr = pRoot->QueryInterface(riid, ppv);
            else
                hr = pRoot->BindToObject(pidlParent, pbc, riid, ppv);

            if (SUCCEEDED(hr) && !*ppv)
                hr = E_FAIL;
        }
    }

    if (SUCCEEDED(hr) && ppidlLast)
        *ppidlLast = ILIsEmpty(pidl) ? pidl : ILFindLastID(pidl);
    return hr;
}

/*************************************************************************
 * SHBindToFolderIDListParent        [SHELL32.@]
 */
EXTERN_C
HRESULT
WINAPI
SHBindToFolderIDListParent(
    _In_opt_ IShellFolder *psfRoot,
    _In_ LPCITEMIDLIST pidl,
    _In_ REFIID riid,
    _Outptr_ void **ppv,
    _Outptr_opt_ LPCITEMIDLIST *ppidlLast)
{
    return ShellBindToIDListParent(psfRoot, pidl, NULL, riid, ppv, ppidlLast);
}

/*************************************************************************
 * SHBindToFolderIDListParentEx        [SHELL32.@]
 */
EXTERN_C
HRESULT
WINAPI
SHBindToFolderIDListParentEx(
    _In_opt_ IShellFolder *psfRoot,
    _In_ LPCITEMIDLIST pidl,
    _In_opt_ IBindCtx *pbc,
    _In_ REFIID riid,
    _Outptr_ void **ppv,
    _Outptr_opt_ LPCITEMIDLIST *ppidlLast)
{
    return ShellBindToIDListParent(psfRoot, pidl, pbc, riid, ppv, ppidlLast);
}

/*************************************************************************
 * SHGetPropertyStoreFromIDList        [SHELL32.@]
 */
EXTERN_C
HRESULT
WINAPI
SHGetPropertyStoreFromIDList(
    _In_ LPCITEMIDLIST pidl,
    _In_ GETPROPERTYSTOREFLAGS flags,
    _In_ REFIID riid,
    _Outptr_ void **ppv)
{
    CComPtr<IShellItem2> pItem;
    HRESULT hr;

    *ppv = NULL;
    hr = SHCreateItemFromIDList(pidl, IID_PPV_ARG(IShellItem2, &pItem));
    if (SUCCEEDED(hr))
        hr = pItem->GetPropertyStore(flags, riid, ppv);
    return hr;
}

static
HRESULT
ShellTemporaryStore(
    _In_ IShellItem *psi,
    _Outptr_ IPropertyStore **ppStore)
{
    CComPtr<IShellItem2> pItem;
    HRESULT hr;

    *ppStore = NULL;
    hr = psi->QueryInterface(IID_PPV_ARG(IShellItem2, &pItem));
    if (SUCCEEDED(hr))
        hr = pItem->GetPropertyStore(GPS_TEMPORARY, IID_PPV_ARG(IPropertyStore, ppStore));
    return hr;
}

/*************************************************************************
 * SHGetTemporaryPropertyForItem        [SHELL32.@]
 */
EXTERN_C
HRESULT
WINAPI
SHGetTemporaryPropertyForItem(
    _In_ IShellItem *psi,
    _In_ REFPROPERTYKEY propkey,
    _Out_ PROPVARIANT *ppropvar)
{
    CComPtr<IPropertyStore> pStore;
    HRESULT hr;

    hr = ShellTemporaryStore(psi, &pStore);
    if (SUCCEEDED(hr))
        hr = pStore->GetValue(propkey, ppropvar);
    return hr;
}

/*************************************************************************
 * SHSetTemporaryPropertyForItem        [SHELL32.@]
 */
EXTERN_C
HRESULT
WINAPI
SHSetTemporaryPropertyForItem(
    _In_ IShellItem *psi,
    _In_ REFPROPERTYKEY propkey,
    _In_ REFPROPVARIANT propvar)
{
    CComPtr<IPropertyStore> pStore;
    HRESULT hr;

    hr = ShellTemporaryStore(psi, &pStore);
    if (SUCCEEDED(hr))
        hr = pStore->SetValue(propkey, propvar);
    return hr;
}

/* Splits "@module,-id" into its module path and positive resource id */
static
HRESULT
ShellParseResourceRef(
    _Inout_z_ PWSTR pszRef,
    _Out_writes_(cchModule) PWSTR pszModule,
    _In_ UINT cchModule,
    _Out_ INT *pidsRes)
{
    PWSTR pszStart = pszRef;
    PWSTR pszComma;
    INT iId;

    if (*pszStart == L'@')
        pszStart++;

    pszComma = wcsrchr(pszStart, L',');
    if (!pszComma)
        return E_FAIL;

    *pszComma = UNICODE_NULL;
    iId = _wtoi(pszComma + 1);
    *pidsRes = (iId < 0) ? -iId : iId;
    return StringCchCopyW(pszModule, cchModule, pszStart);
}

/*************************************************************************
 * SHGetLocalizedName        [SHELL32.@]
 */
EXTERN_C
HRESULT
WINAPI
SHGetLocalizedName(
    _In_z_ PCWSTR pszPath,
    _Out_writes_(cch) PWSTR pszResModule,
    _In_ UINT cch,
    _Out_ INT *pidsRes)
{
    WCHAR szIni[MAX_PATH], szValue[MAX_PATH + 16];
    DWORD dwAttributes;

    *pidsRes = 0;
    if (cch)
        *pszResModule = UNICODE_NULL;

    dwAttributes = GetFileAttributesW(pszPath);
    if (dwAttributes == INVALID_FILE_ATTRIBUTES)
        return ShellResultFromLastError();

    /* Folders name themselves; files are named by their folder's desktop.ini */
    if (dwAttributes & FILE_ATTRIBUTE_DIRECTORY)
    {
        if (!PathCombineW(szIni, pszPath, L"desktop.ini"))
            return E_FAIL;
        GetPrivateProfileStringW(L".ShellClassInfo", L"LocalizedResourceName", L"",
                                 szValue, _countof(szValue), szIni);
    }
    else
    {
        WCHAR szFolder[MAX_PATH];

        if (FAILED(StringCchCopyW(szFolder, _countof(szFolder), pszPath)))
            return E_INVALIDARG;
        PathRemoveFileSpecW(szFolder);
        if (!PathCombineW(szIni, szFolder, L"desktop.ini"))
            return E_FAIL;
        GetPrivateProfileStringW(L"LocalizedFileNames", PathFindFileNameW(pszPath), L"",
                                 szValue, _countof(szValue), szIni);
    }

    if (!szValue[0])
        return E_FAIL;
    return ShellParseResourceRef(szValue, pszResModule, cch, pidsRes);
}

/*************************************************************************
 * SHGetAssocKeys        [SHELL32.777]
 */
EXTERN_C
DWORD
WINAPI
SHGetAssocKeys(
    _In_ IQueryAssociations *pqa,
    _Out_writes_to_(cKeys, return) HKEY *rgKeys,
    _In_ DWORD cKeys)
{
    /* The class key first, then the key of the class it falls back to */
    static const ASSOCKEY s_KeyOrder[] = { ASSOCKEY_CLASS, ASSOCKEY_BASECLASS };
    DWORD cFound = 0;
    UINT i;

    for (i = 0; i < _countof(s_KeyOrder) && cFound < cKeys; i++)
    {
        HKEY hKey = NULL;

        if (SUCCEEDED(pqa->GetKey(0, s_KeyOrder[i], NULL, &hKey)) && hKey)
            rgKeys[cFound++] = hKey;
    }
    return cFound;
}

/* Folder type aliases accepted next to the registered canonical names */
static const struct
{
    PCWSTR Alias;
    PCWSTR Target;
} g_FolderTypeAliases[] =
{
    { L"MusicArtist", L"Music" },
    { L"MusicAlbum", L"Music" },
    { L"MusicIcons", L"Music" },
    { L"NotSpecified", L"Generic" }
};

static
BOOL
ShellFindRegisteredFolderType(
    _In_z_ PCWSTR pszName,
    _Out_ FOLDERTYPEID *pftid)
{
    WCHAR szKey[64], szCanonical[MAX_PATH];
    HKEY hTypes;
    DWORD dwIndex, cchKey, cbCanonical;
    BOOL bFound = FALSE;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FolderTypes",
                      0, KEY_READ, &hTypes) != ERROR_SUCCESS)
    {
        return FALSE;
    }

    for (dwIndex = 0; !bFound; dwIndex++)
    {
        cchKey = _countof(szKey);
        if (RegEnumKeyExW(hTypes, dwIndex, szKey, &cchKey, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;

        cbCanonical = sizeof(szCanonical);
        if (RegGetValueW(hTypes, szKey, L"CanonicalName", RRF_RT_REG_SZ, NULL, szCanonical,
                         &cbCanonical) == ERROR_SUCCESS &&
            !_wcsicmp(szCanonical, pszName) &&
            SUCCEEDED(CLSIDFromString(szKey, pftid)))
        {
            bFound = TRUE;
        }
    }

    RegCloseKey(hTypes);
    return bFound;
}

/*************************************************************************
 * SHGetFolderTypeFromCanonicalName        [SHELL32.824]
 */
EXTERN_C
HRESULT
WINAPI
SHGetFolderTypeFromCanonicalName(
    _In_z_ PCWSTR pszCanonicalName,
    _Out_ FOLDERTYPEID *pftid)
{
    UINT i;

    *pftid = FOLDERTYPEID_Invalid;
    if (ShellFindRegisteredFolderType(pszCanonicalName, pftid))
        return S_OK;

    *pftid = FOLDERTYPEID_Invalid;
    for (i = 0; i < _countof(g_FolderTypeAliases); i++)
    {
        if (!_wcsicmp(g_FolderTypeAliases[i].Alias, pszCanonicalName))
            return SHGetFolderTypeFromCanonicalName(g_FolderTypeAliases[i].Target, pftid);
    }
    return E_FAIL;
}

#ifndef SHELL32_DUIFRAME
/* Without the DirectUI frame there is nothing to keep loaded */

/*************************************************************************
 * DUI_Shell32_StartDeferUninitialization        [SHELL32.870]
 */
EXTERN_C
VOID
WINAPI
DUI_Shell32_StartDeferUninitialization(VOID)
{
}

/*************************************************************************
 * DUI_Shell32_EndDeferUninitialization        [SHELL32.871]
 */
EXTERN_C
VOID
WINAPI
DUI_Shell32_EndDeferUninitialization(VOID)
{
}
#endif
