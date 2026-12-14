/*
 * PROJECT:     ReactOS shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     search-ms: namespace, results folder and search item factory
 */

#pragma once

extern const CLSID CLSID_SearchHome;
extern const CLSID CLSID_SearchFolderItemFactory;
extern const IID IID_ISearchFolderItemFactory;

#ifndef __ISearchFolderItemFactory_INTERFACE_DEFINED__
#define __ISearchFolderItemFactory_INTERFACE_DEFINED__
struct DECLSPEC_NOVTABLE ISearchFolderItemFactory : public IUnknown
{
    STDMETHOD(SetDisplayName)(_In_ LPCWSTR pszDisplayName) = 0;
    STDMETHOD(SetFolderTypeID)(_In_ FOLDERTYPEID ftid) = 0;
    STDMETHOD(SetFolderLogicalViewMode)(_In_ int flvm) = 0;
    STDMETHOD(SetIconSize)(_In_ int iIconSize) = 0;
    STDMETHOD(SetVisibleColumns)(_In_ UINT cVisibleColumns, _In_reads_(cVisibleColumns) PROPERTYKEY *rgKey) = 0;
    STDMETHOD(SetSortColumns)(_In_ UINT cSortColumns, _In_reads_(cSortColumns) SORTCOLUMN *rgSortColumns) = 0;
    STDMETHOD(SetGroupColumn)(_In_ REFPROPERTYKEY keyGroup) = 0;
    STDMETHOD(SetStacks)(_In_ UINT cStackKeys, _In_reads_(cStackKeys) PROPERTYKEY *rgStackKeys) = 0;
    STDMETHOD(SetScope)(_In_ IShellItemArray *psiaScope) = 0;
    STDMETHOD(SetCondition)(_In_ IUnknown *pCondition) = 0;
    STDMETHOD(GetShellItem)(_In_ REFIID riid, _Outptr_ void **ppv) = 0;
    STDMETHOD(GetIDList)(_Outptr_ PIDLIST_ABSOLUTE *ppidl) = 0;
};
#endif

HRESULT
SHELL32_ParseSearchUrl(
    _In_ PCWSTR pszUrl,
    _Outptr_ PIDLIST_ABSOLUTE *ppidl);

HRESULT
SHELL32_CreateSearchIDList(
    _In_ PCIDLIST_ABSOLUTE pidlScope,
    _In_ PCWSTR pszQuery,
    _Outptr_ PIDLIST_ABSOLUTE *ppidl);

HRESULT
SHELL32_GetSearchIDListScope(
    _In_opt_ PCIDLIST_ABSOLUTE pidl,
    _Out_ CStringW &Query,
    _Outptr_ PIDLIST_ABSOLUTE *ppidlScope);

