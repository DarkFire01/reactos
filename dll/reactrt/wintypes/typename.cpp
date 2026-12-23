/*
 * PROJECT:     ReactOS Windows Runtime Types
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Splitting parameterized type names into their parts
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wintypes.hpp"

#include <vector>

namespace
{
    constexpr size_t WtMaxTypeName = 512;

    bool
    IsSpace(
        _In_ WCHAR Char)
    {
        return Char == L' ' || Char == L'\t' || Char == L'\n' || Char == L'\f' || Char == L'\r';
    }

    /*
     * Type := Name | Name '`' Digit '<' Type (',' Type)* '>'
     * Parts come out in prefix order, generic names keeping their "`N" suffix.
     */
    class TypeNameParser
    {
    public:
        TypeNameParser(
            _In_ PCWSTR Text) : m_Next(Text)
        {
        }

        HRESULT
        Parse()
        {
            HRESULT hr = ParseType();
            if (FAILED(hr))
                return hr;

            SkipSpace();
            return *m_Next ? RO_E_METADATA_INVALID_TYPE_FORMAT : S_OK;
        }

        std::vector<std::wstring> &Parts() { return m_Parts; }

    private:
        void
        SkipSpace()
        {
            while (IsSpace(*m_Next))
                m_Next++;
        }

        bool
        Expect(
            _In_ WCHAR Char)
        {
            SkipSpace();
            if (*m_Next != Char)
                return false;
            m_Next++;
            return true;
        }

        HRESULT
        ParseName(
            _Out_ UINT &Arity)
        {
            PCWSTR Start = m_Next;
            Arity = 0;

            while (*m_Next && *m_Next != L',' && *m_Next != L'<' && *m_Next != L'>' && !IsSpace(*m_Next))
            {
                if (*m_Next++ != L'`')
                    continue;

                /* The arity is one digit and ends the name */
                if (m_Next - Start < 2 || *m_Next < L'1' || *m_Next > L'9')
                    return RO_E_METADATA_INVALID_TYPE_FORMAT;
                Arity = *m_Next++ - L'0';
                break;
            }

            if (m_Next == Start)
                return RO_E_METADATA_INVALID_TYPE_FORMAT;

            m_Parts.emplace_back(Start, m_Next);
            return S_OK;
        }

        HRESULT
        ParseType()
        {
            UINT Arity;
            HRESULT hr = ParseName(Arity);
            if (FAILED(hr) || !Arity)
                return hr;

            if (!Expect(L'<'))
                return RO_E_METADATA_INVALID_TYPE_FORMAT;

            for (UINT Index = 0; Index < Arity; Index++)
            {
                SkipSpace();
                hr = ParseType();
                if (FAILED(hr))
                    return hr;
                if (!Expect(Index + 1 < Arity ? L',' : L'>'))
                    return RO_E_METADATA_INVALID_TYPE_FORMAT;
            }
            return S_OK;
        }

        PCWSTR m_Next;
        std::vector<std::wstring> m_Parts;
    };
}

HRESULT
WINAPI
RoParseTypeName(
    _In_ HSTRING typeName,
    _Out_ DWORD *partsCount,
    _Outptr_result_buffer_(*partsCount) HSTRING **typeNameParts)
{
    *typeNameParts = nullptr;
    *partsCount = 0;

    if (WindowsIsStringEmpty(typeName) || rt::HasEmbeddedNull(typeName))
        return E_INVALIDARG;

    /* Names that do not fit the longest metadata name cannot be found */
    if (WindowsGetStringLen(typeName) >= WtMaxTypeName)
        return RO_E_METADATA_NAME_NOT_FOUND;

    try
    {
        TypeNameParser Parser(WindowsGetStringRawBuffer(typeName, nullptr));
        HRESULT hr = Parser.Parse();
        if (FAILED(hr))
            return hr;

        return WtCopyStrings(Parser.Parts(), partsCount, typeNameParts);
    }
    catch (const std::bad_alloc &)
    {
        return E_OUTOFMEMORY;
    }
}
