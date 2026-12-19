#define SECURITY_WIN32
#include "control.h"
#include "transport.h"
#include <strsafe.h>

template<typename T>
static HRESULT
ReadProperty(
    _Out_ T *Result,
    _In_ T Value)
{
    if (!Result)
        return E_POINTER;
    *Result = Value;
    return S_OK;
}

static HRESULT
ReadString(
    _Out_ BSTR *Result,
    _In_opt_ PCWSTR Text)
{
    if (!Result)
        return E_POINTER;
    *Result = SysAllocString(Text ? Text : L"");
    return *Result ? S_OK : E_OUTOFMEMORY;
}

static HRESULT
ReplaceString(
    _Inout_ BSTR *Destination,
    _In_opt_ BSTR Value)
{
    BSTR Copy = SysAllocStringLen(Value, SysStringLen(Value));
    if (!Copy)
        return E_OUTOFMEMORY;
    SysFreeString(*Destination);
    *Destination = Copy;
    return S_OK;
}

class Control : public IMsRdpClient,
                public IOleObject,
                public IOleInPlaceObject,
                public IOleInPlaceActiveObject,
                public IViewObject2,
                public IPersistStreamInit,
                public IConnectionPointContainer,
                public IConnectionPoint
{
    LONG References = 1;
    HWND Window = NULL;
    WNDPROC StaticProc = NULL;
    IOleClientSite *Site = NULL;
    IOleInPlaceSite *ActiveSite = NULL;
    IAdviseSink *ViewSink = NULL;
    DWORD ViewFlags = 0;
    BOOL UIActive = FALSE;
    SIZEL Extent = {21167, 15875};
    IDispatch *Events = NULL;
    DWORD Cookie = 0;
    BSTR Server = NULL;
    BSTR Domain = NULL;
    BSTR UserName = NULL;
    BSTR DisconnectedText = NULL;
    BSTR ConnectingText = NULL;
    LONG DesktopWidth = 800;
    LONG DesktopHeight = 600;
    LONG StartConnected = 0;
    BSTR FullScreenTitle = NULL;
    LONG ColorDepth = 32;
    VARIANT_BOOL FullScreen = 0;

    Rdp::Attempt *Pending = NULL;
    LONG ExtendedReason = 0;

    class ConnectionSettings : public IDispatch
    {
        Control *Parent;

    public:
        LONG Port = 3389;
        LONG AuthenticationLevel = 1;
        bool Admin = false;
        bool PublicMode = false;

        explicit
        ConnectionSettings(
            _In_ Control *Owner) : Parent(Owner)
        {
        }

        HRESULT
        STDMETHODCALLTYPE
        QueryInterface(
            _In_ REFIID Iid,
            _COM_Outptr_ void **Object)
        {
            if (!Object)
                return E_POINTER;
            *Object = NULL;
            if (Iid != IID_IUnknown && Iid != IID_IDispatch)
                return E_NOINTERFACE;
            *Object = static_cast<IDispatch *>(this);
            AddRef();
            return S_OK;
        }

        ULONG STDMETHODCALLTYPE AddRef()
        {
            return Parent->AddRef();
        }

        ULONG STDMETHODCALLTYPE Release()
        {
            return Parent->Release();
        }

        HRESULT
        STDMETHODCALLTYPE
        GetTypeInfoCount(
            _Out_ UINT *Count)
        {
            return ReadProperty(Count, 0u);
        }

        HRESULT
        STDMETHODCALLTYPE
        GetTypeInfo(
            _In_ UINT Index,
            _In_ LCID Locale,
            _Out_ ITypeInfo **Info)
        {
            if (!Info)
                return E_POINTER;
            *Info = NULL;
            return DISP_E_BADINDEX;
        }

        HRESULT
        STDMETHODCALLTYPE
        GetIDsOfNames(
            _In_ REFIID Iid,
            _In_reads_(Count) LPOLESTR *Names,
            _In_ UINT Count,
            _In_ LCID Locale,
            _Out_writes_(Count) DISPID *Ids)
        {
            if (Iid != IID_NULL)
                return DISP_E_UNKNOWNINTERFACE;
            if (!Names || !Ids || !Count)
                return E_INVALIDARG;
            for (UINT Index = 0; Index < Count; ++Index)
                Ids[Index] = DISPID_UNKNOWN;
            if (!_wcsicmp(*Names, L"RDPPort"))
                *Ids = 108;
            else if (!_wcsicmp(*Names, L"AuthenticationLevel"))
                *Ids = 212;
            else if (!_wcsicmp(*Names, L"ConnectToServerConsole"))
                *Ids = 178;
            else if (!_wcsicmp(*Names, L"ConnectToAdministerServer"))
                *Ids = 227;
            else if (!_wcsicmp(*Names, L"PublicMode"))
                *Ids = 217;
            return Count == 1 && *Ids != DISPID_UNKNOWN ? S_OK : DISP_E_UNKNOWNNAME;
        }

        HRESULT
        STDMETHODCALLTYPE
        Invoke(
            _In_ DISPID Id,
            _In_ REFIID Iid,
            _In_ LCID Locale,
            _In_ WORD Flags,
            _In_ DISPPARAMS *Args,
            _Out_opt_ VARIANT *Result,
            _Out_opt_ EXCEPINFO *Exception,
            _Out_opt_ UINT *Error)
        {
            if (Iid != IID_NULL)
                return DISP_E_UNKNOWNINTERFACE;
            if (Id != 108 && Id != 178 && Id != 212 && Id != 217 && Id != 227)
                return DISP_E_MEMBERNOTFOUND;
            if (!Args)
                return E_POINTER;
            if (Flags & DISPATCH_PROPERTYGET)
            {
                if (!Result || Args->cArgs)
                    return E_INVALIDARG;
                VariantInit(Result);
                if (Id == 108 || Id == 212)
                {
                    V_VT(Result) = VT_I4;
                    V_I4(Result) = Id == 108 ? Port : AuthenticationLevel;
                }
                else
                {
                    V_VT(Result) = VT_BOOL;
                    V_BOOL(Result) = (Id == 217 ? PublicMode : Admin) ? VARIANT_TRUE : VARIANT_FALSE;
                }
                return S_OK;
            }
            if (!(Flags & DISPATCH_PROPERTYPUT))
                return DISP_E_MEMBERNOTFOUND;
            if (Parent->Pending)
                return E_UNEXPECTED;
            if (Args->cArgs != 1 || !Args->rgvarg)
                return DISP_E_BADPARAMCOUNT;
            VARIANT *Value = Args->rgvarg;
            if (Id == 108 || Id == 212)
            {
                if (V_VT(Value) != VT_I4)
                    return DISP_E_TYPEMISMATCH;
                if (V_I4(Value) < 1 || V_I4(Value) > (Id == 108 ? 65535 : 2))
                    return E_INVALIDARG;
                if (Id == 108)
                    Port = V_I4(Value);
                else
                    AuthenticationLevel = V_I4(Value);
            }
            else
            {
                if (V_VT(Value) != VT_BOOL)
                    return DISP_E_TYPEMISMATCH;
                if (Id == 217)
                    PublicMode = V_BOOL(Value) != VARIANT_FALSE;
                else
                    Admin = V_BOOL(Value) != VARIANT_FALSE;
            }
            return S_OK;
        }
    } Options;

    void
    Fire(
        _In_ DISPID Event,
        _In_opt_ VARIANT *Argument)
    {
        IDispatch *Sink = Events;
        if (!Sink)
            return;
        Sink->AddRef();
        DISPPARAMS Parameters = {Argument, NULL, Argument ? 1u : 0u, 0};
        Sink->Invoke(Event, IID_NULL, LOCALE_USER_DEFAULT, DISPATCH_METHOD,
                     &Parameters, NULL, NULL, NULL);
        Sink->Release();
    }

    static void
    QueueInput(
        _Inout_ Rdp::Attempt *Job,
        _In_ const Rdp::Input &Event)
    {
        EnterCriticalSection(&Job->Lock);
        ULONG Capacity = ARRAYSIZE(Job->Queue);
        ULONG Tail = (Job->Head + Job->Count) % Capacity;
        ULONG Previous = (Tail + Capacity - 1) % Capacity;
        if (Event.Type == 0x8001 && Event.Flags == 0x800 && Job->Count &&
            Job->Queue[Previous].Type == Event.Type && Job->Queue[Previous].Flags == Event.Flags)
        {
            Job->Queue[Previous] = Event;
        }
        else if (Job->Count < Capacity)
        {
            Job->Queue[Tail] = Event;
            ++Job->Count;
        }
        else
        {
            SetEvent(Job->Cancel);
        }
        LeaveCriticalSection(&Job->Lock);
    }

    static void
    UpdateDevices(
        _Inout_ Rdp::Attempt *Job,
        _In_ HWND Handle)
    {
        EnterCriticalSection(&Job->Lock);
        Rdp::Graphics *Gfx = Job->State.Display;
        ULONG Epoch = Gfx && Gfx->TouchVersion && !Gfx->Suspended ? Gfx->TouchEpoch : 0;
        bool Changed = Gfx && Gfx->PointerSerial != Job->PointerSerial;
        HCURSOR Cursor = NULL;
        if (Changed)
        {
            Job->Hidden = Gfx->Pointer < 0;
            Job->PointerSerial = Gfx->PointerSerial;
            if (Gfx->Pointer > 0)
            {
                Rdp::PointerShape *Image = Gfx->Shapes[Gfx->Pointer - 1];
                ICONINFO Info = {};
                Info.xHotspot = Image->X;
                Info.yHotspot = Image->Y;
                Info.hbmMask = CreateBitmap(Image->Width, Image->Height, 1, 1, Image->Mask);
                Info.hbmColor = CreateBitmap(Image->Width, Image->Height, 1, 32, Image->Pixels);
                if (Info.hbmMask && Info.hbmColor)
                    Cursor = (HCURSOR)CreateIconIndirect(&Info);
                if (Info.hbmColor)
                    DeleteObject(Info.hbmColor);
                if (Info.hbmMask)
                    DeleteObject(Info.hbmMask);
            }
        }
        LeaveCriticalSection(&Job->Lock);
        if (Changed)
        {
            HCURSOR Previous = Job->Cursor;
            Job->Cursor = Cursor;
            POINT Location;
            if (GetCursorPos(&Location) && WindowFromPoint(Location) == Handle)
                SetCursor(Job->Hidden ? NULL : Cursor ? Cursor : LoadCursorW(NULL, IDC_ARROW));
            if (Previous)
                DestroyCursor(Previous);
        }
        if (Epoch != Job->TouchEpoch || (Job->TouchWindow && Job->TouchWindow != Handle))
        {
            if (Job->TouchWindow)
                UnregisterTouchWindow(Job->TouchWindow);
            Job->TouchWindow = Epoch && RegisterTouchWindow(Handle, 0) ? Handle : NULL;
            Job->TouchEpoch = Epoch;
            Job->LastTouch = 0;
            ZeroMemory(Job->ActiveContacts, sizeof(Job->ActiveContacts));
        }
    }

    static void
    SendContacts(
        _Inout_ Rdp::Attempt *Job,
        _In_ bool Cancel)
    {
        Rdp::Input Event = {};
        Event.Type = 0x9000;
        Event.Epoch = Job->TouchEpoch;
        for (ULONG Index = 0; Index < ARRAYSIZE(Job->ActiveContacts); ++Index)
        {
            Rdp::Contact &Point = Job->ActiveContacts[Index];
            if (!Point.Flags)
                continue;
            if (Cancel)
                Point.Flags = 0x24;
            Event.Contacts[Event.A++] = Point;
            Point.Flags = Point.Flags & 4 ? 0 : 0x1a;
        }
        if (Event.A)
        {
            DWORD Time = GetMessageTime();
            Event.FrameDelay = Job->LastTouch ? Time - Job->LastTouch : 0;
            Job->LastTouch = Time;
            QueueInput(Job, Event);
        }
    }

    static void
    TouchInput(
        _Inout_ Rdp::Attempt *Job,
        _In_ HWND Handle,
        _In_ HTOUCHINPUT Packet,
        _In_ ULONG Count)
    {
        TOUCHINPUT Points[128];
        RECT Area;
        bool Valid = Count && Count <= ARRAYSIZE(Points) && GetClientRect(Handle, &Area) &&
                     Area.right && Area.bottom && GetTouchInputInfo(Packet, Count, Points, sizeof(*Points));
        CloseTouchInputHandle(Packet);
        if (!Valid)
        {
            SendContacts(Job, true);
            return;
        }
        bool Changed = false;
        for (ULONG Index = 0; Index < Count; ++Index)
        {
            const TOUCHINPUT &Raw = Points[Index];
            if (Changed && Raw.dwTime != Points[Index - 1].dwTime)
            {
                SendContacts(Job, false);
                Changed = false;
            }
            if (Raw.dwFlags & TOUCHEVENTF_PALM)
                continue;
            ULONG Slot = 0;
            ULONG Limit = ARRAYSIZE(Job->ActiveContacts);
            while (Slot < Limit && (!Job->ActiveContacts[Slot].Flags ||
                   Job->ContactId[Slot] != Raw.dwID || Job->Digitizer[Slot] != Raw.hSource))
            {
                ++Slot;
            }
            if (Slot == Limit)
            {
                if (!(Raw.dwFlags & TOUCHEVENTF_DOWN))
                    continue;
                Slot = 0;
                while (Slot < Limit && Job->ActiveContacts[Slot].Flags)
                    ++Slot;
                if (Slot == Limit)
                    continue;
                Job->ContactId[Slot] = Raw.dwID;
                Job->Digitizer[Slot] = Raw.hSource;
            }
            Rdp::Contact &Point = Job->ActiveContacts[Slot];
            if (Point.Flags == 0x19 || Point.Flags == 4)
                SendContacts(Job, false);
            POINT Position = {Raw.x / 100, Raw.y / 100};
            ScreenToClient(Handle, &Position);
            Point.X = (USHORT)(max(0, min(Position.x, Area.right - 1)) * Job->State.Width / Area.right);
            Point.Y = (USHORT)(max(0, min(Position.y, Area.bottom - 1)) * Job->State.Height / Area.bottom);
            Point.Id = (BYTE)Slot;
            Point.Flags = Raw.dwFlags & TOUCHEVENTF_UP ? 4 : Raw.dwFlags & TOUCHEVENTF_DOWN ? 0x19 : 0x1a;
            Changed = true;
        }
        if (Changed)
            SendContacts(Job, false);
    }

    static bool
    RouteInput(
        _Inout_ Rdp::Attempt *Job,
        _In_ HWND Handle,
        _In_ UINT Message,
        _In_ WPARAM WParam,
        _In_ LPARAM LParam)
    {
        Rdp::Input Event = {};
        if (Message == WM_TOUCH && Job->TouchWindow == Handle)
        {
            TouchInput(Job, Handle, (HTOUCHINPUT)LParam, LOWORD(WParam));
            return true;
        }
        if (Message == WM_KILLFOCUS || Message == WM_CANCELMODE || Message == WM_CAPTURECHANGED)
        {
            static const USHORT Flags[] = {0x1000, 0x2000, 0x4000, 1, 2};
            Event.A = Job->MouseX;
            Event.B = Job->MouseY;
            for (ULONG Index = 0; Index < ARRAYSIZE(Flags); ++Index)
            {
                if (!(Job->Buttons & Flags[Index]))
                    continue;
                Event.Type = Index < 3 ? 0x8001 : 0x8002;
                Event.Flags = Flags[Index];
                QueueInput(Job, Event);
            }
            Job->Buttons = 0;
            if (Message == WM_CAPTURECHANGED)
                return false;
            Event.B = 0;
            SendContacts(Job, true);
            for (ULONG Index = 0; Index < ARRAYSIZE(Job->Held); ++Index)
            {
                if (!Job->Held[Index])
                    continue;
                Event.Type = 4;
                Event.Flags = 0x8000 | (Index & 0x100);
                Event.A = (USHORT)(Index & 255);
                QueueInput(Job, Event);
                Job->Held[Index] = 0;
            }
            return false;
        }
        if (Message == WM_KEYDOWN || Message == WM_SYSKEYDOWN ||
            Message == WM_KEYUP || Message == WM_SYSKEYUP)
        {
            Event.Type = 4;
            if (WParam == VK_PAUSE)
            {
                if (Message == WM_KEYDOWN || Message == WM_SYSKEYDOWN)
                {
                    for (ULONG Index = 0; Index < 4; ++Index)
                    {
                        Event.A = Index & 1 ? 0x45 : 0x1d;
                        Event.Flags = (Index & 1 ? 0 : 0x200) | (Index >= 2 ? 0x8000 : 0);
                        QueueInput(Job, Event);
                    }
                }
                return true;
            }
            Event.A = (USHORT)((LParam >> 16) & 255);
            if (LParam & (1L << 24))
                Event.Flags = 0x100;
            if (Message == WM_KEYUP || Message == WM_SYSKEYUP)
                Event.Flags |= 0x8000;
            if (!Event.A)
                return false;
            Job->Held[Event.A | (Event.Flags & 0x100)] = !(Event.Flags & 0x8000);
        }
        else if (Message == WM_UNICHAR || (Message == WM_CHAR && !(LParam & 0xff0000)))
        {
            if (WParam > 0x10ffff)
                return false;
            Event.Type = 5;
            if (WParam > 0xffff)
            {
                WParam -= 0x10000;
                Event.A = (USHORT)(0xd800 + (WParam >> 10));
                QueueInput(Job, Event);
                Event.Flags = 0x8000;
                QueueInput(Job, Event);
                Event.Flags = 0;
                WParam = 0xdc00 | (WParam & 0x3ff);
            }
            Event.A = (USHORT)WParam;
            QueueInput(Job, Event);
            Event.Flags = 0x8000;
        }
        else if (Message == WM_SETFOCUS)
        {
            Event.A = (GetKeyState(VK_SCROLL) & 1) |
                      ((GetKeyState(VK_NUMLOCK) & 1) << 1) |
                      ((GetKeyState(VK_CAPITAL) & 1) << 2);
        }
        else
        {
            if (Job->TouchWindow && Message >= WM_MOUSEFIRST && Message <= WM_MOUSELAST &&
                (GetMessageExtraInfo() & 0xffffff80) == 0xff515780)
            {
                return true;
            }
            Event.Type = 0x8001;
            POINT Point = {(SHORT)LOWORD(LParam), (SHORT)HIWORD(LParam)};
            if (Message == WM_LBUTTONDBLCLK || Message == WM_RBUTTONDBLCLK ||
                Message == WM_MBUTTONDBLCLK || Message == WM_XBUTTONDBLCLK)
            {
                Message -= 2;
            }
            switch (Message)
            {
                case WM_MOUSEMOVE:
                    Event.Flags = 0x0800;
                    break;
                case WM_LBUTTONDOWN:
                case WM_LBUTTONUP:
                    Event.Flags = 0x1000;
                    break;
                case WM_RBUTTONDOWN:
                case WM_RBUTTONUP:
                    Event.Flags = 0x2000;
                    break;
                case WM_MBUTTONDOWN:
                case WM_MBUTTONUP:
                    Event.Flags = 0x4000;
                    break;
                case WM_XBUTTONDOWN:
                case WM_XBUTTONUP:
                    if (!(Job->State.InputFlags & 4))
                        return false;
                    Event.Type = 0x8002;
                    Event.Flags = HIWORD(WParam) == XBUTTON1 ? 1 : 2;
                    break;
                case WM_MOUSEHWHEEL:
                case WM_MOUSEWHEEL:
                    if (Message == WM_MOUSEHWHEEL && !(Job->State.InputFlags & 0x100))
                        return false;
                    ScreenToClient(Handle, &Point);
                    Event.Flags = (Message == WM_MOUSEWHEEL ? 0x0200 : 0x0400) |
                                  (max(-256, min((SHORT)HIWORD(WParam), 255)) & 0x01ff);
                    break;
                default:
                    return false;
            }
            if (Message == WM_LBUTTONDOWN || Message == WM_MBUTTONDOWN ||
                Message == WM_RBUTTONDOWN || Message == WM_XBUTTONDOWN)
            {
                SetFocus(Handle);
                SetCapture(Handle);
                Job->Buttons |= Event.Flags;
                Event.Flags |= 0x8000;
            }
            else if (Message == WM_LBUTTONUP || Message == WM_MBUTTONUP ||
                     Message == WM_RBUTTONUP || Message == WM_XBUTTONUP)
            {
                Job->Buttons &= ~Event.Flags;
                if (!Job->Buttons && GetCapture() == Handle)
                    ReleaseCapture();
            }
            RECT Area;
            if (!GetClientRect(Handle, &Area) || !Area.right || !Area.bottom)
                return false;
            Point.x = max(0, min(Point.x, Area.right - 1));
            Point.y = max(0, min(Point.y, Area.bottom - 1));
            Event.A = (USHORT)(Point.x * Job->State.Width / Area.right);
            Event.B = (USHORT)(Point.y * Job->State.Height / Area.bottom);
            Job->MouseX = Event.A;
            Job->MouseY = Event.B;
            if (Message == WM_MOUSEWHEEL || Message == WM_MOUSEHWHEEL)
            {
                LONG Delta = (SHORT)HIWORD(WParam);
                while (Delta < -256 || Delta > 255)
                {
                    LONG Step = Delta < 0 ? -240 : 240;
                    Event.Flags = (Event.Flags & 0x600) | (Step & 0x1ff);
                    QueueInput(Job, Event);
                    Delta -= Step;
                }
                Event.Flags = (Event.Flags & 0x600) | (Delta & 0x1ff);
            }
        }
        QueueInput(Job, Event);
        return true;
    }

    static LRESULT
    CALLBACK
    Display(
        _In_ HWND Handle,
        _In_ UINT Message,
        _In_ WPARAM WParam,
        _In_ LPARAM LParam)
    {
        Control *Object = (Control *)GetWindowLongPtrW(Handle, GWLP_USERDATA);
        Rdp::Attempt *Job = Object->Pending;
        if (Message == WM_UNICHAR && WParam == UNICODE_NOCHAR)
            return TRUE;
        if (Message == WM_GETDLGCODE && Job && Job->Delivered)
            return DLGC_WANTALLKEYS | DLGC_WANTCHARS;
        if (Message == WM_SETCURSOR && Job && LOWORD(LParam) == HTCLIENT && (Job->Hidden || Job->Cursor))
        {
            SetCursor(Job->Hidden ? NULL : Job->Cursor);
            return TRUE;
        }
        if (Job && Job->Delivered && RouteInput(Job, Handle, Message, WParam, LParam))
            return Message == WM_XBUTTONDOWN || Message == WM_XBUTTONUP || Message == WM_XBUTTONDBLCLK;
        if (Message == WM_PAINT && Job && Job->Delivered)
        {
            PAINTSTRUCT Paint;
            HDC Dc = BeginPaint(Handle, &Paint);
            RECT Area;
            GetClientRect(Handle, &Area);
            EnterCriticalSection(&Job->Lock);
            Rdp::Connection &State = Job->State;
            BITMAPINFO Info = {};
            Info.bmiHeader.biSize = sizeof(Info.bmiHeader);
            Info.bmiHeader.biWidth = State.Width;
            Info.bmiHeader.biHeight = -(LONG)State.Height;
            Info.bmiHeader.biPlanes = 1;
            Info.bmiHeader.biBitCount = 32;
            StretchDIBits(Dc, 0, 0, Area.right, Area.bottom, 0, 0,
                          State.Width, State.Height, State.Pixels, &Info, DIB_RGB_COLORS, SRCCOPY);
            LeaveCriticalSection(&Job->Lock);
            EndPaint(Handle, &Paint);
            return 0;
        }
        if (Message == WM_NCDESTROY)
            Object->Window = NULL;
        return CallWindowProcW(Object->StaticProc, Handle, Message, WParam, LParam);
    }

    static void
    PublishError(
        _In_z_ PWSTR Description)
    {
        ICreateErrorInfo *Builder;
        if (FAILED(CreateErrorInfo(&Builder)))
            return;
        IErrorInfo *Info;
        if (SUCCEEDED(Builder->SetDescription(Description)) &&
            SUCCEEDED(Builder->QueryInterface(IID_PPV_ARGS(&Info))))
        {
            SetErrorInfo(0, Info);
            Info->Release();
        }
        Builder->Release();
    }

    void FinishAttempt()
    {
        Rdp::Attempt *Job = Pending;
        Pending = NULL;
        KillTimer(Job->Notify, 1);
        SetWindowLongPtrW(Job->Notify, GWLP_WNDPROC, (LONG_PTR)Job->Previous);
        DestroyWindow(Job->Notify);
        bool Cancelled = WaitForSingleObject(Job->Cancel, 0) == WAIT_OBJECT_0;
        if (Job->TouchWindow)
            UnregisterTouchWindow(Job->TouchWindow);
        if (Job->Cursor)
            DestroyCursor(Job->Cursor);
        DeleteCriticalSection(&Job->Lock);
        if (Job->State.Pixels)
            HeapFree(GetProcessHeap(), 0, Job->State.Pixels);
        CloseHandle(Job->Worker);
        CloseHandle(Job->Cancel);
        VARIANT Reason;
        VariantInit(&Reason);
        V_VT(&Reason) = VT_I4;
        Cancelled = Cancelled || Job->Result == HRESULT_FROM_WIN32(ERROR_CANCELLED);
        ExtendedReason = Job->State.ErrorInfo;
        bool UserExit = Job->Delivered && (ExtendedReason == 11 || ExtendedReason == 12);
        HRESULT Failure = Cancelled || UserExit ? S_OK : Job->Result;
        SecureZeroMemory(Job->Queue, sizeof(Job->Queue));
        SecureZeroMemory(Job->UserName, sizeof(Job->UserName));
        if (Window)
            SetWindowTextW(Window, DisconnectedText);
        if (FAILED(Failure))
        {
            if (*Job->Detail)
                PublishError(Job->Detail);
            V_I4(&Reason) = Failure;
            Fire(10, &Reason);
            if (*Job->Detail)
                SetErrorInfo(0, NULL);
        }
        delete Job;
        V_I4(&Reason) = Cancelled ? 1 : 4;
        Fire(4, &Reason);
        Release();
    }

    static LRESULT
    CALLBACK
    Notification(
        _In_ HWND Handle,
        _In_ UINT Message,
        _In_ WPARAM WParam,
        _In_ LPARAM LParam)
    {
        Rdp::Attempt *Job = (Rdp::Attempt *)GetWindowLongPtrW(Handle, GWLP_USERDATA);
        if (Message == WM_TIMER && WParam == 1)
        {
            Control *Object = static_cast<Control *>(Job->Owner);
            bool Finished = Job->Worker && WaitForSingleObject(Job->Worker, 0) == WAIT_OBJECT_0;
            if (!Job->Delivered && InterlockedCompareExchange(&Job->Connected, 0, 0))
            {
                Job->Delivered = true;
                if (Object->Window)
                    InvalidateRect(Object->Window, NULL, FALSE);
                Object->Fire(2, NULL);
                return 0;
            }
            if (Job->Delivered)
            {
                EnterCriticalSection(&Job->Lock);
                bool Redraw = Job->Painted != Job->State.Generation;
                Job->Painted = Job->State.Generation;
                bool Login = Job->State.LoggedOn && !Job->LoginDelivered;
                LeaveCriticalSection(&Job->Lock);
                if (Object->Window)
                    UpdateDevices(Job, Object->Window);
                if (Redraw && Object->Window)
                    InvalidateRect(Object->Window, NULL, FALSE);
                if (Login)
                {
                    Job->LoginDelivered = true;
                    Object->Fire(3, NULL);
                    return 0;
                }
            }
            if (Finished)
                Object->FinishAttempt();
            return 0;
        }
        return CallWindowProcW(Job->Previous, Handle, Message, WParam, LParam);
    }

    void NotifyView()
    {
        IAdviseSink *Sink = ViewSink;
        if (!Sink)
            return;
        if (ViewFlags & ADVF_ONLYONCE)
            ViewSink = NULL;
        else
            Sink->AddRef();
        Sink->OnViewChange(DVASPECT_CONTENT, -1);
        Sink->Release();
    }

public:
    Control() : Options(this)
    {
        InterlockedIncrement(&Objects);
    }

    ~Control()
    {
        InPlaceDeactivate();
        if (Site)
            Site->Release();
        if (ViewSink)
            ViewSink->Release();
        if (Events)
            Events->Release();
        SysFreeString(Server);
        SysFreeString(Domain);
        SysFreeString(UserName);
        SysFreeString(DisconnectedText);
        SysFreeString(ConnectingText);
        SysFreeString(FullScreenTitle);
    }

    HRESULT
    STDMETHODCALLTYPE
    QueryInterface(
        _In_ REFIID Iid,
        _COM_Outptr_ void **Result)
    {
        if (!Result)
            return E_POINTER;
        
        if (Iid == IID_IUnknown || Iid == IID_IDispatch || Iid == IID_IMsTscAx_Redist ||
            Iid == IID_IMsTscAx || Iid == IID_IMsRdpClient)
            *Result = static_cast<IMsRdpClient *>(this);
        else if (Iid == IID_IOleObject)
            *Result = static_cast<IOleObject *>(this);
        else if (Iid == IID_IOleInPlaceObject || Iid == IID_IOleWindow)
            *Result = static_cast<IOleInPlaceObject *>(this);
        else if (Iid == IID_IOleInPlaceActiveObject)
            *Result = static_cast<IOleInPlaceActiveObject *>(this);
        else if (Iid == IID_IViewObject2 || Iid == IID_IViewObject)
            *Result = static_cast<IViewObject2 *>(this);
        else if (Iid == IID_IPersistStreamInit || Iid == IID_IPersist)
            *Result = static_cast<IPersistStreamInit *>(this);
        else if (Iid == IID_IConnectionPointContainer)
            *Result = static_cast<IConnectionPointContainer *>(this);
        else if (Iid == IID_IConnectionPoint)
            *Result = static_cast<IConnectionPoint *>(this);
        else
        {
            *Result = NULL;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }

    ULONG STDMETHODCALLTYPE AddRef()
    {
        return InterlockedIncrement(&References);
    }

    ULONG STDMETHODCALLTYPE Release()
    {
        LONG Count = InterlockedDecrement(&References);
        if (!Count)
        {
            delete this;
            InterlockedDecrement(&Objects);
        }
        return Count;
    }

    HRESULT
    STDMETHODCALLTYPE
    GetTypeInfoCount(
        _Out_ UINT *Count)
    {
        return ReadProperty(Count, 1u);
    }

    HRESULT
    STDMETHODCALLTYPE
    GetTypeInfo(
        _In_ UINT Index,
        _In_ LCID Locale,
        _Out_ ITypeInfo **Info)
    {
        if (!Info)
            return E_POINTER;
        *Info = NULL;
        if (Index)
            return DISP_E_BADINDEX;
        ITypeLib *Library;
        HRESULT Status = LoadControlLibrary(&Library);
        if (FAILED(Status))
            return Status;
        Status = Library->GetTypeInfoOfGuid(IID_IMsRdpClient, Info);
        Library->Release();
        return Status;
    }

    HRESULT
    STDMETHODCALLTYPE
    GetIDsOfNames(
        _In_ REFIID Iid,
        _In_reads_(Count) LPOLESTR *Names,
        _In_ UINT Count,
        _In_ LCID Locale,
        _Out_writes_(Count) DISPID *Ids)
    {
        if (Iid != IID_NULL)
            return DISP_E_UNKNOWNINTERFACE;
        ITypeInfo *Info;
        HRESULT Status = GetTypeInfo(0, Locale, &Info);
        if (FAILED(Status))
            return Status;
        Status = DispGetIDsOfNames(Info, Names, Count, Ids);
        Info->Release();
        return Status;
    }

    HRESULT
    STDMETHODCALLTYPE
    Invoke(
        _In_ DISPID Id,
        _In_ REFIID Iid,
        _In_ LCID Locale,
        _In_ WORD Flags,
        _In_ DISPPARAMS *Params,
        _Out_opt_ VARIANT *Result,
        _Out_opt_ EXCEPINFO *Exception,
        _Out_opt_ UINT *Error)
    {
        if (Iid != IID_NULL)
            return DISP_E_UNKNOWNINTERFACE;
        ITypeInfo *Info;
        HRESULT Status = GetTypeInfo(0, Locale, &Info);
        if (FAILED(Status))
            return Status;
        Status = DispInvoke(static_cast<IMsRdpClient *>(this), Info, Id, Flags,
                            Params, Result, Exception, Error);
        Info->Release();
        return Status;
    }

    HRESULT
    STDMETHODCALLTYPE
    put_Server(
        _In_ BSTR Value)
    {
        if (Pending)
            return E_FAIL;
        return ReplaceString(&Server, Value);
    }

    HRESULT
    STDMETHODCALLTYPE
    get_Server(
        _Out_ BSTR *Value)
    {
        return ReadString(Value, Server);
    }

    HRESULT
    STDMETHODCALLTYPE
    put_Domain(
        _In_ BSTR Value)
    {
        return ReplaceString(&Domain, Value);
    }

    HRESULT
    STDMETHODCALLTYPE
    get_Domain(
        _Out_ BSTR *Value)
    {
        return ReadString(Value, Domain);
    }

    HRESULT
    STDMETHODCALLTYPE
    put_UserName(
        _In_ BSTR Value)
    {
        return ReplaceString(&UserName, Value);
    }

    HRESULT
    STDMETHODCALLTYPE
    get_UserName(
        _Out_ BSTR *Value)
    {
        return ReadString(Value, UserName);
    }

    HRESULT
    STDMETHODCALLTYPE
    put_DisconnectedText(
        _In_ BSTR Value)
    {
        HRESULT Status = ReplaceString(&DisconnectedText, Value);
        if (SUCCEEDED(Status))
        {
            if (Window && !Pending)
                SetWindowTextW(Window, DisconnectedText);
            NotifyView();
        }
        return Status;
    }

    HRESULT
    STDMETHODCALLTYPE
    get_DisconnectedText(
        _Out_ BSTR *Value)
    {
        return ReadString(Value, DisconnectedText);
    }

    HRESULT
    STDMETHODCALLTYPE
    put_ConnectingText(
        _In_ BSTR Value)
    {
        return ReplaceString(&ConnectingText, Value);
    }

    HRESULT
    STDMETHODCALLTYPE
    get_ConnectingText(
        _Out_ BSTR *Value)
    {
        return ReadString(Value, ConnectingText);
    }

    HRESULT
    STDMETHODCALLTYPE
    get_Connected(
        _Out_ short *Value)
    {
        return ReadProperty(Value, static_cast<short>(Pending ? (Pending->Delivered ? 1 : 2) : 0));
    }

    HRESULT
    STDMETHODCALLTYPE
    put_DesktopWidth(
        _In_ LONG Value)
    {
        DesktopWidth = Value;
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    get_DesktopWidth(
        _Out_ LONG *Value)
    {
        return ReadProperty(Value, DesktopWidth);
    }

    HRESULT
    STDMETHODCALLTYPE
    put_DesktopHeight(
        _In_ LONG Value)
    {
        DesktopHeight = Value;
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    get_DesktopHeight(
        _Out_ LONG *Value)
    {
        return ReadProperty(Value, DesktopHeight);
    }

    HRESULT
    STDMETHODCALLTYPE
    put_StartConnected(
        _In_ LONG Value)
    {
        StartConnected = Value;
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    get_StartConnected(
        _Out_ LONG *Value)
    {
        return ReadProperty(Value, StartConnected);
    }

    HRESULT
    STDMETHODCALLTYPE
    get_HorizontalScrollBarVisible(
        _Out_ LONG *Value)
    {
        return ReadProperty(Value, 0L);
    }

    HRESULT
    STDMETHODCALLTYPE
    get_VerticalScrollBarVisible(
        _Out_ LONG *Value)
    {
        return ReadProperty(Value, 0L);
    }

    HRESULT
    STDMETHODCALLTYPE
    put_FullScreenTitle(
        _In_ BSTR Value)
    {
        return ReplaceString(&FullScreenTitle, Value);
    }

    HRESULT
    STDMETHODCALLTYPE
    get_CipherStrength(
        _Out_ LONG *Value)
    {
        return ReadProperty(Value, 0L);
    }

    HRESULT
    STDMETHODCALLTYPE
    get_Version(
        _Out_ BSTR *Value)
    {
        return ReadString(Value, L"10.0.26100");
    }

    HRESULT
    STDMETHODCALLTYPE
    get_SecuredSettingsEnabled(
        _Out_ LONG *Value)
    {
        return ReadProperty(Value, 0L);
    }

    HRESULT
    STDMETHODCALLTYPE
    get_SecuredSettings(
        _Out_ IDispatch* *Value)
    {
        if (!Value)
            return E_POINTER;
        *Value = NULL;
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    get_AdvancedSettings(
        _Out_ IDispatch* *Value)
    {
        if (!Value)
            return E_POINTER;
        *Value = &Options;
        Options.AddRef();
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    get_Debugger(
        _Out_ IDispatch* *Value)
    {
        if (!Value)
            return E_POINTER;
        *Value = NULL;
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    put_ColorDepth(
        _In_ LONG Value)
    {
        ColorDepth = Value;
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    get_ColorDepth(
        _Out_ LONG *Value)
    {
        return ReadProperty(Value, ColorDepth);
    }

    HRESULT
    STDMETHODCALLTYPE
    get_AdvancedSettings2(
        _Out_ IDispatch* *Value)
    {
        if (!Value)
            return E_POINTER;
        *Value = &Options;
        Options.AddRef();
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    get_SecuredSettings2(
        _Out_ IDispatch* *Value)
    {
        if (!Value)
            return E_POINTER;
        *Value = NULL;
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    get_ExtendedDisconnectReason(
        _Out_ LONG *Value)
    {
        return ReadProperty(Value, ExtendedReason);
    }

    HRESULT
    STDMETHODCALLTYPE
    put_FullScreen(
        _In_ VARIANT_BOOL Value)
    {
        FullScreen = Value;
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    get_FullScreen(
        _Out_ VARIANT_BOOL *Value)
    {
        return ReadProperty(Value, FullScreen);
    }

    HRESULT STDMETHODCALLTYPE Connect()
    {
        if (Pending)
            return E_FAIL;
        if (!Server || !*Server || SysStringLen(Server) != (UINT)lstrlenW(Server) ||
            DesktopWidth < 200 || DesktopWidth > 8192 || DesktopHeight < 200 ||
            DesktopHeight > 8192 || (ColorDepth != 8 && ColorDepth != 15 &&
            ColorDepth != 16 && ColorDepth != 24 && ColorDepth != 32))
        {
            return E_INVALIDARG;
        }

        Rdp::Attempt *Job = new Rdp::Attempt();
        if (!Job)
            return E_OUTOFMEMORY;
        Job->State.Admin = Options.Admin;
        ExtendedReason = 0;
        Job->PublicMode = Options.PublicMode;
        Job->WarnOnUntrusted = Options.AuthenticationLevel == 2;
        Job->Port = Options.Port;
        Job->State.Width = (USHORT)DesktopWidth;
        Job->State.Height = (USHORT)DesktopHeight;
        Job->State.Depth = (USHORT)ColorDepth;
        Job->Owner = this;
        HRESULT Status = StringCchCopyW(Job->Server, ARRAYSIZE(Job->Server), Server);
        if (SUCCEEDED(Status) && UserName)
        {
            Status = StringCchPrintfW(Job->UserName, ARRAYSIZE(Job->UserName), L"%s%s%s",
                                      Domain ? Domain : L"", Domain && *Domain ? L"\\" : L"",
                                      UserName);
        }
        if (FAILED(Status))
        {
            delete Job;
            return E_INVALIDARG;
        }

        InitializeCriticalSection(&Job->Lock);
        Job->Cancel = CreateEventW(NULL, TRUE, FALSE, NULL);
        if (!Job->Cancel)
        {
            DeleteCriticalSection(&Job->Lock);
            delete Job;
            return E_FAIL;
        }
        Pending = Job;
        AddRef();
        Job->Parent = Window ? GetAncestor(Window, GA_ROOT) : NULL;
        Status = Rdp::PrepareCredentials(Job, Job->Parent);
        if (SUCCEEDED(Status))
        {
            Job->Notify = CreateWindowExW(0, L"STATIC", NULL, 0, 0, 0, 0, 0,
                                          HWND_MESSAGE, NULL, Instance, NULL);
        }
        if (Job->Notify)
        {
            SetWindowLongPtrW(Job->Notify, GWLP_USERDATA, (LONG_PTR)Job);
            Job->Previous = (WNDPROC)SetWindowLongPtrW(Job->Notify, GWLP_WNDPROC,
                                                       (LONG_PTR)Notification);
            if (Job->Previous && SetTimer(Job->Notify, 1, 16, NULL))
            {
                Job->Worker = CreateThread(NULL, 0, Rdp::RunConnection, Job, 0, NULL);
            }
        }
        if (!Job->Worker)
        {
            Pending = NULL;
            Rdp::ReleaseCredentials(Job);
            SecureZeroMemory(Job->UserName, sizeof(Job->UserName));
            DeleteCriticalSection(&Job->Lock);
            if (Job->Notify)
                DestroyWindow(Job->Notify);
            CloseHandle(Job->Cancel);
            delete Job;
            Release();
            return FAILED(Status) ? Status : E_FAIL;
        }
        if (Window)
            SetWindowTextW(Window, ConnectingText);
        Fire(1, NULL);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Disconnect()
    {
        if (!Pending)
            return E_FAIL;
        SetEvent(Pending->Cancel);
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    CreateVirtualChannels(
        _In_ BSTR Names)
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    SendOnVirtualChannel(
        _In_ BSTR Name,
        _In_ BSTR Data)
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    SetVirtualChannelOptions(
        _In_ BSTR Name,
        _In_ LONG Options)
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    GetVirtualChannelOptions(
        _In_ BSTR Name,
        _Out_ LONG *Options)
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    RequestClose(
        _Out_ LONG *Status)
    {
        return ReadProperty(Status, 0L);
    }

    HRESULT
    STDMETHODCALLTYPE
    SetClientSite(
        _In_opt_ IOleClientSite *Client)
    {
        if (Client == Site)
            return S_OK;
        if (Client)
            Client->AddRef();
        InPlaceDeactivate();
        IOleClientSite *Previous = Site;
        Site = Client;
        if (Previous)
            Previous->Release();
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    GetClientSite(
        _Out_ IOleClientSite **Client)
    {
        if (!Client)
            return E_POINTER;
        if (Site)
            Site->AddRef();
        *Client = Site;
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    SetHostNames(
        _In_ LPCOLESTR Application,
        _In_opt_ LPCOLESTR Object)
    {
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    Close(
        _In_ DWORD Option)
    {
        if (Pending)
            Disconnect();
        return InPlaceDeactivate();
    }

    HRESULT
    STDMETHODCALLTYPE
    SetMoniker(
        _In_ DWORD Which,
        _In_ IMoniker *Name)
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    GetMoniker(
        _In_ DWORD Assign,
        _In_ DWORD Which,
        _Out_ IMoniker **Name)
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    InitFromData(
        _In_ IDataObject *Data,
        _In_ BOOL Creation,
        _In_ DWORD Reserved)
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    GetClipboardData(
        _In_ DWORD Reserved,
        _Out_ IDataObject **Data)
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    DoVerb(
        _In_ LONG Verb,
        _In_opt_ MSG *Message,
        _In_opt_ IOleClientSite *Client,
        _In_ LONG Index,
        _In_opt_ HWND Parent,
        _In_opt_ LPCRECT Position)
    {
        if (Verb == OLEIVERB_HIDE)
            return InPlaceDeactivate();
        if (Verb != OLEIVERB_PRIMARY && Verb != OLEIVERB_SHOW &&
            Verb != OLEIVERB_INPLACEACTIVATE && Verb != OLEIVERB_UIACTIVATE)
            return OLEOBJ_E_INVALIDVERB;
        
        if (Client)
            SetClientSite(Client);
        if (!Site)
            return OLE_E_NOT_INPLACEACTIVE;
        if (ActiveSite)
            return Position ? SetObjectRects(Position, Position) : S_OK;
        
        IOleInPlaceSite *Target;
        HRESULT Status = Site->QueryInterface(IID_IOleInPlaceSite, (void **)&Target);
        if (FAILED(Status))
            return Status;
        Status = Target->CanInPlaceActivate();
        if (Status == S_OK)
            Status = Target->OnInPlaceActivate();
        if (Status != S_OK)
        {
            Target->Release();
            return FAILED(Status) ? Status : OLE_E_NOT_INPLACEACTIVE;
        }
        
        ActiveSite = Target;
        RECT Bounds, Clip;
        OLEINPLACEFRAMEINFO Info = {};
        Info.cb = sizeof(Info);
        IOleInPlaceFrame *Frame = NULL;
        IOleInPlaceUIWindow *Document = NULL;
        Status = Target->GetWindowContext(&Frame, &Document, &Bounds, &Clip, &Info);
        if (Document)
            Document->Release();
        if (Frame)
            Frame->Release();
        if (SUCCEEDED(Status))
            Status = Target->GetWindow(&Parent);
        if (SUCCEEDED(Status) && !Parent)
            Status = E_FAIL;
        
        if (SUCCEEDED(Status))
        {
            Window = CreateWindowExW(0, L"STATIC", DisconnectedText,
                                     WS_CHILD | WS_CLIPSIBLINGS | SS_NOTIFY | SS_CENTER | SS_CENTERIMAGE | SS_NOPREFIX,
                                     0, 0, 0, 0, Parent, NULL, Instance, NULL);
            if (!Window)
                Status = HRESULT_FROM_WIN32(GetLastError());
            else
            {
                SetWindowLongPtrW(Window, GWLP_USERDATA, (LONG_PTR)this);
                StaticProc = (WNDPROC)SetWindowLongPtrW(Window, GWLP_WNDPROC, (LONG_PTR)Display);
                if (!StaticProc)
                    Status = E_FAIL;
            }
        }
        if (SUCCEEDED(Status))
            Status = SetObjectRects(Position ? Position : &Bounds, &Clip);
        if (FAILED(Status))
        {
            InPlaceDeactivate();
            return Status;
        }
        if (Verb == OLEIVERB_UIACTIVATE || Verb == OLEIVERB_PRIMARY)
        {
            Status = Target->OnUIActivate();
            if (FAILED(Status))
            {
                InPlaceDeactivate();
                return Status;
            }
            UIActive = TRUE;
        }
        ShowWindow(Window, SW_SHOWNOACTIVATE);
        Site->ShowObject();
        NotifyView();
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    EnumVerbs(
        _Out_ IEnumOLEVERB **Verbs)
    {
        return OLE_S_USEREG;
    }

    HRESULT STDMETHODCALLTYPE Update()
    {
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE IsUpToDate()
    {
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    GetUserClassID(
        _Out_ CLSID *Class)
    {
        return ReadProperty(Class, CLSID_MsRdpClientNotSafeForScripting);
    }

    HRESULT
    STDMETHODCALLTYPE
    GetClassID(
        _Out_ CLSID *Class)
    {
        return ReadProperty(Class, CLSID_MsRdpClientNotSafeForScripting);
    }

    HRESULT
    STDMETHODCALLTYPE
    GetUserType(
        _In_ DWORD Form,
        _Out_ LPOLESTR *Name)
    {
        return OLE_S_USEREG;
    }

    HRESULT
    STDMETHODCALLTYPE
    SetExtent(
        _In_ DWORD Aspect,
        _In_ SIZEL *Size)
    {
        if (Aspect != DVASPECT_CONTENT)
            return DV_E_DVASPECT;
        if (!Size)
            return E_POINTER;
        Extent = *Size;
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    GetExtent(
        _In_ DWORD Aspect,
        _Out_ SIZEL *Size)
    {
        return Aspect == DVASPECT_CONTENT ? ReadProperty(Size, Extent) : DV_E_DVASPECT;
    }

    HRESULT
    STDMETHODCALLTYPE
    Advise(
        _In_ IAdviseSink *Sink,
        _Out_ DWORD *Token)
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    EnumAdvise(
        _Out_ IEnumSTATDATA **Enum)
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    SetColorScheme(
        _In_ LOGPALETTE *Palette)
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    GetMiscStatus(
        _In_ DWORD Aspect,
        _Out_ DWORD *Flags)
    {
        return ReadProperty<DWORD>(Flags, OLEMISC_INSIDEOUT | OLEMISC_ACTIVATEWHENVISIBLE |
                                   OLEMISC_SETCLIENTSITEFIRST);
    }

    HRESULT
    STDMETHODCALLTYPE
    GetWindow(
        _Out_ HWND *Handle)
    {
        HRESULT Status = ReadProperty(Handle, Window);
        return SUCCEEDED(Status) && !Window ? E_FAIL : Status;
    }

    HRESULT STDMETHODCALLTYPE InPlaceDeactivate()
    {
        UIDeactivate();
        IOleInPlaceSite *Target = ActiveSite;
        ActiveSite = NULL;
        HWND Child = Window;
        Window = NULL;
        if (Child)
            DestroyWindow(Child);
        if (Target)
        {
            Target->OnInPlaceDeactivate();
            Target->Release();
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE UIDeactivate()
    {
        if (!UIActive)
            return S_OK;
        UIActive = FALSE;
        return ActiveSite->OnUIDeactivate(FALSE);
    }

    HRESULT
    STDMETHODCALLTYPE
    SetObjectRects(
        _In_ LPCRECT Bounds,
        _In_ LPCRECT Clip)
    {
        if (!Bounds || !Clip)
            return E_POINTER;
        if (!Window)
            return OLE_E_NOT_INPLACEACTIVE;
        
        RECT Visible;
        IntersectRect(&Visible, Bounds, Clip);
        OffsetRect(&Visible, -Bounds->left, -Bounds->top);
        HRGN Region = CreateRectRgnIndirect(&Visible);
        if (!Region)
            return E_OUTOFMEMORY;
        if (!SetWindowRgn(Window, Region, FALSE))
        {
            DeleteObject(Region);
            return E_FAIL;
        }
        return MoveWindow(Window, Bounds->left, Bounds->top,
                          Bounds->right - Bounds->left,
                          Bounds->bottom - Bounds->top, TRUE) ? S_OK : E_FAIL;
    }

    HRESULT STDMETHODCALLTYPE ReactivateAndUndo()
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    ContextSensitiveHelp(
        _In_ BOOL Enter)
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    TranslateAccelerator(
        _In_ MSG *Message)
    {
        return S_FALSE;
    }

    HRESULT
    STDMETHODCALLTYPE
    OnFrameWindowActivate(
        _In_ BOOL Active)
    {
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    OnDocWindowActivate(
        _In_ BOOL Active)
    {
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    ResizeBorder(
        _In_ LPCRECT Border,
        _In_ IOleInPlaceUIWindow *Owner,
        _In_ BOOL Frame)
    {
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    EnableModeless(
        _In_ BOOL Enable)
    {
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    Draw(
        _In_ DWORD Aspect,
        _In_ LONG Index,
        _In_opt_ void *AspectInfo,
        _In_opt_ DVTARGETDEVICE *Device,
        _In_opt_ HDC Target,
        _In_ HDC Dc,
        _In_ LPCRECTL Bounds,
        _In_opt_ LPCRECTL WindowBounds,
        _In_opt_ BOOL (CALLBACK *Continue)(ULONG_PTR),
        _In_ ULONG_PTR Context)
    {
        if (Aspect != DVASPECT_CONTENT)
            return DV_E_DVASPECT;
        if (!Bounds || !Dc)
            return E_INVALIDARG;
        RECT Area = {Bounds->left, Bounds->top, Bounds->right, Bounds->bottom};
        FillRect(Dc, &Area, GetSysColorBrush(COLOR_WINDOW));
        if (DisconnectedText)
            DrawTextW(Dc, DisconnectedText, -1, &Area, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    GetColorSet(
        _In_ DWORD Aspect,
        _In_ LONG Index,
        _In_opt_ void *Info,
        _In_opt_ DVTARGETDEVICE *Device,
        _In_opt_ HDC Dc,
        _Out_ LOGPALETTE **Palette)
    {
        return S_FALSE;
    }

    HRESULT
    STDMETHODCALLTYPE
    Freeze(
        _In_ DWORD Aspect,
        _In_ LONG Index,
        _In_opt_ void *Info,
        _Out_ DWORD *Token)
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    Unfreeze(
        _In_ DWORD Token)
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    SetAdvise(
        _In_ DWORD Aspect,
        _In_ DWORD Flags,
        _In_opt_ IAdviseSink *Sink)
    {
        if (Aspect != DVASPECT_CONTENT)
            return DV_E_DVASPECT;
        if (Sink)
            Sink->AddRef();
        IAdviseSink *Previous = ViewSink;
        ViewSink = Sink;
        ViewFlags = Flags;
        if (Previous)
            Previous->Release();
        if (Flags & ADVF_PRIMEFIRST)
            NotifyView();
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    GetAdvise(
        _Out_opt_ DWORD *Aspect,
        _Out_opt_ DWORD *Flags,
        _Out_opt_ IAdviseSink **Sink)
    {
        if (Aspect)
            *Aspect = DVASPECT_CONTENT;
        if (Flags)
            *Flags = ViewFlags;
        if (Sink)
        {
            *Sink = ViewSink;
            if (ViewSink)
                ViewSink->AddRef();
        }
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    GetExtent(
        _In_ DWORD Aspect,
        _In_ LONG Index,
        _In_opt_ DVTARGETDEVICE *Device,
        _Out_ SIZEL *Size)
    {
        return GetExtent(Aspect, Size);
    }

    HRESULT STDMETHODCALLTYPE IsDirty()
    {
        return S_FALSE;
    }

    HRESULT STDMETHODCALLTYPE InitNew()
    {
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    Save(
        _In_ IStream *Stream,
        _In_ BOOL Clear)
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    Load(
        _In_ IStream *Stream)
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    GetSizeMax(
        _Out_ ULARGE_INTEGER *Size)
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    EnumConnectionPoints(
        _Out_ IEnumConnectionPoints **Enum)
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    FindConnectionPoint(
        _In_ REFIID Iid,
        _Out_ IConnectionPoint **Point)
    {
        if (!Point)
            return E_POINTER;
        *Point = NULL;
        if (Iid != DIID_IMsTscAxEvents)
            return CONNECT_E_NOCONNECTION;
        *Point = this;
        AddRef();
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    GetConnectionInterface(
        _Out_ IID *Iid)
    {
        return ReadProperty(Iid, DIID_IMsTscAxEvents);
    }

    HRESULT
    STDMETHODCALLTYPE
    GetConnectionPointContainer(
        _Out_ IConnectionPointContainer **Container)
    {
        if (!Container)
            return E_POINTER;
        *Container = this;
        AddRef();
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    Advise(
        _In_ IUnknown *Sink,
        _Out_ DWORD *Token)
    {
        if (!Sink || !Token)
            return E_POINTER;
        *Token = 0;
        if (Events)
            return CONNECT_E_ADVISELIMIT;
        if (FAILED(Sink->QueryInterface(DIID_IMsTscAxEvents, (void **)&Events)))
            return CONNECT_E_CANNOTCONNECT;
        if (!++Cookie)
            ++Cookie;
        *Token = Cookie;
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    Unadvise(
        _In_ DWORD Token)
    {
        if (!Events || Token != Cookie)
            return CONNECT_E_NOCONNECTION;
        IDispatch *Sink = Events;
        Events = NULL;
        Sink->Release();
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    EnumConnections(
        _Out_ IEnumConnections **Enum)
    {
        return E_NOTIMPL;
    }
};

HRESULT
CreateControl(
    _In_ REFIID Iid,
    _COM_Outptr_ void **Result)
{
    Control *Object = new Control;
    if (!Object)
        return E_OUTOFMEMORY;
    HRESULT Status = Object->QueryInterface(Iid, Result);
    Object->Release();
    return Status;
}
