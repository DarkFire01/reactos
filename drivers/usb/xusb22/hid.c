/*
 * PROJECT:     ReactOS Game Controller Stack
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Emulated USB HID child for every connected controller
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "xusb22.h"
#include <usbioctl.h>
#include <ntstrsafe.h>
#include <sha1.h>

#define NDEBUG
#include <debug.h>

/* Shows up as "Xhid" and "Xrep" in pool dumps */
#define XUSB_HID_TAG     'dihX'
#define XUSB_REPORT_TAG  'perX'

/* Idle notification input is a USB_IDLE_CALLBACK_INFO */
#define XUSB_IDLE_INFO_SIZE  8

/* Queued reports are replayed at most this many rounds after an idle callback */
#define XUSB_IDLE_REPLAY_ROUNDS  5

/* Fake pipe and configuration handed to the HID class driver */
#define XUSB_HID_PIPE_HANDLE    ((USBD_PIPE_HANDLE)1)
#define XUSB_HID_CONFIG_HANDLE  ((USBD_CONFIGURATION_HANDLE)1)
#define XUSB_HID_ENDPOINT       0x81
#define XUSB_HID_PACKET         0x20
#define XUSB_HID_INTERVAL       0x04
#define XUSB_HID_MAX_TRANSFER   50

/* HID SET_IDLE, the only class request that is accepted */
#define XUSB_HID_SET_IDLE  0x0A

/* Where the report descriptor length sits in the configuration answer */
#define XUSB_HID_LENGTH_OFFSET  25

/* Ports answer GET_PORT_STATUS with this information and a failure */
#define XUSB_PORT_STATUS_INFO  3

#define XUSB_NAME_CHARS  256

/* Usages that live on the simulation controls page */
#define XUSB_USAGE_RUDDER    0xBA
#define XUSB_USAGE_THROTTLE  0xBB
#define XUSB_PAGE_DESKTOP    0x01
#define XUSB_PAGE_SIMULATION 0x02

/* Subtypes with a designation or layout of their own */
#define XUSB_SUBTYPE_MASK         0x7F
#define XUSB_SUBTYPE_GAMEPAD      1
#define XUSB_SUBTYPE_WHEEL        2
#define XUSB_SUBTYPE_ARCADE       3
#define XUSB_SUBTYPE_FLIGHT       4
#define XUSB_SUBTYPE_DANCE        5
#define XUSB_SUBTYPE_GUITAR       6
#define XUSB_SUBTYPE_GUITAR_ALT   7
#define XUSB_SUBTYPE_DRUMS        8
#define XUSB_SUBTYPE_GUITAR_BASS  11
#define XUSB_SUBTYPE_ARCADE_PAD   19

/* Product IDs used for wireless gamepads and wheels without one of their own */
#define XUSB_MICROSOFT_VID        0x045E
#define XUSB_WIRELESS_PAD_PID     0x02A1
#define XUSB_WIRELESS_WHEEL_PID   0x02A2

typedef enum _XUSB_HID_KIND
{
    XusbHidGamepad,
    XusbHidWheel,
    XusbHidArcade,
    XusbHidFlight,
    XusbHidDance,
    XusbHidGuitar,
    XusbHidCallButton
} XUSB_HID_KIND;

/* Indexes into XUSB_HID.Usage */
#define XUSB_USE_TRIGGER_A  0
#define XUSB_USE_TRIGGER_B  1
#define XUSB_USE_RIGHT_X    2
#define XUSB_USE_RIGHT_Y    3
#define XUSB_USE_LEFT_X     4
#define XUSB_USE_LEFT_Y     5
#define XUSB_USE_WHEEL      0
#define XUSB_USE_PEDAL_A    1
#define XUSB_USE_PEDAL_B    2
#define XUSB_USE_COUNT      6

/** One emulated HID device. The owner and the PDO each hold a reference. */
typedef struct _XUSB_HID
{
    LONG References;
    PXUSB_BUS Bus;
    PXUSB_PAD Pad;
    PXUSB_AUDIO Audio;
    XUSB_HID_KIND Kind;
    BOOLEAN Pressed;
    UCHAR Subtype;
    UCHAR Usage[XUSB_USE_COUNT];
    WDFDEVICE Device;
    WDFQUEUE ReadQueue;
    WDFQUEUE IdleQueue;
    PIO_WORKITEM WorkItem;
    EX_RUNDOWN_REF Rundown;
    BOOLEAN RundownDone;
    KSPIN_LOCK Lock;
    BOOLEAN Idling;
    LIST_ENTRY Pending;
    PUSB_IDLE_CALLBACK_INFO IdleInfo;
    USB_DEVICE_DESCRIPTOR DeviceDescriptor;
    WCHAR Name[XUSB_NAME_CHARS];
} XUSB_HID, *PXUSB_HID;

/** A report held back while the idle callback runs. */
typedef struct _XUSB_HID_REPORT
{
    LIST_ENTRY Link;
    UCHAR State[XUSB_RAW_STATE_SIZE];
} XUSB_HID_REPORT, *PXUSB_HID_REPORT;

typedef struct _XUSB_HID_PDO
{
    PXUSB_HID Hid;
} XUSB_HID_PDO, *PXUSB_HID_PDO;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(XUSB_HID_PDO, XusbHidPdoGet)

static EVT_WDF_IO_QUEUE_IO_DEFAULT XusbHidEvtIoInvalid;
static EVT_WDF_IO_QUEUE_IO_READ XusbHidEvtIoRead;
static EVT_WDF_IO_QUEUE_IO_WRITE XusbHidEvtIoWrite;
static EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL XusbHidEvtIoDeviceControl;
static EVT_WDF_IO_QUEUE_IO_INTERNAL_DEVICE_CONTROL XusbHidEvtIoInternal;
static EVT_WDF_DEVICE_SELF_MANAGED_IO_FLUSH XusbHidEvtFlush;
static EVT_WDF_OBJECT_CONTEXT_CLEANUP XusbHidEvtPdoCleanup;
static IO_WORKITEM_ROUTINE XusbHidIdleWorker;

static
PCWSTR
NTAPI
XusbHidName(
    _In_ PXUSB_HID Hid);

/* Namespace of the container IDs of wireless pads */
static const GUID XusbContainerNamespace =
    {0x423E48D1, 0x615B, 0x40E3, {0xA7, 0x2D, 0x16, 0x58, 0xA1, 0xDA, 0x5F, 0xD3}};

/* Hat value for the low four button bits, null outside 1 to 8 */
static const UCHAR XusbHatTable[16] =
{
    0, 1, 5, 0, 7, 8, 6, 1, 3, 2, 4, 3, 6, 1, 5, 0
};

/* Configuration answer: one HID interface with one interrupt IN endpoint */
static const UCHAR XusbHidConfiguration[34] =
{
    0x09, 0x02, 0x22, 0x00, 0x01, 0x01, 0x00, 0xA0, 0x32,
    0x09, 0x04, 0x00, 0x00, 0x01, 0x03, 0x00, 0x00, 0x00,
    0x09, 0x21, 0x11, 0x01, 0x00, 0x01, 0x22, 0x00, 0x00,
    0x07, 0x05, 0x09, 0x03, 0x20, 0x00, 0x04
};

/* Language list answer for string 0, US English */
static const UCHAR XusbHidLanguages[4] = { 0x04, 0x03, 0x09, 0x04 };

static const UCHAR XusbPadOneTrigger[120] =
{
    0x05, 0x01, 0x09, 0x05, 0xA1, 0x01, 0xA1, 0x00, 0x09, 0x30, 0x09, 0x31, 0x15, 0x00, 0x26, 0xFF,
    0xFF, 0x35, 0x00, 0x46, 0xFF, 0xFF, 0x95, 0x02, 0x75, 0x10, 0x81, 0x02, 0xC0, 0xA1, 0x00, 0x09,
    0x33, 0x09, 0x34, 0x15, 0x00, 0x26, 0xFF, 0xFF, 0x35, 0x00, 0x46, 0xFF, 0xFF, 0x95, 0x02, 0x75,
    0x10, 0x81, 0x02, 0xC0, 0xA1, 0x00, 0x09, 0x32, 0x15, 0x00, 0x26, 0xFF, 0xFF, 0x35, 0x00, 0x46,
    0xFF, 0xFF, 0x95, 0x01, 0x75, 0x10, 0x81, 0x02, 0xC0, 0x05, 0x09, 0x19, 0x01, 0x29, 0x0A, 0x95,
    0x0A, 0x75, 0x01, 0x81, 0x02, 0x05, 0x01, 0x09, 0x39, 0x15, 0x01, 0x25, 0x08, 0x35, 0x00, 0x46,
    0x3B, 0x10, 0x66, 0x0E, 0x00, 0x75, 0x04, 0x95, 0x01, 0x81, 0x42, 0x75, 0x02, 0x95, 0x01, 0x81,
    0x03, 0x75, 0x08, 0x95, 0x02, 0x81, 0x03, 0xC0
};

static const UCHAR XusbPadTwoTriggers[129] =
{
    0x05, 0x01, 0x09, 0x05, 0xA1, 0x01, 0xA1, 0x00, 0x09, 0x30, 0x09, 0x31, 0x15, 0x00, 0x26, 0xFF,
    0xFF, 0x35, 0x00, 0x46, 0xFF, 0xFF, 0x95, 0x02, 0x75, 0x10, 0x81, 0x02, 0xC0, 0xA1, 0x00, 0x09,
    0x33, 0x09, 0x34, 0x15, 0x00, 0x26, 0xFF, 0xFF, 0x35, 0x00, 0x46, 0xFF, 0xFF, 0x95, 0x02, 0x75,
    0x10, 0x81, 0x02, 0xC0, 0x05, 0x01, 0x09, 0x32, 0x15, 0x00, 0x26, 0xFF, 0x00, 0x95, 0x01, 0x75,
    0x08, 0x81, 0x02, 0x05, 0x01, 0x09, 0x35, 0x15, 0x00, 0x26, 0xFF, 0x00, 0x95, 0x01, 0x75, 0x08,
    0x81, 0x02, 0x05, 0x09, 0x19, 0x01, 0x29, 0x0A, 0x95, 0x0A, 0x75, 0x01, 0x81, 0x02, 0x05, 0x01,
    0x09, 0x39, 0x15, 0x01, 0x25, 0x08, 0x35, 0x00, 0x46, 0x3B, 0x10, 0x66, 0x0E, 0x00, 0x75, 0x04,
    0x95, 0x01, 0x81, 0x42, 0x75, 0x02, 0x95, 0x01, 0x81, 0x03, 0x75, 0x08, 0x95, 0x02, 0x81, 0x03,
    0xC0
};

