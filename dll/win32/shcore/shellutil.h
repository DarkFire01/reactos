/*
 * PROJECT:     ReactOS Shell Core
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Private declarations shared by the shell utility sources
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

/* SRRF boot mode bits that RegGetValueW does not understand */
#define SHC_SRRF_RM_NORMAL       0x00010000
#define SHC_SRRF_RM_SAFE         0x00020000
#define SHC_SRRF_RM_SAFENETWORK  0x00040000
#define SHC_SRRF_RM_MASK         0x00070000

/* Highest global counter slot the shared sections hold */
#define SHC_COUNTER_LAST         0x3A

LSTATUS
ShcRegGetValueW(
    _In_ HKEY Key,
    _In_opt_ PCWSTR SubKey,
    _In_opt_ PCWSTR ValueName,
    _In_ DWORD Flags,
    _Out_opt_ DWORD *Type,
    _Out_writes_bytes_to_opt_(*DataSize, *DataSize) PVOID Data,
    _Inout_opt_ DWORD *DataSize);

HRESULT
ShcLastErrorResult(VOID);

volatile LONG *
ShcCounterSlot(
    _In_ INT Counter);

LONG
WINAPI
SHGlobalCounterGetValue(
    _In_ INT Counter);
