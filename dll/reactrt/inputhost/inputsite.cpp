/*
 * PROJECT:     ReactOS InputHost
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Input sites of composition island sites and islands
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "inputsite.hpp"

#include <corewindow.h>
#include <uiautomation.h>

#include <mutex>
#include <new>
#include <vector>

extern "C" IMAGE_DOS_HEADER __ImageBase;

/* Composition input sink system calls, in win32u */
extern "C"
{
LONG NTAPI NtCreateCompositionInputSink(_In_ PVOID Description, _Out_ PHANDLE Sink);
LONG NTAPI NtCloseCompositionInputSink(_In_ HANDLE Sink);
LONG NTAPI NtQueryCompositionInputSinkLuid(_In_ HANDLE Sink, _Out_ PLUID Id);
}

namespace
{

/* The parts of the composition interfaces an input site calls; the other slots are never used */
struct __declspec(uuid("384042b0-af7b-5f78-b391-cc5d30a35b36")) __declspec(novtable) IVisualSiteSlots : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE Slot6() = 0;
    virtual HRESULT STDMETHODCALLTYPE Slot7() = 0;
    virtual HRESULT STDMETHODCALLTYPE Slot8() = 0;
    virtual HRESULT STDMETHODCALLTYPE Slot9() = 0;
    virtual HRESULT STDMETHODCALLTYPE Slot10() = 0;
    virtual HRESULT STDMETHODCALLTYPE get_SiteVisual(_Outptr_ IInspectable **Value) = 0;
};

struct __declspec(uuid("9f40e6a8-1040-54e9-a3bc-ccedfeb9e851")) __declspec(novtable) IVisualTreeIslandSlots : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_ContentVisual(_Outptr_ IInspectable **Value) = 0;
};

/* What an island offers its input site for UI Automation */
struct __declspec(uuid("26b79665-54be-4aec-b1b7-c18403ce36ae")) __declspec(novtable) IIslandPartnerSlots : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE GetAutomationProvider(_Outptr_result_maybenull_ IInspectable **Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetIdAsGuid(_Out_ GUID *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetAutomationHostProvider(_In_opt_ IInspectable *Value) = 0;
};

struct __declspec(uuid("92179cc0-ae1f-48bc-a354-8f7a8800f2fb")) __declspec(novtable) IVisualInternalSlots : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE Slot6() = 0;
    virtual HRESULT STDMETHODCALLTYPE Slot7() = 0;
    virtual HRESULT STDMETHODCALLTYPE Slot8() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetInputSinkHandle(_Out_ INT64 *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetInputSinkHandle(_In_ INT64 Value) = 0;
};

/* How an island site's input site is tied to its window; passed by value */
struct InputSiteConfig
{
    UINT64 Window;
    UINT32 ViewId;
    BOOLEAN Subclass;
};

struct __declspec(uuid("73f80911-7a51-5b0f-906b-f6402ea6c3cb")) __declspec(novtable) IInputSiteStatics : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE GetForVisual(_In_opt_ IInspectable *Visual, _Outptr_ IInputSite **Result) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetForHwnd(_In_ UINT64 Window, _Outptr_ IInputSite **Result) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetForCoreWindow(_In_opt_ IInspectable *Window, _Outptr_ IInputSite **Result) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetForCoreComponentInputSource(_In_opt_ IInspectable *Source, _Outptr_ IInputSite **Result) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetForCoreIndependentInputSource(_In_opt_ IInspectable *Source, _Outptr_ IInputSite **Result) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetForCurrentProcess(_Outptr_ IInputSite **Result) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateForIslandSite(_In_ IInspectable *Site, _In_ InputSiteConfig Config, _Outptr_ IInputSite **Result) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetOrCreateForIsland(_In_ IInspectable *Island, _Outptr_ IInputSite **Result) = 0;
    virtual HRESULT STDMETHODCALLTYPE ConnectIsland(_In_ IInputSite *SiteInput, _In_ IInputSite *IslandInput) = 0;
    virtual HRESULT STDMETHODCALLTYPE ConnectIslandToCoreWindow(_In_opt_ IInspectable *Window, _In_ IInputSite *IslandInput, _Out_ UINT64 *Cookie) = 0;
};

/* The island site side, told when an island's input site is connected to it */
struct __declspec(uuid("0a500179-d56d-4198-84eb-bc83ad4a6a7f")) __declspec(novtable) IIslandSiteInputPrivate : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE ConnectIsland_Callback(_In_ IInputSite *IslandInput) = 0;
    virtual IInputSite *STDMETHODCALLTYPE GetConnected() = 0;
};

/* The island side: its visual, its input window and the island site it is connected to */
struct __declspec(uuid("5426d980-dc93-430b-908d-3252736efab6")) __declspec(novtable) IIslandInputPrivate : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE AssociateVisual(_In_opt_ IInspectable *Visual) = 0;
    virtual bool STDMETHODCALLTYPE IsAssociatedVisual(_In_opt_ IInspectable *Visual) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetAssociatedVisual(_Outptr_result_maybenull_ IInspectable **Visual) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateInputWindow_Callback(_In_ HWND Parent, _In_ UINT ViewId) = 0;
    virtual void STDMETHODCALLTYPE ConnectIslandSite(_In_ IInputSite *SiteInput) = 0;
    virtual IInputSite *STDMETHODCALLTYPE GetConnected() = 0;
};

/* What the island's content asks its input site about the input window */
struct __declspec(uuid("4540a4c7-251e-43d2-9533-135ba841872d")) __declspec(novtable) IIslandInputWindowInterop : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetWindowId(_Out_ UINT64 *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetViewInstanceId(_Out_ UINT *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetWindowHandle(_Out_ HWND *Value) = 0;
};

/* What the window hosting an island site forwards; system components only */
struct __declspec(uuid("2fa55138-c366-4152-bc84-b2741a728602")) __declspec(novtable) IIslandSiteWindowSink : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE SetFocus(_Out_ boolean *Handled) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetUIASize(_In_ INT32 Width, _In_ INT32 Height) = 0;
};

/* Windows.UI.Core.IInputSiteProvider, on CoreWindow and the core input sources */
struct __declspec(uuid("1df5e153-44f3-4410-be24-0cb10cf07e0c")) __declspec(novtable) IInputSiteProvider : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_InputSite(_Outptr_ IInputSite **Value) = 0;
};

struct __declspec(uuid("3554ad8a-b7f2-5cb4-8099-ad023b3c0c99")) __declspec(novtable) IWindowsMessageDelivery : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_WindowId(_Out_ UINT64 *Value) = 0;
};

struct __declspec(uuid("51344833-a92f-5989-87ed-e1282500d7c8")) __declspec(novtable) IWindowsMessageDeliveryStatics : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE CreateForInputSite(_In_ IInputSite *Site, _In_ UINT64 WindowId, _In_ INT32 Type, _Outptr_ IWindowsMessageDelivery **Result) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryGetForInputSite(_In_ IInputSite *Site, _Outptr_result_maybenull_ IWindowsMessageDelivery **Result) = 0;
};

const IID IID_RawElementSimple = { 0xd6dd68d1, 0x86fd, 0x4332, { 0x86, 0x66, 0x9a, 0xbe, 0xde, 0xa2, 0xd2, 0x4c } };

/* Devices an input sink takes, as Windows.UI.Core.CoreInputDeviceTypes */
#define IH_DEVICE_TOUCH 0x1
#define IH_DEVICE_PEN   0x2
#define IH_DEVICE_MOUSE 0x4
#define IH_DEVICE_ALL   (IH_DEVICE_TOUCH | IH_DEVICE_PEN | IH_DEVICE_MOUSE)

/* Delivery kinds of an input sink target */
#define IH_TARGET_SESSION 0
#define IH_TARGET_WINDOW  2

/* How a site id is to be read */
enum SiteSpace : UINT32
{
    SiteSpaceSink = 0,
    SiteSpaceWindow = 1,
    SiteSpaceProcess = 2,
};

/* Message delivery made for an island site's window */
#define IH_DELIVERY_ISLAND_SITE 3

/* A sink target, laid out as win32k takes it */
struct SinkTarget
{
    UINT32 Kind;
    UINT32 Reserved;
    UINT64 Window;
    BYTE Routing[40];
};

/* Targets are mouse, keyboard, touch, pen and drop */
struct SinkDescription
{
    UINT32 Size;
    UINT32 ViewId;
    SinkTarget Mouse;
    SinkTarget Keyboard;
    SinkTarget Touch;
    SinkTarget Pen;
    SinkTarget Drop;
    UINT32 Flags;
    UINT32 Reserved;
};

