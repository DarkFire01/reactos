/*
 * PROJECT:     ReactOS Win32k subsystem
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Touch screen input and WM_TOUCH
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <win32k.h>
DBG_DEFAULT_CHANNEL(UserInput);

#define HID_PAGE_GENERIC            0x01
#define HID_PAGE_DIGITIZER          0x0D
#define HID_USAGE_X                 0x30
#define HID_USAGE_Y                 0x31
#define HID_USAGE_TOUCH_SCREEN      0x04
#define HID_USAGE_FINGER            0x22
#define HID_USAGE_IN_RANGE          0x32
#define HID_USAGE_TIP_SWITCH        0x42
#define HID_USAGE_CONTACT_ID        0x51
#define HID_USAGE_CONTACT_COUNT     0x54

/* Mouse messages promoted from touch carry this in their extra info */
#define TOUCH_PROMOTED_EXTRA_INFO   0xFF515780

#define TOUCH_MAX_CONTACTS          16
#define TOUCH_MAX_USAGES            32

typedef struct _TOUCH_FINGER_LINK
{
    USHORT LinkCollection;
    LONG MinX;
    LONG MaxX;
    LONG MinY;
    LONG MaxY;
} TOUCH_FINGER_LINK, *PTOUCH_FINGER_LINK;

typedef struct _TOUCH_SAMPLE
{
    ULONG ContactId;
    BOOLEAN Tip;
    BOOLEAN InRange;
    POINT Point;
    USHORT LinkCollection;
    PCHAR Report;
} TOUCH_SAMPLE, *PTOUCH_SAMPLE;

typedef struct _TOUCH_DEVICE
{
    ULONG FingerCount;
    TOUCH_FINGER_LINK Fingers[TOUCH_MAX_CONTACTS];

    /* Hybrid digitizers spread one frame over several reports */
    ULONG Expected;
    ULONG Collected;
    TOUCH_SAMPLE Frame[TOUCH_MAX_CONTACTS];

    /* Copy of the report each collected contact came in */
    ULONG ReportLength;
    PCHAR Reports;
} TOUCH_DEVICE, *PTOUCH_DEVICE;

typedef struct _TOUCH_CONTACT
{
    BOOLEAN Active;
    BOOLEAN Primary;
    BOOLEAN Seen;
    BOOLEAN Canceled;
    BOOLEAN New;
    BOOLEAN InRange;
    BOOLEAN InContact;
    BOOLEAN Enter;
    BOOLEAN Redirected;         /* RegisterPointerInputTarget took it, hit testing no longer moves it */
    PVOID Device;
    ULONG ContactId;
    DWORD TouchId;
    DWORD Flags;                /* TOUCHEVENTF_* of the current frame */
    POINTER_FLAGS Change;       /* POINTER_FLAG_DOWN, POINTER_FLAG_UPDATE or POINTER_FLAG_UP */
    HWND hwndTarget;
    HWND LeaveTarget;
    USHORT HitTest;
    USHORT LinkCollection;
    PCHAR Report;
    ULONG ReportLength;
    POINT Point;
    TOUCH_MASK TouchMask;
    RECT Area;
    UINT32 Orientation;
    UINT32 Pressure;
} TOUCH_CONTACT, *PTOUCH_CONTACT;

/* A HTOUCHINPUT, owned by the thread of the window it was posted to */
typedef struct _TOUCH_INPUT_OBJECT
{
    THROBJHEAD head;
    UINT Count;
    TOUCHINPUT Inputs[ANYSIZE_ARRAY];
} TOUCH_INPUT_OBJECT, *PTOUCH_INPUT_OBJECT;

static TOUCH_CONTACT gTouchContacts[TOUCH_MAX_CONTACTS];

/* Where and when the last promoted finger went down, for double taps */
static POINT gLastTapPoint;
static ULONG gLastTapTime;
static BOOLEAN gHaveLastTap;

/**
 * @brief Finds the finger collections of a touch screen and their X and Y ranges.
 */
