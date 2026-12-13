/*
 * PROJECT:     ReactOS Win32k subsystem
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Pointer input stack interfaces
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include "../../include/pointertypes.h"

/* The pointer id the mouse always has */
#define POINTER_MOUSE_ID                    1

/* What a touch screen or injector reports for one contact of a frame */
typedef struct _POINTER_CONTACT
{
    UINT32 PointerId;
    POINTER_FLAGS Change;       /* POINTER_FLAG_DOWN, POINTER_FLAG_UPDATE or POINTER_FLAG_UP */
    BOOLEAN Primary;
    BOOLEAN Canceled;
    BOOLEAN New;                /* First frame of the pointer */
    BOOLEAN InRange;            /* Still hovering or touching once the frame is applied */
    BOOLEAN InContact;
    BOOLEAN Enter;              /* Target is new to the pointer */
    BOOLEAN Posted;             /* Out: a pointer message carries this contact */
    USHORT HitTest;
    HWND Target;
    HWND LeaveTarget;           /* Window a hovering pointer moved away from */
    POINT Point;
    TOUCH_MASK TouchMask;
    RECT Contact;
    UINT32 Orientation;
    UINT32 Pressure;
    const VOID *Report;         /* HID report the contact came in, GetRawPointerDeviceData reads it */
    ULONG ReportLength;
    USHORT LinkCollection;
} POINTER_CONTACT, *PPOINTER_CONTACT;

/* pointer.c */
UINT32
NTAPI
UserPointerNewId(VOID);

HANDLE
NTAPI
UserPointerDeviceHandle(
    _In_ PVOID DeviceKey);

VOID
NTAPI
UserPointerAddTouchScreen(
    _In_ PINPUT_DEVICE_INFO DeviceInfo,
    _In_ USHORT LinkCollection,
    _In_ ULONG MaxContacts);

VOID
NTAPI
UserPointerRemoveDevice(
    _In_ PVOID DeviceKey);

PWND
NTAPI
UserPointerRedirectWindow(
    _In_opt_ PVOID DeviceKey,
    _In_ POINTER_INPUT_TYPE Type);

VOID
NTAPI
UserPointerPostTouchFrame(
    _In_ PVOID DeviceKey,
    _Inout_updates_(Count) PPOINTER_CONTACT Contacts,
    _In_ ULONG Count);

VOID
NTAPI
co_UserPointerMessageRetrieved(
    _In_ PTHREADINFO pti,
    _Inout_ PMSG Msg,
    _In_ LONG_PTR ExtraInfo,
    _In_ BOOL FromHardware,
    _In_ BOOL Remove,
    _In_ UINT FilterMin,
    _In_ UINT FilterMax);

LRESULT
NTAPI
UserPointerDefWindowProc(
    _In_ PWND Window,
    _In_ UINT Message,
    _In_ WPARAM wParam,
    _In_ LPARAM lParam);

VOID
NTAPI
UserPointerThreadCleanup(
    _In_ PTHREADINFO pti);

VOID
NTAPI
UserPointerProcessCleanup(
    _In_ PPROCESSINFO ppi);

/* touch.c */
VOID
NTAPI
UserTouchPromotePointer(
    _In_ POINT Point,
    _In_ POINTER_FLAGS Change);

VOID
NTAPI
UserTouchInjectFrame(
    _In_ PVOID DeviceKey,
    _In_reads_(Count) const POINTER_TOUCH_INFO *Contacts,
    _In_ ULONG Count);

VOID
NTAPI
UserTouchForgetDevice(
    _In_ PVOID DeviceKey);

/* feedback.c */
VOID
NTAPI
UserFeedbackVisualizeFrame(
    _In_reads_bytes_(Count * Stride) const VOID *Samples,
    _In_ ULONG Count,
    _In_ ULONG Stride,
    _In_ BOOLEAN Indirect,
    _In_ ULONG Mode);

/* EOF */
