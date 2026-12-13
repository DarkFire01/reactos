/*
 * PROJECT:     shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Stores the current view state of a folder view into its top view
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"
#include <propvarutil.h>
#include "foldertypedesc.h"

WINE_DEFAULT_DEBUG_CHANNEL(shell);

/* {5bd7a097-c5df-452c-a259-3f351f4d5e51} */
static const GUID OID_ListControlShell =
    { 0x5bd7a097, 0xc5df, 0x452c, { 0xa2, 0x59, 0x3f, 0x35, 0x1f, 0x4d, 0x5e, 0x51 } };
/* {61b0df1c-3051-427d-bbcd-4e72db183be5} */
static const IID IID_IInheritableViewState =
    { 0x61b0df1c, 0x3051, 0x427d, { 0xbb, 0xcd, 0x4e, 0x72, 0xdb, 0x18, 0x3b, 0xe5 } };
/* {23620678-ccd4-47c0-9963-95a8405678a3}, 100 */
static const PROPERTYKEY PKEY_ItemSearchLocationShell =
    { { 0x23620678, 0xccd4, 0x47c0, { 0x99, 0x63, 0x95, 0xa8, 0x40, 0x56, 0x78, 0xa3 } }, 100 };

/* Column manager of a details view (shobjidl.h, not in our SDK yet) */
#define TVS_CM_ENUM_VISIBLE 2
#define TVS_CM_MASK_WIDTH   1

typedef struct _TVS_CM_COLUMNINFO
{
    DWORD cbSize;
    DWORD dwMask;
    DWORD dwState;
    UINT uWidth;
    UINT uDefaultWidth;
    UINT uIdealWidth;
    WCHAR wszName[80];
} TVS_CM_COLUMNINFO;

MIDL_INTERFACE("d8ec27bb-3f3b-4042-b10a-4acfd924d453")
ITvsColumnManager : public IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE SetColumnInfo(_In_ REFPROPERTYKEY propkey, _In_ const TVS_CM_COLUMNINFO *pcmci) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetColumnInfo(_In_ REFPROPERTYKEY propkey, _Inout_ TVS_CM_COLUMNINFO *pcmci) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetColumnCount(_In_ DWORD dwFlags, _Out_ UINT *puCount) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetColumns(_In_ DWORD dwFlags, _Out_writes_(cColumns) PROPERTYKEY *rgkeyOrder, _In_ UINT cColumns) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetColumns(_In_reads_(cVisible) const PROPERTYKEY *rgkeyOrder, _In_ UINT cVisible) = 0;
};

MIDL_INTERFACE("a6087428-3be3-4d73-b308-7c04a540bf1a")
ITvsObjectProvider : public IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE QueryObject(_In_ REFGUID guidObject, _In_ REFIID riid, _Outptr_ void **ppv) = 0;
};

MIDL_INTERFACE("61b0df1c-3051-427d-bbcd-4e72db183be5")
IInheritableViewState : public IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetInheritFlags(_Out_ DWORD *pdwFlags) = 0;
};

/* Inherit flags that mark grouping or sorting as temporary for this view */
#define TVS_INHERIT_GROUPING    0x1
#define TVS_INHERIT_SORTING     0x2

/* Groups of view flags a visible column gets and a hidden column loses */
#define TVS_VISIBLE_MASK    (PDVF_SHOWBYDEFAULT | PDVF_SHOWINPRIMARYLIST | PDVF_SHOWINSECONDARYLIST | PDVF_HIDDEN)
#define TVS_VISIBLE_VALUE   (PDVF_SHOWBYDEFAULT | PDVF_SHOWINPRIMARYLIST | PDVF_SHOWINSECONDARYLIST)

static
BOOL
TvsKeyEqual(
    _In_ const PROPERTYKEY &key1,
    _In_ const PROPERTYKEY &key2)
{
    return IsEqualPropertyKey(key1, key2);
}

static
UINT
TvsLogicalViewMode(
    _In_ UINT ViewMode)
{
    switch (ViewMode)
    {
        case FVM_DETAILS:
            return SHELL_FLVM_DETAILS;
        case FVM_LIST:
            return SHELL_FLVM_LIST;
        case FVM_TILE:
            return SHELL_FLVM_TILES;
        case FVM_CONTENT:
            return SHELL_FLVM_CONTENT;
        default:
            return SHELL_FLVM_ICONS;
    }
}

