/*
 * PROJECT:     ReactOS Game Controller Stack
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Xbox 360 common controller driver private definitions
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#include <ntifs.h>
#include <wdf.h>
#include <usb.h>
#include <usbdlib.h>
#include <usbbusif.h>
#include <wdfusb.h>

/* Shows up as "Xusb" in pool dumps */
#define XUSB_POOL_TAG 'bsuX'

#define XUSB_MAX_BUSES        16
#define XUSB_MAX_PADS         4
#define XUSB_MAX_PORTS        4
#define XUSB_NO_PORT          0xFF
#define XUSB_WRITE_SLOTS      10
#define XUSB_PACKET_MAX       31
#define XUSB_REPORT_MAX       32
#define XUSB_RAW_STATE_SIZE   19
#define XUSB_CAPS_SIZE        18
#define XUSB_LINK_CAPS_SIZE   23
#define XUSB_BIND_SIZE        7

/* Revision stamped on every answer, whatever the caller asked for */
#define XUSB_REVISION         0x0103

/* Vendor specific class used by every pad, receiver and headset interface */
#define XUSB_INTERFACE_CLASS     0xFF
#define XUSB_INTERFACE_SUBCLASS  0x5D

/* bInterfaceProtocol values */
#define XUSB_PROTO_WIRED_PAD       0x01
#define XUSB_PROTO_PMD             0x02
#define XUSB_PROTO_WIRED_AUDIO     0x03
#define XUSB_PROTO_WIRELESS_PAD    0x81
#define XUSB_PROTO_WIRELESS_AUDIO  0x82
#define XUSB_PROTO_CHARGE          0xFF

/* Bus kinds reported through the interface protocol */
#define XUSB_BUS_WIRED     0x21
#define XUSB_BUS_WIRELESS  0x22

/* Raw state buttons */
#define XUSB_BUTTON_GUIDE   0x0400
#define XUSB_BUTTON_UNUSED  0x0800

/* Receiver connection poll, every 2.5 seconds */
#define XUSB_POLL_PERIOD_MS  2500

/* Response sizes of the XInput requests */
#define XUSB_INFO_SIZE        12
#define XUSB_INFO_EX_SIZE     949
#define XUSB_INFO_EX_REQUEST  36
#define XUSB_CAPS_0101_SIZE   24
#define XUSB_CAPS_0102_SIZE   36
#define XUSB_STATE_0100_SIZE  20
#define XUSB_STATE_0101_SIZE  29
#define XUSB_IMAGE_SIZE       24
#define XUSB_WAIT_SIZE        29

/* Vendor IN control transfers, to the device or to one interface */
#define XUSB_VENDOR_DEVICE_IN     0xC0
#define XUSB_VENDOR_INTERFACE_IN  0xC1
#define XUSB_VENDOR_REQUEST       0x01

/* Control transfer buffer sizes */
#define XUSB_ID_SIZE          4
#define XUSB_CTRL_CAPS_SIZE   20
#define XUSB_MOTOR_CAPS_SIZE  8

/** Packet bound for an OUT pipe. Length 0 means the format has no such packet. */
typedef struct _XUSB_PACKET
{
    ULONG Length;
    UCHAR Data[XUSB_PACKET_MAX];
} XUSB_PACKET, *PXUSB_PACKET;

/** What a receiver link report says about the controller that joined. */
typedef struct _XUSB_LINK
{
    ULONG Serial;
    UCHAR Link;
    UCHAR Subtype;
    USHORT VendorId;
    UCHAR Version;
} XUSB_LINK, *PXUSB_LINK;

struct _XUSB_PAD;
struct _XUSB_BUS;
struct _XUSB_HID;

/* Interface objects share one global numbering, used in the HID child IDs */
#define XUSB_MAX_SLOTS        64
#define XUSB_NO_SLOT          0xFF
#define XUSB_MAX_EXTRA_SLOTS  5

/* Subtypes that can carry a VID and PID override in the registry */
#define XUSB_VIDPID_ENTRIES   32

