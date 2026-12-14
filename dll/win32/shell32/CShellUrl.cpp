/*
 * PROJECT:     shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Address bar text and ID list parsing and execution
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"

WINE_DEFAULT_DEBUG_CHANNEL(shell);

EXTERN_C const CLSID CLSID_ShellUrl =
    { 0x4bec2015, 0xbfa1, 0x42fa, { 0x9c, 0x0c, 0x59, 0x43, 0x1b, 0xbe, 0x88, 0x0e } };

/* ParseFromOutsideSource flags */
#define SHURLPF_NOUI            0x01    /* No message boxes */
#define SHURLPF_URLONLY         0x02    /* Skip the shell namespace parsing */
#define SHURLPF_NOURL           0x04    /* No URL fallback */
#define SHURLPF_NOPROGRAMS      0x08    /* Do not search App Paths and PATH */
#define SHURLPF_AUTOCORRECT     0x10    /* Fix up mistyped web URLs */
#define SHURLPF_PREFERFOLDERS   0x40    /* Bind URLs as folders where possible */
#define SHURLPF_IGNORENORUN     0x80    /* Programs run even under the NoRun policy */

/* m_uUrlType values */
#define SHURL_TYPE_SHELL        1
#define SHURL_TYPE_URL          2

/* Execute flag and the matching ShellExecuteEx mask bit */
#define SHURLEF_SEPARATEVDM     0x01
#define SHURL_SEE_SEPARATEVDM   0x00020000

/* Navigation flags sent with every navigation, plus the tab placement */
#define SHURL_NAV_FROMADDRESS   0x0010
#define SHURL_NAV_NEWTAB        0x0800
#define SHURL_NAV_BACKGROUND    0x1000

static const WCHAR c_szAddressBandKey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Band\\Address";

struct SHURL_ASYNCPARSE
{
    HWND hwndNotify;
    PWSTR pszText;
    CShellUrl *psu;
    DWORD dwParseFlags;
};

static const ITEMIDLIST s_idlDesktop = { { 0 } };

/* Not in the public shlwapi header, exported by ordinal */
EXTERN_C
HRESULT
WINAPI
UrlFixupW(
    _In_ PCWSTR pszUrl,
    _Out_writes_(cchMax) PWSTR pszFixed,
    _In_ DWORD cchMax);

/* Schemes newer than the shlwapi scheme table, numbered like URL_SCHEME */
#define SHURL_SCHEME_SEARCH_MS      24
#define SHURL_SCHEME_SEARCH         25
#define SHURL_SCHEME_KNOWNFOLDER    26

/* First ID of an ID list rooted at a namespace junction */
#define SHURL_ID_ROOTED             0x1E

static
INT
ShellUrlGetScheme(
    _In_ PCWSTR pszUrl)
{
    static const struct
    {
        PCWSTR pszName;
        INT iScheme;
    } c_rgExtraSchemes[] =
    {
        { L"search-ms", SHURL_SCHEME_SEARCH_MS },
        { L"search", SHURL_SCHEME_SEARCH },
        { L"knownfolder", SHURL_SCHEME_KNOWNFOLDER },
    };
    PARSEDURLW pu = { sizeof(pu) };
    UINT i;

    if (FAILED(ParseURLW(pszUrl, &pu)))
        return URL_SCHEME_INVALID;

    if (pu.nScheme == URL_SCHEME_UNKNOWN)
    {
        for (i = 0; i < _countof(c_rgExtraSchemes); i++)
        {
            if (wcslen(c_rgExtraSchemes[i].pszName) == pu.cchProtocol &&
                !StrCmpNIW(pu.pszProtocol, c_rgExtraSchemes[i].pszName, pu.cchProtocol))
            {
                return c_rgExtraSchemes[i].iScheme;
            }
        }
    }
    return (INT)pu.nScheme;
}

static
BOOL
ShellUrlIsRooted(
    _In_ PCIDLIST_ABSOLUTE pidl)
{
    return pidl->mkid.cb != 0 && pidl->mkid.abID[0] == SHURL_ID_ROOTED;
}

static
BOOL
ShellUrlCanUseShellParsing()
{
    static LONG s_lState = -1;

    if (s_lState == -1)
        s_lState = SHRegGetBoolUSValueW(c_szAddressBandKey, L"UseShellParsing", FALSE, TRUE);
    return s_lState != 0;
}

static
BOOL
ShellUrlIsDotDot(
    _In_ PCWSTR psz)
{
    return psz[0] == L'.' && psz[1] == L'.' && (psz[2] == UNICODE_NULL || psz[2] == L'\\');
}

static
HRESULT
ShellUrlSetString(
    _Inout_ PWSTR *ppsz,
    _In_opt_ PCWSTR pszNew)
{
    PWSTR pszCopy = NULL;

    if (pszNew)
    {
        pszCopy = StrDupW(pszNew);
        if (!pszCopy)
            return E_OUTOFMEMORY;
    }

    LocalFree(*ppsz);
    *ppsz = pszCopy;
    return S_OK;
}

