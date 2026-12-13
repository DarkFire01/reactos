/*
 * PROJECT:     ReactOS Win32k subsystem
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Composition transitions, desktop thumbnails and the attributes the DWM acts on
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <win32k.h>
#include <reactos/dwmport.h>

DBG_DEFAULT_CHANNEL(UserWnd);

/* Copies a caller's rectangle, if there is one, into Captured and points Rect at the copy */
static
VOID
IntCaptureRect(
    _Inout_ const RECT **Rect,
    _Out_ PRECT Captured)
{
    RtlZeroMemory(Captured, sizeof(*Captured));
    if (*Rect == NULL)
        return;

    ProbeForRead(*Rect, sizeof(**Rect), 1);
    *Captured = **Rect;
    *Rect = Captured;
}

/* Fills Out from Rect, leaving it empty when there is none */
static
VOID
IntCopyOptionalRect(
    _Out_ PRECT Out,
    _In_opt_ const RECT *Rect)
{
    if (Rect)
        *Out = *Rect;
    else
        RtlZeroMemory(Out, sizeof(*Out));
}

/**
 * @brief
 * Tells the DWM a composition attribute of a top level window changed. Nothing goes out while
 * the desktop is not composed.
 */
VOID
FASTCALL
IntDwmNotifyCompositionAttribute(
    _In_ PWND Window,
    _In_ ULONG Attribute,
    _In_reads_bytes_(Size) const VOID *Data,
    _In_ ULONG Size)
{
    DWM_SET_COMPOSITION_ATTRIBUTE Message;

    if (!IntDwmIsActive() || Size > sizeof(Message.Data))
        return;

    RtlZeroMemory(&Message, sizeof(Message));
    Message.Command = DWM_PORT_SET_COMPOSITION_ATTRIBUTE;
    Message.Window = (ULONG64)(ULONG_PTR)UserHMGetHandle(Window);
    Message.Attribute = Attribute;
    Message.Size = Size;
    RtlCopyMemory(Message.Data, Data, Size);
    IntDwmSendMessage(&Message.Header, FIELD_OFFSET(DWM_SET_COMPOSITION_ATTRIBUTE, Data) + Size);
}

/**
 * @brief
 * The transition the DWM plays for the window's next change, with the rectangles it moves
 * between. A client rectangle needs the window rectangle it belongs to.
 */
BOOL
APIENTRY
NtUserSetWindowCompositionTransition(
    _In_ HWND hWnd,
    _In_ DWORD Transition,
    _In_opt_ const RECT *From,
    _In_opt_ const RECT *FromClient,
    _In_opt_ const RECT *To,
    _In_opt_ const RECT *ToClient,
    _In_opt_ const RECT *Bounds)
{
    RECT Captured[5];
    DWM_SET_TRANSITION Message;
    PWND Window;
    NTSTATUS Status = STATUS_SUCCESS;

    UserEnterExclusive();

    Window = UserGetWindowObject(hWnd);
    if (!Window)
    {
        UserLeave();
        return FALSE;
    }

    if ((FromClient && !From) || (ToClient && !To))
    {
        Status = STATUS_INVALID_PARAMETER;
    }
    else
    {
        _SEH2_TRY
        {
            IntCaptureRect(&From, &Captured[0]);
            IntCaptureRect(&FromClient, &Captured[1]);
            IntCaptureRect(&To, &Captured[2]);
            IntCaptureRect(&ToClient, &Captured[3]);
            IntCaptureRect(&Bounds, &Captured[4]);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }

    if (NT_SUCCESS(Status) && !IntIsTopLevelWindow(Window))
        Status = STATUS_INVALID_HANDLE;

    /* A window that is not composed has nothing to animate, which is not a failure */
    if (NT_SUCCESS(Status) && IntDwmIsActive())
    {
        RtlZeroMemory(&Message, sizeof(Message));
        Message.Command = DWM_PORT_SET_TRANSITION;
        Message.Window = (ULONG64)(ULONG_PTR)hWnd;
        Message.Transition = Transition;
        IntCopyOptionalRect(&Message.From, From);
        IntCopyOptionalRect(&Message.FromClient, FromClient);
        IntCopyOptionalRect(&Message.To, To);
        IntCopyOptionalRect(&Message.ToClient, ToClient);
        IntCopyOptionalRect(&Message.Bounds, Bounds);
        Status = IntDwmSendMessage(&Message.Header, sizeof(Message));
    }

    UserLeave();

    if (!NT_SUCCESS(Status))
    {
        SetLastNtError(Status);
        return FALSE;
    }
    return TRUE;
}

/**
 * @brief
 * Shows Monitor's part of the desktop in Destination of a top level window, or takes it away.
 * Only a thread on the input desktop may ask, for a window on that desktop.
 */
BOOL
APIENTRY
NtUserUpdateDefaultDesktopThumbnail(
    _In_opt_ HWND hWnd,
    _In_ const RECT *Destination,
    _In_ const RECT *Monitor,
    _In_ BYTE Opacity,
    _In_ DWORD Flags)
{
    DWM_UPDATE_DESKTOP_THUMBNAIL Message;
    PTHREADINFO pti;
    PWND Window = NULL;
    NTSTATUS Status = STATUS_SUCCESS;

    RtlZeroMemory(&Message, sizeof(Message));

    UserEnterExclusive();

    if (hWnd)
    {
        Window = UserGetWindowObject(hWnd);
        if (!Window)
        {
            UserLeave();
            return FALSE;
        }
    }

    pti = PsGetCurrentThreadWin32Thread();
    if (Window && (!IntIsTopLevelWindow(Window) || !IntDwmIsActive()))
        Status = STATUS_INVALID_HANDLE;
    else if (pti->rpdesk != gpdeskInputDesktop || (Window && Window->head.rpdesk != gpdeskInputDesktop))
        Status = STATUS_ACCESS_DENIED;

    if (NT_SUCCESS(Status))
    {
        _SEH2_TRY
        {
            ProbeForRead(Destination, sizeof(*Destination), 1);
            ProbeForRead(Monitor, sizeof(*Monitor), 1);
            Message.Destination = *Destination;
            Message.Monitor = *Monitor;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }

    if (NT_SUCCESS(Status))
    {
        Message.Command = DWM_PORT_UPDATE_DESKTOP_THUMBNAIL;
        Message.Window = (ULONG64)(ULONG_PTR)hWnd;
        Message.Opacity = Opacity;
        Message.Flags = Flags;
        Status = IntDwmSendMessage(&Message.Header, sizeof(Message));
    }

    UserLeave();

    if (!NT_SUCCESS(Status))
    {
        SetLastNtError(Status);
        return FALSE;
    }
    return TRUE;
}
