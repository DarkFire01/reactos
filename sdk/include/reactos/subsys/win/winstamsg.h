/*
 * PROJECT:     ReactOS Session Management
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Messages between the Local Session Manager and the Windows subsystem of a session
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#ifndef _WINSTAMSG_H
#define _WINSTAMSG_H

#pragma once

/*
 * The Local Session Manager owns an ALPC server port with this name. The
 * Windows subsystem (csrss) of every session connects to it once it is up.
 * After that csrss keeps asking for work with CsrWsGetCommand and the
 * manager answers with the next command as the reply. The result of a
 * command travels back in the next CsrWsGetCommand request.
 */
#define WINSTATION_API_PORT_NAME        L"\\SmSsWinStationApiPort"

/* Total size of one message, header included */
#define CSR_WS_MESSAGE_SIZE             0x4070

/* Data carried in the connection request */
#define CSR_WS_CONNECT_VERSION          1

typedef struct _CSR_WS_CONNECT_INFO
{
    ULONG64 Version;
    ULONG64 Reserved;
} CSR_WS_CONNECT_INFO, *PCSR_WS_CONNECT_INFO;

typedef enum _CSR_WS_API_NUMBER
{
    CsrWsGetCommand = 0,
    CsrWsReplyMessage = 1,
    CsrWsBrokenConnection = 2,
    CsrWsShadowHotkey = 3,
    CsrWsDoConnect = 4,
    CsrWsDoDisconnect = 5,
    CsrWsReserved6 = 6,
    CsrWsTerminate = 7,
    CsrWsNtSecurity = 8,
    CsrWsDoMessage = 9,
    CsrWsThinwireStats = 10,
    CsrWsShadowSetup = 11,
    CsrWsShadowStart = 12,
    CsrWsShadowStop = 13,
    CsrWsShadowCleanup = 14,
    CsrWsPassthruEnable = 15,
    CsrWsPassthruDisable = 16,
    CsrWsSetTimeZone = 17,
    CsrWsBroadcastSystemMessage = 18,
    CsrWsSendWindowMessage = 19,
    CsrWsGetSystemMetrics = 20,
    CsrWsStopScreenUpdates = 21,
    CsrWsRedrawRectangle = 22,
    CsrWsRedrawScreen = 23,
    CsrWsSessionNotification = 24,
    CsrWsDisplayIoctl = 25,
    CsrWsSetDynamicTimeZone = 26,
    CsrWsMaxApiNumber
} CSR_WS_API_NUMBER, *PCSR_WS_API_NUMBER;

/*
 * Commands that run without the thread being put on the input desktop
 * first. Everything else is done on the desktop that has the input.
 */
#define CSR_WS_NO_DESKTOP_COMMANDS \
    ((1UL << CsrWsTerminate) | (1UL << CsrWsSetTimeZone) | (1UL << CsrWsSetDynamicTimeZone))

/* Protocol type a disconnected session is connected with */
#define CSR_WS_PROTOCOL_DISCONNECTED    0xFFFF

#include <pshpack8.h>

