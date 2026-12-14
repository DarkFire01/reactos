/*
 * PROJECT:     ReactOS Win32k subsystem
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Pointer input stack: pointer devices, frames and WM_POINTER messages
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <win32k.h>
DBG_DEFAULT_CHANNEL(UserInput);

#define USERTAG_POINTER             'rtpU'

#define POINTER_FRAME_SLOTS         256
#define POINTER_HISTORY_LIMIT       32
#define POINTER_THREAD_SLOTS        32
#define POINTER_FIRST_CONTACT_ID    2
#define POINTER_LAST_CONTACT_ID     0xFFFF
#define POINTER_PROPERTY_LIMIT      16
#define POINTER_TRANSFORM_LIMIT     100
#define POINTER_INJECT_LIMIT        256
#define POINTER_INJECT_TIME_SLACK   5000
#define POINTER_TOUCHPAD_LIMIT      5
#define POINTER_TOUCHPAD_TAP_TIME   200     /* Milliseconds */
#define POINTER_TOUCHPAD_TAP_SLOP   10      /* Pixels of travel */
#define POINTER_TOUCHPAD_SCROLL_SCALE 4     /* Wheel units per pixel */

/* The low word of a pointer message wParam carries these pointer flags */
#define POINTER_WPARAM_FLAG_MASK    0xE1F7

/* Mouse input made from pointer input carries this signature in its extra info */
#define POINTER_PROMOTED_SIGNATURE  0xFF515700
#define POINTER_PROMOTED_MASK       0xFFFFFF00

/* Device handles are counters, not kernel addresses */
#define POINTER_DEVICE_HANDLE_BASE  0x00010000

/* INPUT_MESSAGE_SOURCE values a pointer message reports */
#define POINTER_SOURCE_TOUCH        0x04
#define POINTER_SOURCE_PEN          0x08
#define POINTER_SOURCE_HARDWARE     0x01

/* Mouse in pointer state of a thread */
#define MIP_INFO_VALID              0x01
#define MIP_PROMOTE_MOVES           0x02
#define MIP_DOWN_PROMOTED           0x04
#define MIP_PRESS_IN_FRAME          0x08
#define MIP_PROMOTION_DONE          0x10

/* Mouse in pointer state of a process */
#define MIP_PROCESS_ENABLED         0x01
#define MIP_PROCESS_LOCKED          0x02

/* Per window mouse in pointer override, kept in a system property */
#define MIP_WINDOW_ENABLED          0x01
#define MIP_WINDOW_SET              0x02
#define MIP_WINDOW_LEFT             0x04    /* The mouse left it for a window of another thread */

typedef struct _POINTER_SAMPLE
{
    POINTER_INPUT_TYPE Type;
    union
    {
        POINTER_INFO Info;
        POINTER_TOUCH_INFO Touch;
        POINTER_PEN_INFO Pen;
    } u;

    /* HID report the sample was read from, hardware digitizers only */
    PCHAR Report;
    ULONG ReportLength;
    USHORT LinkCollection;
} POINTER_SAMPLE, *PPOINTER_SAMPLE;

/* Performance counter readings along the way of a frame, what GetPointerFrameTimes hands out */
typedef struct _POINTER_FRAME_CLOCK
{
    ULONGLONG ReportStart;
    ULONGLONG ReportQueued;
    ULONGLONG ReadComplete;
    ULONGLONG ProcessorStart;
    ULONGLONG DispatchSend;
    ULONGLONG TargetingSend;
    ULONGLONG MessagesGenerated;
    ULONGLONG AppRetrieve;
    ULONGLONG Container[9];     /* Input forwarded from a container, never set here */
    ULONGLONG Frequency;
} POINTER_FRAME_CLOCK, *PPOINTER_FRAME_CLOCK;

C_ASSERT(sizeof(POINTER_FRAME_CLOCK) == 144);

/* Everything one device reported at one instant */
typedef struct _POINTER_FRAME
{
    LONG RefCount;
    UINT32 FrameId;
    struct _POINTER_FRAME *Older;   /* Frame folded into this one when its message was coalesced */
    POINTER_FRAME_CLOCK Clock;
    ULONG Count;
    POINTER_SAMPLE Samples[ANYSIZE_ARRAY];
} POINTER_FRAME, *PPOINTER_FRAME;

/* Pen contact state of a synthetic pen */
typedef struct _POINTER_PEN_STATE
{
    UINT32 PointerId;
    BOOLEAN InRange;
    BOOLEAN InContact;
    USHORT HitTest;
    HWND Target;
    HWND Redirect;                  /* RegisterPointerInputTarget window that took the pen */
    POINT Point;
} POINTER_PEN_STATE, *PPOINTER_PEN_STATE;

/* Contacts of a synthetic touch pad as the last frame left them */
typedef struct _POINTER_TOUCHPAD_STATE
{
    ULONG Fingers;
    ULONG MaxFingers;
    BOOLEAN Canceled;
    POINT Last;
    LONG Travel;
    DWORD StartTime;
} POINTER_TOUCHPAD_STATE, *PPOINTER_TOUCHPAD_STATE;

/* Slot of the touch injection state of a process, indexed by injected pointer id */
typedef struct _POINTER_INJECTED_SLOT
{
    POINT Point;
    POINTER_FLAGS Flags;
} POINTER_INJECTED_SLOT, *PPOINTER_INJECTED_SLOT;

typedef struct _POINTER_DEVICE
{
    LIST_ENTRY Link;
    PVOID Key;
    HANDLE Handle;
    POINTER_DEVICE_TYPE DeviceType;
    POINTER_INPUT_TYPE PointerType;
    PPROCESSINFO Owner;             /* Injection and synthetic devices only */
    BOOLEAN Synthetic;
    DWORD FeedbackMode;
    ULONG MaxContacts;
    ULONG StartingCursorId;
    ULONG CursorCount;
    RECT HimetricRect;
    ULONG PropertyCount;
    POINTER_DEVICE_PROPERTY Properties[POINTER_PROPERTY_LIMIT];
    UCHAR ReportId;                 /* Report the contact collection arrives in */
    POINTER_PEN_STATE Pen;
    POINTER_TOUCHPAD_STATE Pad;
    PPOINTER_INJECTED_SLOT Slots;   /* InitializeTouchInjection only */
    DWORD LastTime;
    BOOLEAN LastTimeDropped;
    ULONGLONG LastCount;
} POINTER_DEVICE, *PPOINTER_DEVICE;

typedef struct _POINTER_THREAD_ENTRY
{
    UINT32 PointerId;
    PPOINTER_FRAME Frame;
    ULONG Index;
    BOOLEAN Promoted;
} POINTER_THREAD_ENTRY, *PPOINTER_THREAD_ENTRY;

typedef struct _POINTER_THREAD
{
    LIST_ENTRY Link;
    PTHREADINFO Thread;
    BOOLEAN MiPForThread;
    BOOLEAN MiPWindowOverride;
    POINTER_THREAD_ENTRY Entries[POINTER_THREAD_SLOTS];

    /* Mouse in pointer */
    ULONG MouseState;
    POINTER_INFO MouseInfo;
    MSG MouseMsg;
    BOOLEAN MouseMsgPending;
    HWND MouseHwnd;
} POINTER_THREAD, *PPOINTER_THREAD;

typedef struct _POINTER_PROCESS
{
    LIST_ENTRY Link;
    PPROCESSINFO Process;
    ULONG MiPFlags;
    PPOINTER_DEVICE Injector;
} POINTER_PROCESS, *PPOINTER_PROCESS;

typedef struct _POINTER_LISTENER
{
    LIST_ENTRY Link;
    HWND Window;
    PPROCESSINFO Process;
    BOOLEAN NotifyRange;
} POINTER_LISTENER, *PPOINTER_LISTENER;

/* What a mouse message becomes in mouse in pointer mode */
typedef struct _POINTER_MOUSE_MAP
{
    USHORT Mouse;
    USHORT Released;        /* No button held once the message is applied */
    USHORT Held;            /* Some button still held */
    POINTER_FLAGS First;
    POINTER_FLAGS Other;
    UCHAR Button;           /* 1 left, 2 right, 3 middle, 4 x button */
} POINTER_MOUSE_MAP, *PPOINTER_MOUSE_MAP;

static const POINTER_MOUSE_MAP gPointerMouseMap[] =
{
    { WM_MOUSEMOVE,       WM_POINTERUPDATE,   WM_POINTERUPDATE,   POINTER_FLAG_UPDATE, POINTER_FLAG_UPDATE, 0 },
    { WM_NCMOUSEMOVE,     WM_NCPOINTERUPDATE, WM_NCPOINTERUPDATE, POINTER_FLAG_UPDATE, POINTER_FLAG_UPDATE, 0 },
    { WM_LBUTTONDOWN,     WM_POINTERDOWN,     WM_POINTERUPDATE,   POINTER_FLAG_DOWN,   POINTER_FLAG_UPDATE, 1 },
    { WM_NCLBUTTONDOWN,   WM_NCPOINTERDOWN,   WM_NCPOINTERUPDATE, POINTER_FLAG_DOWN,   POINTER_FLAG_UPDATE, 1 },
    { WM_LBUTTONUP,       WM_POINTERUP,       WM_POINTERUPDATE,   POINTER_FLAG_UP,     POINTER_FLAG_UPDATE, 1 },
    { WM_NCLBUTTONUP,     WM_NCPOINTERUP,     WM_NCPOINTERUPDATE, POINTER_FLAG_UP,     POINTER_FLAG_UPDATE, 1 },
    { WM_LBUTTONDBLCLK,   WM_POINTERDOWN,     WM_POINTERUPDATE,   POINTER_FLAG_DOWN,   POINTER_FLAG_UPDATE, 1 },
    { WM_NCLBUTTONDBLCLK, WM_NCPOINTERDOWN,   WM_NCPOINTERUPDATE, POINTER_FLAG_DOWN,   POINTER_FLAG_UPDATE, 1 },
    { WM_RBUTTONDOWN,     WM_POINTERDOWN,     WM_POINTERUPDATE,   POINTER_FLAG_DOWN,   POINTER_FLAG_UPDATE, 2 },
    { WM_NCRBUTTONDOWN,   WM_NCPOINTERDOWN,   WM_NCPOINTERUPDATE, POINTER_FLAG_DOWN,   POINTER_FLAG_UPDATE, 2 },
    { WM_RBUTTONUP,       WM_POINTERUP,       WM_POINTERUPDATE,   POINTER_FLAG_UP,     POINTER_FLAG_UPDATE, 2 },
    { WM_NCRBUTTONUP,     WM_NCPOINTERUP,     WM_NCPOINTERUPDATE, POINTER_FLAG_UP,     POINTER_FLAG_UPDATE, 2 },
    { WM_RBUTTONDBLCLK,   WM_POINTERDOWN,     WM_POINTERUPDATE,   POINTER_FLAG_DOWN,   POINTER_FLAG_UPDATE, 2 },
    { WM_NCRBUTTONDBLCLK, WM_NCPOINTERDOWN,   WM_NCPOINTERUPDATE, POINTER_FLAG_DOWN,   POINTER_FLAG_UPDATE, 2 },
    { WM_MBUTTONDOWN,     WM_POINTERDOWN,     WM_POINTERUPDATE,   POINTER_FLAG_DOWN,   POINTER_FLAG_UPDATE, 3 },
    { WM_NCMBUTTONDOWN,   WM_NCPOINTERDOWN,   WM_NCPOINTERUPDATE, POINTER_FLAG_DOWN,   POINTER_FLAG_UPDATE, 3 },
    { WM_MBUTTONUP,       WM_POINTERUP,       WM_POINTERUPDATE,   POINTER_FLAG_UP,     POINTER_FLAG_UPDATE, 3 },
    { WM_NCMBUTTONUP,     WM_NCPOINTERUP,     WM_NCPOINTERUPDATE, POINTER_FLAG_UP,     POINTER_FLAG_UPDATE, 3 },
    { WM_MBUTTONDBLCLK,   WM_POINTERDOWN,     WM_POINTERUPDATE,   POINTER_FLAG_DOWN,   POINTER_FLAG_UPDATE, 3 },
    { WM_NCMBUTTONDBLCLK, WM_NCPOINTERDOWN,   WM_NCPOINTERUPDATE, POINTER_FLAG_DOWN,   POINTER_FLAG_UPDATE, 3 },
    { WM_XBUTTONDOWN,     WM_POINTERDOWN,     WM_POINTERUPDATE,   POINTER_FLAG_DOWN,   POINTER_FLAG_UPDATE, 4 },
    { WM_NCXBUTTONDOWN,   WM_NCPOINTERDOWN,   WM_NCPOINTERUPDATE, POINTER_FLAG_DOWN,   POINTER_FLAG_UPDATE, 4 },
    { WM_XBUTTONUP,       WM_POINTERUP,       WM_POINTERUPDATE,   POINTER_FLAG_UP,     POINTER_FLAG_UPDATE, 4 },
    { WM_NCXBUTTONUP,     WM_NCPOINTERUP,     WM_NCPOINTERUPDATE, POINTER_FLAG_UP,     POINTER_FLAG_UPDATE, 4 },
    { WM_XBUTTONDBLCLK,   WM_POINTERDOWN,     WM_POINTERUPDATE,   POINTER_FLAG_DOWN,   POINTER_FLAG_UPDATE, 4 },
    { WM_NCXBUTTONDBLCLK, WM_NCPOINTERDOWN,   WM_NCPOINTERUPDATE, POINTER_FLAG_DOWN,   POINTER_FLAG_UPDATE, 4 },
    { WM_MOUSEWHEEL,      WM_POINTERWHEEL,    WM_POINTERWHEEL,    POINTER_FLAG_WHEEL,  POINTER_FLAG_WHEEL,  0 },
    { WM_MOUSEHWHEEL,     WM_POINTERHWHEEL,   WM_POINTERHWHEEL,   POINTER_FLAG_HWHEEL, POINTER_FLAG_HWHEEL, 0 },
};

static PPOINTER_FRAME gPointerFrames[POINTER_FRAME_SLOTS];
static UINT32 gPointerNextFrameId = 1;
static UINT32 gPointerNextContactId = POINTER_FIRST_CONTACT_ID;
static ULONG gPointerNextDeviceHandle = POINTER_DEVICE_HANDLE_BASE;
static ULONG gPointerNextCursorId;
static USHORT gPointerPromotingId;
static ATOM gPointerMiPAtom;
static HWND gPointerLastMouseHwnd;

static LIST_ENTRY gPointerDevices = { &gPointerDevices, &gPointerDevices };
static LIST_ENTRY gPointerThreads = { &gPointerThreads, &gPointerThreads };
static LIST_ENTRY gPointerProcesses = { &gPointerProcesses, &gPointerProcesses };
static LIST_ENTRY gPointerListeners = { &gPointerListeners, &gPointerListeners };

/* Windows that take every touch or pen pointer of a desktop, RegisterPointerInputTarget */
typedef struct _POINTER_REDIRECT
{
    LIST_ENTRY Link;
    PDESKTOP Desktop;
    HWND Touch;
    HWND Pen;
} POINTER_REDIRECT, *PPOINTER_REDIRECT;

static LIST_ENTRY gPointerRedirects = { &gPointerRedirects, &gPointerRedirects };

/* Helpers */

static
PVOID
PointerAllocate(
    _In_ SIZE_T Size)
{
    PVOID Block = ExAllocatePoolWithTag(PagedPool, Size, USERTAG_POINTER);

    if (Block)
        RtlZeroMemory(Block, Size);

    return Block;
}

static
ULONG
PointerInfoSize(
    _In_ POINTER_INPUT_TYPE Type)
{
    switch (Type)
    {
        case PT_POINTER:
            return sizeof(POINTER_INFO);
        case PT_TOUCH:
        case PT_TOUCHPAD:
            return sizeof(POINTER_TOUCH_INFO);
        case PT_PEN:
            return sizeof(POINTER_PEN_INFO);
    }

    return 0;
}

static
BOOLEAN
PointerIdIsValid(
    _In_ UINT32 PointerId)
{
    return PointerId != 0 && HIWORD(PointerId) == 0;
}

static
POINT
PointerPixelToHimetric(
    _In_ POINT Pixel)
{
    POINT Himetric;

    /* 2540 HIMETRIC units to the inch at the 96 DPI the desktop is laid out in */
    Himetric.x = (LONG)(((LONGLONG)Pixel.x * 2540) / 96);
    Himetric.y = (LONG)(((LONGLONG)Pixel.y * 2540) / 96);
    return Himetric;
}

static
DWORD
PointerKeyStates(VOID)
{
    DWORD States = 0;

    if (IS_KEY_DOWN(gafAsyncKeyState, VK_SHIFT))
        States |= MK_SHIFT;
    if (IS_KEY_DOWN(gafAsyncKeyState, VK_CONTROL))
        States |= MK_CONTROL;

    return States;
}

static
UINT64
PointerPerformanceCount(VOID)
{
    return (UINT64)KeQueryPerformanceCounter(NULL).QuadPart;
}

static
UINT32
PointerNextFrameId(VOID)
{
    UINT32 FrameId = gPointerNextFrameId++;

    if (gPointerNextFrameId == 0)
        gPointerNextFrameId = 1;

    return FrameId;
}

static
BOOLEAN
PointerIsFrameMessage(
    _In_ UINT Message)
{
    switch (Message)
    {
        case WM_NCPOINTERUPDATE:
        case WM_NCPOINTERDOWN:
        case WM_NCPOINTERUP:
        case WM_POINTERUPDATE:
        case WM_POINTERDOWN:
        case WM_POINTERUP:
        case WM_POINTERENTER:
        case WM_POINTERLEAVE:
        case WM_POINTERWHEEL:
        case WM_POINTERHWHEEL:
            return TRUE;
    }

    return FALSE;
}

static
BOOLEAN
PointerIsMouseMessage(
    _In_ UINT Message)
{
    return (Message >= WM_MOUSEMOVE && Message <= WM_MOUSEHWHEEL) ||
           (Message >= WM_NCMOUSEMOVE && Message <= WM_NCXBUTTONDBLCLK);
}

/* Frames */

static
VOID
PointerFrameRelease(
    _In_opt_ PPOINTER_FRAME Frame)
{
    PPOINTER_FRAME Older;
    ULONG Index;

    while (Frame)
    {
        Frame->RefCount -= 1;
        if (Frame->RefCount != 0)
            break;

        Older = Frame->Older;
        for (Index = 0; Index < Frame->Count; Index++)
        {
            if (Frame->Samples[Index].Report)
                ExFreePoolWithTag(Frame->Samples[Index].Report, USERTAG_POINTER);
        }
        ExFreePoolWithTag(Frame, USERTAG_POINTER);
        Frame = Older;
    }
}

