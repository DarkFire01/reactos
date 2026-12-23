/*
 * PROJECT:     ReactOS Core Messaging
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Message call hosts and the type tables CoreUICall marshals against
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include "cmcore.hpp"

namespace cm
{
    /* Type codes of a call format string */
    enum : BYTE
    {
        FmtInt8 = 1,
        FmtInt16 = 2,
        FmtInt32 = 3,
        FmtInt64 = 4,
        FmtUInt8 = 5,
        FmtUInt16 = 6,
        FmtUInt32 = 7,
        FmtUInt64 = 8,
        FmtFloat = 9,
        FmtDouble = 10,
        FmtWChar = 11,
        FmtBool = 12,
        FmtString = 13,
        FmtStruct = 14,
        FmtReserved = 15,
        FmtArray = 16
    };

    /* Address kinds a send host understands */
    enum : UINT32
    {
        AddressEndpoint = 1,
        AddressConversation = 2
    };

    /*
     * What a host is told when a call cannot be marshaled or a message is malformed. Only Code and
     * ParamIndex are meant for hosts; the tail follows the layout of the caller's build.
     */
    struct CALL_STATE
    {
        UINT32 Code;
        UINT32 ParamIndex;
        union
        {
            struct
            {
                UINT32 SizeBits;
                UINT32 SizeShift;
                IUnknown *Host;
                UINT32 SizeField;
                USHORT InterfaceId;
                USHORT MethodId;
            } V2;
            struct
            {
                IUnknown *Host;
                UINT32 SizeField;
                USHORT InterfaceId;
                USHORT MethodId;
            } V1;
        };
    };

    /* Same layout in both builds */
    struct ICallSendHost : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE AllocateBuffer(UINT64 *Address, UINT32 AddressType, UINT32 Size, void **Buffer) = 0;
        virtual HRESULT STDMETHODCALLTYPE SubmitBuffer(UINT64 *Address, UINT32 AddressType, void *Buffer, UINT32 Size) = 0;
        virtual HRESULT STDMETHODCALLTYPE CancelBuffer(UINT64 *Address, UINT32 AddressType, void *Buffer, UINT32 Size) = 0;
        virtual HRESULT STDMETHODCALLTYPE NotifyInvalid(CALL_STATE *State) = 0;
    };

    struct ICallReceiveHost : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE NotifyInvalid(CALL_STATE *State) = 0;
        virtual HRESULT STDMETHODCALLTYPE NotifyProtocolViolation(CALL_STATE *State) = 0;
    };

    /* Receives one pointer per parameter; an array adds its element count right after it */
    using CALL_HANDLER = HRESULT (STDMETHODCALLTYPE *)(void *Context, void **Args);

    struct CALL_METHOD
    {
        CALL_HANDLER Handler;
        USHORT FormatOffset;
        BYTE ParamCount;
    };

    struct CALL_INTERFACE
    {
        USHORT InterfaceId;
        USHORT MethodCount;
        const CALL_METHOD *Methods;
    };

    struct CALL_TYPES
    {
        USHORT InterfaceCount;
        const CALL_INTERFACE *Interfaces;
    };

#ifdef _WIN64
    static_assert(sizeof(CALL_METHOD) == 16);
    static_assert(sizeof(CALL_INTERFACE) == 16);
    static_assert(sizeof(CALL_STATE) == 32);
#endif
}
