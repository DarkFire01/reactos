/*
 * PROJECT:     ReactOS Shell Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations of twinapi.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_NO_STATUS
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <winerror.h>
#undef WIN32_NO_STATUS
#include <ntstatus.h>

#define NTOS_MODE_USER
extern "C"
{
#include <ndk/cmfuncs.h>
#include <ndk/exfuncs.h>
#include <ndk/obfuncs.h>
#include <ndk/rtlfuncs.h>
}
#include <objbase.h>
#include <roapi.h>
#include <winstring.h>
#include <shellscalingapi.h>
/* roerrorapi.h has no C++ guard of its own */
extern "C" {
#include <roerrorapi.h>
}

#include <windows.foundation.h>
#include <windows.ui.h>
#include <windows.ui.core.h>
#include <corewindow.h>

#include <atomic>
#include <mutex>
#include <vector>

#include <rt/foundation.hpp>
#include <rt/object.hpp>
#include <rt/module.hpp>
#include <rt/event.hpp>
#include <rt/global.hpp>

namespace wf = ABI::Windows::Foundation;
namespace wuc = ABI::Windows::UI::Core;

/*
 * Hand-written from the Windows SDK: same IIDs, method order and parameters. Runtime class parameters
 * are passed as their default interface.
 */
namespace vm
{
    struct IInputPane;

    struct __declspec(uuid("d243e016-d907-4fcc-bb8d-f77baa5028f1")) __declspec(novtable) IInputPaneVisibilityEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_OccludedRect(wf::Rect *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_EnsuredFocusedElementInView(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_EnsuredFocusedElementInView(boolean *Value) = 0;
    };

    /* TypedEventHandler<InputPane, InputPaneVisibilityEventArgs> */
    struct __declspec(uuid("b813d684-d953-5a8a-9b30-78b79fb9147b")) __declspec(novtable) IInputPaneVisibilityHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(IInputPane *Sender, IInputPaneVisibilityEventArgs *Args) = 0;
    };

    struct __declspec(uuid("640ada70-06f3-4c87-a678-9829c9127c28")) __declspec(novtable) IInputPane : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE add_Showing(IInputPaneVisibilityHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_Showing(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_Hiding(IInputPaneVisibilityHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_Hiding(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_OccludedRect(wf::Rect *Value) = 0;
    };

    struct __declspec(uuid("8a6b3f26-7090-4793-944c-c3f2cde26276")) __declspec(novtable) IInputPane2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE TryShow(boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE TryHide(boolean *Result) = 0;
    };

    struct __declspec(uuid("088bb24f-962f-489d-aa6e-c6be1a0a6e52")) __declspec(novtable) IInputPaneControl : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Visible(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Visible(boolean Value) = 0;
    };

    struct __declspec(uuid("95f4af3a-ef47-424a-9741-fd2815eba2bd")) __declspec(novtable) IInputPaneStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetForCurrentView(IInputPane **InputPane) = 0;
    };

    struct __declspec(uuid("1b63529b-d9ec-4531-8445-71bab9fb828e")) __declspec(novtable) IInputPaneStatics2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetForUIContext(ABI::Windows::UI::IUIContext *Context, IInputPane **InputPane) = 0;
    };

    /* inputpaneinterop.h */
    struct __declspec(uuid("75cf2c57-9195-4931-8332-f0b409e916af")) __declspec(novtable) IInputPaneInterop : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetForWindow(HWND Window, REFIID Iid, void **InputPane) = 0;
    };
}

namespace pu
{
    struct IUICommand;

