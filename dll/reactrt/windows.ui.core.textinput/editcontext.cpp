/*
 * PROJECT:     ReactOS Text Input Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.UI.Text.Core.CoreTextEditContext and the requests it raises
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "textinput.hpp"

namespace
{
    namespace wut = ABI::Windows::UI::Text;
    namespace wuv = ABI::Windows::UI::ViewManagement;

    /*
     * Shared part of every request: it reports itself canceled once focus has moved on since it was
     * raised, and hands out one deferral at a time that holds the request until it is completed.
     */
    template <class Derived>
    class CtiRequestState
    {
    public:
        /* An app that took a deferral has not answered yet */
        BOOLEAN
        Pending()
        {
            std::scoped_lock Lock(m_DeferralLock);
            return m_Deferral ? TRUE : FALSE;
        }

    protected:
        explicit CtiRequestState(
            _In_ CtiEditContext *Context) noexcept : m_Context(Context), m_Start(Context->Generation())
        {
        }

        BOOLEAN Canceled() const noexcept { return m_Context->Generation() != m_Start; }

        HRESULT
        ReadCanceled(
            _Out_ boolean *Value) const
        {
            if (!Value)
                return E_POINTER;
            *Value = Canceled();
            return S_OK;
        }

        HRESULT
        TakeDeferral(
            _Outptr_ wf::IDeferral **Deferral)
        {
            if (!Deferral)
                return E_POINTER;
            *Deferral = nullptr;
            if (Canceled())
                return E_UNEXPECTED;

            std::scoped_lock Lock(m_DeferralLock);
            if (!m_Deferral)
            {
                rt::ComPtr<Derived> Self(static_cast<Derived *>(this));
                const HRESULT Status = CtiCreateDeferral([Self]() { Self->DeferralCompleted(); }, m_Deferral.Put());
                if (FAILED(Status))
                    return Status;
            }
            return m_Deferral.CopyTo(Deferral);
        }

    public:
        VOID
        DeferralCompleted()
        {
            rt::ComPtr<wf::IDeferral> Finished;
            {
                std::scoped_lock Lock(m_DeferralLock);
                Finished = std::move(m_Deferral);
            }
        }

    private:
        rt::ComPtr<CtiEditContext> m_Context;
        const ULONG m_Start;
        std::mutex m_DeferralLock;
        rt::ComPtr<wf::IDeferral> m_Deferral;
    };

    class CtiTextRequest final : public rt::Object<CtiTextRequest, wutc::ICoreTextTextRequest>, public CtiRequestState<CtiTextRequest>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.Text.Core.CoreTextTextRequest"; }

        CtiTextRequest(
            _In_ CtiEditContext *Context,
            _In_ wutc::CoreTextRange Range) noexcept : CtiRequestState(Context), m_Range(Range)
        {
        }

        STDMETHODIMP
        get_Range(
            _Out_ wutc::CoreTextRange *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Range;
            return S_OK;
        }

        STDMETHODIMP
        get_Text(
            _Out_ HSTRING *Value) override
        {
            return m_Text.CopyTo(Value);
        }

        STDMETHODIMP
        put_Text(
            _In_opt_ HSTRING Value) override
        {
            if (Value && Value == m_Text.Get())
                return S_OK;
            return m_Text.Duplicate(Value);
        }

        STDMETHODIMP
        get_IsCanceled(
            _Out_ boolean *Value) override
        {
            return ReadCanceled(Value);
        }

        STDMETHODIMP
        GetDeferral(
            _Outptr_ wf::IDeferral **Value) override
        {
            return TakeDeferral(Value);
        }

        const rt::String &Text() const noexcept { return m_Text; }

    private:
        wutc::CoreTextRange m_Range;
        rt::String m_Text;
    };

    class CtiSelectionRequest final : public rt::Object<CtiSelectionRequest, wutc::ICoreTextSelectionRequest>,
                                      public CtiRequestState<CtiSelectionRequest>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.Text.Core.CoreTextSelectionRequest"; }

        explicit CtiSelectionRequest(
            _In_ CtiEditContext *Context) noexcept : CtiRequestState(Context)
        {
        }

        STDMETHODIMP
        get_Selection(
            _Out_ wutc::CoreTextRange *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Selection;
            return S_OK;
        }

        STDMETHODIMP
        put_Selection(
            _In_ wutc::CoreTextRange Value) override
        {
            m_Selection = Value;
            return S_OK;
        }

        STDMETHODIMP
        get_IsCanceled(
            _Out_ boolean *Value) override
        {
            return ReadCanceled(Value);
        }

        STDMETHODIMP
        GetDeferral(
            _Outptr_ wf::IDeferral **Value) override
        {
            return TakeDeferral(Value);
        }

    private:
        wutc::CoreTextRange m_Selection{};
    };

    class CtiLayoutBounds final : public rt::Object<CtiLayoutBounds, wutc::ICoreTextLayoutBounds>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.Text.Core.CoreTextLayoutBounds"; }

        STDMETHODIMP
        get_TextBounds(
            _Out_ wf::Rect *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Text;
            return S_OK;
        }

        STDMETHODIMP
        put_TextBounds(
            _In_ wf::Rect Value) override
        {
            m_Text = Value;
            m_Touched = TRUE;
            return S_OK;
        }

        STDMETHODIMP
        get_ControlBounds(
            _Out_ wf::Rect *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Control;
            return S_OK;
        }

        STDMETHODIMP
        put_ControlBounds(
            _In_ wf::Rect Value) override
        {
            m_Control = Value;
            m_Touched = TRUE;
            return S_OK;
        }

        const wf::Rect &Text() const noexcept { return m_Text; }
        const wf::Rect &Control() const noexcept { return m_Control; }
        BOOLEAN Touched() const noexcept { return m_Touched; }

    private:
        wf::Rect m_Text{};
        wf::Rect m_Control{};
        BOOLEAN m_Touched = FALSE;
    };

    class CtiLayoutRequest final : public rt::Object<CtiLayoutRequest, wutc::ICoreTextLayoutRequest, wutc::ICoreTextLayoutRequest2>,
                                   public CtiRequestState<CtiLayoutRequest>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.Text.Core.CoreTextLayoutRequest"; }

        CtiLayoutRequest(
            _In_ CtiEditContext *Context,
            _In_ wutc::CoreTextRange Range) noexcept : CtiRequestState(Context), m_Range(Range)
        {
        }

        HRESULT
        Initialize()
        {
            m_Bounds = rt::Make<CtiLayoutBounds>();
            m_Pixels = rt::Make<CtiLayoutBounds>();
            return (m_Bounds && m_Pixels) ? S_OK : E_OUTOFMEMORY;
        }

        STDMETHODIMP
        get_Range(
            _Out_ wutc::CoreTextRange *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Range;
            return S_OK;
        }

        STDMETHODIMP
        get_LayoutBounds(
            _Outptr_ wutc::ICoreTextLayoutBounds **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Bounds.Get();
            (*Value)->AddRef();
            return S_OK;
        }

        STDMETHODIMP
        get_LayoutBoundsVisualPixels(
            _Outptr_ wutc::ICoreTextLayoutBounds **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Pixels.Get();
            (*Value)->AddRef();
            return S_OK;
        }

        STDMETHODIMP
        get_IsCanceled(
            _Out_ boolean *Value) override
        {
            return ReadCanceled(Value);
        }

        STDMETHODIMP
        GetDeferral(
            _Outptr_ wf::IDeferral **Value) override
        {
            return TakeDeferral(Value);
        }

        /* Visual pixel bounds win once the app filled them; otherwise the DIP bounds are reported */
        VOID
        Result(
            _Out_ wf::Rect *TextBounds,
            _Out_ wf::Rect *ControlBounds,
            _Out_ BOOLEAN *VisualPixels) const
        {
            const CtiLayoutBounds *Source = m_Pixels->Touched() ? m_Pixels.Get() : m_Bounds.Get();

            *TextBounds = Source->Text();
            *ControlBounds = Source->Control();
            *VisualPixels = m_Pixels->Touched();
        }

    private:
        wutc::CoreTextRange m_Range;
        rt::ComPtr<CtiLayoutBounds> m_Bounds;
        rt::ComPtr<CtiLayoutBounds> m_Pixels;
    };

    /* RequestedEventArgs classes only carry their request */
    template <class Derived, class Interface, class RequestInterface, class Request>
    class CtiRequestedArgs : public rt::Object<Derived, Interface>
    {
    public:
        explicit CtiRequestedArgs(
            _In_ Request *Inner) noexcept : m_Request(Inner)
        {
        }

        STDMETHODIMP
        get_Request(
            _Outptr_ RequestInterface **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Request.Get();
            (*Value)->AddRef();
            return S_OK;
        }

        Request *Inner() const noexcept { return m_Request.Get(); }

    private:
        rt::ComPtr<Request> m_Request;
    };

    class CtiTextRequestedArgs final
        : public CtiRequestedArgs<CtiTextRequestedArgs, wutc::ICoreTextTextRequestedEventArgs, wutc::ICoreTextTextRequest, CtiTextRequest>
    {
    public:
        using CtiRequestedArgs::CtiRequestedArgs;
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.Text.Core.CoreTextTextRequestedEventArgs"; }
    };

    class CtiSelectionRequestedArgs final : public CtiRequestedArgs<CtiSelectionRequestedArgs, wutc::ICoreTextSelectionRequestedEventArgs,
                                                                    wutc::ICoreTextSelectionRequest, CtiSelectionRequest>
    {
    public:
        using CtiRequestedArgs::CtiRequestedArgs;
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.Text.Core.CoreTextSelectionRequestedEventArgs"; }
    };

    class CtiLayoutRequestedArgs final
        : public CtiRequestedArgs<CtiLayoutRequestedArgs, wutc::ICoreTextLayoutRequestedEventArgs, wutc::ICoreTextLayoutRequest, CtiLayoutRequest>
    {
    public:
        using CtiRequestedArgs::CtiRequestedArgs;
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.Text.Core.CoreTextLayoutRequestedEventArgs"; }
    };

    class CtiTextUpdatingArgs final : public rt::Object<CtiTextUpdatingArgs, wutc::ICoreTextTextUpdatingEventArgs>,
                                      public CtiRequestState<CtiTextUpdatingArgs>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.Text.Core.CoreTextTextUpdatingEventArgs"; }

        CtiTextUpdatingArgs(
            _In_ CtiEditContext *Context,
            _In_ wutc::CoreTextRange Range,
            _In_ wutc::CoreTextRange NewSelection,
            _In_opt_ wg::ILanguage *Language) noexcept : CtiRequestState(Context), m_Range(Range), m_NewSelection(NewSelection), m_Language(Language)
        {
        }

        HRESULT
        Initialize(
            _In_ std::wstring_view Text)
        {
            return m_Text.Set(Text);
        }

        STDMETHODIMP
        get_Range(
            _Out_ wutc::CoreTextRange *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Range;
            return S_OK;
        }

        STDMETHODIMP
        get_Text(
            _Out_ HSTRING *Value) override
        {
            return m_Text.CopyTo(Value);
        }

        STDMETHODIMP
        get_NewSelection(
            _Out_ wutc::CoreTextRange *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_NewSelection;
            return S_OK;
        }

        STDMETHODIMP
        get_InputLanguage(
            _Outptr_result_maybenull_ wg::ILanguage **Value) override
        {
            return m_Language.CopyTo(Value);
        }

        STDMETHODIMP
        get_Result(
            _Out_ wutc::CoreTextTextUpdatingResult *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Result;
            return S_OK;
        }

        STDMETHODIMP
        put_Result(
            _In_ wutc::CoreTextTextUpdatingResult Value) override
        {
            m_Result = Value;
            return S_OK;
        }

        STDMETHODIMP
        get_IsCanceled(
            _Out_ boolean *Value) override
        {
            return ReadCanceled(Value);
        }

        STDMETHODIMP
        GetDeferral(
            _Outptr_ wf::IDeferral **Value) override
        {
            return TakeDeferral(Value);
        }

        wutc::CoreTextTextUpdatingResult Result() const noexcept { return m_Result; }

    private:
        wutc::CoreTextRange m_Range;
        wutc::CoreTextRange m_NewSelection;
        rt::ComPtr<wg::ILanguage> m_Language;
        rt::String m_Text;
        wutc::CoreTextTextUpdatingResult m_Result = wutc::CoreTextTextUpdatingResult_Succeeded;
    };

    class CtiSelectionUpdatingArgs final : public rt::Object<CtiSelectionUpdatingArgs, wutc::ICoreTextSelectionUpdatingEventArgs>,
                                           public CtiRequestState<CtiSelectionUpdatingArgs>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.Text.Core.CoreTextSelectionUpdatingEventArgs"; }

        CtiSelectionUpdatingArgs(
            _In_ CtiEditContext *Context,
            _In_ wutc::CoreTextRange Selection) noexcept : CtiRequestState(Context), m_Selection(Selection)
        {
        }

        STDMETHODIMP
        get_Selection(
            _Out_ wutc::CoreTextRange *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Selection;
            return S_OK;
        }

        STDMETHODIMP
        get_Result(
            _Out_ wutc::CoreTextSelectionUpdatingResult *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Result;
            return S_OK;
        }

        STDMETHODIMP
        put_Result(
            _In_ wutc::CoreTextSelectionUpdatingResult Value) override
        {
            m_Result = Value;
            return S_OK;
        }

        STDMETHODIMP
        get_IsCanceled(
            _Out_ boolean *Value) override
        {
            return ReadCanceled(Value);
        }

        STDMETHODIMP
        GetDeferral(
            _Outptr_ wf::IDeferral **Value) override
        {
            return TakeDeferral(Value);
        }

        wutc::CoreTextSelectionUpdatingResult Result() const noexcept { return m_Result; }

    private:
        wutc::CoreTextRange m_Selection;
        wutc::CoreTextSelectionUpdatingResult m_Result = wutc::CoreTextSelectionUpdatingResult_Succeeded;
    };

    /* IReference over an enum, the nullable values FormatUpdating hands out */
    template <class Enum>
    class CtiEnumReference final : public rt::Object<CtiEnumReference<Enum>, wf::IReference<Enum>>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.Foundation.IReference`1"; }
        static constexpr bool WeakReferences = false;

        explicit CtiEnumReference(
            _In_ Enum Value) noexcept : m_Value(Value)
        {
        }

        STDMETHODIMP
        get_Value(
            _Out_ Enum *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Value;
            return S_OK;
        }

    private:
        Enum m_Value;
    };

    template <class Enum>
    HRESULT
    CtiBoxEnum(
        _In_ BOOLEAN Present,
        _In_ Enum Value,
        _Out_ rt::ComPtr<wf::IReference<Enum>> &Box)
    {
        if (!Present)
            return S_OK;
        Box.Attach(new (std::nothrow) CtiEnumReference<Enum>(Value));
        return Box ? S_OK : E_OUTOFMEMORY;
    }

    class CtiFormatUpdatingArgs final : public rt::Object<CtiFormatUpdatingArgs, wutc::ICoreTextFormatUpdatingEventArgs>,
                                        public CtiRequestState<CtiFormatUpdatingArgs>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.Text.Core.CoreTextFormatUpdatingEventArgs"; }

        CtiFormatUpdatingArgs(
            _In_ CtiEditContext *Context,
            _In_ wutc::CoreTextRange Range,
            _In_ wutc::CoreTextFormatUpdatingReason Reason) noexcept : CtiRequestState(Context), m_Range(Range), m_Reason(Reason)
        {
        }

        HRESULT
        Initialize(
            _In_ const CTI_TEXT_FORMAT &Format)
        {
            HRESULT Status = CtiBoxEnum(Format.HasTextColor, Format.TextColor, m_TextColor);
            if (SUCCEEDED(Status))
                Status = CtiBoxEnum(Format.HasBackgroundColor, Format.BackgroundColor, m_BackgroundColor);
            if (SUCCEEDED(Status))
                Status = CtiBoxEnum(Format.HasUnderlineColor, Format.UnderlineColor, m_UnderlineColor);
            if (SUCCEEDED(Status))
                Status = CtiBoxEnum(Format.HasUnderlineType, Format.UnderlineType, m_UnderlineType);
            return Status;
        }

        STDMETHODIMP
        get_Range(
            _Out_ wutc::CoreTextRange *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Range;
            return S_OK;
        }

        STDMETHODIMP
        get_TextColor(
            _Outptr_result_maybenull_ wf::IReference<wuv::UIElementType> **Value) override
        {
            return m_TextColor.CopyTo(Value);
        }

        STDMETHODIMP
        get_BackgroundColor(
            _Outptr_result_maybenull_ wf::IReference<wuv::UIElementType> **Value) override
        {
            return m_BackgroundColor.CopyTo(Value);
        }

        STDMETHODIMP
        get_UnderlineColor(
            _Outptr_result_maybenull_ wf::IReference<wuv::UIElementType> **Value) override
        {
            return m_UnderlineColor.CopyTo(Value);
        }

        STDMETHODIMP
        get_UnderlineType(
            _Outptr_result_maybenull_ wf::IReference<wut::UnderlineType> **Value) override
        {
            return m_UnderlineType.CopyTo(Value);
        }

        STDMETHODIMP
        get_Reason(
            _Out_ wutc::CoreTextFormatUpdatingReason *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Reason;
            return S_OK;
        }

        STDMETHODIMP
        get_Result(
            _Out_ wutc::CoreTextFormatUpdatingResult *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Result;
            return S_OK;
        }

        STDMETHODIMP
        put_Result(
            _In_ wutc::CoreTextFormatUpdatingResult Value) override
        {
            m_Result = Value;
            return S_OK;
        }

        STDMETHODIMP
        get_IsCanceled(
            _Out_ boolean *Value) override
        {
            return ReadCanceled(Value);
        }

        STDMETHODIMP
        GetDeferral(
            _Outptr_ wf::IDeferral **Value) override
        {
            return TakeDeferral(Value);
        }

        wutc::CoreTextFormatUpdatingResult Result() const noexcept { return m_Result; }

    private:
        wutc::CoreTextRange m_Range;
        wutc::CoreTextFormatUpdatingReason m_Reason;
        rt::ComPtr<wf::IReference<wuv::UIElementType>> m_TextColor;
        rt::ComPtr<wf::IReference<wuv::UIElementType>> m_BackgroundColor;
        rt::ComPtr<wf::IReference<wuv::UIElementType>> m_UnderlineColor;
        rt::ComPtr<wf::IReference<wut::UnderlineType>> m_UnderlineType;
        wutc::CoreTextFormatUpdatingResult m_Result = wutc::CoreTextFormatUpdatingResult_Succeeded;
    };

    class CtiCompositionStartedArgs final : public rt::Object<CtiCompositionStartedArgs, wutc::ICoreTextCompositionStartedEventArgs>,
                                            public CtiRequestState<CtiCompositionStartedArgs>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.Text.Core.CoreTextCompositionStartedEventArgs"; }

        explicit CtiCompositionStartedArgs(
            _In_ CtiEditContext *Context) noexcept : CtiRequestState(Context)
        {
        }

        STDMETHODIMP
        get_IsCanceled(
            _Out_ boolean *Value) override
        {
            return ReadCanceled(Value);
        }

        STDMETHODIMP
        GetDeferral(
            _Outptr_ wf::IDeferral **Value) override
        {
            return TakeDeferral(Value);
        }
    };

    class CtiCompositionSegment final : public rt::Object<CtiCompositionSegment, wutc::ICoreTextCompositionSegment>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.Text.Core.CoreTextCompositionSegment"; }

        explicit CtiCompositionSegment(
            _In_ CTI_SEGMENT &&Segment) noexcept : m_Segment(std::move(Segment))
        {
        }

        STDMETHODIMP
        get_PreconversionString(
            _Out_ HSTRING *Value) override
        {
            return m_Segment.Preconversion.CopyTo(Value);
        }

        STDMETHODIMP
        get_Range(
            _Out_ wutc::CoreTextRange *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Segment.Range;
            return S_OK;
        }

    private:
        CTI_SEGMENT m_Segment;
    };

    using SegmentIterator = wfc::IIterator<wutc::CoreTextCompositionSegment *>;
    using SegmentIterable = wfc::IIterable<wutc::CoreTextCompositionSegment *>;

    class CtiSegmentIterator final : public rt::Object<CtiSegmentIterator, SegmentIterator>
    {
    public:
        static constexpr std::wstring_view ClassName()
        {
            return L"Windows.Foundation.Collections.IIterator`1<Windows.UI.Text.Core.CoreTextCompositionSegment>";
        }

        /* The items belong to Owner, which the iterator keeps alive */
        CtiSegmentIterator(
            _In_ IUnknown *Owner,
            _In_ const std::vector<rt::ComPtr<wutc::ICoreTextCompositionSegment>> &Items) noexcept : m_Owner(Owner), m_Items(Items)
        {
        }

        STDMETHODIMP
        get_Current(
            _Outptr_ wutc::ICoreTextCompositionSegment **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (m_Index >= m_Items.size())
                return E_BOUNDS;
            return m_Items[m_Index].CopyTo(Value);
        }

        STDMETHODIMP
        get_HasCurrent(
            _Out_ boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Index < m_Items.size();
            return S_OK;
        }

        STDMETHODIMP
        MoveNext(
            _Out_ boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            if (m_Index < m_Items.size())
                m_Index++;
            *Value = m_Index < m_Items.size();
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            _In_ UINT32 Capacity,
            _Out_writes_to_(Capacity, *Actual) wutc::ICoreTextCompositionSegment **Items,
            _Out_ UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            *Actual = 0;
            while (*Actual < Capacity && m_Index < m_Items.size())
            {
                m_Items[m_Index++].CopyTo(&Items[*Actual]);
                (*Actual)++;
            }
            return S_OK;
        }

    private:
        rt::ComPtr<IUnknown> m_Owner;
        const std::vector<rt::ComPtr<wutc::ICoreTextCompositionSegment>> &m_Items;
        size_t m_Index = 0;
    };

    class CtiSegmentView final : public rt::Object<CtiSegmentView, wutc::SegmentView, SegmentIterable>
    {
    public:
        static constexpr std::wstring_view ClassName()
        {
            return L"Windows.Foundation.Collections.IVectorView`1<Windows.UI.Text.Core.CoreTextCompositionSegment>";
        }

        HRESULT
        Initialize(
            _In_ std::vector<CTI_SEGMENT> &&Segments)
        {
            try
            {
                for (CTI_SEGMENT &Segment : Segments)
                {
                    rt::ComPtr<wutc::ICoreTextCompositionSegment> Item;
                    Item.Attach(new (std::nothrow) CtiCompositionSegment(std::move(Segment)));
                    if (!Item)
                        return E_OUTOFMEMORY;
                    m_Items.push_back(std::move(Item));
                }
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
            _Outptr_ wutc::ICoreTextCompositionSegment **Value) override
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
            _In_opt_ wutc::ICoreTextCompositionSegment *Element,
            _Out_ UINT32 *Index,
            _Out_ boolean *Found) override
        {
            if (!Index || !Found)
                return E_POINTER;
            *Index = 0;
            *Found = FALSE;
            for (UINT32 Position = 0; Position < m_Items.size(); Position++)
            {
                if (m_Items[Position].Get() == Element)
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
            _In_ UINT32 Start,
            _In_ UINT32 Capacity,
            _Out_writes_to_(Capacity, *Actual) wutc::ICoreTextCompositionSegment **Items,
            _Out_ UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            *Actual = 0;
            if (Start > m_Items.size())
                return E_BOUNDS;
            for (UINT32 Position = Start; Position < m_Items.size() && *Actual < Capacity; Position++)
            {
                m_Items[Position].CopyTo(&Items[*Actual]);
                (*Actual)++;
            }
            return S_OK;
        }

        STDMETHODIMP
        First(
            _Outptr_ SegmentIterator **Value) override
        {
            return rt::MakeAs<SegmentIterator>(new (std::nothrow) CtiSegmentIterator(Identity(), m_Items), Value);
        }

    private:
        std::vector<rt::ComPtr<wutc::ICoreTextCompositionSegment>> m_Items;
    };

    class CtiCompositionCompletedArgs final : public rt::Object<CtiCompositionCompletedArgs, wutc::ICoreTextCompositionCompletedEventArgs>,
                                              public CtiRequestState<CtiCompositionCompletedArgs>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.Text.Core.CoreTextCompositionCompletedEventArgs"; }

        explicit CtiCompositionCompletedArgs(
            _In_ CtiEditContext *Context) noexcept : CtiRequestState(Context)
        {
        }

        HRESULT
        Initialize(
            _In_ std::vector<CTI_SEGMENT> &&Segments)
        {
            m_Segments = rt::Make<CtiSegmentView>();
            if (!m_Segments)
                return E_OUTOFMEMORY;
            return m_Segments->Initialize(std::move(Segments));
        }

        STDMETHODIMP
        get_IsCanceled(
            _Out_ boolean *Value) override
        {
            return ReadCanceled(Value);
        }

        STDMETHODIMP
        get_CompositionSegments(
            _Outptr_ wutc::SegmentView **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Segments.Get();
            (*Value)->AddRef();
            return S_OK;
        }

        STDMETHODIMP
        GetDeferral(
            _Outptr_ wf::IDeferral **Value) override
        {
            return TakeDeferral(Value);
        }

    private:
        rt::ComPtr<CtiSegmentView> m_Segments;
    };

    /* What a raised request leaves behind for the input engine */
    template <class Request>
    HRESULT
    CtiOutcome(
        _In_ Request *Raised,
        _In_ BOOLEAN Failed)
    {
        if (Raised->Pending())
            return CTI_E_DEFERRED;
        return Failed ? CTI_E_REJECTED : S_OK;
    }
}

