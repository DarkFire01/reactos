/*
 * PROJECT:     shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Per user cache of component category members
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"
#include <comcat.h>

WINE_DEFAULT_DEBUG_CHANNEL(shell);

#define COMCAT_CACHE_ROOT \
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Discardable\\PostSetup\\Component Categories64"

#define COMCAT_CACHE_VERSION    1

#include <pshpack1.h>
typedef struct _COMCAT_CACHE_HEADER
{
    DWORD cbHeader;
    DWORD Version;
    SYSTEMTIME Stamp;
    DWORD Count;
} COMCAT_CACHE_HEADER;
#include <poppack.h>

C_ASSERT(sizeof(COMCAT_CACHE_HEADER) == 28);

static
PCWSTR
ComCatValueName(
    _In_ BOOL bImplementing)
{
    return bImplementing ? L"Implementing" : L"Requiring";
}

static
HRESULT
ComCatCacheKey(
    _In_ REFGUID rguidCategory,
    _Out_writes_(cchKey) PWSTR pszKey,
    _In_ SIZE_T cchKey)
{
    WCHAR szGuid[39];
    HRESULT hr;

    hr = StringFromGUID2(rguidCategory, szGuid, _countof(szGuid)) ? S_OK : E_INVALIDARG;
    if (SUCCEEDED(hr))
        hr = StringCchPrintfW(pszKey, cchKey, L"%s\\%s\\Enum", COMCAT_CACHE_ROOT, szGuid);
    return hr;
}

/* Returns TRUE when the cache value is absent or too small to hold a header */
static
BOOL
ComCatCacheIsStale(
    _In_ REFGUID rguidCategory,
    _In_ BOOL bImplementing)
{
    WCHAR szKey[MAX_PATH];
    DWORD cbData = 0;

    if (FAILED(ComCatCacheKey(rguidCategory, szKey, _countof(szKey))))
        return TRUE;

    if (SHRegGetValueW(HKEY_CURRENT_USER, szKey, ComCatValueName(bImplementing),
                       SRRF_RT_REG_BINARY, NULL, NULL, &cbData) != ERROR_SUCCESS)
    {
        return TRUE;
    }

    return cbData < sizeof(COMCAT_CACHE_HEADER);
}

static
HRESULT
ComCatCollect(
    _In_ IEnumGUID *pEnum,
    _Out_ HDSA *phdsa)
{
    GUID guid;
    ULONG cFetched;
    HDSA hdsa;

    *phdsa = NULL;
    hdsa = DSA_Create(sizeof(GUID), 4);
    if (!hdsa)
        return E_OUTOFMEMORY;

    while (pEnum->Next(1, &guid, &cFetched) == S_OK && cFetched == 1)
    {
        if (DSA_AppendItem(hdsa, &guid) < 0)
        {
            DSA_Destroy(hdsa);
            return E_OUTOFMEMORY;
        }
    }

    *phdsa = hdsa;
    return S_OK;
}

