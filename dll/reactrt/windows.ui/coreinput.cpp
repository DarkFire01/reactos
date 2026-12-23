/*
 * PROJECT:     ReactOS Windows.UI
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     CoreIndependentInputSource and CoreComponentInputSource, and the desktop visual input sink
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.ui.hpp"
#include "compabi.hpp"
#include "coreinput.hpp"
#include <rt/async.hpp>

/* Producer internal slot that moves the producer to another view */
#define CW_PRODUCER_HOSTING_CONTEXT 22

using namespace cwcomp;

namespace
{
    /* Kinds of input source the creation exports take */
    enum CW_INPUT_KIND
    {
        CwInputIndependent = 0,
        CwInputComponent = 1
    };

    /* Pointer kinds an independent source can follow, as a mask; a component source follows them all */
    const ULONG InputPointerKindMask = 0x7;
    const ULONG InputPointerKindAll = 0xF;

    /* Calls only a component source answers fail with this on an independent one */
    const HRESULT InputComponentOnly = (HRESULT)0x8001012AL;

    const UINT32 MousePointerId = 1;

    /* Pen flags of POINTER_PEN_INFO */
    const DWORD InputPenBarrel = 0x1;
    const DWORD InputPenInverted = 0x2;
    const DWORD InputPenEraser = 0x4;

    /* Pointer messages past the ones windows.ui.hpp names */
    const UINT InputMsgDirectManipulationHitTest = 0x0250;
    const UINT InputMsgPointerRoutedTo = 0x0251;
    const UINT InputMsgPointerRoutedAway = 0x0252;
    const UINT InputMsgPointerRoutedReleased = 0x0253;
    const UINT InputMsgClosestInteractiveBounds = 0x02FA;

    /* Mitigation policy 11 with filter 5 marks a process that may not touch cursors or icons */
    const ULONG InputSystemCallFilterPolicy = 11;
    const DWORD InputRestrictedFilter = 5;

    typedef struct _CW_INPUT_PEN_INFO
    {
        CW_POINTER_INFO Info;
        DWORD PenFlags;
        DWORD PenMask;
        UINT32 Pressure;
        UINT32 Rotation;
        INT32 TiltX;
        INT32 TiltY;
    } CW_INPUT_PEN_INFO;

    typedef struct _CW_INPUT_TOUCH_INFO
    {
        CW_POINTER_INFO Info;
        DWORD TouchFlags;
        DWORD TouchMask;
        RECT Contact;
        RECT ContactRaw;
        UINT32 Orientation;
        UINT32 Pressure;
    } CW_INPUT_TOUCH_INFO;

    /* user32's TOUCH_HIT_TESTING_INPUT and TOUCH_HIT_TESTING_PROXIMITY_EVALUATION */
    typedef struct _CW_HIT_TEST_INPUT
    {
        UINT32 PointerId;
        POINT Point;
        RECT BoundingBox;
        RECT NonOccludedBoundingBox;
        UINT32 Orientation;
    } CW_HIT_TEST_INPUT;

    typedef struct _CW_HIT_TEST_EVALUATION
    {
        UINT16 Score;
        POINT AdjustedPoint;
    } CW_HIT_TEST_EVALUATION;

    typedef BOOL (WINAPI *PFN_INPUT_POINTER_INFO)(UINT32, CW_POINTER_INFO *);
    typedef BOOL (WINAPI *PFN_INPUT_PEN_INFO)(UINT32, CW_INPUT_PEN_INFO *);
    typedef BOOL (WINAPI *PFN_INPUT_TOUCH_INFO)(UINT32, CW_INPUT_TOUCH_INFO *);
    typedef BOOL (WINAPI *PFN_MOUSE_IN_POINTER_FOR_WINDOW)(HWND, BOOL);
    typedef BOOL (WINAPI *PFN_SET_CLASS_SCOPE)(LPCWSTR, HINSTANCE, DWORD);
    typedef HWND (WINAPI *PFN_CREATE_WINDOW_IN_BAND)(DWORD, LPCWSTR, LPCWSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID, DWORD);
    typedef LRESULT (WINAPI *PFN_PACK_HIT_TEST)(const CW_HIT_TEST_INPUT *, const CW_HIT_TEST_EVALUATION *);
    typedef BOOL (WINAPI *PFN_MITIGATION_POLICY)(HANDLE, ULONG, PVOID, SIZE_T);
    typedef BOOL (WINAPI *PFN_SET_DESKTOP_VISUAL_INPUT_SINK)(HANDLE, const LUID *);
    typedef LONG (WINAPI *PFN_CREATE_COMPOSITION_INPUT_SINK)(PVOID, HANDLE *);

    /* What an island owner hands an input source, to reach the window of its compositor */
    struct __declspec(uuid("26b79665-54be-4aec-b1b7-c18403ce36ae")) __declspec(novtable) ICwIslandPartner : IUnknown
    {
    };

