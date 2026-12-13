/*
 * PROJECT:     shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     "Search again" item that sends a failed search to the web browser
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"

WINE_DEFAULT_DEBUG_CHANNEL(shell);

EXTERN_C INT WINAPI Shell_GetCachedImageIndexW(LPCWSTR szPath, INT nIndex, UINT uFlags);

/* Scopes the search pane passes in */
#define TRYHARDER_SCOPE_INTERNET    6
#define TRYHARDER_SCOPE_WORDWHEEL   8

/* Icon used when no default browser is registered */
#define TRYHARDER_FALLBACK_ICON     (-14)

struct DECLSPEC_UUID("5e8a79a2-8188-41cd-962b-9c74e3c5d20c") DECLSPEC_NOVTABLE
IShellTryHarderItem : public IUnknown
{
    STDMETHOD(GetIconIndex)(_Out_ INT *piIcon) PURE;
    STDMETHOD(GetDisplayName)(_Outptr_ PWSTR *ppszName) PURE;
    STDMETHOD(GetDisplayNameAlt)(_Outptr_ PWSTR *ppszName) PURE;
    STDMETHOD(GetTooltip)(_Outptr_result_maybenull_ PWSTR *ppszTip) PURE;
    STDMETHOD(GetIDList)(_Outptr_ PIDLIST_ABSOLUTE *ppidl) PURE;
    STDMETHOD(OnInvoke)(_In_opt_ IUnknown *punkSource) PURE;
    STDMETHOD(Refresh)() PURE;
    STDMETHOD(GetScope)(_Out_ UINT *puScope) PURE;
};

static const IID IID_IShellTryHarderItem =
    { 0x5e8a79a2, 0x8188, 0x41cd, { 0x96, 0x2b, 0x9c, 0x74, 0xe3, 0xc5, 0xd2, 0x0c } };

static
BOOL
TryHarderHasSearchTerms(
    _In_opt_ PCWSTR pszTemplate)
{
    if (!pszTemplate)
        return FALSE;
    return StrStrW(pszTemplate, L"{searchTerms}") || StrStrW(pszTemplate, L"{searchTerms?}");
}

/* Appends text to a CoTaskMem string that grows as needed */
static
HRESULT
TryHarderAppend(
    _Inout_ PWSTR *ppszText,
    _Inout_ SIZE_T *pcchText,
    _In_reads_(cchAdd) PCWSTR pszAdd,
    _In_ SIZE_T cchAdd)
{
    SIZE_T cchNew = *pcchText + cchAdd;
    PWSTR pszNew;

    pszNew = (PWSTR)CoTaskMemRealloc(*ppszText, (cchNew + 1) * sizeof(WCHAR));
    if (!pszNew)
        return E_OUTOFMEMORY;

    CopyMemory(pszNew + *pcchText, pszAdd, cchAdd * sizeof(WCHAR));
    pszNew[cchNew] = UNICODE_NULL;
    *ppszText = pszNew;
    *pcchText = cchNew;
    return S_OK;
}

