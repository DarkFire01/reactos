/*
 * PROJECT:     ReactOS
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Dark mode opt in shared by the inbox applications
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <commctrl.h>
#include <uxtheme.h>
#include <vssym32.h>
#include <appdark.h>

/* SetPreferredAppMode values */
#define APPDARK_MODE_ALLOWDARK      1

/* GetIsImmersiveColorUsingHighContrast cache modes */
#define APPDARK_HC_USE_CACHE        0
#define APPDARK_HC_REFRESH          1

/* uxtheme exports the dark mode calls by ordinal only */
#define APPDARK_ORD_REFRESHPOLICY   104
#define APPDARK_ORD_HIGHCONTRAST    106
#define APPDARK_ORD_SHOULDAPPSDARK  132
#define APPDARK_ORD_ALLOWWINDOW     133
#define APPDARK_ORD_SETAPPMODE      135
#define APPDARK_ORD_FLUSHMENUS      136
#define APPDARK_ORD_ISDARKAPP       139
#define APPDARK_ORD_ALLOWTREE       145

/* DWMWA_USE_IMMERSIVE_DARK_MODE */
#define APPDARK_DWMWA_DARKMODE      20

typedef VOID (WINAPI *PFN_APPDARK_VOID)(VOID);
typedef BOOL (WINAPI *PFN_APPDARK_HIGHCONTRAST)(ULONG CacheMode);
typedef BOOL (WINAPI *PFN_APPDARK_SHOULDAPPSDARK)(VOID);
typedef BOOL (WINAPI *PFN_APPDARK_ALLOWWINDOW)(HWND hwnd, BOOL fAllow);
typedef LONG (WINAPI *PFN_APPDARK_SETAPPMODE)(LONG Mode);
typedef HTHEME (WINAPI *PFN_APPDARK_OPENTHEME)(HWND hwnd, LPCWSTR pszClassList);
typedef HRESULT (WINAPI *PFN_APPDARK_GETCOLOR)(HTHEME hTheme, int iPartId, int iStateId, int iPropId, COLORREF *pColor);
typedef HRESULT (WINAPI *PFN_APPDARK_CLOSETHEME)(HTHEME hTheme);
typedef HRESULT (WINAPI *PFN_APPDARK_SETWINDOWATTR)(HWND hwnd, DWORD dwAttribute, LPCVOID pvAttribute, DWORD cbAttribute);

typedef struct _APPDARK_API
{
    BOOL fLoaded;
    BOOL fAvailable;
    PFN_APPDARK_VOID RefreshImmersiveColorPolicyState;
    PFN_APPDARK_HIGHCONTRAST GetIsImmersiveColorUsingHighContrast;
    PFN_APPDARK_SHOULDAPPSDARK ShouldAppsUseDarkMode;
    PFN_APPDARK_ALLOWWINDOW AllowDarkModeForWindow;
    PFN_APPDARK_SETAPPMODE SetPreferredAppMode;
    PFN_APPDARK_VOID FlushMenuThemes;
    PFN_APPDARK_SHOULDAPPSDARK IsDarkModeAllowedForApp;
    PFN_APPDARK_ALLOWWINDOW AllowDarkModeForWindowWithParentFallback;
    PFN_APPDARK_OPENTHEME OpenThemeData;
    PFN_APPDARK_GETCOLOR GetThemeColor;
    PFN_APPDARK_CLOSETHEME CloseThemeData;
    PFN_APPDARK_SETWINDOWATTR DwmSetWindowAttribute;
} APPDARK_API;

static APPDARK_API g_AppDark;