static
BOOLEAN
TouchDescribeFingers(
    _In_ PHIDP_PREPARSED_DATA PreparsedData,
    _In_ PHIDP_CAPS Caps,
    _Out_ PTOUCH_DEVICE Touch)
{
    PHIDP_LINK_COLLECTION_NODE Nodes;
    HIDP_VALUE_CAPS ValueCaps;
    ULONG NodeCount = Caps->NumberLinkCollectionNodes;
    USHORT CapsCount;
    ULONG Index;
    PTOUCH_FINGER_LINK Finger;

    RtlZeroMemory(Touch, sizeof(*Touch));

    if (NodeCount == 0)
        return FALSE;

    Nodes = ExAllocatePoolWithTag(PagedPool, NodeCount * sizeof(*Nodes), USERTAG_TOUCHINPUTINFO);
    if (!Nodes)
        return FALSE;

    if (HidP_GetLinkCollectionNodes(Nodes, &NodeCount, PreparsedData) != HIDP_STATUS_SUCCESS)
    {
        ExFreePoolWithTag(Nodes, USERTAG_TOUCHINPUTINFO);
        return FALSE;
    }

    for (Index = 0; Index < NodeCount && Touch->FingerCount < TOUCH_MAX_CONTACTS; Index++)
    {
        if (Nodes[Index].LinkUsagePage != HID_PAGE_DIGITIZER || Nodes[Index].LinkUsage != HID_USAGE_FINGER)
            continue;

        Finger = &Touch->Fingers[Touch->FingerCount];
        Finger->LinkCollection = (USHORT)Index;

        CapsCount = 1;
        if (HidP_GetSpecificValueCaps(HidP_Input, HID_PAGE_GENERIC, (USHORT)Index, HID_USAGE_X,
                                      &ValueCaps, &CapsCount, PreparsedData) != HIDP_STATUS_SUCCESS)
            continue;
        Finger->MinX = ValueCaps.LogicalMin;
        Finger->MaxX = ValueCaps.LogicalMax;

        CapsCount = 1;
        if (HidP_GetSpecificValueCaps(HidP_Input, HID_PAGE_GENERIC, (USHORT)Index, HID_USAGE_Y,
                                      &ValueCaps, &CapsCount, PreparsedData) != HIDP_STATUS_SUCCESS)
            continue;
        Finger->MinY = ValueCaps.LogicalMin;
        Finger->MaxY = ValueCaps.LogicalMax;

        if (Finger->MaxX <= Finger->MinX || Finger->MaxY <= Finger->MinY)
            continue;

        Touch->FingerCount++;
    }

    ExFreePoolWithTag(Nodes, USERTAG_TOUCHINPUTINFO);
    return Touch->FingerCount != 0;
}

/**
 * @brief Decides whether a HID collection is a touch screen and prepares it for reading.
 */
BOOLEAN
NTAPI
UserInitTouchDevice(
    _Inout_ PINPUT_DEVICE_INFO DeviceInfo)
{
    PHID_DEVICE_INFO Hid = &DeviceInfo->Hid;
    PTOUCH_DEVICE Touch;

    if (Hid->Caps.UsagePage != HID_PAGE_DIGITIZER || Hid->Caps.Usage != HID_USAGE_TOUCH_SCREEN)
        return FALSE;

    if (Hid->Caps.InputReportByteLength == 0)
        return FALSE;

    Touch = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Touch), USERTAG_TOUCHINPUTINFO);
    if (!Touch)
        return FALSE;

    if (!TouchDescribeFingers(Hid->PreparsedData, &Hid->Caps, Touch))
    {
        ExFreePoolWithTag(Touch, USERTAG_TOUCHINPUTINFO);
        return FALSE;
    }

    Hid->ReportLength = Hid->Caps.InputReportByteLength;
    Hid->ReportBuffer = ExAllocatePoolWithTag(NonPagedPool, Hid->ReportLength, USERTAG_TOUCHINPUTINFO);
    if (!Hid->ReportBuffer)
    {
        ExFreePoolWithTag(Touch, USERTAG_TOUCHINPUTINFO);
        return FALSE;
    }

    Touch->ReportLength = Hid->ReportLength;
    Touch->Reports = ExAllocatePoolWithTag(NonPagedPool, Hid->ReportLength * TOUCH_MAX_CONTACTS, USERTAG_TOUCHINPUTINFO);
    if (!Touch->Reports)
    {
        ExFreePoolWithTag(Hid->ReportBuffer, USERTAG_TOUCHINPUTINFO);
        Hid->ReportBuffer = NULL;
        ExFreePoolWithTag(Touch, USERTAG_TOUCHINPUTINFO);
        return FALSE;
    }

    Hid->TouchContext = Touch;
    TRACE("Touch screen '%wZ' with %lu contacts\n", &DeviceInfo->DeviceName, Touch->FingerCount);
    UserPointerAddTouchScreen(DeviceInfo, Touch->Fingers[0].LinkCollection, Touch->FingerCount);
    return TRUE;
}

VOID
NTAPI
UserCleanupTouchDevice(
    _Inout_ PINPUT_DEVICE_INFO DeviceInfo)
{
    /* Contacts of a vanished device cannot end on their own */
    UserPointerRemoveDevice(DeviceInfo);
    UserTouchForgetDevice(DeviceInfo);

    if (DeviceInfo->Hid.TouchContext)
    {
        PTOUCH_DEVICE Touch = DeviceInfo->Hid.TouchContext;

        if (Touch->Reports)
            ExFreePoolWithTag(Touch->Reports, USERTAG_TOUCHINPUTINFO);
        ExFreePoolWithTag(Touch, USERTAG_TOUCHINPUTINFO);
    }
    if (DeviceInfo->Hid.ReportBuffer)
        ExFreePoolWithTag(DeviceInfo->Hid.ReportBuffer, USERTAG_TOUCHINPUTINFO);

    DeviceInfo->Hid.TouchContext = NULL;
    DeviceInfo->Hid.ReportBuffer = NULL;
}

