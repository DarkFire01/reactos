/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Triage data a debugger uses to walk framework objects in a dump
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define NETADAPTERCX_TRIAGE_SIGNATURE 0x9adcbfe0
#define NETADAPTERCX_TRIAGE_VERSION_3 3

/* Live dump subcode and the verifier code of a platform level reset */
#define NETADAPTERCX_BUGCHECK_DEVICE_RESET 0x54

/* Largest reset diagnostics blob a client may store */
#define MAX_RESET_DIAGNOSTICS_SIZE 0x100000

typedef struct DECLSPEC_ALIGN(8) _NETADAPTERCX_GLOBAL_TRIAGE_BLOCK
{
    ULONG Signature;
    USHORT Version;
    USHORT Size;
    USHORT StateMachineEngineOffset;
    USHORT NxDeviceAdapterCollectionOffset;
    USHORT NxAdapterCollectionCountOffset;
    USHORT NxAdapterLinkageOffset;
    ULONG64 ResetDiagnosticsStartAddr;
    ULONG64 ResetDiagnosticsSize;
    USHORT NxAdapterNxNdisMiniportOffset;
    USHORT NxNdisMiniportHandleOffset;
} NETADAPTERCX_GLOBAL_TRIAGE_BLOCK;

extern NETADAPTERCX_GLOBAL_TRIAGE_BLOCK g_NetAdapterCxTriageBlock;