static
DWORD
ShellUrlGetAttributes(
    _In_ PCIDLIST_ABSOLUTE pidl,
    _In_ DWORD dwWanted)
{
    CComPtr<IShellFolder> psf;
    PCUITEMID_CHILD pidlChild;
    DWORD dwAttributes = dwWanted;

    if (FAILED(SHBindToParent(pidl, IID_PPV_ARG(IShellFolder, &psf), &pidlChild)))
        return 0;
    if (FAILED(psf->GetAttributesOf(1, &pidlChild, &dwAttributes)))
        return 0;
    return dwAttributes & dwWanted;
}

static
BOOL
ShellUrlIsFilePidl(
    _In_ PCIDLIST_ABSOLUTE pidl)
{
    WCHAR szPath[MAX_PATH];

    if (FAILED(SHGetNameAndFlagsW(pidl, SHGDN_FORPARSING, szPath, _countof(szPath), NULL)))
        return FALSE;
    return PathGetDriveNumberW(szPath) >= 0 || PathIsUNCW(szPath);
}

static
INT
CALLBACK
ShellUrlFreeDpaPidl(
    _In_ PVOID p,
    _In_opt_ PVOID pData)
{
    UNREFERENCED_PARAMETER(pData);
    ILFree((PIDLIST_ABSOLUTE)p);
    return TRUE;
}

CShellUrl::CShellUrl() :
    m_pszUrl(NULL),
    m_pszDisplayName(NULL),
    m_pszArgs(NULL),
    m_pidl(NULL),
    m_uUrlType(0),
    m_dwParseFlags(0),
    m_pcmc(NULL),
    m_pidlWorkingDir(NULL),
    m_hdpaPath(NULL),
    m_hwndMessageParent(NULL),
    m_hrParse(S_OK),
    m_iRequestID(0),
    m_dwNavFlags(0)
{
}

CShellUrl::~CShellUrl()
{
    Reset();
    ILFree(m_pidlWorkingDir);
    if (m_hdpaPath)
        DPA_DestroyCallback(m_hdpaPath, ShellUrlFreeDpaPidl, NULL);
    if (m_pcmc)
        m_pcmc->Release();
}

VOID
CShellUrl::Reset()
{
    ILFree(m_pidl);
    m_pidl = NULL;
    ShellUrlSetString(&m_pszUrl, NULL);
    ShellUrlSetString(&m_pszArgs, NULL);
    ShellUrlSetString(&m_pszDisplayName, NULL);
    m_uUrlType = 0;
}

HRESULT
CShellUrl::CopyFrom(
    _In_ const CShellUrl *pOther)
{
    HRESULT hr;

    m_uUrlType = pOther->m_uUrlType;
    m_dwParseFlags = pOther->m_dwParseFlags;
    m_hwndMessageParent = pOther->m_hwndMessageParent;
    m_iRequestID = pOther->m_iRequestID;
    m_dwNavFlags = pOther->m_dwNavFlags;

    hr = ShellUrlSetString(&m_pszUrl, pOther->m_pszUrl);
    if (SUCCEEDED(hr))
        hr = ShellUrlSetString(&m_pszDisplayName, pOther->m_pszDisplayName);
    if (SUCCEEDED(hr))
        hr = ShellUrlSetString(&m_pszArgs, pOther->m_pszArgs);
    if (SUCCEEDED(hr))
        hr = StorePidl(pOther->m_pidl);
    if (SUCCEEDED(hr))
        hr = SetCurrentWorkingDir(pOther->m_pidlWorkingDir);

    for (int i = 0; SUCCEEDED(hr) && pOther->m_hdpaPath && i < DPA_GetPtrCount(pOther->m_hdpaPath);
         i++)
    {
        hr = AddPath((PCIDLIST_ABSOLUTE)DPA_FastGetPtr(pOther->m_hdpaPath, i));
    }

    return SUCCEEDED(hr) ? S_OK : hr;
}

/* A cancelled parse stops at the next step */
HRESULT
CShellUrl::CheckCancel()
{
    if (m_pcmc && m_pcmc->TestCancel() == RPC_E_CALL_CANCELED)
        return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    return S_OK;
}

HRESULT
CShellUrl::StoreUrl(
    _In_opt_ PCWSTR pszUrl,
    _In_ UINT uUrlType)
{
    m_uUrlType = uUrlType;
    return ShellUrlSetString(&m_pszUrl, pszUrl);
}

HRESULT
CShellUrl::StorePidl(
    _In_opt_ PCIDLIST_ABSOLUTE pidl)
{
    PIDLIST_ABSOLUTE pidlCopy = NULL;

    if (pidl)
    {
        pidlCopy = ILClone(pidl);
        if (!pidlCopy)
            return E_OUTOFMEMORY;
    }

    ILFree(m_pidl);
    m_pidl = pidlCopy;
    return m_pidl ? S_OK : E_FAIL;
}

