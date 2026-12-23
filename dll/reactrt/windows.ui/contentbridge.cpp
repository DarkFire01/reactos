/*
 * PROJECT:     ReactOS Windows.UI
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.UI.Core.Private.DesktopWindowContentBridge, a composition island hosted in a child of a desktop window
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.ui.hpp"
#include "compabi.hpp"
#include <uiautomationcore.h>

using namespace cwcomp;

namespace
{
    const WCHAR BridgeClassName[] = L"Windows.UI.Core.Private.DesktopWindowContentBridge";
    const WCHAR IslandWindowClass[] = L"Windows.UI.Composition.DesktopWindowContentBridge";
    const WCHAR IslandEnvironmentClass[] = L"Windows.UI.Composition.CompositionIslandEnvironment";
    const WCHAR IslandClass[] = L"Windows.UI.Composition.CompositionIsland";
    const WCHAR InputSiteClass[] = L"Windows.UI.Internal.Input.InputSite";

    /* Where the dpi awareness of the island window leaves the scale factor */
    enum BRIDGE_DPI_MODE
    {
        BridgeDpiUnaware = 0,
        BridgeDpiSystem = 1,
        BridgeDpiPerMonitor = 2,
        BridgeDpiPerMonitorV2 = 3
    };

    struct ICwWindowLayout;
    struct ICwWindowInformation;

    /* The bridge's own interface */
    struct __declspec(uuid("092d08d2-537a-5d86-bad5-e8c8147d2ab3")) __declspec(novtable) ICwContentBridge : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Content(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ScaleFactor(FLOAT *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ScaleFactor(FLOAT Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE Connect(IInspectable *Content) = 0;
    };

    /* Marks an object an island environment can take as its window context */
    struct __declspec(uuid("ab9babfd-b632-4214-b698-d0e5eb9ee566")) __declspec(novtable) ICwWindowContext : IInspectable
    {
    };

    /* Layout and identity of the window an island lives in */
    struct __declspec(uuid("84acbbfe-649c-5ac7-8130-7b6b76db463c")) __declspec(novtable) ICwWindowAggregate : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_WindowLayout(ICwWindowLayout **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_WindowInformation(ICwWindowInformation **Value) = 0;
    };

    struct __declspec(uuid("37642806-f421-4fd0-9f82-23ae7c776182")) __declspec(novtable) ICwContentBridgeInterop : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Initialize(ICompositor *Compositor, HWND Parent) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Hwnd(HWND *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_AppliedScaleFactor(FLOAT *Value) = 0;
    };

    struct __declspec(uuid("c9e2308f-ba3b-5707-a4ee-b1c4a4a8e273")) __declspec(novtable) ICwWindowLayout : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE add_OrientationChanged(IInspectableEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_OrientationChanged(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ScaleChanged(IInspectableEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ScaleChanged(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_DesktopLegacyPositionChanged(IInspectableEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_DesktopLegacyPositionChanged(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE Reserved12(void *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE Reserved13(void *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CurrentOrientation(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_NativeOrientation(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_DisplayScale(FLOAT *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_RasterizationScale(FLOAT *Value) = 0;
    };

    struct __declspec(uuid("925086ed-3e50-5f44-ba5e-312e96d89191")) __declspec(novtable) ICwWindowInformation : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ContextId(INT64 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_WindowId(UINT64 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Flags(UINT32 *Value) = 0;
    };

    typedef LRESULT (WINAPI *PFN_RETURN_RAW_PROVIDER)(HWND, WPARAM, LPARAM, IRawElementProviderSimple *);
    typedef HRESULT (WINAPI *PFN_HOST_PROVIDER_FROM_HWND)(HWND, IRawElementProviderSimple **);
    typedef UINT (WINAPI *PFN_GET_DPI_FOR_WINDOW)(HWND);
    typedef UINT (WINAPI *PFN_GET_DPI_FOR_SYSTEM)(VOID);
    typedef DPI_AWARENESS_CONTEXT (WINAPI *PFN_GET_WINDOW_DPI_CONTEXT)(HWND);
    typedef BOOL (WINAPI *PFN_DPI_CONTEXTS_EQUAL)(DPI_AWARENESS_CONTEXT, DPI_AWARENESS_CONTEXT);

    /* Not in our winuser.h yet */
    const DWORD IslandWindowExStyle = 0x00200000;
    const LPARAM AutomationRootId = -25;

    HINSTANCE
    BridgeModule(VOID)
    {
        HMODULE Module = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&BridgeModule), &Module);
        return Module;
    }

    FARPROC
    UserProc(
        _In_ LPCSTR Name)
    {
        HMODULE User32 = GetModuleHandleW(L"user32.dll");
        return User32 ? GetProcAddress(User32, Name) : nullptr;
    }

    FARPROC
    AutomationProc(
        _In_ LPCSTR Name)
    {
        HMODULE Automation = LoadLibraryW(L"uiautomationcore.dll");
        return Automation ? GetProcAddress(Automation, Name) : nullptr;
    }

    /* The last error as a failure, never success, as Windows' error macros give it */
    HRESULT
    LastErrorResult(VOID)
    {
        const DWORD Error = GetLastError();
        return HRESULT_FROM_WIN32(Error ? Error : ERROR_ASSERTION_FAILURE);
    }

    FLOAT
    ScaleFromDpi(
        _In_ UINT Dpi)
    {
        if (!Dpi)
            FailFastOnError(E_UNEXPECTED);
        return (FLOAT)Dpi / 96.0f;
    }

    /** @brief Windows.UI.Core.WindowLayout of a bridge, which raises the bridge's layout events */
    class DesktopWindowLayout final : public rt::Object<DesktopWindowLayout, ICwWindowLayout>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Core.WindowLayout"; }

        static std::span<const IID>
        IidList() noexcept
        {
            static constexpr IID List[] = { __uuidof(ICwWindowLayout) };
            return List;
        }

        DesktopWindowLayout() noexcept
            : m_OrientationChanged(rt::EventWrap::Direct),
              m_ScaleChanged(rt::EventWrap::Direct),
              m_LegacyPositionChanged(rt::EventWrap::Direct)
        {
        }

        /* Keeps only a weak reference, the bridge owns the layout */
        HRESULT
        Initialize(
            _In_ ICwContentBridge *Bridge) noexcept
        {
            rt::ComPtr<IWeakReferenceSource> Source;
            HRESULT Status = Bridge->QueryInterface(__uuidof(IWeakReferenceSource), Source.PutVoid());
            if (FAILED(Status))
                return Status;
            return Source->GetWeakReference(m_Bridge.Put());
        }

        void
        RaiseScaleChanged()
        {
            m_ScaleChanged.Invoke(static_cast<IInspectable *>(nullptr), static_cast<IInspectable *>(nullptr));
        }

        void
        RaiseLegacyPositionChanged()
        {
            m_LegacyPositionChanged.Invoke(static_cast<IInspectable *>(nullptr), static_cast<IInspectable *>(nullptr));
        }

        STDMETHODIMP
        add_OrientationChanged(
            IInspectableEventHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_OrientationChanged.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_OrientationChanged(
            EventRegistrationToken Token) override
        {
            return m_OrientationChanged.Remove(Token);
        }

        STDMETHODIMP
        add_ScaleChanged(
            IInspectableEventHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_ScaleChanged.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_ScaleChanged(
            EventRegistrationToken Token) override
        {
            return m_ScaleChanged.Remove(Token);
        }

        STDMETHODIMP
        add_DesktopLegacyPositionChanged(
            IInspectableEventHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_LegacyPositionChanged.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_DesktopLegacyPositionChanged(
            EventRegistrationToken Token) override
        {
            return m_LegacyPositionChanged.Remove(Token);
        }

        /* Desktop windows answer these without filling anything in */
        STDMETHODIMP
        Reserved12(
            void *Value) override
        {
            UNREFERENCED_PARAMETER(Value);
            return S_OK;
        }

        STDMETHODIMP
        Reserved13(
            void *Value) override
        {
            UNREFERENCED_PARAMETER(Value);
            return S_OK;
        }

        STDMETHODIMP
        get_CurrentOrientation(
            UINT32 *Value) override
        {
            *Value = 2;
            return S_OK;
        }

        STDMETHODIMP
        get_NativeOrientation(
            UINT32 *Value) override
        {
            *Value = 2;
            return S_OK;
        }

        /* The scale the bridge last applied to its island */
        STDMETHODIMP
        get_DisplayScale(
            FLOAT *Value) override
        {
            rt::ComPtr<ICwContentBridge> Bridge;
            rt::ComPtr<ICwContentBridgeInterop> Interop;

            *Value = 0.0f;
            if (m_Bridge)
            {
                HRESULT Status = m_Bridge->Resolve(__uuidof(ICwContentBridge), reinterpret_cast<IInspectable **>(Bridge.Put()));
                if (FAILED(Status))
                    return Status;
            }
            if (!Bridge)
                return HRESULT_FROM_WIN32(ERROR_INVALID_STATE);

            FailFastOnError(Bridge.As(Interop));
            return Interop->get_AppliedScaleFactor(Value);
        }

        STDMETHODIMP
        get_RasterizationScale(
            FLOAT *Value) override
        {
            *Value = 0.0f;
            return get_DisplayScale(Value);
        }

    private:
        typedef rt::EventSource<IInspectableEventHandler> LayoutEvent;

        rt::ComPtr<IWeakReference> m_Bridge;
        LayoutEvent m_OrientationChanged;
        LayoutEvent m_ScaleChanged;
        LayoutEvent m_LegacyPositionChanged;
    };

    /** @brief Windows.UI.Core.WindowInformation, the identity of the island window */
    class DesktopWindowInformation final : public rt::Object<DesktopWindowInformation, ICwWindowInformation>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Core.WindowInformation"; }

        static std::span<const IID>
        IidList() noexcept
        {
            static constexpr IID List[] = { __uuidof(ICwWindowInformation) };
            return List;
        }

        DesktopWindowInformation(
            _In_ INT32 ContextId,
            _In_ HWND Window) noexcept : m_ContextId(ContextId), m_Window(Window)
        {
        }

        STDMETHODIMP
        get_ContextId(
            INT64 *Value) override
        {
            *Value = m_ContextId;
            return S_OK;
        }

        /* The window id is the 32 bit handle, not sign extended here */
        STDMETHODIMP
        get_WindowId(
            UINT64 *Value) override
        {
            *Value = (UINT32)(ULONG_PTR)m_Window;
            return S_OK;
        }

        STDMETHODIMP
        get_Flags(
            UINT32 *Value) override
        {
            *Value = 0;
            return S_OK;
        }

    private:
        const INT64 m_ContextId;
        const HWND m_Window;
    };

    /** @brief Automation root of the island window, a plain element hosted by the window */
    class BridgeAutomationProvider final : public IRawElementProviderSimple
    {
    public:
        explicit BridgeAutomationProvider(
            _In_ HWND Window) noexcept : m_Window(Window)
        {
            rt::ObjectCount.fetch_add(1);
        }

        ~BridgeAutomationProvider()
        {
            rt::ObjectCount.fetch_sub(1);
        }

        STDMETHODIMP
        QueryInterface(
            REFIID Iid,
            void **Result) override
        {
            if (!Result)
                return E_POINTER;
            if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, __uuidof(IRawElementProviderSimple)))
            {
                *Result = static_cast<IRawElementProviderSimple *>(this);
                AddRef();
                return S_OK;
            }
            *Result = nullptr;
            return E_NOINTERFACE;
        }

        STDMETHODIMP_(ULONG) AddRef() override { return m_References.fetch_add(1) + 1; }

        STDMETHODIMP_(ULONG)
        Release() override
        {
            const ULONG Remaining = m_References.fetch_sub(1) - 1;
            if (!Remaining)
                delete this;
            return Remaining;
        }

        STDMETHODIMP
        get_ProviderOptions(
            ProviderOptions *Value) override
        {
            *Value = (ProviderOptions)(ProviderOptions_ServerSideProvider | ProviderOptions_UseComThreading);
            return S_OK;
        }

        STDMETHODIMP
        GetPatternProvider(
            PATTERNID Pattern,
            IUnknown **Value) override
        {
            UNREFERENCED_PARAMETER(Pattern);
            *Value = nullptr;
            return S_OK;
        }

        /* The island is neither a control nor content element of its own */
        STDMETHODIMP
        GetPropertyValue(
            PROPERTYID Property,
            VARIANT *Value) override
        {
            VariantClear(Value);
            if (Property == UIA_IsControlElementPropertyId || Property == UIA_IsContentElementPropertyId)
            {
                V_VT(Value) = VT_BOOL;
                V_BOOL(Value) = VARIANT_FALSE;
            }
            return S_OK;
        }

        STDMETHODIMP
        get_HostRawElementProvider(
            IRawElementProviderSimple **Value) override
        {
            auto HostFromHwnd = (PFN_HOST_PROVIDER_FROM_HWND)AutomationProc("UiaHostProviderFromHwnd");
            if (!HostFromHwnd)
            {
                *Value = nullptr;
                return E_NOTIMPL;
            }
            return HostFromHwnd(m_Window, Value);
        }

    private:
        static constexpr PROPERTYID UIA_IsControlElementPropertyId = 30016;
        static constexpr PROPERTYID UIA_IsContentElementPropertyId = 30017;

        std::atomic<ULONG> m_References{ 1 };
        const HWND m_Window;
    };

    /** @brief The bridge: a child window, its composition target, and the island and input site placed in it */
    class DesktopWindowContentBridge final
        : public rt::Object<DesktopWindowContentBridge, ICwContentBridge, wf::IClosable, rt::Cloaked<ICwWindowContext>,
                            rt::Cloaked<ICwWindowAggregate>, rt::Cloaked<ICwContentBridgeInterop>,
                            rt::Cloaked<ICompositionSupportsSystemBackdrop>>
    {
    public:
        static const wchar_t *ClassName() { return BridgeClassName; }

        static std::span<const IID>
        IidList() noexcept
        {
            static constexpr IID List[] = { __uuidof(ICwContentBridge), __uuidof(IWeakReferenceSource), __uuidof(wf::IClosable) };
            return List;
        }

        /* ICwContentBridge */
        STDMETHODIMP
        get_Content(
            IInspectable **Value) override
        {
            *Value = nullptr;
            return m_Content.CopyTo(Value);
        }

        /* Only a per monitor (v1) window lets the app choose the scale */
        STDMETHODIMP
        get_ScaleFactor(
            FLOAT *Value) override
        {
            if (m_DpiMode != BridgeDpiPerMonitor)
                return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
            *Value = m_ScaleOverride;
            return S_OK;
        }

        STDMETHODIMP
        put_ScaleFactor(
            FLOAT Value) override
        {
            if (m_DpiMode != BridgeDpiPerMonitor)
                return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
            m_ScaleOverride = Value;
            return ApplyScaleFactor();
        }

        /* Places the content's island in the site and its input on the input site */
        STDMETHODIMP
        Connect(
            IInspectable *Content) override
        {
            rt::ComPtr<IContentRootPrivate> Root;
            rt::ComPtr<IInspectable> IslandObject;
            rt::ComPtr<IContentIsland> Island;
            rt::ComPtr<IInspectable> InputObject;
            rt::ComPtr<IContentInput> Input;
            rt::ComPtr<IIslandStatics> IslandStatics;
            rt::ComPtr<IIslandSite> Site;
            rt::ComPtr<IInputSiteStatics> InputStatics;

            HRESULT Status = CheckState();
            if (FAILED(Status))
                return Status;
            Status = CheckThread();
            if (FAILED(Status))
                return Status;

            if (m_Content.Get() != Content)
                m_Content = Content;

            FailFastOnError(m_Content.As(Root));
            Status = Root->GetIsland(IslandObject.Put());
            if (FAILED(Status))
                return Status;
            FailFastOnError(IslandObject.As(Island));

            Status = Root->GetInputContent(InputObject.Put());
            if (FAILED(Status))
                return Status;
            FailFastOnError(InputObject.As(Input));

            Status = RoGetActivationFactory(rt::StringReference(IslandClass).Get(), __uuidof(IIslandStatics), IslandStatics.PutVoid());
            if (FAILED(Status))
                return Status;
            FailFastOnError(m_Site.As(Site));
            Status = IslandStatics->PlaceInSite(Site.Get(), Island.Get());
            if (FAILED(Status))
                return Status;
            Status = Island->SetEnvironment(m_Environment.Get());
            if (FAILED(Status))
                return Status;

            FailFastOnError(RoGetActivationFactory(rt::StringReference(InputSiteClass).Get(), __uuidof(IInputSiteStatics),
                                                   InputStatics.PutVoid()));
            Status = InputStatics->ConnectContent(m_InputSite.Get(), Input.Get());
            if (FAILED(Status))
                return Status;

            return ShowIslandSite(IsWindowVisible(m_Island) != FALSE);
        }

        /* IClosable; the window and its target go, the content and layout stay until release */
        STDMETHODIMP
        Close() override
        {
            if (FAILED(CheckState()))
                return S_OK;
            HRESULT Status = CheckThread();
            if (FAILED(Status))
                return Status;

            if (m_InputSite)
            {
                rt::ComPtr<wf::IClosable> Closable;
                if (SUCCEEDED(m_InputSite.As(Closable)))
                    Closable->Close();
                m_InputSite.Reset();
                m_InputSink.Reset();
            }

            if (m_Environment)
            {
                rt::ComPtr<IIslandEnvironmentPrivate> Environment;
                FailFastOnError(m_Environment.As(Environment));
                Status = Environment->SetWindowContext(nullptr);
                if (FAILED(Status))
                    return Status;
                m_Environment.Reset();
            }

            if (m_Target)
            {
                rt::ComPtr<ITargetPrivate> Target;
                FailFastOnError(m_Target.As(Target));
                Status = Target->SetRoot(nullptr);
                if (FAILED(Status))
                    return Status;
                m_Target.Reset();
            }

            m_Site.Reset();
            if (m_Island)
            {
                DestroyWindow(m_Island);
                m_Island = nullptr;
            }
            return S_OK;
        }

        /* ICwWindowAggregate */
        STDMETHODIMP
        get_WindowLayout(
            ICwWindowLayout **Value) override
        {
            *Value = nullptr;
            return m_Layout->QueryInterface(__uuidof(ICwWindowLayout), reinterpret_cast<void **>(Value));
        }

        STDMETHODIMP
        get_WindowInformation(
            ICwWindowInformation **Value) override
        {
            *Value = nullptr;
            return m_Information.CopyTo(Value);
        }

        /* ICwContentBridgeInterop */
        STDMETHODIMP
        Initialize(
            ICompositor *Compositor,
            HWND Parent) override
        {
            rt::ComPtr<ICompositorIslandPrivate> IslandCompositor;
            rt::ComPtr<ITargetPrivate> Target;
            rt::ComPtr<IIslandEnvironmentStatics> EnvironmentStatics;
            rt::ComPtr<IIslandEnvironmentPrivate> Environment;
            rt::ComPtr<IInputSiteStatics> InputStatics;

            if (m_Compositor.Get() != Compositor)
                m_Compositor = Compositor;

            HRESULT Status = CreateIslandWindow(Parent);
            if (FAILED(Status))
                return Status;

            FailFastOnError(Compositor->QueryInterface(__uuidof(ICompositorIslandPrivate), IslandCompositor.PutVoid()));
            Status = IslandCompositor->CreateVisualIslandSite(m_Site.Put());
            if (FAILED(Status))
                return Status;
            Status = m_Site->GetRootVisual(m_SiteVisual.Put());
            if (FAILED(Status))
                return Status;
            FailFastOnError(m_Target.As(Target));
            Status = Target->SetRoot(m_SiteVisual.Get());
            if (FAILED(Status))
                return Status;

            m_Layout = rt::Make<DesktopWindowLayout>();
            if (!m_Layout)
                return E_OUTOFMEMORY;
            Status = m_Layout->Initialize(static_cast<ICwContentBridge *>(this));
            if (FAILED(Status))
            {
                m_Layout.Reset();
                return Status;
            }

            /* The context id is the window handle with every bit flipped */
            m_Information = rt::Make<DesktopWindowInformation>((INT32)~(UINT32)(ULONG_PTR)m_Island, m_Island);
            if (!m_Information)
                return E_OUTOFMEMORY;

            Status = RoGetActivationFactory(rt::StringReference(IslandEnvironmentClass).Get(), __uuidof(IIslandEnvironmentStatics),
                                            EnvironmentStatics.PutVoid());
            if (FAILED(Status))
                return Status;
            Status = EnvironmentStatics->Create(m_Environment.Put());
            if (FAILED(Status))
                return Status;
            FailFastOnError(m_Environment.As(Environment));
            Status = Environment->SetWindowContext(static_cast<ICwWindowContext *>(this));
            if (FAILED(Status))
                return Status;

            CacheDpiMode();
            Status = UpdateScaleFactor(m_DpiMode == BridgeDpiPerMonitor ? SystemScaleFactor() : WindowScaleFactor());
            if (FAILED(Status))
                return Status;

            FailFastOnError(RoGetActivationFactory(rt::StringReference(InputSiteClass).Get(), __uuidof(IInputSiteStatics),
                                                   InputStatics.PutVoid()));
            CW_INPUT_SITE_OPTIONS Options = {};
            Options.WindowId = (UINT32)(ULONG_PTR)m_Island;
            FailFastOnError(InputStatics->CreateForIslandSite(m_Site.Get(), Options, m_InputSite.Put()));
            FailFastOnError(m_InputSite.As(m_InputSink));
            return S_OK;
        }

        STDMETHODIMP
        get_Hwnd(
            HWND *Value) override
        {
            *Value = m_Island;
            return S_OK;
        }

        STDMETHODIMP
        get_AppliedScaleFactor(
            FLOAT *Value) override
        {
            *Value = m_AppliedScale;
            return S_OK;
        }

        /* ICompositionSupportsSystemBackdrop, answered by the window target */
        STDMETHODIMP
        get_SystemBackdrop(
            ICompositionBrush **Value) override
        {
            rt::ComPtr<ICompositionSupportsSystemBackdrop> Backdrop;
            FailFastOnError(m_Target.As(Backdrop));
            return Backdrop->get_SystemBackdrop(Value);
        }

        STDMETHODIMP
        put_SystemBackdrop(
            ICompositionBrush *Value) override
        {
            rt::ComPtr<ICompositionSupportsSystemBackdrop> Backdrop;
            FailFastOnError(m_Target.As(Backdrop));
            return Backdrop->put_SystemBackdrop(Value);
        }

    private:
        static LRESULT CALLBACK
        IslandWindowProc(
            _In_ HWND Window,
            _In_ UINT Message,
            _In_ WPARAM WParam,
            _In_ LPARAM LParam)
        {
            auto Bridge = reinterpret_cast<DesktopWindowContentBridge *>(GetWindowLongPtrW(Window, GWLP_USERDATA));
            if (!Bridge)
                return DefWindowProcW(Window, Message, WParam, LParam);

            boolean Handled = FALSE;
            switch (Message)
            {
                case WM_ACTIVATE:
                    if (!Bridge->m_InputSink)
                        break;
                    FailFastOnError(Bridge->m_InputSink->OnActivated(&Handled));
                    break;

                case WM_GETOBJECT:
                    if (LParam == AutomationRootId)
                        return Bridge->ReturnAutomationRoot(Window, WParam, LParam);
                    break;

                case WM_WINDOWPOSCHANGED:
                    Bridge->OnWindowPosChanged(reinterpret_cast<const WINDOWPOS *>(LParam));
                    break;

                case WM_NCDESTROY:
                    Bridge->m_Automation.Reset();
                    Bridge->m_Island = nullptr;
                    Bridge->Close();
                    break;

                case WM_DPICHANGED:
                case WM_DPICHANGED_BEFOREPARENT:
                    Handled = SUCCEEDED(Bridge->UpdateScaleFactor(Bridge->WindowScaleFactor()));
                    break;

                default:
                    break;
            }

            if (Handled)
                return 0;
            return DefWindowProcW(Window, Message, WParam, LParam);
        }

        LRESULT
        ReturnAutomationRoot(
            _In_ HWND Window,
            _In_ WPARAM WParam,
            _In_ LPARAM LParam)
        {
            if (!m_Automation)
                m_Automation.Attach(new (std::nothrow) BridgeAutomationProvider(Window));

            auto ReturnProvider = (PFN_RETURN_RAW_PROVIDER)AutomationProc("UiaReturnRawElementProvider");
            if (!ReturnProvider)
                return 0;
            return ReturnProvider(Window, WParam, LParam, m_Automation.Get());
        }

        void
        OnWindowPosChanged(
            _In_ const WINDOWPOS *Position)
        {
            if (!(Position->flags & SWP_NOSIZE))
                FailFastOnError(OnWindowResized(Position->cx, Position->cy));

            if (Position->flags & SWP_SHOWWINDOW)
                FailFastOnError(ShowIslandSite(true));
            else if (Position->flags & SWP_HIDEWINDOW)
                FailFastOnError(ShowIslandSite(false));
        }

        HRESULT
        CheckState() const noexcept
        {
            return m_Island ? S_OK : HRESULT_FROM_WIN32(ERROR_INVALID_STATE);
        }

        HRESULT
        CheckThread() const noexcept
        {
            return GetCurrentThreadId() == m_ThreadId ? S_OK : RPC_E_WRONG_THREAD;
        }

        /* Registers the island window class once per process and makes the child window */
        HRESULT
        CreateIslandWindow(
            _In_opt_ HWND Parent)
        {
            static SRWLOCK ClassLock = SRWLOCK_INIT;
            static ATOM ClassAtom;
            rt::ComPtr<ICompositorDesktopInterop> Interop;
            HINSTANCE Instance = BridgeModule();
            WNDCLASSEXW Class = {};

            AcquireSRWLockExclusive(&ClassLock);
            Class.cbSize = sizeof(Class);
            if (!GetClassInfoExW(Instance, IslandWindowClass, &Class))
            {
                Class = {};
                Class.cbSize = sizeof(Class);
                Class.style = CS_HREDRAW | CS_VREDRAW;
                Class.lpfnWndProc = IslandWindowProc;
                Class.hInstance = Instance;
                Class.lpszClassName = IslandWindowClass;
                ClassAtom = RegisterClassExW(&Class);
            }
            ReleaseSRWLockExclusive(&ClassLock);

            if (!ClassAtom)
                return LastErrorResult();
            if (!Parent)
                return E_INVALIDARG;

            FailFastOnError(m_Compositor.As(Interop));

            /* The window must share the compositor's thread, and so must every later call */
            m_ThreadId = GetCurrentThreadId();
            if (FAILED(Interop->EnsureOnThread(m_ThreadId)))
                return E_INVALIDARG;

            m_Island = CreateWindowExW(IslandWindowExStyle, MAKEINTATOM(ClassAtom), L"DesktopWindowXamlSource", WS_CHILD,
                                       0, 0, 0, 0, Parent, nullptr, Instance, this);
            if (!m_Island)
                return LastErrorResult();

            SetWindowLongPtrW(m_Island, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
            SetPropW(m_Island, L"MSCTFMSAAIgnore", nullptr);
            return Interop->CreateDesktopWindowTarget(m_Island, FALSE, m_Target.Put());
        }

        void
        CacheDpiMode()
        {
            auto GetContext = (PFN_GET_WINDOW_DPI_CONTEXT)UserProc("GetWindowDpiAwarenessContext");
            auto Equal = (PFN_DPI_CONTEXTS_EQUAL)UserProc("AreDpiAwarenessContextsEqual");

            m_DpiMode = BridgeDpiUnaware;
            if (!GetContext || !Equal)
                return;

            DPI_AWARENESS_CONTEXT Context = GetContext(m_Island);
            if (Equal(Context, DPI_AWARENESS_CONTEXT_SYSTEM_AWARE))
                m_DpiMode = BridgeDpiSystem;
            else if (Equal(Context, DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE))
                m_DpiMode = BridgeDpiPerMonitor;
            else if (Equal(Context, DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))
                m_DpiMode = BridgeDpiPerMonitorV2;
        }

        FLOAT
        WindowScaleFactor()
        {
            auto GetDpi = (PFN_GET_DPI_FOR_WINDOW)UserProc("GetDpiForWindow");
            return ScaleFromDpi(GetDpi ? GetDpi(m_Island) : USER_DEFAULT_SCREEN_DPI);
        }

        static FLOAT
        SystemScaleFactor()
        {
            auto GetDpi = (PFN_GET_DPI_FOR_SYSTEM)UserProc("GetDpiForSystem");
            return ScaleFromDpi(GetDpi ? GetDpi() : USER_DEFAULT_SCREEN_DPI);
        }

        HRESULT
        UpdateScaleFactor(
            _In_ FLOAT Scale)
        {
            if (Scale == 0.0f)
                FailFastOnError(E_UNEXPECTED);
            if (m_ScaleFactor != Scale)
            {
                m_ScaleFactor = Scale;
                ApplyScaleFactor();
            }
            return S_OK;
        }

        /* An app chosen scale wins over the window's; the island is scaled and resized to match */
        HRESULT
        ApplyScaleFactor()
        {
            const FLOAT Scale = m_ScaleOverride > 0.0f ? m_ScaleOverride : m_ScaleFactor;
            rt::ComPtr<IVisualPrivate> Visual;
            RECT Rect = {};

            if (m_AppliedScale == Scale)
                return S_OK;
            m_AppliedScale = Scale;
            if (Scale == 0.0f)
                FailFastOnError(E_UNEXPECTED);

            HRESULT Status = m_SiteVisual->put_Scale({ m_AppliedScale, m_AppliedScale, 1.0f });
            if (FAILED(Status))
                return Status;
            FailFastOnError(m_SiteVisual.As(Visual));
            Status = Visual->SetRasterizationScale(m_AppliedScale);
            if (FAILED(Status))
                return Status;

            GetWindowRect(m_Island, &Rect);
            Status = OnWindowResized(Rect.right - Rect.left, Rect.bottom - Rect.top);
            if (FAILED(Status))
                return Status;

            m_Layout->RaiseScaleChanged();
            if (m_Environment)
                return m_Environment->ChangeValues({ 0.0f, -1.0f, 0.0f }, m_AppliedScale, m_AppliedScale);
            return S_OK;
        }

        /* The site is sized in device independent pixels, the input site in physical ones */
        HRESULT
        OnWindowResized(
            _In_ INT32 Width,
            _In_ INT32 Height)
        {
            if (m_AppliedScale == 0.0f)
                FailFastOnError(E_UNEXPECTED);

            HRESULT Status = m_Site->SetSize({ (FLOAT)Width / m_AppliedScale, (FLOAT)Height / m_AppliedScale });
            if (FAILED(Status))
                return Status;
            if (m_InputSink)
                FailFastOnError(m_InputSink->OnResized(Width, Height));

            m_Layout->RaiseLegacyPositionChanged();
            return S_OK;
        }

        HRESULT
        ShowIslandSite(
            _In_ bool Visible)
        {
            if (!m_Site)
                return S_OK;
            return m_Site->SetIsVisible(Visible);
        }

        HWND m_Island = nullptr;
        DWORD m_ThreadId = 0;
        FLOAT m_ScaleFactor = 0.0f;
        FLOAT m_ScaleOverride = 0.0f;
        FLOAT m_AppliedScale = 0.0f;
        BRIDGE_DPI_MODE m_DpiMode = BridgeDpiUnaware;
        rt::ComPtr<ICompositor> m_Compositor;
        rt::ComPtr<IDesktopWindowTarget> m_Target;
        rt::ComPtr<IVisualIslandSite> m_Site;
        rt::ComPtr<IVisual> m_SiteVisual;
        rt::ComPtr<IInspectable> m_Content;
        rt::ComPtr<IRawElementProviderSimple> m_Automation;
        rt::ComPtr<IIslandEnvironment> m_Environment;
        rt::ComPtr<DesktopWindowLayout> m_Layout;
        rt::ComPtr<ICwWindowInformation> m_Information;
        rt::ComPtr<IInputSite> m_InputSite;
        rt::ComPtr<IInputSiteWindowSink> m_InputSink;
    };

    class DesktopWindowContentBridgeFactory final : public rt::ActivationFactory<DesktopWindowContentBridgeFactory>
    {
    public:
        static const wchar_t *ClassName() { return BridgeClassName; }

        STDMETHODIMP
        ActivateInstance(
            IInspectable **Instance) override
        {
            return rt::MakeAs<IInspectable>(new (std::nothrow) DesktopWindowContentBridge(), Instance);
        }
    };
}

HRESULT
CwCreateDesktopWindowContentBridgeFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<DesktopWindowContentBridgeFactory>(Factory);
}
