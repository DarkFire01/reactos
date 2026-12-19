/*
 * PROJECT:     ReactOS Win32k subsystem
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Terminal connection state of a session
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <win32k.h>
#include <ndk/lpctypes.h>
#include <reactos/subsys/win/winstamsg.h>
DBG_DEFAULT_CHANNEL(UserMisc);

VOID NTAPI DlConnectRemoteSession(VOID);
VOID NTAPI DlCloseRemoteSession(VOID);

/* DPRINT1 for what session bring-up needs to show in release builds too */
#define NDEBUG
#include <debug.h>

/* NtUserRemoteNotify codes the session manager forwards after a logon and a reconnect */
#define REMOTE_NOTIFY_LOGON_COMPLETE        11
#define REMOTE_NOTIFY_RECONNECT_COMPLETE    12

/* Longest display driver name NtUserRemoteConnect takes, in characters */
#define REMOTE_DRIVER_NAME_CHARS            9

/* A terminal channel csrss handed in, with the kernel handle win32k keeps for it */
typedef struct _USER_REMOTE_CHANNEL
{
    HANDLE UserHandle;
    HANDLE KernelHandle;
} USER_REMOTE_CHANNEL, *PUSER_REMOTE_CHANNEL;

typedef struct _USER_CONNECTION
{
    USHORT ProtocolType;
    USHORT LastProtocolType;
    BOOLEAN RemoteSession;
    BOOLEAN VirtualDisplay;
    BOOLEAN Disconnected;
    BOOLEAN ConnectCompleted;
    BOOLEAN SwitchInProgress;
    BOOLEAN ScreenUpdatesStopped;
    BOOLEAN ExitInProgress;
    BOOLEAN KeyboardLayoutSync;
    BOOLEAN MouseRelative;
    ULONG ClientProductId;
    ULONG ClientBuild;
    ULONG KeyboardType;
    ULONG KeyboardSubType;
    ULONG KeyboardFunctionKeys;
    ULONG TerminalFlags;
    ULONG64 TerminalLuid;
    ULONG64 AdapterLuid;
    ULONG CreateDisplayDevice;
    HANDLE VideoChannel;
    HANDLE BeepChannel;
    HANDLE ThinwireChannel;
    USER_REMOTE_CHANNEL Mouse;
    USER_REMOTE_CHANNEL Keyboard;
    PTHREADINFO ptiRequest;
    WCHAR WinStationName[33];
    WCHAR DisplayDriverName[REMOTE_DRIVER_NAME_CHARS + 1];
    WCHAR DisplayDeviceName[21];
    WCHAR ProtocolName[10];
    WCHAR AudioDriverName[11];
} USER_CONNECTION, *PUSER_CONNECTION;

/* Every session loads its own win32k, so this is the state of the calling session. Zeroed it is a connected console. */
static USER_CONNECTION gUserConnection;

/**
 * @brief Decides once, in the csrss of the session, whether it owns the physical display.
 *        Only the session SharedUserData names as console does, every other one starts
 *        disconnected on the built-in disconnect display.
 */
VOID
NTAPI
UserInitSessionConnection(VOID)
{
    ULONG SessionId = PsGetCurrentProcessSessionId();
    ULONG ConsoleId = SharedUserData->ActiveConsoleId;

    gUserConnection.RemoteSession = (SessionId != 0);

    /* Nothing publishes a console session yet, session 0 keeps the display then */
    if ((SessionId == ConsoleId) || ((ConsoleId == MAXULONG) && (SessionId == 0)))
    {
        gUserConnection.VirtualDisplay = FALSE;
        gUserConnection.ProtocolType = USER_PROTOCOL_CONSOLE;
        gUserConnection.Disconnected = FALSE;
        return;
    }

    gUserConnection.VirtualDisplay = TRUE;
    gUserConnection.ProtocolType = USER_PROTOCOL_DISCONNECTED;
    gUserConnection.Disconnected = TRUE;
    DPRINT1("win32k: session %lu is not the console (%lu), it starts disconnected\n", SessionId, ConsoleId);
}

