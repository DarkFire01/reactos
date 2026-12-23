/*
 * PROJECT:     ReactOS InputHost
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Input objects attached to an input site: keyboard, focus, cursor, capture, drop and activation
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "inputsite.hpp"

#include <rt/event.hpp>
#include <rt/keyargs.hpp>

#include <mutex>

namespace
{

struct IFocusObserver;
struct IFocusChangedArgs;
struct IInputActivationListener;
struct IActivationChangedArgs;

/* Handlers of the input object events; the arguments of the ones not raised here stay opaque */
struct __declspec(uuid("2baabc93-daa8-5369-b200-795b14631c8d")) __declspec(novtable) IAcceleratorKeyHandler : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Invoke(_In_ IInspectable *Sender, _In_ IInspectable *Args) = 0;
};

struct __declspec(uuid("31169294-98af-595a-bc32-4743905d27b0")) __declspec(novtable) ICharacterHandler : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Invoke(_In_ IInspectable *Sender, _In_ IInspectable *Args) = 0;
};

struct __declspec(uuid("df96f05b-ea43-59f5-80f1-1c74e0788bdc")) __declspec(novtable) IKeyHandler : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Invoke(_In_ IInspectable *Sender, _In_ IInspectable *Args) = 0;
};

struct __declspec(uuid("9c096371-0815-5063-b771-91e184583dda")) __declspec(novtable) IPointerHandler : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Invoke(_In_ IInspectable *Sender, _In_ IInspectable *Args) = 0;
};

struct __declspec(uuid("fdcee279-6166-5609-99c3-25bd81019383")) __declspec(novtable) IHitTestHandler : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Invoke(_In_ IInspectable *Sender, _In_ IInspectable *Args) = 0;
};

struct __declspec(uuid("c406adbf-fa48-516c-b96e-8aefc78597ee")) __declspec(novtable) ITouchHitTestHandler : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Invoke(_In_ IInspectable *Sender, _In_ IInspectable *Args) = 0;
};

struct __declspec(uuid("0d6f20ec-a873-5118-8e0f-20a00448eeca")) __declspec(novtable) IFocusChangedHandler : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Invoke(_In_ IFocusObserver *Sender, _In_ IFocusChangedArgs *Args) = 0;
};

struct __declspec(uuid("27256541-ca03-5192-bb2e-8ef1daf0bdeb")) __declspec(novtable) IActivationChangedHandler : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Invoke(_In_ IInputActivationListener *Sender, _In_ IActivationChangedArgs *Args) = 0;
};