    struct __declspec(uuid("daf77a4f-c27a-4298-9ac6-2922c45e7da6")) __declspec(novtable) IUICommandInvokedHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(IUICommand *Command) = 0;
    };

    struct __declspec(uuid("4ff93a75-4145-47ff-ac7f-dff1c1fa5b0f")) __declspec(novtable) IUICommand : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Label(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Label(HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Invoked(IUICommandInvokedHandler **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Invoked(IUICommandInvokedHandler *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Id(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Id(IInspectable *Value) = 0;
    };
}

namespace as
{
    struct ISettingsPane;

    /* IIterator<SettingsCommand> */
    struct __declspec(uuid("2f071c24-4a58-5a00-a294-c7162e98c2a0")) __declspec(novtable) ICommandIterator : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Current(pu::IUICommand **Current) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HasCurrent(boolean *HasCurrent) = 0;
        virtual HRESULT STDMETHODCALLTYPE MoveNext(boolean *HasCurrent) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetMany(UINT32 Capacity, pu::IUICommand **Items, UINT32 *Actual) = 0;
    };

    /* IIterable<SettingsCommand> */
    struct __declspec(uuid("6308e7e8-cb85-5339-a3e9-9a7500d19c68")) __declspec(novtable) ICommandIterable : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE First(ICommandIterator **Iterator) = 0;
    };

    /* IVectorView<SettingsCommand> */
    struct __declspec(uuid("67b64d17-4245-5d7c-bfb4-6b68dd525877")) __declspec(novtable) ICommandVectorView : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetAt(UINT32 Index, pu::IUICommand **Item) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Size(UINT32 *Size) = 0;
        virtual HRESULT STDMETHODCALLTYPE IndexOf(pu::IUICommand *Item, UINT32 *Index, boolean *Found) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetMany(UINT32 Start, UINT32 Capacity, pu::IUICommand **Items, UINT32 *Actual) = 0;
    };

    /* IVector<SettingsCommand> */
    struct __declspec(uuid("10bd9cdd-3767-5e96-9022-f00f9cbd6241")) __declspec(novtable) ICommandVector : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetAt(UINT32 Index, pu::IUICommand **Item) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Size(UINT32 *Size) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetView(ICommandVectorView **View) = 0;
        virtual HRESULT STDMETHODCALLTYPE IndexOf(pu::IUICommand *Item, UINT32 *Index, boolean *Found) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetAt(UINT32 Index, pu::IUICommand *Item) = 0;
        virtual HRESULT STDMETHODCALLTYPE InsertAt(UINT32 Index, pu::IUICommand *Item) = 0;
        virtual HRESULT STDMETHODCALLTYPE RemoveAt(UINT32 Index) = 0;
        virtual HRESULT STDMETHODCALLTYPE Append(pu::IUICommand *Item) = 0;
        virtual HRESULT STDMETHODCALLTYPE RemoveAtEnd() = 0;
        virtual HRESULT STDMETHODCALLTYPE Clear() = 0;
        virtual HRESULT STDMETHODCALLTYPE GetMany(UINT32 Start, UINT32 Capacity, pu::IUICommand **Items, UINT32 *Actual) = 0;
        virtual HRESULT STDMETHODCALLTYPE ReplaceAll(UINT32 Count, pu::IUICommand **Items) = 0;
    };

    struct __declspec(uuid("44df23ae-5d6e-4068-a168-f47643182114")) __declspec(novtable) ISettingsPaneCommandsRequest : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ApplicationCommands(ICommandVector **Commands) = 0;
    };

    struct __declspec(uuid("205f5d24-1b48-4629-a6ca-2fdfedafb75d")) __declspec(novtable) ISettingsPaneCommandsRequestedEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Request(ISettingsPaneCommandsRequest **Request) = 0;
    };

    enum SettingsEdgeLocation : INT32
    {
        EdgeRight = 0,
        EdgeLeft = 1
    };

    /* TypedEventHandler<SettingsPane, SettingsPaneCommandsRequestedEventArgs> */
    struct __declspec(uuid("f39a56a2-7db1-5c48-9e13-7dc485a4a99e")) __declspec(novtable) ICommandsRequestedHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(ISettingsPane *Sender, ISettingsPaneCommandsRequestedEventArgs *Args) = 0;
    };

    struct __declspec(uuid("b1cd0932-4570-4c69-8d38-89446561ace0")) __declspec(novtable) ISettingsPane : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE add_CommandsRequested(ICommandsRequestedHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_CommandsRequested(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("1c6a52c5-ff19-471b-ba6b-f8f35694ad9a")) __declspec(novtable) ISettingsPaneStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetForCurrentView(ISettingsPane **Current) = 0;
        virtual HRESULT STDMETHODCALLTYPE Show() = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Edge(SettingsEdgeLocation *Value) = 0;
    };
}

/* One command the shell lists in the settings flyout: its label and its index among the app commands */
struct TW_SETTINGS_COMMAND
{
    PWSTR Label;
    UINT32 Index;
};

/* What the shell calls on the settings pane of a window; the window service id is this IID */
struct __declspec(uuid("7665c60a-c9a7-4306-ae31-bf520214fa71")) __declspec(novtable) IImmersiveSettings : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE RequestCommands() = 0;
    virtual HRESULT STDMETHODCALLTYPE QueryCachedSettingsCommands(TW_SETTINGS_COMMAND **Commands, ULONG *Count, BOOL *HasAccounts) = 0;
    virtual HRESULT STDMETHODCALLTYPE DispatchCommand(UINT32 Index) = 0;
};

