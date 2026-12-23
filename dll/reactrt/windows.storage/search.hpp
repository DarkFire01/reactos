/*
 * PROJECT:     ReactOS Windows Storage
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Storage.Search query options and query results
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include "storage.hpp"

#include <propsys.h>

/* Property system and shell entry points the SDK headers here do not declare */
extern "C"
{
    HRESULT
    WINAPI
    PSGetPropertyKeyFromName(
        _In_ PCWSTR Name,
        _Out_ PROPERTYKEY *Key);

    HRESULT
    WINAPI
    PSFormatForDisplayAlloc(
        _In_ const PROPERTYKEY &Key,
        _In_ const PROPVARIANT &Value,
        _In_ PROPDESC_FORMAT_FLAGS Flags,
        _Outptr_ PWSTR *Text);

    HRESULT
    WINAPI
    SHGetPropertyStoreFromParsingName(
        _In_ PCWSTR Path,
        _In_opt_ IBindCtx *Context,
        _In_ GETPROPERTYSTOREFLAGS Flags,
        _In_ REFIID Iid,
        _Outptr_ void **Store);
}

/* Types of Windows.Storage.Search, Windows.Data.Text and FileProperties the shared IDL leaves out */
namespace ABI::Windows::Data::Text
{
    struct TextSegment
    {
        UINT32 StartPosition;
        UINT32 Length;
    };
}

namespace ABI::Windows::Storage::FileProperties
{
    enum PropertyPrefetchOptions : int
    {
        PropertyPrefetchOptions_None = 0x0,
        PropertyPrefetchOptions_MusicProperties = 0x1,
        PropertyPrefetchOptions_VideoProperties = 0x2,
        PropertyPrefetchOptions_ImageProperties = 0x4,
        PropertyPrefetchOptions_DocumentProperties = 0x8,
        PropertyPrefetchOptions_BasicProperties = 0x10
    };
}

namespace ABI::Windows::Storage::Search
{
    enum DateStackOption : int
    {
        DateStackOption_None = 0,
        DateStackOption_Year = 1,
        DateStackOption_Month = 2
    };

    enum FolderDepth : int
    {
        FolderDepth_Shallow = 0,
        FolderDepth_Deep = 1
    };

    enum IndexerOption : int
    {
        IndexerOption_UseIndexerWhenAvailable = 0,
        IndexerOption_OnlyUseIndexer = 1,
        IndexerOption_DoNotUseIndexer = 2,
        IndexerOption_OnlyUseIndexerAndOptimizeForIndexedProperties = 3
    };

    struct SortEntry
    {
        HSTRING PropertyName;
        boolean AscendingOrder;
    };

    struct IStorageQueryResultBase;
}

namespace ABI::Windows::Foundation::Collections
{
    using SortEntryAbi = ABI::Windows::Storage::Search::SortEntry;
    using TextSegmentAbi = ABI::Windows::Data::Text::TextSegment;

    template <>
    struct __declspec(uuid("520434a2-acf7-58c9-b47a-2741f2fac2c2")) __declspec(novtable) IIterator<SortEntryAbi> : IIterator_impl<SortEntryAbi>
    {
    };

    template <>
    struct __declspec(uuid("35aff6f9-ef75-5280-bb84-a2bf8317cf35")) __declspec(novtable) IIterable<SortEntryAbi> : IIterable_impl<SortEntryAbi>
    {
    };

    template <>
    struct __declspec(uuid("823c7604-b37b-5465-a169-29497893cdb9")) __declspec(novtable) IVectorView<SortEntryAbi> : IVectorView_impl<SortEntryAbi>
    {
    };

    template <>
    struct __declspec(uuid("d8ea401b-47b3-5254-84f4-eea10c4cf068")) __declspec(novtable) IVector<SortEntryAbi> : IVector_impl<SortEntryAbi>
    {
    };

    template <>
    struct __declspec(uuid("645a39b4-f001-5272-9015-fb4a327179ae")) __declspec(novtable) IIterator<TextSegmentAbi> : IIterator_impl<TextSegmentAbi>
    {
    };

