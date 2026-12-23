/*
 * PROJECT:     ReactOS Windows.Graphics.Capture
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     GraphicsCaptureSession and GraphicsCaptureAccess
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "graphicscapture.hpp"

template <>
struct rt::InterfaceName<wf::IAsyncOperation<wsa::AppCapabilityAccessStatus>>
{
    static constexpr const wchar_t *Value =
        L"Windows.Foundation.IAsyncOperation`1<Windows.Security.Authorization.AppCapabilityAccess.AppCapabilityAccessStatus>";
};

GcSession::~GcSession()
{
    Stop();
}

/* The DWM starts drawing into the pool's buffers; starting again changes nothing */
STDMETHODIMP
GcSession::StartCapture()
{
    std::scoped_lock Lock(m_Lock);
    if (m_Closed)
        return RO_E_CLOSED;
    if (m_Started)
        return S_OK;

    HANDLE Section;
    HANDLE Event;
    HRESULT Status = m_Pool->Attach(this, &Section, &Event);
    if (FAILED(Status))
        return Status;

    m_Pool->SetCursor(m_Cursor);
    Status = m_Connection.Start(m_Item->Window, m_Item->Monitor, Section, Event);
    if (FAILED(Status))
    {
        m_Pool->Detach(this);
        return Status;
    }
    m_Started = true;
    return S_OK;
}

STDMETHODIMP
GcSession::get_IsCursorCaptureEnabled(
    _Out_ boolean *Value)
{
    if (!Value)
        return E_POINTER;
    std::scoped_lock Lock(m_Lock);
    *Value = m_Cursor;
    return S_OK;
}

/* The DWM reads the setting with each frame it draws */
STDMETHODIMP
GcSession::put_IsCursorCaptureEnabled(
    _In_ boolean Value)
{
    std::scoped_lock Lock(m_Lock);
    m_Cursor = Value != FALSE;
    if (m_Started)
        m_Pool->SetCursor(m_Cursor);
    return S_OK;
}

STDMETHODIMP
GcSession::get_IsBorderRequired(
    _Out_ boolean *Value)
{
    if (!Value)
        return E_POINTER;
    std::scoped_lock Lock(m_Lock);
    *Value = m_Border;
    return S_OK;
}

/* No border is drawn around what is captured, so the setting is only kept */
STDMETHODIMP
GcSession::put_IsBorderRequired(
    _In_ boolean Value)
{
    std::scoped_lock Lock(m_Lock);
    m_Border = Value != FALSE;
    return S_OK;
}

void
GcSession::Stop() noexcept
{
    std::scoped_lock Lock(m_Lock);
    if (!m_Started)
        return;
    m_Started = false;
    m_Connection.Stop();
    m_Pool->Detach(this);
}

STDMETHODIMP
GcSession::Close()
{
    Stop();
    std::scoped_lock Lock(m_Lock);
    m_Closed = true;
    return S_OK;
}

void
GcSession::ItemClosed()
{
    Stop();
    m_Item->RaiseClosed();
}

void
GcSession::PoolClosed()
{
    Stop();
}

namespace
{
    class SessionStatics final : public rt::ActivationFactory<SessionStatics, wgc::IGraphicsCaptureSessionStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Graphics.Capture.GraphicsCaptureSession"; }

        /* Captures come from the DWM, so without one nothing can be captured */
        STDMETHODIMP
        IsSupported(
            _Out_ boolean *Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = GcIsDwmRunning() ? TRUE : FALSE;
            return S_OK;
        }
    };

    /* Every kind of access is granted, as for a desktop application on Windows */
    class AccessStatics final : public rt::ActivationFactory<AccessStatics, wgc::IGraphicsCaptureAccessStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Graphics.Capture.GraphicsCaptureAccess"; }

        STDMETHODIMP
        RequestAccessAsync(
            _In_ wgc::GraphicsCaptureAccessKind Kind,
            _Outptr_ wf::IAsyncOperation<wsa::AppCapabilityAccessStatus> **Operation) override
        {
            using Request = rt::AsyncOperation<wf::IAsyncOperation<wsa::AppCapabilityAccessStatus>>;

            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            if (Kind != wgc::GraphicsCaptureAccessKind_Borderless && Kind != wgc::GraphicsCaptureAccessKind_Programmatic)
                return E_INVALIDARG;

            rt::ComPtr<Request> Created = rt::Make<Request>();
            if (!Created)
                return E_OUTOFMEMORY;
            Created->Complete(wsa::AppCapabilityAccessStatus_Allowed);
            *Operation = Created.Detach();
            return S_OK;
        }
    };
}

HRESULT
GcCreateSessionFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<SessionStatics>(Factory);
}

HRESULT
GcCreateAccessFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<AccessStatics>(Factory);
}
