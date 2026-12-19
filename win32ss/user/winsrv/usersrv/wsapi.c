/*
 * PROJECT:     ReactOS User API Server DLL
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Commands the Local Session Manager sends to the Windows subsystem of a session
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *******************************************************************/

#include "usersrv.h"

#include <swdevice.h>

#define NDEBUG
#include <debug.h>

/* The session the named objects of every session hang off */
#define USER_SERVICE_SESSION_ID         0

typedef NTSTATUS (NTAPI *PUSER_WS_HANDLER)(_Inout_ PCSR_WS_MESSAGE Message);

BOOL WINAPI CtxInitUser32(VOID);

/* GLOBALS ********************************************************************/

HANDLE ghRitExitedEvent;

static ULONG UserWsSessionId;
static HANDLE UserWsApiPort;
static LONG UserWsRequestThreads;
static BOOLEAN UserWsInitialConnected;
static CSR_WS_MESSAGE UserWsMessage;

/* What the terminal of the session handed in with its connect */
static WCHAR UserWsStationName[32];
static HANDLE UserWsVideoChannel;
static HANDLE UserWsCommandChannel;
static HANDLE UserWsBeepChannel;
static HANDLE UserWsThinwireChannel;
static HANDLE UserWsCommandChannelCopy;
static HANDLE UserWsVideoChannelCopy;
static USHORT UserWsHRes;
static USHORT UserWsVRes;
static USHORT UserWsColorDepth;

/* FUNCTIONS ******************************************************************/

/**
 * @brief
 * Copies a counted string into a buffer of a given size, stopping at a NUL
 * and always leaving the result terminated.
 */
static
VOID
UserWsCopyName(
    _Out_writes_(DestinationChars) PWCHAR Destination,
    _In_ SIZE_T DestinationChars,
    _In_reads_(SourceChars) PCWCH Source,
    _In_ SIZE_T SourceChars)
{
    SIZE_T Index;

    if (DestinationChars == 0)
        return;

    for (Index = 0; Index < DestinationChars - 1 && Index < SourceChars; Index++)
    {
        if (Source[Index] == UNICODE_NULL)
            break;
        Destination[Index] = Source[Index];
    }

    Destination[Index] = UNICODE_NULL;
}

static
VOID
UserWsCloseChannel(
    _Inout_ PHANDLE Channel,
    _In_ BOOLEAN Notify)
{
    IO_STATUS_BLOCK IoStatus;

    if (*Channel == NULL)
        return;

    if (Notify)
    {
        NtDeviceIoControlFile(*Channel,
                              NULL,
                              NULL,
                              NULL,
                              &IoStatus,
                              CSR_WS_IOCTL_CHANNEL_CLOSE,
                              NULL,
                              0,
                              NULL,
                              0);
    }

    NtClose(*Channel);
    *Channel = NULL;
}

/** @brief Lets go of every terminal channel the last connect left behind. */
static
VOID
UserWsCloseInputHandles(VOID)
{
    UserWsCloseChannel(&UserWsCommandChannel, TRUE);
    UserWsCloseChannel(&UserWsVideoChannel, TRUE);
    UserWsCloseChannel(&UserWsBeepChannel, FALSE);
    UserWsCloseChannel(&UserWsThinwireChannel, FALSE);
    UserWsCloseChannel(&UserWsCommandChannelCopy, FALSE);
    UserWsCloseChannel(&UserWsVideoChannelCopy, FALSE);
}

/**
 * @brief
 * The channel handles of a connect belong to the process that opened them.
 * Takes a copy of each into csrss and puts the copies in the message.
 */
