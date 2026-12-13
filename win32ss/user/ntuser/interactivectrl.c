/*
 * PROJECT:     ReactOS Win32k subsystem
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Interactive controls (radial controllers such as the Surface Dial)
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/*
 * A radial controller is a HID System Multi-Axis Controller collection with a dial
 * and a button. Its input becomes messages 744 to 757 for the window that took
 * focus of it, or wheel input while nobody has, and it can play haptic waveforms.
 */

#include <win32k.h>
DBG_DEFAULT_CHANNEL(UserInput);

#define ICTL_TAG                        'ltcI'

#define ICTL_PAGE_GENERIC               0x01
#define ICTL_PAGE_BUTTON                0x09
#define ICTL_PAGE_ORDINAL               0x0A
#define ICTL_PAGE_DIGITIZER             0x0D
#define ICTL_PAGE_HAPTICS               0x0E

#define ICTL_USAGE_MULTI_AXIS           0x0E
#define ICTL_USAGE_X                    0x30
#define ICTL_USAGE_Y                    0x31
#define ICTL_USAGE_RZ                   0x35
#define ICTL_USAGE_SLIDER               0x36
#define ICTL_USAGE_DIAL                 0x37
#define ICTL_USAGE_WHEEL                0x38
#define ICTL_USAGE_HAT                  0x39
#define ICTL_USAGE_RES_MULTIPLIER       0x48
#define ICTL_USAGE_TOUCH                0x33
#define ICTL_USAGE_WIDTH                0x48
#define ICTL_USAGE_HEIGHT               0x49
#define ICTL_USAGE_TOUCH_SCREEN         0x04
#define ICTL_USAGE_WAVEFORM_LIST        0x10
#define ICTL_USAGE_DURATION_LIST        0x11
#define ICTL_USAGE_AUTO_TRIGGER         0x20
#define ICTL_USAGE_MANUAL_TRIGGER       0x21
#define ICTL_USAGE_INTENSITY            0x23
#define ICTL_USAGE_REPEAT_COUNT         0x24
#define ICTL_USAGE_RETRIGGER_PERIOD     0x25

/* Haptic waveforms */
#define ICTL_ORDINAL_NULL               2
#define ICTL_ORDINAL_CLICK              3
#define ICTL_ORDINAL_BUZZ               5
#define ICTL_WAVEFORM_CLICK             0x1003
#define ICTL_WAVEFORM_BUZZ              0x1004

/* HID unit codes */
#define ICTL_UNIT_CENTIMETER            0x11
#define ICTL_UNIT_RADIAN                0x12
#define ICTL_UNIT_INCH                  0x13
#define ICTL_UNIT_DEGREE                0x14

#define ICTL_MAX_DEVICES                5
#define ICTL_MAX_PRESSED                5
#define ICTL_ACCESS_LAST                761
#define ICTL_SAMPLE_LIFETIME            5000
#define ICTL_DIGITIZER_RETRY            100
#define ICTL_DEFAULT_SIZE               5800

/* Messages, one bit each from the first */
#define ICTL_MESSAGE_FIRST              744
#define ICTL_MESSAGE_COUNT              17
#define ICTL_EVENT_ENGAGED              0x0001
#define ICTL_EVENT_DISENGAGED           0x0002
#define ICTL_EVENT_FOCUS_GAINED         0x0008
#define ICTL_EVENT_FOCUS_LOST           0x0010
#define ICTL_EVENT_ALT_UP               0x0020
#define ICTL_EVENT_ALT_DOWN             0x0040
#define ICTL_EVENT_ROTATED              0x0080
#define ICTL_EVENT_BUTTON_UP            0x0100
#define ICTL_EVENT_BUTTON_DOWN          0x0200
#define ICTL_EVENT_CONTACT_DOWN         0x0400
#define ICTL_EVENT_CONTACT_UP           0x0800
#define ICTL_EVENT_CONTACT_MOVED        0x1000
#define ICTL_EVENT_HELD                 0x2000

/* State bits of a sample */
#define ICTL_STATE_ENGAGED              0x01
#define ICTL_STATE_CONTACT              0x02
#define ICTL_STATE_BUTTON               0x04
#define ICTL_STATE_ALT_BUTTON           0x80

/* How the focus window wants the dial */
#define ICTL_PROMOTE_NONE               0
#define ICTL_PROMOTE_SCROLL             1
#define ICTL_PROMOTE_ZOOM               2

/* Ballistics level used for zooming */
#define ICTL_ZOOM_LEVEL                 3

/* How a process wants to be zoomed, see NtUserSetProcessInteractionFlags */
#define ICTL_ZOOM_DEFAULT               0
#define ICTL_ZOOM_WHEEL                 2
#define ICTL_MODIFIER_CONTROL           0x01
#define ICTL_MODIFIER_MENU              0x02
#define ICTL_MODIFIER_SHIFT             0x04

/* Which side of the dial the hand rests on */
#define ICTL_HAND_LEFT                  0
#define ICTL_HAND_RIGHT                 1

typedef enum _ICTL_KIND
{
    IctlKindNone,
    IctlKindPosition,
    IctlKindSlider,
    IctlKindDial,
    IctlKindWheel,
    IctlKindButton,
    IctlKindHat,
    IctlKindTouch,
    IctlKindSize,
    IctlKindMax
} ICTL_KIND;

/** @brief What GetInteractiveControlInfo returns, 28 bytes. */
typedef struct _ICTL_SAMPLE_DATA
{
    ULONG Reserved;
    POINT Screen;
    POINT Physical;
    ULONG State;
    LONG Rotation;
} ICTL_SAMPLE_DATA, *PICTL_SAMPLE_DATA;

/** @brief What GetInteractiveControlDeviceInfo returns, 40 bytes. */
typedef struct _ICTL_DEVICE_DATA
{
    ULONG DeviceId;
    RECT Bounds;
    ULONG Buttons;
    ULONG Dials;
    ULONG Reserved;
    ULONG HapticsCaps;
    ULONG Waveforms;
} ICTL_DEVICE_DATA, *PICTL_DEVICE_DATA;

/** @brief A haptics request, 16 bytes. */
typedef struct _ICTL_FEEDBACK
{
    USHORT Ordinal;
    USHORT Reserved;
    LONG Intensity;
    LONG Repeat;
    LONG PauseMs;
} ICTL_FEEDBACK, *PICTL_FEEDBACK;

/** @brief One waveform the device plays, 8 bytes. */
typedef struct _ICTL_WAVEFORM
{
    USHORT Ordinal;
    USHORT Waveform;
    ULONG Duration;
} ICTL_WAVEFORM, *PICTL_WAVEFORM;

C_ASSERT(sizeof(ICTL_SAMPLE_DATA) == 28);
C_ASSERT(sizeof(ICTL_DEVICE_DATA) == 40);
C_ASSERT(sizeof(ICTL_FEEDBACK) == 16);
C_ASSERT(sizeof(ICTL_WAVEFORM) == 8);

typedef struct _ICTL_COMPONENT
{
    LIST_ENTRY Link;
    ICTL_KIND Kind;
    USAGE UsagePage;
    USAGE Usage;
    USHORT LinkCollection;
    BOOLEAN Constant;
    ULONG StateBit;
    ULONG Units;
    ULONG UnitsExp;
    LONG LogicalMin;
    LONG LogicalMax;
    LONG PhysicalMin;
    LONG PhysicalMax;
    LONG Numerator;
    LONG Denominator;
    LONG Multiplier;            /* Resolution multiplier the device was given */
    LONG Unit;                  /* One logical step after scaling */
    LONG Step;                  /* Rotation is reported in multiples of this */
    LONG Pending;               /* Rotation short of a step */
} ICTL_COMPONENT, *PICTL_COMPONENT;

typedef struct _ICTL_SAMPLE
{
    LIST_ENTRY Link;            /* Newest first */
    struct _ICTL_DEVICE *Device;
    HWND Target;
    ULONG Time;
    USHORT Id;
    ULONG Promotion;
    ICTL_SAMPLE_DATA Data;
    PUCHAR Report;
    ULONG ReportLength;
} ICTL_SAMPLE, *PICTL_SAMPLE;

typedef struct _ICTL_HAPTICS
{
    HANDLE Handle;
    PFILE_OBJECT FileObject;
    PVOID Notification;
    PUCHAR Output;
    USHORT OutputLength;
    ULONG Caps;
    ULONG WaveformCount;
    PICTL_WAVEFORM Waveforms;
} ICTL_HAPTICS, *PICTL_HAPTICS;

typedef struct _ICTL_SCROLLER
{
    ULONGLONG LastTime;
    ULONG Promotion;
    UCHAR ZoomType;
    UCHAR Modifiers;
    ULONG Level;
    ULONG TicksPer120;
    ULONG Speed;
    ULONG Step;
    LONG Direction;
    ULONG Accumulated;
} ICTL_SCROLLER, *PICTL_SCROLLER;

/** @brief Touch screen area around the dial where contacts of the resting hand are dropped. */
typedef struct _ICTL_DEADZONE
{
    BOOLEAN Created;
    BOOLEAN Active;
    POINT Origin;       /* himetric on the touch screen */
    ULONG AngleBegin;   /* degrees, counterclockwise from the right */
    ULONG AngleEnd;
    ULONG RadiusMin;    /* himetric */
    ULONG RadiusMax;
} ICTL_DEADZONE, *PICTL_DEADZONE;

typedef struct _ICTL_DEVICE
{
    PINPUT_DEVICE_INFO Source;
    ULONG Id;
    PHIDP_PREPARSED_DATA PreparsedData;
    USHORT InputLength;
    USHORT FeatureLength;
    LIST_ENTRY Samples;
    HWND Target;
    ULONG HapticsMode;
    ULONG Promotion;

    LIST_ENTRY Components;
    ULONG KindCount[IctlKindMax];
    BOOLEAN CustomUsages;
    BOOLEAN AltButton;
    PINPUT_DEVICE_INFO Digitizer;   /* the touch screen the dial sits on */
    ULONG DigitizerTries;
    PICTL_COMPONENT AxisX;
    PICTL_COMPONENT AxisY;
    LONG Width;
    LONG Height;

    ICTL_SCROLLER Scroller;
    ICTL_DEADZONE Deadzone;
    ULONG Handedness;

    /* A window taking the dial over while events it asked for happen */
    HWND Accessor;
    ULONG AccessorMask;
    BOOLEAN AltMode;    /* after a hold the button acts as the second one for the accessor */

    /* Press and hold */
    BOOLEAN HoldArmed;
    BOOLEAN HoldFired;
    BOOLEAN Buffering;
    ULONG HoldDue;
    LONG HoldRotation;
    PICTL_SAMPLE BufferStart;

    PICTL_HAPTICS Haptics;
    USHORT HoldOrdinal;
    USHORT DetentOrdinal;
} ICTL_DEVICE, *PICTL_DEVICE;

typedef struct _ICTL_SETTINGS
{
    ULONG HostBasedHaptics;
    ULONG SuppressMessageFlags;
    ULONG HapticsEnabled;
    ULONG DefaultResolution;
    ULONG ConstantResolution;
    ULONG ReportMode;
    LONG RotationSensitivity;
    ULONG PressAndHoldDelay;
    ULONG AllowRotationDuringHold;
    ULONG RotationAllowedDuringHold;
    ULONG TicksPer120;
    ULONG MinWheelDelta;
    ULONG MinWheelTimeDelta;
    ULONG IdleTimeout;
    ULONG ZoomWheelDelta;
    ULONG ZoomKeyDelta;
    ULONG ScrollSpeed[2];
    ULONG Ticks[ICTL_ZOOM_LEVEL + 1];
    ULONG DeadzoneEnabled;
    ULONG LeftAngleBegin;
    ULONG LeftAngleEnd;
    ULONG RightAngleBegin;
    ULONG RightAngleEnd;
    ULONG DeadzoneRadius;
    LONG SensitivityScale;
} ICTL_SETTINGS, *PICTL_SETTINGS;

typedef struct _ICTL_MANAGER
{
    BOOLEAN Ready;
    HWND Focus;
    ULONG Promotion;
    ULONG Resolution;
    ULONG HapticsMode;
    HWND Accessor;
    ULONG AccessorMask;
    PICTL_DEVICE Devices[ICTL_MAX_DEVICES];
    ULONG DeviceCount;
    ULONG NextDeviceId;
    USHORT NextSampleId;
    ICTL_SETTINGS Settings;
} ICTL_MANAGER, *PICTL_MANAGER;

typedef struct _ICTL_SETTING
{
    PCWSTR Name;
    ULONG Offset;
    ULONG Default;
} ICTL_SETTING;

#define ICTL_SETTING_ENTRY(Name, Field, Default) { Name, FIELD_OFFSET(ICTL_SETTINGS, Field), Default }

static const ICTL_SETTING gIctlSettingTable[] =
{
    ICTL_SETTING_ENTRY(L"HostBasedHaptics", HostBasedHaptics, 0),
    ICTL_SETTING_ENTRY(L"SuppressMessageFlags", SuppressMessageFlags, 0),
    ICTL_SETTING_ENTRY(L"HapticsEnabled", HapticsEnabled, 1),
    ICTL_SETTING_ENTRY(L"ReportMode", ReportMode, 0),
    ICTL_SETTING_ENTRY(L"DefaultResolution", DefaultResolution, 1000),
    ICTL_SETTING_ENTRY(L"ConstantResolution", ConstantResolution, 0),
    ICTL_SETTING_ENTRY(L"RotationSensitivity", RotationSensitivity, 10),
    ICTL_SETTING_ENTRY(L"PressAndHoldDelay", PressAndHoldDelay, 350),
    ICTL_SETTING_ENTRY(L"AllowRotationDuringHold", AllowRotationDuringHold, 1),
    ICTL_SETTING_ENTRY(L"RotationAllowedDuringHold", RotationAllowedDuringHold, 500),
    ICTL_SETTING_ENTRY(L"TicksPer120", TicksPer120, 0),
    ICTL_SETTING_ENTRY(L"MinWheelDelta", MinWheelDelta, 1),
    ICTL_SETTING_ENTRY(L"MinWheelTimeDeltaMs", MinWheelTimeDelta, 10),
    ICTL_SETTING_ENTRY(L"IdleTimeout", IdleTimeout, 100),
    ICTL_SETTING_ENTRY(L"ZoomWheelDelta", ZoomWheelDelta, 120),
    ICTL_SETTING_ENTRY(L"ZoomWheelDeltaForKbd", ZoomKeyDelta, 120),
    ICTL_SETTING_ENTRY(L"Ballistics.Scroll.TT.0", ScrollSpeed[0], 100),
    ICTL_SETTING_ENTRY(L"Ballistics.Scroll.TT.1", ScrollSpeed[1], 300),
    ICTL_SETTING_ENTRY(L"Ballistics.Scroll.TP120.0", Ticks[0], 1000),
    ICTL_SETTING_ENTRY(L"Ballistics.Scroll.TP120.1", Ticks[1], 800),
    ICTL_SETTING_ENTRY(L"Ballistics.Scroll.TP120.2", Ticks[2], 400),
    ICTL_SETTING_ENTRY(L"Ballistics.Zoom.TP120", Ticks[ICTL_ZOOM_LEVEL], 1000),
    ICTL_SETTING_ENTRY(L"DeadzoneEnabled", DeadzoneEnabled, 1),
    ICTL_SETTING_ENTRY(L"DeadzoneLAngleBegin", LeftAngleBegin, 260),
    ICTL_SETTING_ENTRY(L"DeadzoneLAngleEnd", LeftAngleEnd, 100),
    ICTL_SETTING_ENTRY(L"DeadzoneRAngleBegin", RightAngleBegin, 80),
    ICTL_SETTING_ENTRY(L"DeadzoneRAngleEnd", RightAngleEnd, 280),
    ICTL_SETTING_ENTRY(L"DeadzoneRadiusMm", DeadzoneRadius, 100),
};

