/*
 * PROJECT:     shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     System image list lookups used by the Windows 10 and 11 explorer
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"

WINE_DEFAULT_DEBUG_CHANNEL(shell);

/* Task owner ID the icon extraction tasks are queued under */
static const GUID TOID_ShellIconExtract =
    { 0x379a1c89, 0x027f, 0x473f, { 0xac, 0x1d, 0xb9, 0x23, 0xdc, 0x31, 0xe6, 0x5b } };

/* Resolve the icon without extracting it */
#define SHELL_GIL_NOEXTRACT     0x4000

#ifndef GIL_CHECKSHIELD
#define GIL_CHECKSHIELD         0x0200
#endif

/* IRunnableTask states and the default scheduler priority from shobjidl */
#ifndef IRTIR_TASK_NOT_RUNNING
#define IRTIR_TASK_NOT_RUNNING  0
#define IRTIR_TASK_RUNNING      1
#define IRTIR_TASK_SUSPENDED    2
#define IRTIR_TASK_PENDING      3
#define IRTIR_TASK_FINISHED     4
#endif

#ifndef ITSAT_DEFAULT_PRIORITY
#define ITSAT_DEFAULT_PRIORITY  0x10000000
#endif

/* Largest icon size the shell keeps a list for */
#define SHELL_JUMBO_ICON_SIZE   256

typedef VOID (CALLBACK *PFN_SHELL_ICON_DONE)(PVOID pvData, PVOID pvHint, INT iIndex, INT iOpenIndex);

/* Request block passed by explorer to SHMapIDListToSystemImageListIndexAsync2 */
typedef struct _SHELL_ICON_REQUEST
{
    IShellTaskScheduler *pScheduler;
    IShellFolder *pFolder;
    LPCITEMIDLIST pidlChild;
    PFN_SHELL_ICON_DONE pfnDone;
    PVOID pvData;
    PVOID pvHint;
    UINT uFlags;
} SHELL_ICON_REQUEST;

static
INT
ShellDefaultDocumentIndex(VOID)
{
    INT iIndex = SIC_GetIconIndex(swShell32Name, -IDI_SHELL_FILE, 0);

    return (iIndex == INVALID_INDEX) ? 0 : iIndex;
}

/*
 * Resolves the system image list index of one item. IShellIcon answers first;
 * otherwise the item's extractor is asked, unless the caller cannot wait.
 */
static
HRESULT
ShellItemIconIndex(
    _In_ IShellFolder *psf,
    _In_opt_ IShellIcon *psi,
    _In_opt_ LPCITEMIDLIST pidl,
    _In_ UINT uFlags,
    _Out_ INT *piIndex)
{
    CComPtr<IExtractIconW> pExtract;
    WCHAR szIconFile[MAX_PATH];
    INT iSource = 0;
    UINT uOutFlags = 0;
    HRESULT hr;

    *piIndex = INVALID_INDEX;
    if (psi)
    {
        hr = psi->GetIconOf(pidl, uFlags, piIndex);
        if (*piIndex != INVALID_INDEX)
        {
            if (hr == S_OK || hr == E_PENDING)
                return hr;
        }
    }

    *piIndex = ShellDefaultDocumentIndex();
    if (uFlags & SHELL_GIL_NOEXTRACT)
        return E_PENDING;

    hr = psf->GetUIObjectOf(NULL, pidl ? 1 : 0, pidl ? &pidl : NULL, IID_IExtractIconW, NULL, (void **)&pExtract);
    if (FAILED(hr) || !pExtract)
    {
        if (pidl && (uFlags & GIL_ASYNC))
            return E_PENDING;
        return FAILED(hr) ? hr : E_FAIL;
    }

    hr = pExtract->GetIconLocation((uFlags | GIL_FORSHELL) & ~GIL_FORSHORTCUT,
                                   szIconFile, _countof(szIconFile), &iSource, &uOutFlags);
    if (hr == E_PENDING)
        return E_PENDING;
    if (FAILED(hr))
        return hr;

    *piIndex = SIC_GetIconIndex(szIconFile, iSource, uFlags & GIL_FORSHORTCUT);
    if (*piIndex == INVALID_INDEX)
    {
        *piIndex = ShellDefaultDocumentIndex();
        return E_FAIL;
    }
    return S_OK;
}

