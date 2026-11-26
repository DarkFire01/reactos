/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Description of one registry backed tunable
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

enum ConfigKnobFlag : LONG
{
    OnlyUpdateOnceAtBoot = 0x0,
    Uint32Datatype = 0x0,
    BooleanDatatype = 0x2,
    Uint64Datatype = 0x4,
    AllowDynamicUpdate = 0x20,
    MustBePowerOfTwo = 0x40,
};

DEFINE_ENUM_FLAG_OPERATORS(ConfigKnobFlag);

struct KnobDescriptor
{
    PCWSTR Name;
    PVOID Value;
    ULONG64 DefaultValue;
    ConfigKnobFlag Flags;
    ULONG64 MinimumValue;
    ULONG64 MaximumValue;

    /* Stores Value in the width the datatype flags name */
    VOID
    SetCurrentValue(
        _In_ ULONG64 NewValue) const
    {
        if (Flags & BooleanDatatype)
            *static_cast<BOOLEAN *>(Value) = static_cast<BOOLEAN>(NewValue);
        else if (Flags & Uint64Datatype)
            *static_cast<ULONG64 *>(Value) = NewValue;
        else
            *static_cast<ULONG *>(Value) = static_cast<ULONG>(NewValue);
    }
};