static
PPOINTER_FRAME
PointerFrameCreate(
    _In_ ULONG Count)
{
    PPOINTER_FRAME Frame;

    Frame = PointerAllocate(FIELD_OFFSET(POINTER_FRAME, Samples[Count]));
    if (!Frame)
        return NULL;

    Frame->RefCount = 1;
    Frame->FrameId = PointerNextFrameId();
    Frame->Count = Count;

    /* Reports are read and processed in one go here */
    Frame->Clock.ReportStart = PointerPerformanceCount();
    Frame->Clock.ReportQueued = Frame->Clock.ReportStart;
    Frame->Clock.ReadComplete = Frame->Clock.ReportStart;
    Frame->Clock.ProcessorStart = Frame->Clock.ReportStart;
    return Frame;
}

static
PPOINTER_DEVICE
PointerDeviceFromHandle(
    _In_opt_ HANDLE Handle);

/* Touch pad contacts are not where the screen shows them, so their visuals stay off */
static
VOID
PointerVisualizeFrame(
    _In_ PPOINTER_FRAME Frame)
{
    PPOINTER_DEVICE Device;
    BOOLEAN Indirect;

    if (!Frame->Count)
        return;

    Device = PointerDeviceFromHandle(Frame->Samples[0].u.Info.sourceDevice);
    Indirect = Device && Device->DeviceType == POINTER_DEVICE_TYPE_TOUCH_PAD;
    UserFeedbackVisualizeFrame(&Frame->Samples[0].u,
                               Frame->Count,
                               sizeof(Frame->Samples[0]),
                               Indirect,
                               Indirect ? 3 : 0);
}

/* The ring keeps recent frames reachable by the id their messages carry */
static
VOID
PointerFramePublish(
    _In_ PPOINTER_FRAME Frame)
{
    ULONG Slot = Frame->FrameId % POINTER_FRAME_SLOTS;

    Frame->Clock.DispatchSend = PointerPerformanceCount();
    Frame->Clock.TargetingSend = Frame->Clock.DispatchSend;
    Frame->Clock.MessagesGenerated = Frame->Clock.DispatchSend;

    PointerFrameRelease(gPointerFrames[Slot]);
    gPointerFrames[Slot] = Frame;
    Frame->RefCount++;

    PointerVisualizeFrame(Frame);
}

static
PPOINTER_FRAME
PointerFrameLookup(
    _In_ UINT32 FrameId)
{
    PPOINTER_FRAME Frame = gPointerFrames[FrameId % POINTER_FRAME_SLOTS];

    if (!Frame || FrameId == 0 || Frame->FrameId != FrameId)
        return NULL;

    return Frame;
}

static
PPOINTER_SAMPLE
PointerFrameSample(
    _In_ PPOINTER_FRAME Frame,
    _In_ UINT32 PointerId)
{
    ULONG Index;

    for (Index = 0; Index < Frame->Count; Index++)
    {
        if (Frame->Samples[Index].u.Info.pointerId == PointerId)
            return &Frame->Samples[Index];
    }

    return NULL;
}

/* Hangs an older frame below a newer one and caps the history depth */
static
VOID
PointerFrameLinkOlder(
    _Inout_ PPOINTER_FRAME Frame,
    _In_ PPOINTER_FRAME Older)
{
    PPOINTER_FRAME Walk;
    PPOINTER_SAMPLE OlderSample;
    ULONG Depth;
    ULONG Index;

    if (Frame->Older || Older == Frame)
        return;

    Older->RefCount++;
    Frame->Older = Older;

    for (Index = 0; Index < Frame->Count; Index++)
    {
        OlderSample = PointerFrameSample(Older, Frame->Samples[Index].u.Info.pointerId);
        if (OlderSample)
            Frame->Samples[Index].u.Info.historyCount = min(OlderSample->u.Info.historyCount + 1, POINTER_HISTORY_LIMIT);
    }

    for (Walk = Frame, Depth = 1; Walk->Older; Walk = Walk->Older, Depth++)
    {
        if (Depth == POINTER_HISTORY_LIMIT)
        {
            PointerFrameRelease(Walk->Older);
            Walk->Older = NULL;
            break;
        }
    }
}

/* Process, thread and device state */

static
PPOINTER_PROCESS
PointerProcessFind(
    _In_ PPROCESSINFO Process,
    _In_ BOOLEAN Create)
{
    PPOINTER_PROCESS State;
    PLIST_ENTRY Entry;

    for (Entry = gPointerProcesses.Flink; Entry != &gPointerProcesses; Entry = Entry->Flink)
    {
        State = CONTAINING_RECORD(Entry, POINTER_PROCESS, Link);
        if (State->Process == Process)
            return State;
    }

    if (!Create || !Process)
        return NULL;

    State = PointerAllocate(sizeof(*State));
    if (!State)
        return NULL;

    State->Process = Process;
    InsertTailList(&gPointerProcesses, &State->Link);
    return State;
}

static
PPOINTER_THREAD
PointerThreadFind(
    _In_ PTHREADINFO Thread,
    _In_ BOOLEAN Create)
{
    PPOINTER_THREAD State;
    PLIST_ENTRY Entry;

    for (Entry = gPointerThreads.Flink; Entry != &gPointerThreads; Entry = Entry->Flink)
    {
        State = CONTAINING_RECORD(Entry, POINTER_THREAD, Link);
        if (State->Thread == Thread)
            return State;
    }

    if (!Create || !Thread)
        return NULL;

    State = PointerAllocate(sizeof(*State));
    if (!State)
        return NULL;

    State->Thread = Thread;
    InsertTailList(&gPointerThreads, &State->Link);
    return State;
}

static
PPOINTER_THREAD_ENTRY
PointerThreadEntry(
    _In_opt_ PPOINTER_THREAD State,
    _In_ UINT32 PointerId)
{
    ULONG Index;

    if (!State)
        return NULL;

    for (Index = 0; Index < POINTER_THREAD_SLOTS; Index++)
    {
        if (State->Entries[Index].Frame && State->Entries[Index].PointerId == PointerId)
            return &State->Entries[Index];
    }

    return NULL;
}

static
PPOINTER_SAMPLE
PointerEntrySample(
    _In_ PPOINTER_THREAD_ENTRY Entry)
{
    return &Entry->Frame->Samples[Entry->Index];
}

static
PPOINTER_DEVICE
PointerDeviceFromKey(
    _In_ PVOID Key)
{
    PPOINTER_DEVICE Device;
    PLIST_ENTRY Entry;

    for (Entry = gPointerDevices.Flink; Entry != &gPointerDevices; Entry = Entry->Flink)
    {
        Device = CONTAINING_RECORD(Entry, POINTER_DEVICE, Link);
        if (Device->Key == Key)
            return Device;
    }

    return NULL;
}

static
PPOINTER_DEVICE
PointerDeviceFromHandle(
    _In_opt_ HANDLE Handle)
{
    PPOINTER_DEVICE Device;
    PLIST_ENTRY Entry;

    if (!Handle)
        return NULL;

    for (Entry = gPointerDevices.Flink; Entry != &gPointerDevices; Entry = Entry->Flink)
    {
        Device = CONTAINING_RECORD(Entry, POINTER_DEVICE, Link);
        if (Device->Handle == Handle)
            return Device;
    }

    return NULL;
}

static
BOOLEAN
PointerDeviceAccessible(
    _In_ PPOINTER_DEVICE Device)
{
    /* Touch pads only show up for pointer touch pad aware callers, none are routed as pointers yet */
    return Device->DeviceType != POINTER_DEVICE_TYPE_TOUCH_PAD;
}

/* Device notifications */

static
VOID
PointerNotifyListeners(
    _In_ PPOINTER_DEVICE Device,
    _In_ UINT Message,
    _In_ WPARAM wParam)
{
    PPOINTER_LISTENER Listener;
    PLIST_ENTRY Entry;
    PWND Window;

    Entry = gPointerListeners.Flink;
    while (Entry != &gPointerListeners)
    {
        Listener = CONTAINING_RECORD(Entry, POINTER_LISTENER, Link);
        Entry = Entry->Flink;

        Window = ValidateHwndNoErr(Listener->Window);
        if (!Window)
        {
            RemoveEntryList(&Listener->Link);
            ExFreePoolWithTag(Listener, USERTAG_POINTER);
            continue;
        }

        if (Message != WM_POINTERDEVICECHANGE && !Listener->NotifyRange)
            continue;

        UserPostMessage(Listener->Window, Message, wParam, (LPARAM)Device->Handle);
    }
}

/* Device registry */

static
PPOINTER_DEVICE
PointerDeviceCreate(
    _In_ PVOID Key,
    _In_ POINTER_DEVICE_TYPE DeviceType,
    _In_ POINTER_INPUT_TYPE PointerType,
    _In_ ULONG MaxContacts)
{
    PPOINTER_DEVICE Device;
    PMONITOR Monitor;
    POINT Corner;

    Device = PointerAllocate(sizeof(*Device));
    if (!Device)
        return NULL;

    gPointerNextDeviceHandle += 4;
    Device->Key = Key ? Key : Device;
    Device->Handle = UlongToHandle(gPointerNextDeviceHandle);
    Device->DeviceType = DeviceType;
    Device->PointerType = PointerType;
    Device->MaxContacts = MaxContacts;
    Device->CursorCount = (PointerType == PT_PEN) ? 2 : MaxContacts;
    Device->StartingCursorId = gPointerNextCursorId;
    gPointerNextCursorId += Device->CursorCount;

    /* Without physical extents the digitizer is assumed to cover the primary monitor */
    Monitor = UserGetPrimaryMonitor();
    if (Monitor)
    {
        Corner.x = Monitor->rcMonitor.right - Monitor->rcMonitor.left;
        Corner.y = Monitor->rcMonitor.bottom - Monitor->rcMonitor.top;
        Corner = PointerPixelToHimetric(Corner);
        Device->HimetricRect.right = Corner.x;
        Device->HimetricRect.bottom = Corner.y;
    }

    InsertTailList(&gPointerDevices, &Device->Link);
    return Device;
}

static
VOID
PointerDeviceArrived(
    _In_ PPOINTER_DEVICE Device)
{
    PointerNotifyListeners(Device, WM_POINTERDEVICECHANGE, PDC_ARRIVAL);
}

static
VOID
PointerDeviceDestroy(
    _In_ PPOINTER_DEVICE Device)
{
    PPOINTER_PROCESS Process;
    PLIST_ENTRY Entry;

    if (Device->PointerType == PT_TOUCH)
        UserTouchForgetDevice(Device->Key);

    for (Entry = gPointerProcesses.Flink; Entry != &gPointerProcesses; Entry = Entry->Flink)
    {
        Process = CONTAINING_RECORD(Entry, POINTER_PROCESS, Link);
        if (Process->Injector == Device)
            Process->Injector = NULL;
    }

    PointerNotifyListeners(Device, WM_POINTERDEVICECHANGE, PDC_REMOVAL);

    RemoveEntryList(&Device->Link);
    if (Device->Slots)
        ExFreePoolWithTag(Device->Slots, USERTAG_POINTER);
    ExFreePoolWithTag(Device, USERTAG_POINTER);
}

/**
 * @brief Hands out the id of a new touch or pen contact. Ids 0 and 1 are never used, 1 is the mouse.
 */
UINT32
NTAPI
UserPointerNewId(VOID)
{
    UINT32 PointerId = gPointerNextContactId++;

    if (gPointerNextContactId > POINTER_LAST_CONTACT_ID)
        gPointerNextContactId = POINTER_FIRST_CONTACT_ID;

    return PointerId;
}

HANDLE
NTAPI
UserPointerDeviceHandle(
    _In_ PVOID DeviceKey)
{
    PPOINTER_DEVICE Device = PointerDeviceFromKey(DeviceKey);

    return Device ? Device->Handle : NULL;
}

/**
 * @brief Registers a HID touch screen as a pointer device.
 */
VOID
NTAPI
UserPointerAddTouchScreen(
    _In_ PINPUT_DEVICE_INFO DeviceInfo,
    _In_ USHORT LinkCollection,
    _In_ ULONG MaxContacts)
{
    PHID_DEVICE_INFO Hid = &DeviceInfo->Hid;
    PPOINTER_DEVICE Device;
    PHIDP_VALUE_CAPS Caps;
    USHORT CapsCount;
    USHORT Index;
    PPOINTER_DEVICE_PROPERTY Property;

    if (PointerDeviceFromKey(DeviceInfo))
        return;

    Device = PointerDeviceCreate(DeviceInfo, POINTER_DEVICE_TYPE_TOUCH, PT_TOUCH, MaxContacts);
    if (!Device)
        return;

    /* The value usages of one finger describe what every contact reports */
    CapsCount = Hid->Caps.NumberInputValueCaps;
    if (CapsCount != 0)
    {
        Caps = PointerAllocate(CapsCount * sizeof(*Caps));
        if (Caps)
        {
            if (HidP_GetValueCaps(HidP_Input, Caps, &CapsCount, Hid->PreparsedData) == HIDP_STATUS_SUCCESS)
            {
                for (Index = 0; Index < CapsCount && Device->PropertyCount < POINTER_PROPERTY_LIMIT; Index++)
                {
                    if (Caps[Index].LinkCollection != LinkCollection)
                        continue;

                    if (Device->PropertyCount == 0)
                        Device->ReportId = Caps[Index].ReportID;

                    Property = &Device->Properties[Device->PropertyCount++];
                    Property->logicalMin = Caps[Index].LogicalMin;
                    Property->logicalMax = Caps[Index].LogicalMax;
                    Property->physicalMin = Caps[Index].PhysicalMin;
                    Property->physicalMax = Caps[Index].PhysicalMax;
                    Property->unit = Caps[Index].Units;
                    Property->unitExponent = Caps[Index].UnitsExp;
                    Property->usagePageId = Caps[Index].UsagePage;
                    Property->usageId = Caps[Index].IsRange ? Caps[Index].Range.UsageMin : Caps[Index].NotRange.Usage;
                }
            }

            ExFreePoolWithTag(Caps, USERTAG_POINTER);
        }
    }

    TRACE("Pointer touch device %p with %lu contacts and %lu properties\n",
          Device->Handle, MaxContacts, Device->PropertyCount);
    PointerDeviceArrived(Device);
}

/**
 * @brief Drops the pointer device of a HID collection. Collections that never were one are ignored.
 */
VOID
NTAPI
UserPointerRemoveDevice(
    _In_ PVOID DeviceKey)
{
    PPOINTER_DEVICE Device = PointerDeviceFromKey(DeviceKey);

    if (Device)
        PointerDeviceDestroy(Device);
}

/* Posting */

static
BOOLEAN
PointerPost(
    _In_ PWND Window,
    _In_ UINT Message,
    _In_ WPARAM wParam,
    _In_ LPARAM lParam,
    _In_ PPOINTER_SAMPLE Sample)
{
    MSG Msg;

    Msg.hwnd = UserHMGetHandle(Window);
    Msg.message = Message;
    Msg.wParam = wParam;
    Msg.lParam = lParam;
    Msg.time = Sample->u.Info.dwTime;
    Msg.pt = Sample->u.Info.ptPixelLocation;

    return MsqPostMessage(Window->head.pti, &Msg, FALSE, QS_POSTMESSAGE | QS_ALLPOSTMESSAGE, 0,
                          Sample->u.Info.frameId);
}

/* Folds a new update into one for the same pointer that is still queued, the older frame becomes history */
static
BOOLEAN
PointerCoalesce(
    _In_ PWND Window,
    _In_ UINT Message,
    _In_ WPARAM wParam,
    _In_ LPARAM lParam,
    _In_ PPOINTER_FRAME Frame,
    _In_ PPOINTER_SAMPLE Sample)
{
    PTHREADINFO pti = Window->head.pti;
    HWND hwnd = UserHMGetHandle(Window);
    PUSER_MESSAGE Queued;
    PPOINTER_FRAME Older;
    PLIST_ENTRY Entry;

    for (Entry = pti->PostedMessagesListHead.Blink; Entry != &pti->PostedMessagesListHead; Entry = Entry->Blink)
    {
        Queued = CONTAINING_RECORD(Entry, USER_MESSAGE, ListEntry);

        if (Queued->Msg.hwnd != hwnd || !PointerIsFrameMessage(Queued->Msg.message))
            continue;
        if (LOWORD(Queued->Msg.wParam) != LOWORD(wParam))
            continue;

        /* Only the latest message of the pointer can absorb the update */
        if (Queued->Msg.message != Message)
            return FALSE;

        Older = PointerFrameLookup((UINT32)Queued->ExtraInfo);
        if (Older)
            PointerFrameLinkOlder(Frame, Older);

        Queued->ExtraInfo = Sample->u.Info.frameId;
        Queued->Msg.wParam = wParam;
        Queued->Msg.lParam = lParam;
        Queued->Msg.time = Sample->u.Info.dwTime;
        Queued->Msg.pt = Sample->u.Info.ptPixelLocation;
        return TRUE;
    }

    return FALSE;
}

/**
 * @brief Posts the pointer messages one contact of a frame produces.
 */
static
BOOLEAN
PointerPostContact(
    _In_ PWND Window,
    _In_ PPOINTER_FRAME Frame,
    _In_ PPOINTER_SAMPLE Sample,
    _In_ USHORT HitTest,
    _In_ BOOLEAN Enter)
{
    POINTER_FLAGS Flags = Sample->u.Info.pointerFlags;
    UINT32 PointerId = Sample->u.Info.pointerId;
    BOOLEAN Client = (HitTest == HTCLIENT);
    BOOLEAN Posted = FALSE;
    WPARAM FlagParam;
    WPARAM Param;
    LPARAM lParam;
    UINT Message;

    FlagParam = MAKEWPARAM(PointerId, Flags & POINTER_WPARAM_FLAG_MASK);
    Param = Client ? FlagParam : MAKEWPARAM(PointerId, HitTest);
    lParam = MAKELPARAM(Sample->u.Info.ptPixelLocation.x, Sample->u.Info.ptPixelLocation.y);

    /* A new pointer, or a hovering one that moved over, enters the window first */
    if (Enter)
        PointerPost(Window, WM_POINTERENTER, FlagParam, lParam, Sample);

    if (Flags & POINTER_FLAG_DOWN)
    {
        Message = Client ? WM_POINTERDOWN : WM_NCPOINTERDOWN;
        Posted = PointerPost(Window, Message, Param, lParam, Sample);
    }
    else if (Flags & POINTER_FLAG_UP)
    {
        Message = Client ? WM_POINTERUP : WM_NCPOINTERUP;
        Posted = PointerPost(Window, Message, Param, lParam, Sample);
    }
    else if (Flags & POINTER_FLAG_INRANGE)
    {
        Message = Client ? WM_POINTERUPDATE : WM_NCPOINTERUPDATE;
        Posted = PointerCoalesce(Window, Message, Param, lParam, Frame, Sample) ||
                 PointerPost(Window, Message, Param, lParam, Sample);
    }

    /* Out of range ends the pointer for the window */
    if (!(Flags & POINTER_FLAG_INRANGE))
    {
        if (PointerPost(Window, WM_POINTERLEAVE, FlagParam, lParam, Sample))
            Posted = TRUE;
    }

    return Posted;
}

