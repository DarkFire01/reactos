/*
 * PROJECT:     ReactOS Web Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     JSON text parser
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.web.hpp"

#include <charconv>

namespace
{
    bool
    IsDigit(
        _In_ wchar_t Unit)
    {
        return Unit >= L'0' && Unit <= L'9';
    }

    int
    HexValue(
        _In_ wchar_t Unit)
    {
        if (IsDigit(Unit))
            return Unit - L'0';
        if (Unit >= L'a' && Unit <= L'f')
            return Unit - L'a' + 10;
        if (Unit >= L'A' && Unit <= L'F')
            return Unit - L'A' + 10;
        return -1;
    }
}

/* Only space, tab, carriage return and line feed count as white space */
void
JsonReader::SkipBlanks() noexcept
{
    while (!AtEnd())
    {
        const wchar_t Unit = m_Text[m_Next];
        if (Unit != L' ' && Unit != L'\t' && Unit != L'\r' && Unit != L'\n')
            break;
        m_Next++;
    }
}

/* The outermost value has to be the whole input apart from white space */
HRESULT
JsonReader::ExpectEnd(
    _In_ UINT32 Depth) noexcept
{
    if (Depth != 0)
        return S_OK;
    SkipBlanks();
    return AtEnd() ? S_OK : WEB_E_INVALID_JSON_STRING;
}

HRESULT
JsonReader::ReadWord(
    _In_ std::wstring_view Word) noexcept
{
    if (m_Text.size() - m_Next < Word.size() || m_Text.substr(m_Next, Word.size()) != Word)
        return WEB_E_INVALID_JSON_STRING;
    m_Next += Word.size();
    return S_OK;
}

/* Reads a quoted string starting at its opening quote; raw control characters are refused */
HRESULT
JsonReader::ReadString(
    _Out_ std::wstring &Text)
{
    Text.clear();
    m_Next++;

    for (;;)
    {
        if (AtEnd())
            return WEB_E_INVALID_JSON_STRING;

        wchar_t Unit = m_Text[m_Next];
        if (Unit == L'"')
        {
            m_Next++;
            return S_OK;
        }
        if (Unit < 0x20)
            return WEB_E_INVALID_JSON_STRING;

        if (Unit == L'\\')
        {
            if (++m_Next >= m_Text.size())
                return WEB_E_INVALID_JSON_STRING;

            switch (m_Text[m_Next])
            {
                case L'"': Unit = L'"'; break;
                case L'\\': Unit = L'\\'; break;
                case L'/': Unit = L'/'; break;
                case L'b': Unit = L'\b'; break;
                case L'f': Unit = L'\f'; break;
                case L'n': Unit = L'\n'; break;
                case L'r': Unit = L'\r'; break;
                case L't': Unit = L'\t'; break;
                case L'u':
                {
                    if (m_Next + 4 >= m_Text.size())
                        return WEB_E_INVALID_JSON_STRING;

                    unsigned int Code = 0;
                    for (size_t Index = 1; Index <= 4; Index++)
                    {
                        const int Digit = HexValue(m_Text[m_Next + Index]);
                        if (Digit < 0)
                            return WEB_E_INVALID_JSON_STRING;
                        Code = (Code << 4) | static_cast<unsigned int>(Digit);
                    }
                    Unit = static_cast<wchar_t>(Code);
                    m_Next += 4;
                    break;
                }
                default:
                    return WEB_E_INVALID_JSON_STRING;
            }
        }

        Text.push_back(Unit);
        m_Next++;
    }
}

/*
 * Checks the JSON number grammar, then converts the text. A result that overflows, or that
 * underflows to zero although a nonzero digit was written, is an invalid number.
 */
HRESULT
JsonReader::ReadNumber(
    _Out_ double *Value)
{
    const size_t Start = m_Next;
    bool NonZero = false;

    *Value = 0.0;
    if (m_Text[m_Next] == L'-')
        m_Next++;

    if (AtEnd() || !IsDigit(m_Text[m_Next]))
        return WEB_E_INVALID_JSON_STRING;
    if (m_Text[m_Next] == L'0')
    {
        m_Next++;
        if (!AtEnd() && IsDigit(m_Text[m_Next]))
            return WEB_E_INVALID_JSON_STRING;
    }
    else
    {
        NonZero = true;
        while (!AtEnd() && IsDigit(m_Text[m_Next]))
            m_Next++;
    }

    if (!AtEnd() && m_Text[m_Next] == L'.')
    {
        m_Next++;
        if (AtEnd() || !IsDigit(m_Text[m_Next]))
            return WEB_E_INVALID_JSON_STRING;
        while (!AtEnd() && IsDigit(m_Text[m_Next]))
        {
            if (m_Text[m_Next] != L'0')
                NonZero = true;
            m_Next++;
        }
    }

    if (!AtEnd() && (m_Text[m_Next] == L'e' || m_Text[m_Next] == L'E'))
    {
        m_Next++;
        if (!AtEnd() && (m_Text[m_Next] == L'+' || m_Text[m_Next] == L'-'))
            m_Next++;
        if (AtEnd() || !IsDigit(m_Text[m_Next]))
            return WEB_E_INVALID_JSON_STRING;
        while (!AtEnd() && IsDigit(m_Text[m_Next]))
            m_Next++;
    }

    /* The grammar above only lets ASCII through */
    std::string Narrow(m_Next - Start, '\0');
    for (size_t Index = 0; Index < Narrow.size(); Index++)
        Narrow[Index] = static_cast<char>(m_Text[Start + Index]);

    double Parsed = 0.0;
    const std::from_chars_result Result = std::from_chars(Narrow.data(), Narrow.data() + Narrow.size(), Parsed);
    if (Result.ec != std::errc() || (Parsed == 0.0 && NonZero))
        return WEB_E_INVALID_JSON_NUMBER;

    *Value = Parsed;
    return S_OK;
}

