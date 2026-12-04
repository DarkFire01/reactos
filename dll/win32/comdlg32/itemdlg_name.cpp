/*
 * PROJECT:     ReactOS Common Dialogs
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Common item dialog file names, filters, the item view callbacks and the OK button
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"
#include "itemdlg.h"
#include <strsafe.h>

WINE_DEFAULT_DEBUG_CHANNEL(commdlg);

static
BOOL
WINAPI
IsWildName(
    _In_ PCWSTR pszName)
{
    return wcspbrk(pszName, L"*?") != NULL;
}

static
BOOL
WINAPI
IsContainer(
    _In_ SFGAOF sfgao)
{
    /* Archives report both, they are picked like files */
    return (sfgao & SFGAO_FOLDER) && !(sfgao & SFGAO_STREAM);
}

static
HRESULT
WINAPI
GetItemAttributes(
    _In_ IShellItem *psi,
    _In_ SFGAOF sfgaoMask,
    _Out_ SFGAOF *psfgao)
{
    *psfgao = 0;
    return psi->GetAttributes(sfgaoMask, psfgao);
}

PCWSTR
CFileOpenSave::_GetCurrentSpec()
{
    if (_pszCustomSpec)
        return _pszCustomSpec;
    if (_cSpec && _iFileType >= 1 && _iFileType <= _cSpec)
        return _rgSpec[_iFileType - 1].pszSpec;
    return NULL;
}

BOOL
CFileOpenSave::_MatchesFilter(
    _In_ PCWSTR pszName)
{
    PCWSTR pszSpec = _GetCurrentSpec();

    if (!pszSpec || !*pszSpec)
        return TRUE;
    return PathMatchSpecW(pszName, pszSpec);
}

/* The extension a typed name gets: the current type's, or the default one for wildcards */
void
CFileOpenSave::_UpdateDefaultExtension()
{
    PCWSTR pszSpec = _GetCurrentSpec();
    WCHAR szExt[MAX_PATH];

    szExt[0] = UNICODE_NULL;
    if (pszSpec)
    {
        PCWSTR pszDot = wcschr(pszSpec, L'.');

        if (pszDot)
        {
            StringCchCopyW(szExt, _countof(szExt), pszDot + 1);
            PWSTR pszEnd = wcspbrk(szExt, L"; ");
            if (pszEnd)
                *pszEnd = UNICODE_NULL;
            if (IsWildName(szExt))
                szExt[0] = UNICODE_NULL;
        }
    }

    if (szExt[0] && _pszDefExt)
        ItemDlg_SetString(&_pszCurrentExt, szExt);
    else
        ItemDlg_SetString(&_pszCurrentExt, _pszDefExt);

    /* Switching the type of a save carries the new extension over to the name */
    if (_fSave && _hwnd && szExt[0] && _pszDefExt)
    {
        PWSTR pszText;

        if (SUCCEEDED(_GetEditText(&pszText)))
        {
            PWSTR pszOldExt = PathFindExtensionW(pszText);

            if (*pszOldExt && !IsWildName(pszText) && _wcsicmp(pszOldExt + 1, szExt))
            {
                BOOL fKnown = FALSE;

                for (UINT i = 0; i < _cSpec && !fKnown; i++)
                    fKnown = PathMatchSpecW(pszText, _rgSpec[i].pszSpec) && wcscmp(_rgSpec[i].pszSpec, L"*.*");

                if (fKnown)
                {
                    WCHAR szNew[MAX_PATH];

                    *pszOldExt = UNICODE_NULL;
                    if (SUCCEEDED(StringCchPrintfW(szNew, _countof(szNew), L"%s.%s", pszText, szExt)))
                        _SetEditText(szNew);
                }
            }
            CoTaskMemFree(pszText);
        }
    }
}