static
LONG
TouchScale(
    _In_ LONG Value,
    _In_ LONG Minimum,
    _In_ LONG Maximum,
    _In_ LONG Pixels)
{
    if (Value <= Minimum)
        return 0;
    if (Value >= Maximum)
        return Pixels - 1;

    return (LONG)(((LONGLONG)(Value - Minimum) * Pixels) / ((LONGLONG)Maximum - Minimum + 1));
}

static
PTOUCH_CONTACT
TouchFindContact(
    _In_ PVOID DeviceInfo,
    _In_ ULONG ContactId)
{
    ULONG Index;

    for (Index = 0; Index < TOUCH_MAX_CONTACTS; Index++)
    {
        if (gTouchContacts[Index].Active &&
            gTouchContacts[Index].Device == DeviceInfo &&
            gTouchContacts[Index].ContactId == ContactId)
        {
            return &gTouchContacts[Index];
        }
    }

    return NULL;
}

static
BOOLEAN
TouchAnyActive(VOID)
{
    ULONG Index;

    for (Index = 0; Index < TOUCH_MAX_CONTACTS; Index++)
    {
        if (gTouchContacts[Index].Active)
            return TRUE;
    }

    return FALSE;
}

/* A hovering contact follows the window under it, a touching one stays where it landed */
static
VOID
TouchRetarget(
    _Inout_ PTOUCH_CONTACT Contact)
{
    USHORT HitTest = HTNOWHERE;
    HWND Under = NULL;
    PWND pwnd;

    if (Contact->Redirected)
        return;

    pwnd = co_WinPosWindowFromPoint(NULL, &Contact->Point, &HitTest, FALSE);
    if (pwnd && HitTest == HTCLIENT)
        pwnd = IntCompInputWindowFromPoint(pwnd, Contact->Point, 3);
    if (pwnd)
        Under = UserHMGetHandle(pwnd);

    Contact->HitTest = Under ? HitTest : HTNOWHERE;
    if (Contact->hwndTarget == Under)
        return;

    if (Contact->hwndTarget)
        Contact->LeaveTarget = Contact->hwndTarget;
    Contact->Enter = (Under != NULL);
    Contact->hwndTarget = Under;
}

static
PTOUCH_CONTACT
TouchStartContact(
    _In_ PVOID DeviceInfo,
    _In_ ULONG ContactId,
    _In_ POINT Point,
    _In_ BOOLEAN InContact)
{
    PTOUCH_CONTACT Contact = NULL;
    PWND Redirect;
    ULONG Index;

    for (Index = 0; Index < TOUCH_MAX_CONTACTS; Index++)
    {
        if (!gTouchContacts[Index].Active)
        {
            Contact = &gTouchContacts[Index];
            break;
        }
    }

    if (!Contact)
        return NULL;

    RtlZeroMemory(Contact, sizeof(*Contact));
    Contact->Primary = !TouchAnyActive();
    Contact->Active = TRUE;
    Contact->New = TRUE;
    Contact->Enter = TRUE;
    Contact->InRange = TRUE;
    Contact->InContact = InContact;
    Contact->Device = DeviceInfo;
    Contact->ContactId = ContactId;
    Contact->TouchId = UserPointerNewId();
    Contact->Point = Point;
    Contact->Change = InContact ? POINTER_FLAG_DOWN : POINTER_FLAG_UPDATE;

    /* A registered input target of the input desktop takes every new touch pointer */
    Redirect = UserPointerRedirectWindow(DeviceInfo, PT_TOUCH);
    if (Redirect)
    {
        Contact->Redirected = TRUE;
        Contact->hwndTarget = UserHMGetHandle(Redirect);
        Contact->HitTest = HTCLIENT;
        return Contact;
    }

    TouchRetarget(Contact);
    return Contact;
}

/**
 * @brief Moves a known contact through hover, contact, lift and range exit for one frame.
 */
static
VOID
TouchAdvance(
    _Inout_ PTOUCH_CONTACT Contact,
    _In_ POINT Point,
    _In_ BOOLEAN InRange,
    _In_ BOOLEAN InContact)
{
    Contact->Point = Point;
    InRange = InRange || InContact;

    if (InContact && !Contact->InContact)
    {
        Contact->Change = POINTER_FLAG_DOWN;
        TouchRetarget(Contact);
    }
    else if (!InContact && Contact->InContact)
    {
        Contact->Change = POINTER_FLAG_UP;
    }
    else
    {
        Contact->Change = POINTER_FLAG_UPDATE;
        if (!InContact && InRange)
            TouchRetarget(Contact);
    }

    Contact->InRange = InRange;
    Contact->InContact = InContact;
}

