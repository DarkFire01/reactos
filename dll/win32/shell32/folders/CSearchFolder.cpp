/*
 * PROJECT:     ReactOS shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     search-ms: namespace, results folder and search item factory
 */

#include "precomp.h"
#include "CSearchFolder.h"

WINE_DEFAULT_DEBUG_CHANNEL(shell);

const CLSID CLSID_SearchHome =
    {0x9343812e, 0x1c37, 0x4a49, {0xa1, 0x2e, 0x4b, 0x2d, 0x81, 0x0d, 0x95, 0x6b}};
const CLSID CLSID_SearchFolderItemFactory =
    {0x14010e02, 0xbbbd, 0x41f0, {0x88, 0xe3, 0xed, 0xa3, 0x71, 0x21, 0x65, 0x84}};
const IID IID_ISearchFolderItemFactory =
    {0xa0ffbc28, 0x5482, 0x4366, {0xbe, 0x27, 0x3e, 0x81, 0xe7, 0x8e, 0x06, 0xc2}};

/* Leaf view of the structured query condition object */
static const IID SHELL32_IID_ICondition =
    {0x0fc988d4, 0xc935, 0x4b97, {0xa9, 0x73, 0x46, 0x28, 0x2e, 0xa1, 0x75, 0xc8}};

struct DECLSPEC_NOVTABLE ISearchCondition : public IPersistStream
{
    STDMETHOD(GetConditionType)(_Out_ CONDITION_TYPE *pNodeType) = 0;
    STDMETHOD(GetSubConditions)(_In_ REFIID riid, _Outptr_ void **ppv) = 0;
    STDMETHOD(GetComparisonInfo)(_Outptr_opt_ LPWSTR *ppszPropertyName, _Out_opt_ CONDITION_OPERATION *pcop, _Out_opt_ PROPVARIANT *ppropvar) = 0;
};

/* System.ItemFolderPathDisplay */
static const GUID SHELL32_FmtidItemFolder =
    {0xe3e0584c, 0xb788, 0x4a5a, {0xbb, 0x20, 0x7f, 0x5a, 0x44, 0xc9, 0xac, 0xdd}};
#define SHELL32_PID_ITEMFOLDERPATHDISPLAY 6

#define SEARCH_URL_PREFIX       L"search-ms:"
#define SEARCH_URL_SIGNATURE    0x5355
#define SEARCH_RESULT_SIGNATURE 0x5253

#include <pshpack1.h>
typedef struct _SEARCH_URL_ITEM
{
    USHORT cb;
    USHORT Signature;
    WCHAR Url[1];
} SEARCH_URL_ITEM, *PSEARCH_URL_ITEM;

typedef struct _SEARCH_RESULT_ITEM
{
    USHORT cb;
    USHORT Signature;
    BYTE Target[1];
} SEARCH_RESULT_ITEM, *PSEARCH_RESULT_ITEM;
#include <poppack.h>

enum
{
    SEARCH_COL_NAME,
    SEARCH_COL_FOLDER,
    SEARCH_COL_SIZE,
    SEARCH_COL_TYPE,
    SEARCH_COL_MODIFIED,
    SEARCH_COL_COUNT
};

static const struct
{
    UINT TitleId;
    int Format;
    UINT Width;
    DWORD State;
} g_SearchColumns[SEARCH_COL_COUNT] =
{
    { IDS_SHV_COLUMN_NAME,     LVCFMT_LEFT,  25, SHCOLSTATE_TYPE_STR | SHCOLSTATE_ONBYDEFAULT },
    { IDS_SHV_COLUMN_LOCATION, LVCFMT_LEFT,  30, SHCOLSTATE_TYPE_STR | SHCOLSTATE_ONBYDEFAULT },
    { IDS_SHV_COLUMN_SIZE,     LVCFMT_RIGHT, 10, SHCOLSTATE_TYPE_INT | SHCOLSTATE_ONBYDEFAULT },
    { IDS_SHV_COLUMN_TYPE,     LVCFMT_LEFT,  15, SHCOLSTATE_TYPE_STR | SHCOLSTATE_ONBYDEFAULT },
    { IDS_SHV_COLUMN_MODIFIED, LVCFMT_LEFT,  15, SHCOLSTATE_TYPE_DATE | SHCOLSTATE_ONBYDEFAULT },
};

/* Parsed form of a search-ms: URL */
struct SEARCH_SPEC
{
    CStringW Query;
    CStringW DisplayName;
    CAtlArray<CStringW> Scopes;
};

static
int
SearchHexValue(
    _In_ WCHAR Char)
{
    if (Char >= L'0' && Char <= L'9')
        return Char - L'0';
    if (Char >= L'a' && Char <= L'f')
        return Char - L'a' + 10;
    if (Char >= L'A' && Char <= L'F')
        return Char - L'A' + 10;
    return -1;
}

static
VOID
SearchFlushBytes(
    _Inout_ CStringW &Out,
    _Inout_ CAtlArray<CHAR> &Bytes)
{
    int cch;

    if (Bytes.GetCount() == 0)
        return;

    cch = MultiByteToWideChar(CP_UTF8, 0, Bytes.GetData(), (int)Bytes.GetCount(), NULL, 0);
    if (cch > 0)
    {
        PWSTR Buffer = Out.GetBuffer(Out.GetLength() + cch) + Out.GetLength();
        MultiByteToWideChar(CP_UTF8, 0, Bytes.GetData(), (int)Bytes.GetCount(), Buffer, cch);
        Out.ReleaseBuffer(Out.GetLength() + cch);
    }
    Bytes.SetCount(0);
}

/* Percent decoding; escaped bytes form UTF-8 sequences */
static
CStringW
SearchUnescape(
    _In_reads_(cch) PCWSTR Text,
    _In_ SIZE_T cch)
{
    CStringW Out;
    CAtlArray<CHAR> Bytes;

    for (SIZE_T i = 0; i < cch; i++)
    {
        if (Text[i] == L'%' && i + 2 < cch)
        {
            int High = SearchHexValue(Text[i + 1]);
            int Low = SearchHexValue(Text[i + 2]);

            if (High >= 0 && Low >= 0)
            {
                Bytes.Add((CHAR)((High << 4) | Low));
                i += 2;
                continue;
            }
        }

        SearchFlushBytes(Out, Bytes);
        Out += (WCHAR)(Text[i]);
    }

    SearchFlushBytes(Out, Bytes);
    return Out;
}

static
VOID
SearchEscape(
    _Inout_ CStringW &Out,
    _In_ PCWSTR Text)
{
    static const WCHAR Hex[] = L"0123456789ABCDEF";
    CHAR Utf8[8];

    for (; *Text; Text++)
    {
        WCHAR Char = *Text;
        int cb;

        if ((Char >= L'a' && Char <= L'z') || (Char >= L'A' && Char <= L'Z') ||
            (Char >= L'0' && Char <= L'9') || wcschr(L"-_.~:\\", Char))
        {
            Out += (WCHAR)(Char);
            continue;
        }

        /* Keep surrogate pairs together so they encode as one code point */
        cb = WideCharToMultiByte(CP_UTF8, 0, Text, (IS_HIGH_SURROGATE(Char) && Text[1]) ? 2 : 1,
                                 Utf8, sizeof(Utf8), NULL, NULL);
        if (IS_HIGH_SURROGATE(Char) && Text[1])
            Text++;

        for (int i = 0; i < cb; i++)
        {
            Out += (WCHAR)(L'%');
            Out += (WCHAR)(Hex[((BYTE)Utf8[i]) >> 4]);
            Out += (WCHAR)(Hex[((BYTE)Utf8[i]) & 0xF]);
        }
    }
}

static
BOOL
SearchKeyIs(
    _In_reads_(cchKey) PCWSTR Key,
    _In_ SIZE_T cchKey,
    _In_ PCWSTR Name)
{
    return wcslen(Name) == cchKey && !_wcsnicmp(Key, Name, cchKey);
}