/** Values read from the registry when the bus is created. Zero means unset. */
typedef struct _XUSB_SETTINGS
{
    ULONG TriggerUsage;
    ULONG StickUsage;
    ULONG WheelUsage;
    ULONG PedalUsage;
    ULONG FlightUsage;
    ULONG WirelessVidPids[XUSB_VIDPID_ENTRIES];
} XUSB_SETTINGS, *PXUSB_SETTINGS;

/** Keeps one write in flight and sends only the newest value after it. */
typedef struct _XUSB_FUNNEL
{
    struct _XUSB_PAD *Pad;
    USHORT Sent;
    USHORT Latest;
    BOOLEAN Busy;
    BOOLEAN Force;
} XUSB_FUNNEL, *PXUSB_FUNNEL;

typedef struct _XUSB_WRITE_SLOT
{
    struct _XUSB_PAD *Pad;
    WDFREQUEST Request;
    WDFMEMORY Memory;
    PXUSB_FUNNEL Funnel;
} XUSB_WRITE_SLOT, *PXUSB_WRITE_SLOT;

/** XInput view of a connected controller. Valid only while Exists is set. */
typedef struct _XUSB_CONTROLLER
{
    BOOLEAN Exists;
    UCHAR Subtype;
    BOOLEAN CapsValid;
    BOOLEAN MotorsValid;
    UCHAR Caps[XUSB_CAPS_SIZE];
    UCHAR Motors[2];
    BOOLEAN Voice;
    BOOLEAN Pmd;
    BOOLEAN Navigation;
    BOOLEAN GuidePressed;
    BOOLEAN ChordMatched;
    UCHAR Raw[XUSB_RAW_STATE_SIZE];
    ULONG Packet[2];
    ULONG Reported[2];
    ULONG NexusPid;
    ULONG PendingNexusPid;
    ULONG PendingNexusDuration;
} XUSB_CONTROLLER, *PXUSB_CONTROLLER;

/* Indexes into XUSB_CONTROLLER.Packet and Reported */
#define XUSB_IMAGE_0100  0
#define XUSB_IMAGE_0101  1

/** One gamepad interface; a receiver has four. */
typedef struct _XUSB_PAD
{
    struct _XUSB_BUS *Bus;
    KSPIN_LOCK Lock;
    KSPIN_LOCK ReportLock;
    struct _XUSB_HID *Hid;
    BOOLEAN HidIndicated;
    UCHAR Slot;
    UCHAR Index;
    UCHAR Protocol;
    UCHAR InterfaceNumber;
    UCHAR Subtype;
    BOOLEAN Wireless;
    BOOLEAN AcceptReports;
    BOOLEAN Present;
    BOOLEAN Announced;
    BOOLEAN IdPending;
    BOOLEAN IdValid;
    UCHAR BatteryType;
    UCHAR BatteryLevel;
    UCHAR Link;
    ULONG DeviceId;
    USHORT VendorId;
    USHORT ProductId;
    USHORT Version;
    ULONG Generation;
    WDFUSBPIPE InPipe;
    WDFUSBPIPE OutPipe;
    WDFQUEUE GuideQueue;
    XUSB_FUNNEL Led;
    XUSB_FUNNEL Rumble;
    XUSB_WRITE_SLOT Slots[XUSB_WRITE_SLOTS];
    UCHAR FreeSlots[XUSB_WRITE_SLOTS];
    UCHAR FreeCount;
    XUSB_CONTROLLER Controller;
    LIST_ENTRY WaitRequests;
    LIST_ENTRY UnfilteredRequests;
} XUSB_PAD, *PXUSB_PAD;

