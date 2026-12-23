/*
 * PROJECT:     ReactOS Shell Infrastructure Host
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Window management component and the component UI broker CoreWindow sites use
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "component.hpp"

#include <map>
#include <memory>
#include <rpcdcep.h>

/*
 * Windows ships this component (f557fea8) in windowmanagement.dll. This one keeps the app views, the
 * component and host relationships with their view events, and the state hosts set on their components.
 */

namespace
{
    /* Windows.Foundation.Rect */
    struct ViewRect
    {
        FLOAT X;
        FLOAT Y;
        FLOAT Width;
        FLOAT Height;
    };

    /* Windows.Foundation.EventHandler<bool> */
    struct __declspec(uuid("6ea71ff9-100d-54c3-bb4a-6922523cf9a9")) __declspec(novtable) IBoolEventHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(IInspectable *Sender, boolean Value) = 0;
    };

    /* The broker a CoreWindow site and its host drive a hosted component's view through */
    struct __declspec(uuid("1f79f7de-20bf-4591-930a-d490b78fb09f")) __declspec(novtable) IComponentViewBroker : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Show(UINT32 ViewId) = 0;
        virtual HRESULT STDMETHODCALLTYPE Hide(UINT32 ViewId) = 0;
        virtual HRESULT STDMETHODCALLTYPE Close(UINT32 ViewId) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetSize(UINT32 ViewId, FLOAT Width, FLOAT Height) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetScreenBounds(UINT32 ViewId, ViewRect Bounds) = 0;
        virtual HRESULT STDMETHODCALLTYPE RequestActivation(UINT32 ViewId) = 0;
        virtual HRESULT STDMETHODCALLTYPE RequestBack(UINT32 ViewId, IBoolEventHandler *Handler) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetSuspendable(UINT32 ViewId, boolean Suspendable) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetHostViewId(UINT32 ViewId, UINT32 *HostViewId) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetPointerActivationPolicy(UINT32 ViewId, INT32 Policy) = 0;
        virtual HRESULT STDMETHODCALLTYPE Remove(UINT32 ViewId) = 0;
        virtual HRESULT STDMETHODCALLTYPE RegisterForHost(UINT32 ViewId, UINT32 HostViewId, UINT32 HostProcessId) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetModalDialogEnabled(UINT32 ViewId, boolean Enabled) = 0;
        virtual HRESULT STDMETHODCALLTYPE ConfigureHostRights(UINT32 ViewId, UINT32 Granted, UINT32 Revoked) = 0;
        virtual HRESULT STDMETHODCALLTYPE TakeFocus(UINT32 ViewId) = 0;
        virtual HRESULT STDMETHODCALLTYPE TakeHostActivity(UINT32 ProcessId) = 0;
        virtual HRESULT STDMETHODCALLTYPE ReleaseHostActivity(UINT32 ProcessId) = 0;
        virtual HRESULT STDMETHODCALLTYPE TakeHostActivityByView(UINT32 ViewId) = 0;
        virtual HRESULT STDMETHODCALLTYPE ReleaseHostActivityByView(UINT32 ViewId) = 0;
    };

    struct __declspec(uuid("a0f8891c-f94b-47eb-8435-f2c9fbe28535")) __declspec(novtable) IComponentViewIslands : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetIslandTransformsMode(UINT32 ViewId, INT32 *Mode) = 0;
    };

    /* The ready, closed and modal dialog events of a component's view */
    struct __declspec(uuid("c627f5bc-391f-403b-9af5-7f749012fddb")) __declspec(novtable) IComponentViewEvents : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE GetViewEventHandle(UINT32 ViewId, INT32 Kind, HANDLE *Event) = 0;
        virtual HRESULT STDMETHODCALLTYPE Unused(UINT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetComponentEventHandles(UINT32 ViewId, ULONG Count, HANDLE *Events) = 0;
    };

    /* What a navigation message session answers; CoreMessaging's IMessageSession */
    constexpr GUID IID_NavigationSession = { 0x4b2edab9, 0x129b, 0x4733, { 0xbe, 0x15, 0x35, 0x68, 0x53, 0xd5, 0x5a, 0xce } };

    constexpr HRESULT ViewNotFound = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    constexpr HRESULT ViewInvalidState = HRESULT_FROM_WIN32(ERROR_INVALID_STATE);
    constexpr WCHAR BrokerClassName[] = L"Windows.Internal.OneCore.ViewEventHandlers.CoreCUIBroker";

    /* Component state flags */
    constexpr DWORD ComponentShown = 0x1;
    constexpr DWORD ComponentDetached = 0x4;

    /* What a host may hold before more registrations are refused, and the plain codes Windows returns */
    constexpr size_t MaxComponentsPerHost = 0xFFFF;
    constexpr HRESULT HostFull = static_cast<HRESULT>(ERROR_OUT_OF_STRUCTURES);
    constexpr HRESULT AlreadyRegistered = static_cast<HRESULT>(ERROR_ALREADY_INITIALIZED);

    constexpr ULONG ViewEventCount = 3;

    enum class HostKind
    {
        View,
        Process
    };

    /* A component is hosted by a view, or by a process without one */
    struct HostIdentity
    {
        HostKind Kind = HostKind::Process;
        UINT32 ViewId = 0;
        DWORD ProcessId = 0;
    };

    /* An app view of the session's window model */
    struct AppViewInfo
    {
        DWORD ProcessId = 0;
        DWORD ThreadId = 0;
        HWND Window = nullptr;
        UINT32 ParentViewId = 0;
        bool Main = false;
        bool TopLevel = true;
    };

    struct ComponentRecord
    {
        ComponentRecord() = default;
        ComponentRecord(const ComponentRecord &) = delete;
        ComponentRecord &operator=(const ComponentRecord &) = delete;

        ~ComponentRecord()
        {
            for (HANDLE Event : Events)
            {
                if (Event)
                    CloseHandle(Event);
            }
        }

        HostIdentity Host;
        DWORD Flags = 0;
        FLOAT Width = 0;
        FLOAT Height = 0;
        ViewRect ScreenBounds = {};
        boolean Suspendable = FALSE;
        boolean ModalDialogEnabled = FALSE;
        INT32 PointerPolicy = 0;
        UINT32 HostRights = 0;
        HANDLE Events[ViewEventCount] = {};
    };

    /* Copies an event into the process that asked for it, as system handle marshaling would */
    HRESULT
    WINAPI
    HandOutEvent(
        _In_ HANDLE Source,
        _In_ DWORD ProcessId,
        _Out_ HANDLE *Copy)
    {
        HANDLE Target = GetCurrentProcess();
        HRESULT Status = S_OK;

        *Copy = nullptr;
        if (ProcessId != GetCurrentProcessId())
        {
            Target = OpenProcess(PROCESS_DUP_HANDLE, FALSE, ProcessId);
            if (!Target)
                return HRESULT_FROM_WIN32(GetLastError());
        }
        if (!DuplicateHandle(GetCurrentProcess(), Source, Target, Copy, 0, FALSE, DUPLICATE_SAME_ACCESS))
            Status = HRESULT_FROM_WIN32(GetLastError());
        if (Target != GetCurrentProcess())
            CloseHandle(Target);
        return Status;
    }

    /* The app views, the components with their hosts, and host activity counts */
    class WindowModel
    {
    public:
        HRESULT
        AddAppView(
            _In_ UINT32 ViewId,
            _In_ const AppViewInfo &Info) noexcept
        {
            std::unique_lock Lock(m_Lock);
            try
            {
                m_Views[ViewId] = Info;
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        VOID
        RemoveAppView(
            _In_ UINT32 ViewId) noexcept
        {
            std::unique_lock Lock(m_Lock);
            m_Views.erase(ViewId);
        }

        /* Registers a component with its host, replacing a registration to another host view */
        HRESULT
        Register(
            _In_ UINT32 ViewId,
            _In_ UINT32 HostViewId,
            _In_ DWORD HostProcessId) noexcept
        {
            std::unique_lock Lock(m_Lock);
            auto Found = m_Components.find(ViewId);

            if (Found != m_Components.end())
            {
                if (Found->second->Host.ViewId == HostViewId)
                {
                    Found->second->Flags &= ~ComponentDetached;
                    return S_OK;
                }
                m_Components.erase(Found);
            }
            return Attach(ViewId, HostViewId, HostProcessId, false);
        }

        /* A removed component moves to its host process's main view, hidden and detached */
        HRESULT
        Remove(
            _In_ UINT32 ViewId) noexcept
        {
            std::unique_lock Lock(m_Lock);
            auto Found = m_Components.find(ViewId);

            if (Found == m_Components.end())
                return ViewNotFound;

            const HostIdentity Host = Found->second->Host;
            const UINT32 MainView = MainViewOf(Host.ProcessId);
            if (Host.Kind != HostKind::View || MainView == Host.ViewId)
            {
                Found->second->Flags |= ComponentDetached;
                return S_OK;
            }
            m_Components.erase(Found);
            return Attach(ViewId, MainView, Host.ProcessId, true);
        }

        bool
        IsHostOf(
            _In_ DWORD ProcessId,
            _In_ UINT32 ViewId) noexcept
        {
            std::shared_lock Lock(m_Lock);
            auto Found = m_Components.find(ViewId);

            return Found != m_Components.end() && Found->second->Host.ProcessId == ProcessId;
        }

        template <class Change>
        HRESULT
        Update(
            _In_ UINT32 ViewId,
            _In_ Change Apply) noexcept
        {
            std::unique_lock Lock(m_Lock);
            auto Found = m_Components.find(ViewId);

            if (Found == m_Components.end())
                return ViewNotFound;
            Apply(*Found->second);
            return S_OK;
        }

        HRESULT
        GetEvent(
            _In_ UINT32 ViewId,
            _In_ ULONG Kind,
            _In_ DWORD ProcessId,
            _Out_ HANDLE *Event) noexcept
        {
            std::shared_lock Lock(m_Lock);
            auto Found = m_Components.find(ViewId);

            *Event = nullptr;
            if (Found == m_Components.end() || Kind >= ViewEventCount)
                return ViewNotFound;
            return HandOutEvent(Found->second->Events[Kind], ProcessId, Event);
        }

        HRESULT
        GetEvents(
            _In_ UINT32 ViewId,
            _In_ DWORD ProcessId,
            _Out_writes_(ViewEventCount) HANDLE *Events) noexcept
        {
            HANDLE Copies[ViewEventCount] = {};
            HRESULT Status = S_OK;

            std::shared_lock Lock(m_Lock);
            auto Found = m_Components.find(ViewId);
            if (Found == m_Components.end())
                return ViewNotFound;

            for (ULONG Index = 0; Index < ViewEventCount && SUCCEEDED(Status); Index++)
                Status = HandOutEvent(Found->second->Events[Index], ProcessId, &Copies[Index]);
            if (FAILED(Status))
            {
                /* Copies made in another process are left to it */
                if (ProcessId == GetCurrentProcessId())
                {
                    for (HANDLE Copy : Copies)
                    {
                        if (Copy)
                            CloseHandle(Copy);
                    }
                }
                return Status;
            }
            memcpy(Events, Copies, sizeof(Copies));
            return S_OK;
        }

        HRESULT
        AdjustActivity(
            _In_ DWORD ProcessId,
            _In_ bool Take) noexcept
        {
            std::unique_lock Lock(m_Lock);
            try
            {
                ULONG &Count = m_Activity[ProcessId];
                if (Take)
                {
                    Count++;
                }
                else if (Count)
                {
                    Count -= 1;
                    if (!Count)
                        m_Activity.erase(ProcessId);
                }
                else
                {
                    m_Activity.erase(ProcessId);
                    return ViewInvalidState;
                }
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

    private:
        /* The main app view of a process, or 0 when it has none */
        UINT32
        MainViewOf(
            _In_ DWORD ProcessId) const noexcept
        {
            for (const auto &Entry : m_Views)
            {
                if (Entry.second.ProcessId == ProcessId && Entry.second.Main)
                    return Entry.first;
            }
            return 0;
        }

        bool
        IsTopLevel(
            _In_ UINT32 ViewId) const noexcept
        {
            auto Found = m_Views.find(ViewId);

            return Found == m_Views.end() || Found->second.TopLevel;
        }

        size_t
        CountForHost(
            _In_ const HostIdentity &Host) const noexcept
        {
            size_t Count = 0;

            for (const auto &Entry : m_Components)
            {
                const HostIdentity &Other = Entry.second->Host;
                if (Other.Kind == Host.Kind && Other.ViewId == Host.ViewId && Other.ProcessId == Host.ProcessId)
                    Count++;
            }
            return Count;
        }

        /* Takes the lock held; a host view of 0 means the process's main view */
        HRESULT
        Attach(
            _In_ UINT32 ViewId,
            _In_ UINT32 HostViewId,
            _In_ DWORD HostProcessId,
            _In_ bool Detached) noexcept
        {
            std::unique_ptr<ComponentRecord> Record;
            HostIdentity Host;

            if (!HostViewId)
                HostViewId = MainViewOf(HostProcessId);
            Host.Kind = HostViewId ? HostKind::View : HostKind::Process;
            Host.ViewId = HostViewId;
            Host.ProcessId = HostProcessId;

            if (CountForHost(Host) >= MaxComponentsPerHost)
                return HostFull;
            if (m_Components.count(ViewId))
            {
                if (!IsTopLevel(ViewId))
                    return AlreadyRegistered;
                m_Components.erase(ViewId);
            }

            Record.reset(new (std::nothrow) ComponentRecord());
            if (!Record)
                return E_OUTOFMEMORY;
            for (HANDLE &Event : Record->Events)
            {
                Event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
                if (!Event)
                    return HRESULT_FROM_WIN32(GetLastError());
            }
            Record->Host = Host;
            Record->Flags = Detached ? ComponentDetached : ComponentShown;

            try
            {
                m_Components.emplace(ViewId, std::move(Record));
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        std::shared_mutex m_Lock;
        std::map<UINT32, AppViewInfo> m_Views;
        std::map<UINT32, std::unique_ptr<ComponentRecord>> m_Components;
        std::map<DWORD, ULONG> m_Activity;
    };

    class ComponentViewBroker final
        : public ish::Object<ComponentViewBroker, IComponentViewBroker, IComponentViewEvents, IComponentViewIslands>
    {
    public:
        explicit ComponentViewBroker(
            _In_ std::shared_ptr<WindowModel> Model) noexcept
            : m_Model(std::move(Model))
        {
        }

        HRESULT
        QueryExtra(
            _In_ REFIID Iid,
            _Outptr_ void **Result) noexcept
        {
            if (!IsEqualIID(Iid, __uuidof(IInspectable)))
                return E_NOINTERFACE;
            *Result = static_cast<IComponentViewBroker *>(this);
            return S_OK;
        }

        STDMETHODIMP
        GetIids(
            ULONG *Count,
            IID **Iids) override
        {
            static const IID Implemented[] = { __uuidof(IComponentViewBroker), __uuidof(IComponentViewEvents), __uuidof(IComponentViewIslands) };

            if (!Count || !Iids)
                return E_POINTER;
            *Count = 0;
            *Iids = static_cast<IID *>(CoTaskMemAlloc(sizeof(Implemented)));
            if (!*Iids)
                return E_OUTOFMEMORY;
            memcpy(*Iids, Implemented, sizeof(Implemented));
            *Count = ARRAYSIZE(Implemented);
            return S_OK;
        }

        STDMETHODIMP
        GetRuntimeClassName(
            HSTRING *Name) override
        {
            if (!Name)
                return E_POINTER;
            *Name = nullptr;
            return WindowsCreateString(BrokerClassName, ARRAYSIZE(BrokerClassName) - 1, Name);
        }

        STDMETHODIMP
        GetTrustLevel(
            TrustLevel *Level) override
        {
            if (!Level)
                return E_POINTER;
            *Level = BaseTrust;
            return S_OK;
        }

        STDMETHODIMP
        Show(
            UINT32 ViewId) override
        {
            return ForHost(ViewId, [&] { return Change(ViewId, [](ComponentRecord &Record) { Record.Flags |= ComponentShown; }); });
        }

        STDMETHODIMP
        Hide(
            UINT32 ViewId) override
        {
            return ForHost(ViewId, [&] { return Change(ViewId, [](ComponentRecord &Record) { Record.Flags &= ~ComponentShown; }); });
        }

        /* Windows closes the component's view tree; without one the view is only hidden */
        STDMETHODIMP
        Close(
            UINT32 ViewId) override
        {
            return ForHost(ViewId, [&] { return Change(ViewId, [](ComponentRecord &Record) { Record.Flags &= ~ComponentShown; }); });
        }

        STDMETHODIMP
        SetSize(
            UINT32 ViewId,
            FLOAT Width,
            FLOAT Height) override
        {
            return ForHost(ViewId, [&] {
                return Change(ViewId, [&](ComponentRecord &Record) {
                    Record.Width = Width;
                    Record.Height = Height;
                });
            });
        }

        STDMETHODIMP
        SetScreenBounds(
            UINT32 ViewId,
            ViewRect Bounds) override
        {
            return ForHost(ViewId, [&] { return Change(ViewId, [&](ComponentRecord &Record) { Record.ScreenBounds = Bounds; }); });
        }

        /* Not checked against the host; a component that cannot be activated now is not an error */
        STDMETHODIMP
        RequestActivation(
            UINT32 ViewId) override
        {
            const HRESULT Status = Change(ViewId, [](ComponentRecord &Record) { UNREFERENCED_PARAMETER(Record); });
            return Status == ViewInvalidState ? S_OK : Status;
        }

        /* Without an app view back stack nothing handles the request */
        STDMETHODIMP
        RequestBack(
            UINT32 ViewId,
            IBoolEventHandler *Handler) override
        {
            return ForHost(ViewId, [&]() -> HRESULT {
                const HRESULT Status = Change(ViewId, [](ComponentRecord &Record) { UNREFERENCED_PARAMETER(Record); });
                if (FAILED(Status))
                    return Status;
                if (Handler)
                    Handler->Invoke(nullptr, FALSE);
                return S_OK;
            });
        }

        STDMETHODIMP
        SetSuspendable(
            UINT32 ViewId,
            boolean Suspendable) override
        {
            return ForHost(ViewId, [&] { return Change(ViewId, [&](ComponentRecord &Record) { Record.Suspendable = Suspendable; }); });
        }

        STDMETHODIMP
        GetHostViewId(
            UINT32 ViewId,
            UINT32 *HostViewId) override
        {
            if (!HostViewId)
                return E_INVALIDARG;
            *HostViewId = 0;
            return Change(ViewId, [&](ComponentRecord &Record) { *HostViewId = Record.Host.ViewId; });
        }

        STDMETHODIMP
        SetPointerActivationPolicy(
            UINT32 ViewId,
            INT32 Policy) override
        {
            return ForHost(ViewId, [&] { return Change(ViewId, [&](ComponentRecord &Record) { Record.PointerPolicy = Policy; }); });
        }

        STDMETHODIMP
        Remove(
            UINT32 ViewId) override
        {
            return ForHost(ViewId, [&] { return m_Model->Remove(ViewId); });
        }

        STDMETHODIMP
        RegisterForHost(
            UINT32 ViewId,
            UINT32 HostViewId,
            UINT32 HostProcessId) override
        {
            return m_Model->Register(ViewId, HostViewId, HostProcessId);
        }

        STDMETHODIMP
        SetModalDialogEnabled(
            UINT32 ViewId,
            boolean Enabled) override
        {
            return ForHost(ViewId, [&] { return Change(ViewId, [&](ComponentRecord &Record) { Record.ModalDialogEnabled = Enabled; }); });
        }

        STDMETHODIMP
        ConfigureHostRights(
            UINT32 ViewId,
            UINT32 Granted,
            UINT32 Revoked) override
        {
            return Change(ViewId, [&](ComponentRecord &Record) { Record.HostRights = (Record.HostRights | Granted) & ~Revoked; });
        }

        STDMETHODIMP
        TakeFocus(
            UINT32 ViewId) override
        {
            return Change(ViewId, [](ComponentRecord &Record) { UNREFERENCED_PARAMETER(Record); });
        }

        STDMETHODIMP
        TakeHostActivity(
            UINT32 ProcessId) override
        {
            return m_Model->AdjustActivity(ProcessId, true);
        }

        STDMETHODIMP
        ReleaseHostActivity(
            UINT32 ProcessId) override
        {
            return m_Model->AdjustActivity(ProcessId, false);
        }

        STDMETHODIMP
        TakeHostActivityByView(
            UINT32 ViewId) override
        {
            return AdjustActivityOfView(ViewId, true);
        }

        STDMETHODIMP
        ReleaseHostActivityByView(
            UINT32 ViewId) override
        {
            return AdjustActivityOfView(ViewId, false);
        }

        /* Events go to the registered host only */
        STDMETHODIMP
        GetViewEventHandle(
            UINT32 ViewId,
            INT32 Kind,
            HANDLE *Event) override
        {
            if (!Event)
                return E_POINTER;
            *Event = nullptr;
            return ForHostProcess(ViewId, [&](DWORD Caller) { return m_Model->GetEvent(ViewId, static_cast<ULONG>(Kind), Caller, Event); });
        }

        STDMETHODIMP
        Unused(
            UINT32 Value) override
        {
            UNREFERENCED_PARAMETER(Value);
            return E_NOTIMPL;
        }

        STDMETHODIMP
        GetComponentEventHandles(
            UINT32 ViewId,
            ULONG Count,
            HANDLE *Events) override
        {
            return ForHostProcess(ViewId, [&](DWORD Caller) -> HRESULT {
                if (Count != ViewEventCount)
                    return E_INVALIDARG;
                return m_Model->GetEvents(ViewId, Caller, Events);
            });
        }

        /* Views without an island model report no transforms */
        STDMETHODIMP
        GetIslandTransformsMode(
            UINT32 ViewId,
            INT32 *Mode) override
        {
            if (!Mode)
                return E_POINTER;
            *Mode = 0;
            return ForHost(ViewId, [&] { return Change(ViewId, [](ComponentRecord &Record) { UNREFERENCED_PARAMETER(Record); }); });
        }

    private:
        /* Only the process registered as the component's host may drive it */
        template <class Action>
        HRESULT
        ForHostProcess(
            _In_ UINT32 ViewId,
            _In_ Action Run) noexcept
        {
            DWORD Caller = 0;

            const HRESULT Status = si::GetCallingProcessId(&Caller);
            if (FAILED(Status))
                return Status;
            if (!m_Model->IsHostOf(Caller, ViewId))
                return E_ACCESSDENIED;
            return Run(Caller);
        }

        template <class Action>
        HRESULT
        ForHost(
            _In_ UINT32 ViewId,
            _In_ Action Run) noexcept
        {
            return ForHostProcess(ViewId, [&](DWORD Caller) {
                UNREFERENCED_PARAMETER(Caller);
                return Run();
            });
        }

        template <class Apply>
        HRESULT
        Change(
            _In_ UINT32 ViewId,
            _In_ Apply Edit) noexcept
        {
            return m_Model->Update(ViewId, Edit);
        }

        HRESULT
        AdjustActivityOfView(
            _In_ UINT32 ViewId,
            _In_ bool Take) noexcept
        {
            DWORD ProcessId = 0;

            const HRESULT Status = Change(ViewId, [&](ComponentRecord &Record) { ProcessId = Record.Host.ProcessId; });
            if (FAILED(Status))
                return Status;
            return m_Model->AdjustActivity(ProcessId, Take);
        }

        std::shared_ptr<WindowModel> m_Model;
    };

    class WindowManagementComponent final : public si::Component<WindowManagementComponent, IServiceHostBrokerProvider>
    {
    public:
        HRESULT
        Initialize() noexcept
        {
            return S_OK;
        }

        /* The window model follows the navigation server's message session */
        STDMETHODIMP
        SubscribeToServices(
            IServiceProvider *Host,
            IServiceHostBrokerRegistrar *Registrar) override
        {
            rt::ComPtr<IUnknown> Session;

            if (!Host || !Registrar)
                return E_INVALIDARG;

            /* ReactOS only: without the CoreUI server there is no session to follow */
            if (si::NavigationServerAvailable())
            {
                const HRESULT Status = Host->QueryService(SID_NavigationMessageSession, IID_NavigationSession, Session.PutVoid());
                if (FAILED(Status))
                    return Status;
            }

            {
                std::unique_lock Lock(m_Lock);
                m_Session = std::move(Session);
            }
            return Registrar->RegisterBrokerProvider(static_cast<IServiceHostBrokerProvider *>(this));
        }

        STDMETHODIMP
        UnsubscribeFromServices(
            IServiceProvider *Host,
            IServiceHostBrokerRegistrar *Registrar) override
        {
            rt::ComPtr<IUnknown> Session;

            UNREFERENCED_PARAMETER(Host);
            if (Registrar)
                Registrar->UnregisterBrokerProvider(static_cast<IServiceHostBrokerProvider *>(this));

            std::unique_lock Lock(m_Lock);
            Session = std::move(m_Session);
            return S_OK;
        }

        /* The component UI broker; the other window management brokers are not there yet */
        STDMETHODIMP
        GetBroker(
            REFGUID Service,
            REFIID Iid,
            void **Broker) override
        {
            rt::ComPtr<ComponentViewBroker> Current;

            if (!Broker)
                return E_POINTER;
            *Broker = nullptr;
            if (!IsEqualGUID(Service, SID_ComponentUIBroker) && !IsEqualGUID(Service, __uuidof(IComponentViewBroker)))
                return E_NOTIMPL;

            {
                std::unique_lock Lock(m_Lock);
                Current = m_Broker;
            }
            if (!Current)
                return E_NOTIMPL;
            return Current->QueryInterface(Iid, Broker);
        }

    protected:
        HRESULT
        OnPublish(
            _In_ IServiceProvider *Host,
            _In_ IProfferService *Proffer) noexcept override
        {
            std::shared_ptr<WindowModel> Model;

            UNREFERENCED_PARAMETER(Host);
            UNREFERENCED_PARAMETER(Proffer);
            try
            {
                Model = std::make_shared<WindowModel>();
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }

            rt::ComPtr<ComponentViewBroker> Created = rt::Adopt(new (std::nothrow) ComponentViewBroker(Model));
            if (!Created)
                return E_OUTOFMEMORY;
            std::unique_lock Lock(m_Lock);
            m_Model = std::move(Model);
            m_Broker = std::move(Created);
            return S_OK;
        }

        HRESULT
        OnShutdown(
            _In_ IProfferService *Proffer) noexcept override
        {
            rt::ComPtr<ComponentViewBroker> Old;
            std::shared_ptr<WindowModel> OldModel;

            UNREFERENCED_PARAMETER(Proffer);
            std::unique_lock Lock(m_Lock);
            Old = std::move(m_Broker);
            OldModel = std::move(m_Model);
            return S_OK;
        }

    private:
        std::mutex m_Lock;
        rt::ComPtr<IUnknown> m_Session;
        std::shared_ptr<WindowModel> m_Model;
        rt::ComPtr<ComponentViewBroker> m_Broker;
    };
}

HRESULT
WINAPI
si::GetCallingProcessId(
    _Out_ DWORD *ProcessId)
{
    ULONG Client = 0;
    const RPC_STATUS Status = I_RpcBindingInqLocalClientPID(nullptr, &Client);

    *ProcessId = 0;
    if (Status == RPC_S_NO_CALL_ACTIVE)
    {
        *ProcessId = GetCurrentProcessId();
        return S_OK;
    }
    if (Status != RPC_S_OK)
        return static_cast<HRESULT>(0x80010000UL | (static_cast<ULONG>(Status) & 0xFFFF));
    *ProcessId = Client;
    return S_OK;
}

HRESULT
WINAPI
si::CreateWindowManagementComponent(
    _In_ REFIID Iid,
    _Outptr_ void **Component)
{
    return ish::CreateInstanceOf<WindowManagementComponent>(Iid, Component);
}
