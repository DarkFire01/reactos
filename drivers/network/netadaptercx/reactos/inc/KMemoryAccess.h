/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Ordered memory access helpers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

namespace mem
{

template<typename T>
FORCEINLINE
T
ReadNoFence(
    _In_ T const volatile *Address)
{
    static_assert(sizeof(T) <= sizeof(ULONG64), "Scalar types only");
    return *const_cast<T const *>(Address);
}

template<typename T>
FORCEINLINE
T
ReadAcquire(
    _In_ T const volatile *Address)
{
    T value = *Address;
    _ReadWriteBarrier();
    return value;
}

template<typename T, typename TValue>
FORCEINLINE
VOID
WriteRelease(
    _Out_ T volatile *Address,
    _In_ TValue Value)
{
    _ReadWriteBarrier();
    *Address = static_cast<T>(Value);
}

} /* namespace mem */