/* File system items show their path, everything else its address bar name */
HRESULT
CShellUrl::BuildUrl(
    _In_ PCIDLIST_ABSOLUTE pidl)
{
    WCHAR szName[INTERNET_MAX_URL_LENGTH];
    HRESULT hr;

    if (ShellUrlIsFilePidl(pidl))
    {
        hr = SHGetNameAndFlagsW(pidl, SHGDN_FORPARSING, szName, _countof(szName), NULL);
        if (SUCCEEDED(hr) && szName[0] == L':' && szName[1] == L':' && szName[2] == L'{')
            hr = SHGetNameAndFlagsW(pidl, SHGDN_NORMAL, szName, _countof(szName), NULL);
    }
    else
    {
        hr = SHGetNameAndFlagsW(pidl, SHGDN_FORPARSING | SHGDN_FORADDRESSBAR, szName,
                                _countof(szName), NULL);
    }

    if (SUCCEEDED(hr))
        hr = ShellUrlSetString(&m_pszUrl, szName);
    if (SUCCEEDED(hr) && !m_pszUrl)
        hr = E_OUTOFMEMORY;
    if (FAILED(hr))
        ShellUrlSetString(&m_pszUrl, NULL);
    return hr;
}

HRESULT
CShellUrl::ParseNameToPidl(
    _In_ PCWSTR pszName)
{
    PIDLIST_ABSOLUTE pidl;
    HRESULT hr = CheckCancel();

    if (FAILED(hr))
        return hr;

    hr = SHParseDisplayName(pszName, NULL, &pidl, 0, NULL);
    if (SUCCEEDED(hr))
    {
        hr = StorePidl(pidl);
        ILFree(pidl);
    }
    return hr;
}

/* "C:" alone means the root of that drive */
HRESULT
CShellUrl::ParseDrive(
    _In_ PCWSTR pszText)
{
    WCHAR szRoot[4];

    if (PathGetDriveNumberW(pszText) < 0 || pszText[2] != UNICODE_NULL)
        return E_FAIL;

    StringCchPrintfW(szRoot, _countof(szRoot), L"%c:\\", pszText[0]);
    return ParseNameToPidl(szRoot);
}

/* Parses text relative to a folder; only the current folder may start with ".." */
HRESULT
CShellUrl::ParseUnder(
    _In_ PCIDLIST_ABSOLUTE pidlBase,
    _In_ PCWSTR pszText,
    _In_ BOOL fAllowParent)
{
    HRESULT hr = CheckCancel();

    if (FAILED(hr))
        return hr;
    if (!fAllowParent && ShellUrlIsDotDot(pszText))
        return E_INVALIDARG;

    return ParseSegments(pidlBase, pszText);
}

/* Walks the text one name at a time, matching parsing names and display names */
HRESULT
CShellUrl::ParseSegments(
    _In_ PCIDLIST_ABSOLUTE pidlBase,
    _In_ PCWSTR pszText)
{
    CComPtr<IShellFolder> psf;
    CComPtr<IEnumIDList> penum;
    PITEMID_CHILD pidlChild;
    HRESULT hr = CheckCancel();

    if (FAILED(hr))
        return HRESULT_FROM_WIN32(ERROR_CANCELLED);

    while (*pszText == L'\\')
        pszText++;

    if (!*pszText)
        return StorePidl(pidlBase);

    if (ShellUrlIsDotDot(pszText))
    {
        PIDLIST_ABSOLUTE pidlParent = ILClone(pidlBase);

        if (!pidlParent)
            return E_OUTOFMEMORY;

        hr = E_FAIL;
        if (!ILIsEmpty(pidlParent) && ILRemoveLastID(pidlParent))
            hr = ParseSegments(pidlParent, pszText + 2);
        ILFree(pidlParent);
        return hr;
    }

    if (ILIsEmpty(pidlBase))
        hr = SHGetDesktopFolder(&psf);
    else
        hr = SHBindToObject(NULL, pidlBase, NULL, IID_PPV_ARG(IShellFolder, &psf));
    if (FAILED(hr))
        return hr;

    /* The folder may take the rest in one go */
    hr = psf->ParseDisplayName((m_dwParseFlags & SHURLPF_NOUI) ? NULL : m_hwndMessageParent,
                               NULL, (PWSTR)pszText, NULL, (PIDLIST_RELATIVE *)&pidlChild, NULL);
    if (SUCCEEDED(hr))
    {
        PIDLIST_ABSOLUTE pidlFull = ILCombine(pidlBase, pidlChild);

        ILFree(pidlChild);
        if (!pidlFull)
            return E_OUTOFMEMORY;
        hr = StorePidl(pidlFull);
        ILFree(pidlFull);
        return hr;
    }

    hr = psf->EnumObjects(NULL, SHCONTF_FOLDERS | SHCONTF_NONFOLDERS | SHCONTF_INCLUDEHIDDEN |
                          SHCONTF_FASTITEMS, &penum);
    if (hr != S_OK)
        return E_FAIL;

    hr = E_FAIL;
    while (FAILED(hr) && SUCCEEDED(CheckCancel()) && penum->Next(1, &pidlChild, NULL) == S_OK)
    {
        static const DWORD s_rgdwNameFlags[] =
        {
            SHGDN_FORPARSING,
            SHGDN_FORPARSING | SHGDN_INFOLDER,
            SHGDN_INFOLDER,
        };

        for (UINT i = 0; FAILED(hr) && i < _countof(s_rgdwNameFlags); i++)
        {
            STRRET str;
            WCHAR szName[MAX_PATH];
            size_t cchName;

            if (FAILED(psf->GetDisplayNameOf(pidlChild, s_rgdwNameFlags[i], &str)) ||
                FAILED(StrRetToBufW(&str, pidlChild, szName, _countof(szName))))
            {
                continue;
            }

            /* A drive's "C:\" also matches a typed "C:" */
            cchName = wcslen(szName);
            if (cchName > 1 && szName[cchName - 1] == L'\\')
                szName[--cchName] = UNICODE_NULL;

            if (cchName && !StrCmpNIW(pszText, szName, (int)cchName) &&
                (pszText[cchName] == UNICODE_NULL || pszText[cchName] == L'\\'))
            {
                PIDLIST_ABSOLUTE pidlFull = ILCombine(pidlBase, pidlChild);

                if (pidlFull)
                {
                    hr = ParseSegments(pidlFull, pszText + cchName);
                    ILFree(pidlFull);
                }
            }
        }

        ILFree(pidlChild);
    }

    if (FAILED(CheckCancel()))
        hr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
    return hr;
}

