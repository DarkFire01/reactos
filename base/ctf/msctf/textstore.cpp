/*
 * PROJECT:     ReactOS CTF
 * LICENSE:     LGPL-2.0-or-later (https://spdx.org/licenses/LGPL-2.0-or-later)
 * PURPOSE:     Text store msctf keeps for a context its owner supplies no store for
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"
#include <inputscope.h>

#include <wine/debug.h>
WINE_DEFAULT_DEBUG_CHANNEL(msctf);

DEFINE_GUID(GUID_PROP_MODEBIAS, 0x372e0716, 0x974f, 0x40ac, 0xa0, 0x88, 0x08, 0xcd, 0xc9, 0x2e, 0xbf, 0xbc);
DEFINE_GUID(TSATTRID_Font_FaceName, 0xb536aeb6, 0x053b, 0x4eb8, 0xb6, 0x5a, 0x50, 0xda, 0x1e, 0x81, 0xe7, 0x2e);
DEFINE_GUID(TSATTRID_Text_VerticalWriting, 0x6bba8195, 0x046f, 0x4ea9, 0xb3, 0x11, 0x97, 0xfd, 0x66, 0xc4, 0x27, 0x4b);
DEFINE_GUID(TSATTRID_Text_Orientation, 0x6bab707f, 0x8785, 0x4c39, 0x8b, 0x52, 0x96, 0xf8, 0x78, 0x30, 0x3f, 0xfb);

/* Cookie of the one context owner the store takes */
#define HOSTED_OWNER_COOKIE 1

/* Status bits of the owner the store reports; the top two are private to it */
#define HOSTED_DYNAMIC_FLAGS (TS_SD_READONLY | TS_SD_LOADING | TS_SD_INPUTPANEMANUALDISPLAYENABLE | 0xC0000000)
#define HOSTED_STATIC_FLAGS  TS_SS_TRANSITORY

/* Write lock bit of the TS_LF_ flags */
#define HOSTED_LOCK_WRITE    (TS_LF_READWRITE & ~TS_LF_READ)

