/*
 * PROJECT:     shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Back and forward navigation history of a shell browser
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"
#include <exdisp.h>

WINE_DEFAULT_DEBUG_CHANNEL(shell);

EXTERN_C const CLSID CLSID_ShellTravelLog =
    { 0xd58960ba, 0x2ef3, 0x4910, { 0x9e, 0x34, 0xc9, 0x11, 0xb1, 0x71, 0x01, 0x80 } };

EXTERN_C const IID IID_IHTMLWindow2;

/* Entry kinds */
#define TRAVEL_KIND_BROWSER     1   /* Saved through IPersistHistory::SaveHistory */
#define TRAVEL_KIND_LOCAL       2   /* Position inside the same document */
#define TRAVEL_KIND_EXTERNAL    3   /* Hyperlink navigation owned by a browse context */
#define TRAVEL_KIND_VIEW        4   /* Saved through the view's travel log client */

/* Entry flags */
#define TRAVEL_FLAG_TYPED       0x00000001
#define TRAVEL_FLAG_BRANCHED    0x00000002
#define TRAVEL_FLAG_SEARCH      0x00000004
#define TRAVEL_FLAG_FASTBACK    0x40000000

/* Items handed to IShellTravelLogUI::AddTravelLogItem */
#define TRAVEL_ITEM_CURRENT     0x00000001
#define TRAVEL_ITEM_BACK        0x00000002
#define TRAVEL_ITEM_FORE        0x00000004

/* GetTravelEntry offset that asks for the previous entry only if it is external */
#define TRAVEL_OFFSET_BACK_EXTERNAL ((int)0x80000001)

#define TRAVEL_ENTRY_OVERHEAD   80
#define TRAVEL_MENU_TEXT_MAX    40
#define TRAVEL_DEFAULT_MAX_SIZE 0x100000

static const WCHAR c_szTravelLogKey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\TravelLog";
static const WCHAR c_szInternalNavigation[] = L"Internal Navigation";

static
HGLOBAL
TravelCopyGlobal(
    _In_opt_ HGLOBAL hSource)
{
    SIZE_T cb;
    HGLOBAL hCopy;
    PVOID pvSource;
    PVOID pvCopy;

    if (!hSource)
        return NULL;

    cb = GlobalSize(hSource);
    hCopy = GlobalAlloc(GMEM_MOVEABLE, cb);
    if (!hCopy)
        return NULL;

    pvSource = GlobalLock(hSource);
    pvCopy = GlobalLock(hCopy);
    if (pvSource && pvCopy)
        CopyMemory(pvCopy, pvSource, cb);
    if (pvCopy)
        GlobalUnlock(hCopy);
    if (pvSource)
        GlobalUnlock(hSource);

    if (!pvSource || !pvCopy)
    {
        GlobalFree(hCopy);
        return NULL;
    }
    return hCopy;
}

static
BOOL
TravelIsScriptUrl(
    _In_ PCWSTR pszUrl)
{
    PARSEDURLW pu = { sizeof(pu) };

    if (FAILED(ParseURLW(pszUrl, &pu)))
        return FALSE;
    return pu.nScheme == URL_SCHEME_JAVASCRIPT || pu.nScheme == URL_SCHEME_VBSCRIPT ||
           pu.nScheme == URL_SCHEME_ABOUT;
}

/* A URL whose part before the query string is a registered search provider */
static
BOOL
TravelIsSearchUrl(
    _In_ PCWSTR pszUrl)
{
    WCHAR szBase[INTERNET_MAX_URL_LENGTH];
    PCWSTR pszQuery = StrChrW(pszUrl, L'?');
    SIZE_T cch = pszQuery ? (SIZE_T)(pszQuery - pszUrl) : wcslen(pszUrl);
    DWORD dwValue;
    DWORD cbValue = sizeof(dwValue);

    if (FAILED(StringCchCopyNW(szBase, _countof(szBase), pszUrl, cch)))
        return FALSE;

    return SHGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Internet Explorer\\SearchProviders\\",
                       szBase, NULL, &dwValue, &cbValue) == ERROR_SUCCESS;
}

static
HRESULT
TravelInternalBindCtx(
    _Outptr_ IBindCtx **ppbc)
{
    return BindCtx_RegisterObjectParam(NULL, (LPOLESTR)c_szInternalNavigation, NULL, ppbc);
}

static
VOID
TravelItemName(
    _In_ PCIDLIST_ABSOLUTE pidl,
    _Out_writes_(cchName) PWSTR pszName,
    _In_ UINT cchName)
{
    WCHAR szUrl[INTERNET_MAX_URL_LENGTH];
    DWORD cchUrl;

    pszName[0] = UNICODE_NULL;
    SHGetNameAndFlagsW(pidl, SHGDN_INFOLDER, pszName, cchName, NULL);
    if (pszName[0])
        return;

    if (SUCCEEDED(SHGetNameAndFlagsW(pidl, SHGDN_FORPARSING, szUrl, _countof(szUrl), NULL)) &&
        PathIsURLW(szUrl))
    {
        cchUrl = cchName;
        if (FAILED(UrlUnescapeW(szUrl, pszName, &cchUrl, 0)))
            StringCchCopyW(pszName, cchName, szUrl);
    }
}

/* Menu text needs every ampersand doubled so none of them turn into an accelerator */
static
PWSTR
TravelEscapeAmpersands(
    _In_ PCWSTR pszText)
{
    SIZE_T cchText = wcslen(pszText);
    PWSTR pszOut = (PWSTR)LocalAlloc(LMEM_FIXED, (cchText * 2 + 1) * sizeof(WCHAR));
    PWSTR psz;

    if (!pszOut)
        return NULL;

    for (psz = pszOut; *pszText; pszText++)
    {
        if (*pszText == L'&')
            *psz++ = L'&';
        *psz++ = *pszText;
    }
    *psz = UNICODE_NULL;
    return pszOut;
}

static
BOOL
TravelIsSameObject(
    _In_opt_ IUnknown *punk1,
    _In_opt_ IUnknown *punk2)
{
    CComPtr<IUnknown> punkId1;
    CComPtr<IUnknown> punkId2;

    if (!punk1 || !punk2)
        return FALSE;
    if (punk1 == punk2)
        return TRUE;

    punk1->QueryInterface(IID_PPV_ARG(IUnknown, &punkId1));
    punk2->QueryInterface(IID_PPV_ARG(IUnknown, &punkId2));
    return punkId1 && punkId1 == punkId2;
}

static
VOID
TravelNotifyBrowser(
    _In_ IUnknown *punk)
{
    CComPtr<IShellBrowserService> psbs;

    if (SUCCEEDED(punk->QueryInterface(IID_PPV_ARG(IShellBrowserService, &psbs))))
        psbs->UpdateBackForwardState();
}

/* CShellTravelEntry */

CShellTravelEntry::CShellTravelEntry(
    _In_ BOOL fIsLocalAnchor) :
    m_pPrev(NULL),
    m_pNext(NULL),
    m_uKind(fIsLocalAnchor ? TRAVEL_KIND_LOCAL : 0),
    m_dwFlags(0),
    m_cRef(1),
    m_pclsidView(NULL),
    m_fPersisted(FALSE),
    m_pidl(NULL),
    m_hHistory(NULL),
    m_dwWindowID(0),
    m_dwCookie(0),
    m_pszTitle(NULL),
    m_pszUrlLocation(NULL),
    m_pBag(NULL),
    m_pHlink(NULL),
    m_pHlinkContext(NULL)
{
}

CShellTravelEntry::~CShellTravelEntry()
{
    Clear();
    if (m_pNext)
        m_pNext->Release();
    if (m_pBag)
        m_pBag->Release();
}

STDMETHODIMP
CShellTravelEntry::QueryInterface(
    _In_ REFIID riid,
    _COM_Outptr_ void **ppv)
{
    static const QITAB c_rgqit[] =
    {
        QITABENT(CShellTravelEntry, ITravelEntry),
        QITABENT(CShellTravelEntry, ITravelLogEntry),
        QITABENT(CShellTravelEntry, IPropertyBag),
        { NULL }
    };

    return QISearch(this, c_rgqit, riid, ppv);
}