static
BOOLEAN
PointerWindowTakesTouch(
    _In_ PWND Window)
{
    return (Window->ExStyle2 & WS_EX2_TOUCHREGISTERED) != 0;
}

/**
 * @brief Builds a touch frame and posts it to every contact's window that is not registered for WM_TOUCH.
 */
VOID
NTAPI
UserPointerPostTouchFrame(
    _In_ PVOID DeviceKey,
    _Inout_updates_(Count) PPOINTER_CONTACT Contacts,
    _In_ ULONG Count)
{
    PPOINTER_DEVICE Device = PointerDeviceFromKey(DeviceKey);
    PPOINTER_FRAME Frame;
    PPOINTER_SAMPLE Sample;
    PPOINTER_CONTACT Contact;
    POINTER_TOUCH_INFO *Touch;
    POINTER_FLAGS Flags;
    DWORD Time = EngGetTickCount32();
    UINT64 Count64 = PointerPerformanceCount();
    DWORD KeyStates = PointerKeyStates();
    WPARAM wParam;
    PWND Window;
    ULONG Index;

    for (Index = 0; Index < Count; Index++)
        Contacts[Index].Posted = FALSE;

    if (!Device || Count == 0)
        return;

    Frame = PointerFrameCreate(Count);
    if (!Frame)
        return;

    for (Index = 0; Index < Count; Index++)
    {
        Contact = &Contacts[Index];
        Sample = &Frame->Samples[Index];
        Touch = &Sample->u.Touch;
        Sample->Type = PT_TOUCH;

        Flags = POINTER_FLAG_CONFIDENCE | (Contact->Change & (POINTER_FLAG_DOWN | POINTER_FLAG_UPDATE | POINTER_FLAG_UP));
        if (Contact->New)
            Flags |= POINTER_FLAG_NEW;
        if (Contact->InRange)
            Flags |= POINTER_FLAG_INRANGE;
        if (Contact->InContact)
            Flags |= POINTER_FLAG_INCONTACT | POINTER_FLAG_FIRSTBUTTON;
        if (Contact->Primary)
            Flags |= POINTER_FLAG_PRIMARY;
        if (Contact->Canceled)
            Flags |= POINTER_FLAG_CANCELED;

        if (Contact->Change & POINTER_FLAG_DOWN)
            Touch->pointerInfo.ButtonChangeType = POINTER_CHANGE_FIRSTBUTTON_DOWN;
        else if (Contact->Change & POINTER_FLAG_UP)
            Touch->pointerInfo.ButtonChangeType = POINTER_CHANGE_FIRSTBUTTON_UP;

        Touch->pointerInfo.pointerType = PT_TOUCH;
        Touch->pointerInfo.pointerId = Contact->PointerId;
        Touch->pointerInfo.frameId = Frame->FrameId;
        Touch->pointerInfo.pointerFlags = Flags;
        Touch->pointerInfo.sourceDevice = Device->Handle;
        Touch->pointerInfo.hwndTarget = Contact->Target;
        Touch->pointerInfo.ptPixelLocation = Contact->Point;
        Touch->pointerInfo.ptPixelLocationRaw = Contact->Point;
        Touch->pointerInfo.ptHimetricLocation = PointerPixelToHimetric(Contact->Point);
        Touch->pointerInfo.ptHimetricLocationRaw = Touch->pointerInfo.ptHimetricLocation;
        Touch->pointerInfo.dwTime = Time;
        Touch->pointerInfo.historyCount = 1;
        Touch->pointerInfo.dwKeyStates = KeyStates;
        Touch->pointerInfo.PerformanceCount = Count64;
        Touch->touchMask = Contact->TouchMask;
        Touch->rcContact = Contact->Contact;
        Touch->rcContactRaw = Contact->Contact;
        Touch->orientation = Contact->Orientation;
        Touch->pressure = Contact->Pressure;

        if (Contact->Report && Contact->ReportLength)
        {
            Sample->Report = ExAllocatePoolWithTag(PagedPool, Contact->ReportLength, USERTAG_POINTER);
            if (Sample->Report)
            {
                RtlCopyMemory(Sample->Report, Contact->Report, Contact->ReportLength);
                Sample->ReportLength = Contact->ReportLength;
                Sample->LinkCollection = Contact->LinkCollection;
            }
        }
    }

    PointerFramePublish(Frame);

    for (Index = 0; Index < Count; Index++)
    {
        Contact = &Contacts[Index];
        Sample = &Frame->Samples[Index];

        /* Hovering away from a window ends the pointer there */
        if (Contact->LeaveTarget)
        {
            Window = ValidateHwndNoErr(Contact->LeaveTarget);
            if (Window && !PointerWindowTakesTouch(Window))
            {
                wParam = MAKEWPARAM(Contact->PointerId, Sample->u.Info.pointerFlags & POINTER_WPARAM_FLAG_MASK);
                PointerPost(Window, WM_POINTERLEAVE, wParam,
                            MAKELPARAM(Contact->Point.x, Contact->Point.y), Sample);
            }
        }

        if (!Contact->Target)
            continue;

        Window = ValidateHwndNoErr(Contact->Target);
        if (!Window || PointerWindowTakesTouch(Window))
            continue;

        Contact->Posted = PointerPostContact(Window, Frame, Sample, Contact->HitTest, Contact->Enter);
    }

    PointerFrameRelease(Frame);
}

/* Retrieval */

static
VOID
PointerThreadTakeFrame(
    _In_ PTHREADINFO pti,
    _In_ PPOINTER_FRAME Frame)
{
    PPOINTER_THREAD State;
    PPOINTER_THREAD_ENTRY Entry;
    PPOINTER_THREAD_ENTRY Free;
    PPOINTER_SAMPLE Sample;
    PWND Window;
    ULONG Index;
    ULONG Slot;

    State = PointerThreadFind(pti, TRUE);
    if (!State)
        return;

    if (!Frame->Clock.AppRetrieve)
        Frame->Clock.AppRetrieve = PointerPerformanceCount();

    for (Index = 0; Index < Frame->Count; Index++)
    {
        Sample = &Frame->Samples[Index];

        Window = ValidateHwndNoErr(Sample->u.Info.hwndTarget);
        if (!Window || Window->head.pti != pti)
            continue;

        Entry = PointerThreadEntry(State, Sample->u.Info.pointerId);
        if (!Entry)
        {
            /* Reuse a slot of a pointer that has lifted, or the first empty one */
            Free = NULL;
            for (Slot = 0; Slot < POINTER_THREAD_SLOTS; Slot++)
            {
                Entry = &State->Entries[Slot];
                if (!Entry->Frame)
                {
                    Free = Entry;
                    break;
                }

                if (!Free && Entry->Frame != Frame &&
                    ((PointerEntrySample(Entry)->u.Info.pointerFlags & POINTER_FLAG_UP) ||
                     !(PointerEntrySample(Entry)->u.Info.pointerFlags & POINTER_FLAG_INRANGE)))
                {
                    Free = Entry;
                }
            }

            if (!Free)
                continue;

            Entry = Free;
        }

        if (Entry->Frame != Frame)
        {
            PointerFrameRelease(Entry->Frame);
            Frame->RefCount++;
            Entry->Frame = Frame;
            Entry->Promoted = FALSE;
        }

        Entry->PointerId = Sample->u.Info.pointerId;
        Entry->Index = Index;
    }
}

/* Mouse in pointer */

static
ATOM
PointerMiPAtom(VOID)
{
    if (!gPointerMiPAtom)
        gPointerMiPAtom = IntAddGlobalAtom(L"SysPointerMiP", TRUE);

    return gPointerMiPAtom;
}

static
ULONG
PointerWindowMiPFlags(
    _In_ PWND Window)
{
    ATOM Atom = PointerMiPAtom();

    if (!Atom)
        return 0;

    return HandleToUlong(UserGetProp(Window, Atom, TRUE));
}

static
VOID
PointerSetWindowMiPFlags(
    _In_ PWND Window,
    _In_ ULONG Flags)
{
    ATOM Atom = PointerMiPAtom();

    if (!Atom)
        return;

    if (Flags)
        UserSetProp(Window, Atom, UlongToHandle(Flags), TRUE);
    else
        UserRemoveProp(Window, Atom, TRUE);
}

static
BOOLEAN
PointerMiPForThread(
    _In_ PTHREADINFO pti)
{
    PPOINTER_PROCESS Process = PointerProcessFind(pti->ppi, FALSE);
    PPOINTER_THREAD State = PointerThreadFind(pti, FALSE);

    if (Process && (Process->MiPFlags & MIP_PROCESS_ENABLED))
        return TRUE;

    return State && (State->MiPForThread || State->MiPWindowOverride);
}

static
BOOLEAN
PointerMiPForWindow(
    _In_ PWND Window)
{
    PTHREADINFO pti = Window->head.pti;
    PPOINTER_PROCESS Process = PointerProcessFind(pti->ppi, FALSE);
    PPOINTER_THREAD State = PointerThreadFind(pti, FALSE);
    BOOLEAN Enabled = FALSE;
    ULONG WindowFlags;

    if ((Process && (Process->MiPFlags & MIP_PROCESS_ENABLED)) || (State && State->MiPForThread))
        Enabled = TRUE;

    if (State && State->MiPWindowOverride)
    {
        WindowFlags = PointerWindowMiPFlags(Window);
        if (WindowFlags & MIP_WINDOW_SET)
            Enabled = (WindowFlags & MIP_WINDOW_ENABLED) != 0;
    }

    return Enabled;
}

static
ULONG
PointerMouseButtonMask(
    _In_ UCHAR Button,
    _In_ WPARAM wParam)
{
    switch (Button)
    {
        case 1:
            return MK_LBUTTON;
        case 2:
            return MK_RBUTTON;
        case 3:
            return MK_MBUTTON;
        case 4:
            if (HIWORD(wParam) == XBUTTON1)
                return MK_XBUTTON1;
            if (HIWORD(wParam) == XBUTTON2)
                return MK_XBUTTON2;
            break;
    }

    return 0;
}

static
POINTER_BUTTON_CHANGE_TYPE
PointerMouseButtonChange(
    _In_ UCHAR Button,
    _In_ WPARAM wParam,
    _In_ BOOLEAN Pressed)
{
    ULONG Ordinal = Button;

    if (Button == 0)
        return POINTER_CHANGE_NONE;

    if (Button == 4)
        Ordinal = (HIWORD(wParam) == XBUTTON1) ? 4 : 5;

    return Pressed ? (Ordinal * 2 - 1) : (Ordinal * 2);
}

static
POINTER_FLAGS
PointerMouseButtonFlags(
    _In_ ULONG Buttons)
{
    POINTER_FLAGS Flags = POINTER_FLAG_INCONTACT;

    if (Buttons & MK_LBUTTON)
        Flags |= POINTER_FLAG_FIRSTBUTTON;
    if (Buttons & MK_RBUTTON)
        Flags |= POINTER_FLAG_SECONDBUTTON;
    if (Buttons & MK_MBUTTON)
        Flags |= POINTER_FLAG_THIRDBUTTON;
    if (Buttons & MK_XBUTTON1)
        Flags |= POINTER_FLAG_FOURTHBUTTON;
    if (Buttons & MK_XBUTTON2)
        Flags |= POINTER_FLAG_FIFTHBUTTON;

    return Flags;
}

static
const POINTER_MOUSE_MAP*
PointerMouseMapFind(
    _In_ UINT Message)
{
    ULONG Index;

    for (Index = 0; Index < RTL_NUMBER_OF(gPointerMouseMap); Index++)
    {
        if (gPointerMouseMap[Index].Mouse == Message)
            return &gPointerMouseMap[Index];
    }

    return NULL;
}

static
UINT
PointerMouseToNonClient(
    _In_ UINT Message)
{
    return Message - (WM_MOUSEMOVE - WM_NCMOUSEMOVE);
}

static
UINT
PointerMouseToClient(
    _In_ UINT Message)
{
    return Message + (WM_MOUSEMOVE - WM_NCMOUSEMOVE);
}

/**
 * @brief Turns a mouse message into the pointer message mouse in pointer mode delivers instead.
 */
static
BOOLEAN
PointerConvertMouse(
    _In_ PTHREADINFO pti,
    _In_ PPOINTER_THREAD State,
    _Inout_ PMSG Msg,
    _In_ UINT FilterMin,
    _In_ UINT FilterMax)
{
    const POINTER_MOUSE_MAP *Map;
    UINT Message = Msg->message;
    ULONG Buttons;
    ULONG Mask;
    BOOLEAN Pressed;
    BOOLEAN Released;
    BOOLEAN Wheel;
    POINTER_FLAGS Flags;
    POINTER_INFO Info;
    UINT Result;
    PWND Window;
    PWND Old;
    HWND OldHwnd;
    ULONG WindowFlags;

    Window = ValidateHwndNoErr(Msg->hwnd);
    if (!Window)
        return FALSE;

    /* A press that started over the frame keeps the button messages there until all buttons lift */
    if ((State->MouseState & MIP_PRESS_IN_FRAME) && Message >= WM_MOUSEMOVE && Message <= WM_XBUTTONDBLCLK &&
        Message != WM_MOUSEWHEEL)
    {
        Message = PointerMouseToNonClient(Message);
    }

    Buttons = (ULONG)MsqGetDownKeyState(pti->MessageQueue);
    Map = PointerMouseMapFind(Message);
    if (!Map)
        return FALSE;

    Mask = PointerMouseButtonMask(Map->Button, Msg->wParam);
    if (Map->Button != 0 && Mask == 0)
        return FALSE;

    Pressed = (Map->First & POINTER_FLAG_DOWN) != 0;
    Released = (Map->First & POINTER_FLAG_UP) != 0;
    Wheel = (Map->First & (POINTER_FLAG_WHEEL | POINTER_FLAG_HWHEEL)) != 0;

    /* The queue already saw the press, the pointer view wants the buttons from before it */
    if (Pressed)
        Buttons &= ~Mask;

    /* Moves and lifts with a button held stay in the area the press started in */
    if (!Pressed && !Wheel && (Buttons & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON | MK_XBUTTON1 | MK_XBUTTON2)))
    {
        if (Message >= WM_NCMOUSEMOVE && Message <= WM_NCXBUTTONDBLCLK && !(State->MouseState & MIP_PRESS_IN_FRAME))
            Map = PointerMouseMapFind(PointerMouseToClient(Message));
        else if (Message >= WM_MOUSEMOVE && Message <= WM_XBUTTONDBLCLK && (State->MouseState & MIP_PRESS_IN_FRAME))
            Map = PointerMouseMapFind(PointerMouseToNonClient(Message));

        if (!Map)
            return FALSE;
    }

    if (Pressed && !(Buttons & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON | MK_XBUTTON1 | MK_XBUTTON2)))
        Flags = Map->First;
    else if (Pressed || Released)
        Flags = Map->Other;
    else
        Flags = Map->First;

    Result = (Flags & POINTER_FLAG_DOWN) ? Map->Released : Map->Held;
    if (Pressed && (Flags & POINTER_FLAG_DOWN))
        Result = Map->Released;

    if (Map->Button != 0)
    {
        if (Pressed)
            Buttons |= Mask;
        else
            Buttons &= ~Mask;
    }

    if (Buttons & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON | MK_XBUTTON1 | MK_XBUTTON2))
    {
        Flags |= PointerMouseButtonFlags(Buttons);
    }
    else
    {
        Result = Map->Released;
        Flags = Map->First;
    }

    Flags |= POINTER_FLAG_INRANGE;

    if (FilterMin != 0 || FilterMax != 0)
    {
        if (Result < FilterMin || Result > FilterMax)
            return FALSE;
    }

    /* Primary flag stays off between a promoted press and the next sequence */
    if (State->MouseState & MIP_PROMOTION_DONE)
        State->MouseState &= ~(MIP_PROMOTION_DONE | MIP_DOWN_PROMOTED);
    if (!(State->MouseState & MIP_DOWN_PROMOTED))
        Flags |= POINTER_FLAG_PRIMARY;

    RtlZeroMemory(&Info, sizeof(Info));
    Info.pointerType = PT_MOUSE;
    Info.pointerId = POINTER_MOUSE_ID;
    Info.frameId = PointerNextFrameId();
    Info.pointerFlags = Flags;
    Info.sourceDevice = (HANDLE)(LONG_PTR)-1;
    Info.hwndTarget = Msg->hwnd;
    Info.ptPixelLocation = Msg->pt;
    Info.ptPixelLocationRaw = Msg->pt;
    Info.ptHimetricLocation = PointerPixelToHimetric(Msg->pt);
    Info.ptHimetricLocationRaw = Info.ptHimetricLocation;
    Info.dwTime = Msg->time;
    Info.historyCount = 1;
    Info.dwKeyStates = Buttons & (MK_SHIFT | MK_CONTROL);
    Info.PerformanceCount = PointerPerformanceCount();
    Info.ButtonChangeType = PointerMouseButtonChange(Map->Button, Msg->wParam, Pressed);
    if (Wheel)
        Info.InputData = (SHORT)HIWORD(Msg->wParam);

    /* The press area follows the first button down and is forgotten once all buttons lift */
    if ((Flags & POINTER_FLAG_DOWN) && Pressed)
    {
        if (Result == WM_NCPOINTERDOWN)
            State->MouseState |= MIP_PRESS_IN_FRAME;
        else
            State->MouseState &= ~MIP_PRESS_IN_FRAME;
    }
    else if (!(Flags & POINTER_FLAG_INCONTACT))
    {
        State->MouseState &= ~MIP_PRESS_IN_FRAME;
    }

    if ((Result == WM_POINTERUP || Result == WM_NCPOINTERUP) && (State->MouseState & MIP_DOWN_PROMOTED))
        State->MouseState = (State->MouseState | MIP_PROMOTION_DONE) & ~MIP_PROMOTE_MOVES;

    /* Leaving one of this thread's windows ends the pointer there */
    OldHwnd = State->MouseHwnd;
    if (OldHwnd && OldHwnd != Msg->hwnd)
    {
        Old = ValidateHwndNoErr(OldHwnd);
        if (Old && PointerMiPForWindow(Old))
        {
            UserPostMessage(OldHwnd, WM_POINTERLEAVE,
                            MAKEWPARAM(POINTER_MOUSE_ID, State->MouseInfo.pointerFlags & POINTER_WPARAM_FLAG_MASK),
                            MAKELPARAM(Msg->pt.x, Msg->pt.y));
        }
    }
    State->MouseHwnd = Msg->hwnd;

    WindowFlags = PointerWindowMiPFlags(Window);
    if (WindowFlags & MIP_WINDOW_LEFT)
        PointerSetWindowMiPFlags(Window, WindowFlags & ~MIP_WINDOW_LEFT);

    State->MouseMsg = *Msg;
    State->MouseMsgPending = TRUE;
    State->MouseInfo = Info;
    State->MouseState |= MIP_INFO_VALID;

    Msg->message = Result;
    if (Wheel)
        Msg->wParam = MAKEWPARAM(POINTER_MOUSE_ID, HIWORD(Msg->wParam));
    else
        Msg->wParam = MAKEWPARAM(POINTER_MOUSE_ID, Flags & POINTER_WPARAM_FLAG_MASK);
    Msg->lParam = MAKELPARAM(Msg->pt.x, Msg->pt.y);
    return TRUE;
}

