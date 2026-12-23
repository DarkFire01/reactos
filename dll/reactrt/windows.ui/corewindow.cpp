/*
 * PROJECT:     ReactOS Windows.UI
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.UI.Core.CoreWindow, a window and its input turned into CoreWindow events
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.ui.hpp"
#include "uicontext.hpp"
#include "compabi.hpp"
#include "coreinput.hpp"
#include <rt/async.hpp>

#define CW_CLASS_NAME L"Windows.UI.Core.CoreWindow"

/* Bytes of window data, as Windows reserves; the first pointer is the CoreWindow */
#define CW_WINDOW_EXTRA 40
#define CW_WINDOW_SLOT 0

/* The shell's notice that an immersive window became visible or hidden */
#define CW_MSG_VISIBILITY 0x0270

/* Asks the window thread to destroy a window released elsewhere */
#define CW_MSG_DESTROY 0x0722

/* Drops the capture a desktop window took through SetPointerCapture */
#define CW_MSG_DROP_CAPTURE 0x0724

/* Mouse messages user32 made up from pen and touch input carry this signature in their extra info */
#define CW_PROMOTED_MASK 0xFFFFFF00
#define CW_PROMOTED_SIGNATURE 0xFF515700

#define CW_MOUSE_POINTER_ID 1

/* Slots of the shell's window client adapter, which hands out the other adapters */
#define CW_ADAPTER_APP_ACTIVATION 3
#define CW_ADAPTER_VIEW_ID 5
#define CW_ADAPTER_APPLICATION_VIEW 4
#define CW_ADAPTER_CORE_APPLICATION_VIEW 6
#define CW_ADAPTER_HOLO_VIEW 9
#define CW_ADAPTER_POSITIONER 27
#define CW_ADAPTER_SYSTEM_NAVIGATION 32
#define CW_ADAPTER_TITLE_BAR 35
#define CW_ADAPTER_ADD_CLOSED 50

#ifndef WS_EX_NOREDIRECTIONBITMAP
#define WS_EX_NOREDIRECTIONBITMAP 0x00200000L
#endif


typedef struct _CW_POINTER_PEN_INFO
{
    CW_POINTER_INFO Info;
    DWORD PenFlags;
    DWORD PenMask;
    UINT32 Pressure;
    UINT32 Rotation;
    INT32 TiltX;
    INT32 TiltY;
} CW_POINTER_PEN_INFO;

typedef struct _CW_POINTER_TOUCH_INFO
{
    CW_POINTER_INFO Info;
    DWORD TouchFlags;
    DWORD TouchMask;
    RECT Contact;
    RECT ContactRaw;
    UINT32 Orientation;
    UINT32 Pressure;
} CW_POINTER_TOUCH_INFO;


#define CW_PEN_BARREL 0x1
#define CW_PEN_INVERTED 0x2
#define CW_PEN_ERASER 0x4

typedef BOOL (WINAPI *PFN_GET_POINTER_INFO)(UINT32, CW_POINTER_INFO *);
typedef BOOL (WINAPI *PFN_GET_POINTER_PEN_INFO)(UINT32, CW_POINTER_PEN_INFO *);
typedef BOOL (WINAPI *PFN_GET_POINTER_TOUCH_INFO)(UINT32, CW_POINTER_TOUCH_INFO *);
typedef UINT (WINAPI *PFN_GET_DPI_FOR_WINDOW)(HWND);
typedef LONG (WINAPI *PFN_GET_PACKAGE_NAME)(UINT32 *, PWSTR);

/* Window messages the shell's window client adapter and the window itself post */
#define CW_MSG_CONSOLIDATED 0x0273
#define CW_MSG_SIZE_AGAIN 0x0720
#define CW_MSG_VISIBLE_BOUNDS 0x0721
#define CW_MSG_SCALE_CHANGED 0x0785

/* More slots of the window client adapter */
#define CW_ADAPTER_SCALE 7
#define CW_ADAPTER_IS_VISIBLE 14
#define CW_ADAPTER_SET_SCALE 25
#define CW_ADAPTER_BOUNDS 26
#define CW_ADAPTER_POSITION_FLAGS 29
#define CW_ADAPTER_VISIBLE_BOUNDS 36
#define CW_ADAPTER_SET_OPTIONS 39
#define CW_ADAPTER_ADD_CONSOLIDATED 52
#define CW_ADAPTER_ADD_LOGICAL_SIZE 62
#define CW_ADAPTER_ADD_PHYSICAL_BOUNDS 66
#define CW_ADAPTER_ADD_VISIBLE_BOUNDS 68
#define CW_ADAPTER_ADD_VISIBILITY 70

/* Option bit the window sets on a new window client adapter */
#define CW_ADAPTER_OPTIONS 0x400

/* Slots of the adapters the window client adapter hands out */
#define CW_SCALE_ADAPTER_ADD_CHANGED 12
#define CW_NAVIGATION_ADAPTER_BACK 7

/* The display adapter (client slot 7) the window layout reads its scales and orientation from */
#define CW_DISPLAY_ADAPTER_GET_ROTATION 3
#define CW_DISPLAY_ADAPTER_PUT_ROTATION 4
#define CW_DISPLAY_ADAPTER_ORIENTATION 5
#define CW_DISPLAY_ADAPTER_NATIVE_ORIENTATION 6
#define CW_DISPLAY_ADAPTER_DISPLAY_SCALE 7
#define CW_DISPLAY_ADAPTER_RASTER_SCALE 8
#define CW_DISPLAY_ADAPTER_SCALE_APPLIED 9
#define CW_DISPLAY_ADAPTER_ADD_ORIENTATION 10
#define CW_DISPLAY_ADAPTER_REMOVE_ORIENTATION 11
#define CW_DISPLAY_ADAPTER_REMOVE_SCALE 13

/* The application view adapter (client slot 4) */
#define CW_VIEW_ADAPTER_STATE 4
#define CW_VIEW_ADAPTER_LEFT_EDGE 5
#define CW_VIEW_ADAPTER_RIGHT_EDGE 6
#define CW_VIEW_ADAPTER_LOCK_SCREEN 9
#define CW_VIEW_ADAPTER_ADD_STATE_CHANGED 31

/* More slots of the window client adapter */
#define CW_ADAPTER_LOGICAL_SIZE 17
#define CW_ADAPTER_CLIENT_INITIALIZE 40

/* View state the application view adapter reports, packed as Windows posts it */
#define CW_MSG_VIEW_STATE 0x0271
#define CW_VIEW_FLAG_LOCK_SCREEN 0x1
#define CW_VIEW_FLAG_SCALE 0x2

/* Orientation values of DisplayOrientations that count as landscape */
#define CW_ORIENTATION_LANDSCAPE 1
#define CW_ORIENTATION_LANDSCAPE_FLIPPED 4

/* Window position flags OnLogicalSizeChanged resizes with */
#define CW_LOGICAL_SIZE_SWP_FLAGS (SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE)

/* Producer slots that hear when the window is enabled or disabled */
#define CW_PRODUCER_INPUT_ENABLED 13
#define CW_PRODUCER_WINDOW_ENABLED 7

/* Delegation input object of InputHost and the modes ConfigureNonSpatialInputDelegation gives it */
#define CW_DELEGATION_OBJECT_CONFIGURE 6
#define CW_DELEGATION_OBJECT_ENABLE 17
#define CW_DELEGATION_RESTORE 17
#define CW_DELEGATION_DELEGATE 18
#define CW_DELEGATION_STATICS_CREATE 6

/* Component display information state bits */
#define CW_CDI_RECEIVED 0x1
#define CW_CDI_PENDING 0x2

/* SetWindowPos flags Windows adds to the ones the adapter asks for */
#define CW_ADAPTER_SWP_FLAGS (SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER)

#ifndef WM_DWMCOMPOSITIONCHANGED
#define WM_DWMCOMPOSITIONCHANGED 0x031E
#endif

/* Why the shell consolidated the view, as its adapter reports it */
#define CW_CONSOLIDATED_BY_USER 2
#define CW_CONSOLIDATED_BY_APP 3

/* Host right that goes to the text input producer, and the producer's internal slots */
#define CW_HOST_RIGHTS_TEXT 0x2
#define CW_PRODUCER_DELEGATE_INPUT 17
#define CW_PRODUCER_CONFIGURE_RIGHTS 19
#define CW_DELEGATION_NON_SPATIAL 3

typedef BOOL (WINAPI *PFN_ONECORE_TRANSFORM_MODE)(VOID);

/* ApplicationViewBoundsMode_UseVisible */
#define CW_BOUNDS_USE_VISIBLE 0

/* Display affinities of SetWindowDisplayAffinity */
#define CW_AFFINITY_NONE 0
#define CW_AFFINITY_MONITOR 1

typedef BOOL (WINAPI *PFN_SET_DISPLAY_AFFINITY)(HWND, DWORD);

/* Errors Windows answers for view state it does not have outside an immersive view */
#define CW_E_NOT_FOUND HRESULT_FROM_WIN32(ERROR_NOT_FOUND)

/* TypedEventHandler<CoreWindow, X> for event args that only Windows.UI makes */
#define CW_WINDOW_HANDLER(Name, Iid)                                                                                     \
    struct __declspec(uuid(Iid)) __declspec(novtable) Name : IUnknown                                                    \
    {                                                                                                                    \
        virtual HRESULT STDMETHODCALLTYPE Invoke(wuc::ICoreWindow *Sender, IInspectable *Args) = 0;                       \
    };

CW_WINDOW_HANDLER(ICwContextMenuWindowHandler, "424a7a1d-5575-5a99-94ae-f051e10793a5")
CW_WINDOW_HANDLER(ICwSettingChangedHandler, "d3147847-8d69-5746-8a25-16fa4713403b")
CW_WINDOW_HANDLER(ICwDisplayChangedHandler, "8d57cdf5-11bd-5ef7-a14c-4aaa24761773")
CW_WINDOW_HANDLER(ICwViewStateChangedHandler, "1338640c-b0a7-5092-a369-8b07127a2dce")
CW_WINDOW_HANDLER(ICwConsolidatedHandler, "3aacfcab-c204-5b53-a7e2-58d1a57c260d")
CW_WINDOW_HANDLER(ICwComponentDisplayHandler, "560bdf38-2857-594f-b379-7336171ebdca")

#undef CW_WINDOW_HANDLER