    template <>
    struct __declspec(uuid("5498f4f3-cee4-5b72-9729-815c4ad7b9dc")) __declspec(novtable) IIterable<TextSegmentAbi> : IIterable_impl<TextSegmentAbi>
    {
    };

    template <>
    struct __declspec(uuid("2f245f9d-eb5f-5641-9dcc-6ab1946cc7e6")) __declspec(novtable) IVectorView<TextSegmentAbi> : IVectorView_impl<TextSegmentAbi>
    {
    };

    using TextRangeList = IVectorView<TextSegmentAbi>;

    template <>
    struct __declspec(uuid("77b4daf4-4f4f-5568-90ee-1a32cf0caaea")) __declspec(novtable) IKeyValuePair<HSTRING, TextRangeList *>
        : IKeyValuePair_impl<HSTRING, TextRangeList *>
    {
    };

    template <>
    struct __declspec(uuid("00078aa3-8676-5f06-adf5-ffe5d661d670")) __declspec(novtable) IIterator<IKeyValuePair<HSTRING, TextRangeList *> *>
        : IIterator_impl<IKeyValuePair<HSTRING, TextRangeList *> *>
    {
    };

    template <>
    struct __declspec(uuid("f819a276-b3f5-54d4-b8fd-c9adb7f700e3")) __declspec(novtable) IIterable<IKeyValuePair<HSTRING, TextRangeList *> *>
        : IIterable_impl<IKeyValuePair<HSTRING, TextRangeList *> *>
    {
    };

    template <>
    struct __declspec(uuid("91d443d6-3777-5102-b0bc-3d4183a26ff9")) __declspec(novtable) IMapView<HSTRING, TextRangeList *>
        : IMapView_impl<HSTRING, TextRangeList *>
    {
    };

    template <>
    struct __declspec(uuid("a31b6540-b2b1-536d-818f-8ade7051c3b3")) __declspec(novtable) IMap<HSTRING, TextRangeList *>
        : IMap_impl<HSTRING, TextRangeList *>
    {
    };
}

namespace ABI::Windows::Foundation
{
    using IndexedStateAbi = ABI::Windows::Storage::Search::IndexedState;
    using QueryResultBaseAbi = ABI::Windows::Storage::Search::IStorageQueryResultBase;

    template <>
    struct __declspec(uuid("b67a3cba-f5f7-5e51-968a-385126d1f918")) __declspec(novtable) IAsyncOperationCompletedHandler<IndexedStateAbi>
        : IAsyncOperationCompletedHandler_impl<IndexedStateAbi>
    {
    };

    template <>
    struct __declspec(uuid("88694b1f-f380-574d-8a05-4f67bd52cd11")) __declspec(novtable) IAsyncOperation<IndexedStateAbi>
        : IAsyncOperation_impl<IndexedStateAbi>
    {
    };

    template <>
    struct __declspec(uuid("4ba22861-00c4-597f-b6bf-3af516f3b870")) __declspec(novtable) ITypedEventHandler<QueryResultBaseAbi *, IInspectable *>
        : ITypedEventHandler_impl<QueryResultBaseAbi *, IInspectable *>
    {
    };
}

namespace ABI::Windows::Storage::Search
{
    namespace wfc_ = ABI::Windows::Foundation::Collections;
    namespace wsfp_ = ABI::Windows::Storage::FileProperties;

    using QueryChangedHandler = ABI::Windows::Foundation::ITypedEventHandler<IStorageQueryResultBase *, IInspectable *>;

