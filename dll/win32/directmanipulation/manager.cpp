/* Direct Manipulation manager and manual viewport updates. */

#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0602
#undef WINVER
#define WINVER _WIN32_WINNT
#include <windows.h>
#include <objbase.h>
#include "directmanipulation.h"

extern "C" BOOL WINAPI GetPointerInfo(_In_ UINT32 PointerId, _Out_ POINTER_INFO *Info);

static LONG Objects;
static const HRESULT InvalidState = HRESULT_FROM_WIN32(ERROR_INVALID_STATE);

static HRESULT
ReturnInterface(
    _In_opt_ IUnknown *Interface,
    _COM_Outptr_ void **Result)
{
    if (!Result)
        return E_POINTER;
    *Result = Interface;
    if (!Interface)
        return E_NOINTERFACE;
    Interface->AddRef();
    return S_OK;
}

template<class T, class Interface>
class Object : public Interface
{
    LONG References;

public:
    Object() : References(1)
    {
        InterlockedIncrement(&Objects);
    }

    ~Object()
    {
        InterlockedDecrement(&Objects);
    }

    ULONG STDMETHODCALLTYPE AddRef() override
    {
        return InterlockedIncrement(&References);
    }

    ULONG STDMETHODCALLTYPE Release() override
    {
        LONG Count = InterlockedDecrement(&References);
        if (!Count)
            delete static_cast<T *>(this);
        return Count;
    }
};

class Viewport;