static_assert(sizeof(SinkTarget) == 56, "sink target layout");
static_assert(offsetof(SinkDescription, Touch) == 120, "sink description layout");
static_assert(offsetof(SinkDescription, Flags) == 288, "sink description layout");
static_assert(sizeof(SinkDescription) == 296, "sink description layout");

const wchar_t IslandWindowClass[] = L"Windows.UI.Input.InputSite.WindowClass";
const wchar_t AdapterProperty[] = L"Microsoft.Windows.System.WindowsMessageDeliveryAdapter";
ATOM IslandWindowAtom;
std::mutex IslandWindowLock;

typedef HWND(WINAPI *PFN_CREATE_WINDOW_IN_BAND)(DWORD, LPCWSTR, LPCWSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID, DWORD);
typedef BOOL(WINAPI *PFN_MOUSE_IN_POINTER_FOR_WINDOW)(HWND, BOOL);

HRESULT
FromNtStatus(
    _In_ LONG Status) noexcept
{
    return HRESULT_FROM_NT(Status);
}

void
FillTarget(
    _Out_ SinkTarget *Target,
    _In_ HWND Window,
    _In_ bool Wanted) noexcept
{
    ZeroMemory(Target, sizeof(*Target));
    if (!Wanted)
        return;

    /* Without input routing information a window target is delivered directly */
    Target->Kind = Window ? IH_TARGET_WINDOW : IH_TARGET_SESSION;
    Target->Window = (UINT64)(ULONG_PTR)Window;
}

/* A sink that sends Devices over Window to that window; no devices makes an empty sink */
HRESULT
CreateSinkForWindow(
    _In_opt_ HWND Window,
    _In_ UINT Devices,
    _In_ UINT ViewId,
    _Out_ HANDLE *Sink) noexcept
{
    SinkDescription Description;

    ZeroMemory(&Description, sizeof(Description));
    Description.Size = sizeof(Description);
    Description.ViewId = ViewId;
    FillTarget(&Description.Mouse, Window, (Devices & IH_DEVICE_MOUSE) != 0);
    FillTarget(&Description.Touch, Window, (Devices & IH_DEVICE_TOUCH) != 0);
    FillTarget(&Description.Pen, Window, (Devices & IH_DEVICE_PEN) != 0);

    *Sink = nullptr;
    LONG Status = NtCreateCompositionInputSink(&Description, Sink);
    if (Status < 0)
    {
        *Sink = nullptr;
        return FromNtStatus(Status);
    }
    return S_OK;
}

/* The visual keeps its own duplicate of the sink */
HRESULT
AttachSinkToVisual(
    _In_ IInspectable *Visual,
    _In_ HANDLE Sink) noexcept
{
    rt::ComPtr<IVisualInternalSlots> Internal;

    HRESULT Status = Visual->QueryInterface(__uuidof(IVisualInternalSlots), Internal.PutVoid());
    if (FAILED(Status))
        return Status;
    return Internal->SetInputSinkHandle((INT64)(ULONG_PTR)Sink);
}

UINT64
SinkId(
    _In_ HANDLE Sink) noexcept
{
    LUID Id = {};

    NtQueryCompositionInputSinkLuid(Sink, &Id);
    return ((UINT64)(ULONG)Id.HighPart << 32) | Id.LowPart;
}

void
CloseSink(
    _Inout_ HANDLE *Sink) noexcept
{
    if (*Sink)
    {
        NtCloseCompositionInputSink(*Sink);
        *Sink = nullptr;
    }
}

/* The identity of a COM object, for comparing visuals */
UINT_PTR
IdentityOf(
    _In_opt_ IUnknown *Object) noexcept
{
    rt::ComPtr<IUnknown> Identity;

    if (!Object || FAILED(Object->QueryInterface(IID_IUnknown, Identity.PutVoid())))
        return 0;
    return (UINT_PTR)Identity.Get();
}

FARPROC
UserProc(
    _In_ PCSTR Name) noexcept
{
    HMODULE User = GetModuleHandleW(L"user32.dll");
    return User ? GetProcAddress(User, Name) : nullptr;
}

/* Mouse input to a window an input site takes messages for comes as pointer messages */
void
EnableMouseInPointer(
    _In_ HWND Window) noexcept
{
    auto MouseInPointer = reinterpret_cast<PFN_MOUSE_IN_POINTER_FOR_WINDOW>(UserProc("EnableMouseInPointerForWindow"));
    if (MouseInPointer)
        MouseInPointer(Window, TRUE);
}

}

/*
 * Hands the messages of one window to its targets, newest first, until one handles it.
 * The window is either of the input site class or an existing window that was subclassed.
 */
class MessageAdapter
{
public:
    static MessageAdapter *
    Get(
        _In_ HWND Window) noexcept
    {
        return static_cast<MessageAdapter *>(GetPropW(Window, AdapterProperty));
    }

    HWND Window() const noexcept { return m_Window; }

    /* A visible 0x0 child of Parent of the input site class, with Target taking its messages */
    static HRESULT
    Create(
        _In_ IMessageTarget *Target,
        _In_ HWND Parent,
        _Out_ HWND *Window) noexcept
    {
        *Window = nullptr;
        HRESULT Status = EnsureClass();
        if (FAILED(Status))
            return Status;

        const HINSTANCE Instance = reinterpret_cast<HINSTANCE>(&__ImageBase);
        const DWORD Style = WS_CHILD | WS_VISIBLE;
        auto InBand = reinterpret_cast<PFN_CREATE_WINDOW_IN_BAND>(UserProc("CreateWindowInBand"));
        if (InBand)
            *Window = InBand(0, IslandWindowClass, L"", Style, 0, 0, 0, 0, Parent, nullptr, Instance, Target, 0);
        else
            *Window = CreateWindowExW(0, IslandWindowClass, L"", Style, 0, 0, 0, 0, Parent, nullptr, Instance, Target);

        if (!*Window)
        {
            DWORD Error = GetLastError();
            if (Error)
                return HRESULT_FROM_WIN32(Error);
        }
        return S_OK;
    }

    /* Puts the adapter between Window and its window procedure and adds Target in front */
    static HRESULT
    Subclass(
        _In_ IMessageTarget *Target,
        _In_ HWND Window) noexcept
    {
        MessageAdapter *Adapter = Get(Window);
        if (!Adapter)
        {
            Adapter = new (std::nothrow) MessageAdapter();
            if (!Adapter)
                return E_OUTOFMEMORY;
        }

        Adapter->Unsubclass(Window);
        SetPropW(Window, AdapterProperty, Adapter);
        Adapter->m_Window = Window;
        Adapter->m_Previous = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(Window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(SubclassProc)));

        if (!Adapter->AddFront(Target))
            return E_OUTOFMEMORY;
        Target->OnWindowAttached(Adapter, true);
        return S_OK;
    }

    static void
    ReleaseClass() noexcept
    {
        std::scoped_lock Guard(IslandWindowLock);
        if (IslandWindowAtom && UnregisterClassW(IslandWindowClass, reinterpret_cast<HINSTANCE>(&__ImageBase)))
            IslandWindowAtom = 0;
    }