/* Defaults the ballistics compare the current values with */
#define ICTL_DEFAULT_TICKS_PER_120      0
#define ICTL_DEFAULT_IDLE_TIMEOUT       100

/* InteractiveControl DeviceType {22cf5a0c-8718-4967-b700-e0fe3f170feb}, 1 */
static const DEVPROPKEY gIctlDeviceTypeKey =
{
    { 0x22cf5a0c, 0x8718, 0x4967, { 0xb7, 0x00, 0xe0, 0xfe, 0x3f, 0x17, 0x0f, 0xeb } }, 1
};

static const GUID gIctlQueryRemove = { 0xcb3a4006, 0x46f0, 0x11d0, { 0xb0, 0x8f, 0x00, 0x60, 0x97, 0x13, 0x05, 0x3f } };
static const GUID gIctlRemoveCancelled = { 0xcb3a4007, 0x46f0, 0x11d0, { 0xb0, 0x8f, 0x00, 0x60, 0x97, 0x13, 0x05, 0x3f } };
static const GUID gIctlRemoveComplete = { 0xcb3a4008, 0x46f0, 0x11d0, { 0xb0, 0x8f, 0x00, 0x60, 0x97, 0x13, 0x05, 0x3f } };

/* tan(5 * n degrees) * 100, the angle of a contact is looked up in 5 degree steps */
static const ULONG gIctlTangents[] =
{
    0, 9, 18, 27, 36, 47, 58, 70, 84, 100, 119, 143, 173, 214, 275, 373, 567, 1143
};

PKTIMER gInteractiveCtrlTimer;

static ICTL_MANAGER gIctl;

static
VOID
IctlSetFocus(
    _Inout_ PICTL_DEVICE Device,
    _In_opt_ PWND Window,
    _In_ ULONG Promotion,
    _In_ BOOLEAN UpdateResolution);

/* SETTINGS *******************************************************************/

/**
 * @brief Turns RotationSensitivity into the divisor of requested dial resolutions, 256 is neutral.
 */
static
LONG
IctlSensitivityScale(
    _In_ LONG Sensitivity)
{
    if (Sensitivity <= 2)
        return Sensitivity * 8;

    if (Sensitivity <= 10)
        return (Sensitivity * 256 - 512) / 8;

    return (Sensitivity * 256 - 1536) / 4;
}

static
VOID
IctlReadSettings(
    _Out_ PICTL_SETTINGS Settings)
{
    ULONG Index;
    ULONG Value;

    for (Index = 0; Index < RTL_NUMBER_OF(gIctlSettingTable); Index++)
    {
        Value = gIctlSettingTable[Index].Default;
        RegReadUserSetting(L"Software\\Microsoft\\Windows NT\\CurrentVersion\\Windows\\InteractiveControl",
                           gIctlSettingTable[Index].Name,
                           REG_DWORD,
                           &Value,
                           sizeof(Value));
        *(PULONG)((PUCHAR)Settings + gIctlSettingTable[Index].Offset) = Value;
    }

    Settings->SensitivityScale = IctlSensitivityScale(Settings->RotationSensitivity);
}

static
PICTL_MANAGER
IctlManager(VOID)
{
    if (!gIctl.Ready)
    {
        IctlReadSettings(&gIctl.Settings);
        gIctl.Promotion = ICTL_PROMOTE_SCROLL;
        gIctl.Resolution = gIctl.Settings.DefaultResolution;
        gIctl.NextDeviceId = 1;
        gIctl.Ready = TRUE;
    }

    return &gIctl;
}

/* COMPONENTS *****************************************************************/

static
ICTL_KIND
IctlKindOf(
    _In_ USAGE UsagePage,
    _In_ USAGE Usage)
{
    if (UsagePage == ICTL_PAGE_BUTTON)
        return IctlKindButton;

    if (UsagePage == ICTL_PAGE_DIGITIZER)
    {
        if (Usage == ICTL_USAGE_TOUCH)
            return IctlKindTouch;
        if (Usage == ICTL_USAGE_WIDTH || Usage == ICTL_USAGE_HEIGHT)
            return IctlKindSize;
        return IctlKindNone;
    }

    if (UsagePage != ICTL_PAGE_GENERIC)
        return IctlKindNone;

    if (Usage >= ICTL_USAGE_X && Usage <= ICTL_USAGE_RZ)
        return IctlKindPosition;

    switch (Usage)
    {
        case ICTL_USAGE_SLIDER:
            return IctlKindSlider;
        case ICTL_USAGE_DIAL:
            return IctlKindDial;
        case ICTL_USAGE_WHEEL:
            return IctlKindWheel;
        case ICTL_USAGE_HAT:
            return IctlKindHat;
    }

    return IctlKindNone;
}

/**
 * @brief Scales a component value to himetric, 1/100 degree, or what else its unit gives.
 */
static
LONG
IctlScale(
    _In_ PICTL_COMPONENT Component,
    _In_ LONG Value)
{
    LONGLONG Divisor = (LONGLONG)(ULONG)Component->Multiplier * Component->Denominator;

    if (Divisor == 0)
        return 1;

    return (LONG)(((LONGLONG)Value * Component->Numerator) / Divisor);
}

/**
 * @brief Works out what a component value is multiplied and divided by to reach its scaled unit.
 */
static
VOID
IctlComputeUnits(
    _Inout_ PICTL_COMPONENT Component)
{
    LONG Exponent = (LONG)(Component->UnitsExp & 0xF);

    if (Component->PhysicalMin == 0 && Component->PhysicalMax == 0)
    {
        Component->PhysicalMin = Component->LogicalMin;
        Component->PhysicalMax = Component->LogicalMax;
    }

    if (Exponent >= 8)
        Exponent -= 16;

    Component->Numerator = 1;
    Component->Denominator = 1;

    switch (Component->Units)
    {
        case ICTL_UNIT_CENTIMETER:
            Component->Numerator = 1000;
            break;
        case ICTL_UNIT_INCH:
            Component->Numerator = 2540;
            break;
        case ICTL_UNIT_RADIAN:
            Component->Numerator = 5730;
            break;
        case ICTL_UNIT_DEGREE:
            Component->Numerator = 100;
            break;
        case 0:
            /* A dial without a unit counts steps of a whole turn */
            if (Component->Kind == IctlKindDial)
                Component->Numerator = 36000;
            break;
    }

    for (; Exponent > 0; Exponent -= 1)
        Component->Numerator *= 10;
    for (; Exponent < 0; Exponent++)
        Component->Denominator *= 10;
}

/**
 * @brief Adds a component for one value or button capability the device reports.
 */
static
NTSTATUS
IctlAddComponent(
    _Inout_ PICTL_DEVICE Device,
    _In_opt_ PHIDP_VALUE_CAPS ValueCaps,
    _In_opt_ PHIDP_BUTTON_CAPS ButtonCaps,
    _Out_ PICTL_COMPONENT *Added)
{
    PICTL_COMPONENT Component;
    USAGE UsagePage;
    USAGE Usage;
    ICTL_KIND Kind;

    *Added = NULL;

    if (ButtonCaps)
    {
        UsagePage = ButtonCaps->UsagePage;
        Usage = ButtonCaps->Range.UsageMin;
    }
    else
    {
        UsagePage = ValueCaps->UsagePage;
        Usage = ValueCaps->Range.UsageMin;
    }

    Kind = IctlKindOf(UsagePage, Usage);
    if (Kind == IctlKindNone)
    {
        /* Apps may still read these through InteractiveControlQueryUsage */
        Device->CustomUsages = TRUE;
        return STATUS_SUCCESS;
    }

    /* A value fixed at zero carries nothing */
    if (!ButtonCaps &&
        ValueCaps->PhysicalMin == 0 && ValueCaps->PhysicalMax == 0 &&
        ValueCaps->LogicalMin == ValueCaps->LogicalMax)
    {
        return STATUS_SUCCESS;
    }

    Component = ExAllocatePoolZero(PagedPool, sizeof(*Component), ICTL_TAG);
    if (!Component)
        return STATUS_INSUFFICIENT_RESOURCES;

    Component->Kind = Kind;
    Component->UsagePage = UsagePage;
    Component->Usage = Usage;
    Component->Multiplier = 1;
    Component->Unit = 1;
    Component->Step = 1;

    if (ButtonCaps)
    {
        Component->LinkCollection = ButtonCaps->LinkCollection;
    }
    else
    {
        Component->LinkCollection = ValueCaps->LinkCollection;
        Component->Units = ValueCaps->Units;
        Component->UnitsExp = ValueCaps->UnitsExp;
        Component->LogicalMin = ValueCaps->LogicalMin;
        Component->LogicalMax = ValueCaps->LogicalMax;
        Component->PhysicalMin = ValueCaps->PhysicalMin;
        Component->PhysicalMax = ValueCaps->PhysicalMax;
        IctlComputeUnits(Component);
        Component->Unit = IctlScale(Component, 1);
    }

    switch (Kind)
    {
        case IctlKindPosition:
            Component->StateBit = ICTL_STATE_CONTACT;
            break;

        case IctlKindTouch:
            Component->StateBit = ICTL_STATE_ENGAGED;
            break;

        case IctlKindButton:
            if (Usage == 2)
            {
                Component->StateBit = ICTL_STATE_ALT_BUTTON;
                Device->AltButton = TRUE;
            }
            else if (Usage >= 1 && Usage <= 5)
            {
                Component->StateBit = ICTL_STATE_BUTTON << (Usage - 1);
            }
            break;

        default:
            break;
    }

    if (Kind == IctlKindSize && Component->LogicalMin == Component->LogicalMax)
        Component->Constant = TRUE;

    InsertHeadList(&Device->Components, &Component->Link);
    Device->KindCount[Kind]++;
    *Added = Component;
    return STATUS_SUCCESS;
}

static
VOID
IctlFreeComponents(
    _Inout_ PICTL_DEVICE Device)
{
    PLIST_ENTRY Entry;

    while (!IsListEmpty(&Device->Components))
    {
        Entry = RemoveHeadList(&Device->Components);
        ExFreePoolWithTag(CONTAINING_RECORD(Entry, ICTL_COMPONENT, Link), ICTL_TAG);
    }

    RtlZeroMemory(Device->KindCount, sizeof(Device->KindCount));
    Device->AxisX = NULL;
    Device->AxisY = NULL;
}

/* DEVICE I/O *****************************************************************/

static
NTSTATUS
IctlDeviceControl(
    _In_ PICTL_DEVICE Device,
    _In_ ULONG Code,
    _In_reads_bytes_opt_(InputLength) PVOID Input,
    _In_ ULONG InputLength,
    _Out_writes_bytes_opt_(OutputLength) PVOID Output,
    _In_ ULONG OutputLength)
{
    IO_STATUS_BLOCK Iosb;

    if (!Device->Haptics || !Device->Haptics->Handle)
        return STATUS_INVALID_DEVICE_STATE;

    return ZwDeviceIoControlFile(Device->Haptics->Handle, NULL, NULL, NULL, &Iosb,
                                 Code, Input, InputLength, Output, OutputLength);
}

/**
 * @brief Reads the waveform and duration lists from the haptics feature report.
 */
static
VOID
IctlReadWaveforms(
    _In_ PICTL_DEVICE Device,
    _Inout_ PICTL_HAPTICS Haptics)
{
    PHIDP_CAPS Caps = &Device->Source->Hid.Caps;
    PHIDP_VALUE_CAPS ValueCaps;
    PUCHAR Report = NULL;
    USHORT CapsCount = Caps->NumberFeatureValueCaps;
    UCHAR ReportId = 0;
    ULONG Waveforms = 0;
    ULONG Durations = 0;
    ULONG Filled = 0;
    ULONG Duration;
    ULONG Index;
    ULONG Entry;

    if (CapsCount == 0)
        return;

    ValueCaps = ExAllocatePoolZero(PagedPool, CapsCount * sizeof(*ValueCaps), ICTL_TAG);
    if (!ValueCaps)
        return;

    if (!NT_SUCCESS(HidP_GetSpecificValueCaps(HidP_Feature, ICTL_PAGE_ORDINAL, 0, 0,
                                              ValueCaps, &CapsCount, Device->PreparsedData)))
    {
        goto Exit;
    }

    /* Both lists live in the report of the first haptics ordinal */
    for (Index = 0; Index < CapsCount; Index++)
    {
        if (ValueCaps[Index].LinkUsagePage == ICTL_PAGE_HAPTICS)
        {
            ReportId = ValueCaps[Index].ReportID;
            break;
        }
    }

    for (Index = 0; Index < CapsCount; Index++)
    {
        if (ValueCaps[Index].LinkUsagePage != ICTL_PAGE_HAPTICS || ValueCaps[Index].ReportID != ReportId)
            continue;

        if (ValueCaps[Index].LinkUsage == ICTL_USAGE_WAVEFORM_LIST)
            Waveforms++;
        else if (ValueCaps[Index].LinkUsage == ICTL_USAGE_DURATION_LIST)
            Durations++;
    }

    if (Waveforms == 0 || Waveforms != Durations)
    {
        ERR("Interactive control waveform list unusable, %lu waveforms, %lu durations\n", Waveforms, Durations);
        goto Exit;
    }

    Haptics->Waveforms = ExAllocatePoolZero(PagedPool, Waveforms * sizeof(*Haptics->Waveforms), ICTL_TAG);
    Report = ExAllocatePoolZero(PagedPool, Caps->FeatureReportByteLength, ICTL_TAG);
    if (!Haptics->Waveforms || !Report)
        goto Exit;

    Haptics->WaveformCount = Waveforms;

    Report[0] = ReportId;
    if (!NT_SUCCESS(IctlDeviceControl(Device, IOCTL_HID_GET_FEATURE, NULL, 0,
                                      Report, Caps->FeatureReportByteLength)))
    {
        goto Exit;
    }

    for (Index = 0; Index < CapsCount && Filled < Waveforms; Index++)
    {
        if (ValueCaps[Index].LinkUsagePage != ICTL_PAGE_HAPTICS ||
            ValueCaps[Index].ReportID != ReportId ||
            ValueCaps[Index].LinkUsage != ICTL_USAGE_DURATION_LIST)
        {
            continue;
        }

        Duration = 0;
        if (NT_SUCCESS(HidP_GetUsageValue(HidP_Feature, ICTL_PAGE_ORDINAL, ValueCaps[Index].LinkCollection,
                                          ValueCaps[Index].Range.UsageMin, &Duration, Device->PreparsedData,
                                          (PCHAR)Report, Caps->FeatureReportByteLength)))
        {
            Haptics->Waveforms[Filled].Ordinal = ValueCaps[Index].Range.UsageMin;
            Haptics->Waveforms[Filled].Duration = Duration;
            Filled++;
        }
    }

    /* The waveform a list entry names is its constant value */
    for (Index = 0; Index < CapsCount; Index++)
    {
        if (ValueCaps[Index].LinkUsagePage != ICTL_PAGE_HAPTICS ||
            ValueCaps[Index].LinkUsage != ICTL_USAGE_WAVEFORM_LIST)
        {
            continue;
        }

        for (Entry = 0; Entry < Haptics->WaveformCount; Entry++)
        {
            if (Haptics->Waveforms[Entry].Ordinal == ValueCaps[Index].Range.UsageMin)
            {
                Haptics->Waveforms[Entry].Waveform = (USHORT)ValueCaps[Index].PhysicalMin;
                break;
            }
        }
    }

Exit:
    if (Report)
        ExFreePoolWithTag(Report, ICTL_TAG);
    ExFreePoolWithTag(ValueCaps, ICTL_TAG);
}