STDMETHODIMP_(ULONG)
CShellTravelEntry::AddRef()
{
    return InterlockedIncrement(&m_cRef);
}

STDMETHODIMP_(ULONG)
CShellTravelEntry::Release()
{
    LONG cRef = InterlockedDecrement(&m_cRef);

    if (!cRef)
        delete this;
    return cRef;
}

VOID
CShellTravelEntry::Clear()
{
    ILFree(m_pidl);
    m_pidl = NULL;
    delete m_pclsidView;
    m_pclsidView = NULL;
    if (m_hHistory)
    {
        GlobalFree(m_hHistory);
        m_hHistory = NULL;
    }
    if (m_pHlink)
    {
        m_pHlink->Release();
        m_pHlink = NULL;
    }
    if (m_pHlinkContext)
    {
        m_pHlinkContext->Release();
        m_pHlinkContext = NULL;
    }
    m_dwWindowID = 0;
    m_uKind = 0;
    m_dwCookie = 0;
    LocalFree(m_pszTitle);
    m_pszTitle = NULL;
    LocalFree(m_pszUrlLocation);
    m_pszUrlLocation = NULL;
}

UINT
CShellTravelEntry::GetSize()
{
    UINT cb = TRAVEL_ENTRY_OVERHEAD;

    if (m_pidl)
        cb += ILGetSize(m_pidl);
    if (m_hHistory)
        cb += (UINT)GlobalSize(m_hHistory);
    if (m_pszTitle)
        cb += (UINT)LocalSize(m_pszTitle);
    if (m_pszUrlLocation)
        cb += (UINT)LocalSize(m_pszUrlLocation);
    return cb;
}

UINT
CShellTravelEntry::GetChainSize()
{
    UINT cb = 0;
    CShellTravelEntry *pte;

    for (pte = this; pte; pte = pte->m_pNext)
        cb += pte->GetSize();
    return cb;
}

VOID
CShellTravelEntry::LinkNext(
    _In_opt_ CShellTravelEntry *pte)
{
    if (m_pNext)
        m_pNext->Release();
    m_pNext = pte;
    if (pte)
        pte->m_pPrev = this;
}

VOID
CShellTravelEntry::LinkPrev(
    _In_opt_ CShellTravelEntry *pte)
{
    m_pPrev = pte;
    if (pte)
        pte->LinkNext(this);
}

/* The previous node's reference on this node is dropped, it takes over this node's reference on the next */
VOID
CShellTravelEntry::Unlink()
{
    if (m_pNext)
        m_pNext->m_pPrev = m_pPrev;
    if (m_pPrev)
        m_pPrev->m_pNext = m_pNext;
    m_pPrev = NULL;
    m_pNext = NULL;
    Release();
}

HRESULT
CShellTravelEntry::GetBrowser(
    _In_ IUnknown *punk,
    _Outptr_ IUnknown **ppunk)
{
    CComPtr<ITravelLogClientWrapper> pWrapper;
    HRESULT hr;

    *ppunk = NULL;
    hr = punk->QueryInterface(IID_PPV_ARG(ITravelLogClientWrapper, &pWrapper));
    if (FAILED(hr))
        return hr;
    return pWrapper->FindWindowByIndex(m_dwWindowID, m_pclsidView, ppunk);
}

BOOL
CShellTravelEntry::CanInvoke(
    _In_ IUnknown *punk,
    _In_ BOOL fAllowLocal)
{
    CComPtr<IUnknown> punkBrowser;

    if (m_uKind == TRAVEL_KIND_LOCAL && !fAllowLocal)
        return FALSE;
    return SUCCEEDED(GetBrowser(punk, &punkBrowser));
}

HRESULT
CShellTravelEntry::GetDisplayName(
    _Out_writes_(cchName) PWSTR pszName,
    _In_ UINT cchName)
{
    if (!pszName || !cchName)
        return E_INVALIDARG;

    pszName[0] = UNICODE_NULL;
    if (m_pszTitle && m_pszTitle[0])
        StringCchCopyW(pszName, cchName, m_pszTitle);
    else if (m_pidl)
        TravelItemName(m_pidl, pszName, cchName);

    return pszName[0] ? S_OK : E_FAIL;
}

/* Fills the location fields from the browser's ITravelLogClient, returns its saved state if any */
HRESULT
CShellTravelEntry::ReadClientData(
    _In_ IUnknown *punk,
    _In_ BOOL fUseViewClient,
    _Outptr_result_maybenull_ IStream **ppstm)
{
    CComPtr<ITravelLogClient> ptlc;
    WINDOWDATA wd = { 0 };
    WCHAR szName[INTERNET_MAX_URL_LENGTH];
    BOOL fScript;
    STATSTG stat;
    HGLOBAL hEmpty;
    HRESULT hr;

    *ppstm = NULL;
    hr = punk->QueryInterface(IID_PPV_ARG(ITravelLogClient, &ptlc));
    if (hr != S_OK)
        return hr;

    if (fUseViewClient)
    {
        CComPtr<IPersist> pPersist;
        CLSID clsid;

        hr = punk->QueryInterface(IID_PPV_ARG(IPersist, &pPersist));
        if (hr == S_OK)
            hr = pPersist->GetClassID(&clsid);
        if (hr != S_OK)
            return hr;

        m_pclsidView = new CLSID(clsid);
        if (!m_pclsidView)
            return E_OUTOFMEMORY;
    }

    hr = CreateStreamOnHGlobal(NULL, FALSE, ppstm);
    if (hr == S_OK)
        hr = ptlc->GetWindowData(*ppstm, &wd);

    if (hr == S_OK)
    {
        m_dwWindowID = wd.dwWindowID;
        ILFree(m_pidl);
        m_pidl = NULL;

        if (wd.pidl)
        {
            m_pidl = ILClone(wd.pidl);
            szName[0] = UNICODE_NULL;
            SHGetNameAndFlagsW(m_pidl, SHGDN_FORPARSING, szName, _countof(szName), NULL);
            fScript = TravelIsScriptUrl(szName);
        }
        else
        {
            hr = SHParseDisplayName(wd.lpszUrl, NULL, &m_pidl, 0, NULL);
            fScript = (hr == S_OK) && TravelIsScriptUrl(wd.lpszUrl);
        }

        if (hr == S_OK && fScript)
        {
            hr = INET_E_SECURITY_PROBLEM;
        }
        else if (hr == S_OK)
        {
            if (SUCCEEDED(SHGetNameAndFlagsW(m_pidl, SHGDN_FORPARSING, szName, _countof(szName), NULL)))
            {
                if (TravelIsSearchUrl(szName))
                    m_dwFlags |= TRAVEL_FLAG_SEARCH;
                else
                    m_dwFlags &= ~TRAVEL_FLAG_SEARCH;
            }

            LocalFree(m_pszUrlLocation);
            m_pszUrlLocation = NULL;
            if (wd.lpszUrlLocation && wd.lpszUrlLocation[0])
                m_pszUrlLocation = StrDupW(wd.lpszUrlLocation);

            LocalFree(m_pszTitle);
            m_pszTitle = NULL;
            if (wd.lpszTitle)
                m_pszTitle = StrDupW(wd.lpszTitle);
        }
    }

    ILFree(wd.pidl);
    CoTaskMemFree(wd.lpszUrl);
    CoTaskMemFree(wd.lpszUrlLocation);
    CoTaskMemFree(wd.lpszTitle);

    /* The client wrote nothing, so there is no saved state to keep */
    if (*ppstm && SUCCEEDED((*ppstm)->Stat(&stat, STATFLAG_NONAME)) && stat.cbSize.QuadPart == 0)
    {
        if (SUCCEEDED(GetHGlobalFromStream(*ppstm, &hEmpty)))
            GlobalFree(hEmpty);
        (*ppstm)->Release();
        *ppstm = NULL;
    }
    return hr;
}

