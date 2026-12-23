/*
 * PROJECT:     ReactOS Windows.Graphics
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Graphics.Display.DisplayInformation and its statics
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "graphics.hpp"

#include <cmath>

namespace
{
    constexpr UINT GxTypesDpi = GxTypeScale | GxTypeRawDpi;
    constexpr UINT GxQueryAttempts = 3;
    constexpr UINT GxDefaultDpi = 96;

    /* Values handed out while change events are registered; Requested has one bit per tracked group */
    struct LAST_KNOWN
    {
        UINT Requested = 0;
        wgd::DisplayOrientations Current = wgd::DisplayOrientations_None;
        wgd::DisplayOrientations Native = wgd::DisplayOrientations_None;
        wgd::ResolutionScale Scale = wgd::ResolutionScale_Invalid;
        FLOAT RawDpiX = 0.0f;
        FLOAT RawDpiY = 0.0f;
        bool Stereo = false;
        WCHAR ColorProfile[MAX_PATH] = {};
        GX_COLOR_INFO Color;
        HMONITOR Monitor = nullptr;
    };

    /* Monitor of a source, or the primary one when it has none */
    HMONITOR
    CurrentMonitor(
        _In_ const GX_SOURCE &Source) noexcept
    {
        HMONITOR Monitor = nullptr;

        if (SUCCEEDED(GxSourceMonitor(Source, &Monitor)) && Monitor)
            return Monitor;
        return MonitorFromPoint(POINT{}, MONITOR_DEFAULTTOPRIMARY);
    }

    /* The CoreWindow of the calling thread; having none is an error here */
    HRESULT
    RequireThreadCoreWindow(
        _Outptr_ wuc::ICoreWindow **Window) noexcept
    {
        HRESULT Status = GxThreadCoreWindow(Window);

        if (SUCCEEDED(Status) && !*Window)
            Status = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        return Status;
    }

    class DisplayInformation final : public rt::Object<DisplayInformation, wgd::IDisplayInformation, wgd::IDisplayInformation2,
                                                       wgd::IDisplayInformation3, wgd::IDisplayInformation4, wgd::IDisplayInformation5>
    {
    public:
        static constexpr ULONG WeakReferenceSlot = 1;

        static const wchar_t *ClassName() { return RuntimeClass_Windows_Graphics_Display_DisplayInformation; }

        /* Bound to the CoreWindow of the calling thread and usable only there */
        HRESULT
        InitializeForView(VOID) noexcept
        {
            const HRESULT Status = RequireThreadCoreWindow(m_Source.CoreWindow.Put());

            if (FAILED(Status))
                return Status;
            m_SingleThread = TRUE;
            m_ThreadId = GetCurrentThreadId();
            m_Window = GxSourceWindow(m_Source);
            return S_OK;
        }

        /* Free threaded; events go through the DispatcherQueue the calling thread must have */
        HRESULT
        InitializeForWindow(
            _In_ HWND Window) noexcept
        {
            const HRESULT Status = GxThreadDispatcherQueue(m_Queue.Put());

            if (FAILED(Status))
                return Status;
            m_Source.Window = Window;
            m_Window = Window;
            m_ThreadId = GetCurrentThreadId();
            return S_OK;
        }

        /* Free threaded; without a DispatcherQueue on the calling thread events are refused */
        HRESULT
        InitializeForMonitor(
            _In_ HMONITOR Monitor) noexcept
        {
            m_Source.Monitor = Monitor;
            m_ThreadId = GetCurrentThreadId();
            GxThreadDispatcherQueue(m_Queue.Put());
            return S_OK;
        }

        HWND
        Window(VOID) const noexcept
        {
            return m_Window;
        }

        VOID
        FinalRelease(VOID) noexcept
        {
            StopWatching();
        }

        /* IDisplayInformation */
        STDMETHODIMP
        get_CurrentOrientation(
            _Out_ wgd::DisplayOrientations *Value) override
        {
            return GetOrientation(FALSE, Value);
        }

        STDMETHODIMP
        get_NativeOrientation(
            _Out_ wgd::DisplayOrientations *Value) override
        {
            return GetOrientation(TRUE, Value);
        }

        STDMETHODIMP
        add_OrientationChanged(
            _In_opt_ GX_HANDLER *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return AddHandler(m_OrientationChanged, GxTypeOrientation, Handler, Token);
        }

        STDMETHODIMP
        remove_OrientationChanged(
            _In_ EventRegistrationToken Token) override
        {
            return RemoveHandler(m_OrientationChanged, GxTypeOrientation, Token);
        }

        STDMETHODIMP
        get_ResolutionScale(
            _Out_ wgd::ResolutionScale *Value) override
        {
            wgd::ResolutionScale Scale = wgd::ResolutionScale_Invalid;
            HRESULT Status;

            if (!Value)
                return E_POINTER;
            *Value = wgd::ResolutionScale_Invalid;
            Status = VerifyCaller();
            if (FAILED(Status))
                return Status;

            Status = GxQueryResolutionScale(m_Source, &Scale);
            if (SUCCEEDED(Status))
                *Value = Scale;
            return GxTransformResult(Status);
        }

        STDMETHODIMP
        get_LogicalDpi(
            _Out_ FLOAT *Value) override
        {
            UINT Scale = 0;
            HRESULT Status;

            if (!Value)
                return E_POINTER;
            *Value = 0.0f;
            Status = VerifyCaller();
            if (FAILED(Status))
                return Status;

            Status = GxQueryScale(m_Source, &Scale);
            if (SUCCEEDED(Status))
                *Value = static_cast<FLOAT>(static_cast<INT>(Scale * GxDefaultDpi)) / 100.0f;
            return GxTransformResult(Status);
        }

        STDMETHODIMP
        get_RawDpiX(
            _Out_ FLOAT *Value) override
        {
            return GetRawDpi(FALSE, Value);
        }

        STDMETHODIMP
        get_RawDpiY(
            _Out_ FLOAT *Value) override
        {
            return GetRawDpi(TRUE, Value);
        }

        STDMETHODIMP
        add_DpiChanged(
            _In_opt_ GX_HANDLER *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return AddHandler(m_DpiChanged, GxTypesDpi, Handler, Token);
        }

        STDMETHODIMP
        remove_DpiChanged(
            _In_ EventRegistrationToken Token) override
        {
            return RemoveHandler(m_DpiChanged, GxTypesDpi, Token);
        }

        STDMETHODIMP
        get_StereoEnabled(
            _Out_ boolean *Value) override
        {
            bool Enabled = false;
            HRESULT Status;

            if (!Value)
                return E_POINTER;
            *Value = FALSE;
            Status = VerifyCaller();
            if (FAILED(Status))
                return Status;

            std::shared_lock Lock(m_LastLock);
            if (m_Last.Requested & GxTypeStereo)
            {
                *Value = m_Last.Stereo ? TRUE : FALSE;
                return S_OK;
            }
            Status = GxQueryStereo(&Enabled);
            if (SUCCEEDED(Status))
                *Value = Enabled ? TRUE : FALSE;
            return GxTransformResult(Status);
        }

        STDMETHODIMP
        add_StereoEnabledChanged(
            _In_opt_ GX_HANDLER *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return AddHandler(m_StereoEnabledChanged, GxTypeStereo, Handler, Token);
        }

        STDMETHODIMP
        remove_StereoEnabledChanged(
            _In_ EventRegistrationToken Token) override
        {
            return RemoveHandler(m_StereoEnabledChanged, GxTypeStereo, Token);
        }

        STDMETHODIMP
        GetColorProfileAsync(
            _Outptr_ GX_PROFILE_OPERATION **Operation) override
        {
            HMONITOR Monitor = nullptr;
            HRESULT Status;

            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            Status = VerifyCaller();
            if (FAILED(Status))
                return Status;

            Status = GxSourceMonitor(m_Source, &Monitor);
            if (SUCCEEDED(Status))
                Status = GxGetColorProfileAsync(Monitor, Operation);
            return GxTransformResult(Status);
        }

        STDMETHODIMP
        add_ColorProfileChanged(
            _In_opt_ GX_HANDLER *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return AddHandler(m_ColorProfileChanged, GxTypeColorProfile, Handler, Token);
        }

        STDMETHODIMP
        remove_ColorProfileChanged(
            _In_ EventRegistrationToken Token) override
        {
            return RemoveHandler(m_ColorProfileChanged, GxTypeColorProfile, Token);
        }

        /* IDisplayInformation2 */
        STDMETHODIMP
        get_RawPixelsPerViewPixel(
            _Out_ DOUBLE *Value) override
        {
            UINT Scale = 0;
            HRESULT Status;

            if (!Value)
                return E_POINTER;
            *Value = 0.0;
            Status = VerifyCaller();
            if (FAILED(Status))
                return Status;

            Status = GxQueryScale(m_Source, &Scale);
            if (SUCCEEDED(Status))
                *Value = static_cast<DOUBLE>(static_cast<INT>(Scale)) / 100.0;
            return GxTransformResult(Status);
        }

        /* IDisplayInformation3: null when the monitor does not report its size; never an error */
        STDMETHODIMP
        get_DiagonalSizeInInches(
            _Outptr_result_maybenull_ wf::IReference<DOUBLE> **Value) override
        {
            rt::ComPtr<wf::IPropertyValueStatics> Values;
            rt::ComPtr<IInspectable> Boxed;
            MONITORINFOEXW Info;
            HMONITOR Monitor = nullptr;
            FLOAT DpiX = 0.0f;
            FLOAT DpiY = 0.0f;
            HRESULT Status;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            Status = VerifyCaller();
            if (FAILED(Status))
                return Status;

            if (FAILED(RoGetActivationFactory(rt::StringReference(L"Windows.Foundation.PropertyValue").Get(),
                                              __uuidof(wf::IPropertyValueStatics), Values.PutVoid())))
            {
                return S_OK;
            }
            if (FAILED(GxSourceMonitor(m_Source, &Monitor)) || FAILED(GxQueryRawDpi(Monitor, &DpiX, &DpiY)))
                return S_OK;
            if (DpiX <= 0.0f || DpiY <= 0.0f || FAILED(GxMonitorInfo(Monitor, &Info)))
                return S_OK;

            const DOUBLE Width = (Info.rcMonitor.right - Info.rcMonitor.left) / static_cast<DOUBLE>(DpiX);
            const DOUBLE Height = (Info.rcMonitor.bottom - Info.rcMonitor.top) / static_cast<DOUBLE>(DpiY);
            if (SUCCEEDED(Values->CreateDouble(std::sqrt(Width * Width + Height * Height), Boxed.Put())))
                Boxed->QueryInterface(__uuidof(wf::IReference<DOUBLE>), reinterpret_cast<void **>(Value));
            return S_OK;
        }

        /* IDisplayInformation4 */
        STDMETHODIMP
        get_ScreenWidthInRawPixels(
            _Out_ UINT32 *Value) override
        {
            return GetScreenSize(FALSE, Value);
        }

        STDMETHODIMP
        get_ScreenHeightInRawPixels(
            _Out_ UINT32 *Value) override
        {
            return GetScreenSize(TRUE, Value);
        }

        /* IDisplayInformation5: falls back to SDR defaults when the monitor cannot be queried */
        STDMETHODIMP
        GetAdvancedColorInfo(
            _Outptr_ wgd::IAdvancedColorInfo **Value) override
        {
            GX_COLOR_INFO Info;
            HRESULT Status;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            Status = VerifyCaller();
            if (FAILED(Status))
                return Status;

            std::shared_lock Lock(m_LastLock);
            if (m_Last.Requested & GxTypeAdvancedColor)
            {
                GxCreateAdvancedColorInfo(m_Last.Color, Value);
                return S_OK;
            }

            for (UINT Attempt = 0; Attempt < GxQueryAttempts; Attempt++)
            {
                HMONITOR Monitor = nullptr;
                Status = GxSourceMonitor(m_Source, &Monitor);
                if (SUCCEEDED(Status))
                    Status = GxQueryAdvancedColor(Monitor, &Info);
                if (SUCCEEDED(Status))
                {
                    GxCreateAdvancedColorInfo(Info, Value);
                    return GxTransformResult(Status);
                }
            }

            GxDefaultAdvancedColor(&Info);
            GxCreateAdvancedColorInfo(Info, Value);
            return S_OK;
        }

        STDMETHODIMP
        add_AdvancedColorInfoChanged(
            _In_opt_ GX_HANDLER *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return AddHandler(m_AdvancedColorInfoChanged, GxTypeAdvancedColor, Handler, Token);
        }

        STDMETHODIMP
        remove_AdvancedColorInfoChanged(
            _In_ EventRegistrationToken Token) override
        {
            return RemoveHandler(m_AdvancedColorInfoChanged, GxTypeAdvancedColor, Token);
        }

    private:
        using Source = rt::EventSource<GX_HANDLER>;

        /* A view bound object answers only on its own thread */
        HRESULT
        VerifyCaller(VOID) const noexcept
        {
            if (m_SingleThread && GetCurrentThreadId() != m_ThreadId)
                return RPC_E_WRONG_THREAD;
            return S_OK;
        }

        /* Events need somewhere to be delivered */
        HRESULT
        VerifyEventSupport(VOID) const noexcept
        {
            if (m_Queue || m_Source.CoreWindow)
                return S_OK;
            return E_ILLEGAL_STATE_CHANGE;
        }

        HRESULT
        GetOrientation(
            _In_ BOOL Native,
            _Out_ wgd::DisplayOrientations *Value)
        {
            wgd::DisplayOrientations Current = wgd::DisplayOrientations_None;
            wgd::DisplayOrientations Panel = wgd::DisplayOrientations_None;
            HRESULT Status;

            if (!Value)
                return E_POINTER;
            *Value = wgd::DisplayOrientations_None;
            Status = VerifyCaller();
            if (FAILED(Status))
                return Status;

            std::shared_lock Lock(m_LastLock);
            if (m_Last.Requested & GxTypeOrientation)
            {
                *Value = Native ? m_Last.Native : m_Last.Current;
                return S_OK;
            }
            Status = GxQueryOrientation(m_Source, &Current, &Panel);
            if (SUCCEEDED(Status))
                *Value = Native ? Panel : Current;
            return GxTransformResult(Status);
        }

        HRESULT
        GetRawDpi(
            _In_ BOOL Vertical,
            _Out_ FLOAT *Value)
        {
            HRESULT Status;

            if (!Value)
                return E_POINTER;
            *Value = 0.0f;
            Status = VerifyCaller();
            if (FAILED(Status))
                return Status;

            std::shared_lock Lock(m_LastLock);
            if (m_Last.Requested & GxTypeRawDpi)
            {
                *Value = Vertical ? m_Last.RawDpiY : m_Last.RawDpiX;
                return S_OK;
            }

            for (UINT Attempt = 0; Attempt < GxQueryAttempts; Attempt++)
            {
                HMONITOR Monitor = nullptr;
                FLOAT DpiX = 0.0f;
                FLOAT DpiY = 0.0f;

                Status = GxSourceMonitor(m_Source, &Monitor);
                if (SUCCEEDED(Status))
                    Status = GxQueryRawDpi(Monitor, &DpiX, &DpiY);
                if (SUCCEEDED(Status))
                {
                    *Value = Vertical ? DpiY : DpiX;
                    break;
                }
            }
            return GxTransformResult(Status);
        }

        HRESULT
        GetScreenSize(
            _In_ BOOL Vertical,
            _Out_ UINT32 *Value)
        {
            HRESULT Status;

            if (!Value)
                return E_POINTER;
            *Value = 0;
            Status = VerifyCaller();
            if (FAILED(Status))
                return Status;

            for (UINT Attempt = 0; Attempt < GxQueryAttempts; Attempt++)
            {
                MONITORINFOEXW Info;
                HMONITOR Monitor = nullptr;

                Status = GxSourceMonitor(m_Source, &Monitor);
                if (SUCCEEDED(Status))
                    Status = GxMonitorInfo(Monitor, &Info);
                if (SUCCEEDED(Status))
                {
                    *Value = Vertical ? Info.rcMonitor.bottom - Info.rcMonitor.top : Info.rcMonitor.right - Info.rcMonitor.left;
                    break;
                }
            }
            return GxTransformResult(Status);
        }

        HRESULT
        AddHandler(
            _In_ Source &Event,
            _In_ UINT Types,
            _In_opt_ GX_HANDLER *Handler,
            _Out_ EventRegistrationToken *Token)
        {
            HRESULT Status;

            if (!Token)
                return E_POINTER;
            Token->value = 0;
            Status = VerifyCaller();
            if (FAILED(Status))
                return Status;
            Status = VerifyEventSupport();
            if (FAILED(Status))
                return Status;

            Status = Event.Add(Handler, Token);
            if (SUCCEEDED(Status))
            {
                Status = Activate(Types);
                if (FAILED(Status))
                {
                    Event.Remove(*Token);
                    Token->value = 0;
                    Deactivate(Event, Types);
                }
            }
            return GxTransformResult(Status);
        }

        HRESULT
        RemoveHandler(
            _In_ Source &Event,
            _In_ UINT Types,
            _In_ EventRegistrationToken Token)
        {
            HRESULT Status = VerifyCaller();

            if (FAILED(Status))
                return Status;
            Status = Event.Remove(Token);
            if (SUCCEEDED(Status))
                Deactivate(Event, Types);
            return GxTransformResult(Status);
        }

        /* Starts watching the owning thread and records the values the new handler's group reports */
        HRESULT
        Activate(
            _In_ UINT Types)
        {
            std::scoped_lock Lock(m_EventLock);

            if (!m_WatchCookie)
            {
                rt::ComPtr<IWeakReference> Weak;
                HRESULT Status = GetWeakReference(Weak.Put());
                if (SUCCEEDED(Status))
                    Status = GxWatchThread(m_ThreadId, Weak.Get(), OnWatch, this, &m_WatchCookie);
                if (FAILED(Status))
                    return Status;
            }
            return Populate(Types);
        }

        /* Forgets a group once its last handler is gone and stops watching once every group is */
        VOID
        Deactivate(
            _In_ Source &Event,
            _In_ UINT Types)
        {
            std::scoped_lock Lock(m_EventLock);

            if (Event.Empty())
            {
                std::unique_lock Last(m_LastLock);
                m_Last.Requested &= ~Types;
            }
            if (m_OrientationChanged.Empty() && m_DpiChanged.Empty() && m_StereoEnabledChanged.Empty() &&
                m_ColorProfileChanged.Empty() && m_AdvancedColorInfoChanged.Empty())
            {
                StopWatchingLocked();
            }
        }

        VOID
        StopWatching(VOID) noexcept
        {
            std::scoped_lock Lock(m_EventLock);
            StopWatchingLocked();
        }

        VOID
        StopWatchingLocked(VOID) noexcept
        {
            const ULONG Cookie = m_WatchCookie;

            m_WatchCookie = 0;
            if (Cookie)
                GxUnwatchThread(Cookie);
        }

        HRESULT
        Populate(
            _In_ UINT Types)
        {
            std::unique_lock Lock(m_LastLock);
            HRESULT Status = S_OK;

            m_Last.Monitor = CurrentMonitor(m_Source);
            if (Types & GxTypeOrientation)
                PopulateOrientation();
            if (Types & GxTypesDpi)
                PopulateDpi();
            if (Types & GxTypeStereo)
            {
                Status = GxQueryStereo(&m_Last.Stereo);
                if (FAILED(Status))
                    return Status;
                m_Last.Requested |= GxTypeStereo;
            }
            if (Types & GxTypeColorProfile)
            {
                HMONITOR Monitor = nullptr;
                Status = GxSourceMonitor(m_Source, &Monitor);
                if (SUCCEEDED(Status))
                    Status = GxQueryColorProfile(Monitor, m_Last.ColorProfile, ARRAYSIZE(m_Last.ColorProfile));
                if (FAILED(Status))
                    return Status;
                m_Last.Requested |= GxTypeColorProfile;
            }
            if (Types & GxTypeAdvancedColor)
            {
                HMONITOR Monitor = nullptr;
                Status = GxSourceMonitor(m_Source, &Monitor);
                if (SUCCEEDED(Status))
                    Status = GxQueryAdvancedColor(Monitor, &m_Last.Color);
                if (FAILED(Status))
                    return Status;
                m_Last.Requested |= GxTypeAdvancedColor;
            }
            return S_OK;
        }

        /* Never fails: a monitor that cannot be read falls back to its shape, then to landscape */
        VOID
        PopulateOrientation(VOID) noexcept
        {
            if (FAILED(GxQueryOrientation(m_Source, &m_Last.Current, &m_Last.Native)))
            {
                m_Last.Current = wgd::DisplayOrientations_Landscape;
                m_Last.Native = wgd::DisplayOrientations_Landscape;
                GxQueryMonitorOrientation(CurrentMonitor(m_Source), TRUE, &m_Last.Current, &m_Last.Native);
            }
            m_Last.Requested |= GxTypeOrientation;
        }

        /* Never fails: without raw DPI the scale still comes from the monitor, or 100 percent */
        VOID
        PopulateDpi(VOID) noexcept
        {
            HRESULT Status = E_FAIL;

            for (UINT Attempt = 0; Attempt < GxQueryAttempts && FAILED(Status); Attempt++)
            {
                HMONITOR Monitor = nullptr;
                Status = GxSourceMonitor(m_Source, &Monitor);
                if (SUCCEEDED(Status))
                    Status = GxQueryRawDpi(Monitor, &m_Last.RawDpiX, &m_Last.RawDpiY);
                if (SUCCEEDED(Status))
                    Status = GxQueryResolutionScale(m_Source, &m_Last.Scale);
            }

            if (FAILED(Status))
            {
                DEVICE_SCALE_FACTOR Factor = SCALE_100_PERCENT;
                m_Last.RawDpiX = 0.0f;
                m_Last.RawDpiY = 0.0f;
                if (FAILED(GetScaleFactorForMonitor(CurrentMonitor(m_Source), &Factor)))
                    Factor = SCALE_100_PERCENT;
                m_Last.Scale = static_cast<wgd::ResolutionScale>(Factor);
            }
            m_Last.Requested |= GxTypesDpi;
        }

        static VOID
        OnWatch(
            _In_ PVOID Context,
            _In_ HWND Window,
            _In_ UINT Message)
        {
            static_cast<DisplayInformation *>(Context)->OnWindowMessage(Window, Message);
        }

        /* Maps a window message on the owning thread to the groups it may have changed */
        VOID
        OnWindowMessage(
            _In_ HWND Window,
            _In_ UINT Message)
        {
            const bool Ours = m_Window ? Window == m_Window : true;
            UINT Types = 0;

            switch (Message)
            {
                case WM_WINDOWPOSCHANGED:
                    if (m_Window && Window == m_Window && MovedToOtherMonitor())
                        Types = GxTypesMonitor;
                    break;
                case WM_DPICHANGED:
                    if (Ours)
                        Types = GxTypesDpi;
                    break;
                case WM_DISPLAYCHANGE:
                    if (Ours)
                        Types = GxTypesMonitor | GxTypeStereo;
                    break;
                case WM_SETTINGCHANGE:
                    if (Ours)
                        Types = GxTypeScale | GxTypeColorProfile;
                    break;
                default:
                    break;
            }
            if (Types)
                UpdateTypes(Types);
        }

        bool
        MovedToOtherMonitor(VOID)
        {
            const HMONITOR Now = MonitorFromWindow(m_Window, MONITOR_DEFAULTTOPRIMARY);
            std::shared_lock Lock(m_LastLock);
            return m_Last.Requested && Now != m_Last.Monitor;
        }

        /* Reads the tracked groups again and raises events only for what really changed */
        VOID
        UpdateTypes(
            _In_ UINT Types)
        {
            UINT Changed = 0;
            {
                std::unique_lock Lock(m_LastLock);
                const UINT Wanted = m_Last.Requested & Types;
                HMONITOR Monitor = nullptr;

                if (!Wanted)
                    return;
                const bool HaveMonitor = SUCCEEDED(GxSourceMonitor(m_Source, &Monitor));
                if (HaveMonitor)
                    m_Last.Monitor = Monitor;

                if (Wanted & GxTypeOrientation)
                {
                    wgd::DisplayOrientations Current;
                    wgd::DisplayOrientations Native;
                    if (SUCCEEDED(GxQueryOrientation(m_Source, &Current, &Native)))
                    {
                        if (Current != m_Last.Current || Native != m_Last.Native)
                            Changed |= GxTypeOrientation;
                        m_Last.Current = Current;
                        m_Last.Native = Native;
                    }
                }
                if (Wanted & GxTypeScale)
                {
                    wgd::ResolutionScale Scale;
                    if (SUCCEEDED(GxQueryResolutionScale(m_Source, &Scale)))
                    {
                        if (Scale != m_Last.Scale)
                            Changed |= GxTypeScale;
                        m_Last.Scale = Scale;
                    }
                }
                if ((Wanted & GxTypeRawDpi) && HaveMonitor)
                {
                    FLOAT DpiX;
                    FLOAT DpiY;
                    if (SUCCEEDED(GxQueryRawDpi(Monitor, &DpiX, &DpiY)))
                    {
                        if (DpiX != m_Last.RawDpiX || DpiY != m_Last.RawDpiY)
                            Changed |= GxTypeRawDpi;
                        m_Last.RawDpiX = DpiX;
                        m_Last.RawDpiY = DpiY;
                    }
                }
                if (Wanted & GxTypeStereo)
                {
                    bool Stereo;
                    if (SUCCEEDED(GxQueryStereo(&Stereo)))
                    {
                        if (Stereo != m_Last.Stereo)
                            Changed |= GxTypeStereo;
                        m_Last.Stereo = Stereo;
                    }
                }
                if ((Wanted & GxTypeColorProfile) && HaveMonitor)
                {
                    WCHAR Path[MAX_PATH];
                    if (SUCCEEDED(GxQueryColorProfile(Monitor, Path, ARRAYSIZE(Path))))
                    {
                        if (wcscmp(Path, m_Last.ColorProfile) != 0)
                            Changed |= GxTypeColorProfile;
                        wcscpy_s(m_Last.ColorProfile, ARRAYSIZE(m_Last.ColorProfile), Path);
                    }
                }
                if ((Wanted & GxTypeAdvancedColor) && HaveMonitor)
                {
                    GX_COLOR_INFO Color;
                    if (SUCCEEDED(GxQueryAdvancedColor(Monitor, &Color)))
                    {
                        if (!(Color == m_Last.Color))
                            Changed |= GxTypeAdvancedColor;
                        m_Last.Color = Color;
                    }
                }
            }
            if (Changed)
                Post(Changed);
        }

        /* Events are raised from the DispatcherQueue, the CoreWindow dispatcher or the thread pool, in that order */
        VOID
        Post(
            _In_ UINT Types)
        {
            rt::ComPtr<ws::IDispatcherQueue> Queue = m_Queue;
            rt::ComPtr<DisplayInformation> Self(this);

            if (!Queue && m_Source.CoreWindow)
            {
                rt::ComPtr<wuc::ICoreWindow5> Window5 = m_Source.CoreWindow.TryAs<wuc::ICoreWindow5>();
                if (Window5)
                    Window5->get_DispatcherQueue(Queue.Put());
            }

            try
            {
                GxPost(Queue.Get(), m_Source.CoreWindow.Get(), [Self, Types]() { Self->NotifyEvents(Types); });
            }
            catch (...)
            {
            }
        }

        VOID
        NotifyEvents(
            _In_ UINT Types)
        {
            wgd::IDisplayInformation *Sender = this;
            IInspectable *Arguments = nullptr;

            if (Types & GxTypeOrientation)
                m_OrientationChanged.Invoke(Sender, Arguments);
            if (Types & GxTypesDpi)
                m_DpiChanged.Invoke(Sender, Arguments);
            if (Types & GxTypeStereo)
                m_StereoEnabledChanged.Invoke(Sender, Arguments);
            if (Types & GxTypeColorProfile)
                m_ColorProfileChanged.Invoke(Sender, Arguments);
            if (Types & GxTypeAdvancedColor)
                m_AdvancedColorInfoChanged.Invoke(Sender, Arguments);
        }

        GX_SOURCE m_Source;
        HWND m_Window = nullptr;
        DWORD m_ThreadId = 0;
        BOOL m_SingleThread = FALSE;
        rt::ComPtr<ws::IDispatcherQueue> m_Queue;

        Source m_OrientationChanged;
        Source m_DpiChanged;
        Source m_StereoEnabledChanged;
        Source m_ColorProfileChanged;
        Source m_AdvancedColorInfoChanged;

        std::shared_mutex m_LastLock;
        LAST_KNOWN m_Last;

        std::mutex m_EventLock;
        ULONG m_WatchCookie = 0;
    };

    /* What GetForCurrentView handed to a thread; kept until the thread's CoreWindow is destroyed */
    struct VIEW_ENTRY
    {
        DWORD ThreadId;
        HWND Window;
        ULONG Cookie;
        rt::ComPtr<DisplayInformation> Value;
    };

    std::mutex ViewLock;
    std::vector<VIEW_ENTRY> Views;

    VOID
    OnViewWindow(
        _In_ PVOID Context,
        _In_ HWND Window,
        _In_ UINT Message)
    {
        VIEW_ENTRY Dropped{};

        UNREFERENCED_PARAMETER(Context);
        if (Message != WM_NCDESTROY)
            return;
        {
            std::scoped_lock Lock(ViewLock);
            for (auto Where = Views.begin(); Where != Views.end(); ++Where)
            {
                if (Where->Window == Window)
                {
                    Dropped = std::move(*Where);
                    Views.erase(Where);
                    break;
                }
            }
        }
        if (Dropped.Cookie)
            GxUnwatchThread(Dropped.Cookie);
    }

    class DisplayInformationFactory final
        : public rt::ActivationFactory<DisplayInformationFactory, wgd::IDisplayInformationStatics, IDisplayInformationStaticsInterop>
    {
    public:
        static const wchar_t *ClassName() { return RuntimeClass_Windows_Graphics_Display_DisplayInformation; }

        /* One object per view thread, made on first use */
        STDMETHODIMP
        GetForCurrentView(
            _Outptr_ wgd::IDisplayInformation **Current) override
        {
            rt::ComPtr<DisplayInformation> Created;
            HRESULT Status;

            if (!Current)
                return E_POINTER;
            *Current = nullptr;

            std::scoped_lock Lock(m_ViewLock);
            Created = FindView(GetCurrentThreadId());
            if (!Created)
            {
                Created = rt::Make<DisplayInformation>();
                if (!Created)
                    return E_OUTOFMEMORY;
                Status = Created->InitializeForView();
                if (FAILED(Status))
                    return Status;
                Status = StoreView(Created);
                if (FAILED(Status))
                    return Status;
            }
            *Current = Created.Detach();
            return S_OK;
        }

        STDMETHODIMP
        get_AutoRotationPreferences(
            _Out_ wgd::DisplayOrientations *Value) override
        {
            if (!Value)
                return E_POINTER;
            return GxGetAutoRotation(Value);
        }

        STDMETHODIMP
        put_AutoRotationPreferences(
            _In_ wgd::DisplayOrientations Value) override
        {
            return GxPutAutoRotation(Value);
        }

        STDMETHODIMP
        add_DisplayContentsInvalidated(
            _In_opt_ GX_HANDLER *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            HRESULT Status;

            if (!Token)
                return E_POINTER;
            Token->value = 0;
            Status = m_Invalidated.Add(Handler, Token);
            if (SUCCEEDED(Status))
            {
                Status = ActivateInvalidated();
                if (FAILED(Status))
                {
                    m_Invalidated.Remove(*Token);
                    Token->value = 0;
                }
            }
            return GxTransformResult(Status);
        }

        STDMETHODIMP
        remove_DisplayContentsInvalidated(
            _In_ EventRegistrationToken Token) override
        {
            const HRESULT Status = m_Invalidated.Remove(Token);

            if (SUCCEEDED(Status))
                DeactivateInvalidated();
            return GxTransformResult(Status);
        }

        /* IDisplayInformationStaticsInterop */
        STDMETHODIMP
        GetForWindow(
            _In_ HWND Window,
            _In_ REFIID Iid,
            _COM_Outptr_ void **Result) override
        {
            rt::ComPtr<DisplayInformation> Created;
            HRESULT Status;

            if (!Result)
                return E_POINTER;
            *Result = nullptr;

            if (!IsWindow(Window))
                return HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE);
            const DWORD Thread = GetWindowThreadProcessId(Window, nullptr);
            if (!Thread)
                return HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE);
            if (Thread != GetCurrentThreadId())
                return HRESULT_FROM_WIN32(ERROR_WINDOW_OF_OTHER_THREAD);
            if (GetAncestor(Window, GA_ROOT) != Window)
                return HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_STYLE);

            Created = rt::Make<DisplayInformation>();
            if (!Created)
                return E_OUTOFMEMORY;
            Status = Created->InitializeForWindow(Window);
            if (FAILED(Status))
                return Status;
            return Created->QueryInterface(Iid, Result);
        }

        STDMETHODIMP
        GetForMonitor(
            _In_ HMONITOR Monitor,
            _In_ REFIID Iid,
            _COM_Outptr_ void **Result) override
        {
            rt::ComPtr<DisplayInformation> Created;
            MONITORINFO Info{};
            HRESULT Status;

            if (!Result)
                return E_POINTER;
            *Result = nullptr;

            Info.cbSize = sizeof(Info);
            if (!GetMonitorInfoW(Monitor, &Info))
                return HRESULT_FROM_WIN32(ERROR_INVALID_MONITOR_HANDLE);

            Created = rt::Make<DisplayInformation>();
            if (!Created)
                return E_OUTOFMEMORY;
            Status = Created->InitializeForMonitor(Monitor);
            if (FAILED(Status))
                return Status;
            return Created->QueryInterface(Iid, Result);
        }

    private:
        /* The stored object of a thread, dropping one whose window went away unnoticed */
        static rt::ComPtr<DisplayInformation>
        FindView(
            _In_ DWORD ThreadId)
        {
            VIEW_ENTRY Stale{};
            rt::ComPtr<DisplayInformation> Found;
            {
                std::scoped_lock Lock(ViewLock);
                for (auto Where = Views.begin(); Where != Views.end(); ++Where)
                {
                    if (Where->ThreadId != ThreadId)
                        continue;
                    if (IsWindow(Where->Window))
                    {
                        Found = Where->Value;
                    }
                    else
                    {
                        Stale = std::move(*Where);
                        Views.erase(Where);
                    }
                    break;
                }
            }
            if (Stale.Cookie)
                GxUnwatchThread(Stale.Cookie);
            return Found;
        }

        static HRESULT
        StoreView(
            _In_ const rt::ComPtr<DisplayInformation> &Value)
        {
            VIEW_ENTRY Entry{ GetCurrentThreadId(), Value->Window(), 0, Value };
            HRESULT Status = GxWatchThread(Entry.ThreadId, nullptr, OnViewWindow, nullptr, &Entry.Cookie);

            if (FAILED(Status))
                return Status;
            try
            {
                std::scoped_lock Lock(ViewLock);
                Views.push_back(std::move(Entry));
                return S_OK;
            }
            catch (...)
            {
                Status = E_OUTOFMEMORY;
            }
            GxUnwatchThread(Entry.Cookie);
            return Status;
        }

        /* The first handler hooks the CoreWindow of the calling thread */
        HRESULT
        ActivateInvalidated(VOID)
        {
            std::scoped_lock Lock(m_InvalidatedLock);
            rt::ComPtr<wuc::ICoreWindow> Window;
            ULONG Cookie = 0;
            HRESULT Status;

            if (m_InvalidatedCount)
            {
                m_InvalidatedCount++;
                return S_OK;
            }

            Status = RequireThreadCoreWindow(Window.Put());
            if (FAILED(Status))
                return Status;
            Status = GxWatchThread(GetCurrentThreadId(), nullptr, OnInvalidatedWindow, this, &Cookie);
            if (FAILED(Status))
                return Status;

            m_InvalidatedWindow = Window;
            m_InvalidatedHandle = GxSourceWindow(GX_SOURCE{ Window, nullptr, nullptr });
            m_InvalidatedCookie = Cookie;
            m_InvalidatedCount = 1;
            AddRef();
            return S_OK;
        }

        HRESULT
        DeactivateInvalidated(VOID)
        {
            rt::ComPtr<wuc::ICoreWindow> Window;
            ULONG Cookie = 0;
            {
                std::scoped_lock Lock(m_InvalidatedLock);
                if (!m_InvalidatedCount)
                    return E_FAIL;
                m_InvalidatedCount -= 1;
                if (m_InvalidatedCount)
                    return S_OK;
                Cookie = std::exchange(m_InvalidatedCookie, 0UL);
                Window = std::move(m_InvalidatedWindow);
                m_InvalidatedHandle = nullptr;
            }
            GxUnwatchThread(Cookie);
            Release();
            return S_OK;
        }

        static VOID
        OnInvalidatedWindow(
            _In_ PVOID Context,
            _In_ HWND Window,
            _In_ UINT Message)
        {
            static_cast<DisplayInformationFactory *>(Context)->OnInvalidated(Window, Message);
        }

        /* Handlers run on the CoreWindow's dispatcher with neither sender nor arguments */
        VOID
        OnInvalidated(
            _In_ HWND Window,
            _In_ UINT Message)
        {
            rt::ComPtr<wuc::ICoreWindow> Target;
            rt::ComPtr<DisplayInformationFactory> Self(this);
            {
                std::scoped_lock Lock(m_InvalidatedLock);
                if (Message != WM_DISPLAYCHANGE || Window != m_InvalidatedHandle)
                    return;
                Target = m_InvalidatedWindow;
            }
            if (!Target)
                return;

            try
            {
                GxPost(nullptr, Target.Get(), [Self]() {
                    Self->m_Invalidated.Invoke(static_cast<wgd::IDisplayInformation *>(nullptr), static_cast<IInspectable *>(nullptr));
                });
            }
            catch (...)
            {
            }
        }

        std::mutex m_ViewLock;

        rt::EventSource<GX_HANDLER> m_Invalidated;
        std::mutex m_InvalidatedLock;
        ULONG m_InvalidatedCount = 0;
        ULONG m_InvalidatedCookie = 0;
        HWND m_InvalidatedHandle = nullptr;
        rt::ComPtr<wuc::ICoreWindow> m_InvalidatedWindow;
    };
}

HRESULT
GxCreateDisplayInformationFactory(
    _Outptr_ IActivationFactory **Factory)
{
    return rt::CreateFactory<DisplayInformationFactory>(Factory);
}