/* Colors of the dark palette, read from the DarkMode_DarkTheme classes */
typedef enum _APPDARK_COLOR
{
    AppDarkColorDialog = 0,
    AppDarkColorStatic,
    AppDarkColorEdit,
    AppDarkColorListbox,
    AppDarkColorScrollBar,
    AppDarkColorListView,
    AppDarkColorListViewText,
    AppDarkColorTreeView,
    AppDarkColorTreeViewText,
    AppDarkColorText,
    AppDarkColorGrayText,
    AppDarkColorShadow,
    AppDarkColorHighlight,
    AppDarkColorMax
} APPDARK_COLOR;

typedef struct _APPDARK_COLOR_SOURCE
{
    PCWSTR pszClass;
    INT iPartId;
    INT iStateId;
    INT iPropId;
    COLORREF crDefault;
} APPDARK_COLOR_SOURCE;

/* Fixed colors have no class; the dialog color is the one uxtheme fills dark dialogs with */
static const APPDARK_COLOR_SOURCE g_ColorSource[AppDarkColorMax] =
{
    { NULL, 0, 0, 0, RGB(0x20, 0x20, 0x20) },
    { L"DarkMode_DarkTheme::Static", 0, 0, TMT_FILLCOLOR, RGB(0x20, 0x20, 0x20) },
    { L"DarkMode_DarkTheme::Edit", EP_BACKGROUND, EBS_NORMAL, TMT_FILLCOLOR, RGB(0x2B, 0x2B, 0x2B) },
    { L"DarkMode_DarkTheme::Listbox", 0, 0, TMT_FILLCOLOR, RGB(0x2B, 0x2B, 0x2B) },
    { L"DarkMode_DarkTheme::ScrollBar", SBP_ARROWBTN, 0, TMT_FILLCOLOR, RGB(0x2B, 0x2B, 0x2B) },
    { L"DarkMode_DarkTheme::ListView", 0, 0, TMT_FILLCOLOR, RGB(0x19, 0x19, 0x19) },
    { L"DarkMode_DarkTheme::ListView", 0, 0, TMT_TEXTCOLOR, RGB(0xFF, 0xFF, 0xFF) },
    { L"DarkMode_DarkTheme::TreeView", 0, 0, TMT_FILLCOLOR, RGB(0x19, 0x19, 0x19) },
    { L"DarkMode_DarkTheme::TreeView", TVP_TREEITEM, TREIS_NORMAL, TMT_TEXTCOLOR, RGB(0xFF, 0xFF, 0xFF) },
    { NULL, 0, 0, 0, RGB(0xFF, 0xFF, 0xFF) },
    { NULL, 0, 0, 0, RGB(0x85, 0x85, 0x85) },
    { NULL, 0, 0, 0, RGB(0x3C, 0x3C, 0x3C) },
    { NULL, 0, 0, 0, RGB(0x55, 0x55, 0x55) }
};

static COLORREF g_crPalette[AppDarkColorMax];
static HBRUSH volatile g_hbrPalette[AppDarkColorMax];
static BOOL g_fPaletteRead;

/* Window properties that remember a list or tree view's own colors */
static const WCHAR c_szPropSaved[] = L"AppDarkSaved";
static const WCHAR c_szPropBk[] = L"AppDarkBk";
static const WCHAR c_szPropText[] = L"AppDarkText";
static const WCHAR c_szPropTextBk[] = L"AppDarkTextBk";

