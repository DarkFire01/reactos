/*
 * PROJECT:     ReactOS Application Model Core
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.UI.ViewManagement.ApplicationView and the classes it hands out
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "viewabi.hpp"
#include <strsafe.h>

template <>
struct rt::InterfaceName<wf::IAsyncOperation<bool>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Boolean>";
};

/*
 * Windows keeps the view state in the shell and reaches it through private CoreWindow interfaces. Here
 * the view works on the window itself: bounds come from the public CoreWindow, full screen and resizing
 * act on the HWND, and the custom title is the window property Windows uses plus the caption.
 */

namespace
{
    constexpr WCHAR AcTitlePropertyPrefix[] = L"ApplicationView_CustomWindowTitle#%u#";
    constexpr WCHAR AcTerminateOnCloseProperty[] = L"Windows.ImmersiveShell.ForceTerminateOnClose";
    constexpr size_t AcTitleChars = 255;

    /* WINDOW_CONSOLIDATED_FLAGS */
    constexpr UINT32 AcConsolidatedByUser = 0x1;
    constexpr UINT32 AcConsolidatedByApp = 0x2;

    /* Windows.UI.ViewManagement.ApplicationViewState */
    constexpr INT32 AcViewStateLandscape = 0;
    constexpr INT32 AcViewStatePortrait = 3;

    using BoolOperation = rt::AsyncOperation<wf::IAsyncOperation<bool>>;

    HRESULT
    AcCompletedBool(
        _In_ bool Value,
        _Outptr_ wf::IAsyncOperation<bool> **Operation) noexcept
    {
        if (!Operation)
            return E_POINTER;
        *Operation = nullptr;
        rt::ComPtr<BoolOperation> Created = rt::Make<BoolOperation>();
        if (!Created)
            return E_OUTOFMEMORY;
        Created->Complete(Value);
        *Operation = Created.Detach();
        return S_OK;
    }

    /* State of the title property search EnumPropsExW runs */
    struct TitleSearch
    {
        size_t PrefixChars;
        WCHAR Name[AcTitleChars + 1];
    };

    BOOL
    CALLBACK
    AcTitlePropertyProc(
        _In_ HWND Window,
        _In_ LPWSTR Name,
        _In_ HANDLE Data,
        _In_ ULONG_PTR Context)
    {
        auto *Search = reinterpret_cast<TitleSearch *>(Context);

        UNREFERENCED_PARAMETER(Window);
        UNREFERENCED_PARAMETER(Data);

        /* Properties named by an integer atom carry no text */
        if (IS_INTRESOURCE(Name))
            return TRUE;
        if (_wcsnicmp(Name, Search->Name, Search->PrefixChars) != 0)
            return TRUE;
        StringCchCopyW(Search->Name, ARRAYSIZE(Search->Name), Name);
        return FALSE;
    }

    /* The title property of a window: the whole property name and where the title starts in it */
    HRESULT
    AcFindTitleProperty(
        _In_ HWND Window,
        _Out_ TitleSearch &Search) noexcept
    {
        HRESULT Status = StringCchPrintfW(Search.Name, AcTitleChars, AcTitlePropertyPrefix, static_cast<UINT>(reinterpret_cast<ULONG_PTR>(Window)));
        if (FAILED(Status))
            return Status;
        Search.PrefixChars = wcslen(Search.Name);
        if (EnumPropsExW(Window, AcTitlePropertyProc, reinterpret_cast<LPARAM>(&Search)))
            return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        return S_OK;
    }

    /* Replaces the title property; Changed reports whether anything moved */
    HRESULT
    AcSetTitleProperty(
        _In_ HWND Window,
        _In_ PCWSTR Title,
        _Out_ bool *Changed) noexcept
    {
        TitleSearch Search{};

        *Changed = false;
        if (SUCCEEDED(AcFindTitleProperty(Window, Search)))
        {
            if (wcscmp(Search.Name + Search.PrefixChars, Title) == 0)
                return S_OK;
            RemovePropW(Window, Search.Name);
            *Changed = true;
        }
        if (!*Title)
            return S_OK;

        WCHAR Name[AcTitleChars];
        HRESULT Status = StringCchPrintfW(Name, AcTitleChars, AcTitlePropertyPrefix, static_cast<UINT>(reinterpret_cast<ULONG_PTR>(Window)));
        if (FAILED(Status))
            return Status;
        Status = StringCchCatW(Name, AcTitleChars, Title);
        if (FAILED(Status) && Status != STRSAFE_E_INSUFFICIENT_BUFFER)
            return Status;
        if (!SetPropW(Window, Name, nullptr))
            return HRESULT_FROM_WIN32(GetLastError());
        *Changed = true;
        return S_OK;
    }

    /* What the shell shows in the caption: the view title, then the application name */
    void
    AcApplyCaption(
        _In_ HWND Window,
        _In_ PCWSTR Title) noexcept
    {
        PCWSTR Application = WindowsGetStringRawBuffer(AcDisplayName(), nullptr);
        std::wstring Caption;

        try
        {
            Caption = Title;
            if (Application && *Application)
            {
                if (!Caption.empty())
                    Caption += L" - ";
                Caption += Application;
            }
        }
        catch (...)
        {
            return;
        }
        SetWindowTextW(Window, Caption.c_str());
    }