/* Root of all search-ms: items; children carry the search URL */
class CSearchHomeFolder :
    public CComCoClass<CSearchHomeFolder, &CLSID_SearchHome>,
    public CComObjectRootEx<CComMultiThreadModelNoCS>,
    public IShellFolder2,
    public IPersistFolder2
{
    CComHeapPtr<ITEMIDLIST> m_pidlRoot;

public:
    // IShellFolder
    STDMETHOD(ParseDisplayName)(HWND hwndOwner, LPBC pbc, LPOLESTR lpszDisplayName, DWORD *pchEaten, PIDLIST_RELATIVE *ppidl, DWORD *pdwAttributes) override;
    STDMETHOD(EnumObjects)(HWND hwndOwner, DWORD dwFlags, LPENUMIDLIST *ppEnumIDList) override;
    STDMETHOD(BindToObject)(PCUIDLIST_RELATIVE pidl, LPBC pbcReserved, REFIID riid, LPVOID *ppvOut) override;
    STDMETHOD(BindToStorage)(PCUIDLIST_RELATIVE pidl, LPBC pbcReserved, REFIID riid, LPVOID *ppvOut) override;
    STDMETHOD(CompareIDs)(LPARAM lParam, PCUIDLIST_RELATIVE pidl1, PCUIDLIST_RELATIVE pidl2) override;
    STDMETHOD(CreateViewObject)(HWND hwndOwner, REFIID riid, LPVOID *ppvOut) override;
    STDMETHOD(GetAttributesOf)(UINT cidl, PCUITEMID_CHILD_ARRAY apidl, DWORD *rgfInOut) override;
    STDMETHOD(GetUIObjectOf)(HWND hwndOwner, UINT cidl, PCUITEMID_CHILD_ARRAY apidl, REFIID riid, UINT *prgfInOut, LPVOID *ppvOut) override;
    STDMETHOD(GetDisplayNameOf)(PCUITEMID_CHILD pidl, DWORD dwFlags, LPSTRRET strRet) override;
    STDMETHOD(SetNameOf)(HWND hwndOwner, PCUITEMID_CHILD pidl, LPCOLESTR lpName, DWORD dwFlags, PITEMID_CHILD *pPidlOut) override;

    // IShellFolder2
    STDMETHOD(GetDefaultSearchGUID)(GUID *pguid) override;
    STDMETHOD(EnumSearches)(IEnumExtraSearch **ppenum) override;
    STDMETHOD(GetDefaultColumn)(DWORD dwRes, ULONG *pSort, ULONG *pDisplay) override;
    STDMETHOD(GetDefaultColumnState)(UINT iColumn, DWORD *pcsFlags) override;
    STDMETHOD(GetDetailsEx)(PCUITEMID_CHILD pidl, const SHCOLUMNID *pscid, VARIANT *pv) override;
    STDMETHOD(GetDetailsOf)(PCUITEMID_CHILD pidl, UINT iColumn, SHELLDETAILS *psd) override;
    STDMETHOD(MapColumnToSCID)(UINT column, SHCOLUMNID *pscid) override;

    // IPersistFolder2
    STDMETHOD(GetClassID)(CLSID *lpClassId) override;
    STDMETHOD(Initialize)(PCIDLIST_ABSOLUTE pidl) override;
    STDMETHOD(GetCurFolder)(PIDLIST_ABSOLUTE *pidl) override;

    DECLARE_NO_REGISTRY()
    DECLARE_NOT_AGGREGATABLE(CSearchHomeFolder)
    DECLARE_PROTECT_FINAL_CONSTRUCT()

    BEGIN_COM_MAP(CSearchHomeFolder)
        COM_INTERFACE_ENTRY_IID(IID_IShellFolder2, IShellFolder2)
        COM_INTERFACE_ENTRY_IID(IID_IShellFolder, IShellFolder)
        COM_INTERFACE_ENTRY_IID(IID_IPersistFolder2, IPersistFolder2)
        COM_INTERFACE_ENTRY_IID(IID_IPersistFolder, IPersistFolder)
        COM_INTERFACE_ENTRY_IID(IID_IPersist, IPersist)
    END_COM_MAP()
};

