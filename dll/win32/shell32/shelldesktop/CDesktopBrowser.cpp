/*
 * Shell Desktop
 *
 * Copyright 2008 Thomas Bluemel
 * Copyright 2020 Katayama Hirofumi MZ
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include "shelldesktop.h"

// Support for multiple monitors is disabled till LVM_SETWORKAREAS gets implemented
#ifdef MULTIMONITOR_SUPPORT
#include <atlcoll.h>
#endif

#include <dbt.h>
#include <exdisp.h>
#include <shdeprecated.h>
#include "localserver.h"
#include "../shelldark.h"

WINE_DEFAULT_DEBUG_CHANNEL(desktop);

/* The automation object the desktop registers in the window list */
static const CLSID CLSID_DesktopFrameAuto =
    {0x13a4bbe8, 0x6527, 0x40cb, {0xa9, 0x96, 0x16, 0x02, 0x82, 0x95, 0x41, 0xef}};
static const IID IID_DesktopShellService =
    {0x5836fb00, 0x8187, 0x11cf, {0xa1, 0x2b, 0x00, 0xaa, 0x00, 0x4a, 0xe8, 0x37}};

/* Startup handshake with the tray, as the Windows desktop browser does it */
#define WM_TRAY_DESKTOPVIEWREADY     (WM_USER + 345) /* 0x559 */
#define WM_TRAY_STARTUPPROGRESS      (WM_USER + 372) /* 0x574 */
#define WM_DESKTOP_FINALINIT         (WM_USER + 91)  /* 0x45B */
#define WM_DESKTOP_SHOWVISUALS       (WM_USER + 92)  /* 0x45C */
#define WM_DESKTOP_CREATEAPISURFACE  (WM_USER + 94)  /* 0x45E */

static const WCHAR szProgmanClassName[]  = L"Progman";
static const WCHAR szProgmanWindowName[] = L"Program Manager";

static BOOL IsDesktopBrowserForwardShellViewCmd(WORD Cmd)
{
    // Note: The normal CShellBrowser forwards the entire FCIDM_SHVIEWFIRST..LAST range, we do not.
    // Note: Windows allows FCIDM_SHVIEW_SHOWINGROUPS but we don't support it nor does it make sense.
    return (FCIDM_SHVIEW_CREATELINK <= Cmd && Cmd <= FCIDM_SHVIEW_DESELECTALL) || 
           (FCIDM_SHVIEW_ARRANGE_AUTO <= Cmd && Cmd <= FCIDM_SHVIEW_ARRANGE_AUTOGRID) ||
           (Cmd == FCIDM_SHVIEW_REFRESH);
}

