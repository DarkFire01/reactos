/*
 * PROJECT:     ReactOS Windows Runtime Types
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations of wintypes.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include <winnls.h>
#include <objbase.h>
#include <intsafe.h>
#include <roapi.h>
#include <winstring.h>

#include <windows.foundation.h>
#include <windows.foundation.collections.h>
#include <windows.foundation.metadata.h>
#include <windows.storage.streams.h>
#include <rometadataresolution.h>
#include <robuffer.h>
#include <memorybuffer.h>

#include <span>
#include <string>
#include <vector>

#include <rt/foundation.hpp>
#include <rt/object.hpp>
#include <rt/module.hpp>
#include <rt/async.hpp>
#include <rt/collections.hpp>
#include <rt/global.hpp>

template <>
struct rt::InterfaceName<ABI::Windows::Foundation::IAsyncOperation<UINT32>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<UInt32>";
};

template <>
struct rt::InterfaceName<ABI::Windows::Foundation::IAsyncOperation<bool>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Boolean>";
};

/* Lets an input stream take back bytes a DataReader loaded but did not consume, to hand them out again first */
struct __declspec(uuid("471144df-2977-11e0-b78f-001e4fc686da")) __declspec(novtable) IUnreadInputStream : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE Unread(ABI::Windows::Storage::Streams::IBuffer *Bytes) = 0;
    virtual HRESULT STDMETHODCALLTYPE TakeUnread(ABI::Windows::Storage::Streams::IBuffer **Bytes) = 0;
};

/* Factories, one per activatable class */
HRESULT WtCreatePropertyValueFactory(IActivationFactory **Factory) noexcept;
HRESULT WtCreatePropertySetFactory(IActivationFactory **Factory) noexcept;
HRESULT WtCreateValueSetFactory(IActivationFactory **Factory) noexcept;
HRESULT WtCreateStringMapFactory(IActivationFactory **Factory) noexcept;
HRESULT WtCreateApiInformationFactory(IActivationFactory **Factory) noexcept;
HRESULT WtCreateBufferFactory(IActivationFactory **Factory) noexcept;
HRESULT WtCreateMemoryBufferFactory(IActivationFactory **Factory) noexcept;
HRESULT WtCreateDataReaderFactory(IActivationFactory **Factory) noexcept;
HRESULT WtCreateDataWriterFactory(IActivationFactory **Factory) noexcept;
HRESULT WtCreateDeferralFactory(IActivationFactory **Factory) noexcept;
HRESULT WtCreateGuidHelperFactory(IActivationFactory **Factory) noexcept;

/* Class object of the unmarshaler for buffers marshaled out of a process */
extern const CLSID CLSID_WtBufferProxy;
IClassFactory *WtBufferProxyClassFactory() noexcept;

/* Hands out a CoTaskMemAlloc array of new strings */
HRESULT
WtCopyStrings(
    _In_ const std::vector<std::wstring> &Strings,
    _Out_ DWORD *Count,
    _Outptr_result_buffer_(*Count) HSTRING **Out);

/* A Windows.Storage.Streams.Buffer of new memory; Public gives it that class name instead of IBuffer's */
HRESULT
WtCreateBuffer(
    _In_ UINT32 Capacity,
    _In_ bool Public,
    _Outptr_ ABI::Windows::Storage::Streams::IBuffer **Out) noexcept;

/* A buffer over memory Owner keeps alive */
HRESULT
WtCreateBufferOver(
    _In_ BYTE *Data,
    _In_ UINT32 Capacity,
    _In_ IUnknown *Owner,
    _Outptr_ ABI::Windows::Storage::Streams::IBuffer **Out) noexcept;

HRESULT
WtBufferBytes(
    _In_ IUnknown *Object,
    _Outptr_ BYTE **Data,
    _Out_ UINT32 *Capacity,
    _Out_ UINT32 *Length) noexcept;

HRESULT
WtCreateMemoryBuffer(
    _In_ ABI::Windows::Storage::Streams::IBuffer *Buffer,
    _Outptr_ ABI::Windows::Foundation::IMemoryBuffer **Out) noexcept;

HRESULT
WtCreateDataWriter(
    _Outptr_ ABI::Windows::Storage::Streams::IDataWriter **Writer) noexcept;

HRESULT
WtCreateDataReader(
    _In_ ABI::Windows::Storage::Streams::IBuffer *Buffer,
    _Outptr_ ABI::Windows::Storage::Streams::IDataReader **Reader) noexcept;

HRESULT
WtCreatePropertySet(
    _Outptr_ ABI::Windows::Foundation::Collections::IPropertySet **Set) noexcept;

HRESULT
WtCreateValueSet(
    _Outptr_ ABI::Windows::Foundation::Collections::IPropertySet **Set) noexcept;

bool
WtIsSerializable(
    _In_opt_ IInspectable *Value) noexcept;

HRESULT
WtSerializePropertySet(
    _In_ ABI::Windows::Foundation::Collections::IPropertySet *Set,
    _Outptr_ ABI::Windows::Storage::Streams::IBuffer **Result) noexcept;

HRESULT
WtDeserializePropertySet(
    _In_ ABI::Windows::Foundation::Collections::IPropertySet *Set,
    _In_ ABI::Windows::Storage::Streams::IBuffer *Buffer) noexcept;
