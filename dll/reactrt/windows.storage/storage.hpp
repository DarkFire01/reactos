/*
 * PROJECT:     ReactOS Windows Storage
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Declarations shared by the storage file, folder and file I/O classes
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include "windows.storage.hpp"
#include <windows.foundation.collections.h>
#include <rt/abi.hpp>

#include <string>
#include <string_view>
#include <vector>

/* The parts of Windows.System.Threading the actions run on */
namespace ABI::Windows::System::Threading
{
    struct __declspec(uuid("1d1a8b8b-fa66-414f-9cbd-b65fc99d17fa")) __declspec(novtable) IWorkItemHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(wf::IAsyncAction *Operation) = 0;
    };

    struct __declspec(uuid("b6bf67dd-84bd-44f8-ac1c-93ebcb9dba91")) __declspec(novtable) IThreadPoolStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE RunAsync(IWorkItemHandler *Handler, wf::IAsyncAction **Operation) = 0;
    };
}

namespace wfc = ABI::Windows::Foundation::Collections;
namespace wsfp = ABI::Windows::Storage::FileProperties;
namespace wsse = ABI::Windows::Storage::Search;

using WsFileOperation = wf::IAsyncOperation<ws::StorageFile *>;
using WsFolderOperation = wf::IAsyncOperation<ws::StorageFolder *>;
using WsItemOperation = wf::IAsyncOperation<ws::IStorageItem *>;
using WsFileList = wfc::IVectorView<ws::StorageFile *>;
using WsFolderList = wfc::IVectorView<ws::StorageFolder *>;
using WsItemList = wfc::IVectorView<ws::IStorageItem *>;
using WsFileListOperation = wf::IAsyncOperation<WsFileList *>;
using WsFolderListOperation = wf::IAsyncOperation<WsFolderList *>;
using WsItemListOperation = wf::IAsyncOperation<WsItemList *>;
using WsPropertiesOperation = wf::IAsyncOperation<wsfp::BasicProperties *>;
using WsStreamOperation = wf::IAsyncOperation<wss::IRandomAccessStream *>;
using WsInputOperation = wf::IAsyncOperation<wss::IInputStream *>;
using WsTransactionOperation = wf::IAsyncOperation<ws::StorageStreamTransaction *>;
using WsBufferOperation = wf::IAsyncOperation<wss::IBuffer *>;
using WsLinesOperation = wf::IAsyncOperation<wfc::IVector<HSTRING> *>;
using WsTextOperation = wf::IAsyncOperation<HSTRING>;

template <>
struct rt::InterfaceName<WsFileOperation>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Windows.Storage.StorageFile>";
};

template <>
struct rt::InterfaceName<WsFolderOperation>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Windows.Storage.StorageFolder>";
};

template <>
struct rt::InterfaceName<WsItemOperation>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Windows.Storage.IStorageItem>";
};

template <>
struct rt::InterfaceName<WsFileListOperation>
{
    static constexpr const wchar_t *Value =
        L"Windows.Foundation.IAsyncOperation`1<Windows.Foundation.Collections.IVectorView`1<Windows.Storage.StorageFile>>";
};

template <>
struct rt::InterfaceName<WsFolderListOperation>
{
    static constexpr const wchar_t *Value =
        L"Windows.Foundation.IAsyncOperation`1<Windows.Foundation.Collections.IVectorView`1<Windows.Storage.StorageFolder>>";
};

template <>
struct rt::InterfaceName<WsItemListOperation>
{
    static constexpr const wchar_t *Value =
        L"Windows.Foundation.IAsyncOperation`1<Windows.Foundation.Collections.IVectorView`1<Windows.Storage.IStorageItem>>";
};

template <>
struct rt::InterfaceName<WsPropertiesOperation>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Windows.Storage.FileProperties.BasicProperties>";
};

template <>
struct rt::InterfaceName<WsStreamOperation>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Windows.Storage.Streams.IRandomAccessStream>";
};

template <>
struct rt::InterfaceName<WsInputOperation>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Windows.Storage.Streams.IInputStream>";
};

template <>
struct rt::InterfaceName<WsTransactionOperation>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Windows.Storage.StorageStreamTransaction>";
};