USHORT
NTAPI
UserGetProtocolType(VOID)
{
    return gUserConnection.ProtocolType;
}

BOOL
NTAPI
UserIsConsoleConnection(VOID)
{
    return (gUserConnection.ProtocolType == USER_PROTOCOL_CONSOLE);
}

BOOL
NTAPI
UserIsRemoteConnection(VOID)
{
    return (gUserConnection.ProtocolType != USER_PROTOCOL_CONSOLE);
}

BOOL
NTAPI
UserIsDisconnectConnection(VOID)
{
    return (gUserConnection.ProtocolType == USER_PROTOCOL_DISCONNECTED);
}

BOOL
NTAPI
UserIsRemoteAndNotDisconnectConnection(VOID)
{
    return UserIsRemoteConnection() && !UserIsDisconnectConnection();
}

BOOL
NTAPI
UserIsSessionConnected(VOID)
{
    return !gUserConnection.Disconnected;
}

/** @brief Is this any session but session 0, the way Windows sets gbRemoteSession. */
BOOL
NTAPI
UserIsRemoteSession(VOID)
{
    return gUserConnection.RemoteSession;
}

/**
 * @brief The kernel handle of the terminal channel the raw input thread reads a remote mouse or
 *        keyboard from.
 *
 * @param[in] DeviceType RIM_TYPEMOUSE or RIM_TYPEKEYBOARD.
 *
 * @return NULL on the console and while no terminal is connected.
 */
HANDLE
NTAPI
UserGetRemoteInputChannel(
    _In_ UCHAR DeviceType)
{
    if (DeviceType == RIM_TYPEMOUSE)
        return gUserConnection.Mouse.KernelHandle;
    if (DeviceType == RIM_TYPEKEYBOARD)
        return gUserConnection.Keyboard.KernelHandle;

    return NULL;
}

/** @brief Only the csrss of the session may drive its terminal. */
static
BOOLEAN
UserpIsCallerCsrss(VOID)
{
    return (gpepCSRSS != NULL) && (PsGetCurrentProcess() == gpepCSRSS);
}

/**
 * @brief Takes a file handle of the calling csrss and opens a kernel handle to the same file,
 *        with the same access, which the session can use from any thread.
 */
static
NTSTATUS
UserpCaptureChannel(
    _In_opt_ HANDLE UserHandle,
    _Out_ PUSER_REMOTE_CHANNEL Channel)
{
    OBJECT_HANDLE_INFORMATION HandleInfo;
    PFILE_OBJECT FileObject;
    NTSTATUS Status;

    RtlZeroMemory(Channel, sizeof(*Channel));
    if (UserHandle == NULL)
        return STATUS_SUCCESS;

    Status = ObReferenceObjectByHandle(UserHandle,
                                       0,
                                       *IoFileObjectType,
                                       UserMode,
                                       (PVOID *)&FileObject,
                                       &HandleInfo);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = ObOpenObjectByPointer(FileObject,
                                   OBJ_KERNEL_HANDLE,
                                   NULL,
                                   HandleInfo.GrantedAccess,
                                   *IoFileObjectType,
                                   KernelMode,
                                   &Channel->KernelHandle);
    ObDereferenceObject(FileObject);
    if (!NT_SUCCESS(Status))
        return Status;

    Channel->UserHandle = UserHandle;
    return STATUS_SUCCESS;
}

static
VOID
UserpReleaseChannel(
    _Inout_ PUSER_REMOTE_CHANNEL Channel)
{
    if (Channel->KernelHandle != NULL)
        ObCloseHandle(Channel->KernelHandle, KernelMode);

    RtlZeroMemory(Channel, sizeof(*Channel));
}

