/*
 * PROJECT:     ReactOS Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Foundation generic instances widl cannot declare
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <windows.foundation.h>

/*
 * boolean is the same C++ type as BYTE, so IReference<boolean> would collide with IReference<BYTE>; as in
 * the Windows SDK the logical type is bool and the ABI type stays boolean. widl has no signature for
 * WCHAR at all. The IIDs are the pinterface hashes of Boolean (b1) and Char16 (c2).
 */
namespace ABI::Windows::Foundation
{
    template <>
    struct __declspec(uuid("3c00fd60-2950-5939-a21a-2d12c5a01b8a")) __declspec(novtable) IReference<bool>
        : IReference_impl<Internal::AggregateType<bool, boolean>>
    {
    };

    template <>
    struct __declspec(uuid("e8e72666-48cc-593f-ba85-2663496956e3")) __declspec(novtable) IReferenceArray<bool>
        : IReferenceArray_impl<Internal::AggregateType<bool, boolean>>
    {
    };

    template <>
    struct __declspec(uuid("fb393ef3-bbac-5bd5-9144-84f23576f415")) __declspec(novtable) IReference<WCHAR> : IReference_impl<WCHAR>
    {
    };

    template <>
    struct __declspec(uuid("a4095aab-eb7d-5782-8fad-1609dea249ad")) __declspec(novtable) IReferenceArray<WCHAR>
        : IReferenceArray_impl<WCHAR>
    {
    };

    /* Pinterface hashes of IAsyncOperation`1<Boolean> and AsyncOperationCompletedHandler`1<Boolean> */
    template <>
    struct __declspec(uuid("c1d3d1a2-ae17-5a5f-b5a2-bdcc8844889a")) __declspec(novtable) IAsyncOperationCompletedHandler<bool>
        : IAsyncOperationCompletedHandler_impl<Internal::AggregateType<bool, boolean>>
    {
    };

    template <>
    struct __declspec(uuid("cdb5efb3-5788-509d-9be1-71ccb8a3362a")) __declspec(novtable) IAsyncOperation<bool>
        : IAsyncOperation_impl<Internal::AggregateType<bool, boolean>>
    {
    };
}
