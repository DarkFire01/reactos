/*
 * PROJECT:     ReactOS Windows.Globalization
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Data.Text conversion, prediction and reverse conversion generators
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "datatext.hpp"

/* Candidate count of GetCandidatesAsync */
#define DT_DEFAULT_CANDIDATES   20

/* Lowest closeness at which a supported language serves the one asked for */
#define DT_LANGUAGE_CLOSENESS   75

template <>
struct rt::InterfaceName<wf::IAsyncOperation<wfc::IVectorView<HSTRING> *>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Windows.Foundation.Collections.IVectorView`1<String>>";
};

template <>
struct rt::InterfaceName<wf::IAsyncOperation<HSTRING>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<String>";
};

template <>
struct rt::InterfaceName<wf::IAsyncOperation<wfc::IVectorView<wdt::TextPhoneme *> *>>
{
    static constexpr const wchar_t *Value =
        L"Windows.Foundation.IAsyncOperation`1<Windows.Foundation.Collections.IVectorView`1<Windows.Data.Text.TextPhoneme>>";
};

namespace
{

/* What the input method engine data can do for the language asked for */
enum class Availability
{
    Installed,
    NotInstalled,
    NotAvailable
};

/* The language that means no supported language matched */
const WCHAR DtUndefinedLanguage[] = L"und";

UINT32
LanguageCloseness(
    _In_ std::wstring_view Wanted,
    _In_ std::wstring_view Offered)
{
    GL_TAG WantedTag;
    GL_TAG OfferedTag;

    if (!GlParseTag(Wanted, WantedTag) || !GlParseTag(Offered, OfferedTag))
        return 0;
    if (!GlEqualNoCase(WantedTag.Language, OfferedTag.Language))
        return 0;

    std::wstring WantedScript = GlScriptOf(Wanted);
    std::wstring OfferedScript = GlScriptOf(Offered);
    if (!WantedScript.empty() && !OfferedScript.empty() && !GlEqualNoCase(WantedScript, OfferedScript))
        return 50;
    if (!WantedTag.Region.empty() && !GlEqualNoCase(WantedTag.Region, OfferedTag.Region))
        return 95;
    return 100;
}

/* Picks the supported language closest to Language, "und" when none is close enough */
std::wstring
SupportedLanguage(
    _In_ std::wstring_view Language,
    _In_ std::wstring_view Supported)
{
    std::wstring Best = DtUndefinedLanguage;
    UINT32 BestScore = DT_LANGUAGE_CLOSENESS - 1;

    while (!Supported.empty())
    {
        size_t Split = Supported.find(L';');
        std::wstring_view Item = Supported.substr(0, Split);

        Supported = Split == std::wstring_view::npos ? std::wstring_view() : Supported.substr(Split + 1);
        if (Item.empty())
            continue;

        UINT32 Score = LanguageCloseness(Language, Item);
        if (Score > BestScore)
        {
            Best.assign(Item);
            BestScore = Score;
        }
    }
    return Best;
}

/*
 * The input method dictionaries behind these classes are not part of ReactOS, so a supported
 * language always resolves as available but not installed, as on Windows without the feature.
 */
VOID
ResolveSuggestionLanguage(
    _In_ HSTRING Language,
    _In_ PCWSTR Supported,
    _Out_ Availability &State,
    _Out_ rt::String &Resolved)
{
    std::wstring Match = SupportedLanguage(rt::View(Language), Supported);

    if (Match == DtUndefinedLanguage)
        State = Availability::NotAvailable;
    else
        State = Availability::NotInstalled;
    Resolved.Set(DtUndefinedLanguage);
}

/* An operation finished with a null string; rt::AsyncOperation holds only interface results */
class NullStringOperation final : public rt::Object<NullStringOperation, wf::IAsyncInfo, wf::IAsyncOperation<HSTRING>>
{
public:
    static constexpr ULONG WeakReferenceSlot = 1;
    static const wchar_t *ClassName() { return rt::InterfaceName<wf::IAsyncOperation<HSTRING>>::Value; }

    STDMETHODIMP
    put_Completed(
        _In_opt_ wf::IAsyncOperationCompletedHandler<HSTRING> *Handler) override
    {
        {
            std::scoped_lock Lock(m_Lock);
            if (m_Closed)
                return E_ILLEGAL_METHOD_CALL;
            if (m_Assigned)
                return E_ILLEGAL_DELEGATE_ASSIGNMENT;
            m_Assigned = true;
        }

        /* The work is already done, so the handler runs right away */
        if (Handler)
            Handler->Invoke(this, wf::AsyncStatus_Completed);
        return S_OK;
    }

    STDMETHODIMP
    get_Completed(
        _Outptr_result_maybenull_ wf::IAsyncOperationCompletedHandler<HSTRING> **Handler) override
    {
        if (!Handler)
            return E_POINTER;
        *Handler = nullptr;
        return Usable();
    }

    STDMETHODIMP
    GetResults(
        _Out_ HSTRING *Result) override
    {
        if (!Result)
            return E_POINTER;
        *Result = nullptr;
        return Usable();
    }

    STDMETHODIMP
    get_Id(
        _Out_ UINT32 *Id) override
    {
        if (!Id)
            return E_POINTER;
        *Id = 1;
        return Usable();
    }

    STDMETHODIMP
    get_Status(
        _Out_ wf::AsyncStatus *Status) override
    {
        if (!Status)
            return E_POINTER;
        std::scoped_lock Lock(m_Lock);
        *Status = m_Closed ? static_cast<wf::AsyncStatus>(4) : wf::AsyncStatus_Completed;
        return m_Closed ? E_ILLEGAL_METHOD_CALL : S_OK;
    }

    STDMETHODIMP
    get_ErrorCode(
        _Out_ HRESULT *Error) override
    {
        if (!Error)
            return E_POINTER;
        HRESULT Status = Usable();
        *Error = Status;
        return Status;
    }

    STDMETHODIMP
    Cancel() override
    {
        return S_OK;
    }

    STDMETHODIMP
    Close() override
    {
        std::scoped_lock Lock(m_Lock);
        m_Closed = true;
        return S_OK;
    }

private:
    HRESULT
    Usable()
    {
        std::scoped_lock Lock(m_Lock);
        return m_Closed ? E_ILLEGAL_METHOD_CALL : S_OK;
    }

    std::mutex m_Lock;
    bool m_Assigned = false;
    bool m_Closed = false;
};

HRESULT
CompletedStrings(
    _Outptr_ wf::IAsyncOperation<wfc::IVectorView<HSTRING> *> **Result)
{
    using OPERATION = rt::AsyncOperation<wf::IAsyncOperation<wfc::IVectorView<HSTRING> *>>;

    if (!Result)
        return E_POINTER;
    *Result = nullptr;

    rt::ComPtr<wfc::IVectorView<HSTRING>> Empty;
    HRESULT Status = GlCreateStringView(GL_STRINGS(), Empty.Put());
    if (FAILED(Status))
        return Status;

    rt::ComPtr<OPERATION> Operation = rt::Make<OPERATION>();
    if (!Operation)
        return E_OUTOFMEMORY;
    Operation->Complete(Empty.Get());
    *Result = Operation.Detach();
    return S_OK;
}

/* State and members shared by the three generators */
class GeneratorBase
{
public:
    VOID
    Resolve(
        _In_ HSTRING Language,
        _In_ PCWSTR Supported)
    {
        ResolveSuggestionLanguage(Language, Supported, m_State, m_Resolved);
    }

    HRESULT
    Resolved(
        _Out_ HSTRING *Value)
    {
        return m_Resolved.CopyTo(Value);
    }

    HRESULT
    NotInstalled(
        _Out_ boolean *Value)
    {
        if (!Value)
            return E_POINTER;
        *Value = m_State == Availability::NotInstalled;
        return S_OK;
    }

private:
    Availability m_State = Availability::NotAvailable;
    rt::String m_Resolved;
};

class TextConversionGenerator final : public rt::Object<TextConversionGenerator, wdt::ITextConversionGenerator>
{
public:
    static const wchar_t *ClassName() { return L"Windows.Data.Text.TextConversionGenerator"; }

    explicit TextConversionGenerator(
        _In_ HSTRING Language) noexcept
    {
        m_Base.Resolve(Language, L"und;ja-JP;zh-Hans-CN;");
    }

    STDMETHODIMP
    get_ResolvedLanguage(
        _Out_ HSTRING *Value) override
    {
        return m_Base.Resolved(Value);
    }

    STDMETHODIMP
    get_LanguageAvailableButNotInstalled(
        _Out_ boolean *Value) override
    {
        return m_Base.NotInstalled(Value);
    }

    STDMETHODIMP
    GetCandidatesAsync(
        _In_ HSTRING Input,
        _Outptr_ wf::IAsyncOperation<wfc::IVectorView<HSTRING> *> **Result) override
    {
        return GetCandidatesWithMaxCountAsync(Input, DT_DEFAULT_CANDIDATES, Result);
    }

    STDMETHODIMP
    GetCandidatesWithMaxCountAsync(
        _In_ HSTRING Input,
        _In_ UINT32 MaxCandidates,
        _Outptr_ wf::IAsyncOperation<wfc::IVectorView<HSTRING> *> **Result) override
    {
        UNREFERENCED_PARAMETER(Input);
        UNREFERENCED_PARAMETER(MaxCandidates);
        return CompletedStrings(Result);
    }

private:
    GeneratorBase m_Base;
};

class TextPredictionGenerator final
    : public rt::Object<TextPredictionGenerator, wdt::ITextPredictionGenerator, wdt::ITextPredictionGenerator2>
{
public:
    static const wchar_t *ClassName() { return L"Windows.Data.Text.TextPredictionGenerator"; }

    explicit TextPredictionGenerator(
        _In_ HSTRING Language) noexcept
    {
        m_Base.Resolve(Language, L"und;ja-JP;zh-Hans-CN;");
    }

    STDMETHODIMP
    get_ResolvedLanguage(
        _Out_ HSTRING *Value) override
    {
        return m_Base.Resolved(Value);
    }

    STDMETHODIMP
    get_LanguageAvailableButNotInstalled(
        _Out_ boolean *Value) override
    {
        return m_Base.NotInstalled(Value);
    }

    STDMETHODIMP
    GetCandidatesAsync(
        _In_ HSTRING Input,
        _Outptr_ wf::IAsyncOperation<wfc::IVectorView<HSTRING> *> **Result) override
    {
        return GetCandidatesWithMaxCountAsync(Input, DT_DEFAULT_CANDIDATES, Result);
    }

    STDMETHODIMP
    GetCandidatesWithMaxCountAsync(
        _In_ HSTRING Input,
        _In_ UINT32 MaxCandidates,
        _Outptr_ wf::IAsyncOperation<wfc::IVectorView<HSTRING> *> **Result) override
    {
        auto Options = static_cast<wdt::TextPredictionOptions>(wdt::TextPredictionOptions_Predictions |
                                                               wdt::TextPredictionOptions_Corrections);
        return GetCandidatesWithParametersAsync(Input, MaxCandidates, Options, nullptr, Result);
    }

    STDMETHODIMP
    GetCandidatesWithParametersAsync(
        _In_ HSTRING Input,
        _In_ UINT32 MaxCandidates,
        _In_ wdt::TextPredictionOptions PredictionOptions,
        _In_opt_ wfc::IIterable<HSTRING> *PreviousStrings,
        _Outptr_ wf::IAsyncOperation<wfc::IVectorView<HSTRING> *> **Result) override
    {
        UNREFERENCED_PARAMETER(Input);
        UNREFERENCED_PARAMETER(MaxCandidates);
        UNREFERENCED_PARAMETER(PredictionOptions);

        /* The previous strings are read as Windows does, though nothing uses them without a dictionary */
        GL_STRINGS Previous;
        if (PreviousStrings)
        {
            HRESULT Status = GlReadStrings(PreviousStrings, Previous);
            if (FAILED(Status))
                return Status;
        }
        return CompletedStrings(Result);
    }

    STDMETHODIMP
    GetNextWordCandidatesAsync(
        _In_ UINT32 MaxCandidates,
        _In_opt_ wfc::IIterable<HSTRING> *PreviousStrings,
        _Outptr_ wf::IAsyncOperation<wfc::IVectorView<HSTRING> *> **Result) override
    {
        return GetCandidatesWithParametersAsync(nullptr, MaxCandidates, wdt::TextPredictionOptions_Predictions, PreviousStrings,
                                                Result);
    }

    STDMETHODIMP
    get_InputScope(
        _Out_ wutc::CoreTextInputScope *Value) override
    {
        if (!Value)
            return E_POINTER;
        *Value = m_InputScope;
        return S_OK;
    }

    STDMETHODIMP
    put_InputScope(
        _In_ wutc::CoreTextInputScope Value) override
    {
        m_InputScope = Value;
        return S_OK;
    }

private:
    GeneratorBase m_Base;
    wutc::CoreTextInputScope m_InputScope = wutc::CoreTextInputScope_Default;
};

class TextReverseConversionGenerator final
    : public rt::Object<TextReverseConversionGenerator, wdt::ITextReverseConversionGenerator, wdt::ITextReverseConversionGenerator2>
{
public:
    static const wchar_t *ClassName() { return L"Windows.Data.Text.TextReverseConversionGenerator"; }

    explicit TextReverseConversionGenerator(
        _In_ HSTRING Language) noexcept
    {
        m_Base.Resolve(Language, L"und;ja-JP;");
    }

    STDMETHODIMP
    get_ResolvedLanguage(
        _Out_ HSTRING *Value) override
    {
        return m_Base.Resolved(Value);
    }

    STDMETHODIMP
    get_LanguageAvailableButNotInstalled(
        _Out_ boolean *Value) override
    {
        return m_Base.NotInstalled(Value);
    }

    /* Without a dictionary there is no reading, so the result is a null string */
    STDMETHODIMP
    ConvertBackAsync(
        _In_ HSTRING Input,
        _Outptr_ wf::IAsyncOperation<HSTRING> **Result) override
    {
        UNREFERENCED_PARAMETER(Input);

        if (!Result)
            return E_POINTER;
        *Result = nullptr;
        return rt::MakeAs<wf::IAsyncOperation<HSTRING>>(new (std::nothrow) NullStringOperation(), Result);
    }

    STDMETHODIMP
    GetPhonemesAsync(
        _In_ HSTRING Input,
        _Outptr_ wf::IAsyncOperation<wfc::IVectorView<wdt::TextPhoneme *> *> **Result) override
    {
        using OPERATION = rt::AsyncOperation<wf::IAsyncOperation<wfc::IVectorView<wdt::TextPhoneme *> *>>;

        UNREFERENCED_PARAMETER(Input);

        if (!Result)
            return E_POINTER;
        *Result = nullptr;

        rt::ComPtr<wfc::IVectorView<wdt::TextPhoneme *>> Empty;
        HRESULT Status = DtCreateObjectView<wdt::TextPhoneme, wdt::ITextPhoneme>({}, Empty.Put());
        if (FAILED(Status))
            return Status;

        rt::ComPtr<OPERATION> Operation = rt::Make<OPERATION>();
        if (!Operation)
            return E_OUTOFMEMORY;
        Operation->Complete(Empty.Get());
        *Result = Operation.Detach();
        return S_OK;
    }

private:
    GeneratorBase m_Base;
};

template <class Generator, class Interface>
HRESULT
CreateGenerator(
    _In_ HSTRING Language,
    _Outptr_ Interface **Result)
{
    if (!Result)
        return E_POINTER;
    *Result = nullptr;
    return rt::MakeAs<Interface>(new (std::nothrow) Generator(Language), Result);
}

class TextConversionGeneratorFactory final
    : public rt::ActivationFactory<TextConversionGeneratorFactory, wdt::ITextConversionGeneratorFactory>
{
public:
    static const wchar_t *ClassName() { return L"Windows.Data.Text.TextConversionGenerator"; }

    STDMETHODIMP
    Create(
        _In_ HSTRING LanguageTag,
        _Outptr_ wdt::ITextConversionGenerator **Result) override
    {
        return CreateGenerator<TextConversionGenerator>(LanguageTag, Result);
    }
};

class TextPredictionGeneratorFactory final
    : public rt::ActivationFactory<TextPredictionGeneratorFactory, wdt::ITextPredictionGeneratorFactory>
{
public:
    static const wchar_t *ClassName() { return L"Windows.Data.Text.TextPredictionGenerator"; }

    STDMETHODIMP
    Create(
        _In_ HSTRING LanguageTag,
        _Outptr_ wdt::ITextPredictionGenerator **Result) override
    {
        return CreateGenerator<TextPredictionGenerator>(LanguageTag, Result);
    }
};

class TextReverseConversionGeneratorFactory final
    : public rt::ActivationFactory<TextReverseConversionGeneratorFactory, wdt::ITextReverseConversionGeneratorFactory>
{
public:
    static const wchar_t *ClassName() { return L"Windows.Data.Text.TextReverseConversionGenerator"; }

    STDMETHODIMP
    Create(
        _In_ HSTRING LanguageTag,
        _Outptr_ wdt::ITextReverseConversionGenerator **Result) override
    {
        return CreateGenerator<TextReverseConversionGenerator>(LanguageTag, Result);
    }
};

}

HRESULT
GlCreateTextConversionGeneratorFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<TextConversionGeneratorFactory>(Factory);
}

HRESULT
GlCreateTextPredictionGeneratorFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<TextPredictionGeneratorFactory>(Factory);
}

HRESULT
GlCreateTextReverseConversionGeneratorFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<TextReverseConversionGeneratorFactory>(Factory);
}
