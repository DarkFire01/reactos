/*
 * PROJECT:     ReactOS Windows.Globalization
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Globalization.Language
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.globalization.hpp"

#include <algorithm>

/* winlangdb.dll, delay loaded like the host does */
extern "C"
{
HRESULT WINAPI Bcp47GetLocalizedName(_In_opt_ HSTRING Tag, _Outptr_result_maybenull_ HSTRING *Result);
HRESULT WINAPI Bcp47GetNativeName(_In_opt_ HSTRING Tag, _Outptr_result_maybenull_ HSTRING *Result);
}

namespace
{
    /* Scripts written right to left */
    const PCWSTR RightToLeftScripts[] =
    {
        L"Adlm", L"Arab", L"Armi", L"Avst", L"Cprt", L"Hebr", L"Hung", L"Khar", L"Lydi", L"Mand",
        L"Mani", L"Mend", L"Narb", L"Nbat", L"Nkoo", L"Orkh", L"Palm", L"Phli", L"Phlp", L"Phnx",
        L"Prti", L"Rohg", L"Samr", L"Sarb", L"Sogd", L"Sogo", L"Syrc", L"Thaa", L"Yezi",
    };

    /* Scripts written in vertical lines that run left to right */
    const PCWSTR TopToBottomScripts[] = { L"Mong", L"Phag" };

    /**
     * @brief
     * A display property of a tag. The NLS name comes first; failing that, the name of
     * the neutral or bare language with the tag after it; failing that, the tag itself.
     */
    std::wstring
    LanguageProperty(
        _In_ const std::wstring &Tag,
        _In_ LCTYPE FullName,
        _In_ LCTYPE LanguageName)
    {
        std::wstring Plain = GlRemoveUnicodeExtension(Tag);
        std::wstring Value = GlLocaleString(Plain, FullName);
        std::wstring Fallback;

        if (Value.empty() && IsValidLocaleName(Plain.c_str()))
            Value = GlLocaleString(Plain, LanguageName);
        if (!Value.empty())
            return Value;

        Fallback = GlNeutralForm(Plain);
        if (!Fallback.empty())
            Value = GlLocaleString(Fallback, LanguageName);
        if (Value.empty())
        {
            GL_TAG Parsed;
            if (GlParseTag(Plain, Parsed) && !Parsed.Language.empty())
                Value = GlLocaleString(Parsed.Language.substr(0, Parsed.Language.find(L'-')), LanguageName);
        }
        if (!Value.empty())
            return Value + L" (" + Tag + L")";
        return Tag;
    }

    /* The canonical tag Language keeps; -u- keywords are sorted with lower case types */
    std::wstring
    CanonicalTag(
        _In_ std::wstring_view Text)
    {
        return GlNormalizeTag(Text);
    }

    class Language final : public rt::Object<Language, wg::ILanguage, wg::ILanguageExtensionSubtags, wg::ILanguage2, wg::ILanguage3>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Globalization.Language"; }

        explicit Language(
            _In_ std::wstring Tag) noexcept : m_Tag(std::move(Tag))
        {
        }

        STDMETHODIMP
        get_LanguageTag(
            _Out_ HSTRING *Value) override
        {
            return rt::MakeString(m_Tag, Value);
        }

        STDMETHODIMP
        get_DisplayName(
            _Out_ HSTRING *Value) override
        {
            return Property(Value, Bcp47GetLocalizedName, LOCALE_SLOCALIZEDDISPLAYNAME, LOCALE_SLOCALIZEDLANGUAGENAME);
        }

        STDMETHODIMP
        get_NativeName(
            _Out_ HSTRING *Value) override
        {
            return Property(Value, Bcp47GetNativeName, LOCALE_SNATIVEDISPLAYNAME, LOCALE_SNATIVELANGUAGENAME);
        }