/**
 * @brief Ends the mouse pointer in a window of another thread once the mouse moved to a different window.
 *
 * Leaving a window of the retrieving thread is handled while converting the mouse message.
 */
static
VOID
PointerMouseWindowChanged(
    _In_ PTHREADINFO pti,
    _In_opt_ HWND hWnd)
{
    PPOINTER_THREAD OldState;
    ULONG WindowFlags;
    HWND OldHwnd = gPointerLastMouseHwnd;
    PWND Old;

    if (OldHwnd == hWnd)
        return;

    gPointerLastMouseHwnd = hWnd;

    Old = OldHwnd ? ValidateHwndNoErr(OldHwnd) : NULL;
    if (!Old || !Old->head.pti || Old->head.pti == pti || !PointerMiPForThread(Old->head.pti))
        return;

    WindowFlags = PointerWindowMiPFlags(Old);
    if (WindowFlags & MIP_WINDOW_LEFT)
        return;

    PointerSetWindowMiPFlags(Old, WindowFlags | MIP_WINDOW_LEFT);

    OldState = PointerThreadFind(Old->head.pti, FALSE);
    if (!OldState)
        return;

    /* The other thread no longer has the mouse, so nothing it promoted is pending */
    OldState->MouseState &= ~(MIP_DOWN_PROMOTED | MIP_PROMOTION_DONE | MIP_PROMOTE_MOVES | MIP_PRESS_IN_FRAME);

    if ((OldState->MouseState & MIP_INFO_VALID) && PointerMiPForWindow(Old))
        UserPostMessage(OldHwnd, WM_POINTERLEAVE,
                        MAKEWPARAM(POINTER_MOUSE_ID, OldState->MouseInfo.pointerFlags & POINTER_WPARAM_FLAG_MASK), 0);

    if (OldState->MouseHwnd == OldHwnd)
        OldState->MouseHwnd = NULL;
}

/**
 * @brief Asks a window that is not active whether a pointer press should activate it.
 */
static
VOID
co_PointerActivate(
    _In_ PTHREADINFO pti,
    _In_ PMSG Msg)
{
    USER_REFERENCE_ENTRY Ref;
    PUSER_MESSAGE_QUEUE Queue = pti->MessageQueue;
    PWND Window;
    PWND Top;
    USHORT HitTest;
    LRESULT Result;
    BOOL DeactivateRemoved;

    Window = ValidateHwndNoErr(Msg->hwnd);
    if (!Window)
        return;

    Top = IntGetNonChildAncestor(Window);
    if (!Top || Top == UserGetDesktopWindow())
        return;

    DeactivateRemoved = !!(Queue->QF_flags & QF_EVENTDEACTIVATEREMOVED);

    UserRefObjectCo(Top, &Ref);

    if (Window == Queue->spwndActive && !DeactivateRemoved)
    {
        /* Same as a click: the press brings a background queue to the foreground */
        if (Queue != gpqForeground && !(Top->ExStyle & WS_EX_NOACTIVATE))
            co_IntMouseActivateWindow(Top);
        UserDerefObjectCo(Top);
        return;
    }

    HitTest = (Msg->message == WM_NCPOINTERDOWN) ? HIWORD(Msg->wParam) : HTCLIENT;

    Result = co_IntSendMessage(Msg->hwnd, WM_POINTERACTIVATE,
                               MAKEWPARAM(LOWORD(Msg->wParam), HitTest),
                               (LPARAM)UserHMGetHandle(Top));
    if ((Result == PA_ACTIVATE || Result == 0) &&
        (Top != Queue->spwndActive || DeactivateRemoved || Queue != gpqForeground))
    {
        co_IntMouseActivateWindow(Top);
    }
    UserDerefObjectCo(Top);
}

/**
 * @brief Runs for every message a thread retrieves.
 *
 * Posted pointer messages make their frame the thread's current pointer data,
 * hardware mouse messages become pointer messages in mouse in pointer mode.
 */
VOID
NTAPI
co_UserPointerMessageRetrieved(
    _In_ PTHREADINFO pti,
    _Inout_ PMSG Msg,
    _In_ LONG_PTR ExtraInfo,
    _In_ BOOL FromHardware,
    _In_ BOOL Remove,
    _In_ UINT FilterMin,
    _In_ UINT FilterMax)
{
    PUSER_MESSAGE_QUEUE Queue = pti->MessageQueue;
    PPOINTER_THREAD State;
    PPOINTER_FRAME Frame;
    PPOINTER_SAMPLE Sample;
    PWND Window;

    if (!FromHardware)
    {
        if (!PointerIsFrameMessage(Msg->message))
            return;

        Frame = PointerFrameLookup((UINT32)ExtraInfo);
        if (!Frame)
            return;

        PointerThreadTakeFrame(pti, Frame);

        if (!Remove)
            return;

        Sample = PointerFrameSample(Frame, LOWORD(Msg->wParam));
        if (!Sample)
            return;

        pti->InputSourceDevice = (Sample->Type == PT_PEN) ? POINTER_SOURCE_PEN : POINTER_SOURCE_TOUCH;
        pti->InputSourceOrigin = POINTER_SOURCE_HARDWARE;

        if (Msg->message == WM_POINTERDOWN || Msg->message == WM_NCPOINTERDOWN)
            co_PointerActivate(pti, Msg);
        return;
    }

    if (!PointerIsMouseMessage(Msg->message))
        return;

    /* Mouse input made from touch or pen was already seen as pointer input */
    if (((ULONG_PTR)ExtraInfo & POINTER_PROMOTED_MASK) == POINTER_PROMOTED_SIGNATURE)
        return;

    if (Msg->message == WM_MOUSEMOVE || Msg->message == WM_NCMOUSEMOVE)
        PointerMouseWindowChanged(pti, Msg->hwnd);

    /* Menu and move loops inside win32k track the mouse themselves */
    if (Queue->MenuOwner || Queue->MoveSize || (Queue->QF_flags & QF_CAPTURELOCKED))
        return;

    if (!PointerMiPForThread(pti))
        return;

    Window = ValidateHwndNoErr(Msg->hwnd);
    if (!Window || !PointerMiPForWindow(Window))
        return;

    State = PointerThreadFind(pti, TRUE);
    if (!State)
        return;

    if (!PointerConvertMouse(pti, State, Msg, FilterMin, FilterMax))
        State->MouseState &= ~MIP_INFO_VALID;
}

/* DefWindowProc */

static
VOID
PointerPromotePen(
    _In_ PPOINTER_SAMPLE Sample)
{
    MOUSEINPUT Input;
    LONG Width = UserGetSystemMetrics(SM_CXSCREEN);
    LONG Height = UserGetSystemMetrics(SM_CYSCREEN);
    POINT Point = Sample->u.Info.ptPixelLocation;
    POINTER_FLAGS Flags = Sample->u.Info.pointerFlags;

    if (Width <= 0 || Height <= 0)
        return;

    RtlZeroMemory(&Input, sizeof(Input));
    Input.dx = (LONG)((((LONGLONG)Point.x << 16) + Width - 1) / Width);
    Input.dy = (LONG)((((LONGLONG)Point.y << 16) + Height - 1) / Height);
    Input.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE;
    Input.dwExtraInfo = POINTER_PROMOTED_SIGNATURE;

    if (Flags & POINTER_FLAG_DOWN)
        Input.dwFlags |= (Flags & POINTER_FLAG_SECONDBUTTON) ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_LEFTDOWN;
    else if (Flags & POINTER_FLAG_UP)
        Input.dwFlags |= (Sample->u.Info.ButtonChangeType == POINTER_CHANGE_SECONDBUTTON_UP) ?
                         MOUSEEVENTF_RIGHTUP : MOUSEEVENTF_LEFTUP;

    UserSendMouseInput(&Input, FALSE);
}

/**
 * @brief Promotes the primary pointer of a frame message to mouse input.
 */
static
BOOLEAN
PointerPromote(
    _In_ PPOINTER_THREAD State,
    _In_ UINT32 PointerId)
{
    PPOINTER_THREAD_ENTRY Entry = PointerThreadEntry(State, PointerId);
    PPOINTER_SAMPLE Sample;
    POINTER_FLAGS Flags;

    if (!Entry)
        return FALSE;

    if (Entry->Promoted)
        return TRUE;

    Sample = PointerEntrySample(Entry);
    Flags = Sample->u.Info.pointerFlags;
    if (!(Flags & POINTER_FLAG_PRIMARY))
        return TRUE;

    /* A hovering finger does not move the mouse, a hovering pen does */
    if (Sample->Type == PT_TOUCH && !(Flags & (POINTER_FLAG_INCONTACT | POINTER_FLAG_UP)))
        return TRUE;

    Entry->Promoted = TRUE;
    gPointerPromotingId = (USHORT)PointerId;

    if (Sample->Type == PT_TOUCH)
        UserTouchPromotePointer(Sample->u.Info.ptPixelLocation, Flags & (POINTER_FLAG_DOWN | POINTER_FLAG_UPDATE | POINTER_FLAG_UP));
    else if (Sample->Type == PT_PEN)
        PointerPromotePen(Sample);

    if (Flags & POINTER_FLAG_UP)
        gPointerPromotingId = 0;

    return TRUE;
}

/* Hands the mouse message a pointer message was made from back to the window */
static
VOID
PointerPromoteMouse(
    _In_ PPOINTER_THREAD State,
    _In_ UINT Message)
{
    MSG Msg;

    if (Message == WM_POINTERDOWN || Message == WM_NCPOINTERDOWN)
    {
        State->MouseState |= MIP_DOWN_PROMOTED;
        State->MouseState &= ~(MIP_PROMOTION_DONE | MIP_PROMOTE_MOVES);
    }
    else if (State->MouseInfo.pointerFlags & (POINTER_FLAG_FIRSTBUTTON | POINTER_FLAG_SECONDBUTTON |
                                              POINTER_FLAG_THIRDBUTTON | POINTER_FLAG_FOURTHBUTTON |
                                              POINTER_FLAG_FIFTHBUTTON))
    {
        State->MouseState &= ~MIP_PROMOTE_MOVES;
    }
    else
    {
        State->MouseState |= MIP_PROMOTE_MOVES;
    }

    if (!State->MouseMsgPending)
        return;

    State->MouseMsgPending = FALSE;
    Msg = State->MouseMsg;
    MsqPostMessage(State->Thread, &Msg, FALSE, QS_POSTMESSAGE | QS_ALLPOSTMESSAGE, 0, POINTER_PROMOTED_SIGNATURE);
}

LRESULT
NTAPI
UserPointerDefWindowProc(
    _In_ PWND Window,
    _In_ UINT Message,
    _In_ WPARAM wParam,
    _In_ LPARAM lParam)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
    PPOINTER_THREAD State;
    PWND Parent;
    UINT32 PointerId = LOWORD(wParam);

    switch (Message)
    {
        case WM_POINTERACTIVATE:
            Parent = (Window->style & WS_CHILD) ? IntGetParent(Window) : NULL;
            if (Parent)
                return co_IntSendMessage(UserHMGetHandle(Parent), Message, wParam, lParam);
            return PA_ACTIVATE;

        case WM_POINTERDOWN:
        case WM_POINTERUPDATE:
        case WM_POINTERUP:
        case WM_NCPOINTERDOWN:
        case WM_NCPOINTERUPDATE:
        case WM_NCPOINTERUP:
        case WM_POINTERWHEEL:
        case WM_POINTERHWHEEL:
            State = PointerThreadFind(pti, FALSE);
            if (!State)
                break;

            if (PointerId == POINTER_MOUSE_ID)
                PointerPromoteMouse(State, Message);
            else
                PointerPromote(State, PointerId);
            break;
    }

    return 0;
}

/* Synthetic pens */

static
VOID
PointerPenPost(
    _In_ PPOINTER_DEVICE Device,
    _In_ PPOINTER_FRAME Frame,
    _In_ UINT Message,
    _In_ BOOLEAN NonClientAware)
{
    PPOINTER_PEN_STATE Pen = &Device->Pen;
    PPOINTER_SAMPLE Sample = &Frame->Samples[0];
    BOOLEAN Client = (Pen->HitTest == HTCLIENT) || !NonClientAware;
    WPARAM wParam;
    LPARAM lParam;
    PWND Window;

    Window = ValidateHwndNoErr(Pen->Target);
    if (!Window || PointerWindowTakesTouch(Window))
        return;

    if (!Client)
        Message -= (WM_POINTERUPDATE - WM_NCPOINTERUPDATE);

    wParam = MAKEWPARAM(Pen->PointerId, Client ? (Sample->u.Info.pointerFlags & POINTER_WPARAM_FLAG_MASK) : Pen->HitTest);
    lParam = MAKELPARAM(Sample->u.Info.ptPixelLocation.x, Sample->u.Info.ptPixelLocation.y);

    if (Message == WM_POINTERUPDATE || Message == WM_NCPOINTERUPDATE)
    {
        if (PointerCoalesce(Window, Message, wParam, lParam, Frame, Sample))
            return;
    }

    PointerPost(Window, Message, wParam, lParam, Sample);
}

/**
 * @brief Moves a synthetic pen through hover, contact and lift for one injected sample.
 */
static
VOID
PointerPenInject(
    _In_ PPOINTER_DEVICE Device,
    _In_ const POINTER_PEN_INFO *Input)
{
    PPOINTER_PEN_STATE Pen = &Device->Pen;
    POINTER_FLAGS Flags = Input->pointerInfo.pointerFlags;
    POINT Point = Input->pointerInfo.ptPixelLocation;
    PPOINTER_FRAME Frame;
    POINTER_PEN_INFO *Info;
    BOOLEAN InRange = (Flags & (POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT | POINTER_FLAG_DOWN)) != 0;
    BOOLEAN NewPointer = FALSE;
    USHORT HitTest = HTNOWHERE;
    HWND Under = NULL;
    PWND Window;

    if (!Pen->InRange && !InRange)
        return;

    if (!Pen->InRange)
    {
        Pen->PointerId = UserPointerNewId();
        Pen->InRange = TRUE;
        NewPointer = TRUE;
        PointerNotifyListeners(Device, WM_POINTERDEVICEINRANGE, Device->DeviceType);

        Window = UserPointerRedirectWindow(Device->Key, PT_PEN);
        if (Window)
            Pen->Redirect = UserHMGetHandle(Window);
    }

    /* A pen in contact stays with the window it touched, a redirected one with the input target */
    if (Pen->Redirect)
    {
        Under = Pen->Redirect;
        HitTest = HTCLIENT;
    }
    else if (!Pen->InContact || NewPointer)
    {
        Window = co_WinPosWindowFromPoint(NULL, &Point, &HitTest, FALSE);
        if (Window && HitTest == HTCLIENT)
            Window = IntCompInputWindowFromPoint(Window, Point, 4);
        if (Window)
            Under = UserHMGetHandle(Window);
    }
    else
    {
        Under = Pen->Target;
        HitTest = Pen->HitTest;
    }

    Frame = PointerFrameCreate(1);
    if (!Frame)
        return;

    Frame->Samples[0].Type = PT_PEN;
    Info = &Frame->Samples[0].u.Pen;
    *Info = *Input;
    Info->pointerInfo.pointerType = PT_PEN;
    Info->pointerInfo.pointerId = Pen->PointerId;
    Info->pointerInfo.frameId = Frame->FrameId;
    Info->pointerInfo.sourceDevice = Device->Handle;
    Info->pointerInfo.ptPixelLocationRaw = Point;
    Info->pointerInfo.ptHimetricLocation = PointerPixelToHimetric(Point);
    Info->pointerInfo.ptHimetricLocationRaw = Info->pointerInfo.ptHimetricLocation;
    if (Info->pointerInfo.dwTime == 0)
        Info->pointerInfo.dwTime = EngGetTickCount32();
    if (Info->pointerInfo.PerformanceCount == 0)
        Info->pointerInfo.PerformanceCount = PointerPerformanceCount();
    Info->pointerInfo.historyCount = 1;
    Info->pointerInfo.dwKeyStates = PointerKeyStates();
    Info->pointerInfo.pointerFlags = (Flags & ~POINTER_FLAG_NEW) | POINTER_FLAG_PRIMARY | POINTER_FLAG_CONFIDENCE;
    if (NewPointer)
        Info->pointerInfo.pointerFlags |= POINTER_FLAG_NEW;
    if (Flags & POINTER_FLAG_DOWN)
        Info->pointerInfo.ButtonChangeType = (Info->penFlags & PEN_FLAG_BARREL) ? POINTER_CHANGE_SECONDBUTTON_DOWN :
                                                                                 POINTER_CHANGE_FIRSTBUTTON_DOWN;
    else if (Flags & POINTER_FLAG_UP)
        Info->pointerInfo.ButtonChangeType = (Info->penFlags & PEN_FLAG_BARREL) ? POINTER_CHANGE_SECONDBUTTON_UP :
                                                                                 POINTER_CHANGE_FIRSTBUTTON_UP;

    PointerFramePublish(Frame);

    /* Hovering into another window leaves the old one */
    if (Pen->Target && Under != Pen->Target && !Pen->InContact)
    {
        Info->pointerInfo.hwndTarget = Pen->Target;
        PointerPenPost(Device, Frame, WM_POINTERLEAVE, FALSE);
        Pen->Target = NULL;
    }

    if (!Pen->Target && Under)
    {
        Pen->Target = Under;
        Pen->HitTest = HitTest;
        Info->pointerInfo.hwndTarget = Under;
        PointerPenPost(Device, Frame, WM_POINTERENTER, FALSE);
    }

    Info->pointerInfo.hwndTarget = Pen->Target;
    Pen->Point = Point;

    if (Flags & POINTER_FLAG_DOWN)
    {
        Pen->InContact = TRUE;
        Pen->HitTest = HitTest;
        PointerPenPost(Device, Frame, WM_POINTERDOWN, TRUE);
    }
    else if (Flags & POINTER_FLAG_UP)
    {
        PointerPenPost(Device, Frame, WM_POINTERUP, TRUE);
        Pen->InContact = FALSE;
    }
    else if (InRange)
    {
        if (!Pen->InContact)
            Pen->HitTest = HitTest;
        PointerPenPost(Device, Frame, WM_POINTERUPDATE, TRUE);
    }

    if (!InRange || (Flags & POINTER_FLAG_CANCELED) || ((Flags & POINTER_FLAG_UP) && !(Flags & POINTER_FLAG_INRANGE)))
    {
        PointerPenPost(Device, Frame, WM_POINTERLEAVE, FALSE);
        PointerNotifyListeners(Device, WM_POINTERDEVICEOUTOFRANGE, Device->DeviceType);
        RtlZeroMemory(Pen, sizeof(*Pen));
    }

    PointerFrameRelease(Frame);
}