HRESULT
CFileOpenSave::_AddExtension(
    _In_ PCWSTR pszName,
    _Outptr_ PWSTR *ppszOut)
{
    PCWSTR pszExt = PathFindExtensionW(pszName);
    BOOL fAppend;

    *ppszOut = NULL;
    if (!_fSave || !_pszCurrentExt || !*_pszCurrentExt)
        return SHStrDupW(pszName, ppszOut);

    if (!*pszExt || pszExt[1] == UNICODE_NULL)
    {
        fAppend = TRUE;
    }
    else if (_fos & FOS_STRICTFILETYPES)
    {
        fAppend = !_MatchesFilter(pszName);
    }
    else
    {
        HKEY hkey;
        BOOL fKnown = FALSE;

        /* An extension of one of the types or one the system knows stays as typed */
        for (UINT i = 0; i < _cSpec && !fKnown; i++)
            fKnown = PathMatchSpecW(pszName, _rgSpec[i].pszSpec) && wcscmp(_rgSpec[i].pszSpec, L"*.*");

        if (!fKnown && RegOpenKeyExW(HKEY_CLASSES_ROOT, pszExt, 0, KEY_READ, &hkey) == ERROR_SUCCESS)
        {
            fKnown = TRUE;
            RegCloseKey(hkey);
        }
        fAppend = !fKnown;
    }

    if (!fAppend)
        return SHStrDupW(pszName, ppszOut);

    size_t cch = wcslen(pszName) + wcslen(_pszCurrentExt) + 2;
    PWSTR psz = (PWSTR)CoTaskMemAlloc(cch * sizeof(*psz));
    if (!psz)
        return E_OUTOFMEMORY;

    /* A trailing dot is replaced rather than doubled */
    StringCchCopyW(psz, cch, pszName);
    if (*pszExt == L'.' && pszExt[1] == UNICODE_NULL)
        psz[pszExt - pszName] = UNICODE_NULL;
    StringCchCatW(psz, cch, L".");
    StringCchCatW(psz, cch, _pszCurrentExt);
    *ppszOut = psz;
    return S_OK;
}

BOOL
CFileOpenSave::_ApplyWildcard(
    _In_ PCWSTR pszName)
{
    if (!IsWildName(pszName) || wcschr(pszName, L'\\'))
        return FALSE;

    ItemDlg_SetString(&_pszCustomSpec, pszName);
    _UpdateDefaultExtension();
    _RefreshView();
    return TRUE;
}

/* Turns typed text into an absolute item, relative names start in the current folder */
HRESULT
CFileOpenSave::_ParseName(
    _In_ PCWSTR pszName,
    _Outptr_ PIDLIST_ABSOLUTE *ppidl)
{
    WCHAR szFolder[MAX_PATH], szFull[MAX_PATH];
    HRESULT hr;

    *ppidl = NULL;
    if (!*pszName)
        return E_INVALIDARG;

    if (!PathIsRelativeW(pszName) || !wcsncmp(pszName, L"::", 2) || !wcsncmp(pszName, L"\\\\", 2))
        return SHParseDisplayName(pszName, NULL, ppidl, 0, NULL);

    if (_pidlCurrent && SHGetPathFromIDListW(_pidlCurrent, szFolder))
    {
        if (!PathCombineW(szFull, szFolder, pszName))
            return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
        return SHParseDisplayName(szFull, NULL, ppidl, 0, NULL);
    }

    /* Folders outside the file system parse their own names */
    if (_psfCurrent && _pidlCurrent)
    {
        PIDLIST_RELATIVE pidlChild;

        hr = _psfCurrent->ParseDisplayName(_hwnd, NULL, (PWSTR)pszName, NULL, &pidlChild, NULL);
        if (SUCCEEDED(hr))
        {
            *ppidl = ILCombine(_pidlCurrent, pidlChild);
            ILFree(pidlChild);
            hr = *ppidl ? S_OK : E_OUTOFMEMORY;
        }
        return hr;
    }
    return E_FAIL;
}

void
CFileOpenSave::_ShowError(
    _In_ UINT idsMessage,
    _In_ UINT idsHint,
    _In_opt_ PCWSTR pszName)
{
    WCHAR szTitle[256];
    PWSTR pszText = NULL;

    UNREFERENCED_PARAMETER(idsHint);

    GetWindowTextW(_hwnd, szTitle, _countof(szTitle));
    if (SUCCEEDED(ItemDlg_FormatString(idsMessage, &pszText, pszName ? pszName : L"")))
    {
        MessageBoxW(_hwnd, pszText, szTitle, MB_OK | MB_ICONWARNING);
        CoTaskMemFree(pszText);
    }
}