static
DWORD
TvsInheritFlags(
    _In_ IFolderView2 *pView)
{
    CComPtr<IInheritableViewState> spState;
    DWORD dwFlags = 0;

    if (SUCCEEDED(pView->QueryInterface(IID_IInheritableViewState, (void **)&spState)))
        spState->GetInheritFlags(&dwFlags);
    return dwFlags;
}

/* Average character width the view uses to turn pixels into column widths */
static
UINT
TvsColumnCharWidth(
    _In_ IFolderView2 *pView)
{
    UNREFERENCED_PARAMETER(pView);

    /* The view settings service that reports it does not exist here yet */
    return 0;
}

static
UINT
TvsColumnChars(
    _In_ ITvsColumnManager *pColumns,
    _In_ REFPROPERTYKEY key,
    _In_ UINT cxChar)
{
    TVS_CM_COLUMNINFO Info;

    if (!cxChar)
        return 0;

    ZeroMemory(&Info, sizeof(Info));
    Info.cbSize = sizeof(Info);
    Info.dwMask = TVS_CM_MASK_WIDTH;
    if (FAILED(pColumns->GetColumnInfo(key, &Info)))
        return 0;
    return (Info.uWidth + cxChar - 1) / cxChar;
}

/* Key the view is stacked by; folders that stack expose it through a private interface */
static
VOID
TvsStackKey(
    _In_ IFolderView2 *pView,
    _Out_ PROPERTYKEY *pkey)
{
    PIDLIST_ABSOLUTE pidl = NULL;

    *pkey = PKEY_NullShell;
    if (SUCCEEDED(SHGetIDListFromObject(pView, &pidl)))
    {
        /* No folder here stacks its items yet, so the key stays empty */
        ILFree(pidl);
    }
}

/* Library views grouped by location do not keep that grouping */
static
BOOL
TvsSuppressGrouping(
    _In_ ITopViewDescription *pTopView)
{
    CComPtr<IFolderTypeDescription> spType;
    PROPERTYKEY keyGroup = PKEY_NullShell;
    GUID guidView = GUID_NULL;
    FOLDERTYPEID ftid;
    BOOL fAscending = FALSE;
    PWSTR pszName = NULL;
    BOOL fSuppress = FALSE;

    if (FAILED(pTopView->GetTopViewID(&guidView)) || !IsEqualGUID(guidView, TOPVIEWID_ByFolderShell))
        return FALSE;
    if (FAILED(pTopView->GetGroupByProperty(&keyGroup, &fAscending)))
        return FALSE;
    if (!TvsKeyEqual(keyGroup, PKEY_ItemSearchLocationShell))
        return FALSE;
    if (FAILED(pTopView->GetFolderType(&ftid)))
        return FALSE;
    if (FAILED(SHGetFolderTypeDescription(ftid, IID_PPV_ARG(IFolderTypeDescription, &spType))))
        return FALSE;

    if (SUCCEEDED(spType->GetCanonicalName(&pszName)))
    {
        /* Plain libraries would ask the library for modified locations; none exist here */
        if (StrStrW(pszName, L"LibraryFolder"))
            fSuppress = TRUE;
        CoTaskMemFree(pszName);
    }
    return fSuppress;
}

static
VOID
TvsTopViewGrouping(
    _In_ ITopViewDescription *pTopView,
    _Out_ PROPERTYKEY *pkey,
    _Out_ BOOL *pfAscending)
{
    *pkey = PKEY_NullShell;
    *pfAscending = TRUE;
    if (!TvsSuppressGrouping(pTopView))
        pTopView->GetGroupByProperty(pkey, pfAscending);
}

static
BOOL
TvsSameViewMode(
    _In_ IFolderView2 *pView,
    _In_ ITopViewDescription *pTopView)
{
    FOLDERVIEWMODE ViewMode = FVM_AUTO;
    UINT LogicalMode = SHELL_FLVM_ICONS, TopIconSize = 0;
    int IconSize = 0;
    HRESULT hr;

    if (FAILED(pView->GetViewModeAndIconSize(&ViewMode, &IconSize)))
        return TRUE;

    hr = pTopView->GetViewMode(&LogicalMode);
    if (SUCCEEDED(hr) && TvsLogicalViewMode(ViewMode) != LogicalMode)
        return FALSE;
    if (LogicalMode == SHELL_FLVM_ICONS && SUCCEEDED(pTopView->GetIconSize(&TopIconSize)))
        return (UINT)IconSize == TopIconSize;
    return TRUE;
}