CtiEditContext::CtiEditContext(
    _In_ CtiServicesManager *Manager) noexcept : m_Manager(Manager)
{
}

CtiEditContext::~CtiEditContext()
{
}

STDMETHODIMP
CtiEditContext::get_Name(
    _Out_ HSTRING *Value)
{
    return m_Name.CopyTo(Value);
}

STDMETHODIMP
CtiEditContext::put_Name(
    _In_opt_ HSTRING Value)
{
    return m_Name.Duplicate(Value);
}

STDMETHODIMP
CtiEditContext::get_InputScope(
    _Out_ wutc::CoreTextInputScope *Value)
{
    if (!Value)
        return E_POINTER;
    *Value = m_InputScope;
    return S_OK;
}

STDMETHODIMP
CtiEditContext::put_InputScope(
    _In_ wutc::CoreTextInputScope Value)
{
    m_InputScope = Value;
    if (m_Focused)
        m_Manager->OnScopeChanged(this);
    return S_OK;
}

STDMETHODIMP
CtiEditContext::get_IsReadOnly(
    _Out_ boolean *Value)
{
    if (!Value)
        return E_POINTER;
    *Value = m_ReadOnly;
    return S_OK;
}

STDMETHODIMP
CtiEditContext::put_IsReadOnly(
    _In_ boolean Value)
{
    m_ReadOnly = Value ? TRUE : FALSE;
    if (m_Focused)
        m_Manager->OnScopeChanged(this);
    return S_OK;
}

