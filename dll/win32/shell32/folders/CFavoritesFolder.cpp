/*
 * PROJECT:     ReactOS shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Favorites root of the navigation pane, showing the user's Links folder
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <precomp.h>

WINE_DEFAULT_DEBUG_CHANNEL(shell);

CFavoritesFolder::CFavoritesFolder()
    : m_pidlRoot(NULL)
{
}

CFavoritesFolder::~CFavoritesFolder()
{
    if (m_pidlRoot)
        ILFree(m_pidlRoot);
}

HRESULT WINAPI
CFavoritesFolder::ParseDisplayName(
    _In_opt_ HWND hwndOwner,
    _In_opt_ LPBC pbc,
    _In_ LPOLESTR lpszDisplayName,
    _Out_opt_ ULONG *pchEaten,
    _Outptr_ PIDLIST_RELATIVE *ppidl,
    _Inout_opt_ ULONG *pdwAttributes)
{
    if (!m_psfLinks)
        return E_FAIL;

    return m_psfLinks->ParseDisplayName(hwndOwner, pbc, lpszDisplayName, pchEaten, ppidl, pdwAttributes);
}

HRESULT WINAPI
CFavoritesFolder::EnumObjects(
    _In_opt_ HWND hwndOwner,
    _In_ DWORD dwFlags,
    _Outptr_ LPENUMIDLIST *ppEnumIDList)
{
    if (!m_psfLinks)
    {
        if (!ppEnumIDList)
            return E_POINTER;

        /* Without a Links folder there is nothing to list */
        *ppEnumIDList = NULL;
        return S_FALSE;
    }

    return m_psfLinks->EnumObjects(hwndOwner, dwFlags, ppEnumIDList);
}

HRESULT WINAPI
CFavoritesFolder::BindToObject(
    _In_ PCUIDLIST_RELATIVE pidl,
    _In_opt_ LPBC pbcReserved,
    _In_ REFIID riid,
    _Outptr_ LPVOID *ppvOut)
{
    if (!m_psfLinks)
        return E_FAIL;

    return m_psfLinks->BindToObject(pidl, pbcReserved, riid, ppvOut);
}

HRESULT WINAPI
CFavoritesFolder::BindToStorage(
    _In_ PCUIDLIST_RELATIVE pidl,
    _In_opt_ LPBC pbcReserved,
    _In_ REFIID riid,
    _Outptr_ LPVOID *ppvOut)
{
    if (!m_psfLinks)
        return E_FAIL;

    return m_psfLinks->BindToStorage(pidl, pbcReserved, riid, ppvOut);
}

HRESULT WINAPI
CFavoritesFolder::CompareIDs(
    _In_ LPARAM lParam,
    _In_ PCUIDLIST_RELATIVE pidl1,
    _In_ PCUIDLIST_RELATIVE pidl2)
{
    if (!m_psfLinks)
        return E_FAIL;

    return m_psfLinks->CompareIDs(lParam, pidl1, pidl2);
}

HRESULT WINAPI
CFavoritesFolder::CreateViewObject(
    _In_opt_ HWND hwndOwner,
    _In_ REFIID riid,
    _Outptr_ LPVOID *ppvOut)
{
    if (!m_psfLinks)
        return E_FAIL;

    return m_psfLinks->CreateViewObject(hwndOwner, riid, ppvOut);
}

HRESULT WINAPI
CFavoritesFolder::GetAttributesOf(
    _In_ UINT cidl,
    _In_reads_opt_(cidl) PCUITEMID_CHILD_ARRAY apidl,
    _Inout_ DWORD *rgfInOut)
{
    /* What the folder itself is registered as; its items are plain links */
    static const DWORD dwFolderAttributes = SFGAO_HASSUBFOLDER | SFGAO_FOLDER | SFGAO_STORAGEANCESTOR | SFGAO_DROPTARGET;

    if (cidl)
    {
        if (!m_psfLinks)
            return E_FAIL;
        return m_psfLinks->GetAttributesOf(cidl, apidl, rgfInOut);
    }

    if (!rgfInOut)
        return E_INVALIDARG;

    if (!*rgfInOut)
        *rgfInOut = ~0;
    *rgfInOut &= dwFolderAttributes;
    return S_OK;
}

HRESULT WINAPI
CFavoritesFolder::GetUIObjectOf(
    _In_opt_ HWND hwndOwner,
    _In_ UINT cidl,
    _In_reads_opt_(cidl) PCUITEMID_CHILD_ARRAY apidl,
    _In_ REFIID riid,
    _Inout_opt_ UINT *prgfInOut,
    _Outptr_ LPVOID *ppvOut)
{
    if (!m_psfLinks)
        return E_FAIL;

    return m_psfLinks->GetUIObjectOf(hwndOwner, cidl, apidl, riid, prgfInOut, ppvOut);
}