static
BOOL
AppDarkLoad(VOID)
{
    HMODULE hUxTheme;
    HMODULE hDwmApi;

    if (g_AppDark.fLoaded)
        return g_AppDark.fAvailable;

    g_AppDark.fLoaded = TRUE;

    hUxTheme = GetModuleHandleW(L"uxtheme.dll");
    if (!hUxTheme)
        hUxTheme = LoadLibraryW(L"uxtheme.dll");
    if (!hUxTheme)
        return FALSE;

    g_AppDark.RefreshImmersiveColorPolicyState =
        (PFN_APPDARK_VOID)GetProcAddress(hUxTheme, MAKEINTRESOURCEA(APPDARK_ORD_REFRESHPOLICY));
    g_AppDark.GetIsImmersiveColorUsingHighContrast =
        (PFN_APPDARK_HIGHCONTRAST)GetProcAddress(hUxTheme, MAKEINTRESOURCEA(APPDARK_ORD_HIGHCONTRAST));
    g_AppDark.ShouldAppsUseDarkMode =
        (PFN_APPDARK_SHOULDAPPSDARK)GetProcAddress(hUxTheme, MAKEINTRESOURCEA(APPDARK_ORD_SHOULDAPPSDARK));
    g_AppDark.AllowDarkModeForWindow =
        (PFN_APPDARK_ALLOWWINDOW)GetProcAddress(hUxTheme, MAKEINTRESOURCEA(APPDARK_ORD_ALLOWWINDOW));
    g_AppDark.SetPreferredAppMode =
        (PFN_APPDARK_SETAPPMODE)GetProcAddress(hUxTheme, MAKEINTRESOURCEA(APPDARK_ORD_SETAPPMODE));
    g_AppDark.FlushMenuThemes =
        (PFN_APPDARK_VOID)GetProcAddress(hUxTheme, MAKEINTRESOURCEA(APPDARK_ORD_FLUSHMENUS));
    g_AppDark.IsDarkModeAllowedForApp =
        (PFN_APPDARK_SHOULDAPPSDARK)GetProcAddress(hUxTheme, MAKEINTRESOURCEA(APPDARK_ORD_ISDARKAPP));
    g_AppDark.AllowDarkModeForWindowWithParentFallback =
        (PFN_APPDARK_ALLOWWINDOW)GetProcAddress(hUxTheme, MAKEINTRESOURCEA(APPDARK_ORD_ALLOWTREE));
    g_AppDark.OpenThemeData = (PFN_APPDARK_OPENTHEME)GetProcAddress(hUxTheme, "OpenThemeData");
    g_AppDark.GetThemeColor = (PFN_APPDARK_GETCOLOR)GetProcAddress(hUxTheme, "GetThemeColor");
    g_AppDark.CloseThemeData = (PFN_APPDARK_CLOSETHEME)GetProcAddress(hUxTheme, "CloseThemeData");

    hDwmApi = GetModuleHandleW(L"dwmapi.dll");
    if (!hDwmApi)
        hDwmApi = LoadLibraryW(L"dwmapi.dll");
    if (hDwmApi)
    {
        g_AppDark.DwmSetWindowAttribute =
            (PFN_APPDARK_SETWINDOWATTR)GetProcAddress(hDwmApi, "DwmSetWindowAttribute");
    }

    g_AppDark.fAvailable = g_AppDark.ShouldAppsUseDarkMode &&
                           g_AppDark.AllowDarkModeForWindow &&
                           g_AppDark.SetPreferredAppMode &&
                           g_AppDark.AllowDarkModeForWindowWithParentFallback;

    return g_AppDark.fAvailable;
}

static
COLORREF
AppDarkReadColor(
    _In_ APPDARK_COLOR Index)
{
    const APPDARK_COLOR_SOURCE *pSource = &g_ColorSource[Index];
    COLORREF cr = pSource->crDefault;
    HTHEME hTheme;

    if (!pSource->pszClass || !g_AppDark.OpenThemeData || !g_AppDark.GetThemeColor || !g_AppDark.CloseThemeData)
        return cr;

    hTheme = g_AppDark.OpenThemeData(NULL, pSource->pszClass);
    if (!hTheme)
        return cr;

    if (FAILED(g_AppDark.GetThemeColor(hTheme, pSource->iPartId, pSource->iStateId, pSource->iPropId, &cr)))
        cr = pSource->crDefault;

    g_AppDark.CloseThemeData(hTheme);
    return cr;
}

