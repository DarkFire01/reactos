/*
 * COPYRIGHT:        See COPYING in the top level directory
 * PROJECT:          ReactOS Win32k subsystem
 * PURPOSE:          Console support functions for console hosts and CONSRV
 * FILE:             win32ss/user/ntuser/console.c
 * PROGRAMMER:       Hermes Belusca-Maito (hermes.belusca@sfr.fr)
 */

#include <win32k.h>
DBG_DEFAULT_CHANNEL(UserMisc);

/* Request of ConsoleCtrlReserved3: system keys the host window wants delivered */
typedef struct _CONSOLE_RESERVE_KEYS
{
    HWND hwnd;
    ULONG ReserveKeys;
} CONSOLE_RESERVE_KEYS, *PCONSOLE_RESERVE_KEYS;

/* Request of ConsoleCtrlReserved2, a full screen switch nobody supports anymore */
typedef struct _CONSOLE_FULLSCREEN_REQUEST
{
    BOOL Fullscreen;
    HWND hwnd;
    PVOID Mode;
} CONSOLE_FULLSCREEN_REQUEST;

/* Local copy of a Windows class request */
typedef union _CONSOLE_CONTROL_INFO
{
    CONSOLE_PROCESS_INFO ProcessInfo;
    CONSOLE_CARET_INFO CaretInfo;
    CONSOLE_RESERVE_KEYS ReserveKeys;
    CONSOLESETFOREGROUND Foreground;
    CONSOLEWINDOWOWNER WindowOwner;
    CONSOLE_FULLSCREEN_REQUEST Fullscreen;
} CONSOLE_CONTROL_INFO;

/* WINDOWS CLASSES ************************************************************/

/**
 * @brief A console host connected a client: end its start up feedback and
 * let the host bring its window to the foreground when the client may.
 */
static
NTSTATUS
UserNotifyConsoleApplication(
    _In_ PCONSOLE_PROCESS_INFO Info)
{
    PPROCESSINFO ppiClient;
    PPROCESSINFO ppiHost;
    PEPROCESS Process;
    NTSTATUS Status;

    /* Refused until the raw input thread runs */
    if (ptiRawInput == NULL)
        return STATUS_ACCESS_DENIED;

    Status = PsLookupProcessByProcessId(UlongToHandle(Info->dwProcessID), &Process);
    if (!NT_SUCCESS(Status))
        return Status;

    if (PsGetProcessSessionId(Process) != PsGetCurrentProcessSessionId())
    {
        ObDereferenceObject(Process);
        return STATUS_UNSUCCESSFUL;
    }

    /*
     * A client without its own Win32 process has no start up state yet.
     * One is never allocated from here since that would skip its
     * initialization when the client turns into a GUI process.
     */
    ppiClient = PsGetProcessWin32Process(Process);
    if ((ppiClient != NULL) && !(ppiClient->W32PF_flags & W32PF_WOW))
    {
        ppiClient->W32PF_flags &= ~W32PF_STARTGLASS;
        ppiClient->W32PF_flags |= W32PF_CONSOLEAPPLICATION;

        /* WaitForInputIdle has nothing to wait for on a console client */
        if (ppiClient->InputIdleEvent != NULL)
            KeSetEvent(ppiClient->InputIdleEvent, IO_NO_INCREMENT, FALSE);
    }

    if (Info->dwFlags & CPI_NEWPROCESSWINDOW)
    {
        ppiHost = PsGetCurrentProcessWin32Process();

        /* Every new process starts allowed, so a client with no Win32 process still is */
        if ((ppiHost != NULL) && ((ppiClient == NULL) || CanForceFG(ppiClient)))
            ppiHost->W32PF_flags |= W32PF_ALLOWFOREGROUNDACTIVATE;
    }

    ObDereferenceObject(Process);
    return STATUS_SUCCESS;
}

/**
 * @brief Records the caret of a console window and tells accessibility clients it moved.
 */
