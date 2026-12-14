/*
 * PROJECT:     ReactOS Win32k subsystem
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Precision touchpad input
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/*
 * A precision touchpad reports finger contacts once its configuration collection
 * is switched to touchpad mode. Contacts are turned into cursor motion, clicks and
 * wheel input here, so applications only ever see mouse input from it.
 */

#include <win32k.h>
DBG_DEFAULT_CHANNEL(UserInput);

#define HID_PAGE_GENERIC            0x01
#define HID_PAGE_BUTTON             0x09
#define HID_PAGE_DIGITIZER          0x0D
#define HID_USAGE_X                 0x30
#define HID_USAGE_Y                 0x31
#define HID_USAGE_TOUCH_PAD         0x05
#define HID_USAGE_FINGER            0x22
#define HID_USAGE_TIP_SWITCH        0x42
#define HID_USAGE_CONFIDENCE        0x47
#define HID_USAGE_CONTACT_ID        0x51
#define HID_USAGE_CONTACT_COUNT     0x54
#define HID_USAGE_CONTACT_COUNT_MAX 0x55
#define HID_USAGE_SCAN_TIME         0x56

/* Length unit systems a HID value can carry */
#define HID_UNIT_CENTIMETER         0x11
#define HID_UNIT_INCH               0x13

/* Physical buttons, as the button page numbers them */
#define TOUCHPAD_CLICKPAD           0x01
#define TOUCHPAD_LEFT_BUTTON        0x02
#define TOUCHPAD_RIGHT_BUTTON       0x04

/* Mouse buttons the touchpad holds down */
#define TOUCHPAD_MOUSE_LEFT         0x01
#define TOUCHPAD_MOUSE_RIGHT        0x02

#define TOUCHPAD_MAX_CONTACTS       5
#define TOUCHPAD_MAX_DEVICES        4
#define TOUCHPAD_MAX_USAGES         32

/* Times in ms, distances in himetric (0.01 mm) */
#define TOUCHPAD_TAP_MAX_TIME           300
#define TOUCHPAD_TAP_MIN_TIME           20
#define TOUCHPAD_TAP_RADIUS             270
#define TOUCHPAD_TAP_UP_DELAY           50
#define TOUCHPAD_TAP_DRAG_UP_DELAY      215
#define TOUCHPAD_TAP_DRAG_RADIUS        1000
#define TOUCHPAD_TAP_AFTER_GESTURE      100
#define TOUCHPAD_LANDED_TOGETHER        150
#define TOUCHPAD_TWO_FINGER_SPACING     5000
#define TOUCHPAD_DRAG_RADIUS            270
#define TOUCHPAD_MOVED_RADIUS           100
#define TOUCHPAD_MOVE_MIN_AGE           50
#define TOUCHPAD_MOVE_AFTER_RELEASE     33
#define TOUCHPAD_CLICK_COUNT_WINDOW     500
#define TOUCHPAD_CLICK_COUNT_MOVE       500
#define TOUCHPAD_CONTACT_TIMEOUT        100
#define TOUCHPAD_PAN_DISTANCE           4000
#define TOUCHPAD_GESTURE_END_DELAY      100
#define TOUCHPAD_RCZ_WIDTH_PERCENT      50
#define TOUCHPAD_RCZ_HEIGHT_PERCENT     25
#define TOUCHPAD_RCZ_MIN_HEIGHT         1000

/* One mouse count is 7.5 himetric */
#define TOUCHPAD_COUNT_SCALE            100
#define TOUCHPAD_COUNT_HIMETRIC         750

/* A pan or pinch of 10 mm is one wheel notch, sent in thirds of a notch */
#define TOUCHPAD_NOTCH_HIMETRIC         1000
#define TOUCHPAD_WHEEL_STEP             (WHEEL_DELTA / 3)

#define TOUCHPAD_CURSOR_SPEED           10

/* Contact flags */
#define CONTACT_ACTIVE          0x0001
#define CONTACT_UP              0x0002
#define CONTACT_SEEN            0x0004
#define CONTACT_TAP_CANDIDATE   0x0008
#define CONTACT_IN_TAP_GROUP    0x0010
#define CONTACT_LEFT_TAP_AREA   0x0020
#define CONTACT_CROSSED_DRAG    0x0040
#define CONTACT_MOVED           0x0080
#define CONTACT_LEFT_RCZ        0x0100
#define CONTACT_CANCELED        0x0200
#define CONTACT_TAP_DRAG        0x0400
#define CONTACT_EXCLUDED        0x0800
#define CONTACT_MOVED_CURSOR    0x1000

typedef enum _TOUCHPAD_MODE
{
    TouchpadModeIdle,
    TouchpadModeMoving,
    TouchpadModeGesture,
    TouchpadModeMultiGesture,
    TouchpadModeDrag
} TOUCHPAD_MODE;

typedef struct _TOUCHPAD_SAMPLE
{
    ULONG ContactId;
    BOOLEAN Tip;
    BOOLEAN Confident;
    POINT Point;
} TOUCHPAD_SAMPLE, *PTOUCHPAD_SAMPLE;

typedef struct _TOUCHPAD_CONTACT
{
    ULONG Flags;
    ULONG ContactId;
    ULONG DownTime;
    ULONG LastSeen;
    POINT DownPoint;
    POINT DragOrigin;
    POINT LastPoint;
    POINT Point;
} TOUCHPAD_CONTACT, *PTOUCHPAD_CONTACT;

typedef struct _TOUCHPAD_DEVICE
{
    /* Report layout */
    ULONG FingerCount;
    ULONG MaxContacts;
    USHORT Fingers[TOUCHPAD_MAX_CONTACTS];
    LONG LogicalMinX;
    LONG LogicalMaxX;
    LONG LogicalMinY;
    LONG LogicalMaxY;
    LONG Width;
    LONG Height;
    ULONG PhysicalButtons;
    RECT RightClickZone;

    /* A hybrid touchpad spreads one frame over several reports */
    ULONG Expected;
    ULONG Collected;
    ULONG FrameButtons;
    TOUCHPAD_SAMPLE Frame[TOUCHPAD_MAX_CONTACTS];

    TOUCHPAD_CONTACT Contacts[TOUCHPAD_MAX_CONTACTS];
    TOUCHPAD_MODE Mode;
    ULONG Buttons;
    ULONG HeldButtons;

    /* A tap holds its button until the timer, a tap drag until every finger lifts */
    ULONG TimerButton;
    ULONG TimerDue;
    BOOLEAN TimerAllowsDrag;
    POINT TapPoint;
    ULONG PendingUp;

    /* Clickpad press */
    ULONG ClickpadButton;
    ULONG ClickLatch;
    BOOLEAN ClickLatchRight;
    ULONG ClickTime;
    ULONG ReleaseTime;

    /* Contact driving the cursor */
    LONG Mover;
    POINT Anchor;
    POINT PrevScaled;
    BOOLEAN MotionSent;

    /* Fingers that landed together and may still be a tap */
    ULONG TapGroupStart;
    ULONG TapGroupCount;
    ULONG TapGroupLifted;
    BOOLEAN TapGroupValid;
    POINT TapGroupPoints[2];

    /* Two finger pan or pinch */
    BOOLEAN Zooming;
    POINT GestureCentroid;
    LONG GestureDistance;
    LONGLONG WheelX;
    LONGLONG WheelY;
    ULONG GestureLiftTime;
    ULONG GestureEndTime;

    LONGLONG CarryX;
    LONGLONG CarryY;
    LONG PrevSegment;
} TOUCHPAD_DEVICE, *PTOUCHPAD_DEVICE;

/* A configuration collection and the touchpad next to it, matched by device name */
typedef struct _TOUCHPAD_CONFIG
{
    BOOLEAN InUse;
    BOOLEAN HaveConfig;
    BOOLEAN Accepted;
    BOOLEAN Applied;
    WCHAR Key[128];
    UNICODE_STRING ConfigName;
    PUCHAR ModeReport;
    ULONG ModeLength;
    PUCHAR SwitchReport;
    ULONG SwitchLength;
} TOUCHPAD_CONFIG, *PTOUCHPAD_CONFIG;

PKTIMER gTouchpadTimer;

static PTOUCHPAD_DEVICE gTouchpads[TOUCHPAD_MAX_DEVICES];

/* Only the raw input thread touches the configuration table */
static TOUCHPAD_CONFIG gTouchpadConfigs[TOUCHPAD_MAX_DEVICES];

static LONG gCurveX[5];
static LONG gCurveSlope[4];
static LONG gCurveIntercept[4];
static BOOLEAN gCurveReady;

static const BOOLEAN gTapsEnabled = TRUE;
static const BOOLEAN gTwoFingerTapEnabled = TRUE;
static const BOOLEAN gTapAndDragEnabled = TRUE;
static const BOOLEAN gRightClickZoneEnabled = TRUE;

/* HELPERS ********************************************************************/

static
ULONGLONG
TouchpadDistance2(
    _In_ POINT A,
    _In_ POINT B)
{
    LONGLONG Dx = (LONGLONG)A.x - B.x;
    LONGLONG Dy = (LONGLONG)A.y - B.y;

    return (ULONGLONG)(Dx * Dx + Dy * Dy);
}

static
BOOLEAN
TouchpadWithin(
    _In_ POINT A,
    _In_ POINT B,
    _In_ LONG Radius)
{
    return TouchpadDistance2(A, B) <= (ULONGLONG)Radius * Radius;
}

static
LONG
TouchpadSqrt(
    _In_ ULONGLONG Value)
{
    ULONGLONG Root = 0;
    ULONGLONG Bit = 1ULL << 62;

    while (Bit > Value)
        Bit >>= 2;

    while (Bit != 0)
    {
        if (Value >= Root + Bit)
        {
            Value -= Root + Bit;
            Root = (Root >> 1) + Bit;
        }
        else
        {
            Root >>= 1;
        }
        Bit >>= 2;
    }

    return (LONG)Root;
}