/* Appends pszValue as UTF-8 with everything but letters and digits escaped */
static
HRESULT
TryHarderAppendEscaped(
    _Inout_ PWSTR *ppszText,
    _Inout_ SIZE_T *pcchText,
    _In_ PCWSTR pszValue)
{
    static const WCHAR szHex[] = L"0123456789ABCDEF";
    WCHAR szOut[4];
    PSTR pszUtf8;
    PCSTR pch;
    INT cb;
    HRESULT hr = S_OK;

    cb = WideCharToMultiByte(CP_UTF8, 0, pszValue, -1, NULL, 0, NULL, NULL);
    if (cb <= 0)
        return E_FAIL;

    pszUtf8 = (PSTR)LocalAlloc(LPTR, cb);
    if (!pszUtf8)
        return E_OUTOFMEMORY;

    if (WideCharToMultiByte(CP_UTF8, 0, pszValue, -1, pszUtf8, cb, NULL, NULL) <= 0)
    {
        LocalFree(pszUtf8);
        return E_FAIL;
    }

    for (pch = pszUtf8; *pch && SUCCEEDED(hr); pch++)
    {
        BYTE ch = (BYTE)*pch;

        if ((ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z'))
        {
            szOut[0] = ch;
            hr = TryHarderAppend(ppszText, pcchText, szOut, 1);
        }
        else if (ch == ' ')
        {
            hr = TryHarderAppend(ppszText, pcchText, L"+", 1);
        }
        else
        {
            szOut[0] = L'%';
            szOut[1] = szHex[ch >> 4];
            szOut[2] = szHex[ch & 0xF];
            hr = TryHarderAppend(ppszText, pcchText, szOut, 3);
        }
    }

    LocalFree(pszUtf8);
    return hr;
}

/* Fills the OpenSearch parameters of pszTemplate for the given search text */
static
HRESULT
TryHarderFillTemplate(
    _In_ PCWSTR pszTemplate,
    _In_ PCWSTR pszTerms,
    _Outptr_ PWSTR *ppszUrl)
{
    struct
    {
        PCWSTR pszName;
        PCWSTR pszValue;
    } Params[7];
    WCHAR szLanguage[LOCALE_NAME_MAX_LENGTH];
    PCWSTR pch = pszTemplate;
    PWSTR pszUrl = NULL;
    SIZE_T cchUrl = 0;
    SIZE_T cchName;
    UINT iParam;
    HRESULT hr = S_OK;

    *ppszUrl = NULL;
    if (!TryHarderHasSearchTerms(pszTemplate))
        return E_FAIL;

    if (!LCIDToLocaleName(LOWORD(GetKeyboardLayout(GetCurrentThreadId())),
                          szLanguage, _countof(szLanguage), 0))
    {
        StringCchCopyW(szLanguage, _countof(szLanguage), L"*");
    }

    Params[0].pszName = L"searchTerms";
    Params[0].pszValue = pszTerms;
    Params[1].pszName = L"inputEncoding";
    Params[1].pszValue = L"UTF-8";
    Params[2].pszName = L"outputEncoding";
    Params[2].pszValue = L"UTF-8";
    Params[3].pszName = L"language";
    Params[3].pszValue = szLanguage;
    Params[4].pszName = L"startIndex";
    Params[4].pszValue = L"1";
    Params[5].pszName = L"startPage";
    Params[5].pszValue = L"1";
    Params[6].pszName = L"count";
    Params[6].pszValue = L"10";

    while (*pch && SUCCEEDED(hr))
    {
        if (*pch != L'{')
        {
            hr = TryHarderAppend(&pszUrl, &cchUrl, pch, 1);
            pch++;
            continue;
        }

        /* A brace that ends the template is dropped */
        pch++;
        if (!*pch)
            break;
        for (iParam = 0; iParam < _countof(Params); iParam++)
        {
            cchName = wcslen(Params[iParam].pszName);
            if (wcsncmp(pch, Params[iParam].pszName, cchName) != 0)
                continue;
            if (pch[cchName] != L'}' && pch[cchName] != L'?')
                continue;
            if (Params[iParam].pszValue && *Params[iParam].pszValue)
            {
                hr = TryHarderAppendEscaped(&pszUrl, &cchUrl, Params[iParam].pszValue);
                break;
            }
        }

        /* Unknown or empty parameters are dropped */
        while (*pch && *pch != L'}')
            pch++;
        if (*pch == L'}')
            pch++;
    }

    if (SUCCEEDED(hr) && !pszUrl)
        hr = SHStrDupW(L"", &pszUrl);

    if (FAILED(hr))
    {
        CoTaskMemFree(pszUrl);
        return hr;
    }

    *ppszUrl = pszUrl;
    return S_OK;
}

/* Finds the browser that handles http, its friendly name and its icon */
static
HRESULT
TryHarderQueryBrowser(
    _Outptr_opt_ PWSTR *ppszName,
    _Out_ INT *piIcon)
{
    CComPtr<IQueryAssociations> pAssoc;
    WCHAR szExe[MAX_PATH];
    WCHAR szName[MAX_PATH];
    SHFILEINFOW Info;
    DWORD cch;
    HRESULT hr;

    if (ppszName)
        *ppszName = NULL;
    *piIcon = -1;

    hr = AssocCreate(CLSID_QueryAssociations, IID_PPV_ARG(IQueryAssociations, &pAssoc));
    if (FAILED(hr))
        return hr;

    hr = pAssoc->Init(0, L"HTTP", NULL, NULL);
    if (FAILED(hr))
        return hr;

    cch = _countof(szExe);
    hr = pAssoc->GetString(ASSOCF_VERIFY, ASSOCSTR_EXECUTABLE, NULL, szExe, &cch);
    if (FAILED(hr))
        return hr;

    ZeroMemory(&Info, sizeof(Info));
    if (!SHGetFileInfoW(szExe, FILE_ATTRIBUTE_NORMAL, &Info, sizeof(Info),
                        SHGFI_ICON | SHGFI_USEFILEATTRIBUTES | SHGFI_SMALLICON))
    {
        return E_FAIL;
    }

    *piIcon = Info.iIcon;
    if (ppszName)
    {
        cch = _countof(szName);
        hr = pAssoc->GetString(ASSOCF_VERIFY, ASSOCSTR_FRIENDLYAPPNAME, NULL, szName, &cch);
        if (SUCCEEDED(hr))
            hr = SHStrDupW(szName, ppszName);
    }

    if (Info.hIcon)
        DestroyIcon(Info.hIcon);
    return hr;
}

class CShellTryHarderInternet :
    public IShellTryHarderItem,
    public IObjectWithSite
{
    LONG m_cRef;
    UINT m_uScope;
    INT m_iIcon;
    PIDLIST_ABSOLUTE m_pidl;
    PWSTR m_pszName;
    PWSTR m_pszNameAlt;
    PWSTR m_pszTooltip;
    PWSTR m_pszTemplate;
    CComPtr<IUnknown> m_pSite;

    HRESULT
    BuildTooltip(
        _Outptr_ PWSTR *ppszTip,
        _Out_ INT *piIcon);

    HRESULT
    GetWordWheelText(
        _Outptr_ PWSTR *ppszUrl);

public:
    CShellTryHarderInternet()
        : m_cRef(1), m_uScope(0), m_iIcon(0), m_pidl(NULL), m_pszName(NULL),
          m_pszNameAlt(NULL), m_pszTooltip(NULL), m_pszTemplate(NULL)
    {
    }

    virtual ~CShellTryHarderInternet()
    {
        CoTaskMemFree(m_pszName);
        CoTaskMemFree(m_pszNameAlt);
        CoTaskMemFree(m_pszTooltip);
        LocalFree(m_pszTemplate);
        ILFree(m_pidl);
    }

    HRESULT
    Initialize(
        _In_ UINT uScope,
        _In_opt_ PCWSTR pszTemplate);

    /* IUnknown */
    STDMETHODIMP
    QueryInterface(
        _In_ REFIID riid,
        _Outptr_ void **ppv) override
    {
        if (!ppv)
            return E_POINTER;

        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IShellTryHarderItem))
            *ppv = static_cast<IShellTryHarderItem *>(this);
        else if (IsEqualIID(riid, IID_IObjectWithSite))
            *ppv = static_cast<IObjectWithSite *>(this);
        else
        {
            *ppv = NULL;
            return E_NOINTERFACE;
        }

        AddRef();
        return S_OK;
    }

    STDMETHODIMP_(ULONG)
    AddRef() override
    {
        return InterlockedIncrement(&m_cRef);
    }

    STDMETHODIMP_(ULONG)
    Release() override
    {
        LONG cRef = InterlockedDecrement(&m_cRef);
        if (cRef == 0)
            delete this;
        return cRef;
    }

    /* IShellTryHarderItem */
    STDMETHODIMP
    GetIconIndex(
        _Out_ INT *piIcon) override
    {
        *piIcon = m_iIcon;
        return S_OK;
    }

    STDMETHODIMP
    GetDisplayName(
        _Outptr_ PWSTR *ppszName) override
    {
        return SHStrDupW(m_pszName, ppszName);
    }

    STDMETHODIMP
    GetDisplayNameAlt(
        _Outptr_ PWSTR *ppszName) override
    {
        return SHStrDupW(m_pszNameAlt, ppszName);
    }

    STDMETHODIMP
    GetTooltip(
        _Outptr_result_maybenull_ PWSTR *ppszTip) override
    {
        *ppszTip = NULL;
        if (!m_pszTooltip)
            return S_FALSE;
        return SHStrDupW(m_pszTooltip, ppszTip);
    }

    STDMETHODIMP
    GetIDList(
        _Outptr_ PIDLIST_ABSOLUTE *ppidl) override
    {
        return SHILClone(m_pidl, ppidl);
    }

    STDMETHODIMP
    OnInvoke(
        _In_opt_ IUnknown *punkSource) override;

    STDMETHODIMP
    Refresh() override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP
    GetScope(
        _Out_ UINT *puScope) override
    {
        *puScope = m_uScope;
        return S_OK;
    }

    /* IObjectWithSite */
    STDMETHODIMP
    SetSite(
        _In_opt_ IUnknown *punkSite) override
    {
        m_pSite = punkSite;
        return S_OK;
    }

    STDMETHODIMP
    GetSite(
        _In_ REFIID riid,
        _Outptr_ void **ppvSite) override
    {
        *ppvSite = NULL;
        if (!m_pSite)
            return E_FAIL;
        return m_pSite->QueryInterface(riid, ppvSite);
    }
};