/* "\folder" is relative to the root of the current folder's drive */
HRESULT
CShellUrl::ParseDriveRoot(
    _In_ PCWSTR pszText)
{
    WCHAR szPath[MAX_PATH];

    if (!m_pidlWorkingDir ||
        FAILED(SHGetNameAndFlagsW(m_pidlWorkingDir, SHGDN_FORPARSING, szPath, _countof(szPath),
                                  NULL)) ||
        !PathStripToRootW(szPath))
    {
        return E_FAIL;
    }

    if (!PathAppendW(szPath, pszText))
        return E_FAIL;
    return ParseNameToPidl(szPath);
}

/* The folders AddPath collected are searched in order */
HRESULT
CShellUrl::ParseSearchPath(
    _In_ PCWSTR pszText)
{
    HRESULT hr = E_FAIL;

    for (int i = 0; FAILED(hr) && m_hdpaPath && i < DPA_GetPtrCount(m_hdpaPath); i++)
    {
        PCIDLIST_ABSOLUTE pidl = (PCIDLIST_ABSOLUTE)DPA_FastGetPtr(m_hdpaPath, i);

        if (pidl)
            hr = ParseUnder(pidl, pszText, FALSE);
        if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED))
            break;
    }
    return hr;
}

/* A program name, from App Paths or the search path, with its arguments split off */
HRESULT
CShellUrl::ParseProgram(
    _In_ PCWSTR pszText)
{
    WCHAR szProgram[MAX_PATH];
    WCHAR szKey[MAX_PATH + 64];
    WCHAR szFound[MAX_PATH];
    DWORD cbFound = sizeof(szFound);
    PCWSTR pszArgs;
    HRESULT hr = CheckCancel();

    if (FAILED(hr))
        return hr;
    if (m_dwParseFlags & SHURLPF_NOPROGRAMS)
        return E_FAIL;

    StringCchCopyW(szProgram, _countof(szProgram), pszText);
    PathRemoveArgsW(szProgram);
    pszArgs = pszText + wcslen(szProgram);
    PathAddExtensionW(szProgram, L".exe");
    StringCchPrintfW(szKey, _countof(szKey),
                     L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\%s", szProgram);

    if (SHRegGetValueW(HKEY_CURRENT_USER, szKey, NULL, SRRF_RT_REG_SZ, NULL, szFound,
                       &cbFound) == ERROR_SUCCESS ||
        (cbFound = sizeof(szFound),
         SHRegGetValueW(HKEY_LOCAL_MACHINE, szKey, NULL, SRRF_RT_REG_SZ, NULL, szFound,
                        &cbFound) == ERROR_SUCCESS))
    {
        hr = ParseNameToPidl(szFound);
        if (SUCCEEDED(hr))
            ShellUrlSetString(&m_pszArgs, pszArgs);
        return hr;
    }

    /* Grow the program part one space at a time until it names a file */
    for (PCWSTR pszEnd = pszText; SUCCEEDED(CheckCancel()); )
    {
        PCWSTR pszSpace = wcschr(pszEnd, L' ');
        size_t cch = pszSpace ? (size_t)(pszSpace - pszText) : wcslen(pszText);

        if (cch && cch < _countof(szProgram))
        {
            StringCchCopyNW(szProgram, _countof(szProgram), pszText, cch);
            PathUnquoteSpacesW(szProgram);
            if (PathFindOnPathExW(szProgram, NULL, WHICH_DEFAULT) &&
                SUCCEEDED(ParseNameToPidl(szProgram)) &&
                !(ShellUrlGetAttributes(m_pidl, SFGAO_FOLDER | SFGAO_FILESYSTEM) & SFGAO_FOLDER))
            {
                ShellUrlSetString(&m_pszArgs, pszText + cch);
                return S_OK;
            }
            StorePidl(NULL);
        }

        if (!pszSpace)
            break;
        pszEnd = pszSpace + 1;
    }

    return SUCCEEDED(CheckCancel()) ? E_FAIL : HRESULT_FROM_WIN32(ERROR_CANCELLED);
}

HRESULT
CShellUrl::ParseAsUrl(
    _In_ PCWSTR pszText,
    _In_ BOOL fPreferFolders)
{
    WCHAR szUrl[INTERNET_MAX_URL_LENGTH];
    DWORD cchUrl = _countof(szUrl);
    CComPtr<IBindCtx> pbc;
    PIDLIST_ABSOLUTE pidl;
    HRESULT hr = CheckCancel();

    if (FAILED(hr))
        return hr;

    if (ShellUrlGetScheme(pszText) != URL_SCHEME_INVALID)
        hr = StringCchCopyW(szUrl, _countof(szUrl), pszText);
    else
        hr = UrlApplySchemeW(pszText, szUrl, &cchUrl, URL_APPLY_GUESSSCHEME | URL_APPLY_GUESSFILE);
    if (hr != S_OK)
        return FAILED(hr) ? hr : E_FAIL;

    cchUrl = _countof(szUrl);
    hr = UrlCanonicalizeW(szUrl, szUrl, &cchUrl, URL_DONT_SIMPLIFY);
    if (FAILED(hr))
        return hr;

    StoreUrl(szUrl, SHURL_TYPE_URL);
    ShellUrlSetString(&m_pszDisplayName, szUrl);

    if (fPreferFolders)
        BindCtx_RegisterObjectParam(NULL, (LPOLESTR)L"Parse Prefer Folder Browsing", NULL, &pbc);

    hr = SHParseDisplayName(szUrl, pbc, &pidl, 0, NULL);
    if (FAILED(hr) && pbc)
        hr = SHParseDisplayName(szUrl, NULL, &pidl, 0, NULL);
    if (SUCCEEDED(hr))
    {
        StorePidl(pidl);
        ILFree(pidl);
    }
    return hr;
}

VOID
CShellUrl::ReportNotFound(
    _In_ PCWSTR pszText)
{
    if (!(m_dwParseFlags & SHURLPF_NOUI))
    {
        ShellMessageBoxW(shell32_hInstance, m_hwndMessageParent,
                         MAKEINTRESOURCEW(IDS_SHURL_NOTFOUND), MAKEINTRESOURCEW(IDS_SHURL_TITLE),
                         MB_OK | MB_ICONERROR, pszText);
    }
}

STDMETHODIMP
CShellUrl::ParseFromOutsideSource(
    _In_ PCWSTR pszUrl,
    _In_ DWORD dwParseFlags)
{
    PWSTR pszText;
    BOOL fNoRun;
    BOOL fTryUrl = FALSE;
    BOOL fReported = FALSE;
    int iScheme;
    HRESULT hr = E_FAIL;

    m_dwParseFlags = dwParseFlags;
    fNoRun = !(dwParseFlags & SHURLPF_IGNORENORUN) && SHRestricted(REST_NORUN);

    if (!pszUrl || !*pszUrl)
        return E_FAIL;

    pszText = (PWSTR)LocalAlloc(LPTR, INTERNET_MAX_URL_LENGTH * sizeof(WCHAR));
    if (!pszText)
        return E_OUTOFMEMORY;

    Reset();
    if (!StrCmpNIW(pszUrl, L"vnd.ms.radio:", 13))
        StringCchCopyW(pszText, INTERNET_MAX_URL_LENGTH, pszUrl + 13);
    else
        SHExpandEnvironmentStringsW(pszUrl, pszText, INTERNET_MAX_URL_LENGTH);
    PathRemoveBlanksW(pszText);
    ShellUrlSetString(&m_pszDisplayName, pszText);

    iScheme = ShellUrlGetScheme(pszText);
    if ((dwParseFlags & SHURLPF_AUTOCORRECT) &&
        (iScheme == URL_SCHEME_HTTP || iScheme == URL_SCHEME_FTP || iScheme == URL_SCHEME_HTTPS))
    {
        UrlFixupW(pszText, pszText, INTERNET_MAX_URL_LENGTH);
    }

    if (iScheme == URL_SCHEME_FILE && !fNoRun)
        hr = ParseNameToPidl(pszText);
    if (FAILED(hr) && iScheme != URL_SCHEME_FILE)
        hr = ParseDrive(pszText);

    if (FAILED(hr) && !(iScheme == URL_SCHEME_FILE && fNoRun))
    {
        BOOL fShellName = (iScheme == URL_SCHEME_UNKNOWN || iScheme == URL_SCHEME_SHELL ||
                           iScheme == SHURL_SCHEME_KNOWNFOLDER || iScheme == URL_SCHEME_INVALID);

        if (fShellName && !(dwParseFlags & SHURLPF_URLONLY) && ShellUrlCanUseShellParsing())
        {
            if (PathIsUNCW(pszText))
            {
                hr = ParseNameToPidl(pszText);
            }
            else
            {
                fTryUrl = TRUE;

                /* Absolute names, then the namespace from the desktop down */
                hr = ParseNameToPidl(pszText);
                if (FAILED(hr) && hr != HRESULT_FROM_WIN32(ERROR_CANCELLED))
                    hr = ParseUnder(&s_idlDesktop, pszText, FALSE);

                if (FAILED(hr) && pszText[0] == L'\\')
                {
                    fTryUrl = FALSE;
                    hr = ParseDriveRoot(pszText);
                }
                else if (FAILED(hr) && hr != HRESULT_FROM_WIN32(ERROR_CANCELLED))
                {
                    if (m_pidlWorkingDir)
                        hr = ParseUnder(m_pidlWorkingDir, pszText, TRUE);
                    if (FAILED(hr) && hr != HRESULT_FROM_WIN32(ERROR_CANCELLED))
                        hr = ParseSearchPath(pszText);
                    if (FAILED(hr) && hr != HRESULT_FROM_WIN32(ERROR_CANCELLED))
                        hr = ParseProgram(pszText);
                }
            }

            /* Names that only exist as web addresses fall back to the URL parse */
            if (FAILED(hr) && !fTryUrl && !fNoRun && SUCCEEDED(CheckCancel()))
            {
                ReportNotFound(pszText);
                fReported = TRUE;
            }
        }
        else if (iScheme == SHURL_SCHEME_SEARCH_MS || iScheme == SHURL_SCHEME_SEARCH)
        {
            dwParseFlags |= SHURLPF_PREFERFOLDERS;
            fTryUrl = TRUE;
            hr = S_FALSE;
        }
        else if (iScheme != URL_SCHEME_FILE)
        {
            fTryUrl = TRUE;
        }
    }

    if (hr != S_OK && fTryUrl && !fReported && !(dwParseFlags & SHURLPF_NOURL) &&
        SUCCEEDED(CheckCancel()))
    {
        /* Start again from the text as typed */
        SHExpandEnvironmentStringsW(pszUrl, pszText, INTERNET_MAX_URL_LENGTH);
        PathRemoveBlanksW(pszText);
        hr = ParseAsUrl(pszText, (dwParseFlags & SHURLPF_PREFERFOLDERS) != 0);

        if (fNoRun && SUCCEEDED(hr))
        {
            iScheme = ShellUrlGetScheme(m_pszUrl);
            if (iScheme != URL_SCHEME_SHELL && iScheme != SHURL_SCHEME_KNOWNFOLDER &&
                iScheme != URL_SCHEME_FILE && iScheme != URL_SCHEME_UNKNOWN &&
                iScheme != URL_SCHEME_INVALID)
            {
                fNoRun = FALSE;
            }
        }
    }

    if (SUCCEEDED(CheckCancel()))
    {
        iScheme = ShellUrlGetScheme(pszText);
        if (fNoRun && (iScheme == URL_SCHEME_FILE || iScheme == URL_SCHEME_INVALID ||
                       iScheme == URL_SCHEME_UNKNOWN))
        {
            if (!(dwParseFlags & SHURLPF_NOUI))
            {
                ShellMessageBoxW(shell32_hInstance, m_hwndMessageParent,
                                 MAKEINTRESOURCEW(IDS_SHURL_RESTRICTED),
                                 MAKEINTRESOURCEW(IDS_SHURL_TITLE), MB_OK | MB_ICONERROR, pszText);
            }
            hr = HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED);
            Reset();
        }
        else if (FAILED(hr) && !fReported && hr != HRESULT_FROM_WIN32(ERROR_CANCELLED))
        {
            ReportNotFound(pszText);
        }
    }
    else
    {
        hr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
    }

    LocalFree(pszText);
    return hr;
}

