/*
 * PROJECT:     ReactOS Common Dialogs
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Common item dialog browsing: item view, navigation bar, navigation pane and command bar
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"
#include "itemdlg.h"
#include <strsafe.h>
#include <uxtheme.h>
#include <appdark.h>

WINE_DEFAULT_DEBUG_CHANNEL(commdlg);

#define MAX_HISTORY             64
#define NEWFOLDER_RETRIES       20
#define NEWFOLDER_RETRY_MS      100

/* Images of the standard comctl32 view bitmap */
#define VIEWIMAGE_LARGEICONS    0
#define VIEWIMAGE_SMALLICONS    1
#define VIEWIMAGE_LIST          2
#define VIEWIMAGE_DETAILS       3

typedef struct _VIEW_MODE_ENTRY
{
    UINT idm;
    FOLDERVIEWMODE fvm;
    int iIconSize;
    int iImage;
} VIEW_MODE_ENTRY;

/* In the order the view button cycles through them */
static const VIEW_MODE_ENTRY s_rgViewModes[] =
{
    { IDM_VIEW_LIST,       FVM_LIST,      16,  VIEWIMAGE_LIST },
    { IDM_VIEW_DETAILS,    FVM_DETAILS,   16,  VIEWIMAGE_DETAILS },
    { IDM_VIEW_TILES,      FVM_TILE,      48,  VIEWIMAGE_LARGEICONS },
    { IDM_VIEW_CONTENT,    FVM_CONTENT,   32,  VIEWIMAGE_DETAILS },
    { IDM_VIEW_LARGE,      FVM_ICON,      96,  VIEWIMAGE_LARGEICONS },
    { IDM_VIEW_EXTRALARGE, FVM_ICON,      256, VIEWIMAGE_LARGEICONS },
    { IDM_VIEW_MEDIUM,     FVM_ICON,      48,  VIEWIMAGE_LARGEICONS },
    { IDM_VIEW_SMALL,      FVM_SMALLICON, 16,  VIEWIMAGE_SMALLICONS },
};

static
const VIEW_MODE_ENTRY *
WINAPI
FindViewMode(
    _In_ FOLDERVIEWMODE fvm,
    _In_ int iIconSize)
{
    const VIEW_MODE_ENTRY *pBest = NULL;

    for (UINT i = 0; i < _countof(s_rgViewModes); i++)
    {
        if (s_rgViewModes[i].fvm != fvm)
            continue;
        if (!pBest || abs(s_rgViewModes[i].iIconSize - iIconSize) < abs(pBest->iIconSize - iIconSize))
            pBest = &s_rgViewModes[i];
    }
    return pBest ? pBest : &s_rgViewModes[1];
}

/* The item view */

HRESULT
CFileOpenSave::_CreateBrowser()
{
    FOLDERSETTINGS fs;
    RECT rc = { 0 };
    HRESULT hr;

    hr = CoCreateInstance(CLSID_ExplorerBrowser, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&_peb));
    if (FAILED(hr))
    {
        ERR("No explorer browser, hr 0x%08lx\n", hr);
        return hr;
    }

    /* Frames as Windows asks for them; the dialog keeps its own history for the navigation bar */
    _peb->SetOptions((EXPLORER_BROWSER_OPTIONS)(EBO_SHOWFRAMES | EBO_NOTRAVELLOG | EBO_NOWRAPPERWINDOW | EBO_NOBORDER));

    fs.ViewMode = FVM_DETAILS;
    fs.fFlags = FWF_SHOWSELALWAYS | FWF_NOWEBVIEW;
    if (!(_fos & FOS_ALLOWMULTISELECT))
        fs.fFlags |= FWF_SINGLESEL;

    hr = _peb->Initialize(_hwnd, &rc, &fs);
    if (FAILED(hr))
    {
        ItemDlg_Release(&_peb);
        return hr;
    }

    _peb->SetPropertyBag(L"ComDlg");
    _peb->Advise(static_cast<IExplorerBrowserEvents *>(this), &_dwEbCookie);
    IUnknown_SetSite(_peb, static_cast<IServiceProvider *>(this));
    return S_OK;
}

/* Whether the browser put its view in a frame with its own navigation pane and commands */
BOOL
CFileOpenSave::_BrowserHasFrame()
{
    IViewFrameHost *pvfh;
    IUnknown *pvf = NULL;

    if (!_peb || FAILED(_peb->QueryInterface(IID_IViewFrameHost, (void **)&pvfh)))
        return FALSE;

    if (SUCCEEDED(pvfh->GetViewFrame(&pvf)) && pvf)
        pvf->Release();
    pvfh->Release();
    return pvf != NULL;
}

void
CFileOpenSave::_CreateFallbackPanes()
{
    _CreateCommandBar();
    _CreateNavPane();
    _UpdateCommandBar();
    _SyncTreeSelection();
    _Layout();
}

/* IExplorerPaneVisibility, the panes the browser frame shows */

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::GetPaneState(
    _In_ REFEXPLORERPANE ep,
    _Out_ EXPLORERPANESTATE *peps)
{
    if (!peps || !ep)
        return E_POINTER;
    *peps = EPS_DONTCARE;

    if (IsEqualGUID(*ep, EP_NavPane))
        *peps = EPS_FORCE;
    else if (IsEqualGUID(*ep, EP_QueryPane) || IsEqualGUID(*ep, EP_AdvQueryPane) || IsEqualGUID(*ep, EP_DetailsPane))
        *peps = (EXPLORERPANESTATE)(EPS_DEFAULT_OFF | EPS_FORCE);
    else if (IsEqualGUID(*ep, EP_PreviewPane) && (_fos & FOS_FORCEPREVIEWPANEON))
        *peps = (EXPLORERPANESTATE)(EPS_DEFAULT_ON | EPS_FORCE);
    return S_OK;
}

HRESULT
CFileOpenSave::_GetFolderView(
    _In_ REFIID riid,
    _COM_Outptr_ void **ppv)
{
    *ppv = NULL;
    if (!_peb)
        return E_FAIL;
    return _peb->GetCurrentView(riid, ppv);
}

HRESULT
CFileOpenSave::_GetCurrentFolderItem(
    _COM_Outptr_ IShellItem **ppsi)
{
    *ppsi = NULL;
    if (!_pidlCurrent)
        return E_FAIL;
    return SHCreateItemFromIDList(_pidlCurrent, IID_PPV_ARGS(ppsi));
}

void
CFileOpenSave::_RefreshView()
{
    if (_psv)
        _psv->Refresh();
}

/* Navigation */

