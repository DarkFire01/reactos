/*
 * PROJECT:     ReactOS Web Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     JSON text output: strings, numbers and nested values
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.web.hpp"

#include <bit>
#include <charconv>
#include <cstdint>
#include <cstring>

HRESULT
JsonText::Put(
    _In_ wchar_t Unit) noexcept
{
    try
    {
        m_Text.push_back(Unit);
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
    return S_OK;
}

HRESULT
JsonText::Put(
    _In_ std::wstring_view Text) noexcept
{
    try
    {
        m_Text.append(Text);
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
    return S_OK;
}

HRESULT
JsonText::Detach(
    _Out_ HSTRING *Out) noexcept
{
    const HRESULT Status = rt::MakeString(m_Text, Out);
    m_Text.clear();
    return Status;
}

HRESULT
JsonWriteString(
    _In_ std::wstring_view Text,
    _Inout_ JsonText &Out) noexcept
{
    static constexpr wchar_t Hex[] = L"0123456789ABCDEF";
    HRESULT Status = Out.Put(L'"');

    for (size_t Index = 0; SUCCEEDED(Status) && Index < Text.size(); Index++)
    {
        const wchar_t Unit = Text[Index];
        wchar_t Escape = 0;

        switch (Unit)
        {
            case L'"': Escape = L'"'; break;
            case L'\\': Escape = L'\\'; break;
            case L'\b': Escape = L'b'; break;
            case L'\f': Escape = L'f'; break;
            case L'\n': Escape = L'n'; break;
            case L'\r': Escape = L'r'; break;
            case L'\t': Escape = L't'; break;
            default: break;
        }

        if (Escape)
        {
            const wchar_t Pair[] = { L'\\', Escape };
            Status = Out.Put(std::wstring_view(Pair, ARRAYSIZE(Pair)));
        }
        else if (Unit < 0x20)
        {
            const wchar_t Code[] = { L'\\', L'u', L'0', L'0', Hex[Unit >> 4], Hex[Unit & 0xf] };
            Status = Out.Put(std::wstring_view(Code, ARRAYSIZE(Code)));
        }
        else
        {
            Status = Out.Put(Unit);
        }
    }
    if (SUCCEEDED(Status))
        Status = Out.Put(L'"');
    return Status;
}

namespace
{
    /*
     * Significant digits of a double in the form the CRT's _ecvt gives them: a fixed count of digits,
     * rounded half away from zero on the exact binary value, and the position of the decimal point
     * relative to the first digit. Infinities and NaNs come out as "1#INF", "1#QNAN", "1#SNAN" or "1#IND".
     */
    struct DecimalDigits
    {
        char Digits[18];
        int Point;
        bool Negative;
    };

    /* Little-endian base 10^9 integer, wide enough for any double scaled to an integer */
    class Decimal
    {
    public:
        explicit Decimal(
            _In_ std::uint64_t Value)
        {
            do
            {
                m_Limbs.push_back(static_cast<std::uint32_t>(Value % Base));
                Value /= Base;
            } while (Value);
        }

        void
        Multiply(
            _In_ std::uint32_t Factor)
        {
            std::uint64_t Carry = 0;

            for (std::uint32_t &Limb : m_Limbs)
            {
                const std::uint64_t Product = static_cast<std::uint64_t>(Limb) * Factor + Carry;
                Limb = static_cast<std::uint32_t>(Product % Base);
                Carry = Product / Base;
            }
            while (Carry)
            {
                m_Limbs.push_back(static_cast<std::uint32_t>(Carry % Base));
                Carry /= Base;
            }
        }

        std::string
        Text() const
        {
            std::string Result = std::to_string(m_Limbs.back());

            for (size_t Index = m_Limbs.size() - 1; Index-- > 0;)
            {
                char Group[10];
                std::uint32_t Limb = m_Limbs[Index];
                for (int Place = 8; Place >= 0; Place--)
                {
                    Group[Place] = static_cast<char>('0' + Limb % 10);
                    Limb /= 10;
                }
                Result.append(Group, 9);
            }
            return Result;
        }

    private:
        static constexpr std::uint32_t Base = 1000000000;
        std::vector<std::uint32_t> m_Limbs;
    };

    void
    Fill(
        _Inout_ DecimalDigits &Out,
        _In_ std::string_view Lead,
        _In_ int Count)
    {
        int Index = 0;

        for (; Index < Count && Index < static_cast<int>(Lead.size()); Index++)
            Out.Digits[Index] = Lead[Index];
        for (; Index < Count; Index++)
            Out.Digits[Index] = '0';
        Out.Digits[Count] = 0;
    }

    void
    ToDigits(
        _In_ double Value,
        _In_ int Count,
        _Out_ DecimalDigits &Out)
    {
        const std::uint64_t Bits = std::bit_cast<std::uint64_t>(Value);
        const int Field = static_cast<int>((Bits >> 52) & 0x7ff);
        const std::uint64_t Fraction = Bits & ((std::uint64_t(1) << 52) - 1);

        Out.Negative = (Bits >> 63) != 0;
        Out.Point = 1;

        if (Field == 0x7ff)
        {
            constexpr std::uint64_t Quiet = std::uint64_t(1) << 51;
            if (!Fraction)
                Fill(Out, "1#INF", Count);
            else if (Out.Negative && Fraction == Quiet)
                Fill(Out, "1#IND", Count);
            else if (Fraction & Quiet)
                Fill(Out, "1#QNAN", Count);
            else
                Fill(Out, "1#SNAN", Count);
            return;
        }

        if (Field == 0 && Fraction == 0)
        {
            Fill(Out, "", Count);
            Out.Point = 0;
            return;
        }

        /* Value is Mantissa * 2^Exponent; scale it to an integer over a power of ten */
        const std::uint64_t Mantissa = Field ? (Fraction | (std::uint64_t(1) << 52)) : Fraction;
        int Exponent = (Field ? Field : 1) - 1075;
        int Scale = 0;
        Decimal Exact(Mantissa);

        while (Exponent > 0)
        {
            const int Step = Exponent < 29 ? Exponent : 29;
            Exact.Multiply(std::uint32_t(1) << Step);
            Exponent -= Step;
        }
        while (Exponent < 0)
        {
            const int Step = -Exponent < 13 ? -Exponent : 13;
            std::uint32_t Power = 1;
            for (int Index = 0; Index < Step; Index++)
                Power *= 5;
            Exact.Multiply(Power);
            Exponent += Step;
            Scale += Step;
        }

        const std::string All = Exact.Text();
        Out.Point = static_cast<int>(All.size()) - Scale;
        Fill(Out, All, Count);

        if (static_cast<int>(All.size()) <= Count || All[Count] < '5')
            return;

        /* Round the kept digits up, carrying into a new leading digit when they were all nines */
        int Index = Count - 1;
        while (Index >= 0 && Out.Digits[Index] == '9')
            Out.Digits[Index--] = '0';
        if (Index >= 0)
        {
            Out.Digits[Index]++;
        }
        else
        {
            Out.Digits[0] = '1';
            Out.Point++;
        }
    }

    /* Lays the digits out as plain or E notation, dropping trailing zeros after a decimal point */
    size_t
    Layout(
        _In_ const DecimalDigits &Source,
        _Out_writes_(32) char *Text)
    {
        const int Count = static_cast<int>(strlen(Source.Digits));
        const bool Scientific = Source.Point < -3 || (Source.Point > 0 && Source.Point > Count);
        bool Fractional = false;
        size_t Length = 0;

        if (Source.Negative)
            Text[Length++] = '-';

        if (Scientific)
        {
            Text[Length++] = Source.Digits[0];
            Text[Length++] = '.';
            for (int Index = 1; Index < Count; Index++)
                Text[Length++] = Source.Digits[Index];
            Fractional = true;
        }
        else
        {
            int PointAt = Source.Point;
            if (Source.Point <= 0)
            {
                Text[Length++] = '0';
                Text[Length++] = '.';
                for (int Index = Source.Point; Index < 0; Index++)
                    Text[Length++] = '0';
                Fractional = true;
                PointAt = -1;
            }
            for (int Index = 0; Index < Count; Index++)
            {
                if (Index == PointAt)
                {
                    Text[Length++] = '.';
                    Fractional = true;
                }
                Text[Length++] = Source.Digits[Index];
            }
        }

        if (Fractional)
        {
            while (Length && Text[Length - 1] == '0')
                Length--;
        }
        if (Length && Text[Length - 1] == '.')
            Length--;

        if (Scientific)
        {
            Text[Length++] = 'E';
            if (Source.Point > 0)
                Text[Length++] = '+';
            const std::to_chars_result Written = std::to_chars(Text + Length, Text + 31, Source.Point - 1);
            Length = static_cast<size_t>(Written.ptr - Text);
        }
        Text[Length] = 0;
        return Length;
    }

    /* Whether reading Text back as a number gives exactly Value */
    bool
    ReadsBackAs(
        _In_ const char *Text,
        _In_ size_t Length,
        _In_ double Value)
    {
        double Parsed = 0.0;
        const std::from_chars_result Result = std::from_chars(Text, Text + Length, Parsed);

        if (Result.ec != std::errc())
            return false;
        return Parsed == Value;
    }
}

