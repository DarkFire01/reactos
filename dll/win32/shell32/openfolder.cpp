/*
 * PROJECT:     ReactOS shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Open or reuse a folder window and select items in it
 */

#include "precomp.h"
#include <exdispid.h>

WINE_DEFAULT_DEBUG_CHANNEL(shell);

#ifndef OFASI_EDIT
#define OFASI_EDIT          0x0001
#define OFASI_OPENDESKTOP   0x0002
#endif

#define SHELL32_WINDOW_WAIT_MS 20000

/* Event sink that signals when a new window joins the shell window list */
class CShellWindowWaiter : public IDispatch
{
    LONG m_Refs;
    HANDLE m_Event;
    BOOL m_Registered;
    DWORD m_Cookie;
    CComPtr<IConnectionPoint> m_Point;

public:
    CShellWindowWaiter() :
        m_Refs(1),
        m_Event(NULL),
        m_Registered(FALSE),
        m_Cookie(0)
    {
    }

    ~CShellWindowWaiter()
    {
        Disconnect();
        if (m_Event)
            CloseHandle(m_Event);
    }

    HRESULT
    Connect(
        _In_ IUnknown *pShellWindows)
    {
        CComPtr<IConnectionPointContainer> pContainer;
        HRESULT hr;

        m_Event = CreateEventW(NULL, TRUE, FALSE, NULL);
        if (!m_Event)
            return HRESULT_FROM_WIN32(GetLastError());

        hr = pShellWindows->QueryInterface(IID_PPV_ARG(IConnectionPointContainer, &pContainer));
        if (FAILED(hr))
            return hr;

        hr = pContainer->FindConnectionPoint(DIID_DShellWindowsEvents, &m_Point);
        if (FAILED(hr))
            return hr;

        hr = m_Point->Advise(static_cast<IDispatch *>(this), &m_Cookie);
        if (FAILED(hr))
        {
            m_Point.Release();
            return hr;
        }

        return S_OK;
    }

    VOID Disconnect()
    {
        if (m_Point && m_Cookie)
        {
            m_Point->Unadvise(m_Cookie);
            m_Cookie = 0;
        }
        m_Point.Release();
    }

    HRESULT Wait()
    {
        APTTYPE AptType;
        APTTYPEQUALIFIER Qualifier;
        BOOL Fired;

        if (!m_Event || !m_Cookie)
            return E_FAIL;

        if (!m_Registered)
            ResetEvent(m_Event);

        if (SUCCEEDED(CoGetApartmentType(&AptType, &Qualifier)) &&
            AptType == APTTYPE_STA &&
            Qualifier == APTTYPEQUALIFIER_APPLICATION_STA)
        {
            DWORD Index = 0;
            CoWaitForMultipleHandles(0x8, SHELL32_WINDOW_WAIT_MS, 1, &m_Event, &Index);
        }
        else
        {
            DWORD Start = GetTickCount();
            DWORD Remaining = SHELL32_WINDOW_WAIT_MS;

            while (MsgWaitForMultipleObjects(1, &m_Event, FALSE, Remaining, QS_ALLINPUT) == WAIT_OBJECT_0 + 1)
            {
                MSG Msg;
                DWORD Elapsed;

                while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
                {
                    TranslateMessage(&Msg);
                    DispatchMessageW(&Msg);
                }

                Elapsed = GetTickCount() - Start;
                if (Elapsed >= SHELL32_WINDOW_WAIT_MS)
                    break;
                Remaining = SHELL32_WINDOW_WAIT_MS - Elapsed;
            }
        }

        Fired = m_Registered;
        m_Registered = FALSE;
        return Fired ? S_OK : E_FAIL;
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID riid,
        _Outptr_ void **ppv) override
    {
        if (!ppv)
            return E_POINTER;

        if (IsEqualIID(riid, IID_IUnknown) ||
            IsEqualIID(riid, IID_IDispatch) ||
            IsEqualIID(riid, DIID_DShellWindowsEvents))
        {
            *ppv = static_cast<IDispatch *>(this);
            AddRef();
            return S_OK;
        }

        *ppv = NULL;
        return E_NOINTERFACE;
    }

    STDMETHODIMP_(ULONG) AddRef() override
    {
        return InterlockedIncrement(&m_Refs);
    }

    STDMETHODIMP_(ULONG) Release() override
    {
        LONG Refs = InterlockedDecrement(&m_Refs);
        if (!Refs)
            delete this;
        return Refs;
    }

    STDMETHODIMP
    GetTypeInfoCount(
        _Out_ UINT *pctinfo) override
    {
        *pctinfo = 0;
        return E_NOTIMPL;
    }

    STDMETHODIMP
    GetTypeInfo(
        _In_ UINT iTInfo,
        _In_ LCID lcid,
        _Outptr_ ITypeInfo **ppTInfo) override
    {
        *ppTInfo = NULL;
        return E_NOTIMPL;
    }

