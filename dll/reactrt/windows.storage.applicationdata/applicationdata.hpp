/*
 * PROJECT:     ReactOS Windows Storage Application Data
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations of Windows.Storage.ApplicationData.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include <objbase.h>
#include <shobjidl.h>
#include <roapi.h>
#include <winstring.h>
/* roerrorapi.h has no C linkage block of its own */
extern "C" {
#include <roerrorapi.h>
}

#include <windows.foundation.h>
#include <windows.foundation.collections.h>
#include <windows.storage.streams.h>

#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <rt/foundation.hpp>
#include <rt/object.hpp>
#include <rt/module.hpp>
#include <rt/async.hpp>
#include <rt/event.hpp>
#include <rt/collections.hpp>

namespace wf = ABI::Windows::Foundation;
namespace wfc = ABI::Windows::Foundation::Collections;
namespace ws = ABI::Windows::Storage;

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

using AdPair = wfc::IKeyValuePair<HSTRING, IInspectable *>;
using AdDataOperation = wf::IAsyncOperation<ws::ApplicationData *>;

template <>
struct rt::InterfaceName<AdPair>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IKeyValuePair`2<String, Object>";
};

template <>
struct rt::InterfaceName<wfc::IIterator<AdPair *>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IIterator`1<Windows.Foundation.Collections.IKeyValuePair`2<String, Object>>";
};

template <>
struct rt::InterfaceName<wfc::IIterable<AdPair *>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IIterable`1<Windows.Foundation.Collections.IKeyValuePair`2<String, Object>>";
};

template <>
struct rt::InterfaceName<wfc::IMapView<HSTRING, IInspectable *>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IMapView`2<String, Object>";
};

