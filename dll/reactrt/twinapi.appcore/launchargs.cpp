/*
 * PROJECT:     ReactOS Application Model Core
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.ApplicationModel.Activation.LaunchActivatedEventArgs, rebuilt from its by-value PropertySet
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "appcore.hpp"

using StringMap = wfc::IMap<HSTRING, IInspectable *>;

namespace
{
    /* Reads one key of the by-value PropertySet; a key the format requires must be there */
    class SetReader
    {
    public:
        explicit SetReader(
            wfc::IPropertySet *Set) noexcept
        {
            m_Status = Set->QueryInterface(__uuidof(StringMap), m_Map.PutVoid());
        }

        HRESULT Status() const noexcept { return m_Status; }

        /* A value of a required key as an IPropertyValue */
        HRESULT
        Value(
            _In_ const wchar_t *Key,
            _Out_ rt::ComPtr<wf::IPropertyValue> &Property)
        {
            rt::ComPtr<IInspectable> Found;
            const rt::StringReference Name(Key);

            if (FAILED(m_Status))
                return m_Status;
            HRESULT Status = m_Map->Lookup(Name.Get(), Found.Put());
            if (SUCCEEDED(Status))
                Status = Found.As(Property);
            return Status;
        }

        /* An object of an optional key as Iid, null when the key is absent */
        HRESULT
        Object(
            _In_ const wchar_t *Key,
            _In_ REFIID Iid,
            _Out_ rt::ComPtr<IInspectable> &Out)
        {
            rt::ComPtr<IInspectable> Found;
            const rt::StringReference Name(Key);

            Out.Reset();
            if (FAILED(m_Status))
                return m_Status;
            if (FAILED(m_Map->Lookup(Name.Get(), Found.Put())) || !Found)
                return S_OK;
            return Found->QueryInterface(Iid, Out.PutVoid());
        }

        HRESULT
        UInt32(
            _In_ const wchar_t *Key,
            _Out_ UINT32 &Out)
        {
            rt::ComPtr<wf::IPropertyValue> Property;
            HRESULT Status = Value(Key, Property);
            return SUCCEEDED(Status) ? Property->GetUInt32(&Out) : Status;
        }

        HRESULT
        Int32(
            _In_ const wchar_t *Key,
            _Out_ INT32 &Out)
        {
            rt::ComPtr<wf::IPropertyValue> Property;
            HRESULT Status = Value(Key, Property);
            return SUCCEEDED(Status) ? Property->GetInt32(&Out) : Status;
        }

        HRESULT
        UInt64(
            _In_ const wchar_t *Key,
            _Out_ UINT64 &Out)
        {
            rt::ComPtr<wf::IPropertyValue> Property;
            HRESULT Status = Value(Key, Property);
            return SUCCEEDED(Status) ? Property->GetUInt64(&Out) : Status;
        }

        HRESULT
        Boolean(
            _In_ const wchar_t *Key,
            _Out_ bool &Out)
        {
            rt::ComPtr<wf::IPropertyValue> Property;
            boolean Read = FALSE;
            HRESULT Status = Value(Key, Property);
            if (SUCCEEDED(Status))
                Status = Property->GetBoolean(&Read);
            Out = Read != FALSE;
            return Status;
        }

        HRESULT
        Guid(
            _In_ const wchar_t *Key,
            _Out_ GUID &Out)
        {
            rt::ComPtr<wf::IPropertyValue> Property;
            HRESULT Status = Value(Key, Property);
            return SUCCEEDED(Status) ? Property->GetGuid(&Out) : Status;
        }

        HRESULT
        String(
            _In_ const wchar_t *Key,
            _Out_ rt::String &Out)
        {
            rt::ComPtr<wf::IPropertyValue> Property;
            HRESULT Status = Value(Key, Property);
            return SUCCEEDED(Status) ? Property->GetString(Out.Put()) : Status;
        }

    private:
        rt::ComPtr<StringMap> m_Map;
        HRESULT m_Status;
    };

    class SetWriter
    {
    public:
        explicit SetWriter(
            wfc::IPropertySet *Set) noexcept
        {
            m_Status = Set->QueryInterface(__uuidof(StringMap), m_Map.PutVoid());
        }

        HRESULT Status() const noexcept { return m_Status; }

        /* Boxes a value with Make and stores it under Key; the first failure sticks */
        template <class Make>
        void
        Put(
            _In_ const wchar_t *Key,
            _In_ Make &&Box)
        {
            rt::ComPtr<IInspectable> Value;
            const rt::StringReference Name(Key);
            boolean Replaced;

            if (FAILED(m_Status))
                return;
            m_Status = Box(Value.Put());
            if (SUCCEEDED(m_Status))
                m_Status = m_Map->Insert(Name.Get(), Value.Get(), &Replaced);
        }

        void
        Object(
            _In_ const wchar_t *Key,
            _In_opt_ IInspectable *Value)
        {
            const rt::StringReference Name(Key);
            boolean Replaced;

            if (SUCCEEDED(m_Status) && Value)
                m_Status = m_Map->Insert(Name.Get(), Value, &Replaced);
        }

    private:
        rt::ComPtr<StringMap> m_Map;
        HRESULT m_Status;
    };

    class LaunchActivatedEventArgs final
        : public rt::Object<LaunchActivatedEventArgs, waa::IActivatedEventArgs, waa::IActivatedEventArgsWithUser, waa::IApplicationViewActivatedEventArgs,
                            waa::IViewSwitcherProvider, waa::IPrelaunchActivatedEventArgs, waa::ILaunchActivatedEventArgs, waa::ILaunchActivatedEventArgs2,
                            rt::Cloaked<IActivatedArgsInitializer>, rt::Cloaked<IActivatedArgsInternal>, rt::Cloaked<IActivatedArgsMultiview>,
                            rt::Cloaked<IPropertySetMarshal>>
    {
    public:
        static constexpr ULONG WeakReferenceSlot = 5;
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.Activation.LaunchActivatedEventArgs"; }

        /* Reads the keys every activated event args class writes, then the view, prelaunch and launch ones */
        HRESULT
        Load(
            _In_ wfc::IPropertySet *Set)
        {
            SetReader Reader(Set);
            rt::ComPtr<IInspectable> Splash;
            HRESULT Status;

            if (FAILED(Reader.Status()))
                return Reader.Status();
            UINT32 Kind = 0, Previous = 0;
            if (FAILED(Status = Reader.UInt32(L"ActivationKind", Kind)) ||
                FAILED(Status = Reader.UInt32(L"PreviousExecutionState", Previous)) ||
                FAILED(Status = Reader.UInt64(L"UserContext", m_UserContext)) ||
                FAILED(Status = Reader.Object(L"SplashScreen", __uuidof(waa::ISplashScreen), Splash)) ||
                FAILED(Status = Reader.Object(L"ActivationValueSetReference", __uuidof(IInspectable), m_ValueSet)) ||
                FAILED(Status = Reader.Boolean(L"IsForeground", m_Foreground)) ||
                FAILED(Status = Reader.Boolean(L"IsHolographic", m_Holographic)) ||
                FAILED(Status = Reader.Boolean(L"IsInitialized", m_Ready)) ||
                FAILED(Status = Reader.UInt64(L"AamActivationId", m_ActivationId)) ||
                FAILED(Status = Reader.Guid(L"AamActivityId", m_ActivityId)))
            {
                return Status;
            }
            m_Kind = Kind;
            m_Previous = static_cast<INT32>(Previous);
            m_Splash = Splash;

            bool Policy = false;
            if (FAILED(Status = Reader.Int32(L"CurrentlyShownApplicationViewId", m_ShownViewId)) ||
                FAILED(Status = Reader.Object(L"ViewSwitcher", IID_AcActivationViewSwitcher, m_ViewSwitcher)) ||
                FAILED(Status = Reader.UInt64(L"MultiView:AamActivationId", m_Multiview.ActivationId)) ||
                FAILED(Status = Reader.Boolean(L"IsApplicationMultiviewActivationPolicyEnabled", Policy)) ||
                FAILED(Status = Reader.Boolean(L"PrelaunchActivated", m_Prelaunch)) ||
                FAILED(Status = Reader.String(L"Arguments", m_Arguments)) ||
                FAILED(Status = Reader.String(L"TileId", m_TileId)))
            {
                return Status;
            }
            m_Multiview.PolicyEnabled = Policy;
            return Reader.Object(L"TileActivatedInfo", IID_AcTileActivatedInfo, m_TileInfo);
        }

        /* IActivatedEventArgs */
        STDMETHODIMP
        get_Kind(
            waa::ActivationKind *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = static_cast<waa::ActivationKind>(m_Kind);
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
            return rt::ComPtr<waa::ISplashScreen>(static_cast<waa::ISplashScreen *>(m_Splash.Get())).CopyTo(Value);
        }

        /* IActivatedEventArgsWithUser: the user behind the activation's user context, if it has one */
        STDMETHODIMP
        get_User(
            ws::IUser **Value) override
        {
            rt::ComPtr<IUserContextStatics> Users;
            const rt::StringReference Name(L"Windows.System.Internal.UserManager");
            UINT64 Context;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            {
                std::scoped_lock Lock(m_Lock);
                Context = m_UserContext;
            }
            if (!Context)
                return S_OK;
            HRESULT Status = RoGetActivationFactory(Name.Get(), __uuidof(IUserContextStatics), Users.PutVoid());
            if (FAILED(Status))
                return Status;
            return Users->GetUserFromContext(Context, Value);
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
            if (m_ViewSwitcher)
                m_ViewSwitcher->AddRef();
            return S_OK;
        }

        /* IPrelaunchActivatedEventArgs */
        STDMETHODIMP
        get_PrelaunchActivated(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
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

        /* ILaunchActivatedEventArgs2 */
        STDMETHODIMP
        get_TileActivatedInfo(
            waa::ITileActivatedInfo **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = reinterpret_cast<waa::ITileActivatedInfo *>(m_TileInfo.Get());
            if (m_TileInfo)
                m_TileInfo->AddRef();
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
            if (m_InitializeCalled)
            {
                RoOriginateError(E_UNEXPECTED, nullptr);
                return E_UNEXPECTED;
            }
            m_Foreground = IsForeground != FALSE;
            m_Prelaunch = Prelaunch != FALSE;
            m_ActivationId = ActivationId;
            m_UserContext = UserContext;
            m_Previous = PreviousExecutionState;
            if (ActivityId)
                m_ActivityId = *ActivityId;
            /* This class only carries the Windows.Launch contract */
            UNREFERENCED_PARAMETER(ContractId);
            m_Kind = waa::ActivationKind_Launch;
            m_InitializeCalled = true;
            return S_OK;
        }

        /* What the application computes once it knows the view the activation goes to */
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

        /* IPropertySetMarshal: the same keys Load reads */
        STDMETHODIMP
        MarshalObjectToPropertySet(
            wfc::IPropertySet *Set) override
        {
            if (!Set)
                return E_POINTER;
            SetWriter Writer(Set);
            std::scoped_lock Lock(m_Lock);

            Writer.Put(L"ActivationKind", [this](IInspectable **Box) { return AcBoxUInt32(m_Kind, Box); });
            Writer.Put(L"PreviousExecutionState", [this](IInspectable **Box) { return AcBoxUInt32(static_cast<UINT32>(m_Previous), Box); });
            Writer.Put(L"UserContext", [this](IInspectable **Box) { return AcBoxUInt64(m_UserContext, Box); });
            Writer.Object(L"SplashScreen", m_Splash.Get());
            Writer.Object(L"ActivationValueSetReference", m_ValueSet.Get());
            Writer.Put(L"IsForeground", [this](IInspectable **Box) { return AcBoxBoolean(m_Foreground, Box); });
            Writer.Put(L"IsHolographic", [this](IInspectable **Box) { return AcBoxBoolean(m_Holographic, Box); });
            Writer.Put(L"IsInitialized", [this](IInspectable **Box) { return AcBoxBoolean(m_Ready, Box); });
            Writer.Put(L"AamActivationId", [this](IInspectable **Box) { return AcBoxUInt64(m_ActivationId, Box); });
            Writer.Put(L"AamActivityId", [this](IInspectable **Box) { return AcBoxGuid(m_ActivityId, Box); });

            Writer.Put(L"CurrentlyShownApplicationViewId", [this](IInspectable **Box) { return AcBoxInt32(m_ShownViewId, Box); });
            Writer.Object(L"ViewSwitcher", m_ViewSwitcher.Get());
            Writer.Put(L"MultiView:AamActivationId", [this](IInspectable **Box) { return AcBoxUInt64(m_Multiview.ActivationId, Box); });
            Writer.Put(L"IsApplicationMultiviewActivationPolicyEnabled", [this](IInspectable **Box) { return AcBoxBoolean(m_Multiview.PolicyEnabled, Box); });
            Writer.Put(L"PrelaunchActivated", [this](IInspectable **Box) { return AcBoxBoolean(m_Prelaunch, Box); });

            Writer.Put(L"Arguments", [this](IInspectable **Box) { return AcBoxString(m_Arguments.Get(), Box); });
            Writer.Put(L"TileId", [this](IInspectable **Box) { return AcBoxString(m_TileId.Get(), Box); });
            Writer.Object(L"TileActivatedInfo", m_TileInfo.Get());
            return Writer.Status();
        }

    private:
        std::mutex m_Lock;
        UINT32 m_Kind = waa::ActivationKind_Launch;
        INT32 m_Previous = waa::ApplicationExecutionState_NotRunning;
        UINT64 m_UserContext = 0;
        rt::ComPtr<IInspectable> m_Splash;
        rt::ComPtr<IInspectable> m_ValueSet;
        bool m_Foreground = true;
        bool m_Holographic = false;
        bool m_Ready = false;
        bool m_InitializeCalled = false;
        UINT64 m_ActivationId = 0;
        GUID m_ActivityId = {};
        INT32 m_ShownViewId = 0;
        rt::ComPtr<IInspectable> m_ViewSwitcher;
        MultiviewProperties m_Multiview = {};
        bool m_Prelaunch = false;
        rt::String m_Arguments;
        rt::String m_TileId;
        rt::ComPtr<IInspectable> m_TileInfo;
    };

    class LaunchArgsFactory final : public rt::ActivationFactory<LaunchArgsFactory, rt::Cloaked<IPropertySetUnmarshal>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.Activation.LaunchActivatedEventArgs"; }

        /* combase calls this to turn a by-value marshaled args object back into one */
        STDMETHODIMP
        UnmarshalObjectFromPropertySet(
            wfc::IPropertySet *Set,
            IInspectable **Object) override
        {
            if (!Set || !Object)
                return E_POINTER;
            *Object = nullptr;

            rt::ComPtr<LaunchActivatedEventArgs> Args = rt::Make<LaunchActivatedEventArgs>();
            if (!Args)
                return E_OUTOFMEMORY;
            const HRESULT Status = Args->Load(Set);
            if (FAILED(Status))
                return Status;
            *Object = Args->Identity();
            (*Object)->AddRef();
            return S_OK;
        }
    };
}

HRESULT
AcCreateLaunchArgsFactory(
    IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<LaunchArgsFactory>(Factory);
}