/**
 * @brief Lets go of the write handle, and of the removal notification when Unregister is set.
 */
static
VOID
IctlCloseHapticsDevice(
    _Inout_ PICTL_HAPTICS Haptics,
    _In_ BOOLEAN Unregister)
{
    IO_STATUS_BLOCK Iosb;

    if (Unregister && Haptics->Notification)
    {
        IoUnregisterPlugPlayNotification(Haptics->Notification);
        Haptics->Notification = NULL;
    }

    if (Haptics->Handle)
    {
        ZwCancelIoFile(Haptics->Handle, &Iosb);
        ObCloseHandle(Haptics->Handle, KernelMode);
        Haptics->Handle = NULL;
    }

    if (Haptics->FileObject)
    {
        ObDereferenceObject(Haptics->FileObject);
        Haptics->FileObject = NULL;
    }
}

static
NTSTATUS
NTAPI
IctlHapticsNotify(
    _In_ PVOID NotificationStructure,
    _Inout_opt_ PVOID Context);

/**
 * @brief Opens the collection for writing and asks to hear when it is about to go away.
 *
 * Nothing is reopened while a notification is still registered.
 */
static
NTSTATUS
IctlOpenHapticsDevice(
    _In_ PICTL_DEVICE Device,
    _Inout_ PICTL_HAPTICS Haptics)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;

    if (Haptics->Handle || Haptics->FileObject || Haptics->Notification)
        return STATUS_SUCCESS;

    InitializeObjectAttributes(&ObjectAttributes, &Device->Source->DeviceName, OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwOpenFile(&Haptics->Handle,
                        FILE_WRITE_DATA | SYNCHRONIZE,
                        &ObjectAttributes,
                        &Iosb,
                        FILE_SHARE_READ | FILE_SHARE_WRITE,
                        FILE_SYNCHRONOUS_IO_NONALERT);
    if (!NT_SUCCESS(Status))
    {
        Haptics->Handle = NULL;
        return Status;
    }

    Status = ObReferenceObjectByHandle(Haptics->Handle, 0, *IoFileObjectType, KernelMode,
                                       (PVOID *)&Haptics->FileObject, NULL);
    if (NT_SUCCESS(Status))
    {
        /* Win32k gets no lasting driver object here, so the collection's own driver is named */
        Status = IoRegisterPlugPlayNotification(EventCategoryTargetDeviceChange, 0, Haptics->FileObject,
                                                Haptics->FileObject->DeviceObject->DriverObject,
                                                IctlHapticsNotify, Haptics, &Haptics->Notification);
    }
    else
    {
        Haptics->FileObject = NULL;
    }

    if (!NT_SUCCESS(Status))
    {
        Haptics->Notification = NULL;
        IctlCloseHapticsDevice(Haptics, TRUE);
    }

    return Status;
}

/**
 * @brief Closes the write handle while the collection may be removed, reopens it if removal is called off.
 */
static
NTSTATUS
NTAPI
IctlHapticsNotify(
    _In_ PVOID NotificationStructure,
    _Inout_opt_ PVOID Context)
{
    PTARGET_DEVICE_REMOVAL_NOTIFICATION Change = NotificationStructure;
    PICTL_DEVICE Device = NULL;
    ULONG Index;

    UserEnterExclusive();

    /* The device may be gone already, the context only counts if a device still owns it */
    for (Index = 0; Context && Index < ICTL_MAX_DEVICES; Index++)
    {
        if (gIctl.Devices[Index] && gIctl.Devices[Index]->Haptics == Context)
        {
            Device = gIctl.Devices[Index];
            break;
        }
    }

    if (Device)
    {
        if (IsEqualGUID(&Change->Event, &gIctlQueryRemove))
            IctlCloseHapticsDevice(Device->Haptics, FALSE);
        else if (IsEqualGUID(&Change->Event, &gIctlRemoveCancelled))
            IctlOpenHapticsDevice(Device, Device->Haptics);
        else if (IsEqualGUID(&Change->Event, &gIctlRemoveComplete))
            IctlCloseHapticsDevice(Device->Haptics, TRUE);
    }

    UserLeave();
    return STATUS_SUCCESS;
}

static
VOID
IctlDestroyHaptics(
    _Inout_ PICTL_DEVICE Device)
{
    PICTL_HAPTICS Haptics = Device->Haptics;

    if (!Haptics)
        return;

    IctlCloseHapticsDevice(Haptics, TRUE);
    if (Haptics->Output)
        ExFreePoolWithTag(Haptics->Output, ICTL_TAG);
    if (Haptics->Waveforms)
        ExFreePoolWithTag(Haptics->Waveforms, ICTL_TAG);

    ExFreePoolWithTag(Haptics, ICTL_TAG);
    Device->Haptics = NULL;
}

/**
 * @brief Opens the collection for writing so feature and haptics output reports can be sent.
 */
static
VOID
IctlCreateHaptics(
    _Inout_ PICTL_DEVICE Device)
{
    PHIDP_CAPS Caps = &Device->Source->Hid.Caps;
    HIDP_VALUE_CAPS ValueCaps;
    PICTL_HAPTICS Haptics;
    USHORT CapsCount;
    NTSTATUS Status;

    Haptics = ExAllocatePoolZero(NonPagedPool, sizeof(*Haptics), ICTL_TAG);
    if (!Haptics)
        return;

    Device->Haptics = Haptics;

    Status = IctlOpenHapticsDevice(Device, Haptics);
    if (!NT_SUCCESS(Status))
    {
        ERR("Interactive control '%wZ' not opened for writing, 0x%08lx\n", &Device->Source->DeviceName, Status);
        IctlDestroyHaptics(Device);
        return;
    }

    if (Caps->OutputReportByteLength)
    {
        Haptics->OutputLength = Caps->OutputReportByteLength;
        Haptics->Output = ExAllocatePoolZero(NonPagedPool, Haptics->OutputLength, ICTL_TAG);
        if (!Haptics->Output)
        {
            IctlDestroyHaptics(Device);
            return;
        }
    }

    /* Without a manual trigger there is nothing to play */
    CapsCount = 1;
    if (!NT_SUCCESS(HidP_GetSpecificValueCaps(HidP_Output, ICTL_PAGE_HAPTICS, 0, ICTL_USAGE_MANUAL_TRIGGER,
                                              &ValueCaps, &CapsCount, Device->PreparsedData)))
    {
        return;
    }

    CapsCount = 1;
    if (NT_SUCCESS(HidP_GetSpecificValueCaps(HidP_Output, ICTL_PAGE_HAPTICS, 0, ICTL_USAGE_REPEAT_COUNT,
                                             &ValueCaps, &CapsCount, Device->PreparsedData)))
    {
        Haptics->Caps |= 0x4;
    }

    CapsCount = 1;
    if (NT_SUCCESS(HidP_GetSpecificValueCaps(HidP_Output, ICTL_PAGE_HAPTICS, 0, ICTL_USAGE_RETRIGGER_PERIOD,
                                             &ValueCaps, &CapsCount, Device->PreparsedData)))
    {
        Haptics->Caps |= 0x8;
    }

    CapsCount = 1;
    if (NT_SUCCESS(HidP_GetSpecificValueCaps(HidP_Output, ICTL_PAGE_HAPTICS, 0, ICTL_USAGE_INTENSITY,
                                             &ValueCaps, &CapsCount, Device->PreparsedData)))
    {
        Haptics->Caps |= 0x2;
    }

    IctlReadWaveforms(Device, Haptics);
}

/**
 * @brief Writes one haptics output report.
 */
static
NTSTATUS
IctlPlayHaptics(
    _In_ PICTL_DEVICE Device,
    _In_ PICTL_FEEDBACK Feedback)
{
    PICTL_HAPTICS Haptics = Device->Haptics;
    PHIDP_PREPARSED_DATA Prep = Device->PreparsedData;
    LARGE_INTEGER Offset;
    IO_STATUS_BLOCK Iosb;
    ULONG Repeat = 0;
    ULONG Retrigger = 0;
    ULONG Index;
    NTSTATUS Status = STATUS_SUCCESS;

    if (!Haptics || !Haptics->OutputLength || !Haptics->Output || !Haptics->Handle)
        return STATUS_DEVICE_FEATURE_NOT_SUPPORTED;

    if (Feedback->Repeat > 0)
        Repeat = Feedback->Repeat - 1;

    /* Stop and the null waveform have no duration */
    if (Feedback->Ordinal > ICTL_ORDINAL_NULL)
    {
        for (Index = 0; Index < Haptics->WaveformCount; Index++)
        {
            if (Haptics->Waveforms[Index].Ordinal == Feedback->Ordinal)
                break;
        }

        if (Index == Haptics->WaveformCount)
            return STATUS_INVALID_PARAMETER;

        if (Feedback->PauseMs > 0)
            Retrigger = Feedback->PauseMs + Haptics->Waveforms[Index].Duration;
    }

    Haptics->Output[0] = 1;
    if (NT_SUCCESS(HidP_SetUsageValue(HidP_Output, ICTL_PAGE_HAPTICS, 0, ICTL_USAGE_MANUAL_TRIGGER,
                                      Feedback->Ordinal, Prep, (PCHAR)Haptics->Output, Haptics->OutputLength)))
    {
        HidP_SetUsageValue(HidP_Output, ICTL_PAGE_HAPTICS, 0, ICTL_USAGE_REPEAT_COUNT,
                           Repeat, Prep, (PCHAR)Haptics->Output, Haptics->OutputLength);
        HidP_SetUsageValue(HidP_Output, ICTL_PAGE_HAPTICS, 0, ICTL_USAGE_RETRIGGER_PERIOD,
                           Retrigger, Prep, (PCHAR)Haptics->Output, Haptics->OutputLength);
        HidP_SetUsageValue(HidP_Output, ICTL_PAGE_HAPTICS, 0, ICTL_USAGE_INTENSITY,
                           (ULONG)Feedback->Intensity, Prep, (PCHAR)Haptics->Output, Haptics->OutputLength);

        Offset.QuadPart = 0;
        Status = ZwWriteFile(Haptics->Handle, NULL, NULL, NULL, &Iosb,
                             Haptics->Output, Haptics->OutputLength, &Offset, NULL);
        if (NT_SUCCESS(Status))
            Status = ZwFlushBuffersFile(Haptics->Handle, &Iosb);
    }

    return Status;
}

/**
 * @brief Plays a waveform once, unless haptics are turned off.
 */
static
NTSTATUS
IctlFeedback(
    _In_ PICTL_DEVICE Device,
    _In_ PICTL_FEEDBACK Feedback)
{
    if (!IctlManager()->Settings.HapticsEnabled || !Device->Haptics)
        return STATUS_SUCCESS;

    return IctlPlayHaptics(Device, Feedback);
}

static
VOID
IctlPlayOnce(
    _In_ PICTL_DEVICE Device,
    _In_ USHORT Ordinal)
{
    ICTL_FEEDBACK Feedback;

    RtlZeroMemory(&Feedback, sizeof(Feedback));
    Feedback.Ordinal = Ordinal;
    Feedback.Repeat = 1;
    IctlFeedback(Device, &Feedback);
}

/**
 * @brief Gives a dial the step it reports in and the detents and haptics the device plays.
 *
 * Resolution is in 1/100 degree, 0 lets every device step through.
 */
static
NTSTATUS
IctlSetResolution(
    _Inout_ PICTL_DEVICE Device,
    _In_ ICTL_KIND Kind,
    _In_ LONG Resolution,
    _In_opt_ PULONG HapticsMode)
{
    PICTL_SETTINGS Settings = &IctlManager()->Settings;
    PICTL_COMPONENT Component;
    PLIST_ENTRY Entry;
    HIDP_VALUE_CAPS MultiplierCaps;
    HIDP_VALUE_CAPS TriggerCaps;
    PUCHAR Report = NULL;
    USHORT CapsCount;
    LONG Requested = Resolution;
    LONG Target;
    LONGLONG Product;
    LONGLONG Quotient;
    ULONG AutoTrigger = ICTL_ORDINAL_NULL;
    NTSTATUS Status = STATUS_SUCCESS;

    /* A promoted dial keeps its haptics off and its resolution as asked */
    if (!(HapticsMode && *HapticsMode == 0 && Device->Promotion != ICTL_PROMOTE_NONE))
    {
        if (HapticsMode && *HapticsMode == 0 && !Settings->HostBasedHaptics && Settings->HapticsEnabled)
            AutoTrigger = ICTL_ORDINAL_CLICK;

        if (Device->Promotion == ICTL_PROMOTE_NONE && Settings->ConstantResolution)
            Resolution = Settings->DefaultResolution;
    }

    if (Kind == IctlKindDial)
    {
        if (Settings->SensitivityScale)
            Resolution = (Resolution * 256) / Settings->SensitivityScale;
    }
    else if (Kind != IctlKindSlider && Kind != IctlKindWheel)
    {
        return STATUS_NOT_SUPPORTED;
    }

    for (Entry = Device->Components.Flink; Entry != &Device->Components; Entry = Entry->Flink)
    {
        Component = CONTAINING_RECORD(Entry, ICTL_COMPONENT, Link);
        if (Component->Kind != Kind)
            continue;

        CapsCount = 1;
        Status = HidP_GetSpecificValueCaps(HidP_Feature, ICTL_PAGE_GENERIC, Component->LinkCollection,
                                           ICTL_USAGE_RES_MULTIPLIER, &MultiplierCaps, &CapsCount,
                                           Device->PreparsedData);
        if (Status == HIDP_STATUS_USAGE_NOT_FOUND)
        {
            Status = STATUS_SUCCESS;
        }
        else if (!NT_SUCCESS(Status))
        {
            break;
        }
        else
        {
            /* The multiplier is the number of detents the device makes of a turn */
            Target = MultiplierCaps.LogicalMax;
            Product = (LONGLONG)Resolution * Component->Denominator;
            if (!Settings->HostBasedHaptics && Product != 0)
            {
                Quotient = Component->Numerator / Product;
                if ((LONG)Quotient < MultiplierCaps.LogicalMin)
                    Target = MultiplierCaps.LogicalMin;
                else if ((LONG)Quotient > MultiplierCaps.LogicalMax)
                    Target = MultiplierCaps.LogicalMax;
                else
                    Target = (LONG)Quotient;
            }

            if (Component->Multiplier != Target || (HapticsMode && *HapticsMode != Device->HapticsMode))
            {
                if (!Report)
                {
                    Report = ExAllocatePoolZero(PagedPool, Device->FeatureLength, ICTL_TAG);
                    if (!Report)
                        return STATUS_INSUFFICIENT_RESOURCES;
                }

                Report[0] = MultiplierCaps.ReportID;
                if (NT_SUCCESS(IctlDeviceControl(Device, IOCTL_HID_GET_FEATURE, NULL, 0,
                                                 Report, Device->FeatureLength)))
                {
                    if (HapticsMode)
                    {
                        RtlZeroMemory(&TriggerCaps, sizeof(TriggerCaps));
                        CapsCount = 1;
                        HidP_GetSpecificValueCaps(HidP_Feature, ICTL_PAGE_HAPTICS, 0, ICTL_USAGE_AUTO_TRIGGER,
                                                  &TriggerCaps, &CapsCount, Device->PreparsedData);
                        HidP_SetUsageValue(HidP_Feature, ICTL_PAGE_HAPTICS, TriggerCaps.LinkCollection,
                                           ICTL_USAGE_AUTO_TRIGGER, AutoTrigger, Device->PreparsedData,
                                           (PCHAR)Report, Device->FeatureLength);
                    }

                    if (NT_SUCCESS(HidP_SetUsageValue(HidP_Feature, ICTL_PAGE_GENERIC, MultiplierCaps.LinkCollection,
                                                      ICTL_USAGE_RES_MULTIPLIER, (ULONG)Target, Device->PreparsedData,
                                                      (PCHAR)Report, Device->FeatureLength)) &&
                        NT_SUCCESS(IctlDeviceControl(Device, IOCTL_HID_SET_FEATURE,
                                                     Report, Device->FeatureLength, NULL, 0)))
                    {
                        Component->Multiplier = Target;
                    }
                }
            }

            Component->Unit = IctlScale(Component, 1);
            if (HapticsMode)
                Device->HapticsMode = *HapticsMode;
        }

        if (Settings->HostBasedHaptics && Resolution)
            Component->Unit = Resolution;

        if (Settings->ReportMode)
            Component->Step = (Settings->ReportMode == 1) ? Component->Unit : 1;
        else
            Component->Step = Requested ? Requested : Component->Unit;

        Component->Pending = 0;
    }

    if (Report)
        ExFreePoolWithTag(Report, ICTL_TAG);

    return Status;
}

