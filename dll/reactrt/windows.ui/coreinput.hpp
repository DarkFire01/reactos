/*
 * PROJECT:     ReactOS Windows.UI
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Text input consumer interfaces shared by input sources, CoreWindow and CoreWindowSite
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

template <>
struct rt::InterfaceName<wf::IAsyncOperation<bool>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Boolean>";
};

/* The text input service end of a consumer; only its key state calls are made here */
struct __declspec(novtable) ICwTextInputProducer : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE ProducerSlot6() = 0;
    virtual HRESULT STDMETHODCALLTYPE ProducerSlot7() = 0;
    virtual HRESULT STDMETHODCALLTYPE ProducerSlot8() = 0;
    virtual HRESULT STDMETHODCALLTYPE ProducerSlot9() = 0;
    virtual HRESULT STDMETHODCALLTYPE get_MessageHandled(boolean *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE ProducerSlot11() = 0;
    virtual HRESULT STDMETHODCALLTYPE ProducerSlot12() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetKeyState(ws::VirtualKey Key, wuc::CoreVirtualKeyStates *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCurrentKeyEventDeviceId(HSTRING *Value) = 0;
};

/* Windows.UI.Core.NavigationFocusEventArgs */
struct __declspec(uuid("1f56b25c-43b1-4596-aca3-5bbe38814bd9")) __declspec(novtable) ICwNavigationFocusEventArgs : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_Reason(INT32 *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Origin(wf::Rect *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_RequestActivation(boolean *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_RequestActivation(boolean Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_SequenceNumber(GUID *Value) = 0;
};

/* What the text input service calls back on a CoreWindow or a component input source */
struct __declspec(uuid("a9d00ab3-2fef-41a0-b0ad-4b2129ea2663")) __declspec(novtable) ICwTextInputConsumer : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_TextInputProducer(ICwTextInputProducer **Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_TextInputProducer(ICwTextInputProducer *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE InvokeAcceleratorKeyEventHandlers(wuc::IAcceleratorKeyEventArgs *Args) = 0;
    virtual HRESULT STDMETHODCALLTYPE InvokeKeyDownEventHandlers(wuc::IKeyEventArgs *Args) = 0;
    virtual HRESULT STDMETHODCALLTYPE InvokeKeyUpEventHandlers(wuc::IKeyEventArgs *Args) = 0;
    virtual HRESULT STDMETHODCALLTYPE InvokeCharacterReceivedEventHandlers(wuc::ICharacterReceivedEventArgs *Args) = 0;
    virtual HRESULT STDMETHODCALLTYPE InvokeSystemKeyDownEventHandlers(wuc::IKeyEventArgs *Args) = 0;
    virtual HRESULT STDMETHODCALLTYPE InvokeSystemKeyUpEventHandlers(wuc::IKeyEventArgs *Args) = 0;
    virtual HRESULT STDMETHODCALLTYPE InvokeNavigationFocusEventHandlers(ICwNavigationFocusEventArgs *Args) = 0;
    virtual HRESULT STDMETHODCALLTYPE OnTextInputProducerFocusChanged(boolean Focused) = 0;
    virtual HRESULT STDMETHODCALLTYPE OnEnableNonCUIDepartFocus(boolean Enable) = 0;
};

/* TypedEventHandler<CoreWindow, NavigationFocusEventArgs> */
struct __declspec(uuid("afa44231-7446-5ab4-81f3-8c3166d8e604")) __declspec(novtable) ICwFocusNavigatingHandler : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Invoke(wuc::ICoreWindow *Sender, ICwNavigationFocusEventArgs *Args) = 0;
};

/* IInternalCoreWindowFocus, how XAML moves focus into and out of a CoreWindow */
struct __declspec(uuid("0c0225e2-8a30-41b2-952c-c1f3a522e46a")) __declspec(novtable) ICwInternalWindowFocus : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE CreateNavigationFocusEventArgs(INT32 Reason, wf::Rect Origin, ICwNavigationFocusEventArgs **Args) = 0;
    virtual HRESULT STDMETHODCALLTYPE DepartFocus(ICwNavigationFocusEventArgs *Args) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_FocusNavigating(ICwFocusNavigatingHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_FocusNavigating(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE PrivateCreateNavigationFocusEventArgs(ICwNavigationFocusEventArgs **Args) = 0;
    virtual HRESULT STDMETHODCALLTYPE TakeFocusFromComponent() = 0;
    virtual HRESULT STDMETHODCALLTYPE add_RestoreFocus(wf::ITypedEventHandler<wuc::CoreWindow *, IInspectable *> *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_RestoreFocus(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_RootActivate(wf::ITypedEventHandler<wuc::CoreWindow *, wuc::WindowActivatedEventArgs *> *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_RootActivate(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE DepartFocusAsync(ICwNavigationFocusEventArgs *Args, wf::IAsyncOperation<bool> **Operation) = 0;
    virtual HRESULT STDMETHODCALLTYPE DepartFocusComplete(GUID Sequence, boolean Activated) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsDepartFocusPermitted(boolean *Value) = 0;
};

/* The producer's internal side; only the focus calls are made here */
struct __declspec(uuid("4514e4be-c609-4eeb-96eb-3351ce29e4ef")) __declspec(novtable) ICwTextInputProducerFocus : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE FocusSlot3() = 0;
    virtual HRESULT STDMETHODCALLTYPE FocusSlot4() = 0;
    virtual HRESULT STDMETHODCALLTYPE FocusSlot5() = 0;
    virtual HRESULT STDMETHODCALLTYPE FocusSlot6() = 0;
    virtual HRESULT STDMETHODCALLTYPE FocusSlot7() = 0;
    virtual HRESULT STDMETHODCALLTYPE FocusSlot8() = 0;
    virtual HRESULT STDMETHODCALLTYPE DepartFocus(IInspectable *Args) = 0;
    virtual HRESULT STDMETHODCALLTYPE FocusSlot10() = 0;
    virtual HRESULT STDMETHODCALLTYPE FocusSlot11() = 0;
    virtual HRESULT STDMETHODCALLTYPE FocusSlot12() = 0;
    virtual HRESULT STDMETHODCALLTYPE FocusSlot13() = 0;
    virtual HRESULT STDMETHODCALLTYPE FocusSlot14() = 0;
    virtual HRESULT STDMETHODCALLTYPE FocusSlot15() = 0;
    virtual HRESULT STDMETHODCALLTYPE FocusSlot16() = 0;
    virtual HRESULT STDMETHODCALLTYPE FocusSlot17() = 0;
    virtual HRESULT STDMETHODCALLTYPE FocusSlot18() = 0;
    virtual HRESULT STDMETHODCALLTYPE FocusSlot19() = 0;
    virtual HRESULT STDMETHODCALLTYPE NavigateFocusComplete(GUID Sequence, boolean Moved) = 0;
};

/* A NavigationFocusEventArgs; with Fill clear only the anchor is set, as PrivateCreate does */
HRESULT
CwCreateNavigationFocusArgs(
    _In_ BOOLEAN Fill,
    _In_ INT32 Reason,
    _In_ const wf::Rect &Origin,
    _In_ UINT64 Anchor,
    _In_ UINT32 ViewId,
    _Outptr_ ICwNavigationFocusEventArgs **Args) noexcept;

/* A CoreWindow takes only producers that also answer this */
struct __declspec(uuid("400ae3c0-bf20-44ce-a42f-09b744d9fe88")) __declspec(novtable) ICwTextInputProducerInternal : IUnknown
{
};

/* Event args the text input service makes carry the tick of the message they came from */
struct __declspec(uuid("13c4e5d5-39cd-4cc2-9a34-3b7ff2a01dc6")) __declspec(novtable) ICwInputEventTime : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE GetMessageTime(DWORD *Tick) = 0;
};

struct __declspec(uuid("60db7465-c9ec-4b79-ac73-7e0972619b28")) __declspec(novtable) ICwInputTimestamp : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_LastInputEventTimestamp(wf::DateTime *Value) = 0;
};

/* True when the private minuser extension of the activation host is on the system */
bool
CwActivateHostPresent(VOID) noexcept;

/* The input service switches under HKLM\Software\Microsoft\Input */
bool
CwInputServiceEnabled(VOID) noexcept;

/* Windows.UI.Core.TextInput.dll ordinal 1500; the producer may be NULL even on success */
HRESULT
CwCreateTextInputProducer(
    _In_ IUnknown *Consumer,
    _Outptr_result_maybenull_ ICwTextInputProducer **Producer) noexcept;

/* Windows.UI.Core.TextInput.dll ordinal 1501 */
HRESULT
CwCreateTextInputProducerSite(
    _In_ BOOLEAN Flag,
    _Outptr_result_maybenull_ IUnknown **Site) noexcept;

/* True for the key, character and pointer messages that count as user input */
bool
CwIsTimedInputMessage(
    _In_ UINT Message) noexcept;

/* The tick of the message an args object of the text input service came from */
bool
CwArgsMessageTime(
    _In_ IUnknown *Args,
    _Out_ DWORD *Tick) noexcept;

/* Wall clock time of the input seen at Tick */
wf::DateTime
CwInputTimestamp(
    _In_ DWORD Tick) noexcept;

/* The key message an AcceleratorKeyEventArgs stands for, aimed at Window */
HRESULT
CwAcceleratorMessage(
    _In_ wuc::IAcceleratorKeyEventArgs *Args,
    _In_opt_ HWND Window,
    _Out_ MSG *Message) noexcept;

/* Reads the state of a key through the producer when there is one, else from the thread */
HRESULT
CwProducerKeyState(
    _In_opt_ ICwTextInputProducer *Producer,
    _In_ ws::VirtualKey Key,
    _Out_ wuc::CoreVirtualKeyStates *Value) noexcept;

/* The system navigation adapter a CoreWindow hands out when no shell window adapter was set */
HRESULT
CwCreateNavigationAdapter(
    _Outptr_ IUnknown **Adapter) noexcept;

/* Raises a back request on an adapter from CwCreateNavigationAdapter; TRUE when a handler took it */
BOOL
CwNavigationBack(
    _In_ IUnknown *Adapter) noexcept;

/* Asks the close handlers of such an adapter; TRUE keeps the window open, for now or for good */
BOOL
CwNavigationClose(
    _In_ IUnknown *Adapter,
    _In_ HWND Window) noexcept;

/* Gamepad buttons the key events carry as virtual keys */
#define CW_VK_GAMEPAD_B 0xC4
#define CW_VK_GAMEPAD_MENU 0xCF

/* Windows.UI.Core.ContextMenuRequestedEventArgs for a WM_CONTEXTMENU point of Window */
HRESULT
CwCreateContextMenuArgs(
    _In_ HWND Window,
    _In_ LPARAM Point,
    _In_ LPARAM Extra,
    _Outptr_ IInspectable **Args) noexcept;

/* False when the gamepad B and Menu buttons must not turn into back and context menu requests */
bool
CwGamepadSystemKeysEnabled(VOID) noexcept;

/* TypedEventHandler<CoreWindow, InputDelegatedEventArgs> */
struct __declspec(uuid("1d5ca873-9576-5dd2-a3de-b3c8ee678f03")) __declspec(novtable) ICwInputDelegatedHandler : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Invoke(wuc::ICoreWindow *Sender, IInspectable *Args) = 0;
};

/* Windows.UI.Core.IInternalCoreWindow3; input sources send back requests through it */
struct __declspec(uuid("b8c7c64f-db4f-4ad8-9470-92c21990eaf2")) __declspec(novtable) ICwInternalWindow3 : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE OnNavigateBackRequest() = 0;
    virtual HRESULT STDMETHODCALLTYPE EnableWindow(boolean Enable) = 0;
    virtual HRESULT STDMETHODCALLTYPE OnNoPointerActivateChange(boolean NoActivate) = 0;
    virtual HRESULT STDMETHODCALLTYPE OnInputDelegated(UINT32 Id, boolean Delegating, UINT64 *DelegateWindow) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_InputDelegated(ICwInputDelegatedHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_InputDelegated(EventRegistrationToken Token) = 0;
};

/* Windows.UI.Core.IInputSiteProvider */
struct __declspec(uuid("1df5e153-44f3-4410-be24-0cb10cf07e0c")) __declspec(novtable) ICwInputSiteProvider : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_InputSite(IInspectable **Value) = 0;
};

/* Kinds of WindowsMessageDelivery a window or input source asks for */
enum CW_MESSAGE_DELIVERY_TYPE
{
    CwDeliveryCoreWindow = 0,
    CwDeliveryComponent = 1,
    CwDeliveryIndependent = 2
};

/* InputSite.GetForVisual when Visual is given, InputSite.GetForHwnd of Window otherwise */
HRESULT
CwGetInputSite(
    _In_opt_ HWND Window,
    _In_opt_ IInspectable *Visual,
    _COM_Outptr_ IInspectable **Site) noexcept;

/* WindowsMessageDelivery.CreateForInputSite; with Reuse an existing delivery of the site is kept */
HRESULT
CwConnectMessageDelivery(
    _In_ IInspectable *Site,
    _In_ HWND Window,
    _In_ CW_MESSAGE_DELIVERY_TYPE Type,
    _In_ bool Reuse) noexcept;