static
BOOLEAN
TouchpadInRect(
    _In_ const RECT *Rect,
    _In_ POINT Point)
{
    return Point.x >= Rect->left && Point.x < Rect->right &&
           Point.y >= Rect->top && Point.y < Rect->bottom;
}

/**
 * @brief Builds the touchpad acceleration curve for a cursor speed and DPI.
 *
 * The control points are 16.16 fixed point, the same defaults the mouse curve starts from.
 */
static
VOID
TouchpadBuildCurve(
    _In_ ULONG Speed,
    _In_ ULONG Dpi)
{
    static const LONG BaseX[5] = { 0, 28181, 81920, 252969, 2621440 };
    static const LONG BaseY[5] = { 0, 70141, 271360, 1244160, 29081600 };
    LONGLONG SpeedScale = ((LONGLONG)Speed << 16) / 10;
    LONGLONG DpiScale = ((LONGLONG)max(Dpi, 96) << 16) / 120;
    LONGLONG Y[5];
    LONGLONG Dx;
    ULONG Index;

    for (Index = 0; Index < 5; Index++)
    {
        gCurveX[Index] = (LONG)(((LONGLONG)BaseX[Index] * 229376) >> 16);
        Y[Index] = (SpeedScale * (((LONGLONG)BaseY[Index] * DpiScale) >> 16)) >> 16;
    }

    for (Index = 0; Index < 4; Index++)
    {
        Dx = (LONGLONG)gCurveX[Index + 1] - gCurveX[Index];
        if (Dx == 0)
        {
            gCurveSlope[Index] = 0;
            gCurveIntercept[Index] = 0;
            continue;
        }

        gCurveSlope[Index] = (LONG)(((Y[Index + 1] - Y[Index]) << 16) / Dx);
        gCurveIntercept[Index] = (LONG)(Y[Index] - (((LONGLONG)gCurveX[Index] * gCurveSlope[Index]) >> 16));
    }

    gCurveReady = TRUE;
}

static
LONGLONG
TouchpadCurveGain(
    _In_ LONG Segment,
    _In_ LONGLONG Magnitude)
{
    return gCurveSlope[Segment] + (((LONGLONG)gCurveIntercept[Segment] << 16) / Magnitude);
}

/**
 * @brief Scales a motion in mouse counts by the curve, keeping the fraction for the next one.
 */
static
VOID
TouchpadAccelerate(
    _Inout_ PTOUCHPAD_DEVICE Tp,
    _Inout_ PLONG Dx,
    _Inout_ PLONG Dy)
{
    LONG AbsX = abs(*Dx);
    LONG AbsY = abs(*Dy);
    LONGLONG Magnitude;
    LONGLONG Gain;
    LONG Segment;
    LONG Out;

    if (AbsX == 0 && AbsY == 0)
        return;

    Magnitude = ((LONGLONG)max(AbsX, AbsY) << 16) + (((LONGLONG)min(AbsX, AbsY) << 16) / 2);

    for (Segment = 0; Segment < 4; Segment++)
    {
        if (Magnitude <= gCurveX[Segment])
            break;
    }
    Segment = (Segment == 0) ? 0 : Segment - 1;

    Gain = TouchpadCurveGain(Segment, Magnitude);

    /* Speeding up across a control point blends with the slower segment */
    if (Tp->PrevSegment >= 0 && Tp->PrevSegment < Segment)
        Gain = (Gain + TouchpadCurveGain(Tp->PrevSegment, Magnitude)) / 2;
    Tp->PrevSegment = Segment;

    Tp->CarryX += Gain * *Dx;
    Out = (LONG)(Tp->CarryX / 65536);
    Tp->CarryX -= (LONGLONG)Out * 65536;
    *Dx = Out;

    Tp->CarryY += Gain * *Dy;
    Out = (LONG)(Tp->CarryY / 65536);
    Tp->CarryY -= (LONGLONG)Out * 65536;
    *Dy = Out;
}

/* OUTPUT *********************************************************************/

static
VOID
TouchpadSendMouse(
    _In_ DWORD Flags,
    _In_ LONG Dx,
    _In_ LONG Dy,
    _In_ LONG Data)
{
    static LONG TracedSends;
    MOUSEINPUT Input;

    if (InterlockedIncrement(&TracedSends) <= 16)
        ERR("Touchpad sends mouse input 0x%lx, move %ld,%ld, data %ld\n", Flags, Dx, Dy, Data);

    RtlZeroMemory(&Input, sizeof(Input));
    Input.dx = Dx;
    Input.dy = Dy;
    Input.mouseData = (DWORD)Data;
    Input.dwFlags = Flags;
    UserSendMouseInput(&Input, FALSE);
}

static
VOID
TouchpadSendControl(
    _In_ BOOLEAN Down)
{
    KEYBDINPUT Input;

    RtlZeroMemory(&Input, sizeof(Input));
    Input.wVk = VK_LCONTROL;
    Input.wScan = 0x1D;
    Input.dwFlags = Down ? 0 : KEYEVENTF_KEYUP;
    UserSendKeyboardInput(&Input, FALSE);
}

static
VOID
TouchpadButtonDown(
    _Inout_ PTOUCHPAD_DEVICE Tp,
    _In_ ULONG Button)
{
    if (Tp->HeldButtons & Button)
        return;

    Tp->HeldButtons |= Button;
    TouchpadSendMouse((Button == TOUCHPAD_MOUSE_LEFT) ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_RIGHTDOWN, 0, 0, 0);
}

static
VOID
TouchpadButtonUp(
    _Inout_ PTOUCHPAD_DEVICE Tp,
    _In_ ULONG Button)
{
    if (!(Tp->HeldButtons & Button))
        return;

    Tp->HeldButtons &= ~Button;
    TouchpadSendMouse((Button == TOUCHPAD_MOUSE_LEFT) ? MOUSEEVENTF_LEFTUP : MOUSEEVENTF_RIGHTUP, 0, 0, 0);
}

/**
 * @brief Releases a button a tap left down, whether it waits on the timer or on a tap drag.
 */
static
VOID
TouchpadFlushPendingUp(
    _Inout_ PTOUCHPAD_DEVICE Tp)
{
    if (Tp->TimerButton)
    {
        TouchpadButtonUp(Tp, Tp->TimerButton);
        Tp->TimerButton = 0;
    }

    if (Tp->PendingUp)
    {
        TouchpadButtonUp(Tp, Tp->PendingUp);
        Tp->PendingUp = 0;
    }
}

/**
 * @brief Presses a button now and releases it from the timer.
 *
 * Holding it a little longer when tap drag is allowed lets a second touch pick the drag up.
 */
static
VOID
TouchpadTimedClick(
    _Inout_ PTOUCHPAD_DEVICE Tp,
    _In_ ULONG Button,
    _In_ BOOLEAN AllowDrag,
    _In_ ULONG Now)
{
    TouchpadFlushPendingUp(Tp);
    TouchpadButtonDown(Tp, Button);

    Tp->TimerButton = Button;
    Tp->TimerAllowsDrag = AllowDrag;
    Tp->TimerDue = Now + (AllowDrag ? TOUCHPAD_TAP_DRAG_UP_DELAY : TOUCHPAD_TAP_UP_DELAY);
}

/**
 * @brief Sends the wheel input a remainder has built up, in whole steps.
 *
 * The remainder counts himetric times WHEEL_DELTA, so nothing is lost to rounding.
 */
static
VOID
TouchpadEmitWheel(
    _Inout_ PLONGLONG Remainder,
    _In_ DWORD Flag)
{
    LONGLONG Units = *Remainder / TOUCHPAD_NOTCH_HIMETRIC;
    LONGLONG Send;

    if (Units > -TOUCHPAD_WHEEL_STEP && Units < TOUCHPAD_WHEEL_STEP)
        return;

    Send = Units - (Units % TOUCHPAD_WHEEL_STEP);
    *Remainder -= Send * TOUCHPAD_NOTCH_HIMETRIC;
    TouchpadSendMouse(Flag, 0, 0, (LONG)Send);
}

/* ENGINE *********************************************************************/

static
ULONG
TouchpadActiveCount(
    _In_ PTOUCHPAD_DEVICE Tp)
{
    ULONG Count = 0;
    ULONG Index;

    for (Index = 0; Index < TOUCHPAD_MAX_CONTACTS; Index++)
    {
        if ((Tp->Contacts[Index].Flags & (CONTACT_ACTIVE | CONTACT_UP)) == CONTACT_ACTIVE)
            Count++;
    }

    return Count;
}

static
PTOUCHPAD_CONTACT
TouchpadFindContact(
    _In_ PTOUCHPAD_DEVICE Tp,
    _In_ ULONG ContactId)
{
    PTOUCHPAD_CONTACT Contact;
    ULONG Index;

    for (Index = 0; Index < TOUCHPAD_MAX_CONTACTS; Index++)
    {
        Contact = &Tp->Contacts[Index];
        if ((Contact->Flags & (CONTACT_ACTIVE | CONTACT_UP)) == CONTACT_ACTIVE && Contact->ContactId == ContactId)
            return Contact;
    }

    return NULL;
}

static
VOID
TouchpadResetDragOrigins(
    _Inout_ PTOUCHPAD_DEVICE Tp)
{
    ULONG Index;

    for (Index = 0; Index < TOUCHPAD_MAX_CONTACTS; Index++)
    {
        Tp->Contacts[Index].DragOrigin = Tp->Contacts[Index].Point;
        Tp->Contacts[Index].Flags &= ~CONTACT_CROSSED_DRAG;
    }
}

/**
 * @brief Starts a new contact, or picks up a drag when it lands where a tap just was.
 */