/* Synthetic touch pads */

static
VOID
PointerTouchpadSend(
    _In_ DWORD Flags,
    _In_ LONG dx,
    _In_ LONG dy,
    _In_ LONG Data)
{
    MOUSEINPUT Input;

    RtlZeroMemory(&Input, sizeof(Input));
    Input.dx = dx;
    Input.dy = dy;
    Input.mouseData = (DWORD)Data;
    Input.dwFlags = Flags;
    UserSendMouseInput(&Input, FALSE);
}

/**
 * @brief Turns one frame of touch pad contacts into what a precision touch pad does with them.
 *
 * One finger moves the cursor, two fingers scroll and a short tap clicks, two fingers for the right button.
 */
static
VOID
PointerTouchpadInject(
    _Inout_ PPOINTER_DEVICE Device,
    _In_reads_(Count) const POINTER_TYPE_INFO *Contacts,
    _In_ ULONG Count)
{
    PPOINTER_TOUCHPAD_STATE Pad = &Device->Pad;
    POINTER_FLAGS Flags;
    BOOLEAN Canceled = FALSE;
    LONGLONG SumX = 0;
    LONGLONG SumY = 0;
    ULONG Fingers = 0;
    DWORD Now = EngGetTickCount32();
    POINT Center;
    LONG dx;
    LONG dy;
    ULONG Index;

    for (Index = 0; Index < Count; Index++)
    {
        Flags = Contacts[Index].touchInfo.pointerInfo.pointerFlags;
        if (Flags & POINTER_FLAG_CANCELED)
            Canceled = TRUE;

        if (!(Flags & POINTER_FLAG_INCONTACT) || (Flags & (POINTER_FLAG_UP | POINTER_FLAG_CANCELED)))
            continue;

        SumX += Contacts[Index].touchInfo.pointerInfo.ptPixelLocation.x;
        SumY += Contacts[Index].touchInfo.pointerInfo.ptPixelLocation.y;
        Fingers++;
    }

    if (Fingers == 0)
    {
        /* Everything lifted, a short touch that stayed put is a tap */
        if (Pad->Fingers && !Canceled && !Pad->Canceled &&
            Now - Pad->StartTime <= POINTER_TOUCHPAD_TAP_TIME && Pad->Travel <= POINTER_TOUCHPAD_TAP_SLOP)
        {
            if (Pad->MaxFingers == 1)
            {
                PointerTouchpadSend(MOUSEEVENTF_LEFTDOWN, 0, 0, 0);
                PointerTouchpadSend(MOUSEEVENTF_LEFTUP, 0, 0, 0);
            }
            else if (Pad->MaxFingers == 2)
            {
                PointerTouchpadSend(MOUSEEVENTF_RIGHTDOWN, 0, 0, 0);
                PointerTouchpadSend(MOUSEEVENTF_RIGHTUP, 0, 0, 0);
            }
        }

        RtlZeroMemory(Pad, sizeof(*Pad));
        return;
    }

    Center.x = (LONG)(SumX / Fingers);
    Center.y = (LONG)(SumY / Fingers);

    if (Pad->Fingers == 0)
    {
        Pad->StartTime = Now;
        Pad->Travel = 0;
        Pad->MaxFingers = Fingers;
    }
    else if (Fingers == Pad->Fingers)
    {
        dx = Center.x - Pad->Last.x;
        dy = Center.y - Pad->Last.y;
        Pad->Travel += abs(dx) + abs(dy);

        if (Fingers == 1 && (dx || dy))
            PointerTouchpadSend(MOUSEEVENTF_MOVE, dx, dy, 0);
        else if (Fingers == 2)
        {
            /* Content follows the fingers */
            if (dy)
                PointerTouchpadSend(MOUSEEVENTF_WHEEL, 0, 0, dy * POINTER_TOUCHPAD_SCROLL_SCALE);
            if (dx)
                PointerTouchpadSend(MOUSEEVENTF_HWHEEL, 0, 0, -dx * POINTER_TOUCHPAD_SCROLL_SCALE);
        }
    }

    Pad->MaxFingers = max(Pad->MaxFingers, Fingers);
    Pad->Canceled |= Canceled;
    Pad->Fingers = Fingers;
    Pad->Last = Center;
}

/* Touch injection */

static
BOOLEAN
PointerInjectedTimeValid(
    _Inout_ PPOINTER_DEVICE Device,
    _In_ DWORD Time)
{
    DWORD Now = EngGetTickCount32();

    if (Time == 0 && Device->LastTime == 0)
        return TRUE;

    if (Device->LastTime == 0 && Time != 0 && !Device->LastTimeDropped)
        return FALSE;

    if (Time == Device->LastTime)
        return FALSE;

    return (Now - Time) <= POINTER_INJECT_TIME_SLACK;
}

static
BOOLEAN
PointerInjectedCountValid(
    _In_ PPOINTER_DEVICE Device,
    _In_ ULONGLONG Count)
{
    LARGE_INTEGER Frequency;
    ULONGLONG Now = (ULONGLONG)KeQueryPerformanceCounter(&Frequency).QuadPart;

    if (Count == Device->LastCount || Frequency.QuadPart == 0 || Count > Now)
        return FALSE;

    return ((Now - Count) * 1000) / (ULONGLONG)Frequency.QuadPart <= POINTER_INJECT_TIME_SLACK;
}

/**
 * @brief Checks the fields an injected contact must leave to the system.
 */
static
BOOLEAN
PointerInjectedContactValid(
    _In_ const POINTER_TOUCH_INFO *Contact,
    _In_ ULONG MaxCount)
{
    POINTER_FLAGS Flags = Contact->pointerInfo.pointerFlags & ~POINTER_FLAG_CANCELED;

    if (Contact->pointerInfo.pointerId >= MaxCount || Contact->pointerInfo.pointerType != PT_TOUCH)
        return FALSE;

    switch (Flags)
    {
        case POINTER_FLAG_UPDATE:
        case POINTER_FLAG_UPDATE | POINTER_FLAG_INRANGE:
        case POINTER_FLAG_UPDATE | POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT:
        case POINTER_FLAG_DOWN | POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT:
        case POINTER_FLAG_UP | POINTER_FLAG_INRANGE:
        case POINTER_FLAG_UP:
            break;
        default:
            return FALSE;
    }

    if ((Contact->touchMask & TOUCH_MASK_ORIENTATION) && Contact->orientation >= 360)
        return FALSE;
    if ((Contact->touchMask & TOUCH_MASK_PRESSURE) && Contact->pressure > 65000)
        return FALSE;

    if (Contact->touchFlags != 0 || Contact->pointerInfo.frameId != 0)
        return FALSE;
    if (Contact->rcContactRaw.left || Contact->rcContactRaw.top || Contact->rcContactRaw.right || Contact->rcContactRaw.bottom)
        return FALSE;
    if (Contact->pointerInfo.sourceDevice || Contact->pointerInfo.hwndTarget)
        return FALSE;
    if (Contact->pointerInfo.ptHimetricLocation.x || Contact->pointerInfo.ptHimetricLocation.y)
        return FALSE;
    if (Contact->pointerInfo.ptPixelLocationRaw.x || Contact->pointerInfo.ptPixelLocationRaw.y)
        return FALSE;
    if (Contact->pointerInfo.ptHimetricLocationRaw.x || Contact->pointerInfo.ptHimetricLocationRaw.y)
        return FALSE;
    if (Contact->pointerInfo.historyCount || Contact->pointerInfo.InputData || Contact->pointerInfo.dwKeyStates)
        return FALSE;

    return Contact->pointerInfo.ButtonChangeType == POINTER_CHANGE_NONE;
}

static
BOOLEAN
PointerSlotActive(
    _In_ POINTER_FLAGS Flags)
{
    return Flags != POINTER_FLAG_UPDATE && Flags != POINTER_FLAG_UP;
}

static
BOOLEAN
PointerSlotIdle(
    _In_ POINTER_FLAGS Flags)
{
    return Flags == POINTER_FLAG_UPDATE || Flags == (POINTER_FLAG_UPDATE | POINTER_FLAG_INRANGE) ||
           Flags == POINTER_FLAG_UP || Flags == (POINTER_FLAG_UP | POINTER_FLAG_INRANGE);
}

static
BOOLEAN
PointerSlotTouching(
    _In_ POINTER_FLAGS Flags)
{
    return Flags == (POINTER_FLAG_DOWN | POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT) ||
           Flags == (POINTER_FLAG_UPDATE | POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT);
}

/**
 * @brief Checks that an injected frame continues what the previous one left.
 */
static
BOOLEAN
PointerInjectedFrameValid(
    _In_ PPOINTER_DEVICE Device,
    _In_reads_(Count) const POINTER_TOUCH_INFO *Contacts,
    _In_ ULONG Count)
{
    PPOINTER_INJECTED_SLOT Slot;
    POINTER_FLAGS Flags;
    BOOLEAN SamePoint;
    BOOLEAN Hovering;
    RECTL Screen;
    ULONG Index;
    ULONG Other;

    Screen.left = UserGetSystemMetrics(SM_XVIRTUALSCREEN);
    Screen.top = UserGetSystemMetrics(SM_YVIRTUALSCREEN);
    Screen.right = Screen.left + UserGetSystemMetrics(SM_CXVIRTUALSCREEN);
    Screen.bottom = Screen.top + UserGetSystemMetrics(SM_CYVIRTUALSCREEN);

    for (Index = 0; Index < Count; Index++)
    {
        if (!RECTL_bPointInRect(&Screen, Contacts[Index].pointerInfo.ptPixelLocation.x,
                                Contacts[Index].pointerInfo.ptPixelLocation.y))
        {
            return FALSE;
        }
    }

    /* Every contact still down or hovering has to be reported again */
    for (Index = 0; Index < Device->MaxContacts; Index++)
    {
        if (!PointerSlotActive(Device->Slots[Index].Flags))
            continue;

        for (Other = 0; Other < Count; Other++)
        {
            if (Contacts[Other].pointerInfo.pointerId == Index)
                break;
        }

        if (Other == Count)
            return FALSE;
    }

    for (Index = 0; Index < Count; Index++)
    {
        Flags = Contacts[Index].pointerInfo.pointerFlags;
        Slot = &Device->Slots[Contacts[Index].pointerInfo.pointerId];
        SamePoint = Contacts[Index].pointerInfo.ptPixelLocation.x == Slot->Point.x &&
                    Contacts[Index].pointerInfo.ptPixelLocation.y == Slot->Point.y;

        if (Flags & POINTER_FLAG_CANCELED)
        {
            if (Flags != (POINTER_FLAG_UPDATE | POINTER_FLAG_CANCELED) && Flags != (POINTER_FLAG_UP | POINTER_FLAG_CANCELED))
                return FALSE;
            Flags &= ~POINTER_FLAG_CANCELED;
        }

        Hovering = (Flags & POINTER_FLAG_INRANGE) && Flags != (POINTER_FLAG_UP | POINTER_FLAG_INRANGE);

        if (Flags == (POINTER_FLAG_DOWN | POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT) ||
            Flags == (POINTER_FLAG_UPDATE | POINTER_FLAG_INRANGE))
        {
            if (!PointerSlotIdle(Slot->Flags))
                return FALSE;
            continue;
        }

        if (Flags == POINTER_FLAG_UPDATE)
        {
            if (Slot->Flags != (POINTER_FLAG_UPDATE | POINTER_FLAG_INRANGE) &&
                Slot->Flags != (POINTER_FLAG_UP | POINTER_FLAG_INRANGE))
            {
                return FALSE;
            }
        }
        else if (Flags == (POINTER_FLAG_UPDATE | POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT) ||
                 Flags == POINTER_FLAG_UP || Flags == (POINTER_FLAG_UP | POINTER_FLAG_INRANGE))
        {
            if (!PointerSlotTouching(Slot->Flags))
                return FALSE;
        }

        if (!Hovering && !SamePoint)
            return FALSE;
    }

    return TRUE;
}

/* Cancels whatever an injector left touching or hovering */
static
VOID
PointerInjectedCancelAll(
    _In_ PPOINTER_DEVICE Device)
{
    POINTER_TOUCH_INFO *Contacts;
    ULONG Count = 0;
    ULONG Index;
    PPOINTER_INJECTED_SLOT Slot;

    Contacts = PointerAllocate(Device->MaxContacts * sizeof(*Contacts));
    if (!Contacts)
        return;

    for (Index = 0; Index < Device->MaxContacts; Index++)
    {
        Slot = &Device->Slots[Index];
        if (!PointerSlotActive(Slot->Flags))
            continue;

        RtlZeroMemory(&Contacts[Count], sizeof(Contacts[Count]));
        Contacts[Count].pointerInfo.pointerType = PT_TOUCH;
        Contacts[Count].pointerInfo.pointerId = Index;
        Contacts[Count].pointerInfo.ptPixelLocation = Slot->Point;
        Contacts[Count].pointerInfo.pointerFlags = POINTER_FLAG_CANCELED |
            ((Slot->Flags & POINTER_FLAG_INCONTACT) ? POINTER_FLAG_UP : POINTER_FLAG_UPDATE);
        Count++;
        Slot->Flags = POINTER_FLAG_UPDATE;
    }

    if (Count != 0)
        UserTouchInjectFrame(Device->Key, Contacts, Count);

    ExFreePoolWithTag(Contacts, USERTAG_POINTER);
}

static
int
__cdecl
PointerCompareContacts(
    _In_ const void *First,
    _In_ const void *Second)
{
    UINT32 Left = ((const POINTER_TOUCH_INFO *)First)->pointerInfo.pointerId;
    UINT32 Right = ((const POINTER_TOUCH_INFO *)Second)->pointerInfo.pointerId;

    return (Left > Right) - (Left < Right);
}

static
BOOLEAN
PointerSortContacts(
    _Inout_updates_(Count) POINTER_TOUCH_INFO *Contacts,
    _In_ ULONG Count)
{
    ULONG Index;

    qsort(Contacts, Count, sizeof(*Contacts), PointerCompareContacts);

    for (Index = 1; Index < Count; Index++)
    {
        if (Contacts[Index].pointerInfo.pointerId == Contacts[Index - 1].pointerInfo.pointerId)
            return FALSE;
    }

    return TRUE;
}

static
BOOLEAN
PointerAnyInjectedActive(
    _In_ PPOINTER_DEVICE Device)
{
    ULONG Index;

    for (Index = 0; Index < Device->MaxContacts; Index++)
    {
        if (PointerSlotActive(Device->Slots[Index].Flags))
            return TRUE;
    }

    return FALSE;
}

/**
 * @brief Validates an injected touch frame and feeds it to the touch stack.
 */