    STDMETHODIMP
    GetIDsOfNames(
        _In_ REFIID riid,
        _In_ LPOLESTR *rgszNames,
        _In_ UINT cNames,
        _In_ LCID lcid,
        _Out_ DISPID *rgDispId) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP
    Invoke(
        _In_ DISPID dispIdMember,
        _In_ REFIID riid,
        _In_ LCID lcid,
        _In_ WORD wFlags,
        _In_ DISPPARAMS *pDispParams,
        _Out_opt_ VARIANT *pVarResult,
        _Out_opt_ EXCEPINFO *pExcepInfo,
        _Out_opt_ UINT *puArgErr) override
    {
        if (dispIdMember == DISPID_WINDOWREGISTERED)
        {
            m_Registered = TRUE;
            SetEvent(m_Event);
        }
        return S_OK;
    }
};

static
HRESULT
SHELL32_VariantFromIDList(
    _In_ PCIDLIST_ABSOLUTE pidl,
    _Out_ VARIANT *pVar)
{
    UINT cbPidl = ILGetSize(pidl);
    SAFEARRAY *pArray;

    VariantInit(pVar);

    pArray = SafeArrayCreateVector(VT_UI1, 0, cbPidl);
    if (!pArray)
        return E_OUTOFMEMORY;

    CopyMemory(pArray->pvData, pidl, cbPidl);
    V_VT(pVar) = VT_ARRAY | VT_UI1;
    V_ARRAY(pVar) = pArray;
    return S_OK;
}

/* Find the window showing pidl in the shell window list, opening one when none exists */
static
HRESULT
SHELL32_OpenOrGetWebBrowserApp(
    _In_ int swc,
    _In_ PCIDLIST_ABSOLUTE pidl,
    _Outptr_ IWebBrowserApp **ppApp)
{
    CComPtr<IShellWindows> pShellWindows;
    CComPtr<IDispatch> pDispatch;
    VARIANT varLoc;
    VARIANT varRoot;
    LONG hwnd = 0;
    HRESULT hr;

    *ppApp = NULL;

    hr = CoCreateInstance(CLSID_ShellWindows, NULL, CLSCTX_INPROC_SERVER | CLSCTX_LOCAL_SERVER,
                          IID_PPV_ARG(IShellWindows, &pShellWindows));
    if (FAILED(hr))
        return hr;

    hr = SHELL32_VariantFromIDList(pidl, &varLoc);
    if (FAILED(hr))
        return hr;

    VariantInit(&varRoot);
    hr = pShellWindows->FindWindowSW(&varLoc, &varRoot, swc, &hwnd,
                                     SWFO_NEEDDISPATCH | SWFO_INCLUDEPENDING, &pDispatch);
    if (hr == E_PENDING || hr == S_FALSE)
    {
        HRESULT hrFind = hr;
        CShellWindowWaiter *pWaiter = new CShellWindowWaiter();

        hr = E_OUTOFMEMORY;
        if (pWaiter)
        {
            hr = pWaiter->Connect(pShellWindows);
            if (SUCCEEDED(hr))
            {
                if (hrFind == S_FALSE)
                {
                    SHELLEXECUTEINFOW sei = { sizeof(sei) };
                    sei.fMask = SEE_MASK_IDLIST | SEE_MASK_NOASYNC;
                    sei.lpIDList = const_cast<LPITEMIDLIST>(pidl);
                    sei.nShow = SW_SHOWNORMAL;
                    ShellExecuteExW(&sei);
                }

                for (;;)
                {
                    pDispatch.Release();
                    hr = pShellWindows->FindWindowSW(&varLoc, &varRoot, swc, &hwnd,
                                                     SWFO_NEEDDISPATCH | SWFO_INCLUDEPENDING,
                                                     &pDispatch);
                    if (hr == S_OK)
                        break;

                    if (FAILED(pWaiter->Wait()))
                    {
                        hr = E_ABORT;
                        break;
                    }
                }
            }

            pWaiter->Disconnect();
            pWaiter->Release();
        }
    }

    if (hr == S_OK)
    {
        if (pDispatch)
            hr = pDispatch->QueryInterface(IID_PPV_ARG(IWebBrowserApp, ppApp));
        else
            hr = E_FAIL;
    }

    VariantClear(&varLoc);
    return hr;
}

/*************************************************************************
 * SHOpenOrGetFolderView [SHELL32.@]
 */
EXTERN_C
HRESULT
WINAPI
SHOpenOrGetFolderView(
    _In_ int swc,
    _In_ PCIDLIST_ABSOLUTE pidlFolder,
    _In_ REFIID riid,
    _Outptr_ void **ppv)
{
    CComPtr<IWebBrowserApp> pApp;
    CComPtr<IDispatch> pDocument;
    SHANDLE_PTR hwnd = 0;
    HRESULT hr;

    *ppv = NULL;

    hr = SHELL32_OpenOrGetWebBrowserApp(swc, pidlFolder, &pApp);
    if (FAILED(hr))
        return hr;

    if (SUCCEEDED(pApp->get_HWND(&hwnd)))
    {
        WINDOWPLACEMENT Placement = { sizeof(Placement) };
        HWND hWnd = (HWND)hwnd;

        SetForegroundWindow(hWnd);
        GetWindowPlacement(hWnd, &Placement);
        ShowWindow(hWnd, (Placement.showCmd == SW_SHOWMINIMIZED) ? SW_SHOWNORMAL : SW_SHOW);
    }

    if (pApp->get_Document(&pDocument) != S_OK)
        return E_FAIL;

    return IUnknown_QueryService(pDocument, IID_IFolderView, riid, ppv);
}