/* CsrWsDoConnect: the terminal a session is attached to */
typedef struct _CSR_WS_DOCONNECT
{
    BOOLEAN ConsoleShadow;                  /* 0x000 */
    BOOLEAN EnableWindowsKey;               /* 0x001 */
    BOOLEAN InitialProgram;                 /* 0x002 */
    BOOLEAN Mouse;                          /* 0x003 */
    BOOLEAN InternetClient;                 /* 0x004 */
    BOOLEAN DoubleClickDetect;              /* 0x005 */
    BOOLEAN DynamicReconnect;               /* 0x006 */
    UCHAR Reserved07;
    HANDLE VideoChannel;                    /* 0x008 */
    HANDLE MouseChannel;                    /* 0x010 */
    HANDLE KeyboardChannel;                 /* 0x018 */
    HANDLE BeepChannel;                     /* 0x020 */
    HANDLE CommandChannel;                  /* 0x028 */
    HANDLE ThinwireChannel;                 /* 0x030 */
    HANDLE DisplayChangeEvent;              /* 0x038 */
    ULONG ChannelOwnerProcessId;            /* 0x040 */
    WCHAR WinStationName[33];               /* 0x044 */
    WCHAR DisplayDriverName[9];             /* 0x086 */
    WCHAR ProtocolName[9];                  /* 0x098 */
    WCHAR AudioDriverName[9];               /* 0x0AA */
    USHORT HRes;                            /* 0x0BC */
    USHORT VRes;                            /* 0x0BE */
    USHORT ColorDepth;                      /* 0x0C0 */
    USHORT ProtocolType;                    /* 0x0C2 */
    BOOLEAN KeyboardLayoutSync;             /* 0x0C4 */
    BOOLEAN MouseRelative;                  /* 0x0C5 */
    UCHAR ReservedC6[2];
    ULONG KeyboardType;                     /* 0x0C8 */
    ULONG KeyboardSubType;                  /* 0x0CC */
    ULONG KeyboardFunctionKey;              /* 0x0D0 */
    UCHAR ReservedD4[0x10];
    ULONG ClientProductId;                  /* 0x0E4 */
    ULONG ClientBuild;                      /* 0x0E8 */
    WCHAR DisplayDeviceName[20];            /* 0x0EC */
    ULONG DesktopWidth;                     /* 0x114 */
    ULONG DesktopHeight;                    /* 0x118 */
    ULONG DesktopFlags;                     /* 0x11C */
    ULONG64 AdapterLuid;                    /* 0x120 */
    WCHAR DisplayHardwareId[200];           /* 0x128 */
    WCHAR DisplayInstanceId[200];           /* 0x2B8 */
    ULONG64 TerminalLuid;                   /* 0x448 */
    ULONG CreateDisplayDevice;              /* 0x450 */
    GUID ActivityId;                        /* 0x454 */
    ULONG DisplayDeviceExists;              /* 0x464 */
} CSR_WS_DOCONNECT, *PCSR_WS_DOCONNECT;

/* CsrWsDoDisconnect */
typedef struct _CSR_WS_DODISCONNECT
{
    BOOLEAN ConsoleShadow;
    UCHAR Reserved[7];
    GUID ActivityId;
} CSR_WS_DODISCONNECT, *PCSR_WS_DODISCONNECT;

/* CsrWsSessionNotification */
typedef struct _CSR_WS_SESSION_NOTIFICATION
{
    ULONG SessionId;
    ULONG Event;
} CSR_WS_SESSION_NOTIFICATION, *PCSR_WS_SESSION_NOTIFICATION;

typedef struct _CSR_WS_MESSAGE
{
    PORT_MESSAGE Header;
    ULONG MessageId;
    CSR_WS_API_NUMBER ApiNumber;
    BOOLEAN WaitForReply;
    NTSTATUS ReturnedStatus;
    union
    {
        CSR_WS_DOCONNECT DoConnect;
        CSR_WS_DODISCONNECT DoDisconnect;
        CSR_WS_SESSION_NOTIFICATION Notification;
        UCHAR Data[CSR_WS_MESSAGE_SIZE - sizeof(PORT_MESSAGE) - 16];
    } u;
} CSR_WS_MESSAGE, *PCSR_WS_MESSAGE;

#include <poppack.h>

C_ASSERT(FIELD_OFFSET(CSR_WS_DOCONNECT, WinStationName) == 0x44);
C_ASSERT(FIELD_OFFSET(CSR_WS_DOCONNECT, DisplayDriverName) == 0x86);
C_ASSERT(FIELD_OFFSET(CSR_WS_DOCONNECT, HRes) == 0xBC);
C_ASSERT(FIELD_OFFSET(CSR_WS_DOCONNECT, DisplayDeviceName) == 0xEC);
C_ASSERT(FIELD_OFFSET(CSR_WS_DOCONNECT, DisplayHardwareId) == 0x128);
C_ASSERT(FIELD_OFFSET(CSR_WS_DOCONNECT, DisplayInstanceId) == 0x2B8);
C_ASSERT(FIELD_OFFSET(CSR_WS_DOCONNECT, TerminalLuid) == 0x448);
C_ASSERT(FIELD_OFFSET(CSR_WS_DOCONNECT, CreateDisplayDevice) == 0x450);
C_ASSERT(sizeof(CSR_WS_DOCONNECT) == 0x468);
C_ASSERT(sizeof(CSR_WS_MESSAGE) == CSR_WS_MESSAGE_SIZE);
#ifdef _WIN64
C_ASSERT(FIELD_OFFSET(CSR_WS_MESSAGE, u) == 0x38);
#endif

