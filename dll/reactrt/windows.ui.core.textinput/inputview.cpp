/*
 * PROJECT:     ReactOS Text Input Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.UI.ViewManagement.Core.CoreInputView and CoreFrameworkInputView
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "textinput.hpp"
#include "keyboardview.hpp"

#include <strsafe.h>

extern "C"
LONG
NTAPI
RtlPublishWnfStateData(
    _In_ ULONG64 StateName,
    _In_opt_ const VOID *TypeId,
    _In_reads_bytes_opt_(Length) const VOID *Buffer,
    _In_ ULONG Length,
    _In_opt_ const VOID *ExplicitScope);

namespace
{
    /* Registrations for a delegate the input view only keeps, such as the private framework handler */
    template <class Delegate>
    class CtiHandlerList
    {
    public:
        HRESULT
        Add(
            _In_opt_ Delegate *Handler,
            _Out_ EventRegistrationToken *Token)
        {
            if (!Handler || !Token)
                return E_INVALIDARG;

            const __int64 Assigned = rt::NextEventToken.fetch_add(1);
            try
            {
                std::scoped_lock Lock(m_Lock);
                m_Entries.emplace_back(Assigned, rt::ComPtr<Delegate>(Handler));
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            Token->value = Assigned;
            return S_OK;
        }

        HRESULT
        Remove(
            _In_ EventRegistrationToken Token)
        {
            std::scoped_lock Lock(m_Lock);
            for (auto Where = m_Entries.begin(); Where != m_Entries.end(); ++Where)
            {
                if (Where->first == Token.value)
                {
                    m_Entries.erase(Where);
                    break;
                }
            }
            return S_OK;
        }

    private:
        std::mutex m_Lock;
        std::vector<std::pair<__int64, rt::ComPtr<Delegate>>> m_Entries;
    };

    /* WNF_TKBN_KEYBOARD_SET_VISIBLE_REQUESTED, read by the touch keyboard host */
    constexpr ULONG64 CtiKeyboardRequestState = 0x0F840539A3BCD035ULL;

    constexpr ULONG CtiKeyboardShow = 1;
    constexpr ULONG CtiKeyboardHide = 2;

    /* The request: show or hide, the keyboard kind to show, and the desktop it is for */
    struct CTI_KEYBOARD_REQUEST
    {
        ULONG Action;
        ULONG Kind;
        WCHAR Desktop[64];
    };
    static_assert(sizeof(CTI_KEYBOARD_REQUEST) == 136, "keyboard request layout");

    /* The thread's desktop name followed by the session, so hosts on other desktops ignore the request */
    VOID
    CtiDesktopUniqueName(
        _In_ PCWSTR Prefix,
        _Out_writes_(Capacity) PWSTR Name,
        _In_ ULONG Capacity)
    {
        WCHAR Desktop[MAX_PATH] = {};
        DWORD Session = 0;
        DWORD Needed = 0;

        HDESK Handle = GetThreadDesktop(GetCurrentThreadId());
        if (!ProcessIdToSessionId(GetCurrentProcessId(), &Session) || !Handle ||
            !GetUserObjectInformationW(Handle, UOI_NAME, Desktop, sizeof(Desktop) - sizeof(WCHAR), &Needed))
        {
            StringCchCopyW(Name, Capacity, Prefix);
            return;
        }
        StringCchPrintfW(Name, Capacity, L"%s%s%d", Prefix, Desktop, static_cast<INT>(Session));
    }

    /*
     * Without a touch keyboard host the request goes out to whoever listens for it, and counts as made
     * when this process owns keyboard focus.
     */
    BOOLEAN
    CtiAppHasFocus()
    {
        using KeyboardThreadFn = DWORD(WINAPI *)(VOID);
        static const KeyboardThreadFn KeyboardThread =
            reinterpret_cast<KeyboardThreadFn>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetKeyboardInputThreadId"));
        DWORD Process = 0;

        if (KeyboardThread)
        {
            const DWORD Thread = KeyboardThread();
            HANDLE Handle;

            if (!Thread)
                return FALSE;
            Handle = OpenThread(THREAD_QUERY_INFORMATION, FALSE, Thread);
            if (!Handle)
                return FALSE;
            Process = GetProcessIdOfThread(Handle);
            CloseHandle(Handle);
        }
        else
        {
            HWND Foreground = GetForegroundWindow();

            if (!Foreground)
                return FALSE;
            GetWindowThreadProcessId(Foreground, &Process);
        }
        return Process == GetCurrentProcessId();
    }

    class CtiFrameworkInputView final : public rt::Object<CtiFrameworkInputView, wuvc::ICoreFrameworkInputView>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.ViewManagement.Core.CoreFrameworkInputView"; }

        STDMETHODIMP
        add_PrimaryViewAnimationStarting(
            _In_ wuvc::FrameworkAnimationHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return m_AnimationStarting.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_PrimaryViewAnimationStarting(
            _In_ EventRegistrationToken Token) override
        {
            return m_AnimationStarting.Remove(Token);
        }

        STDMETHODIMP
        add_OcclusionsChanged(
            _In_ wuvc::FrameworkOcclusionsHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return m_OcclusionsChanged.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_OcclusionsChanged(
            _In_ EventRegistrationToken Token) override
        {
            return m_OcclusionsChanged.Remove(Token);
        }

    private:
        rt::EventSource<wuvc::FrameworkAnimationHandler> m_AnimationStarting{ rt::EventWrap::Direct };
        rt::EventSource<wuvc::FrameworkOcclusionsHandler> m_OcclusionsChanged{ rt::EventWrap::Direct };
    };

    class CtiInputView final : public rt::Object<CtiInputView,
                                                 wuvc::ICoreInputView,
                                                 wuvc::ICoreInputView2,
                                                 wuvc::ICoreInputView3,
                                                 wuvc::ICoreInputView4,
                                                 wuvc::ICoreInputView5,
                                                 rt::Cloaked<ICtiFrameworkInputView>>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.ViewManagement.Core.CoreInputView"; }

        static std::span<const IID>
        IidList()
        {
            static const IID List[] = {
                __uuidof(wuvc::ICoreInputView),  IID_IAgileObject,           __uuidof(wuvc::ICoreInputView2),
                __uuidof(wuvc::ICoreInputView3), __uuidof(wuvc::ICoreInputView4), __uuidof(wuvc::ICoreInputView5),
            };
            return List;
        }

        /* The framework view of this input view, made on first use */
        HRESULT
        GetFrameworkView(
            _Outptr_ wuvc::ICoreFrameworkInputView **View)
        {
            std::scoped_lock Lock(m_Lock);

            if (!m_Framework)
            {
                m_Framework = rt::Make<CtiFrameworkInputView>();
                if (!m_Framework)
                    return E_OUTOFMEMORY;
            }
            *View = m_Framework.Get();
            (*View)->AddRef();
            return S_OK;
        }

        /* ICoreInputView */
        STDMETHODIMP
        add_OcclusionsChanged(
            _In_ wuvc::OcclusionsChangedHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return m_OcclusionsChanged.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_OcclusionsChanged(
            _In_ EventRegistrationToken Token) override
        {
            return m_OcclusionsChanged.Remove(Token);
        }

        /* Nothing occludes the view while no keyboard is up; the result stays NULL then */
        STDMETHODIMP
        GetCoreInputViewOcclusions(
            _Outptr_result_maybenull_ wuvc::OcclusionView **Result) override
        {
            return CtiKeyboardOcclusions(m_Window, Result);
        }

        STDMETHODIMP
        TryShowPrimaryView(
            _Out_ boolean *Result) override
        {
            return TryShowWithKind(wuvc::CoreInputViewKind_Default, Result);
        }

        STDMETHODIMP
        TryHidePrimaryView(
            _Out_ boolean *Result) override
        {
            return TryHide(Result);
        }

        /* ICoreInputView2 */
        STDMETHODIMP
        add_XYFocusTransferringFromPrimaryView(
            _In_ wuvc::TransferringFocusHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return m_FocusTransferring.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_XYFocusTransferringFromPrimaryView(
            _In_ EventRegistrationToken Token) override
        {
            return m_FocusTransferring.Remove(Token);
        }

        STDMETHODIMP
        add_XYFocusTransferredToPrimaryView(
            _In_ wuvc::InputViewHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return m_FocusTransferred.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_XYFocusTransferredToPrimaryView(
            _In_ EventRegistrationToken Token) override
        {
            return m_FocusTransferred.Remove(Token);
        }

        /* Focus can only move into a keyboard that is up */
        STDMETHODIMP
        TryTransferXYFocusToPrimaryView(
            _In_ wf::Rect Origin,
            _In_ wuvc::CoreInputViewXYFocusTransferDirection Direction,
            _Out_ boolean *Result) override
        {
            UNREFERENCED_PARAMETER(Origin);
            UNREFERENCED_PARAMETER(Direction);

            if (!Result)
                return E_POINTER;
            *Result = FALSE;
            return S_OK;
        }

        /* ICoreInputView3 */
        STDMETHODIMP
        TryShow(
            _Out_ boolean *Result) override
        {
            return TryShowWithKind(wuvc::CoreInputViewKind_Default, Result);
        }

        STDMETHODIMP
        TryShowWithKind(
            _In_ wuvc::CoreInputViewKind Type,
            _Out_ boolean *Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = RequestKeyboard(TRUE, Type);
            return S_OK;
        }

        STDMETHODIMP
        TryHide(
            _Out_ boolean *Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = RequestKeyboard(FALSE, wuvc::CoreInputViewKind_Default);
            return S_OK;
        }

        /* ICoreInputView4 */
        STDMETHODIMP
        add_PrimaryViewShowing(
            _In_ wuvc::ShowingHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return m_Showing.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_PrimaryViewShowing(
            _In_ EventRegistrationToken Token) override
        {
            return m_Showing.Remove(Token);
        }

        STDMETHODIMP
        add_PrimaryViewHiding(
            _In_ wuvc::HidingHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return m_Hiding.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_PrimaryViewHiding(
            _In_ EventRegistrationToken Token) override
        {
            return m_Hiding.Remove(Token);
        }

        /* ICoreInputView5; no keyboard host means no supported kinds */
        STDMETHODIMP
        IsKindSupported(
            _In_ wuvc::CoreInputViewKind Type,
            _Out_ boolean *Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = CtiKeyboardKindSupported(Type);
            return S_OK;
        }

        STDMETHODIMP
        add_SupportedKindsChanged(
            _In_ wuvc::InputViewHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return m_KindsChanged.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_SupportedKindsChanged(
            _In_ EventRegistrationToken Token) override
        {
            return m_KindsChanged.Remove(Token);
        }

        STDMETHODIMP
        add_PrimaryViewAnimationStarting(
            _In_ wuvc::AnimationStartingHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return m_AnimationStarting.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_PrimaryViewAnimationStarting(
            _In_ EventRegistrationToken Token) override
        {
            return m_AnimationStarting.Remove(Token);
        }

        /* ICtiFrameworkInputView */
        STDMETHODIMP
        add_FrameworkOcclusionsChanged(
            _In_ ICtiFrameworkOcclusionsHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return m_FrameworkOcclusions.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_FrameworkOcclusionsChanged(
            _In_ EventRegistrationToken Token) override
        {
            return m_FrameworkOcclusions.Remove(Token);
        }

        /* The window the view belongs to, which occlusions are relative to */
        VOID
        SetWindow(
            _In_opt_ HWND Window)
        {
            m_Window = Window;
        }

        /* Raises the keyboard events; showing and hiding come before the occlusions they cause */
        VOID
        OnKeyboardChange(
            _In_ const CTI_KEYBOARD_CHANGE &Change)
        {
            wuvc::ICoreInputView *Sender = static_cast<wuvc::ICoreInputView *>(this);

            if (Change.Showing)
            {
                rt::ComPtr<wuvc::ICoreInputViewShowingEventArgs> Args;
                if (SUCCEEDED(CtiCreateShowingArgs(Args.Put())))
                    m_Showing.Invoke(Sender, Args.Get());
            }
            if (Change.Hiding)
            {
                rt::ComPtr<wuvc::ICoreInputViewHidingEventArgs> Args;
                if (SUCCEEDED(CtiCreateHidingArgs(Args.Put())))
                    m_Hiding.Invoke(Sender, Args.Get());
            }
            if (Change.OcclusionsChanged)
            {
                rt::ComPtr<wuvc::OcclusionView> Occlusions;
                rt::ComPtr<wuvc::ICoreInputViewOcclusionsChangedEventArgs> Args;
                CtiKeyboardOcclusions(m_Window, Occlusions.Put());
                if (SUCCEEDED(CtiCreateOcclusionsChangedArgs(Occlusions.Get(), Args.Put())))
                    m_OcclusionsChanged.Invoke(Sender, Args.Get());
            }
            if (Change.KindsChanged)
                m_KindsChanged.Invoke(Sender, static_cast<IInspectable *>(nullptr));
        }

    private:
        /*
         * A thread with a producer has it stand in for the text input host, which asks only while it
         * has focus. Otherwise the request goes out directly when this process owns keyboard focus.
         */
        static BOOLEAN
        RequestKeyboard(
            _In_ BOOLEAN Show,
            _In_ wuvc::CoreInputViewKind Kind)
        {
            const BOOLEAN Injection = CtiCapabilityCheck(L"inputInjection");
            BOOLEAN HostFocus;

            if (CtiThreadProducerFocus(&HostFocus))
            {
                if (!HostFocus && !Injection)
                    return FALSE;
            }
            else if (!Injection && !CtiAppHasFocus())
            {
                return FALSE;
            }
            CtiPublishKeyboardRequest(Show, Kind);
            return TRUE;
        }

        std::mutex m_Lock;
        HWND m_Window = nullptr;
        rt::ComPtr<CtiFrameworkInputView> m_Framework;
        rt::EventSource<wuvc::OcclusionsChangedHandler> m_OcclusionsChanged{ rt::EventWrap::Direct };
        rt::EventSource<wuvc::TransferringFocusHandler> m_FocusTransferring{ rt::EventWrap::Direct };
        rt::EventSource<wuvc::InputViewHandler> m_FocusTransferred{ rt::EventWrap::Direct };
        rt::EventSource<wuvc::ShowingHandler> m_Showing{ rt::EventWrap::Direct };
        rt::EventSource<wuvc::HidingHandler> m_Hiding{ rt::EventWrap::Direct };
        rt::EventSource<wuvc::InputViewHandler> m_KindsChanged{ rt::EventWrap::Direct };
        rt::EventSource<wuvc::AnimationStartingHandler> m_AnimationStarting{ rt::EventWrap::Direct };
        CtiHandlerList<ICtiFrameworkOcclusionsHandler> m_FrameworkOcclusions;
    };

    /* Input views by thread, then by the window they belong to */
    std::mutex CtiViewLock;
    std::map<DWORD, std::map<HWND, rt::ComPtr<CtiInputView>>> *CtiViews;

    HRESULT
    CtiFindOrCreateView(
        _In_opt_ HWND Window,
        _Out_ rt::ComPtr<CtiInputView> &View)
    {
        const DWORD Thread = GetCurrentThreadId();

        std::scoped_lock Lock(CtiViewLock);
        try
        {
            if (!CtiViews)
                CtiViews = new std::map<DWORD, std::map<HWND, rt::ComPtr<CtiInputView>>>();

            std::map<HWND, rt::ComPtr<CtiInputView>> &Views = (*CtiViews)[Thread];
            auto Where = Views.find(Window);
            if (Where != Views.end())
            {
                View = Where->second;
                return S_OK;
            }

            rt::ComPtr<CtiInputView> Created = rt::Make<CtiInputView>();
            if (!Created)
                return E_OUTOFMEMORY;
            Created->SetWindow(Window);
            Views.emplace(Window, Created);
            View = std::move(Created);
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        CtiWatchKeyboardView();
        return S_OK;
    }

    class CtiInputViewFactory final
        : public rt::ActivationFactory<CtiInputViewFactory, wuvc::ICoreInputViewStatics, wuvc::ICoreInputViewStatics2>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.ViewManagement.Core.CoreInputView"; }

        /* Keyed by the thread's CoreWindow, or by no window when the thread has none */
        STDMETHODIMP
        GetForCurrentView(
            _Outptr_ wuvc::ICoreInputView **Result) override
        {
            rt::ComPtr<CtiInputView> View;

            if (!Result)
                return E_INVALIDARG;
            *Result = nullptr;

            const HRESULT Status = CtiFindOrCreateView(CtiThreadCoreWindow(), View);
            if (FAILED(Status))
                return Status;
            *Result = View.Detach();
            return S_OK;
        }

        /* A UI context here always stands for the calling thread's CoreWindow */
        STDMETHODIMP
        GetForUIContext(
            _In_ ABI::Windows::UI::IUIContext *Context,
            _Outptr_ wuvc::ICoreInputView **Result) override
        {
            if (!Result || !Context)
                return E_INVALIDARG;
            return GetForCurrentView(Result);
        }
    };

    class CtiFrameworkInputViewFactory final
        : public rt::ActivationFactory<CtiFrameworkInputViewFactory, wuvc::ICoreFrameworkInputViewStatics>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.ViewManagement.Core.CoreFrameworkInputView"; }

        STDMETHODIMP
        GetForUIContext(
            _In_ ABI::Windows::UI::IUIContext *Context,
            _Outptr_ wuvc::ICoreFrameworkInputView **Result) override
        {
            if (!Result || !Context)
                return E_INVALIDARG;
            return GetForCurrentView(Result);
        }

        STDMETHODIMP
        GetForCurrentView(
            _Outptr_ wuvc::ICoreFrameworkInputView **Result) override
        {
            rt::ComPtr<CtiInputView> View;

            if (!Result)
                return E_INVALIDARG;
            *Result = nullptr;

            const HRESULT Status = CtiFindOrCreateView(CtiThreadCoreWindow(), View);
            if (FAILED(Status))
                return Status;
            return View->GetFrameworkView(Result);
        }
    };
}

/* The request is published with no type id or scope, as the keyboard host reads it */
VOID
CtiPublishKeyboardRequest(
    _In_ BOOLEAN Show,
    _In_ wuvc::CoreInputViewKind Kind)
{
    CTI_KEYBOARD_REQUEST Request = {};

    Request.Action = Show ? CtiKeyboardShow : CtiKeyboardHide;
    Request.Kind = Show ? static_cast<ULONG>(Kind) : 0;
    CtiDesktopUniqueName(L"", Request.Desktop, ARRAYSIZE(Request.Desktop));
    RtlPublishWnfStateData(CtiKeyboardRequestState, nullptr, &Request, sizeof(Request), nullptr);
}

BOOLEAN
CtiCapabilityCheck(
    _In_ PCWSTR Capability)
{
    using CapabilityCheckFn = BOOL(WINAPI *)(HANDLE, PCWSTR, BOOL *);
    static const CapabilityCheckFn Check =
        reinterpret_cast<CapabilityCheckFn>(GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "CapabilityCheck"));
    BOOL HasCapability = FALSE;
    DWORD IsAppContainer = 0;
    DWORD Size = 0;
    HANDLE Token;

    if (Check)
    {
        Check(nullptr, Capability, &HasCapability);
        return HasCapability != FALSE;
    }

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
        return FALSE;
    if (!GetTokenInformation(Token, TokenIsAppContainer, &IsAppContainer, sizeof(IsAppContainer), &Size))
        IsAppContainer = 0;
    CloseHandle(Token);
    return IsAppContainer == 0;
}

VOID
CtiDispatchKeyboardChange(
    _In_ const CTI_KEYBOARD_CHANGE &Change)
{
    std::vector<rt::ComPtr<CtiInputView>> Views;

    {
        std::scoped_lock Lock(CtiViewLock);
        if (!CtiViews)
            return;
        auto Where = CtiViews->find(GetCurrentThreadId());
        if (Where == CtiViews->end())
            return;
        try
        {
            for (auto &Entry : Where->second)
                Views.push_back(Entry.second);
        }
        catch (...)
        {
            return;
        }
    }

    for (rt::ComPtr<CtiInputView> &View : Views)
        View->OnKeyboardChange(Change);
}

HRESULT
CtiCreateInputViewFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<CtiInputViewFactory>(Factory);
}

HRESULT
CtiCreateFrameworkInputViewFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<CtiFrameworkInputViewFactory>(Factory);
}
