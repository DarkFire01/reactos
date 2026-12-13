/*
 * PROJECT:     shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Folder type descriptions and their top views, read from the FolderTypes key
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"
#include <propvarutil.h>
#include "foldertypedesc.h"

WINE_DEFAULT_DEBUG_CHANNEL(shell);

#define FT_ROOT_KEY L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FolderTypes"
#define FT_GUID_CCH 39

static
BOOL
FtIsNullGuid(
    _In_ REFGUID rguid)
{
    return IsEqualGUID(rguid, GUID_NULL);
}

static
BOOL
FtIsNullKey(
    _In_ const PROPERTYKEY &key)
{
    return IsEqualPropertyKey(key, PKEY_NullShell);
}

static
VOID
FtGuidText(
    _In_ REFGUID rguid,
    _Out_writes_(FT_GUID_CCH) PWSTR pszText)
{
    if (!StringFromGUID2(rguid, pszText, FT_GUID_CCH))
        pszText[0] = UNICODE_NULL;
}

static
HRESULT
FtGetFolderTypeObject(
    _In_ REFFOLDERTYPEID ftid,
    _In_ REFIID riid,
    _Outptr_ void **ppv);

/* Top view description */

class CTopViewDesc :
    public ITopViewDescription,
    public ITopViewDescriptionPriv,
    public IObjectWithUserSettings
{
public:
    CTopViewDesc(
        _In_ REFFOLDERTYPEID ftid,
        _In_ REFFOLDERTYPEID ftidRelated,
        _In_ REFGUID rguidView);
    HRESULT Load(_In_opt_z_ PCWSTR pszDefiningType);

    /* IUnknown */
    STDMETHODIMP QueryInterface(_In_ REFIID riid, _Outptr_ void **ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    /* ITopViewDescription */
    STDMETHODIMP GetColumnPropertyList(_In_ REFIID riid, _Outptr_ void **ppv) override;
    STDMETHODIMP GetGroupByProperty(_Out_ PROPERTYKEY *pkey, _Out_ BOOL *pfAscending) override;
    STDMETHODIMP GetViewMode(_Out_ UINT *pMode) override;
    STDMETHODIMP GetIconSize(_Out_ UINT *pSize) override;
    STDMETHODIMP GetFolderFlags(_Out_ FOLDERFLAGS *pMask, _Out_ FOLDERFLAGS *pFlags) override;
    STDMETHODIMP GetSortColumns(_Out_writes_(cColumns) SORTCOLUMN *rgColumns, _In_ UINT cColumns, _Out_ UINT *pcFilled) override;
    STDMETHODIMP Unused09() override;
    STDMETHODIMP GetTopViewName(_Outptr_ PWSTR *ppszName) override;
    STDMETHODIMP GetTopViewID(_Out_ GUID *pguidView) override;
    STDMETHODIMP GetFolderType(_Out_ FOLDERTYPEID *pftid) override;
    STDMETHODIMP GetPersistenceBagName(_Outptr_ PWSTR *ppszName) override;
    STDMETHODIMP GetHasUserSettings(_Out_ BOOL *pfUser) override;
    STDMETHODIMP GetQueryType(_Out_ DWORD *pType) override;
    STDMETHODIMP Unused16() override;
    STDMETHODIMP Unused17() override;
    STDMETHODIMP GetChildTopViewID(_Out_ GUID *pguidView) override;
    STDMETHODIMP GetStackByProperty(_Out_ PROPERTYKEY *pkey) override;
    STDMETHODIMP SetStackByProperty(_In_ REFPROPERTYKEY key) override;
    STDMETHODIMP GetCategorizerData(_In_ REFIID riid, _Outptr_ void **ppv) override;
    STDMETHODIMP GetTopViewVersion(_Out_ UINT *pVersion) override;
    STDMETHODIMP SetTopViewVersion(_In_ UINT Version) override;
    STDMETHODIMP GetPrimaryProperty(_Out_ PROPERTYKEY *pkey) override;
    STDMETHODIMP GetPrimarySettings(_Out_ DWORD *pSettings) override;
    STDMETHODIMP SetColumnPropertyList(_In_ IPropertyDescriptionList *pList) override;
    STDMETHODIMP SetGroupByProperty(_In_ REFPROPERTYKEY key, _In_ BOOL fAscending) override;
    STDMETHODIMP SetViewMode(_In_ UINT Mode) override;
    STDMETHODIMP SetIconSize(_In_ UINT Size) override;
    STDMETHODIMP SetFolderFlags(_In_ FOLDERFLAGS Mask, _In_ FOLDERFLAGS Flags) override;
    STDMETHODIMP SetSortColumns(_In_reads_(cColumns) const SORTCOLUMN *rgColumns, _In_ UINT cColumns) override;
    STDMETHODIMP Unused32() override;

    /* ITopViewDescriptionPriv */
    STDMETHODIMP AddRelatedFolderType(_In_ REFFOLDERTYPEID ftid) override;

    /* IObjectWithUserSettings */
    STDMETHODIMP ClearUserSettings() override;

private:
    ~CTopViewDesc();
    HRESULT PersistenceKey(_Out_writes_(MAX_PATH) PWSTR pszKey);
    HRESULT OpenBag(_In_opt_z_ PCWSTR pszDefiningType, _In_ BOOL fWrite, _Outptr_ IPropertyBag **ppBag);
    HRESULT Save(_In_ BOOL fUserChange);
    VOID NotifyRelatedTypes();
    BOOL OtherViewStacksDifferently(_In_ REFGUID rguidOther);
    HRESULT GetKeyLocked(_In_ const PROPERTYKEY &keySource, _Out_ PROPERTYKEY *pkey);

    LONG m_cRef;
    CRITICAL_SECTION m_Lock;
    GUID m_FolderType;
    GUID m_RelatedType;
    GUID m_ViewId;
    GUID m_ChildViewId;
    DWORD m_QueryType;
    BOOL m_fUserSettings;
    WCHAR m_szName[MAX_PATH];
    UINT m_Version;
    WCHAR m_szDisplayName[MAX_PATH];
    UINT m_ViewMode;
    UINT m_IconSize;
    PROPERTYKEY m_GroupBy;
    BOOL m_fGroupAscending;
    PWSTR m_pszColumns;
    PWSTR m_pszSortBy;
    PROPERTYKEY m_StackBy;
    DWORD m_DateCategorizer;
    BOOL m_fHideFileNames;
    PROPERTYKEY m_Primary;
    DWORD m_PrimarySettings;
    GUID *m_pRelatedTypes;
    UINT m_cRelatedTypes;
};

CTopViewDesc::CTopViewDesc(
    _In_ REFFOLDERTYPEID ftid,
    _In_ REFFOLDERTYPEID ftidRelated,
    _In_ REFGUID rguidView) :
    m_cRef(1),
    m_FolderType(ftid),
    m_RelatedType(ftidRelated),
    m_ViewId(rguidView),
    m_ChildViewId(GUID_NULL),
    m_QueryType(0),
    m_fUserSettings(FALSE),
    m_Version(0),
    m_ViewMode(SHELL_FLVM_UNSPECIFIED),
    m_IconSize((UINT)-1),
    m_GroupBy(PKEY_NullShell),
    m_fGroupAscending(FALSE),
    m_pszColumns(NULL),
    m_pszSortBy(NULL),
    m_StackBy(PKEY_NullShell),
    m_DateCategorizer((DWORD)-1),
    m_fHideFileNames(FALSE),
    m_Primary(PKEY_NullShell),
    m_PrimarySettings(0),
    m_pRelatedTypes(NULL),
    m_cRelatedTypes(0)
{
    m_szName[0] = UNICODE_NULL;
    m_szDisplayName[0] = UNICODE_NULL;
    InitializeCriticalSection(&m_Lock);
}

CTopViewDesc::~CTopViewDesc()
{
    CoTaskMemFree(m_pszColumns);
    CoTaskMemFree(m_pszSortBy);
    CoTaskMemFree(m_pRelatedTypes);
    DeleteCriticalSection(&m_Lock);
}

/* User settings of related types share the key of the type that defines the view */
HRESULT
CTopViewDesc::PersistenceKey(
    _Out_writes_(MAX_PATH) PWSTR pszKey)
{
    WCHAR szType[FT_GUID_CCH], szView[FT_GUID_CCH];

    FtGuidText(FtIsNullGuid(m_RelatedType) ? m_FolderType : m_RelatedType, szType);
    FtGuidText(m_ViewId, szView);
    return StringCchPrintfW(pszKey, MAX_PATH, FT_ROOT_KEY L"\\%s\\TopViews\\%s", szType, szView);
}

HRESULT
CTopViewDesc::OpenBag(
    _In_opt_z_ PCWSTR pszDefiningType,
    _In_ BOOL fWrite,
    _Outptr_ IPropertyBag **ppBag)
{
    WCHAR szKey[MAX_PATH];
    HRESULT hr;

    *ppBag = NULL;
    hr = PersistenceKey(szKey);
    if (FAILED(hr))
        return hr;

    if (fWrite)
        return SHCreatePropertyBagOnRegKey(HKEY_CURRENT_USER, szKey, STGM_WRITE | STGM_CREATE, IID_PPV_ARG(IPropertyBag, ppBag));

    /* The user copy wins over the machine copy */
    hr = SHCreatePropertyBagOnRegKey(HKEY_CURRENT_USER, szKey, STGM_READ, IID_PPV_ARG(IPropertyBag, ppBag));
    if (SUCCEEDED(hr))
    {
        m_fUserSettings = TRUE;
        return hr;
    }

    hr = SHCreatePropertyBagOnRegKey(HKEY_LOCAL_MACHINE, szKey, STGM_READ, IID_PPV_ARG(IPropertyBag, ppBag));
    if (SUCCEEDED(hr) || !pszDefiningType)
        return hr;

    WCHAR szView[FT_GUID_CCH];
    FtGuidText(m_ViewId, szView);
    hr = StringCchPrintfW(szKey, _countof(szKey), FT_ROOT_KEY L"\\%s\\TopViews\\%s", pszDefiningType, szView);
    if (SUCCEEDED(hr))
        hr = SHCreatePropertyBagOnRegKey(HKEY_LOCAL_MACHINE, szKey, STGM_READ, IID_PPV_ARG(IPropertyBag, ppBag));
    return hr;
}

static
VOID
FtReadKeyByName(
    _In_ IPropertyBag *pBag,
    _In_z_ PCWSTR pszValue,
    _Inout_ PROPERTYKEY *pkey)
{
    WCHAR szName[MAX_PATH];

    if (SUCCEEDED(PSPropertyBag_ReadStr(pBag, pszValue, szName, _countof(szName))))
        PSGetPropertyKeyFromName(szName, pkey);
}

static
VOID
FtWriteKeyByName(
    _In_ IPropertyBag *pBag,
    _In_z_ PCWSTR pszValue,
    _In_ const PROPERTYKEY &key)
{
    PWSTR pszName = NULL;

    if (SUCCEEDED(PSGetNameFromPropertyKey(key, &pszName)))
    {
        PSPropertyBag_WriteStr(pBag, pszValue, pszName);
        CoTaskMemFree(pszName);
    }
}

HRESULT
CTopViewDesc::Load(
    _In_opt_z_ PCWSTR pszDefiningType)
{
    CComPtr<IPropertyBag> spBag;
    HRESULT hr;

    EnterCriticalSection(&m_Lock);
    hr = OpenBag(pszDefiningType, FALSE, &spBag);
    if (SUCCEEDED(hr))
    {
        /* A view without a name is not a view */
        m_szName[0] = UNICODE_NULL;
        hr = PSPropertyBag_ReadStr(spBag, L"Name", m_szName, _countof(m_szName));
    }
    if (SUCCEEDED(hr))
    {
        PSPropertyBag_ReadDWORD(spBag, L"Version", (DWORD *)&m_Version);
        SHLoadIndirectString(m_szName, m_szDisplayName, _countof(m_szDisplayName), NULL);
        PSPropertyBag_ReadDWORD(spBag, L"LogicalViewMode", (DWORD *)&m_ViewMode);
        PSPropertyBag_ReadDWORD(spBag, L"IconSize", (DWORD *)&m_IconSize);
        PSPropertyBag_ReadDWORD(spBag, L"QueryType", &m_QueryType);
        PSPropertyBag_ReadDWORD(spBag, L"HideFileNames", (DWORD *)&m_fHideFileNames);
        PSPropertyBag_ReadDWORD(spBag, L"DateCategorizerInfo", &m_DateCategorizer);
        PSPropertyBag_ReadGUID(spBag, L"ChildViewID", &m_ChildViewId);
        FtReadKeyByName(spBag, L"GroupBy", &m_GroupBy);
        m_fGroupAscending = TRUE;
        PSPropertyBag_ReadBOOL(spBag, L"GroupAscending", &m_fGroupAscending);
        FtReadKeyByName(spBag, L"StackBy", &m_StackBy);
        FtReadKeyByName(spBag, L"PrimaryProperty", &m_Primary);
        PSPropertyBag_ReadDWORD(spBag, L"PrimarySettings", &m_PrimarySettings);
        PSPropertyBag_ReadStrAlloc(spBag, L"ColumnList", &m_pszColumns);
        PSPropertyBag_ReadStrAlloc(spBag, L"SortByList", &m_pszSortBy);
    }
    LeaveCriticalSection(&m_Lock);
    return hr;
}

/* Everything that may hold settings from the related types forgets them */
VOID
CTopViewDesc::NotifyRelatedTypes()
{
    CComPtr<IObjectWithCachedState> spState;
    UINT i;

    EnterCriticalSection(&m_Lock);
    if (SUCCEEDED(FtGetFolderTypeObject(m_FolderType, IID_PPV_ARG(IObjectWithCachedState, &spState))))
        spState->InvalidateCachedState();

    for (i = 0; i < m_cRelatedTypes; i++)
    {
        CComPtr<IObjectWithCachedState> spRelated;

        if (SUCCEEDED(FtGetFolderTypeObject(m_pRelatedTypes[i], IID_PPV_ARG(IObjectWithCachedState, &spRelated))))
            spRelated->InvalidateCachedState();
    }
    LeaveCriticalSection(&m_Lock);
}

HRESULT
CTopViewDesc::Save(
    _In_ BOOL fUserChange)
{
    CComPtr<IPropertyBag> spBag;
    HRESULT hr;

    EnterCriticalSection(&m_Lock);
    if (fUserChange)
        m_fUserSettings = TRUE;

    hr = OpenBag(NULL, TRUE, &spBag);
    if (SUCCEEDED(hr))
    {
        PSPropertyBag_WriteStr(spBag, L"Name", m_szName);
        PSPropertyBag_WriteDWORD(spBag, L"Version", m_Version);
        PSPropertyBag_WriteDWORD(spBag, L"LogicalViewMode", m_ViewMode);
        PSPropertyBag_WriteDWORD(spBag, L"IconSize", m_IconSize);
        PSPropertyBag_WriteDWORD(spBag, L"QueryType", m_QueryType);
        PSPropertyBag_WriteDWORD(spBag, L"HideFileNames", m_fHideFileNames);
        PSPropertyBag_WriteDWORD(spBag, L"DateCategorizerInfo", m_DateCategorizer);
        PSPropertyBag_WriteGUID(spBag, L"ChildViewID", &m_ChildViewId);
        FtWriteKeyByName(spBag, L"GroupBy", m_GroupBy);
        PSPropertyBag_WriteBOOL(spBag, L"GroupAscending", m_fGroupAscending);
        FtWriteKeyByName(spBag, L"StackBy", m_StackBy);
        FtWriteKeyByName(spBag, L"PrimaryProperty", m_Primary);
        PSPropertyBag_WriteDWORD(spBag, L"PrimarySettings", m_PrimarySettings);
        PSPropertyBag_WriteStr(spBag, L"ColumnList", m_pszColumns);
        PSPropertyBag_WriteStr(spBag, L"SortByList", m_pszSortBy);
    }
    LeaveCriticalSection(&m_Lock);

    NotifyRelatedTypes();
    return hr;
}

STDMETHODIMP
CTopViewDesc::QueryInterface(
    _In_ REFIID riid,
    _Outptr_ void **ppv)
{
    if (IsEqualIID(riid, IID_IUnknown) ||
        IsEqualIID(riid, IID_ITopViewDescriptionBase) ||
        IsEqualIID(riid, IID_ITopViewDescription))
    {
        *ppv = static_cast<ITopViewDescription *>(this);
    }
    else if (IsEqualIID(riid, IID_ITopViewDescriptionPriv))
    {
        *ppv = static_cast<ITopViewDescriptionPriv *>(this);
    }
    else if (IsEqualIID(riid, IID_IObjectWithUserSettings))
    {
        *ppv = static_cast<IObjectWithUserSettings *>(this);
    }
    else
    {
        *ppv = NULL;
        return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG)
CTopViewDesc::AddRef()
{
    return InterlockedIncrement(&m_cRef);
}

STDMETHODIMP_(ULONG)
CTopViewDesc::Release()
{
    ULONG cRef = InterlockedDecrement(&m_cRef);

    if (!cRef)
        delete this;
    return cRef;
}

STDMETHODIMP
CTopViewDesc::GetColumnPropertyList(
    _In_ REFIID riid,
    _Outptr_ void **ppv)
{
    HRESULT hr;

    *ppv = NULL;
    EnterCriticalSection(&m_Lock);
    hr = PSGetPropertyDescriptionListFromString(m_pszColumns, riid, ppv);
    LeaveCriticalSection(&m_Lock);
    return hr;
}

HRESULT
CTopViewDesc::GetKeyLocked(
    _In_ const PROPERTYKEY &keySource,
    _Out_ PROPERTYKEY *pkey)
{
    *pkey = keySource;
    return FtIsNullKey(*pkey) ? E_FAIL : S_OK;
}

STDMETHODIMP
CTopViewDesc::GetGroupByProperty(
    _Out_ PROPERTYKEY *pkey,
    _Out_ BOOL *pfAscending)
{
    HRESULT hr;

    EnterCriticalSection(&m_Lock);
    hr = GetKeyLocked(m_GroupBy, pkey);
    *pfAscending = m_fGroupAscending;
    LeaveCriticalSection(&m_Lock);
    return hr;
}

STDMETHODIMP
CTopViewDesc::GetViewMode(
    _Out_ UINT *pMode)
{
    EnterCriticalSection(&m_Lock);
    *pMode = m_ViewMode;
    LeaveCriticalSection(&m_Lock);
    return (*pMode == SHELL_FLVM_UNSPECIFIED) ? E_FAIL : S_OK;
}

STDMETHODIMP
CTopViewDesc::GetIconSize(
    _Out_ UINT *pSize)
{
    EnterCriticalSection(&m_Lock);
    *pSize = m_IconSize;
    LeaveCriticalSection(&m_Lock);
    return (*pSize == (UINT)-1) ? E_FAIL : S_OK;
}

STDMETHODIMP
CTopViewDesc::GetFolderFlags(
    _Out_ FOLDERFLAGS *pMask,
    _Out_ FOLDERFLAGS *pFlags)
{
    EnterCriticalSection(&m_Lock);
    *pMask = FWF_HIDEFILENAMES;
    *pFlags = m_fHideFileNames ? FWF_HIDEFILENAMES : (FOLDERFLAGS)0;
    LeaveCriticalSection(&m_Lock);
    return S_OK;
}

STDMETHODIMP
CTopViewDesc::GetSortColumns(
    _Out_writes_(cColumns) SORTCOLUMN *rgColumns,
    _In_ UINT cColumns,
    _Out_ UINT *pcFilled)
{
    CComPtr<IPropertyDescriptionList> spList;
    UINT cItems = 0, iItem, cFilled = 0;
    HRESULT hr;

    *pcFilled = 0;
    ZeroMemory(rgColumns, cColumns * sizeof(*rgColumns));

    EnterCriticalSection(&m_Lock);
    hr = PSGetPropertyDescriptionListFromString(m_pszSortBy, IID_PPV_ARG(IPropertyDescriptionList, &spList));
    LeaveCriticalSection(&m_Lock);
    if (SUCCEEDED(hr))
        hr = spList->GetCount(&cItems);
    if (FAILED(hr))
        return hr;
    if (!cItems)
        return E_FAIL;

    for (iItem = 0; iItem < min(cItems, cColumns) && SUCCEEDED(hr); iItem++)
    {
        CComPtr<IPropertyDescription> spDesc;
        PROPDESC_VIEW_FLAGS vf = PDVF_DEFAULT;

        hr = spList->GetAt(iItem, IID_PPV_ARG(IPropertyDescription, &spDesc));
        if (FAILED(hr))
            continue;

        spDesc->GetPropertyKey(&rgColumns[cFilled].propkey);
        spDesc->GetViewFlags(&vf);
        rgColumns[cFilled].direction = (vf & PDVF_SORTDESCENDING) ? SORT_DESCENDING : SORT_ASCENDING;
        cFilled++;
    }
    *pcFilled = cFilled;
    return hr;
}

STDMETHODIMP
CTopViewDesc::Unused09()
{
    return E_NOTIMPL;
}

STDMETHODIMP
CTopViewDesc::GetTopViewName(
    _Outptr_ PWSTR *ppszName)
{
    HRESULT hr;

    *ppszName = NULL;
    EnterCriticalSection(&m_Lock);
    hr = SHStrDupW(m_szDisplayName, ppszName);
    LeaveCriticalSection(&m_Lock);
    return hr;
}

STDMETHODIMP
CTopViewDesc::GetTopViewID(
    _Out_ GUID *pguidView)
{
    *pguidView = m_ViewId;
    return S_OK;
}

STDMETHODIMP
CTopViewDesc::GetFolderType(
    _Out_ FOLDERTYPEID *pftid)
{
    *pftid = m_FolderType;
    return S_OK;
}

STDMETHODIMP
CTopViewDesc::GetPersistenceBagName(
    _Outptr_ PWSTR *ppszName)
{
    WCHAR szType[FT_GUID_CCH], szView[FT_GUID_CCH], szName[MAX_PATH];
    HRESULT hr;

    *ppszName = NULL;
    FtGuidText(FtIsNullGuid(m_RelatedType) ? m_FolderType : m_RelatedType, szType);
    FtGuidText(m_ViewId, szView);
    hr = StringCchPrintfW(szName, _countof(szName), L"%s\\%s", szType, szView);
    if (SUCCEEDED(hr))
        hr = SHStrDupW(szName, ppszName);
    return hr;
}

STDMETHODIMP
CTopViewDesc::GetHasUserSettings(
    _Out_ BOOL *pfUser)
{
    *pfUser = m_fUserSettings;
    return S_OK;
}

STDMETHODIMP
CTopViewDesc::GetQueryType(
    _Out_ DWORD *pType)
{
    *pType = m_QueryType;
    return S_OK;
}

STDMETHODIMP
CTopViewDesc::Unused16()
{
    return E_NOTIMPL;
}

STDMETHODIMP
CTopViewDesc::Unused17()
{
    return E_NOTIMPL;
}

BOOL
CTopViewDesc::OtherViewStacksDifferently(
    _In_ REFGUID rguidOther)
{
    CComPtr<ITopViewDescription> spOther;
    TOPVIEWKEY Key = { m_FolderType, rguidOther };
    PROPERTYKEY keyStack = PKEY_NullShell;

    if (FAILED(SHGetTopViewDescription(&Key, IID_PPV_ARG(ITopViewDescription, &spOther))))
        return TRUE;
    if (FAILED(spOther->GetStackByProperty(&keyStack)))
        return TRUE;
    return !IsEqualPropertyKey(keyStack, m_StackBy);
}

/* Opening a stack switches to a view that does not stack the same way */
STDMETHODIMP
CTopViewDesc::GetChildTopViewID(
    _Out_ GUID *pguidView)
{
    CComPtr<IFolderTypeDescription> spType;

    *pguidView = m_ChildViewId;
    if (FtIsNullGuid(*pguidView) && !FtIsNullKey(m_StackBy) &&
        SUCCEEDED(FtGetFolderTypeObject(m_FolderType, IID_PPV_ARG(IFolderTypeDescription, &spType))))
    {
        GUID guidDefault = GUID_NULL;

        if (SUCCEEDED(spType->GetDefaultTopViewID(&guidDefault)) && OtherViewStacksDifferently(guidDefault))
        {
            *pguidView = guidDefault;
        }
        else
        {
            UINT cViews = 0, iView;

            spType->GetTopViewCount(&cViews);
            for (iView = 0; iView < cViews && FtIsNullGuid(*pguidView); iView++)
            {
                CComPtr<ITopViewDescription> spView;
                GUID guidView = GUID_NULL;

                if (FAILED(spType->GetTopViewAt(iView, IID_PPV_ARG(ITopViewDescription, &spView))))
                    continue;
                if (SUCCEEDED(spView->GetTopViewID(&guidView)) && OtherViewStacksDifferently(guidView))
                    *pguidView = guidView;
            }
        }
    }
    return FtIsNullGuid(*pguidView) ? E_FAIL : S_OK;
}

STDMETHODIMP
CTopViewDesc::GetStackByProperty(
    _Out_ PROPERTYKEY *pkey)
{
    HRESULT hr;

    EnterCriticalSection(&m_Lock);
    hr = GetKeyLocked(m_StackBy, pkey);
    LeaveCriticalSection(&m_Lock);
    return hr;
}

STDMETHODIMP
CTopViewDesc::SetStackByProperty(
    _In_ REFPROPERTYKEY key)
{
    EnterCriticalSection(&m_Lock);
    m_StackBy = key;
    if (!FtIsNullKey(key))
    {
        /* Stacking and grouping exclude each other */
        m_Primary = key;
        m_GroupBy = PKEY_NullShell;
    }
    LeaveCriticalSection(&m_Lock);
    return Save(TRUE);
}

STDMETHODIMP
CTopViewDesc::GetCategorizerData(
    _In_ REFIID riid,
    _Outptr_ void **ppv)
{
    UNREFERENCED_PARAMETER(riid);

    *ppv = NULL;
    if (m_DateCategorizer == (DWORD)-1)
        return E_FAIL;

    /* Date grouping descriptions are not available yet */
    FIXME("Date categorizer %lu\n", m_DateCategorizer);
    return E_NOTIMPL;
}

STDMETHODIMP
CTopViewDesc::GetTopViewVersion(
    _Out_ UINT *pVersion)
{
    EnterCriticalSection(&m_Lock);
    *pVersion = m_Version;
    LeaveCriticalSection(&m_Lock);
    return S_OK;
}

STDMETHODIMP
CTopViewDesc::SetTopViewVersion(
    _In_ UINT Version)
{
    EnterCriticalSection(&m_Lock);
    m_Version = Version;
    LeaveCriticalSection(&m_Lock);
    return Save(FALSE);
}

STDMETHODIMP
CTopViewDesc::GetPrimaryProperty(
    _Out_ PROPERTYKEY *pkey)
{
    HRESULT hr;

    EnterCriticalSection(&m_Lock);
    hr = GetKeyLocked(m_Primary, pkey);
    LeaveCriticalSection(&m_Lock);
    return hr;
}

STDMETHODIMP
CTopViewDesc::GetPrimarySettings(
    _Out_ DWORD *pSettings)
{
    EnterCriticalSection(&m_Lock);
    *pSettings = m_PrimarySettings;
    LeaveCriticalSection(&m_Lock);
    return S_OK;
}

/* Flag characters in the order the list parser expects them */
static
VOID
FtAppendViewFlags(
    _Inout_ CStringW &strList,
    _In_ DWORD vf)
{
    if (vf & PDVF_SHOWBYDEFAULT)
        strList += L'0';
    else if (vf & PDVF_SHOWINPRIMARYLIST)
        strList += L'1';
    else if (vf & PDVF_SHOWINSECONDARYLIST)
        strList += L'2';

    if (vf & PDVF_SHOWONLYIFPRESENT)
        strList += L'*';
    strList += (vf & PDVF_SORTDESCENDING) ? L'-' : L'+';
    if (vf & PDVF_BEGINNEWGROUP)
        strList += L'^';
    if (vf & PDVF_RIGHTALIGN)
        strList += L'/';
    if (vf & PDVF_CENTERALIGN)
        strList += L'|';
    if (vf & PDVF_HIDELABEL)
        strList += L'~';
    if (vf & PDVF_FILLAREA)
        strList += L'#';
    if (vf & PDVF_HIDDEN)
        strList += L'3';
    if (vf & PDVF_CANWRAP)
        strList += L'!';
}

/* Builds the "prop:" string a top view stores for a list */
static
HRESULT
FtStringFromList(
    _In_ IPropertyDescriptionList *pList,
    _Outptr_result_maybenull_ PWSTR *ppszList)
{
    CStringW strList(L"prop:");
    UINT cItems = 0, iItem;
    HRESULT hr;

    *ppszList = NULL;
    hr = pList->GetCount(&cItems);
    if (FAILED(hr))
        return hr;

    for (iItem = 0; iItem < cItems && SUCCEEDED(hr); iItem++)
    {
        CComPtr<IPropertyDescription> spDesc;

        hr = pList->GetAt(iItem, IID_PPV_ARG(IPropertyDescription, &spDesc));
        if (SUCCEEDED(hr))
            hr = FtAppendColumnEntry(strList, spDesc, 0, 0, 0);
    }

    if (FAILED(hr))
        return hr;
    return SHStrDupW(strList, ppszList);
}

STDMETHODIMP
CTopViewDesc::SetColumnPropertyList(
    _In_ IPropertyDescriptionList *pList)
{
    PWSTR pszList = NULL;
    HRESULT hr = FtStringFromList(pList, &pszList);

    if (FAILED(hr))
        return hr;

    EnterCriticalSection(&m_Lock);
    CoTaskMemFree(m_pszColumns);
    m_pszColumns = pszList;
    LeaveCriticalSection(&m_Lock);
    return Save(TRUE);
}

STDMETHODIMP
CTopViewDesc::SetGroupByProperty(
    _In_ REFPROPERTYKEY key,
    _In_ BOOL fAscending)
{
    EnterCriticalSection(&m_Lock);
    m_GroupBy = key;
    if (!FtIsNullKey(key))
    {
        m_Primary = key;
        m_StackBy = PKEY_NullShell;
    }
    m_fGroupAscending = fAscending;
    LeaveCriticalSection(&m_Lock);
    return Save(TRUE);
}

STDMETHODIMP
CTopViewDesc::SetViewMode(
    _In_ UINT Mode)
{
    EnterCriticalSection(&m_Lock);
    m_ViewMode = Mode;
    LeaveCriticalSection(&m_Lock);
    return Save(TRUE);
}

STDMETHODIMP
CTopViewDesc::SetIconSize(
    _In_ UINT Size)
{
    EnterCriticalSection(&m_Lock);
    m_IconSize = Size;
    LeaveCriticalSection(&m_Lock);
    return Save(TRUE);
}

STDMETHODIMP
CTopViewDesc::SetFolderFlags(
    _In_ FOLDERFLAGS Mask,
    _In_ FOLDERFLAGS Flags)
{
    EnterCriticalSection(&m_Lock);
    if (Mask & FWF_HIDEFILENAMES)
        m_fHideFileNames = !!(Flags & FWF_HIDEFILENAMES);
    LeaveCriticalSection(&m_Lock);
    return Save(TRUE);
}

/* Adds one "prop:" entry for pDesc with the flags in vfMask replaced by vfValue */
HRESULT
FtAppendColumnEntry(
    _Inout_ CStringW &strList,
    _In_ IPropertyDescription *pDesc,
    _In_ DWORD vfMask,
    _In_ DWORD vfValue,
    _In_ UINT cxChars)
{
    PROPDESC_VIEW_FLAGS vf = PDVF_DEFAULT;
    PWSTR pszName = NULL;
    HRESULT hr;

    hr = pDesc->GetCanonicalName(&pszName);
    if (FAILED(hr))
        return hr;

    pDesc->GetViewFlags(&vf);
    if (!cxChars)
        pDesc->GetDefaultColumnWidth(&cxChars);

    if (strList.Right(1) != L":")
        strList += L';';
    FtAppendViewFlags(strList, (vf & ~vfMask) | vfValue);
    strList.AppendFormat(L"(%u)", cxChars);
    strList += pszName;
    CoTaskMemFree(pszName);
    return S_OK;
}

/* Sort list entries carry the column's own flags with only the direction changed */
static
HRESULT
FtStringFromSortColumns(
    _In_reads_(cColumns) const SORTCOLUMN *rgColumns,
    _In_ UINT cColumns,
    _Outptr_result_maybenull_ PWSTR *ppszList)
{
    CStringW strList(L"prop:");
    HRESULT hr = S_OK;
    UINT i;

    *ppszList = NULL;
    for (i = 0; i < cColumns && SUCCEEDED(hr); i++)
    {
        CComPtr<IPropertyDescription> spDesc;

        hr = PSGetPropertyDescription(rgColumns[i].propkey, IID_PPV_ARG(IPropertyDescription, &spDesc));
        if (SUCCEEDED(hr))
        {
            hr = FtAppendColumnEntry(strList, spDesc, PDVF_SORTDESCENDING,
                                     (rgColumns[i].direction == SORT_DESCENDING) ? PDVF_SORTDESCENDING : 0, 0);
        }
    }

    if (FAILED(hr))
        return hr;
    return SHStrDupW(strList, ppszList);
}

STDMETHODIMP
CTopViewDesc::SetSortColumns(
    _In_reads_(cColumns) const SORTCOLUMN *rgColumns,
    _In_ UINT cColumns)
{
    PWSTR pszList = NULL;
    HRESULT hr = FtStringFromSortColumns(rgColumns, cColumns, &pszList);

    if (FAILED(hr))
        return hr;

    EnterCriticalSection(&m_Lock);
    CoTaskMemFree(m_pszSortBy);
    m_pszSortBy = pszList;
    LeaveCriticalSection(&m_Lock);
    return Save(TRUE);
}

STDMETHODIMP
CTopViewDesc::Unused32()
{
    return E_NOTIMPL;
}

STDMETHODIMP
CTopViewDesc::AddRelatedFolderType(
    _In_ REFFOLDERTYPEID ftid)
{
    GUID *pGrown;
    HRESULT hr = S_OK;

    EnterCriticalSection(&m_Lock);
    pGrown = (GUID *)CoTaskMemRealloc(m_pRelatedTypes, (m_cRelatedTypes + 1) * sizeof(*pGrown));
    if (pGrown)
    {
        m_pRelatedTypes = pGrown;
        m_pRelatedTypes[m_cRelatedTypes++] = ftid;
    }
    else
    {
        hr = E_OUTOFMEMORY;
    }
    LeaveCriticalSection(&m_Lock);
    return hr;
}

STDMETHODIMP
CTopViewDesc::ClearUserSettings()
{
    WCHAR szKey[MAX_PATH];
    HRESULT hr = PersistenceKey(szKey);

    if (SUCCEEDED(hr))
    {
        SHDeleteKeyW(HKEY_CURRENT_USER, szKey);
        NotifyRelatedTypes();
    }
    return hr;
}

static
HRESULT
FtCreateTopView(
    _In_ REFFOLDERTYPEID ftid,
    _In_ REFFOLDERTYPEID ftidRelated,
    _In_ REFGUID rguidView,
    _In_z_ PCWSTR pszDefiningType,
    _Outptr_ IUnknown **ppunk)
{
    CTopViewDesc *pView;
    HRESULT hr;

    *ppunk = NULL;
    pView = new CTopViewDesc(ftid, ftidRelated, rguidView);
    if (!pView)
        return E_OUTOFMEMORY;

    hr = pView->Load(pszDefiningType);
    if (SUCCEEDED(hr))
        hr = pView->QueryInterface(IID_PPV_ARG(IUnknown, ppunk));
    pView->Release();
    return hr;
}

/* Folder type description */

typedef struct _FT_MODIFIER
{
    GUID ftid;
    WCHAR szName[MAX_PATH];
} FT_MODIFIER;

typedef struct _FT_VIEW_ENTRY
{
    GUID guidView;
    DWORD Order;
    IUnknown *punkView;
} FT_VIEW_ENTRY;

class CFolderTypeDesc :
    public IFolderTypeDescription,
    public IObjectWithCachedState
{
public:
    explicit CFolderTypeDesc(_In_ REFFOLDERTYPEID ftid);

    /* IUnknown */
    STDMETHODIMP QueryInterface(_In_ REFIID riid, _Outptr_ void **ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    /* IFolderTypeDescription */
    STDMETHODIMP GetParentFolderType(_Out_ FOLDERTYPEID *pftid) override;
    STDMETHODIMP GetModifiedFolderType(_In_z_ PCWSTR pszModifier, _Out_ FOLDERTYPEID *pftid) override;
    STDMETHODIMP GetExplorerCommandProvider(_Outptr_ IExplorerCommandProvider **ppProvider) override;
    STDMETHODIMP GetCanonicalName(_Outptr_ PWSTR *ppszName) override;
    STDMETHODIMP GetPerceivedType(_Out_ PERCEIVED *pType) override;
    STDMETHODIMP GetTheme(_Outptr_ PWSTR *ppszTheme) override;
    STDMETHODIMP GetLayout(_Out_ DWORD *pLayout) override;
    STDMETHODIMP GetClass(_Outptr_ PWSTR *ppszClass) override;
    STDMETHODIMP GetHelpTopic(_Outptr_ PWSTR *ppszTopic) override;
    STDMETHODIMP GetTopViewPersistence(_Out_ DWORD *pType) override;
    STDMETHODIMP GetViewSettingsPersistence(_Out_ DWORD *pType) override;
    STDMETHODIMP GetFolderTypeMode(_Out_ DWORD *pMode) override;
    STDMETHODIMP GetMostRelevantPropertyList(_In_ REFIID riid, _Outptr_ void **ppv) override;
    STDMETHODIMP GetTopViewCount(_Out_ UINT *pcViews) override;
    STDMETHODIMP GetTopViewAt(_In_ UINT iView, _In_ REFIID riid, _Outptr_ void **ppv) override;
    STDMETHODIMP GetTopViewByID(_In_ REFGUID rguidView, _In_ REFIID riid, _Outptr_ void **ppv) override;
    STDMETHODIMP GetDefaultTopView(_In_ REFIID riid, _Outptr_ void **ppv) override;
    STDMETHODIMP GetDefaultTopViewID(_Out_ GUID *pguidView) override;
    STDMETHODIMP SetDefaultTopViewID(_In_ REFGUID rguidView) override;

    /* IObjectWithCachedState */
    STDMETHODIMP InvalidateCachedState() override;

private:
    ~CFolderTypeDesc();
    VOID Reset();
    HRESULT EnsureName();
    HRESULT EnsureInfo();
    HRESULT LoadInfo(_In_z_ PCWSTR pszType, _In_ BOOL fInherited);
    VOID LoadModifiers(_In_z_ PCWSTR pszType);
    HRESULT LoadTopViews(_In_z_ PCWSTR pszType, _In_ BOOL fInherited);
    VOID FreeTopViews();
    HRESULT InsertTopView(_In_ UINT iAt, _In_ const FT_VIEW_ENTRY &Entry);
    HRESULT ViewByIdLocked(_In_ REFGUID rguidView, _In_ REFIID riid, _Outptr_ void **ppv);

    LONG m_cRef;
    CRITICAL_SECTION m_Lock;
    GUID m_FolderType;
    GUID m_ParentType;
    UINT m_cModifiers;
    FT_MODIFIER *m_pModifiers;
    GUID m_DefaultView;
    WCHAR m_szCanonicalName[MAX_PATH];
    DWORD m_PerceivedType;
    WCHAR m_szTheme[MAX_PATH];
    DWORD m_Layout;
    PWSTR m_pszHelpTopic;
    PWSTR m_pszClass;
    PWSTR m_pszMostRelevant;
    DWORD m_TopViewPersistence;
    DWORD m_ViewSettingsPersistence;
    DWORD m_Mode;
    FT_VIEW_ENTRY *m_pViews;
    UINT m_cViews;
    BOOL m_fLoaded;
};

CFolderTypeDesc::CFolderTypeDesc(
    _In_ REFFOLDERTYPEID ftid) :
    m_cRef(1),
    m_FolderType(ftid),
    m_ParentType(GUID_NULL),
    m_cModifiers(0),
    m_pModifiers(NULL),
    m_DefaultView(GUID_NULL),
    m_PerceivedType(0),
    m_Layout(0),
    m_pszHelpTopic(NULL),
    m_pszClass(NULL),
    m_pszMostRelevant(NULL),
    m_TopViewPersistence(0),
    m_ViewSettingsPersistence(0),
    m_Mode(0),
    m_pViews(NULL),
    m_cViews(0),
    m_fLoaded(FALSE)
{
    m_szCanonicalName[0] = UNICODE_NULL;
    m_szTheme[0] = UNICODE_NULL;
    InitializeCriticalSection(&m_Lock);
}

CFolderTypeDesc::~CFolderTypeDesc()
{
    Reset();
    DeleteCriticalSection(&m_Lock);
}

VOID
CFolderTypeDesc::FreeTopViews()
{
    UINT i;

    for (i = 0; i < m_cViews; i++)
    {
        if (m_pViews[i].punkView)
            m_pViews[i].punkView->Release();
    }
    CoTaskMemFree(m_pViews);
    m_pViews = NULL;
    m_cViews = 0;
}

/* Drops everything loaded so the next call reads the registry again */
VOID
CFolderTypeDesc::Reset()
{
    EnterCriticalSection(&m_Lock);
    m_szCanonicalName[0] = UNICODE_NULL;
    FreeTopViews();
    CoTaskMemFree(m_pszHelpTopic);
    m_pszHelpTopic = NULL;
    CoTaskMemFree(m_pszClass);
    m_pszClass = NULL;
    CoTaskMemFree(m_pszMostRelevant);
    m_pszMostRelevant = NULL;
    CoTaskMemFree(m_pModifiers);
    m_pModifiers = NULL;
    m_cModifiers = 0;
    m_fLoaded = FALSE;
    LeaveCriticalSection(&m_Lock);
}

HRESULT
CFolderTypeDesc::EnsureName()
{
    WCHAR szType[FT_GUID_CCH];
    CComPtr<IPropertyBag> spBag;
    HKEY hTypes;
    LSTATUS Status;
    HRESULT hr;

    if (m_szCanonicalName[0])
        return S_OK;

    Status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, FT_ROOT_KEY, 0, KEY_READ, &hTypes);
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);

    FtGuidText(m_FolderType, szType);
    hr = SHCreatePropertyBagOnRegKey(hTypes, szType, STGM_READ, IID_PPV_ARG(IPropertyBag, &spBag));
    if (SUCCEEDED(hr))
        PSPropertyBag_ReadStr(spBag, L"CanonicalName", m_szCanonicalName, _countof(m_szCanonicalName));
    RegCloseKey(hTypes);
    return hr;
}

HRESULT
CFolderTypeDesc::EnsureInfo()
{
    WCHAR szType[FT_GUID_CCH];

    if (m_fLoaded)
        return S_OK;

    FtGuidText(m_FolderType, szType);
    return LoadInfo(szType, FALSE);
}

/* Modifiers map a name to a variant of this folder type */
VOID
CFolderTypeDesc::LoadModifiers(
    _In_z_ PCWSTR pszType)
{
    WCHAR szKey[MAX_PATH], szName[MAX_PATH], szValue[FT_GUID_CCH];
    DWORD cchName, cbValue, dwType;
    UINT cValues = 0, i;
    HKEY hKey;

    if (FAILED(StringCchPrintfW(szKey, _countof(szKey), FT_ROOT_KEY L"\\%s\\Modifiers", pszType)))
        return;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, szKey, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
        return;

    for (;;)
    {
        cchName = _countof(szName);
        if (RegEnumValueW(hKey, cValues, szName, &cchName, NULL, &dwType, NULL, NULL) != ERROR_SUCCESS)
            break;
        cValues++;
    }

    m_cModifiers = 0;
    if (cValues)
        m_pModifiers = (FT_MODIFIER *)CoTaskMemAlloc(cValues * sizeof(*m_pModifiers));

    if (m_pModifiers)
    {
        m_cModifiers = cValues;
        for (i = 0; i < cValues; i++)
        {
            cchName = _countof(szName);
            cbValue = sizeof(szValue);
            if (RegEnumValueW(hKey, i, szName, &cchName, NULL, &dwType, (LPBYTE)szValue, &cbValue) != ERROR_SUCCESS)
                break;

            szValue[_countof(szValue) - 1] = UNICODE_NULL;
            StringCchCopyW(m_pModifiers[i].szName, _countof(m_pModifiers[i].szName), szName);
            SHCLSIDFromStringW(szValue, &m_pModifiers[i].ftid);
        }
    }
    RegCloseKey(hKey);
}

/* Reads one FolderTypes entry; a parent is read first so the entry overrides it */
HRESULT
CFolderTypeDesc::LoadInfo(
    _In_z_ PCWSTR pszType,
    _In_ BOOL fInherited)
{
    CComPtr<IPropertyBag> spBag;
    WCHAR szParent[FT_GUID_CCH];
    PWSTR pszText;
    HKEY hTypes;
    HRESULT hr;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, FT_ROOT_KEY, 0, KEY_READ, &hTypes) != ERROR_SUCCESS)
        return E_FAIL;

    hr = SHCreatePropertyBagOnRegKey(hTypes, pszType, STGM_READ, IID_PPV_ARG(IPropertyBag, &spBag));
    if (FAILED(hr))
    {
        RegCloseKey(hTypes);
        return hr;
    }

    if (SUCCEEDED(PSPropertyBag_ReadStr(spBag, L"Parent", szParent, _countof(szParent))))
    {
        if (!fInherited)
        {
            m_ParentType = GUID_NULL;
            GUIDFromStringW(szParent, &m_ParentType);
        }
        LoadInfo(szParent, TRUE);

        /* Modifiers never come from the parent */
        CoTaskMemFree(m_pModifiers);
        m_pModifiers = NULL;
        m_cModifiers = 0;
    }

    m_szCanonicalName[0] = UNICODE_NULL;
    PSPropertyBag_ReadStr(spBag, L"CanonicalName", m_szCanonicalName, _countof(m_szCanonicalName));
    PSPropertyBag_ReadDWORD(spBag, L"PerceivedType", &m_PerceivedType);
    PSPropertyBag_ReadStr(spBag, L"Theme", m_szTheme, _countof(m_szTheme));
    PSPropertyBag_ReadDWORD(spBag, L"LayoutType", &m_Layout);
    PSPropertyBag_ReadDWORD(spBag, L"TopViewPersistence", &m_TopViewPersistence);
    PSPropertyBag_ReadDWORD(spBag, L"ViewSettingsPersistence", &m_ViewSettingsPersistence);
    PSPropertyBag_ReadDWORD(spBag, L"Mode", &m_Mode);

    pszText = NULL;
    if (SUCCEEDED(PSPropertyBag_ReadStrAlloc(spBag, L"HelpTopic", &pszText)))
    {
        CoTaskMemFree(m_pszHelpTopic);
        m_pszHelpTopic = pszText;
    }
    pszText = NULL;
    if (SUCCEEDED(PSPropertyBag_ReadStrAlloc(spBag, L"Class", &pszText)))
    {
        CoTaskMemFree(m_pszClass);
        m_pszClass = pszText;
    }
    pszText = NULL;
    if (SUCCEEDED(PSPropertyBag_ReadStrAlloc(spBag, L"MostRelevant", &pszText)))
    {
        CoTaskMemFree(m_pszMostRelevant);
        m_pszMostRelevant = pszText;
    }

    LoadModifiers(pszType);

    /* The host looks up an HKCU DefaultView but reads the machine key again, so only HKLM counts */
    PSPropertyBag_ReadGUID(spBag, L"DefaultView", &m_DefaultView);

    hr = LoadTopViews(pszType, fInherited);
    m_fLoaded = SUCCEEDED(hr);
    RegCloseKey(hTypes);
    return hr;
}