STDMETHODIMP
CtiEditContext::get_InputPaneDisplayPolicy(
    _Out_ wutc::CoreTextInputPaneDisplayPolicy *Value)
{
    if (!Value)
        return E_POINTER;
    *Value = m_DisplayPolicy;
    return S_OK;
}

STDMETHODIMP
CtiEditContext::put_InputPaneDisplayPolicy(
    _In_ wutc::CoreTextInputPaneDisplayPolicy Value)
{
    m_DisplayPolicy = Value;
    if (m_Focused)
        m_Manager->OnScopeChanged(this);
    return S_OK;
}

STDMETHODIMP
CtiEditContext::add_TextRequested(
    _In_ wutc::TextRequestedHandler *Handler,
    _Out_ EventRegistrationToken *Cookie)
{
    return m_TextRequested.Add(Handler, Cookie);
}

STDMETHODIMP
CtiEditContext::remove_TextRequested(
    _In_ EventRegistrationToken Cookie)
{
    return m_TextRequested.Remove(Cookie);
}

STDMETHODIMP
CtiEditContext::add_SelectionRequested(
    _In_ wutc::SelectionRequestedHandler *Handler,
    _Out_ EventRegistrationToken *Cookie)
{
    return m_SelectionRequested.Add(Handler, Cookie);
}

