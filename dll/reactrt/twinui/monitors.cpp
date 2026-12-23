/*
 * PROJECT:     ReactOS Immersive Shell
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Immersive monitor manager and the monitor objects it hands out
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "twinui.hpp"
#include <shellscalingapi.h>
#include <string>

namespace
{
    /* Shell hook code the manager reconciles monitors on */
    constexpr UINT_PTR DisplayChangedCode = 35;

    /* What listeners still have to hear about a monitor */
    constexpr DWORD EventAdded = 0x1;
    constexpr DWORD EventChanged = 0x2;

    /* A new monitor reports its rectangle, primary state, orientation and connection as changed */
    constexpr DWORD NewMonitorChanges = MonitorChangeRect | MonitorChangePrimary | MonitorChangeOrientation | MonitorChangeConnection;

    /* What reconciliation decided for a monitor's per-monitor components */
    enum class Lifecycle
    {
        Keep,
        Create,
        Destroy
    };

    /* IImmersiveMonitorInternal; here it only lets monitors of this module find each other */
    struct __declspec(uuid("7397c996-8f31-4b00-a08b-35cf04ceabb1")) __declspec(novtable) IMonitorPeer : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE QueryOwnService(REFGUID Service, REFIID Iid, void **Object) = 0;
    };

    /* One lock guards every monitor record, as monitors and the manager read each other's state */
    std::shared_mutex MonitorLock;

    class ImmersiveMonitor;

    /* What the manager knows about one display, connected or not */
    struct MonitorRecord
    {
        HMONITOR Handle = nullptr;
        DWORD Identity = 0;
        bool Seen = true;
        bool Connected = false;
        bool Primary = false;
        RECT Display = {};
        RECT Work = {};
        DWORD Orientation = 0;
        DWORD Filter = 0;
        DWORD Events = 0;
        DWORD Changes = 0;
        Lifecycle Components = Lifecycle::Keep;
        std::wstring Device;
        rt::ComPtr<ImmersiveMonitor> Object;
    };

    class ImmersiveMonitor final : public ish::Object<ImmersiveMonitor, IImmersiveMonitor, IServiceProvider, IProfferService, IObjectWithSite, IMonitorPeer>
    {
    public:
        explicit ImmersiveMonitor(
            _In_ bool Proxy) noexcept : m_Proxy(Proxy)
        {
        }

        /* Called with MonitorLock held exclusively */
        VOID
        Attach(
            _In_opt_ MonitorRecord *Record) noexcept
        {
            m_Record = Record;
        }

        STDMETHODIMP
        GetIdentity(
            DWORD *Identity) override
        {
            std::shared_lock Lock(MonitorLock);
            *Identity = 0;
            if (!m_Record)
                return IshNoMonitor;
            *Identity = m_Record->Identity;
            return S_OK;
        }

        /* Only the proxy takes objects from outside; a monitor's own come from the creation behavior */
        STDMETHODIMP
        ConnectObject(
            IUnknown *Object) override
        {
            if (!m_Proxy)
                return E_NOTIMPL;
            if (!Object)
                return E_INVALIDARG;
            return Connect(Object);
        }

        STDMETHODIMP
        GetHandle(
            HMONITOR *Monitor) override
        {
            std::shared_lock Lock(MonitorLock);
            if (!m_Record || !m_Record->Handle)
                return IshNoMonitor;
            *Monitor = m_Record->Handle;
            return S_OK;
        }

        STDMETHODIMP
        IsConnected(
            BOOL *Connected) override
        {
            std::shared_lock Lock(MonitorLock);
            *Connected = FALSE;
            if (!m_Record)
                return IshNoMonitor;
            *Connected = m_Record->Connected;
            return S_OK;
        }

        STDMETHODIMP
        IsPrimary(
            BOOL *Primary) override
        {
            std::shared_lock Lock(MonitorLock);
            *Primary = FALSE;
            if (!m_Record)
                return IshNoMonitor;
            *Primary = m_Record->Primary;
            return S_OK;
        }

        STDMETHODIMP
        GetReservedValue(
            DWORD *Value) override
        {
            UNREFERENCED_PARAMETER(Value);
            return E_NOTIMPL;
        }

        STDMETHODIMP
        GetDisplayRect(
            RECT *Rect) override
        {
            std::shared_lock Lock(MonitorLock);
            SetRectEmpty(Rect);
            if (!m_Record)
                return IshNoMonitor;
            *Rect = m_Record->Display;
            return S_OK;
        }

        STDMETHODIMP
        GetOrientation(
            DWORD *Orientation) override
        {
            std::shared_lock Lock(MonitorLock);
            *Orientation = 0;
            if (!m_Record)
                return IshNoMonitor;
            *Orientation = m_Record->Orientation;
            return m_Record->Orientation ? S_OK : IshNotReady;
        }

        STDMETHODIMP
        GetWorkArea(
            RECT *Rect) override
        {
            std::shared_lock Lock(MonitorLock);
            SetRectEmpty(Rect);
            if (!m_Record)
                return IshNoMonitor;
            *Rect = m_Record->Work;
            return S_OK;
        }

        /* Monitors match when they stand for the same display; the proxy matches the monitor it follows */
        STDMETHODIMP
        IsEqual(
            IImmersiveMonitor *Other,
            BOOL *Equal) override
        {
            rt::ComPtr<IMonitorPeer> Peer;
            DWORD Mine = 0;
            DWORD Theirs = 0;

            *Equal = FALSE;
            if (!Other || FAILED(Other->QueryInterface(__uuidof(IMonitorPeer), Peer.PutVoid())))
                return S_OK;
            if (SUCCEEDED(GetIdentity(&Mine)) && SUCCEEDED(Other->GetIdentity(&Theirs)))
                *Equal = Mine == Theirs;
            return S_OK;
        }

        STDMETHODIMP
        GetReservedValue2(
            DWORD *Value) override
        {
            UNREFERENCED_PARAMETER(Value);
            return E_NOTIMPL;
        }

        STDMETHODIMP
        GetEffectiveDpi(
            UINT *DpiX,
            UINT *DpiY) override
        {
            std::shared_lock Lock(MonitorLock);
            *DpiX = 0;
            *DpiY = 0;
            if (!m_Record)
                return IshNoMonitor;
            return GetDpiForMonitor(m_Record->Handle, MDT_EFFECTIVE_DPI, DpiX, DpiY);
        }

        STDMETHODIMP
        GetFilterFlags(
            DWORD *Flags) override
        {
            std::shared_lock Lock(MonitorLock);
            *Flags = 0;
            if (!m_Record)
                return IshNoMonitor;
            *Flags = m_Record->Filter;
            return S_OK;
        }

        /* The monitor first, then what was proffered on it, then the proxy's services, then the shell */
        STDMETHODIMP
        QueryService(
            REFGUID Service,
            REFIID Iid,
            void **Result) override
        {
            HRESULT Status;

            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            if (IsEqualGUID(Service, __uuidof(IImmersiveMonitor)))
                return QueryInterface(Iid, Result);

            Status = QueryOwnService(Service, Iid, Result);
            if (SUCCEEDED(Status))
                return Status;

            rt::ComPtr<IUnknown> Manager = m_Site.Value();
            if (!m_Proxy && Manager)
            {
                rt::ComPtr<IImmersiveMonitorManager> Monitors;
                rt::ComPtr<IImmersiveMonitor> Proxy;
                rt::ComPtr<IMonitorPeer> Peer;

                if (SUCCEEDED(Manager->QueryInterface(__uuidof(IImmersiveMonitorManager), Monitors.PutVoid())) &&
                    SUCCEEDED(Monitors->GetImmersiveProxyMonitor(Proxy.Put())) &&
                    SUCCEEDED(Proxy->QueryInterface(__uuidof(IMonitorPeer), Peer.PutVoid())))
                {
                    Status = Peer->QueryOwnService(Service, Iid, Result);
                    if (SUCCEEDED(Status))
                        return Status;
                }
            }
            return ish::QueryServiceOf(Manager.Get(), Service, Iid, Result);
        }

        STDMETHODIMP
        QueryOwnService(
            REFGUID Service,
            REFIID Iid,
            void **Result) override
        {
            rt::ComPtr<IServiceProvider> Provider;

            *Result = nullptr;
            {
                std::lock_guard Lock(m_OfferLock);
                for (const Offer &Item : m_Offers)
                {
                    if (IsEqualGUID(Item.Service, Service))
                    {
                        Provider = Item.Provider;
                        break;
                    }
                }
            }
            if (!Provider)
                return E_NOTIMPL;
            return Provider->QueryService(Service, Iid, Result);
        }

        STDMETHODIMP
        ProfferService(
            REFGUID Service,
            IServiceProvider *Provider,
            DWORD *Cookie) override
        {
            if (!Provider || !Cookie)
                return E_INVALIDARG;

            std::lock_guard Lock(m_OfferLock);
            try
            {
                m_Offers.push_back({ Service, Provider, m_NextCookie });
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            *Cookie = m_NextCookie++;
            return S_OK;
        }

        STDMETHODIMP
        RevokeService(
            DWORD Cookie) override
        {
            std::lock_guard Lock(m_OfferLock);
            for (auto Item = m_Offers.begin(); Item != m_Offers.end(); ++Item)
            {
                if (Item->Cookie == Cookie)
                {
                    m_Offers.erase(Item);
                    return S_OK;
                }
            }
            return E_INVALIDARG;
        }

        STDMETHODIMP
        SetSite(
            IUnknown *Value) override
        {
            return m_Site.Set(Value);
        }

        STDMETHODIMP
        GetSite(
            REFIID Iid,
            void **Result) override
        {
            if (!Result)
                return E_POINTER;
            return m_Site.Get(Iid, Result);
        }

        /* Makes the per-monitor components the creation behavior lists for this kind of monitor */
        HRESULT
        CreateComponents(
            _In_ bool Subscribe) noexcept
        {
            rt::ComPtr<IImmersiveShellCreationBehavior> Behavior;
            const BOOL Connected = !m_Proxy;
            UINT Count = 0;
            HRESULT Status;

            Status = ish::QueryServiceOf(m_Site.Value().Get(), __uuidof(IImmersiveShellCreationBehavior),
                                         __uuidof(IImmersiveShellCreationBehavior), Behavior.PutVoid());
            if (SUCCEEDED(Status))
                Status = Behavior->GetPerMonitorComponentCount(Connected, &Count);

            for (UINT Index = 0; SUCCEEDED(Status) && Index < Count; Index++)
            {
                rt::ComPtr<IUnknown> Component;
                BOOL Create = TRUE;

                Status = Behavior->ShouldCreatePerMonitorComponent(Connected, Index, &Create);
                if (FAILED(Status) || !Create)
                    continue;
                Status = Behavior->CreatePerMonitorComponent(Connected, Index, IID_IUnknown, Component.PutVoid());
                if (SUCCEEDED(Status))
                    Status = Connect(Component.Get());
            }

            if (SUCCEEDED(Status) && Subscribe)
            {
                Status = SubscribeComponents();
                if (SUCCEEDED(Status))
                    Status = InitializeComponents();
            }
            if (FAILED(Status))
                DestroyComponents();
            return Status;
        }

        HRESULT
        SubscribeComponents() noexcept
        {
            for (const Connection &Entry : Connections())
            {
                rt::ComPtr<IImmersiveShellComponent> Component;
                rt::ComPtr<IObjectWithSite> Sited;
                HRESULT Status = S_OK;

                if (SUCCEEDED(Entry.Object->QueryInterface(__uuidof(IImmersiveShellComponent), Component.PutVoid())))
                    Status = Component->SubscribeToServices(static_cast<IServiceProvider *>(this));
                if (SUCCEEDED(Status) && SUCCEEDED(Entry.Object->QueryInterface(IID_IObjectWithSite, Sited.PutVoid())))
                    Status = Sited->SetSite(static_cast<IImmersiveMonitor *>(this));
                if (FAILED(Status))
                    return Status;
            }
            return S_OK;
        }

        HRESULT
        InitializeComponents() noexcept
        {
            for (const Connection &Entry : Connections())
            {
                rt::ComPtr<IImmersiveShellComponent> Component;

                if (FAILED(Entry.Object->QueryInterface(__uuidof(IImmersiveShellComponent), Component.PutVoid())))
                    continue;
                const HRESULT Status = Component->PerformDelayedInitialization();
                if (FAILED(Status))
                    return Status;
            }
            return S_OK;
        }

        /* Newest first, as components come down in the reverse of how they went up */
        VOID
        UnsubscribeComponents() noexcept
        {
            std::vector<Connection> Snapshot = Connections();

            for (auto Entry = Snapshot.rbegin(); Entry != Snapshot.rend(); ++Entry)
            {
                rt::ComPtr<IImmersiveShellComponent> Component;

                if (SUCCEEDED(Entry->Object->QueryInterface(__uuidof(IImmersiveShellComponent), Component.PutVoid())))
                    Component->UnsubscribeFromServices(static_cast<IServiceProvider *>(this));
            }
        }

        VOID
        ShutdownComponents() noexcept
        {
            std::vector<Connection> Snapshot;
            {
                std::lock_guard Lock(m_ConnectionLock);
                Snapshot.swap(m_Connections);
            }
            for (auto Entry = Snapshot.rbegin(); Entry != Snapshot.rend(); ++Entry)
            {
                rt::ComPtr<IImmersiveShellComponent> Component;
                rt::ComPtr<IObjectWithSite> Sited;

                if (SUCCEEDED(Entry->Object->QueryInterface(__uuidof(IImmersiveShellComponent), Component.PutVoid())))
                    Component->ShutdownServices(static_cast<IProfferService *>(this));
                if (SUCCEEDED(Entry->Object->QueryInterface(IID_IObjectWithSite, Sited.PutVoid())))
                    Sited->SetSite(nullptr);
            }
        }

        /* What a monitor going away does: unsubscribe all, then shut down newest first */
        VOID
        DestroyComponents() noexcept
        {
            for (const Connection &Entry : Connections())
            {
                rt::ComPtr<IImmersiveShellComponent> Component;

                if (SUCCEEDED(Entry.Object->QueryInterface(__uuidof(IImmersiveShellComponent), Component.PutVoid())))
                    Component->UnsubscribeFromServices(static_cast<IServiceProvider *>(this));
            }
            ShutdownComponents();
        }

        /* Tells each connected object of a display change on its own pool task */
        VOID
        NotifyConnected(
            _In_ ish::TaskQueue &Queue,
            _In_ DWORD Changes) noexcept
        {
            for (const Connection &Entry : Connections())
            {
                rt::ComPtr<IImmersiveMonitor> Self(static_cast<IImmersiveMonitor *>(this));
                rt::ComPtr<IUnknown> Target = Entry.Object;

                Queue.Post([Self, Target, Changes]()
                {
                    rt::ComPtr<IImmersiveMonitorNotification> Sink;
                    if (SUCCEEDED(Target->QueryInterface(__uuidof(IImmersiveMonitorNotification), Sink.PutVoid())))
                        Sink->DisplaySettingsChange(Self.Get(), Changes);
                });
            }
        }

    private:
        struct Offer
        {
            GUID Service;
            rt::ComPtr<IServiceProvider> Provider;
            DWORD Cookie;
        };

        struct Connection
        {
            rt::ComPtr<IUnknown> Object;
            rt::ComPtr<IUnknown> Sync;
        };

        std::vector<Connection>
        Connections()
        {
            std::lock_guard Lock(m_ConnectionLock);
            try
            {
                return m_Connections;
            }
            catch (...)
            {
                return {};
            }
        }

        /* Publishes the object's services on this monitor and keeps it with its sync notification, if any */
        HRESULT
        Connect(
            _In_ IUnknown *Object) noexcept
        {
            rt::ComPtr<IImmersiveShellComponent> Component;
            Connection Entry;
            HRESULT Status = S_OK;

            if (SUCCEEDED(Object->QueryInterface(__uuidof(IImmersiveShellComponent), Component.PutVoid())))
                Status = Component->PublishServices(static_cast<IServiceProvider *>(this), static_cast<IProfferService *>(this));

            if (SUCCEEDED(Status))
            {
                Entry.Object = Object;
                Object->QueryInterface(IID_MonitorNotificationSync, Entry.Sync.PutVoid());
                std::lock_guard Lock(m_ConnectionLock);
                try
                {
                    m_Connections.push_back(std::move(Entry));
                }
                catch (...)
                {
                    Status = E_OUTOFMEMORY;
                }
            }
            if (FAILED(Status) && Component)
                Component->ShutdownServices(static_cast<IProfferService *>(this));
            return Status;
        }

        bool m_Proxy;
        MonitorRecord *m_Record = nullptr;
        ish::Site m_Site;
        std::mutex m_OfferLock;
        std::vector<Offer> m_Offers;
        DWORD m_NextCookie = 0;
        std::mutex m_ConnectionLock;
        std::vector<Connection> m_Connections;
    };

    /* The work a reconciliation leaves for after MonitorLock is released */
    struct MonitorWork
    {
        rt::ComPtr<ImmersiveMonitor> Monitor;
        DWORD Events;
        DWORD Changes;
        Lifecycle Components;
    };

    /* External listeners of IImmersiveMonitorNotificationService, each behind its cookie */
    class ListenerList
    {
    public:
        HRESULT
        Add(
            _In_ IImmersiveMonitorNotification *Sink,
            _Out_ DWORD *Cookie) noexcept
        {
            *Cookie = 0;
            if (!Sink)
                return E_INVALIDARG;
            std::lock_guard Lock(m_Lock);
            try
            {
                m_Items.push_back({ m_NextCookie, Sink });
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            *Cookie = m_NextCookie++;
            return S_OK;
        }

        HRESULT
        Remove(
            _In_ DWORD Cookie) noexcept
        {
            rt::ComPtr<IImmersiveMonitorNotification> Removed;
            {
                std::lock_guard Lock(m_Lock);
                auto Item = std::find_if(m_Items.begin(), m_Items.end(), [Cookie](const Entry &Each) { return Each.Cookie == Cookie; });
                if (Item == m_Items.end())
                    return E_INVALIDARG;
                Removed = std::move(Item->Sink);
                m_Items.erase(Item);
            }
            return S_OK;
        }

        VOID
        Clear() noexcept
        {
            std::vector<Entry> Dropped;
            std::lock_guard Lock(m_Lock);
            Dropped.swap(m_Items);
        }

        std::vector<rt::ComPtr<IImmersiveMonitorNotification>>
        Sinks()
        {
            std::vector<rt::ComPtr<IImmersiveMonitorNotification>> List;
            std::lock_guard Lock(m_Lock);
            try
            {
                for (const Entry &Item : m_Items)
                    List.push_back(Item.Sink);
            }
            catch (...)
            {
                List.clear();
            }
            return List;
        }

    private:
        struct Entry
        {
            DWORD Cookie;
            rt::ComPtr<IImmersiveMonitorNotification> Sink;
        };

        std::mutex m_Lock;
        std::vector<Entry> m_Items;
        DWORD m_NextCookie = 1;
    };

    /* Each listener hears of a monitor on its own pool task: added first, then the change */
    VOID
    NotifyListeners(
        _In_ ish::TaskQueue &Queue,
        _In_ ListenerList &Listeners,
        _In_ IImmersiveMonitor *Monitor,
        _In_ DWORD Events,
        _In_ DWORD Changes)
    {
        if (!Events)
            return;
        for (rt::ComPtr<IImmersiveMonitorNotification> &Sink : Listeners.Sinks())
        {
            rt::ComPtr<IImmersiveMonitor> Subject(Monitor);

            Queue.Post([Subject, Sink, Events, Changes]()
            {
                if (Events & EventAdded)
                    Sink->MonitorAdded(Subject.Get());
                if (Events & EventChanged)
                    Sink->DisplaySettingsChange(Subject.Get(), Changes);
            });
        }
    }

    /* A snapshot of the monitors for GetMonitorArray */
    class MonitorArray final : public ish::Object<MonitorArray, IObjectArray>
    {
    public:
        HRESULT
        Add(
            _In_ IUnknown *Monitor) noexcept
        {
            try
            {
                m_Items.push_back(Monitor);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        STDMETHODIMP
        GetCount(
            UINT *Count) override
        {
            if (!Count)
                return E_POINTER;
            *Count = static_cast<UINT>(m_Items.size());
            return S_OK;
        }

        STDMETHODIMP
        GetAt(
            UINT Index,
            REFIID Iid,
            void **Object) override
        {
            if (!Object)
                return E_POINTER;
            *Object = nullptr;
            if (Index >= m_Items.size())
                return E_INVALIDARG;
            return m_Items[Index]->QueryInterface(Iid, Object);
        }

    private:
        std::vector<rt::ComPtr<IUnknown>> m_Items;
    };

    /* Orientation flags as the shell reports them: landscape, portrait, and both flipped */
    DWORD
    OrientationOf(
        _In_ PCWSTR Device)
    {
        DEVMODEW Current = {};
        DEVMODEW Native = {};
        DWORD Width;
        DWORD Height;

        Current.dmSize = sizeof(Current);
        if (!EnumDisplaySettingsW(Device, ENUM_CURRENT_SETTINGS, &Current))
            return 0;

        Native.dmSize = sizeof(Native);
        if (EnumDisplaySettingsW(Device, static_cast<DWORD>(-3), &Native))
        {
            Width = Native.dmPelsWidth;
            Height = Native.dmPelsHeight;
        }
        else
        {
            switch (Current.dmDisplayOrientation)
            {
                case DMDO_DEFAULT:
                case DMDO_180:
                    Width = Current.dmPelsWidth;
                    Height = Current.dmPelsHeight;
                    break;
                case DMDO_90:
                case DMDO_270:
                    Width = Current.dmPelsHeight;
                    Height = Current.dmPelsWidth;
                    break;
                default:
                    return 0;
            }
        }

        /* Rotation steps through the four flags starting at the panel's natural shape */
        static constexpr DWORD Landscape[] = { 1, 2, 4, 8 };
        static constexpr DWORD Portrait[] = { 2, 4, 8, 1 };
        const DWORD Step = Current.dmDisplayOrientation <= DMDO_270 ? Current.dmDisplayOrientation : 0;
        return Width < Height ? Portrait[Step] : Landscape[Step];
    }

    class MonitorManager final
        : public ish::Component<MonitorManager, IImmersiveMonitorManager, IImmersiveMonitorNotificationService, IImmersiveShellHookNotification,
                                IImmersiveWindowMessageNotification>
    {
    public:
        HRESULT
        Initialize() noexcept
        {
            return m_Services.Add(SID_MonitorService);
        }

        STDMETHODIMP
        SubscribeToServices(
            IServiceProvider *Shell) override
        {
            rt::ComPtr<IImmersiveShellHookService> Hooks;
            std::vector<MonitorWork> Work;
            HRESULT Status;

            m_Messages.Reset();
            Status = Shell->QueryService(SID_WindowMessageService, __uuidof(IImmersiveWindowMessageService), m_Messages.PutVoid());
            if (FAILED(Status))
                return Status;
            Status = m_Messages->Register(WM_SETTINGCHANGE, static_cast<IImmersiveWindowMessageNotification *>(this), &m_MessageCookie);
            if (FAILED(Status))
                return Status;

            Status = Shell->QueryService(SID_ShellHookService, __uuidof(IImmersiveShellHookService), Hooks.PutVoid());
            if (FAILED(Status))
                return Status;
            const UINT_PTR Code = DisplayChangedCode;
            Status = Hooks->Register(&Code, 1, static_cast<IImmersiveShellHookNotification *>(this), &m_HookCookie);
            if (FAILED(Status))
                return Status;

            /* The first pass makes the monitors' components unsubscribed, so the shell is the site for it */
            {
                std::unique_lock Lock(MonitorLock);
                Reconcile();
                TakeWork(Work);
                m_Ready = true;
            }
            m_Site.Set(Shell);
            RunWork(Work, false);
            m_Site.Set(nullptr);
            return S_OK;
        }

        /* Monitors subscribe first, then the proxy, and then each runs its delayed initialization */
        STDMETHODIMP
        PerformDelayedInitialization() override
        {
            std::vector<rt::ComPtr<ImmersiveMonitor>> Monitors = Snapshot();
            HRESULT Status;

            if (!m_Proxy)
                return S_OK;

            /* Windows connects the proxy's components from the application manager, which ReactOS lacks */
            Status = m_Proxy->CreateComponents(false);
            if (FAILED(Status))
                return Status;

            for (rt::ComPtr<ImmersiveMonitor> &Monitor : Monitors)
            {
                Status = Monitor->SubscribeComponents();
                if (FAILED(Status))
                    return Status;
            }
            Status = m_Proxy->SubscribeComponents();
            if (FAILED(Status))
                return Status;
            for (rt::ComPtr<ImmersiveMonitor> &Monitor : Monitors)
            {
                Status = Monitor->InitializeComponents();
                if (FAILED(Status))
                    return Status;
            }
            return m_Proxy->InitializeComponents();
        }

        STDMETHODIMP
        UnsubscribeFromServices(
            IServiceProvider *Shell) override
        {
            rt::ComPtr<IImmersiveShellHookService> Hooks;

            for (rt::ComPtr<ImmersiveMonitor> &Monitor : Snapshot())
                Monitor->UnsubscribeComponents();

            if (m_Messages && m_MessageCookie)
                m_Messages->Unregister(m_MessageCookie);
            m_MessageCookie = 0;
            m_Messages.Reset();

            if (m_HookCookie && SUCCEEDED(Shell->QueryService(SID_ShellHookService, __uuidof(IImmersiveShellHookService), Hooks.PutVoid())))
                Hooks->Unregister(m_HookCookie);
            m_HookCookie = 0;

            if (m_Proxy)
                m_Proxy->UnsubscribeComponents();
            return S_OK;
        }

        STDMETHODIMP
        ShutdownServices(
            IProfferService *Proffer) override
        {
            for (rt::ComPtr<ImmersiveMonitor> &Monitor : Snapshot())
                Monitor->ShutdownComponents();
            if (m_Proxy)
                m_Proxy->ShutdownComponents();
            m_Queue.Drain();
            m_Listeners.Clear();
            return ish::Component<MonitorManager, IImmersiveMonitorManager, IImmersiveMonitorNotificationService, IImmersiveShellHookNotification,
                                  IImmersiveWindowMessageNotification>::ShutdownServices(Proffer);
        }

        STDMETHODIMP
        Register(
            IImmersiveMonitorNotification *Sink,
            DWORD *Cookie) override
        {
            if (!Cookie)
                return E_POINTER;
            return m_Listeners.Add(Sink, Cookie);
        }

        STDMETHODIMP
        Unregister(
            DWORD Cookie) override
        {
            return m_Listeners.Remove(Cookie);
        }

        STDMETHODIMP
        GetCount(
            UINT *Count) override
        {
            std::shared_lock Lock(MonitorLock);
            *Count = 0;
            if (!m_Ready)
                return IshNotReady;
            *Count = static_cast<UINT>(m_Records.size());
            return S_OK;
        }

        STDMETHODIMP
        GetConnectedCount(
            UINT *Count) override
        {
            std::shared_lock Lock(MonitorLock);
            *Count = 0;
            if (!m_Ready)
                return IshNotReady;
            *Count = m_ConnectedCount;
            return S_OK;
        }

        STDMETHODIMP
        GetAt(
            UINT Index,
            IImmersiveMonitor **Monitor) override
        {
            std::shared_lock Lock(MonitorLock);
            *Monitor = nullptr;
            if (!m_Ready)
                return IshNotReady;
            if (Index >= m_Records.size())
                return IshBadIndex;
            return m_Records[Index]->Object->QueryInterface(__uuidof(IImmersiveMonitor), reinterpret_cast<void **>(Monitor));
        }

        STDMETHODIMP
        GetFromHandle(
            HMONITOR Handle,
            IImmersiveMonitor **Monitor) override
        {
            std::unique_lock Lock(MonitorLock);
            *Monitor = nullptr;
            if (!m_Ready)
                return IshNotReady;
            MonitorRecord *Record = FindByHandle(Handle);
            if (!Record)
                return IshNotFound;
            return Record->Object->QueryInterface(__uuidof(IImmersiveMonitor), reinterpret_cast<void **>(Monitor));
        }

        STDMETHODIMP
        GetFromIdentity(
            DWORD Identity,
            IImmersiveMonitor **Monitor) override
        {
            std::unique_lock Lock(MonitorLock);
            *Monitor = nullptr;
            if (!m_Ready)
                return IshNotReady;
            MonitorRecord *Record = FindByIdentity(Identity);
            if (!Record)
                return IshNotFound;
            return Record->Object->QueryInterface(__uuidof(IImmersiveMonitor), reinterpret_cast<void **>(Monitor));
        }

        STDMETHODIMP
        GetImmersiveProxyMonitor(
            IImmersiveMonitor **Monitor) override
        {
            if (!m_Proxy)
                return IshNotFound;
            return m_Proxy->QueryInterface(__uuidof(IImmersiveMonitor), reinterpret_cast<void **>(Monitor));
        }

        /* A null monitor handle means the proxy monitor */
        STDMETHODIMP
        QueryService(
            HMONITOR Handle,
            REFGUID Service,
            REFIID Iid,
            void **Object) override
        {
            rt::ComPtr<IUnknown> Target;

            *Object = nullptr;
            {
                std::unique_lock Lock(MonitorLock);
                if (!m_Ready)
                    return IshNotReady;
                if (Handle)
                {
                    MonitorRecord *Record = FindByHandle(Handle);
                    if (!Record)
                        return IshNotFound;
                    Target = Record->Object->Identity();
                }
                else if (m_Proxy)
                {
                    Target = m_Proxy->Identity();
                }
            }
            return IUnknown_QueryService(Target.Get(), Service, Iid, Object);
        }

        STDMETHODIMP
        QueryServiceByIdentity(
            DWORD Identity,
            REFGUID Service,
            REFIID Iid,
            void **Object) override
        {
            rt::ComPtr<IUnknown> Target;

            *Object = nullptr;
            {
                std::unique_lock Lock(MonitorLock);
                if (!m_Ready)
                    return IshNotReady;
                if (Identity)
                {
                    MonitorRecord *Record = FindByIdentity(Identity);
                    if (!Record)
                        return IshNotFound;
                    Target = Record->Object->Identity();
                }
                else if (m_Proxy)
                {
                    Target = m_Proxy->Identity();
                }
            }
            return IUnknown_QueryService(Target.Get(), Service, Iid, Object);
        }

        STDMETHODIMP
        QueryServiceFromWindow(
            HWND Window,
            REFGUID Service,
            REFIID Iid,
            void **Object) override
        {
            *Object = nullptr;
            HMONITOR Monitor = MonitorFromWindow(Window, MONITOR_DEFAULTTONULL);
            if (!Monitor)
                return IshNotFound;
            return QueryService(Monitor, Service, Iid, Object);
        }

        STDMETHODIMP
        QueryServiceFromPoint(
            const POINT *Point,
            REFGUID Service,
            REFIID Iid,
            void **Object) override
        {
            *Object = nullptr;
            HMONITOR Monitor = MonitorFromPoint(*Point, MONITOR_DEFAULTTONULL);
            if (!Monitor)
                return IshNotFound;
            return QueryService(Monitor, Service, Iid, Object);
        }

        /* Walks the connected monitors in their sorted order, wrapping at either end */
        STDMETHODIMP
        GetNextImmersiveMonitor(
            INT Direction,
            IImmersiveMonitor *From,
            IImmersiveMonitor **Next) override
        {
            DWORD Identity = 0;

            *Next = nullptr;
            if (!From || FAILED(From->GetIdentity(&Identity)))
                return E_INVALIDARG;

            std::unique_lock Lock(MonitorLock);
            if (m_ConnectedCount <= 1)
                return IshNotReady;

            size_t Index = 0;
            while (Index < m_Records.size() && m_Records[Index]->Identity != Identity)
                Index++;
            size_t Target;
            if (Direction == 1)
                Target = Index < m_Records.size() ? (Index + 1) % m_ConnectedCount : 0;
            else
                Target = (Index == 0 || Index >= m_Records.size()) ? m_ConnectedCount - 1 : Index - 1;
            return m_Records[Target]->Object->QueryInterface(__uuidof(IImmersiveMonitor), reinterpret_cast<void **>(Next));
        }

        STDMETHODIMP
        GetMonitorArray(
            IObjectArray **Monitors) override
        {
            *Monitors = nullptr;

            std::unique_lock Lock(MonitorLock);
            if (!m_Ready)
                return IshNotReady;
            rt::ComPtr<MonitorArray> Array = rt::Adopt(new (std::nothrow) MonitorArray());
            if (!Array)
                return E_OUTOFMEMORY;
            for (const std::unique_ptr<MonitorRecord> &Record : m_Records)
            {
                const HRESULT Status = Array->Add(Record->Object->Identity());
                if (FAILED(Status))
                    return Status;
            }
            *Monitors = Array.Detach();
            return S_OK;
        }

        STDMETHODIMP
        SetFilter(
            IUnknown *Filter) override
        {
            std::unique_lock Lock(MonitorLock);
            m_Filter = Filter;
            return S_OK;
        }

        STDMETHODIMP
        OnShellHookMessage(
            WPARAM Code,
            LPARAM Param) override
        {
            UNREFERENCED_PARAMETER(Param);
            if (Code == DisplayChangedCode)
                HandleDisplayChange();
            return S_OK;
        }

        STDMETHODIMP
        OnMessage(
            UINT Message,
            WPARAM WParam,
            LPARAM LParam) override
        {
            UNREFERENCED_PARAMETER(LParam);
            if (Message == WM_SETTINGCHANGE && WParam == SPI_SETWORKAREA)
                HandleDisplayChange();
            return S_OK;
        }

    protected:
        HRESULT
        OnPublish(
            _In_ IServiceProvider *Shell,
            _In_ IProfferService *Proffer) noexcept override
        {
            UNREFERENCED_PARAMETER(Shell);
            UNREFERENCED_PARAMETER(Proffer);

            m_Proxy = rt::Adopt(new (std::nothrow) ImmersiveMonitor(true));
            if (!m_Proxy)
                return E_OUTOFMEMORY;
            return m_Proxy->SetSite(static_cast<IImmersiveMonitorManager *>(this));
        }

        HRESULT
        OnShutdown(
            _In_ IProfferService *Proffer) noexcept override
        {
            UNREFERENCED_PARAMETER(Proffer);

            std::unique_lock Lock(MonitorLock);
            for (const std::unique_ptr<MonitorRecord> &Record : m_Records)
            {
                Record->Object->Attach(nullptr);
                Record->Object->SetSite(nullptr);
            }
            if (m_Proxy)
            {
                m_Proxy->Attach(nullptr);
                m_Proxy->SetSite(nullptr);
            }
            m_ProxyHost = nullptr;
            m_Records.clear();
            m_Ready = false;
            return S_OK;
        }

    private:
        VOID
        HandleDisplayChange()
        {
            std::vector<MonitorWork> Work;
            bool Ready;
            {
                std::unique_lock Lock(MonitorLock);
                Reconcile();
                TakeWork(Work);
                Ready = m_Ready;
            }
            RunWork(Work, Ready);
        }

        std::vector<rt::ComPtr<ImmersiveMonitor>>
        Snapshot()
        {
            std::vector<rt::ComPtr<ImmersiveMonitor>> List;
            std::shared_lock Lock(MonitorLock);
            try
            {
                for (const std::unique_ptr<MonitorRecord> &Record : m_Records)
                    List.push_back(Record->Object);
            }
            catch (...)
            {
                List.clear();
            }
            return List;
        }

        /* Moves what reconciliation marked on the records into Work; called with MonitorLock held exclusively */
        VOID
        TakeWork(
            _Inout_ std::vector<MonitorWork> &Work)
        {
            for (const std::unique_ptr<MonitorRecord> &Record : m_Records)
            {
                if (!Record->Events && !Record->Changes && Record->Components == Lifecycle::Keep)
                    continue;
                try
                {
                    Work.push_back({ Record->Object, Record->Events, Record->Changes, Record->Components });
                }
                catch (...)
                {
                    break;
                }
                Record->Events = 0;
                Record->Changes = 0;
                Record->Components = Lifecycle::Keep;
            }
            if (m_ProxyChanges && m_Proxy)
            {
                try
                {
                    Work.push_back({ m_Proxy, EventChanged, m_ProxyChanges, Lifecycle::Keep });
                }
                catch (...)
                {
                }
            }
            m_ProxyChanges = 0;
        }

        /* Components first, then connected objects hear of changes, then the external listeners */
        VOID
        RunWork(
            _In_ std::vector<MonitorWork> &Work,
            _In_ bool Ready)
        {
            for (MonitorWork &Item : Work)
            {
                if (Item.Components == Lifecycle::Destroy)
                    Item.Monitor->DestroyComponents();
                else if (Item.Components == Lifecycle::Create)
                    Item.Monitor->CreateComponents(Ready);
            }
            if (!Ready)
                return;
            for (MonitorWork &Item : Work)
            {
                if (Item.Changes)
                    Item.Monitor->NotifyConnected(m_Queue, Item.Changes);
            }
            for (MonitorWork &Item : Work)
                NotifyListeners(m_Queue, m_Listeners, static_cast<IImmersiveMonitor *>(Item.Monitor.Get()), Item.Events, Item.Changes);
        }

        /* Records a change on a record; called with MonitorLock held exclusively */
        static VOID
        MarkChanged(
            _Inout_ MonitorRecord &Record,
            _In_ DWORD Changes)
        {
            Record.Changes |= Changes;
            Record.Events |= EventChanged;
        }

        /* Which of the proxy's view of a display differs between two hosts */
        static DWORD
        CompareHosts(
            _In_ const MonitorRecord &Old,
            _In_ const MonitorRecord &New)
        {
            DWORD Changes = 0;

            if (!EqualRect(&Old.Display, &New.Display))
                Changes |= MonitorChangeRect;
            if (Old.Orientation != New.Orientation)
                Changes |= MonitorChangeOrientation;
            if (Old.Handle != New.Handle)
                Changes |= MonitorChangeHandle;
            if (!EqualRect(&Old.Work, &New.Work))
                Changes |= MonitorChangeWorkArea;
            return Changes;
        }

        MonitorRecord *
        FindByHandle(
            _In_ HMONITOR Handle)
        {
            for (const std::unique_ptr<MonitorRecord> &Record : m_Records)
            {
                if (Record->Handle == Handle)
                    return Record.get();
            }
            return nullptr;
        }

        MonitorRecord *
        FindByIdentity(
            _In_ DWORD Identity)
        {
            for (const std::unique_ptr<MonitorRecord> &Record : m_Records)
            {
                if (Record->Identity == Identity)
                    return Record.get();
            }
            return nullptr;
        }

        MonitorRecord *
        FindByDevice(
            _In_ PCWSTR Device)
        {
            for (const std::unique_ptr<MonitorRecord> &Record : m_Records)
            {
                if (CompareStringOrdinal(Device, -1, Record->Device.c_str(), -1, TRUE) == CSTR_EQUAL)
                    return Record.get();
            }
            return nullptr;
        }

        /* Brings the records in line with the display devices; called with MonitorLock held exclusively */
        VOID
        Reconcile()
        {
            DISPLAY_DEVICEW Adapter = {};
            MonitorRecord *OldHost = m_ProxyHost;
            MonitorRecord Previous;

            if (OldHost)
            {
                Previous.Handle = OldHost->Handle;
                Previous.Display = OldHost->Display;
                Previous.Work = OldHost->Work;
                Previous.Orientation = OldHost->Orientation;
            }

            m_ConnectedCount = 0;
            for (const std::unique_ptr<MonitorRecord> &Record : m_Records)
                Record->Seen = !Record->Connected;

            Adapter.cb = sizeof(Adapter);
            for (DWORD AdapterIndex = 0; EnumDisplayDevicesW(nullptr, AdapterIndex, &Adapter, 0); AdapterIndex++)
            {
                if (!(Adapter.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) || (Adapter.StateFlags & DISPLAY_DEVICE_MIRRORING_DRIVER))
                    continue;
                if (!ReconcileMonitorsOf(Adapter))
                    ReconcileOne(Adapter, nullptr, true);
            }

            for (const std::unique_ptr<MonitorRecord> &Record : m_Records)
            {
                if (!Record->Seen && Record->Connected)
                {
                    Record->Handle = nullptr;
                    Record->Connected = false;
                    Record->Components = Lifecycle::Destroy;
                    MarkChanged(*Record, MonitorChangeConnection);
                }
                if (Record.get() == m_ProxyHost && (!Record->Primary || !Record->Connected))
                    DropProxyHost();
            }

            EnumDisplayMonitors(nullptr, nullptr, MatchMonitor, reinterpret_cast<LPARAM>(this));
            std::stable_sort(m_Records.begin(), m_Records.end(), SortsBefore);

            if (!m_ProxyHost && m_ConnectedCount)
            {
                for (const std::unique_ptr<MonitorRecord> &Record : m_Records)
                {
                    if (Record->Connected && Record->Primary)
                    {
                        m_ProxyHost = Record.get();
                        if (m_Proxy)
                            m_Proxy->Attach(m_ProxyHost);
                        break;
                    }
                }
            }

            /* The proxy reports what changed for it: a new host, or a change of the host it follows */
            if (!m_ProxyHost)
                return;
            if (m_ProxyHost != OldHost)
            {
                if (OldHost)
                    MarkChanged(*OldHost, MonitorChangeProxyHost);
                MarkChanged(*m_ProxyHost, MonitorChangeProxyHost);
                m_ProxyChanges |= CompareHosts(Previous, *m_ProxyHost);
            }
            else
            {
                m_ProxyChanges |= m_ProxyHost->Changes;
            }
        }

        /* Reconciles the monitors behind one adapter; false when none of them is active */
        bool
        ReconcileMonitorsOf(
            _In_ const DISPLAY_DEVICEW &Adapter)
        {
            DISPLAY_DEVICEW Monitor = {};
            bool Attached = false;

            if (Adapter.StateFlags & DISPLAY_DEVICE_REMOTE)
                return false;

            Monitor.cb = sizeof(Monitor);
            for (DWORD Index = 0; EnumDisplayDevicesW(Adapter.DeviceName, Index, &Monitor, EDD_GET_DEVICE_INTERFACE_NAME); Index++)
            {
                if (!(Monitor.StateFlags & DISPLAY_DEVICE_ATTACHED))
                    continue;

                PCWSTR Device = nullptr;
                if (Monitor.DeviceID[0])
                    Device = Monitor.DeviceID;
                else if (EnumDisplayDevicesW(Adapter.DeviceName, Index, &Monitor, 0))
                    Device = Monitor.DeviceID[0] ? Monitor.DeviceID : Monitor.DeviceKey;

                /* Only the first active monitor of an adapter is connected; the rest are clones */
                bool Connected = false;
                if (Monitor.StateFlags & DISPLAY_DEVICE_ACTIVE)
                {
                    Connected = !Attached;
                    Attached = true;
                }
                ReconcileOne(Adapter, Device, Connected);
            }
            return Attached;
        }

        VOID
        ReconcileOne(
            _In_ const DISPLAY_DEVICEW &Adapter,
            _In_opt_ PCWSTR Device,
            _In_ bool Connected)
        {
            std::wstring Name;
            DEVMODEW Mode = {};
            RECT Display = {};

            try
            {
                Name = Device ? std::wstring(Device) : std::wstring(Adapter.DeviceName) + Adapter.DeviceKey;
            }
            catch (...)
            {
                return;
            }

            const bool Primary = Connected && (Adapter.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE);
            const DWORD Orientation = OrientationOf(Adapter.DeviceName);
            Mode.dmSize = sizeof(Mode);
            if (Orientation && EnumDisplaySettingsExW(Adapter.DeviceName, ENUM_CURRENT_SETTINGS, &Mode, EDS_ROTATEDMODE))
            {
                Display.left = Mode.dmPosition.x;
                Display.top = Mode.dmPosition.y;
                Display.right = Mode.dmPosition.x + static_cast<LONG>(Mode.dmPelsWidth);
                Display.bottom = Mode.dmPosition.y + static_cast<LONG>(Mode.dmPelsHeight);
            }

            MonitorRecord *Record = FindByDevice(Name.c_str());
            if (Record)
            {
                DWORD Changes = 0;

                if (Record->Connected != Connected)
                {
                    Changes |= MonitorChangeConnection;
                    Record->Components = Connected ? Lifecycle::Create : Lifecycle::Destroy;
                }
                if (!EqualRect(&Record->Display, &Display))
                    Changes |= MonitorChangeRect;
                if (Record->Orientation != Orientation)
                    Changes |= MonitorChangeOrientation;
                if (Record->Primary != Primary)
                    Changes |= MonitorChangePrimary;
                if (Changes)
                    MarkChanged(*Record, Changes);

                Record->Seen = true;
                Record->Connected = Connected;
                Record->Display = Display;
                Record->Orientation = Orientation;
                Record->Primary = Primary;
                if (Record == m_ProxyHost && (!Primary || !Connected))
                    DropProxyHost();
            }
            else
            {
                std::unique_ptr<MonitorRecord> Created(new (std::nothrow) MonitorRecord());
                if (!Created)
                    return;
                Created->Object = rt::Adopt(new (std::nothrow) ImmersiveMonitor(false));
                if (!Created->Object)
                    return;
                Created->Identity = static_cast<DWORD>(m_Records.size() + 1);
                Created->Connected = Connected;
                Created->Primary = Primary;
                Created->Display = Display;
                Created->Work = Display;
                Created->Orientation = Orientation;
                Created->Events = EventAdded | EventChanged;
                Created->Changes = NewMonitorChanges;
                Created->Components = Connected ? Lifecycle::Create : Lifecycle::Keep;
                Created->Device = std::move(Name);
                Created->Object->Attach(Created.get());
                Created->Object->SetSite(static_cast<IImmersiveMonitorManager *>(this));
                try
                {
                    m_Records.push_back(std::move(Created));
                }
                catch (...)
                {
                    return;
                }
                Record = m_Records.back().get();
            }

            if (Record->Connected)
                m_ConnectedCount++;
        }

        VOID
        DropProxyHost()
        {
            m_ProxyHost = nullptr;
            if (m_Proxy)
                m_Proxy->Attach(nullptr);
        }

        /* Gives each record whose rectangle matches this monitor its handle and work area */
        static BOOL CALLBACK
        MatchMonitor(
            _In_ HMONITOR Monitor,
            _In_ HDC Context,
            _In_ LPRECT Bounds,
            _In_ LPARAM Parameter)
        {
            MonitorManager *Self = reinterpret_cast<MonitorManager *>(Parameter);
            MONITORINFO Info = {};

            UNREFERENCED_PARAMETER(Context);
            UNREFERENCED_PARAMETER(Bounds);

            Info.cbSize = sizeof(Info);
            if (!GetMonitorInfoW(Monitor, &Info))
                return TRUE;
            for (const std::unique_ptr<MonitorRecord> &Record : Self->m_Records)
            {
                if (!EqualRect(&Info.rcMonitor, &Record->Display))
                    continue;
                if (Record->Handle != Monitor)
                    MarkChanged(*Record, MonitorChangeHandle);
                if (!EqualRect(&Record->Work, &Info.rcWork))
                    MarkChanged(*Record, MonitorChangeWorkArea);
                Record->Handle = Monitor;
                Record->Work = Info.rcWork;
            }
            return TRUE;
        }

        /* Connected monitors first, left to right by center and then top to bottom */
        static bool
        SortsBefore(
            _In_ const std::unique_ptr<MonitorRecord> &First,
            _In_ const std::unique_ptr<MonitorRecord> &Second)
        {
            if (First->Connected != Second->Connected)
                return First->Connected;
            if (!First->Connected)
                return false;

            const LONG FirstX = First->Display.left + (First->Display.right - First->Display.left) / 2;
            const LONG SecondX = Second->Display.left + (Second->Display.right - Second->Display.left) / 2;
            if (FirstX != SecondX)
                return FirstX < SecondX;
            const LONG FirstY = First->Display.top + (First->Display.bottom - First->Display.top) / 2;
            const LONG SecondY = Second->Display.top + (Second->Display.bottom - Second->Display.top) / 2;
            return FirstY < SecondY;
        }

        std::vector<std::unique_ptr<MonitorRecord>> m_Records;
        MonitorRecord *m_ProxyHost = nullptr;
        rt::ComPtr<ImmersiveMonitor> m_Proxy;
        rt::ComPtr<IUnknown> m_Filter;
        rt::ComPtr<IImmersiveWindowMessageService> m_Messages;
        ListenerList m_Listeners;
        UINT m_ConnectedCount = 0;
        DWORD m_MessageCookie = 0;
        DWORD m_HookCookie = 0;
        DWORD m_ProxyChanges = 0;
        bool m_Ready = false;
        /* Last, so it drains before anything its tasks may reach goes away */
        ish::TaskQueue m_Queue;
    };

    /*
     * ImmersiveMonitorNotificationServiceProxy: a shell component that listens to the monitor manager and
     * passes each notification on to its own listeners, under SID_IImmersiveMonitorServiceProxy.
     */
    class MonitorNotificationProxy final
        : public ish::Component<MonitorNotificationProxy, IImmersiveMonitorNotificationService, IImmersiveMonitorNotification>
    {
    public:
        HRESULT
        Initialize() noexcept
        {
            return m_Services.Add(SID_MonitorServiceProxy);
        }

        STDMETHODIMP
        SubscribeToServices(
            IServiceProvider *Shell) override
        {
            rt::ComPtr<IImmersiveMonitorNotificationService> Monitors;
            HRESULT Status;

            Status = Shell->QueryService(SID_MonitorService, __uuidof(IImmersiveMonitorNotificationService), Monitors.PutVoid());
            if (FAILED(Status))
                return Status;
            return Monitors->Register(static_cast<IImmersiveMonitorNotification *>(this), &m_Cookie);
        }

        STDMETHODIMP
        UnsubscribeFromServices(
            IServiceProvider *Shell) override
        {
            rt::ComPtr<IImmersiveMonitorNotificationService> Monitors;
            HRESULT Status = S_OK;

            m_Listeners.Clear();
            if (!m_Cookie)
                return S_OK;
            Status = Shell->QueryService(SID_MonitorService, __uuidof(IImmersiveMonitorNotificationService), Monitors.PutVoid());
            if (SUCCEEDED(Status))
            {
                Status = Monitors->Unregister(m_Cookie);
                m_Cookie = 0;
            }
            return Status;
        }

        STDMETHODIMP
        Register(
            IImmersiveMonitorNotification *Sink,
            DWORD *Cookie) override
        {
            if (!Cookie)
                return E_POINTER;
            return m_Listeners.Add(Sink, Cookie);
        }

        STDMETHODIMP
        Unregister(
            DWORD Cookie) override
        {
            return m_Listeners.Remove(Cookie);
        }

        /* One pool task tells every listener, in registration order */
        STDMETHODIMP
        MonitorAdded(
            IImmersiveMonitor *Monitor) override
        {
            rt::ComPtr<IImmersiveMonitor> Subject(Monitor);
            std::vector<rt::ComPtr<IImmersiveMonitorNotification>> Sinks = m_Listeners.Sinks();

            m_Queue.Post([Subject, Sinks]()
            {
                for (const rt::ComPtr<IImmersiveMonitorNotification> &Sink : Sinks)
                    Sink->MonitorAdded(Subject.Get());
            });
            return S_OK;
        }

        STDMETHODIMP
        DisplaySettingsChange(
            IImmersiveMonitor *Monitor,
            DWORD Flags) override
        {
            rt::ComPtr<IImmersiveMonitor> Subject(Monitor);
            std::vector<rt::ComPtr<IImmersiveMonitorNotification>> Sinks = m_Listeners.Sinks();

            m_Queue.Post([Subject, Sinks, Flags]()
            {
                for (const rt::ComPtr<IImmersiveMonitorNotification> &Sink : Sinks)
                    Sink->DisplaySettingsChange(Subject.Get(), Flags);
            });
            return S_OK;
        }

    protected:
        HRESULT
        OnShutdown(
            _In_ IProfferService *Proffer) noexcept override
        {
            UNREFERENCED_PARAMETER(Proffer);
            m_Queue.Drain();
            return S_OK;
        }

    private:
        ListenerList m_Listeners;
        DWORD m_Cookie = 0;
        ish::TaskQueue m_Queue;
    };
}

HRESULT
CreateMonitorNotificationProxy(
    _In_ REFIID Iid,
    _Outptr_ void **Result) noexcept
{
    return ish::CreateInstanceOf<MonitorNotificationProxy>(Iid, Result);
}

HRESULT
CreateMonitorManager(
    _In_ REFIID Iid,
    _Outptr_ void **Result) noexcept
{
    return ish::CreateInstanceOf<MonitorManager>(Iid, Result);
}
