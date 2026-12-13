/*
 * PROJECT:     ReactOS user32.dll
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Pointer input queries and synthetic pointer devices
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <user32.h>
#include <pointertypes.h>

/* What CreateSyntheticPointerDevice2 and InitializePointerDeviceInjection hand to win32k */
typedef struct _SYNTHETIC_POINTER_PARAMS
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
} SYNTHETIC_POINTER_PARAMS;

/* One pointer of the message being processed */
static
BOOL
PointerQueryOne(
    _In_ UINT32 PointerId,
    _In_ POINTER_INPUT_TYPE Type,
    _In_ UINT32 Size,
    _Out_writes_bytes_(Size) PVOID Info)
{
    UINT32 Entries = 1;
    UINT32 Pointers = 1;

    return NtUserGetPointerInfoList(PointerId, Type, FALSE, FALSE, Size, &Entries, &Pointers, Info);
}

/* The coalesced history of one pointer, newest first */
static
BOOL
PointerQueryHistory(
    _In_ UINT32 PointerId,
    _In_ POINTER_INPUT_TYPE Type,
    _In_ UINT32 Size,
    _Inout_ UINT32 *EntriesCount,
    _Out_writes_bytes_opt_(*EntriesCount * Size) PVOID Info)
{
    UINT32 Pointers = 1;

    return NtUserGetPointerInfoList(PointerId, Type, TRUE, FALSE, Size, EntriesCount, &Pointers, Info);
}

/* Every pointer of the frame the message came from */
static
BOOL
PointerQueryFrame(
    _In_ UINT32 PointerId,
    _In_ POINTER_INPUT_TYPE Type,
    _In_ UINT32 Size,
    _Inout_ UINT32 *PointerCount,
    _Out_writes_bytes_opt_(*PointerCount * Size) PVOID Info)
{
    UINT32 Entries = 1;

    return NtUserGetPointerInfoList(PointerId, Type, FALSE, TRUE, Size, &Entries, PointerCount, Info);
}

BOOL
WINAPI
GetPointerInfo(
    _In_ UINT32 pointerId,
    _Out_ POINTER_INFO *pointerInfo)
{
    return PointerQueryOne(pointerId, PT_POINTER, sizeof(*pointerInfo), pointerInfo);
}

BOOL
WINAPI
GetPointerInfoHistory(
    _In_ UINT32 pointerId,
    _Inout_ UINT32 *entriesCount,
    _Out_writes_opt_(*entriesCount) POINTER_INFO *pointerInfo)
{
    return PointerQueryHistory(pointerId, PT_POINTER, sizeof(*pointerInfo), entriesCount, pointerInfo);
}

BOOL
WINAPI
GetPointerFrameInfo(
    _In_ UINT32 pointerId,
    _Inout_ UINT32 *pointerCount,
    _Out_writes_opt_(*pointerCount) POINTER_INFO *pointerInfo)
{
    return PointerQueryFrame(pointerId, PT_POINTER, sizeof(*pointerInfo), pointerCount, pointerInfo);
}

BOOL
WINAPI
GetPointerFrameInfoHistory(
    _In_ UINT32 pointerId,
    _Inout_ UINT32 *entriesCount,
    _Inout_ UINT32 *pointerCount,
    _Out_writes_opt_(*entriesCount * *pointerCount) POINTER_INFO *pointerInfo)
{
    return NtUserGetPointerInfoList(pointerId, PT_POINTER, TRUE, TRUE, sizeof(*pointerInfo),
                                    entriesCount, pointerCount, pointerInfo);
}

BOOL
WINAPI
GetPointerTouchInfo(
    _In_ UINT32 pointerId,
    _Out_ POINTER_TOUCH_INFO *touchInfo)
{
    return PointerQueryOne(pointerId, PT_TOUCH, sizeof(*touchInfo), touchInfo);
}

BOOL
WINAPI
GetPointerTouchInfoHistory(
    _In_ UINT32 pointerId,
    _Inout_ UINT32 *entriesCount,
    _Out_writes_opt_(*entriesCount) POINTER_TOUCH_INFO *touchInfo)
{
    return PointerQueryHistory(pointerId, PT_TOUCH, sizeof(*touchInfo), entriesCount, touchInfo);
}

BOOL
WINAPI
GetPointerFrameTouchInfo(
    _In_ UINT32 pointerId,
    _Inout_ UINT32 *pointerCount,
    _Out_writes_opt_(*pointerCount) POINTER_TOUCH_INFO *touchInfo)
{
    return PointerQueryFrame(pointerId, PT_TOUCH, sizeof(*touchInfo), pointerCount, touchInfo);
}

