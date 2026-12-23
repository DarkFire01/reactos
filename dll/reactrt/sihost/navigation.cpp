/*
 * PROJECT:     ReactOS Shell Infrastructure Host
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     The navigation server component, which runs the CoreUI navigation message server
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "component.hpp"

#include <sddl.h>

namespace
{
    constexpr WCHAR StartedEventName[] = L"NavigationServer Started";
    constexpr WCHAR StopEventName[] = L"Stop NavigationServer";
    constexpr WCHAR EventSecurity[] = L"D:(A;;GA;;;SY)(A;;0x001F0003;;;WD)(A;;0x001F0003;;;AC)";

    typedef HRESULT (WINAPI *PFN_CORE_UI_CREATE)(IUnknown **Object);

    /* The CoreUI server object; the third slot serves until the stop event is set */
    struct __declspec(novtable) ICoreUIServerRunner : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Serve(PCWSTR StartedEvent, PCWSTR StopEvent) = 0;
    };

    PFN_CORE_UI_CREATE
    WINAPI
    FindCoreUIExport(
        _In_ PCWSTR Module,
        _In_ PCSTR Name)
    {
        HMODULE Handle = LoadLibraryW(Module);

        if (!Handle)
            return nullptr;
        return reinterpret_cast<PFN_CORE_UI_CREATE>(GetProcAddress(Handle, Name));
    }

    class NavigationServerComponent final : public si::Component<NavigationServerComponent>
    {
    public:
        ~NavigationServerComponent()
        {
            if (m_Thread)
                CloseHandle(m_Thread);
            if (m_StopEvent)
                CloseHandle(m_StopEvent);
            if (m_StartedEvent)
                CloseHandle(m_StartedEvent);
        }

        HRESULT
        Initialize() noexcept
        {
            return AddService(SID_NavigationMessageSession);
        }

    protected:
        /* Starts the server thread and waits until the server is up or the thread gave up */
        HRESULT
        OnPublish(
            _In_ IServiceProvider *Host,
            _In_ IProfferService *Proffer) noexcept override
        {
            PSECURITY_DESCRIPTOR Descriptor = nullptr;
            SECURITY_ATTRIBUTES Attributes = {};
            HRESULT Status;
            HANDLE Waits[2];

            UNREFERENCED_PARAMETER(Host);
            UNREFERENCED_PARAMETER(Proffer);

            if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(EventSecurity, SDDL_REVISION_1, &Descriptor, nullptr))
                return HRESULT_FROM_WIN32(GetLastError());
            Attributes.nLength = sizeof(Attributes);
            Attributes.lpSecurityDescriptor = Descriptor;

            do
            {
                m_StartedEvent = CreateEventW(&Attributes, TRUE, FALSE, StartedEventName);
                if (!m_StartedEvent)
                {
                    Status = HRESULT_FROM_WIN32(GetLastError());
                    break;
                }
                m_StopEvent = CreateEventW(&Attributes, TRUE, FALSE, StopEventName);
                if (!m_StopEvent)
                {
                    Status = HRESULT_FROM_WIN32(GetLastError());
                    break;
                }
                m_Thread = CreateThread(nullptr, 0, ServerThread, this, 0, nullptr);
                if (!m_Thread)
                {
                    Status = HRESULT_FROM_WIN32(GetLastError());
                    break;
                }

                Waits[0] = m_StartedEvent;
                Waits[1] = m_Thread;
                Status = WaitForMultipleObjects(2, Waits, FALSE, INFINITE) == WAIT_OBJECT_0 ? S_OK : m_ServerStatus;
            } while (false);

            LocalFree(Descriptor);
            return Status;
        }

        HRESULT
        OnShutdown(
            _In_ IProfferService *Proffer) noexcept override
        {
            UNREFERENCED_PARAMETER(Proffer);
            if (m_StopEvent)
                SetEvent(m_StopEvent);
            if (m_Thread)
                WaitForSingleObject(m_Thread, INFINITE);
            return S_OK;
        }

        HRESULT
        OnQueryService(
            _In_ REFGUID Id,
            _In_ REFIID Iid,
            _Outptr_ void **Result) noexcept override
        {
            *Result = nullptr;
            if (!IsEqualGUID(Id, SID_NavigationMessageSession))
                return E_NOINTERFACE;
            if (!m_Session)
                return E_UNEXPECTED;
            return m_Session->QueryInterface(Iid, Result);
        }

    private:
        static DWORD
        WINAPI
        ServerThread(
            _In_ LPVOID Parameter)
        {
            NavigationServerComponent *Self = static_cast<NavigationServerComponent *>(Parameter);

            Self->m_ServerStatus = Self->Serve();
            return 0;
        }

        HRESULT
        Serve() noexcept
        {
            PFN_CORE_UI_CREATE CreateSession = FindCoreUIExport(L"coremessaging.dll", "CoreUICreate");
            PFN_CORE_UI_CREATE CreateFactory = FindCoreUIExport(L"CoreUIComponents.dll", "CoreUIFactoryCreate");
            PFN_CORE_UI_CREATE CreateServer = FindCoreUIExport(L"CoreUIComponents.dll", "CoreUIServerCreate");
            rt::ComPtr<IUnknown> Factory;
            rt::ComPtr<IUnknown> Server;

            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
            if (!CreateSession || !CreateFactory || !CreateServer)
                return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);

            HRESULT Status = CreateSession(m_Session.Put());
            if (SUCCEEDED(Status))
                Status = CreateFactory(Factory.Put());
            if (SUCCEEDED(Status))
                Status = CreateServer(Server.Put());
            if (FAILED(Status))
                return Status;
            return static_cast<ICoreUIServerRunner *>(Server.Get())->Serve(StartedEventName, StopEventName);
        }

        rt::ComPtr<IUnknown> m_Session;
        HANDLE m_StartedEvent = nullptr;
        HANDLE m_StopEvent = nullptr;
        HANDLE m_Thread = nullptr;
        HRESULT m_ServerStatus = E_FAIL;
    };
}

HRESULT
WINAPI
si::CreateNavigationServerComponent(
    _In_ REFIID Iid,
    _Outptr_ void **Component)
{
    return ish::CreateInstanceOf<NavigationServerComponent>(Iid, Component);
}

/* ReactOS only: the CoreUI navigation server is not implemented yet, so the component is skipped */
bool
si::NavigationServerAvailable() noexcept
{
    static std::atomic<int> Known{ -1 };
    int Value = Known.load();

    if (Value < 0)
    {
        PFN_CORE_UI_CREATE CreateServer = FindCoreUIExport(L"CoreUIComponents.dll", "CoreUIServerCreate");
        rt::ComPtr<IUnknown> Server;

        Value = CreateServer && SUCCEEDED(CreateServer(Server.Put())) && Server ? 1 : 0;
        Known.store(Value);
    }
    return Value != 0;
}