BOOL
CFileOpenSave::_ConfirmOverwrite(
    _In_ IShellItem *psi)
{
    FDE_OVERWRITE_RESPONSE response = _FireOverwrite(psi);
    PWSTR pszName = NULL, pszText = NULL, pszTitle;
    int iAnswer = IDNO;

    if (response == FDEOR_ACCEPT)
        return TRUE;
    if (response == FDEOR_REFUSE)
        return FALSE;

    psi->GetDisplayName(SIGDN_NORMALDISPLAY, &pszName);
    pszTitle = ItemDlg_LoadString(IDS_ITEMDLG_CONFIRMSAVE);
    if (SUCCEEDED(ItemDlg_FormatString(IDS_ITEMDLG_OVERWRITE, &pszText, pszName ? pszName : L"")))
        iAnswer = MessageBoxW(_hwnd, pszText, pszTitle, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);

    CoTaskMemFree(pszText);
    CoTaskMemFree(pszTitle);
    CoTaskMemFree(pszName);
    return iAnswer == IDYES;
}

HRESULT
CFileOpenSave::_SplitNames(
    _In_ PCWSTR pszText,
    _Out_ PWSTR **pppszNames,
    _Out_ UINT *pcNames)
{
    PWSTR *rgpsz;
    UINT cNames = 0, cMax = 1;
    PCWSTR psz;

    *pppszNames = NULL;
    *pcNames = 0;

    for (psz = pszText; *psz; psz++)
    {
        if (*psz == L'"')
            cMax++;
    }

    rgpsz = (PWSTR *)CoTaskMemAlloc(cMax * sizeof(*rgpsz));
    if (!rgpsz)
        return E_OUTOFMEMORY;

    if (!wcschr(pszText, L'"') || !(_fos & FOS_ALLOWMULTISELECT))
    {
        /* One name, quotes around it are not part of it */
        WCHAR szName[MAX_PATH * 4];

        StringCchCopyW(szName, _countof(szName), pszText);
        PathUnquoteSpacesW(szName);
        StrTrimW(szName, L" \t");
        if (FAILED(SHStrDupW(szName, &rgpsz[0])))
        {
            CoTaskMemFree(rgpsz);
            return E_OUTOFMEMORY;
        }
        cNames = 1;
    }
    else
    {
        psz = pszText;
        while ((psz = wcschr(psz, L'"')) != NULL)
        {
            PCWSTR pszEnd = wcschr(++psz, L'"');
            size_t cch;

            if (!pszEnd)
                pszEnd = psz + wcslen(psz);
            cch = pszEnd - psz;

            if (cch)
            {
                rgpsz[cNames] = (PWSTR)CoTaskMemAlloc((cch + 1) * sizeof(WCHAR));
                if (!rgpsz[cNames])
                    break;
                CopyMemory(rgpsz[cNames], psz, cch * sizeof(WCHAR));
                rgpsz[cNames][cch] = UNICODE_NULL;
                cNames++;
            }

            if (!*pszEnd)
                break;
            psz = pszEnd + 1;
        }
    }

    *pppszNames = rgpsz;
    *pcNames = cNames;
    return S_OK;
}

/*
 * Resolves one typed name. Folders are browsed into and *pfNavigated is set,
 * otherwise *ppsi receives the item to return, which may not exist yet.
 */
