/*
 * PROJECT:     ReactOS Core Messaging
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Requests the registrar channel carries, shared with the window ID managers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include "transport.hpp"

namespace cm
{
    enum : UINT32
    {
        RegPublish = 1,
        RegRevoke = 2,
        RegFind = 3,
        RegThreadGone = 4,
        RegWindowAllocate = 5,
        RegWindowFree = 6,
        RegWindowInfo = 7,
        RegWindowGet = 8,
        RegWindowSet = 9,
        RegWindowClear = 10,
        RegWindowValidate = 11
    };

    /* Scopes as the registrar faces take them */
    enum : UINT32
    {
        ScopeLocal = 0,
        ScopeSystem = 1,
        ScopeProcess = 2,
        ScopeHost = 5
    };

    /* Kinds of object a name map holds */
    enum : UINT32
    {
        ObjectEndpoint = 0,
        ObjectPort = 1
    };

    enum : UINT32
    {
        RegFlagSystemManager = 0x1,
        RegFlagAnyObject = 0x2,
        RegFlagCheckOwner = 0x4
    };

    /* Protocol errors; the client ends the process when the registrar reports one */
    enum : UINT32
    {
        ProtocolBadString = 19,
        ProtocolBadObject = 43,
        ProtocolEmptyPort = 57,
        ProtocolQuota = 59,
        ProtocolSystemName = 71,
        ProtocolForeignProcess = 72,
        ProtocolBadScope = 74,
        ProtocolKernelName = 75,
        ProtocolWindowLimit = 79,
        ProtocolBadWindowId = 80,
        ProtocolNoProperty = 82,
        ProtocolManyProperties = 83,
        ProtocolBadProperty = 84
    };

    inline constexpr ULONG NameLimit = 512;
    inline constexpr ULONG PropertyLimit = 32;

    struct REG_REQUEST
    {
        UINT32 Op;
        UINT32 Scope;
        UINT32 Object;
        UINT32 ProcessId;
        UINT32 ThreadId;
        UINT32 Flags;
        UINT64 Tag;
        ROUTE Route;
        UINT32 WindowId;
        INT32 Count;
        WINDOW_PROPERTY Properties[PropertyLimit];
        UINT32 NameLength;
        WCHAR Name[NameLimit];
    };

    struct REG_REPLY
    {
        HRESULT Status;
        UINT32 Protocol;
        UINT32 Value;
        UINT32 Found;
        ROUTE Route;
        WINDOW_INFO Info;
        WINDOW_PROPERTY Properties[PropertyLimit];
    };

    /* Sender of a request as the registrar sees it */
    struct REG_CALLER
    {
        UINT32 ProcessId;
        UINT32 SessionId;
        bool SystemNames;
    };

    /* Runs a request through the registrar service; Reply->Status carries refusals */
    void RegistrarCall(_Inout_ REG_REQUEST *Request, _Out_ REG_REPLY *Reply);

    [[noreturn]] void ProtocolFailure(_In_ UINT32 Code);

    /* Window ID store, owned by windowid.cpp; runs inside the registrar */
    void WindowStoreRun(_In_ const REG_REQUEST &Request, _In_ const REG_CALLER &Caller, _Inout_ REG_REPLY *Reply);
    void WindowStoreThreadGone(_In_ UINT32 ProcessId, _In_ UINT32 ThreadId);
    void WindowStoreProcessGone(_In_ UINT32 ProcessId);

    /* Drops the window ID managers cached for a context */
    void WindowContextGone(_In_ UINT64 Tag);
}