STDMETHODIMP
CtiEditContext::remove_SelectionRequested(
    _In_ EventRegistrationToken Cookie)
{
    return m_SelectionRequested.Remove(Cookie);
}

STDMETHODIMP
CtiEditContext::add_LayoutRequested(
    _In_ wutc::LayoutRequestedHandler *Handler,
    _Out_ EventRegistrationToken *Cookie)
{
    return m_LayoutRequested.Add(Handler, Cookie);
}

STDMETHODIMP
CtiEditContext::remove_LayoutRequested(
    _In_ EventRegistrationToken Cookie)
{
    return m_LayoutRequested.Remove(Cookie);
}

STDMETHODIMP
CtiEditContext::add_TextUpdating(
    _In_ wutc::TextUpdatingHandler *Handler,
    _Out_ EventRegistrationToken *Cookie)
{
    return m_TextUpdating.Add(Handler, Cookie);
}

STDMETHODIMP
CtiEditContext::remove_TextUpdating(
    _In_ EventRegistrationToken Cookie)
{
    return m_TextUpdating.Remove(Cookie);
}

STDMETHODIMP
CtiEditContext::add_SelectionUpdating(
    _In_ wutc::SelectionUpdatingHandler *Handler,
    _Out_ EventRegistrationToken *Cookie)
{
    return m_SelectionUpdating.Add(Handler, Cookie);
}