static
VOID
SearchHandleCrumb(
    _In_reads_(cch) PCWSTR Value,
    _In_ SIZE_T cch,
    _Inout_ SEARCH_SPEC &Spec)
{
    static const WCHAR Location[] = L"location:";
    const SIZE_T cchLocation = _countof(Location) - 1;
    CStringW Crumb;

    /* Anything after the first comma is crumb decoration */
    for (SIZE_T i = 0; i < cch; i++)
    {
        if (Value[i] == L',')
        {
            cch = i;
            break;
        }
    }

    Crumb = SearchUnescape(Value, cch);
    if (Crumb.GetLength() > (int)cchLocation && !_wcsnicmp(Crumb, Location, cchLocation))
        Spec.Scopes.Add(Crumb.Mid((int)cchLocation));
}

static
HRESULT
SearchSpecParse(
    _In_ PCWSTR pszUrl,
    _Inout_ SEARCH_SPEC &Spec)
{
    const SIZE_T cchPrefix = _countof(SEARCH_URL_PREFIX) - 1;
    PCWSTR Arg;

    if (_wcsnicmp(pszUrl, SEARCH_URL_PREFIX, cchPrefix))
        return E_INVALIDARG;

    for (Arg = pszUrl + cchPrefix; *Arg; )
    {
        PCWSTR End = wcschr(Arg, L'&');
        PCWSTR Equal;

        if (!End)
            End = Arg + wcslen(Arg);

        Equal = Arg;
        while (Equal < End && *Equal != L'=')
            Equal++;

        if (Equal < End)
        {
            SIZE_T cchKey = Equal - Arg;
            PCWSTR Value = Equal + 1;
            SIZE_T cchValue = End - Value;

            if (SearchKeyIs(Arg, cchKey, L"crumb"))
                SearchHandleCrumb(Value, cchValue, Spec);
            else if (SearchKeyIs(Arg, cchKey, L"query"))
                Spec.Query = SearchUnescape(Value, cchValue);
            else if (SearchKeyIs(Arg, cchKey, L"displayname"))
                Spec.DisplayName = SearchUnescape(Value, cchValue);
        }

        Arg = *End ? End + 1 : End;
    }

    return S_OK;
}

static
CStringW
SearchSpecTitle(
    _In_ const SEARCH_SPEC &Spec)
{
    CStringW Title;

    if (!Spec.DisplayName.IsEmpty())
        return Spec.DisplayName;

    if (Spec.Scopes.GetCount() == 0)
        return CStringW(L"Search Results");

    CStringW Scope = Spec.Scopes[0];
    PCWSTR Leaf = PathFindFileNameW(Scope);
    if (!Leaf || !*Leaf)
        Leaf = Scope;

    Title.Format(L"Search Results in %s", Leaf);
    return Title;
}

static
PITEMID_CHILD
SearchUrlItemCreate(
    _In_ PCWSTR pszUrl)
{
    SIZE_T cbUrl = (wcslen(pszUrl) + 1) * sizeof(WCHAR);
    SIZE_T cbItem = FIELD_OFFSET(SEARCH_URL_ITEM, Url) + cbUrl;
    PSEARCH_URL_ITEM pItem;

    if (cbItem > MAXUSHORT - sizeof(USHORT))
        return NULL;

    pItem = (PSEARCH_URL_ITEM)SHAlloc(cbItem + sizeof(USHORT));
    if (!pItem)
        return NULL;

    pItem->cb = (USHORT)cbItem;
    pItem->Signature = SEARCH_URL_SIGNATURE;
    CopyMemory(pItem->Url, pszUrl, cbUrl);
    *(USHORT UNALIGNED *)((PBYTE)pItem + cbItem) = 0;
    return (PITEMID_CHILD)pItem;
}

static
PCWSTR
SearchUrlItemGet(
    _In_opt_ PCUIDLIST_RELATIVE pidl)
{
    const SEARCH_URL_ITEM UNALIGNED *pItem = (const SEARCH_URL_ITEM UNALIGNED *)pidl;
    PIDHIDDENBLOCK pHidden;
    SIZE_T cbUrlItem;
    SIZE_T cchMax;

    if (!pidl || pItem->cb < FIELD_OFFSET(SEARCH_URL_ITEM, Url) + sizeof(WCHAR) ||
        pItem->Signature != SEARCH_URL_SIGNATURE)
    {
        return NULL;
    }

    /* Hidden blocks appended to the item come after the URL */
    cbUrlItem = pItem->cb;
    pHidden = ILFindFirstHiddenID((LPCITEMIDLIST)pidl);
    if (pHidden)
        cbUrlItem = (const BYTE *)pHidden - (const BYTE *)pItem;
    if (cbUrlItem < FIELD_OFFSET(SEARCH_URL_ITEM, Url) + sizeof(WCHAR))
        return NULL;

    cchMax = (cbUrlItem - FIELD_OFFSET(SEARCH_URL_ITEM, Url)) / sizeof(WCHAR);
    if (pItem->Url[cchMax - 1] != UNICODE_NULL)
        return NULL;
    return (PCWSTR)pItem->Url;
}

static
PITEMID_CHILD
SearchResultItemCreate(
    _In_ PCIDLIST_ABSOLUTE pidlTarget)
{
    SIZE_T cbTarget = ILGetSize(pidlTarget);
    SIZE_T cbItem = FIELD_OFFSET(SEARCH_RESULT_ITEM, Target) + cbTarget;
    PSEARCH_RESULT_ITEM pItem;

    if (cbItem > MAXUSHORT - sizeof(USHORT))
        return NULL;

    pItem = (PSEARCH_RESULT_ITEM)SHAlloc(cbItem + sizeof(USHORT));
    if (!pItem)
        return NULL;

    pItem->cb = (USHORT)cbItem;
    pItem->Signature = SEARCH_RESULT_SIGNATURE;
    CopyMemory(pItem->Target, pidlTarget, cbTarget);
    *(USHORT UNALIGNED *)((PBYTE)pItem + cbItem) = 0;
    return (PITEMID_CHILD)pItem;
}

static
PCIDLIST_ABSOLUTE
SearchResultItemGet(
    _In_opt_ PCUIDLIST_RELATIVE pidl)
{
    const SEARCH_RESULT_ITEM UNALIGNED *pItem = (const SEARCH_RESULT_ITEM UNALIGNED *)pidl;
    PCIDLIST_ABSOLUTE pidlTarget;

    if (!pidl || pItem->cb < FIELD_OFFSET(SEARCH_RESULT_ITEM, Target) + sizeof(USHORT) ||
        pItem->Signature != SEARCH_RESULT_SIGNATURE)
    {
        return NULL;
    }

    pidlTarget = (PCIDLIST_ABSOLUTE)pItem->Target;
    if (FIELD_OFFSET(SEARCH_RESULT_ITEM, Target) + ILGetSize(pidlTarget) > pItem->cb)
        return NULL;
    return pidlTarget;
}

HRESULT
SHELL32_ParseSearchUrl(
    _In_ PCWSTR pszUrl,
    _Outptr_ PIDLIST_ABSOLUTE *ppidl)
{
    SEARCH_SPEC Spec;
    CComHeapPtr<ITEMIDLIST> pidlHome;
    CComHeapPtr<ITEMID_CHILD> pidlItem;
    HRESULT hr;

    *ppidl = NULL;

    hr = SearchSpecParse(pszUrl, Spec);
    if (FAILED(hr))
        return hr;

    pidlHome.Attach(_ILCreateGuid(PT_GUID, CLSID_SearchHome, REGITEMORDER_DEFAULT));
    if (!pidlHome)
        return E_OUTOFMEMORY;

    pidlItem.Attach(SearchUrlItemCreate(pszUrl));
    if (!pidlItem)
        return E_OUTOFMEMORY;

    *ppidl = ILCombine(pidlHome, pidlItem);
    return *ppidl ? S_OK : E_OUTOFMEMORY;
}