/* DIGITIZER ******************************************************************/

/** @brief Physical length of a position axis in himetric. */
static
LONG
IctlAxisExtent(
    _In_opt_ PICTL_COMPONENT Axis)
{
    if (!Axis)
        return 0;

    return IctlScale(Axis, Axis->PhysicalMax - Axis->PhysicalMin) + 1;
}

/**
 * @brief Describes the X or Y axis of a touch screen the way dial components are described.
 */
static
BOOLEAN
IctlTouchAxis(
    _In_ PHID_DEVICE_INFO Hid,
    _In_ USHORT LinkCollection,
    _In_ USAGE Usage,
    _Out_ PICTL_COMPONENT Axis)
{
    PHIDP_VALUE_CAPS ValueCaps;
    USHORT CapsCount = Hid->Caps.NumberInputValueCaps;
    BOOLEAN Found = FALSE;

    RtlZeroMemory(Axis, sizeof(*Axis));
    if (CapsCount == 0 || !Hid->PreparsedData)
        return FALSE;

    ValueCaps = ExAllocatePoolZero(PagedPool, CapsCount * sizeof(*ValueCaps), ICTL_TAG);
    if (!ValueCaps)
        return FALSE;

    if (NT_SUCCESS(HidP_GetSpecificValueCaps(HidP_Input, ICTL_PAGE_GENERIC, LinkCollection, Usage,
                                             ValueCaps, &CapsCount, Hid->PreparsedData)) &&
        CapsCount != 0)
    {
        Axis->Kind = IctlKindPosition;
        Axis->UsagePage = ICTL_PAGE_GENERIC;
        Axis->Usage = Usage;
        Axis->LinkCollection = ValueCaps[0].LinkCollection;
        Axis->Units = ValueCaps[0].Units;
        Axis->UnitsExp = ValueCaps[0].UnitsExp;
        Axis->LogicalMin = ValueCaps[0].LogicalMin;
        Axis->LogicalMax = ValueCaps[0].LogicalMax;
        Axis->PhysicalMin = ValueCaps[0].PhysicalMin;
        Axis->PhysicalMax = ValueCaps[0].PhysicalMax;
        Axis->Multiplier = 1;
        IctlComputeUnits(Axis);
        Found = TRUE;
    }

    ExFreePoolWithTag(ValueCaps, ICTL_TAG);
    return Found;
}

/**
 * @brief Looks for the touch screen whose physical size is the area the dial reports positions in.
 *
 * The device list lock comes before the user lock, so it is only tried here.
 */
static
PINPUT_DEVICE_INFO
IctlFindDigitizer(
    _In_ PICTL_DEVICE Device)
{
    PINPUT_DEVICE_INFO DeviceInfo;
    PINPUT_DEVICE_INFO Found = NULL;
    ICTL_COMPONENT AxisX;
    ICTL_COMPONENT AxisY;
    LONG Width = IctlAxisExtent(Device->AxisX);
    LONG Height = IctlAxisExtent(Device->AxisY);

    if (!gpDeviceInfoListMutex)
        return NULL;

    KeEnterCriticalRegion();
    if (ExAcquireResourceSharedLite(gpDeviceInfoListMutex, FALSE))
    {
        for (DeviceInfo = gpInputDeviceInfo; DeviceInfo; DeviceInfo = DeviceInfo->pNextDeviceInfo)
        {
            if (DeviceInfo->DeviceType != RIM_TYPEHID ||
                !DeviceInfo->Hid.TouchContext ||
                DeviceInfo->Hid.Touchpad ||
                DeviceInfo->Hid.InteractiveCtrl ||
                DeviceInfo->Hid.Caps.UsagePage != ICTL_PAGE_DIGITIZER ||
                DeviceInfo->Hid.Caps.Usage != ICTL_USAGE_TOUCH_SCREEN)
            {
                continue;
            }

            if (!IctlTouchAxis(&DeviceInfo->Hid, 0, ICTL_USAGE_X, &AxisX) ||
                !IctlTouchAxis(&DeviceInfo->Hid, 0, ICTL_USAGE_Y, &AxisY))
            {
                continue;
            }

            if (IctlAxisExtent(&AxisX) == Width && IctlAxisExtent(&AxisY) == Height)
            {
                Found = DeviceInfo;
                break;
            }
        }
        ExReleaseResourceLite(gpDeviceInfoListMutex);
    }
    KeLeaveCriticalRegion();

    return Found;
}

/**
 * @brief Maps a raw position of the dial on the touch screen to the screen and to himetric.
 */
static
VOID
IctlMapPosition(
    _In_opt_ PICTL_COMPONENT Axis,
    _In_ LONG Raw,
    _In_ LONG Pixels,
    _Out_ PLONG Screen,
    _Out_ PLONG Physical)
{
    LONGLONG Range;

    *Screen = 0;
    *Physical = 0;

    if (!Axis)
        return;

    Range = (LONGLONG)Axis->LogicalMax - Axis->LogicalMin;
    if (Range <= 0 || Raw <= Axis->LogicalMin)
        return;

    if (Raw >= Axis->LogicalMax)
    {
        *Screen = Pixels - 1;
        *Physical = IctlAxisExtent(Axis) - 1;
        return;
    }

    *Screen = (LONG)(((LONGLONG)(Raw - Axis->LogicalMin) * Pixels) / (Range + 1));
    *Physical = (LONG)(((LONGLONG)(Raw - Axis->LogicalMin) * IctlAxisExtent(Axis)) / Range);
}

/** @brief Turns a himetric length along an axis into pixels of the touch screen. */
static
LONG
IctlToPixels(
    _In_opt_ PICTL_COMPONENT Axis,
    _In_ LONG Length,
    _In_ LONG Pixels)
{
    LONG Extent = IctlAxisExtent(Axis);

    if (Extent <= 0)
        return Length;

    return (LONG)(((LONGLONG)Length * Pixels) / Extent);
}

/* DEADZONE *******************************************************************/

/** @brief The hand set for pen and touch, kept as the menu drop alignment. */
static
ULONG
IctlHandedness(VOID)
{
    return gspv.bMenuDropAlign ? ICTL_HAND_RIGHT : ICTL_HAND_LEFT;
}

/**
 * @brief Sets up the area where the hand turning the dial rests, on the side the user writes with.
 */
static
VOID
IctlCreateDeadzone(
    _Inout_ PICTL_DEVICE Device)
{
    PICTL_SETTINGS Settings = &IctlManager()->Settings;
    PICTL_DEADZONE Zone = &Device->Deadzone;
    ULONG Hand = IctlHandedness();
    ULONG Begin;
    ULONG End;

    if (!Device->Digitizer || !Settings->DeadzoneEnabled)
        return;

    if (Hand == ICTL_HAND_RIGHT)
    {
        Begin = Settings->RightAngleBegin;
        End = Settings->RightAngleEnd;
    }
    else
    {
        Begin = Settings->LeftAngleBegin;
        End = Settings->LeftAngleEnd;
    }

    Device->Handedness = Hand;

    /* A range that names no sector leaves the dial without one */
    if (Begin > 360 || End > 360 || Begin == End)
        return;

    RtlZeroMemory(Zone, sizeof(*Zone));
    Zone->AngleBegin = Begin;
    Zone->AngleEnd = End;
    Zone->RadiusMin = 0;
    Zone->RadiusMax = Settings->DeadzoneRadius * 100;
    Zone->Created = TRUE;
}

static
VOID
IctlDestroyDeadzone(
    _Inout_ PICTL_DEVICE Device)
{
    RtlZeroMemory(&Device->Deadzone, sizeof(Device->Deadzone));
    Device->Handedness = ICTL_HAND_RIGHT;
}

/**
 * @brief Direction from the dial to a contact in 5 degree steps, counterclockwise from the right.
 */
static
ULONG
IctlContactAngle(
    _In_ POINT Contact,
    _In_ POINT Origin)
{
    LONG Dx = Contact.x - Origin.x;
    LONG Dy = Contact.y - Origin.y;
    ULONG Angle = 90;
    ULONG Slope;
    ULONG Step;

    if (Dx != 0)
    {
        Slope = (ULONG)abs(100 * Dy / Dx);
        for (Step = 0; Step < RTL_NUMBER_OF(gIctlTangents); Step++)
        {
            if (Slope <= gIctlTangents[Step])
                break;
        }
        Angle = Step * 5;
    }

    /* Screen y grows downward */
    if (Dx >= 0 && Dy >= 0)
        return (360 - Angle) % 360;
    if (Dx > 0)
        return Angle;
    if (Dy < 0)
        return 180 - Angle;
    return Angle + 180;
}

/** @brief Whether a contact on the touch screen lies in the area of a dial. */
static
BOOLEAN
IctlInDeadzone(
    _In_ PICTL_DEADZONE Zone,
    _In_ POINT Contact)
{
    POINT Point = { Contact.x / 100, Contact.y / 100 };
    POINT Origin = { Zone->Origin.x / 100, Zone->Origin.y / 100 };
    ULONG Inner = Zone->RadiusMin / 100;
    ULONG Outer = Zone->RadiusMax / 100;
    ULONG Distance;
    ULONG Offset;
    ULONG Span;

    if (!Zone->Created || !Zone->Active)
        return FALSE;

    /* Millimeters from here on */
    Distance = (ULONG)((Point.x - Origin.x) * (Point.x - Origin.x) + (Point.y - Origin.y) * (Point.y - Origin.y));

    Offset = (IctlContactAngle(Point, Origin) + 360 - Zone->AngleBegin % 360) % 360;
    Span = (Zone->AngleEnd % 360 + 360 - Zone->AngleBegin % 360) % 360;
    if (Offset >= Span)
        return FALSE;

    return Distance >= Inner * Inner && Distance < Outer * Outer;
}

/**
 * @brief Tells the touch screen code to drop a contact the hand holding a dial makes.
 */
BOOLEAN
NTAPI
UserInteractiveCtrlSuppressesTouch(
    _In_ PINPUT_DEVICE_INFO TouchDevice,
    _In_ USHORT LinkCollection,
    _In_ LONG RawX,
    _In_ LONG RawY)
{
    ICTL_COMPONENT AxisX;
    ICTL_COMPONENT AxisY;
    PICTL_DEVICE Device;
    POINT Contact;
    LONG Unused;
    ULONG Index;
    BOOLEAN Mapped = FALSE;

    for (Index = 0; Index < ICTL_MAX_DEVICES; Index++)
    {
        Device = gIctl.Devices[Index];
        if (!Device || Device->Digitizer != TouchDevice || !Device->Deadzone.Created || !Device->Deadzone.Active)
            continue;

        if (!Mapped)
        {
            if (!IctlTouchAxis(&TouchDevice->Hid, LinkCollection, ICTL_USAGE_X, &AxisX) ||
                !IctlTouchAxis(&TouchDevice->Hid, LinkCollection, ICTL_USAGE_Y, &AxisY))
            {
                return FALSE;
            }

            IctlMapPosition(&AxisX, RawX, 1, &Unused, &Contact.x);
            IctlMapPosition(&AxisY, RawY, 1, &Unused, &Contact.y);
            Mapped = TRUE;
        }

        if (IctlInDeadzone(&Device->Deadzone, Contact))
            return TRUE;
    }

    return FALSE;
}

/**
 * @brief Forgets a touch screen that is going away.
 */
VOID
NTAPI
UserInteractiveCtrlDigitizerGone(
    _In_ PINPUT_DEVICE_INFO DeviceInfo)
{
    PICTL_DEVICE Device;
    ULONG Index;

    for (Index = 0; Index < ICTL_MAX_DEVICES; Index++)
    {
        Device = gIctl.Devices[Index];
        if (!Device || Device->Digitizer != DeviceInfo)
            continue;

        if (Device->Deadzone.Created)
            IctlDestroyDeadzone(Device);
        Device->Digitizer = NULL;
        Device->DigitizerTries = 0;
    }
}

/* REPORTS ********************************************************************/

/**
 * @brief Reads the state of every component from one input report.
 */