BOOL
WINAPI
GetPointerFrameTouchInfoHistory(
    _In_ UINT32 pointerId,
    _Inout_ UINT32 *entriesCount,
    _Inout_ UINT32 *pointerCount,
    _Out_writes_opt_(*entriesCount * *pointerCount) POINTER_TOUCH_INFO *touchInfo)
{
    return NtUserGetPointerInfoList(pointerId, PT_TOUCH, TRUE, TRUE, sizeof(*touchInfo),
                                    entriesCount, pointerCount, touchInfo);
}

BOOL
WINAPI
GetPointerPenInfo(
    _In_ UINT32 pointerId,
    _Out_ POINTER_PEN_INFO *penInfo)
{
    return PointerQueryOne(pointerId, PT_PEN, sizeof(*penInfo), penInfo);
}

BOOL
WINAPI
GetPointerPenInfoHistory(
    _In_ UINT32 pointerId,
    _Inout_ UINT32 *entriesCount,
    _Out_writes_opt_(*entriesCount) POINTER_PEN_INFO *penInfo)
{
    return PointerQueryHistory(pointerId, PT_PEN, sizeof(*penInfo), entriesCount, penInfo);
}

BOOL
WINAPI
GetPointerFramePenInfo(
    _In_ UINT32 pointerId,
    _Inout_ UINT32 *pointerCount,
    _Out_writes_opt_(*pointerCount) POINTER_PEN_INFO *penInfo)
{
    return PointerQueryFrame(pointerId, PT_PEN, sizeof(*penInfo), pointerCount, penInfo);
}

BOOL
WINAPI
GetPointerFramePenInfoHistory(
    _In_ UINT32 pointerId,
    _Inout_ UINT32 *entriesCount,
    _Inout_ UINT32 *pointerCount,
    _Out_writes_opt_(*entriesCount * *pointerCount) POINTER_PEN_INFO *penInfo)
{
    return NtUserGetPointerInfoList(pointerId, PT_PEN, TRUE, TRUE, sizeof(*penInfo),
                                    entriesCount, pointerCount, penInfo);
}

/* Touch pad pointers share the touch layout */
BOOL
WINAPI
GetPointerTouchpadInfo(
    _In_ UINT32 pointerId,
    _Out_ POINTER_TOUCH_INFO *touchpadInfo)
{
    return PointerQueryOne(pointerId, PT_TOUCHPAD, sizeof(*touchpadInfo), touchpadInfo);
}

BOOL
WINAPI
GetPointerTouchpadInfoHistory(
    _In_ UINT32 pointerId,
    _Inout_ UINT32 *entriesCount,
    _Out_writes_opt_(*entriesCount) POINTER_TOUCH_INFO *touchpadInfo)
{
    return PointerQueryHistory(pointerId, PT_TOUCHPAD, sizeof(*touchpadInfo), entriesCount, touchpadInfo);
}

BOOL
WINAPI
GetPointerFrameTouchpadInfo(
    _In_ UINT32 pointerId,
    _Inout_ UINT32 *pointerCount,
    _Out_writes_opt_(*pointerCount) POINTER_TOUCH_INFO *touchpadInfo)
{
    return PointerQueryFrame(pointerId, PT_TOUCHPAD, sizeof(*touchpadInfo), pointerCount, touchpadInfo);
}

BOOL
WINAPI
GetPointerFrameTouchpadInfoHistory(
    _In_ UINT32 pointerId,
    _Inout_ UINT32 *entriesCount,
    _Inout_ UINT32 *pointerCount,
    _Out_writes_opt_(*entriesCount * *pointerCount) POINTER_TOUCH_INFO *touchpadInfo)
{
    return NtUserGetPointerInfoList(pointerId, PT_TOUCHPAD, TRUE, TRUE, sizeof(*touchpadInfo),
                                    entriesCount, pointerCount, touchpadInfo);
}

/* Windows 11 answers every one of these with ERROR_NOT_SUPPORTED from user mode */
BOOL
WINAPI
GetPointerFrameArrivalTimes(
    _In_ UINT32 pointerId,
    _In_ UINT32 entriesCount,
    _Out_writes_opt_(entriesCount) UINT64 *pointerTimes)
{
    UNREFERENCED_PARAMETER(pointerId);
    UNREFERENCED_PARAMETER(entriesCount);
    UNREFERENCED_PARAMETER(pointerTimes);

    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}

BOOL
WINAPI
RegisterPointerInputTargetEx(
    _In_ HWND hwnd,
    _In_ POINTER_INPUT_TYPE pointerType,
    _In_ BOOL fObserve)
{
    UNREFERENCED_PARAMETER(hwnd);
    UNREFERENCED_PARAMETER(pointerType);
    UNREFERENCED_PARAMETER(fObserve);

    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}