class CHostedTextStore
    : public ITextStoreACP
    , public ITfSource
{
public:
    CHostedTextStore();
    virtual ~CHostedTextStore();

    // ** IUnknown methods **
    STDMETHODIMP QueryInterface(REFIID riid, void **ppvObj) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    // ** ITextStoreACP methods **
    STDMETHODIMP AdviseSink(
        _In_ REFIID riid,
        _In_ IUnknown *punk,
        _In_ DWORD dwMask) override;
    STDMETHODIMP UnadviseSink(_In_ IUnknown *punk) override;
    STDMETHODIMP RequestLock(
        _In_ DWORD dwLockFlags,
        _Out_ HRESULT *phrSession) override;
    STDMETHODIMP GetStatus(_Out_ TS_STATUS *pdcs) override;
    STDMETHODIMP QueryInsert(
        _In_ LONG acpTestStart,
        _In_ LONG acpTestEnd,
        _In_ ULONG cch,
        _Out_ LONG *pacpResultStart,
        _Out_ LONG *pacpResultEnd) override;
    STDMETHODIMP GetSelection(
        _In_ ULONG ulIndex,
        _In_ ULONG ulCount,
        _Out_ TS_SELECTION_ACP *pSelection,
        _Out_ ULONG *pcFetched) override;
    STDMETHODIMP SetSelection(
        _In_ ULONG ulCount,
        _In_ const TS_SELECTION_ACP *pSelection) override;
    STDMETHODIMP GetText(
        _In_ LONG acpStart,
        _In_ LONG acpEnd,
        _Out_ WCHAR *pchPlain,
        _In_ ULONG cchPlainReq,
        _Out_ ULONG *pcchPlainRet,
        _Out_ TS_RUNINFO *prgRunInfo,
        _In_ ULONG cRunInfoReq,
        _Out_ ULONG *pcRunInfoRet,
        _Out_ LONG *pacpNext) override;
    STDMETHODIMP SetText(
        _In_ DWORD dwFlags,
        _In_ LONG acpStart,
        _In_ LONG acpEnd,
        _In_ const WCHAR *pchText,
        _In_ ULONG cch,
        _Out_ TS_TEXTCHANGE *pChange) override;
    STDMETHODIMP GetFormattedText(
        _In_ LONG acpStart,
        _In_ LONG acpEnd,
        _Out_ IDataObject **ppDataObject) override;
    STDMETHODIMP GetEmbedded(
        _In_ LONG acpPos,
        _In_ REFGUID rguidService,
        _In_ REFIID riid,
        _Out_ IUnknown **ppunk) override;
    STDMETHODIMP QueryInsertEmbedded(
        _In_ const GUID *pguidService,
        _In_ const FORMATETC *pFormatEtc,
        _Out_ BOOL *pfInsertable) override;
    STDMETHODIMP InsertEmbedded(
        _In_ DWORD dwFlags,
        _In_ LONG acpStart,
        _In_ LONG acpEnd,
        _In_ IDataObject *pDataObject,
        _Out_ TS_TEXTCHANGE *pChange) override;
    STDMETHODIMP InsertTextAtSelection(
        _In_ DWORD dwFlags,
        _In_ const WCHAR *pchText,
        _In_ ULONG cch,
        _Out_ LONG *pacpStart,
        _Out_ LONG *pacpEnd,
        _Out_ TS_TEXTCHANGE *pChange) override;
    STDMETHODIMP InsertEmbeddedAtSelection(
        _In_ DWORD dwFlags,
        _In_ IDataObject *pDataObject,
        _Out_ LONG *pacpStart,
        _Out_ LONG *pacpEnd,
        _Out_ TS_TEXTCHANGE *pChange) override;
    STDMETHODIMP RequestSupportedAttrs(
        _In_ DWORD dwFlags,
        _In_ ULONG cFilterAttrs,
        _In_ const TS_ATTRID *paFilterAttrs) override;
    STDMETHODIMP RequestAttrsAtPosition(
        _In_ LONG acpPos,
        _In_ ULONG cFilterAttrs,
        _In_ const TS_ATTRID *paFilterAttrs,
        _In_ DWORD dwFlags) override;
    STDMETHODIMP RequestAttrsTransitioningAtPosition(
        _In_ LONG acpPos,
        _In_ ULONG cFilterAttrs,
        _In_ const TS_ATTRID *paFilterAttrs,
        _In_ DWORD dwFlags) override;
    STDMETHODIMP FindNextAttrTransition(
        _In_ LONG acpStart,
        _In_ LONG acpHalt,
        _In_ ULONG cFilterAttrs,
        _In_ const TS_ATTRID *paFilterAttrs,
        _In_ DWORD dwFlags,
        _Out_ LONG *pacpNext,
        _Out_ BOOL *pfFound,
        _Out_ LONG *plFoundOffset) override;
    STDMETHODIMP RetrieveRequestedAttrs(
        _In_ ULONG ulCount,
        _Out_ TS_ATTRVAL *paAttrVals,
        _Out_ ULONG *pcFetched) override;
    STDMETHODIMP GetEndACP(_Out_ LONG *pacp) override;
    STDMETHODIMP GetActiveView(_Out_ TsViewCookie *pvcView) override;
    STDMETHODIMP GetACPFromPoint(
        _In_ TsViewCookie vcView,
        _In_ const POINT *ptScreen,
        _In_ DWORD dwFlags,
        _Out_ LONG *pacp) override;
    STDMETHODIMP GetTextExt(
        _In_ TsViewCookie vcView,
        _In_ LONG acpStart,
        _In_ LONG acpEnd,
        _Out_ RECT *prc,
        _Out_ BOOL *pfClipped) override;
    STDMETHODIMP GetScreenExt(
        _In_ TsViewCookie vcView,
        _Out_ RECT *prc) override;
    STDMETHODIMP GetWnd(
        _In_ TsViewCookie vcView,
        _Out_ HWND *phwnd) override;

    // ** ITfSource methods **
    STDMETHODIMP AdviseSink(
        _In_ REFIID riid,
        _In_ IUnknown *punk,
        _Out_ DWORD *pdwCookie) override;
    STDMETHODIMP UnadviseSink(_In_ DWORD dwCookie) override;

protected:
    VOID ClearAttrs();
    HRESULT AddAttr(
        _In_ REFGUID rguidAttr,
        _In_ const VARIANT *pValue);
    BOOL IsOwnerReadOnly();

    LONG m_cRefs;
    ITextStoreACPSink *m_pSink;
    ITfContextOwner *m_pOwner;

    WCHAR *m_pText;
    LONG m_cchText;
    TS_SELECTION_ACP m_selection;

    /* Flags of the lock being held, 0 when there is none */
    DWORD m_lockFlags;
    /* A write lock was asked for during a read lock */
    BOOL m_writePending;

    /* Attribute values the last request collected */
    TS_ATTRVAL *m_pAttrs;
    ULONG m_cAttrs;
    ULONG m_cAttrsMax;
};