HRESULT
CFileOpenSave::_ProcessName(
    _In_ PCWSTR pszName,
    _Out_ BOOL *pfNavigated,
    _COM_Outptr_result_maybenull_ IShellItem **ppsi)
{
    PIDLIST_ABSOLUTE pidl = NULL;
    PWSTR pszWithExt = NULL;
    HRESULT hr;

    *pfNavigated = FALSE;
    *ppsi = NULL;

    if (!PathIsRelativeW(pszName) || wcschr(pszName, L'\\') || wcschr(pszName, L'/') || !wcsncmp(pszName, L"::", 2))
    {
        /* A path to a folder is browsed into, the dialog stays open */
        hr = _ParseName(pszName, &pidl);
        if (SUCCEEDED(hr))
        {
            IShellItem *psi;
            SFGAOF sfgao;

            if (SUCCEEDED(SHCreateItemFromIDList(pidl, IID_PPV_ARGS(&psi))))
            {
                if (SUCCEEDED(GetItemAttributes(psi, SFGAO_FOLDER | SFGAO_STREAM, &sfgao)) && IsContainer(sfgao) &&
                    !(_fos & FOS_PICKFOLDERS))
                {
                    psi->Release();
                    *pfNavigated = SUCCEEDED(_NavigateTo(pidl, TRUE));
                    ILFree(pidl);
                    if (*pfNavigated)
                        _SetEditText(L"");
                    return S_OK;
                }
                psi->Release();
            }
            ILFree(pidl);
            pidl = NULL;
        }
    }

    hr = _AddExtension(pszName, &pszWithExt);
    if (FAILED(hr))
        return hr;

    hr = _ParseName(pszWithExt, &pidl);
    if (FAILED(hr) && !_fSave && _pszDefExt && *_pszDefExt && !*PathFindExtensionW(pszName))
    {
        /* Opening "name" finds "name.ext" when that is what exists */
        WCHAR szTry[MAX_PATH];

        if (SUCCEEDED(StringCchPrintfW(szTry, _countof(szTry), L"%s.%s", pszName, _pszDefExt)) &&
            SUCCEEDED(_ParseName(szTry, &pidl)))
        {
            CoTaskMemFree(pszWithExt);
            pszWithExt = NULL;
            SHStrDupW(szTry, &pszWithExt);
            hr = S_OK;
        }
    }
    if (FAILED(hr) && _fSave && wcscmp(pszWithExt, pszName))
    {
        /* The name as typed may already be a folder */
        if (SUCCEEDED(_ParseName(pszName, &pidl)))
        {
            CoTaskMemFree(pszWithExt);
            pszWithExt = NULL;
            SHStrDupW(pszName, &pszWithExt);
            hr = S_OK;
        }
    }

    if (SUCCEEDED(hr))
    {
        IShellItem *psi;
        SFGAOF sfgao;

        hr = SHCreateItemFromIDList(pidl, IID_PPV_ARGS(&psi));
        if (SUCCEEDED(hr) && !(_fos & FOS_PICKFOLDERS) &&
            SUCCEEDED(GetItemAttributes(psi, SFGAO_FOLDER | SFGAO_STREAM, &sfgao)) && IsContainer(sfgao))
        {
            psi->Release();
            *pfNavigated = SUCCEEDED(_NavigateTo(pidl, TRUE));
            if (*pfNavigated)
                _SetEditText(L"");
            ILFree(pidl);
            CoTaskMemFree(pszWithExt);
            return S_OK;
        }

        if (SUCCEEDED(hr))
            *ppsi = psi;
        ILFree(pidl);
        CoTaskMemFree(pszWithExt);
        return hr;
    }

    /* The name does not exist, build an item for it inside its folder */
    {
        WCHAR szFolder[MAX_PATH], szFull[MAX_PATH];

        if ((!_pidlCurrent || !SHGetPathFromIDListW(_pidlCurrent, szFolder)) && PathIsRelativeW(pszWithExt))
        {
            CoTaskMemFree(pszWithExt);
            return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
        }

        if (!PathIsRelativeW(pszWithExt))
            StringCchCopyW(szFull, _countof(szFull), pszWithExt);
        else if (!PathCombineW(szFull, szFolder, pszWithExt))
            szFull[0] = UNICODE_NULL;
        CoTaskMemFree(pszWithExt);

        if (!szFull[0] || PathIsDirectoryW(szFull))
            return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);

        pidl = SHSimpleIDListFromPath(szFull);
        if (!pidl)
            return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);

        hr = SHCreateItemFromIDList(pidl, IID_PPV_ARGS(ppsi));
        ILFree(pidl);
        return SUCCEEDED(hr) ? S_FALSE : hr;
    }
}

