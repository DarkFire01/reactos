/*
 * PROJECT:     ReactOS Windows Storage
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Storage.StorageFile and StorageFolder over the file system
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "storage.hpp"
#include "search.hpp"
#include <shellapi.h>
#include <shlwapi.h>
#include <strsafe.h>

#include <algorithm>

/* Hands out what an item of this module was made from, for IsEqual */
struct __declspec(uuid("7938ef06-a94a-4694-982e-63a19320d387")) __declspec(novtable) IWsStorageItem : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetItemInfo(WsItemInfo *Info) = 0;
};

namespace
{
    /* FileAttributes keeps read only, directory, archive, temporary and encrypted */
    constexpr DWORD KeptAttributes = 0x4131;

    /* The values of NameCollisionOption and CreationCollisionOption */
    constexpr ULONG CollisionUnique = 0;
    constexpr ULONG CollisionReplace = 1;
    constexpr ULONG CollisionFail = 2;
    constexpr ULONG CollisionOpen = 3;

    HRESULT
    CopyText(
        _In_ std::wstring_view Text,
        _Out_ HSTRING *Value) noexcept
    {
        if (!Value)
            return E_POINTER;
        return rt::MakeString(Text, Value);
    }

    std::wstring
    JoinPath(
        _In_ const std::wstring &Folder,
        _In_ std::wstring_view Name)
    {
        std::wstring Path(Folder);
        if (!Path.empty() && Path.back() != L'\\')
            Path += L'\\';
        Path += Name;
        return Path;
    }

    std::wstring
    ParentOf(
        _In_ const std::wstring &Path)
    {
        const size_t Slash = Path.find_last_of(L'\\');
        if (Slash == std::wstring::npos)
            return std::wstring();
        std::wstring Parent = Path.substr(0, Slash);
        if (Parent.size() == 2 && Parent[1] == L':')
            Parent += L'\\';
        return Parent;
    }

    bool
    Exists(
        _In_ const std::wstring &Path) noexcept
    {
        return GetFileAttributesW(Path.c_str()) != INVALID_FILE_ATTRIBUTES;
    }

    /* "name (2).ext", "name (3).ext" and so on until one is free, as GenerateUniqueName does */
    HRESULT
    UniqueName(
        _In_ const std::wstring &Folder,
        _In_ const std::wstring &Name,
        _In_ bool IsFolder,
        _Out_ std::wstring *Path)
    {
        *Path = JoinPath(Folder, Name);
        if (!Exists(*Path))
            return S_OK;

        const PCWSTR Extension = IsFolder ? Name.c_str() + Name.size() : PathFindExtensionW(Name.c_str());
        const std::wstring Stem(Name.c_str(), Extension);
        for (ULONG Index = 2; Index < 10000; Index++)
        {
            *Path = JoinPath(Folder, Stem + L" (" + std::to_wstring(Index) + L")" + Extension);
            if (!Exists(*Path))
                return S_OK;
        }
        return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
    }