static
VOID
TouchpadStartContact(
    _Inout_ PTOUCHPAD_DEVICE Tp,
    _Inout_ PTOUCHPAD_CONTACT Contact,
    _In_ PTOUCHPAD_SAMPLE Sample,
    _In_ ULONG Now)
{
    BOOLEAN Alone = (TouchpadActiveCount(Tp) == 0);

    RtlZeroMemory(Contact, sizeof(*Contact));
    Contact->Flags = CONTACT_ACTIVE | CONTACT_SEEN;
    Contact->ContactId = Sample->ContactId;
    Contact->DownTime = Now;
    Contact->LastSeen = Now;
    Contact->DownPoint = Sample->Point;
    Contact->DragOrigin = Sample->Point;
    Contact->LastPoint = Sample->Point;
    Contact->Point = Sample->Point;

    if ((Tp->Mode == TouchpadModeIdle || Tp->Mode == TouchpadModeMoving) && !(Tp->Buttons & TOUCHPAD_CLICKPAD))
        Contact->Flags |= CONTACT_TAP_CANDIDATE;

    /* Fingers landing together count as one tap, an old group that cannot tap any more is replaced */
    if (Alone || !Tp->TapGroupCount || Now - Tp->TapGroupStart > TOUCHPAD_TAP_MAX_TIME)
    {
        Tp->TapGroupStart = Now;
        Tp->TapGroupCount = 0;
        Tp->TapGroupLifted = 0;
        Tp->TapGroupValid = TRUE;
    }

    if (Now - Tp->TapGroupStart <= TOUCHPAD_LANDED_TOGETHER)
    {
        if (Tp->TapGroupCount < RTL_NUMBER_OF(Tp->TapGroupPoints))
            Tp->TapGroupPoints[Tp->TapGroupCount] = Sample->Point;

        Tp->TapGroupCount++;
        Contact->Flags |= CONTACT_IN_TAP_GROUP;
    }
    else
    {
        Tp->TapGroupValid = FALSE;
    }
}

/**
 * @brief Brings the contact table up to date with one frame.
 */
static
VOID
TouchpadUpdateContacts(
    _Inout_ PTOUCHPAD_DEVICE Tp,
    _In_reads_(Count) PTOUCHPAD_SAMPLE Samples,
    _In_ ULONG Count,
    _In_ ULONG Now)
{
    PTOUCHPAD_CONTACT Contact;
    PTOUCHPAD_CONTACT NewContact = NULL;
    ULONG NewCount = 0;
    ULONG Index;
    ULONG Slot;

    for (Index = 0; Index < TOUCHPAD_MAX_CONTACTS; Index++)
    {
        Tp->Contacts[Index].Flags &= ~CONTACT_SEEN;
        Tp->Contacts[Index].LastPoint = Tp->Contacts[Index].Point;
    }

    for (Index = 0; Index < Count; Index++)
    {
        Contact = TouchpadFindContact(Tp, Samples[Index].ContactId);

        /* A lifted finger and a palm both end the contact, a palm never clicks */
        if (!Samples[Index].Tip || !Samples[Index].Confident)
        {
            if (Contact)
            {
                Contact->Flags |= CONTACT_UP | CONTACT_SEEN;
                if (!Samples[Index].Confident)
                    Contact->Flags |= CONTACT_CANCELED;
            }
            continue;
        }

        if (!Contact)
        {
            for (Slot = 0; Slot < TOUCHPAD_MAX_CONTACTS; Slot++)
            {
                if (!(Tp->Contacts[Slot].Flags & CONTACT_ACTIVE))
                    break;
            }

            if (Slot == TOUCHPAD_MAX_CONTACTS)
                continue;

            Contact = &Tp->Contacts[Slot];
            TouchpadStartContact(Tp, Contact, &Samples[Index], Now);
            NewContact = Contact;
            NewCount++;
            continue;
        }

        Contact->Point = Samples[Index].Point;
        Contact->LastSeen = Now;
        Contact->Flags |= CONTACT_SEEN;
    }

    /* A contact the frame skipped is kept briefly, unless a new one shows up */
    for (Index = 0; Index < TOUCHPAD_MAX_CONTACTS; Index++)
    {
        Contact = &Tp->Contacts[Index];
        if ((Contact->Flags & (CONTACT_ACTIVE | CONTACT_UP | CONTACT_SEEN)) != CONTACT_ACTIVE)
            continue;

        /* One that timed out may still be resting on a quiet touchpad, it must not tap */
        if (Now - Contact->LastSeen > TOUCHPAD_CONTACT_TIMEOUT)
            Contact->Flags |= CONTACT_UP | CONTACT_CANCELED;
        else if (NewCount != 0)
            Contact->Flags |= CONTACT_UP;
    }

    if (NewCount != 0 && Tp->TimerButton)
    {
        if (NewCount == 1 && Tp->TimerAllowsDrag && TouchpadWithin(NewContact->Point, Tp->TapPoint, TOUCHPAD_TAP_DRAG_RADIUS))
        {
            /* The button stays down until this finger lifts */
            Tp->PendingUp = Tp->TimerButton;
            Tp->TimerButton = 0;
            NewContact->Flags |= CONTACT_TAP_DRAG;
        }
        else
        {
            TouchpadFlushPendingUp(Tp);
        }
    }

    for (Index = 0; Index < TOUCHPAD_MAX_CONTACTS; Index++)
    {
        Contact = &Tp->Contacts[Index];
        if (!(Contact->Flags & CONTACT_ACTIVE))
            continue;

        if (!TouchpadWithin(Contact->Point, Contact->DownPoint, TOUCHPAD_TAP_RADIUS))
            Contact->Flags |= CONTACT_LEFT_TAP_AREA;
        if (!TouchpadWithin(Contact->Point, Contact->DownPoint, TOUCHPAD_MOVED_RADIUS))
            Contact->Flags |= CONTACT_MOVED;
        if (!TouchpadWithin(Contact->Point, Contact->DragOrigin, TOUCHPAD_DRAG_RADIUS))
            Contact->Flags |= CONTACT_CROSSED_DRAG;
        if (!TouchpadInRect(&Tp->RightClickZone, Contact->Point))
            Contact->Flags |= CONTACT_LEFT_RCZ;
    }
}

/**
 * @brief Moves the cursor by how far a contact went from its anchor since the last frame.
 */
static
VOID
TouchpadMoveWith(
    _Inout_ PTOUCHPAD_DEVICE Tp,
    _In_ LONG Index,
    _In_ TOUCHPAD_MODE Mode)
{
    PTOUCHPAD_CONTACT Contact = &Tp->Contacts[Index];
    POINT Scaled;
    LONG Dx;
    LONG Dy;

    if (Tp->Mover != Index)
    {
        Tp->Mover = Index;
        Tp->Anchor = Contact->Point;
        Tp->PrevScaled.x = 0;
        Tp->PrevScaled.y = 0;
        Tp->Mode = Mode;
    }

    Scaled.x = (LONG)(((LONGLONG)Contact->Point.x - Tp->Anchor.x) * TOUCHPAD_COUNT_SCALE / TOUCHPAD_COUNT_HIMETRIC);
    Scaled.y = (LONG)(((LONGLONG)Contact->Point.y - Tp->Anchor.y) * TOUCHPAD_COUNT_SCALE / TOUCHPAD_COUNT_HIMETRIC);
    Dx = Scaled.x - Tp->PrevScaled.x;
    Dy = Scaled.y - Tp->PrevScaled.y;
    Tp->PrevScaled = Scaled;

    if (Dx == 0 && Dy == 0)
        return;

    TouchpadAccelerate(Tp, &Dx, &Dy);
    Contact->Flags |= CONTACT_MOVED_CURSOR;
    Tp->MotionSent = TRUE;

    if (Dx != 0 || Dy != 0)
        TouchpadSendMouse(MOUSEEVENTF_MOVE, Dx, Dy, 0);
}

static
PTOUCHPAD_CONTACT
TouchpadNewestContact(
    _In_ PTOUCHPAD_DEVICE Tp)
{
    PTOUCHPAD_CONTACT Newest = NULL;
    ULONG Index;

    for (Index = 0; Index < TOUCHPAD_MAX_CONTACTS; Index++)
    {
        PTOUCHPAD_CONTACT Contact = &Tp->Contacts[Index];

        if ((Contact->Flags & (CONTACT_ACTIVE | CONTACT_UP)) != CONTACT_ACTIVE)
            continue;
        if (!Newest || (LONG)(Contact->DownTime - Newest->DownTime) > 0)
            Newest = Contact;
    }

    return Newest;
}

/**
 * @brief Counts the fingers on a clickpad press: landed close to the newest one, never moved the cursor.
 */
static
ULONG
TouchpadCountClickFingers(
    _In_ PTOUCHPAD_DEVICE Tp,
    _In_ PTOUCHPAD_CONTACT Newest,
    _Out_writes_(2) PTOUCHPAD_CONTACT *Counted)
{
    ULONG Count = 0;
    ULONG Index;

    for (Index = 0; Index < TOUCHPAD_MAX_CONTACTS; Index++)
    {
        PTOUCHPAD_CONTACT Contact = &Tp->Contacts[Index];

        if ((Contact->Flags & (CONTACT_ACTIVE | CONTACT_UP)) != CONTACT_ACTIVE)
            continue;
        if (Contact->Flags & CONTACT_MOVED_CURSOR)
            continue;
        if (Newest->DownTime - Contact->DownTime > TOUCHPAD_CLICK_COUNT_WINDOW)
            continue;

        if (Count < 2)
            Counted[Count] = Contact;
        Count++;
    }

    return Count;
}

/**
 * @brief Clickpad presses, the right click zone, multi finger clicks and dragging with the pad pressed.
 */