/* Applies the option checks to one result, telling the user what is wrong */
BOOL
CFileOpenSave::_ValidateResult(
    _In_ IShellItem *psi,
    _In_ PCWSTR pszTyped)
{
    WCHAR szPath[MAX_PATH];
    PWSTR pszPath = NULL;
    DWORD dwAttrib = INVALID_FILE_ATTRIBUTES;
    BOOL fExists, fHasPath;
    SFGAOF sfgao = 0;

    fHasPath = SUCCEEDED(psi->GetDisplayName(SIGDN_FILESYSPATH, &pszPath));
    if (fHasPath)
    {
        StringCchCopyW(szPath, _countof(szPath), pszPath);
        CoTaskMemFree(pszPath);
        dwAttrib = GetFileAttributesW(szPath);
        fExists = (dwAttrib != INVALID_FILE_ATTRIBUTES);
    }
    else
    {
        szPath[0] = UNICODE_NULL;
        fExists = SUCCEEDED(GetItemAttributes(psi, SFGAO_VALIDATE, &sfgao));
    }

    if (_fos & FOS_NOVALIDATE)
        return TRUE;

    if ((_fos & FOS_FORCEFILESYSTEM) && !fHasPath)
    {
        _ShowError(IDS_ITEMDLG_NOTFILESYSTEM, 0, pszTyped);
        return FALSE;
    }

    if (!fExists)
    {
        WCHAR szParent[MAX_PATH];

        StringCchCopyW(szParent, _countof(szParent), szPath);
        if (fHasPath && PathRemoveFileSpecW(szParent) && (_fos & FOS_PATHMUSTEXIST) && !PathIsDirectoryW(szParent))
        {
            _ShowError(IDS_ITEMDLG_PATHNOTFOUND, 0, pszTyped);
            return FALSE;
        }

        if (!_fSave && (_fos & FOS_FILEMUSTEXIST))
        {
            _ShowError(IDS_ITEMDLG_NOTFOUND, 0, pszTyped);
            return FALSE;
        }

        if (_fos & FOS_CREATEPROMPT)
        {
            WCHAR szTitle[256];
            PWSTR pszText = NULL;
            int iAnswer = IDNO;

            GetWindowTextW(_hwnd, szTitle, _countof(szTitle));
            if (SUCCEEDED(ItemDlg_FormatString(IDS_ITEMDLG_CREATEPROMPT, &pszText, pszTyped)))
                iAnswer = MessageBoxW(_hwnd, pszText, szTitle, MB_YESNO | MB_ICONQUESTION);
            CoTaskMemFree(pszText);
            if (iAnswer != IDYES)
                return FALSE;
        }
        return TRUE;
    }

    if (_fSave)
    {
        if ((_fos & FOS_NOREADONLYRETURN) && dwAttrib != INVALID_FILE_ATTRIBUTES && (dwAttrib & FILE_ATTRIBUTE_READONLY))
        {
            _ShowError(IDS_ITEMDLG_READONLY, 0, pszTyped);
            return FALSE;
        }

        if ((_fos & FOS_OVERWRITEPROMPT) && !_ConfirmOverwrite(psi))
            return FALSE;
    }
    return TRUE;
}

HRESULT
CFileOpenSave::_SelectionToResults(
    _In_opt_ IShellItemArray *psia)
{
    ItemDlg_Assign(&_psiaResults, psia);
    return psia ? S_OK : E_FAIL;
}

