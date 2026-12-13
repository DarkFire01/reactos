/*
 * PROJECT:     ReactOS Win32k subsystem
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Resize layout synchronization and input queries of modern app windows
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <win32k.h>
DBG_DEFAULT_CHANNEL(UserMisc);

NTSYSAPI
NTSTATUS
NTAPI
RtlCapabilityCheck(
    _In_opt_ HANDLE Token,
    _In_ PCUNICODE_STRING CapabilityName,
    _Out_ PBOOLEAN HasCapability);

/* tagINPUT_MESSAGE_DATA as GetLatestInputMessageData hands it out */
typedef struct _USER_INPUT_MESSAGE_DATA
{
    ULONG cbSize;
    HWND hwnd;
    ULONG Message;
    WPARAM WParam;
    LPARAM LParam;
    ULONG TickCount;
    LONG X;
    LONG Y;
    ULONG Reserved1;
    ULONG DeviceType;
    ULONG OriginId;
    HANDLE hDevice;
    UCHAR Reserved[24];
} USER_INPUT_MESSAGE_DATA, *PUSER_INPUT_MESSAGE_DATA;

#ifdef _WIN64
C_ASSERT(sizeof(USER_INPUT_MESSAGE_DATA) == 96);
C_ASSERT(FIELD_OFFSET(USER_INPUT_MESSAGE_DATA, DeviceType) == 56);
#endif

static ATOM AtomResizeSync;

static
BOOLEAN
UserCanSyncResize(
    _In_ PWND Window)
{
    ULONG Fnid = Window->fnid & ~(FNID_DESTROY | FNID_FREED);

    return (Fnid != FNID_DESKTOP && Fnid != FNID_MESSAGEWND);
}

/**
 * @brief
 * Turns synchronization of a window's resizes with its DirectComposition
 * content on or off.
 */
BOOL
APIENTRY
NtUserEnableResizeLayoutSynchronization(
    _In_ HWND hWnd,
    _In_ BOOL Enable)
{
    PWND Window;
    BOOL Ret = FALSE;

    UserEnterExclusive();

    Window = UserGetWindowObject(hWnd);
    if (!Window || !UserCanSyncResize(Window))
        goto Leave;

    if (!AtomResizeSync)
        AtomResizeSync = IntAddGlobalAtom(L"SysResizeSync", TRUE);
    if (!AtomResizeSync)
        goto Leave;

    if (Enable)
        Ret = UserSetProp(Window, AtomResizeSync, UlongToHandle(1), TRUE);
    else
    {
        UserRemoveProp(Window, AtomResizeSync, TRUE);
        Ret = TRUE;
    }

Leave:
    UserLeave();
    return Ret;
}

/**
 * @brief
 * Tells whether a window's resizes are synchronized with its content.
 */
BOOL
APIENTRY
NtUserIsResizeLayoutSynchronizationEnabled(
    _In_ HWND hWnd)
{
    PWND Window;
    BOOL Ret = FALSE;

    UserEnterShared();

    Window = UserGetWindowObject(hWnd);
    if (Window && UserCanSyncResize(Window) && AtomResizeSync)
        Ret = (UserGetProp(Window, AtomResizeSync, TRUE) != NULL);

    UserLeave();
    return Ret;
}

/**
 * @brief
 * Gets the composition object a synchronized resize of the window waits on.
 *
 * @remarks
 * No window has one, so the handle returned is always NULL.
 */
BOOL
APIENTRY
NtUserGetResizeDCompositionSynchronizationObject(
    _In_ HWND hWnd,
    _Out_ PHANDLE pHandle)
{
    BOOL Ret = TRUE;

    if (!pHandle)
    {
        SetLastNtError(STATUS_INVALID_PARAMETER);
        return FALSE;
    }

    UserEnterShared();
    UserGetWindowObject(hWnd);
    UserLeave();

    _SEH2_TRY
    {
        ProbeForWrite(pHandle, sizeof(*pHandle), sizeof(HANDLE));
        *pHandle = NULL;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
        Ret = FALSE;
    }
    _SEH2_END;

    return Ret;
}