/** Device context of the FDO, one per USB device. */
typedef struct _XUSB_BUS
{
    WDFDEVICE Device;
    WDFUSBDEVICE UsbDevice;
    WDFTIMER PollTimer;
    USB_DEVICE_DESCRIPTOR Descriptor;
    PUSB_CONFIGURATION_DESCRIPTOR Config;
    USHORT ConfigLength;
    BOOLEAN FormatChosen;
    BOOLEAN WirelessFormat;
    UCHAR Kind;
    BOOLEAN HasWireless;
    BOOLEAN PmdPresent;
    BOOLEAN ChildrenGone;
    UCHAR PadCount;
    UCHAR PadsCreated;
    PXUSB_PAD Pads[XUSB_MAX_PADS];
    UCHAR Bind[XUSB_BIND_SIZE];
    BOOLEAN BindValid;
    BOOLEAN BindPending;
    BOOLEAN Prepared;
    USB_BUS_INTERFACE_USBDI_V1 Usbdi;
    PWSTR ProductName;
    XUSB_SETTINGS Settings;
    UCHAR AudioCount;
    UCHAR ExtraSlotCount;
    UCHAR ExtraSlots[XUSB_MAX_EXTRA_SLOTS];
} XUSB_BUS, *PXUSB_BUS;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(XUSB_BUS, XusbBusGet)

typedef
VOID
NTAPI
XUSB_CONTROL_DONE(
    _In_ PVOID Owner,
    _In_ ULONG Cookie,
    _In_ NTSTATUS Status,
    _In_reads_bytes_(Length) PUCHAR Data,
    _In_ ULONG Length);

typedef XUSB_CONTROL_DONE *PXUSB_CONTROL_DONE;

/** Per request state for requests the driver holds on its own lists. */
typedef struct _XUSB_REQUEST
{
    LIST_ENTRY Link;
    PKSPIN_LOCK Lock;
    PIRP Irp;
    PUCHAR Buffer;
    ULONG Pid;
    ULONG ParentPid;
    BOOLEAN Queued;
    BOOLEAN SystemCaller;
} XUSB_REQUEST, *PXUSB_REQUEST;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(XUSB_REQUEST, XusbRequestGet)

/** Context of a vendor control transfer sent by XusbSendControl. */
typedef struct _XUSB_TRANSFER
{
    PXUSB_CONTROL_DONE Done;
    PVOID Owner;
    ULONG Cookie;
    ULONG Length;
    WDFMEMORY Memory;
} XUSB_TRANSFER, *PXUSB_TRANSFER;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(XUSB_TRANSFER, XusbTransferGet)

/** Driver wide state, shared by every bus. */
typedef struct _XUSB_GLOBALS
{
    KSPIN_LOCK Lock;
    PXUSB_BUS Buses[XUSB_MAX_BUSES];
    PXUSB_PAD Ports[XUSB_MAX_PORTS];
    BOOLEAN SlotsInUse[XUSB_MAX_SLOTS];
    ULONG PreparedCount;
    LIST_ENTRY SystemButtonRequests;

    /* Focus state. Nothing publishes it on ReactOS, so it stays zero. */
    ULONG InputFlags;
    ULONG FocusPid;
    ULONG AdminPid;
    ULONG NexusListenerPid;
    ULONG ChordMask;
    ULONG XInputFocusEnabled;
    ULONG DeviceLocked;
} XUSB_GLOBALS, *PXUSB_GLOBALS;

/* XUSB_GLOBALS.InputFlags */
#define XUSB_INPUT_HIDE_GUIDE  0x01
#define XUSB_INPUT_EXCLUSIVE   0x02

extern XUSB_GLOBALS XusbGlobals;

/* driver.c */
UCHAR
NTAPI
XusbGetPort(
    _In_ PXUSB_PAD Pad);

VOID
NTAPI
XusbClearPort(
    _In_ PXUSB_PAD Pad);

VOID
NTAPI
XusbCleanupChildren(
    _In_ PXUSB_BUS Bus);

UCHAR
NTAPI
XusbAllocateSlot(VOID);

VOID
NTAPI
XusbFreeSlot(
    _In_ UCHAR Slot);

UCHAR
NTAPI
XusbBusIndex(
    _In_ PXUSB_BUS Bus);

/* usbio.c */
NTSTATUS
NTAPI
XusbOpenUsbDevice(
    _In_ PXUSB_BUS Bus);

VOID
NTAPI
XusbCreateChildren(
    _In_ PXUSB_BUS Bus);