static
VOID
TouchpadProcessButtons(
    _Inout_ PTOUCHPAD_DEVICE Tp,
    _In_ ULONG Buttons,
    _In_ BOOLEAN NewContact,
    _In_ ULONG Now)
{
    ULONG Pressed = Buttons & ~Tp->Buttons;
    ULONG Released = Tp->Buttons & ~Buttons;
    PTOUCHPAD_CONTACT Counted[2] = { NULL, NULL };
    PTOUCHPAD_CONTACT Newest;
    PTOUCHPAD_CONTACT Contact;
    ULONGLONG Best;
    ULONGLONG Step;
    LONG Mover;
    ULONG Count;
    ULONG Index;

    Tp->Buttons = Buttons;

    if (Pressed & TOUCHPAD_CLICKPAD)
    {
        Tp->ClickTime = Now;
        Tp->TapGroupValid = FALSE;
        Tp->Mover = -1;
        TouchpadResetDragOrigins(Tp);

        Newest = TouchpadNewestContact(Tp);
        if (gRightClickZoneEnabled && Newest &&
            TouchpadInRect(&Tp->RightClickZone, Newest->Point) &&
            TouchpadInRect(&Tp->RightClickZone, Newest->DownPoint) &&
            !(Newest->Flags & CONTACT_LEFT_RCZ))
        {
            TouchpadFlushPendingUp(Tp);
            TouchpadButtonDown(Tp, TOUCHPAD_MOUSE_RIGHT);
            Tp->ClickpadButton = TOUCHPAD_MOUSE_RIGHT;
        }
        else if (Newest && (Count = TouchpadCountClickFingers(Tp, Newest, Counted)) >= 2)
        {
            /* Two or more fingers decide on release which click this is */
            Tp->ClickLatch = Count;
            Tp->ClickLatchRight = (Count == 2 &&
                                   TouchpadWithin(Counted[0]->Point, Counted[1]->Point, TOUCHPAD_TWO_FINGER_SPACING));
        }
        else
        {
            TouchpadFlushPendingUp(Tp);
            TouchpadButtonDown(Tp, TOUCHPAD_MOUSE_LEFT);
            Tp->ClickpadButton = TOUCHPAD_MOUSE_LEFT;
        }
    }

    if (Tp->ClickLatch && (Buttons & TOUCHPAD_CLICKPAD))
    {
        BOOLEAN Drop = NewContact || (Tp->ClickLatch == 2 && Now - Tp->ClickTime >= TOUCHPAD_CLICK_COUNT_WINDOW);

        for (Index = 0; Index < TOUCHPAD_MAX_CONTACTS && !Drop; Index++)
        {
            Contact = &Tp->Contacts[Index];
            if ((Contact->Flags & (CONTACT_ACTIVE | CONTACT_UP)) == CONTACT_ACTIVE &&
                !TouchpadWithin(Contact->Point, Contact->DragOrigin, TOUCHPAD_CLICK_COUNT_MOVE))
            {
                Drop = TRUE;
            }
        }

        if (Drop)
        {
            Tp->ClickLatch = 0;
            TouchpadFlushPendingUp(Tp);
            TouchpadButtonDown(Tp, TOUCHPAD_MOUSE_LEFT);
            Tp->ClickpadButton = TOUCHPAD_MOUSE_LEFT;
        }
    }

    if (Released & TOUCHPAD_CLICKPAD)
    {
        Tp->ReleaseTime = Now;

        if (Tp->ClickLatch == 2)
            TouchpadTimedClick(Tp, Tp->ClickLatchRight ? TOUCHPAD_MOUSE_RIGHT : TOUCHPAD_MOUSE_LEFT, FALSE, Now);
        else if (Tp->ClickpadButton)
            TouchpadButtonUp(Tp, Tp->ClickpadButton);

        Tp->ClickLatch = 0;
        Tp->ClickpadButton = 0;
        Tp->Mover = -1;
        Tp->Mode = TouchpadModeIdle;
        TouchpadResetDragOrigins(Tp);
    }

    /* Separate buttons below the pad act like mouse buttons */
    if (Pressed & TOUCHPAD_LEFT_BUTTON)
        TouchpadButtonDown(Tp, TOUCHPAD_MOUSE_LEFT);
    if (Released & TOUCHPAD_LEFT_BUTTON)
        TouchpadButtonUp(Tp, TOUCHPAD_MOUSE_LEFT);
    if (Pressed & TOUCHPAD_RIGHT_BUTTON)
        TouchpadButtonDown(Tp, TOUCHPAD_MOUSE_RIGHT);
    if (Released & TOUCHPAD_RIGHT_BUTTON)
        TouchpadButtonUp(Tp, TOUCHPAD_MOUSE_RIGHT);

    /* With the pad held down, the finger that moves most drags */
    if ((Buttons & TOUCHPAD_CLICKPAD) && Tp->ClickpadButton && TouchpadActiveCount(Tp) <= 2)
    {
        Mover = -1;
        Best = 0;
        for (Index = 0; Index < TOUCHPAD_MAX_CONTACTS; Index++)
        {
            Contact = &Tp->Contacts[Index];
            if ((Contact->Flags & (CONTACT_ACTIVE | CONTACT_UP | CONTACT_CROSSED_DRAG)) !=
                (CONTACT_ACTIVE | CONTACT_CROSSED_DRAG))
            {
                continue;
            }

            if ((LONG)Index == Tp->Mover)
            {
                Mover = Index;
                break;
            }

            Step = TouchpadDistance2(Contact->Point, Contact->LastPoint);
            if (Mover < 0 || Step > Best)
            {
                Mover = Index;
                Best = Step;
            }
        }

        if (Mover >= 0)
            TouchpadMoveWith(Tp, Mover, TouchpadModeDrag);
    }
}

static
VOID
TouchpadEndGesture(
    _Inout_ PTOUCHPAD_DEVICE Tp,
    _In_ ULONG Now)
{
    ULONG Index;

    if (Tp->Zooming)
        TouchpadSendControl(FALSE);

    Tp->Zooming = FALSE;
    Tp->Mode = TouchpadModeIdle;
    Tp->Mover = -1;
    Tp->GestureLiftTime = 0;
    Tp->GestureEndTime = Now;

    /* A finger left on the pad may move the cursor from where it is now, it is no tap */
    for (Index = 0; Index < TOUCHPAD_MAX_CONTACTS; Index++)
        Tp->Contacts[Index].Flags &= ~(CONTACT_TAP_CANDIDATE | CONTACT_EXCLUDED);

    TouchpadResetDragOrigins(Tp);
}

/**
 * @brief Tells whether two contacts move the same way (pan) or apart and together (pinch).
 *
 * Pan needs a cosine of at least 0.5 between the motions, pinch at most -0.423.
 */
static
BOOLEAN
TouchpadClassifyPair(
    _In_ PTOUCHPAD_CONTACT A,
    _In_ PTOUCHPAD_CONTACT B,
    _Out_ PBOOLEAN Zoom)
{
    LONGLONG Ax = (LONGLONG)A->Point.x - A->DownPoint.x;
    LONGLONG Ay = (LONGLONG)A->Point.y - A->DownPoint.y;
    LONGLONG Bx = (LONGLONG)B->Point.x - B->DownPoint.x;
    LONGLONG By = (LONGLONG)B->Point.y - B->DownPoint.y;
    ULONGLONG LengthA = (ULONGLONG)(Ax * Ax + Ay * Ay);
    ULONGLONG LengthB = (ULONGLONG)(Bx * Bx + By * By);
    LONGLONG Dot = Ax * Bx + Ay * By;
    ULONGLONG Ratio;

    *Zoom = FALSE;

    if (LengthA == 0 || LengthB == 0)
        return FALSE;

    /* cos^2 = Dot^2 / (LengthA * LengthB), compared without overflowing */
    Ratio = ((ULONGLONG)(Dot * Dot) / LengthA) * 1000;

    if (Dot > 0)
    {
        if (!TouchpadWithin(A->DownPoint, B->DownPoint, TOUCHPAD_PAN_DISTANCE))
            return FALSE;

        return Ratio >= 250 * LengthB;
    }

    if (Dot < 0 && Ratio >= 179 * LengthB)
    {
        *Zoom = TRUE;
        return TRUE;
    }

    return FALSE;
}

