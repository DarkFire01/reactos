/*
 * PROJECT:     ReactOS USB Common Class Generic Parent Driver
 * LICENSE:     GPL - See COPYING in the top level directory
 * FILE:        drivers/usb/usbccgp/usbccgp.h
 * PURPOSE:     Shared definitions
 * PROGRAMMERS:
 *              Michael Martin (michael.martin@reactos.org)
 *              Johannes Anderwald (johannes.anderwald@reactos.org)
 *              Cameron Gutman
 */

#ifndef _USBCCGP_H_
#define _USBCCGP_H_

#include <ntddk.h>
#include <hubbusif.h>
#include <usbbusif.h>
#include <usbioctl.h>
#include <usb200.h>
#include <usbdlib.h>
#include <wdmguid.h>
#include <ntstrsafe.h>

#define USBCCGP_TAG 'CbsU'

/* Status a generic parent puts in a child URB it rejected */
#define USBCCGP_URB_STATUS_FAILED ((USBD_STATUS)0x80000000L)

/* Interface classes the parent treats specially when grouping */
#define USBCCGP_CLASS_AUDIO            0x01
#define USBCCGP_CLASS_CDC              0x02
#define USBCCGP_CLASS_CONTENT_SECURITY 0x0D

#define USBCCGP_CS_INTERFACE           0x24
#define USBCCGP_CDC_UNION_SUBTYPE      0x06

typedef enum _USBCCGP_PNP_STATE
{
    UsbcStateNotStarted = 0,
    UsbcStateStarted,
    UsbcStateStartFailed,
    UsbcStateStopPending,
    UsbcStateStopped,
    UsbcStateSurpriseRemoved,
    UsbcStateRemoved,
    UsbcStateDeleted
} USBCCGP_PNP_STATE;

typedef enum _USBCCGP_IDLE_STATE
{
    UsbcIdleNone = 0,
    UsbcIdleSubmitted,
    UsbcIdleCallback,
    UsbcIdleSuspended,
    UsbcIdleFinishing
} USBCCGP_IDLE_STATE;

typedef struct _COMMON_DEVICE_EXTENSION
{
    BOOLEAN IsFDO;
    PDEVICE_OBJECT Self;
    USBCCGP_PNP_STATE PnpState;
    DEVICE_POWER_STATE DevicePowerState;
} COMMON_DEVICE_EXTENSION, *PCOMMON_DEVICE_EXTENSION;

/** One function exposed as a child PDO */
typedef struct _USBCCGP_FUNCTION
{
    UCHAR FunctionNumber;
    UCHAR FirstInterface;
    UCHAR NumberOfInterfaces;
    PUSB_INTERFACE_DESCRIPTOR *InterfaceDescriptorList;
    PUSB_INTERFACE_ASSOCIATION_DESCRIPTOR Association;
    UNICODE_STRING HardwareId;
    UNICODE_STRING CompatibleId;
    UNICODE_STRING FunctionDescription;
    ULONG FunctionFlags;
} USBCCGP_FUNCTION, *PUSBCCGP_FUNCTION;

typedef struct _FDO_DEVICE_EXTENSION
{
    COMMON_DEVICE_EXTENSION Common;
    PDRIVER_OBJECT DriverObject;
    PDEVICE_OBJECT PhysicalDeviceObject;
    PDEVICE_OBJECT NextDeviceObject;
    IO_REMOVE_LOCK RemoveLock;
    KSPIN_LOCK Lock;

    PUSB_DEVICE_DESCRIPTOR DeviceDescriptor;
    PUSB_CONFIGURATION_DESCRIPTOR ConfigurationDescriptor;
    DEVICE_CAPABILITIES Capabilities;
    SYSTEM_POWER_STATE SystemPowerState;
    PIRP PendingSystemIrp;

    /* Alternate 0 descriptors; Interface holds an owned copy of the active setting */
    PUSBD_INTERFACE_LIST_ENTRY InterfaceList;
    ULONG InterfaceListCount;
    USBD_CONFIGURATION_HANDLE ConfigurationHandle;

    USBC_DEVICE_CONFIGURATION_INTERFACE_V1 BusInterface;
    BOOLEAN HaveBusInterface;
    PVOID CallbackFunctionBuffer;

    PUSBCCGP_FUNCTION Functions;
    ULONG FunctionCount;
    PDEVICE_OBJECT *ChildPDO;

    /* MS OS 1.0 extended compat ID descriptor, if the device has one */
    PUCHAR CompatIdDescriptor;
    ULONG CompatIdLength;

    /* Reset and cycle serialization */
    LIST_ENTRY ResetPortListHead;
    LIST_ENTRY CyclePortListHead;
    BOOLEAN ResetPortActive;
    BOOLEAN CyclePortActive;

    /* Parent wait wake */
    PIRP WaitWakeIrp;
    LONG WaitWakeCancelFlag;
    BOOLEAN WaitWakeArmed;

    /* Parent selective suspend */
    USBCCGP_IDLE_STATE IdleState;
    PIRP IdleIrp;
    BOOLEAN IdleSentToHub;
    BOOLEAN IdleCancelRequested;
    BOOLEAN IdleDisabled;
    BOOLEAN IdleWorkerActive;
    NTSTATUS IdleFinishStatus;
    USB_IDLE_CALLBACK_INFO IdleCallbackInfo;
    KEVENT IdleDoneEvent;
} FDO_DEVICE_EXTENSION, *PFDO_DEVICE_EXTENSION;

