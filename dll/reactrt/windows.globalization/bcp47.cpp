/*
 * PROJECT:     ReactOS Windows.Globalization
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     BCP 47 language tag parsing and normalization
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.globalization.hpp"

#include <algorithm>

/* bcp47langs.dll, delay loaded like the host does */
extern "C"
{
HRESULT WINAPI Bcp47Normalize(_In_opt_ HSTRING Tag, _Outptr_result_maybenull_ HSTRING *Result);
HRESULT WINAPI Bcp47IsWellFormed(_In_opt_ HSTRING Tag, _Out_ PBOOL Result);
HRESULT WINAPI Bcp47GetNeutralForm(_In_opt_ HSTRING Tag, _Outptr_result_maybenull_ HSTRING *Result);
HRESULT WINAPI Bcp47GetMuiForm(_In_opt_ HSTRING Tag, _Outptr_result_maybenull_ HSTRING *Result);
HRESULT WINAPI Bcp47GetIsoScriptCode(_In_opt_ HSTRING Tag, _Outptr_result_maybenull_ HSTRING *Result);
HRESULT WINAPI GetUserLanguages(_In_ WCHAR Delimiter, _Outptr_result_maybenull_ HSTRING *Result);
}

/* Runs a bcp47langs tag export, empty on failure */
static
std::wstring
TagExport(
    _In_ HRESULT (WINAPI *Export)(HSTRING, HSTRING *),
    _In_ std::wstring_view Text)
{
    HSTRING Input = nullptr, Output = nullptr;
    std::wstring Result;

    if (FAILED(WindowsCreateString(Text.data(), (UINT32)Text.size(), &Input)))
        return Result;
    if (SUCCEEDED(Export(Input, &Output)) && Output)
    {
        UINT32 Length = 0;
        PCWSTR Raw = WindowsGetStringRawBuffer(Output, &Length);

        Result.assign(Raw, Length);
        WindowsDeleteString(Output);
    }
    WindowsDeleteString(Input);
    return Result;
}

namespace
{
    struct TagAlias
    {
        PCWSTR Tag;
        PCWSTR Preferred;
    };

    /* RFC 5646 grandfathered tags; a null Preferred keeps the tag as written */
    const TagAlias GrandfatheredTags[] =
    {
        { L"art-lojban", L"jbo" },
        { L"cel-gaulish", nullptr },
        { L"en-GB-oed", L"en-GB-oxendict" },
        { L"i-ami", L"ami" },
        { L"i-bnn", L"bnn" },
        { L"i-default", nullptr },
        { L"i-enochian", nullptr },
        { L"i-hak", L"hak" },
        { L"i-klingon", L"tlh" },
        { L"i-lux", L"lb" },
        { L"i-mingo", nullptr },
        { L"i-navajo", L"nv" },
        { L"i-pwn", L"pwn" },
        { L"i-tao", L"tao" },
        { L"i-tay", L"tay" },
        { L"i-tsu", L"tsu" },
        { L"no-bok", L"nb" },
        { L"no-nyn", L"nn" },
        { L"sgn-BE-FR", L"sfb" },
        { L"sgn-BE-NL", L"vgt" },
        { L"sgn-CH-DE", L"sgg" },
        { L"zh-guoyu", L"cmn" },
        { L"zh-hakka", L"hak" },
        { L"zh-min", nullptr },
        { L"zh-min-nan", L"nan" },
        { L"zh-xiang", L"hsn" },
    };

    bool IsAlpha(WCHAR Ch) { return (Ch >= L'a' && Ch <= L'z') || (Ch >= L'A' && Ch <= L'Z'); }
    bool IsDigit(WCHAR Ch) { return Ch >= L'0' && Ch <= L'9'; }

    WCHAR
    ToLower(
        _In_ WCHAR Ch)
    {
        return (Ch >= L'A' && Ch <= L'Z') ? (WCHAR)(Ch + 32) : Ch;
    }

    WCHAR
    ToUpper(
        _In_ WCHAR Ch)
    {
        return (Ch >= L'a' && Ch <= L'z') ? (WCHAR)(Ch - 32) : Ch;
    }

    bool
    AllOf(
        _In_ std::wstring_view Text,
        _In_ bool (*Test)(WCHAR))
    {
        for (WCHAR Ch : Text)
        {
            if (!Test(Ch))
                return false;
        }
        return true;
    }

    bool IsAlnum(WCHAR Ch) { return IsAlpha(Ch) || IsDigit(Ch); }