static
VOID
TouchpadProcessGestures(
    _Inout_ PTOUCHPAD_DEVICE Tp,
    _In_ ULONG Now)
{
    PTOUCHPAD_CONTACT Pair[2];
    PTOUCHPAD_CONTACT Contact;
    POINT Centroid;
    BOOLEAN Zoom;
    ULONG Moved = 0;
    ULONG Fingers = 0;
    ULONG Index;
    LONG Distance;

    if (Tp->Buttons & TOUCHPAD_CLICKPAD)
        return;

    if (Tp->Mode == TouchpadModeIdle || Tp->Mode == TouchpadModeMoving)
    {
        for (Index = 0; Index < TOUCHPAD_MAX_CONTACTS; Index++)
        {
            Contact = &Tp->Contacts[Index];
            if ((Contact->Flags & (CONTACT_ACTIVE | CONTACT_UP | CONTACT_EXCLUDED | CONTACT_MOVED)) !=
                (CONTACT_ACTIVE | CONTACT_MOVED))
            {
                continue;
            }

            if (Moved < 2)
                Pair[Moved] = Contact;
            Moved++;
        }

        if (Moved < 2)
            return;

        if (Moved == 2 && !TouchpadClassifyPair(Pair[0], Pair[1], &Zoom))
            return;

        /* Every finger not part of the gesture is left out until it lifts */
        for (Index = 0; Index < TOUCHPAD_MAX_CONTACTS; Index++)
        {
            Contact = &Tp->Contacts[Index];
            if ((Contact->Flags & (CONTACT_ACTIVE | CONTACT_MOVED)) != (CONTACT_ACTIVE | CONTACT_MOVED))
                Contact->Flags |= CONTACT_EXCLUDED;
        }

        TouchpadFlushPendingUp(Tp);
        Tp->TapGroupValid = FALSE;
        Tp->Mover = -1;
        Tp->GestureLiftTime = 0;

        if (Moved > 2)
        {
            /* Three and four finger swipes belong to the shell, nothing reaches applications */
            Tp->Mode = TouchpadModeMultiGesture;
            return;
        }

        Tp->Mode = TouchpadModeGesture;
        Tp->Zooming = Zoom;
        Tp->WheelX = 0;
        Tp->WheelY = 0;
        Tp->GestureCentroid.x = (Pair[0]->Point.x + Pair[1]->Point.x) / 2;
        Tp->GestureCentroid.y = (Pair[0]->Point.y + Pair[1]->Point.y) / 2;
        Tp->GestureDistance = TouchpadSqrt(TouchpadDistance2(Pair[0]->Point, Pair[1]->Point));

        if (Zoom)
            TouchpadSendControl(TRUE);
        return;
    }

    if (Tp->Mode != TouchpadModeGesture && Tp->Mode != TouchpadModeMultiGesture)
        return;

    for (Index = 0; Index < TOUCHPAD_MAX_CONTACTS; Index++)
    {
        Contact = &Tp->Contacts[Index];
        if ((Contact->Flags & (CONTACT_ACTIVE | CONTACT_UP | CONTACT_EXCLUDED)) != CONTACT_ACTIVE)
            continue;

        if (Fingers < 2)
            Pair[Fingers] = Contact;
        Fingers++;
    }

    if (Tp->Mode == TouchpadModeMultiGesture)
    {
        if (Fingers == 0)
            TouchpadEndGesture(Tp, Now);
        return;
    }

    /* With one finger lifted the gesture holds on a moment before the cursor takes over */
    if (Fingers != 2)
    {
        if (Tp->GestureLiftTime == 0)
            Tp->GestureLiftTime = Now;

        if (Fingers == 0 || Now - Tp->GestureLiftTime >= TOUCHPAD_GESTURE_END_DELAY)
            TouchpadEndGesture(Tp, Now);
        return;
    }

    Tp->GestureLiftTime = 0;

    if (Tp->Zooming)
    {
        Distance = TouchpadSqrt(TouchpadDistance2(Pair[0]->Point, Pair[1]->Point));
        Tp->WheelY += (LONGLONG)(Distance - Tp->GestureDistance) * WHEEL_DELTA;
        Tp->GestureDistance = Distance;
        TouchpadEmitWheel(&Tp->WheelY, MOUSEEVENTF_WHEEL);
        return;
    }

    Centroid.x = (Pair[0]->Point.x + Pair[1]->Point.x) / 2;
    Centroid.y = (Pair[0]->Point.y + Pair[1]->Point.y) / 2;

    /* Content follows the fingers: moving them down scrolls up, moving them right scrolls left */
    Tp->WheelY += (LONGLONG)(Centroid.y - Tp->GestureCentroid.y) * WHEEL_DELTA;
    Tp->WheelX -= (LONGLONG)(Centroid.x - Tp->GestureCentroid.x) * WHEEL_DELTA;
    Tp->GestureCentroid = Centroid;

    TouchpadEmitWheel(&Tp->WheelY, MOUSEEVENTF_WHEEL);
    TouchpadEmitWheel(&Tp->WheelX, MOUSEEVENTF_HWHEEL);
}

static
VOID
TouchpadHandleTap(
    _Inout_ PTOUCHPAD_DEVICE Tp,
    _In_ ULONG Now)
{
    /* Fingers coming off a pan are not a tap */
    if (Tp->GestureEndTime && Tp->TapGroupStart - Tp->GestureEndTime < TOUCHPAD_TAP_AFTER_GESTURE)
        return;

    if (Tp->TapGroupCount == 1)
    {
        if (!gTapsEnabled)
            return;

        Tp->TapPoint = Tp->TapGroupPoints[0];
        TouchpadTimedClick(Tp, TOUCHPAD_MOUSE_LEFT, gTapAndDragEnabled, Now);
    }
    else if (Tp->TapGroupCount == 2)
    {
        if (!gTwoFingerTapEnabled || (Tp->HeldButtons & TOUCHPAD_MOUSE_RIGHT))
            return;

        if (!TouchpadWithin(Tp->TapGroupPoints[0], Tp->TapGroupPoints[1], TOUCHPAD_TWO_FINGER_SPACING))
            return;

        TouchpadTimedClick(Tp, TOUCHPAD_MOUSE_RIGHT, FALSE, Now);
    }
}

/**
 * @brief Taps from lifted fingers and cursor motion from the finger that moves.
 */
static
VOID
TouchpadProcessPointer(
    _Inout_ PTOUCHPAD_DEVICE Tp,
    _In_ ULONG Now)
{
    PTOUCHPAD_CONTACT Contact;
    PTOUCHPAD_CONTACT Other;
    BOOLEAN Tap;
    ULONG Held;
    ULONG Index;
    ULONG Peer;
    LONG Mover;

    if (Tp->Buttons & TOUCHPAD_CLICKPAD)
        return;
    if (Tp->Mode != TouchpadModeIdle && Tp->Mode != TouchpadModeMoving)
        return;

    for (Index = 0; Index < TOUCHPAD_MAX_CONTACTS; Index++)
    {
        Contact = &Tp->Contacts[Index];
        if ((Contact->Flags & (CONTACT_ACTIVE | CONTACT_UP | CONTACT_IN_TAP_GROUP)) !=
            (CONTACT_ACTIVE | CONTACT_UP | CONTACT_IN_TAP_GROUP))
        {
            continue;
        }

        Held = Now - Contact->DownTime;
        Tap = (Contact->Flags & CONTACT_TAP_CANDIDATE) &&
              !(Contact->Flags & (CONTACT_CANCELED | CONTACT_LEFT_TAP_AREA)) &&
              Held >= TOUCHPAD_TAP_MIN_TIME && Held <= TOUCHPAD_TAP_MAX_TIME &&
              (LONG)(Contact->DownTime - Tp->ReleaseTime) >= 0 &&
              !(Tp->Mode == TouchpadModeMoving && Tp->MotionSent);

        Contact->Flags &= ~CONTACT_IN_TAP_GROUP;

        if (!Tap)
            Tp->TapGroupValid = FALSE;
        else
            Tp->TapGroupLifted++;

        if (Tp->TapGroupValid && Tp->TapGroupCount != 0 && Tp->TapGroupLifted == Tp->TapGroupCount)
        {
            TouchpadHandleTap(Tp, Now);
            Tp->TapGroupCount = 0;
        }
    }

    if (Tp->Mover >= 0 &&
        (Tp->Contacts[Tp->Mover].Flags & (CONTACT_ACTIVE | CONTACT_UP)) == CONTACT_ACTIVE)
    {
        TouchpadMoveWith(Tp, Tp->Mover, TouchpadModeMoving);
        return;
    }

    Tp->Mover = -1;
    Mover = -1;

    for (Index = 0; Index < TOUCHPAD_MAX_CONTACTS && Mover < 0; Index++)
    {
        Contact = &Tp->Contacts[Index];
        if ((Contact->Flags & (CONTACT_ACTIVE | CONTACT_UP | CONTACT_EXCLUDED | CONTACT_CROSSED_DRAG)) !=
            (CONTACT_ACTIVE | CONTACT_CROSSED_DRAG))
        {
            continue;
        }

        if (Now - Contact->DownTime < TOUCHPAD_MOVE_MIN_AGE || Now - Tp->ReleaseTime < TOUCHPAD_MOVE_AFTER_RELEASE)
            continue;

        /* Another finger on the move too is a gesture forming, a still one is resting */
        for (Peer = 0; Peer < TOUCHPAD_MAX_CONTACTS; Peer++)
        {
            Other = &Tp->Contacts[Peer];
            if (Peer != Index &&
                (Other->Flags & (CONTACT_ACTIVE | CONTACT_UP | CONTACT_EXCLUDED | CONTACT_MOVED)) ==
                (CONTACT_ACTIVE | CONTACT_MOVED))
            {
                break;
            }
        }

        if (Peer == TOUCHPAD_MAX_CONTACTS)
            Mover = Index;
    }

    if (Mover < 0)
        return;

    /* The cursor moving ends a pending tap, a tap drag keeps its button */
    if (!(Tp->Contacts[Mover].Flags & CONTACT_TAP_DRAG) && Tp->TimerButton)
    {
        TouchpadButtonUp(Tp, Tp->TimerButton);
        Tp->TimerButton = 0;
    }

    TouchpadMoveWith(Tp, Mover, TouchpadModeMoving);
}

static
VOID
TouchpadFinishFrame(
    _Inout_ PTOUCHPAD_DEVICE Tp,
    _In_ ULONG Now)
{
    ULONG Index;

    for (Index = 0; Index < TOUCHPAD_MAX_CONTACTS; Index++)
    {
        if (!(Tp->Contacts[Index].Flags & CONTACT_UP))
            continue;

        RtlZeroMemory(&Tp->Contacts[Index], sizeof(Tp->Contacts[Index]));
        if (Tp->Mover == (LONG)Index)
            Tp->Mover = -1;
    }

    if (TouchpadActiveCount(Tp) != 0)
        return;

    if (Tp->Mode == TouchpadModeGesture || Tp->Mode == TouchpadModeMultiGesture)
        TouchpadEndGesture(Tp, Now);

    /* A tap drag ends with the last finger */
    if (Tp->PendingUp)
    {
        TouchpadButtonUp(Tp, Tp->PendingUp);
        Tp->PendingUp = 0;
    }

    if (!(Tp->Buttons & TOUCHPAD_CLICKPAD))
        Tp->Mode = TouchpadModeIdle;

    Tp->Mover = -1;
    Tp->MotionSent = FALSE;
}

static
VOID
TouchpadProcessFrame(
    _Inout_ PTOUCHPAD_DEVICE Tp,
    _In_reads_(Count) PTOUCHPAD_SAMPLE Samples,
    _In_ ULONG Count,
    _In_ ULONG Buttons,
    _In_ ULONG Now)
{
    ULONG Before = TouchpadActiveCount(Tp);
    ULONG Index;
    BOOLEAN NewContact = FALSE;

    TouchpadUpdateContacts(Tp, Samples, Count, Now);

    for (Index = 0; Index < TOUCHPAD_MAX_CONTACTS; Index++)
    {
        if ((Tp->Contacts[Index].Flags & CONTACT_ACTIVE) && Tp->Contacts[Index].DownTime == Now &&
            TouchpadActiveCount(Tp) > Before)
        {
            NewContact = TRUE;
            break;
        }
    }

    TouchpadProcessButtons(Tp, Buttons, NewContact, Now);
    TouchpadProcessGestures(Tp, Now);
    TouchpadProcessPointer(Tp, Now);
    TouchpadFinishFrame(Tp, Now);
}