typedef struct _PDO_DEVICE_EXTENSION
{
    COMMON_DEVICE_EXTENSION Common;
    PFDO_DEVICE_EXTENSION FDODeviceExtension;
    PDEVICE_OBJECT FdoDeviceObject;
    PUSBCCGP_FUNCTION Function;
    ULONG FunctionIndex;
    USB_DEVICE_DESCRIPTOR DeviceDescriptor;
    PIRP WaitWakeIrp;
    PIRP IdleIrp;
    LONG PagingCount;
} PDO_DEVICE_EXTENSION, *PPDO_DEVICE_EXTENSION;

/* usbccgp.c */

NTSTATUS
NTAPI
UsbcCompleteIrp(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension,
    _In_ PIRP Irp,
    _In_ NTSTATUS Status);

NTSTATUS
NTAPI
UsbcForwardIrp(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension,
    _In_ PDEVICE_OBJECT Target,
    _In_ PIRP Irp);

/* usbio.c */

NTSTATUS
NTAPI
UsbcForwardIrpSync(
    _In_ PDEVICE_OBJECT Target,
    _In_ PIRP Irp);

NTSTATUS
NTAPI
UsbcSubmitUrb(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension,
    _Inout_ PURB Urb);

NTSTATUS
NTAPI
UsbcSendInternalIoctl(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension,
    _In_ ULONG IoControlCode,
    _In_opt_ PVOID Argument1);

NTSTATUS
NTAPI
UsbcGetDescriptor(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension,
    _In_ UCHAR DescriptorType,
    _In_ UCHAR DescriptorIndex,
    _In_ USHORT LanguageId,
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length,
    _Out_opt_ PULONG Transferred);

NTSTATUS
NTAPI
UsbcGetStringDescriptor(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension,
    _In_ UCHAR Index,
    _In_ USHORT LanguageId,
    _Outptr_ PUSB_STRING_DESCRIPTOR *OutDescriptor);

NTSTATUS
NTAPI
UsbcReadDeviceDescriptors(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension,
    _In_ UCHAR ConfigurationIndex);

NTSTATUS
NTAPI
UsbcBuildInterfaceList(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension);

NTSTATUS
NTAPI
UsbcSelectConfiguration(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension);

NTSTATUS
NTAPI
UsbcCloseConfiguration(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension);

PUSBD_INTERFACE_LIST_ENTRY
NTAPI
UsbcFindInterfaceEntry(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension,
    _In_ UCHAR InterfaceNumber);

VOID
NTAPI
UsbcStoreInterfaceInfo(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension,
    _In_ PUSBD_INTERFACE_INFORMATION Info);

NTSTATUS
NTAPI
UsbcReadRegistryDword(
    _In_ PDEVICE_OBJECT PhysicalDeviceObject,
    _In_ ULONG KeyType,
    _In_ PCWSTR ValueName,
    _Out_ PULONG Value);

NTSTATUS
NTAPI
UsbcReadRegistryBinary(
    _In_ PDEVICE_OBJECT PhysicalDeviceObject,
    _In_ ULONG KeyType,
    _In_ PCWSTR ValueName,
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length);

VOID
NTAPI
UsbcReadCompatIdDescriptor(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension);

VOID
NTAPI
UsbcFreeConfiguration(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension);

/* function.c */

NTSTATUS
NTAPI
UsbcQueryBusInterface(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension);

NTSTATUS
NTAPI
UsbcCreateFunctionList(
    _In_ PDEVICE_OBJECT DeviceObject);

VOID
NTAPI
UsbcFreeFunctionList(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension);

/* fdo.c */

NTSTATUS
NTAPI
FDO_Dispatch(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp);

/* pdo.c */

NTSTATUS
NTAPI
PDO_Dispatch(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp);

/* power.c */

NTSTATUS
NTAPI
FDO_HandlePower(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp);

NTSTATUS
NTAPI
PDO_HandlePower(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp);

NTSTATUS
NTAPI
UsbcFdoSetD0Sync(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension);

NTSTATUS
NTAPI
PDO_HandleIdleNotification(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp);

VOID
NTAPI
UsbcCheckParentIdle(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension);

VOID
NTAPI
UsbcCancelParentIdle(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension);

VOID
NTAPI
UsbcWaitParentIdleDone(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension);

VOID
NTAPI
UsbcCompletePdoIdleIrp(
    _In_ PPDO_DEVICE_EXTENSION PdoExtension,
    _In_ NTSTATUS Status);

VOID
NTAPI
UsbcCompletePdoWaitWakeIrp(
    _In_ PPDO_DEVICE_EXTENSION PdoExtension,
    _In_ NTSTATUS Status);

VOID
NTAPI
UsbcCheckParentWaitWake(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension);

VOID
NTAPI
UsbcCancelParentWaitWake(
    _In_ PFDO_DEVICE_EXTENSION FdoExtension);

#endif /* _USBCCGP_H_ */
