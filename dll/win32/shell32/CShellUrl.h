/*
 * PROJECT:     shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Address bar text and ID list parsing and execution
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

EXTERN_C const CLSID CLSID_ShellUrl;

struct IShellTravelLogUI;
struct IItemStore;

/* Navigation target of the folder window bands; only the navigate slots are called here */
struct DECLSPEC_UUID("2CE15729-376F-4372-AD30-4148A6326EE8") DECLSPEC_NOVTABLE
IShellNavigationTarget : public IUnknown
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
        _COM_Outptr_ IItemStore **ppis) PURE;
    STDMETHOD(GetViewFilters)(
        _COM_Outptr_ IViewFilters **ppvf) PURE;
    STDMETHOD(GetNavItemTitle)(
        _In_ int nItemID,
        _Out_writes_(cchTitle) PWSTR pszTitle,
        _In_ UINT cchTitle) PURE;
    STDMETHOD(RestoreFrame)() PURE;
};

struct DECLSPEC_UUID("88DF9332-6ADB-4604-8218-508673EF7F8A") DECLSPEC_NOVTABLE
IShellUrl : public IUnknown
{
    STDMETHOD(ParseFromOutsideSource)(
        _In_ PCWSTR pszUrl,
        _In_ DWORD dwParseFlags) PURE;
    STDMETHOD(GetUrl)(
        _Out_writes_opt_(cchUrl) PWSTR pszUrl,
        _In_ UINT cchUrl) PURE;
    STDMETHOD(SetUrl)(
        _In_ PCWSTR pszUrl,
        _In_ UINT uUrlType) PURE;
    STDMETHOD(GetDisplayName)(
        _Out_writes_opt_(cchName) PWSTR pszName,
        _In_ UINT cchName) PURE;
    STDMETHOD(GetPidl)(
        _Outptr_opt_ PIDLIST_ABSOLUTE *ppidl) PURE;
    STDMETHOD(SetPidl)(
        _In_opt_ PCIDLIST_ABSOLUTE pidl) PURE;
    STDMETHOD(SetPidlAndArgs)(
        _In_opt_ PCIDLIST_ABSOLUTE pidl,
        _In_opt_ PCWSTR pszArgs) PURE;
    STDMETHOD_(PWSTR, GetArgs)() PURE;
    STDMETHOD(AddPath)(
        _In_ PCIDLIST_ABSOLUTE pidl) PURE;
    STDMETHOD_(void, SetCancelObject)(
        _In_opt_ ICancelMethodCalls *pcmc) PURE;
    STDMETHOD(StartAsyncPathParse)(
        _In_ HWND hwnd,
        _In_ PCWSTR pszUrl,
        _In_ DWORD dwParseFlags,
        _In_opt_ ICancelMethodCalls *pcmc) PURE;
    STDMETHOD(GetParseResult)() PURE;
    STDMETHOD(SetRequestID)(
        _In_ int iRequestID) PURE;
    STDMETHOD(GetRequestID)(
        _Out_ int *piRequestID) PURE;
    STDMETHOD(SetNavFlags)(
        _In_ BOOL fNewTab,
        _In_ BOOL fBackgroundTab) PURE;
    STDMETHOD(GetNavFlags)(
        _Out_ DWORD *pdwNavFlags) PURE;
    STDMETHOD(Execute)(
        _In_ IShellNavigationTarget *pnt,
        _Out_opt_ BOOL *pfDidShellExec,
        _In_ DWORD dwExecFlags) PURE;
    STDMETHOD(SetCurrentWorkingDir)(
        _In_opt_ PCIDLIST_ABSOLUTE pidl) PURE;
    STDMETHOD_(void, SetMessageBoxParent)(
        _In_opt_ HWND hwnd) PURE;
    STDMETHOD(GetPidlNoGenerate)(
        _Outptr_ PIDLIST_ABSOLUTE *ppidl) PURE;
    STDMETHOD_(DWORD, GetStandardParsingFlags)(
        _In_ BOOL fConnectedToBrowser) PURE;
};

static const IID IID_IShellUrl = __uuidof(IShellUrl);