static
COLORREF
AppDarkColor(
    _In_ APPDARK_COLOR Index)
{
    if (!g_fPaletteRead)
    {
        INT i;

        for (i = 0; i < AppDarkColorMax; i++)
            g_crPalette[i] = AppDarkReadColor((APPDARK_COLOR)i);

        g_fPaletteRead = TRUE;
    }

    return g_crPalette[Index];
}

static
HBRUSH
AppDarkBrush(
    _In_ APPDARK_COLOR Index)
{
    HBRUSH hbr = g_hbrPalette[Index];

    if (!hbr)
    {
        hbr = CreateSolidBrush(AppDarkColor(Index));
        if (!hbr)
            return NULL;

        if (InterlockedCompareExchangePointer((PVOID volatile *)&g_hbrPalette[Index], hbr, NULL) != NULL)
        {
            DeleteObject(hbr);
            hbr = g_hbrPalette[Index];
        }
    }

    return hbr;
}

/* The theme may have changed along with the mode; read the colors again on next use */
static
VOID
AppDarkFlushPalette(VOID)
{
    INT i;

    for (i = 0; i < AppDarkColorMax; i++)
    {
        HBRUSH hbr = (HBRUSH)InterlockedExchangePointer((PVOID volatile *)&g_hbrPalette[i], NULL);

        if (hbr)
            DeleteObject(hbr);
    }

    g_fPaletteRead = FALSE;
}

static
VOID
AppDarkSaveColors(
    _In_ HWND hwnd,
    _In_ COLORREF crBk,
    _In_ COLORREF crText,
    _In_ COLORREF crTextBk)
{
    if (GetPropW(hwnd, c_szPropSaved))
        return;

    SetPropW(hwnd, c_szPropBk, (HANDLE)(ULONG_PTR)crBk);
    SetPropW(hwnd, c_szPropText, (HANDLE)(ULONG_PTR)crText);
    SetPropW(hwnd, c_szPropTextBk, (HANDLE)(ULONG_PTR)crTextBk);
    SetPropW(hwnd, c_szPropSaved, (HANDLE)1);
}

/* Hands back the colors saved before the window went dark; FALSE when it never did */
static
BOOL
AppDarkTakeColors(
    _In_ HWND hwnd,
    _Out_ COLORREF *pcrBk,
    _Out_ COLORREF *pcrText,
    _Out_ COLORREF *pcrTextBk)
{
    if (!RemovePropW(hwnd, c_szPropSaved))
        return FALSE;

    *pcrBk = (COLORREF)(ULONG_PTR)RemovePropW(hwnd, c_szPropBk);
    *pcrText = (COLORREF)(ULONG_PTR)RemovePropW(hwnd, c_szPropText);
    *pcrTextBk = (COLORREF)(ULONG_PTR)RemovePropW(hwnd, c_szPropTextBk);
    return TRUE;
}

static
VOID
AppDarkApplyListView(
    _In_ HWND hwnd,
    _In_ BOOL fDark)
{
    COLORREF crBk;
    COLORREF crText;
    COLORREF crTextBk;

    if (fDark)
    {
        AppDarkSaveColors(hwnd,
                          ListView_GetBkColor(hwnd),
                          ListView_GetTextColor(hwnd),
                          ListView_GetTextBkColor(hwnd));

        crBk = AppDarkColor(AppDarkColorListView);
        ListView_SetBkColor(hwnd, crBk);
        ListView_SetTextBkColor(hwnd, crBk);
        ListView_SetTextColor(hwnd, AppDarkColor(AppDarkColorListViewText));
    }
    else if (AppDarkTakeColors(hwnd, &crBk, &crText, &crTextBk))
    {
        ListView_SetBkColor(hwnd, crBk);
        ListView_SetTextBkColor(hwnd, crTextBk);
        ListView_SetTextColor(hwnd, crText);
    }
    else
    {
        return;
    }

    InvalidateRect(hwnd, NULL, TRUE);
}