template <>
struct rt::InterfaceName<WsBufferOperation>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Windows.Storage.Streams.IBuffer>";
};

template <>
struct rt::InterfaceName<WsLinesOperation>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Windows.Foundation.Collections.IVector`1<String>>";
};

/* HRESULT_FROM_WIN32(APPMODEL_ERROR_NO_PACKAGE), what a process without a package identity gets */
constexpr HRESULT WsNoPackage = static_cast<HRESULT>(0x80073D54);

/* StorageItemTypes of an item */
constexpr ULONG WsKindFile = 1;
constexpr ULONG WsKindFolder = 2;

/* ValidateCanonicalPath options: a relative path is allowed, and forward slashes become backslashes */
constexpr ULONG WsPathRelative = 0x1;
constexpr ULONG WsPathSlashes = 0x2;

/* What a file system item looked like when it was found */
struct WsItemInfo
{
    std::wstring Path;
    DWORD Attributes = 0;
    FILETIME Created = {};
    FILETIME Modified = {};
    UINT64 Size = 0;
};

/* Factories, one per activatable class */
HRESULT WsCreateStorageFileFactory(IActivationFactory **Factory) noexcept;
HRESULT WsCreateStorageFolderFactory(IActivationFactory **Factory) noexcept;
HRESULT WsCreateFileIOFactory(IActivationFactory **Factory) noexcept;
HRESULT WsCreatePathIOFactory(IActivationFactory **Factory) noexcept;
HRESULT WsCreateKnownFoldersFactory(IActivationFactory **Factory) noexcept;
HRESULT WsCreateFileStreamFactory(IActivationFactory **Factory) noexcept;

/* Turns an error into the one the file API reports for it */
HRESULT
WsConvertFileError(
    _In_ HRESULT Status) noexcept;

/* Checks that Path is a canonical file system path; Flags takes WsPath values */
HRESULT
WsCheckPath(
    _In_ std::wstring_view Path,
    _In_ ULONG Flags,
    _Out_ std::wstring *Checked) noexcept;

/* Drops trailing separators unless the path is a root */
HRESULT
WsTrimPath(
    _In_ HSTRING Path,
    _Out_ std::wstring *Trimmed) noexcept;

/* Checks a name, or a relative path of names, handed to a folder */
HRESULT
WsCheckName(
    _In_ HSTRING Name,
    _Out_ std::wstring *Checked) noexcept;

/* Reads the attributes, times and size of the item at Path */
HRESULT
WsQueryItem(
    _In_ const std::wstring &Path,
    _Out_ WsItemInfo *Info) noexcept;

HRESULT
WsFileTimeToDateTime(
    _In_ const FILETIME &Time,
    _Out_ wf::DateTime *Value) noexcept;

/* Storage items over a found item; Kind says what the item must be */
HRESULT
WsCreateStorageFile(
    _In_ const WsItemInfo &Info,
    _Outptr_ ws::IStorageFile **File) noexcept;

HRESULT
WsCreateStorageFolder(
    _In_ const WsItemInfo &Info,
    _Outptr_ ws::IStorageFolder **Folder) noexcept;

/* Looks up the item at Path and wraps it */
HRESULT
WsOpenStorageFile(
    _In_ const std::wstring &Path,
    _Outptr_ ws::IStorageFile **File) noexcept;

HRESULT
WsOpenStorageFolder(
    _In_ const std::wstring &Path,
    _Outptr_ ws::IStorageFolder **Folder) noexcept;

/* The file system path of a storage item */
HRESULT
WsGetItemPath(
    _In_ IUnknown *Item,
    _Out_ std::wstring *Path) noexcept;

/* The content type registered for an extension, or an empty string */
std::wstring
WsContentTypeFromExtension(
    _In_ PCWSTR Extension);

/* Opens a file as a random access stream; Mode is a FileAccessMode, Options a StorageOpenOptions */
HRESULT
WsOpenFileStream(
    _In_ const std::wstring &Path,
    _In_ ws::FileAccessMode Mode,
    _In_ ws::StorageOpenOptions Options,
    _In_ wss::FileOpenDisposition Disposition,
    _Outptr_ wss::IRandomAccessStream **Stream) noexcept;

/* A transaction that writes to a temporary file and moves it over Path on commit */
HRESULT
WsOpenTransaction(
    _In_ const std::wstring &Path,
    _In_ ws::StorageOpenOptions Options,
    _In_ wss::FileOpenDisposition Disposition,
    _Outptr_ ws::IStorageStreamTransaction **Transaction) noexcept;

/* Wraps Stream in a stream that also reports ContentType */
HRESULT
WsCreateContentStream(
    _In_ wss::IRandomAccessStream *Stream,
    _In_ std::wstring_view ContentType,
    _Outptr_ wss::IRandomAccessStreamWithContentType **Result) noexcept;

/* A file whose content Handler writes, or Uri downloads, the first time it is needed; Replaced takes its place */
HRESULT
WsCreateStreamedFile(
    _In_opt_ HSTRING Name,
    _In_opt_ ws::IStorageFile *Replaced,
    _In_opt_ ws::IStreamedFileDataRequestedHandler *Handler,
    _In_opt_ wf::IUriRuntimeClass *Uri,
    _Outptr_ WsFileOperation **Operation) noexcept;

/* Produces a streamed file's content if the item at Path is one whose content is still pending */
HRESULT
WsEnsureStreamedContent(
    _In_ const std::wstring &Path) noexcept;

/* Lists of storage items for the query methods */
HRESULT
WsCreateFileList(
    _In_ const std::vector<rt::ComPtr<ws::IStorageFile>> &Items,
    _Outptr_ WsFileList **List) noexcept;

HRESULT
WsCreateFolderList(
    _In_ const std::vector<rt::ComPtr<ws::IStorageFolder>> &Items,
    _Outptr_ WsFolderList **List) noexcept;

HRESULT
WsCreateItemList(
    _In_ const std::vector<rt::ComPtr<ws::IStorageItem>> &Items,
    _Outptr_ WsItemList **List) noexcept;

HRESULT
WsCreateStringVector(
    _In_ std::vector<std::wstring> &&Items,
    _Outptr_ wfc::IVector<HSTRING> **Vector) noexcept;

/* An IAsyncOperation<HSTRING> whose producer calls Complete or Fail */
HRESULT
WsCreateTextOperation(
    _Outptr_ WsTextOperation **Operation) noexcept;

VOID
WsCompleteTextOperation(
    _In_ WsTextOperation *Operation,
    _In_ HRESULT Status,
    _In_ std::wstring_view Text) noexcept;

/* Runs Work on the thread pool as an IAsyncAction; a failure Work returns becomes the action's error */
HRESULT
WsRunActionWork(
    _In_ IUnknown *Handler,
    _Outptr_ wf::IAsyncAction **Action) noexcept;

/* The package the process runs in, when it has one */
HRESULT
WsGetPackagePath(
    _In_ std::wstring_view PackageName,
    _Out_ std::wstring *Path) noexcept;

/* The local, roaming, temporary or cache folder of the current package */
HRESULT
WsGetStateFolder(
    _In_ ULONG Bucket,
    _Out_ std::wstring *Path) noexcept;

/* The file system path an ms-appx or ms-appdata address stands for */
HRESULT
WsResolveAppUri(
    _In_ wf::IUriRuntimeClass *Uri,
    _Out_ std::wstring *Path) noexcept;

/* Checks the scheme and path of an address handed to GetFileFromApplicationUriAsync */
HRESULT
WsCheckAppUri(
    _In_ wf::IUriRuntimeClass *Uri) noexcept;

/*
 * Starts an operation whose result Work makes on the thread pool. Work takes a pointer to the
 * result and returns an HRESULT; a failure is reported as the file API would report it.
 */
template <class Interface, class Work>
HRESULT
WsRunOperation(
    _In_ Work &&Callable,
    _Outptr_ Interface **Operation) noexcept
{
    using Result = typename rt::AsyncTraits<Interface>::Result;

    if (!Operation)
        return E_POINTER;
    *Operation = nullptr;

    rt::ComPtr<rt::AsyncOperation<Interface>> Pending = rt::Make<rt::AsyncOperation<Interface>>();
    if (!Pending)
        return E_OUTOFMEMORY;

    const HRESULT Status = WsQueue([Pending, Callable = std::forward<Work>(Callable)]() mutable {
        wf::AsyncStatus Current = wf::AsyncStatus_Started;
        Pending->get_Status(&Current);
        if (Current == wf::AsyncStatus_Canceled)
        {
            Pending->ReportCanceled();
            return;
        }

        Result Value = Result();
        const HRESULT Outcome = Callable(&Value);
        if (SUCCEEDED(Outcome))
            Pending->Complete(Value);
        else
            Pending->Fail(WsConvertFileError(Outcome));
        if constexpr (std::is_pointer_v<Result>)
        {
            if (Value)
                Value->Release();
        }
    });
    if (FAILED(Status))
        return Status;

    *Operation = static_cast<Interface *>(Pending.Detach());
    return S_OK;
}

/* Starts an IAsyncAction running Work, which returns an HRESULT */
template <class Work>
HRESULT
WsRunAction(
    _In_ Work &&Callable,
    _Outptr_ wf::IAsyncAction **Action) noexcept
{
    if (!Action)
        return E_POINTER;
    *Action = nullptr;

    auto Handler = rt::MakeDelegate<ABI::Windows::System::Threading::IWorkItemHandler>(
        [Callable = std::forward<Work>(Callable)](wf::IAsyncAction *) mutable -> HRESULT {
            const HRESULT Status = Callable();
            return SUCCEEDED(Status) ? S_OK : WsConvertFileError(Status);
        });
    if (!Handler)
        return E_OUTOFMEMORY;
    return WsRunActionWork(Handler.Get(), Action);
}

using WsThumbnailOperation = wf::IAsyncOperation<wsfp::StorageItemThumbnail *>;
using WsPropertyMapOperation = wf::IAsyncOperation<wfc::IMap<HSTRING, IInspectable *> *>;

template <>
struct rt::InterfaceName<WsThumbnailOperation>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Windows.Storage.FileProperties.StorageItemThumbnail>";
};

template <>
struct rt::InterfaceName<WsPropertyMapOperation>
{
    static constexpr const wchar_t *Value =
        L"Windows.Foundation.IAsyncOperation`1<Windows.Foundation.Collections.IMap`2<String, Object>>";
};

/* The size GetThumbnailAsync uses when the caller gives none */
UINT32
WsDefaultThumbnailSize(
    _In_ wsfp::ThumbnailMode Mode) noexcept;

/* Thumbnail of the item at Path; IsThumbnail is false for GetScaledImageAsThumbnailAsync */
HRESULT
WsGetThumbnailAsync(
    _In_ const std::wstring &Path,
    _In_ wsfp::ThumbnailMode Mode,
    _In_ UINT32 Size,
    _In_ wsfp::ThumbnailOptions Options,
    _In_ bool IsThumbnail,
    _Outptr_ WsThumbnailOperation **Operation) noexcept;

/* The Properties object of the item at Path */
HRESULT
WsCreateContentProperties(
    _In_ const std::wstring &Path,
    _Outptr_ wsfp::IStorageItemContentProperties **Properties) noexcept;

/* RetrievePropertiesAsync and SavePropertiesAsync of an item's extra properties */
HRESULT
WsRetrievePropertiesAsync(
    _In_ const std::wstring &Path,
    _In_opt_ wfc::IIterable<HSTRING> *Names,
    _Outptr_ WsPropertyMapOperation **Operation) noexcept;

HRESULT
WsSavePropertiesAsync(
    _In_ const std::wstring &Path,
    _In_opt_ wfc::IIterable<wfc::IKeyValuePair<HSTRING, IInspectable *> *> *Values,
    _Outptr_ wf::IAsyncAction **Operation) noexcept;

/* IStorageProvider2::IsPropertySupportedForPartialFileAsync; Operation is an IAsyncOperation<Boolean> */
HRESULT
WsIsPropertySupportedForPartialFileAsync(
    _In_ std::wstring_view ProviderId,
    _In_ HSTRING Name,
    _Outptr_ IInspectable **Operation) noexcept;
