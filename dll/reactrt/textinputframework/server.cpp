/*
 * PROJECT:     ReactOS Text Input Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     The text input server the input service creates through TextInputServerCreate
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#define WIN32_LEAN_AND_MEAN
#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <objbase.h>

#include <new>

#include <textinputserver.hpp>

namespace
{
    /* Posted to the server window with a TIS_DEFERRED_REQUEST, the way Windows queues requests on its dispatcher */
    constexpr UINT TisDeferredRequestMessage = WM_APP + 1;

    class TisServer;

    struct TIS_DEFERRED_REQUEST
    {
        TisServer *Server;
        TIS_KEYBOARD_REQUEST Request;
    };

    HINSTANCE TisInstance;

    class TisServer final : public ITisServer
    {
    public:
        HRESULT
        Initialize(
            _In_opt_ ITisServerOwner *Owner)
        {
            ULONG Stamp = 0;
            ULONG Size = 0;
            LONG Status;

            if (!Owner)
                return E_INVALIDARG;
            Owner->AddRef();
            m_Owner = Owner;

            if (!RegisterWindowClass())
                return HRESULT_FROM_WIN32(GetLastError());
            m_Window = CreateWindowExW(0, TIS_SERVER_WINDOW_CLASS, nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, TisInstance, this);
            if (!m_Window)
                return HRESULT_FROM_WIN32(GetLastError());

            /* Clients start out from a keyboard that is not up */
            PublishView(nullptr);

            /*
             * Subscribing from stamp 0 hands over data published before the server started. That request is
             * stale, so the first delivery is dropped when there was one.
             */
            Status = NtQueryWnfStateData(&TisKeyboardRequestState, nullptr, nullptr, &Stamp, nullptr, &Size);
            if (Status < 0 && Status != static_cast<LONG>(0xC0000023))
                return HRESULT_FROM_NT(Status);
            m_AcceptRequest = (Stamp == 0);

            /* Without the subscription the server still runs, it just never hears from CoreInputView */
            if (RtlSubscribeWnfStateChangeNotification(&m_Subscription, TisKeyboardRequestState, 0, RequestCallback, this, nullptr, 0) < 0)
                m_Subscription = nullptr;
            return S_OK;
        }

        /* IUnknown */
        STDMETHODIMP
        QueryInterface(
            _In_ REFIID Iid,
            _Outptr_ void **Object) override
        {
            if (!Object)
                return E_POINTER;
            if (IsEqualIID(Iid, __uuidof(IUnknown)) || IsEqualIID(Iid, __uuidof(ITisServer)))
            {
                *Object = static_cast<ITisServer *>(this);
                AddRef();
                return S_OK;
            }
            *Object = nullptr;
            return E_NOINTERFACE;
        }

        STDMETHODIMP_(ULONG)
        AddRef() override
        {
            return static_cast<ULONG>(InterlockedIncrement(&m_References));
        }

        STDMETHODIMP_(ULONG)
        Release() override
        {
            const LONG Remaining = InterlockedDecrement(&m_References);

            if (!Remaining)
            {
                Disconnect();
                delete this;
            }
            return static_cast<ULONG>(Remaining);
        }

        /*
         * Without a routing the request comes from CoreInputView over WNF and goes to the owner. Routed
         * requests name a registered text input host; no host registers with this server, so they end here.
         */
        STDMETHODIMP
        RequestSoftwareKeyboardVisibilityChange(
            _In_ const TIS_ROUTING_INFO *Routing,
            _In_ BOOLEAN Show,
            _In_ ULONG Kind) override
        {
            BOOLEAN Deployed = FALSE;

            if (!Routing)
                return E_INVALIDARG;
            if (Routing->ProcessId || Routing->ViewId)
                return S_OK;
            if (!m_Owner)
                return E_UNEXPECTED;
            return m_Owner->RequestSoftwareKeyboardVisibilityChange(Show, Kind, &Deployed);
        }

        STDMETHODIMP
        Disconnect() override
        {
            MSG Message;

            if (m_Subscription)
            {
                RtlUnsubscribeWnfNotificationWaitForCompletion(m_Subscription);
                m_Subscription = nullptr;
            }

            if (m_Window)
            {
                /* Requests still queued hold a reference each */
                while (PeekMessageW(&Message, m_Window, TisDeferredRequestMessage, TisDeferredRequestMessage, PM_REMOVE))
                    FreeDeferred(reinterpret_cast<TIS_DEFERRED_REQUEST *>(Message.lParam));
                SetWindowLongPtrW(m_Window, GWLP_USERDATA, 0);
                DestroyWindow(m_Window);
                m_Window = nullptr;
            }

            if (m_Owner)
            {
                m_Owner->Release();
                m_Owner = nullptr;
            }
            return S_OK;
        }

    private:
        static BOOL
        RegisterWindowClass(VOID)
        {
            WNDCLASSEXW Class = {};

            Class.cbSize = sizeof(Class);
            Class.lpfnWndProc = WindowProc;
            Class.hInstance = TisInstance;
            Class.lpszClassName = TIS_SERVER_WINDOW_CLASS;
            return RegisterClassExW(&Class) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
        }

        static VOID
        FreeDeferred(
            _In_opt_ TIS_DEFERRED_REQUEST *Deferred)
        {
            if (!Deferred)
                return;
            Deferred->Server->Release();
            HeapFree(GetProcessHeap(), 0, Deferred);
        }

        /* Runs on the notification thread; the work moves to the server thread */
        static LONG
        NTAPI
        RequestCallback(
            _In_ ULONG64 StateName,
            _In_ ULONG ChangeStamp,
            _In_opt_ PVOID TypeId,
            _In_opt_ PVOID Context,
            _In_reads_bytes_opt_(Length) const VOID *Buffer,
            _In_ ULONG Length)
        {
            TisServer *Server = static_cast<TisServer *>(Context);
            TIS_DEFERRED_REQUEST *Deferred;

            UNREFERENCED_PARAMETER(StateName);
            UNREFERENCED_PARAMETER(TypeId);

            if (!ChangeStamp || !Server)
                return 0;
            if (Length != sizeof(TIS_KEYBOARD_REQUEST) || !Buffer)
            {
                OutputDebugStringW(L"TextInputServer: keyboard request of unexpected size\n");
                return 0;
            }

            if (InterlockedExchange(&Server->m_AcceptRequest, TRUE))
            {
                Deferred = static_cast<TIS_DEFERRED_REQUEST *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Deferred)));
                if (!Deferred)
                    return 0;
                Server->AddRef();
                Deferred->Server = Server;
                CopyMemory(&Deferred->Request, Buffer, sizeof(Deferred->Request));
                if (!Server->m_Window ||
                    !PostMessageW(Server->m_Window, TisDeferredRequestMessage, 0, reinterpret_cast<LPARAM>(Deferred)))
                {
                    FreeDeferred(Deferred);
                }
            }
            return 0;
        }

        /* A request counts only for the desktop it was made on */
        VOID
        OnDeferredRequest(
            _In_ const TIS_KEYBOARD_REQUEST &Request)
        {
            TIS_ROUTING_INFO Routing = {};
            WCHAR Desktop[ARRAYSIZE(Request.Desktop)];
            WCHAR Target[ARRAYSIZE(Request.Desktop) + 1];

            CopyMemory(Target, Request.Desktop, sizeof(Request.Desktop));
            Target[ARRAYSIZE(Target) - 1] = UNICODE_NULL;
            TisDesktopUniqueName(L"", Desktop, ARRAYSIZE(Desktop));
            if (lstrcmpW(Desktop, Target) != 0)
                return;

            RequestSoftwareKeyboardVisibilityChange(&Routing, Request.Action == TisActionShow, Request.Kind);
        }

        /* What the keyboard host covers goes out to every CoreInputView on this desktop */
        VOID
        PublishView(
            _In_opt_ const TIS_KEYBOARD_VIEW *Report)
        {
            TIS_KEYBOARD_VIEW View = {};

            if (Report)
            {
                View = *Report;
                if (View.Count > TisMaximumOcclusions)
                    View.Count = TisMaximumOcclusions;
                if (!View.Visible)
                    View.Count = 0;
            }
            m_Sequence += 1;
            View.Sequence = m_Sequence;
            TisDesktopUniqueName(L"", View.Desktop, ARRAYSIZE(View.Desktop));
            RtlPublishWnfStateData(TisKeyboardViewState, nullptr, &View, sizeof(View), nullptr);
        }

        static LRESULT
        CALLBACK
        WindowProc(
            _In_ HWND Window,
            _In_ UINT Message,
            _In_ WPARAM WParam,
            _In_ LPARAM LParam)
        {
            TisServer *Server = reinterpret_cast<TisServer *>(GetWindowLongPtrW(Window, GWLP_USERDATA));

            switch (Message)
            {
                case WM_NCCREATE:
                {
                    const CREATESTRUCTW *Create = reinterpret_cast<const CREATESTRUCTW *>(LParam);

                    SetWindowLongPtrW(Window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(Create->lpCreateParams));
                    break;
                }

                case TisDeferredRequestMessage:
                {
                    TIS_DEFERRED_REQUEST *Deferred = reinterpret_cast<TIS_DEFERRED_REQUEST *>(LParam);

                    if (Deferred && Deferred->Server->m_Owner)
                        Deferred->Server->OnDeferredRequest(Deferred->Request);
                    FreeDeferred(Deferred);
                    return 0;
                }

                case WM_COPYDATA:
                {
                    const COPYDATASTRUCT *Data = reinterpret_cast<const COPYDATASTRUCT *>(LParam);

                    if (!Server || !Data || Data->dwData != TisViewReportData || Data->cbData != sizeof(TIS_KEYBOARD_VIEW) ||
                        !Data->lpData)
                    {
                        return FALSE;
                    }
                    Server->PublishView(static_cast<const TIS_KEYBOARD_VIEW *>(Data->lpData));
                    return TRUE;
                }
            }
            return DefWindowProcW(Window, Message, WParam, LParam);
        }

        LONG m_References = 1;
        ITisServerOwner *m_Owner = nullptr;
        HWND m_Window = nullptr;
        PVOID m_Subscription = nullptr;
        volatile LONG m_AcceptRequest = FALSE;
        ULONG m_Sequence = 0;
    };
}