/** @brief Drops what a connect left behind, as CleanupRemoteHandles does. */
static
VOID
UserpCleanupRemoteHandles(VOID)
{
    UserpReleaseChannel(&gUserConnection.Mouse);
    UserpReleaseChannel(&gUserConnection.Keyboard);
    gUserConnection.VideoChannel = NULL;
    gUserConnection.BeepChannel = NULL;
    gUserConnection.ThinwireChannel = NULL;
}

/**
 * @brief Copies a counted name out of the connect block. The block came from user mode, so the
 *        name is cut at its NUL or the end of the field, whichever comes first.
 */
static
VOID
UserpCopyConnectName(
    _Out_writes_z_(cchDest) PWCHAR Dest,
    _In_ SIZE_T cchDest,
    _In_reads_(cchSource) const WCHAR *Source,
    _In_ SIZE_T cchSource)
{
    SIZE_T i;

    for (i = 0; (i < cchSource) && (i + 1 < cchDest) && (Source[i] != UNICODE_NULL); i++)
        Dest[i] = Source[i];

    Dest[i] = UNICODE_NULL;
}

/** @brief Stores the terminal of a connect or reconnect, the fields xxxRemoteConnect keeps. */
static
VOID
UserpStoreConnectBlock(
    _In_ PWIN32_REMOTE_CONNECT Connect)
{
    PWCHAR Hash;

    gUserConnection.ClientProductId = Connect->ClientProductId;
    gUserConnection.ClientBuild = Connect->ClientBuild;
    gUserConnection.VideoChannel = Connect->VideoChannel;
    gUserConnection.BeepChannel = Connect->BeepChannel;
    gUserConnection.ThinwireChannel = Connect->ThinwireChannel;
    gUserConnection.KeyboardType = Connect->KeyboardType;
    gUserConnection.KeyboardSubType = Connect->KeyboardSubType;
    gUserConnection.KeyboardFunctionKeys = Connect->KeyboardFunctionKey;
    gUserConnection.KeyboardLayoutSync = (Connect->KeyboardLayoutSync != 0);
    gUserConnection.MouseRelative = (Connect->MouseRelative != 0);
    gUserConnection.AdapterLuid = Connect->AdapterLuid;
    gUserConnection.CreateDisplayDevice = Connect->CreateDisplayDevice;

    UserpCopyConnectName(gUserConnection.DisplayDeviceName,
                         RTL_NUMBER_OF(gUserConnection.DisplayDeviceName),
                         Connect->DisplayDeviceName,
                         RTL_NUMBER_OF(Connect->DisplayDeviceName));
    UserpCopyConnectName(gUserConnection.ProtocolName,
                         RTL_NUMBER_OF(gUserConnection.ProtocolName),
                         Connect->ProtocolName,
                         RTL_NUMBER_OF(Connect->ProtocolName));
    UserpCopyConnectName(gUserConnection.AudioDriverName,
                         RTL_NUMBER_OF(gUserConnection.AudioDriverName),
                         Connect->AudioDriverName,
                         RTL_NUMBER_OF(Connect->AudioDriverName));

    /* The name ends at the first '#', what follows only tells connections apart */
    UserpCopyConnectName(gUserConnection.WinStationName,
                         RTL_NUMBER_OF(gUserConnection.WinStationName),
                         Connect->WinStationName,
                         RTL_NUMBER_OF(Connect->WinStationName));
    Hash = wcschr(gUserConnection.WinStationName, L'#');
    if (Hash != NULL)
        *Hash = UNICODE_NULL;

    gUserConnection.TerminalFlags = Connect->DesktopFlags;
    if (Connect->DesktopFlags != 0)
        gUserConnection.TerminalLuid = Connect->TerminalLuid;
}

/**
 * @brief Attaches the session to the terminal in the connect block. A disconnected or remote
 *        protocol only records the terminal: no remote display driver exists yet. The console
 *        connects only the session that already drives the physical display.
 */
