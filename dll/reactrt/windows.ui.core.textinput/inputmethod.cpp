/*
 * PROJECT:     ReactOS Text Input Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Input method context, text format and text input service classes
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "textinput.hpp"

namespace
{
    namespace wsys = ABI::Windows::System;
    namespace wut = ABI::Windows::UI::Text;
    namespace wuvm = ABI::Windows::UI::ViewManagement;

    using CtiColorReference = wf::IReference<wuvm::UIElementType>;
    using CtiUnderlineReference = wf::IReference<wut::UnderlineType>;

    struct __declspec(uuid("cc5a326b-1ab0-4fac-8528-0eb89538c019")) __declspec(novtable) ICtiTextFormat : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_BackgroundColor(CtiColorReference **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_BackgroundColor(CtiColorReference *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Reason(wutc::CoreTextFormatUpdatingReason *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_Reason(wutc::CoreTextFormatUpdatingReason Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_TextColor(CtiColorReference **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_TextColor(CtiColorReference *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_UnderlineColor(CtiColorReference **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_UnderlineColor(CtiColorReference *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_UnderlineType(CtiUnderlineReference **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_UnderlineType(CtiUnderlineReference *Value) = 0;
    };

    /* The keyboard side of an input processor; a plain C++ interface, so it has no IUnknown */
    struct __declspec(novtable) ICtiProcessorKeyboardControl
    {
        virtual VOID STDMETHODCALLTYPE RequestModifierState(INT32 Modifier, VOID *Reserved) = 0;
        virtual VOID STDMETHODCALLTYPE Reserved1() = 0;
        virtual VOID STDMETHODCALLTYPE Reserved2() = 0;
        virtual VOID STDMETHODCALLTYPE Reserved3() = 0;
        virtual VOID STDMETHODCALLTYPE Reserved4() = 0;
        virtual VOID STDMETHODCALLTYPE Reserved5() = 0;
        virtual VOID STDMETHODCALLTYPE Reserved6() = 0;
        virtual VOID STDMETHODCALLTYPE Reserved7() = 0;
        virtual VOID STDMETHODCALLTYPE Reserved8() = 0;
        virtual VOID STDMETHODCALLTYPE Reserved9() = 0;
        virtual VOID STDMETHODCALLTYPE Reserved10() = 0;
        virtual VOID STDMETHODCALLTYPE Reserved11() = 0;
        virtual VOID STDMETHODCALLTYPE Reserved12() = 0;
        virtual VOID STDMETHODCALLTYPE Reserved13() = 0;
        virtual VOID STDMETHODCALLTYPE Reserved14() = 0;
        virtual VOID STDMETHODCALLTYPE Reserved15() = 0;
        virtual VOID STDMETHODCALLTYPE SetPredictionMode(bool Enabled, PCWSTR Context) = 0;
        virtual VOID STDMETHODCALLTYPE Reserved17() = 0;
        virtual VOID STDMETHODCALLTYPE Reserved18() = 0;
        virtual VOID STDMETHODCALLTYPE Reserved19() = 0;
        virtual SHORT STDMETHODCALLTYPE GetKeyState(wsys::VirtualKey Key) = 0;
    };

    struct __declspec(uuid("9f640330-6fce-4304-9a72-249e8839bc6e")) __declspec(novtable) ICtiInputMethodContext : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_InputMethodLanguage(wg::ILanguage **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_InputMethodLanguage(wg::ILanguage *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_EditBuffer(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_InputMethodLanguageChanged(IUnknown *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_InputMethodLanguageChanged(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_FocusRemoved(IUnknown *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_FocusRemoved(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_KeyDown(IUnknown *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_KeyDown(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_KeyUp(IUnknown *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_KeyUp(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetKeyState(wsys::VirtualKey Key, wuc::CoreVirtualKeyStates *Value) = 0;
    };

    struct ICtiInputMethodContextInternal;

    /* ITypedEventHandler<CoreTextInputMethodContextInternal, IInspectable> */
    struct __declspec(uuid("6fe52500-50b1-5959-9f5c-469286d1c7e3")) __declspec(novtable) ICtiContextHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(ICtiInputMethodContextInternal *Sender, IInspectable *Args) = 0;
    };

    struct __declspec(uuid("cb62a9f7-2c44-43ba-bd7f-6bd09b2da134")) __declspec(novtable) ICtiInputMethodContextInternal : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_CandidateUIRoutingInfo(UINT32 *Count, BYTE **Data) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ConversionMode(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_LayoutInfo(UINT32 *Count, BYTE **Data) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_LayoutName(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_CandidateUIRoutingInfoChanged(ICtiContextHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_CandidateUIRoutingInfoChanged(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ConversionModeChanged(ICtiContextHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ConversionModeChanged(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_Exiting(ICtiContextHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_Exiting(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_LayoutInfoChanged(ICtiContextHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_LayoutInfoChanged(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_LayoutNameChanged(ICtiContextHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_LayoutNameChanged(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_IntelligenceEngineActivated(ICtiContextHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_IntelligenceEngineActivated(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE RequestConversionModeChange(INT32 Mode) = 0;
        virtual HRESULT STDMETHODCALLTYPE RequestModifierStateChange(INT32 Modifier) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetPredictionMode(boolean Enabled, HSTRING Context) = 0;
    };

    /* Calls the input processor makes into its context; the structures it passes are opaque here */
    struct __declspec(uuid("22fa167e-5f28-4287-9d9c-87a425cec99a")) __declspec(novtable) ICtiInputMethodContextPrivate : IUnknown
    {
        virtual bool STDMETHODCALLTYPE OnStringKey(const VOID *KeyInfo, PCWSTR Text, UINT32 Length) = 0;
        virtual VOID STDMETHODCALLTYPE NotifyCompositionTerminated() = 0;
        virtual VOID STDMETHODCALLTYPE NotifyConversionMode(INT32 Mode) = 0;
        virtual VOID STDMETHODCALLTYPE OnEditControlInfoChanged(INT32 Action) = 0;
        virtual VOID STDMETHODCALLTYPE OnFocusChanged(VOID *EditBuffer) = 0;
        virtual VOID STDMETHODCALLTYPE OnIntelligenceEngineActivated() = 0;
        virtual VOID STDMETHODCALLTYPE OnLayoutChanged(const VOID *Range, const VOID *TextBounds, const VOID *ControlBounds) = 0;
        virtual VOID STDMETHODCALLTYPE OnReconvertRequested(bool Start, bool Cancel) = 0;
        virtual VOID STDMETHODCALLTYPE OnSelectionChanged(const VOID *KeyInfo) = 0;
        virtual VOID STDMETHODCALLTYPE OnTextChanged(wutc::CoreTextRange Range, PCWSTR Text, INT32 Length, wutc::CoreTextRange Selection, UINT32 Flags, const VOID *KeyInfo) = 0;
        virtual VOID STDMETHODCALLTYPE SetCandidateUIInfo(UINT32 Count, const BYTE *Data) = 0;
        virtual VOID STDMETHODCALLTYPE SetKeyboardLayoutInfo(UINT32 Count, const BYTE *Data) = 0;
        virtual VOID STDMETHODCALLTYPE SetKeyboardLayoutName(PCWSTR Name) = 0;
        virtual ICtiProcessorKeyboardControl *STDMETHODCALLTYPE GetProcessorKeyboardControl() = 0;
        virtual VOID STDMETHODCALLTYPE Uninitialize() = 0;
        virtual VOID STDMETHODCALLTYPE Deactivate() = 0;
    };

    /* The LimitedAccessFeatures statics the text input service checks its feature with */
    struct __declspec(uuid("c481e47b-6ad7-5311-8d14-ee4f1dcdd8ee")) __declspec(novtable) ICtiFeatureStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Reserved6() = 0;
        virtual HRESULT STDMETHODCALLTYPE GetFeatureState(HSTRING FeatureId, INT32 *State) = 0;
    };

    struct __declspec(uuid("8e23f89c-ab1f-551a-8751-7d4f29e34d88")) __declspec(novtable) ICtiTextInputService : IInspectable
    {
    };

    struct __declspec(uuid("91b68f5e-c7f7-5fd2-bcd6-39e5dee1b1cb")) __declspec(novtable) ICtiTextInputServiceStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetForCurrentThread(ICtiTextInputService **Result) = 0;
    };

    template <class I>
    HRESULT
    CtiReturnHeld(
        _In_opt_ I *Held,
        _Outptr_result_maybenull_ I **Value)
    {
        if (Held)
            Held->AddRef();
        *Value = Held;
        return S_OK;
    }

    class CtiTextFormat final : public rt::Object<CtiTextFormat, ICtiTextFormat>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.Text.Core.CoreTextTextFormat"; }

        static std::span<const IID>
        IidList()
        {
            static const IID List[] = { __uuidof(IWeakReferenceSource), __uuidof(ICtiTextFormat) };
            return List;
        }

        STDMETHODIMP
        get_BackgroundColor(
            _Outptr_result_maybenull_ CtiColorReference **Value) override
        {
            return CtiReturnHeld(m_Background.Get(), Value);
        }

        STDMETHODIMP
        put_BackgroundColor(
            _In_opt_ CtiColorReference *Value) override
        {
            m_Background = Value;
            return S_OK;
        }

        STDMETHODIMP
        get_Reason(
            _Out_ wutc::CoreTextFormatUpdatingReason *Value) override
        {
            *Value = m_Reason;
            return S_OK;
        }

        STDMETHODIMP
        put_Reason(
            _In_ wutc::CoreTextFormatUpdatingReason Value) override
        {
            m_Reason = Value;
            return S_OK;
        }

        STDMETHODIMP
        get_TextColor(
            _Outptr_result_maybenull_ CtiColorReference **Value) override
        {
            return CtiReturnHeld(m_Text.Get(), Value);
        }

        STDMETHODIMP
        put_TextColor(
            _In_opt_ CtiColorReference *Value) override
        {
            m_Text = Value;
            return S_OK;
        }

        STDMETHODIMP
        get_UnderlineColor(
            _Outptr_result_maybenull_ CtiColorReference **Value) override
        {
            return CtiReturnHeld(m_Underline.Get(), Value);
        }

        STDMETHODIMP
        put_UnderlineColor(
            _In_opt_ CtiColorReference *Value) override
        {
            m_Underline = Value;
            return S_OK;
        }

        STDMETHODIMP
        get_UnderlineType(
            _Outptr_result_maybenull_ CtiUnderlineReference **Value) override
        {
            return CtiReturnHeld(m_UnderlineType.Get(), Value);
        }

        STDMETHODIMP
        put_UnderlineType(
            _In_opt_ CtiUnderlineReference *Value) override
        {
            m_UnderlineType = Value;
            return S_OK;
        }

    private:
        rt::ComPtr<CtiColorReference> m_Background;
        rt::ComPtr<CtiColorReference> m_Text;
        rt::ComPtr<CtiColorReference> m_Underline;
        rt::ComPtr<CtiUnderlineReference> m_UnderlineType;
        wutc::CoreTextFormatUpdatingReason m_Reason = wutc::CoreTextFormatUpdatingReason_None;
    };

    class CtiTextFormatFactory final : public rt::ActivationFactory<CtiTextFormatFactory>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.Text.Core.CoreTextTextFormat"; }

        STDMETHODIMP
        ActivateInstance(
            _Outptr_ IInspectable **Instance) override
        {
            if (!Instance)
                return E_POINTER;
            return rt::MakeAs(new (std::nothrow) CtiTextFormat(), Instance);
        }
    };

    class CtiInputMethodContext final : public rt::Object<CtiInputMethodContext,
                                                          ICtiInputMethodContext,
                                                          rt::Cloaked<ICtiInputMethodContextInternal>,
                                                          rt::Cloaked<ICtiInputMethodContextPrivate>>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.Text.Core.CoreTextInputMethodContext"; }

        static std::span<const IID>
        IidList()
        {
            static const IID List[] = { __uuidof(ICtiInputMethodContext), __uuidof(IWeakReferenceSource) };
            return List;
        }

        ~CtiInputMethodContext()
        {
            if (m_LayoutName)
                WindowsDeleteString(m_LayoutName);
        }

        HRESULT
        Initialize(
            _In_ ULONG Id,
            _In_opt_ ICtiProcessorKeyboardControl *KeyboardControl)
        {
            WCHAR Locale[LOCALE_NAME_MAX_LENGTH] = {};

            if (!LCIDToLocaleName(LOWORD(Id), Locale, ARRAYSIZE(Locale), 0))
                return HRESULT_FROM_WIN32(GetLastError());

            HSTRING_HEADER Header;
            HSTRING Tag = nullptr;
            HRESULT Status = WindowsCreateStringReference(Locale, static_cast<UINT32>(wcslen(Locale)), &Header, &Tag);
            if (FAILED(Status))
                return Status;

            Status = CtiLanguageForTag(Tag, m_Language.Put());
            if (FAILED(Status))
                return Status;

            m_KeyboardControl = KeyboardControl;
            return S_OK;
        }

        /* ICoreTextInputMethodContext */
        STDMETHODIMP
        get_InputMethodLanguage(
            _Outptr_result_maybenull_ wg::ILanguage **Value) override
        {
            return CtiReturnHeld(m_Language.Get(), Value);
        }

        STDMETHODIMP
        put_InputMethodLanguage(
            _In_opt_ wg::ILanguage *Value) override
        {
            if (Value)
            {
                rt::String Tag;
                const HRESULT Status = Value->get_LanguageTag(Tag.Put());
                if (FAILED(Status))
                    return Status;
            }
            m_Language = Value;
            return S_OK;
        }

        /* No edit buffer is made without the input processor's focus */
        STDMETHODIMP
        get_EditBuffer(
            _Outptr_result_maybenull_ IInspectable **Value) override
        {
            *Value = nullptr;
            return S_OK;
        }

        STDMETHODIMP
        add_InputMethodLanguageChanged(
            _In_ IUnknown *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return m_LanguageChanged.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_InputMethodLanguageChanged(
            _In_ EventRegistrationToken Token) override
        {
            return m_LanguageChanged.Remove(Token);
        }

        STDMETHODIMP
        add_FocusRemoved(
            _In_ IUnknown *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return m_FocusRemoved.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_FocusRemoved(
            _In_ EventRegistrationToken Token) override
        {
            return m_FocusRemoved.Remove(Token);
        }

        STDMETHODIMP
        add_KeyDown(
            _In_ IUnknown *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return m_KeyDown.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_KeyDown(
            _In_ EventRegistrationToken Token) override
        {
            return m_KeyDown.Remove(Token);
        }

        STDMETHODIMP
        add_KeyUp(
            _In_ IUnknown *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return m_KeyUp.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_KeyUp(
            _In_ EventRegistrationToken Token) override
        {
            return m_KeyUp.Remove(Token);
        }

        STDMETHODIMP
        GetKeyState(
            _In_ wsys::VirtualKey Key,
            _Out_ wuc::CoreVirtualKeyStates *Value) override
        {
            const SHORT State = m_KeyboardControl ? m_KeyboardControl->GetKeyState(Key) : ::GetKeyState(Key);

            *Value = wuc::CoreVirtualKeyStates_None;
            if (State < 0)
                *Value = wuc::CoreVirtualKeyStates_Down;
            if (State & 1)
                *Value = static_cast<wuc::CoreVirtualKeyStates>(*Value | wuc::CoreVirtualKeyStates_Locked);
            return S_OK;
        }

        /* ICoreTextInputMethodContextInternal */
        STDMETHODIMP
        get_CandidateUIRoutingInfo(
            _Out_ UINT32 *Count,
            _Outptr_result_buffer_maybenull_(*Count) BYTE **Data) override
        {
            return BlobBytes(m_CandidateUIInfo.Get(), Count, Data);
        }

        /* The conversion mode comes from the edit buffer, which only the input processor's focus makes */
        STDMETHODIMP
        get_ConversionMode(
            _Out_ INT32 *Value) override
        {
            *Value = 0;
            return S_OK;
        }

        STDMETHODIMP
        get_LayoutInfo(
            _Out_ UINT32 *Count,
            _Outptr_result_buffer_maybenull_(*Count) BYTE **Data) override
        {
            return BlobBytes(m_LayoutInfo.Get(), Count, Data);
        }

        STDMETHODIMP
        get_LayoutName(
            _Out_ HSTRING *Value) override
        {
            return WindowsDuplicateString(m_LayoutName, Value);
        }

        STDMETHODIMP
        add_CandidateUIRoutingInfoChanged(
            _In_ ICtiContextHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return m_CandidateUIInfoChanged.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_CandidateUIRoutingInfoChanged(
            _In_ EventRegistrationToken Token) override
        {
            return m_CandidateUIInfoChanged.Remove(Token);
        }

        STDMETHODIMP
        add_ConversionModeChanged(
            _In_ ICtiContextHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return m_ConversionModeChanged.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_ConversionModeChanged(
            _In_ EventRegistrationToken Token) override
        {
            return m_ConversionModeChanged.Remove(Token);
        }

        STDMETHODIMP
        add_Exiting(
            _In_ ICtiContextHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return m_Exiting.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_Exiting(
            _In_ EventRegistrationToken Token) override
        {
            return m_Exiting.Remove(Token);
        }

        STDMETHODIMP
        add_LayoutInfoChanged(
            _In_ ICtiContextHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return m_LayoutInfoChanged.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_LayoutInfoChanged(
            _In_ EventRegistrationToken Token) override
        {
            return m_LayoutInfoChanged.Remove(Token);
        }

        STDMETHODIMP
        add_LayoutNameChanged(
            _In_ ICtiContextHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return m_LayoutNameChanged.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_LayoutNameChanged(
            _In_ EventRegistrationToken Token) override
        {
            return m_LayoutNameChanged.Remove(Token);
        }

        STDMETHODIMP
        add_IntelligenceEngineActivated(
            _In_ ICtiContextHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return m_EngineActivated.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_IntelligenceEngineActivated(
            _In_ EventRegistrationToken Token) override
        {
            return m_EngineActivated.Remove(Token);
        }

        STDMETHODIMP
        RequestConversionModeChange(
            _In_ INT32 Mode) override
        {
            UNREFERENCED_PARAMETER(Mode);
            return S_OK;
        }

        STDMETHODIMP
        RequestModifierStateChange(
            _In_ INT32 Modifier) override
        {
            if (m_KeyboardControl)
                m_KeyboardControl->RequestModifierState(Modifier, nullptr);
            return S_OK;
        }

        STDMETHODIMP
        SetPredictionMode(
            _In_ boolean Enabled,
            _In_opt_ HSTRING Context) override
        {
            if (m_KeyboardControl)
                m_KeyboardControl->SetPredictionMode(Enabled != FALSE, WindowsGetStringRawBuffer(Context, nullptr));
            return S_OK;
        }

        /* IInputMethodContextPrivate */
        bool STDMETHODCALLTYPE
        OnStringKey(
            _In_ const VOID *KeyInfo,
            _In_reads_(Length) PCWSTR Text,
            _In_ UINT32 Length) override
        {
            UNREFERENCED_PARAMETER(KeyInfo);
            UNREFERENCED_PARAMETER(Text);
            UNREFERENCED_PARAMETER(Length);
            return false;
        }

        VOID STDMETHODCALLTYPE
        NotifyCompositionTerminated() override
        {
        }

        VOID STDMETHODCALLTYPE
        NotifyConversionMode(
            _In_ INT32 Mode) override
        {
            UNREFERENCED_PARAMETER(Mode);
            RaiseInternal(m_ConversionModeChanged);
        }

        VOID STDMETHODCALLTYPE
        OnEditControlInfoChanged(
            _In_ INT32 Action) override
        {
            UNREFERENCED_PARAMETER(Action);
        }

        VOID STDMETHODCALLTYPE
        OnFocusChanged(
            _In_opt_ VOID *EditBuffer) override
        {
            UNREFERENCED_PARAMETER(EditBuffer);
        }

        VOID STDMETHODCALLTYPE
        OnIntelligenceEngineActivated() override
        {
            RaiseInternal(m_EngineActivated);
        }

        VOID STDMETHODCALLTYPE
        OnLayoutChanged(
            _In_ const VOID *Range,
            _In_ const VOID *TextBounds,
            _In_ const VOID *ControlBounds) override
        {
            UNREFERENCED_PARAMETER(Range);
            UNREFERENCED_PARAMETER(TextBounds);
            UNREFERENCED_PARAMETER(ControlBounds);
        }

        VOID STDMETHODCALLTYPE
        OnReconvertRequested(
            _In_ bool Start,
            _In_ bool Cancel) override
        {
            UNREFERENCED_PARAMETER(Start);
            UNREFERENCED_PARAMETER(Cancel);
        }

        VOID STDMETHODCALLTYPE
        OnSelectionChanged(
            _In_ const VOID *KeyInfo) override
        {
            UNREFERENCED_PARAMETER(KeyInfo);
        }

        VOID STDMETHODCALLTYPE
        OnTextChanged(
            _In_ wutc::CoreTextRange Range,
            _In_reads_(Length) PCWSTR Text,
            _In_ INT32 Length,
            _In_ wutc::CoreTextRange Selection,
            _In_ UINT32 Flags,
            _In_ const VOID *KeyInfo) override
        {
            UNREFERENCED_PARAMETER(Range);
            UNREFERENCED_PARAMETER(Text);
            UNREFERENCED_PARAMETER(Length);
            UNREFERENCED_PARAMETER(Selection);
            UNREFERENCED_PARAMETER(Flags);
            UNREFERENCED_PARAMETER(KeyInfo);
        }

        VOID STDMETHODCALLTYPE
        SetCandidateUIInfo(
            _In_ UINT32 Count,
            _In_reads_(Count) const BYTE *Data) override
        {
            if (SUCCEEDED(MakeBlob(Count, Data, m_CandidateUIInfo)))
                RaiseInternal(m_CandidateUIInfoChanged);
        }

        VOID STDMETHODCALLTYPE
        SetKeyboardLayoutInfo(
            _In_ UINT32 Count,
            _In_reads_(Count) const BYTE *Data) override
        {
            if (SUCCEEDED(MakeBlob(Count, Data, m_LayoutInfo)))
                RaiseInternal(m_LayoutInfoChanged);
        }

        VOID STDMETHODCALLTYPE
        SetKeyboardLayoutName(
            _In_opt_ PCWSTR Name) override
        {
            HSTRING Copy = nullptr;

            if (Name && FAILED(WindowsCreateString(Name, static_cast<UINT32>(wcslen(Name)), &Copy)))
                return;
            if (m_LayoutName)
                WindowsDeleteString(m_LayoutName);
            m_LayoutName = Copy;
            RaiseInternal(m_LayoutNameChanged);
        }

        ICtiProcessorKeyboardControl *STDMETHODCALLTYPE
        GetProcessorKeyboardControl() override
        {
            return m_KeyboardControl;
        }

        VOID STDMETHODCALLTYPE
        Uninitialize() override
        {
            RaiseInternal(m_Exiting);
        }

        VOID STDMETHODCALLTYPE
        Deactivate() override
        {
        }

    private:
        /* The public events are only raised through an edit buffer, which this context never has */
        using CtiHandlerList = rt::EventSource<IUnknown>;
        using CtiInternalList = rt::EventSource<ICtiContextHandler>;

        VOID
        RaiseInternal(
            _In_ CtiInternalList &List)
        {
            ICtiInputMethodContextInternal *Sender = this;

            List.Invoke(Sender, static_cast<IInspectable *>(nullptr));
        }

        static HRESULT
        MakeBlob(
            _In_ UINT32 Count,
            _In_reads_(Count) const BYTE *Data,
            _Inout_ rt::ComPtr<wf::IPropertyValue> &Blob)
        {
            rt::ComPtr<wf::IPropertyValueStatics> Statics;
            rt::ComPtr<IInspectable> Made;
            const rt::StringReference Name(L"Windows.Foundation.PropertyValue");

            Blob = nullptr;
            HRESULT Status = RoGetActivationFactory(Name.Get(), __uuidof(wf::IPropertyValueStatics), Statics.PutVoid());
            if (FAILED(Status))
                return Status;
            Status = Statics->CreateUInt8Array(Count, const_cast<BYTE *>(Data), Made.Put());
            if (FAILED(Status))
                return Status;
            return Made.As(Blob);
        }

        static HRESULT
        BlobBytes(
            _In_opt_ wf::IPropertyValue *Blob,
            _Out_ UINT32 *Count,
            _Outptr_result_buffer_maybenull_(*Count) BYTE **Data)
        {
            if (!Blob)
            {
                *Count = 0;
                *Data = nullptr;
                return S_OK;
            }
            return Blob->GetUInt8Array(Count, Data);
        }

        rt::ComPtr<wg::ILanguage> m_Language;
        ICtiProcessorKeyboardControl *m_KeyboardControl = nullptr;
        rt::ComPtr<wf::IPropertyValue> m_CandidateUIInfo;
        rt::ComPtr<wf::IPropertyValue> m_LayoutInfo;
        HSTRING m_LayoutName = nullptr;

        CtiHandlerList m_LanguageChanged{ rt::EventWrap::Direct };
        CtiHandlerList m_FocusRemoved{ rt::EventWrap::Direct };
        CtiHandlerList m_KeyDown{ rt::EventWrap::Direct };
        CtiHandlerList m_KeyUp{ rt::EventWrap::Direct };
        CtiInternalList m_CandidateUIInfoChanged{ rt::EventWrap::Direct };
        CtiInternalList m_ConversionModeChanged{ rt::EventWrap::Direct };
        CtiInternalList m_Exiting{ rt::EventWrap::Direct };
        CtiInternalList m_LayoutInfoChanged{ rt::EventWrap::Direct };
        CtiInternalList m_LayoutNameChanged{ rt::EventWrap::Direct };
        CtiInternalList m_EngineActivated{ rt::EventWrap::Direct };
    };

    class CtiTextInputServiceFactory final : public rt::ActivationFactory<CtiTextInputServiceFactory, ICtiTextInputServiceStatics>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.Input.Preview.Text.TextInputService"; }

        /* The service is gated on a limited access feature; past the gate it needs the text input IME server */
        STDMETHODIMP
        GetForCurrentThread(
            _Outptr_ ICtiTextInputService **Result) override
        {
            rt::ComPtr<ICtiFeatureStatics> Features;
            const rt::StringReference Name(L"Windows.ApplicationModel.LimitedAccessFeatures");
            const rt::StringReference Feature(L"com.microsoft.windows.textinputmethod");
            INT32 State = 0;

            HRESULT Status = RoGetActivationFactory(Name.Get(), __uuidof(ICtiFeatureStatics), Features.PutVoid());
            if (FAILED(Status))
                return Status;

            Status = Features->GetFeatureState(Feature.Get(), &State);
            if (FAILED(Status))
                return Status;

            if (State != 1 && State != 2)
            {
                const rt::StringReference Message(L"Feature com.microsoft.windows.textinputmethod is not available");
                RoOriginateError(E_ACCESSDENIED, Message.Get());
                return E_ACCESSDENIED;
            }

            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            return E_NOTIMPL;
        }
    };
}

HRESULT
CtiCreateInputMethodContext(
    _In_ ULONG Id,
    _In_opt_ VOID *KeyboardControl,
    _Outptr_result_maybenull_ IUnknown **Context)
{
    *Context = nullptr;

    rt::ComPtr<CtiInputMethodContext> Made = rt::Make<CtiInputMethodContext>();
    if (!Made)
        return E_OUTOFMEMORY;

    const HRESULT Status = Made->Initialize(Id, static_cast<ICtiProcessorKeyboardControl *>(KeyboardControl));
    if (FAILED(Status))
        return Status;

    *Context = static_cast<ICtiInputMethodContext *>(Made.Detach());
    return S_OK;
}

HRESULT
CtiCreateTextFormatFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<CtiTextFormatFactory>(Factory);
}

HRESULT
CtiCreateTextInputServiceFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<CtiTextInputServiceFactory>(Factory);
}