static
VOID
IctlParseReport(
    _Inout_ PICTL_DEVICE Device,
    _In_reads_bytes_(Length) PCHAR Report,
    _In_ ULONG Length,
    _Out_ PICTL_SAMPLE_DATA Data)
{
    PHIDP_PREPARSED_DATA Prep = Device->PreparsedData;
    PICTL_COMPONENT Component;
    PLIST_ENTRY Entry;
    USAGE Pressed[ICTL_MAX_PRESSED];
    ULONG PressedCount;
    ULONG Index;
    ULONG Raw;
    LONG Value;
    LONG Steps;
    LONG RawX = 0;
    LONG RawY = 0;
    BOOLEAN Positioned = FALSE;
    NTSTATUS Status;

    RtlZeroMemory(Data, sizeof(*Data));

    for (Entry = Device->Components.Flink; Entry != &Device->Components; Entry = Entry->Flink)
    {
        Component = CONTAINING_RECORD(Entry, ICTL_COMPONENT, Link);
        if (Component->Constant)
            continue;

        Value = 0;
        switch (Component->Kind)
        {
            case IctlKindPosition:
                Raw = 0;
                Status = HidP_GetUsageValue(HidP_Input, Component->UsagePage, Component->LinkCollection,
                                            Component->Usage, &Raw, Prep, Report, Length);
                Value = (LONG)Raw;

                /* Off the screen the position runs out of range */
                if (Value < Component->LogicalMin || Value > Component->LogicalMax)
                    Status = HIDP_STATUS_NULL;
                break;

            case IctlKindButton:
            case IctlKindTouch:
                PressedCount = RTL_NUMBER_OF(Pressed);
                Status = HidP_GetUsages(HidP_Input, Component->UsagePage, Component->LinkCollection,
                                        Pressed, &PressedCount, Prep, Report, Length);
                for (Index = 0; NT_SUCCESS(Status) && Index < PressedCount; Index++)
                {
                    if (Pressed[Index] == Component->Usage)
                    {
                        Value = 1;
                        break;
                    }
                }
                break;

            default:
                Status = HidP_GetScaledUsageValue(HidP_Input, Component->UsagePage, Component->LinkCollection,
                                                  Component->Usage, &Value, Prep, Report, Length);
                break;
        }

        if (!NT_SUCCESS(Status))
            continue;

        switch (Component->Kind)
        {
            case IctlKindPosition:
                if (Component->UsagePage == ICTL_PAGE_GENERIC && Component->Usage == ICTL_USAGE_X)
                {
                    RawX = Value;
                    Data->State |= Component->StateBit;
                }
                else if (Component->UsagePage == ICTL_PAGE_GENERIC && Component->Usage == ICTL_USAGE_Y)
                {
                    RawY = Value;
                    Data->State |= Component->StateBit;
                }
                Positioned = TRUE;
                break;

            case IctlKindDial:
                if (Value == 0 || Component->Unit == 0 || Component->Step == 0)
                    break;

                /* Whole steps go out, the rest waits for the next report */
                Component->Pending += IctlScale(Component, Value);
                Steps = Component->Pending / Component->Step;
                Data->Rotation = Steps * Component->Step;
                Component->Pending -= Steps * Component->Step;
                break;

            case IctlKindButton:
            case IctlKindTouch:
                if (Value)
                    Data->State |= Component->StateBit;
                break;

            case IctlKindSize:
                if (Value == 0)
                    break;

                Data->State |= Component->StateBit;
                Value = IctlScale(Component, Value);
                if (Device->KindCount[IctlKindSize] == 1)
                {
                    Device->Width = Value;
                    Device->Height = Value;
                }
                else if (Component->Usage == ICTL_USAGE_WIDTH)
                {
                    Device->Width = Value;
                }
                else if (Component->Usage == ICTL_USAGE_HEIGHT)
                {
                    Device->Height = Value;
                }
                break;

            default:
                break;
        }
    }

    if (!Positioned)
        return;

    /* Without a touch screen under it the dial is not on the screen */
    if (!Device->Digitizer)
    {
        if (Device->DigitizerTries == ICTL_DIGITIZER_RETRY)
        {
            Device->DigitizerTries = 0;
            Device->Digitizer = IctlFindDigitizer(Device);
        }
        Device->DigitizerTries++;

        if (!Device->Digitizer)
        {
            Data->State &= ~ICTL_STATE_CONTACT;
            return;
        }
    }

    IctlMapPosition(Device->AxisX, RawX, UserGetSystemMetrics(SM_CXSCREEN), &Data->Screen.x, &Data->Physical.x);
    IctlMapPosition(Device->AxisY, RawY, UserGetSystemMetrics(SM_CYSCREEN), &Data->Screen.y, &Data->Physical.y);
}

/* SAMPLES ********************************************************************/

static
PICTL_SAMPLE
IctlCreateSample(
    _In_ PICTL_DEVICE Device)
{
    PICTL_MANAGER Manager = IctlManager();
    PICTL_SAMPLE Sample;

    Sample = ExAllocatePoolZero(PagedPool, sizeof(*Sample), ICTL_TAG);
    if (!Sample)
        return NULL;

    Sample->Device = Device;
    Sample->Time = EngGetTickCount32();
    Sample->Id = Manager->NextSampleId++;
    return Sample;
}

static
VOID
IctlFreeSample(
    _In_ PICTL_SAMPLE Sample)
{
    if (Sample->Report)
        ExFreePoolWithTag(Sample->Report, ICTL_TAG);
    ExFreePoolWithTag(Sample, ICTL_TAG);
}

/** @brief Drops samples nobody can ask about anymore. */
static
VOID
IctlTrimSamples(
    _Inout_ PICTL_DEVICE Device)
{
    ULONG Now = EngGetTickCount32();
    PICTL_SAMPLE Oldest;

    while (!IsListEmpty(&Device->Samples))
    {
        Oldest = CONTAINING_RECORD(Device->Samples.Blink, ICTL_SAMPLE, Link);
        if (Now - Oldest->Time < ICTL_SAMPLE_LIFETIME)
            break;

        RemoveEntryList(&Oldest->Link);
        IctlFreeSample(Oldest);
    }
}

/**
 * @brief Queues a sample just in front of an anchor, the list head or a buffered sample.
 */
static
VOID
IctlQueueSample(
    _Inout_ PICTL_DEVICE Device,
    _In_ PLIST_ENTRY Anchor,
    _In_ PICTL_SAMPLE Sample)
{
    InsertHeadList(Anchor, &Sample->Link);

    if (!Device->Buffering)
        IctlTrimSamples(Device);
}

/** @brief The sample queued right after an anchor, if any. */
static
PICTL_SAMPLE
IctlOlderSample(
    _In_ PICTL_DEVICE Device,
    _In_ PLIST_ENTRY Anchor)
{
    if (IsListEmpty(&Device->Samples) || Anchor->Flink == &Device->Samples)
        return NULL;

    return CONTAINING_RECORD(Anchor->Flink, ICTL_SAMPLE, Link);
}

static
PICTL_SAMPLE
IctlFindSample(
    _In_ PICTL_DEVICE Device,
    _In_ USHORT Id)
{
    PLIST_ENTRY Entry;
    PICTL_SAMPLE Sample;

    for (Entry = Device->Samples.Flink; Entry != &Device->Samples; Entry = Entry->Flink)
    {
        Sample = CONTAINING_RECORD(Entry, ICTL_SAMPLE, Link);
        if (Sample->Id == Id)
            return Sample;
    }

    return NULL;
}

/**
 * @brief Compares a sample with the one before it and returns the messages it makes.
 */
static
ULONG
IctlDetectEvents(
    _Inout_ PICTL_DEVICE Device,
    _In_opt_ PICTL_SAMPLE Previous,
    _Inout_ PICTL_SAMPLE Current)
{
    PICTL_SETTINGS Settings = &IctlManager()->Settings;
    PICTL_SAMPLE_DATA Now = &Current->Data;
    ULONG Changed;
    ULONG Events = 0;

    /* After a hold the accessor sees the button as the second one */
    if (Device->AltMode && Device->Accessor && (Now->State & ICTL_STATE_BUTTON))
        Now->State = (Now->State & ~ICTL_STATE_BUTTON) | ICTL_STATE_ALT_BUTTON;

    if (!Settings->AllowRotationDuringHold && (Now->State & (ICTL_STATE_BUTTON | ICTL_STATE_ALT_BUTTON)))
        Now->Rotation = 0;

    if (!Previous)
    {
        if (Now->State & ICTL_STATE_BUTTON)
            Events |= ICTL_EVENT_BUTTON_DOWN;
        if (Now->State & ICTL_STATE_ALT_BUTTON)
            Events |= ICTL_EVENT_ALT_DOWN;
        if (Now->State & ICTL_STATE_ENGAGED)
            Events |= ICTL_EVENT_ENGAGED;
        if (Now->State & ICTL_STATE_CONTACT)
            Events |= ICTL_EVENT_CONTACT_DOWN;
    }
    else
    {
        Changed = Now->State ^ Previous->Data.State;

        if (Changed & ICTL_STATE_BUTTON)
        {
            if (Now->State & ICTL_STATE_BUTTON)
            {
                Events |= ICTL_EVENT_BUTTON_DOWN;
            }
            else
            {
                Device->HoldFired = FALSE;
                Events |= ICTL_EVENT_BUTTON_UP;
            }
        }

        if (Changed & ICTL_STATE_ALT_BUTTON)
            Events |= (Now->State & ICTL_STATE_ALT_BUTTON) ? ICTL_EVENT_ALT_DOWN : ICTL_EVENT_ALT_UP;

        if (Changed & ICTL_STATE_ENGAGED)
            Events |= (Now->State & ICTL_STATE_ENGAGED) ? ICTL_EVENT_ENGAGED : ICTL_EVENT_DISENGAGED;

        if (Changed & ICTL_STATE_CONTACT)
        {
            if (Now->State & ICTL_STATE_CONTACT)
            {
                Events |= ICTL_EVENT_CONTACT_DOWN;
            }
            else
            {
                /* A lift reports where the dial last was */
                Events |= ICTL_EVENT_CONTACT_UP;
                Now->Screen = Previous->Data.Screen;
                Now->Physical = Previous->Data.Physical;
            }
        }
        else if ((Now->State & ICTL_STATE_CONTACT) &&
                 (Now->Screen.x != Previous->Data.Screen.x || Now->Screen.y != Previous->Data.Screen.y))
        {
            Events |= ICTL_EVENT_CONTACT_MOVED;
        }
    }

    if (Now->Rotation)
        Events |= ICTL_EVENT_ROTATED;

    if (Device->HoldFired)
    {
        Device->HoldFired = FALSE;
        Events |= ICTL_EVENT_HELD;
    }

    return Events & ~Settings->SuppressMessageFlags;
}

/* DEFAULT SCROLLER ***********************************************************/

static
VOID
IctlScrollerLevel(
    _Inout_ PICTL_SCROLLER Scroller,
    _In_ ULONG Level,
    _In_ BOOLEAN Force)
{
    PICTL_SETTINGS Settings = &IctlManager()->Settings;

    if (Scroller->Promotion == ICTL_PROMOTE_ZOOM)
        Level = ICTL_ZOOM_LEVEL;

    if (Scroller->Level == Level && !Force)
        return;

    Scroller->Level = Level;
    if (Settings->TicksPer120 == ICTL_DEFAULT_TICKS_PER_120)
        Scroller->TicksPer120 = Settings->Ticks[Level];
    else
        Scroller->TicksPer120 = Settings->TicksPer120;
}

static
VOID
IctlScrollerReset(
    _Inout_ PICTL_SCROLLER Scroller,
    _In_ PWND Window)
{
    PICTL_SETTINGS Settings = &IctlManager()->Settings;
    PPROCESSINFO Process = Window->head.pti->ppi;
    ULONG Step;

    /* A process that never set zoom flags zooms with Ctrl and the wheel */
    Scroller->ZoomType = Process->InteractionZoomType;
    Scroller->Modifiers = Process->InteractionModifiers;
    if (Scroller->ZoomType == ICTL_ZOOM_DEFAULT)
    {
        Scroller->ZoomType = ICTL_ZOOM_WHEEL;
        if (!Scroller->Modifiers)
            Scroller->Modifiers = ICTL_MODIFIER_CONTROL;
    }

    if (Scroller->Promotion == ICTL_PROMOTE_SCROLL)
        Step = Settings->MinWheelDelta;
    else if (Scroller->ZoomType == ICTL_ZOOM_WHEEL)
        Step = Settings->ZoomWheelDelta;
    else
        Step = Settings->ZoomKeyDelta;

    /* The process may only make the step bigger */
    Scroller->Step = max(Step, (ULONG)Process->InteractionWheelStep);
    Scroller->Speed = 0;
    Scroller->Direction = 0;
    Scroller->Accumulated = 0;
    IctlScrollerLevel(Scroller, 0, TRUE);
}

/** @brief Milliseconds on the performance counter. */
static
ULONGLONG
IctlNowMs(VOID)
{
    LARGE_INTEGER Frequency;
    LARGE_INTEGER Counter;

    Counter = KeQueryPerformanceCounter(&Frequency);
    if (Frequency.QuadPart == 0)
        return 0;

    return (ULONGLONG)Counter.QuadPart * 1000 / (ULONGLONG)Frequency.QuadPart;
}

/** @brief Maps a virtual key to its unextended scan code in the current layout. */
static
USHORT
IctlScanCode(
    _In_ USHORT Vk)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
    PKL Layout = pti ? pti->KeyboardLayout : NULL;
    PKBDTABLES Tables;
    USHORT Scan;

    if (!Layout)
        Layout = W32kGetDefaultKeyLayout();
    if (!Layout || !Layout->spkf || !Layout->spkf->pKbdTbl)
        return 0;
    Tables = Layout->spkf->pKbdTbl;

    /* The table lists modifiers by side, the left one wins */
    switch (Vk)
    {
        case VK_CONTROL:
            Vk = VK_LCONTROL;
            break;
        case VK_MENU:
            Vk = VK_LMENU;
            break;
        case VK_SHIFT:
            Vk = VK_LSHIFT;
            break;
    }

    for (Scan = 0; Scan < Tables->bMaxVSCtoVK; Scan++)
    {
        if ((Tables->pusVSCtoVK[Scan] & 0xFF) == Vk)
            return Scan;
    }

    return 0;
}

static
VOID
IctlSendKey(
    _In_ USHORT Vk,
    _In_ BOOLEAN Down)
{
    KEYBDINPUT Key;

    RtlZeroMemory(&Key, sizeof(Key));
    Key.wVk = Vk;
    Key.wScan = IctlScanCode(Vk);
    Key.dwFlags = Down ? 0 : KEYEVENTF_KEYUP;
    UserSendKeyboardInput(&Key, FALSE);
}

/** @brief Presses or releases the zoom modifiers in Ctrl, Alt, Shift order. */
static
VOID
IctlSendZoomModifiers(
    _In_ UCHAR Modifiers,
    _In_ BOOLEAN Down)
{
    if (Modifiers & ICTL_MODIFIER_CONTROL)
        IctlSendKey(VK_CONTROL, Down);
    if (Modifiers & ICTL_MODIFIER_MENU)
        IctlSendKey(VK_MENU, Down);
    if (Modifiers & ICTL_MODIFIER_SHIFT)
        IctlSendKey(VK_SHIFT, Down);
}

/**
 * @brief Sends wheel input at the center of a window without moving the cursor.
 */
static
VOID
IctlSendWheel(
    _In_ PWND Window,
    _In_ SHORT Wheel)
{
    MSG Msg;
    POINT Center;

    Center.x = Window->rcWindow.left + (Window->rcWindow.right - Window->rcWindow.left) / 2;
    Center.y = Window->rcWindow.top + (Window->rcWindow.bottom - Window->rcWindow.top) / 2;
    Center = UserDpiWindowPointToScreen(Window, Center);

    gppiInputProvider = ((PTHREADINFO)PsGetCurrentThreadWin32Thread())->ppi;

    RtlZeroMemory(&Msg, sizeof(Msg));
    Msg.message = WM_MOUSEWHEEL;
    Msg.wParam = MAKEWPARAM(UserGetMouseButtonsState(), Wheel);
    Msg.lParam = MAKELPARAM(Center.x, Center.y);
    Msg.pt = Center;
    co_MsqInsertMouseMessage(&Msg, 0, 0, TRUE);
}

