/*
 * PROJECT:     ReactOS InputHost
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Client connection to the input system and its InputAttempted delivery clients
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "inputhost.hpp"

#include <windows.system.h>
#include <rt/async.hpp>

#include <cstdio>
#include <new>

/* combase ends the process with the error recorded; the SDK headers do not declare it */
extern "C"
VOID
WINAPI
RoFailFastWithErrorContext(
    _In_ HRESULT Error);

namespace ws = ABI::Windows::System;

/*
 * Windows connects to the input system manager over the caller's message session. ReactOS has no
 * input system manager, so each delivery client waits on a named event of its view instead; whatever
 * decides that input was attempted on the view sets that event.
 */

namespace
{
    /* What CoreWindowSite hands a delivery client; it is not a COM interface and is not referenced */
    struct __declspec(novtable) IInputAttemptedCallback
    {
        virtual void STDMETHODCALLTYPE OnInputAttempted() = 0;
    };

    /* An InputAttempted registration; it has no members and stops listening when released */
    struct __declspec(uuid("b68f2bcb-62f2-409e-b5cd-8f9d32e2ab42")) __declspec(novtable) IInputAttemptedDeliveryClient : IUnknown
    {
    };

    /* The ComPtr Windows returns from slot 3 comes back through a hidden result pointer */
    struct __declspec(uuid("691e614e-57d1-4148-86d1-dfef65d8396c")) __declspec(novtable) IInputSystemClientConnection : IUnknown
    {
        virtual IInputAttemptedDeliveryClient **STDMETHODCALLTYPE CreateInputAttemptedDeliveryClient(
            _Out_ IInputAttemptedDeliveryClient **Client,
            _In_ UINT32 ViewId,
            _In_opt_ IInputAttemptedCallback *Callback) = 0;
    };

    /* Thread pool side of a delivery client; it never takes a strong reference to the client */
    struct AttemptWatch
    {
        rt::ComPtr<IWeakReference> Client;
        rt::ComPtr<ws::IDispatcherQueue> Queue;
        HANDLE Event = nullptr;
        PTP_WAIT Wait = nullptr;
    };

    class DeliveryClient final : public rt::Object<DeliveryClient, IInspectable, rt::Cloaked<IInputAttemptedDeliveryClient>>
    {
    public:
        static const wchar_t *ClassName() { return L""; }

        DeliveryClient(
            _In_opt_ IInputAttemptedCallback *Callback) noexcept : m_Callback(Callback)
        {
        }

        ~DeliveryClient()
        {
            if (m_Watch.Wait)
            {
                SetThreadpoolWait(m_Watch.Wait, nullptr, nullptr);
                WaitForThreadpoolWaitCallbacks(m_Watch.Wait, TRUE);
                CloseThreadpoolWait(m_Watch.Wait);
            }
            if (m_Watch.Event)
                CloseHandle(m_Watch.Event);
        }

        /* Deliveries go to the creating thread's queue; a thread without one gets none */
        HRESULT
        Listen(
            _In_ UINT32 ViewId) noexcept
        {
            rt::ComPtr<ws::IDispatcherQueueStatics> Statics;
            WCHAR Name[64];

            HRESULT Status = GetWeakReference(m_Watch.Client.Put());
            if (FAILED(Status))
                return Status;
            if (SUCCEEDED(RoGetActivationFactory(rt::StringReference(L"Windows.System.DispatcherQueue").Get(),
                                                 __uuidof(ws::IDispatcherQueueStatics), Statics.PutVoid())))
            {
                Statics->GetForCurrentThread(m_Watch.Queue.Put());
            }

            swprintf(Name, sizeof(Name) / sizeof(*Name), L"Local\\InputHost.InputAttempted.%u", ViewId);
            m_Watch.Event = CreateEventW(nullptr, FALSE, FALSE, Name);
            if (!m_Watch.Event)
                return HRESULT_FROM_WIN32(GetLastError());
            m_Watch.Wait = CreateThreadpoolWait(OnSignaled, &m_Watch, nullptr);
            if (!m_Watch.Wait)
                return HRESULT_FROM_WIN32(GetLastError());
            SetThreadpoolWait(m_Watch.Wait, m_Watch.Event, nullptr);
            return S_OK;
        }

    private:
        static VOID CALLBACK
        OnSignaled(
            _Inout_ PTP_CALLBACK_INSTANCE Instance,
            _Inout_opt_ PVOID Context,
            _Inout_ PTP_WAIT Wait,
            _In_ TP_WAIT_RESULT Result)
        {
            auto Watch = static_cast<AttemptWatch *>(Context);
            boolean Queued = FALSE;

            UNREFERENCED_PARAMETER(Instance);
            UNREFERENCED_PARAMETER(Result);

            if (Watch->Queue)
            {
                rt::ComPtr<IWeakReference> Client = Watch->Client;
                auto Handler = rt::MakeDelegate<ws::IDispatcherQueueHandler>([Client]() -> HRESULT {
                    rt::ComPtr<IInspectable> Alive;
                    if (SUCCEEDED(Client->Resolve(__uuidof(IInspectable), Alive.Put())) && Alive)
                        static_cast<DeliveryClient *>(Alive.Get())->Deliver();
                    return S_OK;
                });
                if (Handler)
                    Watch->Queue->TryEnqueue(Handler.Get(), &Queued);
            }
            SetThreadpoolWait(Wait, Watch->Event, nullptr);
        }

        void
        Deliver() noexcept
        {
            if (m_Callback)
                m_Callback->OnInputAttempted();
        }

        IInputAttemptedCallback *const m_Callback;
        AttemptWatch m_Watch;
    };

    class ClientConnection final : public rt::Object<ClientConnection, IInspectable, rt::Cloaked<IInputSystemClientConnection>>
    {
    public:
        static const wchar_t *ClassName() { return L""; }

        explicit ClientConnection(
            _In_opt_ IUnknown *Session) noexcept : m_Session(Session)
        {
        }

        /* A client that cannot listen is still handed out, as Windows defers its registration */
        IInputAttemptedDeliveryClient **STDMETHODCALLTYPE
        CreateInputAttemptedDeliveryClient(
            _Out_ IInputAttemptedDeliveryClient **Client,
            _In_ UINT32 ViewId,
            _In_opt_ IInputAttemptedCallback *Callback) override
        {
            *Client = nullptr;
            rt::ComPtr<DeliveryClient> Created = rt::Make<DeliveryClient>(Callback);
            if (!Created)
                RoFailFastWithErrorContext(E_OUTOFMEMORY);
            Created->Listen(ViewId);
            *Client = static_cast<IInputAttemptedDeliveryClient *>(Created.Detach());
            return Client;
        }

    private:
        rt::ComPtr<IUnknown> m_Session;
    };
}

/**
 * @brief
 * Connects to the input system for the caller's message session.
 *
 * @param[in] Session
 * The CoreMessaging session of the calling thread, as CoreUICreate makes it.
 *
 * @param[out] Connection
 * Receives the IInputSystemClientConnection.
 */
extern "C"
HRESULT
WINAPI
CreateInputSystemClientConnection(
    _In_opt_ IUnknown *Session,
    _Outptr_ void **Connection)
{
    rt::ComPtr<ClientConnection> Created = rt::Make<ClientConnection>(Session);
    if (!Created)
        RoFailFastWithErrorContext(E_OUTOFMEMORY);
    return Created->QueryInterface(__uuidof(IInputSystemClientConnection), Connection);
}
