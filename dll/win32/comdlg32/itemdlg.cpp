/*
 * PROJECT:     ReactOS Common Dialogs
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Common item dialog object, its IFileDialog methods and the dialog window
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"
#include <initguid.h>
#include "itemdlg.h"
#include <strsafe.h>
#include <uxtheme.h>
#include <appdark.h>
#include <ui/orbitdlg.h>
#include <windowsx.h>

WINE_DEFAULT_DEBUG_CHANNEL(commdlg);

/* Options that do not exist, and the pair of options that excludes each other */
#define FOS_RESERVED_MASK       0x0DC80411
#define FOS_STORAGE_PAIR        (FOS_FORCEFILESYSTEM | FOS_ALLNONSTORAGEITEMS)

/* The first cookies are kept back for the dialog's own sinks */
#define EVENT_RESERVED_SLOTS    3

/* Logical sizes of the dialog, in pixels at 96 DPI */
#define CY_COMMANDBAR           31
#define CX_NAVPANE              156
#define CX_SPLITTER             4
#define CX_MARGIN               17
#define CY_MARGIN               17
#define CX_BUTTON               88
#define CY_BUTTON               26
#define CX_BUTTON_GAP           12
#define CY_ROW                  24
#define CX_LABEL_GAP            5
#define CY_OPEN_ROW_TOP         9
#define CY_OPEN_BUTTON_GAP      5
#define CY_SAVE_ROW_TOP         11
#define CY_SAVE_ROW_GAP         1
#define CY_SAVE_PROPERTY_AREA   54
#define CY_CUSTOM_GAP           29
#define CX_SAVE_LABEL_RIGHT     120
#define CX_SAVE_RIGHT_MARGIN    5
#define CX_TOGGLE_LEFT          10
#define CY_TOGGLE               21
#define CY_FALLBACK_NAVBAR      36
#define CX_DEFAULT_WIDTH        640
#define CY_DEFAULT_HEIGHT       480
#define CX_MAX_WIDTH            1200
#define CY_MAX_HEIGHT           900
#define CY_MINI_PANEL           182

/* Field color of the dark dialog */
#define ITEMDLG_DARK_FIELD      RGB(0x38, 0x38, 0x38)

HRESULT
WINAPI
ItemDlg_SetString(
    _Inout_ PWSTR *ppszDest,
    _In_opt_ PCWSTR pszSrc)
{
    PWSTR pszNew = NULL;

    if (pszSrc)
    {
        HRESULT hr = SHStrDupW(pszSrc, &pszNew);
        if (FAILED(hr))
            return hr;
    }

    CoTaskMemFree(*ppszDest);
    *ppszDest = pszNew;
    return S_OK;
}

PWSTR
WINAPI
ItemDlg_LoadString(
    _In_ UINT ids)
{
    PCWSTR pszRes;
    int cch = LoadStringW(COMDLG32_hInstance, ids, (PWSTR)&pszRes, 0);
    PWSTR psz = (PWSTR)CoTaskMemAlloc((cch + 1) * sizeof(*psz));

    if (psz)
    {
        if (cch)
            CopyMemory(psz, pszRes, cch * sizeof(*psz));
        psz[cch] = UNICODE_NULL;
    }
    return psz;
}

HRESULT
__cdecl
ItemDlg_FormatString(
    _In_ UINT ids,
    _Outptr_ PWSTR *ppsz,
    ...)
{
    WCHAR szFormat[256];
    WCHAR szText[1024];
    va_list args;
    HRESULT hr;

    *ppsz = NULL;
    if (!LoadStringW(COMDLG32_hInstance, ids, szFormat, _countof(szFormat)))
        return HRESULT_FROM_WIN32(GetLastError());

    va_start(args, ppsz);
    hr = StringCchVPrintfW(szText, _countof(szText), szFormat, args);
    va_end(args);
    if (FAILED(hr) && hr != STRSAFE_E_INSUFFICIENT_BUFFER)
        return hr;

    return SHStrDupW(szText, ppsz);
}

HRESULT
WINAPI
CreateFileOpenSave(
    _In_ BOOL fSave,
    _Outptr_ CFileOpenSave **ppfos)
{
    *ppfos = new CFileOpenSave(fSave);
    return *ppfos ? S_OK : E_OUTOFMEMORY;
}

static
HRESULT
WINAPI
CreateDialogObject(
    _In_ BOOL fSave,
    _In_opt_ IUnknown *pUnkOuter,
    _In_ REFIID riid,
    _Outptr_ void **ppv)
{
    CFileOpenSave *pfos;
    HRESULT hr;

    *ppv = NULL;
    if (pUnkOuter)
        return CLASS_E_NOAGGREGATION;

    hr = CreateFileOpenSave(fSave, &pfos);
    if (FAILED(hr))
        return hr;

    hr = pfos->QueryInterface(riid, ppv);
    pfos->Release();
    return hr;
}

EXTERN_C
HRESULT
FileOpenDialog_Constructor(
    _In_opt_ IUnknown *pUnkOuter,
    _In_ REFIID riid,
    _Outptr_ void **ppv)
{
    return CreateDialogObject(FALSE, pUnkOuter, riid, ppv);
}

EXTERN_C
HRESULT
FileSaveDialog_Constructor(
    _In_opt_ IUnknown *pUnkOuter,
    _In_ REFIID riid,
    _Outptr_ void **ppv)
{
    return CreateDialogObject(TRUE, pUnkOuter, riid, ppv);
}

CFileOpenSave::CFileOpenSave(
    _In_ BOOL fSave)
{
    /* Every other member starts out zeroed by operator new */
    _cRef = 1;
    _fSave = fSave;
    _hrClose = HRESULT_FROM_WIN32(ERROR_CANCELLED);
    _wNextCtrlId = IDC_ITEMDLG_CUSTOMBASE;
    _cxNavPane = -1;

    if (fSave)
        _fos = FOS_OVERWRITEPROMPT | FOS_NOREADONLYRETURN | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR;
    else
        _fos = FOS_PATHMUSTEXIST | FOS_FILEMUSTEXIST | FOS_NOCHANGEDIR;
}

CFileOpenSave::~CFileOpenSave()
{
    UINT i;

    for (i = 0; i < _cSpec; i++)
    {
        CoTaskMemFree((PVOID)_rgSpec[i].pszName);
        CoTaskMemFree((PVOID)_rgSpec[i].pszSpec);
    }
    CoTaskMemFree(_rgSpec);

    for (i = 0; i < _cEvents; i++)
    {
        if (_rgEvents[i])
            _rgEvents[i]->Release();
    }
    CoTaskMemFree(_rgEvents);

    for (i = 0; i < _cPlaces; i++)
        ILFree(_rgPlaces[i].pidl);
    CoTaskMemFree(_rgPlaces);

    _FreeControls();

    CoTaskMemFree(_pszCustomSpec);
    CoTaskMemFree(_pszTitle);
    CoTaskMemFree(_pszOkLabel);
    CoTaskMemFree(_pszCancelLabel);
    CoTaskMemFree(_pszFileNameLabel);
    CoTaskMemFree(_pszDefExt);
    CoTaskMemFree(_pszFileName);
    CoTaskMemFree(_pszCurrentExt);
    CoTaskMemFree(_pszSearch);
    CoTaskMemFree(_pszNewFolder);
    ILFree(_pidlSetFolder);
    ILFree(_pidlDefaultFolder);
    ILFree(_pidlNavRoot);
    ILFree(_pidlCurrent);
    ILFree(_pidlPending);
    ItemDlg_Release(&_psiSaveAs);
    ItemDlg_Release(&_pps);
    ItemDlg_Release(&_ppdl);
    ItemDlg_Release(&_pFilter);
    ItemDlg_Release(&_punkSite);
    ItemDlg_Release(&_psiaResults);
}

/* IUnknown */

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::QueryInterface(
    _In_ REFIID riid,
    _COM_Outptr_ void **ppv)
{
    IUnknown *punk = NULL;

    if (!ppv)
        return E_POINTER;

    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IFileDialog) ||
        IsEqualIID(riid, IID_IModalWindow))
    {
        if (_fSave)
            punk = static_cast<IFileSaveDialog *>(this);
        else
            punk = static_cast<IFileOpenDialog *>(this);
    }
    else if (IsEqualIID(riid, IID_IFileOpenDialog))
    {
        if (!_fSave)
            punk = static_cast<IFileOpenDialog *>(this);
    }
    else if (IsEqualIID(riid, IID_IFileSaveDialog))
    {
        if (_fSave)
            punk = static_cast<IFileSaveDialog *>(this);
    }
    else if (IsEqualIID(riid, IID_IFileDialog2))
        punk = static_cast<IFileDialog2 *>(this);
    else if (IsEqualIID(riid, IID_IFileDialogCustomize) || IsEqualIID(riid, IID_IFileDialogCustomizeAlt))
        punk = static_cast<IFileDialogCustomize *>(this);
    else if (IsEqualIID(riid, IID_IServiceProvider))
        punk = static_cast<IServiceProvider *>(this);
    else if (IsEqualIID(riid, IID_IObjectWithSite))
        punk = static_cast<IObjectWithSite *>(this);
    else if (IsEqualIID(riid, IID_ICommDlgBrowser) || IsEqualIID(riid, IID_ICommDlgBrowser2) ||
             IsEqualIID(riid, IID_ICommDlgBrowser3))
        punk = static_cast<ICommDlgBrowser3 *>(this);
    else if (IsEqualIID(riid, IID_IExplorerBrowserEvents))
        punk = static_cast<IExplorerBrowserEvents *>(this);
    else if (IsEqualIID(riid, IID_IOleWindow) || IsEqualIID(riid, IID_IDockingWindowSite))
        punk = static_cast<IDockingWindowSite *>(this);
    else if (IsEqualIID(riid, IID_IInputObjectSite))
        punk = static_cast<IInputObjectSite *>(this);
    else if (IsEqualIID(riid, IID_IShellNavigationTarget))
        punk = static_cast<IShellNavigationTarget *>(this);
    else if (IsEqualIID(riid, IID_IShellSearchTarget))
        punk = static_cast<IShellSearchTarget *>(this);
    else if (IsEqualIID(riid, IID_INameSpaceTreeControlEvents))
        punk = static_cast<INameSpaceTreeControlEvents *>(this);
    else if (IsEqualIID(riid, IID_IExplorerPaneVisibility))
        punk = static_cast<IExplorerPaneVisibility *>(this);

    *ppv = punk;
    if (!punk)
        return E_NOINTERFACE;

    punk->AddRef();
    return S_OK;
}

ULONG
STDMETHODCALLTYPE
CFileOpenSave::AddRef()
{
    return InterlockedIncrement(&_cRef);
}

ULONG
STDMETHODCALLTYPE
CFileOpenSave::Release()
{
    LONG cRef = InterlockedDecrement(&_cRef);

    if (!cRef)
        delete this;
    return cRef;
}