    std::wstring
    Lower(
        _In_ std::wstring_view Text)
    {
        std::wstring Result(Text);
        for (WCHAR &Ch : Result)
            Ch = ToLower(Ch);
        return Result;
    }

    std::wstring
    Upper(
        _In_ std::wstring_view Text)
    {
        std::wstring Result(Text);
        for (WCHAR &Ch : Result)
            Ch = ToUpper(Ch);
        return Result;
    }

    std::wstring
    Title(
        _In_ std::wstring_view Text)
    {
        std::wstring Result = Lower(Text);
        if (!Result.empty())
            Result[0] = ToUpper(Result[0]);
        return Result;
    }

    GL_STRINGS
    SplitSubtags(
        _In_ std::wstring_view Text)
    {
        GL_STRINGS Parts;
        size_t Start = 0;

        for (;;)
        {
            size_t Dash = Text.find(L'-', Start);
            Parts.emplace_back(Text.substr(Start, Dash == std::wstring_view::npos ? std::wstring_view::npos : Dash - Start));
            if (Dash == std::wstring_view::npos)
                break;
            Start = Dash + 1;
        }
        return Parts;
    }

    const TagAlias *
    FindGrandfathered(
        _In_ std::wstring_view Text)
    {
        for (const TagAlias &Alias : GrandfatheredTags)
        {
            if (GlEqualNoCase(Alias.Tag, Text))
                return &Alias;
        }
        return nullptr;
    }

    bool
    IsVariant(
        _In_ const std::wstring &Part)
    {
        if (!AllOf(Part, IsAlnum))
            return false;
        if (Part.size() >= 5 && Part.size() <= 8)
            return true;
        return Part.size() == 4 && IsDigit(Part[0]);
    }

    std::wstring
    Join(
        _In_ const GL_TAG &Tag)
    {
        std::wstring Result = Tag.Language;

        auto Add = [&](const std::wstring &Part)
        {
            if (!Result.empty())
                Result += L'-';
            Result += Part;
        };
        if (!Tag.Script.empty())
            Add(Tag.Script);
        if (!Tag.Region.empty())
            Add(Tag.Region);
        for (const std::wstring &Variant : Tag.Variants)
            Add(Variant);
        for (const auto &Extension : Tag.Extensions)
            Add(std::wstring(1, Extension.first) + L'-' + Extension.second);
        if (!Tag.PrivateUse.empty())
            Add(L"x-" + Tag.PrivateUse);
        return Result;
    }

    /* Splits a -u- extension into its leading attributes and key/type pairs */
    void
    SplitUnicode(
        _In_ const std::wstring &Body,
        _Out_ GL_STRINGS &Attributes,
        _Out_ std::vector<std::pair<std::wstring, std::wstring>> &Keywords)
    {
        Attributes.clear();
        Keywords.clear();
        for (const std::wstring &Part : SplitSubtags(Body))
        {
            if (Part.size() == 2)
                Keywords.emplace_back(Part, std::wstring());
            else if (Keywords.empty())
                Attributes.push_back(Part);
            else if (Keywords.back().second.empty())
                Keywords.back().second = Part;
            else
                Keywords.back().second += L'-' + Part;
        }
    }

    std::wstring
    JoinUnicode(
        _In_ const GL_STRINGS &Attributes,
        _In_ const std::vector<std::pair<std::wstring, std::wstring>> &Keywords)
    {
        std::wstring Result;

        for (const std::wstring &Attribute : Attributes)
        {
            if (!Result.empty())
                Result += L'-';
            Result += Attribute;
        }
        for (const auto &Keyword : Keywords)
        {
            if (!Result.empty())
                Result += L'-';
            Result += Keyword.first;
            if (!Keyword.second.empty())
                Result += L'-' + Keyword.second;
        }
        return Result;
    }

    VOID
    RegistryMultiString(
        _In_ HKEY Root,
        _In_ PCWSTR Path,
        _In_ PCWSTR Name,
        _Out_ GL_STRINGS &Items)
    {
        DWORD Size = 0;
        DWORD Type = 0;

        Items.clear();
        if (RegGetValueW(Root, Path, Name, RRF_RT_REG_MULTI_SZ, &Type, nullptr, &Size) != ERROR_SUCCESS || Size < sizeof(WCHAR))
            return;

        std::wstring Buffer(Size / sizeof(WCHAR), L'\0');
        if (RegGetValueW(Root, Path, Name, RRF_RT_REG_MULTI_SZ, &Type, Buffer.data(), &Size) != ERROR_SUCCESS)
            return;

        for (size_t Start = 0; Start < Buffer.size() && Buffer[Start];)
        {
            size_t End = Buffer.find(L'\0', Start);
            if (End == std::wstring::npos)
                End = Buffer.size();
            Items.emplace_back(Buffer, Start, End - Start);
            Start = End + 1;
        }
    }
}

