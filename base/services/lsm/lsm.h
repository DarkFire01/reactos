/*
 * PROJECT:     ReactOS Local Session Manager
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Shared definitions of the Local Session Manager service
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#ifndef _LSM_H_
#define _LSM_H_

#include <stdarg.h>

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H
#define COBJMACROS
#define CONST_VTABLE
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winsvc.h>
#include <sddl.h>
#include <wtsapi32.h>
#include <objbase.h>
#include <rpc.h>
#include <rpcndr.h>

#define NTOS_MODE_USER
#include <ndk/exfuncs.h>
#include <ndk/kefuncs.h>
#include <ndk/lpcfuncs.h>
#include <ndk/obfuncs.h>
#include <ndk/psfuncs.h>
#include <ndk/rtlfuncs.h>
#include <ndk/setypes.h>

#undef WIN32_NO_STATUS
#include <ntstatus.h>

#include <sm/smmsg.h>
#include <win/winstamsg.h>

#include "lsmapi_s.h"
#include "tssession.h"

/* Session ids the Session Manager treats as "pick one for me" */
#define LSM_NEW_SESSION_ID          ((ULONG)-1)

/* Disconnect reasons the client shows, error info codes of MS-RDPBCGR */
#define LSM_DISCONNECT_BY_RPC       1
#define LSM_DISCONNECT_BY_USER      11

/* How long teardown waits for each step before it moves on */
#define LSM_CSR_TERMINATE_TIMEOUT   30000
#define LSM_PROCESS_EXIT_TIMEOUT    30000
#define LSM_KILL_RETRY_DELAY        2000
#define LSM_KILL_RETRY_COUNT        3

/* WNF state name that holds the last session events, WNF_RDP_ALL_SESSIONS_STATE */
#define LSM_WNF_SESSIONS_STATE_LOW  0xA3BC0875
#define LSM_WNF_SESSIONS_STATE_HIGH 0x41960A3F

/* Events that fit in the 4096 bytes of the state data */
#define LSM_SESSION_EVENT_MAX       341

typedef struct _LSM_SESSION_EVENT_ENTRY
{
    ULONG SessionId;
    ULONG Event;
    ULONG Sequence;
} LSM_SESSION_EVENT_ENTRY, *PLSM_SESSION_EVENT_ENTRY;

typedef struct _LSM_SESSION_EVENT_LIST
{
    ULONG Count;
    LSM_SESSION_EVENT_ENTRY Entries[LSM_SESSION_EVENT_MAX];
} LSM_SESSION_EVENT_LIST, *PLSM_SESSION_EVENT_LIST;

C_ASSERT(sizeof(LSM_SESSION_EVENT_LIST) == 4096);

/* Life cycle of a session as the manager sees it */
typedef enum _LSM_SESSION_STATE
{
    LsmStateInit = 0,
    LsmStateCreated = 1,
    LsmStateConnected = 2,
    LsmStateDisconnected = 3,
    LsmStateDisconnectedLoggedOn = 4,
    LsmStateLoggedOn = 5,
    LsmStateLoggedOff = 6,
    LsmStateShadow = 7,
    LsmStateCsrConnected = 8,
    LsmStateCsrInitialized = 9,
    LsmStateTerminated = 10,
    LsmStateCsrDisconnected = 11,
    LsmStateLocked = 12,
    LsmStateDisconnectedLocked = 13,
    LsmStateAny = 14
} LSM_SESSION_STATE;

typedef enum _LSM_SESSION_KIND
{
    LsmKindServices,
    LsmKindConsole,
    LsmKindCreated
} LSM_SESSION_KIND;

typedef struct _LSM_SESSION
{
    LIST_ENTRY Entry;
    LONG RefCount;
    ULONG SessionId;
    ULONG Serial;
    LSM_SESSION_KIND Kind;
    LSM_SESSION_STATE State;
    BOOLEAN Terminating;
    BOOLEAN Removed;
    BOOLEAN Remote;
    BOOLEAN TerminalAttached;
    BOOLEAN LogonNotifyPending;
    IRcmTerminal *Terminal;
    ULONG CsrssPid;
    ULONG InitialPid;
    HANDLE CsrssProcess;
    HANDLE InitialProcess;
    HANDLE CsrssWait;
    HANDLE InitialWait;
    PVOID CsrssWaitContext;
    PVOID InitialWaitContext;
    HANDLE GoneEvent;
    LARGE_INTEGER CreateTime;
    LARGE_INTEGER ConnectTime;
    LARGE_INTEGER DisconnectTime;
    LARGE_INTEGER LogonTime;
    GUID ActivityId;
    WCHAR Name[33];
    WCHAR UserName[21];
    WCHAR Domain[18];
} LSM_SESSION, *PLSM_SESSION;

