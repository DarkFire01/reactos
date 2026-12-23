/*
 * PROJECT:     ReactOS Windows.UI
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.UI.Core.CoreWindowSite, the host side of a CoreWindow shown as a component
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.ui.hpp"
#include "compabi.hpp"
#include "coreinput.hpp"
#include <rt/async.hpp>

namespace
{
    struct ICwCoreWindowSite;

    /* What NavigateFocusInfoCreate fills and the text input service passes along */
    typedef struct _CW_NAVIGATE_FOCUS_INFO
    {
        UINT32 Reason;
        RECT Origin;
        UINT32 Reserved[2];
        GUID Sequence;
        BYTE Extra[12];
    } CW_NAVIGATE_FOCUS_INFO;

    static_assert(sizeof(CW_NAVIGATE_FOCUS_INFO) == 56, "navigate focus info size");

    /* Events the broker signals for a view, in the order it hands out their handles */
    enum CW_VIEW_EVENT
    {
        CwViewReady = 0,
        CwViewClosed = 1,
        CwViewModalDialog = 2,
        CwViewEventCount = 3
    };

    /* DelegateInput kinds of an InputDelegationInputObject */
    const INT32 SiteDelegateRelease = 17;
    const INT32 SiteDelegateTake = 18;

    /* Rights flags of ConfigureComponentRightsForHost */
    const UINT32 SiteRightsReserved = 0x1;
    const UINT32 SiteRightsText = 0x2;

    const DWORD SiteCloakAttribute = 13;

    typedef HRESULT (WINAPI *PFN_CORE_UI_CREATE)(IUnknown **);
    typedef VOID (WINAPI *PFN_NAVIGATE_FOCUS_INFO_CREATE)(UINT32, UINT32, const RECT *, CW_NAVIGATE_FOCUS_INFO *);
    typedef HRESULT (WINAPI *PFN_DWM_SET_ATTRIBUTE)(HWND, DWORD, LPCVOID, DWORD);
    typedef BOOL (WINAPI *PFN_NAVIGATE_FOCUS)(HWND, INT32);
    typedef BOOL (WINAPI *PFN_ONECORE_TRANSFORM_MODE)(VOID);
    typedef HRESULT (WINAPI *PFN_CREATE_INPUT_SYSTEM_CONNECTION)(IUnknown *, void **);

    /* What inputhost calls when input was attempted on the view; not a COM interface */
    struct __declspec(novtable) ICwInputAttemptedCallback
    {
        virtual void STDMETHODCALLTYPE OnInputAttempted() = 0;
    };

    /* inputhost's connection; slot 3 returns a ComPtr through a hidden result pointer */
    struct __declspec(uuid("691e614e-57d1-4148-86d1-dfef65d8396c")) __declspec(novtable) ICwInputSystemConnection : IUnknown
    {
        virtual IUnknown **STDMETHODCALLTYPE CreateInputAttemptedDeliveryClient(IUnknown **Client, UINT32 ViewId,
                                                                                 ICwInputAttemptedCallback *Callback) = 0;
    };

    /* EventHandler<Boolean> */
    struct __declspec(uuid("6ea71ff9-100d-54c3-bb4a-6922523cf9a9")) __declspec(novtable) ICwBoolEventHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(IInspectable *Sender, boolean Value) = 0;
    };

    using ObjectHandler = cwcomp::IInspectableEventHandler;

    struct __declspec(uuid("b357b2a5-6263-424c-92a0-0000966af02f")) __declspec(novtable) ICwComponentWindowActivatedEventArgs : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_WindowActivated(boolean *Value) = 0;
    };

    /* TypedEventHandler<CoreWindowSite, ComponentWindowActivatedEventArgs> */
    struct __declspec(uuid("6be4f3e3-d3d4-5578-a27a-ddbffcac8b02")) __declspec(novtable) ICwActivatedHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(ICwCoreWindowSite *Sender, ICwComponentWindowActivatedEventArgs *Args) = 0;
    };

    struct __declspec(uuid("a506a3df-9b2c-4d4b-97d5-cde7c37b1304")) __declspec(novtable) ICwNavigationFocusInfo : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE get_NavigateFocusInfo(UINT32 Size, void *Info) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_NavigateFocusInfo(const void *Info) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_OriginAnchor(UINT64 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_OriginAnchor(UINT64 Value) = 0;
    };

    /* TypedEventHandler<CoreWindowSite, NavigationFocusEventArgs> */
    struct __declspec(uuid("e0651831-8e29-5111-98b8-4b621ef71808")) __declspec(novtable) ICwFocusDepartingHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(ICwCoreWindowSite *Sender, ICwNavigationFocusEventArgs *Args) = 0;
    };

    struct __declspec(uuid("b66132c2-cabe-4dd6-9936-f38ccfda5288")) __declspec(novtable) ICwCoreWindowSite : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Position(wf::Point *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Position(wf::Point Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Bounds(wf::Rect *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Bounds(wf::Rect Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE SiteSlot10() = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Visible(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE SiteSlot12() = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsInputEnabled(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE SiteSlot14() = 0;
        virtual HRESULT STDMETHODCALLTYPE SiteSlot15() = 0;
        virtual HRESULT STDMETHODCALLTYPE SetFocus(INT32 Direction) = 0;
        virtual HRESULT STDMETHODCALLTYPE InvokeBackNavigation() = 0;
        virtual HRESULT STDMETHODCALLTYPE SiteSlot18() = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsSuspendable(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsComponentVisualConnected(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsComponentVisualConnected(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE SiteSlot22() = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ComponentPointerActivationPolicy(INT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ComponentWindowActivated(ICwActivatedHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ComponentWindowActivated(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_WindowReady(ObjectHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_WindowReady(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_WindowClosed(ObjectHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_WindowClosed(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE SiteSlot30() = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsModalDialogEnabled(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ModalDialog(ObjectHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ModalDialog(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE DelegateInput(UINT32 Id, boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_InputAttempted(ObjectHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_InputAttempted(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE RequestBackNavigation() = 0;
        virtual HRESULT STDMETHODCALLTYPE add_BackNavigated(ICwBoolEventHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_BackNavigated(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE SiteSlot40() = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ComponentDisplayInformation(cwabi::IComponentDisplayInformation *Value) = 0;
    };

    struct __declspec(uuid("d5ccc20d-8f76-480d-95b6-e3be2e94a5c2")) __declspec(novtable) ICwCoreWindowSitePrivate : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Close() = 0;
        virtual HRESULT STDMETHODCALLTYPE Connect() = 0;
        virtual HRESULT STDMETHODCALLTYPE Disconnect() = 0;
        virtual HRESULT STDMETHODCALLTYPE RemoveComponent(UINT32 ViewId) = 0;
        virtual HRESULT STDMETHODCALLTYPE StartListeningToViewEvents(UINT32 ViewId) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ComponentDisplayInformationForWeakRef(IInspectable *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE PrivateSlot12() = 0;
        virtual HRESULT STDMETHODCALLTYPE DispatchViewEventCall(INT32 Event) = 0;
        virtual HRESULT STDMETHODCALLTYPE InvokeViewEvent(UINT32 ViewId, INT32 Event) = 0;
    };

    struct __declspec(uuid("49a4b96a-169e-4d7f-8070-91ac8360ff5e")) __declspec(novtable) ICwComponentUIBridge : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE SetBackNavigationHandler(IUnknown *Handler) = 0;
    };

    struct __declspec(uuid("b00ae9e1-ed35-4cf7-a5e6-ac793103f561")) __declspec(novtable) ICwSiteFocus : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateNavigationFocusEventArgs(INT32 Reason, wf::Rect Origin, ICwNavigationFocusEventArgs **Args) = 0;
        virtual HRESULT STDMETHODCALLTYPE NavigateFocus(ICwNavigationFocusEventArgs *Args) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_FocusDeparting(ICwFocusDepartingHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_FocusDeparting(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE PrivateCreateNavigationFocusEventArgs(ICwNavigationFocusEventArgs **Args) = 0;
        virtual HRESULT STDMETHODCALLTYPE NavigateFocusAsync(ICwNavigationFocusEventArgs *Args, wf::IAsyncOperation<bool> **Operation) = 0;
        virtual HRESULT STDMETHODCALLTYPE NavigateFocusComplete(GUID Sequence, boolean Activated) = 0;
    };

    struct __declspec(uuid("d8f989fb-d861-4b69-909b-fdf6e04f36c8")) __declspec(novtable) ICwTextInputConsumerSite : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE InvokeComponentWindowActivatedEventHandlers(boolean Activated) = 0;
        virtual HRESULT STDMETHODCALLTYPE InvokeNavigationFocusEventHandlers(ICwNavigationFocusEventArgs *Args) = 0;
        virtual HRESULT STDMETHODCALLTYPE ConsumerSiteSlot8() = 0;
    };

    struct __declspec(uuid("04e1a192-f10a-4940-9c0c-a83e2b107240")) __declspec(novtable) ICwSiteIslands : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ComponentIslandTransformsMode(INT32 *Value) = 0;
    };

    struct __declspec(uuid("80f60887-e5fe-4ccc-8e11-ec19222753bc")) __declspec(novtable) ICwSiteDisplayInformation : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_DisableComponentDisplayInformation(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_DisableComponentDisplayInformation(boolean Value) = 0;
    };

    struct __declspec(uuid("8bcbef91-b0f1-4927-883e-a73fe6053bf8")) __declspec(novtable) ICwSiteRights : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE ConfigureComponentRightsForHost(UINT32 Flags, UINT32 Mask) = 0;
    };

    /* The component host's site, as the creation export receives it */
    struct __declspec(uuid("f2a57aa9-917a-48d5-8e22-841e6dae347a")) __declspec(novtable) ICwComponentSite : IInspectable
    {
    };

    struct __declspec(uuid("4f43b367-57d8-4e5b-94e2-805fee4e1faa")) __declspec(novtable) ICwComponentSitePrivate : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE ComponentSlot6() = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HostWindow(UINT64 *Window) = 0;
        virtual HRESULT STDMETHODCALLTYPE ComponentSlot8() = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ViewInstanceId(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE ComponentSlot10() = 0;
        virtual HRESULT STDMETHODCALLTYPE get_WindowHandle(HWND *Value) = 0;
    };

    struct __declspec(uuid("1df5e153-44f3-4410-be24-0cb10cf07e0c")) __declspec(novtable) ICwSiteInputSiteProvider : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_InputSite(IInspectable **Value) = 0;
    };

    /* What the shell's broker provider hands out */
    struct __declspec(uuid("0f4accb1-d8f9-4011-ba37-2557925a78cf")) __declspec(novtable) ICwBrokerProvider : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE QueryService(REFGUID Service, REFIID Iid, void **Object) = 0;
    };

    /* The shell's component UI broker, which owns the view of a hosted CoreWindow */
    struct __declspec(uuid("1f79f7de-20bf-4591-930a-d490b78fb09f")) __declspec(novtable) ICwCuiBroker : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Show(UINT32 ViewId) = 0;
        virtual HRESULT STDMETHODCALLTYPE Hide(UINT32 ViewId) = 0;
        virtual HRESULT STDMETHODCALLTYPE Close(UINT32 ViewId) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetBoundsComponent(UINT32 ViewId, FLOAT Width, FLOAT Height) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetScreenBoundsComponent(UINT32 ViewId, wf::Rect Bounds) = 0;
        virtual HRESULT STDMETHODCALLTYPE RequestActivation(UINT32 ViewId) = 0;
        virtual HRESULT STDMETHODCALLTYPE RequestBack(UINT32 ViewId, ICwBoolEventHandler *Handler) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetIsSuspendable(UINT32 ViewId, boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetHostViewInstanceId(UINT32 ViewId, UINT32 *HostViewId) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetPointerActivationPolicy(UINT32 ViewId, INT32 Policy) = 0;
        virtual HRESULT STDMETHODCALLTYPE RemoveComponent(UINT32 ViewId) = 0;
        virtual HRESULT STDMETHODCALLTYPE RegisterComponentForHost(UINT32 ViewId, UINT32 HostViewId, UINT32 Flags) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetModalDialogEnabled(UINT32 ViewId, boolean Value) = 0;
    };

    struct __declspec(uuid("a0f8891c-f94b-47eb-8435-f2c9fbe28535")) __declspec(novtable) ICwCuiBrokerTransforms : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetIslandTransformsMode(UINT32 ViewId, INT32 *Mode) = 0;
    };

    struct __declspec(uuid("c627f5bc-391f-403b-9af5-7f749012fddb")) __declspec(novtable) ICwViewEventHandles : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE HandlesSlot3() = 0;
        virtual HRESULT STDMETHODCALLTYPE HandlesSlot4() = 0;
        virtual HRESULT STDMETHODCALLTYPE GetViewEventHandles(UINT32 ViewId, UINT32 Count, HANDLE *Handles) = 0;
    };

    /* What Windows.UI.Core.TextInput.dll ordinal 1501 hands out */
    struct __declspec(uuid("5c03956e-8555-4f3f-8534-e921e1fb3f73")) __declspec(novtable) ICwTextInputProducerSite : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Connect(ICwTextInputConsumerSite *Site, UINT32 ViewId) = 0;
        virtual HRESULT STDMETHODCALLTYPE Disconnect() = 0;
    };

    struct __declspec(uuid("45d6ab70-88fd-493d-9f8f-4630a444d64f")) __declspec(novtable) ICwTextInputProducerSiteInternal : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE NavigateFocus(ICwNavigationFocusEventArgs *Args) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetInputEnabled(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE DelegateInput(UINT32 Id, UINT32 ViewId, boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE ConfigureRights(UINT32 Flags, UINT32 Mask) = 0;
        virtual HRESULT STDMETHODCALLTYPE NavigationFocusComplete(GUID Sequence, boolean Activated) = 0;
    };

    /* Windows.UI.Internal.Input.InputDelegationInputObject */
    struct __declspec(uuid("9f03be69-e03a-55d5-81f0-e4ff2765d75c")) __declspec(novtable) ICwInputDelegationStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Create(IInspectable *InputSite, IInspectable **Object) = 0;
    };

    struct __declspec(novtable) ICwInputDelegationObject : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE DelegationSlot6() = 0;
        virtual HRESULT STDMETHODCALLTYPE DelegateInput(UINT32 Id, INT32 Kind) = 0;
    };

    using WindowObjectHandler = wf::ITypedEventHandler<wuc::CoreWindow *, IInspectable *>;

    /* Private CoreWindow interfaces a site follows the window through, when the window has them */
    struct __declspec(uuid("c12779d8-85d2-43e5-901a-95dd4f8ecba3")) __declspec(novtable) ICwInternalCoreWindow2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Window2Slot6() = 0;
        virtual HRESULT STDMETHODCALLTYPE Window2Slot7() = 0;
        virtual HRESULT STDMETHODCALLTYPE Window2Slot8() = 0;
        virtual HRESULT STDMETHODCALLTYPE Window2Slot9() = 0;
        virtual HRESULT STDMETHODCALLTYPE Window2Slot10() = 0;
        virtual HRESULT STDMETHODCALLTYPE Window2Slot11() = 0;
        virtual HRESULT STDMETHODCALLTYPE Window2Slot12() = 0;
        virtual HRESULT STDMETHODCALLTYPE Window2Slot13() = 0;
        virtual HRESULT STDMETHODCALLTYPE Window2Slot14() = 0;
        virtual HRESULT STDMETHODCALLTYPE Window2Slot15() = 0;
        virtual HRESULT STDMETHODCALLTYPE Window2Slot16() = 0;
        virtual HRESULT STDMETHODCALLTYPE Window2Slot17() = 0;
        virtual HRESULT STDMETHODCALLTYPE Window2Slot18() = 0;
        virtual HRESULT STDMETHODCALLTYPE add_WindowMoved(WindowObjectHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_WindowMoved(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("205ee45c-ad7c-425f-9c19-0f2c0861be77")) __declspec(novtable) ICwInternalCoreWindow4 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Window4Slot6() = 0;
        virtual HRESULT STDMETHODCALLTYPE Window4Slot7() = 0;
        virtual HRESULT STDMETHODCALLTYPE Window4Slot8() = 0;
        virtual HRESULT STDMETHODCALLTYPE Window4Slot9() = 0;
        virtual HRESULT STDMETHODCALLTYPE Window4Slot10() = 0;
        virtual HRESULT STDMETHODCALLTYPE Window4Slot11() = 0;
        virtual HRESULT STDMETHODCALLTYPE Window4Slot12() = 0;
        virtual HRESULT STDMETHODCALLTYPE Window4Slot13() = 0;
        virtual HRESULT STDMETHODCALLTYPE Window4Slot14() = 0;
        virtual HRESULT STDMETHODCALLTYPE add_HostMoveSizeStarted(WindowObjectHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_HostMoveSizeStarted(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_HostMoveSizeCompleted(WindowObjectHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_HostMoveSizeCompleted(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("d6959d35-300c-4b32-a2a7-193be6508e14")) __declspec(novtable) ICwInternalCoreWindow5 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Window5Slot6() = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsHostedInSite(boolean Value) = 0;
    };

    struct __declspec(uuid("5f882a05-d594-48bc-9a5a-fd3b9ce90390")) __declspec(novtable) ICwCoreWindowActivation : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE ActivationSlot6() = 0;
        virtual HRESULT STDMETHODCALLTYPE ActivationSlot7() = 0;
        virtual HRESULT STDMETHODCALLTYPE ActivationSlot8() = 0;
        virtual HRESULT STDMETHODCALLTYPE Activate() = 0;
    };

    /* The back navigation handler a component UI bridge takes; only its IID is checked */
    struct __declspec(uuid("6723b702-a620-59ad-be1b-dbb8d6f48dd4")) __declspec(novtable) ICwBackNavigationHandler : IUnknown
    {
    };

    /** @brief A delegate that calls a callable each time it is invoked, unlike the one-shot rt::Delegate */
    template <class Interface, class Function, class Member = decltype(&Interface::Invoke)>
    class SiteDelegate;

    template <class Interface, class Function, class Owner, class... Args>
    class SiteDelegate<Interface, Function, HRESULT (STDMETHODCALLTYPE Owner::*)(Args...)> final : public Interface
    {
    public:
        explicit SiteDelegate(
            Function Callable) : m_Callable(std::move(Callable))
        {
            rt::ObjectCount.fetch_add(1);
        }

        ~SiteDelegate()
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
            if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, __uuidof(Interface)) || IsEqualIID(Iid, IID_IAgileObject))
            {
                *Object = static_cast<Interface *>(this);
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
            Args... Arguments) override
        {
            return m_Callable(Arguments...);
        }

    private:
        std::atomic<ULONG> m_References{ 1 };
        Function m_Callable;
    };

    template <class Interface, class Function>
    rt::ComPtr<Interface>
    MakeSiteDelegate(
        Function &&Callable) noexcept
    {
        return rt::Adopt<Interface>(new (std::nothrow) SiteDelegate<Interface, std::decay_t<Function>>(std::forward<Function>(Callable)));
    }

    /** @brief Windows.UI.Core.ComponentWindowActivatedEventArgs */
    class ComponentActivatedArgs final
        : public rt::Object<ComponentActivatedArgs, ICwComponentWindowActivatedEventArgs, wuc::ICoreWindowEventArgs>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Core.ComponentWindowActivatedEventArgs"; }
        static bool Agile() noexcept { return false; }
        static constexpr ULONG WeakReferenceSlot = 1;

        explicit ComponentActivatedArgs(
            _In_ boolean Activated) noexcept : m_Activated(Activated)
        {
        }

        STDMETHODIMP
        get_WindowActivated(
            boolean *Value) override
        {
            *Value = m_Activated;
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
        boolean m_Activated;
        boolean m_Handled = FALSE;
    };

    /** @brief Windows.UI.Core.NavigationFocusEventArgs, carrying the focus info the text input service passes on */
    class NavigationFocusArgs final
        : public rt::Object<NavigationFocusArgs, ICwNavigationFocusEventArgs, wuc::ICoreWindowEventArgs, rt::Cloaked<ICwNavigationFocusInfo>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Core.NavigationFocusEventArgs"; }
        static constexpr ULONG WeakReferenceSlot = 1;

        /* Without TextInputFramework the info is filled here: the reason, the origin and a new sequence */
        void
        Initialize(
            _In_ INT32 Reason,
            _In_ const wf::Rect &Origin,
            _In_ UINT64 Anchor,
            _In_ UINT32 ViewId)
        {
            static PFN_NAVIGATE_FOCUS_INFO_CREATE CreateInfo;
            static bool Looked;
            RECT Bounds;

            m_Origin = Origin;
            m_Anchor = Anchor;
            m_RequestActivation = FALSE;
            m_Handled = FALSE;
            Bounds.left = (LONG)Origin.X;
            Bounds.top = (LONG)Origin.Y;
            Bounds.right = (LONG)(Origin.X + Origin.Width);
            Bounds.bottom = (LONG)(Origin.Y + Origin.Height);

            if (!Looked)
            {
                HMODULE Framework = LoadLibraryExW(L"TextInputFramework.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
                CreateInfo = Framework ? (PFN_NAVIGATE_FOCUS_INFO_CREATE)GetProcAddress(Framework, "NavigateFocusInfoCreate") : nullptr;
                Looked = true;
            }
            if (CreateInfo)
            {
                CreateInfo((UINT32)Reason, ViewId, &Bounds, &m_Info);
                return;
            }
            m_Info.Reason = (UINT32)Reason;
            m_Info.Origin = Bounds;
            CoCreateGuid(&m_Info.Sequence);
        }

        STDMETHODIMP
        get_Reason(
            INT32 *Value) override
        {
            *Value = (INT32)m_Info.Reason;
            return S_OK;
        }

        STDMETHODIMP
        get_Origin(
            wf::Rect *Value) override
        {
            *Value = m_Origin;
            return S_OK;
        }

        STDMETHODIMP
        get_RequestActivation(
            boolean *Value) override
        {
            *Value = m_RequestActivation;
            return S_OK;
        }

        STDMETHODIMP
        put_RequestActivation(
            boolean Value) override
        {
            m_RequestActivation = Value;
            return S_OK;
        }

        STDMETHODIMP
        get_SequenceNumber(
            GUID *Value) override
        {
            *Value = m_Info.Sequence;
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

        STDMETHODIMP
        get_NavigateFocusInfo(
            UINT32 Size,
            void *Info) override
        {
            if (Size != sizeof(m_Info))
                return E_INVALIDARG;
            if (!Info)
                return E_POINTER;
            memcpy(Info, &m_Info, sizeof(m_Info));
            return S_OK;
        }

        /* New info starts the request over: activation and handled reset and the origin follows the info */
        STDMETHODIMP
        put_NavigateFocusInfo(
            const void *Info) override
        {
            if (!Info)
                return E_POINTER;
            memcpy(&m_Info, Info, sizeof(m_Info));
            m_RequestActivation = FALSE;
            m_Handled = FALSE;
            m_Origin.X = (FLOAT)m_Info.Origin.left;
            m_Origin.Y = (FLOAT)m_Info.Origin.top;
            m_Origin.Width = (FLOAT)(m_Info.Origin.right - m_Info.Origin.left);
            m_Origin.Height = (FLOAT)(m_Info.Origin.bottom - m_Info.Origin.top);
            return S_OK;
        }

        STDMETHODIMP
        get_OriginAnchor(
            UINT64 *Value) override
        {
            *Value = m_Anchor;
            return S_OK;
        }

        STDMETHODIMP
        put_OriginAnchor(
            UINT64 Value) override
        {
            m_Anchor = Value;
            return S_OK;
        }

    private:
        CW_NAVIGATE_FOCUS_INFO m_Info = {};
        wf::Rect m_Origin = {};
        UINT64 m_Anchor = 0;
        boolean m_RequestActivation = FALSE;
        boolean m_Handled = FALSE;
    };

    using BoolOperation = rt::AsyncOperation<wf::IAsyncOperation<bool>>;

    class CoreWindowSite;

    /* What a view event wait needs on the thread pool: the site, weakly, and which event it is */
    struct ViewWaitContext
    {
        rt::ComPtr<IWeakReference> Site;
        INT32 Event;
    };

    /** @brief The site of a CoreWindow shown as a component of another app, kept in step through the shell's broker */
    class CoreWindowSite final
        : public rt::Object<CoreWindowSite, ICwCoreWindowSite, ICwCoreWindowSitePrivate, ICwComponentUIBridge, ICwSiteFocus,
                            ICwTextInputConsumerSite, ICwSiteIslands, ICwSiteDisplayInformation, ICwSiteRights>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Core.CoreWindowSite"; }
        static bool Agile() noexcept { return false; }
        static constexpr ULONG WeakReferenceSlot = 1;

        ~CoreWindowSite()
        {
            for (UINT Index = 0; Index < CwViewEventCount; Index++)
            {
                if (m_Waits[Index])
                {
                    SetThreadpoolWait(m_Waits[Index], nullptr, nullptr);
                    WaitForThreadpoolWaitCallbacks(m_Waits[Index], TRUE);
                    CloseThreadpoolWait(m_Waits[Index]);
                }
                if (m_Events[Index])
                    CloseHandle(m_Events[Index]);
            }
        }

        /* Remembers its thread and itself, and joins the thread's CoreUI session */
        HRESULT
        RuntimeClassInitialize()
        {
            m_CreatorThread = GetCurrentThreadId();
            HRESULT Status = GetWeakReference(m_Self.Put());
            if (FAILED(Status))
                return Status;

            HMODULE Messaging = LoadLibraryW(L"coremessaging.dll");
            auto CreateSession = Messaging ? (PFN_CORE_UI_CREATE)GetProcAddress(Messaging, "CoreUICreate") : nullptr;
            if (CreateSession)
                return CreateSession(m_CoreUI.Put());
            return S_OK;
        }

        /* Ties the site to its host, the shell's broker and a text input producer site */
        HRESULT
        SiteInitialize(
            _In_ IInspectable *Host,
            _In_ REFIID Iid,
            _Outptr_ void **Site)
        {
            static const CLSID BrokerProvider = { 0x3480a401, 0xbde9, 0x4407, { 0xbc, 0x02, 0x79, 0x8a, 0x86, 0x6a, 0xc0, 0x51 } };
            rt::ComPtr<ICwComponentSite> HostSite;
            rt::ComPtr<IWeakReferenceSource> Source;
            rt::ComPtr<ICwBrokerProvider> Provider;
            rt::ComPtr<wuc::ICoreWindow> ThreadWindow;
            rt::ComPtr<IUnknown> ProducerSite;

            HRESULT Status = Host->QueryInterface(__uuidof(ICwComponentSite), HostSite.PutVoid());
            if (FAILED(Status))
                return Status;
            Status = HostSite.As(Source);
            if (FAILED(Status))
                return Status;
            Status = Source->GetWeakReference(m_HostSite.Put());
            if (FAILED(Status))
                return Status;

            Status = QueryInterface(Iid, Site);
            if (FAILED(Status))
                return Status;

            Status = CoCreateInstance(BrokerProvider, nullptr, CLSCTX_LOCAL_SERVER, __uuidof(ICwBrokerProvider), Provider.PutVoid());
            if (FAILED(Status))
                return Status;
            Status = Provider->QueryService(__uuidof(ICwCuiBroker), __uuidof(ICwCuiBroker), m_Broker.PutVoid());
            if (FAILED(Status))
                return Status;

            CwGetWindowForThread(ThreadWindow.Put());
            m_NoCoreWindow = !ThreadWindow;

            Status = CwCreateTextInputProducerSite(FALSE, ProducerSite.Put());
            if (FAILED(Status))
                return Status;
            m_ProducerSite.Attach(reinterpret_cast<ICwTextInputProducerSite *>(ProducerSite.Detach()));
            return S_OK;
        }

        /* ICoreWindowSite */
        STDMETHODIMP
        get_Position(
            wf::Point *Value) override
        {
            AcquireSRWLockShared(&m_Lock);
            *Value = { m_Bounds.X, m_Bounds.Y };
            ReleaseSRWLockShared(&m_Lock);
            return S_OK;
        }

        STDMETHODIMP
        put_Position(
            wf::Point Value) override
        {
            AcquireSRWLockExclusive(&m_Lock);
            m_Bounds.X = Value.X;
            m_Bounds.Y = Value.Y;
            ReleaseSRWLockExclusive(&m_Lock);
            return S_OK;
        }

        STDMETHODIMP
        get_Bounds(
            wf::Rect *Value) override
        {
            AcquireSRWLockShared(&m_Lock);
            *Value = m_Bounds;
            ReleaseSRWLockShared(&m_Lock);
            return S_OK;
        }

        /* Bounds only travel to the broker once the view is known; mode 0 wants them in screen pixels */
        STDMETHODIMP
        put_Bounds(
            wf::Rect Value) override
        {
            UINT32 ViewId;
            INT32 Mode = 0;

            if (m_DisplayDisabled)
                return S_OK;
            if (!m_Connected && !m_NoCoreWindow)
                return S_OK;

            HRESULT Status = ViewInstanceId(&ViewId);
            if (FAILED(Status))
                return Status;
            if (ViewId)
            {
                AcquireSRWLockExclusive(&m_Lock);
                m_Bounds = Value;
                ReleaseSRWLockExclusive(&m_Lock);

                get_ComponentIslandTransformsMode(&Mode);
                if (!Mode)
                {
                    Status = HostClientToScreen(&Value);
                    if (FAILED(Status))
                        return Status;
                }
                /* With island transforms the shell only needs the size; otherwise the screen rectangle */
                if (m_Broker)
                {
                    Status = Mode ? m_Broker->SetBoundsComponent(ViewId, Value.Width, Value.Height)
                                  : m_Broker->SetScreenBoundsComponent(ViewId, Value);
                    if (FAILED(Status))
                        return Status;
                }
            }
            m_BoundsSet = true;
            return S_OK;
        }

        STDMETHODIMP
        SiteSlot10() override
        {
            return E_NOTIMPL;
        }

        STDMETHODIMP
        put_Visible(
            boolean Value) override
        {
            UINT32 ViewId;
            HRESULT Status = ViewInstanceId(&ViewId);
            if (FAILED(Status))
                return Status;
            return Value ? m_Broker->Show(ViewId) : m_Broker->Hide(ViewId);
        }

        STDMETHODIMP
        SiteSlot12() override
        {
            return E_NOTIMPL;
        }

        STDMETHODIMP
        put_IsInputEnabled(
            boolean Value) override
        {
            rt::ComPtr<ICwTextInputProducerSiteInternal> Internal;

            if (!m_ProducerSite)
                return E_UNEXPECTED;
            HRESULT Status = m_ProducerSite.As(Internal);
            if (FAILED(Status))
                return Status;
            return Internal->SetInputEnabled(Value);
        }

        STDMETHODIMP
        SiteSlot14() override
        {
            return E_NOTIMPL;
        }

        STDMETHODIMP
        SiteSlot15() override
        {
            return E_NOTIMPL;
        }

        /* Through the broker under the activation host; on the desktop user32 moves focus between the windows */
        STDMETHODIMP
        SetFocus(
            INT32 Direction) override
        {
            rt::ComPtr<ICwComponentSitePrivate> Private;

            HRESULT Status = ResolveSitePrivate(&Private);
            if (FAILED(Status))
                return Status;

            if (m_Broker && CwActivateHostPresent())
            {
                UINT32 ViewId = 0;
                Status = Private->get_ViewInstanceId(&ViewId);
                if (FAILED(Status))
                    return Status;
                return m_Broker->RequestActivation(ViewId);
            }

            HWND Window = nullptr;
            Status = Private->get_WindowHandle(&Window);
            if (FAILED(Status))
                return Status;
            HMODULE User32 = GetModuleHandleW(L"user32.dll");
            auto Navigate = User32 ? (PFN_NAVIGATE_FOCUS)GetProcAddress(User32, "NavigateFocus") : nullptr;
            if (!Navigate)
                return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
            if (!Navigate(Window, Direction))
                return HRESULT_FROM_WIN32(GetLastError());
            return S_OK;
        }

        STDMETHODIMP
        InvokeBackNavigation() override
        {
            return RequestBack();
        }

        STDMETHODIMP
        SiteSlot18() override
        {
            return E_NOTIMPL;
        }

        STDMETHODIMP
        put_IsSuspendable(
            boolean Value) override
        {
            UINT32 ViewId;
            HRESULT Status = ViewInstanceId(&ViewId);
            if (FAILED(Status))
                return Status;
            return m_Broker->SetIsSuspendable(ViewId, Value);
        }

        STDMETHODIMP
        get_IsComponentVisualConnected(
            boolean *Value) override
        {
            *Value = m_VisualConnected;
            return S_OK;
        }

        /* A component whose visual is not connected keeps its window cloaked */
        STDMETHODIMP
        put_IsComponentVisualConnected(
            boolean Value) override
        {
            HMODULE Dwm = LoadLibraryExW(L"dwmapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            auto SetAttribute = Dwm ? (PFN_DWM_SET_ATTRIBUTE)GetProcAddress(Dwm, "DwmSetWindowAttribute") : nullptr;

            if (SetAttribute)
            {
                rt::ComPtr<ICwComponentSitePrivate> Private;
                HWND Window = nullptr;

                if (SUCCEEDED(ResolveSitePrivate(&Private)))
                    Private->get_WindowHandle(&Window);
                if (Window)
                {
                    const BOOL Cloak = !Value;
                    HRESULT Status = SetAttribute(Window, SiteCloakAttribute, &Cloak, sizeof(Cloak));
                    if (FAILED(Status))
                        return Status;
                }
            }
            m_VisualConnected = Value;
            return S_OK;
        }

        STDMETHODIMP
        SiteSlot22() override
        {
            return E_NOTIMPL;
        }

        /* Policy 1 keeps clicks from activating the component; on the desktop that is WS_EX_NOACTIVATE */
        STDMETHODIMP
        put_ComponentPointerActivationPolicy(
            INT32 Value) override
        {
            UINT32 ViewId;
            HRESULT Status = ViewInstanceId(&ViewId);
            if (FAILED(Status))
                return Status;
            Status = m_Broker->SetPointerActivationPolicy(ViewId, Value);
            if (FAILED(Status) || CwActivateHostPresent())
                return Status;

            rt::ComPtr<ICwComponentSitePrivate> Private;
            HWND Window = nullptr;
            Status = ResolveSitePrivate(&Private);
            if (FAILED(Status))
                return Status;
            Status = Private->get_WindowHandle(&Window);
            if (FAILED(Status))
                return Status;

            const LONG_PTR Style = GetWindowLongPtrW(Window, GWL_EXSTYLE);
            const LONG_PTR Wanted = Value == 1 ? (Style | WS_EX_NOACTIVATE) : (Style & ~(LONG_PTR)WS_EX_NOACTIVATE);
            if (Wanted != Style)
                SetWindowLongPtrW(Window, GWL_EXSTYLE, Wanted);
            return S_OK;
        }

        STDMETHODIMP
        add_ComponentWindowActivated(
            ICwActivatedHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_Activated.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_ComponentWindowActivated(
            EventRegistrationToken Token) override
        {
            return m_Activated.Remove(Token);
        }

        STDMETHODIMP
        add_WindowReady(
            ObjectHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_WindowReady.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_WindowReady(
            EventRegistrationToken Token) override
        {
            return m_WindowReady.Remove(Token);
        }

        STDMETHODIMP
        add_WindowClosed(
            ObjectHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_WindowClosed.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_WindowClosed(
            EventRegistrationToken Token) override
        {
            return m_WindowClosed.Remove(Token);
        }

        STDMETHODIMP
        SiteSlot30() override
        {
            return E_NOTIMPL;
        }

        STDMETHODIMP
        put_IsModalDialogEnabled(
            boolean Value) override
        {
            UINT32 ViewId;
            HRESULT Status = ViewInstanceId(&ViewId);
            if (FAILED(Status))
                return Status;
            return m_Broker->SetModalDialogEnabled(ViewId, Value);
        }

        STDMETHODIMP
        add_ModalDialog(
            ObjectHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_ModalDialog.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_ModalDialog(
            EventRegistrationToken Token) override
        {
            return m_ModalDialog.Remove(Token);
        }

        /* Hands input to or takes it from the component, through the text input service and the input site */
        STDMETHODIMP
        DelegateInput(
            UINT32 Id,
            boolean Value) override
        {
            rt::ComPtr<ICwTextInputProducerSiteInternal> Internal;
            UINT32 ViewId;

            if (!Id && Value)
                return S_OK;
            if (!m_ProducerSite)
                return E_UNEXPECTED;

            HRESULT Status = ViewInstanceId(&ViewId);
            if (FAILED(Status))
                return Status;
            Status = m_ProducerSite.As(Internal);
            if (FAILED(Status))
                return Status;
            Status = Internal->DelegateInput(Id, ViewId, Value);
            if (FAILED(Status))
                return Status;

            rt::ComPtr<IInspectable> HostSite = ResolveSite();
            rt::ComPtr<ICwSiteInputSiteProvider> Provider;
            rt::ComPtr<IInspectable> InputSite;
            if (HostSite && SUCCEEDED(HostSite.As(Provider)) && SUCCEEDED(Provider->get_InputSite(InputSite.Put())) && InputSite)
            {
                rt::ComPtr<ICwInputDelegationStatics> Statics;
                rt::ComPtr<IInspectable> Created;
                Status = RoGetActivationFactory(rt::StringReference(L"Windows.UI.Internal.Input.InputDelegationInputObject").Get(),
                                                __uuidof(ICwInputDelegationStatics), Statics.PutVoid());
                if (FAILED(Status))
                    return Status;
                Status = Statics->Create(InputSite.Get(), Created.Put());
                if (FAILED(Status))
                    return Status;
                auto Delegation = reinterpret_cast<ICwInputDelegationObject *>(Created.Get());
                Status = Delegation->DelegateInput(Id, Value ? SiteDelegateTake : SiteDelegateRelease);
                if (FAILED(Status))
                    return Status;
            }
            return S_OK;
        }

        /* The first handler connects to the input system and registers the view for InputAttempted */
        STDMETHODIMP
        add_InputAttempted(
            ObjectHandler *Handler,
            EventRegistrationToken *Token) override
        {
            UINT32 ViewId = 0;

            AcquireSRWLockExclusive(&m_Lock);
            HRESULT Status = m_InputAttempted.Add(Handler, Token);
            if (SUCCEEDED(Status) && !m_InputSystem)
                Status = ConnectInputSystem();
            if (SUCCEEDED(Status) && !m_AttemptClient)
            {
                Status = AttemptViewId(&ViewId);
                if (SUCCEEDED(Status))
                    m_InputSystem->CreateInputAttemptedDeliveryClient(m_AttemptClient.Put(), ViewId, &m_AttemptSink);
            }
            ReleaseSRWLockExclusive(&m_Lock);
            return Status;
        }

        /* The registration goes with the last handler */
        STDMETHODIMP
        remove_InputAttempted(
            EventRegistrationToken Token) override
        {
            rt::ComPtr<IUnknown> Client;

            AcquireSRWLockExclusive(&m_Lock);
            HRESULT Status = m_InputAttempted.Remove(Token);
            if (m_InputAttempted.Empty())
                Client = std::move(m_AttemptClient);
            ReleaseSRWLockExclusive(&m_Lock);
            return Status;
        }

        STDMETHODIMP
        RequestBackNavigation() override
        {
            return RequestBack();
        }

        STDMETHODIMP
        add_BackNavigated(
            ICwBoolEventHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_BackNavigated.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_BackNavigated(
            EventRegistrationToken Token) override
        {
            return m_BackNavigated.Remove(Token);
        }

        STDMETHODIMP
        SiteSlot40() override
        {
            return E_NOTIMPL;
        }

        /* Copies the display information, then hands it to the window's display info off the caller's thread */
        STDMETHODIMP
        put_ComponentDisplayInformation(
            cwabi::IComponentDisplayInformation *Value) override
        {
            cwabi::CW_COMPONENT_DISPLAY Display = {};
            wf::Rect Bounds = {};

            if (m_DisplayDisabled)
                return S_OK;
            if (!Value)
                return E_INVALIDARG;

            HRESULT Status = Value->get_AggregateTransform(&Display.AggregateTransform);
            if (SUCCEEDED(Status))
                Status = Value->get_AggregateScaleFactor(&Display.AggregateScaleFactor);
            if (SUCCEEDED(Status))
                Status = Value->get_DpiScaleFactor(&Display.DpiScaleFactor);
            if (SUCCEEDED(Status))
                Status = Value->get_RotationAngle(&Display.RotationAngle);
            if (SUCCEEDED(Status))
                Status = Value->get_Bounds(&Bounds);
            if (FAILED(Status))
                return Status;

            Display.Bounds = Bounds;
            Status = HostClientToScreen(&Display.Bounds);
            if (FAILED(Status))
                return Status;

            auto Task = new (std::nothrow) DisplayTask{ this, Display, Bounds };
            if (!Task)
                return E_OUTOFMEMORY;
            if (!TrySubmitThreadpoolCallback(RunDisplayTask, Task, nullptr))
            {
                delete Task;
                return HRESULT_FROM_WIN32(GetLastError());
            }
            return S_OK;
        }

        /* ICoreWindowSitePrivate */
        STDMETHODIMP
        Close() override
        {
            UINT32 ViewId;
            HRESULT Status;

            if (m_Connected)
            {
                Status = Disconnect();
                if (FAILED(Status))
                    return Status;
            }
            Status = ViewInstanceId(&ViewId);
            if (FAILED(Status))
                return Status;
            return m_Broker->Close(ViewId);
        }

        /* Hooks the text input producer site and the thread's CoreWindow up to the view, then listens to it */
        STDMETHODIMP
        Connect() override
        {
            rt::ComPtr<wuc::ICoreWindow> ThreadWindow;
            UINT32 ViewId;

            AcquireSRWLockExclusive(&m_ConnectLock);
            if (m_Connected)
            {
                ReleaseSRWLockExclusive(&m_ConnectLock);
                return S_OK;
            }

            HRESULT Status = ViewInstanceId(&ViewId);
            if (SUCCEEDED(Status) && m_ProducerSite)
            {
                if (!ViewId)
                {
                    DisconnectInternal(0);
                    Status = E_FAIL;
                }
                else
                {
                    Status = m_ProducerSite->Connect(static_cast<ICwTextInputConsumerSite *>(this), ViewId);
                    if (FAILED(Status))
                        DisconnectInternal(ViewId);
                }
            }

            if (SUCCEEDED(Status))
            {
                CwGetWindowForThread(ThreadWindow.Put());
                if (ThreadWindow)
                {
                    Status = FollowWindow(ThreadWindow.Get());
                }
                else if (m_CreatorThread != GetCurrentThreadId())
                {
                    Status = E_UNEXPECTED;
                }
                if (FAILED(Status))
                    DisconnectInternal(ViewId);
            }

            if (SUCCEEDED(Status))
            {
                Status = StartListeningToViewEvents(ViewId);
                if (SUCCEEDED(Status))
                    m_Connected = true;
                else
                    DisconnectInternal(ViewId);
            }
            ReleaseSRWLockExclusive(&m_ConnectLock);
            return Status;
        }

        STDMETHODIMP
        Disconnect() override
        {
            UINT32 ViewId = 0;

            AcquireSRWLockExclusive(&m_ConnectLock);
            if (m_Connected)
            {
                ViewInstanceId(&ViewId);
                DisconnectInternal(ViewId);
            }
            else
            {
                m_BoundsSet = false;
            }
            ReleaseSRWLockExclusive(&m_ConnectLock);
            return S_OK;
        }

        STDMETHODIMP
        RemoveComponent(
            UINT32 ViewId) override
        {
            UINT32 Current;
            HRESULT Status = ViewInstanceId(&Current);
            if (FAILED(Status))
                return Status;
            if (Current != ViewId)
                return E_UNEXPECTED;
            return m_Broker->RemoveComponent(ViewId);
        }

        /* The broker hands out the ready, closed and modal dialog events of the view; each gets a pool wait */
        STDMETHODIMP
        StartListeningToViewEvents(
            UINT32 ViewId) override
        {
            rt::ComPtr<ICwViewEventHandles> Handles;
            HANDLE Events[CwViewEventCount] = {};

            if (!m_Broker)
                return E_UNEXPECTED;
            HRESULT Status = m_Broker.As(Handles);
            if (FAILED(Status))
                return Status;
            Status = Handles->GetViewEventHandles(ViewId, CwViewEventCount, Events);
            if (FAILED(Status))
                return Status;

            AcquireSRWLockExclusive(&m_Lock);
            for (UINT Index = 0; Index < CwViewEventCount; Index++)
            {
                if (m_Waits[Index])
                {
                    SetThreadpoolWait(m_Waits[Index], nullptr, nullptr);
                }
                else
                {
                    m_WaitContexts[Index].Site = m_Self;
                    m_WaitContexts[Index].Event = (INT32)Index;
                    m_Waits[Index] = CreateThreadpoolWait(OnViewEvent, &m_WaitContexts[Index], nullptr);
                    if (!m_Waits[Index])
                        Status = HRESULT_FROM_WIN32(GetLastError());
                }
                if (m_Events[Index])
                    CloseHandle(m_Events[Index]);
                m_Events[Index] = Events[Index];
            }
            if (SUCCEEDED(Status))
            {
                for (UINT Index = 0; Index < CwViewEventCount; Index++)
                    SetThreadpoolWait(m_Waits[Index], m_Events[Index], nullptr);
            }
            ReleaseSRWLockExclusive(&m_Lock);
            return Status;
        }

        STDMETHODIMP
        put_ComponentDisplayInformationForWeakRef(
            IInspectable *Value) override
        {
            rt::ComPtr<IWeakReference> Weak;

            if (Value)
            {
                rt::ComPtr<IWeakReferenceSource> Source;
                HRESULT Status = Value->QueryInterface(__uuidof(IWeakReferenceSource), Source.PutVoid());
                if (FAILED(Status))
                    return Status;
                Status = Source->GetWeakReference(Weak.Put());
                if (FAILED(Status))
                    return Status;
            }
            AcquireSRWLockExclusive(&m_Lock);
            m_DisplayInformation = Weak;
            ReleaseSRWLockExclusive(&m_Lock);
            return S_OK;
        }

        STDMETHODIMP
        PrivateSlot12() override
        {
            return E_NOTIMPL;
        }

        /* Moves a view event from the pool onto the thread of the CoreWindow */
        STDMETHODIMP
        DispatchViewEventCall(
            INT32 Event) override
        {
            rt::ComPtr<wuc::ICoreDispatcher> Dispatcher;
            rt::ComPtr<wf::IAsyncAction> Action;
            UINT32 ViewId;

            HRESULT Status = ViewInstanceId(&ViewId);
            if (FAILED(Status))
                return Status;

            AcquireSRWLockShared(&m_Lock);
            rt::ComPtr<IWeakReference> WeakDispatcher = m_Dispatcher;
            ReleaseSRWLockShared(&m_Lock);
            /* A thread without a CoreWindow has no dispatcher; the event is dropped, as on Windows */
            if (!WeakDispatcher)
                return S_OK;
            Status = WeakDispatcher->Resolve(__uuidof(wuc::ICoreDispatcher), reinterpret_cast<IInspectable **>(Dispatcher.Put()));
            if (FAILED(Status))
                return Status;
            if (!Dispatcher)
                return S_OK;

            rt::ComPtr<IWeakReference> Self = m_Self;
            auto Handler = rt::MakeDelegate<wuc::IDispatchedHandler>([Self, ViewId, Event]() -> HRESULT {
                rt::ComPtr<ICwCoreWindowSitePrivate> Site;
                if (FAILED(Self->Resolve(__uuidof(ICwCoreWindowSitePrivate), reinterpret_cast<IInspectable **>(Site.Put()))) || !Site)
                    return S_OK;
                return Site->InvokeViewEvent(ViewId, Event);
            });
            if (!Handler)
                return E_OUTOFMEMORY;
            return Dispatcher->RunAsync(wuc::CoreDispatcherPriority_Normal, Handler.Get(), Action.Put());
        }

        STDMETHODIMP
        InvokeViewEvent(
            UINT32 ViewId,
            INT32 Event) override
        {
            UNREFERENCED_PARAMETER(ViewId);

            switch (Event)
            {
                case CwViewReady:
                    m_WindowReady.Invoke(nullptr, nullptr);
                    RearmWait(CwViewReady);
                    break;
                case CwViewClosed:
                    m_WindowClosed.Invoke(nullptr, nullptr);
                    break;
                case CwViewModalDialog:
                    m_ModalDialog.Invoke(nullptr, nullptr);
                    RearmWait(CwViewModalDialog);
                    break;
                default:
                    break;
            }
            return S_OK;
        }

        /* ICoreWindowComponentUIBridge */
        STDMETHODIMP
        SetBackNavigationHandler(
            IUnknown *Handler) override
        {
            rt::ComPtr<IUnknown> Checked;

            if (Handler)
            {
                HRESULT Status = Handler->QueryInterface(__uuidof(ICwBackNavigationHandler), Checked.PutVoid());
                if (FAILED(Status))
                    return Status;
            }
            AcquireSRWLockExclusive(&m_Lock);
            m_BackHandler = Checked;
            ReleaseSRWLockExclusive(&m_Lock);
            return S_OK;
        }

        /* IInternalCoreWindowSiteFocus */
        STDMETHODIMP
        CreateNavigationFocusEventArgs(
            INT32 Reason,
            wf::Rect Origin,
            ICwNavigationFocusEventArgs **Args) override
        {
            rt::ComPtr<ICwComponentSitePrivate> Private;
            UINT64 Anchor = 0;
            UINT32 ViewId;

            *Args = nullptr;
            HRESULT Status = ViewInstanceId(&ViewId);
            if (FAILED(Status))
                return Status;
            if (!ViewId)
                return E_UNEXPECTED;
            if (FAILED(ResolveSitePrivate(&Private)))
                return E_UNEXPECTED;
            Status = Private->get_HostWindow(&Anchor);
            if (FAILED(Status))
                return Status;

            wf::Rect Screen = Origin;
            HMODULE User32 = GetModuleHandleW(L"user32.dll");
            auto OneCoreMode = User32 ? (PFN_ONECORE_TRANSFORM_MODE)GetProcAddress(User32, "IsOneCoreTransformMode") : nullptr;
            if (OneCoreMode && OneCoreMode())
            {
                /* Island transforms are identity here, so only the CoreWindow requirement remains */
                rt::ComPtr<wuc::ICoreWindow> ThreadWindow;
                CwGetWindowForThread(ThreadWindow.Put());
                if (!ThreadWindow)
                    return E_UNEXPECTED;
            }
            else
            {
                HWND Window = (HWND)(ULONG_PTR)Anchor;
                POINT ClientOrigin = {};
                const FLOAT Scale = CwScaleForWindow(Window);
                ClientToScreen(Window, &ClientOrigin);
                Screen.X = (FLOAT)ClientOrigin.x + Origin.X * Scale;
                Screen.Y = (FLOAT)ClientOrigin.y + Origin.Y * Scale;
                Screen.Width = Origin.Width * Scale;
                Screen.Height = Origin.Height * Scale;
            }

            rt::ComPtr<NavigationFocusArgs> Created = rt::Make<NavigationFocusArgs>();
            if (!Created)
                return E_OUTOFMEMORY;
            Created->Initialize(Reason, Screen, Anchor, ViewId);
            *Args = static_cast<ICwNavigationFocusEventArgs *>(Created.Detach());
            return S_OK;
        }

        STDMETHODIMP
        NavigateFocus(
            ICwNavigationFocusEventArgs *Args) override
        {
            rt::ComPtr<ICwTextInputProducerSiteInternal> Internal;

            if (!m_ProducerSite)
                return E_UNEXPECTED;
            HRESULT Status = m_ProducerSite.As(Internal);
            if (FAILED(Status))
                return Status;
            return Internal->NavigateFocus(Args);
        }

        STDMETHODIMP
        add_FocusDeparting(
            ICwFocusDepartingHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_FocusDeparting.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_FocusDeparting(
            EventRegistrationToken Token) override
        {
            return m_FocusDeparting.Remove(Token);
        }

        STDMETHODIMP
        PrivateCreateNavigationFocusEventArgs(
            ICwNavigationFocusEventArgs **Args) override
        {
            rt::ComPtr<ICwComponentSitePrivate> Private;
            UINT64 Anchor = 0;

            *Args = nullptr;
            rt::ComPtr<NavigationFocusArgs> Created = rt::Make<NavigationFocusArgs>();
            if (!Created)
                return E_OUTOFMEMORY;
            if (FAILED(ResolveSitePrivate(&Private)))
                return E_UNEXPECTED;
            HRESULT Status = Private->get_HostWindow(&Anchor);
            if (FAILED(Status))
                return Status;
            Created->put_OriginAnchor(Anchor);
            *Args = static_cast<ICwNavigationFocusEventArgs *>(Created.Detach());
            return S_OK;
        }

        /* A sequence already waiting gets fresh args, so each operation completes on its own sequence */
        STDMETHODIMP
        NavigateFocusAsync(
            ICwNavigationFocusEventArgs *Args,
            wf::IAsyncOperation<bool> **Operation) override
        {
            GUID Sequence = {};

            *Operation = nullptr;
            if (!Args)
                return E_INVALIDARG;
            rt::ComPtr<BoolOperation> Created = rt::Make<BoolOperation>();
            if (!Created)
                return E_OUTOFMEMORY;

            HRESULT Status = Args->get_SequenceNumber(&Sequence);
            if (FAILED(Status))
                return Status;

            if (FindPending(Sequence) != m_Pending.end())
            {
                rt::ComPtr<ICwNavigationFocusEventArgs> Fresh;
                INT32 Reason = 0;
                wf::Rect Origin = {};

                Args->get_Reason(&Reason);
                Args->get_Origin(&Origin);
                Status = CreateNavigationFocusEventArgs(Reason, Origin, Fresh.Put());
                if (SUCCEEDED(Status))
                    Status = Fresh->get_SequenceNumber(&Sequence);
                if (SUCCEEDED(Status))
                    Status = NavigateFocus(Fresh.Get());
            }
            else
            {
                Status = NavigateFocus(Args);
            }
            if (FAILED(Status))
                Created->Fail(Status);

            try
            {
                m_Pending.push_back({ Sequence, Created });
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            *Operation = static_cast<wf::IAsyncOperation<bool> *>(Created.Detach());
            return S_OK;
        }

        STDMETHODIMP
        NavigateFocusComplete(
            GUID Sequence,
            boolean Activated) override
        {
            auto Where = FindPending(Sequence);
            if (Where != m_Pending.end())
            {
                rt::ComPtr<BoolOperation> Done = Where->Operation;
                m_Pending.erase(Where);
                Done->Complete(Activated);
            }
            return S_OK;
        }

        /* ITextInputConsumerSite */
        STDMETHODIMP
        InvokeComponentWindowActivatedEventHandlers(
            boolean Activated) override
        {
            if (m_Activated.Empty())
                return S_OK;
            rt::ComPtr<ComponentActivatedArgs> Args = rt::Make<ComponentActivatedArgs>(Activated);
            if (!Args)
                return E_OUTOFMEMORY;
            m_Activated.Invoke(static_cast<ICwCoreWindowSite *>(this), static_cast<ICwComponentWindowActivatedEventArgs *>(Args.Get()));
            return S_OK;
        }

        /* Focus leaving the component; a handler asking for activation activates the thread's CoreWindow */
        STDMETHODIMP
        InvokeNavigationFocusEventHandlers(
            ICwNavigationFocusEventArgs *Args) override
        {
            boolean RequestActivation = FALSE;
            bool Activated = false;
            GUID Sequence = {};

            if (!Args || m_FocusDeparting.Empty())
                return S_OK;
            m_FocusDeparting.Invoke(static_cast<ICwCoreWindowSite *>(this), Args);

            HRESULT Status = Args->get_RequestActivation(&RequestActivation);
            if (SUCCEEDED(Status))
                Status = Args->get_SequenceNumber(&Sequence);
            if (FAILED(Status))
                return Status;

            if (RequestActivation)
            {
                rt::ComPtr<wuc::ICoreWindow> ThreadWindow;
                rt::ComPtr<ICwCoreWindowActivation> Activation;
                CwGetWindowForThread(ThreadWindow.Put());
                if (!ThreadWindow)
                    return E_UNEXPECTED;
                Status = ThreadWindow.As(Activation);
                if (FAILED(Status))
                    return Status;
                Activated = SUCCEEDED(Activation->Activate());
            }

            if (m_ProducerSite)
            {
                rt::ComPtr<ICwTextInputProducerSiteInternal> Internal;
                Status = m_ProducerSite.As(Internal);
                if (FAILED(Status))
                    return Status;
                return Internal->NavigationFocusComplete(Sequence, Activated);
            }
            return S_OK;
        }

        STDMETHODIMP
        ConsumerSiteSlot8() override
        {
            return E_NOTIMPL;
        }

        /* ICoreWindowSite_CompositionIslands; asked of the broker once, a failure reads as mode 0 */
        STDMETHODIMP
        get_ComponentIslandTransformsMode(
            INT32 *Value) override
        {
            if (!m_ModeKnown)
            {
                rt::ComPtr<ICwCuiBrokerTransforms> Transforms;
                UINT32 ViewId = 0;
                INT32 Mode = 0;

                if (SUCCEEDED(ViewInstanceId(&ViewId)) && m_Broker && SUCCEEDED(m_Broker.As(Transforms)) &&
                    SUCCEEDED(Transforms->GetIslandTransformsMode(ViewId, &Mode)))
                {
                    m_Mode = Mode;
                }
                m_ModeKnown = true;
            }
            *Value = m_Mode;
            return S_OK;
        }

        /* ICoreWindowSite_ComponentDisplayInformation */
        STDMETHODIMP
        get_DisableComponentDisplayInformation(
            boolean *Value) override
        {
            *Value = m_DisplayDisabled;
            return S_OK;
        }

        STDMETHODIMP
        put_DisableComponentDisplayInformation(
            boolean Value) override
        {
            m_DisplayDisabled = Value != FALSE;
            return S_OK;
        }

        /* ICoreWindowSiteRights */
        STDMETHODIMP
        ConfigureComponentRightsForHost(
            UINT32 Flags,
            UINT32 Mask) override
        {
            if (Flags & SiteRightsReserved)
                return E_INVALIDARG;
            if ((Flags & SiteRightsText) && m_ProducerSite)
            {
                rt::ComPtr<ICwTextInputProducerSiteInternal> Internal;
                if (SUCCEEDED(m_ProducerSite.As(Internal)))
                    Internal->ConfigureRights(Flags, Mask);
            }
            return S_OK;
        }

    private:
        struct PendingFocus
        {
            GUID Sequence;
            rt::ComPtr<BoolOperation> Operation;
        };

        struct DisplayTask
        {
            rt::ComPtr<CoreWindowSite> Site;
            cwabi::CW_COMPONENT_DISPLAY Display;
            wf::Rect Bounds;
        };

        static VOID CALLBACK
        RunDisplayTask(
            _Inout_ PTP_CALLBACK_INSTANCE Instance,
            _In_ PVOID Context)
        {
            std::unique_ptr<DisplayTask> Task(static_cast<DisplayTask *>(Context));
            rt::ComPtr<cwabi::IComponentDisplayUpdate> Update;

            UNREFERENCED_PARAMETER(Instance);

            AcquireSRWLockShared(&Task->Site->m_Lock);
            rt::ComPtr<IWeakReference> Weak = Task->Site->m_DisplayInformation;
            ReleaseSRWLockShared(&Task->Site->m_Lock);
            if (Weak && SUCCEEDED(Weak->Resolve(__uuidof(cwabi::IComponentDisplayUpdate), reinterpret_cast<IInspectable **>(Update.Put()))) &&
                Update)
            {
                Update->SetComponentDisplayInformation(Task->Display);
            }
            Task->Site->put_Bounds(Task->Bounds);
        }

        static VOID CALLBACK
        OnViewEvent(
            _Inout_ PTP_CALLBACK_INSTANCE Instance,
            _Inout_opt_ PVOID Context,
            _Inout_ PTP_WAIT Wait,
            _In_ TP_WAIT_RESULT Result)
        {
            auto Waiting = static_cast<ViewWaitContext *>(Context);
            rt::ComPtr<ICwCoreWindowSitePrivate> Site;

            UNREFERENCED_PARAMETER(Instance);
            UNREFERENCED_PARAMETER(Wait);
            UNREFERENCED_PARAMETER(Result);

            if (!Waiting || !Waiting->Site)
                return;
            if (SUCCEEDED(Waiting->Site->Resolve(__uuidof(ICwCoreWindowSitePrivate), reinterpret_cast<IInspectable **>(Site.Put()))) && Site)
                Site->DispatchViewEventCall(Waiting->Event);
        }

        void
        RearmWait(
            _In_ UINT Index)
        {
            AcquireSRWLockShared(&m_Lock);
            if (m_Waits[Index] && m_Events[Index])
                SetThreadpoolWait(m_Waits[Index], m_Events[Index], nullptr);
            ReleaseSRWLockShared(&m_Lock);
        }

        std::vector<PendingFocus>::iterator
        FindPending(
            _In_ const GUID &Sequence)
        {
            return std::find_if(m_Pending.begin(), m_Pending.end(),
                                [&Sequence](const PendingFocus &Item) { return IsEqualGUID(Item.Sequence, Sequence) != FALSE; });
        }

        rt::ComPtr<IInspectable>
        ResolveSite()
        {
            rt::ComPtr<IInspectable> Site;
            if (m_HostSite)
                m_HostSite->Resolve(__uuidof(ICwComponentSite), Site.Put());
            return Site;
        }

        HRESULT
        ResolveSitePrivate(
            _Out_ rt::ComPtr<ICwComponentSitePrivate> *Private)
        {
            rt::ComPtr<IInspectable> Site = ResolveSite();
            if (!Site)
                return E_UNEXPECTED;
            return Site.As(*Private);
        }

        /* The view of the hosted window; a host site that is gone means no view yet */
        HRESULT
        ViewInstanceId(
            _Out_ UINT32 *ViewId)
        {
            rt::ComPtr<ICwComponentSitePrivate> Private;

            *ViewId = 0;
            rt::ComPtr<IInspectable> Site = ResolveSite();
            if (!Site)
                return S_OK;
            HRESULT Status = Site.As(Private);
            if (FAILED(Status))
                return Status;
            return Private->get_ViewInstanceId(ViewId);
        }

        /*
         * win32k names the view of the input sink it signals InputAttempted for, and the window's
         * sinks carry the window's view, so that view comes first. Called with m_Lock held.
         */
        HRESULT
        AttemptViewId(
            _Out_ UINT32 *ViewId)
        {
            rt::ComPtr<ICoreWindowComponentInterop> Component;

            *ViewId = 0;
            if (m_Window && SUCCEEDED(m_Window.As(Component)) && SUCCEEDED(Component->GetViewInstanceId(ViewId)) && *ViewId)
                return S_OK;
            return ViewInstanceId(ViewId);
        }

        /* Client coordinates of the host window to screen pixels */
        HRESULT
        HostClientToScreen(
            _Inout_ wf::Rect *Rect)
        {
            rt::ComPtr<ICwComponentSitePrivate> Private;
            UINT64 Anchor = 0;
            RECT Window;

            rt::ComPtr<IInspectable> Site = ResolveSite();
            if (!Site)
                return S_OK;
            HRESULT Status = Site.As(Private);
            if (FAILED(Status))
                return Status;
            Status = Private->get_HostWindow(&Anchor);
            if (FAILED(Status))
                return Status;
            if (!Anchor)
                return HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE);
            if (!GetWindowRect((HWND)(ULONG_PTR)Anchor, &Window))
                return HRESULT_FROM_WIN32(GetLastError());
            Rect->X += (FLOAT)Window.left;
            Rect->Y += (FLOAT)Window.top;
            return S_OK;
        }

        HRESULT
        RequestBack()
        {
            UINT32 ViewId;

            HRESULT Status = ViewInstanceId(&ViewId);
            if (FAILED(Status) || !m_Broker)
                return Status;

            rt::ComPtr<IWeakReference> Self = m_Self;
            auto Handler = rt::MakeDelegate<ICwBoolEventHandler>([Self](IInspectable *Sender, boolean Value) -> HRESULT {
                rt::ComPtr<ICwCoreWindowSite> Site;
                UNREFERENCED_PARAMETER(Sender);
                if (SUCCEEDED(Self->Resolve(__uuidof(ICwCoreWindowSite), reinterpret_cast<IInspectable **>(Site.Put()))) && Site)
                    static_cast<CoreWindowSite *>(Site.Get())->m_BackNavigated.Invoke(nullptr, Value);
                return S_OK;
            });
            if (!Handler)
                return E_OUTOFMEMORY;
            return m_Broker->RequestBack(ViewId, Handler.Get());
        }

        /* Follows the window's moves and its dispatcher; the private window interfaces are optional here */
        HRESULT
        FollowWindow(
            _In_ wuc::ICoreWindow *Window)
        {
            rt::ComPtr<ICwInternalCoreWindow2> Window2;
            rt::ComPtr<ICwInternalCoreWindow4> Window4;
            rt::ComPtr<ICwInternalCoreWindow5> Window5;
            rt::ComPtr<wuc::ICoreDispatcher> Dispatcher;
            rt::ComPtr<IWeakReferenceSource> Source;
            rt::ComPtr<IWeakReference> Weak;
            rt::ComPtr<IWeakReference> Self = m_Self;
            HRESULT Status = S_OK;

            if (SUCCEEDED(Window->QueryInterface(__uuidof(ICwInternalCoreWindow2), Window2.PutVoid())))
            {
                auto Moved = MakeSiteDelegate<WindowObjectHandler>([Self](wuc::ICoreWindow *, IInspectable *) -> HRESULT {
                    return CoreWindowSite::OnWindowMove(Self.Get(), 0);
                });
                Status = Moved ? Window2->add_WindowMoved(Moved.Get(), &m_MovedToken) : E_OUTOFMEMORY;
                if (FAILED(Status))
                    return Status;
            }
            if (SUCCEEDED(Window->QueryInterface(__uuidof(ICwInternalCoreWindow4), Window4.PutVoid())))
            {
                auto Started = MakeSiteDelegate<WindowObjectHandler>([Self](wuc::ICoreWindow *, IInspectable *) -> HRESULT {
                    return CoreWindowSite::OnWindowMove(Self.Get(), 1);
                });
                auto Completed = MakeSiteDelegate<WindowObjectHandler>([Self](wuc::ICoreWindow *, IInspectable *) -> HRESULT {
                    return CoreWindowSite::OnWindowMove(Self.Get(), 2);
                });
                if (!Started || !Completed)
                    return E_OUTOFMEMORY;
                Status = Window4->add_HostMoveSizeStarted(Started.Get(), &m_MoveStartedToken);
                if (SUCCEEDED(Status))
                    Status = Window4->add_HostMoveSizeCompleted(Completed.Get(), &m_MoveCompletedToken);
                if (FAILED(Status))
                    return Status;
            }
            if (SUCCEEDED(Window->QueryInterface(__uuidof(ICwInternalCoreWindow5), Window5.PutVoid())))
            {
                Status = Window5->put_IsHostedInSite(TRUE);
                if (FAILED(Status))
                    return Status;
            }

            Status = Window->get_Dispatcher(Dispatcher.Put());
            if (SUCCEEDED(Status))
                Status = Dispatcher.As(Source);
            if (SUCCEEDED(Status))
                Status = Source->GetWeakReference(Weak.Put());
            if (FAILED(Status))
                return Status;

            AcquireSRWLockExclusive(&m_Lock);
            m_Dispatcher = Weak;
            m_Window = Window;
            ReleaseSRWLockExclusive(&m_Lock);
            return S_OK;
        }

        /* Kind 0 is a move, 1 a move or size starting and 2 it ending; bounds are sent again once it ends */
        static HRESULT
        OnWindowMove(
            _In_ IWeakReference *Self,
            _In_ INT32 Kind)
        {
            rt::ComPtr<ICwCoreWindowSite> Resolved;

            if (FAILED(Self->Resolve(__uuidof(ICwCoreWindowSite), reinterpret_cast<IInspectable **>(Resolved.Put()))) || !Resolved)
                return S_OK;
            auto Site = static_cast<CoreWindowSite *>(Resolved.Get());
            if (Kind == 1)
            {
                Site->m_MoveSizing = true;
                return S_OK;
            }
            if (Kind == 2)
                Site->m_MoveSizing = false;
            else if (Site->m_MoveSizing)
                return S_OK;
            return Site->ResendBounds();
        }

        HRESULT
        ResendBounds()
        {
            rt::ComPtr<wuc::ICoreDispatcher> Dispatcher;
            rt::ComPtr<wf::IAsyncAction> Action;

            if (!m_Connected || !m_BoundsSet)
                return S_OK;
            HRESULT Status = CwGetThreadDispatcher(Dispatcher.Put());
            if (FAILED(Status))
                return Status;

            rt::ComPtr<IWeakReference> Self = m_Self;
            auto Handler = rt::MakeDelegate<wuc::IDispatchedHandler>([Self]() -> HRESULT {
                rt::ComPtr<ICwCoreWindowSite> Site;
                wf::Rect Bounds;
                if (FAILED(Self->Resolve(__uuidof(ICwCoreWindowSite), reinterpret_cast<IInspectable **>(Site.Put()))) || !Site)
                    return S_OK;
                Site->get_Bounds(&Bounds);
                return Site->put_Bounds(Bounds);
            });
            if (!Handler)
                return E_OUTOFMEMORY;
            return Dispatcher->RunAsync(wuc::CoreDispatcherPriority_Normal, Handler.Get(), Action.Put());
        }

        /* Undoes Connect as far as it got */
        void
        DisconnectInternal(
            _In_ UINT32 ViewId)
        {
            rt::ComPtr<wuc::ICoreWindow> Window;

            UNREFERENCED_PARAMETER(ViewId);

            m_Connected = false;
            m_BoundsSet = false;
            AcquireSRWLockExclusive(&m_Lock);
            m_DisplayInformation.Reset();
            Window = m_Window;
            m_Window.Reset();
            ReleaseSRWLockExclusive(&m_Lock);

            if (m_ProducerSite)
                m_ProducerSite->Disconnect();

            if (Window)
            {
                rt::ComPtr<ICwInternalCoreWindow2> Window2;
                rt::ComPtr<ICwInternalCoreWindow4> Window4;
                rt::ComPtr<ICwInternalCoreWindow5> Window5;

                if (SUCCEEDED(Window->QueryInterface(__uuidof(ICwInternalCoreWindow2), Window2.PutVoid())))
                    Window2->remove_WindowMoved(m_MovedToken);
                if (SUCCEEDED(Window->QueryInterface(__uuidof(ICwInternalCoreWindow4), Window4.PutVoid())))
                {
                    Window4->remove_HostMoveSizeStarted(m_MoveStartedToken);
                    Window4->remove_HostMoveSizeCompleted(m_MoveCompletedToken);
                }
                if (SUCCEEDED(Window->QueryInterface(__uuidof(ICwInternalCoreWindow5), Window5.PutVoid())))
                    Window5->put_IsHostedInSite(FALSE);
            }
            m_MovedToken = {};
            m_MoveStartedToken = {};
            m_MoveCompletedToken = {};

            AcquireSRWLockExclusive(&m_Lock);
            if (m_Waits[CwViewReady])
                SetThreadpoolWait(m_Waits[CwViewReady], nullptr, nullptr);
            if (m_Waits[CwViewModalDialog])
                SetThreadpoolWait(m_Waits[CwViewModalDialog], nullptr, nullptr);
            ReleaseSRWLockExclusive(&m_Lock);
        }

        /* inputhost's CreateInputSystemClientConnection, on the thread's CoreUI session */
        HRESULT
        ConnectInputSystem()
        {
            HMODULE InputHost = LoadLibraryW(L"inputhost.dll");
            auto Connect = InputHost ? (PFN_CREATE_INPUT_SYSTEM_CONNECTION)GetProcAddress(InputHost, "CreateInputSystemClientConnection")
                                     : nullptr;
            if (!Connect)
                return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
            return Connect(m_CoreUI.Get(), m_InputSystem.PutVoid());
        }

        /* Raised with the site as sender and no arguments */
        void
        OnInputAttempted()
        {
            rt::ComPtr<IInspectable> Keep(Identity());
            m_InputAttempted.Invoke(Keep.Get(), static_cast<IInspectable *>(nullptr));
        }

        /* Hands inputhost's InputAttempted calls to the site that owns it */
        struct AttemptSink final : ICwInputAttemptedCallback
        {
            explicit AttemptSink(
                _In_ CoreWindowSite *Site) noexcept : Owner(Site)
            {
            }

            void STDMETHODCALLTYPE
            OnInputAttempted() override
            {
                Owner->OnInputAttempted();
            }

            CoreWindowSite *const Owner;
        };

        SRWLOCK m_Lock = SRWLOCK_INIT;
        SRWLOCK m_ConnectLock = SRWLOCK_INIT;
        DWORD m_CreatorThread = 0;
        bool m_Connected = false;
        bool m_BoundsSet = false;
        bool m_NoCoreWindow = false;
        bool m_MoveSizing = false;
        bool m_ModeKnown = false;
        bool m_DisplayDisabled = false;
        boolean m_VisualConnected = FALSE;
        INT32 m_Mode = 0;
        wf::Rect m_Bounds = {};
        rt::ComPtr<IWeakReference> m_Self;
        rt::ComPtr<IWeakReference> m_HostSite;
        rt::ComPtr<IWeakReference> m_Dispatcher;
        rt::ComPtr<IWeakReference> m_DisplayInformation;
        rt::ComPtr<wuc::ICoreWindow> m_Window;
        rt::ComPtr<IUnknown> m_CoreUI;
        rt::ComPtr<IUnknown> m_BackHandler;
        rt::ComPtr<ICwCuiBroker> m_Broker;
        rt::ComPtr<ICwTextInputProducerSite> m_ProducerSite;
        EventRegistrationToken m_MovedToken = {};
        EventRegistrationToken m_MoveStartedToken = {};
        EventRegistrationToken m_MoveCompletedToken = {};
        HANDLE m_Events[CwViewEventCount] = {};
        PTP_WAIT m_Waits[CwViewEventCount] = {};
        ViewWaitContext m_WaitContexts[CwViewEventCount];
        std::vector<PendingFocus> m_Pending;
        rt::EventSource<ICwActivatedHandler> m_Activated{ rt::EventWrap::Direct };
        rt::EventSource<ObjectHandler> m_WindowReady{ rt::EventWrap::Direct };
        rt::EventSource<ObjectHandler> m_WindowClosed{ rt::EventWrap::Direct };
        rt::EventSource<ObjectHandler> m_ModalDialog{ rt::EventWrap::Direct };
        rt::EventSource<ObjectHandler> m_InputAttempted{ rt::EventWrap::Direct };
        rt::EventSource<ICwBoolEventHandler> m_BackNavigated{ rt::EventWrap::Direct };
        rt::EventSource<ICwFocusDepartingHandler> m_FocusDeparting{ rt::EventWrap::Direct };
        rt::ComPtr<ICwInputSystemConnection> m_InputSystem;
        AttemptSink m_AttemptSink{ this };
        /* Last, so it stops calling m_AttemptSink before the rest of the site goes */
        rt::ComPtr<IUnknown> m_AttemptClient;
    };
}

/* The site of a CoreWindow hosted in a component; the shell's service host broker is required */
HRESULT
CwCreateCoreWindowSite(
    _In_ IInspectable *Host,
    _In_ REFIID Iid,
    _Outptr_ void **Site) noexcept
{
    *Site = nullptr;
    if (!Host)
        return E_INVALIDARG;

    rt::ComPtr<CoreWindowSite> Created = rt::Make<CoreWindowSite>();
    if (!Created)
        return E_OUTOFMEMORY;
    HRESULT Status = Created->RuntimeClassInitialize();
    if (SUCCEEDED(Status))
        Status = Created->SiteInitialize(Host, Iid, Site);
    if (FAILED(Status) && *Site)
    {
        static_cast<IUnknown *>(*Site)->Release();
        *Site = nullptr;
    }
    return Status;
}

HRESULT
CwCreateNavigationFocusArgs(
    _In_ BOOLEAN Fill,
    _In_ INT32 Reason,
    _In_ const wf::Rect &Origin,
    _In_ UINT64 Anchor,
    _In_ UINT32 ViewId,
    _Outptr_ ICwNavigationFocusEventArgs **Args) noexcept
{
    *Args = nullptr;
    rt::ComPtr<NavigationFocusArgs> Created = rt::Make<NavigationFocusArgs>();
    if (!Created)
        return E_OUTOFMEMORY;
    if (Fill)
        Created->Initialize(Reason, Origin, Anchor, ViewId);
    else
        Created->put_OriginAnchor(Anchor);
    *Args = static_cast<ICwNavigationFocusEventArgs *>(Created.Detach());
    return S_OK;
}