    HRESULT
    RemoveTree(
        _In_ const std::wstring &Path)
    {
        WIN32_FIND_DATAW Data;
        HANDLE Find = FindFirstFileExW(JoinPath(Path, L"*").c_str(), FindExInfoBasic, &Data, FindExSearchNameMatch, nullptr, 0);
        if (Find != INVALID_HANDLE_VALUE)
        {
            do
            {
                if (!wcscmp(Data.cFileName, L".") || !wcscmp(Data.cFileName, L".."))
                    continue;

                const std::wstring Child = JoinPath(Path, Data.cFileName);
                if (Data.dwFileAttributes & FILE_ATTRIBUTE_READONLY)
                    SetFileAttributesW(Child.c_str(), Data.dwFileAttributes & ~FILE_ATTRIBUTE_READONLY);

                HRESULT Status = S_OK;
                if ((Data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(Data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                    Status = RemoveTree(Child);
                else if (Data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                    Status = RemoveDirectoryW(Child.c_str()) ? S_OK : HRESULT_FROM_WIN32(GetLastError());
                else
                    Status = DeleteFileW(Child.c_str()) ? S_OK : HRESULT_FROM_WIN32(GetLastError());
                if (FAILED(Status))
                {
                    FindClose(Find);
                    return Status;
                }
            } while (FindNextFileW(Find, &Data));
            FindClose(Find);
        }
        return RemoveDirectoryW(Path.c_str()) ? S_OK : HRESULT_FROM_WIN32(GetLastError());
    }

    /* Moves an item to the recycle bin without any user interface */
    HRESULT
    Recycle(
        _In_ const std::wstring &Path)
    {
        std::wstring List(Path);
        List.push_back(L'\0');

        SHFILEOPSTRUCTW Operation = {};
        Operation.wFunc = FO_DELETE;
        Operation.pFrom = List.c_str();
        Operation.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT;
        const int Result = SHFileOperationW(&Operation);
        if (Result != 0)
            return HRESULT_FROM_WIN32(Result);
        return Operation.fAnyOperationsAborted ? HRESULT_FROM_WIN32(ERROR_CANCELLED) : S_OK;
    }

    class Provider final : public rt::Object<Provider, ws::IStorageProvider, ws::IStorageProvider2>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.StorageProvider"; }

        STDMETHODIMP
        get_Id(
            HSTRING *Value) override
        {
            return CopyText(L"computer", Value);
        }

        STDMETHODIMP
        get_DisplayName(
            HSTRING *Value) override
        {
            return CopyText(L"This PC", Value);
        }

        STDMETHODIMP
        IsPropertySupportedForPartialFileAsync(
            HSTRING Name,
            IInspectable **Operation) override
        {
            return WsIsPropertySupportedForPartialFileAsync(L"computer", Name, Operation);
        }
    };

    class BasicProperties final : public rt::Object<BasicProperties, wsfp::IBasicProperties, wsfp::IStorageItemExtraProperties>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.FileProperties.BasicProperties"; }

        explicit BasicProperties(
            _In_ WsItemInfo &&Info) noexcept
            : m_Size((Info.Attributes & FILE_ATTRIBUTE_DIRECTORY) ? 0 : Info.Size), m_Modified(Info.Modified), m_Path(std::move(Info.Path))
        {
        }

        STDMETHODIMP
        get_Size(
            UINT64 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Size;
            return S_OK;
        }

        STDMETHODIMP
        get_DateModified(
            wf::DateTime *Value) override
        {
            if (!Value)
                return E_POINTER;
            return WsFileTimeToDateTime(m_Modified, Value);
        }

        STDMETHODIMP
        get_ItemDate(
            wf::DateTime *Value) override
        {
            if (!Value)
                return E_POINTER;
            return WsFileTimeToDateTime(m_Modified, Value);
        }

        STDMETHODIMP
        RetrievePropertiesAsync(
            wfc::IIterable<HSTRING> *Names,
            wf::IAsyncOperation<wfc::IMap<HSTRING, IInspectable *> *> **Operation) override
        {
            return WsRetrievePropertiesAsync(m_Path, Names, Operation);
        }

        STDMETHODIMP
        SavePropertiesAsync(
            wfc::IIterable<wfc::IKeyValuePair<HSTRING, IInspectable *> *> *Values,
            wf::IAsyncAction **Operation) override
        {
            return WsSavePropertiesAsync(m_Path, Values, Operation);
        }

        STDMETHODIMP
        SavePropertiesAsyncOverloadDefault(
            wf::IAsyncAction **Operation) override
        {
            return WsSavePropertiesAsync(m_Path, nullptr, Operation);
        }

    private:
        UINT64 m_Size;
        FILETIME m_Modified;
        std::wstring m_Path;
    };

    using Thumbnail = wf::IAsyncOperation<wsfp::StorageItemThumbnail *>;

    /*
     * What files and folders share. Derived names its StorageItemTypes as ItemKind and lists its own
     * interfaces first, so its default interface is the primary one.
     */
    template <class Derived, class... Own>
    class StorageItem : public rt::Object<Derived, Own..., ws::IStorageItem, ws::IStorageItemProperties, ws::IStorageItemProperties2,
                                          ws::IStorageItem2, ws::IStorageItemPropertiesWithProvider, rt::Cloaked<IWsStorageItem>>
    {
    public:
        explicit StorageItem(
            _In_ const WsItemInfo &Info) : m_Info(Info)
        {
        }

        STDMETHODIMP
        GetItemInfo(
            WsItemInfo *Info) override
        {
            try
            {
                *Info = Snapshot();
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        STDMETHODIMP
        RenameAsyncOverloadDefaultOptions(
            HSTRING Name,
            wf::IAsyncAction **Operation) override
        {
            return RenameAsync(Name, ws::NameCollisionOption_FailIfExists, Operation);
        }

        STDMETHODIMP
        RenameAsync(
            HSTRING Name,
            ws::NameCollisionOption Option,
            wf::IAsyncAction **Operation) override
        {
            std::wstring Checked;

            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            HRESULT Status = WsCheckName(Name, &Checked);
            if (FAILED(Status))
                return WsConvertFileError(Status);
            if (static_cast<ULONG>(Option) > CollisionFail)
                return WsReportError(E_INVALIDARG, L"option");

            rt::ComPtr<Derived> Self(static_cast<Derived *>(this));
            return WsRunAction([Self, Checked = std::move(Checked), Option]() -> HRESULT {
                try
                {
                    return Self->Rename(Checked, static_cast<ULONG>(Option));
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
            }, Operation);
        }

        STDMETHODIMP
        DeleteAsyncOverloadDefaultOptions(
            wf::IAsyncAction **Operation) override
        {
            return DeleteAsync(ws::StorageDeleteOption_Default, Operation);
        }

        STDMETHODIMP
        DeleteAsync(
            ws::StorageDeleteOption Option,
            wf::IAsyncAction **Operation) override
        {
            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            if (Option != ws::StorageDeleteOption_Default && Option != ws::StorageDeleteOption_PermanentDelete)
                return WsReportError(E_INVALIDARG, L"option");

            rt::ComPtr<Derived> Self(static_cast<Derived *>(this));
            return WsRunAction([Self, Option]() -> HRESULT {
                try
                {
                    const WsItemInfo Info = Self->Snapshot();
                    if (Option == ws::StorageDeleteOption_Default)
                        return Recycle(Info.Path);
                    if (Derived::ItemKind == WsKindFolder)
                        return RemoveTree(Info.Path);
                    return DeleteFileW(Info.Path.c_str()) ? S_OK : HRESULT_FROM_WIN32(GetLastError());
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
            }, Operation);
        }

        STDMETHODIMP
        GetBasicPropertiesAsync(
            WsPropertiesOperation **Operation) override
        {
            rt::ComPtr<Derived> Self(static_cast<Derived *>(this));
            return WsRunOperation<WsPropertiesOperation>([Self](wsfp::IBasicProperties **Result) -> HRESULT {
                WsItemInfo Info;
                HRESULT Status;
                try
                {
                    Status = WsQueryItem(Self->Snapshot().Path, &Info);
                }
                catch (...)
                {
                    Status = E_OUTOFMEMORY;
                }
                if (FAILED(Status))
                    return Status;
                return rt::MakeAs<wsfp::IBasicProperties>(new (std::nothrow) BasicProperties(std::move(Info)), Result);
            }, Operation);
        }

        STDMETHODIMP
        get_Name(
            HSTRING *Value) override
        {
            std::scoped_lock Lock(m_Lock);
            return CopyText(PathFindFileNameW(m_Info.Path.c_str()), Value);
        }

        STDMETHODIMP
        get_Path(
            HSTRING *Value) override
        {
            std::scoped_lock Lock(m_Lock);
            return CopyText(m_Info.Path, Value);
        }

        STDMETHODIMP
        get_Attributes(
            ws::FileAttributes *Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            *Value = static_cast<ws::FileAttributes>(m_Info.Attributes & KeptAttributes);
            return S_OK;
        }

        STDMETHODIMP
        get_DateCreated(
            wf::DateTime *Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            return WsFileTimeToDateTime(m_Info.Created, Value);
        }

        STDMETHODIMP
        IsOfType(
            ws::StorageItemTypes Type,
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = static_cast<ULONG>(Type) == Derived::ItemKind;
            return S_OK;
        }

        STDMETHODIMP
        GetThumbnailAsyncOverloadDefaultSizeDefaultOptions(
            wsfp::ThumbnailMode Mode,
            Thumbnail **Operation) override
        {
            return GetThumbnailAsync(Mode, WsDefaultThumbnailSize(Mode), wsfp::ThumbnailOptions_UseCurrentScale, Operation);
        }

        STDMETHODIMP
        GetThumbnailAsyncOverloadDefaultOptions(
            wsfp::ThumbnailMode Mode,
            UINT32 Size,
            Thumbnail **Operation) override
        {
            return GetThumbnailAsync(Mode, Size, wsfp::ThumbnailOptions_UseCurrentScale, Operation);
        }

        STDMETHODIMP
        GetThumbnailAsync(
            wsfp::ThumbnailMode Mode,
            UINT32 Size,
            wsfp::ThumbnailOptions Options,
            Thumbnail **Operation) override
        {
            return ThumbnailOf(Mode, Size, Options, true, Operation);
        }

        /* The name the item was found under, extension included */
        STDMETHODIMP
        get_DisplayName(
            HSTRING *Value) override
        {
            return get_Name(Value);
        }

        STDMETHODIMP
        get_DisplayType(
            HSTRING *Value) override
        {
            SHFILEINFOW Info = {};
            std::wstring Name;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            {
                std::scoped_lock Lock(m_Lock);
                try
                {
                    Name = PathFindFileNameW(m_Info.Path.c_str());
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
            }
            const DWORD Attributes = Derived::ItemKind == WsKindFolder ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
            if (!SHGetFileInfoW(Name.c_str(), Attributes, &Info, sizeof(Info), SHGFI_TYPENAME | SHGFI_USEFILEATTRIBUTES))
                Info.szTypeName[0] = L'\0';
            return CopyText(Info.szTypeName, Value);
        }

        /* Modification time and name, as the in-process item lookup records it */
        STDMETHODIMP
        get_FolderRelativeId(
            HSTRING *Value) override
        {
            WCHAR Id[MAX_PATH + 32];

            if (!Value)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            if (FAILED(StringCchPrintfW(Id, ARRAYSIZE(Id), L"%d\\%d\\%s", static_cast<int>(m_Info.Modified.dwLowDateTime),
                                        static_cast<int>(m_Info.Modified.dwHighDateTime), PathFindFileNameW(m_Info.Path.c_str()))))
            {
                return CopyText(PathFindFileNameW(m_Info.Path.c_str()), Value);
            }
            return CopyText(Id, Value);
        }

        STDMETHODIMP
        get_Properties(
            wsfp::IStorageItemContentProperties **Value) override
        {
            try
            {
                return WsCreateContentProperties(Snapshot().Path, Value);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        GetScaledImageAsThumbnailAsyncOverloadDefaultSizeDefaultOptions(
            wsfp::ThumbnailMode Mode,
            Thumbnail **Operation) override
        {
            return GetScaledImageAsThumbnailAsync(Mode, WsDefaultThumbnailSize(Mode), wsfp::ThumbnailOptions_UseCurrentScale, Operation);
        }

        STDMETHODIMP
        GetScaledImageAsThumbnailAsyncOverloadDefaultOptions(
            wsfp::ThumbnailMode Mode,
            UINT32 Size,
            Thumbnail **Operation) override
        {
            return GetScaledImageAsThumbnailAsync(Mode, Size, wsfp::ThumbnailOptions_UseCurrentScale, Operation);
        }

        STDMETHODIMP
        GetScaledImageAsThumbnailAsync(
            wsfp::ThumbnailMode Mode,
            UINT32 Size,
            wsfp::ThumbnailOptions Options,
            Thumbnail **Operation) override
        {
            return ThumbnailOf(Mode, Size, Options, false, Operation);
        }

        /* A volume root has no parent and completes with none */
        STDMETHODIMP
        GetParentAsync(
            WsFolderOperation **Operation) override
        {
            rt::ComPtr<Derived> Self(static_cast<Derived *>(this));
            return WsRunOperation<WsFolderOperation>([Self](ws::IStorageFolder **Result) -> HRESULT {
                try
                {
                    const WsItemInfo Info = Self->Snapshot();
                    if (PathIsRootW(Info.Path.c_str()))
                        return S_OK;
                    const std::wstring Parent = ParentOf(Info.Path);
                    if (Parent.empty())
                        return S_OK;
                    return WsOpenStorageFolder(Parent, Result);
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
            }, Operation);
        }

        STDMETHODIMP
        IsEqual(
            ws::IStorageItem *Item,
            boolean *Value) override
        {
            rt::ComPtr<IWsStorageItem> Other;
            WsItemInfo Theirs;

            if (!Value)
                return E_POINTER;
            *Value = FALSE;
            if (!Item)
                return WsReportError(E_INVALIDARG, L"item");

            HRESULT Status = Item->QueryInterface(__uuidof(IWsStorageItem), Other.PutVoid());
            if (SUCCEEDED(Status))
                Status = Other->GetItemInfo(&Theirs);
            if (FAILED(Status))
                return WsConvertFileError(Status);

            std::scoped_lock Lock(m_Lock);
            *Value = CompareStringOrdinal(m_Info.Path.c_str(), -1, Theirs.Path.c_str(), -1, TRUE) == CSTR_EQUAL;
            return S_OK;
        }

        STDMETHODIMP
        get_Provider(
            ws::IStorageProvider **Value) override
        {
            return rt::MakeAs<ws::IStorageProvider>(new (std::nothrow) Provider(), Value);
        }

        WsItemInfo
        Snapshot()
        {
            std::scoped_lock Lock(m_Lock);
            return m_Info;
        }

        VOID
        MovedTo(
            _In_ const std::wstring &Path)
        {
            std::scoped_lock Lock(m_Lock);
            m_Info.Path = Path;
        }

        /* Renames the item within its folder */
        HRESULT
        Rename(
            _In_ const std::wstring &Name,
            _In_ ULONG Option)
        {
            const WsItemInfo Info = Snapshot();
            const std::wstring Folder = ParentOf(Info.Path);
            std::wstring Target = JoinPath(Folder, Name);

            if (CompareStringOrdinal(Target.c_str(), -1, Info.Path.c_str(), -1, TRUE) != CSTR_EQUAL)
            {
                if (Option == CollisionUnique)
                {
                    const HRESULT Status = UniqueName(Folder, Name, Derived::ItemKind == WsKindFolder, &Target);
                    if (FAILED(Status))
                        return Status;
                }
                else if (Option == CollisionFail && Exists(Target))
                {
                    return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
                }
            }

            const DWORD Flags = Option == CollisionReplace ? MOVEFILE_REPLACE_EXISTING : 0;
            if (!MoveFileExW(Info.Path.c_str(), Target.c_str(), Flags))
                return HRESULT_FROM_WIN32(GetLastError());
            MovedTo(Target);
            return S_OK;
        }

    private:
        HRESULT
        ThumbnailOf(
            _In_ wsfp::ThumbnailMode Mode,
            _In_ UINT32 Size,
            _In_ wsfp::ThumbnailOptions Options,
            _In_ bool IsThumbnail,
            _Outptr_ Thumbnail **Operation) noexcept
        {
            try
            {
                return WsGetThumbnailAsync(Snapshot().Path, Mode, Size, Options, IsThumbnail, Operation);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

        std::mutex m_Lock;
        WsItemInfo m_Info;
    };

    class StorageFile final : public StorageItem<StorageFile, ws::IStorageFile, wss::IRandomAccessStreamReference, wss::IInputStreamReference,
                                                 ws::IStorageFilePropertiesWithAvailability, ws::IStorageFile2>
    {
    public:
        static constexpr ULONG ItemKind = WsKindFile;
        static const wchar_t *ClassName() { return L"Windows.Storage.StorageFile"; }

        using StorageItem::StorageItem;

        STDMETHODIMP
        get_FileType(
            HSTRING *Value) override
        {
            const WsItemInfo Info = Snapshot();
            return CopyText(PathFindExtensionW(Info.Path.c_str()), Value);
        }

        STDMETHODIMP
        get_ContentType(
            HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            try
            {
                const WsItemInfo Info = Snapshot();
                return CopyText(WsContentTypeFromExtension(PathFindExtensionW(Info.Path.c_str())), Value);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        OpenAsync(
            ws::FileAccessMode Mode,
            WsStreamOperation **Operation) override
        {
            return OpenWithOptionsAsync(Mode, ws::StorageOpenOptions_None, Operation);
        }

        STDMETHODIMP
        OpenWithOptionsAsync(
            ws::FileAccessMode Mode,
            ws::StorageOpenOptions Options,
            WsStreamOperation **Operation) override
        {
            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            if (Mode != ws::FileAccessMode_Read && Mode != ws::FileAccessMode_ReadWrite)
                return WsReportError(E_INVALIDARG, L"accessMode");
            if (static_cast<ULONG>(Options) > ws::StorageOpenOptions_AllowReadersAndWriters)
                return WsReportError(E_INVALIDARG, L"options");

            rt::ComPtr<StorageFile> Self(this);
            return WsRunOperation<WsStreamOperation>([Self, Mode, Options](wss::IRandomAccessStream **Result) -> HRESULT {
                try
                {
                    return WsOpenFileStream(Self->Snapshot().Path, Mode, Options, wss::FileOpenDisposition_OpenExisting, Result);
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
            }, Operation);
        }

        STDMETHODIMP
        OpenTransactedWriteAsync(
            WsTransactionOperation **Operation) override
        {
            return OpenTransactedWriteWithOptionsAsync(ws::StorageOpenOptions_None, Operation);
        }

        /* Readers and writers cannot share a transacted write */
        STDMETHODIMP
        OpenTransactedWriteWithOptionsAsync(
            ws::StorageOpenOptions Options,
            WsTransactionOperation **Operation) override
        {
            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            if (Options == ws::StorageOpenOptions_AllowReadersAndWriters)
                return WsReportError(E_INVALIDARG, L"options");

            rt::ComPtr<StorageFile> Self(this);
            return WsRunOperation<WsTransactionOperation>([Self, Options](ws::IStorageStreamTransaction **Result) -> HRESULT {
                try
                {
                    return WsOpenTransaction(Self->Snapshot().Path, Options, wss::FileOpenDisposition_OpenExisting, Result);
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
            }, Operation);
        }

        STDMETHODIMP
        CopyOverloadDefaultNameAndOptions(
            ws::IStorageFolder *Folder,
            WsFileOperation **Operation) override
        {
            rt::String Name;
            const HRESULT Status = get_Name(Name.Put());
            if (FAILED(Status))
                return Status;
            return CopyOverload(Folder, Name.Get(), ws::NameCollisionOption_FailIfExists, Operation);
        }

        STDMETHODIMP
        CopyOverloadDefaultOptions(
            ws::IStorageFolder *Folder,
            HSTRING Name,
            WsFileOperation **Operation) override
        {
            return CopyOverload(Folder, Name, ws::NameCollisionOption_FailIfExists, Operation);
        }

        STDMETHODIMP
        CopyOverload(
            ws::IStorageFolder *Folder,
            HSTRING Name,
            ws::NameCollisionOption Option,
            WsFileOperation **Operation) override
        {
            std::wstring Destination;
            std::wstring Checked;

            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            if (!Folder)
                return WsReportError(E_INVALIDARG, L"destinationFolder");
            HRESULT Status = WsCheckName(Name, &Checked);
            if (SUCCEEDED(Status))
                Status = WsGetItemPath(Folder, &Destination);
            if (FAILED(Status))
                return WsConvertFileError(Status);
            if (static_cast<ULONG>(Option) > CollisionFail)
                return WsReportError(E_INVALIDARG, L"option");

            rt::ComPtr<StorageFile> Self(this);
            return WsRunOperation<WsFileOperation>(
                [Self, Destination = std::move(Destination), Checked = std::move(Checked), Option](ws::IStorageFile **Result) -> HRESULT {
                    try
                    {
                        std::wstring Target;
                        HRESULT Status = Self->Place(Destination, Checked, static_cast<ULONG>(Option), &Target);
                        if (FAILED(Status))
                            return Status;
                        Status = WsEnsureStreamedContent(Self->Snapshot().Path);
                        if (FAILED(Status))
                            return Status;
                        if (!CopyFileW(Self->Snapshot().Path.c_str(), Target.c_str(), Option != ws::NameCollisionOption_ReplaceExisting))
                            return HRESULT_FROM_WIN32(GetLastError());
                        return WsOpenStorageFile(Target, Result);
                    }
                    catch (...)
                    {
                        return E_OUTOFMEMORY;
                    }
                },
                Operation);
        }

        STDMETHODIMP
        CopyAndReplaceAsync(
            ws::IStorageFile *Replaced,
            wf::IAsyncAction **Operation) override
        {
            std::wstring Target;

            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            if (!Replaced)
                return WsReportError(E_INVALIDARG, L"fileToReplace");
            const HRESULT Status = WsGetItemPath(Replaced, &Target);
            if (FAILED(Status))
                return WsConvertFileError(Status);

            rt::ComPtr<StorageFile> Self(this);
            return WsRunAction([Self, Target = std::move(Target)]() -> HRESULT {
                try
                {
                    const HRESULT Pending = WsEnsureStreamedContent(Self->Snapshot().Path);
                    if (FAILED(Pending))
                        return Pending;
                    if (!CopyFileW(Self->Snapshot().Path.c_str(), Target.c_str(), FALSE))
                        return HRESULT_FROM_WIN32(GetLastError());
                    return S_OK;
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
            }, Operation);
        }

        STDMETHODIMP
        MoveOverloadDefaultNameAndOptions(
            ws::IStorageFolder *Folder,
            wf::IAsyncAction **Operation) override
        {
            rt::String Name;
            const HRESULT Status = get_Name(Name.Put());
            if (FAILED(Status))
                return Status;
            return MoveOverload(Folder, Name.Get(), ws::NameCollisionOption_FailIfExists, Operation);
        }

        STDMETHODIMP
        MoveOverloadDefaultOptions(
            ws::IStorageFolder *Folder,
            HSTRING Name,
            wf::IAsyncAction **Operation) override
        {
            return MoveOverload(Folder, Name, ws::NameCollisionOption_FailIfExists, Operation);
        }

        STDMETHODIMP
        MoveOverload(
            ws::IStorageFolder *Folder,
            HSTRING Name,
            ws::NameCollisionOption Option,
            wf::IAsyncAction **Operation) override
        {
            std::wstring Destination;
            std::wstring Checked;

            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            if (!Folder)
                return WsReportError(E_INVALIDARG, L"destinationFolder");
            HRESULT Status = WsCheckName(Name, &Checked);
            if (SUCCEEDED(Status))
                Status = WsGetItemPath(Folder, &Destination);
            if (FAILED(Status))
                return WsConvertFileError(Status);
            if (static_cast<ULONG>(Option) > CollisionFail)
                return WsReportError(E_INVALIDARG, L"option");

            rt::ComPtr<StorageFile> Self(this);
            return WsRunAction([Self, Destination = std::move(Destination), Checked = std::move(Checked), Option]() -> HRESULT {
                try
                {
                    std::wstring Target;
                    HRESULT Status = Self->Place(Destination, Checked, static_cast<ULONG>(Option), &Target);
                    if (FAILED(Status))
                        return Status;
                    return Self->MoveTo(Target, Option == ws::NameCollisionOption_ReplaceExisting);
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
            }, Operation);
        }

        STDMETHODIMP
        MoveAndReplaceAsync(
            ws::IStorageFile *Replaced,
            wf::IAsyncAction **Operation) override
        {
            std::wstring Target;

            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            if (!Replaced)
                return WsReportError(E_INVALIDARG, L"fileToReplace");
            const HRESULT Status = WsGetItemPath(Replaced, &Target);
            if (FAILED(Status))
                return WsConvertFileError(Status);

            rt::ComPtr<StorageFile> Self(this);
            return WsRunAction([Self, Target = std::move(Target)]() -> HRESULT {
                try
                {
                    return Self->MoveTo(Target, true);
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
            }, Operation);
        }

        STDMETHODIMP
        OpenReadAsync(
            WsOpenOperation **Operation) override
        {
            rt::ComPtr<StorageFile> Self(this);
            return WsRunOperation<WsOpenOperation>([Self](wss::IRandomAccessStreamWithContentType **Result) -> HRESULT {
                try
                {
                    const WsItemInfo Info = Self->Snapshot();
                    rt::ComPtr<wss::IRandomAccessStream> Stream;
                    const HRESULT Status = WsOpenFileStream(Info.Path, ws::FileAccessMode_Read, ws::StorageOpenOptions_None,
                                                            wss::FileOpenDisposition_OpenExisting, Stream.Put());
                    if (FAILED(Status))
                        return Status;
                    return WsCreateContentStream(Stream.Get(), WsContentTypeFromExtension(PathFindExtensionW(Info.Path.c_str())), Result);
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
            }, Operation);
        }

        STDMETHODIMP
        OpenSequentialReadAsync(
            WsInputOperation **Operation) override
        {
            rt::ComPtr<StorageFile> Self(this);
            return WsRunOperation<WsInputOperation>([Self](wss::IInputStream **Result) -> HRESULT {
                try
                {
                    rt::ComPtr<wss::IRandomAccessStream> Stream;
                    const HRESULT Status = WsOpenFileStream(Self->Snapshot().Path, ws::FileAccessMode_Read, ws::StorageOpenOptions_None,
                                                            wss::FileOpenDisposition_OpenExisting, Stream.Put());
                    if (FAILED(Status))
                        return Status;
                    return Stream->GetInputStreamAt(0, Result);
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
            }, Operation);
        }

        STDMETHODIMP
        get_IsAvailable(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = TRUE;
            return S_OK;
        }

    private:
        /* Where a copy or move named Name lands in Destination, given the collision option */
        HRESULT
        Place(
            _In_ const std::wstring &Destination,
            _In_ const std::wstring &Name,
            _In_ ULONG Option,
            _Out_ std::wstring *Target)
        {
            if (Option == CollisionUnique)
                return UniqueName(Destination, Name, false, Target);
            *Target = JoinPath(Destination, Name);
            if (Option == CollisionFail && Exists(*Target))
                return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
            return S_OK;
        }

        HRESULT
        MoveTo(
            _In_ const std::wstring &Target,
            _In_ bool Replace)
        {
            const DWORD Flags = MOVEFILE_COPY_ALLOWED | (Replace ? MOVEFILE_REPLACE_EXISTING : 0);
            if (!MoveFileExW(Snapshot().Path.c_str(), Target.c_str(), Flags))
                return HRESULT_FROM_WIN32(GetLastError());
            MovedTo(Target);
            return S_OK;
        }
    };

    struct ChildList
    {
        std::vector<rt::ComPtr<ws::IStorageFile>> Files;
        std::vector<rt::ComPtr<ws::IStorageFolder>> Folders;
    };

    /* Hidden and system items stay out of listings, as they do for a plain folder query */
    HRESULT
    ListChildren(
        _In_ const std::wstring &Folder,
        _In_ bool WantFiles,
        _In_ bool WantFolders,
        _In_ bool Deep,
        _Inout_ std::vector<WsItemInfo> *Files,
        _Inout_ std::vector<WsItemInfo> *Folders)
    {
        WIN32_FIND_DATAW Data;
        HANDLE Find = FindFirstFileExW(JoinPath(Folder, L"*").c_str(), FindExInfoBasic, &Data, FindExSearchNameMatch, nullptr,
                                       FIND_FIRST_EX_LARGE_FETCH);
        if (Find == INVALID_HANDLE_VALUE)
        {
            const DWORD Error = GetLastError();
            return Error == ERROR_FILE_NOT_FOUND || Error == ERROR_NO_MORE_FILES ? S_OK : HRESULT_FROM_WIN32(Error);
        }

        std::vector<std::wstring> Nested;
        do
        {
            if (!wcscmp(Data.cFileName, L".") || !wcscmp(Data.cFileName, L".."))
                continue;
            if (Data.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM))
                continue;

            WsItemInfo Info;
            Info.Path = JoinPath(Folder, Data.cFileName);
            Info.Attributes = Data.dwFileAttributes;
            Info.Created = Data.ftCreationTime;
            Info.Modified = Data.ftLastWriteTime;
            Info.Size = (static_cast<UINT64>(Data.nFileSizeHigh) << 32) | Data.nFileSizeLow;

            if (Data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            {
                if (Deep && !(Data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                    Nested.push_back(Info.Path);
                if (WantFolders)
                    Folders->push_back(std::move(Info));
            }
            else if (WantFiles)
            {
                Files->push_back(std::move(Info));
            }
        } while (FindNextFileW(Find, &Data));
        FindClose(Find);

        for (const std::wstring &Child : Nested)
        {
            const HRESULT Status = ListChildren(Child, WantFiles, WantFolders, Deep, Files, Folders);
            if (FAILED(Status))
                return Status;
        }
        return S_OK;
    }

    /* Orders items by name the way Explorer does, numbers by value */
    VOID
    SortByName(
        _Inout_ std::vector<WsItemInfo> *Items)
    {
        std::stable_sort(Items->begin(), Items->end(), [](const WsItemInfo &Left, const WsItemInfo &Right) {
            return StrCmpLogicalW(PathFindFileNameW(Left.Path.c_str()), PathFindFileNameW(Right.Path.c_str())) < 0;
        });
    }

    /* The part of a listing from Start, at most Count items long */
    template <class T>
    VOID
    Slice(
        _Inout_ std::vector<T> *Items,
        _In_ UINT32 Start,
        _In_ UINT32 Count)
    {
        if (Start >= Items->size())
        {
            Items->clear();
            return;
        }
        Items->erase(Items->begin(), Items->begin() + Start);
        if (Count < Items->size())
            Items->resize(Count);
    }

    class StorageFolder final
        : public StorageItem<StorageFolder, ws::IStorageFolder, wsse::IStorageFolderQueryOperations, ws::IStorageFolder2>
    {
    public:
        static constexpr ULONG ItemKind = WsKindFolder;
        static const wchar_t *ClassName() { return L"Windows.Storage.StorageFolder"; }

        using StorageItem::StorageItem;

        STDMETHODIMP
        CreateFileAsyncOverloadDefaultOptions(
            HSTRING Name,
            WsFileOperation **Operation) override
        {
            return CreateFileAsync(Name, ws::CreationCollisionOption_FailIfExists, Operation);
        }

        STDMETHODIMP
        CreateFileAsync(
            HSTRING Name,
            ws::CreationCollisionOption Option,
            WsFileOperation **Operation) override
        {
            std::wstring Checked;

            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            const HRESULT Status = WsCheckName(Name, &Checked);
            if (FAILED(Status))
                return WsConvertFileError(Status);
            if (static_cast<ULONG>(Option) > CollisionOpen)
                return WsReportError(E_INVALIDARG, L"options");

            rt::ComPtr<StorageFolder> Self(this);
            return WsRunOperation<WsFileOperation>([Self, Checked = std::move(Checked), Option](ws::IStorageFile **Result) -> HRESULT {
                try
                {
                    std::wstring Path;
                    const HRESULT Status = Self->CreateChild(Checked, static_cast<ULONG>(Option), false, &Path);
                    if (FAILED(Status))
                        return Status;
                    return WsOpenStorageFile(Path, Result);
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
            }, Operation);
        }

        STDMETHODIMP
        CreateFolderAsyncOverloadDefaultOptions(
            HSTRING Name,
            WsFolderOperation **Operation) override
        {
            return CreateFolderAsync(Name, ws::CreationCollisionOption_FailIfExists, Operation);
        }

        STDMETHODIMP
        CreateFolderAsync(
            HSTRING Name,
            ws::CreationCollisionOption Option,
            WsFolderOperation **Operation) override
        {
            std::wstring Checked;

            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            const HRESULT Status = WsCheckName(Name, &Checked);
            if (FAILED(Status))
                return WsConvertFileError(Status);
            if (static_cast<ULONG>(Option) > CollisionOpen)
                return WsReportError(E_INVALIDARG, L"options");

            rt::ComPtr<StorageFolder> Self(this);
            return WsRunOperation<WsFolderOperation>([Self, Checked = std::move(Checked), Option](ws::IStorageFolder **Result) -> HRESULT {
                try
                {
                    std::wstring Path;
                    const HRESULT Status = Self->CreateChild(Checked, static_cast<ULONG>(Option), true, &Path);
                    if (FAILED(Status))
                        return Status;
                    return WsOpenStorageFolder(Path, Result);
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
            }, Operation);
        }

        STDMETHODIMP
        GetFileAsync(
            HSTRING Name,
            WsFileOperation **Operation) override
        {
            std::wstring Path;

            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            const HRESULT Status = ChildPath(Name, &Path);
            if (FAILED(Status))
                return Status;
            return WsRunOperation<WsFileOperation>([Path = std::move(Path)](ws::IStorageFile **Result) -> HRESULT {
                return WsOpenStorageFile(Path, Result);
            }, Operation);
        }

        STDMETHODIMP
        GetFolderAsync(
            HSTRING Name,
            WsFolderOperation **Operation) override
        {
            std::wstring Path;

            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            const HRESULT Status = ChildPath(Name, &Path);
            if (FAILED(Status))
                return Status;
            return WsRunOperation<WsFolderOperation>([Path = std::move(Path)](ws::IStorageFolder **Result) -> HRESULT {
                return WsOpenStorageFolder(Path, Result);
            }, Operation);
        }

        STDMETHODIMP
        GetItemAsync(
            HSTRING Name,
            WsItemOperation **Operation) override
        {
            return LookupItem(Name, false, Operation);
        }

        /* Like GetItemAsync, but an item that is missing or out of reach completes with none */
        STDMETHODIMP
        TryGetItemAsync(
            HSTRING Name,
            WsItemOperation **Operation) override
        {
            return LookupItem(Name, true, Operation);
        }

        STDMETHODIMP
        GetFilesAsyncOverloadDefaultOptionsStartAndCount(
            WsFileListOperation **Operation) override
        {
            return GetFilesAsync(wsse::CommonFileQuery_DefaultQuery, 0, UINT32_MAX, Operation);
        }

        STDMETHODIMP
        GetFoldersAsyncOverloadDefaultOptionsStartAndCount(
            WsFolderListOperation **Operation) override
        {
            return GetFoldersAsync(wsse::CommonFolderQuery_DefaultQuery, 0, UINT32_MAX, Operation);
        }

        STDMETHODIMP
        GetItemsAsyncOverloadDefaultStartAndCount(
            WsItemListOperation **Operation) override
        {
            return GetItemsAsync(0, UINT32_MAX, Operation);
        }

        STDMETHODIMP
        GetIndexedStateAsync(
            IInspectable **Operation) override
        {
            return WsGetIndexedState(Operation);
        }

        STDMETHODIMP
        CreateFileQueryOverloadDefault(
            IInspectable **Value) override
        {
            return CreateFileQuery(wsse::CommonFileQuery_DefaultQuery, Value);
        }

        STDMETHODIMP
        CreateFileQuery(
            wsse::CommonFileQuery Query,
            IInspectable **Value) override
        {
            return WsCreateCommonFileQuery(this, Snapshot().Path, WsQueryFiles, static_cast<ULONG>(Query), Value);
        }

        STDMETHODIMP
        CreateFileQueryWithOptions(
            IInspectable *Options,
            IInspectable **Value) override
        {
            return WsCreateQueryWithOptions(this, Snapshot().Path, WsQueryFiles, Options, Value);
        }

        STDMETHODIMP
        CreateFolderQueryOverloadDefault(
            IInspectable **Value) override
        {
            return CreateFolderQuery(wsse::CommonFolderQuery_DefaultQuery, Value);
        }

        STDMETHODIMP
        CreateFolderQuery(
            wsse::CommonFolderQuery Query,
            IInspectable **Value) override
        {
            return WsCreateCommonFolderQuery(this, Snapshot().Path, static_cast<ULONG>(Query), Value);
        }

        STDMETHODIMP
        CreateFolderQueryWithOptions(
            IInspectable *Options,
            IInspectable **Value) override
        {
            return WsCreateQueryWithOptions(this, Snapshot().Path, WsQueryFolders, Options, Value);
        }

        STDMETHODIMP
        CreateItemQuery(
            IInspectable **Value) override
        {
            return WsCreateCommonFileQuery(this, Snapshot().Path, WsQueryItems, wsse::CommonFileQuery_DefaultQuery, Value);
        }

        STDMETHODIMP
        CreateItemQueryWithOptions(
            IInspectable *Options,
            IInspectable **Value) override
        {
            return WsCreateQueryWithOptions(this, Snapshot().Path, WsQueryItems, Options, Value);
        }

        STDMETHODIMP
        GetFilesAsync(
            wsse::CommonFileQuery Query,
            UINT32 Start,
            UINT32 Count,
            WsFileListOperation **Operation) override
        {
            return WsGetCommonFiles(this, Snapshot().Path, static_cast<ULONG>(Query), Start, Count, Operation);
        }

        STDMETHODIMP
        GetFilesAsyncOverloadDefaultStartAndCount(
            wsse::CommonFileQuery Query,
            WsFileListOperation **Operation) override
        {
            return GetFilesAsync(Query, 0, UINT32_MAX, Operation);
        }

        STDMETHODIMP
        GetFoldersAsync(
            wsse::CommonFolderQuery Query,
            UINT32 Start,
            UINT32 Count,
            WsFolderListOperation **Operation) override
        {
            return WsGetCommonFolders(this, Snapshot().Path, static_cast<ULONG>(Query), Start, Count, Operation);
        }

        STDMETHODIMP
        GetFoldersAsyncOverloadDefaultStartAndCount(
            wsse::CommonFolderQuery Query,
            WsFolderListOperation **Operation) override
        {
            return GetFoldersAsync(Query, 0, UINT32_MAX, Operation);
        }

        /* Folders come ahead of files, each group ordered by name */
        STDMETHODIMP
        GetItemsAsync(
            UINT32 Start,
            UINT32 Count,
            WsItemListOperation **Operation) override
        {
            rt::ComPtr<StorageFolder> Self(this);
            return WsRunOperation<WsItemListOperation>([Self, Start, Count](WsItemList **Result) -> HRESULT {
                try
                {
                    std::vector<WsItemInfo> Files;
                    std::vector<WsItemInfo> Folders;
                    HRESULT Status = ListChildren(Self->Snapshot().Path, true, true, false, &Files, &Folders);
                    if (FAILED(Status))
                        return Status;
                    SortByName(&Folders);
                    SortByName(&Files);
                    Folders.insert(Folders.end(), Files.begin(), Files.end());
                    Slice(&Folders, Start, Count);

                    std::vector<rt::ComPtr<ws::IStorageItem>> Items;
                    for (const WsItemInfo &Info : Folders)
                    {
                        rt::ComPtr<ws::IStorageItem> Item;
                        Status = MakeItem(Info, Item.Put());
                        if (FAILED(Status))
                            return Status;
                        Items.push_back(std::move(Item));
                    }
                    return WsCreateItemList(Items, Result);
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
            }, Operation);
        }

        STDMETHODIMP
        AreQueryOptionsSupported(
            IInspectable *Options,
            boolean *Value) override
        {
            return WsCheckQueryOptions(Options, Value);
        }

        STDMETHODIMP
        IsCommonFolderQuerySupported(
            wsse::CommonFolderQuery Query,
            boolean *Value) override
        {
            return WsCheckCommonFolderQuery(static_cast<ULONG>(Query), Value);
        }

        STDMETHODIMP
        IsCommonFileQuerySupported(
            wsse::CommonFileQuery Query,
            boolean *Value) override
        {
            return WsCheckCommonFileQuery(static_cast<ULONG>(Query), Value);
        }

    private:
        static HRESULT
        MakeItem(
            _In_ const WsItemInfo &Info,
            _Outptr_ ws::IStorageItem **Item) noexcept
        {
            HRESULT Status;
            *Item = nullptr;
            if (Info.Attributes & FILE_ATTRIBUTE_DIRECTORY)
            {
                rt::ComPtr<ws::IStorageFolder> Folder;
                Status = WsCreateStorageFolder(Info, Folder.Put());
                if (SUCCEEDED(Status))
                    Status = Folder->QueryInterface(__uuidof(ws::IStorageItem), reinterpret_cast<void **>(Item));
            }
            else
            {
                rt::ComPtr<ws::IStorageFile> File;
                Status = WsCreateStorageFile(Info, File.Put());
                if (SUCCEEDED(Status))
                    Status = File->QueryInterface(__uuidof(ws::IStorageItem), reinterpret_cast<void **>(Item));
            }
            return Status;
        }

        /* A name, or a path relative to this folder, for the lookup methods */
        HRESULT
        ChildPath(
            _In_ HSTRING Name,
            _Out_ std::wstring *Path) noexcept
        {
            std::wstring Checked;

            HRESULT Status = WsCheckPath(rt::View(Name), WsPathRelative, &Checked);
            if (SUCCEEDED(Status) && !PathIsRelativeW(Checked.c_str()))
                Status = E_INVALIDARG;
            if (FAILED(Status))
                return WsConvertFileError(Status);
            try
            {
                *Path = JoinPath(Snapshot().Path, Checked);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        /* Errors TryGetItemAsync reads as an item that is not there */
        static bool
        IsMissing(
            _In_ HRESULT Status) noexcept
        {
            switch (static_cast<ULONG>(Status))
            {
                case 0x800700DE:
                case 0x80030005:
                case 0x80070002:
                case 0x80070003:
                case 0x80070005:
                case 0x80070015:
                case 0x80070020:
                case 0x80070021:
                case 0x80070035:
                case 0x80070043:
                case 0x800704B3:
                case 0x80270021:
                case 0x80270022:
                case 0x80270027:
                case 0x80270028:
                case 0x80270200:
                case 0x80270201:
                case 0x80270222:
                    return true;
            }
            return false;
        }

        HRESULT
        LookupItem(
            _In_ HSTRING Name,
            _In_ bool Quiet,
            _Outptr_ WsItemOperation **Operation) noexcept
        {
            std::wstring Path;

            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            const HRESULT Status = ChildPath(Name, &Path);
            if (FAILED(Status))
                return Status;
            return WsRunOperation<WsItemOperation>([Path = std::move(Path), Quiet](ws::IStorageItem **Result) -> HRESULT {
                WsItemInfo Info;
                HRESULT Status = WsQueryItem(Path, &Info);
                if (SUCCEEDED(Status))
                    Status = MakeItem(Info, Result);
                if (Quiet && IsMissing(Status))
                    return S_OK;
                return Status;
            }, Operation);
        }

        /*
         * Makes a file or folder named Name. Replacing, or opening what is there, needs the existing
         * item to be of the kind asked for.
         */
        HRESULT
        CreateChild(
            _In_ const std::wstring &Name,
            _In_ ULONG Option,
            _In_ bool IsFolder,
            _Out_ std::wstring *Path)
        {
            const std::wstring Folder = Snapshot().Path;

            if (Option == CollisionUnique)
            {
                HRESULT Status = UniqueName(Folder, Name, IsFolder, Path);
                if (FAILED(Status))
                    return Status;
            }
            else
            {
                *Path = JoinPath(Folder, Name);
            }

            const DWORD Existing = GetFileAttributesW(Path->c_str());
            if (Existing != INVALID_FILE_ATTRIBUTES)
            {
                if (Option == CollisionFail)
                    return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
                if (((Existing & FILE_ATTRIBUTE_DIRECTORY) != 0) != IsFolder)
                    return HRESULT_FROM_WIN32(ERROR_BAD_FILE_TYPE);
                if (Option == CollisionOpen)
                    return S_OK;
                if (IsFolder)
                {
                    HRESULT Status = RemoveTree(*Path);
                    if (FAILED(Status))
                        return Status;
                }
            }

            if (IsFolder)
            {
                if (!CreateDirectoryW(Path->c_str(), nullptr))
                    return HRESULT_FROM_WIN32(GetLastError());
                return S_OK;
            }

            const DWORD Disposition = Option == CollisionReplace ? CREATE_ALWAYS : CREATE_NEW;
            HANDLE File = CreateFileW(Path->c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, Disposition, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (File == INVALID_HANDLE_VALUE)
                return HRESULT_FROM_WIN32(GetLastError());
            CloseHandle(File);
            return S_OK;
        }
    };

    HRESULT
    CheckItem(
        _In_ const WsItemInfo &Info,
        _In_ ULONG Kind) noexcept
    {
        wf::DateTime Time;

        if (Info.Attributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM))
            return E_ACCESSDENIED;
        if (FAILED(WsFileTimeToDateTime(Info.Created, &Time)))
            return E_BOUNDS;
        if (((Info.Attributes & FILE_ATTRIBUTE_DIRECTORY) ? WsKindFolder : WsKindFile) != Kind)
            return HRESULT_FROM_WIN32(ERROR_BAD_FILE_TYPE);
        if (FAILED(WsFileTimeToDateTime(Info.Modified, &Time)))
            return E_BOUNDS;
        return S_OK;
    }

    /* Path is checked and trimmed before the lookup starts, so a bad path fails the call itself */
    HRESULT
    PreparePath(
        _In_ HSTRING Path,
        _Out_ std::wstring *Prepared) noexcept
    {
        std::wstring Trimmed;

        HRESULT Status = WsTrimPath(Path, &Trimmed);
        if (SUCCEEDED(Status))
            Status = WsCheckPath(Trimmed, 0, Prepared);
        return WsConvertFileError(Status);
    }

    class StorageFileStatics final : public rt::ActivationFactory<StorageFileStatics, ws::IStorageFileStatics, ws::IStorageFileStatics2>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.StorageFile"; }

        STDMETHODIMP
        GetFileFromPathAsync(
            HSTRING Path,
            WsFileOperation **Operation) override
        {
            std::wstring Prepared;

            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            const HRESULT Status = PreparePath(Path, &Prepared);
            if (FAILED(Status))
                return Status;
            return WsRunOperation<WsFileOperation>([Prepared = std::move(Prepared)](ws::IStorageFile **Result) -> HRESULT {
                return WsOpenStorageFile(Prepared, Result);
            }, Operation);
        }

        STDMETHODIMP
        GetFileFromApplicationUriAsync(
            wf::IUriRuntimeClass *Uri,
            WsFileOperation **Operation) override
        {
            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            if (!Uri)
                return E_POINTER;
            const HRESULT Status = WsCheckAppUri(Uri);
            if (FAILED(Status))
                return WsConvertFileError(Status);

            rt::ComPtr<wf::IUriRuntimeClass> Address(Uri);
            return WsRunOperation<WsFileOperation>([Address](ws::IStorageFile **Result) -> HRESULT {
                std::wstring Path;
                const HRESULT Status = WsResolveAppUri(Address.Get(), &Path);
                if (FAILED(Status))
                    return Status;
                return WsOpenStorageFile(Path, Result);
            }, Operation);
        }

        /* The thumbnail only feeds the shell's view of a streamed file and is not kept */
        STDMETHODIMP
        CreateStreamedFileAsync(
            HSTRING Name,
            ws::IStreamedFileDataRequestedHandler *Handler,
            wss::IRandomAccessStreamReference *Thumbnail,
            WsFileOperation **Operation) override
        {
            UNREFERENCED_PARAMETER(Thumbnail);
            return WsCreateStreamedFile(Name, nullptr, Handler, nullptr, Operation);
        }

        STDMETHODIMP
        ReplaceWithStreamedFileAsync(
            ws::IStorageFile *Replaced,
            ws::IStreamedFileDataRequestedHandler *Handler,
            wss::IRandomAccessStreamReference *Thumbnail,
            WsFileOperation **Operation) override
        {
            UNREFERENCED_PARAMETER(Thumbnail);
            if (!Replaced)
                return WsReportError(E_INVALIDARG, L"fileToReplace");
            return WsCreateStreamedFile(nullptr, Replaced, Handler, nullptr, Operation);
        }

        STDMETHODIMP
        CreateStreamedFileFromUriAsync(
            HSTRING Name,
            wf::IUriRuntimeClass *Uri,
            wss::IRandomAccessStreamReference *Thumbnail,
            WsFileOperation **Operation) override
        {
            UNREFERENCED_PARAMETER(Thumbnail);
            return WsCreateStreamedFile(Name, nullptr, nullptr, Uri, Operation);
        }

        STDMETHODIMP
        ReplaceWithStreamedFileFromUriAsync(
            ws::IStorageFile *Replaced,
            wf::IUriRuntimeClass *Uri,
            wss::IRandomAccessStreamReference *Thumbnail,
            WsFileOperation **Operation) override
        {
            UNREFERENCED_PARAMETER(Thumbnail);
            if (!Replaced)
                return WsReportError(E_INVALIDARG, L"fileToReplace");
            return WsCreateStreamedFile(nullptr, Replaced, nullptr, Uri, Operation);
        }

        /* Only the calling user is served here */
        STDMETHODIMP
        GetFileFromPathForUserAsync(
            ABI::Windows::System::IUser *User,
            HSTRING Path,
            WsFileOperation **Operation) override
        {
            UNREFERENCED_PARAMETER(User);
            return GetFileFromPathAsync(Path, Operation);
        }
    };

    class StorageFolderStatics final
        : public rt::ActivationFactory<StorageFolderStatics, ws::IStorageFolderStatics, ws::IStorageFolderStatics2>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.StorageFolder"; }

        STDMETHODIMP
        GetFolderFromPathAsync(
            HSTRING Path,
            WsFolderOperation **Operation) override
        {
            std::wstring Prepared;

            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            const HRESULT Status = PreparePath(Path, &Prepared);
            if (FAILED(Status))
                return Status;
            return WsRunOperation<WsFolderOperation>([Prepared = std::move(Prepared)](ws::IStorageFolder **Result) -> HRESULT {
                return WsOpenStorageFolder(Prepared, Result);
            }, Operation);
        }

        STDMETHODIMP
        GetFolderFromPathForUserAsync(
            ABI::Windows::System::IUser *User,
            HSTRING Path,
            WsFolderOperation **Operation) override
        {
            UNREFERENCED_PARAMETER(User);
            return GetFolderFromPathAsync(Path, Operation);
        }
    };
}

HRESULT
WsCreateStorageFile(
    _In_ const WsItemInfo &Info,
    _Outptr_ ws::IStorageFile **File) noexcept
{
    if (!File)
        return E_POINTER;
    *File = nullptr;
    const HRESULT Status = CheckItem(Info, WsKindFile);
    if (FAILED(Status))
        return Status;
    try
    {
        return rt::MakeAs<ws::IStorageFile>(new (std::nothrow) StorageFile(Info), File);
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
}

HRESULT
WsCreateStorageFolder(
    _In_ const WsItemInfo &Info,
    _Outptr_ ws::IStorageFolder **Folder) noexcept
{
    if (!Folder)
        return E_POINTER;
    *Folder = nullptr;
    const HRESULT Status = CheckItem(Info, WsKindFolder);
    if (FAILED(Status))
        return Status;
    try
    {
        return rt::MakeAs<ws::IStorageFolder>(new (std::nothrow) StorageFolder(Info), Folder);
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
}

HRESULT
WsCreateStorageFileFactory(
    IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<StorageFileStatics>(Factory);
}

HRESULT
WsCreateStorageFolderFactory(
    IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<StorageFolderStatics>(Factory);
}