static
BOOLEAN
PointerInjectTouch(
    _In_ PPOINTER_DEVICE Device,
    _Inout_updates_(Count) POINTER_TOUCH_INFO *Contacts,
    _In_ ULONG Count)
{
    DWORD Time = Contacts[0].pointerInfo.dwTime;
    ULONGLONG PerfCount = Contacts[0].pointerInfo.PerformanceCount;
    BOOLEAN ByTime;
    ULONG Index;

    if (Count > Device->MaxContacts)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    if (!PointerSortContacts(Contacts, Count))
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    for (Index = 0; Index < Count; Index++)
    {
        if (!PointerInjectedContactValid(&Contacts[Index], Device->MaxContacts))
        {
            EngSetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }
    }

    /* A frame may be stamped with a tick time or a performance count but never both */
    if ((Time && PerfCount) || (Device->LastTime && PerfCount) || (Device->LastCount && Time))
    {
        PointerInjectedCancelAll(Device);
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    /* Nothing touching means the previous sequence is over */
    if (!PointerAnyInjectedActive(Device))
    {
        Device->LastTime = 0;
        Device->LastTimeDropped = FALSE;
        Device->LastCount = 0;
    }

    ByTime = (PerfCount == 0 && Device->LastCount == 0);
    if (ByTime ? !PointerInjectedTimeValid(Device, Time) : !PointerInjectedCountValid(Device, PerfCount))
    {
        PointerInjectedCancelAll(Device);
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    if (!PointerInjectedFrameValid(Device, Contacts, Count))
    {
        PointerInjectedCancelAll(Device);
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    for (Index = 0; Index < Device->MaxContacts; Index++)
        Device->Slots[Index].Flags = POINTER_FLAG_UP;

    for (Index = 0; Index < Count; Index++)
    {
        Device->Slots[Contacts[Index].pointerInfo.pointerId].Flags =
            Contacts[Index].pointerInfo.pointerFlags & ~POINTER_FLAG_CANCELED;
        Device->Slots[Contacts[Index].pointerInfo.pointerId].Point = Contacts[Index].pointerInfo.ptPixelLocation;
    }

    if (ByTime)
    {
        Device->LastTimeDropped = (Device->LastTime != 0 && Time == 0);
        Device->LastTime = Time;
    }
    else
    {
        Device->LastCount = PerfCount;
    }

    UserTouchInjectFrame(Device->Key, Contacts, Count);
    return TRUE;
}

/* Cleanup */

static
VOID
PointerThreadFree(
    _In_ PPOINTER_THREAD State)
{
    ULONG Index;

    for (Index = 0; Index < POINTER_THREAD_SLOTS; Index++)
        PointerFrameRelease(State->Entries[Index].Frame);

    RemoveEntryList(&State->Link);
    ExFreePoolWithTag(State, USERTAG_POINTER);
}

VOID
NTAPI
UserPointerThreadCleanup(
    _In_ PTHREADINFO pti)
{
    PPOINTER_THREAD State = PointerThreadFind(pti, FALSE);

    if (State)
        PointerThreadFree(State);
}

VOID
NTAPI
UserPointerProcessCleanup(
    _In_ PPROCESSINFO ppi)
{
    PPOINTER_PROCESS Process = PointerProcessFind(ppi, FALSE);
    PPOINTER_LISTENER Listener;
    PPOINTER_DEVICE Device;
    PLIST_ENTRY Entry;

    Entry = gPointerDevices.Flink;
    while (Entry != &gPointerDevices)
    {
        Device = CONTAINING_RECORD(Entry, POINTER_DEVICE, Link);
        Entry = Entry->Flink;

        if (Device->Owner == ppi)
        {
            if (Device->Slots)
                PointerInjectedCancelAll(Device);
            PointerDeviceDestroy(Device);
        }
    }

    Entry = gPointerListeners.Flink;
    while (Entry != &gPointerListeners)
    {
        Listener = CONTAINING_RECORD(Entry, POINTER_LISTENER, Link);
        Entry = Entry->Flink;

        if (Listener->Process == ppi)
        {
            RemoveEntryList(&Listener->Link);
            ExFreePoolWithTag(Listener, USERTAG_POINTER);
        }
    }

    if (Process)
    {
        RemoveEntryList(&Process->Link);
        ExFreePoolWithTag(Process, USERTAG_POINTER);
    }
}

/* System calls: pointer data */

static
BOOLEAN
PointerCopyRow(
    _In_ PPOINTER_FRAME Frame,
    _In_ HWND Target,
    _In_ ULONG Size,
    _Out_writes_bytes_opt_(Space) PUCHAR Buffer,
    _In_ ULONG Space,
    _Out_ PULONG Pointers)
{
    ULONG Index;
    ULONG Count = 0;

    for (Index = 0; Index < Frame->Count; Index++)
    {
        if (Frame->Samples[Index].u.Info.hwndTarget == Target)
            Count++;
    }

    *Pointers = Count;
    if (!Buffer || Space < Count * Size)
        return FALSE;

    for (Index = 0; Index < Frame->Count; Index++)
    {
        if (Frame->Samples[Index].u.Info.hwndTarget != Target)
            continue;

        RtlCopyMemory(Buffer, &Frame->Samples[Index].u, Size);
        Buffer += Size;
    }

    return TRUE;
}

/**
 * @brief Collects pointer, history or frame data for one pointer the thread is processing.
 */
static
BOOLEAN
PointerGatherInfo(
    _In_ PPOINTER_THREAD_ENTRY Entry,
    _In_ POINTER_INPUT_TYPE Type,
    _In_ BOOLEAN History,
    _In_ BOOLEAN WholeFrame,
    _Out_writes_bytes_opt_(Space) PUCHAR Buffer,
    _In_ ULONG Space,
    _Out_ PULONG Rows,
    _Out_ PULONG Pointers)
{
    PPOINTER_SAMPLE Sample = PointerEntrySample(Entry);
    PPOINTER_FRAME Frame = Entry->Frame;
    PPOINTER_SAMPLE Older;
    ULONG Size = PointerInfoSize(Type);
    ULONG Wanted;
    ULONG Count = 0;
    ULONG RowPointers;

    if (Type != PT_POINTER && Type != Sample->Type)
    {
        EngSetLastError(ERROR_DATATYPE_MISMATCH);
        return FALSE;
    }

    Wanted = History ? max(Sample->u.Info.historyCount, 1) : 1;

    if (WholeFrame)
    {
        PointerCopyRow(Frame, Sample->u.Info.hwndTarget, Size, Buffer, Space, Pointers);
        RowPointers = *Pointers;

        /* Older rows follow the newest one for as long as they fit */
        while (Frame && Count < Wanted)
        {
            ULONG Got;

            if (Buffer && Space >= RowPointers * Size)
            {
                if (PointerCopyRow(Frame, Sample->u.Info.hwndTarget, Size, Buffer, Space, &Got))
                {
                    Buffer += Got * Size;
                    Space -= Got * Size;
                }
            }

            Count++;
            Frame = Frame->Older;
        }

        *Rows = Count;
        return TRUE;
    }

    *Pointers = 1;
    while (Frame && Count < Wanted)
    {
        Older = PointerFrameSample(Frame, Sample->u.Info.pointerId);
        if (!Older)
            break;

        if (Buffer && Space >= Size)
        {
            RtlCopyMemory(Buffer, &Older->u, Size);
            Buffer += Size;
            Space -= Size;
        }

        Count++;
        Frame = Frame->Older;
    }

    *Rows = Count;
    return TRUE;
}

BOOL
APIENTRY
NtUserGetPointerInfoList(
    _In_ UINT32 PointerId,
    _In_ DWORD PointerType,
    _In_ UINT_PTR History,
    _In_ UINT_PTR WholeFrame,
    _In_ UINT32 InfoSize,
    _Inout_ UINT32 *EntriesCount,
    _Inout_ UINT32 *PointerCount,
    _Out_writes_bytes_opt_(*EntriesCount * *PointerCount * InfoSize) PVOID Buffer)
{
    PTHREADINFO pti;
    PPOINTER_THREAD State;
    PPOINTER_THREAD_ENTRY Entry;
    PUCHAR Staging = NULL;
    UINT32 Rows = 0;
    UINT32 Pointers = 0;
    ULONGLONG Bytes = 0;
    ULONG GotRows;
    ULONG GotPointers;
    BOOL Ret = FALSE;

    UserEnterShared();
    pti = PsGetCurrentThreadWin32Thread();

    if (!PointerIdIsValid(PointerId) || InfoSize == 0 || InfoSize != PointerInfoSize(PointerType) ||
        !EntriesCount || !PointerCount || (!History && !WholeFrame && !Buffer))
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Exit;
    }

    _SEH2_TRY
    {
        ProbeForRead(EntriesCount, sizeof(*EntriesCount), sizeof(UINT32));
        ProbeForRead(PointerCount, sizeof(*PointerCount), sizeof(UINT32));
        Rows = *EntriesCount;
        Pointers = *PointerCount;

        if (Buffer)
        {
            if (Rows == 0 || Pointers == 0 || (ULONGLONG)Rows * Pointers > MAXULONG ||
                (ULONGLONG)Rows * Pointers * InfoSize > MAXULONG)
            {
                EngSetLastError(ERROR_INVALID_PARAMETER);
                _SEH2_LEAVE;
            }

            Bytes = (ULONGLONG)Rows * Pointers * InfoSize;
            ProbeForWrite(Buffer, (SIZE_T)Bytes, sizeof(UINT32));
        }
        Ret = TRUE;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
    }
    _SEH2_END;

    if (!Ret)
        goto Exit;
    Ret = FALSE;

    State = PointerThreadFind(pti, FALSE);

    if (PointerId == POINTER_MOUSE_ID)
    {
        if (!State || !(State->MouseState & MIP_INFO_VALID))
        {
            EngSetLastError(ERROR_INVALID_PARAMETER);
            goto Exit;
        }

        Rows = 1;
        Pointers = 1;
        GotRows = 1;
        GotPointers = 1;

        if (Buffer)
        {
            _SEH2_TRY
            {
                RtlCopyMemory(Buffer, &State->MouseInfo, sizeof(POINTER_INFO));
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                SetLastNtError(_SEH2_GetExceptionCode());
                _SEH2_YIELD(goto Exit);
            }
            _SEH2_END;
        }
    }
    else
    {
        Entry = PointerThreadEntry(State, PointerId);
        if (!Entry)
        {
            EngSetLastError(ERROR_INVALID_PARAMETER);
            goto Exit;
        }

        if (Buffer)
        {
            Staging = ExAllocatePoolWithTag(PagedPool, (SIZE_T)Bytes, USERTAG_POINTER);
            if (!Staging)
            {
                EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
                goto Exit;
            }
        }

        if (!PointerGatherInfo(Entry, PointerType, History != 0, WholeFrame != 0, Staging, (ULONG)Bytes,
                               &GotRows, &GotPointers))
        {
            goto Exit;
        }

        if (Staging)
        {
            _SEH2_TRY
            {
                RtlCopyMemory(Buffer, Staging, (SIZE_T)Bytes);
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                SetLastNtError(_SEH2_GetExceptionCode());
                _SEH2_YIELD(goto Exit);
            }
            _SEH2_END;
        }
    }

    _SEH2_TRY
    {
        ProbeForWrite(EntriesCount, sizeof(*EntriesCount), sizeof(UINT32));
        ProbeForWrite(PointerCount, sizeof(*PointerCount), sizeof(UINT32));
        *EntriesCount = GotRows;
        *PointerCount = GotPointers;
        Ret = TRUE;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
    }
    _SEH2_END;

Exit:
    if (Staging)
        ExFreePoolWithTag(Staging, USERTAG_POINTER);
    UserLeave();
    return Ret;
}

BOOL
APIENTRY
NtUserGetPointerType(
    _In_ UINT32 PointerId,
    _Out_ DWORD *PointerType)
{
    PPOINTER_THREAD_ENTRY Entry;
    POINTER_INPUT_TYPE Type = 0;
    BOOL Ret = FALSE;

    UserEnterShared();

    if (!PointerIdIsValid(PointerId) || !PointerType)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Exit;
    }

    if (PointerId == POINTER_MOUSE_ID)
    {
        Type = PT_MOUSE;
    }
    else
    {
        Entry = PointerThreadEntry(PointerThreadFind(PsGetCurrentThreadWin32Thread(), FALSE), PointerId);
        if (!Entry)
        {
            EngSetLastError(ERROR_INVALID_PARAMETER);
            goto Exit;
        }
        Type = PointerEntrySample(Entry)->Type;
    }

    _SEH2_TRY
    {
        ProbeForWrite(PointerType, sizeof(*PointerType), sizeof(DWORD));
        *PointerType = Type;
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
NtUserGetPointerCursorId(
    _In_ UINT32 PointerId,
    _Out_ UINT32 *CursorId)
{
    PPOINTER_THREAD_ENTRY Entry;
    PPOINTER_SAMPLE Sample;
    PPOINTER_DEVICE Device;
    UINT32 Cursor = 0;
    BOOL Ret = FALSE;

    UserEnterShared();

    if (!PointerIdIsValid(PointerId) || !CursorId)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Exit;
    }

    Entry = PointerThreadEntry(PointerThreadFind(PsGetCurrentThreadWin32Thread(), FALSE), PointerId);
    if (!Entry)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Exit;
    }

    /* A pen tip is the first cursor of its device, the eraser the second */
    Sample = PointerEntrySample(Entry);
    Device = PointerDeviceFromHandle(Sample->u.Info.sourceDevice);
    if (Device)
    {
        Cursor = Device->StartingCursorId;
        if (Sample->Type == PT_PEN && (Sample->u.Pen.penFlags & (PEN_FLAG_ERASER | PEN_FLAG_INVERTED)))
            Cursor++;
    }

    _SEH2_TRY
    {
        ProbeForWrite(CursorId, sizeof(*CursorId), sizeof(UINT32));
        *CursorId = Cursor;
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
NtUserGetPointerInputTransform(
    _In_ UINT32 PointerId,
    _In_ UINT32 HistoryCount,
    _Out_writes_bytes_(HistoryCount * sizeof(INPUT_TRANSFORM)) PVOID Transform)
{
    PPOINTER_THREAD_ENTRY Entry = NULL;
    PPOINTER_THREAD State;
    HWND Target = NULL;
    BOOL Ret = FALSE;

    UserEnterShared();

    if (!PointerIdIsValid(PointerId) || HistoryCount == 0 || HistoryCount > POINTER_TRANSFORM_LIMIT ||
        !Transform || (PointerId == POINTER_MOUSE_ID && HistoryCount != 1))
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Exit;
    }

    _SEH2_TRY
    {
        ProbeForWrite(Transform, HistoryCount * sizeof(INPUT_TRANSFORM), sizeof(UINT32));
        Ret = TRUE;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
    }
    _SEH2_END;

    if (!Ret)
        goto Exit;
    Ret = FALSE;

    State = PointerThreadFind(PsGetCurrentThreadWin32Thread(), FALSE);
    if (PointerId == POINTER_MOUSE_ID)
        Target = (State && (State->MouseState & MIP_INFO_VALID)) ? State->MouseInfo.hwndTarget : NULL;
    else
        Entry = PointerThreadEntry(State, PointerId);

    if (PointerId != POINTER_MOUSE_ID && Entry)
        Target = PointerEntrySample(Entry)->u.Info.hwndTarget;

    /* The transform belongs to the window the pointer data targets */
    if (!Target || !ValidateHwndNoErr(Target))
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Exit;
    }

    /* No window carries an input transform, so there is nothing to hand out */
    EngSetLastError(ERROR_NO_DATA);

Exit:
    UserLeave();
    return Ret;
}

BOOL
APIENTRY
NtUserGetPointerFrameTimes(
    _In_ UINT32 PointerId,
    _In_ UINT32 Count,
    _Out_writes_bytes_(Count * sizeof(POINTER_FRAME_CLOCK)) PVOID Times)
{
    PPOINTER_FRAME_CLOCK Clocks = NULL;
    PPOINTER_THREAD_ENTRY Entry;
    PPOINTER_FRAME Walk;
    ULONG Remaining;
    ULONG Filled;
    BOOL Ret = FALSE;

    UserEnterShared();

    if (!PointerIdIsValid(PointerId) || Count == 0 || Count > POINTER_TRANSFORM_LIMIT || !Times ||
        PointerId == POINTER_MOUSE_ID)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Exit;
    }

    _SEH2_TRY
    {
        ProbeForWrite(Times, Count * sizeof(POINTER_FRAME_CLOCK), sizeof(UINT32));
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
        _SEH2_YIELD(goto Exit);
    }
    _SEH2_END;

    Entry = PointerThreadEntry(PointerThreadFind(PsGetCurrentThreadWin32Thread(), FALSE), PointerId);
    if (!Entry || Count > PointerEntrySample(Entry)->u.Info.historyCount)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Exit;
    }

    Clocks = PointerAllocate(Count * sizeof(*Clocks));
    if (!Clocks)
    {
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        goto Exit;
    }

    /* Windows repeats the newest frame's times for every older frame it reports */
    Clocks[0] = Entry->Frame->Clock;
    Remaining = PointerEntrySample(Entry)->u.Info.historyCount;
    for (Filled = 1, Walk = Entry->Frame->Older; Filled < Count && Walk && Remaining > 1; Filled++, Walk = Walk->Older)
    {
        Clocks[Filled] = Entry->Frame->Clock;
        Remaining -= 1;
    }

    _SEH2_TRY
    {
        RtlCopyMemory(Times, Clocks, Filled * sizeof(*Clocks));
        Ret = TRUE;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
    }
    _SEH2_END;

Exit:
    if (Clocks)
        ExFreePoolWithTag(Clocks, USERTAG_POINTER);
    UserLeave();
    return Ret;
}

USHORT
APIENTRY
NtUserGetPointerIdForPromotion(VOID)
{
    USHORT PointerId;

    UserEnterShared();
    PointerId = gPointerPromotingId;
    UserLeave();

    return PointerId;
}

BOOL
APIENTRY
NtUserGetPointerProprietaryId(
    _In_ UINT32 PointerId,
    _Out_writes_bytes_(sizeof(GUID)) PVOID ProprietaryId)
{
    UNREFERENCED_PARAMETER(PointerId);
    UNREFERENCED_PARAMETER(ProprietaryId);

    /* No digitizer reports vendor specific pointer ids */
    EngSetLastError(ERROR_NO_DATA);
    return FALSE;
}

static
LONG
PointerSignExtend(
    _In_ ULONG Value,
    _In_ USHORT BitSize)
{
    ULONG Sign;

    if (BitSize == 0 || BitSize >= 32)
        return (LONG)Value;

    Sign = 1UL << (BitSize - 1);
    Value &= (Sign << 1) - 1;
    return (LONG)((Value ^ Sign) - Sign);
}

/**
 * @brief Reads the requested HID usages of one contact out of the report it arrived in.
 *
 * Value usages give their logical value, buttons give 1 when pressed and 0 otherwise.
 */
static
BOOLEAN
PointerReadRawValues(
    _In_ PPOINTER_DEVICE Device,
    _In_ PPOINTER_SAMPLE Sample,
    _In_reads_(Count) const POINTER_DEVICE_PROPERTY *Properties,
    _In_ ULONG Count,
    _Out_writes_(Count) LONG *Values)
{
    PHIDP_PREPARSED_DATA Preparsed;
    PUSAGE_AND_PAGE Buttons;
    HIDP_VALUE_CAPS Caps;
    NTSTATUS Status;
    USHORT CapsCount;
    ULONG ButtonMax;
    ULONG ButtonCount = 0;
    BOOLEAN ButtonsRead = FALSE;
    ULONG Read = 0;
    ULONG Value;
    ULONG Index;
    ULONG Button;

    if (!Sample->Report || Sample->ReportLength == 0 || Count > Device->PropertyCount ||
        Device->Synthetic || Device->Key == Device)
        return FALSE;

    Preparsed = ((PINPUT_DEVICE_INFO)Device->Key)->Hid.PreparsedData;
    if (!Preparsed)
        return FALSE;

    ButtonMax = max(HidP_MaxUsageListLength(HidP_Input, 0, Preparsed), 1);
    Buttons = PointerAllocate(ButtonMax * sizeof(*Buttons));
    if (!Buttons)
        return FALSE;

    RtlZeroMemory(&Caps, sizeof(Caps));

    for (Index = 0; Index < Count; Index++)
    {
        /* Only properties of the report the contact came in are read */
        if ((UCHAR)Sample->Report[0] != Device->ReportId)
            continue;

        CapsCount = 1;
        Status = HidP_GetSpecificValueCaps(HidP_Input, Properties[Index].usagePageId, Sample->LinkCollection,
                                           Properties[Index].usageId, &Caps, &CapsCount, Preparsed);

        if (Properties[Index].logicalMax > 1 || NT_SUCCESS(Status) || Status == HIDP_STATUS_BUFFER_TOO_SMALL)
        {
            Status = HidP_GetUsageValue(HidP_Input, Properties[Index].usagePageId, Sample->LinkCollection,
                                        Properties[Index].usageId, &Value, Preparsed,
                                        Sample->Report, Sample->ReportLength);
            if (!NT_SUCCESS(Status))
                break;

            Values[Index] = (Caps.LogicalMin < 0) ? PointerSignExtend(Value, Caps.BitSize) : (LONG)Value;
            Read++;
            continue;
        }

        Values[Index] = 0;
        if (!ButtonsRead)
        {
            ButtonCount = ButtonMax;
            Status = HidP_GetUsagesEx(HidP_Input, Sample->LinkCollection, Buttons, &ButtonCount, Preparsed,
                                      Sample->Report, Sample->ReportLength);
            ButtonsRead = TRUE;
            if (!NT_SUCCESS(Status))
                break;
        }

        for (Button = 0; Button < ButtonCount; Button++)
        {
            if (Buttons[Button].UsagePage == Properties[Index].usagePageId &&
                Buttons[Button].Usage == Properties[Index].usageId)
            {
                Values[Index] = 1;
            }
        }
        Read++;
    }

    ExFreePoolWithTag(Buttons, USERTAG_POINTER);
    return Read == Count;
}

/* Copies one history entry of raw values out to the caller */
static
BOOLEAN
PointerCopyRawEntry(
    _Out_writes_(Count) LONG *Destination,
    _In_reads_opt_(Count) const LONG *Source,
    _In_ ULONG Count)
{
    BOOLEAN Ret = FALSE;

    _SEH2_TRY
    {
        if (Source)
            RtlCopyMemory(Destination, Source, Count * sizeof(*Source));
        else
            RtlZeroMemory(Destination, Count * sizeof(*Destination));
        Ret = TRUE;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
    }
    _SEH2_END;

    return Ret;
}