/**
 * @brief
 * Splits a language tag into its RFC 5646 subtags, checking that it is well formed.
 */
bool
GlParseTag(
    _In_ std::wstring_view Text,
    _Out_ GL_TAG &Tag)
{
    GL_STRINGS Parts;
    size_t Index = 0;

    Tag = GL_TAG();
    if (Text.size() < 1 || Text.size() > 84)
        return false;
    for (WCHAR Ch : Text)
    {
        if (!IsAlnum(Ch) && Ch != L'-')
            return false;
    }

    if (const TagAlias *Alias = FindGrandfathered(Text))
    {
        Tag.Grandfathered = true;
        Tag.Language = Alias->Tag;
        return true;
    }

    Parts = SplitSubtags(Text);
    for (const std::wstring &Part : Parts)
    {
        if (Part.empty() || Part.size() > 8)
            return false;
    }

    /* A tag made only of private use subtags */
    if (Parts[0].size() == 1 && ToLower(Parts[0][0]) == L'x')
    {
        if (Parts.size() < 2)
            return false;
        for (Index = 1; Index < Parts.size(); Index++)
        {
            if (!Tag.PrivateUse.empty())
                Tag.PrivateUse += L'-';
            Tag.PrivateUse += Lower(Parts[Index]);
        }
        return true;
    }

    if (!AllOf(Parts[0], IsAlpha) || Parts[0].size() < 2)
        return false;
    Tag.Language = Lower(Parts[0]);
    Index = 1;

    /* Up to three extended language subtags after a two or three letter language */
    if (Parts[0].size() <= 3)
    {
        int Extended = 0;
        while (Index < Parts.size() && Extended < 3 && Parts[Index].size() == 3 && AllOf(Parts[Index], IsAlpha))
        {
            Tag.Language += L'-' + Lower(Parts[Index]);
            Index++;
            Extended++;
        }
    }

    if (Index < Parts.size() && Parts[Index].size() == 4 && AllOf(Parts[Index], IsAlpha))
        Tag.Script = Title(Parts[Index++]);

    if (Index < Parts.size())
    {
        const std::wstring &Part = Parts[Index];
        if ((Part.size() == 2 && AllOf(Part, IsAlpha)) || (Part.size() == 3 && AllOf(Part, IsDigit)))
        {
            Tag.Region = Upper(Part);
            Index++;
        }
    }

    while (Index < Parts.size() && IsVariant(Parts[Index]))
    {
        std::wstring Variant = Lower(Parts[Index++]);
        if (std::find(Tag.Variants.begin(), Tag.Variants.end(), Variant) != Tag.Variants.end())
            return false;
        Tag.Variants.push_back(std::move(Variant));
    }

    while (Index < Parts.size() && Parts[Index].size() == 1)
    {
        WCHAR Singleton = ToLower(Parts[Index][0]);
        std::wstring Body;

        if (Singleton == L'x')
            break;
        if (!IsAlnum(Singleton))
            return false;
        for (const auto &Existing : Tag.Extensions)
        {
            if (Existing.first == Singleton)
                return false;
        }
        Index++;
        while (Index < Parts.size() && Parts[Index].size() >= 2)
        {
            if (!Body.empty())
                Body += L'-';
            Body += Lower(Parts[Index++]);
        }
        if (Body.empty())
            return false;
        Tag.Extensions.emplace_back(Singleton, std::move(Body));
    }

    if (Index < Parts.size() && Parts[Index].size() == 1 && ToLower(Parts[Index][0]) == L'x')
    {
        Index++;
        if (Index == Parts.size())
            return false;
        while (Index < Parts.size())
        {
            if (!Tag.PrivateUse.empty())
                Tag.PrivateUse += L'-';
            Tag.PrivateUse += Lower(Parts[Index++]);
        }
    }

    return Index == Parts.size();
}

bool
GlIsWellFormedTag(
    _In_ std::wstring_view Text)
{
    HSTRING Input = nullptr;
    BOOL WellFormed = FALSE;

    if (FAILED(WindowsCreateString(Text.data(), (UINT32)Text.size(), &Input)))
        return false;
    if (FAILED(Bcp47IsWellFormed(Input, &WellFormed)))
        WellFormed = FALSE;
    WindowsDeleteString(Input);
    return WellFormed != FALSE;
}

