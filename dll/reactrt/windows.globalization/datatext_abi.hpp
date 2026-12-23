/*
 * PROJECT:     ReactOS Windows.Globalization
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Data.Text and Windows.Globalization.Collation interfaces, laid out as the Windows SDK declares them
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include "abi.hpp"

namespace ABI::Windows::UI::Text::Core
{
#ifndef ____x_ABI_CWindows_CUI_CText_CCore_CCoreTextInputScope_ENUM_DEFINED__
#define ____x_ABI_CWindows_CUI_CText_CCore_CCoreTextInputScope_ENUM_DEFINED__
    enum CoreTextInputScope : INT32
    {
        CoreTextInputScope_Default = 0
    };
#endif
}

namespace ABI::Windows::Data::Text
{
    enum AlternateNormalizationFormat : INT32
    {
        AlternateNormalizationFormat_NotNormalized = 0,
        AlternateNormalizationFormat_Number = 1,
        AlternateNormalizationFormat_Currency = 3,
        AlternateNormalizationFormat_Date = 4,
        AlternateNormalizationFormat_Time = 5
    };

    enum TextPredictionOptions : UINT32
    {
        TextPredictionOptions_None = 0x0,
        TextPredictionOptions_Predictions = 0x1,
        TextPredictionOptions_Corrections = 0x2
    };

    enum UnicodeGeneralCategory : INT32
    {
        UnicodeGeneralCategory_UppercaseLetter = 0,
        UnicodeGeneralCategory_NotAssigned = 29
    };

    enum UnicodeNumericType : INT32
    {
        UnicodeNumericType_None = 0,
        UnicodeNumericType_Decimal = 1,
        UnicodeNumericType_Digit = 2,
        UnicodeNumericType_Numeric = 3
    };

    struct TextSegment
    {
        UINT32 StartPosition;
        UINT32 Length;
    };

    class AlternateWordForm;
    class SelectableWordSegment;
    class TextPhoneme;
    class WordSegment;

    struct IAlternateWordForm;
    struct ISelectableWordSegment;
    struct ITextPhoneme;
    struct IWordSegment;
}

namespace ABI::Windows::Globalization::Collation
{
    class CharacterGrouping;
    struct ICharacterGrouping;
}

namespace wdt = ABI::Windows::Data::Text;
namespace wgc = ABI::Windows::Globalization::Collation;
namespace wutc = ABI::Windows::UI::Text::Core;

/* Generic instances; the IIDs are the pinterface hashes the Windows SDK lists */
#define DT_ELEMENT(Class, Interface) wf::Internal::AggregateType<Class *, Interface *>

namespace ABI::Windows::Foundation::Collections
{
    template <>
    struct __declspec(uuid("aeb846b3-664b-545e-ab93-f5fc66d24e32")) __declspec(novtable) IIterator<wdt::WordSegment *>
        : IIterator_impl<DT_ELEMENT(wdt::WordSegment, wdt::IWordSegment)>
    {
    };

    template <>
    struct __declspec(uuid("d14dc94a-a311-5ddc-bf8b-d58795d87d6d")) __declspec(novtable) IIterable<wdt::WordSegment *>
        : IIterable_impl<DT_ELEMENT(wdt::WordSegment, wdt::IWordSegment)>
    {
    };

    template <>
    struct __declspec(uuid("c706749a-e11d-5e07-8534-2bd23ec210f9")) __declspec(novtable) IVectorView<wdt::WordSegment *>
        : IVectorView_impl<DT_ELEMENT(wdt::WordSegment, wdt::IWordSegment)>
    {
    };

    template <>
    struct __declspec(uuid("a5842459-147d-5a88-8f23-a3398afd8a85")) __declspec(novtable) IIterator<wdt::SelectableWordSegment *>
        : IIterator_impl<DT_ELEMENT(wdt::SelectableWordSegment, wdt::ISelectableWordSegment)>
    {
    };

    template <>
    struct __declspec(uuid("784b0cec-1348-5334-91e5-2e013294e211")) __declspec(novtable) IIterable<wdt::SelectableWordSegment *>
        : IIterable_impl<DT_ELEMENT(wdt::SelectableWordSegment, wdt::ISelectableWordSegment)>
    {
    };

    template <>
    struct __declspec(uuid("33f90a72-86f4-5027-b50a-6939a1f9d560")) __declspec(novtable) IVectorView<wdt::SelectableWordSegment *>
        : IVectorView_impl<DT_ELEMENT(wdt::SelectableWordSegment, wdt::ISelectableWordSegment)>
    {
    };

    template <>
    struct __declspec(uuid("7f463f8a-e08f-516e-b4b8-81b5417bfb58")) __declspec(novtable) IIterator<wdt::AlternateWordForm *>
        : IIterator_impl<DT_ELEMENT(wdt::AlternateWordForm, wdt::IAlternateWordForm)>
    {
    };

