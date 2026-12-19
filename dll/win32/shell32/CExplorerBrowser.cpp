/*
 * PROJECT:     shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Explorer browser control, a shell view that applications host in their own windows
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"
#include "shelldark.h"

WINE_DEFAULT_DEBUG_CHANNEL(shell);

#define EXPLORERBROWSER_HOST_CLASS  L"ExplorerBrowserControl"
#define WM_EB_NAVIGATE              (WM_APP + 1)

/* Navigation that is not a step through the travel log */
#define TRAVEL_NONE                 0x7FFFFFFF
#define MAX_TRAVEL_ENTRIES          64

/* IViewFrame modes and flags of the frame contract */
#define VIEWFRAME_MODE_HOSTEDINDIALOG   0x2
#define VIEWFRAME_SKIPLAYOUTUPDATE      0x1
#define VIEWFRAME_REASON_NORMAL         0x0

CExplorerBrowser::CExplorerBrowser() :
    m_hwndParent(NULL),
    m_hwndHost(NULL),
    m_hwndMessage(NULL),
    m_hwndView(NULL),
    m_hwndFrame(NULL),
    m_pvf(NULL),
    m_fFrameFailed(FALSE),
    m_ppbBrowser(NULL),
    m_Options(EBO_NONE),
    m_psv(NULL),
    m_psf(NULL),
    m_pidlCurrent(NULL),
    m_punkSite(NULL),
    m_pFilter(NULL),
    m_rgSinks(NULL),
    m_cSinks(0),
    m_dwNextCookie(1),
    m_pszEmptyText(NULL),
    m_pszPropertyBag(NULL),
    m_rgTravel(NULL),
    m_cTravel(0),
    m_iTravel(0),
    m_fBrowsePending(FALSE),
    m_fNavigatedOnce(FALSE),
    m_pidlQueued(NULL),
    m_uQueuedFlags(0),
    m_pidlPending(NULL)
{
    ::SetRectEmpty(&m_rc);
    m_fs.ViewMode = FVM_AUTO;
    m_fs.fFlags = 0;
}

CExplorerBrowser::~CExplorerBrowser()
{
    Destroy();
    CoTaskMemFree(m_pszEmptyText);
    CoTaskMemFree(m_pszPropertyBag);
    if (m_ppbBrowser)
        m_ppbBrowser->Release();
    if (m_punkSite)
        m_punkSite->Release();
}

LRESULT
CALLBACK
CExplorerBrowser::s_HostWndProc(
    _In_ HWND hwnd,
    _In_ UINT uMsg,
    _In_ WPARAM wParam,
    _In_ LPARAM lParam)
{
    CExplorerBrowser *pThis = (CExplorerBrowser *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

    switch (uMsg)
    {
        case WM_NCCREATE:
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW *)lParam)->lpCreateParams);
            break;

        case WM_ERASEBKGND:
            if (Shell32EraseView(hwnd, (HDC)wParam))
                return TRUE;
            break;

        case WM_SIZE:
            if (pThis && hwnd == pThis->m_hwndHost)
            {
                HWND hwndChild = pThis->m_hwndFrame ? pThis->m_hwndFrame : pThis->m_hwndView;

                if (hwndChild)
                    MoveWindow(hwndChild, 0, 0, LOWORD(lParam), HIWORD(lParam), TRUE);
            }
            return 0;

        case WM_SETFOCUS:
            if (pThis && pThis->m_hwndView)
                SetFocus(pThis->m_hwndView);
            return 0;

        case WM_EB_NAVIGATE:
            if (pThis)
            {
                /* A sink can let the browser go while it is told about the navigation */
                static_cast<IExplorerBrowser *>(pThis)->AddRef();
                pThis->_RunQueuedNavigation();
                static_cast<IExplorerBrowser *>(pThis)->Release();
            }
            return 0;
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