/**
 * @brief Turns rotation into wheel input for the focus window, or a zoom hotkey when the process wants one.
 */
static
VOID
IctlScroll(
    _Inout_ PICTL_DEVICE Device,
    _In_ LONG Rotation,
    _In_ ULONG Promotion)
{
    PICTL_SETTINGS Settings = &IctlManager()->Settings;
    PICTL_SCROLLER Scroller = &Device->Scroller;
    ULONGLONG Now = IctlNowMs();
    ULONG Speed;
    ULONG Threshold;
    LONG Wheel = 0;
    BOOLEAN Reset;
    PWND Window;

    Scroller->Promotion = Promotion;

    if (!gpqForeground || !gpqForeground->spwndFocus)
        return;
    Window = gpqForeground->spwndFocus;

    Reset = (Now - Scroller->LastTime) > Settings->IdleTimeout;
    Scroller->LastTime = Now;
    if (Reset)
        IctlScrollerReset(Scroller, Window);

    /* Turning back starts over and drops the turn */
    if (Scroller->Direction && ((Rotation > 0) != (Scroller->Direction > 0)))
    {
        Scroller->Direction = Rotation;
        IctlScrollerReset(Scroller, Window);
        return;
    }
    Scroller->Direction = Rotation;

    /* Faster turns before this one scroll farther per degree */
    if (!Reset && Settings->IdleTimeout)
    {
        Speed = Scroller->Speed * ICTL_DEFAULT_IDLE_TIMEOUT / Settings->IdleTimeout;
        if (!Settings->ScrollSpeed[0] || Speed <= Settings->ScrollSpeed[0])
            IctlScrollerLevel(Scroller, 0, FALSE);
        else if (!Settings->ScrollSpeed[1] || Speed <= Settings->ScrollSpeed[1])
            IctlScrollerLevel(Scroller, 1, FALSE);
        else
            IctlScrollerLevel(Scroller, 2, FALSE);
        Scroller->Speed = 0;
    }
    Scroller->Speed += (ULONG)abs(Rotation);
    Scroller->Accumulated += WHEEL_DELTA * (ULONG)abs(Rotation);

    /* The turn that starts a scroll only winds up, unless wheel input may follow at once */
    if (Reset && Settings->MinWheelTimeDelta)
        return;

    Threshold = Scroller->Step * Scroller->TicksPer120;
    if (Threshold == 0)
        return;

    while (Scroller->Accumulated >= Threshold)
    {
        Wheel += Scroller->Step;
        Scroller->Accumulated -= Threshold;
    }

    if (Wheel == 0)
        return;

    if (Promotion == ICTL_PROMOTE_ZOOM)
    {
        if (Rotation <= 0)
            Wheel = -Wheel;
    }
    else if (Rotation > 0)
    {
        Wheel = -Wheel;
    }

    if (Promotion != ICTL_PROMOTE_ZOOM)
    {
        IctlSendWheel(Window, (SHORT)Wheel);
        return;
    }

    IctlSendZoomModifiers(Scroller->Modifiers, TRUE);
    if (Scroller->ZoomType == ICTL_ZOOM_WHEEL)
    {
        IctlSendWheel(Window, (SHORT)Wheel);
    }
    else
    {
        /* Keyboard zoom presses plus or minus once per step */
        IctlSendKey((Wheel < 0) ? VK_OEM_MINUS : VK_OEM_PLUS, TRUE);
        IctlSendKey((Wheel < 0) ? VK_OEM_MINUS : VK_OEM_PLUS, FALSE);
    }
    IctlSendZoomModifiers(Scroller->Modifiers, FALSE);
}

/* MESSAGES *******************************************************************/

/**
 * @brief Posts the messages of a sample to a window, or scrolls for a promoted dial.
 */
static
VOID
IctlGenerate(
    _Inout_ PICTL_SAMPLE Sample,
    _In_opt_ PWND Window,
    _In_ ULONG Promotion,
    _In_ ULONG Events)
{
    WPARAM wParam;
    LPARAM lParam = 0;
    ULONG Bit;

    Sample->Target = Window ? UserHMGetHandle(Window) : NULL;
    Sample->Promotion = Promotion;

    if (Promotion == ICTL_PROMOTE_SCROLL || Promotion == ICTL_PROMOTE_ZOOM)
    {
        if (Events & ICTL_EVENT_ROTATED)
            IctlScroll(Sample->Device, Sample->Data.Rotation, Promotion);
        return;
    }

    if (!Window)
        return;

    wParam = MAKELONG(Sample->Device->Id, Sample->Id);

    for (Bit = 0; Bit < ICTL_MESSAGE_COUNT; Bit++)
    {
        if (!(Events & (1 << Bit)))
            continue;

        switch (1 << Bit)
        {
            case ICTL_EVENT_ROTATED:
                lParam = Sample->Data.Rotation;
                break;

            case ICTL_EVENT_ALT_UP:
            case ICTL_EVENT_ALT_DOWN:
            case ICTL_EVENT_BUTTON_UP:
            case ICTL_EVENT_BUTTON_DOWN:
            case ICTL_EVENT_HELD:
                /* The button id */
                lParam = 1;
                break;

            case ICTL_EVENT_CONTACT_DOWN:
            case ICTL_EVENT_CONTACT_UP:
            case ICTL_EVENT_CONTACT_MOVED:
                lParam = (LONG)MAKELONG(Sample->Data.Screen.x, Sample->Data.Screen.y);
                break;

            default:
                break;
        }

        if (!UserPostMessage(UserHMGetHandle(Window), ICTL_MESSAGE_FIRST + Bit, wParam, lParam))
            break;
    }
}

static
BOOLEAN
IctlWindowGone(
    _In_opt_ PWND Window)
{
    return !Window || (Window->state & WNDS_DESTROYED) || (Window->state2 & WNDS2_INDESTROY);
}

/**
 * @brief Takes focus from every dial.
 */
static
VOID
IctlClearFocus(VOID)
{
    PICTL_MANAGER Manager = IctlManager();
    ULONG Index;

    for (Index = 0; Index < ICTL_MAX_DEVICES; Index++)
    {
        if (Manager->Devices[Index])
            IctlSetFocus(Manager->Devices[Index], NULL, ICTL_PROMOTE_NONE, TRUE);
    }

    Manager->Focus = NULL;
}

/**
 * @brief Moves one dial, or all of them for id 0, to a window.
 */
static
VOID
IctlFocusDevices(
    _In_ ULONG Id,
    _In_ ULONG Promotion,
    _In_opt_ PWND Window)
{
    PICTL_MANAGER Manager = IctlManager();
    ULONG Index;

    for (Index = 0; Index < ICTL_MAX_DEVICES; Index++)
    {
        if (!Manager->Devices[Index])
            continue;
        if (Id && Manager->Devices[Index]->Id != Id)
            continue;

        IctlSetFocus(Manager->Devices[Index], Window, Promotion, TRUE);
    }

    if (!Id)
    {
        Manager->Focus = Window ? UserHMGetHandle(Window) : NULL;
        Manager->Promotion = Promotion;
    }
}

/**
 * @brief Gives a window the events of a dial in Mask, adding to those it has.
 */
static
VOID
IctlSetAccessor(
    _Inout_ PICTL_DEVICE Device,
    _In_opt_ HWND Window,
    _In_ ULONG Mask)
{
    if (Device->Accessor == Window)
    {
        Device->AccessorMask |= Mask;
        return;
    }

    Device->Accessor = Window;
    Device->AccessorMask = Mask;
}

static
VOID
IctlClearAccessors(VOID)
{
    PICTL_MANAGER Manager = IctlManager();
    ULONG Index;

    for (Index = 0; Index < ICTL_MAX_DEVICES; Index++)
    {
        if (Manager->Devices[Index])
            IctlSetAccessor(Manager->Devices[Index], NULL, 0);
    }

    Manager->Accessor = NULL;
    Manager->AccessorMask = 0;
}

/**
 * @brief The window the next messages go to.
 *
 * An accessor wanting one of the events takes focus of every dial first, a focus window going away
 * drops it.
 */
static
PWND
IctlInputTarget(
    _In_ PICTL_DEVICE Device,
    _In_ ULONG Events)
{
    PWND Window;

    if (Device->Accessor && (Events & Device->AccessorMask))
    {
        Window = ValidateHwndNoErr(Device->Accessor);
        if (IctlWindowGone(Window))
            IctlClearAccessors();
        else
            IctlFocusDevices(0, ICTL_PROMOTE_NONE, Window);
    }

    if (!Device->Target)
        return NULL;

    Window = ValidateHwndNoErr(Device->Target);
    if (IctlWindowGone(Window))
    {
        IctlClearFocus();
        return NULL;
    }

    return Window;
}

/**
 * @brief Moves a dial to a new focus window and tells both windows.
 */
static
VOID
IctlSetFocus(
    _Inout_ PICTL_DEVICE Device,
    _In_opt_ PWND Window,
    _In_ ULONG Promotion,
    _In_ BOOLEAN UpdateResolution)
{
    HWND NewTarget = Window ? UserHMGetHandle(Window) : NULL;
    PLIST_ENTRY Anchor = &Device->Samples;
    PICTL_SAMPLE Previous;
    PICTL_SAMPLE Sample;
    PWND OldWindow;
    ULONG HapticsMode;
    LONG Resolution;

    /* Focus samples go in front of input still waiting for a hold */
    if (Device->Buffering && Device->BufferStart)
        Anchor = &Device->BufferStart->Link;

    if (NewTarget != Device->Target)
    {
        Previous = IctlOlderSample(Device, Anchor);
        if (!Previous || Previous->Target != NewTarget)
        {
            if (Previous)
            {
                OldWindow = Previous->Target ? ValidateHwndNoErr(Previous->Target) : NULL;
                if (OldWindow)
                    IctlGenerate(Previous, OldWindow, Device->Promotion, ICTL_EVENT_FOCUS_LOST);
            }

            Sample = IctlCreateSample(Device);
            if (Sample)
            {
                if (Previous)
                    Sample->Data = Previous->Data;

                IctlQueueSample(Device, Anchor, Sample);
                IctlGenerate(Sample, Window, Promotion, ICTL_EVENT_FOCUS_GAINED);
            }
        }

        Device->Target = NewTarget;
    }

    if (!UpdateResolution || Promotion == Device->Promotion)
        return;

    /* A promoted dial steps through freely and without haptics */
    if (Promotion == ICTL_PROMOTE_SCROLL || Promotion == ICTL_PROMOTE_ZOOM)
    {
        Resolution = 0;
        HapticsMode = 1;
    }
    else
    {
        Resolution = IctlManager()->Settings.DefaultResolution;
        HapticsMode = 0;
    }

    Device->Promotion = Promotion;
    IctlSetResolution(Device, IctlKindDial, Resolution, &HapticsMode);
}

/* PRESS AND HOLD *************************************************************/

/** @brief Arms the hold timer for the device whose hold is due first. */
static
VOID
IctlArmTimer(VOID)
{
    PICTL_MANAGER Manager = IctlManager();
    LARGE_INTEGER DueTime;
    ULONG Now = EngGetTickCount32();
    LONG Wait;
    LONG Soonest = MAXLONG;
    ULONG Index;

    if (!gInteractiveCtrlTimer)
        return;

    for (Index = 0; Index < ICTL_MAX_DEVICES; Index++)
    {
        if (!Manager->Devices[Index] || !Manager->Devices[Index]->HoldArmed)
            continue;

        Wait = (LONG)(Manager->Devices[Index]->HoldDue - Now);
        Soonest = min(Soonest, max(Wait, 0));
    }

    if (Soonest == MAXLONG)
    {
        KeCancelTimer(gInteractiveCtrlTimer);
        return;
    }

    DueTime.QuadPart = -10000LL * Soonest;
    KeSetTimer(gInteractiveCtrlTimer, DueTime, NULL);
}

/**
 * @brief Sends what was held back while a press could still become a hold.
 *
 * Events in Mask are left out, rotation that did not cancel the hold is dropped.
 */
static
VOID
IctlFlushBuffered(
    _Inout_ PICTL_DEVICE Device,
    _In_ ULONG Mask)
{
    PICTL_SAMPLE Previous;
    PICTL_SAMPLE Current;
    PLIST_ENTRY Entry;
    ULONG Events;

    if (!Device->Buffering || !Device->BufferStart)
        return;

    Previous = IctlOlderSample(Device, &Device->BufferStart->Link);
    for (Entry = &Device->BufferStart->Link; Entry != &Device->Samples; Entry = Entry->Blink)
    {
        Current = CONTAINING_RECORD(Entry, ICTL_SAMPLE, Link);
        Events = IctlDetectEvents(Device, Previous, Current) & ~Mask;
        if (Events)
            IctlGenerate(Current, IctlInputTarget(Device, Events), Device->Promotion, Events);
        Previous = Current;
    }

    Device->Buffering = FALSE;
    Device->BufferStart = NULL;
}

static
VOID
IctlDisarmHold(
    _Inout_ PICTL_DEVICE Device)
{
    Device->HoldArmed = FALSE;
    IctlArmTimer();
}

/**
 * @brief Starts or ends the wait that tells a press from a hold.
 */
static
VOID
IctlTrackHold(
    _Inout_ PICTL_DEVICE Device,
    _In_ PICTL_SAMPLE Sample,
    _In_ ULONG Events)
{
    PICTL_SETTINGS Settings = &IctlManager()->Settings;
    ULONG Mask = ICTL_EVENT_ROTATED;
    BOOLEAN Start = (Events & ICTL_EVENT_BUTTON_DOWN) != 0;
    BOOLEAN Cancel = FALSE;
    LONG Turned;

    /* Turning far enough while pressed is not a hold */
    if (Settings->AllowRotationDuringHold && (Events & ICTL_EVENT_ROTATED))
    {
        Turned = Sample->Data.Rotation;
        if (Device->HoldArmed)
        {
            Device->HoldRotation += Turned;
            Turned = Device->HoldRotation;
        }

        if ((ULONG)abs(Turned) > Settings->RotationAllowedDuringHold)
        {
            Mask = 0;
            Cancel = TRUE;
            Start = FALSE;
        }
    }

    if (Events & ICTL_EVENT_BUTTON_UP)
    {
        Cancel = TRUE;
        Start = FALSE;
    }

    if (Start)
    {
        Device->HoldRotation = 0;
        Device->Buffering = TRUE;
        Device->BufferStart = Sample;
        Device->HoldDue = EngGetTickCount32() + Settings->PressAndHoldDelay;
        Device->HoldArmed = TRUE;
        IctlArmTimer();
    }
    else if (Cancel && Device->HoldArmed)
    {
        IctlDisarmHold(Device);
        IctlFlushBuffered(Device, Mask);
    }

    if (Events & ICTL_EVENT_ALT_UP)
        Device->AltMode = FALSE;
}

/** @brief The button stayed down long enough to be a hold. */
static
VOID
IctlHoldElapsed(
    _Inout_ PICTL_DEVICE Device)
{
    /* A dial with one button lends it to the accessor as the second one until it is let go */
    if (!Device->AltButton)
        Device->AltMode = TRUE;

    Device->HoldArmed = FALSE;
    Device->HoldFired = TRUE;
    IctlFlushBuffered(Device, ICTL_EVENT_ROTATED);
    IctlPlayOnce(Device, Device->HoldOrdinal);
}