_Success_(return != 0)
USHORT
NTAPI
XusbFindXusbDescriptor(
    _In_ PXUSB_BUS Bus,
    _In_ USHORT InterfaceOffset);

UCHAR
NTAPI
XusbFindEndpoint(
    _In_ PXUSB_BUS Bus,
    _In_ USHORT DescriptorOffset,
    _In_ BOOLEAN In,
    _In_ UCHAR Kind);

NTSTATUS
NTAPI
XusbOpenPadPipes(
    _In_ PXUSB_PAD Pad,
    _In_ USHORT DescriptorOffset);

VOID
NTAPI
XusbStartPadPipes(
    _In_ PXUSB_PAD Pad);

VOID
NTAPI
XusbStopPadPipes(
    _In_ PXUSB_PAD Pad);

NTSTATUS
NTAPI
XusbSendControl(
    _In_ PXUSB_BUS Bus,
    _In_ UCHAR RequestType,
    _In_ UCHAR Request,
    _In_ USHORT Value,
    _In_ USHORT Index,
    _In_ USHORT Length,
    _In_ PXUSB_CONTROL_DONE Done,
    _In_ PVOID Owner,
    _In_ ULONG Cookie);

VOID
NTAPI
XusbQueryBindInfo(
    _In_ PXUSB_BUS Bus);

BOOLEAN
NTAPI
XusbWrite(
    _In_ PXUSB_PAD Pad,
    _In_ PXUSB_PACKET Packet,
    _In_opt_ PXUSB_FUNNEL Funnel);

/* protocol.c */
_Success_(return != FALSE)
BOOLEAN
NTAPI
XusbDecodeState(
    _In_ BOOLEAN Wireless,
    _In_reads_(XUSB_REPORT_MAX) const UCHAR *Report,
    _Outptr_ const UCHAR **State);

_Success_(return != FALSE)
BOOLEAN
NTAPI
XusbDecodeConnection(
    _In_ BOOLEAN Wireless,
    _In_reads_(XUSB_REPORT_MAX) const UCHAR *Report,
    _Out_ PBOOLEAN Connected);

_Success_(return != FALSE)
BOOLEAN
NTAPI
XusbDecodeLink(
    _In_ BOOLEAN Wireless,
    _In_reads_(XUSB_REPORT_MAX) const UCHAR *Report,
    _Out_ PXUSB_LINK Link);

_Success_(return != FALSE)
BOOLEAN
NTAPI
XusbDecodeBattery(
    _In_ BOOLEAN Wireless,
    _In_reads_(XUSB_REPORT_MAX) const UCHAR *Report,
    _Out_ PUCHAR Level,
    _Out_ PUCHAR Type);

_Success_(return != FALSE)
BOOLEAN
NTAPI
XusbDecodeCaps(
    _In_ BOOLEAN Wireless,
    _In_reads_(XUSB_REPORT_MAX) const UCHAR *Report,
    _Out_writes_(XUSB_LINK_CAPS_SIZE) PUCHAR Caps);

VOID
NTAPI
XusbFormatRumble(
    _In_ BOOLEAN Wireless,
    _In_ UCHAR Left,
    _In_ UCHAR Right,
    _Out_ PXUSB_PACKET Packet);

VOID
NTAPI
XusbFormatGain(
    _In_ BOOLEAN Wireless,
    _In_ UCHAR Gain,
    _Out_ PXUSB_PACKET Packet);

VOID
NTAPI
XusbFormatLed(
    _In_ BOOLEAN Wireless,
    _In_ UCHAR Pattern,
    _Out_ PXUSB_PACKET Packet);

VOID
NTAPI
XusbFormatPower(
    _In_ BOOLEAN Wireless,
    _In_ UCHAR State,
    _Out_ PXUSB_PACKET Packet);

VOID
NTAPI
XusbFormatBatteryQuery(
    _In_ BOOLEAN Wireless,
    _Out_ PXUSB_PACKET Packet);

VOID
NTAPI
XusbFormatConnectionQuery(
    _In_ BOOLEAN Wireless,
    _Out_ PXUSB_PACKET Packet);