static
VOID
UserSetConsoleCaretInfo(
    _In_ PCONSOLE_CARET_INFO Info)
{
    USER_REFERENCE_ENTRY Ref;
    PWND Window;

    Window = ValidateHwndNoErr(Info->hwnd);
    if ((Window == NULL) || (Window->head.rpdesk == NULL))
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return;
    }

    Window->head.rpdesk->ConsoleCaret = *Info;

    UserRefObjectCo(Window, &Ref);
    IntNotifyWinEvent(EVENT_OBJECT_LOCATIONCHANGE, Window, OBJID_CARET, CHILDID_SELF, WEF_SETBYWNDPTI);
    UserDerefObjectCo(Window);
}

static
NTSTATUS
UserSetConsoleReserveKeys(
    _In_ PCONSOLE_RESERVE_KEYS Info)
{
    PWND Window;

    Window = ValidateHwndNoErr(Info->hwnd);
    if (Window == NULL)
        return STATUS_INVALID_PARAMETER;

    Window->head.pti->ConsoleReserveKeys = Info->ReserveKeys;
    return STATUS_SUCCESS;
}

/**
 * @brief The window of a console host gained or lost the focus: move its
 * client between the foreground and background priority.
 */
static
NTSTATUS
UserSetConsoleForeground(
    _In_ PCONSOLESETFOREGROUND Info)
{
    PPROCESSINFO ppiClient;
    PEPROCESS Process;
    NTSTATUS Status;

    Status = ObReferenceObjectByHandle(Info->hProcess,
                                       PROCESS_SET_INFORMATION,
                                       *PsProcessType,
                                       UserMode,
                                       (PVOID*)&Process,
                                       NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    if (PsGetProcessSessionId(Process) != PsGetCurrentProcessSessionId())
    {
        ObDereferenceObject(Process);
        return STATUS_INVALID_PARAMETER;
    }

    PsSetProcessPriorityByClass(Process,
                                Info->bForeground ? PsProcessPriorityForeground :
                                                    PsProcessPriorityBackground);

    /* The priority applies to any client, the Win32 state only to one that has it */
    ppiClient = PsGetProcessWin32Process(Process);
    if ((ppiClient == NULL) || (ppiClient->peProcess == NULL))
    {
        Status = STATUS_INVALID_HANDLE;
    }
    else if (Info->bForeground)
    {
        ppiClient->W32PF_flags |= W32PF_CONSOLEFOREGROUND;
    }
    else
    {
        ppiClient->W32PF_flags &= ~W32PF_CONSOLEFOREGROUND;
    }

    ObDereferenceObject(Process);
    return Status;
}

/**
 * @brief Makes a console window report one of its clients as its owner,
 * which is what GetWindowThreadProcessId then returns for it.
 */
static
NTSTATUS
UserSetConsoleWindowOwner(
    _In_ PCONSOLEWINDOWOWNER Info)
{
    PEPROCESS Process;
    PETHREAD Thread;
    NTSTATUS Status;
    PWND Window;

    Window = ValidateHwndNoErr(Info->hwnd);
    if ((Window == NULL) || (Window->state2 & WNDS2_INDESTROY))
        return STATUS_ACCESS_DENIED;

    /* Only the process the window belongs to picks who it reports */
    if (Window->head.pti->ppi != PsGetCurrentProcessWin32Process())
        return STATUS_ACCESS_DENIED;

    Status = PsLookupProcessByProcessId(UlongToHandle(Info->ProcessId), &Process);
    if (!NT_SUCCESS(Status))
        return STATUS_ACCESS_DENIED;

    Status = PsLookupThreadByThreadId(UlongToHandle(Info->ThreadId), &Thread);
    if (!NT_SUCCESS(Status))
    {
        ObDereferenceObject(Process);
        return STATUS_ACCESS_DENIED;
    }

    Status = STATUS_ACCESS_DENIED;
    if (PsGetThreadProcess(Thread) == Process)
    {
        Window->ConsoleOwnerThreadId = Info->ThreadId;
        Window->ConsoleOwnerProcessId = Info->ProcessId;
        Window->ExStyle2 |= WS_EX2_CONSOLEWINDOW;
        Status = STATUS_SUCCESS;
    }

    ObDereferenceObject(Thread);
    ObDereferenceObject(Process);
    return Status;
}

static
NTSTATUS
UserConsoleHostControl(
    _In_ CONSOLECONTROL ConsoleCtrl,
    _Inout_ CONSOLE_CONTROL_INFO *Info,
    _In_ ULONG InfoLength)
{
    switch (ConsoleCtrl)
    {
        case ConsoleNotifyConsoleApplication:
            if (InfoLength != sizeof(Info->ProcessInfo))
                return STATUS_INVALID_PARAMETER;
            return UserNotifyConsoleApplication(&Info->ProcessInfo);

        case ConsoleCtrlReserved2:
            if (InfoLength != sizeof(Info->Fullscreen))
                return STATUS_INVALID_PARAMETER;
            return STATUS_NOT_SUPPORTED;

        case ConsoleSetCaretInfo:
            if (InfoLength != sizeof(Info->CaretInfo))
                return STATUS_INVALID_PARAMETER;
            UserSetConsoleCaretInfo(&Info->CaretInfo);
            return STATUS_SUCCESS;

        case ConsoleCtrlReserved3:
            if (InfoLength != sizeof(Info->ReserveKeys))
                return STATUS_INVALID_PARAMETER;
            return UserSetConsoleReserveKeys(&Info->ReserveKeys);

        case ConsoleSetForeground:
            if (InfoLength != sizeof(Info->Foreground))
                return STATUS_INVALID_PARAMETER;
            return UserSetConsoleForeground(&Info->Foreground);

        case ConsoleSetWindowOwner:
            if (InfoLength != sizeof(Info->WindowOwner))
                return STATUS_INVALID_PARAMETER;
            return UserSetConsoleWindowOwner(&Info->WindowOwner);

        case ConsoleCtrlReserved1:
            return STATUS_INVALID_PARAMETER;

        default:
            return STATUS_INVALID_INFO_CLASS;
    }
}

/* CONSOLE SERVER CLASSES *****************************************************/

static
NTSTATUS
UserConsoleServerControl(
    _In_ CONSOLECONTROL ConsoleCtrl,
    _Inout_updates_bytes_(ConsoleCtrlInfoLength) PVOID ConsoleCtrlInfo,
    _In_ ULONG ConsoleCtrlInfoLength)
{
    NTSTATUS Status = STATUS_SUCCESS;

    /* Allow only the Console Server to perform this operation (via CSRSS) */
    if (PsGetCurrentProcess() != gpepCSRSS)
        return STATUS_ACCESS_DENIED;

    UserEnterExclusive();

    switch (ConsoleCtrl)
    {
        case ConsoleCtrlDesktopConsoleThread:
        {
            DESKTOP_CONSOLE_THREAD DesktopConsoleThreadInfo;
            PDESKTOP Desktop = NULL;
            ULONG_PTR OldThreadId;

            if (ConsoleCtrlInfoLength != sizeof(DesktopConsoleThreadInfo))
            {
                Status = STATUS_INFO_LENGTH_MISMATCH;
                break;
            }

            _SEH2_TRY
            {
                ProbeForWrite(ConsoleCtrlInfo, ConsoleCtrlInfoLength, sizeof(USHORT));
                DesktopConsoleThreadInfo = *(PDESKTOP_CONSOLE_THREAD)ConsoleCtrlInfo;
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                Status = _SEH2_GetExceptionCode();
                _SEH2_YIELD(break);
            }
            _SEH2_END;

            /* Reference the desktop */
            Status = ObReferenceObjectByHandle(DesktopConsoleThreadInfo.DesktopHandle,
                                               0,
                                               ExDesktopObjectType,
                                               UserMode,
                                               (PVOID*)&Desktop,
                                               NULL);
            if (!NT_SUCCESS(Status)) break;

            /* Save the old thread ID, it is always returned to the caller */
            OldThreadId = Desktop->dwConsoleThreadId;

            /* Set the new console input thread ID for this desktop if required */
            if (DesktopConsoleThreadInfo.ThreadId != (ULONG_PTR)INVALID_HANDLE_VALUE)
            {
                Desktop->dwConsoleThreadId = DesktopConsoleThreadInfo.ThreadId;
            }

            /* Always return the old thread ID */
            DesktopConsoleThreadInfo.ThreadId = OldThreadId;

            /* Dereference the desktop */
            ObDereferenceObject(Desktop);

            /* Return the information back to the caller */
            _SEH2_TRY
            {
                *(PDESKTOP_CONSOLE_THREAD)ConsoleCtrlInfo = DesktopConsoleThreadInfo;
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                Status = _SEH2_GetExceptionCode();
            }
            _SEH2_END;

            break;
        }

        case GuiConsoleWndClassAtom:
        {
            if (ConsoleCtrlInfoLength != sizeof(ATOM))
            {
                Status = STATUS_INFO_LENGTH_MISMATCH;
                break;
            }

            _SEH2_TRY
            {
                ProbeForRead(ConsoleCtrlInfo, ConsoleCtrlInfoLength, sizeof(USHORT));
                gaGuiConsoleWndClass = *(ATOM*)ConsoleCtrlInfo;
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                Status = _SEH2_GetExceptionCode();
            }
            _SEH2_END;

            break;
        }

        case ConsoleMakePalettePublic:
        {
            HPALETTE hPalette;

            if (ConsoleCtrlInfoLength != sizeof(hPalette))
            {
                Status = STATUS_INFO_LENGTH_MISMATCH;
                break;
            }

            _SEH2_TRY
            {
                ProbeForRead(ConsoleCtrlInfo, ConsoleCtrlInfoLength, sizeof(USHORT));
                hPalette = *(HPALETTE*)ConsoleCtrlInfo;
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                Status = _SEH2_GetExceptionCode();
                _SEH2_YIELD(break);
            }
            _SEH2_END;

            /* Make the palette handle public */
            GreSetObjectOwnerEx(hPalette,
                                GDI_OBJ_HMGR_PUBLIC,
                                GDIOBJFLAG_IGNOREPID);
            break;
        }

        case ConsoleAcquireDisplayOwnership:
        {
            ERR("NtUserConsoleControl - ConsoleAcquireDisplayOwnership is UNIMPLEMENTED\n");
            Status = STATUS_NOT_IMPLEMENTED;
            break;
        }

        default:
            ERR("Calling invalid control %d in NtUserConsoleControl\n", ConsoleCtrl);
            Status = STATUS_INVALID_INFO_CLASS;
            break;
    }

    UserLeave();

    return Status;
}

/* SYSTEM CALL ****************************************************************/

NTSTATUS
APIENTRY
NtUserConsoleControl(
    _In_ CONSOLECONTROL ConsoleCtrl,
    _Inout_updates_bytes_(ConsoleCtrlInfoLength) PVOID ConsoleCtrlInfo,
    _In_ ULONG ConsoleCtrlInfoLength)
{
    CONSOLE_CONTROL_INFO Info;
    NTSTATUS Status;

    if ((ULONG)ConsoleCtrl >= ConsoleCtrlPrivateBase)
        return UserConsoleServerControl(ConsoleCtrl, ConsoleCtrlInfo, ConsoleCtrlInfoLength);

    RtlZeroMemory(&Info, sizeof(Info));

    UserEnterExclusive();

    /* ConsoleEndTask never reaches win32k, user32 sends it to the user server */
    if ((ULONG)ConsoleCtrl > ConsoleSetWindowOwner)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        Status = STATUS_UNSUCCESSFUL;
        goto Quit;
    }

    if ((ConsoleCtrlInfoLength > sizeof(Info)) ||
        (ConsoleCtrlInfo == NULL) ||
        (ConsoleCtrlInfoLength == 0))
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Quit;
    }

    _SEH2_TRY
    {
        ProbeForRead(ConsoleCtrlInfo, ConsoleCtrlInfoLength, sizeof(USHORT));
        RtlCopyMemory(&Info, ConsoleCtrlInfo, ConsoleCtrlInfoLength);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
        _SEH2_YIELD(goto Quit);
    }
    _SEH2_END;

    Status = UserConsoleHostControl(ConsoleCtrl, &Info, ConsoleCtrlInfoLength);

    /* The request goes back even when it failed */
    _SEH2_TRY
    {
        ProbeForWrite(ConsoleCtrlInfo, ConsoleCtrlInfoLength, sizeof(USHORT));
        RtlCopyMemory(ConsoleCtrlInfo, &Info, ConsoleCtrlInfoLength);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

Quit:
    UserLeave();
    return Status;
}

/* EOF */