STDMETHODIMP
CtiEditContext::remove_SelectionUpdating(
    _In_ EventRegistrationToken Cookie)
{
    return m_SelectionUpdating.Remove(Cookie);
}

STDMETHODIMP
CtiEditContext::add_FormatUpdating(
    _In_ wutc::FormatUpdatingHandler *Handler,
    _Out_ EventRegistrationToken *Cookie)
{
    return m_FormatUpdating.Add(Handler, Cookie);
}

STDMETHODIMP
CtiEditContext::remove_FormatUpdating(
    _In_ EventRegistrationToken Cookie)
{
    return m_FormatUpdating.Remove(Cookie);
}

STDMETHODIMP
CtiEditContext::add_CompositionStarted(
    _In_ wutc::CompositionStartedHandler *Handler,
    _Out_ EventRegistrationToken *Cookie)
{
    return m_CompositionStarted.Add(Handler, Cookie);
}

STDMETHODIMP
CtiEditContext::remove_CompositionStarted(
    _In_ EventRegistrationToken Cookie)
{
    return m_CompositionStarted.Remove(Cookie);
}

STDMETHODIMP
CtiEditContext::add_CompositionCompleted(
    _In_ wutc::CompositionCompletedHandler *Handler,
    _Out_ EventRegistrationToken *Cookie)
{
    return m_CompositionCompleted.Add(Handler, Cookie);
}

