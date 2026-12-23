/*
 * PROJECT:     ReactOS Windows.Gaming.Input
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     RawGameController, Gamepad, UINavigationController and BatteryReport objects
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "gaminginput.hpp"

namespace
{
    using HeadsetHandler = wf::ITypedEventHandler<wgi::IGameController *, wgi::Headset *>;
    using UserHandler = wf::ITypedEventHandler<wgi::IGameController *, ws::UserChangedEventArgs *>;

    /* XInput pads report through a fixed RawGameController layout; these are its indices */
    enum PAD_BUTTON
    {
        PadA = 0,
        PadB,
        PadX,
        PadY,
        PadLeftBumper,
        PadRightBumper,
        PadBack,
        PadStart,
        PadLeftThumb,
        PadRightThumb,
        PadUp,
        PadRight,
        PadDown,
        PadLeft
    };

    enum PAD_AXIS
    {
        PadLeftY = 0,
        PadLeftX,
        PadRightY,
        PadRightX,
        PadLeftTrigger,
        PadRightTrigger
    };

    /* Which raw button each GamepadButtons flag reads, from bit 0 up; -1 is a flag the pad lacks */
    const INT PadButtonOfFlag[] = {
        PadStart, PadBack, PadA, PadB, PadX, PadY, PadUp, PadDown, PadLeft, PadRight,
        PadLeftBumper, PadRightBumper, PadLeftThumb, PadRightThumb, -1, -1, -1, -1
    };

    /* Stick and trigger directions UINavigationController treats as buttons */
    struct AXIS_PRESS
    {
        PAD_AXIS Axis;
        BOOL FromTop;
        DOUBLE Press;
        DOUBLE Release;
    };

    const AXIS_PRESS StickUp = { PadLeftY, TRUE, 0.86, 0.84 };
    const AXIS_PRESS StickDown = { PadLeftY, FALSE, 0.86, 0.84 };
    const AXIS_PRESS StickLeft = { PadLeftX, FALSE, 0.86, 0.84 };
    const AXIS_PRESS StickRight = { PadLeftX, TRUE, 0.86, 0.84 };
    const AXIS_PRESS ScrollUp = { PadRightY, TRUE, 0.86, 0.84 };
    const AXIS_PRESS ScrollDown = { PadRightY, FALSE, 0.86, 0.84 };
    const AXIS_PRESS ScrollLeft = { PadRightX, FALSE, 0.86, 0.84 };
    const AXIS_PRESS ScrollRight = { PadRightX, TRUE, 0.86, 0.84 };
    const AXIS_PRESS PageUp = { PadLeftTrigger, TRUE, 0.13, 0.11 };
    const AXIS_PRESS PageDown = { PadRightTrigger, TRUE, 0.13, 0.11 };

    /* Index of the one bit set in a flag value, or -1 */
    INT
    SingleFlag(
        _In_ UINT32 Flags)
    {
        if (!Flags || (Flags & (Flags - 1)))
            return -1;
        INT Bit = 0;
        while (!(Flags & 1))
        {
            Flags >>= 1;
            Bit++;
        }
        return Bit;
    }

    DOUBLE
    AxisOrZero(
        _In_ const GI_RAW_READING &Reading,
        _In_ INT Index)
    {
        return Index < static_cast<INT>(Reading.Axes.size()) ? Reading.Axes[Index] : 0.0;
    }

    BOOL
    ButtonOrUp(
        _In_ const GI_RAW_READING &Reading,
        _In_ INT Index)
    {
        return Index >= 0 && Index < static_cast<INT>(Reading.Buttons.size()) && Reading.Buttons[Index];
    }

    /* Presses past the press point, lets go below the release point and keeps the old state between */
    BOOL
    AxisPressed(
        _In_ const GI_RAW_READING &Reading,
        _In_ const AXIS_PRESS &Rule,
        _In_ BOOL Before)
    {
        DOUBLE Value = AxisOrZero(Reading, Rule.Axis);
        if (!Rule.FromTop)
            Value = 1.0 - Value;
        if (Value >= Rule.Press)
            return TRUE;
        if (Value > Rule.Release)
            return Before;
        return FALSE;
    }

    /* Clears both flags of a pair that cannot be held together */
    UINT32
    DropOpposites(
        _In_ UINT32 Flags,
        _In_ UINT32 Pair)
    {
        return ((Flags & Pair) == Pair) ? (Flags & ~Pair) : Flags;
    }

    wgi::GamepadReading
    PadReading(
        _In_ const GI_RAW_READING &Raw)
    {
        wgi::GamepadReading Reading = {};
        UINT32 Buttons = 0;

        Reading.Timestamp = Raw.Timestamp;
        for (INT Bit = 0; Bit < static_cast<INT>(ARRAYSIZE(PadButtonOfFlag)); Bit++)
        {
            if (ButtonOrUp(Raw, PadButtonOfFlag[Bit]))
                Buttons |= 1u << Bit;
        }
        Buttons = DropOpposites(Buttons, wgi::GamepadButtons_DPadUp | wgi::GamepadButtons_DPadDown);
        Buttons = DropOpposites(Buttons, wgi::GamepadButtons_DPadLeft | wgi::GamepadButtons_DPadRight);
        Reading.Buttons = static_cast<wgi::GamepadButtons>(Buttons);
        Reading.LeftTrigger = AxisOrZero(Raw, PadLeftTrigger);
        Reading.RightTrigger = AxisOrZero(Raw, PadRightTrigger);
        Reading.LeftThumbstickX = AxisOrZero(Raw, PadLeftX) * 2.0 - 1.0;
        Reading.LeftThumbstickY = AxisOrZero(Raw, PadLeftY) * 2.0 - 1.0;
        Reading.RightThumbstickX = AxisOrZero(Raw, PadRightX) * 2.0 - 1.0;
        Reading.RightThumbstickY = AxisOrZero(Raw, PadRightY) * 2.0 - 1.0;
        return Reading;
    }

    class BatteryReport final : public rt::Object<BatteryReport, wdp::IBatteryReport>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Devices.Power.BatteryReport"; }
        static constexpr ULONG WeakReferenceSlot = 1;

        HRESULT
        Initialize(
            _In_ const GI_BATTERY &Battery) noexcept
        {
            /* Each level stands for a fixed share of a 1000 mWh battery */
            static const INT32 Remaining[] = { 100, 400, 700, 1000 };

            if (Battery.Level < 1 || Battery.Level > ARRAYSIZE(Remaining))
                return E_INVALIDARG;

            HRESULT Status = MakeNumber(1000, m_Full.Put());
            if (SUCCEEDED(Status))
                Status = MakeNumber(Remaining[Battery.Level - 1], m_Remaining.Put());
            if (FAILED(Status))
                return Status;

            if (!Battery.Charging)
                m_Status = ABI::Windows::System::Power::BatteryStatus_Discharging;
            else if (Battery.Level == ARRAYSIZE(Remaining))
                m_Status = ABI::Windows::System::Power::BatteryStatus_Idle;
            else
                m_Status = ABI::Windows::System::Power::BatteryStatus_Charging;
            return S_OK;
        }

        STDMETHODIMP
        get_ChargeRateInMilliwatts(
            wf::IReference<INT32> **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            return S_OK;
        }

        STDMETHODIMP
        get_DesignCapacityInMilliwattHours(
            wf::IReference<INT32> **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            return S_OK;
        }

        STDMETHODIMP
        get_FullChargeCapacityInMilliwattHours(
            wf::IReference<INT32> **Value) override
        {
            return m_Full.CopyTo(Value);
        }

        STDMETHODIMP
        get_RemainingCapacityInMilliwattHours(
            wf::IReference<INT32> **Value) override
        {
            return m_Remaining.CopyTo(Value);
        }

        STDMETHODIMP
        get_Status(
            ABI::Windows::System::Power::BatteryStatus *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Status;
            return S_OK;
        }

    private:
        static HRESULT
        MakeNumber(
            _In_ INT32 Number,
            _Outptr_ wf::IReference<INT32> **Out) noexcept
        {
            rt::ComPtr<wf::IPropertyValueStatics> Values;
            rt::ComPtr<IInspectable> Boxed;
            rt::StringReference Name(L"Windows.Foundation.PropertyValue");

            HRESULT Status = RoGetActivationFactory(Name.Get(), __uuidof(wf::IPropertyValueStatics), Values.PutVoid());
            if (SUCCEEDED(Status))
                Status = Values->CreateInt32(Number, Boxed.Put());
            if (FAILED(Status))
                return Status;
            return Boxed->QueryInterface(__uuidof(wf::IReference<INT32>), reinterpret_cast<void **>(Out));
        }

        rt::ComPtr<wf::IReference<INT32>> m_Full;
        rt::ComPtr<wf::IReference<INT32>> m_Remaining;
        ABI::Windows::System::Power::BatteryStatus m_Status = ABI::Windows::System::Power::BatteryStatus_NotPresent;
    };

    /* IGameController, shared by every controller class; headsets and users never change here */
    template <class Derived>
    class GameControllerPart : public wgi::IGameController
    {
    public:
        using RtInterface = wgi::IGameController;

        STDMETHODIMP
        add_HeadsetConnected(
            HeadsetHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return AddTo(m_HeadsetConnected, Handler, Token);
        }

        STDMETHODIMP
        remove_HeadsetConnected(
            EventRegistrationToken Token) override
        {
            return m_HeadsetConnected.Remove(Token);
        }

        STDMETHODIMP
        add_HeadsetDisconnected(
            HeadsetHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return AddTo(m_HeadsetDisconnected, Handler, Token);
        }

        STDMETHODIMP
        remove_HeadsetDisconnected(
            EventRegistrationToken Token) override
        {
            return m_HeadsetDisconnected.Remove(Token);
        }

        STDMETHODIMP
        add_UserChanged(
            UserHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return AddTo(m_UserChanged, Handler, Token);
        }

        STDMETHODIMP
        remove_UserChanged(
            EventRegistrationToken Token) override
        {
            if (!Token.value)
                return E_INVALIDARG;
            return m_UserChanged.Remove(Token);
        }

        STDMETHODIMP
        get_Headset(
            wgi::IHeadset **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            return S_OK;
        }

        STDMETHODIMP
        get_IsWireless(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = static_cast<Derived *>(this)->Device()->Wireless ? TRUE : FALSE;
            return S_OK;
        }

        STDMETHODIMP
        get_User(
            ws::IUser **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            return S_OK;
        }

    private:
        template <class Handler>
        static HRESULT
        AddTo(
            rt::EventSource<Handler> &Source,
            Handler *Callback,
            EventRegistrationToken *Token)
        {
            if (!Token)
                return E_POINTER;
            Token->value = 0;
            if (!Callback)
                return E_INVALIDARG;
            return Source.Add(Callback, Token);
        }

        rt::EventSource<HeadsetHandler> m_HeadsetConnected;
        rt::EventSource<HeadsetHandler> m_HeadsetDisconnected;
        rt::EventSource<UserHandler> m_UserChanged;
    };

    template <class Derived>
    class BatteryPart : public wgi::IGameControllerBatteryInfo
    {
    public:
        using RtInterface = wgi::IGameControllerBatteryInfo;

        /* A device that reports no battery level has no report */
        STDMETHODIMP
        TryGetBatteryReport(
            wdp::IBatteryReport **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;

            const GI_BATTERY Battery = static_cast<Derived *>(this)->Device()->Battery();
            if (!Battery.Level)
                return S_OK;

            rt::ComPtr<BatteryReport> Report = rt::Make<BatteryReport>();
            if (!Report)
                return E_OUTOFMEMORY;
            const HRESULT Status = Report->Initialize(Battery);
            if (FAILED(Status))
                return Status;
            *Value = Report.Detach();
            return S_OK;
        }
    };

    /* Ties an object to its device and lets FromGameController find it again */
    template <class Derived>
    class SourcePart : public rt::Cloaked<IGiControllerSource>
    {
    public:
        GiDevice *STDMETHODCALLTYPE
        Device() override
        {
            return static_cast<Derived *>(this)->m_Device.get();
        }
    };

    class RawGameController final
        : public rt::Object<RawGameController, GameControllerPart<RawGameController>, BatteryPart<RawGameController>,
                            wgi::IRawGameController, wgi::IRawGameController2, SourcePart<RawGameController>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Gaming.Input.RawGameController"; }

        static std::span<const IID>
        IidList()
        {
            static const IID List[] = { __uuidof(wgi::IGameController), __uuidof(IWeakReferenceSource),
                                        __uuidof(wgi::IGameControllerBatteryInfo), __uuidof(wgi::IRawGameController),
                                        __uuidof(wgi::IRawGameController2) };
            return List;
        }

        explicit RawGameController(
            std::shared_ptr<GiDevice> Device) noexcept : m_Device(std::move(Device))
        {
        }

        using SourcePart<RawGameController>::Device;

        STDMETHODIMP
        get_AxisCount(
            INT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Device->AxisCount;
            return S_OK;
        }

        STDMETHODIMP
        get_ButtonCount(
            INT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Device->ButtonCount;
            return S_OK;
        }

        STDMETHODIMP
        get_SwitchCount(
            INT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Device->SwitchCount;
            return S_OK;
        }

        /* Force feedback over HID PID is not driven, so a device has no motors */
        STDMETHODIMP
        get_ForceFeedbackMotors(
            wfc::IVectorView<wgf::ForceFeedbackMotor *> **Value) override
        {
            if (!Value)
                return E_POINTER;
            return GiCreateEmptyMotors(Value);
        }

        STDMETHODIMP
        get_HardwareProductId(
            UINT16 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Device->ProductId;
            return S_OK;
        }

        STDMETHODIMP
        get_HardwareVendorId(
            UINT16 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Device->VendorId;
            return S_OK;
        }

        STDMETHODIMP
        GetButtonLabel(
            INT32 Index,
            wgi::GameControllerButtonLabel *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = wgi::GameControllerButtonLabel_None;
            if (Index < 0 || Index >= m_Device->ButtonCount)
                return E_INVALIDARG;
            *Value = m_Device->ButtonLabel(Index);
            return S_OK;
        }

        /* Fills as much of each array as both the caller and the device have */
        STDMETHODIMP
        GetCurrentReading(
            UINT32 ButtonSize,
            boolean *Buttons,
            UINT32 SwitchSize,
            wgi::GameControllerSwitchPosition *Switches,
            UINT32 AxisSize,
            DOUBLE *Axes,
            UINT64 *Timestamp) override
        {
            if (!Timestamp)
                return E_POINTER;

            GI_RAW_READING Reading;
            try
            {
                m_Device->ReadRaw(Reading);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }

            if (Buttons)
                std::copy_n(Reading.Buttons.begin(), std::min<size_t>(ButtonSize, Reading.Buttons.size()), Buttons);
            if (Switches)
                std::copy_n(Reading.Switches.begin(), std::min<size_t>(SwitchSize, Reading.Switches.size()), Switches);
            if (Axes)
                std::copy_n(Reading.Axes.begin(), std::min<size_t>(AxisSize, Reading.Axes.size()), Axes);
            *Timestamp = Reading.Timestamp;
            return S_OK;
        }

        STDMETHODIMP
        GetSwitchKind(
            INT32 Index,
            wgi::GameControllerSwitchKind *Value) override
        {
            if (Index < 0 || Index >= m_Device->SwitchCount)
                return E_INVALIDARG;
            if (!Value)
                return E_POINTER;
            *Value = m_Device->SwitchKind(Index);
            return S_OK;
        }

        /* Haptics over HID are not driven */
        STDMETHODIMP
        get_SimpleHapticsControllers(
            wfc::IVectorView<wdh::SimpleHapticsController *> **Value) override
        {
            if (!Value)
                return E_POINTER;
            return GiCreateEmptyHaptics(Value);
        }

        STDMETHODIMP
        get_NonRoamableId(
            HSTRING *Value) override
        {
            return rt::MakeString(m_Device->NonRoamableId, Value);
        }

        STDMETHODIMP
        get_DisplayName(
            HSTRING *Value) override
        {
            return rt::MakeString(m_Device->DisplayName, Value);
        }

        std::shared_ptr<GiDevice> m_Device;
    };

    class Gamepad final
        : public rt::Object<Gamepad, GameControllerPart<Gamepad>, BatteryPart<Gamepad>, wgi::IGamepad, wgi::IGamepad2,
                            SourcePart<Gamepad>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Gaming.Input.Gamepad"; }

        static std::span<const IID>
        IidList()
        {
            static const IID List[] = { __uuidof(wgi::IGameController), __uuidof(IWeakReferenceSource),
                                        __uuidof(wgi::IGameControllerBatteryInfo), __uuidof(wgi::IGamepad),
                                        __uuidof(wgi::IGamepad2) };
            return List;
        }

        explicit Gamepad(
            std::shared_ptr<GiDevice> Device) noexcept : m_Device(std::move(Device))
        {
        }

        using SourcePart<Gamepad>::Device;

        STDMETHODIMP
        get_Vibration(
            wgi::GamepadVibration *Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            *Value = m_Vibration;
            return S_OK;
        }

        /* Values outside 0 to 1 are refused; NaN passes, as on Windows */
        STDMETHODIMP
        put_Vibration(
            wgi::GamepadVibration Value) override
        {
            const DOUBLE Motors[] = { Value.LeftMotor, Value.RightMotor, Value.LeftTrigger, Value.RightTrigger };
            for (DOUBLE Motor : Motors)
            {
                if (Motor < 0.0 || Motor > 1.0)
                    return E_INVALIDARG;
            }

            std::scoped_lock Lock(m_Lock);
            m_Vibration = Value;
            m_Device->SetVibration(Value);
            return S_OK;
        }

        STDMETHODIMP
        GetCurrentReading(
            wgi::GamepadReading *Value) override
        {
            if (!Value)
                return E_POINTER;
            try
            {
                GI_RAW_READING Raw;
                m_Device->ReadRaw(Raw);
                *Value = PadReading(Raw);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        /* A flag the pad has no mapping for, or several flags at once, is refused */
        STDMETHODIMP
        GetButtonLabel(
            wgi::GamepadButtons Button,
            wgi::GameControllerButtonLabel *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = wgi::GameControllerButtonLabel_None;
            if (!Button)
                return S_OK;

            const INT Bit = SingleFlag(static_cast<UINT32>(Button));
            if (Bit < 0 || Bit >= static_cast<INT>(ARRAYSIZE(PadButtonOfFlag)))
                return E_INVALIDARG;
            if (PadButtonOfFlag[Bit] >= 0)
                *Value = m_Device->ButtonLabel(PadButtonOfFlag[Bit]);
            return S_OK;
        }

        std::shared_ptr<GiDevice> m_Device;

    private:
        std::mutex m_Lock;
        wgi::GamepadVibration m_Vibration = {};
    };

    /* Where each navigation flag comes from: a raw button, a stick or trigger direction, or both */
    struct NAV_SOURCE
    {
        INT Button;
        const AXIS_PRESS *Axis;
    };

    const NAV_SOURCE RequiredSources[] = {
        { PadStart, nullptr }, { PadBack, nullptr }, { PadA, nullptr }, { PadB, nullptr },
        { PadUp, &StickUp }, { PadDown, &StickDown }, { PadLeft, &StickLeft }, { PadRight, &StickRight }
    };

    const NAV_SOURCE OptionalSources[] = {
        { PadX, nullptr }, { PadY, nullptr }, { PadLeftThumb, nullptr }, { PadRightThumb, nullptr },
        { -1, &PageUp }, { -1, &PageDown }, { PadLeftBumper, nullptr }, { PadRightBumper, nullptr },
        { -1, &ScrollUp }, { -1, &ScrollDown }, { -1, &ScrollLeft }, { -1, &ScrollRight }
    };

    class UINavigationController final
        : public rt::Object<UINavigationController, GameControllerPart<UINavigationController>,
                            BatteryPart<UINavigationController>, wgi::IUINavigationController, SourcePart<UINavigationController>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Gaming.Input.UINavigationController"; }

        static std::span<const IID>
        IidList()
        {
            static const IID List[] = { __uuidof(wgi::IGameController), __uuidof(IWeakReferenceSource),
                                        __uuidof(wgi::IGameControllerBatteryInfo), __uuidof(wgi::IUINavigationController) };
            return List;
        }

        explicit UINavigationController(
            std::shared_ptr<GiDevice> Device) noexcept : m_Device(std::move(Device))
        {
        }

        using SourcePart<UINavigationController>::Device;

        STDMETHODIMP
        GetCurrentReading(
            wgi::UINavigationReading *Value) override
        {
            if (!Value)
                return E_POINTER;

            GI_RAW_READING Raw;
            try
            {
                m_Device->ReadRaw(Raw);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }

            std::scoped_lock Lock(m_Lock);
            m_Required = Collect(Raw, RequiredSources, m_Required);
            m_Required = DropOpposites(m_Required, wgi::RequiredUINavigationButtons_Up | wgi::RequiredUINavigationButtons_Down);
            m_Required = DropOpposites(m_Required, wgi::RequiredUINavigationButtons_Left | wgi::RequiredUINavigationButtons_Right);
            m_Optional = Collect(Raw, OptionalSources, m_Optional);
            m_Optional = DropOpposites(m_Optional, wgi::OptionalUINavigationButtons_PageUp | wgi::OptionalUINavigationButtons_PageDown);
            m_Optional = DropOpposites(m_Optional, wgi::OptionalUINavigationButtons_PageLeft | wgi::OptionalUINavigationButtons_PageRight);
            m_Optional = DropOpposites(m_Optional, wgi::OptionalUINavigationButtons_ScrollUp | wgi::OptionalUINavigationButtons_ScrollDown);
            m_Optional = DropOpposites(m_Optional, wgi::OptionalUINavigationButtons_ScrollLeft | wgi::OptionalUINavigationButtons_ScrollRight);

            Value->Timestamp = Raw.Timestamp;
            Value->RequiredButtons = static_cast<wgi::RequiredUINavigationButtons>(m_Required);
            Value->OptionalButtons = static_cast<wgi::OptionalUINavigationButtons>(m_Optional);
            return S_OK;
        }

        STDMETHODIMP
        GetOptionalButtonLabel(
            wgi::OptionalUINavigationButtons Button,
            wgi::GameControllerButtonLabel *Value) override
        {
            return LabelOf(OptionalSources, static_cast<UINT32>(Button), Value);
        }

        STDMETHODIMP
        GetRequiredButtonLabel(
            wgi::RequiredUINavigationButtons Button,
            wgi::GameControllerButtonLabel *Value) override
        {
            return LabelOf(RequiredSources, static_cast<UINT32>(Button), Value);
        }

        std::shared_ptr<GiDevice> m_Device;

    private:
        static UINT32
        Collect(
            _In_ const GI_RAW_READING &Raw,
            _In_ std::span<const NAV_SOURCE> Sources,
            _In_ UINT32 Before)
        {
            UINT32 Flags = 0;
            for (size_t Bit = 0; Bit < Sources.size(); Bit++)
            {
                const UINT32 Flag = 1u << Bit;
                BOOL Pressed = ButtonOrUp(Raw, Sources[Bit].Button);
                if (!Pressed && Sources[Bit].Axis)
                    Pressed = AxisPressed(Raw, *Sources[Bit].Axis, (Before & Flag) != 0);
                if (Pressed)
                    Flags |= Flag;
            }
            return Flags;
        }

        /* The label of the raw button behind a flag; triggers carry their own labels, sticks none */
        HRESULT
        LabelOf(
            _In_ std::span<const NAV_SOURCE> Sources,
            _In_ UINT32 Flags,
            _Out_ wgi::GameControllerButtonLabel *Value)
        {
            if (!Value)
                return E_POINTER;
            *Value = wgi::GameControllerButtonLabel_None;
            if (!Flags)
                return S_OK;

            const INT Bit = SingleFlag(Flags);
            if (Bit < 0 || Bit >= static_cast<INT>(Sources.size()))
                return E_INVALIDARG;
            if (Sources[Bit].Button >= 0)
                *Value = m_Device->ButtonLabel(Sources[Bit].Button);
            else if (Sources[Bit].Axis->Axis == PadLeftTrigger)
                *Value = wgi::GameControllerButtonLabel_XboxLeftTrigger;
            else if (Sources[Bit].Axis->Axis == PadRightTrigger)
                *Value = wgi::GameControllerButtonLabel_XboxRightTrigger;
            return S_OK;
        }

        std::mutex m_Lock;
        UINT32 m_Required = 0;
        UINT32 m_Optional = 0;
    };
}

HRESULT
GiCreateController(
    _In_ GI_KIND Kind,
    _In_ const std::shared_ptr<GiDevice> &Device,
    _Outptr_ IInspectable **Controller) noexcept
{
    switch (Kind)
    {
        case GiKindRaw:
            return rt::MakeAs<IInspectable>(new (std::nothrow) RawGameController(Device), Controller);
        case GiKindGamepad:
            return rt::MakeAs<IInspectable>(new (std::nothrow) Gamepad(Device), Controller);
        case GiKindNavigation:
            return rt::MakeAs<IInspectable>(new (std::nothrow) UINavigationController(Device), Controller);
        default:
            *Controller = nullptr;
            return E_INVALIDARG;
    }
}
