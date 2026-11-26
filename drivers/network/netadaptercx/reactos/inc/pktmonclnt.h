/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Packet monitor client interface, ReactOS has no packet monitor
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/*
 * Registration succeeds and logging does nothing, which is what Windows does
 * while no packet monitor session is running.
 */

#pragma once

#include <netiodef.h>
#include <pktmonloc.h>

#define PKTMON_EDGE_LOWER L"Lower"

DECLARE_HANDLE(PKTMON_LOWEREDGE_HANDLE);
DECLARE_HANDLE(PKTMON_COMPONENT_HANDLE);

typedef enum _PKTMON_COMPONENT_TYPE
{
    PktMonComp_NetCx = 13,
} PKTMON_COMPONENT_TYPE;

typedef enum _PKTMON_COMP_PROPERTY_ID
{
    PktMonCompProp_IfIndex = 1,
    PktMonCompProp_NdisMedium = 2,
    PktMonCompProp_PhysAddress = 3,
} PKTMON_COMP_PROPERTY_ID;

typedef enum _PKTMON_DIRECTION_TAG
{
    PktMonDirTag_Unspecified = 0,
    PktMonDirTag_Rx = 1,
    PktMonDirTag_Tx = 2,
} PKTMON_DIRECTION_TAG;

typedef enum _PKTMON_DIRECTION
{
    PktMonDir_In = 1,
    PktMonDir_Out = 2,
} PKTMON_DIRECTION;

typedef struct _PKTMON_COMPONENT_CONTEXT
{
    PVOID Reserved[4];
} PKTMON_COMPONENT_CONTEXT;

typedef struct _PKTMON_EDGE_CONTEXT
{
    PVOID Reserved[4];
} PKTMON_EDGE_CONTEXT;

typedef
VOID
(*PKTMON_CLIENT_COMP_ENUM_HANDLER)(VOID);

typedef
VOID
(*PKTMON_CLIENT_CLEANUP_HANDLER)(VOID);

FORCEINLINE
NTSTATUS
PktMonClientInitializeNoSync(
    _In_ PNPI_MODULEID ModuleId,
    _In_ PKTMON_CLIENT_COMP_ENUM_HANDLER EnumComponents,
    _In_ PKTMON_CLIENT_CLEANUP_HANDLER CleanupComponents)
{
    UNREFERENCED_PARAMETER(ModuleId);
    UNREFERENCED_PARAMETER(EnumComponents);
    UNREFERENCED_PARAMETER(CleanupComponents);
    return STATUS_SUCCESS;
}

FORCEINLINE
VOID
PktMonClientUninitialize(VOID)
{
}

FORCEINLINE
NTSTATUS
PktMonClientComponentRegister(
    _Inout_ PKTMON_COMPONENT_CONTEXT *CompContext,
    _In_ PUNICODE_STRING Name,
    _In_ PUNICODE_STRING Description,
    _In_ PKTMON_COMPONENT_TYPE Type,
    _In_ NDIS_MEDIUM MediaType,
    _In_ PKTMON_DIRECTION_TAG DirTagIn,
    _In_ PKTMON_DIRECTION_TAG DirTagOut)
{
    UNREFERENCED_PARAMETER(Name);
    UNREFERENCED_PARAMETER(Description);
    UNREFERENCED_PARAMETER(Type);
    UNREFERENCED_PARAMETER(MediaType);
    UNREFERENCED_PARAMETER(DirTagIn);
    UNREFERENCED_PARAMETER(DirTagOut);
    RtlZeroMemory(CompContext, sizeof(*CompContext));
    return STATUS_SUCCESS;
}

FORCEINLINE
VOID
PktMonClientComponentUnregister(
    _Inout_ PKTMON_COMPONENT_CONTEXT *CompContext)
{
    UNREFERENCED_PARAMETER(CompContext);
}

FORCEINLINE
NTSTATUS
PktMonClientSetCompProperty(
    _In_ PKTMON_COMPONENT_CONTEXT *CompContext,
    _In_ PKTMON_COMP_PROPERTY_ID Id,
    _In_ PVOID Value,
    _In_ USHORT Size)
{
    UNREFERENCED_PARAMETER(CompContext);
    UNREFERENCED_PARAMETER(Id);
    UNREFERENCED_PARAMETER(Value);
    UNREFERENCED_PARAMETER(Size);
    return STATUS_SUCCESS;
}

FORCEINLINE
NTSTATUS
PktMonClientAddEdge(
    _In_ PKTMON_COMPONENT_CONTEXT *CompContext,
    _In_ PUNICODE_STRING Name,
    _In_ PKTMON_DIRECTION_TAG DirTagIn,
    _In_ PKTMON_DIRECTION_TAG DirTagOut,
    _In_ NDIS_MEDIUM MediaType,
    _Out_ PKTMON_EDGE_CONTEXT *EdgeContext)
{
    UNREFERENCED_PARAMETER(CompContext);
    UNREFERENCED_PARAMETER(Name);
    UNREFERENCED_PARAMETER(DirTagIn);
    UNREFERENCED_PARAMETER(DirTagOut);
    UNREFERENCED_PARAMETER(MediaType);
    RtlZeroMemory(EdgeContext, sizeof(*EdgeContext));
    return STATUS_SUCCESS;
}

#define PKTMON_LOG_NBL_NDIS(EdgeContext, NetBufferList, Direction) \
    { (VOID)(EdgeContext); (VOID)(NetBufferList); (VOID)(Direction); }

#define PKTMON_DROP_NBL(CompContext, NetBufferList, Direction, Reason, Location) \
    { (VOID)(CompContext); (VOID)(NetBufferList); (VOID)(Direction); }