/**
 * @brief Moves a selection anchor for text that replaced [acpStart, acpEnd)
 * with cchNew characters. An insertion right at the anchor pushes only the end.
 */
static
LONG
MoveAnchorForEdit(
    _In_ LONG acpStart,
    _In_ LONG acpEnd,
    _In_ LONG cchNew,
    _In_ LONG acpAnchor,
    _In_ BOOL fEndAnchor)
{
    LONG delta = cchNew - (acpEnd - acpStart);

    if (acpAnchor < acpStart || delta == 0)
        return acpAnchor;

    if (acpStart == acpAnchor && acpEnd == acpAnchor)
        return fEndAnchor ? acpAnchor + delta : acpAnchor;

    if (acpAnchor >= acpEnd)
        return acpAnchor + delta;

    /* Inside the replaced text: growth leaves it, shrinking pulls it in */
    if (delta > 0)
        return acpAnchor;
    return min(acpAnchor, acpEnd + delta);
}

CHostedTextStore::CHostedTextStore()
    : m_cRefs(1)
    , m_pSink(NULL)
    , m_pOwner(NULL)
    , m_pText(NULL)
    , m_cchText(0)
    , m_lockFlags(0)
    , m_writePending(FALSE)
    , m_pAttrs(NULL)
    , m_cAttrs(0)
    , m_cAttrsMax(0)
{
    ZeroMemory(&m_selection, sizeof(m_selection));
}

CHostedTextStore::~CHostedTextStore()
{
    ClearAttrs();
    cicMemFree(m_pAttrs);
    cicMemFree(m_pText);

    if (m_pOwner)
        m_pOwner->Release();
    if (m_pSink)
        m_pSink->Release();
}

STDMETHODIMP CHostedTextStore::QueryInterface(REFIID riid, void **ppvObj)
{
    IUnknown *pUnk = NULL;

    if (!ppvObj)
        return E_POINTER;

    if (riid == IID_IUnknown || riid == IID_ITextStoreACP)
        pUnk = static_cast<ITextStoreACP *>(this);
    else if (riid == IID_ITfSource)
        pUnk = static_cast<ITfSource *>(this);

    *ppvObj = pUnk;
    if (!pUnk)
        return E_NOINTERFACE;

    pUnk->AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG) CHostedTextStore::AddRef()
{
    return ::InterlockedIncrement(&m_cRefs);
}

STDMETHODIMP_(ULONG) CHostedTextStore::Release()
{
    ULONG ret = ::InterlockedDecrement(&m_cRefs);
    if (!ret)
        delete this;
    return ret;
}

