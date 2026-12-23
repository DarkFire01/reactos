/*
 * PROJECT:     ReactOS Windows.UI
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Interfaces of RadialController and the interactive object device stack under it
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <windows.devices.haptics.h>

namespace wdh = ABI::Windows::Devices::Haptics;

namespace rdabi
{
    /* Haptics drivers hand their controllers to the system through these */
    struct __declspec(uuid("36aefd67-73ff-11e6-a60e-2c27d7404e85")) __declspec(novtable) IHapticsSource : wdh::ISimpleHapticsController
    {
    };

    struct __declspec(uuid("36aefd68-73ff-11e6-a60e-2c27d7404e85")) __declspec(novtable) IHapticsSourceStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateHapticsController(IHapticsSource *Source, wdh::ISimpleHapticsController **Controller) = 0;
    };

    struct __declspec(uuid("36aefd69-73ff-11e6-a60e-2c27d7404e85")) __declspec(novtable) IHapticsFeedbackStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateFeedbackInstance(UINT16 Ordinal, UINT16 Waveform, wf::TimeSpan Duration,
                                                                 wdh::ISimpleHapticsControllerFeedback **Feedback) = 0;
    };

    struct __declspec(uuid("c21768be-3673-4921-abd3-11f006413e50")) __declspec(novtable) IHapticsFeedbackOrdinal : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Ordinal(UINT16 *Value) = 0;
    };

    /* Windows.UI.Internal.Input */
    struct IDevice;
    struct IButtonCaps;
    struct IDialCaps;
    struct IPointerCaps;
    struct IWheelCaps;
    struct ISliderCaps;
    struct IObjectInfo;

    struct __declspec(uuid("053aad62-9eba-401e-bb52-076c955e30c9")) __declspec(novtable) IButtonState : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ButtonId(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsPressed(boolean *Value) = 0;
    };

    /* IVectorView of the button states */
    struct __declspec(uuid("4b0331c5-0fb7-5ac2-9698-d7793f83103b")) __declspec(novtable) IButtonStateList : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetAt(UINT32 Index, IButtonState **Item) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Size(UINT32 *Size) = 0;
        virtual HRESULT STDMETHODCALLTYPE IndexOf(IButtonState *Item, UINT32 *Index, boolean *Found) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetMany(UINT32 Start, UINT32 Capacity, IButtonState **Items, UINT32 *Actual) = 0;
    };

    struct __declspec(uuid("d948dc62-e781-41a0-9eee-00d015fc1eb5")) __declspec(novtable) IObjectProperties : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ContactRect(wf::Rect *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE Reserved7() = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ButtonsState(IButtonStateList **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsCanceled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_InteractiveObjectUpdateKind(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE HasUsage(UINT32 Page, UINT32 Usage, boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetUsageValue(UINT32 Page, UINT32 Usage, INT32 *Value) = 0;
    };

    struct __declspec(uuid("a3849161-6a78-11e6-bf80-2c27d7404e85")) __declspec(novtable) IObjectProperties2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_SimpleHapticsController(wdh::ISimpleHapticsController **Value) = 0;
    };

    struct __declspec(uuid("3550787e-cc4a-4701-b47a-853416431510")) __declspec(novtable) IObjectInfo : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_InteractiveObjectId(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Position(wf::Point *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ObjectInfoId(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Timestamp(UINT64 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsInContact(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsConnected(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsEngaged(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Properties(IObjectProperties **Value) = 0;
    };

    struct __declspec(uuid("2b15c8f8-53ac-4ea1-b2d9-6adbb30ee302")) __declspec(novtable) ICommonArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_InteractiveObjectId(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CurrentInteractiveObjectInfo(IObjectInfo **Value) = 0;
    };

    struct __declspec(uuid("d2e1aa12-750c-4443-bec1-6ffd8c06353e")) __declspec(novtable) IObjectArgs : IInspectable
    {
    };

    struct __declspec(uuid("879910b6-7fac-4c3f-b1ac-d38d1e0e47cf")) __declspec(novtable) IButtonArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ButtonId(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsPressed(boolean *Value) = 0;
    };

    struct __declspec(uuid("72513b73-de1e-4652-a04a-75e74f6787f1")) __declspec(novtable) IDeltaArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ComponentId(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Delta(DOUBLE *Value) = 0;
    };

    /* Windows.Foundation.TypedEventHandler instances of the device stack */
    template <class Sender, class Args>
    struct __declspec(novtable) Handler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(Sender *Source, Args *Arguments) = 0;
    };

    struct __declspec(uuid("21f873c1-30f4-5762-82c8-48c5ffdc7c45")) __declspec(novtable) IDeviceHandler : Handler<IDevice, IObjectArgs>
    {
    };

    struct __declspec(uuid("4edd7bda-61f1-5ccc-a94c-c4bd74c8d573")) __declspec(novtable) IButtonHandler : Handler<IButtonCaps, IButtonArgs>
    {
    };

    struct __declspec(uuid("33a05bff-4f62-5d17-82b8-3d8cac9182e0")) __declspec(novtable) IDialHandler : Handler<IDialCaps, IDeltaArgs>
    {
    };

    struct __declspec(uuid("ff9cb3d2-f68e-504c-abc6-defacf94854b")) __declspec(novtable) IPointerHandler : Handler<IPointerCaps, IObjectArgs>
    {
    };

    struct __declspec(uuid("ae111cde-4b05-5f4d-91c0-0e1486e5ae25")) __declspec(novtable) IWheelHandler : Handler<IWheelCaps, IDeltaArgs>
    {
    };

    struct __declspec(uuid("08d9e291-88a6-575d-9f0e-9aaa9f7c8cd8")) __declspec(novtable) ISliderHandler : Handler<ISliderCaps, IDeltaArgs>
    {
    };

    struct __declspec(uuid("8e78c64e-279d-4edd-ae18-a070e5289ba7")) __declspec(novtable) IButtonCaps : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ButtonsCount(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ButtonPressed(IButtonHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ButtonPressed(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ButtonReleased(IButtonHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ButtonReleased(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("a3849160-6a78-11e6-bf80-2c27d7404e85")) __declspec(novtable) IButtonCaps2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE add_ButtonHolding(IButtonHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ButtonHolding(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("8508819c-0776-483f-9e4e-857dec30a72e")) __declspec(novtable) IDialCaps : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_DialsCount(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_RotationResolution(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_RotationResolution(DOUBLE Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HapticsMode(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_HapticsMode(INT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_DialRotated(IDialHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_DialRotated(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("6d57ec88-4778-42bb-8803-13fe3c552553")) __declspec(novtable) IPointerCaps : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_IsOnScreenSupported(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ContactStarted(IPointerHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ContactStarted(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ContactRemoved(IPointerHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ContactRemoved(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ObjectMoved(IPointerHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ObjectMoved(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ObjectEntered(IPointerHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ObjectEntered(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ObjectExited(IPointerHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ObjectExited(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("c64a5de6-0c67-4b38-99c0-a24eb5926a95")) __declspec(novtable) IWheelCaps : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_WheelsCount(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_WheelRotated(IWheelHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_WheelRotated(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("5b0c2f8e-1172-4b4f-b529-60f1824592f5")) __declspec(novtable) ISliderCaps : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_SlidersCount(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_SliderMoved(ISliderHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_SliderMoved(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("57ee82bb-7e21-4753-8a23-d98a89aef84b")) __declspec(novtable) IDevice : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_InteractiveObjectId(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_Engaged(IDeviceHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_Engaged(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_Disengaged(IDeviceHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_Disengaged(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_CaptureLost(IDeviceHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_CaptureLost(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_CaptureAcquired(IDeviceHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_CaptureAcquired(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetWheelCapabilities(IWheelCaps **Caps) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetSliderCapabilities(ISliderCaps **Caps) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetDialCapabilities(IDialCaps **Caps) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetButtonCapabilities(IButtonCaps **Caps) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetPointerCapabilities(IPointerCaps **Caps) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetInteractiveObjectFocus(UINT64 InputSink, INT32 Promotion) = 0;
    };

    struct __declspec(uuid("b78d34aa-f582-48c6-8a73-2278850cfca7")) __declspec(novtable) IDeviceManager : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_InputSinkToken(UINT64 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetInteractiveObjectDevice(UINT32 Id, IDevice **Device) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetInteractiveObjectDeviceExclusive(UINT32 Id, boolean Exclusive, IDevice **Device) = 0;
        virtual HRESULT STDMETHODCALLTYPE ProcessEvents() = 0;
    };

    struct __declspec(uuid("44c7e9ed-2fe7-4e9b-983e-a7ee27f171f6")) __declspec(novtable) IDeviceManagerStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetInteractiveObjectDeviceManager(IDeviceManager **Manager) = 0;
    };

    /* Windows.UI.Input */
    struct IRadialController;

    struct __declspec(uuid("8506b35d-f640-4412-aba0-bad077e5ea8a")) __declspec(novtable) IRadialControllerMenu : IInspectable
    {
    };

    struct __declspec(uuid("206aa434-e651-11e5-bf62-2c27d7404e85")) __declspec(novtable) IRadialControllerScreenContact : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Bounds(wf::Rect *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Position(wf::Point *Value) = 0;
    };

    struct __declspec(uuid("206aa436-e651-11e5-bf62-2c27d7404e85")) __declspec(novtable) IRadialControllerScreenContactStartedEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Contact(IRadialControllerScreenContact **Value) = 0;
    };

    struct __declspec(uuid("3d577ef0-3cee-11e6-b535-001bdc06ab3b")) __declspec(novtable) IRadialControllerScreenContactStartedEventArgs2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_IsButtonPressed(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SimpleHapticsController(wdh::ISimpleHapticsController **Value) = 0;
    };

    struct __declspec(uuid("206aa437-e651-11e5-bf62-2c27d7404e85")) __declspec(novtable) IRadialControllerScreenContactContinuedEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Contact(IRadialControllerScreenContact **Value) = 0;
    };

    struct __declspec(uuid("3d577ef1-3cee-11e6-b535-001bdc06ab3b")) __declspec(novtable) IRadialControllerScreenContactContinuedEventArgs2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_IsButtonPressed(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SimpleHapticsController(wdh::ISimpleHapticsController **Value) = 0;
    };

    struct __declspec(uuid("3d577ef2-3cee-11e6-b535-001bdc06ab3b")) __declspec(novtable) IRadialControllerScreenContactEndedEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_IsButtonPressed(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SimpleHapticsController(wdh::ISimpleHapticsController **Value) = 0;
    };

    struct __declspec(uuid("206aa435-e651-11e5-bf62-2c27d7404e85")) __declspec(novtable) IRadialControllerRotationChangedEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_RotationDeltaInDegrees(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Contact(IRadialControllerScreenContact **Value) = 0;
    };

    struct __declspec(uuid("3d577eec-4cee-11e6-b535-001bdc06ab3b")) __declspec(novtable) IRadialControllerRotationChangedEventArgs2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_IsButtonPressed(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SimpleHapticsController(wdh::ISimpleHapticsController **Value) = 0;
    };

    struct __declspec(uuid("206aa438-e651-11e5-bf62-2c27d7404e85")) __declspec(novtable) IRadialControllerButtonClickedEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Contact(IRadialControllerScreenContact **Value) = 0;
    };

    struct __declspec(uuid("3d577ef3-3cee-11e6-b535-001bdc06ab3b")) __declspec(novtable) IRadialControllerButtonClickedEventArgs2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_SimpleHapticsController(wdh::ISimpleHapticsController **Value) = 0;
    };

    struct __declspec(uuid("206aa439-e651-11e5-bf62-2c27d7404e85")) __declspec(novtable) IRadialControllerControlAcquiredEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Contact(IRadialControllerScreenContact **Value) = 0;
    };

    struct __declspec(uuid("3d577ef4-3cee-11e6-b535-001bdc06ab3b")) __declspec(novtable) IRadialControllerControlAcquiredEventArgs2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_IsButtonPressed(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SimpleHapticsController(wdh::ISimpleHapticsController **Value) = 0;
    };

    struct __declspec(uuid("3d577eed-4cee-11e6-b535-001bdc06ab3b")) __declspec(novtable) IRadialControllerButtonPressedEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Contact(IRadialControllerScreenContact **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SimpleHapticsController(wdh::ISimpleHapticsController **Value) = 0;
    };

    struct __declspec(uuid("3d577eee-3cee-11e6-b535-001bdc06ab3b")) __declspec(novtable) IRadialControllerButtonHoldingEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Contact(IRadialControllerScreenContact **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SimpleHapticsController(wdh::ISimpleHapticsController **Value) = 0;
    };

    struct __declspec(uuid("3d577eef-3cee-11e6-b535-001bdc06ab3b")) __declspec(novtable) IRadialControllerButtonReleasedEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Contact(IRadialControllerScreenContact **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SimpleHapticsController(wdh::ISimpleHapticsController **Value) = 0;
    };

    /* TypedEventHandler<RadialController, Args> instances */
    struct __declspec(uuid("5e0f93b1-c2f2-5351-82aa-6cf5f4c2d068")) __declspec(novtable) IRadialHandler : Handler<IRadialController, IInspectable>
    {
    };

    struct __declspec(uuid("1f2d584e-3ad8-5049-b451-3a44a102fa82")) __declspec(novtable) IScreenContactStartedHandler
        : Handler<IRadialController, IRadialControllerScreenContactStartedEventArgs>
    {
    };

    struct __declspec(uuid("30579e67-fb4f-5d38-83b4-9cb610090def")) __declspec(novtable) IScreenContactContinuedHandler
        : Handler<IRadialController, IRadialControllerScreenContactContinuedEventArgs>
    {
    };

    struct __declspec(uuid("8fe73ac9-8a36-5152-815d-03310ee8bf85")) __declspec(novtable) IRotationChangedHandler
        : Handler<IRadialController, IRadialControllerRotationChangedEventArgs>
    {
    };

    struct __declspec(uuid("d09d9fcc-edb8-56c0-856d-70e477a9ddf3")) __declspec(novtable) IButtonClickedHandler
        : Handler<IRadialController, IRadialControllerButtonClickedEventArgs>
    {
    };

    struct __declspec(uuid("4ec5f3fd-b217-5452-a2bd-9725ce9f6675")) __declspec(novtable) IControlAcquiredHandler
        : Handler<IRadialController, IRadialControllerControlAcquiredEventArgs>
    {
    };

    struct __declspec(uuid("660bee4a-4fed-5a62-aa5d-8113b477bc69")) __declspec(novtable) IButtonPressedHandler
        : Handler<IRadialController, IRadialControllerButtonPressedEventArgs>
    {
    };

    struct __declspec(uuid("4c44f2ff-3a4a-51ba-a01f-9f2002471f59")) __declspec(novtable) IButtonHoldingHandler
        : Handler<IRadialController, IRadialControllerButtonHoldingEventArgs>
    {
    };

    struct __declspec(uuid("c22ff62c-c642-5d50-9340-fe163122720c")) __declspec(novtable) IButtonReleasedHandler
        : Handler<IRadialController, IRadialControllerButtonReleasedEventArgs>
    {
    };

    struct __declspec(uuid("3055d1c8-df51-43d4-b23b-0e1037467a09")) __declspec(novtable) IRadialController : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Menu(IRadialControllerMenu **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_RotationResolutionInDegrees(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_RotationResolutionInDegrees(DOUBLE Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_UseAutomaticHapticFeedback(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_UseAutomaticHapticFeedback(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ScreenContactStarted(IScreenContactStartedHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ScreenContactStarted(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ScreenContactEnded(IRadialHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ScreenContactEnded(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ScreenContactContinued(IScreenContactContinuedHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ScreenContactContinued(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ControlLost(IRadialHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ControlLost(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_RotationChanged(IRotationChangedHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_RotationChanged(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ButtonClicked(IButtonClickedHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ButtonClicked(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ControlAcquired(IControlAcquiredHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ControlAcquired(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("3d577eff-4cee-11e6-b535-001bdc06ab3b")) __declspec(novtable) IRadialController2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE add_ButtonPressed(IButtonPressedHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ButtonPressed(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ButtonHolding(IButtonHoldingHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ButtonHolding(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ButtonReleased(IButtonReleasedHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ButtonReleased(EventRegistrationToken Token) = 0;
    };

    /* The input sink token the controller's device manager listens on */
    struct __declspec(uuid("973fd148-efb0-4e95-ac89-f48a9099b019")) __declspec(novtable) IRadialInputSink : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_InputSink(UINT64 *Value) = 0;
    };

    /* Factory of RadialControllerMenu that twinapi.appcore answers */
    struct __declspec(uuid("fb518206-2fd1-47a1-8365-6703a543a391")) __declspec(novtable) IRadialMenuFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateForController(UINT64 InputSink, HWND Window, IRadialControllerMenu **Menu) = 0;
    };

    struct __declspec(uuid("faded0b7-b84c-4894-87aa-8f25aa5f288b")) __declspec(novtable) IRadialControllerStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE IsSupported(boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE CreateForCurrentView(IRadialController **Result) = 0;
    };

    struct __declspec(uuid("1b0535c9-57ad-45c1-9d79-ad5c34360513")) __declspec(novtable) IRadialControllerInterop : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateForWindow(HWND Window, REFIID Iid, void **Object) = 0;
    };

    /* Windows.UI.Input.Core */
    struct __declspec(uuid("3d577ef6-4cee-11e6-b535-001bdc06ab3b")) __declspec(novtable) IRadialControllerIndependentInputSource : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Controller(IRadialController **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Dispatcher(wuc::ICoreDispatcher **Value) = 0;
    };

    struct __declspec(uuid("7073aad8-35f3-4eeb-8751-be4d0a66faf4")) __declspec(novtable) IRadialControllerIndependentInputSource2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_DispatcherQueue(ws::IDispatcherQueue **Value) = 0;
    };

    /* Windows.ApplicationModel.Core.ICoreApplicationView, as far as it is used here */
    struct __declspec(uuid("638bb2db-451d-4661-b099-414f34ffb9f1")) __declspec(novtable) ICoreApplicationView : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_CoreWindow(wuc::ICoreWindow **Value) = 0;
    };

    struct __declspec(uuid("3d577ef5-4cee-11e6-b535-001bdc06ab3b")) __declspec(novtable) IRadialControllerIndependentInputSourceStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateForView(ICoreApplicationView *View, IRadialControllerIndependentInputSource **Result) = 0;
    };

    struct __declspec(uuid("3d577eff-4cee-11e6-b535-001bdc06ab3b")) __declspec(novtable) IRadialControllerIndependentInputSourceInterop : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateForWindow(HWND Window, REFIID Iid, void **Object) = 0;
    };

    /* Device manager runtime class the controller activates, and what IsSupported asks for */
    inline constexpr WCHAR DeviceManagerClass[] = L"Windows.UI.Internal.Input.InteractiveObjectDeviceManager";
}