static
HRESULT
ComCatCacheWrite(
    _In_ REFGUID rguidCategory,
    _In_ BOOL bImplementing)
{
    CComPtr<ICatInformation> pCatInfo;
    CComPtr<IEnumGUID> pEnum;
    WCHAR szKey[MAX_PATH];
    COMCAT_CACHE_HEADER *pHeader;
    HDSA hdsa = NULL;
    HKEY hKey;
    DWORD cItems;
    DWORD cbBlob;
    DWORD i;
    LSTATUS Status;
    HRESULT hr;
    CATID catid = rguidCategory;

    hr = CoCreateInstance(CLSID_StdComponentCategoriesMgr, NULL, CLSCTX_INPROC_SERVER,
                          IID_PPV_ARG(ICatInformation, &pCatInfo));
    if (FAILED(hr))
        return hr;

    if (bImplementing)
        hr = pCatInfo->EnumClassesOfCategories(1, &catid, 0, NULL, &pEnum);
    else
        hr = pCatInfo->EnumClassesOfCategories(0, NULL, 1, &catid, &pEnum);
    if (FAILED(hr))
        return hr;

    hr = ComCatCollect(pEnum, &hdsa);
    if (FAILED(hr))
        return hr;

    hr = ComCatCacheKey(rguidCategory, szKey, _countof(szKey));
    if (SUCCEEDED(hr))
    {
        Status = RegCreateKeyExW(HKEY_CURRENT_USER, szKey, 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL);
        hr = HRESULT_FROM_WIN32(Status);
        if (SUCCEEDED(hr))
        {
            cItems = DSA_GetItemCount(hdsa);
            cbBlob = sizeof(*pHeader) + cItems * sizeof(GUID);
            pHeader = (COMCAT_CACHE_HEADER *)LocalAlloc(LPTR, cbBlob);
            if (pHeader)
            {
                pHeader->cbHeader = sizeof(*pHeader);
                pHeader->Version = COMCAT_CACHE_VERSION;
                pHeader->Count = cItems;
                GetSystemTime(&pHeader->Stamp);
                for (i = 0; i < cItems; i++)
                    DSA_GetItem(hdsa, i, (GUID *)(pHeader + 1) + i);

                /* The raw status is handed back, as the shell does */
                hr = RegSetValueExW(hKey, ComCatValueName(bImplementing), 0, REG_BINARY,
                                    (const BYTE *)pHeader, cbBlob);
                LocalFree(pHeader);
            }
            else
            {
                hr = E_OUTOFMEMORY;
            }
            RegCloseKey(hKey);
        }
    }

    DSA_Destroy(hdsa);
    return hr;
}

static
HRESULT
ComCatCacheParse(
    _In_reads_bytes_(cbData) const BYTE *pData,
    _In_ DWORD cbData,
    _Inout_ HDSA *phdsa)
{
    const COMCAT_CACHE_HEADER *pHeader = (const COMCAT_CACHE_HEADER *)pData;
    const GUID *pGuids;
    DWORD i;

    if (cbData < sizeof(*pHeader) ||
        pHeader->cbHeader != sizeof(*pHeader) ||
        pHeader->Version != COMCAT_CACHE_VERSION)
    {
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    }

    if (pHeader->Count == 0)
        return S_FALSE;

    if (!*phdsa)
    {
        *phdsa = DSA_Create(sizeof(GUID), 4);
        if (!*phdsa)
            return HRESULT_FROM_WIN32(ERROR_OUTOFMEMORY);
    }

    pGuids = (const GUID *)(pHeader + 1);
    for (i = 0; i < pHeader->Count; i++)
        DSA_AppendItem(*phdsa, (LPVOID)&pGuids[i]);

    return S_OK;
}

static
HRESULT
ComCatCacheRead(
    _In_ REFGUID rguidCategory,
    _In_ BOOL bImplementing,
    _Inout_ HDSA *phdsa)
{
    WCHAR szKey[MAX_PATH];
    HKEY hKey;
    DWORD dwType = 0;
    DWORD cbData = 0;
    BYTE *pData;
    PCWSTR pszValue = ComCatValueName(bImplementing);
    HRESULT hr;

    hr = ComCatCacheKey(rguidCategory, szKey, _countof(szKey));
    if (FAILED(hr))
        return hr;

    hr = HRESULT_FROM_WIN32(RegOpenKeyExW(HKEY_CURRENT_USER, szKey, 0, KEY_READ, &hKey));
    if (FAILED(hr))
        return hr;

    hr = HRESULT_FROM_WIN32(RegQueryValueExW(hKey, pszValue, NULL, &dwType, NULL, &cbData));
    if (SUCCEEDED(hr))
    {
        pData = (BYTE *)LocalAlloc(LMEM_FIXED, cbData ? cbData : 1);
        if (pData)
        {
            hr = HRESULT_FROM_WIN32(RegQueryValueExW(hKey, pszValue, NULL, &dwType, pData, &cbData));
            if (SUCCEEDED(hr))
                hr = (dwType == REG_BINARY) ? ComCatCacheParse(pData, cbData, phdsa) : E_ABORT;
            LocalFree(pData);
        }
        else
        {
            hr = E_OUTOFMEMORY;
        }
    }

    RegCloseKey(hKey);
    return hr;
}

