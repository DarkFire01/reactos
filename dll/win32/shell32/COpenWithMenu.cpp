/*
 *    Open With  Context Menu extension
 *
 * Copyright 2007 Johannes Anderwald <johannes.anderwald@reactos.org>
 * Copyright 2009 Andrew Hill
 * Copyright 2012 Rafal Harabien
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

#include "precomp.h"
#include "menubitmap.h"
#include "assocchoice.h"
#include "dialogs/orbitdialog.h"
#include "dialogs/orbitopen_res.h"

WINE_DEFAULT_DEBUG_CHANNEL(shell);

//
// [HKEY_LOCAL_MACHINE\SOFTWARE\Microsoft\Windows\CurrentVersion\policies\system]
// "NoInternetOpenWith"=dword:00000001
//

EXTERN_C BOOL PathIsExeW(LPCWSTR lpszPath);

static SIZE_T PathGetAppFromCommandLine(LPCWSTR pszIn, LPWSTR pszOut, SIZE_T cchMax)
{
    SIZE_T count = 0;
    WCHAR stop = ' ';
    if (pszIn[0] == '"')
        stop = *(pszIn++);

    for (LPCWSTR pwszSrc = pszIn; *pwszSrc && *pwszSrc != stop; ++pwszSrc)
    {
        if (++count >= cchMax)
            return 0;
        *(pszOut++) = *pwszSrc;
    }
    *pszOut = UNICODE_NULL;
    return count;
}

HRESULT SHELL32_GetDllFromRundll32CommandLine(LPCWSTR pszCmd, LPWSTR pszOut, SIZE_T cchMax)
{
    WCHAR szDll[MAX_PATH + 100];
    if (!PathGetAppFromCommandLine(pszCmd, szDll, _countof(szDll)))
        return HRESULT_FROM_WIN32(ERROR_BUFFER_OVERFLOW);

    PWSTR pszName = PathFindFileNameW(szDll);
    if (_wcsicmp(pszName, L"rundll32") && _wcsicmp(pszName, L"rundll32.exe"))
        return E_UNEXPECTED;

    PCWSTR pszDllStart = pszCmd + (pszName - szDll) + lstrlenW(pszName);

    if (*pszDllStart == '\"')
        ++pszDllStart; // Skip possible end quote of ..\rundll32.exe" foo.dll,func
    while (*pszDllStart <= ' ' && *pszDllStart)
        ++pszDllStart;
    if (PathGetAppFromCommandLine(pszDllStart, szDll, _countof(szDll)))
    {
        BOOL quoted = *pszDllStart == '\"';
        PWSTR pszComma = szDll + lstrlenW(szDll);
        while (!quoted && pszComma > szDll && *pszComma != ',' && *pszComma != '\\' && *pszComma != '/')
            --pszComma;
        SIZE_T cch = pszComma - szDll;
        if (cch <= cchMax && (quoted || *pszComma == ','))
        {
            *pszComma = UNICODE_NULL;
            lstrcpynW(pszOut, szDll, cchMax);
            return S_OK;
        }
    }
    return HRESULT_FROM_WIN32(ERROR_BUFFER_OVERFLOW);
}

static HRESULT SH32_EvaluateValidExecApp(_Inout_ PWSTR pszCmd, _In_ SIZE_T cchMax)
{
    // FIXME: SHEvaluateSystemCommandTemplate is not implemented yet, using a minimal version.
    if (!PathGetAppFromCommandLine(pszCmd, pszCmd, cchMax))
        return E_FAIL;

    UINT fPRF = PRF_VERIFYEXISTS | PRF_TRYPROGRAMEXTENSIONS | PRF_DONTFINDLNK;
    WCHAR szCurrDir[MAX_PATH];
    LPCWSTR pszDirsArr[2] = { szCurrDir, NULL }, *ppszDirs = NULL;
    if (GetCurrentDirectoryW(_countof(szCurrDir), szCurrDir))
        ppszDirs = pszDirsArr;
    if (PathResolveW(pszCmd, ppszDirs, fPRF | (ppszDirs ? PRF_FIRSTDIRDEF : 0)))
        return S_OK;
    return E_FAIL;
}

HRESULT SH32_InvokeOpenWith(_In_ PCWSTR pszPath, _In_ LPCMINVOKECOMMANDINFO pici, _Out_ HANDLE *phProcess)
{
    if (!pszPath || !pici)
        return HResultFromWin32(ERROR_INVALID_PARAMETER);

    HRESULT hr = HResultFromWin32(ERROR_NO_ASSOCIATION);
    SHELLEXECUTEINFOW sei = { sizeof(sei), CmicFlagsToSeeFlags(pici->fMask), pici->hwnd };
    sei.fMask |= SEE_MASK_CLASSKEY | SEE_MASK_NOZONECHECKS;
    sei.lpFile = pszPath;
    sei.nShow = pici->nShow;
    if (phProcess)
    {
        sei.fMask |= SEE_MASK_NOCLOSEPROCESS;
        sei.hProcess = NULL;
    }

    if (!RegOpenKeyExW(HKEY_CLASSES_ROOT, L"Unknown", 0, KEY_READ, &sei.hkeyClass))
    {
        // Use the internal dialog only if HKCR\Unknown\shell\openas\command exists but is invalid.
        WCHAR szCmd[MAX_PATH * 2];
        DWORD cch = _countof(szCmd);
        hr = AssocQueryStringByKeyW(ASSOCF_NOTRUNCATE | ASSOCF_NOFIXUPS |
                                    ASSOCF_IGNOREBASECLASS | ASSOCF_INIT_IGNOREUNKNOWN,
                                    ASSOCSTR_COMMAND, sei.hkeyClass, NULL, szCmd, &cch);
        if (SUCCEEDED(hr) && FAILED(SH32_EvaluateValidExecApp(szCmd, _countof(szCmd))))
        {
            OPENASINFO info = { pszPath, NULL, OAIF_EXEC | OAIF_REGISTER_EXT | OAIF_ALLOW_REGISTRATION };
            hr = SHOpenWithDialog(sei.hwnd, &info);
        }
        else
        {
            hr = ShellExecuteExW(&sei) ? S_OK : HResultFromWin32(GetLastError());
        }
        RegCloseKey(sei.hkeyClass);
    }
    else if (!(pici->fMask & CMIC_MASK_FLAG_NO_UI))
    {
        SHELL_ErrorBox(sei.hwnd, hr);
    }

    if (phProcess)
        *phProcess = sei.hProcess;
    return hr;
}

class COpenWithList
{
    public:
        struct SApp
        {
            WCHAR wszFilename[MAX_PATH];
        WCHAR wszCmd[2 * MAX_PATH];
        WCHAR wszProgId[MAX_PATH];
        WCHAR wszManufacturer[128];
        BOOL bCurrent;
            WCHAR wszName[256];
            BOOL bHidden;
            BOOL bRecommended;
            BOOL bMRUList;
            HICON hIcon;
        };

        COpenWithList();
        ~COpenWithList();

        BOOL Load();
        SApp *Add(LPCWSTR pwszPath);
    static HRESULT SaveApp(_Inout_ SApp *App);
        SApp *Find(LPCWSTR pwszFilename);
        static LPCWSTR GetName(SApp *pApp);
        static HICON GetIcon(SApp *pApp);
        static BOOL Execute(SApp *pApp, LPCWSTR pwszFilePath);
        static BOOL IsHidden(SApp *pApp);
        inline BOOL IsNoOpen(VOID) { return m_bNoOpen; }
        BOOL LoadRecommended(LPCWSTR pwszFilePath);
    void LoadChoices(_In_ PCWSTR Name, _In_ BOOL Protocol);
    static BOOL GetPathFromCmd(LPWSTR pwszAppPath, LPCWSTR pwszCmd);

        inline SApp *GetList() { return m_pApp; }
        inline UINT GetCount() { return m_cApp; }
        inline UINT GetRecommendedCount() { return m_cRecommended; }

    private:
        typedef struct _LANGANDCODEPAGE
        {
            WORD lang;
            WORD code;
        } LANGANDCODEPAGE, *LPLANGANDCODEPAGE;

        SApp *m_pApp;
        UINT m_cApp, m_cRecommended;
        BOOL m_bNoOpen;

        SApp *AddInternal(LPCWSTR pwszFilename);
        static BOOL LoadInfo(SApp *pApp);
    BOOL LoadProgIdList(_In_ HKEY Key);
        static HANDLE OpenMRUList(HKEY hKey);
        BOOL LoadMRUList(HKEY hKey);
        BOOL LoadAppList(HKEY hKey);
        VOID LoadFromProgIdKey(HKEY hKey, LPCWSTR pwszExt);
        VOID LoadRecommendedFromHKCR(LPCWSTR pwszExt);
        VOID LoadRecommendedFromHKCU(LPCWSTR pwszExt);
        static BOOL AddAppToMRUList(SApp *pApp, LPCWSTR pwszFilename);

        inline VOID SetRecommended(SApp *pApp)
        {
            if (!pApp->bRecommended)
                ++m_cRecommended;
            pApp->bRecommended = TRUE;
        }
};

COpenWithList::COpenWithList():
    m_pApp(NULL), m_cApp(0), m_cRecommended(0), m_bNoOpen(FALSE) {}

COpenWithList::~COpenWithList()
{
    for (UINT i = 0; i < m_cApp; ++i)
        if (m_pApp[i].hIcon)
            DestroyIcon(m_pApp[i].hIcon);

    HeapFree(GetProcessHeap(), 0, m_pApp);
}

BOOL COpenWithList::Load()
{
    HKEY hKey, hKeyApp;
    WCHAR wszName[256], wszBuf[MAX_PATH + 32];
    DWORD i = 0, cchName, dwSize;
    SApp *pApp;

    if (RegOpenKeyEx(HKEY_CLASSES_ROOT, L"Applications", 0, KEY_READ, &hKey) != ERROR_SUCCESS)
    {
        ERR("RegOpenKeyEx HKCR\\Applications failed!\n");
        return FALSE;
    }

    while (TRUE)
    {
        cchName = _countof(wszName);
        if (RegEnumKeyEx(hKey, i++, wszName, &cchName, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;

        pApp = AddInternal(wszName);

        if (pApp)
        {
            if (RegOpenKeyW(hKey, wszName, &hKeyApp) == ERROR_SUCCESS)
            {
                if ((RegQueryValueExW(hKeyApp, L"NoOpenWith", NULL,  NULL, NULL, NULL) != ERROR_SUCCESS) &&
                    (RegQueryValueExW(hKeyApp, L"NoStartPage", NULL,  NULL, NULL, NULL) != ERROR_SUCCESS))
                {
                    StringCbPrintfW(wszBuf, sizeof(wszBuf), L"%s\\shell\\open\\command", wszName);
                    dwSize = sizeof(pApp->wszCmd);
                    if (RegGetValueW(hKey, wszBuf, L"", RRF_RT_REG_SZ, NULL, pApp->wszCmd, &dwSize) != ERROR_SUCCESS)
                    {
                        ERR("Failed to add app %ls\n", wszName);
                        pApp->bHidden = TRUE;
                    }
                    else
                    {
                        StringCchPrintfW(pApp->wszProgId, _countof(pApp->wszProgId),
                                         L"Applications\\%s", wszName);
                    }
                }
                else
                {
                    pApp->bHidden = TRUE;
                }
                RegCloseKey(hKeyApp);
            }
            else
            {
                pApp->bHidden = TRUE;
            }
        }
        else
        {
            ERR("AddInternal failed\n");
        }
    }

    RegCloseKey(hKey);
    return TRUE;
}

COpenWithList::SApp *
COpenWithList::Add(
    _In_ PCWSTR Path)
{
    SApp *app = AddInternal(PathFindFileNameW(Path));
    if (!app)
        return NULL;

    WCHAR previous[MAX_PATH];
    if (!GetPathFromCmd(previous, app->wszCmd) || lstrcmpiW(previous, Path))
    {
        if (app->hIcon)
            DestroyIcon(app->hIcon);
        app->hIcon = NULL;
        app->wszProgId[0] = app->wszName[0] = app->wszManufacturer[0] = UNICODE_NULL;
        StringCchPrintfW(app->wszCmd, _countof(app->wszCmd), L"\"%s\" \"%%1\"", Path);
    }
    app->bHidden = FALSE;
    SetRecommended(app);
    return app;
}

HRESULT
COpenWithList::SaveApp(
    _Inout_ SApp *App)
{
    if (App->wszProgId[0])
        return S_OK;

    WCHAR id[MAX_PATH], path[MAX_PATH + 48];
    if (FAILED(StringCchPrintfW(id, _countof(id), L"Applications\\%s", App->wszFilename)))
        return E_INVALIDARG;

    /* Two different executables can have the same file name. */
    HKEY existing;
    if (!RegOpenKeyExW(HKEY_CLASSES_ROOT, id, 0, KEY_READ, &existing))
    {
        RegCloseKey(existing);
        GUID guid;
        HRESULT hr = CoCreateGuid(&guid);
        if (FAILED(hr))
            return hr;
        StringFromGUID2(guid, path, _countof(path));
        StringCchPrintfW(id, _countof(id), L"OpenWith.%s", path);
    }
    StringCchPrintfW(path, _countof(path), L"Software\\Classes\\%s\\shell\\open\\command", id);
    LSTATUS status = SHSetValueW(HKEY_CURRENT_USER, path, NULL, REG_SZ, App->wszCmd,
                                 (lstrlenW(App->wszCmd) + 1) * sizeof(WCHAR));
    if (status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(status);
    return StringCchCopyW(App->wszProgId, _countof(App->wszProgId), id);
}

