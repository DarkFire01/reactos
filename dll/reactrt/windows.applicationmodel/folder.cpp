/*
 * PROJECT:     ReactOS Windows.ApplicationModel
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     StorageFolder objects for package locations
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "applicationmodel.hpp"

namespace
{
    using AM_CREATE_ITEM = HRESULT (WINAPI *)(IShellItem *ShellItem, ULONG Flags, PCWSTR Package, REFIID Riid, void **Item);
    using FolderOperation = wf::IAsyncOperation<ws::StorageFolder *>;
    using FolderCompleted = wf::IAsyncOperationCompletedHandler<ws::StorageFolder *>;

    /* windows.storage.dll's full trust item factory, or nullptr when it does not have one */
    AM_CREATE_ITEM
    ItemFactory()
    {
        static std::atomic<AM_CREATE_ITEM> Found{ nullptr };
        static std::atomic<bool> Looked{ false };

        if (!Looked.load())
        {
            HMODULE Storage = LoadLibraryW(L"windows.storage.dll");
            if (Storage)
                Found.store(reinterpret_cast<AM_CREATE_ITEM>(GetProcAddress(Storage, "STORAGE_CreateStorageItemFromShellItem_FullTrustCaller_ForPackage")));
            Looked.store(true);
        }
        return Found.load();
    }

    /* The public route: StorageFolder.GetFolderFromPathAsync, waited for */
    HRESULT
    FolderThroughStatics(
        _In_ PCWSTR Path,
        _Outptr_result_maybenull_ ws::IStorageFolder **Folder)
    {
        rt::ComPtr<ws::IStorageFolderStatics> Statics;
        rt::ComPtr<FolderOperation> Operation;
        rt::StringReference ClassName(L"Windows.Storage.StorageFolder");
        rt::StringReference Location(Path);

        HRESULT Status = RoGetActivationFactory(ClassName.Get(), __uuidof(ws::IStorageFolderStatics), Statics.PutVoid());
        if (SUCCEEDED(Status))
            Status = Statics->GetFolderFromPathAsync(Location.Get(), Operation.Put());
        if (FAILED(Status))
            return Status;

        HANDLE Done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!Done)
            return HRESULT_FROM_WIN32(GetLastError());

        rt::ComPtr<FolderCompleted> Handler = rt::MakeDelegate<FolderCompleted>([Done](auto, auto) -> HRESULT {
            SetEvent(Done);
            return S_OK;
        });
        Status = Handler ? Operation->put_Completed(Handler.Get()) : E_OUTOFMEMORY;
        if (SUCCEEDED(Status))
        {
            if (WaitForSingleObject(Done, INFINITE) != WAIT_OBJECT_0)
                Status = E_UNEXPECTED;
            else
                Status = Operation->GetResults(Folder);
        }
        CloseHandle(Done);
        return Status;
    }
}

HRESULT
AmFolderFromPath(
    _In_ PCWSTR Path,
    _In_ PCWSTR FamilyName,
    _Outptr_result_maybenull_ ws::IStorageFolder **Folder) noexcept
{
    rt::ComPtr<IShellItem> Item;

    *Folder = nullptr;
    const AM_CREATE_ITEM CreateItem = ItemFactory();
    if (!CreateItem)
        return FolderThroughStatics(Path, Folder);

    HRESULT Status = SHCreateItemFromParsingName(Path, nullptr, __uuidof(IShellItem), Item.PutVoid());
    if (FAILED(Status))
        return Status;
    return CreateItem(Item.Get(), 0, FamilyName, __uuidof(ws::IStorageFolder), reinterpret_cast<void **>(Folder));
}