BOOL
WINAPI
UnregisterPointerInputTargetEx(
    _In_ HWND hwnd,
    _In_ POINTER_INPUT_TYPE pointerType)
{
    UNREFERENCED_PARAMETER(hwnd);
    UNREFERENCED_PARAMETER(pointerType);

    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}

BOOL
WINAPI
RegisterPointerInputTarget(
    _In_ HWND hwnd,
    _In_ POINTER_INPUT_TYPE pointerType)
{
    return NtUserRegisterPointerInputTarget(hwnd, 0, pointerType, TRUE);
}

BOOL
WINAPI
UnregisterPointerInputTarget(
    _In_ HWND hwnd,
    _In_ POINTER_INPUT_TYPE pointerType)
{
    return NtUserRegisterPointerInputTarget(hwnd, 0, pointerType, FALSE);
}

HANDLE
WINAPI
CreateSyntheticPointerDevice2(
    _In_ PVOID parameters)
{
    HANDLE Device = NULL;

    if (!NtUserCreateSyntheticPointerDevice2(parameters, &Device))
        return NULL;

    return Device;
}

HANDLE
WINAPI
CreateSyntheticPointerDevice(
    _In_ POINTER_INPUT_TYPE pointerType,
    _In_ ULONG maxCount,
    _In_ DWORD mode)
{
    SYNTHETIC_POINTER_PARAMS Params;

    RtlZeroMemory(&Params, sizeof(Params));
    Params.Type = pointerType;
    Params.MaxCount = maxCount;
    Params.Mode = mode;

    return CreateSyntheticPointerDevice2(&Params);
}

BOOL
WINAPI
InitializePointerDeviceInjection(
    _In_ POINTER_INPUT_TYPE pointerType,
    _In_ ULONG maxCount,
    _In_opt_ HANDLE owner,
    _In_ DWORD mode,
    _Out_ HANDLE *device)
{
    SYNTHETIC_POINTER_PARAMS Params;

    RtlZeroMemory(&Params, sizeof(Params));
    Params.Type = pointerType;
    Params.MaxCount = maxCount;
    Params.Mode = mode;
    Params.Owner = owner;

    return NtUserCreateSyntheticPointerDevice2(&Params, device);
}

BOOL
WINAPI
InitializePointerDeviceInjectionEx(
    _In_ POINTER_INPUT_TYPE pointerType,
    _In_ ULONG maxCount,
    _In_opt_ HANDLE owner,
    _In_ DWORD mode,
    _In_opt_ PVOID reserved,
    _Out_ HANDLE *device)
{
    UNREFERENCED_PARAMETER(reserved);

    return InitializePointerDeviceInjection(pointerType, maxCount, owner, mode, device);
}

/**
 * @brief Tells how HIMETRIC units scale at a pixel location for the calling thread.
 *
 * Every monitor shares one DPI here, so the scale stays one to one.
 */
BOOL
WINAPI
GetHimetricScaleFactorFromPixelLocation(
    _In_opt_ HWND hwnd,
    _In_ POINT location,
    _Out_ UINT *scaleX,
    _Out_ UINT *scaleY)
{
    UNREFERENCED_PARAMETER(location);

    if (!hwnd || !scaleX || !scaleY)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    *scaleX = 1;
    *scaleY = 1;
    return TRUE;
}

/* Touch hit testing proximity */

/* Score of a control no point of the contact reaches */
#define PROXIMITY_UNRANKED          0xFFE
#define PROXIMITY_RANK_LIMIT        0xFFD
#define PROXIMITY_BIAS_LIMIT        20
#define PROXIMITY_PACK_REACH        511
#define PROXIMITY_PACK_INVALID      0xFFF00000
#define PROXIMITY_OUTLINE_POINTS    12

/* The touch contact as the ranking sees it */
typedef struct _PROXIMITY_CONTACT
{
    RECT Visible;
    RECT Box;
    POINT Point;
    ULONG OutlineCount;
    POINT Outline[PROXIMITY_OUTLINE_POINTS];
} PROXIMITY_CONTACT, *PPROXIMITY_CONTACT;

static
LONG
ProximitySign(
    _In_ LONG Value)
{
    return (Value > 0) - (Value < 0);
}

static
BOOL
ProximitySamePoint(
    _In_ POINT First,
    _In_ POINT Second)
{
    return First.x == Second.x && First.y == Second.y;
}

