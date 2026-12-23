/*
 * PROJECT:     ReactOS Text Input Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Keyboard view state from the text input server, as CoreInputView occlusions and events
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "keyboardview.hpp"

#include <textinputserver.hpp>

namespace
{
    using OcclusionIterator = wfc::IIterator<wuvc::CoreInputViewOcclusion *>;
    using OcclusionIterable = wfc::IIterable<wuvc::CoreInputViewOcclusion *>;

    constexpr UINT CtiKeyboardChangeMessage = WM_APP + 0x4B;
    constexpr PCWSTR CtiKeyboardWindowClass = L"ReactOS.CoreInputView.Keyboard";

    /* WPARAM bits of a posted keyboard change */
    constexpr WPARAM CtiChangeShowing = 0x1;
    constexpr WPARAM CtiChangeHiding = 0x2;
    constexpr WPARAM CtiChangeOcclusions = 0x4;
    constexpr WPARAM CtiChangeKinds = 0x8;

    class CtiOcclusion final : public rt::Object<CtiOcclusion, wuvc::ICoreInputViewOcclusion>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.ViewManagement.Core.CoreInputViewOcclusion"; }

        CtiOcclusion(
            _In_ const wf::Rect &Rect,
            _In_ wuvc::CoreInputViewOcclusionKind Kind) noexcept : m_Rect(Rect), m_Kind(Kind)
        {
        }

        STDMETHODIMP
        get_OccludingRect(
            _Out_ wf::Rect *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Rect;
            return S_OK;
        }

        STDMETHODIMP
        get_OcclusionKind(
            _Out_ wuvc::CoreInputViewOcclusionKind *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Kind;
            return S_OK;
        }

    private:
        wf::Rect m_Rect;
        wuvc::CoreInputViewOcclusionKind m_Kind;
    };

    using OcclusionItems = std::vector<rt::ComPtr<wuvc::ICoreInputViewOcclusion>>;

    class CtiOcclusionIterator final : public rt::Object<CtiOcclusionIterator, OcclusionIterator>
    {
    public:
        static constexpr std::wstring_view ClassName()
        {
            return L"Windows.Foundation.Collections.IIterator`1<Windows.UI.ViewManagement.Core.CoreInputViewOcclusion>";
        }

        /* The items belong to Owner, which the iterator keeps alive */
        CtiOcclusionIterator(
            _In_ IUnknown *Owner,
            _In_ const OcclusionItems &Items) noexcept : m_Owner(Owner), m_Items(Items)
        {
        }

        STDMETHODIMP
        get_Current(
            _Outptr_ wuvc::ICoreInputViewOcclusion **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (m_Position >= m_Items.size())
                return E_BOUNDS;
            return m_Items[m_Position].CopyTo(Value);
        }

        STDMETHODIMP
        get_HasCurrent(
            _Out_ boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Position < m_Items.size();
            return S_OK;
        }

        STDMETHODIMP
        MoveNext(
            _Out_ boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            if (m_Position < m_Items.size())
                m_Position += 1;
            *Value = m_Position < m_Items.size();
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            _In_ UINT32 Capacity,
            _Out_writes_to_(Capacity, *Actual) wuvc::ICoreInputViewOcclusion **Items,
            _Out_ UINT32 *Actual) override
        {
            UINT32 Copied = 0;

            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            for (; Copied < Capacity && m_Position < m_Items.size(); Copied++, m_Position++)
                m_Items[m_Position].CopyTo(&Items[Copied]);
            *Actual = Copied;
            return S_OK;
        }

    private:
        rt::ComPtr<IUnknown> m_Owner;
        const OcclusionItems &m_Items;
        size_t m_Position = 0;
    };

    class CtiOcclusionView final : public rt::Object<CtiOcclusionView, wuvc::OcclusionView, OcclusionIterable>
    {
    public:
        static constexpr std::wstring_view ClassName()
        {
            return L"Windows.Foundation.Collections.IVectorView`1<Windows.UI.ViewManagement.Core.CoreInputViewOcclusion>";
        }

        HRESULT
        Append(
            _In_ const wf::Rect &Rect,
            _In_ wuvc::CoreInputViewOcclusionKind Kind)
        {
            rt::ComPtr<wuvc::ICoreInputViewOcclusion> Item;

            Item.Attach(new (std::nothrow) CtiOcclusion(Rect, Kind));
            if (!Item)
                return E_OUTOFMEMORY;
            try
            {
                m_Items.push_back(std::move(Item));
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        STDMETHODIMP
        GetAt(
            _In_ UINT32 Index,
            _Outptr_ wuvc::ICoreInputViewOcclusion **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (Index >= m_Items.size())
                return E_BOUNDS;
            return m_Items[Index].CopyTo(Value);
        }

        STDMETHODIMP
        get_Size(
            _Out_ UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = static_cast<UINT32>(m_Items.size());
            return S_OK;
        }

        STDMETHODIMP
        IndexOf(
            _In_opt_ wuvc::ICoreInputViewOcclusion *Element,
            _Out_ UINT32 *Index,
            _Out_ boolean *Found) override
        {
            if (!Index || !Found)
                return E_POINTER;
            *Index = 0;
            *Found = FALSE;
            for (UINT32 Position = 0; Position < m_Items.size(); Position++)
            {
                if (m_Items[Position].Get() != Element)
                    continue;
                *Index = Position;
                *Found = TRUE;
                break;
            }
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            _In_ UINT32 Start,
            _In_ UINT32 Capacity,
            _Out_writes_to_(Capacity, *Actual) wuvc::ICoreInputViewOcclusion **Items,
            _Out_ UINT32 *Actual) override
        {
            UINT32 Copied = 0;

            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            *Actual = 0;
            if (Start > m_Items.size())
                return E_BOUNDS;
            for (size_t Position = Start; Position < m_Items.size() && Copied < Capacity; Position++)
                m_Items[Position].CopyTo(&Items[Copied++]);
            *Actual = Copied;
            return S_OK;
        }

        STDMETHODIMP
        First(
            _Outptr_ OcclusionIterator **Value) override
        {
            return rt::MakeAs<OcclusionIterator>(new (std::nothrow) CtiOcclusionIterator(Identity(), m_Items), Value);
        }

    private:
        OcclusionItems m_Items;
    };

    class CtiOcclusionsChangedArgs final : public rt::Object<CtiOcclusionsChangedArgs, wuvc::ICoreInputViewOcclusionsChangedEventArgs>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.ViewManagement.Core.CoreInputViewOcclusionsChangedEventArgs"; }

        explicit CtiOcclusionsChangedArgs(
            _In_opt_ wuvc::OcclusionView *Occlusions) noexcept : m_Occlusions(Occlusions)
        {
        }

        STDMETHODIMP
        get_Occlusions(
            _Outptr_result_maybenull_ wuvc::OcclusionView **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Occlusions.Get();
            if (*Value)
                (*Value)->AddRef();
            return S_OK;
        }

        STDMETHODIMP
        get_Handled(
            _Out_ boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Handled;
            return S_OK;
        }

        STDMETHODIMP
        put_Handled(
            _In_ boolean Value) override
        {
            m_Handled = Value;
            return S_OK;
        }

    private:
        rt::ComPtr<wuvc::OcclusionView> m_Occlusions;
        boolean m_Handled = FALSE;
    };

    /* The keyboard is already on screen or gone by the time the view hears of it, so neither can be canceled */
    template <class Derived, class Interface>
    class CtiTransitionArgs : public rt::Object<Derived, Interface>
    {
    public:
        STDMETHODIMP
        TryCancel(
            _Out_ boolean *Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = FALSE;
            return S_OK;
        }
    };

    class CtiShowingArgs final : public CtiTransitionArgs<CtiShowingArgs, wuvc::ICoreInputViewShowingEventArgs>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.ViewManagement.Core.CoreInputViewShowingEventArgs"; }
    };

    class CtiHidingArgs final : public CtiTransitionArgs<CtiHidingArgs, wuvc::ICoreInputViewHidingEventArgs>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.ViewManagement.Core.CoreInputViewHidingEventArgs"; }
    };

    /* The last keyboard view the server published, as this desktop sees it */
    std::mutex CtiKeyboardLock;
    TIS_KEYBOARD_VIEW CtiKeyboard;
    WCHAR CtiKeyboardDesktop[ARRAYSIZE(CtiKeyboard.Desktop)];
    PVOID CtiKeyboardSubscription;
    BOOLEAN CtiKeyboardWatched;
    std::map<DWORD, HWND> *CtiKeyboardWindows;

    LRESULT
    CALLBACK
    CtiKeyboardWindowProc(
        _In_ HWND Window,
        _In_ UINT Message,
        _In_ WPARAM WParam,
        _In_ LPARAM LParam)
    {
        CTI_KEYBOARD_CHANGE Change;

        if (Message != CtiKeyboardChangeMessage)
            return DefWindowProcW(Window, Message, WParam, LParam);

        Change.Showing = (WParam & CtiChangeShowing) != 0;
        Change.Hiding = (WParam & CtiChangeHiding) != 0;
        Change.OcclusionsChanged = (WParam & CtiChangeOcclusions) != 0;
        Change.KindsChanged = (WParam & CtiChangeKinds) != 0;
        CtiDispatchKeyboardChange(Change);
        return 0;
    }

    /* A view published for another desktop leaves this one unoccluded */
    VOID
    CtiKeyboardNormalize(
        _Inout_ TIS_KEYBOARD_VIEW *View)
    {
        View->Desktop[ARRAYSIZE(View->Desktop) - 1] = L'\0';
        if (View->Count > TisMaximumOcclusions)
            View->Count = TisMaximumOcclusions;
        if (lstrcmpW(View->Desktop, CtiKeyboardDesktop) != 0)
        {
            View->Visible = 0;
            View->Count = 0;
        }
        if (!View->Visible)
            View->Count = 0;
    }

    /* Takes the new view and tells each watching thread what changed; caller holds CtiKeyboardLock */
    VOID
    CtiKeyboardUpdate(
        _In_ const TIS_KEYBOARD_VIEW &View)
    {
        WPARAM Flags = 0;

        if (!CtiKeyboard.Visible && View.Visible)
            Flags |= CtiChangeShowing;
        if (CtiKeyboard.Visible && !View.Visible)
            Flags |= CtiChangeHiding;
        if (CtiKeyboard.Count != View.Count ||
            memcmp(CtiKeyboard.Occlusions, View.Occlusions, View.Count * sizeof(*View.Occlusions)) != 0)
        {
            Flags |= CtiChangeOcclusions;
        }
        if (CtiKeyboard.SupportedKinds != View.SupportedKinds)
            Flags |= CtiChangeKinds;
        CtiKeyboard = View;

        if (!Flags || !CtiKeyboardWindows)
            return;

        for (auto Where = CtiKeyboardWindows->begin(); Where != CtiKeyboardWindows->end();)
        {
            if (!PostMessageW(Where->second, CtiKeyboardChangeMessage, Flags, 0) && !IsWindow(Where->second))
                Where = CtiKeyboardWindows->erase(Where);
            else
                ++Where;
        }
    }

    /* Deliveries without data and ones of the wrong size are dropped */
    LONG
    NTAPI
    CtiKeyboardCallback(
        _In_ ULONG64 StateName,
        _In_ ULONG ChangeStamp,
        _In_opt_ PVOID TypeId,
        _In_opt_ PVOID Context,
        _In_reads_bytes_opt_(Length) const VOID *Buffer,
        _In_ ULONG Length)
    {
        TIS_KEYBOARD_VIEW View;

        UNREFERENCED_PARAMETER(StateName);
        UNREFERENCED_PARAMETER(TypeId);
        UNREFERENCED_PARAMETER(Context);

        if (!ChangeStamp || !Buffer || Length != sizeof(View))
            return 0;

        CopyMemory(&View, Buffer, sizeof(View));
        CtiKeyboardNormalize(&View);

        std::scoped_lock Lock(CtiKeyboardLock);
        CtiKeyboardUpdate(View);
        return 0;
    }

    /* One message only window per thread with input views, so changes reach them on that thread */
    HWND
    CtiKeyboardThreadWindow(VOID)
    {
        static ATOM Class;
        HINSTANCE Instance = nullptr;
        WNDCLASSEXW WindowClass = {};

        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&CtiKeyboardWindowProc), &Instance);
        if (!Class)
        {
            WindowClass.cbSize = sizeof(WindowClass);
            WindowClass.lpfnWndProc = CtiKeyboardWindowProc;
            WindowClass.hInstance = Instance;
            WindowClass.lpszClassName = CtiKeyboardWindowClass;
            Class = RegisterClassExW(&WindowClass);
            if (!Class && GetLastError() == ERROR_CLASS_ALREADY_EXISTS)
                Class = 1;
            if (!Class)
                return nullptr;
        }
        return CreateWindowExW(0, CtiKeyboardWindowClass, nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, Instance, nullptr);
    }

    UINT
    CtiWindowDpi(
        _In_opt_ HWND Window)
    {
        using GetDpiForWindowFn = UINT(WINAPI *)(HWND);
        static const GetDpiForWindowFn GetDpi =
            reinterpret_cast<GetDpiForWindowFn>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
        UINT Dpi = 0;
        HDC Screen;

        if (Window && GetDpi)
            Dpi = GetDpi(Window);
        if (!Dpi)
        {
            Screen = GetDC(nullptr);
            if (Screen)
            {
                Dpi = static_cast<UINT>(GetDeviceCaps(Screen, LOGPIXELSY));
                ReleaseDC(nullptr, Screen);
            }
        }
        return Dpi ? Dpi : USER_DEFAULT_SCREEN_DPI;
    }
}