STDMETHODIMP
CShellUrl::GetUrl(
    _Out_writes_opt_(cchUrl) PWSTR pszUrl,
    _In_ UINT cchUrl)
{
    HRESULT hr = S_OK;

    if (!m_pszUrl)
        hr = m_pidl ? BuildUrl(m_pidl) : E_FAIL;

    if (SUCCEEDED(hr) && pszUrl)
        StringCchCopyW(pszUrl, cchUrl, m_pszUrl);
    return hr;
}

STDMETHODIMP
CShellUrl::SetUrl(
    _In_ PCWSTR pszUrl,
    _In_ UINT uUrlType)
{
    Reset();
    return StoreUrl(pszUrl, uUrlType);
}

STDMETHODIMP
CShellUrl::GetDisplayName(
    _Out_writes_opt_(cchName) PWSTR pszName,
    _In_ UINT cchName)
{
    HRESULT hr = S_OK;

    if (!m_pszDisplayName)
    {
        if (m_pidl)
        {
            WCHAR szUrl[INTERNET_MAX_URL_LENGTH];

            hr = GetUrl(szUrl, _countof(szUrl));
            if (FAILED(hr))
                return hr;

            PathMakePrettyW(szUrl);
            hr = ShellUrlSetString(&m_pszDisplayName, szUrl);
        }
        else if (m_pszUrl)
        {
            hr = ShellUrlSetString(&m_pszDisplayName, m_pszUrl);
        }
        else
        {
            hr = E_FAIL;
        }

        if (FAILED(hr))
            return hr;
    }

    if (pszName && m_pszDisplayName)
        StringCchCopyW(pszName, cchName, m_pszDisplayName);
    return hr;
}