static
BOOL
ProximityInputValid(
    _In_ const TOUCH_HIT_TESTING_INPUT *Input)
{
    const RECT *Box = &Input->boundingBox;
    const RECT *Visible = &Input->nonOccludedBoundingBox;
    BOOL Collapsed;

    /* A box shrunk to the touch point still counts as holding it */
    Collapsed = Box->left == Input->point.x && Box->right == Input->point.x &&
                Box->top == Input->point.y && Box->bottom == Input->point.y;

    if (!Collapsed && !PtInRect(Box, Input->point))
        return FALSE;

    return Box->left <= Visible->left && Box->top <= Visible->top &&
           Box->right >= Visible->right && Box->bottom >= Visible->bottom;
}

/**
 * @brief Describes the contact area by its box, or by a twelve point outline of the ellipse inside it.
 */
static
VOID
ProximityBuildContact(
    _In_ const TOUCH_HIT_TESTING_INPUT *Input,
    _Out_ PPROXIMITY_CONTACT Contact)
{
    LONG Left = Input->boundingBox.left;
    LONG Top = Input->boundingBox.top;
    LONG Right = Input->boundingBox.right;
    LONG Bottom = Input->boundingBox.bottom;
    LONG Width = Right - Left;
    LONG Rise = Top - Bottom;
    LONG MidX = (Left + Right) / 2;
    LONG MidY = (Top + Bottom) / 2;
    LONG Near7, Near25, Far7, Far25;
    LONG Low7, Low25, High7, High25;
    POINT *Outline = Contact->Outline;

    RtlZeroMemory(Contact, sizeof(*Contact));
    Contact->Visible = Input->nonOccludedBoundingBox;
    Contact->Box = Input->boundingBox;
    Contact->Point = Input->point;

    if (Width < 4 || Bottom - Top < 4)
    {
        Outline[0].x = Left;  Outline[0].y = Top;
        Outline[1].x = Left;  Outline[1].y = Bottom;
        Outline[2].x = Right; Outline[2].y = Bottom;
        Outline[3].x = Right; Outline[3].y = Top;
        Contact->OutlineCount = 4;
        return;
    }

    Near7 = Left + 7 * Width / 100;
    Near25 = Left + 25 * Width / 100;
    Far7 = (Left + Right) - Near7;
    Far25 = (Left + Right) - Near25;
    Low7 = Bottom + 7 * Rise / 100;
    Low25 = Bottom + 25 * Rise / 100;
    High7 = Top - 7 * Rise / 100;
    High25 = Top - 25 * Rise / 100;

    Outline[0].x = Left;    Outline[0].y = MidY;
    Outline[1].x = Near7;   Outline[1].y = Low25;
    Outline[2].x = Near25;  Outline[2].y = Low7;
    Outline[3].x = MidX;    Outline[3].y = Bottom;
    Outline[4].x = Far25;   Outline[4].y = Low7;
    Outline[5].x = Far7;    Outline[5].y = Low25;
    Outline[6].x = Right;   Outline[6].y = MidY;
    Outline[7].x = Far7;    Outline[7].y = High25;
    Outline[8].x = Far25;   Outline[8].y = High7;
    Outline[9].x = MidX;    Outline[9].y = Top;
    Outline[10].x = Near25; Outline[10].y = High7;
    Outline[11].x = Near7;  Outline[11].y = High25;
    Contact->OutlineCount = PROXIMITY_OUTLINE_POINTS;
}

/**
 * @brief Scores a candidate point: its distance from the touch plus a small pull toward the control center.
 */
static
USHORT
ProximityRank(
    _In_ POINT Touch,
    _In_ POINT Candidate,
    _In_ const RECT *Bounds,
    _In_ POINT Center)
{
    LONG Distance = abs(Touch.x - Candidate.x) + abs(Touch.y - Candidate.y);
    LONG Bias;

    if (Touch.x > Bounds->left && Touch.x < Bounds->right)
        Bias = abs(Center.y - Candidate.y);
    else
        Bias = abs(Center.x - Candidate.x);

    Distance += min(Bias, PROXIMITY_BIAS_LIMIT);
    return (USHORT)min(Distance, PROXIMITY_RANK_LIMIT);
}

