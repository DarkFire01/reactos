/*
 * PROJECT:     ReactOS Text Input Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Text input producer that turns window key messages into consumer key events
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "textinput.hpp"

#include <commctrl.h>
#include <strsafe.h>
#include <string>

namespace
{
    namespace wsys = ABI::Windows::System;

    constexpr UINT_PTR CtiProducerSubclassId = 0x54495052;

    /* What the key source reports for one key or character message */
    struct CTI_KEY_INFO
    {
        USHORT Modifiers;
        USHORT Flags;
        USHORT Reserved1[2];
        USHORT VirtualKey;
        WCHAR Character;
        ULONG Reserved2;
        ULONG64 DeviceId;
        USHORT Reserved3;
        USHORT ScanCode;
        BOOLEAN Extended;
        BOOLEAN Reserved4;
        BOOLEAN WasDown;
        BOOLEAN Reserved5;
        ULONG Time;
        ULONG Reserved6[3];
    };
    static_assert(sizeof(CTI_KEY_INFO) == 48, "key info layout");

    constexpr USHORT CtiModControl = 0x0008;
    constexpr USHORT CtiModMenu = 0x0040;
    constexpr USHORT CtiModAnyMenu = 0x01C0;

    constexpr USHORT CtiKeyPressed = 0x0001;
    constexpr USHORT CtiKeyDownMask = 0x0003;
    constexpr USHORT CtiKeyReleased = 0x0004;
    constexpr USHORT CtiKeyNoAccelerator = 0x0100;

    /* What the producer is in the middle of raising, as get_CurrentKeyEventType reports it */
    enum CTI_KEY_EVENT_TYPE : INT32
    {
        CtiEventNone = 0,
        CtiEventAccelerator = 1,
        CtiEventListenerKeyDown = 2,
        CtiEventListenerKeyUp = 3,
        CtiEventKeyDown = 4,
        CtiEventKeyUp = 5,
        CtiEventSystemKeyDown = 6,
        CtiEventSystemKeyUp = 7,
        CtiEventCharacter = 8
    };

    /* Private interfaces of the text input stack */
    struct __declspec(uuid("13c4e5d5-39cd-4cc2-9a34-3b7ff2a01dc6")) __declspec(novtable) ICtiTimestamp : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetTimestampInMs(UINT32 *Value) = 0;
    };

    struct __declspec(uuid("6e7dd78c-1107-4193-8168-4be44e97778c")) __declspec(novtable) ICtiAcceleratorMessage : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE get_WindowHandle(HWND *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Message(MSG *Value) = 0;
    };

    struct __declspec(uuid("a9d00ab3-2fef-41a0-b0ad-4b2129ea2663")) __declspec(novtable) ICtiTextInputConsumer : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_TextInputProducer(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_TextInputProducer(IInspectable *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE InvokeAcceleratorKeyEventHandlers(wuc::IAcceleratorKeyEventArgs *Args) = 0;
        virtual HRESULT STDMETHODCALLTYPE InvokeKeyDownEventHandlers(wuc::IKeyEventArgs *Args) = 0;
        virtual HRESULT STDMETHODCALLTYPE InvokeKeyUpEventHandlers(wuc::IKeyEventArgs *Args) = 0;
        virtual HRESULT STDMETHODCALLTYPE InvokeCharacterReceivedEventHandlers(wuc::ICharacterReceivedEventArgs *Args) = 0;
        virtual HRESULT STDMETHODCALLTYPE InvokeSystemKeyDownEventHandlers(wuc::IKeyEventArgs *Args) = 0;
        virtual HRESULT STDMETHODCALLTYPE InvokeSystemKeyUpEventHandlers(wuc::IKeyEventArgs *Args) = 0;
        virtual HRESULT STDMETHODCALLTYPE Reserved14() = 0;
        virtual HRESULT STDMETHODCALLTYPE OnTextInputProducerFocusChanged(boolean Focused) = 0;
        virtual HRESULT STDMETHODCALLTYPE Reserved16() = 0;
    };

    struct __declspec(uuid("b8a2acd7-a0f0-40ee-8ee7-c82f59cc5cd4")) __declspec(novtable) ICtiInputSinkWindow : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetWindow(HWND *Window) = 0;
    };

    /* Consumers that are neither a CoreWindow nor an input sink describe their window with this */
    struct __declspec(uuid("e98796ae-fc49-4514-9b43-8378e68f0fa5")) __declspec(novtable) ICtiConsumerWindow : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE GetWindow(HWND *Window) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetViewId(UINT32 *ViewId) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetComponentFlag(UINT32 *Flag) = 0;
    };

    struct __declspec(novtable) ICtiKeyEventListener : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE OnKeyDown(wuc::IKeyEventArgs *Args) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnKeyUp(wuc::IKeyEventArgs *Args) = 0;
    };

    struct __declspec(uuid("954460a2-2cf6-4a32-a6c2-26a34c888804")) __declspec(novtable) ICtiTextInputProducer : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_IsInputEnabled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IsInputEnabled(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HasFocus(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_HasFocus(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_MessageHandled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CurrentKeyEventType(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetAsyncKeyState(wsys::VirtualKey Key, wuc::CoreVirtualKeyStates *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetKeyState(wsys::VirtualKey Key, wuc::CoreVirtualKeyStates *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetCurrentKeyEventDeviceId(HSTRING *Value) = 0;
    };

    /* The phone keyboard buffer; every slot fails on this platform */
    struct __declspec(uuid("400ae3c0-bf20-44ce-a42f-09b744d9fe88")) __declspec(novtable) ICtiTextInputProducerPhone : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_KeyboardInputBuffer(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_KeyboardInputBuffer2(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_KeyboardInputBuffer3(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_KeyboardInputBuffer4(IInspectable **Value) = 0;
    };

    struct __declspec(uuid("b7f2a9ea-03ea-4a7e-96aa-a5beb6595ce8")) __declspec(novtable) ICtiTextInputHostOwner : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE get_HostKeyboardInputBuffer(IInspectable **Value) = 0;
    };

    /* Calls the text input host makes into its owner; the structures other than key info are opaque here */
    struct __declspec(uuid("27abcb33-113e-4f76-8a88-7c3b26f084dc")) __declspec(novtable) ICtiTextInputHostOwnerInternal : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE OnCharacterEvent(CTI_KEY_INFO Info) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnKeyEvent(CTI_KEY_INFO Info, const void *Text, USHORT DeadCharacter, const void *KeyName) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnAcceleratorKeyEvent(INT32 Stage, CTI_KEY_INFO Info, const void *Text, USHORT DeadCharacter,
                                                                const void *KeyName, boolean *Handled, boolean *RequestActivation) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnFocusNavigating(const void *Info) = 0;
        virtual HRESULT STDMETHODCALLTYPE EnableWindow(boolean Enable) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnInputDelegated(UINT32 ProcessId, UINT32 ViewId, boolean Delegated, UINT64 *Endpoint) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnActivationStateChange(INT32 State, UINT32 ViewId) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnFocusChanged(boolean Focused) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnDepartFocusComplete(const void *Info) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnNonCUIConfigurationChange(const void *Configuration) = 0;
    };

    struct __declspec(uuid("4514e4be-c609-4eeb-96eb-3351ce29e4ef")) __declspec(novtable) ICtiTextInputProducerInternal : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE GetEndpoint(UINT64 *Endpoint) = 0;
        virtual HRESULT STDMETHODCALLTYPE RequestSoftwareKeyboardVisibilityChange(boolean Show, boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE RegisterKeyEventListener(ICtiKeyEventListener *Listener) = 0;
        virtual HRESULT STDMETHODCALLTYPE UnregisterKeyEventListener() = 0;
        virtual HRESULT STDMETHODCALLTYPE GetTextServicesManager(wutc::ICoreTextServicesManager **Manager) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetKeyProcessingFlags(USHORT Flags) = 0;
        virtual HRESULT STDMETHODCALLTYPE DepartFocus(IInspectable *Args) = 0;
        virtual HRESULT STDMETHODCALLTYPE StartNavigateFocus(UINT32 Reason) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetKeyDownHandled() = 0;
        virtual HRESULT STDMETHODCALLTYPE CurrentKeyToUnicode(WCHAR *Character) = 0;
        virtual HRESULT STDMETHODCALLTYPE OnWindowEnabled(boolean Enabled) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetTextForCurrentKey(WCHAR *Buffer, INT32 Capacity) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetKeyNameTextForCurrentKey(WCHAR *Buffer, INT32 Capacity) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetDeadCharacterForCurrentKey(WCHAR *Character) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetProcessIDDelegation(UINT32 ProcessId, INT32 Scenario, boolean Enable) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetViewIDDelegation(UINT32 ViewId, INT32 Scenario, boolean Enable) = 0;
        virtual HRESULT STDMETHODCALLTYPE ConfigureHostRightsForComponent(INT32 Granted, INT32 Revoked) = 0;
        virtual HRESULT STDMETHODCALLTYPE NavigateFocusComplete(GUID Correlation, boolean Moved) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetTextVirtualizationParameters(UINT64 Parameters, GUID Identity) = 0;
        virtual HRESULT STDMETHODCALLTYPE ChangeViewInstanceId(UINT32 ViewId) = 0;
    };

    struct __declspec(uuid("b3cdb3ed-b6bc-4e5c-a33f-94e9778ffda5")) __declspec(novtable) ICtiTextInputStateAdapterOwner : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE OnInterestedPropertyChanged(USHORT Property, const void *Data, UINT32 Size) = 0;
    };

    struct __declspec(uuid("5e59ac10-7e1f-43b2-93b9-f3fb1597dea3")) __declspec(novtable) ICtiRoutedAcceleratorKeys : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE add_RoutedAcceleratorKeyActivated(IUnknown *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_RoutedAcceleratorKeyActivated(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("f8df0e4a-4dd3-4f3c-ab23-4f7328fa8423")) __declspec(novtable) ICtiTextInputProducerTestable : IUnknown
    {
        virtual void STDMETHODCALLTYPE EnableTestMode() = 0;
    };

    /* Left and right shift, control and menu report as the generic key */
    wsys::VirtualKey
    CtiGenericKey(
        _In_ USHORT Key)
    {
        if (Key == VK_LSHIFT || Key == VK_RSHIFT)
            return wsys::VirtualKey_Shift;
        if (Key == VK_LMENU || Key == VK_RMENU)
            return wsys::VirtualKey_Menu;
        if (Key == VK_LCONTROL || Key == VK_RCONTROL)
            return wsys::VirtualKey_Control;
        return static_cast<wsys::VirtualKey>(Key);
    }

    BOOLEAN
    CtiIsMenuKey(
        _In_ USHORT Key)
    {
        return Key == VK_LMENU || Key == VK_RMENU;
    }

    /* F10 and keys pressed with Alt but without Control go to the system handlers */
    BOOLEAN
    CtiIsSystemKey(
        _In_ const CTI_KEY_INFO &Info)
    {
        if (Info.VirtualKey == VK_F10)
            return TRUE;
        if (Info.Modifiers & CtiModControl)
            return FALSE;
        return (Info.Modifiers & CtiModAnyMenu) || CtiIsMenuKey(Info.VirtualKey);
    }

    /* Gamepad keys stay unhandled by default so navigation can see them */
    BOOLEAN
    CtiIsGamepadKey(
        _In_ wsys::VirtualKey Key)
    {
        constexpr UINT32 FirstGamepadKey = 0xC3;
        constexpr UINT32 LastGamepadKey = 0xDA;

        return static_cast<UINT32>(Key) >= FirstGamepadKey && static_cast<UINT32>(Key) <= LastGamepadKey;
    }

    HRESULT
    CtiFormatDeviceId(
        _In_ ULONG64 DeviceId,
        _Outptr_result_maybenull_ HSTRING *Value)
    {
        WCHAR Text[21];

        *Value = nullptr;
        if (!DeviceId)
            return S_OK;

        const HRESULT Status = StringCchPrintfW(Text, ARRAYSIZE(Text), L"GIP:%016I64X", DeviceId);
        if (FAILED(Status))
            return Status;
        return WindowsCreateString(Text, 20, Value);
    }

    /* The physical key status every args object reports for a key */
    wuc::CorePhysicalKeyStatus
    CtiKeyStatus(
        _In_ const CTI_KEY_INFO &Info,
        _In_ BOOLEAN WithKeyFlags)
    {
        wuc::CorePhysicalKeyStatus Status = {};

        Status.RepeatCount = 1;
        Status.ScanCode = Info.ScanCode;
        Status.WasKeyDown = Info.WasDown;
        Status.IsKeyReleased = (Info.Flags & CtiKeyReleased) != 0;
        if (WithKeyFlags)
        {
            Status.IsExtendedKey = Info.Extended;
            Status.IsMenuKeyDown = (Info.Modifiers & CtiModAnyMenu) != 0;
        }
        return Status;
    }

    /* KeyEventArgs; handled until a handler says otherwise */
    class CtiKeyEventArgs final : public rt::Object<CtiKeyEventArgs,
                                                    wuc::IKeyEventArgs,
                                                    wuc::IKeyEventArgs2,
                                                    wuc::ICoreWindowEventArgs,
                                                    rt::Cloaked<ICtiTimestamp>>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.Core.KeyEventArgs"; }

        explicit CtiKeyEventArgs(
            _In_ const CTI_KEY_INFO &Info) noexcept
            : m_Key(CtiGenericKey(Info.VirtualKey)), m_Status(CtiKeyStatus(Info, TRUE)), m_DeviceId(Info.DeviceId), m_Time(Info.Time)
        {
        }

        STDMETHODIMP
        get_VirtualKey(
            _Out_ wsys::VirtualKey *Value) override
        {
            *Value = m_Key;
            return S_OK;
        }

        STDMETHODIMP
        get_KeyStatus(
            _Out_ wuc::CorePhysicalKeyStatus *Value) override
        {
            *Value = m_Status;
            return S_OK;
        }

        STDMETHODIMP
        get_DeviceId(
            _Outptr_result_maybenull_ HSTRING *Value) override
        {
            if (!Value)
                return E_INVALIDARG;
            return CtiFormatDeviceId(m_DeviceId, Value);
        }

        STDMETHODIMP
        get_Handled(
            _Out_ boolean *Value) override
        {
            *Value = m_Handled;
            return S_OK;
        }

        STDMETHODIMP
        put_Handled(
            _In_ boolean Value) override
        {
            m_Handled = Value != FALSE;
            return S_OK;
        }

        STDMETHODIMP
        GetTimestampInMs(
            _Out_ UINT32 *Value) override
        {
            *Value = m_Time;
            return S_OK;
        }

    private:
        wsys::VirtualKey m_Key;
        wuc::CorePhysicalKeyStatus m_Status;
        ULONG64 m_DeviceId;
        UINT32 m_Time;
        boolean m_Handled = TRUE;
    };

    class CtiCharacterReceivedEventArgs final : public rt::Object<CtiCharacterReceivedEventArgs, wuc::ICharacterReceivedEventArgs, wuc::ICoreWindowEventArgs>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.Core.CharacterReceivedEventArgs"; }

        explicit CtiCharacterReceivedEventArgs(
            _In_ const CTI_KEY_INFO &Info) noexcept
            : m_Code(Info.Character), m_Status(CtiKeyStatus(Info, FALSE))
        {
        }

        STDMETHODIMP
        get_KeyCode(
            _Out_ UINT32 *Value) override
        {
            *Value = m_Code;
            return S_OK;
        }

        STDMETHODIMP
        get_KeyStatus(
            _Out_ wuc::CorePhysicalKeyStatus *Value) override
        {
            *Value = m_Status;
            return S_OK;
        }

        STDMETHODIMP
        get_Handled(
            _Out_ boolean *Value) override
        {
            *Value = m_Handled;
            return S_OK;
        }

        STDMETHODIMP
        put_Handled(
            _In_ boolean Value) override
        {
            m_Handled = Value != FALSE;
            return S_OK;
        }

    private:
        UINT32 m_Code;
        wuc::CorePhysicalKeyStatus m_Status;
        boolean m_Handled = TRUE;
    };

    /* AcceleratorKeyEventArgs; also hands out the window message it stands for */
    class CtiAcceleratorKeyEventArgs final : public rt::Object<CtiAcceleratorKeyEventArgs,
                                                               wuc::ICoreWindowEventArgs,
                                                               wuc::IAcceleratorKeyEventArgs,
                                                               wuc::IAcceleratorKeyEventArgs2,
                                                               rt::Cloaked<ICtiAcceleratorMessage>>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.Core.AcceleratorKeyEventArgs"; }

        CtiAcceleratorKeyEventArgs(
            _In_ const CTI_KEY_INFO &Info,
            _In_opt_ HWND Window,
            _In_ wuc::CoreAcceleratorKeyEventType Type) noexcept
            : m_Type(Type), m_Status(CtiKeyStatus(Info, TRUE)), m_DeviceId(Info.DeviceId)
        {
            switch (Type)
            {
                case wuc::CoreAcceleratorKeyEventType_KeyDown:
                case wuc::CoreAcceleratorKeyEventType_KeyUp:
                case wuc::CoreAcceleratorKeyEventType_SystemKeyDown:
                case wuc::CoreAcceleratorKeyEventType_SystemKeyUp:
                    m_Key = CtiGenericKey(Info.VirtualKey);
                    break;
                case wuc::CoreAcceleratorKeyEventType_Character:
                case wuc::CoreAcceleratorKeyEventType_SystemCharacter:
                    m_Key = static_cast<wsys::VirtualKey>(Info.Character);
                    break;
                default:
                    m_Key = wsys::VirtualKey_None;
                    break;
            }

            LPARAM KeyData = static_cast<USHORT>(m_Status.RepeatCount) | (static_cast<LPARAM>(m_Status.ScanCode & 0xFF) << 16);
            if (m_Status.IsExtendedKey)
                KeyData |= static_cast<LPARAM>(1) << 24;
            if (m_Status.IsMenuKeyDown)
                KeyData |= static_cast<LPARAM>(1) << 29;
            if (m_Status.WasKeyDown)
                KeyData |= static_cast<LPARAM>(1) << 30;
            if (m_Status.IsKeyReleased)
                KeyData |= static_cast<LPARAM>(1) << 31;

            m_Message = {};
            m_Message.hwnd = Window;
            m_Message.message = WM_KEYDOWN + static_cast<UINT>(Type);
            m_Message.wParam = static_cast<WPARAM>(m_Key);
            m_Message.lParam = KeyData;
        }

        STDMETHODIMP
        get_Handled(
            _Out_ boolean *Value) override
        {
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

        STDMETHODIMP
        get_EventType(
            _Out_ wuc::CoreAcceleratorKeyEventType *Value) override
        {
            *Value = m_Type;
            return S_OK;
        }

        STDMETHODIMP
        get_VirtualKey(
            _Out_ wsys::VirtualKey *Value) override
        {
            *Value = m_Key;
            return S_OK;
        }

        STDMETHODIMP
        get_KeyStatus(
            _Out_ wuc::CorePhysicalKeyStatus *Value) override
        {
            *Value = m_Status;
            return S_OK;
        }

        STDMETHODIMP
        get_DeviceId(
            _Outptr_result_maybenull_ HSTRING *Value) override
        {
            if (!Value)
                return E_INVALIDARG;
            return CtiFormatDeviceId(m_DeviceId, Value);
        }

        STDMETHODIMP
        get_WindowHandle(
            _Out_ HWND *Value) override
        {
            *Value = m_Message.hwnd;
            return S_OK;
        }

        STDMETHODIMP
        get_Message(
            _Out_ MSG *Value) override
        {
            *Value = m_Message;
            return S_OK;
        }

    private:
        wuc::CoreAcceleratorKeyEventType m_Type;
        wsys::VirtualKey m_Key;
        wuc::CorePhysicalKeyStatus m_Status;
        ULONG64 m_DeviceId;
        MSG m_Message;
        boolean m_Handled = FALSE;
    };

    class CtiTextInputProducer;

    /* Reference data of the window subclass; outlives the producer when it goes away on another thread */
    struct CTI_PRODUCER_HOOK
    {
        CtiTextInputProducer *Producer;
    };

    /* Every producer by the window it serves, so children and the input view can find one */
    std::mutex CtiProducerLock;
    std::map<HWND, CtiTextInputProducer *> *CtiProducers;

    LRESULT
    CALLBACK
    CtiProducerSubclassProc(
        _In_ HWND Window,
        _In_ UINT Message,
        _In_ WPARAM WParam,
        _In_ LPARAM LParam,
        _In_ UINT_PTR Id,
        _In_ DWORD_PTR Data);

    class CtiTextInputProducer final : public rt::Object<CtiTextInputProducer,
                                                         ICtiTextInputProducer,
                                                         ICtiTextInputProducerPhone,
                                                         ICtiTextInputHostOwner,
                                                         ICtiTextInputHostOwnerInternal,
                                                         ICtiTextInputProducerInternal,
                                                         ICtiTextInputStateAdapterOwner,
                                                         ICtiRoutedAcceleratorKeys,
                                                         ICtiTextInputProducerTestable>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.Core.TextInputProducer"; }

        static std::span<const IID>
        IidList()
        {
            static const IID List[] = {
                __uuidof(ICtiTextInputProducer),          __uuidof(IWeakReferenceSource),         __uuidof(ICtiTextInputProducerPhone),
                __uuidof(ICtiTextInputHostOwner),         __uuidof(ICtiTextInputHostOwnerInternal), __uuidof(ICtiTextInputProducerInternal),
                __uuidof(ICtiTextInputStateAdapterOwner), __uuidof(ICtiRoutedAcceleratorKeys),    __uuidof(ICtiTextInputProducerTestable),
            };
            return List;
        }

        ~CtiTextInputProducer()
        {
            BOOLEAN Remove = FALSE;

            {
                std::scoped_lock Lock(CtiProducerLock);
                if (CtiProducers && m_Window)
                {
                    auto Where = CtiProducers->find(m_Window);
                    if (Where != CtiProducers->end() && Where->second == this)
                        CtiProducers->erase(Where);
                }
                if (m_Hook)
                    m_Hook->Producer = nullptr;
            }

            /* The subclass can only be taken off from the window's thread; elsewhere it goes on its next message */
            if (m_Hook && GetWindowThreadProcessId(m_Window, nullptr) == GetCurrentThreadId())
                Remove = RemoveWindowSubclass(m_Window, CtiProducerSubclassProc, CtiProducerSubclassId);
            if (Remove)
                delete m_Hook;
            if (m_Manager && m_Hook && Remove)
                m_Manager->ReleaseProducerWindow(m_Window);
        }

        HRESULT
        Initialize(
            _In_ ICtiTextInputConsumer *Consumer)
        {
            rt::ComPtr<wuc::ICoreWindow> CoreWindow;

            HRESULT Status = Consumer->QueryInterface(__uuidof(wuc::ICoreWindow), CoreWindow.PutVoid());
            if (FAILED(Status) && Status != E_NOINTERFACE)
                return Status;
            m_Consumer = Consumer;

            if (CoreWindow)
            {
                rt::ComPtr<ICoreWindowInterop> Interop;

                m_IsCoreWindow = TRUE;
                if (SUCCEEDED(CoreWindow.As(Interop)) && Interop)
                    Interop->get_WindowHandle(&m_Window);
            }
            else
            {
                rt::ComPtr<ICtiInputSinkWindow> Sink;
                rt::ComPtr<ICtiConsumerWindow> Described;

                m_ComponentFlag = 1;
                if (SUCCEEDED(Consumer->QueryInterface(__uuidof(ICtiInputSinkWindow), Sink.PutVoid())) && Sink)
                {
                    Sink->GetWindow(&m_Window);
                    InheritViewId(GetParent(m_Window));
                }
                else if (SUCCEEDED(Consumer->QueryInterface(__uuidof(ICtiConsumerWindow), Described.PutVoid())) && Described)
                {
                    Status = Described->GetWindow(&m_Window);
                    if (FAILED(Status))
                        return Status;
                    if (!m_Window)
                        return E_UNEXPECTED;
                    Status = Described->GetViewId(&m_ViewId);
                    if (FAILED(Status))
                        return Status;
                    Status = Described->GetComponentFlag(&m_ComponentFlag);
                    if (FAILED(Status))
                        return Status;
                }
            }

            m_AcceleratorWindow = AcceleratorWindow(Consumer);

            Status = Register();
            if (FAILED(Status))
                return Status;

            Status = CtiGetThreadManager(m_Manager);
            if (FAILED(Status))
                return Status;

            if (m_Window && GetFocus() == m_Window)
                m_HostFocus = TRUE;

            Hook();
            return S_OK;
        }

        /* Window procedure hook; the edit context engine gets the message first when it serves the window */
        LRESULT
        HandleWindowMessage(
            _In_ HWND Window,
            _In_ UINT Message,
            _In_ WPARAM WParam,
            _In_ LPARAM LParam,
            _Out_ BOOL *Handled)
        {
            LRESULT Result;
            CTI_KEY_INFO Info;

            *Handled = FALSE;
            if (m_Manager && m_Manager->HookedWindow() == Window)
            {
                Result = m_Manager->HandleMessage(Window, Message, WParam, LParam, Handled);
                if (*Handled)
                    return Result;
            }

            switch (Message)
            {
                case WM_KEYDOWN:
                case WM_KEYUP:
                case WM_SYSKEYDOWN:
                case WM_SYSKEYUP:
                {
                    WCHAR KeyName[64] = {};

                    if (!m_InputEnabled)
                        break;
                    FillKeyInfo(WParam, LParam, &Info);
                    GetKeyNameTextW(static_cast<LONG>(LParam), KeyName, ARRAYSIZE(KeyName));
                    m_AcceleratorHandled = FALSE;
                    m_MessageHandled = FALSE;
                    if (FAILED(KeyEvent(Info, L"", 0, KeyName)))
                        break;

                    /* System keys go on to the window, so Alt+F4 and the menu keep working */
                    if (m_AcceleratorHandled || (m_MessageHandled && Message != WM_SYSKEYDOWN && Message != WM_SYSKEYUP))
                        *Handled = TRUE;
                    return 0;
                }

                case WM_CHAR:
                case WM_SYSCHAR:
                    if (!m_InputEnabled)
                        break;
                    FillKeyInfo(0, LParam, &Info);
                    Info.Character = static_cast<WCHAR>(WParam);
                    m_AcceleratorHandled = FALSE;
                    m_CharacterHandled = FALSE;
                    if (FAILED(CharacterEvent(Info)))
                        break;
                    if (m_AcceleratorHandled || m_CharacterHandled)
                        *Handled = TRUE;
                    return 0;

                case WM_SETFOCUS:
                    SetHostFocus(TRUE);
                    break;

                case WM_KILLFOCUS:
                    SetHostFocus(FALSE);
                    break;

                case WM_ACTIVATE:
                    if (m_IsCoreWindow)
                        m_Activated = LOWORD(WParam) != WA_INACTIVE;
                    break;

                default:
                    break;
            }
            return 0;
        }

        /* The window is going away; the producer stops serving it */
        VOID
        DetachWindow()
        {
            std::scoped_lock Lock(CtiProducerLock);
            if (CtiProducers && m_Window)
            {
                auto Where = CtiProducers->find(m_Window);
                if (Where != CtiProducers->end() && Where->second == this)
                    CtiProducers->erase(Where);
            }
            m_Hook = nullptr;
        }

        DWORD Thread() const noexcept { return m_Thread; }
        BOOLEAN HostFocus() const noexcept { return m_HostFocus; }
        UINT32 ViewId() const noexcept { return m_ViewId; }

        /* ITextInputProducer */
        STDMETHODIMP
        get_IsInputEnabled(
            _Out_ boolean *Value) override
        {
            *Value = m_InputEnabled;
            return S_OK;
        }

        STDMETHODIMP
        put_IsInputEnabled(
            _In_ boolean Value) override
        {
            m_InputEnabled = Value;
            return S_OK;
        }

        STDMETHODIMP
        get_HasFocus(
            _Out_ boolean *Value) override
        {
            *Value = m_HostFocus != FALSE;
            return S_OK;
        }

        STDMETHODIMP
        put_HasFocus(
            _In_ boolean Value) override
        {
            m_HostFocus = Value != FALSE;
            return S_OK;
        }

        STDMETHODIMP
        get_MessageHandled(
            _Out_ boolean *Value) override
        {
            *Value = m_MessageHandled;
            return S_OK;
        }

        STDMETHODIMP
        get_CurrentKeyEventType(
            _Out_ INT32 *Value) override
        {
            *Value = m_EventType;
            return S_OK;
        }

        /* Only a focused or active window may read the keyboard as it is now */
        STDMETHODIMP
        GetAsyncKeyState(
            _In_ wsys::VirtualKey Key,
            _Out_ wuc::CoreVirtualKeyStates *Value) override
        {
            *Value = wuc::CoreVirtualKeyStates_None;
            if (!m_HostFocus && !m_Activated)
                return S_OK;
            if (::GetAsyncKeyState(static_cast<int>(Key)) < 0)
                *Value = wuc::CoreVirtualKeyStates_Down;
            if (::GetKeyState(static_cast<int>(Key)) & 1)
                *Value = static_cast<wuc::CoreVirtualKeyStates>(*Value | wuc::CoreVirtualKeyStates_Locked);
            return S_OK;
        }

        STDMETHODIMP
        GetKeyState(
            _In_ wsys::VirtualKey Key,
            _Out_ wuc::CoreVirtualKeyStates *Value) override
        {
            const SHORT State = ::GetKeyState(static_cast<int>(Key));

            *Value = wuc::CoreVirtualKeyStates_None;
            if (State < 0)
                *Value = wuc::CoreVirtualKeyStates_Down;
            if (State & 1)
                *Value = static_cast<wuc::CoreVirtualKeyStates>(*Value | wuc::CoreVirtualKeyStates_Locked);
            return S_OK;
        }

        STDMETHODIMP
        GetCurrentKeyEventDeviceId(
            _Outptr_result_maybenull_ HSTRING *Value) override
        {
            if (!Value)
                return E_INVALIDARG;
            return CtiFormatDeviceId(m_CurrentKey.DeviceId, Value);
        }

        /* ITextInputProducerPhone */
        STDMETHODIMP
        get_KeyboardInputBuffer(
            _Outptr_ IInspectable **Value) override
        {
            UNREFERENCED_PARAMETER(Value);
            return E_NOTIMPL;
        }

        STDMETHODIMP
        get_KeyboardInputBuffer2(
            _Outptr_ IInspectable **Value) override
        {
            UNREFERENCED_PARAMETER(Value);
            return E_NOTIMPL;
        }

        STDMETHODIMP
        get_KeyboardInputBuffer3(
            _Outptr_ IInspectable **Value) override
        {
            UNREFERENCED_PARAMETER(Value);
            return E_NOTIMPL;
        }

        STDMETHODIMP
        get_KeyboardInputBuffer4(
            _Outptr_ IInspectable **Value) override
        {
            UNREFERENCED_PARAMETER(Value);
            return E_NOTIMPL;
        }

        /* ITextInputHostOwner */
        STDMETHODIMP
        get_HostKeyboardInputBuffer(
            _Outptr_ IInspectable **Value) override
        {
            UNREFERENCED_PARAMETER(Value);
            return E_NOTIMPL;
        }

        /* ITextInputHostOwnerInternal */
        STDMETHODIMP
        OnCharacterEvent(
            _In_ CTI_KEY_INFO Info) override
        {
            return CharacterEvent(Info);
        }

        /* Host strings are not readable here; the key is raised without its text */
        STDMETHODIMP
        OnKeyEvent(
            _In_ CTI_KEY_INFO Info,
            _In_opt_ const void *Text,
            _In_ USHORT DeadCharacter,
            _In_opt_ const void *KeyName) override
        {
            UNREFERENCED_PARAMETER(Text);
            UNREFERENCED_PARAMETER(KeyName);
            return KeyEvent(Info, L"", DeadCharacter, L"");
        }

        STDMETHODIMP
        OnAcceleratorKeyEvent(
            _In_ INT32 Stage,
            _In_ CTI_KEY_INFO Info,
            _In_opt_ const void *Text,
            _In_ USHORT DeadCharacter,
            _In_opt_ const void *KeyName,
            _Out_ boolean *Handled,
            _Out_ boolean *RequestActivation) override
        {
            UNREFERENCED_PARAMETER(Stage);
            UNREFERENCED_PARAMETER(Info);
            UNREFERENCED_PARAMETER(Text);
            UNREFERENCED_PARAMETER(DeadCharacter);
            UNREFERENCED_PARAMETER(KeyName);

            *Handled = FALSE;
            *RequestActivation = FALSE;
            return S_OK;
        }

        STDMETHODIMP
        OnFocusNavigating(
            _In_ const void *Info) override
        {
            UNREFERENCED_PARAMETER(Info);
            return S_OK;
        }

        STDMETHODIMP
        EnableWindow(
            _In_ boolean Enable) override
        {
            UNREFERENCED_PARAMETER(Enable);
            return S_OK;
        }

        STDMETHODIMP
        OnInputDelegated(
            _In_ UINT32 ProcessId,
            _In_ UINT32 ViewId,
            _In_ boolean Delegated,
            _Out_opt_ UINT64 *Endpoint) override
        {
            UNREFERENCED_PARAMETER(ProcessId);
            UNREFERENCED_PARAMETER(ViewId);
            UNREFERENCED_PARAMETER(Delegated);
            UNREFERENCED_PARAMETER(Endpoint);
            return S_OK;
        }

        STDMETHODIMP
        OnActivationStateChange(
            _In_ INT32 State,
            _In_ UINT32 ViewId) override
        {
            UNREFERENCED_PARAMETER(State);
            UNREFERENCED_PARAMETER(ViewId);
            return S_OK;
        }

        STDMETHODIMP
        OnFocusChanged(
            _In_ boolean Focused) override
        {
            m_Consumer->OnTextInputProducerFocusChanged(Focused);
            return S_OK;
        }

        STDMETHODIMP
        OnDepartFocusComplete(
            _In_ const void *Info) override
        {
            UNREFERENCED_PARAMETER(Info);
            return S_OK;
        }

        STDMETHODIMP
        OnNonCUIConfigurationChange(
            _In_ const void *Configuration) override
        {
            UNREFERENCED_PARAMETER(Configuration);
            return S_OK;
        }

        /* ITextInputProducerInternal */
        STDMETHODIMP
        GetEndpoint(
            _Out_ UINT64 *Endpoint) override
        {
            if (!Endpoint)
                return E_INVALIDARG;
            *Endpoint = 0;
            return S_OK;
        }

        STDMETHODIMP
        RequestSoftwareKeyboardVisibilityChange(
            _In_ boolean Show,
            _Out_ boolean *Result) override
        {
            *Result = FALSE;
            if (!m_HostFocus && !CtiCapabilityCheck(L"inputInjection"))
                return S_OK;
            CtiPublishKeyboardRequest(Show != FALSE, wuvc::CoreInputViewKind_Default);
            *Result = TRUE;
            return S_OK;
        }

        /* The listener is held without a reference, as its owner unregisters it before going away */
        STDMETHODIMP
        RegisterKeyEventListener(
            _In_ ICtiKeyEventListener *Listener) override
        {
            if (!Listener)
                return E_INVALIDARG;
            m_Listener = Listener;
            return S_OK;
        }

        STDMETHODIMP
        UnregisterKeyEventListener() override
        {
            m_Listener = nullptr;
            return S_OK;
        }

        STDMETHODIMP
        GetTextServicesManager(
            _Outptr_result_maybenull_ wutc::ICoreTextServicesManager **Manager) override
        {
            *Manager = m_Manager.Get();
            if (*Manager)
                (*Manager)->AddRef();
            return S_OK;
        }

        STDMETHODIMP
        SetKeyProcessingFlags(
            _In_ USHORT Flags) override
        {
            UNREFERENCED_PARAMETER(Flags);
            return S_OK;
        }

        STDMETHODIMP
        DepartFocus(
            _In_ IInspectable *Args) override
        {
            UNREFERENCED_PARAMETER(Args);
            return S_OK;
        }

        STDMETHODIMP
        StartNavigateFocus(
            _In_ UINT32 Reason) override
        {
            UNREFERENCED_PARAMETER(Reason);
            return S_OK;
        }

        STDMETHODIMP
        SetKeyDownHandled() override
        {
            m_MessageHandled = TRUE;
            return S_OK;
        }

        STDMETHODIMP
        CurrentKeyToUnicode(
            _Out_ WCHAR *Character) override
        {
            *Character = m_CurrentKey.Character;
            return S_OK;
        }

        STDMETHODIMP
        OnWindowEnabled(
            _In_ boolean Enabled) override
        {
            UNREFERENCED_PARAMETER(Enabled);
            return S_OK;
        }

        STDMETHODIMP
        GetTextForCurrentKey(
            _Out_writes_(Capacity) WCHAR *Buffer,
            _In_ INT32 Capacity) override
        {
            return StringCchCopyW(Buffer, Capacity, m_KeyText.c_str());
        }

        STDMETHODIMP
        GetKeyNameTextForCurrentKey(
            _Out_writes_(Capacity) WCHAR *Buffer,
            _In_ INT32 Capacity) override
        {
            return StringCchCopyW(Buffer, Capacity, m_KeyName.c_str());
        }

        STDMETHODIMP
        GetDeadCharacterForCurrentKey(
            _Out_ WCHAR *Character) override
        {
            *Character = m_DeadCharacter;
            return S_OK;
        }

        STDMETHODIMP
        SetProcessIDDelegation(
            _In_ UINT32 ProcessId,
            _In_ INT32 Scenario,
            _In_ boolean Enable) override
        {
            UNREFERENCED_PARAMETER(ProcessId);
            UNREFERENCED_PARAMETER(Scenario);
            UNREFERENCED_PARAMETER(Enable);
            return S_OK;
        }

        STDMETHODIMP
        SetViewIDDelegation(
            _In_ UINT32 ViewId,
            _In_ INT32 Scenario,
            _In_ boolean Enable) override
        {
            UNREFERENCED_PARAMETER(ViewId);
            UNREFERENCED_PARAMETER(Scenario);
            UNREFERENCED_PARAMETER(Enable);
            return S_OK;
        }

        STDMETHODIMP
        ConfigureHostRightsForComponent(
            _In_ INT32 Granted,
            _In_ INT32 Revoked) override
        {
            UNREFERENCED_PARAMETER(Granted);
            UNREFERENCED_PARAMETER(Revoked);
            return S_OK;
        }

        STDMETHODIMP
        NavigateFocusComplete(
            _In_ GUID Correlation,
            _In_ boolean Moved) override
        {
            UNREFERENCED_PARAMETER(Correlation);
            UNREFERENCED_PARAMETER(Moved);
            return S_OK;
        }

        STDMETHODIMP
        SetTextVirtualizationParameters(
            _In_ UINT64 Parameters,
            _In_ GUID Identity) override
        {
            UNREFERENCED_PARAMETER(Parameters);
            UNREFERENCED_PARAMETER(Identity);
            return S_OK;
        }

        STDMETHODIMP
        ChangeViewInstanceId(
            _In_ UINT32 ViewId) override
        {
            m_ViewId = ViewId;
            return S_OK;
        }

        /* ITextInputStateAdapterOwner */
        STDMETHODIMP
        OnInterestedPropertyChanged(
            _In_ USHORT Property,
            _In_reads_bytes_opt_(Size) const void *Data,
            _In_ UINT32 Size) override
        {
            UNREFERENCED_PARAMETER(Property);
            UNREFERENCED_PARAMETER(Data);
            UNREFERENCED_PARAMETER(Size);
            return S_OK;
        }

        /* ICoreRoutedAcceleratorKeys; routed stages come only from a text input host, so these never fire */
        STDMETHODIMP
        add_RoutedAcceleratorKeyActivated(
            _In_ IUnknown *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            if (!Handler || !Token)
                return E_INVALIDARG;

            const __int64 Assigned = rt::NextEventToken.fetch_add(1);
            try
            {
                std::scoped_lock Lock(m_RoutedLock);
                m_Routed.emplace_back(Assigned, rt::ComPtr<IUnknown>(Handler));
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            Token->value = Assigned;
            return S_OK;
        }

        STDMETHODIMP
        remove_RoutedAcceleratorKeyActivated(
            _In_ EventRegistrationToken Token) override
        {
            std::scoped_lock Lock(m_RoutedLock);
            for (auto Where = m_Routed.begin(); Where != m_Routed.end(); ++Where)
            {
                if (Where->first == Token.value)
                {
                    m_Routed.erase(Where);
                    break;
                }
            }
            return S_OK;
        }

        /* ITextInputProducerTestable */
        void
        STDMETHODCALLTYPE
        EnableTestMode() override
        {
            m_TestMode = TRUE;
        }

    private:
        /* The window accelerator args name: the CoreWindow's, else an input sink's */
        static HWND
        AcceleratorWindow(
            _In_ ICtiTextInputConsumer *Consumer)
        {
            rt::ComPtr<ICoreWindowInterop> Interop;
            rt::ComPtr<ICtiInputSinkWindow> Sink;
            HWND Window = nullptr;

            if (SUCCEEDED(Consumer->QueryInterface(__uuidof(ICoreWindowInterop), Interop.PutVoid())) && Interop)
                Interop->get_WindowHandle(&Window);
            else if (SUCCEEDED(Consumer->QueryInterface(__uuidof(ICtiInputSinkWindow), Sink.PutVoid())) && Sink)
                Sink->GetWindow(&Window);
            return Window;
        }

        /* A sink window inside a window that has a producer shares its view */
        VOID
        InheritViewId(
            _In_opt_ HWND Parent)
        {
            std::scoped_lock Lock(CtiProducerLock);
            if (!CtiProducers || !Parent)
                return;
            auto Where = CtiProducers->find(Parent);
            if (Where != CtiProducers->end())
                m_ViewId = Where->second->m_ViewId;
        }

        HRESULT
        Register()
        {
            std::scoped_lock Lock(CtiProducerLock);
            if (!CtiProducers)
            {
                CtiProducers = new (std::nothrow) std::map<HWND, CtiTextInputProducer *>();
                if (!CtiProducers)
                    return E_OUTOFMEMORY;
            }
            if (!m_Window)
                return S_OK;
            try
            {
                (*CtiProducers)[m_Window] = this;
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        /* Key messages reach the producer through a subclass of the consumer's window */
        VOID
        Hook()
        {
            CTI_PRODUCER_HOOK *Hook;

            if (!m_Window || GetWindowThreadProcessId(m_Window, nullptr) != GetCurrentThreadId())
                return;
            Hook = new (std::nothrow) CTI_PRODUCER_HOOK{ this };
            if (!Hook)
                return;
            if (!SetWindowSubclass(m_Window, CtiProducerSubclassProc, CtiProducerSubclassId, reinterpret_cast<DWORD_PTR>(Hook)))
            {
                delete Hook;
                return;
            }
            m_Hook = Hook;
            m_Manager->AdoptProducerWindow(m_Window);
        }

        VOID
        SetHostFocus(
            _In_ BOOLEAN Focused)
        {
            if (m_HostFocus == Focused)
                return;
            m_HostFocus = Focused;
            OnFocusChanged(Focused);
        }

        /* Turns a key message into what a text input host reports, with the left or right form of modifier keys */
        static VOID
        FillKeyInfo(
            _In_ WPARAM Key,
            _In_ LPARAM KeyData,
            _Out_ CTI_KEY_INFO *Info)
        {
            const UINT Scan = (KeyData >> 16) & 0xFF;
            const BOOLEAN Extended = (KeyData >> 24) & 1;
            USHORT Specific = static_cast<USHORT>(Key);

            *Info = {};
            if (!Key)
                Specific = static_cast<USHORT>(MapVirtualKeyW(Scan, MAPVK_VSC_TO_VK_EX));
            if (Specific == VK_SHIFT)
                Specific = static_cast<USHORT>(MapVirtualKeyW(Scan, MAPVK_VSC_TO_VK_EX));
            else if (Specific == VK_CONTROL)
                Specific = Extended ? VK_RCONTROL : VK_LCONTROL;
            else if (Specific == VK_MENU)
                Specific = Extended ? VK_RMENU : VK_LMENU;

            Info->VirtualKey = Specific;
            Info->ScanCode = static_cast<USHORT>(Scan);
            Info->Extended = Extended;
            Info->WasDown = (KeyData >> 30) & 1;
            Info->Flags = (KeyData & (static_cast<LPARAM>(1) << 31)) ? CtiKeyReleased : CtiKeyPressed;
            Info->Time = static_cast<ULONG>(GetMessageTime());
            if (KeyData & (static_cast<LPARAM>(1) << 29))
                Info->Modifiers |= CtiModMenu;
            if (::GetKeyState(VK_CONTROL) < 0)
                Info->Modifiers |= CtiModControl;
        }

        HRESULT
        MakeAccelerator(
            _In_ const CTI_KEY_INFO &Info,
            _In_ wuc::CoreAcceleratorKeyEventType Type,
            _Out_ rt::ComPtr<CtiAcceleratorKeyEventArgs> &Args)
        {
            Args = rt::Make<CtiAcceleratorKeyEventArgs>(Info, m_AcceleratorWindow, Type);
            return Args ? S_OK : E_OUTOFMEMORY;
        }

        /* Accelerators go first; a consumer without accelerator support counts as not handling them */
        HRESULT
        InvokeAccelerator(
            _In_ CtiAcceleratorKeyEventArgs *Args,
            _Out_ boolean *Handled)
        {
            *Handled = FALSE;
            m_EventType = CtiEventAccelerator;
            const HRESULT Status = m_Consumer->InvokeAcceleratorKeyEventHandlers(static_cast<wuc::IAcceleratorKeyEventArgs *>(Args));
            m_EventType = CtiEventNone;
            if (FAILED(Status) && Status != E_NOTIMPL)
                return Status;
            return Args->get_Handled(Handled);
        }

        HRESULT
        KeyEvent(
            _In_ CTI_KEY_INFO Info,
            _In_ PCWSTR Text,
            _In_ WCHAR DeadCharacter,
            _In_ PCWSTR KeyName)
        {
            rt::ComPtr<CtiAcceleratorKeyEventArgs> Accelerator;
            wuc::CoreAcceleratorKeyEventType Type = wuc::CoreAcceleratorKeyEventType_KeyDown;
            HRESULT Status;

            m_CurrentKey = Info;
            m_DeadCharacter = DeadCharacter;
            try
            {
                m_KeyName = KeyName;
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }

            /* These two keys only ever report a release */
            if (Info.VirtualKey == VK_F16 || Info.VirtualKey == VK_F17)
                Info.Flags = CtiKeyReleased;

            rt::ComPtr<CtiKeyEventArgs> Args = rt::Make<CtiKeyEventArgs>(Info);
            if (!Args)
                return E_OUTOFMEMORY;

            const BOOLEAN System = CtiIsSystemKey(Info);
            if (Info.Flags & CtiKeyDownMask)
            {
                if (System)
                {
                    Type = wuc::CoreAcceleratorKeyEventType_SystemKeyDown;
                    m_MenuDown = TRUE;
                }
            }
            else if (Info.Flags & CtiKeyReleased)
            {
                Type = wuc::CoreAcceleratorKeyEventType_KeyUp;
                if (System && (!CtiIsMenuKey(Info.VirtualKey) || m_MenuDown))
                {
                    Type = wuc::CoreAcceleratorKeyEventType_SystemKeyUp;
                    m_MenuDown = FALSE;
                }
            }

            if (!(Info.Flags & CtiKeyNoAccelerator))
            {
                Status = MakeAccelerator(Info, Type, Accelerator);
                if (FAILED(Status))
                    return Status;
            }

            if (Info.Flags & CtiKeyDownMask)
            {
                try
                {
                    m_KeyText = Text;
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
                Status = FireKeyDown(Args.Get(), Accelerator.Get(), System);
            }
            else if (Info.Flags & CtiKeyReleased)
            {
                Status = FireKeyUp(Args.Get(), Accelerator.Get(), System);
                m_KeyText.clear();
            }
            else
            {
                Status = E_FAIL;
            }

            m_CurrentKey = {};
            m_DeadCharacter = 0;
            m_KeyName.clear();
            return Status;
        }

        HRESULT
        FireKeyDown(
            _In_ CtiKeyEventArgs *Args,
            _In_opt_ CtiAcceleratorKeyEventArgs *Accelerator,
            _In_ BOOLEAN System)
        {
            wuc::IKeyEventArgs *Key = static_cast<wuc::IKeyEventArgs *>(Args);
            boolean Handled = FALSE;
            wsys::VirtualKey Virtual;
            HRESULT Status;

            if (m_TestMode)
            {
                Args->put_Handled(TRUE);
                return m_Consumer->InvokeKeyDownEventHandlers(Key);
            }

            if (Accelerator)
            {
                Status = InvokeAccelerator(Accelerator, &Handled);
                if (FAILED(Status))
                    return Status;
            }
            if (Handled)
            {
                m_AcceleratorHandled = TRUE;
                return S_OK;
            }

            /* A listener never sees system keys */
            if (System)
            {
                m_EventType = CtiEventSystemKeyDown;
                Status = m_Consumer->InvokeSystemKeyDownEventHandlers(Key);
                if (FAILED(Status))
                    return Status;
                m_EventType = CtiEventNone;
                return Args->get_Handled(&m_MessageHandled);
            }

            if (m_Listener)
            {
                Args->put_Handled(FALSE);
                m_EventType = CtiEventListenerKeyDown;
                Status = m_Listener->OnKeyDown(Key);
                if (FAILED(Status))
                    return Status;
                m_EventType = CtiEventNone;
            }

            Args->get_VirtualKey(&Virtual);
            if (!CtiIsGamepadKey(Virtual))
                Args->put_Handled(TRUE);
            else if (!m_Listener)
                Args->put_Handled(FALSE);

            m_EventType = CtiEventKeyDown;
            Status = m_Consumer->InvokeKeyDownEventHandlers(Key);
            if (FAILED(Status))
                return Status;
            m_EventType = CtiEventNone;
            return Args->get_Handled(&m_MessageHandled);
        }

        HRESULT
        FireKeyUp(
            _In_ CtiKeyEventArgs *Args,
            _In_opt_ CtiAcceleratorKeyEventArgs *Accelerator,
            _In_ BOOLEAN System)
        {
            wuc::IKeyEventArgs *Key = static_cast<wuc::IKeyEventArgs *>(Args);
            boolean Handled = FALSE;
            wsys::VirtualKey Virtual;
            HRESULT Status;

            if (m_TestMode)
            {
                Args->put_Handled(TRUE);
                return m_Consumer->InvokeKeyUpEventHandlers(Key);
            }

            if (Accelerator)
            {
                Status = InvokeAccelerator(Accelerator, &Handled);
                if (FAILED(Status))
                    return Status;
            }
            if (Handled)
            {
                m_AcceleratorHandled = TRUE;
                return S_OK;
            }

            Args->get_VirtualKey(&Virtual);
            if (System)
            {
                m_EventType = CtiEventSystemKeyUp;
                Status = m_Consumer->InvokeSystemKeyUpEventHandlers(Key);
                if (FAILED(Status))
                    return Status;
                m_EventType = CtiEventNone;
                return Args->get_Handled(&m_MessageHandled);
            }

            if (m_Listener)
            {
                Args->put_Handled(FALSE);
                m_EventType = CtiEventListenerKeyUp;
                Status = m_Listener->OnKeyUp(Key);
                if (FAILED(Status))
                    return Status;
                m_EventType = CtiEventNone;
            }

            /* The release of Alt is never raised as a plain key up */
            if (Virtual != wsys::VirtualKey_Menu)
            {
                if (!CtiIsGamepadKey(Virtual))
                    Args->put_Handled(TRUE);
                else if (!m_Listener)
                    Args->put_Handled(FALSE);

                m_EventType = CtiEventKeyUp;
                Status = m_Consumer->InvokeKeyUpEventHandlers(Key);
                if (FAILED(Status))
                    return Status;
                m_EventType = CtiEventNone;
            }
            return Args->get_Handled(&m_MessageHandled);
        }

        HRESULT
        CharacterEvent(
            _In_ const CTI_KEY_INFO &Info)
        {
            rt::ComPtr<CtiAcceleratorKeyEventArgs> Accelerator;
            wuc::CoreAcceleratorKeyEventType Type = wuc::CoreAcceleratorKeyEventType_Character;
            wuc::CorePhysicalKeyStatus Status;
            boolean Handled = FALSE;
            HRESULT Result;

            if (m_TestMode)
                return S_OK;

            if (CtiIsSystemKey(Info) && !(Info.Flags & CtiKeyReleased))
                Type = wuc::CoreAcceleratorKeyEventType_SystemCharacter;

            Result = MakeAccelerator(Info, Type, Accelerator);
            if (FAILED(Result))
                return Result;
            Result = InvokeAccelerator(Accelerator.Get(), &Handled);
            if (FAILED(Result))
                return Result;
            if (Handled)
            {
                m_AcceleratorHandled = TRUE;
                return S_OK;
            }

            /* Characters typed with Alt are menu mnemonics, not text */
            Accelerator->get_KeyStatus(&Status);
            if (Status.IsMenuKeyDown)
                return S_OK;

            rt::ComPtr<CtiCharacterReceivedEventArgs> Args = rt::Make<CtiCharacterReceivedEventArgs>(Info);
            if (!Args)
                return E_OUTOFMEMORY;

            m_EventType = CtiEventCharacter;
            Result = m_Consumer->InvokeCharacterReceivedEventHandlers(static_cast<wuc::ICharacterReceivedEventArgs *>(Args.Get()));
            if (FAILED(Result))
                return Result;
            m_EventType = CtiEventNone;
            return Args->get_Handled(&m_CharacterHandled);
        }

        /* The consumer owns the producer, so it is held without a reference */
        ICtiTextInputConsumer *m_Consumer = nullptr;
        ICtiKeyEventListener *m_Listener = nullptr;
        rt::ComPtr<CtiServicesManager> m_Manager;
        CTI_PRODUCER_HOOK *m_Hook = nullptr;
        HWND m_Window = nullptr;
        HWND m_AcceleratorWindow = nullptr;
        DWORD m_Thread = GetCurrentThreadId();
        UINT32 m_ViewId = 0;
        UINT32 m_ComponentFlag = 0;
        BOOLEAN m_IsCoreWindow = FALSE;

        boolean m_InputEnabled = TRUE;
        BOOLEAN m_HostFocus = FALSE;
        BOOLEAN m_Activated = FALSE;
        BOOLEAN m_TestMode = FALSE;
        BOOLEAN m_MenuDown = FALSE;
        boolean m_MessageHandled = FALSE;
        boolean m_CharacterHandled = FALSE;
        BOOLEAN m_AcceleratorHandled = FALSE;
        INT32 m_EventType = CtiEventNone;

        CTI_KEY_INFO m_CurrentKey = {};
        WCHAR m_DeadCharacter = 0;
        std::wstring m_KeyText;
        std::wstring m_KeyName;

        std::mutex m_RoutedLock;
        std::vector<std::pair<__int64, rt::ComPtr<IUnknown>>> m_Routed;
    };

    LRESULT
    CALLBACK
    CtiProducerSubclassProc(
        _In_ HWND Window,
        _In_ UINT Message,
        _In_ WPARAM WParam,
        _In_ LPARAM LParam,
        _In_ UINT_PTR Id,
        _In_ DWORD_PTR Data)
    {
        CTI_PRODUCER_HOOK *Hook = reinterpret_cast<CTI_PRODUCER_HOOK *>(Data);
        rt::ComPtr<CtiTextInputProducer> Producer;
        LRESULT Result;
        BOOL Handled;

        UNREFERENCED_PARAMETER(Id);

        {
            std::scoped_lock Lock(CtiProducerLock);
            Producer = Hook->Producer;
        }

        if (!Producer || Message == WM_NCDESTROY)
        {
            if (Producer)
            {
                Producer->HandleWindowMessage(Window, Message, WParam, LParam, &Handled);
                Producer->DetachWindow();
            }
            RemoveWindowSubclass(Window, CtiProducerSubclassProc, CtiProducerSubclassId);
            delete Hook;
            return DefSubclassProc(Window, Message, WParam, LParam);
        }

        Result = Producer->HandleWindowMessage(Window, Message, WParam, LParam, &Handled);
        if (Handled)
            return Result;
        return DefSubclassProc(Window, Message, WParam, LParam);
    }
}

BOOLEAN
CtiWindowHasProducer(
    _In_ HWND Window)
{
    std::scoped_lock Lock(CtiProducerLock);
    return CtiProducers && CtiProducers->find(Window) != CtiProducers->end();
}

BOOLEAN
CtiThreadProducerFocus(
    _Out_ BOOLEAN *HasFocus)
{
    const DWORD Thread = GetCurrentThreadId();
    BOOLEAN Found = FALSE;

    *HasFocus = FALSE;
    std::scoped_lock Lock(CtiProducerLock);
    if (!CtiProducers)
        return FALSE;
    for (const auto &Entry : *CtiProducers)
    {
        if (Entry.second->Thread() != Thread)
            continue;
        Found = TRUE;
        if (Entry.second->HostFocus())
            *HasFocus = TRUE;
    }
    return Found;
}

HRESULT
CtiCreateTextInputProducer(
    _In_ IUnknown *Consumer,
    _Outptr_ IUnknown **Producer)
{
    *Producer = nullptr;

    rt::ComPtr<CtiTextInputProducer> Created = rt::Make<CtiTextInputProducer>();
    if (!Created)
        return E_OUTOFMEMORY;

    const HRESULT Status = Created->Initialize(reinterpret_cast<ICtiTextInputConsumer *>(Consumer));
    if (FAILED(Status))
        return Status;
    *Producer = static_cast<ICtiTextInputProducer *>(Created.Detach());
    return S_OK;
}