static
NTSTATUS
UserpRemoteConnect(
    _In_ PWIN32_REMOTE_CONNECT Connect,
    _In_z_ PCWSTR DisplayDriverName)
{
    USER_REMOTE_CHANNEL Mouse, Keyboard;
    USHORT ProtocolType = Connect->ProtocolType;
    NTSTATUS Status;

    if (Connect->ConsoleShadow != 0)
    {
        DPRINT1("win32k: console shadow is not supported\n");
        return STATUS_NOT_SUPPORTED;
    }

    if (gUserConnection.SwitchInProgress)
        return STATUS_UNSUCCESSFUL;

    /* Moving the physical display between sessions is a console switch, which needs more than this */
    if ((ProtocolType == USER_PROTOCOL_CONSOLE) == gUserConnection.VirtualDisplay)
    {
        DPRINT1("win32k: session %lu cannot take protocol 0x%x without a console switch\n",
                PsGetCurrentProcessSessionId(), ProtocolType);
        return STATUS_NOT_SUPPORTED;
    }

    gUserConnection.SwitchInProgress = TRUE;

    Status = UserpCaptureChannel(Connect->MouseChannel, &Mouse);
    if (!NT_SUCCESS(Status))
        goto Done;

    Status = UserpCaptureChannel(Connect->KeyboardChannel, &Keyboard);
    if (!NT_SUCCESS(Status))
    {
        UserpReleaseChannel(&Mouse);
        goto Done;
    }

    UserpReleaseChannel(&gUserConnection.Mouse);
    UserpReleaseChannel(&gUserConnection.Keyboard);
    gUserConnection.Mouse = Mouse;
    gUserConnection.Keyboard = Keyboard;

    gUserConnection.ProtocolType = ProtocolType;
    UserpStoreConnectBlock(Connect);
    RtlStringCbCopyW(gUserConnection.DisplayDriverName,
                     sizeof(gUserConnection.DisplayDriverName),
                     DisplayDriverName);
    gUserConnection.Disconnected = FALSE;
    gUserConnection.ConnectCompleted = TRUE;
    if (gUserConnection.CreateDisplayDevice)
        DlConnectRemoteSession();
    UserRemoteInputChanged();

    DPRINT1("win32k: session %lu connected, protocol 0x%x, driver '%S', winstation '%S'\n",
            PsGetCurrentProcessSessionId(), ProtocolType, gUserConnection.DisplayDriverName,
            gUserConnection.WinStationName);

Done:
    gUserConnection.SwitchInProgress = FALSE;
    return Status;
}

/**
 * @brief Captures the connect block csrss passes in, WIN32_REMOTE_CONNECT_SIZE bytes on x64.
 */