private:
    static HRESULT
    EnsureClass() noexcept
    {
        WNDCLASSEXW Class = {};

        std::scoped_lock Guard(IslandWindowLock);
        if (IslandWindowAtom)
            return S_OK;

        Class.cbSize = sizeof(Class);
        Class.style = CS_HREDRAW | CS_VREDRAW;
        Class.lpfnWndProc = ClassProc;
        Class.hInstance = reinterpret_cast<HINSTANCE>(&__ImageBase);
        Class.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
        Class.hIconSm = LoadIconW(nullptr, IDI_APPLICATION);
        Class.lpszClassName = IslandWindowClass;
        IslandWindowAtom = RegisterClassExW(&Class);
        if (!IslandWindowAtom)
            return HRESULT_FROM_WIN32(GetLastError());
        return S_OK;
    }

    bool
    AddFront(
        _In_ IMessageTarget *Target) noexcept
    {
        std::scoped_lock Guard(m_Lock);
        try
        {
            m_Targets.insert(m_Targets.begin(), rt::ComPtr<IMessageTarget>(Target));
        }
        catch (...)
        {
            return false;
        }
        return true;
    }

    bool
    CopyTargets(
        _Out_ std::vector<rt::ComPtr<IMessageTarget>> &Targets) noexcept
    {
        std::scoped_lock Guard(m_Lock);
        try
        {
            Targets = m_Targets;
        }
        catch (...)
        {
            Targets.clear();
            return false;
        }
        return true;
    }

    void
    Unsubclass(
        _In_ HWND Window) noexcept
    {
        if (!m_Previous)
            return;
        SetWindowLongPtrW(Window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(m_Previous));
        m_Previous = nullptr;
    }

    static void
    Detach(
        _In_ HWND Window) noexcept
    {
        MessageAdapter *Adapter = Get(Window);
        if (!Adapter)
            return;

        Adapter->Unsubclass(Window);
        Adapter->m_Window = nullptr;
        RemovePropW(Window, AdapterProperty);
        delete Adapter;
    }

    /* The window procedure of the input site class; the adapter is made as the window is */
    static LRESULT
    CALLBACK
    ClassProc(
        _In_ HWND Window,
        _In_ UINT Message,
        _In_ WPARAM WParam,
        _In_ LPARAM LParam)
    {
        if (Message != WM_NCCREATE)
            return Dispatch(Window, Message, WParam, LParam);

        auto Create = reinterpret_cast<const CREATESTRUCTW *>(LParam);
        auto First = static_cast<IMessageTarget *>(Create->lpCreateParams);
        if (!First)
            return FALSE;

        MessageAdapter *Adapter = new (std::nothrow) MessageAdapter();
        if (!Adapter)
            return FALSE;
        if (!Adapter->AddFront(First))
        {
            delete Adapter;
            return FALSE;
        }

        SetPropW(Window, AdapterProperty, Adapter);
        Adapter->m_Window = Window;
        First->OnWindowAttached(Adapter, false);
        return TRUE;
    }

    static LRESULT
    CALLBACK
    SubclassProc(
        _In_ HWND Window,
        _In_ UINT Message,
        _In_ WPARAM WParam,
        _In_ LPARAM LParam)
    {
        return Dispatch(Window, Message, WParam, LParam);
    }

    static LRESULT
    Dispatch(
        _In_ HWND Window,
        _In_ UINT Message,
        _In_ WPARAM WParam,
        _In_ LPARAM LParam) noexcept
    {
        std::vector<rt::ComPtr<IMessageTarget>> Targets;
        DeliveryMessage Delivery = {};
        bool Handled = false;

        MessageAdapter *Adapter = Get(Window);
        if (!Adapter)
            return DefWindowProcW(Window, Message, WParam, LParam);

        /* A target may destroy the window, and the adapter with it */
        const WNDPROC Previous = Adapter->m_Previous;
        Adapter->CopyTargets(Targets);

        Delivery.Window = Window;
        Delivery.Message = Message;
        Delivery.WParam = WParam;
        Delivery.LParam = LParam;
        for (rt::ComPtr<IMessageTarget> &Target : Targets)
        {
            if (Target->OnWindowMessage_Callback(&Delivery))
            {
                Handled = true;
                break;
            }
        }
        if (Delivery.Handler)
        {
            Delivery.Handler->Release();
            Delivery.Handler = nullptr;
        }
        Targets.clear();

        Adapter = Get(Window);
        if (Adapter && Message == WM_NCDESTROY)
        {
            Adapter->CopyTargets(Targets);
            for (rt::ComPtr<IMessageTarget> &Target : Targets)
                Target->OnWindowDestroyed(Adapter);
            Detach(Window);
        }

        if (Handled)
            return Delivery.Result;
        if (Previous)
            return CallWindowProcW(Previous, Window, Message, WParam, LParam);
        return DefWindowProcW(Window, Message, WParam, LParam);
    }

    HWND m_Window = nullptr;
    WNDPROC m_Previous = nullptr;
    std::mutex m_Lock;
    std::vector<rt::ComPtr<IMessageTarget>> m_Targets;
};

namespace
{

/* What every input site has: its id and the input objects attached to it */
class SiteCore
{
public:
    void
    Init(
        _In_ UINT32 Space,
        _In_ UINT64 Id) noexcept
    {
        m_Space = Space;
        m_Id = Id;
        m_Thread = GetCurrentThreadId();
    }

    UINT32 Space() const noexcept { return m_Space; }

    UINT64
    Id() noexcept
    {
        std::scoped_lock Guard(m_Lock);
        return m_Id;
    }

    void
    SetId(
        _In_ UINT64 Id) noexcept
    {
        std::scoped_lock Guard(m_Lock);
        m_Id = Id;
    }

    bool OnSiteThread() const noexcept { return GetCurrentThreadId() == m_Thread; }

    void
    Attach(
        _In_opt_ IUnknown *Object) noexcept
    {
        rt::ComPtr<IUnknown> Identity;

        if (!Object || FAILED(Object->QueryInterface(IID_IUnknown, Identity.PutVoid())))
            return;

        std::scoped_lock Guard(m_Lock);
        for (const rt::ComPtr<IUnknown> &Item : m_Objects)
        {
            if (Item == Identity)
                return;
        }
        try
        {
            m_Objects.push_back(std::move(Identity));
        }
        catch (...)
        {
        }
    }

    void
    Detach(
        _In_opt_ IUnknown *Object) noexcept
    {
        rt::ComPtr<IUnknown> Gone;

        const UINT_PTR Key = IdentityOf(Object);
        std::scoped_lock Guard(m_Lock);
        for (size_t Index = 0; Index < m_Objects.size(); Index++)
        {
            if ((UINT_PTR)m_Objects[Index].Get() == Key)
            {
                Gone = std::move(m_Objects[Index]);
                m_Objects.erase(m_Objects.begin() + Index);
                break;
            }
        }
    }

    void
    Objects(
        _Out_ std::vector<rt::ComPtr<IUnknown>> &List) noexcept
    {
        std::scoped_lock Guard(m_Lock);
        try
        {
            List = m_Objects;
        }
        catch (...)
        {
            List.clear();
        }
    }

    /* Objects are let go of outside the lock, since releasing one may call back into the site */
    void
    Clear() noexcept
    {
        std::vector<rt::ComPtr<IUnknown>> Gone;

        std::scoped_lock Guard(m_Lock);
        Gone.swap(m_Objects);
    }

    void
    ForEach(
        _In_ PSITE_OBJECT_VISITOR Visitor,
        _In_opt_ PVOID Context) noexcept
    {
        std::vector<rt::ComPtr<IUnknown>> List;

        Objects(List);
        for (rt::ComPtr<IUnknown> &Object : List)
        {
            if (Visitor(Object.Get(), Context))
                break;
        }
    }

    /* Every attached object sees the message; the answer of the last one that handled it is kept */
    bool
    Dispatch(
        _Inout_ DeliveryMessage *Message) noexcept
    {
        std::vector<rt::ComPtr<IUnknown>> List;
        rt::ComPtr<IUnknown> Handler;
        LRESULT Answer = 0;
        bool Handled = false;

        if (Message->Handler)
        {
            Message->Handler->Release();
            Message->Handler = nullptr;
        }

        Objects(List);
        for (rt::ComPtr<IUnknown> &Object : List)
        {
            rt::ComPtr<IMessageTarget> Target = Object.TryAs<IMessageTarget>();
            if (!Target || !Target->OnWindowMessage_Callback(Message))
                continue;
            Handled = true;
            Answer = Message->Result;
            Handler = Object;
        }

        if (Handled)
        {
            Message->Result = Answer;
            if (Message->Handler)
                Message->Handler->Release();
            Message->Handler = Handler.Detach();
        }
        return Handled;
    }

    void
    WindowAttached(
        _In_ MessageAdapter *Adapter,
        _In_ bool Subclassed) noexcept
    {
        std::vector<rt::ComPtr<IUnknown>> List;

        Objects(List);
        for (rt::ComPtr<IUnknown> &Object : List)
        {
            rt::ComPtr<IMessageTarget> Target = Object.TryAs<IMessageTarget>();
            if (Target)
                Target->OnWindowAttached(Adapter, Subclassed);
        }
    }

    void
    WindowDestroyed(
        _In_ MessageAdapter *Adapter) noexcept
    {
        std::vector<rt::ComPtr<IUnknown>> List;

        Objects(List);
        for (rt::ComPtr<IUnknown> &Object : List)
        {
            rt::ComPtr<IMessageTarget> Target = Object.TryAs<IMessageTarget>();
            if (Target)
                Target->OnWindowDestroyed(Adapter);
        }
    }