static
BOOL
TvsSameGrouping(
    _In_ IFolderView2 *pView,
    _In_ ITopViewDescription *pTopView)
{
    CComPtr<IShellItem> spItem;
    PROPERTYKEY keyView = PKEY_NullShell, keyTop = PKEY_NullShell;
    BOOL fViewAscending = FALSE, fTopAscending = FALSE;

    pView->GetGroupBy(&keyView, &fViewAscending);
    if (SUCCEEDED(SHGetItemFromObject(pView, IID_PPV_ARG(IShellItem, &spItem))))
        TvsTopViewGrouping(pTopView, &keyTop, &fTopAscending);

    if (!TvsKeyEqual(keyView, keyTop))
        return FALSE;
    return TvsKeyEqual(keyView, PKEY_NullShell) || fViewAscending == fTopAscending;
}

static
BOOL
TvsSameStacking(
    _In_ IFolderView2 *pView,
    _In_ ITopViewDescription *pTopView)
{
    PROPERTYKEY keyView, keyTop = PKEY_NullShell;

    TvsStackKey(pView, &keyView);
    pTopView->GetStackByProperty(&keyTop);
    return TvsKeyEqual(keyView, keyTop);
}

static
BOOL
TvsSameSortColumns(
    _In_ IFolderView2 *pView,
    _In_ ITopViewDescription *pTopView)
{
    SORTCOLUMN *pViewSort, *pTopSort;
    UINT cColumns = 0, cTop = 0, i;
    BOOL fSame = TRUE;

    if (FAILED(pView->GetSortColumnCount((int *)&cColumns)) || !cColumns)
        return TRUE;

    pViewSort = (SORTCOLUMN *)CoTaskMemAlloc(cColumns * sizeof(*pViewSort));
    pTopSort = (SORTCOLUMN *)CoTaskMemAlloc(cColumns * sizeof(*pTopSort));
    if (pViewSort && pTopSort &&
        SUCCEEDED(pView->GetSortColumns(pViewSort, cColumns)) &&
        SUCCEEDED(pTopView->GetSortColumns(pTopSort, cColumns, &cTop)))
    {
        if (cTop != cColumns)
        {
            fSame = FALSE;
        }
        else
        {
            for (i = 0; i < cColumns && fSame; i++)
            {
                fSame = TvsKeyEqual(pViewSort[i].propkey, pTopSort[i].propkey) &&
                        pViewSort[i].direction == pTopSort[i].direction;
            }
        }
    }
    CoTaskMemFree(pViewSort);
    CoTaskMemFree(pTopSort);
    return fSame;
}

static
HRESULT
TvsVisibleColumns(
    _In_ IFolderView2 *pView,
    _Outptr_ ITvsColumnManager **ppColumns,
    _Outptr_result_buffer_(*pcKeys) PROPERTYKEY **ppKeys,
    _Out_ UINT *pcKeys)
{
    CComPtr<ITvsColumnManager> spColumns;
    PROPERTYKEY *pKeys;
    UINT cKeys = 0;
    HRESULT hr;

    *ppColumns = NULL;
    *ppKeys = NULL;
    *pcKeys = 0;

    hr = pView->QueryInterface(__uuidof(ITvsColumnManager), (void **)&spColumns);
    if (SUCCEEDED(hr))
        hr = spColumns->GetColumnCount(TVS_CM_ENUM_VISIBLE, &cKeys);
    if (FAILED(hr))
        return hr;
    if (!cKeys)
        return S_FALSE;

    pKeys = (PROPERTYKEY *)CoTaskMemAlloc(cKeys * sizeof(*pKeys));
    if (!pKeys)
        return E_OUTOFMEMORY;

    hr = spColumns->GetColumns(TVS_CM_ENUM_VISIBLE, pKeys, cKeys);
    if (FAILED(hr))
    {
        CoTaskMemFree(pKeys);
        return hr;
    }

    *ppColumns = spColumns.Detach();
    *ppKeys = pKeys;
    *pcKeys = cKeys;
    return S_OK;
}