/* shobjidl_core.h */
struct __declspec(uuid("226c537b-1e76-4d9e-a760-33db29922f18")) __declspec(novtable) IFrameworkInputPaneHandler : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Showing(RECT *ScreenLocation, BOOL EnsureFocusedElementInView) = 0;
    virtual HRESULT STDMETHODCALLTYPE Hiding(BOOL EnsureFocusedElementInView) = 0;
};

struct __declspec(uuid("5752238b-24f0-495a-82f1-2fd593056796")) __declspec(novtable) IFrameworkInputPane : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Advise(IUnknown *Window, IFrameworkInputPaneHandler *Handler, DWORD *Cookie) = 0;
    virtual HRESULT STDMETHODCALLTYPE AdviseWithHWND(HWND Window, IFrameworkInputPaneHandler *Handler, DWORD *Cookie) = 0;
    virtual HRESULT STDMETHODCALLTYPE Unadvise(DWORD Cookie) = 0;
    virtual HRESULT STDMETHODCALLTYPE Location(RECT *ScreenLocation) = 0;
};

struct __declspec(uuid("3e68d4bd-7135-4d10-8018-9fb6d9f33fa1")) __declspec(novtable) IInitializeWithWindow : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Initialize(HWND Window) = 0;
};

/*
 * Private interfaces of the input pane. The names are ours; the IIDs, method order and parameters
 * are Windows'.
 */

/* How a framework handler wants the input pane rectangle reported */
enum FrameworkPaneMode : INT32
{
    FrameworkPaneModeNone = 0,
    FrameworkPaneModeClient = 1,
    FrameworkPaneModeScreen = 2
};

struct __declspec(uuid("8d358a3b-c719-4c70-ad58-6efe8c58bd9d")) __declspec(novtable) IFrameworkInputPaneEx : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE AdviseWithBehaviorMode(IUnknown *Window, FrameworkPaneMode Mode, IFrameworkInputPaneHandler *Handler, DWORD *Cookie) = 0;
    virtual HRESULT STDMETHODCALLTYPE AdviseWithHWNDAndBehaviorMode(HWND Window, FrameworkPaneMode Mode, IFrameworkInputPaneHandler *Handler, DWORD *Cookie) = 0;
    virtual HRESULT STDMETHODCALLTYPE AdviseWithInputPaneCheck(IUnknown *Window, IFrameworkInputPaneHandler *Handler, DWORD *Cookie) = 0;
    virtual HRESULT STDMETHODCALLTYPE AdviseWithInputPaneCheckForUIContext(IUnknown *Context, IFrameworkInputPaneHandler *Handler, DWORD *Cookie) = 0;
};

/* What the input host calls on the window service of a view when the pane comes and goes */
struct __declspec(uuid("87482e5d-0157-459a-bd7c-cb18085be80f")) __declspec(novtable) IInputPaneNotify : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Showing(const RECT *Screen, const RECT *OccludedClient, const RECT *ClientScreen, const RECT *Client, INT32 DisplayMode) = 0;
    virtual HRESULT STDMETHODCALLTYPE Hiding(INT32 DisplayMode) = 0;
};

/* Input host location, from the shell broker */
struct __declspec(novtable) IInputHostLocation : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetLocation(RECT *Screen, INT32 *DisplayMode) = 0;
};

/* Settings flyout host, from the shell broker */
struct __declspec(novtable) ISettingsFlyoutHost : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE IsAllowed(INT32 *Allowed) = 0;
    virtual HRESULT STDMETHODCALLTYPE Show(INT32 Reserved) = 0;
};

/* The immersive shell broker, slots the module calls */
struct __declspec(uuid("9767060c-9476-42e2-8f7b-2f10fd13765c")) __declspec(novtable) IShellBroker : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Reserved3() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetInputHostLocation(IInputHostLocation **Location) = 0;
    virtual HRESULT STDMETHODCALLTYPE Reserved5() = 0;
    virtual HRESULT STDMETHODCALLTYPE Reserved6() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetSettingsFlyoutHost(ISettingsFlyoutHost **Host) = 0;
    virtual HRESULT STDMETHODCALLTYPE Reserved8() = 0;
    virtual HRESULT STDMETHODCALLTYPE Reserved9() = 0;
    virtual HRESULT STDMETHODCALLTYPE Reserved10() = 0;
    virtual HRESULT STDMETHODCALLTYPE Reserved11() = 0;
    virtual HRESULT STDMETHODCALLTYPE QueryService(REFGUID Service, REFIID Iid, void **Object) = 0;
};

