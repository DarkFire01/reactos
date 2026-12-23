/*
 * Control panel folder
 *
 * Copyright 2003 Martin Fuchs
 * Copyright 2009 Andrew Hill
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include <precomp.h>
#include "PanelCatalog.h"
static int
ReadGroup(
    _In_ LPCITEMIDLIST Child)
{
    if (!Child || (Child->mkid.cb != 6 && Child->mkid.cb != 6 + sizeof(GUID)) ||
        Child->mkid.abID[0] != 0x72 ||
        Child->mkid.abID[1] != 'C' || Child->mkid.abID[2] != 'P')
        return Panel::Legacy;
    int id = Child->mkid.abID[3];
    if (Child->mkid.cb != 6 && id != Panel::PowerPlan)
        return Panel::Legacy;
    return Panel::IsPage(id) ? id : Panel::Normalize(id);
}

static GUID
ReadScheme(
    _In_ LPCITEMIDLIST Child)
{
    GUID scheme = {};
    if (ReadGroup(Child) == Panel::PowerPlan && Child->mkid.cb == 6 + sizeof(scheme))
        CopyMemory(&scheme, Child->mkid.abID + 4, sizeof(scheme));
    return scheme;
}

static LPITEMIDLIST
MakeGroup(
    _In_ int Id,
    _In_opt_ const GUID *Scheme = NULL)
{
    BYTE bytes[8 + sizeof(GUID)] = {6, 0, 0x72, 'C', 'P', (BYTE)Id};
    if (Scheme)
    {
        bytes[0] += sizeof(*Scheme);
        CopyMemory(bytes + 6, Scheme, sizeof(*Scheme));
    }
    return ILClone((LPCITEMIDLIST)bytes);
}

static HRESULT
CALLBACK
IncludePanelItem(
    _In_ void *Context,
    _In_ LPCITEMIDLIST Child)
{
    Panel::Item entry;
    Panel::Describe(Child, entry);
    int category = *static_cast<int *>(Context);
    const PIDLCPanelStruct *data = PanelApplet(Child);
    PCWSTR label = data ? data->szName + data->offsDispName : NULL;
    if (!Panel::Allowed(entry, label))
        return S_FALSE;
    return category <= 0 || (entry.Groups & (1u << category)) ? S_OK : S_FALSE;
}


WINE_DEFAULT_DEBUG_CHANNEL(shell);

static const REGFOLDERINFO g_RegFolderInfo =
{
    PT_CONTROLS_NEWREGITEM,
    0, NULL,
    CLSID_ControlPanel,
    L"::{20D04FE0-3AEA-1069-A2D8-08002B30309D}\\::{21EC2020-3AEA-1069-A2DD-08002B30309D}",
    L"ControlPanel",
};

/***********************************************************************
*   control panel implementation in shell namespace
*/

class CControlPanelEnum :
    public CEnumIDListBase
{
    public:
        CControlPanelEnum();
        ~CControlPanelEnum();
        HRESULT WINAPI Initialize(DWORD dwFlags, IEnumIDList* pRegEnumerator);
        BOOL RegisterCPanelApp(LPCWSTR path);
        int RegisterRegistryCPanelApps(HKEY hkey_root, LPCWSTR szRepPath);
        BOOL CreateCPanelEnumList(DWORD dwFlags);

        BEGIN_COM_MAP(CControlPanelEnum)
        COM_INTERFACE_ENTRY_IID(IID_IEnumIDList, IEnumIDList)
        END_COM_MAP()
};

/***********************************************************************
*   IShellFolder [ControlPanel] implementation
*/

static const shvheader ControlPanelSFHeader[] = {
    {IDS_SHV_COLUMN_NAME, SHCOLSTATE_TYPE_STR | SHCOLSTATE_ONBYDEFAULT, LVCFMT_LEFT, 20},/*FIXME*/
    {IDS_SHV_COLUMN_COMMENTS, SHCOLSTATE_TYPE_STR | SHCOLSTATE_ONBYDEFAULT, LVCFMT_LEFT, 80},/*FIXME*/
};

enum controlpanel_columns
{
    CONTROLPANEL_COL_NAME,
    CONTROLPANEL_COL_COMMENT,
    CONTROLPANEL_COL_COUNT,
};

CControlPanelEnum::CControlPanelEnum()
{
}

CControlPanelEnum::~CControlPanelEnum()
{
}

HRESULT WINAPI CControlPanelEnum::Initialize(DWORD dwFlags, IEnumIDList* pRegEnumerator)
{
    if (CreateCPanelEnumList(dwFlags) == FALSE)
        return E_FAIL;
    AppendItemsFromEnumerator(pRegEnumerator);
    return S_OK;
}

const CLSID *
PanelClass(
    _In_ LPCITEMIDLIST pidl)
{
    BYTE type = _ILGetType(pidl);
    if ((type == PT_CONTROLS_OLDREGITEM || type == PT_CONTROLS_NEWREGITEM) &&
        pidl->mkid.cb >= sizeof(CLSID) + sizeof(pidl->mkid.cb) + 1)
        return (CLSID*)((BYTE*)pidl + (pidl->mkid.cb - sizeof(CLSID)));
    return NULL;
}

