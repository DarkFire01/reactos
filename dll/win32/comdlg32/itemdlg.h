/*
 * PROJECT:     ReactOS Common Dialogs
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Common item dialog (IFileOpenDialog and IFileSaveDialog)
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <shobjidl.h>
#include <propsys.h>
#include <commctrl.h>

/* Navigation bar and its private contract. The IIDs are the ones ExplorerFrame answers to. */

DEFINE_GUID(CLSID_NavBar, 0x056440FD, 0x8568, 0x48E7, 0xA6, 0x32, 0x72, 0x15, 0x72, 0x43, 0xB5, 0x5B);
DEFINE_GUID(IID_IShellNavigationTarget, 0x2CE15729, 0x376F, 0x4372, 0xAD, 0x30, 0x41, 0x48, 0xA6, 0x32, 0x6E, 0xE8);
DEFINE_GUID(IID_IShellNavigationBand, 0xE93D4057, 0xB9A2, 0x42A5, 0x8A, 0xF8, 0xE5, 0xBB, 0xF1, 0x77, 0xD3, 0x65);
DEFINE_GUID(IID_IShellTravelLogUI, 0xDB126A9B, 0x7868, 0x43A3, 0x82, 0xE7, 0x53, 0x64, 0xA3, 0xA1, 0xA5, 0x41);
DEFINE_GUID(IID_IShellSearchTarget, 0x9A7A94F5, 0xFBF1, 0x49A8, 0xB0, 0xD9, 0x44, 0x66, 0x76, 0x35, 0xFE, 0x97);

/* An older build of IFileDialogCustomize answers to this IID as well */
DEFINE_GUID(IID_IFileDialogCustomizeAlt, 0x8016B7B3, 0x3D49, 0x4504, 0xA0, 0xAA, 0x2A, 0x37, 0x49, 0x4E, 0x60, 0x6F);

#define NAVSTATE_CANGOBACK          0x1
#define NAVSTATE_CANGOFORWARD       0x2
#define NAVSTATE_LOCATIONCHANGED    0x4

#define NAVITEM_FORWARD             1
#define NAVITEM_BACK                2
#define NAVITEM_HISTORY_BASE        10

#define TRAVELITEM_CURRENT          0x1
#define TRAVELITEM_BACK             0x2
#define TRAVELITEM_FORWARD          0x4

#define SEARCHNOTIFY_KEYPRESS       0x1
#define SEARCHNOTIFY_USERPAUSE      0x2
#define SEARCHNOTIFY_FORCE          0x8

struct IShellTravelLogUI : public IUnknown
{
    STDMETHOD(Reset)() PURE;
    STDMETHOD(AddTravelLogItem)(
        _In_ LONG nID,
        _In_ PCWSTR pszTitle,
        _In_ DWORD dwFlags) PURE;
    STDMETHOD(ShowTravelLog)(
        _In_ int x,
        _In_ int y,
        _In_ HWND hwndParent,
        _In_ const RECT *prcExclude,
        _Out_ LONG *pnID) PURE;
};

struct IShellNavigationTarget : public IUnknown
{
    STDMETHOD(GoBack)() PURE;
    STDMETHOD(GoForward)() PURE;
    STDMETHOD(Stop)() PURE;
    STDMETHOD(Refresh)(
        _In_ int lRefreshFlags) PURE;
    STDMETHOD(NavigateToUrl)(
        _In_ PCWSTR pszUrl,
        _In_ LONG lNavFlags) PURE;
    STDMETHOD(NavigateToPidl)(
        _In_ PCIDLIST_ABSOLUTE pidl,
        _In_ LONG lNavFlags) PURE;
    STDMETHOD(PopulateTravelLog)(
        _In_ IShellTravelLogUI *pTravelLogUI) PURE;
    STDMETHOD(NavigateTravelLog)(
        _In_ int nID) PURE;
    STDMETHOD(GetTargetItem)(
        _In_ REFIID riid,
        _COM_Outptr_ void **ppv) PURE;
    STDMETHOD(GetViewItems)(
        _COM_Outptr_ IUnknown **ppItemStore) PURE;
    STDMETHOD(GetViewFilters)(
        _COM_Outptr_ IUnknown **ppViewFilters) PURE;
    STDMETHOD(GetNavItemTitle)(
        _In_ int nItemID,
        _Out_writes_(cchTitle) PWSTR pszTitle,
        _In_ UINT cchTitle) PURE;
    STDMETHOD(RestoreFrame)() PURE;
};

struct IShellNavigationBand : public IUnknown
{
    STDMETHOD(SetNavigationTarget)(
        _In_opt_ IShellNavigationTarget *pNavTarget) PURE;
    STDMETHOD(SetNavigationState)(
        _In_ DWORD dwNavState) PURE;
    STDMETHOD(SetProgress)(
        _In_ DWORD dwState,
        _In_ LONG nProgress,
        _In_ LONG nProgressMax) PURE;
};

