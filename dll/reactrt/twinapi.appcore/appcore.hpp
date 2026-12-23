/*
 * PROJECT:     ReactOS Application Model Core
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations of twinapi.appcore.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <winerror.h>
#include <objbase.h>
#include <servprov.h>
#include <ocidl.h>
#include <roapi.h>
#include <winstring.h>
/* roerrorapi.h has no C++ guard of its own */
extern "C" {
#include <roerrorapi.h>
}

#include <windows.foundation.h>
#include <windows.foundation.collections.h>
#include <windows.system.h>
#include <windows.ui.core.h>
#include <windows.ui.core.corewindowfactory.h>
#include <windows.applicationmodel.h>
#include <windows.applicationmodel.activation.h>
#include <windows.applicationmodel.core.h>
#include <corewindow.h>
#include <activationinterfaces.h>

#include <algorithm>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <vector>

#include <rt/foundation.hpp>
#include <rt/object.hpp>
#include <rt/module.hpp>
#include <rt/event.hpp>
#include <rt/async.hpp>
#include <rt/collections.hpp>
#include <rt/global.hpp>

namespace wf = ABI::Windows::Foundation;
namespace wfc = ABI::Windows::Foundation::Collections;
namespace wam = ABI::Windows::ApplicationModel;
namespace waa = ABI::Windows::ApplicationModel::Activation;
namespace wac = ABI::Windows::ApplicationModel::Core;
namespace wuc = ABI::Windows::UI::Core;
namespace ws = ABI::Windows::System;

/*
 * Cross-process and private interfaces of the activation path. The names are ours; the IIDs, method
 * order and parameters are Windows'. Slots nobody calls are kept as placeholders.
 */

/*
 * IAppLaunchTarget, IServiceBrokerLocator, IViewResultBroker and ViewActivationResult come from
 * activationinterfaces.idl. ViewActivationResult fields the application reads: Value1 is the id of
 * the view shown, Value2 flags, Value4 holographic and Value5 the multiview policy.
 */
enum : INT32
{
    VarFlagLegacySplash = 0x8,
    VarFlagMultiview = 0x40
};

/* Splash screen source a broker window factory offers */
struct __declspec(uuid("601d51e3-801e-49c9-bbfa-fe29a662aead")) __declspec(novtable) IWindowFactorySplash : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Reserved3() = 0;
    virtual HRESULT STDMETHODCALLTYPE Reserved4() = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateSplashScreen(UINT32 Flags, IInspectable **Splash) = 0;
};

/* What CreateSplashScreen returns; it hands out the public splash screen object */
struct __declspec(uuid("0e0da070-2224-4934-8090-041f7ff223eb")) __declspec(novtable) ISplashScreenSource : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE Reserved6() = 0;
    virtual HRESULT STDMETHODCALLTYPE Reserved7() = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateSplashScreenEvents(REFIID Iid, void **Object) = 0;
};

/* Lets the activating thread know the view thread handled an activation */
struct __declspec(uuid("fefdc269-a317-4e33-9f50-c285c9c29725")) __declspec(novtable) IActivationDone : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE ActivationHandled() = 0;
};

/*
 * CoreApplication's cloaked statics for the system's own callers. C++/WinRT reaches the same
 * table as IStaticLifetime and uses its second entry as the process wide static object store.
 */