/*
 * Reads the search box text of the view hosting punkSite. The text lives in
 * the filter condition of a search results folder, which this shell does not
 * create, so every folder answers like a plain one.
 */
static
HRESULT
TryHarderGetSearchBoxText(
    _In_opt_ IUnknown *punkSite,
    _Outptr_ PWSTR *ppszText)
{
    CComPtr<IFolderView2> pView;
    CComPtr<IShellItem> pFolder;
    HRESULT hr;

    *ppszText = NULL;

    hr = IUnknown_QueryService(punkSite, IID_IFolderView, IID_PPV_ARG(IFolderView2, &pView));
    if (FAILED(hr))
        return hr;

    hr = pView->GetFolder(IID_PPV_ARG(IShellItem, &pFolder));
    if (FAILED(hr))
        return hr;

    return E_FAIL;
}

HRESULT
CShellTryHarderInternet::GetWordWheelText(
    _Outptr_ PWSTR *ppszUrl)
{
    PWSTR pszText;
    HRESULT hr;

    *ppszUrl = NULL;

    hr = TryHarderGetSearchBoxText(m_pSite, &pszText);
    if (SUCCEEDED(hr))
    {
        hr = TryHarderFillTemplate(m_pszTemplate, pszText, ppszUrl);
        CoTaskMemFree(pszText);
    }
    return hr;
}