struct IShellSearchTarget : public IUnknown
{
    STDMETHOD(Search)(
        _In_ PCWSTR pszSearchText,
        _In_ DWORD dwCommand) PURE;
    STDMETHOD(OnSearchTextNotify)(
        _In_ PCWSTR pszSearchText,
        _In_ PCWSTR pszStrippedText,
        _In_ DWORD dwNotify) PURE;
    STDMETHOD(GetSearchText)(
        _Out_writes_(cch) PWSTR pszSearchText,
        _In_ UINT cch) PURE;
    STDMETHOD(GetPromptText)(
        _Out_writes_(cch) PWSTR pszPromptText,
        _In_ UINT cch) PURE;
    STDMETHOD(GetACEnumString)(
        _COM_Outptr_ IEnumString **ppEnumString) PURE;
    STDMETHOD(GetMenu)(
        _Out_ HMENU *phmenu) PURE;
    STDMETHOD(InitMenuPopup)(
        _In_ HMENU hMenu) PURE;
    STDMETHOD(OnMenuCommand)(
        _In_ DWORD dwCmd) PURE;
    STDMETHOD(Enter)(
        _In_ IUnknown *pSearchScope) PURE;
    STDMETHOD(Exit)() PURE;
};

/* The service the browser frame looks for to know it is inside a file dialog */
DEFINE_GUID(IID_IFileDialogPrivate, 0xAC92FFC5, 0xF0E9, 0x455A, 0x90, 0x6B, 0x4A, 0x83, 0xE7, 0x4A, 0x80, 0x3B);

/* What the explorer browser answers with when it hosts its view in a frame */
DEFINE_GUID(IID_IViewFrameHost, 0xD3B1CAF5, 0xEC4F, 0x4B2E, 0xBC, 0xB0, 0x60, 0xD7, 0x15, 0xC9, 0x3C, 0xB2);

struct IViewFrameHost : public IOleWindow
{
    STDMETHOD(GetViewFrame)(
        _COM_Outptr_ IUnknown **ppvf) PURE;
    STDMETHOD(RefreshViewFrame)() PURE;
};

/* Kinds of controls added through IFileDialogCustomize */
typedef enum _CUSTOM_KIND
{
    CustomPushButton,
    CustomComboBox,
    CustomRadioList,
    CustomCheckButton,
    CustomEditBox,
    CustomSeparator,
    CustomText,
    CustomMenu,
    CustomGroup,
    CustomOpenDropDown
} CUSTOM_KIND;

typedef struct _CUSTOM_ITEM
{
    DWORD dwId;
    PWSTR pszLabel;
    CDCONTROLSTATEF State;
    HWND hwnd;
} CUSTOM_ITEM, *PCUSTOM_ITEM;

typedef struct _CUSTOM_CONTROL
{
    DWORD dwId;
    CUSTOM_KIND Kind;
    CDCONTROLSTATEF State;
    PWSTR pszLabel;
    BOOL fChecked;
    BOOL fProminent;
    DWORD dwGroupId;
    DWORD dwSelectedItem;
    PCUSTOM_ITEM Items;
    UINT cItems;
    UINT cItemsMax;
    HWND hwnd;
    HWND hwndLabel;
    WORD wCtrlId;
    SIZE Desired;
} CUSTOM_CONTROL, *PCUSTOM_CONTROL;

/* A place the application added to the navigation pane */
typedef struct _ADDED_PLACE
{
    PIDLIST_ABSOLUTE pidl;
    FDAP fdap;
} ADDED_PLACE;

/* One place in the navigation history */
typedef struct _HISTORY_ENTRY
{
    PIDLIST_ABSOLUTE pidl;
} HISTORY_ENTRY;

/* Child window ids that are not in the dialog template */
#define IDC_ITEMDLG_BROWSER     0x0480
#define IDC_ITEMDLG_TREE        0x0481
#define IDC_ITEMDLG_CMDBAR      0x0482
#define IDC_ITEMDLG_VIEWBAR     0x0483
#define IDC_ITEMDLG_TOGGLE      0x0484
#define IDC_ITEMDLG_GRIP        0x0485
#define IDC_ITEMDLG_FALLBACKNAV 0x0486
#define IDC_ITEMDLG_ADDRESS     0x0487
#define IDC_ITEMDLG_CUSTOMBASE  0x2000

/* Command bar and fallback navigation commands */
#define IDM_ITEMDLG_ORGANIZE    0x5001
#define IDM_ITEMDLG_NEWFOLDER   0x5002
#define IDM_ITEMDLG_VIEWMODE    0x5003
#define IDM_ITEMDLG_BACK        0x5010
#define IDM_ITEMDLG_FORWARD     0x5011
#define IDM_ITEMDLG_UP          0x5012
#define IDM_ITEMDLG_TOGGLE      0x5020

/* Private messages */
#define WM_ITEMDLG_UPDATEOK     (WM_APP + 0x10)
#define WM_ITEMDLG_SELECTNEW    (WM_APP + 0x11)
#define WM_ITEMDLG_INITNAV      (WM_APP + 0x12)