/* Name filter built from the query text */
class CSearchMatcher
{
    CAtlArray<CStringW> m_Terms;

public:
    VOID
    Init(
        _In_ PCWSTR pszQuery)
    {
        static PCWSTR const Prefixes[] = { L"System.FileName:", L"filename:", L"name:" };

        while (*pszQuery)
        {
            CStringW Term;

            while (*pszQuery == L' ' || *pszQuery == L'\t')
                pszQuery++;
            if (!*pszQuery)
                break;

            if (*pszQuery == L'"')
            {
                PCWSTR Close = wcschr(++pszQuery, L'"');
                SIZE_T cch = Close ? (SIZE_T)(Close - pszQuery) : wcslen(pszQuery);
                Term.SetString(pszQuery, (int)cch);
                pszQuery += cch + (Close ? 1 : 0);
            }
            else
            {
                PCWSTR Start = pszQuery;
                while (*pszQuery && *pszQuery != L' ' && *pszQuery != L'\t')
                    pszQuery++;
                Term.SetString(Start, (int)(pszQuery - Start));
            }

            for (SIZE_T i = 0; i < _countof(Prefixes); i++)
            {
                int cchPrefix = (int)wcslen(Prefixes[i]);
                if (Term.GetLength() >= cchPrefix && !_wcsnicmp(Term, Prefixes[i], cchPrefix))
                {
                    Term = Term.Mid(cchPrefix);
                    break;
                }
            }
            Term.TrimLeft(L"~=");
            Term.Trim(L"\"");

            if (!Term.IsEmpty())
                m_Terms.Add(Term);
        }
    }

    BOOL
    Matches(
        _In_ PCWSTR pszName) const
    {
        for (SIZE_T i = 0; i < m_Terms.GetCount(); i++)
        {
            PCWSTR Term = m_Terms[i];

            if (wcspbrk(Term, L"*?"))
            {
                if (!PathMatchSpecW(pszName, Term))
                    return FALSE;
            }
            else if (!StrStrIW(pszName, Term))
            {
                return FALSE;
            }
        }
        return TRUE;
    }
};

static
VOID
SearchAddResult(
    _In_ CEnumIDListBase *pEnum,
    _In_ PCIDLIST_ABSOLUTE pidlParent,
    _In_ PCUITEMID_CHILD pidlChild)
{
    CComHeapPtr<ITEMIDLIST> pidlTarget;
    PITEMID_CHILD pidlItem;

    pidlTarget.Attach(ILCombine(pidlParent, pidlChild));
    if (!pidlTarget)
        return;

    pidlItem = SearchResultItemCreate(pidlTarget);
    if (pidlItem && !pEnum->AddToEnumList(pidlItem))
        ILFree(pidlItem);
}

static
BOOL
SearchWantItem(
    _In_ DWORD dwAttributes,
    _In_ DWORD dwFlags)
{
    if ((dwAttributes & FILE_ATTRIBUTE_HIDDEN) && !(dwFlags & SHCONTF_INCLUDEHIDDEN))
        return FALSE;
    if ((dwAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) ==
        (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM) && !(dwFlags & SHCONTF_INCLUDESUPERHIDDEN))
    {
        return FALSE;
    }
    if (dwAttributes & FILE_ATTRIBUTE_DIRECTORY)
        return !!(dwFlags & SHCONTF_FOLDERS);
    return !!(dwFlags & SHCONTF_NONFOLDERS);
}