HRESULT
JsonReader::ReadValue(
    _In_ UINT32 Depth,
    _Inout_ JsonValue &Target)
{
    HRESULT Status;

    if (Depth >= JsonDepthLimit)
        return JsonTooDeep;

    SkipBlanks();
    if (AtEnd())
        return WEB_E_INVALID_JSON_STRING;

    const wchar_t Lead = m_Text[m_Next];
    switch (Lead)
    {
        case L'"':
        {
            std::wstring Text;
            Status = ReadString(Text);
            if (SUCCEEDED(Status))
                Status = Target.SetString(Text);
            break;
        }
        case L'{':
        {
            rt::ComPtr<JsonObject> Inner = JsonNew<JsonObject>();
            if (!Inner)
                return E_OUTOFMEMORY;
            Status = ReadObject(Depth + 1, *Inner);
            if (SUCCEEDED(Status))
                Target.SetObject(Inner.Get());
            break;
        }
        case L'[':
        {
            rt::ComPtr<JsonArray> Inner = JsonNew<JsonArray>();
            if (!Inner)
                return E_OUTOFMEMORY;
            Status = ReadArray(Depth + 1, *Inner);
            if (SUCCEEDED(Status))
                Target.SetArray(Inner.Get());
            break;
        }
        case L'n':
            Status = ReadWord(L"null");
            break;
        case L't':
            Status = ReadWord(L"true");
            if (SUCCEEDED(Status))
                Target.SetBoolean(true);
            break;
        case L'f':
            Status = ReadWord(L"false");
            if (SUCCEEDED(Status))
                Target.SetBoolean(false);
            break;
        default:
        {
            if (Lead != L'-' && !IsDigit(Lead))
                return WEB_E_INVALID_JSON_STRING;
            double Number;
            Status = ReadNumber(&Number);
            if (SUCCEEDED(Status))
                Target.SetNumber(Number);
            break;
        }
    }

    if (FAILED(Status))
        return Status;
    return ExpectEnd(Depth);
}

HRESULT
JsonReader::ReadArray(
    _In_ UINT32 Depth,
    _Inout_ JsonArray &Target)
{
    if (Depth >= JsonDepthLimit)
        return JsonTooDeep;

    SkipBlanks();
    if (AtEnd() || m_Text[m_Next] != L'[')
        return WEB_E_INVALID_JSON_STRING;
    m_Next++;
    SkipBlanks();
    if (AtEnd())
        return WEB_E_INVALID_JSON_STRING;

    wchar_t Next = m_Text[m_Next];
    while (Next != L']')
    {
        rt::ComPtr<JsonValue> Item = JsonNew<JsonValue>();
        if (!Item)
            return E_OUTOFMEMORY;

        HRESULT Status = ReadValue(Depth + 1, *Item);
        if (SUCCEEDED(Status))
            Status = Target.Append(Item.Get());
        if (FAILED(Status))
            return Status;

        SkipBlanks();
        Next = AtEnd() ? 0 : m_Text[m_Next];
        if (Next != L',')
            break;
        if (++m_Next >= m_Text.size())
            break;
    }

    if (Next != L']')
        return WEB_E_INVALID_JSON_STRING;
    m_Next++;
    return ExpectEnd(Depth);
}

HRESULT
JsonReader::ReadObject(
    _In_ UINT32 Depth,
    _Inout_ JsonObject &Target)
{
    if (Depth >= JsonDepthLimit)
        return JsonTooDeep;

    SkipBlanks();
    if (AtEnd() || m_Text[m_Next] != L'{')
        return WEB_E_INVALID_JSON_STRING;
    m_Next++;
    SkipBlanks();
    if (AtEnd())
        return WEB_E_INVALID_JSON_STRING;

    wchar_t Next = m_Text[m_Next];
    while (Next != L'}')
    {
        SkipBlanks();
        if (AtEnd() || m_Text[m_Next] != L'"')
            return WEB_E_INVALID_JSON_STRING;

        std::wstring Name;
        HRESULT Status = ReadString(Name);
        if (FAILED(Status))
            return Status;

        SkipBlanks();
        if (AtEnd() || m_Text[m_Next] != L':')
            return WEB_E_INVALID_JSON_STRING;
        m_Next++;

        rt::ComPtr<JsonValue> Item = JsonNew<JsonValue>();
        if (!Item)
            return E_OUTOFMEMORY;
        Status = ReadValue(Depth + 1, *Item);
        if (FAILED(Status))
            return Status;

        /* A repeated name keeps its first position and takes the last value */
        rt::String Key;
        bool Replaced;
        Status = Key.Set(Name);
        if (SUCCEEDED(Status))
            Status = Target.Put(Key.Get(), Item.Get(), &Replaced);
        if (FAILED(Status))
            return Status;

        SkipBlanks();
        Next = AtEnd() ? 0 : m_Text[m_Next];
        if (Next != L',')
            break;
        if (++m_Next >= m_Text.size())
            break;
    }

    if (Next != L'}')
        return WEB_E_INVALID_JSON_STRING;
    m_Next++;
    return ExpectEnd(Depth);
}