struct __declspec(uuid("17b0e613-942a-422d-904c-f90dc71a7dae")) __declspec(novtable) ICoreApplicationInternalStatics : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_Context(_Outptr_ wfc::IPropertySet **Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_PrivateProperties(_Outptr_ wfc::IPropertySet **Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetWindowFromThreadId(_In_ UINT32 ThreadId, _Outptr_ wuc::ICoreWindow **Window) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetViewFromThreadId(_In_ UINT32 ThreadId, _Outptr_ IInspectable **View) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetAppDisplayName(_Out_ HSTRING *Name) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_FinalUnhandledErrorDetected(_In_ wf::IEventHandler<wac::UnhandledErrorDetectedEventArgs *> *Handler, _Out_ EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_FinalUnhandledErrorDetected(_In_ EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDispatcherFromHwnd(_In_ UINT32 Window, _Outptr_ wuc::ICoreDispatcher **Dispatcher) = 0;
    virtual HRESULT STDMETHODCALLTYPE IsMainWindowCreated(_Out_ boolean *Created) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetComponentSiteFromSiteId(_In_ GUID SiteId, _Outptr_ IInspectable **Site) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCurrentView(_In_ UINT32 Options, _Outptr_ wac::ICoreApplicationView **View) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetHwndFromViewOnASTA(_In_ wac::ICoreApplicationView *View, _Out_ UINT32 *Window) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetComponentSiteByViewInstanceId(_In_ UINT32 InstanceId, _Outptr_ IInspectable **Site) = 0;
};

/* CoreApplication's cloaked statics for hosts that bring their own window, such as XAML islands */
struct __declspec(uuid("6090202d-2843-4ba5-9b0d-fc88eecd9ce5")) __declspec(novtable) ICoreApplicationWindowHost : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE InitializeForAttach() = 0;
    virtual HRESULT STDMETHODCALLTYPE WaitForActivate(_Outptr_ wuc::ICoreWindow **Window) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateNonImmersiveView(_Outptr_ wac::ICoreApplicationView **View) = 0;
};

/* What combase asks the class named by WindowsRuntime\ErrorForwarder for, to report unhandled errors */
struct __declspec(uuid("9fca4c0c-9663-4653-9b32-0cdc24f89e88")) __declspec(novtable) IAcErrorForwarder : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE ForwardLocalError(_In_ IRestrictedErrorInfo *Info) = 0;
    virtual HRESULT STDMETHODCALLTYPE ForwardRemoteError(_In_ DWORD ProcessId, _In_ IRestrictedErrorInfo *Info) = 0;
};

/* Cloaked on every CoreApplicationView; the host of a non immersive view closes it through this */
struct __declspec(uuid("e79c09e7-c14f-424d-9101-ba985d96ccb8")) __declspec(novtable) IViewWindowHostClose : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE CloseNonImmersiveView() = 0;
};

/* Cloaked interfaces of the activated event args classes */
struct __declspec(uuid("99fc44e3-ce9a-4284-bf04-76331d1b1788")) __declspec(novtable) IActivatedArgsInitializer : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE Initialize(UINT64 UserContext, HSTRING ContractId, INT32 PreviousExecutionState, boolean Prelaunch,
                                                 boolean IsForeground, UINT64 ActivationId, GUID *ActivityId) = 0;
    virtual HRESULT STDMETHODCALLTYPE InitializeViewDependent(INT32 PreviousExecutionState, INT32 CurrentlyShownViewId, IInspectable *SplashScreen,
                                                              boolean IsHolographic) = 0;
};