    /* Windows.UI.Composition.ICompositionObject, up to its compositor */
    struct __declspec(uuid("bcb4ad45-7609-4550-934f-16002a68fded")) __declspec(novtable) ICwCompositionObject : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Compositor(ICompositor **Value) = 0;
    };

    struct __declspec(uuid("889f2ea9-b79d-5d86-ab2c-62ff6544ae18")) __declspec(novtable) ICwCompositorForSystem : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetHostingWindow(IInspectable **Window) = 0;
    };

    using InputHandler = wf::ITypedEventHandler<IInspectable *, wuc::InputEnabledEventArgs *>;
    using FocusHandler = wf::ITypedEventHandler<IInspectable *, wuc::CoreWindowEventArgs *>;
    using KeyHandler = wf::ITypedEventHandler<IInspectable *, wuc::KeyEventArgs *>;
    using CharacterHandler = wf::ITypedEventHandler<IInspectable *, wuc::CharacterReceivedEventArgs *>;
    using PointerHandler = wf::ITypedEventHandler<IInspectable *, wuc::PointerEventArgs *>;
    using HitTestHandler = wf::ITypedEventHandler<IInspectable *, wuc::TouchHitTestingEventArgs *>;
    using BoundsHandler = wf::ITypedEventHandler<wuc::CoreComponentInputSource *, wuc::ClosestInteractiveBoundsRequestedEventArgs *>;
    using RedirectHandler = wf::ITypedEventHandler<wuc::ICorePointerRedirector *, wuc::PointerEventArgs *>;

    /* One queue of a composition input sink; state 2 follows a window, 3 also routes it */
    typedef struct _CW_INPUT_QUEUE
    {
        UINT32 State;
        HWND Window;
        BYTE Routing[40];
    } CW_INPUT_QUEUE;

    /* What NtCreateCompositionInputSink takes; InputKindQueue says which queue each kind uses */
    typedef struct _CW_INPUT_SINK_DESCRIPTION
    {
        UINT32 Size;
        UINT32 ViewId; /* view told when input is aimed at the sink */
        CW_INPUT_QUEUE Queues[5];
        UINT64 Reserved;
    } CW_INPUT_SINK_DESCRIPTION;

    static_assert(sizeof(CW_INPUT_SINK_DESCRIPTION) == 296, "input sink description size");

    /* lParam of the closest interactive bounds message, in screen pixels */
    typedef struct _CW_CLOSEST_BOUNDS_REQUEST
    {
        POINT Pointer;
        RECT Search;
        RECT Closest;
    } CW_CLOSEST_BOUNDS_REQUEST;

    /* Queue of each pointer kind bit, from bit 0: touch, pen, mouse, touchpad */
    const UINT InputKindQueue[4] = { 2, 3, 0, 1 };
    const UINT InputSpareQueue = 4;
    const ULONG InputSinkOrdinal = 1019;
    const ULONG InputImplicitSinkOrdinal = 1044;

    /* WM_CONTEXTMENU from a touch press carries this signature in its extra info */
    const ULONG InputTouchSignatureMask = 0xFFFFFF80;
    const ULONG InputTouchSignature = 0xFF515780;

    /* Feedback kinds of SetWindowFeedbackSetting; the first two stay on, the rest go off */
    const UINT32 InputFeedbackFirst = 1;
    const UINT32 InputFeedbackLast = 11;
    const UINT32 InputFeedbackKeptOn = 2;

    typedef BOOL (WINAPI *PFN_ROUTING_INFO_FOR_WINDOW)(HWND, PVOID);
    typedef BOOL (WINAPI *PFN_SET_FEEDBACK)(HWND, UINT32, DWORD, UINT32, const VOID *);
    typedef BOOL (WINAPI *PFN_REGISTER_HIT_TESTING)(HWND, ULONG);

    /* IDCompositionVisualPartner, which carries an input sink like a composition visual does */
    struct __declspec(uuid("2c4eef28-1bc0-4736-b7dd-b62692f9bd67")) __declspec(novtable) ICwVisualPartner : IUnknown
    {
    };

    /* Slot of SetInputSink on IDCompositionVisualPartner */
    const ULONG InputPartnerSinkSlot = 35;

    /* Windows.UI.Core.ContextMenuRequestedEventArgs */
    struct __declspec(uuid("2aa8158f-ea82-4d47-8177-eaf6488f5b80")) __declspec(novtable) ICwContextMenuRequestedEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_IsFromTouch(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Position(wf::Point *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_PixelPosition(wf::Point *Value) = 0;
    };

    /* TypedEventHandler<IInspectable, ContextMenuRequestedEventArgs> */
    struct __declspec(uuid("24120ddd-c9c1-5ad4-8c61-97926e9f0093")) __declspec(novtable) ICwContextMenuHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(IInspectable *Sender, ICwContextMenuRequestedEventArgs *Args) = 0;
    };

    struct __declspec(uuid("c1eb11ba-7638-4e21-adbc-423a14fb197f")) __declspec(novtable) ICwInternalCoreInput : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE add_ContextMenuRequested(ICwContextMenuHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ContextMenuRequested(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("b6cd372b-55e6-4ad6-9356-0552073f9467")) __declspec(novtable) ICwInternalCoreInput2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetKeyState(ws::VirtualKey Key, wuc::CoreVirtualKeyStates *Value) = 0;
    };

    /* IPrivateCoreInput; its methods are the ones ICoreInputInterop2 has */
    struct __declspec(uuid("b8a2acd7-a0f0-40ee-8ee7-c82f59cc5cd4")) __declspec(novtable) ICwPrivateCoreInput : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_WindowHandle(HWND *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE ChangeHostingContext(HWND NewParent, UINT32 ViewInstanceId) = 0;
    };

    /* The composition input sink a source feeds, for callers that take it over */
    struct __declspec(uuid("54461442-d01b-46a6-a6f8-fad13ed57f6a")) __declspec(novtable) ICwLocalCoreInput : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE get_InputHandle(HANDLE *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE DetachInputHandle(HANDLE *Value) = 0;
    };

    struct __declspec(uuid("ce76f6d8-4883-406c-a333-c8c9267363c3")) __declspec(novtable) ICwOneCoreTouchHitTesting : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE add_OneCoreTouchHitTesting(HitTestHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_OneCoreTouchHitTesting(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("98adb71e-5aed-4cc9-a346-3146fbf19584")) __declspec(novtable) ICwOneCoreClosestBounds : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE add_OneCoreClosestInteractiveBoundsRequested(BoundsHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_OneCoreClosestInteractiveBoundsRequested(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("cdf1c1be-efbf-459e-8ad3-7352e9a98807")) __declspec(novtable) ICwCoordinateConversion : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_CoordinateConversionId(cwabi::CW_COORDINATE_CONVERSION_ID *Value) = 0;
    };

    struct ICwDirectManipulationInterop;

    /* TypedEventHandler<IInternalDirectManipulationInterop, PointerEventArgs> */
    struct __declspec(uuid("fdcee279-6166-5609-99c3-25bd81019383")) __declspec(novtable) ICwDirectManipulationHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(ICwDirectManipulationInterop *Sender, wuc::IPointerEventArgs *Args) = 0;
    };

    struct __declspec(uuid("4672ca0b-43ba-591d-abd0-3806278c5845")) __declspec(novtable) ICwDirectManipulationInterop : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE add_DirectManipulationHitTest(ICwDirectManipulationHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_DirectManipulationHitTest(EventRegistrationToken Token) = 0;
    };

    /* Windows.UI.Internal.Input.InputSite statics, as far as windows and input sources use them */
    struct __declspec(uuid("73f80911-7a51-5b0f-906b-f6402ea6c3cb")) __declspec(novtable) ICwInputSiteStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetForVisual(IInspectable *Visual, IInspectable **Site) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetForHwnd(UINT64 Window, IInspectable **Site) = 0;
    };

    /* Windows.UI.Internal.Input.WindowsMessageDelivery statics */
    struct __declspec(uuid("51344833-a92f-5989-87ed-e1282500d7c8")) __declspec(novtable) ICwMessageDeliveryStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateForInputSite(IInspectable *Site, UINT64 WindowId, INT32 Type, IInspectable **Delivery) = 0;
        virtual HRESULT STDMETHODCALLTYPE TryGetForInputSite(IInspectable *Site, IInspectable **Delivery) = 0;
    };

    FARPROC
    InputUserProc(
        _In_ LPCSTR Name)
    {
        HMODULE User32 = GetModuleHandleW(L"user32.dll");
        return User32 ? GetProcAddress(User32, Name) : nullptr;
    }

    HINSTANCE
    InputModule(VOID)
    {
        HMODULE Module = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&InputModule), &Module);
        return Module;
    }

    HRESULT
    InputLastError(VOID)
    {
        const DWORD Error = GetLastError();
        return HRESULT_FROM_WIN32(Error ? Error : ERROR_ASSERTION_FAILURE);
    }

    HRESULT
    OriginateFailure(
        _In_ HRESULT Status)
    {
        RoOriginateError(Status, nullptr);
        return Status;
    }

    bool
    InputRestricted(VOID)
    {
        HMODULE Kernel32 = GetModuleHandleW(L"kernel32.dll");
        auto GetPolicy = Kernel32 ? (PFN_MITIGATION_POLICY)GetProcAddress(Kernel32, "GetProcessMitigationPolicy") : nullptr;
        DWORD Policy = 0;

        if (!GetPolicy || !GetPolicy(GetCurrentProcess(), InputSystemCallFilterPolicy, &Policy, sizeof(Policy)))
            return false;
        return (Policy & 0xF) == InputRestrictedFilter;
    }

    typedef HRESULT (STDMETHODCALLTYPE *PFN_PARTNER_SET_SINK)(IUnknown *, HANDLE);

    PFN_CREATE_COMPOSITION_INPUT_SINK
    InputSinkCreator(
        _In_ ULONG Ordinal)
    {
        HMODULE Composition = LoadLibraryW(L"dcomp.dll");
        if (!Composition)
            return nullptr;
        return (PFN_CREATE_COMPOSITION_INPUT_SINK)GetProcAddress(Composition, MAKEINTRESOURCEA(Ordinal));
    }

    /* A composition object fed by an input sink; sources binding the same object share one entry */
    struct InputSinkEntry
    {
        InputSinkEntry *Next;
        IUnknown *Target;
        HANDLE Sink;
        CW_INPUT_SINK_DESCRIPTION Description;
        rt::ComPtr<IUnknown> Partner;
        rt::ComPtr<IVisual> Visual;
        ULONG Windows;
    };

    SRWLOCK InputSinkLock = SRWLOCK_INIT;
    InputSinkEntry *InputSinkList;
    ULONG InputSinkCount;

    HRESULT
    InputAttachSink(
        _In_ InputSinkEntry *Entry,
        _In_opt_ HANDLE Sink)
    {
        if (Entry->Partner)
        {
            auto Table = *reinterpret_cast<PFN_PARTNER_SET_SINK *const *>(Entry->Partner.Get());
            return Table[InputPartnerSinkSlot](Entry->Partner.Get(), Sink);
        }
        if (Entry->Visual)
        {
            rt::ComPtr<IVisualPrivate> Internal;
            FailFastOnError(Entry->Visual.As(Internal));
            return Internal->SetInputSink(Sink);
        }
        return S_OK;
    }

    void
    InputInitQueue(
        _Out_ CW_INPUT_QUEUE *Queue,
        _In_opt_ HWND Window)
    {
        *Queue = {};
        if (Window)
        {
            auto Routing = (PFN_ROUTING_INFO_FOR_WINDOW)InputUserProc("GetRoutingInfoForWindowHandle");
            Queue->State = (Routing && Routing(Window, Queue->Routing)) ? 3 : 2;
        }
        Queue->Window = Window;
    }

    /** @brief The binding of one input source to a composition visual through a composition input sink */
    class InputSinkBinding
    {
    public:
        ~InputSinkBinding()
        {
            Cleanup();
        }

        HRESULT
        SetInputSource(
            _In_opt_ HWND Window,
            _In_opt_ IUnknown *Source,
            _In_ ULONG Kinds,
            _In_ bool Implicit,
            _In_ UINT32 ViewId)
        {
            rt::ComPtr<IUnknown> Partner;
            rt::ComPtr<IVisual> Visual;

            if (Kinds & ~InputPointerKindAll)
                return OriginateFailure(E_INVALIDARG);
            if (!Source)
            {
                Cleanup();
                return S_OK;
            }
            if (m_Entry)
                return OriginateFailure(E_UNEXPECTED);

            AcquireSRWLockExclusive(&InputSinkLock);
            HRESULT Status = Source->QueryInterface(__uuidof(ICwVisualPartner), Partner.PutVoid());
            if (FAILED(Status))
                Status = Source->QueryInterface(__uuidof(IVisual), Visual.PutVoid());
            if (SUCCEEDED(Status))
            {
                bool Created = false;
                InputSinkEntry *Entry = FindEntry(Source);
                if (!Entry)
                {
                    Entry = AddEntry(Source, Partner.Get(), Visual.Get());
                    Created = Entry != nullptr;
                    if (!Entry)
                        Status = E_OUTOFMEMORY;
                }
                if (Entry)
                {
                    Status = Register(Entry, Kinds, Window, Implicit, ViewId);
                    if (SUCCEEDED(Status))
                    {
                        m_Entry = Entry;
                        m_Kinds = Kinds;
                    }
                    else if (Created)
                    {
                        Unlink(Entry);
                    }
                }
            }
            ReleaseSRWLockExclusive(&InputSinkLock);
            return Status;
        }

        void
        Cleanup()
        {
            AcquireSRWLockExclusive(&InputSinkLock);
            if (m_Entry)
            {
                Register(m_Entry, m_Kinds, nullptr, false, 0);
                RemoveEntry(m_Entry);
                m_Entry = nullptr;
                m_Kinds = 0;
            }
            ReleaseSRWLockExclusive(&InputSinkLock);
        }

        HANDLE
        Handle()
        {
            AcquireSRWLockShared(&InputSinkLock);
            HANDLE Sink = m_Entry ? m_Entry->Sink : nullptr;
            ReleaseSRWLockShared(&InputSinkLock);
            return Sink;
        }

        /* Hands the sink to the caller and lets go of the visual it fed */
        HANDLE
        Detach()
        {
            HANDLE Sink = nullptr;

            AcquireSRWLockExclusive(&InputSinkLock);
            if (m_Entry)
            {
                Sink = m_Entry->Sink;
                m_Entry->Sink = nullptr;
                RemoveEntry(m_Entry);
                m_Entry = nullptr;
                m_Kinds = 0;
            }
            ReleaseSRWLockExclusive(&InputSinkLock);
            return Sink;
        }

    private:
        static InputSinkEntry *
        FindEntry(
            _In_ IUnknown *Source)
        {
            for (InputSinkEntry *Entry = InputSinkList; Entry; Entry = Entry->Next)
            {
                if (Entry->Target == Source)
                    return Entry;
            }
            return nullptr;
        }

        static InputSinkEntry *
        AddEntry(
            _In_ IUnknown *Source,
            _In_opt_ IUnknown *Partner,
            _In_opt_ IVisual *Visual)
        {
            InputSinkEntry *Entry = new (std::nothrow) InputSinkEntry();
            if (!Entry)
                return nullptr;
            Entry->Target = Source;
            Entry->Description.Size = sizeof(Entry->Description);
            Entry->Partner = Partner;
            Entry->Visual = Visual;
            Entry->Next = InputSinkList;
            InputSinkList = Entry;
            InputSinkCount++;
            return Entry;
        }

        static void
        Unlink(
            _In_ InputSinkEntry *Entry)
        {
            for (InputSinkEntry **Link = &InputSinkList; *Link; Link = &(*Link)->Next)
            {
                if (*Link == Entry)
                {
                    *Link = Entry->Next;
                    break;
                }
            }
            if (Entry->Sink)
                CloseHandle(Entry->Sink);
            InputSinkCount--;
            delete Entry;
        }

        /* Rebuilds the sink with the queues of Kinds following Window; a sink dcomp cannot make is not an error */
        static HRESULT
        Register(
            _In_ InputSinkEntry *Entry,
            _In_ ULONG Kinds,
            _In_opt_ HWND Window,
            _In_ bool Implicit,
            _In_ UINT32 ViewId)
        {
            CW_INPUT_SINK_DESCRIPTION &Description = Entry->Description;
            HANDLE Sink = nullptr;

            for (UINT Bit = 0; Window && Bit < ARRAYSIZE(InputKindQueue); Bit++)
            {
                if ((Kinds & (1u << Bit)) && Description.Queues[InputKindQueue[Bit]].Window)
                    return OriginateFailure(E_INVALIDARG);
            }
            for (UINT Bit = 0; Bit < ARRAYSIZE(InputKindQueue); Bit++)
            {
                if (Kinds & (1u << Bit))
                    InputInitQueue(&Description.Queues[InputKindQueue[Bit]], Window);
            }
            Description.Queues[InputSpareQueue] = {};
            Description.ViewId = ViewId;

            auto CreateSink = InputSinkCreator(Implicit ? InputImplicitSinkOrdinal : InputSinkOrdinal);
            if (!CreateSink || CreateSink(&Description, &Sink) < 0)
                return S_OK;

            HRESULT Status = InputAttachSink(Entry, Sink);
            if (SUCCEEDED(Status))
            {
                if (Entry->Sink)
                    CloseHandle(Entry->Sink);
                Entry->Sink = Sink;
                if (Window)
                    Entry->Windows++;
                return Status;
            }

            CloseHandle(Sink);
            for (UINT Bit = 0; Bit < ARRAYSIZE(InputKindQueue); Bit++)
            {
                if (Kinds & (1u << Bit))
                {
                    Description.Queues[InputKindQueue[Bit]].State = 0;
                    Description.Queues[InputKindQueue[Bit]].Window = nullptr;
                }
            }
            return Status;
        }

        /* The last window bound to an entry takes the sink off its visual and frees it */
        static void
        RemoveEntry(
            _In_ InputSinkEntry *Entry)
        {
            Entry->Windows--;
            if (Entry->Windows)
                return;

            if (Entry->Visual)
            {
                rt::ComPtr<IVisualPrivate> Internal;
                if (SUCCEEDED(Entry->Visual.As(Internal)))
                    Internal->SetInputSink(nullptr);
                Entry->Visual.Reset();
            }
            if (Entry->Partner)
            {
                InputAttachSink(Entry, nullptr);
                Entry->Partner.Reset();
            }
            Unlink(Entry);
        }

        InputSinkEntry *m_Entry = nullptr;
        ULONG m_Kinds = 0;
    };

    /* Source instances share their window class; the last one gone unregisters it */
    SRWLOCK InputSourceLock = SRWLOCK_INIT;
    ULONG InputSourceCount[2];

    /** @brief Windows.UI.Core.ContextMenuRequestedEventArgs; a request counts as handled unless a handler says otherwise */
    class ContextMenuArgs final : public rt::Object<ContextMenuArgs, ICwContextMenuRequestedEventArgs, wuc::ICoreWindowEventArgs>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Core.ContextMenuRequestedEventArgs"; }
        static bool Agile() noexcept { return false; }
        static constexpr ULONG WeakReferenceSlot = 1;

        ContextMenuArgs(
            _In_ HWND Window,
            _In_ LPARAM Point,
            _In_ LPARAM Extra) noexcept
        {
            m_FromTouch = ((ULONG)Extra & InputTouchSignatureMask) == InputTouchSignature;
            m_Pixel.X = (FLOAT)(SHORT)LOWORD(Point);
            m_Pixel.Y = (FLOAT)(SHORT)HIWORD(Point);
            m_Position = m_Pixel;
            if (m_Pixel.X != -1.0f || m_Pixel.Y != -1.0f)
            {
                POINT Client = { (LONG)m_Pixel.X, (LONG)m_Pixel.Y };
                const FLOAT Scale = CwScaleForWindow(Window);
                ScreenToClient(Window, &Client);
                m_Position.X = (FLOAT)Client.x / Scale;
                m_Position.Y = (FLOAT)Client.y / Scale;
            }
        }

        STDMETHODIMP
        get_IsFromTouch(
            boolean *Value) override
        {
            *Value = m_FromTouch;
            return S_OK;
        }

        STDMETHODIMP
        get_Position(
            wf::Point *Value) override
        {
            *Value = m_Position;
            return S_OK;
        }

        STDMETHODIMP
        get_PixelPosition(
            wf::Point *Value) override
        {
            *Value = m_Pixel;
            return S_OK;
        }

        STDMETHODIMP
        get_Handled(
            boolean *Value) override
        {
            *Value = m_Handled;
            return S_OK;
        }

        STDMETHODIMP
        put_Handled(
            boolean Value) override
        {
            m_Handled = Value;
            return S_OK;
        }

    private:
        boolean m_FromTouch = FALSE;
        boolean m_Handled = TRUE;
        wf::Point m_Pixel = {};
        wf::Point m_Position = {};
    };

    /** @brief Windows.UI.Core.ClosestInteractiveBoundsRequestedEventArgs, in the screen pixels of the request */
    class ClosestBoundsArgs final : public rt::Object<ClosestBoundsArgs, wuc::IClosestInteractiveBoundsRequestedEventArgs>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Core.ClosestInteractiveBoundsRequestedEventArgs"; }
        static bool Agile() noexcept { return false; }

        explicit ClosestBoundsArgs(
            _In_ const CW_CLOSEST_BOUNDS_REQUEST &Request) noexcept
        {
            m_Pointer = { (FLOAT)Request.Pointer.x, (FLOAT)Request.Pointer.y };
            m_Search = { (FLOAT)Request.Search.left, (FLOAT)Request.Search.top, (FLOAT)(Request.Search.right - Request.Search.left),
                         (FLOAT)(Request.Search.bottom - Request.Search.top) };
        }

        STDMETHODIMP
        get_PointerPosition(
            wf::Point *Value) override
        {
            *Value = m_Pointer;
            return S_OK;
        }

        STDMETHODIMP
        get_SearchBounds(
            wf::Rect *Value) override
        {
            *Value = m_Search;
            return S_OK;
        }

        STDMETHODIMP
        get_ClosestInteractiveBounds(
            wf::Rect *Value) override
        {
            *Value = m_Closest;
            return S_OK;
        }

        STDMETHODIMP
        put_ClosestInteractiveBounds(
            wf::Rect Value) override
        {
            m_Closest = Value;
            return S_OK;
        }

    private:
        wf::Point m_Pointer = {};
        wf::Rect m_Search = {};
        wf::Rect m_Closest = {};
    };

    /** @brief An input source: a window of its own whose input is raised as Windows.UI.Core events */
    template <bool Component>
    class CoreInputSource final
        : public rt::Object<CoreInputSource<Component>, wuc::ICoreInputSourceBase, wuc::ICorePointerInputSource,
                            wuc::ICorePointerInputSource2, wuc::ICoreKeyboardInputSource, wuc::ICoreKeyboardInputSource2,
                            wuc::ICoreComponentFocusable, wuc::ICoreTouchHitTesting, wuc::ICoreClosestInteractiveBoundsRequested,
                            wuc::ICorePointerRedirector, rt::Cloaked<ICwInputTimestamp>, rt::Cloaked<ICoreInputInterop2>,
                            rt::Cloaked<ICoreInputInterop>, rt::Cloaked<ICwTextInputConsumer>, rt::Cloaked<ICwInternalCoreInput>,
                            rt::Cloaked<ICwInternalCoreInput2>, rt::Cloaked<ICwLocalCoreInput>, rt::Cloaked<ICwOneCoreTouchHitTesting>,
                            rt::Cloaked<ICwOneCoreClosestBounds>, rt::Cloaked<ICwCoordinateConversion>,
                            rt::Cloaked<ICwDirectManipulationInterop>, rt::Cloaked<ICwInputSiteProvider>,
                            rt::Cloaked<ICwPrivateCoreInput>>
    {
    public:
        static constexpr ULONG WeakReferenceSlot = 1;

        static const wchar_t *
        ClassName()
        {
            return Component ? L"Windows.UI.Core.CoreComponentInputSource" : L"Windows.UI.Core.CoreIndependentInputSource";
        }

        ~CoreInputSource()
        {
            Cleanup();
        }

        /* Finds the window to host in, takes the thread's dispatcher and makes the source window */
        HRESULT
        Initialize(
            _In_ ULONG PointerKinds,
            _In_ ULONG Options,
            _In_opt_ IUnknown *Owner,
            _In_opt_ HWND Window)
        {
            rt::ComPtr<IInspectable> Partner;
            rt::ComPtr<wuc::ICoreWindow> ThreadWindow;

            m_PointerKinds = PointerKinds;
            AcquireSRWLockExclusive(&InputSourceLock);
            InputSourceCount[Component]++;
            m_Counted = true;
            m_Restricted = InputRestricted();

            if (Owner && SUCCEEDED(Owner->QueryInterface(__uuidof(ICwIslandPartner), m_IslandPartner.PutVoid())))
                Partner = PartnerWindow();

            CwGetWindowForThread(ThreadWindow.Put());
            if (ThreadWindow)
                AttachDispatcher();

            if (!Partner)
            {
                if (Window)
                    m_HostWindow = Window;
                else if (Component && ThreadWindow)
                    m_HostWindow = WindowOf(ThreadWindow.Get());
            }
            else
            {
                AdoptPartner(Partner.Get());
                if (ThreadWindow && m_HostWindow != WindowOf(ThreadWindow.Get()))
                    RoOriginateError(E_INVALIDARG, nullptr);
            }

            HRESULT Status = CreateSourceWindow();
            if (SUCCEEDED(Status) && !m_Dispatcher)
                Status = AttachDispatcher();
            if (SUCCEEDED(Status))
            {
                if (Component && (CwActivateHostPresent() || CwInputServiceEnabled()))
                    AttachTextInputProducer();
                CreateDefaultCursor();
                SetVisualizationFeedback(m_Window);
            }

            m_Options = Options & 1;
            ReleaseSRWLockExclusive(&InputSourceLock);
            return Status;
        }

        /* ICoreInputSourceBase */
        STDMETHODIMP
        get_Dispatcher(
            wuc::ICoreDispatcher **Value) override
        {
            *Value = nullptr;
            return m_Dispatcher.CopyTo(Value);
        }

        STDMETHODIMP
        get_IsInputEnabled(
            boolean *Value) override
        {
            HRESULT Status = CheckAccess();
            if (FAILED(Status))
                return Status;
            *Value = IsWindowEnabled(m_Window) != FALSE;
            return S_OK;
        }

        STDMETHODIMP
        put_IsInputEnabled(
            boolean Value) override
        {
            HRESULT Status = CheckAccess();
            if (FAILED(Status))
                return Status;
            EnableWindow(m_Window, Value != FALSE);
            if (Value && Component)
                SetFocus(m_Window);
            return S_OK;
        }

        STDMETHODIMP
        add_InputEnabled(
            InputHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_InputEnabled.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_InputEnabled(
            EventRegistrationToken Token) override
        {
            return m_InputEnabled.Remove(Token);
        }

        /* ICorePointerInputSource */
        STDMETHODIMP
        ReleasePointerCapture() override
        {
            HRESULT Status = CheckAccess();
            if (FAILED(Status))
                return Status;
            if (!ReleaseCapture())
                return InputLastError();
            return S_OK;
        }

        STDMETHODIMP
        SetPointerCapture() override
        {
            HRESULT Status = CheckAccess();
            if (FAILED(Status))
                return Status;
            SetCapture(m_Window);
            return S_OK;
        }

        STDMETHODIMP
        get_HasCapture(
            boolean *Value) override
        {
            HRESULT Status = CheckAccess();
            if (FAILED(Status))
                return Status;
            *Value = GetCapture() == m_Window;
            return S_OK;
        }

        /* The cursor in device independent pixels of the window under it */
        STDMETHODIMP
        get_PointerPosition(
            wf::Point *Value) override
        {
            POINT Cursor = {};

            HRESULT Status = CheckAccess();
            if (FAILED(Status))
                return Status;
            if (!GetCursorPos(&Cursor))
                return InputLastError();

            const FLOAT Scale = CwScaleForWindow(WindowFromPoint(Cursor));
            Value->X = (FLOAT)Cursor.x / Scale;
            Value->Y = (FLOAT)Cursor.y / Scale;
            return S_OK;
        }

        STDMETHODIMP
        get_PointerCursor(
            wuc::ICoreCursor **Value) override
        {
            HRESULT Status = CheckAccess();
            if (FAILED(Status))
                return Status;

            *Value = nullptr;
            if (!m_Cursor)
                return m_CursorHidden ? S_OK : OriginateFailure(E_UNEXPECTED);
            return m_Cursor.CopyTo(Value);
        }

        /* A null cursor hides it; the cursor is kept even when it has no handle */
        STDMETHODIMP
        put_PointerCursor(
            wuc::ICoreCursor *Value) override
        {
            HRESULT Status = CheckAccess();
            if (FAILED(Status))
                return Status;

            if (Value)
            {
                HCURSOR Handle = CwCursorHandle(Value);
                if (Handle)
                {
                    SetCursor(Handle);
                    m_CursorHidden = false;
                }
                else
                {
                    Status = OriginateFailure(E_INVALIDARG);
                }
            }
            else
            {
                SetCursor(nullptr);
                m_CursorHidden = true;
            }
            m_Cursor = Value;
            return Status;
        }

        STDMETHODIMP
        add_PointerCaptureLost(
            PointerHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_PointerCaptureLost.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_PointerCaptureLost(
            EventRegistrationToken Token) override
        {
            return m_PointerCaptureLost.Remove(Token);
        }

        STDMETHODIMP
        add_PointerEntered(
            PointerHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_PointerEntered.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_PointerEntered(
            EventRegistrationToken Token) override
        {
            return m_PointerEntered.Remove(Token);
        }

        STDMETHODIMP
        add_PointerExited(
            PointerHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_PointerExited.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_PointerExited(
            EventRegistrationToken Token) override
        {
            return m_PointerExited.Remove(Token);
        }

        STDMETHODIMP
        add_PointerMoved(
            PointerHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_PointerMoved.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_PointerMoved(
            EventRegistrationToken Token) override
        {
            return m_PointerMoved.Remove(Token);
        }

        STDMETHODIMP
        add_PointerPressed(
            PointerHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_PointerPressed.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_PointerPressed(
            EventRegistrationToken Token) override
        {
            return m_PointerPressed.Remove(Token);
        }

        STDMETHODIMP
        add_PointerReleased(
            PointerHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_PointerReleased.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_PointerReleased(
            EventRegistrationToken Token) override
        {
            return m_PointerReleased.Remove(Token);
        }

        STDMETHODIMP
        add_PointerWheelChanged(
            PointerHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_PointerWheelChanged.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_PointerWheelChanged(
            EventRegistrationToken Token) override
        {
            return m_PointerWheelChanged.Remove(Token);
        }

        /* ICorePointerInputSource2 */
        STDMETHODIMP
        get_DispatcherQueue(
            ws::IDispatcherQueue **Value) override
        {
            *Value = nullptr;
            if (m_Dispatcher)
                FailFastOnError(CwDispatcherQueue(CwDispatcherObject(m_Dispatcher.Get()), Value));
            return S_OK;
        }

        /* ICoreKeyboardInputSource */
        STDMETHODIMP
        GetCurrentKeyState(
            ws::VirtualKey Key,
            wuc::CoreVirtualKeyStates *Value) override
        {
            HRESULT Status = CheckComponentAccess();
            if (FAILED(Status))
                return Status;

            const SHORT State = GetAsyncKeyState((int)Key);
            UINT32 Result = (State & 1) ? wuc::CoreVirtualKeyStates_Locked : wuc::CoreVirtualKeyStates_None;
            if (State < 0)
                Result |= wuc::CoreVirtualKeyStates_Down;
            *Value = (wuc::CoreVirtualKeyStates)Result;
            return S_OK;
        }

        STDMETHODIMP
        add_CharacterReceived(
            CharacterHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_CharacterReceived.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_CharacterReceived(
            EventRegistrationToken Token) override
        {
            return m_CharacterReceived.Remove(Token);
        }

        STDMETHODIMP
        add_KeyDown(
            KeyHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_KeyDown.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_KeyDown(
            EventRegistrationToken Token) override
        {
            return m_KeyDown.Remove(Token);
        }

        STDMETHODIMP
        add_KeyUp(
            KeyHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_KeyUp.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_KeyUp(
            EventRegistrationToken Token) override
        {
            return m_KeyUp.Remove(Token);
        }

        /* ICoreKeyboardInputSource2; without a text input producer there is no device to name */
        STDMETHODIMP
        GetCurrentKeyEventDeviceId(
            HSTRING *Value) override
        {
            HRESULT Status = CheckComponentAccess();
            if (FAILED(Status))
                return Status;
            *Value = nullptr;
            if (m_Producer)
                return m_Producer->GetCurrentKeyEventDeviceId(Value);
            return S_OK;
        }

        /* ICoreComponentFocusable */
        STDMETHODIMP
        get_HasFocus(
            boolean *Value) override
        {
            HRESULT Status = CheckComponentAccess();
            if (FAILED(Status))
                return Status;
            *Value = GetFocus() == m_Window;
            return S_OK;
        }

        STDMETHODIMP
        add_GotFocus(
            FocusHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_GotFocus.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_GotFocus(
            EventRegistrationToken Token) override
        {
            return m_GotFocus.Remove(Token);
        }

        STDMETHODIMP
        add_LostFocus(
            FocusHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_LostFocus.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_LostFocus(
            EventRegistrationToken Token) override
        {
            return m_LostFocus.Remove(Token);
        }

        /* ICoreTouchHitTesting */
        STDMETHODIMP
        add_TouchHitTesting(
            HitTestHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return AddHitTesting(m_TouchHitTesting, Handler, Token);
        }

        STDMETHODIMP
        remove_TouchHitTesting(
            EventRegistrationToken Token) override
        {
            return RemoveHitTesting(m_TouchHitTesting, Token);
        }

        /* ICoreClosestInteractiveBoundsRequested */
        STDMETHODIMP
        add_ClosestInteractiveBoundsRequested(
            BoundsHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_ClosestBounds.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_ClosestInteractiveBoundsRequested(
            EventRegistrationToken Token) override
        {
            return m_ClosestBounds.Remove(Token);
        }

        /* ICorePointerRedirector */
        STDMETHODIMP
        add_PointerRoutedAway(
            RedirectHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_RoutedAway.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_PointerRoutedAway(
            EventRegistrationToken Token) override
        {
            return m_RoutedAway.Remove(Token);
        }

        STDMETHODIMP
        add_PointerRoutedTo(
            RedirectHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_RoutedTo.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_PointerRoutedTo(
            EventRegistrationToken Token) override
        {
            return m_RoutedTo.Remove(Token);
        }

        STDMETHODIMP
        add_PointerRoutedReleased(
            RedirectHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_RoutedReleased.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_PointerRoutedReleased(
            EventRegistrationToken Token) override
        {
            return m_RoutedReleased.Remove(Token);
        }

        /* ICoreInputInterop2 */
        STDMETHODIMP
        get_WindowHandle(
            HWND *Value) override
        {
            *Value = m_Window;
            return S_OK;
        }

        /* The producer follows the source into the new view */
        STDMETHODIMP
        ChangeHostingContext(
            HWND NewParent,
            UINT32 ViewInstanceId) override
        {
            typedef HRESULT (STDMETHODCALLTYPE *PFN_PRODUCER_VIEW)(IUnknown *, UINT32);
            rt::ComPtr<IUnknown> Internal;

            SetParent(m_Window, NewParent);
            if (!m_Producer)
                return S_OK;
            cwcomp::FailFastOnError(m_Producer->QueryInterface(__uuidof(ICwTextInputProducerInternal), Internal.PutVoid()));
            auto Table = *reinterpret_cast<PFN_PRODUCER_VIEW *const *>(Internal.Get());
            cwcomp::FailFastOnError(Table[CW_PRODUCER_HOSTING_CONTEXT](Internal.Get(), ViewInstanceId));
            return S_OK;
        }

        /* ICoreInputInterop; points the source's pointer queues at a composition visual through an input sink */
        STDMETHODIMP
        SetInputSource(
            IUnknown *Value) override
        {
            if (m_InputSite)
                return OriginateFailure(E_INVALIDARG);
            if (Component)
            {
                HRESULT Status = CheckAccess();
                if (FAILED(Status))
                    return Status;
            }

            AcquireSRWLockExclusive(&InputSourceLock);
            HRESULT Status = m_Sink.SetInputSource(m_Window, Value, m_PointerKinds, false, 0);
            ReleaseSRWLockExclusive(&InputSourceLock);
            return Status;
        }

        STDMETHODIMP
        put_MessageHandled(
            boolean Value) override
        {
            m_MessageHandled = Value != FALSE;
            return S_OK;
        }

        /* ILastInputEventTimestamp */
        STDMETHODIMP
        get_LastInputEventTimestamp(
            wf::DateTime *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = CwInputTimestamp(m_LastInputTime);
            return S_OK;
        }

        /* ITextInputConsumer */
        STDMETHODIMP
        get_TextInputProducer(
            ICwTextInputProducer **Value) override
        {
            HRESULT Status = CheckComponentAccess();
            if (FAILED(Status))
                return Status;
            *Value = nullptr;
            if (!m_Producer)
                return E_UNEXPECTED;
            return m_Producer.CopyTo(Value);
        }

        /* The first producer stays; a second one is refused but the call still reports why */
        STDMETHODIMP
        put_TextInputProducer(
            ICwTextInputProducer *Value) override
        {
            HRESULT Status = CheckComponentAccess();
            if (FAILED(Status))
                return Status;
            Status = m_Producer ? E_UNEXPECTED : S_OK;
            if (!Value)
                return E_INVALIDARG;
            if (!m_Producer)
                m_Producer = Value;
            return Status;
        }

        STDMETHODIMP
        InvokeAcceleratorKeyEventHandlers(
            wuc::IAcceleratorKeyEventArgs *Args) override
        {
            rt::ComPtr<wuc::ICoreWindowEventArgs> Handled;
            MSG Message;

            HRESULT Status = CheckComponentAccess();
            if (FAILED(Status))
                return Status;
            if (!Args)
                return E_INVALIDARG;
            UpdateArgsTime(Args);

            Status = CwAcceleratorMessage(Args, m_Window, &Message);
            if (FAILED(Status))
                return Status;
            if (CwDispatchAccelerator(CwDispatcherObject(m_Dispatcher.Get()), &Message) &&
                SUCCEEDED(Args->QueryInterface(__uuidof(wuc::ICoreWindowEventArgs), Handled.PutVoid())))
            {
                Handled->put_Handled(TRUE);
            }
            return S_OK;
        }

        STDMETHODIMP
        InvokeKeyDownEventHandlers(
            wuc::IKeyEventArgs *Args) override
        {
            HRESULT Status = CheckComponentAccess();
            if (FAILED(Status))
                return Status;
            if (!Args)
                return E_INVALIDARG;
            UpdateArgsTime(Args);
            m_KeyDown.Invoke(this->Identity(), Args);
            return ProcessKeyEvents(Args, false);
        }

        STDMETHODIMP
        InvokeKeyUpEventHandlers(
            wuc::IKeyEventArgs *Args) override
        {
            HRESULT Status = CheckComponentAccess();
            if (FAILED(Status))
                return Status;
            if (!Args)
                return E_INVALIDARG;
            UpdateArgsTime(Args);
            m_KeyUp.Invoke(this->Identity(), Args);
            return ProcessKeyEvents(Args, true);
        }

        STDMETHODIMP
        InvokeCharacterReceivedEventHandlers(
            wuc::ICharacterReceivedEventArgs *Args) override
        {
            HRESULT Status = CheckComponentAccess();
            if (FAILED(Status))
                return Status;
            if (!Args)
                return E_INVALIDARG;
            UpdateArgsTime(Args);
            m_CharacterReceived.Invoke(this->Identity(), Args);
            return S_OK;
        }

        /* A source has no system key events; they only drive the context menu keys */
        STDMETHODIMP
        InvokeSystemKeyDownEventHandlers(
            wuc::IKeyEventArgs *Args) override
        {
            if (!Args)
                return E_INVALIDARG;
            return ProcessKeyEvents(Args, false);
        }

        STDMETHODIMP
        InvokeSystemKeyUpEventHandlers(
            wuc::IKeyEventArgs *Args) override
        {
            if (!Args)
                return E_INVALIDARG;
            return ProcessKeyEvents(Args, true);
        }

        STDMETHODIMP
        InvokeNavigationFocusEventHandlers(
            ICwNavigationFocusEventArgs *Args) override
        {
            UNREFERENCED_PARAMETER(Args);
            return E_NOTIMPL;
        }

        STDMETHODIMP
        OnTextInputProducerFocusChanged(
            boolean Focused) override
        {
            UNREFERENCED_PARAMETER(Focused);
            return S_OK;
        }

        STDMETHODIMP
        OnEnableNonCUIDepartFocus(
            boolean Enable) override
        {
            UNREFERENCED_PARAMETER(Enable);
            return E_NOTIMPL;
        }

        /* IInternalCoreInput */
        STDMETHODIMP
        add_ContextMenuRequested(
            ICwContextMenuHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_ContextMenu.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_ContextMenuRequested(
            EventRegistrationToken Token) override
        {
            return m_ContextMenu.Remove(Token);
        }

        /* IInternalCoreInput2 */
        STDMETHODIMP
        GetKeyState(
            ws::VirtualKey Key,
            wuc::CoreVirtualKeyStates *Value) override
        {
            HRESULT Status = CheckComponentAccess();
            if (FAILED(Status))
                return Status;
            if (!Value)
                return E_INVALIDARG;
            return CwProducerKeyState(m_Producer.Get(), Key, Value);
        }

        /* IPrivateLocalCoreInput */
        STDMETHODIMP
        get_InputHandle(
            HANDLE *Value) override
        {
            *Value = m_Sink.Handle();
            if (!*Value)
                *Value = m_Detached;
            return *Value ? S_OK : E_INVALIDARG;
        }

        /* Takes the bound sink, or makes a sink of the source's own; the source keeps owning the handle */
        STDMETHODIMP
        DetachInputHandle(
            HANDLE *Value) override
        {
            HRESULT Status = S_OK;

            *Value = nullptr;
            if (!m_Window)
                return E_FAIL;

            HANDLE Bound = m_Sink.Handle() ? m_Sink.Detach() : nullptr;
            if (Bound)
            {
                if (m_Detached)
                    CloseHandle(m_Detached);
                m_Detached = Bound;
            }

            if (!m_Detached)
            {
                CW_INPUT_SINK_DESCRIPTION Description = {};
                Description.Size = sizeof(Description);
                for (UINT Bit = 0; Bit < ARRAYSIZE(InputKindQueue); Bit++)
                {
                    if (m_PointerKinds & (1u << Bit))
                        InputInitQueue(&Description.Queues[InputKindQueue[Bit]], m_Window);
                }

                auto CreateSink = InputSinkCreator(InputSinkOrdinal);
                if (!CreateSink)
                    return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
                Status = HRESULT_FROM_NT(CreateSink(&Description, &m_Detached));
            }

            if (FAILED(Status))
            {
                if (m_Detached)
                    CloseHandle(m_Detached);
                m_Detached = nullptr;
                return Status;
            }
            *Value = m_Detached;
            return Status;
        }

        /* IOneCoreTouchHitTesting */
        STDMETHODIMP
        add_OneCoreTouchHitTesting(
            HitTestHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return AddHitTesting(m_OneCoreHitTesting, Handler, Token);
        }

        STDMETHODIMP
        remove_OneCoreTouchHitTesting(
            EventRegistrationToken Token) override
        {
            return RemoveHitTesting(m_OneCoreHitTesting, Token);
        }

        /* IOneCoreClosestInteractiveBoundsRequested */
        STDMETHODIMP
        add_OneCoreClosestInteractiveBoundsRequested(
            BoundsHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_OneCoreBounds.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_OneCoreClosestInteractiveBoundsRequested(
            EventRegistrationToken Token) override
        {
            return m_OneCoreBounds.Remove(Token);
        }

        /* ICoordinateConversion; the id is the input sink handle */
        STDMETHODIMP
        get_CoordinateConversionId(
            cwabi::CW_COORDINATE_CONVERSION_ID *Value) override
        {
            HANDLE Handle = nullptr;
            HRESULT Status = get_InputHandle(&Handle);
            Value->Value = (UINT64)(ULONG_PTR)Handle;
            return Status;
        }

        /* IInternalDirectManipulationInterop */
        STDMETHODIMP
        add_DirectManipulationHitTest(
            ICwDirectManipulationHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_DirectManipulation.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_DirectManipulationHitTest(
            EventRegistrationToken Token) override
        {
            return m_DirectManipulation.Remove(Token);
        }

        /* IInputSiteProvider; the input site is made on first use */
        STDMETHODIMP
        get_InputSite(
            IInspectable **Value) override
        {
            *Value = nullptr;
            HRESULT Status = CheckAccess();
            if (FAILED(Status))
                return Status;
            if (!m_InputSite)
            {
                Status = CreateInputSite();
                if (FAILED(Status))
                    return Status;
            }
            return m_InputSite.CopyTo(Value);
        }

    private:
        static LRESULT CALLBACK
        SourceWindowProc(
            _In_ HWND Window,
            _In_ UINT Message,
            _In_ WPARAM WParam,
            _In_ LPARAM LParam)
        {
            if (Message == WM_CREATE)
            {
                auto Create = reinterpret_cast<const CREATESTRUCTW *>(LParam);
                SetWindowLongPtrW(Window, 0, reinterpret_cast<LONG_PTR>(Create->lpCreateParams));
                auto MouseInPointer = (PFN_MOUSE_IN_POINTER_FOR_WINDOW)InputUserProc("EnableMouseInPointerForWindow");
                if (MouseInPointer)
                    MouseInPointer(Window, TRUE);
            }

            auto Source = reinterpret_cast<CoreInputSource *>(GetWindowLongPtrW(Window, 0));
            if (!Source)
                return DefWindowProcW(Window, Message, WParam, LParam);
            if (Message == WM_DESTROY)
            {
                Source->m_Window = nullptr;
                SetWindowLongPtrW(Window, 0, 0);
                return DefWindowProcW(Window, Message, WParam, LParam);
            }

            /* Handlers may release the source; keep it alive until the message is done */
            rt::ComPtr<IUnknown> Hold(static_cast<wuc::ICoreInputSourceBase *>(Source));
            LRESULT Result = 0;
            const bool Handled = Source->HandleMessage(Message, WParam, LParam, &Result);
            const bool Claimed = Source->m_MessageHandled;
            Source->m_MessageHandled = false;
            if (Handled || Claimed)
                return Result;
            return DefWindowProcW(Window, Message, WParam, LParam);
        }

        bool
        HandleMessage(
            _In_ UINT Message,
            _In_ WPARAM WParam,
            _In_ LPARAM LParam,
            _Out_ LRESULT *Result)
        {
            const UINT32 PointerId = LOWORD(WParam);

            *Result = 0;
            if (CwIsTimedInputMessage(Message))
                m_LastInputTime = (DWORD)GetMessageTime();

            switch (Message)
            {
                case WM_ACTIVATE:
                    return true;
                case WM_SETFOCUS:
                    return RaiseFocus(m_GotFocus);
                case WM_KILLFOCUS:
                    return RaiseFocus(m_LostFocus);
                case WM_ENABLE:
                    return RaiseInputEnabled(WParam != 0);
                case WM_SETCURSOR:
                    return LOWORD(LParam) == HTCLIENT;
                case WM_KEYDOWN:
                case WM_SYSKEYDOWN:
                    return RaiseKey(m_KeyDown, WParam, LParam, Message == WM_SYSKEYDOWN, false);
                case WM_KEYUP:
                case WM_SYSKEYUP:
                    if (WParam == VK_MENU)
                        return false;
                    return RaiseKey(m_KeyUp, WParam, LParam, Message == WM_SYSKEYUP, true);
                case WM_CONTEXTMENU:
                    if (m_Producer && LParam == -1)
                        return true;
                    return RaiseContextMenu(LParam, GetMessageExtraInfo());
                case WM_CHAR:
                    return RaiseCharacter(WParam, LParam);
                case WM_CAPTURECHANGED:
                    return RaisePointer(m_PointerCaptureLost, MousePointerId);
                case WM_POINTERUPDATE:
                    TrackMouseEntry(PointerId);
                    RaisePointer(m_PointerMoved, PointerId);
                    return true;
                case WM_POINTERDOWN:
                    TrackMouseEntry(PointerId);
                    RaisePointer(m_PointerPressed, PointerId);
                    return true;
                case WM_POINTERUP:
                    return RaisePointer(m_PointerReleased, PointerId) || Component;
                case WM_POINTERENTER:
                    RaisePointer(m_PointerEntered, PointerId);
                    return true;
                case WM_POINTERLEAVE:
                    if (PointerId == MousePointerId)
                        m_MouseEntered = false;
                    RaisePointer(m_PointerExited, PointerId);
                    return true;
                case WM_POINTERCAPTURECHANGED:
                    RaisePointer(m_PointerCaptureLost, PointerId);
                    return true;
                case WM_POINTERWHEEL:
                case WM_POINTERHWHEEL:
                    RaisePointer(m_PointerWheelChanged, PointerId, GET_WHEEL_DELTA_WPARAM(WParam), Message == WM_POINTERHWHEEL);
                    return true;
                case WM_TOUCHHITTESTING:
                    return HitTest(reinterpret_cast<const CW_HIT_TEST_INPUT *>(LParam), Result);
                case InputMsgPointerRoutedTo:
                    RaiseRedirect(m_RoutedTo, PointerId);
                    return true;
                case InputMsgPointerRoutedAway:
                    RaiseRedirect(m_RoutedAway, PointerId);
                    return true;
                case InputMsgPointerRoutedReleased:
                    RaiseRedirect(m_RoutedReleased, PointerId);
                    return true;
                case InputMsgDirectManipulationHitTest:
                    return RaiseDirectManipulation(PointerId);
                case InputMsgClosestInteractiveBounds:
                    return RaiseClosestBounds(reinterpret_cast<CW_CLOSEST_BOUNDS_REQUEST *>(LParam));
                default:
                    return false;
            }
        }

        HRESULT
        CheckAccess() const
        {
            boolean Access = FALSE;
            if (!m_Dispatcher || FAILED(m_Dispatcher->get_HasThreadAccess(&Access)) || !Access)
                return OriginateFailure(RPC_E_WRONG_THREAD);
            return S_OK;
        }

        HRESULT
        CheckComponentAccess() const
        {
            HRESULT Status = CheckAccess();
            if (FAILED(Status))
                return Status;
            if (!Component)
                return OriginateFailure(InputComponentOnly);
            return S_OK;
        }

        static HWND
        WindowOf(
            _In_ wuc::ICoreWindow *Window)
        {
            rt::ComPtr<ICoreWindowInterop> Interop;
            HWND Handle = nullptr;

            if (SUCCEEDED(Window->QueryInterface(__uuidof(ICoreWindowInterop), Interop.PutVoid())))
                Interop->get_WindowHandle(&Handle);
            return Handle;
        }

        /* An island owner leads through its compositor to the window that hosts it */
        rt::ComPtr<IInspectable>
        PartnerWindow()
        {
            rt::ComPtr<ICwCompositionObject> Object;
            rt::ComPtr<ICompositor> Compositor;
            rt::ComPtr<ICwCompositorForSystem> System;
            rt::ComPtr<IInspectable> Window;

            FailFastOnError(m_IslandPartner.As(Object));
            FailFastOnError(Object->get_Compositor(Compositor.Put()));
            FailFastOnError(Compositor.As(System));
            FailFastOnError(System->GetHostingWindow(Window.Put()));
            return Window;
        }

        void
        AdoptPartner(
            _In_ IInspectable *Partner)
        {
            rt::ComPtr<wuc::ICoreWindow> Window;
            rt::ComPtr<ICoreWindowInterop> Interop;

            FailFastOnError(Partner->QueryInterface(__uuidof(wuc::ICoreWindow), Window.PutVoid()));
            FailFastOnError(Window.As(Interop));
            Interop->get_WindowHandle(&m_HostWindow);
            Window->get_Dispatcher(m_PartnerDispatcher.Put());
        }

        HRESULT
        AttachDispatcher()
        {
            if (m_Dispatcher)
                return S_OK;
            HRESULT Status = CwGetThreadDispatcher(m_Dispatcher.Put());
            if (SUCCEEDED(Status) && !m_Dispatcher)
                FailFastOnError(E_UNEXPECTED);
            return Status;
        }

        /* Component sources are visible children of their host; independent ones are message only */
        HRESULT
        CreateSourceWindow()
        {
            HINSTANCE Instance = InputModule();
            WNDCLASSEXW Class = {};

            Class.cbSize = sizeof(Class);
            Class.style = CS_HREDRAW | CS_VREDRAW;
            Class.lpfnWndProc = SourceWindowProc;
            Class.cbWndExtra = sizeof(LONG_PTR);
            Class.hInstance = Instance;
            Class.lpszClassName = ClassName();
            if (!m_Restricted)
            {
                Class.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
                Class.hIconSm = LoadIconW(nullptr, IDI_APPLICATION);
            }
            if (RegisterClassExW(&Class))
            {
                auto SetScope = (PFN_SET_CLASS_SCOPE)InputUserProc("SetClassScope");
                if (SetScope)
                    SetScope(Class.lpszClassName, Instance, 2);
            }

            if (Component)
            {
                if (!m_HostWindow)
                    return E_UNEXPECTED;
                auto InBand = (PFN_CREATE_WINDOW_IN_BAND)InputUserProc("CreateWindowInBand");
                const DWORD Style = WS_CHILD | WS_VISIBLE;
                m_Window = InBand ? InBand(0, ClassName(), L"CoreInput", Style, 0, 0, 0, 0, m_HostWindow, nullptr, Instance, this, 0)
                                  : CreateWindowExW(0, ClassName(), L"CoreInput", Style, 0, 0, 0, 0, m_HostWindow, nullptr,
                                                    Instance, this);
            }
            else
            {
                m_Window = CreateWindowExW(WS_EX_NOACTIVATE, ClassName(), L"CoreInput", WS_POPUP, CW_USEDEFAULT, CW_USEDEFAULT,
                                           CW_USEDEFAULT, CW_USEDEFAULT, HWND_MESSAGE, nullptr, Instance, this);
            }

            if (!m_Window)
                return InputLastError();
            return S_OK;
        }

        void
        CreateDefaultCursor()
        {
            if (m_Restricted)
                return;
            if (SUCCEEDED(CwCreateCursor(wuc::CoreCursorType_Arrow, 0, m_Cursor.Put())))
                ReloadCursor();
        }

        void
        ReloadCursor()
        {
            if (!m_Restricted)
                SetCursor(m_CursorHidden ? nullptr : CwCursorHandle(m_Cursor.Get()));
        }

        /* A component source should go on its own thread; elsewhere that is only reported */
        void
        Cleanup()
        {
            if (Component && m_Dispatcher)
                CheckAccess();

            m_Sink.Cleanup();
            if (m_Detached)
            {
                CloseHandle(m_Detached);
                m_Detached = nullptr;
            }
            if (m_InputSite)
            {
                rt::ComPtr<wf::IClosable> Closable = m_InputSite.TryAs<wf::IClosable>();
                if (Closable)
                    Closable->Close();
                m_InputSite.Reset();
            }
            m_Producer.Reset();

            if (m_Window)
            {
                HWND Window = m_Window;
                m_Window = nullptr;
                SetWindowLongPtrW(Window, 0, 0);
                DestroyWindow(Window);
            }

            AcquireSRWLockExclusive(&InputSourceLock);
            if (m_Counted)
            {
                InputSourceCount[Component] -= 1;
                if (!InputSourceCount[Component])
                    UnregisterClassW(ClassName(), InputModule());
                m_Counted = false;
            }
            ReleaseSRWLockExclusive(&InputSourceLock);
        }

        /* The mouse never sends enter on its own, so its first update or press stands in for it */
        void
        TrackMouseEntry(
            _In_ UINT32 PointerId)
        {
            if (PointerId != MousePointerId || m_MouseEntered)
                return;
            RaisePointer(m_PointerEntered, PointerId);
            m_MouseEntered = true;
            ReloadCursor();
        }

        bool
        PointerSample(
            _In_ UINT32 PointerId,
            _Out_ CW_POINTER_SAMPLE *Sample)
        {
            auto GetInfo = (PFN_INPUT_POINTER_INFO)InputUserProc("GetPointerInfo");
            CW_POINTER_INFO Info = {};

            *Sample = {};
            if (!GetInfo || !GetInfo(PointerId, &Info))
                return false;

            const FLOAT Scale = CwScaleForWindow(m_Window);
            POINT Client = Info.PixelLocation;
            POINT Raw = Info.PixelLocationRaw;
            ScreenToClient(m_Window, &Client);
            ScreenToClient(m_Window, &Raw);

            Sample->PointerId = Info.PointerId;
            Sample->FrameId = Info.FrameId;
            Sample->Device = Info.Device;
            switch (Info.Type)
            {
                case CW_PT_PEN:
                    Sample->DeviceType = wdi::PointerDeviceType_Pen;
                    break;
                case CW_PT_MOUSE:
                    Sample->DeviceType = wdi::PointerDeviceType_Mouse;
                    break;
                default:
                    Sample->DeviceType = wdi::PointerDeviceType_Touch;
                    break;
            }
            Sample->Position = { (FLOAT)Client.x / Scale, (FLOAT)Client.y / Scale };
            Sample->RawPosition = { (FLOAT)Raw.x / Scale, (FLOAT)Raw.y / Scale };
            Sample->Himetric = Info.HimetricLocation;
            Sample->Scale = Scale;
            Sample->Timestamp = CwMicroseconds((LONGLONG)Info.PerformanceCount);
            Sample->InContact = (Info.Flags & POINTER_FLAG_INCONTACT) != 0;
            Sample->InRange = (Info.Flags & POINTER_FLAG_INRANGE) != 0;
            Sample->Primary = (Info.Flags & POINTER_FLAG_PRIMARY) != 0;
            Sample->Canceled = (Info.Flags & POINTER_FLAG_CANCELED) != 0;
            Sample->TouchConfidence = (Info.Flags & POINTER_FLAG_CONFIDENCE) != 0;
            Sample->Left = (Info.Flags & POINTER_FLAG_FIRSTBUTTON) != 0;
            Sample->Right = (Info.Flags & POINTER_FLAG_SECONDBUTTON) != 0;
            Sample->Middle = (Info.Flags & POINTER_FLAG_THIRDBUTTON) != 0;
            Sample->X1 = (Info.Flags & POINTER_FLAG_FOURTHBUTTON) != 0;
            Sample->X2 = (Info.Flags & POINTER_FLAG_FIFTHBUTTON) != 0;
            Sample->UpdateKind = (wui::PointerUpdateKind)Info.ButtonChangeType;
            Sample->Pressure = 0.5f;
            Sample->ContactRect = { Sample->Position.X, Sample->Position.Y, 0.0f, 0.0f };
            Sample->ContactRectRaw = { Sample->RawPosition.X, Sample->RawPosition.Y, 0.0f, 0.0f };

            if (Info.Type == CW_PT_PEN)
                AddPenDetail(PointerId, Sample);
            else if (Info.Type == CW_PT_TOUCH)
                AddTouchDetail(PointerId, Scale, Sample);
            return true;
        }

        static void
        AddPenDetail(
            _In_ UINT32 PointerId,
            _Inout_ CW_POINTER_SAMPLE *Sample)
        {
            auto GetPen = (PFN_INPUT_PEN_INFO)InputUserProc("GetPointerPenInfo");
            CW_INPUT_PEN_INFO Pen = {};

            if (!GetPen || !GetPen(PointerId, &Pen))
                return;
            Sample->Pressure = (FLOAT)Pen.Pressure / 1024.0f;
            Sample->Twist = (FLOAT)Pen.Rotation;
            Sample->XTilt = (FLOAT)Pen.TiltX;
            Sample->YTilt = (FLOAT)Pen.TiltY;
            Sample->Barrel = (Pen.PenFlags & InputPenBarrel) != 0;
            Sample->Inverted = (Pen.PenFlags & InputPenInverted) != 0;
            Sample->Eraser = (Pen.PenFlags & InputPenEraser) != 0;
        }

        void
        AddTouchDetail(
            _In_ UINT32 PointerId,
            _In_ FLOAT Scale,
            _Inout_ CW_POINTER_SAMPLE *Sample)
        {
            auto GetTouch = (PFN_INPUT_TOUCH_INFO)InputUserProc("GetPointerTouchInfo");
            CW_INPUT_TOUCH_INFO Touch = {};

            if (!GetTouch || !GetTouch(PointerId, &Touch))
                return;
            RECT Contact = Touch.Contact;
            MapWindowPoints(nullptr, m_Window, reinterpret_cast<POINT *>(&Contact), 2);
            Sample->ContactRect = { (FLOAT)Contact.left / Scale, (FLOAT)Contact.top / Scale,
                                    (FLOAT)(Contact.right - Contact.left) / Scale, (FLOAT)(Contact.bottom - Contact.top) / Scale };
            Sample->Orientation = (FLOAT)Touch.Orientation;
            if (Touch.Pressure)
                Sample->Pressure = (FLOAT)Touch.Pressure / 1024.0f;
        }

        /* Point and args for a pointer frame; false when user32 no longer knows the pointer */
        bool
        PointerArgs(
            _In_ UINT32 PointerId,
            _In_ INT32 WheelDelta,
            _In_ bool Horizontal,
            _Out_ wuc::IPointerEventArgs **Args)
        {
            rt::ComPtr<wui::IPointerPoint> Point;
            CW_POINTER_SAMPLE Sample;

            *Args = nullptr;
            if (!PointerSample(PointerId, &Sample))
                return false;
            Sample.WheelDelta = WheelDelta;
            Sample.HorizontalWheel = Horizontal;
            CwRememberPointer(Sample);
            if (FAILED(CwCreatePointerPoint(Sample, Point.Put())))
                return false;
            return SUCCEEDED(CwCreatePointerEventArgs(Point.Get(), CwKeyModifiers(), Args));
        }

        bool
        RaisePointer(
            _In_ rt::EventSource<PointerHandler> &Event,
            _In_ UINT32 PointerId,
            _In_ INT32 WheelDelta = 0,
            _In_ bool Horizontal = false)
        {
            rt::ComPtr<wuc::IPointerEventArgs> Args;

            if (Event.Empty() || !PointerArgs(PointerId, WheelDelta, Horizontal, Args.Put()))
                return false;
            Event.Invoke(this->Identity(), Args.Get());
            return CwArgsHandled(Args.Get()) != FALSE;
        }

        void
        RaiseRedirect(
            _In_ rt::EventSource<RedirectHandler> &Event,
            _In_ UINT32 PointerId)
        {
            rt::ComPtr<wuc::IPointerEventArgs> Args;

            if (Event.Empty() || !PointerArgs(PointerId, 0, false, Args.Put()))
                return;
            Event.Invoke(static_cast<wuc::ICorePointerRedirector *>(this), Args.Get());
        }

        bool
        RaiseFocus(
            _In_ rt::EventSource<FocusHandler> &Event)
        {
            rt::ComPtr<wuc::ICoreWindowEventArgs> Args;

            if (Event.Empty() || FAILED(CwCreateCoreWindowEventArgs(Args.Put())))
                return false;
            Event.Invoke(this->Identity(), Args.Get());
            return CwArgsHandled(Args.Get()) != FALSE;
        }

        bool
        RaiseInputEnabled(
            _In_ bool Enabled)
        {
            rt::ComPtr<wuc::IInputEnabledEventArgs> Args;

            if (m_InputEnabled.Empty() || FAILED(CwCreateInputEnabledEventArgs(Enabled, Args.Put())))
                return false;
            m_InputEnabled.Invoke(this->Identity(), Args.Get());
            return CwArgsHandled(Args.Get()) != FALSE;
        }

        /* System keys are not raised; a key counts as handled once its system processing went through */
        bool
        RaiseKey(
            _In_ rt::EventSource<KeyHandler> &Event,
            _In_ WPARAM Key,
            _In_ LPARAM KeyData,
            _In_ bool System,
            _In_ bool Released)
        {
            rt::ComPtr<wuc::IKeyEventArgs> Args;

            if (m_Producer)
                return ProducerHandled();
            if (Event.Empty() || FAILED(CwCreateKeyEventArgs((UINT32)Key, KeyData, System, Args.Put())))
                return false;
            if (!System)
                Event.Invoke(this->Identity(), Args.Get());
            return SUCCEEDED(ProcessKeyEvents(Args.Get(), Released));
        }

        bool
        RaiseCharacter(
            _In_ WPARAM Code,
            _In_ LPARAM KeyData)
        {
            rt::ComPtr<wuc::ICharacterReceivedEventArgs> Args;

            if (m_Producer)
                return ProducerHandled();
            if (m_CharacterReceived.Empty() || FAILED(CwCreateCharacterReceivedEventArgs((UINT32)Code, KeyData, Args.Put())))
                return false;
            m_CharacterReceived.Invoke(this->Identity(), Args.Get());
            return CwArgsHandled(Args.Get()) != FALSE;
        }

        /* With a producer attached it raises the key and character events through the consumer */
        bool
        ProducerHandled()
        {
            boolean Handled = FALSE;
            m_Producer->get_MessageHandled(&Handled);
            return Handled != FALSE;
        }

        /* Asks the handlers how close the touch came and packs their answer for user32 */
        bool
        HitTest(
            _In_opt_ const CW_HIT_TEST_INPUT *Input,
            _Out_ LRESULT *Result)
        {
            rt::ComPtr<wuc::ITouchHitTestingEventArgs> Args;
            wuc::CoreProximityEvaluation Evaluation = {};
            CW_HIT_TEST_EVALUATION Packed = {};

            *Result = 0;
            if (!Input || (m_TouchHitTesting.Empty() && m_OneCoreHitTesting.Empty()))
                return false;

            const FLOAT Scale = CwScaleForWindow(m_Window);
            POINT Client = Input->Point;
            RECT Box = Input->BoundingBox;
            ScreenToClient(m_Window, &Client);
            MapWindowPoints(nullptr, m_Window, reinterpret_cast<POINT *>(&Box), 2);
            const wf::Point Point = { (FLOAT)Client.x / Scale, (FLOAT)Client.y / Scale };
            const wf::Rect Bounds = { (FLOAT)Box.left / Scale, (FLOAT)Box.top / Scale, (FLOAT)(Box.right - Box.left) / Scale,
                                      (FLOAT)(Box.bottom - Box.top) / Scale };
            if (FAILED(CwCreateTouchHitTestingEventArgs(Point, Bounds, Args.Put())))
                return false;

            /* Island transforms are identity here, so OneCore handlers see the same coordinates */
            m_TouchHitTesting.Invoke(this->Identity(), Args.Get());
            m_OneCoreHitTesting.Invoke(this->Identity(), Args.Get());
            Args->get_ProximityEvaluation(&Evaluation);

            Packed.Score = (UINT16)std::min<UINT32>((UINT32)Evaluation.Score, 0xFFF);
            Packed.AdjustedPoint.x = (LONG)(Evaluation.AdjustedPoint.X * Scale);
            Packed.AdjustedPoint.y = (LONG)(Evaluation.AdjustedPoint.Y * Scale);
            ClientToScreen(m_Window, &Packed.AdjustedPoint);

            auto Pack = (PFN_PACK_HIT_TEST)InputUserProc("PackTouchHitTestingProximityEvaluation");
            if (Pack)
                *Result = Pack(Input, &Packed);
            return CwArgsHandled(Args.Get()) != FALSE;
        }

        /* The window takes WM_TOUCHHITTESTING while either hit testing event has a handler */
        HRESULT
        AddHitTesting(
            _In_ rt::EventSource<HitTestHandler> &Event,
            _In_ HitTestHandler *Handler,
            _Out_ EventRegistrationToken *Token)
        {
            HRESULT Status = CheckComponentAccess();
            if (FAILED(Status))
                return Status;

            auto Register = (PFN_REGISTER_HIT_TESTING)InputUserProc("RegisterTouchHitTestingWindow");
            if (m_TouchHitTesting.Empty() && m_OneCoreHitTesting.Empty() && Register && !Register(m_Window, 1))
                return InputLastError();
            return Event.Add(Handler, Token);
        }

        HRESULT
        RemoveHitTesting(
            _In_ rt::EventSource<HitTestHandler> &Event,
            _In_ EventRegistrationToken Token)
        {
            HRESULT Status = CheckComponentAccess();
            if (FAILED(Status))
                return Status;

            Event.Remove(Token);
            auto Register = (PFN_REGISTER_HIT_TESTING)InputUserProc("RegisterTouchHitTestingWindow");
            if (m_Window && m_TouchHitTesting.Empty() && m_OneCoreHitTesting.Empty() && Register && !Register(m_Window, 0))
                return InputLastError();
            return S_OK;
        }

        /*
         * Tracks which keys went down and turns the menu key and Shift+F10 into a context menu request.
         * The gamepad B and Menu buttons ask for back navigation and the context menu when let go unhandled.
         */
        HRESULT
        ProcessKeyEvents(
            _In_ wuc::IKeyEventArgs *Args,
            _In_ bool Released)
        {
            rt::ComPtr<wuc::ICoreWindowEventArgs> WindowArgs;
            ws::VirtualKey Key = ws::VirtualKey_None;
            boolean Handled = FALSE;
            bool Unpaired = false;

            HRESULT Status = Args->get_VirtualKey(&Key);
            if (FAILED(Status))
                return Status;
            Status = Args->QueryInterface(__uuidof(wuc::ICoreWindowEventArgs), WindowArgs.PutVoid());
            if (FAILED(Status))
                return Status;
            Status = WindowArgs->get_Handled(&Handled);
            if (FAILED(Status))
                return Status;

            const UINT Index = (UINT)Key & 0xFF;
            if (Released)
            {
                if (m_KeyPressed[Index])
                    Handled = Handled || m_KeyHandled[Index];
                else
                    Unpaired = true;
                m_KeyPressed[Index] = false;
                m_KeyHandled[Index] = false;
            }
            else
            {
                m_KeyPressed[Index] = true;
                m_KeyHandled[Index] = Handled != FALSE;
            }

            switch (Index)
            {
                case VK_APPS:
                    if (m_Producer && Released)
                        RaiseContextMenu(-1, 0);
                    break;

                case VK_F10:
                {
                    wuc::CoreVirtualKeyStates Shift = wuc::CoreVirtualKeyStates_None;
                    if (!m_Producer)
                        break;
                    Status = CwProducerKeyState(m_Producer.Get(), ws::VirtualKey_Shift, &Shift);
                    if (FAILED(Status))
                        return Status;
                    if (!Released && !Handled && (Shift & wuc::CoreVirtualKeyStates_Down))
                        RaiseContextMenu(-1, 0);
                    break;
                }

                case CW_VK_GAMEPAD_B:
                    if (Released && !Unpaired && !Handled && CwGamepadSystemKeysEnabled())
                        return NavigateBack();
                    break;

                case CW_VK_GAMEPAD_MENU:
                    if (Released && !Handled && CwGamepadSystemKeysEnabled())
                        RaiseContextMenu(-1, 0);
                    break;

                default:
                    break;
            }
            return S_OK;
        }

        /* Back navigation goes to the thread's CoreWindow, from the dispatcher rather than inside key processing */
        HRESULT
        NavigateBack()
        {
            rt::ComPtr<wuc::ICoreDispatcher> Dispatcher = m_PartnerDispatcher ? m_PartnerDispatcher : m_Dispatcher;
            rt::ComPtr<wf::IAsyncAction> Action;

            if (!Dispatcher)
                return S_OK;
            auto Handler = rt::MakeDelegate<wuc::IDispatchedHandler>([]() -> HRESULT {
                rt::ComPtr<wuc::ICoreWindow> Window;
                rt::ComPtr<ICwInternalWindow3> Internal;
                HRESULT Status = CwGetWindowForThread(Window.Put());
                if (SUCCEEDED(Status) && !Window)
                    Status = E_UNEXPECTED;
                if (SUCCEEDED(Status))
                    Status = Window.As(Internal);
                if (FAILED(Status))
                    return Status;
                return Internal->OnNavigateBackRequest();
            });
            if (!Handler)
                return E_OUTOFMEMORY;
            return Dispatcher->RunAsync(wuc::CoreDispatcherPriority_Normal, Handler.Get(), Action.Put());
        }

        bool
        RaiseContextMenu(
            _In_ LPARAM Point,
            _In_ LPARAM Extra)
        {
            if (m_ContextMenu.Empty())
                return false;

            rt::ComPtr<ContextMenuArgs> Args = rt::Make<ContextMenuArgs>(m_Window, Point, Extra);
            if (!Args)
                return false;
            m_ContextMenu.Invoke(this->Identity(), Args.Get());
            return CwArgsHandled(static_cast<ICwContextMenuRequestedEventArgs *>(Args.Get())) != FALSE;
        }

        /* Fills the closest bounds of a request from what a handler answered */
        void
        AskClosestBounds(
            _In_ rt::EventSource<BoundsHandler> &Event,
            _Inout_ CW_CLOSEST_BOUNDS_REQUEST *Request)
        {
            wf::Rect Closest = {};

            rt::ComPtr<ClosestBoundsArgs> Args = rt::Make<ClosestBoundsArgs>(*Request);
            if (!Args)
                return;
            Event.Invoke(static_cast<wuc::ICoreInputSourceBase *>(this), Args.Get());
            Args->get_ClosestInteractiveBounds(&Closest);
            Request->Closest.left = (LONG)Closest.X;
            Request->Closest.top = (LONG)Closest.Y;
            Request->Closest.right = (LONG)(Closest.X + Closest.Width);
            Request->Closest.bottom = (LONG)(Closest.Y + Closest.Height);
        }

        /* Island transforms are identity here, so OneCore handlers get the request as it came */
        bool
        RaiseClosestBounds(
            _In_opt_ CW_CLOSEST_BOUNDS_REQUEST *Request)
        {
            bool Handled = false;

            if (!Request)
                return false;
            if (!m_ClosestBounds.Empty())
            {
                AskClosestBounds(m_ClosestBounds, Request);
                Handled = true;
            }
            if (!m_OneCoreBounds.Empty())
            {
                AskClosestBounds(m_OneCoreBounds, Request);
                Handled = true;
            }
            return Handled;
        }

        bool
        RaiseDirectManipulation(
            _In_ UINT32 PointerId)
        {
            rt::ComPtr<wuc::IPointerEventArgs> Args;

            if (m_DirectManipulation.Empty() || !PointerArgs(PointerId, 0, false, Args.Put()))
                return false;
            m_DirectManipulation.Invoke(static_cast<ICwDirectManipulationInterop *>(this), Args.Get());
            return CwArgsHandled(Args.Get()) != FALSE;
        }

        void
        UpdateArgsTime(
            _In_ IUnknown *Args)
        {
            DWORD Tick;
            if (CwArgsMessageTime(Args, &Tick))
                m_LastInputTime = Tick;
        }

        /* Asks the text input service for a producer; having none is not an error */
        void
        AttachTextInputProducer()
        {
            rt::ComPtr<ICwTextInputProducer> Producer;

            if (SUCCEEDED(CwCreateTextInputProducer(static_cast<ICwTextInputConsumer *>(this), Producer.Put())) && Producer)
                put_TextInputProducer(Producer.Get());
        }

        /* Leaves the contact and drag visuals on and turns the other pointer feedback off */
        static void
        SetVisualizationFeedback(
            _In_ HWND Window)
        {
            auto SetFeedback = (PFN_SET_FEEDBACK)InputUserProc("SetWindowFeedbackSetting");
            if (!SetFeedback)
                return;
            for (UINT32 Kind = InputFeedbackFirst; Kind <= InputFeedbackLast; Kind++)
            {
                const BOOL Enabled = Kind <= InputFeedbackKeptOn;
                SetFeedback(Window, Kind, 0, sizeof(Enabled), &Enabled);
            }
        }

        /* The site of the source window is kept even when its message delivery cannot be made */
        HRESULT
        CreateInputSite()
        {
            rt::ComPtr<IInspectable> Site;

            HRESULT Status = CwGetInputSite(m_Window, nullptr, Site.Put());
            if (FAILED(Status))
                return Status;
            m_InputSite = std::move(Site);
            return CwConnectMessageDelivery(m_InputSite.Get(), m_Window, Component ? CwDeliveryComponent : CwDeliveryIndependent, false);
        }

        HWND m_Window = nullptr;
        HWND m_HostWindow = nullptr;
        ULONG m_PointerKinds = 0;
        ULONG m_Options = 0;
        bool m_Counted = false;
        bool m_Restricted = false;
        bool m_CursorHidden = false;
        bool m_MouseEntered = false;
        bool m_MessageHandled = false;
        DWORD m_LastInputTime = 0;
        HANDLE m_Detached = nullptr;
        bool m_KeyPressed[256] = {};
        bool m_KeyHandled[256] = {};
        InputSinkBinding m_Sink;
        rt::ComPtr<IInspectable> m_InputSite;
        rt::ComPtr<ICwTextInputProducer> m_Producer;
        rt::ComPtr<wuc::ICoreDispatcher> m_Dispatcher;
        rt::ComPtr<wuc::ICoreDispatcher> m_PartnerDispatcher;
        rt::ComPtr<ICwIslandPartner> m_IslandPartner;
        rt::ComPtr<wuc::ICoreCursor> m_Cursor;
        rt::EventSource<InputHandler> m_InputEnabled{ rt::EventWrap::Direct };
        rt::EventSource<FocusHandler> m_GotFocus{ rt::EventWrap::Direct };
        rt::EventSource<FocusHandler> m_LostFocus{ rt::EventWrap::Direct };
        rt::EventSource<KeyHandler> m_KeyDown{ rt::EventWrap::Direct };
        rt::EventSource<KeyHandler> m_KeyUp{ rt::EventWrap::Direct };
        rt::EventSource<CharacterHandler> m_CharacterReceived{ rt::EventWrap::Direct };
        rt::EventSource<PointerHandler> m_PointerCaptureLost{ rt::EventWrap::Direct };
        rt::EventSource<PointerHandler> m_PointerEntered{ rt::EventWrap::Direct };
        rt::EventSource<PointerHandler> m_PointerExited{ rt::EventWrap::Direct };
        rt::EventSource<PointerHandler> m_PointerMoved{ rt::EventWrap::Direct };
        rt::EventSource<PointerHandler> m_PointerPressed{ rt::EventWrap::Direct };
        rt::EventSource<PointerHandler> m_PointerReleased{ rt::EventWrap::Direct };
        rt::EventSource<PointerHandler> m_PointerWheelChanged{ rt::EventWrap::Direct };
        rt::EventSource<HitTestHandler> m_TouchHitTesting{ rt::EventWrap::Direct };
        rt::EventSource<BoundsHandler> m_ClosestBounds{ rt::EventWrap::Direct };
        rt::EventSource<RedirectHandler> m_RoutedAway{ rt::EventWrap::Direct };
        rt::EventSource<RedirectHandler> m_RoutedTo{ rt::EventWrap::Direct };
        rt::EventSource<RedirectHandler> m_RoutedReleased{ rt::EventWrap::Direct };
        rt::EventSource<HitTestHandler> m_OneCoreHitTesting{ rt::EventWrap::Direct };
        rt::EventSource<BoundsHandler> m_OneCoreBounds{ rt::EventWrap::Direct };
        rt::EventSource<ICwContextMenuHandler> m_ContextMenu{ rt::EventWrap::Direct };
        rt::EventSource<ICwDirectManipulationHandler> m_DirectManipulation{ rt::EventWrap::Direct };
    };

    template <bool Component>
    HRESULT
    MakeInputSource(
        _In_ ULONG PointerKinds,
        _In_ ULONG Options,
        _In_opt_ IUnknown *Owner,
        _In_opt_ HWND Window,
        _In_ REFIID Iid,
        _Outptr_ void **Source)
    {
        rt::ComPtr<CoreInputSource<Component>> Created = rt::Make<CoreInputSource<Component>>();
        if (!Created)
            return E_OUTOFMEMORY;

        HRESULT Status = Created->Initialize(PointerKinds, Options, Owner, Window);
        if (FAILED(Status))
            return Status;
        return Created->QueryInterface(Iid, Source);
    }
}

HRESULT
CwCreateCoreInput(
    _In_ ULONG Kind,
    _In_ ULONG PointerKinds,
    _In_opt_ IUnknown *Owner,
    _In_ ULONG Options,
    _In_ REFIID Iid,
    _Outptr_ void **Source,
    _In_opt_ HWND Window) noexcept
{
    *Source = nullptr;
    if (Kind == CwInputComponent)
        return MakeInputSource<true>(InputPointerKindAll, Options, Owner, Window, Iid, Source);
    if (Kind != CwInputIndependent || !PointerKinds || (PointerKinds & ~InputPointerKindMask))
        return E_INVALIDARG;
    return MakeInputSource<false>(PointerKinds, Options, Owner, Window, Iid, Source);
}

/* Gives a visual a composition input sink and points desktop input at it; two NULLs clear it */
HRESULT
CwConfigureDesktopVisual(
    _In_opt_ IInspectable *Visual,
    _In_opt_ const LUID *Adapter) noexcept
{
    HANDLE Sink = nullptr;
    HRESULT Status = S_OK;

    if (!Visual != !Adapter)
        return E_INVALIDARG;

    if (Visual)
    {
        rt::ComPtr<IVisual> Target;
        rt::ComPtr<IVisualPrivate> Internal;

        FailFastOnError(Visual->QueryInterface(__uuidof(IVisual), Target.PutVoid()));
        FailFastOnError(Target.As(Internal));
        FailFastOnError(Internal->GetInputSink(&Sink));
        if (!Sink)
        {
            /* A 232 byte description, all zero but its size */
            DWORD Description[232 / sizeof(DWORD)] = {};
            Description[0] = sizeof(Description);

            HMODULE Composition = LoadLibraryW(L"dcomp.dll");
            auto CreateSink = Composition ? (PFN_CREATE_COMPOSITION_INPUT_SINK)GetProcAddress(Composition, MAKEINTRESOURCEA(1019))
                                          : nullptr;
            if (!CreateSink)
                return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
            const LONG NtStatus = CreateSink(Description, &Sink);
            if (NtStatus < 0)
                RoFailFastWithErrorContext(HRESULT_FROM_NT(NtStatus));
            Status = Internal->SetInputSink(Sink);
        }
    }

    if (SUCCEEDED(Status))
    {
        auto SetSink = (PFN_SET_DESKTOP_VISUAL_INPUT_SINK)InputUserProc("SetDesktopVisualInputSink");
        if (!SetSink || !SetSink(Sink, Adapter))
            Status = E_FAIL;
    }

    if (Sink)
        CloseHandle(Sink);
    return Status;
}

/* ApiSetQueryApiSetPresence takes a counted string */
typedef struct _CW_COUNTED_STRING
{
    USHORT Length;
    USHORT MaximumLength;
    PCWSTR Buffer;
} CW_COUNTED_STRING;

typedef LONG (NTAPI *PFN_APISET_PRESENCE)(const CW_COUNTED_STRING *, BOOLEAN *);
typedef HRESULT (WINAPI *PFN_CREATE_TEXT_PRODUCER)(IUnknown *, ICwTextInputProducer **);
typedef HRESULT (WINAPI *PFN_CREATE_TEXT_PRODUCER_SITE)(BOOLEAN, IUnknown **);

/* Asked once; a missing query export means the extension is not there */
bool
CwActivateHostPresent(VOID) noexcept
{
    static std::atomic<LONG> Cached{ -1 };
    LONG Value = Cached.load();

    if (Value < 0)
    {
        static const WCHAR Name[] = L"ext-ms-win-rtcore-minuser-private-ext-l1-1-0";
        const CW_COUNTED_STRING Namespace = { sizeof(Name) - sizeof(WCHAR), sizeof(Name), Name };
        HMODULE Ntdll = GetModuleHandleW(L"ntdll.dll");
        auto Query = Ntdll ? (PFN_APISET_PRESENCE)GetProcAddress(Ntdll, "ApiSetQueryApiSetPresence") : nullptr;
        BOOLEAN Present = FALSE;

        if (!Query || Query(&Namespace, &Present) < 0)
            Present = FALSE;
        Value = Present ? 1 : 0;
        Cached.store(Value);
    }
    return Value != 0;
}

bool
CwInputServiceEnabled(VOID) noexcept
{
    DWORD Enabled = 0;
    DWORD ForComponents = 0;
    DWORD Size;
    HKEY Key;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Input", 0, KEY_READ, &Key) != ERROR_SUCCESS)
        return false;
    Size = sizeof(Enabled);
    if (RegGetValueW(Key, nullptr, L"InputServiceEnabled", RRF_RT_REG_DWORD, nullptr, &Enabled, &Size) != ERROR_SUCCESS)
        Enabled = 0;
    Size = sizeof(ForComponents);
    if (RegGetValueW(Key, nullptr, L"InputServiceEnabledForCCI", RRF_RT_REG_DWORD, nullptr, &ForComponents, &Size) != ERROR_SUCCESS)
        ForComponents = 0;
    RegCloseKey(Key);
    return Enabled && ForComponents;
}

static FARPROC
CwTextInputExport(
    _In_ ULONG Ordinal)
{
    HMODULE TextInput = LoadLibraryExW(L"windows.ui.core.textinput.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    return TextInput ? GetProcAddress(TextInput, MAKEINTRESOURCEA(Ordinal)) : nullptr;
}

HRESULT
CwCreateTextInputProducer(
    _In_ IUnknown *Consumer,
    _Outptr_result_maybenull_ ICwTextInputProducer **Producer) noexcept
{
    static PFN_CREATE_TEXT_PRODUCER Create;

    *Producer = nullptr;
    if (!Create)
        Create = (PFN_CREATE_TEXT_PRODUCER)CwTextInputExport(1500);
    if (!Create)
        return E_FAIL;
    return Create(Consumer, Producer);
}

HRESULT
CwCreateTextInputProducerSite(
    _In_ BOOLEAN Flag,
    _Outptr_result_maybenull_ IUnknown **Site) noexcept
{
    static PFN_CREATE_TEXT_PRODUCER_SITE Create;

    *Site = nullptr;
    if (!Create)
        Create = (PFN_CREATE_TEXT_PRODUCER_SITE)CwTextInputExport(1501);
    if (!Create)
        return E_FAIL;
    return Create(Flag, Site);
}

bool
CwIsTimedInputMessage(
    _In_ UINT Message) noexcept
{
    switch (Message)
    {
        case WM_INPUT:
        case WM_KEYDOWN:
        case WM_KEYUP:
        case WM_CHAR:
        case WM_SYSKEYDOWN:
        case WM_SYSKEYUP:
        case WM_POINTERUPDATE:
        case WM_POINTERDOWN:
        case WM_POINTERUP:
        case WM_POINTERENTER:
        case WM_POINTERLEAVE:
        case WM_POINTERWHEEL:
        case WM_POINTERHWHEEL:
            return true;
        default:
            return false;
    }
}

bool
CwArgsMessageTime(
    _In_ IUnknown *Args,
    _Out_ DWORD *Tick) noexcept
{
    rt::ComPtr<ICwInputEventTime> Time;

    *Tick = 0;
    if (FAILED(Args->QueryInterface(__uuidof(ICwInputEventTime), Time.PutVoid())))
        return false;
    return SUCCEEDED(Time->GetMessageTime(Tick));
}

/* The tick is turned into wall clock time by how long ago it was */
wf::DateTime
CwInputTimestamp(
    _In_ DWORD Tick) noexcept
{
    FILETIME Now;
    wf::DateTime Result;

    GetSystemTimePreciseAsFileTime(&Now);
    const ULONGLONG Current = ((ULONGLONG)Now.dwHighDateTime << 32) | Now.dwLowDateTime;
    const ULONGLONG Elapsed = (ULONGLONG)(DWORD)(GetTickCount() - Tick) * 10000;
    Result.UniversalTime = (INT64)(Current - Elapsed);
    return Result;
}

/* Key down, key up, character and their system forms map onto the message numbers in that order */
HRESULT
CwAcceleratorMessage(
    _In_ wuc::IAcceleratorKeyEventArgs *Args,
    _In_opt_ HWND Window,
    _Out_ MSG *Message) noexcept
{
    wuc::CoreAcceleratorKeyEventType Type;
    wuc::CorePhysicalKeyStatus Status;
    ws::VirtualKey Key;

    *Message = {};
    HRESULT Result = Args->get_EventType(&Type);
    if (SUCCEEDED(Result))
        Result = Args->get_VirtualKey(&Key);
    if (SUCCEEDED(Result))
        Result = Args->get_KeyStatus(&Status);
    if (FAILED(Result))
        return Result;

    LPARAM KeyData = (LPARAM)(Status.RepeatCount & 0xFFFF) | ((LPARAM)(Status.ScanCode & 0xFF) << 16);
    if (Status.IsExtendedKey)
        KeyData |= (LPARAM)1 << 24;
    if (Status.IsMenuKeyDown)
        KeyData |= (LPARAM)1 << 29;
    if (Status.WasKeyDown)
        KeyData |= (LPARAM)1 << 30;
    if (Status.IsKeyReleased)
        KeyData |= (LPARAM)1 << 31;

    Message->hwnd = Window;
    /* Every event type maps onto the key message range, UnicodeCharacter included */
    Message->message = WM_KEYDOWN + (UINT)Type;
    Message->wParam = (WPARAM)Key;
    Message->lParam = KeyData;
    Message->time = (DWORD)GetMessageTime();
    return S_OK;
}

HRESULT
CwProducerKeyState(
    _In_opt_ ICwTextInputProducer *Producer,
    _In_ ws::VirtualKey Key,
    _Out_ wuc::CoreVirtualKeyStates *Value) noexcept
{
    *Value = wuc::CoreVirtualKeyStates_None;
    if (Producer)
        return Producer->GetKeyState(Key, Value);

    const SHORT State = ::GetKeyState((int)Key);
    UINT32 Result = (State & 1) ? wuc::CoreVirtualKeyStates_Locked : wuc::CoreVirtualKeyStates_None;
    if (State < 0)
        Result |= wuc::CoreVirtualKeyStates_Down;
    *Value = (wuc::CoreVirtualKeyStates)Result;
    return S_OK;
}

HRESULT
CwCreateContextMenuArgs(
    _In_ HWND Window,
    _In_ LPARAM Point,
    _In_ LPARAM Extra,
    _Outptr_ IInspectable **Args) noexcept
{
    *Args = nullptr;
    rt::ComPtr<ContextMenuArgs> Created = rt::Make<ContextMenuArgs>(Window, Point, Extra);
    if (!Created)
        return E_OUTOFMEMORY;
    *Args = static_cast<ICwContextMenuRequestedEventArgs *>(Created.Detach());
    return S_OK;
}

namespace
{
    typedef BOOL (WINAPI *PFN_QUIRK_IS_ENABLED)(ULONG);

    /* Windows.ApplicationModel.Core.ICoreApplication, up to Properties */
    struct __declspec(uuid("0aacf7a4-5e1d-49df-8034-fb6a68bc5ed1")) __declspec(novtable) ICwCoreApplication : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Id(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_Suspending(IUnknown *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_Suspending(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_Resuming(IUnknown *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_Resuming(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Properties(wfc::IPropertySet **Value) = 0;
    };

    /* Quirks of the app compatibility database that change the gamepad buttons */
    const ULONG GamepadQuirkCheckApp = 0x11000F;
    const ULONG GamepadQuirkNever = 0x110010;

    bool
    QuirkEnabled(
        _In_ ULONG Quirk) noexcept
    {
        HMODULE Base = GetModuleHandleW(L"kernelbase.dll");
        auto IsEnabled = Base ? (PFN_QUIRK_IS_ENABLED)GetProcAddress(Base, "QuirkIsEnabled") : nullptr;
        return IsEnabled && IsEnabled(Quirk);
    }

    /* An app that reads the gamepad itself marks that in CoreApplication.Properties */
    bool
    AppReadsGamepad() noexcept
    {
        rt::ComPtr<ICwCoreApplication> Application;
        rt::ComPtr<wfc::IPropertySet> Properties;
        rt::ComPtr<wfc::IMap<HSTRING, IInspectable *>> Map;
        boolean Found = FALSE;

        if (FAILED(RoGetActivationFactory(rt::StringReference(L"Windows.ApplicationModel.Core.CoreApplication").Get(),
                                          __uuidof(ICwCoreApplication), Application.PutVoid())))
        {
            return false;
        }
        if (FAILED(Application->get_Properties(Properties.Put())) || !Properties || FAILED(Properties.As(Map)))
            return false;
        if (FAILED(Map->HasKey(rt::StringReference(L"AppUsingGamepadApi").Get(), &Found)))
            return false;
        return Found != FALSE;
    }
}

bool
CwGamepadSystemKeysEnabled(VOID) noexcept
{
    if (QuirkEnabled(GamepadQuirkNever))
        return false;
    if (!QuirkEnabled(GamepadQuirkCheckApp))
        return true;
    return !AppReadsGamepad();
}

HRESULT
CwGetInputSite(
    _In_opt_ HWND Window,
    _In_opt_ IInspectable *Visual,
    _COM_Outptr_ IInspectable **Site) noexcept
{
    rt::ComPtr<ICwInputSiteStatics> Statics;

    *Site = nullptr;
    HRESULT Status = RoGetActivationFactory(rt::StringReference(L"Windows.UI.Internal.Input.InputSite").Get(),
                                            __uuidof(ICwInputSiteStatics), Statics.PutVoid());
    if (FAILED(Status))
        return Status;
    if (Visual)
        return Statics->GetForVisual(Visual, Site);

    /* The handle goes as its sign extended 32 bit value */
    return Statics->GetForHwnd((UINT64)(INT64)HandleToLong(Window), Site);
}

HRESULT
CwConnectMessageDelivery(
    _In_ IInspectable *Site,
    _In_ HWND Window,
    _In_ CW_MESSAGE_DELIVERY_TYPE Type,
    _In_ bool Reuse) noexcept
{
    rt::ComPtr<ICwMessageDeliveryStatics> Statics;
    rt::ComPtr<IInspectable> Delivery;

    HRESULT Status = RoGetActivationFactory(rt::StringReference(L"Windows.UI.Internal.Input.WindowsMessageDelivery").Get(),
                                            __uuidof(ICwMessageDeliveryStatics), Statics.PutVoid());
    if (FAILED(Status))
        return Status;
    if (Reuse)
    {
        Status = Statics->TryGetForInputSite(Site, Delivery.Put());
        if (FAILED(Status) || Delivery)
            return Status;
    }

    /* The site holds on to its delivery */
    return Statics->CreateForInputSite(Site, HandleToULong(Window), (INT32)Type, Delivery.Put());
}