/* Rebuilds a stale cache entry, then reads it */
static
HRESULT
ComCatCacheLoad(
    _In_ REFGUID rguidCategory,
    _In_ BOOL bImplementing,
    _Inout_ HDSA *phdsa)
{
    HRESULT hr = S_OK;

    if (ComCatCacheIsStale(rguidCategory, bImplementing))
        hr = ComCatCacheWrite(rguidCategory, bImplementing);
    if (SUCCEEDED(hr))
        hr = ComCatCacheRead(rguidCategory, bImplementing, phdsa);
    return hr;
}

static
HRESULT
ComCatWriteAll(
    _In_ ULONG cImplemented,
    _In_reads_opt_(cImplemented) const CATID *pImplemented,
    _In_ ULONG cRequired,
    _In_reads_opt_(cRequired) const CATID *pRequired,
    _In_ BOOL bForce)
{
    HRESULT hrResult = S_OK;
    HRESULT hr;
    ULONG i;

    for (i = 0; i < cImplemented; i++)
    {
        if (bForce || ComCatCacheIsStale(pImplemented[i], TRUE))
        {
            hr = ComCatCacheWrite(pImplemented[i], TRUE);
            if (FAILED(hr))
                hrResult = hr;
        }
    }

    for (i = 0; i < cRequired; i++)
    {
        if (bForce || ComCatCacheIsStale(pRequired[i], FALSE))
        {
            hr = ComCatCacheWrite(pRequired[i], FALSE);
            if (FAILED(hr))
                hrResult = hr;
        }
    }

    return hrResult;
}

static
HRESULT
ComCatCopyIds(
    _In_ ULONG cIds,
    _In_reads_opt_(cIds) const CATID *pIds,
    _Outptr_result_maybenull_ CATID **ppCopy)
{
    *ppCopy = NULL;
    if (cIds == 0)
        return S_OK;

    if (cIds > MAXDWORD / sizeof(CATID))
        return E_OUTOFMEMORY;

    *ppCopy = (CATID *)LocalAlloc(LMEM_FIXED, cIds * sizeof(CATID));
    if (!*ppCopy)
        return E_OUTOFMEMORY;

    CopyMemory(*ppCopy, pIds, cIds * sizeof(CATID));
    return S_OK;
}

static
BOOL
ComCatValidLists(
    _In_ ULONG cImplemented,
    _In_opt_ const CATID *pImplemented,
    _In_ ULONG cRequired,
    _In_opt_ const CATID *pRequired)
{
    if (cImplemented == 0 && cRequired == 0)
        return FALSE;
    if (cImplemented && !pImplemented)
        return FALSE;
    if (cRequired && !pRequired)
        return FALSE;
    return TRUE;
}

class CComCatEnum : public IEnumGUID
{
    LONG m_cRef;
    LONG m_iNext;
    HDSA m_hdsa;
    ULONG m_cImplemented;
    ULONG m_cRequired;
    CATID *m_pImplemented;
    CATID *m_pRequired;

    HRESULT
    Populate();

public:
    CComCatEnum()
        : m_cRef(1), m_iNext(0), m_hdsa(NULL), m_cImplemented(0), m_cRequired(0),
          m_pImplemented(NULL), m_pRequired(NULL)
    {
    }

    virtual ~CComCatEnum()
    {
        LocalFree(m_pImplemented);
        LocalFree(m_pRequired);
        if (m_hdsa)
            DSA_Destroy(m_hdsa);
    }