STDMETHODIMP
CShellUrl::GetPidl(
    _Outptr_opt_ PIDLIST_ABSOLUTE *ppidl)
{
    HRESULT hr = S_OK;

    if (ppidl)
        *ppidl = NULL;

    /* Only names and URLs can be turned into an ID list */
    if (!m_pidl)
    {
        if (m_uUrlType == SHURL_TYPE_SHELL || m_uUrlType == SHURL_TYPE_URL)
            hr = SHParseDisplayName(m_pszUrl, NULL, &m_pidl, 0, NULL);
        else
            hr = E_INVALIDARG;
        if (SUCCEEDED(hr) && !m_pidl)
            hr = E_FAIL;
    }

    if (ppidl)
    {
        if (!m_pidl)
            return E_FAIL;

        *ppidl = ILClone(m_pidl);
        if (!*ppidl)
            hr = E_OUTOFMEMORY;
    }
    return hr;
}

STDMETHODIMP
CShellUrl::SetPidl(
    _In_opt_ PCIDLIST_ABSOLUTE pidl)
{
    Reset();
    return StorePidl(pidl);
}

STDMETHODIMP
CShellUrl::SetPidlAndArgs(
    _In_opt_ PCIDLIST_ABSOLUTE pidl,
    _In_opt_ PCWSTR pszArgs)
{
    HRESULT hr = StorePidl(pidl);

    if (SUCCEEDED(hr) && pszArgs)
        hr = ShellUrlSetString(&m_pszArgs, pszArgs);
    return hr;
}