/* Fifteen significant digits unless they do not read back as the same double, then seventeen */
HRESULT
JsonWriteNumber(
    _In_ double Value,
    _Inout_ JsonText &Out) noexcept
{
    DecimalDigits Digits;
    char Text[32];
    size_t Length;

    try
    {
        ToDigits(Value, 15, Digits);
        Length = Layout(Digits, Text);
        if (!ReadsBackAs(Text, Length, Value))
        {
            ToDigits(Value, 17, Digits);
            Length = Layout(Digits, Text);
        }
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }

    wchar_t Wide[32];
    for (size_t Index = 0; Index < Length; Index++)
        Wide[Index] = static_cast<wchar_t>(Text[Index]);
    return Out.Put(std::wstring_view(Wide, Length));
}

HRESULT
JsonWriteValue(
    _In_ UINT32 Depth,
    _In_ wdj::IJsonValue *Value,
    _Inout_ JsonText &Out) noexcept
{
    rt::ComPtr<IJsonSource> Source;

    if (SUCCEEDED(Value->QueryInterface(__uuidof(IJsonSource), Source.PutVoid())))
        return Source->Write(Depth, Out);

    /* A value made outside the module can only describe itself */
    rt::String Text;
    const HRESULT Status = Value->Stringify(Text.Put());
    if (FAILED(Status))
        return Status;
    return Out.Put(Text.View());
}

HRESULT
JsonStringify(
    _In_ IJsonSource *Source,
    _Out_ HSTRING *Out) noexcept
{
    JsonText Text;
    const HRESULT Status = Source->Write(0, Text);

    *Out = nullptr;
    if (FAILED(Status))
        return Status;
    return Text.Detach(Out);
}