STDMETHODIMP
CtiEditContext::remove_CompositionCompleted(
    _In_ EventRegistrationToken Cookie)
{
    return m_CompositionCompleted.Remove(Cookie);
}

STDMETHODIMP
CtiEditContext::add_FocusRemoved(
    _In_ wutc::EditContextHandler *Handler,
    _Out_ EventRegistrationToken *Cookie)
{
    return m_FocusRemoved.Add(Handler, Cookie);
}

STDMETHODIMP
CtiEditContext::remove_FocusRemoved(
    _In_ EventRegistrationToken Cookie)
{
    return m_FocusRemoved.Remove(Cookie);
}

STDMETHODIMP
CtiEditContext::add_NotifyFocusLeaveCompleted(
    _In_ wutc::EditContextHandler *Handler,
    _Out_ EventRegistrationToken *Cookie)
{
    return m_FocusLeaveCompleted.Add(Handler, Cookie);
}

STDMETHODIMP
CtiEditContext::remove_NotifyFocusLeaveCompleted(
    _In_ EventRegistrationToken Cookie)
{
    return m_FocusLeaveCompleted.Remove(Cookie);
}

/* The context stays alive while it has focus, as it gets called back from the engine */
STDMETHODIMP
CtiEditContext::NotifyFocusEnter()
{
    if (m_Focused)
        return S_OK;

    const HRESULT Status = m_Manager->EnterFocus(this);
    m_Focused = TRUE;
    AddRef();
    return Status;
}