class CShellUrl :
    public CComCoClass<CShellUrl, &CLSID_ShellUrl>,
    public CComObjectRootEx<CComMultiThreadModelNoCS>,
    public IShellUrl
{
public:
    CShellUrl();
    virtual ~CShellUrl();

    // *** IShellUrl methods ***
    STDMETHODIMP ParseFromOutsideSource(PCWSTR pszUrl, DWORD dwParseFlags) override;
    STDMETHODIMP GetUrl(PWSTR pszUrl, UINT cchUrl) override;
    STDMETHODIMP SetUrl(PCWSTR pszUrl, UINT uUrlType) override;
    STDMETHODIMP GetDisplayName(PWSTR pszName, UINT cchName) override;
    STDMETHODIMP GetPidl(PIDLIST_ABSOLUTE *ppidl) override;
    STDMETHODIMP SetPidl(PCIDLIST_ABSOLUTE pidl) override;
    STDMETHODIMP SetPidlAndArgs(PCIDLIST_ABSOLUTE pidl, PCWSTR pszArgs) override;
    STDMETHODIMP_(PWSTR) GetArgs() override;
    STDMETHODIMP AddPath(PCIDLIST_ABSOLUTE pidl) override;
    STDMETHODIMP_(void) SetCancelObject(ICancelMethodCalls *pcmc) override;
    STDMETHODIMP StartAsyncPathParse(HWND hwnd, PCWSTR pszUrl, DWORD dwParseFlags,
                                     ICancelMethodCalls *pcmc) override;
    STDMETHODIMP GetParseResult() override;
    STDMETHODIMP SetRequestID(int iRequestID) override;
    STDMETHODIMP GetRequestID(int *piRequestID) override;
    STDMETHODIMP SetNavFlags(BOOL fNewTab, BOOL fBackgroundTab) override;
    STDMETHODIMP GetNavFlags(DWORD *pdwNavFlags) override;
    STDMETHODIMP Execute(IShellNavigationTarget *pnt, BOOL *pfDidShellExec,
                         DWORD dwExecFlags) override;
    STDMETHODIMP SetCurrentWorkingDir(PCIDLIST_ABSOLUTE pidl) override;
    STDMETHODIMP_(void) SetMessageBoxParent(HWND hwnd) override;
    STDMETHODIMP GetPidlNoGenerate(PIDLIST_ABSOLUTE *ppidl) override;
    STDMETHODIMP_(DWORD) GetStandardParsingFlags(BOOL fConnectedToBrowser) override;

    DECLARE_REGISTRY_RESOURCEID(IDR_SHELLURL)
    DECLARE_NOT_AGGREGATABLE(CShellUrl)
    DECLARE_PROTECT_FINAL_CONSTRUCT()

    BEGIN_COM_MAP(CShellUrl)
        COM_INTERFACE_ENTRY_IID(IID_IShellUrl, IShellUrl)
    END_COM_MAP()

private:
    VOID Reset();
    HRESULT CopyFrom(
        _In_ const CShellUrl *pOther);
    HRESULT CheckCancel();
    HRESULT StoreUrl(
        _In_opt_ PCWSTR pszUrl,
        _In_ UINT uUrlType);
    HRESULT StorePidl(
        _In_opt_ PCIDLIST_ABSOLUTE pidl);
    HRESULT BuildUrl(
        _In_ PCIDLIST_ABSOLUTE pidl);
    HRESULT ParseNameToPidl(
        _In_ PCWSTR pszName);
    HRESULT ParseDrive(
        _In_ PCWSTR pszText);
    HRESULT ParseUnder(
        _In_ PCIDLIST_ABSOLUTE pidlBase,
        _In_ PCWSTR pszText,
        _In_ BOOL fAllowParent);
    HRESULT ParseSegments(
        _In_ PCIDLIST_ABSOLUTE pidlBase,
        _In_ PCWSTR pszText);
    HRESULT ParseDriveRoot(
        _In_ PCWSTR pszText);
    HRESULT ParseSearchPath(
        _In_ PCWSTR pszText);
    HRESULT ParseProgram(
        _In_ PCWSTR pszText);
    HRESULT ParseAsUrl(
        _In_ PCWSTR pszText,
        _In_ BOOL fPreferFolders);
    HRESULT ShellExec(_In_ DWORD dwSeeMask);
    VOID ReportNotFound(
        _In_ PCWSTR pszText);

    static DWORD WINAPI AsyncParseProc(
        _In_ PVOID pData);

    PWSTR m_pszUrl;
    PWSTR m_pszDisplayName;
    PWSTR m_pszArgs;
    PIDLIST_ABSOLUTE m_pidl;
    UINT m_uUrlType;            /* 1 a shell name, 2 a qualified URL */
    DWORD m_dwParseFlags;
    ICancelMethodCalls *m_pcmc;
    PIDLIST_ABSOLUTE m_pidlWorkingDir;
    HDPA m_hdpaPath;            /* Folders searched for relative names */
    HWND m_hwndMessageParent;
    HRESULT m_hrParse;
    int m_iRequestID;
    DWORD m_dwNavFlags;
};
