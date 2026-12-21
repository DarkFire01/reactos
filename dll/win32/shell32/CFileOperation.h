/*
 * PROJECT:     ReactOS shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     IFileOperation object header
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

EXTERN_C const CLSID CLSID_FileOperation;

/* One queued copy, move, rename, delete or new item request */
typedef struct _FILEOP_REQUEST
{
    UINT uKind;
    IShellItem *psiItem;
    IShellItem *psiDest;
    PWSTR pszName;
    PWSTR pszTemplate;
    DWORD dwAttributes;
    IFileOperationProgressSink *pSink;
} FILEOP_REQUEST, *PFILEOP_REQUEST;

class OrbitTransfer;

class CFileOperation :
    public CComCoClass<CFileOperation, &CLSID_FileOperation>,
    public CComObjectRootEx<CComMultiThreadModelNoCS>,
    public IFileOperation
{
private:
    DWORD m_dwFlags;
    HWND m_hwndOwner;
    BOOL m_fAnyAborted;
    IOperationsProgressDialog *m_popd;
    PFILEOP_REQUEST m_rgRequests;
    UINT m_cRequests;
    UINT m_cAllocRequests;
    IFileOperationProgressSink **m_rgSinks;
    UINT m_cSinks;

    HRESULT _Queue(
        _In_ UINT uKind,
        _In_opt_ IShellItem *psiItem,
        _In_opt_ IShellItem *psiDest,
        _In_opt_ PCWSTR pszName,
        _In_opt_ PCWSTR pszTemplate,
        _In_ DWORD dwAttributes,
        _In_opt_ IFileOperationProgressSink *pSink);

    HRESULT _QueueEach(
        _In_ UINT uKind,
        _In_ IUnknown *punkItems,
        _In_opt_ IShellItem *psiDest,
        _In_opt_ PCWSTR pszName);

    void _ClearRequests();

    DWORD _TransferFlags(
        _In_ UINT uKind);

    void _FirePre(
        _In_ const FILEOP_REQUEST *pReq,
        _In_ DWORD dwFlags);

    void _FirePost(
        _In_ const FILEOP_REQUEST *pReq,
        _In_ DWORD dwFlags,
        _In_ HRESULT hrItem,
        _In_opt_ IShellItem *psiNew);

    HRESULT _CreateNewItem(
        _In_ const FILEOP_REQUEST *pReq,
        _In_ PCWSTR pszTarget);

    HRESULT _PerformRequest(
        _In_ const FILEOP_REQUEST *pReq,
        _Out_ BOOL *pfSkipped,
        _Inout_ OrbitTransfer &Ui,
        _In_ UINT Index);

public:
    CFileOperation();
    ~CFileOperation();

    /* IFileOperation */
    STDMETHOD(Advise)(IFileOperationProgressSink *pfops, DWORD *pdwCookie) override;
    STDMETHOD(Unadvise)(DWORD dwCookie) override;
    STDMETHOD(SetOperationFlags)(DWORD dwOperationFlags) override;
    STDMETHOD(SetProgressMessage)(LPCWSTR pszMessage) override;
    STDMETHOD(SetProgressDialog)(IOperationsProgressDialog *popd) override;
    STDMETHOD(SetProperties)(IPropertyChangeArray *pproparray) override;
    STDMETHOD(SetOwnerWindow)(HWND hwndOwner) override;
    STDMETHOD(ApplyPropertiesToItem)(IShellItem *psiItem) override;
    STDMETHOD(ApplyPropertiesToItems)(IUnknown *punkItems) override;
    STDMETHOD(RenameItem)(IShellItem *psiItem, LPCWSTR pszNewName, IFileOperationProgressSink *pfopsItem) override;
    STDMETHOD(RenameItems)(IUnknown *pUnkItems, LPCWSTR pszNewName) override;
    STDMETHOD(MoveItem)(IShellItem *psiItem, IShellItem *psiDestinationFolder, LPCWSTR pszNewName,
                        IFileOperationProgressSink *pfopsItem) override;
    STDMETHOD(MoveItems)(IUnknown *punkItems, IShellItem *psiDestinationFolder) override;
    STDMETHOD(CopyItem)(IShellItem *psiItem, IShellItem *psiDestinationFolder, LPCWSTR pszCopyName,
                        IFileOperationProgressSink *pfopsItem) override;
    STDMETHOD(CopyItems)(IUnknown *punkItems, IShellItem *psiDestinationFolder) override;
    STDMETHOD(DeleteItem)(IShellItem *psiItem, IFileOperationProgressSink *pfopsItem) override;
    STDMETHOD(DeleteItems)(IUnknown *punkItems) override;
    STDMETHOD(NewItem)(IShellItem *psiDestinationFolder, DWORD dwFileAttributes, LPCWSTR pszName,
                       LPCWSTR pszTemplateName, IFileOperationProgressSink *pfopsItem) override;
    STDMETHOD(PerformOperations)() override;
    STDMETHOD(GetAnyOperationsAborted)(BOOL *pfAnyOperationsAborted) override;

    DECLARE_REGISTRY_RESOURCEID(IDR_FILEOPERATION)
    DECLARE_NOT_AGGREGATABLE(CFileOperation)
    DECLARE_PROTECT_FINAL_CONSTRUCT()

    BEGIN_COM_MAP(CFileOperation)
        COM_INTERFACE_ENTRY_IID(IID_IFileOperation, IFileOperation)
    END_COM_MAP()
};