/* Old path for when no shell window list is running: let explorer.exe open and select */
static
HRESULT
SHELL32_SelectWithNewExplorer(
    _In_ PCIDLIST_ABSOLUTE pidlFolder,
    _In_ UINT cidl,
    _In_reads_opt_(cidl) PCUITEMID_CHILD_ARRAY apidl)
{
    CComHeapPtr<ITEMIDLIST> pidlCombined;
    PCIDLIST_ABSOLUTE pidlItem = pidlFolder;
    CComPtr<IShellFolder> psfDesktop;
    WCHAR szPath[MAX_PATH];
    WCHAR szParams[MAX_PATH + 16];
    STRRET strret;
    HRESULT hr;

    if (cidl)
    {
        /* Some callers pass a full pidl in the child array */
        if (!ILIsSingle(apidl[0]))
        {
            pidlItem = reinterpret_cast<PCIDLIST_ABSOLUTE>(apidl[0]);
        }
        else
        {
            hr = SHILCombine(pidlFolder, apidl[0], &pidlCombined);
            if (FAILED_UNEXPECTEDLY(hr))
                return hr;
            pidlItem = pidlCombined;
        }
    }

    hr = SHGetDesktopFolder(&psfDesktop);
    if (FAILED_UNEXPECTEDLY(hr))
        return hr;

    hr = psfDesktop->GetDisplayNameOf(pidlItem, SHGDN_FORPARSING, &strret);
    if (FAILED_UNEXPECTEDLY(hr))
        return hr;

    hr = StrRetToBufW(&strret, pidlItem, szPath, _countof(szPath));
    if (FAILED_UNEXPECTEDLY(hr))
        return hr;

    hr = StringCchPrintfW(szParams, _countof(szParams), L"/select,%s", szPath);
    if (FAILED(hr))
        return hr;

    SHELLEXECUTEINFOW sei = { sizeof(sei) };
    sei.fMask = SEE_MASK_WAITFORINPUTIDLE;
    sei.lpFile = L"explorer.exe";
    sei.lpParameters = szParams;
    return ShellExecuteExW(&sei) ? S_OK : E_FAIL;
}

/*************************************************************************
 * SHOpenFolderAndSelectItems [SHELL32.@]
 */
EXTERN_C
HRESULT
WINAPI
SHOpenFolderAndSelectItems(
    _In_ PCIDLIST_ABSOLUTE pidlFolder,
    _In_ UINT cidl,
    _In_reads_opt_(cidl) PCUITEMID_CHILD_ARRAY apidl,
    _In_ DWORD dwFlags)
{
    CComPtr<IShellView> pView;
    HRESULT hr;

    if (!pidlFolder)
        return E_INVALIDARG;

    if (!cidl)
    {
        /* Select the folder itself inside its parent */
        CComHeapPtr<ITEMIDLIST> pidlParent;
        PCUITEMID_CHILD pidlChild;

        pidlParent.Attach(ILClone(pidlFolder));
        if (!pidlParent)
            return E_OUTOFMEMORY;

        ILRemoveLastID(pidlParent);
        pidlChild = ILFindLastID(pidlFolder);
        return SHOpenFolderAndSelectItems(pidlParent, 1, &pidlChild, dwFlags);
    }

    hr = SHOpenOrGetFolderView((dwFlags & OFASI_OPENDESKTOP) ? SWC_DESKTOP : SWC_BROWSER,
                               pidlFolder, IID_PPV_ARG(IShellView, &pView));
    if (FAILED(hr))
    {
        /* E_ABORT means a window was started but never joined the window list */
        if (hr == E_ABORT)
            return hr;
        TRACE("No shell window list (0x%08lx), starting explorer.exe\n", hr);
        return SHELL32_SelectWithNewExplorer(pidlFolder, cidl, apidl);
    }

    for (UINT i = 0; i < cidl; i++)
    {
        UINT uFlags = SVSI_SELECT;

        if (i == 0)
        {
            uFlags = SVSI_SELECT | SVSI_DESELECTOTHERS | SVSI_ENSUREVISIBLE | SVSI_FOCUSED;
            if ((dwFlags & OFASI_EDIT) && cidl == 1)
                uFlags |= SVSI_EDIT;
        }

        hr = pView->SelectItem(ILFindLastID(reinterpret_cast<PCUIDLIST_RELATIVE>(apidl[i])), uFlags);
        if (FAILED(hr))
            return hr;
    }

    return S_OK;
}