void
CFileOpenSave::_OnOk()
{
    PWSTR pszText = NULL;
    PWSTR *rgpszNames = NULL;
    UINT cNames = 0;
    IShellItem **rgpsi = NULL;
    UINT cItems = 0;
    IShellItemArray *psia = NULL;
    BOOL fClose = FALSE;

    if (FAILED(_GetEditText(&pszText)))
        return;
    StrTrimW(pszText, L" \t");

    /* Typing a name over the selection means the typed name is used */
    if (!*pszText || ((_fos & FOS_PICKFOLDERS) && _fNameFromFolder))
    {
        IShellItemArray *psiaSel = NULL;
        IShellItem *psi = NULL;
        SFGAOF sfgao = 0;

        if (SUCCEEDED(GetSelectedItems(&psiaSel)) && SUCCEEDED(psiaSel->GetItemAt(0, &psi)))
            GetItemAttributes(psi, SFGAO_FOLDER | SFGAO_STREAM, &sfgao);

        if (_fos & FOS_PICKFOLDERS)
        {
            /* Nothing typed picks the selected folder, or else the one being shown */
            if (!psi || !IsContainer(sfgao))
            {
                ItemDlg_Release(&psi);
                _GetCurrentFolderItem(&psi);
            }

            if (psi && _ValidateResult(psi, L""))
            {
                SHCreateShellItemArrayFromShellItem(psi, IID_PPV_ARGS(&psia));
                fClose = TRUE;
            }
        }
        else if (psi && IsContainer(sfgao))
        {
            PIDLIST_ABSOLUTE pidl;

            if (SUCCEEDED(SHGetIDListFromObject(psi, &pidl)))
            {
                _NavigateTo(pidl, TRUE);
                ILFree(pidl);
            }
        }

        ItemDlg_Release(&psi);
        ItemDlg_Release(&psiaSel);
        CoTaskMemFree(pszText);
        pszText = NULL;
        if (!fClose)
            return;
        goto Finish;
    }

    if (_ApplyWildcard(pszText))
    {
        CoTaskMemFree(pszText);
        return;
    }

    if (FAILED(_SplitNames(pszText, &rgpszNames, &cNames)) || !cNames)
    {
        CoTaskMemFree(pszText);
        return;
    }

    rgpsi = (IShellItem **)CoTaskMemAlloc(cNames * sizeof(*rgpsi));
    if (!rgpsi)
        goto Cleanup;

    for (UINT i = 0; i < cNames; i++)
    {
        BOOL fNavigated;
        IShellItem *psi;
        HRESULT hr;

        hr = _ProcessName(rgpszNames[i], &fNavigated, &psi);
        if (fNavigated)
            goto Cleanup;

        if (FAILED(hr))
        {
            if (!(_fos & FOS_NOVALIDATE))
            {
                _ShowError((_fos & FOS_FILEMUSTEXIST) && !_fSave ? IDS_ITEMDLG_NOTFOUND : IDS_ITEMDLG_INVALIDNAME, 0,
                           rgpszNames[i]);
            }
            goto Cleanup;
        }

        if (!_ValidateResult(psi, rgpszNames[i]))
        {
            psi->Release();
            goto Cleanup;
        }
        rgpsi[cItems++] = psi;
    }

    if (cItems == 1)
        SHCreateShellItemArrayFromShellItem(rgpsi[0], IID_PPV_ARGS(&psia));
    else if (cItems > 1)
    {
        PIDLIST_ABSOLUTE *rgpidl = (PIDLIST_ABSOLUTE *)CoTaskMemAlloc(cItems * sizeof(*rgpidl));

        if (rgpidl)
        {
            UINT cPidls = 0;

            for (UINT i = 0; i < cItems; i++)
            {
                if (SUCCEEDED(SHGetIDListFromObject(rgpsi[i], &rgpidl[cPidls])))
                    cPidls++;
            }
            SHCreateShellItemArrayFromIDLists(cPidls, (PCIDLIST_ABSOLUTE_ARRAY)rgpidl, &psia);
            for (UINT i = 0; i < cPidls; i++)
                ILFree(rgpidl[i]);
            CoTaskMemFree(rgpidl);
        }
    }
    fClose = (psia != NULL);

Finish:
    if (fClose)
    {
        /* OnFileOk can already ask for the result, and can still refuse it */
        _SelectionToResults(psia);
        if (_FireFileOk())
            _EndDialog(S_OK);
        else
            ItemDlg_Release(&_psiaResults);
    }

Cleanup:
    ItemDlg_Release(&psia);
    for (UINT i = 0; i < cItems; i++)
        rgpsi[i]->Release();
    CoTaskMemFree(rgpsi);
    for (UINT i = 0; i < cNames; i++)
        CoTaskMemFree(rgpszNames[i]);
    CoTaskMemFree(rgpszNames);
    CoTaskMemFree(pszText);
}

