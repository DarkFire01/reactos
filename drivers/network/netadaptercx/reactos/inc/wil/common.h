/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Kernel safe subset of WIL common helpers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <wil/wistd_type_traits.h>

#ifndef WI_NOEXCEPT
#define WI_NOEXCEPT noexcept
#endif

/* Flag helpers, the mask must be a single bit where the name says Flag */
#define WI_IsAnyFlagSet(Value, Flags) ((WI_EnumValue(Value) & WI_EnumValue(Flags)) != 0)
#define WI_IsFlagSet(Value, Flag) WI_IsAnyFlagSet(Value, Flag)
#define WI_AreAllFlagsSet(Value, Flags) ((WI_EnumValue(Value) & WI_EnumValue(Flags)) == WI_EnumValue(Flags))
#define WI_AreAllFlagsClear(Value, Flags) ((WI_EnumValue(Value) & WI_EnumValue(Flags)) == 0)
#define WI_IsFlagClear(Value, Flag) WI_AreAllFlagsClear(Value, Flag)
#define WI_IsAnyFlagClear(Value, Flags) (!WI_AreAllFlagsSet(Value, Flags))
#define WI_IsClearOrSingleFlagSet(Value) wil::details::IsClearOrSingleFlagSet(Value)
#define WI_IsSingleFlagSet(Value) wil::details::IsSingleFlagSet(Value)
#define WI_IsSingleFlagSetInMask(Value, Mask) wil::details::IsSingleFlagSet(WI_EnumValue(Value) & WI_EnumValue(Mask))

#define WI_SetAllFlags(Var, Flags) ((Var) |= (Flags))
#define WI_SetFlag(Var, Flag) WI_SetAllFlags(Var, Flag)
#define WI_SetFlagIf(Var, Flag, Condition) do { if (Condition) WI_SetFlag(Var, Flag); } while (0)
#define WI_ClearAllFlags(Var, Flags) ((Var) &= ~(Flags))
#define WI_ClearFlag(Var, Flag) WI_ClearAllFlags(Var, Flag)
#define WI_ClearFlagIf(Var, Flag, Condition) do { if (Condition) WI_ClearFlag(Var, Flag); } while (0)
#define WI_UpdateFlag(Var, Flag, IsFlagSet) \
    do { if (IsFlagSet) WI_SetFlag(Var, Flag); else WI_ClearFlag(Var, Flag); } while (0)
#define WI_UpdateFlagsInMask(Var, FlagsMask, NewFlags) \
    ((Var) = (decltype(Var))(((Var) & ~(FlagsMask)) | ((NewFlags) & (FlagsMask))))
#define WI_ToggleFlag(Var, Flag) ((Var) ^= (Flag))

#define WI_EnumValue(Value) ::wil::details::EnumValue(Value)

namespace wil
{
namespace details
{

/* Integral value of an enum, plain integers pass through */
template<typename T>
constexpr
auto
EnumValue(
    _In_ T Value)
{
    if constexpr (__is_enum(T))
        return static_cast<__underlying_type(T)>(Value);
    else
        return Value;
}

template<typename T>
constexpr
bool
IsSingleFlagSet(
    _In_ T Value)
{
    return (static_cast<unsigned long long>(EnumValue(Value)) != 0) &&
           ((static_cast<unsigned long long>(EnumValue(Value)) & (static_cast<unsigned long long>(EnumValue(Value)) - 1)) == 0);
}

template<typename T>
constexpr
bool
IsClearOrSingleFlagSet(
    _In_ T Value)
{
    return (static_cast<unsigned long long>(EnumValue(Value)) & (static_cast<unsigned long long>(EnumValue(Value)) - 1)) == 0;
}

} /* namespace details */
} /* namespace wil */