    template <>
    struct __declspec(uuid("ae838c29-60c1-5093-ae61-0ed22857db05")) __declspec(novtable) IIterable<wdt::AlternateWordForm *>
        : IIterable_impl<DT_ELEMENT(wdt::AlternateWordForm, wdt::IAlternateWordForm)>
    {
    };

    template <>
    struct __declspec(uuid("6b742ff2-746a-5545-a6ed-3bba453cf5d9")) __declspec(novtable) IVectorView<wdt::AlternateWordForm *>
        : IVectorView_impl<DT_ELEMENT(wdt::AlternateWordForm, wdt::IAlternateWordForm)>
    {
    };

    template <>
    struct __declspec(uuid("36426c36-b5c4-5d1b-a468-aff3b48b7c3a")) __declspec(novtable) IIterator<wdt::TextPhoneme *>
        : IIterator_impl<DT_ELEMENT(wdt::TextPhoneme, wdt::ITextPhoneme)>
    {
    };

    template <>
    struct __declspec(uuid("2017f561-8162-55f8-b056-656636935815")) __declspec(novtable) IIterable<wdt::TextPhoneme *>
        : IIterable_impl<DT_ELEMENT(wdt::TextPhoneme, wdt::ITextPhoneme)>
    {
    };

    template <>
    struct __declspec(uuid("cfc6e66d-5e2a-582d-8b6d-fbf71cf3d0eb")) __declspec(novtable) IVectorView<wdt::TextPhoneme *>
        : IVectorView_impl<DT_ELEMENT(wdt::TextPhoneme, wdt::ITextPhoneme)>
    {
    };

    template <>
    struct __declspec(uuid("57e89bbc-9220-5df2-844b-ddfe6605db5f")) __declspec(novtable) IIterator<wgc::CharacterGrouping *>
        : IIterator_impl<DT_ELEMENT(wgc::CharacterGrouping, wgc::ICharacterGrouping)>
    {
    };

    template <>
    struct __declspec(uuid("82e3abf0-06e3-5609-ba39-c51eb2f5fae6")) __declspec(novtable) IIterable<wgc::CharacterGrouping *>
        : IIterable_impl<DT_ELEMENT(wgc::CharacterGrouping, wgc::ICharacterGrouping)>
    {
    };

    template <>
    struct __declspec(uuid("f7cf5a4a-2b7a-5bc9-a0c4-9dce07ff61c9")) __declspec(novtable) IVectorView<wgc::CharacterGrouping *>
        : IVectorView_impl<DT_ELEMENT(wgc::CharacterGrouping, wgc::ICharacterGrouping)>
    {
    };
}

namespace ABI::Windows::Foundation
{
#ifndef ____FIAsyncOperationCompletedHandler_1_HSTRING_INTERFACE_DEFINED__
#define ____FIAsyncOperationCompletedHandler_1_HSTRING_INTERFACE_DEFINED__
    template <>
    struct __declspec(uuid("b79a741f-7fb5-50ae-9e99-911201ec3d41")) __declspec(novtable) IAsyncOperationCompletedHandler<HSTRING>
        : IAsyncOperationCompletedHandler_impl<HSTRING>
    {
    };
#endif

#ifndef ____FIAsyncOperation_1_HSTRING_INTERFACE_DEFINED__
#define ____FIAsyncOperation_1_HSTRING_INTERFACE_DEFINED__
    template <>
    struct __declspec(uuid("3e1fe603-f897-5263-b328-0806426b8a79")) __declspec(novtable) IAsyncOperation<HSTRING>
        : IAsyncOperation_impl<HSTRING>
    {
    };
#endif

#ifndef ____FIAsyncOperationCompletedHandler_1___FIVectorView_1_HSTRING_INTERFACE_DEFINED__
#define ____FIAsyncOperationCompletedHandler_1___FIVectorView_1_HSTRING_INTERFACE_DEFINED__
    template <>
    struct __declspec(uuid("7c7899be-5f2e-5bf3-ade5-ad98b772c7cd")) __declspec(novtable)
        IAsyncOperationCompletedHandler<Collections::IVectorView<HSTRING> *>
        : IAsyncOperationCompletedHandler_impl<Collections::IVectorView<HSTRING> *>
    {
    };
#endif

#ifndef ____FIAsyncOperation_1___FIVectorView_1_HSTRING_INTERFACE_DEFINED__
#define ____FIAsyncOperation_1___FIVectorView_1_HSTRING_INTERFACE_DEFINED__
    template <>
    struct __declspec(uuid("2f92b529-119b-575a-a419-3904b4e41af2")) __declspec(novtable)
        IAsyncOperation<Collections::IVectorView<HSTRING> *> : IAsyncOperation_impl<Collections::IVectorView<HSTRING> *>
    {
    };
#endif