/* The name box follows what is selected in the view */
void
CFileOpenSave::_UpdateFileNameFromSelection()
{
    IShellItemArray *psia;
    DWORD cItems = 0;
    PWSTR pszText = NULL;
    size_t cchText = 0;
    UINT cNames = 0;
    BOOL fFolderOnly = FALSE;

    if (FAILED(GetSelectedItems(&psia)))
        return;
    psia->GetCount(&cItems);

    for (DWORD i = 0; i < cItems; i++)
    {
        IShellItem *psi;
        PWSTR pszName;
        SFGAOF sfgao;

        if (FAILED(psia->GetItemAt(i, &psi)))
            continue;

        GetItemAttributes(psi, SFGAO_FOLDER | SFGAO_STREAM | SFGAO_FILESYSTEM, &sfgao);
        if (IsContainer(sfgao) != !!(_fos & FOS_PICKFOLDERS))
        {
            if (IsContainer(sfgao) && cItems == 1)
                fFolderOnly = TRUE;
            psi->Release();
            continue;
        }

        if (SUCCEEDED(psi->GetDisplayName((sfgao & SFGAO_FILESYSTEM) ? SIGDN_PARENTRELATIVEPARSING :
                                          SIGDN_PARENTRELATIVEEDITING, &pszName)))
        {
            size_t cchName = wcslen(pszName);
            PWSTR pszNew = (PWSTR)CoTaskMemRealloc(pszText, (cchText + cchName + 4) * sizeof(WCHAR));

            if (pszNew)
            {
                pszText = pszNew;
                if (cchText)
                    pszText[cchText++] = L' ';
                pszText[cchText++] = L'"';
                CopyMemory(pszText + cchText, pszName, cchName * sizeof(WCHAR));
                cchText += cchName;
                pszText[cchText++] = L'"';
                pszText[cchText] = UNICODE_NULL;
                cNames++;
            }
            CoTaskMemFree(pszName);
        }
        psi->Release();

        if (_fSave)
            break;
    }
    psia->Release();

    /* The save button offers to open a folder selected in the view, as on Windows */
    if (_fSave && !_pszOkLabel)
    {
        HWND hwndView = NULL;
        HWND hwndFocus = GetFocus();
        BOOL fViewFocused = _psv && SUCCEEDED(_psv->GetWindow(&hwndView)) && hwndView &&
                            (hwndFocus == hwndView || IsChild(hwndView, hwndFocus));

        if (fFolderOnly && fViewFocused)
        {
            PWSTR pszOpen = ItemDlg_LoadString(IDS_ITEMDLG_OPEN);
            if (pszOpen)
            {
                SetWindowTextW(_hwndOk, pszOpen);
                CoTaskMemFree(pszOpen);
            }
        }
        else
        {
            _UpdateOkLabel();
        }
    }

    if (cNames == 1)
    {
        /* A single name goes in without quotes */
        MoveMemory(pszText, pszText + 1, (cchText - 2) * sizeof(WCHAR));
        pszText[cchText - 2] = UNICODE_NULL;
    }

    if (cNames)
    {
        _SetEditText(pszText);
        _fNameFromSelection = TRUE;
        _fNameFromFolder = FALSE;
    }
    CoTaskMemFree(pszText);
}