/* What the design mode settings class answers to the CoreWindow lookup of a designer thread */
struct __declspec(uuid("a656e803-4059-4a4c-a5b8-0d0de2c809fb")) __declspec(novtable) IDesignModeSettingsInternal : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetProxyWindow(HWND *Window) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetApplicationViewState(INT32 *State) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetApplicationViewOrientation(INT32 *Orientation) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetAdjacentDisplayEdges(INT32 *Edges) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetIsOnLockScreen(BOOL *OnLockScreen) = 0;
};

/* The touch keyboard host that does not start the keyboard by itself */
struct __declspec(uuid("37c994e7-432b-4834-a2f7-dce1f13b834b")) __declspec(novtable) IKeyboardHost : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Reserved3() = 0;
    virtual HRESULT STDMETHODCALLTYPE Show() = 0;
    virtual HRESULT STDMETHODCALLTYPE Hide() = 0;
};

/* Steps from a UIContext to the window it lives in; each answers its next step at slot 7 */
struct __declspec(uuid("f21e14c1-e669-52af-99cd-171eee8e940d")) __declspec(novtable) IUIContextLink : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE Reserved6() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetNext(IInspectable **Next) = 0;
};

struct __declspec(uuid("84acbbfe-649c-5ac7-8130-7b6b76db463c")) __declspec(novtable) IUIContextWindowLink : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE Reserved6() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetNext(IInspectable **Next) = 0;
};

struct __declspec(novtable) IUIContextWindow : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE Reserved6() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetWindow(HWND *Window) = 0;
};

extern const GUID TwInputPaneService;
extern const GUID TwSettingsService;
extern const CLSID TwFrameworkInputPaneClass;
extern const CLSID TwDesignModeSettingsClass;

/* Highest ordinal of twinapi.appcore.dll this module calls */
constexpr UINT TwAppCoreOrdinals = 12;

/* An ordinal export of twinapi.appcore.dll, or null when it cannot be had */
FARPROC
TwAppCoreEntry(
    _In_ UINT Ordinal) noexcept;

/* Window services of twinapi.appcore.dll */
HRESULT
TwRegisterWindowService(
    _In_ HWND Window,
    _In_ REFGUID Service,
    _In_ IUnknown *Object) noexcept;

HRESULT
TwQueryWindowService(
    _In_ HWND Window,
    _In_ REFGUID Service,
    _In_ REFIID Iid,
    _Outptr_ void **Object) noexcept;

HRESULT
TwUnregisterWindowService(
    _In_ HWND Window,
    _In_ REFGUID Service) noexcept;

/* The CoreWindow handle of the calling thread */
HRESULT
TwCurrentCoreWindow(
    _Out_ HWND *Window) noexcept;

/* Walks a UIContext to its window, as the input pane does */
HRESULT
TwWindowFromUIContext(
    _In_ IUnknown *Context,
    _Out_ HWND *Window) noexcept;

HRESULT
TwShellBroker(
    _Outptr_ IShellBroker **Broker) noexcept;

/* S_OK when the process is a designer in design mode, else E_ACCESSDENIED */
HRESULT
TwVerifyDesignMode() noexcept;

/* The classic COM classes other than the framework input pane */
HRESULT
TwGetClassObject(
    _In_ REFCLSID ClassId,
    _In_ REFIID Iid,
    _Outptr_ void **Object) noexcept;

/* Originates Status with a message from the string table of this module, and returns it */
HRESULT
TwOriginateError(
    _In_ HRESULT Status,
    _In_ UINT MessageId) noexcept;

/* Message ids, as Windows numbers them */
constexpr UINT TwMsgNotForeground = 8151;
constexpr UINT TwMsgTooManyCommands = 8152;

/* Factories */
HRESULT TwCreateInputPaneFactory(IActivationFactory **Factory) noexcept;
HRESULT TwCreateSettingsPaneFactory(IActivationFactory **Factory) noexcept;
HRESULT TwCreateSearchSuggestionManagerFactory(IActivationFactory **Factory) noexcept;
HRESULT TwCreateSearchQueryLinguisticDetailsFactory(IActivationFactory **Factory) noexcept;

/* The per window input pane object, made on first use */
HRESULT
TwInputPaneForWindow(
    _In_ HWND Window,
    _In_ REFIID Iid,
    _Outptr_ void **Object) noexcept;

HRESULT
TwCreateFrameworkInputPaneClassFactory(
    _In_ REFIID Iid,
    _Outptr_ void **Object) noexcept;