static const UCHAR XusbWheelOnePedal[101] =
{
    0x05, 0x01, 0x09, 0x05, 0xA1, 0x01, 0xA1, 0x00, 0x09, 0x30, 0x15, 0x00, 0x26, 0xFF, 0xFF, 0x35,
    0x00, 0x46, 0xFF, 0xFF, 0x95, 0x01, 0x75, 0x10, 0x81, 0x02, 0xC0, 0xA1, 0x00, 0x09, 0x32, 0x15,
    0x00, 0x26, 0xFF, 0xFF, 0x35, 0x00, 0x46, 0xFF, 0xFF, 0x95, 0x01, 0x75, 0x10, 0x81, 0x02, 0xC0,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x0A, 0x95, 0x0A, 0x75, 0x01, 0x81, 0x02, 0x75, 0x06, 0x95, 0x01,
    0x81, 0x03, 0x05, 0x01, 0x09, 0x39, 0x15, 0x01, 0x25, 0x08, 0x35, 0x00, 0x46, 0x3B, 0x10, 0x66,
    0x0E, 0x00, 0x75, 0x04, 0x95, 0x01, 0x81, 0x42, 0x75, 0x04, 0x95, 0x01, 0x81, 0x03, 0x75, 0x08,
    0x95, 0x01, 0x81, 0x03, 0xC0
};

static const UCHAR XusbWheelTwoPedals[110] =
{
    0x05, 0x01, 0x09, 0x05, 0xA1, 0x01, 0xA1, 0x00, 0x09, 0x30, 0x15, 0x00, 0x26, 0xFF, 0xFF, 0x35,
    0x00, 0x46, 0xFF, 0xFF, 0x95, 0x01, 0x75, 0x10, 0x81, 0x02, 0xC0, 0x05, 0x01, 0x09, 0x32, 0x15,
    0x00, 0x26, 0xFF, 0x00, 0x95, 0x01, 0x75, 0x08, 0x81, 0x02, 0x05, 0x02, 0x09, 0xBB, 0x15, 0x00,
    0x26, 0xFF, 0x00, 0x95, 0x01, 0x75, 0x08, 0x81, 0x02, 0x05, 0x09, 0x19, 0x01, 0x29, 0x0A, 0x95,
    0x0A, 0x75, 0x01, 0x81, 0x02, 0x75, 0x06, 0x95, 0x01, 0x81, 0x03, 0x05, 0x01, 0x09, 0x39, 0x15,
    0x01, 0x25, 0x08, 0x35, 0x00, 0x46, 0x3B, 0x10, 0x66, 0x0E, 0x00, 0x75, 0x04, 0x95, 0x01, 0x81,
    0x42, 0x75, 0x04, 0x95, 0x01, 0x81, 0x03, 0x75, 0x08, 0x95, 0x01, 0x81, 0x03, 0xC0
};

static const UCHAR XusbFlightStick[127] =
{
    0x05, 0x01, 0x09, 0x04, 0xA1, 0x01, 0x05, 0x01, 0x09, 0x32, 0x15, 0x00, 0x26, 0xFF, 0x00, 0x95,
    0x01, 0x75, 0x08, 0x81, 0x02, 0x05, 0x01, 0x09, 0x35, 0x15, 0x00, 0x26, 0xFF, 0x00, 0x95, 0x01,
    0x75, 0x08, 0x81, 0x02, 0x05, 0x01, 0x09, 0x01, 0xA1, 0x00, 0x09, 0x30, 0x09, 0x31, 0x15, 0x00,
    0x26, 0xFF, 0xFF, 0x35, 0x00, 0x46, 0xFF, 0xFF, 0x95, 0x02, 0x75, 0x10, 0x81, 0x02, 0xC0, 0xA1,
    0x00, 0x09, 0x33, 0x09, 0x34, 0x15, 0x00, 0x26, 0xFF, 0xFF, 0x35, 0x00, 0x46, 0xFF, 0xFF, 0x95,
    0x02, 0x75, 0x10, 0x81, 0x02, 0xC0, 0x05, 0x09, 0x19, 0x01, 0x29, 0x0A, 0x95, 0x0A, 0x75, 0x01,
    0x81, 0x02, 0x05, 0x01, 0x09, 0x39, 0x15, 0x01, 0x25, 0x08, 0x35, 0x00, 0x46, 0x3B, 0x10, 0x66,
    0x0E, 0x00, 0x75, 0x04, 0x95, 0x01, 0x81, 0x42, 0x75, 0x02, 0x95, 0x01, 0x81, 0x03, 0xC0
};

/* Arcade sticks and dance pads report buttons and the hat only */
static const UCHAR XusbButtonsOnly[59] =
{
    0x05, 0x01, 0x09, 0x05, 0xA1, 0x01, 0x05, 0x09, 0x19, 0x01, 0x29, 0x0A, 0x95, 0x0A, 0x75, 0x01,
    0x81, 0x02, 0x75, 0x06, 0x95, 0x01, 0x81, 0x03, 0x05, 0x01, 0x09, 0x39, 0x15, 0x01, 0x25, 0x08,
    0x35, 0x00, 0x46, 0x3B, 0x10, 0x66, 0x0E, 0x00, 0x75, 0x04, 0x95, 0x01, 0x81, 0x42, 0x75, 0x04,
    0x95, 0x01, 0x81, 0x03, 0x75, 0x08, 0x95, 0x01, 0x81, 0x03, 0xC0
};

static const UCHAR XusbGuitarDial[116] =
{
    0x05, 0x01, 0x09, 0x05, 0xA1, 0x01, 0xA1, 0x00, 0x09, 0x35, 0x15, 0x00, 0x26, 0xFF, 0xFF, 0x35,
    0x00, 0x46, 0xFF, 0xFF, 0x95, 0x01, 0x75, 0x10, 0x81, 0x02, 0xC0, 0x05, 0x01, 0x09, 0x36, 0x15,
    0x00, 0x26, 0xFF, 0xFF, 0x95, 0x01, 0x75, 0x10, 0x81, 0x02, 0x05, 0x01, 0x09, 0x37, 0x15, 0x00,
    0x26, 0xFF, 0x00, 0x95, 0x01, 0x75, 0x08, 0x81, 0x02, 0x75, 0x08, 0x95, 0x01, 0x81, 0x03, 0x05,
    0x09, 0x19, 0x01, 0x29, 0x0A, 0x95, 0x0A, 0x75, 0x01, 0x81, 0x02, 0x75, 0x06, 0x95, 0x01, 0x81,
    0x03, 0x05, 0x01, 0x09, 0x39, 0x15, 0x01, 0x25, 0x08, 0x35, 0x00, 0x46, 0x3B, 0x10, 0x66, 0x0E,
    0x00, 0x75, 0x04, 0x95, 0x01, 0x81, 0x42, 0x75, 0x04, 0x95, 0x01, 0x81, 0x03, 0x75, 0x08, 0x95,
    0x01, 0x81, 0x03, 0xC0
};

/* Headset call button: one vendor defined bit on the consumer page */
static const UCHAR XusbCallButton[35] =
{
    0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x06, 0x00, 0xFF, 0x0A, 0x07, 0xFD, 0x15, 0x00, 0x25, 0x01,
    0x95, 0x01, 0x75, 0x01, 0x81, 0x02, 0x75, 0x07, 0x95, 0x01, 0x81, 0x03, 0x75, 0x08, 0x95, 0x03,
    0x81, 0x03, 0xC0
};

static const UCHAR XusbGuitarNoDial[101] =
{
    0x05, 0x01, 0x09, 0x05, 0xA1, 0x01, 0xA1, 0x00, 0x09, 0x35, 0x15, 0x00, 0x26, 0xFF, 0xFF, 0x35,
    0x00, 0x46, 0xFF, 0xFF, 0x95, 0x01, 0x75, 0x10, 0x81, 0x02, 0xC0, 0x05, 0x01, 0x09, 0x36, 0x15,
    0x00, 0x26, 0xFF, 0xFF, 0x95, 0x01, 0x75, 0x10, 0x81, 0x02, 0x75, 0x10, 0x95, 0x01, 0x81, 0x03,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x0A, 0x95, 0x0A, 0x75, 0x01, 0x81, 0x02, 0x75, 0x06, 0x95, 0x01,
    0x81, 0x03, 0x05, 0x01, 0x09, 0x39, 0x15, 0x01, 0x25, 0x08, 0x35, 0x00, 0x46, 0x3B, 0x10, 0x66,
    0x0E, 0x00, 0x75, 0x04, 0x95, 0x01, 0x81, 0x42, 0x75, 0x04, 0x95, 0x01, 0x81, 0x03, 0x75, 0x08,
    0x95, 0x01, 0x81, 0x03, 0xC0
};

/* Input report sizes per layout */
#define XUSB_PAD_REPORT     14
#define XUSB_WHEEL_REPORT   8
#define XUSB_FLIGHT_REPORT  12
#define XUSB_SMALL_REPORT   4
#define XUSB_GUITAR_REPORT  10
#define XUSB_BUTTON_REPORT  4

/* Raw state layout, see XusbDecodeState */
#define XUSB_STATE_BUTTONS  1
#define XUSB_STATE_LT       3
#define XUSB_STATE_RT       4
#define XUSB_STATE_LX       5
#define XUSB_STATE_LY       7
#define XUSB_STATE_RX       9
#define XUSB_STATE_RY       11

/* Raw button bits */
#define XUSB_PAD_UP      0x0001
#define XUSB_PAD_DOWN    0x0002
#define XUSB_PAD_LEFT    0x0004
#define XUSB_PAD_RIGHT   0x0008
#define XUSB_PAD_START   0x0010
#define XUSB_PAD_BACK    0x0020
#define XUSB_PAD_LTHUMB  0x0040
#define XUSB_PAD_RTHUMB  0x0080
#define XUSB_PAD_LB      0x0100
#define XUSB_PAD_RB      0x0200
#define XUSB_PAD_A       0x1000
#define XUSB_PAD_B       0x2000
#define XUSB_PAD_X       0x4000
#define XUSB_PAD_Y       0x8000

