#pragma once

/* Protocol types a session can be connected with */
#define USER_PROTOCOL_CONSOLE       0x0000
#define USER_PROTOCOL_DISCONNECTED  0xFFFF

/* Values NtUserRemoteConnectState returns */
#define USER_CONNECT_STATE_LOCAL            0
#define USER_CONNECT_STATE_NO_VIDEO         1
#define USER_CONNECT_STATE_EXITING          2
#define USER_CONNECT_STATE_CONNECTED        3
#define USER_CONNECT_STATE_DISCONNECTED     4

VOID
NTAPI
UserInitSessionConnection(VOID);

VOID
NTAPI
UserCleanupSessionConnection(VOID);

USHORT
NTAPI
UserGetProtocolType(VOID);

BOOL
NTAPI
UserIsConsoleConnection(VOID);

BOOL
NTAPI
UserIsRemoteConnection(VOID);

BOOL
NTAPI
UserIsDisconnectConnection(VOID);

BOOL
NTAPI
UserIsRemoteAndNotDisconnectConnection(VOID);

BOOL
NTAPI
UserIsSessionConnected(VOID);

BOOL
NTAPI
UserIsRemoteSession(VOID);

HANDLE
NTAPI
UserGetRemoteInputChannel(
    _In_ UCHAR DeviceType);
