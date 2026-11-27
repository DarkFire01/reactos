/*
 * PROJECT:     ReactOS Common Dialogs
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     GetOpenFileName and GetSaveFileName on top of the common item dialog
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"
#include "itemdlg.h"
#include <strsafe.h>

WINE_DEFAULT_DEBUG_CHANNEL(commdlg);

#ifndef OFN_FORCESHOWHIDDEN
#define OFN_FORCESHOWHIDDEN     0x10000000
#endif

#define OPENDROPDOWN_ID         0x7F00
#define OPENDROPDOWN_OPEN       1
#define OPENDROPDOWN_READONLY   2

static const WCHAR s_szFirstDirKey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\ComDlg32\\FirstFolder";

static
FILEOPENDIALOGOPTIONS
WINAPI
OptionsFromFlags(
    _In_ DWORD dwFlags)
{
    static const struct
    {
        DWORD dwOfn;
        FILEOPENDIALOGOPTIONS fos;
    } rgMap[] =
    {
        { OFN_ALLOWMULTISELECT,   FOS_ALLOWMULTISELECT },
        { OFN_FILEMUSTEXIST,      FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST },
        { OFN_PATHMUSTEXIST,      FOS_PATHMUSTEXIST },
        { OFN_OVERWRITEPROMPT,    FOS_OVERWRITEPROMPT },
        { OFN_CREATEPROMPT,       FOS_CREATEPROMPT },
        { OFN_NOVALIDATE,         FOS_NOVALIDATE },
        { OFN_NOREADONLYRETURN,   FOS_NOREADONLYRETURN },
        { OFN_NOTESTFILECREATE,   FOS_NOTESTFILECREATE },
        { OFN_NODEREFERENCELINKS, FOS_NODEREFERENCELINKS },
        { OFN_SHAREAWARE,         FOS_SHAREAWARE },
        { OFN_DONTADDTORECENT,    FOS_DONTADDTORECENT },
        { OFN_FORCESHOWHIDDEN,    FOS_FORCESHOWHIDDEN },
    };
    FILEOPENDIALOGOPTIONS fos = FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR;

    for (UINT i = 0; i < _countof(rgMap); i++)
    {
        if (dwFlags & rgMap[i].dwOfn)
            fos |= rgMap[i].fos;
    }
    return fos;
}

/* Builds the type list from the double null terminated filter strings */
static
HRESULT
WINAPI
SetTypesFromFilter(
    _In_ IFileDialog *pfd,
    _In_opt_ PCWSTR pszFilter,
    _In_opt_ PCWSTR pszCustom,
    _In_ DWORD nFilterIndex,
    _Out_ BOOL *pfHasCustom)
{
    COMDLG_FILTERSPEC rgSpec[256];
    UINT cSpec = 0;
    HRESULT hr = S_OK;

    *pfHasCustom = FALSE;

    if (pszCustom && *pszCustom && pszCustom[wcslen(pszCustom) + 1])
    {
        rgSpec[cSpec].pszName = pszCustom;
        rgSpec[cSpec].pszSpec = pszCustom + wcslen(pszCustom) + 1;
        cSpec++;
        *pfHasCustom = TRUE;
    }

    for (PCWSTR psz = pszFilter; psz && *psz && cSpec < _countof(rgSpec);)
    {
        PCWSTR pszSpec = psz + wcslen(psz) + 1;

        if (!*pszSpec)
            break;
        rgSpec[cSpec].pszName = psz;
        rgSpec[cSpec].pszSpec = pszSpec;
        cSpec++;
        psz = pszSpec + wcslen(pszSpec) + 1;
    }

    if (cSpec)
    {
        hr = pfd->SetFileTypes(cSpec, rgSpec);
        if (SUCCEEDED(hr))
        {
            /* Index 0 is the custom filter, the others count from one */
            UINT iType = *pfHasCustom ? nFilterIndex + 1 : max(nFilterIndex, 1UL);
            pfd->SetFileTypeIndex(min(iType, cSpec));
        }
    }
    return hr;
}