/* Walk a file system directory tree without going through reparse points */
static
VOID
SearchDirectory(
    _In_ CEnumIDListBase *pEnum,
    _In_ PCIDLIST_ABSOLUTE pidlDir,
    _In_ PCWSTR pszDir,
    _In_ const CSearchMatcher &Matcher,
    _In_ DWORD dwFlags)
{
    WCHAR szSpec[MAX_PATH];
    WIN32_FIND_DATAW FindData;
    HANDLE hFind;

    if (!PathCombineW(szSpec, pszDir, L"*"))
        return;

    hFind = FindFirstFileW(szSpec, &FindData);
    if (hFind == INVALID_HANDLE_VALUE)
        return;

    do
    {
        CComHeapPtr<ITEMID_CHILD> pidlChild;
        BOOL bDirectory = !!(FindData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);

        if (!wcscmp(FindData.cFileName, L".") || !wcscmp(FindData.cFileName, L".."))
            continue;

        if ((FindData.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN) && !(dwFlags & SHCONTF_INCLUDEHIDDEN))
            continue;

        pidlChild.Attach(reinterpret_cast<PITEMID_CHILD>(_ILCreateFromFindDataW(&FindData)));
        if (!pidlChild)
            continue;

        if (SearchWantItem(FindData.dwFileAttributes, dwFlags) && Matcher.Matches(FindData.cFileName))
            SearchAddResult(pEnum, pidlDir, pidlChild);

        if (bDirectory && !(FindData.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
        {
            WCHAR szChild[MAX_PATH];
            CComHeapPtr<ITEMIDLIST> pidlChildDir;

            if (!PathCombineW(szChild, pszDir, FindData.cFileName))
                continue;

            pidlChildDir.Attach(ILCombine(pidlDir, pidlChild));
            if (pidlChildDir)
                SearchDirectory(pEnum, pidlChildDir, szChild, Matcher, dwFlags);
        }
    } while (FindNextFileW(hFind, &FindData));

    FindClose(hFind);
}

static
VOID
SearchScope(
    _In_ CEnumIDListBase *pEnum,
    _In_ PCWSTR pszScope,
    _In_ const CSearchMatcher &Matcher,
    _In_ DWORD dwFlags)
{
    CComHeapPtr<ITEMIDLIST> pidlScope;
    CComPtr<IShellFolder> psfScope;
    CComPtr<IEnumIDList> pEnumScope;
    WCHAR szPath[MAX_PATH];
    PITEMID_CHILD pidlChild;

    if (FAILED(SHParseDisplayName(pszScope, NULL, &pidlScope, 0, NULL)))
        return;

    if (SHGetPathFromIDListW(pidlScope, szPath) && PathIsDirectoryW(szPath))
    {
        SearchDirectory(pEnum, pidlScope, szPath, Matcher, dwFlags);
        return;
    }

    /* Virtual scope: match its children, then descend into the file system ones */
    if (FAILED(SHBindToObject(NULL, pidlScope, NULL, IID_PPV_ARG(IShellFolder, &psfScope))))
        return;

    if (psfScope->EnumObjects(NULL, dwFlags | SHCONTF_FOLDERS | SHCONTF_NONFOLDERS, &pEnumScope) != S_OK)
        return;

    while (pEnumScope->Next(1, &pidlChild, NULL) == S_OK)
    {
        CComHeapPtr<ITEMID_CHILD> pidlFree(pidlChild);
        CComHeapPtr<ITEMIDLIST> pidlTarget;
        WCHAR szName[MAX_PATH];

        if (SUCCEEDED(DisplayNameOfW(psfScope, pidlChild, SHGDN_INFOLDER, szName, _countof(szName))) &&
            Matcher.Matches(szName))
        {
            SearchAddResult(pEnum, pidlScope, pidlChild);
        }

        pidlTarget.Attach(ILCombine(pidlScope, pidlChild));
        if (pidlTarget && SHGetPathFromIDListW(pidlTarget, szPath) && PathIsDirectoryW(szPath))
            SearchDirectory(pEnum, pidlTarget, szPath, Matcher, dwFlags);
    }
}

static
HRESULT
SearchSplitTarget(
    _In_ PCIDLIST_ABSOLUTE pidlTarget,
    _Outptr_ PIDLIST_ABSOLUTE *ppidlParent)
{
    *ppidlParent = ILClone(pidlTarget);
    if (!*ppidlParent)
        return E_OUTOFMEMORY;
    ILRemoveLastID(*ppidlParent);
    return S_OK;
}

/*************************************************************************
 * CSearchHomeFolder
 */

STDMETHODIMP
CSearchHomeFolder::ParseDisplayName(
    HWND hwndOwner,
    LPBC pbc,
    LPOLESTR lpszDisplayName,
    DWORD *pchEaten,
    PIDLIST_RELATIVE *ppidl,
    DWORD *pdwAttributes)
{
    if (ppidl)
        *ppidl = NULL;
    return E_NOTIMPL;
}

STDMETHODIMP
CSearchHomeFolder::EnumObjects(
    HWND hwndOwner,
    DWORD dwFlags,
    LPENUMIDLIST *ppEnumIDList)
{
    if (!ppEnumIDList)
        return E_POINTER;
    return ShellObjectCreator<CEnumIDListBase>(IID_PPV_ARG(IEnumIDList, ppEnumIDList));
}

STDMETHODIMP
CSearchHomeFolder::BindToObject(
    PCUIDLIST_RELATIVE pidl,
    LPBC pbcReserved,
    REFIID riid,
    LPVOID *ppvOut)
{
    CComPtr<IShellFolder> psfResults;
    CComHeapPtr<ITEMIDLIST> pidlAbsolute;
    CComHeapPtr<ITEMID_CHILD> pidlFirst;
    PCUIDLIST_RELATIVE pidlNext;
    HRESULT hr;

    if (!ppvOut)
        return E_POINTER;
    *ppvOut = NULL;

    if (!SearchUrlItemGet(pidl))
        return E_INVALIDARG;

    pidlFirst.Attach(ILCloneFirst(pidl));
    if (!pidlFirst)
        return E_OUTOFMEMORY;

    pidlAbsolute.Attach(ILCombine(m_pidlRoot, pidlFirst));
    if (!pidlAbsolute)
        return E_OUTOFMEMORY;

    hr = ShellObjectCreatorInit<CSearchResultsFolder>((PCIDLIST_ABSOLUTE)pidlAbsolute,
                                                     IID_PPV_ARG(IShellFolder, &psfResults));
    if (FAILED(hr))
        return hr;

    pidlNext = ILGetNext(pidl);
    if (pidlNext && pidlNext->mkid.cb)
        return psfResults->BindToObject(pidlNext, pbcReserved, riid, ppvOut);

    return psfResults->QueryInterface(riid, ppvOut);
}

STDMETHODIMP
CSearchHomeFolder::BindToStorage(
    PCUIDLIST_RELATIVE pidl,
    LPBC pbcReserved,
    REFIID riid,
    LPVOID *ppvOut)
{
    if (ppvOut)
        *ppvOut = NULL;
    return E_NOTIMPL;
}

STDMETHODIMP
CSearchHomeFolder::CompareIDs(
    LPARAM lParam,
    PCUIDLIST_RELATIVE pidl1,
    PCUIDLIST_RELATIVE pidl2)
{
    PCWSTR Url1 = SearchUrlItemGet(pidl1);
    PCWSTR Url2 = SearchUrlItemGet(pidl2);

    if (!Url1 || !Url2)
        return E_INVALIDARG;
    return MAKE_COMPARE_HRESULT(StrCmpIW(Url1, Url2));
}

STDMETHODIMP
CSearchHomeFolder::CreateViewObject(
    HWND hwndOwner,
    REFIID riid,
    LPVOID *ppvOut)
{
    if (!ppvOut)
        return E_POINTER;
    *ppvOut = NULL;

    if (IsEqualIID(riid, IID_IShellView))
    {
        SFV_CREATE Create = { sizeof(Create) };
        Create.pshf = static_cast<IShellFolder *>(this);
        return SHCreateShellFolderView(&Create, (IShellView **)ppvOut);
    }
    return E_NOINTERFACE;
}

STDMETHODIMP
CSearchHomeFolder::GetAttributesOf(
    UINT cidl,
    PCUITEMID_CHILD_ARRAY apidl,
    DWORD *rgfInOut)
{
    if (!rgfInOut)
        return E_INVALIDARG;

    if (!cidl)
    {
        *rgfInOut &= SFGAO_FOLDER | SFGAO_NONENUMERATED | SFGAO_READONLY;
        return S_OK;
    }

    for (UINT i = 0; i < cidl; i++)
    {
        if (!SearchUrlItemGet(apidl[i]))
            return E_INVALIDARG;
    }

    *rgfInOut &= SFGAO_FOLDER | SFGAO_HASSUBFOLDER | SFGAO_BROWSABLE | SFGAO_NONENUMERATED;
    return S_OK;
}

STDMETHODIMP
CSearchHomeFolder::GetUIObjectOf(
    HWND hwndOwner,
    UINT cidl,
    PCUITEMID_CHILD_ARRAY apidl,
    REFIID riid,
    UINT *prgfInOut,
    LPVOID *ppvOut)
{
    if (!ppvOut)
        return E_POINTER;
    *ppvOut = NULL;

    if (cidl == 1 && IsEqualIID(riid, IID_IExtractIconW))
    {
        CComPtr<IDefaultExtractIconInit> pInit;
        HRESULT hr = SHCreateDefaultExtractIcon(IID_PPV_ARG(IDefaultExtractIconInit, &pInit));
        if (FAILED(hr))
            return hr;

        pInit->SetNormalIcon(swShell32Name, -IDI_SHELL_SEARCH1);
        return pInit->QueryInterface(riid, ppvOut);
    }

    if (cidl && IsEqualIID(riid, IID_IDataObject))
        return CIDLData_CreateFromIDArray(m_pidlRoot, cidl, apidl, (IDataObject **)ppvOut);

    return E_NOINTERFACE;
}

STDMETHODIMP
CSearchHomeFolder::GetDisplayNameOf(
    PCUITEMID_CHILD pidl,
    DWORD dwFlags,
    LPSTRRET strRet)
{
    PCWSTR pszUrl;

    if (!strRet)
        return E_INVALIDARG;

    if (!pidl || !pidl->mkid.cb)
        return SHSetStrRet(strRet, SEARCH_URL_PREFIX);

    pszUrl = SearchUrlItemGet(pidl);
    if (!pszUrl)
        return E_INVALIDARG;

    if (dwFlags & SHGDN_FORPARSING)
        return SHSetStrRet(strRet, pszUrl);

    SEARCH_SPEC Spec;
    SearchSpecParse(pszUrl, Spec);
    return SHSetStrRet(strRet, SearchSpecTitle(Spec));
}

STDMETHODIMP
CSearchHomeFolder::SetNameOf(
    HWND hwndOwner,
    PCUITEMID_CHILD pidl,
    LPCOLESTR lpName,
    DWORD dwFlags,
    PITEMID_CHILD *pPidlOut)
{
    if (pPidlOut)
        *pPidlOut = NULL;
    return E_NOTIMPL;
}

STDMETHODIMP
CSearchHomeFolder::GetDefaultSearchGUID(
    GUID *pguid)
{
    return E_NOTIMPL;
}

STDMETHODIMP
CSearchHomeFolder::EnumSearches(
    IEnumExtraSearch **ppenum)
{
    return E_NOTIMPL;
}

STDMETHODIMP
CSearchHomeFolder::GetDefaultColumn(
    DWORD dwRes,
    ULONG *pSort,
    ULONG *pDisplay)
{
    if (pSort)
        *pSort = 0;
    if (pDisplay)
        *pDisplay = 0;
    return S_OK;
}

STDMETHODIMP
CSearchHomeFolder::GetDefaultColumnState(
    UINT iColumn,
    DWORD *pcsFlags)
{
    if (iColumn != 0 || !pcsFlags)
        return E_INVALIDARG;
    *pcsFlags = SHCOLSTATE_TYPE_STR | SHCOLSTATE_ONBYDEFAULT;
    return S_OK;
}

STDMETHODIMP
CSearchHomeFolder::GetDetailsEx(
    PCUITEMID_CHILD pidl,
    const SHCOLUMNID *pscid,
    VARIANT *pv)
{
    return E_NOTIMPL;
}

STDMETHODIMP
CSearchHomeFolder::GetDetailsOf(
    PCUITEMID_CHILD pidl,
    UINT iColumn,
    SHELLDETAILS *psd)
{
    if (iColumn != 0 || !psd)
        return E_INVALIDARG;

    psd->fmt = LVCFMT_LEFT;
    psd->cxChar = 30;
    if (!pidl)
        return SHSetStrRet(&psd->str, IDS_SHV_COLUMN_NAME);
    return GetDisplayNameOf(pidl, SHGDN_INFOLDER, &psd->str);
}

STDMETHODIMP
CSearchHomeFolder::MapColumnToSCID(
    UINT column,
    SHCOLUMNID *pscid)
{
    if (column != 0)
        return E_INVALIDARG;
    return MakeSCID(*pscid, FMTID_Storage, PID_STG_NAME);
}

STDMETHODIMP
CSearchHomeFolder::GetClassID(
    CLSID *lpClassId)
{
    if (!lpClassId)
        return E_POINTER;
    *lpClassId = CLSID_SearchHome;
    return S_OK;
}

STDMETHODIMP
CSearchHomeFolder::Initialize(
    PCIDLIST_ABSOLUTE pidl)
{
    m_pidlRoot.Free();
    m_pidlRoot.Attach(ILClone(pidl));
    return m_pidlRoot ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP
CSearchHomeFolder::GetCurFolder(
    PIDLIST_ABSOLUTE *pidl)
{
    if (!pidl)
        return E_POINTER;
    *pidl = ILClone(m_pidlRoot);
    return *pidl ? S_OK : E_OUTOFMEMORY;
}

/*************************************************************************
 * CSearchResultsFolder
 */

HRESULT
CSearchResultsFolder::GetRealParent(
    _In_ PCUITEMID_CHILD pidl,
    _Outptr_ IShellFolder **ppsf,
    _Out_ PCUITEMID_CHILD *ppidlLast)
{
    PCIDLIST_ABSOLUTE pidlTarget = SearchResultItemGet(pidl);

    *ppsf = NULL;
    *ppidlLast = NULL;
    if (!pidlTarget)
        return E_INVALIDARG;
    return SHBindToParent(pidlTarget, IID_PPV_ARG(IShellFolder, ppsf), ppidlLast);
}

BOOL
CSearchResultsFolder::SameParent(
    _In_ UINT cidl,
    _In_reads_(cidl) PCUITEMID_CHILD_ARRAY apidl)
{
    CComHeapPtr<ITEMIDLIST> pidlFirst;
    PCIDLIST_ABSOLUTE pidlTarget = SearchResultItemGet(apidl[0]);

    if (!pidlTarget || FAILED(SearchSplitTarget(pidlTarget, &pidlFirst)))
        return FALSE;

    for (UINT i = 1; i < cidl; i++)
    {
        CComHeapPtr<ITEMIDLIST> pidlOther;

        pidlTarget = SearchResultItemGet(apidl[i]);
        if (!pidlTarget || FAILED(SearchSplitTarget(pidlTarget, &pidlOther)))
            return FALSE;
        if (!ILIsEqual(pidlFirst, pidlOther))
            return FALSE;
    }
    return TRUE;
}

/* Find the parent folder column with the same property and ask it for the text */
HRESULT
CSearchResultsFolder::ParentColumnDetails(
    _In_ PCUITEMID_CHILD pidl,
    _In_ UINT iColumn,
    _Out_ SHELLDETAILS *psd)
{
    CComPtr<IShellFolder> psfParent;
    CComPtr<IShellFolder2> psfParent2;
    PCUITEMID_CHILD pidlLast;
    SHCOLUMNID Wanted;
    HRESULT hr;

    hr = MapColumnToSCID(iColumn, &Wanted);
    if (FAILED(hr))
        return hr;

    hr = GetRealParent(pidl, &psfParent, &pidlLast);
    if (FAILED(hr))
        return hr;

    hr = psfParent->QueryInterface(IID_PPV_ARG(IShellFolder2, &psfParent2));
    if (FAILED(hr))
        return SHSetStrRetEmpty(&psd->str);

    for (UINT i = 0; i < 64; i++)
    {
        SHCOLUMNID Scid;

        if (FAILED(psfParent2->MapColumnToSCID(i, &Scid)))
            break;
        if (IsEqualGUID(Scid.fmtid, Wanted.fmtid) && Scid.pid == Wanted.pid)
            return psfParent2->GetDetailsOf(pidlLast, i, psd);
    }

    return SHSetStrRetEmpty(&psd->str);
}

STDMETHODIMP
CSearchResultsFolder::ParseDisplayName(
    HWND hwndOwner,
    LPBC pbc,
    LPOLESTR lpszDisplayName,
    DWORD *pchEaten,
    PIDLIST_RELATIVE *ppidl,
    DWORD *pdwAttributes)
{
    if (ppidl)
        *ppidl = NULL;
    return E_NOTIMPL;
}

STDMETHODIMP
CSearchResultsFolder::EnumObjects(
    HWND hwndOwner,
    DWORD dwFlags,
    LPENUMIDLIST *ppEnumIDList)
{
    CComPtr<CEnumIDListBase> pEnum;
    CSearchMatcher Matcher;
    HRESULT hr;

    if (!ppEnumIDList)
        return E_POINTER;
    *ppEnumIDList = NULL;

    hr = ShellObjectCreator<CEnumIDListBase>(pEnum);
    if (FAILED(hr))
        return hr;

    Matcher.Init(m_Query);

    if (m_Scopes.GetCount() == 0)
    {
        WCHAR szProfile[MAX_PATH];
        if (SHGetSpecialFolderPathW(NULL, szProfile, CSIDL_PROFILE, FALSE))
            SearchScope(pEnum, szProfile, Matcher, dwFlags);
    }

    for (SIZE_T i = 0; i < m_Scopes.GetCount(); i++)
        SearchScope(pEnum, m_Scopes[i], Matcher, dwFlags);

    return pEnum->QueryInterface(IID_PPV_ARG(IEnumIDList, ppEnumIDList));
}

STDMETHODIMP
CSearchResultsFolder::BindToObject(
    PCUIDLIST_RELATIVE pidl,
    LPBC pbcReserved,
    REFIID riid,
    LPVOID *ppvOut)
{
    PCIDLIST_ABSOLUTE pidlTarget = SearchResultItemGet(pidl);
    PCUIDLIST_RELATIVE pidlNext;
    CComPtr<IShellFolder> psfTarget;
    HRESULT hr;

    if (!ppvOut)
        return E_POINTER;
    *ppvOut = NULL;

    if (!pidlTarget)
        return E_INVALIDARG;

    pidlNext = ILGetNext(pidl);
    if (!pidlNext || !pidlNext->mkid.cb)
        return SHBindToObject(NULL, pidlTarget, pbcReserved, riid, ppvOut);

    hr = SHBindToObject(NULL, pidlTarget, pbcReserved, IID_PPV_ARG(IShellFolder, &psfTarget));
    if (FAILED(hr))
        return hr;
    return psfTarget->BindToObject(pidlNext, pbcReserved, riid, ppvOut);
}

STDMETHODIMP
CSearchResultsFolder::BindToStorage(
    PCUIDLIST_RELATIVE pidl,
    LPBC pbcReserved,
    REFIID riid,
    LPVOID *ppvOut)
{
    CComPtr<IShellFolder> psfParent;
    PCUITEMID_CHILD pidlLast;
    HRESULT hr;

    if (!ppvOut)
        return E_POINTER;
    *ppvOut = NULL;

    hr = GetRealParent((PCUITEMID_CHILD)pidl, &psfParent, &pidlLast);
    if (FAILED(hr))
        return hr;
    return psfParent->BindToStorage(pidlLast, pbcReserved, riid, ppvOut);
}

STDMETHODIMP
CSearchResultsFolder::CompareIDs(
    LPARAM lParam,
    PCUIDLIST_RELATIVE pidl1,
    PCUIDLIST_RELATIVE pidl2)
{
    UINT iColumn = LOWORD(lParam);
    WCHAR szText1[MAX_PATH];
    WCHAR szText2[MAX_PATH];
    PCUITEMID_CHILD apidl[2] = { (PCUITEMID_CHILD)pidl1, (PCUITEMID_CHILD)pidl2 };

    if (!SearchResultItemGet(pidl1) || !SearchResultItemGet(pidl2))
        return E_INVALIDARG;

    /* Columns other than the name compare in the real parent when both items share it */
    if (iColumn != SEARCH_COL_NAME && iColumn != SEARCH_COL_FOLDER && SameParent(2, apidl))
    {
        CComPtr<IShellFolder> psfParent;
        CComPtr<IShellFolder2> psfParent2;
        PCUITEMID_CHILD pidlLast1, pidlLast2;
        SHCOLUMNID Wanted;

        if (SUCCEEDED(GetRealParent(apidl[0], &psfParent, &pidlLast1)) &&
            SUCCEEDED(psfParent->QueryInterface(IID_PPV_ARG(IShellFolder2, &psfParent2))) &&
            SUCCEEDED(MapColumnToSCID(iColumn, &Wanted)))
        {
            pidlLast2 = ILFindLastID(SearchResultItemGet(pidl2));
            for (UINT i = 0; i < 64; i++)
            {
                SHCOLUMNID Scid;
                if (FAILED(psfParent2->MapColumnToSCID(i, &Scid)))
                    break;
                if (IsEqualGUID(Scid.fmtid, Wanted.fmtid) && Scid.pid == Wanted.pid)
                    return psfParent2->CompareIDs(MAKELPARAM(i, HIWORD(lParam)), pidlLast1, pidlLast2);
            }
        }
    }

    if (iColumn == SEARCH_COL_FOLDER)
    {
        SHELLDETAILS sd1, sd2;
        if (SUCCEEDED(GetDetailsOf(apidl[0], SEARCH_COL_FOLDER, &sd1)) &&
            SUCCEEDED(GetDetailsOf(apidl[1], SEARCH_COL_FOLDER, &sd2)) &&
            SUCCEEDED(StrRetToBufW(&sd1.str, NULL, szText1, _countof(szText1))) &&
            SUCCEEDED(StrRetToBufW(&sd2.str, NULL, szText2, _countof(szText2))))
        {
            int Result = StrCmpLogicalW(szText1, szText2);
            if (Result)
                return MAKE_COMPARE_HRESULT(Result);
        }
    }

    szText1[0] = szText2[0] = UNICODE_NULL;
    {
        STRRET str;
        if (SUCCEEDED(GetDisplayNameOf(apidl[0], SHGDN_INFOLDER, &str)))
            StrRetToBufW(&str, apidl[0], szText1, _countof(szText1));
        if (SUCCEEDED(GetDisplayNameOf(apidl[1], SHGDN_INFOLDER, &str)))
            StrRetToBufW(&str, apidl[1], szText2, _countof(szText2));
    }
    return MAKE_COMPARE_HRESULT(StrCmpLogicalW(szText1, szText2));
}

STDMETHODIMP
CSearchResultsFolder::CreateViewObject(
    HWND hwndOwner,
    REFIID riid,
    LPVOID *ppvOut)
{
    if (!ppvOut)
        return E_POINTER;
    *ppvOut = NULL;

    if (IsEqualIID(riid, IID_IShellView))
    {
        SFV_CREATE Create = { sizeof(Create) };
        Create.pshf = static_cast<IShellFolder *>(this);
        return SHCreateShellFolderView(&Create, (IShellView **)ppvOut);
    }
    return E_NOINTERFACE;
}

STDMETHODIMP
CSearchResultsFolder::GetAttributesOf(
    UINT cidl,
    PCUITEMID_CHILD_ARRAY apidl,
    DWORD *rgfInOut)
{
    DWORD dwResult;

    if (!rgfInOut)
        return E_INVALIDARG;

    if (!cidl)
    {
        *rgfInOut &= SFGAO_FOLDER | SFGAO_NONENUMERATED | SFGAO_READONLY;
        return S_OK;
    }

    dwResult = *rgfInOut;
    for (UINT i = 0; i < cidl; i++)
    {
        CComPtr<IShellFolder> psfParent;
        PCUITEMID_CHILD pidlLast;
        DWORD dwItem = *rgfInOut;
        HRESULT hr;

        hr = GetRealParent(apidl[i], &psfParent, &pidlLast);
        if (FAILED(hr))
            return hr;

        hr = psfParent->GetAttributesOf(1, &pidlLast, &dwItem);
        if (FAILED(hr))
            return hr;
        dwResult &= dwItem;
    }

    *rgfInOut = dwResult;
    return S_OK;
}

STDMETHODIMP
CSearchResultsFolder::GetUIObjectOf(
    HWND hwndOwner,
    UINT cidl,
    PCUITEMID_CHILD_ARRAY apidl,
    REFIID riid,
    UINT *prgfInOut,
    LPVOID *ppvOut)
{
    HRESULT hr;

    if (!ppvOut)
        return E_POINTER;
    *ppvOut = NULL;

    if (!cidl || !apidl)
        return E_INVALIDARG;

    if (SameParent(cidl, apidl))
    {
        CComPtr<IShellFolder> psfParent;
        CComHeapPtr<PCUITEMID_CHILD> apidlLast;
        PCUITEMID_CHILD pidlFirst;

        hr = GetRealParent(apidl[0], &psfParent, &pidlFirst);
        if (FAILED(hr))
            return hr;

        if (!apidlLast.Allocate(cidl))
            return E_OUTOFMEMORY;
        for (UINT i = 0; i < cidl; i++)
            apidlLast[i] = ILFindLastID(SearchResultItemGet(apidl[i]));

        return psfParent->GetUIObjectOf(hwndOwner, cidl, apidlLast, riid, prgfInOut, ppvOut);
    }

    /* Items from several folders: hand out absolute pidls under the desktop */
    if (IsEqualIID(riid, IID_IDataObject))
    {
        CComHeapPtr<PCUIDLIST_RELATIVE> apidlTarget;
        ITEMIDLIST Desktop = {};

        if (!apidlTarget.Allocate(cidl))
            return E_OUTOFMEMORY;
        for (UINT i = 0; i < cidl; i++)
            apidlTarget[i] = SearchResultItemGet(apidl[i]);

        return CIDLData_CreateFromIDArray((PCIDLIST_ABSOLUTE)&Desktop, cidl,
                                          (PCUIDLIST_RELATIVE_ARRAY)(PCUIDLIST_RELATIVE *)apidlTarget,
                                          (IDataObject **)ppvOut);
    }

    return E_NOTIMPL;
}

STDMETHODIMP
CSearchResultsFolder::GetDisplayNameOf(
    PCUITEMID_CHILD pidl,
    DWORD dwFlags,
    LPSTRRET strRet)
{
    CComPtr<IShellFolder> psfParent;
    PCUITEMID_CHILD pidlLast;
    HRESULT hr;

    if (!strRet)
        return E_INVALIDARG;

    if (!pidl || !pidl->mkid.cb)
    {
        PCWSTR pszUrl = SearchUrlItemGet(ILFindLastID(m_pidlRoot));
        if (!pszUrl)
            return E_FAIL;
        return SHSetStrRet(strRet, pszUrl);
    }

    hr = GetRealParent(pidl, &psfParent, &pidlLast);
    if (FAILED(hr))
        return hr;

    hr = psfParent->GetDisplayNameOf(pidlLast, dwFlags, strRet);
    if (SUCCEEDED(hr) && strRet->uType == STRRET_OFFSET)
    {
        /* The offset is relative to the real item, not to our wrapper */
        WCHAR szName[MAX_PATH];
        hr = StrRetToBufW(strRet, pidlLast, szName, _countof(szName));
        if (SUCCEEDED(hr))
            hr = SHSetStrRet(strRet, szName);
    }
    return hr;
}

STDMETHODIMP
CSearchResultsFolder::SetNameOf(
    HWND hwndOwner,
    PCUITEMID_CHILD pidl,
    LPCOLESTR lpName,
    DWORD dwFlags,
    PITEMID_CHILD *pPidlOut)
{
    CComPtr<IShellFolder> psfParent;
    CComHeapPtr<ITEMID_CHILD> pidlNewLast;
    CComHeapPtr<ITEMIDLIST> pidlParent;
    CComHeapPtr<ITEMIDLIST> pidlNewTarget;
    PCUITEMID_CHILD pidlLast;
    HRESULT hr;

    if (pPidlOut)
        *pPidlOut = NULL;

    hr = GetRealParent(pidl, &psfParent, &pidlLast);
    if (FAILED(hr))
        return hr;

    hr = psfParent->SetNameOf(hwndOwner, pidlLast, lpName, dwFlags, &pidlNewLast);
    if (FAILED(hr) || !pPidlOut)
        return hr;

    hr = SearchSplitTarget(SearchResultItemGet(pidl), &pidlParent);
    if (FAILED(hr))
        return hr;

    pidlNewTarget.Attach(ILCombine(pidlParent, pidlNewLast));
    if (!pidlNewTarget)
        return E_OUTOFMEMORY;

    *pPidlOut = SearchResultItemCreate(pidlNewTarget);
    return *pPidlOut ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP
CSearchResultsFolder::GetDefaultSearchGUID(
    GUID *pguid)
{
    return E_NOTIMPL;
}

STDMETHODIMP
CSearchResultsFolder::EnumSearches(
    IEnumExtraSearch **ppenum)
{
    return E_NOTIMPL;
}

STDMETHODIMP
CSearchResultsFolder::GetDefaultColumn(
    DWORD dwRes,
    ULONG *pSort,
    ULONG *pDisplay)
{
    if (pSort)
        *pSort = SEARCH_COL_NAME;
    if (pDisplay)
        *pDisplay = SEARCH_COL_NAME;
    return S_OK;
}

STDMETHODIMP
CSearchResultsFolder::GetDefaultColumnState(
    UINT iColumn,
    DWORD *pcsFlags)
{
    if (iColumn >= SEARCH_COL_COUNT || !pcsFlags)
        return E_INVALIDARG;
    *pcsFlags = g_SearchColumns[iColumn].State;
    return S_OK;
}

STDMETHODIMP
CSearchResultsFolder::GetDetailsEx(
    PCUITEMID_CHILD pidl,
    const SHCOLUMNID *pscid,
    VARIANT *pv)
{
    CComPtr<IShellFolder> psfParent;
    CComPtr<IShellFolder2> psfParent2;
    PCUITEMID_CHILD pidlLast;
    HRESULT hr;

    hr = GetRealParent(pidl, &psfParent, &pidlLast);
    if (FAILED(hr))
        return hr;

    hr = psfParent->QueryInterface(IID_PPV_ARG(IShellFolder2, &psfParent2));
    if (FAILED(hr))
        return hr;
    return psfParent2->GetDetailsEx(pidlLast, pscid, pv);
}

STDMETHODIMP
CSearchResultsFolder::GetDetailsOf(
    PCUITEMID_CHILD pidl,
    UINT iColumn,
    SHELLDETAILS *psd)
{
    if (iColumn >= SEARCH_COL_COUNT || !psd)
        return E_INVALIDARG;

    psd->fmt = g_SearchColumns[iColumn].Format;
    psd->cxChar = g_SearchColumns[iColumn].Width;

    if (!pidl)
        return SHSetStrRet(&psd->str, g_SearchColumns[iColumn].TitleId);

    if (iColumn == SEARCH_COL_NAME)
        return GetDisplayNameOf(pidl, SHGDN_INFOLDER, &psd->str);

    if (iColumn == SEARCH_COL_FOLDER)
    {
        CComHeapPtr<ITEMIDLIST> pidlParent;
        WCHAR szPath[MAX_PATH];
        PCIDLIST_ABSOLUTE pidlTarget = SearchResultItemGet(pidl);
        HRESULT hr;

        if (!pidlTarget)
            return E_INVALIDARG;

        hr = SearchSplitTarget(pidlTarget, &pidlParent);
        if (FAILED(hr))
            return hr;

        if (!SHGetPathFromIDListW(pidlParent, szPath) &&
            !ILGetDisplayNameExW(NULL, pidlParent, szPath, ILGDN_FORPARSING))
        {
            return SHSetStrRetEmpty(&psd->str);
        }
        return SHSetStrRet(&psd->str, szPath);
    }

    return ParentColumnDetails(pidl, iColumn, psd);
}

STDMETHODIMP
CSearchResultsFolder::MapColumnToSCID(
    UINT column,
    SHCOLUMNID *pscid)
{
    switch (column)
    {
        case SEARCH_COL_NAME:
            return MakeSCID(*pscid, FMTID_Storage, PID_STG_NAME);
        case SEARCH_COL_FOLDER:
            return MakeSCID(*pscid, SHELL32_FmtidItemFolder, SHELL32_PID_ITEMFOLDERPATHDISPLAY);
        case SEARCH_COL_SIZE:
            return MakeSCID(*pscid, FMTID_Storage, PID_STG_SIZE);
        case SEARCH_COL_TYPE:
            return MakeSCID(*pscid, FMTID_Storage, PID_STG_STORAGETYPE);
        case SEARCH_COL_MODIFIED:
            return MakeSCID(*pscid, FMTID_Storage, PID_STG_WRITETIME);
    }
    return E_INVALIDARG;
}

STDMETHODIMP
CSearchResultsFolder::GetClassID(
    CLSID *lpClassId)
{
    if (!lpClassId)
        return E_POINTER;
    *lpClassId = CLSID_SearchHome;
    return S_OK;
}

STDMETHODIMP
CSearchResultsFolder::Initialize(
    PCIDLIST_ABSOLUTE pidl)
{
    SEARCH_SPEC Spec;
    PCWSTR pszUrl;
    HRESULT hr;

    pszUrl = SearchUrlItemGet(ILFindLastID(pidl));
    if (!pszUrl)
        return E_INVALIDARG;

    hr = SearchSpecParse(pszUrl, Spec);
    if (FAILED(hr))
        return hr;

    m_pidlRoot.Free();
    m_pidlRoot.Attach(ILClone(pidl));
    if (!m_pidlRoot)
        return E_OUTOFMEMORY;

    m_Url = pszUrl;
    m_Query = Spec.Query;
    m_Scopes.SetCount(0);
    for (SIZE_T i = 0; i < Spec.Scopes.GetCount(); i++)
        m_Scopes.Add(Spec.Scopes[i]);
    return S_OK;
}

STDMETHODIMP
CSearchResultsFolder::GetCurFolder(
    PIDLIST_ABSOLUTE *pidl)
{
    if (!pidl)
        return E_POINTER;
    *pidl = ILClone(m_pidlRoot);
    return *pidl ? S_OK : E_OUTOFMEMORY;
}

/*************************************************************************
 * CSearchFolderItemFactory
 */

STDMETHODIMP
CSearchFolderItemFactory::SetDisplayName(
    _In_ LPCWSTR pszDisplayName)
{
    m_DisplayName = pszDisplayName ? pszDisplayName : L"";
    return S_OK;
}

STDMETHODIMP
CSearchFolderItemFactory::SetFolderTypeID(
    _In_ FOLDERTYPEID ftid)
{
    return S_OK;
}

STDMETHODIMP
CSearchFolderItemFactory::SetFolderLogicalViewMode(
    _In_ int flvm)
{
    return S_OK;
}

STDMETHODIMP
CSearchFolderItemFactory::SetIconSize(
    _In_ int iIconSize)
{
    return S_OK;
}

STDMETHODIMP
CSearchFolderItemFactory::SetVisibleColumns(
    _In_ UINT cVisibleColumns,
    _In_reads_(cVisibleColumns) PROPERTYKEY *rgKey)
{
    return S_OK;
}

STDMETHODIMP
CSearchFolderItemFactory::SetSortColumns(
    _In_ UINT cSortColumns,
    _In_reads_(cSortColumns) SORTCOLUMN *rgSortColumns)
{
    return S_OK;
}

STDMETHODIMP
CSearchFolderItemFactory::SetGroupColumn(
    _In_ REFPROPERTYKEY keyGroup)
{
    return S_OK;
}

STDMETHODIMP
CSearchFolderItemFactory::SetStacks(
    _In_ UINT cStackKeys,
    _In_reads_(cStackKeys) PROPERTYKEY *rgStackKeys)
{
    return S_OK;
}

STDMETHODIMP
CSearchFolderItemFactory::SetScope(
    _In_ IShellItemArray *psiaScope)
{
    DWORD dwCount = 0;
    HRESULT hr;

    if (!psiaScope)
        return E_INVALIDARG;

    hr = psiaScope->GetCount(&dwCount);
    if (FAILED(hr))
        return hr;

    m_Scopes.SetCount(0);
    for (DWORD i = 0; i < dwCount; i++)
    {
        CComPtr<IShellItem> pItem;
        CComHeapPtr<WCHAR> pszName;

        hr = psiaScope->GetItemAt(i, &pItem);
        if (FAILED(hr))
            return hr;

        hr = pItem->GetDisplayName(SIGDN_DESKTOPABSOLUTEPARSING, &pszName);
        if (FAILED(hr))
            return hr;
        m_Scopes.Add(CStringW(pszName));
    }
    return S_OK;
}

/* Only leaf conditions with a string value, or the first such leaf of a compound, are used */
static
HRESULT
SearchConditionText(
    _In_ IUnknown *pUnknown,
    _Inout_ CStringW &Text,
    _In_ UINT Depth)
{
    CComPtr<ISearchCondition> pCondition;
    CONDITION_TYPE Type;
    HRESULT hr;

    if (Depth > 8)
        return E_FAIL;

    hr = pUnknown->QueryInterface(SHELL32_IID_ICondition, (void **)&pCondition);
    if (FAILED(hr))
        return hr;

    hr = pCondition->GetConditionType(&Type);
    if (FAILED(hr))
        return hr;

    if (Type == CT_LEAF_CONDITION)
    {
        PROPVARIANT Value;

        PropVariantInit(&Value);
        hr = pCondition->GetComparisonInfo(NULL, NULL, &Value);
        if (SUCCEEDED(hr))
        {
            if (Value.vt == VT_LPWSTR && Value.pwszVal)
                Text = Value.pwszVal;
            else if (Value.vt == VT_BSTR && Value.bstrVal)
                Text = Value.bstrVal;
            else
                hr = E_FAIL;
        }
        PropVariantClear(&Value);
        return hr;
    }

    if (Type == CT_AND_CONDITION || Type == CT_OR_CONDITION)
    {
        CComPtr<IEnumUnknown> pEnum;
        IUnknown *pChild;

        hr = pCondition->GetSubConditions(IID_PPV_ARG(IEnumUnknown, &pEnum));
        if (FAILED(hr))
            return hr;

        while (pEnum->Next(1, &pChild, NULL) == S_OK)
        {
            hr = SearchConditionText(pChild, Text, Depth + 1);
            pChild->Release();
            if (SUCCEEDED(hr))
                return hr;
        }
    }

    return E_FAIL;
}

STDMETHODIMP
CSearchFolderItemFactory::SetCondition(
    _In_ IUnknown *pCondition)
{
    if (!pCondition)
        return E_INVALIDARG;

    m_Query.Empty();
    SearchConditionText(pCondition, m_Query, 0);
    return S_OK;
}

STDMETHODIMP
CSearchFolderItemFactory::GetShellItem(
    _In_ REFIID riid,
    _Outptr_ void **ppv)
{
    CComHeapPtr<ITEMIDLIST> pidl;
    HRESULT hr;

    if (!ppv)
        return E_POINTER;
    *ppv = NULL;

    hr = GetIDList(&pidl);
    if (FAILED(hr))
        return hr;
    return SHCreateItemFromIDList(pidl, riid, ppv);
}

STDMETHODIMP
CSearchFolderItemFactory::GetIDList(
    _Outptr_ PIDLIST_ABSOLUTE *ppidl)
{
    CStringW Url(SEARCH_URL_PREFIX);
    BOOL bFirst = TRUE;

    if (!ppidl)
        return E_POINTER;
    *ppidl = NULL;

    if (!m_DisplayName.IsEmpty())
    {
        Url += L"displayname=";
        SearchEscape(Url, m_DisplayName);
        bFirst = FALSE;
    }

    if (!m_Query.IsEmpty())
    {
        Url += bFirst ? L"query=" : L"&query=";
        SearchEscape(Url, m_Query);
        bFirst = FALSE;
    }

    for (SIZE_T i = 0; i < m_Scopes.GetCount(); i++)
    {
        Url += bFirst ? L"crumb=location:" : L"&crumb=location:";
        SearchEscape(Url, m_Scopes[i]);
        bFirst = FALSE;
    }

    return SHELL32_ParseSearchUrl(Url, ppidl);
}

/*************************************************************************
 * Folder window search box
 */

/* A search of one location, named after it the way a typed search is */
HRESULT
SHELL32_CreateSearchIDList(
    _In_ PCIDLIST_ABSOLUTE pidlScope,
    _In_ PCWSTR pszQuery,
    _Outptr_ PIDLIST_ABSOLUTE *ppidl)
{
    CComHeapPtr<WCHAR> pszScope;
    CComHeapPtr<WCHAR> pszName;
    CStringW Title;
    CStringW Url(SEARCH_URL_PREFIX);
    HRESULT hr;

    *ppidl = NULL;

    hr = SHGetNameFromIDList(pidlScope, SIGDN_DESKTOPABSOLUTEPARSING, &pszScope);
    if (FAILED(hr))
        return hr;

    if (SUCCEEDED(SHGetNameFromIDList(pidlScope, SIGDN_NORMALDISPLAY, &pszName)))
    {
        Title.Format(L"Search Results in %s", (PCWSTR)pszName);
        Url += L"displayname=";
        SearchEscape(Url, Title);
        Url += L"&";
    }

    Url += L"query=";
    SearchEscape(Url, pszQuery);
    Url += L"&crumb=location:";
    SearchEscape(Url, pszScope);

    return SHELL32_ParseSearchUrl(Url, ppidl);
}

/* Query and first location of a search results ID list */
HRESULT
SHELL32_GetSearchIDListScope(
    _In_opt_ PCIDLIST_ABSOLUTE pidl,
    _Out_ CStringW &Query,
    _Outptr_ PIDLIST_ABSOLUTE *ppidlScope)
{
    SEARCH_SPEC Spec;
    IID *pClsid;
    PCWSTR pszUrl;
    HRESULT hr;

    *ppidlScope = NULL;
    Query.Empty();

    if (!pidl || !pidl->mkid.cb)
        return E_INVALIDARG;

    pClsid = _ILGetGUIDPointer(pidl);
    if (!pClsid || !IsEqualCLSID(*pClsid, CLSID_SearchHome))
        return E_INVALIDARG;

    pszUrl = SearchUrlItemGet(ILGetNext(pidl));
    if (!pszUrl)
        return E_INVALIDARG;

    hr = SearchSpecParse(pszUrl, Spec);
    if (FAILED(hr))
        return hr;

    if (Spec.Scopes.GetCount() == 0)
        return E_FAIL;

    Query = Spec.Query;
    return SHParseDisplayName(Spec.Scopes[0], NULL, ppidlScope, 0, NULL);
}
