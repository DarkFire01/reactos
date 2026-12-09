/*
 * PROJECT:     ReactOS Game Controller Stack
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Gaming Input Protocol driver private definitions
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include <ntifs.h>
#include <wdf.h>
#include <usb.h>
#include <usbioctl.h>
#include <ntstrsafe.h>

/* Shows up as "GIPB" in pool dumps */
#define GIP_POOL_TAG 'BPIG'

/* Requests to the USB transport below */
#define GIP_IOCTL_RECEIVE  CTL_CODE(0x4001, 0x700, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define GIP_IOCTL_SEND     CTL_CODE(0x4001, 0x701, METHOD_BUFFERED, FILE_ANY_ACCESS)

/* Link header in front of every message, and the receive buffer size */
#define GIP_LINK_HEADER    23
#define GIP_RECEIVE_SIZE   0x80E
#define GIP_PENDING_READS  8

/* Header flags, the low nibble is the client */
#define GIP_FLAG_CLIENT_MASK  0x0F
#define GIP_FLAG_NEED_ACK     0x10
#define GIP_FLAG_SYSTEM       0x20
#define GIP_FLAG_CHUNK_START  0x40
#define GIP_FLAG_CHUNKED      0x80

/* System commands */
#define GIP_CMD_ACK           0x01
#define GIP_CMD_HELLO         0x02
#define GIP_CMD_STATUS        0x03
#define GIP_CMD_METADATA      0x04
#define GIP_CMD_SET_STATE     0x05
#define GIP_CMD_SECURITY      0x06
#define GIP_CMD_KEY           0x07
#define GIP_CMD_LED           0x0A
#define GIP_CMD_HID           0x0B

/* Client commands */
#define GIP_CMD_RUMBLE        0x09
#define GIP_CMD_INPUT         0x20

#define GIP_STATE_ON   0x00
#define GIP_STATE_OFF  0x01

#define GIP_MAX_CLIENTS      16
#define GIP_HELLO_SIZE       28
#define GIP_MAX_ASSEMBLY     0x4000
#define GIP_MAX_METADATA     0x400
#define GIP_MAX_HID_DESC     0x400
#define GIP_MAX_MESSAGE      64
#define GIP_MAX_FIRMWARE     16

/* Pacing of the per device state machine */
#define GIP_TICK_MS             16
#define GIP_ACTION_GAP_MS       15
#define GIP_METADATA_RETRY_MS   500
#define GIP_METADATA_TRIES      4
#define GIP_RUMBLE_GAP_MS       10

/* Gamepad input report given to the HID class driver */
#define GIP_REPORT_SIZE  18

/* Microsoft vendor id and the product id every USB gamepad is shown as */
#define GIP_VID_MICROSOFT   0x045E
#define GIP_PID_GAMEPAD     0x02FF

/** Life of one client of a device. */
typedef enum _GIP_CLIENT_STATE
{
    GipClientIdle = 0,
    GipClientArrived,
    GipClientConfigure,
    GipClientAuthenticate,
    GipClientReady,
    GipClientRunning,
    GipClientGone
} GIP_CLIENT_STATE;

/** What the metadata of a client says about it. */
typedef struct _GIP_METADATA
{
    BOOLEAN Valid;
    BOOLEAN Gamepad;
    BOOLEAN OptOut;
    BOOLEAN Virtual;
    BOOLEAN AudioOnly;
    BOOLEAN ConsoleMap;
    BOOLEAN EliteButtons;
    LONG ConsoleMapOffset;
    LONG EliteOffset;
    BOOLEAN InputDeclared;
    UCHAR FirmwareCount;
    USHORT Firmware[GIP_MAX_FIRMWARE][2];
    USHORT HidLength;
    UCHAR Hid[GIP_MAX_HID_DESC];
} GIP_METADATA, *PGIP_METADATA;

struct _GIP_HID;

/** One logical function of the device, picked by the low nibble of the flags. */
typedef struct _GIP_CLIENT
{
    GIP_CLIENT_STATE State;
    BOOLEAN RemoveRequested;
    BOOLEAN HidIndicated;
    ULONG Tries;
    ULONGLONG LastRequest;
    USHORT VendorId;
    USHORT ProductId;
    USHORT FirmwareMajor;
    USHORT FirmwareMinor;
    USHORT FirmwareBuild;
    USHORT FirmwareRevision;
    UCHAR Sequence;
    GIP_METADATA Metadata;

    /* Chunked message being put together */
    PUCHAR Assembly;
    ULONG AssemblyTotal;
    ULONG AssemblyReceived;
    UCHAR AssemblyCommand;
    UCHAR AssemblyFlags;

    /* Input report state and pending rumble */
    UCHAR Report[GIP_REPORT_SIZE];
    UCHAR Status;
    UCHAR Rumble[9];
    BOOLEAN RumblePending;
    ULONGLONG LastRumble;

    struct _GIP_HID *Hid;
} GIP_CLIENT, *PGIP_CLIENT;