STDMETHODIMP CHostedTextStore::AdviseSink(
    _In_ REFIID riid,
    _In_ IUnknown *punk,
    _In_ DWORD dwMask)
{
    ITextStoreACPSink *pSink;

    if (!punk)
        return E_INVALIDARG;
    if (riid != IID_ITextStoreACPSink)
        return E_INVALIDARG;

    if (FAILED(punk->QueryInterface(IID_ITextStoreACPSink, (void **)&pSink)))
        return E_NOINTERFACE;

    /* The context is the only sink; advising it again just updates the mask */
    if (m_pSink && m_pSink != pSink)
    {
        pSink->Release();
        return CONNECT_E_ADVISELIMIT;
    }

    if (m_pSink)
        m_pSink->Release();
    m_pSink = pSink;
    return S_OK;
}

STDMETHODIMP CHostedTextStore::UnadviseSink(_In_ IUnknown *punk)
{
    if (m_pSink)
    {
        m_pSink->Release();
        m_pSink = NULL;
    }
    return S_OK;
}

STDMETHODIMP CHostedTextStore::RequestLock(
    _In_ DWORD dwLockFlags,
    _Out_ HRESULT *phrSession)
{
    if (!phrSession)
        return E_INVALIDARG;

    if (m_lockFlags)
    {
        /* Only an async write wanted during a read lock waits for it */
        if ((dwLockFlags & (TS_LF_SYNC | HOSTED_LOCK_WRITE)) == HOSTED_LOCK_WRITE &&
            !(m_lockFlags & HOSTED_LOCK_WRITE))
        {
            m_writePending = TRUE;
            *phrSession = TS_S_ASYNC;
            return S_OK;
        }

        *phrSession = E_UNEXPECTED;
        return E_UNEXPECTED;
    }

    if (!m_pSink)
    {
        *phrSession = E_UNEXPECTED;
        return S_OK;
    }

    m_lockFlags = dwLockFlags;
    *phrSession = m_pSink->OnLockGranted(dwLockFlags);

    if (m_writePending)
    {
        m_writePending = FALSE;
        m_lockFlags = TS_LF_READWRITE;
        if (m_pSink)
            m_pSink->OnLockGranted(TS_LF_READWRITE);
    }

    m_lockFlags = 0;
    return S_OK;
}

STDMETHODIMP CHostedTextStore::GetStatus(_Out_ TS_STATUS *pdcs)
{
    HRESULT hr;

    if (!pdcs)
        return E_INVALIDARG;

    if (!m_pOwner)
    {
        ZeroMemory(pdcs, sizeof(*pdcs));
        return S_OK;
    }

    /* TF_STATUS and TS_STATUS share their layout */
    hr = m_pOwner->GetStatus((TF_STATUS *)pdcs);
    if (hr != S_OK)
    {
        ZeroMemory(pdcs, sizeof(*pdcs));
        return hr;
    }

    pdcs->dwDynamicFlags &= HOSTED_DYNAMIC_FLAGS;
    pdcs->dwStaticFlags &= HOSTED_STATIC_FLAGS;
    return S_OK;
}

STDMETHODIMP CHostedTextStore::QueryInsert(
    _In_ LONG acpTestStart,
    _In_ LONG acpTestEnd,
    _In_ ULONG cch,
    _Out_ LONG *pacpResultStart,
    _Out_ LONG *pacpResultEnd)
{
    if (!pacpResultStart || !pacpResultEnd)
        return E_INVALIDARG;

    *pacpResultStart = acpTestStart;
    *pacpResultEnd = acpTestEnd;
    return S_OK;
}

STDMETHODIMP CHostedTextStore::GetSelection(
    _In_ ULONG ulIndex,
    _In_ ULONG ulCount,
    _Out_ TS_SELECTION_ACP *pSelection,
    _Out_ ULONG *pcFetched)
{
    if (!pcFetched)
        return E_INVALIDARG;
    *pcFetched = 0;

    /* There is a single selection, slot 1 exists but stays empty */
    if (ulIndex != 0 && ulIndex != 1 && ulIndex != TS_DEFAULT_SELECTION)
        return E_INVALIDARG;
    if (ulCount == 0 || ulIndex == 1)
        return S_OK;
    if (!pSelection)
        return E_INVALIDARG;

    *pSelection = m_selection;
    *pcFetched = 1;
    return S_OK;
}