/* Trigger travel that counts as a press on an arcade stick */
#define XUSB_ARCADE_TRIGGER  0x80

static
UCHAR
NTAPI
XusbUsageByte(
    _In_ ULONG Value,
    _In_ ULONG Index,
    _In_ UCHAR Default)
{
    UCHAR Byte = (UCHAR)(Value >> (Index * 8));

    return (Byte != 0) ? Byte : Default;
}

static
UCHAR
NTAPI
XusbUsagePage(
    _In_ UCHAR Usage)
{
    if (Usage == XUSB_USAGE_RUDDER || Usage == XUSB_USAGE_THROTTLE)
        return XUSB_PAGE_SIMULATION;

    return XUSB_PAGE_DESKTOP;
}

static
XUSB_HID_KIND
NTAPI
XusbKindFromSubtype(
    _In_ UCHAR Subtype)
{
    switch (Subtype)
    {
        case XUSB_SUBTYPE_WHEEL:
            return XusbHidWheel;

        case XUSB_SUBTYPE_ARCADE:
        case XUSB_SUBTYPE_ARCADE_PAD:
            return XusbHidArcade;

        case XUSB_SUBTYPE_FLIGHT:
            return XusbHidFlight;

        case XUSB_SUBTYPE_DANCE:
        case XUSB_SUBTYPE_DRUMS:
            return XusbHidDance;

        case XUSB_SUBTYPE_GUITAR:
        case XUSB_SUBTYPE_GUITAR_ALT:
        case XUSB_SUBTYPE_GUITAR_BASS:
            return XusbHidGuitar;

        default:
            return XusbHidGamepad;
    }
}

/* idVendor and idProduct are filled in when the PDO is created */
static
VOID
NTAPI
XusbHidInitDescriptor(
    _Inout_ PXUSB_HID Hid)
{
    Hid->DeviceDescriptor.bLength = sizeof(USB_DEVICE_DESCRIPTOR);
    Hid->DeviceDescriptor.bDescriptorType = USB_DEVICE_DESCRIPTOR_TYPE;
    Hid->DeviceDescriptor.bcdUSB = 0x0200;
    Hid->DeviceDescriptor.bDeviceClass = 0x03;
    Hid->DeviceDescriptor.bMaxPacketSize0 = XUSB_HID_PACKET;
    Hid->DeviceDescriptor.iProduct = 1;
    Hid->DeviceDescriptor.bNumConfigurations = 1;
}

/**
 * @brief
 * Allocates the HID object of a pad. Usage overrides come from the bus settings and
 * only apply to objects created after they change.
 */
_Must_inspect_result_
PXUSB_HID
NTAPI
XusbHidCreate(
    _In_ PXUSB_PAD Pad,
    _In_ UCHAR Subtype)
{
    PXUSB_SETTINGS Settings = &Pad->Bus->Settings;
    PXUSB_HID Hid;

    Hid = ExAllocatePoolZero(NonPagedPoolNx, sizeof(*Hid), XUSB_HID_TAG);
    if (Hid == NULL)
        return NULL;

    Hid->References = 1;
    Hid->Bus = Pad->Bus;
    Hid->Pad = Pad;
    Hid->Subtype = Subtype & XUSB_SUBTYPE_MASK;
    Hid->Kind = XusbKindFromSubtype(Hid->Subtype);
    KeInitializeSpinLock(&Hid->Lock);
    InitializeListHead(&Hid->Pending);
    ExInitializeRundownProtection(&Hid->Rundown);

    switch (Hid->Kind)
    {
        case XusbHidGamepad:
            Hid->Usage[XUSB_USE_TRIGGER_A] = XusbUsageByte(Settings->TriggerUsage, 0, 0x32);
            Hid->Usage[XUSB_USE_TRIGGER_B] = XusbUsageByte(Settings->TriggerUsage, 1, 0x32);
            Hid->Usage[XUSB_USE_RIGHT_X] = XusbUsageByte(Settings->StickUsage, 0, 0x33);
            Hid->Usage[XUSB_USE_RIGHT_Y] = XusbUsageByte(Settings->StickUsage, 1, 0x34);
            Hid->Usage[XUSB_USE_LEFT_X] = XusbUsageByte(Settings->StickUsage, 2, 0x30);
            Hid->Usage[XUSB_USE_LEFT_Y] = XusbUsageByte(Settings->StickUsage, 3, 0x31);
            break;

        case XusbHidWheel:
            Hid->Usage[XUSB_USE_WHEEL] = XusbUsageByte(Settings->WheelUsage, 0, 0x05);
            Hid->Usage[XUSB_USE_PEDAL_A] = XusbUsageByte(Settings->PedalUsage, 0, 0x32);
            Hid->Usage[XUSB_USE_PEDAL_B] = XusbUsageByte(Settings->PedalUsage, 1, 0x32);
            break;

        case XusbHidFlight:
            Hid->Usage[0] = XusbUsageByte(Settings->FlightUsage, 0, 0x33);
            Hid->Usage[1] = XusbUsageByte(Settings->FlightUsage, 1, 0x34);
            Hid->Usage[2] = XusbUsageByte(Settings->FlightUsage, 2, 0x32);
            Hid->Usage[3] = XusbUsageByte(Settings->FlightUsage, 3, 0x35);
            break;

        default:
            break;
    }

    XusbHidInitDescriptor(Hid);
    return Hid;
}

/**
 * @brief
 * Allocates the call button HID object of a headset.
 */
_Must_inspect_result_
PXUSB_HID
NTAPI
XusbHidCreateCallButton(
    _In_ PXUSB_AUDIO Audio)
{
    PXUSB_HID Hid;

    Hid = ExAllocatePoolZero(NonPagedPoolNx, sizeof(*Hid), XUSB_HID_TAG);
    if (Hid == NULL)
        return NULL;

    Hid->References = 1;
    Hid->Bus = Audio->Bus;
    Hid->Audio = Audio;
    Hid->Kind = XusbHidCallButton;
    KeInitializeSpinLock(&Hid->Lock);
    InitializeListHead(&Hid->Pending);
    ExInitializeRundownProtection(&Hid->Rundown);

    XusbHidInitDescriptor(Hid);
    return Hid;
}

VOID
NTAPI
XusbHidReference(
    _In_ PXUSB_HID Hid)
{
    InterlockedIncrement(&Hid->References);
}

VOID
NTAPI
XusbHidRelease(
    _In_ PXUSB_HID Hid)
{
    if (InterlockedDecrement(&Hid->References) != 0)
        return;

    if (Hid->WorkItem != NULL)
        IoFreeWorkItem(Hid->WorkItem);

    ExFreePoolWithTag(Hid, XUSB_HID_TAG);
}

BOOLEAN
NTAPI
XusbHidHasPdo(
    _In_ PXUSB_HID Hid)
{
    return (Hid->Device != NULL);
}

/**
 * @brief
 * Copies the report descriptor and patches the configured usages into the copy.
 * Returns the full descriptor size, whatever fit.
 */
static
USHORT
NTAPI
XusbHidReportDescriptor(
    _In_ PXUSB_HID Hid,
    _Out_writes_bytes_opt_(Length) PUCHAR Buffer,
    _In_ USHORT Length)
{
    const UCHAR *Table;
    USHORT Size;
    USHORT Copied;
    BOOLEAN Shared;
    UCHAR First;
    UCHAR Second;

    switch (Hid->Kind)
    {
        case XusbHidGamepad:
            Shared = (Hid->Usage[XUSB_USE_TRIGGER_A] == Hid->Usage[XUSB_USE_TRIGGER_B]);
            Table = Shared ? XusbPadOneTrigger : XusbPadTwoTriggers;
            Size = Shared ? sizeof(XusbPadOneTrigger) : sizeof(XusbPadTwoTriggers);
            break;

        case XusbHidWheel:
            Shared = (Hid->Usage[XUSB_USE_PEDAL_A] == Hid->Usage[XUSB_USE_PEDAL_B]);
            Table = Shared ? XusbWheelOnePedal : XusbWheelTwoPedals;
            Size = Shared ? sizeof(XusbWheelOnePedal) : sizeof(XusbWheelTwoPedals);
            break;

        case XusbHidFlight:
            Table = XusbFlightStick;
            Size = sizeof(XusbFlightStick);
            break;

        case XusbHidGuitar:
            if (Hid->Subtype == XUSB_SUBTYPE_GUITAR_ALT)
            {
                Table = XusbGuitarNoDial;
                Size = sizeof(XusbGuitarNoDial);
            }
            else
            {
                Table = XusbGuitarDial;
                Size = sizeof(XusbGuitarDial);
            }
            break;

        case XusbHidCallButton:
            Table = XusbCallButton;
            Size = sizeof(XusbCallButton);
            break;

        default:
            Table = XusbButtonsOnly;
            Size = sizeof(XusbButtonsOnly);
            break;
    }

    if (Buffer == NULL)
        return Size;

    Copied = min(Length, Size);
    RtlCopyMemory(Buffer, Table, Copied);

    /* Each patch lands only if the copy reaches past it */
    if (Hid->Kind == XusbHidGamepad)
    {
        First = Hid->Usage[XUSB_USE_TRIGGER_A];
        Second = Hid->Usage[XUSB_USE_TRIGGER_B];

        if (Copied > 11)
        {
            Buffer[9] = Hid->Usage[XUSB_USE_LEFT_X];
            Buffer[11] = Hid->Usage[XUSB_USE_LEFT_Y];
        }

        if (Copied > 34)
        {
            Buffer[32] = Hid->Usage[XUSB_USE_RIGHT_X];
            Buffer[34] = Hid->Usage[XUSB_USE_RIGHT_Y];
        }

        if (First == Second)
        {
            if (Copied > 55)
                Buffer[55] = First;
        }
        else
        {
            if (Copied > 55)
            {
                Buffer[53] = XusbUsagePage(Second);
                Buffer[55] = Second;
            }

            if (Copied > 70)
            {
                Buffer[68] = XusbUsagePage(First);
                Buffer[70] = First;
            }
        }
    }
    else if (Hid->Kind == XusbHidWheel)
    {
        First = Hid->Usage[XUSB_USE_PEDAL_A];
        Second = Hid->Usage[XUSB_USE_PEDAL_B];

        /* The application collection usage, not an axis */
        if (Copied > 3)
        {
            Buffer[1] = XusbUsagePage(Hid->Usage[XUSB_USE_WHEEL]);
            Buffer[3] = Hid->Usage[XUSB_USE_WHEEL];
        }

        if (First == Second)
        {
            if (Copied > 30)
                Buffer[30] = First;
        }
        else
        {
            if (Copied > 30)
            {
                Buffer[28] = XusbUsagePage(Second);
                Buffer[30] = Second;
            }

            if (Copied > 45)
            {
                Buffer[43] = XusbUsagePage(First);
                Buffer[45] = First;
            }
        }
    }
    else if (Hid->Kind == XusbHidFlight)
    {
        if (Copied > 68)
        {
            Buffer[66] = Hid->Usage[0];
            Buffer[68] = Hid->Usage[1];
        }

        if (Copied > 9)
        {
            Buffer[7] = XusbUsagePage(Hid->Usage[2]);
            Buffer[9] = Hid->Usage[2];
        }

        if (Copied > 24)
        {
            Buffer[22] = XusbUsagePage(Hid->Usage[3]);
            Buffer[24] = Hid->Usage[3];
        }
    }

    return Size;
}