        STDMETHODIMP
        get_Script(
            _Out_ HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            try
            {
                std::wstring Script = GlScriptOf(m_Tag);
                return rt::MakeString(Script.empty() ? std::wstring_view(L"Zyyy") : std::wstring_view(Script), Value);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        GetExtensionSubtags(
            _In_ HSTRING Singleton,
            _Outptr_ wfc::IVectorView<HSTRING> **Value) override
        {
            std::wstring_view Key = rt::View(Singleton);
            GL_STRINGS Items;
            GL_TAG Tag;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (Key.size() != 1)
                return GlOriginate(E_INVALIDARG, L"singleton");
            if (Key[0] != L't' && Key[0] != L'u' && Key[0] != L'x')
                return GlOriginate(E_INVALIDARG, L"singleton");

            try
            {
                if (GlParseTag(m_Tag, Tag))
                {
                    if (Key[0] == L'x')
                    {
                        if (!Tag.PrivateUse.empty())
                            Items.push_back(Tag.PrivateUse);
                    }
                    else
                    {
                        for (const auto &Extension : Tag.Extensions)
                        {
                            if (Extension.first != Key[0])
                                continue;
                            if (Key[0] == L't')
                                SplitTransform(Extension.second, Items);
                            else
                                SplitKeywords(Extension.second, Items);
                        }
                    }
                }
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return GlCreateStringView(Items, Value);
        }

        STDMETHODIMP
        get_LayoutDirection(
            _Out_ wg::LanguageLayoutDirection *Value) override
        {
            std::wstring Script;

            if (!Value)
                return E_POINTER;
            *Value = wg::LanguageLayoutDirection_Ltr;
            try
            {
                Script = GlScriptOf(m_Tag);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            for (PCWSTR Entry : RightToLeftScripts)
            {
                if (Script == Entry)
                {
                    *Value = wg::LanguageLayoutDirection_Rtl;
                    return S_OK;
                }
            }
            for (PCWSTR Entry : TopToBottomScripts)
            {
                if (Script == Entry)
                {
                    *Value = wg::LanguageLayoutDirection_TtbLtr;
                    return S_OK;
                }
            }
            return S_OK;
        }

        STDMETHODIMP
        get_AbbreviatedName(
            _Out_ HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            try
            {
                std::wstring Name = GlLocaleString(GlRemoveUnicodeExtension(m_Tag), LOCALE_SISO639LANGNAME2);
                for (WCHAR &Ch : Name)
                    Ch = (WCHAR)towupper(Ch);
                return rt::MakeString(Name, Value);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

    private:
        HRESULT
        Property(
            _Out_ HSTRING *Value,
            _In_ HRESULT (WINAPI *NameExport)(HSTRING, HSTRING *),
            _In_ LCTYPE FullName,
            _In_ LCTYPE LanguageName)
        {
            HSTRING Tag = nullptr;
            HRESULT hr;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;

            /* winlangdb owns language names, NLS is the fallback when it has none */
            hr = rt::MakeString(m_Tag, &Tag);
            if (SUCCEEDED(hr))
            {
                hr = NameExport(Tag, Value);
                WindowsDeleteString(Tag);
                if (SUCCEEDED(hr) && *Value)
                    return S_OK;
                *Value = nullptr;
            }
            try
            {
                return rt::MakeString(LanguageProperty(m_Tag, FullName, LanguageName), Value);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

        /* -t- fields start at each two character subtag */
        static
        VOID
        SplitTransform(
            _In_ const std::wstring &Body,
            _Inout_ GL_STRINGS &Items)
        {
            std::wstring Current;
            size_t Start = 0;

            for (;;)
            {
                size_t Dash = Body.find(L'-', Start);
                std::wstring Part = Body.substr(Start, Dash == std::wstring::npos ? std::wstring::npos : Dash - Start);

                if (Part.size() == 2 && !Current.empty())
                {
                    if (Current.size() >= 2)
                        Items.push_back(Current);
                    Current.clear();
                }
                if (!Current.empty())
                    Current += L'-';
                Current += Part;
                if (Dash == std::wstring::npos)
                    break;
                Start = Dash + 1;
            }
            if (Current.size() >= 2)
                Items.push_back(Current);
        }

        /* -u- keywords as key-type, or the key alone when it has no type */
        static
        VOID
        SplitKeywords(
            _In_ const std::wstring &Body,
            _Inout_ GL_STRINGS &Items)
        {
            size_t Start = 0;
            bool InKeyword = false;

            for (;;)
            {
                size_t Dash = Body.find(L'-', Start);
                std::wstring Part = Body.substr(Start, Dash == std::wstring::npos ? std::wstring::npos : Dash - Start);

                if (Part.size() == 2)
                {
                    Items.push_back(Part);
                    InKeyword = true;
                }
                else if (InKeyword)
                {
                    std::wstring &Last = Items.back();
                    Last += L'-';
                    Last += Part;
                }
                if (Dash == std::wstring::npos)
                    break;
                Start = Dash + 1;
            }
        }

        std::wstring m_Tag;
    };

    class LanguageFactory final
        : public rt::ActivationFactory<LanguageFactory, wg::ILanguageFactory, wg::ILanguageStatics, wg::ILanguageStatics2, wg::ILanguageStatics3>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Globalization.Language"; }

        STDMETHODIMP
        CreateLanguage(
            _In_ HSTRING LanguageTag,
            _Outptr_ wg::ILanguage **Result) override
        {
            std::wstring Tag;

            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            if (rt::HasEmbeddedNull(LanguageTag) || !GlIsWellFormedTag(rt::View(LanguageTag)))
                return GlOriginate(E_INVALIDARG, L"languageTag");
            try
            {
                Tag = CanonicalTag(rt::View(LanguageTag));
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return rt::MakeAs<wg::ILanguage>(new (std::nothrow) Language(std::move(Tag)), Result);
        }

        STDMETHODIMP
        IsWellFormed(
            _In_ HSTRING LanguageTag,
            _Out_ boolean *Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = !rt::HasEmbeddedNull(LanguageTag) && GlIsWellFormedTag(rt::View(LanguageTag));
            return S_OK;
        }

        /* The language of the active keyboard layout */
        STDMETHODIMP
        get_CurrentInputMethodLanguageTag(
            _Out_ HSTRING *Value) override
        {
            WCHAR Name[LOCALE_NAME_MAX_LENGTH];
            HKL Layout = GetKeyboardLayout(0);

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (!Layout || LCIDToLocaleName(MAKELCID(LOWORD((ULONG_PTR)Layout), SORT_DEFAULT), Name, ARRAYSIZE(Name), 0) <= 1)
                return E_NOTIMPL;
            try
            {
                return rt::MakeString(GlNormalizeTag(Name), Value);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

        /* Changing the input language needs the shell's input service; the call reports failure */
        STDMETHODIMP
        TrySetInputMethodLanguageTag(
            _In_ HSTRING LanguageTag,
            _Out_ boolean *Result) override
        {
            UNREFERENCED_PARAMETER(LanguageTag);
            if (!Result)
                return E_POINTER;
            *Result = FALSE;
            return S_OK;
        }

        STDMETHODIMP
        GetMuiCompatibleLanguageListFromLanguageTags(
            _In_ wfc::IIterable<HSTRING> *LanguageTags,
            _Outptr_ wfc::IVector<HSTRING> **Result) override
        {
            GL_STRINGS Tags;
            GL_STRINGS Forms;
            HRESULT Status;

            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            if (!LanguageTags)
                return E_POINTER;
            Status = GlReadStrings(LanguageTags, Tags);
            if (FAILED(Status))
                return Status;
            try
            {
                for (const std::wstring &Tag : Tags)
                {
                    std::wstring Form = GlMuiForm(Tag);
                    if (Form.empty())
                        continue;
                    if (std::find_if(Forms.begin(), Forms.end(), [&](const std::wstring &Have) { return GlEqualNoCase(Have, Form); }) == Forms.end())
                        Forms.push_back(std::move(Form));
                }
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return GlCreateStringVector(Forms, Result);
        }
    };
}

HRESULT
GlCreateLanguageFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<LanguageFactory>(Factory);
}