    HRESULT
    Initialize(
        _In_ ULONG cImplemented,
        _In_reads_opt_(cImplemented) const CATID *pImplemented,
        _In_ ULONG cRequired,
        _In_reads_opt_(cRequired) const CATID *pRequired);

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID riid,
        _Outptr_ void **ppv) override
    {
        if (!ppv)
            return E_POINTER;

        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IEnumGUID))
        {
            *ppv = static_cast<IEnumGUID *>(this);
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

    STDMETHODIMP
    Next(
        _In_ ULONG celt,
        _Out_writes_to_(celt, *pceltFetched) GUID *rgelt,
        _Out_opt_ ULONG *pceltFetched) override;

    STDMETHODIMP
    Skip(
        _In_ ULONG celt) override
    {
        m_iNext += celt;
        return S_OK;
    }

    STDMETHODIMP
    Reset() override
    {
        m_iNext = 0;
        return S_OK;
    }

    STDMETHODIMP
    Clone(
        _Outptr_ IEnumGUID **ppenum) override
    {
        UNREFERENCED_PARAMETER(ppenum);
        return E_NOTIMPL;
    }
};

HRESULT
CComCatEnum::Initialize(
    _In_ ULONG cImplemented,
    _In_reads_opt_(cImplemented) const CATID *pImplemented,
    _In_ ULONG cRequired,
    _In_reads_opt_(cRequired) const CATID *pRequired)
{
    HRESULT hr;

    if (m_hdsa || m_pImplemented || m_pRequired)
        return S_FALSE;

    if (!ComCatValidLists(cImplemented, pImplemented, cRequired, pRequired))
        return E_INVALIDARG;

    hr = ComCatCopyIds(cImplemented, pImplemented, &m_pImplemented);
    if (FAILED(hr))
        return hr;
    m_cImplemented = cImplemented;

    hr = ComCatCopyIds(cRequired, pRequired, &m_pRequired);
    if (FAILED(hr))
        return hr;
    m_cRequired = cRequired;

    return S_OK;
}

/* Fills the class list from the cache, rebuilding entries that cannot be read */
HRESULT
CComCatEnum::Populate()
{
    HRESULT hr = S_FALSE;
    ULONG i;

    m_iNext = 0;

    for (i = 0; i < m_cImplemented + m_cRequired; i++)
    {
        BOOL bImplementing = (i < m_cImplemented);
        const CATID &catid = bImplementing ? m_pImplemented[i] : m_pRequired[i - m_cImplemented];

        hr = ComCatCacheLoad(catid, bImplementing, &m_hdsa);
        if (FAILED(hr))
        {
            hr = ComCatCacheWrite(catid, bImplementing);
            if (SUCCEEDED(hr))
                hr = ComCatCacheLoad(catid, bImplementing, &m_hdsa);
            if (FAILED(hr))
                break;
        }
    }

    return hr;
}

STDMETHODIMP
CComCatEnum::Next(
    _In_ ULONG celt,
    _Out_writes_to_(celt, *pceltFetched) GUID *rgelt,
    _Out_opt_ ULONG *pceltFetched)
{
    HRESULT hr = S_FALSE;
    ULONG cFetched = 0;
    INT cItems;

    if (pceltFetched)
        *pceltFetched = 0;

    if (!m_hdsa)
        hr = Populate();

    if (!m_hdsa)
        return FAILED(hr) ? hr : S_FALSE;

    cItems = DSA_GetItemCount(m_hdsa);
    while (cFetched < celt && m_iNext < cItems)
    {
        if (DSA_GetItem(m_hdsa, m_iNext, &rgelt[cFetched]))
            cFetched++;
        m_iNext++;
    }

    if (pceltFetched)
        *pceltFetched = cFetched;

    return (cFetched == celt) ? S_OK : S_FALSE;
}

/*************************************************************************
 * SHEnumClassesOfCategories [SHELL32.881]
 */