static
void
WINAPI
SetInitialLocation(
    _In_ CFileOpenSave *pfos,
    _In_ LPOPENFILENAMEW ofn)
{
    WCHAR szFile[MAX_PATH * 2];
    WCHAR szDir[MAX_PATH];
    BOOL fDirFromFile = FALSE;
    IShellItem *psi;

    szFile[0] = UNICODE_NULL;
    if (ofn->lpstrFile && *ofn->lpstrFile)
        StringCchCopyW(szFile, _countof(szFile), ofn->lpstrFile);

    /* A path in the initial file name is where the dialog starts */
    if (szFile[0] && !wcspbrk(szFile, L"*?"))
    {
        PWSTR pszName = PathFindFileNameW(szFile);

        if (pszName != szFile)
        {
            StringCchCopyNW(szDir, _countof(szDir), szFile, pszName - szFile);
            if (PathIsDirectoryW(szDir) &&
                SUCCEEDED(SHCreateItemFromParsingName(szDir, NULL, IID_PPV_ARGS(&psi))))
            {
                pfos->SetFolder(psi);
                psi->Release();
                fDirFromFile = TRUE;
            }
        }
        pfos->SetFileName(pszName);
    }
    else if (szFile[0])
    {
        pfos->SetFileName(szFile);
    }

    if (fDirFromFile || !ofn->lpstrInitialDir || !*ofn->lpstrInitialDir)
        return;

    /* The first initial folder an application passes is later replaced by the last one used */
    {
        WCHAR szFirst[MAX_PATH];
        DWORD cb = sizeof(szFirst), dwType;
        PCWSTR pszName = pfos->GetPersistName();

        if (SHGetValueW(HKEY_CURRENT_USER, s_szFirstDirKey, pszName, &dwType, szFirst, &cb) != ERROR_SUCCESS)
        {
            SHSetValueW(HKEY_CURRENT_USER, s_szFirstDirKey, pszName, REG_SZ, ofn->lpstrInitialDir,
                        (DWORD)((wcslen(ofn->lpstrInitialDir) + 1) * sizeof(WCHAR)));
        }
        else if (dwType == REG_SZ && !_wcsicmp(szFirst, ofn->lpstrInitialDir) && pfos->HasLastVisitedFolder())
        {
            return;
        }
    }

    if (GetFullPathNameW(ofn->lpstrInitialDir, _countof(szDir), szDir, NULL) &&
        SUCCEEDED(SHCreateItemFromParsingName(szDir, NULL, IID_PPV_ARGS(&psi))))
    {
        pfos->SetFolder(psi);
        psi->Release();
    }
}

