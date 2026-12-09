/*
 * PROJECT:     ReactOS HID Stack
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Virtual HID Framework driver, private definitions
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#define _HIDPI_NO_FUNCTION_MACROS_
#include <ntifs.h>
#include <ntstrsafe.h>
#include <wdf.h>
#include <hidport.h>
#include <hidpddi.h>
#include <hidclass.h>
#include "vhfwire.h"

/* Shows up as "VHFD" in pool dumps */
#define VHF_TAG 'DFHV'

#ifndef IOCTL_HID_DEVICERESET_NOTIFICATION
#define IOCTL_HID_DEVICERESET_NOTIFICATION HID_CTL_CODE(140)
#endif

#ifndef IRP_UM_DRIVER_INITIATED_IO
#define IRP_UM_DRIVER_INITIATED_IO 0x00400000
#endif

/* Which way the vhf FDO sits in its stack, from the VhfMode registry value */
typedef enum _VHF_MODE
{
    VhfModeKernelFilter = 0,
    VhfModeUmdfFilter = 1,
    VhfModeFunction = 2
} VHF_MODE;

typedef struct _VHF_FDO
{
    WDFDEVICE Device;
    VHF_MODE Mode;
    BOOLEAN IdleSupported;
    WDFQUEUE Queue;
    WDFSPINLOCK ChildLock;
    LIST_ENTRY Children;
} VHF_FDO, *PVHF_FDO;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(VHF_FDO, VhfFdoGet)

typedef struct _VHF_FILE
{
    BOOLEAN MadeChild;
} VHF_FILE, *PVHF_FILE;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(VHF_FILE, VhfFileGet)

/* Bookkeeping for a wait request parked by one of the child loops */
typedef struct _VHF_WAITER
{
    PVOID Loop;
    PMDL Mdl;
    PVOID Buffer;
    ULONG BufferLength;
} VHF_WAITER, *PVHF_WAITER;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(VHF_WAITER, VhfWaiterGet)

/* Input reports from the client to hidclass reads */
typedef struct _VHF_READ_LOOP
{
    WDFQUEUE Queue;
    USHORT MaxLength;
    PUCHAR Staging;
    KSPIN_LOCK Lock;
    BOOLEAN Closing;
    BOOLEAN Staged;
    ULONG StagedLength;
    WDFREQUEST Waiter;
} VHF_READ_LOOP, *PVHF_READ_LOOP;

/* hidclass GET/SET/WRITE requests handed to the client one at a time */
typedef struct _VHF_PULL_LOOP
{
    WDFQUEUE Queue;
    ULONG Supported;
    USHORT MaxLength;
    KSPIN_LOCK Lock;
    BOOLEAN Closing;
    WDFREQUEST Active;
    WDFREQUEST Waiter;
} VHF_PULL_LOOP, *PVHF_PULL_LOOP;

typedef struct _VHF_CHILD
{
    LIST_ENTRY Link;
    WDFDEVICE Device;
    WDFDEVICE Parent;
    WDFFILEOBJECT Owner;
    WDFQUEUE ResetQueue;
    WDFQUEUE IdleQueue;
    USHORT VendorID;
    USHORT ProductID;
    USHORT VersionNumber;
    ULONG Callbacks;
    USHORT ReportDescriptorLength;
    PUCHAR ReportDescriptor;
    USHORT InstanceIDLength;
    PWSTR InstanceID;
    HIDP_DEVICE_DESC Collections;
    BOOLEAN CollectionsValid;
    VHF_READ_LOOP Read;
    VHF_PULL_LOOP Pull;
    WDF_POWER_DEVICE_STATE PowerState;
    BOOLEAN WakeArmed;
} VHF_CHILD, *PVHF_CHILD;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(VHF_CHILD, VhfChildGet)

/* Per request state for hidclass requests on the child */
typedef struct _VHF_HID_REQUEST
{
    PVHF_PULL_LOOP Loop;
    ULONG Type;
    PHID_XFER_PACKET Packet;
    PVOID ReadBuffer;
    size_t ReadLength;
} VHF_HID_REQUEST, *PVHF_HID_REQUEST;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(VHF_HID_REQUEST, VhfHidRequestGet)

typedef struct _VHF_IDLE_ITEM
{
    WDFDEVICE Child;
    WDFREQUEST Request;
} VHF_IDLE_ITEM, *PVHF_IDLE_ITEM;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(VHF_IDLE_ITEM, VhfIdleItemGet)

/* fdo.c */
_IRQL_requires_max_(DISPATCH_LEVEL)
NTSTATUS
NTAPI
VhfFindChild(
    _In_ PVHF_FDO Fdo,
    _In_ ULONG64 Handle,
    _Out_ PVHF_CHILD *Child);

/* pdo.c */
_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS
NTAPI
VhfChildCreate(
    _In_ PVHF_FDO Fdo,
    _In_opt_ WDFFILEOBJECT Owner,
    _In_reads_bytes_(InputLength) PVHFW_CREATE_IN Input,
    _In_ size_t InputLength,
    _In_ KPROCESSOR_MODE RequestorMode,
    _In_ BOOLEAN Is32Bit,
    _Out_ WDFDEVICE *Child);

USHORT
NTAPI
VhfChildMaxReportLength(
    _In_ PVHF_CHILD Child);

NTSTATUS
NTAPI
VhfChildResetDone(
    _In_ PVHF_FDO Fdo,
    _In_ WDFREQUEST Request);

NTSTATUS
NTAPI
VhfChildQueryPower(
    _In_ PVHF_FDO Fdo,
    _In_ WDFREQUEST Request);

NTSTATUS
NTAPI
VhfChildWakeStatus(
    _In_ PVHF_FDO Fdo,
    _In_ WDFREQUEST Request);

/* loops.c */
NTSTATUS
NTAPI
VhfReadLoopInit(
    _Inout_ PVHF_READ_LOOP Loop,
    _In_ WDFDEVICE Child,
    _In_ USHORT MaxLength);

NTSTATUS
NTAPI
VhfReadLoopHidRead(
    _In_ PVHF_READ_LOOP Loop,
    _In_ WDFREQUEST Request);

NTSTATUS
NTAPI
VhfReadLoopWait(
    _In_ PVHF_READ_LOOP Loop,
    _In_ WDFREQUEST Request);

NTSTATUS
NTAPI
VhfReadLoopSubmit(
    _In_ PVHF_READ_LOOP Loop,
    _In_ WDFREQUEST Request,
    _In_ PVHFW_SUBMIT_IN Input);

NTSTATUS
NTAPI
VhfPullLoopInit(
    _Inout_ PVHF_PULL_LOOP Loop,
    _In_ WDFDEVICE Child,
    _In_ ULONG Supported,
    _In_ USHORT MaxLength);

NTSTATUS
NTAPI
VhfPullLoopHidRequest(
    _In_ PVHF_PULL_LOOP Loop,
    _In_ WDFREQUEST Request,
    _In_ ULONG IoControlCode);

NTSTATUS
NTAPI
VhfPullLoopWait(
    _In_ PVHF_PULL_LOOP Loop,
    _In_ WDFREQUEST Request,
    _In_ BOOLEAN InCallerContext);

NTSTATUS
NTAPI
VhfPullLoopFinish(
    _In_ PVHF_PULL_LOOP Loop,
    _In_ WDFREQUEST Request,
    _In_ PVHFW_FINISH_IN Input);

VOID
NTAPI
VhfLoopsShutdown(
    _In_ PVHF_CHILD Child);

EVT_WDF_IO_QUEUE_IO_STOP VhfPullLoopEvtIoStop;