VOID
CtiWatchKeyboardView(VOID)
{
    const DWORD Thread = GetCurrentThreadId();
    TIS_KEYBOARD_VIEW View = {};
    ULONG Stamp = 0;
    ULONG Size = sizeof(View);

    std::scoped_lock Lock(CtiKeyboardLock);

    if (!CtiKeyboardWatched)
    {
        CtiKeyboardWatched = TRUE;
        TisDesktopUniqueName(L"", CtiKeyboardDesktop, ARRAYSIZE(CtiKeyboardDesktop));

        /* Start from what is published now, then follow changes */
        if (NtQueryWnfStateData(&TisKeyboardViewState, nullptr, nullptr, &Stamp, &View, &Size) >= 0 && Stamp &&
            Size == sizeof(View))
        {
            CtiKeyboardNormalize(&View);
            CtiKeyboard = View;
        }
        RtlSubscribeWnfStateChangeNotification(&CtiKeyboardSubscription, TisKeyboardViewState, Stamp, CtiKeyboardCallback,
                                               nullptr, nullptr, 0);
    }

    try
    {
        if (!CtiKeyboardWindows)
            CtiKeyboardWindows = new std::map<DWORD, HWND>();

        auto Where = CtiKeyboardWindows->find(Thread);
        if (Where != CtiKeyboardWindows->end() && IsWindow(Where->second))
            return;

        HWND Window = CtiKeyboardThreadWindow();
        if (Window)
            (*CtiKeyboardWindows)[Thread] = Window;
    }
    catch (...)
    {
    }
}