STDMETHODIMP CHostedTextStore::SetSelection(
    _In_ ULONG ulCount,
    _In_ const TS_SELECTION_ACP *pSelection)
{
    if (ulCount > 1)
        return E_FAIL;
    if (ulCount == 0)
        return S_OK;
    if (!pSelection)
        return E_INVALIDARG;
    if (pSelection->acpEnd > m_cchText)
        return TS_E_INVALIDPOS;

    m_selection = *pSelection;
    return S_OK;
}

STDMETHODIMP CHostedTextStore::GetText(
    _In_ LONG acpStart,
    _In_ LONG acpEnd,
    _Out_ WCHAR *pchPlain,
    _In_ ULONG cchPlainReq,
    _Out_ ULONG *pcchPlainRet,
    _Out_ TS_RUNINFO *prgRunInfo,
    _In_ ULONG cRunInfoReq,
    _Out_ ULONG *pcRunInfoRet,
    _Out_ LONG *pacpNext)
{
    LONG cchCopy;

    if (!pcchPlainRet || !pcRunInfoRet || !pacpNext)
        return E_INVALIDARG;

    *pcchPlainRet = 0;
    *pcRunInfoRet = 0;
    *pacpNext = acpStart;

    if (acpStart < 0 || acpStart > m_cchText)
        return TS_E_INVALIDPOS;

    /* An end before the start means the end of the text */
    if (acpEnd < acpStart)
        acpEnd = m_cchText;

    cchCopy = acpEnd - acpStart;
    if (cchPlainReq && (ULONG)cchCopy > cchPlainReq)
        cchCopy = (LONG)cchPlainReq;
    cchCopy = min(cchCopy, m_cchText - acpStart);

    if (cRunInfoReq && cchCopy && prgRunInfo)
    {
        prgRunInfo->uCount = cchCopy;
        prgRunInfo->type = TS_RT_PLAIN;
        *pcRunInfoRet = 1;
    }

    if (cchPlainReq && pchPlain)
    {
        *pcchPlainRet = cchCopy;
        CopyMemory(pchPlain, m_pText + acpStart, cchCopy * sizeof(WCHAR));
    }

    *pacpNext = acpStart + cchCopy;
    return S_OK;
}

BOOL CHostedTextStore::IsOwnerReadOnly()
{
    TF_STATUS status;

    if (!m_pOwner)
        return FALSE;
    if (m_pOwner->GetStatus(&status) != S_OK)
        return FALSE;
    return (status.dwDynamicFlags & TF_SD_READONLY) != 0;
}

STDMETHODIMP CHostedTextStore::SetText(
    _In_ DWORD dwFlags,
    _In_ LONG acpStart,
    _In_ LONG acpEnd,
    _In_ const WCHAR *pchText,
    _In_ ULONG cch,
    _Out_ TS_TEXTCHANGE *pChange)
{
    LONG cchRemoved, cchNew;
    WCHAR *pNewText;

    if (acpStart < 0 || acpEnd < acpStart || acpEnd > m_cchText)
        return TS_E_INVALIDPOS;
    if (!pChange || (cch && !pchText))
        return E_INVALIDARG;
    if (IsOwnerReadOnly())
        return TS_E_READONLY;

    cchRemoved = acpEnd - acpStart;
    cchNew = m_cchText - cchRemoved + (LONG)cch;

    if (cchNew > m_cchText)
    {
        pNewText = (WCHAR *)cicMemReAlloc(m_pText, cchNew * sizeof(WCHAR));
        if (!pNewText)
            return E_OUTOFMEMORY;
        m_pText = pNewText;
    }

    /* Slide the tail to its new place, then drop the new text in */
    MoveMemory(m_pText + acpStart + cch,
               m_pText + acpEnd,
               (m_cchText - acpEnd) * sizeof(WCHAR));
    if (cch)
        CopyMemory(m_pText + acpStart, pchText, cch * sizeof(WCHAR));
    m_cchText = cchNew;

    if (m_cchText == 0)
    {
        cicMemFree(m_pText);
        m_pText = NULL;
    }

    pChange->acpStart = acpStart;
    pChange->acpOldEnd = acpEnd;
    pChange->acpNewEnd = acpStart + (LONG)cch;

    m_selection.acpStart = MoveAnchorForEdit(acpStart, acpEnd, (LONG)cch, m_selection.acpStart, FALSE);
    m_selection.acpEnd = MoveAnchorForEdit(acpStart, acpEnd, (LONG)cch, m_selection.acpEnd, TRUE);
    return S_OK;
}