/* Writes the chosen names back the way OPENFILENAME describes them */
static
BOOL
WINAPI
StoreResults(
    _In_ IShellItemArray *psia,
    _Inout_ LPOPENFILENAMEW ofn)
{
    DWORD cItems = 0;
    PWSTR *rgpszPath;
    size_t cchNeeded, cchDir;
    BOOL fRet = FALSE;

    psia->GetCount(&cItems);
    if (!cItems)
        return FALSE;

    rgpszPath = (PWSTR *)CoTaskMemAlloc(cItems * sizeof(*rgpszPath));
    if (!rgpszPath)
        return FALSE;
    ZeroMemory(rgpszPath, cItems * sizeof(*rgpszPath));

    for (DWORD i = 0; i < cItems; i++)
    {
        IShellItem *psi;

        if (SUCCEEDED(psia->GetItemAt(i, &psi)))
        {
            psi->GetDisplayName(SIGDN_FILESYSPATH, &rgpszPath[i]);
            psi->Release();
        }
        if (!rgpszPath[i])
            goto Cleanup;
    }

    if (cItems == 1)
    {
        PWSTR pszName = PathFindFileNameW(rgpszPath[0]);
        PWSTR pszExt = PathFindExtensionW(rgpszPath[0]);

        cchNeeded = wcslen(rgpszPath[0]) + ((ofn->Flags & OFN_ALLOWMULTISELECT) ? 2 : 1);
        if (cchNeeded > ofn->nMaxFile)
        {
            if (ofn->lpstrFile && ofn->nMaxFile >= 2)
                *(WORD *)ofn->lpstrFile = (WORD)min(cchNeeded, 0xFFFF);
            COMDLG32_SetCommDlgExtendedError(FNERR_BUFFERTOOSMALL);
            goto Cleanup;
        }

        ZeroMemory(ofn->lpstrFile, cchNeeded * sizeof(WCHAR));
        StringCchCopyW(ofn->lpstrFile, ofn->nMaxFile, rgpszPath[0]);
        ofn->nFileOffset = (WORD)(pszName - rgpszPath[0]);
        ofn->nFileExtension = (WORD)(*pszExt ? pszExt + 1 - rgpszPath[0] : 0);

        if (ofn->lpstrFileTitle && ofn->nMaxFileTitle)
            StringCchCopyW(ofn->lpstrFileTitle, ofn->nMaxFileTitle, pszName);

        if (ofn->lpstrDefExt && *pszExt && _wcsicmp(pszExt + 1, ofn->lpstrDefExt))
            ofn->Flags |= OFN_EXTENSIONDIFFERENT;
        else
            ofn->Flags &= ~OFN_EXTENSIONDIFFERENT;
    }
    else
    {
        /* Several names: the folder, then each name, all null separated */
        PWSTR pszOut;

        cchDir = PathFindFileNameW(rgpszPath[0]) - rgpszPath[0];
        if (cchDir > 3)
            cchDir--;
        cchNeeded = cchDir + 2;
        for (DWORD i = 0; i < cItems; i++)
            cchNeeded += wcslen(PathFindFileNameW(rgpszPath[i])) + 1;

        if (cchNeeded > ofn->nMaxFile)
        {
            if (ofn->lpstrFile && ofn->nMaxFile >= 2)
                *(WORD *)ofn->lpstrFile = (WORD)min(cchNeeded, 0xFFFF);
            COMDLG32_SetCommDlgExtendedError(FNERR_BUFFERTOOSMALL);
            goto Cleanup;
        }

        pszOut = ofn->lpstrFile;
        CopyMemory(pszOut, rgpszPath[0], cchDir * sizeof(WCHAR));
        pszOut[cchDir] = UNICODE_NULL;
        pszOut += cchDir + 1;
        ofn->nFileOffset = (WORD)(cchDir + 1);
        ofn->nFileExtension = 0;

        for (DWORD i = 0; i < cItems; i++)
        {
            PCWSTR pszName = PathFindFileNameW(rgpszPath[i]);
            size_t cch = wcslen(pszName) + 1;

            CopyMemory(pszOut, pszName, cch * sizeof(WCHAR));
            pszOut += cch;
        }
        *pszOut = UNICODE_NULL;
    }

    if (!(ofn->Flags & OFN_NOCHANGEDIR))
    {
        WCHAR szDir[MAX_PATH];

        StringCchCopyW(szDir, _countof(szDir), rgpszPath[0]);
        PathRemoveFileSpecW(szDir);
        SetCurrentDirectoryW(szDir);
    }

    if (!(ofn->Flags & OFN_DONTADDTORECENT))
    {
        for (DWORD i = 0; i < cItems; i++)
            SHAddToRecentDocs(SHARD_PATHW, rgpszPath[i]);
    }
    fRet = TRUE;

Cleanup:
    for (DWORD i = 0; i < cItems; i++)
        CoTaskMemFree(rgpszPath[i]);
    CoTaskMemFree(rgpszPath);
    return fRet;
}

/*
 * Runs an Explorer style GetOpenFileName or GetSaveFileName without hooks or templates.
 * *pfHandled is FALSE when the item dialog could not be brought up at all.
 */