static
NTSTATUS
UserWsTakeChannels(
    _Inout_ PCSR_WS_DOCONNECT Connect)
{
    PHANDLE Channels[] =
    {
        &Connect->VideoChannel,
        &Connect->MouseChannel,
        &Connect->KeyboardChannel,
        &Connect->BeepChannel,
        &Connect->CommandChannel,
        &Connect->ThinwireChannel,
        &Connect->DisplayChangeEvent
    };
    HANDLE Copies[RTL_NUMBER_OF(Channels)] = {0};
    OBJECT_ATTRIBUTES ObjectAttributes;
    HANDLE Owner = NULL;
    CLIENT_ID ClientId;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Index;

    if (Connect->ChannelOwnerProcessId != 0)
    {
        InitializeObjectAttributes(&ObjectAttributes, NULL, 0, NULL, NULL);
        ClientId.UniqueProcess = UlongToHandle(Connect->ChannelOwnerProcessId);
        ClientId.UniqueThread = NULL;
        Status = NtOpenProcess(&Owner, PROCESS_DUP_HANDLE, &ObjectAttributes, &ClientId);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    for (Index = 0; Index < RTL_NUMBER_OF(Channels); Index++)
    {
        if (*Channels[Index] == NULL)
            continue;

        Status = NtDuplicateObject(Owner,
                                   *Channels[Index],
                                   NtCurrentProcess(),
                                   &Copies[Index],
                                   0,
                                   0,
                                   DUPLICATE_SAME_ACCESS);
        if (!NT_SUCCESS(Status))
            break;
    }

    for (Index = 0; Index < RTL_NUMBER_OF(Channels); Index++)
    {
        if (NT_SUCCESS(Status))
            *Channels[Index] = Copies[Index];
        else if (Copies[Index])
            NtClose(Copies[Index]);
    }

    if (Owner)
        NtClose(Owner);

    return Status;
}

/** @brief Turns the connect message into the block win32k takes. */
static
VOID
UserWsBuildWin32Connect(
    _Out_ PWIN32_REMOTE_CONNECT Block,
    _In_ PCSR_WS_DOCONNECT Connect)
{
    BOOLEAN SameMode;

    RtlZeroMemory(Block, sizeof(*Block));

    /* A dynamic reconnect at another resolution is a mode change for win32k */
    SameMode = (Connect->ProtocolType == 1 &&
                Connect->HRes == UserWsHRes &&
                Connect->VRes == UserWsVRes &&
                Connect->ColorDepth == UserWsColorDepth);
    Block->ModeChange = (Connect->DynamicReconnect && !SameMode);

    Block->ConsoleShadow = Connect->ConsoleShadow;
    Block->EnableWindowsKey = Connect->EnableWindowsKey;
    Block->ClientProductId = Connect->ClientProductId;
    Block->ClientBuild = Connect->ClientBuild;
    Block->VideoChannel = Connect->VideoChannel;
    Block->BeepChannel = Connect->BeepChannel;
    Block->MouseChannel = Connect->MouseChannel;
    Block->KeyboardChannel = Connect->KeyboardChannel;
    Block->ThinwireChannel = Connect->ThinwireChannel;
    Block->DisplayChangeEvent = Connect->DisplayChangeEvent;
    RtlCopyMemory(Block->WinStationName, UserWsStationName, sizeof(UserWsStationName));
    Block->KeyboardLayoutSync = Connect->KeyboardLayoutSync;
    Block->MouseRelative = Connect->MouseRelative;
    Block->ColorDepth = Connect->ColorDepth;
    Block->HRes = Connect->HRes;
    Block->VRes = Connect->VRes;
    Block->ProtocolType = Connect->ProtocolType;
    Block->KeyboardType = Connect->KeyboardType;
    Block->KeyboardSubType = Connect->KeyboardSubType;
    Block->KeyboardFunctionKey = Connect->KeyboardFunctionKey;
    Block->DesktopWidth = Connect->DesktopWidth;
    Block->DesktopHeight = Connect->DesktopHeight;
    Block->DesktopFlags = Connect->DesktopFlags;
    Block->TerminalLuid = Connect->TerminalLuid;
    Block->AdapterLuid = Connect->AdapterLuid;
    Block->CreateDisplayDevice = Connect->CreateDisplayDevice;

    UserWsCopyName(Block->DisplayDriverName, RTL_NUMBER_OF(Block->DisplayDriverName),
                   Connect->DisplayDriverName, RTL_NUMBER_OF(Connect->DisplayDriverName));
    UserWsCopyName(Block->DisplayDeviceName, RTL_NUMBER_OF(Block->DisplayDeviceName),
                   Connect->DisplayDeviceName, RTL_NUMBER_OF(Connect->DisplayDeviceName));
    UserWsCopyName(Block->ProtocolName, RTL_NUMBER_OF(Block->ProtocolName),
                   Connect->ProtocolName, RTL_NUMBER_OF(Connect->ProtocolName));
    UserWsCopyName(Block->AudioDriverName, RTL_NUMBER_OF(Block->AudioDriverName),
                   Connect->AudioDriverName, RTL_NUMBER_OF(Connect->AudioDriverName));
}

/** @brief Keeps the channels of a terminal connect and a private copy of the command and video ones. */
static
NTSTATUS
UserWsKeepChannels(
    _In_ PCSR_WS_DOCONNECT Connect)
{
    NTSTATUS Status = STATUS_SUCCESS;

    UserWsVideoChannel = Connect->VideoChannel;
    UserWsCommandChannel = Connect->CommandChannel;
    UserWsBeepChannel = Connect->BeepChannel;
    UserWsThinwireChannel = Connect->ThinwireChannel;
    UserWsCopyName(UserWsStationName, RTL_NUMBER_OF(UserWsStationName),
                   Connect->WinStationName, RTL_NUMBER_OF(Connect->WinStationName));

    if (UserWsCommandChannel)
    {
        Status = NtDuplicateObject(NtCurrentProcess(),
                                   UserWsCommandChannel,
                                   NtCurrentProcess(),
                                   &UserWsCommandChannelCopy,
                                   0,
                                   0,
                                   DUPLICATE_SAME_ACCESS);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    UserWsVideoChannelCopy = NULL;
    if (UserWsVideoChannel && UserWsCommandChannelCopy)
    {
        Status = NtDuplicateObject(NtCurrentProcess(),
                                   UserWsVideoChannel,
                                   NtCurrentProcess(),
                                   &UserWsVideoChannelCopy,
                                   0,
                                   0,
                                   DUPLICATE_SAME_ACCESS);
    }

    return Status;
}

/* The device properties a remote display node carries, as public in ntddvdeo.h and devpkey.h */
static const DEVPROPKEY UserWsSessionIdKey =
    { { 0x83da6326, 0x97a6, 0x4088, { 0x94, 0x53, 0xa1, 0x92, 0x3f, 0x57, 0x3b, 0x29 } }, 6 };
static const DEVPROPKEY UserWsTerminalLuidKey =
    { { 0xc50a3f10, 0xaa5c, 0x4247, { 0xb8, 0x30, 0xd6, 0xa6, 0xf8, 0xea, 0xa3, 0x10 } }, 2 };
static const DEVPROPKEY UserWsAdapterLuidKey =
    { { 0xc50a3f10, 0xaa5c, 0x4247, { 0xb8, 0x30, 0xd6, 0xa6, 0xf8, 0xea, 0xa3, 0x10 } }, 3 };
static const DEVPROPKEY UserWsActivityIdKey =
    { { 0xc50a3f10, 0xaa5c, 0x4247, { 0xb8, 0x30, 0xd6, 0xa6, 0xf8, 0xea, 0xa3, 0x10 } }, 4 };

typedef HRESULT (WINAPI *PUSER_WS_SW_DEVICE_CREATE)(PCWSTR, PCWSTR, const SW_DEVICE_CREATE_INFO *, ULONG,
                                                     const DEVPROPERTY *, SW_DEVICE_CREATE_CALLBACK,
                                                     PVOID, PHSWDEVICE);
typedef VOID (WINAPI *PUSER_WS_SW_DEVICE_CLOSE)(HSWDEVICE);

/* What the create callback hands back to the connect thread */
typedef struct _USER_WS_DISPLAY_CREATE
{
    HANDLE Done;
    HRESULT Result;
} USER_WS_DISPLAY_CREATE, *PUSER_WS_DISPLAY_CREATE;

static HSWDEVICE UserWsDisplayDevice;
static PUSER_WS_SW_DEVICE_CREATE UserWsSwDeviceCreate;
static PUSER_WS_SW_DEVICE_CLOSE UserWsSwDeviceClose;

/** @brief Finds the software device functions, cfgmgr32 is only loaded by a remote session. */
static
BOOLEAN
UserWsLoadSwDevice(VOID)
{
    HMODULE Module;

    if (UserWsSwDeviceCreate && UserWsSwDeviceClose)
        return TRUE;

    Module = LoadLibraryW(L"cfgmgr32.dll");
    if (Module == NULL)
        return FALSE;

    UserWsSwDeviceClose = (PUSER_WS_SW_DEVICE_CLOSE)GetProcAddress(Module, "SwDeviceClose");
    UserWsSwDeviceCreate = (PUSER_WS_SW_DEVICE_CREATE)GetProcAddress(Module, "SwDeviceCreate");
    return (UserWsSwDeviceCreate != NULL) && (UserWsSwDeviceClose != NULL);
}

static
VOID
WINAPI
UserWsDisplayCreated(
    _In_ HSWDEVICE Device,
    _In_ HRESULT Result,
    _In_opt_ PVOID Context,
    _In_opt_ PCWSTR InstanceId)
{
    PUSER_WS_DISPLAY_CREATE Create = Context;

    UNREFERENCED_PARAMETER(Device);

    if (FAILED(Result))
    {
        DPRINT1("USERSRV: session %lu display device %S failed, 0x%08lx\n",
                UserWsSessionId, InstanceId ? InstanceId : L"", Result);
        Create->Result = Result;
    }

    NtSetEvent(Create->Done, NULL);
}

/** @brief Takes the remote display device of the session away, the session runs disconnected. */
static
VOID
UserWsRemoveDisplayDevice(VOID)
{
    if (UserWsDisplayDevice == NULL)
        return;

    UserWsSwDeviceClose(UserWsDisplayDevice);
    UserWsDisplayDevice = NULL;
    DPRINT1("USERSRV: session %lu removed its remote display device\n", UserWsSessionId);
}

/**
 * @brief Creates the remote display device the terminal asked for. It is a software device
 *        bound to this session, PnP loads the indirect display driver of its hardware id.
 *
 * @param[in] Connect The connect message, with the hardware and instance ids and the LUIDs.
 *
 * @return STATUS_UNSUCCESSFUL when the device cannot be created, else what its creation gave.
 */
static
NTSTATUS
UserWsCreateDisplayDevice(
    _In_ PCSR_WS_DOCONNECT Connect)
{
    USER_WS_DISPLAY_CREATE Create;
    SW_DEVICE_CREATE_INFO Info;
    DEVPROPERTY Properties[4];
    NTSTATUS Status;
    HRESULT Result;

    RtlZeroMemory(&Create, sizeof(Create));
    RtlZeroMemory(&Info, sizeof(Info));
    RtlZeroMemory(Properties, sizeof(Properties));

    Info.cbSize = sizeof(Info);
    Info.pszInstanceId = Connect->DisplayInstanceId;
    Info.pszzHardwareIds = Connect->DisplayHardwareId;
    Info.pszzCompatibleIds = Connect->DisplayHardwareId;
    Info.CapabilityFlags = SWDeviceCapabilitiesRemovable |
                           SWDeviceCapabilitiesSilentInstall |
                           SWDeviceCapabilitiesDriverRequired;

    Properties[0].CompKey.Key = UserWsSessionIdKey;
    Properties[0].Type = DEVPROP_TYPE_UINT32;
    Properties[0].BufferSize = sizeof(UserWsSessionId);
    Properties[0].Buffer = &UserWsSessionId;
    Properties[1].CompKey.Key = UserWsTerminalLuidKey;
    Properties[1].Type = DEVPROP_TYPE_BINARY;
    Properties[1].BufferSize = sizeof(Connect->TerminalLuid);
    Properties[1].Buffer = &Connect->TerminalLuid;
    Properties[2].CompKey.Key = UserWsAdapterLuidKey;
    Properties[2].Type = DEVPROP_TYPE_BINARY;
    Properties[2].BufferSize = sizeof(Connect->AdapterLuid);
    Properties[2].Buffer = &Connect->AdapterLuid;
    Properties[3].CompKey.Key = UserWsActivityIdKey;
    Properties[3].Type = DEVPROP_TYPE_BINARY;
    Properties[3].BufferSize = sizeof(Connect->ActivityId);
    Properties[3].Buffer = &Connect->ActivityId;

    Status = NtCreateEvent(&Create.Done, EVENT_ALL_ACCESS, NULL, SynchronizationEvent, FALSE);
    if (!NT_SUCCESS(Status))
        return Status;

    if (!UserWsLoadSwDevice())
    {
        Result = HRESULT_FROM_WIN32(GetLastError());
    }
    else
    {
        Result = UserWsSwDeviceCreate(L"RemoteDisplayEnum",
                                      L"HTREE\\ROOT\\0",
                                      &Info,
                                      RTL_NUMBER_OF(Properties),
                                      Properties,
                                      UserWsDisplayCreated,
                                      &Create,
                                      &UserWsDisplayDevice);
    }

    if (FAILED(Result))
    {
        DPRINT1("USERSRV: session %lu cannot create display device %S, 0x%08lx\n",
                UserWsSessionId, Connect->DisplayInstanceId, Result);
        Status = STATUS_UNSUCCESSFUL;
    }
    else
    {
        Status = NtWaitForSingleObject(Create.Done, FALSE, NULL);
        if (NT_SUCCESS(Status) && FAILED(Create.Result))
        {
            /* An NT status that came back as an HRESULT loses its facility bit again */
            Status = (NTSTATUS)(Create.Result & ~FACILITY_NT_BIT);
        }
    }

    NtClose(Create.Done);

    if (NT_SUCCESS(Status))
        DPRINT1("USERSRV: session %lu created display device %S\n", UserWsSessionId, Connect->DisplayInstanceId);
    else
        UserWsRemoveDisplayDevice();

    return Status;
}

/**
 * @brief
 * Attaches the session to a terminal. The first connect of a session also
 * connects this thread to USER, a later one is a reconnect for win32k.
 */
static
NTSTATUS
NTAPI
UserWsDoConnect(
    _Inout_ PCSR_WS_MESSAGE Message)
{
    PCSR_WS_DOCONNECT Connect = &Message->u.DoConnect;
    WIN32_REMOTE_CONNECT Block;
    WCHAR DriverName[10];
    NTSTATUS Status;

    /* Shadowing the console needs the shadow stack, which is not there yet */
    if (Connect->ConsoleShadow)
    {
        DPRINT1("USERSRV: session %lu cannot shadow the console\n", UserWsSessionId);
        return STATUS_NOT_SUPPORTED;
    }

    Status = UserWsTakeChannels(Connect);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = UserWsKeepChannels(Connect);
    if (!NT_SUCCESS(Status))
        return Status;

    UserWsCopyName(DriverName, RTL_NUMBER_OF(DriverName),
                   Connect->DisplayDriverName, RTL_NUMBER_OF(Connect->DisplayDriverName));
    UserWsBuildWin32Connect(&Block, Connect);

    if (!UserWsInitialConnected)
        Status = NtUserRemoteConnect(&Block, RTL_NUMBER_OF(DriverName), DriverName);
    else
        Status = NtUserRemoteReconnect(&Block);

    DPRINT1("USERSRV: session %lu connect to %S over protocol 0x%x returned 0x%08lx\n",
            UserWsSessionId, UserWsStationName, Connect->ProtocolType, Status);
    if (Status != STATUS_SUCCESS)
        return Status;

    if (Connect->CreateDisplayDevice && !Connect->DisplayDeviceExists)
    {
        Status = UserWsCreateDisplayDevice(Connect);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    if (!UserWsInitialConnected)
    {
        if (CsrConnectToUser() == NULL || !CtxInitUser32())
            return STATUS_NO_MEMORY;

        UserWsInitialConnected = TRUE;
    }

    UserWsHRes = Connect->HRes;
    UserWsVRes = Connect->VRes;
    UserWsColorDepth = Connect->ColorDepth;
    return STATUS_SUCCESS;
}

/** @brief Detaches the session from its terminal, it keeps running on the disconnect display. */
static
NTSTATUS
NTAPI
UserWsDoDisconnect(
    _Inout_ PCSR_WS_MESSAGE Message)
{
    NTSTATUS Status;

    if (Message->u.DoDisconnect.ConsoleShadow)
        return STATUS_NOT_SUPPORTED;

    RtlZeroMemory(UserWsStationName, sizeof(UserWsStationName));
    Status = NtUserRemoteDisconnect();
    if (Status == STATUS_SUCCESS)
        UserWsCloseInputHandles();

    DPRINT1("USERSRV: session %lu disconnect returned 0x%08lx\n", UserWsSessionId, Status);

    /* The display device goes whatever win32k answered */
    UserWsRemoveDisplayDevice();
    return Status;
}

/** @brief The session ends. Input stops and the raw input thread is waited for. */
static
NTSTATUS
NTAPI
UserWsTerminate(
    _Inout_ PCSR_WS_MESSAGE Message)
{
    ULONG Notification = REMOTE_NOTIFY_SESSION_TERMINATE;

    UNREFERENCED_PARAMETER(Message);

    DPRINT1("USERSRV: session %lu terminates\n", UserWsSessionId);

    NtUserRemoteNotify(&Notification);
    UserWsCloseInputHandles();

    if (NT_SUCCESS(NtUserWakeRITForShutdown()) && ghRitExitedEvent)
    {
        NtWaitForSingleObject(ghRitExitedEvent, FALSE, NULL);
        DPRINT1("USERSRV: session %lu raw input thread is gone\n", UserWsSessionId);
    }

    return STATUS_SUCCESS;
}

static const PUSER_WS_HANDLER UserWsDispatch[CsrWsMaxApiNumber] =
{
    [CsrWsDoConnect] = UserWsDoConnect,
    [CsrWsDoDisconnect] = UserWsDoDisconnect,
    [CsrWsTerminate] = UserWsTerminate,
};

/** @brief Runs one command, on the input desktop unless the command needs none. */
static
NTSTATUS
UserWsRunCommand(
    _Inout_ PCSR_WS_MESSAGE Message)
{
    CSR_WS_API_NUMBER ApiNumber = Message->ApiNumber;
    BOOLEAN OnDesktop;
    NTSTATUS Status;

    if ((ULONG)ApiNumber >= CsrWsMaxApiNumber || UserWsDispatch[ApiNumber] == NULL)
        return STATUS_NOT_IMPLEMENTED;

    /* The first connect of a session comes before there is any desktop */
    OnDesktop = !(CSR_WS_NO_DESKTOP_COMMANDS & (1UL << ApiNumber)) &&
                !(ApiNumber == CsrWsDoConnect &&
                  !Message->u.DoConnect.ConsoleShadow &&
                  !UserWsInitialConnected);

    if (OnDesktop)
    {
        Status = NtUserSetInformationThread(NtCurrentThread(), UserThreadUseActiveDesktop, NULL, 0);
        if (Status != STATUS_SUCCESS)
            return Status;
    }

    Status = UserWsDispatch[ApiNumber](Message);

    if (OnDesktop)
        NtUserSetInformationThread(NtCurrentThread(), UserThreadRestoreDesktop, NULL, 0);

    return Status;
}

/** @brief Asks for the next command, handing back the result of the last one. */
static
NTSTATUS
UserWsGetCommand(VOID)
{
    UserWsMessage.Header.u1.s1.TotalLength = sizeof(UserWsMessage);
    UserWsMessage.Header.u1.s1.DataLength = sizeof(UserWsMessage) - sizeof(PORT_MESSAGE);
    UserWsMessage.Header.u2.ZeroInit = 0;
    UserWsMessage.ApiNumber = CsrWsGetCommand;

    return NtAlpcSendWaitReceivePort(UserWsApiPort,
                                     ALPC_MSGFLG_SYNC_REQUEST,
                                     &UserWsMessage.Header,
                                     NULL,
                                     &UserWsMessage.Header,
                                     NULL,
                                     NULL,
                                     NULL);
}

static
NTSTATUS
UserWsConnect(VOID)
{
    struct
    {
        PORT_MESSAGE Header;
        CSR_WS_CONNECT_INFO Info;
    } Request;
    ALPC_PORT_ATTRIBUTES PortAttributes;
    UNICODE_STRING PortName;
    SIZE_T Length = sizeof(Request);

    RtlInitUnicodeString(&PortName, WINSTATION_API_PORT_NAME);

    RtlZeroMemory(&PortAttributes, sizeof(PortAttributes));
    PortAttributes.SecurityQos.ImpersonationLevel = SecurityImpersonation;
    PortAttributes.SecurityQos.ContextTrackingMode = SECURITY_DYNAMIC_TRACKING;
    PortAttributes.SecurityQos.EffectiveOnly = TRUE;
    PortAttributes.MaxMessageLength = CSR_WS_MESSAGE_SIZE;
    PortAttributes.MaxPoolUsage = 0x80E00;

    RtlZeroMemory(&Request, sizeof(Request));
    Request.Header.u1.s1.DataLength = sizeof(Request.Info);
    Request.Header.u1.s1.TotalLength = sizeof(Request);
    Request.Header.u2.s2.Type = LPC_CONNECTION_REQUEST;
    Request.Info.Version = CSR_WS_CONNECT_VERSION;

    return NtAlpcConnectPort(&UserWsApiPort,
                             &PortName,
                             NULL,
                             &PortAttributes,
                             ALPC_MSGFLG_SYNC_REQUEST,
                             NULL,
                             &Request.Header,
                             &Length,
                             NULL,
                             NULL,
                             NULL);
}

/**
 * @brief
 * Waits for the session manager, connects to it and runs what it sends
 * until the session terminates. A lost connection is set up again.
 */
static
ULONG
NTAPI
UserWsRequestThread(
    _In_ PVOID Parameter)
{
    HANDLE ReadyEvent = Parameter;
    NTSTATUS Status;

    if (InterlockedIncrement(&UserWsRequestThreads) > 1)
    {
        InterlockedDecrement(&UserWsRequestThreads);
        RtlExitUserThread(STATUS_UNSUCCESSFUL);
    }

    for (;;)
    {
        /* The service session counts as connected from the start, it never gets a terminal */
        if (UserWsSessionId == USER_SERVICE_SESSION_ID)
            UserWsInitialConnected = TRUE;

        NtWaitForSingleObject(ReadyEvent, FALSE, NULL);

        Status = UserWsConnect();
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("USERSRV: session %lu could not reach the session manager, 0x%08lx\n",
                    UserWsSessionId, Status);
            break;
        }

        DPRINT1("USERSRV: session %lu is connected to the session manager\n", UserWsSessionId);

        RtlZeroMemory(&UserWsMessage, sizeof(UserWsMessage));
        Status = UserWsGetCommand();
        while (NT_SUCCESS(Status))
        {
            UserWsMessage.Header.ClientId = NtCurrentTeb()->ClientId;
            UserWsMessage.ReturnedStatus = UserWsRunCommand(&UserWsMessage);

            if (UserWsMessage.ApiNumber == CsrWsTerminate)
            {
                InterlockedDecrement(&UserWsRequestThreads);
                NtClose(UserWsApiPort);
                UserWsApiPort = NULL;
                NtClose(ReadyEvent);
                RtlExitUserThread(STATUS_SUCCESS);
            }

            Status = UserWsGetCommand();
        }

        DPRINT1("USERSRV: session %lu lost the session manager, 0x%08lx\n", UserWsSessionId, Status);
        NtClose(UserWsApiPort);
        UserWsApiPort = NULL;
    }

    InterlockedDecrement(&UserWsRequestThreads);
    RtlExitUserThread(Status);
    return 0;
}

/**
 * @brief
 * The service session creates the event the session manager sets once it
 * listens, every other session opens it to wait on.
 */
static
NTSTATUS
UserWsOpenReadyEvent(
    _Out_ PHANDLE Event)
{
    SID_IDENTIFIER_AUTHORITY NtAuthority = {SECURITY_NT_AUTHORITY};
    SID_IDENTIFIER_AUTHORITY WorldAuthority = {SECURITY_WORLD_SID_AUTHORITY};
    SID_IDENTIFIER_AUTHORITY PackageAuthority = {SECURITY_APP_PACKAGE_AUTHORITY};
    PSID SystemSid = NULL, WorldSid = NULL, PackagesSid = NULL;
    SECURITY_DESCRIPTOR Descriptor;
    OBJECT_ATTRIBUTES ObjectAttributes;
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"\\BaseNamedObjects\\TermSrvReadyEvent");
    PACL Dacl = NULL;
    ULONG DaclSize;
    NTSTATUS Status;

    InitializeObjectAttributes(&ObjectAttributes, &Name, 0, NULL, NULL);

    if (UserWsSessionId != USER_SERVICE_SESSION_ID)
        return NtOpenEvent(Event, SYNCHRONIZE, &ObjectAttributes);

    Status = RtlAllocateAndInitializeSid(&NtAuthority, 1, SECURITY_LOCAL_SYSTEM_RID,
                                         0, 0, 0, 0, 0, 0, 0, &SystemSid);
    if (NT_SUCCESS(Status))
    {
        Status = RtlAllocateAndInitializeSid(&WorldAuthority, 1, SECURITY_WORLD_RID,
                                             0, 0, 0, 0, 0, 0, 0, &WorldSid);
    }
    if (NT_SUCCESS(Status))
    {
        Status = RtlAllocateAndInitializeSid(&PackageAuthority, SECURITY_BUILTIN_APP_PACKAGE_RID_COUNT,
                                             SECURITY_APP_PACKAGE_BASE_RID, SECURITY_BUILTIN_PACKAGE_ANY_PACKAGE,
                                             0, 0, 0, 0, 0, 0, &PackagesSid);
    }
    if (!NT_SUCCESS(Status))
        goto Quit;

    DaclSize = sizeof(ACL) + 3 * sizeof(ACCESS_ALLOWED_ACE) +
               RtlLengthSid(SystemSid) + RtlLengthSid(WorldSid) + RtlLengthSid(PackagesSid);
    Dacl = RtlAllocateHeap(UserServerHeap, 0, DaclSize);
    if (Dacl == NULL)
    {
        Status = STATUS_NO_MEMORY;
        goto Quit;
    }

    /* Everybody may wait on it, only SYSTEM may set it */
    Status = RtlCreateAcl(Dacl, DaclSize, ACL_REVISION2);
    if (NT_SUCCESS(Status))
        Status = RtlAddAccessAllowedAce(Dacl, ACL_REVISION2, SYNCHRONIZE, WorldSid);
    if (NT_SUCCESS(Status))
        Status = RtlAddAccessAllowedAce(Dacl, ACL_REVISION2, SYNCHRONIZE, PackagesSid);
    if (NT_SUCCESS(Status))
        Status = RtlAddAccessAllowedAce(Dacl, ACL_REVISION2, EVENT_MODIFY_STATE, SystemSid);
    if (NT_SUCCESS(Status))
        Status = RtlCreateSecurityDescriptor(&Descriptor, SECURITY_DESCRIPTOR_REVISION);
    if (NT_SUCCESS(Status))
        Status = RtlSetDaclSecurityDescriptor(&Descriptor, TRUE, Dacl, FALSE);
    if (!NT_SUCCESS(Status))
        goto Quit;

    ObjectAttributes.SecurityDescriptor = &Descriptor;
    Status = NtCreateEvent(Event, MAXIMUM_ALLOWED, &ObjectAttributes, NotificationEvent, FALSE);

Quit:
    if (Dacl)
        RtlFreeHeap(UserServerHeap, 0, Dacl);
    if (PackagesSid)
        RtlFreeSid(PackagesSid);
    if (WorldSid)
        RtlFreeSid(WorldSid);
    if (SystemSid)
        RtlFreeSid(SystemSid);
    return Status;
}

/**
 * @brief
 * Starts the thread that takes the session manager's commands for this
 * session: connects, disconnects and the end of the session.
 */
NTSTATUS
NTAPI
UserWinStationApiInit(VOID)
{
    HANDLE ReadyEvent = NULL, Thread;
    CLIENT_ID ClientId;
    KPRIORITY Priority = 2;
    NTSTATUS Status;

    UserWsSessionId = NtCurrentPeb()->SessionId;

    Status = UserWsOpenReadyEvent(&ReadyEvent);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("USERSRV: session %lu has no session manager ready event, 0x%08lx\n",
                UserWsSessionId, Status);
        return Status;
    }

    Status = RtlCreateUserThread(NtCurrentProcess(),
                                 NULL,
                                 TRUE,
                                 0,
                                 0,
                                 0,
                                 UserWsRequestThread,
                                 ReadyEvent,
                                 &Thread,
                                 &ClientId);
    if (!NT_SUCCESS(Status))
    {
        NtClose(ReadyEvent);
        return Status;
    }

    CsrAddStaticServerThread(Thread, &ClientId, 0);

    Status = NtSetInformationThread(Thread, ThreadBasePriority, &Priority, sizeof(Priority));
    if (NT_SUCCESS(Status))
        Status = NtResumeThread(Thread, NULL);

    return Status;
}