/* Fills the open index first; the closed index is only looked up if that worked */
static
HRESULT
ShellMapIconPair(
    _In_ IShellFolder *psf,
    _In_opt_ LPCITEMIDLIST pidl,
    _In_ UINT uFlags,
    _Out_opt_ INT *piIndex,
    _Out_opt_ INT *piOpenIndex)
{
    CComPtr<IShellIcon> pIcon;
    HRESULT hr = S_OK;

    psf->QueryInterface(IID_PPV_ARG(IShellIcon, &pIcon));

    if (piOpenIndex)
        hr = ShellItemIconIndex(psf, pIcon, pidl, uFlags | GIL_OPENICON, piOpenIndex);

    if (piIndex)
    {
        if (FAILED(hr))
            *piIndex = INVALID_INDEX;
        else
            hr = ShellItemIconIndex(psf, pIcon, pidl, uFlags, piIndex);
    }
    return hr;
}

/*************************************************************************
 * SHMapIDListToSystemImageListIndex        [SHELL32.790]
 */
EXTERN_C
HRESULT
WINAPI
SHMapIDListToSystemImageListIndex(
    _In_ IShellFolder *psf,
    _In_ LPCITEMIDLIST pidl,
    _Out_opt_ INT *piIndex,
    _Out_opt_ INT *piOpenIndex)
{
    return ShellMapIconPair(psf, pidl, 0, piIndex, piOpenIndex);
}

/*************************************************************************
 * SHIconIndexFromPIDL        [SHELL32.873]
 */
EXTERN_C
HRESULT
WINAPI
SHIconIndexFromPIDL(
    _In_ IShellFolder *psf,
    _In_opt_ LPCITEMIDLIST pidl,
    _In_ UINT uFlags,
    _Out_ INT *piIndex)
{
    CComPtr<IShellIcon> pIcon;

    psf->QueryInterface(IID_PPV_ARG(IShellIcon, &pIcon));
    return ShellItemIconIndex(psf, pIcon, pidl, uFlags, piIndex);
}

/* Background task that resolves the icons and reports them to the caller */
class CShellIconTask :
    public CComObjectRootEx<CComMultiThreadModel>,
    public IRunnableTask
{
private:
    CComHeapPtr<ITEMIDLIST> m_pidlFull;
    PFN_SHELL_ICON_DONE m_pfnDone;
    PVOID m_pvData;
    PVOID m_pvHint;
    UINT m_uFlags;
    BOOL m_bWantOpen;
    BOOL m_bOwesCallback;
    LONG m_lState;

public:
    CShellIconTask() :
        m_pfnDone(NULL),
        m_pvData(NULL),
        m_pvHint(NULL),
        m_uFlags(0),
        m_bWantOpen(FALSE),
        m_bOwesCallback(FALSE),
        m_lState(IRTIR_TASK_NOT_RUNNING)
    {
    }

    ~CShellIconTask()
    {
        /* A task that never ran still reports, with no icon */
        if (m_bOwesCallback && m_pfnDone)
            m_pfnDone(m_pvData, m_pvHint, INVALID_INDEX, INVALID_INDEX);
    }

    HRESULT
    Initialize(
        _In_ IShellFolder *psf,
        _In_ LPCITEMIDLIST pidl,
        _In_ BOOL bWantOpen,
        _In_ PFN_SHELL_ICON_DONE pfnDone,
        _In_opt_ PVOID pvData,
        _In_opt_ PVOID pvHint,
        _In_ UINT uFlags)
    {
        CComHeapPtr<ITEMIDLIST> pidlFolder;
        HRESULT hr;

        hr = SHGetIDListFromObject(psf, &pidlFolder);
        if (FAILED(hr))
            return hr;

        m_pidlFull.Attach(ILCombine(pidlFolder, pidl));
        if (!m_pidlFull)
            return E_OUTOFMEMORY;

        m_pfnDone = pfnDone;
        m_pvData = pvData;
        m_pvHint = pvHint;
        m_uFlags = uFlags;
        m_bWantOpen = bWantOpen;
        m_bOwesCallback = TRUE;
        return S_OK;
    }

    VOID
    CancelCallback()
    {
        m_bOwesCallback = FALSE;
    }

    STDMETHODIMP
    Run() override
    {
        CComPtr<IShellFolder> pParent;
        LPCITEMIDLIST pidlLast = NULL;
        INT iIndex = INVALID_INDEX, iOpenIndex = INVALID_INDEX;

        if (InterlockedCompareExchange(&m_lState, IRTIR_TASK_RUNNING, IRTIR_TASK_NOT_RUNNING) !=
            IRTIR_TASK_NOT_RUNNING)
        {
            return E_FAIL;
        }

        if (SUCCEEDED(SHBindToParent(m_pidlFull, IID_PPV_ARG(IShellFolder, &pParent), &pidlLast)))
            ShellMapIconPair(pParent, pidlLast, m_uFlags, &iIndex, m_bWantOpen ? &iOpenIndex : NULL);

        m_pfnDone(m_pvData, m_pvHint, iIndex, iOpenIndex);
        m_bOwesCallback = FALSE;
        InterlockedExchange(&m_lState, IRTIR_TASK_FINISHED);
        return S_OK;
    }

    STDMETHODIMP
    Kill(
        _In_ BOOL bWait) override
    {
        UNREFERENCED_PARAMETER(bWait);
        return E_NOTIMPL;
    }

    STDMETHODIMP
    Suspend() override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP
    Resume() override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP_(ULONG)
    IsRunning() override
    {
        return (ULONG)m_lState;
    }

    DECLARE_NOT_AGGREGATABLE(CShellIconTask)
    DECLARE_PROTECT_FINAL_CONSTRUCT()

    BEGIN_COM_MAP(CShellIconTask)
        COM_INTERFACE_ENTRY_IID(IID_IRunnableTask, IRunnableTask)
    END_COM_MAP()
};