static
VOID
TouchPromotePoint(
    _In_ POINT Point,
    _In_ DWORD Flags)
{
    MOUSEINPUT Input;
    LONG Width = UserGetSystemMetrics(SM_CXSCREEN);
    LONG Height = UserGetSystemMetrics(SM_CYSCREEN);
    POINT Original = Point;
    LONG Slack;
    ULONG Now;

    if (Width <= 0 || Height <= 0)
        return;

    /* A finger never lands twice within the mouse double click box, a second tap close to
       the first and in time goes down where the first did so it reads as a double click */
    if (Flags & TOUCHEVENTF_DOWN)
    {
        Now = EngGetTickCount32();
        Slack = max(UserGetSystemMetrics(SM_CXDOUBLECLK), Width / 24);
        if (gHaveLastTap &&
            Now - gLastTapTime < (ULONG)gspv.iDblClickTime &&
            abs(Point.x - gLastTapPoint.x) < Slack &&
            abs(Point.y - gLastTapPoint.y) < Slack)
        {
            Point = gLastTapPoint;
        }

        gLastTapPoint = Point;
        gLastTapTime = Now;
        gHaveLastTap = TRUE;
    }

    RtlZeroMemory(&Input, sizeof(Input));
    Input.dx = (LONG)((((LONGLONG)Point.x << 16) + Width - 1) / Width);
    Input.dy = (LONG)((((LONGLONG)Point.y << 16) + Height - 1) / Height);
    Input.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE;
    Input.dwExtraInfo = TOUCH_PROMOTED_EXTRA_INFO;

    if (Flags & TOUCHEVENTF_DOWN)
        Input.dwFlags |= MOUSEEVENTF_LEFTDOWN;
    else if (Flags & TOUCHEVENTF_UP)
        Input.dwFlags |= MOUSEEVENTF_LEFTUP;

    {
        static LONG Traced;

        if (InterlockedIncrement(&Traced) <= 48)
            ERR("Touch primary %ld,%ld flags 0x%lx\n", Original.x, Original.y, Input.dwFlags);
    }

    UserSendMouseInput(&Input, FALSE);
}

static
VOID
TouchPromotePrimary(
    _In_ PTOUCH_CONTACT Contact)
{
    TouchPromotePoint(Contact->Point, Contact->Flags);
}

/**
 * @brief Promotes a primary touch pointer once DefWindowProc sees its pointer message.
 */
VOID
NTAPI
UserTouchPromotePointer(
    _In_ POINT Point,
    _In_ POINTER_FLAGS Change)
{
    DWORD Flags = TOUCHEVENTF_MOVE;

    if (Change & POINTER_FLAG_DOWN)
        Flags = TOUCHEVENTF_DOWN;
    else if (Change & POINTER_FLAG_UP)
        Flags = TOUCHEVENTF_UP;

    TouchPromotePoint(Point, Flags);
}

static
BOOLEAN
TouchWindowWantsTouch(
    _In_ PWND pwnd)
{
    return (pwnd->ExStyle2 & WS_EX2_TOUCHREGISTERED) != 0;
}

/**
 * @brief Posts one WM_TOUCH with every contact a window currently holds.
 */
static
VOID
TouchPostToWindow(
    _In_ PWND pwnd,
    _In_ DWORD Time)
{
    PTOUCH_INPUT_OBJECT Object;
    PTOUCHINPUT Input;
    HTOUCHINPUT hTouchInput;
    HWND hwnd = UserHMGetHandle(pwnd);
    MSG Msg;
    UINT Count = 0;
    ULONG Index;

    for (Index = 0; Index < TOUCH_MAX_CONTACTS; Index++)
    {
        if (gTouchContacts[Index].Active && gTouchContacts[Index].hwndTarget == hwnd)
            Count++;
    }

    if (Count == 0)
        return;

    Object = UserCreateObject(gHandleTable,
                              pwnd->head.rpdesk,
                              pwnd->head.pti,
                              (PHANDLE)&hTouchInput,
                              TYPE_TOUCHINPUTINFO,
                              FIELD_OFFSET(TOUCH_INPUT_OBJECT, Inputs[Count]));
    if (!Object)
        return;

    Object->Count = 0;
    for (Index = 0; Index < TOUCH_MAX_CONTACTS; Index++)
    {
        PTOUCH_CONTACT Contact = &gTouchContacts[Index];

        if (!Contact->Active || Contact->hwndTarget != hwnd)
            continue;

        Input = &Object->Inputs[Object->Count++];
        Input->x = Contact->Point.x * 100;
        Input->y = Contact->Point.y * 100;
        Input->hSource = UserPointerDeviceHandle(Contact->Device);
        Input->dwID = Contact->TouchId;
        Input->dwFlags = Contact->Flags;
        if (Contact->InRange)
            Input->dwFlags |= TOUCHEVENTF_INRANGE;
        if (Contact->Primary)
            Input->dwFlags |= TOUCHEVENTF_PRIMARY;
        Input->dwTime = Time;
    }

    Msg.hwnd = hwnd;
    Msg.message = WM_TOUCH;
    Msg.wParam = MAKEWPARAM(Object->Count, 0);
    Msg.lParam = (LPARAM)hTouchInput;
    Msg.time = Time;
    Msg.pt = gpsi->ptCursor;

    if (!MsqPostMessage(pwnd->head.pti, &Msg, FALSE, QS_POSTMESSAGE | QS_ALLPOSTMESSAGE, 0, 0))
        UserDeleteObject(hTouchInput, TYPE_TOUCHINPUTINFO);

    /* Drop the creation reference, the handle keeps the object until it is closed */
    UserDereferenceObject(Object);
}