    /* A boxed Windows.UI.Color the title bar keeps for each of its colors */
    class ColorReference final : public rt::Object<ColorReference, vm::IColorReference>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.IReference`1<Windows.UI.Color>"; }

        explicit ColorReference(
            _In_ vm::Color Value) noexcept : m_Value(Value)
        {
        }

        STDMETHODIMP
        get_Value(
            vm::Color *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Value;
            return S_OK;
        }

    private:
        vm::Color m_Value;
    };

    class ApplicationViewTitleBar final : public rt::Object<ApplicationViewTitleBar, vm::IApplicationViewTitleBar>
    {
        enum Slot
        {
            Foreground,
            Background,
            ButtonForeground,
            ButtonBackground,
            ButtonHoverForeground,
            ButtonHoverBackground,
            ButtonPressedForeground,
            ButtonPressedBackground,
            InactiveForeground,
            InactiveBackground,
            ButtonInactiveForeground,
            ButtonInactiveBackground,
            SlotCount
        };

    public:
        static const wchar_t *ClassName() { return L"Windows.UI.ViewManagement.ApplicationViewTitleBar"; }

        /* The title bar is a service of its window, so the window's other components can find it */
        HRESULT
        Initialize(
            _In_ HWND Window) noexcept
        {
            m_Window = Window;
            return CoreRegisterWindowService(Window, __uuidof(vm::IApplicationViewTitleBar), static_cast<vm::IApplicationViewTitleBar *>(this));
        }

        STDMETHODIMP
        put_ForegroundColor(
            vm::IColorReference *Value) override
        {
            return Put(Foreground, Value);
        }

        STDMETHODIMP
        get_ForegroundColor(
            vm::IColorReference **Value) override
        {
            return Get(Foreground, Value);
        }

        STDMETHODIMP
        put_BackgroundColor(
            vm::IColorReference *Value) override
        {
            return Put(Background, Value);
        }

        STDMETHODIMP
        get_BackgroundColor(
            vm::IColorReference **Value) override
        {
            return Get(Background, Value);
        }

        STDMETHODIMP
        put_ButtonForegroundColor(
            vm::IColorReference *Value) override
        {
            return Put(ButtonForeground, Value);
        }

        STDMETHODIMP
        get_ButtonForegroundColor(
            vm::IColorReference **Value) override
        {
            return Get(ButtonForeground, Value);
        }

        STDMETHODIMP
        put_ButtonBackgroundColor(
            vm::IColorReference *Value) override
        {
            return Put(ButtonBackground, Value);
        }

        STDMETHODIMP
        get_ButtonBackgroundColor(
            vm::IColorReference **Value) override
        {
            return Get(ButtonBackground, Value);
        }

        STDMETHODIMP
        put_ButtonHoverForegroundColor(
            vm::IColorReference *Value) override
        {
            return Put(ButtonHoverForeground, Value);
        }

        STDMETHODIMP
        get_ButtonHoverForegroundColor(
            vm::IColorReference **Value) override
        {
            return Get(ButtonHoverForeground, Value);
        }

        STDMETHODIMP
        put_ButtonHoverBackgroundColor(
            vm::IColorReference *Value) override
        {
            return Put(ButtonHoverBackground, Value);
        }

        STDMETHODIMP
        get_ButtonHoverBackgroundColor(
            vm::IColorReference **Value) override
        {
            return Get(ButtonHoverBackground, Value);
        }

        STDMETHODIMP
        put_ButtonPressedForegroundColor(
            vm::IColorReference *Value) override
        {
            return Put(ButtonPressedForeground, Value);
        }

        STDMETHODIMP
        get_ButtonPressedForegroundColor(
            vm::IColorReference **Value) override
        {
            return Get(ButtonPressedForeground, Value);
        }

        STDMETHODIMP
        put_ButtonPressedBackgroundColor(
            vm::IColorReference *Value) override
        {
            return Put(ButtonPressedBackground, Value);
        }

        STDMETHODIMP
        get_ButtonPressedBackgroundColor(
            vm::IColorReference **Value) override
        {
            return Get(ButtonPressedBackground, Value);
        }

        STDMETHODIMP
        put_InactiveForegroundColor(
            vm::IColorReference *Value) override
        {
            return Put(InactiveForeground, Value);
        }

        STDMETHODIMP
        get_InactiveForegroundColor(
            vm::IColorReference **Value) override
        {
            return Get(InactiveForeground, Value);
        }

        STDMETHODIMP
        put_InactiveBackgroundColor(
            vm::IColorReference *Value) override
        {
            return Put(InactiveBackground, Value);
        }

        STDMETHODIMP
        get_InactiveBackgroundColor(
            vm::IColorReference **Value) override
        {
            return Get(InactiveBackground, Value);
        }

        STDMETHODIMP
        put_ButtonInactiveForegroundColor(
            vm::IColorReference *Value) override
        {
            return Put(ButtonInactiveForeground, Value);
        }

        STDMETHODIMP
        get_ButtonInactiveForegroundColor(
            vm::IColorReference **Value) override
        {
            return Get(ButtonInactiveForeground, Value);
        }

        STDMETHODIMP
        put_ButtonInactiveBackgroundColor(
            vm::IColorReference *Value) override
        {
            return Put(ButtonInactiveBackground, Value);
        }

        STDMETHODIMP
        get_ButtonInactiveBackgroundColor(
            vm::IColorReference **Value) override
        {
            return Get(ButtonInactiveBackground, Value);
        }

    private:
        /* The caller's reference is not kept; a copy of its value is, or nothing when it has none */
        HRESULT
        Put(
            _In_ Slot Which,
            _In_opt_ vm::IColorReference *Value) noexcept
        {
            rt::ComPtr<vm::IColorReference> Copy;
            vm::Color Color{};

            if (Value && SUCCEEDED(Value->get_Value(&Color)))
            {
                Copy = rt::Adopt<vm::IColorReference>(new (std::nothrow) ColorReference(Color));
                if (!Copy)
                    return S_OK;
            }
            std::scoped_lock Guard(m_Lock);
            m_Colors[Which] = std::move(Copy);
            return S_OK;
        }

        HRESULT
        Get(
            _In_ Slot Which,
            _Outptr_result_maybenull_ vm::IColorReference **Value) noexcept
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Guard(m_Lock);
            return m_Colors[Which].CopyTo(Value);
        }

        HWND m_Window = nullptr;
        std::mutex m_Lock;
        rt::ComPtr<vm::IColorReference> m_Colors[SlotCount];
    };

    class ApplicationViewConsolidatedEventArgs final
        : public rt::Object<ApplicationViewConsolidatedEventArgs, vm::IApplicationViewConsolidatedEventArgs, vm::IApplicationViewConsolidatedEventArgs2>
    {
    public:
        static constexpr ULONG WeakReferenceSlot = 1;
        static const wchar_t *ClassName() { return L"Windows.UI.ViewManagement.ApplicationViewConsolidatedEventArgs"; }

        explicit ApplicationViewConsolidatedEventArgs(
            _In_ UINT32 Flags) noexcept : m_Flags(Flags)
        {
        }

        STDMETHODIMP
        get_IsUserInitiated(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = (m_Flags & AcConsolidatedByUser) != 0;
            return S_OK;
        }

        STDMETHODIMP
        get_IsAppInitiated(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = (m_Flags & AcConsolidatedByApp) != 0;
            return S_OK;
        }

    private:
        UINT32 m_Flags;
    };

    class RectIterator final : public rt::Object<RectIterator, vm::IRectIterator>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.Collections.IIterator`1<Windows.Foundation.Rect>"; }

