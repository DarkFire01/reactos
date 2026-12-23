/*
 * PROJECT:     ReactOS Windows.ApplicationModel
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Package display strings and logo from AppxManifest.xml
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "applicationmodel.hpp"
#include <shlwapi.h>
#include <xmllite.h>
#include <wchar.h>

namespace
{
    /* Longest resolved manifest string kept */
    const UINT32 ResolvedChars = 1024;

    /* Scale qualifiers tried, in order, when the logo file has none */
    const UINT32 LogoScales[] = { 100, 125, 150, 200, 400 };

    bool
    SameName(
        _In_reads_(Length) PCWSTR Name,
        _In_ UINT32 Length,
        _In_ std::wstring_view Expected)
    {
        return std::wstring_view(Name, Length) == Expected;
    }

    /* The member of Text a child element of Properties fills, if any */
    std::wstring *
    FieldFor(
        _In_ AmManifestText *Text,
        _In_reads_(Length) PCWSTR Name,
        _In_ UINT32 Length)
    {
        if (SameName(Name, Length, L"DisplayName"))
            return &Text->DisplayName;
        if (SameName(Name, Length, L"PublisherDisplayName"))
            return &Text->PublisherDisplayName;
        if (SameName(Name, Length, L"Description"))
            return &Text->Description;
        if (SameName(Name, Length, L"Logo"))
            return &Text->Logo;
        return nullptr;
    }

    bool
    FileExists(
        _In_ const std::wstring &Path)
    {
        const DWORD Attributes = GetFileAttributesW(Path.c_str());
        return Attributes != INVALID_FILE_ATTRIBUTES && !(Attributes & FILE_ATTRIBUTE_DIRECTORY);
    }
}

HRESULT
AmReadManifestText(
    _In_ const std::wstring &Folder,
    _Out_ AmManifestText *Text) noexcept
{
    rt::ComPtr<IStream> Stream;
    rt::ComPtr<IXmlReader> Reader;
    std::wstring *Field = nullptr;
    bool InProperties = false;
    XmlNodeType Node;
    HRESULT Status;

    try
    {
        *Text = AmManifestText();
        const std::wstring Path = Folder + L"\\AppxManifest.xml";

        Status = SHCreateStreamOnFileEx(Path.c_str(), STGM_READ | STGM_SHARE_DENY_WRITE, FILE_ATTRIBUTE_NORMAL, FALSE,
                                        nullptr, Stream.Put());
        if (SUCCEEDED(Status))
            Status = CreateXmlReader(__uuidof(IXmlReader), Reader.PutVoid(), nullptr);
        if (SUCCEEDED(Status))
            Status = Reader->SetProperty(XmlReaderProperty_DtdProcessing, DtdProcessing_Prohibit);
        if (SUCCEEDED(Status))
            Status = Reader->SetInput(Stream.Get());

        /* Package is at depth 0, Properties at 1 and the strings at 2 */
        while (SUCCEEDED(Status) && (Status = Reader->Read(&Node)) == S_OK)
        {
            PCWSTR Value;
            UINT32 Length;
            UINT32 Depth;

            Status = Reader->GetDepth(&Depth);
            if (FAILED(Status))
                break;

            if (Node == XmlNodeType_Element)
            {
                const bool Empty = Reader->IsEmptyElement() != FALSE;
                Status = Reader->GetLocalName(&Value, &Length);
                if (FAILED(Status))
                    break;
                if (Depth == 1 && !Empty && SameName(Value, Length, L"Properties"))
                    InProperties = true;
                else if (Depth == 2 && InProperties && !Empty)
                    Field = FieldFor(Text, Value, Length);
            }
            else if (Node == XmlNodeType_EndElement)
            {
                if (Depth == 1)
                    InProperties = false;
                else if (Depth == 2)
                    Field = nullptr;
            }
            else if ((Node == XmlNodeType_Text || Node == XmlNodeType_CDATA) && Field)
            {
                Status = Reader->GetValue(&Value, &Length);
                if (SUCCEEDED(Status))
                    Field->append(Value, Length);
            }
        }
        return FAILED(Status) ? Status : S_OK;
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
}

std::wstring
AmResolveManifestString(
    _In_ const std::wstring &Value,
    _In_ std::wstring_view FullName,
    _In_ std::wstring_view Name)
{
    static constexpr std::wstring_view Scheme = L"ms-resource:";
    std::wstring Reference;

    if (Value.size() < Scheme.size() || _wcsnicmp(Value.c_str(), Scheme.data(), Scheme.size()) != 0)
        return Value;

    /* Bare names live in the Resources map; an empty authority means this package */
    const std::wstring_view Rest = std::wstring_view(Value).substr(Scheme.size());
    if (Rest.starts_with(L"///"))
        Reference = std::wstring(Scheme) + L"//" + std::wstring(Name) + std::wstring(Rest.substr(2));
    else if (Rest.starts_with(L"//"))
        Reference = Value;
    else if (Rest.starts_with(L"/"))
        Reference = std::wstring(Scheme) + L"//" + std::wstring(Name) + std::wstring(Rest);
    else
        Reference = std::wstring(Scheme) + L"//" + std::wstring(Name) + L"/Resources/" + std::wstring(Rest);

    const std::wstring Source = L"@{" + std::wstring(FullName) + L"?" + Reference + L"}";
    std::wstring Resolved(ResolvedChars, L'\0');
    if (FAILED(SHLoadIndirectString(Source.c_str(), Resolved.data(), ResolvedChars, nullptr)))
        return Value;
    Resolved.resize(wcsnlen(Resolved.c_str(), Resolved.size()));
    return Resolved;
}

std::wstring
AmResolveLogoPath(
    _In_ const std::wstring &Folder,
    _In_ const std::wstring &Logo)
{
    if (Logo.empty())
        return Logo;

    std::wstring Path = Folder;
    if (!Path.empty() && Path.back() != L'\\')
        Path += L'\\';
    for (WCHAR Char : Logo)
        Path += (Char == L'/') ? L'\\' : Char;
    if (FileExists(Path))
        return Path;

    /* Packages usually ship only scale qualified variants of their logo */
    const size_t Dot = Path.find_last_of(L'.');
    const size_t Slash = Path.find_last_of(L'\\');
    if (Dot == std::wstring::npos || (Slash != std::wstring::npos && Dot < Slash))
        return Path;

    for (UINT32 Scale : LogoScales)
    {
        WCHAR Qualifier[16];
        _snwprintf(Qualifier, ARRAYSIZE(Qualifier), L".scale-%u", Scale);
        Qualifier[ARRAYSIZE(Qualifier) - 1] = UNICODE_NULL;

        std::wstring Candidate = Path.substr(0, Dot) + Qualifier + Path.substr(Dot);
        if (FileExists(Candidate))
            return Candidate;
    }
    return Path;
}