static
VOID
NTAPI
XusbPutWord(
    _Out_writes_(2) PUCHAR Target,
    _In_ USHORT Value)
{
    Target[0] = (UCHAR)Value;
    Target[1] = (UCHAR)(Value >> 8);
}

static
USHORT
NTAPI
XusbStateWord(
    _In_reads_(XUSB_RAW_STATE_SIZE) const UCHAR *State,
    _In_ ULONG Offset)
{
    return (USHORT)(State[Offset] | (State[Offset + 1] << 8));
}

/* Sticks are centered at 0x8000; Y grows downwards */
static
USHORT
NTAPI
XusbAxisX(
    _In_reads_(XUSB_RAW_STATE_SIZE) const UCHAR *State,
    _In_ ULONG Offset)
{
    return (USHORT)(XusbStateWord(State, Offset) + 0x8000);
}

static
USHORT
NTAPI
XusbAxisY(
    _In_reads_(XUSB_RAW_STATE_SIZE) const UCHAR *State,
    _In_ ULONG Offset)
{
    return (USHORT)(0x7FFF - XusbStateWord(State, Offset));
}

/* Buttons 1 to 8 of every layout but the wheel */
static
UCHAR
NTAPI
XusbFaceButtons(
    _In_ USHORT Buttons)
{
    UCHAR Bits = 0;

    if (Buttons & XUSB_PAD_A)
        Bits |= 0x01;
    if (Buttons & XUSB_PAD_B)
        Bits |= 0x02;
    if (Buttons & XUSB_PAD_X)
        Bits |= 0x04;
    if (Buttons & XUSB_PAD_Y)
        Bits |= 0x08;
    if (Buttons & XUSB_PAD_LB)
        Bits |= 0x10;
    if (Buttons & XUSB_PAD_RB)
        Bits |= 0x20;
    if (Buttons & XUSB_PAD_BACK)
        Bits |= 0x40;
    if (Buttons & XUSB_PAD_START)
        Bits |= 0x80;

    return Bits;
}

static
UCHAR
NTAPI
XusbThumbButtons(
    _In_ USHORT Buttons)
{
    UCHAR Bits = 0;

    if (Buttons & XUSB_PAD_LTHUMB)
        Bits |= 0x01;
    if (Buttons & XUSB_PAD_RTHUMB)
        Bits |= 0x02;

    return Bits;
}

static
UCHAR
NTAPI
XusbHat(
    _In_ USHORT Buttons)
{
    return XusbHatTable[Buttons & (XUSB_PAD_UP | XUSB_PAD_DOWN | XUSB_PAD_LEFT | XUSB_PAD_RIGHT)] & 0x0F;
}

/**
 * @brief
 * Builds the input report of the HID object from a raw state block.
 *
 * @return
 * The report size.
 */
static
ULONG
NTAPI
XusbHidBuildReport(
    _In_ PXUSB_HID Hid,
    _In_reads_(XUSB_RAW_STATE_SIZE) const UCHAR *State,
    _Out_writes_(XUSB_PAD_REPORT) PUCHAR Report)
{
    USHORT Buttons = XusbStateWord(State, XUSB_STATE_BUTTONS);
    UCHAR Left = State[XUSB_STATE_LT];
    UCHAR Right = State[XUSB_STATE_RT];

    RtlZeroMemory(Report, XUSB_PAD_REPORT);

    switch (Hid->Kind)
    {
        case XusbHidGamepad:
            XusbPutWord(&Report[0], XusbAxisX(State, XUSB_STATE_LX));
            XusbPutWord(&Report[2], XusbAxisY(State, XUSB_STATE_LY));
            XusbPutWord(&Report[4], XusbAxisX(State, XUSB_STATE_RX));
            XusbPutWord(&Report[6], XusbAxisY(State, XUSB_STATE_RY));

            /* One shared axis rests at 0x8000; LT pushes it up, RT down */
            if (Hid->Usage[XUSB_USE_TRIGGER_A] == Hid->Usage[XUSB_USE_TRIGGER_B])
            {
                XusbPutWord(&Report[8], (USHORT)((Left << 7) - (Right << 7) + 0x8000));
            }
            else
            {
                Report[8] = Left;
                Report[9] = Right;
            }

            Report[10] = XusbFaceButtons(Buttons);
            Report[11] = (UCHAR)(XusbThumbButtons(Buttons) | (XusbHat(Buttons) << 2));
            return XUSB_PAD_REPORT;

        case XusbHidWheel:
            XusbPutWord(&Report[0], XusbAxisX(State, XUSB_STATE_LX));

            /* The opposite sign of the gamepad: RT pushes the shared axis up */
            if (Hid->Usage[XUSB_USE_PEDAL_A] == Hid->Usage[XUSB_USE_PEDAL_B])
            {
                XusbPutWord(&Report[2], (USHORT)((Right << 7) - (Left << 7) + 0x8000));
            }
            else
            {
                Report[2] = Left;
                Report[3] = Right;
            }

            /* Buttons 7 and 8 are the thumb clicks, BACK and START follow */
            Report[4] = (UCHAR)((XusbFaceButtons(Buttons) & 0x3F) | (XusbThumbButtons(Buttons) << 6));
            Report[5] = (UCHAR)(((Buttons & XUSB_PAD_BACK) ? 0x01 : 0) | ((Buttons & XUSB_PAD_START) ? 0x02 : 0));
            Report[6] = XusbHat(Buttons);
            return XUSB_WHEEL_REPORT;

        case XusbHidFlight:
            Report[0] = Right;
            Report[1] = Left;
            XusbPutWord(&Report[2], XusbAxisX(State, XUSB_STATE_LX));
            XusbPutWord(&Report[4], XusbAxisY(State, XUSB_STATE_LY));
            XusbPutWord(&Report[6], XusbAxisX(State, XUSB_STATE_RX));
            XusbPutWord(&Report[8], XusbAxisY(State, XUSB_STATE_RY));
            Report[10] = XusbFaceButtons(Buttons);
            Report[11] = (UCHAR)(XusbThumbButtons(Buttons) | (XusbHat(Buttons) << 2));
            return XUSB_FLIGHT_REPORT;

        case XusbHidArcade:
            /* Triggers past half travel stand in for buttons 9 and 10 */
            Report[0] = XusbFaceButtons(Buttons);
            Report[1] = (UCHAR)(((Left > XUSB_ARCADE_TRIGGER) ? 0x01 : 0) | ((Right > XUSB_ARCADE_TRIGGER) ? 0x02 : 0));
            Report[2] = XusbHat(Buttons);
            return XUSB_SMALL_REPORT;

        case XusbHidDance:
            Report[0] = XusbFaceButtons(Buttons);
            Report[1] = XusbThumbButtons(Buttons);
            Report[2] = XusbHat(Buttons);
            return XUSB_SMALL_REPORT;

        case XusbHidGuitar:
            /* Right stick Y is the whammy bar and is not inverted */
            XusbPutWord(&Report[0], XusbAxisX(State, XUSB_STATE_RY));
            XusbPutWord(&Report[2], XusbAxisX(State, XUSB_STATE_RX));
            if (Hid->Subtype != XUSB_SUBTYPE_GUITAR_ALT)
                Report[4] = Left;
            Report[6] = XusbFaceButtons(Buttons);
            Report[7] = XusbThumbButtons(Buttons);
            Report[8] = XusbHat(Buttons);
            return XUSB_GUITAR_REPORT;
    }

    return 0;
}

/**
 * @brief
 * Answers an interrupt read. TransferBufferLength always ends up as the report size,
 * even when the buffer was shorter.
 */
static
VOID
NTAPI
XusbHidFillUrb(
    _In_ PXUSB_HID Hid,
    _Inout_ PURB Urb,
    _In_reads_(XUSB_RAW_STATE_SIZE) const UCHAR *State)
{
    struct _URB_BULK_OR_INTERRUPT_TRANSFER *Transfer = &Urb->UrbBulkOrInterruptTransfer;
    UCHAR Report[XUSB_PAD_REPORT];
    ULONG Size;

    Urb->UrbHeader.Status = USBD_STATUS_SUCCESS;

    /* The call button reports one DWORD that is 1 while it is held */
    if (Hid->Kind == XusbHidCallButton)
    {
        RtlZeroMemory(Report, sizeof(Report));
        Report[0] = Hid->Pressed ? 1 : 0;
        Size = XUSB_BUTTON_REPORT;
    }
    else
    {
        Size = XusbHidBuildReport(Hid, State, Report);
    }

    RtlCopyMemory(Transfer->TransferBuffer, Report, min(Size, Transfer->TransferBufferLength));
    Transfer->TransferBufferLength = Size;
}

static
PURB
NTAPI
XusbRequestUrb(
    _In_ WDFREQUEST Request)
{
    PIRP Irp = WdfRequestWdmGetIrp(Request);

    if (Irp == NULL)
        return NULL;

    return (PURB)IoGetCurrentIrpStackLocation(Irp)->Parameters.Others.Argument1;
}

/**
 * @brief
 * Ends an idle wait and answers one pending read with State. Without a pending read
 * the report is lost.
 */
