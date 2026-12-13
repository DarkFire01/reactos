/*
 * PROJECT:     shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     AssocCreateForClasses, association queries over a list of classes
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"

WINE_DEFAULT_DEBUG_CHANNEL(shell);

#ifndef ASSOCCLASS_SHELL_KEY
typedef enum ASSOCCLASS
{
    ASSOCCLASS_SHELL_KEY = 0,
    ASSOCCLASS_PROGID_KEY,
    ASSOCCLASS_PROGID_STR,
    ASSOCCLASS_CLSID_KEY,
    ASSOCCLASS_CLSID_STR,
    ASSOCCLASS_APP_KEY,
    ASSOCCLASS_APP_STR,
    ASSOCCLASS_SYSTEM_STR,
    ASSOCCLASS_FOLDER,
    ASSOCCLASS_STAR,
    ASSOCCLASS_FIXED_PROGID_STR,
    ASSOCCLASS_PROTOCOL_STR
} ASSOCCLASS;

typedef struct ASSOCIATIONELEMENT
{
    ASSOCCLASS ac;
    HKEY hkClass;
    PCWSTR pszClass;
} ASSOCIATIONELEMENT;
#endif

/* Opens the registry key one element of the class list stands for */
static
HRESULT
AssocOpenElementKey(
    _In_ const ASSOCIATIONELEMENT *pElement,
    _Out_ HKEY *phKey)
{
    WCHAR szPath[MAX_PATH];
    PCWSTR pszPath = NULL;
    LSTATUS Status;
    HRESULT hr = S_OK;

    *phKey = NULL;

    switch (pElement->ac)
    {
        case ASSOCCLASS_SHELL_KEY:
        case ASSOCCLASS_PROGID_KEY:
        case ASSOCCLASS_CLSID_KEY:
        case ASSOCCLASS_APP_KEY:
            if (!pElement->hkClass)
                return E_INVALIDARG;
            Status = RegOpenKeyExW(pElement->hkClass, NULL, 0, KEY_READ, phKey);
            return HRESULT_FROM_WIN32(Status);

        case ASSOCCLASS_PROGID_STR:
        case ASSOCCLASS_FIXED_PROGID_STR:
        case ASSOCCLASS_PROTOCOL_STR:
            pszPath = pElement->pszClass;
            break;

        case ASSOCCLASS_CLSID_STR:
            if (pElement->pszClass)
                hr = StringCchPrintfW(szPath, _countof(szPath), L"CLSID\\%s", pElement->pszClass);
            pszPath = szPath;
            break;

        case ASSOCCLASS_APP_STR:
            if (pElement->pszClass)
            {
                hr = StringCchPrintfW(szPath, _countof(szPath), L"Applications\\%s",
                                      PathFindFileNameW(pElement->pszClass));
            }
            pszPath = szPath;
            break;

        case ASSOCCLASS_SYSTEM_STR:
            if (pElement->pszClass)
            {
                hr = StringCchPrintfW(szPath, _countof(szPath), L"SystemFileAssociations\\%s",
                                      pElement->pszClass);
            }
            pszPath = szPath;
            break;

        case ASSOCCLASS_FOLDER:
            return HRESULT_FROM_WIN32(RegOpenKeyExW(HKEY_CLASSES_ROOT, L"Folder", 0, KEY_READ, phKey));

        case ASSOCCLASS_STAR:
            return HRESULT_FROM_WIN32(RegOpenKeyExW(HKEY_CLASSES_ROOT, L"*", 0, KEY_READ, phKey));

        default:
            return E_INVALIDARG;
    }

    if (!pElement->pszClass || !*pElement->pszClass)
        return E_INVALIDARG;
    if (FAILED(hr))
        return hr;

    Status = RegOpenKeyExW(HKEY_CLASSES_ROOT, pszPath, 0, KEY_READ, phKey);
    return HRESULT_FROM_WIN32(Status);
}