EXTERN_C
HRESULT
WINAPI
SHEnumClassesOfCategories(
    _In_ ULONG cImplemented,
    _In_reads_opt_(cImplemented) CATID *pImplemented,
    _In_ ULONG cRequired,
    _In_reads_opt_(cRequired) CATID *pRequired,
    _Outptr_ IEnumGUID **ppenumGUID)
{
    CComCatEnum *pEnum;
    HRESULT hr;

    if (!ppenumGUID)
        return E_INVALIDARG;
    *ppenumGUID = NULL;

    pEnum = new CComCatEnum();
    if (!pEnum)
        return E_OUTOFMEMORY;

    hr = pEnum->Initialize(cImplemented, pImplemented, cRequired, pRequired);
    if (FAILED(hr))
    {
        pEnum->Release();
        return hr;
    }

    *ppenumGUID = pEnum;
    return hr;
}

typedef struct _COMCAT_WRITE_JOB
{
    ULONG cImplemented;
    ULONG cRequired;
    CATID *pImplemented;
    CATID *pRequired;
    BOOL bForce;
    HANDLE hDone;
} COMCAT_WRITE_JOB;

static
VOID
ComCatFreeJob(
    _In_ _Post_invalid_ COMCAT_WRITE_JOB *pJob)
{
    LocalFree(pJob->pImplemented);
    LocalFree(pJob->pRequired);
    if (pJob->hDone)
        CloseHandle(pJob->hDone);
    LocalFree(pJob);
}

static
DWORD
WINAPI
ComCatWriteWorker(
    _In_ LPVOID pvParam)
{
    COMCAT_WRITE_JOB *pJob = (COMCAT_WRITE_JOB *)pvParam;
    HRESULT hrInit;

    hrInit = CoInitializeEx(NULL, COINIT_MULTITHREADED | COINIT_DISABLE_OLE1DDE);
    ComCatWriteAll(pJob->cImplemented, pJob->pImplemented,
                   pJob->cRequired, pJob->pRequired, pJob->bForce);
    if (SUCCEEDED(hrInit))
        CoUninitialize();

    if (pJob->hDone)
        SetEvent(pJob->hDone);

    ComCatFreeJob(pJob);
    return 0;
}

/*************************************************************************
 * SHWriteClassesOfCategories [SHELL32.882]
 */
EXTERN_C
HRESULT
WINAPI
ShellWriteClassesOfCategories(
    _In_ ULONG cImplemented,
    _In_reads_opt_(cImplemented) CATID *pImplemented,
    _In_ ULONG cRequired,
    _In_reads_opt_(cRequired) CATID *pRequired,
    _In_ BOOL bForceUpdate,
    _In_ BOOL bWait,
    _In_opt_ HANDLE hEvent)
{
    COMCAT_WRITE_JOB *pJob;
    HRESULT hr;

    if (bWait)
    {
        hr = ComCatWriteAll(cImplemented, pImplemented, cRequired, pRequired, bForceUpdate);
        if (hEvent)
            SetEvent(hEvent);
        return hr;
    }

    if (!ComCatValidLists(cImplemented, pImplemented, cRequired, pRequired))
        return E_INVALIDARG;

    pJob = (COMCAT_WRITE_JOB *)LocalAlloc(LPTR, sizeof(*pJob));
    if (!pJob)
        return E_OUTOFMEMORY;

    hr = ComCatCopyIds(cImplemented, pImplemented, &pJob->pImplemented);
    if (SUCCEEDED(hr))
        hr = ComCatCopyIds(cRequired, pRequired, &pJob->pRequired);
    if (FAILED(hr))
    {
        ComCatFreeJob(pJob);
        return hr;
    }

    pJob->cImplemented = cImplemented;
    pJob->cRequired = cRequired;
    pJob->bForce = bForceUpdate;
    if (hEvent)
    {
        DuplicateHandle(GetCurrentProcess(), hEvent, GetCurrentProcess(), &pJob->hDone,
                        0, FALSE, DUPLICATE_SAME_ACCESS);
    }

    /* The queued write reports nothing back to the caller */
    if (!QueueUserWorkItem(ComCatWriteWorker, pJob, WT_EXECUTEDEFAULT))
        ComCatFreeJob(pJob);

    return S_OK;
}
