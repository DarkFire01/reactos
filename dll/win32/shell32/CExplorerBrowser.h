/*
 * PROJECT:     shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Explorer browser control, a shell view that applications host in their own windows
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

/* One sink registered through IExplorerBrowser::Advise */
typedef struct _EXPLORER_BROWSER_SINK
{
    DWORD dwCookie;
    IExplorerBrowserEvents *pebe;
} EXPLORER_BROWSER_SINK;

/* The DirectUI view frame built in duiframe, reached only through its COM contract */
struct DECLSPEC_UUID("12E418EB-5C72-4B3E-BF6B-7CF6AEE4A1E5") DECLSPEC_NOVTABLE
IViewFrame : public IUnknown
{
    STDMETHOD(IsLayoutSupported)(
        _In_ IUnknown *pfld) PURE;
    STDMETHOD(SetLayoutDefinition)(
        _In_opt_ IUnknown *pfld) PURE;
    STDMETHOD(CreateFrameWindow)(
        _In_ IUnknown *pvfh,
        _In_ const RECT *prc,
        _In_ BOOL fLightMode,
        _Out_ HWND *phwnd) PURE;
    STDMETHOD(DestroyFrameWindow)() PURE;
    STDMETHOD(SetShellView)(
        _In_ IShellView *psv,
        _In_ HWND hwnd,
        _In_ IUnknown *punkSite,
        _In_ DWORD dwFlags) PURE;
    STDMETHOD(UIActivateVF)(
        _In_ UINT uState,
        _In_ DWORD dwReason) PURE;
    STDMETHOD(TranslateAcceleratorVF)(
        _In_ MSG *pmsg) PURE;
    STDMETHOD(TranslateAcceleratorGlobalVF)(
        _In_ MSG *pmsg) PURE;
    STDMETHOD(SetMode)(
        _In_ DWORD dwMode) PURE;
};

struct DECLSPEC_UUID("D3B1CAF5-EC4F-4B2E-BCB0-60D715C93CB2") DECLSPEC_NOVTABLE
IViewFrameHost : public IOleWindow
{
    STDMETHOD(GetViewFrame)(
        _COM_Outptr_ IViewFrame **ppvf) PURE;
    STDMETHOD(RefreshViewFrame)() PURE;
};

/* How the frame's navigation pane browses and finds the shown folder, through SID_STopLevelBrowser */
struct DECLSPEC_UUID("9536CA39-1ACB-4AE6-AD27-2403D04CA28F") DECLSPEC_NOVTABLE
IShellItemBrowser : public IUnknown
{
    STDMETHOD(BrowseItem)(
        _In_ IShellItem *psi,
        _In_ UINT uFlags) PURE;
    STDMETHOD(GetCurrentItem)(
        _In_ REFIID riid,
        _COM_Outptr_ void **ppv) PURE;
    STDMETHOD(GetPendingItem)(
        _In_ REFIID riid,
        _COM_Outptr_ void **ppv) PURE;
};

#ifdef SHELL32_DUIFRAME
EXTERN_C const GUID SID_PerBrowserPropertyBag;
#endif

static const IID IID_IViewFramePrivate = __uuidof(IViewFrame);
static const IID IID_IViewFrameHostPrivate = __uuidof(IViewFrameHost);
static const IID IID_IShellItemBrowserPrivate = __uuidof(IShellItemBrowser);