static
VOID
AppDarkApplyTreeView(
    _In_ HWND hwnd,
    _In_ BOOL fDark)
{
    COLORREF crBk;
    COLORREF crText;
    COLORREF crUnused;

    if (fDark)
    {
        AppDarkSaveColors(hwnd, TreeView_GetBkColor(hwnd), TreeView_GetTextColor(hwnd), CLR_NONE);

        TreeView_SetBkColor(hwnd, AppDarkColor(AppDarkColorTreeView));
        TreeView_SetTextColor(hwnd, AppDarkColor(AppDarkColorTreeViewText));
    }
    else if (AppDarkTakeColors(hwnd, &crBk, &crText, &crUnused))
    {
        /* The saved colors may be the theme's own, so hand the tree back to its defaults */
        TreeView_SetBkColor(hwnd, CLR_NONE);
        TreeView_SetTextColor(hwnd, CLR_NONE);
    }
    else
    {
        return;
    }

    InvalidateRect(hwnd, NULL, TRUE);
}

static
BOOL
CALLBACK
AppDarkApplyChild(
    _In_ HWND hwnd,
    _In_ LPARAM lParam)
{
    WCHAR szClass[32];

    if (!GetClassNameW(hwnd, szClass, ARRAYSIZE(szClass)))
        return TRUE;

    if (!lstrcmpiW(szClass, WC_LISTVIEWW))
    {
        AppDarkApplyListView(hwnd, (BOOL)lParam);
    }
    else if (!lstrcmpiW(szClass, WC_TREEVIEWW))
    {
        AppDarkApplyTreeView(hwnd, (BOOL)lParam);
    }
    else if (!lstrcmpiW(szClass, TOOLBARCLASSNAMEW) ||
             !lstrcmpiW(szClass, REBARCLASSNAMEW) ||
             !lstrcmpiW(szClass, STATUSCLASSNAMEW))
    {
        /* These opened their theme before the opt in, so have them reopen it */
        SendMessageW(hwnd, WM_THEMECHANGED, 0, 0);
        InvalidateRect(hwnd, NULL, TRUE);
    }

    return TRUE;
}

/* Tooltips are top level windows, so each one is a tree of its own */
static
BOOL
CALLBACK
AppDarkAttachTooltip(
    _In_ HWND hwnd,
    _In_ LPARAM lParam)
{
    WCHAR szClass[32];

    UNREFERENCED_PARAMETER(lParam);

    if (GetClassNameW(hwnd, szClass, ARRAYSIZE(szClass)) && !lstrcmpiW(szClass, TOOLTIPS_CLASSW))
        g_AppDark.AllowDarkModeForWindowWithParentFallback(hwnd, TRUE);

    return TRUE;
}

static
BOOL
AppDarkIsColorSetChange(
    _In_ LPARAM lParam)
{
    return lParam && !lstrcmpiW((PCWSTR)lParam, L"ImmersiveColorSet");
}

/* Reads the user's app mode again so the first window already sees it */
static
VOID
AppDarkRefreshPolicy(VOID)
{
    if (g_AppDark.RefreshImmersiveColorPolicyState)
        g_AppDark.RefreshImmersiveColorPolicyState();
    if (g_AppDark.FlushMenuThemes)
        g_AppDark.FlushMenuThemes();
}

/* The frame follows the mode the way host applications ask for it */
static
VOID
AppDarkSetFrame(
    _In_ HWND hwndRoot,
    _In_ BOOL fDark)
{
    BOOL fValue = fDark;

    if (g_AppDark.DwmSetWindowAttribute)
        g_AppDark.DwmSetWindowAttribute(hwndRoot, APPDARK_DWMWA_DARKMODE, &fValue, sizeof(fValue));
}

BOOL
WINAPI
AppDarkInitialize(VOID)
{
    if (!AppDarkLoad())
        return FALSE;

    g_AppDark.SetPreferredAppMode(APPDARK_MODE_ALLOWDARK);
    AppDarkRefreshPolicy();

    return TRUE;
}

