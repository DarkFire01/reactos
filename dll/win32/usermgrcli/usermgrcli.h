/*
 * PROJECT:     ReactOS User Manager Client
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Private definitions
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <winerror.h>
#include <sddl.h>
#include <tlhelp32.h>

/* Status the RPC stub reports for a NULL reference pointer */
#define UMP_E_NULL_REF          HRESULT_FROM_WIN32(RPC_X_NULL_REF_POINTER)

/* Status the client reports when the User Manager endpoint is not there */
#define UMP_E_NO_SERVICE        HRESULT_FROM_WIN32(RPC_S_SERVER_UNAVAILABLE)

/* Status for a user that is not signed in or not visible to the caller */
#define UMP_E_NO_USER           HRESULT_FROM_WIN32(ERROR_NO_SUCH_LOGON_SESSION)

#define UMP_E_NO_PRIVILEGE      HRESULT_FROM_WIN32(ERROR_PRIVILEGE_NOT_HELD)

#define UMP_TCB_PRIVILEGE           7
#define UMP_IMPERSONATE_PRIVILEGE   29

/* Upper bound on the signed in users tracked at once */
#define UMP_MAX_USERS           16

/** Entry returned by UMgrEnumerateSessionUsers. */
typedef struct _UMGR_SESSION_USER
{
    ULONG64 UserContext;
    ULONG SessionId;
} UMGR_SESSION_USER, *PUMGR_SESSION_USER;

/** Credential blob layout freed by UMgrFreeUserCredentials. */
typedef struct _UMGR_USER_CREDENTIALS
{
    ULONG AuthenticationPackage;
    ULONG Flags;
    ULONG SerializationSize;
    PUCHAR Serialization;
} UMGR_USER_CREDENTIALS, *PUMGR_USER_CREDENTIALS;

/** What the User Manager knows about the caller. */
typedef struct _UMP_CALLER
{
    HANDLE Token;
    PTOKEN_USER User;
    ULONG SessionId;
    BOOLEAN AppContainer;
    BOOLEAN Tcb;
    BOOLEAN Impersonate;
    BOOLEAN LocalSystem;
} UMP_CALLER, *PUMP_CALLER;

/** A signed in user and the token that represents it. */
typedef struct _UMP_USER
{
    HANDLE Token;
    PTOKEN_USER User;
    ULONG64 Context;
    ULONG SessionId;
} UMP_USER, *PUMP_USER;

/** Users visible to this process, shell users first. */
typedef struct _UMP_USER_LIST
{
    ULONG Count;
    UMP_USER Users[UMP_MAX_USERS];
} UMP_USER_LIST, *PUMP_USER_LIST;

BOOLEAN
NTAPI
RtlIsMultiSessionSku(VOID);

BOOL
WINAPI
CreateAppContainerToken(
    _In_opt_ HANDLE TokenHandle,
    _In_ PSECURITY_CAPABILITIES SecurityCapabilities,
    _Out_ PHANDLE OutToken);

/* users.c */

HRESULT
UmpLastError(VOID);

HRESULT
UmpQueryToken(
    _In_ HANDLE Token,
    _In_ TOKEN_INFORMATION_CLASS Class,
    _Outptr_ PVOID *Buffer);

BOOLEAN
UmpTokenHasPrivilege(
    _In_ HANDLE Token,
    _In_ ULONG Privilege);

BOOLEAN
UmpTokenIsAppContainer(
    _In_ HANDLE Token);

ULONG
UmpTokenSessionId(
    _In_ HANDLE Token);

HRESULT
UmpGetCaller(
    _Out_ PUMP_CALLER Caller);

VOID
UmpFreeCaller(
    _Inout_ PUMP_CALLER Caller);

HRESULT
UmpGetTokenContext(
    _In_ HANDLE Token,
    _Out_ PULONG64 Context);

VOID
UmpCollectUsers(
    _Out_ PUMP_USER_LIST List);

VOID
UmpFreeUsers(
    _Inout_ PUMP_USER_LIST List);

PUMP_USER
UmpFindUserByContext(
    _In_ PUMP_USER_LIST List,
    _In_ ULONG64 Context);

PUMP_USER
UmpFindUserBySid(
    _In_ PUMP_USER_LIST List,
    _In_ PSID Sid,
    _In_ ULONG SessionId);

PUMP_USER
UmpFindUserBySession(
    _In_ PUMP_USER_LIST List,
    _In_ ULONG SessionId);

HRESULT
UmpCheckCallerForUser(
    _In_ PUMP_CALLER Caller,
    _In_ PUMP_USER User);

HRESULT
UmpDuplicateForCaller(
    _In_ PUMP_CALLER Caller,
    _In_ PUMP_USER User,
    _Out_ PHANDLE Token);

HRESULT
UmpServiceOnly(
    _In_ BOOLEAN DenyAppContainer,
    _In_ BOOLEAN RequireTcb);
