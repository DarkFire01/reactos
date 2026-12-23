/*
 * PROJECT:     ReactOS Immersive Shell
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shell experience manager factory: one manager per shell experience, made on first use
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "twinui.hpp"
#include <windows.foundation.h>

namespace
{
    namespace wf = ABI::Windows::Foundation;

    /* Windows.Internal.Shell.Experience.IMeetNowExperienceManagerFactory, which also takes the id */
    struct __declspec(uuid("6114579d-0b09-4fb0-8b9d-a7e30b3fcde8")) __declspec(novtable) IMeetNowExperienceManagerFactory : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE GetExperienceManager(PCWSTR ExperienceId, IServiceProvider *Shell, IInspectable **Manager) = 0;
    };

    /* How a manager comes into being */
    enum class Source
    {
        /* A class of twinui.dll itself */
        Internal,
        /* An out of module factory, through IIndividualExperienceManagerFactory */
        Factory,
        /* The jump view factory, through IMeetNowExperienceManagerFactory */
        MeetNow
    };

    struct Experience
    {
        PCWSTR Id;
        Source From;
        GUID Factory;
    };

    constexpr GUID NoFactory = {};

    /* Ordered as on Windows 11 26100; the index is the slot of the manager's cache */
    constexpr Experience Experiences[] = {
        { L"Windows.Internal.ShellExperience.ActionCenter", Source::Factory, { 0x8f7d49df, 0xf271, 0x4913, { 0x8a, 0x85, 0xf7, 0x3a, 0xcc, 0xe3, 0x11, 0x38 } } },
        { L"Windows.Internal.ShellExperience.ControlCenter", Source::Factory, { 0xa5f89494, 0x76c3, 0x4a05, { 0x8b, 0xb4, 0x8e, 0xa5, 0x00, 0xa3, 0x20, 0x8a } } },
        { L"Windows.Internal.ShellExperience.Cortana", Source::Factory, { 0x3c925f4e, 0xf236, 0x4bcf, { 0x93, 0x30, 0xf1, 0x5b, 0x8a, 0xd8, 0x76, 0x5b } } },
        { L"Windows.Internal.ShellExperience.DeviceDiscovery", Source::Internal, NoFactory },
        { L"Windows.Internal.ShellExperience.DevicePicker", Source::Internal, NoFactory },
        { L"Windows.Internal.ShellExperience.DisplayTopology", Source::Internal, NoFactory },
        { L"Windows.Internal.ShellExperience.ImeStatusNotification", Source::Factory, { 0x4ef5d9a8, 0x0116, 0x4c93, { 0x81, 0x42, 0x0a, 0xb9, 0x3a, 0xb6, 0x03, 0xa5 } } },
        { L"Windows.Internal.ShellExperience.InputDial", Source::Internal, NoFactory },
        { L"Windows.Internal.ShellExperience.Insights", Source::Factory, { 0x018ba427, 0xf311, 0x44fd, { 0x8a, 0xa1, 0xab, 0xee, 0xb5, 0x77, 0x39, 0xd9 } } },
        { L"Windows.Internal.ShellExperience.Host", Source::Internal, NoFactory },
        { L"Windows.Internal.ShellExperience.JumpView", Source::Factory, { 0x95b4aba8, 0x6d5b, 0x4f99, { 0x9a, 0x9d, 0x4a, 0x5e, 0xf4, 0xc7, 0x5a, 0xfd } } },
        { L"Windows.Internal.ShellExperience.LockScreen", Source::Factory, { 0xb2d7135c, 0x01db, 0x4ee1, { 0xaa, 0x28, 0x87, 0xac, 0x79, 0x0c, 0x5d, 0x1e } } },
        { L"Windows.Internal.ShellExperience.MeetNow", Source::MeetNow, { 0x95b4aba8, 0x6d5b, 0x4f99, { 0x9a, 0x9d, 0x4a, 0x5e, 0xf4, 0xc7, 0x5a, 0xfd } } },
        { L"Windows.Internal.ShellExperience.NetworkFlyout", Source::Factory, { 0x28bd0de4, 0x6a02, 0x47cf, { 0xad, 0xb0, 0x05, 0x70, 0x62, 0x30, 0x47, 0xb2 } } },
        { L"Windows.Internal.ShellExperience.PenWorkspace", Source::Internal, NoFactory },
        { L"Windows.Internal.ShellExperience.PeopleBarFlyout", Source::Factory, { 0xc2303761, 0x3d88, 0x4ba0, { 0x9d, 0x05, 0xd2, 0xc0, 0x3a, 0xe8, 0xfc, 0x02 } } },
        { L"Windows.Internal.ShellExperience.PeopleBarJumpView", Source::Factory, { 0xdb3e3cfa, 0x4cee, 0x4427, { 0xa2, 0xeb, 0x33, 0xf8, 0x55, 0x34, 0xb7, 0xf3 } } },
        { L"Windows.Internal.ShellExperience.QuickConnect", Source::Factory, { 0x8874e3b6, 0x1898, 0x4f93, { 0x84, 0xa1, 0x80, 0x55, 0xd2, 0x95, 0x61, 0x7b } } },
        { L"Windows.Internal.ShellExperience.ScreenClipping", Source::Factory, { 0xc7ea3783, 0x77e7, 0x47b7, { 0xa6, 0x8d, 0xa2, 0x98, 0xcc, 0x90, 0x21, 0x26 } } },
        { L"Windows.Internal.ShellExperience.SearchApp", Source::Factory, { 0xc84471ec, 0xfd16, 0x4832, { 0xaa, 0x65, 0x7d, 0xd1, 0x97, 0xda, 0x6f, 0x2f } } },
        { L"Windows.Internal.ShellExperience.SharePicker", Source::Internal, NoFactory },
        { L"Windows.Internal.ShellExperience.ShoulderTap", Source::Factory, { 0x21f71dd1, 0x2398, 0x4150, { 0x82, 0x5a, 0xcb, 0xde, 0x00, 0x27, 0x2e, 0xe4 } } },
        { L"Windows.Internal.ShellExperience.SoftLanding", Source::Internal, NoFactory },
        { L"Windows.Internal.ShellExperience.StartMenu", Source::Factory, CLSID_StartExperienceFactory },
        { L"Windows.Internal.ShellExperience.TaskContinuityActivities", Source::Factory, { 0xb3584e15, 0xeb81, 0x4a06, { 0xae, 0xe4, 0x38, 0xb4, 0xda, 0xe7, 0x1c, 0x54 } } },
        { L"Windows.Internal.ShellExperience.Test", Source::Internal, NoFactory },
        { L"Windows.Internal.ShellExperience.ToastCenter", Source::Factory, { 0x324c321b, 0xd91a, 0x451c, { 0xab, 0x3c, 0x36, 0x2a, 0x78, 0x49, 0x77, 0x3d } } },
        { L"Windows.Internal.ShellExperience.TrayBatteryFlyout", Source::Internal, NoFactory },
        { L"Windows.Internal.ShellExperience.TrayClockFlyout", Source::Internal, NoFactory },
        { L"Windows.Internal.ShellExperience.MtcUvc", Source::Internal, NoFactory },
        { L"Windows.Internal.ShellExperience.VirtualTouchpad", Source::Factory, { 0x95f39bd0, 0xa301, 0x49bf, { 0xb8, 0x0c, 0x01, 0x7f, 0x56, 0x16, 0xb2, 0x6a } } },
    };

    constexpr size_t StartMenuIndex = 23;

    HRESULT
    CreateFromFactory(
        _In_ REFCLSID Factory,
        _In_ IServiceProvider *Shell,
        _Outptr_ IInspectable **Manager)
    {
        rt::ComPtr<IIndividualExperienceManagerFactory> Maker;
        const HRESULT Status = CoCreateInstance(Factory, nullptr, CLSCTX_ALL, __uuidof(IIndividualExperienceManagerFactory), Maker.PutVoid());
        if (FAILED(Status))
            return Status;
        return Maker->GetExperienceManager(Shell, Manager);
    }

    HRESULT
    CreateManager(
        _In_ size_t Index,
        _In_ IServiceProvider *Shell,
        _Outptr_ IInspectable **Manager)
    {
        const Experience &Entry = Experiences[Index];

        *Manager = nullptr;
        switch (Entry.From)
        {
            case Source::Factory:
            {
                /* Start looks for a test override of its factory first */
                if (Index == StartMenuIndex && SUCCEEDED(CreateFromFactory(CLSID_StartExperienceOverride, Shell, Manager)))
                    return S_OK;
                return CreateFromFactory(Entry.Factory, Shell, Manager);
            }
            case Source::MeetNow:
            {
                rt::ComPtr<IMeetNowExperienceManagerFactory> Maker;
                const HRESULT Status = CoCreateInstance(Entry.Factory, nullptr, CLSCTX_ALL, __uuidof(IMeetNowExperienceManagerFactory), Maker.PutVoid());
                if (FAILED(Status))
                    return Status;
                return Maker->GetExperienceManager(Entry.Id, Shell, Manager);
            }
            default:
                return CreateInternalExperienceManager(Entry.Id, Shell, Manager);
        }
    }

    class ExperienceManagerFactory final
        : public rt::Object<ExperienceManagerFactory, IShellExperienceManagerFactory, IImmersiveShellComponent, IObjectWithSite, IServiceProvider>
    {
    public:
        static constexpr bool WeakReferences = false;

        static constexpr std::wstring_view
        ClassName() noexcept
        {
            return L"Windows.Internal.Shell.Experience.ShellExperienceManagerFactory";
        }

        static std::span<const IID>
        IidList() noexcept
        {
            static const IID List[] = {
                __uuidof(IInspectable), IID_IObjectWithSite, __uuidof(IImmersiveShellComponent),
                IID_IServiceProvider, IID_IAgileObject, __uuidof(IShellExperienceManagerFactory)
            };
            return List;
        }

        HRESULT
        Initialize() noexcept
        {
            return m_Services.Add(SID_ExperienceManagerFactory);
        }

        STDMETHODIMP
        GetExperienceManager(
            HSTRING ExperienceId,
            IInspectable **Manager) override
        {
            rt::ComPtr<IInspectable> Created;
            rt::ComPtr<IServiceProvider> Shell;
            size_t Index = 0;
            HRESULT Status;

            if (!Manager)
                return E_POINTER;
            *Manager = nullptr;
            {
                std::shared_lock Lock(m_Lock);
                if (!m_Ready)
                    return IshNotReady;
            }

            const PCWSTR Requested = WindowsGetStringRawBuffer(ExperienceId, nullptr);
            while (Index < ARRAYSIZE(Experiences) && CompareStringOrdinal(Experiences[Index].Id, -1, Requested, -1, FALSE) != CSTR_EQUAL)
                Index++;
            if (Index == ARRAYSIZE(Experiences))
                return E_INVALIDARG;

            Created = Resolve(Index);
            if (Created)
            {
                *Manager = Created.Detach();
                return S_OK;
            }

            Status = m_Site.Get(IID_IServiceProvider, Shell.PutVoid());
            if (FAILED(Status))
                return Status;
            Status = CreateManager(Index, Shell.Get(), Created.Put());
            if (FAILED(Status))
                return Status;

            /* Another caller may have made the same manager meanwhile; the first one made is kept */
            std::unique_lock Lock(m_Lock);
            if (!m_Ready)
                return IshNotReady;
            rt::ComPtr<IInspectable> Existing = ResolveLocked(Index);
            if (Existing)
            {
                *Manager = Existing.Detach();
                return S_OK;
            }
            rt::ComPtr<IWeakReferenceSource> Source;
            Status = Created->QueryInterface(__uuidof(IWeakReferenceSource), Source.PutVoid());
            if (SUCCEEDED(Status))
            {
                m_Cache[Index].Reset();
                Status = Source->GetWeakReference(m_Cache[Index].Put());
            }
            if (FAILED(Status))
                return Status;
            *Manager = Created.Detach();
            return S_OK;
        }

        STDMETHODIMP
        PublishServices(
            IServiceProvider *Shell,
            IProfferService *Proffer) override
        {
            m_Site.Set(Shell);
            SetReady(true);
            return m_Services.Publish(static_cast<IServiceProvider *>(this), Proffer);
        }

        STDMETHODIMP
        SubscribeToServices(
            IServiceProvider *Shell) override
        {
            UNREFERENCED_PARAMETER(Shell);
            return S_OK;
        }

        /* The host experience must come up; the others are made early so they are ready when asked for */
        STDMETHODIMP
        PerformDelayedInitialization() override
        {
            static constexpr PCWSTR Early[] = {
                L"Windows.Internal.ShellExperience.ScreenClipping",
                L"Windows.Internal.ShellExperience.PenWorkspace",
                L"Windows.Internal.ShellExperience.NetworkFlyout"
            };
            rt::ComPtr<IInspectable> Manager;
            HRESULT Status;

            Status = GetById(L"Windows.Internal.ShellExperience.Host", Manager);
            if (FAILED(Status) && Status != E_NOTIMPL)
                return Status;
            for (PCWSTR Id : Early)
                GetById(Id, Manager);
            return S_OK;
        }

        STDMETHODIMP
        UnsubscribeFromServices(
            IServiceProvider *Shell) override
        {
            UNREFERENCED_PARAMETER(Shell);

            SetReady(false);
            for (size_t Index = 0; Index < ARRAYSIZE(Experiences); Index++)
            {
                rt::ComPtr<wf::IClosable> Closable;
                rt::ComPtr<IWeakReference> Reference;
                {
                    std::unique_lock Lock(m_Lock);
                    Reference = m_Cache[Index];
                }
                if (Reference)
                    Reference->Resolve(__uuidof(wf::IClosable), reinterpret_cast<IInspectable **>(Closable.Put()));
                if (Closable)
                    Closable->Close();
            }
            return S_OK;
        }

        STDMETHODIMP
        ShutdownServices(
            IProfferService *Proffer) override
        {
            m_Services.Revoke(Proffer);
            return S_OK;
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

        STDMETHODIMP
        QueryService(
            REFGUID Service,
            REFIID Iid,
            void **Result) override
        {
            return ish::ComponentQueryService(m_Services, m_Site, Identity(), Service, Iid, Result);
        }

    private:
        VOID
        SetReady(
            _In_ bool Ready)
        {
            std::unique_lock Lock(m_Lock);
            m_Ready = Ready;
        }

        HRESULT
        GetById(
            _In_ PCWSTR Id,
            _Inout_ rt::ComPtr<IInspectable> &Manager)
        {
            HSTRING_HEADER Header;
            HSTRING Name;
            HRESULT Status;

            Manager.Reset();
            Status = WindowsCreateStringReference(Id, static_cast<UINT32>(wcslen(Id)), &Header, &Name);
            if (FAILED(Status))
                return Status;
            return GetExperienceManager(Name, Manager.Put());
        }

        rt::ComPtr<IInspectable>
        Resolve(
            _In_ size_t Index)
        {
            std::unique_lock Lock(m_Lock);
            return ResolveLocked(Index);
        }

        rt::ComPtr<IInspectable>
        ResolveLocked(
            _In_ size_t Index)
        {
            rt::ComPtr<IInspectable> Live;
            if (m_Cache[Index])
                m_Cache[Index]->Resolve(__uuidof(IInspectable), Live.Put());
            return Live;
        }

        std::shared_mutex m_Lock;
        bool m_Ready = false;
        rt::ComPtr<IWeakReference> m_Cache[ARRAYSIZE(Experiences)];
        ish::ServiceTable m_Services;
        ish::Site m_Site;
    };

    const ish::ComponentClass ShellClasses[] = {
        { &CLSID_WindowMessageService, CreateWindowMessageService },
        { &CLSID_ShellHookService, CreateShellHookService },
        { &CLSID_MonitorManager, CreateMonitorManager },
        { &CLSID_ExperienceManagerFactory, CreateExperienceManagerFactory },
        { &CLSID_MonitorNotificationProxy, CreateMonitorNotificationProxy },
        { &CLSID_ShellExperienceDispatcher, CreateShellExperienceDispatcher },
        { &CLSID_HotkeyNotification, CreateHotkeyNotification },
    };

    /* ImmersiveShellComponentCreator: makes twinui's shell components for the creation behavior */
    class ComponentCreator final : public ish::Object<ComponentCreator, IImmersiveComponentCreator>
    {
    public:
        HRESULT
        Initialize() noexcept
        {
            return S_OK;
        }

        STDMETHODIMP
        CreateComponent(
            REFCLSID ClassId,
            REFIID Iid,
            void **Component) override
        {
            return ish::CreateFromClasses(ShellClasses, ARRAYSIZE(ShellClasses), ClassId, Iid, Component);
        }
    };
}

HRESULT
CreateExperienceManagerFactory(
    _In_ REFIID Iid,
    _Outptr_ void **Result) noexcept
{
    return ish::CreateInstanceOf<ExperienceManagerFactory>(Iid, Result);
}

HRESULT
CreateComponentCreator(
    _In_ REFIID Iid,
    _Outptr_ void **Result) noexcept
{
    return ish::CreateInstanceOf<ComponentCreator>(Iid, Result);
}
