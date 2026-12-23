/*
 * PROJECT:     ReactOS Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Raw byte access to Windows.Foundation.IMemoryBufferReference
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <unknwn.h>

#ifdef __cplusplus
extern "C++" {
namespace Windows {
namespace Foundation {

struct __declspec(uuid("5b0d3235-4dba-4d44-865e-8f1d0e4fd04d")) __declspec(novtable) IMemoryBufferByteAccess : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetBuffer(_Outptr_ BYTE **Value, _Out_ UINT32 *Capacity) = 0;
};

} /* namespace Foundation */
} /* namespace Windows */
} /* extern "C++" */
#endif