/* TIMER **********************************************************************/

/**
 * @brief Arms the touchpad timer for the earliest thing any touchpad waits on.
 */
static
VOID
TouchpadArmTimer(VOID)
{
    PTOUCHPAD_DEVICE Tp;
    LARGE_INTEGER DueTime;
    ULONG Now = EngGetTickCount32();
    LONG Wait = MAXLONG;
    ULONG Device;
    ULONG Index;

    if (!gTouchpadTimer)
        return;

    for (Device = 0; Device < TOUCHPAD_MAX_DEVICES; Device++)
    {
        Tp = gTouchpads[Device];
        if (!Tp)
            continue;

        if (Tp->TimerButton)
            Wait = min(Wait, (LONG)(Tp->TimerDue - Now));

        if (Tp->GestureLiftTime)
            Wait = min(Wait, (LONG)(Tp->GestureLiftTime + TOUCHPAD_GESTURE_END_DELAY - Now));

        for (Index = 0; Index < TOUCHPAD_MAX_CONTACTS; Index++)
        {
            if ((Tp->Contacts[Index].Flags & (CONTACT_ACTIVE | CONTACT_UP)) == CONTACT_ACTIVE)
                Wait = min(Wait, (LONG)(Tp->Contacts[Index].LastSeen + TOUCHPAD_CONTACT_TIMEOUT + 1 - Now));
        }
    }

    if (Wait == MAXLONG)
    {
        KeCancelTimer(gTouchpadTimer);
        return;
    }

    DueTime.QuadPart = -10000LL * max(Wait, 1);
    KeSetTimer(gTouchpadTimer, DueTime, NULL);
}

/**
 * @brief Runs on the raw input thread when the touchpad timer fires.
 */
VOID
NTAPI
UserTouchpadTimer(VOID)
{
    PTOUCHPAD_DEVICE Tp;
    ULONG Now = EngGetTickCount32();
    BOOLEAN Stale;
    ULONG Device;
    ULONG Index;

    for (Device = 0; Device < TOUCHPAD_MAX_DEVICES; Device++)
    {
        Tp = gTouchpads[Device];
        if (!Tp)
            continue;

        if (Tp->TimerButton && (LONG)(Now - Tp->TimerDue) >= 0)
        {
            TouchpadButtonUp(Tp, Tp->TimerButton);
            Tp->TimerButton = 0;
        }

        /* A touchpad that stopped reporting has had its fingers lifted */
        Stale = FALSE;
        for (Index = 0; Index < TOUCHPAD_MAX_CONTACTS; Index++)
        {
            if ((Tp->Contacts[Index].Flags & (CONTACT_ACTIVE | CONTACT_UP)) == CONTACT_ACTIVE &&
                Now - Tp->Contacts[Index].LastSeen > TOUCHPAD_CONTACT_TIMEOUT)
            {
                Stale = TRUE;
            }
        }

        if (Stale || (Tp->GestureLiftTime && Now - Tp->GestureLiftTime >= TOUCHPAD_GESTURE_END_DELAY))
            TouchpadProcessFrame(Tp, NULL, 0, Tp->Buttons, Now);
    }

    TouchpadArmTimer();
}

/* DEVICE *********************************************************************/

/**
 * @brief Converts a HID physical extent to himetric.
 */
static
LONG
TouchpadPhysicalExtent(
    _In_ PHIDP_VALUE_CAPS Caps)
{
    LONGLONG Extent = (LONGLONG)Caps->PhysicalMax - Caps->PhysicalMin;
    LONG Exponent = (LONG)(Caps->UnitsExp & 0xF);

    if (Exponent > 7)
        Exponent -= 16;

    if (Caps->Units == HID_UNIT_CENTIMETER)
        Extent *= 1000;
    else if (Caps->Units == HID_UNIT_INCH)
        Extent *= 2540;
    else
        return 0;

    for (; Exponent > 0; Exponent--)
        Extent *= 10;
    for (; Exponent < 0; Exponent++)
        Extent /= 10;

    if (Extent <= 0 || Extent > MAXLONG)
        return 0;

    return (LONG)Extent;
}

static
BOOLEAN
TouchpadHasButton(
    _In_ PHIDP_PREPARSED_DATA PreparsedData,
    _In_ USAGE UsagePage,
    _In_ USHORT LinkCollection,
    _In_ USAGE Usage)
{
    HIDP_BUTTON_CAPS Caps;
    USHORT Count = 1;

    return HidP_GetSpecificButtonCaps(HidP_Input, UsagePage, LinkCollection, Usage,
                                      &Caps, &Count, PreparsedData) == HIDP_STATUS_SUCCESS && Count != 0;
}

/**
 * @brief Checks a touchpad collection the way Windows does before it trusts it with contacts.
 *
 * A collection that fails stays a plain mouse.
 */
static
BOOLEAN
TouchpadDescribe(
    _In_ PHID_DEVICE_INFO Hid,
    _Out_ PTOUCHPAD_DEVICE Tp)
{
    PHIDP_LINK_COLLECTION_NODE Nodes;
    HIDP_VALUE_CAPS ValueCaps;
    ULONG NodeCount = Hid->Caps.NumberLinkCollectionNodes;
    USHORT CapsCount;
    ULONG Index;
    BOOLEAN Confidence = FALSE;
    BOOLEAN Button1;
    BOOLEAN Button2;
    BOOLEAN Button3;

    RtlZeroMemory(Tp, sizeof(*Tp));

    /* A frame needs its contact count and a scan time that runs at least to 0xFFFF */
    CapsCount = 1;
    if (HidP_GetSpecificValueCaps(HidP_Input, HID_PAGE_DIGITIZER, 0, HID_USAGE_CONTACT_COUNT,
                                  &ValueCaps, &CapsCount, Hid->PreparsedData) != HIDP_STATUS_SUCCESS)
    {
        ERR("Touchpad has no contact count\n");
        return FALSE;
    }

    CapsCount = 1;
    if (HidP_GetSpecificValueCaps(HidP_Input, HID_PAGE_DIGITIZER, 0, HID_USAGE_SCAN_TIME,
                                  &ValueCaps, &CapsCount, Hid->PreparsedData) != HIDP_STATUS_SUCCESS ||
        ValueCaps.LogicalMin < 0 || ValueCaps.LogicalMin >= ValueCaps.LogicalMax ||
        (ULONG)ValueCaps.LogicalMax < 0xFFFF)
    {
        ERR("Touchpad has no usable scan time\n");
        return FALSE;
    }

    if (NodeCount == 0)
        return FALSE;

    Nodes = ExAllocatePoolWithTag(PagedPool, NodeCount * sizeof(*Nodes), USERTAG_TOUCHINPUTINFO);
    if (!Nodes)
        return FALSE;

    if (HidP_GetLinkCollectionNodes(Nodes, &NodeCount, Hid->PreparsedData) != HIDP_STATUS_SUCCESS)
    {
        ExFreePoolWithTag(Nodes, USERTAG_TOUCHINPUTINFO);
        return FALSE;
    }

    for (Index = 0; Index < NodeCount; Index++)
    {
        if (Nodes[Index].LinkUsagePage != HID_PAGE_DIGITIZER || Nodes[Index].LinkUsage != HID_USAGE_FINGER)
            continue;

        if (Tp->FingerCount == TOUCHPAD_MAX_CONTACTS)
        {
            ERR("Touchpad reports more than %u contacts\n", TOUCHPAD_MAX_CONTACTS);
            ExFreePoolWithTag(Nodes, USERTAG_TOUCHINPUTINFO);
            return FALSE;
        }

        if (TouchpadHasButton(Hid->PreparsedData, HID_PAGE_DIGITIZER, (USHORT)Index, HID_USAGE_CONFIDENCE))
            Confidence = TRUE;

        /* The first finger sets the coordinate space for all of them */
        if (Tp->FingerCount == 0)
        {
            CapsCount = 1;
            if (HidP_GetSpecificValueCaps(HidP_Input, HID_PAGE_GENERIC, (USHORT)Index, HID_USAGE_X,
                                          &ValueCaps, &CapsCount, Hid->PreparsedData) != HIDP_STATUS_SUCCESS)
            {
                continue;
            }
            Tp->LogicalMinX = ValueCaps.LogicalMin;
            Tp->LogicalMaxX = ValueCaps.LogicalMax;
            Tp->Width = TouchpadPhysicalExtent(&ValueCaps);

            CapsCount = 1;
            if (HidP_GetSpecificValueCaps(HidP_Input, HID_PAGE_GENERIC, (USHORT)Index, HID_USAGE_Y,
                                          &ValueCaps, &CapsCount, Hid->PreparsedData) != HIDP_STATUS_SUCCESS)
            {
                continue;
            }
            Tp->LogicalMinY = ValueCaps.LogicalMin;
            Tp->LogicalMaxY = ValueCaps.LogicalMax;
            Tp->Height = TouchpadPhysicalExtent(&ValueCaps);
        }

        Tp->Fingers[Tp->FingerCount++] = (USHORT)Index;
    }

    ExFreePoolWithTag(Nodes, USERTAG_TOUCHINPUTINFO);

    if (Tp->FingerCount == 0 || Tp->LogicalMaxX <= Tp->LogicalMinX || Tp->LogicalMaxY <= Tp->LogicalMinY)
    {
        ERR("Touchpad coordinates missing or invalid\n");
        return FALSE;
    }

    if (Tp->Width == 0 || Tp->Height == 0)
    {
        ERR("Touchpad physical size unknown\n");
        return FALSE;
    }

    if (!Confidence)
    {
        ERR("Touchpad has no confidence usage\n");
        return FALSE;
    }

    /* A clickpad, a clickpad with buttons, or buttons alone */
    Button1 = TouchpadHasButton(Hid->PreparsedData, HID_PAGE_BUTTON, 0, 1);
    Button2 = TouchpadHasButton(Hid->PreparsedData, HID_PAGE_BUTTON, 0, 2);
    Button3 = TouchpadHasButton(Hid->PreparsedData, HID_PAGE_BUTTON, 0, 3);
    if (!((Button1 && Button2 == Button3) || (!Button1 && Button2 && Button3)))
    {
        ERR("Touchpad button layout %d%d%d not supported\n", Button1, Button2, Button3);
        return FALSE;
    }

    Tp->PhysicalButtons = (Button1 ? TOUCHPAD_CLICKPAD : 0) |
                          (Button2 ? TOUCHPAD_LEFT_BUTTON : 0) |
                          (Button3 ? TOUCHPAD_RIGHT_BUTTON : 0);

    /* The right click zone is the bottom right corner, never less than 10 mm high */
    Tp->RightClickZone.right = Tp->Width;
    Tp->RightClickZone.left = Tp->Width - Tp->Width * TOUCHPAD_RCZ_WIDTH_PERCENT / 100;
    Tp->RightClickZone.bottom = Tp->Height;
    Tp->RightClickZone.top = Tp->Height * (100 - TOUCHPAD_RCZ_HEIGHT_PERCENT) / 100;
    Tp->RightClickZone.top = max(0, min(Tp->RightClickZone.top, Tp->Height - TOUCHPAD_RCZ_MIN_HEIGHT));

    Tp->Mover = -1;
    Tp->PrevSegment = -1;
    return TRUE;
}