HRESULT
CFileOpenSave::_GetStartingFolder(
    _In_ UINT iCandidate,
    _Outptr_ PIDLIST_ABSOLUTE *ppidl)
{
    WCHAR szDir[MAX_PATH];

    *ppidl = NULL;
    switch (iCandidate)
    {
        case 0:
            /* A folder set by the application always wins */
            if (!_pidlSetFolder)
                return E_FAIL;
            *ppidl = ILClone(_pidlSetFolder);
            break;

        case 1:
            if (!_LoadLastVisitedFolder(ppidl))
                return E_FAIL;
            break;

        case 2:
            if (!_pidlDefaultFolder)
                return E_FAIL;
            *ppidl = ILClone(_pidlDefaultFolder);
            break;

        case 3:
        {
            /* The working directory, when it holds files of the current type */
            WIN32_FIND_DATAW fd;
            WCHAR szPattern[MAX_PATH];
            PCWSTR pszSpec = _GetCurrentSpec();
            BOOL fFound = FALSE;

            if (!_fUseWorkingDir || !pszSpec || !GetCurrentDirectoryW(_countof(szDir), szDir))
                return E_FAIL;

            WCHAR szSpec[MAX_PATH];
            StringCchCopyW(szSpec, _countof(szSpec), pszSpec);
            for (PWSTR pszOne = szSpec, pszNext; pszOne && *pszOne && !fFound; pszOne = pszNext)
            {
                pszNext = wcschr(pszOne, L';');
                if (pszNext)
                    *pszNext++ = UNICODE_NULL;
                while (*pszOne == L' ')
                    pszOne++;

                if (SUCCEEDED(StringCchCopyW(szPattern, _countof(szPattern), szDir)) && PathAppendW(szPattern, pszOne))
                {
                    HANDLE hFind = FindFirstFileW(szPattern, &fd);
                    if (hFind != INVALID_HANDLE_VALUE)
                    {
                        do
                        {
                            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                                fFound = TRUE;
                        } while (!fFound && FindNextFileW(hFind, &fd));
                        FindClose(hFind);
                    }
                }
            }

            if (!fFound || FAILED(SHParseDisplayName(szDir, NULL, ppidl, 0, NULL)))
                return E_FAIL;
            break;
        }

        case 4:
            if (FAILED(SHGetKnownFolderIDList(FOLDERID_Documents, 0, NULL, ppidl)))
                return E_FAIL;
            break;

        case 5:
            if (FAILED(SHGetKnownFolderIDList(FOLDERID_Desktop, 0, NULL, ppidl)))
                return E_FAIL;
            break;

        default:
            return E_INVALIDARG;
    }

    return *ppidl ? S_OK : E_OUTOFMEMORY;
}

HRESULT
CFileOpenSave::_NavigateToInitialFolder()
{
    PIDLIST_ABSOLUTE pidl;
    HRESULT hr = E_FAIL;

    for (_iStartCandidate = 0; ; _iStartCandidate++)
    {
        hr = _GetStartingFolder(_iStartCandidate, &pidl);
        if (hr == E_INVALIDARG)
            break;
        if (FAILED(hr))
            continue;

        hr = _NavigateTo(pidl, TRUE);
        ILFree(pidl);
        if (SUCCEEDED(hr) && _pidlCurrent)
            break;
    }

    _fInitialNavDone = TRUE;
    return _pidlCurrent ? S_OK : hr;
}

HRESULT
CFileOpenSave::_NavigateTo(
    _In_ PCIDLIST_ABSOLUTE pidl,
    _In_ BOOL fHistory)
{
    if (!_peb || !pidl)
        return E_INVALIDARG;

    if (fHistory)
        _fTraveling = FALSE;

    return _peb->BrowseToIDList(pidl, SBSP_ABSOLUTE);
}

void
CFileOpenSave::_PushHistory(
    _In_ PCIDLIST_ABSOLUTE pidl)
{
    PIDLIST_ABSOLUTE pidlCopy;

    if (_cHistory && ILIsEqual(_rgHistory[_iHistory].pidl, pidl))
        return;

    pidlCopy = ILClone(pidl);
    if (!pidlCopy)
        return;

    /* Going somewhere new drops everything ahead of the current place */
    if (_cHistory)
    {
        for (UINT i = _iHistory + 1; i < _cHistory; i++)
            ILFree(_rgHistory[i].pidl);
        _cHistory = _iHistory + 1;
    }

    if (_cHistory == MAX_HISTORY)
    {
        ILFree(_rgHistory[0].pidl);
        MoveMemory(&_rgHistory[0], &_rgHistory[1], (_cHistory - 1) * sizeof(*_rgHistory));
        _cHistory--;
    }

    if (!_rgHistory)
    {
        _rgHistory = (HISTORY_ENTRY *)CoTaskMemAlloc(MAX_HISTORY * sizeof(*_rgHistory));
        if (!_rgHistory)
        {
            ILFree(pidlCopy);
            return;
        }
    }

    _rgHistory[_cHistory].pidl = pidlCopy;
    _iHistory = _cHistory++;
}

void
CFileOpenSave::_UpdateNavState()
{
    DWORD dwState = NAVSTATE_LOCATIONCHANGED;

    if (_iHistory > 0)
        dwState |= NAVSTATE_CANGOBACK;
    if (_iHistory + 1 < _cHistory)
        dwState |= NAVSTATE_CANGOFORWARD;

    if (_pnbNavBar)
        _pnbNavBar->SetNavigationState(dwState);

    if (_hwndFallbackNav)
    {
        PIDLIST_ABSOLUTE pidlParent = _pidlCurrent ? ILClone(_pidlCurrent) : NULL;
        BOOL fCanGoUp = pidlParent && ILRemoveLastID(pidlParent) &&
                        (!_pidlNavRoot || ILIsParent(_pidlNavRoot, _pidlCurrent, FALSE));

        ILFree(pidlParent);
        SendMessageW(_hwndFallbackNav, TB_ENABLEBUTTON, IDM_ITEMDLG_BACK, MAKELONG(dwState & NAVSTATE_CANGOBACK, 0));
        SendMessageW(_hwndFallbackNav, TB_ENABLEBUTTON, IDM_ITEMDLG_FORWARD,
                     MAKELONG(dwState & NAVSTATE_CANGOFORWARD, 0));
        SendMessageW(_hwndFallbackNav, TB_ENABLEBUTTON, IDM_ITEMDLG_UP, MAKELONG(fCanGoUp, 0));
        _SetFallbackAddress();
    }
}

void
CFileOpenSave::_NavigateUp()
{
    PIDLIST_ABSOLUTE pidlParent;

    if (!_pidlCurrent || ILIsEmpty(_pidlCurrent))
        return;
    if (_pidlNavRoot && ILIsEqual(_pidlNavRoot, _pidlCurrent))
        return;

    pidlParent = ILClone(_pidlCurrent);
    if (pidlParent && ILRemoveLastID(pidlParent))
        _NavigateTo(pidlParent, TRUE);
    ILFree(pidlParent);
}