extern "C"
BOOL
WINAPI
DllMain(
    _In_ HINSTANCE Instance,
    _In_ DWORD Reason,
    _In_opt_ LPVOID Reserved)
{
    UNREFERENCED_PARAMETER(Reserved);

    if (Reason == DLL_PROCESS_ATTACH)
        TisInstance = Instance;
    return TRUE;
}

/*
 * The formatter and message port belong to the CoreMessaging transport, which this server does not use.
 * The server lives on the calling thread, which has to pump messages.
 */
extern "C"
HRESULT
WINAPI
TextInputServerCreate(
    _In_opt_ IUnknown *Formatter,
    _In_opt_ ITisServerOwner *Owner,
    _In_opt_ IUnknown *Port,
    _In_ BOOLEAN Virtualized,
    _Outptr_ ITisServer **Server)
{
    TisServer *Created;
    HRESULT Status;

    UNREFERENCED_PARAMETER(Formatter);
    UNREFERENCED_PARAMETER(Port);
    UNREFERENCED_PARAMETER(Virtualized);

    if (!Server)
        return E_INVALIDARG;
    *Server = nullptr;

    Created = new (std::nothrow) TisServer();
    if (!Created)
        return E_OUTOFMEMORY;

    Status = Created->Initialize(Owner);
    if (FAILED(Status))
    {
        Created->Release();
        return Status;
    }
    *Server = Created;
    return S_OK;
}