class CDesktopBrowser :
    public CWindowImpl<CDesktopBrowser, CWindow, CFrameWinTraits>,
    public CComObjectRootEx<CComMultiThreadModelNoCS>,
    public IShellBrowser,
    public IShellBrowserService,
    public IServiceProvider
{
private:
    HACCEL m_hAccel;
    HWND m_hWndShellView;
    CComPtr<IShellDesktopTray> m_Tray;
    CComPtr<IShellView>        m_ShellView;

    CComPtr<IOleWindow>        m_ChangeNotifyServer;
    HWND                       m_hwndChangeNotifyServer;
    DWORD m_dwDrives;

    CComPtr<IUnknown>          m_FrameAuto;
    LONG                       m_WinListCookie;
    BOOL                       m_WinListRegistered;

    LRESULT _NotifyTray(UINT uMsg, WPARAM wParam, LPARAM lParam);
    HRESULT _Resize();
    HRESULT _RegisterWindow(BOOL fRevokeOnly, int swc);
    VOID _CreateFrameAuto();

public:
    CDesktopBrowser();
    ~CDesktopBrowser();
    HRESULT Initialize(IShellDesktopTray *ShellDeskx);

    // *** IOleWindow methods ***
    STDMETHOD(GetWindow)(HWND *lphwnd) override;
    STDMETHOD(ContextSensitiveHelp)(BOOL fEnterMode) override;

    // *** IShellBrowser methods ***
    STDMETHOD(InsertMenusSB)(HMENU hmenuShared, LPOLEMENUGROUPWIDTHS lpMenuWidths) override;
    STDMETHOD(SetMenuSB)(HMENU hmenuShared, HOLEMENU holemenuRes, HWND hwndActiveObject) override;
    STDMETHOD(RemoveMenusSB)(HMENU hmenuShared) override;
    STDMETHOD(SetStatusTextSB)(LPCOLESTR pszStatusText) override;
    STDMETHOD(EnableModelessSB)(BOOL fEnable) override;
    STDMETHOD(TranslateAcceleratorSB)(MSG *pmsg, WORD wID) override;
    STDMETHOD(BrowseObject)(LPCITEMIDLIST pidl, UINT wFlags) override;
    STDMETHOD(GetViewStateStream)(DWORD grfMode, IStream **ppStrm) override;
    STDMETHOD(GetControlWindow)(UINT id, HWND *lphwnd) override;
    STDMETHOD(SendControlMsg)(UINT id, UINT uMsg, WPARAM wParam, LPARAM lParam, LRESULT *pret) override;
    STDMETHOD(QueryActiveShellView)(struct IShellView **ppshv) override;
    STDMETHOD(OnViewWindowActive)(struct IShellView *ppshv) override;
    STDMETHOD(SetToolbarItems)(LPTBBUTTON lpButtons, UINT nButtons, UINT uFlags) override;

    // *** IShellBrowserService methods ***
    STDMETHOD(GetTitle)(IShellView *psv, LPWSTR pszName, DWORD cchName) override;
    STDMETHOD(GetTravelLog)(ITravelLog **pptl) override;
    STDMETHOD(ShowControlWindow)(UINT id, BOOL fShow) override;
    STDMETHOD(IsControlWindowShown)(UINT id, BOOL *pfShown) override;
    STDMETHOD(DisplayParseError)(HRESULT hres, LPCWSTR pwszPath) override;
    STDMETHOD(SetNavigateState)(BNSTATE bnstate) override;
    STDMETHOD(GetNavigateState)(BNSTATE *pbnstate) override;
    STDMETHOD(UpdateWindowList)() override;
    STDMETHOD(UpdateBackForwardState)() override;
    STDMETHOD(SetFlags)(DWORD dwFlags, DWORD dwFlagMask) override;
    STDMETHOD(GetFlags)(DWORD *pdwFlags) override;
    STDMETHOD(GetPidl)(PIDLIST_ABSOLUTE *ppidl) override;
    STDMETHOD_(DWORD, GetBrowserIndex)() override;
    STDMETHOD(GetHistoryObject)(IOleObject **ppole, IStream **pstm, IBindCtx **ppbc) override;
    STDMETHOD(GetPalette)(HPALETTE *hpal) override;
    STDMETHOD(RegisterWindow)(BOOL fForceRegister, int swc) override;
    STDMETHOD(GetPropertyBag)(DWORD dwFlags, REFIID riid, void **ppv) override;
    STDMETHOD(SetAsDefFolderSettings)() override;
    STDMETHOD(CreateViewWindow)(IShellItem *psiNew, IShellView *psvNew, IShellView *psvOld, RECT *prcView, HWND *phwnd) override;

    // *** IBrowserService2 methods (fake for now) ***
    inline void SetTopBrowser() const {}

    // *** IServiceProvider methods ***
    STDMETHOD(QueryService)(REFGUID guidService, REFIID riid, void **ppvObject) override;

    // message handlers
    LRESULT OnEraseBkgnd(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnSize(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnSettingChange(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnClose(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnCommand(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnSetFocus(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnGetChangeNotifyServer(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnDeviceChange(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnShowOptionsDlg(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnSaveState(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnLocalServer(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnStartupStep(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);
    LRESULT OnDestroy(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled);

DECLARE_WND_CLASS_EX(szProgmanClassName, CS_DBLCLKS, COLOR_DESKTOP)

BEGIN_MSG_MAP(CBaseBar)
    MESSAGE_HANDLER(WM_ERASEBKGND, OnEraseBkgnd)
    MESSAGE_HANDLER(WM_SIZE, OnSize)
    MESSAGE_HANDLER(WM_DISPLAYCHANGE, OnSize)
    MESSAGE_HANDLER(WM_SYSCOLORCHANGE, OnSettingChange)
    MESSAGE_HANDLER(WM_SETTINGCHANGE, OnSettingChange)
    MESSAGE_HANDLER(WM_CLOSE, OnClose)
    MESSAGE_HANDLER(WM_COMMAND, OnCommand)
    MESSAGE_HANDLER(WM_SETFOCUS, OnSetFocus)
    MESSAGE_HANDLER(WM_DESKTOP_GET_CNOTIFY_SERVER, OnGetChangeNotifyServer)
    MESSAGE_HANDLER(WM_DEVICECHANGE, OnDeviceChange)
    MESSAGE_HANDLER(WM_PROGMAN_OPENSHELLSETTINGS, OnShowOptionsDlg)
    MESSAGE_HANDLER(WM_PROGMAN_SAVESTATE, OnSaveState)
    MESSAGE_HANDLER(WM_DESKTOP_LOCAL_SERVER, OnLocalServer)
    MESSAGE_HANDLER(WM_DESKTOP_FINALINIT, OnStartupStep)
    MESSAGE_HANDLER(WM_DESKTOP_SHOWVISUALS, OnStartupStep)
    MESSAGE_HANDLER(WM_DESKTOP_CREATEAPISURFACE, OnStartupStep)
    MESSAGE_HANDLER(WM_DESTROY, OnDestroy)
END_MSG_MAP()

BEGIN_COM_MAP(CDesktopBrowser)
    COM_INTERFACE_ENTRY_IID(IID_IOleWindow, IOleWindow)
    COM_INTERFACE_ENTRY_IID(IID_IShellBrowser, IShellBrowser)
    COM_INTERFACE_ENTRY_IID(IID_IShellBrowserService, IShellBrowserService)
    COM_INTERFACE_ENTRY_IID(IID_IServiceProvider, IServiceProvider)
END_COM_MAP()
};

CDesktopBrowser::CDesktopBrowser():
    m_hAccel(NULL),
    m_hWndShellView(NULL),
    m_hwndChangeNotifyServer(NULL),
    m_dwDrives(::GetLogicalDrives()),
    m_WinListCookie(0),
    m_WinListRegistered(FALSE)
{
    SetTopBrowser();
}

CDesktopBrowser::~CDesktopBrowser()
{
    if (m_ShellView.p != NULL && m_hWndShellView != NULL)
    {
        m_ShellView->DestroyViewWindow();
    }

    if (m_hwndChangeNotifyServer)
    {
        ::DestroyWindow(m_hwndChangeNotifyServer);
    }
}

#ifdef MULTIMONITOR_SUPPORT
BOOL CALLBACK MonitorEnumProc(
  _In_ HMONITOR hMonitor,
  _In_ HDC      hdcMonitor,
  _In_ LPRECT   lprcMonitor,
  _In_ LPARAM   dwData
)
{
    CAtlList<RECT> *list = (CAtlList<RECT>*)dwData;
    MONITORINFO MonitorInfo;
    MonitorInfo.cbSize = sizeof(MonitorInfo);
    if (::GetMonitorInfoW(hMonitor, &MonitorInfo))
    {
        list->AddTail(MonitorInfo.rcWork);
    }

    return TRUE;
}
#endif

HRESULT CDesktopBrowser::_Resize()
{
    /* The wallpaper extends under appbars. Only the icons use the work area. */
    RECT screen;
    screen.left = GetSystemMetrics(SM_XVIRTUALSCREEN);
    screen.top = GetSystemMetrics(SM_YVIRTUALSCREEN);
    screen.right = screen.left + GetSystemMetrics(SM_CXVIRTUALSCREEN);
    screen.bottom = screen.top + GetSystemMetrics(SM_CYVIRTUALSCREEN);

    RECT view = screen;
#ifdef MULTIMONITOR_SUPPORT
    const BOOL multiple = GetSystemMetrics(SM_CMONITORS) > 1;
    if (!multiple)
#endif
    {
        RECT work;
        if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0) && !IsRectEmpty(&work))
            view = work;
    }

    ::MoveWindow(m_hWnd, screen.left, screen.top,
                 screen.right - screen.left, screen.bottom - screen.top, FALSE);
    ::MoveWindow(m_hWndShellView, view.left - screen.left, view.top - screen.top,
                 view.right - view.left, view.bottom - view.top, FALSE);
    ::RedrawWindow(m_hWnd, NULL, NULL, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN);

#ifdef MULTIMONITOR_SUPPORT
    if (multiple)
    {
        CAtlList<RECT> list;
        EnumDisplayMonitors(NULL, NULL, MonitorEnumProc, (LPARAM)&list);
        RECT* prcWorkAreas = new RECT[list.GetCount()];
        int i = 0;
        for (POSITION it = list.GetHeadPosition(); it; list.GetNext(it))
            prcWorkAreas[i++] = list.GetAt(it);

        HWND hwndListView = FindWindowExW(m_hWndShellView, NULL, WC_LISTVIEW, NULL);

        ::SendMessageW(hwndListView, LVM_SETWORKAREAS , i, (LPARAM)prcWorkAreas);
    }

#endif
    return S_OK;
}

HRESULT CDesktopBrowser::Initialize(IShellDesktopTray *ShellDesk)
{
    CComPtr<IShellFolder> psfDesktop;
    HRESULT hRet;
    hRet = SHGetDesktopFolder(&psfDesktop);
    if (FAILED_UNEXPECTEDLY(hRet))
        return hRet;

    m_Tray = ShellDesk;

    Create(NULL, NULL, szProgmanWindowName, WS_POPUP | WS_CLIPSIBLINGS | WS_CLIPCHILDREN, WS_EX_TOOLWINDOW);
    if (!m_hWnd)
        return E_FAIL;

    /* The desktop view and its menus follow the app color mode */
    SetPreferredAppMode(SHELL32_APPMODE_ALLOWDARK);

    hRet = psfDesktop->CreateViewObject(m_hWnd, IID_PPV_ARG(IShellView, &m_ShellView));
    if (FAILED_UNEXPECTEDLY(hRet))
        return hRet;

    m_Tray->RegisterDesktopWindow(m_hWnd);
    if (FAILED_UNEXPECTEDLY(hRet))
        return hRet;

    BOOL fHideIcons = SHELL_GetSetting(SSF_HIDEICONS, fHideIcons);
    FOLDERSETTINGS fs;
    RECT rcShellView = {0,0,0,0};
    fs.ViewMode = FVM_ICON;
    fs.fFlags = FWF_DESKTOP | FWF_NOCLIENTEDGE | FWF_NOSCROLL | FWF_TRANSPARENT |
                FWF_AUTOARRANGE | (fHideIcons ? FWF_NOICONS : 0);
    hRet = m_ShellView->CreateViewWindow(NULL, &fs, (IShellBrowser *)this, &rcShellView, &m_hWndShellView);
    if (FAILED_UNEXPECTEDLY(hRet))
        return hRet;

    /* The view is the shell window now, so the tray may run its startup steps */
    _NotifyTray(WM_TRAY_DESKTOPVIEWREADY, 0, 0);

    _Resize();

    HWND hwndListView = FindWindowExW(m_hWndShellView, NULL, WC_LISTVIEW, NULL);

    m_hAccel = LoadAcceleratorsW(shell32_hInstance, MAKEINTRESOURCEW(IDA_DESKBROWSER));

#if 1
    /* A Windows8+ specific hack */
    ::ShowWindow(m_hWndShellView, SW_SHOW);
    ::ShowWindow(hwndListView, fHideIcons ? SW_HIDE : SW_SHOWNA);
#endif
    ShowWindow(SW_SHOW);
    UpdateWindow();

    /* Other processes find the desktop and the folder windows through the window list */
    _CreateFrameAuto();
    _RegisterWindow(FALSE, SWC_DESKTOP);

    return hRet;
}

/** Automation object for the window list entry; its site is this browser. */
VOID
CDesktopBrowser::_CreateFrameAuto(VOID)
{
    CComPtr<IShellService> pShellService;

    if (FAILED(CoCreateInstance(CLSID_DesktopFrameAuto, NULL, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARG(IUnknown, &m_FrameAuto))))
    {
        return;
    }

    if (SUCCEEDED(m_FrameAuto->QueryInterface(IID_DesktopShellService, (void **)&pShellService)))
        pShellService->SetOwner(static_cast<IShellBrowser *>(this));
    else
        IUnknown_SetSite(m_FrameAuto, static_cast<IShellBrowser *>(this));
}

/**
 * Revokes the window list entry, then registers it again with the given class
 * unless fRevokeOnly is set. The first registration starts the list server.
 */
HRESULT
CDesktopBrowser::_RegisterWindow(
    _In_ BOOL fRevokeOnly,
    _In_ int swc)
{
    CComPtr<IShellWindows> pShellWindows;
    CComPtr<IDispatch> pDispatch;
    VARIANT varDesktop;
    SAFEARRAY *psa;
    HRESULT hr = S_OK;

    if (m_WinListRegistered)
    {
        hr = CoCreateInstance(CLSID_ShellWindows, NULL, CLSCTX_INPROC_SERVER | CLSCTX_LOCAL_SERVER,
                              IID_PPV_ARG(IShellWindows, &pShellWindows));
        if (SUCCEEDED(hr))
            pShellWindows->Revoke(m_WinListCookie);
        m_WinListRegistered = FALSE;
    }

    if (fRevokeOnly)
        return hr;

    if (!pShellWindows)
        hr = SHCreateLocalServer(CLSID_ShellWindows, CLSCTX_INPROC_SERVER, IID_PPV_ARG(IShellWindows, &pShellWindows));
    if (FAILED(hr))
        return hr;

    if (m_FrameAuto)
        m_FrameAuto->QueryInterface(IID_PPV_ARG(IDispatch, &pDispatch));

    hr = pShellWindows->Register(pDispatch, HandleToLong(m_hWnd), swc, &m_WinListCookie);
    if (FAILED(hr))
        return hr;
    m_WinListRegistered = TRUE;

    /* The desktop ID list is just its terminator */
    psa = SafeArrayCreateVector(VT_UI1, 0, sizeof(USHORT));
    if (!psa)
        return E_OUTOFMEMORY;
    ZeroMemory(psa->pvData, sizeof(USHORT));

    V_VT(&varDesktop) = VT_ARRAY | VT_UI1;
    V_ARRAY(&varDesktop) = psa;
    hr = pShellWindows->OnNavigate(m_WinListCookie, &varDesktop);
    VariantClear(&varDesktop);
    return hr;
}

HRESULT STDMETHODCALLTYPE CDesktopBrowser::GetWindow(HWND *lphwnd)
{
    if (lphwnd == NULL)
        return E_POINTER;
    *lphwnd = m_hWnd;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE CDesktopBrowser::ContextSensitiveHelp(BOOL fEnterMode)
{
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE CDesktopBrowser::InsertMenusSB(HMENU hmenuShared, LPOLEMENUGROUPWIDTHS lpMenuWidths)
{
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE CDesktopBrowser::SetMenuSB(HMENU hmenuShared, HOLEMENU holemenuRes, HWND hwndActiveObject)
{
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE CDesktopBrowser::RemoveMenusSB(HMENU hmenuShared)
{
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE CDesktopBrowser::SetStatusTextSB(LPCOLESTR lpszStatusText)
{
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE CDesktopBrowser::EnableModelessSB(BOOL fEnable)
{
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE CDesktopBrowser::TranslateAcceleratorSB(LPMSG lpmsg, WORD wID)
{
    if (!::TranslateAcceleratorW(m_hWnd, m_hAccel, lpmsg))
        return S_FALSE;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE CDesktopBrowser::BrowseObject(LPCITEMIDLIST pidl, UINT wFlags)
{
    /* The desktop never browses in place; ExplorerFrame opens or reuses a folder window */
    DWORD dwLaunchFlags = 0;
    if (wFlags & SBSP_EXPLOREMODE)
        dwLaunchFlags |= SHELL_LAUNCH_EXPLORE;
    if (wFlags & SBSP_NEWBROWSER)
        dwLaunchFlags |= SHELL_LAUNCH_NEWWINDOW;

    return SHELL_OpenFolderWindow(NULL, pidl, dwLaunchFlags);
}

HRESULT STDMETHODCALLTYPE CDesktopBrowser::GetViewStateStream(DWORD grfMode, IStream **ppStrm)
{
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE CDesktopBrowser::GetControlWindow(UINT id, HWND *lphwnd)
{
    if (lphwnd == NULL)
        return E_POINTER;
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE CDesktopBrowser::SendControlMsg(UINT id, UINT uMsg, WPARAM wParam, LPARAM lParam, LRESULT *pret)
{
    if (pret == NULL)
        return E_POINTER;
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE CDesktopBrowser::QueryActiveShellView(IShellView **ppshv)
{
    if (ppshv == NULL)
        return E_POINTER;
    *ppshv = m_ShellView;
    if (*ppshv != NULL)
        (*ppshv)->AddRef();

    return S_OK;
}

HRESULT STDMETHODCALLTYPE CDesktopBrowser::OnViewWindowActive(IShellView *ppshv)
{
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE CDesktopBrowser::SetToolbarItems(LPTBBUTTON lpButtons, UINT nButtons, UINT uFlags)
{
    return E_NOTIMPL;
}

/* The desktop implements only RegisterWindow and GetPropertyBag of this interface. */
HRESULT
STDMETHODCALLTYPE
CDesktopBrowser::GetTitle(
    _In_opt_ IShellView *psv,
    _Out_writes_(cchName) LPWSTR pszName,
    _In_ DWORD cchName)
{
    return E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
CDesktopBrowser::GetTravelLog(
    _Outptr_ ITravelLog **pptl)
{
    *pptl = NULL;
    return E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
CDesktopBrowser::ShowControlWindow(
    _In_ UINT id,
    _In_ BOOL fShow)
{
    return E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
CDesktopBrowser::IsControlWindowShown(
    _In_ UINT id,
    _Out_opt_ BOOL *pfShown)
{
    return E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
CDesktopBrowser::DisplayParseError(
    _In_ HRESULT hres,
    _In_opt_ LPCWSTR pwszPath)
{
    return E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
CDesktopBrowser::SetNavigateState(
    _In_ BNSTATE bnstate)
{
    return E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
CDesktopBrowser::GetNavigateState(
    _Out_ BNSTATE *pbnstate)
{
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE CDesktopBrowser::UpdateWindowList()
{
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE CDesktopBrowser::UpdateBackForwardState()
{
    return E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
CDesktopBrowser::SetFlags(
    _In_ DWORD dwFlags,
    _In_ DWORD dwFlagMask)
{
    return E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
CDesktopBrowser::GetFlags(
    _Out_ DWORD *pdwFlags)
{
    return E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
CDesktopBrowser::GetPidl(
    _Outptr_ PIDLIST_ABSOLUTE *ppidl)
{
    *ppidl = NULL;
    return E_NOTIMPL;
}

DWORD STDMETHODCALLTYPE CDesktopBrowser::GetBrowserIndex()
{
    return 0;
}

HRESULT
STDMETHODCALLTYPE
CDesktopBrowser::GetHistoryObject(
    _Outptr_ IOleObject **ppole,
    _Outptr_ IStream **pstm,
    _Outptr_ IBindCtx **ppbc)
{
    *ppole = NULL;
    *pstm = NULL;
    *ppbc = NULL;
    return E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
CDesktopBrowser::GetPalette(
    _Out_ HPALETTE *hpal)
{
    return E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
CDesktopBrowser::RegisterWindow(
    _In_ BOOL fForceRegister,
    _In_ int swc)
{
    return _RegisterWindow(fForceRegister, swc);
}

HRESULT
STDMETHODCALLTYPE
CDesktopBrowser::GetPropertyBag(
    _In_ DWORD dwFlags,
    _In_ REFIID riid,
    _Outptr_ void **ppv)
{
    ITEMIDLIST deskpidl = {};

    *ppv = NULL;
    return SHGetViewStatePropertyBag(&deskpidl, L"Desktop", dwFlags | SHGVSPB_ROAM, riid, ppv);
}

HRESULT STDMETHODCALLTYPE CDesktopBrowser::SetAsDefFolderSettings()
{
    return E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
CDesktopBrowser::CreateViewWindow(
    _In_opt_ IShellItem *psiNew,
    _In_ IShellView *psvNew,
    _In_opt_ IShellView *psvOld,
    _In_ RECT *prcView,
    _Out_ HWND *phwnd)
{
    *phwnd = NULL;
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE CDesktopBrowser::QueryService(REFGUID guidService, REFIID riid, PVOID *ppv)
{
    /* FIXME - handle guidService (SID_STopLevelBrowser for IShellBrowserService etc) */
    return QueryInterface(riid, ppv);
}

LRESULT CDesktopBrowser::_NotifyTray(UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    HWND hWndTray;
    HRESULT hRet;

    hRet = m_Tray->GetTrayWindow(&hWndTray);
    if (SUCCEEDED(hRet))
        ::PostMessageW(hWndTray, uMsg, wParam, lParam);

    return 0;
}

LRESULT CDesktopBrowser::OnCommand(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    switch (LOWORD(wParam))
    {
        case FCIDM_DESKBROWSER_CLOSE:
            return _NotifyTray(TWM_DOEXITWINDOWS, 0, 0);
        case FCIDM_DESKBROWSER_FOCUS:
            if (GetKeyState(VK_SHIFT))
                return _NotifyTray(TWM_CYCLEFOCUS, 1, 0xFFFFFFFF);
            else
                return _NotifyTray(TWM_CYCLEFOCUS, 1, 1);
        case FCIDM_DESKBROWSER_SEARCH:
            SHFindFiles(NULL, NULL);
            break;
        case FCIDM_DESKBROWSER_REFRESH:
            if (m_ShellView)
                m_ShellView->Refresh();
            break;
        default:
            if (IsDesktopBrowserForwardShellViewCmd(LOWORD(wParam)) && m_hWndShellView)
                return SendMessageW(m_hWndShellView, uMsg, wParam, lParam);
            break;
    }
    return 0;
}


LRESULT CDesktopBrowser::OnEraseBkgnd(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    HDC hdc = (HDC)wParam;
    if (!m_hWndShellView || WindowFromDC(hdc) == m_hWnd)
        return PaintDesktop(hdc);

    /* A top or left appbar offsets the DC forwarded by the icon view. */
    POINT origin = {};
    ::MapWindowPoints(m_hWnd, m_hWndShellView, &origin, 1);
    POINT saved;
    if ((!origin.x && !origin.y) || !OffsetViewportOrgEx(hdc, origin.x, origin.y, &saved))
        return PaintDesktop(hdc);

    BOOL painted = PaintDesktop(hdc);
    SetViewportOrgEx(hdc, saved.x, saved.y, NULL);
    return painted;
}

LRESULT CDesktopBrowser::OnSize(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    if (uMsg == WM_DISPLAYCHANGE)
    {
        if (m_hWndShellView)
            _Resize();
        return 0;
    }

    if (wParam == SIZE_MINIMIZED)
    {
        /* Hey, we're the desktop!!! */
        ::ShowWindow(m_hWnd, SW_RESTORE);
    }

    if (m_hWndShellView)
        ::InvalidateRect(m_hWndShellView, NULL, TRUE);

    return 0;
}

LRESULT CDesktopBrowser::OnSettingChange(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    if (uMsg == WM_SETTINGCHANGE /* == WM_WININICHANGE */ &&
        lstrcmpiW((LPCWSTR)lParam, L"Environment") == 0)
    {
        LPVOID lpEnvironment;
        RegenerateUserEnvironment(&lpEnvironment, TRUE);
    }
    SHSettingsChanged((LPCVOID)wParam, (PCWSTR)lParam); // Invalidate cached restrictions

    if (m_hWndShellView)
    {
        /* Forward the message */
        ::SendMessageW(m_hWndShellView, uMsg, wParam, lParam);
    }

    if (uMsg == WM_SETTINGCHANGE && wParam == SPI_SETWORKAREA && m_hWndShellView)
        _Resize();
    else
        ::InvalidateRect(m_hWnd, NULL, TRUE);

    return 0;
}

LRESULT CDesktopBrowser::OnClose(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    return _NotifyTray(TWM_DOEXITWINDOWS, 0, 0);
}

LRESULT CDesktopBrowser::OnSetFocus(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    ::SetFocus(m_hWndShellView);
    return 0;
}

// Message WM_DESKTOP_GET_CNOTIFY_SERVER: Get or create the change notification server.
//   wParam: BOOL bCreate; The flag whether it creates or not.
//   lParam: Ignored.
//   return: The window handle of the server window.
LRESULT CDesktopBrowser::OnGetChangeNotifyServer(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    BOOL bCreate = (BOOL)wParam;
    if (bCreate && !::IsWindow(m_hwndChangeNotifyServer))
    {
        HRESULT hres = CChangeNotifyServer_CreateInstance(IID_PPV_ARG(IOleWindow, &m_ChangeNotifyServer));
        if (FAILED_UNEXPECTEDLY(hres))
            return NULL;

        hres = m_ChangeNotifyServer->GetWindow(&m_hwndChangeNotifyServer);
        if (FAILED_UNEXPECTEDLY(hres))
            return NULL;
    }
    return (LRESULT)m_hwndChangeNotifyServer;
}

// Detect DBT_DEVICEARRIVAL and DBT_DEVICEREMOVECOMPLETE
LRESULT CDesktopBrowser::OnDeviceChange(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    if (wParam != DBT_DEVICEARRIVAL && wParam != DBT_DEVICEREMOVECOMPLETE)
        return 0;

    DWORD dwDrives = ::GetLogicalDrives();
    for (INT iDrive = 0; iDrive <= 'Z' - 'A'; ++iDrive)
    {
        WCHAR szPath[MAX_PATH];
        DWORD dwBit = (1 << iDrive);
        if (!(m_dwDrives & dwBit) && (dwDrives & dwBit)) // The drive is added
        {
            PathBuildRootW(szPath, iDrive);
            SHChangeNotify(SHCNE_DRIVEADD, SHCNF_PATHW, szPath, NULL);
        }
        else if ((m_dwDrives & dwBit) && !(dwDrives & dwBit)) // The drive is removed
        {
            PathBuildRootW(szPath, iDrive);
            SHChangeNotify(SHCNE_DRIVEREMOVED, SHCNF_PATHW, szPath, NULL);
        }
    }

    m_dwDrives = dwDrives;
    return 0;
}

extern VOID WINAPI ShowFolderOptionsDialog(UINT Page, BOOL Async);

LRESULT CDesktopBrowser::OnShowOptionsDlg(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    switch (wParam)
    {
        case 0:
#if (NTDDI_VERSION >= NTDDI_VISTA)
        case 2:
        case 7:
#endif
            ShowFolderOptionsDialog((UINT)(UINT_PTR)wParam, TRUE);
            break;
        case 1:
            _NotifyTray(WM_COMMAND, TRAYCMD_TASKBAR_PROPERTIES, 0);
            break;
    }
    return 0;
}

LRESULT CDesktopBrowser::OnSaveState(UINT uMsg, WPARAM wParam, LPARAM lParam, BOOL &bHandled)
{
    if (m_ShellView && !SHRestricted(REST_NOSAVESET))
        m_ShellView->SaveViewState();
    return 0;
}

// Message WM_DESKTOP_LOCAL_SERVER: Start or stop serving a shell class to other processes.
LRESULT
CDesktopBrowser::OnLocalServer(
    _In_ UINT uMsg,
    _In_ WPARAM wParam,
    _In_ LPARAM lParam,
    _Inout_ BOOL &bHandled)
{
    return SHELL32_DesktopLocalServer((BOOL)wParam, lParam);
}

/**
 * Startup steps the tray hands the desktop. The desktop is already shown and registered
 * by then, so each step only reports back; a visuals request without a token expects no reply.
 */
LRESULT
CDesktopBrowser::OnStartupStep(
    _In_ UINT uMsg,
    _In_ WPARAM wParam,
    _In_ LPARAM lParam,
    _Inout_ BOOL &bHandled)
{
    switch (uMsg)
    {
        case WM_DESKTOP_CREATEAPISURFACE:
            return _NotifyTray(WM_TRAY_STARTUPPROGRESS, wParam, lParam);

        case WM_DESKTOP_SHOWVISUALS:
            if (!lParam)
                return 0;
            return _NotifyTray(WM_TRAY_STARTUPPROGRESS, 0, lParam);

        default:
            return _NotifyTray(WM_TRAY_STARTUPPROGRESS, 0, lParam);
    }
}

LRESULT
CDesktopBrowser::OnDestroy(
    _In_ UINT uMsg,
    _In_ WPARAM wParam,
    _In_ LPARAM lParam,
    _Inout_ BOOL &bHandled)
{
    CComPtr<IShellService> pShellService;

    _RegisterWindow(TRUE, -1);

    if (m_FrameAuto)
    {
        if (SUCCEEDED(m_FrameAuto->QueryInterface(IID_DesktopShellService, (void **)&pShellService)))
            pShellService->SetOwner(NULL);
        else
            IUnknown_SetSite(m_FrameAuto, NULL);
        m_FrameAuto.Release();
    }

    SHELL32_DesktopRevokeLocalServers();
    bHandled = FALSE;
    return 0;
}

HRESULT CDesktopBrowser_CreateInstance(IShellDesktopTray *Tray, REFIID riid, void **ppv)
{
    return ShellObjectCreatorInit<CDesktopBrowser, IShellDesktopTray*>(Tray, riid, ppv);
}

/*************************************************************************
 * SHCreateDesktop            [SHELL32.200]
 *
 */
HANDLE WINAPI SHCreateDesktop(IShellDesktopTray *Tray)
{
    if (Tray == NULL)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return NULL;
    }

    CComPtr<IShellBrowser> Browser;
    HRESULT hr = CDesktopBrowser_CreateInstance(Tray, IID_PPV_ARG(IShellBrowser, &Browser));
    if (FAILED_UNEXPECTEDLY(hr))
        return NULL;

    return static_cast<HANDLE>(Browser.Detach());
}

EXTERN_C VOID WINAPI SHChangeNotifyRegisterThread(_In_ DWORD Status);

/*************************************************************************
 * SHCreateDesktop            [SHELL32.201]
 *
 */
BOOL WINAPI SHDesktopMessageLoop(HANDLE hDesktop)
{
    if (hDesktop == NULL)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    MSG Msg;
    BOOL bRet;

    CComPtr<IShellBrowser> browser;
    CComPtr<IShellView> shellView;

    /* The creator keeps its reference until SHCloseDesktopHandle */
    browser = static_cast<IShellBrowser*>(hDesktop);
    HRESULT hr = browser->QueryActiveShellView(&shellView);
    if (FAILED_UNEXPECTEDLY(hr))
        return FALSE;

    /* Keep the thread change proxy alive while the desktop pumps messages */
    SHChangeNotifyRegisterThread(0);

    while ((bRet = ::GetMessageW(&Msg, NULL, 0, 0)) != 0)
    {
        if (bRet != -1)
        {
            if (shellView->TranslateAcceleratorW(&Msg) != S_OK)
            {
                ::TranslateMessage(&Msg);
                ::DispatchMessageW(&Msg);
            }
        }
    }

    SHChangeNotifyRegisterThread(1);
    return TRUE;
}

/*************************************************************************
 *  SHIsTempDisplayMode [SHELL32.724]
 *
 * Is the current display settings temporary?
 */
EXTERN_C BOOL WINAPI SHIsTempDisplayMode(VOID)
{
    TRACE("\n");

    if (GetSystemMetrics(SM_REMOTESESSION) || GetSystemMetrics(SM_REMOTECONTROL))
        return FALSE;

    DEVMODEW DevMode;
    ZeroMemory(&DevMode, sizeof(DevMode));
    DevMode.dmSize = sizeof(DevMode);

    if (!EnumDisplaySettingsW(NULL, ENUM_REGISTRY_SETTINGS, &DevMode))
        return FALSE;

    if (!DevMode.dmPelsWidth || !DevMode.dmPelsHeight)
        return FALSE;

    HDC hDC = GetDC(NULL);
    DWORD cxWidth = GetDeviceCaps(hDC, HORZRES);
    DWORD cyHeight = GetDeviceCaps(hDC, VERTRES);
    ReleaseDC(NULL, hDC);

    return (cxWidth != DevMode.dmPelsWidth || cyHeight != DevMode.dmPelsHeight);
}
