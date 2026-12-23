/*
 * PROJECT:     ReactOS Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Stream codec interfaces of the RoCreatePropertySetSerializer object
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <windows.foundation.collections.h>
#include <windows.storage.streams.h>

#ifdef __cplusplus
extern "C++" {

/*
 * Second interface of the serializer RoCreatePropertySetSerializer returns, used to marshal sets by
 * value. WriteSet puts the entry count and then each key and value into the writer, with the writer's
 * own byte order and encoding and no version header; ReadSet reads exactly that back and merges it
 * into the set. Values that are not property values travel through the stream's IObjectStreamCodec.
 */
struct __declspec(uuid("9ec5c21b-1acb-48e1-80be-126a1e1167dd")) __declspec(novtable) IPropertySetStreamCodec : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE WriteSet(
        ABI::Windows::Foundation::Collections::IPropertySet *Set,
        ABI::Windows::Storage::Streams::IDataWriter *Writer) = 0;

    virtual HRESULT STDMETHODCALLTYPE ReadSet(
        ABI::Windows::Foundation::Collections::IPropertySet *Set,
        ABI::Windows::Storage::Streams::IDataReader *Reader) = 0;
};

/*
 * Offered by a data writer or reader that can carry any object. When the reader has it, the length
 * checks against the unread bytes are skipped since the stream decides what it holds.
 */
struct __declspec(uuid("234fe486-9583-4c44-a4aa-db05322613ee")) __declspec(novtable) IObjectStreamCodec : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE WriteObject(IInspectable *Object) = 0;
    virtual HRESULT STDMETHODCALLTYPE ReadObject(IInspectable **Object) = 0;
};

} /* extern "C++" */
#endif