class Manager final : public Object<Manager, IDirectManipulationManager2>,
                      public IDirectManipulationUpdateManager
{
    typedef Object<Manager, IDirectManipulationManager2> Base;
    friend class Viewport;
    CRITICAL_SECTION Lock;
    Viewport *First;
    HWND ActiveWindow;

public:
    Manager() : First(NULL), ActiveWindow(NULL)
    {
        InitializeCriticalSection(&Lock);
    }

    ~Manager()
    {
        DeleteCriticalSection(&Lock);
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return Base::AddRef(); }
    ULONG STDMETHODCALLTYPE Release() override { return Base::Release(); }

    HRESULT
    STDMETHODCALLTYPE
    QueryInterface(
        _In_ REFIID Iid,
        _COM_Outptr_ void **Result) override
    {
        if (Iid == IID_IUnknown || Iid == IID_IDirectManipulationManager ||
            Iid == IID_IDirectManipulationManager2)
            return ReturnInterface(static_cast<IDirectManipulationManager2 *>(this), Result);
        return GetUpdateManager(Iid, Result);
    }

    HRESULT
    STDMETHODCALLTYPE
    GetUpdateManager(
        _In_ REFIID Iid,
        _COM_Outptr_ void **Result) override
    {
        if (Iid == IID_IUnknown)
            return QueryInterface(Iid, Result);
        IDirectManipulationUpdateManager *UpdateManager = this;
        return ReturnInterface(Iid == IID_IDirectManipulationUpdateManager ? UpdateManager : NULL, Result);
    }

    HRESULT
    STDMETHODCALLTYPE
    Activate(
        _In_ HWND Window) override
    {
        if (!IsWindow(Window))
            return E_INVALIDARG;
        ActiveWindow = Window;
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    Deactivate(
        _In_ HWND Window) override
    {
        if (Window != ActiveWindow)
            return S_FALSE;
        ActiveWindow = NULL;
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    CreateViewport(
        _In_opt_ IDirectManipulationFrameInfoProvider *Provider,
        _In_ HWND Window,
        _In_ REFIID Iid,
        _COM_Outptr_ void **Result) override;

    HRESULT
    STDMETHODCALLTYPE
    Update(
        _In_opt_ IDirectManipulationFrameInfoProvider *Provider) override;

    HRESULT
    STDMETHODCALLTYPE
    ProcessInput(
        _In_ const MSG *Message,
        _Out_ BOOL *Handled) override
    {
        if (!Message || !Handled)
            return E_POINTER;
        *Handled = FALSE;
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    RegisterHitTestTarget(
        _In_ HWND Window,
        _In_ HWND Target,
        _In_ DWORD Type) override
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    CreateContent(
        _In_opt_ IDirectManipulationFrameInfoProvider *Provider,
        _In_ REFCLSID ClassId,
        _In_ REFIID Iid,
        _COM_Outptr_ void **Result) override
    {
        return CreateBehavior(ClassId, Iid, Result);
    }

    HRESULT
    STDMETHODCALLTYPE
    CreateBehavior(
        _In_ REFCLSID ClassId,
        _In_ REFIID Iid,
        _COM_Outptr_ void **Result) override
    {
        if (!Result)
            return E_POINTER;
        *Result = NULL;
        return CLASS_E_CLASSNOTAVAILABLE;
    }

    HRESULT
    STDMETHODCALLTYPE
    RegisterWaitHandleCallback(
        _In_ HANDLE Event,
        _In_ IDirectManipulationUpdateHandler *Handler,
        _Out_ DWORD *Cookie) override
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    UnregisterWaitHandleCallback(
        _In_ DWORD Cookie) override
    {
        return E_INVALIDARG;
    }
};

class Tag
{
    IUnknown *Value;
    UINT Number;

public:
    Tag() : Value(NULL), Number(0) {}
    ~Tag() { Set(NULL, 0); }

    HRESULT
    Set(
        _In_opt_ IUnknown *NewValue,
        _In_ UINT Id)
    {
        IUnknown *Old = Value;
        if (NewValue)
            NewValue->AddRef();
        Value = NewValue;
        Number = Id;
        if (Old)
            Old->Release();
        return S_OK;
    }

    HRESULT
    Get(
        _In_ REFIID Iid,
        _COM_Outptr_opt_ void **Result,
        _Out_opt_ UINT *Id)
    {
        if (Id)
            *Id = Number;
        if (!Result)
            return Id ? S_OK : E_POINTER;
        *Result = NULL;
        return Value ? Value->QueryInterface(Iid, Result) : S_OK;
    }
};

class Content final : public IDirectManipulationContent
{
    IDirectManipulationViewport *Parent;
    Tag Data;
    RECT Bounds;

public:
    float Matrix[6];

    explicit Content(_In_ IDirectManipulationViewport *Owner) :
        Parent(Owner), Bounds{}, Matrix{1, 0, 0, 1, 0, 0} {}

    ULONG STDMETHODCALLTYPE AddRef() override { return Parent->AddRef(); }
    ULONG STDMETHODCALLTYPE Release() override { return Parent->Release(); }

    HRESULT
    STDMETHODCALLTYPE
    QueryInterface(
        _In_ REFIID Iid,
        _COM_Outptr_ void **Result) override
    {
        return ReturnInterface(Iid == IID_IUnknown || Iid == IID_IDirectManipulationContent ? this : NULL, Result);
    }

    HRESULT
    STDMETHODCALLTYPE
    GetViewport(
        _In_ REFIID Iid,
        _COM_Outptr_ void **Result) override
    {
        return Parent->QueryInterface(Iid, Result);
    }

    HRESULT
    STDMETHODCALLTYPE
    GetContentRect(
        _Out_ RECT *Rect) override
    {
        if (!Rect)
            return E_POINTER;
        if (IsRectEmpty(&Bounds))
            return UI_E_VALUE_NOT_SET;
        *Rect = Bounds;
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    SetContentRect(
        _In_ const RECT *Rect) override
    {
        if (!Rect)
            return E_POINTER;
        Bounds = *Rect;
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    GetTag(
        _In_ REFIID Iid,
        _COM_Outptr_opt_ void **Result,
        _Out_opt_ UINT *Id) override
    {
        return Data.Get(Iid, Result, Id);
    }

    HRESULT
    STDMETHODCALLTYPE
    SetTag(
        _In_opt_ IUnknown *Value,
        _In_ UINT Id) override
    {
        return Data.Set(Value, Id);
    }

    HRESULT
    STDMETHODCALLTYPE
    GetContentTransform(
        _Out_writes_(Count) float *Transform,
        _In_ DWORD Count) override
    {
        if (!Transform)
            return E_POINTER;
        if (Count != ARRAYSIZE(Matrix))
            return E_INVALIDARG;
        CopyMemory(Transform, Matrix, sizeof(Matrix));
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    GetOutputTransform(
        _Out_writes_(Count) float *Transform,
        _In_ DWORD Count) override
    {
        return GetContentTransform(Transform, Count);
    }

    HRESULT
    STDMETHODCALLTYPE
    SyncContentTransform(
        _In_reads_(Count) const float *Transform,
        _In_ DWORD Count) override
    {
        if (!Transform)
            return E_POINTER;
        if (Count != ARRAYSIZE(Matrix))
            return E_INVALIDARG;
        CopyMemory(Matrix, Transform, sizeof(Matrix));
        return S_OK;
    }
};

class Viewport final : public IDirectManipulationViewport2
{
    friend class Manager;

    struct Subscription
    {
        Subscription *Next;
        IDirectManipulationViewportEventHandler *Handler;
        DWORD Cookie;
    };

    Manager *Owner;
    Viewport *Next;
    LONG References;
    HWND Window;
    Content Primary;
    Tag Data;
    RECT Bounds;
    DIRECTMANIPULATION_STATUS State;
    DIRECTMANIPULATION_STATUS Reported;
    Subscription *Handlers;
    DWORD LastCookie;
    DWORD Configuration;
    DWORD Options;
    UINT Contact;
    POINT Position;
    bool Abandoned;
    bool Dirty;

    void ClearHandlers()
    {
        while (Handlers)
            RemoveEventHandler(Handlers->Cookie);
    }

    void SampleContact()
    {
        POINTER_INFO Info;
        if (!GetPointerInfo(Contact, &Info) ||
            (Info.pointerFlags & (POINTER_FLAG_UP | POINTER_FLAG_CANCELED)))
        {
            ReleaseAllContacts();
            return;
        }

        const POINT Current = Info.ptPixelLocation;
        LONG Dx = (Configuration & DIRECTMANIPULATION_CONFIGURATION_TRANSLATION_X) ? Current.x - Position.x : 0;
        LONG Dy = (Configuration & DIRECTMANIPULATION_CONFIGURATION_TRANSLATION_Y) ? Current.y - Position.y : 0;
        Position = Current;
        if (Dx || Dy)
        {
            Primary.Matrix[4] += static_cast<float>(Dx);
            Primary.Matrix[5] += static_cast<float>(Dy);
            Dirty = true;
        }
    }

    bool Dispatch()
    {
        if (Abandoned)
            return false;
        if (Contact && Owner->ActiveWindow == Window)
            SampleContact();

        DIRECTMANIPULATION_STATUS Previous = Reported;
        DIRECTMANIPULATION_STATUS Current = State;
        bool Changed = Dirty;
        if (!Changed && Previous == Current)
            return false;

        Dirty = false;
        Reported = Current;
        /* Callbacks may remove themselves, add a handler or abandon the viewport. */
        DWORD Limit = LastCookie;
        while (!Abandoned)
        {
            Subscription *Entry = Handlers;
            while (Entry && Entry->Cookie > Limit)
                Entry = Entry->Next;
            if (!Entry)
                break;
            Limit = Entry->Cookie - 1;
            IDirectManipulationViewportEventHandler *Handler = Entry->Handler;
            Handler->AddRef();
            if (Current != Previous)
                Handler->OnViewportStatusChanged(this, Current, Previous);
            if (!Abandoned && Changed)
                Handler->OnContentUpdated(this, &Primary);
            Handler->Release();
        }
        return true;
    }

public:
    Viewport(
        _In_ Manager *Parent,
        _In_ HWND Target) :
        Owner(Parent), References(1), Window(Target), Primary(this), Bounds{},
        State(DIRECTMANIPULATION_BUILDING), Reported(State), Handlers(NULL),
        LastCookie(0), Configuration(0), Options(0), Contact(0), Position{},
        Abandoned(false), Dirty(false)
    {
        Owner->AddRef();
        EnterCriticalSection(&Owner->Lock);
        Next = Owner->First;
        Owner->First = this;
        LeaveCriticalSection(&Owner->Lock);
    }

    ULONG STDMETHODCALLTYPE AddRef() override
    {
        return InterlockedIncrement(&References);
    }

    ULONG STDMETHODCALLTYPE Release() override
    {
        Manager *Parent = Owner;
        EnterCriticalSection(&Parent->Lock);
        LONG Count = InterlockedDecrement(&References);
        if (!Count)
        {
            Viewport **Link = &Parent->First;
            while (*Link != this)
                Link = &(*Link)->Next;
            *Link = Next;
        }
        LeaveCriticalSection(&Parent->Lock);
        if (!Count)
        {
            ClearHandlers();
            delete this;
            Parent->Release();
        }
        return Count;
    }

    HRESULT
    STDMETHODCALLTYPE
    QueryInterface(
        _In_ REFIID Iid,
        _COM_Outptr_ void **Result) override
    {
        if (Iid == IID_IUnknown || Iid == IID_IDirectManipulationViewport ||
            Iid == IID_IDirectManipulationViewport2)
            return ReturnInterface(this, Result);
        return ReturnInterface(NULL, Result);
    }

    HRESULT STDMETHODCALLTYPE Enable() override
    {
        if (Abandoned)
            return InvalidState;
        if (State == DIRECTMANIPULATION_BUILDING || State == DIRECTMANIPULATION_DISABLED)
            State = DIRECTMANIPULATION_ENABLED;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Disable() override
    {
        if (Abandoned)
            return InvalidState;
        Contact = 0;
        State = DIRECTMANIPULATION_DISABLED;
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    SetContact(
        _In_ UINT PointerId) override
    {
        if (Abandoned || Owner->ActiveWindow != Window ||
            State == DIRECTMANIPULATION_BUILDING || State == DIRECTMANIPULATION_DISABLED)
            return InvalidState;
        if (!PointerId || (Contact && PointerId != Contact))
            return E_INVALIDARG;
        POINTER_INFO Info;
        if (!GetPointerInfo(PointerId, &Info))
            return HRESULT_FROM_WIN32(GetLastError());
        Position = Info.ptPixelLocation;
        Contact = PointerId;
        State = DIRECTMANIPULATION_RUNNING;
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    ReleaseContact(
        _In_ UINT PointerId) override
    {
        if (!Contact || Contact != PointerId)
            return E_INVALIDARG;
        return ReleaseAllContacts();
    }

    HRESULT STDMETHODCALLTYPE ReleaseAllContacts() override
    {
        if (Abandoned)
            return InvalidState;
        Contact = 0;
        if (State == DIRECTMANIPULATION_RUNNING)
            State = DIRECTMANIPULATION_READY;
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    GetStatus(
        _Out_ DIRECTMANIPULATION_STATUS *Status) override
    {
        if (!Status)
            return E_POINTER;
        *Status = State;
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    GetTag(
        _In_ REFIID Iid,
        _COM_Outptr_opt_ void **Result,
        _Out_opt_ UINT *Id) override
    {
        return Data.Get(Iid, Result, Id);
    }

    HRESULT
    STDMETHODCALLTYPE
    SetTag(
        _In_opt_ IUnknown *Value,
        _In_ UINT Id) override
    {
        return Abandoned ? InvalidState : Data.Set(Value, Id);
    }

    HRESULT
    STDMETHODCALLTYPE
    GetViewportRect(
        _Out_ RECT *Rect) override
    {
        if (!Rect)
            return E_POINTER;
        *Rect = Bounds;
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    SetViewportRect(
        _In_ const RECT *Rect) override
    {
        if (Abandoned)
            return InvalidState;
        if (!Rect)
            return E_POINTER;
        if (IsRectEmpty(Rect))
            return E_INVALIDARG;
        Bounds = *Rect;
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    ZoomToRect(
        _In_ float Left,
        _In_ float Top,
        _In_ float Right,
        _In_ float Bottom,
        _In_ BOOL Animate) override
    {
        if (Abandoned || IsRectEmpty(&Bounds))
            return InvalidState;
        if (!(Right > Left && Bottom > Top))
            return E_INVALIDARG;
        if (Animate)
            return E_NOTIMPL;
        float X = (static_cast<float>(Bounds.right) - Bounds.left) / (Right - Left);
        float Y = (static_cast<float>(Bounds.bottom) - Bounds.top) / (Bottom - Top);
        float Scale = min(X, Y);
        float Matrix[] = {Scale, 0, 0, Scale, Bounds.left - Left * Scale, Bounds.top - Top * Scale};
        Primary.SyncContentTransform(Matrix, ARRAYSIZE(Matrix));
        if (State == DIRECTMANIPULATION_ENABLED)
            Reported = State = DIRECTMANIPULATION_READY;
        /* A synchronous zoom has no animation to schedule. */
        return S_FALSE;
    }

    HRESULT
    STDMETHODCALLTYPE
    GetPrimaryContent(
        _In_ REFIID Iid,
        _COM_Outptr_ void **Result) override
    {
        return Primary.QueryInterface(Iid, Result);
    }

    HRESULT
    STDMETHODCALLTYPE
    SetViewportOptions(
        _In_ DWORD Flags) override
    {
        if (Abandoned)
            return InvalidState;
        if (Flags & ~0x1fu)
            return E_INVALIDARG;
        Options = Flags;
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    ActivateConfiguration(
        _In_ DWORD Flags) override
    {
        if (Abandoned)
            return InvalidState;
        if (Flags & ~0x3b7u)
            return E_INVALIDARG;
        Configuration = Flags;
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    AddEventHandler(
        _In_opt_ HWND Target,
        _In_ IDirectManipulationViewportEventHandler *Handler,
        _Out_ DWORD *Cookie) override
    {
        if (!Cookie || !Handler)
            return E_POINTER;
        *Cookie = 0;
        if (Abandoned)
            return InvalidState;
        if (Target && !IsWindow(Target))
            return E_INVALIDARG;
        if (LastCookie == MAXDWORD)
            return E_OUTOFMEMORY;
        Subscription *Entry = new Subscription;
        if (!Entry)
            return E_OUTOFMEMORY;
        Handler->AddRef();
        Entry->Handler = Handler;
        Entry->Cookie = ++LastCookie;
        if (!Handlers)
            Reported = State;
        Entry->Next = Handlers;
        Handlers = Entry;
        *Cookie = Entry->Cookie;
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    RemoveEventHandler(
        _In_ DWORD Cookie) override
    {
        Subscription **Link = &Handlers;
        while (*Link && (*Link)->Cookie != Cookie)
            Link = &(*Link)->Next;
        if (!*Link)
            return E_INVALIDARG;
        Subscription *Entry = *Link;
        *Link = Entry->Next;
        Entry->Handler->Release();
        delete Entry;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Stop() override
    {
        return ReleaseAllContacts();
    }

    HRESULT STDMETHODCALLTYPE Abandon() override
    {
        if (Abandoned)
            return InvalidState;
        Abandoned = true;
        Contact = 0;
        State = DIRECTMANIPULATION_DISABLED;
        ClearHandlers();
        Data.Set(NULL, 0);
        Primary.SetTag(NULL, 0);
        return S_OK;
    }


    HRESULT
    STDMETHODCALLTYPE
    SetViewportTransform(
        _In_reads_(Count) const float *,
        _In_ DWORD Count) override
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    SyncDisplayTransform(
        _In_reads_(Count) const float *,
        _In_ DWORD Count) override
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    AddContent(
        _In_ IDirectManipulationContent *) override
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    RemoveContent(
        _In_ IDirectManipulationContent *) override
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    AddConfiguration(
        _In_ DWORD) override
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    RemoveConfiguration(
        _In_ DWORD) override
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    SetManualGesture(
        _In_ DWORD) override
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    SetChaining(
        _In_ DWORD) override
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    SetInputMode(
        _In_ DWORD) override
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    SetUpdateMode(
        _In_ DWORD) override
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    AddBehavior(
        _In_ IUnknown *,
        _Out_ DWORD *) override
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    RemoveBehavior(
        _In_ DWORD) override
    {
        return E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE RemoveAllBehaviors() override { return S_OK; }
};

HRESULT
STDMETHODCALLTYPE
Manager::CreateViewport(
    _In_opt_ IDirectManipulationFrameInfoProvider *Provider,
    _In_ HWND Window,
    _In_ REFIID Iid,
    _COM_Outptr_ void **Result)
{
    if (!Result)
        return E_POINTER;
    *Result = NULL;
    if (!IsWindow(Window))
        return E_INVALIDARG;
    if (Provider)
        return E_NOTIMPL;
    Viewport *View = new Viewport(this, Window);
    if (!View)
        return E_OUTOFMEMORY;
    HRESULT Status = View->QueryInterface(Iid, Result);
    View->Release();
    return Status;
}

HRESULT
STDMETHODCALLTYPE
Manager::Update(
    _In_opt_ IDirectManipulationFrameInfoProvider *Provider)
{
    /* Hold references across callbacks without keeping the list locked. */
    EnterCriticalSection(&Lock);
    SIZE_T Count = 0;
    for (Viewport *View = First; View; View = View->Next)
        ++Count;
    if (!Count)
    {
        LeaveCriticalSection(&Lock);
        return S_FALSE;
    }

    Viewport *Local[4];
    Viewport **Views = Count <= ARRAYSIZE(Local) ? Local : new Viewport *[Count];
    if (!Views)
    {
        LeaveCriticalSection(&Lock);
        return E_OUTOFMEMORY;
    }
    Count = 0;
    for (Viewport *View = First; View; View = View->Next)
    {
        View->AddRef();
        Views[Count++] = View;
    }
    LeaveCriticalSection(&Lock);

    HRESULT Status = S_FALSE;
    for (SIZE_T Index = 0; Index < Count; ++Index)
    {
        if (Views[Index]->Dispatch())
            Status = S_OK;
        Views[Index]->Release();
    }
    if (Views != Local)
        delete[] Views;
    return Status;
}

class Factory final : public Object<Factory, IClassFactory>
{
public:
    HRESULT
    STDMETHODCALLTYPE
    QueryInterface(
        _In_ REFIID Iid,
        _COM_Outptr_ void **Result) override
    {
        return ReturnInterface(Iid == IID_IUnknown || Iid == IID_IClassFactory ? this : NULL, Result);
    }

    HRESULT
    STDMETHODCALLTYPE
    CreateInstance(
        _In_opt_ IUnknown *Outer,
        _In_ REFIID Iid,
        _COM_Outptr_ void **Result) override
    {
        if (!Result)
            return E_POINTER;
        *Result = NULL;
        if (Outer)
            return CLASS_E_NOAGGREGATION;
        Manager *Instance = new Manager;
        if (!Instance)
            return E_OUTOFMEMORY;
        HRESULT Status = Instance->QueryInterface(Iid, Result);
        Instance->Release();
        return Status;
    }

    HRESULT
    STDMETHODCALLTYPE
    LockServer(
        _In_ BOOL Lock) override
    {
        if (Lock)
            InterlockedIncrement(&Objects);
        else
            InterlockedDecrement(&Objects);
        return S_OK;
    }
};

extern "C" HRESULT
WINAPI
DllGetClassObject(
    _In_ REFCLSID ClassId,
    _In_ REFIID Iid,
    _COM_Outptr_ void **Result)
{
    if (!Result)
        return E_POINTER;
    *Result = NULL;
    if (ClassId != CLSID_DirectManipulationManager)
        return CLASS_E_CLASSNOTAVAILABLE;
    Factory *Instance = new Factory;
    if (!Instance)
        return E_OUTOFMEMORY;
    HRESULT Status = Instance->QueryInterface(Iid, Result);
    Instance->Release();
    return Status;
}

extern "C" HRESULT
WINAPI
DllCanUnloadNow(VOID)
{
    return Objects ? S_FALSE : S_OK;
}