HRESULT
CShellTryHarderInternet::BuildTooltip(
    _Outptr_ PWSTR *ppszTip,
    _Out_ INT *piIcon)
{
    WCHAR szFormat[MAX_PATH];
    WCHAR szTip[MAX_PATH];
    PWSTR pszBrowser = NULL;
    HRESULT hr;

    *ppszTip = NULL;

    hr = TryHarderQueryBrowser(&pszBrowser, piIcon);
    if (SUCCEEDED(hr))
    {
        LoadStringW(shell32_hInstance, IDS_TRYHARDER_SEARCH_USING, szFormat, _countof(szFormat));
        hr = StringCchPrintfW(szTip, _countof(szTip), szFormat, pszBrowser);
        if (SUCCEEDED(hr))
            hr = SHStrDupW(szTip, ppszTip);
        CoTaskMemFree(pszBrowser);
    }

    if (FAILED(hr))
    {
        LoadStringW(shell32_hInstance, IDS_TRYHARDER_DEFAULT_TIP, szTip, _countof(szTip));
        hr = SHStrDupW(szTip, ppszTip);
        if (SUCCEEDED(hr))
            *piIcon = Shell_GetCachedImageIndexW(swShell32Name, TRYHARDER_FALLBACK_ICON, 0);
    }

    return hr;
}