/* IQueryAssociations over several classes, asked in order until one answers */
class CAssocClassList :
    public IQueryAssociations
{
    LONG m_cRef;
    IQueryAssociations **m_rgElements;
    ULONG m_cElements;

    VOID
    Clear()
    {
        ULONG i;

        for (i = 0; i < m_cElements; i++)
            m_rgElements[i]->Release();
        CoTaskMemFree(m_rgElements);
        m_rgElements = NULL;
        m_cElements = 0;
    }

public:
    CAssocClassList()
        : m_cRef(1), m_rgElements(NULL), m_cElements(0)
    {
    }

    virtual ~CAssocClassList()
    {
        Clear();
    }

    HRESULT
    SetElements(
        _In_reads_(cClasses) const ASSOCIATIONELEMENT *rgClasses,
        _In_ ULONG cClasses);

    /* IUnknown */
    STDMETHODIMP
    QueryInterface(
        _In_ REFIID riid,
        _Outptr_ void **ppv) override
    {
        if (!ppv)
            return E_POINTER;

        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IQueryAssociations))
        {
            *ppv = static_cast<IQueryAssociations *>(this);
            AddRef();
            return S_OK;
        }

        *ppv = NULL;
        return E_NOINTERFACE;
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

    /* IQueryAssociations */
    STDMETHODIMP
    Init(
        _In_ ASSOCF flags,
        _In_opt_ LPCWSTR pszAssoc,
        _In_opt_ HKEY hkProgid,
        _In_opt_ HWND hwnd) override;

    STDMETHODIMP
    GetString(
        _In_ ASSOCF flags,
        _In_ ASSOCSTR str,
        _In_opt_ LPCWSTR pszExtra,
        _Out_writes_opt_(*pcchOut) LPWSTR pszOut,
        _Inout_ DWORD *pcchOut) override;

    STDMETHODIMP
    GetKey(
        _In_ ASSOCF flags,
        _In_ ASSOCKEY key,
        _In_opt_ LPCWSTR pszExtra,
        _Out_ HKEY *phkeyOut) override;

    STDMETHODIMP
    GetData(
        _In_ ASSOCF flags,
        _In_ ASSOCDATA data,
        _In_opt_ LPCWSTR pszExtra,
        _Out_writes_bytes_opt_(*pcbOut) void *pvOut,
        _Inout_opt_ DWORD *pcbOut) override;

    STDMETHODIMP
    GetEnum(
        _In_ ASSOCF flags,
        _In_ ASSOCENUM assocenum,
        _In_opt_ LPCWSTR pszExtra,
        _In_ REFIID riid,
        _Outptr_ void **ppvOut) override;
};

HRESULT
CAssocClassList::SetElements(
    _In_reads_(cClasses) const ASSOCIATIONELEMENT *rgClasses,
    _In_ ULONG cClasses)
{
    ULONG iClass;
    HKEY hKey;
    HRESULT hr;

    Clear();
    if (!cClasses)
        return S_OK;

    m_rgElements = (IQueryAssociations **)CoTaskMemAlloc(cClasses * sizeof(*m_rgElements));
    if (!m_rgElements)
        return E_OUTOFMEMORY;

    for (iClass = 0; iClass < cClasses; iClass++)
    {
        CComPtr<IQueryAssociations> pElement;

        /* Classes missing from the registry add nothing to the list */
        if (FAILED(AssocOpenElementKey(&rgClasses[iClass], &hKey)))
            continue;

        hr = AssocCreate(CLSID_QueryAssociations, IID_PPV_ARG(IQueryAssociations, &pElement));
        if (SUCCEEDED(hr))
            hr = pElement->Init(0, NULL, hKey, NULL);
        RegCloseKey(hKey);

        if (FAILED(hr))
        {
            if (hr == E_OUTOFMEMORY)
                return hr;
            continue;
        }

        m_rgElements[m_cElements++] = pElement.Detach();
    }

    return S_OK;
}

STDMETHODIMP
CAssocClassList::Init(
    _In_ ASSOCF flags,
    _In_opt_ LPCWSTR pszAssoc,
    _In_opt_ HKEY hkProgid,
    _In_opt_ HWND hwnd)
{
    CComPtr<IQueryAssociations> pElement;
    HRESULT hr;

    Clear();

    hr = AssocCreate(CLSID_QueryAssociations, IID_PPV_ARG(IQueryAssociations, &pElement));
    if (FAILED(hr))
        return hr;

    hr = pElement->Init(flags, pszAssoc, hkProgid, hwnd);
    if (FAILED(hr))
        return hr;

    m_rgElements = (IQueryAssociations **)CoTaskMemAlloc(sizeof(*m_rgElements));
    if (!m_rgElements)
        return E_OUTOFMEMORY;

    m_rgElements[0] = pElement.Detach();
    m_cElements = 1;
    return hr;
}

