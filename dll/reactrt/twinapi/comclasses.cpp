/*
 * PROJECT:     ReactOS Shell Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Classic COM classes of twinapi.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "twinapi.hpp"

/* shobjidl_core.h and windows.ui.input.h: same IIDs, method order and parameters */
namespace dm
{
    enum ApplicationViewState : INT32
    {
        ViewFullScreenLandscape = 0,
        ViewFilled = 1,
        ViewSnapped = 2,
        ViewFullScreenPortrait = 3
    };

    enum ApplicationViewMinWidth : INT32
    {
        MinWidthDefault = 0,
        MinWidth320 = 1,
        MinWidth500 = 2
    };

    struct __declspec(uuid("2a3dee9a-e31d-46d6-8508-bcc597db3557")) __declspec(novtable) IApplicationDesignModeSettings : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE SetNativeDisplaySize(SIZE NativeDisplaySizePixels) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetScaleFactor(DEVICE_SCALE_FACTOR ScaleFactor) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetApplicationViewState(INT32 ViewState) = 0;
        virtual HRESULT STDMETHODCALLTYPE ComputeApplicationSize(SIZE *ApplicationSizePixels) = 0;
        virtual HRESULT STDMETHODCALLTYPE IsApplicationViewStateSupported(INT32 ViewState, SIZE NativeDisplaySizePixels,
                                                                          DEVICE_SCALE_FACTOR ScaleFactor, BOOL *Supported) = 0;
        virtual HRESULT STDMETHODCALLTYPE TriggerEdgeGesture(INT32 EdgeGestureKind) = 0;
    };

    struct __declspec(uuid("490514e1-675a-4d6e-a58d-e54901b4ca2f")) __declspec(novtable) IApplicationDesignModeSettings2 : IApplicationDesignModeSettings
    {
        virtual HRESULT STDMETHODCALLTYPE SetNativeDisplayOrientation(INT32 NativeDisplayOrientation) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetApplicationViewOrientation(INT32 ViewOrientation) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetAdjacentDisplayEdges(INT32 AdjacentDisplayEdges) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetIsOnLockScreen(BOOL IsOnLockScreen) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetApplicationViewMinWidth(INT32 ViewMinWidth) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetApplicationSizeBounds(SIZE *MinApplicationSizePixels, SIZE *MaxApplicationSizePixels) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetApplicationViewOrientation(SIZE ApplicationSizePixels, INT32 *ViewOrientation) = 0;
    };

    struct __declspec(uuid("bc6a8519-18ee-4043-9839-4fc584d60a14")) __declspec(novtable) IEdgeGestureStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetForCurrentView(IInspectable **Current) = 0;
    };

    /* Private to the EdgeGesture class: raises its events as if the user made the gesture */
    struct __declspec(uuid("faac0612-d697-44ca-a78e-2704f0ce6e9d")) __declspec(novtable) IEdgeGestureSimulation : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE RaiseStarting(INT32 Kind, BOOL Simulated) = 0;
        virtual HRESULT STDMETHODCALLTYPE RaiseCompleted(INT32 Kind, BOOL Simulated) = 0;
    };
}

namespace vd
{
    struct __declspec(uuid("a5cd92ff-29be-454c-8d04-d82879fb3f1b")) __declspec(novtable) IVirtualDesktopManager : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE IsWindowOnCurrentVirtualDesktop(HWND TopLevelWindow, BOOL *OnCurrentDesktop) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetWindowDesktopId(HWND TopLevelWindow, GUID *DesktopId) = 0;
        virtual HRESULT STDMETHODCALLTYPE MoveWindowToDesktop(HWND TopLevelWindow, REFGUID DesktopId) = 0;
    };
}

/* Private interfaces of the interaction mode class; the names are ours */
namespace im
{
    /* Told when the preferred interaction mode may have changed */
    struct __declspec(novtable) IPreferredInteractionModeWatcher : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE PreferredInteractionModeChanged() = 0;
    };

    struct __declspec(uuid("a72e670f-c91f-4ee7-aeec-f5f0d2ca4671")) __declspec(novtable) IUserInteractionModeHelper : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE GetUserInteractionMode(UINT32 *Mode) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetPreferredInteractionMode(UINT32 *Mode) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetPreferredInteractionModeWatcher(IPreferredInteractionModeWatcher *Watcher) = 0;
    };
}

namespace
{
    /* {aa509086-5ca9-4c25-8f95-589d3c07b48a} */
    const CLSID VirtualDesktopManagerClass = { 0xaa509086, 0x5ca9, 0x4c25, { 0x8f, 0x95, 0x58, 0x9d, 0x3c, 0x07, 0xb4, 0x8a } };

    /* {2e1271d5-2ff2-4ea4-9647-c67a82a2d85c} */
    const CLSID UserInteractionModeClass = { 0x2e1271d5, 0x2ff2, 0x4ea4, { 0x96, 0x47, 0xc6, 0x7a, 0x82, 0xa2, 0xd8, 0x5c } };

    /* The desktop id reported while virtual desktops are off */
    const GUID DefaultDesktopId = { 0x45db96ff, 0x059a, 0x4658, { 0x87, 0x46, 0xcd, 0x7c, 0x7f, 0x64, 0x12, 0x10 } };