STDMETHODIMP
CtiEditContext::NotifyFocusLeave()
{
    if (!m_Focused)
        return S_OK;

    m_Focused = FALSE;
    m_Generation.fetch_add(1);
    m_Manager->LeaveFocus(this);
    Release();
    return S_OK;
}

STDMETHODIMP
CtiEditContext::NotifyTextChanged(
    _In_ wutc::CoreTextRange ModifiedRange,
    _In_ INT32 NewLength,
    _In_ wutc::CoreTextRange NewSelection)
{
    UNREFERENCED_PARAMETER(ModifiedRange);
    UNREFERENCED_PARAMETER(NewLength);

    if (m_Focused)
        m_Manager->OnSelectionChanged(this, NewSelection);
    return S_OK;
}

STDMETHODIMP
CtiEditContext::NotifySelectionChanged(
    _In_ wutc::CoreTextRange Selection)
{
    if (m_Focused)
        m_Manager->OnSelectionChanged(this, Selection);
    return S_OK;
}

STDMETHODIMP
CtiEditContext::NotifyLayoutChanged()
{
    if (m_Focused)
        m_Manager->OnLayoutChanged(this);
    return S_OK;
}

HRESULT
CtiEditContext::GetSelection(
    _Out_ wutc::CoreTextRange *Selection)
{
    if (m_SelectionRequested.Empty())
        return CTI_E_NO_LISTENER;

    rt::ComPtr<CtiSelectionRequest> Request = rt::Make<CtiSelectionRequest>(this);
    if (!Request)
        return E_OUTOFMEMORY;
    rt::ComPtr<CtiSelectionRequestedArgs> Args = rt::Make<CtiSelectionRequestedArgs>(Request.Get());
    if (!Args)
        return E_OUTOFMEMORY;

    m_SelectionRequested.Invoke(Sender(), static_cast<wutc::ICoreTextSelectionRequestedEventArgs *>(Args.Get()));
    if (Request->Pending())
        return CTI_E_DEFERRED;
    return Request->get_Selection(Selection);
}

/* A zero range asks for everything */
HRESULT
CtiEditContext::QueryText(
    _In_ wutc::CoreTextRange Range,
    _Out_ rt::String &Text)
{
    if (m_TextRequested.Empty())
        return CTI_E_NO_LISTENER;

    if (Range.StartCaretPosition == 0 && Range.EndCaretPosition == 0)
        Range.EndCaretPosition = INT32_MAX;

    rt::ComPtr<CtiTextRequest> Request = rt::Make<CtiTextRequest>(this, Range);
    if (!Request)
        return E_OUTOFMEMORY;
    rt::ComPtr<CtiTextRequestedArgs> Args = rt::Make<CtiTextRequestedArgs>(Request.Get());
    if (!Args)
        return E_OUTOFMEMORY;

    m_TextRequested.Invoke(Sender(), static_cast<wutc::ICoreTextTextRequestedEventArgs *>(Args.Get()));
    if (Request->Pending())
        return CTI_E_DEFERRED;
    Text = Request->Text();
    return S_OK;
}

/* Without an explicit selection the caret lands after the inserted text */
HRESULT
CtiEditContext::ReplaceText(
    _In_ wutc::CoreTextRange Range,
    _In_ std::wstring_view Text,
    _In_opt_ const wutc::CoreTextRange *NewSelection)
{
    rt::ComPtr<wg::ILanguage> Language;
    rt::String Tag;
    wutc::CoreTextRange Caret;

    if (m_TextUpdating.Empty())
        return CTI_E_REJECTED;

    if (SUCCEEDED(m_Manager->CopyInputLanguageTag(Tag)))
        CtiLanguageForTag(Tag.Get(), Language.Put());

    if (NewSelection)
    {
        Caret = *NewSelection;
    }
    else
    {
        Caret.StartCaretPosition = Range.StartCaretPosition + static_cast<INT32>(Text.size());
        Caret.EndCaretPosition = Caret.StartCaretPosition;
    }

    rt::ComPtr<CtiTextUpdatingArgs> Args = rt::Make<CtiTextUpdatingArgs>(this, Range, Caret, Language.Get());
    if (!Args)
        return E_OUTOFMEMORY;
    HRESULT Status = Args->Initialize(Text);
    if (FAILED(Status))
        return Status;

    m_TextUpdating.Invoke(Sender(), static_cast<wutc::ICoreTextTextUpdatingEventArgs *>(Args.Get()));
    return CtiOutcome(Args.Get(), Args->Result() == wutc::CoreTextTextUpdatingResult_Failed);
}