BOOL
APIENTRY
NtUserGetRawPointerDeviceData(
    _In_ UINT32 PointerId,
    _In_ UINT32 HistoryCount,
    _In_ UINT32 PropertiesCount,
    _In_reads_bytes_(PropertiesCount * sizeof(POINTER_DEVICE_PROPERTY)) PVOID Properties,
    _Out_writes_(HistoryCount * PropertiesCount) LONG *Values)
{
    POINTER_DEVICE_PROPERTY *Wanted = NULL;
    PPOINTER_THREAD_ENTRY Entry;
    PPOINTER_SAMPLE Sample;
    PPOINTER_DEVICE Device;
    PPOINTER_FRAME Walk;
    LONG *Row = NULL;
    ULONG History;
    ULONG Written;
    BOOLEAN HistoryValid;
    BOOL Ret = FALSE;

    UserEnterShared();

    if (!PointerIdIsValid(PointerId) || HistoryCount == 0 || PropertiesCount == 0 || !Properties || !Values ||
        (ULONGLONG)HistoryCount * PropertiesCount > MAXULONG ||
        (ULONGLONG)PropertiesCount * sizeof(POINTER_DEVICE_PROPERTY) > MAXULONG)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Exit;
    }

    if (PropertiesCount * sizeof(POINTER_DEVICE_PROPERTY) >= 0x2710000)
    {
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        goto Exit;
    }

    Wanted = PointerAllocate(PropertiesCount * sizeof(*Wanted));
    Row = PointerAllocate(PropertiesCount * sizeof(*Row));
    if (!Wanted || !Row)
    {
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        goto Exit;
    }

    _SEH2_TRY
    {
        ProbeForWrite(Values, (SIZE_T)HistoryCount * PropertiesCount * sizeof(*Values), sizeof(LONG));
        ProbeForRead(Properties, (SIZE_T)PropertiesCount * sizeof(*Wanted), sizeof(UINT32));
        RtlCopyMemory(Wanted, Properties, PropertiesCount * sizeof(*Wanted));
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
        _SEH2_YIELD(goto Exit);
    }
    _SEH2_END;

    Entry = PointerThreadEntry(PointerThreadFind(PsGetCurrentThreadWin32Thread(), FALSE), PointerId);
    if (!Entry)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Exit;
    }

    Sample = PointerEntrySample(Entry);
    History = Sample->u.Info.historyCount;
    HistoryValid = (HistoryCount == 1 || HistoryCount == History);
    Device = PointerDeviceFromHandle(Sample->u.Info.sourceDevice);

    /* InitializeTouchInjection contacts have no HID data behind them and read as zero */
    if (Device && Device->Slots)
    {
        for (Written = 0; Written < HistoryCount; Written++)
        {
            if (!PointerCopyRawEntry(Values + (SIZE_T)Written * PropertiesCount, NULL, PropertiesCount))
                goto Exit;
        }

        Ret = HistoryValid;
        goto Exit;
    }

    if (!HistoryValid || !Device)
        goto Exit;

    if (!PointerReadRawValues(Device, Sample, Wanted, PropertiesCount, Row) ||
        !PointerCopyRawEntry(Values, Row, PropertiesCount))
        goto Exit;

    Ret = TRUE;
    Written = 1;

    for (Walk = Entry->Frame->Older; Ret && HistoryCount > 1 && Walk && History > 1; Walk = Walk->Older, History -= 1)
    {
        Sample = PointerFrameSample(Walk, PointerId);
        if (!Sample || Written >= HistoryCount)
        {
            Ret = FALSE;
            break;
        }

        Ret = PointerReadRawValues(Device, Sample, Wanted, PropertiesCount, Row) &&
              PointerCopyRawEntry(Values + (SIZE_T)Written * PropertiesCount, Row, PropertiesCount);
        if (Ret)
            Written++;
    }

Exit:
    if (Wanted)
        ExFreePoolWithTag(Wanted, USERTAG_POINTER);
    if (Row)
        ExFreePoolWithTag(Row, USERTAG_POINTER);
    UserLeave();
    return Ret;
}

BOOL
APIENTRY
NtUserDiscardPointerFrameMessages(
    _In_ UINT32 PointerId)
{
    PTHREADINFO pti;
    PPOINTER_THREAD State;
    PPOINTER_THREAD_ENTRY Entry;
    PUSER_MESSAGE Queued;
    PLIST_ENTRY Link;
    UINT32 FrameId;
    BOOL Ret = FALSE;

    UserEnterExclusive();
    pti = PsGetCurrentThreadWin32Thread();

    if (!PointerIdIsValid(PointerId))
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Exit;
    }

    State = PointerThreadFind(pti, FALSE);

    if (PointerId == POINTER_MOUSE_ID)
    {
        if (!State || !(State->MouseState & MIP_INFO_VALID))
        {
            EngSetLastError(ERROR_ACCESS_DENIED);
            goto Exit;
        }

        Ret = TRUE;
        goto Exit;
    }

    Entry = PointerThreadEntry(State, PointerId);
    if (!Entry)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Exit;
    }

    /* Drop what is still queued from the frame of the last retrieved message */
    FrameId = Entry->Frame->FrameId;
    Link = pti->PostedMessagesListHead.Flink;
    while (Link != &pti->PostedMessagesListHead)
    {
        Queued = CONTAINING_RECORD(Link, USER_MESSAGE, ListEntry);
        Link = Link->Flink;

        if ((UINT32)Queued->ExtraInfo == FrameId && PointerIsFrameMessage(Queued->Msg.message))
        {
            ClearMsgBitsMask(pti, Queued->QS_Flags);
            MsqDestroyMessage(Queued);
        }
    }

    Ret = TRUE;

Exit:
    UserLeave();
    return Ret;
}

/* System calls: mouse in pointer */

BOOL
APIENTRY
NtUserEnableMouseInPointer(
    _In_ BOOL Enable)
{
    PPOINTER_PROCESS Process;
    BOOL Ret = FALSE;

    UserEnterExclusive();

    if ((Enable != FALSE) != Enable)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Exit;
    }

    Process = PointerProcessFind(PsGetCurrentProcessWin32Process(), TRUE);
    if (!Process)
    {
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        goto Exit;
    }

    /* The first call decides for the life of the process */
    if ((Process->MiPFlags & MIP_PROCESS_LOCKED) &&
        ((Process->MiPFlags & MIP_PROCESS_ENABLED) != 0) != (Enable != FALSE))
    {
        EngSetLastError(ERROR_ACCESS_DENIED);
        goto Exit;
    }

    Process->MiPFlags = MIP_PROCESS_LOCKED | (Enable ? MIP_PROCESS_ENABLED : 0);
    Ret = TRUE;

Exit:
    UserLeave();
    return Ret;
}

BOOL
APIENTRY
NtUserIsMouseInPointerEnabled(VOID)
{
    PPOINTER_PROCESS Process;
    BOOL Ret;

    UserEnterShared();
    Process = PointerProcessFind(PsGetCurrentProcessWin32Process(), FALSE);
    Ret = Process && (Process->MiPFlags & MIP_PROCESS_ENABLED);
    UserLeave();

    return Ret;
}

BOOL
APIENTRY
NtUserEnableMouseInPointerForThread(VOID)
{
    PPOINTER_THREAD State;
    BOOL Ret = FALSE;

    UserEnterExclusive();
    State = PointerThreadFind(PsGetCurrentThreadWin32Thread(), TRUE);
    if (State)
    {
        State->MiPForThread = TRUE;
        Ret = TRUE;
    }
    else
    {
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
    }
    UserLeave();

    return Ret;
}

BOOL
APIENTRY
NtUserEnableMouseInPointerForWindow(
    _In_ HWND hWnd,
    _In_ BOOL Enable)
{
    PTHREADINFO pti;
    PPOINTER_THREAD State;
    PWND Window;
    ULONG Flags;
    ATOM Atom;
    BOOL Ret = FALSE;

    UserEnterExclusive();
    pti = PsGetCurrentThreadWin32Thread();

    Window = UserGetWindowObject(hWnd);
    if (!Window)
        goto Exit;

    if ((Enable != FALSE) != Enable)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Exit;
    }

    Flags = PointerWindowMiPFlags(Window);
    if (Window->head.pti != pti ||
        ((Flags & MIP_WINDOW_SET) && ((Flags & MIP_WINDOW_ENABLED) != 0) != (Enable != FALSE)))
    {
        EngSetLastError(ERROR_ACCESS_DENIED);
        goto Exit;
    }

    Atom = PointerMiPAtom();
    State = PointerThreadFind(pti, TRUE);
    if (!Atom || !State ||
        !UserSetProp(Window, Atom, UlongToHandle((Flags & MIP_WINDOW_LEFT) | MIP_WINDOW_SET |
                                                 (Enable ? MIP_WINDOW_ENABLED : 0)), TRUE))
    {
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        goto Exit;
    }

    State->MiPWindowOverride = TRUE;
    Ret = TRUE;

Exit:
    UserLeave();
    return Ret;
}

BOOL
APIENTRY
NtUserAutoPromoteMouseInPointer(
    _In_ UINT Message)
{
    PTHREADINFO pti;
    PPOINTER_THREAD State;
    BOOL Ret = FALSE;

    UserEnterExclusive();
    pti = PsGetCurrentThreadWin32Thread();
    State = PointerThreadFind(pti, FALSE);

    if (PointerMiPForThread(pti) && State && (State->MouseState & MIP_INFO_VALID))
    {
        PointerPromoteMouse(State, Message);
        Ret = TRUE;
    }
    else
    {
        EngSetLastError(ERROR_ACCESS_DENIED);
    }

    UserLeave();
    return Ret;
}

BOOL
APIENTRY
NtUserPromotePointer(
    _In_ UINT32 PointerId,
    _In_ UINT32 Flags)
{
    PPOINTER_THREAD State;
    UINT32 Change = Flags & 0xFFFFFF;
    BOOL Ret = FALSE;

    UserEnterExclusive();

    if (!PointerIdIsValid(PointerId) || PointerId == POINTER_MOUSE_ID)
        goto Invalid;

    /* A change flag paired with the first or second button, or nothing at all */
    if (Change != 0)
    {
        if ((Change & 0xFFFF) != 1 && (Change & 0xFFFF) != 2)
            goto Invalid;

        switch (Change & 0xFF0000)
        {
            case POINTER_FLAG_DOWN:
            case POINTER_FLAG_UPDATE:
            case POINTER_FLAG_UP:
            case POINTER_FLAG_WHEEL:
                break;
            default:
                goto Invalid;
        }
    }
    else if (Flags != 0)
    {
        goto Invalid;
    }

    State = PointerThreadFind(PsGetCurrentThreadWin32Thread(), FALSE);
    if (State && PointerPromote(State, PointerId))
    {
        Ret = TRUE;
        goto Exit;
    }

Invalid:
    EngSetLastError(ERROR_INVALID_PARAMETER);

Exit:
    UserLeave();
    return Ret;
}

/* System calls: devices */

static
VOID
PointerFillDeviceInfo(
    _In_ PPOINTER_DEVICE Device,
    _Out_ POINTER_DEVICE_INFO *Info)
{
    PMONITOR Monitor = UserGetPrimaryMonitor();

    RtlZeroMemory(Info, sizeof(*Info));
    Info->displayOrientation = 1;
    Info->device = Device->Handle;
    Info->pointerDeviceType = Device->DeviceType;
    Info->monitor = Monitor ? UserHMGetHandle(Monitor) : NULL;
    Info->startingCursorId = Device->StartingCursorId;
    Info->maxActiveContacts = (USHORT)Device->MaxContacts;
    if (Device->DeviceType == POINTER_DEVICE_TYPE_TOUCH_PAD)
        Info->maxActiveContacts -= 1;
}

BOOL
APIENTRY
NtUserGetPointerDevices(
    _Inout_ UINT32 *DeviceCount,
    _Out_writes_bytes_opt_(*DeviceCount * sizeof(POINTER_DEVICE_INFO)) PVOID DeviceArray)
{
    POINTER_DEVICE_INFO *Devices = DeviceArray;
    POINTER_DEVICE_INFO Info;
    PPOINTER_DEVICE Device;
    PLIST_ENTRY Entry;
    UINT32 Count = 0;
    UINT32 Room;
    UINT32 Index;
    BOOL Ret = FALSE;

    UserEnterShared();

    if (!DeviceCount)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Exit;
    }

    for (Entry = gPointerDevices.Flink; Entry != &gPointerDevices; Entry = Entry->Flink)
    {
        Device = CONTAINING_RECORD(Entry, POINTER_DEVICE, Link);
        if (PointerDeviceAccessible(Device))
            Count++;
    }

    _SEH2_TRY
    {
        ProbeForWrite(DeviceCount, sizeof(*DeviceCount), sizeof(UINT32));

        if (!Devices)
        {
            *DeviceCount = Count;
            Ret = TRUE;
            _SEH2_LEAVE;
        }

        Room = *DeviceCount;
        if (Room < Count)
        {
            *DeviceCount = Count;
            EngSetLastError(ERROR_INSUFFICIENT_BUFFER);
            _SEH2_LEAVE;
        }

        if (Room == 0 || Count == 0)
        {
            EngSetLastError(ERROR_SYSTEM_DEVICE_NOT_FOUND);
            _SEH2_LEAVE;
        }

        ProbeForWrite(Devices, Count * sizeof(*Devices), sizeof(ULONG_PTR));

        /* Oldest device first */
        Index = 0;
        for (Entry = gPointerDevices.Flink; Entry != &gPointerDevices && Index < Count; Entry = Entry->Flink)
        {
            Device = CONTAINING_RECORD(Entry, POINTER_DEVICE, Link);
            if (!PointerDeviceAccessible(Device))
                continue;

            PointerFillDeviceInfo(Device, &Info);
            RtlCopyMemory(&Devices[Index++], &Info, sizeof(Info));
        }

        *DeviceCount = Count;
        Ret = TRUE;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
        Ret = FALSE;
    }
    _SEH2_END;

Exit:
    UserLeave();
    return Ret;
}

BOOL
APIENTRY
NtUserGetPointerDevice(
    _In_ HANDLE hDevice,
    _Out_writes_bytes_(sizeof(POINTER_DEVICE_INFO)) PVOID DeviceInfo)
{
    POINTER_DEVICE_INFO Info;
    PPOINTER_DEVICE Device;
    BOOL Ret = FALSE;

    UserEnterShared();

    if (!hDevice || !DeviceInfo)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Exit;
    }

    Device = PointerDeviceFromHandle(hDevice);
    if (!Device)
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        goto Exit;
    }

    PointerFillDeviceInfo(Device, &Info);

    _SEH2_TRY
    {
        ProbeForWrite(DeviceInfo, sizeof(Info), sizeof(ULONG));
        RtlCopyMemory(DeviceInfo, &Info, sizeof(Info));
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
NtUserGetPointerDeviceRects(
    _In_ HANDLE hDevice,
    _Out_ RECT *PointerDeviceRect,
    _Out_ RECT *DisplayRect)
{
    PPOINTER_DEVICE Device;
    PMONITOR Monitor;
    RECT DeviceRect;
    RECT Display;
    BOOL Ret = FALSE;

    UserEnterShared();

    Device = PointerDeviceFromHandle(hDevice);
    Monitor = UserGetPrimaryMonitor();
    if (!Device || !PointerDeviceRect || !DisplayRect || !Monitor)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Exit;
    }

    DeviceRect = Device->HimetricRect;
    Display = Monitor->rcMonitor;

    _SEH2_TRY
    {
        ProbeForWrite(PointerDeviceRect, sizeof(*PointerDeviceRect), sizeof(UCHAR));
        ProbeForWrite(DisplayRect, sizeof(*DisplayRect), sizeof(UCHAR));
        *PointerDeviceRect = DeviceRect;
        *DisplayRect = Display;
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
NtUserGetPointerDeviceCursors(
    _In_ HANDLE hDevice,
    _Inout_ UINT32 *CursorCount,
    _Out_writes_bytes_opt_(*CursorCount * sizeof(POINTER_DEVICE_CURSOR_INFO)) PVOID CursorArray)
{
    POINTER_DEVICE_CURSOR_INFO *Cursors = CursorArray;
    POINTER_DEVICE_CURSOR_INFO Cursor;
    PPOINTER_DEVICE Device;
    UINT32 Count;
    UINT32 Index;
    BOOL Ret = FALSE;

    UserEnterShared();

    if (!hDevice || !CursorCount)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Exit;
    }

    Device = PointerDeviceFromHandle(hDevice);
    if (!Device)
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        goto Exit;
    }

    Count = Device->CursorCount;

    _SEH2_TRY
    {
        ProbeForWrite(CursorCount, sizeof(*CursorCount), sizeof(UINT32));

        if (Cursors)
        {
            if (*CursorCount < Count)
            {
                *CursorCount = Count;
                EngSetLastError(ERROR_INSUFFICIENT_BUFFER);
                _SEH2_LEAVE;
            }

            ProbeForWrite(Cursors, Count * sizeof(*Cursors), sizeof(UINT32));
            for (Index = 0; Index < Count; Index++)
            {
                Cursor.cursorId = Device->StartingCursorId + Index;
                if (Device->PointerType == PT_PEN)
                    Cursor.cursor = (Index == 0) ? POINTER_DEVICE_CURSOR_TYPE_TIP : POINTER_DEVICE_CURSOR_TYPE_ERASER;
                else
                    Cursor.cursor = POINTER_DEVICE_CURSOR_TYPE_TIP;
                Cursors[Index] = Cursor;
            }
        }

        *CursorCount = Count;
        Ret = TRUE;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
        Ret = FALSE;
    }
    _SEH2_END;

Exit:
    UserLeave();
    return Ret;
}

BOOL
APIENTRY
NtUserGetPointerDeviceProperties(
    _In_ HANDLE hDevice,
    _Inout_ UINT32 *PropertyCount,
    _Out_writes_bytes_opt_(*PropertyCount * sizeof(POINTER_DEVICE_PROPERTY)) PVOID PropertyArray)
{
    POINTER_DEVICE_PROPERTY *Properties = PropertyArray;
    POINTER_DEVICE_PROPERTY Copy[POINTER_PROPERTY_LIMIT];
    PPOINTER_DEVICE Device;
    UINT32 Count;
    BOOL Ret = FALSE;

    UserEnterShared();

    if (!hDevice || !PropertyCount)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Exit;
    }

    Device = PointerDeviceFromHandle(hDevice);
    if (!Device)
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        goto Exit;
    }

    Count = Device->PropertyCount;
    RtlCopyMemory(Copy, Device->Properties, Count * sizeof(*Copy));

    _SEH2_TRY
    {
        ProbeForWrite(PropertyCount, sizeof(*PropertyCount), sizeof(UINT32));

        if (!Properties)
        {
            *PropertyCount = Count;
            Ret = TRUE;
            _SEH2_LEAVE;
        }

        if (*PropertyCount < Count)
        {
            *PropertyCount = Count;
            EngSetLastError(ERROR_INSUFFICIENT_BUFFER);
            _SEH2_LEAVE;
        }

        if (Count == 0)
        {
            EngSetLastError(ERROR_INVALID_PARAMETER);
            _SEH2_LEAVE;
        }

        ProbeForWrite(Properties, Count * sizeof(*Properties), sizeof(ULONG_PTR));
        RtlCopyMemory(Properties, Copy, Count * sizeof(*Properties));
        *PropertyCount = Count;
        Ret = TRUE;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
        Ret = FALSE;
    }
    _SEH2_END;