BOOL
WINAPI
AppDarkIsAppOptedIn(VOID)
{
    if (!AppDarkLoad() || !g_AppDark.IsDarkModeAllowedForApp)
        return FALSE;

    return g_AppDark.IsDarkModeAllowedForApp();
}

LONG
WINAPI
AppDarkAllowForModal(VOID)
{
    LONG lPrevMode;

    if (!AppDarkLoad())
        return -1;

    lPrevMode = g_AppDark.SetPreferredAppMode(APPDARK_MODE_ALLOWDARK);
    AppDarkRefreshPolicy();

    return lPrevMode;
}

VOID
WINAPI
AppDarkRestoreAppMode(
    _In_ LONG lPrevMode)
{
    if (lPrevMode < 0 || !AppDarkLoad())
        return;

    g_AppDark.SetPreferredAppMode(lPrevMode);
    if (g_AppDark.FlushMenuThemes)
        g_AppDark.FlushMenuThemes();
}

BOOL
WINAPI
AppDarkIsActive(VOID)
{
    if (!AppDarkLoad())
        return FALSE;

    if (g_AppDark.GetIsImmersiveColorUsingHighContrast &&
        g_AppDark.GetIsImmersiveColorUsingHighContrast(APPDARK_HC_USE_CACHE))
    {
        return FALSE;
    }

    return g_AppDark.ShouldAppsUseDarkMode();
}

VOID
WINAPI
AppDarkRefreshWindow(
    _In_ HWND hwnd)
{
    HWND hwndRoot;
    BOOL fDark;

    if (!AppDarkLoad())
        return;

    hwndRoot = GetAncestor(hwnd, GA_ROOT);
    if (!hwndRoot)
        hwndRoot = hwnd;

    fDark = AppDarkIsActive();
    if (g_AppDark.IsDarkModeAllowedForApp && g_AppDark.IsDarkModeAllowedForApp())
        AppDarkSetFrame(hwndRoot, fDark);

    AppDarkApplyChild(hwndRoot, (LPARAM)fDark);
    EnumChildWindows(hwndRoot, AppDarkApplyChild, (LPARAM)fDark);
    EnumThreadWindows(GetCurrentThreadId(), AppDarkAttachTooltip, 0);
}

VOID
WINAPI
AppDarkAttachWindow(
    _In_ HWND hwnd)
{
    if (!AppDarkLoad() || !IsWindow(hwnd))
        return;

    /* The per window opt in also covers the menus the window owns */
    g_AppDark.AllowDarkModeForWindow(hwnd, TRUE);
    g_AppDark.AllowDarkModeForWindowWithParentFallback(hwnd, TRUE);

    AppDarkRefreshWindow(hwnd);
}