HRESULT WINAPI
CFavoritesFolder::GetDisplayNameOf(
    _In_ PCUITEMID_CHILD pidl,
    _In_ DWORD dwFlags,
    _Out_ LPSTRRET strRet)
{
    if (!strRet || !pidl)
        return E_INVALIDARG;

    /* An empty pidl names the folder, which parses as the Links path */
    if (!m_psfLinks)
        return E_FAIL;

    return m_psfLinks->GetDisplayNameOf(pidl, dwFlags, strRet);
}

HRESULT WINAPI
CFavoritesFolder::SetNameOf(
    _In_opt_ HWND hwndOwner,
    _In_ PCUITEMID_CHILD pidl,
    _In_ LPCOLESTR lpName,
    _In_ DWORD dwFlags,
    _Outptr_opt_ PITEMID_CHILD *pPidlOut)
{
    if (!m_psfLinks)
        return E_FAIL;

    return m_psfLinks->SetNameOf(hwndOwner, pidl, lpName, dwFlags, pPidlOut);
}

HRESULT WINAPI
CFavoritesFolder::GetDefaultSearchGUID(
    _Out_ GUID *pguid)
{
    if (!m_psfLinks)
        return E_FAIL;

    return m_psfLinks->GetDefaultSearchGUID(pguid);
}

HRESULT WINAPI
CFavoritesFolder::EnumSearches(
    _Outptr_ IEnumExtraSearch **ppenum)
{
    if (!m_psfLinks)
        return E_FAIL;

    return m_psfLinks->EnumSearches(ppenum);
}

HRESULT WINAPI
CFavoritesFolder::GetDefaultColumn(
    _In_ DWORD dwRes,
    _Out_ ULONG *pSort,
    _Out_ ULONG *pDisplay)
{
    if (!m_psfLinks)
        return E_FAIL;

    return m_psfLinks->GetDefaultColumn(dwRes, pSort, pDisplay);
}

HRESULT WINAPI
CFavoritesFolder::GetDefaultColumnState(
    _In_ UINT iColumn,
    _Out_ DWORD *pcsFlags)
{
    if (!m_psfLinks)
        return E_FAIL;

    return m_psfLinks->GetDefaultColumnState(iColumn, pcsFlags);
}

HRESULT WINAPI
CFavoritesFolder::GetDetailsEx(
    _In_ PCUITEMID_CHILD pidl,
    _In_ const SHCOLUMNID *pscid,
    _Out_ VARIANT *pv)
{
    if (!m_psfLinks)
        return E_FAIL;

    return m_psfLinks->GetDetailsEx(pidl, pscid, pv);
}

HRESULT WINAPI
CFavoritesFolder::GetDetailsOf(
    _In_opt_ PCUITEMID_CHILD pidl,
    _In_ UINT iColumn,
    _Out_ SHELLDETAILS *psd)
{
    if (!m_psfLinks)
        return E_FAIL;

    return m_psfLinks->GetDetailsOf(pidl, iColumn, psd);
}

HRESULT WINAPI
CFavoritesFolder::MapColumnToSCID(
    _In_ UINT column,
    _Out_ SHCOLUMNID *pscid)
{
    if (!m_psfLinks)
        return E_FAIL;

    return m_psfLinks->MapColumnToSCID(column, pscid);
}

HRESULT WINAPI
CFavoritesFolder::GetClassID(
    _Out_ CLSID *pClassId)
{
    if (!pClassId)
        return E_POINTER;

    *pClassId = CLSID_FavoritesFolder;
    return S_OK;
}

/* The items are those of the Links known folder, made when it is missing */
HRESULT WINAPI
CFavoritesFolder::Initialize(
    _In_ PCIDLIST_ABSOLUTE pidl)
{
    PERSIST_FOLDER_TARGET_INFO Target = { 0 };
    PWSTR pszLinks;
    HRESULT hr;

    if (m_pidlRoot)
        ILFree(m_pidlRoot);
    m_pidlRoot = ILClone(pidl);
    if (!m_pidlRoot)
        return E_OUTOFMEMORY;

    m_psfLinks.Release();

    /* A read only profile has no Links folder; the root then stays empty */
    hr = SHGetKnownFolderPath(FOLDERID_Links, KF_FLAG_CREATE, NULL, &pszLinks);
    if (FAILED(hr))
    {
        WARN("No Links folder, 0x%08lx\n", hr);
        return S_OK;
    }

    Target.csidl = -1;
    Target.dwAttributes = FILE_ATTRIBUTE_DIRECTORY;
    hr = StringCchCopyW(Target.szTargetParsingName, _countof(Target.szTargetParsingName), pszLinks);
    CoTaskMemFree(pszLinks);
    if (FAILED(hr))
        return hr;

    return SHELL32_CoCreateInitSF(m_pidlRoot, &Target, NULL, &CLSID_ShellFSFolder,
                                  IID_PPV_ARG(IShellFolder2, &m_psfLinks));
}

HRESULT WINAPI
CFavoritesFolder::GetCurFolder(
    _Outptr_ PIDLIST_ABSOLUTE *ppidl)
{
    if (!ppidl)
        return E_POINTER;

    *ppidl = ILClone(m_pidlRoot);
    return *ppidl ? S_OK : E_OUTOFMEMORY;
}
