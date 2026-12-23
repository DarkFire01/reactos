/*
 * PROJECT:     ReactOS Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     How generic collections store, copy out and compare each ABI type
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <compare>
#include <type_traits>
#include <unknwn.h>
#include <winstring.h>
#include <rt/comptr.hpp>
#include <rt/string.hpp>

namespace rt
{
    /* Plain values: structs, enums and numbers are stored and handed out by copy */
    template <class T>
    struct Abi
    {
        using Storage = T;

        static HRESULT Store(T Value, Storage &Slot) noexcept { Slot = Value; return S_OK; }
        static HRESULT CopyOut(const Storage &Slot, T *Out) noexcept { *Out = Slot; return S_OK; }
        static T Borrow(const Storage &Slot) noexcept { return Slot; }

        static auto
        Compare(
            const T &Left,
            const T &Right) noexcept
        {
            return Left <=> Right;
        }
    };

    template <>
    struct Abi<HSTRING>
    {
        using Storage = String;

        static HRESULT Store(HSTRING Value, Storage &Slot) noexcept { return Slot.Duplicate(Value); }
        static HRESULT CopyOut(const Storage &Slot, HSTRING *Out) noexcept { return Slot.CopyTo(Out); }
        static HSTRING Borrow(const Storage &Slot) noexcept { return Slot.Get(); }

        static std::strong_ordering
        Compare(
            HSTRING Left,
            HSTRING Right) noexcept
        {
            INT32 Result = 0;
            WindowsCompareStringOrdinal(Left, Right, &Result);
            return Result <=> 0;
        }
    };

    template <class I>
        requires std::is_base_of_v<IUnknown, I>
    struct Abi<I *>
    {
        using Storage = ComPtr<I>;

        static HRESULT Store(I *Value, Storage &Slot) noexcept { Slot = Value; return S_OK; }
        static HRESULT CopyOut(const Storage &Slot, I **Out) noexcept { return Slot.CopyTo(Out); }
        static I *Borrow(const Storage &Slot) noexcept { return Slot.Get(); }
    };
}