class CFileOpenSave :
    public IFileOpenDialog,
    public IFileSaveDialog,
    public IFileDialog2,
    public IFileDialogCustomize,
    public IServiceProvider,
    public IObjectWithSite,
    public ICommDlgBrowser3,
    public IExplorerBrowserEvents,
    public IDockingWindowSite,
    public IInputObjectSite,
    public IShellNavigationTarget,
    public IShellSearchTarget,
    public INameSpaceTreeControlEvents,
    public IExplorerPaneVisibility
{
public:
    CFileOpenSave(
        _In_ BOOL fSave);

    /* Members start out zeroed, as the shell's own objects do */
    static void *operator new(
        _In_ size_t cb)
    {
        return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, cb);
    }

    static void operator delete(
        _In_ void *pv)
    {
        HeapFree(GetProcessHeap(), 0, pv);
    }

    UINT GetChosenTypeIndex() const
    {
        return _iFileType;
    }

    /* GetOpenFileName without an initial folder also looks at the working directory */
    void UseWorkingDirectory()
    {
        _fUseWorkingDir = TRUE;
    }

    BOOL GetOpenDropDownChoice(
        _Out_ DWORD *pdwItem) const;

    BOOL HasLastVisitedFolder()
    {
        PIDLIST_ABSOLUTE pidl;

        if (!_LoadLastVisitedFolder(&pidl))
            return FALSE;
        ILFree(pidl);
        return TRUE;
    }

    PCWSTR GetPersistName()
    {
        return _GetPersistName();
    }

    // IUnknown
    STDMETHOD(QueryInterface)(
        _In_ REFIID riid,
        _COM_Outptr_ void **ppv) override;
    STDMETHOD_(ULONG, AddRef)() override;
    STDMETHOD_(ULONG, Release)() override;

    // IModalWindow
    STDMETHOD(Show)(
        _In_opt_ HWND hwndOwner) override;

    // IFileDialog
    STDMETHOD(SetFileTypes)(
        _In_ UINT cFileTypes,
        _In_reads_(cFileTypes) const COMDLG_FILTERSPEC *rgFilterSpec) override;
    STDMETHOD(SetFileTypeIndex)(
        _In_ UINT iFileType) override;
    STDMETHOD(GetFileTypeIndex)(
        _Out_ UINT *piFileType) override;
    STDMETHOD(Advise)(
        _In_ IFileDialogEvents *pfde,
        _Out_ DWORD *pdwCookie) override;
    STDMETHOD(Unadvise)(
        _In_ DWORD dwCookie) override;
    STDMETHOD(SetOptions)(
        _In_ FILEOPENDIALOGOPTIONS fos) override;
    STDMETHOD(GetOptions)(
        _Out_ FILEOPENDIALOGOPTIONS *pfos) override;
    STDMETHOD(SetDefaultFolder)(
        _In_ IShellItem *psi) override;
    STDMETHOD(SetFolder)(
        _In_ IShellItem *psi) override;
    STDMETHOD(GetFolder)(
        _COM_Outptr_ IShellItem **ppsi) override;
    STDMETHOD(GetCurrentSelection)(
        _COM_Outptr_ IShellItem **ppsi) override;
    STDMETHOD(SetFileName)(
        _In_ LPCWSTR pszName) override;
    STDMETHOD(GetFileName)(
        _Outptr_ LPWSTR *pszName) override;
    STDMETHOD(SetTitle)(
        _In_ LPCWSTR pszTitle) override;
    STDMETHOD(SetOkButtonLabel)(
        _In_ LPCWSTR pszText) override;
    STDMETHOD(SetFileNameLabel)(
        _In_ LPCWSTR pszLabel) override;
    STDMETHOD(GetResult)(
        _COM_Outptr_ IShellItem **ppsi) override;
    STDMETHOD(AddPlace)(
        _In_ IShellItem *psi,
        _In_ FDAP fdap) override;
    STDMETHOD(SetDefaultExtension)(
        _In_ LPCWSTR pszDefaultExtension) override;
    STDMETHOD(Close)(
        _In_ HRESULT hr) override;
    STDMETHOD(SetClientGuid)(
        _In_ REFGUID guid) override;
    STDMETHOD(ClearClientData)() override;
    STDMETHOD(SetFilter)(
        _In_ IShellItemFilter *pFilter) override;

    // IFileOpenDialog
    STDMETHOD(GetResults)(
        _COM_Outptr_ IShellItemArray **ppenum) override;
    STDMETHOD(GetSelectedItems)(
        _COM_Outptr_ IShellItemArray **ppsai) override;

    // IFileSaveDialog
    STDMETHOD(SetSaveAsItem)(
        _In_ IShellItem *psi) override;
    STDMETHOD(SetProperties)(
        _In_ IPropertyStore *pStore) override;
    STDMETHOD(SetCollectedProperties)(
        _In_ IPropertyDescriptionList *pList,
        _In_ BOOL fAppendDefault) override;
    STDMETHOD(GetProperties)(
        _COM_Outptr_ IPropertyStore **ppStore) override;
    STDMETHOD(ApplyProperties)(
        _In_ IShellItem *psi,
        _In_ IPropertyStore *pStore,
        _In_opt_ HWND hwnd,
        _In_opt_ IFileOperationProgressSink *pSink) override;

    // IFileDialog2
    STDMETHOD(SetCancelButtonLabel)(
        _In_ LPCWSTR pszLabel) override;
    STDMETHOD(SetNavigationRoot)(
        _In_ IShellItem *psi) override;

    // IFileDialogCustomize
    STDMETHOD(EnableOpenDropDown)(
        _In_ DWORD dwIDCtl) override;
    STDMETHOD(AddMenu)(
        _In_ DWORD dwIDCtl,
        _In_ LPCWSTR pszLabel) override;
    STDMETHOD(AddPushButton)(
        _In_ DWORD dwIDCtl,
        _In_ LPCWSTR pszLabel) override;
    STDMETHOD(AddComboBox)(
        _In_ DWORD dwIDCtl) override;
    STDMETHOD(AddRadioButtonList)(
        _In_ DWORD dwIDCtl) override;
    STDMETHOD(AddCheckButton)(
        _In_ DWORD dwIDCtl,
        _In_ LPCWSTR pszLabel,
        _In_ BOOL bChecked) override;
    STDMETHOD(AddEditBox)(
        _In_ DWORD dwIDCtl,
        _In_ LPCWSTR pszText) override;
    STDMETHOD(AddSeparator)(
        _In_ DWORD dwIDCtl) override;
    STDMETHOD(AddText)(
        _In_ DWORD dwIDCtl,
        _In_ LPCWSTR pszText) override;
    STDMETHOD(SetControlLabel)(
        _In_ DWORD dwIDCtl,
        _In_ LPCWSTR pszLabel) override;
    STDMETHOD(GetControlState)(
        _In_ DWORD dwIDCtl,
        _Out_ CDCONTROLSTATEF *pdwState) override;
    STDMETHOD(SetControlState)(
        _In_ DWORD dwIDCtl,
        _In_ CDCONTROLSTATEF dwState) override;
    STDMETHOD(GetEditBoxText)(
        _In_ DWORD dwIDCtl,
        _Outptr_ WCHAR **ppszText) override;
    STDMETHOD(SetEditBoxText)(
        _In_ DWORD dwIDCtl,
        _In_ LPCWSTR pszText) override;
    STDMETHOD(GetCheckButtonState)(
        _In_ DWORD dwIDCtl,
        _Out_ BOOL *pbChecked) override;
    STDMETHOD(SetCheckButtonState)(
        _In_ DWORD dwIDCtl,
        _In_ BOOL bChecked) override;
    STDMETHOD(AddControlItem)(
        _In_ DWORD dwIDCtl,
        _In_ DWORD dwIDItem,
        _In_ LPCWSTR pszLabel) override;
    STDMETHOD(RemoveControlItem)(
        _In_ DWORD dwIDCtl,
        _In_ DWORD dwIDItem) override;
    STDMETHOD(RemoveAllControlItems)(
        _In_ DWORD dwIDCtl) override;
    STDMETHOD(GetControlItemState)(
        _In_ DWORD dwIDCtl,
        _In_ DWORD dwIDItem,
        _Out_ CDCONTROLSTATEF *pdwState) override;
    STDMETHOD(SetControlItemState)(
        _In_ DWORD dwIDCtl,
        _In_ DWORD dwIDItem,
        _In_ CDCONTROLSTATEF dwState) override;
    STDMETHOD(GetSelectedControlItem)(
        _In_ DWORD dwIDCtl,
        _Out_ DWORD *pdwIDItem) override;
    STDMETHOD(SetSelectedControlItem)(
        _In_ DWORD dwIDCtl,
        _In_ DWORD dwIDItem) override;
    STDMETHOD(StartVisualGroup)(
        _In_ DWORD dwIDCtl,
        _In_ LPCWSTR pszLabel) override;
    STDMETHOD(EndVisualGroup)() override;
    STDMETHOD(MakeProminent)(
        _In_ DWORD dwIDCtl) override;
    STDMETHOD(SetControlItemText)(
        _In_ DWORD dwIDCtl,
        _In_ DWORD dwIDItem,
        _In_ LPCWSTR pszLabel) override;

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

    // IExplorerBrowserEvents
    STDMETHOD(OnNavigationPending)(
        _In_ PCIDLIST_ABSOLUTE pidlFolder) override;
    STDMETHOD(OnViewCreated)(
        _In_ IShellView *psv) override;
    STDMETHOD(OnNavigationComplete)(
        _In_ PCIDLIST_ABSOLUTE pidlFolder) override;
    STDMETHOD(OnNavigationFailed)(
        _In_ PCIDLIST_ABSOLUTE pidlFolder) override;

    // IOleWindow
    STDMETHOD(GetWindow)(
        _Out_ HWND *phwnd) override;
    STDMETHOD(ContextSensitiveHelp)(
        _In_ BOOL fEnterMode) override;

    // IDockingWindowSite
    STDMETHOD(GetBorderDW)(
        _In_ IUnknown *punkObj,
        _Out_ LPRECT prcBorder) override;
    STDMETHOD(RequestBorderSpaceDW)(
        _In_ IUnknown *punkObj,
        _In_ LPCBORDERWIDTHS pbw) override;
    STDMETHOD(SetBorderSpaceDW)(
        _In_ IUnknown *punkObj,
        _In_ LPCBORDERWIDTHS pbw) override;

    // IInputObjectSite
    STDMETHOD(OnFocusChangeIS)(
        _In_ IUnknown *punkObj,
        _In_ BOOL fSetFocus) override;

    // IShellNavigationTarget
    STDMETHOD(GoBack)() override;
    STDMETHOD(GoForward)() override;
    STDMETHOD(Stop)() override;
    STDMETHOD(Refresh)(
        _In_ int lRefreshFlags) override;
    STDMETHOD(NavigateToUrl)(
        _In_ PCWSTR pszUrl,
        _In_ LONG lNavFlags) override;
    STDMETHOD(NavigateToPidl)(
        _In_ PCIDLIST_ABSOLUTE pidl,
        _In_ LONG lNavFlags) override;
    STDMETHOD(PopulateTravelLog)(
        _In_ IShellTravelLogUI *pTravelLogUI) override;
    STDMETHOD(NavigateTravelLog)(
        _In_ int nID) override;
    STDMETHOD(GetTargetItem)(
        _In_ REFIID riid,
        _COM_Outptr_ void **ppv) override;
    STDMETHOD(GetViewItems)(
        _COM_Outptr_ IUnknown **ppItemStore) override;
    STDMETHOD(GetViewFilters)(
        _COM_Outptr_ IUnknown **ppViewFilters) override;
    STDMETHOD(GetNavItemTitle)(
        _In_ int nItemID,
        _Out_writes_(cchTitle) PWSTR pszTitle,
        _In_ UINT cchTitle) override;
    STDMETHOD(RestoreFrame)() override;

    // IShellSearchTarget
    STDMETHOD(Search)(
        _In_ PCWSTR pszSearchText,
        _In_ DWORD dwCommand) override;
    STDMETHOD(OnSearchTextNotify)(
        _In_ PCWSTR pszSearchText,
        _In_ PCWSTR pszStrippedText,
        _In_ DWORD dwNotify) override;
    STDMETHOD(GetSearchText)(
        _Out_writes_(cch) PWSTR pszSearchText,
        _In_ UINT cch) override;
    STDMETHOD(GetPromptText)(
        _Out_writes_(cch) PWSTR pszPromptText,
        _In_ UINT cch) override;
    STDMETHOD(GetACEnumString)(
        _COM_Outptr_ IEnumString **ppEnumString) override;
    STDMETHOD(GetMenu)(
        _Out_ HMENU *phmenu) override;
    STDMETHOD(InitMenuPopup)(
        _In_ HMENU hMenu) override;
    STDMETHOD(OnMenuCommand)(
        _In_ DWORD dwCmd) override;
    STDMETHOD(Enter)(
        _In_ IUnknown *pSearchScope) override;
    STDMETHOD(Exit)() override;

    // IExplorerPaneVisibility
    STDMETHOD(GetPaneState)(
        _In_ REFEXPLORERPANE ep,
        _Out_ EXPLORERPANESTATE *peps) override;

    // INameSpaceTreeControlEvents
    STDMETHOD(OnItemClick)(
        _In_ IShellItem *psi,
        _In_ NSTCEHITTEST nstceHitTest,
        _In_ NSTCECLICKTYPE nstceClickType) override;
    STDMETHOD(OnPropertyItemCommit)(
        _In_ IShellItem *psi) override;
    STDMETHOD(OnItemStateChanging)(
        _In_ IShellItem *psi,
        _In_ NSTCITEMSTATE nstcisMask,
        _In_ NSTCITEMSTATE nstcisState) override;
    STDMETHOD(OnItemStateChanged)(
        _In_ IShellItem *psi,
        _In_ NSTCITEMSTATE nstcisMask,
        _In_ NSTCITEMSTATE nstcisState) override;
    STDMETHOD(OnSelectionChanged)(
        _In_ IShellItemArray *psiaSelection) override;
    STDMETHOD(OnKeyboardInput)(
        _In_ UINT uMsg,
        _In_ WPARAM wParam,
        _In_ LPARAM lParam) override;
    STDMETHOD(OnBeforeExpand)(
        _In_ IShellItem *psi) override;
    STDMETHOD(OnAfterExpand)(
        _In_ IShellItem *psi) override;
    STDMETHOD(OnBeginLabelEdit)(
        _In_ IShellItem *psi) override;
    STDMETHOD(OnEndLabelEdit)(
        _In_ IShellItem *psi) override;
    STDMETHOD(OnGetToolTip)(
        _In_ IShellItem *psi,
        _Out_writes_(cchTip) LPWSTR pszTip,
        _In_ int cchTip) override;
    STDMETHOD(OnBeforeItemDelete)(
        _In_ IShellItem *psi) override;
    STDMETHOD(OnItemAdded)(
        _In_ IShellItem *psi,
        _In_ BOOL fIsRoot) override;
    STDMETHOD(OnItemDeleted)(
        _In_ IShellItem *psi,
        _In_ BOOL fIsRoot) override;
    STDMETHOD(OnBeforeContextMenu)(
        _In_opt_ IShellItem *psi,
        _In_ REFIID riid,
        _COM_Outptr_result_maybenull_ void **ppv) override;
    STDMETHOD(OnAfterContextMenu)(
        _In_ IShellItem *psi,
        _In_ IContextMenu *pcmIn,
        _In_ REFIID riid,
        _COM_Outptr_result_maybenull_ void **ppv) override;
    STDMETHOD(OnBeforeStateImageChange)(
        _In_ IShellItem *psi) override;
    STDMETHOD(OnGetDefaultIconIndex)(
        _In_ IShellItem *psi,
        _Out_ int *piDefaultIcon,
        _Out_ int *piOpenIcon) override;