        RectIterator(
            _In_ IInspectable *Owner,
            _In_ const std::vector<wf::Rect> *Items) noexcept : m_Owner(Owner), m_Items(Items)
        {
        }

        STDMETHODIMP
        get_Current(
            wf::Rect *Current) override
        {
            if (!Current)
                return E_POINTER;
            if (m_Index >= m_Items->size())
                return E_BOUNDS;
            *Current = (*m_Items)[m_Index];
            return S_OK;
        }

        STDMETHODIMP
        get_HasCurrent(
            boolean *HasCurrent) override
        {
            if (!HasCurrent)
                return E_POINTER;
            *HasCurrent = m_Index < m_Items->size();
            return S_OK;
        }

        STDMETHODIMP
        MoveNext(
            boolean *HasCurrent) override
        {
            if (!HasCurrent)
                return E_POINTER;
            if (m_Index < m_Items->size())
                m_Index += 1;
            *HasCurrent = m_Index < m_Items->size();
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            UINT32 Capacity,
            wf::Rect *Items,
            UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            UINT32 Copied = 0;
            while (Copied < Capacity && m_Index < m_Items->size())
            {
                Items[Copied] = (*m_Items)[m_Index];
                Copied += 1;
                m_Index += 1;
            }
            *Actual = Copied;
            return S_OK;
        }