/*************************************************************************
 * SHMapIDListToSystemImageListIndexAsync2        [SHELL32.792]
 */
EXTERN_C
HRESULT
WINAPI
SHMapIDListToSystemImageListIndexAsync2(
    _In_ const SHELL_ICON_REQUEST *pRequest,
    _Out_opt_ INT *piIndex,
    _Out_opt_ INT *piOpenIndex)
{
    CComPtr<IShellIcon> pIcon;
    HRESULT hrIndex = S_OK, hrOpen = S_OK;
    BOOL bCanDefer = pRequest->pfnDone && pRequest->pScheduler;

    pRequest->pFolder->QueryInterface(IID_PPV_ARG(IShellIcon, &pIcon));

    if (piIndex)
    {
        hrIndex = ShellItemIconIndex(pRequest->pFolder, pIcon, pRequest->pidlChild,
                                     pRequest->uFlags | GIL_ASYNC, piIndex);
    }
    if (piOpenIndex)
    {
        hrOpen = ShellItemIconIndex(pRequest->pFolder, pIcon, pRequest->pidlChild,
                                    pRequest->uFlags | GIL_ASYNC | GIL_OPENICON, piOpenIndex);
    }

    if (SUCCEEDED(hrIndex) && SUCCEEDED(hrOpen))
        return S_OK;

    /* Anything still pending is finished by a queued task */
    if ((SUCCEEDED(hrIndex) || hrIndex == E_PENDING) &&
        (SUCCEEDED(hrOpen) || hrOpen == E_PENDING) &&
        bCanDefer)
    {
        CComPtr<IRunnableTask> pTask;
        CComObject<CShellIconTask> *pIconTask;
        HRESULT hr;

        hr = CComObject<CShellIconTask>::CreateInstance(&pIconTask);
        if (FAILED(hr))
            return hr;

        pTask = pIconTask;
        hr = pIconTask->Initialize(pRequest->pFolder, pRequest->pidlChild, piOpenIndex != NULL,
                                   pRequest->pfnDone, pRequest->pvData, pRequest->pvHint, pRequest->uFlags);
        if (FAILED(hr))
        {
            pIconTask->CancelCallback();
            return hr;
        }

        hr = pRequest->pScheduler->AddTask(pTask, TOID_ShellIconExtract, 0, ITSAT_DEFAULT_PRIORITY);
        if (FAILED(hr))
        {
            pIconTask->CancelCallback();
            return hr;
        }
        return E_PENDING;
    }

    if (!bCanDefer)
        return E_FAIL;
    if (SUCCEEDED(hrIndex) || hrIndex == E_PENDING)
        hrIndex = hrOpen;
    return hrIndex;
}