/* IExplorerBrowser */

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::Initialize(
    _In_ HWND hwndParent,
    _In_ const RECT *prc,
    _In_opt_ const FOLDERSETTINGS *pfs)
{
    WNDCLASSW wc = { 0 };

    if (m_hwndParent)
        return E_UNEXPECTED;
    if (!hwndParent || !prc)
        return E_INVALIDARG;

    wc.lpfnWndProc = s_HostWndProc;
    wc.hInstance = shell32_hInstance;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = EXPLORERBROWSER_HOST_CLASS;
    RegisterClassW(&wc);

    /* Navigation requests made once a folder is shown are carried out through this window */
    m_hwndMessage = CreateWindowExW(0, EXPLORERBROWSER_HOST_CLASS, NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL,
                                    shell32_hInstance, this);
    if (!m_hwndMessage)
        return HRESULT_FROM_WIN32(GetLastError());

    if (!(m_Options & EBO_NOWRAPPERWINDOW))
    {
        DWORD dwStyle = WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN;

        if (!(m_Options & EBO_NOBORDER))
            dwStyle |= WS_BORDER;

        m_hwndHost = CreateWindowExW(WS_EX_CONTROLPARENT, EXPLORERBROWSER_HOST_CLASS, NULL, dwStyle,
                                     prc->left, prc->top, prc->right - prc->left, prc->bottom - prc->top,
                                     hwndParent, NULL, shell32_hInstance, this);
        if (!m_hwndHost)
        {
            DestroyWindow(m_hwndMessage);
            m_hwndMessage = NULL;
            return HRESULT_FROM_WIN32(GetLastError());
        }
        if (IsDarkModeAllowedForApp())
            AllowDarkModeForWindow(m_hwndHost, TRUE);
        ShowWindow(m_hwndHost, SW_SHOWNA);
    }

    m_hwndParent = hwndParent;
    m_rc = *prc;
    if (pfs)
        m_fs = *pfs;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::Destroy()
{
    _DestroyFrame();

    if (m_psv)
    {
        m_psv->UIActivate(SVUIA_DEACTIVATE);
        m_psv->DestroyViewWindow();
        m_psv->Release();
        m_psv = NULL;
    }
    m_hwndView = NULL;

    if (m_psf)
    {
        m_psf->Release();
        m_psf = NULL;
    }

    for (UINT i = 0; i < m_cSinks; i++)
        m_rgSinks[i].pebe->Release();
    CoTaskMemFree(m_rgSinks);
    m_rgSinks = NULL;
    m_cSinks = 0;

    for (UINT i = 0; i < m_cTravel; i++)
        ILFree(m_rgTravel[i]);
    CoTaskMemFree(m_rgTravel);
    m_rgTravel = NULL;
    m_cTravel = m_iTravel = 0;

    if (m_pFilter)
    {
        m_pFilter->Release();
        m_pFilter = NULL;
    }

    ILFree(m_pidlCurrent);
    m_pidlCurrent = NULL;
    ILFree(m_pidlQueued);
    m_pidlQueued = NULL;
    m_fBrowsePending = FALSE;

    if (m_hwndHost)
    {
        DestroyWindow(m_hwndHost);
        m_hwndHost = NULL;
    }
    if (m_hwndMessage)
    {
        DestroyWindow(m_hwndMessage);
        m_hwndMessage = NULL;
    }
    m_hwndParent = NULL;
    return S_OK;
}

void
CExplorerBrowser::_PositionView()
{
    HWND hwnd = m_hwndFrame ? m_hwndFrame : m_hwndView;

    if (m_hwndHost || !hwnd)
        return;

    SetWindowPos(hwnd, NULL, m_rc.left, m_rc.top, m_rc.right - m_rc.left, m_rc.bottom - m_rc.top,
                 SWP_NOZORDER | SWP_NOACTIVATE);
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::SetRect(
    _Inout_opt_ HDWP *phdwp,
    _In_ RECT rcBrowser)
{
    HWND hwnd = m_hwndHost ? m_hwndHost : (m_hwndFrame ? m_hwndFrame : m_hwndView);

    m_rc = rcBrowser;
    if (!hwnd)
        return S_OK;

    if (phdwp && *phdwp)
    {
        *phdwp = DeferWindowPos(*phdwp, hwnd, NULL, rcBrowser.left, rcBrowser.top, rcBrowser.right - rcBrowser.left,
                                rcBrowser.bottom - rcBrowser.top, SWP_NOZORDER | SWP_NOACTIVATE);
        return *phdwp ? S_OK : HRESULT_FROM_WIN32(GetLastError());
    }

    SetWindowPos(hwnd, NULL, rcBrowser.left, rcBrowser.top, rcBrowser.right - rcBrowser.left,
                 rcBrowser.bottom - rcBrowser.top, SWP_NOZORDER | SWP_NOACTIVATE);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::SetPropertyBag(
    _In_ LPCWSTR pszPropertyBag)
{
    PWSTR psz = NULL;

    if (pszPropertyBag && FAILED(SHStrDupW(pszPropertyBag, &psz)))
        return E_OUTOFMEMORY;

    CoTaskMemFree(m_pszPropertyBag);
    m_pszPropertyBag = psz;
    return S_OK;
}

void
CExplorerBrowser::_ApplyEmptyText()
{
    CComPtr<IFolderView2> pfv2;

    if (m_psv && m_pszEmptyText && SUCCEEDED(m_psv->QueryInterface(IID_PPV_ARG(IFolderView2, &pfv2))))
        pfv2->SetText(FVST_EMPTYTEXT, m_pszEmptyText);
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::SetEmptyText(
    _In_ LPCWSTR pszEmptyText)
{
    PWSTR psz = NULL;

    if (pszEmptyText && FAILED(SHStrDupW(pszEmptyText, &psz)))
        return E_OUTOFMEMORY;

    CoTaskMemFree(m_pszEmptyText);
    m_pszEmptyText = psz;
    _ApplyEmptyText();
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::SetFolderSettings(
    _In_ const FOLDERSETTINGS *pfs)
{
    CComPtr<IFolderView2> pfv2;

    if (!pfs)
        return E_INVALIDARG;

    m_fs = *pfs;
    if (m_psv && SUCCEEDED(m_psv->QueryInterface(IID_PPV_ARG(IFolderView2, &pfv2))))
    {
        pfv2->SetCurrentFolderFlags(~0u, pfs->fFlags);
        if (pfs->ViewMode != (UINT)FVM_AUTO)
            pfv2->SetCurrentViewMode(pfs->ViewMode);
    }
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::Advise(
    _In_ IExplorerBrowserEvents *psbe,
    _Out_ DWORD *pdwCookie)
{
    EXPLORER_BROWSER_SINK *rgNew;

    if (!pdwCookie)
        return E_POINTER;
    *pdwCookie = 0;
    if (!psbe)
        return E_INVALIDARG;

    rgNew = (EXPLORER_BROWSER_SINK *)CoTaskMemRealloc(m_rgSinks, (m_cSinks + 1) * sizeof(*rgNew));
    if (!rgNew)
        return E_OUTOFMEMORY;

    m_rgSinks = rgNew;
    m_rgSinks[m_cSinks].dwCookie = m_dwNextCookie++;
    m_rgSinks[m_cSinks].pebe = psbe;
    psbe->AddRef();
    *pdwCookie = m_rgSinks[m_cSinks].dwCookie;
    m_cSinks++;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::Unadvise(
    _In_ DWORD dwCookie)
{
    for (UINT i = 0; i < m_cSinks; i++)
    {
        if (m_rgSinks[i].dwCookie == dwCookie)
        {
            IExplorerBrowserEvents *pebe = m_rgSinks[i].pebe;

            MoveMemory(&m_rgSinks[i], &m_rgSinks[i + 1], (m_cSinks - i - 1) * sizeof(*m_rgSinks));
            m_cSinks--;
            pebe->Release();
            return S_OK;
        }
    }
    return E_INVALIDARG;
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::SetOptions(
    _In_ EXPLORER_BROWSER_OPTIONS dwFlag)
{
    /* The wrapper window can only be chosen before it exists */
    if (m_hwndParent)
        dwFlag = (EXPLORER_BROWSER_OPTIONS)((dwFlag & ~EBO_NOWRAPPERWINDOW) | (m_Options & EBO_NOWRAPPERWINDOW));

    m_Options = dwFlag;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::GetOptions(
    _Out_ EXPLORER_BROWSER_OPTIONS *pdwFlag)
{
    if (!pdwFlag)
        return E_POINTER;

    *pdwFlag = m_Options;
    return S_OK;
}

/* Works out the absolute folder a BrowseObject request points at */
HRESULT
CExplorerBrowser::_ResolveTarget(
    _In_opt_ PCUIDLIST_RELATIVE pidl,
    _In_ UINT uFlags,
    _Outptr_ PIDLIST_ABSOLUTE *ppidl,
    _Out_ INT *piTravel)
{
    *ppidl = NULL;
    *piTravel = TRAVEL_NONE;

    if (uFlags & (SBSP_NAVIGATEBACK | SBSP_NAVIGATEFORWARD))
    {
        INT iTarget;

        if ((m_Options & EBO_NOTRAVELLOG) || !m_cTravel)
            return E_FAIL;

        iTarget = (INT)m_iTravel + ((uFlags & SBSP_NAVIGATEBACK) ? -1 : 1);
        if (iTarget < 0 || iTarget >= (INT)m_cTravel)
            return E_FAIL;

        *piTravel = iTarget;
        *ppidl = ILClone(m_rgTravel[iTarget]);
    }
    else if (uFlags & SBSP_PARENT)
    {
        if (!m_pidlCurrent || ILIsEmpty(m_pidlCurrent))
            return E_FAIL;

        *ppidl = ILClone(m_pidlCurrent);
        if (*ppidl)
            ILRemoveLastID(*ppidl);
    }
    else if (uFlags & SBSP_RELATIVE)
    {
        if (!m_pidlCurrent || !pidl)
            return E_INVALIDARG;
        *ppidl = ILCombine(m_pidlCurrent, pidl);
    }
    else
    {
        if (!pidl)
            return E_INVALIDARG;
        *ppidl = ILClone((PCIDLIST_ABSOLUTE)pidl);
    }

    return *ppidl ? S_OK : E_OUTOFMEMORY;
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::BrowseToIDList(
    _In_opt_ PCUIDLIST_RELATIVE pidl,
    _In_ UINT uFlags)
{
    return BrowseObject(pidl, uFlags);
}

/* Carries out the request BrowseObject took, the target is worked out against the folder shown now */
HRESULT
CExplorerBrowser::_RunQueuedNavigation()
{
    PIDLIST_RELATIVE pidl = m_pidlQueued;
    PIDLIST_ABSOLUTE pidlTarget;
    INT iTravel;
    HRESULT hr;

    if (!m_fBrowsePending)
        return S_FALSE;

    m_pidlQueued = NULL;
    hr = _ResolveTarget(pidl, m_uQueuedFlags, &pidlTarget, &iTravel);
    ILFree(pidl);
    if (FAILED(hr))
    {
        m_fBrowsePending = FALSE;
        return hr;
    }

    /* The navigation ends the request itself, before its sinks may start another */
    hr = _Navigate(pidlTarget, iTravel);
    ILFree(pidlTarget);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::BrowseToObject(
    _In_ IUnknown *punk,
    _In_ UINT uFlags)
{
    PIDLIST_ABSOLUTE pidl;
    HRESULT hr;

    if (!punk)
        return E_INVALIDARG;

    hr = SHGetIDListFromObject(punk, &pidl);
    if (FAILED(hr))
        return hr;

    hr = BrowseToIDList(pidl, uFlags);
    ILFree(pidl);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::FillFromObject(
    _In_opt_ IUnknown *punk,
    _In_ EXPLORER_BROWSER_FILL_FLAGS dwFlags)
{
    UNREFERENCED_PARAMETER(punk);
    UNREFERENCED_PARAMETER(dwFlags);
    return E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::RemoveAll()
{
    return E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::GetCurrentView(
    _In_ REFIID riid,
    _COM_Outptr_ void **ppv)
{
    if (!ppv)
        return E_POINTER;
    *ppv = NULL;

    if (!m_psv)
        return E_FAIL;
    return m_psv->QueryInterface(riid, ppv);
}

/* Navigation */

HRESULT
CExplorerBrowser::_CreateView(
    _In_ PCIDLIST_ABSOLUTE pidl,
    _COM_Outptr_ IShellView **ppsv,
    _Out_ HWND *phwndView)
{
    CComPtr<IShellFolder> psf;
    CComPtr<IShellView> psv;
    CComPtr<IShellView3> psv3;
    FOLDERSETTINGS fs = m_fs;
    RECT rc;
    HRESULT hr;

    *ppsv = NULL;
    *phwndView = NULL;

    hr = SHBindToObject(NULL, pidl, NULL, IID_PPV_ARG(IShellFolder, &psf));
    if (FAILED(hr))
        return hr;

    hr = psf->CreateViewObject(m_hwndParent, IID_PPV_ARG(IShellView, &psv));
    if (FAILED(hr))
        return hr;

    /* The view fills the wrapper window, or the browser rectangle without one */
    if (m_hwndHost)
        GetClientRect(m_hwndHost, &rc);
    else
        rc = m_rc;

    if (fs.ViewMode == (UINT)FVM_AUTO)
        fs.ViewMode = FVM_DETAILS;

    if (SUCCEEDED(psv->QueryInterface(IID_PPV_ARG(IShellView3, &psv3))))
    {
        hr = psv3->CreateViewWindow3(this, m_psv, SV3CVW3_DEFAULT, (FOLDERFLAGS)~0u, (FOLDERFLAGS)fs.fFlags,
                                     (FOLDERVIEWMODE)fs.ViewMode, NULL, &rc, phwndView);
    }
    else
    {
        hr = psv->CreateViewWindow(m_psv, &fs, this, &rc, phwndView);
    }
    if (FAILED(hr))
        return hr;

    if (m_psf)
        m_psf->Release();
    m_psf = psf.Detach();
    *ppsv = psv.Detach();
    return S_OK;
}

void
CExplorerBrowser::_RecordTravel(
    _In_ PCIDLIST_ABSOLUTE pidl,
    _In_ INT iTravel)
{
    PIDLIST_ABSOLUTE pidlCopy;

    if (m_Options & EBO_NOTRAVELLOG)
        return;

    if (iTravel != TRAVEL_NONE)
    {
        m_iTravel = iTravel;
        return;
    }

    pidlCopy = ILClone(pidl);
    if (!pidlCopy)
        return;

    if (!m_rgTravel)
    {
        m_rgTravel = (PIDLIST_ABSOLUTE *)CoTaskMemAlloc(MAX_TRAVEL_ENTRIES * sizeof(*m_rgTravel));
        if (!m_rgTravel)
        {
            ILFree(pidlCopy);
            return;
        }
    }

    /* A new place drops whatever was ahead of the current one */
    if (m_cTravel)
    {
        for (UINT i = m_iTravel + 1; i < m_cTravel; i++)
            ILFree(m_rgTravel[i]);
        m_cTravel = m_iTravel + 1;
    }

    if (m_cTravel == MAX_TRAVEL_ENTRIES)
    {
        ILFree(m_rgTravel[0]);
        MoveMemory(&m_rgTravel[0], &m_rgTravel[1], (m_cTravel - 1) * sizeof(*m_rgTravel));
        m_cTravel--;
    }

    m_rgTravel[m_cTravel] = pidlCopy;
    m_iTravel = m_cTravel++;
}

HRESULT
CExplorerBrowser::_Navigate(
    _In_ PCIDLIST_ABSOLUTE pidl,
    _In_ INT iTravel)
{
    IShellView *psvNew = NULL;
    HWND hwndNew = NULL;
    BOOL fHadFocus = FALSE;
    HRESULT hr;

    /* Going to the folder already shown does nothing unless asked to */
    if (m_pidlCurrent && m_psv && !(m_Options & EBO_ALWAYSNAVIGATE) && ILIsEqual(m_pidlCurrent, pidl))
    {
        m_fBrowsePending = FALSE;
        return S_OK;
    }

    m_pidlPending = pidl;

    _FireNavigationPending(pidl, &hr);
    if (SUCCEEDED(hr))
        hr = _CreateView(pidl, &psvNew, &hwndNew);
    if (FAILED(hr))
    {
        m_pidlPending = NULL;
        _FireNavigationFailed(pidl);
        m_fBrowsePending = FALSE;
        return hr;
    }

    _FireViewCreated(psvNew);

    /* With frames the view goes into the DirectUI frame, without them it stands alone */
    if (_WantsFrame() && FAILED(_AttachToFrame(pidl, psvNew, hwndNew)))
    {
        SetParent(hwndNew, m_hwndHost ? m_hwndHost : m_hwndParent);
        _DestroyFrame();
        m_fFrameFailed = TRUE;
    }

    if (m_hwndView)
    {
        HWND hwndFocus = GetFocus();
        fHadFocus = (hwndFocus == m_hwndView || IsChild(m_hwndView, hwndFocus));
    }

    /* The old view goes once the new one is ready */
    if (m_psv)
    {
        m_psv->UIActivate(SVUIA_DEACTIVATE);
        m_psv->DestroyViewWindow();
        m_psv->Release();
    }

    m_psv = psvNew;
    m_hwndView = hwndNew;
    _PositionView();
    if (!m_hwndFrame)
        ShowWindow(m_hwndView, SW_SHOW);
    m_psv->UIActivate(fHadFocus ? SVUIA_ACTIVATE_FOCUS : SVUIA_ACTIVATE_NOFOCUS);
    if (m_pvf)
    {
        m_pvf->UIActivateVF(fHadFocus ? SVUIA_ACTIVATE_FOCUS : SVUIA_ACTIVATE_NOFOCUS, VIEWFRAME_REASON_NORMAL);
        ShowWindow(m_hwndFrame, SW_SHOW);
    }
    if (fHadFocus)
        SetFocus(m_hwndView);
    _ApplyEmptyText();

    ILFree(m_pidlCurrent);
    m_pidlCurrent = ILClone(pidl);
    _RecordTravel(pidl, iTravel);
    m_pidlPending = NULL;

    /* Sinks told of the new folder may already ask for the next one */
    m_fBrowsePending = FALSE;
    m_fNavigatedOnce = TRUE;
    _FireNavigationComplete(pidl);
    return S_OK;
}

void
CExplorerBrowser::_FireNavigationPending(
    _In_ PCIDLIST_ABSOLUTE pidl,
    _Out_ HRESULT *phr)
{
    *phr = S_OK;
    for (UINT i = 0; i < m_cSinks && SUCCEEDED(*phr); i++)
        *phr = m_rgSinks[i].pebe->OnNavigationPending(pidl);
}

void
CExplorerBrowser::_FireViewCreated(
    _In_ IShellView *psv)
{
    for (UINT i = 0; i < m_cSinks; i++)
        m_rgSinks[i].pebe->OnViewCreated(psv);
}

void
CExplorerBrowser::_FireNavigationComplete(
    _In_ PCIDLIST_ABSOLUTE pidl)
{
    for (UINT i = 0; i < m_cSinks; i++)
        m_rgSinks[i].pebe->OnNavigationComplete(pidl);
}

void
CExplorerBrowser::_FireNavigationFailed(
    _In_ PCIDLIST_ABSOLUTE pidl)
{
    for (UINT i = 0; i < m_cSinks; i++)
        m_rgSinks[i].pebe->OnNavigationFailed(pidl);
}

/* IOleWindow */

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::GetWindow(
    _Out_ HWND *phwnd)
{
    if (!phwnd)
        return E_POINTER;

    *phwnd = m_hwndHost ? m_hwndHost : m_hwndParent;
    return *phwnd ? S_OK : E_FAIL;
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::ContextSensitiveHelp(
    _In_ BOOL fEnterMode)
{
    UNREFERENCED_PARAMETER(fEnterMode);
    return E_NOTIMPL;
}

/* IShellBrowser, the view has no menu, toolbar or status bar to merge into */

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::InsertMenusSB(
    _In_ HMENU hmenuShared,
    _Inout_ LPOLEMENUGROUPWIDTHS lpMenuWidths)
{
    UNREFERENCED_PARAMETER(hmenuShared);
    UNREFERENCED_PARAMETER(lpMenuWidths);
    return E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::SetMenuSB(
    _In_opt_ HMENU hmenuShared,
    _In_opt_ HOLEMENU holemenuRes,
    _In_opt_ HWND hwndActiveObject)
{
    UNREFERENCED_PARAMETER(hmenuShared);
    UNREFERENCED_PARAMETER(holemenuRes);
    UNREFERENCED_PARAMETER(hwndActiveObject);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::RemoveMenusSB(
    _In_ HMENU hmenuShared)
{
    UNREFERENCED_PARAMETER(hmenuShared);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::SetStatusTextSB(
    _In_opt_ LPCWSTR pszStatusText)
{
    UNREFERENCED_PARAMETER(pszStatusText);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::EnableModelessSB(
    _In_ BOOL fEnable)
{
    UNREFERENCED_PARAMETER(fEnable);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::TranslateAcceleratorSB(
    _In_ MSG *pmsg,
    _In_ WORD wID)
{
    UNREFERENCED_PARAMETER(pmsg);
    UNREFERENCED_PARAMETER(wID);
    return S_FALSE;
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::BrowseObject(
    _In_opt_ PCUIDLIST_RELATIVE pidl,
    _In_ UINT wFlags)
{
    if (!m_hwndParent)
        return E_FAIL;

    if (wFlags & SBSP_EXPLOREMODE)
        return E_INVALIDARG;

    if (wFlags & SBSP_NEWBROWSER)
    {
        SHELLEXECUTEINFOW sei = { sizeof(sei) };

        if (!pidl)
            return E_INVALIDARG;
        sei.fMask = SEE_MASK_IDLIST | SEE_MASK_FLAG_NO_UI;
        sei.hwnd = m_hwndParent;
        sei.lpIDList = (PVOID)pidl;
        sei.nShow = SW_SHOWNORMAL;
        return ShellExecuteExW(&sei) ? S_OK : E_FAIL;
    }

    if ((m_Options & EBO_NAVIGATEONCE) && m_fNavigatedOnce)
        return E_FAIL;

    /* One request at a time, until the running one reports where it went */
    if (m_fBrowsePending)
        return HRESULT_FROM_WIN32(ERROR_BUSY);

    if (pidl)
    {
        m_pidlQueued = ILClone(pidl);
        if (!m_pidlQueued)
            return E_OUTOFMEMORY;
    }
    m_uQueuedFlags = wFlags;
    m_fBrowsePending = TRUE;

    /* The first folder is shown at once, later ones once the caller, often the view itself, has returned */
    if (!m_fNavigatedOnce)
        return _RunQueuedNavigation();

    if (!PostMessageW(m_hwndMessage, WM_EB_NAVIGATE, 0, 0))
    {
        ILFree(m_pidlQueued);
        m_pidlQueued = NULL;
        m_fBrowsePending = FALSE;
        return E_FAIL;
    }
    return S_OK;
}

/* IShellItemBrowser */

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::BrowseItem(
    _In_ IShellItem *psi,
    _In_ UINT uFlags)
{
    PIDLIST_ABSOLUTE pidl;
    HRESULT hr;

    if (!psi)
        return E_INVALIDARG;

    hr = SHGetIDListFromObject(psi, &pidl);
    if (FAILED(hr))
        return hr;

    hr = BrowseObject(pidl, uFlags);
    ILFree(pidl);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::GetCurrentItem(
    _In_ REFIID riid,
    _COM_Outptr_ void **ppv)
{
    if (!ppv)
        return E_POINTER;
    *ppv = NULL;

    if (!m_pidlCurrent)
        return E_FAIL;
    return SHCreateItemFromIDList(m_pidlCurrent, riid, ppv);
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::GetPendingItem(
    _In_ REFIID riid,
    _COM_Outptr_ void **ppv)
{
    if (!ppv)
        return E_POINTER;
    *ppv = NULL;

    if (!m_pidlPending)
        return E_FAIL;
    return SHCreateItemFromIDList(m_pidlPending, riid, ppv);
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::GetViewStateStream(
    _In_ DWORD grfMode,
    _Out_ IStream **ppStrm)
{
    UNREFERENCED_PARAMETER(grfMode);

    if (!ppStrm)
        return E_POINTER;
    *ppStrm = NULL;
    return E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::GetControlWindow(
    _In_ UINT id,
    _Out_ HWND *phwnd)
{
    UNREFERENCED_PARAMETER(id);

    if (!phwnd)
        return E_POINTER;
    *phwnd = NULL;
    return E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::SendControlMsg(
    _In_ UINT id,
    _In_ UINT uMsg,
    _In_ WPARAM wParam,
    _In_ LPARAM lParam,
    _Out_opt_ LRESULT *pret)
{
    UNREFERENCED_PARAMETER(id);
    UNREFERENCED_PARAMETER(uMsg);
    UNREFERENCED_PARAMETER(wParam);
    UNREFERENCED_PARAMETER(lParam);

    if (pret)
        *pret = 0;
    return E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::QueryActiveShellView(
    _Out_ IShellView **ppshv)
{
    if (!ppshv)
        return E_POINTER;

    *ppshv = m_psv;
    if (!m_psv)
        return E_FAIL;

    m_psv->AddRef();
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::OnViewWindowActive(
    _In_ IShellView *pshv)
{
    UNREFERENCED_PARAMETER(pshv);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::SetToolbarItems(
    _In_opt_ LPTBBUTTONSB lpButtons,
    _In_ UINT nButtons,
    _In_ UINT uFlags)
{
    UNREFERENCED_PARAMETER(lpButtons);
    UNREFERENCED_PARAMETER(nButtons);
    UNREFERENCED_PARAMETER(uFlags);
    return S_OK;
}

/* ICommDlgBrowser, the host answers through SID_SExplorerBrowserFrame */

HRESULT
CExplorerBrowser::_GetSiteBrowser(
    _In_ REFIID riid,
    _COM_Outptr_ void **ppv)
{
    *ppv = NULL;
    if (!m_punkSite)
        return E_NOINTERFACE;
    return IUnknown_QueryService(m_punkSite, SID_SExplorerBrowserFrame, riid, ppv);
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::OnDefaultCommand(
    _In_ IShellView *ppshv)
{
    CComPtr<ICommDlgBrowser> pcdb;
    CComPtr<IFolderView> pfv;
    PITEMID_CHILD pidlChild = NULL;
    SFGAOF sfgao = SFGAO_FOLDER | SFGAO_BROWSABLE | SFGAO_STREAM;
    int iFocus = -1;
    HRESULT hr;

    if (SUCCEEDED(_GetSiteBrowser(IID_PPV_ARG(ICommDlgBrowser, &pcdb))))
    {
        hr = pcdb->OnDefaultCommand(ppshv);
        if (hr == S_OK)
            return S_OK;
    }

    /* Left to the browser, folders open in place and everything else runs as usual */
    if (!m_psf || FAILED(m_psv->QueryInterface(IID_PPV_ARG(IFolderView, &pfv))) ||
        FAILED(pfv->GetFocusedItem(&iFocus)) || iFocus < 0 ||
        FAILED(pfv->Item(iFocus, (PITEMID_CHILD *)&pidlChild)))
    {
        return S_FALSE;
    }

    hr = S_FALSE;
    if (SUCCEEDED(m_psf->GetAttributesOf(1, (PCUITEMID_CHILD_ARRAY)&pidlChild, &sfgao)) &&
        (sfgao & (SFGAO_FOLDER | SFGAO_BROWSABLE)) && !(sfgao & SFGAO_STREAM))
    {
        hr = SUCCEEDED(BrowseToIDList(pidlChild, SBSP_RELATIVE)) ? S_OK : S_FALSE;
    }
    ILFree(pidlChild);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::OnStateChange(
    _In_ IShellView *ppshv,
    _In_ ULONG uChange)
{
    CComPtr<ICommDlgBrowser> pcdb;

    if (SUCCEEDED(_GetSiteBrowser(IID_PPV_ARG(ICommDlgBrowser, &pcdb))))
        return pcdb->OnStateChange(ppshv, uChange);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::IncludeObject(
    _In_ IShellView *ppshv,
    _In_ PCUITEMID_CHILD pidl)
{
    CComPtr<ICommDlgBrowser> pcdb;

    if (m_pFilter && m_psf && m_pFilter->ShouldShow(m_psf, m_pidlCurrent, pidl) != S_OK)
        return S_FALSE;

    if (SUCCEEDED(_GetSiteBrowser(IID_PPV_ARG(ICommDlgBrowser, &pcdb))))
        return pcdb->IncludeObject(ppshv, pidl);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::Notify(
    _In_ IShellView *ppshv,
    _In_ DWORD dwNotifyType)
{
    CComPtr<ICommDlgBrowser2> pcdb2;

    if (SUCCEEDED(_GetSiteBrowser(IID_PPV_ARG(ICommDlgBrowser2, &pcdb2))))
        return pcdb2->Notify(ppshv, dwNotifyType);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::GetDefaultMenuText(
    _In_ IShellView *ppshv,
    _Out_writes_(cchMax) LPWSTR pszText,
    _In_ int cchMax)
{
    CComPtr<ICommDlgBrowser2> pcdb2;

    if (SUCCEEDED(_GetSiteBrowser(IID_PPV_ARG(ICommDlgBrowser2, &pcdb2))))
        return pcdb2->GetDefaultMenuText(ppshv, pszText, cchMax);
    return S_FALSE;
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::GetViewFlags(
    _Out_ DWORD *pdwFlags)
{
    CComPtr<ICommDlgBrowser2> pcdb2;

    if (!pdwFlags)
        return E_POINTER;
    *pdwFlags = 0;

    if (SUCCEEDED(_GetSiteBrowser(IID_PPV_ARG(ICommDlgBrowser2, &pcdb2))))
        return pcdb2->GetViewFlags(pdwFlags);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::OnColumnClicked(
    _In_ IShellView *ppshv,
    _In_ int iColumn)
{
    CComPtr<ICommDlgBrowser3> pcdb3;

    if (SUCCEEDED(_GetSiteBrowser(IID_PPV_ARG(ICommDlgBrowser3, &pcdb3))))
        return pcdb3->OnColumnClicked(ppshv, iColumn);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::GetCurrentFilter(
    _Out_writes_(cchFileSpec) LPWSTR pszFileSpec,
    _In_ int cchFileSpec)
{
    CComPtr<ICommDlgBrowser3> pcdb3;

    if (SUCCEEDED(_GetSiteBrowser(IID_PPV_ARG(ICommDlgBrowser3, &pcdb3))))
        return pcdb3->GetCurrentFilter(pszFileSpec, cchFileSpec);
    return S_FALSE;
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::OnPreviewCreated(
    _In_ IShellView *ppshv)
{
    CComPtr<ICommDlgBrowser3> pcdb3;

    if (SUCCEEDED(_GetSiteBrowser(IID_PPV_ARG(ICommDlgBrowser3, &pcdb3))))
        return pcdb3->OnPreviewCreated(ppshv);
    return S_OK;
}

/* IServiceProvider */

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::QueryService(
    _In_ REFGUID guidService,
    _In_ REFIID riid,
    _COM_Outptr_ void **ppv)
{
    if (!ppv)
        return E_POINTER;
    *ppv = NULL;

    /* The browser is the top of the browser chain its view sees */
    if (IsEqualGUID(guidService, SID_SShellBrowser) || IsEqualGUID(guidService, SID_STopLevelBrowser))
        return QueryInterface(riid, ppv);

    if (IsEqualGUID(guidService, IID_IFolderView))
        return m_psv ? m_psv->QueryInterface(riid, ppv) : E_NOINTERFACE;

#ifdef SHELL32_DUIFRAME
    /* Settings the frame keeps for as long as this browser lives */
    if (IsEqualGUID(guidService, SID_PerBrowserPropertyBag))
    {
        if (!m_ppbBrowser &&
            FAILED(SHCreatePropertyBagOnMemory(STGM_READWRITE, IID_PPV_ARG(IPropertyBag, &m_ppbBrowser))))
        {
            return E_OUTOFMEMORY;
        }
        return m_ppbBrowser->QueryInterface(riid, ppv);
    }
#endif

    if (m_punkSite)
        return IUnknown_QueryService(m_punkSite, guidService, riid, ppv);
    return E_NOINTERFACE;
}

/* IObjectWithSite */

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::SetSite(
    _In_opt_ IUnknown *punkSite)
{
    if (punkSite)
        punkSite->AddRef();
    if (m_punkSite)
        m_punkSite->Release();
    m_punkSite = punkSite;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::GetSite(
    _In_ REFIID riid,
    _COM_Outptr_ void **ppvSite)
{
    if (!ppvSite)
        return E_POINTER;
    *ppvSite = NULL;

    if (!m_punkSite)
        return E_FAIL;
    return m_punkSite->QueryInterface(riid, ppvSite);
}

/* IInputObject */

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::UIActivateIO(
    _In_ BOOL fActivate,
    _In_opt_ MSG *pmsg)
{
    UNREFERENCED_PARAMETER(pmsg);

    if (!m_psv)
        return E_FAIL;

    if (fActivate)
    {
        m_psv->UIActivate(SVUIA_ACTIVATE_FOCUS);
        SetFocus(m_hwndView);
    }
    else
    {
        m_psv->UIActivate(SVUIA_ACTIVATE_NOFOCUS);
    }
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::HasFocusIO()
{
    HWND hwndFocus = GetFocus();

    if (m_hwndView && (hwndFocus == m_hwndView || IsChild(m_hwndView, hwndFocus)))
        return S_OK;
    return S_FALSE;
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::TranslateAcceleratorIO(
    _In_ MSG *pmsg)
{
    if (m_pvf && m_pvf->TranslateAcceleratorVF(pmsg) == S_OK)
        return S_OK;
    if (!m_psv)
        return S_FALSE;
    return m_psv->TranslateAccelerator(pmsg);
}

/* IFolderFilterSite */

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::SetFilter(
    _In_ IUnknown *punk)
{
    IFolderFilter *pFilter = NULL;

    if (punk && FAILED(punk->QueryInterface(IID_PPV_ARG(IFolderFilter, &pFilter))))
        return E_NOINTERFACE;

    if (m_pFilter)
        m_pFilter->Release();
    m_pFilter = pFilter;
    return S_OK;
}

/* IViewFrameHost and the DirectUI frame */

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::GetViewFrame(
    _COM_Outptr_ IViewFrame **ppvf)
{
    if (!ppvf)
        return E_POINTER;

    *ppvf = m_pvf;
    if (!m_pvf)
        return E_FAIL;

    m_pvf->AddRef();
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CExplorerBrowser::RefreshViewFrame()
{
#ifdef SHELL32_DUIFRAME
    IUnknown *punkLayout;
    HRESULT hr;

    if (!m_pvf || !m_pidlCurrent)
        return S_FALSE;

    hr = DUIFrame_GetLayoutDefinition(m_pidlCurrent, m_hwndParent, &punkLayout);
    if (SUCCEEDED(hr))
    {
        hr = m_pvf->SetLayoutDefinition(punkLayout);
        punkLayout->Release();
    }
    return hr;
#else
    return S_FALSE;
#endif
}

/* Frames are drawn by DirectUI, without it the view is shown on its own */
BOOL
CExplorerBrowser::_WantsFrame()
{
#ifdef SHELL32_DUIFRAME
    static LONG s_lDirectUI = -1;

    if (!(m_Options & EBO_SHOWFRAMES) || m_fFrameFailed)
        return FALSE;

    if (s_lDirectUI < 0)
        InterlockedExchange(&s_lDirectUI, (LoadLibraryW(L"duser.dll") && LoadLibraryW(L"dui70.dll")) ? 1 : 0);
    return s_lDirectUI == 1;
#else
    return FALSE;
#endif
}

HRESULT
CExplorerBrowser::_AttachToFrame(
    _In_ PCIDLIST_ABSOLUTE pidl,
    _In_ IShellView *psv,
    _In_ HWND hwndView)
{
#ifdef SHELL32_DUIFRAME
    IUnknown *punkLayout;
    HRESULT hr;

    if (!m_pvf)
    {
        RECT rc;

        if (m_hwndHost)
            GetClientRect(m_hwndHost, &rc);
        else
            rc = m_rc;

        hr = DUIFrame_CreateViewFrame(IID_IViewFramePrivate, (void **)&m_pvf);
        if (FAILED(hr))
            return hr;

        hr = m_pvf->CreateFrameWindow(static_cast<IViewFrameHost *>(this), &rc, !IsDarkModeAllowedForApp(), &m_hwndFrame);
        if (FAILED(hr))
            return hr;

        /* Hosted inside another window, the way the common dialogs use it */
        m_pvf->SetMode(VIEWFRAME_MODE_HOSTEDINDIALOG);
    }

    hr = m_pvf->SetShellView(psv, hwndView, static_cast<IServiceProvider *>(this), VIEWFRAME_SKIPLAYOUTUPDATE);
    if (FAILED(hr))
        return hr;

    hr = DUIFrame_GetLayoutDefinition(pidl, m_hwndParent, &punkLayout);
    if (SUCCEEDED(hr))
    {
        hr = m_pvf->SetLayoutDefinition(punkLayout);
        punkLayout->Release();
    }
    return hr;
#else
    UNREFERENCED_PARAMETER(pidl);
    UNREFERENCED_PARAMETER(psv);
    UNREFERENCED_PARAMETER(hwndView);
    return E_NOTIMPL;
#endif
}

void
CExplorerBrowser::_DestroyFrame()
{
    if (!m_pvf)
        return;

    m_pvf->DestroyFrameWindow();
    m_pvf->Release();
    m_pvf = NULL;
    m_hwndFrame = NULL;

    /* The view stands on its own again */
    if (m_hwndView)
    {
        SetParent(m_hwndView, m_hwndHost ? m_hwndHost : m_hwndParent);
        _PositionView();
        ShowWindow(m_hwndView, SW_SHOW);
    }
}