/**
 * @brief Hands the contacts of one device to the pointer stack, WM_TOUCH and mouse promotion.
 */
static
VOID
TouchDeliver(
    _In_ PVOID DeviceInfo)
{
    POINTER_CONTACT Pointers[TOUCH_MAX_CONTACTS];
    PTOUCH_CONTACT Owners[TOUCH_MAX_CONTACTS];
    PPOINTER_CONTACT Pointer;
    PTOUCH_CONTACT Contact;
    DWORD Time = EngGetTickCount32();
    ULONG Count = 0;
    ULONG Index;
    ULONG Other;
    PWND pwnd;

    for (Index = 0; Index < TOUCH_MAX_CONTACTS; Index++)
    {
        Contact = &gTouchContacts[Index];
        if (!Contact->Active || Contact->Device != DeviceInfo)
            continue;

        if (Contact->Change & POINTER_FLAG_DOWN)
            Contact->Flags = TOUCHEVENTF_DOWN;
        else if ((Contact->Change & POINTER_FLAG_UP) || !Contact->InRange)
            Contact->Flags = TOUCHEVENTF_UP;
        else
            Contact->Flags = TOUCHEVENTF_MOVE;

        Pointer = &Pointers[Count];
        RtlZeroMemory(Pointer, sizeof(*Pointer));
        Pointer->PointerId = Contact->TouchId;
        Pointer->Change = Contact->Change;
        Pointer->Primary = Contact->Primary;
        Pointer->Canceled = Contact->Canceled;
        Pointer->New = Contact->New;
        Pointer->InRange = Contact->InRange;
        Pointer->InContact = Contact->InContact;
        Pointer->Enter = Contact->Enter;
        Pointer->HitTest = Contact->HitTest;
        Pointer->Target = Contact->hwndTarget;
        Pointer->LeaveTarget = Contact->LeaveTarget;
        Pointer->Point = Contact->Point;
        Pointer->TouchMask = Contact->TouchMask;
        Pointer->Contact = Contact->Area;
        Pointer->Orientation = Contact->Orientation;
        Pointer->Pressure = Contact->Pressure;
        Pointer->Report = Contact->Report;
        Pointer->ReportLength = Contact->ReportLength;
        Pointer->LinkCollection = Contact->LinkCollection;
        Owners[Count++] = Contact;
    }

    UserPointerPostTouchFrame(DeviceInfo, Pointers, Count);

    /* One WM_TOUCH per registered window that holds a contact */
    for (Index = 0; Index < TOUCH_MAX_CONTACTS; Index++)
    {
        Contact = &gTouchContacts[Index];
        if (!Contact->Active || Contact->Device != DeviceInfo || !Contact->hwndTarget)
            continue;

        for (Other = 0; Other < Index; Other++)
        {
            if (gTouchContacts[Other].Active &&
                gTouchContacts[Other].Device == DeviceInfo &&
                gTouchContacts[Other].hwndTarget == Contact->hwndTarget)
            {
                break;
            }
        }

        if (Other != Index)
            continue;

        pwnd = UserGetWindowObject(Contact->hwndTarget);
        if (pwnd && TouchWindowWantsTouch(pwnd))
            TouchPostToWindow(pwnd, Time);
    }

    /* Legacy applications see the primary contact as the left button, pointer windows promote it from DefWindowProc.
       Hover never moves the mouse. */
    for (Index = 0; Index < Count; Index++)
    {
        if (!Owners[Index]->Primary || Pointers[Index].Posted)
            continue;

        if (Owners[Index]->InContact || (Owners[Index]->Change & POINTER_FLAG_UP))
            TouchPromotePrimary(Owners[Index]);
    }

    for (Index = 0; Index < TOUCH_MAX_CONTACTS; Index++)
    {
        Contact = &gTouchContacts[Index];
        if (!Contact->Active || Contact->Device != DeviceInfo)
            continue;

        if (!Contact->InRange)
        {
            RtlZeroMemory(Contact, sizeof(*Contact));
            continue;
        }

        Contact->New = FALSE;
        Contact->Enter = FALSE;
        Contact->LeaveTarget = NULL;
        Contact->Report = NULL;
        Contact->ReportLength = 0;
    }
}