static
BOOL
WINAPI
ShowItemDialogW(
    _Inout_ LPOPENFILENAMEW ofn,
    _In_ BOOL fSave,
    _Out_ BOOL *pfHandled)
{
    CFileOpenSave *pfos;
    IShellItemArray *psia = NULL;
    BOOL fHasCustom = FALSE, fRet = FALSE;
    DWORD dwChoice;
    HRESULT hr, hrInit;

    *pfHandled = FALSE;
    COMDLG32_SetCommDlgExtendedError(0);

    hrInit = OleInitialize(NULL);
    if (hrInit == RPC_E_CHANGED_MODE)
        return FALSE;

    if (FAILED(CreateFileOpenSave(fSave, &pfos)))
    {
        if (SUCCEEDED(hrInit))
            OleUninitialize();
        return FALSE;
    }

    pfos->SetOptions(OptionsFromFlags(ofn->Flags));
    SetTypesFromFilter(static_cast<IFileOpenDialog *>(pfos), ofn->lpstrFilter, ofn->lpstrCustomFilter, ofn->nFilterIndex, &fHasCustom);
    if (ofn->lpstrTitle)
        pfos->SetTitle(ofn->lpstrTitle);
    if (ofn->lpstrDefExt)
        pfos->SetDefaultExtension(ofn->lpstrDefExt);
    SetInitialLocation(pfos, ofn);
    if (!ofn->lpstrInitialDir)
        pfos->UseWorkingDirectory();

    /* Opening read-only is offered on the Open button */
    if (!fSave && !(ofn->Flags & OFN_HIDEREADONLY))
    {
        PWSTR pszOpen = ItemDlg_LoadString(IDS_ITEMDLG_OPEN);
        PWSTR pszReadOnly = ItemDlg_LoadString(IDS_ITEMDLG_OPENREADONLY);

        if (SUCCEEDED(pfos->EnableOpenDropDown(OPENDROPDOWN_ID)))
        {
            pfos->AddControlItem(OPENDROPDOWN_ID, OPENDROPDOWN_OPEN, pszOpen ? pszOpen : L"");
            pfos->AddControlItem(OPENDROPDOWN_ID, OPENDROPDOWN_READONLY, pszReadOnly ? pszReadOnly : L"");
        }
        CoTaskMemFree(pszOpen);
        CoTaskMemFree(pszReadOnly);
    }

    hr = pfos->Show(ofn->hwndOwner);
    if (hr == REGDB_E_CLASSNOTREG || hr == CLASS_E_CLASSNOTAVAILABLE)
        goto Done;

    *pfHandled = TRUE;
    if (SUCCEEDED(hr) && SUCCEEDED(pfos->GetResults(&psia)))
    {
        fRet = StoreResults(psia, ofn);
        psia->Release();

        if (fRet)
        {
            UINT iType = pfos->GetChosenTypeIndex();

            if (iType)
                ofn->nFilterIndex = fHasCustom ? iType - 1 : iType;

            if (!fSave && !(ofn->Flags & OFN_HIDEREADONLY))
            {
                if (pfos->GetOpenDropDownChoice(&dwChoice) && dwChoice == OPENDROPDOWN_READONLY)
                    ofn->Flags |= OFN_READONLY;
                else
                    ofn->Flags &= ~OFN_READONLY;
            }
        }
    }
    else if (FAILED(hr) && hr != HRESULT_FROM_WIN32(ERROR_CANCELLED))
    {
        COMDLG32_SetCommDlgExtendedError(CDERR_INITIALIZATION);
    }

Done:
    pfos->Release();
    if (SUCCEEDED(hrInit))
        OleUninitialize();
    return fRet;
}