COpenWithList::SApp *COpenWithList::Find(LPCWSTR pwszFilename)
{
    for (UINT i = 0; i < m_cApp; ++i)
        if (_wcsicmp(m_pApp[i].wszFilename, pwszFilename) == 0)
            return &m_pApp[i];
    return NULL;
}

LPCWSTR COpenWithList::GetName(SApp *pApp)
{
    if (!pApp->wszName[0])
    {
        if (!LoadInfo(pApp))
        {
            WARN("Failed to load %ls info\n", pApp->wszFilename);
            StringCbCopyW(pApp->wszName, sizeof(pApp->wszName), pApp->wszFilename);

            WCHAR wszPath[MAX_PATH];
            if (!GetPathFromCmd(wszPath, pApp->wszCmd))
            {
                return NULL;
            }
        }
    }

    TRACE("%ls name: %ls\n", pApp->wszFilename, pApp->wszName);
    return pApp->wszName;
}

HICON
COpenWithList::GetIcon(
    _Inout_ SApp *pApp)
{
    if (!pApp->hIcon)
    {
        WCHAR wszPath[MAX_PATH];

        if (!GetPathFromCmd(wszPath, pApp->wszCmd))
            return NULL;
        if (!ExtractIconExW(wszPath, 0, NULL, &pApp->hIcon, 1))
        {
            SHFILEINFO fi = {};
            /* FIXME: Ideally we should include SHGFI_USEFILEATTRIBUTES because we already
            ** know the file has no icons but SHGetFileInfo is broken in that case (CORE-19122).
            ** Without SHGFI_USEFILEATTRIBUTES we needlessly hit the disk again but it will
            ** return the correct default .exe icon.
            */
            SHGetFileInfoW(wszPath, 0, &fi, sizeof(fi), SHGFI_ICON|SHGFI_SMALLICON|SHGFI_SHELLICONSIZE);
            pApp->hIcon = fi.hIcon;
        }
    }

    TRACE("%ls icon: %p\n", pApp->wszFilename, pApp->hIcon);

    return pApp->hIcon;
}