/**
 * @brief Delivers one complete frame from a touch screen.
 */
static
VOID
TouchDispatchFrame(
    _In_ PINPUT_DEVICE_INFO DeviceInfo,
    _In_reads_(Count) PTOUCH_SAMPLE Samples,
    _In_ ULONG Count)
{
    PTOUCH_DEVICE Touch = DeviceInfo->Hid.TouchContext;
    PTOUCH_SAMPLE Sample;
    PTOUCH_CONTACT Contact;
    BOOLEAN InRange;
    ULONG Index;

    for (Index = 0; Index < TOUCH_MAX_CONTACTS; Index++)
        gTouchContacts[Index].Seen = FALSE;

    for (Index = 0; Index < Count; Index++)
    {
        Sample = &Samples[Index];
        InRange = Sample->Tip || Sample->InRange;
        Contact = TouchFindContact(DeviceInfo, Sample->ContactId);

        if (!Contact)
        {
            if (!InRange)
                continue;

            Contact = TouchStartContact(DeviceInfo, Sample->ContactId, Sample->Point, Sample->Tip);
            if (!Contact)
                continue;
        }
        else
        {
            TouchAdvance(Contact, Sample->Point, InRange, Sample->Tip);
        }

        Contact->Report = Sample->Report;
        Contact->ReportLength = Touch ? Touch->ReportLength : 0;
        Contact->LinkCollection = Sample->LinkCollection;
        Contact->Seen = TRUE;
    }

    /* A contact the frame no longer reports has lifted and left range */
    for (Index = 0; Index < TOUCH_MAX_CONTACTS; Index++)
    {
        Contact = &gTouchContacts[Index];
        if (Contact->Active && Contact->Device == DeviceInfo && !Contact->Seen)
            TouchAdvance(Contact, Contact->Point, FALSE, FALSE);
    }

    TouchDeliver(DeviceInfo);
}

/**
 * @brief Delivers a frame of injected or synthetic contacts as if a touch screen reported it.
 */
VOID
NTAPI
UserTouchInjectFrame(
    _In_ PVOID DeviceKey,
    _In_reads_(Count) const POINTER_TOUCH_INFO *Contacts,
    _In_ ULONG Count)
{
    const POINTER_TOUCH_INFO *Input;
    PTOUCH_CONTACT Contact;
    POINTER_FLAGS Flags;
    BOOLEAN InContact;
    BOOLEAN InRange;
    BOOLEAN Canceled;
    BOOLEAN Changed = FALSE;
    ULONG Index;

    for (Index = 0; Index < Count; Index++)
    {
        Input = &Contacts[Index];
        Flags = Input->pointerInfo.pointerFlags;
        Canceled = (Flags & POINTER_FLAG_CANCELED) != 0;
        Contact = TouchFindContact(DeviceKey, Input->pointerInfo.pointerId);

        /* UP and CANCELED end the contact, UP with INRANGE keeps the pointer hovering */
        InContact = !Canceled && !(Flags & POINTER_FLAG_UP) &&
                    ((Flags & POINTER_FLAG_DOWN) || (Flags & POINTER_FLAG_INCONTACT));
        InRange = !Canceled && (InContact || (Flags & POINTER_FLAG_INRANGE));

        if (!Contact)
        {
            if (!InRange)
                continue;

            Contact = TouchStartContact(DeviceKey, Input->pointerInfo.pointerId,
                                        Input->pointerInfo.ptPixelLocation, InContact);
            if (!Contact)
                continue;
        }
        else
        {
            TouchAdvance(Contact, Input->pointerInfo.ptPixelLocation, InRange, InContact);
        }

        Contact->Canceled = Canceled;
        Contact->TouchMask = Input->touchMask;
        Contact->Area = Input->rcContact;
        Contact->Orientation = Input->orientation;
        Contact->Pressure = Input->pressure;
        Changed = TRUE;
    }

    if (Changed)
        TouchDeliver(DeviceKey);
}

/**
 * @brief Forgets every contact of a device that went away.
 */
VOID
NTAPI
UserTouchForgetDevice(
    _In_ PVOID DeviceKey)
{
    ULONG Index;

    for (Index = 0; Index < TOUCH_MAX_CONTACTS; Index++)
    {
        if (gTouchContacts[Index].Device == DeviceKey)
            RtlZeroMemory(&gTouchContacts[Index], sizeof(gTouchContacts[Index]));
    }
}

