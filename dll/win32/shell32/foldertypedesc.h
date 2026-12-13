/*
 * PROJECT:     shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Folder type and top view description interfaces
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <propsys.h>

/* {e2ba9629-b18f-4e3a-aba5-42d879e79c80} */
static const IID IID_IFolderTypeDescription =
    { 0xe2ba9629, 0xb18f, 0x4e3a, { 0xab, 0xa5, 0x42, 0xd8, 0x79, 0xe7, 0x9c, 0x80 } };
/* {cd17328b-e4ef-4215-a92d-62a914658f82} */
static const IID IID_IObjectWithCachedState =
    { 0xcd17328b, 0xe4ef, 0x4215, { 0xa9, 0x2d, 0x62, 0xa9, 0x14, 0x65, 0x8f, 0x82 } };
/* {fe812157-522c-46cb-8d53-6efe3dce2c46} */
static const IID IID_ITopViewDescription =
    { 0xfe812157, 0x522c, 0x46cb, { 0x8d, 0x53, 0x6e, 0xfe, 0x3d, 0xce, 0x2c, 0x46 } };
/* {ae8c987d-8797-4ed3-be72-2a47dd938db0}, answered by the same vtable */
static const IID IID_ITopViewDescriptionBase =
    { 0xae8c987d, 0x8797, 0x4ed3, { 0xbe, 0x72, 0x2a, 0x47, 0xdd, 0x93, 0x8d, 0xb0 } };
/* {f0dc6529-f1a4-4d8c-b199-5cabbc70ad64} */
static const IID IID_ITopViewDescriptionPriv =
    { 0xf0dc6529, 0xf1a4, 0x4d8c, { 0xb1, 0x99, 0x5c, 0xab, 0xbc, 0x70, 0xad, 0x64 } };
/* {0facb8d2-6ba0-487d-97b1-4d750d5cf395} */
static const IID IID_IObjectWithUserSettings =
    { 0x0facb8d2, 0x6ba0, 0x487d, { 0x97, 0xb1, 0x4d, 0x75, 0x0d, 0x5c, 0xf3, 0x95 } };
/* {8279feb8-5ca4-45c4-be27-770dcdea1deb} */
static const IID IID_ITopViewAwareItem =
    { 0x8279feb8, 0x5ca4, 0x45c4, { 0xbe, 0x27, 0x77, 0x0d, 0xcd, 0xea, 0x1d, 0xeb } };

/* {82ba0782-5b7a-4569-b5d7-ec83085f08cc} */
static const GUID TOPVIEWID_ByFolderShell =
    { 0x82ba0782, 0x5b7a, 0x4569, { 0xb5, 0xd7, 0xec, 0x83, 0x08, 0x5f, 0x08, 0xcc } };

typedef struct _TOPVIEWKEY
{
    FOLDERTYPEID ftid;
    GUID topViewId;
} TOPVIEWKEY, *PTOPVIEWKEY;

/* Logical view modes kept in a top view (FOLDERLOGICALVIEWMODE) */
#define SHELL_FLVM_UNSPECIFIED  ((UINT)-1)
#define SHELL_FLVM_DETAILS      1
#define SHELL_FLVM_TILES        2
#define SHELL_FLVM_ICONS        3
#define SHELL_FLVM_LIST         4
#define SHELL_FLVM_CONTENT      5

MIDL_INTERFACE("e2ba9629-b18f-4e3a-aba5-42d879e79c80")
IFolderTypeDescription : public IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetParentFolderType(_Out_ FOLDERTYPEID *pftid) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetModifiedFolderType(_In_z_ PCWSTR pszModifier, _Out_ FOLDERTYPEID *pftid) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetExplorerCommandProvider(_Outptr_ IExplorerCommandProvider **ppProvider) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCanonicalName(_Outptr_ PWSTR *ppszName) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPerceivedType(_Out_ PERCEIVED *pType) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetTheme(_Outptr_ PWSTR *ppszTheme) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetLayout(_Out_ DWORD *pLayout) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetClass(_Outptr_ PWSTR *ppszClass) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetHelpTopic(_Outptr_ PWSTR *ppszTopic) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetTopViewPersistence(_Out_ DWORD *pType) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetViewSettingsPersistence(_Out_ DWORD *pType) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetFolderTypeMode(_Out_ DWORD *pMode) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetMostRelevantPropertyList(_In_ REFIID riid, _Outptr_ void **ppv) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetTopViewCount(_Out_ UINT *pcViews) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetTopViewAt(_In_ UINT iView, _In_ REFIID riid, _Outptr_ void **ppv) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetTopViewByID(_In_ REFGUID rguidView, _In_ REFIID riid, _Outptr_ void **ppv) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDefaultTopView(_In_ REFIID riid, _Outptr_ void **ppv) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDefaultTopViewID(_Out_ GUID *pguidView) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultTopViewID(_In_ REFGUID rguidView) = 0;
};

MIDL_INTERFACE("cd17328b-e4ef-4215-a92d-62a914658f82")
IObjectWithCachedState : public IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE InvalidateCachedState() = 0;
};