class CExplorerBrowser :
    public CComCoClass<CExplorerBrowser, &CLSID_ExplorerBrowser>,
    public CComObjectRootEx<CComMultiThreadModelNoCS>,
    public IExplorerBrowser,
    public IShellBrowser,
    public ICommDlgBrowser3,
    public IServiceProvider,
    public IObjectWithSite,
    public IInputObject,
    public IFolderFilterSite,
    public IViewFrameHost,
    public IShellItemBrowser
{
public:
    CExplorerBrowser();
    virtual ~CExplorerBrowser();

    // IExplorerBrowser
    STDMETHOD(Initialize)(
        _In_ HWND hwndParent,
        _In_ const RECT *prc,
        _In_opt_ const FOLDERSETTINGS *pfs) override;
    STDMETHOD(Destroy)() override;
    STDMETHOD(SetRect)(
        _Inout_opt_ HDWP *phdwp,
        _In_ RECT rcBrowser) override;
    STDMETHOD(SetPropertyBag)(
        _In_ LPCWSTR pszPropertyBag) override;
    STDMETHOD(SetEmptyText)(
        _In_ LPCWSTR pszEmptyText) override;
    STDMETHOD(SetFolderSettings)(
        _In_ const FOLDERSETTINGS *pfs) override;
    STDMETHOD(Advise)(
        _In_ IExplorerBrowserEvents *psbe,
        _Out_ DWORD *pdwCookie) override;
    STDMETHOD(Unadvise)(
        _In_ DWORD dwCookie) override;
    STDMETHOD(SetOptions)(
        _In_ EXPLORER_BROWSER_OPTIONS dwFlag) override;
    STDMETHOD(GetOptions)(
        _Out_ EXPLORER_BROWSER_OPTIONS *pdwFlag) override;
    STDMETHOD(BrowseToIDList)(
        _In_opt_ PCUIDLIST_RELATIVE pidl,
        _In_ UINT uFlags) override;
    STDMETHOD(BrowseToObject)(
        _In_ IUnknown *punk,
        _In_ UINT uFlags) override;
    STDMETHOD(FillFromObject)(
        _In_opt_ IUnknown *punk,
        _In_ EXPLORER_BROWSER_FILL_FLAGS dwFlags) override;
    STDMETHOD(RemoveAll)() override;
    STDMETHOD(GetCurrentView)(
        _In_ REFIID riid,
        _COM_Outptr_ void **ppv) override;

    // IOleWindow
    STDMETHOD(GetWindow)(
        _Out_ HWND *phwnd) override;
    STDMETHOD(ContextSensitiveHelp)(
        _In_ BOOL fEnterMode) override;

    // IShellBrowser
    STDMETHOD(InsertMenusSB)(
        _In_ HMENU hmenuShared,
        _Inout_ LPOLEMENUGROUPWIDTHS lpMenuWidths) override;
    STDMETHOD(SetMenuSB)(
        _In_opt_ HMENU hmenuShared,
        _In_opt_ HOLEMENU holemenuRes,
        _In_opt_ HWND hwndActiveObject) override;
    STDMETHOD(RemoveMenusSB)(
        _In_ HMENU hmenuShared) override;
    STDMETHOD(SetStatusTextSB)(
        _In_opt_ LPCWSTR pszStatusText) override;
    STDMETHOD(EnableModelessSB)(
        _In_ BOOL fEnable) override;
    STDMETHOD(TranslateAcceleratorSB)(
        _In_ MSG *pmsg,
        _In_ WORD wID) override;
    STDMETHOD(BrowseObject)(
        _In_opt_ PCUIDLIST_RELATIVE pidl,
        _In_ UINT wFlags) override;
    STDMETHOD(GetViewStateStream)(
        _In_ DWORD grfMode,
        _Out_ IStream **ppStrm) override;
    STDMETHOD(GetControlWindow)(
        _In_ UINT id,
        _Out_ HWND *phwnd) override;
    STDMETHOD(SendControlMsg)(
        _In_ UINT id,
        _In_ UINT uMsg,
        _In_ WPARAM wParam,
        _In_ LPARAM lParam,
        _Out_opt_ LRESULT *pret) override;
    STDMETHOD(QueryActiveShellView)(
        _Out_ IShellView **ppshv) override;
    STDMETHOD(OnViewWindowActive)(
        _In_ IShellView *pshv) override;
    STDMETHOD(SetToolbarItems)(
        _In_opt_ LPTBBUTTONSB lpButtons,
        _In_ UINT nButtons,
        _In_ UINT uFlags) override;

    // ICommDlgBrowser
    STDMETHOD(OnDefaultCommand)(
        _In_ IShellView *ppshv) override;
    STDMETHOD(OnStateChange)(
        _In_ IShellView *ppshv,
        _In_ ULONG uChange) override;
    STDMETHOD(IncludeObject)(
        _In_ IShellView *ppshv,
        _In_ PCUITEMID_CHILD pidl) override;

    // ICommDlgBrowser2
    STDMETHOD(Notify)(
        _In_ IShellView *ppshv,
        _In_ DWORD dwNotifyType) override;
    STDMETHOD(GetDefaultMenuText)(
        _In_ IShellView *ppshv,
        _Out_writes_(cchMax) LPWSTR pszText,
        _In_ int cchMax) override;
    STDMETHOD(GetViewFlags)(
        _Out_ DWORD *pdwFlags) override;

    // ICommDlgBrowser3
    STDMETHOD(OnColumnClicked)(
        _In_ IShellView *ppshv,
        _In_ int iColumn) override;
    STDMETHOD(GetCurrentFilter)(
        _Out_writes_(cchFileSpec) LPWSTR pszFileSpec,
        _In_ int cchFileSpec) override;
    STDMETHOD(OnPreviewCreated)(
        _In_ IShellView *ppshv) override;

    // IServiceProvider
    STDMETHOD(QueryService)(
        _In_ REFGUID guidService,
        _In_ REFIID riid,
        _COM_Outptr_ void **ppv) override;

    // IObjectWithSite
    STDMETHOD(SetSite)(
        _In_opt_ IUnknown *punkSite) override;
    STDMETHOD(GetSite)(
        _In_ REFIID riid,
        _COM_Outptr_ void **ppvSite) override;

    // IInputObject
    STDMETHOD(UIActivateIO)(
        _In_ BOOL fActivate,
        _In_opt_ MSG *pmsg) override;
    STDMETHOD(HasFocusIO)() override;
    STDMETHOD(TranslateAcceleratorIO)(
        _In_ MSG *pmsg) override;

    // IFolderFilterSite
    STDMETHOD(SetFilter)(
        _In_ IUnknown *punk) override;

    // IViewFrameHost
    STDMETHOD(GetViewFrame)(
        _COM_Outptr_ IViewFrame **ppvf) override;
    STDMETHOD(RefreshViewFrame)() override;

    // IShellItemBrowser
    STDMETHOD(BrowseItem)(
        _In_ IShellItem *psi,
        _In_ UINT uFlags) override;
    STDMETHOD(GetCurrentItem)(
        _In_ REFIID riid,
        _COM_Outptr_ void **ppv) override;
    STDMETHOD(GetPendingItem)(
        _In_ REFIID riid,
        _COM_Outptr_ void **ppv) override;

    DECLARE_REGISTRY_RESOURCEID(IDR_EXPLORERBROWSER)
    DECLARE_NOT_AGGREGATABLE(CExplorerBrowser)
    DECLARE_PROTECT_FINAL_CONSTRUCT()

    BEGIN_COM_MAP(CExplorerBrowser)
        COM_INTERFACE_ENTRY_IID(IID_IExplorerBrowser, IExplorerBrowser)
        COM_INTERFACE_ENTRY_IID(IID_IShellBrowser, IShellBrowser)
        COM_INTERFACE_ENTRY_IID(IID_IOleWindow, IShellBrowser)
        COM_INTERFACE_ENTRY_IID(IID_ICommDlgBrowser, ICommDlgBrowser3)
        COM_INTERFACE_ENTRY_IID(IID_ICommDlgBrowser2, ICommDlgBrowser3)
        COM_INTERFACE_ENTRY_IID(IID_ICommDlgBrowser3, ICommDlgBrowser3)
        COM_INTERFACE_ENTRY_IID(IID_IServiceProvider, IServiceProvider)
        COM_INTERFACE_ENTRY_IID(IID_IObjectWithSite, IObjectWithSite)
        COM_INTERFACE_ENTRY_IID(IID_IInputObject, IInputObject)
        COM_INTERFACE_ENTRY_IID(IID_IFolderFilterSite, IFolderFilterSite)
        COM_INTERFACE_ENTRY_IID(IID_IViewFrameHostPrivate, IViewFrameHost)
        COM_INTERFACE_ENTRY_IID(IID_IShellItemBrowserPrivate, IShellItemBrowser)
    END_COM_MAP()

private:
    static LRESULT CALLBACK s_HostWndProc(
        _In_ HWND hwnd,
        _In_ UINT uMsg,
        _In_ WPARAM wParam,
        _In_ LPARAM lParam);

    HRESULT _ResolveTarget(
        _In_opt_ PCUIDLIST_RELATIVE pidl,
        _In_ UINT uFlags,
        _Outptr_ PIDLIST_ABSOLUTE *ppidl,
        _Out_ INT *piTravel);
    HRESULT _Navigate(
        _In_ PCIDLIST_ABSOLUTE pidl,
        _In_ INT iTravel);
    HRESULT _CreateView(
        _In_ PCIDLIST_ABSOLUTE pidl,
        _COM_Outptr_ IShellView **ppsv,
        _Out_ HWND *phwndView);
    void _RecordTravel(
        _In_ PCIDLIST_ABSOLUTE pidl,
        _In_ INT iTravel);
    void _ApplyEmptyText();
    void _PositionView();
    HRESULT _GetSiteBrowser(
        _In_ REFIID riid,
        _COM_Outptr_ void **ppv);
    HRESULT _RunQueuedNavigation();
    BOOL _WantsFrame();
    HRESULT _AttachToFrame(
        _In_ PCIDLIST_ABSOLUTE pidl,
        _In_ IShellView *psv,
        _In_ HWND hwndView);
    void _DestroyFrame();

    void _FireNavigationPending(
        _In_ PCIDLIST_ABSOLUTE pidl,
        _Out_ HRESULT *phr);
    void _FireViewCreated(
        _In_ IShellView *psv);
    void _FireNavigationComplete(
        _In_ PCIDLIST_ABSOLUTE pidl);
    void _FireNavigationFailed(
        _In_ PCIDLIST_ABSOLUTE pidl);

    HWND m_hwndParent;
    HWND m_hwndHost;
    HWND m_hwndMessage;
    HWND m_hwndView;
    HWND m_hwndFrame;
    IViewFrame *m_pvf;
    BOOL m_fFrameFailed;
    IPropertyBag *m_ppbBrowser;
    RECT m_rc;
    FOLDERSETTINGS m_fs;
    EXPLORER_BROWSER_OPTIONS m_Options;
    IShellView *m_psv;
    IShellFolder *m_psf;
    PIDLIST_ABSOLUTE m_pidlCurrent;
    IUnknown *m_punkSite;
    IFolderFilter *m_pFilter;
    EXPLORER_BROWSER_SINK *m_rgSinks;
    UINT m_cSinks;
    DWORD m_dwNextCookie;
    PWSTR m_pszEmptyText;
    PWSTR m_pszPropertyBag;
    PIDLIST_ABSOLUTE *m_rgTravel;
    UINT m_cTravel;
    UINT m_iTravel;
    BOOL m_fBrowsePending;
    BOOL m_fNavigatedOnce;
    PIDLIST_RELATIVE m_pidlQueued;
    UINT m_uQueuedFlags;
    PCIDLIST_ABSOLUTE m_pidlPending;
};