static
NTSTATUS
UserpCaptureConnectBlock(
    _In_ PWIN32_REMOTE_CONNECT UserConnect,
    _Out_ PWIN32_REMOTE_CONNECT Connect)
{
    NTSTATUS Status = STATUS_SUCCESS;

    _SEH2_TRY
    {
        ProbeForRead(UserConnect, sizeof(*Connect), 1);
        RtlCopyMemory(Connect, UserConnect, sizeof(*Connect));
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    return Status;
}

/**
 * @brief Connects the session to a terminal. Called by csrss for the first connect of a session.
 *
 * @param[in] ConnectData The connect block, WIN32_REMOTE_CONNECT_SIZE bytes.
 * @param[in] NameLength Characters in DisplayDriverName, at most 9 are taken.
 * @param[in] DisplayDriverName The display driver of the terminal.
 *
 * @return STATUS_ACCESS_DENIED when the caller is not the csrss of the session.
 */
NTSTATUS
APIENTRY
NtUserRemoteConnect(
    _In_ struct _WIN32_REMOTE_CONNECT *ConnectData,
    _In_ ULONG NameLength,
    _In_reads_(NameLength) PCWSTR DisplayDriverName)
{
    WIN32_REMOTE_CONNECT Connect;
    WCHAR DriverName[REMOTE_DRIVER_NAME_CHARS + 1];
    ULONG cchName = min(NameLength, REMOTE_DRIVER_NAME_CHARS);
    ULONG i;
    NTSTATUS Status;

    UserEnterExclusive();

    if (!UserpIsCallerCsrss())
    {
        Status = STATUS_ACCESS_DENIED;
        goto Leave;
    }

    Status = UserpCaptureConnectBlock(ConnectData, &Connect);
    if (!NT_SUCCESS(Status))
        goto Leave;

    RtlZeroMemory(DriverName, sizeof(DriverName));
    _SEH2_TRY
    {
        ProbeForRead(DisplayDriverName, cchName * sizeof(WCHAR), sizeof(WCHAR));
        for (i = 0; i < cchName; i++)
        {
            DriverName[i] = DisplayDriverName[i];
            if (DriverName[i] == UNICODE_NULL)
                break;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    if (!NT_SUCCESS(Status))
        goto Leave;

    gUserConnection.ptiRequest = PsGetCurrentThreadWin32Thread();
    Status = UserpRemoteConnect(&Connect, DriverName);
    if (!NT_SUCCESS(Status))
        gUserConnection.ptiRequest = NULL;

Leave:
    UserLeave();
    return Status;
}

/**
 * @brief Connects a session again after it was disconnected.
 *
 * @param[in] ConnectData The connect block, WIN32_REMOTE_CONNECT_SIZE bytes.
 */
NTSTATUS
APIENTRY
NtUserRemoteReconnect(
    _In_ struct _WIN32_REMOTE_CONNECT *ConnectData)
{
    WIN32_REMOTE_CONNECT Connect;
    NTSTATUS Status;

    UserEnterExclusive();

    if (!UserpIsCallerCsrss())
    {
        Status = STATUS_ACCESS_DENIED;
        goto Leave;
    }

    Status = UserpCaptureConnectBlock(ConnectData, &Connect);
    if (!NT_SUCCESS(Status))
        goto Leave;

    /* The display driver stays the one of the first connect */
    Status = UserpRemoteConnect(&Connect, gUserConnection.DisplayDriverName);

Leave:
    UserLeave();
    return Status;
}

/**
 * @brief Detaches the session from its terminal, it goes on running on the disconnect display.
 *        The console keeps the physical display, giving it up is a console switch.
 */
NTSTATUS
APIENTRY
NtUserRemoteDisconnect(VOID)
{
    NTSTATUS Status = STATUS_SUCCESS;

    UserEnterExclusive();

    if (!UserpIsCallerCsrss())
    {
        Status = STATUS_ACCESS_DENIED;
        goto Leave;
    }

    if (gUserConnection.Disconnected)
        goto Leave;

    if (gUserConnection.SwitchInProgress)
    {
        Status = STATUS_UNSUCCESSFUL;
        goto Leave;
    }

    if (!gUserConnection.VirtualDisplay)
    {
        DPRINT1("win32k: disconnecting the console session is not supported\n");
        Status = STATUS_NOT_SUPPORTED;
        goto Leave;
    }

    gUserConnection.SwitchInProgress = TRUE;
    gUserConnection.WinStationName[0] = UNICODE_NULL;
    gUserConnection.ScreenUpdatesStopped = TRUE;
    gUserConnection.LastProtocolType = gUserConnection.ProtocolType;
    gUserConnection.ProtocolType = USER_PROTOCOL_DISCONNECTED;
    gUserConnection.Disconnected = TRUE;
    UserpCleanupRemoteHandles();
    UserRemoteInputChanged();
    gUserConnection.SwitchInProgress = FALSE;

    DPRINT1("win32k: session %lu disconnected from protocol 0x%x\n",
            PsGetCurrentProcessSessionId(), gUserConnection.LastProtocolType);

Leave:
    UserLeave();
    return Status;
}

/**
 * @brief Session manager events csrss passes on. A completed logon or reconnect marks the
 *        connect complete, everything else is taken and ignored.
 *
 * @param[in] Notification The event code.
 */
NTSTATUS
APIENTRY
NtUserRemoteNotify(
    _In_ PULONG Notification)
{
    ULONG Code = 0;
    NTSTATUS Status = STATUS_SUCCESS;

    UserEnterExclusive();

    if (!UserpIsCallerCsrss())
    {
        Status = STATUS_ACCESS_DENIED;
        goto Leave;
    }

    _SEH2_TRY
    {
        ProbeForRead(Notification, sizeof(*Notification), sizeof(UCHAR));
        Code = *Notification;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    if (!NT_SUCCESS(Status))
        goto Leave;

    if ((Code == REMOTE_NOTIFY_LOGON_COMPLETE) || (Code == REMOTE_NOTIFY_RECONNECT_COMPLETE))
        gUserConnection.ConnectCompleted = TRUE;

Leave:
    UserLeave();
    return Status;
}

/**
 * @brief Where the session stands, what user32 checks before it loads its drawing resources.
 *
 * @return USER_CONNECT_STATE_LOCAL for session 0, USER_CONNECT_STATE_NO_VIDEO before the
 *         display is up, USER_CONNECT_STATE_EXITING while the session shuts down, then
 *         USER_CONNECT_STATE_CONNECTED or USER_CONNECT_STATE_DISCONNECTED.
 */
ULONG
APIENTRY
NtUserRemoteConnectState(VOID)
{
    ULONG State;

    UserEnterShared();

    if (!gUserConnection.RemoteSession)
        State = USER_CONNECT_STATE_LOCAL;
    else if (!gbVideoInitialized)
        State = USER_CONNECT_STATE_NO_VIDEO;
    else if (gUserConnection.ExitInProgress)
        State = USER_CONNECT_STATE_EXITING;
    else if (!gUserConnection.Disconnected)
        State = USER_CONNECT_STATE_CONNECTED;
    else
        State = USER_CONNECT_STATE_DISCONNECTED;

    UserLeave();
    return State;
}

/**
 * @brief Repaints part of the desktop the terminal lost, unless updates are stopped.
 */
NTSTATUS
APIENTRY
NtUserRemoteRedrawRectangle(
    _In_ LONG Left,
    _In_ LONG Top,
    _In_ LONG Right,
    _In_ LONG Bottom)
{
    USER_REFERENCE_ENTRY Ref;
    PTHREADINFO pti;
    PWND pwndDesktop;
    RECTL Rect;
    NTSTATUS Status = STATUS_SUCCESS;

    UserEnterExclusive();

    if (!UserpIsCallerCsrss())
    {
        Status = STATUS_ACCESS_DENIED;
        goto Leave;
    }

    if (gUserConnection.ScreenUpdatesStopped)
        goto Leave;

    pti = PsGetCurrentThreadWin32Thread();
    if ((pti == NULL) || (pti->rpdesk == NULL) || (pti->rpdesk->pDeskInfo == NULL))
        goto Leave;

    pwndDesktop = pti->rpdesk->pDeskInfo->spwnd;
    if (pwndDesktop == NULL)
        goto Leave;

    Rect.left = Left;
    Rect.top = Top;
    Rect.right = Right;
    Rect.bottom = Bottom;

    UserRefObjectCo(pwndDesktop, &Ref);
    co_UserRedrawWindow(pwndDesktop, &Rect, NULL,
                        RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_ERASENOW);
    UserDerefObjectCo(pwndDesktop);

Leave:
    UserLeave();
    return Status;
}

/**
 * @brief Lets the terminal see the desktop again after NtUserRemoteStopScreenUpdates.
 */
NTSTATUS
APIENTRY
NtUserRemoteRedrawScreen(VOID)
{
    NTSTATUS Status = STATUS_SUCCESS;

    UserEnterExclusive();

    if (!UserpIsCallerCsrss())
        Status = STATUS_ACCESS_DENIED;
    else if (!gUserConnection.ScreenUpdatesStopped && gUserConnection.Disconnected)
        Status = STATUS_UNSUCCESSFUL;
    else
        gUserConnection.ScreenUpdatesStopped = FALSE;

    UserLeave();
    return Status;
}

/**
 * @brief Stops drawing for the terminal, before a disconnect or a shadow.
 */
NTSTATUS
APIENTRY
NtUserRemoteStopScreenUpdates(VOID)
{
    NTSTATUS Status = STATUS_SUCCESS;

    UserEnterExclusive();

    if (!UserpIsCallerCsrss())
        Status = STATUS_ACCESS_DENIED;
    else if (gUserConnection.SwitchInProgress)
        Status = STATUS_UNSUCCESSFUL;
    else
        gUserConnection.ScreenUpdatesStopped = TRUE;

    UserLeave();
    return Status;
}

/**
 * @brief Passes a display IOCTL from the terminal to its display driver.
 *
 * @param[in] Flags Bit 0 asks for a full redraw once the driver took it.
 * @param[in] Buffer The IOCTL data.
 * @param[in] BufferSize Bytes in Buffer.
 *
 * @return STATUS_CTX_BAD_VIDEO_MODE while no remote display driver takes it.
 */
NTSTATUS
APIENTRY
NtUserCtxDisplayIOCtl(
    _In_ ULONG Flags,
    _In_reads_bytes_(BufferSize) PVOID Buffer,
    _In_ ULONG BufferSize)
{
    PVOID Captured = NULL;
    NTSTATUS Status = STATUS_SUCCESS;

    UNREFERENCED_PARAMETER(Flags);

    UserEnterExclusive();

    if (!UserpIsCallerCsrss())
    {
        Status = STATUS_ACCESS_DENIED;
        goto Leave;
    }

    if (BufferSize != 0)
    {
        Captured = ExAllocatePoolWithTag(PagedPool, BufferSize, USERTAG_SYSTEM);
        if (Captured == NULL)
        {
            Status = STATUS_NO_MEMORY;
            goto Leave;
        }

        _SEH2_TRY
        {
            ProbeForRead(Buffer, BufferSize, 1);
            RtlCopyMemory(Captured, Buffer, BufferSize);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
        if (!NT_SUCCESS(Status))
            goto Leave;
    }

    /* The disconnect display and the physical one have no terminal to hand it to */
    Status = STATUS_CTX_BAD_VIDEO_MODE;

Leave:
    if (Captured != NULL)
        ExFreePoolWithTag(Captured, USERTAG_SYSTEM);
    UserLeave();
    return Status;
}

/**
 * @brief Tells the raw input thread of the session to exit, csrss waits for it when the session ends.
 *
 * @return STATUS_UNSUCCESSFUL when the caller is not csrss or there is no raw input thread.
 */
NTSTATUS
APIENTRY
NtUserWakeRITForShutdown(VOID)
{
    NTSTATUS Status;

    UserEnterExclusive();

    if (!UserpIsCallerCsrss())
    {
        Status = STATUS_UNSUCCESSFUL;
    }
    else
    {
        /* The session is on its way out once csrss stops its input */
        gUserConnection.ExitInProgress = TRUE;
        Status = UserWakeRITForShutdown();
    }

    UserLeave();
    return Status;
}

/** @brief Releases what the terminal left, when the session goes away. */
VOID
NTAPI
UserCleanupSessionConnection(VOID)
{
    DlCloseRemoteSession();
    UserpCleanupRemoteHandles();
    gUserConnection.ptiRequest = NULL;
    gUserConnection.Disconnected = TRUE;
}