/* Where the segment from First to Second meets the line through LineA and LineB, rounded to the nearest pixel */
static
BOOL
ProximitySegmentMeetsLine(
    _In_ POINT First,
    _In_ POINT Second,
    _In_ POINT LineA,
    _In_ POINT LineB,
    _Out_ POINT *Hit)
{
    LONG FirstSide = (LineA.x - First.x) * (LineB.y - First.y) - (LineA.y - First.y) * (LineB.x - First.x);
    LONG SecondSide = (LineB.y - Second.y) * (LineA.x - Second.x) - (LineB.x - Second.x) * (LineA.y - Second.y);
    LONG StepX = Second.x - First.x;
    LONG StepY = Second.y - First.y;
    LONG Divisor;
    LONG Half;
    LONG Along;

    if (FirstSide == 0)
    {
        if (SecondSide == 0)
            return FALSE;

        *Hit = First;
        return TRUE;
    }

    if (SecondSide == 0)
    {
        *Hit = Second;
        return TRUE;
    }

    if (ProximitySign(FirstSide) == ProximitySign(SecondSide))
        return FALSE;

    Divisor = StepX * (LineB.y - LineA.y) + StepY * (LineA.x - LineB.x);
    if (Divisor == 0)
        return FALSE;

    Half = Divisor / 2;
    if (Half < 0)
        Half = -Half;

    Along = StepX * FirstSide;
    Hit->x = First.x + (Along + ProximitySign(Along) * Half) / Divisor;
    Along = StepY * FirstSide;
    Hit->y = First.y + (Along + ProximitySign(Along) * Half) / Divisor;
    return TRUE;
}

/* The two points where the line through First and Second crosses the contact outline */
static
BOOL
ProximityLineCrossesContact(
    _In_ POINT First,
    _In_ POINT Second,
    _In_ const PROXIMITY_CONTACT *Contact,
    _Out_ POINT *Entry,
    _Out_ POINT *Exit)
{
    const RECT *Visible = &Contact->Visible;
    POINT Hits[2];
    POINT Hit;
    ULONG Found = 0;
    ULONG Index;

    if (ProximitySamePoint(First, Second))
        return FALSE;

    if (max(First.x, Second.x) < Visible->left || min(First.x, Second.x) > Visible->right ||
        max(First.y, Second.y) < Visible->top || min(First.y, Second.y) > Visible->bottom)
    {
        return FALSE;
    }

    for (Index = 0; Index < Contact->OutlineCount && Found < 2; Index++)
    {
        if (!ProximitySegmentMeetsLine(Contact->Outline[Index],
                                       Contact->Outline[(Index + 1) % Contact->OutlineCount],
                                       First, Second, &Hit))
        {
            continue;
        }

        if (Found != 0 && ProximitySamePoint(Hit, Hits[0]))
            continue;

        Hits[Found++] = Hit;
    }

    if (Found != 2)
        return FALSE;

    *Entry = Hits[0];
    *Exit = Hits[1];
    return TRUE;
}

/**
 * @brief Clips the segment from First to Second to the part that lies under the contact outline.
 */
static
BOOL
ProximityClipSegment(
    _In_ POINT First,
    _In_ POINT Second,
    _In_ const PROXIMITY_CONTACT *Contact,
    _Out_ POINT *Low,
    _Out_ POINT *High)
{
    POINT Entry;
    POINT Exit;
    LONG Swap;

    if (!ProximityLineCrossesContact(First, Second, Contact, &Entry, &Exit))
        return FALSE;

    Low->x = max(min(Entry.x, Exit.x), min(First.x, Second.x));
    High->x = min(max(Entry.x, Exit.x), max(First.x, Second.x));
    if (Low->x > High->x)
        return FALSE;

    Low->y = max(min(Entry.y, Exit.y), min(First.y, Second.y));
    High->y = min(max(Entry.y, Exit.y), max(First.y, Second.y));
    if (Low->y > High->y)
        return FALSE;

    /* Keep the slope of the original segment */
    if (ProximitySign(First.x - Second.x) * ProximitySign(First.y - Second.y) !=
        ProximitySign(Low->x - High->x) * ProximitySign(Low->y - High->y))
    {
        Swap = Low->x;
        Low->x = High->x;
        High->x = Swap;
    }

    return TRUE;
}

/* The point of the segment from Start to End closest to Point */
static
VOID
ProximitySnapToSegment(
    _In_ POINT Start,
    _In_ POINT End,
    _In_ POINT Point,
    _Out_ POINT *Snapped)
{
    LONG StepX = End.x - Start.x;
    LONG StepY = End.y - Start.y;
    LONG OffsetX = Point.x - Start.x;
    LONG OffsetY = Point.y - Start.y;
    LONG Length = StepX * StepX + StepY * StepY;
    LONG ToStart = OffsetX * OffsetX + OffsetY * OffsetY;
    LONG ToEnd = (Point.x - End.x) * (Point.x - End.x) + (Point.y - End.y) * (Point.y - End.y);
    LONGLONG Cross;

    if (ToEnd >= ToStart + Length)
    {
        *Snapped = Start;
        return;
    }

    if (ToStart >= ToEnd + Length)
    {
        *Snapped = End;
        return;
    }

    Cross = (LONGLONG)(StepY * OffsetX) - (LONGLONG)(StepX * OffsetY);
    Snapped->x = (LONG)(((LONGLONG)Length * Point.x - Cross * StepY) / Length);
    Snapped->y = (LONG)(((LONGLONG)Length * Point.y + Cross * StepX) / Length);
}

