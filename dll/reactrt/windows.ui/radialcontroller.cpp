/*
 * PROJECT:     ReactOS Windows.UI
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.UI.Input.RadialController and Windows.UI.Input.Core.RadialControllerIndependentInputSource
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.ui.hpp"
#include "radialabi.hpp"

namespace
{
    const DOUBLE MaxResolution = 360.0;

    HRESULT
    Originate(
        _In_ HRESULT Status)
    {
        if (FAILED(Status))
            RoOriginateError(Status, nullptr);
        return Status;
    }

    template <class I>
    HRESULT
    SystemFactory(
        _In_ PCWSTR Class,
        _Out_ rt::ComPtr<I> &Factory)
    {
        const rt::StringReference Name(Class);
        return RoGetActivationFactory(Name.Get(), __uuidof(I), Factory.PutVoid());
    }

    template <class T>
    HRESULT
    Hand(
        _In_opt_ T *Source,
        _Outptr_result_maybenull_ T **Out) noexcept
    {
        if (!Out)
            return E_POINTER;
        if (Source)
            Source->AddRef();
        *Out = Source;
        return S_OK;
    }

    /* The window of the calling thread's CoreWindow, or NULL when the thread has none */
    HWND
    ThreadCoreWindow() noexcept
    {
        rt::ComPtr<wuc::ICoreWindow> Window;
        if (FAILED(CwGetWindowForThread(Window.Put())) || !Window)
            return nullptr;
        return CwWindowHandle(Window.Get());
    }

    /* Where a dial sits on the screen, in the coordinates of the controller's window */
    class ScreenContact final : public rt::Object<ScreenContact, rdabi::IRadialControllerScreenContact>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Input.RadialControllerScreenContact"; }

        HRESULT
        Initialize(
            _In_ rdabi::IObjectInfo *Info,
            _In_ bool InDips,
            _In_opt_ HWND Window) noexcept
        {
            rt::ComPtr<rdabi::IObjectProperties> Properties;
            UINT32 InfoId = 0;
            boolean InContact = FALSE;

            HRESULT Status = Info->get_Position(&m_Position);
            if (SUCCEEDED(Status))
                Status = Info->get_ObjectInfoId(&InfoId);
            if (SUCCEEDED(Status))
                Status = Info->get_IsInContact(&InContact);
            if (SUCCEEDED(Status))
                Status = Info->get_Properties(Properties.Put());
            if (SUCCEEDED(Status))
                Status = Properties->get_ContactRect(&m_Bounds);
            if (FAILED(Status))
                return Status;
            m_InContact = InContact != FALSE;

            /* The bounds keep their center on the position once both are in client coordinates */
            POINT Center = { (LONG)m_Position.X, (LONG)m_Position.Y };
            if (ScreenToClient(Window, &Center))
            {
                POINT Corner = { (LONG)m_Bounds.X, (LONG)m_Bounds.Y };
                m_Position.X = (FLOAT)Center.x;
                m_Position.Y = (FLOAT)Center.y;
                if (ScreenToClient(Window, &Corner))
                {
                    m_Bounds.X = (FLOAT)Corner.x;
                    m_Bounds.Y = (FLOAT)Corner.y;
                    m_Bounds.Width = (m_Position.X - m_Bounds.X) * 2.0f;
                    m_Bounds.Height = (m_Position.Y - m_Bounds.Y) * 2.0f;
                }
            }

            if (InDips)
            {
                const FLOAT Scale = CwScaleForWindow(Window);
                m_Position.X /= Scale;
                m_Position.Y /= Scale;
                m_Bounds.X /= Scale;
                m_Bounds.Y /= Scale;
                m_Bounds.Width /= Scale;
                m_Bounds.Height /= Scale;
            }
            return S_OK;
        }

        bool InContact() const noexcept { return m_InContact; }

        STDMETHODIMP
        get_Bounds(
            wf::Rect *Value) override
        {
            *Value = m_Bounds;
            return S_OK;
        }

        STDMETHODIMP
        get_Position(
            wf::Point *Value) override
        {
            *Value = m_Position;
            return S_OK;
        }

    private:
        wf::Point m_Position = {};
        wf::Rect m_Bounds = {};
        bool m_InContact = false;
    };

    /* Parts of the device's object info an argument object keeps */
    enum ARGS_LOAD : ULONG
    {
        LoadContact = 0x1,
        LoadHaptics = 0x2,
        LoadPressed = 0x4
    };

    /* What the controller's event arguments carry over from the device's object info */
    class ArgsState
    {
    protected:
        HRESULT
        Load(
            _In_ rdabi::IObjectInfo *Info,
            _In_ ULONG What,
            _In_ bool InDips,
            _In_opt_ HWND Window) noexcept
        {
            if (What & (LoadHaptics | LoadPressed))
            {
                HRESULT Status = ReadHaptics(Info, (What & LoadPressed) != 0);
                if (FAILED(Status))
                    return Status;
            }
            if (What & LoadContact)
            {
                m_Contact = rt::Make<ScreenContact>();
                if (!m_Contact)
                    return E_OUTOFMEMORY;
                return m_Contact->Initialize(Info, InDips, Window);
            }
            return S_OK;
        }

        /* Most arguments show the contact only while the dial is on the screen */
        HRESULT
        GiveContact(
            _In_ bool OnlyInContact,
            _Outptr_result_maybenull_ rdabi::IRadialControllerScreenContact **Value) noexcept
        {
            *Value = nullptr;
            if (OnlyInContact && !m_Contact->InContact())
                return S_OK;
            return m_Contact->QueryInterface(__uuidof(rdabi::IRadialControllerScreenContact), reinterpret_cast<void **>(Value));
        }

        HRESULT
        GiveHaptics(
            _Outptr_result_maybenull_ wdh::ISimpleHapticsController **Value) noexcept
        {
            return Hand(m_Haptics.Get(), Value);
        }

        HRESULT
        GivePressed(
            _Out_ boolean *Value) noexcept
        {
            *Value = m_Pressed;
            return S_OK;
        }

    private:
        /* The controller comes from the properties; the button state is the first button's */
        HRESULT
        ReadHaptics(
            _In_ rdabi::IObjectInfo *Info,
            _In_ bool WithPressed) noexcept
        {
            rt::ComPtr<rdabi::IObjectProperties> Properties;
            rt::ComPtr<rdabi::IObjectProperties2> Haptics;

            HRESULT Status = Info->get_Properties(Properties.Put());
            if (SUCCEEDED(Status))
                Status = Properties.As(Haptics);
            if (SUCCEEDED(Status))
                Status = Haptics->get_SimpleHapticsController(m_Haptics.Put());
            if (FAILED(Status) || !WithPressed)
                return Status;

            rt::ComPtr<rdabi::IButtonStateList> Buttons;
            rt::ComPtr<rdabi::IButtonState> First;
            boolean Pressed = FALSE;

            Status = Properties->get_ButtonsState(Buttons.Put());
            if (SUCCEEDED(Status))
                Status = Buttons->GetAt(0, First.Put());
            if (SUCCEEDED(Status))
                Status = First->get_IsPressed(&Pressed);
            m_Pressed = Pressed != FALSE;
            return Status;
        }

        rt::ComPtr<ScreenContact> m_Contact;
        rt::ComPtr<wdh::ISimpleHapticsController> m_Haptics;
        bool m_Pressed = false;
    };

    class ScreenContactStartedArgs final
        : public rt::Object<ScreenContactStartedArgs, rdabi::IRadialControllerScreenContactStartedEventArgs,
                            rdabi::IRadialControllerScreenContactStartedEventArgs2>,
          public ArgsState
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Input.RadialControllerScreenContactStartedEventArgs"; }
        static constexpr ULONG WeakReferenceSlot = 1;

        HRESULT
        Initialize(
            _In_ rdabi::IObjectInfo *Info,
            _In_ bool InDips,
            _In_opt_ HWND Window) noexcept
        {
            return Load(Info, LoadContact | LoadHaptics | LoadPressed, InDips, Window);
        }

        STDMETHODIMP
        get_Contact(
            rdabi::IRadialControllerScreenContact **Value) override
        {
            return GiveContact(false, Value);
        }

        STDMETHODIMP
        get_IsButtonPressed(
            boolean *Value) override
        {
            return GivePressed(Value);
        }

        STDMETHODIMP
        get_SimpleHapticsController(
            wdh::ISimpleHapticsController **Value) override
        {
            return GiveHaptics(Value);
        }
    };

    class ScreenContactContinuedArgs final
        : public rt::Object<ScreenContactContinuedArgs, rdabi::IRadialControllerScreenContactContinuedEventArgs,
                            rdabi::IRadialControllerScreenContactContinuedEventArgs2>,
          public ArgsState
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Input.RadialControllerScreenContactContinuedEventArgs"; }
        static constexpr ULONG WeakReferenceSlot = 1;

        HRESULT
        Initialize(
            _In_ rdabi::IObjectInfo *Info,
            _In_ bool InDips,
            _In_opt_ HWND Window) noexcept
        {
            return Load(Info, LoadContact | LoadHaptics | LoadPressed, InDips, Window);
        }

        STDMETHODIMP
        get_Contact(
            rdabi::IRadialControllerScreenContact **Value) override
        {
            return GiveContact(false, Value);
        }

        STDMETHODIMP
        get_IsButtonPressed(
            boolean *Value) override
        {
            return GivePressed(Value);
        }

        STDMETHODIMP
        get_SimpleHapticsController(
            wdh::ISimpleHapticsController **Value) override
        {
            return GiveHaptics(Value);
        }
    };

    class ScreenContactEndedArgs final : public rt::Object<ScreenContactEndedArgs, rdabi::IRadialControllerScreenContactEndedEventArgs>,
                                         public ArgsState
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Input.RadialControllerScreenContactEndedEventArgs"; }

        HRESULT
        Initialize(
            _In_ rdabi::IObjectInfo *Info) noexcept
        {
            return Load(Info, LoadHaptics | LoadPressed, false, nullptr);
        }

        STDMETHODIMP
        get_IsButtonPressed(
            boolean *Value) override
        {
            return GivePressed(Value);
        }

        STDMETHODIMP
        get_SimpleHapticsController(
            wdh::ISimpleHapticsController **Value) override
        {
            return GiveHaptics(Value);
        }
    };

    class RotationChangedArgs final
        : public rt::Object<RotationChangedArgs, rdabi::IRadialControllerRotationChangedEventArgs, rdabi::IRadialControllerRotationChangedEventArgs2>,
          public ArgsState
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Input.RadialControllerRotationChangedEventArgs"; }
        static constexpr ULONG WeakReferenceSlot = 1;

        HRESULT
        Initialize(
            _In_ rdabi::IObjectInfo *Info,
            _In_ DOUBLE Delta,
            _In_ bool InDips,
            _In_opt_ HWND Window) noexcept
        {
            m_Delta = Delta;
            return Load(Info, LoadContact | LoadHaptics | LoadPressed, InDips, Window);
        }

        STDMETHODIMP
        get_RotationDeltaInDegrees(
            DOUBLE *Value) override
        {
            *Value = m_Delta;
            return S_OK;
        }

        STDMETHODIMP
        get_Contact(
            rdabi::IRadialControllerScreenContact **Value) override
        {
            return GiveContact(true, Value);
        }

        STDMETHODIMP
        get_IsButtonPressed(
            boolean *Value) override
        {
            return GivePressed(Value);
        }

        STDMETHODIMP
        get_SimpleHapticsController(
            wdh::ISimpleHapticsController **Value) override
        {
            return GiveHaptics(Value);
        }

    private:
        DOUBLE m_Delta = 0.0;
    };

    class ButtonClickedArgs final
        : public rt::Object<ButtonClickedArgs, rdabi::IRadialControllerButtonClickedEventArgs, rdabi::IRadialControllerButtonClickedEventArgs2>,
          public ArgsState
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Input.RadialControllerButtonClickedEventArgs"; }
        static constexpr ULONG WeakReferenceSlot = 1;

        HRESULT
        Initialize(
            _In_ rdabi::IObjectInfo *Info,
            _In_ bool InDips,
            _In_opt_ HWND Window) noexcept
        {
            return Load(Info, LoadContact | LoadHaptics, InDips, Window);
        }

        STDMETHODIMP
        get_Contact(
            rdabi::IRadialControllerScreenContact **Value) override
        {
            return GiveContact(true, Value);
        }

        STDMETHODIMP
        get_SimpleHapticsController(
            wdh::ISimpleHapticsController **Value) override
        {
            return GiveHaptics(Value);
        }
    };

    class ControlAcquiredArgs final
        : public rt::Object<ControlAcquiredArgs, rdabi::IRadialControllerControlAcquiredEventArgs, rdabi::IRadialControllerControlAcquiredEventArgs2>,
          public ArgsState
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Input.RadialControllerControlAcquiredEventArgs"; }
        static constexpr ULONG WeakReferenceSlot = 1;

        HRESULT
        Initialize(
            _In_ rdabi::IObjectInfo *Info,
            _In_ bool InDips,
            _In_opt_ HWND Window) noexcept
        {
            return Load(Info, LoadContact | LoadHaptics | LoadPressed, InDips, Window);
        }

        STDMETHODIMP
        get_Contact(
            rdabi::IRadialControllerScreenContact **Value) override
        {
            return GiveContact(true, Value);
        }

        STDMETHODIMP
        get_IsButtonPressed(
            boolean *Value) override
        {
            return GivePressed(Value);
        }

        STDMETHODIMP
        get_SimpleHapticsController(
            wdh::ISimpleHapticsController **Value) override
        {
            return GiveHaptics(Value);
        }
    };

    /* Pressed, holding and released share one shape; released never carries a controller on Windows */
    template <class Interface, ULONG What>
    class ButtonArgsOf final : public rt::Object<ButtonArgsOf<Interface, What>, Interface>, public ArgsState
    {
    public:
        static const wchar_t *ClassName();

        HRESULT
        Initialize(
            _In_ rdabi::IObjectInfo *Info,
            _In_ bool InDips,
            _In_opt_ HWND Window) noexcept
        {
            return Load(Info, What, InDips, Window);
        }

        STDMETHODIMP
        get_Contact(
            rdabi::IRadialControllerScreenContact **Value) override
        {
            return GiveContact(true, Value);
        }

        STDMETHODIMP
        get_SimpleHapticsController(
            wdh::ISimpleHapticsController **Value) override
        {
            return GiveHaptics(Value);
        }
    };

    typedef ButtonArgsOf<rdabi::IRadialControllerButtonPressedEventArgs, LoadContact | LoadHaptics> BUTTON_PRESSED_ARGS;
    typedef ButtonArgsOf<rdabi::IRadialControllerButtonHoldingEventArgs, LoadContact | LoadHaptics> BUTTON_HOLDING_ARGS;
    typedef ButtonArgsOf<rdabi::IRadialControllerButtonReleasedEventArgs, LoadContact> BUTTON_RELEASED_ARGS;

    template <>
    const wchar_t *
    BUTTON_PRESSED_ARGS::ClassName()
    {
        return L"Windows.UI.Input.RadialControllerButtonPressedEventArgs";
    }

    template <>
    const wchar_t *
    BUTTON_HOLDING_ARGS::ClassName()
    {
        return L"Windows.UI.Input.RadialControllerButtonHoldingEventArgs";
    }

    template <>
    const wchar_t *
    BUTTON_RELEASED_ARGS::ClassName()
    {
        return L"Windows.UI.Input.RadialControllerButtonReleasedEventArgs";
    }

    /* Builds an argument object and runs its Initialize */
    template <class T, class... Args>
    HRESULT
    MakeArgs(
        _Out_ rt::ComPtr<T> &Result,
        _In_ Args... Arguments) noexcept
    {
        Result = rt::Make<T>();
        if (!Result)
            return E_OUTOFMEMORY;
        const HRESULT Status = Result->Initialize(Arguments...);
        if (FAILED(Status))
            Result = nullptr;
        return Status;
    }

    /*
     * A device event handler that calls back into a RadialController. It holds the controller weakly,
     * so the device the controller owns never keeps the controller alive.
     */
    template <class Delegate, class Sender, class Args>
    class DeviceRelay final : public Delegate
    {
    public:
        typedef HRESULT (*PFN_TARGET)(rdabi::IRadialController *Controller, Args *Arguments);

        DeviceRelay(
            _In_ IWeakReference *Owner,
            _In_ PFN_TARGET Target) noexcept : m_Owner(Owner), m_Target(Target)
        {
            rt::ObjectCount.fetch_add(1);
        }

        ~DeviceRelay()
        {
            rt::ObjectCount.fetch_sub(1);
        }

        STDMETHODIMP
        QueryInterface(
            REFIID Iid,
            void **Object) override
        {
            if (!Object)
                return E_POINTER;
            if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, __uuidof(Delegate)) || IsEqualIID(Iid, IID_IAgileObject))
            {
                *Object = static_cast<Delegate *>(this);
                AddRef();
                return S_OK;
            }
            *Object = nullptr;
            return E_NOINTERFACE;
        }

        STDMETHODIMP_(ULONG) AddRef() override { return m_References.fetch_add(1) + 1; }

        STDMETHODIMP_(ULONG)
        Release() override
        {
            const ULONG Remaining = m_References.fetch_sub(1) - 1;
            if (Remaining == 0)
                delete this;
            return Remaining;
        }

        STDMETHODIMP
        Invoke(
            Sender *Source,
            Args *Arguments) override
        {
            rt::ComPtr<rdabi::IRadialController> Controller;

            UNREFERENCED_PARAMETER(Source);
            if (FAILED(m_Owner->Resolve(__uuidof(rdabi::IRadialController), reinterpret_cast<IInspectable **>(Controller.Put()))) || !Controller)
                return S_OK;
            return m_Target(Controller.Get(), Arguments);
        }

    private:
        std::atomic<ULONG> m_References{ 1 };
        const rt::ComPtr<IWeakReference> m_Owner;
        const PFN_TARGET m_Target;
    };

    template <class Delegate, class Sender, class Args>
    HRESULT
    MakeRelay(
        _In_ IWeakReference *Owner,
        _In_ typename DeviceRelay<Delegate, Sender, Args>::PFN_TARGET Target,
        _Out_ rt::ComPtr<Delegate> &Relay) noexcept
    {
        Relay.Attach(new (std::nothrow) DeviceRelay<Delegate, Sender, Args>(Owner, Target));
        return Relay ? S_OK : E_OUTOFMEMORY;
    }

    class RadialController final
        : public rt::Object<RadialController, rdabi::IRadialController, rdabi::IRadialController2, rt::Cloaked<rdabi::IRadialInputSink>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Input.RadialController"; }
        static constexpr ULONG WeakReferenceSlot = 1;

        RadialController(
            _In_ bool InDips,
            _In_opt_ HWND Window) noexcept : m_InDips(InDips), m_Window(Window)
        {
        }

        /* Without the device manager class the controller exists but never raises anything */
        HRESULT
        Initialize() noexcept
        {
            rt::ComPtr<rdabi::IDeviceManagerStatics> Statics;
            rt::ComPtr<IWeakReference> Self;

            if (FAILED(SystemFactory(rdabi::DeviceManagerClass, Statics)))
                return S_OK;

            HRESULT Status = Statics->GetInteractiveObjectDeviceManager(m_Manager.Put());
            if (SUCCEEDED(Status))
                Status = m_Manager->GetInteractiveObjectDevice(0, m_Device.Put());
            if (SUCCEEDED(Status))
                Status = m_Device->GetDialCapabilities(m_Dial.Put());
            if (SUCCEEDED(Status))
                Status = m_Device->GetPointerCapabilities(m_Pointer.Put());
            if (SUCCEEDED(Status))
                Status = m_Device->GetButtonCapabilities(m_Buttons.Put());
            if (SUCCEEDED(Status))
                Status = GetWeakReference(Self.Put());
            if (SUCCEEDED(Status))
                Status = Subscribe(Self.Get());
            if (SUCCEEDED(Status))
                Status = m_Manager->ProcessEvents();
            if (SUCCEEDED(Status))
                Status = m_Dial->get_RotationResolution(&m_Resolution);
            return Status;
        }

        STDMETHODIMP
        get_Menu(
            rdabi::IRadialControllerMenu **Value) override
        {
            std::scoped_lock Guard(m_Lock);

            *Value = nullptr;
            if (!m_Menu)
            {
                rt::ComPtr<rdabi::IRadialMenuFactory> Factory;
                if (SUCCEEDED(SystemFactory(L"Windows.UI.Input.RadialControllerMenu", Factory)))
                {
                    UINT64 InputSink = 0;
                    get_InputSink(&InputSink);
                    Factory->CreateForController(InputSink, m_Window, m_Menu.Put());
                }
            }
            return Hand(m_Menu.Get(), Value);
        }

        STDMETHODIMP
        get_RotationResolutionInDegrees(
            DOUBLE *Value) override
        {
            std::scoped_lock Guard(m_Lock);

            *Value = m_Resolution;
            return S_OK;
        }

        STDMETHODIMP
        put_RotationResolutionInDegrees(
            DOUBLE Value) override
        {
            if (Value < 0.0 || Value > MaxResolution)
                return Originate(E_INVALIDARG);

            std::scoped_lock Guard(m_Lock);
            m_Resolution = Value;
            return m_Dial ? m_Dial->put_RotationResolution(Value) : S_OK;
        }

        STDMETHODIMP
        get_UseAutomaticHapticFeedback(
            boolean *Value) override
        {
            std::scoped_lock Guard(m_Lock);

            *Value = m_AutomaticHaptics;
            return S_OK;
        }

        STDMETHODIMP
        put_UseAutomaticHapticFeedback(
            boolean Value) override
        {
            std::scoped_lock Guard(m_Lock);

            m_AutomaticHaptics = Value != FALSE;
            return m_Dial ? m_Dial->put_HapticsMode(m_AutomaticHaptics ? 1 : 0) : S_OK;
        }

        STDMETHODIMP
        add_ScreenContactStarted(
            rdabi::IScreenContactStartedHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_ContactStarted.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_ScreenContactStarted(
            EventRegistrationToken Token) override
        {
            return m_ContactStarted.Remove(Token);
        }

        STDMETHODIMP
        add_ScreenContactEnded(
            rdabi::IRadialHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_ContactEnded.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_ScreenContactEnded(
            EventRegistrationToken Token) override
        {
            return m_ContactEnded.Remove(Token);
        }

        STDMETHODIMP
        add_ScreenContactContinued(
            rdabi::IScreenContactContinuedHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_ContactContinued.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_ScreenContactContinued(
            EventRegistrationToken Token) override
        {
            return m_ContactContinued.Remove(Token);
        }

        STDMETHODIMP
        add_ControlLost(
            rdabi::IRadialHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_ControlLost.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_ControlLost(
            EventRegistrationToken Token) override
        {
            return m_ControlLost.Remove(Token);
        }

        STDMETHODIMP
        add_RotationChanged(
            rdabi::IRotationChangedHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_RotationChanged.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_RotationChanged(
            EventRegistrationToken Token) override
        {
            return m_RotationChanged.Remove(Token);
        }

        STDMETHODIMP
        add_ButtonClicked(
            rdabi::IButtonClickedHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_ButtonClicked.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_ButtonClicked(
            EventRegistrationToken Token) override
        {
            return m_ButtonClicked.Remove(Token);
        }

        STDMETHODIMP
        add_ControlAcquired(
            rdabi::IControlAcquiredHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_ControlAcquired.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_ControlAcquired(
            EventRegistrationToken Token) override
        {
            return m_ControlAcquired.Remove(Token);
        }

        STDMETHODIMP
        add_ButtonPressed(
            rdabi::IButtonPressedHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_ButtonPressed.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_ButtonPressed(
            EventRegistrationToken Token) override
        {
            return m_ButtonPressed.Remove(Token);
        }

        STDMETHODIMP
        add_ButtonHolding(
            rdabi::IButtonHoldingHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_ButtonHolding.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_ButtonHolding(
            EventRegistrationToken Token) override
        {
            return m_ButtonHolding.Remove(Token);
        }

        STDMETHODIMP
        add_ButtonReleased(
            rdabi::IButtonReleasedHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_ButtonReleased.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_ButtonReleased(
            EventRegistrationToken Token) override
        {
            return m_ButtonReleased.Remove(Token);
        }

        STDMETHODIMP
        get_InputSink(
            UINT64 *Value) override
        {
            return m_Manager ? m_Manager->get_InputSinkToken(Value) : E_NOTIMPL;
        }

    private:
        static RadialController *
        From(
            _In_ rdabi::IRadialController *Controller) noexcept
        {
            return static_cast<RadialController *>(Controller);
        }

        HRESULT
        Subscribe(
            _In_ IWeakReference *Self) noexcept
        {
            rt::ComPtr<rdabi::IDeviceHandler> Lost, Acquired;
            rt::ComPtr<rdabi::IPointerHandler> Started, Removed, Moved;
            rt::ComPtr<rdabi::IDialHandler> Rotated;
            rt::ComPtr<rdabi::IButtonHandler> Pressed, Released, Holding;
            rt::ComPtr<rdabi::IButtonCaps2> Hold;
            EventRegistrationToken Token;

            HRESULT Status = MakeRelay<rdabi::IDeviceHandler, rdabi::IDevice, rdabi::IObjectArgs>(
                Self, [](rdabi::IRadialController *Controller, rdabi::IObjectArgs *) { return From(Controller)->OnControlLost(); }, Lost);
            if (SUCCEEDED(Status))
                Status = m_Device->add_CaptureLost(Lost.Get(), &Token);
            if (SUCCEEDED(Status))
                Status = MakeRelay<rdabi::IDeviceHandler, rdabi::IDevice, rdabi::IObjectArgs>(
                    Self, [](rdabi::IRadialController *Controller, rdabi::IObjectArgs *Args) { return From(Controller)->OnControlAcquired(Args); },
                    Acquired);
            if (SUCCEEDED(Status))
                Status = m_Device->add_CaptureAcquired(Acquired.Get(), &Token);
            if (SUCCEEDED(Status))
                Status = MakeRelay<rdabi::IPointerHandler, rdabi::IPointerCaps, rdabi::IObjectArgs>(
                    Self, [](rdabi::IRadialController *Controller, rdabi::IObjectArgs *Args) { return From(Controller)->OnContactStarted(Args); },
                    Started);
            if (SUCCEEDED(Status))
                Status = m_Pointer->add_ContactStarted(Started.Get(), &Token);
            if (SUCCEEDED(Status))
                Status = MakeRelay<rdabi::IPointerHandler, rdabi::IPointerCaps, rdabi::IObjectArgs>(
                    Self, [](rdabi::IRadialController *Controller, rdabi::IObjectArgs *Args) { return From(Controller)->OnContactEnded(Args); },
                    Removed);
            if (SUCCEEDED(Status))
                Status = m_Pointer->add_ContactRemoved(Removed.Get(), &Token);
            if (SUCCEEDED(Status))
                Status = MakeRelay<rdabi::IPointerHandler, rdabi::IPointerCaps, rdabi::IObjectArgs>(
                    Self, [](rdabi::IRadialController *Controller, rdabi::IObjectArgs *Args) { return From(Controller)->OnContactContinued(Args); },
                    Moved);
            if (SUCCEEDED(Status))
                Status = m_Pointer->add_ObjectMoved(Moved.Get(), &Token);
            if (SUCCEEDED(Status))
                Status = MakeRelay<rdabi::IDialHandler, rdabi::IDialCaps, rdabi::IDeltaArgs>(
                    Self, [](rdabi::IRadialController *Controller, rdabi::IDeltaArgs *Args) { return From(Controller)->OnRotated(Args); }, Rotated);
            if (SUCCEEDED(Status))
                Status = m_Dial->add_DialRotated(Rotated.Get(), &Token);
            if (SUCCEEDED(Status))
                Status = MakeRelay<rdabi::IButtonHandler, rdabi::IButtonCaps, rdabi::IButtonArgs>(
                    Self, [](rdabi::IRadialController *Controller, rdabi::IButtonArgs *Args) { return From(Controller)->OnButtonPressed(Args); },
                    Pressed);
            if (SUCCEEDED(Status))
                Status = m_Buttons->add_ButtonPressed(Pressed.Get(), &Token);
            if (SUCCEEDED(Status))
                Status = MakeRelay<rdabi::IButtonHandler, rdabi::IButtonCaps, rdabi::IButtonArgs>(
                    Self, [](rdabi::IRadialController *Controller, rdabi::IButtonArgs *Args) { return From(Controller)->OnButtonReleased(Args); },
                    Released);
            if (SUCCEEDED(Status))
                Status = m_Buttons->add_ButtonReleased(Released.Get(), &Token);
            if (SUCCEEDED(Status))
                Status = m_Buttons.As(Hold);
            if (SUCCEEDED(Status))
                Status = MakeRelay<rdabi::IButtonHandler, rdabi::IButtonCaps, rdabi::IButtonArgs>(
                    Self, [](rdabi::IRadialController *Controller, rdabi::IButtonArgs *Args) { return From(Controller)->OnButtonHolding(Args); },
                    Holding);
            if (SUCCEEDED(Status))
                Status = Hold->add_ButtonHolding(Holding.Get(), &Token);
            return Status;
        }

        /* The object info every device event carries */
        static HRESULT
        InfoOf(
            _In_ IInspectable *Arguments,
            _Out_ rt::ComPtr<rdabi::IObjectInfo> &Info) noexcept
        {
            rt::ComPtr<rdabi::ICommonArgs> Common;
            HRESULT Status = Arguments->QueryInterface(__uuidof(rdabi::ICommonArgs), Common.PutVoid());
            if (SUCCEEDED(Status))
                Status = Common->get_CurrentInteractiveObjectInfo(Info.Put());
            return Status;
        }

        /* Raises one controller event with arguments built from the device's, if anyone listens */
        template <class T, class Delegate>
        HRESULT
        Forward(
            _In_ rt::EventSource<Delegate> &Event,
            _In_ IInspectable *Arguments)
        {
            rt::ComPtr<rdabi::IObjectInfo> Info;
            rt::ComPtr<T> Created;

            if (Event.Empty())
                return S_OK;

            HRESULT Status = InfoOf(Arguments, Info);
            if (SUCCEEDED(Status))
                Status = MakeArgs(Created, Info.Get(), m_InDips, m_Window);
            if (FAILED(Status))
                return Status;
            Event.Invoke(static_cast<rdabi::IRadialController *>(this), Created.Get());
            return S_OK;
        }

        HRESULT
        OnControlLost()
        {
            m_ControlLost.Invoke(static_cast<rdabi::IRadialController *>(this), static_cast<IInspectable *>(nullptr));
            return S_OK;
        }

        HRESULT
        OnControlAcquired(
            _In_ rdabi::IObjectArgs *Arguments)
        {
            return Forward<ControlAcquiredArgs>(m_ControlAcquired, Arguments);
        }

        HRESULT
        OnContactStarted(
            _In_ rdabi::IObjectArgs *Arguments)
        {
            return Forward<ScreenContactStartedArgs>(m_ContactStarted, Arguments);
        }

        HRESULT
        OnContactContinued(
            _In_ rdabi::IObjectArgs *Arguments)
        {
            return Forward<ScreenContactContinuedArgs>(m_ContactContinued, Arguments);
        }

        HRESULT
        OnContactEnded(
            _In_ rdabi::IObjectArgs *Arguments)
        {
            rt::ComPtr<rdabi::IObjectInfo> Info;
            rt::ComPtr<ScreenContactEndedArgs> Created;

            if (m_ContactEnded.Empty())
                return S_OK;

            HRESULT Status = InfoOf(Arguments, Info);
            if (SUCCEEDED(Status))
                Status = MakeArgs(Created, Info.Get());
            if (FAILED(Status))
                return Status;
            m_ContactEnded.Invoke(static_cast<rdabi::IRadialController *>(this), Created->Identity());
            return S_OK;
        }

        HRESULT
        OnRotated(
            _In_ rdabi::IDeltaArgs *Arguments)
        {
            rt::ComPtr<rdabi::IObjectInfo> Info;
            rt::ComPtr<RotationChangedArgs> Created;
            DOUBLE Delta = 0.0;

            if (m_RotationChanged.Empty())
                return S_OK;

            HRESULT Status = Arguments->get_Delta(&Delta);
            if (SUCCEEDED(Status))
                Status = InfoOf(Arguments, Info);
            if (SUCCEEDED(Status))
                Status = MakeArgs(Created, Info.Get(), Delta, m_InDips, m_Window);
            if (FAILED(Status))
                return Status;
            m_RotationChanged.Invoke(static_cast<rdabi::IRadialController *>(this), Created.Get());
            return S_OK;
        }

        HRESULT
        OnButtonPressed(
            _In_ rdabi::IButtonArgs *Arguments)
        {
            return Forward<BUTTON_PRESSED_ARGS>(m_ButtonPressed, Arguments);
        }

        HRESULT
        OnButtonHolding(
            _In_ rdabi::IButtonArgs *Arguments)
        {
            return Forward<BUTTON_HOLDING_ARGS>(m_ButtonHolding, Arguments);
        }

        /* A release is also the click */
        HRESULT
        OnButtonReleased(
            _In_ rdabi::IButtonArgs *Arguments)
        {
            const HRESULT Status = Forward<BUTTON_RELEASED_ARGS>(m_ButtonReleased, Arguments);
            if (FAILED(Status))
                return Status;
            return Forward<ButtonClickedArgs>(m_ButtonClicked, Arguments);
        }

        const bool m_InDips;
        const HWND m_Window;
        std::mutex m_Lock;
        DOUBLE m_Resolution = 0.0;
        bool m_AutomaticHaptics = true;
        rt::ComPtr<rdabi::IDeviceManager> m_Manager;
        rt::ComPtr<rdabi::IDevice> m_Device;
        rt::ComPtr<rdabi::IDialCaps> m_Dial;
        rt::ComPtr<rdabi::IPointerCaps> m_Pointer;
        rt::ComPtr<rdabi::IButtonCaps> m_Buttons;
        rt::ComPtr<rdabi::IRadialControllerMenu> m_Menu;
        rt::EventSource<rdabi::IScreenContactStartedHandler> m_ContactStarted;
        rt::EventSource<rdabi::IRadialHandler> m_ContactEnded;
        rt::EventSource<rdabi::IScreenContactContinuedHandler> m_ContactContinued;
        rt::EventSource<rdabi::IRadialHandler> m_ControlLost;
        rt::EventSource<rdabi::IRotationChangedHandler> m_RotationChanged;
        rt::EventSource<rdabi::IButtonClickedHandler> m_ButtonClicked;
        rt::EventSource<rdabi::IControlAcquiredHandler> m_ControlAcquired;
        rt::EventSource<rdabi::IButtonPressedHandler> m_ButtonPressed;
        rt::EventSource<rdabi::IButtonHoldingHandler> m_ButtonHolding;
        rt::EventSource<rdabi::IButtonReleasedHandler> m_ButtonReleased;
    };

    HRESULT
    CreateController(
        _In_ bool InDips,
        _In_opt_ HWND Window,
        _Out_ rt::ComPtr<RadialController> &Controller) noexcept
    {
        Controller = rt::Make<RadialController>(InDips, Window);
        if (!Controller)
            return E_OUTOFMEMORY;
        const HRESULT Status = Controller->Initialize();
        if (FAILED(Status))
            Controller = nullptr;
        return Status;
    }

    std::mutex SupportLock;
    bool SupportKnown = false;
    bool Supported = false;

    class RadialControllerStatics final
        : public rt::ActivationFactory<RadialControllerStatics, rdabi::IRadialControllerStatics, rt::Cloaked<rdabi::IRadialControllerInterop>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Input.RadialController"; }

        /* Answered once per process: whether the device manager class can be activated */
        STDMETHODIMP
        IsSupported(
            boolean *Result) override
        {
            std::scoped_lock Guard(SupportLock);

            if (!SupportKnown)
            {
                rt::ComPtr<rdabi::IDeviceManagerStatics> Statics;
                Supported = SUCCEEDED(SystemFactory(rdabi::DeviceManagerClass, Statics));
                SupportKnown = true;
            }
            *Result = Supported;
            return S_OK;
        }

        STDMETHODIMP
        CreateForCurrentView(
            rdabi::IRadialController **Result) override
        {
            rt::ComPtr<RadialController> Controller;

            *Result = nullptr;
            const HWND Window = ThreadCoreWindow();
            if (!Window)
                return Originate(RPC_E_WRONG_THREAD);

            const HRESULT Status = CreateController(true, Window, Controller);
            if (FAILED(Status))
                return Status;
            *Result = Controller.Detach();
            return S_OK;
        }

        STDMETHODIMP
        CreateForWindow(
            HWND Window,
            REFIID Iid,
            void **Object) override
        {
            rt::ComPtr<RadialController> Controller;

            *Object = nullptr;
            const HRESULT Status = CreateController(false, Window, Controller);
            if (FAILED(Status))
                return Status;
            return Controller->QueryInterface(Iid, Object);
        }
    };

    /* A RadialController whose events arrive on a thread of its own instead of the view's */
    class IndependentInputSource final
        : public rt::Object<IndependentInputSource, rdabi::IRadialControllerIndependentInputSource, rdabi::IRadialControllerIndependentInputSource2>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Input.Core.RadialControllerIndependentInputSource"; }
        static constexpr ULONG WeakReferenceSlot = 1;

        HRESULT
        Initialize(
            _In_ bool InDips,
            _In_opt_ HWND Window) noexcept
        {
            const HRESULT Status = CreateController(InDips, Window, m_Controller);
            if (FAILED(Status))
                return Status;
            return CwGetThreadDispatcher(m_Dispatcher.Put());
        }

        STDMETHODIMP
        get_Controller(
            rdabi::IRadialController **Value) override
        {
            *Value = nullptr;
            if (!m_Controller)
                return S_OK;
            return m_Controller->QueryInterface(__uuidof(rdabi::IRadialController), reinterpret_cast<void **>(Value));
        }

        STDMETHODIMP
        get_Dispatcher(
            wuc::ICoreDispatcher **Value) override
        {
            return Hand(m_Dispatcher.Get(), Value);
        }

        STDMETHODIMP
        get_DispatcherQueue(
            ws::IDispatcherQueue **Value) override
        {
            *Value = nullptr;
            if (!m_Dispatcher)
                return S_OK;
            return CwDispatcherQueue(CwDispatcherObject(m_Dispatcher.Get()), Value);
        }

    private:
        rt::ComPtr<RadialController> m_Controller;
        rt::ComPtr<wuc::ICoreDispatcher> m_Dispatcher;
    };

    HRESULT
    CreateSource(
        _In_ bool InDips,
        _In_opt_ HWND Window,
        _Out_ rt::ComPtr<IndependentInputSource> &Source) noexcept
    {
        Source = rt::Make<IndependentInputSource>();
        if (!Source)
            return E_OUTOFMEMORY;
        const HRESULT Status = Source->Initialize(InDips, Window);
        if (FAILED(Status))
            Source = nullptr;
        return Status;
    }

    /* The window a view's CoreWindow wraps */
    HRESULT
    ViewWindow(
        _In_ rdabi::ICoreApplicationView *View,
        _Out_ HWND *Window) noexcept
    {
        rt::ComPtr<wuc::ICoreWindow> Core;
        rt::ComPtr<ICoreWindowInterop> Interop;

        *Window = nullptr;
        if (!View)
            return E_INVALIDARG;

        HRESULT Status = View->get_CoreWindow(Core.Put());
        if (SUCCEEDED(Status) && !Core)
            Status = E_UNEXPECTED;
        if (SUCCEEDED(Status))
            Status = Core.As(Interop);
        if (SUCCEEDED(Status))
            Status = Interop->get_WindowHandle(Window);
        return Status;
    }

    class IndependentInputSourceStatics final
        : public rt::ActivationFactory<IndependentInputSourceStatics, rdabi::IRadialControllerIndependentInputSourceStatics,
                                       rt::Cloaked<rdabi::IRadialControllerIndependentInputSourceInterop>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Input.Core.RadialControllerIndependentInputSource"; }

        /* The source belongs on a thread of its own, so the view's thread is refused */
        STDMETHODIMP
        CreateForView(
            rdabi::ICoreApplicationView *View,
            rdabi::IRadialControllerIndependentInputSource **Result) override
        {
            rt::ComPtr<IndependentInputSource> Source;
            HWND Window;

            *Result = nullptr;
            if (ThreadCoreWindow())
                return Originate(RPC_E_WRONG_THREAD);

            HRESULT Status = ViewWindow(View, &Window);
            if (SUCCEEDED(Status))
                Status = CreateSource(true, Window, Source);
            if (FAILED(Status))
                return Status;
            *Result = Source.Detach();
            return S_OK;
        }

        STDMETHODIMP
        CreateForWindow(
            HWND Window,
            REFIID Iid,
            void **Object) override
        {
            rt::ComPtr<IndependentInputSource> Source;

            *Object = nullptr;
            const HRESULT Status = CreateSource(false, Window, Source);
            if (FAILED(Status))
                return Status;
            return Source->QueryInterface(Iid, Object);
        }
    };
}

HRESULT
CwCreateRadialControllerFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<RadialControllerStatics>(Factory);
}

HRESULT
CwCreateRadialControllerIndependentInputSourceFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<IndependentInputSourceStatics>(Factory);
}