BOOL
COpenWithList::Execute(
    _Inout_ SApp *pApp,
    _In_ PCWSTR pwszFilePath)
{
    SHELLEXECUTEINFOW sei = {sizeof(sei)};
    sei.nShow = SW_SHOWNORMAL;
    WCHAR path[MAX_PATH], argument[MAX_PATH + 2];

    if (pApp->wszProgId[0])
    {
        sei.fMask = SEE_MASK_CLASSNAME;
        sei.lpClass = pApp->wszProgId;
        sei.lpVerb = L"open";
        sei.lpFile = pwszFilePath;
    }
    else
    {
        if (!GetPathFromCmd(path, pApp->wszCmd) ||
            FAILED(StringCchPrintfW(argument, _countof(argument), L"\"%s\"", pwszFilePath)))
            return FALSE;
        sei.lpFile = path;
        sei.lpParameters = argument;
    }

    if (!ShellExecuteExW(&sei))
        return FALSE;

    if (!pApp->bMRUList)
        AddAppToMRUList(pApp, pwszFilePath);

    WCHAR wszApp[MAX_PATH];
    if (GetPathFromCmd(wszApp, pApp->wszCmd))
    {
        PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(pwszFilePath);
        if (pidl)
        {
            AddToRecentDocsForApp(pidl, NULL, wszApp);
            ILFree(pidl);
        }
    }

    return TRUE;
}

BOOL COpenWithList::IsHidden(SApp *pApp)
{
    WCHAR wszBuf[100];
    DWORD dwSize = 0;

    if (pApp->bHidden)
        return pApp->bHidden;

    if (FAILED(StringCbPrintfW(wszBuf, sizeof(wszBuf), L"Applications\\%s", pApp->wszFilename)))
    {
        ERR("insufficient buffer\n");
        return FALSE;
    }

    if (RegGetValueW(HKEY_CLASSES_ROOT, wszBuf, L"NoOpenWith", RRF_RT_REG_SZ, NULL, NULL, &dwSize) != ERROR_SUCCESS)
        return FALSE;

    pApp->bHidden = TRUE;
    return TRUE;
}

COpenWithList::SApp *COpenWithList::AddInternal(LPCWSTR pwszFilename)
{
    /* Check for duplicate */
    SApp *pApp = Find(pwszFilename);
    if (pApp)
        return pApp;

    if (!*pwszFilename || lstrlenW(pwszFilename) >= MAX_PATH)
        return NULL;

    SIZE_T bytes = (m_cApp + 1) * sizeof(*m_pApp);
    PVOID allocation = m_pApp ? HeapReAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, m_pApp, bytes)
                             : HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, bytes);
    if (!allocation)
    {
        ERR("Allocation failed\n");
        return NULL;
    }

    m_pApp = static_cast<SApp *>(allocation);
    pApp = &m_pApp[m_cApp++];
    wcscpy(pApp->wszFilename, pwszFilename);
    return pApp;
}

BOOL COpenWithList::LoadInfo(COpenWithList::SApp *pApp)
{
    UINT cbSize, cchLen;
    LPVOID pBuf;
    WORD wLang = 0, wCode = 0;
    LPLANGANDCODEPAGE lpLangCode;
    WCHAR wszBuf[100];
    WCHAR *pResult;
    WCHAR wszPath[MAX_PATH];
    BOOL success = FALSE;

    if (!GetPathFromCmd(wszPath, pApp->wszCmd))
        return FALSE;
    TRACE("LoadInfo %ls\n", wszPath);

    /* query version info size */
    cbSize = GetFileVersionInfoSizeW(wszPath, NULL);
    if (!cbSize)
    {
        ERR("GetFileVersionInfoSizeW %ls failed: %lu\n", wszPath, GetLastError());
        return FALSE;
    }

    /* allocate buffer */
    pBuf = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, cbSize + 200);
    if (!pBuf)
    {
        ERR("HeapAlloc failed\n");
        return FALSE;
    }

    /* query version info */
    if (!GetFileVersionInfoW(wszPath, 0, cbSize, pBuf))
    {
        ERR("GetFileVersionInfoW %ls failed: %lu\n", wszPath, GetLastError());
        HeapFree(GetProcessHeap(), 0, pBuf);
        return FALSE;
    }

    /* query lang code */
    if (VerQueryValueW(pBuf, L"VarFileInfo\\Translation", (LPVOID*)&lpLangCode, &cbSize))
    {
                /* FIXME: find language from current locale / if not available,
                 * default to english
                 * for now default to first available language
                 */
                wLang = lpLangCode->lang;
                wCode = lpLangCode->code;
    }

    /* Query name */
    _swprintf(wszBuf, L"\\StringFileInfo\\%04x%04x\\FileDescription", wLang, wCode);
    success = VerQueryValueW(pBuf, wszBuf, (LPVOID *)&pResult, &cchLen) && (cchLen > 1);
    if (success)
        StringCchCopyNW(pApp->wszName, _countof(pApp->wszName), pResult, cchLen);
    else
        ERR("Cannot get app name\n");

    StringCchPrintfW(wszBuf, _countof(wszBuf), L"\\StringFileInfo\\%04x%04x\\CompanyName", wLang, wCode);
    if (VerQueryValueW(pBuf, wszBuf, (LPVOID *)&pResult, &cchLen) && cchLen > 1)
        StringCchCopyNW(pApp->wszManufacturer, _countof(pApp->wszManufacturer), pResult, cchLen);
    HeapFree(GetProcessHeap(), 0, pBuf);
    return success;
}

BOOL COpenWithList::GetPathFromCmd(LPWSTR pwszAppPath, LPCWSTR pwszCmd)
{
    WCHAR wszBuf[MAX_PATH];

    /* Remove arguments */
    if (!PathGetAppFromCommandLine(pwszCmd, wszBuf, _countof(wszBuf)))
        return FALSE;

    /* Replace rundll32.exe with the dll path */
    SHELL32_GetDllFromRundll32CommandLine(pwszCmd, wszBuf, _countof(wszBuf));

    /* Expand env. vars and optionally search for path */
    DWORD length = ExpandEnvironmentStringsW(wszBuf, pwszAppPath, MAX_PATH);
    if (!length || length > MAX_PATH)
        return FALSE;
    if (!PathFileExists(pwszAppPath))
    {
        UINT cch = SearchPathW(NULL, pwszAppPath, NULL, MAX_PATH, pwszAppPath, NULL);
        if (!cch || cch >= MAX_PATH)
            return FALSE;
    }
    return TRUE;
}

BOOL COpenWithList::LoadRecommended(LPCWSTR pwszFilePath)
{
    LPCWSTR pwszExt;

    pwszExt = PathFindExtensionW(pwszFilePath);
    if (!pwszExt[0])
        return FALSE;

    LoadChoices(pwszExt, FALSE);

    return TRUE;
}