/**
 * @brief Ranks one edge of a control rectangle and keeps it when it beats the best so far.
 */
static
VOID
ProximityRankEdge(
    _In_ LONG StartX,
    _In_ LONG StartY,
    _In_ LONG EndX,
    _In_ LONG EndY,
    _In_ const RECT *Control,
    _In_ const PROXIMITY_CONTACT *Contact,
    _Inout_ POINT *Best,
    _Inout_ USHORT *BestRank)
{
    const RECT *Visible = &Contact->Visible;
    POINT Start = { StartX, StartY };
    POINT End = { EndX, EndY };
    POINT Candidate = { 0, 0 };
    POINT Low = { 0, 0 };
    POINT High = { 0, 0 };
    POINT Center;
    LONG Smaller;
    LONG Larger;
    USHORT Rank;

    if (max(StartX, EndX) >= Visible->left && min(StartX, EndX) < Visible->right &&
        max(StartY, EndY) >= Visible->top && min(StartY, EndY) < Visible->bottom &&
        ProximityClipSegment(Start, End, Contact, &Low, &High))
    {
        /* The control edges are straight lines, so the clipped piece is pinned to one axis */
        if (Low.x == High.x)
        {
            Smaller = min(Low.y, High.y);
            Larger = max(Low.y, High.y);
            Low.y = (Smaller <= Visible->top) ? Visible->top : Smaller;
            High.y = (Larger >= Visible->bottom - 1) ? Visible->bottom - 1 : Larger;
        }
        else
        {
            Smaller = min(Low.x, High.x);
            Larger = max(Low.x, High.x);
            High.y = Low.y;
            Low.x = (Smaller <= Visible->left) ? Visible->left : Smaller;
            High.x = (Larger >= Visible->right - 1) ? Visible->right - 1 : Larger;
        }

        ProximitySnapToSegment(Low, High, Contact->Point, &Candidate);
    }

    if (*BestRank != PROXIMITY_UNRANKED && ProximitySamePoint(Candidate, *Best))
        return;

    Center.x = (Control->left + Control->right) / 2;
    Center.y = (Control->top + Control->bottom) / 2;
    Rank = ProximityRank(Contact->Point, Candidate, Control, Center);
    if (*BestRank == PROXIMITY_UNRANKED || Rank < *BestRank)
    {
        *Best = Candidate;
        *BestRank = Rank;
    }
}

static
USHORT
ProximityRankRect(
    _In_ const RECT *Control,
    _In_ const PROXIMITY_CONTACT *Contact,
    _Out_ POINT *Offset)
{
    const RECT *Visible = &Contact->Visible;
    USHORT Rank = PROXIMITY_UNRANKED;
    POINT Best = { 0, 0 };
    RECT Area;
    LONG Right;
    LONG Bottom;

    Offset->x = 0;
    Offset->y = 0;

    if (max(Control->left, Visible->left) >= min(Control->right, Visible->right) ||
        max(Control->top, Visible->top) >= min(Control->bottom, Visible->bottom))
    {
        return PROXIMITY_UNRANKED;
    }

    if (!IntersectRect(&Area, Control, Control) || Area.left == Area.right || Area.top == Area.bottom)
        return PROXIMITY_UNRANKED;

    Right = Area.right - 1;
    Bottom = Area.bottom - 1;

    if (Area.left == Right)
    {
        ProximityRankEdge(Area.left, Area.top, Area.left, Bottom, Control, Contact, &Best, &Rank);
    }
    else if (Area.top == Bottom)
    {
        ProximityRankEdge(Area.left, Bottom, Right, Bottom, Control, Contact, &Best, &Rank);
    }
    else
    {
        ProximityRankEdge(Area.left, Area.top, Area.left, Bottom, Control, Contact, &Best, &Rank);
        ProximityRankEdge(Right, Bottom, Right, Area.top, Control, Contact, &Best, &Rank);
        ProximityRankEdge(Area.left, Bottom, Right, Bottom, Control, Contact, &Best, &Rank);
        ProximityRankEdge(Right, Area.top, Area.left, Area.top, Control, Contact, &Best, &Rank);
    }

    if (Rank != PROXIMITY_UNRANKED)
    {
        Offset->x = Best.x - Contact->Point.x;
        Offset->y = Best.y - Contact->Point.y;
    }

    return Rank;
}