/* Windows.UI.Internal.Input.IKeyboardInput; key states are Windows.UI.Core.CoreVirtualKeyStates */
struct __declspec(uuid("cdaa6b9a-3990-5c1e-916f-7e812aa23335")) __declspec(novtable) IKeyboardInput : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE GetKeyState(_In_ INT32 Key, _Out_ UINT32 *State) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCurrentKeyState(_In_ INT32 Key, _Out_ UINT32 *State) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_CurrentKeyEventDeviceId(_Out_ HSTRING *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_AcceleratorKeyActivated(_In_ IAcceleratorKeyHandler *Handler, _Out_ EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_AcceleratorKeyActivated(_In_ EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_CharacterReceived(_In_ ICharacterHandler *Handler, _Out_ EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_CharacterReceived(_In_ EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_KeyDown(_In_ IKeyHandler *Handler, _Out_ EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_KeyDown(_In_ EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_KeyUp(_In_ IKeyHandler *Handler, _Out_ EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_KeyUp(_In_ EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_SysKeyDown(_In_ IKeyHandler *Handler, _Out_ EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_SysKeyDown(_In_ EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_SysKeyUp(_In_ IKeyHandler *Handler, _Out_ EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_SysKeyUp(_In_ EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_ContextMenuKey(_In_ IUnknown *Handler, _Out_ EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_ContextMenuKey(_In_ EventRegistrationToken Token) = 0;
};

struct __declspec(uuid("ae7b1e90-62bf-5698-b0e7-138f0f5d8bfd")) __declspec(novtable) IFocusController : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE TrySetFocus(_Out_ boolean *Result) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_HasFocus(_Out_ boolean *Value) = 0;
};

struct __declspec(uuid("2bbe918f-0b13-503c-9829-eda2a83b8072")) __declspec(novtable) IPointerCursorController : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_Position(_Out_ wf::Point *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Cursor(_Outptr_result_maybenull_ IInspectable **Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_Cursor(_In_opt_ IInspectable *Value) = 0;
};

/* What a core cursor of windows.ui gives for its cursor handle */
struct __declspec(uuid("491d7888-4df3-41a1-bf52-49378b53f1b1")) __declspec(novtable) ICursorHandle : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetHandle(_Out_ HCURSOR *Cursor) = 0;
};

struct __declspec(uuid("ff810b24-61e3-5af4-a290-0593d97bd637")) __declspec(novtable) IMouseCapture : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE TrySetCapture(_Out_ boolean *Result) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryReleaseCapture(_Out_ boolean *Result) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_HasCapture(_Out_ boolean *Value) = 0;
};

struct __declspec(uuid("6aa11fa8-ceb6-5e3b-a0a3-9c065839de4e")) __declspec(novtable) ITouchHitTestingProvider : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE add_TouchHitTestRequested(_In_ ITouchHitTestHandler *Handler, _Out_ EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_TouchHitTestRequested(_In_ EventRegistrationToken Token) = 0;
};

struct __declspec(uuid("2be278b2-1fc0-54de-8b40-c1480e094d2b")) __declspec(novtable) IFocusObserver : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_HasFocus(_Out_ boolean *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_GotFocus(_In_ IFocusChangedHandler *Handler, _Out_ EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_GotFocus(_In_ EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_LostFocus(_In_ IFocusChangedHandler *Handler, _Out_ EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_LostFocus(_In_ EventRegistrationToken Token) = 0;
};

/* Windows.UI.Internal.Input.FocusChangedDirection comes from the focus message */
struct __declspec(uuid("48bd5b2e-85f0-5380-84a5-7a3f7b9d7e62")) __declspec(novtable) IFocusChangedArgs : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_Direction(_Out_ INT32 *Value) = 0;
};

struct __declspec(uuid("db9bcab2-abc9-5b11-88ab-ab4b003dd604")) __declspec(novtable) IPointerInputObserver : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE add_PointerCaptureLost(_In_ IPointerHandler *Handler, _Out_ EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_PointerCaptureLost(_In_ EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_PointerEntered(_In_ IPointerHandler *Handler, _Out_ EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_PointerEntered(_In_ EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_PointerExited(_In_ IPointerHandler *Handler, _Out_ EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_PointerExited(_In_ EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_PointerMoved(_In_ IPointerHandler *Handler, _Out_ EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_PointerMoved(_In_ EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_PointerPressed(_In_ IPointerHandler *Handler, _Out_ EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_PointerPressed(_In_ EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_PointerReleased(_In_ IPointerHandler *Handler, _Out_ EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_PointerReleased(_In_ EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_PointerRoutedAway(_In_ IPointerHandler *Handler, _Out_ EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_PointerRoutedAway(_In_ EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_PointerRoutedReleased(_In_ IPointerHandler *Handler, _Out_ EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_PointerRoutedReleased(_In_ EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_PointerRoutedTo(_In_ IPointerHandler *Handler, _Out_ EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_PointerRoutedTo(_In_ EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_PointerWheelChanged(_In_ IPointerHandler *Handler, _Out_ EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_PointerWheelChanged(_In_ EventRegistrationToken Token) = 0;
};

/* Windows.UI.Core.IInternalDirectManipulationInterop */
struct __declspec(uuid("4672ca0b-43ba-591d-abd0-3806278c5845")) __declspec(novtable) IManipulationHitTestSource : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE add_DirectManipulationHitTest(_In_ IHitTestHandler *Handler, _Out_ EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_DirectManipulationHitTest(_In_ EventRegistrationToken Token) = 0;
};

struct __declspec(uuid("f3889178-1f72-4379-bf87-91a7dfac9f78")) __declspec(novtable) IInputDropTarget : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_Id(_Out_ UINT64 *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_Id(_In_ UINT64 Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Type(_Out_ GUID *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_Type(_In_ GUID Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Context(_Outptr_result_maybenull_ IInspectable **Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_Context(_In_opt_ IInspectable *Value) = 0;
};

/* The window of a core input; the drag and drop manager is found by it */
struct __declspec(uuid("b8a2acd7-a0f0-40ee-8ee7-c82f59cc5cd4")) __declspec(novtable) ICoreInputWindowSource : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_WindowHandle(_Out_ HWND *Value) = 0;
};

struct __declspec(uuid("54461442-d01b-46a6-a6f8-fad13ed57f6a")) __declspec(novtable) ICoreInputHandleSource : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE get_InputHandle(_Outptr_result_maybenull_ PVOID *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE DetachInputHandle(_Outptr_result_maybenull_ PVOID *Value) = 0;
};

/* Windows.UI.Input.IInputActivationListener; states are Windows.UI.Input.InputActivationState */
struct __declspec(uuid("5d6d4ed2-28c7-5ae3-aa74-c918a9f243ca")) __declspec(novtable) IInputActivationListener : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_State(_Out_ INT32 *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_InputActivationChanged(_In_ IActivationChangedHandler *Handler, _Out_ EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_InputActivationChanged(_In_ EventRegistrationToken Token) = 0;
};

struct __declspec(uuid("7699b465-1dcf-5791-b4b9-6cafbeed2056")) __declspec(novtable) IActivationChangedArgs : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_State(_Out_ INT32 *Value) = 0;
};

/* Every factory has one method taking the input site: GetForInputSite or CreateInstance */
template <class Interface>
struct __declspec(novtable) ISiteObjectStatics : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE ForSite(_In_ IInputSite *Site, _Outptr_ Interface **Result) = 0;
};

struct __declspec(uuid("c08f828b-7c5a-5547-ada4-1eb3a3615db7")) IKeyboardInputStatics : ISiteObjectStatics<IKeyboardInput>
{
};

struct __declspec(uuid("9c5e8eac-ded4-5dc8-9c9f-0507859059e5")) IFocusControllerStatics : ISiteObjectStatics<IFocusController>
{
};

struct __declspec(uuid("2c4e42d1-884c-568f-97a8-136ed4a6c8bf")) IPointerCursorControllerStatics : ISiteObjectStatics<IPointerCursorController>
{
};

struct __declspec(uuid("534a7e27-ab7f-54fc-acc9-69661189532d")) IMouseCaptureStatics : ISiteObjectStatics<IMouseCapture>
{
};

struct __declspec(uuid("befb3fc2-038e-527f-91ef-f51f301476a3")) ITouchHitTestingProviderStatics : ISiteObjectStatics<ITouchHitTestingProvider>
{
};

struct __declspec(uuid("dd39f63d-4687-589b-acd7-3ff12b2d9670")) IFocusObserverStatics : ISiteObjectStatics<IFocusObserver>
{
};

struct __declspec(uuid("fc7b9d72-1c95-55ce-8714-1f3a4b8562e3")) IPointerInputObserverStatics : ISiteObjectStatics<IPointerInputObserver>
{
};

struct __declspec(uuid("cee3cc82-6632-5b76-97ef-d33079926fff")) IInputDropTargetStatics : ISiteObjectStatics<IInputDropTarget>
{
};

struct __declspec(uuid("7bf4c50d-3308-5220-a9f7-25b3da1a9aab")) IActivationListenerPartnerStatics : ISiteObjectStatics<IInspectable>
{
};

/* Windows.UI.Input.InputActivationState */
#define IH_ACTIVATION_DEACTIVATED 1
#define IH_ACTIVATION_FOREGROUND  3

typedef BOOL(WINAPI *PFN_REGISTER_TOUCH_HIT_TESTING_WINDOW)(HWND, ULONG);
typedef UINT(WINAPI *PFN_GET_DPI_FOR_WINDOW)(HWND);

FARPROC
UserExport(
    _In_ PCSTR Name) noexcept
{
    HMODULE User = GetModuleHandleW(L"user32.dll");
    return User ? GetProcAddress(User, Name) : nullptr;
}

/* As Windows.UI.Core.CoreVirtualKeyStates: Down for the high bit, Locked for the toggle bit */
UINT32
KeyStateFlags(
    _In_ SHORT State) noexcept
{
    UINT32 Flags = 0;

    if (State < 0)
        Flags |= 1;
    if (State & 1)
        Flags |= 2;
    return Flags;
}

HRESULT
LastErrorResult() noexcept
{
    DWORD Error = GetLastError();
    return Error ? HRESULT_FROM_WIN32(Error) : S_OK;
}

/*
 * What every input object keeps: the site it was made for, held weakly since the site holds its
 * attached objects, and the window the site takes its messages from.
 */
template <class Derived>
class SiteLink
{
public:
    HRESULT
    AttachTo(
        _In_ ISitePrivate *Site) noexcept
    {
        rt::ComPtr<IWeakReferenceSource> Source;
        rt::ComPtr<IWindowSitePrivate> WindowSite;

        HRESULT Status = Site->QueryInterface(__uuidof(IWeakReferenceSource), Source.PutVoid());
        if (SUCCEEDED(Status))
            Status = Source->GetWeakReference(m_Site.Put());
        if (FAILED(Status))
            return Status;

        if (SUCCEEDED(Site->QueryInterface(__uuidof(IWindowSitePrivate), WindowSite.PutVoid())))
            m_Window = WindowSite->GetWindowHandle_NoLock();
        Site->AttachInputObject(static_cast<Derived *>(this)->Identity());
        return S_OK;
    }

    HRESULT
    CloseSite() noexcept
    {
        rt::ComPtr<IWeakReference> Weak;
        rt::ComPtr<IInspectable> Site;

        {
            std::scoped_lock Guard(m_LinkLock);
            if (m_Closed)
                return S_OK;
            m_Closed = true;
            Weak = std::move(m_Site);
        }
        if (Weak)
            Weak->Resolve(__uuidof(IInspectable), Site.Put());

        rt::ComPtr<ISitePrivate> Private = Site.TryAs<ISitePrivate>();
        if (Private)
            Private->DetachInputObject(static_cast<Derived *>(this)->Identity());
        return S_OK;
    }

    void
    HwndUpdated(
        _In_opt_ HWND Window) noexcept
    {
        std::scoped_lock Guard(m_LinkLock);
        m_Window = Window;
    }

    HWND
    SiteWindow() noexcept
    {
        std::scoped_lock Guard(m_LinkLock);
        return m_Window;
    }

    bool
    IsClosed() noexcept
    {
        std::scoped_lock Guard(m_LinkLock);
        return m_Closed;
    }

private:
    std::mutex m_LinkLock;
    rt::ComPtr<IWeakReference> m_Site;
    HWND m_Window = nullptr;
    bool m_Closed = false;
};

template <class Derived>
class WindowWatchPart : public IMessageObject
{
public:
    using RtInterface = IMessageObject;
    static constexpr bool RtCloaked = true;

    void STDMETHODCALLTYPE OnHwndUpdated_Callback(_In_opt_ HWND Window) override { static_cast<Derived *>(this)->HwndUpdated(Window); }

    void STDMETHODCALLTYPE
    OnPreTranslateKeyboardMessage_Callback(
        _Inout_ DeliveryMessage *Message,
        _Out_ bool *Handled) override
    {
        UNREFERENCED_PARAMETER(Message);
        *Handled = false;
    }
};

template <class Derived>
class MessageTargetPart : public IMessageTarget
{
public:
    using RtInterface = IMessageTarget;
    static constexpr bool RtCloaked = true;

    void STDMETHODCALLTYPE
    OnWindowAttached(
        _In_ MessageAdapter *Adapter,
        _In_ bool Subclassed) override
    {
        UNREFERENCED_PARAMETER(Adapter);
        UNREFERENCED_PARAMETER(Subclassed);
    }

    bool STDMETHODCALLTYPE
    OnWindowMessage_Callback(
        _Inout_ DeliveryMessage *Message) override
    {
        return static_cast<Derived *>(this)->WindowMessage(Message);
    }

    void STDMETHODCALLTYPE OnWindowDestroyed(_In_ MessageAdapter *Adapter) override { UNREFERENCED_PARAMETER(Adapter); }
};

template <class Delegate>
HRESULT
AddHandler(
    _In_ bool Closed,
    _Inout_ rt::EventSource<Delegate> &Source,
    _In_ Delegate *Handler,
    _Out_ EventRegistrationToken *Token)
{
    if (!Token)
        return E_POINTER;
    Token->value = 0;
    if (Closed)
        return ClosedError();
    return Source.Add(Handler, Token);
}

template <class Delegate>
HRESULT
RemoveHandler(
    _In_ bool Closed,
    _Inout_ rt::EventSource<Delegate> &Source,
    _In_ EventRegistrationToken Token)
{
    if (Closed)
        return ClosedError();
    return Source.Remove(Token);
}

/* Windows.UI.Internal.Input.KeyboardInput */
class KeyboardInput final : public rt::Object<KeyboardInput, IKeyboardInput, ClosablePart<KeyboardInput>,
                                             WindowWatchPart<KeyboardInput>, MessageTargetPart<KeyboardInput>>,
                            public SiteLink<KeyboardInput>
{
public:
    static const wchar_t *ClassName() noexcept { return L"Windows.UI.Internal.Input.KeyboardInput"; }

    STDMETHODIMP
    GetKeyState(
        _In_ INT32 Key,
        _Out_ UINT32 *State) override
    {
        if (!State)
            return E_POINTER;
        *State = 0;
        if (IsClosed())
            return ClosedError();
        *State = KeyStateFlags(::GetKeyState(Key));
        return S_OK;
    }

    STDMETHODIMP
    GetCurrentKeyState(
        _In_ INT32 Key,
        _Out_ UINT32 *State) override
    {
        if (!State)
            return E_POINTER;
        *State = 0;
        if (IsClosed())
            return ClosedError();
        *State = KeyStateFlags(GetAsyncKeyState(Key));
        return S_OK;
    }

    /* Key events carry no device id until a text input producer is connected */
    STDMETHODIMP
    get_CurrentKeyEventDeviceId(
        _Out_ HSTRING *Value) override
    {
        if (!Value)
            return E_POINTER;
        *Value = nullptr;
        return IsClosed() ? ClosedError() : S_OK;
    }

    STDMETHODIMP
    add_AcceleratorKeyActivated(
        _In_ IAcceleratorKeyHandler *Handler,
        _Out_ EventRegistrationToken *Token) override
    {
        return AddHandler(IsClosed(), m_Accelerator, Handler, Token);
    }

    STDMETHODIMP remove_AcceleratorKeyActivated(_In_ EventRegistrationToken Token) override { return RemoveHandler(IsClosed(), m_Accelerator, Token); }

    STDMETHODIMP
    add_CharacterReceived(
        _In_ ICharacterHandler *Handler,
        _Out_ EventRegistrationToken *Token) override
    {
        return AddHandler(IsClosed(), m_Character, Handler, Token);
    }

    STDMETHODIMP remove_CharacterReceived(_In_ EventRegistrationToken Token) override { return RemoveHandler(IsClosed(), m_Character, Token); }

    STDMETHODIMP
    add_KeyDown(
        _In_ IKeyHandler *Handler,
        _Out_ EventRegistrationToken *Token) override
    {
        return AddHandler(IsClosed(), m_KeyDown, Handler, Token);
    }

    STDMETHODIMP remove_KeyDown(_In_ EventRegistrationToken Token) override { return RemoveHandler(IsClosed(), m_KeyDown, Token); }

    STDMETHODIMP
    add_KeyUp(
        _In_ IKeyHandler *Handler,
        _Out_ EventRegistrationToken *Token) override
    {
        return AddHandler(IsClosed(), m_KeyUp, Handler, Token);
    }

    STDMETHODIMP remove_KeyUp(_In_ EventRegistrationToken Token) override { return RemoveHandler(IsClosed(), m_KeyUp, Token); }

    STDMETHODIMP
    add_SysKeyDown(
        _In_ IKeyHandler *Handler,
        _Out_ EventRegistrationToken *Token) override
    {
        return AddHandler(IsClosed(), m_SysKeyDown, Handler, Token);
    }

    STDMETHODIMP remove_SysKeyDown(_In_ EventRegistrationToken Token) override { return RemoveHandler(IsClosed(), m_SysKeyDown, Token); }

    STDMETHODIMP
    add_SysKeyUp(
        _In_ IKeyHandler *Handler,
        _Out_ EventRegistrationToken *Token) override
    {
        return AddHandler(IsClosed(), m_SysKeyUp, Handler, Token);
    }

    STDMETHODIMP remove_SysKeyUp(_In_ EventRegistrationToken Token) override { return RemoveHandler(IsClosed(), m_SysKeyUp, Token); }

    STDMETHODIMP
    add_ContextMenuKey(
        _In_ IUnknown *Handler,
        _Out_ EventRegistrationToken *Token) override
    {
        UNREFERENCED_PARAMETER(Handler);
        if (Token)
            Token->value = 0;
        return E_NOTIMPL;
    }

    STDMETHODIMP
    remove_ContextMenuKey(
        _In_ EventRegistrationToken Token) override
    {
        UNREFERENCED_PARAMETER(Token);
        return E_NOTIMPL;
    }

    bool
    WindowMessage(
        _Inout_ DeliveryMessage *Message) noexcept
    {
        if (IsClosed() || Message->Message < WM_KEYFIRST || Message->Message > WM_SYSDEADCHAR)
            return false;

        if (!m_Accelerator.Empty())
        {
            MSG Key = {};
            Key.hwnd = Message->Window;
            Key.message = Message->Message;
            Key.wParam = Message->WParam;
            Key.lParam = Message->LParam;
            Key.time = GetMessageTime();
            const DWORD Position = GetMessagePos();
            Key.pt = { (SHORT)LOWORD(Position), (SHORT)HIWORD(Position) };
            if (Raise<rt::input::AcceleratorKeyEventArgs>(m_Accelerator, Key))
                return true;
            if (IsClosed())
                return false;
        }

        const UINT32 Code = (UINT32)Message->WParam;
        switch (Message->Message)
        {
            case WM_CHAR:
                return Raise<rt::input::CharacterReceivedEventArgs>(m_Character, Code, Message->LParam);
            case WM_KEYDOWN:
                return Raise<rt::input::KeyEventArgs>(m_KeyDown, Code, Message->LParam, FALSE);
            case WM_KEYUP:
                return Raise<rt::input::KeyEventArgs>(m_KeyUp, Code, Message->LParam, FALSE);
            case WM_SYSKEYDOWN:
                return Raise<rt::input::KeyEventArgs>(m_SysKeyDown, Code, Message->LParam, TRUE);
            case WM_SYSKEYUP:
                return Raise<rt::input::KeyEventArgs>(m_SysKeyUp, Code, Message->LParam, TRUE);
            default:
                return false;
        }
    }

private:
    template <class Args, class Handler, class... Values>
    bool
    Raise(
        _Inout_ rt::EventSource<Handler> &Event,
        _In_ const Values &... Parameters) noexcept
    {
        if (Event.Empty())
            return false;
        rt::ComPtr<Args> Arguments = rt::Make<Args>(Parameters...);
        if (!Arguments)
            return false;
        Event.Invoke(Identity(), Arguments->Identity());
        boolean Handled = FALSE;
        Arguments->get_Handled(&Handled);
        return Handled != FALSE;
    }

    rt::EventSource<IAcceleratorKeyHandler> m_Accelerator;
    rt::EventSource<ICharacterHandler> m_Character;
    rt::EventSource<IKeyHandler> m_KeyDown;
    rt::EventSource<IKeyHandler> m_KeyUp;
    rt::EventSource<IKeyHandler> m_SysKeyDown;
    rt::EventSource<IKeyHandler> m_SysKeyUp;
};

/* Windows.UI.Internal.Input.FocusController: keyboard focus of the site window */
class FocusController final : public rt::Object<FocusController, IFocusController, ClosablePart<FocusController>, WindowWatchPart<FocusController>>,
                              public SiteLink<FocusController>
{
public:
    static const wchar_t *ClassName() noexcept { return L"Windows.UI.Internal.Input.FocusController"; }

    STDMETHODIMP
    TrySetFocus(
        _Out_ boolean *Result) override
    {
        if (!Result)
            return E_POINTER;
        *Result = FALSE;
        if (IsClosed())
            return ClosedError();

        HWND Window = SiteWindow();
        if (Window)
        {
            ::SetFocus(Window);
            *Result = GetFocus() == Window;
        }
        return S_OK;
    }

    STDMETHODIMP
    get_HasFocus(
        _Out_ boolean *Value) override
    {
        if (!Value)
            return E_POINTER;
        *Value = FALSE;
        if (IsClosed())
            return ClosedError();

        HWND Window = SiteWindow();
        *Value = Window && GetFocus() == Window;
        return S_OK;
    }
};

/* Windows.UI.Internal.Input.PointerCursorController */
class CursorController final
    : public rt::Object<CursorController, IPointerCursorController, ClosablePart<CursorController>, WindowWatchPart<CursorController>>,
      public SiteLink<CursorController>
{
public:
    static const wchar_t *ClassName() noexcept { return L"Windows.UI.Internal.Input.PointerCursorController"; }

    /* The screen position in the logical pixels of the window under the pointer */
    STDMETHODIMP
    get_Position(
        _Out_ wf::Point *Value) override
    {
        POINT Physical = {};

        if (!Value)
            return E_POINTER;
        Value->X = 0;
        Value->Y = 0;
        if (IsClosed())
            return ClosedError();
        if (!GetCursorPos(&Physical))
            return S_OK;

        UINT Dpi = USER_DEFAULT_SCREEN_DPI;
        auto DpiForWindow = reinterpret_cast<PFN_GET_DPI_FOR_WINDOW>(UserExport("GetDpiForWindow"));
        HWND Under = WindowFromPoint(Physical);
        if (DpiForWindow && Under)
        {
            UINT WindowDpi = DpiForWindow(Under);
            if (WindowDpi)
                Dpi = WindowDpi;
        }
        Value->X = (FLOAT)Physical.x * USER_DEFAULT_SCREEN_DPI / Dpi;
        Value->Y = (FLOAT)Physical.y * USER_DEFAULT_SCREEN_DPI / Dpi;
        return S_OK;
    }

    STDMETHODIMP
    get_Cursor(
        _Outptr_result_maybenull_ IInspectable **Value) override
    {
        if (!Value)
            return E_POINTER;
        *Value = nullptr;
        if (IsClosed())
            return ClosedError();

        std::scoped_lock Guard(m_Lock);
        *Value = rt::ComPtr<IInspectable>(m_Cursor).Detach();
        return S_OK;
    }

    /* The cursor is shown at once and kept; no cursor hides it */
    STDMETHODIMP
    put_Cursor(
        _In_opt_ IInspectable *Value) override
    {
        rt::ComPtr<ICursorHandle> Handle;
        HRESULT Status = S_OK;

        if (IsClosed())
            return ClosedError();

        if (Value)
        {
            HCURSOR Cursor = nullptr;

            if (FAILED(Value->QueryInterface(__uuidof(ICursorHandle), Handle.PutVoid())))
                RoFailFastWithErrorContext(E_NOINTERFACE);
            Handle->GetHandle(&Cursor);
            if (Cursor)
                SetCursor(Cursor);
            else
                Status = E_INVALIDARG;
        }
        else
        {
            SetCursor(nullptr);
        }

        std::scoped_lock Guard(m_Lock);
        m_Cursor = Value;
        return Status;
    }

private:
    std::mutex m_Lock;
    rt::ComPtr<IInspectable> m_Cursor;
};

/* Windows.UI.Internal.Input.MouseCapture: mouse capture of the site window */
class MouseCapture final : public rt::Object<MouseCapture, IMouseCapture, ClosablePart<MouseCapture>, WindowWatchPart<MouseCapture>>,
                           public SiteLink<MouseCapture>
{
public:
    static const wchar_t *ClassName() noexcept { return L"Windows.UI.Internal.Input.MouseCapture"; }

    /* A site without a window has nothing to capture for, which counts as success */
    STDMETHODIMP
    TrySetCapture(
        _Out_ boolean *Result) override
    {
        if (!Result)
            return E_POINTER;
        *Result = FALSE;
        if (IsClosed())
            return ClosedError();

        HWND Window = SiteWindow();
        *Result = TRUE;
        if (Window)
        {
            SetCapture(Window);
            *Result = GetCapture() == Window;
        }
        return S_OK;
    }

    STDMETHODIMP
    TryReleaseCapture(
        _Out_ boolean *Result) override
    {
        if (!Result)
            return E_POINTER;
        *Result = FALSE;
        if (IsClosed())
            return ClosedError();

        ReleaseCapture();
        *Result = TRUE;
        return S_OK;
    }

    STDMETHODIMP
    get_HasCapture(
        _Out_ boolean *Value) override
    {
        if (!Value)
            return E_POINTER;
        *Value = FALSE;
        if (IsClosed())
            return ClosedError();

        HWND Window = SiteWindow();
        *Value = Window && GetCapture() == Window;
        return S_OK;
    }
};

/*
 * Windows.UI.Internal.Input.TouchHitTestingProvider. The site window takes touch hit testing
 * messages while anyone listens; requests are not raised yet.
 */
class TouchHitTesting final
    : public rt::Object<TouchHitTesting, ITouchHitTestingProvider, ClosablePart<TouchHitTesting>, WindowWatchPart<TouchHitTesting>>,
      public SiteLink<TouchHitTesting>
{
public:
    static const wchar_t *ClassName() noexcept { return L"Windows.UI.Internal.Input.TouchHitTestingProvider"; }

    STDMETHODIMP
    add_TouchHitTestRequested(
        _In_ ITouchHitTestHandler *Handler,
        _Out_ EventRegistrationToken *Token) override
    {
        if (!Token)
            return E_POINTER;
        Token->value = 0;
        if (IsClosed())
            return ClosedError();

        if (m_Requested.Empty())
        {
            HRESULT Status = Register(SiteWindow(), TRUE);
            if (FAILED(Status))
                return Status;
        }
        return m_Requested.Add(Handler, Token);
    }

    STDMETHODIMP
    remove_TouchHitTestRequested(
        _In_ EventRegistrationToken Token) override
    {
        if (IsClosed())
            return ClosedError();

        HRESULT Status = m_Requested.Remove(Token);
        if (m_Requested.Empty())
            Status = Register(SiteWindow(), FALSE);
        return Status;
    }

    void
    HwndUpdated(
        _In_opt_ HWND Window) noexcept
    {
        SiteLink<TouchHitTesting>::HwndUpdated(Window);
        if (!m_Requested.Empty())
            Register(Window, TRUE);
    }

private:
    /* Without the user32 export there is no touch hit testing to take part in */
    static HRESULT
    Register(
        _In_opt_ HWND Window,
        _In_ ULONG Value) noexcept
    {
        auto RegisterWindow = reinterpret_cast<PFN_REGISTER_TOUCH_HIT_TESTING_WINDOW>(UserExport("RegisterTouchHitTestingWindow"));

        if (!Window || !RegisterWindow)
            return S_OK;
        if (!RegisterWindow(Window, Value))
            return LastErrorResult();
        return S_OK;
    }

    rt::EventSource<ITouchHitTestHandler> m_Requested;
};

class FocusChangedArgs final : public rt::Object<FocusChangedArgs, IFocusChangedArgs>
{
public:
    static const wchar_t *ClassName() noexcept { return L"Windows.UI.Internal.Input.FocusChangedEventArgs"; }

    explicit FocusChangedArgs(
        _In_ INT32 Direction) noexcept : m_Direction(Direction)
    {
    }

    STDMETHODIMP
    get_Direction(
        _Out_ INT32 *Value) override
    {
        if (!Value)
            return E_POINTER;
        *Value = m_Direction;
        return S_OK;
    }

private:
    const INT32 m_Direction;
};

/* Windows.UI.Internal.Input.FocusObserver: raises focus changes of the site window and never handles them */
class FocusObserver final
    : public rt::Object<FocusObserver, IFocusObserver, ClosablePart<FocusObserver>, WindowWatchPart<FocusObserver>, MessageTargetPart<FocusObserver>>,
      public SiteLink<FocusObserver>
{
public:
    static const wchar_t *ClassName() noexcept { return L"Windows.UI.Internal.Input.FocusObserver"; }

    STDMETHODIMP
    get_HasFocus(
        _Out_ boolean *Value) override
    {
        if (!Value)
            return E_POINTER;
        *Value = FALSE;
        if (IsClosed())
            return ClosedError();

        HWND Window = SiteWindow();
        *Value = Window && GetFocus() == Window;
        return S_OK;
    }

    STDMETHODIMP
    add_GotFocus(
        _In_ IFocusChangedHandler *Handler,
        _Out_ EventRegistrationToken *Token) override
    {
        return AddHandler(IsClosed(), m_Got, Handler, Token);
    }

    STDMETHODIMP remove_GotFocus(_In_ EventRegistrationToken Token) override { return RemoveHandler(IsClosed(), m_Got, Token); }

    STDMETHODIMP
    add_LostFocus(
        _In_ IFocusChangedHandler *Handler,
        _Out_ EventRegistrationToken *Token) override
    {
        return AddHandler(IsClosed(), m_Lost, Handler, Token);
    }

    STDMETHODIMP remove_LostFocus(_In_ EventRegistrationToken Token) override { return RemoveHandler(IsClosed(), m_Lost, Token); }

    /* The direction focus came or went in rides in the focus message's lParam */
    bool
    WindowMessage(
        _Inout_ DeliveryMessage *Message) noexcept
    {
        if (IsClosed())
            return false;
        if (Message->Message == WM_SETFOCUS)
            Raise(m_Got, (INT32)Message->LParam);
        else if (Message->Message == WM_KILLFOCUS)
            Raise(m_Lost, (INT32)Message->LParam);
        return false;
    }

private:
    void
    Raise(
        _Inout_ rt::EventSource<IFocusChangedHandler> &Source,
        _In_ INT32 Direction) noexcept
    {
        if (Source.Empty())
            return;

        rt::ComPtr<FocusChangedArgs> Args = rt::Make<FocusChangedArgs>(Direction);
        if (!Args)
            RoFailFastWithErrorContext(E_OUTOFMEMORY);
        Source.Invoke(static_cast<IFocusObserver *>(this), static_cast<IFocusChangedArgs *>(Args.Get()));
    }

    rt::EventSource<IFocusChangedHandler> m_Got;
    rt::EventSource<IFocusChangedHandler> m_Lost;
};

template <class Derived>
class HitTestSourcePart : public IManipulationHitTestSource
{
public:
    using RtInterface = IManipulationHitTestSource;

    STDMETHODIMP
    add_DirectManipulationHitTest(
        _In_ IHitTestHandler *Handler,
        _Out_ EventRegistrationToken *Token) override
    {
        return static_cast<Derived *>(this)->AddHitTest(Handler, Token);
    }

    STDMETHODIMP
    remove_DirectManipulationHitTest(
        _In_ EventRegistrationToken Token) override
    {
        return static_cast<Derived *>(this)->RemoveHitTest(Token);
    }
};

/* Windows.UI.Internal.Input.PointerInputObserver; pointer events are not raised yet */
class PointerObserver final
    : public rt::Object<PointerObserver, IPointerInputObserver, ClosablePart<PointerObserver>, WindowWatchPart<PointerObserver>,
                        HitTestSourcePart<PointerObserver>>,
      public SiteLink<PointerObserver>
{
public:
    static const wchar_t *ClassName() noexcept { return L"Windows.UI.Internal.Input.PointerInputObserver"; }

    STDMETHODIMP add_PointerCaptureLost(_In_ IPointerHandler *Handler, _Out_ EventRegistrationToken *Token) override { return Add(CaptureLost, Handler, Token); }
    STDMETHODIMP remove_PointerCaptureLost(_In_ EventRegistrationToken Token) override { return Remove(CaptureLost, Token); }
    STDMETHODIMP add_PointerEntered(_In_ IPointerHandler *Handler, _Out_ EventRegistrationToken *Token) override { return Add(Entered, Handler, Token); }
    STDMETHODIMP remove_PointerEntered(_In_ EventRegistrationToken Token) override { return Remove(Entered, Token); }
    STDMETHODIMP add_PointerExited(_In_ IPointerHandler *Handler, _Out_ EventRegistrationToken *Token) override { return Add(Exited, Handler, Token); }
    STDMETHODIMP remove_PointerExited(_In_ EventRegistrationToken Token) override { return Remove(Exited, Token); }
    STDMETHODIMP add_PointerMoved(_In_ IPointerHandler *Handler, _Out_ EventRegistrationToken *Token) override { return Add(Moved, Handler, Token); }
    STDMETHODIMP remove_PointerMoved(_In_ EventRegistrationToken Token) override { return Remove(Moved, Token); }
    STDMETHODIMP add_PointerPressed(_In_ IPointerHandler *Handler, _Out_ EventRegistrationToken *Token) override { return Add(Pressed, Handler, Token); }
    STDMETHODIMP remove_PointerPressed(_In_ EventRegistrationToken Token) override { return Remove(Pressed, Token); }
    STDMETHODIMP add_PointerReleased(_In_ IPointerHandler *Handler, _Out_ EventRegistrationToken *Token) override { return Add(Released, Handler, Token); }
    STDMETHODIMP remove_PointerReleased(_In_ EventRegistrationToken Token) override { return Remove(Released, Token); }
    STDMETHODIMP add_PointerRoutedAway(_In_ IPointerHandler *Handler, _Out_ EventRegistrationToken *Token) override { return Add(RoutedAway, Handler, Token); }
    STDMETHODIMP remove_PointerRoutedAway(_In_ EventRegistrationToken Token) override { return Remove(RoutedAway, Token); }
    STDMETHODIMP add_PointerRoutedReleased(_In_ IPointerHandler *Handler, _Out_ EventRegistrationToken *Token) override { return Add(RoutedReleased, Handler, Token); }
    STDMETHODIMP remove_PointerRoutedReleased(_In_ EventRegistrationToken Token) override { return Remove(RoutedReleased, Token); }
    STDMETHODIMP add_PointerRoutedTo(_In_ IPointerHandler *Handler, _Out_ EventRegistrationToken *Token) override { return Add(RoutedTo, Handler, Token); }
    STDMETHODIMP remove_PointerRoutedTo(_In_ EventRegistrationToken Token) override { return Remove(RoutedTo, Token); }
    STDMETHODIMP add_PointerWheelChanged(_In_ IPointerHandler *Handler, _Out_ EventRegistrationToken *Token) override { return Add(WheelChanged, Handler, Token); }
    STDMETHODIMP remove_PointerWheelChanged(_In_ EventRegistrationToken Token) override { return Remove(WheelChanged, Token); }

    HRESULT
    AddHitTest(
        _In_ IHitTestHandler *Handler,
        _Out_ EventRegistrationToken *Token) noexcept
    {
        return AddHandler(IsClosed(), m_HitTest, Handler, Token);
    }

    HRESULT RemoveHitTest(_In_ EventRegistrationToken Token) noexcept { return RemoveHandler(IsClosed(), m_HitTest, Token); }

private:
    enum PointerEvent
    {
        CaptureLost,
        Entered,
        Exited,
        Moved,
        Pressed,
        Released,
        RoutedAway,
        RoutedReleased,
        RoutedTo,
        WheelChanged,
        PointerEventCount
    };

    HRESULT
    Add(
        _In_ PointerEvent Event,
        _In_ IPointerHandler *Handler,
        _Out_ EventRegistrationToken *Token) noexcept
    {
        return AddHandler(IsClosed(), m_Events[Event], Handler, Token);
    }

    HRESULT
    Remove(
        _In_ PointerEvent Event,
        _In_ EventRegistrationToken Token) noexcept
    {
        return RemoveHandler(IsClosed(), m_Events[Event], Token);
    }

    rt::EventSource<IPointerHandler> m_Events[PointerEventCount];
    rt::EventSource<IHitTestHandler> m_HitTest;
};

template <class Derived>
class WindowSourcePart : public ICoreInputWindowSource
{
public:
    using RtInterface = ICoreInputWindowSource;
    static constexpr bool RtCloaked = true;

    STDMETHODIMP
    get_WindowHandle(
        _Out_ HWND *Value) override
    {
        if (!Value)
            return E_POINTER;
        *Value = nullptr;
        if (static_cast<Derived *>(this)->IsClosed())
            return RO_E_CLOSED;
        *Value = static_cast<Derived *>(this)->SiteWindow();
        return S_OK;
    }
};

/* The site windows of this module have no input handle of their own */
template <class Derived>
class HandleSourcePart : public ICoreInputHandleSource
{
public:
    using RtInterface = ICoreInputHandleSource;
    static constexpr bool RtCloaked = true;

    STDMETHODIMP
    get_InputHandle(
        _Outptr_result_maybenull_ PVOID *Value) override
    {
        if (!Value)
            return E_POINTER;
        *Value = nullptr;
        return static_cast<Derived *>(this)->IsClosed() ? ClosedError() : S_OK;
    }

    STDMETHODIMP
    DetachInputHandle(
        _Outptr_result_maybenull_ PVOID *Value) override
    {
        if (!Value)
            return E_POINTER;
        *Value = nullptr;
        return static_cast<Derived *>(this)->IsClosed() ? ClosedError() : S_OK;
    }
};

/* Windows.UI.Internal.Input.InputDropTarget: the core input the drag and drop manager of the site window is found by */
class DropTarget final : public rt::Object<DropTarget, IInputDropTarget, ClosablePart<DropTarget>, WindowWatchPart<DropTarget>,
                                           WindowSourcePart<DropTarget>, HandleSourcePart<DropTarget>>,
                         public SiteLink<DropTarget>
{
public:
    static const wchar_t *ClassName() noexcept { return L"Windows.UI.Internal.Input.InputDropTarget"; }

    STDMETHODIMP
    get_Id(
        _Out_ UINT64 *Value) override
    {
        if (!Value)
            return E_POINTER;
        *Value = 0;
        if (IsClosed())
            return ClosedError();

        std::scoped_lock Guard(m_Lock);
        *Value = m_Id;
        return S_OK;
    }

    STDMETHODIMP
    put_Id(
        _In_ UINT64 Value) override
    {
        if (IsClosed())
            return ClosedError();

        std::scoped_lock Guard(m_Lock);
        m_Id = Value;
        return S_OK;
    }

    STDMETHODIMP
    get_Type(
        _Out_ GUID *Value) override
    {
        if (!Value)
            return E_POINTER;
        *Value = {};
        if (IsClosed())
            return ClosedError();

        std::scoped_lock Guard(m_Lock);
        *Value = m_Type;
        return S_OK;
    }

    STDMETHODIMP
    put_Type(
        _In_ GUID Value) override
    {
        if (IsClosed())
            return ClosedError();

        std::scoped_lock Guard(m_Lock);
        m_Type = Value;
        return S_OK;
    }

    STDMETHODIMP
    get_Context(
        _Outptr_result_maybenull_ IInspectable **Value) override
    {
        if (!Value)
            return E_POINTER;
        *Value = nullptr;
        if (IsClosed())
            return ClosedError();

        std::scoped_lock Guard(m_Lock);
        *Value = rt::ComPtr<IInspectable>(m_Context).Detach();
        return S_OK;
    }

    STDMETHODIMP
    put_Context(
        _In_opt_ IInspectable *Value) override
    {
        if (IsClosed())
            return ClosedError();

        std::scoped_lock Guard(m_Lock);
        m_Context = Value;
        return S_OK;
    }

private:
    std::mutex m_Lock;
    UINT64 m_Id = 0;
    GUID m_Type = {};
    rt::ComPtr<IInspectable> m_Context;
};

class ActivationChangedArgs final : public rt::Object<ActivationChangedArgs, IActivationChangedArgs>
{
public:
    static const wchar_t *ClassName() noexcept { return L"Windows.UI.Input.InputActivationListenerActivationChangedEventArgs"; }

    explicit ActivationChangedArgs(
        _In_ INT32 State) noexcept : m_State(State)
    {
    }

    STDMETHODIMP
    get_State(
        _Out_ INT32 *Value) override
    {
        if (!Value)
            return E_POINTER;
        *Value = m_State;
        return S_OK;
    }

private:
    const INT32 m_State;
};

/*
 * Windows.UI.Input.InputActivationListener made by InputActivationListenerPartner. The site
 * window is active in the foreground when its root window is the foreground window.
 */
class ActivationListener final : public rt::Object<ActivationListener, IInputActivationListener, ClosablePart<ActivationListener>,
                                                   WindowWatchPart<ActivationListener>, MessageTargetPart<ActivationListener>>,
                                 public SiteLink<ActivationListener>
{
public:
    static const wchar_t *ClassName() noexcept { return L"Windows.UI.Input.InputActivationListener"; }

    HRESULT
    Start(
        _In_ ISitePrivate *Site) noexcept
    {
        HRESULT Status = AttachTo(Site);
        if (FAILED(Status))
            return Status;

        std::scoped_lock Guard(m_Lock);
        m_State = StateOf(SiteWindow());
        return S_OK;
    }

    STDMETHODIMP
    get_State(
        _Out_ INT32 *Value) override
    {
        if (!Value)
            return E_POINTER;
        *Value = 0;
        if (IsClosed())
            return ClosedError();

        std::scoped_lock Guard(m_Lock);
        *Value = m_State;
        return S_OK;
    }

    STDMETHODIMP
    add_InputActivationChanged(
        _In_ IActivationChangedHandler *Handler,
        _Out_ EventRegistrationToken *Token) override
    {
        return AddHandler(IsClosed(), m_Changed, Handler, Token);
    }

    STDMETHODIMP
    remove_InputActivationChanged(
        _In_ EventRegistrationToken Token) override
    {
        return RemoveHandler(IsClosed(), m_Changed, Token);
    }

    void
    HwndUpdated(
        _In_opt_ HWND Window) noexcept
    {
        const INT32 State = StateOf(Window);
        bool Changed;

        SiteLink<ActivationListener>::HwndUpdated(Window);
        {
            std::scoped_lock Guard(m_Lock);
            Changed = m_State != State;
            m_State = State;
        }
        if (Changed)
            Raise(State);
    }

    /* Activation is handled when a listener moved the focus while the window became active */
    bool
    WindowMessage(
        _Inout_ DeliveryMessage *Message) noexcept
    {
        if (IsClosed())
            return false;
        if (Message->Message != WM_ACTIVATE && Message->Message != IH_WM_ISLAND_FORWARD)
            return false;

        const bool Active = LOWORD(Message->WParam) != WA_INACTIVE;
        const INT32 State = Active ? IH_ACTIVATION_FOREGROUND : IH_ACTIVATION_DEACTIVATED;
        {
            std::scoped_lock Guard(m_Lock);
            m_State = State;
        }
        if (m_Changed.Empty())
            return false;

        HWND Before = GetFocus();
        Raise(State);
        return Active && Before != GetFocus();
    }

private:
    static INT32
    StateOf(
        _In_opt_ HWND Window) noexcept
    {
        return GetAncestor(Window, GA_ROOT) == GetForegroundWindow() ? IH_ACTIVATION_FOREGROUND : IH_ACTIVATION_DEACTIVATED;
    }

    void
    Raise(
        _In_ INT32 State) noexcept
    {
        if (m_Changed.Empty())
            return;

        rt::ComPtr<ActivationChangedArgs> Args = rt::Make<ActivationChangedArgs>(State);
        if (!Args)
            RoFailFastWithErrorContext(E_OUTOFMEMORY);
        m_Changed.Invoke(static_cast<IInputActivationListener *>(this), static_cast<IActivationChangedArgs *>(Args.Get()));
    }

    std::mutex m_Lock;
    INT32 m_State = IH_ACTIVATION_DEACTIVATED;
    rt::EventSource<IActivationChangedHandler> m_Changed;
};

template <class Interface>
BOOLEAN
CALLBACK
FindAttachedVisitor(
    _In_ IUnknown *Object,
    _In_opt_ PVOID Context)
{
    return SUCCEEDED(Object->QueryInterface(__uuidof(Interface), static_cast<void **>(Context)));
}

/* Shared objects are made once per site; the others are made new each time */
template <class Made, class Interface, bool Shared>
HRESULT
ObjectForSite(
    _In_opt_ IInputSite *Site,
    _Outptr_ Interface **Result) noexcept
{
    rt::ComPtr<ISitePrivate> Private;

    if (!Result)
        return E_POINTER;
    *Result = nullptr;
    if (!Site)
        return E_INVALIDARG;
    if (FAILED(Site->QueryInterface(__uuidof(ISitePrivate), Private.PutVoid())))
        RoFailFastWithErrorContext(E_NOINTERFACE);

    if constexpr (Shared)
    {
        Private->ForEachAttachedObject(FindAttachedVisitor<Interface>, Result);
        if (*Result)
            return S_OK;
    }

    rt::ComPtr<Made> Object = rt::Make<Made>();
    if (!Object)
        return E_OUTOFMEMORY;

    HRESULT Status;
    if constexpr (requires(Made &Self) { Self.Start(Private.Get()); })
        Status = Object->Start(Private.Get());
    else
        Status = Object->AttachTo(Private.Get());
    if (FAILED(Status))
        return Status;
    return rt::MakeAs<Interface>(Object.Detach(), Result);
}

template <class Statics, class Made, class Interface, bool Shared>
class SiteObjectFactory final : public rt::ActivationFactory<SiteObjectFactory<Statics, Made, Interface, Shared>, Statics>
{
public:
    static const wchar_t *ClassName() noexcept { return Made::ClassName(); }

    STDMETHODIMP
    ForSite(
        _In_ IInputSite *Site,
        _Outptr_ Interface **Result) override
    {
        return ObjectForSite<Made, Interface, Shared>(Site, Result);
    }
};

}

HRESULT
IhCreateKeyboardInputStatics(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<SiteObjectFactory<IKeyboardInputStatics, KeyboardInput, IKeyboardInput, true>>(Factory);
}

HRESULT
IhCreateFocusControllerStatics(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<SiteObjectFactory<IFocusControllerStatics, FocusController, IFocusController, true>>(Factory);
}

HRESULT
IhCreateCursorControllerStatics(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<SiteObjectFactory<IPointerCursorControllerStatics, CursorController, IPointerCursorController, true>>(Factory);
}

HRESULT
IhCreateMouseCaptureStatics(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<SiteObjectFactory<IMouseCaptureStatics, MouseCapture, IMouseCapture, true>>(Factory);
}

HRESULT
IhCreateTouchHitTestingStatics(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<SiteObjectFactory<ITouchHitTestingProviderStatics, TouchHitTesting, ITouchHitTestingProvider, true>>(Factory);
}

HRESULT
IhCreateFocusObserverStatics(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<SiteObjectFactory<IFocusObserverStatics, FocusObserver, IFocusObserver, false>>(Factory);
}

HRESULT
IhCreatePointerObserverStatics(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<SiteObjectFactory<IPointerInputObserverStatics, PointerObserver, IPointerInputObserver, false>>(Factory);
}

HRESULT
IhCreateDropTargetStatics(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<SiteObjectFactory<IInputDropTargetStatics, DropTarget, IInputDropTarget, true>>(Factory);
}

HRESULT
IhCreateActivationListenerStatics(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<SiteObjectFactory<IActivationListenerPartnerStatics, ActivationListener, IInspectable, false>>(Factory);
}