/* Canonical form from Bcp47Normalize, empty when the tag is not well formed */
std::wstring
GlNormalizeTag(
    _In_ std::wstring_view Text)
{
    return TagExport(Bcp47Normalize, Text);
}

std::wstring
GlUnicodeKeyword(
    _In_ std::wstring_view Text,
    _In_ std::wstring_view Key)
{
    GL_TAG Tag;

    if (!GlParseTag(Text, Tag))
        return std::wstring();
    for (const auto &Extension : Tag.Extensions)
    {
        if (Extension.first != L'u')
            continue;

        GL_STRINGS Attributes;
        std::vector<std::pair<std::wstring, std::wstring>> Keywords;
        SplitUnicode(Extension.second, Attributes, Keywords);
        for (const auto &Keyword : Keywords)
        {
            if (Keyword.first == Key)
                return Keyword.second;
        }
    }
    return std::wstring();
}

std::wstring
GlRemoveUnicodeExtension(
    _In_ std::wstring_view Text)
{
    return GlReplaceUnicodeExtension(Text, {});
}

std::wstring
GlReplaceUnicodeExtension(
    _In_ std::wstring_view Text,
    _In_ const std::vector<std::pair<std::wstring, std::wstring>> &Keywords)
{
    GL_TAG Tag;
    std::wstring Body;

    if (!GlParseTag(Text, Tag) || Tag.Grandfathered)
        return std::wstring(Text);

    Tag.Extensions.erase(std::remove_if(Tag.Extensions.begin(), Tag.Extensions.end(),
                                        [](const auto &Extension) { return Extension.first == L'u'; }),
                         Tag.Extensions.end());
    Body = JoinUnicode({}, Keywords);
    if (!Body.empty())
    {
        Tag.Extensions.emplace_back(L'u', Body);
        std::stable_sort(Tag.Extensions.begin(), Tag.Extensions.end(),
                         [](const auto &Left, const auto &Right) { return Left.first < Right.first; });
    }
    return Join(Tag);
}

/* Language and script only, the neutral locale a tag belongs to */
std::wstring
GlNeutralForm(
    _In_ std::wstring_view Text)
{
    return TagExport(Bcp47GetNeutralForm, Text);
}

/* The language-region form MUI resources are named by */
std::wstring
GlMuiForm(
    _In_ std::wstring_view Text)
{
    return TagExport(Bcp47GetMuiForm, Text);
}

/* The script subtag, or the script the language is written in by default */
std::wstring
GlScriptOf(
    _In_ std::wstring_view Text)
{
    return TagExport(Bcp47GetIsoScriptCode, Text);
}

/**
 * @brief
 * The user language profile from HKCU\\Control Panel\\International\\User Profile,
 * else the user's UI language.
 */
GL_STRINGS
GlUserLanguages(VOID)
{
    GL_STRINGS Raw;
    GL_STRINGS Result;
    HSTRING List = nullptr;

    if (SUCCEEDED(GetUserLanguages(L';', &List)) && List)
    {
        std::wstring_view Text = WindowsGetStringRawBuffer(List, nullptr);

        while (!Text.empty())
        {
            size_t Stop = Text.find(L';');

            if (Stop)
                Raw.emplace_back(Text.substr(0, Stop));
            if (Stop == std::wstring_view::npos)
                break;
            Text.remove_prefix(Stop + 1);
        }
        WindowsDeleteString(List);
    }
    else
    {
        RegistryMultiString(HKEY_CURRENT_USER, L"Control Panel\\International\\User Profile", L"Languages", Raw);
    }
    for (const std::wstring &Item : Raw)
    {
        std::wstring Normal = GlNormalizeTag(Item);
        if (Normal.empty())
            continue;
        if (std::find_if(Result.begin(), Result.end(), [&](const std::wstring &Have) { return GlEqualNoCase(Have, Normal); }) == Result.end())
            Result.push_back(std::move(Normal));
    }

    if (Result.empty())
    {
        WCHAR Name[LOCALE_NAME_MAX_LENGTH];

        if (LCIDToLocaleName(MAKELCID(GetUserDefaultUILanguage(), SORT_DEFAULT), Name, ARRAYSIZE(Name), 0) > 1 ||
            GetUserDefaultLocaleName(Name, ARRAYSIZE(Name)) > 1)
        {
            Result.push_back(GlNormalizeTag(Name));
        }
        if (Result.empty() || Result[0].empty())
            Result.assign(1, L"en-US");
    }
    return Result;
}