HRESULT
CFolderTypeDesc::InsertTopView(
    _In_ UINT iAt,
    _In_ const FT_VIEW_ENTRY &Entry)
{
    FT_VIEW_ENTRY *pGrown;

    pGrown = (FT_VIEW_ENTRY *)CoTaskMemRealloc(m_pViews, (m_cViews + 1) * sizeof(*pGrown));
    if (!pGrown)
        return E_OUTOFMEMORY;

    m_pViews = pGrown;
    MoveMemory(&m_pViews[iAt + 1], &m_pViews[iAt], (m_cViews - iAt) * sizeof(*m_pViews));
    m_pViews[iAt] = Entry;
    m_cViews++;
    return S_OK;
}

/* Views of a type replace inherited ones unless the type only overrides some of them */
HRESULT
CFolderTypeDesc::LoadTopViews(
    _In_z_ PCWSTR pszType,
    _In_ BOOL fInherited)
{
    WCHAR szKey[MAX_PATH], szView[FT_GUID_CCH];
    DWORD fOverride = 0, cbData, cchView, iKey;
    UINT i;
    HKEY hViews;

    if (FAILED(StringCchPrintfW(szKey, _countof(szKey), FT_ROOT_KEY L"\\%s\\TopViews", pszType)))
        return S_OK;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, szKey, 0, KEY_READ, &hViews) != ERROR_SUCCESS)
        return S_OK;

    cbData = sizeof(fOverride);
    RegGetValueW(hViews, NULL, L"OverrideParentTopViews", RRF_RT_REG_DWORD, NULL, &fOverride, &cbData);

    if (fOverride)
    {
        /* The parent's views now also feed this type */
        for (i = 0; i < m_cViews; i++)
        {
            CComPtr<ITopViewDescription> spParentView;
            CComPtr<ITopViewDescriptionPriv> spPriv;
            TOPVIEWKEY Key = { m_ParentType, m_pViews[i].guidView };

            if (FAILED(SHGetTopViewDescription(&Key, IID_PPV_ARG(ITopViewDescription, &spParentView))))
                continue;
            if (SUCCEEDED(spParentView->QueryInterface(IID_PPV_ARG(ITopViewDescriptionPriv, &spPriv))))
                spPriv->AddRelatedFolderType(m_FolderType);
        }
    }
    else
    {
        FreeTopViews();
    }

    for (iKey = 0; ; iKey++)
    {
        CComPtr<IUnknown> spView;
        GUID guidView = GUID_NULL;
        const GUID *pRelated;

        cchView = _countof(szView);
        if (RegEnumKeyExW(hViews, iKey, szView, &cchView, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;
        if (!GUIDFromStringW(szView, &guidView))
            continue;

        pRelated = (fOverride || fInherited) ? &m_ParentType : &GUID_NULL;
        FtCreateTopView(m_FolderType, *pRelated, guidView, pszType, &spView);

        if (fOverride)
        {
            for (i = 0; i < m_cViews; i++)
            {
                if (!IsEqualGUID(m_pViews[i].guidView, guidView))
                    continue;

                if (m_pViews[i].punkView)
                    m_pViews[i].punkView->Release();
                if (spView)
                {
                    m_pViews[i].punkView = spView;
                    spView.p->AddRef();
                }
                else
                {
                    MoveMemory(&m_pViews[i], &m_pViews[i + 1], (m_cViews - i - 1) * sizeof(*m_pViews));
                    m_cViews--;
                }
                break;
            }
        }
        else if (spView)
        {
            FT_VIEW_ENTRY Entry;
            DWORD Order = 0;
            UINT iAt = 0;

            cbData = sizeof(Order);
            RegGetValueW(hViews, szView, L"Order", RRF_RT_REG_DWORD, NULL, &Order, &cbData);
            while (iAt < m_cViews && m_pViews[iAt].Order < Order)
                iAt++;

            Entry.guidView = guidView;
            Entry.Order = Order;
            Entry.punkView = spView;
            if (SUCCEEDED(InsertTopView(iAt, Entry)))
                spView.p->AddRef();
        }
    }

    RegCloseKey(hViews);
    return S_OK;
}

STDMETHODIMP
CFolderTypeDesc::QueryInterface(
    _In_ REFIID riid,
    _Outptr_ void **ppv)
{
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IFolderTypeDescription))
    {
        *ppv = static_cast<IFolderTypeDescription *>(this);
    }
    else if (IsEqualIID(riid, IID_IObjectWithCachedState))
    {
        *ppv = static_cast<IObjectWithCachedState *>(this);
    }
    else
    {
        *ppv = NULL;
        return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG)