/*
 * The connect block csrss hands to win32k with NtUserRemoteConnect, along
 * with the display driver name. win32k copies exactly this many bytes and
 * only accepts it from the csrss of the calling session.
 */
#define WIN32_REMOTE_CONNECT_SIZE       0x140

typedef struct _WIN32_REMOTE_CONNECT
{
    ULONG ConsoleShadow;                    /* 0x000 */
    ULONG EnableWindowsKey;                 /* 0x004 */
    UCHAR Reserved08[0x0C];
    ULONG ClientProductId;                  /* 0x014 */
    ULONG ClientBuild;                      /* 0x018 */
    UCHAR Reserved1C[4];
    HANDLE VideoChannel;                    /* 0x020 */
    HANDLE BeepChannel;                     /* 0x028 */
    HANDLE MouseChannel;                    /* 0x030 */
    HANDLE KeyboardChannel;                 /* 0x038 */
    HANDLE ThinwireChannel;                 /* 0x040 */
    HANDLE DisplayChangeEvent;              /* 0x048 */
    WCHAR WinStationName[32];               /* 0x050 */
    WCHAR DisplayDriverName[9];             /* 0x090 */
    WCHAR DisplayDeviceName[20];            /* 0x0A2 */
    WCHAR ProtocolName[9];                  /* 0x0CA */
    WCHAR AudioDriverName[10];              /* 0x0DC */
    ULONG KeyboardLayoutSync;               /* 0x0F0 */
    ULONG MouseRelative;                    /* 0x0F4 */
    ULONG ColorDepth;                       /* 0x0F8 */
    ULONG HRes;                             /* 0x0FC */
    ULONG VRes;                             /* 0x100 */
    UCHAR Reserved104[4];
    USHORT ProtocolType;                    /* 0x108 */
    UCHAR Reserved10A[2];
    ULONG KeyboardType;                     /* 0x10C */
    ULONG KeyboardSubType;                  /* 0x110 */
    ULONG KeyboardFunctionKey;              /* 0x114 */
    ULONG ModeChange;                       /* 0x118 */
    ULONG DesktopWidth;                     /* 0x11C */
    ULONG DesktopHeight;                    /* 0x120 */
    ULONG DesktopFlags;                     /* 0x124 */
    ULONG64 AdapterLuid;                    /* 0x128 */
    ULONG64 TerminalLuid;                   /* 0x130 */
    ULONG CreateDisplayDevice;              /* 0x138 */
    UCHAR Reserved13C[4];
} WIN32_REMOTE_CONNECT, *PWIN32_REMOTE_CONNECT;

#ifdef _WIN64
C_ASSERT(sizeof(WIN32_REMOTE_CONNECT) == WIN32_REMOTE_CONNECT_SIZE);
C_ASSERT(FIELD_OFFSET(WIN32_REMOTE_CONNECT, ProtocolType) == 0x108);
C_ASSERT(FIELD_OFFSET(WIN32_REMOTE_CONNECT, TerminalLuid) == 0x130);
#endif

/* Notification codes for NtUserRemoteNotify */
#define REMOTE_NOTIFY_SESSION_TERMINATE 6

/* Tells a terminal channel csrss is done with it, before the handle is closed */
#define CSR_WS_IOCTL_CHANNEL_CLOSE      0x0038013F

/* Event csrss of a session waits on for the raw input thread to leave */
#define USER_RIT_EXITED_EVENT_NAME      L"EventRitExited"

#endif /* _WINSTAMSG_H */
