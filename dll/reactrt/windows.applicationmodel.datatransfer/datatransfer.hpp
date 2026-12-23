/*
 * PROJECT:     ReactOS Windows.ApplicationModel.DataTransfer
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations of Windows.ApplicationModel.DataTransfer.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include <winuser.h>
#include <objbase.h>
#include <ole2.h>
#include <roapi.h>
#include <roerrorapi.h>
#include <winstring.h>

#include <windows.foundation.h>
#include <windows.foundation.collections.h>
#include <windows.storage.streams.h>
#include <windows.applicationmodel.datatransfer.h>

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include <rt/async.hpp>
#include <rt/event.hpp>
#include <rt/foundation.hpp>
#include <rt/module.hpp>
#include <rt/object.hpp>
#include <rt/string.hpp>

#include "resource.h"

namespace wf = ABI::Windows::Foundation;
namespace wfc = ABI::Windows::Foundation::Collections;
namespace ws = ABI::Windows::Storage;
namespace wss = ABI::Windows::Storage::Streams;
namespace wadt = ABI::Windows::ApplicationModel::DataTransfer;
namespace wsed = ABI::Windows::Security::EnterpriseData;

using DtStorageItems = wfc::IVectorView<ws::IStorageItem *>;
using DtResourceMap = wfc::IMap<HSTRING, wss::RandomAccessStreamReference *>;
using DtResourceMapView = wfc::IMapView<HSTRING, wss::RandomAccessStreamReference *>;

template <>
struct rt::InterfaceName<wf::IAsyncOperation<IInspectable *>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Object>";
};

template <>
struct rt::InterfaceName<wf::IAsyncOperation<wf::Uri *>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Windows.Foundation.Uri>";
};

template <>
struct rt::InterfaceName<wf::IAsyncOperation<wss::RandomAccessStreamReference *>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Windows.Storage.Streams.RandomAccessStreamReference>";
};

template <>
struct rt::InterfaceName<wf::IAsyncOperation<DtStorageItems *>>
{
    static constexpr const wchar_t *Value =
        L"Windows.Foundation.IAsyncOperation`1<Windows.Foundation.Collections.IVectorView`1<Windows.Storage.IStorageItem>>";
};

template <>
struct rt::InterfaceName<wf::IAsyncOperation<DtResourceMapView *>>
{
    static constexpr const wchar_t *Value =
        L"Windows.Foundation.IAsyncOperation`1<Windows.Foundation.Collections.IMapView`2<String, Windows.Storage.Streams.RandomAccessStreamReference>>";
};

template <>
struct rt::InterfaceName<wf::IAsyncOperation<wsed::ProtectionPolicyEvaluationResult>>
{
    static constexpr const wchar_t *Value =
        L"Windows.Foundation.IAsyncOperation`1<Windows.Security.EnterpriseData.ProtectionPolicyEvaluationResult>";
};

/* Format names the runtime gives to the standard formats */
#define DT_NAME_TEXT L"Text"
#define DT_NAME_WEBLINK L"UniformResourceLocatorW"
#define DT_NAME_HTML L"HTML Format"
#define DT_NAME_RTF L"Rich Text Format"
#define DT_NAME_BITMAP L"Bitmap"
#define DT_NAME_STORAGEITEMS L"Shell IDList Array"
#define DT_NAME_APPLINK L"ApplicationLink"
#define DT_NAME_ACTIVITY L"UserActivityJsonArray"

/* A delay rendering handler gets six minutes, as in Windows */
#define DT_PROVIDER_TIMEOUT 360000

/* How a format keeps its data and puts it on a storage medium */
enum class DtKind
{
    UnicodeText,
    Utf8Text,
    Html,
    Uri,
    StorageItems,
    Bitmap,
    Memory,
    EnhMetafile,
    Unsupported,
    Stream
};

/* One format of a package: a value set now, a handler that renders it later, or both cleared */
struct DtEntry
{
    std::wstring Name;
    DtKind Kind = DtKind::Stream;
    HGLOBAL Memory = nullptr;
    rt::ComPtr<IAgileReference> Value;
    rt::ComPtr<IAgileReference> Provider;

    DtEntry() = default;
    DtEntry(const DtEntry &) = delete;
    DtEntry &operator=(const DtEntry &) = delete;
    ~DtEntry();

    bool HasData() const;
    void Clear();
};

extern HINSTANCE DtInstance;
extern CLIPFORMAT DtClipShellIdList;
extern CLIPFORMAT DtClipFileContents;
extern CLIPFORMAT DtClipFileGroupW;
extern CLIPFORMAT DtClipPasteSucceeded;
extern CLIPFORMAT DtClipPreferredEffect;

/* main.cpp */
HRESULT
DtLoadString(
    _In_ UINT Id,
    _Out_ rt::String &Text);

HRESULT
DtOriginate(
    _In_ HRESULT Status,
    _In_ UINT MessageId);

HRESULT
DtEnsureOle(VOID);

HRESULT
DtQueue(
    _In_ std::function<void()> Work);

