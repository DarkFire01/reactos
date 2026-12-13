/*
 * PROJECT:     shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Destination list exports used by explorer
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"
#include "CAutomaticDestinationList.h"
#include "CDestinationList.h"

WINE_DEFAULT_DEBUG_CHANNEL(shell);

/* ClearDestinationsForAllApps flags that touch each list type */
#define CLEARDEST_AUTOMATIC_MASK    0x003
#define CLEARDEST_CUSTOM_MASK       0x700

/* Returned when any single list could not be deleted */
#define CLEARDEST_E_PARTIAL         ((HRESULT)0x80041005L)

/* MakeDestinationItem flags */
#define MAKEDEST_SKIP_HANDLER       0x8

/* Returned for items that a jump list cannot hold */
#define MAKEDEST_E_NOT_LISTABLE     ((HRESULT)0x80041004L)

static const PCWSTR c_rgszExplorerAppIDs[] =
{
    L"Microsoft.Windows.Explorer_RecentFiles",
    L"Microsoft.Windows.Explorer",
};

/* Items in a jump list must be linkable and enumerable */
static
HRESULT
DestinationItemListable(
    _In_ IShellItem *psi)
{
    SFGAOF sfgao = 0;
    HRESULT hr;

    hr = psi->GetAttributes(SFGAO_CANLINK | SFGAO_NONENUMERATED, &sfgao);
    if (FAILED(hr))
        return hr;

    if ((sfgao & (SFGAO_CANLINK | SFGAO_NONENUMERATED)) != SFGAO_CANLINK)
        return MAKEDEST_E_NOT_LISTABLE;
    return S_OK;
}

/* Finds the application ID without looking at the item's handler */
static
HRESULT
DestinationItemAppID(
    _In_opt_ IApplicationResolver *par,
    _In_opt_ PCWSTR pszAppID,
    _In_ DWORD dwProcessId,
    _Outptr_opt_ PWSTR *ppszAppID)
{
    CComPtr<IApplicationResolver> parCreated;
    PWSTR pszResolved = NULL;
    HRESULT hr;

    if (pszAppID)
        return ppszAppID ? SHStrDupW(pszAppID, ppszAppID) : S_OK;

    if (!par)
    {
        hr = CoCreateInstance(CLSID_StartMenuCacheAndAppResolver, NULL, CLSCTX_INPROC_SERVER,
                              IID_PPV_ARG(IApplicationResolver, &parCreated));
        if (FAILED(hr))
            return hr;
        par = parCreated;
    }

    hr = par->GetAppIDForProcess(dwProcessId, &pszResolved, NULL, NULL, NULL);
    if (FAILED(hr))
        return hr;

    if (ppszAppID)
        *ppszAppID = pszResolved;
    else
        CoTaskMemFree(pszResolved);
    return S_OK;
}

/*************************************************************************
 * MakeDestinationItem [SHELL32.894]
 *
 * Explorer's own lists accept any item. Everything else must open with the
 * application unless the caller asks to skip the handler check.
 */
EXTERN_C
HRESULT
WINAPI
ShellMakeDestinationItem(
    _In_ IShellItem *psi,
    _In_opt_ IApplicationResolver *par,
    _In_opt_ PCWSTR pszAppID,
    _In_ DWORD dwProcessId,
    _In_opt_ PCWSTR pszAppPath,
    _In_ INT iFlags,
    _Outptr_opt_ PWSTR *ppszAppID)
{
    PWSTR pszDestAppID = NULL;
    SIZE_T i;
    HRESULT hr;

    if (ppszAppID)
        *ppszAppID = NULL;

    if (pszAppID)
    {
        for (i = 0; i < _countof(c_rgszExplorerAppIDs); i++)
        {
            if (!lstrcmpiW(pszAppID, c_rgszExplorerAppIDs[i]))
                return S_OK;
        }
    }

    if (iFlags & MAKEDEST_SKIP_HANDLER)
        return DestinationItemAppID(par, pszAppID, dwProcessId, ppszAppID);

    hr = MakeDestinationItemForApp(psi, par, pszAppID, dwProcessId, pszAppPath, &pszDestAppID);
    if (SUCCEEDED(hr))
        hr = DestinationItemListable(psi);

    if (SUCCEEDED(hr) && ppszAppID)
        *ppszAppID = pszDestAppID;
    else
        CoTaskMemFree(pszDestAppID);
    return hr;
}

static
HRESULT
ClearDestinationsOfType(
    _In_ UINT uType,
    _In_ UINT uFlags,
    _Inout_ BOOL *pbAllDeleted)
{
    WCHAR szFolder[MAX_PATH];
    WCHAR szPattern[MAX_PATH];
    WCHAR szList[MAX_PATH];
    WIN32_FIND_DATAW FindData;
    HANDLE hFind;
    HRESULT hr;

    hr = GetDestinationsPath(uType, szFolder);
    if (FAILED(hr))
        return hr;

    hr = StringCchPrintfW(szPattern, _countof(szPattern), L"%s\\*.%s", szFolder,
                          (uType == DESTINATIONS_CUSTOM) ? L"customDestinations-ms"
                                                         : L"automaticDestinations-ms");
    if (FAILED(hr))
        return hr;

    hFind = FindFirstFileW(szPattern, &FindData);
    if (hFind == INVALID_HANDLE_VALUE)
        return hr;

    do
    {
        if (FindData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;

        hr = PathCombineW(szList, szFolder, FindData.cFileName) ? S_OK : E_FAIL;
        if (SUCCEEDED(hr))
        {
            if (uType == DESTINATIONS_CUSTOM)
                hr = CDestinationList::s_DeleteList(NULL, szList, uFlags);
            else
                hr = CAutomaticDestinationList::s_DeleteList(szList, NULL, NULL, uFlags);
        }

        if (FAILED(hr))
            *pbAllDeleted = FALSE;
    } while (FindNextFileW(hFind, &FindData));

    FindClose(hFind);
    return hr;
}

/*************************************************************************
 * ClearDestinationsForAllApps [SHELL32.896]
 */
EXTERN_C
HRESULT
WINAPI
ClearDestinationsForAllApps(
    _In_ UINT uFlags)
{
    HRESULT hr = E_INVALIDARG;
    BOOL bAllDeleted = TRUE;

    if (uFlags & CLEARDEST_AUTOMATIC_MASK)
    {
        hr = ClearDestinationsOfType(DESTINATIONS_AUTOMATIC, uFlags, &bAllDeleted);
        if (FAILED(hr))
            bAllDeleted = FALSE;
    }

    if (uFlags & CLEARDEST_CUSTOM_MASK)
    {
        hr = ClearDestinationsOfType(DESTINATIONS_CUSTOM, uFlags, &bAllDeleted);
        if (FAILED(hr))
            bAllDeleted = FALSE;
    }

    return bAllDeleted ? hr : CLEARDEST_E_PARTIAL;
}