STDMETHODIMP_(PWSTR)
CShellUrl::GetArgs()
{
    return m_pszArgs ? StrDupW(m_pszArgs) : NULL;
}

/* Folders outside a rooted working folder are not searched */
STDMETHODIMP
CShellUrl::AddPath(
    _In_ PCIDLIST_ABSOLUTE pidl)
{
    PIDLIST_ABSOLUTE pidlCopy;

    if (m_pidlWorkingDir && ShellUrlIsRooted(m_pidlWorkingDir) &&
        !ILIsParent(m_pidlWorkingDir, pidl, FALSE))
    {
        return S_FALSE;
    }

    if (!m_hdpaPath)
    {
        m_hdpaPath = DPA_Create(1);
        if (!m_hdpaPath)
            return E_OUTOFMEMORY;
    }

    for (int i = 0; i < DPA_GetPtrCount(m_hdpaPath); i++)
    {
        if (ILIsEqual((PCIDLIST_ABSOLUTE)DPA_FastGetPtr(m_hdpaPath, i), pidl))
            return S_OK;
    }

    pidlCopy = ILClone(pidl);
    if (!pidlCopy)
        return E_OUTOFMEMORY;

    if (DPA_AppendPtr(m_hdpaPath, pidlCopy) < 0)
    {
        ILFree(pidlCopy);
        return E_OUTOFMEMORY;
    }
    return S_OK;
}

STDMETHODIMP_(void)
CShellUrl::SetCancelObject(
    _In_opt_ ICancelMethodCalls *pcmc)
{
    IUnknown_Set((IUnknown **)&m_pcmc, pcmc);
}

/* Runs on a pool thread; the result is posted back as AC_ParseComplete */
DWORD
WINAPI
CShellUrl::AsyncParseProc(
    _In_ PVOID pData)
{
    SHURL_ASYNCPARSE *pParse = (SHURL_ASYNCPARSE *)pData;
    CShellUrl *psu = pParse->psu;

    if (SUCCEEDED(CoInitialize(NULL)))
    {
        static const int s_rgcsidl[] = { CSIDL_DRIVES, CSIDL_PERSONAL, CSIDL_FAVORITES };
        UINT uMsg;

        psu->AddPath(&s_idlDesktop);
        for (UINT i = 0; i < _countof(s_rgcsidl); i++)
        {
            PIDLIST_ABSOLUTE pidl;

            if (SUCCEEDED(SHGetSpecialFolderLocation(NULL, s_rgcsidl[i], &pidl)) && pidl)
            {
                psu->AddPath(pidl);
                ILFree(pidl);
            }
        }

        psu->m_hrParse = psu->ParseFromOutsideSource(pParse->pszText, pParse->dwParseFlags);

        uMsg = RegisterWindowMessageA("AC_ParseComplete");
        if (uMsg)
        {
            psu->AddRef();
            if (!PostMessageW(pParse->hwndNotify, uMsg, (WPARAM)static_cast<IShellUrl *>(psu), 0))
                psu->Release();
        }

        CoUninitialize();
    }

    psu->Release();
    LocalFree(pParse->pszText);
    LocalFree(pParse);
    return 0;
}

STDMETHODIMP
CShellUrl::StartAsyncPathParse(
    _In_ HWND hwnd,
    _In_ PCWSTR pszUrl,
    _In_ DWORD dwParseFlags,
    _In_opt_ ICancelMethodCalls *pcmc)
{
    CComObject<CShellUrl> *pClone;
    SHURL_ASYNCPARSE *pParse;
    HRESULT hr;

    pParse = (SHURL_ASYNCPARSE *)LocalAlloc(LPTR, sizeof(*pParse));
    if (!pParse)
        return E_OUTOFMEMORY;

    hr = CComObject<CShellUrl>::CreateInstance(&pClone);
    if (SUCCEEDED(hr))
    {
        pClone->AddRef();
        pParse->psu = pClone;
        hr = pClone->CopyFrom(this);
    }

    if (SUCCEEDED(hr))
    {
        pClone->SetCancelObject(pcmc);
        pParse->hwndNotify = hwnd;
        pParse->dwParseFlags = dwParseFlags;
        pParse->pszText = StrDupW(pszUrl);
        hr = pParse->pszText ? S_OK : E_OUTOFMEMORY;
    }

    if (SUCCEEDED(hr))
    {
        if (QueueUserWorkItem(AsyncParseProc, pParse, WT_EXECUTELONGFUNCTION))
            return S_OK;
        hr = HRESULT_FROM_WIN32(GetLastError());
    }

    if (pParse->psu)
        pParse->psu->Release();
    LocalFree(pParse->pszText);
    LocalFree(pParse);
    return hr;
}

