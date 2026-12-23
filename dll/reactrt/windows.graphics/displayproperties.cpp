/*
 * PROJECT:     ReactOS Windows.Graphics
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Graphics.Display.DisplayProperties, the legacy statics
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "graphics.hpp"

namespace
{
    using GX_PROPERTIES_HANDLER = wgd::IDisplayPropertiesEventHandler;
    using PropertiesSource = rt::EventSource<GX_PROPERTIES_HANDLER>;

    constexpr UINT GxPropertiesDefaultDpi = 96;

    /* Process wide values the change events compare against; a group is tracked once any apartment asks */
    struct PROPERTIES_STATE
    {
        std::mutex Lock;
        UINT Requested = 0;
        wgd::DisplayOrientations Current = wgd::DisplayOrientations_None;
        wgd::DisplayOrientations Native = wgd::DisplayOrientations_None;
        wgd::ResolutionScale Scale = wgd::ResolutionScale_Invalid;
        bool Stereo = false;
        WCHAR ColorProfile[MAX_PATH] = {};
    };

    /* Handlers of one apartment: an STA thread, or the MTA shared by every other thread */
    struct APARTMENT_EVENTS
    {
        DWORD Key = 0;
        bool SingleThreaded = false;
        rt::ComPtr<wuc::ICoreWindow> Window;
        HWND Handle = nullptr;

        PropertiesSource Orientation;
        PropertiesSource LogicalDpi;
        PropertiesSource Stereo;
        PropertiesSource ColorProfile;
        PropertiesSource Contents;

        std::mutex WatchLock;
        ULONG Cookie = 0;
        HMONITOR Monitor = nullptr;
    };

    PROPERTIES_STATE State;
    std::mutex ApartmentLock;
    std::vector<std::unique_ptr<APARTMENT_EVENTS>> Apartments;

    /* The monitor of the calling thread's CoreWindow, else the primary one */
    HMONITOR
    PropertiesMonitor(VOID) noexcept
    {
        rt::ComPtr<wuc::ICoreWindow> Window;
        GX_SOURCE Source;

        if (SUCCEEDED(GxThreadCoreWindow(Window.Put())) && Window)
            Source.CoreWindow = Window;
        HMONITOR Monitor = nullptr;
        if (Source.CoreWindow && SUCCEEDED(GxSourceMonitor(Source, &Monitor)) && Monitor)
            return Monitor;
        return MonitorFromPoint(POINT{}, MONITOR_DEFAULTTOPRIMARY);
    }

    /* Primary monitor scale; DisplayProperties never looks at a particular window */
    HRESULT
    QueryPropertiesScale(
        _Out_ wgd::ResolutionScale *Scale) noexcept
    {
        return GxQueryResolutionScale(GX_SOURCE{}, Scale);
    }

    HRESULT
    QueryPropertiesOrientation(
        _Out_ wgd::DisplayOrientations *Current,
        _Out_ wgd::DisplayOrientations *Native) noexcept
    {
        return GxQueryMonitorOrientation(PropertiesMonitor(), FALSE, Current, Native);
    }

    bool
    IsSingleThreadedApartment(VOID) noexcept
    {
        APTTYPE Type = APTTYPE_CURRENT;
        APTTYPEQUALIFIER Qualifier = APTTYPEQUALIFIER_NONE;

        if (FAILED(CoGetApartmentType(&Type, &Qualifier)))
            return false;
        return Type == APTTYPE_STA || Type == APTTYPE_MAINSTA;
    }

    /* The handler lists of the calling apartment, made on first use and kept for the process */
    HRESULT
    GetApartment(
        _Outptr_ APARTMENT_EVENTS **Apartment) noexcept
    {
        const bool SingleThreaded = IsSingleThreadedApartment();
        const DWORD Key = SingleThreaded ? GetCurrentThreadId() : 0;

        *Apartment = nullptr;
        try
        {
            std::scoped_lock Lock(ApartmentLock);
            for (const std::unique_ptr<APARTMENT_EVENTS> &Entry : Apartments)
            {
                if (Entry->Key == Key && Entry->SingleThreaded == SingleThreaded)
                {
                    *Apartment = Entry.get();
                    return S_OK;
                }
            }

            std::unique_ptr<APARTMENT_EVENTS> Created = std::make_unique<APARTMENT_EVENTS>();
            Created->Key = Key;
            Created->SingleThreaded = SingleThreaded;
            if (SingleThreaded && SUCCEEDED(GxThreadCoreWindow(Created->Window.Put())) && Created->Window)
                Created->Handle = GxSourceWindow(GX_SOURCE{ Created->Window, nullptr, nullptr });
            Apartments.push_back(std::move(Created));
            *Apartment = Apartments.back().get();
            return S_OK;
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
    }

    VOID
    NotifyApartment(
        _In_ APARTMENT_EVENTS *Apartment,
        _In_ UINT Types)
    {
        IInspectable *Sender = nullptr;

        if (Types & GxTypeOrientation)
            Apartment->Orientation.Invoke(Sender);
        if (Types & GxTypeScale)
            Apartment->LogicalDpi.Invoke(Sender);
        if (Types & GxTypeStereo)
            Apartment->Stereo.Invoke(Sender);
        if (Types & GxTypeColorProfile)
            Apartment->ColorProfile.Invoke(Sender);
        if (Types & GxTypeContents)
            Apartment->Contents.Invoke(Sender);
    }

    /* An STA hears about changes through its CoreWindow dispatcher and not at all without one; the MTA directly */
    VOID
    DeliverToApartment(
        _In_ APARTMENT_EVENTS *Apartment,
        _In_ UINT Types)
    {
        if (!Apartment->SingleThreaded)
        {
            NotifyApartment(Apartment, Types);
            return;
        }
        if (!Apartment->Window)
            return;

        try
        {
            GxPost(nullptr, Apartment->Window.Get(), [Apartment, Types]() { NotifyApartment(Apartment, Types); });
        }
        catch (...)
        {
        }
    }

    VOID
    Broadcast(
        _In_ UINT Types)
    {
        std::vector<APARTMENT_EVENTS *> Snapshot;

        try
        {
            std::scoped_lock Lock(ApartmentLock);
            for (const std::unique_ptr<APARTMENT_EVENTS> &Entry : Apartments)
                Snapshot.push_back(Entry.get());
        }
        catch (...)
        {
            return;
        }

        for (APARTMENT_EVENTS *Apartment : Snapshot)
            DeliverToApartment(Apartment, Types);
    }

    /* Reads the tracked groups again and returns those that really changed */
    UINT
    UpdateState(
        _In_ UINT Types)
    {
        std::scoped_lock Lock(State.Lock);
        const UINT Wanted = State.Requested & Types;
        UINT Changed = 0;

        if (Wanted & GxTypeOrientation)
        {
            wgd::DisplayOrientations Current;
            wgd::DisplayOrientations Native;
            if (SUCCEEDED(QueryPropertiesOrientation(&Current, &Native)))
            {
                if (Current != State.Current)
                    Changed |= GxTypeOrientation;
                State.Current = Current;
                State.Native = Native;
            }
        }
        if (Wanted & GxTypeScale)
        {
            wgd::ResolutionScale Scale;
            if (SUCCEEDED(QueryPropertiesScale(&Scale)))
            {
                if (Scale != State.Scale)
                    Changed |= GxTypeScale;
                State.Scale = Scale;
            }
        }
        if (Wanted & GxTypeStereo)
        {
            bool Stereo;
            if (SUCCEEDED(GxQueryStereo(&Stereo)))
            {
                if (Stereo != State.Stereo)
                    Changed |= GxTypeStereo;
                State.Stereo = Stereo;
            }
        }
        if (Wanted & GxTypeColorProfile)
        {
            WCHAR Path[MAX_PATH];
            if (SUCCEEDED(GxQueryColorProfile(PropertiesMonitor(), Path, ARRAYSIZE(Path))))
            {
                if (wcscmp(Path, State.ColorProfile) != 0)
                    Changed |= GxTypeColorProfile;
                wcscpy_s(State.ColorProfile, ARRAYSIZE(State.ColorProfile), Path);
            }
        }
        return Changed;
    }

    /* Maps a window message on a watching thread to the groups it may have changed */
    VOID
    OnPropertiesWindow(
        _In_ PVOID Context,
        _In_ HWND Window,
        _In_ UINT Message)
    {
        APARTMENT_EVENTS *Apartment = static_cast<APARTMENT_EVENTS *>(Context);
        const bool Ours = Apartment->Handle ? Window == Apartment->Handle : true;
        UINT Types = 0;
        UINT Changed = 0;

        switch (Message)
        {
            case WM_WINDOWPOSCHANGED:
                if (Apartment->Handle && Window == Apartment->Handle)
                {
                    const HMONITOR Now = MonitorFromWindow(Window, MONITOR_DEFAULTTOPRIMARY);
                    std::scoped_lock Lock(Apartment->WatchLock);
                    if (Now != Apartment->Monitor)
                    {
                        Apartment->Monitor = Now;
                        Types = GxTypeOrientation | GxTypeScale | GxTypeColorProfile;
                    }
                }
                break;
            case WM_DPICHANGED:
            case WM_SETTINGCHANGE:
                if (Ours)
                    Types = GxTypeScale | GxTypeColorProfile;
                break;
            case WM_DISPLAYCHANGE:
                if (Ours)
                {
                    Types = GxTypeOrientation | GxTypeScale | GxTypeStereo | GxTypeColorProfile;
                    std::scoped_lock Lock(State.Lock);
                    if (State.Requested & GxTypeContents)
                        Changed = GxTypeContents;
                }
                break;
            default:
                break;
        }

        if (Types)
            Changed |= UpdateState(Types);
        if (Changed)
            Broadcast(Changed);
    }

    /* The first handler of an apartment starts watching the calling thread */
    HRESULT
    StartWatching(
        _In_ APARTMENT_EVENTS *Apartment) noexcept
    {
        std::scoped_lock Lock(Apartment->WatchLock);

        if (Apartment->Cookie)
            return S_OK;
        if (Apartment->Handle)
            Apartment->Monitor = MonitorFromWindow(Apartment->Handle, MONITOR_DEFAULTTOPRIMARY);
        return GxWatchThread(GetCurrentThreadId(), nullptr, OnPropertiesWindow, Apartment, &Apartment->Cookie);
    }

    VOID
    StopWatchingIfIdle(
        _In_ APARTMENT_EVENTS *Apartment) noexcept
    {
        ULONG Cookie = 0;
        {
            std::scoped_lock Lock(Apartment->WatchLock);
            if (!Apartment->Orientation.Empty() || !Apartment->LogicalDpi.Empty() || !Apartment->Stereo.Empty() ||
                !Apartment->ColorProfile.Empty() || !Apartment->Contents.Empty())
            {
                return;
            }
            Cookie = std::exchange(Apartment->Cookie, 0UL);
        }
        if (Cookie)
            GxUnwatchThread(Cookie);
    }

    /* Records the current value of a group the first time anyone asks for its changes */
    HRESULT
    TrackGroup(
        _In_ UINT Type)
    {
        std::scoped_lock Lock(State.Lock);

        if (State.Requested & Type)
            return S_OK;

        switch (Type)
        {
            case GxTypeOrientation:
                State.Requested |= Type;
                return QueryPropertiesOrientation(&State.Current, &State.Native);
            case GxTypeScale:
                State.Requested |= Type;
                return QueryPropertiesScale(&State.Scale);
            case GxTypeStereo:
                State.Requested |= Type;
                GxQueryStereo(&State.Stereo);
                return S_OK;
            case GxTypeColorProfile:
                State.Requested |= Type;
                return GxQueryColorProfile(PropertiesMonitor(), State.ColorProfile, ARRAYSIZE(State.ColorProfile));
            case GxTypeContents:
            {
                rt::ComPtr<wuc::ICoreWindow> Window;
                HRESULT Status = GxThreadCoreWindow(Window.Put());
                if (SUCCEEDED(Status) && !Window)
                    Status = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
                if (SUCCEEDED(Status))
                    State.Requested |= Type;
                return Status;
            }
            default:
                return E_INVALIDARG;
        }
    }

    class DisplayPropertiesFactory final : public rt::ActivationFactory<DisplayPropertiesFactory, wgd::IDisplayPropertiesStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Graphics.Display.DisplayProperties"; }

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
        add_OrientationChanged(
            _In_opt_ GX_PROPERTIES_HANDLER *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return AddHandler(GxTypeOrientation, Handler, Token);
        }

        STDMETHODIMP
        remove_OrientationChanged(
            _In_ EventRegistrationToken Token) override
        {
            return RemoveHandler(GxTypeOrientation, Token);
        }

        STDMETHODIMP
        get_ResolutionScale(
            _Out_ wgd::ResolutionScale *Value) override
        {
            wgd::ResolutionScale Scale = wgd::ResolutionScale_Invalid;
            HRESULT Status;

            if (!Value)
                return E_INVALIDARG;
            *Value = wgd::ResolutionScale_Invalid;
            Status = QueryPropertiesScale(&Scale);
            if (SUCCEEDED(Status))
                *Value = Scale;
            return Status;
        }

        STDMETHODIMP
        get_LogicalDpi(
            _Out_ FLOAT *Value) override
        {
            wgd::ResolutionScale Scale = wgd::ResolutionScale_Invalid;
            HRESULT Status;

            if (!Value)
                return E_INVALIDARG;
            *Value = 0.0f;
            Status = QueryPropertiesScale(&Scale);
            if (SUCCEEDED(Status))
                *Value = static_cast<FLOAT>(Scale) * GxPropertiesDefaultDpi / 100.0f;
            return Status;
        }

        STDMETHODIMP
        add_LogicalDpiChanged(
            _In_opt_ GX_PROPERTIES_HANDLER *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return AddHandler(GxTypeScale, Handler, Token);
        }

        STDMETHODIMP
        remove_LogicalDpiChanged(
            _In_ EventRegistrationToken Token) override
        {
            return RemoveHandler(GxTypeScale, Token);
        }

        STDMETHODIMP
        get_StereoEnabled(
            _Out_ boolean *Value) override
        {
            bool Enabled = false;
            HRESULT Status;

            if (!Value)
                return E_INVALIDARG;
            *Value = FALSE;
            Status = GxQueryStereo(&Enabled);
            if (SUCCEEDED(Status))
                *Value = Enabled ? TRUE : FALSE;
            return Status;
        }

        STDMETHODIMP
        add_StereoEnabledChanged(
            _In_opt_ GX_PROPERTIES_HANDLER *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return AddHandler(GxTypeStereo, Handler, Token);
        }

        STDMETHODIMP
        remove_StereoEnabledChanged(
            _In_ EventRegistrationToken Token) override
        {
            return RemoveHandler(GxTypeStereo, Token);
        }

        STDMETHODIMP
        GetColorProfileAsync(
            _Outptr_ GX_PROFILE_OPERATION **Operation) override
        {
            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            return GxGetColorProfileAsync(PropertiesMonitor(), Operation);
        }

        STDMETHODIMP
        add_ColorProfileChanged(
            _In_opt_ GX_PROPERTIES_HANDLER *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return AddHandler(GxTypeColorProfile, Handler, Token);
        }

        STDMETHODIMP
        remove_ColorProfileChanged(
            _In_ EventRegistrationToken Token) override
        {
            return RemoveHandler(GxTypeColorProfile, Token);
        }

        STDMETHODIMP
        add_DisplayContentsInvalidated(
            _In_opt_ GX_PROPERTIES_HANDLER *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return AddHandler(GxTypeContents, Handler, Token);
        }

        STDMETHODIMP
        remove_DisplayContentsInvalidated(
            _In_ EventRegistrationToken Token) override
        {
            return RemoveHandler(GxTypeContents, Token);
        }

    private:
        static PropertiesSource &
        SourceOf(
            _In_ APARTMENT_EVENTS *Apartment,
            _In_ UINT Type) noexcept
        {
            switch (Type)
            {
                case GxTypeOrientation:
                    return Apartment->Orientation;
                case GxTypeScale:
                    return Apartment->LogicalDpi;
                case GxTypeStereo:
                    return Apartment->Stereo;
                case GxTypeColorProfile:
                    return Apartment->ColorProfile;
                default:
                    return Apartment->Contents;
            }
        }

        static HRESULT
        GetOrientation(
            _In_ BOOL Native,
            _Out_ wgd::DisplayOrientations *Value)
        {
            wgd::DisplayOrientations Current = wgd::DisplayOrientations_None;
            wgd::DisplayOrientations Panel = wgd::DisplayOrientations_None;
            HRESULT Status;

            if (!Value)
                return E_INVALIDARG;
            *Value = wgd::DisplayOrientations_None;
            Status = QueryPropertiesOrientation(&Current, &Panel);
            if (SUCCEEDED(Status))
                *Value = Native ? Panel : Current;
            return Status;
        }

        /* Color profile registration reports only running out of memory, as Windows does */
        static HRESULT
        AddHandler(
            _In_ UINT Type,
            _In_opt_ GX_PROPERTIES_HANDLER *Handler,
            _Out_ EventRegistrationToken *Token)
        {
            APARTMENT_EVENTS *Apartment = nullptr;
            HRESULT Status;

            if (!Handler || !Token)
                return E_INVALIDARG;
            Token->value = 0;
            if (FAILED(GetApartment(&Apartment)) || !Apartment)
                return E_FAIL;

            Status = TrackGroup(Type);
            if (SUCCEEDED(Status))
                Status = StartWatching(Apartment);
            if (SUCCEEDED(Status))
            {
                Status = SourceOf(Apartment, Type).Add(Handler, Token);
                if (FAILED(Status))
                    StopWatchingIfIdle(Apartment);
            }

            Status = GxTransformResult(Status);
            if (Type == GxTypeColorProfile && Status != E_OUTOFMEMORY)
                return S_OK;
            return Status;
        }

        static HRESULT
        RemoveHandler(
            _In_ UINT Type,
            _In_ EventRegistrationToken Token)
        {
            APARTMENT_EVENTS *Apartment = nullptr;
            HRESULT Status;

            if (FAILED(GetApartment(&Apartment)) || !Apartment)
                return E_FAIL;
            Status = SourceOf(Apartment, Type).Remove(Token);
            if (SUCCEEDED(Status))
                StopWatchingIfIdle(Apartment);
            return GxTransformResult(Status);
        }
    };
}

HRESULT
GxCreateDisplayPropertiesFactory(
    _Outptr_ IActivationFactory **Factory)
{
    return rt::CreateFactory<DisplayPropertiesFactory>(Factory);
}