static LPITEMIDLIST
_ILCreateCPanelApplet(
    _In_z_ LPCWSTR pszName,
    _In_z_ LPCWSTR pszDisplayName,
    _In_z_ LPCWSTR pszComment,
    _In_ int iIconIdx,
    _In_ UINT Index)
{
    PIDLCPanelStruct *pCP;
    LPITEMIDLIST pidl;
    LPPIDLDATA pData;
    int cchName, cchDisplayName, cchComment, cbData;

    /* Calculate lengths of given strings */
    cchName = lstrlenW(pszName);
    cchDisplayName = lstrlenW(pszDisplayName);
    cchComment = lstrlenW(pszComment);

    /* Allocate PIDL */
    cbData = sizeof(pidl->mkid.cb) + sizeof(pData->type) + sizeof(pData->u.cpanel) - sizeof(pData->u.cpanel.szName)
             + (cchName + cchDisplayName + cchComment + 3) * sizeof(WCHAR);
    pidl = (LPITEMIDLIST)SHAlloc(cbData + sizeof(WORD));
    if (!pidl)
        return NULL;

    /* Copy data to allocated memory */
    pidl->mkid.cb = cbData;
    pData = (PIDLDATA *)pidl->mkid.abID;
    pData->type = PT_CPLAPPLET;

    pCP = &pData->u.cpanel;
    pCP->appletIndex = (BYTE)min(Index, 255u);
    pCP->iconIdx = iIconIdx;
    wcscpy(pCP->szName, pszName);
    pCP->offsDispName = cchName + 1;
    wcscpy(pCP->szName + pCP->offsDispName, pszDisplayName);
    pCP->offsComment = pCP->offsDispName + cchDisplayName + 1;
    wcscpy(pCP->szName + pCP->offsComment, pszComment);

    /* Add PIDL NULL terminator */
    *(WORD*)(pCP->szName + pCP->offsComment + cchComment + 1) = 0;

    pcheck(pidl);

    return pidl;
}

PIDLCPanelStruct *
PanelApplet(
    _In_ LPCITEMIDLIST pidl)
{
    LPPIDLDATA pdata = _ILGetDataPointer(pidl);

    if (pdata && pdata->type == PT_CPLAPPLET)
        return (PIDLCPanelStruct *) & (pdata->u.cpanel);

    return NULL;
}

HRESULT CCPLExtractIcon_CreateInstance(IShellFolder * psf, LPCITEMIDLIST pidl, REFIID riid, LPVOID * ppvOut)
{
    PIDLCPanelStruct *pData = PanelApplet(pidl);
    if (!pData)
        return E_FAIL;

    CComPtr<IDefaultExtractIconInit> initIcon;
    HRESULT hr = SHCreateDefaultExtractIcon(IID_PPV_ARG(IDefaultExtractIconInit, &initIcon));
    if (FAILED_UNEXPECTEDLY(hr))
        return hr;

    initIcon->SetNormalIcon(pData->szName, (int)pData->iconIdx != -1 ? pData->iconIdx : 0);

    return initIcon->QueryInterface(riid, ppvOut);
}

BOOL CControlPanelEnum::RegisterCPanelApp(LPCWSTR wpath)
{
    CPlApplet* applet = Control_LoadApplet(0, wpath, NULL);
    int iconIdx;

    if (applet)
    {
        for (UINT i = 0; i < applet->count; ++i)
        {
            if (applet->info[i].idIcon > 0)
                iconIdx = -applet->info[i].idIcon; /* negative icon index instead of icon number */
            else
                iconIdx = 0;

            LPITEMIDLIST pidl = _ILCreateCPanelApplet(wpath,
                                                      applet->info[i].name,
                                                      applet->info[i].info,
                                                      iconIdx, i);

            if (pidl)
                AddToEnumList(pidl);
        }
        Control_UnloadApplet(applet);
    }
    return TRUE;
}

int
CControlPanelEnum::RegisterRegistryCPanelApps(
    _In_ HKEY hkey_root,
    _In_z_ LPCWSTR szRepPath)
{
    CRegKey key;
    if (key.Open(hkey_root, szRepPath, KEY_QUERY_VALUE))
        return 0;
    int count = 0;
    for (DWORD i = 0; ; ++i)
    {
        WCHAR name[MAX_PATH], file[MAX_PATH];
        DWORD length = ARRAYSIZE(name), bytes = sizeof(file);
        LONG error = RegEnumValueW(key, i, name, &length, NULL, NULL, NULL, NULL);
        if (error == ERROR_MORE_DATA)
            continue;
        if (error)
            break;
        if (RegGetValueW(key, NULL, name, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ,
                         NULL, file, &bytes) == ERROR_SUCCESS && file[0] && RegisterCPanelApp(file))
            ++count;
    }
    return count;
}

/**************************************************************************
 *  CControlPanelEnum::CreateCPanelEnumList()
 */