/**
 * @brief Parses one input report and dispatches the frame once it is complete.
 */
VOID
NTAPI
UserProcessTouchReport(
    _In_ PINPUT_DEVICE_INFO DeviceInfo,
    _In_reads_bytes_(Length) PCHAR Report,
    _In_ ULONG Length)
{
    PHID_DEVICE_INFO Hid = &DeviceInfo->Hid;
    PTOUCH_DEVICE Touch = Hid->TouchContext;
    PTOUCH_FINGER_LINK Finger;
    PTOUCH_SAMPLE Sample;
    USAGE Usages[TOUCH_MAX_USAGES];
    ULONG UsageCount;
    ULONG ContactCount = 0;
    ULONG Value;
    ULONG RawX;
    ULONG Index;
    ULONG Usage;
    LONG Width = UserGetSystemMetrics(SM_CXSCREEN);
    LONG Height = UserGetSystemMetrics(SM_CYSCREEN);

    if (!Touch)
        return;

    /* A nonzero contact count starts a frame, zero continues the current one */
    if (HidP_GetUsageValue(HidP_Input, HID_PAGE_DIGITIZER, HIDP_LINK_COLLECTION_ROOT, HID_USAGE_CONTACT_COUNT,
                           &ContactCount, Hid->PreparsedData, Report, Length) != HIDP_STATUS_SUCCESS)
    {
        ContactCount = Touch->FingerCount;
    }

    if (ContactCount != 0)
    {
        Touch->Expected = min(ContactCount, TOUCH_MAX_CONTACTS);
        Touch->Collected = 0;
    }
    else if (Touch->Expected == 0)
    {
        /* Every contact lifted */
        TouchDispatchFrame(DeviceInfo, Touch->Frame, 0);
        return;
    }

    for (Index = 0; Index < Touch->FingerCount && Touch->Collected < Touch->Expected; Index++)
    {
        Finger = &Touch->Fingers[Index];
        Sample = &Touch->Frame[Touch->Collected];

        if (HidP_GetUsageValue(HidP_Input, HID_PAGE_DIGITIZER, Finger->LinkCollection, HID_USAGE_CONTACT_ID,
                               &Value, Hid->PreparsedData, Report, Length) != HIDP_STATUS_SUCCESS)
        {
            Value = Index;
        }
        Sample->ContactId = Value;

        UsageCount = RTL_NUMBER_OF(Usages);
        Sample->Tip = FALSE;
        Sample->InRange = FALSE;
        if (HidP_GetUsages(HidP_Input, HID_PAGE_DIGITIZER, Finger->LinkCollection, Usages, &UsageCount,
                           Hid->PreparsedData, Report, Length) == HIDP_STATUS_SUCCESS)
        {
            for (Usage = 0; Usage < UsageCount; Usage++)
            {
                if (Usages[Usage] == HID_USAGE_TIP_SWITCH)
                    Sample->Tip = TRUE;
                else if (Usages[Usage] == HID_USAGE_IN_RANGE)
                    Sample->InRange = TRUE;
            }
        }

        if (HidP_GetUsageValue(HidP_Input, HID_PAGE_GENERIC, Finger->LinkCollection, HID_USAGE_X,
                               &Value, Hid->PreparsedData, Report, Length) != HIDP_STATUS_SUCCESS)
            continue;
        Sample->Point.x = TouchScale((LONG)Value, Finger->MinX, Finger->MaxX, Width);
        RawX = Value;

        if (HidP_GetUsageValue(HidP_Input, HID_PAGE_GENERIC, Finger->LinkCollection, HID_USAGE_Y,
                               &Value, Hid->PreparsedData, Report, Length) != HIDP_STATUS_SUCCESS)
            continue;
        Sample->Point.y = TouchScale((LONG)Value, Finger->MinY, Finger->MaxY, Height);

        /* The hand resting by a radial controller does not touch */
        if (Sample->Tip && UserInteractiveCtrlSuppressesTouch(DeviceInfo, Finger->LinkCollection, (LONG)RawX, (LONG)Value))
        {
            Sample->Tip = FALSE;
            Sample->InRange = FALSE;
        }

        Sample->LinkCollection = Finger->LinkCollection;
        Sample->Report = NULL;
        if (Touch->Reports && Length <= Touch->ReportLength)
        {
            Sample->Report = Touch->Reports + Touch->Collected * Touch->ReportLength;
            RtlZeroMemory(Sample->Report, Touch->ReportLength);
            RtlCopyMemory(Sample->Report, Report, Length);
        }

        Touch->Collected++;
    }

    if (Touch->Collected < Touch->Expected)
        return;

    TouchDispatchFrame(DeviceInfo, Touch->Frame, Touch->Collected);
    Touch->Expected = 0;
    Touch->Collected = 0;
}