static
PWSTR
WINAPI
DupAnsiMulti(
    _In_opt_ PCSTR psz)
{
    PCSTR pszEnd;
    int cch;
    PWSTR pszW;

    if (!psz)
        return NULL;

    /* Filters end with two nulls */
    for (pszEnd = psz; *pszEnd; pszEnd += strlen(pszEnd) + 1);
    cch = MultiByteToWideChar(CP_ACP, 0, psz, (int)(pszEnd - psz) + 1, NULL, 0);
    pszW = (PWSTR)CoTaskMemAlloc((cch + 1) * sizeof(WCHAR));
    if (pszW)
    {
        MultiByteToWideChar(CP_ACP, 0, psz, (int)(pszEnd - psz) + 1, pszW, cch);
        pszW[cch] = UNICODE_NULL;
    }
    return pszW;
}

static
PWSTR
WINAPI
DupAnsi(
    _In_opt_ PCSTR psz)
{
    int cch;
    PWSTR pszW;

    if (!psz)
        return NULL;

    cch = MultiByteToWideChar(CP_ACP, 0, psz, -1, NULL, 0);
    pszW = (PWSTR)CoTaskMemAlloc(cch * sizeof(WCHAR));
    if (pszW)
        MultiByteToWideChar(CP_ACP, 0, psz, -1, pszW, cch);
    return pszW;
}