MIDL_INTERFACE("fe812157-522c-46cb-8d53-6efe3dce2c46")
ITopViewDescription : public IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetColumnPropertyList(_In_ REFIID riid, _Outptr_ void **ppv) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetGroupByProperty(_Out_ PROPERTYKEY *pkey, _Out_ BOOL *pfAscending) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetViewMode(_Out_ UINT *pMode) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetIconSize(_Out_ UINT *pSize) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetFolderFlags(_Out_ FOLDERFLAGS *pMask, _Out_ FOLDERFLAGS *pFlags) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetSortColumns(_Out_writes_(cColumns) SORTCOLUMN *rgColumns, _In_ UINT cColumns, _Out_ UINT *pcFilled) = 0;
    virtual HRESULT STDMETHODCALLTYPE Unused09() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetTopViewName(_Outptr_ PWSTR *ppszName) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetTopViewID(_Out_ GUID *pguidView) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetFolderType(_Out_ FOLDERTYPEID *pftid) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPersistenceBagName(_Outptr_ PWSTR *ppszName) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetHasUserSettings(_Out_ BOOL *pfUser) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetQueryType(_Out_ DWORD *pType) = 0;
    virtual HRESULT STDMETHODCALLTYPE Unused16() = 0;
    virtual HRESULT STDMETHODCALLTYPE Unused17() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetChildTopViewID(_Out_ GUID *pguidView) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetStackByProperty(_Out_ PROPERTYKEY *pkey) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetStackByProperty(_In_ REFPROPERTYKEY key) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCategorizerData(_In_ REFIID riid, _Outptr_ void **ppv) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetTopViewVersion(_Out_ UINT *pVersion) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetTopViewVersion(_In_ UINT Version) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPrimaryProperty(_Out_ PROPERTYKEY *pkey) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPrimarySettings(_Out_ DWORD *pSettings) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetColumnPropertyList(_In_ IPropertyDescriptionList *pList) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetGroupByProperty(_In_ REFPROPERTYKEY key, _In_ BOOL fAscending) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetViewMode(_In_ UINT Mode) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetIconSize(_In_ UINT Size) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetFolderFlags(_In_ FOLDERFLAGS Mask, _In_ FOLDERFLAGS Flags) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetSortColumns(_In_reads_(cColumns) const SORTCOLUMN *rgColumns, _In_ UINT cColumns) = 0;
    virtual HRESULT STDMETHODCALLTYPE Unused32() = 0;
};

MIDL_INTERFACE("f0dc6529-f1a4-4d8c-b199-5cabbc70ad64")
ITopViewDescriptionPriv : public IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE AddRelatedFolderType(_In_ REFFOLDERTYPEID ftid) = 0;
};

MIDL_INTERFACE("0facb8d2-6ba0-487d-97b1-4d750d5cf395")
IObjectWithUserSettings : public IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE ClearUserSettings() = 0;
};

MIDL_INTERFACE("8279feb8-5ca4-45c4-be27-770dcdea1deb")
ITopViewAwareItem : public IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetTopViewKey(_Out_ TOPVIEWKEY *pKey) = 0;
};

EXTERN_C
HRESULT
WINAPI
SHGetFolderTypeDescription(
    _In_ REFFOLDERTYPEID ftid,
    _In_ REFIID riid,
    _Outptr_ void **ppv);

EXTERN_C
HRESULT
WINAPI
SHGetTopViewDescription(
    _In_ const TOPVIEWKEY *pKey,
    _In_ REFIID riid,
    _Outptr_ void **ppv);

HRESULT
FtAppendColumnEntry(
    _Inout_ CStringW &strList,
    _In_ IPropertyDescription *pDesc,
    _In_ DWORD vfMask,
    _In_ DWORD vfValue,
    _In_ UINT cxChars);

/* propsys bag helpers, not in the SDK headers */
EXTERN_C HRESULT WINAPI PSPropertyBag_ReadStr(IPropertyBag *pBag, LPCWSTR pszName, LPWSTR pszValue, int cch);
EXTERN_C HRESULT WINAPI PSPropertyBag_ReadStrAlloc(IPropertyBag *pBag, LPCWSTR pszName, PWSTR *ppszValue);
EXTERN_C HRESULT WINAPI PSPropertyBag_ReadDWORD(IPropertyBag *pBag, LPCWSTR pszName, DWORD *pValue);
EXTERN_C HRESULT WINAPI PSPropertyBag_ReadBOOL(IPropertyBag *pBag, LPCWSTR pszName, BOOL *pValue);
EXTERN_C HRESULT WINAPI PSPropertyBag_ReadGUID(IPropertyBag *pBag, LPCWSTR pszName, GUID *pValue);
EXTERN_C HRESULT WINAPI PSPropertyBag_WriteStr(IPropertyBag *pBag, LPCWSTR pszName, LPCWSTR pszValue);
EXTERN_C HRESULT WINAPI PSPropertyBag_WriteDWORD(IPropertyBag *pBag, LPCWSTR pszName, DWORD Value);
EXTERN_C HRESULT WINAPI PSPropertyBag_WriteBOOL(IPropertyBag *pBag, LPCWSTR pszName, BOOL Value);
EXTERN_C HRESULT WINAPI PSPropertyBag_WriteGUID(IPropertyBag *pBag, LPCWSTR pszName, const GUID *pValue);
EXTERN_C HRESULT WINAPI PSGetNameFromPropertyKey(REFPROPERTYKEY key, PWSTR *ppszName);
EXTERN_C HRESULT WINAPI PSGetPropertyKeyFromName(PCWSTR pszName, PROPERTYKEY *pkey);

static const PROPERTYKEY PKEY_NullShell = { { 0, 0, 0, { 0, 0, 0, 0, 0, 0, 0, 0 } }, 0 };