HRESULT
CtiKeyboardOcclusions(
    _In_opt_ HWND Window,
    _Outptr_result_maybenull_ wuvc::OcclusionView **Result)
{
    TIS_KEYBOARD_VIEW View;
    POINT Origin = {};
    FLOAT Scale;
    HRESULT Status;

    if (!Result)
        return E_POINTER;
    *Result = nullptr;

    {
        std::scoped_lock Lock(CtiKeyboardLock);
        View = CtiKeyboard;
    }
    if (!View.Visible || !View.Count)
        return S_OK;

    if (Window)
        ClientToScreen(Window, &Origin);
    Scale = 96.0f / static_cast<FLOAT>(CtiWindowDpi(Window));

    rt::ComPtr<CtiOcclusionView> Occlusions = rt::Make<CtiOcclusionView>();
    if (!Occlusions)
        return E_OUTOFMEMORY;

    for (ULONG Index = 0; Index < View.Count; Index++)
    {
        const TIS_OCCLUSION &Item = View.Occlusions[Index];
        wf::Rect Rect;

        Rect.X = (Item.X - static_cast<FLOAT>(Origin.x)) * Scale;
        Rect.Y = (Item.Y - static_cast<FLOAT>(Origin.y)) * Scale;
        Rect.Width = Item.Width * Scale;
        Rect.Height = Item.Height * Scale;
        Status = Occlusions->Append(Rect, static_cast<wuvc::CoreInputViewOcclusionKind>(Item.Kind));
        if (FAILED(Status))
            return Status;
    }

    *Result = Occlusions.Detach();
    return S_OK;
}