    /* Tablet posture state; one byte, nonzero for tablet posture */
    const WNF_STATE_NAME TabletPostureState = { { 0xa3bc1035, 0x0f850339 } };

    /* Base for the classic COM classes; FreeThreaded in Derived adds the free-threaded marshaler */
    template <class Derived, class... Interfaces>
    class ComObject : public Interfaces...
    {
        template <class First, class...>
        struct FirstOf
        {
            using Type = First;
        };
        using Primary = typename FirstOf<Interfaces...>::Type;

    public:
        ComObject() noexcept
        {
            rt::ObjectCount.fetch_add(1);
        }

        virtual ~ComObject()
        {
            if (IUnknown *Marshaler = m_Marshaler.load())
                Marshaler->Release();
            rt::ObjectCount.fetch_sub(1);
        }

        ComObject(const ComObject &) = delete;
        ComObject &operator=(const ComObject &) = delete;

        STDMETHODIMP
        QueryInterface(
            _In_ REFIID Iid,
            _Outptr_ void **Object) override
        {
            if (!Object)
                return E_POINTER;
            *Object = nullptr;

            if (IsEqualIID(Iid, IID_IUnknown))
            {
                *Object = static_cast<Primary *>(this);
            }
            else if (!((IsEqualIID(Iid, __uuidof(Interfaces)) ? (*Object = static_cast<Interfaces *>(this), true) : false) || ...))
            {
                if constexpr (Derived::FreeThreaded)
                {
                    if (IsEqualIID(Iid, IID_IMarshal))
                        return QueryMarshaler(Iid, Object);
                }
                if constexpr (requires(Derived &Self) { Self.QueryExtra(Iid, Object); })
                    return static_cast<Derived *>(this)->QueryExtra(Iid, Object);
                else
                    return E_NOINTERFACE;
            }
            AddRef();
            return S_OK;
        }

        STDMETHODIMP_(ULONG) AddRef() override { return ++m_References; }

        STDMETHODIMP_(ULONG)
        Release() override
        {
            const ULONG Remaining = --m_References;
            if (Remaining == 0)
                delete static_cast<Derived *>(this);
            return Remaining;
        }

    private:
        HRESULT
        QueryMarshaler(
            _In_ REFIID Iid,
            _Outptr_ void **Object) noexcept
        {
            IUnknown *Marshaler = m_Marshaler.load();

            if (!Marshaler)
            {
                IUnknown *Created = nullptr;
                const HRESULT Status = CoCreateFreeThreadedMarshaler(static_cast<Primary *>(this), &Created);
                if (FAILED(Status))
                    return Status;
                if (m_Marshaler.compare_exchange_strong(Marshaler, Created))
                    Marshaler = Created;
                else
                    Created->Release();
            }
            return Marshaler->QueryInterface(Iid, Object);
        }

        std::atomic<ULONG> m_References{ 1 };
        std::atomic<IUnknown *> m_Marshaler{ nullptr };
    };

    template <class T>
    HRESULT
    CreateObject(
        _In_ REFIID Iid,
        _Outptr_ void **Object) noexcept
    {
        T *Created = new (std::nothrow) T();
        if (!Created)
            return E_OUTOFMEMORY;
        const HRESULT Status = Created->QueryInterface(Iid, Object);
        Created->Release();
        return Status;
    }

    using CreatorFn = HRESULT (*)(REFIID, void **) noexcept;

    /* One factory for every class: no aggregation, and the error is originated like Windows does */
    class SimpleClassFactory final : public IClassFactory
    {
    public:
        explicit SimpleClassFactory(
            _In_ CreatorFn Create) noexcept : m_Create(Create)
        {
            rt::ObjectCount.fetch_add(1);
        }

        ~SimpleClassFactory()
        {
            rt::ObjectCount.fetch_sub(1);
        }

        STDMETHODIMP
        QueryInterface(
            _In_ REFIID Iid,
            _Outptr_ void **Object) override
        {
            if (!Object)
                return E_POINTER;
            if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, IID_IClassFactory))
            {
                *Object = static_cast<IClassFactory *>(this);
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
        CreateInstance(
            _In_opt_ IUnknown *Outer,
            _In_ REFIID Iid,
            _Outptr_ void **Object) override
        {
            if (!Object)
                return E_POINTER;
            *Object = nullptr;
            if (Outer)
            {
                RoOriginateError(CLASS_E_NOAGGREGATION, nullptr);
                return CLASS_E_NOAGGREGATION;
            }
            return m_Create(Iid, Object);
        }

        STDMETHODIMP
        LockServer(
            _In_ BOOL Lock) override
        {
            if (Lock)
                rt::ObjectCount.fetch_add(1);
            else
                rt::ObjectCount.fetch_sub(1);
            return S_OK;
        }

    private:
        std::atomic<ULONG> m_References{ 1 };
        CreatorFn m_Create;
    };

    /*
     * Design mode settings. Windows keeps them for the whole process; each designer thread registers
     * the window it designs on.
     */
    struct DesignThread
    {
        DWORD ThreadId;
        HWND Window;
    };