HRESULT
CtiEditContext::SetSelection(
    _In_ wutc::CoreTextRange Selection)
{
    if (m_SelectionUpdating.Empty())
        return CTI_E_REJECTED;

    rt::ComPtr<CtiSelectionUpdatingArgs> Args = rt::Make<CtiSelectionUpdatingArgs>(this, Selection);
    if (!Args)
        return E_OUTOFMEMORY;

    m_SelectionUpdating.Invoke(Sender(), static_cast<wutc::ICoreTextSelectionUpdatingEventArgs *>(Args.Get()));
    return CtiOutcome(Args.Get(), Args->Result() == wutc::CoreTextSelectionUpdatingResult_Failed);
}

HRESULT
CtiEditContext::SetTextFormat(
    _In_ wutc::CoreTextRange Range,
    _In_ const CTI_TEXT_FORMAT &Format)
{
    if (m_FormatUpdating.Empty())
        return CTI_E_REJECTED;

    rt::ComPtr<CtiFormatUpdatingArgs> Args = rt::Make<CtiFormatUpdatingArgs>(this, Range, Format.Reason);
    if (!Args)
        return E_OUTOFMEMORY;
    HRESULT Status = Args->Initialize(Format);
    if (FAILED(Status))
        return Status;

    m_FormatUpdating.Invoke(Sender(), static_cast<wutc::ICoreTextFormatUpdatingEventArgs *>(Args.Get()));
    return CtiOutcome(Args.Get(), Args->Result() == wutc::CoreTextFormatUpdatingResult_Failed);
}

HRESULT
CtiEditContext::GetLayoutBounds(
    _In_ wutc::CoreTextRange Range,
    _Out_ wf::Rect *TextBounds,
    _Out_ wf::Rect *ControlBounds,
    _Out_ BOOLEAN *VisualPixels)
{
    *TextBounds = {};
    *ControlBounds = {};
    *VisualPixels = FALSE;

    if (m_LayoutRequested.Empty())
        return CTI_E_NO_LISTENER;

    rt::ComPtr<CtiLayoutRequest> Request = rt::Make<CtiLayoutRequest>(this, Range);
    if (!Request)
        return E_OUTOFMEMORY;
    HRESULT Status = Request->Initialize();
    if (FAILED(Status))
        return Status;
    rt::ComPtr<CtiLayoutRequestedArgs> Args = rt::Make<CtiLayoutRequestedArgs>(Request.Get());
    if (!Args)
        return E_OUTOFMEMORY;

    m_LayoutRequested.Invoke(Sender(), static_cast<wutc::ICoreTextLayoutRequestedEventArgs *>(Args.Get()));
    if (Request->Pending())
        return CTI_E_DEFERRED;
    Request->Result(TextBounds, ControlBounds, VisualPixels);
    return S_OK;
}

HRESULT
CtiEditContext::SetInComposition(
    _In_ BOOLEAN Composing,
    _In_ std::vector<CTI_SEGMENT> &&Segments)
{
    if (Composing)
    {
        if (m_CompositionStarted.Empty())
            return S_OK;

        rt::ComPtr<CtiCompositionStartedArgs> Args = rt::Make<CtiCompositionStartedArgs>(this);
        if (!Args)
            return E_OUTOFMEMORY;
        m_CompositionStarted.Invoke(Sender(), static_cast<wutc::ICoreTextCompositionStartedEventArgs *>(Args.Get()));
        return CtiOutcome(Args.Get(), FALSE);
    }

    if (m_CompositionCompleted.Empty())
        return S_OK;

    rt::ComPtr<CtiCompositionCompletedArgs> Args = rt::Make<CtiCompositionCompletedArgs>(this);
    if (!Args)
        return E_OUTOFMEMORY;
    HRESULT Status = Args->Initialize(std::move(Segments));
    if (FAILED(Status))
        return Status;
    m_CompositionCompleted.Invoke(Sender(), static_cast<wutc::ICoreTextCompositionCompletedEventArgs *>(Args.Get()));
    return CtiOutcome(Args.Get(), FALSE);
}

/* Focus taken away by the system; the app answers by calling NotifyFocusLeave */
HRESULT
CtiEditContext::ForceRemoveFocus()
{
    if (m_FocusRemoved.Empty())
        return CTI_E_REJECTED;
    m_FocusRemoved.Invoke(Sender(), static_cast<IInspectable *>(nullptr));
    return S_OK;
}

HRESULT
CtiEditContext::FocusLeaveCompleted()
{
    if (!m_FocusLeaveCompleted.Empty())
        m_FocusLeaveCompleted.Invoke(Sender(), static_cast<IInspectable *>(nullptr));
    return S_OK;
}