STDMETHODIMP CHostedTextStore::GetFormattedText(
    _In_ LONG acpStart,
    _In_ LONG acpEnd,
    _Out_ IDataObject **ppDataObject)
{
    return E_NOTIMPL;
}

STDMETHODIMP CHostedTextStore::GetEmbedded(
    _In_ LONG acpPos,
    _In_ REFGUID rguidService,
    _In_ REFIID riid,
    _Out_ IUnknown **ppunk)
{
    return E_NOTIMPL;
}

STDMETHODIMP CHostedTextStore::QueryInsertEmbedded(
    _In_ const GUID *pguidService,
    _In_ const FORMATETC *pFormatEtc,
    _Out_ BOOL *pfInsertable)
{
    if (!pfInsertable)
        return E_INVALIDARG;
    *pfInsertable = FALSE;
    return S_OK;
}

STDMETHODIMP CHostedTextStore::InsertEmbedded(
    _In_ DWORD dwFlags,
    _In_ LONG acpStart,
    _In_ LONG acpEnd,
    _In_ IDataObject *pDataObject,
    _Out_ TS_TEXTCHANGE *pChange)
{
    return E_NOTIMPL;
}

STDMETHODIMP CHostedTextStore::InsertTextAtSelection(
    _In_ DWORD dwFlags,
    _In_ const WCHAR *pchText,
    _In_ ULONG cch,
    _Out_ LONG *pacpStart,
    _Out_ LONG *pacpEnd,
    _Out_ TS_TEXTCHANGE *pChange)
{
    HRESULT hr;

    if (!pacpStart || !pacpEnd)
        return E_INVALIDARG;

    if (!(dwFlags & TS_IAS_QUERYONLY))
    {
        *pacpStart = -1;
        *pacpEnd = -1;

        hr = SetText(0, m_selection.acpStart, m_selection.acpEnd, pchText, cch, pChange);
        if (FAILED(hr))
            return hr;
    }

    *pacpStart = m_selection.acpStart;
    *pacpEnd = m_selection.acpEnd;
    return S_OK;
}

STDMETHODIMP CHostedTextStore::InsertEmbeddedAtSelection(
    _In_ DWORD dwFlags,
    _In_ IDataObject *pDataObject,
    _Out_ LONG *pacpStart,
    _Out_ LONG *pacpEnd,
    _Out_ TS_TEXTCHANGE *pChange)
{
    return E_NOTIMPL;
}

VOID CHostedTextStore::ClearAttrs()
{
    ULONG i;

    for (i = 0; i < m_cAttrs; i++)
        VariantClear(&m_pAttrs[i].varValue);
    m_cAttrs = 0;
}

HRESULT CHostedTextStore::AddAttr(
    _In_ REFGUID rguidAttr,
    _In_ const VARIANT *pValue)
{
    TS_ATTRVAL *pAttrs;
    ULONG cMax;

    if (m_cAttrs == m_cAttrsMax)
    {
        cMax = m_cAttrsMax ? m_cAttrsMax * 2 : 4;
        pAttrs = (TS_ATTRVAL *)cicMemReAlloc(m_pAttrs, cMax * sizeof(*pAttrs));
        if (!pAttrs)
            return E_OUTOFMEMORY;
        m_pAttrs = pAttrs;
        m_cAttrsMax = cMax;
    }

    /* The store takes over the value as it is */
    m_pAttrs[m_cAttrs].idAttr = rguidAttr;
    m_pAttrs[m_cAttrs].dwOverlapId = 0;
    m_pAttrs[m_cAttrs].varValue = *pValue;
    m_cAttrs++;
    return S_OK;
}