private:
    ~CFileOpenSave();

    IFileDialog *_AsDialog()
    {
        if (_fSave)
            return static_cast<IFileSaveDialog *>(this);
        return static_cast<IFileOpenDialog *>(this);
    }

    static INT_PTR CALLBACK s_DlgProc(
        _In_ HWND hwnd,
        _In_ UINT uMsg,
        _In_ WPARAM wParam,
        _In_ LPARAM lParam);
    static LRESULT CALLBACK s_MsgFilterProc(
        _In_ int nCode,
        _In_ WPARAM wParam,
        _In_ LPARAM lParam);
    static LRESULT CALLBACK s_PanelProc(
        _In_ HWND hwnd,
        _In_ UINT uMsg,
        _In_ WPARAM wParam,
        _In_ LPARAM lParam,
        _In_ UINT_PTR uIdSubclass,
        _In_ DWORD_PTR dwRefData);

    INT_PTR _DlgProc(
        _In_ UINT uMsg,
        _In_ WPARAM wParam,
        _In_ LPARAM lParam);
    BOOL _OnInitDialog();
    void _OnDestroy();
    void _OnCommand(
        _In_ WORD wId,
        _In_ WORD wCode,
        _In_ HWND hwndCtl);
    LRESULT _OnNotify(
        _In_ NMHDR *pnmh);
    BOOL _TranslateDialogMessage(
        _In_ MSG *pmsg);

    /* Layout */
    int _Scale(
        _In_ int nLogical) const;
    void _ComputeDefaultSize(
        _Out_ SIZE *psize);
    void _Layout();
    int _MeasureCustomArea(
        _In_ int cxAvailable);
    int _PlaceCustomControls(
        _Inout_opt_ HDWP *phdwp,
        _In_ int x,
        _In_ int y,
        _In_ int cxAvailable);
    void _SetMiniMode(
        _In_ BOOL fMini,
        _In_ BOOL fResize);
    void _UpdateToggle();
    void _PaintBackground(
        _In_ HDC hdc);
    void _ApplyDarkControls();
    void _OnSettingChange(
        _In_ LPARAM lParam);
    HBRUSH _GetFieldBrush();
    int _BottomPanelHeight();

    /* Standard controls */
    void _InitStandardControls();
    void _FillFileTypes();
    void _ApplyLabels();
    void _UpdateOkLabel();
    void _UpdateFileNameFromSelection();
    HRESULT _SetEditText(
        _In_ PCWSTR pszText);
    HRESULT _GetEditText(
        _Outptr_ PWSTR *ppsz);
    void _OnTypeChanged();
    void _SetupAutoComplete();
    void _UpdateAutoCompleteFolder();

    /* Navigation */
    HRESULT _CreateBrowser();
    void _CreateNavigationBar();
    void _CreateFallbackNavBar();
    void _CreateNavPane();
    void _CreateCommandBar();
    BOOL _BrowserHasFrame();
    void _CreateFallbackPanes();
    HRESULT _NavigateTo(
        _In_ PCIDLIST_ABSOLUTE pidl,
        _In_ BOOL fHistory);
    HRESULT _NavigateToInitialFolder();
    HRESULT _GetStartingFolder(
        _In_ UINT iCandidate,
        _Outptr_ PIDLIST_ABSOLUTE *ppidl);
    void _PushHistory(
        _In_ PCIDLIST_ABSOLUTE pidl);
    void _UpdateNavState();
    void _SyncTreeSelection();
    void _AddTreeRoot(
        _In_ IShellItem *psi,
        _In_ SHCONTF grfFlags,
        _In_ NSTCROOTSTYLE nstcrs,
        _In_ BOOL fTop);
    void _NavigateUp();
    HRESULT _GetCurrentFolderItem(
        _COM_Outptr_ IShellItem **ppsi);
    HRESULT _GetFolderView(
        _In_ REFIID riid,
        _COM_Outptr_ void **ppv);
    void _RefreshView();
    void _ShowOrganizeMenu();
    void _ShowViewMenu(
        _In_ BOOL fCycle);
    void _CreateNewFolder();
    void _SelectNewFolder();
    void _InvokeSelectionVerb(
        _In_ PCSTR pszVerb,
        _In_ BOOL fBackground);
    void _UpdateCommandBar();
    void _SetFallbackAddress();
    void _NavigateFallbackAddress();
    void _OnSplitterDrag(
        _In_ int x);
    BOOL _LoadLastVisitedFolder(
        _Outptr_ PIDLIST_ABSOLUTE *ppidl);
    void _SaveLastVisitedFolder();
    void _LoadSavedSize(
        _Out_ SIZE *psize,
        _Out_ BOOL *pfMini);
    void _SaveSize();
    PCWSTR _GetPersistName();

    /* Custom controls */
    PCUSTOM_CONTROL _FindControl(
        _In_ DWORD dwId);
    PCUSTOM_CONTROL _FindControlByWindow(
        _In_ HWND hwnd);
    PCUSTOM_ITEM _FindItem(
        _In_ PCUSTOM_CONTROL pctl,
        _In_ DWORD dwItem);
    HRESULT _AddControl(
        _In_ DWORD dwId,
        _In_ CUSTOM_KIND Kind,
        _In_opt_ PCWSTR pszLabel,
        _Outptr_opt_ PCUSTOM_CONTROL *ppctl);
    void _CreateControlWindow(
        _Inout_ PCUSTOM_CONTROL pctl);
    void _CreateAllControlWindows();
    void _DestroyControlWindows();
    void _SyncControlState(
        _In_ PCUSTOM_CONTROL pctl);
    void _SyncControlItems(
        _In_ PCUSTOM_CONTROL pctl);
    void _MeasureControl(
        _Inout_ PCUSTOM_CONTROL pctl);
    void _DetermineProminent();
    void _OnCustomCommand(
        _In_ PCUSTOM_CONTROL pctl,
        _In_ WORD wCode,
        _In_ HWND hwndCtl);
    void _ShowControlMenu(
        _In_ PCUSTOM_CONTROL pctl);
    BOOL _IsControlVisible(
        _In_ PCUSTOM_CONTROL pctl);
    void _FreeControls();
    void _NeedLayout();

    /* Results */
    void _OnOk();
    HRESULT _ProcessName(
        _In_ PCWSTR pszName,
        _Out_ BOOL *pfNavigated,
        _COM_Outptr_result_maybenull_ IShellItem **ppsi);
    HRESULT _ParseName(
        _In_ PCWSTR pszName,
        _Outptr_ PIDLIST_ABSOLUTE *ppidl);
    HRESULT _AddExtension(
        _In_ PCWSTR pszName,
        _Outptr_ PWSTR *ppszOut);
    BOOL _ValidateResult(
        _In_ IShellItem *psi,
        _In_ PCWSTR pszTyped);
    BOOL _ConfirmOverwrite(
        _In_ IShellItem *psi);
    void _ShowError(
        _In_ UINT idsMessage,
        _In_ UINT idsHint,
        _In_opt_ PCWSTR pszName);
    HRESULT _SplitNames(
        _In_ PCWSTR pszText,
        _Out_ PWSTR **pppszNames,
        _Out_ UINT *pcNames);
    BOOL _ApplyWildcard(
        _In_ PCWSTR pszName);
    BOOL _MatchesFilter(
        _In_ PCWSTR pszName);
    PCWSTR _GetCurrentSpec();
    void _UpdateDefaultExtension();
    HRESULT _SelectionToResults(
        _In_opt_ IShellItemArray *psia);
    BOOL _FireFileOk();
    void _EndDialog(
        _In_ HRESULT hr);

    /* Events */
    void _FireFolderChanging(
        _In_ IShellItem *psi,
        _Out_ BOOL *pfCancel);
    void _FireFolderChange();
    void _FireSelectionChange();
    void _FireTypeChange();
    FDE_OVERWRITE_RESPONSE _FireOverwrite(
        _In_ IShellItem *psi);
    void _FireItemSelected(
        _In_ DWORD dwIdCtl,
        _In_ DWORD dwIdItem);
    void _FireButtonClicked(
        _In_ DWORD dwIdCtl);
    void _FireCheckButtonToggled(
        _In_ DWORD dwIdCtl,
        _In_ BOOL fChecked);
    void _FireControlActivating(
        _In_ DWORD dwIdCtl);

    LONG _cRef;
    BOOL _fSave;
    BOOL _fShowing;
    FILEOPENDIALOGOPTIONS _fos;

    /* Data set by the application */
    COMDLG_FILTERSPEC *_rgSpec;
    UINT _cSpec;
    UINT _iFileType;
    PWSTR _pszCustomSpec;
    PWSTR _pszTitle;
    PWSTR _pszOkLabel;
    PWSTR _pszCancelLabel;
    PWSTR _pszFileNameLabel;
    PWSTR _pszDefExt;
    PWSTR _pszFileName;
    PWSTR _pszCurrentExt;
    PIDLIST_ABSOLUTE _pidlSetFolder;
    PIDLIST_ABSOLUTE _pidlDefaultFolder;
    PIDLIST_ABSOLUTE _pidlNavRoot;
    IShellItem *_psiSaveAs;
    IPropertyStore *_pps;
    IPropertyDescriptionList *_ppdl;
    BOOL _fAppendDefaultProps;
    IShellItemFilter *_pFilter;
    IUnknown *_punkSite;
    GUID _guidClient;
    BOOL _fHasClientGuid;
    IFileDialogEvents **_rgEvents;
    UINT _cEvents;
    IShellItemArray *_psiaResults;
    ADDED_PLACE *_rgPlaces;
    UINT _cPlaces;
    PIDLIST_ABSOLUTE *_rgTreeRoots;
    UINT _cTreeRoots;
    HRESULT _hrClose;
    WCHAR _szPersistName[MAX_PATH];

    /* Custom controls */
    PCUSTOM_CONTROL _rgControls;
    UINT _cControls;
    UINT _cControlsMax;
    DWORD _dwOpenGroup;
    BOOL _fInGroup;
    DWORD _dwOpenDropDown;
    DWORD _dwDropDownChoice;
    BOOL _fDropDownChosen;
    WORD _wNextCtrlId;

    /* Window state */
    HWND _hwnd;
    HWND _hwndOwner;
    HWND _hwndNameLabel;
    HWND _hwndName;
    HWND _hwndNameEdit;
    HWND _hwndTypeLabel;
    HWND _hwndType;
    HWND _hwndOk;
    HWND _hwndCancel;
    HWND _hwndToggle;
    HWND _hwndGrip;
    HWND _hwndCmdBar;
    HWND _hwndViewBar;
    HWND _hwndFallbackNav;
    HWND _hwndAddress;
    HWND _hwndTree;
    HWND _hwndNavBar;
    HWND _hwndTooltip;
    HFONT _hfont;
    HHOOK _hhook;
    UINT _dpi;
    int _cyNavBar;
    int _cxNavPane;
    int _cyMiniHeight;
    BOOL _fMini;
    BOOL _fNoMiniMode;
    BOOL _fShowType;
    BOOL _fUseWorkingDir;
    BOOL _fSplitterDrag;
    BOOL _fNameDirty;
    BOOL _fNameFromSelection;
    BOOL _fNameFromFolder;      /* A folder picker's name box holds the shown folder's name */
    BOOL _fInitialNavDone;
    UINT _iStartCandidate;
    SIZE _sizeMin;
    RECT _rcBrowser;
    HBRUSH _hbrDarkField;
    BOOL _fDarkControls;
    BOOL _fOrbit;

    /* Shell objects */
    IExplorerBrowser *_peb;
    DWORD _dwEbCookie;
    IShellView *_psv;
    IDockingWindow *_pdwNavBar;
    IShellNavigationBand *_pnbNavBar;
    INameSpaceTreeControl *_pnstc;
    DWORD _dwTreeCookie;
    BOOL _fSyncingTree;
    IAutoComplete2 *_pac;
    IUnknown *_punkACList;
    PIDLIST_ABSOLUTE _pidlCurrent;
    PIDLIST_ABSOLUTE _pidlPending;
    HISTORY_ENTRY *_rgHistory;
    UINT _cHistory;
    UINT _iHistory;
    BOOL _fTraveling;
    UINT _iTravelTarget;
    IShellFolder *_psfCurrent;
    PWSTR _pszSearch;
    PWSTR _pszNewFolder;
    UINT _cNewFolderTries;
};

HRESULT
WINAPI
CreateFileOpenSave(
    _In_ BOOL fSave,
    _Outptr_ CFileOpenSave **ppfos);

/* Small helpers shared by the item dialog sources */

HRESULT
WINAPI
ItemDlg_SetString(
    _Inout_ PWSTR *ppszDest,
    _In_opt_ PCWSTR pszSrc);

template <class T>
inline void
ItemDlg_Release(
    _Inout_ T **ppunk)
{
    if (*ppunk)
    {
        (*ppunk)->Release();
        *ppunk = NULL;
    }
}

template <class T>
inline void
ItemDlg_Assign(
    _Inout_ T **ppunkDest,
    _In_opt_ T *punkSrc)
{
    if (punkSrc)
        punkSrc->AddRef();
    if (*ppunkDest)
        (*ppunkDest)->Release();
    *ppunkDest = punkSrc;
}

PWSTR
WINAPI
ItemDlg_LoadString(
    _In_ UINT ids);

HRESULT
__cdecl
ItemDlg_FormatString(
    _In_ UINT ids,
    _Outptr_ PWSTR *ppsz,
    ...);