STDMETHODIMP
CAssocClassList::GetString(
    _In_ ASSOCF flags,
    _In_ ASSOCSTR str,
    _In_opt_ LPCWSTR pszExtra,
    _Out_writes_opt_(*pcchOut) LPWSTR pszOut,
    _Inout_ DWORD *pcchOut)
{
    HRESULT hr = HRESULT_FROM_WIN32(ERROR_NO_ASSOCIATION);
    DWORD cchIn;
    ULONG i;

    if (!pcchOut)
        return E_UNEXPECTED;

    cchIn = *pcchOut;
    for (i = 0; i < m_cElements; i++)
    {
        *pcchOut = cchIn;
        hr = m_rgElements[i]->GetString(flags, str, pszExtra, pszOut, pcchOut);
        if (SUCCEEDED(hr) || hr == E_POINTER)
            return hr;
    }

    *pcchOut = cchIn;
    return hr;
}

STDMETHODIMP
CAssocClassList::GetKey(
    _In_ ASSOCF flags,
    _In_ ASSOCKEY key,
    _In_opt_ LPCWSTR pszExtra,
    _Out_ HKEY *phkeyOut)
{
    HRESULT hr = HRESULT_FROM_WIN32(ERROR_NO_ASSOCIATION);
    ULONG i;

    if (!phkeyOut)
        return E_POINTER;

    *phkeyOut = NULL;
    for (i = 0; i < m_cElements; i++)
    {
        hr = m_rgElements[i]->GetKey(flags, key, pszExtra, phkeyOut);
        if (SUCCEEDED(hr))
            return hr;
    }
    return hr;
}

STDMETHODIMP
CAssocClassList::GetData(
    _In_ ASSOCF flags,
    _In_ ASSOCDATA data,
    _In_opt_ LPCWSTR pszExtra,
    _Out_writes_bytes_opt_(*pcbOut) void *pvOut,
    _Inout_opt_ DWORD *pcbOut)
{
    HRESULT hr = HRESULT_FROM_WIN32(ERROR_NO_ASSOCIATION);
    DWORD cbIn = pcbOut ? *pcbOut : 0;
    ULONG i;

    for (i = 0; i < m_cElements; i++)
    {
        if (pcbOut)
            *pcbOut = cbIn;
        hr = m_rgElements[i]->GetData(flags, data, pszExtra, pvOut, pcbOut);
        if (SUCCEEDED(hr) || hr == E_POINTER)
            return hr;
    }

    if (pcbOut)
        *pcbOut = cbIn;
    return hr;
}

STDMETHODIMP
CAssocClassList::GetEnum(
    _In_ ASSOCF flags,
    _In_ ASSOCENUM assocenum,
    _In_opt_ LPCWSTR pszExtra,
    _In_ REFIID riid,
    _Outptr_ void **ppvOut)
{
    HRESULT hr = E_NOTIMPL;
    ULONG i;

    if (!ppvOut)
        return E_POINTER;

    *ppvOut = NULL;
    for (i = 0; i < m_cElements; i++)
    {
        hr = m_rgElements[i]->GetEnum(flags, assocenum, pszExtra, riid, ppvOut);
        if (SUCCEEDED(hr))
            return hr;
    }
    return hr;
}

/*************************************************************************
 * AssocCreateForClasses [SHELL32.263]
 */
EXTERN_C
HRESULT
WINAPI
AssocCreateForClasses(
    _In_reads_(cClasses) const ASSOCIATIONELEMENT *rgClasses,
    _In_ ULONG cClasses,
    _In_ REFIID riid,
    _Outptr_ void **ppv)
{
    CAssocClassList *pList;
    HRESULT hr;

    if (!ppv)
        return E_POINTER;
    *ppv = NULL;

    if (!rgClasses && cClasses)
        return E_INVALIDARG;

    pList = new CAssocClassList();
    if (!pList)
        return E_OUTOFMEMORY;

    hr = pList->SetElements(rgClasses, cClasses);
    if (SUCCEEDED(hr))
        hr = pList->QueryInterface(riid, ppv);

    pList->Release();
    return hr;
}