static
BOOL
WINAPI
ShowItemDialogA(
    _Inout_ LPOPENFILENAMEA ofnA,
    _In_ BOOL fSave,
    _Out_ BOOL *pfHandled)
{
    OPENFILENAMEW ofnW;
    PWSTR pszFilter, pszCustom = NULL, pszTitle, pszDefExt, pszInitialDir, pszFile, pszFileTitle = NULL;
    DWORD cchFile = max(ofnA->nMaxFile, (DWORD)MAX_PATH) * 2;
    BOOL fRet;

    ZeroMemory(&ofnW, sizeof(ofnW));
    ofnW.lStructSize = sizeof(ofnW);
    ofnW.hwndOwner = ofnA->hwndOwner;
    ofnW.Flags = ofnA->Flags;
    ofnW.nFilterIndex = ofnA->nFilterIndex;

    pszFilter = DupAnsiMulti(ofnA->lpstrFilter);
    if (ofnA->lpstrCustomFilter && *ofnA->lpstrCustomFilter)
        pszCustom = DupAnsiMulti(ofnA->lpstrCustomFilter);
    pszTitle = DupAnsi(ofnA->lpstrTitle);
    pszDefExt = DupAnsi(ofnA->lpstrDefExt);
    pszInitialDir = DupAnsi(ofnA->lpstrInitialDir);

    pszFile = (PWSTR)CoTaskMemAlloc(cchFile * sizeof(WCHAR));
    if (!pszFile)
    {
        fRet = FALSE;
        *pfHandled = FALSE;
        goto Cleanup;
    }
    ZeroMemory(pszFile, cchFile * sizeof(WCHAR));
    if (ofnA->lpstrFile)
        MultiByteToWideChar(CP_ACP, 0, ofnA->lpstrFile, -1, pszFile, cchFile - 1);

    if (ofnA->lpstrFileTitle && ofnA->nMaxFileTitle)
    {
        pszFileTitle = (PWSTR)CoTaskMemAlloc(ofnA->nMaxFileTitle * sizeof(WCHAR));
        if (pszFileTitle)
            pszFileTitle[0] = UNICODE_NULL;
    }

    ofnW.lpstrFilter = pszFilter;
    ofnW.lpstrCustomFilter = pszCustom;
    ofnW.nMaxCustFilter = pszCustom ? ofnA->nMaxCustFilter : 0;
    ofnW.lpstrTitle = pszTitle;
    ofnW.lpstrDefExt = pszDefExt;
    ofnW.lpstrInitialDir = pszInitialDir;
    ofnW.lpstrFile = pszFile;
    ofnW.nMaxFile = cchFile;
    ofnW.lpstrFileTitle = pszFileTitle;
    ofnW.nMaxFileTitle = pszFileTitle ? ofnA->nMaxFileTitle : 0;

    fRet = ShowItemDialogW(&ofnW, fSave, pfHandled);
    if (fRet)
    {
        /* Convert each null separated part, keeping the offsets in ANSI characters */
        PCWSTR pszIn = pszFile;
        PSTR pszOut = ofnA->lpstrFile;
        DWORD cchLeft = ofnA->nMaxFile;
        BOOL fMulti = (ofnW.nFileOffset > 0 && pszFile[ofnW.nFileOffset - 1] == UNICODE_NULL);

        if (!fMulti)
        {
            int cch = WideCharToMultiByte(CP_ACP, 0, pszFile, -1, NULL, 0, NULL, NULL);

            if ((DWORD)cch + ((ofnA->Flags & OFN_ALLOWMULTISELECT) ? 1 : 0) > ofnA->nMaxFile)
            {
                if (ofnA->lpstrFile && ofnA->nMaxFile >= 2)
                    *(WORD *)ofnA->lpstrFile = (WORD)cch;
                COMDLG32_SetCommDlgExtendedError(FNERR_BUFFERTOOSMALL);
                fRet = FALSE;
            }
            else
            {
                WideCharToMultiByte(CP_ACP, 0, pszFile, -1, pszOut, cchLeft, NULL, NULL);
                if (ofnA->Flags & OFN_ALLOWMULTISELECT)
                    pszOut[cch] = '\0';
                ofnA->nFileOffset = (WORD)WideCharToMultiByte(CP_ACP, 0, pszFile, ofnW.nFileOffset, NULL, 0, NULL, NULL);
                ofnA->nFileExtension = ofnW.nFileExtension ?
                    (WORD)WideCharToMultiByte(CP_ACP, 0, pszFile, ofnW.nFileExtension, NULL, 0, NULL, NULL) : 0;
            }
        }
        else
        {
            ofnA->nFileOffset = 0;
            ofnA->nFileExtension = 0;
            while (*pszIn && fRet)
            {
                int cch = WideCharToMultiByte(CP_ACP, 0, pszIn, -1, NULL, 0, NULL, NULL);

                if ((DWORD)cch + 1 > cchLeft)
                {
                    COMDLG32_SetCommDlgExtendedError(FNERR_BUFFERTOOSMALL);
                    fRet = FALSE;
                    break;
                }

                WideCharToMultiByte(CP_ACP, 0, pszIn, -1, pszOut, cchLeft, NULL, NULL);
                if (!ofnA->nFileOffset)
                    ofnA->nFileOffset = (WORD)cch;
                pszOut += cch;
                cchLeft -= cch;
                pszIn += wcslen(pszIn) + 1;
            }
            if (fRet)
                *pszOut = '\0';
        }

        if (fRet && pszFileTitle)
            WideCharToMultiByte(CP_ACP, 0, pszFileTitle, -1, ofnA->lpstrFileTitle, ofnA->nMaxFileTitle, NULL, NULL);

        ofnA->Flags = ofnW.Flags;
        ofnA->nFilterIndex = ofnW.nFilterIndex;
    }

Cleanup:
    CoTaskMemFree(pszFilter);
    CoTaskMemFree(pszCustom);
    CoTaskMemFree(pszTitle);
    CoTaskMemFree(pszDefExt);
    CoTaskMemFree(pszInitialDir);
    CoTaskMemFree(pszFile);
    CoTaskMemFree(pszFileTitle);
    return fRet;
}

EXTERN_C
BOOL
WINAPI
ItemDlg_GetFileName(
    _Inout_ PVOID pofn,
    _In_ BOOL fSave,
    _In_ BOOL fUnicode,
    _Out_ BOOL *pfHandled)
{
    if (fUnicode)
        return ShowItemDialogW((LPOPENFILENAMEW)pofn, fSave, pfHandled);
    return ShowItemDialogA((LPOPENFILENAMEA)pofn, fSave, pfHandled);
}