HRESULT
CShellTravelEntry::SaveHistory(
    _In_ IPersistHistory *pph,
    _In_ BOOL fIsLocalAnchor,
    _Outptr_ IStream **ppstm)
{
    CComPtr<IStream> pstm;
    HRESULT hr;

    *ppstm = NULL;
    hr = CreateStreamOnHGlobal(NULL, FALSE, &pstm);
    if (FAILED(hr))
        return hr;

    if (fIsLocalAnchor)
    {
        CComPtr<IPersistHistory2> pph2;
        CComPtr<IBindCtx> pbc;

        hr = pph->QueryInterface(IID_PPV_ARG(IPersistHistory2, &pph2));
        if (SUCCEEDED(hr))
            hr = TravelInternalBindCtx(&pbc);
        if (SUCCEEDED(hr))
            hr = pph2->SaveHistoryEx(pstm, pbc);
    }
    else
    {
        hr = pph->SaveHistory(pstm);
    }

    if (SUCCEEDED(hr))
        *ppstm = pstm.Detach();
    return hr;
}

HRESULT
CShellTravelEntry::KeepStream(
    _In_ IStream *pstm)
{
    STATSTG stat;
    HGLOBAL hShrunk;
    HRESULT hr;

    m_hHistory = NULL;
    hr = GetHGlobalFromStream(pstm, &m_hHistory);
    if (SUCCEEDED(hr) && SUCCEEDED(pstm->Stat(&stat, STATFLAG_NONAME)))
    {
        hShrunk = GlobalReAlloc(m_hHistory, (SIZE_T)stat.cbSize.QuadPart, GMEM_MOVEABLE);
        if (hShrunk)
            m_hHistory = hShrunk;
    }
    return hr;
}

HRESULT
CShellTravelEntry::UpdateFrom(
    _In_ IUnknown *punk,
    _In_ BOOL fIsLocalAnchor,
    _In_ BOOL fUseViewClient)
{
    CComPtr<IPersistHistory> pph;
    CComPtr<IStream> pstm;
    HRESULT hr;

    if (m_uKind == TRAVEL_KIND_EXTERNAL)
        return S_OK;

    Clear();
    hr = ReadClientData(punk, fUseViewClient, &pstm);
    if (hr != S_OK)
    {
        if (FAILED(hr))
            Clear();
        return hr;
    }

    hr = punk->QueryInterface(IID_PPV_ARG(IPersistHistory, &pph));
    if (FAILED(hr))
    {
        Clear();
        return hr;
    }

    if (fIsLocalAnchor)
    {
        m_uKind = TRAVEL_KIND_LOCAL;
        pstm.Release();
        hr = SaveHistory(pph, TRUE, &pstm);
        if (SUCCEEDED(hr))
        {
            m_fPersisted = TRUE;
        }
        else
        {
            hr = pph->GetPositionCookie(&m_dwCookie);
            m_fPersisted = FALSE;
        }
    }
    else
    {
        m_uKind = fUseViewClient ? TRAVEL_KIND_VIEW : TRAVEL_KIND_BROWSER;
        if (!pstm)
            hr = SaveHistory(pph, FALSE, &pstm);
    }

    if (SUCCEEDED(hr) && pstm)
        hr = KeepStream(pstm);
    if (FAILED(hr))
        Clear();
    return hr;
}

HRESULT
CShellTravelEntry::UpdateExternal(
    _In_ IUnknown *punk,
    _In_ IUnknown *punkHLBrowseContext)
{
    CComPtr<IShellBrowserService> psbs;
    LPWSTR pszTarget;
    HRESULT hr = E_FAIL;

    Clear();
    punkHLBrowseContext->QueryInterface(IID_PPV_ARG(IHlinkBrowseContext, &m_pHlinkContext));
    m_uKind = TRAVEL_KIND_EXTERNAL;
    if (!m_pHlinkContext)
        return hr;

    m_pHlinkContext->GetHlink(HLID_PREVIOUS, &m_pHlink);
    punk->QueryInterface(IID_PPV_ARG(IShellBrowserService, &psbs));
    if (psbs && m_pHlink)
    {
        m_dwWindowID = psbs->GetBrowserIndex();
        hr = m_pHlink->GetStringReference(HLINKGETREF_ABSOLUTE, &pszTarget, NULL);
        if (SUCCEEDED(hr))
        {
            hr = SHParseDisplayName(pszTarget, NULL, &m_pidl, 0, NULL);
            CoTaskMemFree(pszTarget);
        }
    }
    return hr;
}

HRESULT
CShellTravelEntry::InvokeExternal(
    _In_ IUnknown *punk)
{
    HLBWINFO info = { sizeof(info) };
    WINDOWPLACEMENT wp = { sizeof(wp) };
    CComPtr<IWebBrowser2> pwb;
    CComPtr<IShellBrowserService> psbs;
    HWND hwnd = NULL;
    HRESULT hr = E_FAIL;

    IUnknown_GetWindow(punk, &hwnd);
    if (hwnd && GetWindowPlacement(hwnd, &wp))
    {
        info.grfHLBWIF = HLBWIF_HASFRAMEWNDINFO;
        info.rcFramePos = wp.rcNormalPosition;
        if (wp.showCmd == SW_SHOWMAXIMIZED)
            info.grfHLBWIF |= HLBWIF_FRAMEWNDMAXIMIZED;
    }

    if (m_pHlinkContext)
        m_pHlinkContext->SetBrowseWindowInfo(&info);
    if (m_pHlink)
        hr = m_pHlink->Navigate(HLNF_NAVIGATINGBACK, NULL, NULL, m_pHlinkContext);

    /* The other application now shows the page, so this window steps aside */
    if (SUCCEEDED(IUnknown_QueryService(punk, IID_IWebBrowserApp, IID_PPV_ARG(IWebBrowser2, &pwb))))
        pwb->put_Visible(VARIANT_FALSE);

    if (SUCCEEDED(punk->QueryInterface(IID_PPV_ARG(IShellBrowserService, &psbs))))
    {
        CComPtr<ITravelLog> ptl;
        CComPtr<ITravelLog2> ptl2;

        if (SUCCEEDED(psbs->GetTravelLog(&ptl)) &&
            SUCCEEDED(ptl->QueryInterface(IID_PPV_ARG(ITravelLog2, &ptl2))))
        {
            ptl2->UpdateEntry(punk, FALSE, FALSE);
        }
    }
    return hr;
}

STDMETHODIMP
CShellTravelEntry::Invoke(
    _In_ IUnknown *punk)
{
    CComPtr<IUnknown> punkBrowser;
    CComPtr<IPersistHistory> pph;
    HRESULT hr;

    if (m_uKind == TRAVEL_KIND_EXTERNAL)
        return InvokeExternal(punk);

    if (FAILED(GetBrowser(punk, &punkBrowser)))
    {
        hr = punk->QueryInterface(IID_IHTMLWindow2, (void **)&punkBrowser);
        if (FAILED(hr))
            return hr;
    }

    hr = punkBrowser->QueryInterface(IID_PPV_ARG(IPersistHistory, &pph));
    if (FAILED(hr))
        return hr;

    if (m_uKind == TRAVEL_KIND_LOCAL && !m_fPersisted)
    {
        CComPtr<ITravelLogClient> ptlc;

        /* Only the position was saved, so scroll back to it */
        if (FAILED(pph->QueryInterface(IID_PPV_ARG(ITravelLogClient, &ptlc))))
            return pph->SetPositionCookie(m_dwCookie);
        return ptlc->LoadHistoryPosition(m_pszUrlLocation, m_dwCookie);
    }

    CComPtr<IStream> pstm;
    CComPtr<IBindCtx> pbc;
    HGLOBAL hCopy = TravelCopyGlobal(m_hHistory);

    if (!hCopy)
        return E_OUTOFMEMORY;

    hr = CreateStreamOnHGlobal(hCopy, TRUE, &pstm);
    if (FAILED(hr))
    {
        GlobalFree(hCopy);
        return hr;
    }

    if (m_uKind == TRAVEL_KIND_LOCAL)
        hr = TravelInternalBindCtx(&pbc);
    if (SUCCEEDED(hr))
        hr = pph->LoadHistory(pstm, pbc);
    return hr;
}