/**
 * @brief Gives the contact count a touchpad declares, at least the fingers one report carries.
 *
 * Only the declared maximum is used, the feature report itself is not read.
 */
static
ULONG
TouchpadDeclaredContacts(
    _In_ PHID_DEVICE_INFO Hid,
    _In_ ULONG FingerCount)
{
    HIDP_VALUE_CAPS Caps;
    USHORT Count = 1;

    /* A hybrid touchpad carries fewer fingers per report than it tracks */
    if (HidP_GetSpecificValueCaps(HidP_Feature, HID_PAGE_DIGITIZER, 0, HID_USAGE_CONTACT_COUNT_MAX,
                                  &Caps, &Count, Hid->PreparsedData) != HIDP_STATUS_SUCCESS ||
        Caps.LogicalMax <= (LONG)FingerCount)
    {
        return FingerCount;
    }

    return min((ULONG)Caps.LogicalMax, TOUCHPAD_MAX_CONTACTS);
}

/**
 * @brief Decides whether a HID collection is a precision touchpad and prepares it for reading.
 */
BOOLEAN
NTAPI
UserInitTouchpadDevice(
    _Inout_ PINPUT_DEVICE_INFO DeviceInfo)
{
    PHID_DEVICE_INFO Hid = &DeviceInfo->Hid;
    PTOUCHPAD_DEVICE Tp;
    ULONG Device;

    if (Hid->Caps.UsagePage != HID_PAGE_DIGITIZER || Hid->Caps.Usage != HID_USAGE_TOUCH_PAD)
        return FALSE;

    /* Taps release their button from the timer, without it a tap would stay down */
    if (Hid->Caps.InputReportByteLength == 0 || !gTouchpadTimer)
        return FALSE;

    for (Device = 0; Device < TOUCHPAD_MAX_DEVICES; Device++)
    {
        if (!gTouchpads[Device])
            break;
    }

    if (Device == TOUCHPAD_MAX_DEVICES)
        return FALSE;

    Tp = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Tp), USERTAG_TOUCHINPUTINFO);
    if (!Tp)
        return FALSE;

    if (!TouchpadDescribe(Hid, Tp))
    {
        ERR("Touchpad '%wZ' stays in mouse mode\n", &DeviceInfo->DeviceName);
        ExFreePoolWithTag(Tp, USERTAG_TOUCHINPUTINFO);
        return FALSE;
    }

    Hid->ReportLength = Hid->Caps.InputReportByteLength;
    Hid->ReportBuffer = ExAllocatePoolWithTag(NonPagedPool, Hid->ReportLength, USERTAG_TOUCHINPUTINFO);
    if (!Hid->ReportBuffer)
    {
        ExFreePoolWithTag(Tp, USERTAG_TOUCHINPUTINFO);
        return FALSE;
    }

    if (!gCurveReady)
        TouchpadBuildCurve(TOUCHPAD_CURSOR_SPEED, 96);

    Tp->MaxContacts = TouchpadDeclaredContacts(Hid, Tp->FingerCount);

    Hid->TouchContext = Tp;
    Hid->Touchpad = TRUE;
    gTouchpads[Device] = Tp;

    ERR("Touchpad '%wZ': %lu contacts, %ld x %ld himetric, buttons 0x%lx\n",
        &DeviceInfo->DeviceName, Tp->FingerCount, Tp->Width, Tp->Height, Tp->PhysicalButtons);
    return TRUE;
}

VOID
NTAPI
UserCleanupTouchpadDevice(
    _Inout_ PINPUT_DEVICE_INFO DeviceInfo)
{
    PTOUCHPAD_DEVICE Tp = DeviceInfo->Hid.TouchContext;
    ULONG Device;

    if (Tp)
    {
        /* Nothing may stay pressed once the touchpad is gone */
        if (Tp->Zooming)
            TouchpadSendControl(FALSE);
        TouchpadButtonUp(Tp, TOUCHPAD_MOUSE_LEFT);
        TouchpadButtonUp(Tp, TOUCHPAD_MOUSE_RIGHT);

        for (Device = 0; Device < TOUCHPAD_MAX_DEVICES; Device++)
        {
            if (gTouchpads[Device] == Tp)
                gTouchpads[Device] = NULL;
        }

        ExFreePoolWithTag(Tp, USERTAG_TOUCHINPUTINFO);
        TouchpadArmTimer();
    }

    if (DeviceInfo->Hid.ReportBuffer)
        ExFreePoolWithTag(DeviceInfo->Hid.ReportBuffer, USERTAG_TOUCHINPUTINFO);

    DeviceInfo->Hid.TouchContext = NULL;
    DeviceInfo->Hid.ReportBuffer = NULL;
    DeviceInfo->Hid.Touchpad = FALSE;
}

static
LONG
TouchpadScale(
    _In_ LONG Value,
    _In_ LONG Minimum,
    _In_ LONG Maximum,
    _In_ LONG Extent)
{
    if (Value <= Minimum)
        return 0;
    if (Value >= Maximum)
        return Extent;

    return (LONG)(((LONGLONG)(Value - Minimum) * Extent) / ((LONGLONG)Maximum - Minimum));
}

/**
 * @brief Parses one input report and runs the engine once its frame is complete.
 */
VOID
NTAPI
UserProcessTouchpadReport(
    _In_ PINPUT_DEVICE_INFO DeviceInfo,
    _In_reads_bytes_(Length) PCHAR Report,
    _In_ ULONG Length)
{
    PHID_DEVICE_INFO Hid = &DeviceInfo->Hid;
    PTOUCHPAD_DEVICE Tp = Hid->TouchContext;
    PTOUCHPAD_SAMPLE Sample;
    USAGE Usages[TOUCHPAD_MAX_USAGES];
    ULONG UsageCount;
    ULONG ContactCount = 0;
    ULONG Buttons = 0;
    ULONG Value;
    ULONG Index;
    ULONG Usage;
    USHORT Link;
    NTSTATUS Status;
    static LONG TracedReports;

    if (!Tp)
        return;

    Status = HidP_GetUsageValue(HidP_Input, HID_PAGE_DIGITIZER, HIDP_LINK_COLLECTION_ROOT, HID_USAGE_CONTACT_COUNT,
                                &ContactCount, Hid->PreparsedData, Report, Length);
    if (InterlockedIncrement(&TracedReports) <= 16)
    {
        ERR("Touchpad report of %lu bytes, ID %u, contact count %lu, status 0x%08lx\n",
            Length, Length ? (UCHAR)Report[0] : 0, ContactCount, Status);
    }
    if (Status != HIDP_STATUS_SUCCESS)
        return;

    /* A nonzero count starts a frame, zero continues one or carries only the buttons */
    if (ContactCount != 0 || Tp->Collected >= Tp->Expected)
    {
        UsageCount = RTL_NUMBER_OF(Usages);
        if (HidP_GetUsages(HidP_Input, HID_PAGE_BUTTON, 0, Usages, &UsageCount,
                           Hid->PreparsedData, Report, Length) == HIDP_STATUS_SUCCESS)
        {
            for (Usage = 0; Usage < UsageCount; Usage++)
            {
                if (Usages[Usage] >= 1 && Usages[Usage] <= 3)
                    Buttons |= 1 << (Usages[Usage] - 1);
            }
        }

        Tp->FrameButtons = Buttons & Tp->PhysicalButtons;
        Tp->Expected = min(ContactCount, TOUCHPAD_MAX_CONTACTS);
        Tp->Collected = 0;
    }

    for (Index = 0; Index < Tp->FingerCount && Tp->Collected < Tp->Expected; Index++)
    {
        Link = Tp->Fingers[Index];
        Sample = &Tp->Frame[Tp->Collected];

        if (HidP_GetUsageValue(HidP_Input, HID_PAGE_DIGITIZER, Link, HID_USAGE_CONTACT_ID,
                               &Value, Hid->PreparsedData, Report, Length) != HIDP_STATUS_SUCCESS)
        {
            continue;
        }
        Sample->ContactId = Value;

        Sample->Tip = FALSE;
        Sample->Confident = FALSE;
        UsageCount = RTL_NUMBER_OF(Usages);
        if (HidP_GetUsages(HidP_Input, HID_PAGE_DIGITIZER, Link, Usages, &UsageCount,
                           Hid->PreparsedData, Report, Length) == HIDP_STATUS_SUCCESS)
        {
            for (Usage = 0; Usage < UsageCount; Usage++)
            {
                if (Usages[Usage] == HID_USAGE_TIP_SWITCH)
                    Sample->Tip = TRUE;
                else if (Usages[Usage] == HID_USAGE_CONFIDENCE)
                    Sample->Confident = TRUE;
            }
        }

        if (HidP_GetUsageValue(HidP_Input, HID_PAGE_GENERIC, Link, HID_USAGE_X,
                               &Value, Hid->PreparsedData, Report, Length) != HIDP_STATUS_SUCCESS)
        {
            continue;
        }
        Sample->Point.x = TouchpadScale((LONG)Value, Tp->LogicalMinX, Tp->LogicalMaxX, Tp->Width);

        if (HidP_GetUsageValue(HidP_Input, HID_PAGE_GENERIC, Link, HID_USAGE_Y,
                               &Value, Hid->PreparsedData, Report, Length) != HIDP_STATUS_SUCCESS)
        {
            continue;
        }
        Sample->Point.y = TouchpadScale((LONG)Value, Tp->LogicalMinY, Tp->LogicalMaxY, Tp->Height);

        Tp->Collected++;
    }

    if (Tp->Collected < Tp->Expected)
        return;

    TouchpadProcessFrame(Tp, Tp->Frame, Tp->Collected, Tp->FrameButtons, EngGetTickCount32());
    Tp->Expected = 0;
    Tp->Collected = 0;
    TouchpadArmTimer();
}