/* Visible columns must be the shown-by-default entries of the top view, in order and width */
static
BOOL
TvsSameVisibleColumns(
    _In_ IFolderView2 *pView,
    _In_ ITopViewDescription *pTopView)
{
    CComPtr<ITvsColumnManager> spColumns;
    CComPtr<IPropertyDescriptionList> spList;
    PROPERTYKEY *pKeys = NULL;
    UINT cKeys = 0, cItems = 0, iItem, iKey = 0, cxChar;
    BOOL fSame = TRUE;

    if (TvsVisibleColumns(pView, &spColumns, &pKeys, &cKeys) != S_OK)
        return TRUE;

    if (SUCCEEDED(pTopView->GetColumnPropertyList(IID_PPV_ARG(IPropertyDescriptionList, &spList))) &&
        SUCCEEDED(spList->GetCount(&cItems)))
    {
        cxChar = TvsColumnCharWidth(pView);
        for (iItem = 0; iItem < cItems && fSame; iItem++)
        {
            CComPtr<IPropertyDescription> spDesc;
            PROPDESC_VIEW_FLAGS vf = PDVF_DEFAULT;
            PROPERTYKEY key = PKEY_NullShell;
            UINT cxTop = 0;

            if (FAILED(spList->GetAt(iItem, IID_PPV_ARG(IPropertyDescription, &spDesc))))
                continue;

            spDesc->GetViewFlags(&vf);
            if (!(vf & PDVF_SHOWBYDEFAULT))
                continue;

            if (iKey >= cKeys)
            {
                fSame = FALSE;
                break;
            }

            spDesc->GetPropertyKey(&key);
            fSame = TvsKeyEqual(key, pKeys[iKey]);
            if (fSame)
            {
                spDesc->GetDefaultColumnWidth(&cxTop);
                fSame = (cxTop == TvsColumnChars(spColumns, pKeys[iKey], cxChar));
            }
            iKey++;
        }
        if (iKey != cKeys)
            fSame = FALSE;
    }

    CoTaskMemFree(pKeys);
    return fSame;
}

static
BOOL
TvsSameFolderFlags(
    _In_ IFolderView2 *pView,
    _In_ ITopViewDescription *pTopView)
{
    DWORD dwViewFlags = 0;
    FOLDERFLAGS Mask = (FOLDERFLAGS)0, TopFlags = (FOLDERFLAGS)0;

    if (FAILED(pView->GetCurrentFolderFlags(&dwViewFlags)) || FAILED(pTopView->GetFolderFlags(&Mask, &TopFlags)))
        return TRUE;
    return !((dwViewFlags ^ TopFlags) & FWF_HIDEFILENAMES);
}

static
BOOL
TvsViewMatchesTopView(
    _In_ IFolderView2 *pView,
    _In_ ITopViewDescription *pTopView)
{
    DWORD dwInherit;

    if (!TvsSameViewMode(pView, pTopView))
        return FALSE;

    dwInherit = TvsInheritFlags(pView);
    if (!(dwInherit & TVS_INHERIT_GROUPING) && !TvsSameGrouping(pView, pTopView))
        return FALSE;
    if (!TvsSameStacking(pView, pTopView))
        return FALSE;
    if (!(TvsInheritFlags(pView) & TVS_INHERIT_SORTING) && !TvsSameSortColumns(pView, pTopView))
        return FALSE;
    if (!TvsSameVisibleColumns(pView, pTopView))
        return FALSE;
    return TvsSameFolderFlags(pView, pTopView);
}

/* Changes belong in the top view only when they keep its primary property */
static
BOOL
TvsChangesKeepPrimary(
    _In_ IFolderView2 *pView,
    _In_ ITopViewDescription *pTopView)
{
    PROPERTYKEY keyGroup = PKEY_NullShell, keyPrimary, keyStack;
    BOOL fAscending = FALSE;
    DWORD dwSettings = 0;

    if (SUCCEEDED(pView->GetGroupBy(&keyGroup, &fAscending)) && !TvsKeyEqual(keyGroup, PKEY_NullShell))
    {
        GUID guidView = GUID_NULL;

        keyPrimary = PKEY_NullShell;
        if ((FAILED(pTopView->GetPrimaryProperty(&keyPrimary)) || !TvsKeyEqual(keyGroup, keyPrimary)) &&
            (FAILED(pTopView->GetTopViewID(&guidView)) || !IsEqualGUID(guidView, TOPVIEWID_ByFolderShell)))
        {
            return FALSE;
        }
    }

    TvsStackKey(pView, &keyStack);
    if (!TvsKeyEqual(keyStack, PKEY_NullShell))
    {
        keyPrimary = PKEY_NullShell;
        if (FAILED(pTopView->GetPrimaryProperty(&keyPrimary)) || !TvsKeyEqual(keyStack, keyPrimary))
            return FALSE;
    }

    /* A primary sort must stay the same as well */
    if (SUCCEEDED(pTopView->GetPrimarySettings(&dwSettings)) && dwSettings == 1)
        return TvsSameSortColumns(pView, pTopView);
    return TRUE;
}

