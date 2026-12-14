/*
 * PROJECT:     shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Back and forward navigation history of a shell browser
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <perhist.h>
#include <tlogstg.h>
#include <hlink.h>

EXTERN_C const CLSID CLSID_ShellTravelLog;

struct DECLSPEC_UUID("7EBFDD87-AD18-11D3-A4C5-00C04F72D6B8") DECLSPEC_NOVTABLE
ITravelLogEntry : public IUnknown
{
    STDMETHOD(GetTitle)(
        _Outptr_ LPWSTR *ppszTitle) PURE;
    STDMETHOD(GetURL)(
        _Outptr_ LPWSTR *ppszURL) PURE;
};

struct DECLSPEC_UUID("7EBFDD85-AD18-11D3-A4C5-00C04F72D6B8") DECLSPEC_NOVTABLE
IEnumTravelLogEntry : public IUnknown
{
    STDMETHOD(Next)(
        _In_ ULONG cElt,
        _Out_writes_to_(cElt, *pcEltFetched) ITravelLogEntry **rgElt,
        _Out_opt_ ULONG *pcEltFetched) PURE;
    STDMETHOD(Skip)(
        _In_ ULONG cElt) PURE;
    STDMETHOD(Reset)() PURE;
    STDMETHOD(Clone)(
        _Outptr_ IEnumTravelLogEntry **ppEnum) PURE;
};

struct DECLSPEC_UUID("DB126A9B-7868-43A3-82E7-5364A3A1A541") DECLSPEC_NOVTABLE
IShellTravelLogUI : public IUnknown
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

struct DECLSPEC_UUID("0AD364CE-ADCB-11D3-8269-00805FC732C0") DECLSPEC_NOVTABLE
ITravelLogClientWrapper : public IUnknown
{
    STDMETHOD(GetDummyWindowData)(
        _In_ PCWSTR pszUrl,
        _In_ PCWSTR pszTitle,
        _In_ IStream *pStream,
        _Out_ WINDOWDATA *pWinData) PURE;
    STDMETHOD(FindWindowByIndex)(
        _In_ DWORD dwID,
        _In_opt_ GUID *pclsid,
        _COM_Outptr_ IUnknown **ppunk) PURE;
};

struct DECLSPEC_UUID("4F77BADD-A032-41C7-B32F-0B44570DF139") DECLSPEC_NOVTABLE
IPersistHistory2 : public IPersistHistory
{
    STDMETHOD(SaveHistoryEx)(
        _In_ IStream *pstm,
        _In_opt_ IBindCtx *pbc) PURE;
};

struct DECLSPEC_UUID("0A46D8E2-2072-4AED-8509-BADB844E51F6") DECLSPEC_NOVTABLE
ITravelLog2 : public IUnknown
{
    STDMETHOD(GetJourneyOffset)(
        _Out_ int *piOffset) PURE;
    STDMETHOD(ResetJourneyState)() PURE;
    STDMETHOD(FastBack)(
        _In_ IUnknown *punk) PURE;
    STDMETHOD(SetTypedNavigationPending)(
        _In_ BOOL fPending) PURE;
    STDMETHOD(GetFirstFastBackEntry)(
        _COM_Outptr_ ITravelEntry **ppte) PURE;
    STDMETHOD(PopulateTravelLogUI)(
        _In_ IUnknown *punk,
        _In_ IUnknown *punkUI,
        _In_ int idFirst,
        _In_ int idLast,
        _In_ UINT uFlags) PURE;
    STDMETHOD(UpdateEntry)(
        _In_ IUnknown *punk,
        _In_ BOOL fIsLocalAnchor,
        _In_ BOOL fUseViewClient) PURE;
};

struct DECLSPEC_UUID("3050F679-98B5-11CF-BB82-00AA00BDCE0B") DECLSPEC_NOVTABLE
ITravelLogEx : public IUnknown
{
    STDMETHOD(FindTravelEntryWithUrl)(
        _In_ IUnknown *punk,
        _In_ UINT uiCP,
        _In_ LPWSTR pszUrl,
        _COM_Outptr_ ITravelEntry **ppte) PURE;
    STDMETHOD(TravelToUrl)(
        _In_ IUnknown *punk,
        _In_ UINT uiCP,
        _In_ LPWSTR pszUrl) PURE;
    STDMETHOD(DeleteIndexEntry)(
        _In_ IUnknown *punk,
        _In_ int iOffset) PURE;
    STDMETHOD(DeleteUrlEntry)(
        _In_ IUnknown *punk,
        _In_ UINT uiCP,
        _In_ LPWSTR pszUrl) PURE;
    STDMETHOD(CountEntryNodes)(
        _In_ IUnknown *punk,
        _In_ UINT uFlags,
        _Out_ UINT *pcEntries) PURE;
    STDMETHOD(CreateEnumEntry)(
        _In_ IUnknown *punk,
        _COM_Outptr_ IEnumTravelLogEntry **ppEnum,
        _In_ UINT uFlags) PURE;
    STDMETHOD(DeleteEntry)(
        _In_ IUnknown *punk,
        _In_ ITravelLogEntry *ptle) PURE;
    STDMETHOD(InsertEntry)(
        _In_ IUnknown *punkBrowser,
        _In_opt_ ITravelLogEntry *ptleRelativeTo,
        _In_ BOOL fPrepend,
        _In_ IUnknown *punkClient,
        _Outptr_opt_ ITravelLogEntry **pptle) PURE;
    STDMETHOD(TravelToEntry)(
        _In_ IUnknown *punk,
        _In_ ITravelLogEntry *ptle) PURE;
};

static const IID IID_ITravelLogEntry = __uuidof(ITravelLogEntry);
static const IID IID_IEnumTravelLogEntry = __uuidof(IEnumTravelLogEntry);
static const IID IID_IShellTravelLogUI = __uuidof(IShellTravelLogUI);
static const IID IID_ITravelLogClientWrapper = __uuidof(ITravelLogClientWrapper);
static const IID IID_IPersistHistory2 = __uuidof(IPersistHistory2);
static const IID IID_ITravelLog2 = __uuidof(ITravelLog2);
static const IID IID_ITravelLogEx = __uuidof(ITravelLogEx);

/* One node of the history list; each node owns a reference on the node after it */
class CShellTravelEntry :
    public ITravelEntry,
    public ITravelLogEntry,
    public IPropertyBag
{
public:
    CShellTravelEntry(
        _In_ BOOL fIsLocalAnchor);

    /* IUnknown */
    STDMETHODIMP QueryInterface(REFIID riid, void **ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    /* ITravelEntry */
    STDMETHODIMP Invoke(IUnknown *punk) override;
    STDMETHODIMP Update(IUnknown *punk, BOOL fIsLocalAnchor) override;
    STDMETHODIMP GetPidl(PIDLIST_ABSOLUTE *ppidl) override;

    /* ITravelLogEntry */
    STDMETHODIMP GetTitle(LPWSTR *ppszTitle) override;
    STDMETHODIMP GetURL(LPWSTR *ppszURL) override;

    /* IPropertyBag */
    STDMETHODIMP Read(LPCOLESTR pszPropName, VARIANT *pVar, IErrorLog *pErrorLog) override;
    STDMETHODIMP Write(LPCOLESTR pszPropName, VARIANT *pVar) override;

    HRESULT UpdateFrom(
        _In_ IUnknown *punk,
        _In_ BOOL fIsLocalAnchor,
        _In_ BOOL fUseViewClient);
    HRESULT UpdateExternal(
        _In_ IUnknown *punk,
        _In_ IUnknown *punkHLBrowseContext);
    BOOL CanInvoke(
        _In_ IUnknown *punk,
        _In_ BOOL fAllowLocal);
    HRESULT GetDisplayName(
        _Out_writes_(cchName) PWSTR pszName,
        _In_ UINT cchName);
    HRESULT Duplicate(
        _Outptr_ CShellTravelEntry **ppte);
    UINT GetSize();
    UINT GetChainSize();
    VOID LinkNext(
        _In_opt_ CShellTravelEntry *pte);
    VOID LinkPrev(
        _In_opt_ CShellTravelEntry *pte);
    VOID Unlink();

    CShellTravelEntry *m_pPrev;
    CShellTravelEntry *m_pNext;
    UINT m_uKind;
    DWORD m_dwFlags;

private:
    ~CShellTravelEntry();

    VOID Clear();
    HRESULT GetBrowser(
        _In_ IUnknown *punk,
        _Outptr_ IUnknown **ppunk);
    HRESULT ReadClientData(
        _In_ IUnknown *punk,
        _In_ BOOL fUseViewClient,
        _Outptr_result_maybenull_ IStream **ppstm);
    HRESULT SaveHistory(
        _In_ IPersistHistory *pph,
        _In_ BOOL fIsLocalAnchor,
        _Outptr_ IStream **ppstm);
    HRESULT KeepStream(
        _In_ IStream *pstm);
    HRESULT InvokeExternal(
        _In_ IUnknown *punk);

    LONG m_cRef;
    CLSID *m_pclsidView;
    BOOL m_fPersisted;
    PIDLIST_ABSOLUTE m_pidl;
    HGLOBAL m_hHistory;
    DWORD m_dwWindowID;
    DWORD m_dwCookie;
    PWSTR m_pszTitle;
    PWSTR m_pszUrlLocation;
    IPropertyBag *m_pBag;
    IHlink *m_pHlink;
    IHlinkBrowseContext *m_pHlinkContext;
};

class CShellTravelLog :
    public CComCoClass<CShellTravelLog, &CLSID_ShellTravelLog>,
    public CComObjectRootEx<CComMultiThreadModelNoCS>,
    public ITravelLog,
    public ITravelLogEx,
    public ITravelLog2
{
public:
    CShellTravelLog();
    ~CShellTravelLog();

    /* ITravelLog */
    STDMETHODIMP AddEntry(IUnknown *punk, BOOL fIsLocalAnchor) override;
    STDMETHODIMP UpdateEntry(IUnknown *punk, BOOL fIsLocalAnchor) override;
    STDMETHODIMP UpdateExternal(IUnknown *punk, IUnknown *punkHLBrowseContext) override;
    STDMETHODIMP Travel(IUnknown *punk, int iOffset) override;
    STDMETHODIMP GetTravelEntry(IUnknown *punk, int iOffset, ITravelEntry **ppte) override;
    STDMETHODIMP FindTravelEntry(IUnknown *punk, PCIDLIST_ABSOLUTE pidl, ITravelEntry **ppte) override;
    STDMETHODIMP GetToolTipText(IUnknown *punk, int iOffset, int idsTemplate, LPWSTR pwzText,
                                DWORD cchText) override;
    STDMETHODIMP InsertMenuEntries(IUnknown *punk, HMENU hmenu, int nPos, int idFirst, int idLast,
                                   DWORD dwFlags) override;
    STDMETHODIMP Clone(ITravelLog **pptl) override;
    STDMETHODIMP_(DWORD) CountEntries(IUnknown *punk) override;
    STDMETHODIMP Revert() override;

    /* ITravelLogEx */
    STDMETHODIMP FindTravelEntryWithUrl(IUnknown *punk, UINT uiCP, LPWSTR pszUrl,
                                        ITravelEntry **ppte) override;
    STDMETHODIMP TravelToUrl(IUnknown *punk, UINT uiCP, LPWSTR pszUrl) override;
    STDMETHODIMP DeleteIndexEntry(IUnknown *punk, int iOffset) override;
    STDMETHODIMP DeleteUrlEntry(IUnknown *punk, UINT uiCP, LPWSTR pszUrl) override;
    STDMETHODIMP CountEntryNodes(IUnknown *punk, UINT uFlags, UINT *pcEntries) override;
    STDMETHODIMP CreateEnumEntry(IUnknown *punk, IEnumTravelLogEntry **ppEnum, UINT uFlags) override;
    STDMETHODIMP DeleteEntry(IUnknown *punk, ITravelLogEntry *ptle) override;
    STDMETHODIMP InsertEntry(IUnknown *punkBrowser, ITravelLogEntry *ptleRelativeTo, BOOL fPrepend,
                             IUnknown *punkClient, ITravelLogEntry **pptle) override;
    STDMETHODIMP TravelToEntry(IUnknown *punk, ITravelLogEntry *ptle) override;

    /* ITravelLog2 */
    STDMETHODIMP GetJourneyOffset(int *piOffset) override;
    STDMETHODIMP ResetJourneyState() override;
    STDMETHODIMP FastBack(IUnknown *punk) override;
    STDMETHODIMP SetTypedNavigationPending(BOOL fPending) override;
    STDMETHODIMP GetFirstFastBackEntry(ITravelEntry **ppte) override;
    STDMETHODIMP PopulateTravelLogUI(IUnknown *punk, IUnknown *punkUI, int idFirst, int idLast,
                                     UINT uFlags) override;
    STDMETHODIMP UpdateEntry(IUnknown *punk, BOOL fIsLocalAnchor, BOOL fUseViewClient) override;

    DECLARE_REGISTRY_RESOURCEID(IDR_SHELLTRAVELLOG)
    DECLARE_NOT_AGGREGATABLE(CShellTravelLog)

    BEGIN_COM_MAP(CShellTravelLog)
        COM_INTERFACE_ENTRY_IID(IID_ITravelLog, ITravelLog)
        COM_INTERFACE_ENTRY_IID(IID_ITravelLogEx, ITravelLogEx)
        COM_INTERFACE_ENTRY_IID(IID_ITravelLog2, ITravelLog2)
    END_COM_MAP()

private:
    HRESULT EntryAt(
        _In_ IUnknown *punk,
        _In_ int iOffset,
        _Outptr_ CShellTravelEntry **ppte);
    HRESULT EntryForPidl(
        _In_ IUnknown *punk,
        _In_ PCIDLIST_ABSOLUTE pidl,
        _Outptr_ CShellTravelEntry **ppte);
    HRESULT EntryForObject(
        _In_ IUnknown *punk,
        _In_opt_ IUnknown *punkEntry,
        _Outptr_ CShellTravelEntry **ppte);
    HRESULT GoToEntry(
        _In_ IUnknown *punk,
        _In_ CShellTravelEntry *pte);
    VOID DropEntry(
        _In_ IUnknown *punk,
        _In_ CShellTravelEntry *pte);
    VOID Trim();
    HRESULT FillUI(
        _In_ IUnknown *punk,
        _In_opt_ HMENU hmenu,
        _In_opt_ IShellTravelLogUI *pui,
        _In_ int nPos,
        _In_ int idFirst,
        _In_ int idLast,
        _In_ DWORD dwFlags);
    HRESULT AddUIItem(
        _In_opt_ HMENU hmenu,
        _In_opt_ IShellTravelLogUI *pui,
        _In_ int nPos,
        _In_ int nID,
        _In_ PCWSTR pszText,
        _In_ DWORD dwItemFlags);
    HRESULT FindFastBack(
        _Outptr_ CShellTravelEntry **ppte);

    UINT m_cbMax;
    UINT m_cbTotal;
    CShellTravelEntry *m_pCurrent;
    CShellTravelEntry *m_pRevert;
    CShellTravelEntry *m_pFirst;
    int m_iJourney;
    BOOL m_fTypedPending;
};