CFolderTypeDesc::AddRef()
{
    return InterlockedIncrement(&m_cRef);
}

STDMETHODIMP_(ULONG)
CFolderTypeDesc::Release()
{
    ULONG cRef = InterlockedDecrement(&m_cRef);

    if (!cRef)
        delete this;
    return cRef;
}

STDMETHODIMP
CFolderTypeDesc::GetParentFolderType(
    _Out_ FOLDERTYPEID *pftid)
{
    HRESULT hr;

    *pftid = FOLDERTYPEID_Invalid;
    EnterCriticalSection(&m_Lock);
    hr = EnsureInfo();
    if (SUCCEEDED(hr))
    {
        if (FtIsNullGuid(m_ParentType))
            hr = E_FAIL;
        else
            *pftid = m_ParentType;
    }
    LeaveCriticalSection(&m_Lock);
    return hr;
}

STDMETHODIMP
CFolderTypeDesc::GetModifiedFolderType(
    _In_z_ PCWSTR pszModifier,
    _Out_ FOLDERTYPEID *pftid)
{
    HRESULT hr;
    UINT i;

    *pftid = FOLDERTYPEID_Invalid;
    EnterCriticalSection(&m_Lock);
    hr = EnsureInfo();
    if (SUCCEEDED(hr))
    {
        hr = E_FAIL;
        for (i = 0; i < m_cModifiers; i++)
        {
            if (!_wcsicmp(m_pModifiers[i].szName, pszModifier))
            {
                *pftid = m_pModifiers[i].ftid;
                hr = S_OK;
                break;
            }
        }
    }
    LeaveCriticalSection(&m_Lock);
    return hr;
}