template <>
struct rt::InterfaceName<wfc::IMapChangedEventArgs<HSTRING>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IMapChangedEventArgs`1<String>";
};

template <>
struct rt::InterfaceName<AdDataOperation>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Windows.Storage.ApplicationData>";
};

/* Opaque handles of the app model state functions */
typedef struct _AD_STATE *AD_STATE;
typedef struct _AD_CONTAINER *AD_CONTAINER;
typedef struct _AD_ATOM *AD_ATOM;

/* What the item enumerators of the state functions fill */
typedef struct _AD_ITEM
{
    DWORD ItemType;
    PWSTR Name;
    struct _AD_ITEM *Next;
} AD_ITEM, *PAD_ITEM;

extern "C"
{
    AD_STATE WINAPI OpenState(VOID);
    BOOL WINAPI CloseState(_In_ AD_STATE State);
    BOOL WINAPI GetStateFolder(_In_ AD_STATE State, _In_ DWORD Bucket, _Out_writes_opt_(*Length) PWSTR Path, _Inout_ UINT32 *Length);
    BOOL WINAPI GetPublisherCacheFolder(_In_ AD_STATE State, _In_ PCWSTR FolderName, _Out_writes_opt_(*Length) PWSTR Path, _Inout_ UINT32 *Length);
    BOOL WINAPI GetStateVersion(_In_ AD_STATE State, _Out_ PDWORD Version, _Out_opt_ PBOOL Exists);
    BOOL WINAPI SetStateVersion(_In_ AD_STATE State, _In_ DWORD Version);
    BOOL WINAPI ResetState(_In_opt_ AD_STATE State);
    AD_CONTAINER WINAPI CreateStateContainer(_In_ AD_STATE State, _In_ DWORD Persist, _In_opt_ PCWSTR Name, _In_ DWORD Disposition);
    AD_CONTAINER WINAPI CreateStateSubcontainer(_In_ AD_CONTAINER Parent, _In_ PCWSTR Name, _In_ DWORD Disposition);
    BOOL WINAPI CloseStateContainer(_In_ AD_CONTAINER Container);
    BOOL WINAPI DeleteStateContainer(_In_ AD_CONTAINER Container, _In_ PCWSTR Name);
    BOOL WINAPI ReadStateContainerValue(_In_ AD_CONTAINER Container, _In_ PCWSTR Name, _Out_ PDWORD Type, _Out_writes_bytes_opt_(*Length) PVOID Buffer, _Inout_ UINT32 *Length);
    BOOL WINAPI WriteStateContainerValue(_In_ AD_CONTAINER Container, _In_ PCWSTR Name, _In_ DWORD Type, _In_reads_bytes_opt_(Length) const VOID *Data, _In_ UINT32 Length, _In_opt_ const FILETIME *LastModified);
    BOOL WINAPI DeleteStateContainerValue(_In_ AD_CONTAINER Container, _In_ PCWSTR Name);
    BOOL WINAPI EnumerateStateContainerItems(_In_ AD_CONTAINER Container, _In_ DWORD ItemType, _Out_writes_bytes_opt_(*Length) PAD_ITEM Items, _Inout_ UINT32 *Length);
    AD_ATOM WINAPI CreateStateAtom(VOID);
    AD_ATOM WINAPI OpenStateAtom(_In_ AD_CONTAINER Container, _In_ PCWSTR Name);
    BOOL WINAPI CloseStateAtom(_In_ AD_ATOM Atom);
    BOOL WINAPI CommitStateAtom(_In_ AD_CONTAINER Container, _In_ PCWSTR Name, _In_ AD_ATOM Atom);
    BOOL WINAPI ReadStateAtomValue(_In_ AD_ATOM Atom, _In_ PCWSTR Name, _Out_ PDWORD Type, _Out_writes_bytes_opt_(*Length) PVOID Buffer, _Inout_ UINT32 *Length);
    BOOL WINAPI WriteStateAtomValue(_In_ AD_ATOM Atom, _In_ PCWSTR Name, _In_ DWORD Type, _In_reads_bytes_(Length) const VOID *Data, _In_ UINT32 Length);
    BOOL WINAPI EnumerateStateAtomValues(_In_ AD_ATOM Atom, _Out_writes_bytes_opt_(*Length) PAD_ITEM Items, _Inout_ UINT32 *Length);
}

/* windows.storage.dll makes the storage items; it is loaded when a folder is first asked for */
using AD_CREATE_ITEM = HRESULT (WINAPI *)(_In_ IShellItem *ShellItem, _In_ ULONG Flags, _In_opt_ PCWSTR Package, _In_ REFIID Riid, _Outptr_ void **Item);

/* Creation flags the host hands windows.storage for its state folders */
constexpr ULONG AdFolderItemFlags = 0x85;

/* State buckets, which are the ApplicationDataLocality values plus one */
constexpr DWORD AdBucketLocal = 1;
constexpr DWORD AdBucketRoaming = 2;
constexpr DWORD AdBucketTemporary = 3;
constexpr DWORD AdBucketCache = 4;

/* Dispositions of the container functions */
constexpr DWORD AdDispositionCreate = 1;
constexpr DWORD AdDispositionOpen = 2;

/* Item types of the enumerators */
constexpr DWORD AdItemContainer = 1;
constexpr DWORD AdItemSetting = 2;

/* The state type of a composite value */
constexpr DWORD AdTypeComposite = 13;

/* HRESULT_FROM_WIN32(APPMODEL_ERROR_NO_PACKAGE) */
constexpr HRESULT AdNoPackage = static_cast<HRESULT>(0x80073D54);

/* A settings value in the form the state functions keep it */
struct AdValue
{
    DWORD Type = 0;
    std::vector<BYTE> Data;
};

/* A HRESULT from the last error a state function left */
HRESULT
AdLastError(VOID) noexcept;

/* Turns a property value into its stored form; composite values are refused here */
HRESULT
AdEncodeValue(
    _In_ IInspectable *Value,
    _Out_ AdValue *Stored) noexcept;

/* Turns a stored value back into a property value */
HRESULT
AdDecodeValue(
    _In_ DWORD Type,
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ UINT32 Size,
    _Outptr_ IInspectable **Value) noexcept;

/* The names in an item list the state functions filled */
HRESULT
AdListItems(
    _In_ AD_CONTAINER Container,
    _In_opt_ AD_ATOM Atom,
    _In_ DWORD ItemType,
    _Out_ std::vector<std::wstring> *Names) noexcept;

/* Composite values */
bool
AdIsComposite(
    _In_ IInspectable *Value) noexcept;

HRESULT
AdWriteComposite(
    _In_ AD_CONTAINER Container,
    _In_ PCWSTR Name,
    _In_ IInspectable *Value) noexcept;

HRESULT
AdReadComposite(
    _In_ AD_CONTAINER Container,
    _In_ PCWSTR Name,
    _Outptr_ IInspectable **Value) noexcept;

/* A settings container over a state container handle, which it takes over */
HRESULT
AdCreateContainer(
    _In_ AD_CONTAINER Handle,
    _In_ std::wstring_view Name,
    _In_ ws::ApplicationDataLocality Locality,
    _Outptr_ ws::IApplicationDataContainer **Container) noexcept;

/* Runs Work, which returns an HRESULT, on the thread pool as an IAsyncAction */
HRESULT
AdRunActionWork(
    _In_ IUnknown *Handler,
    _Outptr_ wf::IAsyncAction **Action) noexcept;

template <class Work>
HRESULT
AdRunAction(
    _In_ Work &&Callable,
    _Outptr_ wf::IAsyncAction **Action) noexcept
{
    if (!Action)
        return E_POINTER;
    *Action = nullptr;

    auto Handler = rt::MakeDelegate<ABI::Windows::System::Threading::IWorkItemHandler>(
        [Callable = std::forward<Work>(Callable)](wf::IAsyncAction *) mutable -> HRESULT {
            return Callable();
        });
    if (!Handler)
        return E_OUTOFMEMORY;
    return AdRunActionWork(Handler.Get(), Action);
}

/* Factories */
HRESULT AdCreateApplicationDataFactory(IActivationFactory **Factory) noexcept;
HRESULT AdCreateCompositeValueFactory(IActivationFactory **Factory) noexcept;
