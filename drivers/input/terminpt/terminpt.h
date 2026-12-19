/*
 * PROJECT:     ReactOS Remote Desktop Input Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Main header file
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#ifndef _TERMINPT_PRIVATE_H_
#define _TERMINPT_PRIVATE_H_

#include <ntifs.h>
#include <ntddkbd.h>
#include <ntddmou.h>
#include <kbdmou.h>
#include <wmilib.h>
#include <wmistr.h>
#include <wmidata.h>
#include <devpkey.h>
#include <reactos/terminpt.h>

#define TERMINPT_TAG                'iTsT'

/* Opens of the control device give the session and the PDO name, "\<session>\Device\..." */
#define TERMINPT_CONTROL_DEVICE_NAME    L"\\Device\\TermInptCDO"
#define TERMINPT_CONTROL_LINK_NAME      L"\\DosDevices\\TermInptCDO"

/* The session an open of the win32k handle must come from */
#ifndef FILE_SESSION_AWARE
#define FILE_SESSION_AWARE              0x00040000
#endif

/* Keyboard lights this driver keeps, the rest of the flags only say why they changed */
#define TERMINPT_LED_MASK               0x000F

/* Requests kbdclass passes down that the port answers itself */
#define TERMINPT_I8042_CONTROLLER_WRITE \
    CTL_CODE(FILE_DEVICE_KEYBOARD, 0x0FF2, METHOD_NEITHER, FILE_ANY_ACCESS)
#define TERMINPT_KEYBOARD_POWER_QUERY \
    CTL_CODE(FILE_DEVICE_BATTERY, 0x0090, METHOD_BUFFERED, FILE_READ_ACCESS)

/* IOCTL_KEYBOARD_QUERY_INDICATOR_TRANSLATION entries */
#define TERMINPT_LED_TRANSLATIONS       3

typedef struct _TERMINPT_SESSION
{
    LIST_ENTRY Link;
    ULONG SessionId;
    LONG References;
    KGUARDED_MUTEX Lock;
    LIST_ENTRY Ports;
} TERMINPT_SESSION, *PTERMINPT_SESSION;

/** @brief Device extension of a TS_KBD or TS_MOU port. */
typedef struct _TERMINPT_PORT
{
    PDEVICE_OBJECT Self;
    PDEVICE_OBJECT LowerDevice;
    PDEVICE_OBJECT Pdo;
    IO_REMOVE_LOCK RemoveLock;
    DEVICE_POWER_STATE PowerState;
    POWER_ACTION PowerAction;

    /* Filled by the class driver connect, read by the injection path */
    CONNECT_DATA Connect;
    LONG Opens;
    BOOLEAN IsKeyboard;
    BOOLEAN Started;
    BOOLEAN WmiRegistered;

    /* Set between a query remove or stop and its cancel, under the session lock */
    BOOLEAN Leaving;

    WMILIB_CONTEXT Wmi;
    UNICODE_STRING PdoName;

    /* Session the PDO belongs to, its list is walked by control device opens */
    PTERMINPT_SESSION Session;
    LIST_ENTRY SessionEntry;

    /* Lights changed by injected input, handed to the one waiting request */
    KSPIN_LOCK IndicatorLock;
    PIRP IndicatorWaiter;
    USHORT IndicatorUnitId;
    USHORT IndicatorFlags;
    BOOLEAN IndicatorReady;
} TERMINPT_PORT, *PTERMINPT_PORT;

typedef struct _TERMINPT_GLOBALS
{
    PDEVICE_OBJECT ControlDevice;
    UNICODE_STRING LinkName;
    UNICODE_STRING RegistryPath;
    BOOLEAN PortsReady;
    KGUARDED_MUTEX Lock;
    LIST_ENTRY Sessions;
    LONG Keyboards;
    LONG Mice;
} TERMINPT_GLOBALS;

extern TERMINPT_GLOBALS TermInptGlobals;

/* Kernel exports the DDK headers do not declare */
NTSYSAPI
NTSTATUS
NTAPI
RtlCheckTokenMembership(
    _In_opt_ PACCESS_TOKEN Token,
    _In_ PSID Sid,
    _Out_ PBOOLEAN IsMember);

NTKERNELAPI
PVOID
NTAPI
PsGetCurrentServerSilo(VOID);

NTKERNELAPI
ULONG
NTAPI
PsGetServerSiloServiceSessionId(
    _In_opt_ PVOID Silo);

/* terminpt.c */
DRIVER_INITIALIZE DriverEntry;
DRIVER_UNLOAD TermInptUnload;
DRIVER_ADD_DEVICE TermInptAddDevice;

_Dispatch_type_(IRP_MJ_PNP)
DRIVER_DISPATCH TermInptPnp;

_Dispatch_type_(IRP_MJ_POWER)
DRIVER_DISPATCH TermInptPower;

_Dispatch_type_(IRP_MJ_SYSTEM_CONTROL)
DRIVER_DISPATCH TermInptSystemControl;

/* port.c */
NTSTATUS
NTAPI
TermInptPortCreate(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp);

NTSTATUS
NTAPI
TermInptPortClose(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp);

NTSTATUS
NTAPI
TermInptPortDeviceControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp);

_Dispatch_type_(IRP_MJ_INTERNAL_DEVICE_CONTROL)
DRIVER_DISPATCH TermInptInternalDeviceControl;

VOID
NTAPI
TermInptInjectKeyboard(
    _In_ PTERMINPT_PORT Port,
    _In_reads_(Count) PKEYBOARD_INPUT_DATA Data,
    _In_ ULONG Count);

VOID
NTAPI
TermInptInjectMouse(
    _In_ PTERMINPT_PORT Port,
    _In_reads_(Count) PMOUSE_INPUT_DATA Data,
    _In_ ULONG Count);

NTSTATUS
NTAPI
TermInptWaitIndicators(
    _In_ PTERMINPT_PORT Port,
    _Out_ PTERMINPT_INDICATORS Indicators,
    _Inout_ PIRP Irp);

/* control.c */
_Dispatch_type_(IRP_MJ_CREATE)
DRIVER_DISPATCH TermInptCreate;

_Dispatch_type_(IRP_MJ_CLOSE)
DRIVER_DISPATCH TermInptClose;

_Dispatch_type_(IRP_MJ_DEVICE_CONTROL)
DRIVER_DISPATCH TermInptDeviceControl;

NTSTATUS
NTAPI
TermInptJoinSession(
    _In_ ULONG SessionId,
    _Inout_ PTERMINPT_PORT Port);

VOID
NTAPI
TermInptLeaveSession(
    _Inout_ PTERMINPT_PORT Port);

#endif /* _TERMINPT_PRIVATE_H_ */
