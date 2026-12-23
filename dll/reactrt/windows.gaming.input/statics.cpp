/*
 * PROJECT:     ReactOS Windows.Gaming.Input
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Statics of the six controller classes
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "gaminginput.hpp"

namespace
{
    /*
     * What the statics of every controller class share. Kind picks the class, T is the runtime class
     * and I its default interface. Making a factory starts the device watcher, as on Windows.
     */
    template <GI_KIND Kind, class T, class I>
    class ControllerStaticsPart : public rt::Cloaked<wgc::ICustomGameControllerFactory>
    {
    public:
        ControllerStaticsPart() noexcept
        {
            GiStartDevices();
        }

        /* Controllers come only from this module's own devices */
        STDMETHODIMP
        CreateGameController(
            wgc::IGameControllerProvider *Provider,
            IInspectable **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (!Provider)
                return E_INVALIDARG;
            return E_NOINTERFACE;
        }

        STDMETHODIMP
        OnGameControllerAdded(
            wgi::IGameController *Value) override
        {
            UNREFERENCED_PARAMETER(Value);
            return S_OK;
        }

        STDMETHODIMP
        OnGameControllerRemoved(
            wgi::IGameController *Value) override
        {
            UNREFERENCED_PARAMETER(Value);
            return S_OK;
        }

    protected:
        static HRESULT
        AddHandler(
            _In_ BOOL Removed,
            _In_opt_ wf::IEventHandler<T *> *Handler,
            _Out_ EventRegistrationToken *Token)
        {
            return (Removed ? GiEvents<T>::Removed : GiEvents<T>::Added).Add(Handler, Token);
        }

        static HRESULT
        RemoveHandler(
            _In_ BOOL Removed,
            _In_ EventRegistrationToken Token)
        {
            return (Removed ? GiEvents<T>::Removed : GiEvents<T>::Added).Remove(Token);
        }

        static HRESULT
        List(
            _Outptr_ wfc::IVectorView<T *> **Value)
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;

            rt::ComPtr<IInspectable> View;
            const HRESULT Status = GiGetControllers(Kind, View.Put());
            if (FAILED(Status))
                return Status;
            return View->QueryInterface(__uuidof(wfc::IVectorView<T *>), reinterpret_cast<void **>(Value));
        }

        static HRESULT
        From(
            _In_opt_ wgi::IGameController *Controller,
            _Outptr_result_maybenull_ I **Value)
        {
            return GiFromGameController(Kind, Controller, __uuidof(I), reinterpret_cast<void **>(Value));
        }
    };

    class RawGameControllerStatics final
        : public rt::ActivationFactory<RawGameControllerStatics, wgi::IRawGameControllerStatics,
                                       ControllerStaticsPart<GiKindRaw, wgi::RawGameController, wgi::IRawGameController>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Gaming.Input.RawGameController"; }

        STDMETHODIMP
        add_RawGameControllerAdded(
            wf::IEventHandler<wgi::RawGameController *> *Handler,
            EventRegistrationToken *Token) override
        {
            return AddHandler(FALSE, Handler, Token);
        }

        STDMETHODIMP
        remove_RawGameControllerAdded(
            EventRegistrationToken Token) override
        {
            return RemoveHandler(FALSE, Token);
        }

        STDMETHODIMP
        add_RawGameControllerRemoved(
            wf::IEventHandler<wgi::RawGameController *> *Handler,
            EventRegistrationToken *Token) override
        {
            return AddHandler(TRUE, Handler, Token);
        }

        STDMETHODIMP
        remove_RawGameControllerRemoved(
            EventRegistrationToken Token) override
        {
            return RemoveHandler(TRUE, Token);
        }

        STDMETHODIMP
        get_RawGameControllers(
            wfc::IVectorView<wgi::RawGameController *> **Value) override
        {
            return List(Value);
        }

        STDMETHODIMP
        FromGameController(
            wgi::IGameController *Controller,
            wgi::IRawGameController **Value) override
        {
            return From(Controller, Value);
        }
    };

    class GamepadStatics final
        : public rt::ActivationFactory<GamepadStatics, wgi::IGamepadStatics, wgi::IGamepadStatics2,
                                       ControllerStaticsPart<GiKindGamepad, wgi::Gamepad, wgi::IGamepad>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Gaming.Input.Gamepad"; }

        STDMETHODIMP
        add_GamepadAdded(
            wf::IEventHandler<wgi::Gamepad *> *Handler,
            EventRegistrationToken *Token) override
        {
            return AddHandler(FALSE, Handler, Token);
        }

        STDMETHODIMP
        remove_GamepadAdded(
            EventRegistrationToken Token) override
        {
            return RemoveHandler(FALSE, Token);
        }

        STDMETHODIMP
        add_GamepadRemoved(
            wf::IEventHandler<wgi::Gamepad *> *Handler,
            EventRegistrationToken *Token) override
        {
            return AddHandler(TRUE, Handler, Token);
        }

        STDMETHODIMP
        remove_GamepadRemoved(
            EventRegistrationToken Token) override
        {
            return RemoveHandler(TRUE, Token);
        }

        STDMETHODIMP
        get_Gamepads(
            wfc::IVectorView<wgi::Gamepad *> **Value) override
        {
            return List(Value);
        }

        STDMETHODIMP
        FromGameController(
            wgi::IGameController *Controller,
            wgi::IGamepad **Value) override
        {
            return From(Controller, Value);
        }
    };

    class UINavigationControllerStatics final
        : public rt::ActivationFactory<UINavigationControllerStatics, wgi::IUINavigationControllerStatics,
                                       wgi::IUINavigationControllerStatics2,
                                       ControllerStaticsPart<GiKindNavigation, wgi::UINavigationController, wgi::IUINavigationController>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Gaming.Input.UINavigationController"; }

        STDMETHODIMP
        add_UINavigationControllerAdded(
            wf::IEventHandler<wgi::UINavigationController *> *Handler,
            EventRegistrationToken *Token) override
        {
            return AddHandler(FALSE, Handler, Token);
        }

        STDMETHODIMP
        remove_UINavigationControllerAdded(
            EventRegistrationToken Token) override
        {
            return RemoveHandler(FALSE, Token);
        }

        STDMETHODIMP
        add_UINavigationControllerRemoved(
            wf::IEventHandler<wgi::UINavigationController *> *Handler,
            EventRegistrationToken *Token) override
        {
            return AddHandler(TRUE, Handler, Token);
        }

        STDMETHODIMP
        remove_UINavigationControllerRemoved(
            EventRegistrationToken Token) override
        {
            return RemoveHandler(TRUE, Token);
        }

        STDMETHODIMP
        get_UINavigationControllers(
            wfc::IVectorView<wgi::UINavigationController *> **Value) override
        {
            return List(Value);
        }

        STDMETHODIMP
        FromGameController(
            wgi::IGameController *Controller,
            wgi::IUINavigationController **Value) override
        {
            return From(Controller, Value);
        }
    };

    /* Arcade sticks, flight sticks and wheels need per device mappings, which no source provides yet */
    class ArcadeStickStatics final
        : public rt::ActivationFactory<ArcadeStickStatics, wgi::IArcadeStickStatics, wgi::IArcadeStickStatics2,
                                       ControllerStaticsPart<GiKindArcadeStick, wgi::ArcadeStick, wgi::IArcadeStick>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Gaming.Input.ArcadeStick"; }

        STDMETHODIMP
        add_ArcadeStickAdded(
            wf::IEventHandler<wgi::ArcadeStick *> *Handler,
            EventRegistrationToken *Token) override
        {
            return AddHandler(FALSE, Handler, Token);
        }

        STDMETHODIMP
        remove_ArcadeStickAdded(
            EventRegistrationToken Token) override
        {
            return RemoveHandler(FALSE, Token);
        }

        STDMETHODIMP
        add_ArcadeStickRemoved(
            wf::IEventHandler<wgi::ArcadeStick *> *Handler,
            EventRegistrationToken *Token) override
        {
            return AddHandler(TRUE, Handler, Token);
        }

        STDMETHODIMP
        remove_ArcadeStickRemoved(
            EventRegistrationToken Token) override
        {
            return RemoveHandler(TRUE, Token);
        }

        STDMETHODIMP
        get_ArcadeSticks(
            wfc::IVectorView<wgi::ArcadeStick *> **Value) override
        {
            return List(Value);
        }

        STDMETHODIMP
        FromGameController(
            wgi::IGameController *Controller,
            wgi::IArcadeStick **Value) override
        {
            return From(Controller, Value);
        }
    };

    class FlightStickStatics final
        : public rt::ActivationFactory<FlightStickStatics, wgi::IFlightStickStatics,
                                       ControllerStaticsPart<GiKindFlightStick, wgi::FlightStick, wgi::IFlightStick>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Gaming.Input.FlightStick"; }

        STDMETHODIMP
        add_FlightStickAdded(
            wf::IEventHandler<wgi::FlightStick *> *Handler,
            EventRegistrationToken *Token) override
        {
            return AddHandler(FALSE, Handler, Token);
        }

        STDMETHODIMP
        remove_FlightStickAdded(
            EventRegistrationToken Token) override
        {
            return RemoveHandler(FALSE, Token);
        }

        STDMETHODIMP
        add_FlightStickRemoved(
            wf::IEventHandler<wgi::FlightStick *> *Handler,
            EventRegistrationToken *Token) override
        {
            return AddHandler(TRUE, Handler, Token);
        }

        STDMETHODIMP
        remove_FlightStickRemoved(
            EventRegistrationToken Token) override
        {
            return RemoveHandler(TRUE, Token);
        }

        STDMETHODIMP
        get_FlightSticks(
            wfc::IVectorView<wgi::FlightStick *> **Value) override
        {
            return List(Value);
        }

        STDMETHODIMP
        FromGameController(
            wgi::IGameController *Controller,
            wgi::IFlightStick **Value) override
        {
            return From(Controller, Value);
        }
    };

    class RacingWheelStatics final
        : public rt::ActivationFactory<RacingWheelStatics, wgi::IRacingWheelStatics, wgi::IRacingWheelStatics2,
                                       ControllerStaticsPart<GiKindRacingWheel, wgi::RacingWheel, wgi::IRacingWheel>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Gaming.Input.RacingWheel"; }

        STDMETHODIMP
        add_RacingWheelAdded(
            wf::IEventHandler<wgi::RacingWheel *> *Handler,
            EventRegistrationToken *Token) override
        {
            return AddHandler(FALSE, Handler, Token);
        }

        STDMETHODIMP
        remove_RacingWheelAdded(
            EventRegistrationToken Token) override
        {
            return RemoveHandler(FALSE, Token);
        }

        STDMETHODIMP
        add_RacingWheelRemoved(
            wf::IEventHandler<wgi::RacingWheel *> *Handler,
            EventRegistrationToken *Token) override
        {
            return AddHandler(TRUE, Handler, Token);
        }

        STDMETHODIMP
        remove_RacingWheelRemoved(
            EventRegistrationToken Token) override
        {
            return RemoveHandler(TRUE, Token);
        }

        STDMETHODIMP
        get_RacingWheels(
            wfc::IVectorView<wgi::RacingWheel *> **Value) override
        {
            return List(Value);
        }

        STDMETHODIMP
        FromGameController(
            wgi::IGameController *Controller,
            wgi::IRacingWheel **Value) override
        {
            return From(Controller, Value);
        }
    };
}

HRESULT
GiCreateRawGameControllerFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<RawGameControllerStatics>(Factory);
}

HRESULT
GiCreateGamepadFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<GamepadStatics>(Factory);
}

HRESULT
GiCreateUINavigationControllerFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<UINavigationControllerStatics>(Factory);
}

HRESULT
GiCreateArcadeStickFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<ArcadeStickStatics>(Factory);
}

HRESULT
GiCreateFlightStickFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<FlightStickStatics>(Factory);
}

HRESULT
GiCreateRacingWheelFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<RacingWheelStatics>(Factory);
}