static
VOID
IctlPerformActions(
    _Inout_ PICTL_DEVICE Device,
    _In_ PICTL_SAMPLE Sample,
    _In_ ULONG Events)
{
    PICTL_SETTINGS Settings = &IctlManager()->Settings;

    IctlTrackHold(Device, Sample, Events);

    if (Events & ICTL_EVENT_ALT_DOWN)
        IctlPlayOnce(Device, Device->HoldOrdinal);

    /* Detents the device does not play itself */
    if ((Events & ICTL_EVENT_ROTATED) &&
        Device->HapticsMode == 0 &&
        Settings->HostBasedHaptics &&
        Device->Promotion == ICTL_PROMOTE_NONE)
    {
        IctlPlayOnce(Device, Device->DetentOrdinal);
    }

    if (!Device->Deadzone.Created)
        return;

    /* The resting hand moves to the other side when the user switches hands */
    if (IctlHandedness() != Device->Handedness)
    {
        IctlDestroyDeadzone(Device);
        IctlCreateDeadzone(Device);
        if (!Device->Deadzone.Created)
            return;
    }

    if ((Events & (ICTL_EVENT_CONTACT_DOWN | ICTL_EVENT_CONTACT_MOVED)) && Device->Digitizer)
        Device->Deadzone.Origin = Sample->Data.Physical;

    if ((Events & (ICTL_EVENT_CONTACT_DOWN | ICTL_EVENT_CONTACT_UP)) && Device->Digitizer)
        Device->Deadzone.Active = (Sample->Data.State & ICTL_STATE_CONTACT) != 0;
}

/* DEVICES ********************************************************************/

static
PICTL_DEVICE
IctlFindDevice(
    _In_ ULONG Id)
{
    PICTL_MANAGER Manager = IctlManager();
    ULONG Index;

    for (Index = 0; Index < ICTL_MAX_DEVICES; Index++)
    {
        if (Manager->Devices[Index] && Manager->Devices[Index]->Id == Id)
            return Manager->Devices[Index];
    }

    return NULL;
}

/**
 * @brief Builds the component list and the shape of a device from its descriptor.
 */
static
NTSTATUS
IctlDescribe(
    _Inout_ PICTL_DEVICE Device)
{
    PHIDP_CAPS Caps = &Device->Source->Hid.Caps;
    PHIDP_VALUE_CAPS ValueCaps = NULL;
    PHIDP_BUTTON_CAPS ButtonCaps = NULL;
    HIDP_VALUE_CAPS MultiplierCaps;
    PICTL_COMPONENT Component;
    PLIST_ENTRY Entry;
    PUCHAR Report;
    USHORT Count;
    USHORT Index;
    LONG Size;
    NTSTATUS Status = STATUS_SUCCESS;

    /* A controller has its application collection and at least one more */
    if (Caps->NumberLinkCollectionNodes <= 1)
        return STATUS_NOT_SUPPORTED;

    Count = Caps->NumberInputValueCaps;
    if (Count)
    {
        ValueCaps = ExAllocatePoolZero(PagedPool, Count * sizeof(*ValueCaps), ICTL_TAG);
        if (!ValueCaps)
            return STATUS_INSUFFICIENT_RESOURCES;

        if (NT_SUCCESS(HidP_GetSpecificValueCaps(HidP_Input, 0, 0, 0, ValueCaps, &Count, Device->PreparsedData)))
        {
            /* Read the multiplier once, a device may only start reporting after that */
            Index = 1;
            if (NT_SUCCESS(HidP_GetSpecificValueCaps(HidP_Feature, ICTL_PAGE_GENERIC, 0, ICTL_USAGE_RES_MULTIPLIER,
                                                     &MultiplierCaps, &Index, Device->PreparsedData)))
            {
                Report = ExAllocatePoolZero(PagedPool, Device->FeatureLength, ICTL_TAG);
                if (Report)
                {
                    Report[0] = MultiplierCaps.ReportID;
                    IctlDeviceControl(Device, IOCTL_HID_GET_FEATURE, NULL, 0, Report, Device->FeatureLength);
                    ExFreePoolWithTag(Report, ICTL_TAG);
                }
            }

            for (Index = 0; Index < Count && NT_SUCCESS(Status); Index++)
                Status = IctlAddComponent(Device, &ValueCaps[Index], NULL, &Component);
        }

        ExFreePoolWithTag(ValueCaps, ICTL_TAG);
    }

    Count = Caps->NumberInputButtonCaps;
    if (NT_SUCCESS(Status) && Count)
    {
        ButtonCaps = ExAllocatePoolZero(PagedPool, Count * sizeof(*ButtonCaps), ICTL_TAG);
        if (!ButtonCaps)
        {
            Status = STATUS_INSUFFICIENT_RESOURCES;
        }
        else
        {
            Status = HidP_GetSpecificButtonCaps(HidP_Input, 0, 0, 0, ButtonCaps, &Count, Device->PreparsedData);
            for (Index = 0; NT_SUCCESS(Status) && Index < Count; Index++)
                Status = IctlAddComponent(Device, NULL, &ButtonCaps[Index], &Component);
            ExFreePoolWithTag(ButtonCaps, ICTL_TAG);
        }
    }

    if (!NT_SUCCESS(Status))
    {
        IctlFreeComponents(Device);
        return Status;
    }

    /* The shape comes from constant width and height, a Surface Dial size otherwise */
    Device->Width = ICTL_DEFAULT_SIZE;
    Device->Height = ICTL_DEFAULT_SIZE;
    if (Device->KindCount[IctlKindSize])
    {
        Device->Width = 0;
        Device->Height = 0;
    }

    for (Entry = Device->Components.Flink; Entry != &Device->Components; Entry = Entry->Flink)
    {
        Component = CONTAINING_RECORD(Entry, ICTL_COMPONENT, Link);

        if (Component->Kind == IctlKindPosition && Component->UsagePage == ICTL_PAGE_GENERIC)
        {
            if (Component->Usage == ICTL_USAGE_X)
                Device->AxisX = Component;
            else if (Component->Usage == ICTL_USAGE_Y)
                Device->AxisY = Component;
        }

        if (Component->Kind != IctlKindSize || !Component->Constant)
            continue;

        Size = IctlScale(Component, Component->LogicalMax);
        if (Device->KindCount[IctlKindSize] == 1)
        {
            Device->Width = Size;
            Device->Height = Size;
        }
        else if (Component->Usage == ICTL_USAGE_WIDTH)
        {
            Device->Width = Size;
        }
        else if (Component->Usage == ICTL_USAGE_HEIGHT)
        {
            Device->Height = Size;
        }
    }

    if (Device->KindCount[IctlKindPosition])
        Device->Digitizer = IctlFindDigitizer(Device);

    /* It takes a dial and a button */
    if (!Device->KindCount[IctlKindDial] || !Device->KindCount[IctlKindButton])
    {
        IctlFreeComponents(Device);
        return STATUS_NOT_SUPPORTED;
    }

    return STATUS_SUCCESS;
}

static
VOID
IctlDestroyDevice(
    _In_ PICTL_DEVICE Device)
{
    PLIST_ENTRY Entry;

    if (Device->HoldArmed)
        IctlDisarmHold(Device);

    IctlSetFocus(Device, NULL, Device->Promotion, FALSE);
    IctlDestroyHaptics(Device);
    if (Device->Deadzone.Created)
        IctlDestroyDeadzone(Device);
    IctlFreeComponents(Device);

    while (!IsListEmpty(&Device->Samples))
    {
        Entry = RemoveHeadList(&Device->Samples);
        IctlFreeSample(CONTAINING_RECORD(Entry, ICTL_SAMPLE, Link));
    }

    IctlSetAccessor(Device, NULL, 0);
    ExFreePoolWithTag(Device, ICTL_TAG);
}

/**
 * @brief Gives a new device the focus and resolution all dials have now.
 */
static
NTSTATUS
IctlAttach(
    _Inout_ PICTL_DEVICE Device)
{
    PICTL_MANAGER Manager = IctlManager();
    ULONG Index;

    if (Manager->DeviceCount >= ICTL_MAX_DEVICES)
        return STATUS_INSUFFICIENT_RESOURCES;

    for (Index = 0; Index < ICTL_MAX_DEVICES; Index++)
    {
        if (Manager->Devices[Index] && Manager->Devices[Index]->Source == Device->Source)
            return STATUS_INVALID_PARAMETER;
    }

    for (Index = 0; Index < ICTL_MAX_DEVICES; Index++)
    {
        if (!Manager->Devices[Index])
            break;
    }

    Manager->Devices[Index] = Device;
    Manager->DeviceCount++;

    IctlSetAccessor(Device, Manager->Accessor, Manager->AccessorMask);
    IctlSetFocus(Device, Manager->Focus ? ValidateHwndNoErr(Manager->Focus) : NULL, Manager->Promotion, TRUE);
    if (Manager->Promotion == ICTL_PROMOTE_NONE)
        IctlSetResolution(Device, IctlKindDial, Manager->Resolution, &Manager->HapticsMode);

    return STATUS_SUCCESS;
}

/**
 * @brief Decides whether a HID collection is a radial controller and starts tracking it.
 */
BOOLEAN
NTAPI
UserInitInteractiveCtrlDevice(
    _Inout_ PINPUT_DEVICE_INFO DeviceInfo)
{
    /* Report ID 1 with the host haptics switch of the Surface Dial */
    static const UCHAR HostHapticsReport[] = { 0x01, 0x00, 0x10, 0x0E };
    PHID_DEVICE_INFO Hid = &DeviceInfo->Hid;
    PICTL_MANAGER Manager = IctlManager();
    PICTL_WAVEFORM Waveforms;
    PICTL_DEVICE Device;
    UCHAR Buffer[sizeof(HostHapticsReport)];
    ULONG Usable = 1;
    ULONG Index;
    NTSTATUS Status;

    if (Hid->Caps.UsagePage != ICTL_PAGE_GENERIC || Hid->Caps.Usage != ICTL_USAGE_MULTI_AXIS)
        return FALSE;

    if (Hid->Caps.InputReportByteLength == 0)
        return FALSE;

    Device = ExAllocatePoolZero(NonPagedPool, sizeof(*Device), ICTL_TAG);
    if (!Device)
        return FALSE;

    Device->Source = DeviceInfo;
    Device->Id = Manager->NextDeviceId++;
    Device->PreparsedData = Hid->PreparsedData;
    Device->InputLength = Hid->Caps.InputReportByteLength;
    Device->FeatureLength = Hid->Caps.FeatureReportByteLength;
    Device->HapticsMode = 1;
    Device->Handedness = ICTL_HAND_RIGHT;
    Device->HoldOrdinal = ICTL_ORDINAL_BUZZ;
    Device->DetentOrdinal = ICTL_ORDINAL_CLICK;
    InitializeListHead(&Device->Samples);
    InitializeListHead(&Device->Components);

    IctlCreateHaptics(Device);

    Status = IctlDescribe(Device);
    if (!NT_SUCCESS(Status))
    {
        ERR("Interactive control '%wZ' not usable, 0x%08lx\n", &DeviceInfo->DeviceName, Status);
        IctlDestroyHaptics(Device);
        ExFreePoolWithTag(Device, ICTL_TAG);
        return FALSE;
    }

    if (Device->Digitizer)
        IctlCreateDeadzone(Device);

    if (Manager->Settings.HostBasedHaptics)
    {
        RtlCopyMemory(Buffer, HostHapticsReport, sizeof(Buffer));
        IctlDeviceControl(Device, IOCTL_HID_SET_FEATURE, Buffer, sizeof(Buffer), NULL, 0);
    }

    /* Tell PnP the collection works as a radial controller */
    if (Device->Haptics && Device->Haptics->FileObject)
    {
        Status = IoSetDevicePropertyData(Device->Haptics->FileObject->DeviceObject, &gIctlDeviceTypeKey, 0, 0,
                                         DEVPROP_TYPE_UINT32, sizeof(Usable), &Usable);
        if (!NT_SUCCESS(Status))
            WARN("Interactive control property not set, 0x%08lx\n", Status);
    }

    /* The click plays detents, the buzz a hold */
    if (Device->Haptics && Device->Haptics->Waveforms)
    {
        Waveforms = Device->Haptics->Waveforms;
        for (Index = 0; Index < Device->Haptics->WaveformCount; Index++)
        {
            if (Waveforms[Index].Waveform == ICTL_WAVEFORM_CLICK)
            {
                Device->DetentOrdinal = Waveforms[Index].Ordinal;
                break;
            }
        }

        for (Index = 0; Index < Device->Haptics->WaveformCount; Index++)
        {
            if (Waveforms[Index].Waveform == ICTL_WAVEFORM_BUZZ)
            {
                Device->HoldOrdinal = Waveforms[Index].Ordinal;
                break;
            }
        }
    }

    Hid->ReportLength = Hid->Caps.InputReportByteLength;
    Hid->ReportBuffer = ExAllocatePoolWithTag(NonPagedPool, Hid->ReportLength, ICTL_TAG);
    if (!Hid->ReportBuffer)
    {
        IctlDestroyDevice(Device);
        return FALSE;
    }

    Status = IctlAttach(Device);
    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Hid->ReportBuffer, ICTL_TAG);
        Hid->ReportBuffer = NULL;
        IctlDestroyDevice(Device);
        return FALSE;
    }

    Hid->TouchContext = Device;
    Hid->InteractiveCtrl = TRUE;

    ERR("Interactive control '%wZ' is device %lu: %lu dials, %lu buttons, haptics %d, %lu waveforms\n",
        &DeviceInfo->DeviceName, Device->Id, Device->KindCount[IctlKindDial], Device->KindCount[IctlKindButton],
        Device->Haptics != NULL, Device->Haptics ? Device->Haptics->WaveformCount : 0);
    return TRUE;
}

VOID
NTAPI
UserCleanupInteractiveCtrlDevice(
    _Inout_ PINPUT_DEVICE_INFO DeviceInfo)
{
    PICTL_MANAGER Manager = IctlManager();
    PICTL_DEVICE Device = DeviceInfo->Hid.TouchContext;
    ULONG Index;

    if (Device)
    {
        for (Index = 0; Index < ICTL_MAX_DEVICES; Index++)
        {
            if (Manager->Devices[Index] == Device)
            {
                Manager->Devices[Index] = NULL;
                Manager->DeviceCount -= 1;
            }
        }

        IctlDestroyDevice(Device);
        IctlArmTimer();
    }

    if (DeviceInfo->Hid.ReportBuffer)
        ExFreePoolWithTag(DeviceInfo->Hid.ReportBuffer, ICTL_TAG);

    DeviceInfo->Hid.TouchContext = NULL;
    DeviceInfo->Hid.ReportBuffer = NULL;
    DeviceInfo->Hid.InteractiveCtrl = FALSE;
}

/**
 * @brief Turns input reports of a radial controller into samples and messages.
 */