/* Inside the polygon and off its outline */
static
BOOL
ProximityStrictlyInside(
    _In_ UINT32 Count,
    _In_reads_(Count) const POINT *Polygon,
    _In_ POINT Point)
{
    const POINT *Left;
    const POINT *Right;
    BOOL Inside = FALSE;
    UINT32 Index;
    UINT32 Previous;
    LONG Across;
    LONG Along;

    for (Index = 0, Previous = Count - 1; Index < Count; Previous = Index++)
    {
        if (Polygon[Index].x <= Polygon[Previous].x)
        {
            Left = &Polygon[Index];
            Right = &Polygon[Previous];
        }
        else
        {
            Left = &Polygon[Previous];
            Right = &Polygon[Index];
        }

        if (Point.x <= Left->x || Point.x > Right->x)
        {
            if (Left->x == Right->x && Point.x == Left->x)
                return FALSE;
            continue;
        }

        Across = (Right->x - Left->x) * (Point.y - Left->y);
        Along = (Right->y - Left->y) * (Point.x - Left->x);
        if (Across == Along)
            return FALSE;

        if (Across < Along)
            Inside = !Inside;
    }

    return Inside;
}

/**
 * @brief Rates how well a touch contact reaches a rectangular control.
 */
BOOL
WINAPI
EvaluateProximityToRect(
    _In_ const RECT *controlBoundingBox,
    _In_ const TOUCH_HIT_TESTING_INPUT *pHitTestingInput,
    _Out_ TOUCH_HIT_TESTING_PROXIMITY_EVALUATION *pProximityEval)
{
    PROXIMITY_CONTACT Contact;
    POINT Offset;

    if (!pHitTestingInput || !pProximityEval || !controlBoundingBox || !ProximityInputValid(pHitTestingInput))
    {
        SetLastError(ERROR_BAD_ARGUMENTS);
        return FALSE;
    }

    if (controlBoundingBox->top == controlBoundingBox->bottom ||
        controlBoundingBox->left == controlBoundingBox->right)
    {
        pProximityEval->score = TOUCH_HIT_TESTING_PROXIMITY_FARTHEST;
        return TRUE;
    }

    if (PtInRect(controlBoundingBox, pHitTestingInput->point))
    {
        pProximityEval->adjustedPoint = pHitTestingInput->point;
        pProximityEval->score = TOUCH_HIT_TESTING_PROXIMITY_CLOSEST;
        return TRUE;
    }

    ProximityBuildContact(pHitTestingInput, &Contact);
    pProximityEval->score = ProximityRankRect(controlBoundingBox, &Contact, &Offset);
    pProximityEval->adjustedPoint.x = pHitTestingInput->point.x + Offset.x;
    pProximityEval->adjustedPoint.y = pHitTestingInput->point.y + Offset.y;
    return TRUE;
}

/**
 * @brief Rates how well a touch contact reaches a polygonal control.
 */