    template <>
    struct __declspec(uuid("83e14307-0be1-5560-8bfc-291095cf6d30")) __declspec(novtable)
        IAsyncOperationCompletedHandler<Collections::IVectorView<wdt::TextPhoneme *> *>
        : IAsyncOperationCompletedHandler_impl<Collections::IVectorView<wdt::TextPhoneme *> *>
    {
    };

    template <>
    struct __declspec(uuid("6bc3019d-dd10-5510-b164-808c232b7d64")) __declspec(novtable)
        IAsyncOperation<Collections::IVectorView<wdt::TextPhoneme *> *>
        : IAsyncOperation_impl<Collections::IVectorView<wdt::TextPhoneme *> *>
    {
    };
}

namespace ABI::Windows::Data::Text
{
    struct __declspec(uuid("a5dd6357-bf2a-4c4f-a31f-29e71c6f8b35")) __declspec(novtable) IWordSegmentsTokenizingHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(wfc::IIterable<WordSegment *> *PrecedingWords, wfc::IIterable<WordSegment *> *Words) = 0;
    };

    struct __declspec(uuid("3a3dfc9c-aede-4dc7-9e6c-41c044bd3592")) __declspec(novtable) ISelectableWordSegmentsTokenizingHandler : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE Invoke(wfc::IIterable<SelectableWordSegment *> *PrecedingWords,
                                                 wfc::IIterable<SelectableWordSegment *> *Words) = 0;
    };

    struct __declspec(uuid("47396c1e-51b9-4207-9146-248e636a1d1d")) __declspec(novtable) IAlternateWordForm : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_SourceTextSegment(TextSegment *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_AlternateText(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_NormalizationFormat(AlternateNormalizationFormat *Value) = 0;
    };

    struct __declspec(uuid("916a4cb7-8aa7-4c78-b374-5dedb752e60b")) __declspec(novtable) ISelectableWordSegment : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Text(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SourceTextSegment(TextSegment *Value) = 0;
    };

    struct __declspec(uuid("f6dc31e7-4b13-45c5-8897-7d71269e085d")) __declspec(novtable) ISelectableWordsSegmenter : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ResolvedLanguage(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetTokenAt(HSTRING Text, UINT32 StartIndex, ISelectableWordSegment **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetTokens(HSTRING Text, wfc::IVectorView<SelectableWordSegment *> **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE Tokenize(HSTRING Text, UINT32 StartIndex, ISelectableWordSegmentsTokenizingHandler *Handler) = 0;
    };

    struct __declspec(uuid("8c7a7648-6057-4339-bc70-f210010a4150")) __declspec(novtable) ISelectableWordsSegmenterFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateWithLanguage(HSTRING Language, ISelectableWordsSegmenter **Result) = 0;
    };

    struct __declspec(uuid("03606a5e-2aa9-4ab6-af8b-a562b63a8992")) __declspec(novtable) ITextConversionGenerator : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ResolvedLanguage(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_LanguageAvailableButNotInstalled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetCandidatesAsync(HSTRING Input, wf::IAsyncOperation<wfc::IVectorView<HSTRING> *> **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetCandidatesWithMaxCountAsync(HSTRING Input, UINT32 MaxCandidates,
                                                                         wf::IAsyncOperation<wfc::IVectorView<HSTRING> *> **Result) = 0;
    };

    struct __declspec(uuid("fcaa3781-3083-49ab-be15-56dfbbb74d6f")) __declspec(novtable) ITextConversionGeneratorFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Create(HSTRING LanguageTag, ITextConversionGenerator **Result) = 0;
    };

    struct __declspec(uuid("9362a40a-9b7a-4569-94cf-d84f2f38cf9b")) __declspec(novtable) ITextPhoneme : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_DisplayText(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ReadingText(HSTRING *Value) = 0;
    };

    struct __declspec(uuid("5eacab07-abf1-4cb6-9d9e-326f2b468756")) __declspec(novtable) ITextPredictionGenerator : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ResolvedLanguage(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_LanguageAvailableButNotInstalled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetCandidatesAsync(HSTRING Input, wf::IAsyncOperation<wfc::IVectorView<HSTRING> *> **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetCandidatesWithMaxCountAsync(HSTRING Input, UINT32 MaxCandidates,
                                                                         wf::IAsyncOperation<wfc::IVectorView<HSTRING> *> **Result) = 0;
    };

    struct __declspec(uuid("b84723b8-2c77-486a-900a-a3453eedc15d")) __declspec(novtable) ITextPredictionGenerator2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetCandidatesWithParametersAsync(HSTRING Input, UINT32 MaxCandidates, TextPredictionOptions PredictionOptions,
                                                                           wfc::IIterable<HSTRING> *PreviousStrings,
                                                                           wf::IAsyncOperation<wfc::IVectorView<HSTRING> *> **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetNextWordCandidatesAsync(UINT32 MaxCandidates, wfc::IIterable<HSTRING> *PreviousStrings,
                                                                     wf::IAsyncOperation<wfc::IVectorView<HSTRING> *> **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_InputScope(wutc::CoreTextInputScope *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_InputScope(wutc::CoreTextInputScope Value) = 0;
    };

    struct __declspec(uuid("7257b416-8ba2-4751-9d30-9d85435653a2")) __declspec(novtable) ITextPredictionGeneratorFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Create(HSTRING LanguageTag, ITextPredictionGenerator **Result) = 0;
    };

    struct __declspec(uuid("51e7f514-9c51-4d86-ae1b-b498fbad8313")) __declspec(novtable) ITextReverseConversionGenerator : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ResolvedLanguage(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_LanguageAvailableButNotInstalled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE ConvertBackAsync(HSTRING Input, wf::IAsyncOperation<HSTRING> **Result) = 0;
    };

    struct __declspec(uuid("1aafd2ec-85d6-46fd-828a-3a4830fa6e18")) __declspec(novtable) ITextReverseConversionGenerator2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetPhonemesAsync(HSTRING Input, wf::IAsyncOperation<wfc::IVectorView<TextPhoneme *> *> **Result) = 0;
    };

    struct __declspec(uuid("63bed326-1fda-41f6-89d5-23ddea3c729a")) __declspec(novtable) ITextReverseConversionGeneratorFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Create(HSTRING LanguageTag, ITextReverseConversionGenerator **Result) = 0;
    };

    struct __declspec(uuid("97909e87-9291-4f91-b6c8-b6e359d7a7fb")) __declspec(novtable) IUnicodeCharactersStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetCodepointFromSurrogatePair(UINT32 HighSurrogate, UINT32 LowSurrogate, UINT32 *Codepoint) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetSurrogatePairFromCodepoint(UINT32 Codepoint, WCHAR *HighSurrogate, WCHAR *LowSurrogate) = 0;
        virtual HRESULT STDMETHODCALLTYPE IsHighSurrogate(UINT32 Codepoint, boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE IsLowSurrogate(UINT32 Codepoint, boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE IsSupplementary(UINT32 Codepoint, boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE IsNoncharacter(UINT32 Codepoint, boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE IsWhitespace(UINT32 Codepoint, boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE IsAlphabetic(UINT32 Codepoint, boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE IsCased(UINT32 Codepoint, boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE IsUppercase(UINT32 Codepoint, boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE IsLowercase(UINT32 Codepoint, boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE IsIdStart(UINT32 Codepoint, boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE IsIdContinue(UINT32 Codepoint, boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE IsGraphemeBase(UINT32 Codepoint, boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE IsGraphemeExtend(UINT32 Codepoint, boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetNumericType(UINT32 Codepoint, UnicodeNumericType *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetGeneralCategory(UINT32 Codepoint, UnicodeGeneralCategory *Value) = 0;
    };

    struct __declspec(uuid("d2d4ba6d-987c-4cc0-b6bd-d49a11b38f9a")) __declspec(novtable) IWordSegment : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Text(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SourceTextSegment(TextSegment *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_AlternateForms(wfc::IVectorView<AlternateWordForm *> **Value) = 0;
    };

    struct __declspec(uuid("86b4d4d1-b2fe-4e34-a81d-66640300454f")) __declspec(novtable) IWordsSegmenter : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ResolvedLanguage(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetTokenAt(HSTRING Text, UINT32 StartIndex, IWordSegment **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetTokens(HSTRING Text, wfc::IVectorView<WordSegment *> **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE Tokenize(HSTRING Text, UINT32 StartIndex, IWordSegmentsTokenizingHandler *Handler) = 0;
    };

    struct __declspec(uuid("e6977274-fc35-455c-8bfb-6d7f4653ca97")) __declspec(novtable) IWordsSegmenterFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateWithLanguage(HSTRING Language, IWordsSegmenter **Result) = 0;
    };
}

namespace ABI::Windows::Globalization::Collation
{
    struct __declspec(uuid("fae761bb-805d-4bb0-95bb-c1f7c3e8eb8e")) __declspec(novtable) ICharacterGrouping : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_First(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Label(HSTRING *Value) = 0;
    };

    struct __declspec(uuid("b8d20a75-d4cf-4055-80e5-ce169c226496")) __declspec(novtable) ICharacterGroupings : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Lookup(HSTRING Text, HSTRING *Result) = 0;
    };

    struct __declspec(uuid("99ea9fd9-886d-4401-9f98-69c82d4c2f78")) __declspec(novtable) ICharacterGroupingsFactory : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE Create(HSTRING Language, ICharacterGroupings **Result) = 0;
    };
}