    struct __declspec(uuid("1e5e46ee-0f45-4838-a8e9-d0479d446c30")) __declspec(novtable) IQueryOptions : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_FileTypeFilter(wfc_::IVector<HSTRING> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_FolderDepth(FolderDepth *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_FolderDepth(FolderDepth Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ApplicationSearchFilter(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ApplicationSearchFilter(HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_UserSearchFilter(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_UserSearchFilter(HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Language(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Language(HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IndexerOption(IndexerOption *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IndexerOption(IndexerOption Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SortOrder(wfc_::IVector<SortEntry> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_GroupPropertyName(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_DateStackOption(DateStackOption *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE SaveToString(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE LoadFromString(HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetThumbnailPrefetch(wsfp_::ThumbnailMode Mode, UINT32 RequestedSize, wsfp_::ThumbnailOptions Options) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetPropertyPrefetch(wsfp_::PropertyPrefetchOptions Options, wfc_::IIterable<HSTRING> *PropertiesToRetrieve) = 0;
    };

    struct __declspec(uuid("032e1f8c-a9c1-4e71-8011-0dee9d4811a3")) __declspec(novtable) IQueryOptionsFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateCommonFileQuery(CommonFileQuery Query, wfc_::IIterable<HSTRING> *FileTypeFilter, IQueryOptions **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreateCommonFolderQuery(CommonFolderQuery Query, IQueryOptions **Value) = 0;
    };

    struct __declspec(uuid("5b9d1026-15c4-44dd-b89a-47a59b7d7c4f")) __declspec(novtable) IQueryOptionsWithProviderFilter : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_StorageProviderIdFilter(wfc_::IVector<HSTRING> **Value) = 0;
    };

    struct __declspec(uuid("c297d70d-7353-47ab-ba58-8c61425dc54b")) __declspec(novtable) IStorageQueryResultBase : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetItemCountAsync(ABI::Windows::Foundation::IAsyncOperation<UINT32> **Operation) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Folder(IStorageFolder **Container) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ContentsChanged(QueryChangedHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ContentsChanged(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_OptionsChanged(QueryChangedHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_OptionsChanged(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE FindStartIndexAsync(IInspectable *Value, ABI::Windows::Foundation::IAsyncOperation<UINT32> **Operation) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetCurrentQueryOptions(IQueryOptions **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE ApplyNewQueryOptions(IQueryOptions *NewQueryOptions) = 0;
    };

    struct __declspec(uuid("52fda447-2baa-412c-b29f-d4b1778efa1e")) __declspec(novtable) IStorageFileQueryResult : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetFilesAsync(UINT32 StartIndex, UINT32 MaxNumberOfItems, WsFileListOperation **Operation) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetFilesAsyncDefaultStartAndCount(WsFileListOperation **Operation) = 0;
    };

    struct __declspec(uuid("4e5db9dd-7141-46c4-8be3-e9dc9e27275c")) __declspec(novtable) IStorageFileQueryResult2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetMatchingPropertiesWithRanges(IStorageFile *File, wfc_::IMap<HSTRING, wfc_::TextRangeList *> **Result) = 0;
    };

    struct __declspec(uuid("6654c911-7d66-46fa-aecf-e4a4baa93ab8")) __declspec(novtable) IStorageFolderQueryResult : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetFoldersAsync(UINT32 StartIndex, UINT32 MaxNumberOfItems, WsFolderListOperation **Operation) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetFoldersAsyncDefaultStartAndCount(WsFolderListOperation **Operation) = 0;
    };

    struct __declspec(uuid("e8948079-9d58-47b8-b2b2-41b07f4795f9")) __declspec(novtable) IStorageItemQueryResult : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetItemsAsync(UINT32 StartIndex, UINT32 MaxNumberOfItems, WsItemListOperation **Operation) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetItemsAsyncDefaultStartAndCount(WsItemListOperation **Operation) = 0;
    };
}

using WsCountOperation = wf::IAsyncOperation<UINT32>;
using WsIndexedStateOperation = wf::IAsyncOperation<wsse::IndexedState>;

template <>
struct rt::InterfaceName<WsCountOperation>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<UInt32>";
};

template <>
struct rt::InterfaceName<WsIndexedStateOperation>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Windows.Storage.Search.IndexedState>";
};

/* StorageItemTypes a query lists */
constexpr ULONG WsQueryFiles = WsKindFile;
constexpr ULONG WsQueryFolders = WsKindFolder;
constexpr ULONG WsQueryItems = WsKindFile | WsKindFolder;

/* One SortOrder entry */
struct WsSortKey
{
    std::wstring Property;
    bool Ascending = true;
};

/* What a query asks for, as SaveToString writes it */
struct WsQuerySpec
{
    ULONG FolderDepth = wsse::FolderDepth_Shallow;
    ULONG IndexerOption = wsse::IndexerOption_DoNotUseIndexer;
    ULONG DateStack = wsse::DateStackOption_None;
    GUID TopView = {};
    std::wstring ApplicationFilter;
    std::wstring UserFilter;
    std::wstring Language;
    std::wstring GroupProperty;
    std::vector<std::wstring> FileTypes;
    std::vector<WsSortKey> Sort;
    std::vector<std::wstring> ProviderIds;
};

HRESULT WsCreateQueryOptionsFactory(IActivationFactory **Factory) noexcept;

/* QueryOptions for a CommonFileQuery or CommonFolderQuery; E_INVALIDARG for a value that is neither */
HRESULT
WsCreateFileQueryOptions(
    _In_ ULONG Query,
    _In_opt_ wfc::IIterable<HSTRING> *FileTypes,
    _Outptr_ wsse::IQueryOptions **Options) noexcept;

HRESULT
WsCreateFolderQueryOptions(
    _In_ ULONG Query,
    _Outptr_ wsse::IQueryOptions **Options) noexcept;

/* QueryOptions loaded from a SaveToString string */
HRESULT
WsLoadQueryOptions(
    _In_opt_ HSTRING Saved,
    _Outptr_ wsse::IQueryOptions **Options) noexcept;

/* Decodes a SaveToString string */
HRESULT
WsDecodeQueryOptions(
    _In_opt_ HSTRING Saved,
    _Out_ WsQuerySpec *Spec) noexcept;

/* The query operations of a file system folder; Types takes WsQuery values */
HRESULT
WsCreateCommonFileQuery(
    _In_ ws::IStorageFolder *Folder,
    _In_ const std::wstring &Path,
    _In_ ULONG Types,
    _In_ ULONG Query,
    _Outptr_ IInspectable **Result) noexcept;

HRESULT
WsCreateCommonFolderQuery(
    _In_ ws::IStorageFolder *Folder,
    _In_ const std::wstring &Path,
    _In_ ULONG Query,
    _Outptr_ IInspectable **Result) noexcept;

HRESULT
WsCreateQueryWithOptions(
    _In_ ws::IStorageFolder *Folder,
    _In_ const std::wstring &Path,
    _In_ ULONG Types,
    _In_opt_ IInspectable *Options,
    _Outptr_ IInspectable **Result) noexcept;

HRESULT
WsGetCommonFiles(
    _In_ ws::IStorageFolder *Folder,
    _In_ const std::wstring &Path,
    _In_ ULONG Query,
    _In_ UINT32 Start,
    _In_ UINT32 Count,
    _Outptr_ WsFileListOperation **Operation) noexcept;

HRESULT
WsGetCommonFolders(
    _In_ ws::IStorageFolder *Folder,
    _In_ const std::wstring &Path,
    _In_ ULONG Query,
    _In_ UINT32 Start,
    _In_ UINT32 Count,
    _Outptr_ WsFolderListOperation **Operation) noexcept;

HRESULT
WsCheckQueryOptions(
    _In_opt_ IInspectable *Options,
    _Out_ boolean *Supported) noexcept;

HRESULT
WsCheckCommonFileQuery(
    _In_ ULONG Query,
    _Out_ boolean *Supported) noexcept;

HRESULT
WsCheckCommonFolderQuery(
    _In_ ULONG Query,
    _Out_ boolean *Supported) noexcept;

HRESULT
WsGetIndexedState(
    _Outptr_ IInspectable **Operation) noexcept;