static
VOID
NTAPI
XusbHidCompleteRead(
    _In_ PXUSB_HID Hid,
    _In_reads_(XUSB_RAW_STATE_SIZE) const UCHAR *State)
{
    WDFREQUEST Request;
    PURB Urb;

    if (Hid->IdleQueue != NULL && NT_SUCCESS(WdfIoQueueRetrieveNextRequest(Hid->IdleQueue, &Request)))
        WdfRequestComplete(Request, STATUS_SUCCESS);

    if (Hid->ReadQueue == NULL || !NT_SUCCESS(WdfIoQueueRetrieveNextRequest(Hid->ReadQueue, &Request)))
        return;

    Urb = XusbRequestUrb(Request);
    XusbHidFillUrb(Hid, Urb, State);
    WdfRequestComplete(Request, STATUS_SUCCESS);
}

/**
 * @brief
 * Hands a raw state block to the HID child. While the idle callback runs the
 * report waits on a list and is replayed afterwards.
 */
VOID
NTAPI
XusbHidPost(
    _In_ PXUSB_HID Hid,
    _In_reads_(XUSB_RAW_STATE_SIZE) const UCHAR *State)
{
    PXUSB_HID_REPORT Held;
    KIRQL Irql;

    /* Fails once the PDO is on its way out, so its queues are left alone */
    if (!ExAcquireRundownProtection(&Hid->Rundown))
        return;

    KeAcquireSpinLock(&Hid->Lock, &Irql);
    if (Hid->Idling)
    {
        Held = ExAllocatePoolZero(NonPagedPoolNx, sizeof(*Held), XUSB_REPORT_TAG);
        if (Held != NULL)
        {
            RtlCopyMemory(Held->State, State, sizeof(Held->State));
            InsertTailList(&Hid->Pending, &Held->Link);
        }

        KeReleaseSpinLock(&Hid->Lock, Irql);
    }
    else
    {
        KeReleaseSpinLock(&Hid->Lock, Irql);
        XusbHidCompleteRead(Hid, State);
    }

    ExReleaseRundownProtection(&Hid->Rundown);
}

BOOLEAN
NTAPI
XusbHidButtonPressed(
    _In_ PXUSB_HID Hid)
{
    return Hid->Pressed;
}

/**
 * @brief
 * Records the call button state and sends it to a pending read.
 */
VOID
NTAPI
XusbHidPostButton(
    _In_ PXUSB_HID Hid,
    _In_ BOOLEAN Pressed)
{
    UCHAR Unused[XUSB_RAW_STATE_SIZE] = {0};

    Hid->Pressed = Pressed;
    XusbHidPost(Hid, Unused);
}

/**
 * @brief
 * Runs the idle callback of the HID class driver, then replays what arrived while it
 * ran. Whatever is still left after five rounds is dropped.
 */
static
VOID
NTAPI
XusbHidIdleWorker(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_opt_ PVOID Context)
{
    PXUSB_HID Hid = Context;
    PUSB_IDLE_CALLBACK_INFO Info;
    PXUSB_HID_REPORT Held;
    LIST_ENTRY Batch;
    ULONG Round;
    KIRQL Irql;

    UNREFERENCED_PARAMETER(DeviceObject);

    if (Hid == NULL)
        return;

    Info = Hid->IdleInfo;
    if (Info != NULL && Info->IdleCallback != NULL)
        Info->IdleCallback(Info->IdleContext);

    for (Round = 0; Round < XUSB_IDLE_REPLAY_ROUNDS; Round++)
    {
        KeAcquireSpinLock(&Hid->Lock, &Irql);
        if (IsListEmpty(&Hid->Pending))
        {
            Hid->Idling = FALSE;
            KeReleaseSpinLock(&Hid->Lock, Irql);
            ExReleaseRundownProtection(&Hid->Rundown);
            return;
        }

        /* Take the whole list so new reports can queue up behind it */
        Batch.Flink = Hid->Pending.Flink;
        Batch.Blink = Hid->Pending.Blink;
        Batch.Flink->Blink = &Batch;
        Batch.Blink->Flink = &Batch;
        InitializeListHead(&Hid->Pending);
        KeReleaseSpinLock(&Hid->Lock, Irql);

        while (!IsListEmpty(&Batch))
        {
            Held = CONTAINING_RECORD(RemoveHeadList(&Batch), XUSB_HID_REPORT, Link);
            XusbHidCompleteRead(Hid, Held->State);
            ExFreePoolWithTag(Held, XUSB_REPORT_TAG);
        }
    }

    KeAcquireSpinLock(&Hid->Lock, &Irql);
    Hid->Idling = FALSE;
    while (!IsListEmpty(&Hid->Pending))
    {
        Held = CONTAINING_RECORD(RemoveHeadList(&Hid->Pending), XUSB_HID_REPORT, Link);
        ExFreePoolWithTag(Held, XUSB_REPORT_TAG);
    }
    KeReleaseSpinLock(&Hid->Lock, Irql);

    DPRINT1("xusb22: reports dropped after the idle callback\n");
    ExReleaseRundownProtection(&Hid->Rundown);
}

/**
 * @brief
 * Answers GET_DESCRIPTOR_FROM_DEVICE for the device, configuration and string
 * descriptors of the emulated device. UrbHeader.Status is left as it came.
 */
static
NTSTATUS
NTAPI
XusbHidGetDescriptor(
    _In_ PXUSB_HID Hid,
    _Inout_ PURB Urb)
{
    struct _URB_CONTROL_DESCRIPTOR_REQUEST *Request = &Urb->UrbControlDescriptorRequest;
    PUCHAR Buffer = Request->TransferBuffer;
    USHORT ReportSize;
    ULONG Required;
    ULONG Copied;
    SIZE_T Chars;

    switch (Request->DescriptorType)
    {
        case USB_DEVICE_DESCRIPTOR_TYPE:
            if (Request->TransferBufferLength < sizeof(Hid->DeviceDescriptor))
                return STATUS_INVALID_PARAMETER;

            RtlCopyMemory(Buffer, &Hid->DeviceDescriptor, sizeof(Hid->DeviceDescriptor));
            return STATUS_SUCCESS;

        case USB_CONFIGURATION_DESCRIPTOR_TYPE:
            Copied = min(Request->TransferBufferLength, sizeof(XusbHidConfiguration));
            Request->TransferBufferLength = Copied;
            RtlCopyMemory(Buffer, XusbHidConfiguration, Copied);

            ReportSize = XusbHidReportDescriptor(Hid, NULL, 0);
            if (Copied > XUSB_HID_LENGTH_OFFSET)
                Buffer[XUSB_HID_LENGTH_OFFSET] = (UCHAR)ReportSize;
            if (Copied > XUSB_HID_LENGTH_OFFSET + 1)
                Buffer[XUSB_HID_LENGTH_OFFSET + 1] = (UCHAR)(ReportSize >> 8);
            return STATUS_SUCCESS;

        case USB_STRING_DESCRIPTOR_TYPE:
            if (Request->Index == 0)
            {
                if (Request->LanguageId != 0)
                    return STATUS_INVALID_PARAMETER;

                if (Request->TransferBufferLength >= sizeof(XusbHidLanguages))
                    RtlCopyMemory(Buffer, XusbHidLanguages, sizeof(XusbHidLanguages));
                Request->TransferBufferLength = sizeof(XusbHidLanguages);
                return STATUS_SUCCESS;
            }

            if (Request->Index != 1)
                return STATUS_INVALID_PARAMETER;

            /* The length byte wraps like the original for very long names */
            Chars = 0;
            RtlStringCchLengthW(XusbHidName(Hid), XUSB_NAME_CHARS, &Chars);
            Required = (UCHAR)(Chars * sizeof(WCHAR) + 2);

            if (Request->TransferBufferLength >= Required)
            {
                Buffer[0] = (UCHAR)Required;
                Buffer[1] = USB_STRING_DESCRIPTOR_TYPE;
                RtlCopyMemory(&Buffer[2], Hid->Name, Chars * sizeof(WCHAR));
            }

            Request->TransferBufferLength = Required;
            return STATUS_SUCCESS;

        default:
            return STATUS_INVALID_PARAMETER;
    }
}

/**
 * @brief
 * Answers SELECT_CONFIGURATION with one HID interface and one interrupt IN pipe. A
 * deconfigure request gets the same answer.
 */
static
VOID
NTAPI
XusbHidSelectConfig(
    _Inout_ PURB Urb)
{
    struct _URB_SELECT_CONFIGURATION *Select = &Urb->UrbSelectConfiguration;
    PUSBD_INTERFACE_INFORMATION Interface = &Select->Interface;

    Select->ConfigurationHandle = XUSB_HID_CONFIG_HANDLE;
    Interface->Class = 0x03;
    Interface->SubClass = 0x00;
    Interface->Protocol = 0x00;
    Interface->InterfaceHandle = NULL;
    Interface->NumberOfPipes = 1;
    Interface->Pipes[0].MaximumPacketSize = XUSB_HID_PACKET;
    Interface->Pipes[0].EndpointAddress = XUSB_HID_ENDPOINT;
    Interface->Pipes[0].Interval = XUSB_HID_INTERVAL;
    Interface->Pipes[0].PipeType = UsbdPipeTypeInterrupt;
    Interface->Pipes[0].PipeHandle = XUSB_HID_PIPE_HANDLE;
    Interface->Pipes[0].MaximumTransferSize = XUSB_HID_MAX_TRANSFER;
}

static
VOID
NTAPI
XusbHidDrainQueue(
    _In_opt_ WDFQUEUE Queue,
    _In_ NTSTATUS Status)
{
    WDFREQUEST Request;

    if (Queue == NULL)
        return;

    while (NT_SUCCESS(WdfIoQueueRetrieveNextRequest(Queue, &Request)))
        WdfRequestComplete(Request, Status);
}

/**
 * @brief
 * Parks Request on Queue. Returns STATUS_PENDING once the queue owns it, otherwise
 * the status to complete it with.
 */
static
NTSTATUS
NTAPI
XusbHidPark(
    _In_ WDFQUEUE Queue,
    _In_ WDFREQUEST Request)
{
    NTSTATUS Status;

    Status = WdfRequestForwardToIoQueue(Request, Queue);
    if (Status == STATUS_CANCELLED)
        return STATUS_CANCELLED;

    if (!NT_SUCCESS(Status))
        return STATUS_INSUFFICIENT_RESOURCES;

    return STATUS_PENDING;
}

