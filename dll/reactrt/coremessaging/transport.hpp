/*
 * PROJECT:     ReactOS Core Messaging
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Native ALPC declarations shared by the transport and the registrar
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#undef WIN32_NO_STATUS
#include <ntstatus.h>

#define NTOS_MODE_USER
#include <ndk/exfuncs.h>
#include <ndk/obfuncs.h>
#include <ndk/psfuncs.h>
#include <ndk/rtlfuncs.h>
extern "C"
{
#include <ndk/lpcfuncs.h>
}

#include "cmcore.hpp"

namespace cm
{
    /* PORT_MESSAGE lengths are signed 16-bit values, so every message stays below 32 KB */
    inline constexpr SIZE_T AlpcMaxMessage = 0x8000;
    inline constexpr ULONG AlpcMessageLimit = 0x7F00;

    /* Exclusive hold of a slim lock */
    class SlimHold
    {
    public:
        explicit SlimHold(
            _In_ SRWLOCK &Target) : m_Target(&Target)
        {
            AcquireSRWLockExclusive(m_Target);
        }

        ~SlimHold()
        {
            ReleaseSRWLockExclusive(m_Target);
        }

        SlimHold(const SlimHold &) = delete;
        SlimHold &operator=(const SlimHold &) = delete;

    private:
        SRWLOCK *m_Target;
    };

    inline void
    FillPortAttributes(
        _Out_ ALPC_PORT_ATTRIBUTES *Attributes,
        _In_ ULONG Flags)
    {
        ZeroMemory(Attributes, sizeof(*Attributes));
        Attributes->Flags = Flags;
        Attributes->SecurityQos.Length = sizeof(Attributes->SecurityQos);
        Attributes->SecurityQos.ImpersonationLevel = SecurityIdentification;
        Attributes->SecurityQos.ContextTrackingMode = SECURITY_STATIC_TRACKING;
        Attributes->SecurityQos.EffectiveOnly = TRUE;
        Attributes->MaxMessageLength = AlpcMaxMessage;
        Attributes->MaxPoolUsage = 0x100000;
        Attributes->MaxSectionSize = 0x10000;
        Attributes->MaxViewSize = 0x10000;
        Attributes->MaxTotalSectionSize = 0x10000;
    }

    /* Drops every link and transport object a context left behind */
    void TransportContextGone(_In_ UINT64 Tag);

    /* Bounds the calling thread's next connection setup in milliseconds; 0 keeps the default */
    void TransportSetConnectTimeout(_In_ UINT32 Milliseconds);
}
