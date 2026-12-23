/*
 * PROJECT:     ReactOS Windows.Graphics.Capture
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Captures started over a connection to the DWM's session port
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "graphicscapture.hpp"

#include <stdio.h>

namespace
{
    /* \Sessions\<n>\Windows\DwmApiPort, or \Windows\DwmApiPort in session 0 */
    HRESULT
    ConnectToDwm(
        _Out_ HANDLE *Port)
    {
        WCHAR Path[64];
        const ULONG SessionId = NtCurrentPeb()->SessionId;

        *Port = nullptr;
        if (SessionId)
            _snwprintf(Path, _countof(Path), L"\\Sessions\\%lu\\Windows\\DwmApiPort", SessionId);
        else
            _snwprintf(Path, _countof(Path), L"\\Windows\\DwmApiPort");
        Path[_countof(Path) - 1] = UNICODE_NULL;

        UNICODE_STRING Name;
        RtlInitUnicodeString(&Name, Path);
        SECURITY_QUALITY_OF_SERVICE Qos = {};
        Qos.Length = sizeof(Qos);
        Qos.ImpersonationLevel = SecurityIdentification;
        Qos.ContextTrackingMode = SECURITY_DYNAMIC_TRACKING;
        Qos.EffectiveOnly = TRUE;

        ULONG MaxMessage = 0;
        NTSTATUS Status = NtConnectPort(Port, &Name, &Qos, nullptr, nullptr, &MaxMessage, nullptr, nullptr);
        if (!NT_SUCCESS(Status))
        {
            *Port = nullptr;
            return DWM_E_COMPOSITIONDISABLED;
        }
        return S_OK;
    }

    HRESULT
    SendRequest(
        _In_ HANDLE Port,
        _Inout_ DWM_CAPTURE_REQUEST &Request)
    {
        Request.Header.u1.s1.DataLength = static_cast<CSHORT>(sizeof(Request) - sizeof(PORT_MESSAGE));
        Request.Header.u1.s1.TotalLength = static_cast<CSHORT>(sizeof(Request));
        Request.Header.u2.s2.Type = 0;
        Request.Result = E_FAIL;

        NTSTATUS Status = NtRequestWaitReplyPort(Port, &Request.Header, &Request.Header);
        return NT_SUCCESS(Status) ? Request.Result : DWM_E_COMPOSITIONDISABLED;
    }
}

GcDwmConnection::~GcDwmConnection()
{
    Stop();
}

HRESULT
GcDwmConnection::Start(
    _In_opt_ HWND Window,
    _In_opt_ HMONITOR Monitor,
    _In_ HANDLE Section,
    _In_ HANDLE Event)
{
    Stop();

    HRESULT Status = ConnectToDwm(&m_Port);
    if (FAILED(Status))
    {
        OutputDebugStringW(L"GraphicsCapture: no DWM to capture from\n");
        return Status;
    }

    DWM_CAPTURE_REQUEST Request = {};
    Request.Command = DWM_API_START_CAPTURE;
    Request.Window = reinterpret_cast<ULONG_PTR>(Window);
    Request.Monitor = reinterpret_cast<ULONG_PTR>(Monitor);
    Request.Section = reinterpret_cast<ULONG_PTR>(Section);
    Request.Event = reinterpret_cast<ULONG_PTR>(Event);
    Status = SendRequest(m_Port, Request);
    if (FAILED(Status))
    {
        WCHAR Text[96];
        _snwprintf(Text, _countof(Text), L"GraphicsCapture: the DWM refused the capture (0x%08lx)\n", Status);
        Text[_countof(Text) - 1] = UNICODE_NULL;
        OutputDebugStringW(Text);
        NtClose(m_Port);
        m_Port = nullptr;
        return Status;
    }
    m_Capture = Request.Capture;
    return S_OK;
}

/* Closing the connection would stop the capture too; the request stops it right away */
void
GcDwmConnection::Stop() noexcept
{
    if (!m_Port)
        return;

    DWM_CAPTURE_REQUEST Request = {};
    Request.Command = DWM_API_STOP_CAPTURE;
    Request.Capture = m_Capture;
    SendRequest(m_Port, Request);
    NtClose(m_Port);
    m_Port = nullptr;
    m_Capture = 0;
}

BOOL
GcIsDwmRunning(VOID) noexcept
{
    HANDLE Port;
    if (FAILED(ConnectToDwm(&Port)))
        return FALSE;
    NtClose(Port);
    return TRUE;
}