/* ICommDlgBrowser */

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::OnDefaultCommand(
    _In_ IShellView *ppshv)
{
    IShellItemArray *psia;
    IShellItem *psi = NULL;
    DWORD cItems = 0;
    SFGAOF sfgao = 0;

    UNREFERENCED_PARAMETER(ppshv);

    if (FAILED(GetSelectedItems(&psia)))
        return S_FALSE;

    psia->GetCount(&cItems);
    if (cItems == 1 && SUCCEEDED(psia->GetItemAt(0, &psi)))
    {
        GetItemAttributes(psi, SFGAO_FOLDER | SFGAO_STREAM | SFGAO_LINK, &sfgao);

        /* Shortcuts to folders are followed */
        if (sfgao & SFGAO_LINK)
        {
            IShellItem *psiTarget;

            if (SUCCEEDED(psi->BindToHandler(NULL, BHID_LinkTargetItem, IID_PPV_ARGS(&psiTarget))))
            {
                SFGAOF sfgaoTarget = 0;

                if (SUCCEEDED(GetItemAttributes(psiTarget, SFGAO_FOLDER | SFGAO_STREAM, &sfgaoTarget)) &&
                    IsContainer(sfgaoTarget) && !(_fos & FOS_NODEREFERENCELINKS))
                {
                    psi->Release();
                    psi = psiTarget;
                    sfgao = sfgaoTarget;
                }
                else
                {
                    psiTarget->Release();
                }
            }
        }

        if (IsContainer(sfgao))
        {
            PIDLIST_ABSOLUTE pidl;

            if (SUCCEEDED(SHGetIDListFromObject(psi, &pidl)))
            {
                _NavigateTo(pidl, TRUE);
                ILFree(pidl);
            }
            psi->Release();
            psia->Release();
            return S_OK;
        }
        psi->Release();
    }
    psia->Release();

    _UpdateFileNameFromSelection();
    _OnOk();
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::OnStateChange(
    _In_ IShellView *ppshv,
    _In_ ULONG uChange)
{
    UNREFERENCED_PARAMETER(ppshv);

    if (uChange == CDBOSC_SELCHANGE)
    {
        _UpdateFileNameFromSelection();
        _FireSelectionChange();
    }
    else if (uChange == CDBOSC_KILLFOCUS && _fSave)
    {
        _UpdateOkLabel();
    }
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::IncludeObject(
    _In_ IShellView *ppshv,
    _In_ PCUITEMID_CHILD pidl)
{
    SFGAOF sfgao = SFGAO_FOLDER | SFGAO_STREAM | SFGAO_LINK | SFGAO_FILESYSTEM;
    IFolderView *pfv;
    IShellFolder *psf = NULL;
    STRRET str;
    WCHAR szName[MAX_PATH];
    HRESULT hr = S_OK;

    /* A view can fill itself before the browser reports it, so ask the view for its folder */
    if (ppshv && SUCCEEDED(ppshv->QueryInterface(IID_PPV_ARGS(&pfv))))
    {
        pfv->GetFolder(IID_PPV_ARGS(&psf));
        pfv->Release();
    }
    if (!psf)
        return S_OK;

    if (FAILED(psf->GetAttributesOf(1, &pidl, &sfgao)))
        sfgao = 0;

    if (_pFilter)
    {
        IPersistFolder2 *ppf2;
        PIDLIST_ABSOLUTE pidlFolder = NULL, pidlFull = NULL;
        IShellItem *psi;

        if (SUCCEEDED(psf->QueryInterface(IID_PPV_ARGS(&ppf2))))
        {
            ppf2->GetCurFolder(&pidlFolder);
            ppf2->Release();
        }
        if (pidlFolder)
            pidlFull = ILCombine(pidlFolder, pidl);
        if (pidlFull && SUCCEEDED(SHCreateItemFromIDList(pidlFull, IID_PPV_ARGS(&psi))))
        {
            hr = _pFilter->IncludeItem(psi);
            psi->Release();
        }
        ILFree(pidlFull);
        ILFree(pidlFolder);
        if (hr != S_OK)
            goto Done;
    }

    szName[0] = UNICODE_NULL;
    if (SUCCEEDED(psf->GetDisplayNameOf(pidl, SHGDN_INFOLDER | SHGDN_FORPARSING, &str)))
        StrRetToBufW(&str, pidl, szName, _countof(szName));

    if (_pszSearch)
    {
        WCHAR szDisplay[MAX_PATH];

        szDisplay[0] = UNICODE_NULL;
        if (SUCCEEDED(psf->GetDisplayNameOf(pidl, SHGDN_INFOLDER, &str)))
            StrRetToBufW(&str, pidl, szDisplay, _countof(szDisplay));
        if (!StrStrIW(szDisplay, _pszSearch) && !StrStrIW(szName, _pszSearch))
        {
            hr = S_FALSE;
            goto Done;
        }
    }

    if (IsContainer(sfgao))
        hr = S_OK;
    else if (_fos & FOS_PICKFOLDERS)
        hr = S_FALSE;
    else if (sfgao & SFGAO_LINK)
        hr = S_OK;
    else
        hr = _MatchesFilter(szName) ? S_OK : S_FALSE;

Done:
    psf->Release();
    return (hr == S_OK) ? S_OK : S_FALSE;
}

/* ICommDlgBrowser2 */

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::Notify(
    _In_ IShellView *ppshv,
    _In_ DWORD dwNotifyType)
{
    UNREFERENCED_PARAMETER(ppshv);
    UNREFERENCED_PARAMETER(dwNotifyType);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::GetDefaultMenuText(
    _In_ IShellView *ppshv,
    _Out_writes_(cchMax) LPWSTR pszText,
    _In_ int cchMax)
{
    UNREFERENCED_PARAMETER(ppshv);
    UNREFERENCED_PARAMETER(pszText);
    UNREFERENCED_PARAMETER(cchMax);
    return S_FALSE;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::GetViewFlags(
    _Out_ DWORD *pdwFlags)
{
    if (!pdwFlags)
        return E_POINTER;

    *pdwFlags = (_fos & FOS_FORCESHOWHIDDEN) ? CDB2GVF_SHOWALLFILES : 0;
    return S_OK;
}

/* ICommDlgBrowser3 */

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::OnColumnClicked(
    _In_ IShellView *ppshv,
    _In_ int iColumn)
{
    UNREFERENCED_PARAMETER(ppshv);
    UNREFERENCED_PARAMETER(iColumn);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::GetCurrentFilter(
    _Out_writes_(cchFileSpec) LPWSTR pszFileSpec,
    _In_ int cchFileSpec)
{
    PCWSTR pszSpec = _GetCurrentSpec();

    if (!pszFileSpec || cchFileSpec <= 0)
        return E_INVALIDARG;
    return StringCchCopyW(pszFileSpec, cchFileSpec, pszSpec ? pszSpec : L"*.*");
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::OnPreviewCreated(
    _In_ IShellView *ppshv)
{
    UNREFERENCED_PARAMETER(ppshv);
    return S_OK;
}