BOOL CControlPanelEnum::CreateCPanelEnumList(DWORD dwFlags)
{
    WCHAR szPath[MAX_PATH];
    WIN32_FIND_DATAW wfd;
    HANDLE hFile;

    TRACE("(%p)->(flags=0x%08x)\n", this, dwFlags);

    /* enumerate the control panel applets */
    if (dwFlags & SHCONTF_NONFOLDERS)
    {
        LPWSTR p;

        GetSystemDirectoryW(szPath, MAX_PATH);
        p = PathAddBackslashW(szPath);
        wcscpy(p, L"*.cpl");

        hFile = FindFirstFileW(szPath, &wfd);

        if (hFile != INVALID_HANDLE_VALUE)
        {
            do
            {
                if (!(dwFlags & SHCONTF_INCLUDEHIDDEN) && (wfd.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN))
                    continue;

                if (!(wfd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
                    wcscpy(p, wfd.cFileName);
                    if (wcscmp(wfd.cFileName, L"ncpa.cpl"))
                        RegisterCPanelApp(szPath);
                }
            } while(FindNextFileW(hFile, &wfd));
            FindClose(hFile);
        }

        RegisterRegistryCPanelApps(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Control Panel\\Cpls");
        RegisterRegistryCPanelApps(HKEY_CURRENT_USER, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Control Panel\\Cpls");
    }
    return TRUE;
}

CControlPanelFolder::CControlPanelFolder()
{
    pidlRoot = NULL;
    m_Category = Panel::Legacy;
}

CControlPanelFolder::~CControlPanelFolder()
{
    TRACE("-- destroying IShellFolder(%p)\n", this);
    SHFree(pidlRoot);
}

/**************************************************************************
*    CControlPanelFolder::ParseDisplayName
*/
HRESULT WINAPI CControlPanelFolder::ParseDisplayName(
    HWND hwndOwner,
    LPBC pbc,
    LPOLESTR lpszDisplayName,
    DWORD *pchEaten,
    PIDLIST_RELATIVE *ppidl,
    DWORD *pdwAttributes)
{
    if (!ppidl || !lpszDisplayName)
        return E_INVALIDARG;
    *ppidl = NULL;
    if (m_Category == Panel::Home)
    {
        for (int page = Panel::Personalize; page < Panel::PageEnd; ++page)
        {
            PCWSTR path = Panel::PagePath(page);
            GUID scheme;
            bool specific = lstrcmpiW(lpszDisplayName, path) != 0;
            if (specific)
            {
                int len = lstrlenW(path);
                if (page != Panel::PowerPlan || _wcsnicmp(lpszDisplayName, path, len) ||
                    lpszDisplayName[len] != L'\\')
                    continue;
                PWSTR suffix = lpszDisplayName + len + 1;
                if (*suffix != L'{' || lstrlenW(suffix) != 38 ||
                    FAILED(CLSIDFromString(suffix, &scheme)) || IsEqualGUID(scheme, GUID_NULL))
                    return E_INVALIDARG;
            }
            if (!Panel::PageAllowed(page))
                return E_ACCESSDENIED;
            *ppidl = MakeGroup(page, specific ? &scheme : NULL);
            if (!*ppidl)
                return E_OUTOFMEMORY;
            if (pchEaten)
                *pchEaten = lstrlenW(lpszDisplayName);
            if (pdwAttributes && *pdwAttributes)
                GetAttributesOf(1, (PCUITEMID_CHILD_ARRAY)ppidl, pdwAttributes);
            return S_OK;
        }
        PWSTR end;
        LONG number = wcstol(lpszDisplayName, &end, 10);
        int id = Panel::Normalize(number);
        if (id < 0 || end == lpszDisplayName || (*end && *end != L'\\'))
            return E_INVALIDARG;
        *ppidl = MakeGroup(id);
        if (!*ppidl)
            return E_OUTOFMEMORY;
        if (*end && end[1])
        {
            HRESULT hr = SHELL32_ParseNextElement(this, hwndOwner, pbc, ppidl, end + 1, pchEaten, pdwAttributes);
            if (FAILED(hr))
            {
                ILFree(*ppidl);
                *ppidl = NULL;
            }
            return hr;
        }
        if (pchEaten)
            *pchEaten = (ULONG)(end - lpszDisplayName);
        if (pdwAttributes && *pdwAttributes)
            GetAttributesOf(1, (PCUITEMID_CHILD_ARRAY)ppidl, pdwAttributes);
        return S_OK;
    }
    if (m_Category >= 0 && !wcsncmp(lpszDisplayName, L"::{", 3))
    {
        Panel::Item entry;
        if (SUCCEEDED(Panel::Resolve(lpszDisplayName + 2, entry)) && entry.File[0])
        {
            if (!Panel::Allowed(entry, NULL))
                return E_ACCESSDENIED;
            CPlApplet *app = Control_LoadApplet(hwndOwner, entry.File, NULL);
            if (!app)
                return E_FAIL;
            if (entry.Index < app->count)
            {
                const auto &info = app->info[entry.Index];
                *ppidl = _ILCreateCPanelApplet(entry.File, info.name, info.info, -info.idIcon, entry.Index);
            }
            Control_UnloadApplet(app);
            if (!*ppidl)
                return E_FAIL;
            if (pdwAttributes && *pdwAttributes)
                *pdwAttributes &= SFGAO_CANLINK;
            return S_OK;
        }
    }
    return m_regFolder->ParseDisplayName(hwndOwner, pbc, lpszDisplayName, pchEaten, ppidl, pdwAttributes);
}

/**************************************************************************
*        CControlPanelFolder::EnumObjects
*/
HRESULT WINAPI CControlPanelFolder::EnumObjects(HWND hwndOwner, DWORD dwFlags, LPENUMIDLIST *ppEnumIDList)
{
    if (!ppEnumIDList)
        return E_POINTER;
    *ppEnumIDList = NULL;
    if (SHRestricted(REST_NOCONTROLPANEL))
        return E_ACCESSDENIED;
    if (m_Category == Panel::Home)
    {
        CComPtr<CEnumIDListBase> groups;
        HRESULT hr = ShellObjectCreator(groups);
        if (FAILED(hr))
            return hr;
        if (dwFlags & SHCONTF_FOLDERS)
        {
            for (const auto &group : Panel::Categories)
            {
                CComHeapPtr<ITEMIDLIST> item(MakeGroup(group.Id));
                if (!item || !groups->AddToEnumList(item))
                    return E_OUTOFMEMORY;
                item.Detach();
            }
        }
        *ppEnumIDList = groups.Detach();
        return S_OK;
    }
    CComPtr<IEnumIDList> registry, items;
    m_regFolder->EnumObjects(hwndOwner, dwFlags, &registry);
    HRESULT hr = ShellObjectCreatorInit<CControlPanelEnum>(dwFlags, registry, IID_PPV_ARG(IEnumIDList, &items));
    if (FAILED(hr))
        return hr;
    if (m_Category > 0 || SHRestricted(REST_DISALLOWCPL) || SHRestricted(REST_RESTRICTCPL))
        return CEnumIDListBase::CreateInstance(*items, IncludePanelItem, &m_Category, ppEnumIDList);
    *ppEnumIDList = items.Detach();
    return S_OK;
}

/**************************************************************************
*        CControlPanelFolder::BindToObject
*/
HRESULT WINAPI CControlPanelFolder::BindToObject(
    PCUIDLIST_RELATIVE pidl,
    LPBC pbcReserved,
    REFIID riid,
    LPVOID *ppvOut)
{
    if (m_Category == Panel::Home && ReadGroup(pidl) >= 0)
        return SHELL32_BindToSF(pidlRoot, NULL, pidl, &Panel::FolderId, riid, ppvOut);
    return m_regFolder->BindToObject(pidl, pbcReserved, riid, ppvOut);
}

/**************************************************************************
*    CControlPanelFolder::BindToStorage
*/
HRESULT WINAPI CControlPanelFolder::BindToStorage(
    PCUIDLIST_RELATIVE pidl,
    LPBC pbcReserved,
    REFIID riid,
    LPVOID *ppvOut)
{
    FIXME("(%p)->(pidl=%p,%p,%s,%p) stub\n", this, pidl, pbcReserved, shdebugstr_guid(&riid), ppvOut);

    *ppvOut = NULL;
    return E_NOTIMPL;
}

/**************************************************************************
*     CControlPanelFolder::CompareIDs
*/
HRESULT WINAPI CControlPanelFolder::CompareIDs(LPARAM lParam, PCUIDLIST_RELATIVE pidl1, PCUIDLIST_RELATIVE pidl2)
{
    if (m_Category == Panel::Home)
    {
        int result = ReadGroup(pidl1) - ReadGroup(pidl2);
        if (!result && ReadGroup(pidl1) == Panel::PowerPlan)
        {
            GUID first = ReadScheme(pidl1), second = ReadScheme(pidl2);
            result = memcmp(&first, &second, sizeof(first));
        }
        return MAKE_COMPARE_HRESULT(result);
    }
    /* Dont use SHELL32_CompareGuidItems because it would cause guid items to come first */
    if (_ILIsSpecialFolder(pidl1) || _ILIsSpecialFolder(pidl2))
    {
        return SHELL32_CompareDetails(this, lParam, pidl1, pidl2);
    }
    PIDLCPanelStruct *pData1 = PanelApplet(pidl1);
    PIDLCPanelStruct *pData2 = PanelApplet(pidl2);

    if (!pData1 || !pData2 || LOWORD(lParam) >= CONTROLPANEL_COL_COUNT)
        return E_INVALIDARG;

    int result;
    switch(LOWORD(lParam))
    {
        case CONTROLPANEL_COL_NAME:
            result = SHELL_StrCmpLogical(pData1->szName + pData1->offsDispName, pData2->szName + pData2->offsDispName);
            break;
        case CONTROLPANEL_COL_COMMENT:
            result = SHELL_StrCmpLogical(pData1->szName + pData1->offsComment, pData2->szName + pData2->offsComment);
            break;
        default:
            ERR("Got wrong lParam!\n");
            return E_INVALIDARG;
    }

    return MAKE_COMPARE_HRESULT(result);
}

/**************************************************************************
*    CControlPanelFolder::CreateViewObject
*/
HRESULT WINAPI CControlPanelFolder::CreateViewObject(HWND hwndOwner, REFIID riid, LPVOID * ppvOut)
{
    CComPtr<IShellView>                    pShellView;
    HRESULT hr = E_INVALIDARG;

    TRACE("(%p)->(hwnd=%p,%s,%p)\n", this, hwndOwner, shdebugstr_guid(&riid), ppvOut);

    if (ppvOut) {
        *ppvOut = NULL;

        if (IsEqualIID(riid, IID_IDropTarget)) {
            WARN("IDropTarget not implemented\n");
            hr = E_NOTIMPL;
        } else if (IsEqualIID(riid, IID_IContextMenu)) {
            WARN("IContextMenu not implemented\n");
            hr = E_NOTIMPL;
        } else if (IsEqualIID(riid, IID_IShellView)) {
            if (m_Category != Panel::Legacy)
            {
                Panel::PageTarget target = {m_Category, ReadScheme(ILFindLastID(pidlRoot))};
                return Panel::CreateView(target, riid, ppvOut);
            }
            SFV_CREATE sfvparams = { sizeof(SFV_CREATE), this , NULL, this };
            hr = SHCreateShellFolderView(&sfvparams, (IShellView**)ppvOut);
        }
    }
    TRACE("--(%p)->(interface=%p)\n", this, ppvOut);
    return hr;
}

/**************************************************************************
*  CControlPanelFolder::GetAttributesOf
*/
HRESULT WINAPI CControlPanelFolder::GetAttributesOf(UINT cidl, PCUITEMID_CHILD_ARRAY apidl, DWORD * rgfInOut)
{
    HRESULT hr = S_OK;
    static const DWORD dwControlPanelAttributes =
        SFGAO_HASSUBFOLDER | SFGAO_FOLDER | SFGAO_CANLINK;

    TRACE("(%p)->(cidl=%d apidl=%p mask=%p (0x%08x))\n",
          this, cidl, apidl, rgfInOut, rgfInOut ? *rgfInOut : 0);

    if (!rgfInOut)
        return E_INVALIDARG;
    if (cidl && !apidl)
        return E_INVALIDARG;

    if (*rgfInOut == 0)
        *rgfInOut = ~0;

    if (!cidl)
    {
        *rgfInOut &= dwControlPanelAttributes;
    }
    else
    {
        while(cidl > 0 && *apidl)
        {
            pdump(*apidl);
            if (m_Category == Panel::Home && ReadGroup(*apidl) >= 0)
                *rgfInOut &= dwControlPanelAttributes;
            else if (_ILIsCPanelStruct(*apidl))
                *rgfInOut &= SFGAO_CANLINK;
            else if (_ILIsSpecialFolder(*apidl))
                m_regFolder->GetAttributesOf(1, apidl, rgfInOut);
            else
                ERR("Got unknown pidl\n");
            apidl++;
            cidl--;
        }
    }
    /* make sure SFGAO_VALIDATE is cleared, some apps depend on that */
    *rgfInOut &= ~SFGAO_VALIDATE;

    TRACE("-- result=0x%08x\n", *rgfInOut);
    return hr;
}

/**************************************************************************
*    CControlPanelFolder::GetUIObjectOf
*
* PARAMETERS
*  HWND           hwndOwner, //[in ] Parent window for any output
*  UINT           cidl,      //[in ] array size
*  LPCITEMIDLIST* apidl,     //[in ] simple pidl array
*  REFIID         riid,      //[in ] Requested Interface
*  UINT*          prgfInOut, //[   ] reserved
*  LPVOID*        ppvObject) //[out] Resulting Interface
*
*/
HRESULT WINAPI CControlPanelFolder::GetUIObjectOf(HWND hwndOwner,
        UINT cidl, PCUITEMID_CHILD_ARRAY apidl, REFIID riid, UINT * prgfInOut, LPVOID * ppvOut)
{
    LPVOID pObj = NULL;
    HRESULT hr = E_INVALIDARG;

    TRACE("(%p)->(%p,%u,apidl=%p,%s,%p,%p)\n",
          this, hwndOwner, cidl, apidl, shdebugstr_guid(&riid), prgfInOut, ppvOut);

    if (ppvOut) {
        *ppvOut = NULL;

        if (IsEqualIID(riid, IID_IContextMenu) && (cidl >= 1)) {
            /* HACK: We should use callbacks from CDefaultContextMenu instead of creating one on our own */
            BOOL bHasCpl = FALSE;
            for (UINT i = 0; i < cidl; i++)
            {
                if(_ILIsCPanelStruct(apidl[i]))
                {
                    bHasCpl = TRUE;
                }
            }

            if (bHasCpl)
                hr = ShellObjectCreatorInit<CCPLItemMenu>(cidl, apidl, riid, &pObj);
            else
                hr = m_regFolder->GetUIObjectOf(hwndOwner, cidl, apidl, riid, prgfInOut, &pObj);
        } else if (IsEqualIID(riid, IID_IDataObject) && (cidl >= 1)) {
            hr = IDataObject_Constructor(hwndOwner, pidlRoot, apidl, cidl, TRUE, (IDataObject **)&pObj);
        } else if ((IsEqualIID(riid, IID_IExtractIconA) || IsEqualIID(riid, IID_IExtractIconW)) && (cidl == 1)) {
            if (PanelApplet(apidl[0]))
                hr = CCPLExtractIcon_CreateInstance(this, apidl[0], riid, &pObj);
            else
                hr = m_regFolder->GetUIObjectOf(hwndOwner, cidl, apidl, riid, prgfInOut, &pObj);
        } else {
            hr = E_NOINTERFACE;
        }

        if (SUCCEEDED(hr) && !pObj)
            hr = E_OUTOFMEMORY;

        *ppvOut = pObj;
    }
    TRACE("(%p)->hr=0x%08x\n", this, hr);
    return hr;
}

/**************************************************************************
*    CControlPanelFolder::GetDisplayNameOf
*/
HRESULT WINAPI CControlPanelFolder::GetDisplayNameOf(PCUITEMID_CHILD pidl, DWORD dwFlags, LPSTRRET strRet)
{
    if (!pidl)
        return S_FALSE;

    if (m_Category == Panel::Home && ReadGroup(pidl) >= 0)
    {
        if (ILGetNext(pidl)->mkid.cb)
            return SHELL32_GetDisplayNameOfChild(this, pidl, dwFlags, strRet);
        WCHAR label[MAX_PATH];
        int id = ReadGroup(pidl);
        if (!(dwFlags & SHGDN_FORPARSING))
            LoadStringW(shell32_hInstance, Panel::Title(id), label, ARRAYSIZE(label));
        else if (Panel::IsPage(id))
        {
            StringCchPrintfW(label, ARRAYSIZE(label), L"%s%s%s", dwFlags & SHGDN_INFOLDER ? L"" : Panel::Root,
                             dwFlags & SHGDN_INFOLDER ? L"" : L"\\", Panel::PagePath(id));
            GUID scheme = ReadScheme(pidl);
            if (!IsEqualGUID(scheme, GUID_NULL))
            {
                WCHAR guid[39];
                StringFromGUID2(scheme, guid, ARRAYSIZE(guid));
                StringCchCatW(label, ARRAYSIZE(label), L"\\");
                StringCchCatW(label, ARRAYSIZE(label), guid);
            }
        }
        else if (dwFlags & SHGDN_INFOLDER)
            StringCchPrintfW(label, ARRAYSIZE(label), L"%d", id);
        else
            StringCchPrintfW(label, ARRAYSIZE(label), L"%s\\%d", Panel::Root, id);
        return SHSetStrRet(strRet, label);
    }
    PIDLCPanelStruct *pCPanel = PanelApplet(pidl);

    if (pCPanel)
    {
        return SHSetStrRet(strRet, pCPanel->szName + pCPanel->offsDispName);
    }
    else if (_ILIsSpecialFolder(pidl))
    {
        return m_regFolder->GetDisplayNameOf(pidl, dwFlags, strRet);
    }

    return E_FAIL;
}

/**************************************************************************
*  CControlPanelFolder::SetNameOf
*  Changes the name of a file object or subfolder, possibly changing its item
*  identifier in the process.
*
* PARAMETERS
*  HWND          hwndOwner,  //[in ] Owner window for output
*  LPCITEMIDLIST pidl,       //[in ] simple pidl of item to change
*  LPCOLESTR     lpszName,   //[in ] the items new display name
*  DWORD         dwFlags,    //[in ] SHGNO formatting flags
*  LPITEMIDLIST* ppidlOut)   //[out] simple pidl returned
*/
HRESULT WINAPI CControlPanelFolder::SetNameOf(HWND hwndOwner, PCUITEMID_CHILD pidl,    /*simple pidl */
        LPCOLESTR lpName, DWORD dwFlags, PITEMID_CHILD *pPidlOut)
{
    FIXME("(%p)->(%p,pidl=%p,%s,%u,%p)\n", this, hwndOwner, pidl, debugstr_w(lpName), dwFlags, pPidlOut);
    return E_FAIL;
}

HRESULT WINAPI CControlPanelFolder::GetDefaultSearchGUID(GUID *pguid)
{
    if (LOBYTE(GetVersion()) >= 6)
        return E_NOTIMPL;
    *pguid = CLSID_ShellSearchExt;
    return S_OK;
}

HRESULT WINAPI CControlPanelFolder::EnumSearches(IEnumExtraSearch **ppenum)
{
    *ppenum = NULL;
    return E_NOTIMPL;
}

HRESULT WINAPI CControlPanelFolder::GetDefaultColumn(DWORD dwRes, ULONG *pSort, ULONG *pDisplay)
{
    TRACE("(%p)\n", this);
    return E_NOTIMPL; // Not required when column 0 is our default.
}

HRESULT WINAPI CControlPanelFolder::GetDefaultColumnState(UINT iColumn, DWORD *pcsFlags)
{
    TRACE("(%p)\n", this);

    if (LOBYTE(GetVersion()) < 6)
        return E_NOTIMPL;

    if (!pcsFlags || iColumn >= CONTROLPANEL_COL_COUNT)
        return E_INVALIDARG;
    *pcsFlags = ControlPanelSFHeader[iColumn].colstate;
    return S_OK;
}

HRESULT WINAPI CControlPanelFolder::GetDetailsEx(PCUITEMID_CHILD pidl, const SHCOLUMNID *pscid, VARIANT *pv)
{
    if (PanelClass(pidl))
        return m_regFolder->GetDetailsEx(pidl, pscid, pv);
    return SH32_GetDetailsOfPKeyAsVariant(this, pidl, pscid, pv, FALSE);
}

HRESULT WINAPI CControlPanelFolder::GetDetailsOf(PCUITEMID_CHILD pidl, UINT iColumn, SHELLDETAILS *psd)
{
    if (!psd || iColumn >= CONTROLPANEL_COL_COUNT)
        return E_INVALIDARG;

    if (!pidl)
    {
        psd->fmt = ControlPanelSFHeader[iColumn].fmt;
        psd->cxChar = ControlPanelSFHeader[iColumn].cxChar;
        return SHSetStrRet(&psd->str, shell32_hInstance, ControlPanelSFHeader[iColumn].colnameid);
    }
    else if (_ILIsSpecialFolder(pidl))
    {
        return m_regFolder->GetDetailsOf(pidl, iColumn, psd);
    }
    else
    {
        PIDLCPanelStruct *pCPanel = PanelApplet(pidl);

        if (!pCPanel)
            return E_FAIL;

        switch(iColumn)
        {
            case CONTROLPANEL_COL_NAME:
                return SHSetStrRet(&psd->str, pCPanel->szName + pCPanel->offsDispName);
            case CONTROLPANEL_COL_COMMENT:
                return SHSetStrRet(&psd->str, pCPanel->szName + pCPanel->offsComment);
        }
    }

    return E_FAIL;
}

HRESULT WINAPI CControlPanelFolder::MapColumnToSCID(UINT column, SHCOLUMNID *pscid)
{
    switch (column)
    {
        case CONTROLPANEL_COL_NAME: return MakeSCID(*pscid, FMTID_Storage, PID_STG_NAME);
        case CONTROLPANEL_COL_COMMENT: return MakeSCID(*pscid, FMTID_SummaryInformation, PIDSI_COMMENTS);
    }
    return E_INVALIDARG;
}

/************************************************************************
 *    CControlPanelFolder::GetClassID
 */
HRESULT WINAPI CControlPanelFolder::GetClassID(CLSID *lpClassId)
{
    TRACE("(%p)\n", this);

    if (!lpClassId)
        return E_POINTER;
    *lpClassId = m_Category == Panel::Legacy ? CLSID_ControlPanel : Panel::FolderId;

    return S_OK;
}

/************************************************************************
 *    CControlPanelFolder::Initialize
 *
 * NOTES: it makes no sense to change the pidl
 */
HRESULT WINAPI CControlPanelFolder::Initialize(PCIDLIST_ABSOLUTE pidl)
{
    if (pidlRoot)
        SHFree((LPVOID)pidlRoot);

    pidlRoot = ILClone(pidl);
    if (!pidlRoot)
        return E_OUTOFMEMORY;
    const GUID *first = _ILGetGUIDPointer(pidlRoot);
    m_Category = Panel::Legacy;
    if (first && IsEqualGUID(*first, Panel::FolderId))
        m_Category = ILGetNext(pidlRoot)->mkid.cb ? ReadGroup(ILFindLastID(pidlRoot)) : Panel::Home;

    /* Create the inner reg folder */
    REGFOLDERINITDATA RegInit = { static_cast<IShellFolder*>(this), &g_RegFolderInfo };
    HRESULT hr;
    hr = CRegFolder_CreateInstance(&RegInit,
                                   pidlRoot,
                                   IID_PPV_ARG(IShellFolder2, &m_regFolder));
    if (FAILED_UNEXPECTEDLY(hr))
        return hr;

    return S_OK;
}

/**************************************************************************
 *    CControlPanelFolder::GetCurFolder
 */
HRESULT WINAPI CControlPanelFolder::GetCurFolder(PIDLIST_ABSOLUTE * pidl)
{
    TRACE("(%p)->(%p)\n", this, pidl);

    if (!pidl)
        return E_POINTER;
    *pidl = ILClone(pidlRoot);
    return S_OK;
}

HRESULT WINAPI CControlPanelFolder::MessageSFVCB(UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
        case SFVM_DEFVIEWMODE:
        {
        #if ROSPOLICY_CONTROLSFOLDER_DEFLARGEICONS
            *((FOLDERVIEWMODE*)lParam) = FVM_ICON;
        #else
            *((FOLDERVIEWMODE*)lParam) = IsOS(OS_SERVERADMINUI) ? FVM_LIST : FVM_ICON;
        #endif
            return S_OK;
        }
    }
    return E_NOTIMPL;
}

CCPLItemMenu::CCPLItemMenu()
{
    m_apidl = NULL;
    m_cidl = 0;
}

HRESULT WINAPI CCPLItemMenu::Initialize(UINT cidl, PCUITEMID_CHILD_ARRAY apidl)
{
    m_cidl = cidl;
    m_apidl = _ILCopyaPidl(apidl, m_cidl);
    if (m_cidl && !m_apidl)
        return E_OUTOFMEMORY;

    return S_OK;
}

CCPLItemMenu::~CCPLItemMenu()
{
    _ILFreeaPidl(m_apidl, m_cidl);
}

HRESULT WINAPI CCPLItemMenu::QueryContextMenu(
    HMENU hMenu,
    UINT indexMenu,
    UINT idCmdFirst,
    UINT idCmdLast,
    UINT uFlags)
{
    _InsertMenuItemW(hMenu, indexMenu++, TRUE, idCmdFirst, MFT_STRING, MAKEINTRESOURCEW(IDS_OPEN), MFS_DEFAULT);
    _InsertMenuItemW(hMenu, indexMenu++, TRUE, IDC_STATIC, MFT_SEPARATOR, NULL, MFS_ENABLED);
    _InsertMenuItemW(hMenu, indexMenu++, TRUE, idCmdFirst + 1, MFT_STRING, MAKEINTRESOURCEW(IDS_CREATELINK), MFS_ENABLED);

    return MAKE_HRESULT(SEVERITY_SUCCESS, 0, 2);
}

EXTERN_C
void WINAPI Control_RunDLLW(HWND hWnd, HINSTANCE hInst, LPCWSTR cmd, DWORD nCmdShow);

/**************************************************************************
* ICPanel_IContextMenu_InvokeCommand()
*/
HRESULT WINAPI CCPLItemMenu::InvokeCommand(LPCMINVOKECOMMANDINFO lpcmi)
{
    HRESULT hResult;

    PIDLCPanelStruct *pCPanel = PanelApplet(m_apidl[0]);
    if(!pCPanel)
        return E_FAIL;

    TRACE("(%p)->(invcom=%p verb=%p wnd=%p)\n", this, lpcmi, lpcmi->lpVerb, lpcmi->hwnd);

    if (lpcmi->lpVerb == MAKEINTRESOURCEA(0))
    {
        Panel::Item entry;
        Panel::Describe(m_apidl[0], entry);
        if (!Panel::Allowed(entry, pCPanel->szName + pCPanel->offsDispName))
            return E_ACCESSDENIED;
        entry.Name[0] = 0; /* Classic CPL activation uses the provider's default page. */
        return Panel::Launch(lpcmi->hwnd, entry, NULL);
    }
    else if (lpcmi->lpVerb == MAKEINTRESOURCEA(1)) //FIXME
    {
        CComPtr<IDataObject> pDataObj;
        LPITEMIDLIST pidl = _ILCreateControlPanel();

        hResult = SHCreateDataObject(pidl, m_cidl, m_apidl, NULL, IID_PPV_ARG(IDataObject, &pDataObj));
        if (FAILED(hResult))
            return hResult;

        SHFree(pidl);

        //FIXME: Use SHCreateLinks
        CComPtr<IShellFolder> psf;
        CComPtr<IDropTarget> pDT;

        hResult = SHGetDesktopFolder(&psf);
        if (FAILED(hResult))
            return hResult;

        hResult = psf->CreateViewObject(NULL, IID_PPV_ARG(IDropTarget, &pDT));
        if (FAILED(hResult))
            return hResult;

        SHSimulateDrop(pDT, pDataObj, MK_CONTROL|MK_SHIFT, NULL, NULL);
    }
    return S_OK;
}

/**************************************************************************
 *  ICPanel_IContextMenu_GetCommandString()
 *
 */
HRESULT WINAPI CCPLItemMenu::GetCommandString(
    UINT_PTR idCommand,
    UINT uFlags,
    UINT* lpReserved,
    LPSTR lpszName,
    UINT uMaxNameLen)
{
    TRACE("(%p)->(idcom=%lx flags=%x %p name=%p len=%x)\n", this, idCommand, uFlags, lpReserved, lpszName, uMaxNameLen);

    FIXME("unknown command string\n");
    return E_FAIL;
}

/**************************************************************************
* ICPanel_IContextMenu_HandleMenuMsg()
*/
HRESULT WINAPI CCPLItemMenu::HandleMenuMsg(
    UINT uMsg,
    WPARAM wParam,
    LPARAM lParam)
{
    TRACE("ICPanel_IContextMenu_HandleMenuMsg (%p)->(msg=%x wp=%lx lp=%lx)\n", this, uMsg, wParam, lParam);

    return E_NOTIMPL;
}

/**************************************************************************
* COpenControlPanel
*/

HRESULT
WINAPI
COpenControlPanel::Open(
    _In_opt_z_ LPCWSTR pszName,
    _In_opt_z_ LPCWSTR pszPage,
    _In_opt_ IUnknown *punkSite)
{
    if (SHRestricted(REST_NOCONTROLPANEL))
        return E_ACCESSDENIED;

    HWND owner = NULL;
    if (punkSite)
        IUnknown_GetWindow(punkSite, &owner);
    if (pszName)
    {
        Panel::Item entry;
        HRESULT hr = Panel::Resolve(pszName, entry);
        if (FAILED(hr))
            return hr;
        if (!Panel::Allowed(entry, NULL))
            return E_ACCESSDENIED;
        CComPtr<IShellBrowser> site;
        if (punkSite)
            IUnknown_QueryService(punkSite, SID_STopLevelBrowser, IID_PPV_ARG(IShellBrowser, &site));
        return Panel::Launch(owner, entry, pszPage, site);
    }

    WCHAR path[MAX_PATH];
    HRESULT hr = GetPath(NULL, path, ARRAYSIZE(path));
    if (FAILED(hr))
        return hr;
    CComHeapPtr<ITEMIDLIST> pidl;
    hr = SHParseDisplayName(path, NULL, &pidl, 0, NULL);
    if (FAILED(hr))
        return hr;
    CComPtr<IShellBrowser> browser;
    if (punkSite && SUCCEEDED(IUnknown_QueryService(punkSite, SID_STopLevelBrowser,
                                                    IID_PPV_ARG(IShellBrowser, &browser))))
    {
        hr = browser->BrowseObject(pidl, SBSP_ABSOLUTE | SBSP_SAMEBROWSER);
        if (SUCCEEDED(hr))
            return hr;
    }
    WCHAR args[MAX_PATH];
    StringCchPrintfW(args, ARRAYSIZE(args), L"/n,%s", path);
    PCWSTR host = GetShellWindow() ? L"explorer.exe" : L"filebrowser.exe";
    return (INT_PTR)ShellExecuteW(owner, L"open", host, args, NULL, SW_SHOWNORMAL) > 32 ? S_OK : E_FAIL;
}

HRESULT
WINAPI
COpenControlPanel::GetPath(
    _In_opt_z_ LPCWSTR pszName,
    _Out_writes_(cchPath) LPWSTR pszPath,
    _In_ UINT cchPath)
{
    if (!pszPath || !cchPath)
        return E_INVALIDARG;
    pszPath[0] = 0;
    if (!pszName)
        return StringCchPrintfW(pszPath, cchPath, L"%s%s", Panel::Root, Panel::Preferred() == Panel::Home ? L"" : L"\\0");

    Panel::Item entry;
    HRESULT hr = Panel::Resolve(pszName, entry);
    if (FAILED(hr))
        return hr;
    if (!entry.ClassId[0])
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    return StringCchPrintfW(pszPath, cchPath, L"%s\\%d\\::%s", Panel::Root, entry.Primary, entry.ClassId);
}

HRESULT
WINAPI
COpenControlPanel::Execute()
{
    return Open(NULL, NULL, m_Site);
}

HRESULT
WINAPI
COpenControlPanel::SetSite(
    _In_opt_ IUnknown *punkSite)
{
    m_Site = punkSite;
    return S_OK;
}

HRESULT
WINAPI
COpenControlPanel::GetSite(
    _In_ REFIID riid,
    _Outptr_ void **ppvSite)
{
    *ppvSite = NULL;
    if (!m_Site)
        return E_FAIL;
    return m_Site->QueryInterface(riid, ppvSite);
}

HRESULT
WINAPI
COpenControlPanel::GetCurrentView(
    _Out_ CPVIEW *pView)
{
    if (!pView)
        return E_INVALIDARG;
    *pView = Panel::Preferred() == Panel::Home ? CPVIEW_CATEGORY : CPVIEW_CLASSIC;
    return S_OK;
}