STDMETHODIMP
CShellUrl::GetParseResult()
{
    return m_hrParse;
}

STDMETHODIMP
CShellUrl::SetRequestID(
    _In_ int iRequestID)
{
    m_iRequestID = iRequestID;
    return S_OK;
}

STDMETHODIMP
CShellUrl::GetRequestID(
    _Out_ int *piRequestID)
{
    *piRequestID = m_iRequestID;
    return S_OK;
}

STDMETHODIMP
CShellUrl::SetNavFlags(
    _In_ BOOL fNewTab,
    _In_ BOOL fBackgroundTab)
{
    m_dwNavFlags = 0;
    if (fNewTab)
        m_dwNavFlags = SHURL_NAV_NEWTAB;
    if (fBackgroundTab)
        m_dwNavFlags |= SHURL_NAV_BACKGROUND;
    return S_OK;
}

STDMETHODIMP
CShellUrl::GetNavFlags(
    _Out_ DWORD *pdwNavFlags)
{
    *pdwNavFlags = m_dwNavFlags;
    return S_OK;
}

HRESULT
CShellUrl::ShellExec(
    _In_ DWORD dwSeeMask)
{
    SHELLEXECUTEINFOW sei = { sizeof(sei) };
    WCHAR szDir[MAX_PATH];

    if (m_pidlWorkingDir &&
        SUCCEEDED(SHGetNameAndFlagsW(m_pidlWorkingDir, SHGDN_FORPARSING, szDir, _countof(szDir),
                                     NULL)) &&
        (PathGetDriveNumberW(szDir) >= 0 || PathIsUNCW(szDir)))
    {
        sei.lpDirectory = szDir;
    }

    sei.fMask = dwSeeMask | SEE_MASK_INVOKEIDLIST | SEE_MASK_FLAG_NO_UI;
    sei.hwnd = m_hwndMessageParent;
    sei.lpIDList = m_pidl;
    sei.lpParameters = m_pszArgs;
    sei.nShow = SW_SHOWNORMAL;

    if (ShellExecuteExW(&sei))
        return S_OK;

    /* The user cancelling the launch is not an error */
    return (GetLastError() == ERROR_CANCELLED) ? S_OK : E_FAIL;
}

/* Programs and documents are launched, folders and URLs go to the navigation target */
STDMETHODIMP
CShellUrl::Execute(
    _In_ IShellNavigationTarget *pnt,
    _Out_opt_ BOOL *pfDidShellExec,
    _In_ DWORD dwExecFlags)
{
    LONG lNavFlags;

    if (!pnt)
        return E_INVALIDARG;

    if (m_pidl && ShellUrlCanUseShellParsing() &&
        !ShellUrlGetAttributes(m_pidl, SFGAO_FOLDER | SFGAO_BROWSABLE))
    {
        HRESULT hr;

        if (pfDidShellExec)
            *pfDidShellExec = TRUE;

        hr = ShellExec((dwExecFlags & SHURLEF_SEPARATEVDM) ? SHURL_SEE_SEPARATEVDM : 0);
        if (hr == S_OK)
            return hr;
    }

    if (pfDidShellExec)
        *pfDidShellExec = FALSE;

    lNavFlags = (LONG)(m_dwNavFlags | SHURL_NAV_FROMADDRESS);
    if (m_pidl)
        return pnt->NavigateToPidl(m_pidl, lNavFlags);
    return pnt->NavigateToUrl(m_pszUrl, lNavFlags);
}

STDMETHODIMP
CShellUrl::SetCurrentWorkingDir(
    _In_opt_ PCIDLIST_ABSOLUTE pidl)
{
    PIDLIST_ABSOLUTE pidlCopy = NULL;

    if (pidl)
    {
        pidlCopy = ILClone(pidl);
        if (!pidlCopy)
            return E_OUTOFMEMORY;
    }

    ILFree(m_pidlWorkingDir);
    m_pidlWorkingDir = pidlCopy;
    return S_OK;
}

STDMETHODIMP_(void)
CShellUrl::SetMessageBoxParent(
    _In_opt_ HWND hwnd)
{
    m_hwndMessageParent = hwnd;
}

STDMETHODIMP
CShellUrl::GetPidlNoGenerate(
    _Outptr_ PIDLIST_ABSOLUTE *ppidl)
{
    *ppidl = NULL;
    if (!m_pidl)
        return E_FAIL;

    *ppidl = ILClone(m_pidl);
    return *ppidl ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP_(DWORD)
CShellUrl::GetStandardParsingFlags(
    _In_ BOOL fConnectedToBrowser)
{
    DWORD dwFlags = 0;

    if (fConnectedToBrowser && !SHRegGetBoolUSValueW(c_szAddressBandKey, L"Use Path", FALSE, TRUE))
        dwFlags = SHURLPF_NOPROGRAMS;
    if (SHRegGetBoolUSValueW(c_szAddressBandKey, L"AutoCorrect", FALSE, TRUE))
        dwFlags |= SHURLPF_AUTOCORRECT;
    return dwFlags;
}