BOOLEAN
CtiKeyboardKindSupported(
    _In_ wuvc::CoreInputViewKind Kind)
{
    const ULONG Bit = static_cast<ULONG>(Kind);

    if (Bit >= 32)
        return FALSE;

    std::scoped_lock Lock(CtiKeyboardLock);
    return (CtiKeyboard.SupportedKinds & (1UL << Bit)) != 0;
}

HRESULT
CtiCreateOcclusionsChangedArgs(
    _In_opt_ wuvc::OcclusionView *Occlusions,
    _Outptr_ wuvc::ICoreInputViewOcclusionsChangedEventArgs **Args)
{
    return rt::MakeAs<wuvc::ICoreInputViewOcclusionsChangedEventArgs>(new (std::nothrow) CtiOcclusionsChangedArgs(Occlusions), Args);
}

HRESULT
CtiCreateShowingArgs(
    _Outptr_ wuvc::ICoreInputViewShowingEventArgs **Args)
{
    return rt::MakeAs<wuvc::ICoreInputViewShowingEventArgs>(new (std::nothrow) CtiShowingArgs(), Args);
}

HRESULT
CtiCreateHidingArgs(
    _Outptr_ wuvc::ICoreInputViewHidingEventArgs **Args)
{
    return rt::MakeAs<wuvc::ICoreInputViewHidingEventArgs>(new (std::nothrow) CtiHidingArgs(), Args);
}