/**
 * @brief
 * The URB side of the emulated device: just enough for the USB HID miniport to
 * configure it and read reports. Returns STATUS_PENDING if the request was parked.
 */
static
NTSTATUS
NTAPI
XusbHidDispatchUrb(
    _In_ PXUSB_HID Hid,
    _In_ WDFREQUEST Request,
    _Inout_ PURB Urb)
{
    struct _URB_CONTROL_DESCRIPTOR_REQUEST *Descriptor;
    struct _URB_BULK_OR_INTERRUPT_TRANSFER *Transfer;

    switch (Urb->UrbHeader.Function)
    {
        case URB_FUNCTION_SELECT_CONFIGURATION:
            XusbHidSelectConfig(Urb);
            return STATUS_SUCCESS;

        case URB_FUNCTION_ABORT_PIPE:
            XusbHidDrainQueue(Hid->ReadQueue, STATUS_CANCELLED);
            Urb->UrbHeader.Status = USBD_STATUS_SUCCESS;
            return STATUS_SUCCESS;

        case URB_FUNCTION_BULK_OR_INTERRUPT_TRANSFER:
            /* Only a plain buffer works, an MDL alone is refused */
            Transfer = &Urb->UrbBulkOrInterruptTransfer;
            if (Transfer->TransferBuffer == NULL)
            {
                Urb->UrbHeader.Status = USBD_STATUS_INVALID_PARAMETER;
                return (NTSTATUS)USBD_STATUS_INVALID_PARAMETER;
            }

            return XusbHidPark(Hid->ReadQueue, Request);

        case URB_FUNCTION_GET_DESCRIPTOR_FROM_DEVICE:
            return XusbHidGetDescriptor(Hid, Urb);

        case URB_FUNCTION_CLASS_INTERFACE:
            if (Urb->UrbControlVendorClassRequest.Request == XUSB_HID_SET_IDLE)
                return STATUS_SUCCESS;
            return STATUS_INVALID_PARAMETER;

        case URB_FUNCTION_GET_DESCRIPTOR_FROM_INTERFACE:
            /* Type and index are not looked at; it is always the report descriptor */
            Descriptor = &Urb->UrbControlDescriptorRequest;
            if (Descriptor->TransferBuffer == NULL)
                return STATUS_INVALID_PARAMETER;

            Descriptor->TransferBufferLength =
                XusbHidReportDescriptor(Hid,
                                        Descriptor->TransferBuffer,
                                        (USHORT)min(Descriptor->TransferBufferLength, MAXUSHORT));
            return STATUS_SUCCESS;

        default:
            return STATUS_INVALID_PARAMETER;
    }
}

/**
 * @brief
 * Holds the idle notification until the next report and runs the idle callback from
 * a work item.
 */
static
NTSTATUS
NTAPI
XusbHidIdleRequest(
    _In_opt_ PXUSB_HID Hid,
    _In_ WDFREQUEST Request,
    _In_ size_t InputBufferLength)
{
    PIRP Irp;
    KIRQL Irql;

    if (InputBufferLength < XUSB_IDLE_INFO_SIZE)
        return STATUS_BUFFER_TOO_SMALL;

    if (Hid == NULL || Hid->IdleQueue == NULL)
        return STATUS_DEVICE_NOT_READY;

    if (Hid->Idling)
        return STATUS_DEVICE_BUSY;

    Irp = WdfRequestWdmGetIrp(Request);
    Hid->IdleInfo = IoGetCurrentIrpStackLocation(Irp)->Parameters.DeviceIoControl.Type3InputBuffer;

    /* Released by the work item */
    if (!ExAcquireRundownProtection(&Hid->Rundown))
        return STATUS_CANCELLED;

    KeAcquireSpinLock(&Hid->Lock, &Irql);
    Hid->Idling = TRUE;
    KeReleaseSpinLock(&Hid->Lock, Irql);

    IoQueueWorkItem(Hid->WorkItem, XusbHidIdleWorker, DelayedWorkQueue, Hid);

    return XusbHidPark(Hid->IdleQueue, Request);
}

static
PXUSB_HID
NTAPI
XusbHidFromQueue(
    _In_ WDFQUEUE Queue)
{
    WDFDEVICE Device = WdfIoQueueGetDevice(Queue);

    if (Device == NULL)
        return NULL;

    return XusbHidPdoGet(Device)->Hid;
}

static
VOID
NTAPI
XusbHidEvtIoInternal(
    _In_ WDFQUEUE Queue,
    _In_ WDFREQUEST Request,
    _In_ size_t OutputBufferLength,
    _In_ size_t InputBufferLength,
    _In_ ULONG IoControlCode)
{
    PXUSB_HID Hid;
    NTSTATUS Status;
    PURB Urb;

    UNREFERENCED_PARAMETER(OutputBufferLength);

    switch (IoControlCode)
    {
        case IOCTL_INTERNAL_USB_SUBMIT_URB:
            Hid = XusbHidFromQueue(Queue);
            Urb = XusbRequestUrb(Request);
            if (Hid == NULL || Urb == NULL)
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }

            Status = XusbHidDispatchUrb(Hid, Request, Urb);
            if (Status == STATUS_PENDING)
                return;
            break;

        case IOCTL_INTERNAL_USB_GET_PORT_STATUS:
            /* The status word is never written, so no port reset is ever tried */
            WdfRequestCompleteWithInformation(Request, STATUS_INVALID_PARAMETER, XUSB_PORT_STATUS_INFO);
            return;

        case IOCTL_INTERNAL_USB_SUBMIT_IDLE_NOTIFICATION:
            Hid = XusbHidFromQueue(Queue);
            Status = XusbHidIdleRequest(Hid, Request, InputBufferLength);
            if (Status == STATUS_PENDING)
                return;
            break;

        default:
            Status = STATUS_INVALID_PARAMETER;
            break;
    }

    WdfRequestComplete(Request, Status);
}

static
VOID
NTAPI
XusbHidEvtIoInvalid(
    _In_ WDFQUEUE Queue,
    _In_ WDFREQUEST Request)
{
    UNREFERENCED_PARAMETER(Queue);
    WdfRequestComplete(Request, STATUS_INVALID_PARAMETER);
}

static
VOID
NTAPI
XusbHidEvtIoRead(
    _In_ WDFQUEUE Queue,
    _In_ WDFREQUEST Request,
    _In_ size_t Length)
{
    UNREFERENCED_PARAMETER(Length);
    XusbHidEvtIoInvalid(Queue, Request);
}

static
VOID
NTAPI
XusbHidEvtIoWrite(
    _In_ WDFQUEUE Queue,
    _In_ WDFREQUEST Request,
    _In_ size_t Length)
{
    UNREFERENCED_PARAMETER(Length);
    XusbHidEvtIoInvalid(Queue, Request);
}

static
VOID
NTAPI
XusbHidEvtIoDeviceControl(
    _In_ WDFQUEUE Queue,
    _In_ WDFREQUEST Request,
    _In_ size_t OutputBufferLength,
    _In_ size_t InputBufferLength,
    _In_ ULONG IoControlCode)
{
    UNREFERENCED_PARAMETER(OutputBufferLength);
    UNREFERENCED_PARAMETER(InputBufferLength);
    UNREFERENCED_PARAMETER(IoControlCode);
    XusbHidEvtIoInvalid(Queue, Request);
}

static
VOID
NTAPI
XusbHidRunDown(
    _In_ PXUSB_HID Hid)
{
    if (Hid->RundownDone)
        return;

    ExWaitForRundownProtectionRelease(&Hid->Rundown);
    Hid->RundownDone = TRUE;
}

/**
 * @brief
 * The PDO is going away: wait for the idle worker and report posts, then fail what
 * is still parked.
 */
static
VOID
NTAPI
XusbHidEvtFlush(
    _In_ WDFDEVICE Device)
{
    PXUSB_HID Hid = XusbHidPdoGet(Device)->Hid;

    if (Hid == NULL)
        return;

    XusbHidRunDown(Hid);
    XusbHidDrainQueue(Hid->ReadQueue, STATUS_DEVICE_NOT_CONNECTED);
    XusbHidDrainQueue(Hid->IdleQueue, STATUS_DEVICE_NOT_CONNECTED);
}

static
VOID
NTAPI
XusbHidEvtPdoCleanup(
    _In_ WDFOBJECT Object)
{
    PXUSB_HID_PDO Context = XusbHidPdoGet((WDFDEVICE)Object);
    PXUSB_HID Hid = Context->Hid;

    if (Hid == NULL)
        return;

    XusbHidRunDown(Hid);

    Hid->ReadQueue = NULL;
    Hid->IdleQueue = NULL;
    Hid->Device = NULL;
    Context->Hid = NULL;

    XusbHidRelease(Hid);
}

/**
 * @brief
 * Name based (version 5) GUID of Blob in Namespace, as in RFC 4122.
 */
VOID
NTAPI
XusbNameGuid(
    _In_ const GUID *Namespace,
    _In_reads_bytes_(Length) const UCHAR *Blob,
    _In_ ULONG Length,
    _Out_ GUID *Result)
{
    UCHAR Name[sizeof(GUID)];
    ULONG Digest[5];
    PUCHAR Hash = (PUCHAR)Digest;
    SHA_CTX Sha;

    /* The namespace goes in with its first three fields big endian */
    Name[0] = (UCHAR)(Namespace->Data1 >> 24);
    Name[1] = (UCHAR)(Namespace->Data1 >> 16);
    Name[2] = (UCHAR)(Namespace->Data1 >> 8);
    Name[3] = (UCHAR)Namespace->Data1;
    Name[4] = (UCHAR)(Namespace->Data2 >> 8);
    Name[5] = (UCHAR)Namespace->Data2;
    Name[6] = (UCHAR)(Namespace->Data3 >> 8);
    Name[7] = (UCHAR)Namespace->Data3;
    RtlCopyMemory(&Name[8], Namespace->Data4, sizeof(Namespace->Data4));

    A_SHAInit(&Sha);
    A_SHAUpdate(&Sha, Name, sizeof(Name));
    A_SHAUpdate(&Sha, Blob, Length);
    A_SHAFinal(&Sha, Digest);

    Result->Data1 = ((ULONG)Hash[0] << 24) | ((ULONG)Hash[1] << 16) | ((ULONG)Hash[2] << 8) | Hash[3];
    Result->Data2 = (USHORT)((Hash[4] << 8) | Hash[5]);
    Result->Data3 = (USHORT)((Hash[6] << 8) | Hash[7]);
    RtlCopyMemory(Result->Data4, &Hash[8], sizeof(Result->Data4));

    Result->Data3 = (USHORT)((Result->Data3 & 0x0FFF) | 0x5000);
    Result->Data4[0] = (UCHAR)((Result->Data4[0] & 0x3F) | 0x80);
}