HRESULT
DtAgile(
    _In_ IUnknown *Object,
    _Out_ rt::ComPtr<IAgileReference> &Reference);

/* format.cpp */
VOID
DtInitializeFormats(VOID);

DtKind
DtKindForName(
    _In_ std::wstring_view Name,
    _In_ bool Text);

HRESULT
DtFormatIdForName(
    _In_ std::wstring_view Name,
    _Out_ CLIPFORMAT *Format);

HRESULT
DtNameForFormatId(
    _In_ CLIPFORMAT Format,
    _Out_ std::wstring &Name);

DWORD
DtMediumForKind(
    _In_ DtKind Kind);

HRESULT
DtCheckValueType(
    _In_ IInspectable *Value);

HRESULT
DtStoreValue(
    _Inout_ DtEntry &Entry,
    _In_ IInspectable *Value);

HRESULT
DtStoreText(
    _Inout_ DtEntry &Entry,
    _In_opt_ HSTRING Text);

HRESULT
DtStoreStorageItems(
    _Inout_ DtEntry &Entry,
    _In_ wfc::IIterable<ws::IStorageItem *> *Items);

HRESULT
DtStoreMedium(
    _Inout_ DtEntry &Entry,
    _In_ CLIPFORMAT Format,
    _In_ const STGMEDIUM *Medium);

HRESULT
DtRender(
    _In_ const DtEntry &Entry,
    _In_ CLIPFORMAT Format,
    _Inout_ STGMEDIUM *Medium);

HRESULT
DtReadText(
    _In_ const DtEntry &Entry,
    _Outptr_result_maybenull_ HSTRING *Text);

HRESULT
DtReadValue(
    _In_ const DtEntry &Entry,
    _COM_Outptr_result_maybenull_ IInspectable **Value);

HRESULT
DtFindFormatEtc(
    _In_ bool Report,
    _In_ IDataObject *Source,
    _In_ CLIPFORMAT Format,
    _Out_ FORMATETC *Found);

HRESULT
DtReadForeign(
    _In_ IDataObject *Source,
    _In_ std::wstring_view Name,
    _Out_ DtEntry &Entry);

HRESULT
DtForeignFormatNames(
    _In_ IDataObject *Source,
    _Inout_ std::vector<std::wstring> &Names);

HRESULT
DtCreateUri(
    _In_ HSTRING Text,
    _COM_Outptr_ wf::IUriRuntimeClass **Uri);

HRESULT
DtCreateStreamReference(
    _In_ IStream *Stream,
    _COM_Outptr_ wss::IRandomAccessStreamReference **Reference);

HRESULT
DtUtf16FromUtf8(
    _In_reads_(Length) const char *Text,
    _In_ SIZE_T Length,
    _Outptr_result_maybenull_ HSTRING *Result);

HRESULT
DtUtf8FromUtf16(
    _In_reads_(Length) const wchar_t *Text,
    _In_ UINT32 Length,
    _Out_ std::string &Result);

/* collections.cpp */
HRESULT
DtCreateStringVector(
    _In_ std::vector<std::wstring> Items,
    _COM_Outptr_ wfc::IVector<HSTRING> **Vector);

HRESULT
DtCreateStorageItemView(
    _In_ std::vector<rt::ComPtr<ws::IStorageItem>> Items,
    _COM_Outptr_ DtStorageItems **View);

HRESULT
DtCreateResourceMap(
    _COM_Outptr_ DtResourceMap **Map);

HRESULT
DtCreateTextOperation(
    _COM_Outptr_ wf::IAsyncOperation<HSTRING> **Operation);

VOID
DtFinishTextOperation(
    _In_ wf::IAsyncOperation<HSTRING> *Operation,
    _In_ HRESULT Status,
    _In_opt_ HSTRING Text);

/* package.cpp */
HRESULT
DtCreatePackage(
    _COM_Outptr_ wadt::IDataPackage **Package);

HRESULT
DtWrapDataObject(
    _In_ wadt::IDataPackage *Package,
    _In_ IDataObject *Source);

HRESULT
DtCreatePackageFactory(
    _COM_Outptr_ IActivationFactory **Factory);

/* propertyset.cpp */
HRESULT
DtCreatePropertySet(
    _COM_Outptr_ wadt::IDataPackagePropertySet **Set);

HRESULT
DtCreatePropertySetView(
    _In_ wadt::IDataPackagePropertySet *Set,
    _COM_Outptr_ wadt::IDataPackagePropertySetView **View);

/* clipboard.cpp */
HRESULT
DtCreateClipboardFactory(
    _COM_Outptr_ IActivationFactory **Factory);

/* statics.cpp */
HRESULT
DtCreateStandardFormatsFactory(
    _COM_Outptr_ IActivationFactory **Factory);

HRESULT
DtCreateHtmlHelperFactory(
    _COM_Outptr_ IActivationFactory **Factory);

/* dragdrop.cpp */
HRESULT
DtCreateDragDropFactory(
    _COM_Outptr_ IActivationFactory **Factory);