BOOL
WINAPI
AppDarkOnSettingChange(
    _In_ HWND hwnd,
    _In_ LPARAM lParam)
{
    HWND hwndRoot;

    if (!AppDarkLoad() || !AppDarkIsColorSetChange(lParam))
        return FALSE;

    /* uxtheme refreshes after the window procedure; the colors are needed now */
    if (g_AppDark.RefreshImmersiveColorPolicyState)
        g_AppDark.RefreshImmersiveColorPolicyState();
    if (g_AppDark.GetIsImmersiveColorUsingHighContrast)
        g_AppDark.GetIsImmersiveColorUsingHighContrast(APPDARK_HC_REFRESH);

    AppDarkFlushPalette();
    AppDarkRefreshWindow(hwnd);

    if (g_AppDark.FlushMenuThemes)
        g_AppDark.FlushMenuThemes();

    hwndRoot = GetAncestor(hwnd, GA_ROOT);
    if (!hwndRoot)
        hwndRoot = hwnd;

    if (GetMenu(hwndRoot))
        DrawMenuBar(hwndRoot);

    RedrawWindow(hwndRoot, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
    return TRUE;
}

HBRUSH
WINAPI
AppDarkOnCtlColor(
    _In_ UINT uMsg,
    _In_ HDC hdc)
{
    APPDARK_COLOR Fill;

    if (!AppDarkIsActive())
        return NULL;

    switch (uMsg)
    {
        case WM_CTLCOLOREDIT:
            Fill = AppDarkColorEdit;
            break;

        case WM_CTLCOLORLISTBOX:
            Fill = AppDarkColorListbox;
            break;

        case WM_CTLCOLORSTATIC:
            Fill = AppDarkColorStatic;
            break;

        case WM_CTLCOLORSCROLLBAR:
            return AppDarkBrush(AppDarkColorScrollBar);

        case WM_CTLCOLORMSGBOX:
        case WM_CTLCOLORDLG:
        case WM_CTLCOLORBTN:
            Fill = AppDarkColorDialog;
            break;

        default:
            return NULL;
    }

    SetTextColor(hdc, AppDarkColor(AppDarkColorText));
    SetBkColor(hdc, AppDarkColor(Fill));
    return AppDarkBrush(Fill);
}

BOOL
WINAPI
AppDarkHandleMessage(
    _In_ HWND hwnd,
    _In_ UINT uMsg,
    _In_ WPARAM wParam,
    _In_ LPARAM lParam,
    _Out_ LRESULT *plResult)
{
    HBRUSH hbr;

    *plResult = 0;

    switch (uMsg)
    {
        case WM_SETTINGCHANGE:
            /* The window still sees the message */
            AppDarkOnSettingChange(hwnd, lParam);
            break;

        case WM_CTLCOLORMSGBOX:
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX:
        case WM_CTLCOLORBTN:
        case WM_CTLCOLORDLG:
        case WM_CTLCOLORSCROLLBAR:
        case WM_CTLCOLORSTATIC:
            hbr = AppDarkOnCtlColor(uMsg, (HDC)wParam);
            if (hbr)
            {
                *plResult = (LRESULT)hbr;
                return TRUE;
            }
            break;
    }

    return FALSE;
}

static
INT
AppDarkMapSysColor(
    _In_ INT nIndex)
{
    switch (nIndex)
    {
        case COLOR_WINDOW:
        case COLOR_INFOBK:
            return AppDarkColorEdit;

        case COLOR_3DFACE:
        case COLOR_MENU:
        case COLOR_MENUBAR:
        case COLOR_APPWORKSPACE:
            return AppDarkColorDialog;

        case COLOR_WINDOWTEXT:
        case COLOR_BTNTEXT:
        case COLOR_MENUTEXT:
        case COLOR_INFOTEXT:
            return AppDarkColorText;

        case COLOR_GRAYTEXT:
            return AppDarkColorGrayText;

        case COLOR_3DSHADOW:
        case COLOR_3DDKSHADOW:
        case COLOR_WINDOWFRAME:
            return AppDarkColorShadow;

        case COLOR_3DHILIGHT:
        case COLOR_3DLIGHT:
            return AppDarkColorHighlight;
    }

    return -1;
}

COLORREF
WINAPI
AppDarkGetSysColor(
    _In_ INT nIndex)
{
    INT Index;

    if (!AppDarkIsActive())
        return GetSysColor(nIndex);

    Index = AppDarkMapSysColor(nIndex);
    if (Index < 0)
        return GetSysColor(nIndex);

    return AppDarkColor((APPDARK_COLOR)Index);
}

HBRUSH
WINAPI
AppDarkGetSysColorBrush(
    _In_ INT nIndex)
{
    INT Index;

    if (!AppDarkIsActive())
        return GetSysColorBrush(nIndex);

    Index = AppDarkMapSysColor(nIndex);
    if (Index < 0)
        return GetSysColorBrush(nIndex);

    return AppDarkBrush((APPDARK_COLOR)Index);
}