STDMETHODIMP
CFolderTypeDesc::GetExplorerCommandProvider(
    _Outptr_ IExplorerCommandProvider **ppProvider)
{
    HRESULT hr;

    *ppProvider = NULL;
    EnterCriticalSection(&m_Lock);
    hr = EnsureInfo();
    LeaveCriticalSection(&m_Lock);
    if (FAILED(hr))
        return hr;

    /* Folder type command providers are not available yet */
    FIXME("No command provider for folder types\n");
    return E_NOTIMPL;
}

STDMETHODIMP
CFolderTypeDesc::GetCanonicalName(
    _Outptr_ PWSTR *ppszName)
{
    HRESULT hr;

    *ppszName = NULL;
    EnterCriticalSection(&m_Lock);
    hr = EnsureName();
    if (SUCCEEDED(hr))
        hr = SHStrDupW(m_szCanonicalName, ppszName);
    LeaveCriticalSection(&m_Lock);
    return hr;
}

STDMETHODIMP
CFolderTypeDesc::GetPerceivedType(
    _Out_ PERCEIVED *pType)
{
    HRESULT hr;

    *pType = PERCEIVED_TYPE_UNSPECIFIED;
    EnterCriticalSection(&m_Lock);
    hr = EnsureInfo();
    if (SUCCEEDED(hr))
    {
        *pType = (PERCEIVED)m_PerceivedType;
        hr = m_PerceivedType ? S_OK : E_FAIL;
    }
    LeaveCriticalSection(&m_Lock);
    return hr;
}