/* Windows.UI.Core.IViewStateChangedEventArgs */
struct __declspec(uuid("ad5bfcd0-faac-4ab4-97be-097dc5b1126b")) __declspec(novtable) ICwViewStateChangedEventArgs : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_ViewState(UINT32 *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Orientation(UINT32 *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_AdjacentDisplayEdges(UINT32 *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Flags(UINT32 *Value) = 0;
};

/* Windows.UI.Core.IComponentDisplayInformationChangedEventArgs carries nothing past Handled */
struct __declspec(uuid("2e9ecf43-3fcf-4ff0-b90c-44f3b3b6c8cf")) __declspec(novtable) ICwComponentDisplayChangedEventArgs : IInspectable
{
};

/* Windows.UI.Core.IInputDelegatedEventArgs */
struct __declspec(uuid("294a4207-88a0-4753-898f-26edb6d54237")) __declspec(novtable) ICwInputDelegatedEventArgs : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_DelegationId(UINT32 *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsDelegating(boolean *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_DelegateWindowHandle(UINT64 *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_DelegateWindowHandle(UINT64 Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_SourceProcess(UINT32 *Value) = 0;
};

/* Windows.UI.Core.IWindowLayout */
struct __declspec(uuid("c9e2308f-ba3b-5707-a4ee-b1c4a4a8e273")) __declspec(novtable) ICwCoreWindowLayout : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE add_OrientationChanged(IUnknown *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_OrientationChanged(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_ScaleChanged(IUnknown *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_ScaleChanged(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_DesktopLegacyPositionChanged(IUnknown *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_DesktopLegacyPositionChanged(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_AutoRotationPreferences(UINT32 *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_AutoRotationPreferences(UINT32 Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_CurrentOrientation(UINT32 *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_NativeOrientation(UINT32 *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_DisplayScale(FLOAT *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_RasterizationScale(FLOAT *Value) = 0;
};

/* IWindowLayoutAdapterInterop: the window hands its layout the shell's display adapter */
struct __declspec(uuid("482462bd-3f10-48f1-a406-7bf22c9a3732")) __declspec(novtable) ICwLayoutAdapterInterop : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE SetDisplayClientAdapter(IUnknown *Adapter) = 0;
};

/* Windows.UI.Core.ISettingChangedEventArgs */
struct __declspec(uuid("39be6f23-75ad-4bb1-a873-7334b64dd997")) __declspec(novtable) ICwSettingChangedEventArgs : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_Action(UINT32 *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Category(HSTRING *Value) = 0;
};

/* Windows.UI.Core.IDisplayChangedEventArgs */
struct __declspec(uuid("821b877f-178d-47fa-8983-87449a87e794")) __declspec(novtable) ICwDisplayChangedEventArgs : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_BitsPerPixel(UINT32 *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Size(wf::Size *Value) = 0;
};

/* Windows.UI.Core.IApplicationViewConsolidatedEventArgsInternal */
struct __declspec(uuid("d0e0bc3c-cffa-4ad7-92a9-b865985bb8c5")) __declspec(novtable) ICwConsolidatedEventArgs : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_ConsolidatedFlags(UINT32 *Value) = 0;
};

/* What the shell's window client adapter passes with Consolidated */
struct __declspec(uuid("60146845-af73-40c5-8e8f-5241486bcc07")) __declspec(novtable) ICwAdapterConsolidatedArgs : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_Reason(INT32 *Value) = 0;
};

using CwWindowObjectHandler = wf::ITypedEventHandler<wuc::CoreWindow *, IInspectable *>;
using CwWindowKeyHandler = wf::ITypedEventHandler<wuc::CoreWindow *, wuc::KeyEventArgs *>;
using CwWindowArgsHandler = wf::ITypedEventHandler<wuc::CoreWindow *, wuc::CoreWindowEventArgs *>;

/* Windows.UI.Core.IInternalCoreWindow */
struct __declspec(uuid("42a17e3d-7171-439a-b1fa-a31b7b957489")) __declspec(novtable) ICwInternalWindow : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_MouseDevice(IInspectable **Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ApplicationViewState(UINT32 *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ApplicationViewOrientation(UINT32 *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_AdjacentDisplayEdges(UINT32 *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsOnLockScreen(boolean *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_PointerVisualizationSettings(IInspectable **Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_CoreWindowResizeManager(IInspectable **Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsScreenCaptureEnabled(boolean *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_IsScreenCaptureEnabled(boolean Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_SuppressSystemOverlays(INT32 *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_SuppressSystemOverlays(INT32 Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_ThemeChanged(CW_THEME_HANDLER *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_ThemeChanged(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_ContextMenuRequested(ICwContextMenuWindowHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_ContextMenuRequested(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_DisplayChanged(ICwDisplayChangedHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_DisplayChanged(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_Consolidated(ICwConsolidatedHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_Consolidated(EventRegistrationToken Token) = 0;
};

/* Windows.UI.Core.IInternalCoreWindow2 */
struct __declspec(uuid("c12779d8-85d2-43e5-901a-95dd4f8ecba3")) __declspec(novtable) ICwInternalWindow2 : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_LayoutBounds(wf::Rect *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_VisibleBounds(wf::Rect *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_DesiredBoundsMode(INT32 *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDesiredBoundsMode(INT32 Mode, boolean *Success) = 0;
    virtual HRESULT STDMETHODCALLTYPE OnVisibleBoundsChange() = 0;
    virtual HRESULT STDMETHODCALLTYPE add_LayoutBoundsChanged(CwWindowObjectHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_LayoutBoundsChanged(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_VisibleBoundsChanged(CwWindowObjectHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_VisibleBoundsChanged(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_SysKeyDown(CwWindowKeyHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_SysKeyDown(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_SysKeyUp(CwWindowKeyHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_SysKeyUp(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_WindowPositionChanged(CwWindowObjectHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_WindowPositionChanged(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_SettingChanged(ICwSettingChangedHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_SettingChanged(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_ViewStateChanged(ICwViewStateChangedHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_ViewStateChanged(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_Destroying(CwWindowArgsHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_Destroying(EventRegistrationToken Token) = 0;
};

/* Windows.UI.Core.IInternalCoreWindow4 */
struct __declspec(uuid("205ee45c-ad7c-425f-9c19-0f2c0861be77")) __declspec(novtable) ICwInternalWindow4 : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE OnResizeStarted() = 0;
    virtual HRESULT STDMETHODCALLTYPE OnResizeCompleted() = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ComponentDisplayInformation(IInspectable **Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_ComponentDisplayInformationChanged(ICwComponentDisplayHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_ComponentDisplayInformationChanged(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ComponentDisplayInformationPrivate(IInspectable **Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE ConfigureGetBoundsBehavior(INT32 Behavior) = 0;
    virtual HRESULT STDMETHODCALLTYPE ConfigureComponentDisplayInformationBehavior(INT32 Behavior) = 0;
    virtual HRESULT STDMETHODCALLTYPE ConfigureSetFocusBehaviorOnWindowActivated(INT32 Behavior) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_MoveSizeLoopStarted(CwWindowObjectHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_MoveSizeLoopStarted(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_MoveSizeLoopCompleted(CwWindowObjectHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_MoveSizeLoopCompleted(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE ConfigureHostRightsForComponent(UINT32 Rights, UINT32 Mask) = 0;
};

/* Windows.UI.Core.IInternalCoreWindow5 */
struct __declspec(uuid("d6959d35-300c-4b32-a2a7-193be6508e14")) __declspec(novtable) ICwInternalWindow5 : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE OnActivationStateChange(INT32 Mode, INT32 DescendentMode, UINT32 ViewId) = 0;
    virtual HRESULT STDMETHODCALLTYPE RegisterComponent(boolean Register) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_DescendentActivationMode(INT32 *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_ComponentInputConfigured(CwWindowObjectHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_ComponentInputConfigured(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPrivateCoreInput(IInspectable **Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetIsComponent(boolean *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE ConfigureNonSpatialInputDelegation(UINT32 Id, boolean Delegate) = 0;
};


namespace
{
    template <class Args>
    using WindowHandler = wf::ITypedEventHandler<wuc::CoreWindow *, Args *>;

    using PointerHandler = WindowHandler<wuc::PointerEventArgs>;
    using RedirectHandler = wf::ITypedEventHandler<wuc::ICorePointerRedirector *, wuc::PointerEventArgs *>;
    using ResizeHandler = wf::ITypedEventHandler<wuc::CoreWindow *, IInspectable *>;

    FARPROC
    UserExport(
        _In_ LPCSTR Name) noexcept
    {
        HMODULE User32 = GetModuleHandleW(L"user32.dll");
        return User32 ? GetProcAddress(User32, Name) : nullptr;
    }

    HINSTANCE
    ModuleInstance() noexcept
    {
        HMODULE Module = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&ModuleInstance), &Module);
        return Module;
    }

    /* Immersive windows need an app with package identity, as Windows only gives immersive bands to apps */
    bool
    HasPackageIdentity() noexcept
    {
        HMODULE Kernel = GetModuleHandleW(L"kernel32.dll");
        auto GetName = Kernel ? (PFN_GET_PACKAGE_NAME)GetProcAddress(Kernel, "GetCurrentPackageFullName") : nullptr;
        UINT32 Length = 0;

        return GetName && GetName(&Length, nullptr) == ERROR_INSUFFICIENT_BUFFER;
    }

    HRESULT
    Fail(
        _In_ HRESULT Error) noexcept
    {
        RoOriginateError(Error, nullptr);
        return Error;
    }

    /* The host provider UI Automation clients reach the window through; it has no class name */
    class AutomationHost final : public rt::Object<AutomationHost, IInspectable>
    {
    public:
        static const wchar_t *ClassName() { return L""; }
        static bool Agile() noexcept { return false; }
    };

    /** @brief Windows.UI.Core.SettingChangedEventArgs; Handled starts out set, as on Windows */
    class SettingChangedArgs final : public rt::Object<SettingChangedArgs, ICwSettingChangedEventArgs, wuc::ICoreWindowEventArgs>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Core.SettingChangedEventArgs"; }
        static bool Agile() noexcept { return false; }

        ~SettingChangedArgs()
        {
            WindowsDeleteString(m_Category);
        }

        /* A missing or empty category is kept as an empty string */
        HRESULT
        Initialize(
            _In_ UINT32 Action,
            _In_opt_ PCWSTR Category) noexcept
        {
            PCWSTR Text = Category ? Category : L"";
            m_Action = Action;
            return WindowsCreateString(Text, (UINT32)wcslen(Text), &m_Category);
        }

        STDMETHODIMP
        get_Action(
            UINT32 *Value) override
        {
            *Value = m_Action;
            return S_OK;
        }

        STDMETHODIMP
        get_Category(
            HSTRING *Value) override
        {
            return WindowsDuplicateString(m_Category, Value);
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
        UINT32 m_Action = 0;
        HSTRING m_Category = nullptr;
        boolean m_Handled = TRUE;
    };

    /** @brief Windows.UI.Core.DisplayChangedEventArgs, from WM_DISPLAYCHANGE */
    class DisplayChangedArgs final : public rt::Object<DisplayChangedArgs, ICwDisplayChangedEventArgs, wuc::ICoreWindowEventArgs>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Core.DisplayChangedEventArgs"; }
        static bool Agile() noexcept { return false; }

        DisplayChangedArgs(
            _In_ UINT32 BitsPerPixel,
            _In_ wf::Size Size) noexcept : m_BitsPerPixel(BitsPerPixel), m_Size(Size)
        {
        }

        STDMETHODIMP
        get_BitsPerPixel(
            UINT32 *Value) override
        {
            *Value = m_BitsPerPixel;
            return S_OK;
        }

        STDMETHODIMP
        get_Size(
            wf::Size *Value) override
        {
            *Value = m_Size;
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
        UINT32 m_BitsPerPixel;
        wf::Size m_Size;
        boolean m_Handled = FALSE;
    };

    /** @brief Windows.UI.Core.ApplicationViewConsolidatedEventArgsInternal */
    class ConsolidatedArgs final : public rt::Object<ConsolidatedArgs, ICwConsolidatedEventArgs>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Core.ApplicationViewConsolidatedEventArgsInternal"; }
        static bool Agile() noexcept { return false; }

        explicit ConsolidatedArgs(
            _In_ UINT32 Flags) noexcept : m_Flags(Flags)
        {
        }

        STDMETHODIMP
        get_ConsolidatedFlags(
            UINT32 *Value) override
        {
            *Value = m_Flags;
            return S_OK;
        }

    private:
        UINT32 m_Flags;
    };

    /* ICoreWindowEventArgs for the window's own args classes; Handled starts as the class wants it */
    class WindowEventArgsBase : public wuc::ICoreWindowEventArgs
    {
    public:
        using RtInterface = wuc::ICoreWindowEventArgs;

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
            m_Handled = Value != FALSE;
            return S_OK;
        }

    protected:
        boolean m_Handled = FALSE;
    };

    /** @brief Windows.UI.Core.ViewStateChangedEventArgs; Handled starts out set */
    class ViewStateChangedArgs final : public rt::Object<ViewStateChangedArgs, ICwViewStateChangedEventArgs, WindowEventArgsBase>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Core.ViewStateChangedEventArgs"; }
        static bool Agile() noexcept { return false; }
        static constexpr ULONG WeakReferenceSlot = 1;

        ViewStateChangedArgs(
            _In_ UINT32 ViewState,
            _In_ UINT32 Orientation,
            _In_ UINT32 Edges,
            _In_ UINT32 Flags) noexcept : m_ViewState(ViewState), m_Orientation(Orientation), m_Edges(Edges), m_Flags(Flags)
        {
            m_Handled = TRUE;
        }

        STDMETHODIMP
        get_ViewState(
            UINT32 *Value) override
        {
            *Value = m_ViewState;
            return S_OK;
        }

        STDMETHODIMP
        get_Orientation(
            UINT32 *Value) override
        {
            *Value = m_Orientation;
            return S_OK;
        }

        STDMETHODIMP
        get_AdjacentDisplayEdges(
            UINT32 *Value) override
        {
            *Value = m_Edges;
            return S_OK;
        }

        STDMETHODIMP
        get_Flags(
            UINT32 *Value) override
        {
            *Value = m_Flags;
            return S_OK;
        }

    private:
        const UINT32 m_ViewState;
        const UINT32 m_Orientation;
        const UINT32 m_Edges;
        const UINT32 m_Flags;
    };

    /** @brief Windows.UI.Core.ComponentDisplayInformationChangedEventArgs */
    class ComponentDisplayChangedArgs final
        : public rt::Object<ComponentDisplayChangedArgs, ICwComponentDisplayChangedEventArgs, WindowEventArgsBase>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Core.ComponentDisplayInformationChangedEventArgs"; }
        static bool Agile() noexcept { return false; }
        static constexpr ULONG WeakReferenceSlot = 1;
    };

    /** @brief Windows.UI.Core.InputDelegatedEventArgs; a handler names the window that takes the input */
    class InputDelegatedArgs final : public rt::Object<InputDelegatedArgs, ICwInputDelegatedEventArgs, WindowEventArgsBase>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Core.InputDelegatedEventArgs"; }
        static bool Agile() noexcept { return false; }
        static constexpr ULONG WeakReferenceSlot = 1;

        InputDelegatedArgs(
            _In_ UINT32 Id,
            _In_ UINT32 SourceProcess,
            _In_ bool Delegating) noexcept : m_Id(Id), m_SourceProcess(SourceProcess), m_Delegating(Delegating)
        {
        }

        STDMETHODIMP
        get_DelegationId(
            UINT32 *Value) override
        {
            *Value = m_Id;
            return S_OK;
        }

        STDMETHODIMP
        get_IsDelegating(
            boolean *Value) override
        {
            *Value = m_Delegating;
            return S_OK;
        }

        STDMETHODIMP
        get_DelegateWindowHandle(
            UINT64 *Value) override
        {
            *Value = m_DelegateWindow;
            return S_OK;
        }

        STDMETHODIMP
        put_DelegateWindowHandle(
            UINT64 Value) override
        {
            m_DelegateWindow = Value;
            return S_OK;
        }

        STDMETHODIMP
        get_SourceProcess(
            UINT32 *Value) override
        {
            *Value = m_SourceProcess;
            return S_OK;
        }

    private:
        const UINT32 m_Id;
        const UINT32 m_SourceProcess;
        const bool m_Delegating;
        UINT64 m_DelegateWindow = 0;
    };

    /*
     * Windows.UI.Core.WindowLayout of a CoreWindow. Scales and orientation come from the display
     * adapter the shell hands over; without one the window's own scale stands in.
     */
    class CoreWindowLayout final : public rt::Object<CoreWindowLayout, ICwCoreWindowLayout, rt::Cloaked<ICwLayoutAdapterInterop>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Core.WindowLayout"; }

        static std::span<const IID>
        IidList() noexcept
        {
            static constexpr IID List[] = { __uuidof(ICwCoreWindowLayout), __uuidof(IWeakReferenceSource) };
            return List;
        }

        explicit CoreWindowLayout(
            _In_ HWND Window) noexcept : m_Window(Window)
        {
        }

        STDMETHODIMP
        SetDisplayClientAdapter(
            IUnknown *Adapter) override
        {
            m_Adapter = Adapter;
            return S_OK;
        }

        STDMETHODIMP
        add_OrientationChanged(
            IUnknown *Handler,
            EventRegistrationToken *Token) override
        {
            return Forward(CW_DISPLAY_ADAPTER_ADD_ORIENTATION, Handler, Token);
        }

        STDMETHODIMP
        remove_OrientationChanged(
            EventRegistrationToken Token) override
        {
            return ForwardRemove(CW_DISPLAY_ADAPTER_REMOVE_ORIENTATION, Token);
        }

        STDMETHODIMP
        add_ScaleChanged(
            IUnknown *Handler,
            EventRegistrationToken *Token) override
        {
            return Forward(CW_SCALE_ADAPTER_ADD_CHANGED, Handler, Token);
        }

        STDMETHODIMP
        remove_ScaleChanged(
            EventRegistrationToken Token) override
        {
            return ForwardRemove(CW_DISPLAY_ADAPTER_REMOVE_SCALE, Token);
        }

        /* Kept only while a display adapter is set; nothing in a CoreWindow raises it */
        STDMETHODIMP
        add_DesktopLegacyPositionChanged(
            IUnknown *Handler,
            EventRegistrationToken *Token) override
        {
            if (!m_Adapter)
                return S_OK;
            if (!Handler)
                return E_INVALIDARG;
            return m_LegacyPositionChanged.Add(reinterpret_cast<cwcomp::IInspectableEventHandler *>(Handler), Token);
        }

        STDMETHODIMP
        remove_DesktopLegacyPositionChanged(
            EventRegistrationToken Token) override
        {
            return m_Adapter ? m_LegacyPositionChanged.Remove(Token) : S_OK;
        }

        STDMETHODIMP
        get_AutoRotationPreferences(
            UINT32 *Value) override
        {
            *Value = 0;
            return ReadAdapter(CW_DISPLAY_ADAPTER_GET_ROTATION, Value);
        }

        STDMETHODIMP
        put_AutoRotationPreferences(
            UINT32 Value) override
        {
            typedef HRESULT (STDMETHODCALLTYPE *PFN_PUT_UINT)(IUnknown *, UINT32);
            if (!m_Adapter)
                return S_OK;
            auto Table = *reinterpret_cast<PFN_PUT_UINT *const *>(m_Adapter.Get());
            return Table[CW_DISPLAY_ADAPTER_PUT_ROTATION](m_Adapter.Get(), Value);
        }

        STDMETHODIMP
        get_CurrentOrientation(
            UINT32 *Value) override
        {
            *Value = 0;
            return ReadAdapter(CW_DISPLAY_ADAPTER_ORIENTATION, Value);
        }

        STDMETHODIMP
        get_NativeOrientation(
            UINT32 *Value) override
        {
            *Value = 0;
            return ReadAdapter(CW_DISPLAY_ADAPTER_NATIVE_ORIENTATION, Value);
        }

        STDMETHODIMP
        get_DisplayScale(
            FLOAT *Value) override
        {
            FLOAT Raster = 0.0f;
            ReadScales(Value, &Raster);
            return S_OK;
        }

        STDMETHODIMP
        get_RasterizationScale(
            FLOAT *Value) override
        {
            FLOAT Display = 0.0f;
            ReadScales(&Display, Value);
            return S_OK;
        }

    private:
        HRESULT
        Forward(
            _In_ ULONG Slot,
            _In_ IUnknown *Handler,
            _Out_ EventRegistrationToken *Token)
        {
            typedef HRESULT (STDMETHODCALLTYPE *PFN_ADD)(IUnknown *, IUnknown *, EventRegistrationToken *);
            if (!m_Adapter)
                return S_OK;
            auto Table = *reinterpret_cast<PFN_ADD *const *>(m_Adapter.Get());
            return Table[Slot](m_Adapter.Get(), Handler, Token);
        }

        HRESULT
        ForwardRemove(
            _In_ ULONG Slot,
            _In_ EventRegistrationToken Token)
        {
            typedef HRESULT (STDMETHODCALLTYPE *PFN_REMOVE)(IUnknown *, EventRegistrationToken);
            if (!m_Adapter)
                return S_OK;
            auto Table = *reinterpret_cast<PFN_REMOVE *const *>(m_Adapter.Get());
            return Table[Slot](m_Adapter.Get(), Token);
        }

        HRESULT
        ReadAdapter(
            _In_ ULONG Slot,
            _Out_ UINT32 *Value)
        {
            typedef HRESULT (STDMETHODCALLTYPE *PFN_GET_UINT)(IUnknown *, UINT32 *);
            if (!m_Adapter)
                return S_OK;
            auto Table = *reinterpret_cast<PFN_GET_UINT *const *>(m_Adapter.Get());
            return Table[Slot](m_Adapter.Get(), Value);
        }

        /* The adapter's pair is used only when both reads work and neither is zero */
        void
        ReadScales(
            _Out_ FLOAT *Display,
            _Out_ FLOAT *Raster)
        {
            typedef HRESULT (STDMETHODCALLTYPE *PFN_GET_FLOAT)(IUnknown *, FLOAT *);
            *Display = 0.0f;
            *Raster = 0.0f;
            if (m_Adapter)
            {
                auto Table = *reinterpret_cast<PFN_GET_FLOAT *const *>(m_Adapter.Get());
                if (SUCCEEDED(Table[CW_DISPLAY_ADAPTER_DISPLAY_SCALE](m_Adapter.Get(), Display)) &&
                    SUCCEEDED(Table[CW_DISPLAY_ADAPTER_RASTER_SCALE](m_Adapter.Get(), Raster)) && *Display != 0.0f && *Raster != 0.0f)
                {
                    return;
                }
            }
            *Display = CwScaleForWindow(m_Window);
            *Raster = *Display;
        }

        const HWND m_Window;
        rt::ComPtr<IUnknown> m_Adapter;
        rt::EventSource<cwcomp::IInspectableEventHandler> m_LegacyPositionChanged{ rt::EventWrap::Direct };
    };

    struct ThreadWindow
    {
        DWORD ThreadId;
        CoreWindow *Window;
    };

    std::mutex RegistryLock;
    std::vector<ThreadWindow> Registry;
}

class CoreWindow final : public rt::Object<CoreWindow, wuc::ICoreWindow, wuc::ICoreWindow2, wuc::ICoreWindow3, wuc::ICoreWindow4,
                                           wuc::ICoreWindow5, ICoreWindowKeyboardInput, wuc::ICorePointerRedirector,
                                           wuc::ICoreWindowWithContext, ICoreWindowIdentity, rt::Cloaked<ICoreWindowInterop>,
                                           rt::Cloaked<IWindowContextPartner>, rt::Cloaked<IInternalWindowAggregate>,
                                           rt::Cloaked<ICoreWindowAdapterInterop>, rt::Cloaked<ICwTextInputConsumer>,
                                           rt::Cloaked<ICwInternalWindow>, rt::Cloaked<ICwInternalWindow2>,
                                           rt::Cloaked<ICwInternalWindow3>, rt::Cloaked<ICwInternalWindow4>,
                                           rt::Cloaked<ICwInternalWindow5>,
                                           rt::Cloaked<ICoreWindowComponentInterop>, rt::Cloaked<ICwInputSiteProvider>,
                                           rt::Cloaked<ICwInternalWindowFocus>>
{
    using DepartOperation = rt::AsyncOperation<wf::IAsyncOperation<bool>>;

    struct PendingDepart
    {
        GUID Sequence;
        rt::ComPtr<DepartOperation> Operation;
    };

public:
    static const wchar_t *ClassName() { return L"Windows.UI.Core.CoreWindow"; }
    static bool Agile() noexcept { return false; }

    static std::span<const IID>
    IidList() noexcept
    {
        static const IID List[] = {
            __uuidof(wuc::ICoreWindow),           __uuidof(IWeakReferenceSource),   __uuidof(wuc::ICoreWindow2),
            __uuidof(wuc::ICoreWindow3),          __uuidof(wuc::ICoreWindow4),      __uuidof(wuc::ICoreWindow5),
            __uuidof(ICoreWindowKeyboardInput),   __uuidof(wuc::ICorePointerRedirector), __uuidof(wuc::ICoreWindowWithContext),
            __uuidof(ICoreWindowIdentity),        IID_IMarshal,
        };
        return List;
    }

    CoreWindow(
        INT32 Type,
        wuc::ICoreDispatcher *Dispatcher) noexcept
        : m_Type(Type), m_ThreadId(GetCurrentThreadId()), m_Dispatcher(Dispatcher), m_DispatcherObject(CwDispatcherObject(Dispatcher))
    {
    }

    ~CoreWindow()
    {
        CloseInputSite();
        if (m_Marshaler)
            m_Marshaler->Release();
    }

    /* Marshals as itself within the process, like the other objects of this module but without IAgileObject */
    HRESULT
    QueryExtra(
        REFIID Iid,
        void **Result)
    {
        if (!IsEqualIID(Iid, IID_IMarshal))
            return E_NOINTERFACE;
        if (!m_Marshaler)
        {
            const HRESULT Status = CoCreateFreeThreadedMarshaler(static_cast<wuc::ICoreWindow *>(this), &m_Marshaler);
            if (FAILED(Status))
                return Status;
        }
        return m_Marshaler->QueryInterface(Iid, Result);
    }

    /* The window goes with the last reference, from its own thread */
    /* The window still raises its events while it goes */
    void
    FinalRelease()
    {
        Unregister();
        if (!m_Window || !IsWindow(m_Window))
            return;
        if (GetCurrentThreadId() == m_ThreadId)
        {
            DestroyWindow(m_Window);
            return;
        }
        SetWindowLongPtrW(m_Window, CW_WINDOW_SLOT, 0);
        PostMessageW(m_Window, CW_MSG_DESTROY, 0, 0);
    }

    HRESULT
    Initialize(
        _In_ PCWSTR Title,
        _In_ INT32 X,
        _In_ INT32 Y,
        _In_ INT32 Width,
        _In_ INT32 Height)
    {
        const bool Desktop = m_Type == CwNotImmersive;
        DWORD Style = Desktop ? WS_POPUP : WS_OVERLAPPEDWINDOW;
        /*
         * No redirection surface, as on Windows: a target that is not topmost (XAML's) is
         * composed under the redirected content, so a painted surface would hide it.
         */
        DWORD ExStyle = WS_EX_NOREDIRECTIONBITMAP | (Desktop ? 0 : WS_EX_APPWINDOW);

        if (!RegisterWindowClass())
            return HRESULT_FROM_WIN32(GetLastError());

        /* Sizes during creation count as the window's own, as in island transform mode they must */
        m_InLogicalSize = true;
        m_Window = CreateWindowExW(ExStyle, CW_CLASS_NAME, Title, Style, X, Y, Width, Height, nullptr, nullptr, ModuleInstance(), this);
        m_InLogicalSize = false;
        if (!m_Window)
        {
            const DWORD Error = GetLastError();
            return Fail(Error ? HRESULT_FROM_WIN32(Error) : E_FAIL);
        }

        m_Layout = rt::Make<CoreWindowLayout>(m_Window);
        if (!m_Layout)
            return E_OUTOFMEMORY;
        InitializeInputSystem();

        CwSetWindowPolicy(m_DispatcherObject);
        CwCreateCursor(wuc::CoreCursorType_Arrow, 0, m_Cursor.Put());
        ReloadCursor();
        GetCursorPos(&m_MouseScreen);
        Register();
        return S_OK;
    }

    /* Closes the window as Close and WM_CLOSE do: the dispatcher stops and the thread loses its window */
    void
    Shutdown() noexcept
    {
        if (m_ShutDown)
            return;
        m_ShutDown = true;
        Unregister();
        CwTerminateDispatcher(m_DispatcherObject);
    }

    static LRESULT CALLBACK
    WindowProc(
        _In_ HWND Window,
        _In_ UINT Message,
        _In_ WPARAM WParam,
        _In_ LPARAM LParam)
    {
        if (Message == WM_NCCREATE)
        {
            auto Create = reinterpret_cast<CREATESTRUCTW *>(LParam);
            auto Self = static_cast<CoreWindow *>(Create->lpCreateParams);
            Self->m_Window = Window;
            SetWindowLongPtrW(Window, CW_WINDOW_SLOT, reinterpret_cast<LONG_PTR>(Self));
        }

        if (Message == CW_MSG_DESTROY)
        {
            DestroyWindow(Window);
            return 0;
        }

        auto Self = reinterpret_cast<CoreWindow *>(GetWindowLongPtrW(Window, CW_WINDOW_SLOT));
        if (!Self)
            return DefWindowProcW(Window, Message, WParam, LParam);

        /* Handlers may let go of the window while it handles a message */
        rt::ComPtr<CoreWindow> Keep(Self);
        LRESULT Result = 0;
        if (Self->HandleMessage(Message, WParam, LParam, &Result))
            return Result;
        return DefWindowProcW(Window, Message, WParam, LParam);
    }

    /* ICoreWindow */
    STDMETHODIMP
    get_AutomationHostProvider(
        IInspectable **Value) override
    {
        HRESULT Status = CheckAccess();
        if (FAILED(Status))
            return Status;
        if (!Value)
            return E_POINTER;
        if (!m_Automation)
        {
            m_Automation = rt::Adopt<IInspectable>(static_cast<IInspectable *>(new (std::nothrow) AutomationHost()));
            if (!m_Automation)
                return E_OUTOFMEMORY;
        }
        return m_Automation.CopyTo(Value);
    }

    /* The client area in screen coordinates, in device independent pixels */
    STDMETHODIMP
    get_Bounds(
        wf::Rect *Value) override
    {
        HRESULT Status = CheckAccess();
        if (FAILED(Status))
            return Status;
        if (!Value)
            return E_POINTER;
        *Value = ClientBounds();
        return S_OK;
    }

    STDMETHODIMP
    get_CustomProperties(
        wfc::IPropertySet **Value) override
    {
        typedef HRESULT (WINAPI *PFN_CREATE_PROPERTY_SET)(wfc::IPropertySet **);
        HRESULT Status = CheckAccess();
        if (FAILED(Status))
            return Status;
        if (!Value)
            return E_POINTER;
        if (!m_Properties)
        {
            HMODULE Types = LoadLibraryW(L"wintypes.dll");
            auto Create = Types ? (PFN_CREATE_PROPERTY_SET)GetProcAddress(Types, "RoCreateNonAgilePropertySet") : nullptr;
            if (!Create)
                return E_NOTIMPL;
            Status = Create(m_Properties.Put());
            if (FAILED(Status))
                return Status;
        }
        return m_Properties.CopyTo(Value);
    }

    STDMETHODIMP
    get_Dispatcher(
        wuc::ICoreDispatcher **Value) override
    {
        if (!Value)
            return E_POINTER;
        return m_Dispatcher.CopyTo(Value);
    }

    STDMETHODIMP
    get_FlowDirection(
        wuc::CoreWindowFlowDirection *Value) override
    {
        HRESULT Status = CheckAccess();
        if (FAILED(Status))
            return Status;
        if (!Value)
            return E_POINTER;
        *Value = GetWindowLongPtrW(m_Window, GWL_EXSTYLE) & WS_EX_LAYOUTRTL ? wuc::CoreWindowFlowDirection_RightToLeft
                                                                             : wuc::CoreWindowFlowDirection_LeftToRight;
        return S_OK;
    }

    /* Any value other than the current direction flips it */
    STDMETHODIMP
    put_FlowDirection(
        wuc::CoreWindowFlowDirection Value) override
    {
        HRESULT Status = CheckAccess();
        if (FAILED(Status))
            return Status;
        const LONG_PTR ExStyle = GetWindowLongPtrW(m_Window, GWL_EXSTYLE);
        const INT32 Current = ExStyle & WS_EX_LAYOUTRTL ? 1 : 0;
        if ((INT32)Value != Current)
            SetWindowLongPtrW(m_Window, GWL_EXSTYLE, ExStyle ^ WS_EX_LAYOUTRTL);
        return S_OK;
    }

    STDMETHODIMP
    get_IsInputEnabled(
        boolean *Value) override
    {
        HRESULT Status = CheckAccess();
        if (FAILED(Status))
            return Status;
        if (!Value)
            return E_POINTER;
        *Value = IsWindowEnabled(m_Window) != FALSE;
        return S_OK;
    }

    /* The window is only enabled again when nobody else disabled it; enabling gives it the focus */
    STDMETHODIMP
    put_IsInputEnabled(
        boolean Value) override
    {
        HRESULT Status = CheckAccess();
        if (FAILED(Status))
            return Status;
        m_AppDisabled = !Value;
        if (!m_ShellDisabled && !m_OtherDisabled)
        {
            m_SettingEnabled = true;
            ::EnableWindow(m_Window, Value != FALSE);
            m_SettingEnabled = false;
            if (Value)
                SetFocus(m_Window);
        }
        NotifyProducerEnabled(Value != FALSE);
        return S_OK;
    }

    STDMETHODIMP
    get_PointerCursor(
        wuc::ICoreCursor **Value) override
    {
        HRESULT Status = CheckAccess();
        if (FAILED(Status))
            return Status;
        if (!Value)
            return E_POINTER;
        *Value = nullptr;
        if (!m_Cursor && !m_CursorHidden)
            return Fail(E_UNEXPECTED);
        return m_Cursor.CopyTo(Value);
    }

    /* The cursor applies at once; one without a Win32 cursor is kept but refused */
    STDMETHODIMP
    put_PointerCursor(
        wuc::ICoreCursor *Value) override
    {
        HRESULT Status = CheckAccess();
        if (FAILED(Status))
            return Status;
        if (!Value)
        {
            SetCursor(nullptr);
            m_CursorHidden = true;
        }
        else if (HCURSOR Handle = CwCursorHandle(Value))
        {
            SetCursor(Handle);
            m_CursorHidden = false;
        }
        else
        {
            Status = E_INVALIDARG;
        }
        m_Cursor = Value;
        return Status;
    }

    /* The pointer in screen coordinates, in device independent pixels */
    STDMETHODIMP
    get_PointerPosition(
        wf::Point *Value) override
    {
        POINT Cursor;
        HRESULT Status = CheckAccess();
        if (FAILED(Status))
            return Status;
        if (!Value)
            return E_POINTER;
        if (!GetCursorPos(&Cursor))
            return HRESULT_FROM_WIN32(GetLastError());
        const FLOAT Scale = CwScaleForWindow(m_Window);
        *Value = { Cursor.x / Scale, Cursor.y / Scale };
        return S_OK;
    }

    STDMETHODIMP
    get_Visible(
        boolean *Value) override
    {
        HRESULT Status = CheckAccess();
        if (FAILED(Status))
            return Status;
        if (!Value)
            return E_POINTER;
        *Value = m_Visible;
        return S_OK;
    }

    /* A desktop window is shown without taking the activation; an immersive one is brought forward */
    STDMETHODIMP
    Activate() override
    {
        if (!m_ActivateReported)
        {
            CHAR Text[96];

            m_ActivateReported = true;
            wsprintfA(Text, "windows.ui: CoreWindow %p activated, type %d\n", m_Window, m_Type);
            OutputDebugStringA(Text);
        }
        if (m_Type != CwNotImmersive)
        {
            HRESULT Status = CheckAccess();
            if (FAILED(Status))
                return Status;
            ShowWindow(m_Window, SW_SHOW);
            SetForegroundWindow(m_Window);
            return S_OK;
        }
        ShowWindow(m_Window, SW_SHOWNOACTIVATE);
        return S_OK;
    }

    STDMETHODIMP
    Close() override
    {
        HRESULT Status = CheckAccess();
        if (FAILED(Status))
            return Status;
        Shutdown();
        return S_OK;
    }

    STDMETHODIMP
    GetAsyncKeyState(
        ws::VirtualKey Key,
        wuc::CoreVirtualKeyStates *State) override
    {
        HRESULT Status = CheckAccess();
        if (FAILED(Status))
            return Status;
        if (!State)
            return E_POINTER;
        *State = KeyStates(::GetAsyncKeyState((int)Key));
        return S_OK;
    }

    STDMETHODIMP
    GetKeyState(
        ws::VirtualKey Key,
        wuc::CoreVirtualKeyStates *State) override
    {
        HRESULT Status = CheckAccess();
        if (FAILED(Status))
            return Status;
        if (!State)
            return E_POINTER;
        if (m_Producer)
            return CwProducerKeyState(m_Producer.Get(), Key, State);
        *State = KeyStates(::GetKeyState((int)Key));
        return S_OK;
    }

    STDMETHODIMP
    ReleasePointerCapture() override
    {
        HRESULT Status = CheckAccess();
        if (FAILED(Status))
            return Status;
        m_ImplicitCapture = false;
        if (!ReleaseCapture())
            return HRESULT_FROM_WIN32(GetLastError());
        return S_OK;
    }

    /*
     * Capturing again does not count as losing the capture. A desktop window loses it again right
     * away, as Windows' pointer input takes it back from such a window.
     */
    STDMETHODIMP
    SetPointerCapture() override
    {
        HRESULT Status = CheckAccess();
        if (FAILED(Status))
            return Status;
        m_ImplicitCapture = false;
        m_IgnoreCaptureChange = true;
        SetCapture(m_Window);
        m_IgnoreCaptureChange = false;
        if (m_Type == CwNotImmersive)
            PostMessageW(m_Window, CW_MSG_DROP_CAPTURE, 0, 0);
        return S_OK;
    }

#define CW_EVENT(Name, Handler, Source)                                                                                  \
    STDMETHODIMP add_##Name(Handler *Callback, EventRegistrationToken *Token) override                                   \
    {                                                                                                                    \
        HRESULT Status = CheckAccess();                                                                                  \
        if (FAILED(Status))                                                                                              \
            return Status;                                                                                               \
        return Source.Add(Callback, Token);                                                                              \
    }                                                                                                                    \
    STDMETHODIMP remove_##Name(EventRegistrationToken Token) override                                                    \
    {                                                                                                                    \
        return Source.Remove(Token);                                                                                     \
    }

    CW_EVENT(Activated, WindowHandler<wuc::WindowActivatedEventArgs>, m_Activated)
    CW_EVENT(AutomationProviderRequested, WindowHandler<wuc::AutomationProviderRequestedEventArgs>, m_AutomationRequested)
    CW_EVENT(CharacterReceived, WindowHandler<wuc::CharacterReceivedEventArgs>, m_CharacterReceived)
    CW_EVENT(Closed, WindowHandler<wuc::CoreWindowEventArgs>, m_Closed)
    CW_EVENT(InputEnabled, WindowHandler<wuc::InputEnabledEventArgs>, m_InputEnabled)
    CW_EVENT(KeyDown, WindowHandler<wuc::KeyEventArgs>, m_KeyDown)
    CW_EVENT(KeyUp, WindowHandler<wuc::KeyEventArgs>, m_KeyUp)
    CW_EVENT(PointerCaptureLost, PointerHandler, m_PointerCaptureLost)
    CW_EVENT(PointerEntered, PointerHandler, m_PointerEntered)
    CW_EVENT(PointerExited, PointerHandler, m_PointerExited)
    CW_EVENT(PointerMoved, PointerHandler, m_PointerMoved)
    CW_EVENT(PointerPressed, PointerHandler, m_PointerPressed)
    CW_EVENT(PointerReleased, PointerHandler, m_PointerReleased)
    CW_EVENT(TouchHitTesting, WindowHandler<wuc::TouchHitTestingEventArgs>, m_TouchHitTesting)
    CW_EVENT(PointerWheelChanged, PointerHandler, m_PointerWheelChanged)
    CW_EVENT(SizeChanged, WindowHandler<wuc::WindowSizeChangedEventArgs>, m_SizeChanged)
    CW_EVENT(VisibilityChanged, WindowHandler<wuc::VisibilityChangedEventArgs>, m_VisibilityChanged)
    CW_EVENT(ClosestInteractiveBoundsRequested, WindowHandler<wuc::ClosestInteractiveBoundsRequestedEventArgs>, m_ClosestBounds)
    CW_EVENT(ResizeStarted, ResizeHandler, m_ResizeStarted)
    CW_EVENT(ResizeCompleted, ResizeHandler, m_ResizeCompleted)
    CW_EVENT(PointerRoutedAway, RedirectHandler, m_RoutedAway)
    CW_EVENT(PointerRoutedTo, RedirectHandler, m_RoutedTo)
    CW_EVENT(PointerRoutedReleased, RedirectHandler, m_RoutedReleased)

    CW_EVENT(ThemeChanged, CW_THEME_HANDLER, m_ThemeChanged)
    CW_EVENT(ContextMenuRequested, ICwContextMenuWindowHandler, m_ContextMenu)
    CW_EVENT(DisplayChanged, ICwDisplayChangedHandler, m_DisplayChanged)
    CW_EVENT(Consolidated, ICwConsolidatedHandler, m_Consolidated)
    CW_EVENT(LayoutBoundsChanged, CwWindowObjectHandler, m_LayoutBoundsChanged)
    CW_EVENT(VisibleBoundsChanged, CwWindowObjectHandler, m_VisibleBoundsChanged)
    CW_EVENT(SysKeyDown, CwWindowKeyHandler, m_SysKeyDown)
    CW_EVENT(SysKeyUp, CwWindowKeyHandler, m_SysKeyUp)
    CW_EVENT(WindowPositionChanged, CwWindowObjectHandler, m_PositionChanged)
    CW_EVENT(SettingChanged, ICwSettingChangedHandler, m_SettingChanged)
    CW_EVENT(ViewStateChanged, ICwViewStateChangedHandler, m_ViewStateChanged)
    CW_EVENT(Destroying, CwWindowArgsHandler, m_Destroying)
    CW_EVENT(ComponentDisplayInformationChanged, ICwComponentDisplayHandler, m_DisplayInformationChanged)
    CW_EVENT(InputDelegated, ICwInputDelegatedHandler, m_InputDelegated)
    CW_EVENT(MoveSizeLoopStarted, CwWindowObjectHandler, m_MoveSizeStarted)
    CW_EVENT(MoveSizeLoopCompleted, CwWindowObjectHandler, m_MoveSizeCompleted)
    CW_EVENT(ComponentInputConfigured, CwWindowObjectHandler, m_InputConfigured)

#undef CW_EVENT

    /* IInternalCoreWindow; the device objects are the ones GetForCurrentView hands out for this thread */
    STDMETHODIMP
    get_MouseDevice(
        IInspectable **Value) override
    {
        rt::ComPtr<IActivationFactory> Factory;
        rt::ComPtr<cwabi::IMouseDeviceStatics> Statics;

        *Value = nullptr;
        HRESULT Status = CheckAccess();
        if (SUCCEEDED(Status))
            Status = CwCreateMouseDeviceFactory(Factory.Put());
        if (SUCCEEDED(Status))
            Status = Factory.As(Statics);
        if (FAILED(Status))
            return Status;
        return Statics->GetForCurrentView(reinterpret_cast<cwabi::IMouseDevice **>(Value));
    }

    /* View state is known once the shell's application view adapter reported it */
    STDMETHODIMP
    get_ApplicationViewState(
        UINT32 *Value) override
    {
        *Value = 0;
        if (!m_HaveViewState)
            return CW_E_NOT_FOUND;
        *Value = m_ViewState;
        return S_OK;
    }

    STDMETHODIMP
    get_ApplicationViewOrientation(
        UINT32 *Value) override
    {
        *Value = 0;
        if (!m_HaveViewState)
            return CW_E_NOT_FOUND;
        *Value = m_ViewOrientation;
        return S_OK;
    }

    STDMETHODIMP
    get_AdjacentDisplayEdges(
        UINT32 *Value) override
    {
        *Value = 0;
        if (!m_HaveViewState)
            return Fail(CW_E_NOT_FOUND);
        *Value = m_AdjacentEdges;
        return S_OK;
    }

    STDMETHODIMP
    get_IsOnLockScreen(
        boolean *Value) override
    {
        *Value = FALSE;
        if (!m_HaveViewState)
            return Fail(CW_E_NOT_FOUND);
        *Value = m_OnLockScreen;
        return S_OK;
    }

    STDMETHODIMP
    get_PointerVisualizationSettings(
        IInspectable **Value) override
    {
        rt::ComPtr<IActivationFactory> Factory;
        rt::ComPtr<cwabi::IPointerVisualizationSettingsStatics> Statics;

        *Value = nullptr;
        HRESULT Status = CheckAccess();
        if (SUCCEEDED(Status))
            Status = CwCreatePointerVisualizationSettingsFactory(Factory.Put());
        if (SUCCEEDED(Status))
            Status = Factory.As(Statics);
        if (FAILED(Status))
            return Status;
        return Statics->GetForCurrentView(reinterpret_cast<cwabi::IPointerVisualizationSettings **>(Value));
    }

    STDMETHODIMP
    get_CoreWindowResizeManager(
        IInspectable **Value) override
    {
        rt::ComPtr<IActivationFactory> Factory;
        rt::ComPtr<wuc::ICoreWindowResizeManagerStatics> Statics;

        *Value = nullptr;
        HRESULT Status = CheckAccess();
        if (SUCCEEDED(Status))
            Status = CwCreateCoreWindowResizeManagerFactory(Factory.Put());
        if (SUCCEEDED(Status))
            Status = Factory.As(Statics);
        if (FAILED(Status))
            return Status;
        return Statics->GetForCurrentView(reinterpret_cast<wuc::ICoreWindowResizeManager **>(Value));
    }

    STDMETHODIMP
    get_IsScreenCaptureEnabled(
        boolean *Value) override
    {
        *Value = FALSE;
        HRESULT Status = CheckAccess();
        if (FAILED(Status))
            return Status;
        *Value = m_CaptureEnabled;
        return S_OK;
    }

    /* Turning capture off keeps the window out of captures through its display affinity */
    STDMETHODIMP
    put_IsScreenCaptureEnabled(
        boolean Value) override
    {
        HRESULT Status = CheckAccess();
        if (FAILED(Status))
            return Status;
        auto SetAffinity = (PFN_SET_DISPLAY_AFFINITY)UserExport("SetWindowDisplayAffinity");
        if (SetAffinity && !Value != !m_CaptureEnabled)
            SetAffinity(m_Window, Value ? CW_AFFINITY_NONE : CW_AFFINITY_MONITOR);
        m_CaptureEnabled = Value != FALSE;
        return S_OK;
    }

    /* System overlays are a full screen view feature the shell's adapter would provide */
    STDMETHODIMP
    get_SuppressSystemOverlays(
        INT32 *Value) override
    {
        *Value = 0;
        HRESULT Status = CheckAccess();
        return FAILED(Status) ? Status : CW_E_NOT_FOUND;
    }

    STDMETHODIMP
    put_SuppressSystemOverlays(
        INT32 Value) override
    {
        UNREFERENCED_PARAMETER(Value);
        HRESULT Status = CheckAccess();
        return FAILED(Status) ? Status : CW_E_NOT_FOUND;
    }

    /* IInternalCoreWindow2: layout follows the visible bounds unless the app asked for the whole window */
    STDMETHODIMP
    get_LayoutBounds(
        wf::Rect *Value) override
    {
        if (m_BoundsMode != CW_BOUNDS_USE_VISIBLE)
            return get_Bounds(Value);
        return get_VisibleBounds(Value);
    }

    /* The shell adapter knows what part of the window is unobscured; without it that is the whole window */
    STDMETHODIMP
    get_VisibleBounds(
        wf::Rect *Value) override
    {
        typedef HRESULT (STDMETHODCALLTYPE *PFN_ADAPTER_RECT)(IUnknown *, wf::Rect *);
        wf::Rect Visible = {};

        HRESULT Status = CheckAccess();
        if (FAILED(Status))
            return Status;
        if (m_ClientAdapter)
        {
            auto Table = *reinterpret_cast<PFN_ADAPTER_RECT *const *>(m_ClientAdapter.Get());
            Status = Table[CW_ADAPTER_VISIBLE_BOUNDS](m_ClientAdapter.Get(), &Visible);
            if (SUCCEEDED(Status))
            {
                const wf::Rect Client = ClientBounds();
                Visible.X += Client.X;
                Visible.Y += Client.Y;
                *Value = Visible;
                return S_OK;
            }
            if (Status != E_NOTIMPL)
                return Status;
        }
        return get_Bounds(Value);
    }

    STDMETHODIMP
    get_DesiredBoundsMode(
        INT32 *Value) override
    {
        *Value = m_BoundsMode;
        return S_OK;
    }

    STDMETHODIMP
    SetDesiredBoundsMode(
        INT32 Mode,
        boolean *Success) override
    {
        *Success = TRUE;
        if (Mode == m_BoundsMode)
            return S_OK;
        m_BoundsMode = Mode;
        if (FAILED(RaiseObjectEvent(m_LayoutBoundsChanged)))
            *Success = FALSE;
        return S_OK;
    }

    /*
     * A component display change that came in since the last call is applied first; its event goes
     * out instead of VisibleBoundsChanged unless no handler took it.
     */
    STDMETHODIMP
    OnVisibleBoundsChange() override
    {
        if (IsOneCoreTransformMode() || !(m_CdiFlags & CW_CDI_PENDING))
            return RaiseObjectEvent(m_VisibleBoundsChanged);

        m_CdiFlags &= ~CW_CDI_PENDING;
        m_CdiCurrent = m_CdiLatest;
        rt::ComPtr<ComponentDisplayChangedArgs> Args = rt::Make<ComponentDisplayChangedArgs>();
        if (!Args)
            return E_OUTOFMEMORY;
        auto Public = static_cast<ICwComponentDisplayChangedEventArgs *>(Args.Get());
        Raise(m_DisplayInformationChanged, Public);
        if (!CwArgsHandled(Public))
            RaiseObjectEvent(m_VisibleBoundsChanged);
        return S_OK;
    }

    /* IInternalCoreWindow4: the frame tells the window when the user resizes it */
    STDMETHODIMP
    OnResizeStarted() override
    {
        return RaiseObjectEvent(m_ResizeStarted);
    }

    STDMETHODIMP
    OnResizeCompleted() override
    {
        return RaiseObjectEvent(m_ResizeCompleted);
    }

    /* A snapshot of the display state the window currently applies */
    STDMETHODIMP
    get_ComponentDisplayInformation(
        IInspectable **Value) override
    {
        rt::ComPtr<IActivationFactory> Activation;
        rt::ComPtr<cwabi::IComponentDisplayInformationFactory> Factory;

        *Value = nullptr;
        InitializeDisplayInformation();
        HRESULT Status = CwCreateComponentDisplayInformationFactory(Activation.Put());
        if (SUCCEEDED(Status))
            Status = Activation.As(Factory);
        if (FAILED(Status))
            return Status;
        return CreateDisplayInformation(Factory.Get(), m_CdiCurrent, reinterpret_cast<cwabi::IComponentDisplayInformation **>(Value));
    }

    /* The live object a host updates; the window listens to it from the first call on */
    STDMETHODIMP
    get_ComponentDisplayInformationPrivate(
        IInspectable **Value) override
    {
        rt::ComPtr<cwabi::IComponentDisplayUpdate> Update;

        *Value = nullptr;
        InitializeDisplayInformation();
        if (!m_CdiPrivate)
            return E_POINTER;
        HRESULT Status = m_CdiPrivate.As(Update);
        if (FAILED(Status))
            return Status;
        if (!m_CdiSubscribed)
        {
            rt::ComPtr<cwcomp::IInspectableEventHandler> Handler;
            Status = MakeAdapterHandler(&CoreWindow::OnDisplayInformationInternalChanged, IID_NULL, Handler.Put());
            if (SUCCEEDED(Status))
            {
                /* The internal handler has the same layout as an IInspectable event handler */
                Status = Update->add_ComponentDisplayInformationInternalChanged(
                    reinterpret_cast<cwabi::IComponentDisplayChangedHandler *>(Handler.Get()), &m_CdiToken);
            }
            if (FAILED(Status))
                return Status;
            m_CdiSubscribed = true;
        }
        *Value = m_CdiPrivate.Get();
        (*Value)->AddRef();
        return S_OK;
    }

    STDMETHODIMP
    ConfigureGetBoundsBehavior(
        INT32 Behavior) override
    {
        HRESULT Status = CheckAccess();
        if (SUCCEEDED(Status))
            m_GetBoundsBehavior = Behavior;
        return Status;
    }

    STDMETHODIMP
    ConfigureComponentDisplayInformationBehavior(
        INT32 Behavior) override
    {
        HRESULT Status = CheckAccess();
        if (SUCCEEDED(Status))
            m_DisplayInformationBehavior = Behavior;
        return Status;
    }

    STDMETHODIMP
    ConfigureSetFocusBehaviorOnWindowActivated(
        INT32 Behavior) override
    {
        HRESULT Status = CheckAccess();
        if (SUCCEEDED(Status))
            m_FocusBehavior = Behavior;
        return Status;
    }

    /* Rights for the private input of a component have no target here; text rights go to the producer */
    STDMETHODIMP
    ConfigureHostRightsForComponent(
        UINT32 Rights,
        UINT32 Mask) override
    {
        typedef HRESULT (STDMETHODCALLTYPE *PFN_PRODUCER_RIGHTS)(IUnknown *, UINT32, UINT32);
        HRESULT Status = CheckAccess();
        if (FAILED(Status) || !(Rights & CW_HOST_RIGHTS_TEXT) || !m_ProducerInternal)
            return Status;
        auto Table = *reinterpret_cast<PFN_PRODUCER_RIGHTS *const *>(m_ProducerInternal.Get());
        return Table[CW_PRODUCER_CONFIGURE_RIGHTS](m_ProducerInternal.Get(), Rights, Mask);
    }

    /* IInternalCoreWindow5: activation of a window hosted as a component */
    STDMETHODIMP
    OnActivationStateChange(
        INT32 Mode,
        INT32 DescendentMode,
        UINT32 ViewId) override
    {
        m_ActivationViewId = ViewId;
        if (Mode == m_HostedMode && DescendentMode == m_DescendentMode)
            return S_OK;
        if (!m_Components || Mode == wuc::CoreWindowActivationMode_ActivatedInForeground)
            return S_OK;
        m_HostedMode = Mode;
        m_DescendentMode = DescendentMode;
        RaiseHostedActivation((wuc::CoreWindowActivationMode)Mode);
        return S_OK;
    }

    STDMETHODIMP
    RegisterComponent(
        boolean Register) override
    {
        HRESULT Status = CheckAccess();
        if (SUCCEEDED(Status))
            m_Components += Register ? 1 : -1;
        return Status;
    }

    STDMETHODIMP
    get_DescendentActivationMode(
        INT32 *Value) override
    {
        *Value = m_DescendentMode;
        return S_OK;
    }

    /* Only a window created as a component has private input */
    STDMETHODIMP
    GetPrivateCoreInput(
        IInspectable **Value) override
    {
        *Value = nullptr;
        return E_NOINTERFACE;
    }

    STDMETHODIMP
    GetIsComponent(
        boolean *Value) override
    {
        *Value = FALSE;
        return S_OK;
    }

    /* The text input producer delegates first, then InputHost's delegation object of the window follows */
    STDMETHODIMP
    ConfigureNonSpatialInputDelegation(
        UINT32 Id,
        boolean Delegate) override
    {
        typedef HRESULT (STDMETHODCALLTYPE *PFN_PRODUCER_DELEGATE)(IUnknown *, UINT32, UINT32, boolean);
        typedef HRESULT (STDMETHODCALLTYPE *PFN_OBJECT_CONFIGURE)(IUnknown *, UINT32, UINT32);
        if (!m_Producer)
            return E_UNEXPECTED;
        if (!Id && Delegate)
            return S_OK;
        if (!m_ProducerInternal)
            return E_NOINTERFACE;
        auto Table = *reinterpret_cast<PFN_PRODUCER_DELEGATE *const *>(m_ProducerInternal.Get());
        HRESULT Status = Table[CW_PRODUCER_DELEGATE_INPUT](m_ProducerInternal.Get(), Id, CW_DELEGATION_NON_SPATIAL, Delegate != FALSE);
        if (FAILED(Status))
            return Status;
        if (m_DelegationObject)
        {
            auto Object = *reinterpret_cast<PFN_OBJECT_CONFIGURE *const *>(m_DelegationObject.Get());
            Object[CW_DELEGATION_OBJECT_CONFIGURE](m_DelegationObject.Get(), Id, Delegate ? CW_DELEGATION_DELEGATE : CW_DELEGATION_RESTORE);
        }
        return S_OK;
    }

    /* ICoreWindow2: moves the cursor to a point of the window, clamped into its client area */
    STDMETHODIMP
    put_PointerPosition(
        wf::Point Value) override
    {
        HRESULT Status = CheckAccess();
        if (FAILED(Status))
            return Status;
        const wf::Rect Bounds = ClientBounds();
        const FLOAT Scale = CwScaleForWindow(m_Window);
        Value.X = std::max(Value.X, Bounds.X);
        if (Value.X >= Bounds.X + Bounds.Width)
            Value.X = Bounds.X + Bounds.Width - 1.0f;
        Value.Y = std::max(Value.Y, Bounds.Y);
        if (Value.Y >= Bounds.Y + Bounds.Height)
            Value.Y = Bounds.Y + Bounds.Height - 1.0f;
        ClipCursor(nullptr);
        m_MouseScreen = { (LONG)(Value.X * Scale), (LONG)(Value.Y * Scale) };
        SetCursorPos(m_MouseScreen.x, m_MouseScreen.y);
        return S_OK;
    }

    /* ICoreWindow3; the text input producer knows the device of the key event it delivers */
    STDMETHODIMP
    GetCurrentKeyEventDeviceId(
        HSTRING *Value) override
    {
        if (!Value)
            return E_POINTER;
        *Value = nullptr;
        if (m_Producer)
            return m_Producer->GetCurrentKeyEventDeviceId(Value);
        return S_OK;
    }

    /* ICoreWindow5: the queue of the window's dispatcher */
    STDMETHODIMP
    get_DispatcherQueue(
        ws::IDispatcherQueue **Value) override
    {
        if (!Value)
            return E_POINTER;
        return CwDispatcherQueue(m_DispatcherObject, Value);
    }

    STDMETHODIMP
    get_ActivationMode(
        wuc::CoreWindowActivationMode *Value) override
    {
        if (!Value)
            return E_POINTER;
        *Value = m_ActivationMode;
        return S_OK;
    }

    /* ICoreWindowKeyboardInput belongs to phone keyboards, which this window never has */
    STDMETHODIMP
    get_IsKeyboardInputEnabled(
        boolean *Value) override
    {
        if (!Value)
            return E_POINTER;
        *Value = FALSE;
        HRESULT Status = CheckAccess();
        return FAILED(Status) ? Status : E_UNEXPECTED;
    }

    STDMETHODIMP
    put_IsKeyboardInputEnabled(
        boolean Value) override
    {
        UNREFERENCED_PARAMETER(Value);
        HRESULT Status = CheckAccess();
        return FAILED(Status) ? Status : E_UNEXPECTED;
    }

    STDMETHODIMP
    get_KeyboardInputBuffer(
        IInspectable **Value) override
    {
        if (!Value)
            return E_POINTER;
        *Value = nullptr;
        HRESULT Status = CheckAccess();
        return FAILED(Status) ? Status : E_UNEXPECTED;
    }

    STDMETHODIMP
    put_KeyboardInputBuffer(
        IInspectable *Value) override
    {
        UNREFERENCED_PARAMETER(Value);
        HRESULT Status = CheckAccess();
        return FAILED(Status) ? Status : E_UNEXPECTED;
    }

    /* ICoreWindowWithContext */
    STDMETHODIMP
    get_UIContext(
        ABI::Windows::UI::IUIContext **Value) override
    {
        if (!Value)
            return E_POINTER;
        *Value = nullptr;
        if (!m_Context)
        {
            const HRESULT Status = CwCreateUIContext(static_cast<IWeakReferenceSource *>(this), m_Context.Put());
            if (FAILED(Status))
                return Status;
        }
        return m_Context.CopyTo(Value);
    }

    /* IInternalWindowAggregate */
    STDMETHODIMP
    get_WindowLayout(
        IInspectable **Layout) override
    {
        *Layout = nullptr;
        if (!m_Layout)
            return S_OK;
        return m_Layout->QueryInterface(__uuidof(ICwCoreWindowLayout), reinterpret_cast<void **>(Layout));
    }

    STDMETHODIMP
    get_WindowInformation(
        IWindowInformation **Information) override
    {
        *Information = nullptr;
        if (!m_Information && m_Window)
        {
            const HRESULT Status = CwCreateWindowInformation(m_Window, m_Information.Put());
            if (FAILED(Status))
                return Status;
        }
        return m_Information.CopyTo(Information);
    }

    /* ICoreWindowIdentity: the window handle, sign extended from 32 bits as Windows keeps it */
    STDMETHODIMP
    get_WindowId(
        CW_WINDOW_ID *Value) override
    {
        if (!Value)
            return E_POINTER;
        Value->Value = (UINT64)(INT64)(INT32)(INT_PTR)m_Window;
        return S_OK;
    }

    /* ICoreWindowInterop */
    STDMETHODIMP
    get_WindowHandle(
        HWND *Value) override
    {
        if (!Value)
            return E_POINTER;
        *Value = m_Window;
        return S_OK;
    }

    STDMETHODIMP
    put_MessageHandled(
        boolean Value) override
    {
        m_MessageHandled = Value != FALSE;
        return S_OK;
    }

    /* ICoreWindowComponentInterop; only a window launched as a component can be configured */
    STDMETHODIMP
    ConfigureComponentInput(
        UINT32 HostViewId,
        HWND Host,
        IUnknown *InputSourceVisual) override
    {
        UNREFERENCED_PARAMETER(HostViewId);
        UNREFERENCED_PARAMETER(Host);
        UNREFERENCED_PARAMETER(InputSourceVisual);
        return Fail(E_UNEXPECTED);
    }

    /* The view comes from the shell's window client adapter; without one the window has view 0 */
    STDMETHODIMP
    GetViewInstanceId(
        UINT32 *Value) override
    {
        typedef HRESULT (STDMETHODCALLTYPE *PFN_ADAPTER_VIEW_ID)(IUnknown *, UINT32 *);
        UINT32 ViewId = 0;

        *Value = 0;
        if (!m_ClientAdapter)
            return S_OK;
        auto Table = *reinterpret_cast<PFN_ADAPTER_VIEW_ID *const *>(m_ClientAdapter.Get());
        if (SUCCEEDED(Table[CW_ADAPTER_VIEW_ID](m_ClientAdapter.Get(), &ViewId)))
            *Value = ViewId;
        return S_OK;
    }

    /* IInputSiteProvider; the site is made with the window, so there may be none */
    STDMETHODIMP
    get_InputSite(
        IInspectable **Value) override
    {
        *Value = nullptr;
        HRESULT Status = CheckAccess();
        if (FAILED(Status))
            return Status;
        if (m_InputSite)
            m_InputSite.CopyTo(Value);
        return S_OK;
    }

    /* ICoreWindowAdapterInterop; each adapter comes from the window client adapter the shell set */
    STDMETHODIMP
    get_AppActivationClientAdapter(
        IUnknown **Value) override
    {
        return ClientAdapter(CW_ADAPTER_APP_ACTIVATION, Value);
    }

    STDMETHODIMP
    get_ApplicationViewClientAdapter(
        IUnknown **Value) override
    {
        return ClientAdapter(CW_ADAPTER_APPLICATION_VIEW, Value);
    }

    STDMETHODIMP
    get_CoreApplicationViewClientAdapter(
        IUnknown **Value) override
    {
        return ClientAdapter(CW_ADAPTER_CORE_APPLICATION_VIEW, Value);
    }

    STDMETHODIMP
    get_HoloViewClientAdapter(
        IUnknown **Value) override
    {
        return ClientAdapter(CW_ADAPTER_HOLO_VIEW, Value);
    }

    STDMETHODIMP
    get_PositionerClientAdapter(
        IUnknown **Value) override
    {
        return ClientAdapter(CW_ADAPTER_POSITIONER, Value);
    }

    /* Without a shell window adapter the window answers system navigation itself */
    STDMETHODIMP
    get_SystemNavigationClientAdapter(
        IUnknown **Value) override
    {
        if (!Value)
            return E_POINTER;
        *Value = nullptr;
        if (m_ClientAdapter)
            return ClientAdapter(CW_ADAPTER_SYSTEM_NAVIGATION, Value);
        if (!m_NavigationAdapter)
        {
            const HRESULT Status = CwCreateNavigationAdapter(m_NavigationAdapter.Put());
            if (FAILED(Status))
                return Status;
        }
        return m_NavigationAdapter.CopyTo(Value);
    }

    STDMETHODIMP
    get_TitleBarClientAdapter(
        IUnknown **Value) override
    {
        return ClientAdapter(CW_ADAPTER_TITLE_BAR, Value);
    }

    /* The window follows the scale, bounds, visibility and lifetime the shell's adapter reports */
    STDMETHODIMP
    SetWindowClientAdapter(
        IUnknown *Value) override
    {
        typedef HRESULT (STDMETHODCALLTYPE *PFN_ADAPTER_GET)(IUnknown *, IUnknown **);
        typedef HRESULT (STDMETHODCALLTYPE *PFN_ADAPTER_OPTIONS)(IUnknown *, UINT32);
        static const IID WindowClientAdapter = { 0x6d015416, 0x85e6, 0x48c2, { 0x8b, 0x21, 0x66, 0xb2, 0xbe, 0x16, 0x6a, 0xeb } };
        static const struct
        {
            ULONG Slot;
            AdapterMethod Method;
        } Events[] = {
            { CW_ADAPTER_ADD_CONSOLIDATED, &CoreWindow::OnAdapterConsolidated },
            { CW_ADAPTER_ADD_CLOSED, &CoreWindow::OnAdapterClosed },
            { CW_ADAPTER_ADD_LOGICAL_SIZE, &CoreWindow::OnAdapterLogicalSize },
            { CW_ADAPTER_ADD_PHYSICAL_BOUNDS, &CoreWindow::OnAdapterPhysicalBounds },
            { CW_ADAPTER_ADD_VISIBLE_BOUNDS, &CoreWindow::OnAdapterVisibleBounds },
            { CW_ADAPTER_ADD_VISIBILITY, &CoreWindow::OnAdapterVisibility },
        };
        rt::ComPtr<IUnknown> Scale;
        rt::ComPtr<IUnknown> View;

        if (!Value)
            return E_INVALIDARG;
        m_ClientAdapter.Reset();
        HRESULT Status = Value->QueryInterface(WindowClientAdapter, m_ClientAdapter.PutVoid());
        if (FAILED(Status))
            return Status;

        /* The display adapter goes to the window layout, which reads its scales from it from now on */
        auto Table = *reinterpret_cast<void *const *const *>(m_ClientAdapter.Get());
        Status = reinterpret_cast<PFN_ADAPTER_GET>(Table[CW_ADAPTER_SCALE])(m_ClientAdapter.Get(), Scale.Put());
        if (FAILED(Status))
            return Status;
        if (Scale)
        {
            rt::ComPtr<ICwLayoutAdapterInterop> Interop;

            if (IsOneCoreTransformMode())
            {
                Status = Subscribe(Scale.Get(), CW_SCALE_ADAPTER_ADD_CHANGED, &CoreWindow::OnAdapterScaleChanged);
                if (FAILED(Status))
                    return Status;
            }
            cwcomp::FailFastOnError(m_Layout->QueryInterface(__uuidof(ICwLayoutAdapterInterop), Interop.PutVoid()));
            Status = Interop->SetDisplayClientAdapter(Scale.Get());
            if (FAILED(Status))
                return Status;
        }

        for (const auto &Event : Events)
        {
            Status = Subscribe(m_ClientAdapter.Get(), Event.Slot, Event.Method);
            if (FAILED(Status))
                return Status;
        }
        Status = reinterpret_cast<PFN_ADAPTER_OPTIONS>(Table[CW_ADAPTER_SET_OPTIONS])(m_ClientAdapter.Get(), CW_ADAPTER_OPTIONS);
        if (FAILED(Status))
            return Status;

        /* View state changes come from the application view adapter as typed events */
        Status = reinterpret_cast<PFN_ADAPTER_GET>(Table[CW_ADAPTER_APPLICATION_VIEW])(m_ClientAdapter.Get(), View.Put());
        if (FAILED(Status))
            return Status;
        if (View)
        {
            Status = Subscribe(View.Get(), CW_VIEW_ADAPTER_ADD_STATE_CHANGED, &CoreWindow::OnApplicationViewStateChanged, TypedObjectHandlerIid);
            if (FAILED(Status))
                return Status;
        }
        return WindowClientInitialize();
    }

    /* ITextInputConsumer */
    STDMETHODIMP
    get_TextInputProducer(
        ICwTextInputProducer **Value) override
    {
        *Value = nullptr;
        HRESULT Status = CheckAccess();
        if (FAILED(Status))
            return Status;
        if (!m_Producer)
            return E_UNEXPECTED;
        return m_Producer.CopyTo(Value);
    }

    /* The first producer stays, and only one that answers the internal producer interface */
    STDMETHODIMP
    put_TextInputProducer(
        ICwTextInputProducer *Value) override
    {
        HRESULT Status = CheckAccess();
        if (FAILED(Status))
            return Status;
        Status = m_Producer ? E_UNEXPECTED : S_OK;
        if (!Value)
            return E_INVALIDARG;
        if (!m_Producer)
        {
            m_Producer = Value;
            Status = Value->QueryInterface(__uuidof(ICwTextInputProducerInternal), m_ProducerInternal.PutVoid());
            if (FAILED(Status))
            {
                m_Producer.Reset();
                m_ProducerInternal.Reset();
            }
        }
        return Status;
    }

    STDMETHODIMP
    InvokeAcceleratorKeyEventHandlers(
        wuc::IAcceleratorKeyEventArgs *Args) override
    {
        rt::ComPtr<wuc::ICoreWindowEventArgs> Handled;
        MSG Message;

        HRESULT Status = CheckAccess();
        if (FAILED(Status))
            return Status;
        if (!Args)
            return E_INVALIDARG;
        Status = CwAcceleratorMessage(Args, m_Window, &Message);
        if (FAILED(Status))
            return Status;
        if (CwDispatchAccelerator(m_DispatcherObject, &Message) &&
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
        return InvokeKey(m_KeyDown, Args, false);
    }

    STDMETHODIMP
    InvokeKeyUpEventHandlers(
        wuc::IKeyEventArgs *Args) override
    {
        return InvokeKey(m_KeyUp, Args, true);
    }

    STDMETHODIMP
    InvokeCharacterReceivedEventHandlers(
        wuc::ICharacterReceivedEventArgs *Args) override
    {
        HRESULT Status = CheckAccess();
        if (FAILED(Status))
            return Status;
        if (!Args)
            return E_INVALIDARG;
        Raise(m_CharacterReceived, Args);
        return S_OK;
    }

    STDMETHODIMP
    InvokeSystemKeyDownEventHandlers(
        wuc::IKeyEventArgs *Args) override
    {
        return InvokeKey(m_SysKeyDown, Args, false);
    }

    STDMETHODIMP
    InvokeSystemKeyUpEventHandlers(
        wuc::IKeyEventArgs *Args) override
    {
        return InvokeKey(m_SysKeyUp, Args, true);
    }

    /* Focus coming back in; a handler asking for activation activates the window before the producer hears */
    STDMETHODIMP
    InvokeNavigationFocusEventHandlers(
        ICwNavigationFocusEventArgs *Args) override
    {
        rt::ComPtr<ICwTextInputProducerFocus> Focus;
        boolean RequestActivation = FALSE;
        GUID Sequence = {};

        HRESULT Status = CheckAccess();
        if (FAILED(Status))
            return Status;
        if (!Args || m_FocusNavigating.Empty())
            return S_OK;

        m_FocusNavigating.Invoke(static_cast<wuc::ICoreWindow *>(this), Args);
        Args->get_RequestActivation(&RequestActivation);
        Args->get_SequenceNumber(&Sequence);
        const bool Activated = RequestActivation && SUCCEEDED(Activate());

        if (!m_Producer)
            return S_OK;
        Status = m_Producer->QueryInterface(__uuidof(ICwTextInputProducerFocus), Focus.PutVoid());
        if (FAILED(Status))
            return Status;
        return Focus->NavigateFocusComplete(Sequence, Activated);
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
        m_NonCuiDepartFocus = Enable;
        return S_OK;
    }

    /* IInternalCoreWindowFocus; the origin is in view pixels and the args carry it in screen pixels */
    STDMETHODIMP
    CreateNavigationFocusEventArgs(
        INT32 Reason,
        wf::Rect Origin,
        ICwNavigationFocusEventArgs **Args) override
    {
        wf::Rect Screen = Origin;
        UINT32 ViewId = 0;

        *Args = nullptr;
        if (!IsOneCoreTransformMode())
        {
            POINT ClientOrigin = {};
            const FLOAT Scale = CwScaleForWindow(m_Window);
            ClientToScreen(m_Window, &ClientOrigin);
            Screen.X = (FLOAT)ClientOrigin.x + Origin.X * Scale;
            Screen.Y = (FLOAT)ClientOrigin.y + Origin.Y * Scale;
            Screen.Width = Origin.Width * Scale;
            Screen.Height = Origin.Height * Scale;
        }
        GetViewInstanceId(&ViewId);
        return CwCreateNavigationFocusArgs(TRUE, Reason, Screen, (UINT64)(ULONG_PTR)m_Window, ViewId, Args);
    }

    /* With no component host or producer to take focus out of the window, it comes back in through FocusNavigating */
    STDMETHODIMP
    DepartFocus(
        ICwNavigationFocusEventArgs *Args) override
    {
        return InvokeNavigationFocusEventHandlers(Args);
    }

    STDMETHODIMP
    add_FocusNavigating(
        ICwFocusNavigatingHandler *Handler,
        EventRegistrationToken *Token) override
    {
        if (!Handler)
            return E_INVALIDARG;
        return m_FocusNavigating.Add(Handler, Token);
    }

    STDMETHODIMP
    remove_FocusNavigating(
        EventRegistrationToken Token) override
    {
        return m_FocusNavigating.Remove(Token);
    }

    STDMETHODIMP
    PrivateCreateNavigationFocusEventArgs(
        ICwNavigationFocusEventArgs **Args) override
    {
        return CwCreateNavigationFocusArgs(FALSE, 0, {}, (UINT64)(ULONG_PTR)m_Window, 0, Args);
    }

    /* Without a component UI broker no component holds the focus */
    STDMETHODIMP
    TakeFocusFromComponent() override
    {
        return CheckAccess();
    }

    STDMETHODIMP
    add_RestoreFocus(
        CwWindowObjectHandler *Handler,
        EventRegistrationToken *Token) override
    {
        if (!Handler)
            return E_INVALIDARG;
        return m_RestoreFocus.Add(Handler, Token);
    }

    STDMETHODIMP
    remove_RestoreFocus(
        EventRegistrationToken Token) override
    {
        return m_RestoreFocus.Remove(Token);
    }

    /* Kept for callers; Windows.UI itself never raises it */
    STDMETHODIMP
    add_RootActivate(
        WindowHandler<wuc::WindowActivatedEventArgs> *Handler,
        EventRegistrationToken *Token) override
    {
        if (!Handler)
            return E_INVALIDARG;
        return m_RootActivate.Add(Handler, Token);
    }

    STDMETHODIMP
    remove_RootActivate(
        EventRegistrationToken Token) override
    {
        return m_RootActivate.Remove(Token);
    }

    /* The operation finishes when DepartFocusComplete names its sequence */
    STDMETHODIMP
    DepartFocusAsync(
        ICwNavigationFocusEventArgs *Args,
        wf::IAsyncOperation<bool> **Operation) override
    {
        GUID Sequence = {};

        *Operation = nullptr;
        if (!Args)
            return E_INVALIDARG;
        rt::ComPtr<DepartOperation> Created = rt::Make<DepartOperation>();
        if (!Created)
            return E_OUTOFMEMORY;
        HRESULT Status = Args->get_SequenceNumber(&Sequence);
        if (FAILED(Status))
            return Status;
        try
        {
            m_PendingDepart.push_back({ Sequence, Created });
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        Status = DepartFocus(Args);
        if (FAILED(Status))
            Created->Fail(Status);
        *Operation = static_cast<wf::IAsyncOperation<bool> *>(Created.Detach());
        return S_OK;
    }

    STDMETHODIMP
    DepartFocusComplete(
        GUID Sequence,
        boolean Activated) override
    {
        for (auto Entry = m_PendingDepart.begin(); Entry != m_PendingDepart.end(); ++Entry)
        {
            if (IsEqualGUID(Entry->Sequence, Sequence))
            {
                rt::ComPtr<DepartOperation> Done = Entry->Operation;
                m_PendingDepart.erase(Entry);
                Done->Complete(Activated);
                break;
            }
        }
        return S_OK;
    }

    STDMETHODIMP
    get_IsDepartFocusPermitted(
        boolean *Value) override
    {
        *Value = FALSE;
        return S_OK;
    }

    static HRESULT
    FindForThread(
        _Outptr_result_maybenull_ wuc::ICoreWindow **Window) noexcept
    {
        const DWORD Thread = GetCurrentThreadId();
        *Window = nullptr;
        std::scoped_lock Lock(RegistryLock);
        for (const ThreadWindow &Entry : Registry)
        {
            if (Entry.ThreadId == Thread)
            {
                *Window = static_cast<wuc::ICoreWindow *>(Entry.Window);
                (*Window)->AddRef();
                break;
            }
        }
        return S_OK;
    }

    /* The CoreWindow object behind an interface, or NULL when it is not one of ours */
    static CoreWindow *
    FromInterface(
        _In_opt_ wuc::ICoreWindow *Window) noexcept
    {
        rt::ComPtr<ICoreWindowIdentity> Identity;
        if (!Window || FAILED(Window->QueryInterface(__uuidof(ICoreWindowIdentity), Identity.PutVoid())))
            return nullptr;
        return static_cast<CoreWindow *>(Identity.Get());
    }

    /* The CoreWindow of a window of the calling thread */
    static CoreWindow *
    FromWindow(
        _In_opt_ HWND Window) noexcept
    {
        if (!Window || GetWindowThreadProcessId(Window, nullptr) != GetCurrentThreadId())
            return nullptr;
        if (GetClassLongPtrW(Window, GCLP_WNDPROC) != reinterpret_cast<LONG_PTR>(WindowProc))
            return nullptr;
        return reinterpret_cast<CoreWindow *>(GetWindowLongPtrW(Window, CW_WINDOW_SLOT));
    }

    HWND WindowHandle() const noexcept { return m_Window; }

    HRESULT
    Attachment(
        _In_ CW_WINDOW_ATTACHMENT Slot,
        _In_ PFN_CW_MAKE_ATTACHMENT Make,
        _Outptr_ IInspectable **Result) noexcept
    {
        *Result = nullptr;
        if (!m_Attached[Slot])
        {
            const HRESULT Status = Make(m_Window, m_Attached[Slot].Put());
            if (FAILED(Status))
                return Status;
        }
        return m_Attached[Slot].CopyTo(Result);
    }

    HRESULT
    AddThemeChanged(
        _In_ CW_THEME_HANDLER *Handler,
        _Out_ EventRegistrationToken *Token) noexcept
    {
        const HRESULT Status = CheckAccess();
        if (FAILED(Status))
            return Status;
        return m_ThemeChanged.Add(Handler, Token);
    }

    void
    RemoveThemeChanged(
        _In_ EventRegistrationToken Token) noexcept
    {
        m_ThemeChanged.Remove(Token);
    }

    /* Mouse raw input goes to the window only while something listens for it */
    HRESULT
    SetRawMouseSink(
        _In_opt_ CwRawMouseSink *Sink) noexcept
    {
        RAWINPUTDEVICE Device = {};

        Device.usUsagePage = 0x01;
        Device.usUsage = 0x02;
        if (Sink && !m_RawSink)
        {
            Device.hwndTarget = m_Window;
            if (!RegisterRawInputDevices(&Device, 1, sizeof(Device)))
                return HRESULT_FROM_WIN32(GetLastError());
        }
        else if (!Sink && m_RawSink)
        {
            Device.dwFlags = RIDEV_REMOVE;
            RegisterRawInputDevices(&Device, 1, sizeof(Device));
        }
        m_RawSink = Sink;
        return S_OK;
    }

    void
    SetKeyInterceptSink(
        _In_opt_ CwKeyInterceptSink *Sink) noexcept
    {
        m_KeySink = Sink;
    }

    /*
     * IInternalCoreWindow3: a back request goes to the shell's navigation adapter, and without a
     * shell window adapter nobody gets it. An unhandled request would move the focus out of a
     * component window; this window is never one, so nothing more happens.
     */
    STDMETHODIMP
    OnNavigateBackRequest() override
    {
        typedef HRESULT (STDMETHODCALLTYPE *PFN_ADAPTER_GET)(IUnknown *, IUnknown **);
        typedef HRESULT (STDMETHODCALLTYPE *PFN_NAVIGATE_BACK)(IUnknown *, boolean *);
        rt::ComPtr<IUnknown> Navigation;
        boolean Handled = FALSE;

        if (!m_ClientAdapter)
            return S_OK;
        auto Table = *reinterpret_cast<PFN_ADAPTER_GET *const *>(m_ClientAdapter.Get());
        HRESULT Status = Table[CW_ADAPTER_SYSTEM_NAVIGATION](m_ClientAdapter.Get(), Navigation.Put());
        if (FAILED(Status) || !Navigation)
            return Status;
        auto Back = *reinterpret_cast<PFN_NAVIGATE_BACK *const *>(Navigation.Get());
        return Back[CW_NAVIGATION_ADAPTER_BACK](Navigation.Get(), &Handled);
    }

    /* The shell's own disable; the window is only touched when neither the app nor anyone else disabled it */
    STDMETHODIMP
    EnableWindow(
        boolean Enable) override
    {
        HRESULT Status = CheckAccess();
        if (FAILED(Status))
            return Status;
        m_ShellDisabled = !Enable;
        if (!m_AppDisabled && !m_OtherDisabled)
        {
            m_SettingEnabled = true;
            ::EnableWindow(m_Window, Enable != FALSE);
            m_SettingEnabled = false;
        }
        return S_OK;
    }

    /* A window the pointer must not activate carries WS_EX_NOACTIVATE; active dock windows keep their style */
    STDMETHODIMP
    OnNoPointerActivateChange(
        boolean NoActivate) override
    {
        m_NoPointerActivate = NoActivate != FALSE;
        if (m_Type == CwImmersiveDockActive)
            return S_OK;
        const LONG_PTR Current = GetWindowLongPtrW(m_Window, GWL_EXSTYLE);
        const LONG_PTR Wanted = m_NoPointerActivate ? (Current | WS_EX_NOACTIVATE) : (Current & ~(LONG_PTR)WS_EX_NOACTIVATE);
        if (Wanted != Current)
            SetWindowLongPtrW(m_Window, GWL_EXSTYLE, Wanted);
        return S_OK;
    }

    STDMETHODIMP
    OnInputDelegated(
        UINT32 Id,
        boolean Delegating,
        UINT64 *DelegateWindow) override
    {
        return RaiseInputDelegated(Id, 0, Delegating != FALSE, DelegateWindow);
    }

    /* InputDelegated handlers may name the window the delegated input goes to */
    HRESULT
    RaiseInputDelegated(
        _In_ UINT32 Id,
        _In_ UINT32 SourceProcess,
        _In_ bool Delegating,
        _Out_ UINT64 *DelegateWindow)
    {
        rt::ComPtr<InputDelegatedArgs> Args = rt::Make<InputDelegatedArgs>(Id, SourceProcess, Delegating);
        if (!Args)
            return E_OUTOFMEMORY;
        auto Public = static_cast<ICwInputDelegatedEventArgs *>(Args.Get());
        Raise(m_InputDelegated, Public);
        return Public->get_DelegateWindowHandle(DelegateWindow);
    }

private:
    bool OnThread() const noexcept { return GetCurrentThreadId() == m_ThreadId; }

    HRESULT
    CheckAccess() const noexcept
    {
        return OnThread() ? S_OK : Fail(RPC_E_WRONG_THREAD);
    }

    /* One adapter of the window client adapter; none set means none to give */
    HRESULT
    ClientAdapter(
        _In_ ULONG Slot,
        _Outptr_result_maybenull_ IUnknown **Value)
    {
        typedef HRESULT (STDMETHODCALLTYPE *PFN_ADAPTER_GET)(IUnknown *, IUnknown **);
        rt::ComPtr<IUnknown> Adapter;

        if (!Value)
            return E_POINTER;
        *Value = nullptr;
        if (!m_ClientAdapter)
            return S_OK;
        auto Table = *reinterpret_cast<PFN_ADAPTER_GET *const *>(m_ClientAdapter.Get());
        HRESULT Status = Table[Slot](m_ClientAdapter.Get(), Adapter.Put());
        if (FAILED(Status))
            return Status;
        if (Adapter)
            cwcomp::FailFastOnError(Adapter->QueryInterface(IID_IUnknown, reinterpret_cast<void **>(Value)));
        return S_OK;
    }

    /*
     * Key events the text input producer delivers. While a keyboard delivery interceptor holds the
     * window it takes the key instead: no window event and no system key handling.
     */
    HRESULT
    InvokeKey(
        _In_ rt::EventSource<WindowHandler<wuc::KeyEventArgs>> &Event,
        _In_opt_ wuc::IKeyEventArgs *Args,
        _In_ bool Released)
    {
        ws::VirtualKey Key;
        HRESULT Status = CheckAccess();
        if (FAILED(Status))
            return Status;
        if (!Args)
            return E_INVALIDARG;
        Status = Args->get_VirtualKey(&Key);
        if (FAILED(Status))
            return Status;
        if (m_KeySink)
        {
            wuc::CorePhysicalKeyStatus KeyStatus;
            Status = Args->get_KeyStatus(&KeyStatus);
            if (FAILED(Status))
                return Status;
            return m_KeySink->OnRawKey(KeyStatus, Key);
        }
        Raise(Event, Args);
        ProcessSystemKeys(Args, Released);
        return S_OK;
    }

    static wuc::CoreVirtualKeyStates
    KeyStates(
        _In_ SHORT State) noexcept
    {
        UINT32 Result = wuc::CoreVirtualKeyStates_None;
        if (State & 1)
            Result |= wuc::CoreVirtualKeyStates_Locked;
        if (State < 0)
            Result |= wuc::CoreVirtualKeyStates_Down;
        return (wuc::CoreVirtualKeyStates)Result;
    }

    bool
    RegisterWindowClass() noexcept
    {
        WNDCLASSEXW Class = { sizeof(Class) };
        Class.style = CS_HREDRAW | CS_VREDRAW;
        Class.lpfnWndProc = WindowProc;
        Class.cbWndExtra = CW_WINDOW_EXTRA;
        Class.hInstance = ModuleInstance();
        Class.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
        Class.hIconSm = Class.hIcon;
        Class.lpszClassName = CW_CLASS_NAME;
        return RegisterClassExW(&Class) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
    }

    void
    Register() noexcept
    {
        std::scoped_lock Lock(RegistryLock);
        try
        {
            Registry.push_back({ m_ThreadId, this });
        }
        catch (...)
        {
        }
    }

    void
    Unregister() noexcept
    {
        std::scoped_lock Lock(RegistryLock);
        for (auto Where = Registry.begin(); Where != Registry.end(); ++Where)
        {
            if (Where->Window == this)
            {
                Registry.erase(Where);
                break;
            }
        }
    }

    wf::Rect
    ClientBounds() const noexcept
    {
        RECT Client = {};
        if (GetClientRect(m_Window, &Client))
            MapWindowPoints(m_Window, nullptr, reinterpret_cast<POINT *>(&Client), 2);
        const FLOAT Scale = CwScaleForWindow(m_Window);
        return { Client.left / Scale, Client.top / Scale, (Client.right - Client.left) / Scale, (Client.bottom - Client.top) / Scale };
    }

    template <class Source, class Args>
    void
    Raise(
        _In_ Source &Event,
        _In_ Args *Arguments)
    {
        Event.Invoke(static_cast<wuc::ICoreWindow *>(this), Arguments);
    }

    /* Raises an event whose handlers get the window and no args */
    template <class Source>
    HRESULT
    RaiseObjectEvent(
        _In_ Source &Event)
    {
        if (!Event.Empty())
            Event.Invoke(static_cast<wuc::ICoreWindow *>(this), static_cast<IInspectable *>(nullptr));
        return S_OK;
    }

    /* A hosted component window activates through its host instead of WM_ACTIVATE */
    void
    RaiseHostedActivation(
        _In_ wuc::CoreWindowActivationMode Mode)
    {
        rt::ComPtr<wuc::IWindowActivatedEventArgs> Args;
        const auto State = Mode <= wuc::CoreWindowActivationMode_Deactivated ? wuc::CoreWindowActivationState_Deactivated
                                                                              : wuc::CoreWindowActivationState_CodeActivated;
        m_ActivationMode = Mode;
        if (!m_Activated.Empty() && SUCCEEDED(CwCreateWindowActivatedEventArgs(State, Args.Put())))
            Raise(m_Activated, Args.Get());
    }

    bool
    RaiseContextMenu(
        _In_ LPARAM Point,
        _In_ LPARAM Extra)
    {
        rt::ComPtr<IInspectable> Args;
        if (m_ContextMenu.Empty() || FAILED(CwCreateContextMenuArgs(m_Window, Point, Extra, Args.Put())))
            return false;
        Raise(m_ContextMenu, Args.Get());
        return CwArgsHandled(Args.Get()) != FALSE;
    }

    /*
     * Tracks which keys went down and turns the menu key and Shift+F10 into a context menu request.
     * The gamepad B and Menu buttons ask for back navigation and the context menu when let go unhandled.
     */
    HRESULT
    ProcessSystemKeys(
        _In_ wuc::IKeyEventArgs *Args,
        _In_ bool Released)
    {
        rt::ComPtr<wuc::ICoreWindowEventArgs> WindowArgs;
        ws::VirtualKey Key = ws::VirtualKey_None;
        boolean Handled = FALSE;
        bool Unpaired = false;

        HRESULT Status = Args->get_VirtualKey(&Key);
        if (SUCCEEDED(Status))
            Status = Args->QueryInterface(__uuidof(wuc::ICoreWindowEventArgs), WindowArgs.PutVoid());
        if (SUCCEEDED(Status))
            Status = WindowArgs->get_Handled(&Handled);
        if (FAILED(Status))
            return Status;

        const UINT Index = (UINT)Key & 0xFF;
        if (Released)
        {
            Unpaired = !m_KeyPressed[Index];
            Handled = Handled || m_KeyHandled[Index];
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
                    OnNavigateBackRequest();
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

    /* Forwards an event of the window client adapter to the window while the window is alive */
    typedef HRESULT (CoreWindow::*AdapterMethod)(IInspectable *Args);

    class AdapterHandler final : public cwcomp::IInspectableEventHandler
    {
    public:
        /* Iid names the delegate type the handler also answers, or IID_NULL for none */
        AdapterHandler(
            _In_ IWeakReference *Window,
            _In_ AdapterMethod Method,
            _In_ REFIID Iid) noexcept : m_Window(Window), m_Method(Method), m_Iid(Iid)
        {
            rt::ObjectCount.fetch_add(1);
        }

        ~AdapterHandler()
        {
            rt::ObjectCount.fetch_sub(1);
        }

        STDMETHODIMP
        QueryInterface(
            REFIID Iid,
            void **Object) override
        {
            if (!Object)
                return E_POINTER;
            if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, __uuidof(cwcomp::IInspectableEventHandler)) ||
                IsEqualIID(Iid, IID_IAgileObject) || (!IsEqualIID(m_Iid, IID_NULL) && IsEqualIID(Iid, m_Iid)))
            {
                *Object = static_cast<cwcomp::IInspectableEventHandler *>(this);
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
        Invoke(
            IInspectable *Sender,
            IInspectable *Args) override
        {
            rt::ComPtr<wuc::ICoreWindow> Window;

            UNREFERENCED_PARAMETER(Sender);
            if (FAILED(m_Window->Resolve(__uuidof(wuc::ICoreWindow), reinterpret_cast<IInspectable **>(Window.Put()))) || !Window)
                return S_OK;
            CoreWindow *Object = CoreWindow::FromInterface(Window.Get());
            return Object ? (Object->*m_Method)(Args) : S_OK;
        }

    private:
        std::atomic<ULONG> m_References{ 1 };
        rt::ComPtr<IWeakReference> m_Window;
        AdapterMethod m_Method;
        const IID m_Iid;
    };

    /* TypedEventHandler<IInspectable, IInspectable> */
    static constexpr IID TypedObjectHandlerIid = { 0xc7e65ce2, 0xfad5, 0x5e3b, { 0x9c, 0x58, 0x18, 0x6c, 0xa8, 0xc1, 0xdd, 0x57 } };

    HRESULT
    MakeAdapterHandler(
        _In_ AdapterMethod Method,
        _In_ REFIID Iid,
        _Outptr_ cwcomp::IInspectableEventHandler **Handler)
    {
        rt::ComPtr<IWeakReference> Weak;

        *Handler = nullptr;
        HRESULT Status = GetWeakReference(Weak.Put());
        if (FAILED(Status))
            return Status;
        *Handler = static_cast<cwcomp::IInspectableEventHandler *>(new (std::nothrow) AdapterHandler(Weak.Get(), Method, Iid));
        return *Handler ? S_OK : E_OUTOFMEMORY;
    }

    HRESULT
    Subscribe(
        _In_ IUnknown *Adapter,
        _In_ ULONG Slot,
        _In_ AdapterMethod Method,
        _In_ REFIID Iid = IID_NULL)
    {
        typedef HRESULT (STDMETHODCALLTYPE *PFN_ADAPTER_ADD)(IUnknown *, cwcomp::IInspectableEventHandler *, EventRegistrationToken *);
        rt::ComPtr<cwcomp::IInspectableEventHandler> Handler;
        EventRegistrationToken Token;

        HRESULT Status = MakeAdapterHandler(Method, Iid, Handler.Put());
        if (FAILED(Status))
            return Status;
        auto Table = *reinterpret_cast<PFN_ADAPTER_ADD *const *>(Adapter);
        return Table[Slot](Adapter, Handler.Get(), &Token);
    }

    static bool
    IsOneCoreTransformMode() noexcept
    {
        auto TransformMode = (PFN_ONECORE_TRANSFORM_MODE)UserExport("IsOneCoreTransformMode");
        return TransformMode && TransformMode();
    }

    void
    PostToWindow(
        _In_ UINT Message,
        _In_ WPARAM WParam,
        _In_ LPARAM LParam) noexcept
    {
        if (m_Window && !PostMessageW(m_Window, Message, WParam, LParam))
            RoFailFastWithErrorContext(HRESULT_FROM_WIN32(GetLastError()));
    }

    /* Adapter events; each one belongs to the window thread */
    HRESULT
    OnAdapterConsolidated(
        _In_opt_ IInspectable *Args)
    {
        rt::ComPtr<ICwAdapterConsolidatedArgs> Consolidated;
        INT32 Reason = 0;

        HRESULT Status = CheckAccess();
        if (FAILED(Status) || !m_Window || !m_ClientAdapter)
            return Status;
        if (!Args)
            return E_INVALIDARG;
        Status = Args->QueryInterface(__uuidof(ICwAdapterConsolidatedArgs), Consolidated.PutVoid());
        if (SUCCEEDED(Status))
            Status = Consolidated->get_Reason(&Reason);
        if (FAILED(Status))
            return Status;
        PostToWindow(CW_MSG_CONSOLIDATED, Reason == CW_CONSOLIDATED_BY_USER ? 1 : Reason == CW_CONSOLIDATED_BY_APP ? 2 : 0, 0);
        return S_OK;
    }

    HRESULT
    OnAdapterClosed(
        _In_opt_ IInspectable *Args)
    {
        UNREFERENCED_PARAMETER(Args);
        HRESULT Status = CheckAccess();
        if (SUCCEEDED(Status))
            PostToWindow(WM_CLOSE, 0, 0);
        return Status;
    }

    /*
     * Logical size only comes in island transform mode; anywhere else it is a broken shell. The
     * size event goes out first, then the window takes the bounds the adapter wants for it.
     */
    HRESULT
    OnAdapterLogicalSize(
        _In_opt_ IInspectable *Args)
    {
        typedef HRESULT (STDMETHODCALLTYPE *PFN_ADAPTER_SIZE)(IUnknown *, wf::Size *);
        typedef HRESULT (STDMETHODCALLTYPE *PFN_ADAPTER_RECT)(IUnknown *, wf::Rect *);
        wf::Size Size = {};
        wf::Rect Bounds = {};

        UNREFERENCED_PARAMETER(Args);
        if (!IsOneCoreTransformMode())
            RoFailFastWithErrorContext(E_UNEXPECTED);
        HRESULT Status = CheckAccess();
        if (FAILED(Status))
            return Status;

        auto Table = *reinterpret_cast<void *const *const *>(m_ClientAdapter.Get());
        Status = reinterpret_cast<PFN_ADAPTER_SIZE>(Table[CW_ADAPTER_LOGICAL_SIZE])(m_ClientAdapter.Get(), &Size);
        if (FAILED(Status))
            return Status;
        m_LogicalSize = Size;
        m_InLogicalSize = true;
        m_LogicalSizeHandled = RaiseWindowSize(Size);
        Status = reinterpret_cast<PFN_ADAPTER_RECT>(Table[CW_ADAPTER_BOUNDS])(m_ClientAdapter.Get(), &Bounds);
        if (FAILED(Status))
        {
            m_InLogicalSize = false;
            return Status;
        }
        SetWindowPos(m_Window, nullptr, (int)Bounds.X, (int)Bounds.Y, (int)Bounds.Width, (int)Bounds.Height, CW_LOGICAL_SIZE_SWP_FLAGS);
        m_InLogicalSize = false;
        return S_OK;
    }

    /*
     * Packs what the application view adapter knows into a view state message: the view state and
     * orientation go in wParam, the adjacent edges and the lock screen and scale flags in lParam.
     */
    HRESULT
    OnApplicationViewStateChanged(
        _In_opt_ IInspectable *Args)
    {
        typedef HRESULT (STDMETHODCALLTYPE *PFN_GET_UINT)(IUnknown *, UINT32 *);
        typedef HRESULT (STDMETHODCALLTYPE *PFN_ADAPTER_GET)(IUnknown *, IUnknown **);
        static const IID ScaleChangeArgs = { 0x821b877f, 0x178d, 0x47fa, { 0x89, 0x83, 0x87, 0x44, 0x9a, 0x87, 0xe7, 0x94 } };
        rt::ComPtr<IUnknown> Change;
        rt::ComPtr<IUnknown> View;
        rt::ComPtr<IUnknown> Display;
        UINT32 ScaleChanged = 0;
        UINT32 OnLockScreen = 0;
        UINT32 LeftEdge = 0;
        UINT32 RightEdge = 0;
        UINT32 ViewState = 0;
        UINT32 Orientation = 0;

        if (!Args)
            return E_INVALIDARG;
        HRESULT Status = Args->QueryInterface(ScaleChangeArgs, Change.PutVoid());
        if (FAILED(Status))
            return Status;
        /* The flags are byte sized; the rest of each value is ignored */
        Status = (*reinterpret_cast<PFN_GET_UINT *const *>(Change.Get()))[6](Change.Get(), &ScaleChanged);
        if (FAILED(Status))
            return Status;

        auto Client = *reinterpret_cast<PFN_ADAPTER_GET *const *>(m_ClientAdapter.Get());
        Status = Client[CW_ADAPTER_APPLICATION_VIEW](m_ClientAdapter.Get(), View.Put());
        if (FAILED(Status))
            return Status;
        auto ViewTable = *reinterpret_cast<PFN_GET_UINT *const *>(View.Get());
        Status = ViewTable[CW_VIEW_ADAPTER_LOCK_SCREEN](View.Get(), &OnLockScreen);
        if (SUCCEEDED(Status))
            Status = ViewTable[CW_VIEW_ADAPTER_LEFT_EDGE](View.Get(), &LeftEdge);
        if (SUCCEEDED(Status))
            Status = ViewTable[CW_VIEW_ADAPTER_RIGHT_EDGE](View.Get(), &RightEdge);
        if (SUCCEEDED(Status))
            Status = ViewTable[CW_VIEW_ADAPTER_STATE](View.Get(), &ViewState);
        if (SUCCEEDED(Status))
            Status = Client[CW_ADAPTER_SCALE](m_ClientAdapter.Get(), Display.Put());
        if (SUCCEEDED(Status))
            Status = (*reinterpret_cast<PFN_GET_UINT *const *>(Display.Get()))[CW_DISPLAY_ADAPTER_ORIENTATION](Display.Get(), &Orientation);
        if (FAILED(Status))
            return Status;

        const UINT32 Flags = ((BYTE)ScaleChanged ? CW_VIEW_FLAG_SCALE : 0) | ((BYTE)OnLockScreen ? CW_VIEW_FLAG_LOCK_SCREEN : 0);
        const UINT32 Edges = ((BYTE)LeftEdge ? 1 : 0) | ((BYTE)RightEdge ? 2 : 0);
        const UINT32 Portrait = Orientation == CW_ORIENTATION_LANDSCAPE || Orientation == CW_ORIENTATION_LANDSCAPE_FLIPPED ? 0 : 1;
        if (!SendNotifyMessageW(m_Window, CW_MSG_VIEW_STATE, MAKEWPARAM(LOWORD(ViewState), Portrait), MAKELPARAM(Edges, Flags)))
            return HRESULT_FROM_WIN32(GetLastError());
        return S_OK;
    }

    /*
     * A host changed the live display information. The DPI part follows the window's own scale;
     * the new state waits for the next visible bounds change when it differs from the last one.
     */
    HRESULT
    OnDisplayInformationInternalChanged(
        _In_opt_ IInspectable *Args)
    {
        rt::ComPtr<cwabi::IComponentDisplayChangedEventArgs> Change;
        cwabi::CW_COMPONENT_DISPLAY State = {};

        if (!Args)
            return E_INVALIDARG;
        HRESULT Status = Args->QueryInterface(__uuidof(cwabi::IComponentDisplayChangedEventArgs), Change.PutVoid());
        if (SUCCEEDED(Status))
            Status = Change->get_ComponentDisplayInformation(&State);
        if (FAILED(Status))
            return Status;

        const FLOAT Dpi = LegacyDpiScale();
        State.AggregateScaleFactor.X = State.AggregateScaleFactor.X / State.DpiScaleFactor.X * Dpi;
        State.AggregateScaleFactor.Y = State.AggregateScaleFactor.Y / State.DpiScaleFactor.Y * Dpi;
        State.DpiScaleFactor = { Dpi, Dpi };
        m_CdiFlags |= CW_CDI_RECEIVED;
        if (IsDisplayStateDifferent(State))
        {
            m_CdiFlags |= CW_CDI_PENDING;
            m_CdiLatest = State;
        }
        return S_OK;
    }

    HRESULT
    OnAdapterPhysicalBounds(
        _In_opt_ IInspectable *Args)
    {
        typedef HRESULT (STDMETHODCALLTYPE *PFN_ADAPTER_RECT)(IUnknown *, wf::Rect *);
        typedef HRESULT (STDMETHODCALLTYPE *PFN_ADAPTER_UINT)(IUnknown *, UINT32 *);
        wf::Rect Bounds = {};
        UINT32 Flags = 0;

        UNREFERENCED_PARAMETER(Args);
        HRESULT Status = CheckAccess();
        if (FAILED(Status))
            return Status;
        auto Table = *reinterpret_cast<void *const *const *>(m_ClientAdapter.Get());
        Status = reinterpret_cast<PFN_ADAPTER_RECT>(Table[CW_ADAPTER_BOUNDS])(m_ClientAdapter.Get(), &Bounds);
        if (SUCCEEDED(Status))
            Status = reinterpret_cast<PFN_ADAPTER_UINT>(Table[CW_ADAPTER_POSITION_FLAGS])(m_ClientAdapter.Get(), &Flags);
        if (FAILED(Status))
            return Status;
        SetWindowPos(m_Window, nullptr, (int)Bounds.X, (int)Bounds.Y, (int)Bounds.Width, (int)Bounds.Height, Flags | CW_ADAPTER_SWP_FLAGS);
        return S_OK;
    }

    HRESULT
    OnAdapterVisibleBounds(
        _In_opt_ IInspectable *Args)
    {
        UNREFERENCED_PARAMETER(Args);
        return OnVisibleBoundsChange();
    }

    HRESULT
    OnAdapterVisibility(
        _In_opt_ IInspectable *Args)
    {
        typedef HRESULT (STDMETHODCALLTYPE *PFN_ADAPTER_BOOL)(IUnknown *, boolean *);
        boolean Visible = FALSE;

        UNREFERENCED_PARAMETER(Args);
        HRESULT Status = CheckAccess();
        if (FAILED(Status))
            return Status;
        auto Table = *reinterpret_cast<PFN_ADAPTER_BOOL *const *>(m_ClientAdapter.Get());
        Status = Table[CW_ADAPTER_IS_VISIBLE](m_ClientAdapter.Get(), &Visible);
        if (FAILED(Status))
            return Status;
        PostToWindow(CW_MSG_VISIBILITY, 0, Visible != FALSE);
        return S_OK;
    }

    HRESULT
    OnAdapterScaleChanged(
        _In_opt_ IInspectable *Args)
    {
        UNREFERENCED_PARAMETER(Args);
        HRESULT Status = CheckAccess();
        if (SUCCEEDED(Status))
            PostToWindow(CW_MSG_SCALE_CHANGED, 0, 0);
        return Status;
    }

    void
    SetVisible(
        _In_ bool Visible)
    {
        if (m_Visible == Visible)
            return;
        m_Visible = Visible;
        {
            CHAR Text[96];

            wsprintfA(Text, "windows.ui: CoreWindow %p visible %d, handlers %d\n", m_Window, Visible, !m_VisibilityChanged.Empty());
            OutputDebugStringA(Text);
        }
        rt::ComPtr<wuc::IVisibilityChangedEventArgs> Args;
        if (!m_VisibilityChanged.Empty() && SUCCEEDED(CwCreateVisibilityChangedEventArgs(Visible, Args.Put())))
            Raise(m_VisibilityChanged, Args.Get());
    }

    /* Mouse timestamps follow the performance counter, dated back to when the message was made */
    UINT64
    MessageTimestamp() noexcept
    {
        LARGE_INTEGER Now;
        QueryPerformanceCounter(&Now);
        const UINT64 Current = CwMicroseconds(Now.QuadPart);
        const DWORD Age = GetTickCount() - (DWORD)GetMessageTime();
        UINT64 Stamp = Age < 60000 && Age * 1000ull < Current ? Current - Age * 1000ull : Current;
        Stamp = std::max(Stamp, m_LastTimestamp);
        m_LastTimestamp = Stamp;
        return Stamp;
    }

    /* Mouse messages carry no himetric location, so the screen pixel stands in at 96 per inch */
    POINT
    HimetricFromClient(
        _In_ POINT Client) const noexcept
    {
        POINT Screen = Client;
        ClientToScreen(m_Window, &Screen);
        return { MulDiv(Screen.x, 2540, USER_DEFAULT_SCREEN_DPI), MulDiv(Screen.y, 2540, USER_DEFAULT_SCREEN_DPI) };
    }

    CW_POINTER_SAMPLE
    MouseSample(
        _In_ POINT Client,
        _In_ WPARAM Keys,
        _In_ wui::PointerUpdateKind Kind,
        _In_ INT32 Wheel,
        _In_ BOOL Horizontal) noexcept
    {
        CW_POINTER_SAMPLE Sample = {};
        const FLOAT Scale = CwScaleForWindow(m_Window);

        Sample.PointerId = CW_MOUSE_POINTER_ID;
        Sample.FrameId = ++m_NextFrame;
        Sample.DeviceType = wdi::PointerDeviceType_Mouse;
        Sample.Position = { Client.x / Scale, Client.y / Scale };
        Sample.RawPosition = Sample.Position;
        Sample.Himetric = HimetricFromClient(Client);
        Sample.Scale = Scale;
        Sample.Timestamp = MessageTimestamp();
        Sample.Left = (Keys & MK_LBUTTON) != 0;
        Sample.Right = (Keys & MK_RBUTTON) != 0;
        Sample.Middle = (Keys & MK_MBUTTON) != 0;
        Sample.X1 = (Keys & MK_XBUTTON1) != 0;
        Sample.X2 = (Keys & MK_XBUTTON2) != 0;
        Sample.InContact = Sample.Left || Sample.Right || Sample.Middle || Sample.X1 || Sample.X2;
        Sample.InRange = TRUE;
        Sample.Primary = TRUE;
        Sample.Pressure = 0.5f;
        Sample.ContactRect = { Sample.Position.X, Sample.Position.Y, 0.0f, 0.0f };
        Sample.ContactRectRaw = Sample.ContactRect;
        Sample.WheelDelta = Wheel;
        Sample.HorizontalWheel = Horizontal;
        Sample.UpdateKind = Kind;
        return Sample;
    }

    /* Raises a pointer event for a frame; false unless a handler left it handled */
    bool
    RaisePointer(
        _In_ rt::EventSource<PointerHandler> &Event,
        _In_ const CW_POINTER_SAMPLE &Sample)
    {
        rt::ComPtr<wui::IPointerPoint> Point;
        rt::ComPtr<wuc::IPointerEventArgs> Args;

        if (Event.Empty())
            return false;
        if (FAILED(CwCreatePointerPoint(Sample, Point.Put())) || FAILED(CwCreatePointerEventArgs(Point.Get(), CwKeyModifiers(), Args.Put())))
            return false;
        Raise(Event, Args.Get());
        return CwArgsHandled(Args.Get());
    }

    void
    Remember(
        _In_ const CW_POINTER_SAMPLE &Sample) noexcept
    {
        m_LastSample = Sample;
        m_HaveSample = true;
        CwRememberPointer(Sample);
    }

    /* The last frame again, as Exited and CaptureLost report it */
    CW_POINTER_SAMPLE
    LastSample() noexcept
    {
        if (m_HaveSample)
            return m_LastSample;
        POINT Cursor = {};
        GetCursorPos(&Cursor);
        ScreenToClient(m_Window, &Cursor);
        return MouseSample(Cursor, 0, wui::PointerUpdateKind_Other, 0, FALSE);
    }

    void
    ReloadCursor() noexcept
    {
        SetCursor(m_CursorHidden ? nullptr : CwCursorHandle(m_Cursor.Get()));
    }

    void
    TrackLeave() noexcept
    {
        TRACKMOUSEEVENT Track = { sizeof(Track), TME_LEAVE, m_Window, 0 };
        TrackMouseEvent(&Track);
    }

    static UINT32
    ButtonBits(
        _In_ WPARAM Keys) noexcept
    {
        return (UINT32)(Keys & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON | MK_XBUTTON1 | MK_XBUTTON2));
    }

    static wui::PointerUpdateKind
    ButtonChange(
        _In_ UINT Message,
        _In_ WPARAM WParam) noexcept
    {
        switch (Message)
        {
            case WM_LBUTTONDOWN:
                return wui::PointerUpdateKind_LeftButtonPressed;
            case WM_LBUTTONUP:
                return wui::PointerUpdateKind_LeftButtonReleased;
            case WM_RBUTTONDOWN:
                return wui::PointerUpdateKind_RightButtonPressed;
            case WM_RBUTTONUP:
                return wui::PointerUpdateKind_RightButtonReleased;
            case WM_MBUTTONDOWN:
                return wui::PointerUpdateKind_MiddleButtonPressed;
            case WM_MBUTTONUP:
                return wui::PointerUpdateKind_MiddleButtonReleased;
            case WM_XBUTTONDOWN:
                return HIWORD(WParam) == XBUTTON2 ? wui::PointerUpdateKind_XButton2Pressed : wui::PointerUpdateKind_XButton1Pressed;
            case WM_XBUTTONUP:
                return HIWORD(WParam) == XBUTTON2 ? wui::PointerUpdateKind_XButton2Released : wui::PointerUpdateKind_XButton1Released;
            default:
                return wui::PointerUpdateKind_Other;
        }
    }

    /*
     * The mouse as pointer 1: entering raises PointerEntered before the move, the first button down
     * PressedPointer and capture, other button changes PointerMoved, the last button up PointerReleased.
     * A release outside the window does not raise PointerExited, as with Windows' pointer input.
     */
    bool
    OnMouse(
        _In_ UINT Message,
        _In_ WPARAM WParam,
        _In_ LPARAM LParam)
    {
        if (((DWORD)(ULONG_PTR)GetMessageExtraInfo() & CW_PROMOTED_MASK) == CW_PROMOTED_SIGNATURE)
            return false;

        /* Win32 makes up moves when a window appears or moves under a still cursor; pointer input has none */
        const DWORD Position = GetMessagePos();
        const POINT Screen = { (SHORT)LOWORD(Position), (SHORT)HIWORD(Position) };
        const bool Moved = Screen.x != m_MouseScreen.x || Screen.y != m_MouseScreen.y;
        m_MouseScreen = Screen;

        POINT Client = { (SHORT)LOWORD(LParam), (SHORT)HIWORD(LParam) };
        const UINT32 Before = m_HaveSample ? ButtonBits((m_LastSample.Left ? MK_LBUTTON : 0) | (m_LastSample.Right ? MK_RBUTTON : 0) |
                                                         (m_LastSample.Middle ? MK_MBUTTON : 0) | (m_LastSample.X1 ? MK_XBUTTON1 : 0) |
                                                         (m_LastSample.X2 ? MK_XBUTTON2 : 0))
                                           : 0;

        if (Message == WM_MOUSEWHEEL || Message == WM_MOUSEHWHEEL)
        {
            ScreenToClient(m_Window, &Client);
            const CW_POINTER_SAMPLE Sample = MouseSample(Client, GET_KEYSTATE_WPARAM(WParam), wui::PointerUpdateKind_Other,
                                                         GET_WHEEL_DELTA_WPARAM(WParam), Message == WM_MOUSEHWHEEL);
            Remember(Sample);
            return RaisePointer(m_PointerWheelChanged, Sample);
        }

        const WPARAM Keys = Message == WM_XBUTTONDOWN || Message == WM_XBUTTONUP ? GET_KEYSTATE_WPARAM(WParam) : WParam;
        if (Message == WM_MOUSEMOVE && !Moved && ButtonBits(Keys) == Before)
            return false;
        const CW_POINTER_SAMPLE Sample = MouseSample(Client, Keys, ButtonChange(Message, WParam), 0, FALSE);
        const UINT32 After = ButtonBits(Keys);
        Remember(Sample);

        if (Message == WM_MOUSEMOVE)
        {
            RECT Area;
            GetClientRect(m_Window, &Area);
            if (PtInRect(&Area, Client))
                m_SuppressLeave = false;
            if (GetCapture() != m_Window)
                TrackLeave();

            bool Handled = false;
            if (!m_Entered)
            {
                m_Entered = true;
                Handled = RaisePointer(m_PointerEntered, Sample);
                ReloadCursor();
            }
            return RaisePointer(m_PointerMoved, Sample) || Handled;
        }

        if (!Before && After)
        {
            if (GetCapture() != m_Window)
            {
                SetCapture(m_Window);
                m_ImplicitCapture = true;
            }
            return RaisePointer(m_PointerPressed, Sample);
        }

        if (Before && !After)
        {
            const bool Handled = RaisePointer(m_PointerReleased, Sample);
            if (m_ImplicitCapture && GetCapture() == m_Window)
            {
                m_IgnoreCaptureChange = true;
                ReleaseCapture();
                m_IgnoreCaptureChange = false;

                RECT Area;
                GetClientRect(m_Window, &Area);
                if (!PtInRect(&Area, Client))
                    m_SuppressLeave = true;
            }
            m_ImplicitCapture = false;
            return Handled;
        }

        return RaisePointer(m_PointerMoved, Sample);
    }

    bool
    OnMouseLeave()
    {
        if (GetCapture() == m_Window || m_SuppressLeave || !m_Entered)
            return true;
        m_Entered = false;
        return RaisePointer(m_PointerExited, LastSample());
    }

    bool
    OnCaptureChanged()
    {
        if (m_IgnoreCaptureChange)
            return false;
        m_ImplicitCapture = false;
        return RaisePointer(m_PointerCaptureLost, LastSample());
    }

    /* Pen and touch arrive as pointer messages wherever user32 has them; frames come from GetPointerInfo */
    bool
    PointerSample(
        _In_ UINT32 PointerId,
        _Out_ CW_POINTER_SAMPLE *Sample) noexcept
    {
        auto GetInfo = (PFN_GET_POINTER_INFO)UserExport("GetPointerInfo");
        CW_POINTER_INFO Info = {};

        if (!GetInfo || !GetInfo(PointerId, &Info))
            return false;

        POINT Client = Info.PixelLocation;
        POINT Raw = Info.PixelLocationRaw;
        ScreenToClient(m_Window, &Client);
        ScreenToClient(m_Window, &Raw);
        const FLOAT Scale = CwScaleForWindow(m_Window);

        *Sample = {};
        Sample->PointerId = Info.PointerId;
        Sample->FrameId = Info.FrameId;
        Sample->Device = Info.Device;
        Sample->DeviceType = Info.Type == CW_PT_PEN ? wdi::PointerDeviceType_Pen
                             : Info.Type == CW_PT_MOUSE ? wdi::PointerDeviceType_Mouse
                                                        : wdi::PointerDeviceType_Touch;
        Sample->Position = { Client.x / Scale, Client.y / Scale };
        Sample->RawPosition = { Raw.x / Scale, Raw.y / Scale };
        Sample->Himetric = Info.HimetricLocation;
        Sample->Scale = Scale;
        Sample->Timestamp = Info.PerformanceCount ? CwMicroseconds((LONGLONG)Info.PerformanceCount) : MessageTimestamp();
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
        {
            auto GetPen = (PFN_GET_POINTER_PEN_INFO)UserExport("GetPointerPenInfo");
            CW_POINTER_PEN_INFO Pen = {};
            if (GetPen && GetPen(PointerId, &Pen))
            {
                Sample->Pressure = Pen.Pressure / 1024.0f;
                Sample->Twist = (FLOAT)Pen.Rotation;
                Sample->XTilt = (FLOAT)Pen.TiltX;
                Sample->YTilt = (FLOAT)Pen.TiltY;
                Sample->Barrel = (Pen.PenFlags & CW_PEN_BARREL) != 0;
                Sample->Inverted = (Pen.PenFlags & CW_PEN_INVERTED) != 0;
                Sample->Eraser = (Pen.PenFlags & CW_PEN_ERASER) != 0;
            }
        }
        else if (Info.Type == CW_PT_TOUCH)
        {
            auto GetTouch = (PFN_GET_POINTER_TOUCH_INFO)UserExport("GetPointerTouchInfo");
            CW_POINTER_TOUCH_INFO Touch = {};
            if (GetTouch && GetTouch(PointerId, &Touch))
            {
                RECT Contact = Touch.Contact;
                MapWindowPoints(nullptr, m_Window, reinterpret_cast<POINT *>(&Contact), 2);
                Sample->ContactRect = { Contact.left / Scale, Contact.top / Scale, (Contact.right - Contact.left) / Scale,
                                        (Contact.bottom - Contact.top) / Scale };
                Sample->Orientation = (FLOAT)Touch.Orientation;
                if (Touch.Pressure)
                    Sample->Pressure = Touch.Pressure / 1024.0f;
            }
        }
        return true;
    }

    bool
    IsPointerEntered(
        _In_ UINT32 PointerId) const noexcept
    {
        return std::find(m_EnteredPointers.begin(), m_EnteredPointers.end(), PointerId) != m_EnteredPointers.end();
    }

    void
    SetPointerEntered(
        _In_ UINT32 PointerId,
        _In_ bool Entered) noexcept
    {
        auto Where = std::find(m_EnteredPointers.begin(), m_EnteredPointers.end(), PointerId);
        try
        {
            if (Entered && Where == m_EnteredPointers.end())
                m_EnteredPointers.push_back(PointerId);
            else if (!Entered && Where != m_EnteredPointers.end())
                m_EnteredPointers.erase(Where);
        }
        catch (...)
        {
        }
    }

    bool
    OnPointer(
        _In_ UINT Message,
        _In_ WPARAM WParam)
    {
        const UINT32 PointerId = LOWORD(WParam);
        CW_POINTER_SAMPLE Sample;

        if (!PointerSample(PointerId, &Sample))
            return false;
        Remember(Sample);

        switch (Message)
        {
            case WM_POINTERUPDATE:
            {
                bool Handled = false;
                if (Sample.InRange && !IsPointerEntered(PointerId))
                {
                    SetPointerEntered(PointerId, true);
                    Handled = RaisePointer(m_PointerEntered, Sample);
                }
                return RaisePointer(m_PointerMoved, Sample) || Handled;
            }
            case WM_POINTERENTER:
                if (IsPointerEntered(PointerId))
                    return true;
                SetPointerEntered(PointerId, true);
                return RaisePointer(m_PointerEntered, Sample);
            case WM_POINTERLEAVE:
                SetPointerEntered(PointerId, false);
                return RaisePointer(m_PointerExited, Sample);
            case WM_POINTERDOWN:
                return RaisePointer(m_PointerPressed, Sample);
            case WM_POINTERUP:
                return RaisePointer(m_PointerReleased, Sample);
            case WM_POINTERCAPTURECHANGED:
                return RaisePointer(m_PointerCaptureLost, Sample);
            case WM_POINTERWHEEL:
            case WM_POINTERHWHEEL:
                Sample.WheelDelta = GET_WHEEL_DELTA_WPARAM(WParam);
                Sample.HorizontalWheel = Message == WM_POINTERHWHEEL;
                return RaisePointer(m_PointerWheelChanged, Sample);
            default:
                return false;
        }
    }

    bool
    OnKey(
        _In_ UINT Message,
        _In_ WPARAM WParam,
        _In_ LPARAM LParam)
    {
        const bool System = Message == WM_SYSKEYDOWN || Message == WM_SYSKEYUP;
        const bool Released = Message == WM_KEYUP || Message == WM_SYSKEYUP;
        rt::ComPtr<wuc::IKeyEventArgs> Args;

        /* The release of Alt goes to the system */
        if (Message == WM_KEYUP && WParam == VK_MENU)
            return false;

        /* The text input producer raises the key events itself and knows whether they were handled */
        if (m_Producer)
        {
            boolean Handled = FALSE;
            m_Producer->get_MessageHandled(&Handled);
            return Handled != FALSE;
        }

        auto &Event = System ? (Released ? m_SysKeyUp : m_SysKeyDown) : (Released ? m_KeyUp : m_KeyDown);
        if (Event.Empty() || FAILED(CwCreateKeyEventArgs((UINT32)WParam, LParam, System, Args.Put())))
            return false;
        Raise(Event, Args.Get());
        const bool Handled = CwArgsHandled(Args.Get()) != FALSE;
        ProcessSystemKeys(Args.Get(), Released);
        return Handled;
    }

    bool
    OnCharacter(
        _In_ WPARAM WParam,
        _In_ LPARAM LParam)
    {
        rt::ComPtr<wuc::ICharacterReceivedEventArgs> Args;

        /* The producer delivers characters through the consumer, as Windows' input service takes WM_CHAR first */
        if (m_Producer)
        {
            boolean Handled = FALSE;
            m_Producer->get_MessageHandled(&Handled);
            return Handled != FALSE;
        }
        if (m_CharacterReceived.Empty() || FAILED(CwCreateCharacterReceivedEventArgs((UINT32)WParam, LParam, Args.Put())))
            return false;
        Raise(m_CharacterReceived, Args.Get());
        return CwArgsHandled(Args.Get());
    }

    /*
     * WA_ACTIVE is a code activation and WA_CLICKACTIVE a pointer one. Activation goes on to the default
     * handling unless a handler moved the focus; deactivation goes on only when a handler cleared Handled.
     */
    bool
    OnActivate(
        _In_ WPARAM WParam)
    {
        const WORD State = LOWORD(WParam);
        m_ActivationMode = State ? wuc::CoreWindowActivationMode_ActivatedInForeground : wuc::CoreWindowActivationMode_Deactivated;

        rt::ComPtr<wuc::IWindowActivatedEventArgs> Args;
        const auto Public = State == WA_ACTIVE      ? wuc::CoreWindowActivationState_CodeActivated
                            : State == WA_CLICKACTIVE ? wuc::CoreWindowActivationState_PointerActivated
                                                      : wuc::CoreWindowActivationState_Deactivated;
        if (m_Activated.Empty() || FAILED(CwCreateWindowActivatedEventArgs(Public, Args.Put())))
            return false;

        HWND FocusBefore = GetFocus();
        Raise(m_Activated, Args.Get());
        if (State)
            return GetFocus() != FocusBefore;
        return CwArgsHandled(Args.Get());
    }

    bool
    OnSize(
        _In_ WPARAM WParam,
        _In_ LPARAM LParam)
    {
        if (m_Type != CwNotImmersive)
        {
            if (WParam == SIZE_MINIMIZED)
                SetVisible(false);
            else if (IsWindowVisible(m_Window))
                SetVisible(true);
        }

        /* In island transform mode only the logical size handler may resize the window */
        if (IsOneCoreTransformMode())
        {
            if (!m_InLogicalSize)
                RoFailFastWithErrorContext(E_UNEXPECTED);
            return m_LogicalSizeHandled;
        }

        const FLOAT Scale = CwScaleForWindow(m_Window);
        return RaiseWindowSize({ LOWORD(LParam) / Scale, HIWORD(LParam) / Scale });
    }

    bool
    RaiseWindowSize(
        _In_ wf::Size Size)
    {
        rt::ComPtr<wuc::IWindowSizeChangedEventArgs> Args;
        if (m_SizeChanged.Empty() || FAILED(CwCreateWindowSizeChangedEventArgs(Size, Args.Put())))
            return false;
        Raise(m_SizeChanged, Args.Get());
        return CwArgsHandled(Args.Get());
    }

    /* Reports the size again: the logical size in island transform mode, else the client area */
    void
    TriggerWindowSizeEvent()
    {
        RECT Client = {};

        if (IsOneCoreTransformMode())
        {
            RaiseWindowSize(m_LogicalSize);
            return;
        }
        if (!LegacyWindowBounds(&Client))
            return;
        const FLOAT Scale = CwScaleForWindow(m_Window);
        RaiseWindowSize({ (FLOAT)(WORD)(Client.right - Client.left) / Scale, (FLOAT)(WORD)(Client.bottom - Client.top) / Scale });
    }

    /* The client area in screen pixels; an empty rectangle and false when it cannot be had */
    bool
    LegacyWindowBounds(
        _Out_ RECT *Bounds) const noexcept
    {
        if (GetClientRect(m_Window, Bounds))
        {
            SetLastError(ERROR_SUCCESS);
            if (MapWindowPoints(m_Window, nullptr, reinterpret_cast<POINT *>(Bounds), 2) || GetLastError() == ERROR_SUCCESS)
                return true;
        }
        SetRectEmpty(Bounds);
        return false;
    }

    /* View state the shell posted; the scale flag also refreshes scales and the size */
    void
    OnViewStateMessage(
        _In_ WPARAM WParam,
        _In_ LPARAM LParam)
    {
        const UINT32 Flags = HIWORD(LParam);

        m_ViewState = LOWORD(WParam);
        m_ViewOrientation = HIWORD(WParam);
        m_AdjacentEdges = LOWORD(LParam);
        m_OnLockScreen = (Flags & CW_VIEW_FLAG_LOCK_SCREEN) != 0;
        m_HaveViewState = true;

        if (!m_ViewStateChanged.Empty())
        {
            rt::ComPtr<ViewStateChangedArgs> Args = rt::Make<ViewStateChangedArgs>(m_ViewState, m_ViewOrientation, m_AdjacentEdges, Flags);
            if (Args)
                Raise(m_ViewStateChanged, static_cast<ICwViewStateChangedEventArgs *>(Args.Get()));
        }

        if (!(Flags & CW_VIEW_FLAG_SCALE))
            return;
        if (!IsOneCoreTransformMode())
            UpdateDisplayDpi();
        TriggerWindowSizeEvent();
    }

    bool
    OnEnable(
        _In_ WPARAM WParam)
    {
        typedef HRESULT (STDMETHODCALLTYPE *PFN_PRODUCER_ENABLE)(IUnknown *, boolean);
        if (m_Producer)
            (*reinterpret_cast<PFN_PRODUCER_ENABLE *const *>(m_Producer.Get()))[CW_PRODUCER_WINDOW_ENABLED](m_Producer.Get(), WParam != 0);
        if (!m_SettingEnabled)
        {
            m_OtherDisabled = !WParam;
            NotifyProducerEnabled(WParam != 0);
        }

        rt::ComPtr<wuc::IInputEnabledEventArgs> Args;
        if (m_InputEnabled.Empty() || FAILED(CwCreateInputEnabledEventArgs(WParam != 0, Args.Put())))
            return false;
        Raise(m_InputEnabled, Args.Get());
        return CwArgsHandled(Args.Get());
    }

    /* The first WM_CLOSE raises Closed and shuts the window down unless a handler marked it handled */
    bool
    OnClose()
    {
        bool Handled = false;
        if (m_NavigationAdapter && CwNavigationClose(m_NavigationAdapter.Get(), m_Window))
            return true;
        if (m_CloseNotice)
        {
            rt::ComPtr<wuc::ICoreWindowEventArgs> Args;
            if (!m_Closed.Empty() && SUCCEEDED(CwCreateCoreWindowEventArgs(Args.Put())))
            {
                Raise(m_Closed, Args.Get());
                Handled = CwArgsHandled(Args.Get());
            }
        }
        if (!Handled)
        {
            Shutdown();
            m_CloseNotice = false;
            Handled = true;
        }
        return Handled;
    }

    /* Hands the app's automation provider to the client when a handler supplies one */
    bool
    OnGetObject(
        _In_ WPARAM WParam,
        _In_ LPARAM LParam,
        _Out_ LRESULT *Result)
    {
        typedef LRESULT (WINAPI *PFN_RETURN_PROVIDER)(HWND, WPARAM, LPARAM, IUnknown *);
        static const IID IID_RawElementProviderSimple = { 0xd6dd68d1, 0x86fd, 0x4332, { 0x86, 0x66, 0x9a, 0xbe, 0xde, 0xa2, 0xd2, 0x4c } };
        rt::ComPtr<wuc::IAutomationProviderRequestedEventArgs> Args;
        rt::ComPtr<IInspectable> Provider;
        rt::ComPtr<IUnknown> Element;

        if (m_AutomationRequested.Empty() || FAILED(CwCreateAutomationProviderRequestedEventArgs(Args.Put())))
            return false;
        Raise(m_AutomationRequested, Args.Get());
        if (!CwArgsHandled(Args.Get()) || FAILED(Args->get_AutomationProvider(Provider.Put())) || !Provider)
            return false;
        if (FAILED(Provider->QueryInterface(IID_RawElementProviderSimple, Element.PutVoid())))
            return false;

        HMODULE Automation = LoadLibraryW(L"uiautomationcore.dll");
        auto ReturnProvider = Automation ? (PFN_RETURN_PROVIDER)GetProcAddress(Automation, "UiaReturnRawElementProvider") : nullptr;
        if (!ReturnProvider)
            return false;
        *Result = ReturnProvider(m_Window, WParam, LParam, Element.Get());
        return true;
    }

    /* The modal move and size loop; ResizeStarted and ResizeCompleted come only from the frame */
    bool
    OnMoveSize(
        _In_ bool Started)
    {
        RaiseObjectEvent(Started ? m_MoveSizeStarted : m_MoveSizeCompleted);
        return false;
    }

    void
    OnDestroying()
    {
        rt::ComPtr<wuc::ICoreWindowEventArgs> Args;
        if (!m_Destroying.Empty() && SUCCEEDED(CwCreateCoreWindowEventArgs(Args.Put())))
            Raise(m_Destroying, Args.Get());
    }

    /* A change of the interaction mode only makes the window report its size again */
    bool
    OnSettingChange(
        _In_ WPARAM WParam,
        _In_ LPARAM LParam)
    {
        PCWSTR Category = reinterpret_cast<PCWSTR>(LParam);
        if (Category && CompareStringOrdinal(Category, -1, L"UserInteractionMode", -1, TRUE) == CSTR_EQUAL)
        {
            PostMessageW(m_Window, CW_MSG_SIZE_AGAIN, 0, 0);
            return false;
        }
        if (m_SettingChanged.Empty())
            return false;
        rt::ComPtr<SettingChangedArgs> Args = rt::Make<SettingChangedArgs>();
        if (!Args || FAILED(Args->Initialize((UINT32)WParam, Category)))
            return false;
        auto Public = static_cast<ICwSettingChangedEventArgs *>(Args.Get());
        Raise(m_SettingChanged, Public);
        return CwArgsHandled(Public) != FALSE;
    }

    bool
    OnSizeAgain()
    {
        RECT Client = {};
        GetClientRect(m_Window, &Client);
        return OnSize(SIZE_RESTORED, MAKELPARAM(Client.right, Client.bottom));
    }

    bool
    OnDisplayChange(
        _In_ WPARAM WParam,
        _In_ LPARAM LParam)
    {
        if (m_DisplayChanged.Empty())
            return false;
        rt::ComPtr<DisplayChangedArgs> Args = rt::Make<DisplayChangedArgs>((UINT32)WParam, wf::Size{ (FLOAT)LOWORD(LParam), (FLOAT)HIWORD(LParam) });
        if (!Args)
            return false;
        auto Public = static_cast<ICwDisplayChangedEventArgs *>(Args.Get());
        Raise(m_DisplayChanged, Public);
        return CwArgsHandled(Public) != FALSE;
    }

    /* Consolidated is raised once in the life of the window */
    void
    OnConsolidated(
        _In_ WPARAM Flags)
    {
        if (m_ConsolidatedRaised)
            return;
        if (!m_Consolidated.Empty())
        {
            rt::ComPtr<ConsolidatedArgs> Args = rt::Make<ConsolidatedArgs>((UINT32)Flags);
            if (Args)
                Raise(m_Consolidated, static_cast<ICwConsolidatedEventArgs *>(Args.Get()));
        }
        m_ConsolidatedRaised = true;
    }

    /*
     * The shell's adapter learns the new scale, Windows taking the system default factor. Outside
     * island transform mode the component display information follows the window's DPI.
     */
    void
    OnScaleChanged()
    {
        typedef HRESULT (STDMETHODCALLTYPE *PFN_ADAPTER_SET_SCALE)(IUnknown *, UINT32);
        if (m_ClientAdapter)
        {
            auto Table = *reinterpret_cast<PFN_ADAPTER_SET_SCALE *const *>(m_ClientAdapter.Get());
            Table[CW_ADAPTER_SET_SCALE](m_ClientAdapter.Get(), (UINT32)(CwScaleForWindow(nullptr) * 100.0f + 0.5f));
        }
        if (IsOneCoreTransformMode())
            return;
        UpdateDisplayDpi();
        SendDisplayInformationChanged();
    }

    /* The producer hears when the window is enabled or disabled */
    void
    NotifyProducerEnabled(
        _In_ bool Enabled)
    {
        typedef HRESULT (STDMETHODCALLTYPE *PFN_PRODUCER_ENABLED)(IUnknown *, boolean);
        if (!m_ProducerInternal)
            return;
        auto Table = *reinterpret_cast<PFN_PRODUCER_ENABLED *const *>(m_ProducerInternal.Get());
        Table[CW_PRODUCER_INPUT_ENABLED](m_ProducerInternal.Get(), Enabled);
    }

    /* The window client feature that runs this is off on desktop systems */
    static bool
    IsWindowClientEnabled() noexcept
    {
        return false;
    }

    /*
     * Hands the window to the shell's window client once its adapter is set. Component windows
     * also tell the adapter through CW_ADAPTER_CLIENT_INITIALIZE; this window is never one.
     */
    HRESULT
    WindowClientInitialize()
    {
        if (!IsWindowClientEnabled())
            return S_OK;

        m_ClientInitialized = true;
        FLOAT Display = 0.0f;
        FLOAT Raster = 0.0f;
        HRESULT Status = m_Layout->get_DisplayScale(&Display);
        if (SUCCEEDED(Status))
            Status = m_Layout->get_RasterizationScale(&Raster);
        return Status;
    }

    /*
     * The window's input site and the input objects InputHost hangs on it. Windows fails the
     * window when they cannot be made; here InputHost may not offer them, so each is optional.
     */
    void
    InitializeInputSystem() noexcept
    {
        if (FAILED(CreateInputSite(nullptr)))
            return;
        AttachMessageDelivery();
        AttachDelegationObject();
    }

    /* A window hosting an island takes the site of the island's content visual, any other its own */
    HRESULT
    CreateInputSite(
        _In_opt_ IInspectable *IslandVisual) noexcept
    {
        rt::ComPtr<IInspectable> Site;

        HRESULT Status = CwGetInputSite(m_Window, IslandVisual, Site.Put());
        if (FAILED(Status))
            return Status;
        CloseInputSite();
        m_InputSite = std::move(Site);
        return S_OK;
    }

    void
    CloseInputSite() noexcept
    {
        rt::ComPtr<IInspectable> Site = std::move(m_InputSite);
        rt::ComPtr<wf::IClosable> Closable;

        if (Site && SUCCEEDED(Site.As(Closable)))
            Closable->Close();
    }

    /* Messages of the window come through the delivery of its window site, made once per site */
    void
    AttachMessageDelivery() noexcept
    {
        rt::ComPtr<IInspectable> Site;

        if (SUCCEEDED(CwGetInputSite(m_Window, nullptr, Site.Put())))
            CwConnectMessageDelivery(Site.Get(), m_Window, CwDeliveryCoreWindow, true);
    }

    /* InputHost's delegation input object for the window, made from its window site */
    void
    AttachDelegationObject() noexcept
    {
        typedef HRESULT (STDMETHODCALLTYPE *PFN_OBJECT_CREATE)(IUnknown *, IInspectable *, IInspectable **);
        typedef HRESULT (STDMETHODCALLTYPE *PFN_OBJECT_ENABLE)(IUnknown *, boolean);
        static const IID DelegationStatics = { 0x9f03be69, 0xe03a, 0x55d5, { 0x81, 0xf0, 0xe4, 0xff, 0x27, 0x65, 0xd7, 0x5c } };
        static const WCHAR DelegationClass[] = L"Windows.UI.Internal.Input.InputDelegationInputObject";
        HSTRING_HEADER Header;
        HSTRING Name;
        rt::ComPtr<IUnknown> ObjectFactory;
        rt::ComPtr<IInspectable> Site;
        rt::ComPtr<IInspectable> Object;

        if (FAILED(CwGetInputSite(m_Window, nullptr, Site.Put())) || !Site)
            return;

        if (FAILED(WindowsCreateStringReference(DelegationClass, ARRAYSIZE(DelegationClass) - 1, &Header, &Name)) ||
            FAILED(RoGetActivationFactory(Name, DelegationStatics, ObjectFactory.PutVoid())))
        {
            return;
        }
        auto Create = *reinterpret_cast<PFN_OBJECT_CREATE *const *>(ObjectFactory.Get());
        if (FAILED(Create[CW_DELEGATION_STATICS_CREATE](ObjectFactory.Get(), Site.Get(), Object.Put())) || !Object)
            return;
        m_DelegationObject = Object;

        if (!CwActivateHostPresent())
        {
            auto Enable = *reinterpret_cast<PFN_OBJECT_ENABLE *const *>(m_DelegationObject.Get());
            Enable[CW_DELEGATION_OBJECT_ENABLE](m_DelegationObject.Get(), TRUE);
        }
    }

    /* The window's DPI scale as legacy transforms see it */
    FLOAT
    LegacyDpiScale() const noexcept
    {
        return CwScaleForWindow(m_Window);
    }

    /* What a window shows before any host says otherwise: no transform, its DPI and its client area */
    cwabi::CW_COMPONENT_DISPLAY
    DefaultDisplayState() const noexcept
    {
        cwabi::CW_COMPONENT_DISPLAY State = {};
        RECT Client;

        const FLOAT Dpi = LegacyDpiScale();
        State.AggregateTransform.M11 = 1.0f;
        State.AggregateTransform.M22 = 1.0f;
        State.AggregateTransform.M33 = 1.0f;
        State.AggregateTransform.M44 = 1.0f;
        State.AggregateScaleFactor = { Dpi, Dpi };
        State.DpiScaleFactor = { Dpi, Dpi };
        if (LegacyWindowBounds(&Client))
        {
            State.Bounds = { (FLOAT)Client.left, (FLOAT)Client.top, (FLOAT)(Client.right - Client.left),
                             (FLOAT)(Client.bottom - Client.top) };
        }
        return State;
    }

    static HRESULT
    CreateDisplayInformation(
        _In_ cwabi::IComponentDisplayInformationFactory *Factory,
        _In_ const cwabi::CW_COMPONENT_DISPLAY &State,
        _Outptr_ cwabi::IComponentDisplayInformation **Result)
    {
        return Factory->CreateComponentDisplayInformation(State.AggregateTransform, State.AggregateScaleFactor, State.DpiScaleFactor,
                                                          State.RotationAngle, State.Bounds, Result);
    }

    /* Done once: the default state is both the latest and the current one, and the live object starts from it */
    void
    InitializeDisplayInformation()
    {
        rt::ComPtr<IActivationFactory> Activation;
        rt::ComPtr<cwabi::IComponentDisplayInformationFactory> Factory;

        if (m_CdiReady)
            return;
        m_CdiLatest = DefaultDisplayState();
        m_CdiCurrent = m_CdiLatest;
        if (FAILED(CwCreateComponentDisplayInformationFactory(Activation.Put())) || FAILED(Activation.As(Factory)))
            return;
        m_CdiPrivate.Reset();
        if (SUCCEEDED(CreateDisplayInformation(Factory.Get(), m_CdiCurrent, m_CdiPrivate.Put())))
            m_CdiReady = true;
    }

    /* The aggregate scale keeps its ratio to the DPI scale when the DPI changes */
    void
    UpdateDisplayDpi()
    {
        InitializeDisplayInformation();
        const FLOAT Dpi = LegacyDpiScale();
        m_CdiCurrent.AggregateScaleFactor.X = m_CdiCurrent.AggregateScaleFactor.X / m_CdiCurrent.DpiScaleFactor.X * Dpi;
        m_CdiCurrent.AggregateScaleFactor.Y = m_CdiCurrent.AggregateScaleFactor.Y / m_CdiCurrent.DpiScaleFactor.Y * Dpi;
        m_CdiCurrent.DpiScaleFactor = { Dpi, Dpi };
    }

    /* ComponentDisplayInformationChanged, then the display adapter hears the scale was taken */
    void
    SendDisplayInformationChanged()
    {
        typedef HRESULT (STDMETHODCALLTYPE *PFN_ADAPTER_GET)(IUnknown *, IUnknown **);
        typedef HRESULT (STDMETHODCALLTYPE *PFN_SCALE_APPLIED)(IUnknown *);
        rt::ComPtr<IUnknown> Display;

        rt::ComPtr<ComponentDisplayChangedArgs> Args = rt::Make<ComponentDisplayChangedArgs>();
        if (Args)
            Raise(m_DisplayInformationChanged, static_cast<ICwComponentDisplayChangedEventArgs *>(Args.Get()));
        if (!m_ClientAdapter)
            return;
        auto Client = *reinterpret_cast<PFN_ADAPTER_GET *const *>(m_ClientAdapter.Get());
        if (FAILED(Client[CW_ADAPTER_SCALE](m_ClientAdapter.Get(), Display.Put())) || !Display)
            return;
        auto Table = *reinterpret_cast<PFN_SCALE_APPLIED *const *>(Display.Get());
        Table[CW_DISPLAY_ADAPTER_SCALE_APPLIED](Display.Get());
    }

    /* Differences below FLT_EPSILON do not count */
    bool
    IsDisplayStateDifferent(
        _In_ const cwabi::CW_COMPONENT_DISPLAY &State) const noexcept
    {
        auto Far = [](FLOAT Left, FLOAT Right) { return Left - Right > FLT_EPSILON || Right - Left > FLT_EPSILON; };
        auto Apart = [&](const FLOAT *Left, const FLOAT *Right, size_t Count) {
            for (size_t Index = 0; Index < Count; Index++)
            {
                if (Far(Left[Index], Right[Index]))
                    return true;
            }
            return false;
        };
        const cwabi::CW_COMPONENT_DISPLAY &Old = m_CdiLatest;

        return Apart(&Old.AggregateTransform.M11, &State.AggregateTransform.M11, 16) ||
               Apart(&Old.AggregateScaleFactor.X, &State.AggregateScaleFactor.X, 2) ||
               Apart(&Old.DpiScaleFactor.X, &State.DpiScaleFactor.X, 2) || Apart(&Old.Bounds.X, &State.Bounds.X, 4) ||
               Far(Old.RotationAngle, State.RotationAngle);
    }

    bool
    OnThemeChanged()
    {
        rt::ComPtr<wuc::ICoreWindowEventArgs> Args;
        if (m_ThemeChanged.Empty() || FAILED(CwCreateCoreWindowEventArgs(Args.Put())))
            return false;
        Raise(m_ThemeChanged, Args.Get());
        return CwArgsHandled(Args.Get());
    }

    /* Only mouse input is asked for; anything larger than a RAWINPUT is not mouse input */
    void
    OnRawInput(
        _In_ LPARAM LParam) noexcept
    {
        RAWINPUT Input;
        UINT Size = sizeof(Input);

        if (!m_RawSink)
            return;
        if (GetRawInputData(reinterpret_cast<HRAWINPUT>(LParam), RID_INPUT, &Input, &Size, sizeof(Input.header)) == (UINT)-1)
            return;
        if (Input.header.dwType == RIM_TYPEMOUSE)
            m_RawSink->OnRawMouse(Input.header.hDevice, Input.data.mouse);
    }

    bool
    HandleMessage(
        _In_ UINT Message,
        _In_ WPARAM WParam,
        _In_ LPARAM LParam,
        _Out_ LRESULT *Result)
    {
        *Result = 0;
        switch (Message)
        {
            case WM_MOUSEMOVE:
            case WM_LBUTTONDOWN:
            case WM_LBUTTONUP:
            case WM_RBUTTONDOWN:
            case WM_RBUTTONUP:
            case WM_MBUTTONDOWN:
            case WM_MBUTTONUP:
            case WM_XBUTTONDOWN:
            case WM_XBUTTONUP:
            case WM_MOUSEWHEEL:
            case WM_MOUSEHWHEEL:
                if (!OnMouse(Message, WParam, LParam))
                    return false;
                *Result = Message == WM_XBUTTONDOWN || Message == WM_XBUTTONUP;
                return true;

            case WM_MOUSELEAVE:
                return OnMouseLeave();

            case WM_CAPTURECHANGED:
                return OnCaptureChanged();

            case WM_POINTERUPDATE:
            case WM_POINTERDOWN:
            case WM_POINTERUP:
            case WM_POINTERENTER:
            case WM_POINTERLEAVE:
            case WM_POINTERCAPTURECHANGED:
            case WM_POINTERWHEEL:
            case WM_POINTERHWHEEL:
                return OnPointer(Message, WParam);

            case WM_KEYDOWN:
            case WM_KEYUP:
            case WM_SYSKEYDOWN:
            case WM_SYSKEYUP:
                if (m_KeySink && m_KeySink->OnInterceptedKey(Message, WParam, LParam))
                    return true;
                return OnKey(Message, WParam, LParam);

            case WM_CHAR:
                return OnCharacter(WParam, LParam);

            case WM_INPUT:
                OnRawInput(LParam);
                return false;

            case WM_THEMECHANGED:
                return OnThemeChanged();

            case WM_ACTIVATE:
                return OnActivate(WParam);

            case WM_SIZE:
                return OnSize(WParam, LParam);

            case WM_SHOWWINDOW:
                if (m_Type != CwNotImmersive)
                    SetVisible(WParam != 0);
                return false;

            case CW_MSG_VISIBILITY:
                SetVisible(LParam != 0);
                return true;

            case CW_MSG_CONSOLIDATED:
                OnConsolidated(WParam);
                return true;

            case CW_MSG_SIZE_AGAIN:
                return OnSizeAgain();

            case CW_MSG_VISIBLE_BOUNDS:
                OnVisibleBoundsChange();
                return true;

            case CW_MSG_SCALE_CHANGED:
                OnScaleChanged();
                return true;

            case CW_MSG_VIEW_STATE:
                OnViewStateMessage(WParam, LParam);
                return true;

            case WM_MOUSEACTIVATE:
                if (!m_NoPointerActivate)
                    return false;
                *Result = MA_NOACTIVATE;
                return true;

            case WM_MOVE:
                RaiseObjectEvent(m_PositionChanged);
                return false;

            case WM_SETTINGCHANGE:
                return OnSettingChange(WParam, LParam);

            case WM_DISPLAYCHANGE:
            case WM_DWMCOMPOSITIONCHANGED:
                return OnDisplayChange(WParam, LParam);

            case WM_CONTEXTMENU:
                /* The keyboard request was already raised from the key that made it */
                if (m_Producer && LParam == -1)
                    return true;
                return RaiseContextMenu(LParam, GetMessageExtraInfo());

            case CW_MSG_DROP_CAPTURE:
                if (GetCapture() == m_Window)
                {
                    m_IgnoreCaptureChange = true;
                    ReleaseCapture();
                    m_IgnoreCaptureChange = false;
                    RaisePointer(m_PointerCaptureLost, LastSample());
                }
                return true;

            case WM_ENABLE:
                return OnEnable(WParam);

            case WM_CLOSE:
                return OnClose();

            case WM_APPCOMMAND:
                if (GET_APPCOMMAND_LPARAM(LParam) != APPCOMMAND_BROWSER_BACKWARD || !m_NavigationAdapter ||
                    !CwNavigationBack(m_NavigationAdapter.Get()))
                {
                    return false;
                }
                *Result = TRUE;
                return true;

            case WM_DESTROY:
                OnDestroying();
                if (m_Type != CwNotImmersive)
                    Shutdown();
                return false;

            case WM_NCDESTROY:
                SetRawMouseSink(nullptr);
                m_KeySink = nullptr;
                SetWindowLongPtrW(m_Window, CW_WINDOW_SLOT, 0);
                return false;

            case WM_GETOBJECT:
                return OnGetObject(WParam, LParam, Result);

            case WM_SETCURSOR:
                return LOWORD(LParam) == HTCLIENT;

            case WM_ENTERSIZEMOVE:
                return OnMoveSize(true);

            case WM_EXITSIZEMOVE:
                return OnMoveSize(false);

            default:
                return false;
        }
    }

    const INT32 m_Type;
    const DWORD m_ThreadId;
    const rt::ComPtr<wuc::ICoreDispatcher> m_Dispatcher;
    CoreDispatcher *const m_DispatcherObject;
    HWND m_Window = nullptr;
    IUnknown *m_Marshaler = nullptr;

    bool m_ShutDown = false;
    bool m_CloseNotice = true;
    bool m_Visible = false;
    bool m_ActivateReported = false;
    bool m_AppDisabled = false;
    bool m_ShellDisabled = false;
    bool m_OtherDisabled = false;
    bool m_SettingEnabled = false;
    bool m_NoPointerActivate = false;
    bool m_InLogicalSize = false;
    bool m_LogicalSizeHandled = false;
    bool m_ClientInitialized = false;
    wf::Size m_LogicalSize = {};

    bool m_HaveViewState = false;
    bool m_OnLockScreen = false;
    UINT32 m_ViewState = 0;
    UINT32 m_ViewOrientation = 0;
    UINT32 m_AdjacentEdges = 0;

    bool m_CdiReady = false;
    bool m_CdiSubscribed = false;
    UINT32 m_CdiFlags = 0;
    EventRegistrationToken m_CdiToken = {};
    cwabi::CW_COMPONENT_DISPLAY m_CdiLatest = {};
    cwabi::CW_COMPONENT_DISPLAY m_CdiCurrent = {};
    rt::ComPtr<cwabi::IComponentDisplayInformation> m_CdiPrivate;
    rt::ComPtr<CoreWindowLayout> m_Layout;
    rt::ComPtr<IUnknown> m_DelegationObject;
    rt::ComPtr<IInspectable> m_InputSite;
    bool m_MessageHandled = false;
    bool m_CursorHidden = false;
    wuc::CoreWindowActivationMode m_ActivationMode = wuc::CoreWindowActivationMode_Deactivated;

    bool m_Entered = false;
    bool m_ImplicitCapture = false;
    bool m_IgnoreCaptureChange = false;
    bool m_SuppressLeave = false;
    bool m_HaveSample = false;
    POINT m_MouseScreen = {};
    UINT32 m_NextFrame = 0;
    UINT64 m_LastTimestamp = 0;
    CW_POINTER_SAMPLE m_LastSample = {};
    std::vector<UINT32> m_EnteredPointers;

    rt::ComPtr<wuc::ICoreCursor> m_Cursor;
    rt::ComPtr<wfc::IPropertySet> m_Properties;
    rt::ComPtr<IInspectable> m_Automation;
    rt::ComPtr<ABI::Windows::UI::IUIContext> m_Context;
    rt::ComPtr<IWindowInformation> m_Information;
    rt::ComPtr<IInspectable> m_Attached[CwAttachCount];
    CwRawMouseSink *m_RawSink = nullptr;
    CwKeyInterceptSink *m_KeySink = nullptr;
    rt::ComPtr<IUnknown> m_ClientAdapter;
    rt::ComPtr<IUnknown> m_NavigationAdapter;
    rt::ComPtr<ICwTextInputProducer> m_Producer;
    std::vector<PendingDepart> m_PendingDepart;
    boolean m_NonCuiDepartFocus = FALSE;
    rt::ComPtr<IUnknown> m_ProducerInternal;

    bool m_CaptureEnabled = true;
    bool m_ConsolidatedRaised = false;
    INT32 m_BoundsMode = CW_BOUNDS_USE_VISIBLE;
    INT32 m_GetBoundsBehavior = 0;
    INT32 m_DisplayInformationBehavior = 0;
    INT32 m_FocusBehavior = 0;
    INT32 m_HostedMode = 0;
    INT32 m_DescendentMode = 0;
    INT32 m_Components = 0;
    UINT32 m_ActivationViewId = 0;
    bool m_KeyPressed[256] = {};
    bool m_KeyHandled[256] = {};

    rt::EventSource<WindowHandler<wuc::WindowActivatedEventArgs>> m_Activated{ rt::EventWrap::Direct };
    rt::EventSource<WindowHandler<wuc::AutomationProviderRequestedEventArgs>> m_AutomationRequested{ rt::EventWrap::Direct };
    rt::EventSource<WindowHandler<wuc::CharacterReceivedEventArgs>> m_CharacterReceived{ rt::EventWrap::Direct };
    rt::EventSource<WindowHandler<wuc::CoreWindowEventArgs>> m_Closed{ rt::EventWrap::Direct };
    rt::EventSource<CW_THEME_HANDLER> m_ThemeChanged{ rt::EventWrap::Direct };
    rt::EventSource<WindowHandler<wuc::InputEnabledEventArgs>> m_InputEnabled{ rt::EventWrap::Direct };
    rt::EventSource<WindowHandler<wuc::KeyEventArgs>> m_KeyDown{ rt::EventWrap::Direct };
    rt::EventSource<WindowHandler<wuc::KeyEventArgs>> m_KeyUp{ rt::EventWrap::Direct };
    rt::EventSource<PointerHandler> m_PointerCaptureLost{ rt::EventWrap::Direct };
    rt::EventSource<PointerHandler> m_PointerEntered{ rt::EventWrap::Direct };
    rt::EventSource<PointerHandler> m_PointerExited{ rt::EventWrap::Direct };
    rt::EventSource<PointerHandler> m_PointerMoved{ rt::EventWrap::Direct };
    rt::EventSource<PointerHandler> m_PointerPressed{ rt::EventWrap::Direct };
    rt::EventSource<PointerHandler> m_PointerReleased{ rt::EventWrap::Direct };
    rt::EventSource<PointerHandler> m_PointerWheelChanged{ rt::EventWrap::Direct };
    rt::EventSource<WindowHandler<wuc::TouchHitTestingEventArgs>> m_TouchHitTesting{ rt::EventWrap::Direct };
    rt::EventSource<WindowHandler<wuc::WindowSizeChangedEventArgs>> m_SizeChanged{ rt::EventWrap::Direct };
    rt::EventSource<WindowHandler<wuc::VisibilityChangedEventArgs>> m_VisibilityChanged{ rt::EventWrap::Direct };
    rt::EventSource<WindowHandler<wuc::ClosestInteractiveBoundsRequestedEventArgs>> m_ClosestBounds{ rt::EventWrap::Direct };
    rt::EventSource<ResizeHandler> m_ResizeStarted{ rt::EventWrap::Direct };
    rt::EventSource<ResizeHandler> m_ResizeCompleted{ rt::EventWrap::Direct };
    rt::EventSource<RedirectHandler> m_RoutedAway{ rt::EventWrap::Direct };
    rt::EventSource<RedirectHandler> m_RoutedTo{ rt::EventWrap::Direct };
    rt::EventSource<RedirectHandler> m_RoutedReleased{ rt::EventWrap::Direct };
    rt::EventSource<ICwContextMenuWindowHandler> m_ContextMenu{ rt::EventWrap::Direct };
    rt::EventSource<ICwDisplayChangedHandler> m_DisplayChanged{ rt::EventWrap::Direct };
    rt::EventSource<ICwConsolidatedHandler> m_Consolidated{ rt::EventWrap::Direct };
    rt::EventSource<CwWindowObjectHandler> m_LayoutBoundsChanged{ rt::EventWrap::Direct };
    rt::EventSource<CwWindowObjectHandler> m_VisibleBoundsChanged{ rt::EventWrap::Direct };
    rt::EventSource<WindowHandler<wuc::KeyEventArgs>> m_SysKeyDown{ rt::EventWrap::Direct };
    rt::EventSource<WindowHandler<wuc::KeyEventArgs>> m_SysKeyUp{ rt::EventWrap::Direct };
    rt::EventSource<CwWindowObjectHandler> m_PositionChanged{ rt::EventWrap::Direct };
    rt::EventSource<ICwSettingChangedHandler> m_SettingChanged{ rt::EventWrap::Direct };
    rt::EventSource<ICwViewStateChangedHandler> m_ViewStateChanged{ rt::EventWrap::Direct };
    rt::EventSource<WindowHandler<wuc::CoreWindowEventArgs>> m_Destroying{ rt::EventWrap::Direct };
    rt::EventSource<ICwComponentDisplayHandler> m_DisplayInformationChanged{ rt::EventWrap::Direct };
    rt::EventSource<ICwInputDelegatedHandler> m_InputDelegated{ rt::EventWrap::Direct };
    rt::EventSource<CwWindowObjectHandler> m_MoveSizeStarted{ rt::EventWrap::Direct };
    rt::EventSource<CwWindowObjectHandler> m_MoveSizeCompleted{ rt::EventWrap::Direct };
    rt::EventSource<CwWindowObjectHandler> m_InputConfigured{ rt::EventWrap::Direct };
    rt::EventSource<ICwFocusNavigatingHandler> m_FocusNavigating{ rt::EventWrap::Direct };
    rt::EventSource<CwWindowObjectHandler> m_RestoreFocus{ rt::EventWrap::Direct };
    rt::EventSource<WindowHandler<wuc::WindowActivatedEventArgs>> m_RootActivate{ rt::EventWrap::Direct };
};

namespace
{
    /* GetForCurrentThread is all the class offers; windows come from the creation export */
    class CoreWindowFactory final : public rt::ActivationFactory<CoreWindowFactory, wuc::ICoreWindowStatic>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Core.CoreWindow"; }

        STDMETHODIMP
        GetForCurrentThread(
            wuc::ICoreWindow **Window) override
        {
            if (!Window)
                return E_POINTER;
            return CoreWindow::FindForThread(Window);
        }
    };
}

FLOAT
CwScaleForWindow(
    _In_opt_ HWND Window) noexcept
{
    auto GetDpi = (PFN_GET_DPI_FOR_WINDOW)UserExport("GetDpiForWindow");
    UINT Dpi = Window && GetDpi ? GetDpi(Window) : 0;

    if (!Dpi)
    {
        HDC Screen = GetDC(nullptr);
        Dpi = Screen ? GetDeviceCaps(Screen, LOGPIXELSX) : USER_DEFAULT_SCREEN_DPI;
        if (Screen)
            ReleaseDC(nullptr, Screen);
    }
    return Dpi ? Dpi / (FLOAT)USER_DEFAULT_SCREEN_DPI : 1.0f;
}

UINT64
CwMicroseconds(
    _In_ LONGLONG Counter) noexcept
{
    static LARGE_INTEGER Frequency;
    if (!Frequency.QuadPart)
        QueryPerformanceFrequency(&Frequency);
    return (UINT64)(Counter / Frequency.QuadPart) * 1000000ull + (UINT64)(Counter % Frequency.QuadPart) * 1000000ull / Frequency.QuadPart;
}

HRESULT
CwGetWindowForThread(
    _Outptr_result_maybenull_ wuc::ICoreWindow **Window) noexcept
{
    return CoreWindow::FindForThread(Window);
}

HWND
CwWindowHandle(
    _In_ wuc::ICoreWindow *Window) noexcept
{
    CoreWindow *Object = CoreWindow::FromInterface(Window);
    return Object ? Object->WindowHandle() : nullptr;
}

HRESULT
CwWindowAttachment(
    _In_ wuc::ICoreWindow *Window,
    _In_ CW_WINDOW_ATTACHMENT Slot,
    _In_ PFN_CW_MAKE_ATTACHMENT Make,
    _Outptr_ IInspectable **Result) noexcept
{
    CoreWindow *Object = CoreWindow::FromInterface(Window);
    *Result = nullptr;
    if (!Object)
        return E_INVALIDARG;
    return Object->Attachment(Slot, Make, Result);
}

HRESULT
CwAddThemeChanged(
    _In_ wuc::ICoreWindow *Window,
    _In_ CW_THEME_HANDLER *Handler,
    _Out_ EventRegistrationToken *Token) noexcept
{
    CoreWindow *Object = CoreWindow::FromInterface(Window);
    if (!Object)
        return E_INVALIDARG;
    return Object->AddThemeChanged(Handler, Token);
}

void
CwRemoveThemeChanged(
    _In_ wuc::ICoreWindow *Window,
    _In_ EventRegistrationToken Token) noexcept
{
    CoreWindow *Object = CoreWindow::FromInterface(Window);
    if (Object)
        Object->RemoveThemeChanged(Token);
}

HRESULT
CwSetRawMouseSink(
    _In_ HWND Window,
    _In_opt_ CwRawMouseSink *Sink) noexcept
{
    CoreWindow *Object = CoreWindow::FromWindow(Window);
    if (!Object)
        return Sink ? HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE) : S_OK;
    return Object->SetRawMouseSink(Sink);
}

HRESULT
CwSetKeyInterceptSink(
    _In_ HWND Window,
    _In_opt_ CwKeyInterceptSink *Sink) noexcept
{
    CoreWindow *Object = CoreWindow::FromWindow(Window);
    if (!Object)
        return Sink ? RPC_E_WRONG_THREAD : S_OK;
    Object->SetKeyInterceptSink(Sink);
    return S_OK;
}

HRESULT
CwCreateCoreWindowFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<CoreWindowFactory>(Factory);
}

/**
 * @brief
 * Creates the CoreWindow of the calling thread, which becomes its UI thread.
 *
 * @param[in] Type
 * One of CW_WINDOW_TYPE. Desktop processes may only create CwNotImmersive windows;
 * CwImmersiveHosted needs an owner and CwImmersiveTest is refused.
 *
 * @param[in] Title
 * The window title; must not be NULL.
 *
 * @param[in] Attributes
 * Window attribute flags of the caller. None of them change the window here.
 *
 * @param[in] Owner
 * The owner of a hosted window; ignored for the other types.
 *
 * @param[in] Iid
 * The interface to hand out, normally ICoreWindow.
 *
 * @return
 * E_INVALIDARG for a bad type or title, E_ILLEGAL_METHOD_CALL when the thread already has a window,
 * or what QueryInterface for Iid returns.
 */
extern "C"
HRESULT
WINAPI
PrivateCreateCoreWindow(
    _In_ INT32 Type,
    _In_opt_ PCWSTR Title,
    _In_ INT32 X,
    _In_ INT32 Y,
    _In_ UINT32 Width,
    _In_ UINT32 Height,
    _In_ DWORD Attributes,
    _In_opt_ HWND Owner,
    _In_ REFIID Iid,
    _Outptr_ void **Window)
{
    rt::ComPtr<wuc::ICoreWindow> Existing;
    rt::ComPtr<wuc::ICoreDispatcher> Dispatcher;

    UNREFERENCED_PARAMETER(Attributes);

    *Window = nullptr;
    if (!Title)
        return Fail(E_INVALIDARG);

    switch (Type)
    {
        case CwImmersiveHosted:
            if (!Owner)
                return Fail(E_INVALIDARG);
            [[fallthrough]];
        case CwImmersiveBody:
        case CwImmersiveDock:
        case CwImmersiveBodyActive:
        case CwImmersiveDockActive:
            if (!HasPackageIdentity())
                return Fail(E_INVALIDARG);
            break;
        case CwNotImmersive:
            break;
        default:
            return Fail(E_INVALIDARG);
    }

    CoreWindow::FindForThread(Existing.Put());
    if (Existing)
        return Fail(E_ILLEGAL_METHOD_CALL);

    HRESULT Status = CwGetThreadDispatcher(Dispatcher.Put());
    if (FAILED(Status))
        return Status;

    auto Created = rt::Adopt(new (std::nothrow) CoreWindow(Type, Dispatcher.Get()));
    if (!Created)
        return E_OUTOFMEMORY;

    Status = Created->Initialize(Title, X, Y, (INT32)Width, (INT32)Height);
    if (SUCCEEDED(Status))
        Status = Created->QueryInterface(Iid, Window);
    return Status;
}