STDMETHODIMP CHostedTextStore::RequestSupportedAttrs(
    _In_ DWORD dwFlags,
    _In_ ULONG cFilterAttrs,
    _In_ const TS_ATTRID *paFilterAttrs)
{
    VARIANT value;
    ULONG i;
    HRESULT hr;

    ClearAttrs();

    if ((dwFlags & TS_ATTR_FIND_WANT_VALUE) && !m_pOwner)
        return E_FAIL;
    if (cFilterAttrs && !paFilterAttrs)
        return E_INVALIDARG;

    for (i = 0; i < cFilterAttrs; i++)
    {
        const TS_ATTRID &attr = paFilterAttrs[i];

        VariantInit(&value);

        if (dwFlags & TS_ATTR_FIND_WANT_VALUE)
        {
            if (FAILED(m_pOwner->GetAttribute(attr, &value)))
            {
                ClearAttrs();
                return E_FAIL;
            }
        }
        else
        {
            /* Without values, only the attributes the store knows report their type */
            if (attr == GUID_PROP_MODEBIAS || attr == TSATTRID_Text_Orientation)
                V_VT(&value) = VT_I4;
            else if (attr == TSATTRID_Text_VerticalWriting)
                V_VT(&value) = VT_BOOL;
            else if (attr == TSATTRID_Font_FaceName)
                V_VT(&value) = VT_BSTR;
            else if (attr == GUID_PROP_INPUTSCOPE)
                V_VT(&value) = VT_UNKNOWN;
        }

        if (V_VT(&value) == VT_EMPTY)
            continue;

        hr = AddAttr(attr, &value);
        if (FAILED(hr))
        {
            VariantClear(&value);
            return hr;
        }
    }

    return S_OK;
}

STDMETHODIMP CHostedTextStore::RequestAttrsAtPosition(
    _In_ LONG acpPos,
    _In_ ULONG cFilterAttrs,
    _In_ const TS_ATTRID *paFilterAttrs,
    _In_ DWORD dwFlags)
{
    VARIANT value;
    ULONG i;
    HRESULT hr;

    ClearAttrs();

    if (!m_pOwner)
        return E_FAIL;
    if (cFilterAttrs && !paFilterAttrs)
        return E_INVALIDARG;

    /* The whole document carries the attributes of its owner */
    for (i = 0; i < cFilterAttrs; i++)
    {
        VariantInit(&value);
        if (FAILED(m_pOwner->GetAttribute(paFilterAttrs[i], &value)))
        {
            ClearAttrs();
            return E_FAIL;
        }

        if (V_VT(&value) == VT_EMPTY)
            continue;

        hr = AddAttr(paFilterAttrs[i], &value);
        if (FAILED(hr))
        {
            VariantClear(&value);
            return hr;
        }
    }

    return S_OK;
}

STDMETHODIMP CHostedTextStore::RequestAttrsTransitioningAtPosition(
    _In_ LONG acpPos,
    _In_ ULONG cFilterAttrs,
    _In_ const TS_ATTRID *paFilterAttrs,
    _In_ DWORD dwFlags)
{
    /* Attributes never change within the document */
    ClearAttrs();
    return S_OK;
}

STDMETHODIMP CHostedTextStore::FindNextAttrTransition(
    _In_ LONG acpStart,
    _In_ LONG acpHalt,
    _In_ ULONG cFilterAttrs,
    _In_ const TS_ATTRID *paFilterAttrs,
    _In_ DWORD dwFlags,
    _Out_ LONG *pacpNext,
    _Out_ BOOL *pfFound,
    _Out_ LONG *plFoundOffset)
{
    if (!pacpNext || !pfFound)
        return E_INVALIDARG;

    *pacpNext = acpHalt;
    *pfFound = FALSE;
    return S_OK;
}

