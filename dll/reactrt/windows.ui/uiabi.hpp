/*
 * PROJECT:     ReactOS Windows.UI
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Runtime interfaces the shared headers do not declare, laid out as the ABI does
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

namespace cwabi
{
    /* Windows.UI.Color */
    typedef struct _CW_COLOR
    {
        BYTE A;
        BYTE R;
        BYTE G;
        BYTE B;
    } CW_COLOR;

    /* Windows.Devices.Input.MouseDelta */
    typedef struct _CW_MOUSE_DELTA
    {
        INT32 X;
        INT32 Y;
    } CW_MOUSE_DELTA;

    /* Windows.Foundation.TypedEventHandler<Sender, Args>, one instance per IID */
    template <class Sender, class Args>
    struct __declspec(novtable) TypedHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(Sender *Source, Args *Arguments) = 0;
    };

    /* Windows.UI.ViewManagement */
    struct __declspec(uuid("85361600-1c63-4627-bcb1-3a89e0bc9c55")) __declspec(novtable) IUISettings : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_HandPreference(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CursorSize(wf::Size *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ScrollBarSize(wf::Size *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ScrollBarArrowSize(wf::Size *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ScrollBarThumbBoxSize(wf::Size *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MessageDuration(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_AnimationsEnabled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CaretBrowsingEnabled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CaretBlinkRate(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CaretWidth(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_DoubleClickTime(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MouseHoverTime(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE UIElementColor(INT32 Element, CW_COLOR *Value) = 0;
    };

    struct __declspec(uuid("2dbdba9d-20da-519d-9078-09f835bc5bc7")) __declspec(novtable) IUISettingsHandler
        : TypedHandler<IUISettings, IInspectable>
    {
    };

    struct __declspec(uuid("bad82401-2721-44f9-bb91-2bb228be442f")) __declspec(novtable) IUISettings2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_TextScaleFactor(DOUBLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_TextScaleFactorChanged(IUISettingsHandler *Handler, EventRegistrationToken *Cookie) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_TextScaleFactorChanged(EventRegistrationToken Cookie) = 0;
    };

    struct __declspec(uuid("03021be4-5254-4781-8194-5168f7d06d7b")) __declspec(novtable) IUISettings3 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetColorValue(INT32 Type, CW_COLOR *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ColorValuesChanged(IUISettingsHandler *Handler, EventRegistrationToken *Cookie) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ColorValuesChanged(EventRegistrationToken Cookie) = 0;
    };

    struct __declspec(uuid("52bb3002-919b-4d6b-9b78-8dd66ff4b93b")) __declspec(novtable) IUISettings4 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_AdvancedEffectsEnabled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_AdvancedEffectsEnabledChanged(IUISettingsHandler *Handler, EventRegistrationToken *Cookie) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_AdvancedEffectsEnabledChanged(EventRegistrationToken Cookie) = 0;
    };

    struct __declspec(uuid("87afd4b2-9146-5f02-8f6b-06d454174c0f")) __declspec(novtable) IUISettingsAutoHideScrollBarsChangedEventArgs : IInspectable
    {
    };

    struct __declspec(uuid("0c7b4b3d-2ea1-533e-894d-415bc5243c29")) __declspec(novtable) IUISettingsAnimationsEnabledChangedEventArgs : IInspectable
    {
    };

    struct __declspec(uuid("338aad52-4a5d-5b59-8002-d930f608fd6e")) __declspec(novtable) IUISettingsMessageDurationChangedEventArgs : IInspectable
    {
    };

    struct __declspec(uuid("808aef30-2660-51b0-9c11-f75dd42006b4")) __declspec(novtable) IAutoHideScrollBarsHandler
        : TypedHandler<IUISettings, IUISettingsAutoHideScrollBarsChangedEventArgs>
    {
    };

    struct __declspec(uuid("deff0f90-59e1-5859-a245-3d275081c2ad")) __declspec(novtable) IAnimationsEnabledHandler
        : TypedHandler<IUISettings, IUISettingsAnimationsEnabledChangedEventArgs>
    {
    };

    struct __declspec(uuid("ec807b08-1ac6-5b37-9af7-1aaf1c93577e")) __declspec(novtable) IMessageDurationHandler
        : TypedHandler<IUISettings, IUISettingsMessageDurationChangedEventArgs>
    {
    };

    struct __declspec(uuid("5349d588-0cb5-5f05-bd34-706b3231f0bd")) __declspec(novtable) IUISettings5 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_AutoHideScrollBars(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_AutoHideScrollBarsChanged(IAutoHideScrollBarsHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_AutoHideScrollBarsChanged(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("aef19bd7-fe31-5a04-ada4-469aaec6dfa9")) __declspec(novtable) IUISettings6 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE add_AnimationsEnabledChanged(IAnimationsEnabledHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_AnimationsEnabledChanged(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_MessageDurationChanged(IMessageDurationHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_MessageDurationChanged(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("fe0e8147-c4c0-4562-b962-1327b52ad5b9")) __declspec(novtable) IAccessibilitySettings;

    struct __declspec(uuid("f5917e6f-5abf-5e65-b5b4-1b9c8d94e788")) __declspec(novtable) IAccessibilitySettingsHandler
        : TypedHandler<IAccessibilitySettings, IInspectable>
    {
    };

    struct __declspec(uuid("fe0e8147-c4c0-4562-b962-1327b52ad5b9")) __declspec(novtable) IAccessibilitySettings : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_HighContrast(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HighContrastScheme(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_HighContrastChanged(IAccessibilitySettingsHandler *Handler, EventRegistrationToken *Cookie) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_HighContrastChanged(EventRegistrationToken Cookie) = 0;
    };

    struct __declspec(uuid("1d0ddc23-23f3-4b2d-84fe-74bf37b48b66")) __declspec(novtable) IApplicationViewScaling : IInspectable
    {
    };

    struct __declspec(uuid("b08fecf0-b946-45c8-a5e3-71f5aa78f861")) __declspec(novtable) IApplicationViewScalingStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_DisableLayoutScaling(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE TrySetDisableLayoutScaling(boolean Disable, boolean *Success) = 0;
    };

    /* Windows.Devices.Input */
    struct __declspec(uuid("3a3f9b56-6798-4bbc-833e-0f34b17c65ff")) __declspec(novtable) IKeyboardCapabilities : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_KeyboardPresent(INT32 *Value) = 0;
    };

    struct __declspec(uuid("bca5e023-7dd9-4b6b-9a92-55d43cb38f73")) __declspec(novtable) IMouseCapabilities : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_MousePresent(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_VerticalWheelPresent(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HorizontalWheelPresent(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SwapButtons(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_NumberOfButtons(UINT32 *Value) = 0;
    };

    struct __declspec(uuid("20dd55f9-13f1-46c8-9285-2c05fa3eda6f")) __declspec(novtable) ITouchCapabilities : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_TouchPresent(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Contacts(UINT32 *Value) = 0;
    };

    struct __declspec(uuid("f625aa5d-2354-4cc7-9230-96941c969fde")) __declspec(novtable) IMouseEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_MouseDelta(CW_MOUSE_DELTA *Value) = 0;
    };

    struct __declspec(uuid("88edf458-f2c8-49f4-be1f-c256b388bc11")) __declspec(novtable) IMouseDevice;

    struct __declspec(uuid("5d72e594-28e4-5895-a34b-ea910f70fdbb")) __declspec(novtable) IMouseMovedHandler
        : TypedHandler<IMouseDevice, IMouseEventArgs>
    {
    };

    struct __declspec(uuid("88edf458-f2c8-49f4-be1f-c256b388bc11")) __declspec(novtable) IMouseDevice : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE add_MouseMoved(IMouseMovedHandler *Handler, EventRegistrationToken *Cookie) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_MouseMoved(EventRegistrationToken Cookie) = 0;
    };

    struct __declspec(uuid("484a9045-6d70-49db-8e68-46ffbd17d38d")) __declspec(novtable) IMouseDeviceStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetForCurrentView(IMouseDevice **Device) = 0;
    };

    /* Windows.UI.Input */
    struct __declspec(uuid("4d1e6461-84f7-499d-bd91-2a36e2b7aaa2")) __declspec(novtable) IPointerVisualizationSettings : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE put_IsContactFeedbackEnabled(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsContactFeedbackEnabled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsBarrelButtonFeedbackEnabled(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsBarrelButtonFeedbackEnabled(boolean *Value) = 0;
    };

    struct __declspec(uuid("68870edb-165b-4214-b4f3-584eca8c8a69")) __declspec(novtable) IPointerVisualizationSettingsStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetForCurrentView(IPointerVisualizationSettings **Settings) = 0;
    };

    struct __declspec(uuid("003185a3-a5e7-4859-9c0b-89340204806c")) __declspec(novtable) IPointerPointPhysicalPosition : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_IsPhysicalPositionSupported(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_PhysicalPosition(wf::Point *Value) = 0;
    };

    /* Windows.UI.Input gestures */
    typedef struct _CW_CROSS_SLIDE_THRESHOLDS
    {
        FLOAT SelectionStart;
        FLOAT SpeedBumpStart;
        FLOAT SpeedBumpEnd;
        FLOAT RearrangeStart;
    } CW_CROSS_SLIDE_THRESHOLDS;

    typedef struct _CW_MANIPULATION_DELTA
    {
        wf::Point Translation;
        FLOAT Scale;
        FLOAT Rotation;
        FLOAT Expansion;
    } CW_MANIPULATION_DELTA;

    typedef struct _CW_MANIPULATION_VELOCITIES
    {
        wf::Point Linear;
        FLOAT Angular;
        FLOAT Expansion;
    } CW_MANIPULATION_VELOCITIES;

    struct __declspec(uuid("cfa126e4-253a-4c3c-953b-395c37aed309")) __declspec(novtable) ITappedEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_PointerDeviceType(wdi::PointerDeviceType *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Position(wf::Point *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_TapCount(UINT32 *Value) = 0;
    };

    struct __declspec(uuid("294388f2-177e-51d5-be56-ee0866fa968c")) __declspec(novtable) ITappedEventArgs2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ContactCount(UINT32 *Value) = 0;
    };

    struct __declspec(uuid("4cbf40bd-af7a-4a36-9476-b1dce141709a")) __declspec(novtable) IRightTappedEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_PointerDeviceType(wdi::PointerDeviceType *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Position(wf::Point *Value) = 0;
    };

    struct __declspec(uuid("61c7b7bb-9f57-5857-a33c-c58c3dfa959e")) __declspec(novtable) IRightTappedEventArgs2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ContactCount(UINT32 *Value) = 0;
    };

    struct __declspec(uuid("2bf755c5-e799-41b4-bb40-242f40959b71")) __declspec(novtable) IHoldingEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_PointerDeviceType(wdi::PointerDeviceType *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Position(wf::Point *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HoldingState(INT32 *Value) = 0;
    };

    struct __declspec(uuid("141da9ea-4c79-5674-afea-493fdeb91f19")) __declspec(novtable) IHoldingEventArgs2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ContactCount(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CurrentContactCount(UINT32 *Value) = 0;
    };

    struct __declspec(uuid("1c905384-083c-4bd3-b559-179cddeb33ec")) __declspec(novtable) IDraggingEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_PointerDeviceType(wdi::PointerDeviceType *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Position(wf::Point *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_DraggingState(INT32 *Value) = 0;
    };

    struct __declspec(uuid("71efdbf9-382a-55ca-b4b9-008123c1bf1a")) __declspec(novtable) IDraggingEventArgs2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ContactCount(UINT32 *Value) = 0;
    };

    struct __declspec(uuid("e9374738-6f88-41d9-8720-78e08e398349")) __declspec(novtable) ICrossSlidingEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_PointerDeviceType(wdi::PointerDeviceType *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Position(wf::Point *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CrossSlidingState(INT32 *Value) = 0;
    };

    struct __declspec(uuid("eefb7d48-c070-59f3-8dab-bcaf621d8687")) __declspec(novtable) ICrossSlidingEventArgs2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ContactCount(UINT32 *Value) = 0;
    };

    struct __declspec(uuid("ddec873e-cfce-4932-8c1d-3c3d011a34c0")) __declspec(novtable) IManipulationStartedEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_PointerDeviceType(wdi::PointerDeviceType *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Position(wf::Point *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Cumulative(CW_MANIPULATION_DELTA *Value) = 0;
    };

    struct __declspec(uuid("2da3db4e-e583-5055-afaa-16fd986531a6")) __declspec(novtable) IManipulationStartedEventArgs2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ContactCount(UINT32 *Value) = 0;
    };

    struct __declspec(uuid("cb354ce5-abb8-4f9f-b3ce-8181aa61ad82")) __declspec(novtable) IManipulationUpdatedEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_PointerDeviceType(wdi::PointerDeviceType *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Position(wf::Point *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Delta(CW_MANIPULATION_DELTA *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Cumulative(CW_MANIPULATION_DELTA *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Velocities(CW_MANIPULATION_VELOCITIES *Value) = 0;
    };

    struct __declspec(uuid("f3dfb96a-3306-5903-a1c5-ff9757a8689e")) __declspec(novtable) IManipulationUpdatedEventArgs2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ContactCount(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CurrentContactCount(UINT32 *Value) = 0;
    };

    struct __declspec(uuid("dd37a898-26bf-467a-9ce5-ccf3fb11371e")) __declspec(novtable) IManipulationInertiaStartingEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_PointerDeviceType(wdi::PointerDeviceType *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Position(wf::Point *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Delta(CW_MANIPULATION_DELTA *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Cumulative(CW_MANIPULATION_DELTA *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Velocities(CW_MANIPULATION_VELOCITIES *Value) = 0;
    };

    struct __declspec(uuid("c25409b8-f9fa-5a45-bd97-dcbbb2201860")) __declspec(novtable) IManipulationInertiaStartingEventArgs2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ContactCount(UINT32 *Value) = 0;
    };

    struct __declspec(uuid("b34ab22b-d19b-46ff-9f38-dec7754bb9e7")) __declspec(novtable) IManipulationCompletedEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_PointerDeviceType(wdi::PointerDeviceType *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Position(wf::Point *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Cumulative(CW_MANIPULATION_DELTA *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Velocities(CW_MANIPULATION_VELOCITIES *Value) = 0;
    };

    struct __declspec(uuid("f0c0dce7-30a9-5b96-886f-6560a85e4757")) __declspec(novtable) IManipulationCompletedEventArgs2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ContactCount(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CurrentContactCount(UINT32 *Value) = 0;
    };

    struct __declspec(uuid("ead0ca44-9ded-4037-8149-5e4cc2564468")) __declspec(novtable) IMouseWheelParameters : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_CharTranslation(wf::Point *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_CharTranslation(wf::Point Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_DeltaScale(FLOAT *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_DeltaScale(FLOAT Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_DeltaRotationAngle(FLOAT *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_DeltaRotationAngle(FLOAT Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_PageTranslation(wf::Point *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_PageTranslation(wf::Point Value) = 0;
    };

    struct __declspec(uuid("b47a37bf-3d6b-4f88-83e8-6dcb4012ffb0")) __declspec(novtable) IGestureRecognizer;

    struct __declspec(uuid("27f3ad57-8994-5712-8b83-a93ba17c03c2")) __declspec(novtable) ITappedHandler
        : TypedHandler<IGestureRecognizer, ITappedEventArgs>
    {
    };

    struct __declspec(uuid("8420d242-ba34-5b17-92f3-8f767f1d0de4")) __declspec(novtable) IRightTappedHandler
        : TypedHandler<IGestureRecognizer, IRightTappedEventArgs>
    {
    };

    struct __declspec(uuid("0027bdf5-6948-53f7-afbe-d4d8fe500feb")) __declspec(novtable) IHoldingHandler
        : TypedHandler<IGestureRecognizer, IHoldingEventArgs>
    {
    };

    struct __declspec(uuid("be7cca42-98dd-5d72-9e91-976113d7985e")) __declspec(novtable) IDraggingHandler
        : TypedHandler<IGestureRecognizer, IDraggingEventArgs>
    {
    };

    struct __declspec(uuid("110d75c8-ba5e-5462-8b2d-4a1582574b61")) __declspec(novtable) IManipulationStartedHandler
        : TypedHandler<IGestureRecognizer, IManipulationStartedEventArgs>
    {
    };

    struct __declspec(uuid("eb5216f5-020a-5e40-9c4b-48912c690e2d")) __declspec(novtable) IManipulationUpdatedHandler
        : TypedHandler<IGestureRecognizer, IManipulationUpdatedEventArgs>
    {
    };

    struct __declspec(uuid("350a72ab-34a5-5193-913d-3d4c5983842c")) __declspec(novtable) IManipulationInertiaStartingHandler
        : TypedHandler<IGestureRecognizer, IManipulationInertiaStartingEventArgs>
    {
    };

    struct __declspec(uuid("c24f5605-3059-52cc-bdf3-7098146d34d7")) __declspec(novtable) IManipulationCompletedHandler
        : TypedHandler<IGestureRecognizer, IManipulationCompletedEventArgs>
    {
    };

    struct __declspec(uuid("1fc1eb70-0c26-5cf0-9e50-843a34083613")) __declspec(novtable) ICrossSlidingHandler
        : TypedHandler<IGestureRecognizer, ICrossSlidingEventArgs>
    {
    };

    struct __declspec(uuid("b47a37bf-3d6b-4f88-83e8-6dcb4012ffb0")) __declspec(novtable) IGestureRecognizer : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_GestureSettings(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_GestureSettings(UINT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsInertial(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsActive(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ShowGestureFeedback(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ShowGestureFeedback(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_PivotCenter(wf::Point *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_PivotCenter(wf::Point Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_PivotRadius(FLOAT *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_PivotRadius(FLOAT Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_InertiaTranslationDeceleration(FLOAT *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_InertiaTranslationDeceleration(FLOAT Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_InertiaRotationDeceleration(FLOAT *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_InertiaRotationDeceleration(FLOAT Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_InertiaExpansionDeceleration(FLOAT *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_InertiaExpansionDeceleration(FLOAT Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_InertiaTranslationDisplacement(FLOAT *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_InertiaTranslationDisplacement(FLOAT Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_InertiaRotationAngle(FLOAT *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_InertiaRotationAngle(FLOAT Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_InertiaExpansion(FLOAT *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_InertiaExpansion(FLOAT Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ManipulationExact(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ManipulationExact(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CrossSlideThresholds(CW_CROSS_SLIDE_THRESHOLDS *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_CrossSlideThresholds(CW_CROSS_SLIDE_THRESHOLDS Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CrossSlideHorizontally(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_CrossSlideHorizontally(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CrossSlideExact(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_CrossSlideExact(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_AutoProcessInertia(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_AutoProcessInertia(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MouseWheelParameters(IMouseWheelParameters **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE CanBeDoubleTap(wui::IPointerPoint *Value, boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE ProcessDownEvent(wui::IPointerPoint *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE ProcessMoveEvents(wfc::IVector<wui::PointerPoint *> *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE ProcessUpEvent(wui::IPointerPoint *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE ProcessMouseWheelEvent(wui::IPointerPoint *Value, boolean IsShiftKeyDown, boolean IsControlKeyDown) = 0;
        virtual HRESULT STDMETHODCALLTYPE ProcessInertia() = 0;
        virtual HRESULT STDMETHODCALLTYPE CompleteGesture() = 0;
        virtual HRESULT STDMETHODCALLTYPE add_Tapped(ITappedHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_Tapped(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_RightTapped(IRightTappedHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_RightTapped(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_Holding(IHoldingHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_Holding(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_Dragging(IDraggingHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_Dragging(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ManipulationStarted(IManipulationStartedHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ManipulationStarted(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ManipulationUpdated(IManipulationUpdatedHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ManipulationUpdated(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ManipulationInertiaStarting(IManipulationInertiaStartingHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ManipulationInertiaStarting(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ManipulationCompleted(IManipulationCompletedHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ManipulationCompleted(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_CrossSliding(ICrossSlidingHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_CrossSliding(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("d646097f-6ef7-5746-8ba8-8ff2206e6f3b")) __declspec(novtable) IGestureRecognizer2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_TapMinContactCount(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_TapMinContactCount(UINT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_TapMaxContactCount(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_TapMaxContactCount(UINT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HoldMinContactCount(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_HoldMinContactCount(UINT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HoldMaxContactCount(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_HoldMaxContactCount(UINT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HoldRadius(FLOAT *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_HoldRadius(FLOAT Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HoldStartDelay(wf::TimeSpan *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_HoldStartDelay(wf::TimeSpan Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_TranslationMinContactCount(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_TranslationMinContactCount(UINT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_TranslationMaxContactCount(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_TranslationMaxContactCount(UINT32 Value) = 0;
    };

    /* Windows.UI.Core.CoreWindowResizeManager, the side a UI framework drives */
    struct __declspec(uuid("d1498437-3bac-4be5-96cb-f6ad1fa6c4f4")) __declspec(novtable) ISynchronizedResize : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE put_SynchronizedResize(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SynchronizedResize(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetResizeDCompSynchronizationObject(HANDLE *Object) = 0;
    };

    /* Windows.UI.Core.CoreCursor, cursors drawn from bitmaps */
    struct __declspec(uuid("271546ac-5cee-4f55-90e8-66fdf6128bed")) __declspec(novtable) ICoreCursorBitmapFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateBitmapCursor(UINT32 Width, UINT32 Height, UINT32 HotspotX, UINT32 HotspotY, UINT32 Arg5,
                                                             UINT32 Arg6, const BYTE *ColorBits, UINT32 ColorStride, UINT32 ColorSize,
                                                             const BYTE *MaskBits, UINT32 MaskStride, UINT32 MaskSize,
                                                             wuc::ICoreCursor **Cursor) = 0;
    };

    /* Windows.UI.Core.InternalCoordinateConversionStatics */
    typedef struct _CW_COORDINATE_CONVERSION_ID
    {
        UINT64 Value;
    } CW_COORDINATE_CONVERSION_ID;

    struct __declspec(uuid("83ffd163-3a6b-45f7-a6d6-ed7be6a268ca")) __declspec(novtable) ICoordinateConversionStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetCoordinateConversionIdForView(UINT32 ViewId, CW_COORDINATE_CONVERSION_ID *Id) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetCoordinateConversionIdForView(UINT32 ViewId, CW_COORDINATE_CONVERSION_ID Id) = 0;
        virtual HRESULT STDMETHODCALLTYPE ClearCoordinateConversionIdForView(UINT32 ViewId) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetVisualReferenceIdForView(UINT32 ViewId, UINT64 *Id) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetVisualReferenceIdForView(UINT32 ViewId, UINT64 Id) = 0;
        virtual HRESULT STDMETHODCALLTYPE ClearVisualReferenceIdForView(UINT32 ViewId) = 0;
    };

    /* Windows.UI.Core.InternalUICoreStatics */
    struct __declspec(uuid("36781f26-128e-48fa-becc-2bbbf5c6f14e")) __declspec(novtable) IUICoreDropStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE RegisterDropTarget(IInspectable *Target, UINT64 *Cookie) = 0;
        virtual HRESULT STDMETHODCALLTYPE UnregisterDropTarget(IInspectable *Target) = 0;
        virtual HRESULT STDMETHODCALLTYPE RegisterDragVisual(IInspectable *Visual) = 0;
    };

    /* Composition objects that own an input sink */
    struct __declspec(uuid("54461442-d01b-46a6-a6f8-fad13ed57f6a")) __declspec(novtable) IInputSinkOwner : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE GetInputSink(HANDLE *Sink) = 0;
    };

    struct __declspec(uuid("b8a2acd7-a0f0-40ee-8ee7-c82f59cc5cd4")) __declspec(novtable) IInputSinkWindow : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetWindow(HWND *Window) = 0;
    };

    /* Composition objects an input sink can be given to, from the fifth method on */
    struct __declspec(uuid("92179cc0-ae1f-48bc-a354-8f7a8800f2fb")) __declspec(novtable) IInputSinkTarget : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Reserved6() = 0;
        virtual HRESULT STDMETHODCALLTYPE Reserved7() = 0;
        virtual HRESULT STDMETHODCALLTYPE Reserved8() = 0;
        virtual HRESULT STDMETHODCALLTYPE Reserved9() = 0;
        virtual HRESULT STDMETHODCALLTYPE SetInputSink(HANDLE Sink) = 0;
    };

    struct __declspec(uuid("3b3e3dcf-f20f-4a83-9bf2-7684cde07861")) __declspec(novtable) IDragVisualTarget : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Reserved6() = 0;
        virtual HRESULT STDMETHODCALLTYPE Reserved7() = 0;
        virtual HRESULT STDMETHODCALLTYPE Reserved8() = 0;
        virtual HRESULT STDMETHODCALLTYPE Reserved9() = 0;
        virtual HRESULT STDMETHODCALLTYPE Reserved10() = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsDragVisual(boolean Value) = 0;
    };

    /* Windows.UI.Core.ComponentDisplayInformation */
    typedef struct _CW_MATRIX4X4
    {
        FLOAT M11, M12, M13, M14;
        FLOAT M21, M22, M23, M24;
        FLOAT M31, M32, M33, M34;
        FLOAT M41, M42, M43, M44;
    } CW_MATRIX4X4;

    typedef struct _CW_VECTOR2
    {
        FLOAT X;
        FLOAT Y;
    } CW_VECTOR2;

    /* What a component's display state is, as one block */
    typedef struct _CW_COMPONENT_DISPLAY
    {
        CW_MATRIX4X4 AggregateTransform;
        CW_VECTOR2 AggregateScaleFactor;
        CW_VECTOR2 DpiScaleFactor;
        FLOAT RotationAngle;
        wf::Rect Bounds;
    } CW_COMPONENT_DISPLAY;

    struct __declspec(uuid("6a4e98ca-1742-468f-8617-1cb0fe5556b9")) __declspec(novtable) IComponentDisplayInformation : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_AggregateTransform(CW_MATRIX4X4 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_AggregateScaleFactor(CW_VECTOR2 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Bounds(wf::Rect *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_DpiScaleFactor(CW_VECTOR2 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_RotationAngle(FLOAT *Value) = 0;
    };

    struct __declspec(uuid("2e8d0385-00f6-46cf-b3a3-58c6dd6ee9e2")) __declspec(novtable) IComponentDisplayChangedEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ComponentDisplayInformation(CW_COMPONENT_DISPLAY *Value) = 0;
    };

    struct __declspec(novtable) IComponentDisplayChangedHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(IInspectable *Source, IComponentDisplayChangedEventArgs *Arguments) = 0;
    };

    struct __declspec(uuid("b10a3b92-b633-4409-8e16-d287e605855f")) __declspec(novtable) IComponentDisplayUpdate : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE SetComponentDisplayInformation(CW_COMPONENT_DISPLAY Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ComponentDisplayInformationInternalChanged(IComponentDisplayChangedHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ComponentDisplayInformationInternalChanged(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("aa67cdd6-573d-4c26-a6f3-071078053537")) __declspec(novtable) IComponentDisplayInformationFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateComponentDisplayInformation(CW_MATRIX4X4 AggregateTransform, CW_VECTOR2 AggregateScaleFactor,
                                                                            CW_VECTOR2 DpiScaleFactor, FLOAT RotationAngle, wf::Rect Bounds,
                                                                            IComponentDisplayInformation **Result) = 0;
    };

    /* Windows.UI.Input.KeyboardDeliveryInterceptor */
    struct __declspec(uuid("b4baf068-8f49-446c-8db5-8c0ffe85cc9e")) __declspec(novtable) IKeyboardDeliveryInterceptor;

    struct __declspec(uuid("2c1caf11-9d6f-5e0f-a9ea-4c7c734d73d6")) __declspec(novtable) IInterceptedKeyHandler
        : TypedHandler<IKeyboardDeliveryInterceptor, wuc::IKeyEventArgs>
    {
    };

    struct __declspec(uuid("b4baf068-8f49-446c-8db5-8c0ffe85cc9e")) __declspec(novtable) IKeyboardDeliveryInterceptor : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_IsInterceptionEnabledWhenInForeground(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsInterceptionEnabledWhenInForeground(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_KeyDown(IInterceptedKeyHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_KeyDown(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_KeyUp(IInterceptedKeyHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_KeyUp(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("f9f63ba2-ceba-4755-8a7e-14c0ffecd239")) __declspec(novtable) IKeyboardDeliveryInterceptorStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetForCurrentView(IKeyboardDeliveryInterceptor **Result) = 0;
    };

    /* Takes keys a window service delivers before the window sees them */
    struct __declspec(uuid("94b9c18a-727b-419e-ba04-9cc0ffe8642f")) __declspec(novtable) IRawInputEventHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE OnRawKeyboardInput(const wuc::CorePhysicalKeyStatus &Status, ws::VirtualKey Key) = 0;
    };
}