VOID
NTAPI
UserProcessInteractiveCtrlReport(
    _In_ PINPUT_DEVICE_INFO DeviceInfo,
    _In_reads_bytes_(Length) PCHAR Report,
    _In_ ULONG Length)
{
    PICTL_DEVICE Device = DeviceInfo->Hid.TouchContext;
    PICTL_SAMPLE Sample = NULL;
    PICTL_SAMPLE Previous;
    PWND Target;
    ULONG Offset;
    ULONG Events;

    if (!Device || Device->InputLength == 0 || (Length % Device->InputLength) != 0)
        return;

    for (Offset = 0; Offset < Length; Offset += Device->InputLength)
    {
        if (!Sample)
        {
            Sample = IctlCreateSample(Device);
            if (!Sample)
                return;
        }

        IctlParseReport(Device, Report + Offset, Device->InputLength, &Sample->Data);
        Sample->Time = EngGetTickCount32();

        /* Usages win32k does not know stay readable through the raw report */
        if (Device->CustomUsages)
        {
            if (Sample->Report)
                ExFreePoolWithTag(Sample->Report, ICTL_TAG);
            Sample->Report = ExAllocatePoolWithTag(PagedPool, Device->InputLength, ICTL_TAG);
            Sample->ReportLength = Sample->Report ? Device->InputLength : 0;
            if (Sample->Report)
                RtlCopyMemory(Sample->Report, Report + Offset, Device->InputLength);
        }

        Previous = IctlOlderSample(Device, &Device->Samples);
        Events = IctlDetectEvents(Device, Previous, Sample);
        if (!Events)
            continue;

        Target = IctlInputTarget(Device, Events);
        IctlPerformActions(Device, Sample, Events);
        IctlQueueSample(Device, &Device->Samples, Sample);
        if (!Device->Buffering)
            IctlGenerate(Sample, Target, Device->Promotion, Events);
        Sample = NULL;
    }

    if (Sample)
        IctlFreeSample(Sample);
}

/**
 * @brief Runs on the raw input thread when a hold may be due.
 */
VOID
NTAPI
UserInteractiveCtrlTimer(VOID)
{
    PICTL_MANAGER Manager = IctlManager();
    PICTL_DEVICE Device;
    ULONG Now = EngGetTickCount32();
    ULONG Index;

    for (Index = 0; Index < ICTL_MAX_DEVICES; Index++)
    {
        Device = Manager->Devices[Index];
        if (Device && Device->HoldArmed && (LONG)(Now - Device->HoldDue) >= 0)
            IctlHoldElapsed(Device);
    }

    IctlArmTimer();
}

BOOLEAN
NTAPI
UserInitInteractiveCtrlSupport(VOID)
{
    gInteractiveCtrlTimer = ExAllocatePoolWithTag(NonPagedPool, sizeof(*gInteractiveCtrlTimer), USERTAG_SYSTEM);
    if (!gInteractiveCtrlTimer)
        return FALSE;

    KeInitializeTimerEx(gInteractiveCtrlTimer, SynchronizationTimer);
    return TRUE;
}

/* SYSTEM CALLS ***************************************************************/

/**
 * @brief Returns the state a dial message was made from.
 *
 * Id is the wParam of the message, the device in its low word and the sample in its high word.
 */
BOOL
APIENTRY
NtUserGetInteractiveControlInfo(
    _In_ UINT Id,
    _Out_writes_bytes_(28) PVOID Info)
{
    ICTL_SAMPLE_DATA Data;
    PICTL_DEVICE Device;
    PICTL_SAMPLE Sample;
    PPROCESSINFO ppi;
    PWND Window;
    BOOL Ret = FALSE;

    UserEnterShared();

    if (!Id || !Info)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Leave;
    }

    Device = IctlFindDevice(LOWORD(Id));
    Sample = Device ? IctlFindSample(Device, HIWORD(Id)) : NULL;
    if (!Sample)
        goto Leave;

    Data = Sample->Data;

    /* Only the process owning the window it went to sees the position, in its own DPI */
    Window = Sample->Target ? ValidateHwndNoErr(Sample->Target) : NULL;
    if (Window)
    {
        ppi = PsGetCurrentProcessWin32Process();
        if (!Window->head.pti || Window->head.pti->ppi != ppi)
            goto Leave;

        Data.Screen = UserDpiScreenPointToWindow(Window, Data.Screen);
    }

    _SEH2_TRY
    {
        ProbeForWrite(Info, sizeof(Data), sizeof(ULONG));
        RtlCopyMemory(Info, &Data, sizeof(Data));
        Ret = TRUE;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
    }
    _SEH2_END;

Leave:
    UserLeave();
    return Ret;
}

/**
 * @brief Describes a radial controller.
 */
BOOL
APIENTRY
NtUserGetInteractiveControlDeviceInfo(
    _In_ UINT DeviceId,
    _Out_writes_bytes_(40) PVOID Info)
{
    ICTL_DEVICE_DATA Data;
    PICTL_DEVICE Device;
    BOOL Ret = FALSE;

    UserEnterShared();

    if (!Info)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Leave;
    }

    Device = IctlFindDevice(DeviceId);
    if (!Device)
        goto Leave;

    RtlZeroMemory(&Data, sizeof(Data));
    Data.DeviceId = Device->Id;
    Data.Buttons = Device->KindCount[IctlKindButton];
    Data.Dials = Device->KindCount[IctlKindDial];
    Data.HapticsCaps = Device->Haptics ? Device->Haptics->Caps : 1;
    Data.Waveforms = Device->Haptics ? Device->Haptics->WaveformCount : 0;

    /* On a touch screen the contact size is in its pixels */
    if (Device->Digitizer)
    {
        Data.Bounds.right = IctlToPixels(Device->AxisX, Device->Width, UserGetSystemMetrics(SM_CXSCREEN));
        Data.Bounds.bottom = IctlToPixels(Device->AxisY, Device->Height, UserGetSystemMetrics(SM_CYSCREEN));
    }
    else
    {
        Data.Bounds.right = Device->Width;
        Data.Bounds.bottom = Device->Height;
    }

    _SEH2_TRY
    {
        ProbeForWrite(Info, sizeof(Data), sizeof(ULONG));
        RtlCopyMemory(Info, &Data, sizeof(Data));
        Ret = TRUE;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
    }
    _SEH2_END;

Leave:
    UserLeave();
    return Ret;
}

/**
 * @brief Lists the haptic waveforms of a radial controller.
 *
 * Bytes holds the buffer size and gets the size of the list.
 */
BOOL
APIENTRY
NtUserGetInteractiveCtrlSupportedWaveforms(
    _In_ UINT Id,
    _Out_writes_bytes_opt_(*Bytes) PVOID Waveforms,
    _Inout_ PUINT Bytes)
{
    PICTL_DEVICE Device;
    PICTL_WAVEFORM List = NULL;
    ULONG Count = 0;
    LONG Capacity = 0;
    ULONG Needed;
    BOOL Ret = FALSE;

    UserEnterShared();

    if (!Bytes)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Leave;
    }

    _SEH2_TRY
    {
        ProbeForRead(Bytes, sizeof(*Bytes), sizeof(ULONG));
        Capacity = (LONG)*Bytes;
        if (Waveforms && Capacity > 0)
            ProbeForWrite(Waveforms, Capacity, sizeof(USHORT));

        Device = IctlFindDevice((USHORT)Id);
        if (Device)
        {
            if (Device->Haptics)
            {
                List = Device->Haptics->Waveforms;
                Count = Device->Haptics->WaveformCount;
            }

            Needed = Count * (ULONG)sizeof(*List);
            if (Count >= 0xFFFFFFF)
            {
                EngSetLastError(ERROR_ARITHMETIC_OVERFLOW);
            }
            else if (Capacity > 0 && (ULONG)Capacity < Needed)
            {
                EngSetLastError(ERROR_INSUFFICIENT_BUFFER);
            }
            else
            {
                ProbeForWrite(Bytes, sizeof(*Bytes), sizeof(ULONG));
                *Bytes = Needed;
                if (Waveforms && List && Capacity > 0)
                    RtlCopyMemory(Waveforms, List, Needed);
                Ret = TRUE;
            }
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
        Ret = FALSE;
    }
    _SEH2_END;

Leave:
    UserLeave();
    return Ret;
}

/**
 * @brief Reads a usage win32k has no meaning for from the report behind a dial message.
 */
BOOL
APIENTRY
NtUserInteractiveControlQueryUsage(
    _In_ UINT Id,
    _In_ USHORT LinkCollection,
    _In_ USHORT UsagePage,
    _In_ USHORT Usage,
    _Out_ PINT Value)
{
    PICTL_DEVICE Device;
    PICTL_SAMPLE Sample;
    LONG Scaled = 0;
    NTSTATUS Status = HIDP_STATUS_USAGE_NOT_FOUND;
    BOOL Ret = FALSE;

    UserEnterShared();

    Device = IctlFindDevice(LOWORD(Id));
    Sample = Device ? IctlFindSample(Device, HIWORD(Id)) : NULL;
    if (Sample && Sample->Report)
    {
        Status = HidP_GetScaledUsageValue(HidP_Input, UsagePage, LinkCollection, Usage, &Scaled,
                                          Device->PreparsedData, (PCHAR)Sample->Report, Sample->ReportLength);
    }

    _SEH2_TRY
    {
        ProbeForWrite(Value, sizeof(*Value), sizeof(ULONG));
        if (NT_SUCCESS(Status))
        {
            *Value = Scaled;
            Ret = TRUE;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
        Ret = FALSE;
    }
    _SEH2_END;

    UserLeave();
    return Ret;
}

/**
 * @brief Plays a haptic waveform on one radial controller, or on all of them for id 0.
 */
BOOL
APIENTRY
NtUserSendInteractiveControlHapticsReport(
    _In_ UINT Id,
    _In_ UINT Size,
    _In_reads_bytes_(Size) PVOID Report)
{
    PICTL_MANAGER Manager;
    ICTL_FEEDBACK Feedback;
    USHORT DeviceId = (USHORT)Id;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Index;
    BOOL Ret = FALSE;

    UserEnterExclusive();

    if (Size != sizeof(Feedback))
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Leave;
    }

    _SEH2_TRY
    {
        ProbeForRead(Report, sizeof(Feedback), 1);
        RtlCopyMemory(&Feedback, Report, sizeof(Feedback));
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
        _SEH2_YIELD(goto Leave);
    }
    _SEH2_END;

    Manager = IctlManager();
    for (Index = 0; Index < ICTL_MAX_DEVICES; Index++)
    {
        if (!Manager->Devices[Index])
            continue;
        if (DeviceId && Manager->Devices[Index]->Id != DeviceId)
            continue;

        Status = IctlFeedback(Manager->Devices[Index], &Feedback);
    }

    Ret = NT_SUCCESS(Status);

Leave:
    UserLeave();
    return Ret;
}

/**
 * @brief Gives the window input sink focus of one radial controller, or of all of them for id 0.
 *
 * Promotion 1 scrolls and 2 zooms the foreground window instead of sending messages.
 */
BOOL
APIENTRY
NtUserSetInteractiveControlFocus(
    _In_ UINT Id,
    _In_ UINT Promotion,
    _In_opt_ HWND hWnd)
{
    PWND Window = NULL;
    BOOL Ret = FALSE;

    UserEnterExclusive();

    if (hWnd)
    {
        Window = UserGetWindowObject(hWnd);
        if (!Window)
            goto Leave;
    }

    IctlFocusDevices((USHORT)Id, Promotion, Window);
    Ret = TRUE;

Leave:
    UserLeave();
    return Ret;
}

/**
 * @brief Lets a window take one radial controller, or all of them for id 0, over while it runs in the background.
 *
 * Message is one of the dial messages, or 0 for all of them. When one of those happens the window
 * gets focus of every dial.
 */
BOOL
APIENTRY
NtUserAcquireInteractiveControlBackgroundAccess(
    _In_ UINT Id,
    _In_ UINT Message,
    _In_opt_ HWND hWnd)
{
    PICTL_MANAGER Manager;
    PWND Window = NULL;
    UINT First = ICTL_MESSAGE_FIRST;
    UINT Last = ICTL_ACCESS_LAST;
    ULONG Mask = 0;
    ULONG Index;
    BOOL Ret = FALSE;

    UserEnterExclusive();

    if (hWnd)
    {
        Window = UserGetWindowObject(hWnd);
        if (!Window)
            goto Leave;
    }

    if (Message)
    {
        if (Message < ICTL_MESSAGE_FIRST || Message > ICTL_ACCESS_LAST)
        {
            EngSetLastError(ERROR_INVALID_PARAMETER);
            goto Leave;
        }
        First = Last = Message;
    }

    for (; First <= Last; First++)
        Mask |= 1 << (First - ICTL_MESSAGE_FIRST);

    Manager = IctlManager();
    for (Index = 0; Index < ICTL_MAX_DEVICES; Index++)
    {
        if (!Manager->Devices[Index])
            continue;
        if (Id && Manager->Devices[Index]->Id != Id)
            continue;

        IctlSetAccessor(Manager->Devices[Index], hWnd, Mask);
    }

    if (!Id)
    {
        if (Manager->Accessor == hWnd)
        {
            Manager->AccessorMask |= Mask;
        }
        else
        {
            Manager->Accessor = hWnd;
            Manager->AccessorMask = Mask;
        }
    }

    Ret = TRUE;

Leave:
    UserLeave();
    return Ret;
}

/**
 * @brief Sets how a promoted radial controller zooms the calling process.
 *
 * ZoomType 2 turns zooming into wheel input with Modifiers held, any other nonzero type into the plus
 * and minus keys. A WheelStep above the configured one replaces it.
 */
BOOL
APIENTRY
NtUserSetProcessInteractionFlags(
    _In_ UCHAR ZoomType,
    _In_ UCHAR Modifiers,
    _In_ UCHAR WheelStep)
{
    PPROCESSINFO ppi;

    UserEnterExclusive();

    ppi = PsGetCurrentProcessWin32Process();
    if (ppi)
    {
        ppi->InteractionZoomType = ZoomType;
        ppi->InteractionModifiers = Modifiers;
        ppi->InteractionWheelStep = WheelStep;
    }

    UserLeave();
    return TRUE;
}

/**
 * @brief Sets the step a dial reports rotation in, in 1/100 degree.
 *
 * HapticsMode 0 lets the device play a detent each step, 1 keeps it silent.
 */
BOOL
APIENTRY
NtUserSetInteractiveCtrlRotationAngle(
    _In_ UINT Id,
    _In_ UINT Component,
    _In_ UINT HapticsMode,
    _In_ UINT Resolution,
    _In_ UINT Reserved)
{
    PICTL_MANAGER Manager;
    ULONG Mode = HapticsMode;
    ULONG Index;

    UNREFERENCED_PARAMETER(Reserved);

    UserEnterExclusive();

    if (Component < IctlKindPosition || Component > IctlKindSize)
        Component = IctlKindDial;

    Manager = IctlManager();
    for (Index = 0; Index < ICTL_MAX_DEVICES; Index++)
    {
        if (!Manager->Devices[Index])
            continue;
        if (Id && Manager->Devices[Index]->Id != Id)
            continue;

        IctlSetResolution(Manager->Devices[Index], (ICTL_KIND)Component, (LONG)Resolution, &Mode);
    }

    if (!Id && Component == IctlKindDial)
        Manager->Resolution = Resolution;

    UserLeave();
    return TRUE;
}

/* EOF */