/* TYPE_TOUCHINPUTINFO destroy callback */
BOOLEAN
UserDestroyTouchInput(
    _In_ PVOID Object)
{
    return UserDeleteObject(((PHEAD)Object)->h, TYPE_TOUCHINPUTINFO);
}

BOOL
APIENTRY
NtUserGetTouchInputInfo(
    _In_ HTOUCHINPUT hTouchInput,
    _In_ UINT cInputs,
    _Out_writes_(cInputs) PTOUCHINPUT pInputs,
    _In_ int cbSize)
{
    PTOUCH_INPUT_OBJECT Object;
    UINT Count;
    BOOL Ret = FALSE;

    if (cbSize != sizeof(TOUCHINPUT) || cInputs == 0 || pInputs == NULL)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    UserEnterShared();

    Object = UserGetObject(gHandleTable, hTouchInput, TYPE_TOUCHINPUTINFO);
    if (!Object || Object->head.pti != PsGetCurrentThreadWin32Thread())
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        goto Exit;
    }

    Count = min(cInputs, Object->Count);

    _SEH2_TRY
    {
        ProbeForWrite(pInputs, Count * sizeof(TOUCHINPUT), sizeof(ULONG));
        RtlCopyMemory(pInputs, Object->Inputs, Count * sizeof(TOUCHINPUT));
        Ret = TRUE;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
    }
    _SEH2_END;

Exit:
    UserLeave();
    return Ret;
}

BOOL
APIENTRY
NtUserCloseTouchInputHandle(
    _In_ HTOUCHINPUT hTouchInput)
{
    PTOUCH_INPUT_OBJECT Object;
    BOOL Ret = FALSE;

    UserEnterExclusive();

    Object = UserGetObject(gHandleTable, hTouchInput, TYPE_TOUCHINPUTINFO);
    if (!Object || Object->head.pti != PsGetCurrentThreadWin32Thread())
        EngSetLastError(ERROR_INVALID_HANDLE);
    else
        Ret = UserDeleteObject(hTouchInput, TYPE_TOUCHINPUTINFO);

    UserLeave();
    return Ret;
}

BOOL
APIENTRY
NtUserIsTouchWindow(
    _In_ HWND hwnd,
    _Out_opt_ PULONG pulFlags)
{
    PWND pwnd;
    ULONG Flags = 0;
    BOOL Ret = FALSE;

    UserEnterShared();

    pwnd = UserGetWindowObject(hwnd);
    if (pwnd && TouchWindowWantsTouch(pwnd))
    {
        Ret = TRUE;
        if (pwnd->ExStyle2 & WS_EX2_TOUCHFINE)
            Flags |= TWF_FINETOUCH;
        if (pwnd->ExStyle2 & WS_EX2_TOUCHWANTPALM)
            Flags |= TWF_WANTPALM;
    }

    UserLeave();

    if (pulFlags)
    {
        _SEH2_TRY
        {
            ProbeForWrite(pulFlags, sizeof(*pulFlags), sizeof(ULONG));
            *pulFlags = Flags;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            SetLastNtError(_SEH2_GetExceptionCode());
            Ret = FALSE;
        }
        _SEH2_END;
    }

    return Ret;
}

/**
 * @brief Registers or unregisters a window for WM_TOUCH.
 *
 * Only the creating process may change a window.
 */
BOOL
APIENTRY
NtUserModifyWindowTouchCapability(
    _In_ HWND hwnd,
    _In_ ULONG ulFlags,
    _In_ BOOL Register)
{
    PWND pwnd;
    BOOL Ret = FALSE;

    if (Register && (ulFlags & ~(TWF_FINETOUCH | TWF_WANTPALM)))
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    UserEnterExclusive();

    pwnd = UserGetWindowObject(hwnd);
    if (!pwnd)
        goto Exit;

    if (pwnd->head.pti->ppi != PsGetCurrentProcessWin32Process())
    {
        EngSetLastError(ERROR_ACCESS_DENIED);
        goto Exit;
    }

    pwnd->ExStyle2 &= ~(WS_EX2_TOUCHREGISTERED | WS_EX2_TOUCHFINE | WS_EX2_TOUCHWANTPALM);
    if (Register)
    {
        pwnd->ExStyle2 |= WS_EX2_TOUCHREGISTERED;
        if (ulFlags & TWF_FINETOUCH)
            pwnd->ExStyle2 |= WS_EX2_TOUCHFINE;
        if (ulFlags & TWF_WANTPALM)
            pwnd->ExStyle2 |= WS_EX2_TOUCHWANTPALM;
    }

    Ret = TRUE;

Exit:
    UserLeave();
    return Ret;
}
