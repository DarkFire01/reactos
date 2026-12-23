/*
 * PROJECT:     ReactOS Application Activation Manager
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     The Launch activated event args the activation manager hands to an application
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "activationmanager.hpp"

using StringMap = wfc::IMap<HSTRING, IInspectable *>;

namespace
{
    /* Stores boxed values in the PropertySet combase sends; the first failure sticks */
    class SetWriter
    {
    public:
        explicit SetWriter(
            _In_ wfc::IPropertySet *Set) noexcept
        {
            const rt::StringReference Name(L"Windows.Foundation.PropertyValue");

            m_Status = Set->QueryInterface(__uuidof(StringMap), m_Map.PutVoid());
            if (SUCCEEDED(m_Status))
                m_Status = RoGetActivationFactory(Name.Get(), __uuidof(wf::IPropertyValueStatics), m_Values.PutVoid());
        }

        HRESULT Status() const noexcept { return m_Status; }

        void
        UInt32(
            _In_ PCWSTR Key,
            _In_ UINT32 Value)
        {
            if (SUCCEEDED(m_Status))
                Store(Key, [&](IInspectable **Box) { return m_Values->CreateUInt32(Value, Box); });
        }

        void
        Int32(
            _In_ PCWSTR Key,
            _In_ INT32 Value)
        {
            if (SUCCEEDED(m_Status))
                Store(Key, [&](IInspectable **Box) { return m_Values->CreateInt32(Value, Box); });
        }

        void
        UInt64(
            _In_ PCWSTR Key,
            _In_ UINT64 Value)
        {
            if (SUCCEEDED(m_Status))
                Store(Key, [&](IInspectable **Box) { return m_Values->CreateUInt64(Value, Box); });
        }

        void
        Boolean(
            _In_ PCWSTR Key,
            _In_ bool Value)
        {
            if (SUCCEEDED(m_Status))
                Store(Key, [&](IInspectable **Box) { return m_Values->CreateBoolean(Value, Box); });
        }

        void
        Guid(
            _In_ PCWSTR Key,
            _In_ const GUID &Value)
        {
            if (SUCCEEDED(m_Status))
                Store(Key, [&](IInspectable **Box) { return m_Values->CreateGuid(Value, Box); });
        }

        void
        String(
            _In_ PCWSTR Key,
            _In_opt_ HSTRING Value)
        {
            if (SUCCEEDED(m_Status))
                Store(Key, [&](IInspectable **Box) { return m_Values->CreateString(Value, Box); });
        }

        /* Objects are only written when there is one */
        void
        Object(
            _In_ PCWSTR Key,
            _In_opt_ IInspectable *Value)
        {
            if (SUCCEEDED(m_Status) && Value)
                Store(Key, [&](IInspectable **Box) { *Box = Value; Value->AddRef(); return S_OK; });
        }

    private:
        template <class Make>
        void
        Store(
            _In_ PCWSTR Key,
            _In_ Make &&Box)
        {
            rt::ComPtr<IInspectable> Value;
            const rt::StringReference Name(Key);
            boolean Replaced;

            m_Status = Box(Value.Put());
            if (SUCCEEDED(m_Status))
                m_Status = m_Map->Insert(Name.Get(), Value.Get(), &Replaced);
        }

        rt::ComPtr<StringMap> m_Map;
        rt::ComPtr<wf::IPropertyValueStatics> m_Values;
        HRESULT m_Status;
    };

    class LaunchArgs final
        : public rt::Object<LaunchArgs, waa::IActivatedEventArgs, waa::IActivatedEventArgsWithUser, rt::Cloaked<IActivatedArgsInitializer>,
                            rt::Cloaked<IActivatedArgsInternal>, waa::IApplicationViewActivatedEventArgs, waa::IViewSwitcherProvider,
                            rt::Cloaked<IActivatedArgsMultiview>, waa::IPrelaunchActivatedEventArgs, waa::ILaunchActivatedEventArgs,
                            waa::ILaunchActivatedEventArgs2, rt::Cloaked<IPropertySetMarshal>>
    {
    public:
        static constexpr ULONG WeakReferenceSlot = 5;
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.Activation.LaunchActivatedEventArgs"; }

        HRESULT
        Load(
            _In_opt_ HSTRING Arguments,
            _In_opt_ HSTRING TileId)
        {
            HRESULT Status = m_Arguments.Duplicate(Arguments);
            if (SUCCEEDED(Status))
                Status = m_TileId.Duplicate(TileId);
            return Status;
        }

        /* IActivatedEventArgs */
        STDMETHODIMP
        get_Kind(
            waa::ActivationKind *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = waa::ActivationKind_Launch;
            return S_OK;
        }

        STDMETHODIMP
        get_PreviousExecutionState(
            waa::ApplicationExecutionState *Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            *Value = static_cast<waa::ApplicationExecutionState>(m_Previous);
            return S_OK;
        }

        STDMETHODIMP
        get_SplashScreen(
            waa::ISplashScreen **Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            *Value = reinterpret_cast<waa::ISplashScreen *>(m_Splash.Get());
            if (*Value)
                (*Value)->AddRef();
            return S_OK;
        }

        /* IActivatedEventArgsWithUser: users are an application side notion here */
        STDMETHODIMP
        get_User(
            ABI::Windows::System::IUser **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            return S_OK;
        }

        /* IActivatedArgsInitializer: what the activation manager knows, set once */
        STDMETHODIMP
        Initialize(
            UINT64 UserContext,
            HSTRING ContractId,
            INT32 PreviousExecutionState,
            boolean Prelaunch,
            boolean IsForeground,
            UINT64 ActivationId,
            GUID *ActivityId) override
        {
            std::scoped_lock Lock(m_Lock);
            if (m_Initialized)
            {
                RoOriginateError(E_UNEXPECTED, nullptr);
                return E_UNEXPECTED;
            }

            /* Only the Windows.Launch contract makes this class, so the kind stays Launch */
            UNREFERENCED_PARAMETER(ContractId);
            m_UserContext = UserContext;
            m_Previous = PreviousExecutionState;
            m_Prelaunch = Prelaunch != FALSE;
            m_Foreground = IsForeground != FALSE;
            m_ActivationId = ActivationId;
            if (ActivityId)
                m_ActivityId = *ActivityId;
            m_Initialized = true;
            return S_OK;
        }

        STDMETHODIMP
        InitializeViewDependent(
            INT32 PreviousExecutionState,
            INT32 CurrentlyShownViewId,
            IInspectable *SplashScreen,
            boolean IsHolographic) override
        {
            std::scoped_lock Lock(m_Lock);
            if (SplashScreen)
                m_Splash = SplashScreen;
            m_Previous = PreviousExecutionState;
            m_Holographic = IsHolographic != FALSE;
            if (!m_ShownViewId)
                m_ShownViewId = CurrentlyShownViewId;
            return S_OK;
        }

        /* IActivatedArgsInternal */
        STDMETHODIMP
        get_UserContext(
            UINT64 *Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            *Value = m_UserContext;
            return S_OK;
        }

        STDMETHODIMP
        put_UserContext(
            UINT64 Value) override
        {
            std::scoped_lock Lock(m_Lock);
            m_UserContext = Value;
            return S_OK;
        }

        STDMETHODIMP
        get_IsHolographic(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            *Value = m_Holographic;
            return S_OK;
        }

        STDMETHODIMP
        get_IsForegroundActivation(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            *Value = m_Foreground;
            return S_OK;
        }

        STDMETHODIMP
        get_ActivationValueSetReference(
            IInspectable **Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            return m_ValueSet.CopyTo(Value);
        }

        STDMETHODIMP
        put_ActivationValueSetReference(
            IInspectable *Value) override
        {
            std::scoped_lock Lock(m_Lock);
            m_ValueSet = Value;
            return S_OK;
        }

        STDMETHODIMP
        get_ActivationManagerId(
            UINT64 *Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            *Value = m_ActivationId;
            return S_OK;
        }

        STDMETHODIMP
        get_ActivationManagerActivityId(
            GUID *Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            *Value = m_ActivityId;
            return S_OK;
        }

        /* IApplicationViewActivatedEventArgs */
        STDMETHODIMP
        get_CurrentlyShownApplicationViewId(
            INT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            *Value = m_ShownViewId;
            return S_OK;
        }

        /* IViewSwitcherProvider */
        STDMETHODIMP
        get_ViewSwitcher(
            ABI::Windows::UI::ViewManagement::IActivationViewSwitcher **Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            *Value = reinterpret_cast<ABI::Windows::UI::ViewManagement::IActivationViewSwitcher *>(m_ViewSwitcher.Get());
            if (*Value)
                m_ViewSwitcher->AddRef();
            return S_OK;
        }

        /* IActivatedArgsMultiview */
        STDMETHODIMP
        get_ActivationViewSwitcher(
            IInspectable **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            std::scoped_lock Lock(m_Lock);
            if (!m_ViewSwitcher)
                return E_NOINTERFACE;
            return m_ViewSwitcher.CopyTo(Value);
        }

        STDMETHODIMP
        put_ActivationViewSwitcher(
            IInspectable *Value) override
        {
            std::scoped_lock Lock(m_Lock);
            if (m_ViewSwitcher)
                return E_UNEXPECTED;
            m_ViewSwitcher = Value;
            return S_OK;
        }

        STDMETHODIMP
        get_Properties(
            MultiviewProperties *Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            *Value = m_Multiview;
            return S_OK;
        }

        STDMETHODIMP
        put_Properties(
            const MultiviewProperties *Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            m_Multiview = *Value;
            return S_OK;
        }

        /* IPrelaunchActivatedEventArgs */
        STDMETHODIMP
        get_PrelaunchActivated(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            *Value = m_Prelaunch;
            return S_OK;
        }

        /* ILaunchActivatedEventArgs */
        STDMETHODIMP
        get_Arguments(
            HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            return m_Arguments.CopyTo(Value);
        }

        STDMETHODIMP
        get_TileId(
            HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            return m_TileId.CopyTo(Value);
        }

        /* ILaunchActivatedEventArgs2: secondary tiles are not launched through here */
        STDMETHODIMP
        get_TileActivatedInfo(
            waa::ITileActivatedInfo **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            return S_OK;
        }

        /* IPropertySetMarshal: the keys the application's LaunchActivatedEventArgs factory reads back */
        STDMETHODIMP
        MarshalObjectToPropertySet(
            wfc::IPropertySet *Set) override
        {
            if (!Set)
                return E_POINTER;
            SetWriter Writer(Set);
            std::scoped_lock Lock(m_Lock);

            Writer.UInt32(L"ActivationKind", waa::ActivationKind_Launch);
            Writer.UInt32(L"PreviousExecutionState", static_cast<UINT32>(m_Previous));
            Writer.UInt64(L"UserContext", m_UserContext);
            Writer.Object(L"SplashScreen", m_Splash.Get());
            Writer.Object(L"ActivationValueSetReference", m_ValueSet.Get());
            Writer.Boolean(L"IsForeground", m_Foreground);
            Writer.Boolean(L"IsHolographic", m_Holographic);
            Writer.Boolean(L"IsInitialized", m_Initialized);
            Writer.UInt64(L"AamActivationId", m_ActivationId);
            Writer.Guid(L"AamActivityId", m_ActivityId);

            Writer.Int32(L"CurrentlyShownApplicationViewId", m_ShownViewId);
            Writer.Object(L"ViewSwitcher", m_ViewSwitcher.Get());
            Writer.UInt64(L"MultiView:AamActivationId", m_Multiview.ActivationId);
            Writer.Boolean(L"IsApplicationMultiviewActivationPolicyEnabled", m_Multiview.PolicyEnabled != FALSE);
            Writer.Boolean(L"PrelaunchActivated", m_Prelaunch);

            Writer.String(L"Arguments", m_Arguments.Get());
            Writer.String(L"TileId", m_TileId.Get());
            return Writer.Status();
        }

    private:
        std::mutex m_Lock;
        bool m_Initialized = false;
        INT32 m_Previous = waa::ApplicationExecutionState_NotRunning;
        UINT64 m_UserContext = 0;
        rt::ComPtr<IInspectable> m_Splash;
        rt::ComPtr<IInspectable> m_ValueSet;
        bool m_Foreground = false;
        bool m_Holographic = false;
        bool m_Prelaunch = false;
        UINT64 m_ActivationId = 0;
        GUID m_ActivityId = {};
        INT32 m_ShownViewId = 0;
        rt::ComPtr<IInspectable> m_ViewSwitcher;
        MultiviewProperties m_Multiview = {};
        rt::String m_Arguments;
        rt::String m_TileId;
    };
}

HRESULT
AmCreateLaunchArgs(
    _In_ HSTRING Arguments,
    _In_ HSTRING TileId,
    _Outptr_ IActivatedArgsInitializer **Args) noexcept
{
    rt::ComPtr<LaunchArgs> Created = rt::Make<LaunchArgs>();
    HRESULT Status;

    *Args = nullptr;
    if (!Created)
        return E_OUTOFMEMORY;
    Status = Created->Load(Arguments, TileId);
    if (FAILED(Status))
        return Status;
    *Args = static_cast<IActivatedArgsInitializer *>(Created.Detach());
    return S_OK;
}
