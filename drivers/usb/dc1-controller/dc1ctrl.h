/*
 * PROJECT:     ReactOS Game Controller Stack
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Xbox peripherals USB transport private definitions
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include <ntifs.h>
#include <wdf.h>
#include <usb.h>
#include <usbdlib.h>
#include <wdfusb.h>

/* Shows up as "DC1C" in pool dumps */
#define DCC_POOL_TAG 'C1CD'

/* Requests the protocol driver above sends down the stack */
#define DCC_IOCTL_RECEIVE       CTL_CODE(0x4001, 0x700, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define DCC_IOCTL_SEND          CTL_CODE(0x4001, 0x701, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define DCC_IOCTL_AUDIO_ENABLE  CTL_CODE(0x4001, 0x702, METHOD_BUFFERED, FILE_READ_ACCESS)
#define DCC_IOCTL_TEST          CTL_CODE(0x4000, 0x72E, METHOD_BUFFERED, FILE_ANY_ACCESS)

/* Every message travels behind a 23 byte link header, the same one the radio uses */
#define DCC_LINK_HEADER     23
#define DCC_LINK_SOURCE     6
#define DCC_LINK_TYPE       12
#define DCC_LINK_TIME       14
#define DCC_LINK_TYPE_LOW   0x88
#define DCC_LINK_TYPE_HIGH  0x8E

/* Shortest send the transport accepts, header included */
#define DCC_MIN_SEND  10

/* Arrival message as the device sends it and as it is passed up */
#define DCC_HELLO_COMMAND       0x02
#define DCC_STATUS_COMMAND      0x03
#define DCC_SET_STATE_COMMAND   0x05
#define DCC_AUDIO_COMMAND       0x60
#define DCC_SYSTEM_FLAG         0x20
#define DCC_HELLO_PAYLOAD       28
#define DCC_HELLO_EX_PAYLOAD    41
#define DCC_HELLO_EX_SIZE       45
#define DCC_HELLO_MIN_MESSAGE   32
#define DCC_HELLO_OWNER         32
#define DCC_HELLO_INTERVAL      40
#define DCC_HELLO_TRANSPORT     44
#define DCC_BYE_SIZE            8

/* Commands 0xA0 to 0xBF belong to the legacy firmware updater */
#define DCC_LEGACY_UPDATE_CLASS  5

/* Reads kept pending on the data pipe */
#define DCC_PENDING_READS  4

/* Sends that do not finish in 15 seconds are cancelled */
#define DCC_SEND_TIMEOUT_MS  15000

/* How long a power down waits for the protocol driver to switch the device off */
#define DCC_STOP_TIMEOUT_MS  1000

/* Devices with more interfaces than this are refused */
#define DCC_MAX_INTERFACES  8

#define DCC_NO_SETTING  0xFF

/** Which alternate settings the transport picked while scanning the configuration. */
typedef struct _DCC_LAYOUT
{
    UCHAR AudioInterface;
    UCHAR AudioSetting;
    UCHAR QuietSetting;
    BOOLEAN AudioFound;
    UCHAR DataInterface;
    UCHAR FastSetting;
    UCHAR SlowSetting;
    BOOLEAN DataFound;
    UCHAR FastInterval;
    UCHAR SlowInterval;
} DCC_LAYOUT, *PDCC_LAYOUT;

/* DCC_DEVICE.IoState */
#define DCC_IO_RUNNING     1
#define DCC_IO_SUSPENDING  2
#define DCC_IO_STOPPED     3
#define DCC_IO_STARTING    4

/* DCC_DEVICE.IntervalMode */
#define DCC_INTERVAL_SINGLE  1
#define DCC_INTERVAL_FAST    2
#define DCC_INTERVAL_NONE    3

/** Device context of the FDO, one per USB device. */
typedef struct _DCC_DEVICE
{
    WDFDEVICE Device;
    WDFUSBDEVICE UsbDevice;
    LIST_ENTRY Link;
    WDFUSBPIPE InPipe;
    WDFUSBPIPE OutPipe;
    ULONG InPacketSize;
    WDFQUEUE ReceiveQueue;
    WDFQUEUE SendQueue;
    WDFREQUEST WriteRequest;
    WDFREQUEST CurrentSend;
    WDFWORKITEM ResetWork;
    NTSTATUS WriteFailure;
    DCC_LAYOUT Layout;
    ULONG IntervalMode;
    UCHAR InterfaceCount;
    ULONG UsbVersion;
    ULONGLONG DeviceId;
    UCHAR Hello[DCC_HELLO_PAYLOAD];
    BOOLEAN Configured;
    BOOLEAN Duplicate;
    BOOLEAN Listed;
    LONG IoState;
    WDFREQUEST PowerOffSend;
    KEVENT PowerOffSent;
} DCC_DEVICE, *PDCC_DEVICE;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(DCC_DEVICE, DccDeviceGet)

/** Context of the queues, pointing back at the device. */
typedef struct _DCC_QUEUE
{
    PDCC_DEVICE Owner;
} DCC_QUEUE, *PDCC_QUEUE;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(DCC_QUEUE, DccQueueGet)

/* driver.c */
VOID
NTAPI
DccListDevice(
    _In_ PDCC_DEVICE Context);

VOID
NTAPI
DccUnlistDevice(
    _In_ PDCC_DEVICE Context);

BOOLEAN
NTAPI
DccIsIdClaimedElsewhere(
    _In_ PDCC_DEVICE Context,
    _In_ ULONGLONG DeviceId);

/* usbio.c */
NTSTATUS
NTAPI
DccConfigureUsbDevice(
    _In_ PDCC_DEVICE Context);

NTSTATUS
NTAPI
DccStartPipes(
    _In_ PDCC_DEVICE Context);

VOID
NTAPI
DccStopPipes(
    _In_ PDCC_DEVICE Context);

NTSTATUS
NTAPI
DccProcessSendRequest(
    _In_ PDCC_DEVICE Context,
    _In_ WDFREQUEST Request);

EVT_WDF_WORKITEM DccResetWritePipeWork;

/* message.c */
VOID
NTAPI
DccDeliverMessage(
    _In_ PDCC_DEVICE Context,
    _In_reads_bytes_(Length) PUCHAR Message,
    _In_ SIZE_T Length,
    _In_ ULONGLONG Timestamp);

VOID
NTAPI
DccSendBye(
    _In_ PDCC_DEVICE Context);

ULONGLONG
NTAPI
DccMicroseconds(VOID);

ULONG
NTAPI
DccMessageLength(
    _In_reads_bytes_(Available) const UCHAR *Message,
    _In_ SIZE_T Available);

EVT_WDF_USB_READER_COMPLETION_ROUTINE DccEvtReadComplete;
