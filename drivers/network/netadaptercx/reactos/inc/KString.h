/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Kernel string helpers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <KPtr.h>

namespace Rtl
{

struct KString;

/* Copies a string into one nonpaged block that holds the header and the characters */
inline
KPoolPtr<UNICODE_STRING>
DuplicateUnicodeString(
    _In_ UNICODE_STRING const &Source,
    _In_ ULONG PoolTag)
{
    SIZE_T size = sizeof(UNICODE_STRING) + Source.MaximumLength;
    UNICODE_STRING *copy;

    copy = static_cast<UNICODE_STRING *>(ExAllocatePool2(POOL_FLAG_NON_PAGED, size, PoolTag));
    if (copy == nullptr)
        return KPoolPtr<UNICODE_STRING>();

    copy->Length = Source.Length;
    copy->MaximumLength = Source.MaximumLength;
    copy->Buffer = reinterpret_cast<PWCH>(copy + 1);
    RtlCopyMemory(copy->Buffer, Source.Buffer, Source.Length);

    return KPoolPtr<UNICODE_STRING>(copy);
}

} /* namespace Rtl */
