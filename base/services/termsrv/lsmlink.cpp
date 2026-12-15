/*
 * PROJECT:     ReactOS Remote Desktop Services
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Calls into the Local Session Manager for remote terminals
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "termsrv.h"

#define NDEBUG
#include <debug.h>

/* GUID of the RDP regular desktop terminal type */
static const GUID TsRegularDesktopTerminal =
    {0x0f0a4bf8, 0x8362, 0x435d, {0x93, 0x8c, 0x22, 0x2a, 0x51, 0x8a, 0x8b, 0x78}};

/* GLOBALS ******************************************************************/

/* The session manager LSM handed over in IRcmConnectionManager::Initialize */
static ILsmSessionManager *TsSessionManager;
static SRWLOCK TsSessionManagerLock = SRWLOCK_INIT;

/* FUNCTIONS ****************************************************************/

VOID
TsLsmSetManager(
    _In_opt_ ILsmSessionManager *Manager)
{
    ILsmSessionManager *Previous;

    if (Manager)
        Manager->AddRef();

    AcquireSRWLockExclusive(&TsSessionManagerLock);
    Previous = TsSessionManager;
    TsSessionManager = Manager;
    ReleaseSRWLockExclusive(&TsSessionManagerLock);

    if (Previous)
        Previous->Release();
}

HRESULT
TsLsmGetManager(
    _Out_ ILsmSessionManager **Manager)
{
    AcquireSRWLockShared(&TsSessionManagerLock);
    *Manager = TsSessionManager;
    if (*Manager)
        (*Manager)->AddRef();
    ReleaseSRWLockShared(&TsSessionManagerLock);

    return *Manager ? S_OK : HRESULT_FROM_WIN32(ERROR_SERVICE_NOT_ACTIVE);
}

HRESULT
TsLsmCreateSession(
    _Out_ ILsmSession **Session)
{
    ILsmSessionManager *Manager;
    HRESULT Result;

    *Session = NULL;

    Result = TsLsmGetManager(&Manager);
    if (FAILED(Result))
        return Result;

    Result = Manager->CreateSession(&TsRegularDesktopTerminal, TS_SESSION_TIMEOUT, Session);
    Manager->Release();

    if (FAILED(Result))
        DPRINT1("termsrv: the session manager made no session, 0x%08lx\n", Result);

    return Result;
}

HRESULT
TsLsmFindUserSession(
    _In_ PCWSTR UserName,
    _In_ PCWSTR Domain,
    _Out_ ILsmSession **Session)
{
    ILsmSessionManager *Manager;
    HRESULT Result;

    *Session = NULL;

    Result = TsLsmGetManager(&Manager);
    if (FAILED(Result))
        return Result;

    Result = Manager->FindUserSession(UserName, Domain, Session);
    Manager->Release();
    return Result;
}

/* Like CRemoteConnectionManager::DisconnectSession, by id through the manager */
HRESULT
TsLsmDisconnectSession(
    _In_ ULONG SessionId,
    _In_ ULONG Reason)
{
    ILsmSessionManager *Manager;
    ILsmSession *Session = NULL;
    HRESULT Result;

    Result = TsLsmGetManager(&Manager);
    if (FAILED(Result))
        return Result;

    Result = Manager->FindSessionById((LONG)SessionId, &Session);
    Manager->Release();
    if (FAILED(Result))
    {
        DPRINT1("termsrv: session %lu is not known, 0x%08lx\n", SessionId, Result);
        return Result;
    }

    Result = Session->Disconnect(Reason);
    if (FAILED(Result))
        DPRINT1("termsrv: session %lu did not disconnect, 0x%08lx\n", SessionId, Result);

    Session->Release();
    return Result;
}