/* IFileDialog */

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::SetFileTypes(
    _In_ UINT cFileTypes,
    _In_reads_(cFileTypes) const COMDLG_FILTERSPEC *rgFilterSpec)
{
    COMDLG_FILTERSPEC *rgSpec;
    UINT i;

    if (!rgFilterSpec)
        return E_INVALIDARG;
    if (_rgSpec || _fShowing)
        return E_UNEXPECTED;
    if (!cFileTypes)
        return S_OK;

    rgSpec = (COMDLG_FILTERSPEC *)CoTaskMemAlloc(cFileTypes * sizeof(*rgSpec));
    if (!rgSpec)
        return E_OUTOFMEMORY;
    ZeroMemory(rgSpec, cFileTypes * sizeof(*rgSpec));

    for (i = 0; i < cFileTypes; i++)
    {
        if (FAILED(SHStrDupW(rgFilterSpec[i].pszName, (PWSTR *)&rgSpec[i].pszName)) ||
            FAILED(SHStrDupW(rgFilterSpec[i].pszSpec, (PWSTR *)&rgSpec[i].pszSpec)))
        {
            while (i != (UINT)-1)
            {
                CoTaskMemFree((PVOID)rgSpec[i].pszName);
                CoTaskMemFree((PVOID)rgSpec[i].pszSpec);
                i--;
            }
            CoTaskMemFree(rgSpec);
            return E_OUTOFMEMORY;
        }
    }

    _rgSpec = rgSpec;
    _cSpec = cFileTypes;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::SetFileTypeIndex(
    _In_ UINT iFileType)
{
    if (!_rgSpec)
        return E_FAIL;

    if (!iFileType)
        iFileType = 1;
    if (iFileType > _cSpec)
        iFileType = _cSpec;

    _iFileType = iFileType;
    if (_hwndType)
    {
        SendMessageW(_hwndType, CB_SETCURSEL, iFileType - 1, 0);
        _OnTypeChanged();
    }
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::GetFileTypeIndex(
    _Out_ UINT *piFileType)
{
    if (!piFileType)
        return E_INVALIDARG;

    *piFileType = _iFileType;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::Advise(
    _In_ IFileDialogEvents *pfde,
    _Out_ DWORD *pdwCookie)
{
    IFileDialogEvents **rgNew;
    UINT i;

    if (!pdwCookie)
        return E_INVALIDARG;
    *pdwCookie = 0;
    if (!pfde)
        return E_INVALIDARG;

    for (i = EVENT_RESERVED_SLOTS; i < _cEvents; i++)
    {
        if (!_rgEvents[i])
            break;
    }

    /* The first sink finds no table yet, as the loop starts past the reserved slots */
    if (i >= _cEvents)
    {
        UINT cNew = max(_cEvents * 2, EVENT_RESERVED_SLOTS + 4);

        rgNew = (IFileDialogEvents **)CoTaskMemRealloc(_rgEvents, cNew * sizeof(*rgNew));
        if (!rgNew)
            return E_OUTOFMEMORY;
        ZeroMemory(rgNew + _cEvents, (cNew - _cEvents) * sizeof(*rgNew));
        _rgEvents = rgNew;
        _cEvents = cNew;
    }

    pfde->AddRef();
    _rgEvents[i] = pfde;
    *pdwCookie = i + 1;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::Unadvise(
    _In_ DWORD dwCookie)
{
    IFileDialogEvents *pfde;

    if (!dwCookie || dwCookie > _cEvents || !_rgEvents[dwCookie - 1])
        return E_INVALIDARG;

    pfde = _rgEvents[dwCookie - 1];
    _rgEvents[dwCookie - 1] = NULL;
    pfde->Release();
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::SetOptions(
    _In_ FILEOPENDIALOGOPTIONS fos)
{
    if (_fShowing)
        return E_UNEXPECTED;
    if ((fos & FOS_RESERVED_MASK) || (fos & FOS_STORAGE_PAIR) == FOS_STORAGE_PAIR)
        return E_INVALIDARG;
    if (_fSave && (fos & (FOS_PICKFOLDERS | FOS_ALLOWMULTISELECT)))
        return E_INVALIDARG;

    /* Picking folders means the chosen folder has to exist */
    if (fos & FOS_PICKFOLDERS)
        fos |= FOS_FILEMUSTEXIST;

    _fos = fos;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::GetOptions(
    _Out_ FILEOPENDIALOGOPTIONS *pfos)
{
    if (!pfos)
        return E_INVALIDARG;

    *pfos = _fos;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::SetDefaultFolder(
    _In_ IShellItem *psi)
{
    PIDLIST_ABSOLUTE pidl;
    HRESULT hr;

    if (!psi)
        return E_INVALIDARG;

    hr = SHGetIDListFromObject(psi, &pidl);
    if (FAILED(hr))
        return hr;

    ILFree(_pidlDefaultFolder);
    _pidlDefaultFolder = pidl;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::SetFolder(
    _In_ IShellItem *psi)
{
    PIDLIST_ABSOLUTE pidl = NULL;
    HRESULT hr;

    if (psi)
    {
        hr = SHGetIDListFromObject(psi, &pidl);
        if (FAILED(hr))
            return hr;
    }
    else if (_fShowing)
    {
        return E_INVALIDARG;
    }

    if (_fShowing)
    {
        hr = _NavigateTo(pidl, TRUE);
        ILFree(pidl);
        return hr;
    }

    ILFree(_pidlSetFolder);
    _pidlSetFolder = pidl;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::GetFolder(
    _COM_Outptr_ IShellItem **ppsi)
{
    PIDLIST_ABSOLUTE pidl;
    HRESULT hr;
    UINT i;

    if (!ppsi)
        return E_INVALIDARG;
    *ppsi = NULL;

    if (_fShowing && _pidlCurrent)
        return SHCreateItemFromIDList(_pidlCurrent, IID_PPV_ARGS(ppsi));

    /* Report the folder the dialog would open in */
    for (i = 0; ; i++)
    {
        hr = _GetStartingFolder(i, &pidl);
        if (hr == E_INVALIDARG)
            return E_FAIL;
        if (SUCCEEDED(hr))
            break;
    }

    hr = SHCreateItemFromIDList(pidl, IID_PPV_ARGS(ppsi));
    ILFree(pidl);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::GetCurrentSelection(
    _COM_Outptr_ IShellItem **ppsi)
{
    PWSTR pszText = NULL;
    HRESULT hr;

    if (!ppsi)
        return E_INVALIDARG;
    *ppsi = NULL;
    if (!_fShowing)
        return E_FAIL;

    /* What was typed wins over what is selected in the view */
    if (SUCCEEDED(_GetEditText(&pszText)) && *pszText && !_fNameFromSelection && !_fNameFromFolder)
    {
        PIDLIST_ABSOLUTE pidl;

        hr = _ParseName(pszText, &pidl);
        CoTaskMemFree(pszText);
        if (FAILED(hr))
            return hr;

        hr = SHCreateItemFromIDList(pidl, IID_PPV_ARGS(ppsi));
        ILFree(pidl);
        return hr;
    }
    CoTaskMemFree(pszText);

    IShellItemArray *psia;
    hr = GetSelectedItems(&psia);
    if (SUCCEEDED(hr))
    {
        hr = psia->GetItemAt(0, ppsi);
        psia->Release();
    }

    /* With nothing selected a folder picker would choose the folder it shows */
    if (FAILED(hr) && _fNameFromFolder)
        hr = _GetCurrentFolderItem(ppsi);
    return FAILED(hr) ? E_FAIL : hr;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::SetFileName(
    _In_ LPCWSTR pszName)
{
    HRESULT hr = ItemDlg_SetString(&_pszFileName, pszName ? pszName : L"");

    if (SUCCEEDED(hr) && _hwndName)
    {
        _SetEditText(_pszFileName);
        _fNameFromSelection = FALSE;
        _fNameFromFolder = FALSE;
    }
    return hr;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::GetFileName(
    _Outptr_ LPWSTR *pszName)
{
    if (!pszName)
        return E_INVALIDARG;
    *pszName = NULL;

    if (_hwndName)
        return _GetEditText(pszName);
    if (!_pszFileName)
        return E_FAIL;
    return SHStrDupW(_pszFileName, pszName);
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::SetTitle(
    _In_ LPCWSTR pszTitle)
{
    HRESULT hr = ItemDlg_SetString(&_pszTitle, pszTitle);

    if (SUCCEEDED(hr) && _hwnd)
        _ApplyLabels();
    return hr;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::SetOkButtonLabel(
    _In_ LPCWSTR pszText)
{
    HRESULT hr = ItemDlg_SetString(&_pszOkLabel, pszText);

    if (SUCCEEDED(hr) && _hwnd)
        PostMessageW(_hwnd, WM_ITEMDLG_UPDATEOK, 0, 0);
    return hr;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::SetFileNameLabel(
    _In_ LPCWSTR pszLabel)
{
    HRESULT hr = ItemDlg_SetString(&_pszFileNameLabel, pszLabel);

    if (SUCCEEDED(hr) && _hwnd)
        _ApplyLabels();
    return hr;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::GetResult(
    _COM_Outptr_ IShellItem **ppsi)
{
    if (!ppsi)
        return E_INVALIDARG;
    *ppsi = NULL;

    if (!_psiaResults)
        return E_UNEXPECTED;
    return _psiaResults->GetItemAt(0, ppsi);
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::AddPlace(
    _In_ IShellItem *psi,
    _In_ FDAP fdap)
{
    ADDED_PLACE *rgNew;
    PIDLIST_ABSOLUTE pidl;
    HRESULT hr;

    if (!psi || (fdap != FDAP_BOTTOM && fdap != FDAP_TOP))
        return E_INVALIDARG;

    /* Places only exist in the navigation pane, they are kept until it is built */
    if (_pnstc)
    {
        if (fdap == FDAP_TOP)
            return _pnstc->InsertRoot(0, psi, SHCONTF_FOLDERS, NSTCRS_VISIBLE, NULL);
        return _pnstc->AppendRoot(psi, SHCONTF_FOLDERS, NSTCRS_VISIBLE, NULL);
    }

    hr = SHGetIDListFromObject(psi, &pidl);
    if (FAILED(hr))
        return hr;

    rgNew = (ADDED_PLACE *)CoTaskMemRealloc(_rgPlaces, (_cPlaces + 1) * sizeof(*rgNew));
    if (!rgNew)
    {
        ILFree(pidl);
        return E_OUTOFMEMORY;
    }

    _rgPlaces = rgNew;
    _rgPlaces[_cPlaces].pidl = pidl;
    _rgPlaces[_cPlaces].fdap = fdap;
    _cPlaces++;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::SetDefaultExtension(
    _In_ LPCWSTR pszDefaultExtension)
{
    HRESULT hr;

    /* A leading dot is not part of the extension */
    if (pszDefaultExtension && *pszDefaultExtension == L'.')
        pszDefaultExtension++;

    hr = ItemDlg_SetString(&_pszDefExt, pszDefaultExtension);
    if (SUCCEEDED(hr))
        hr = ItemDlg_SetString(&_pszCurrentExt, pszDefaultExtension);
    if (SUCCEEDED(hr) && _hwnd)
        _UpdateDefaultExtension();
    return hr;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::Close(
    _In_ HRESULT hr)
{
    if (!_hwnd)
        return E_UNEXPECTED;

    _EndDialog(hr);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::SetClientGuid(
    _In_ REFGUID guid)
{
    _guidClient = guid;
    _fHasClientGuid = TRUE;
    _szPersistName[0] = UNICODE_NULL;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::ClearClientData()
{
    static const PCWSTR rgszKeys[] =
    {
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\ComDlg32\\LastVisitedPidlMRU",
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\ComDlg32\\CIDSizeMRU"
    };
    PCWSTR pszName;
    UINT i;

    if (!_fHasClientGuid)
        return E_UNEXPECTED;

    pszName = _GetPersistName();
    for (i = 0; i < _countof(rgszKeys); i++)
        SHDeleteValueW(HKEY_CURRENT_USER, rgszKeys[i], pszName);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::SetFilter(
    _In_ IShellItemFilter *pFilter)
{
    ItemDlg_Assign(&_pFilter, pFilter);
    return S_OK;
}

/* IFileOpenDialog */

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::GetResults(
    _COM_Outptr_ IShellItemArray **ppenum)
{
    if (!ppenum)
        return E_INVALIDARG;
    *ppenum = NULL;

    if (!_psiaResults)
        return E_UNEXPECTED;

    *ppenum = _psiaResults;
    _psiaResults->AddRef();
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::GetSelectedItems(
    _COM_Outptr_ IShellItemArray **ppsai)
{
    IFolderView *pfv;
    IDataObject *pdo;
    HRESULT hr;

    if (!ppsai)
        return E_INVALIDARG;
    *ppsai = NULL;
    if (!_fShowing)
        return E_UNEXPECTED;

    hr = _GetFolderView(IID_PPV_ARGS(&pfv));
    if (FAILED(hr))
        return hr;

    hr = pfv->Items(SVGIO_SELECTION, IID_PPV_ARGS(&pdo));
    pfv->Release();
    if (FAILED(hr))
        return hr;

    hr = SHCreateShellItemArrayFromDataObject(pdo, IID_PPV_ARGS(ppsai));
    pdo->Release();
    return hr;
}

/* IFileSaveDialog */

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::SetSaveAsItem(
    _In_ IShellItem *psi)
{
    IShellItem *psiParent;
    PWSTR pszName;
    HRESULT hr;

    if (!psi)
        return E_INVALIDARG;

    hr = psi->GetDisplayName(SIGDN_PARENTRELATIVEEDITING, &pszName);
    if (FAILED(hr))
        return hr;

    hr = SetFileName(pszName);
    CoTaskMemFree(pszName);
    if (FAILED(hr))
        return hr;

    if (SUCCEEDED(psi->GetParent(&psiParent)))
    {
        SetFolder(psiParent);
        psiParent->Release();
    }

    ItemDlg_Assign(&_psiSaveAs, psi);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::SetProperties(
    _In_ IPropertyStore *pStore)
{
    IPropertyStore *ppsNew;
    DWORD cProps = 0;
    HRESULT hr;

    hr = PSCreateMemoryPropertyStore(IID_PPV_ARGS(&ppsNew));
    if (FAILED(hr))
        return hr;

    if (pStore && SUCCEEDED(pStore->GetCount(&cProps)))
    {
        for (DWORD i = 0; i < cProps; i++)
        {
            PROPERTYKEY key;
            PROPVARIANT pv;

            if (FAILED(pStore->GetAt(i, &key)))
                continue;

            PropVariantInit(&pv);
            if (SUCCEEDED(pStore->GetValue(key, &pv)))
            {
                ppsNew->SetValue(key, pv);
                PropVariantClear(&pv);
            }
        }
    }

    ItemDlg_Release(&_pps);
    _pps = ppsNew;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::SetCollectedProperties(
    _In_ IPropertyDescriptionList *pList,
    _In_ BOOL fAppendDefault)
{
    ItemDlg_Assign(&_ppdl, pList);
    _fAppendDefaultProps = fAppendDefault;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::GetProperties(
    _COM_Outptr_ IPropertyStore **ppStore)
{
    if (!ppStore)
        return E_INVALIDARG;
    *ppStore = NULL;

    if (!_pps)
        return E_UNEXPECTED;

    *ppStore = _pps;
    _pps->AddRef();
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::ApplyProperties(
    _In_ IShellItem *psi,
    _In_ IPropertyStore *pStore,
    _In_opt_ HWND hwnd,
    _In_opt_ IFileOperationProgressSink *pSink)
{
    IShellItem2 *psi2;
    IPropertyStore *ppsItem;
    DWORD cProps = 0;
    HRESULT hr;

    UNREFERENCED_PARAMETER(hwnd);
    UNREFERENCED_PARAMETER(pSink);

    if (!psi || !pStore)
        return E_INVALIDARG;

    hr = psi->QueryInterface(IID_PPV_ARGS(&psi2));
    if (FAILED(hr))
        return hr;

    hr = psi2->GetPropertyStore(GPS_READWRITE, IID_PPV_ARGS(&ppsItem));
    psi2->Release();
    if (FAILED(hr))
        return hr;

    pStore->GetCount(&cProps);
    for (DWORD i = 0; i < cProps && SUCCEEDED(hr); i++)
    {
        PROPERTYKEY key;
        PROPVARIANT pv;

        if (FAILED(pStore->GetAt(i, &key)))
            continue;

        PropVariantInit(&pv);
        if (SUCCEEDED(pStore->GetValue(key, &pv)))
        {
            hr = ppsItem->SetValue(key, pv);
            PropVariantClear(&pv);
        }
    }

    if (SUCCEEDED(hr))
        hr = ppsItem->Commit();
    ppsItem->Release();
    return hr;
}

/* IFileDialog2 */

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::SetCancelButtonLabel(
    _In_ LPCWSTR pszLabel)
{
    HRESULT hr = ItemDlg_SetString(&_pszCancelLabel, pszLabel);

    if (SUCCEEDED(hr) && _hwnd)
        _ApplyLabels();
    return hr;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::SetNavigationRoot(
    _In_ IShellItem *psi)
{
    PIDLIST_ABSOLUTE pidl;
    HRESULT hr;

    if (!psi)
        return E_INVALIDARG;

    hr = SHGetIDListFromObject(psi, &pidl);
    if (FAILED(hr))
        return hr;

    ILFree(_pidlNavRoot);
    _pidlNavRoot = pidl;
    return S_OK;
}

/* IServiceProvider */

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::QueryService(
    _In_ REFGUID guidService,
    _In_ REFIID riid,
    _COM_Outptr_ void **ppv)
{
    if (!ppv)
        return E_POINTER;
    *ppv = NULL;

    if (IsEqualGUID(guidService, SID_SExplorerBrowserFrame) || IsEqualGUID(guidService, SID_ExplorerPaneVisibility) ||
        IsEqualGUID(guidService, SID_SCommDlgBrowser) || IsEqualGUID(guidService, IID_IFileDialogPrivate))
    {
        return QueryInterface(riid, ppv);
    }

    if (IsEqualGUID(guidService, IID_IFolderView) && _psv)
        return _psv->QueryInterface(riid, ppv);

    if ((IsEqualGUID(guidService, SID_STopLevelBrowser) || IsEqualGUID(guidService, SID_SShellBrowser)) && _peb)
        return _peb->QueryInterface(riid, ppv);

    if (_punkSite)
        return IUnknown_QueryService(_punkSite, guidService, riid, ppv);
    return E_NOINTERFACE;
}

/* IObjectWithSite */

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::SetSite(
    _In_opt_ IUnknown *punkSite)
{
    ItemDlg_Assign(&_punkSite, punkSite);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::GetSite(
    _In_ REFIID riid,
    _COM_Outptr_ void **ppvSite)
{
    if (!ppvSite)
        return E_POINTER;
    *ppvSite = NULL;

    if (!_punkSite)
        return E_FAIL;
    return _punkSite->QueryInterface(riid, ppvSite);
}

/* IOleWindow and IDockingWindowSite */

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::GetWindow(
    _Out_ HWND *phwnd)
{
    if (!phwnd)
        return E_INVALIDARG;

    *phwnd = _hwnd;
    return _hwnd ? S_OK : E_FAIL;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::ContextSensitiveHelp(
    _In_ BOOL fEnterMode)
{
    UNREFERENCED_PARAMETER(fEnterMode);
    return E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::GetBorderDW(
    _In_ IUnknown *punkObj,
    _Out_ LPRECT prcBorder)
{
    UNREFERENCED_PARAMETER(punkObj);

    if (!prcBorder)
        return E_INVALIDARG;
    if (!_hwnd)
        return E_FAIL;

    GetClientRect(_hwnd, prcBorder);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::RequestBorderSpaceDW(
    _In_ IUnknown *punkObj,
    _In_ LPCBORDERWIDTHS pbw)
{
    UNREFERENCED_PARAMETER(punkObj);
    UNREFERENCED_PARAMETER(pbw);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::SetBorderSpaceDW(
    _In_ IUnknown *punkObj,
    _In_ LPCBORDERWIDTHS pbw)
{
    UNREFERENCED_PARAMETER(punkObj);

    if (pbw && pbw->top != _cyNavBar)
    {
        _cyNavBar = pbw->top;
        if (_hwnd)
            PostMessageW(_hwnd, WM_SIZE, 0, 0);
    }
    return S_OK;
}

/* IInputObjectSite */

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::OnFocusChangeIS(
    _In_ IUnknown *punkObj,
    _In_ BOOL fSetFocus)
{
    UNREFERENCED_PARAMETER(punkObj);
    UNREFERENCED_PARAMETER(fSetFocus);
    return S_OK;
}

/* IModalWindow */

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::Show(
    _In_opt_ HWND hwndOwner)
{
    ULONG_PTR ulCookie = 0;
    BOOL fActivated = FALSE;
    INT_PTR iResult;
    LONG lPrevMode;

    if (_fShowing)
        return E_UNEXPECTED;

    {
        INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_USEREX_CLASSES | ICC_BAR_CLASSES | ICC_STANDARD_CLASSES };
        InitCommonControlsEx(&icc);
    }

    ItemDlg_Release(&_psiaResults);
    _hrClose = HRESULT_FROM_WIN32(ERROR_CANCELLED);
    _hwndOwner = hwndOwner;
    _fShowing = TRUE;
    AddRef();

    if (COMDLG32_hActCtx != INVALID_HANDLE_VALUE)
        fActivated = ActivateActCtx(COMDLG32_hActCtx, &ulCookie);

    /* The dialog follows the system color mode whatever the host chose */
    lPrevMode = AppDarkAllowForModal();
    iResult = DialogBoxParamW(COMDLG32_hInstance, MAKEINTRESOURCEW(NEWFILEOPENV3ORD), hwndOwner,
                              s_DlgProc, (LPARAM)this);
    AppDarkRestoreAppMode(lPrevMode);

    if (fActivated)
        DeactivateActCtx(0, ulCookie);

    _fShowing = FALSE;
    Release();

    if (iResult == -1)
        return HRESULT_FROM_WIN32(GetLastError());
    return _hrClose;
}

void
CFileOpenSave::_EndDialog(
    _In_ HRESULT hr)
{
    _hrClose = hr;
    if (_hwnd)
        EndDialog(_hwnd, SUCCEEDED(hr) ? IDOK : IDCANCEL);
}

/* Dialog window */

int
CFileOpenSave::_Scale(
    _In_ int nLogical) const
{
    return MulDiv(nLogical, _dpi, 96);
}

INT_PTR
CALLBACK
CFileOpenSave::s_DlgProc(
    _In_ HWND hwnd,
    _In_ UINT uMsg,
    _In_ WPARAM wParam,
    _In_ LPARAM lParam)
{
    CFileOpenSave *pThis;

    if (uMsg == WM_INITDIALOG)
    {
        pThis = (CFileOpenSave *)lParam;
        SetWindowLongPtrW(hwnd, DWLP_USER, (LONG_PTR)pThis);
        pThis->_hwnd = hwnd;
    }
    else
    {
        pThis = (CFileOpenSave *)GetWindowLongPtrW(hwnd, DWLP_USER);
    }

    if (!pThis)
        return FALSE;
    return pThis->_DlgProc(uMsg, wParam, lParam);
}

LRESULT
CALLBACK
CFileOpenSave::s_MsgFilterProc(
    _In_ int nCode,
    _In_ WPARAM wParam,
    _In_ LPARAM lParam)
{
    MSG *pmsg = (MSG *)lParam;
    HWND hwndDlg = pmsg ? GetAncestor(pmsg->hwnd, GA_ROOT) : NULL;
    CFileOpenSave *pThis = NULL;

    if (hwndDlg)
        pThis = (CFileOpenSave *)GetWindowLongPtrW(hwndDlg, DWLP_USER);

    if (nCode == MSGF_DIALOGBOX && pThis && pThis->_hwnd == hwndDlg && pThis->_TranslateDialogMessage(pmsg))
        return TRUE;

    return CallNextHookEx(NULL, nCode, wParam, lParam);
}

INT_PTR
CFileOpenSave::_DlgProc(
    _In_ UINT uMsg,
    _In_ WPARAM wParam,
    _In_ LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_INITDIALOG:
            return _OnInitDialog();

        case WM_DESTROY:
            _OnDestroy();
            break;

        case WM_SIZE:
            _Layout();
            break;

        case WM_GETMINMAXINFO:
        {
            MINMAXINFO *pmmi = (MINMAXINFO *)lParam;

            pmmi->ptMinTrackSize.x = _sizeMin.cx;
            pmmi->ptMinTrackSize.y = _sizeMin.cy;
            if (_fMini)
            {
                RECT rcWindow, rcClient;
                int cyMini;

                /* Collapsed, the height is the navigation bar and the panel */
                GetWindowRect(_hwnd, &rcWindow);
                GetClientRect(_hwnd, &rcClient);
                cyMini = (rcWindow.bottom - rcWindow.top) - rcClient.bottom + _cyNavBar + _BottomPanelHeight();
                pmmi->ptMinTrackSize.y = cyMini;
                pmmi->ptMaxTrackSize.y = cyMini;
            }
            return TRUE;
        }

        case WM_THEMECHANGED:
            _fOrbit = OrbitDialog::Active();
            InvalidateRect(_hwnd, NULL, TRUE);
            break;

        case WM_ERASEBKGND:
            _PaintBackground((HDC)wParam);
            SetWindowLongPtrW(_hwnd, DWLP_MSGRESULT, TRUE);
            return TRUE;

        case WM_COMMAND:
            _OnCommand(LOWORD(wParam), HIWORD(wParam), (HWND)lParam);
            return TRUE;

        case WM_NOTIFY:
            SetWindowLongPtrW(_hwnd, DWLP_MSGRESULT, _OnNotify((NMHDR *)lParam));
            return TRUE;

        case WM_SETCURSOR:
        {
            POINT pt;
            int xSplit = _rcBrowser.left + _cxNavPane;

            GetCursorPos(&pt);
            ScreenToClient(_hwnd, &pt);
            if ((HWND)wParam == _hwnd && _hwndTree && !_fMini && IsWindowVisible(_hwndTree) &&
                pt.x >= xSplit && pt.x < xSplit + _Scale(CX_SPLITTER) &&
                pt.y >= _rcBrowser.top && pt.y < _rcBrowser.bottom)
            {
                SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_SIZEWE));
                SetWindowLongPtrW(_hwnd, DWLP_MSGRESULT, TRUE);
                return TRUE;
            }
            break;
        }

        case WM_LBUTTONDOWN:
        {
            int x = GET_X_LPARAM(lParam), y = GET_Y_LPARAM(lParam);
            int xSplit = _rcBrowser.left + _cxNavPane;

            if (_hwndTree && !_fMini && x >= xSplit && x < xSplit + _Scale(CX_SPLITTER) &&
                y >= _rcBrowser.top && y < _rcBrowser.bottom)
            {
                _fSplitterDrag = TRUE;
                SetCapture(_hwnd);
            }
            break;
        }

        case WM_MOUSEMOVE:
            if (_fSplitterDrag)
                _OnSplitterDrag(GET_X_LPARAM(lParam));
            break;

        case WM_LBUTTONUP:
        case WM_CAPTURECHANGED:
            if (_fSplitterDrag)
            {
                _fSplitterDrag = FALSE;
                if (uMsg == WM_LBUTTONUP)
                    ReleaseCapture();
            }
            break;

        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN:
            if (_fOrbit && !_fDarkControls)
                return (INT_PTR)OrbitDialog::Brush((HDC)wParam, OrbitDialog::Panel);
            SetBkMode((HDC)wParam, TRANSPARENT);
            if (_fDarkControls)
                SetTextColor((HDC)wParam, AppDarkGetSysColor(COLOR_WINDOWTEXT));
            return (INT_PTR)AppDarkGetSysColorBrush(COLOR_3DFACE);

        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX:
            if (!_fDarkControls)
                break;
            SetTextColor((HDC)wParam, AppDarkGetSysColor(COLOR_WINDOWTEXT));
            SetBkColor((HDC)wParam, ITEMDLG_DARK_FIELD);
            return (INT_PTR)_GetFieldBrush();

        case WM_SETTINGCHANGE:
            _OnSettingChange(lParam);
            break;

        case WM_CLOSE:
            _EndDialog(HRESULT_FROM_WIN32(ERROR_CANCELLED));
            return TRUE;

        case WM_ITEMDLG_UPDATEOK:
            _UpdateOkLabel();
            return TRUE;

        case WM_ITEMDLG_SELECTNEW:
            _SelectNewFolder();
            return TRUE;

        case WM_ITEMDLG_INITNAV:
            if (_psv)
            {
                IShellView *psv = _psv;

                psv->AddRef();
                psv->UIActivate(SVUIA_ACTIVATE_NOFOCUS);
                psv->Release();
            }
            SetFocus(_hwndName && IsWindowVisible(_hwndName) ? _hwndName : _hwndOk);
            return TRUE;

        case WM_TIMER:
            if (wParam == WM_ITEMDLG_SELECTNEW)
            {
                KillTimer(_hwnd, wParam);
                _SelectNewFolder();
            }
            return TRUE;
    }
    return FALSE;
}

BOOL
CFileOpenSave::_OnInitDialog()
{
    HMENU hmenu;
    SIZE size;
    BOOL fMini = FALSE;
    RECT rcWindow, rcClient;
    int cxFrame, cyFrame;

    _fOrbit = OrbitDialog::Active();
    _hfont = (HFONT)SendMessageW(_hwnd, WM_GETFONT, 0, 0);
    {
        HDC hdc = GetDC(_hwnd);
        _dpi = GetDeviceCaps(hdc, LOGPIXELSY);
        ReleaseDC(_hwnd, hdc);
    }

    /* The window menu has no Minimize entry, as on Windows */
    hmenu = GetSystemMenu(_hwnd, FALSE);
    if (hmenu)
        DeleteMenu(hmenu, SC_MINIMIZE, MF_BYCOMMAND);

    _InitStandardControls();
    _CreateAllControlWindows();
    _DetermineProminent();

    /* Only the save dialog can collapse its folders */
    _fNoMiniMode = !_fSave;

    _CreateNavigationBar();
    {
        HRESULT hr = _CreateBrowser();

        if (FAILED(hr))
        {
            _hrClose = hr;
            EndDialog(_hwnd, IDCANCEL);
            return FALSE;
        }
    }
    _hwndGrip = CreateWindowExW(0, WC_SCROLLBARW, NULL,
                                WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | SBS_SIZEBOXBOTTOMRIGHTALIGN |
                                (_fOrbit ? SBS_SIZEGRIP : SBS_SIZEBOX),
                                0, 0, GetSystemMetrics(SM_CXVSCROLL), GetSystemMetrics(SM_CYHSCROLL),
                                _hwnd, (HMENU)IDC_ITEMDLG_GRIP, COMDLG32_hInstance, NULL);

    _ApplyLabels();
    _UpdateOkLabel();

    /* Size the window, the custom controls add to its height */
    _ComputeDefaultSize(&size);
    _LoadSavedSize(&size, &fMini);
    GetWindowRect(_hwnd, &rcWindow);
    GetClientRect(_hwnd, &rcClient);
    cxFrame = (rcWindow.right - rcWindow.left) - rcClient.right;
    cyFrame = (rcWindow.bottom - rcWindow.top) - rcClient.bottom;
    size.cy += _MeasureCustomArea(size.cx - cxFrame);

    _sizeMin.cx = _Scale(440) + cxFrame;
    _sizeMin.cy = _Scale(300) + cyFrame;
    _cyMiniHeight = 0;

    {
        HMONITOR hmon = MonitorFromWindow(_hwndOwner ? _hwndOwner : _hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi = { sizeof(mi) };
        RECT rcOwner;
        int x, y;

        GetMonitorInfoW(hmon, &mi);
        size.cx = min(size.cx, mi.rcWork.right - mi.rcWork.left);
        size.cy = min(size.cy, mi.rcWork.bottom - mi.rcWork.top);

        if (_hwndOwner && IsWindowVisible(_hwndOwner) && !IsIconic(_hwndOwner))
            GetWindowRect(_hwndOwner, &rcOwner);
        else
            rcOwner = mi.rcWork;

        x = rcOwner.left + ((rcOwner.right - rcOwner.left) - size.cx) / 2;
        y = rcOwner.top + ((rcOwner.bottom - rcOwner.top) - size.cy) / 2;
        x = max((int)mi.rcWork.left, min(x, (int)mi.rcWork.right - size.cx));
        y = max((int)mi.rcWork.top, min(y, (int)mi.rcWork.bottom - size.cy));
        SetWindowPos(_hwnd, NULL, x, y, size.cx, size.cy, SWP_NOZORDER | SWP_NOACTIVATE);
    }

    if (!_fNoMiniMode && fMini)
        _SetMiniMode(TRUE, TRUE);
    else
        _UpdateToggle();

    _FillFileTypes();
    _Layout();

    /* A wildcard given as the name filters the view, as typing it would */
    if (_pszFileName && wcspbrk(_pszFileName, L"*?") && !wcschr(_pszFileName, L'\\'))
        ItemDlg_SetString(&_pszCustomSpec, _pszFileName);

    if (FAILED(_NavigateToInitialFolder()))
    {
        _hrClose = E_FAIL;
        EndDialog(_hwnd, IDCANCEL);
        return FALSE;
    }

    /* The browser frame carries the pane and the commands, the dialog draws them only without it */
    if (!_BrowserHasFrame())
        _CreateFallbackPanes();

    if (_pszFileName)
        _SetEditText(_pszFileName);
    _SetupAutoComplete();

    if (_rgSpec)
        _FireTypeChange();

    AppDarkAttachWindow(_hwnd);
    _ApplyDarkControls();

    _hhook = SetWindowsHookExW(WH_MSGFILTER, s_MsgFilterProc, NULL, GetCurrentThreadId());
    PostMessageW(_hwnd, WM_ITEMDLG_INITNAV, 0, 0);
    return FALSE;
}

void
CFileOpenSave::_OnDestroy()
{
    if (_hhook)
    {
        UnhookWindowsHookEx(_hhook);
        _hhook = NULL;
    }

    if (_hbrDarkField)
    {
        DeleteObject(_hbrDarkField);
        _hbrDarkField = NULL;
    }
    _fDarkControls = FALSE;

    if (SUCCEEDED(_hrClose))
        _SaveLastVisitedFolder();
    _SaveSize();

    if (_pnstc)
    {
        if (_dwTreeCookie)
            _pnstc->TreeUnadvise(_dwTreeCookie);
        IUnknown_SetSite(_pnstc, NULL);
        ItemDlg_Release(&_pnstc);
    }
    for (UINT i = 0; i < _cTreeRoots; i++)
        ILFree(_rgTreeRoots[i]);
    CoTaskMemFree(_rgTreeRoots);
    _rgTreeRoots = NULL;
    _cTreeRoots = 0;

    if (_pdwNavBar)
    {
        if (_pnbNavBar)
            _pnbNavBar->SetNavigationTarget(NULL);
        ItemDlg_Release(&_pnbNavBar);
        _pdwNavBar->CloseDW(0);
        IUnknown_SetSite(_pdwNavBar, NULL);
        ItemDlg_Release(&_pdwNavBar);
    }

    ItemDlg_Release(&_pac);
    ItemDlg_Release(&_punkACList);
    ItemDlg_Release(&_psv);

    if (_peb)
    {
        if (_dwEbCookie)
            _peb->Unadvise(_dwEbCookie);
        IUnknown_SetSite(_peb, NULL);
        _peb->Destroy();
        ItemDlg_Release(&_peb);
    }

    for (UINT i = 0; i < _cHistory; i++)
        ILFree(_rgHistory[i].pidl);
    CoTaskMemFree(_rgHistory);
    _rgHistory = NULL;
    _cHistory = _iHistory = 0;

    _DestroyControlWindows();

    /* Keep what was typed so GetFileName works after the dialog is gone */
    if (_hwndName)
    {
        PWSTR pszText;

        if (SUCCEEDED(_GetEditText(&pszText)))
        {
            CoTaskMemFree(_pszFileName);
            _pszFileName = pszText;
        }
    }

    _hwndName = _hwndNameEdit = _hwndType = _hwndOk = _hwndCancel = NULL;
    _hwndNameLabel = _hwndTypeLabel = _hwndToggle = _hwndGrip = NULL;
    _hwndCmdBar = _hwndViewBar = _hwndTree = _hwndNavBar = NULL;
    _hwndFallbackNav = _hwndAddress = NULL;
    _hwnd = NULL;
}

void
CFileOpenSave::_OnCommand(
    _In_ WORD wId,
    _In_ WORD wCode,
    _In_ HWND hwndCtl)
{
    PCUSTOM_CONTROL pctl;

    switch (wId)
    {
        case IDOK:
            if (wCode == BN_CLICKED || !hwndCtl)
                _OnOk();
            return;

        case IDCANCEL:
            _EndDialog(HRESULT_FROM_WIN32(ERROR_CANCELLED));
            return;

        case cmb1:
            if (wCode == CBN_SELCHANGE)
                _OnTypeChanged();
            return;

        case cmb13:
            if (wCode == CBN_EDITCHANGE)
            {
                _fNameDirty = TRUE;
                _fNameFromSelection = FALSE;
                _fNameFromFolder = FALSE;
            }
            return;

        case IDM_ITEMDLG_TOGGLE:
        case IDC_ITEMDLG_TOGGLE:
            _SetMiniMode(!_fMini, TRUE);
            return;

        case IDM_ITEMDLG_NEWFOLDER:
            _CreateNewFolder();
            return;

        case IDM_ITEMDLG_ORGANIZE:
            _ShowOrganizeMenu();
            return;

        case IDM_ITEMDLG_VIEWMODE:
            _ShowViewMenu(TRUE);
            return;

        case IDM_ITEMDLG_BACK:
            GoBack();
            return;

        case IDM_ITEMDLG_FORWARD:
            GoForward();
            return;

        case IDM_ITEMDLG_UP:
            _NavigateUp();
            return;
    }

    pctl = _FindControlByWindow(hwndCtl);
    if (pctl)
        _OnCustomCommand(pctl, wCode, hwndCtl);
}

BOOL
CFileOpenSave::_TranslateDialogMessage(
    _In_ MSG *pmsg)
{
    HWND hwndFocus = GetFocus();
    BOOL fInNavBar = _hwndNavBar && (hwndFocus == _hwndNavBar || IsChild(_hwndNavBar, hwndFocus));
    BOOL fInView = FALSE;
    HWND hwndView = NULL;

    if (_psv && SUCCEEDED(_psv->GetWindow(&hwndView)) && hwndView)
        fInView = (hwndFocus == hwndView || IsChild(hwndView, hwndFocus));

    if (pmsg->message == WM_SYSKEYDOWN)
    {
        switch (pmsg->wParam)
        {
            case VK_LEFT:
                GoBack();
                return TRUE;
            case VK_RIGHT:
                GoForward();
                return TRUE;
            case VK_UP:
                _NavigateUp();
                return TRUE;
        }
    }

    if (pmsg->message == WM_KEYDOWN)
    {
        if (pmsg->wParam == VK_F5)
        {
            _RefreshView();
            return TRUE;
        }

        if (pmsg->wParam == VK_BACK && fInView)
        {
            _NavigateUp();
            return TRUE;
        }

        if (pmsg->wParam == VK_F4 && _hwndAddress)
        {
            SetFocus(_hwndAddress);
            return TRUE;
        }
    }

    /* The navigation bar owns Enter and Escape while it has the focus */
    if (fInNavBar && pmsg->message >= WM_KEYFIRST && pmsg->message <= WM_KEYLAST)
    {
        IInputObject *pio;

        if (SUCCEEDED(_pdwNavBar->QueryInterface(IID_IInputObject, (void **)&pio)))
        {
            HRESULT hr = pio->TranslateAcceleratorIO(pmsg);
            pio->Release();
            if (hr == S_OK)
                return TRUE;
        }

        if (pmsg->wParam == VK_RETURN || pmsg->wParam == VK_ESCAPE)
        {
            TranslateMessage(pmsg);
            DispatchMessageW(pmsg);
            return TRUE;
        }
        return FALSE;
    }

    if (hwndFocus == _hwndAddress && pmsg->message == WM_KEYDOWN && pmsg->wParam == VK_RETURN)
    {
        _NavigateFallbackAddress();
        return TRUE;
    }

    if (fInView && pmsg->message >= WM_KEYFIRST && pmsg->message <= WM_KEYLAST && pmsg->wParam != VK_RETURN &&
        pmsg->wParam != VK_TAB && pmsg->wParam != VK_ESCAPE)
    {
        if (_psv->TranslateAccelerator(pmsg) == S_OK)
            return TRUE;
    }

    return FALSE;
}

/* Layout */

void
CFileOpenSave::_ComputeDefaultSize(
    _Out_ SIZE *psize)
{
    HMONITOR hmon = MonitorFromWindow(_hwndOwner ? _hwndOwner : _hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = { sizeof(mi) };
    int cxMon, cyMon;

    psize->cx = _Scale(_fOrbit ? 784 : CX_DEFAULT_WIDTH);
    psize->cy = _Scale(CY_DEFAULT_HEIGHT);
    if (!GetMonitorInfoW(hmon, &mi))
        return;

    /* Half of a large monitor in each direction, as Windows does */
    cxMon = mi.rcMonitor.right - mi.rcMonitor.left;
    cyMon = mi.rcMonitor.bottom - mi.rcMonitor.top;
    if (cxMon > 1024 && psize->cx <= cxMon / 2)
        psize->cx = cxMon / 2;
    if (cyMon > 768 && psize->cy <= cyMon / 2)
        psize->cy = cyMon / 2;

    psize->cx = min(psize->cx, _Scale(CX_MAX_WIDTH));
    psize->cy = min(psize->cy, _Scale(CY_MAX_HEIGHT));
}

int
CFileOpenSave::_BottomPanelHeight()
{
    RECT rc;
    int cyCustom;

    GetClientRect(_hwnd, &rc);
    cyCustom = _MeasureCustomArea(rc.right);

    if (!_fSave)
    {
        return _Scale(CY_OPEN_ROW_TOP) + (cyCustom ? cyCustom + _Scale(CY_OPEN_ROW_TOP) : 0) +
               _Scale(CY_ROW) + _Scale(CY_OPEN_BUTTON_GAP) + _Scale(CY_BUTTON) + _Scale(CY_MARGIN);
    }

    /* Collapsed, the space kept for properties goes away */
    return _Scale(CY_SAVE_ROW_TOP) + 2 * _Scale(CY_ROW) + _Scale(CY_SAVE_ROW_GAP) +
           max(_fMini ? _Scale(CX_BUTTON_GAP) : _Scale(CY_SAVE_PROPERTY_AREA),
               cyCustom ? _Scale(CY_CUSTOM_GAP) + cyCustom + _Scale(4) : 0) +
           _Scale(CY_BUTTON) + _Scale(CY_MARGIN);
}

void
CFileOpenSave::_Layout()
{
    RECT rc;
    HDWP hdwp;
    int cx, cy, yBrowserTop, yBrowserBottom, y, cyCustom;
    int cxButton, cxCancel, cxOk, xOk, yButtons;
    BOOL fShowType = _hwndType && _fShowType;

    if (!_hwnd)
        return;

    GetClientRect(_hwnd, &rc);
    cx = rc.right;
    cy = rc.bottom;

    /* The navigation bar sizes itself and reports its height back */
    if (_pdwNavBar)
    {
        RECT rcBorder = { 0, 0, cx, cy };
        _pdwNavBar->ResizeBorderDW(&rcBorder, static_cast<IDockingWindowSite *>(this), FALSE);
    }
    else if (_hwndFallbackNav)
    {
        _cyNavBar = _Scale(CY_FALLBACK_NAVBAR);
    }

    yBrowserTop = _cyNavBar;
    yBrowserBottom = _fMini ? yBrowserTop : cy - _BottomPanelHeight();
    if (yBrowserBottom < yBrowserTop)
        yBrowserBottom = yBrowserTop;

    SetRect(&_rcBrowser, 0, yBrowserTop, cx, yBrowserBottom);
    if (_cxNavPane < 0)
        _cxNavPane = _Scale(_fOrbit ? 192 : CX_NAVPANE);
    _cxNavPane = max(0, min(_cxNavPane, cx / 2));

    hdwp = BeginDeferWindowPos(16);

    if (_hwndFallbackNav)
        hdwp = DeferWindowPos(hdwp, _hwndFallbackNav, NULL, 0, 0, cx, _cyNavBar, SWP_NOZORDER | SWP_NOACTIVATE);

    /* Browser area: command bar, navigation pane and the item view */
    if (!_fMini)
    {
        int cyCmd = _hwndCmdBar ? _Scale(CY_COMMANDBAR) : 0;
        int yView = yBrowserTop + cyCmd;
        int xView = _hwndTree ? _cxNavPane + _Scale(CX_SPLITTER) : 0;
        RECT rcView;

        if (_hwndCmdBar)
        {
            SIZE sizeBar = { 0 };
            int cxRight = 0;

            if (_hwndViewBar)
            {
                SendMessageW(_hwndViewBar, TB_GETMAXSIZE, 0, (LPARAM)&sizeBar);
                cxRight = sizeBar.cx + _Scale(8);
                hdwp = DeferWindowPos(hdwp, _hwndViewBar, NULL, cx - cxRight, yBrowserTop + (cyCmd - sizeBar.cy) / 2,
                                      sizeBar.cx, sizeBar.cy, SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
            }
            SendMessageW(_hwndCmdBar, TB_GETMAXSIZE, 0, (LPARAM)&sizeBar);
            hdwp = DeferWindowPos(hdwp, _hwndCmdBar, NULL, _Scale(8), yBrowserTop + (cyCmd - sizeBar.cy) / 2,
                                  max(0, cx - cxRight - _Scale(8)), sizeBar.cy,
                                  SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        }

        if (_hwndTree)
        {
            hdwp = DeferWindowPos(hdwp, _hwndTree, NULL, 0, yView, _cxNavPane, yBrowserBottom - yView,
                                  SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        }

        SetRect(&rcView, xView, yView, cx, yBrowserBottom);
        if (_peb)
            _peb->SetRect(&hdwp, rcView);
    }
    else
    {
        RECT rcEmpty = { 0 };

        if (_hwndCmdBar)
            hdwp = DeferWindowPos(hdwp, _hwndCmdBar, NULL, 0, 0, 0, 0, SWP_NOZORDER | SWP_NOACTIVATE | SWP_HIDEWINDOW);
        if (_hwndViewBar)
            hdwp = DeferWindowPos(hdwp, _hwndViewBar, NULL, 0, 0, 0, 0, SWP_NOZORDER | SWP_NOACTIVATE | SWP_HIDEWINDOW);
        if (_hwndTree)
            hdwp = DeferWindowPos(hdwp, _hwndTree, NULL, 0, 0, 0, 0, SWP_NOZORDER | SWP_NOACTIVATE | SWP_HIDEWINDOW);
        if (_peb)
            _peb->SetRect(&hdwp, rcEmpty);
    }

    /* Buttons, Cancel sits in the corner and OK to its left */
    yButtons = cy - _Scale(CY_MARGIN) - _Scale(CY_BUTTON);
    cxButton = _Scale(CX_BUTTON);
    cxCancel = cxButton;
    cxOk = cxButton;
    {
        SIZE sizeIdeal = { 0 };

        if (SendMessageW(_hwndCancel, BCM_GETIDEALSIZE, 0, (LPARAM)&sizeIdeal) && sizeIdeal.cx > cxCancel)
            cxCancel = sizeIdeal.cx;
        sizeIdeal.cx = 0;
        if (SendMessageW(_hwndOk, BCM_GETIDEALSIZE, 0, (LPARAM)&sizeIdeal) && sizeIdeal.cx > cxOk)
            cxOk = sizeIdeal.cx;
    }
    hdwp = DeferWindowPos(hdwp, _hwndCancel, NULL, cx - _Scale(CX_MARGIN) - cxCancel, yButtons, cxCancel,
                          _Scale(CY_BUTTON), SWP_NOZORDER | SWP_NOACTIVATE);
    xOk = cx - _Scale(CX_MARGIN) - cxCancel - _Scale(CX_BUTTON_GAP) - cxOk;
    hdwp = DeferWindowPos(hdwp, _hwndOk, NULL, xOk, yButtons, cxOk, _Scale(CY_BUTTON), SWP_NOZORDER | SWP_NOACTIVATE);

    if (_hwndGrip)
    {
        int cxGrip = GetSystemMetrics(SM_CXVSCROLL), cyGrip = GetSystemMetrics(SM_CYHSCROLL);
        hdwp = DeferWindowPos(hdwp, _hwndGrip, NULL, cx - cxGrip, cy - cyGrip, cxGrip, cyGrip,
                              SWP_NOZORDER | SWP_NOACTIVATE | (_fMini ? SWP_HIDEWINDOW : SWP_SHOWWINDOW));
    }

    /* File name and type rows */
    cyCustom = _MeasureCustomArea(cx);
    if (!_fSave)
    {
        int xCombo = max(cx / 5, _Scale(100));
        int cxType = _fOrbit ? min(cx / 3, _Scale(205)) : cx / 5;
        int xType = cx - _Scale(CX_MARGIN) - cxType;
        int xNameRight = fShowType ? xType - _Scale(CX_BUTTON_GAP) : cx - _Scale(CX_MARGIN);
        RECT rcLabel = { 0 };

        y = yBrowserBottom + _Scale(CY_OPEN_ROW_TOP);
        if (cyCustom)
        {
            _PlaceCustomControls(&hdwp, xCombo, y, cx - xCombo - _Scale(CX_MARGIN));
            y += cyCustom + _Scale(CY_OPEN_ROW_TOP);
        }

        if (_hwndNameLabel)
        {
            HDC hdc = GetDC(_hwndNameLabel);
            HGDIOBJ hfontOld = SelectObject(hdc, _hfont);
            WCHAR szLabel[128];

            GetWindowTextW(_hwndNameLabel, szLabel, _countof(szLabel));
            DrawTextW(hdc, szLabel, -1, &rcLabel, DT_CALCRECT | DT_SINGLELINE);
            SelectObject(hdc, hfontOld);
            ReleaseDC(_hwndNameLabel, hdc);

            hdwp = DeferWindowPos(hdwp, _hwndNameLabel, NULL, xCombo - _Scale(CX_LABEL_GAP) - rcLabel.right,
                                  y + (_Scale(CY_ROW) - rcLabel.bottom) / 2, rcLabel.right, rcLabel.bottom,
                                  SWP_NOZORDER | SWP_NOACTIVATE);
        }
        if (_hwndName)
        {
            hdwp = DeferWindowPos(hdwp, _hwndName, NULL, xCombo, y, max(0, xNameRight - xCombo), _Scale(200),
                                  SWP_NOZORDER | SWP_NOACTIVATE);
        }
        if (_hwndType)
        {
            hdwp = DeferWindowPos(hdwp, _hwndType, NULL, xType, y, cxType, _Scale(200),
                                  SWP_NOZORDER | SWP_NOACTIVATE);
        }
        if (_hwndTypeLabel)
            hdwp = DeferWindowPos(hdwp, _hwndTypeLabel, NULL, 0, 0, 0, 0, SWP_NOZORDER | SWP_NOACTIVATE | SWP_HIDEWINDOW);
    }
    else
    {
        int xLabelRight = _Scale(CX_SAVE_LABEL_RIGHT);
        int xCombo = xLabelRight + _Scale(CX_LABEL_GAP);
        int cxCombo = max(0, cx - _Scale(CX_SAVE_RIGHT_MARGIN) - xCombo);
        HWND rghwndLabel[2] = { _hwndNameLabel, _hwndTypeLabel };
        HWND rghwndField[2] = { _hwndName, _hwndType };

        y = yBrowserBottom + _Scale(CY_SAVE_ROW_TOP);
        for (int i = 0; i < 2; i++)
        {
            if (rghwndLabel[i] && rghwndField[i] && (i == 0 || fShowType))
            {
                RECT rcLabel = { 0 };
                HDC hdc = GetDC(rghwndLabel[i]);
                HGDIOBJ hfontOld = SelectObject(hdc, _hfont);
                WCHAR szLabel[128];

                GetWindowTextW(rghwndLabel[i], szLabel, _countof(szLabel));
                DrawTextW(hdc, szLabel, -1, &rcLabel, DT_CALCRECT | DT_SINGLELINE);
                SelectObject(hdc, hfontOld);
                ReleaseDC(rghwndLabel[i], hdc);

                hdwp = DeferWindowPos(hdwp, rghwndLabel[i], NULL, xLabelRight - rcLabel.right,
                                      y + (_Scale(CY_ROW) - rcLabel.bottom) / 2, rcLabel.right, rcLabel.bottom,
                                      SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
                hdwp = DeferWindowPos(hdwp, rghwndField[i], NULL, xCombo, y, cxCombo, _Scale(200),
                                      SWP_NOZORDER | SWP_NOACTIVATE);
            }
            y += _Scale(CY_ROW) + _Scale(CY_SAVE_ROW_GAP);
        }

        if (cyCustom)
            _PlaceCustomControls(&hdwp, xCombo, y + _Scale(CY_CUSTOM_GAP) - _Scale(CY_SAVE_ROW_GAP),
                                 cx - xCombo - _Scale(CX_MARGIN));
    }

    /* The prominent control and the folder toggle share the button row */
    for (UINT i = 0; i < _cControls; i++)
    {
        PCUSTOM_CONTROL pctl = &_rgControls[i];

        if (pctl->fProminent && pctl->hwnd && _IsControlVisible(pctl))
        {
            hdwp = DeferWindowPos(hdwp, pctl->hwnd, NULL, xOk - _Scale(CX_BUTTON_GAP) - pctl->Desired.cx,
                                  yButtons + (_Scale(CY_BUTTON) - pctl->Desired.cy) / 2, pctl->Desired.cx,
                                  pctl->Desired.cy, SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }

    if (_hwndToggle)
    {
        SIZE sizeToggle = { 0 };

        SendMessageW(_hwndToggle, TB_GETMAXSIZE, 0, (LPARAM)&sizeToggle);
        sizeToggle.cy = max(sizeToggle.cy, (LONG)_Scale(CY_TOGGLE));
        hdwp = DeferWindowPos(hdwp, _hwndToggle, NULL, _Scale(CX_TOGGLE_LEFT), yButtons + _Scale(CY_BUTTON) - sizeToggle.cy,
                              sizeToggle.cx, sizeToggle.cy, SWP_NOZORDER | SWP_NOACTIVATE);
    }

    EndDeferWindowPos(hdwp);
    InvalidateRect(_hwnd, NULL, TRUE);
}

void
CFileOpenSave::_OnSplitterDrag(
    _In_ int x)
{
    RECT rc;

    GetClientRect(_hwnd, &rc);
    x = max(_Scale(60), min(x, (int)rc.right / 2));
    if (x != _cxNavPane)
    {
        _cxNavPane = x;
        _Layout();
    }
}

void
CFileOpenSave::_PaintBackground(
    _In_ HDC hdc)
{
    RECT rc, rcBand;

    GetClientRect(_hwnd, &rc);
    if (_fOrbit && !_fDarkControls)
    {
        int saved = SaveDC(hdc);
        FillRect(hdc, &rc, OrbitDialog::Brush(hdc, OrbitDialog::Paper));
        OrbitDialog::Footer(hdc, rc, _rcBrowser.bottom);
        RestoreDC(hdc, saved);
    }
    else
        FillRect(hdc, &rc, AppDarkGetSysColorBrush(COLOR_3DFACE));

    if (_fMini || IsRectEmpty(&_rcBrowser) || !_hwndCmdBar)
        return;

    /* The command bar and the splitter are drawn on the window color */
    rcBand = _rcBrowser;
    FillRect(hdc, &rcBand, AppDarkGetSysColorBrush(COLOR_WINDOW));

    rcBand.top = _rcBrowser.top + _Scale(CY_COMMANDBAR) - 1;
    rcBand.bottom = rcBand.top + 1;
    FillRect(hdc, &rcBand, AppDarkGetSysColorBrush(COLOR_3DLIGHT));

    rcBand = _rcBrowser;
    rcBand.top = rcBand.bottom - 1;
    FillRect(hdc, &rcBand, AppDarkGetSysColorBrush(COLOR_3DLIGHT));
}

HBRUSH
CFileOpenSave::_GetFieldBrush()
{
    if (!_hbrDarkField)
        _hbrDarkField = CreateSolidBrush(ITEMDLG_DARK_FIELD);
    return _hbrDarkField;
}

static
VOID
ItemDlg_SetFieldTheme(
    _In_opt_ HWND hwnd,
    _In_ BOOL fDark)
{
    if (hwnd)
        SetWindowTheme(hwnd, fDark ? L"CFD" : NULL, NULL);
}

/* Edits and combo boxes use the CFD dark classes only while the dialog is dark */
void
CFileOpenSave::_ApplyDarkControls()
{
    BOOL fDark = AppDarkIsActive();

    if (fDark == _fDarkControls)
        return;
    _fDarkControls = fDark;

    ItemDlg_SetFieldTheme(_hwndName, fDark);
    if (_hwndNameEdit != _hwndName)
        ItemDlg_SetFieldTheme(_hwndNameEdit, fDark);
    ItemDlg_SetFieldTheme(_hwndType, fDark);
    ItemDlg_SetFieldTheme(_hwndAddress, fDark);

    for (UINT i = 0; i < _cControls; i++)
    {
        PCUSTOM_CONTROL pctl = &_rgControls[i];

        if (pctl->Kind == CustomComboBox || pctl->Kind == CustomEditBox)
            ItemDlg_SetFieldTheme(pctl->hwnd, fDark);
    }
}

void
CFileOpenSave::_OnSettingChange(
    _In_ LPARAM lParam)
{
    HWND hwndView = NULL;

    _fOrbit = OrbitDialog::Active();
    if (!AppDarkOnSettingChange(_hwnd, lParam))
        return;

    _ApplyDarkControls();

    /* The view and the panes repaint themselves for the new mode */
    if (_psv && SUCCEEDED(_psv->GetWindow(&hwndView)) && hwndView)
        SendMessageW(hwndView, WM_SETTINGCHANGE, 0, lParam);
    if (_hwndTree)
        SendMessageW(_hwndTree, WM_SETTINGCHANGE, 0, lParam);
    if (_hwndNavBar)
        SendMessageW(_hwndNavBar, WM_SETTINGCHANGE, 0, lParam);
}

void
CFileOpenSave::_SetMiniMode(
    _In_ BOOL fMini,
    _In_ BOOL fResize)
{
    RECT rcWindow, rcClient;
    int cyFull;

    if (_fNoMiniMode)
        fMini = FALSE;
    if (fMini == _fMini && fResize)
    {
        _UpdateToggle();
        return;
    }

    GetWindowRect(_hwnd, &rcWindow);
    GetClientRect(_hwnd, &rcClient);

    _fMini = fMini;
    if (fMini)
    {
        /* Remember the expanded height and drop to the navigation bar and the panel */
        _cyMiniHeight = rcWindow.bottom - rcWindow.top;
        cyFull = (rcWindow.bottom - rcWindow.top) - rcClient.bottom + _cyNavBar + _BottomPanelHeight();
    }
    else
    {
        cyFull = _cyMiniHeight ? _cyMiniHeight : max((int)(rcWindow.bottom - rcWindow.top), (int)_Scale(CY_DEFAULT_HEIGHT));
    }
    if (_peb)
    {
        HWND hwndView = NULL;

        if (_psv && SUCCEEDED(_psv->GetWindow(&hwndView)) && hwndView)
            ShowWindow(hwndView, fMini ? SW_HIDE : SW_SHOW);
    }

    _UpdateToggle();
    if (fResize)
    {
        SetWindowPos(_hwnd, NULL, 0, 0, rcWindow.right - rcWindow.left, cyFull,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    _Layout();
}

void
CFileOpenSave::_UpdateToggle()
{
    TBBUTTONINFOW tbbi = { sizeof(tbbi) };
    PWSTR pszText;

    if (!_hwndToggle)
        return;

    ShowWindow(_hwndToggle, _fNoMiniMode ? SW_HIDE : SW_SHOW);
    pszText = ItemDlg_LoadString(_fMini ? IDS_ITEMDLG_BROWSEFOLDERS : IDS_ITEMDLG_HIDEFOLDERS);
    if (pszText)
    {
        tbbi.dwMask = TBIF_TEXT | TBIF_IMAGE;
        tbbi.pszText = pszText;
        tbbi.iImage = _fMini ? 1 : 0;
        SendMessageW(_hwndToggle, TB_SETBUTTONINFOW, IDM_ITEMDLG_TOGGLE, (LPARAM)&tbbi);
        CoTaskMemFree(pszText);
    }
    SendMessageW(_hwndToggle, TB_AUTOSIZE, 0, 0);
}

/* Standard controls */

void
CFileOpenSave::_InitStandardControls()
{
    _hwndNameLabel = GetDlgItem(_hwnd, stc3);
    _hwndName = GetDlgItem(_hwnd, cmb13);
    _hwndTypeLabel = GetDlgItem(_hwnd, stc2);
    _hwndType = GetDlgItem(_hwnd, cmb1);
    _hwndOk = GetDlgItem(_hwnd, IDOK);
    _hwndCancel = GetDlgItem(_hwnd, IDCANCEL);
    _hwndNameEdit = _hwndName ? (HWND)SendMessageW(_hwndName, CBEM_GETEDITCONTROL, 0, 0) : NULL;

    ShowWindow(GetDlgItem(_hwnd, pshHelp), SW_HIDE);

    if (_hwndNameEdit)
        SendMessageW(_hwndNameEdit, EM_LIMITTEXT, 0, 0);

    /* Picking folders has neither a file type nor file names to type in */
    _fShowType = !(_fos & FOS_PICKFOLDERS) && _cSpec;
    if (!_fShowType)
    {
        ShowWindow(_hwndType, SW_HIDE);
        ShowWindow(_hwndTypeLabel, SW_HIDE);
    }

    /* The save dialog toggles between browsing folders and the collapsed layout */
    if (_fSave)
    {
        HIMAGELIST himl;
        TBBUTTON tbb = { 0 };

        _hwndToggle = CreateWindowExW(0, TOOLBARCLASSNAMEW, NULL,
                                      WS_CHILD | WS_TABSTOP | TBSTYLE_FLAT | TBSTYLE_LIST | CCS_NODIVIDER |
                                      CCS_NORESIZE | CCS_NOPARENTALIGN,
                                      0, 0, 0, 0, _hwnd, (HMENU)IDC_ITEMDLG_TOGGLE, COMDLG32_hInstance, NULL);
        if (_hwndToggle)
        {
            SendMessageW(_hwndToggle, TB_BUTTONSTRUCTSIZE, sizeof(TBBUTTON), 0);
            SendMessageW(_hwndToggle, TB_SETEXTENDEDSTYLE, 0, TBSTYLE_EX_MIXEDBUTTONS);
            SendMessageW(_hwndToggle, WM_SETFONT, (WPARAM)_hfont, FALSE);

            /* Up and down chevrons drawn from the Marlett font */
            himl = ImageList_Create(_Scale(16), _Scale(16), ILC_COLOR32 | ILC_MASK, 2, 0);
            if (himl)
            {
                static const WCHAR rgchGlyph[2] = { L'5', L'6' };
                HDC hdcScreen = GetDC(NULL);
                HDC hdc = CreateCompatibleDC(hdcScreen);
                HFONT hfontMarlett = CreateFontW(-_Scale(12), 0, 0, 0, FW_NORMAL, 0, 0, 0, SYMBOL_CHARSET, 0, 0, 0, 0,
                                                 L"Marlett");

                for (int i = 0; i < 2; i++)
                {
                    HBITMAP hbm = CreateCompatibleBitmap(hdcScreen, _Scale(16), _Scale(16));
                    HGDIOBJ hbmOld = SelectObject(hdc, hbm);
                    HGDIOBJ hfontOld = SelectObject(hdc, hfontMarlett);
                    RECT rc = { 0, 0, _Scale(16), _Scale(16) };

                    FillRect(hdc, &rc, (HBRUSH)GetStockObject(WHITE_BRUSH));
                    SetBkMode(hdc, TRANSPARENT);
                    SetTextColor(hdc, GetSysColor(COLOR_BTNTEXT));
                    DrawTextW(hdc, &rgchGlyph[i], 1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                    SelectObject(hdc, hfontOld);
                    SelectObject(hdc, hbmOld);
                    ImageList_AddMasked(himl, hbm, RGB(255, 255, 255));
                    DeleteObject(hbm);
                }

                DeleteObject(hfontMarlett);
                DeleteDC(hdc);
                ReleaseDC(NULL, hdcScreen);
                SendMessageW(_hwndToggle, TB_SETIMAGELIST, 0, (LPARAM)himl);
            }

            tbb.iBitmap = 0;
            tbb.idCommand = IDM_ITEMDLG_TOGGLE;
            tbb.fsState = TBSTATE_ENABLED;
            tbb.fsStyle = BTNS_AUTOSIZE | BTNS_SHOWTEXT;
            tbb.iString = (INT_PTR)L"";
            SendMessageW(_hwndToggle, TB_ADDBUTTONSW, 1, (LPARAM)&tbb);
        }
    }
}

void
CFileOpenSave::_FillFileTypes()
{
    UINT i;

    if (!_hwndType)
        return;

    SendMessageW(_hwndType, CB_RESETCONTENT, 0, 0);
    for (i = 0; i < _cSpec; i++)
        SendMessageW(_hwndType, CB_ADDSTRING, 0, (LPARAM)_rgSpec[i].pszName);

    if (_cSpec)
    {
        if (!_iFileType)
            _iFileType = 1;
        SendMessageW(_hwndType, CB_SETCURSEL, _iFileType - 1, 0);
        _UpdateDefaultExtension();
    }
}

void
CFileOpenSave::_ApplyLabels()
{
    PWSTR pszText;

    if (_pszTitle)
    {
        SetWindowTextW(_hwnd, _pszTitle);
    }
    else
    {
        pszText = ItemDlg_LoadString(_fSave ? IDS_SAVE_AS : IDS_ITEMDLG_OPENTITLE);
        if (pszText)
        {
            SetWindowTextW(_hwnd, pszText);
            CoTaskMemFree(pszText);
        }
    }

    if (_pszFileNameLabel)
    {
        SetWindowTextW(_hwndNameLabel, _pszFileNameLabel);
    }
    else
    {
        pszText = ItemDlg_LoadString((_fos & FOS_PICKFOLDERS) ? IDS_ITEMDLG_FOLDER : IDS_ITEMDLG_FILENAME);
        if (pszText)
        {
            SetWindowTextW(_hwndNameLabel, pszText);
            CoTaskMemFree(pszText);
        }
    }

    pszText = ItemDlg_LoadString(_fSave ? IDS_ITEMDLG_SAVETYPE : IDS_ITEMDLG_FILETYPE);
    if (pszText)
    {
        SetWindowTextW(_hwndTypeLabel, pszText);
        CoTaskMemFree(pszText);
    }

    if (_pszCancelLabel)
        SetWindowTextW(_hwndCancel, _pszCancelLabel);

    _UpdateOkLabel();
    _Layout();
}

void
CFileOpenSave::_UpdateOkLabel()
{
    PWSTR pszText;
    UINT ids;

    if (!_hwndOk)
        return;

    if (_pszOkLabel)
    {
        SetWindowTextW(_hwndOk, _pszOkLabel);
        return;
    }

    if (_fos & FOS_PICKFOLDERS)
        ids = IDS_SELECT_FOLDER;
    else
        ids = _fSave ? IDS_SAVE_BUTTON : IDS_ITEMDLG_OPEN;

    pszText = ItemDlg_LoadString(ids);
    if (pszText)
    {
        SetWindowTextW(_hwndOk, pszText);
        CoTaskMemFree(pszText);
    }
}

HRESULT
CFileOpenSave::_SetEditText(
    _In_ PCWSTR pszText)
{
    HWND hwnd = _hwndNameEdit ? _hwndNameEdit : _hwndName;

    if (!hwnd)
        return E_FAIL;

    SetWindowTextW(hwnd, pszText);
    _fNameDirty = FALSE;
    return S_OK;
}

HRESULT
CFileOpenSave::_GetEditText(
    _Outptr_ PWSTR *ppsz)
{
    HWND hwnd = _hwndNameEdit ? _hwndNameEdit : _hwndName;
    int cch;
    PWSTR psz;

    *ppsz = NULL;
    if (!hwnd)
        return E_FAIL;

    cch = GetWindowTextLengthW(hwnd);
    psz = (PWSTR)CoTaskMemAlloc((cch + 1) * sizeof(*psz));
    if (!psz)
        return E_OUTOFMEMORY;

    GetWindowTextW(hwnd, psz, cch + 1);
    *ppsz = psz;
    return S_OK;
}

void
CFileOpenSave::_OnTypeChanged()
{
    LRESULT iSel = SendMessageW(_hwndType, CB_GETCURSEL, 0, 0);

    if (iSel == CB_ERR)
        return;

    _iFileType = (UINT)iSel + 1;

    /* A wildcard typed earlier gives way to the chosen type */
    if (_pszCustomSpec)
    {
        CoTaskMemFree(_pszCustomSpec);
        _pszCustomSpec = NULL;
    }

    _UpdateDefaultExtension();
    _RefreshView();
    _FireTypeChange();
}

void
CFileOpenSave::_SetupAutoComplete()
{
    IAutoComplete2 *pac;
    IUnknown *punkList;

    if (!_hwndNameEdit || (_fos & FOS_PICKFOLDERS))
        return;

    if (FAILED(CoCreateInstance(CLSID_ACListISF, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&punkList))))
        return;

    if (SUCCEEDED(CoCreateInstance(CLSID_AutoComplete, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pac))))
    {
        if (SUCCEEDED(pac->Init(_hwndNameEdit, punkList, NULL, NULL)))
        {
            pac->SetOptions(ACO_AUTOSUGGEST | ACO_USETAB);
            _pac = pac;
            _punkACList = punkList;
            _UpdateAutoCompleteFolder();
            return;
        }
        pac->Release();
    }
    punkList->Release();
}

void
CFileOpenSave::_UpdateAutoCompleteFolder()
{
    ICurrentWorkingDirectory *pcwd;
    WCHAR szPath[MAX_PATH];

    if (!_punkACList || !_pidlCurrent || !SHGetPathFromIDListW(_pidlCurrent, szPath))
        return;

    if (SUCCEEDED(_punkACList->QueryInterface(IID_ICurrentWorkingDirectory, (void **)&pcwd)))
    {
        pcwd->SetDirectory(szPath);
        pcwd->Release();
    }
}

/* Event delivery to the application */

void
CFileOpenSave::_FireFolderChanging(
    _In_ IShellItem *psi,
    _Out_ BOOL *pfCancel)
{
    *pfCancel = FALSE;
    for (UINT i = 0; i < _cEvents; i++)
    {
        HRESULT hr;

        if (!_rgEvents[i])
            continue;

        /* Only S_OK and E_NOTIMPL let the navigation go on, S_FALSE stops it too */
        hr = _rgEvents[i]->OnFolderChanging(_AsDialog(), psi);
        if (hr != S_OK && hr != E_NOTIMPL)
            *pfCancel = TRUE;
    }
}

void
CFileOpenSave::_FireFolderChange()
{
    for (UINT i = 0; i < _cEvents; i++)
    {
        if (_rgEvents[i])
            _rgEvents[i]->OnFolderChange(_AsDialog());
    }
}

void
CFileOpenSave::_FireSelectionChange()
{
    for (UINT i = 0; i < _cEvents; i++)
    {
        if (_rgEvents[i])
            _rgEvents[i]->OnSelectionChange(_AsDialog());
    }
}

void
CFileOpenSave::_FireTypeChange()
{
    for (UINT i = 0; i < _cEvents; i++)
    {
        if (_rgEvents[i])
            _rgEvents[i]->OnTypeChange(_AsDialog());
    }
}

BOOL
CFileOpenSave::_FireFileOk()
{
    for (UINT i = 0; i < _cEvents; i++)
    {
        HRESULT hr;

        if (!_rgEvents[i])
            continue;

        /* A sink that does not implement OnFileOk accepts the result */
        hr = _rgEvents[i]->OnFileOk(_AsDialog());
        if (hr != S_OK && hr != E_NOTIMPL)
            return FALSE;
    }
    return TRUE;
}

FDE_OVERWRITE_RESPONSE
CFileOpenSave::_FireOverwrite(
    _In_ IShellItem *psi)
{
    FDE_OVERWRITE_RESPONSE response = FDEOR_DEFAULT;

    for (UINT i = 0; i < _cEvents; i++)
    {
        FDE_OVERWRITE_RESPONSE r = FDEOR_DEFAULT;

        if (_rgEvents[i] && SUCCEEDED(_rgEvents[i]->OnOverwrite(_AsDialog(), psi, &r)) && r != FDEOR_DEFAULT)
            response = r;
    }
    return response;
}

void
CFileOpenSave::_FireItemSelected(
    _In_ DWORD dwIdCtl,
    _In_ DWORD dwIdItem)
{
    for (UINT i = 0; i < _cEvents; i++)
    {
        IFileDialogControlEvents *pfdce;

        if (_rgEvents[i] && SUCCEEDED(_rgEvents[i]->QueryInterface(IID_PPV_ARGS(&pfdce))))
        {
            pfdce->OnItemSelected(static_cast<IFileDialogCustomize *>(this), dwIdCtl, dwIdItem);
            pfdce->Release();
        }
    }
}

void
CFileOpenSave::_FireButtonClicked(
    _In_ DWORD dwIdCtl)
{
    for (UINT i = 0; i < _cEvents; i++)
    {
        IFileDialogControlEvents *pfdce;

        if (_rgEvents[i] && SUCCEEDED(_rgEvents[i]->QueryInterface(IID_PPV_ARGS(&pfdce))))
        {
            pfdce->OnButtonClicked(static_cast<IFileDialogCustomize *>(this), dwIdCtl);
            pfdce->Release();
        }
    }
}

void
CFileOpenSave::_FireCheckButtonToggled(
    _In_ DWORD dwIdCtl,
    _In_ BOOL fChecked)
{
    for (UINT i = 0; i < _cEvents; i++)
    {
        IFileDialogControlEvents *pfdce;

        if (_rgEvents[i] && SUCCEEDED(_rgEvents[i]->QueryInterface(IID_PPV_ARGS(&pfdce))))
        {
            pfdce->OnCheckButtonToggled(static_cast<IFileDialogCustomize *>(this), dwIdCtl, fChecked);
            pfdce->Release();
        }
    }
}

void
CFileOpenSave::_FireControlActivating(
    _In_ DWORD dwIdCtl)
{
    for (UINT i = 0; i < _cEvents; i++)
    {
        IFileDialogControlEvents *pfdce;

        if (_rgEvents[i] && SUCCEEDED(_rgEvents[i]->QueryInterface(IID_PPV_ARGS(&pfdce))))
        {
            pfdce->OnControlActivating(static_cast<IFileDialogCustomize *>(this), dwIdCtl);
            pfdce->Release();
        }
    }
}

/* Persistence of the last folder and the window size, per application or client GUID */

PCWSTR
CFileOpenSave::_GetPersistName()
{
    if (_szPersistName[0])
        return _szPersistName;

    if (_fHasClientGuid)
    {
        StringFromGUID2(_guidClient, _szPersistName, _countof(_szPersistName));
    }
    else
    {
        WCHAR szModule[MAX_PATH];

        GetModuleFileNameW(NULL, szModule, _countof(szModule));
        StringCchCopyW(_szPersistName, _countof(_szPersistName), PathFindFileNameW(szModule));
    }
    return _szPersistName;
}

BOOL
CFileOpenSave::_LoadLastVisitedFolder(
    _Outptr_ PIDLIST_ABSOLUTE *ppidl)
{
    BYTE rgb[4096];
    DWORD cb = sizeof(rgb), dwType;

    *ppidl = NULL;
    if (SHGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\ComDlg32\\LastVisitedPidlMRU",
                    _GetPersistName(), &dwType, rgb, &cb) != ERROR_SUCCESS || dwType != REG_BINARY ||
        cb < sizeof(USHORT) || ILGetSize((PCIDLIST_ABSOLUTE)rgb) > cb)
    {
        return FALSE;
    }

    *ppidl = ILClone((PCIDLIST_ABSOLUTE)rgb);
    return *ppidl != NULL;
}

void
CFileOpenSave::_SaveLastVisitedFolder()
{
    if (!_pidlCurrent)
        return;

    SHSetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\ComDlg32\\LastVisitedPidlMRU",
                _GetPersistName(), REG_BINARY, _pidlCurrent, ILGetSize(_pidlCurrent));
}

typedef struct _ITEMDLG_SAVED_SIZE
{
    LONG cx;
    LONG cy;
    LONG cyExpanded;
    BOOL fMini;
} ITEMDLG_SAVED_SIZE;

void
CFileOpenSave::_LoadSavedSize(
    _Out_ SIZE *psize,
    _Out_ BOOL *pfMini)
{
    ITEMDLG_SAVED_SIZE saved;
    DWORD cb = sizeof(saved), dwType;

    *pfMini = FALSE;
    if (SHGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\ComDlg32\\CIDSizeMRU",
                    _GetPersistName(), &dwType, &saved, &cb) != ERROR_SUCCESS || dwType != REG_BINARY ||
        cb != sizeof(saved))
    {
        return;
    }

    if (saved.cx > 0 && saved.cyExpanded > 0)
    {
        psize->cx = saved.cx;
        psize->cy = saved.cyExpanded;
    }
    /* FOS_DEFAULTNOMINIMODE opens expanded whatever was used last */
    *pfMini = saved.fMini && !(_fos & FOS_DEFAULTNOMINIMODE);
}

void
CFileOpenSave::_SaveSize()
{
    ITEMDLG_SAVED_SIZE saved;
    RECT rc;

    if (!_hwnd || IsIconic(_hwnd) || !GetWindowRect(_hwnd, &rc))
        return;

    /* Custom controls change the height, so only the plain size is kept */
    saved.cx = rc.right - rc.left;
    saved.cy = rc.bottom - rc.top;
    saved.cyExpanded = _fMini ? _cyMiniHeight : saved.cy;
    saved.cyExpanded -= _MeasureCustomArea(saved.cx);
    saved.fMini = _fMini;

    SHSetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\ComDlg32\\CIDSizeMRU",
                _GetPersistName(), REG_BINARY, &saved, sizeof(saved));
}