    /* The site moved to another window */
    void
    WindowChanged(
        _In_opt_ HWND Window) noexcept
    {
        std::vector<rt::ComPtr<IUnknown>> List;

        Objects(List);
        for (rt::ComPtr<IUnknown> &Object : List)
        {
            rt::ComPtr<IMessageObject> Watcher = Object.TryAs<IMessageObject>();
            if (Watcher)
                Watcher->OnHwndUpdated_Callback(Window);
        }
    }

private:
    std::mutex m_Lock;
    std::vector<rt::ComPtr<IUnknown>> m_Objects;
    UINT32 m_Space = SiteSpaceSink;
    UINT64 m_Id = 0;
    DWORD m_Thread = 0;
};

/* Sites alive in the process, found again by their id or by the visual they are for */
struct SiteEntry
{
    UINT32 Space;
    UINT64 Id;
    UINT_PTR Visual;
    UINT_PTR Owner;
    rt::ComPtr<IWeakReference> Site;
};

std::mutex SitesLock;
std::vector<SiteEntry> Sites;

HRESULT
RememberSite(
    _In_ UINT32 Space,
    _In_ UINT64 Id,
    _In_opt_ IInspectable *Visual,
    _In_ IInspectable *Owner) noexcept
{
    rt::ComPtr<IWeakReferenceSource> Source;
    SiteEntry Entry;

    HRESULT Status = Owner->QueryInterface(__uuidof(IWeakReferenceSource), Source.PutVoid());
    if (SUCCEEDED(Status))
        Status = Source->GetWeakReference(Entry.Site.Put());
    if (FAILED(Status))
        return Status;
    Entry.Space = Space;
    Entry.Id = Id;
    Entry.Visual = IdentityOf(Visual);
    Entry.Owner = (UINT_PTR)Owner;

    std::scoped_lock Guard(SitesLock);
    try
    {
        Sites.push_back(std::move(Entry));
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
    return S_OK;
}

/* A closed site is not found again */
void
ForgetSite(
    _In_ IInspectable *Owner) noexcept
{
    std::vector<SiteEntry> Gone;

    std::scoped_lock Guard(SitesLock);
    for (size_t Index = 0; Index < Sites.size();)
    {
        if (Sites[Index].Owner != (UINT_PTR)Owner)
        {
            Index++;
            continue;
        }
        try
        {
            Gone.push_back(std::move(Sites[Index]));
        }
        catch (...)
        {
        }
        Sites.erase(Sites.begin() + Index);
    }
}

/*
 * The first site alive that Matches accepts; entries of sites that went away are dropped. The sites
 * seen are let go of only after the lock, as the last reference to one may close it.
 */
template <class Match>
HRESULT
LookUpSite(
    _In_ Match &&Matches,
    _Outptr_result_maybenull_ IInputSite **Result) noexcept
{
    std::vector<rt::ComPtr<IInputSite>> Seen;

    *Result = nullptr;
    {
        std::scoped_lock Guard(SitesLock);
        try
        {
            Seen.reserve(Sites.size());
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }

        for (size_t Index = 0; Index < Sites.size();)
        {
            rt::ComPtr<IInputSite> Alive;

            Sites[Index].Site->Resolve(__uuidof(IInputSite), reinterpret_cast<IInspectable **>(Alive.Put()));
            if (!Alive)
            {
                Sites.erase(Sites.begin() + Index);
                continue;
            }
            if (!*Result && Matches(Sites[Index]))
                *Result = rt::ComPtr<IInputSite>(Alive).Detach();
            Seen.push_back(std::move(Alive));
            Index++;
        }
    }
    return S_OK;
}

HRESULT
FindSiteById(
    _In_ UINT32 Space,
    _In_ UINT64 Id,
    _Outptr_result_maybenull_ IInputSite **Result) noexcept
{
    return LookUpSite([&](const SiteEntry &Entry) { return Entry.Space == Space && Entry.Id == Id; }, Result);
}

HRESULT
FindSiteByVisual(
    _In_ IInspectable *Visual,
    _Outptr_result_maybenull_ IInputSite **Result) noexcept
{
    const UINT_PTR Key = IdentityOf(Visual);

    return LookUpSite([&](const SiteEntry &Entry) { return Key && Entry.Visual == Key; }, Result);
}

/* Derived gives its SiteCore with Core() */
template <class Derived>
class SitePrivatePart : public ISitePrivate
{
public:
    using RtInterface = ISitePrivate;
    static constexpr bool RtCloaked = true;

    void STDMETHODCALLTYPE AttachInputObject(_In_ IUnknown *Object) override { static_cast<Derived *>(this)->Core().Attach(Object); }

    void STDMETHODCALLTYPE DetachInputObject(_In_ IUnknown *Object) override { static_cast<Derived *>(this)->Core().Detach(Object); }

    void STDMETHODCALLTYPE
    ForEachAttachedObject(
        _In_ PSITE_OBJECT_VISITOR Visitor,
        _In_opt_ PVOID Context) override
    {
        static_cast<Derived *>(this)->Core().ForEach(Visitor, Context);
    }

    UINT64 STDMETHODCALLTYPE GetSiteId() override { return static_cast<Derived *>(this)->Core().Id(); }

    UINT32 STDMETHODCALLTYPE GetSiteIdNamespace() override { return static_cast<Derived *>(this)->Core().Space(); }

    /* Edge gesture configuration is not kept for any site */
    IUnknown *STDMETHODCALLTYPE GetGestureRecognitionConfiguration() override { return nullptr; }

    bool STDMETHODCALLTYPE IsSiteThread() override { return static_cast<Derived *>(this)->Core().OnSiteThread(); }
};

template <class Derived>
class WindowSitePart : public IWindowSitePrivate
{
public:
    using RtInterface = IWindowSitePrivate;
    static constexpr bool RtCloaked = true;

    HWND STDMETHODCALLTYPE GetWindowHandle_NoLock() override { return static_cast<Derived *>(this)->SiteWindow(); }

    UINT STDMETHODCALLTYPE GetViewInstanceId_NoLock() override { return static_cast<Derived *>(this)->SiteViewId(); }
};

template <class Derived>
class TargetPart : public IMessageTarget
{
public:
    using RtInterface = IMessageTarget;
    static constexpr bool RtCloaked = true;

    void STDMETHODCALLTYPE
    OnWindowAttached(
        _In_ MessageAdapter *Adapter,
        _In_ bool Subclassed) override
    {
        static_cast<Derived *>(this)->WindowAttached(Adapter, Subclassed);
    }

    bool STDMETHODCALLTYPE
    OnWindowMessage_Callback(
        _Inout_ DeliveryMessage *Message) override
    {
        return static_cast<Derived *>(this)->WindowMessage(Message);
    }

    void STDMETHODCALLTYPE
    OnWindowDestroyed(
        _In_ MessageAdapter *Adapter) override
    {
        static_cast<Derived *>(this)->WindowDestroyed(Adapter);
    }
};

template <class Derived>
class IslandSitePrivatePart : public IIslandSiteInputPrivate
{
public:
    using RtInterface = IIslandSiteInputPrivate;
    static constexpr bool RtCloaked = true;

    STDMETHODIMP
    ConnectIsland_Callback(
        _In_ IInputSite *IslandInput) override
    {
        return static_cast<Derived *>(this)->TakeIsland(IslandInput);
    }

    IInputSite *STDMETHODCALLTYPE GetConnected() override { return static_cast<Derived *>(this)->ConnectedIsland(); }
};

template <class Derived>
class WindowSinkPart : public IIslandSiteWindowSink
{
public:
    using RtInterface = IIslandSiteWindowSink;
    static constexpr bool RtCloaked = true;

    STDMETHODIMP
    SetFocus(
        _Out_ boolean *Handled) override
    {
        return static_cast<Derived *>(this)->FocusIsland(Handled);
    }

    STDMETHODIMP
    SetUIASize(
        _In_ INT32 Width,
        _In_ INT32 Height) override
    {
        return static_cast<Derived *>(this)->SizeIsland(Width, Height, true);
    }
};

template <class Derived>
class IslandPrivatePart : public IIslandInputPrivate
{
public:
    using RtInterface = IIslandInputPrivate;
    static constexpr bool RtCloaked = true;

    STDMETHODIMP
    AssociateVisual(
        _In_opt_ IInspectable *Visual) override
    {
        return static_cast<Derived *>(this)->PutVisual(Visual);
    }

    bool STDMETHODCALLTYPE IsAssociatedVisual(_In_opt_ IInspectable *Visual) override { return static_cast<Derived *>(this)->IsVisual(Visual); }

    STDMETHODIMP
    GetAssociatedVisual(
        _Outptr_result_maybenull_ IInspectable **Visual) override
    {
        return static_cast<Derived *>(this)->GetVisual(Visual);
    }

    STDMETHODIMP
    CreateInputWindow_Callback(
        _In_ HWND Parent,
        _In_ UINT ViewId) override
    {
        return static_cast<Derived *>(this)->MakeInputWindow(Parent, ViewId);
    }

    void STDMETHODCALLTYPE ConnectIslandSite(_In_ IInputSite *SiteInput) override { static_cast<Derived *>(this)->TakeSite(SiteInput); }

    IInputSite *STDMETHODCALLTYPE GetConnected() override { return static_cast<Derived *>(this)->ConnectedSite(); }
};

/* Asking for the input window of an island that is not connected yet is a broken invariant */
template <class Derived>
class IslandWindowPart : public IIslandInputWindowInterop
{
public:
    using RtInterface = IIslandInputWindowInterop;
    static constexpr bool RtCloaked = true;

    STDMETHODIMP
    GetWindowId(
        _Out_ UINT64 *Value) override
    {
        HWND Window;

        *Value = 0;
        if (!static_cast<Derived *>(this)->InputWindow(&Window))
            return ClosedError();
        if (!Window)
            RoFailFastWithErrorContext(E_UNEXPECTED);
        *Value = (UINT32)(ULONG_PTR)Window;
        return S_OK;
    }

    STDMETHODIMP
    GetViewInstanceId(
        _Out_ UINT *Value) override
    {
        HWND Window;

        *Value = 0;
        if (!static_cast<Derived *>(this)->InputWindow(&Window))
            return ClosedError();
        *Value = static_cast<Derived *>(this)->SiteViewId();
        return S_OK;
    }

    STDMETHODIMP
    GetWindowHandle(
        _Out_ HWND *Value) override
    {
        HWND Window;

        *Value = nullptr;
        if (!static_cast<Derived *>(this)->InputWindow(&Window))
            return ClosedError();
        if (!Window)
            RoFailFastWithErrorContext(E_UNEXPECTED);
        *Value = Window;
        return S_OK;
    }
};

/* A site with no window of its own: one window, the process, or a visual's sink */
class PlainSite final : public rt::Object<PlainSite, IInputSite, ClosablePart<PlainSite>, SitePrivatePart<PlainSite>>
{
public:
    static const wchar_t *ClassName() noexcept { return L"Windows.UI.Internal.Input.InputSite"; }

    PlainSite(
        _In_ UINT32 Space,
        _In_ UINT64 Id,
        _In_opt_ IInspectable *Visual) noexcept : m_Visual(Visual)
    {
        m_Core.Init(Space, Id);
    }

    ~PlainSite()
    {
        CloseSite();
    }

    SiteCore &Core() noexcept { return m_Core; }

    HRESULT
    CloseSite() noexcept
    {
        rt::ComPtr<IInspectable> Visual;

        {
            std::scoped_lock Guard(m_Lock);
            if (m_Closed)
                return S_OK;
            m_Closed = true;
            Visual = std::move(m_Visual);
        }
        ForgetSite(Identity());
        m_Core.Clear();
        return S_OK;
    }

private:
    std::mutex m_Lock;
    SiteCore m_Core;
    rt::ComPtr<IInspectable> m_Visual;
    bool m_Closed = false;
};

/*
 * The input site of an island: a child input window of the window hosting the island site, and the
 * input sink that sends input over the island's visual to that window.
 */
class IslandInput final : public rt::Object<IslandInput, IInputSite, ClosablePart<IslandInput>, IslandPrivatePart<IslandInput>,
                                            SitePrivatePart<IslandInput>, WindowSitePart<IslandInput>, TargetPart<IslandInput>,
                                            IslandWindowPart<IslandInput>>
{
public:
    static const wchar_t *ClassName() noexcept { return L"Windows.UI.Internal.Input.InputSite"; }

    explicit IslandInput(
        _In_opt_ IIslandPartnerSlots *Automation) noexcept : m_Automation(Automation)
    {
        m_Core.Init(SiteSpaceSink, 0);
    }

    ~IslandInput()
    {
        CloseSite();
    }

    SiteCore &Core() noexcept { return m_Core; }

    HRESULT
    CloseSite() noexcept
    {
        HWND Window;
        rt::ComPtr<IIslandSiteInputPrivate> Site;
        rt::ComPtr<IIslandPartnerSlots> Automation;

        {
            std::scoped_lock Guard(m_Lock);
            if (m_Closed)
                return S_OK;
            m_Closed = true;
            Window = m_Window;
            m_Window = nullptr;
            Site = std::move(m_Site);
            Automation = std::move(m_Automation);
            m_Visual.Reset();
            CloseSink(&m_Sink);
        }

        ForgetSite(Identity());
        if (Window)
            DestroyWindow(Window);
        m_Core.Clear();
        return S_OK;
    }

    HRESULT
    PutVisual(
        _In_opt_ IInspectable *Visual) noexcept
    {
        std::scoped_lock Guard(m_Lock);
        m_Visual = Visual;
        return S_OK;
    }

    bool
    IsVisual(
        _In_opt_ IInspectable *Visual) noexcept
    {
        std::scoped_lock Guard(m_Lock);
        return m_Visual && IdentityOf(m_Visual.Get()) == IdentityOf(Visual);
    }

    HRESULT
    GetVisual(
        _Outptr_result_maybenull_ IInspectable **Visual) noexcept
    {
        if (!Visual)
            return E_POINTER;

        std::scoped_lock Guard(m_Lock);
        *Visual = rt::ComPtr<IInspectable>(m_Visual).Detach();
        return S_OK;
    }

    /* The island's input window goes under Parent; the sink over the island's visual targets it */
    HRESULT
    MakeInputWindow(
        _In_ HWND Parent,
        _In_ UINT ViewId) noexcept
    {
        HANDLE Sink = nullptr;
        HWND OldWindow;
        HANDLE OldSink;
        rt::ComPtr<IInspectable> Visual;
        bool Taken = false;

        HRESULT Status;

        HWND Window;
        Status = MessageAdapter::Create(static_cast<IMessageTarget *>(this), Parent, &Window);
        if (FAILED(Status))
            return Status;
        if (!Window)
            return E_FAIL;
        if (!SetPropW(Window, L"UIA_WindowVisibilityOverridden", reinterpret_cast<HANDLE>(1)))
        {
            Status = HRESULT_FROM_WIN32(GetLastError());
            DestroyWindow(Window);
            return Status;
        }

        {
            std::scoped_lock Guard(m_Lock);
            Visual = m_Visual;
        }

        if (Visual)
        {
            Status = CreateSinkForWindow(Window, IH_DEVICE_ALL, ViewId, &Sink);
            if (SUCCEEDED(Status))
                Status = AttachSinkToVisual(Visual.Get(), Sink);
            if (FAILED(Status))
            {
                CloseSink(&Sink);
                DestroyWindow(Window);
                return Status;
            }
        }

        {
            std::scoped_lock Guard(m_Lock);
            if (m_Closed)
            {
                OldWindow = Window;
                OldSink = Sink;
            }
            else
            {
                OldWindow = m_Window;
                OldSink = m_Sink;
                m_Window = Window;
                m_Sink = Sink;
                m_ViewId = ViewId;
                Taken = true;
            }
        }

        CloseSink(&OldSink);
        if (OldWindow)
            DestroyWindow(OldWindow);

        if (Taken)
        {
            m_Core.SetId(Sink ? SinkId(Sink) : 0);
            m_Core.WindowChanged(Window);
        }
        return S_OK;
    }

    void
    TakeSite(
        _In_ IInputSite *SiteInput) noexcept
    {
        rt::ComPtr<IIslandSiteInputPrivate> Site;
        rt::ComPtr<IIslandSiteInputPrivate> Old;

        if (SiteInput)
            SiteInput->QueryInterface(__uuidof(IIslandSiteInputPrivate), Site.PutVoid());

        std::scoped_lock Guard(m_Lock);
        if (m_Closed)
            return;
        Old = std::move(m_Site);
        m_Site = std::move(Site);
    }

    IInputSite *
    ConnectedSite() noexcept
    {
        rt::ComPtr<IInputSite> Site;

        std::scoped_lock Guard(m_Lock);
        if (m_Site)
            m_Site->QueryInterface(__uuidof(IInputSite), Site.PutVoid());
        return Site.Get();
    }

    HWND
    Window() noexcept
    {
        std::scoped_lock Guard(m_Lock);
        return m_Window;
    }

    HWND SiteWindow() noexcept { return Window(); }

    /* False once the site is closed */
    bool
    InputWindow(
        _Out_ HWND *Window) noexcept
    {
        std::scoped_lock Guard(m_Lock);
        *Window = m_Window;
        return !m_Closed;
    }

    UINT
    SiteViewId() noexcept
    {
        std::scoped_lock Guard(m_Lock);
        return m_ViewId;
    }

    /* UI Automation asks the island for its provider first; the rest goes to the attached objects */
    bool
    WindowMessage(
        _Inout_ DeliveryMessage *Message) noexcept
    {
        rt::ComPtr<IIslandPartnerSlots> Automation;

        {
            std::scoped_lock Guard(m_Lock);
            if (m_Closed)
                return false;
            Automation = m_Automation;
        }

        if (Automation && Message->Message == WM_GETOBJECT && EnsureAutomationHost(Automation.Get(), Message->Window) &&
            AnswerAutomation(Automation.Get(), Message))
        {
            return true;
        }
        return m_Core.Dispatch(Message);
    }

    void
    WindowAttached(
        _In_ MessageAdapter *Adapter,
        _In_ bool Subclassed) noexcept
    {
        EnableMouseInPointer(Adapter->Window());
        m_Core.WindowAttached(Adapter, Subclassed);
    }

    /* The window is going away on its own, so closing must not destroy it again */
    void
    WindowDestroyed(
        _In_ MessageAdapter *Adapter) noexcept
    {
        m_Core.WindowDestroyed(Adapter);

        std::scoped_lock Guard(m_Lock);
        if (m_Window == Adapter->Window())
            m_Window = nullptr;
    }

private:
    /* The island learns the provider of its input window once */
    bool
    EnsureAutomationHost(
        _In_ IIslandPartnerSlots *Automation,
        _In_ HWND Window) noexcept
    {
        IRawElementProviderSimple *Host = nullptr;
        rt::ComPtr<IInspectable> HostObject;

        {
            std::scoped_lock Guard(m_Lock);
            if (m_AutomationHostSet)
                return true;
        }

        HRESULT Status = UiaHostProviderFromHwnd(Window, &Host);
        if (SUCCEEDED(Status) && Host)
        {
            Status = Host->QueryInterface(__uuidof(IInspectable), HostObject.PutVoid());
            Host->Release();
        }
        if (SUCCEEDED(Status))
            Status = Automation->SetAutomationHostProvider(HostObject.Get());
        if (FAILED(Status))
            return false;

        std::scoped_lock Guard(m_Lock);
        m_AutomationHostSet = true;
        return true;
    }

    bool
    AnswerAutomation(
        _In_ IIslandPartnerSlots *Automation,
        _Inout_ DeliveryMessage *Message) noexcept
    {
        rt::ComPtr<IInspectable> Provider;
        IRawElementProviderSimple *Element = nullptr;

        if (FAILED(Automation->GetAutomationProvider(Provider.Put())) || !Provider)
            return false;
        if (FAILED(Provider->QueryInterface(IID_RawElementSimple, reinterpret_cast<void **>(&Element))))
            return false;

        Message->Result = UiaReturnRawElementProvider(Message->Window, Message->WParam, Message->LParam, Element);
        Element->Release();
        return true;
    }

    std::mutex m_Lock;
    SiteCore m_Core;
    rt::ComPtr<IInspectable> m_Visual;
    rt::ComPtr<IIslandPartnerSlots> m_Automation;
    rt::ComPtr<IIslandSiteInputPrivate> m_Site;
    HWND m_Window = nullptr;
    HANDLE m_Sink = nullptr;
    UINT m_ViewId = 0;
    bool m_AutomationHostSet = false;
    bool m_Closed = false;
};

/* The input site of an island site: the window hosting it, the sink over its visual and its island */
class IslandSiteInput final
    : public rt::Object<IslandSiteInput, IInputSite, ClosablePart<IslandSiteInput>, IslandSitePrivatePart<IslandSiteInput>,
                        WindowSinkPart<IslandSiteInput>, SitePrivatePart<IslandSiteInput>, WindowSitePart<IslandSiteInput>,
                        TargetPart<IslandSiteInput>>
{
public:
    static const wchar_t *ClassName() noexcept { return L"Windows.UI.Internal.Input.InputSite"; }

    ~IslandSiteInput()
    {
        CloseSite();
    }

    SiteCore &Core() noexcept { return m_Core; }

    /*
     * The sink sends every pointer device over the site visual to the hosting window. When asked, the
     * site also takes the hosting window's messages to pass activation and focus on to its island.
     */
    HRESULT
    Setup(
        _In_ IInspectable *SiteVisual,
        _In_ const InputSiteConfig &Config) noexcept
    {
        HRESULT Status;

        m_Window = reinterpret_cast<HWND>((ULONG_PTR)Config.Window);
        m_ViewId = Config.ViewId;
        m_Subclass = Config.Subclass != FALSE;
        m_Visual = SiteVisual;
        m_Core.Init(SiteSpaceSink, 0);
        m_Core.WindowChanged(m_Window);

        if (m_Subclass)
        {
            Status = MessageAdapter::Subclass(static_cast<IMessageTarget *>(this), m_Window);
            if (FAILED(Status))
                return Status;
        }

        Status = CreateSinkForWindow(m_Window, IH_DEVICE_ALL, m_ViewId, &m_Sink);
        if (FAILED(Status))
            return Status;
        Status = AttachSinkToVisual(SiteVisual, m_Sink);
        if (FAILED(Status))
            return Status;
        m_Core.SetId(SinkId(m_Sink));
        return S_OK;
    }

    HRESULT
    CloseSite() noexcept
    {
        rt::ComPtr<IIslandInputPrivate> Island;
        rt::ComPtr<IInspectable> Visual;

        {
            std::scoped_lock Guard(m_Lock);
            if (m_Closed)
                return S_OK;
            m_Closed = true;
            Island = std::move(m_Island);
            Visual = std::move(m_Visual);
            CloseSink(&m_Sink);
        }
        ForgetSite(Identity());
        m_Core.Clear();
        return S_OK;
    }

    /* An island's input site was connected: it gets an input window under the hosting window */
    HRESULT
    TakeIsland(
        _In_ IInputSite *IslandInput) noexcept
    {
        rt::ComPtr<IIslandInputPrivate> Island;
        RECT Bounds = {};

        if (!IslandInput || FAILED(IslandInput->QueryInterface(__uuidof(IIslandInputPrivate), Island.PutVoid())))
            return E_INVALIDARG;

        HRESULT Status = Island->CreateInputWindow_Callback(m_Window, m_ViewId);
        if (FAILED(Status))
            return Status;

        {
            std::scoped_lock Guard(m_Lock);
            if (m_Closed)
                return ClosedError();
            m_Island = Island;
        }

        if (!GetWindowRect(m_Window, &Bounds))
            return HRESULT_FROM_WIN32(GetLastError());
        return SizeIsland(Bounds.right - Bounds.left, Bounds.bottom - Bounds.top, false);
    }

    IInputSite *
    ConnectedIsland() noexcept
    {
        rt::ComPtr<IInputSite> Island;

        std::scoped_lock Guard(m_Lock);
        if (m_Island)
            m_Island->QueryInterface(__uuidof(IInputSite), Island.PutVoid());
        return Island.Get();
    }

    /* Activating the hosting window gives keyboard focus to the island's input window */
    HRESULT
    FocusIsland(
        _Out_ boolean *Handled) noexcept
    {
        if (!Handled)
            return E_POINTER;
        *Handled = FALSE;

        HWND Window = IslandWindow();
        if (IsClosed())
            return ClosedError();
        if (Window && ::SetFocus(Window))
            *Handled = TRUE;
        return S_OK;
    }

    /* UI Automation reads the size of the island's input window from its properties */
    HRESULT
    SizeIsland(
        _In_ INT32 Width,
        _In_ INT32 Height,
        _In_ bool CheckClosed) noexcept
    {
        if (CheckClosed && IsClosed())
            return ClosedError();

        HWND Window = IslandWindow();
        if (Window)
        {
            SetPropW(Window, L"UIA_HWNDWidth", reinterpret_cast<HANDLE>((INT_PTR)Width));
            SetPropW(Window, L"UIA_HWNDHeight", reinterpret_cast<HANDLE>((INT_PTR)Height));
        }
        return S_OK;
    }

    HWND SiteWindow() noexcept { return m_Window; }

    UINT SiteViewId() noexcept { return m_ViewId; }

    /* The attached objects see every message; activation also goes to the island and focus to its window */
    bool
    WindowMessage(
        _Inout_ DeliveryMessage *Message) noexcept
    {
        rt::ComPtr<IIslandInputPrivate> Island;

        const bool Handled = m_Core.Dispatch(Message);
        {
            std::scoped_lock Guard(m_Lock);
            if (m_Closed)
                return false;
            Island = m_Island;
        }
        if (!Island)
            return Handled;

        if (Message->Message == WM_ACTIVATE || Message->Message == IH_WM_ISLAND_FORWARD)
        {
            rt::ComPtr<IMessageTarget> Target = Island.TryAs<IMessageTarget>();
            if (Target)
                Target->OnWindowMessage_Callback(Message);
        }

        if (Message->Message != WM_SETFOCUS)
            return Handled;

        rt::ComPtr<IWindowSitePrivate> IslandWindowSite = Island.TryAs<IWindowSitePrivate>();
        if (IslandWindowSite)
        {
            HWND Focus = IslandWindowSite->GetWindowHandle_NoLock();
            if (Focus)
                ::SetFocus(Focus);
        }
        return IsClosed() ? false : Handled;
    }

    void
    WindowAttached(
        _In_ MessageAdapter *Adapter,
        _In_ bool Subclassed) noexcept
    {
        EnableMouseInPointer(Adapter->Window());
        m_Core.WindowAttached(Adapter, Subclassed);
    }

    void
    WindowDestroyed(
        _In_ MessageAdapter *Adapter) noexcept
    {
        m_Core.WindowDestroyed(Adapter);
    }

private:
    bool
    IsClosed() noexcept
    {
        std::scoped_lock Guard(m_Lock);
        return m_Closed;
    }

    HWND
    IslandWindow() noexcept
    {
        rt::ComPtr<IIslandInputPrivate> Island;

        {
            std::scoped_lock Guard(m_Lock);
            Island = m_Island;
        }
        if (!Island)
            return nullptr;
        return static_cast<IslandInput *>(Island.Get())->Window();
    }

    std::mutex m_Lock;
    SiteCore m_Core;
    rt::ComPtr<IInspectable> m_Visual;
    rt::ComPtr<IIslandInputPrivate> m_Island;
    HWND m_Window = nullptr;
    HANDLE m_Sink = nullptr;
    UINT m_ViewId = 0;
    bool m_Subclass = false;
    bool m_Closed = false;
};

template <class Derived>
class MessageObjectPart : public IMessageObject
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

/* Windows.UI.Internal.Input.WindowsMessageDelivery: the window an input site's messages come from */
class MessageDelivery final
    : public rt::Object<MessageDelivery, IWindowsMessageDelivery, ClosablePart<MessageDelivery>, MessageObjectPart<MessageDelivery>>
{
public:
    static const wchar_t *ClassName() noexcept { return L"Windows.UI.Internal.Input.WindowsMessageDelivery"; }

    MessageDelivery(
        _In_ UINT64 WindowId,
        _In_ INT32 Type) noexcept : m_WindowId(WindowId), m_Type(Type)
    {
    }

    /* The site is held weakly, since it holds its attached objects */
    HRESULT
    AttachTo(
        _In_ ISitePrivate *Site) noexcept
    {
        rt::ComPtr<IWeakReferenceSource> Source;

        HRESULT Status = Site->QueryInterface(__uuidof(IWeakReferenceSource), Source.PutVoid());
        if (SUCCEEDED(Status))
            Status = Source->GetWeakReference(m_Site.Put());
        if (FAILED(Status))
            return Status;
        Site->AttachInputObject(Identity());
        return S_OK;
    }

    STDMETHODIMP
    get_WindowId(
        _Out_ UINT64 *Value) override
    {
        if (!Value)
            return E_POINTER;

        std::scoped_lock Guard(m_Lock);
        *Value = m_WindowId;
        return S_OK;
    }

    void
    HwndUpdated(
        _In_opt_ HWND Window) noexcept
    {
        std::scoped_lock Guard(m_Lock);
        m_WindowId = (UINT32)(ULONG_PTR)Window;
    }

    HRESULT
    CloseSite() noexcept
    {
        rt::ComPtr<IWeakReference> Weak;
        rt::ComPtr<IInspectable> Site;

        {
            std::scoped_lock Guard(m_Lock);
            Weak = std::move(m_Site);
        }
        if (Weak)
            Weak->Resolve(__uuidof(IInspectable), Site.Put());

        rt::ComPtr<ISitePrivate> Private = Site.TryAs<ISitePrivate>();
        if (Private)
            Private->DetachInputObject(Identity());
        return S_OK;
    }

private:
    std::mutex m_Lock;
    rt::ComPtr<IWeakReference> m_Site;
    UINT64 m_WindowId;
    INT32 m_Type;
};

BOOLEAN
CALLBACK
FindDeliveryVisitor(
    _In_ IUnknown *Object,
    _In_opt_ PVOID Context)
{
    auto Found = static_cast<IWindowsMessageDelivery **>(Context);
    return SUCCEEDED(Object->QueryInterface(__uuidof(IWindowsMessageDelivery), reinterpret_cast<void **>(Found)));
}

/* The message delivery attached to Site, if there is one */
HRESULT
FindDelivery(
    _In_ IInputSite *Site,
    _Outptr_result_maybenull_ IWindowsMessageDelivery **Result) noexcept
{
    rt::ComPtr<ISitePrivate> Private;

    *Result = nullptr;
    HRESULT Status = Site->QueryInterface(__uuidof(ISitePrivate), Private.PutVoid());
    if (FAILED(Status))
        return E_INVALIDARG;
    Private->ForEachAttachedObject(FindDeliveryVisitor, Result);
    return S_OK;
}

/* A site takes one message delivery */
HRESULT
CreateDelivery(
    _In_ IInputSite *Site,
    _In_ UINT64 WindowId,
    _In_ INT32 Type,
    _Outptr_ IWindowsMessageDelivery **Result) noexcept
{
    rt::ComPtr<ISitePrivate> Private;
    rt::ComPtr<IWindowsMessageDelivery> Existing;

    *Result = nullptr;
    HRESULT Status = Site->QueryInterface(__uuidof(ISitePrivate), Private.PutVoid());
    if (FAILED(Status))
        return E_INVALIDARG;
    Status = FindDelivery(Site, Existing.Put());
    if (FAILED(Status))
        return Status;
    if (Existing)
        return E_ACCESSDENIED;

    rt::ComPtr<MessageDelivery> Made = rt::Make<MessageDelivery>(WindowId, Type);
    if (!Made)
        return E_OUTOFMEMORY;
    Status = Made->AttachTo(Private.Get());
    if (FAILED(Status))
        return Status;
    *Result = Made.Detach();
    return S_OK;
}

class MessageDeliveryStatics final : public rt::ActivationFactory<MessageDeliveryStatics, IWindowsMessageDeliveryStatics>
{
public:
    static const wchar_t *ClassName() noexcept { return L"Windows.UI.Internal.Input.WindowsMessageDelivery"; }

    STDMETHODIMP
    CreateForInputSite(
        _In_ IInputSite *Site,
        _In_ UINT64 WindowId,
        _In_ INT32 Type,
        _Outptr_ IWindowsMessageDelivery **Result) override
    {
        if (!Result)
            return E_POINTER;
        *Result = nullptr;
        if (!Site)
            return E_INVALIDARG;
        return CreateDelivery(Site, WindowId, Type, Result);
    }

    STDMETHODIMP
    TryGetForInputSite(
        _In_ IInputSite *Site,
        _Outptr_result_maybenull_ IWindowsMessageDelivery **Result) override
    {
        if (!Result)
            return E_POINTER;
        *Result = nullptr;
        if (!Site)
            return E_INVALIDARG;
        return FindDelivery(Site, Result);
    }
};

class InputSiteStatics final : public rt::ActivationFactory<InputSiteStatics, IInputSiteStatics>
{
public:
    static const wchar_t *ClassName() noexcept { return L"Windows.UI.Internal.Input.InputSite"; }

    /* One site per input sink; a visual without a sink is given an empty one */
    STDMETHODIMP
    GetForVisual(
        _In_opt_ IInspectable *Visual,
        _Outptr_ IInputSite **Result) override
    {
        rt::ComPtr<IVisualInternalSlots> Internal;
        INT64 Handle = 0;

        if (!Result)
            return E_POINTER;
        *Result = nullptr;
        if (!Visual)
            return E_INVALIDARG;

        HRESULT Status = FindSiteByVisual(Visual, Result);
        if (FAILED(Status) || *Result)
            return Status;

        Status = Visual->QueryInterface(__uuidof(IVisualInternalSlots), Internal.PutVoid());
        if (FAILED(Status))
            return Status;
        Status = Internal->GetInputSinkHandle(&Handle);
        if (SUCCEEDED(Status) && !Handle)
        {
            HANDLE Sink;

            Status = CreateSinkForWindow(nullptr, 0, 0, &Sink);
            if (SUCCEEDED(Status))
            {
                Status = Internal->SetInputSinkHandle((INT64)(ULONG_PTR)Sink);
                CloseSink(&Sink);
            }
            if (SUCCEEDED(Status))
                Status = Internal->GetInputSinkHandle(&Handle);
        }
        if (FAILED(Status))
            return Status;
        if (!Handle)
            return E_UNEXPECTED;

        return FindOrMake(SiteSpaceSink, SinkId(reinterpret_cast<HANDLE>((ULONG_PTR)Handle)), Visual, Result);
    }

    STDMETHODIMP
    GetForHwnd(
        _In_ UINT64 Window,
        _Outptr_ IInputSite **Result) override
    {
        if (!Result)
            return E_POINTER;
        *Result = nullptr;
        return FindOrMake(SiteSpaceWindow, (UINT32)Window, nullptr, Result);
    }

    STDMETHODIMP
    GetForCoreWindow(
        _In_opt_ IInspectable *Window,
        _Outptr_ IInputSite **Result) override
    {
        return FromProvider(Window, Result);
    }

    STDMETHODIMP
    GetForCoreComponentInputSource(
        _In_opt_ IInspectable *Source,
        _Outptr_ IInputSite **Result) override
    {
        return FromProvider(Source, Result);
    }

    STDMETHODIMP
    GetForCoreIndependentInputSource(
        _In_opt_ IInspectable *Source,
        _Outptr_ IInputSite **Result) override
    {
        return FromProvider(Source, Result);
    }

    STDMETHODIMP
    GetForCurrentProcess(
        _Outptr_ IInputSite **Result) override
    {
        if (!Result)
            return E_POINTER;
        *Result = nullptr;
        return FindOrMake(SiteSpaceProcess, GetCurrentProcessId(), nullptr, Result);
    }

    /* The window's messages come through a message delivery made for the island site */
    STDMETHODIMP
    CreateForIslandSite(
        _In_ IInspectable *Site,
        _In_ InputSiteConfig Config,
        _Outptr_ IInputSite **Result) override
    {
        rt::ComPtr<IVisualSiteSlots> VisualSite;
        rt::ComPtr<IInspectable> SiteVisual;
        rt::ComPtr<IWindowsMessageDelivery> Delivery;

        if (!Result)
            return E_POINTER;
        *Result = nullptr;
        if (!Site)
            return E_INVALIDARG;

        HRESULT Status = Site->QueryInterface(__uuidof(IVisualSiteSlots), VisualSite.PutVoid());
        if (FAILED(Status))
            return Status;
        Status = VisualSite->get_SiteVisual(SiteVisual.Put());
        if (FAILED(Status))
            return Status;
        if (!SiteVisual)
            return E_UNEXPECTED;

        rt::ComPtr<IslandSiteInput> Made = rt::Make<IslandSiteInput>();
        if (!Made)
            return E_OUTOFMEMORY;
        Status = Made->Setup(SiteVisual.Get(), Config);
        if (SUCCEEDED(Status))
            Status = RememberSite(SiteSpaceSink, Made->Core().Id(), SiteVisual.Get(), Made->Identity());
        if (SUCCEEDED(Status))
            Status = FindDelivery(Made.Get(), Delivery.Put());
        if (SUCCEEDED(Status) && !Delivery)
            Status = CreateDelivery(Made.Get(), (UINT32)Config.Window, IH_DELIVERY_ISLAND_SITE, Delivery.Put());
        if (FAILED(Status))
        {
            Made->CloseSite();
            return Status;
        }
        *Result = Made.Detach();
        return S_OK;
    }

    /* The island's content visual has one input site; its input window waits for the island site */
    STDMETHODIMP
    GetOrCreateForIsland(
        _In_ IInspectable *Island,
        _Outptr_ IInputSite **Result) override
    {
        rt::ComPtr<IVisualTreeIslandSlots> Tree;
        rt::ComPtr<IIslandPartnerSlots> Partner;
        rt::ComPtr<IInspectable> Content;

        if (!Result)
            return E_POINTER;
        *Result = nullptr;
        if (!Island)
            return E_INVALIDARG;

        HRESULT Status = Island->QueryInterface(__uuidof(IVisualTreeIslandSlots), Tree.PutVoid());
        if (FAILED(Status))
            return Status;
        Status = Tree->get_ContentVisual(Content.Put());
        if (FAILED(Status))
            return Status;
        Status = Island->QueryInterface(__uuidof(IIslandPartnerSlots), Partner.PutVoid());
        if (FAILED(Status))
            return Status;

        std::scoped_lock Guard(m_CreateLock);
        Status = FindSiteByVisual(Content.Get(), Result);
        if (FAILED(Status) || *Result)
            return Status;

        rt::ComPtr<IslandInput> Made = rt::Make<IslandInput>(Partner.Get());
        if (!Made)
            return E_OUTOFMEMORY;
        Made->PutVisual(Content.Get());
        Status = RememberSite(SiteSpaceSink, 0, Content.Get(), Made->Identity());
        if (FAILED(Status))
        {
            Made->CloseSite();
            return Status;
        }
        *Result = Made.Detach();
        return S_OK;
    }

    /* The island site makes the island's input window, then the island learns its site */
    STDMETHODIMP
    ConnectIsland(
        _In_ IInputSite *SiteInput,
        _In_ IInputSite *IslandInput) override
    {
        rt::ComPtr<IIslandSiteInputPrivate> Site;
        rt::ComPtr<IIslandInputPrivate> Island;

        if (!SiteInput || FAILED(SiteInput->QueryInterface(__uuidof(IIslandSiteInputPrivate), Site.PutVoid())))
            return E_INVALIDARG;
        if (!IslandInput || FAILED(IslandInput->QueryInterface(__uuidof(IIslandInputPrivate), Island.PutVoid())))
            return E_INVALIDARG;

        HRESULT Status = Site->ConnectIsland_Callback(IslandInput);
        if (FAILED(Status))
            return Status;
        Island->ConnectIslandSite(SiteInput);
        return S_OK;
    }

    STDMETHODIMP
    ConnectIslandToCoreWindow(
        _In_opt_ IInspectable *Window,
        _In_ IInputSite *GivenInput,
        _Out_ UINT64 *Cookie) override
    {
        rt::ComPtr<IIslandInputPrivate> Island;
        rt::ComPtr<ICoreWindowInterop> Interop;
        rt::ComPtr<ICoreWindowComponentInterop> Component;
        HWND Host = nullptr;
        UINT32 ViewId = 0;

        if (!Cookie)
            return E_POINTER;
        *Cookie = 0;
        if (!Window || !GivenInput)
            return E_INVALIDARG;

        /* The island's input window goes under the CoreWindow's window, in its view */
        HRESULT Status = GivenInput->QueryInterface(__uuidof(IIslandInputPrivate), Island.PutVoid());
        if (SUCCEEDED(Status))
            Status = Window->QueryInterface(__uuidof(ICoreWindowInterop), Interop.PutVoid());
        if (SUCCEEDED(Status))
            Status = Interop->get_WindowHandle(&Host);
        if (SUCCEEDED(Status))
            Status = Window->QueryInterface(__uuidof(ICoreWindowComponentInterop), Component.PutVoid());
        if (SUCCEEDED(Status))
            Status = Component->GetViewInstanceId(&ViewId);
        if (SUCCEEDED(Status))
            Status = Island->CreateInputWindow_Callback(Host, ViewId);
        if (FAILED(Status))
            return Status;

        HWND Input = static_cast<IslandInput *>(Island.Get())->Window();
        *Cookie = (UINT32)(ULONG_PTR)Input;
        return S_OK;
    }

private:
    /* A site of a window, the process or a sink is made once and shared until it is closed */
    HRESULT
    FindOrMake(
        _In_ UINT32 Space,
        _In_ UINT64 Id,
        _In_opt_ IInspectable *Visual,
        _Outptr_ IInputSite **Result) noexcept
    {
        std::scoped_lock Guard(m_CreateLock);
        HRESULT Status = FindSiteById(Space, Id, Result);
        if (FAILED(Status) || *Result)
            return Status;

        rt::ComPtr<PlainSite> Made = rt::Make<PlainSite>(Space, Id, Visual);
        if (!Made)
            return E_OUTOFMEMORY;
        Status = RememberSite(Space, Id, Visual, Made->Identity());
        if (FAILED(Status))
        {
            Made->CloseSite();
            return Status;
        }
        *Result = Made.Detach();
        return S_OK;
    }

    /* CoreWindow and the core input sources hand out the site they made for their window */
    static HRESULT
    FromProvider(
        _In_opt_ IInspectable *Object,
        _Outptr_ IInputSite **Result) noexcept
    {
        rt::ComPtr<IInputSiteProvider> Provider;

        if (!Result)
            return E_POINTER;
        *Result = nullptr;
        if (!Object)
            return E_INVALIDARG;

        HRESULT Status = Object->QueryInterface(__uuidof(IInputSiteProvider), Provider.PutVoid());
        if (SUCCEEDED(Status))
            Status = Provider->get_InputSite(Result);
        if (SUCCEEDED(Status) && !*Result)
            Status = E_UNEXPECTED;
        return Status;
    }

    std::mutex m_CreateLock;
};

}

HRESULT
IhCreateInputSiteStatics(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<InputSiteStatics>(Factory);
}

HRESULT
IhCreateMessageDeliveryStatics(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<MessageDeliveryStatics>(Factory);
}

/* Lets go of the island window class once no input site is left */
void
IhReleaseWindowClass() noexcept
{
    MessageAdapter::ReleaseClass();
}