VOID
NTAPI
XusbFormatCapsQuery(
    _In_ BOOLEAN Wireless,
    _Out_ PXUSB_PACKET Packet);

/* pad.c */
NTSTATUS
NTAPI
XusbCreatePad(
    _In_ PXUSB_BUS Bus,
    _In_ USHORT InterfaceOffset,
    _In_ UCHAR Protocol);

VOID
NTAPI
XusbDestroyPad(
    _In_ PXUSB_PAD Pad);

VOID
NTAPI
XusbPadConnected(
    _In_ PXUSB_PAD Pad,
    _In_ UCHAR Subtype);

VOID
NTAPI
XusbPadDisconnected(
    _In_ PXUSB_PAD Pad);

VOID
NTAPI
XusbSetLed(
    _In_ PXUSB_PAD Pad,
    _In_ UCHAR Pattern);

VOID
NTAPI
XusbSetRumble(
    _In_ PXUSB_PAD Pad,
    _In_ UCHAR Left,
    _In_ UCHAR Right);

VOID
NTAPI
XusbWriteDone(
    _In_ PXUSB_PAD Pad,
    _In_opt_ PXUSB_FUNNEL Funnel,
    _In_ NTSTATUS Status);

VOID
NTAPI
XusbQueryDeviceId(
    _In_ PXUSB_PAD Pad);

VOID
NTAPI
XusbRequestBattery(
    _In_ PXUSB_PAD Pad);

VOID
NTAPI
XusbPollConnection(
    _In_ PXUSB_PAD Pad);

VOID
NTAPI
XusbPowerOff(
    _In_ PXUSB_PAD Pad);

EVT_WDF_USB_READER_COMPLETION_ROUTINE XusbEvtReadComplete;

/* xinput.c */
EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL XusbEvtIoDeviceControl;
EVT_WDF_IO_QUEUE_IO_DEFAULT XusbEvtIoDefault;
EVT_WDF_IO_QUEUE_IO_STOP XusbEvtIoStop;
EVT_WDF_REQUEST_CANCEL XusbEvtHeldRequestCancel;

VOID
NTAPI
XusbStateArrived(
    _In_ PXUSB_PAD Pad,
    _In_reads_(XUSB_RAW_STATE_SIZE) const UCHAR *State,
    _In_ BOOLEAN GuidePressed);

VOID
NTAPI
XusbCompleteHeldRequests(
    _In_ PXUSB_PAD Pad,
    _In_ PLIST_ENTRY Head,
    _In_ NTSTATUS Status);

BOOLEAN
NTAPI
XusbIsLocalSystem(VOID);

/* hid.c */

/** Identification description of a child; the pad and kind name it. */
typedef struct _XUSB_CHILD_ID
{
    WDF_CHILD_IDENTIFICATION_DESCRIPTION_HEADER Header;
    PXUSB_PAD Pad;
    ULONG Kind;
} XUSB_CHILD_ID, *PXUSB_CHILD_ID;

/* XUSB_CHILD_ID.Kind */
#define XUSB_CHILD_GAME_HID  1

EVT_WDF_CHILD_LIST_CREATE_DEVICE XusbEvtChildCreate;
EVT_WDF_CHILD_LIST_IDENTIFICATION_DESCRIPTION_CLEANUP XusbEvtChildIdCleanup;

_Must_inspect_result_
struct _XUSB_HID *
NTAPI
XusbHidCreate(
    _In_ PXUSB_PAD Pad,
    _In_ UCHAR Subtype);

VOID
NTAPI
XusbHidReference(
    _In_ struct _XUSB_HID *Hid);

VOID
NTAPI
XusbHidRelease(
    _In_ struct _XUSB_HID *Hid);

BOOLEAN
NTAPI
XusbHidHasPdo(
    _In_ struct _XUSB_HID *Hid);

VOID
NTAPI
XusbHidPost(
    _In_ struct _XUSB_HID *Hid,
    _In_reads_(XUSB_RAW_STATE_SIZE) const UCHAR *State);