    struct DesignSettings
    {
        SIZE NativeSize;
        bool HaveNativeSize;
        INT32 NativeOrientation;
        bool HaveNativeOrientation;
        bool HaveScale;
        INT32 ViewState;
        bool HaveViewState;
        INT32 ViewOrientation;
        bool HaveViewOrientation;
        INT32 AdjacentEdges;
        bool HaveAdjacentEdges;
        bool OnLockScreen;
        bool HaveLockScreen;
        INT32 MinWidth;
        bool HaveMinWidth;
    };

    SRWLOCK DesignThreadLock = SRWLOCK_INIT;
    std::vector<DesignThread> DesignThreads;
    SRWLOCK DesignSettingsLock = SRWLOCK_INIT;
    DesignSettings Design = {};

    /* Layout constants, in pixels at 100% scale */
    constexpr INT32 SplitMinimumWidth = 1360;
    constexpr INT32 SnappedWidth = 320;
    constexpr INT32 WideMinimumWidth = 500;
    constexpr INT32 LockScreenBand = 88;
    constexpr INT32 GutterPercent = 20;

    /* What Windows answers for a view state the display cannot show */
    constexpr HRESULT ViewStateNotAvailable = static_cast<HRESULT>(0x80073D9F);

    /* Displays whose gutter is narrower than the usual one */
    struct GutterOverride
    {
        INT32 Width;
        bool MatchHeight;
        INT32 Height;
        INT32 Scale;
        INT32 Percent;
    };

    constexpr GutterOverride GutterOverrides[] = {
        { 1360, false, 0, 100, 16 },
    };

    INT32
    Scaled(
        _In_ INT32 Pixels,
        _In_ INT32 Scale) noexcept
    {
        return static_cast<INT32>(static_cast<float>(Pixels * Scale) / 100.0f);
    }

    VOID
    OrientSize(
        _Inout_ SIZE *Size,
        _In_ INT32 Orientation) noexcept
    {
        const bool Tall = Size->cx < Size->cy;
        const bool Wide = Size->cx > Size->cy;

        if ((Orientation == 0 && Tall) || (Orientation == 1 && Wide))
        {
            const LONG Width = Size->cx;
            Size->cx = Size->cy;
            Size->cy = Width;
        }
    }

    INT32
    GutterWidth(
        _In_ SIZE Display,
        _In_ INT32 Scale) noexcept
    {
        for (const GutterOverride &Entry : GutterOverrides)
        {
            if (Display.cx != Entry.Width || Scale != Entry.Scale)
                continue;
            if (Entry.MatchHeight && Display.cy != Entry.Height)
                continue;
            return Scaled(Entry.Percent, Scale);
        }
        return Scaled(GutterPercent, Scale);
    }

    UINT
    MaxSideBySide(
        _In_ SIZE Display,
        _In_ INT32 Scale) noexcept
    {
        if (Display.cx < Display.cy)
            return 1;

        const INT32 Slot = 2 * static_cast<INT32>(static_cast<float>(Scale) / 100.0f) + Scaled(WideMinimumWidth, Scale);
        const UINT Count = static_cast<UINT>((Display.cx - Slot) / (Slot + GutterWidth(Display, Scale)) + 1);
        return (Count < 2) ? Count : 2;
    }

    HRESULT
    ViewRect(
        _In_ const RECT *Display,
        _In_ INT32 Scale,
        _In_ INT32 State,
        _Out_ RECT *View) noexcept
    {
        const SIZE Size = { Display->right - Display->left, Display->bottom - Display->top };

        switch (State)
        {
            case dm::ViewFullScreenLandscape:
            case dm::ViewFullScreenPortrait:
                *View = *Display;
                return S_OK;

            case dm::ViewFilled:
            case dm::ViewSnapped:
                if (Size.cx < Size.cy || Size.cx < Scaled(SplitMinimumWidth, Scale))
                    return ViewStateNotAvailable;
                *View = *Display;
                if (State == dm::ViewSnapped)
                    View->right = Display->left + Scaled(SnappedWidth, Scale);
                else
                    View->right = Display->right - Scaled(SnappedWidth, Scale) - GutterWidth(Size, Scale);
                return S_OK;

            default:
                return ViewStateNotAvailable;
        }
    }

    /* Call with the settings lock held */
    HRESULT
    SizeBounds(
        _Out_ SIZE *Minimum,
        _Out_ SIZE *Maximum) noexcept
    {
        *Minimum = {};
        *Maximum = {};
        if (!Design.HaveNativeSize || !Design.HaveNativeOrientation || !Design.HaveScale)
            return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);

        SIZE Display = Design.NativeSize;
        OrientSize(&Display, Design.NativeOrientation);
        const INT32 Scale = GetScaleFactorForDevice(DEVICE_PRIMARY);

        *Minimum = Display;
        if (Design.HaveLockScreen && Design.OnLockScreen)
        {
            Minimum->cy -= Scaled(LockScreenBand, Scale);
            *Maximum = *Minimum;
            return S_OK;
        }