STDMETHODIMP
CShellTravelEntry::Update(
    _In_ IUnknown *punk,
    _In_ BOOL fIsLocalAnchor)
{
    return UpdateFrom(punk, fIsLocalAnchor, FALSE);
}

STDMETHODIMP
CShellTravelEntry::GetPidl(
    _Outptr_ PIDLIST_ABSOLUTE *ppidl)
{
    if (!ppidl)
        return E_FAIL;
    return SHILClone(m_pidl, ppidl);
}

STDMETHODIMP
CShellTravelEntry::GetTitle(
    _Outptr_ LPWSTR *ppszTitle)
{
    WCHAR szTitle[128];
    HRESULT hr = GetDisplayName(szTitle, _countof(szTitle));

    if (SUCCEEDED(hr))
        hr = SHStrDupW(szTitle, ppszTitle);
    return hr;
}

STDMETHODIMP
CShellTravelEntry::GetURL(
    _Outptr_ LPWSTR *ppszURL)
{
    WCHAR szUrl[INTERNET_MAX_URL_LENGTH];
    HRESULT hr;

    if (!m_pidl)
        return E_FAIL;

    hr = SHGetNameAndFlagsW(m_pidl, SHGDN_FORPARSING, szUrl, _countof(szUrl), NULL);
    if (SUCCEEDED(hr))
        hr = SHStrDupW(szUrl, ppszURL);
    return hr;
}

STDMETHODIMP
CShellTravelEntry::Read(
    _In_ LPCOLESTR pszPropName,
    _Inout_ VARIANT *pVar,
    _In_opt_ IErrorLog *pErrorLog)
{
    if (!m_pBag)
        return E_INVALIDARG;
    return m_pBag->Read(pszPropName, pVar, pErrorLog);
}

STDMETHODIMP
CShellTravelEntry::Write(
    _In_ LPCOLESTR pszPropName,
    _In_ VARIANT *pVar)
{
    HRESULT hr;

    if (!m_pBag)
    {
        hr = SHCreatePropertyBagOnMemory(STGM_READWRITE, IID_PPV_ARG(IPropertyBag, &m_pBag));
        if (FAILED(hr))
            return hr;
    }
    return m_pBag->Write(pszPropName, pVar);
}

HRESULT
CShellTravelEntry::Duplicate(
    _Outptr_ CShellTravelEntry **ppte)
{
    CShellTravelEntry *pte;
    HRESULT hr = S_OK;

    *ppte = NULL;
    if (m_uKind == TRAVEL_KIND_EXTERNAL)
        return E_FAIL;

    pte = new CShellTravelEntry(FALSE);
    if (!pte)
        return E_OUTOFMEMORY;

    pte->m_uKind = m_uKind;
    pte->m_dwWindowID = m_dwWindowID;
    pte->m_dwCookie = m_dwCookie;
    if (m_pszTitle && !(pte->m_pszTitle = StrDupW(m_pszTitle)))
        hr = E_OUTOFMEMORY;
    if (m_pszUrlLocation && !(pte->m_pszUrlLocation = StrDupW(m_pszUrlLocation)))
        hr = E_OUTOFMEMORY;
    if (m_pidl && !(pte->m_pidl = ILClone(m_pidl)))
        hr = E_OUTOFMEMORY;
    if (m_pclsidView && !(pte->m_pclsidView = new CLSID(*m_pclsidView)))
        hr = E_OUTOFMEMORY;
    if (m_hHistory && !(pte->m_hHistory = TravelCopyGlobal(m_hHistory)))
        hr = E_OUTOFMEMORY;

    if (FAILED(hr))
    {
        pte->Release();
        return hr;
    }

    *ppte = pte;
    return S_OK;
}

/* CShellTravelEnum */