/* lsm.c */
extern HANDLE LsmStopEvent;
extern volatile BOOLEAN LsmShuttingDown;

/* csrpipe.c */
NTSTATUS
LsmCsrInitialize(VOID);

VOID
LsmCsrShutdown(VOID);

NTSTATUS
LsmCsrStartSession(
    _Inout_ PULONG SessionId,
    _In_opt_ PUNICODE_STRING InitialCommand,
    _Out_ PULONG CsrssPid,
    _Out_ PULONG InitialPid);

NTSTATUS
LsmCsrStopSession(
    _In_ ULONG SessionId);

VOID
LsmCsrPreparePipe(
    _In_ ULONG SessionId);

VOID
LsmCsrDropPipe(
    _In_ ULONG SessionId);

BOOLEAN
LsmCsrIsConnected(
    _In_ ULONG SessionId);

NTSTATUS
LsmCsrSendCommand(
    _In_ ULONG SessionId,
    _In_ CSR_WS_API_NUMBER ApiNumber,
    _In_reads_bytes_opt_(PayloadSize) PVOID Payload,
    _In_ ULONG PayloadSize,
    _In_ ULONG Timeout);

/* session.c */
NTSTATUS
LsmSessionInitialize(VOID);

VOID
LsmSessionShutdown(VOID);

PLSM_SESSION
LsmFindSession(
    _In_ ULONG SessionId);

VOID
LsmDereferenceSession(
    _In_ PLSM_SESSION Session);

ULONG
LsmSnapshotSessions(
    _Out_ PLSM_SESSION **Sessions);

VOID
LsmFreeSnapshot(
    _In_ PLSM_SESSION *Sessions,
    _In_ ULONG Count);

VOID
LsmRefreshSession(
    _In_ PLSM_SESSION Session);

LONG
LsmPublicState(
    _In_ LSM_SESSION_STATE State);

HRESULT
LsmCreateSession(
    _In_opt_ PCWSTR InitialCommand,
    _In_ LSM_CREATE_WAIT_STATE WaitState,
    _In_ ULONG Timeout,
    _Out_ PULONG SessionId,
    _Out_ GUID *ActivityId);

HRESULT
LsmTerminateSession(
    _In_ ULONG SessionId);

HRESULT
LsmDisconnectSession(
    _In_ ULONG SessionId,
    _In_ ULONG Reason);

HRESULT
LsmCreateTerminalSession(
    _In_ ULONG Timeout,
    _Out_ PULONG SessionId,
    _Out_ GUID *ActivityId);

HRESULT
LsmConnectTerminal(
    _In_ ULONG SessionId,
    _In_ IRcmTerminal *Terminal);

HRESULT
LsmDisconnectTerminal(
    _In_ ULONG SessionId,
    _In_ ULONG Reason);

HRESULT
LsmAbandonTerminalSession(
    _In_ ULONG SessionId);

HRESULT
LsmLoggedOnCompleted(
    _In_ ULONG SessionId);

VOID
LsmDisconnectLostTerminals(
    _In_ ULONG Reason);

HRESULT
LsmFindUserSession(
    _In_ PCWSTR UserName,
    _In_opt_ PCWSTR Domain,
    _Out_ PULONG SessionId);

HRESULT
LsmWaitForPublicState(
    _In_ ULONG SessionId,
    _In_ LONG PublicState,
    _In_ ULONG Timeout);

HRESULT
LsmGetSessionUserToken(
    _In_ ULONG SessionId,
    _Out_ PHANDLE Token);

VOID
LsmSessionCsrConnected(
    _In_ ULONG SessionId);

VOID
LsmSessionCsrDisconnected(
    _In_ ULONG SessionId);

PSYSTEM_PROCESS_INFORMATION
LsmQueryProcesses(VOID);

/* conmgr.c */
BOOLEAN
LsmComCallerAllowed(VOID);

VOID
LsmNotifyTerminalDisconnected(
    _In_ ULONG SessionId);

VOID
LsmNotifySessionTerminated(
    _In_ ULONG SessionId);

DWORD
LsmPolicyMonitorStart(VOID);

VOID
LsmPolicyMonitorStop(VOID);

/* rpcserver.c */
DWORD
LsmRpcStart(VOID);

VOID
LsmRpcStop(VOID);

#endif /* _LSM_H_ */