BOOL
WINAPI
EvaluateProximityToPolygon(
    _In_ UINT32 numVertices,
    _In_reads_(numVertices) const POINT *controlPolygon,
    _In_ const TOUCH_HIT_TESTING_INPUT *pHitTestingInput,
    _Out_ TOUCH_HIT_TESTING_PROXIMITY_EVALUATION *pProximityEval)
{
    const POINT *Polygon = controlPolygon;
    const POINT *Left;
    const POINT *Right;
    PROXIMITY_CONTACT Contact;
    POINT Touch;
    POINT Low;
    POINT High;
    POINT Candidate;
    POINT Center;
    POINT Trial;
    RECT Bounds;
    LONGLONG Area = 0;
    LONGLONG SumX = 0;
    LONGLONG SumY = 0;
    LONG Cross;
    LONG StepX;
    LONG StepY;
    BOOL Inside = FALSE;
    BOOL Try;
    USHORT Best = PROXIMITY_UNRANKED;
    USHORT Rank;
    UINT32 Index;
    UINT32 Previous;

    if (!pHitTestingInput || !pProximityEval || !controlPolygon || numVertices < 3 ||
        !ProximityInputValid(pHitTestingInput))
    {
        SetLastError(ERROR_BAD_ARGUMENTS);
        return FALSE;
    }

    Touch = pHitTestingInput->point;
    Bounds.left = Bounds.right = Polygon[0].x;
    Bounds.top = Bounds.bottom = Polygon[0].y;

    /* One pass for the signed area, the centroid sums, the bounds and whether the touch is inside */
    for (Index = 0, Previous = numVertices - 1; Index < numVertices; Previous = Index++)
    {
        Cross = Polygon[Previous].x * Polygon[Index].y - Polygon[Previous].y * Polygon[Index].x;
        Area += Cross;
        SumX += (LONGLONG)Cross * (Polygon[Index].x + Polygon[Previous].x);
        SumY += (LONGLONG)Cross * (Polygon[Index].y + Polygon[Previous].y);

        Bounds.left = min(Bounds.left, Polygon[Index].x);
        Bounds.right = max(Bounds.right, Polygon[Index].x);
        Bounds.top = min(Bounds.top, Polygon[Index].y);
        Bounds.bottom = max(Bounds.bottom, Polygon[Index].y);

        if ((Polygon[Index].x < Touch.x) != (Touch.x <= Polygon[Previous].x))
            continue;

        if (Polygon[Index].x <= Polygon[Previous].x)
        {
            Left = &Polygon[Index];
            Right = &Polygon[Previous];
        }
        else
        {
            Left = &Polygon[Previous];
            Right = &Polygon[Index];
        }

        if ((Right->x - Left->x) * (Touch.y - Left->y) < (Right->y - Left->y) * (Touch.x - Left->x))
            Inside = !Inside;
    }

    if (Inside)
    {
        pProximityEval->adjustedPoint = Touch;
        pProximityEval->score = TOUCH_HIT_TESTING_PROXIMITY_CLOSEST;
        return TRUE;
    }

    if (Area == 0)
    {
        pProximityEval->score = TOUCH_HIT_TESTING_PROXIMITY_FARTHEST;
        return TRUE;
    }

    pProximityEval->adjustedPoint = Touch;
    Center.x = (LONG)(SumX / (3 * Area));
    Center.y = (LONG)(SumY / (3 * Area));
    ProximityBuildContact(pHitTestingInput, &Contact);

    for (Index = 0, Previous = numVertices - 1; Index < numVertices; Previous = Index++)
    {
        if (!ProximityClipSegment(Polygon[Previous], Polygon[Index], &Contact, &Low, &High))
            continue;

        ProximitySnapToSegment(Low, High, Touch, &Candidate);
        if (ProximitySamePoint(Candidate, pProximityEval->adjustedPoint))
            continue;

        Rank = ProximityRank(Touch, Candidate, &Bounds, Center);
        if (Rank < Best)
        {
            Best = Rank;
            pProximityEval->adjustedPoint = Candidate;
        }
    }

    if (Best != PROXIMITY_UNRANKED)
    {
        /* A point snapped onto the outline is moved one pixel further in when that lands strictly inside */
        Candidate = pProximityEval->adjustedPoint;
        StepX = 0;
        StepY = 0;

        if (Candidate.x > Touch.x && Candidate.x < Contact.Visible.right - 1)
            StepX = 1;
        else if (Candidate.x < Touch.x && Candidate.x > Contact.Visible.left)
            StepX = -1;

        if (Candidate.y > Touch.y && Candidate.y < Contact.Visible.bottom - 1)
            StepY = 1;
        else if (Candidate.y < Touch.y && Candidate.y > Contact.Visible.top)
            StepY = -1;

        for (Index = 0; Index < 4; Index++)
        {
            Trial = Candidate;
            Try = (Index == 0);

            if ((Index & 1) && StepX)
            {
                Trial.x += StepX;
                Try = TRUE;
            }

            if ((Index & 2) && StepY)
            {
                Trial.y += StepY;
                Try = TRUE;
            }

            if (!Try || !PtInRect(&Contact.Visible, Trial))
                continue;

            if (ProximityStrictlyInside(numVertices, Polygon, Trial))
            {
                pProximityEval->adjustedPoint = Trial;
                break;
            }
        }
    }

    pProximityEval->score = Best;
    return TRUE;
}

/**
 * @brief Packs a proximity evaluation into the value a WM_TOUCHHITTESTING handler returns.
 */
LRESULT
WINAPI
PackTouchHitTestingProximityEvaluation(
    _In_ const TOUCH_HIT_TESTING_INPUT *pHitTestingInput,
    _In_ const TOUCH_HIT_TESTING_PROXIMITY_EVALUATION *pProximityEval)
{
    LONG OffsetX = pProximityEval->adjustedPoint.x - pHitTestingInput->point.x;
    LONG OffsetY = pProximityEval->adjustedPoint.y - pHitTestingInput->point.y;
    ULONG Packed;

    if (pProximityEval->score > TOUCH_HIT_TESTING_PROXIMITY_FARTHEST ||
        abs(OffsetX) >= PROXIMITY_PACK_REACH || abs(OffsetY) >= PROXIMITY_PACK_REACH)
    {
        return (LRESULT)(ULONG)PROXIMITY_PACK_INVALID;
    }

    Packed = ((ULONG)pProximityEval->score << 20) | (((ULONG)OffsetX & 0x3FF) << 10) | ((ULONG)OffsetY & 0x3FF);
    return (LRESULT)Packed;
}

/* EOF */
