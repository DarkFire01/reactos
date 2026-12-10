/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Framework side helpers for the UMDF platform interfaces
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <intrin.h>

/**
 * @brief Raises a verifier stop through IUMDFPlatform2 when Test is false.
 */
VOID
WudfVerify(
    _In_ WdfComponentType Component,
    _In_ IUMDFPlatform *Platform,
    _In_ PCWSTR File,
    _In_ ULONG Line,
    _In_ PCSTR Function,
    _In_ WdfDriverStopType Kind,
    _In_ WdfErrorClass Class,
    _In_ ULONG Error,
    _In_ PCSTR Message,
    _In_ bool Test,
    _In_opt_ PSTR ActiveDriver);

#ifdef __cplusplus

/**
 * @brief Stack frame that records the driver return address for the life of a DDI call.
 */
class WDF_ACTIVATION
{
public:
    WDF_ACTIVATION(
        _In_opt_ PWDF_ACTIVATION_FRAME *ListHead,
        _In_opt_ PVOID Caller = _ReturnAddress())
    {
        m_Frame.ListHead = ListHead;
        m_Frame.NextFrame = NULL;
        m_Frame.Caller = Caller;

        if (ListHead != NULL)
        {
            m_Frame.NextFrame = *ListHead;
            *ListHead = &m_Frame;
        }
    }

    ~WDF_ACTIVATION()
    {
        if (m_Frame.ListHead != NULL)
            *m_Frame.ListHead = m_Frame.NextFrame;
    }

private:
    WDF_ACTIVATION_FRAME m_Frame;
};

#endif