    private:
        rt::ComPtr<IInspectable> m_Owner;
        const std::vector<wf::Rect> *m_Items;
        size_t m_Index = 0;
    };

    /* A read-only list of rectangles */
    class RectVectorView final : public rt::Object<RectVectorView, vm::IRectVectorView, vm::IRectIterable>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.Collections.IVectorView`1<Windows.Foundation.Rect>"; }

        STDMETHODIMP
        GetAt(
            UINT32 Index,
            wf::Rect *Item) override
        {
            if (!Item)
                return E_POINTER;
            if (Index >= m_Items.size())
                return E_BOUNDS;
            *Item = m_Items[Index];
            return S_OK;
        }

        STDMETHODIMP
        get_Size(
            UINT32 *Size) override
        {
            if (!Size)
                return E_POINTER;
            *Size = static_cast<UINT32>(m_Items.size());
            return S_OK;
        }

        STDMETHODIMP
        IndexOf(
            wf::Rect Value,
            UINT32 *Index,
            boolean *Found) override
        {
            if (!Index || !Found)
                return E_POINTER;
            *Index = 0;
            *Found = FALSE;
            for (UINT32 Position = 0; Position < m_Items.size(); Position += 1)
            {
                const wf::Rect &Item = m_Items[Position];
                if (Item.X == Value.X && Item.Y == Value.Y && Item.Width == Value.Width && Item.Height == Value.Height)
                {
                    *Index = Position;
                    *Found = TRUE;
                    break;
                }
            }
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            UINT32 StartIndex,
            UINT32 Capacity,
            wf::Rect *Items,
            UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            *Actual = 0;
            if (StartIndex > m_Items.size())
                return E_BOUNDS;
            UINT32 Copied = 0;
            while (Copied < Capacity && StartIndex + Copied < m_Items.size())
            {
                Items[Copied] = m_Items[StartIndex + Copied];
                Copied += 1;
            }
            *Actual = Copied;
            return S_OK;
        }

        STDMETHODIMP
        First(
            vm::IRectIterator **First) override
        {
            if (!First)
                return E_POINTER;
            return rt::MakeAs<vm::IRectIterator>(new (std::nothrow) RectIterator(Identity(), &m_Items), First);
        }

    private:
        std::vector<wf::Rect> m_Items;
    };

    using SizeChangedHandler = wf::ITypedEventHandler<wuc::CoreWindow *, wuc::WindowSizeChangedEventArgs *>;
    using ClosedHandler = wf::ITypedEventHandler<wuc::CoreWindow *, wuc::CoreWindowEventArgs *>;

    /* Settings the statics keep for the process */
    struct LaunchPreferences
    {
        std::mutex Lock;
        vm::ApplicationViewWindowingMode Mode = vm::WindowingAuto;
        wf::Size Size{};
    };

    LaunchPreferences &
    AcLaunchPreferences() noexcept
    {
        static LaunchPreferences Preferences;
        return Preferences;
    }
}

HRESULT
AcCurrentCoreWindow(
    _Out_ rt::ComPtr<wuc::ICoreWindow> &Window,
    _Out_ HWND *Handle) noexcept
{
    rt::ComPtr<wuc::ICoreWindowStatic> Statics;
    rt::ComPtr<ICoreWindowInterop> Interop;

    Window.Reset();
    *Handle = nullptr;
    HRESULT Status = RoGetActivationFactory(rt::StringReference(L"Windows.UI.Core.CoreWindow").Get(), __uuidof(wuc::ICoreWindowStatic),
                                            Statics.PutVoid());
    if (SUCCEEDED(Status))
        Status = Statics->GetForCurrentThread(Window.Put());
    if (SUCCEEDED(Status) && !Window)
        Status = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    if (SUCCEEDED(Status))
        Status = Window.As(Interop);
    if (SUCCEEDED(Status))
        Status = Interop->get_WindowHandle(Handle);
    if (FAILED(Status))
        Window.Reset();
    return Status;
}

/* There is no UI context information to tell a trusted host apart, so any host bridge owner counts */
bool
AcIsHostedWindow(
    _In_ HWND Window) noexcept
{
    WCHAR Class[260];

    for (HWND Current = Window; Current; Current = GetWindow(Current, GW_OWNER))
    {
        if (GetClassNameW(Current, Class, ARRAYSIZE(Class)) > 0 &&
            CompareStringOrdinal(Class, -1, L"ApplicationHostBridgeWindow", -1, TRUE) == CSTR_EQUAL)
        {
            return true;
        }
    }
    return false;
}

namespace
{
    class ApplicationView final
        : public rt::Object<ApplicationView, vm::IApplicationView7, vm::IApplicationView, vm::IApplicationView2, vm::IApplicationView3, vm::IApplicationView4,
                            vm::IApplicationView9, vm::IApplicationViewWithContext, vm::IApplicationView10>
    {
    public:
        static constexpr ULONG WeakReferenceSlot = 1;
        static const wchar_t *ClassName() { return L"Windows.UI.ViewManagement.ApplicationView"; }

        HRESULT
        Initialize() noexcept
        {
            HRESULT Status = AcCurrentCoreWindow(m_CoreWindow, &m_Window);
            if (FAILED(Status))
                return Status;
            m_TitleBar = rt::Make<ApplicationViewTitleBar>();
            if (!m_TitleBar)
                return E_OUTOFMEMORY;
            return m_TitleBar->Initialize(m_Window);
        }

        void
        FinalRelease() noexcept
        {
            std::scoped_lock Guard(m_Lock);
            if (m_CoreWindow && m_SizeToken.value)
                m_CoreWindow->remove_SizeChanged(m_SizeToken);
            if (m_CoreWindow && m_ClosedToken.value)
                m_CoreWindow->remove_Closed(m_ClosedToken);
        }

        /* IApplicationView7 */
        STDMETHODIMP
        get_PersistedStateId(
            HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Guard(m_Lock);
            return m_PersistedStateId.CopyTo(Value);
        }

        STDMETHODIMP
        put_PersistedStateId(
            HSTRING Value) override
        {
            std::scoped_lock Guard(m_Lock);
            return m_PersistedStateId.Duplicate(Value);
        }

        /* IApplicationView */
        STDMETHODIMP
        get_Orientation(
            vm::ApplicationViewOrientation *Value) override
        {
            wf::Rect Bounds{};

            if (!Value)
                return E_POINTER;
            *Value = vm::OrientationLandscape;
            HRESULT Status = m_CoreWindow->get_Bounds(&Bounds);
            if (SUCCEEDED(Status) && Bounds.Width < Bounds.Height)
                *Value = vm::OrientationPortrait;
            return Status;
        }

        STDMETHODIMP
        get_AdjacentToLeftDisplayEdge(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = (AdjacentEdges() & EdgeLeft) != 0;
            return S_OK;
        }

        STDMETHODIMP
        get_AdjacentToRightDisplayEdge(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = (AdjacentEdges() & EdgeRight) != 0;
            return S_OK;
        }

        STDMETHODIMP
        get_IsFullScreen(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = AdjacentEdges() == (EdgeLeft | EdgeRight);
            return S_OK;
        }

        STDMETHODIMP
        get_IsOnLockScreen(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = FALSE;
            return S_OK;
        }

        STDMETHODIMP
        get_IsScreenCaptureEnabled(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_ScreenCapture.load();
            return S_OK;
        }

        STDMETHODIMP
        put_IsScreenCaptureEnabled(
            boolean Value) override
        {
            m_ScreenCapture.store(Value != FALSE);
            return S_OK;
        }

        STDMETHODIMP
        put_Title(
            HSTRING Value) override
        {
            PCWSTR Title = WindowsGetStringRawBuffer(Value, nullptr);
            bool Changed = false;

            const HRESULT Status = AcSetTitleProperty(m_Window, Title, &Changed);
            if (SUCCEEDED(Status) && Changed)
                AcApplyCaption(m_Window, Title);
            return S_OK;
        }

        STDMETHODIMP
        get_Title(
            HSTRING *Value) override
        {
            TitleSearch Search{};

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (FAILED(AcFindTitleProperty(m_Window, Search)))
                return WindowsCreateString(L"", 0, Value);
            PCWSTR Title = Search.Name + Search.PrefixChars;
            return WindowsCreateString(Title, static_cast<UINT32>(wcslen(Title)), Value);
        }

        STDMETHODIMP
        get_Id(
            INT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = ~static_cast<INT32>(reinterpret_cast<ULONG_PTR>(m_Window));
            return S_OK;
        }

        STDMETHODIMP
        add_Consolidated(
            vm::IViewConsolidatedHandler *Handler,
            EventRegistrationToken *Token) override
        {
            if (!Handler)
                return E_INVALIDARG;
            HRESULT Status = m_Consolidated.Add(Handler, Token);
            if (SUCCEEDED(Status))
                Status = WatchClosed();
            return Status;
        }

        STDMETHODIMP
        remove_Consolidated(
            EventRegistrationToken Token) override
        {
            return m_Consolidated.Remove(Token);
        }

        /* IApplicationView2 */
        STDMETHODIMP
        get_SuppressSystemOverlays(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_SuppressOverlays.load();
            return S_OK;
        }

        STDMETHODIMP
        put_SuppressSystemOverlays(
            boolean Value) override
        {
            m_SuppressOverlays.store(Value != FALSE);
            return S_OK;
        }

        /* Nothing of the system covers a desktop window, so the visible bounds are the window's */
        STDMETHODIMP
        get_VisibleBounds(
            wf::Rect *Value) override
        {
            if (!Value)
                return E_POINTER;
            return m_CoreWindow->get_Bounds(Value);
        }

        STDMETHODIMP
        add_VisibleBoundsChanged(
            vm::IViewObjectHandler *Handler,
            EventRegistrationToken *Token) override
        {
            if (!Handler)
                return E_INVALIDARG;
            HRESULT Status = m_VisibleBoundsChanged.Add(Handler, Token);
            if (SUCCEEDED(Status))
                Status = WatchSize();
            return Status;
        }

        STDMETHODIMP
        remove_VisibleBoundsChanged(
            EventRegistrationToken Token) override
        {
            HRESULT Status = m_VisibleBoundsChanged.Remove(Token);
            std::scoped_lock Guard(m_Lock);
            if (m_VisibleBoundsChanged.Empty() && m_SizeToken.value)
            {
                m_CoreWindow->remove_SizeChanged(m_SizeToken);
                m_SizeToken.value = 0;
            }
            return Status;
        }

        STDMETHODIMP
        SetDesiredBoundsMode(
            vm::ApplicationViewBoundsMode Mode,
            boolean *Success) override
        {
            if (!Success)
                return E_POINTER;
            m_BoundsMode.store(Mode);
            *Success = TRUE;
            return S_OK;
        }

        STDMETHODIMP
        get_DesiredBoundsMode(
            vm::ApplicationViewBoundsMode *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_BoundsMode.load();
            return S_OK;
        }

        /* IApplicationView3 */
        STDMETHODIMP
        get_TitleBar(
            vm::IApplicationViewTitleBar **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_TitleBar.Get();
            if (*Value)
                (*Value)->AddRef();
            return S_OK;
        }

        STDMETHODIMP
        get_FullScreenSystemOverlayMode(
            vm::FullScreenSystemOverlayMode *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_OverlayMode.load();
            return S_OK;
        }

        STDMETHODIMP
        put_FullScreenSystemOverlayMode(
            vm::FullScreenSystemOverlayMode Value) override
        {
            m_OverlayMode.store(Value);
            return S_OK;
        }

        STDMETHODIMP
        get_IsFullScreenMode(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Guard(m_Lock);
            *Value = m_FullScreen;
            return S_OK;
        }

        /* The window drops its frame and covers the monitor it is on */
        STDMETHODIMP
        TryEnterFullScreenMode(
            boolean *Success) override
        {
            MONITORINFO Monitor{};

            if (!Success)
                return E_POINTER;
            *Success = FALSE;
            std::scoped_lock Guard(m_Lock);
            if (m_FullScreen)
            {
                *Success = TRUE;
                return S_OK;
            }
            Monitor.cbSize = sizeof(Monitor);
            m_SavedPlacement.length = sizeof(m_SavedPlacement);
            if (!GetMonitorInfoW(MonitorFromWindow(m_Window, MONITOR_DEFAULTTONEAREST), &Monitor) ||
                !GetWindowPlacement(m_Window, &m_SavedPlacement))
            {
                return S_OK;
            }
            m_SavedStyle = GetWindowLongPtrW(m_Window, GWL_STYLE);
            SetWindowLongPtrW(m_Window, GWL_STYLE, m_SavedStyle & ~static_cast<LONG_PTR>(WS_OVERLAPPEDWINDOW));
            const RECT &Area = Monitor.rcMonitor;
            if (!SetWindowPos(m_Window, HWND_TOP, Area.left, Area.top, Area.right - Area.left, Area.bottom - Area.top,
                              SWP_FRAMECHANGED | SWP_NOOWNERZORDER))
            {
                SetWindowLongPtrW(m_Window, GWL_STYLE, m_SavedStyle);
                return S_OK;
            }
            m_FullScreen = true;
            *Success = TRUE;
            return S_OK;
        }

        STDMETHODIMP
        ExitFullScreenMode() override
        {
            std::scoped_lock Guard(m_Lock);
            if (!m_FullScreen)
                return S_OK;
            m_FullScreen = false;
            SetWindowLongPtrW(m_Window, GWL_STYLE, m_SavedStyle);
            SetWindowPlacement(m_Window, &m_SavedPlacement);
            SetWindowPos(m_Window, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
            return S_OK;
        }

        STDMETHODIMP
        ShowStandardSystemOverlays() override
        {
            return S_OK;
        }

        /* Value is the size of the view in DIPs; the frame is added around it */
        STDMETHODIMP
        TryResizeView(
            wf::Size Value,
            boolean *Success) override
        {
            if (!Success)
                return E_POINTER;
            *Success = FALSE;
            if (IsZoomed(m_Window) || IsIconic(m_Window))
                return S_OK;
            {
                std::scoped_lock Guard(m_Lock);
                if (m_FullScreen)
                    return S_OK;
            }

            const float Scale = static_cast<float>(DpiOfWindow()) / USER_DEFAULT_SCREEN_DPI;
            const LONG Width = static_cast<LONG>(Value.Width * Scale + 0.5f);
            const LONG Height = static_cast<LONG>(Value.Height * Scale + 0.5f);
            if (Width < m_MinWidth.load() || Height < m_MinHeight.load())
                return S_OK;

            RECT Frame = { 0, 0, Width, Height };
            const DWORD Style = static_cast<DWORD>(GetWindowLongPtrW(m_Window, GWL_STYLE));
            const DWORD ExStyle = static_cast<DWORD>(GetWindowLongPtrW(m_Window, GWL_EXSTYLE));
            AdjustWindowRectEx(&Frame, Style, FALSE, ExStyle);
            *Success = SetWindowPos(m_Window, nullptr, 0, 0, Frame.right - Frame.left, Frame.bottom - Frame.top,
                                    SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER) != FALSE;
            return S_OK;
        }

        STDMETHODIMP
        SetPreferredMinSize(
            wf::Size MinSize) override
        {
            const float Scale = static_cast<float>(DpiOfWindow()) / USER_DEFAULT_SCREEN_DPI;
            m_MinWidth.store(static_cast<LONG>(MinSize.Width * Scale + 0.5f));
            m_MinHeight.store(static_cast<LONG>(MinSize.Height * Scale + 0.5f));
            return S_OK;
        }

        /* IApplicationView4: the compact overlay mode needs the shell, so only the default mode exists */
        STDMETHODIMP
        get_ViewMode(
            vm::ApplicationViewMode *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = vm::ViewModeDefault;
            return S_OK;
        }

        STDMETHODIMP
        IsViewModeSupported(
            vm::ApplicationViewMode Mode,
            boolean *Supported) override
        {
            UNREFERENCED_PARAMETER(Mode);

            if (!Supported)
                return E_POINTER;
            *Supported = FALSE;
            return S_OK;
        }

        STDMETHODIMP
        TryEnterViewModeAsync(
            vm::ApplicationViewMode Mode,
            wf::IAsyncOperation<bool> **Operation) override
        {
            return TryEnterViewModeWithPreferencesAsync(Mode, nullptr, Operation);
        }

        STDMETHODIMP
        TryEnterViewModeWithPreferencesAsync(
            vm::ApplicationViewMode Mode,
            vm::IViewModePreferences *Preferences,
            wf::IAsyncOperation<bool> **Operation) override
        {
            rt::ComPtr<vm::IViewModePreferences> Used(Preferences);

            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            if (!Used)
            {
                rt::ComPtr<vm::IViewModePreferencesStatics> Statics;
                HRESULT Status = RoGetActivationFactory(rt::StringReference(L"Windows.UI.ViewManagement.ViewModePreferences").Get(),
                                                        __uuidof(vm::IViewModePreferencesStatics), Statics.PutVoid());
                if (SUCCEEDED(Status))
                    Status = Statics->CreateDefault(Mode, Used.Put());
                if (FAILED(Status))
                    return Status;
            }
            return AcCompletedBool(false, Operation);
        }

        /* Closing the window is what consolidating the last view of a desktop application does */
        STDMETHODIMP
        TryConsolidateAsync(
            wf::IAsyncOperation<bool> **Operation) override
        {
            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            m_AppConsolidating.store(true);
            const bool Posted = PostMessageW(m_Window, WM_CLOSE, 0, 0) != FALSE;
            if (!Posted)
                m_AppConsolidating.store(false);
            return AcCompletedBool(Posted, Operation);
        }

        /* IApplicationView9: windowing environments come from Windows.UI.WindowManagement */
        STDMETHODIMP
        get_WindowingEnvironment(
            IInspectable **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            return WindowManagementMissing(L"Windows.UI.WindowManagement.WindowingEnvironment");
        }

        STDMETHODIMP
        GetDisplayRegions(
            IInspectable **Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            return WindowManagementMissing(L"Windows.UI.WindowManagement.DisplayRegion");
        }

        /* IApplicationViewWithContext */
        STDMETHODIMP
        get_UIContext(
            IInspectable **Value) override
        {
            rt::ComPtr<wuc::ICoreWindowWithContext> Context;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            HRESULT Status = m_CoreWindow.As(Context);
            if (SUCCEEDED(Status))
                Status = Context->get_UIContext(reinterpret_cast<ABI::Windows::UI::IUIContext **>(Value));
            return Status;
        }

        /* IApplicationView10 */
        STDMETHODIMP
        get_WindowId(
            vm::WindowId *Value) override
        {
            INT32 Id = 0;

            if (!Value)
                return E_POINTER;
            HRESULT Status = get_Id(&Id);
            if (SUCCEEDED(Status))
                Value->Value = static_cast<UINT64>(static_cast<INT64>(Id));
            return Status;
        }

        /* Only a view spread over several displays has spanning rectangles */
        STDMETHODIMP
        GetSpanningRects(
            vm::IRectVectorView **Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            return rt::MakeAs<vm::IRectVectorView>(new (std::nothrow) RectVectorView(), Result);
        }

    private:
        enum : UINT
        {
            EdgeLeft = 0x1,
            EdgeRight = 0x2
        };

        UINT
        AdjacentEdges() noexcept
        {
            MONITORINFO Monitor{};
            RECT Window{};
            UINT Edges = 0;

            Monitor.cbSize = sizeof(Monitor);
            if (!GetWindowRect(m_Window, &Window) || !GetMonitorInfoW(MonitorFromWindow(m_Window, MONITOR_DEFAULTTONEAREST), &Monitor))
                return 0;
            const RECT &Area = IsZoomed(m_Window) ? Monitor.rcWork : Monitor.rcMonitor;
            if (Window.left <= Area.left || IsZoomed(m_Window))
                Edges |= EdgeLeft;
            if (Window.right >= Area.right || IsZoomed(m_Window))
                Edges |= EdgeRight;
            return Edges;
        }

        UINT
        DpiOfWindow() noexcept
        {
            UINT Dpi = USER_DEFAULT_SCREEN_DPI;
            if (HDC Screen = GetDC(nullptr))
            {
                Dpi = static_cast<UINT>(GetDeviceCaps(Screen, LOGPIXELSX));
                ReleaseDC(nullptr, Screen);
            }
            return Dpi ? Dpi : USER_DEFAULT_SCREEN_DPI;
        }

        static HRESULT
        WindowManagementMissing(
            _In_ PCWSTR ClassId) noexcept
        {
            rt::ComPtr<IActivationFactory> Factory;
            const HRESULT Status = RoGetActivationFactory(rt::StringReference(ClassId).Get(), __uuidof(IActivationFactory), Factory.PutVoid());
            return FAILED(Status) ? Status : E_NOTIMPL;
        }

        HRESULT
        WeakSelf(
            _Out_ rt::ComPtr<IWeakReference> &Weak) noexcept
        {
            return GetWeakReference(Weak.Put());
        }

        /* Size changes of the CoreWindow are the visible bounds changes, watched while someone listens */
        HRESULT
        WatchSize() noexcept
        {
            rt::ComPtr<IWeakReference> Weak;

            std::scoped_lock Guard(m_Lock);
            if (m_SizeToken.value)
                return S_OK;
            HRESULT Status = WeakSelf(Weak);
            if (FAILED(Status))
                return Status;
            auto Handler = AcMakeHandler<SizeChangedHandler>(
                [Weak](auto, auto) -> HRESULT
                {
                    rt::ComPtr<vm::IApplicationView> View;
                    if (SUCCEEDED(Weak->Resolve(__uuidof(vm::IApplicationView), reinterpret_cast<IInspectable **>(View.Put()))) && View)
                        static_cast<ApplicationView *>(View.Get())->m_VisibleBoundsChanged.Invoke(View.Get(), static_cast<IInspectable *>(nullptr));
                    return S_OK;
                });
            if (!Handler)
                return E_OUTOFMEMORY;
            return m_CoreWindow->add_SizeChanged(Handler.Get(), &m_SizeToken);
        }

        HRESULT
        WatchClosed() noexcept
        {
            rt::ComPtr<IWeakReference> Weak;

            std::scoped_lock Guard(m_Lock);
            if (m_ClosedToken.value)
                return S_OK;
            HRESULT Status = WeakSelf(Weak);
            if (FAILED(Status))
                return Status;
            auto Handler = AcMakeHandler<ClosedHandler>(
                [Weak](auto, auto) -> HRESULT
                {
                    rt::ComPtr<vm::IApplicationView> View;
                    if (SUCCEEDED(Weak->Resolve(__uuidof(vm::IApplicationView), reinterpret_cast<IInspectable **>(View.Put()))) && View)
                        static_cast<ApplicationView *>(View.Get())->RaiseConsolidated();
                    return S_OK;
                });
            if (!Handler)
                return E_OUTOFMEMORY;
            return m_CoreWindow->add_Closed(Handler.Get(), &m_ClosedToken);
        }

        void
        RaiseConsolidated() noexcept
        {
            const UINT32 Flags = m_AppConsolidating.exchange(false) ? AcConsolidatedByApp : AcConsolidatedByUser;
            rt::ComPtr<vm::IApplicationViewConsolidatedEventArgs> Args =
                rt::Adopt<vm::IApplicationViewConsolidatedEventArgs>(new (std::nothrow) ApplicationViewConsolidatedEventArgs(Flags));
            if (Args)
                m_Consolidated.Invoke(static_cast<vm::IApplicationView *>(this), Args.Get());
        }

        rt::ComPtr<wuc::ICoreWindow> m_CoreWindow;
        HWND m_Window = nullptr;
        rt::ComPtr<ApplicationViewTitleBar> m_TitleBar;

        std::mutex m_Lock;
        rt::String m_PersistedStateId;
        bool m_FullScreen = false;
        LONG_PTR m_SavedStyle = 0;
        WINDOWPLACEMENT m_SavedPlacement{};
        EventRegistrationToken m_SizeToken{};
        EventRegistrationToken m_ClosedToken{};

        std::atomic<bool> m_ScreenCapture{ true };
        std::atomic<bool> m_SuppressOverlays{ false };
        std::atomic<bool> m_AppConsolidating{ false };
        std::atomic<vm::ApplicationViewBoundsMode> m_BoundsMode{ vm::BoundsUseVisible };
        std::atomic<vm::FullScreenSystemOverlayMode> m_OverlayMode{ vm::OverlayStandard };
        std::atomic<LONG> m_MinWidth{ 0 };
        std::atomic<LONG> m_MinHeight{ 0 };

        rt::EventSource<vm::IViewConsolidatedHandler> m_Consolidated;
        rt::EventSource<vm::IViewObjectHandler> m_VisibleBoundsChanged;
    };

    /* The CoreWindow of the calling thread for the statics, as the error Windows gives off a view thread */
    HRESULT
    AcViewWindowForStatics(
        _Out_ HWND *Window) noexcept
    {
        rt::ComPtr<wuc::ICoreWindow> CoreWindow;

        const HRESULT Status = AcCurrentCoreWindow(CoreWindow, Window);
        return Status == HRESULT_FROM_WIN32(ERROR_NOT_FOUND) ? RPC_E_WRONG_THREAD : Status;
    }

    class ApplicationViewStatics final
        : public rt::ActivationFactory<ApplicationViewStatics, vm::IApplicationViewStatics, vm::IApplicationViewStatics2, vm::IApplicationViewStatics3,
                                       vm::IApplicationViewStatics4, vm::IApplicationViewInteropStatics, vm::IApplicationViewFullscreenStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.ViewManagement.ApplicationView"; }

        /* IApplicationViewStatics: the deprecated view state follows the shape of the window */
        STDMETHODIMP
        get_Value(
            INT32 *Value) override
        {
            rt::ComPtr<wuc::ICoreWindow> CoreWindow;
            HWND Window = nullptr;
            wf::Rect Bounds{};

            if (!Value)
                return E_POINTER;
            *Value = AcViewStateLandscape;
            HRESULT Status = AcCurrentCoreWindow(CoreWindow, &Window);
            if (SUCCEEDED(Status))
                Status = CoreWindow->get_Bounds(&Bounds);
            if (SUCCEEDED(Status) && Bounds.Width < Bounds.Height)
                *Value = AcViewStatePortrait;
            return Status;
        }

        STDMETHODIMP
        TryUnsnap(
            boolean *Success) override
        {
            if (!Success)
                return E_POINTER;
            *Success = FALSE;
            return S_OK;
        }

        /* IApplicationViewStatics2: one view per window, kept as a service of the window */
        STDMETHODIMP
        GetForCurrentView(
            vm::IApplicationView **Current) override
        {
            rt::ComPtr<wuc::ICoreWindow> CoreWindow;
            HWND Window = nullptr;

            if (!Current)
                return E_POINTER;
            *Current = nullptr;
            HRESULT Status = AcCurrentCoreWindow(CoreWindow, &Window);
            if (FAILED(Status))
                return Status;
            if (AcIsHostedWindow(Window))
            {
                RoOriginateError(E_UNEXPECTED, nullptr);
                return E_UNEXPECTED;
            }

            Status = CoreQueryWindowService(Window, __uuidof(vm::IApplicationView), __uuidof(vm::IApplicationView), reinterpret_cast<void **>(Current));
            if (SUCCEEDED(Status))
                return Status;

            rt::ComPtr<ApplicationView> View = rt::Make<ApplicationView>();
            if (!View)
                return E_OUTOFMEMORY;
            Status = View->Initialize();
            if (SUCCEEDED(Status))
                Status = CoreRegisterWindowService(Window, __uuidof(vm::IApplicationView), static_cast<vm::IApplicationView *>(View.Get()));
            if (FAILED(Status))
                return Status;
            *Current = static_cast<vm::IApplicationView *>(View.Detach());
            return S_OK;
        }

        STDMETHODIMP
        get_TerminateAppOnFinalViewClose(
            boolean *Value) override
        {
            HWND Window = nullptr;

            if (!Value)
                return E_POINTER;
            *Value = FALSE;
            const HRESULT Status = AcViewWindowForStatics(&Window);
            if (FAILED(Status))
                return Status;
            *Value = GetPropW(Window, AcTerminateOnCloseProperty) != nullptr;
            return S_OK;
        }

        STDMETHODIMP
        put_TerminateAppOnFinalViewClose(
            boolean Value) override
        {
            HWND Window = nullptr;

            const HRESULT Status = AcViewWindowForStatics(&Window);
            if (FAILED(Status))
                return Status;
            if (!Value)
            {
                RemovePropW(Window, AcTerminateOnCloseProperty);
                return S_OK;
            }
            if (!SetPropW(Window, AcTerminateOnCloseProperty, reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(1))))
                return HRESULT_FROM_WIN32(GetLastError());
            return S_OK;
        }

        /* IApplicationViewStatics3: kept for the process; ReactOS has no positioner to persist them */
        STDMETHODIMP
        get_PreferredLaunchWindowingMode(
            vm::ApplicationViewWindowingMode *Value) override
        {
            if (!Value)
                return E_POINTER;
            LaunchPreferences &Preferences = AcLaunchPreferences();
            std::scoped_lock Guard(Preferences.Lock);
            *Value = Preferences.Mode;
            return S_OK;
        }

        STDMETHODIMP
        put_PreferredLaunchWindowingMode(
            vm::ApplicationViewWindowingMode Value) override
        {
            LaunchPreferences &Preferences = AcLaunchPreferences();
            std::scoped_lock Guard(Preferences.Lock);
            Preferences.Mode = Value;
            return S_OK;
        }

        STDMETHODIMP
        get_PreferredLaunchViewSize(
            wf::Size *Value) override
        {
            if (!Value)
                return E_POINTER;
            LaunchPreferences &Preferences = AcLaunchPreferences();
            std::scoped_lock Guard(Preferences.Lock);
            *Value = Preferences.Size;
            return S_OK;
        }

        STDMETHODIMP
        put_PreferredLaunchViewSize(
            wf::Size Value) override
        {
            LaunchPreferences &Preferences = AcLaunchPreferences();
            std::scoped_lock Guard(Preferences.Lock);
            Preferences.Size = Value;
            return S_OK;
        }

        /* IApplicationViewStatics4 */
        STDMETHODIMP
        ClearAllPersistedState() override
        {
            return S_OK;
        }

        STDMETHODIMP
        ClearPersistedState(
            HSTRING Key) override
        {
            return Key ? S_OK : E_INVALIDARG;
        }

        /* IApplicationViewInteropStatics */
        STDMETHODIMP
        GetApplicationViewIdForWindow(
            wuc::ICoreWindow *Window,
            INT32 *Id) override
        {
            rt::ComPtr<ICoreWindowInterop> Interop;
            HWND Handle = nullptr;

            if (!Id)
                return E_POINTER;
            *Id = 0;
            if (!Window)
                return E_INVALIDARG;
            HRESULT Status = Window->QueryInterface(__uuidof(ICoreWindowInterop), Interop.PutVoid());
            if (SUCCEEDED(Status))
                Status = Interop->get_WindowHandle(&Handle);
            if (SUCCEEDED(Status))
                *Id = ~static_cast<INT32>(reinterpret_cast<ULONG_PTR>(Handle));
            return Status;
        }

        /* IApplicationViewFullscreenStatics */
        STDMETHODIMP
        TryUnsnapToFullscreen(
            boolean *Success) override
        {
            if (!Success)
                return E_INVALIDARG;
            *Success = FALSE;
            return S_OK;
        }
    };
}

HRESULT
AcCreateApplicationViewFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::MakeAs<IActivationFactory>(new (std::nothrow) ApplicationViewStatics(), Factory);
}