static
VOID
TvsSaveViewMode(
    _In_ IFolderView2 *pView,
    _In_ ITopViewDescription *pTopView)
{
    FOLDERVIEWMODE ViewMode = FVM_AUTO;
    int IconSize = 0;

    if (SUCCEEDED(pView->GetViewModeAndIconSize(&ViewMode, &IconSize)))
    {
        pTopView->SetViewMode(TvsLogicalViewMode(ViewMode));
        pTopView->SetIconSize((UINT)IconSize);
    }
}

/* Visible columns first, then the top view columns that are now hidden */
static
VOID
TvsSaveVisibleColumns(
    _In_ IFolderView2 *pView,
    _In_ ITopViewDescription *pTopView)
{
    CComPtr<ITvsColumnManager> spColumns;
    CComPtr<IPropertyDescriptionList> spOld, spNew;
    CStringW strList(L"prop:");
    PROPERTYKEY *pKeys = NULL;
    UINT cKeys = 0, cItems = 0, i, j, cxChar;

    if (TvsVisibleColumns(pView, &spColumns, &pKeys, &cKeys) != S_OK)
        return;

    cxChar = TvsColumnCharWidth(pView);
    for (i = 0; i < cKeys; i++)
    {
        CComPtr<IPropertyDescription> spDesc;

        if (SUCCEEDED(PSGetPropertyDescription(pKeys[i], IID_PPV_ARG(IPropertyDescription, &spDesc))))
        {
            FtAppendColumnEntry(strList, spDesc, TVS_VISIBLE_MASK, TVS_VISIBLE_VALUE,
                                TvsColumnChars(spColumns, pKeys[i], cxChar));
        }
    }

    if (SUCCEEDED(pTopView->GetColumnPropertyList(IID_PPV_ARG(IPropertyDescriptionList, &spOld))))
    {
        spOld->GetCount(&cItems);
        for (j = 0; j < cItems; j++)
        {
            CComPtr<IPropertyDescription> spDesc;
            PROPERTYKEY key = PKEY_NullShell;
            BOOL fVisible = FALSE;

            if (FAILED(spOld->GetAt(j, IID_PPV_ARG(IPropertyDescription, &spDesc))))
                continue;

            spDesc->GetPropertyKey(&key);
            for (i = 0; i < cKeys && !fVisible; i++)
                fVisible = TvsKeyEqual(key, pKeys[i]);
            if (!fVisible)
                FtAppendColumnEntry(strList, spDesc, PDVF_SHOWBYDEFAULT, 0, 0);
        }
    }

    if (SUCCEEDED(PSGetPropertyDescriptionListFromString(strList, IID_PPV_ARG(IPropertyDescriptionList, &spNew))))
        pTopView->SetColumnPropertyList(spNew);

    CoTaskMemFree(pKeys);
}

static
VOID
TvsSaveSortColumns(
    _In_ IFolderView2 *pView,
    _In_ ITopViewDescription *pTopView)
{
    SORTCOLUMN *pColumns;
    int cColumns = 0;

    if (FAILED(pView->GetSortColumnCount(&cColumns)) || cColumns <= 0)
        return;

    pColumns = (SORTCOLUMN *)CoTaskMemAlloc(cColumns * sizeof(*pColumns));
    if (!pColumns)
        return;

    if (SUCCEEDED(pView->GetSortColumns(pColumns, cColumns)))
        pTopView->SetSortColumns(pColumns, cColumns);
    CoTaskMemFree(pColumns);
}