BOOL
COpenWithList::LoadProgIdList(
    _In_ HKEY hKey)
{
    HKEY hSubkey, hSubkey2;
    WCHAR wszProgId[256];
    DWORD i = 0, cchProgId;

    if (RegOpenKeyExW(hKey, L"OpenWithProgIDs", 0, KEY_READ, &hSubkey) != ERROR_SUCCESS)
        return FALSE;

    while (TRUE)
    {
        /* Enumerate values - value name is ProgId */
        cchProgId = _countof(wszProgId);
        if (RegEnumValue(hSubkey, i++, wszProgId, &cchProgId, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;

        /* If ProgId exists load it */
        if (RegOpenKeyExW(HKEY_CLASSES_ROOT, wszProgId, 0, KEY_READ, &hSubkey2) == ERROR_SUCCESS)
        {
            LoadFromProgIdKey(hSubkey2, wszProgId);
            RegCloseKey(hSubkey2);
        }
    }

    RegCloseKey(hSubkey);
    return TRUE;
}

HANDLE COpenWithList::OpenMRUList(HKEY hKey)
{
    MRUINFOW Info;

    /* Initialize mru list info */
    Info.cbSize = sizeof(Info);
    Info.uMax = 32;
    Info.fFlags = MRU_STRING;
    Info.hKey = hKey;
    Info.lpszSubKey = L"OpenWithList";
    Info.lpfnCompare = NULL;

    return CreateMRUListW(&Info);
}

BOOL COpenWithList::LoadMRUList(HKEY hKey)
{
    HANDLE hList;
    int nItem, nCount, nResult;
    WCHAR wszAppFilename[MAX_PATH];

    /* Open MRU list */
    hList = OpenMRUList(hKey);
    if (!hList)
    {
        TRACE("OpenMRUList failed\n");
        return FALSE;
    }

    /* Get list count */
    nCount = EnumMRUListW(hList, -1, NULL, 0);

    for(nItem = 0; nItem < nCount; nItem++)
    {
        nResult = EnumMRUListW(hList, nItem, wszAppFilename, _countof(wszAppFilename));
        if (nResult <= 0)
            continue;

        /* Insert item */
        SApp *pApp = Find(wszAppFilename);

        TRACE("Recommended app %ls: %p\n", wszAppFilename, pApp);
        if (pApp)
        {
            pApp->bMRUList = TRUE;
            SetRecommended(pApp);
        }
    }

    /* Free the MRU list */
    FreeMRUList(hList);
    return TRUE;
}

BOOL COpenWithList::LoadAppList(HKEY hKey)
{
    WCHAR wszAppFilename[MAX_PATH];
    HKEY hSubkey;
    DWORD i = 0, cchAppFilename;

    if (RegOpenKeyExW(hKey, L"OpenWithList", 0, KEY_READ, &hSubkey) != ERROR_SUCCESS)
        return FALSE;

    while (TRUE)
    {
        /* Enum registry keys - each of them is app name */
        cchAppFilename = _countof(wszAppFilename);
        if (RegEnumKeyExW(hSubkey, i++, wszAppFilename, &cchAppFilename, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;

        /* Set application as recommended */
        SApp *pApp = Find(wszAppFilename);

        TRACE("Recommended app %ls: %p\n", wszAppFilename, pApp);
        if (pApp)
            SetRecommended(pApp);
    }

    RegCloseKey(hSubkey);
    return TRUE;
}

VOID
COpenWithList::LoadFromProgIdKey(
    _In_ HKEY hKey,
    _In_ PCWSTR ProgId)
{
    WCHAR wszCmd[2 * MAX_PATH], wszPath[MAX_PATH];
    DWORD dwSize = 0;

    /* Check if NoOpen value exists */
    if (RegGetValueW(hKey, NULL, L"NoOpen", RRF_RT_REG_SZ, NULL, NULL, &dwSize) == ERROR_SUCCESS)
    {
        /* Display warning dialog */
        m_bNoOpen = TRUE;
    }

    /* Check if there is a directly available execute key */
    dwSize = sizeof(wszCmd);
    if (RegGetValueW(hKey, L"shell\\open\\command", NULL, RRF_RT_REG_SZ, NULL, (PVOID)wszCmd, &dwSize) == ERROR_SUCCESS)
    {
        if (!GetPathFromCmd(wszPath, wszCmd) || lstrlenW(ProgId) >= MAX_PATH)
            return;

        /* Add application */
        SApp *pApp = AddInternal(PathFindFileNameW(wszPath));
        TRACE("Add app %ls: %p\n", wszPath, pApp);

        if (pApp)
        {
            StringCchCopyW(pApp->wszProgId, _countof(pApp->wszProgId), ProgId);
            StringCbCopyW(pApp->wszCmd, sizeof(pApp->wszCmd), wszCmd);
            SetRecommended(pApp);
        }
    }
}

VOID COpenWithList::LoadRecommendedFromHKCR(LPCWSTR pwszExt)
{
    HKEY hKey, hSubkey;
    WCHAR wszBuf[MAX_PATH], wszBuf2[MAX_PATH];
    DWORD dwSize;

    /* Check if extension exists */
    if (RegOpenKeyExW(HKEY_CLASSES_ROOT, pwszExt, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
    {
        /* Load items from SystemFileAssociations\Ext key */
        StringCbPrintfW(wszBuf, sizeof(wszBuf), L"SystemFileAssociations\\%s", pwszExt);
        if (RegOpenKeyExW(HKEY_CLASSES_ROOT, wszBuf, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
            return;
    }

    /* Load programs referenced from HKCR\ProgId */
    dwSize = sizeof(wszBuf);
    if (RegGetValueW(hKey, NULL, L"", RRF_RT_REG_SZ, NULL, wszBuf, &dwSize) == ERROR_SUCCESS &&
        RegOpenKeyExW(HKEY_CLASSES_ROOT, wszBuf, 0, KEY_READ, &hSubkey) == ERROR_SUCCESS)
    {
        LoadFromProgIdKey(hSubkey, wszBuf);
        RegCloseKey(hSubkey);
    }
    else
        LoadFromProgIdKey(hKey, pwszExt);

    /* Load items from HKCR\Ext\OpenWithList */
    LoadAppList(hKey);

    /* Load items from HKCR\Ext\OpenWithProgIDs */
    LoadProgIdList(hKey);

    /* Load additional items from referenced PerceivedType */
    dwSize = sizeof(wszBuf);
    if (RegGetValueW(hKey, NULL, L"PerceivedType", RRF_RT_REG_SZ, NULL, wszBuf, &dwSize) == ERROR_SUCCESS)
    {
        StringCbPrintfW(wszBuf2, sizeof(wszBuf2), L"SystemFileAssociations\\%s", wszBuf);
        if (RegOpenKeyExW(HKEY_CLASSES_ROOT, wszBuf2, 0, KEY_READ, &hSubkey) == ERROR_SUCCESS)
        {
            /* Load from OpenWithList key */
            LoadAppList(hSubkey);
            RegCloseKey(hSubkey);
        }
    }

    /* Close the key */
    RegCloseKey(hKey);
}

VOID COpenWithList::LoadRecommendedFromHKCU(LPCWSTR pwszExt)
{
    WCHAR wszBuf[MAX_PATH];
    HKEY hKey;

    StringCbPrintfW(wszBuf, sizeof(wszBuf),
                    L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts\\%s",
                    pwszExt);
    if (RegOpenKeyExW(HKEY_CURRENT_USER, wszBuf, 0, KEY_READ, &hKey) == ERROR_SUCCESS)
    {
        /* Load MRU and ProgId lists */
        LoadMRUList(hKey);
        LoadProgIdList(hKey);

        /* Handle "Application" value */
        DWORD cbBuf = sizeof(wszBuf);
        if (RegGetValueW(hKey, NULL, L"Application", RRF_RT_REG_SZ, NULL, wszBuf, &cbBuf) == ERROR_SUCCESS)
        {
            SApp *pApp = Find(wszBuf);
            if (pApp)
                SetRecommended(pApp);
        }

        /* Close the key */
        RegCloseKey(hKey);
    }
}

BOOL COpenWithList::AddAppToMRUList(SApp *pApp, LPCWSTR pwszFilename)
{
    WCHAR wszBuf[100];
    LPCWSTR pwszExt;
    HKEY hKey;
    HANDLE hList;

    /* Get file extension */
    pwszExt = PathFindExtensionW(pwszFilename);
    if (!pwszExt[0])
        return FALSE;

    /* Build registry key */
    if (FAILED(StringCbPrintfW(wszBuf, sizeof(wszBuf),
                               L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts\\%s",
                               pwszExt)))
    {
        ERR("insufficient buffer\n");
        return FALSE;
    }

    /* Open base key for this file extension */
    if (RegCreateKeyExW(HKEY_CURRENT_USER, wszBuf, 0, NULL, 0, KEY_WRITE | KEY_READ, NULL, &hKey, NULL) != ERROR_SUCCESS)
        return FALSE;

    /* Open MRU list */
    hList = OpenMRUList(hKey);
    if (hList)
    {
        /* Insert the entry */
        AddMRUStringW(hList, pApp->wszFilename);

        /* Set MRU presence */
        pApp->bMRUList = TRUE;

        /* Close MRU list */
        FreeMRUList(hList);
    }

    RegCloseKey(hKey);
    return TRUE;
}

void
COpenWithList::LoadChoices(
    _In_ PCWSTR Name,
    _In_ BOOL Protocol)
{
    WCHAR handler[MAX_PATH] = {}, path[2 * MAX_PATH];
    DWORD size = sizeof(handler);
    if (!Protocol)
    {
        LoadRecommendedFromHKCU(Name);
        LoadRecommendedFromHKCR(Name);
        for (UINT i = 0; i < m_cApp; ++i)
        {
            SApp *app = m_pApp + i;
            if (!app->bHidden &&
                SUCCEEDED(StringCchPrintfW(path, _countof(path), L"%s\\SupportedTypes", app->wszProgId)) &&
                !SHGetValueW(HKEY_CLASSES_ROOT, path, Name, NULL, NULL, NULL))
                SetRecommended(app);
        }
    }

    HKEY registered, key;
    if (!RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"Software\\RegisteredApplications", 0, KEY_READ, &registered))
    {
        for (DWORD i = 0; ; ++i)
        {
            WCHAR app[MAX_PATH], id[MAX_PATH];
            DWORD count = _countof(app), bytes = sizeof(path), type;
            LSTATUS status = RegEnumValueW(registered, i, app, &count, NULL, &type, (BYTE *)path, &bytes);
            if (status == ERROR_MORE_DATA)
                continue;
            if (status != ERROR_SUCCESS)
                break;
            path[_countof(path) - 1] = UNICODE_NULL;
            if (type != REG_SZ || !bytes ||
                FAILED(StringCchCatW(path, _countof(path), Protocol ? L"\\URLAssociations" : L"\\FileAssociations")))
                continue;
            bytes = sizeof(id);
            if (!RegGetValueW(HKEY_LOCAL_MACHINE, path, Name, RRF_RT_REG_SZ, NULL, id, &bytes) &&
                !RegOpenKeyExW(HKEY_CLASSES_ROOT, id, 0, KEY_READ, &key))
            {
                LoadFromProgIdKey(key, id);
                RegCloseKey(key);
            }
        }
        RegCloseKey(registered);
    }

    if (!SH32_GetUserChoice(Name, Protocol, handler, _countof(handler)))
    {
        if (Protocol)
            StringCchCopyW(handler, _countof(handler), Name);
        else if (RegGetValueW(HKEY_CLASSES_ROOT, Name, NULL, RRF_RT_REG_SZ, NULL, handler, &size))
            return;
    }
    if (*handler && !RegOpenKeyExW(HKEY_CLASSES_ROOT, handler, 0, KEY_READ, &key))
    {
        LoadFromProgIdKey(key, handler);
        RegCloseKey(key);
        for (UINT i = 0; i < m_cApp; ++i)
            m_pApp[i].bCurrent = !lstrcmpiW(m_pApp[i].wszProgId, handler);
    }
}

class COpenWithDialog
{
    typedef COpenWithList::SApp App;
    COpenWithList m_Apps;
    const OPENASINFO &m_Info;
    PCWSTR m_Name;
    BOOL m_Protocol;
    HWND m_Dialog, m_Tree;
    HFONT m_Title;
    BOOL m_Orbit;

    App *
    Selected(VOID)
    {
        TVITEMW item = { TVIF_PARAM };
        item.hItem = TreeView_GetSelection(m_Tree);
        if (!item.hItem || !TreeView_GetItem(m_Tree, &item) || !item.lParam)
            return NULL;
        return m_Apps.GetList() + item.lParam - 1;
    }

    HTREEITEM
    Insert(
        _In_opt_ HTREEITEM Parent,
        _In_ PCWSTR Text,
        _In_ UINT Index)
    {
        TVINSERTSTRUCTW row = {};
        row.hParent = Parent;
        row.hInsertAfter = Parent ? TVI_SORT : TVI_LAST;
        row.item.mask = TVIF_TEXT | TVIF_PARAM;
        row.item.pszText = const_cast<PWSTR>(Text);
        row.item.lParam = Index;
        return TreeView_InsertItem(m_Tree, &row);
    }

    void
    Populate(
        _In_opt_ App *Browsed)
    {
        SendMessageW(m_Tree, WM_SETREDRAW, FALSE, 0);
        TreeView_DeleteAllItems(m_Tree);
        HTREEITEM selected = NULL, recommended = NULL;
        for (int group = 0; group < 2; ++group)
        {
            HTREEITEM parent = NULL;
            for (UINT i = 0; i < m_Apps.GetCount(); ++i)
            {
                App *app = m_Apps.GetList() + i;
                WCHAR path[MAX_PATH];
                if (app->bRecommended != !group || (app != Browsed && m_Apps.IsHidden(app)) ||
                    !m_Apps.GetPathFromCmd(path, app->wszCmd))
                    continue;
                PCWSTR name = m_Apps.GetName(app);
                if (!name)
                    continue;
                if (!parent)
                {
                    WCHAR title[96];
                    LoadStringW(shell32_hInstance, group ? IDS_OPENWITH_MORE : IDS_OPENWITH_APPS,
                                title, _countof(title));
                    parent = Insert(NULL, title, 0);
                }
                HTREEITEM item = Insert(parent, name, i + 1);
                if (Browsed ? app == Browsed : app->bCurrent)
                    selected = item;
            }
            if (!group && parent)
                recommended = TreeView_GetChild(m_Tree, parent);
            if (parent && (!group || !recommended))
                TreeView_Expand(m_Tree, parent, TVE_EXPAND);
        }
        if (!selected)
            selected = recommended;
        TreeView_SelectItem(m_Tree, selected);
        if (selected)
            TreeView_EnsureVisible(m_Tree, selected);
        BOOL empty = !TreeView_GetCount(m_Tree);
        ShowWindow(m_Tree, empty ? SW_HIDE : SW_SHOW);
        ShowWindow(GetDlgItem(m_Dialog, IDC_OPENWITH_EMPTY), empty ? SW_SHOW : SW_HIDE);
        EnableWindow(GetDlgItem(m_Dialog, IDOK), Selected() != NULL);
        SendMessageW(m_Tree, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(m_Tree, NULL, TRUE);
    }

    void
    Init(
        _In_ HWND Dialog)
    {
        m_Dialog = Dialog;
        m_Tree = GetDlgItem(Dialog, 14002);
        OrbitDialog::Attach(Dialog);
        m_Orbit = OrbitDialog::Active();
        LOGFONTW font;
        if (GetObjectW((HFONT)SendMessageW(Dialog, WM_GETFONT, 0, 0), sizeof(font), &font))
        {
            font.lfHeight = MulDiv(font.lfHeight, 5, 4);
            m_Title = CreateFontIndirectW(&font);
            if (m_Title)
                SendDlgItemMessageW(Dialog, IDC_OPENWITH_TITLE, WM_SETFONT, (WPARAM)m_Title, TRUE);
        }

        RECT rect = {0, 0, 0, 21};
        MapDialogRect(Dialog, &rect);
        TreeView_SetItemHeight(m_Tree, max(rect.bottom, GetSystemMetrics(SM_CYICON) + 4));
        TreeView_SetIndent(m_Tree, GetSystemMetrics(SM_CXSMICON) + 4);
        SetWindowTheme(m_Tree, L"Explorer", NULL);

        BOOL forced = !!(m_Info.oaifInFlags & OAIF_FORCE_REGISTRATION);
        UINT prompt = IDS_OPENWITH_CHOOSE;
        if (m_Protocol)
            prompt = IDS_OPENWITH_PROTOCOL;
        else if (forced)
            prompt = IDS_OPENWITH_DEFAULT;
        else if (!m_Apps.GetRecommendedCount())
            prompt = IDS_OPENWITH_UNKNOWN;
        WCHAR heading[128];
        LoadStringW(shell32_hInstance, prompt, heading, _countof(heading));
        SetDlgItemTextW(Dialog, IDC_OPENWITH_TITLE, heading);
        SetDlgItemTextW(Dialog, 14001, m_Info.pcszFile && !m_Protocol ?
                        PathFindFileNameW(m_Info.pcszFile) : m_Name);

        HWND always = GetDlgItem(Dialog, 14003);
        if (forced || (m_Info.oaifInFlags & OAIF_HIDE_REGISTRATION) || !CanRegister())
        {
            ShowWindow(always, SW_HIDE);
            RECT area;
            GetWindowRect(m_Tree, &area);
            SetWindowPos(m_Tree, NULL, 0, 0, area.right - area.left, area.bottom - area.top + rect.bottom - 6,
                         SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        Populate(NULL);
    }

    LRESULT
    Draw(
        _In_ NMTVCUSTOMDRAW *Draw)
    {
        NMCUSTOMDRAW &item = Draw->nmcd;
        if (item.dwDrawStage == CDDS_PREPAINT)
            return CDRF_NOTIFYITEMDRAW;
        if (item.dwDrawStage != CDDS_ITEMPREPAINT || !item.lItemlParam)
        {
            if (item.dwDrawStage == CDDS_ITEMPREPAINT && m_Orbit)
                Draw->clrText = RGB(14, 88, 151);
            return CDRF_DODEFAULT;
        }

        HTREEITEM node = (HTREEITEM)item.dwItemSpec;
        RECT row;
        if (!TreeView_GetItemRect(m_Tree, node, &row, FALSE))
            return CDRF_DODEFAULT;
        App *app = m_Apps.GetList() + item.lItemlParam - 1;
        HDC dc = item.hdc;
        int saved = SaveDC(dc);
        BOOL selected = node == TreeView_GetSelection(m_Tree);
        COLORREF text = GetSysColor(selected ? COLOR_HIGHLIGHTTEXT : COLOR_WINDOWTEXT);
        COLORREF detail = selected ? text : GetSysColor(COLOR_GRAYTEXT);
        if (m_Orbit)
        {
            text = OrbitDialog::Text;
            detail = RGB(62, 89, 115);
            FillRect(dc, &row, OrbitDialog::Brush(dc, selected ? RGB(213, 237, 252) : OrbitDialog::Paper));
            if (selected)
                FrameRect(dc, &row, OrbitDialog::Brush(dc, RGB(116, 183, 226)));
        }
        else
            FillRect(dc, &row, GetSysColorBrush(selected ? COLOR_HIGHLIGHT : COLOR_WINDOW));
        int size = GetSystemMetrics(SM_CXICON);
        row.left += TreeView_GetIndent(m_Tree) + 3;
        if (!app->hIcon)
        {
            WCHAR path[MAX_PATH];
            if (m_Apps.GetPathFromCmd(path, app->wszCmd))
                ExtractIconExW(path, 0, &app->hIcon, NULL, 1);
        }
        HICON icon = app->hIcon ? app->hIcon : LoadIconW(NULL, IDI_APPLICATION);
        DrawIconEx(dc, row.left, (row.top + row.bottom - size) / 2, icon, size, size, 0, NULL, DI_NORMAL);
        row.left += size + 8;
        row.right -= 6;
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, text);
        RECT line = row;
        line.bottom = (row.top + row.bottom) / 2;
        UINT format = DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS;
        PCWSTR subtitle = *app->wszManufacturer ? app->wszManufacturer : app->wszFilename;
        if (!lstrcmpiW(subtitle, app->wszName))
        {
            DrawTextW(dc, app->wszName, -1, &row, format | DT_VCENTER);
        }
        else
        {
            DrawTextW(dc, app->wszName, -1, &line, format | DT_BOTTOM);
            row.top = line.bottom;
            SetTextColor(dc, detail);
            DrawTextW(dc, subtitle, -1, &row, format);
        }
        RestoreDC(dc, saved);
        return CDRF_SKIPDEFAULT;
    }

    BOOL
    CanRegister(VOID) const
    {
        if (!(m_Info.oaifInFlags & (OAIF_ALLOW_REGISTRATION | OAIF_FORCE_REGISTRATION)) ||
            !(m_Info.oaifInFlags & OAIF_REGISTER_EXT) || SHRestricted(REST_NOFILEASSOCIATE) ||
            !m_Name || !m_Name[0] || !m_Name[1] || StrPBrkW(m_Name, L"\\/:"))
            return FALSE;
        if (m_Protocol)
            return lstrcmpiW(m_Name, L"file") != 0;
        return *m_Name == L'.' && !PathIsExeW(m_Name) && lstrcmpiW(m_Name, L".lnk") &&
               lstrcmpiW(m_Name, L".com") && lstrcmpiW(m_Name, L".exe");
    }

    void
    Browse(VOID)
    {
        WCHAR file[MAX_PATH] = {}, filter[256] = {}, title[64] = {};
        LoadStringW(shell32_hInstance, IDS_OPEN_WITH_FILTER, filter, _countof(filter));
        LoadStringW(shell32_hInstance, IDS_OPEN_WITH, title, _countof(title));
        OPENFILENAMEW ofn = {sizeof(ofn)};
        ofn.hwndOwner = m_Dialog;
        ofn.lpstrFile = file;
        ofn.nMaxFile = _countof(file);
        ofn.lpstrFilter = filter;
        ofn.lpstrTitle = title;
        ofn.Flags = OFN_EXPLORER | OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
        if (!GetOpenFileNameW(&ofn))
            return;
        if (lstrcmpiW(PathFindExtensionW(file), L".exe"))
        {
            ShellMessageBoxW(shell32_hInstance, m_Dialog, MAKEINTRESOURCEW(IDS_OPENWITH_INVALID),
                             MAKEINTRESOURCEW(IDS_OPEN_WITH), MB_ICONWARNING);
            return;
        }
        App *app = m_Apps.Add(file);
        if (!app)
            return;
        Populate(app);
        SetFocus(m_Tree);
    }

    void
    Accept(VOID)
    {
        App *app = Selected();
        if (!app)
            return;
        if (CanRegister() && ((m_Info.oaifInFlags & OAIF_FORCE_REGISTRATION) ||
            IsDlgButtonChecked(m_Dialog, 14003) == BST_CHECKED))
        {
            if (FAILED(m_Apps.SaveApp(app)) ||
                FAILED(SH32_SetUserChoice(m_Name, m_Protocol, app->wszProgId)))
            {
                ShellMessageBoxW(shell32_hInstance, m_Dialog, MAKEINTRESOURCEW(IDS_OPENWITH_SAVEERR),
                                 MAKEINTRESOURCEW(IDS_OPEN_WITH), MB_ICONERROR);
                return;
            }
        }
        if ((m_Info.oaifInFlags & OAIF_EXEC) && !m_Apps.Execute(app, m_Info.pcszFile))
            return;
        EndDialog(m_Dialog, IDOK);
    }

    static
    INT_PTR
    CALLBACK
    DialogProc(
        _In_ HWND Dialog,
        _In_ UINT Message,
        _In_ WPARAM WParam,
        _In_ LPARAM LParam)
    {
        COpenWithDialog *self = (COpenWithDialog *)GetWindowLongPtrW(Dialog, DWLP_USER);
        if (Message == WM_INITDIALOG)
        {
            SetWindowLongPtrW(Dialog, DWLP_USER, LParam);
            ((COpenWithDialog *)LParam)->Init(Dialog);
            return TRUE;
        }
        if (!self)
            return FALSE;
        if (Message == WM_COMMAND)
        {
            switch (LOWORD(WParam))
            {
                case 14004:
                    self->Browse();
                    return TRUE;
                case IDOK:
                    self->Accept();
                    return TRUE;
                case IDCANCEL:
                    EndDialog(Dialog, IDCANCEL);
                    return TRUE;
            }
        }
        if (Message == WM_NOTIFY && ((NMHDR *)LParam)->idFrom == 14002)
        {
            switch (((NMHDR *)LParam)->code)
            {
                case NM_CUSTOMDRAW:
                    SetWindowLongPtrW(Dialog, DWLP_MSGRESULT, self->Draw((NMTVCUSTOMDRAW *)LParam));
                    return TRUE;
                case TVN_SELCHANGEDW:
                case TVN_SELCHANGEDA:
                    InvalidateRect(self->m_Tree, NULL, FALSE);
                    EnableWindow(GetDlgItem(Dialog, IDOK), self->Selected() != NULL);
                    break;
                case NM_RETURN:
                    if (self->Selected())
                        self->Accept();
                    else
                        TreeView_Expand(self->m_Tree, TreeView_GetSelection(self->m_Tree), TVE_TOGGLE);
                    break;
                case NM_DBLCLK:
                {
                    TVHITTESTINFO hit = {};
                    GetCursorPos(&hit.pt);
                    ScreenToClient(self->m_Tree, &hit.pt);
                    if (TreeView_HitTest(self->m_Tree, &hit) == TreeView_GetSelection(self->m_Tree))
                        self->Accept();
                    break;
                }
            }
        }
        return FALSE;
    }

public:
    COpenWithDialog(
        _In_ const OPENASINFO &Info) :
        m_Info(Info), m_Name(Info.pcszClass), m_Protocol(!!(Info.oaifInFlags & OAIF_URL_PROTOCOL)),
        m_Dialog(NULL), m_Tree(NULL), m_Title(NULL), m_Orbit(FALSE)
    {
    }

    HRESULT
    Show(
        _In_opt_ HWND Owner)
    {
        WCHAR scheme[MAX_PATH];
        if (m_Info.pcszFile)
        {
            if (!m_Protocol)
                m_Name = PathFindExtensionW(m_Info.pcszFile);
            else
            {
                PCWSTR colon = StrChrW(m_Info.pcszFile, L':');
                if (!colon || FAILED(StringCchCopyNW(scheme, _countof(scheme), m_Info.pcszFile,
                                                     colon - m_Info.pcszFile)))
                    return E_INVALIDARG;
                m_Name = scheme;
            }
        }
        if (!m_Name || ((m_Info.oaifInFlags & OAIF_EXEC) && !m_Info.pcszFile))
            return E_INVALIDARG;
        if ((m_Info.oaifInFlags & OAIF_FORCE_REGISTRATION) && !CanRegister())
            return E_ACCESSDENIED;

        if (!m_Protocol)
            m_Apps.Load();
        if (*m_Name)
            m_Apps.LoadChoices(m_Name, m_Protocol);
        if (m_Apps.IsNoOpen() && (m_Info.oaifInFlags & OAIF_EXEC) &&
            DialogBoxW(shell32_hInstance, MAKEINTRESOURCEW(IDD_NOOPEN), Owner, NoOpenDlgProc) != IDYES)
            return HRESULT_FROM_WIN32(ERROR_CANCELLED);

        INT_PTR result = DialogBoxParamW(shell32_hInstance, MAKEINTRESOURCEW(IDD_ORBIT_OPENWITH),
                                         Owner, DialogProc, (LPARAM)this);
        if (m_Title)
            DeleteObject(m_Title);
        if (result == -1)
            return E_FAIL;
        return result == IDOK ? S_OK : HRESULT_FROM_WIN32(ERROR_CANCELLED);
    }

    static
    INT_PTR
    CALLBACK
    NoOpenDlgProc(
        _In_ HWND Dialog,
        _In_ UINT Message,
        _In_ WPARAM WParam,
        _In_ LPARAM LParam)
    {
        if (Message == WM_CLOSE)
            EndDialog(Dialog, IDNO);
        else if (Message == WM_COMMAND && (LOWORD(WParam) == IDYES || LOWORD(WParam) == IDNO))
            EndDialog(Dialog, LOWORD(WParam));
        else
            return FALSE;
        return TRUE;
    }
};

COpenWithMenu::COpenWithMenu()
{
    m_idCmdFirst = 0;
    m_idCmdLast = 0;
    m_hSubMenu = NULL;
    m_pAppList = new COpenWithList;
}

COpenWithMenu::~COpenWithMenu()
{
    TRACE("Destroying COpenWithMenu(%p)\n", this);

    delete m_pAppList;
}

VOID COpenWithMenu::AddChooseProgramItem()
{
    MENUITEMINFOW mii;
    WCHAR wszBuf[128];

    ZeroMemory(&mii, sizeof(mii));
    mii.cbSize = sizeof(mii);
    mii.fMask = MIIM_TYPE | MIIM_ID;
    mii.fType = MFT_SEPARATOR;
    mii.wID = -1;
    InsertMenuItemW(m_hSubMenu, -1, TRUE, &mii);

    if (!LoadStringW(shell32_hInstance, IDS_OPEN_WITH_CHOOSE, wszBuf, _countof(wszBuf)))
    {
        ERR("Failed to load string\n");
        return;
    }

    mii.fMask = MIIM_ID | MIIM_TYPE | MIIM_STATE;
    mii.fType = MFT_STRING;
    mii.fState = MFS_ENABLED;
    mii.wID = m_idCmdLast;
    mii.dwTypeData = (LPWSTR)wszBuf;
    mii.cch = wcslen(wszBuf);

    InsertMenuItemW(m_hSubMenu, -1, TRUE, &mii);
}

VOID
COpenWithMenu::AddApp(
    _In_ PVOID pApp)
{
    MENUITEMINFOW mii;
    LPCWSTR pwszName = m_pAppList->GetName((COpenWithList::SApp*)pApp);
    if (!pwszName) return;

    ZeroMemory(&mii, sizeof(mii));
    mii.cbSize = sizeof(mii);
    mii.fMask = MIIM_ID | MIIM_STRING | MIIM_STATE | MIIM_DATA;
    mii.fType = MFT_STRING;
    mii.fState = MFS_ENABLED;
    mii.wID = m_idCmdLast;
    mii.dwTypeData = const_cast<LPWSTR>(pwszName);
    mii.dwItemData = (ULONG_PTR)pApp;

    if (COpenWithList::GetIcon(static_cast<COpenWithList::SApp*>(pApp)))
    {
        mii.fMask |= MIIM_BITMAP;
        mii.hbmpItem = HBMMENU_CALLBACK;
    }

    if (InsertMenuItemW(m_hSubMenu, -1, TRUE, &mii))
        m_idCmdLast++;
}

static const CMVERBMAP g_VerbMap[] =
{
    { "openas", 0 },
    { NULL }
};

HRESULT WINAPI COpenWithMenu::QueryContextMenu(
    HMENU hMenu,
    UINT indexMenu,
    UINT idCmdFirst,
    UINT idCmdLast,
    UINT uFlags)
{
    TRACE("hMenu %p indexMenu %u idFirst %u idLast %u uFlags %u\n", hMenu, indexMenu, idCmdFirst, idCmdLast, uFlags);

    INT DefaultPos = GetMenuDefaultItem(hMenu, TRUE, 0);

    WCHAR wszName[100];
    UINT NameId = (DefaultPos == -1 ? IDS_OPEN : IDS_OPEN_WITH);
    if (!LoadStringW(shell32_hInstance, NameId, wszName, _countof(wszName)))
    {
        ERR("Failed to load string\n");
        return E_FAIL;
    }

    /* Init first cmd id and submenu */
    m_idCmdFirst = m_idCmdLast = idCmdFirst;
    m_hSubMenu = NULL;

    /* We can only be a submenu if we are not the default */
    if (DefaultPos != -1)
    {
        /* Load applications list */
        m_pAppList->Load();
        m_pAppList->LoadRecommended(m_wszPath);

        /* Create submenu only if there is more than one application and menu has a default item */
        if (m_pAppList->GetRecommendedCount() > 1)
        {
            m_hSubMenu = CreatePopupMenu();

            for(UINT i = 0; i < m_pAppList->GetCount(); ++i)
            {
                COpenWithList::SApp *pApp = m_pAppList->GetList() + i;
                if (pApp->bRecommended && !m_pAppList->IsHidden(pApp))
                    AddApp(pApp);
            }

            AddChooseProgramItem();
        }
    }

    /* Insert menu item */
    MENUITEMINFOW mii;
    ZeroMemory(&mii, sizeof(mii));
    mii.cbSize = sizeof(mii);
    mii.fMask = MIIM_ID | MIIM_TYPE | MIIM_STATE;
    if (m_hSubMenu)
    {
        mii.fMask |= MIIM_SUBMENU;
        mii.hSubMenu = m_hSubMenu;
        mii.wID = -1;
    }
    else
        mii.wID = m_idCmdLast;

    mii.fType = MFT_STRING;
    mii.dwTypeData = (LPWSTR)wszName;
    mii.fState = MFS_ENABLED;
    if (DefaultPos == -1)
    {
        mii.fState |= MFS_DEFAULT;
        indexMenu = 0;
    }

    if (!InsertMenuItemW(hMenu, indexMenu, TRUE, &mii))
        return E_FAIL;

    return MAKE_HRESULT(SEVERITY_SUCCESS, 0, m_idCmdLast - m_idCmdFirst + 1);
}

HRESULT WINAPI
COpenWithMenu::InvokeCommand(LPCMINVOKECOMMANDINFO lpici)
{
    const SIZE_T idChooseApp = m_idCmdLast;
    HRESULT hr = E_FAIL;

    TRACE("This %p idFirst %u idLast %u idCmd %u\n", this, m_idCmdFirst, m_idCmdLast, m_idCmdFirst + LOWORD(lpici->lpVerb));

    if (!IS_INTRESOURCE(lpici->lpVerb) && SHELL_MapContextMenuVerbToCmdId(lpici, g_VerbMap) == 0)
        goto DoChooseApp;

    if (IS_INTRESOURCE(lpici->lpVerb) && m_idCmdFirst + LOWORD(lpici->lpVerb) <= m_idCmdLast)
    {
        if (m_idCmdFirst + LOWORD(lpici->lpVerb) == idChooseApp)
        {
DoChooseApp:
            hr = SH32_InvokeOpenWith(m_wszPath, lpici, NULL);
        }
        else
        {
            /* retrieve menu item info */
            MENUITEMINFOW mii;
            ZeroMemory(&mii, sizeof(mii));
            mii.cbSize = sizeof(mii);
            mii.fMask = MIIM_DATA | MIIM_FTYPE;

            if (GetMenuItemInfoW(m_hSubMenu, LOWORD(lpici->lpVerb), TRUE, &mii) && mii.dwItemData)
            {
                /* launch item with specified app */
                COpenWithList::SApp *pApp = (COpenWithList::SApp*)mii.dwItemData;
                COpenWithList::Execute(pApp, m_wszPath);
                hr = S_OK;
            }
        }
    }

    return hr;
}

HRESULT WINAPI
COpenWithMenu::GetCommandString(UINT_PTR idCmd, UINT uType,
                                UINT* pwReserved, LPSTR pszName, UINT cchMax )
{
    TRACE("%p %lu %u %p %p %u\n", this,
          idCmd, uType, pwReserved, pszName, cchMax );

    const SIZE_T idChooseApp = m_idCmdLast;
    if (m_idCmdFirst + idCmd == idChooseApp)
        return SHELL_GetCommandStringImpl(0, uType, pszName, cchMax, g_VerbMap);

    return E_NOTIMPL;
}

HRESULT
WINAPI
COpenWithMenu::HandleMenuMsg(
    _In_ UINT uMsg,
    _In_ WPARAM wParam,
    _In_ LPARAM lParam)
{
    if (!lParam || !m_hSubMenu)
        return E_NOTIMPL;

    if (uMsg == WM_MEASUREITEM)
    {
        MEASUREITEMSTRUCT *measure = reinterpret_cast<MEASUREITEMSTRUCT*>(lParam);
        if (measure->CtlType != ODT_MENU || measure->itemID < m_idCmdFirst || measure->itemID >= m_idCmdLast)
            return E_NOTIMPL;
        ShellMeasureMenuIcon(measure);
        return S_OK;
    }

    if (uMsg == WM_DRAWITEM)
    {
        const DRAWITEMSTRUCT *draw = reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
        if (draw->CtlType != ODT_MENU || (HMENU)draw->hwndItem != m_hSubMenu)
            return E_NOTIMPL;

        for (UINT i = 0; i < m_pAppList->GetCount(); i++)
        {
            const COpenWithList::SApp *app = m_pAppList->GetList() + i;
            if (draw->itemData == reinterpret_cast<ULONG_PTR>(app) && app->hIcon)
            {
                ShellDrawMenuIcon(draw, app->hIcon);
                return S_OK;
            }
        }
    }
    return E_NOTIMPL;
}

HRESULT WINAPI
COpenWithMenu::Initialize(PCIDLIST_ABSOLUTE pidlFolder,
                          IDataObject *pdtobj,
                          HKEY hkeyProgID)
{
    LPCITEMIDLIST pidlFolder2;
    LPCITEMIDLIST pidlChild;

    TRACE("This %p\n", this);

    if (pdtobj == NULL)
        return E_INVALIDARG;

    CDataObjectHIDA pida(pdtobj);
    if (FAILED(pida.hr()))
    {
        ERR("pdtobj->GetData failed with 0x%x\n", pida.hr());
        return pida.hr();
    }

    ASSERT(pida->cidl >= 1);

    pidlFolder2 = HIDA_GetPIDLFolder(pida);
    pidlChild = HIDA_GetPIDLItem(pida, 0);

    if (!_ILIsValue(pidlChild))
    {
        TRACE("pidl is not a file\n");
        return E_FAIL;
    }

    CComHeapPtr<ITEMIDLIST> pidl(ILCombine(pidlFolder2, pidlChild));
    if (!pidl)
    {
        ERR("no mem\n");
        return E_OUTOFMEMORY;
    }

    if (!SHGetPathFromIDListW(pidl, m_wszPath))
    {
        ERR("SHGetPathFromIDListW failed\n");
        return E_FAIL;
    }

    TRACE("szPath %s\n", debugstr_w(m_wszPath));

    LPCWSTR pwszExt = PathFindExtensionW(m_wszPath);
    if (PathIsExeW(pwszExt) || !_wcsicmp(pwszExt, L".lnk"))
    {
        TRACE("file is a executable or shortcut\n");
        return E_FAIL;
    }

    return S_OK;
}

HRESULT WINAPI
SHOpenWithDialog(HWND hwndParent, const OPENASINFO *poainfo)
{
    if (!poainfo)
        return E_POINTER;
    InitCommonControls();
    COpenWithDialog dialog(*poainfo);
    return dialog.Show(hwndParent);
}