STDMETHODIMP
CFolderTypeDesc::GetTheme(
    _Outptr_ PWSTR *ppszTheme)
{
    HRESULT hr;

    *ppszTheme = NULL;
    EnterCriticalSection(&m_Lock);
    hr = EnsureInfo();
    if (SUCCEEDED(hr))
        hr = SHStrDupW(m_szTheme, ppszTheme);
    LeaveCriticalSection(&m_Lock);
    return hr;
}

STDMETHODIMP
CFolderTypeDesc::GetLayout(
    _Out_ DWORD *pLayout)
{
    HRESULT hr;

    *pLayout = 1;
    EnterCriticalSection(&m_Lock);
    hr = EnsureInfo();
    if (SUCCEEDED(hr))
    {
        *pLayout = m_Layout;
        hr = m_Layout ? S_OK : E_FAIL;
    }
    LeaveCriticalSection(&m_Lock);
    return hr;
}

static
HRESULT
FtDupOptional(
    _In_opt_z_ PCWSTR pszValue,
    _Outptr_ PWSTR *ppszCopy)
{
    if (!pszValue)
        return E_NOTIMPL;
    return SHStrDupW(pszValue, ppszCopy);
}

STDMETHODIMP
CFolderTypeDesc::GetClass(
    _Outptr_ PWSTR *ppszClass)
{
    HRESULT hr;

    *ppszClass = NULL;
    EnterCriticalSection(&m_Lock);
    hr = EnsureInfo();
    if (SUCCEEDED(hr))
        hr = FtDupOptional(m_pszClass, ppszClass);
    LeaveCriticalSection(&m_Lock);
    return hr;
}