/** Filter device context, one per USB device. */
typedef struct _GIP_BUS
{
    WDFDEVICE Device;
    WDFIOTARGET Lower;
    WDFTIMER Timer;
    KSPIN_LOCK Lock;
    ULONG Index;
    BOOLEAN Stopping;
    LONG ReadsPending;
    KEVENT ReadsDone;
    WDFREQUEST Reads[GIP_PENDING_READS];
    WDFMEMORY ReadBuffers[GIP_PENDING_READS];

    BOOLEAN Known;
    ULONGLONG DeviceId;
    UCHAR Transport;
    UCHAR SystemSequence;
    UCHAR SecuritySequence;
    ULONGLONG LastAction;

    GIP_CLIENT Clients[GIP_MAX_CLIENTS];
} GIP_BUS, *PGIP_BUS;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(GIP_BUS, GipBusGet)

/** Emulated USB HID device of one client. */
typedef struct _GIP_HID
{
    WDFDEVICE Device;
    PGIP_BUS Bus;
    UCHAR Client;
    WDFQUEUE ReadQueue;
    USHORT VendorId;
    USHORT ProductId;
    USHORT DescriptorLength;
    UCHAR Descriptor[GIP_MAX_HID_DESC];
} GIP_HID, *PGIP_HID;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(GIP_HID, GipHidGet)

/** Child list entry naming one HID child. */
typedef struct _GIP_CHILD_ID
{
    WDF_CHILD_IDENTIFICATION_DESCRIPTION_HEADER Header;
    PGIP_BUS Bus;
    UCHAR Client;
} GIP_CHILD_ID, *PGIP_CHILD_ID;

/** A message built under the lock and sent once it is released. */
typedef struct _GIP_OUTBOX
{
    ULONG Count;
    ULONG Length[8];
    UCHAR Data[8][GIP_MAX_MESSAGE];
} GIP_OUTBOX, *PGIP_OUTBOX;

/* driver.c */
ULONGLONG
NTAPI
GipNow(VOID);

VOID
NTAPI
GipFlushOutbox(
    _In_ PGIP_BUS Bus,
    _In_ PGIP_OUTBOX Outbox);

/* protocol.c */
ULONG
NTAPI
GipParseHeader(
    _In_reads_bytes_(Available) const UCHAR *Message,
    _In_ SIZE_T Available,
    _Out_ PULONG PayloadLength,
    _Out_ PULONG Extra);

VOID
NTAPI
GipQueueMessage(
    _Inout_ PGIP_OUTBOX Outbox,
    _In_ UCHAR Command,
    _In_ UCHAR Flags,
    _In_ UCHAR Sequence,
    _In_reads_bytes_opt_(Length) const UCHAR *Payload,
    _In_ ULONG Length);

UCHAR
NTAPI
GipNextSequence(
    _Inout_ PUCHAR Counter);

VOID
NTAPI
GipProcessPacket(
    _In_ PGIP_BUS Bus,
    _In_reads_bytes_(Length) const UCHAR *Packet,
    _In_ SIZE_T Length);

VOID
NTAPI
GipProcessDevice(
    _In_ PGIP_BUS Bus);

VOID
NTAPI
GipResetBus(
    _In_ PGIP_BUS Bus);

/* metadata.c */
BOOLEAN
NTAPI
GipParseMetadata(
    _In_reads_bytes_(Size) const UCHAR *Data,
    _In_ ULONG Size,
    _Out_ PGIP_METADATA Metadata);

/* hid.c */
EVT_WDF_CHILD_LIST_CREATE_DEVICE GipEvtChildCreate;

VOID
NTAPI
GipHidAnnounce(
    _In_ PGIP_BUS Bus,
    _In_ UCHAR Client);

VOID
NTAPI
GipHidWithdraw(
    _In_ PGIP_BUS Bus,
    _In_ UCHAR Client);

BOOLEAN
NTAPI
GipTranslateInput(
    _Inout_ PGIP_CLIENT Client,
    _In_ UCHAR Command,
    _In_ UCHAR Flags,
    _In_reads_bytes_(Length) const UCHAR *Payload,
    _In_ ULONG Length);

VOID
NTAPI
GipHidPostReport(
    _In_ PGIP_BUS Bus,
    _In_ UCHAR Client);

/* protocol.c */
NTSTATUS
NTAPI
GipSendOutputReport(
    _In_ PGIP_BUS Bus,
    _In_ UCHAR Client,
    _In_reads_bytes_(Length) const UCHAR *Report,
    _In_ ULONG Length);