/* CONFIGURATION **************************************************************/

/**
 * @brief Reduces a HID collection name to what its sibling collections share.
 *
 * "HID#VID&Col03#5&27c972a7&0002#{...}" becomes "HID#VID#5&27c972a7".
 */
static
BOOLEAN
TouchpadSiblingKey(
    _In_ PUNICODE_STRING Name,
    _Out_writes_(KeyLength) PWCHAR Key,
    _In_ ULONG KeyLength)
{
    ULONG Count = Name->Length / sizeof(WCHAR);
    ULONG Hash[3];
    ULONG Found = 0;
    ULONG Index;
    ULONG Out = 0;
    ULONG End;
    ULONG Cut;

    for (Index = 0; Index < Count && Found < RTL_NUMBER_OF(Hash); Index++)
    {
        if (Name->Buffer[Index] == L'#')
            Hash[Found++] = Index;
    }

    if (Found < 3)
        return FALSE;

    /* Bus and hardware id, without the collection number */
    End = Hash[1];
    for (Cut = Hash[0]; Cut + 4 <= End; Cut++)
    {
        if (_wcsnicmp(&Name->Buffer[Cut], L"&Col", 4) == 0)
        {
            End = Cut;
            break;
        }
    }

    for (Index = 0; Index < End && Out + 1 < KeyLength; Index++)
        Key[Out++] = towupper(Name->Buffer[Index]);

    /* Instance, without the collection index after its last '&' */
    End = Hash[2];
    for (Cut = Hash[2]; Cut > Hash[1]; Cut--)
    {
        if (Name->Buffer[Cut] == L'&')
        {
            End = Cut;
            break;
        }
    }

    for (Index = Hash[1]; Index < End && Out + 1 < KeyLength; Index++)
        Key[Out++] = towupper(Name->Buffer[Index]);

    Key[Out] = UNICODE_NULL;
    return TRUE;
}

static
PTOUCHPAD_CONFIG
TouchpadFindConfig(
    _In_ PUNICODE_STRING Name)
{
    WCHAR Key[RTL_FIELD_SIZE(TOUCHPAD_CONFIG, Key) / sizeof(WCHAR)];
    PTOUCHPAD_CONFIG Free = NULL;
    ULONG Index;

    if (!TouchpadSiblingKey(Name, Key, RTL_NUMBER_OF(Key)))
        return NULL;

    for (Index = 0; Index < RTL_NUMBER_OF(gTouchpadConfigs); Index++)
    {
        if (!gTouchpadConfigs[Index].InUse)
        {
            if (!Free)
                Free = &gTouchpadConfigs[Index];
            continue;
        }

        if (wcscmp(gTouchpadConfigs[Index].Key, Key) == 0)
            return &gTouchpadConfigs[Index];
    }

    if (Free)
    {
        RtlZeroMemory(Free, sizeof(*Free));
        Free->InUse = TRUE;
        RtlCopyMemory(Free->Key, Key, sizeof(Key));
    }

    return Free;
}

static
NTSTATUS
TouchpadSetFeature(
    _In_ PUNICODE_STRING Name,
    _In_reads_bytes_(Length) PUCHAR Report,
    _In_ ULONG Length)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK Iosb;
    HANDLE Handle;
    NTSTATUS Status;

    InitializeObjectAttributes(&ObjectAttributes, Name, OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwOpenFile(&Handle,
                        FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                        &ObjectAttributes,
                        &Iosb,
                        FILE_SHARE_READ | FILE_SHARE_WRITE,
                        FILE_SYNCHRONOUS_IO_NONALERT);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = ZwDeviceIoControlFile(Handle, NULL, NULL, NULL, &Iosb,
                                   IOCTL_HID_SET_FEATURE,
                                   Report, Length,
                                   NULL, 0);
    ObCloseHandle(Handle, KernelMode);
    return Status;
}

/**
 * @brief Switches a touchpad to reporting contacts once both of its collections are known.
 */
static
VOID
TouchpadApplyConfig(
    _Inout_ PTOUCHPAD_CONFIG Config)
{
    NTSTATUS ModeStatus;
    NTSTATUS SwitchStatus = STATUS_SUCCESS;

    if (!Config->HaveConfig || !Config->Accepted || Config->Applied)
        return;

    ModeStatus = TouchpadSetFeature(&Config->ConfigName, Config->ModeReport, Config->ModeLength);
    if (Config->SwitchReport)
        SwitchStatus = TouchpadSetFeature(&Config->ConfigName, Config->SwitchReport, Config->SwitchLength);

    Config->Applied = TRUE;
    ERR("Touchpad configuration %wZ: touchpad mode 0x%08lx, surface and button switches 0x%08lx\n",
        &Config->ConfigName, ModeStatus, SwitchStatus);
}

/**
 * @brief Records the configuration collection of a touchpad and the reports that set it up.
 *
 * Runs on the raw input thread without the user lock.
 */
VOID
NTAPI
UserTouchpadConfigArrived(
    _In_ PUNICODE_STRING Name,
    _In_reads_bytes_(ModeLength) PUCHAR ModeReport,
    _In_ ULONG ModeLength,
    _In_reads_bytes_opt_(SwitchLength) PUCHAR SwitchReport,
    _In_ ULONG SwitchLength)
{
    PTOUCHPAD_CONFIG Config = TouchpadFindConfig(Name);

    if (!Config || Config->HaveConfig)
        return;

    Config->ConfigName.Buffer = ExAllocatePoolWithTag(PagedPool, Name->Length, USERTAG_TOUCHINPUTINFO);
    Config->ModeReport = ExAllocatePoolWithTag(PagedPool, ModeLength, USERTAG_TOUCHINPUTINFO);
    if (SwitchReport)
        Config->SwitchReport = ExAllocatePoolWithTag(PagedPool, SwitchLength, USERTAG_TOUCHINPUTINFO);

    if (!Config->ConfigName.Buffer || !Config->ModeReport || (SwitchReport && !Config->SwitchReport))
    {
        if (Config->ConfigName.Buffer)
            ExFreePoolWithTag(Config->ConfigName.Buffer, USERTAG_TOUCHINPUTINFO);
        if (Config->ModeReport)
            ExFreePoolWithTag(Config->ModeReport, USERTAG_TOUCHINPUTINFO);
        if (Config->SwitchReport)
            ExFreePoolWithTag(Config->SwitchReport, USERTAG_TOUCHINPUTINFO);
        Config->ConfigName.Buffer = NULL;
        Config->ModeReport = NULL;
        Config->SwitchReport = NULL;
        return;
    }

    RtlCopyMemory(Config->ConfigName.Buffer, Name->Buffer, Name->Length);
    Config->ConfigName.Length = Name->Length;
    Config->ConfigName.MaximumLength = Name->Length;

    RtlCopyMemory(Config->ModeReport, ModeReport, ModeLength);
    Config->ModeLength = ModeLength;

    if (SwitchReport)
    {
        RtlCopyMemory(Config->SwitchReport, SwitchReport, SwitchLength);
        Config->SwitchLength = SwitchLength;
    }

    Config->HaveConfig = TRUE;
    TouchpadApplyConfig(Config);
}

/**
 * @brief Notes that a touchpad collection was accepted, so its configuration may be applied.
 *
 * Runs on the raw input thread without the user lock.
 */
VOID
NTAPI
UserTouchpadArrived(
    _In_ PUNICODE_STRING Name)
{
    PTOUCHPAD_CONFIG Config = TouchpadFindConfig(Name);

    if (!Config)
        return;

    /* The mode is sent again every time the touchpad shows up */
    Config->Accepted = TRUE;
    Config->Applied = FALSE;
    TouchpadApplyConfig(Config);
}

BOOLEAN
NTAPI
UserInitTouchpadSupport(VOID)
{
    gTouchpadTimer = ExAllocatePoolWithTag(NonPagedPool, sizeof(*gTouchpadTimer), USERTAG_SYSTEM);
    if (!gTouchpadTimer)
        return FALSE;

    KeInitializeTimerEx(gTouchpadTimer, SynchronizationTimer);
    return TRUE;
}

/**
 * @brief Sums up the precision touchpads in use, with the user lock held.
 *
 * @return The number of touchpads.
 */
ULONG
NTAPI
UserQueryTouchpads(
    _Out_ PULONG MaxContacts,
    _Out_ PULONG PhysicalButtons)
{
    PTOUCHPAD_DEVICE Tp;
    ULONG Device;
    ULONG Count = 0;

    *MaxContacts = 0;
    *PhysicalButtons = 0;

    for (Device = 0; Device < TOUCHPAD_MAX_DEVICES; Device++)
    {
        Tp = gTouchpads[Device];
        if (!Tp)
            continue;

        Count++;
        *MaxContacts = max(*MaxContacts, Tp->MaxContacts);
        *PhysicalButtons |= Tp->PhysicalButtons;
    }

    return Count;
}