STDMETHODIMP
CFolderTypeDesc::GetHelpTopic(
    _Outptr_ PWSTR *ppszTopic)
{
    HRESULT hr;

    *ppszTopic = NULL;
    EnterCriticalSection(&m_Lock);
    hr = EnsureInfo();
    if (SUCCEEDED(hr))
        hr = FtDupOptional(m_pszHelpTopic, ppszTopic);
    LeaveCriticalSection(&m_Lock);
    return hr;
}

STDMETHODIMP
CFolderTypeDesc::GetTopViewPersistence(
    _Out_ DWORD *pType)
{
    HRESULT hr;

    *pType = 0;
    EnterCriticalSection(&m_Lock);
    hr = EnsureInfo();
    if (SUCCEEDED(hr))
        *pType = m_TopViewPersistence;
    LeaveCriticalSection(&m_Lock);
    return hr;
}

STDMETHODIMP
CFolderTypeDesc::GetViewSettingsPersistence(
    _Out_ DWORD *pType)
{
    HRESULT hr;

    *pType = 1;
    EnterCriticalSection(&m_Lock);
    hr = EnsureInfo();
    if (SUCCEEDED(hr))
        *pType = m_ViewSettingsPersistence;
    LeaveCriticalSection(&m_Lock);
    return hr;
}