struct __declspec(uuid("eb97821f-f2b3-4129-a736-1cbadda865e8")) __declspec(novtable) IActivatedArgsInternal : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_UserContext(UINT64 *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_UserContext(UINT64 Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsHolographic(boolean *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsForegroundActivation(boolean *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ActivationValueSetReference(IInspectable **Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_ActivationValueSetReference(IInspectable *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ActivationManagerId(UINT64 *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ActivationManagerActivityId(GUID *Value) = 0;
};

struct MultiviewProperties
{
    UINT64 ActivationId;
    boolean PolicyEnabled;
};

struct __declspec(uuid("7ca84d06-f54c-4ba8-bd6f-9abaf9380d51")) __declspec(novtable) IActivatedArgsMultiview : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_ActivationViewSwitcher(IInspectable **Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_ActivationViewSwitcher(IInspectable *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Properties(MultiviewProperties *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_Properties(const MultiviewProperties *Value) = 0;
};

/* By-value marshaling: the object writes itself to a PropertySet, its class factory rebuilds it */
struct __declspec(uuid("2132b005-c604-4354-85bd-8f2e24181b0c")) __declspec(novtable) IPropertySetMarshal : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE MarshalObjectToPropertySet(wfc::IPropertySet *Set) = 0;
};

struct __declspec(uuid("ecabe149-4833-452b-8112-3eeec6d20cb0")) __declspec(novtable) IPropertySetUnmarshal : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE UnmarshalObjectFromPropertySet(wfc::IPropertySet *Set, IInspectable **Object) = 0;
};

/* Windows.UI.Core.CoreDispatcher statics that create the dispatcher of a thread before it has a window */
struct __declspec(uuid("4b4d0861-d718-4f7c-bec7-735c065f7c73")) __declspec(novtable) IThreadDispatcherStatics : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE Reserved6() = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateForCurrentThread(wuc::ICoreDispatcher **Dispatcher) = 0;
};

/* Statics of the user manager class that map an activation user context to a Windows.System.User */
struct __declspec(uuid("100eb64b-b24c-4c38-8964-720d926d05a4")) __declspec(novtable) IUserContextStatics : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE Reserved6() = 0;
    virtual HRESULT STDMETHODCALLTYPE Reserved7() = 0;
    virtual HRESULT STDMETHODCALLTYPE Reserved8() = 0;
    virtual HRESULT STDMETHODCALLTYPE Reserved9() = 0;
    virtual HRESULT STDMETHODCALLTYPE Reserved10() = 0;
    virtual HRESULT STDMETHODCALLTYPE Reserved11() = 0;
    virtual HRESULT STDMETHODCALLTYPE Reserved12() = 0;
    virtual HRESULT STDMETHODCALLTYPE Reserved13() = 0;
    virtual HRESULT STDMETHODCALLTYPE Reserved14() = 0;
    virtual HRESULT STDMETHODCALLTYPE Reserved15() = 0;
    virtual HRESULT STDMETHODCALLTYPE Reserved16() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetContextFromUser(ws::IUser *User, UINT64 *Context) = 0;
    virtual HRESULT STDMETHODCALLTYPE Reserved18() = 0;
    virtual HRESULT STDMETHODCALLTYPE Reserved19() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetUserFromContext(UINT64 Context, ws::IUser **User) = 0;
};

/* combase's view of an activatable class registration; only the attribute map is read */
struct __declspec(uuid("9bbcae23-3dd6-49c3-b63c-1c587e7a6a67")) __declspec(novtable) IClassRegistration : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_ActivatableClassId(HSTRING *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ActivationType(INT32 *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_RegistrationScope(INT32 *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_RegisteredTrustLevel(TrustLevel *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Attributes(wfc::IMapView<HSTRING, IInspectable *> **Value) = 0;
};

/* Turns prelaunch on or off for an application */
struct __declspec(uuid("c8577823-74ee-4c35-839a-aacfb7d440d1")) __declspec(novtable) IPrelaunchSettings : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE SetPrelaunchEnabled(boolean Enabled, HSTRING AppUserModelId) = 0;
};

/* An agile delegate called on every Invoke, unlike the one-shot rt::Delegate */
template <class Interface, class Function, class Member = decltype(&Interface::Invoke)>
class AcHandler;

template <class Interface, class Function, class Owner, class... Args>
class AcHandler<Interface, Function, HRESULT (STDMETHODCALLTYPE Owner::*)(Args...)> final : public Interface
{
public:
    explicit AcHandler(
        Function Callable) : m_Callable(std::move(Callable))
    {
        rt::ObjectCount.fetch_add(1);
    }

    ~AcHandler()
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
        if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, __uuidof(Interface)) || IsEqualIID(Iid, IID_IAgileObject))
        {
            *Object = static_cast<Interface *>(this);
            AddRef();
            return S_OK;
        }
        *Object = nullptr;
        return E_NOINTERFACE;
    }

    STDMETHODIMP_(ULONG) AddRef() override { return ++m_References; }

    STDMETHODIMP_(ULONG)
    Release() override
    {
        const ULONG Remaining = --m_References;
        if (Remaining == 0)
            delete this;
        return Remaining;
    }

    STDMETHODIMP
    Invoke(
        Args... Arguments) override
    {
        return m_Callable(Arguments...);
    }

private:
    std::atomic<ULONG> m_References{ 1 };
    Function m_Callable;
};

template <class Interface, class Function>
rt::ComPtr<Interface>
AcMakeHandler(
    Function &&Callable) noexcept
{
    try
    {
        return rt::Adopt<Interface>(new (std::nothrow) AcHandler<Interface, std::decay_t<Function>>(std::forward<Function>(Callable)));
    }
    catch (...)
    {
        return nullptr;
    }
}

extern const CLSID CLSID_AcServiceBrokerLocator;
extern const GUID IID_AcTileActivatedInfo;
extern const GUID IID_AcActivationViewSwitcher;

/* Option bits of IAppLaunchTarget::Activate */
enum : UINT32
{
    AcOptionDesignMode = 0x1,
    AcOptionNoSplash = 0x4,
    AcOptionPrelaunch = 0x3000000
};

/* Lifecycle of a view, in the order a view moves through it */
enum class ViewState : LONG
{
    Created,
    Initialized,
    Ready,
    WindowSet,
    Loaded,
    Running,
    Closed
};

class ViewHost;

/* Factories, one per activatable class */
HRESULT AcCreateCoreApplicationFactory(IActivationFactory **Factory) noexcept;
HRESULT AcCreateLaunchArgsFactory(IActivationFactory **Factory) noexcept;
HRESULT AcCreateApplicationViewFactory(IActivationFactory **Factory) noexcept;
HRESULT AcCreateUIViewSettingsFactory(IActivationFactory **Factory) noexcept;
HRESULT AcCreateViewModePreferencesFactory(IActivationFactory **Factory) noexcept;
HRESULT AcCreateRadialMenuFactory(IActivationFactory **Factory) noexcept;
HRESULT AcCreateRadialMenuItemFactory(IActivationFactory **Factory) noexcept;
HRESULT AcCreateRadialConfigurationFactory(IActivationFactory **Factory) noexcept;
HRESULT AcCreateAnalyticsInfoFactory(IActivationFactory **Factory) noexcept;
HRESULT AcCreateEasClientDeviceInformationFactory(IActivationFactory **Factory) noexcept;
HRESULT AcCreateAdvertisingManagerFactory(IActivationFactory **Factory) noexcept;
HRESULT AcCreateMaterialFactory(_Outptr_ IActivationFactory **Factory) noexcept;
HRESULT AcCreateMaterialDefaults(_Outptr_ IActivationFactory **Factory) noexcept;

/* Ends the process the way a failed contract does on Windows */
[[noreturn]] void
AcFailFast(
    _In_ HRESULT Status) noexcept;

HRESULT
AcCreatePropertySet(
    _Outptr_ wfc::IPropertySet **Set) noexcept;

HRESULT
AcCreateDeferral(
    _In_ std::function<void()> Completed,
    _Outptr_ wf::IDeferral **Deferral) noexcept;

/* Boxed values for PropertySets */
HRESULT
AcBoxUInt32(
    _In_ UINT32 Value,
    _Outptr_ IInspectable **Box) noexcept;

HRESULT
AcBoxInt32(
    _In_ INT32 Value,
    _Outptr_ IInspectable **Box) noexcept;

HRESULT
AcBoxUInt64(
    _In_ UINT64 Value,
    _Outptr_ IInspectable **Box) noexcept;

HRESULT
AcBoxBoolean(
    _In_ boolean Value,
    _Outptr_ IInspectable **Box) noexcept;

HRESULT
AcBoxString(
    _In_opt_ HSTRING Value,
    _Outptr_ IInspectable **Box) noexcept;

HRESULT
AcBoxGuid(
    _In_ const GUID &Value,
    _Outptr_ IInspectable **Box) noexcept;

/* The application side of an activation, called by the launch target */
HRESULT
AcActivateApplication(
    _In_ waa::IActivatedEventArgs *Args,
    _In_opt_ HSTRING EntryPoint,
    _In_opt_ HSTRING ContractId,
    _In_opt_ HSTRING RuntimeType,
    _In_ UINT64 ActivationId,
    _In_ UINT64 Options) noexcept;

/* Callback RoRegisterActivationFactories gets for every class of the server */
HRESULT
WINAPI
AcGetServerFactory(
    _In_ HSTRING ClassId,
    _Outptr_ IActivationFactory **Factory);

/* A window factory that creates the CoreWindow in this process, for when there is no broker */
HRESULT
AcCreateLocalWindowFactory(
    _Outptr_ wuc::ICoreWindowFactory **Factory) noexcept;

/* A splash screen with no image, for activations the broker did not prepare */
HRESULT
AcCreateLocalSplashScreen(
    _Outptr_ waa::ISplashScreen **Splash) noexcept;

/* Views */
HRESULT
AcCreateView(
    _In_ bool Main,
    _In_opt_ wac::IFrameworkViewSource *Source,
    _In_opt_ HSTRING RuntimeType,
    _Out_ std::shared_ptr<ViewHost> &Host) noexcept;

/* Gives a view made by CreateNewView its window and lets its framework view run */
HRESULT
AcStartNewView(
    _In_ const std::shared_ptr<ViewHost> &Host) noexcept;

/* A view for the calling thread and the CoreWindow it already has; no framework view runs in it */
HRESULT
AcCreateNonImmersiveView(
    _Outptr_ wac::ICoreApplicationView **View) noexcept;

HRESULT
AcActivateView(
    _In_ const std::shared_ptr<ViewHost> &Host,
    _In_ waa::IActivatedEventArgs *Args,
    _In_ wuc::ICoreWindowFactory *Factory,
    _In_opt_ HSTRING EntryPoint,
    _In_opt_ HSTRING ContractId,
    _In_ UINT64 ActivationId) noexcept;

HRESULT
AcGetHostView(
    _In_ const std::shared_ptr<ViewHost> &Host,
    _Outptr_ wac::ICoreApplicationView **View) noexcept;

ViewState
AcHostState(
    _In_ const std::shared_ptr<ViewHost> &Host) noexcept;

DWORD
AcHostThreadId(
    _In_ const std::shared_ptr<ViewHost> &Host) noexcept;

HRESULT
AcGetHostWindow(
    _In_ const std::shared_ptr<ViewHost> &Host,
    _Outptr_result_maybenull_ wuc::ICoreWindow **Window) noexcept;

HRESULT
AcGetHostDispatcher(
    _In_ const std::shared_ptr<ViewHost> &Host,
    _Outptr_result_maybenull_ wuc::ICoreDispatcher **Dispatcher) noexcept;

HWND
AcHostWindowHandle(
    _In_ const std::shared_ptr<ViewHost> &Host) noexcept;

bool
AcHostOnCurrentThread(
    _In_ const std::shared_ptr<ViewHost> &Host) noexcept;

/* Closes the window of a view and waits for its thread to end */
void
AcCloseView(
    _In_ const std::shared_ptr<ViewHost> &Host) noexcept;

/* Application state the views report to */
void
AcAddView(
    _In_ const std::shared_ptr<ViewHost> &Host) noexcept;

void
AcRemoveView(
    _In_ const ViewHost *Host) noexcept;

void
AcMarkMainViewActivated(
    _In_ const std::shared_ptr<ViewHost> &Host) noexcept;

/* Server process references; the last one going lets the process end */
void
AcServerAddRef() noexcept;

void
AcServerRelease() noexcept;

/* Application wide events */
struct AcEvents
{
    rt::EventSource<wf::IEventHandler<wam::SuspendingEventArgs *>> Suspending;
    rt::EventSource<wf::IEventHandler<IInspectable *>> Resuming;
    rt::EventSource<wf::IEventHandler<IInspectable *>> Exiting;
    rt::EventSource<wf::IEventHandler<wam::EnteredBackgroundEventArgs *>> EnteredBackground;
    rt::EventSource<wf::IEventHandler<wam::LeavingBackgroundEventArgs *>> LeavingBackground;
    rt::EventSource<wf::IEventHandler<wac::UnhandledErrorDetectedEventArgs *>> UnhandledErrorDetected;
    rt::EventSource<wf::IEventHandler<wac::UnhandledErrorDetectedEventArgs *>> FinalUnhandledErrorDetected;
    rt::EventSource<wf::IEventHandler<waa::BackgroundActivatedEventArgs *>> BackgroundActivated;
};

AcEvents &
AcAppEvents() noexcept;

bool
AcIsPackaged() noexcept;

/* Blocks an activation until Run has created the main view */
HRESULT
AcWaitForMainView() noexcept;

std::shared_ptr<ViewHost>
AcMainHost() noexcept;

/* The factory RunWithActivationFactories was given for a class */
HRESULT
AcCustomFactory(
    _In_ HSTRING ClassId,
    _Outptr_ IActivationFactory **Factory) noexcept;

HRESULT
AcSetSite(
    _In_opt_ IUnknown *Site) noexcept;

HRESULT
AcGetSite(
    _In_ REFIID Iid,
    _Outptr_ void **Site) noexcept;

/* What Exit does, for the main view closing */
void
AcRequestExit() noexcept;

/*
 * A view became visible or hidden; the first visible view and the last hidden one raise the background
 * events. Finished runs once the handlers and their deferrals are done, or at once when nothing is raised.
 */
void
AcViewVisibilityChanged(
    _In_ bool Visible,
    _In_opt_ std::function<void()> Finished = nullptr) noexcept;

/* Raise Suspending and wait for its deferrals up to Deadline, or raise Resuming; for a process state manager */
void
AcSuspend(
    _In_ wf::DateTime Deadline) noexcept;

void
AcResume() noexcept;

HSTRING
AcDisplayName() noexcept;

/* The manifest BackgroundColor the view shows behind the application's content */
COLORREF
AcBackgroundColor() noexcept;