/*************************************************************************
 * SHMapIDListToSystemImageListIndexAsync        [SHELL32.787]
 */
EXTERN_C
HRESULT
WINAPI
SHMapIDListToSystemImageListIndexAsync(
    _In_opt_ IShellTaskScheduler *pts,
    _In_ IShellFolder *psf,
    _In_ LPCITEMIDLIST pidl,
    _In_opt_ PFN_SHELL_ICON_DONE pfnDone,
    _In_opt_ PVOID pvData,
    _In_opt_ PVOID pvHint,
    _Out_opt_ INT *piIndex,
    _Out_opt_ INT *piOpenIndex)
{
    SHELL_ICON_REQUEST Request;

    Request.pScheduler = pts;
    Request.pFolder = psf;
    Request.pidlChild = pidl;
    Request.pfnDone = pfnDone;
    Request.pvData = pvData;
    Request.pvHint = pvHint;
    Request.uFlags = GIL_CHECKSHIELD;
    return SHMapIDListToSystemImageListIndexAsync2(&Request, piIndex, piOpenIndex);
}

/*************************************************************************
 * GetIconResourceInfoGivenILIndex        [SHELL32.907]
 *
 * The icon cache only records file based sources, so no ID list is returned.
 */
EXTERN_C
HRESULT
WINAPI
GetIconResourceInfoGivenILIndex(
    _In_ INT iListIndex,
    _In_ SIZE_T cchFile,
    _Out_writes_(cchFile) PWSTR pszFile,
    _Out_ INT *piIconIndex,
    _Outptr_result_maybenull_ PIDLIST_ABSOLUTE *ppidl)
{
    *pszFile = UNICODE_NULL;
    *ppidl = NULL;
    *piIconIndex = 0;

    if (cchFile - 1 > STRSAFE_MAX_CCH - 1)
        return E_INVALIDARG;
    return SIC_GetSourceOfListIndex(iListIndex, pszFile, cchFile, piIconIndex);
}

/* ReactOS image lists are COM objects, so the handle answers QueryInterface */
static
HRESULT
ShellImageListQuery(
    _In_ HIMAGELIST himl,
    _In_ REFIID riid,
    _Outptr_ void **ppv)
{
    return reinterpret_cast<IUnknown *>(himl)->QueryInterface(riid, ppv);
}

/*************************************************************************
 * SHCreateIconImageList        [SHELL32.939]
 *
 * Returns an image list of the system icons at the requested size.
 */
EXTERN_C
HRESULT
WINAPI
SHCreateIconImageList(
    _In_ INT iSize,
    _In_ REFIID riid,
    _Outptr_ void **ppv)
{
    HIMAGELIST himlLarge = NULL, himlSmall = NULL, himlSource, himlNew;
    INT cxSource = 0, cySource = 0, cImages, i;
    HRESULT hr;

    *ppv = NULL;
    if (!Shell_GetImageLists(&himlLarge, &himlSmall) || !himlLarge || !himlSmall)
        return E_FAIL;

    iSize = min(iSize, SHELL_JUMBO_ICON_SIZE);
    himlSource = (iSize > ShellSmallIconSize) ? himlLarge : himlSmall;
    if (!ImageList_GetIconSize(himlSource, &cxSource, &cySource))
        return E_FAIL;

    if (cxSource == iSize)
        return ShellImageListQuery(himlSource, riid, ppv);

    cImages = ImageList_GetImageCount(himlSource);
    himlNew = ImageList_Create(iSize, iSize, ILC_COLOR32 | ILC_MASK, cImages, 16);
    if (!himlNew)
        return E_OUTOFMEMORY;

    /* Slots keep the system indexes; ImageList_ReplaceIcon scales each icon */
    ImageList_SetImageCount(himlNew, cImages);
    for (i = 0; i < cImages; i++)
    {
        HICON hIcon = ImageList_GetIcon(himlSource, i, ILD_TRANSPARENT);

        if (hIcon)
        {
            ImageList_ReplaceIcon(himlNew, i, hIcon);
            DestroyIcon(hIcon);
        }
    }

    /* The interface holds its own reference to the new list */
    hr = ShellImageListQuery(himlNew, riid, ppv);
    ImageList_Destroy(himlNew);
    return hr;
}