STDMETHODIMP
CFolderTypeDesc::GetFolderTypeMode(
    _Out_ DWORD *pMode)
{
    HRESULT hr;

    *pMode = 0;
    EnterCriticalSection(&m_Lock);
    hr = EnsureInfo();
    if (SUCCEEDED(hr))
        *pMode = m_Mode;
    LeaveCriticalSection(&m_Lock);
    return hr;
}

STDMETHODIMP
CFolderTypeDesc::GetMostRelevantPropertyList(
    _In_ REFIID riid,
    _Outptr_ void **ppv)
{
    HRESULT hr;

    *ppv = NULL;
    EnterCriticalSection(&m_Lock);
    hr = EnsureInfo();
    if (SUCCEEDED(hr))
        hr = PSGetPropertyDescriptionListFromString(m_pszMostRelevant, riid, ppv);
    LeaveCriticalSection(&m_Lock);
    return hr;
}

STDMETHODIMP
CFolderTypeDesc::GetTopViewCount(
    _Out_ UINT *pcViews)
{
    HRESULT hr;

    *pcViews = 0;
    EnterCriticalSection(&m_Lock);
    hr = EnsureInfo();
    if (SUCCEEDED(hr))
        *pcViews = m_cViews;
    LeaveCriticalSection(&m_Lock);
    return hr;
}

