/*
 * PROJECT:     ReactOS Game Controller Stack
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     XInput filter for HID game controllers, private definitions
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

#define _HIDPI_NO_FUNCTION_MACROS_
#include <ntifs.h>
#include <wdf.h>
#include <hidpddi.h>
#include <hidclass.h>

/* Shows up as "XihD" in pool dumps */
#define XIH_POOL_TAG 'DhiX'

#define XIH_READ_SLOTS        4

/* DevicePropertyFlags written by the INF into the driver key */
#define XIH_PROP_BUS_CHILD    0x01
#define XIH_PROP_XINPUT       0x02
#define XIH_PROP_HID_FILTER   0x04
#define XIH_PROP_MASK         0x1F

/* Input policy bits, always zero until a policy source exists */
#define XIH_POLICY_XBOX_APP   0x01
#define XIH_POLICY_EXCLUSIVE  0x02
#define XIH_POLICY_HIDE_SHARE 0x04

/* Revision stamped on every XInput answer */
#define XIH_REVISION          0x0103

/* XInput IOCTLs */
#define XIH_IOCTL_GET_INFORMATION     0x80006000
#define XIH_IOCTL_SHARE_BUTTON        0x80006380
#define XIH_IOCTL_SET_STATE           0x8000A010
#define XIH_IOCTL_POWER_DOWN          0x8000A01C
#define XIH_IOCTL_SEND_NEXUS          0x8000A38C
#define XIH_IOCTL_GET_CAPABILITIES    0x8000E004
#define XIH_IOCTL_GET_LED_STATE       0x8000E008
#define XIH_IOCTL_GET_STATE           0x8000E00C
#define XIH_IOCTL_WAIT_GUIDE          0x8000E014
#define XIH_IOCTL_GET_BATTERY         0x8000E018
#define XIH_IOCTL_GET_AUDIO           0x8000E020
#define XIH_IOCTL_SYSTEM_BUTTON       0x8000E384
#define XIH_IOCTL_UNFILTERED          0x8000E388
#define XIH_IOCTL_WAIT_INPUT          0x8000E3AC
#define XIH_IOCTL_GET_INFORMATION_EX  0x8000E3FC

/* Response sizes */
#define XIH_INFO_SIZE          12
#define XIH_CAPS_0101_SIZE     24
#define XIH_CAPS_0102_SIZE     36
#define XIH_STATE_0100_SIZE    20
#define XIH_STATE_0101_SIZE    29
#define XIH_IMAGE_SIZE         24
#define XIH_LEGACY_IMAGE_SIZE  17
#define XIH_WAIT_SIZE          29
#define XIH_INFO_EX_SIZE       949
#define XIH_INFO_EX_REQUEST    36

/* XUSB button word */
#define XIH_XUSB_START   0x0010
#define XIH_XUSB_BACK    0x0020
#define XIH_XUSB_LTHUMB  0x0040
#define XIH_XUSB_RTHUMB  0x0080
#define XIH_XUSB_LB      0x0100
#define XIH_XUSB_RB      0x0200
#define XIH_XUSB_GUIDE   0x0400
#define XIH_XUSB_A       0x1000
#define XIH_XUSB_B       0x2000
#define XIH_XUSB_X       0x4000
#define XIH_XUSB_Y       0x8000

/* XIH_PAD.Face, HID buttons 1 to 8 */
#define XIH_FACE_A      0x01
#define XIH_FACE_B      0x02
#define XIH_FACE_X      0x04
#define XIH_FACE_Y      0x08
#define XIH_FACE_LB     0x10
#define XIH_FACE_RB     0x20
#define XIH_FACE_VIEW   0x40
#define XIH_FACE_MENU   0x80

/* XIH_PAD.Extra */
#define XIH_EXTRA_LTHUMB   0x01
#define XIH_EXTRA_RTHUMB   0x02
#define XIH_EXTRA_PADDLES  0x3C
#define XIH_EXTRA_GUIDE    0x40
#define XIH_EXTRA_SHARE    0x80

/** Pad state parsed from one HID input report. Compared whole to detect changes. */
typedef struct _XIH_PAD
{
    USHORT LeftX;
    USHORT LeftY;
    USHORT RightX;
    USHORT RightY;
    USHORT LeftTrigger;
    USHORT RightTrigger;
    UCHAR Face;
    UCHAR Extra;
    UCHAR Hat;
    UCHAR Reserved;
    BOOLEAN ChordMatched;
    UCHAR Reserved2[3];
} XIH_PAD, *PXIH_PAD;

/** One read kept in flight on the self target */
typedef struct _XIH_READ_SLOT
{
    WDFREQUEST Request;
    WDFMEMORY Buffer;
    BOOLEAN Sending;
    BOOLEAN Free;
} XIH_READ_SLOT, *PXIH_READ_SLOT;