/**
 * @brief
 * Tells win32k the window finished laying out after a size change.
 */
BOOL
APIENTRY
NtUserLayoutCompleted(
    _In_ HWND hWnd)
{
    BOOL Ret;

    UserEnterExclusive();
    Ret = (UserGetWindowObject(hWnd) != NULL);
    UserLeave();

    return Ret;
}

/**
 * @brief
 * Lets an immersive window's thread observe keyboard input while it is not
 * in the foreground.
 */
BOOL
APIENTRY
NtUserEnableModernAppWindowKeyboardIntercept(
    _In_ HWND hWnd,
    _In_ BOOL Enable)
{
    UNICODE_STRING Capability = RTL_CONSTANT_STRING(L"inputForegroundObservation");
    BOOLEAN Allowed = FALSE;
    PPROCESSINFO ppi;
    PWND Window;
    BOOL Ret = FALSE;

    UserEnterExclusive();

    Window = UserGetWindowObject(hWnd);
    if (!Window)
        goto Leave;

    ppi = PsGetCurrentProcessWin32Process();
    if (!ppi || !Window->head.pti || Window->head.pti->ppi != ppi ||
        (ppi->ImmersiveType != IMMERSIVE_PROCESS_APP && ppi->ImmersiveType != IMMERSIVE_PROCESS_BROKER))
    {
        EngSetLastError(ERROR_ACCESS_DENIED);
        goto Leave;
    }

    if (!NT_SUCCESS(RtlCapabilityCheck(NULL, &Capability, &Allowed)) || !Allowed)
    {
        EngSetLastError(ERROR_INVALID_ACCESS);
        goto Leave;
    }

    Window->head.pti->KeyboardIntercept = (Enable != FALSE);
    Ret = TRUE;

Leave:
    UserLeave();
    return Ret;
}

/**
 * @brief
 * Gives the caller the last input message its thread took from the hardware
 * queue, with where it came from.
 */
BOOL
APIENTRY
NtUserGetLatestInputMessageData(
    _Inout_ PVOID pData)
{
    USER_INPUT_MESSAGE_DATA Data;
    PTHREADINFO pti;
    BOOL Ret = FALSE;

    if (!pData)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    _SEH2_TRY
    {
        ProbeForRead(pData, sizeof(Data), 1);
        RtlCopyMemory(&Data, pData, sizeof(Data));
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
        _SEH2_YIELD(return FALSE);
    }
    _SEH2_END;

    if (Data.cbSize != sizeof(Data))
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    RtlZeroMemory(&Data, sizeof(Data));

    UserEnterShared();
    pti = PsGetCurrentThreadWin32Thread();
    if (pti && pti->LatestInputDevice)
    {
        Data.cbSize = sizeof(Data);
        Data.hwnd = pti->LatestInputMessage.hwnd;
        Data.Message = pti->LatestInputMessage.message;
        Data.WParam = pti->LatestInputMessage.wParam;
        Data.LParam = pti->LatestInputMessage.lParam;
        Data.TickCount = pti->LatestInputMessage.time;
        Data.X = pti->LatestInputMessage.pt.x;
        Data.Y = pti->LatestInputMessage.pt.y;
        Data.DeviceType = pti->LatestInputDevice;
        Data.OriginId = pti->LatestInputOrigin;
    }
    UserLeave();

    _SEH2_TRY
    {
        ProbeForWrite(pData, sizeof(Data), 1);
        RtlCopyMemory(pData, &Data, sizeof(Data));
        Ret = TRUE;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
    }
    _SEH2_END;

    return Ret;
}

/**
 * @brief
 * Gets the id of the thread keyboard input goes to.
 */
DWORD
APIENTRY
NtUserGetKeyboardInputThreadId(VOID)
{
    DWORD ThreadId = 0;

    UserEnterShared();
    if (gptiForeground)
        ThreadId = HandleToUlong(PsGetThreadId(gptiForeground->pEThread));
    UserLeave();

    return ThreadId;
}

/* EOF */