STDMETHODIMP
CFolderTypeDesc::GetTopViewAt(
    _In_ UINT iView,
    _In_ REFIID riid,
    _Outptr_ void **ppv)
{
    HRESULT hr;

    *ppv = NULL;
    EnterCriticalSection(&m_Lock);
    hr = EnsureInfo();
    if (SUCCEEDED(hr))
    {
        if (iView < m_cViews && m_pViews[iView].punkView)
            hr = m_pViews[iView].punkView->QueryInterface(riid, ppv);
        else
            hr = E_FAIL;
    }
    LeaveCriticalSection(&m_Lock);
    return hr;
}

HRESULT
CFolderTypeDesc::ViewByIdLocked(
    _In_ REFGUID rguidView,
    _In_ REFIID riid,
    _Outptr_ void **ppv)
{
    HRESULT hr = HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    UINT i;

    for (i = 0; i < m_cViews && FAILED(hr); i++)
    {
        if (IsEqualGUID(m_pViews[i].guidView, rguidView) && m_pViews[i].punkView)
            hr = m_pViews[i].punkView->QueryInterface(riid, ppv);
    }
    return hr;
}

STDMETHODIMP
CFolderTypeDesc::GetTopViewByID(
    _In_ REFGUID rguidView,
    _In_ REFIID riid,
    _Outptr_ void **ppv)
{
    HRESULT hr;

    *ppv = NULL;
    EnterCriticalSection(&m_Lock);
    hr = EnsureInfo();
    if (SUCCEEDED(hr))
        hr = ViewByIdLocked(rguidView, riid, ppv);
    LeaveCriticalSection(&m_Lock);
    return hr;
}

STDMETHODIMP
CFolderTypeDesc::GetDefaultTopView(
    _In_ REFIID riid,
    _Outptr_ void **ppv)
{
    HRESULT hr;

    *ppv = NULL;
    EnterCriticalSection(&m_Lock);
    hr = EnsureInfo();
    if (SUCCEEDED(hr))
    {
        if (!FtIsNullGuid(m_DefaultView))
            hr = ViewByIdLocked(m_DefaultView, riid, ppv);
        else if (m_cViews && m_pViews[0].punkView)
            hr = m_pViews[0].punkView->QueryInterface(riid, ppv);
        else
            hr = E_FAIL;
    }
    LeaveCriticalSection(&m_Lock);
    return hr;
}

STDMETHODIMP
CFolderTypeDesc::GetDefaultTopViewID(
    _Out_ GUID *pguidView)
{
    CComPtr<ITopViewDescription> spView;
    HRESULT hr;

    *pguidView = GUID_NULL;
    hr = GetDefaultTopView(IID_PPV_ARG(ITopViewDescription, &spView));
    if (SUCCEEDED(hr))
        hr = spView->GetTopViewID(pguidView);
    return hr;
}

STDMETHODIMP
CFolderTypeDesc::SetDefaultTopViewID(
    _In_ REFGUID rguidView)
{
    CComPtr<IPropertyBag> spBag;
    WCHAR szType[FT_GUID_CCH];
    HKEY hTypes;
    HRESULT hr;

    if (RegCreateKeyExW(HKEY_CURRENT_USER, FT_ROOT_KEY, 0, NULL, 0, KEY_WRITE, NULL, &hTypes, NULL) != ERROR_SUCCESS)
        return E_FAIL;

    FtGuidText(m_FolderType, szType);
    hr = SHCreatePropertyBagOnRegKey(hTypes, szType, STGM_WRITE | STGM_CREATE, IID_PPV_ARG(IPropertyBag, &spBag));
    if (SUCCEEDED(hr))
    {
        hr = PSPropertyBag_WriteGUID(spBag, L"DefaultView", &rguidView);
        if (SUCCEEDED(hr))
            m_DefaultView = rguidView;
    }
    RegCloseKey(hTypes);
    return hr;
}

STDMETHODIMP
CFolderTypeDesc::InvalidateCachedState()
{
    if (!FtIsNullGuid(m_ParentType))
    {
        CComPtr<IObjectWithCachedState> spParent;

        if (SUCCEEDED(FtGetFolderTypeObject(m_ParentType, IID_PPV_ARG(IObjectWithCachedState, &spParent))))
            spParent->InvalidateCachedState();
    }
    Reset();
    return S_OK;
}

/* One description per folder type lives for the whole process */

typedef struct _FT_CACHE_ENTRY
{
    GUID ftid;
    IFolderTypeDescription *pType;
} FT_CACHE_ENTRY;

static CComAutoCriticalSection g_FtCacheLock;
static FT_CACHE_ENTRY *g_pFtCache = NULL;
static UINT g_cFtCache = 0;

static
HRESULT
FtGetFolderTypeObject(
    _In_ REFFOLDERTYPEID ftid,
    _In_ REFIID riid,
    _Outptr_ void **ppv)
{
    CComPtr<IFolderTypeDescription> spType;
    HRESULT hr = S_OK;
    UINT i;

    *ppv = NULL;
    g_FtCacheLock.Lock();
    for (i = 0; i < g_cFtCache; i++)
    {
        if (IsEqualGUID(g_pFtCache[i].ftid, ftid))
        {
            spType = g_pFtCache[i].pType;
            break;
        }
    }

    if (!spType)
    {
        FT_CACHE_ENTRY *pGrown;
        CFolderTypeDesc *pNew = new CFolderTypeDesc(ftid);

        if (!pNew)
        {
            hr = E_OUTOFMEMORY;
        }
        else
        {
            spType.Attach(static_cast<IFolderTypeDescription *>(pNew));
            pGrown = (FT_CACHE_ENTRY *)CoTaskMemRealloc(g_pFtCache, (g_cFtCache + 1) * sizeof(*pGrown));
            if (pGrown)
            {
                g_pFtCache = pGrown;
                g_pFtCache[g_cFtCache].ftid = ftid;
                g_pFtCache[g_cFtCache].pType = spType;
                spType.p->AddRef();
                g_cFtCache++;
            }
            else
            {
                hr = E_OUTOFMEMORY;
            }
        }
    }
    g_FtCacheLock.Unlock();

    if (SUCCEEDED(hr))
        hr = spType->QueryInterface(riid, ppv);
    return hr;
}

/*************************************************************************
 * SHGetFolderTypeDescription        [SHELL32.823]
 */
EXTERN_C
HRESULT
WINAPI
SHGetFolderTypeDescription(
    _In_ REFFOLDERTYPEID ftid,
    _In_ REFIID riid,
    _Outptr_ void **ppv)
{
    return FtGetFolderTypeObject(ftid, riid, ppv);
}

/*************************************************************************
 * SHGetTopViewDescription        [SHELL32.851]
 */
EXTERN_C
HRESULT
WINAPI
SHGetTopViewDescription(
    _In_ const TOPVIEWKEY *pKey,
    _In_ REFIID riid,
    _Outptr_ void **ppv)
{
    CComPtr<IFolderTypeDescription> spType;
    HRESULT hr;

    *ppv = NULL;
    hr = FtGetFolderTypeObject(pKey->ftid, IID_PPV_ARG(IFolderTypeDescription, &spType));
    if (SUCCEEDED(hr))
        hr = spType->GetTopViewByID(pKey->topViewId, riid, ppv);
    return hr;
}
