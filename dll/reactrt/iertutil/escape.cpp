/*
 * PROJECT:     ReactOS Internet Runtime Utilities
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Percent encoding of URI components and form fields
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "iertutil.hpp"

namespace
{
    const wchar_t HexDigits[] = L"0123456789ABCDEF";

    int
    HexValue(
        _In_ wchar_t Ch)
    {
        if (Ch >= L'0' && Ch <= L'9')
            return Ch - L'0';
        if (Ch >= L'A' && Ch <= L'F')
            return Ch - L'A' + 10;
        if (Ch >= L'a' && Ch <= L'f')
            return Ch - L'a' + 10;
        return -1;
    }

    /* The byte of a %XX at Position, or -1 when there is none */
    int
    EscapedByte(
        _In_ std::wstring_view Text,
        _In_ size_t Position)
    {
        if (Text[Position] != L'%' || Position + 2 >= Text.size())
            return -1;
        const int High = HexValue(Text[Position + 1]);
        const int Low = HexValue(Text[Position + 2]);
        if (High < 0 || Low < 0)
            return -1;
        return (High << 4) | Low;
    }

    bool
    IsUnreserved(
        _In_ wchar_t Ch)
    {
        return (Ch >= L'A' && Ch <= L'Z') || (Ch >= L'a' && Ch <= L'z') || (Ch >= L'0' && Ch <= L'9') ||
               Ch == L'-' || Ch == L'.' || Ch == L'_' || Ch == L'~';
    }

    void
    AppendEscaped(
        _Inout_ std::wstring &Out,
        _In_ unsigned Byte)
    {
        Out += L'%';
        Out += HexDigits[(Byte >> 4) & 0xF];
        Out += HexDigits[Byte & 0xF];
    }

    void
    AppendCodePoint(
        _Inout_ std::wstring &Out,
        _In_ char32_t CodePoint)
    {
        if (CodePoint >= 0x10000)
        {
            CodePoint -= 0x10000;
            Out += static_cast<wchar_t>(0xD800 + (CodePoint >> 10));
            Out += static_cast<wchar_t>(0xDC00 + (CodePoint & 0x3FF));
        }
        else
        {
            Out += static_cast<wchar_t>(CodePoint);
        }
    }

    bool IsTrail(unsigned char Byte) { return (Byte & 0xC0) == 0x80; }

    /*
     * Decodes UTF-8. Lenient mode puts one U+FFFD in place of each run of bytes that cannot start or
     * finish a character; a second byte outside the range its lead allows is dropped with the lead.
     * Strict mode fails on the first such run instead.
     */
    bool
    DecodeUtf8(
        _In_ const std::string &Bytes,
        _In_ bool Strict,
        _Inout_ std::wstring &Out)
    {
        size_t Position = 0;

        while (Position < Bytes.size())
        {
            const unsigned char Lead = static_cast<unsigned char>(Bytes[Position]);
            size_t Needed;
            unsigned char Low = 0x80, High = 0xBF;
            char32_t CodePoint;

            if (Lead < 0x80)
            {
                Out += static_cast<wchar_t>(Lead);
                Position++;
                continue;
            }

            if (Lead >= 0xC2 && Lead <= 0xDF)
            {
                Needed = 1;
                CodePoint = Lead & 0x1F;
            }
            else if (Lead >= 0xE0 && Lead <= 0xEF)
            {
                Needed = 2;
                CodePoint = Lead & 0x0F;
                if (Lead == 0xE0)
                    Low = 0xA0;
                else if (Lead == 0xED)
                    High = 0x9F;
            }
            else if (Lead >= 0xF0 && Lead <= 0xF4)
            {
                Needed = 3;
                CodePoint = Lead & 0x07;
                if (Lead == 0xF0)
                    Low = 0x90;
                else if (Lead == 0xF4)
                    High = 0x8F;
            }
            else
            {
                if (Strict)
                    return false;
                Out += L'\xFFFD';
                Position++;
                continue;
            }

            size_t Taken = 1;
            bool Valid = true;
            while (Taken <= Needed)
            {
                if (Position + Taken >= Bytes.size())
                {
                    Valid = false;
                    break;
                }
                const unsigned char Trail = static_cast<unsigned char>(Bytes[Position + Taken]);
                if (!IsTrail(Trail))
                {
                    Valid = false;
                    break;
                }
                if (Taken == 1 && (Trail < Low || Trail > High))
                {
                    Taken++;
                    Valid = false;
                    break;
                }
                CodePoint = (CodePoint << 6) | (Trail & 0x3F);
                Taken++;
            }

            if (!Valid)
            {
                if (Strict)
                    return false;
                Out += L'\xFFFD';
                Position += Taken;
                continue;
            }
            AppendCodePoint(Out, CodePoint);
            Position += Taken;
        }
        return true;
    }
}