static
HRESULT
TvsFindViewAndKey(
    _In_ IUnknown *punkSite,
    _Outptr_ IShellView **ppView,
    _Out_ TOPVIEWKEY *pKey)
{
    CComPtr<IFolderView> spFolderView;
    CComPtr<IShellFolder> spFolder;
    CComPtr<ITopViewAwareItem> spAware;
    HRESULT hr;

    *ppView = NULL;
    ZeroMemory(pKey, sizeof(*pKey));

    hr = IUnknown_QueryService(punkSite, SID_SFolderView, IID_PPV_ARG(IFolderView, &spFolderView));
    if (SUCCEEDED(hr))
        hr = spFolderView->GetFolder(IID_PPV_ARG(IShellFolder, &spFolder));
    if (SUCCEEDED(hr))
        hr = spFolder->CreateViewObject(NULL, IID_ITopViewAwareItem, (void **)&spAware);
    if (SUCCEEDED(hr))
        hr = spAware->GetTopViewKey(pKey);
    if (SUCCEEDED(hr))
        hr = spFolderView->QueryInterface(IID_PPV_ARG(IShellView, ppView));
    return hr;
}

static
HRESULT
TvsQueryObject(
    _In_ IUnknown *punk,
    _In_ REFGUID guidObject,
    _In_ REFIID riid,
    _Outptr_ void **ppv)
{
    CComPtr<ITvsObjectProvider> spProvider;
    HRESULT hr;

    *ppv = NULL;
    hr = punk->QueryInterface(__uuidof(ITvsObjectProvider), (void **)&spProvider);
    if (SUCCEEDED(hr))
        hr = spProvider->QueryObject(guidObject, riid, ppv);
    return hr;
}

/*************************************************************************
 * SaveTopViewSettings        [SHELL32.897]
 *
 * Writes the view mode, columns, grouping and sorting of the view under
 * punkSite into its top view. pfKeyMismatch is set when the changes no
 * longer fit the primary property of that top view.
 */
EXTERN_C
HRESULT
WINAPI
SaveTopViewSettings(
    _In_ IUnknown *punkSite,
    _Out_ BOOL *pfKeyMismatch)
{
    CComPtr<IShellView> spShellView;
    CComPtr<ITopViewDescription> spTopView;
    CComPtr<IFolderView2> spView;
    CComPtr<IUnknown> spList;
    TOPVIEWKEY Key;
    HRESULT hr;

    *pfKeyMismatch = FALSE;
    hr = TvsFindViewAndKey(punkSite, &spShellView, &Key);
    if (SUCCEEDED(hr))
        hr = SHGetTopViewDescription(&Key, IID_PPV_ARG(ITopViewDescription, &spTopView));
    if (SUCCEEDED(hr))
        hr = spShellView->QueryInterface(IID_PPV_ARG(IFolderView2, &spView));
    if (FAILED(hr))
        return hr;

    if (TvsViewMatchesTopView(spView, spTopView))
        return hr;
    if (FAILED(TvsQueryObject(spView, OID_ListControlShell, IID_PPV_ARG(IUnknown, &spList))))
        return hr;

    if (!TvsChangesKeepPrimary(spView, spTopView))
    {
        *pfKeyMismatch = TRUE;
        return hr;
    }

    TvsSaveViewMode(spView, spTopView);
    TvsSaveVisibleColumns(spView, spTopView);

    DWORD dwFlags = 0;
    if (SUCCEEDED(spView->GetCurrentFolderFlags(&dwFlags)))
        spTopView->SetFolderFlags(FWF_HIDEFILENAMES, (FOLDERFLAGS)(dwFlags & FWF_HIDEFILENAMES));

    if (!(TvsInheritFlags(spView) & TVS_INHERIT_GROUPING) && !TvsSameGrouping(spView, spTopView))
    {
        PROPERTYKEY keyGroup = PKEY_NullShell;
        BOOL fAscending = FALSE;

        if (SUCCEEDED(spView->GetGroupBy(&keyGroup, &fAscending)))
            spTopView->SetGroupByProperty(keyGroup, fAscending);
    }

    PROPERTYKEY keyStack;
    TvsStackKey(spView, &keyStack);
    spTopView->SetStackByProperty(keyStack);

    if (!(TvsInheritFlags(spView) & TVS_INHERIT_SORTING))
        TvsSaveSortColumns(spView, spTopView);

    UINT Version = 0;
    if (SUCCEEDED(spTopView->GetTopViewVersion(&Version)))
        spTopView->SetTopViewVersion(Version + 1);
    return hr;
}