        *Maximum = Display;
        if (MaxSideBySide(Display, Scale) > 1)
        {
            const INT32 MinWidth = Design.HaveMinWidth ? Design.MinWidth : dm::MinWidthDefault;
            Minimum->cx = Scaled((MinWidth == dm::MinWidth320) ? SnappedWidth : WideMinimumWidth, Scale);
        }
        return S_OK;
    }

    /* Call with the thread lock held */
    DesignThread *
    FindDesignThread() noexcept
    {
        const DWORD ThreadId = GetCurrentThreadId();

        for (DesignThread &Entry : DesignThreads)
        {
            if (Entry.ThreadId == ThreadId)
                return &Entry;
        }
        return nullptr;
    }

    /* Design mode must be on and the calling thread initialized */
    HRESULT
    CheckDesignCaller(
        _Out_opt_ HWND *Window) noexcept
    {
        if (Window)
            *Window = nullptr;

        HRESULT Status = TwVerifyDesignMode();
        if (FAILED(Status))
            return Status;

        AcquireSRWLockShared(&DesignThreadLock);
        const DesignThread *Entry = FindDesignThread();
        if (!Entry)
            Status = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        else if (Window)
            *Window = Entry->Window;
        ReleaseSRWLockShared(&DesignThreadLock);
        return Status;
    }

    class DesignModeSettings final
        : public ComObject<DesignModeSettings, IInitializeWithWindow, dm::IApplicationDesignModeSettings2, IDesignModeSettingsInternal>
    {
    public:
        static constexpr bool FreeThreaded = false;

        HRESULT
        QueryExtra(
            _In_ REFIID Iid,
            _Outptr_ void **Object) noexcept
        {
            if (!IsEqualIID(Iid, __uuidof(dm::IApplicationDesignModeSettings)))
                return E_NOINTERFACE;
            *Object = static_cast<dm::IApplicationDesignModeSettings2 *>(this);
            AddRef();
            return S_OK;
        }

        /* IInitializeWithWindow */
        STDMETHODIMP
        Initialize(
            _In_ HWND Window) override
        {
            if (!Window)
                return E_INVALIDARG;

            HRESULT Status = TwVerifyDesignMode();
            if (FAILED(Status))
                return Status;

            AcquireSRWLockExclusive(&DesignThreadLock);
            const DWORD ThreadId = GetCurrentThreadId();
            if (FindDesignThread())
                Status = E_ILLEGAL_METHOD_CALL;
            else if (GetWindowThreadProcessId(Window, nullptr) != ThreadId)
                Status = E_INVALIDARG;
            else
            {
                try
                {
                    DesignThreads.push_back({ ThreadId, Window });
                }
                catch (...)
                {
                    Status = E_OUTOFMEMORY;
                }
            }
            ReleaseSRWLockExclusive(&DesignThreadLock);
            return Status;
        }

        /* IApplicationDesignModeSettings */
        STDMETHODIMP
        SetNativeDisplaySize(
            _In_ SIZE NativeDisplaySizePixels) override
        {
            const HRESULT Status = CheckDesignCaller(nullptr);
            if (FAILED(Status))
                return Status;

            OrientSize(&NativeDisplaySizePixels, 0);
            AcquireSRWLockExclusive(&DesignSettingsLock);
            Design.NativeSize = NativeDisplaySizePixels;
            Design.HaveNativeSize = true;
            ReleaseSRWLockExclusive(&DesignSettingsLock);
            return S_OK;
        }

        STDMETHODIMP
        SetScaleFactor(
            _In_ DEVICE_SCALE_FACTOR ScaleFactor) override
        {
            using SetScaleFn = HRESULT(WINAPI *)(DISPLAY_DEVICE_TYPE, DEVICE_SCALE_FACTOR);

            HRESULT Status = CheckDesignCaller(nullptr);
            if (FAILED(Status))
                return Status;

            /* shcore exports SetDesignModeScaleFactor by ordinal only */
            HMODULE Shcore = GetModuleHandleW(L"shcore.dll");
            const auto SetScale = Shcore ? reinterpret_cast<SetScaleFn>(GetProcAddress(Shcore, MAKEINTRESOURCEA(228))) : nullptr;
            Status = SetScale ? SetScale(DEVICE_PRIMARY, ScaleFactor) : HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
            if (FAILED(Status))
                return Status;

            AcquireSRWLockExclusive(&DesignSettingsLock);
            Design.HaveScale = true;
            ReleaseSRWLockExclusive(&DesignSettingsLock);
            return S_OK;
        }

        STDMETHODIMP
        SetApplicationViewState(
            _In_ INT32 ViewState) override
        {
            const HRESULT Status = CheckDesignCaller(nullptr);
            if (FAILED(Status))
                return Status;

            AcquireSRWLockExclusive(&DesignSettingsLock);
            Design.ViewState = ViewState;
            Design.HaveViewState = true;
            ReleaseSRWLockExclusive(&DesignSettingsLock);
            return S_OK;
        }

        STDMETHODIMP
        ComputeApplicationSize(
            _Out_ SIZE *ApplicationSizePixels) override
        {
            *ApplicationSizePixels = {};
            HRESULT Status = CheckDesignCaller(nullptr);
            if (FAILED(Status))
                return Status;

            AcquireSRWLockShared(&DesignSettingsLock);
            Status = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            if (Design.HaveViewState && Design.HaveNativeSize && Design.HaveScale)
            {
                const SIZE Native = Design.NativeSize;
                const INT32 State = Design.ViewState;
                const INT32 Scale = GetScaleFactorForDevice(DEVICE_PRIMARY);
                BOOL Supported = FALSE;

                IsApplicationViewStateSupported(State, Native, static_cast<DEVICE_SCALE_FACTOR>(Scale), &Supported);
                if (!Supported)
                {
                    Status = E_MONITOR_RESOLUTION_TOO_LOW;
                }
                else
                {
                    const bool Portrait = (State == dm::ViewFullScreenPortrait);
                    const RECT Display = { 0, 0, Portrait ? Native.cy : Native.cx, Portrait ? Native.cx : Native.cy };
                    RECT View = {};

                    Status = ViewRect(&Display, Scale, State, &View);
                    if (SUCCEEDED(Status))
                    {
                        ApplicationSizePixels->cx = View.right - View.left;
                        ApplicationSizePixels->cy = View.bottom - View.top;
                    }
                }
            }
            ReleaseSRWLockShared(&DesignSettingsLock);
            return Status;
        }

        STDMETHODIMP
        IsApplicationViewStateSupported(
            _In_ INT32 ViewState,
            _In_ SIZE NativeDisplaySizePixels,
            _In_ DEVICE_SCALE_FACTOR ScaleFactor,
            _Out_ BOOL *Supported) override
        {
            *Supported = FALSE;
            const HRESULT Status = CheckDesignCaller(nullptr);
            if (FAILED(Status))
                return Status;

            OrientSize(&NativeDisplaySizePixels, (ViewState == dm::ViewFullScreenPortrait) ? 1 : 0);
            switch (ViewState)
            {
                case dm::ViewFullScreenLandscape:
                case dm::ViewFullScreenPortrait:
                    *Supported = TRUE;
                    break;

                case dm::ViewFilled:
                case dm::ViewSnapped:
                    *Supported = NativeDisplaySizePixels.cx >= NativeDisplaySizePixels.cy &&
                                 NativeDisplaySizePixels.cx >= Scaled(SplitMinimumWidth, ScaleFactor);
                    break;

                default:
                    break;
            }
            return S_OK;
        }

        STDMETHODIMP
        TriggerEdgeGesture(
            _In_ INT32 EdgeGestureKind) override
        {
            rt::ComPtr<dm::IEdgeGestureStatics> Statics;
            rt::ComPtr<IInspectable> Gesture;
            rt::ComPtr<dm::IEdgeGestureSimulation> Simulation;

            const HRESULT Status = CheckDesignCaller(nullptr);
            if (FAILED(Status))
                return Status;

            /* Failures past the checks are not reported */
            if (FAILED(RoGetActivationFactory(rt::StringReference(L"Windows.UI.Input.EdgeGesture").Get(),
                                              __uuidof(dm::IEdgeGestureStatics), Statics.PutVoid())))
                return Status;
            if (FAILED(Statics->GetForCurrentView(Gesture.Put())))
                return Status;
            if (FAILED(Gesture->QueryInterface(__uuidof(dm::IEdgeGestureSimulation), Simulation.PutVoid())))
                return Status;

            if (EdgeGestureKind == 0)
                Simulation->RaiseStarting(0, TRUE);
            Simulation->RaiseCompleted(EdgeGestureKind, TRUE);
            return Status;
        }

        /* IApplicationDesignModeSettings2 */
        STDMETHODIMP
        SetNativeDisplayOrientation(
            _In_ INT32 NativeDisplayOrientation) override
        {
            return Store(&Design.NativeOrientation, &Design.HaveNativeOrientation, NativeDisplayOrientation);
        }

        STDMETHODIMP
        SetApplicationViewOrientation(
            _In_ INT32 ViewOrientation) override
        {
            return Store(&Design.ViewOrientation, &Design.HaveViewOrientation, ViewOrientation);
        }

        STDMETHODIMP
        SetAdjacentDisplayEdges(
            _In_ INT32 AdjacentDisplayEdges) override
        {
            return Store(&Design.AdjacentEdges, &Design.HaveAdjacentEdges, AdjacentDisplayEdges);
        }

        STDMETHODIMP
        SetIsOnLockScreen(
            _In_ BOOL IsOnLockScreen) override
        {
            const HRESULT Status = CheckDesignCaller(nullptr);
            if (FAILED(Status))
                return Status;

            AcquireSRWLockExclusive(&DesignSettingsLock);
            Design.OnLockScreen = (IsOnLockScreen != FALSE);
            Design.HaveLockScreen = true;
            ReleaseSRWLockExclusive(&DesignSettingsLock);
            return S_OK;
        }

        STDMETHODIMP
        SetApplicationViewMinWidth(
            _In_ INT32 ViewMinWidth) override
        {
            return Store(&Design.MinWidth, &Design.HaveMinWidth, ViewMinWidth);
        }

        STDMETHODIMP
        GetApplicationSizeBounds(
            _Out_ SIZE *MinApplicationSizePixels,
            _Out_ SIZE *MaxApplicationSizePixels) override
        {
            *MinApplicationSizePixels = {};
            *MaxApplicationSizePixels = {};
            HRESULT Status = CheckDesignCaller(nullptr);
            if (FAILED(Status))
                return Status;

            AcquireSRWLockShared(&DesignSettingsLock);
            Status = SizeBounds(MinApplicationSizePixels, MaxApplicationSizePixels);
            ReleaseSRWLockShared(&DesignSettingsLock);
            return Status;
        }

        STDMETHODIMP
        GetApplicationViewOrientation(
            _In_ SIZE ApplicationSizePixels,
            _Out_ INT32 *ViewOrientation) override
        {
            SIZE Minimum;
            SIZE Maximum;

            *ViewOrientation = 0;
            HRESULT Status = CheckDesignCaller(nullptr);
            if (FAILED(Status))
                return Status;

            AcquireSRWLockShared(&DesignSettingsLock);
            Status = SizeBounds(&Minimum, &Maximum);
            if (SUCCEEDED(Status))
            {
                const bool Inside = ApplicationSizePixels.cx >= Minimum.cx && ApplicationSizePixels.cx <= Maximum.cx &&
                                    ApplicationSizePixels.cy >= Minimum.cy && ApplicationSizePixels.cy <= Maximum.cy;
                if (Inside)
                    *ViewOrientation = (ApplicationSizePixels.cx < ApplicationSizePixels.cy) ? 1 : 0;
                else
                    Status = E_INVALIDARG;
            }
            ReleaseSRWLockShared(&DesignSettingsLock);
            return Status;
        }

        /* IDesignModeSettingsInternal */
        STDMETHODIMP
        GetProxyWindow(
            _Out_ HWND *Window) override
        {
            HRESULT Status = CheckDesignCaller(Window);
            if (SUCCEEDED(Status) && !*Window)
                Status = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            return Status;
        }

        STDMETHODIMP
        GetApplicationViewState(
            _Out_ INT32 *State) override
        {
            return Load(Design.ViewState, Design.HaveViewState, State);
        }

        STDMETHODIMP
        GetApplicationViewOrientation(
            _Out_ INT32 *Orientation) override
        {
            return Load(Design.ViewOrientation, Design.HaveViewOrientation, Orientation);
        }

        STDMETHODIMP
        GetAdjacentDisplayEdges(
            _Out_ INT32 *Edges) override
        {
            return Load(Design.AdjacentEdges, Design.HaveAdjacentEdges, Edges);
        }

        STDMETHODIMP
        GetIsOnLockScreen(
            _Out_ BOOL *OnLockScreen) override
        {
            *OnLockScreen = FALSE;
            HRESULT Status = CheckDesignCaller(nullptr);
            if (FAILED(Status))
                return Status;

            AcquireSRWLockShared(&DesignSettingsLock);
            if (Design.HaveLockScreen)
                *OnLockScreen = Design.OnLockScreen;
            else
                Status = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            ReleaseSRWLockShared(&DesignSettingsLock);
            return Status;
        }

    private:
        static HRESULT
        Store(
            _Out_ INT32 *Field,
            _Out_ bool *Present,
            _In_ INT32 Value) noexcept
        {
            const HRESULT Status = CheckDesignCaller(nullptr);
            if (FAILED(Status))
                return Status;

            AcquireSRWLockExclusive(&DesignSettingsLock);
            *Field = Value;
            *Present = true;
            ReleaseSRWLockExclusive(&DesignSettingsLock);
            return S_OK;
        }

        static HRESULT
        Load(
            _In_ const INT32 &Field,
            _In_ const bool &Present,
            _Out_ INT32 *Value) noexcept
        {
            *Value = 0;
            HRESULT Status = CheckDesignCaller(nullptr);
            if (FAILED(Status))
                return Status;

            AcquireSRWLockShared(&DesignSettingsLock);
            if (Present)
                *Value = Field;
            else
                Status = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            ReleaseSRWLockShared(&DesignSettingsLock);
            return Status;
        }
    };

    /*
     * Virtual desktops belong to the shell; the class forwards to the manager the shell broker hands
     * out. Without a shell broker there are no virtual desktops and the answers are fixed.
     */
    bool
    VirtualDesktopsEnabled() noexcept
    {
        static std::atomic<int> Enabled{ -1 };
        int Value = Enabled.load();

        if (Value < 0)
        {
            UNICODE_STRING Name;
            OBJECT_ATTRIBUTES Attributes;
            HANDLE Key;

            RtlInitUnicodeString(&Name, L"\\Registry\\Machine\\Software\\Classes\\CLSID\\{228826AF-02E1-4226-A9E0-99A855E455A6}");
            InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, nullptr, nullptr);
            Value = NT_SUCCESS(NtOpenKey(&Key, KEY_QUERY_VALUE, &Attributes));
            if (Value)
                NtClose(Key);
            Enabled.store(Value);
        }
        return Value != 0;
    }

    /* Failures that mean the shell went away and a new manager may work */
    bool
    ServerWentAway(
        _In_ HRESULT Status) noexcept
    {
        return Status == HRESULT_FROM_WIN32(RPC_S_UNKNOWN_IF) || Status == HRESULT_FROM_WIN32(RPC_S_SERVER_UNAVAILABLE) ||
               Status == HRESULT_FROM_WIN32(RPC_S_CALL_FAILED) || Status == RPC_E_DISCONNECTED;
    }

    class VirtualDesktops final : public ComObject<VirtualDesktops, vd::IVirtualDesktopManager>
    {
    public:
        static constexpr bool FreeThreaded = true;

        ~VirtualDesktops()
        {
            if (!m_Cookie)
                return;
            if (rt::ComPtr<IGlobalInterfaceTable> Table = rt::GlobalCookie::Open())
                Table->RevokeInterfaceFromGlobal(m_Cookie);
        }

        STDMETHODIMP
        IsWindowOnCurrentVirtualDesktop(
            _In_ HWND TopLevelWindow,
            _Out_ BOOL *OnCurrentDesktop) override
        {
            *OnCurrentDesktop = TRUE;
            if (!VirtualDesktopsEnabled())
                return S_OK;
            return Forward([&](vd::IVirtualDesktopManager *Manager) {
                return Manager->IsWindowOnCurrentVirtualDesktop(TopLevelWindow, OnCurrentDesktop);
            });
        }

        STDMETHODIMP
        GetWindowDesktopId(
            _In_ HWND TopLevelWindow,
            _Out_ GUID *DesktopId) override
        {
            *DesktopId = GUID_NULL;
            if (!VirtualDesktopsEnabled())
            {
                *DesktopId = DefaultDesktopId;
                return S_OK;
            }
            return Forward([&](vd::IVirtualDesktopManager *Manager) {
                return Manager->GetWindowDesktopId(TopLevelWindow, DesktopId);
            });
        }

        STDMETHODIMP
        MoveWindowToDesktop(
            _In_ HWND TopLevelWindow,
            _In_ REFGUID DesktopId) override
        {
            if (!VirtualDesktopsEnabled())
                return S_OK;

            const GUID Target = DesktopId;
            return Forward([&](vd::IVirtualDesktopManager *Manager) {
                return Manager->MoveWindowToDesktop(TopLevelWindow, Target);
            });
        }

    private:
        static HRESULT
        Connect(
            _Outptr_ vd::IVirtualDesktopManager **Manager) noexcept
        {
            rt::ComPtr<IShellBroker> Broker;

            *Manager = nullptr;
            HRESULT Status = TwShellBroker(Broker.Put());
            if (SUCCEEDED(Status))
            {
                Status = Broker->QueryService(__uuidof(vd::IVirtualDesktopManager), __uuidof(vd::IVirtualDesktopManager),
                                              reinterpret_cast<void **>(Manager));
            }
            return Status;
        }

        /* Hands out the cached manager, or connects and caches a new one; Fresh drops the cache first */
        HRESULT
        Manager(
            _In_ bool Fresh,
            _Outptr_ vd::IVirtualDesktopManager **Result) noexcept
        {
            rt::ComPtr<IGlobalInterfaceTable> Table = rt::GlobalCookie::Open();
            rt::ComPtr<vd::IVirtualDesktopManager> Created;
            DWORD Cookie = 0;

            *Result = nullptr;
            if (!Table)
                return E_NOINTERFACE;

            if (!Fresh)
            {
                AcquireSRWLockShared(&m_Lock);
                const DWORD Cached = m_Cookie;
                const HRESULT Status = Cached ? Table->GetInterfaceFromGlobal(Cached, __uuidof(vd::IVirtualDesktopManager),
                                                                              reinterpret_cast<void **>(Result))
                                              : S_OK;
                ReleaseSRWLockShared(&m_Lock);
                if (Cached)
                    return Status;
            }

            HRESULT Status = Connect(Created.Put());
            if (FAILED(Status))
                return Status;
            Status = Table->RegisterInterfaceInGlobal(Created.Get(), __uuidof(vd::IVirtualDesktopManager), &Cookie);
            if (FAILED(Status))
                return Status;

            AcquireSRWLockExclusive(&m_Lock);
            if (!Fresh && m_Cookie)
            {
                /* Another call cached one first; use that */
                Table->RevokeInterfaceFromGlobal(Cookie);
                Status = Table->GetInterfaceFromGlobal(m_Cookie, __uuidof(vd::IVirtualDesktopManager), reinterpret_cast<void **>(Result));
                ReleaseSRWLockExclusive(&m_Lock);
                return Status;
            }
            const DWORD Previous = m_Cookie;
            m_Cookie = Cookie;
            ReleaseSRWLockExclusive(&m_Lock);

            if (Previous)
                Table->RevokeInterfaceFromGlobal(Previous);
            *Result = Created.Detach();
            return S_OK;
        }

        /* Calls the manager, and once more on a new manager when the shell went away */
        template <class Call>
        HRESULT
        Forward(
            _In_ Call &&Method) noexcept
        {
            rt::ComPtr<vd::IVirtualDesktopManager> Server;

            HRESULT Status = Manager(false, Server.Put());
            if (FAILED(Status))
                return Status;

            Status = Method(Server.Get());
            if (!ServerWentAway(Status))
                return Status;

            Server.Reset();
            Status = Manager(true, Server.Put());
            if (FAILED(Status))
                return Status;
            return Method(Server.Get());
        }

        SRWLOCK m_Lock = SRWLOCK_INIT;
        DWORD m_Cookie = 0;
    };

    /* Interaction mode of a desktop session; tablet mode is gone, so the user mode is always mouse */
    class UserInteractionMode final : public ComObject<UserInteractionMode, im::IUserInteractionModeHelper>
    {
    public:
        static constexpr bool FreeThreaded = true;

        ~UserInteractionMode()
        {
            if (m_Subscription)
                RtlUnsubscribeWnfStateChangeNotification(m_Subscription);
        }

        STDMETHODIMP
        GetUserInteractionMode(
            _Out_ UINT32 *Mode) override
        {
            *Mode = 0;
            return S_OK;
        }

        STDMETHODIMP
        GetPreferredInteractionMode(
            _Out_ UINT32 *Mode) override
        {
            WNF_CHANGE_STAMP Stamp = 0;
            UCHAR Posture = 0;
            ULONG Size = sizeof(Posture);

            const NTSTATUS Status = NtQueryWnfStateData(&TabletPostureState, nullptr, nullptr, &Stamp, &Posture, &Size);
            if (!NT_SUCCESS(Status) && Status != STATUS_BUFFER_TOO_SMALL)
                return HRESULT_FROM_NT(Status);

            *Mode = (Stamp != 0 && Size == sizeof(Posture) && Posture) ? 1 : 0;
            return S_OK;
        }

        STDMETHODIMP
        SetPreferredInteractionModeWatcher(
            _In_opt_ im::IPreferredInteractionModeWatcher *Watcher) override
        {
            PVOID Stale = nullptr;

            AcquireSRWLockExclusive(&m_Lock);
            m_Watcher = Watcher;
            if (Watcher && !m_Subscription)
            {
                PVOID Subscription = nullptr;
                if (NT_SUCCESS(RtlSubscribeWnfStateChangeNotification(&Subscription, TabletPostureState, 0, PostureChanged,
                                                                      this, nullptr, 0)))
                {
                    m_Subscription = Subscription;
                }
            }
            else if (!Watcher && m_Subscription)
            {
                Stale = m_Subscription;
                m_Subscription = nullptr;
            }
            ReleaseSRWLockExclusive(&m_Lock);

            if (Stale)
                RtlUnsubscribeWnfStateChangeNotification(Stale);
            return S_OK;
        }

    private:
        static NTSTATUS
        NTAPI
        PostureChanged(
            _In_ WNF_STATE_NAME StateName,
            _In_ WNF_CHANGE_STAMP ChangeStamp,
            _In_opt_ PWNF_TYPE_ID TypeId,
            _In_opt_ PVOID Context,
            _In_reads_bytes_opt_(Length) const VOID *Buffer,
            _In_ ULONG Length)
        {
            UNREFERENCED_PARAMETER(StateName);
            UNREFERENCED_PARAMETER(ChangeStamp);
            UNREFERENCED_PARAMETER(TypeId);
            UNREFERENCED_PARAMETER(Buffer);
            UNREFERENCED_PARAMETER(Length);

            UserInteractionMode *Self = static_cast<UserInteractionMode *>(Context);
            rt::ComPtr<im::IPreferredInteractionModeWatcher> Watcher;

            AcquireSRWLockExclusive(&Self->m_Lock);
            Watcher = Self->m_Watcher;
            ReleaseSRWLockExclusive(&Self->m_Lock);

            if (Watcher)
                Watcher->PreferredInteractionModeChanged();
            return STATUS_SUCCESS;
        }

        SRWLOCK m_Lock = SRWLOCK_INIT;
        im::IPreferredInteractionModeWatcher *m_Watcher = nullptr;
        PVOID m_Subscription = nullptr;
    };

    struct ClassEntry
    {
        const CLSID *ClassId;
        CreatorFn Create;
    };

    const ClassEntry ComClasses[] = {
        { &TwDesignModeSettingsClass, CreateObject<DesignModeSettings> },
        { &VirtualDesktopManagerClass, CreateObject<VirtualDesktops> },
        { &UserInteractionModeClass, CreateObject<UserInteractionMode> },
    };
}

HRESULT
TwGetClassObject(
    _In_ REFCLSID ClassId,
    _In_ REFIID Iid,
    _Outptr_ void **Object) noexcept
{
    *Object = nullptr;
    for (const ClassEntry &Entry : ComClasses)
    {
        if (!IsEqualCLSID(ClassId, *Entry.ClassId))
            continue;

        SimpleClassFactory *Factory = new (std::nothrow) SimpleClassFactory(Entry.Create);
        if (!Factory)
            return E_OUTOFMEMORY;
        const HRESULT Status = Factory->QueryInterface(Iid, Object);
        Factory->Release();
        return Status;
    }
    return CLASS_E_CLASSNOTAVAILABLE;
}