static
PCWSTR
NTAPI
XusbDesignation(
    _In_ PXUSB_HID Hid)
{
    switch (Hid->Kind)
    {
        case XusbHidWheel:
            return L"Wheel";

        case XusbHidFlight:
            return L"Flight Stick";

        case XusbHidGuitar:
            return L"Guitar";

        case XusbHidArcade:
            return (Hid->Subtype == XUSB_SUBTYPE_ARCADE_PAD) ? L"Arcade Pad" : L"Arcade Stick";

        case XusbHidDance:
            return (Hid->Subtype == XUSB_SUBTYPE_DRUMS) ? L"Drum Kit" : L"Dance Pad";

        case XusbHidCallButton:
            return L"LiveButton";

        default:
            return L"Controller";
    }
}

/**
 * @brief
 * The bus product string, unless it is missing or the plain "Controller" of the
 * retail wired pad.
 */
PCWSTR
NTAPI
XusbBaseName(
    _In_ PXUSB_BUS Bus)
{
    if (Bus->ProductName == NULL || wcscmp(Bus->ProductName, L"Controller") == 0)
        return L"XBOX 360 For Windows";

    return Bus->ProductName;
}

static
PCWSTR
NTAPI
XusbHidName(
    _In_ PXUSB_HID Hid)
{
    NTSTATUS Status;

    if (Hid->Name[0] != UNICODE_NULL)
        return Hid->Name;

    Status = RtlStringCchPrintfW(Hid->Name,
                                 XUSB_NAME_CHARS,
                                 L"%s (%s)",
                                 XusbDesignation(Hid),
                                 XusbBaseName(Hid->Bus));
    if (NT_ERROR(Status))
        RtlZeroMemory(Hid->Name, sizeof(Hid->Name));

    return Hid->Name;
}

/**
 * @brief
 * Container ID text: braces, lower case hex.
 */
NTSTATUS
NTAPI
XusbFormatGuid(
    _In_ const GUID *Guid,
    _Out_writes_(Chars) PWSTR Text,
    _In_ SIZE_T Chars)
{
    return RtlStringCchPrintfW(Text, Chars,
                               L"{%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}",
                               Guid->Data1, Guid->Data2, Guid->Data3,
                               Guid->Data4[0], Guid->Data4[1], Guid->Data4[2],
                               Guid->Data4[3], Guid->Data4[4], Guid->Data4[5],
                               Guid->Data4[6], Guid->Data4[7]);
}

static
NTSTATUS
NTAPI
XusbAddHardwareId(
    _In_ PWDFDEVICE_INIT ChildInit,
    _In_ PCWSTR Text)
{
    UNICODE_STRING Id;

    RtlInitUnicodeString(&Id, Text);
    return WdfPdoInitAddHardwareID(ChildInit, &Id);
}

/**
 * @brief
 * The XUSB\ hardware IDs and container ID of a wireless pad. The second ID is cut
 * short by its buffer exactly like the original, so it ends in "\PI".
 */
static
NTSTATUS
NTAPI
XusbWirelessIds(
    _In_ PXUSB_HID Hid,
    _In_ PWDFDEVICE_INIT ChildInit)
{
    PXUSB_PAD Pad = Hid->Pad;
    WCHAR Full[64];
    WCHAR Short[32];
    WCHAR Sub[32];
    WCHAR Type[16];
    UCHAR Blob[12];
    GUID Container;
    WCHAR ContainerText[48];
    UNICODE_STRING Text;
    ULONG Serial;
    NTSTATUS Status;

    Serial = Pad->IdValid ? Pad->DeviceId : 0;

    Blob[0] = Pad->Slot;
    Blob[1] = Pad->Link;
    Blob[2] = Pad->Subtype;
    Blob[3] = (UCHAR)Pad->VendorId;
    Blob[4] = (UCHAR)(Pad->VendorId >> 8);
    Blob[5] = (UCHAR)Pad->ProductId;
    Blob[6] = (UCHAR)(Pad->ProductId >> 8);
    Blob[7] = (UCHAR)Pad->Version;
    Blob[8] = (UCHAR)Serial;
    Blob[9] = (UCHAR)(Serial >> 8);
    Blob[10] = (UCHAR)(Serial >> 16);
    Blob[11] = (UCHAR)(Serial >> 24);

    XusbNameGuid(&XusbContainerNamespace, Blob, sizeof(Blob), &Container);

    if (Pad->ProductId != 0)
    {
        Status = RtlStringCchPrintfW(Full, RTL_NUMBER_OF(Full),
                                     L"XUSB\\TYPE_%02X\\SUB_%02X\\VEN_%04X\\PID_%04X\\REV_00%02X",
                                     Pad->Link, Pad->Subtype, Pad->VendorId, Pad->ProductId, Blob[7]);
    }
    else
    {
        Status = RtlStringCchPrintfW(Full, RTL_NUMBER_OF(Full),
                                     L"XUSB\\TYPE_%02X\\SUB_%02X\\VEN_%04X\\REV_00%02X",
                                     Pad->Link, Pad->Subtype, Pad->VendorId, Blob[7]);
    }
    if (NT_ERROR(Status))
        return Status;

    /* A truncation warning is not an error here */
    if (Pad->ProductId != 0)
    {
        Status = RtlStringCchPrintfW(Short, RTL_NUMBER_OF(Short),
                                     L"XUSB\\TYPE_%02X\\SUB_%02X\\VEN_%04X\\PID_%04X",
                                     Pad->Link, Pad->Subtype, Pad->VendorId, Pad->ProductId);
    }
    else
    {
        Status = RtlStringCchPrintfW(Short, RTL_NUMBER_OF(Short),
                                     L"XUSB\\TYPE_%02X\\SUB_%02X\\VEN_%04X",
                                     Pad->Link, Pad->Subtype, Pad->VendorId);
    }
    if (NT_ERROR(Status))
        return Status;

    Status = RtlStringCchPrintfW(Sub, RTL_NUMBER_OF(Sub), L"XUSB\\TYPE_%02X\\SUB_%02X", Pad->Link, Pad->Subtype);
    if (NT_ERROR(Status))
        return Status;

    Status = RtlStringCchPrintfW(Type, RTL_NUMBER_OF(Type), L"XUSB\\TYPE_%02X", Pad->Link);
    if (NT_ERROR(Status))
        return Status;

    Status = XusbAddHardwareId(ChildInit, Full);
    if (NT_ERROR(Status))
        return Status;

    Status = XusbAddHardwareId(ChildInit, Short);
    if (NT_ERROR(Status))
        return Status;

    Status = XusbAddHardwareId(ChildInit, Sub);
    if (NT_ERROR(Status))
        return Status;

    Status = XusbAddHardwareId(ChildInit, Type);
    if (NT_ERROR(Status))
        return Status;

    Status = XusbAddHardwareId(ChildInit, L"XUSB");
    if (NT_ERROR(Status))
        return Status;

    Status = XusbFormatGuid(&Container, ContainerText, RTL_NUMBER_OF(ContainerText));
    if (NT_ERROR(Status))
        return STATUS_INTERNAL_ERROR;

    RtlInitUnicodeString(&Text, ContainerText);
    return WdfPdoInitAssignContainerID(ChildInit, &Text);
}

/**
 * @brief
 * The XUSB\Audio hardware IDs and container ID of a call button, shared with the
 * headset's audio child.
 */
static
NTSTATUS
NTAPI
XusbCallButtonIds(
    _In_ PXUSB_HID Hid,
    _In_ PWDFDEVICE_INIT ChildInit)
{
    WCHAR Type[32];
    WCHAR ContainerText[48];
    UNICODE_STRING Text;
    GUID Container;
    NTSTATUS Status;

    Status = XusbAudioContainer(Hid->Audio, &Container);
    if (NT_ERROR(Status))
        return Status;

    Status = RtlStringCchPrintfW(Type, RTL_NUMBER_OF(Type), L"XUSB\\Audio\\Type_%02X", Hid->Audio->Type);
    if (NT_ERROR(Status))
        return Status;

    Status = XusbAddHardwareId(ChildInit, Type);
    if (NT_ERROR(Status))
        return Status;

    Status = XusbAddHardwareId(ChildInit, L"XUSB\\Audio");
    if (NT_ERROR(Status))
        return Status;

    Status = XusbAddHardwareId(ChildInit, L"XUSB");
    if (NT_ERROR(Status))
        return Status;

    Status = XusbFormatGuid(&Container, ContainerText, RTL_NUMBER_OF(ContainerText));
    if (NT_ERROR(Status))
        return STATUS_INTERNAL_ERROR;

    RtlInitUnicodeString(&Text, ContainerText);
    return WdfPdoInitAssignContainerID(ChildInit, &Text);
}

/**
 * @brief
 * Vendor and product ID of the child: the pad's own, the parent device's for a wired
 * pad, then a registry override or a fixed Microsoft ID for wireless pads.
 */
static
VOID
NTAPI
XusbHidIds(
    _In_ PXUSB_HID Hid,
    _Out_ PUSHORT VendorId,
    _Out_ PUSHORT ProductId)
{
    PXUSB_PAD Pad = Hid->Pad;
    PXUSB_BUS Bus = Hid->Bus;
    ULONG Override = 0;

    /* The call button takes its IDs from the registry, the device's own by default */
    if (Pad == NULL)
    {
        *VendorId = (USHORT)(Bus->Settings.LiveCallButtonVidPid >> 16);
        *ProductId = (USHORT)Bus->Settings.LiveCallButtonVidPid;
        return;
    }

    if (Pad->Wireless && Hid->Subtype < XUSB_VIDPID_ENTRIES)
        Override = Bus->Settings.WirelessVidPids[Hid->Subtype];

    if (Pad->VendorId != 0)
        *VendorId = Pad->VendorId;
    else if (!Pad->Wireless)
        *VendorId = Bus->Descriptor.idVendor;
    else if (Override != 0)
        *VendorId = (USHORT)(Override >> 16);
    else if (Hid->Subtype == XUSB_SUBTYPE_GAMEPAD || Hid->Subtype == XUSB_SUBTYPE_WHEEL)
        *VendorId = XUSB_MICROSOFT_VID;
    else
        *VendorId = Bus->Descriptor.idVendor;

    if (Pad->ProductId != 0)
        *ProductId = Pad->ProductId;
    else if (!Pad->Wireless)
        *ProductId = Bus->Descriptor.idProduct;
    else if (Override != 0)
        *ProductId = (USHORT)Override;
    else if (Hid->Subtype == XUSB_SUBTYPE_GAMEPAD)
        *ProductId = XUSB_WIRELESS_PAD_PID;
    else if (Hid->Subtype == XUSB_SUBTYPE_WHEEL)
        *ProductId = XUSB_WIRELESS_WHEEL_PID;
    else
        *ProductId = Bus->Descriptor.idProduct;
}

