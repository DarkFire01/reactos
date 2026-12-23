/*
 * PROJECT:     ReactOS Immersive Shell Service Provider
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     The immersive shell controller and the shell thread it runs
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "serviceprovider.hpp"

#include <functional>

namespace
{
    /* WNF state the shell publishes once its components are up */
    constexpr ULONGLONG ShellRunningStateName = 0x0D83063EA3BC0875ULL;

    /* REGCLS_AGILE, which the ReactOS headers do not have yet */
    constexpr DWORD RegisterAgile = 0x10;

    typedef HRESULT (WINAPI *PFN_SET_THREAD_DESCRIPTION)(HANDLE Thread, PCWSTR Description);
    typedef LONG (NTAPI *PFN_PUBLISH_WNF_STATE)(ULONGLONG StateName, const VOID *Buffer, ULONG Length, const VOID *TypeId, const VOID *ExplicitScope);

    VOID
    NameShellThread()
    {
        HMODULE Module = GetModuleHandleW(L"kernelbase.dll");
        PFN_SET_THREAD_DESCRIPTION Describe;

        if (!Module)
            Module = GetModuleHandleW(L"kernel32.dll");
        if (!Module)
            return;
        Describe = reinterpret_cast<PFN_SET_THREAD_DESCRIPTION>(GetProcAddress(Module, "SetThreadDescription"));
        if (Describe)
            Describe(GetCurrentThread(), L"Immersive Shell");
    }

    VOID
    PublishShellRunning()
    {
        HMODULE Module = GetModuleHandleW(L"ntdll.dll");
        PFN_PUBLISH_WNF_STATE Publish;

        if (!Module)
            return;
        Publish = reinterpret_cast<PFN_PUBLISH_WNF_STATE>(GetProcAddress(Module, "RtlPublishWnfStateData"));
        if (Publish)
            Publish(ShellRunningStateName, nullptr, 0, nullptr, nullptr);
    }

    struct MtaTask
    {
        std::function<HRESULT()> *Work;
        HRESULT Status;
    };

    DWORD
    WINAPI
    MtaTaskThread(
        _In_ LPVOID Parameter)
    {
        MtaTask *Task = static_cast<MtaTask *>(Parameter);

        Task->Status = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (SUCCEEDED(Task->Status))
        {
            Task->Status = (*Task->Work)();
            CoUninitialize();
        }
        return 0;
    }

    /* Runs work in the process MTA and waits for it, as the class registration must live there */
    HRESULT
    RunOnMta(
        _In_ std::function<HRESULT()> Work)
    {
        MtaTask Task = { &Work, E_FAIL };
        DWORD Index;

        HANDLE Thread = CreateThread(nullptr, 0, MtaTaskThread, &Task, 0, nullptr);
        if (!Thread)
            return HRESULT_FROM_WIN32(GetLastError());
        CoWaitForMultipleHandles(0, INFINITE, 1, &Thread, &Index);
        CloseHandle(Thread);
        return Task.Status;
    }

    class ShellController final : public ish::Object<ShellController, IImmersiveShellController>
    {
    public:
        HRESULT
        Initialize() noexcept
        {
            return S_OK;
        }

        ~ShellController()
        {
            Stop();
        }

        STDMETHODIMP
        Start() override
        {
            const HRESULT Status = StartThread();
            if (FAILED(Status))
                Stop();
            return Status;
        }

        STDMETHODIMP
        Stop() override
        {
            DWORD Index;

            if (m_QuitEvent)
            {
                SetEvent(m_QuitEvent);
                if (m_Thread)
                {
                    HANDLE Stopped = m_StoppedEvent;
                    CoWaitForMultipleHandles(0, INFINITE, 1, &Stopped, &Index);
                    CloseHandle(m_StoppedEvent);
                    m_StoppedEvent = nullptr;

                    HANDLE Thread = m_Thread;
                    CoWaitForMultipleHandles(0, 5000, 1, &Thread, &Index);
                    CloseHandle(m_Thread);
                    m_Thread = nullptr;
                }
                CloseHandle(m_QuitEvent);
                m_QuitEvent = nullptr;
            }
            if (m_StartedEvent)
            {
                CloseHandle(m_StartedEvent);
                m_StartedEvent = nullptr;
            }
            return S_OK;
        }

        STDMETHODIMP
        SetCreationBehavior(
            IImmersiveShellCreationBehavior *Behavior) override
        {
            m_Behavior = Behavior;
            return S_OK;
        }

    private:
        struct Component
        {
            rt::ComPtr<IUnknown> Object;
            GUID ClassId;
        };

        HRESULT
        StartThread() noexcept
        {
            rt::ComPtr<IClassFactory> Existing;
            DWORD ShellProcess = 0;
            HANDLE Waits[2];

            /* The shell runs in the process that owns the desktop's shell window */
            if (!GetWindowThreadProcessId(GetShellWindow(), &ShellProcess) || ShellProcess != GetCurrentProcessId())
                return ISH_E_WRONG_THREAD;

            if (SUCCEEDED(CoGetClassObject(CLSID_ImmersiveShellObject, CLSCTX_LOCAL_SERVER, nullptr, IID_IClassFactory, Existing.PutVoid())))
                return CO_E_ALREADYINITIALIZED;

            m_QuitEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (!m_QuitEvent)
                return HRESULT_FROM_WIN32(GetLastError());
            m_StartedEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (!m_StartedEvent)
                return HRESULT_FROM_WIN32(GetLastError());
            m_StoppedEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (!m_StoppedEvent)
                return HRESULT_FROM_WIN32(GetLastError());

            m_Thread = CreateThread(nullptr, 0, ShellThread, this, 0, nullptr);
            if (!m_Thread)
                return HRESULT_FROM_WIN32(GetLastError());

            Waits[0] = m_Thread;
            Waits[1] = m_StartedEvent;
            if (WaitForMultipleObjects(2, Waits, FALSE, INFINITE) >= WAIT_OBJECT_0 + 2)
                return E_FAIL;
            return m_ThreadStatus;
        }

        static
        DWORD
        WINAPI
        ShellThread(
            _In_ LPVOID Parameter)
        {
            ShellController *Self = static_cast<ShellController *>(Parameter);

            NameShellThread();
            Self->m_ThreadStatus = Self->RunShell();
            return 0;
        }

        HRESULT
        RunShell() noexcept
        {
            CO_MTA_USAGE_COOKIE MtaCookie = nullptr;
            rt::ComPtr<ImmersiveShell> Shell;
            DWORD ClassCookie = 0;
            HRESULT Status;

            if (!m_Behavior)
                return E_UNEXPECTED;

            Status = CoIncrementMTAUsage(&MtaCookie);
            if (FAILED(Status))
                return Status;

            Status = m_Behavior->OnImmersiveShellThreadStart();
            if (FAILED(Status))
            {
                CoDecrementMTAUsage(MtaCookie);
                return Status;
            }

            Status = RunOnMta([&]() -> HRESULT {
                Shell = rt::Adopt(new (std::nothrow) ImmersiveShell());
                if (!Shell)
                    return E_OUTOFMEMORY;
                rt::ComPtr<ShellClassObject> ClassObject = rt::Adopt(new (std::nothrow) ShellClassObject(Shell.Get()));
                if (!ClassObject)
                    return E_OUTOFMEMORY;
                return CoRegisterClassObject(CLSID_ImmersiveShellObject, ClassObject->Identity(), CLSCTX_LOCAL_SERVER,
                                             REGCLS_MULTIPLEUSE | RegisterAgile, &ClassCookie);
            });
            if (SUCCEEDED(Status))
            {
                m_Shell = Shell;
                m_Shell->SetBehavior(m_Behavior.Get());
                Status = PublishQueue();
            }
            if (SUCCEEDED(Status))
                Status = CreateComponents();

            if (SUCCEEDED(Status))
            {
                m_Behavior->OnImmersiveShellCreated(static_cast<IServiceProvider *>(m_Shell.Get()));
                SetEvent(m_StartedEvent);
                PublishShellRunning();
                RunMessageLoop();

                if (m_QueueController)
                {
                    rt::ComPtr<ABI::Windows::Foundation::IAsyncAction> Shutdown;
                    m_QueueController->ShutdownQueueAsync(Shutdown.Put());
                    m_QueueController.Reset();
                }
                CleanupComponents();
            }
            else
            {
                m_QueueController.Reset();
            }

            m_Shell.Reset();
            Shell.Reset();
            if (ClassCookie)
            {
                RunOnMta([ClassCookie]() -> HRESULT {
                    return CoRevokeClassObject(ClassCookie);
                });
            }
            if (SUCCEEDED(Status))
            {
                m_Behavior->OnImmersiveShellThreadStop();
                SetEvent(m_StoppedEvent);
            }
            CoDecrementMTAUsage(MtaCookie);
            return Status;
        }

        HRESULT
        PublishQueue() noexcept
        {
            rt::ComPtr<wsys::IDispatcherQueue> Queue;
            rt::ComPtr<QueueServiceProvider> Provider;
            DispatcherQueueOptions Options;
            DWORD Cookie;
            HRESULT Status;

            Options.dwSize = sizeof(Options);
            Options.threadType = DQTYPE_THREAD_CURRENT;
            Options.apartmentType = DQTAT_COM_STA;
            Status = CreateDispatcherQueueController(Options, m_QueueController.Put());
            if (FAILED(Status))
                return Status;
            Status = m_QueueController->get_DispatcherQueue(Queue.Put());
            if (FAILED(Status))
                return Status;

            Provider = rt::Adopt(new (std::nothrow) QueueServiceProvider(Queue.Get()));
            if (!Provider)
                return E_OUTOFMEMORY;
            return m_Shell->ProfferService(SID_ShellDispatcherQueue, Provider.Get(), &Cookie);
        }

        /* A component that fails stops the ones after it, and the shell does not start */
        HRESULT
        CreateComponents() noexcept
        {
            IServiceProvider *Services = static_cast<IServiceProvider *>(m_Shell.Get());
            IProfferService *Proffer = static_cast<IProfferService *>(m_Shell.Get());
            UINT Count = 0;
            HRESULT Status;

            Status = m_Behavior->GetMaximumComponentCount(&Count);
            if (FAILED(Status))
                return Status;

            try
            {
                m_Components.reserve(Count);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }

            /* Every component offers its services before any of them looks one up */
            for (UINT Index = 0; Index < Count && SUCCEEDED(Status); Index++)
            {
                rt::ComPtr<IImmersiveShellComponent> Part;
                rt::ComPtr<IUnknown> Object;
                BOOL Create = FALSE;
                GUID ClassId;

                Status = m_Behavior->ShouldCreateComponent(Index, &Create, &ClassId);
                if (FAILED(Status) || !Create)
                    continue;
                Status = m_Behavior->CreateComponent(Index, IID_IUnknown, Object.PutVoid());
                if (FAILED(Status))
                    continue;
                if (SUCCEEDED(Object.As(Part)))
                    Status = Part->PublishServices(Services, Proffer);
                if (SUCCEEDED(Status))
                    m_Components.push_back({ Object, ClassId });
            }

            for (Component &Item : m_Components)
            {
                rt::ComPtr<IImmersiveShellComponent> Part;
                rt::ComPtr<IObjectWithSite> Sited;

                if (FAILED(Status))
                    break;
                if (SUCCEEDED(Item.Object.As(Part)))
                    Status = Part->SubscribeToServices(Services);
                if (SUCCEEDED(Status) && SUCCEEDED(Item.Object.As(Sited)))
                    Status = Sited->SetSite(Services);
            }

            for (Component &Item : m_Components)
            {
                rt::ComPtr<IImmersiveShellComponent> Part;

                if (FAILED(Status))
                    break;
                if (SUCCEEDED(Item.Object.As(Part)))
                    Status = Part->PerformDelayedInitialization();
            }

            if (FAILED(Status))
                CleanupComponents();
            return Status;
        }

        VOID
        CleanupComponents() noexcept
        {
            IServiceProvider *Services = static_cast<IServiceProvider *>(m_Shell.Get());
            IProfferService *Proffer = static_cast<IProfferService *>(m_Shell.Get());

            for (Component &Item : m_Components)
            {
                rt::ComPtr<IImmersiveShellComponent> Part;
                if (SUCCEEDED(Item.Object.As(Part)))
                    Part->UnsubscribeFromServices(Services);
            }
            for (Component &Item : m_Components)
            {
                rt::ComPtr<IImmersiveShellComponent> Part;
                rt::ComPtr<IObjectWithSite> Sited;

                if (SUCCEEDED(Item.Object.As(Part)))
                    Part->ShutdownServices(Proffer);
                if (SUCCEEDED(Item.Object.As(Sited)))
                    Sited->SetSite(nullptr);
            }
            m_Components.clear();
        }

        VOID
        RunMessageLoop() noexcept
        {
            for (;;)
            {
                const DWORD Wait = MsgWaitForMultipleObjectsEx(1, &m_QuitEvent, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE | MWMO_ALERTABLE);
                MSG Message;

                if (Wait == WAIT_OBJECT_0 || Wait == WAIT_FAILED)
                    break;
                while (PeekMessageW(&Message, nullptr, 0, 0, PM_REMOVE))
                {
                    TranslateMessage(&Message);
                    DispatchMessageW(&Message);
                }
            }
        }

        rt::ComPtr<IImmersiveShellCreationBehavior> m_Behavior;
        rt::ComPtr<ImmersiveShell> m_Shell;
        rt::ComPtr<wsys::IDispatcherQueueController> m_QueueController;
        std::vector<Component> m_Components;
        HANDLE m_QuitEvent = nullptr;
        HANDLE m_StartedEvent = nullptr;
        HANDLE m_StoppedEvent = nullptr;
        HANDLE m_Thread = nullptr;
        HRESULT m_ThreadStatus = S_OK;
    };
}

HRESULT
CreateShellController(
    _In_ REFIID Iid,
    _Outptr_ void **Result) noexcept
{
    return ish::CreateInstanceOf<ShellController>(Iid, Result);
}
