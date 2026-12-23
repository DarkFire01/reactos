/*
 * PROJECT:     ReactOS Windows Storage
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Activation entry points of windows.storage.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "storage.hpp"
#include "search.hpp"
#include <shobjidl.h>

namespace
{
    /* shcore.dll passes its own classes on to this table too */
    const rt::ClassEntry WsClasses[] = {
        { L"Windows.Storage.Streams.InMemoryRandomAccessStream", WsCreateInMemoryStreamFactory },
        { L"Windows.Storage.Streams.RandomAccessStream", WsCreateRandomAccessStreamFactory },
        { L"Windows.Storage.Streams.RandomAccessStreamReference", WsCreateStreamReferenceFactory },
        { L"Windows.Storage.StorageFile", WsCreateStorageFileFactory },
        { L"Windows.Storage.StorageFolder", WsCreateStorageFolderFactory },
        { L"Windows.Storage.FileIO", WsCreateFileIOFactory },
        { L"Windows.Storage.PathIO", WsCreatePathIOFactory },
        { L"Windows.Storage.KnownFolders", WsCreateKnownFoldersFactory },
        { L"Windows.Storage.Streams.FileRandomAccessStream", WsCreateFileStreamFactory },
        { L"Windows.Storage.Search.QueryOptions", WsCreateQueryOptionsFactory },
    };
}

extern "C"
HRESULT
WINAPI
DllGetActivationFactory(
    _In_ HSTRING ClassId,
    _Outptr_ IActivationFactory **Factory)
{
    return rt::GetActivationFactory(WsClasses, ClassId, Factory);
}

extern "C"
HRESULT
WINAPI
DllCanUnloadNow(VOID)
{
    return rt::CanUnloadNow();
}

/* Used by Windows.Storage.ApplicationData.dll for its folders; Flags and Package are not used */
extern "C"
HRESULT
WINAPI
STORAGE_CreateStorageItemFromPath_FullTrustCaller_ForPackage(
    _In_ PCWSTR Path,
    _In_ ULONG Flags,
    _In_opt_ PCWSTR Package,
    _In_ REFIID Riid,
    _Outptr_ void **Item)
{
    WsItemInfo Info;
    HRESULT Status;

    UNREFERENCED_PARAMETER(Flags);
    UNREFERENCED_PARAMETER(Package);
    if (!Item)
        return E_POINTER;
    *Item = nullptr;
    if (!Path)
        return E_INVALIDARG;

    try
    {
        Status = WsQueryItem(Path, &Info);
        if (FAILED(Status))
            return Status;
        if (Info.Attributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            rt::ComPtr<ws::IStorageFolder> Folder;
            Status = WsCreateStorageFolder(Info, Folder.Put());
            return FAILED(Status) ? Status : Folder->QueryInterface(Riid, Item);
        }
        rt::ComPtr<ws::IStorageFile> File;
        Status = WsCreateStorageFile(Info, File.Put());
        return FAILED(Status) ? Status : File->QueryInterface(Riid, Item);
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
}

/* The host turns the item into a storage item; a file system item is all this one takes */
extern "C"
HRESULT
WINAPI
STORAGE_CreateStorageItemFromShellItem_FullTrustCaller_ForPackage(
    _In_ IShellItem *ShellItem,
    _In_ ULONG Flags,
    _In_opt_ PCWSTR Package,
    _In_ REFIID Riid,
    _Outptr_ void **Item)
{
    PWSTR Path = nullptr;

    if (!Item)
        return E_POINTER;
    *Item = nullptr;
    if (!ShellItem)
        return E_INVALIDARG;

    HRESULT Status = ShellItem->GetDisplayName(SIGDN_FILESYSPATH, &Path);
    if (FAILED(Status))
        return Status;
    Status = STORAGE_CreateStorageItemFromPath_FullTrustCaller_ForPackage(Path, Flags, Package, Riid, Item);
    CoTaskMemFree(Path);
    return Status;
}

extern "C"
HRESULT
WINAPI
STORAGE_CreateStorageItemFromShellItem_FullTrustCaller(
    _In_ IShellItem *ShellItem,
    _In_ ULONG Flags,
    _In_ REFIID Riid,
    _Outptr_ void **Item)
{
    return STORAGE_CreateStorageItemFromShellItem_FullTrustCaller_ForPackage(ShellItem, Flags, nullptr, Riid, Item);
}