STDMETHODIMP CHostedTextStore::RetrieveRequestedAttrs(
    _In_ ULONG ulCount,
    _Out_ TS_ATTRVAL *paAttrVals,
    _Out_ ULONG *pcFetched)
{
    ULONG i;

    if (!pcFetched || (ulCount && !paAttrVals))
        return E_INVALIDARG;

    for (i = 0; i < ulCount && i < m_cAttrs; i++)
    {
        paAttrVals[i].idAttr = m_pAttrs[i].idAttr;
        paAttrVals[i].dwOverlapId = 0;
        VariantInit(&paAttrVals[i].varValue);
        VariantCopy(&paAttrVals[i].varValue, &m_pAttrs[i].varValue);
    }
    *pcFetched = i;

    /* A request is answered once */
    ClearAttrs();
    return S_OK;
}

STDMETHODIMP CHostedTextStore::GetEndACP(_Out_ LONG *pacp)
{
    if (!pacp)
        return E_INVALIDARG;
    *pacp = m_cchText;
    return S_OK;
}

STDMETHODIMP CHostedTextStore::GetActiveView(_Out_ TsViewCookie *pvcView)
{
    if (!pvcView)
        return E_INVALIDARG;
    *pvcView = 0;
    return S_OK;
}

STDMETHODIMP CHostedTextStore::GetACPFromPoint(
    _In_ TsViewCookie vcView,
    _In_ const POINT *ptScreen,
    _In_ DWORD dwFlags,
    _Out_ LONG *pacp)
{
    if (!m_pOwner)
        return E_FAIL;
    return m_pOwner->GetACPFromPoint(ptScreen, dwFlags, pacp);
}

STDMETHODIMP CHostedTextStore::GetTextExt(
    _In_ TsViewCookie vcView,
    _In_ LONG acpStart,
    _In_ LONG acpEnd,
    _Out_ RECT *prc,
    _Out_ BOOL *pfClipped)
{
    if (!m_pOwner)
        return E_FAIL;
    return m_pOwner->GetTextExt(acpStart, acpEnd, prc, pfClipped);
}

STDMETHODIMP CHostedTextStore::GetScreenExt(
    _In_ TsViewCookie vcView,
    _Out_ RECT *prc)
{
    if (!m_pOwner)
        return E_FAIL;
    return m_pOwner->GetScreenExt(prc);
}

STDMETHODIMP CHostedTextStore::GetWnd(
    _In_ TsViewCookie vcView,
    _Out_ HWND *phwnd)
{
    if (!phwnd)
        return E_INVALIDARG;
    *phwnd = NULL;

    if (!m_pOwner)
        return E_FAIL;
    return m_pOwner->GetWnd(phwnd);
}

STDMETHODIMP CHostedTextStore::AdviseSink(
    _In_ REFIID riid,
    _In_ IUnknown *punk,
    _Out_ DWORD *pdwCookie)
{
    ITfContextOwner *pOwner;
    HRESULT hr;

    if (!punk || !pdwCookie)
        return E_POINTER;
    *pdwCookie = 0;

    if (riid != IID_ITfContextOwner)
        return E_UNEXPECTED;
    if (m_pOwner)
        return CONNECT_E_ADVISELIMIT;

    hr = punk->QueryInterface(IID_ITfContextOwner, (void **)&pOwner);
    if (FAILED(hr))
        return hr;

    m_pOwner = pOwner;
    *pdwCookie = HOSTED_OWNER_COOKIE;
    return S_OK;
}

STDMETHODIMP CHostedTextStore::UnadviseSink(_In_ DWORD dwCookie)
{
    if (dwCookie != HOSTED_OWNER_COOKIE || !m_pOwner)
        return E_FAIL;

    m_pOwner->Release();
    m_pOwner = NULL;
    return S_OK;
}

////////////////////////////////////////////////////////////////////////////

EXTERN_C
HRESULT
HostedTextStore_Constructor(
    _Out_ ITextStoreACP **ppStore)
{
    *ppStore = new(cicNoThrow) CHostedTextStore();
    return *ppStore ? S_OK : E_OUTOFMEMORY;
}