HRESULT
CShellTryHarderInternet::Initialize(
    _In_ UINT uScope,
    _In_opt_ PCWSTR pszTemplate)
{
    WCHAR szName[MAX_PATH];
    WCHAR szNameAlt[MAX_PATH];
    PWSTR pszTip = NULL;
    INT iIcon = 0;
    SIZE_T cb;
    HRESULT hr;

    if (pszTemplate)
    {
        cb = (wcslen(pszTemplate) + 1) * sizeof(WCHAR);
        m_pszTemplate = (PWSTR)LocalAlloc(LMEM_FIXED, cb);
        if (!m_pszTemplate)
            return E_OUTOFMEMORY;
        CopyMemory(m_pszTemplate, pszTemplate, cb);
    }

    LoadStringW(shell32_hInstance, IDS_TRYHARDER_INTERNET, szName, _countof(szName));

    hr = BuildTooltip(&pszTip, &iIcon);
    if (FAILED(hr))
        return hr;

    LoadStringW(shell32_hInstance, IDS_TRYHARDER_SEARCH_USING, szNameAlt, _countof(szNameAlt));

    m_uScope = uScope;
    m_iIcon = iIcon;
    hr = SHStrDupW(szName, &m_pszName);
    if (SUCCEEDED(hr))
        hr = SHStrDupW(szNameAlt, &m_pszNameAlt);
    if (SUCCEEDED(hr))
        hr = SHStrDupW(pszTip, &m_pszTooltip);

    CoTaskMemFree(pszTip);
    return hr;
}

STDMETHODIMP
CShellTryHarderInternet::OnInvoke(
    _In_opt_ IUnknown *punkSource)
{
    SHELLEXECUTEINFOW Exec;
    WCHAR szBrowser[MAX_PATH];
    PWSTR pszUrl = NULL;
    DWORD cch;
    HRESULT hr;

    UNREFERENCED_PARAMETER(punkSource);

    if (m_uScope != TRYHARDER_SCOPE_INTERNET && !TryHarderHasSearchTerms(m_pszTemplate))
        return S_OK;

    if (m_uScope == TRYHARDER_SCOPE_WORDWHEEL)
    {
        hr = GetWordWheelText(&pszUrl);
        if (FAILED(hr))
            return hr;
    }

    cch = _countof(szBrowser);
    hr = AssocQueryStringW(0, ASSOCSTR_EXECUTABLE, L"http", L"open", szBrowser, &cch);
    if (SUCCEEDED(hr))
    {
        ZeroMemory(&Exec, sizeof(Exec));
        Exec.cbSize = sizeof(Exec);
        Exec.lpFile = szBrowser;
        Exec.lpParameters = pszUrl ? pszUrl : m_pszTemplate;
        Exec.nShow = SW_SHOWNORMAL;
        hr = ShellExecuteExW(&Exec) ? S_OK : E_FAIL;
    }

    CoTaskMemFree(pszUrl);
    return hr;
}

/*************************************************************************
 * CreateTryHarderItemInternet [SHELL32.912]
 */
EXTERN_C
HRESULT
WINAPI
CreateTryHarderItemInternet(
    _In_ UINT uScope,
    _In_opt_ PCWSTR pszTemplate,
    _In_opt_ PCWSTR pszReserved,
    _In_ REFIID riid,
    _Outptr_ void **ppv)
{
    CShellTryHarderInternet *pItem;
    HRESULT hr;

    UNREFERENCED_PARAMETER(pszReserved);

    *ppv = NULL;

    pItem = new CShellTryHarderInternet();
    if (!pItem)
        return E_OUTOFMEMORY;

    hr = pItem->Initialize(uScope, pszTemplate);
    if (SUCCEEDED(hr))
        hr = pItem->QueryInterface(riid, ppv);

    pItem->Release();
    return hr;
}