static
NTSTATUS
NTAPI
XusbHidCreateQueues(
    _In_ PXUSB_HID Hid,
    _In_ WDFDEVICE Device)
{
    WDF_IO_QUEUE_CONFIG Config;
    NTSTATUS Status;

    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&Config, WdfIoQueueDispatchParallel);
    Config.EvtIoRead = XusbHidEvtIoRead;
    Config.EvtIoWrite = XusbHidEvtIoWrite;
    Config.EvtIoDeviceControl = XusbHidEvtIoDeviceControl;
    Config.EvtIoInternalDeviceControl = XusbHidEvtIoInternal;

    Status = WdfIoQueueCreate(Device, &Config, WDF_NO_OBJECT_ATTRIBUTES, WDF_NO_HANDLE);
    if (NT_ERROR(Status))
        return Status;

    /* Idle waits are held through power changes */
    WDF_IO_QUEUE_CONFIG_INIT(&Config, WdfIoQueueDispatchManual);
    Config.PowerManaged = WdfFalse;
    if (NT_ERROR(WdfIoQueueCreate(Device, &Config, WDF_NO_OBJECT_ATTRIBUTES, &Hid->IdleQueue)))
        return STATUS_INTERNAL_ERROR;

    if (Hid->WorkItem != NULL)
        IoFreeWorkItem(Hid->WorkItem);

    Hid->WorkItem = IoAllocateWorkItem(WdfDeviceWdmGetDeviceObject(Device));
    if (Hid->WorkItem == NULL)
        return STATUS_INTERNAL_ERROR;

    WDF_IO_QUEUE_CONFIG_INIT(&Config, WdfIoQueueDispatchManual);
    if (NT_ERROR(WdfIoQueueCreate(Device, &Config, WDF_NO_OBJECT_ATTRIBUTES, &Hid->ReadQueue)))
        return STATUS_INTERNAL_ERROR;

    return STATUS_SUCCESS;
}

/**
 * @brief
 * Builds the HID PDO of a pad: IDs, text, queues. The USB HID miniport binds to it
 * through the USB\Class_03 compatible IDs.
 */
static
NTSTATUS
NTAPI
XusbHidCreatePdo(
    _In_ PXUSB_HID Hid,
    _Inout_ PWDFDEVICE_INIT ChildInit)
{
    PXUSB_PAD Pad = Hid->Pad;
    PCWSTR Tag = (Pad != NULL) ? L"IG" : L"IC";
    UCHAR Slot = (Pad != NULL) ? Pad->Slot : Hid->Audio->Slot;
    WDF_PNPPOWER_EVENT_CALLBACKS PnpPower;
    WDF_OBJECT_ATTRIBUTES Attributes;
    UNICODE_STRING Text;
    UNICODE_STRING Location;
    WCHAR Id[32];
    WCHAR Instance[8];
    WCHAR Where[32];
    USHORT VendorId;
    USHORT ProductId;
    WDFDEVICE Device;
    NTSTATUS Status;

    XusbHidIds(Hid, &VendorId, &ProductId);
    Hid->DeviceDescriptor.idVendor = VendorId;
    Hid->DeviceDescriptor.idProduct = ProductId;

    WdfDeviceInitSetDeviceType(ChildInit, FILE_DEVICE_UNKNOWN);
    WdfDeviceInitSetCharacteristics(ChildInit, FILE_AUTOGENERATED_DEVICE_NAME | FILE_DEVICE_SECURE_OPEN, FALSE);
    WdfDeviceInitSetExclusive(ChildInit, FALSE);

    Status = RtlStringCchPrintfW(Id, RTL_NUMBER_OF(Id), L"USB\\VID_%04X&PID_%04X&%s_%02X",
                                 VendorId, ProductId, Tag, Slot);
    if (NT_ERROR(Status))
        return STATUS_INTERNAL_ERROR;

    RtlInitUnicodeString(&Text, Id);
    WdfPdoInitAssignDeviceID(ChildInit, &Text);

    Status = WdfPdoInitAddHardwareID(ChildInit, &Text);
    if (NT_ERROR(Status))
        return Status;

    if (Pad == NULL)
        Status = XusbCallButtonIds(Hid, ChildInit);
    else if (Pad->Wireless)
        Status = XusbWirelessIds(Hid, ChildInit);
    else
        Status = STATUS_SUCCESS;

    if (NT_ERROR(Status))
        return Status;

    /* The HID class match; a failure here is not fatal */
    RtlInitUnicodeString(&Text, L"USB\\Class_03&Subclass_00&Prot_00");
    if (!NT_ERROR(WdfPdoInitAddCompatibleID(ChildInit, &Text)))
    {
        RtlInitUnicodeString(&Text, L"USB\\Class_03&Subclass_00");
        if (!NT_ERROR(WdfPdoInitAddCompatibleID(ChildInit, &Text)))
        {
            RtlInitUnicodeString(&Text, L"USB\\Class_03");
            WdfPdoInitAddCompatibleID(ChildInit, &Text);
        }
    }

    RtlStringCchPrintfW(Instance, RTL_NUMBER_OF(Instance), L"%02X", Slot);
    RtlInitUnicodeString(&Text, Instance);
    Status = WdfPdoInitAssignInstanceID(ChildInit, &Text);
    if (NT_ERROR(Status))
        return Status;

    Status = RtlStringCchPrintfW(Where, RTL_NUMBER_OF(Where), L"XBOX_360_DEVICE_%02X:%02X",
                                 XusbBusIndex(Hid->Bus), Slot);
    if (NT_ERROR(Status))
        return STATUS_INTERNAL_ERROR;

    RtlInitUnicodeString(&Location, Where);
    RtlInitUnicodeString(&Text, XusbHidName(Hid));
    Status = WdfPdoInitAddDeviceText(ChildInit, &Text, &Location, 0x409);
    if (NT_ERROR(Status))
        return Status;

    WdfPdoInitSetDefaultLocale(ChildInit, 0x409);

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&PnpPower);
    PnpPower.EvtDeviceSelfManagedIoFlush = XusbHidEvtFlush;
    WdfDeviceInitSetPnpPowerEventCallbacks(ChildInit, &PnpPower);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, XUSB_HID_PDO);
    Attributes.EvtCleanupCallback = XusbHidEvtPdoCleanup;

    Status = WdfDeviceCreate(&ChildInit, &Attributes, &Device);
    if (NT_ERROR(Status))
        return Status;

    /* A PDO made for this object before has already run it down */
    if (Hid->RundownDone)
    {
        ExReInitializeRundownProtection(&Hid->Rundown);
        Hid->RundownDone = FALSE;
    }

    XusbHidReference(Hid);
    XusbHidPdoGet(Device)->Hid = Hid;

    Status = XusbHidCreateQueues(Hid, Device);
    if (NT_ERROR(Status))
        return Status;

    Hid->Device = Device;
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Child list callback: builds the PDO the identification description names.
 */
NTSTATUS
NTAPI
XusbEvtChildCreate(
    _In_ WDFCHILDLIST ChildList,
    _In_ PWDF_CHILD_IDENTIFICATION_DESCRIPTION_HEADER IdentificationDescription,
    _In_ PWDFDEVICE_INIT ChildInit)
{
    PXUSB_CHILD_ID ChildId;
    PXUSB_PAD Pad;
    PXUSB_HID Hid;
    NTSTATUS Status;
    KIRQL Irql;

    UNREFERENCED_PARAMETER(ChildList);

    PAGED_CODE();

    if (IdentificationDescription == NULL)
        return STATUS_INVALID_PARAMETER;

    ChildId = CONTAINING_RECORD(IdentificationDescription, XUSB_CHILD_ID, Header);
    if (ChildId->Owner == NULL)
        return STATUS_INTERNAL_ERROR;

    switch (ChildId->Kind)
    {
        case XUSB_CHILD_GAME_HID:
            Pad = ChildId->Owner;
            KeAcquireSpinLock(&Pad->Lock, &Irql);
            Hid = Pad->Hid;
            if (Hid != NULL)
                XusbHidReference(Hid);
            KeReleaseSpinLock(&Pad->Lock, Irql);
            break;

        case XUSB_CHILD_AUDIO:
            return XusbAudioCreatePdo(ChildId->Owner, ChildInit);

        case XUSB_CHILD_CALL_BUTTON:
            Hid = ((PXUSB_AUDIO)ChildId->Owner)->CallButton;
            if (Hid != NULL)
                XusbHidReference(Hid);
            break;

        default:
            return STATUS_INTERNAL_ERROR;
    }

    if (Hid == NULL)
        return STATUS_INTERNAL_ERROR;

    Status = XusbHidCreatePdo(Hid, ChildInit);
    XusbHidRelease(Hid);
    return Status;
}

/**
 * @brief
 * The framework dropped its copy of a description; a pad may announce its child again.
 */
VOID
NTAPI
XusbEvtChildIdCleanup(
    _In_ WDFCHILDLIST ChildList,
    _Inout_ PWDF_CHILD_IDENTIFICATION_DESCRIPTION_HEADER IdentificationDescription)
{
    PXUSB_CHILD_ID ChildId;

    UNREFERENCED_PARAMETER(ChildList);

    if (IdentificationDescription == NULL)
        return;

    ChildId = CONTAINING_RECORD(IdentificationDescription, XUSB_CHILD_ID, Header);
    if (ChildId->Kind == XUSB_CHILD_GAME_HID && ChildId->Owner != NULL)
        ((PXUSB_PAD)ChildId->Owner)->HidIndicated = FALSE;
}