/** Per process queue of unfiltered state requests */
typedef struct _XIH_UNFILTERED
{
    LIST_ENTRY Link;
    ULONG Pid;
    WDFQUEUE Queue;
} XIH_UNFILTERED, *PXIH_UNFILTERED;

typedef struct _XIH_DEVICE
{
    WDFDEVICE Device;
    ULONG PropertyFlags;
    BOOLEAN Removed;
    BOOLEAN BatteryHasReportId;
    BOOLEAN Throttled;
    UCHAR LedState;
    WDFSPINLOCK Lock;

    /* Filled by the collection probe */
    USHORT VendorId;
    USHORT ProductId;
    USHORT Version;
    ULONG Battery;
    WDFMEMORY PreparsedMemory;
    HIDP_CAPS Caps;
    WDFMEMORY TranslatedReport;
    WDFMEMORY UsageList;
    WDFMEMORY QuiesceReport;

    WDFSTRING InterfaceName;
    WDFIOTARGET SelfTarget;
    XIH_READ_SLOT Slots[XIH_READ_SLOTS];

    WDFQUEUE ReadQueue;
    WDFQUEUE HidReads;
    WDFQUEUE Spare;
    WDFQUEUE Waits;
    LIST_ENTRY Unfiltered;

    /* Latest input, in XUSB form */
    XIH_PAD Pad;
    UCHAR LegacyImage[XIH_LEGACY_IMAGE_SIZE];
    UCHAR WaitReport[XIH_WAIT_SIZE];
    ULONG MaskedPacket;
    ULONG AccessibleNexusPid;

    /* Rumble throttle */
    WDFTIMER ThrottleTimer;
    WDFWORKITEM ThrottleWork;
    WDFMEMORY PendingWrite;
    BOOLEAN WriteBusy;
    LARGE_INTEGER LastWrite;
} XIH_DEVICE, *PXIH_DEVICE;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(XIH_DEVICE, XihGetDevice)

/** Current image as XInput sees it, inside the wait report */
#define XIH_IMAGE(Dev) (&(Dev)->WaitReport[5])

typedef struct _XIH_REQUEST
{
    WDFMEMORY UserBuffer;
    BOOLEAN XboxApp;
    ULONG Pid;
    ULONG ParentPid;
    LIST_ENTRY Link;
    WDFREQUEST Request;
} XIH_REQUEST, *PXIH_REQUEST;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(XIH_REQUEST, XihGetRequest)

typedef struct _XIH_FILE
{
    ULONG Pid;
    BOOLEAN Background;
} XIH_FILE, *PXIH_FILE;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(XIH_FILE, XihGetFile)

/** Driver wide state. The policy fields have no writer yet and stay zero. */
typedef struct _XIH_GLOBALS
{
    HIDP_DEVICE_DESC Substitute;
    HIDP_CAPS SubstituteCaps;
    BOOLEAN SuppressWake;
    BOOLEAN DeviceLocked;
    ULONG FocusPid;
    ULONG AdminPid;
    ULONG InputFlags;
    ULONG NexusPid;
    ULONG ChordMask;
    ULONG FocusEnabled;
} XIH_GLOBALS;

extern XIH_GLOBALS XihGlobals;

/* {EC87F1E3-C13B-4100-B5F7-8B84D54260CB} */
extern const GUID XihInterfaceGuid;

NTKERNELAPI
HANDLE
NTAPI
PsGetProcessInheritedFromUniqueProcessId(
    _In_ PEPROCESS Process);

/* hid.c */
PHIDP_PREPARSED_DATA
NTAPI
XihSubstitutePreparsed(VOID);

BOOLEAN
NTAPI
XihIsGamepad(
    _In_ PXIH_DEVICE Dev);

NTSTATUS
NTAPI
XihProbeCollection(
    _In_ PXIH_DEVICE Dev);

NTSTATUS
NTAPI
XihStartInput(
    _In_ PXIH_DEVICE Dev);

VOID
NTAPI
XihRumble(
    _In_ PXIH_DEVICE Dev,
    _In_ UCHAR Left,
    _In_ UCHAR Right,
    _In_ UCHAR LeftTrigger,
    _In_ UCHAR RightTrigger);

EVT_WDF_TIMER XihEvtThrottleTimer;
EVT_WDF_WORKITEM XihEvtThrottleWork;

/* driver.c */
EVT_WDF_OBJECT_CONTEXT_CLEANUP XihEvtQueueCleanup;

/* xinput.c */
ULONG
NTAPI
XihRequestorParent(
    _In_ WDFREQUEST Request);

BOOLEAN
NTAPI
XihIsLocalSystem(VOID);

VOID
NTAPI
XihDispatchXInput(
    _In_ PXIH_DEVICE Dev,
    _In_ WDFREQUEST Request,
    _In_ ULONG IoControlCode);

VOID
NTAPI
XihCompleteUnfiltered(
    _In_ PXIH_DEVICE Dev);