class CShellTravelEnum :
    public IEnumTravelLogEntry
{
public:
    CShellTravelEnum(
        _In_ CShellTravelLog *pLog,
        _In_ IUnknown *punk,
        _In_ ULONG iPos,
        _In_ UINT uFlags);

    /* IUnknown */
    STDMETHODIMP QueryInterface(REFIID riid, void **ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    /* IEnumTravelLogEntry */
    STDMETHODIMP Next(ULONG cElt, ITravelLogEntry **rgElt, ULONG *pcEltFetched) override;
    STDMETHODIMP Skip(ULONG cElt) override;
    STDMETHODIMP Reset() override;
    STDMETHODIMP Clone(IEnumTravelLogEntry **ppEnum) override;

private:
    ~CShellTravelEnum();

    VOID FindStart();
    HRESULT Step(
        _Outptr_opt_ ITravelLogEntry **pptle,
        _Out_ BOOL *pfSkipped);

    LONG m_cRef;
    UINT m_uFlags;
    ULONG m_iPos;
    int m_iStart;
    CShellTravelLog *m_pLog;
    IUnknown *m_punk;
};

CShellTravelEnum::CShellTravelEnum(
    _In_ CShellTravelLog *pLog,
    _In_ IUnknown *punk,
    _In_ ULONG iPos,
    _In_ UINT uFlags) :
    m_cRef(1),
    m_uFlags(uFlags),
    m_iPos(iPos),
    m_iStart(0),
    m_pLog(pLog),
    m_punk(punk)
{
    static_cast<ITravelLog *>(m_pLog)->AddRef();
    m_punk->AddRef();
    FindStart();
}

CShellTravelEnum::~CShellTravelEnum()
{
    m_punk->Release();
    static_cast<ITravelLog *>(m_pLog)->Release();
}

STDMETHODIMP
CShellTravelEnum::QueryInterface(
    _In_ REFIID riid,
    _COM_Outptr_ void **ppv)
{
    static const QITAB c_rgqit[] =
    {
        QITABENT(CShellTravelEnum, IEnumTravelLogEntry),
        { NULL }
    };

    return QISearch(this, c_rgqit, riid, ppv);
}

STDMETHODIMP_(ULONG)
CShellTravelEnum::AddRef()
{
    return InterlockedIncrement(&m_cRef);
}

STDMETHODIMP_(ULONG)
CShellTravelEnum::Release()
{
    LONG cRef = InterlockedDecrement(&m_cRef);

    if (!cRef)
        delete this;
    return cRef;
}

/* Absolute enumeration starts at the oldest entry, relative enumeration next to the current one */
VOID
CShellTravelEnum::FindStart()
{
    ITravelEntry *pte;

    if ((m_uFlags & (TLEF_RELATIVE_BACK | TLEF_RELATIVE_FORE)) ==
        (TLEF_RELATIVE_BACK | TLEF_RELATIVE_FORE))
    {
        m_iStart = 0;
        while (SUCCEEDED(m_pLog->GetTravelEntry(m_punk, m_iStart - 1, &pte)))
        {
            pte->Release();
            m_iStart--;
        }
    }
    else if (!(m_uFlags & TLEF_RELATIVE_INCLUDE_CURRENT))
    {
        m_iStart = (m_uFlags & TLEF_RELATIVE_BACK) ? -1 : 1;
    }
}

HRESULT
CShellTravelEnum::Step(
    _Outptr_opt_ ITravelLogEntry **pptle,
    _Out_ BOOL *pfSkipped)
{
    ITravelEntry *pte;
    int iOffset;
    HRESULT hr;

    if (m_uFlags & TLEF_RELATIVE_FORE)
        iOffset = m_iStart + (int)m_iPos;
    else
        iOffset = m_iStart - (int)m_iPos;

    *pfSkipped = (iOffset == 0 && !(m_uFlags & TLEF_RELATIVE_INCLUDE_CURRENT));
    if (*pfSkipped)
    {
        m_iPos++;
        return S_OK;
    }

    hr = m_pLog->GetTravelEntry(m_punk, iOffset, &pte);
    if (FAILED(hr))
        return hr;

    m_iPos++;
    if (pptle)
        pte->QueryInterface(IID_PPV_ARG(ITravelLogEntry, pptle));
    pte->Release();
    return hr;
}

STDMETHODIMP
CShellTravelEnum::Next(
    _In_ ULONG cElt,
    _Out_writes_to_(cElt, *pcEltFetched) ITravelLogEntry **rgElt,
    _Out_opt_ ULONG *pcEltFetched)
{
    ULONG cFetched = 0;
    BOOL fSkipped;
    HRESULT hr = S_OK;

    if (pcEltFetched)
        *pcEltFetched = 0;

    while (cFetched < cElt)
    {
        hr = Step(&rgElt[cFetched], &fSkipped);
        if (FAILED(hr))
            break;
        if (!fSkipped)
            cFetched++;
    }

    if (pcEltFetched)
        *pcEltFetched = cFetched;
    if (cFetched != cElt)
    {
        ZeroMemory(&rgElt[cFetched], (cElt - cFetched) * sizeof(*rgElt));
        hr = S_FALSE;
    }
    return hr;
}

STDMETHODIMP
CShellTravelEnum::Skip(
    _In_ ULONG cElt)
{
    ULONG cSkipped = 0;
    BOOL fSkipped;
    HRESULT hr = S_OK;

    while (cSkipped < cElt)
    {
        hr = Step(NULL, &fSkipped);
        if (FAILED(hr))
            break;
        if (!fSkipped)
            cSkipped++;
    }
    return (cSkipped == cElt) ? hr : S_FALSE;
}

STDMETHODIMP
CShellTravelEnum::Reset()
{
    m_iPos = 0;
    FindStart();
    return S_OK;
}

STDMETHODIMP
CShellTravelEnum::Clone(
    _Outptr_ IEnumTravelLogEntry **ppEnum)
{
    *ppEnum = new CShellTravelEnum(m_pLog, m_punk, m_iPos, m_uFlags);
    return *ppEnum ? S_OK : E_OUTOFMEMORY;
}

/* CShellTravelLog */

CShellTravelLog::CShellTravelLog() :
    m_cbMax(TRAVEL_DEFAULT_MAX_SIZE),
    m_cbTotal(0),
    m_pCurrent(NULL),
    m_pRevert(NULL),
    m_pFirst(NULL),
    m_iJourney(0),
    m_fTypedPending(FALSE)
{
    static const HKEY c_rghkeyRoots[] = { HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE };
    DWORD dwMax;
    DWORD cbMax;
    UINT i;

    for (i = 0; i < _countof(c_rghkeyRoots); i++)
    {
        cbMax = sizeof(dwMax);
        if (SHRegGetValueW(c_rghkeyRoots[i], c_szTravelLogKey, L"MaxSize", SRRF_RT_DWORD, NULL,
                           &dwMax, &cbMax) == ERROR_SUCCESS)
        {
            m_cbMax = dwMax;
            break;
        }
    }
}

CShellTravelLog::~CShellTravelLog()
{
    if (m_pFirst)
        m_pFirst->Release();
}

HRESULT
CShellTravelLog::EntryAt(
    _In_ IUnknown *punk,
    _In_ int iOffset,
    _Outptr_ CShellTravelEntry **ppte)
{
    CShellTravelEntry *pte = m_pCurrent;
    BOOL fAllowLocal = TRUE;
    int iStep = (iOffset < 0) ? 1 : -1;

    /* Count only entries the browser can still show; local anchors are reachable only next to each other */
    while (iOffset != 0 && pte)
    {
        pte = (iOffset < 0) ? pte->m_pPrev : pte->m_pNext;
        if (pte && pte->CanInvoke(punk, fAllowLocal))
        {
            iOffset += iStep;
            fAllowLocal = fAllowLocal && pte->m_uKind == TRAVEL_KIND_LOCAL;
        }
    }

    *ppte = pte;
    return pte ? S_OK : E_FAIL;
}

HRESULT
CShellTravelLog::EntryForPidl(
    _In_ IUnknown *punk,
    _In_ PCIDLIST_ABSOLUTE pidl,
    _Outptr_ CShellTravelEntry **ppte)
{
    CShellTravelEntry *pte;
    BOOL fAllowLocal = TRUE;

    for (pte = m_pFirst; pte; pte = pte->m_pNext)
    {
        if (pte->CanInvoke(punk, fAllowLocal))
        {
            PIDLIST_ABSOLUTE pidlEntry = NULL;

            pte->GetPidl(&pidlEntry);
            if (pidlEntry && ILIsEqual(pidl, pidlEntry))
            {
                ILFree(pidlEntry);
                break;
            }
            ILFree(pidlEntry);
        }
        fAllowLocal = fAllowLocal && pte->m_uKind == TRAVEL_KIND_LOCAL;
    }

    *ppte = pte;
    return pte ? S_OK : E_FAIL;
}

HRESULT
CShellTravelLog::EntryForObject(
    _In_ IUnknown *punk,
    _In_opt_ IUnknown *punkEntry,
    _Outptr_ CShellTravelEntry **ppte)
{
    CShellTravelEntry *pte;
    BOOL fAllowLocal = TRUE;

    if (m_pCurrent && TravelIsSameObject(punkEntry, static_cast<ITravelEntry *>(m_pCurrent)))
    {
        *ppte = m_pCurrent;
        return S_OK;
    }

    for (pte = m_pFirst; pte; pte = pte->m_pNext)
    {
        if (pte->CanInvoke(punk, fAllowLocal) &&
            TravelIsSameObject(static_cast<ITravelEntry *>(pte), punkEntry))
        {
            break;
        }
        fAllowLocal = fAllowLocal && pte->m_uKind == TRAVEL_KIND_LOCAL;
    }

    *ppte = pte;
    return pte ? S_OK : E_FAIL;
}

HRESULT
CShellTravelLog::GoToEntry(
    _In_ IUnknown *punk,
    _In_ CShellTravelEntry *pte)
{
    CShellTravelEntry *pScan;
    int iDistance = 0;
    HRESULT hr;

    /* Remember where the journey started so a failed or finished travel can update it */
    if (m_pCurrent->m_uKind != TRAVEL_KIND_EXTERNAL && !m_pRevert)
        m_pRevert = m_pCurrent;

    for (pScan = m_pCurrent; pScan && pScan != pte; pScan = pScan->m_pNext)
        iDistance++;
    if (!pScan)
    {
        iDistance = 0;
        for (pScan = m_pCurrent; pScan && pScan != pte; pScan = pScan->m_pPrev)
            iDistance--;
    }
    m_iJourney = iDistance;

    m_pCurrent = pte;
    hr = pte->Invoke(punk);
    if (FAILED(hr))
        Revert();
    return hr;
}

/* Removes an entry plus the frame entries next to it that the browser cannot show on their own */
VOID
CShellTravelLog::DropEntry(
    _In_ IUnknown *punk,
    _In_ CShellTravelEntry *pte)
{
    CShellTravelEntry *pScan;
    CShellTravelEntry *pVictim;
    BOOL fAllowLocal = TRUE;
    BOOL fBeforeCurrent;

    for (pScan = pte; pScan && pScan != m_pCurrent; pScan = pScan->m_pNext);
    fBeforeCurrent = (pScan != NULL);

    while (pte)
    {
        pVictim = pte;
        if (fBeforeCurrent)
        {
            if (pVictim == m_pFirst)
                m_pFirst = pVictim->m_pNext;
            pte = pVictim->m_pPrev;
        }
        else
        {
            pte = pVictim->m_pNext;
        }

        fAllowLocal = fAllowLocal && pVictim->m_uKind == TRAVEL_KIND_LOCAL;
        m_cbTotal -= pVictim->GetSize();
        pVictim->Unlink();

        if (pte && pte->CanInvoke(punk, fAllowLocal))
            break;
    }
}

/* Drops the oldest entries until the history fits its size budget again */
VOID
CShellTravelLog::Trim()
{
    CShellTravelEntry *pOldest;

    while (m_cbTotal > m_cbMax && m_pFirst != m_pCurrent)
    {
        pOldest = m_pFirst;
        m_pFirst = pOldest->m_pNext;
        m_cbTotal -= pOldest->GetSize();
        pOldest->Unlink();
    }
}

HRESULT
CShellTravelLog::AddUIItem(
    _In_opt_ HMENU hmenu,
    _In_opt_ IShellTravelLogUI *pui,
    _In_ int nPos,
    _In_ int nID,
    _In_ PCWSTR pszText,
    _In_ DWORD dwItemFlags)
{
    PWSTR pszMenuText = TravelEscapeAmpersands(pszText);
    HRESULT hr = E_FAIL;

    if (!pszMenuText)
        return E_OUTOFMEMORY;

    if (pui)
    {
        hr = pui->AddTravelLogItem(nID, pszMenuText, dwItemFlags);
    }
    else if (hmenu)
    {
        InsertMenuW(hmenu, nPos,
                    MF_BYPOSITION | ((dwItemFlags & TRAVEL_ITEM_CURRENT) ? MF_CHECKED : MF_UNCHECKED),
                    nID, pszMenuText);
        hr = S_OK;
    }

    LocalFree(pszMenuText);
    return hr;
}

/* Lists forward entries farthest first, then the current location, then back entries */
HRESULT
CShellTravelLog::FillUI(
    _In_ IUnknown *punk,
    _In_opt_ HMENU hmenu,
    _In_opt_ IShellTravelLogUI *pui,
    _In_ int nPos,
    _In_ int idFirst,
    _In_ int idLast,
    _In_ DWORD dwFlags)
{
    WCHAR szText[TRAVEL_MENU_TEXT_MAX];
    CShellTravelEntry *pte;
    BOOL fBothWays = ((dwFlags & TLMENUF_BACKANDFORTH) == TLMENUF_BACKANDFORTH);
    int cSlots = idLast - idFirst + 1;
    int cFore = 0;
    int cBack;
    int nID = idLast;
    int cAdded = 0;
    int i;

    if (dwFlags & TLMENUF_INCLUDECURRENT)
        cSlots--;

    cBack = cSlots;
    if (fBothWays)
    {
        cFore = cSlots / 2;
        cBack = cSlots - cFore;
    }
    else if (dwFlags & TLMENUF_FORE)
    {
        cFore = cSlots;
        cBack = 0;
    }

    for (i = cFore; i > 0; i--, nID--)
    {
        if (SUCCEEDED(EntryAt(punk, i, &pte)))
        {
            pte->GetDisplayName(szText, _countof(szText));
            if (SUCCEEDED(AddUIItem(hmenu, pui, nPos, nID, szText, TRAVEL_ITEM_FORE)))
                cAdded++;
        }
    }

    if (dwFlags & TLMENUF_INCLUDECURRENT)
    {
        CComPtr<IShellBrowserService> psbs;
        WCHAR szTitle[MAX_PATH];

        szText[0] = UNICODE_NULL;
        if (SUCCEEDED(punk->QueryInterface(IID_PPV_ARG(IShellBrowserService, &psbs))))
        {
            PIDLIST_ABSOLUTE pidl = NULL;

            if (SUCCEEDED(psbs->GetPidl(&pidl)))
            {
                if (SUCCEEDED(psbs->GetTitle(NULL, szTitle, _countof(szTitle))))
                    StringCchCopyW(szText, _countof(szText), szTitle);
                else if (pidl)
                    TravelItemName(pidl, szText, _countof(szText));
                ILFree(pidl);
            }
        }

        if (szText[0] && SUCCEEDED(AddUIItem(hmenu, pui, nPos, nID, szText, TRAVEL_ITEM_CURRENT)))
        {
            cAdded++;
            nID--;
        }
    }

    if (fBothWays)
    {
        for (i = -1; i >= -cBack; i--, nID--)
        {
            if (SUCCEEDED(EntryAt(punk, i, &pte)))
            {
                pte->GetDisplayName(szText, _countof(szText));
                if (SUCCEEDED(AddUIItem(hmenu, pui, nPos, nID, szText, TRAVEL_ITEM_BACK)))
                    cAdded++;
            }
        }
    }
    else
    {
        for (i = -cBack; i < 0; i++, nID--)
        {
            if (SUCCEEDED(EntryAt(punk, i, &pte)))
            {
                pte->GetDisplayName(szText, _countof(szText));
                if (SUCCEEDED(AddUIItem(hmenu, pui, nPos, nID, szText, TRAVEL_ITEM_BACK)))
                    cAdded++;
            }
        }
    }

    return (cAdded > 0) ? S_OK : S_FALSE;
}

HRESULT
CShellTravelLog::FindFastBack(
    _Outptr_ CShellTravelEntry **ppte)
{
    CShellTravelEntry *pte;
    CShellTravelEntry *pBest = NULL;
    int iBest = 0;
    int iScore;

    *ppte = NULL;
    if (!m_pCurrent)
        return E_FAIL;

    for (pte = m_pCurrent->m_pPrev; pte; pte = pte->m_pPrev)
    {
        iScore = (pte->m_dwFlags & TRAVEL_FLAG_FASTBACK) ? 2 :
                 ((pte->m_dwFlags & (TRAVEL_FLAG_TYPED | TRAVEL_FLAG_BRANCHED | TRAVEL_FLAG_SEARCH)) ? 1 : 0);
        if (iScore > iBest)
        {
            iBest = iScore;
            pBest = pte;
        }
    }

    if (!pBest)
        return E_FAIL;

    pBest->AddRef();
    *ppte = pBest;
    return S_OK;
}

STDMETHODIMP
CShellTravelLog::AddEntry(
    _In_ IUnknown *punk,
    _In_ BOOL fIsLocalAnchor)
{
    CShellTravelEntry *pte;

    UNREFERENCED_PARAMETER(punk);

    pte = new CShellTravelEntry(fIsLocalAnchor);
    if (!pte)
        return E_OUTOFMEMORY;

    if (m_pCurrent)
    {
        /* A new navigation after going back drops the forward history */
        if (m_pCurrent->m_pNext)
        {
            m_cbTotal -= m_pCurrent->m_pNext->GetChainSize();
            m_pCurrent->m_dwFlags |= TRAVEL_FLAG_BRANCHED;
        }
        m_pCurrent->LinkNext(pte);

        if (m_fTypedPending)
        {
            m_fTypedPending = FALSE;
            pte->m_dwFlags |= TRAVEL_FLAG_TYPED;
        }
    }
    else
    {
        m_pFirst = pte;
    }

    m_cbTotal += pte->GetSize();
    m_pCurrent = pte;
    m_iJourney = 0;
    return S_OK;
}

STDMETHODIMP
CShellTravelLog::UpdateEntry(
    _In_ IUnknown *punk,
    _In_ BOOL fIsLocalAnchor)
{
    return UpdateEntry(punk, fIsLocalAnchor, FALSE);
}

STDMETHODIMP
CShellTravelLog::UpdateEntry(
    _In_ IUnknown *punk,
    _In_ BOOL fIsLocalAnchor,
    _In_ BOOL fUseViewClient)
{
    CShellTravelEntry *pte = m_pRevert ? m_pRevert : m_pCurrent;
    HRESULT hr;

    if (!pte)
        return E_FAIL;

    m_cbTotal -= pte->GetSize();
    hr = pte->UpdateFrom(punk, fIsLocalAnchor, fUseViewClient);
    m_cbTotal += pte->GetSize();
    Trim();

    if (m_pRevert)
        m_pRevert = NULL;
    else
        m_iJourney = 0;
    return hr;
}

STDMETHODIMP
CShellTravelLog::UpdateExternal(
    _In_ IUnknown *punk,
    _In_ IUnknown *punkHLBrowseContext)
{
    CShellTravelEntry *pte = m_pRevert ? m_pRevert : m_pCurrent;

    if (!pte)
        return E_FAIL;
    return pte->UpdateExternal(punk, punkHLBrowseContext);
}

STDMETHODIMP
CShellTravelLog::Travel(
    _In_ IUnknown *punk,
    _In_ int iOffset)
{
    CShellTravelEntry *pte;

    if (FAILED(EntryAt(punk, iOffset, &pte)))
        return E_FAIL;
    return GoToEntry(punk, pte);
}

STDMETHODIMP
CShellTravelLog::GetTravelEntry(
    _In_ IUnknown *punk,
    _In_ int iOffset,
    _Outptr_opt_ ITravelEntry **ppte)
{
    CShellTravelEntry *pte = NULL;
    BOOL fExternalOnly = FALSE;
    HRESULT hr;

    if (iOffset == TRAVEL_OFFSET_BACK_EXTERNAL)
    {
        iOffset = TLOG_BACK;
        fExternalOnly = TRUE;
    }

    if (iOffset == 0 && m_pCurrent && m_pCurrent->m_uKind == TRAVEL_KIND_EXTERNAL)
        return E_FAIL;

    hr = EntryAt(punk, iOffset, &pte);
    if (fExternalOnly && SUCCEEDED(hr) && pte->m_uKind != TRAVEL_KIND_EXTERNAL)
        hr = E_FAIL;

    if (ppte && SUCCEEDED(hr))
        hr = pte->QueryInterface(IID_PPV_ARG(ITravelEntry, ppte));
    return hr;
}

STDMETHODIMP
CShellTravelLog::FindTravelEntry(
    _In_ IUnknown *punk,
    _In_ PCIDLIST_ABSOLUTE pidl,
    _Outptr_ ITravelEntry **ppte)
{
    CShellTravelEntry *pte;

    if (SUCCEEDED(EntryForPidl(punk, pidl, &pte)))
        return pte->QueryInterface(IID_PPV_ARG(ITravelEntry, ppte));

    *ppte = NULL;
    return E_FAIL;
}

STDMETHODIMP
CShellTravelLog::GetToolTipText(
    _In_ IUnknown *punk,
    _In_ int iOffset,
    _In_ int idsTemplate,
    _Out_writes_(cchText) LPWSTR pwzText,
    _In_ DWORD cchText)
{
    WCHAR szName[INTERNET_MAX_URL_LENGTH];
    WCHAR szFormat[80];
    CShellTravelEntry *pte;

    UNREFERENCED_PARAMETER(idsTemplate);

    pwzText[0] = UNICODE_NULL;
    if (FAILED(EntryAt(punk, iOffset, &pte)))
    {
        LoadStringW(shell32_hInstance, (iOffset >= 0) ? IDS_TRAVEL_FORWARD : IDS_TRAVEL_BACK,
                    pwzText, cchText);
        return S_OK;
    }

    pte->GetDisplayName(szName, _countof(szName));
    if (!LoadStringW(shell32_hInstance, (iOffset >= 0) ? IDS_TRAVEL_FORWARDTO : IDS_TRAVEL_BACKTO,
                     szFormat, _countof(szFormat)))
    {
        return E_UNEXPECTED;
    }
    return StringCchPrintfW(pwzText, cchText, szFormat, szName);
}

STDMETHODIMP
CShellTravelLog::InsertMenuEntries(
    _In_ IUnknown *punk,
    _In_ HMENU hmenu,
    _In_ int nPos,
    _In_ int idFirst,
    _In_ int idLast,
    _In_ DWORD dwFlags)
{
    return FillUI(punk, hmenu, NULL, nPos, idFirst, idLast, dwFlags);
}

STDMETHODIMP
CShellTravelLog::Clone(
    _Outptr_ ITravelLog **pptl)
{
    CComObject<CShellTravelLog> *pLog;
    CShellTravelEntry *pSource;
    CShellTravelEntry *pCopy;
    CShellTravelEntry *pEdge;
    HRESULT hr;

    *pptl = NULL;
    hr = CComObject<CShellTravelLog>::CreateInstance(&pLog);
    if (FAILED(hr))
        return hr;
    pLog->AddRef();

    if (!m_pCurrent)
    {
        pLog->Release();
        return E_OUTOFMEMORY;
    }

    hr = m_pCurrent->Duplicate(&pLog->m_pCurrent);
    if (FAILED(hr))
    {
        pLog->Release();
        return hr;
    }
    pLog->m_cbTotal = m_cbTotal;

    /* Copy outward from the current entry; a copy that fails ends that side of the list */
    pEdge = pLog->m_pCurrent;
    for (pSource = m_pCurrent->m_pNext; pSource && SUCCEEDED(pSource->Duplicate(&pCopy));
         pSource = pSource->m_pNext)
    {
        pEdge->LinkNext(pCopy);
        pEdge = pCopy;
    }

    pEdge = pLog->m_pCurrent;
    for (pSource = m_pCurrent->m_pPrev; pSource && SUCCEEDED(pSource->Duplicate(&pCopy));
         pSource = pSource->m_pPrev)
    {
        pEdge->LinkPrev(pCopy);
        pEdge = pCopy;
    }
    pLog->m_pFirst = pEdge;

    hr = pLog->QueryInterface(IID_PPV_ARG(ITravelLog, pptl));
    pLog->Release();
    return hr;
}

STDMETHODIMP_(DWORD)
CShellTravelLog::CountEntries(
    _In_ IUnknown *punk)
{
    CShellTravelEntry *pte;
    BOOL fAllowLocal = TRUE;
    DWORD cEntries = 0;

    for (pte = m_pFirst; pte; pte = pte->m_pNext)
    {
        if (pte->CanInvoke(punk, fAllowLocal))
            cEntries++;
        fAllowLocal = fAllowLocal && pte->m_uKind == TRAVEL_KIND_LOCAL;
    }
    return cEntries;
}

STDMETHODIMP
CShellTravelLog::Revert()
{
    if (!m_pRevert)
        return E_FAIL;

    m_pCurrent = m_pRevert;
    m_pRevert = NULL;
    m_iJourney = 0;
    return S_OK;
}

STDMETHODIMP
CShellTravelLog::FindTravelEntryWithUrl(
    _In_ IUnknown *punk,
    _In_ UINT uiCP,
    _In_ LPWSTR pszUrl,
    _Outptr_ ITravelEntry **ppte)
{
    PIDLIST_ABSOLUTE pidl;
    HRESULT hr = E_FAIL;

    UNREFERENCED_PARAMETER(uiCP);

    *ppte = NULL;
    if (SUCCEEDED(SHParseDisplayName(pszUrl, NULL, &pidl, 0, NULL)))
    {
        hr = FindTravelEntry(punk, pidl, ppte);
        ILFree(pidl);
    }
    return hr;
}

STDMETHODIMP
CShellTravelLog::TravelToUrl(
    _In_ IUnknown *punk,
    _In_ UINT uiCP,
    _In_ LPWSTR pszUrl)
{
    WCHAR szUrl[INTERNET_MAX_URL_LENGTH];
    DWORD cchUrl = _countof(szUrl);
    PIDLIST_ABSOLUTE pidl;
    CShellTravelEntry *pte;
    HRESULT hr;

    UNREFERENCED_PARAMETER(uiCP);

    hr = UrlCanonicalizeW(pszUrl, szUrl, &cchUrl, URL_ESCAPE_SPACES_ONLY);
    if (FAILED(hr))
        return hr;

    hr = SHParseDisplayName(szUrl, NULL, &pidl, 0, NULL);
    if (FAILED(hr))
        return hr;

    hr = EntryForPidl(punk, pidl, &pte);
    if (SUCCEEDED(hr))
        hr = GoToEntry(punk, pte);
    ILFree(pidl);
    return hr;
}

STDMETHODIMP
CShellTravelLog::DeleteIndexEntry(
    _In_ IUnknown *punk,
    _In_ int iOffset)
{
    CShellTravelEntry *pte;
    HRESULT hr;

    if (iOffset == 0)
        return E_FAIL;

    hr = EntryAt(punk, iOffset, &pte);
    if (SUCCEEDED(hr))
    {
        DropEntry(punk, pte);
        TravelNotifyBrowser(punk);
    }
    return hr;
}

STDMETHODIMP
CShellTravelLog::DeleteUrlEntry(
    _In_ IUnknown *punk,
    _In_ UINT uiCP,
    _In_ LPWSTR pszUrl)
{
    PIDLIST_ABSOLUTE pidl;
    PIDLIST_ABSOLUTE pidlCurrent = NULL;
    CShellTravelEntry *pte;
    UINT cDropped = 0;
    HRESULT hr = E_FAIL;

    UNREFERENCED_PARAMETER(uiCP);

    if (FAILED(SHParseDisplayName(pszUrl, NULL, &pidl, 0, NULL)))
        return hr;

    /* The location on screen cannot be deleted from under the browser */
    if (m_pCurrent)
        m_pCurrent->GetPidl(&pidlCurrent);
    if (!pidlCurrent || !ILIsEqual(pidl, pidlCurrent))
    {
        hr = S_OK;
        while (SUCCEEDED(EntryForPidl(punk, pidl, &pte)))
        {
            DropEntry(punk, pte);
            cDropped++;
        }
    }
    ILFree(pidlCurrent);
    ILFree(pidl);

    if (cDropped)
        TravelNotifyBrowser(punk);
    return hr;
}

STDMETHODIMP
CShellTravelLog::CountEntryNodes(
    _In_ IUnknown *punk,
    _In_ UINT uFlags,
    _Out_ UINT *pcEntries)
{
    CShellTravelEntry *pte;
    BOOL fAllowLocal = TRUE;
    UINT cEntries = 0;

    *pcEntries = 0;
    if (!m_pCurrent)
        return S_OK;

    if (uFlags & TLEF_RELATIVE_BACK)
    {
        for (pte = m_pFirst; pte && pte != m_pCurrent; pte = pte->m_pNext)
        {
            if (pte->CanInvoke(punk, fAllowLocal))
            {
                cEntries++;
                fAllowLocal = fAllowLocal && pte->m_uKind == TRAVEL_KIND_LOCAL;
            }
        }
    }

    if ((uFlags & TLEF_RELATIVE_INCLUDE_CURRENT) && m_pCurrent->CanInvoke(punk, fAllowLocal))
    {
        cEntries++;
        fAllowLocal = fAllowLocal && m_pCurrent->m_uKind == TRAVEL_KIND_LOCAL;
    }

    if (uFlags & TLEF_RELATIVE_FORE)
    {
        for (pte = m_pCurrent->m_pNext; pte; pte = pte->m_pNext)
        {
            if (pte->CanInvoke(punk, fAllowLocal))
            {
                cEntries++;
                fAllowLocal = fAllowLocal && pte->m_uKind == TRAVEL_KIND_LOCAL;
            }
        }
    }

    *pcEntries = cEntries;
    return S_OK;
}

STDMETHODIMP
CShellTravelLog::CreateEnumEntry(
    _In_ IUnknown *punk,
    _Outptr_ IEnumTravelLogEntry **ppEnum,
    _In_ UINT uFlags)
{
    *ppEnum = new CShellTravelEnum(this, punk, 0, uFlags);
    return *ppEnum ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP
CShellTravelLog::DeleteEntry(
    _In_ IUnknown *punk,
    _In_ ITravelLogEntry *ptle)
{
    CShellTravelEntry *pte;
    HRESULT hr = EntryForObject(punk, ptle, &pte);

    if (FAILED(hr) || pte == m_pCurrent)
        return E_FAIL;

    DropEntry(punk, pte);
    TravelNotifyBrowser(punk);
    return hr;
}

STDMETHODIMP
CShellTravelLog::InsertEntry(
    _In_ IUnknown *punkBrowser,
    _In_opt_ ITravelLogEntry *ptleRelativeTo,
    _In_ BOOL fPrepend,
    _In_ IUnknown *punkClient,
    _Outptr_opt_ ITravelLogEntry **pptle)
{
    CShellTravelEntry *pAnchor = NULL;
    CShellTravelEntry *pte;
    CComPtr<IShellBrowserService> psbs;
    HRESULT hr;

    EntryForObject(punkBrowser, ptleRelativeTo, &pAnchor);
    if (!pAnchor)
        pAnchor = m_pCurrent;
    if (!pAnchor)
        return E_FAIL;

    pte = new CShellTravelEntry(FALSE);
    if (!pte)
        return E_OUTOFMEMORY;

    if (fPrepend)
    {
        /* The node before the anchor drops its reference on the anchor when it links to the new node */
        if (pAnchor->m_pPrev)
            pAnchor->AddRef();
        pte->LinkPrev(pAnchor->m_pPrev);
        pAnchor->LinkPrev(pte);
        if (pAnchor == m_pFirst)
            m_pFirst = pte;
    }
    else
    {
        if (pAnchor->m_pNext)
            pAnchor->m_pNext->AddRef();
        pte->LinkNext(pAnchor->m_pNext);
        pAnchor->LinkNext(pte);
    }

    hr = pte->UpdateFrom(punkClient, FALSE, FALSE);
    m_cbTotal += pte->GetSize();

    if (SUCCEEDED(punkBrowser->QueryInterface(IID_PPV_ARG(IShellBrowserService, &psbs))))
    {
        psbs->UpdateBackForwardState();
        hr = S_OK;
    }

    if (SUCCEEDED(hr) && pptle)
        hr = pte->QueryInterface(IID_PPV_ARG(ITravelLogEntry, pptle));
    return hr;
}

STDMETHODIMP
CShellTravelLog::TravelToEntry(
    _In_ IUnknown *punk,
    _In_ ITravelLogEntry *ptle)
{
    CShellTravelEntry *pte = NULL;

    EntryForObject(punk, ptle, &pte);
    if (!pte)
        return E_FAIL;
    return GoToEntry(punk, pte);
}

STDMETHODIMP
CShellTravelLog::GetJourneyOffset(
    _Out_ int *piOffset)
{
    *piOffset = m_iJourney;
    return S_OK;
}

STDMETHODIMP
CShellTravelLog::ResetJourneyState()
{
    m_iJourney = 0;
    return S_OK;
}

STDMETHODIMP
CShellTravelLog::FastBack(
    _In_ IUnknown *punk)
{
    CShellTravelEntry *pte;
    HRESULT hr = FindFastBack(&pte);

    if (SUCCEEDED(hr))
    {
        hr = GoToEntry(punk, pte);
        pte->Release();
    }
    return hr;
}

STDMETHODIMP
CShellTravelLog::SetTypedNavigationPending(
    _In_ BOOL fPending)
{
    m_fTypedPending = fPending;
    return S_OK;
}

STDMETHODIMP
CShellTravelLog::GetFirstFastBackEntry(
    _COM_Outptr_ ITravelEntry **ppte)
{
    CShellTravelEntry *pte;
    HRESULT hr = FindFastBack(&pte);

    *ppte = SUCCEEDED(hr) ? static_cast<ITravelEntry *>(pte) : NULL;
    return hr;
}

STDMETHODIMP
CShellTravelLog::PopulateTravelLogUI(
    _In_ IUnknown *punk,
    _In_ IUnknown *punkUI,
    _In_ int idFirst,
    _In_ int idLast,
    _In_ UINT uFlags)
{
    CComPtr<IShellTravelLogUI> pui;

    if (punkUI)
        punkUI->QueryInterface(IID_PPV_ARG(IShellTravelLogUI, &pui));
    return FillUI(punk, NULL, pui, 0, idFirst, idLast, uFlags);
}
