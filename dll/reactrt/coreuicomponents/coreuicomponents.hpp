/*
 * PROJECT:     ReactOS Core UI Components
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations of CoreUIComponents.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include <winuser.h>
#include <objbase.h>
#include <roapi.h>
#include <roerrorapi.h>
#include <winstring.h>

#include <windows.foundation.h>
#include <windows.ui.core.h>
#include <windows.applicationmodel.activation.h>
#include <corewindow.h>

#include <map>
#include <mutex>

#include <rt/foundation.hpp>
#include <rt/object.hpp>
#include <rt/module.hpp>
#include <rt/event.hpp>

namespace wf = ABI::Windows::Foundation;
namespace wuc = ABI::Windows::UI::Core;

/* Windows.UI.Core.Preview as the ABI lays it out */
namespace ABI::Windows::UI::Core::Preview
{
    class SystemNavigationCloseRequestedPreviewEventArgs;

    struct __declspec(uuid("83d00de1-cbe5-4f31-8414-361da046518f")) __declspec(novtable) ISystemNavigationCloseRequestedPreviewEventArgs
        : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Handled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Handled(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetDeferral(wf::IDeferral **Deferral) = 0;
    };
}

namespace ABI::Windows::Foundation
{
    template <>
    struct __declspec(uuid("01bca043-4d09-59e4-b1b3-a2ce24629e41")) __declspec(novtable)
        IEventHandler<ABI::Windows::UI::Core::Preview::SystemNavigationCloseRequestedPreviewEventArgs *>
        : IEventHandler_impl<Internal::AggregateType<ABI::Windows::UI::Core::Preview::SystemNavigationCloseRequestedPreviewEventArgs *,
                                                     ABI::Windows::UI::Core::Preview::ISystemNavigationCloseRequestedPreviewEventArgs *>>
    {
    };
}

namespace ABI::Windows::UI::Core::Preview
{
    using CloseRequestedHandler = wf::IEventHandler<SystemNavigationCloseRequestedPreviewEventArgs *>;

    struct __declspec(uuid("ec5f0488-6425-4777-a536-cb5634427f0d")) __declspec(novtable) ISystemNavigationManagerPreview : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE add_CloseRequested(CloseRequestedHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_CloseRequested(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("0e971360-df74-4bce-84cb-bd1181ac0a71")) __declspec(novtable) ISystemNavigationManagerPreviewStatics
        : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetForCurrentView(ISystemNavigationManagerPreview **Preview) = 0;
    };

    /* Lets the preview statics keep one preview object per navigation manager */
    struct __declspec(uuid("49354130-7b2a-4ef4-bb11-3848948abc36")) __declspec(novtable) ISystemNavigationManagerPreviewPrivate
        : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_SystemNavigationManagerPreview(ISystemNavigationManagerPreview **Preview) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_SystemNavigationManagerPreview(ISystemNavigationManagerPreview *Preview) = 0;
    };
}

namespace wucp = ABI::Windows::UI::Core::Preview;

/* Windows.UI.ViewManagement status bar and system tray, reachable only on phone and core device families */
namespace ABI::Windows::UI::ViewManagement
{
    struct __declspec(uuid("0ffcc5bf-98d0-4864-b1e8-b3f4020be8b4")) __declspec(novtable) IStatusBar : IInspectable
    {
    };

    struct __declspec(uuid("8b463fdf-422f-4561-8806-fb1289cadfb7")) __declspec(novtable) IStatusBarStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetForCurrentView(IStatusBar **StatusBar) = 0;
    };

    struct __declspec(uuid("810dcc4d-9aeb-4617-ba2b-0dd70be57e95")) __declspec(novtable) ISystemTray : IInspectable
    {
    };

    struct __declspec(uuid("397a0d01-4e4d-41c9-844d-9405aa571d1e")) __declspec(novtable) ISystemTrayStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetForCurrentView(ISystemTray **SystemTray) = 0;
    };
}

namespace wuv = ABI::Windows::UI::ViewManagement;

/* TypedEventHandler<Object, Object>, the delegate shape window adapters raise their events with */
struct __declspec(uuid("c50898f6-c536-5f47-8583-8b2c2438a13b")) __declspec(novtable) ICuiObjectEventHandler : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Invoke(IInspectable *Sender, IInspectable *Args) = 0;
};

/* Window side of system navigation, handed out by ICoreWindowAdapterInterop */
struct __declspec(uuid("279c50aa-416e-4d54-babe-b1e657c583e9")) __declspec(novtable) ICuiNavigationAdapter : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE get_AppViewBackButtonVisibility(wuc::AppViewBackButtonVisibility *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_AppViewBackButtonVisibility(wuc::AppViewBackButtonVisibility Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE Reserved5(boolean Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_CanHandleCloseRequested(boolean Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE OnNavigateBackRequest(boolean *Handled) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_BackRequested(ICuiObjectEventHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_BackRequested(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_CloseRequested(ICuiObjectEventHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_CloseRequested(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_FirstChanceBackRequested(ICuiObjectEventHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_FirstChanceBackRequested(EventRegistrationToken Token) = 0;
};

/* Arguments of the adapter's BackRequested */
struct __declspec(uuid("eb383f2d-324c-45de-8817-4c218245bd86")) __declspec(novtable) ICuiAdapterBackArgs : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_Handled(boolean *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_Handled(boolean Value) = 0;
};

/* Arguments of the adapter's CloseRequested */
struct __declspec(uuid("c191e857-18ee-4620-869c-9c64a71a7a88")) __declspec(novtable) ICuiAdapterCloseArgs : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_Handled(boolean *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_Handled(boolean Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeferral(wf::IDeferral **Deferral) = 0;
};

/* Phone CoreWindow surface the system tray needs; only its IID is used here */
struct __declspec(uuid("0764019b-52c1-41f9-b6f2-9cc205973692")) __declspec(novtable) ICuiPhoneCoreWindow : IInspectable
{
};

/* The calling thread's CoreWindow and its window handle */
HRESULT
CuiGetThreadCoreWindow(
    _Outptr_ wuc::ICoreWindow **Window,
    _Out_ HWND *WindowHandle);

/* Factories, one per activatable class */
HRESULT CuiCreateCoreNavigationClientFactory(IActivationFactory **Factory) noexcept;
HRESULT CuiCreateHardwareButtonsFactory(IActivationFactory **Factory) noexcept;
HRESULT CuiCreateImmersiveNavigationClientFactory(IActivationFactory **Factory) noexcept;
HRESULT CuiCreateNavigationFactory(IActivationFactory **Factory) noexcept;
HRESULT CuiCreateNavigationPreviewFactory(IActivationFactory **Factory) noexcept;
HRESULT CuiCreateStatusBarFactory(IActivationFactory **Factory) noexcept;
HRESULT CuiCreateSystemTrayFactory(IActivationFactory **Factory) noexcept;

/* CLSID_UAPSplashScreenEvents, which twinapi.appcore creates for every UAP activation */
extern const CLSID CLSID_CuiUapSplashScreenEvents;
HRESULT CuiGetSplashScreenClassObject(_In_ REFIID Iid, _Outptr_ void **Object) noexcept;

/* CoreMessaging session, and this module's CoreUI client factory export */
extern "C" HRESULT WINAPI CoreUICreate(_Outptr_ IUnknown **Session);
extern "C" HRESULT WINAPI CoreUIClientCreate(_Outptr_ void **Client);
extern "C" HRESULT WINAPI CoreUIFactoryCreate(_Outptr_ void **Factory);