/* IExplorerBrowserEvents */

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::OnNavigationPending(
    _In_ PCIDLIST_ABSOLUTE pidlFolder)
{
    IShellItem *psi;
    BOOL fCancel = FALSE;

    /* The navigation root is as far up as the dialog may go */
    if (_pidlNavRoot && !ILIsEqual(_pidlNavRoot, pidlFolder) && !ILIsParent(_pidlNavRoot, pidlFolder, FALSE))
        return E_ACCESSDENIED;

    if (SUCCEEDED(SHCreateItemFromIDList(pidlFolder, IID_PPV_ARGS(&psi))))
    {
        _FireFolderChanging(psi, &fCancel);
        psi->Release();
    }
    if (fCancel)
        return E_ABORT;

    ILFree(_pidlPending);
    _pidlPending = ILClone(pidlFolder);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::OnViewCreated(
    _In_ IShellView *psv)
{
    IFolderView *pfv;

    ItemDlg_Assign(&_psv, psv);
    ItemDlg_Release(&_psfCurrent);
    if (psv && SUCCEEDED(psv->QueryInterface(IID_PPV_ARGS(&pfv))))
    {
        pfv->GetFolder(IID_PPV_ARGS(&_psfCurrent));
        pfv->Release();
    }
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::OnNavigationComplete(
    _In_ PCIDLIST_ABSOLUTE pidlFolder)
{
    PIDLIST_ABSOLUTE pidl = ILClone(pidlFolder);

    if (!pidl)
        return E_OUTOFMEMORY;

    ILFree(_pidlCurrent);
    _pidlCurrent = pidl;
    ILFree(_pidlPending);
    _pidlPending = NULL;

    /* Each folder gets a new view window that starts out light */
    if (_fDarkControls)
        AppDarkRefreshWindow(_hwnd);

    if (_fTraveling)
    {
        _iHistory = min(_iTravelTarget, _cHistory ? _cHistory - 1 : 0);
        _fTraveling = FALSE;
    }
    else
    {
        _PushHistory(pidl);
    }

    if (!(_fos & FOS_NOCHANGEDIR))
    {
        WCHAR szPath[MAX_PATH];

        if (SHGetPathFromIDListW(pidl, szPath))
            SetCurrentDirectoryW(szPath);
    }

    /* A search only covers the folder it was typed in */
    if (_pszSearch)
    {
        CoTaskMemFree(_pszSearch);
        _pszSearch = NULL;
    }

    /* A folder picker names the folder it shows until something is typed or selected */
    if (_fos & FOS_PICKFOLDERS)
    {
        PWSTR pszText = NULL;
        BOOL fReplace = _fNameFromSelection || _fNameFromFolder ||
                        (SUCCEEDED(_GetEditText(&pszText)) && !*pszText);
        PWSTR pszName;

        CoTaskMemFree(pszText);
        _fNameFromFolder = FALSE;
        if (fReplace && SUCCEEDED(SHGetNameFromIDList(pidl, SIGDN_NORMALDISPLAY, &pszName)))
        {
            _fNameFromFolder = SUCCEEDED(_SetEditText(pszName));
            CoTaskMemFree(pszName);
        }
    }

    _fNameFromSelection = FALSE;
    _UpdateNavState();
    _SyncTreeSelection();
    _UpdateAutoCompleteFolder();
    _UpdateCommandBar();

    if (_hwndViewBar && _psv)
    {
        IFolderView2 *pfv2;
        FOLDERVIEWMODE fvm = FVM_DETAILS;
        int iSize = 16;

        if (SUCCEEDED(_psv->QueryInterface(IID_PPV_ARGS(&pfv2))))
        {
            pfv2->GetViewModeAndIconSize(&fvm, &iSize);
            pfv2->Release();
        }
        SendMessageW(_hwndViewBar, TB_CHANGEBITMAP, IDM_ITEMDLG_VIEWMODE, FindViewMode(fvm, iSize)->iImage);
    }

    _FireFolderChange();
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::OnNavigationFailed(
    _In_ PCIDLIST_ABSOLUTE pidlFolder)
{
    UNREFERENCED_PARAMETER(pidlFolder);

    ILFree(_pidlPending);
    _pidlPending = NULL;
    _fTraveling = FALSE;

    /* While opening, the next starting folder is tried instead */
    if (_fInitialNavDone)
        MessageBeep(MB_ICONWARNING);
    return S_OK;
}

/* IShellNavigationTarget, driven by the navigation bar */

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::GoBack()
{
    if (!_iHistory || _iHistory >= _cHistory)
        return E_FAIL;

    _fTraveling = TRUE;
    _iTravelTarget = _iHistory - 1;
    return _peb->BrowseToIDList(_rgHistory[_iTravelTarget].pidl, SBSP_ABSOLUTE);
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::GoForward()
{
    if (_iHistory + 1 >= _cHistory)
        return E_FAIL;

    _fTraveling = TRUE;
    _iTravelTarget = _iHistory + 1;
    return _peb->BrowseToIDList(_rgHistory[_iTravelTarget].pidl, SBSP_ABSOLUTE);
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::Stop()
{
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::Refresh(
    _In_ int lRefreshFlags)
{
    UNREFERENCED_PARAMETER(lRefreshFlags);

    _RefreshView();
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::NavigateToUrl(
    _In_ PCWSTR pszUrl,
    _In_ LONG lNavFlags)
{
    PIDLIST_ABSOLUTE pidl;
    HRESULT hr;

    UNREFERENCED_PARAMETER(lNavFlags);

    if (!pszUrl)
        return E_INVALIDARG;

    hr = SHParseDisplayName(pszUrl, NULL, &pidl, 0, NULL);
    if (FAILED(hr))
        return hr;

    hr = _NavigateTo(pidl, TRUE);
    ILFree(pidl);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::NavigateToPidl(
    _In_ PCIDLIST_ABSOLUTE pidl,
    _In_ LONG lNavFlags)
{
    UNREFERENCED_PARAMETER(lNavFlags);
    return _NavigateTo(pidl, TRUE);
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::PopulateTravelLog(
    _In_ IShellTravelLogUI *pTravelLogUI)
{
    if (!pTravelLogUI || !_cHistory)
        return E_FAIL;

    /* Newest first: forward entries, the current place, then the way back */
    for (UINT i = _cHistory; i-- > 0;)
    {
        WCHAR szName[MAX_PATH];
        DWORD dwFlags;
        PWSTR pszName = NULL;

        if (i == _iHistory)
            dwFlags = TRAVELITEM_CURRENT;
        else
            dwFlags = (i < _iHistory) ? TRAVELITEM_BACK : TRAVELITEM_FORWARD;

        szName[0] = UNICODE_NULL;
        if (SUCCEEDED(SHGetNameFromIDList(_rgHistory[i].pidl, SIGDN_NORMALDISPLAY, &pszName)))
        {
            StringCchCopyW(szName, _countof(szName), pszName);
            CoTaskMemFree(pszName);
        }

        pTravelLogUI->AddTravelLogItem(NAVITEM_HISTORY_BASE + (LONG)i - (LONG)_iHistory, szName, dwFlags);
    }
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::NavigateTravelLog(
    _In_ int nID)
{
    int iTarget = (int)_iHistory + nID - NAVITEM_HISTORY_BASE;

    if (iTarget < 0 || iTarget >= (int)_cHistory)
        return E_INVALIDARG;
    if (iTarget == (int)_iHistory)
        return S_OK;

    _fTraveling = TRUE;
    _iTravelTarget = iTarget;
    return _peb->BrowseToIDList(_rgHistory[iTarget].pidl, SBSP_ABSOLUTE);
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::GetTargetItem(
    _In_ REFIID riid,
    _COM_Outptr_ void **ppv)
{
    if (!ppv)
        return E_POINTER;
    *ppv = NULL;

    if (!_pidlCurrent)
        return E_FAIL;
    return SHCreateItemFromIDList(_pidlCurrent, riid, ppv);
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::GetViewItems(
    _COM_Outptr_ IUnknown **ppItemStore)
{
    *ppItemStore = NULL;
    return E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::GetViewFilters(
    _COM_Outptr_ IUnknown **ppViewFilters)
{
    *ppViewFilters = NULL;
    return E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::GetNavItemTitle(
    _In_ int nItemID,
    _Out_writes_(cchTitle) PWSTR pszTitle,
    _In_ UINT cchTitle)
{
    PWSTR pszName;
    UINT iEntry;
    HRESULT hr;

    if (!pszTitle || !cchTitle)
        return E_INVALIDARG;
    *pszTitle = UNICODE_NULL;

    if (nItemID == NAVITEM_BACK && _iHistory > 0)
        iEntry = _iHistory - 1;
    else if (nItemID == NAVITEM_FORWARD && _iHistory + 1 < _cHistory)
        iEntry = _iHistory + 1;
    else
        return E_FAIL;

    hr = SHGetNameFromIDList(_rgHistory[iEntry].pidl, SIGDN_NORMALDISPLAY, &pszName);
    if (SUCCEEDED(hr))
    {
        hr = StringCchCopyW(pszTitle, cchTitle, pszName);
        CoTaskMemFree(pszName);
    }
    return hr;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::RestoreFrame()
{
    return S_OK;
}

/* IShellSearchTarget, the search box filters the current folder */

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::Search(
    _In_ PCWSTR pszSearchText,
    _In_ DWORD dwCommand)
{
    UNREFERENCED_PARAMETER(dwCommand);

    ItemDlg_SetString(&_pszSearch, (pszSearchText && *pszSearchText) ? pszSearchText : NULL);
    _RefreshView();
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::OnSearchTextNotify(
    _In_ PCWSTR pszSearchText,
    _In_ PCWSTR pszStrippedText,
    _In_ DWORD dwNotify)
{
    PCWSTR pszText = pszStrippedText ? pszStrippedText : pszSearchText;
    BOOL fEmpty = !pszText || !*pszText;

    if (!(dwNotify & (SEARCHNOTIFY_USERPAUSE | SEARCHNOTIFY_FORCE)) && !(fEmpty && _pszSearch))
        return S_OK;

    if ((fEmpty && !_pszSearch) || (_pszSearch && !fEmpty && !wcscmp(_pszSearch, pszText)))
        return S_OK;

    return Search(fEmpty ? NULL : pszText, 0);
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::GetSearchText(
    _Out_writes_(cch) PWSTR pszSearchText,
    _In_ UINT cch)
{
    if (!pszSearchText || !cch)
        return E_INVALIDARG;
    return StringCchCopyW(pszSearchText, cch, _pszSearch ? _pszSearch : L"");
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::GetPromptText(
    _Out_writes_(cch) PWSTR pszPromptText,
    _In_ UINT cch)
{
    PWSTR pszName = NULL, pszPrompt = NULL;
    HRESULT hr;

    if (!pszPromptText || !cch)
        return E_INVALIDARG;
    *pszPromptText = UNICODE_NULL;

    if (!_pidlCurrent || FAILED(SHGetNameFromIDList(_pidlCurrent, SIGDN_NORMALDISPLAY, &pszName)))
        return E_FAIL;

    hr = ItemDlg_FormatString(IDS_ITEMDLG_SEARCHPROMPT, &pszPrompt, pszName);
    if (SUCCEEDED(hr))
        hr = StringCchCopyW(pszPromptText, cch, pszPrompt);
    CoTaskMemFree(pszPrompt);
    CoTaskMemFree(pszName);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::GetACEnumString(
    _COM_Outptr_ IEnumString **ppEnumString)
{
    *ppEnumString = NULL;
    return E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::GetMenu(
    _Out_ HMENU *phmenu)
{
    *phmenu = NULL;
    return E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::InitMenuPopup(
    _In_ HMENU hMenu)
{
    UNREFERENCED_PARAMETER(hMenu);
    return E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::OnMenuCommand(
    _In_ DWORD dwCmd)
{
    UNREFERENCED_PARAMETER(dwCmd);
    return E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::Enter(
    _In_ IUnknown *pSearchScope)
{
    UNREFERENCED_PARAMETER(pSearchScope);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::Exit()
{
    return S_OK;
}

/* Navigation bar */

void
CFileOpenSave::_CreateNavigationBar()
{
    HRESULT hr;

    hr = CoCreateInstance(CLSID_NavBar, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&_pdwNavBar));
    if (SUCCEEDED(hr))
    {
        IUnknown_SetSite(_pdwNavBar, static_cast<IDockingWindowSite *>(this));
        if (SUCCEEDED(_pdwNavBar->QueryInterface(IID_IShellNavigationBand, (void **)&_pnbNavBar)))
            _pnbNavBar->SetNavigationTarget(static_cast<IShellNavigationTarget *>(this));

        _pdwNavBar->ShowDW(TRUE);
        _pdwNavBar->GetWindow(&_hwndNavBar);
    }

    if (!_hwndNavBar)
    {
        WARN("No navigation bar, hr 0x%08lx\n", hr);
        if (_pdwNavBar)
        {
            IUnknown_SetSite(_pdwNavBar, NULL);
            ItemDlg_Release(&_pnbNavBar);
            ItemDlg_Release(&_pdwNavBar);
        }
        _CreateFallbackNavBar();
    }
}

/* Plain back, forward and up buttons with an address box, used without ExplorerFrame */
void
CFileOpenSave::_CreateFallbackNavBar()
{
    TBBUTTON rgtbb[3] = { 0 };
    TBADDBITMAP tbab;
    int iViewBase;

    _hwndFallbackNav = CreateWindowExW(0, TOOLBARCLASSNAMEW, NULL,
                                       WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBSTYLE_FLAT | TBSTYLE_TOOLTIPS |
                                       CCS_NODIVIDER | CCS_NORESIZE | CCS_NOPARENTALIGN,
                                       0, 0, 0, 0, _hwnd, (HMENU)IDC_ITEMDLG_FALLBACKNAV, COMDLG32_hInstance, NULL);
    if (!_hwndFallbackNav)
        return;

    SendMessageW(_hwndFallbackNav, TB_BUTTONSTRUCTSIZE, sizeof(TBBUTTON), 0);
    tbab.hInst = HINST_COMMCTRL;
    tbab.nID = IDB_HIST_SMALL_COLOR;
    SendMessageW(_hwndFallbackNav, TB_ADDBITMAP, 0, (LPARAM)&tbab);
    tbab.nID = IDB_VIEW_SMALL_COLOR;
    iViewBase = (int)SendMessageW(_hwndFallbackNav, TB_ADDBITMAP, 0, (LPARAM)&tbab);

    rgtbb[0].iBitmap = HIST_BACK;
    rgtbb[0].idCommand = IDM_ITEMDLG_BACK;
    rgtbb[1].iBitmap = HIST_FORWARD;
    rgtbb[1].idCommand = IDM_ITEMDLG_FORWARD;
    rgtbb[2].iBitmap = iViewBase + VIEW_PARENTFOLDER;
    rgtbb[2].idCommand = IDM_ITEMDLG_UP;
    for (UINT i = 0; i < _countof(rgtbb); i++)
        rgtbb[i].fsStyle = BTNS_BUTTON;
    SendMessageW(_hwndFallbackNav, TB_ADDBUTTONSW, _countof(rgtbb), (LPARAM)rgtbb);

    _hwndAddress = CreateWindowExW(WS_EX_CLIENTEDGE, WC_EDITW, NULL,
                                   WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                   0, 0, 0, 0, _hwnd, (HMENU)IDC_ITEMDLG_ADDRESS, COMDLG32_hInstance, NULL);
    if (_hwndAddress)
    {
        SendMessageW(_hwndAddress, WM_SETFONT, (WPARAM)_hfont, FALSE);
        SHAutoComplete(_hwndAddress, SHACF_FILESYS_DIRS);
    }
}

void
CFileOpenSave::_SetFallbackAddress()
{
    PWSTR pszName;

    if (!_hwndAddress || !_pidlCurrent)
        return;

    if (SUCCEEDED(SHGetNameFromIDList(_pidlCurrent, SIGDN_DESKTOPABSOLUTEEDITING, &pszName)))
    {
        SetWindowTextW(_hwndAddress, pszName);
        CoTaskMemFree(pszName);
    }
}

void
CFileOpenSave::_NavigateFallbackAddress()
{
    WCHAR szText[MAX_PATH * 2];

    GetWindowTextW(_hwndAddress, szText, _countof(szText));
    if (FAILED(NavigateToUrl(szText, 0)))
    {
        MessageBeep(MB_ICONWARNING);
        _SetFallbackAddress();
    }
}

/* Navigation pane */

void
CFileOpenSave::_CreateNavPane()
{
    static const KNOWNFOLDERID *rgPinned[] =
    {
        &FOLDERID_Desktop,
        &FOLDERID_Downloads,
        &FOLDERID_Documents,
        &FOLDERID_Pictures,
        &FOLDERID_Music,
        &FOLDERID_Videos
    };
    RECT rc = { 0 };
    SHCONTF grfRoots = SHCONTF_FOLDERS;
    IOleWindow *pow;
    IShellItem *psi;
    HRESULT hr;

    hr = CoCreateInstance(CLSID_NamespaceTreeControl, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&_pnstc));
    if (FAILED(hr))
    {
        WARN("No navigation pane, hr 0x%08lx\n", hr);
        return;
    }

    hr = _pnstc->Initialize(_hwnd, &rc, NSTCS_HASEXPANDOS | NSTCS_FADEINOUTEXPANDOS | NSTCS_FULLROWSELECT |
                                       NSTCS_SHOWSELECTIONALWAYS | NSTCS_AUTOHSCROLL | NSTCS_ROOTHASEXPANDO |
                                       NSTCS_NOEDITLABELS | NSTCS_TABSTOP);
    if (FAILED(hr))
    {
        ItemDlg_Release(&_pnstc);
        return;
    }

    if (_fos & FOS_FORCESHOWHIDDEN)
        grfRoots |= SHCONTF_INCLUDEHIDDEN;

    _pnstc->TreeAdvise(static_cast<INameSpaceTreeControlEvents *>(this), &_dwTreeCookie);
    if (SUCCEEDED(_pnstc->QueryInterface(IID_PPV_ARGS(&pow))))
    {
        pow->GetWindow(&_hwndTree);
        pow->Release();
    }

    if (_pidlNavRoot)
    {
        if (SUCCEEDED(SHCreateItemFromIDList(_pidlNavRoot, IID_PPV_ARGS(&psi))))
        {
            _AddTreeRoot(psi, grfRoots, NSTCRS_VISIBLE | NSTCRS_EXPANDED, FALSE);
            psi->Release();
        }
        return;
    }

    /*
     * Pinned places, then This PC opened up to its drives, then the network.
     * The pinned ones are their file system folders, the desktop root would hold everything.
     */
    for (UINT i = 0; i < _countof(rgPinned); i++)
    {
        PWSTR pszPath;

        if (FAILED(SHGetKnownFolderPath(*rgPinned[i], KF_FLAG_DEFAULT, NULL, &pszPath)))
            continue;
        if (SUCCEEDED(SHCreateItemFromParsingName(pszPath, NULL, IID_PPV_ARGS(&psi))))
        {
            _AddTreeRoot(psi, grfRoots, NSTCRS_VISIBLE, FALSE);
            psi->Release();
        }
        CoTaskMemFree(pszPath);
    }

    if (SUCCEEDED(SHGetKnownFolderItem(FOLDERID_ComputerFolder, KF_FLAG_DEFAULT, NULL, IID_PPV_ARGS(&psi))))
    {
        _AddTreeRoot(psi, grfRoots, NSTCRS_VISIBLE | NSTCRS_EXPANDED, FALSE);
        psi->Release();
    }

    if (SUCCEEDED(SHGetKnownFolderItem(FOLDERID_NetworkFolder, KF_FLAG_DEFAULT, NULL, IID_PPV_ARGS(&psi))))
    {
        _AddTreeRoot(psi, grfRoots, NSTCRS_VISIBLE, FALSE);
        psi->Release();
    }

    /* Places from AddPlace go above or below the standard ones */
    for (UINT i = 0; i < _cPlaces; i++)
    {
        if (FAILED(SHCreateItemFromIDList(_rgPlaces[i].pidl, IID_PPV_ARGS(&psi))))
            continue;
        _AddTreeRoot(psi, grfRoots, NSTCRS_VISIBLE, _rgPlaces[i].fdap == FDAP_TOP);
        psi->Release();
    }
}

void
CFileOpenSave::_AddTreeRoot(
    _In_ IShellItem *psi,
    _In_ SHCONTF grfFlags,
    _In_ NSTCROOTSTYLE nstcrs,
    _In_ BOOL fTop)
{
    PIDLIST_ABSOLUTE *rgNew;
    PIDLIST_ABSOLUTE pidl;
    HRESULT hr;

    if (fTop)
        hr = _pnstc->InsertRoot(0, psi, grfFlags, nstcrs, NULL);
    else
        hr = _pnstc->AppendRoot(psi, grfFlags, nstcrs, NULL);
    if (FAILED(hr) || FAILED(SHGetIDListFromObject(psi, &pidl)))
        return;

    /* Remembered so the pane highlights a root when the view shows it */
    rgNew = (PIDLIST_ABSOLUTE *)CoTaskMemRealloc(_rgTreeRoots, (_cTreeRoots + 1) * sizeof(*rgNew));
    if (!rgNew)
    {
        ILFree(pidl);
        return;
    }
    _rgTreeRoots = rgNew;
    _rgTreeRoots[_cTreeRoots++] = pidl;
}

void
CFileOpenSave::_SyncTreeSelection()
{
    IShellItem *psi;
    WCHAR szCurrent[MAX_PATH];
    BOOL fHasPath;

    if (!_pnstc || !_pidlCurrent)
        return;

    fHasPath = SHGetPathFromIDListW(_pidlCurrent, szCurrent);

    /* Only the places listed in the pane are highlighted, the pane does not open up to follow */
    for (UINT i = 0; i < _cTreeRoots; i++)
    {
        WCHAR szRoot[MAX_PATH];

        /* Known folders reach the same directory through more than one ID list */
        if (!ILIsEqual(_rgTreeRoots[i], _pidlCurrent) &&
            (!fHasPath || !SHGetPathFromIDListW(_rgTreeRoots[i], szRoot) || _wcsicmp(szRoot, szCurrent)))
        {
            continue;
        }

        if (SUCCEEDED(SHCreateItemFromIDList(_rgTreeRoots[i], IID_PPV_ARGS(&psi))))
        {
            _fSyncingTree = TRUE;
            _pnstc->SetItemState(psi, NSTCIS_SELECTED, NSTCIS_SELECTED);
            _fSyncingTree = FALSE;
            psi->Release();
        }
        break;
    }
}

/* INameSpaceTreeControlEvents */

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::OnItemClick(
    _In_ IShellItem *psi,
    _In_ NSTCEHITTEST nstceHitTest,
    _In_ NSTCECLICKTYPE nstceClickType)
{
    PIDLIST_ABSOLUTE pidl;

    /* A click on the selected item still goes back to it */
    if ((nstceHitTest & (NSTCEHT_ONITEMICON | NSTCEHT_ONITEMLABEL)) && nstceClickType == NSTCECT_LBUTTON &&
        SUCCEEDED(SHGetIDListFromObject(psi, &pidl)))
    {
        if (!_pidlCurrent || !ILIsEqual(pidl, _pidlCurrent))
            _NavigateTo(pidl, TRUE);
        ILFree(pidl);
    }
    return S_FALSE;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::OnPropertyItemCommit(
    _In_ IShellItem *psi)
{
    UNREFERENCED_PARAMETER(psi);
    return S_FALSE;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::OnItemStateChanging(
    _In_ IShellItem *psi,
    _In_ NSTCITEMSTATE nstcisMask,
    _In_ NSTCITEMSTATE nstcisState)
{
    UNREFERENCED_PARAMETER(psi);
    UNREFERENCED_PARAMETER(nstcisMask);
    UNREFERENCED_PARAMETER(nstcisState);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::OnItemStateChanged(
    _In_ IShellItem *psi,
    _In_ NSTCITEMSTATE nstcisMask,
    _In_ NSTCITEMSTATE nstcisState)
{
    UNREFERENCED_PARAMETER(psi);
    UNREFERENCED_PARAMETER(nstcisMask);
    UNREFERENCED_PARAMETER(nstcisState);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::OnSelectionChanged(
    _In_ IShellItemArray *psiaSelection)
{
    IShellItem *psi;
    PIDLIST_ABSOLUTE pidl;

    /* Only the user moving through the pane navigates, not the pane settling on an item */
    if (_fSyncingTree || !psiaSelection || !_hwndTree || !IsChild(_hwndTree, GetFocus()))
        return S_OK;
    if (FAILED(psiaSelection->GetItemAt(0, &psi)))
        return S_OK;

    if (SUCCEEDED(SHGetIDListFromObject(psi, &pidl)))
    {
        if (!_pidlCurrent || !ILIsEqual(pidl, _pidlCurrent))
            _NavigateTo(pidl, TRUE);
        ILFree(pidl);
    }
    psi->Release();
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::OnKeyboardInput(
    _In_ UINT uMsg,
    _In_ WPARAM wParam,
    _In_ LPARAM lParam)
{
    UNREFERENCED_PARAMETER(uMsg);
    UNREFERENCED_PARAMETER(wParam);
    UNREFERENCED_PARAMETER(lParam);
    return S_FALSE;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::OnBeforeExpand(
    _In_ IShellItem *psi)
{
    UNREFERENCED_PARAMETER(psi);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::OnAfterExpand(
    _In_ IShellItem *psi)
{
    UNREFERENCED_PARAMETER(psi);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::OnBeginLabelEdit(
    _In_ IShellItem *psi)
{
    UNREFERENCED_PARAMETER(psi);
    return S_FALSE;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::OnEndLabelEdit(
    _In_ IShellItem *psi)
{
    UNREFERENCED_PARAMETER(psi);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::OnGetToolTip(
    _In_ IShellItem *psi,
    _Out_writes_(cchTip) LPWSTR pszTip,
    _In_ int cchTip)
{
    UNREFERENCED_PARAMETER(psi);
    UNREFERENCED_PARAMETER(pszTip);
    UNREFERENCED_PARAMETER(cchTip);
    return E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::OnBeforeItemDelete(
    _In_ IShellItem *psi)
{
    UNREFERENCED_PARAMETER(psi);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::OnItemAdded(
    _In_ IShellItem *psi,
    _In_ BOOL fIsRoot)
{
    UNREFERENCED_PARAMETER(psi);
    UNREFERENCED_PARAMETER(fIsRoot);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::OnItemDeleted(
    _In_ IShellItem *psi,
    _In_ BOOL fIsRoot)
{
    UNREFERENCED_PARAMETER(psi);
    UNREFERENCED_PARAMETER(fIsRoot);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::OnBeforeContextMenu(
    _In_opt_ IShellItem *psi,
    _In_ REFIID riid,
    _COM_Outptr_result_maybenull_ void **ppv)
{
    UNREFERENCED_PARAMETER(psi);
    UNREFERENCED_PARAMETER(riid);
    *ppv = NULL;
    return E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::OnAfterContextMenu(
    _In_ IShellItem *psi,
    _In_ IContextMenu *pcmIn,
    _In_ REFIID riid,
    _COM_Outptr_result_maybenull_ void **ppv)
{
    UNREFERENCED_PARAMETER(psi);
    UNREFERENCED_PARAMETER(pcmIn);
    UNREFERENCED_PARAMETER(riid);
    *ppv = NULL;
    return E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::OnBeforeStateImageChange(
    _In_ IShellItem *psi)
{
    UNREFERENCED_PARAMETER(psi);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::OnGetDefaultIconIndex(
    _In_ IShellItem *psi,
    _Out_ int *piDefaultIcon,
    _Out_ int *piOpenIcon)
{
    UNREFERENCED_PARAMETER(psi);
    *piDefaultIcon = -1;
    *piOpenIcon = -1;
    return E_NOTIMPL;
}

/* Command bar */

void
CFileOpenSave::_CreateCommandBar()
{
    TBBUTTON rgtbb[2] = { 0 };
    TBBUTTON tbbView = { 0 };
    TBADDBITMAP tbab;
    PWSTR pszOrganize = ItemDlg_LoadString(IDS_ITEMDLG_ORGANIZE);
    PWSTR pszNewFolder = ItemDlg_LoadString(IDS_ITEMDLG_NEWFOLDER);
    const DWORD dwStyle = WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBSTYLE_FLAT | TBSTYLE_LIST | TBSTYLE_TOOLTIPS |
                          TBSTYLE_TRANSPARENT | CCS_NODIVIDER | CCS_NORESIZE | CCS_NOPARENTALIGN;

    _hwndCmdBar = CreateWindowExW(0, TOOLBARCLASSNAMEW, NULL, dwStyle, 0, 0, 0, 0, _hwnd,
                                  (HMENU)IDC_ITEMDLG_CMDBAR, COMDLG32_hInstance, NULL);
    if (_hwndCmdBar)
    {
        SendMessageW(_hwndCmdBar, TB_BUTTONSTRUCTSIZE, sizeof(TBBUTTON), 0);
        SendMessageW(_hwndCmdBar, TB_SETEXTENDEDSTYLE, 0, TBSTYLE_EX_MIXEDBUTTONS | TBSTYLE_EX_DRAWDDARROWS);
        SendMessageW(_hwndCmdBar, WM_SETFONT, (WPARAM)_hfont, FALSE);
        SendMessageW(_hwndCmdBar, TB_SETIMAGELIST, 0, 0);
        SendMessageW(_hwndCmdBar, TB_SETPADDING, 0, MAKELPARAM(_Scale(14), _Scale(10)));

        rgtbb[0].iBitmap = I_IMAGENONE;
        rgtbb[0].idCommand = IDM_ITEMDLG_ORGANIZE;
        rgtbb[0].fsState = TBSTATE_ENABLED;
        rgtbb[0].fsStyle = BTNS_WHOLEDROPDOWN | BTNS_AUTOSIZE | BTNS_SHOWTEXT;
        rgtbb[0].iString = (INT_PTR)(pszOrganize ? pszOrganize : L"");
        rgtbb[1].iBitmap = I_IMAGENONE;
        rgtbb[1].idCommand = IDM_ITEMDLG_NEWFOLDER;
        rgtbb[1].fsState = TBSTATE_ENABLED;
        rgtbb[1].fsStyle = BTNS_AUTOSIZE | BTNS_SHOWTEXT;
        rgtbb[1].iString = (INT_PTR)(pszNewFolder ? pszNewFolder : L"");
        SendMessageW(_hwndCmdBar, TB_ADDBUTTONSW, _countof(rgtbb), (LPARAM)rgtbb);
        SendMessageW(_hwndCmdBar, TB_AUTOSIZE, 0, 0);
    }
    CoTaskMemFree(pszOrganize);
    CoTaskMemFree(pszNewFolder);

    /* The view mode button sits on the right end of the bar */
    _hwndViewBar = CreateWindowExW(0, TOOLBARCLASSNAMEW, NULL, dwStyle & ~TBSTYLE_LIST, 0, 0, 0, 0, _hwnd,
                                   (HMENU)IDC_ITEMDLG_VIEWBAR, COMDLG32_hInstance, NULL);
    if (_hwndViewBar)
    {
        SendMessageW(_hwndViewBar, TB_BUTTONSTRUCTSIZE, sizeof(TBBUTTON), 0);
        SendMessageW(_hwndViewBar, TB_SETEXTENDEDSTYLE, 0, TBSTYLE_EX_DRAWDDARROWS);
        tbab.hInst = HINST_COMMCTRL;
        tbab.nID = IDB_VIEW_SMALL_COLOR;
        SendMessageW(_hwndViewBar, TB_ADDBITMAP, 0, (LPARAM)&tbab);

        tbbView.iBitmap = VIEWIMAGE_DETAILS;
        tbbView.idCommand = IDM_ITEMDLG_VIEWMODE;
        tbbView.fsState = TBSTATE_ENABLED;
        tbbView.fsStyle = BTNS_DROPDOWN;
        tbbView.iString = -1;
        SendMessageW(_hwndViewBar, TB_ADDBUTTONSW, 1, (LPARAM)&tbbView);
        SendMessageW(_hwndViewBar, TB_AUTOSIZE, 0, 0);
    }
}

void
CFileOpenSave::_UpdateCommandBar()
{
    SFGAOF sfgao = SFGAO_FILESYSTEM;
    IShellItem *psi;
    BOOL fFileSystem = FALSE;

    if (!_hwndCmdBar)
        return;

    if (SUCCEEDED(_GetCurrentFolderItem(&psi)))
    {
        fFileSystem = SUCCEEDED(psi->GetAttributes(SFGAO_FILESYSTEM, &sfgao)) && (sfgao & SFGAO_FILESYSTEM);
        psi->Release();
    }
    SendMessageW(_hwndCmdBar, TB_ENABLEBUTTON, IDM_ITEMDLG_NEWFOLDER, MAKELONG(fFileSystem, 0));
}

LRESULT
CFileOpenSave::_OnNotify(
    _In_ NMHDR *pnmh)
{
    switch (pnmh->code)
    {
        case TBN_DROPDOWN:
        {
            NMTOOLBARW *pnmtb = (NMTOOLBARW *)pnmh;

            if (pnmtb->iItem == IDM_ITEMDLG_ORGANIZE)
                _ShowOrganizeMenu();
            else if (pnmtb->iItem == IDM_ITEMDLG_VIEWMODE)
                _ShowViewMenu(FALSE);
            return TBDDRET_DEFAULT;
        }

        case TTN_GETDISPINFOW:
        {
            NMTTDISPINFOW *pnmtdi = (NMTTDISPINFOW *)pnmh;
            UINT ids = 0;

            switch (pnmtdi->hdr.idFrom)
            {
                case IDM_ITEMDLG_VIEWMODE:
                    ids = IDS_ITEMDLG_CHANGEVIEW;
                    break;
                case IDM_ITEMDLG_BACK:
                    ids = IDS_ITEMDLG_BACK;
                    break;
                case IDM_ITEMDLG_FORWARD:
                    ids = IDS_ITEMDLG_FORWARD;
                    break;
                case IDM_ITEMDLG_UP:
                    ids = IDS_ITEMDLG_UP;
                    break;
            }

            if (ids)
            {
                pnmtdi->hinst = COMDLG32_hInstance;
                pnmtdi->lpszText = MAKEINTRESOURCEW(ids);
            }
            return 0;
        }

        case BCN_DROPDOWN:
        {
            PCUSTOM_CONTROL pctl = _FindControlByWindow(pnmh->hwndFrom);

            if (pctl)
                _ShowControlMenu(pctl);
            return 0;
        }
    }
    return 0;
}

static
void
WINAPI
GetToolbarButtonScreenRect(
    _In_ HWND hwndToolbar,
    _In_ UINT idCommand,
    _Out_ RECT *prc)
{
    SendMessageW(hwndToolbar, TB_GETRECT, idCommand, (LPARAM)prc);
    MapWindowPoints(hwndToolbar, NULL, (POINT *)prc, 2);
}

void
CFileOpenSave::_ShowOrganizeMenu()
{
    HMENU hmenuRes, hmenu;
    IShellItemArray *psia = NULL;
    DWORD cSelected = 0;
    RECT rc;
    UINT idm;

    hmenuRes = LoadMenuW(COMDLG32_hInstance, MAKEINTRESOURCEW(IDM_ITEMDLG_ORGANIZEMENU));
    if (!hmenuRes)
        return;
    hmenu = GetSubMenu(hmenuRes, 0);

    if (SUCCEEDED(GetSelectedItems(&psia)))
    {
        psia->GetCount(&cSelected);
        psia->Release();
    }

    if (!cSelected)
    {
        static const UINT rgidmNeedSelection[] =
        {
            IDM_ORG_CUT, IDM_ORG_COPY, IDM_ORG_DELETE, IDM_ORG_RENAME, IDM_ORG_PROPERTIES
        };

        for (UINT i = 0; i < _countof(rgidmNeedSelection); i++)
            EnableMenuItem(hmenu, rgidmNeedSelection[i], MF_BYCOMMAND | MF_GRAYED);
    }
    else if (cSelected > 1)
    {
        EnableMenuItem(hmenu, IDM_ORG_RENAME, MF_BYCOMMAND | MF_GRAYED);
    }

    GetToolbarButtonScreenRect(_hwndCmdBar, IDM_ITEMDLG_ORGANIZE, &rc);
    SendMessageW(_hwndCmdBar, TB_PRESSBUTTON, IDM_ITEMDLG_ORGANIZE, MAKELONG(TRUE, 0));
    idm = TrackPopupMenuEx(hmenu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_VERTICAL, rc.left, rc.bottom,
                           _hwnd, NULL);
    SendMessageW(_hwndCmdBar, TB_PRESSBUTTON, IDM_ITEMDLG_ORGANIZE, MAKELONG(FALSE, 0));
    DestroyMenu(hmenuRes);

    switch (idm)
    {
        case IDM_ORG_CUT:
            _InvokeSelectionVerb("cut", FALSE);
            break;

        case IDM_ORG_COPY:
            _InvokeSelectionVerb("copy", FALSE);
            break;

        case IDM_ORG_PASTE:
            _InvokeSelectionVerb("paste", TRUE);
            break;

        case IDM_ORG_DELETE:
            _InvokeSelectionVerb("delete", FALSE);
            break;

        case IDM_ORG_PROPERTIES:
            _InvokeSelectionVerb("properties", FALSE);
            break;

        case IDM_ORG_SELECTALL:
        {
            IFolderView *pfv;
            int cItems = 0;

            if (SUCCEEDED(_GetFolderView(IID_PPV_ARGS(&pfv))))
            {
                pfv->ItemCount(SVGIO_ALLVIEW, &cItems);
                for (int i = 0; i < cItems; i++)
                    pfv->SelectItem(i, SVSI_SELECT);
                pfv->Release();
            }
            break;
        }

        case IDM_ORG_RENAME:
        {
            IFolderView *pfv;
            int iFocus = -1;

            if (SUCCEEDED(_GetFolderView(IID_PPV_ARGS(&pfv))))
            {
                if (SUCCEEDED(pfv->GetFocusedItem(&iFocus)) && iFocus >= 0)
                    pfv->SelectItem(iFocus, SVSI_EDIT | SVSI_SELECT | SVSI_DESELECTOTHERS | SVSI_FOCUSED);
                pfv->Release();
            }
            break;
        }

        case IDM_ORG_CLOSE:
            _EndDialog(HRESULT_FROM_WIN32(ERROR_CANCELLED));
            break;
    }
}

void
CFileOpenSave::_InvokeSelectionVerb(
    _In_ PCSTR pszVerb,
    _In_ BOOL fBackground)
{
    IContextMenu *pcm;
    HMENU hmenu;

    if (!_psv || FAILED(_psv->GetItemObject(fBackground ? SVGIO_BACKGROUND : SVGIO_SELECTION, IID_PPV_ARGS(&pcm))))
        return;

    hmenu = CreatePopupMenu();
    if (hmenu)
    {
        if (SUCCEEDED(pcm->QueryContextMenu(hmenu, 0, 1, 0x7FFF, CMF_NORMAL)))
        {
            CMINVOKECOMMANDINFO ici = { sizeof(ici) };

            ici.hwnd = _hwnd;
            ici.lpVerb = pszVerb;
            ici.nShow = SW_SHOWNORMAL;
            pcm->InvokeCommand(&ici);
        }
        DestroyMenu(hmenu);
    }
    pcm->Release();
}

void
CFileOpenSave::_ShowViewMenu(
    _In_ BOOL fCycle)
{
    IFolderView2 *pfv2 = NULL;
    IFolderView *pfv;
    FOLDERVIEWMODE fvm = FVM_DETAILS;
    int iSize = 16;
    const VIEW_MODE_ENTRY *pCurrent, *pNew = NULL;

    if (FAILED(_GetFolderView(IID_PPV_ARGS(&pfv))))
        return;

    if (SUCCEEDED(pfv->QueryInterface(IID_PPV_ARGS(&pfv2))))
        pfv2->GetViewModeAndIconSize(&fvm, &iSize);
    else
        pfv->GetCurrentViewMode((UINT *)&fvm);
    pCurrent = FindViewMode(fvm, iSize);

    if (fCycle)
    {
        /* The button itself steps to the next of the first four modes */
        UINT i = (UINT)(pCurrent - s_rgViewModes);
        pNew = &s_rgViewModes[(i + 1) % 5];
    }
    else
    {
        HMENU hmenuRes = LoadMenuW(COMDLG32_hInstance, MAKEINTRESOURCEW(IDM_ITEMDLG_VIEWMENU));

        if (hmenuRes)
        {
            HMENU hmenu = GetSubMenu(hmenuRes, 0);
            RECT rc;
            UINT idm;

            CheckMenuRadioItem(hmenu, IDM_VIEW_EXTRALARGE, IDM_VIEW_CONTENT, pCurrent->idm, MF_BYCOMMAND);
            GetToolbarButtonScreenRect(_hwndViewBar, IDM_ITEMDLG_VIEWMODE, &rc);
            idm = TrackPopupMenuEx(hmenu, TPM_RETURNCMD | TPM_RIGHTALIGN | TPM_TOPALIGN | TPM_VERTICAL,
                                   rc.right, rc.bottom, _hwnd, NULL);
            DestroyMenu(hmenuRes);

            for (UINT i = 0; i < _countof(s_rgViewModes); i++)
            {
                if (s_rgViewModes[i].idm == idm)
                    pNew = &s_rgViewModes[i];
            }
        }
    }

    if (pNew)
    {
        if (pfv2)
            pfv2->SetViewModeAndIconSize(pNew->fvm, pNew->iIconSize);
        else
            pfv->SetCurrentViewMode(pNew->fvm);
        SendMessageW(_hwndViewBar, TB_CHANGEBITMAP, IDM_ITEMDLG_VIEWMODE, pNew->iImage);
    }

    if (pfv2)
        pfv2->Release();
    pfv->Release();
}

void
CFileOpenSave::_CreateNewFolder()
{
    WCHAR szFolder[MAX_PATH], szPath[MAX_PATH], szName[MAX_PATH];
    PWSTR pszBase;
    BOOL fCreated = FALSE;

    if (!_pidlCurrent || !SHGetPathFromIDListW(_pidlCurrent, szFolder))
        return;

    pszBase = ItemDlg_LoadString(IDS_ITEMDLG_NEWFOLDER);
    if (!pszBase)
        return;

    /* "New folder", then "New folder (2)" and so on */
    for (UINT i = 1; i < 1000 && !fCreated; i++)
    {
        if (i == 1)
            StringCchCopyW(szName, _countof(szName), pszBase);
        else
            StringCchPrintfW(szName, _countof(szName), L"%s (%u)", pszBase, i);

        StringCchCopyW(szPath, _countof(szPath), szFolder);
        if (!PathAppendW(szPath, szName))
            break;

        if (CreateDirectoryW(szPath, NULL))
            fCreated = TRUE;
        else if (GetLastError() != ERROR_ALREADY_EXISTS)
            break;
    }
    CoTaskMemFree(pszBase);

    if (!fCreated)
    {
        MessageBeep(MB_ICONWARNING);
        return;
    }

    SHChangeNotify(SHCNE_MKDIR, SHCNF_PATHW | SHCNF_FLUSH, szPath, NULL);
    ItemDlg_SetString(&_pszNewFolder, szName);
    _cNewFolderTries = 0;
    PostMessageW(_hwnd, WM_ITEMDLG_SELECTNEW, 0, 0);
}

void
CFileOpenSave::_SelectNewFolder()
{
    PITEMID_CHILD pidlChild = NULL;
    HRESULT hr = E_FAIL;

    if (!_pszNewFolder || !_psfCurrent || !_psv)
        return;

    if (SUCCEEDED(_psfCurrent->ParseDisplayName(_hwnd, NULL, _pszNewFolder, NULL, (PIDLIST_RELATIVE *)&pidlChild, NULL)))
    {
        hr = _psv->SelectItem(pidlChild, SVSI_EDIT | SVSI_SELECT | SVSI_DESELECTOTHERS | SVSI_ENSUREVISIBLE |
                                         SVSI_FOCUSED);
        ILFree(pidlChild);
    }

    /* The view learns about the folder through change notification, which can lag */
    if (FAILED(hr) && ++_cNewFolderTries < NEWFOLDER_RETRIES)
    {
        SetTimer(_hwnd, WM_ITEMDLG_SELECTNEW, NEWFOLDER_RETRY_MS, NULL);
        return;
    }

    CoTaskMemFree(_pszNewFolder);
    _pszNewFolder = NULL;
}