HRESULT
IuEscapeComponent(
    _In_ std::wstring_view Text,
    _Out_ std::wstring &Escaped)
{
    Escaped.clear();
    for (size_t Position = 0; Position < Text.size(); Position++)
    {
        const wchar_t Ch = Text[Position];
        char32_t CodePoint = Ch;

        if (Ch < 0x80)
        {
            if (IsUnreserved(Ch))
                Escaped += Ch;
            else
                AppendEscaped(Escaped, Ch);
            continue;
        }

        /* Surrogates without their other half encode as U+FFFD */
        if (Ch >= 0xD800 && Ch <= 0xDBFF && Position + 1 < Text.size() && Text[Position + 1] >= 0xDC00 &&
            Text[Position + 1] <= 0xDFFF)
        {
            CodePoint = 0x10000 + ((Ch - 0xD800) << 10) + (Text[Position + 1] - 0xDC00);
            Position++;
        }
        else if (Ch >= 0xD800 && Ch <= 0xDFFF)
        {
            CodePoint = 0xFFFD;
        }

        if (CodePoint < 0x800)
        {
            AppendEscaped(Escaped, 0xC0 | (CodePoint >> 6));
        }
        else if (CodePoint < 0x10000)
        {
            AppendEscaped(Escaped, 0xE0 | (CodePoint >> 12));
            AppendEscaped(Escaped, 0x80 | ((CodePoint >> 6) & 0x3F));
        }
        else
        {
            AppendEscaped(Escaped, 0xF0 | (CodePoint >> 18));
            AppendEscaped(Escaped, 0x80 | ((CodePoint >> 12) & 0x3F));
            AppendEscaped(Escaped, 0x80 | ((CodePoint >> 6) & 0x3F));
        }
        AppendEscaped(Escaped, 0x80 | (CodePoint & 0x3F));
    }
    return S_OK;
}

HRESULT
IuUnescapeComponent(
    _In_ std::wstring_view Text,
    _Out_ std::wstring &Unescaped)
{
    std::string Pending;

    Unescaped.clear();
    for (size_t Position = 0; Position < Text.size(); Position++)
    {
        const int Byte = EscapedByte(Text, Position);
        if (Byte == 0)
            return E_INVALIDARG;
        if (Byte > 0)
        {
            Pending += static_cast<char>(Byte);
            Position += 2;
            continue;
        }
        DecodeUtf8(Pending, false, Unescaped);
        Pending.clear();
        Unescaped += Text[Position];
    }
    DecodeUtf8(Pending, false, Unescaped);
    return S_OK;
}

HRESULT
IuDecodeFormField(
    _In_ std::wstring_view Text,
    _Out_ std::wstring &Decoded)
{
    std::string Bytes;

    Decoded.clear();
    for (size_t Position = 0; Position < Text.size(); Position++)
    {
        const int Byte = EscapedByte(Text, Position);
        if (Byte == 0)
            return E_INVALIDARG;
        if (Byte > 0)
        {
            Bytes += static_cast<char>(Byte);
            Position += 2;
            continue;
        }

        /* Characters stand for single bytes, so anything wider is not form data */
        const wchar_t Ch = Text[Position] == L'+' ? L' ' : Text[Position];
        if (Ch > 0xFF)
            return E_INVALIDARG;
        Bytes += static_cast<char>(Ch);
    }

    if (!DecodeUtf8(Bytes, true, Decoded))
        return HRESULT_FROM_WIN32(ERROR_NO_UNICODE_TRANSLATION);
    return S_OK;
}