/* Items matching one search URL; each child wraps the absolute pidl of a real item */
class CSearchResultsFolder :
    public CComObjectRootEx<CComMultiThreadModelNoCS>,
    public IShellFolder2,
    public IPersistFolder2
{
    CComHeapPtr<ITEMIDLIST> m_pidlRoot;
    CStringW m_Url;
    CStringW m_Query;
    CAtlArray<CStringW> m_Scopes;

    HRESULT
    GetRealParent(
        _In_ PCUITEMID_CHILD pidl,
        _Outptr_ IShellFolder **ppsf,
        _Out_ PCUITEMID_CHILD *ppidlLast);

    BOOL
    SameParent(
        _In_ UINT cidl,
        _In_reads_(cidl) PCUITEMID_CHILD_ARRAY apidl);

    HRESULT
    ParentColumnDetails(
        _In_ PCUITEMID_CHILD pidl,
        _In_ UINT iColumn,
        _Out_ SHELLDETAILS *psd);

public:
    // IShellFolder
    STDMETHOD(ParseDisplayName)(HWND hwndOwner, LPBC pbc, LPOLESTR lpszDisplayName, DWORD *pchEaten, PIDLIST_RELATIVE *ppidl, DWORD *pdwAttributes) override;
    STDMETHOD(EnumObjects)(HWND hwndOwner, DWORD dwFlags, LPENUMIDLIST *ppEnumIDList) override;
    STDMETHOD(BindToObject)(PCUIDLIST_RELATIVE pidl, LPBC pbcReserved, REFIID riid, LPVOID *ppvOut) override;
    STDMETHOD(BindToStorage)(PCUIDLIST_RELATIVE pidl, LPBC pbcReserved, REFIID riid, LPVOID *ppvOut) override;
    STDMETHOD(CompareIDs)(LPARAM lParam, PCUIDLIST_RELATIVE pidl1, PCUIDLIST_RELATIVE pidl2) override;
    STDMETHOD(CreateViewObject)(HWND hwndOwner, REFIID riid, LPVOID *ppvOut) override;
    STDMETHOD(GetAttributesOf)(UINT cidl, PCUITEMID_CHILD_ARRAY apidl, DWORD *rgfInOut) override;
    STDMETHOD(GetUIObjectOf)(HWND hwndOwner, UINT cidl, PCUITEMID_CHILD_ARRAY apidl, REFIID riid, UINT *prgfInOut, LPVOID *ppvOut) override;
    STDMETHOD(GetDisplayNameOf)(PCUITEMID_CHILD pidl, DWORD dwFlags, LPSTRRET strRet) override;
    STDMETHOD(SetNameOf)(HWND hwndOwner, PCUITEMID_CHILD pidl, LPCOLESTR lpName, DWORD dwFlags, PITEMID_CHILD *pPidlOut) override;

    // IShellFolder2
    STDMETHOD(GetDefaultSearchGUID)(GUID *pguid) override;
    STDMETHOD(EnumSearches)(IEnumExtraSearch **ppenum) override;
    STDMETHOD(GetDefaultColumn)(DWORD dwRes, ULONG *pSort, ULONG *pDisplay) override;
    STDMETHOD(GetDefaultColumnState)(UINT iColumn, DWORD *pcsFlags) override;
    STDMETHOD(GetDetailsEx)(PCUITEMID_CHILD pidl, const SHCOLUMNID *pscid, VARIANT *pv) override;
    STDMETHOD(GetDetailsOf)(PCUITEMID_CHILD pidl, UINT iColumn, SHELLDETAILS *psd) override;
    STDMETHOD(MapColumnToSCID)(UINT column, SHCOLUMNID *pscid) override;

    // IPersistFolder2
    STDMETHOD(GetClassID)(CLSID *lpClassId) override;
    STDMETHOD(Initialize)(PCIDLIST_ABSOLUTE pidl) override;
    STDMETHOD(GetCurFolder)(PIDLIST_ABSOLUTE *pidl) override;

    DECLARE_NOT_AGGREGATABLE(CSearchResultsFolder)
    DECLARE_PROTECT_FINAL_CONSTRUCT()

    BEGIN_COM_MAP(CSearchResultsFolder)
        COM_INTERFACE_ENTRY_IID(IID_IShellFolder2, IShellFolder2)
        COM_INTERFACE_ENTRY_IID(IID_IShellFolder, IShellFolder)
        COM_INTERFACE_ENTRY_IID(IID_IPersistFolder2, IPersistFolder2)
        COM_INTERFACE_ENTRY_IID(IID_IPersistFolder, IPersistFolder)
        COM_INTERFACE_ENTRY_IID(IID_IPersist, IPersist)
    END_COM_MAP()
};

class CSearchFolderItemFactory :
    public CComCoClass<CSearchFolderItemFactory, &CLSID_SearchFolderItemFactory>,
    public CComObjectRootEx<CComMultiThreadModelNoCS>,
    public ISearchFolderItemFactory
{
    CStringW m_DisplayName;
    CStringW m_Query;
    CAtlArray<CStringW> m_Scopes;

public:
    STDMETHOD(SetDisplayName)(_In_ LPCWSTR pszDisplayName) override;
    STDMETHOD(SetFolderTypeID)(_In_ FOLDERTYPEID ftid) override;
    STDMETHOD(SetFolderLogicalViewMode)(_In_ int flvm) override;
    STDMETHOD(SetIconSize)(_In_ int iIconSize) override;
    STDMETHOD(SetVisibleColumns)(_In_ UINT cVisibleColumns, _In_reads_(cVisibleColumns) PROPERTYKEY *rgKey) override;
    STDMETHOD(SetSortColumns)(_In_ UINT cSortColumns, _In_reads_(cSortColumns) SORTCOLUMN *rgSortColumns) override;
    STDMETHOD(SetGroupColumn)(_In_ REFPROPERTYKEY keyGroup) override;
    STDMETHOD(SetStacks)(_In_ UINT cStackKeys, _In_reads_(cStackKeys) PROPERTYKEY *rgStackKeys) override;
    STDMETHOD(SetScope)(_In_ IShellItemArray *psiaScope) override;
    STDMETHOD(SetCondition)(_In_ IUnknown *pCondition) override;
    STDMETHOD(GetShellItem)(_In_ REFIID riid, _Outptr_ void **ppv) override;
    STDMETHOD(GetIDList)(_Outptr_ PIDLIST_ABSOLUTE *ppidl) override;

    DECLARE_NO_REGISTRY()
    DECLARE_NOT_AGGREGATABLE(CSearchFolderItemFactory)
    DECLARE_PROTECT_FINAL_CONSTRUCT()

    BEGIN_COM_MAP(CSearchFolderItemFactory)
        COM_INTERFACE_ENTRY_IID(IID_ISearchFolderItemFactory, ISearchFolderItemFactory)
    END_COM_MAP()
};