Exit:
    UserLeave();
    return Ret;
}

BOOL
APIENTRY
NtUserRegisterPointerDeviceNotifications(
    _In_ HWND hWnd,
    _In_ BOOL NotifyRange)
{
    PPOINTER_LISTENER Listener;
    PLIST_ENTRY Entry;
    PWND Window;
    BOOL Ret = FALSE;

    UserEnterExclusive();

    Window = UserGetWindowObject(hWnd);
    if (!Window)
        goto Exit;

    /* The host answers a foreign window with ERROR_ACCESS_DENIED as the return value itself */
    if (Window->head.pti->ppi != PsGetCurrentProcessWin32Process())
    {
        Ret = ERROR_ACCESS_DENIED;
        goto Exit;
    }

    for (Entry = gPointerListeners.Flink; Entry != &gPointerListeners; Entry = Entry->Flink)
    {
        Listener = CONTAINING_RECORD(Entry, POINTER_LISTENER, Link);
        if (Listener->Window == hWnd)
            goto Exit;
    }

    Listener = PointerAllocate(sizeof(*Listener));
    if (!Listener)
        goto Exit;

    Listener->Window = hWnd;
    Listener->Process = Window->head.pti->ppi;
    Listener->NotifyRange = (NotifyRange != FALSE);
    InsertTailList(&gPointerListeners, &Listener->Link);
    Ret = TRUE;

Exit:
    UserLeave();
    return Ret;
}

/* The mouse answers to this device handle */
#define POINTER_MOUSE_DEVICE        ((HANDLE)(LONG_PTR)-1)

BOOL
APIENTRY
NtUserGetPointerDeviceOrientation(
    _In_ HANDLE hDevice,
    _Out_ DWORD *Orientation)
{
    DWORD Value = 1;
    BOOL Ret = FALSE;

    UserEnterShared();

    /* Digitizers follow the display, which never rotates away from identity here */
    if (hDevice != POINTER_MOUSE_DEVICE && !PointerDeviceFromHandle(hDevice))
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        goto Exit;
    }

    _SEH2_TRY
    {
        ProbeForWrite(Orientation, sizeof(*Orientation), sizeof(UCHAR));
        *Orientation = Value;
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
NtUserGetPointerDeviceInputSpace(
    _In_ HANDLE hDevice,
    _Out_ PLUID InputSpace)
{
    LUID Space = { 0, 0 };
    BOOL Ret = FALSE;

    UserEnterShared();

    /* Every device maps onto the one desktop input space */
    if (hDevice != POINTER_MOUSE_DEVICE && !PointerDeviceFromHandle(hDevice))
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        goto Exit;
    }

    _SEH2_TRY
    {
        ProbeForWrite(InputSpace, sizeof(*InputSpace), sizeof(UCHAR));
        *InputSpace = Space;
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

/* System calls: injection */

BOOL
APIENTRY
NtUserInitializeTouchInjection(
    _In_ UINT32 MaxCount,
    _In_ DWORD FeedbackMode)
{
    PPOINTER_PROCESS Process;
    PPOINTER_DEVICE Device;
    ULONG Index;
    BOOL Ret = FALSE;

    UserEnterExclusive();

    if (MaxCount == 0 || MaxCount > MAX_TOUCH_COUNT || FeedbackMode < TOUCH_FEEDBACK_DEFAULT ||
        FeedbackMode > TOUCH_FEEDBACK_NONE)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Exit;
    }

    Process = PointerProcessFind(PsGetCurrentProcessWin32Process(), TRUE);
    if (!Process)
    {
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        goto Exit;
    }

    /* Starting over drops the previous injector and whatever it still had down */
    if (Process->Injector)
    {
        Device = Process->Injector;
        PointerInjectedCancelAll(Device);
        PointerDeviceDestroy(Device);
    }

    Device = PointerDeviceCreate(NULL, POINTER_DEVICE_TYPE_TOUCH, PT_TOUCH, MaxCount);
    if (!Device)
    {
        EngSetLastError(ERROR_OUTOFMEMORY);
        goto Exit;
    }

    Device->Slots = PointerAllocate(MaxCount * sizeof(*Device->Slots));
    if (!Device->Slots)
    {
        PointerDeviceDestroy(Device);
        EngSetLastError(ERROR_OUTOFMEMORY);
        goto Exit;
    }

    for (Index = 0; Index < MaxCount; Index++)
        Device->Slots[Index].Flags = POINTER_FLAG_UP;

    Device->Owner = Process->Process;
    Device->Synthetic = TRUE;
    Device->FeedbackMode = FeedbackMode;
    Process->Injector = Device;
    PointerDeviceArrived(Device);
    Ret = TRUE;

Exit:
    UserLeave();
    return Ret;
}

BOOL
APIENTRY
NtUserInjectTouchInput(
    _In_ UINT32 Count,
    _In_reads_bytes_(Count * sizeof(POINTER_TOUCH_INFO)) const VOID *Contacts)
{
    PPOINTER_PROCESS Process;
    POINTER_TOUCH_INFO *Copy = NULL;
    BOOL Ret = FALSE;

    UserEnterExclusive();

    if (Count == 0 || Count > MAX_TOUCH_COUNT)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Exit;
    }

    Copy = ExAllocatePoolWithTag(PagedPool, Count * sizeof(*Copy), USERTAG_POINTER);
    if (!Copy)
    {
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        goto Exit;
    }

    _SEH2_TRY
    {
        ProbeForRead(Contacts, Count * sizeof(*Copy), sizeof(UINT32));
        RtlCopyMemory(Copy, Contacts, Count * sizeof(*Copy));
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
        _SEH2_YIELD(goto Exit);
    }
    _SEH2_END;

    Process = PointerProcessFind(PsGetCurrentProcessWin32Process(), FALSE);
    if (!Process || !Process->Injector)
    {
        EngSetLastError(ERROR_ACCESS_DENIED);
        goto Exit;
    }

    Ret = PointerInjectTouch(Process->Injector, Copy, Count);

Exit:
    if (Copy)
        ExFreePoolWithTag(Copy, USERTAG_POINTER);
    UserLeave();
    return Ret;
}

/* Layout user32 hands to CreateSyntheticPointerDevice2 */
typedef struct _POINTER_SYNTHETIC_PARAMS
{
    POINTER_INPUT_TYPE Type;
    ULONG MaxCount;
    DWORD Mode;
    ULONG Reserved;
    HANDLE Owner;
    ULONG Width;
    ULONG Height;
    ULONG Flags;
    ULONG Reserved2;
} POINTER_SYNTHETIC_PARAMS, *PPOINTER_SYNTHETIC_PARAMS;

C_ASSERT(sizeof(POINTER_SYNTHETIC_PARAMS) == 0x28 || sizeof(PVOID) == 4);

#define POINTER_SYNTHETIC_SIZED     0x01
#define POINTER_SYNTHETIC_PRECISE   0x02

BOOL
APIENTRY
NtUserCreateSyntheticPointerDevice2(
    _In_ PVOID Parameters,
    _Out_ HANDLE *Device)
{
    POINTER_SYNTHETIC_PARAMS Params;
    POINTER_DEVICE_TYPE DeviceType;
    PPOINTER_DEVICE Created;
    ULONG Allowed;
    BOOL Ret = FALSE;

    UserEnterExclusive();

    _SEH2_TRY
    {
        ProbeForRead(Parameters, sizeof(Params), sizeof(UCHAR));
        RtlCopyMemory(&Params, Parameters, sizeof(Params));
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
        _SEH2_YIELD(goto Exit);
    }
    _SEH2_END;

    if (Params.Flags & POINTER_SYNTHETIC_SIZED)
    {
        if (!Params.Width || !Params.Height)
            goto Invalid;
    }
    else if (Params.Width || Params.Height || Params.Type == PT_TOUCHPAD)
    {
        goto Invalid;
    }

    Allowed = (Params.Type == PT_TOUCHPAD) ? (POINTER_SYNTHETIC_SIZED | POINTER_SYNTHETIC_PRECISE) : POINTER_SYNTHETIC_SIZED;
    if (Params.Flags & ~Allowed)
        goto Invalid;

    switch (Params.Type)
    {
        case PT_TOUCH:
            if (Params.MaxCount == 0 || Params.MaxCount > MAX_TOUCH_COUNT || Params.Mode < TOUCH_FEEDBACK_DEFAULT ||
                Params.Mode > TOUCH_FEEDBACK_NONE)
            {
                goto Invalid;
            }
            DeviceType = POINTER_DEVICE_TYPE_TOUCH;
            break;

        case PT_PEN:
            if (Params.MaxCount != 1 || Params.Mode < TOUCH_FEEDBACK_DEFAULT || Params.Mode > TOUCH_FEEDBACK_NONE)
                goto Invalid;
            DeviceType = POINTER_DEVICE_TYPE_INTEGRATED_PEN;
            break;

        case PT_TOUCHPAD:
            if (Params.MaxCount == 0 || Params.MaxCount > POINTER_TOUCHPAD_LIMIT || Params.Mode != TOUCH_FEEDBACK_NONE ||
                Params.Owner)
            {
                goto Invalid;
            }
            DeviceType = POINTER_DEVICE_TYPE_TOUCH_PAD;
            break;

        default:
            goto Invalid;
    }

    if (Params.Owner && !ValidateHwndNoErr(Params.Owner))
        goto Invalid;

    Created = PointerDeviceCreate(NULL, DeviceType, Params.Type,
                                  (Params.Type == PT_TOUCHPAD) ? Params.MaxCount + 1 : Params.MaxCount);
    if (!Created)
    {
        EngSetLastError(ERROR_OUTOFMEMORY);
        goto Exit;
    }

    Created->Owner = PsGetCurrentProcessWin32Process();
    Created->Synthetic = TRUE;
    Created->FeedbackMode = Params.Mode;

    _SEH2_TRY
    {
        ProbeForWrite(Device, sizeof(*Device), sizeof(UCHAR));
        *Device = Created->Handle;
        Ret = TRUE;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
    }
    _SEH2_END;

    if (Ret)
        PointerDeviceArrived(Created);
    else
        PointerDeviceDestroy(Created);
    goto Exit;

Invalid:
    EngSetLastError(ERROR_INVALID_PARAMETER);

Exit:
    UserLeave();
    return Ret;
}

BOOL
APIENTRY
NtUserInjectPointerInput(
    _In_ HANDLE hDevice,
    _In_reads_bytes_(Count * sizeof(POINTER_TYPE_INFO)) const VOID *Input,
    _In_ UINT32 Count)
{
    POINTER_TOUCH_INFO *Touch;
    POINTER_TYPE_INFO *Copy = NULL;
    PPOINTER_DEVICE Device;
    ULONG Index;
    BOOL Ret = FALSE;

    UserEnterExclusive();

    if (Count == 0)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Exit;
    }

    Device = PointerDeviceFromHandle(hDevice);
    if (!Device)
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        goto Exit;
    }

    if (!Device->Synthetic || Device->Slots || Device->Owner != PsGetCurrentProcessWin32Process() ||
        Count > MAX_TOUCH_COUNT)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Exit;
    }

    Copy = ExAllocatePoolWithTag(PagedPool, Count * sizeof(*Copy), USERTAG_POINTER);
    if (!Copy)
    {
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        goto Exit;
    }

    _SEH2_TRY
    {
        ProbeForRead(Input, Count * sizeof(*Copy), sizeof(UINT32));
        RtlCopyMemory(Copy, Input, Count * sizeof(*Copy));
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
        _SEH2_YIELD(goto Exit);
    }
    _SEH2_END;

    switch (Copy[0].type)
    {
        case PT_PEN:
            if (Device->PointerType != PT_PEN || Count != 1)
                break;
            PointerPenInject(Device, &Copy[0].penInfo);
            Ret = TRUE;
            break;

        case PT_TOUCH:
            if (Device->PointerType != PT_TOUCH || Count > Device->MaxContacts)
                break;
            Touch = PointerAllocate(Count * sizeof(*Touch));
            if (!Touch)
                break;
            for (Index = 0; Index < Count; Index++)
                Touch[Index] = Copy[Index].touchInfo;
            UserTouchInjectFrame(Device->Key, Touch, Count);
            ExFreePoolWithTag(Touch, USERTAG_POINTER);
            Ret = TRUE;
            break;

        case PT_TOUCHPAD:
            if (Device->PointerType != PT_TOUCHPAD || Count > Device->MaxContacts - 1)
                break;
            PointerTouchpadInject(Device, Copy, Count);
            Ret = TRUE;
            break;
    }

    if (!Ret)
        EngSetLastError(ERROR_INVALID_PARAMETER);

Exit:
    if (Copy)
        ExFreePoolWithTag(Copy, USERTAG_POINTER);
    UserLeave();
    return Ret;
}

BOOL
APIENTRY
NtUserRemoveInjectionDevice(
    _In_ HANDLE hDevice)
{
    PPOINTER_DEVICE Device;
    BOOL Ret = FALSE;

    UserEnterExclusive();

    Device = PointerDeviceFromHandle(hDevice);
    if (!Device || !Device->Synthetic || Device->Owner != PsGetCurrentProcessWin32Process())
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        goto Exit;
    }

    if (Device->Slots)
        PointerInjectedCancelAll(Device);
    PointerDeviceDestroy(Device);
    Ret = TRUE;

Exit:
    UserLeave();
    return Ret;
}

/* Input target redirection */

static
PPOINTER_REDIRECT
PointerRedirectFind(
    _In_ PDESKTOP Desktop,
    _In_ BOOLEAN Create)
{
    PPOINTER_REDIRECT Redirect;
    PLIST_ENTRY Entry;

    for (Entry = gPointerRedirects.Flink; Entry != &gPointerRedirects; Entry = Entry->Flink)
    {
        Redirect = CONTAINING_RECORD(Entry, POINTER_REDIRECT, Link);
        if (Redirect->Desktop == Desktop)
            return Redirect;
    }

    if (!Create)
        return NULL;

    Redirect = PointerAllocate(sizeof(*Redirect));
    if (!Redirect)
        return NULL;

    Redirect->Desktop = Desktop;
    InsertTailList(&gPointerRedirects, &Redirect->Link);
    return Redirect;
}

static
HWND*
PointerRedirectSlot(
    _In_ PPOINTER_REDIRECT Redirect,
    _In_ POINTER_INPUT_TYPE Type)
{
    return (Type == PT_PEN) ? &Redirect->Pen : &Redirect->Touch;
}

/* Drops targets whose window is gone or being destroyed */
static
VOID
PointerRedirectPrune(
    _In_ PPOINTER_REDIRECT Redirect)
{
    HWND *Slots[2];
    PWND Window;
    ULONG i;

    Slots[0] = &Redirect->Touch;
    Slots[1] = &Redirect->Pen;

    for (i = 0; i < RTL_NUMBER_OF(Slots); i++)
    {
        if (!*Slots[i])
            continue;

        Window = ValidateHwndNoErr(*Slots[i]);
        if (!Window || (Window->state & WNDS_DESTROYED) || (Window->state2 & WNDS2_INDESTROY))
            *Slots[i] = NULL;
    }
}

static
VOID
PointerRedirectFreeIfEmpty(
    _In_ PPOINTER_REDIRECT Redirect)
{
    if (Redirect->Touch || Redirect->Pen)
        return;

    RemoveEntryList(&Redirect->Link);
    ExFreePoolWithTag(Redirect, USERTAG_POINTER);
}

static
BOOL
PointerRedirectUpdate(
    _In_ PWND Window,
    _In_ POINTER_INPUT_TYPE Type,
    _In_ BOOL Register)
{
    PPOINTER_REDIRECT Redirect;
    HWND *Slot;
    HWND hWnd = UserHMGetHandle(Window);

    if (!Window->head.rpdesk)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    Redirect = PointerRedirectFind(Window->head.rpdesk, (BOOLEAN)Register);
    if (!Redirect)
    {
        if (!Register)
            return TRUE;

        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }

    PointerRedirectPrune(Redirect);
    Slot = PointerRedirectSlot(Redirect, Type);

    if (!Register)
    {
        if (*Slot == hWnd)
            *Slot = NULL;
        PointerRedirectFreeIfEmpty(Redirect);
        return TRUE;
    }

    if (*Slot && *Slot != hWnd)
    {
        EngSetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }

    *Slot = hWnd;
    return TRUE;
}

/* A new touch or pen pointer goes here instead of the window under it */
PWND
NTAPI
UserPointerRedirectWindow(
    _In_opt_ PVOID DeviceKey,
    _In_ POINTER_INPUT_TYPE Type)
{
    PPOINTER_REDIRECT Redirect;
    PPOINTER_DEVICE Device;
    PPROCESSINFO Source = NULL;
    PWND Window;
    HWND hWnd;

    if (!gpdeskInputDesktop)
        return NULL;

    Redirect = PointerRedirectFind(gpdeskInputDesktop, FALSE);
    if (!Redirect)
        return NULL;

    PointerRedirectPrune(Redirect);
    hWnd = *PointerRedirectSlot(Redirect, Type);
    if (!hWnd)
    {
        PointerRedirectFreeIfEmpty(Redirect);
        return NULL;
    }

    Window = ValidateHwndNoErr(hWnd);
    if (!Window || !Window->head.pti)
        return NULL;

    /* Input a target's own process injects is left alone */
    Device = DeviceKey ? PointerDeviceFromKey(DeviceKey) : NULL;
    if (Device)
        Source = Device->Owner;

    if (Window->head.pti->ppi == Source)
        return NULL;

    return Window;
}

BOOL
APIENTRY
NtUserRegisterPointerInputTarget(
    _In_ HWND hWnd,
    _In_ ULONG_PTR Reserved,
    _In_ DWORD PointerType,
    _In_ BOOL Register)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
    PWND Window;
    BOOL Ret = FALSE;

    UNREFERENCED_PARAMETER(Reserved);

    UserEnterExclusive();

    Window = UserGetWindowObject(hWnd);
    if (!Window)
        goto Exit;

    if (!pti->ppi->UIAccess || Window->head.pti != pti)
    {
        EngSetLastError(ERROR_ACCESS_DENIED);
        goto Exit;
    }

    if (Register && ((Window->state & WNDS_DESTROYED) || (Window->state2 & WNDS2_INDESTROY)))
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Exit;
    }

    if (PointerType != PT_TOUCH && PointerType != PT_PEN)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Exit;
    }

    Ret = PointerRedirectUpdate(Window, (POINTER_INPUT_TYPE)PointerType, Register);

Exit:
    UserLeave();
    return Ret;
}

/* EOF */
