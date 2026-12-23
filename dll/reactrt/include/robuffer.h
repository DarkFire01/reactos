/*
 * PROJECT:     ReactOS Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Raw byte access to Windows.Storage.Streams.IBuffer
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <objidl.h>

#ifdef __cplusplus
extern "C++" {
namespace Windows {
namespace Storage {
namespace Streams {

struct __declspec(uuid("905a0fef-bc53-11df-8c49-001e4fc686da")) __declspec(novtable) IBufferByteAccess : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Buffer(_Outptr_ BYTE **Value) = 0;
};

} /* namespace Streams */
} /* namespace Storage */
} /* namespace Windows */
} /* extern "C++" */
#endif

#ifdef __cplusplus
extern "C"
#endif
HRESULT
WINAPI
RoGetBufferMarshaler(
    _Outptr_ IMarshal **BufferMarshaler);
