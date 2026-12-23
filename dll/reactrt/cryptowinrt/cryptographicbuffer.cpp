/*
 * PROJECT:     ReactOS Cryptography Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Security.Cryptography.CryptographicBuffer
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "cryptowinrt.hpp"

namespace
{
    const WCHAR Base64Digits[] = L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const WCHAR HexDigits[] = L"0123456789abcdef";

    /* Value of a base64 digit, or 0x40 for anything else */
    BYTE
    Base64Value(
        _In_ ULONG Char)
    {
        if (Char >= L'A' && Char <= L'Z')
            return static_cast<BYTE>(Char - L'A');
        if (Char >= L'a' && Char <= L'z')
            return static_cast<BYTE>(Char - L'a' + 26);
        if (Char >= L'0' && Char <= L'9')
            return static_cast<BYTE>(Char - L'0' + 52);
        if (Char == L'+')
            return 62;
        if (Char == L'/')
            return 63;
        return 0x40;
    }

    bool
    IsBlank(
        _In_ WCHAR Char)
    {
        return Char == L'\t' || Char == L'\n' || Char == L'\r' || Char == L' ';
    }

    /* Value of a hex digit, or -1 */
    int
    HexValue(
        _In_ WCHAR Char)
    {
        if (Char >= L'0' && Char <= L'9')
            return Char - L'0';
        if (Char >= L'a' && Char <= L'f')
            return Char - L'a' + 10;
        if (Char >= L'A' && Char <= L'F')
            return Char - L'A' + 10;
        return -1;
    }

    /*
     * Hex pairs, optionally written as 0x pairs, separated by blanks or colons. A lone digit
     * or anything that is not hex is NTE_BAD_DATA.
     */
    HRESULT
    ParseHex(
        _In_reads_(Count) PCWSTR Text,
        _In_ UINT32 Count,
        _Out_writes_bytes_to_(Room, *Written) BYTE *Out,
        _In_ UINT32 Room,
        _Out_ UINT32 *Written)
    {
        UINT32 Produced = 0;
        PCWSTR End = Text + Count;

        *Written = 0;
        for (;;)
        {
            while (Text < End && (IsBlank(*Text) || *Text == L':'))
                Text++;
            if (Text == End)
                break;

            if (End - Text > 2 && Text[0] == L'0' && Text[1] == L'x')
                Text += 2;
            if (End - Text < 2)
                return NTE_BAD_DATA;

            const int High = HexValue(Text[0]);
            if (High < 0)
                return NTE_BAD_DATA;
            const int Low = HexValue(Text[1]);
            if (Low < 0)
                return NTE_BAD_DATA;
            Text += 2;

            if (Produced >= Room)
                return NTE_BUFFER_TOO_SMALL;
            Out[Produced++] = static_cast<BYTE>((High << 4) | Low);
        }
        *Written = Produced;
        return S_OK;
    }

    /*
     * Base64 with blanks anywhere and '=' padding at the end. Blanks running to the end of the
     * text still take a digit slot, which adds a byte decoded from an empty slot like Windows does.
     */
    HRESULT
    ParseBase64(
        _In_reads_(Count) PCWSTR Text,
        _In_ UINT32 Count,
        _Out_writes_bytes_to_(Room, *Written) BYTE *Out,
        _In_ UINT32 Room,
        _Out_ UINT32 *Written)
    {
        PCWSTR End = Text + Count;
        UINT32 Produced = 0;
        UINT32 Padding = 0;

        *Written = 0;
        while (Text < End)
        {
            /* Slots keep the low byte of each digit read; empty slots stay 0 */
            BYTE Slot[4] = {};
            UINT32 Filled = 0;
            bool Padded = false;

            while (Filled < 4 && Text < End)
            {
                while (Text < End && IsBlank(*Text))
                    Text++;
                if (Text == End)
                {
                    Filled++;
                    break;
                }

                const WCHAR Char = *Text++;
                if (Base64Value(Char) < 0x40)
                {
                    Slot[Filled++] = static_cast<BYTE>(Char);
                    continue;
                }

                if (Char != L'=')
                    return NTE_BAD_DATA;
                Padding++;
                for (; Text < End; Text++)
                {
                    if (*Text == L'=')
                        Padding++;
                    else if (!IsBlank(*Text))
                        return NTE_BAD_DATA;
                }
                if (Padding >= 3)
                    return NTE_BAD_DATA;
                Padded = true;
                break;
            }

            if (Filled == 0)
                break;

            const BYTE V0 = Base64Value(Slot[0]);
            const BYTE V1 = Base64Value(Slot[1]);
            const BYTE V2 = Base64Value(Slot[2]);
            const BYTE V3 = Base64Value(Slot[3]);

            if (Produced + 1 > Room)
                return NTE_BUFFER_TOO_SMALL;
            Out[Produced++] = static_cast<BYTE>((V0 << 2) | (V1 >> 4));
            if (Filled > 2)
            {
                if (Produced + 1 > Room)
                    return NTE_BUFFER_TOO_SMALL;
                Out[Produced++] = static_cast<BYTE>((V1 << 4) | (V2 >> 2));
            }
            if (Filled > 3)
            {
                if (Produced + 1 > Room)
                    return NTE_BUFFER_TOO_SMALL;
                Out[Produced++] = static_cast<BYTE>((V2 << 6) | V3);
            }
            if (Padded)
                break;
        }
        *Written = Produced;
        return S_OK;
    }

    /* How the text of an HSTRING turns into bytes */
    enum class TextForm
    {
        Utf16Le,
        Utf8,
        Hex,
        Base64,
        Utf16Be
    };

    HRESULT
    BufferFromText(
        _In_ TextForm Form,
        _In_opt_ HSTRING Value,
        _Outptr_result_maybenull_ wss::IBuffer **Buffer)
    {
        UINT32 Chars = 0;
        UINT32 Room = 0;
        UINT32 Written = 0;
        BYTE *Bytes = nullptr;

        *Buffer = nullptr;
        if (!Value)
            return S_OK;

        PCWSTR Text = WindowsGetStringRawBuffer(Value, &Chars);
        switch (Form)
        {
            case TextForm::Utf8:
                Room = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, Text, Chars, nullptr, 0, nullptr, nullptr);
                if (Room == 0)
                    return E_INVALIDARG;
                break;
            case TextForm::Hex:
                Room = Chars / 2;
                break;
            case TextForm::Base64:
                Room = Chars;
                break;
            case TextForm::Utf16Le:
            case TextForm::Utf16Be:
                Room = Chars * 2;
                break;
        }

        if (Room)
        {
            Bytes = static_cast<BYTE *>(CoTaskMemAlloc(Room));
            if (!Bytes)
                return E_OUTOFMEMORY;

            HRESULT Status = S_OK;
            switch (Form)
            {
                case TextForm::Utf8:
                    Written = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, Text, Chars,
                                                  reinterpret_cast<LPSTR>(Bytes), Room, nullptr, nullptr);
                    if (Written == 0)
                        Status = E_INVALIDARG;
                    break;
                case TextForm::Utf16Le:
                    CopyMemory(Bytes, Text, Room);
                    Written = Room;
                    break;
                case TextForm::Utf16Be:
                    for (UINT32 Index = 0; Index < Chars; Index++)
                    {
                        Bytes[Index * 2] = HIBYTE(Text[Index]);
                        Bytes[Index * 2 + 1] = LOBYTE(Text[Index]);
                    }
                    Written = Room;
                    break;
                case TextForm::Hex:
                    Status = ParseHex(Text, Chars, Bytes, Room, &Written);
                    break;
                case TextForm::Base64:
                    Status = ParseBase64(Text, Chars, Bytes, Room, &Written);
                    break;
            }
            if (FAILED(Status))
            {
                CoTaskMemFree(Bytes);
                return Status;
            }
        }
        return CwWrapMemory(Bytes, Room, Written, Buffer);
    }

    /* UTF-8 bytes as a string; invalid sequences fail */
    HRESULT
    TextFromUtf8(
        _In_reads_bytes_(Size) const BYTE *Data,
        _In_ UINT32 Size,
        _Outptr_result_maybenull_ HSTRING *Value)
    {
        HSTRING_BUFFER Pending = nullptr;
        PWSTR Chars = nullptr;
        LPCCH Source = reinterpret_cast<LPCCH>(Data);

        *Value = nullptr;
        if (Size == 0)
            return S_OK;

        const int Count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, Source, Size, nullptr, 0);
        if (Count == 0)
            return HRESULT_FROM_WIN32(GetLastError());

        HRESULT Status = WindowsPreallocateStringBuffer(Count, &Chars, &Pending);
        if (SUCCEEDED(Status))
        {
            if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, Source, Size, Chars, Count) == 0)
                Status = HRESULT_FROM_WIN32(GetLastError());
            else
                Status = WindowsPromoteStringBuffer(Pending, Value);
            if (SUCCEEDED(Status))
                return S_OK;
            WindowsDeleteStringBuffer(Pending);
        }
        return Status;
    }

    /* UTF-16 bytes in either byte order as a string; an odd count is refused */
    HRESULT
    TextFromUtf16(
        _In_reads_bytes_(Size) const BYTE *Data,
        _In_ UINT32 Size,
        _In_ bool BigEndian,
        _Outptr_result_maybenull_ HSTRING *Value)
    {
        HSTRING_BUFFER Pending = nullptr;
        PWSTR Chars = nullptr;

        *Value = nullptr;
        if (Size == 0)
            return S_OK;
        if (Size & 1)
            return OLE_E_CANTCONVERT;

        const UINT32 Count = Size / 2;
        HRESULT Status = WindowsPreallocateStringBuffer(Count, &Chars, &Pending);
        if (FAILED(Status))
            return Status;

        for (UINT32 Index = 0; Index < Count; Index++)
        {
            const BYTE First = Data[Index * 2];
            const BYTE Second = Data[Index * 2 + 1];
            Chars[Index] = BigEndian ? MAKEWORD(Second, First) : MAKEWORD(First, Second);
        }

        Status = WindowsPromoteStringBuffer(Pending, Value);
        if (FAILED(Status))
            WindowsDeleteStringBuffer(Pending);
        return Status;
    }

    class CryptographicBufferFactory final
        : public rt::ActivationFactory<CryptographicBufferFactory, wsc::ICryptographicBufferStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Security.Cryptography.CryptographicBuffer"; }

        STDMETHODIMP
        Compare(
            wss::IBuffer *First,
            wss::IBuffer *Second,
            boolean *IsEqual) override
        {
            BYTE *FirstData;
            BYTE *SecondData;
            UINT32 FirstSize;
            UINT32 SecondSize;

            *IsEqual = FALSE;
            if (!First || !Second)
                return E_POINTER;

            HRESULT Status = CwReadBuffer(First, &FirstData, &FirstSize);
            if (FAILED(Status))
                return Status;
            Status = CwReadBuffer(Second, &SecondData, &SecondSize);
            if (FAILED(Status))
                return Status;

            *IsEqual = FirstSize == SecondSize && (FirstSize == 0 || memcmp(FirstData, SecondData, FirstSize) == 0);
            return S_OK;
        }

        STDMETHODIMP
        GenerateRandom(
            UINT32 Length,
            wss::IBuffer **Buffer) override
        {
            *Buffer = nullptr;

            BYTE *Random = static_cast<BYTE *>(CoTaskMemAlloc(Length));
            if (!Random)
                return E_OUTOFMEMORY;

            const HRESULT Status = CwFromStatus(BCryptGenRandom(nullptr, Random, Length, BCRYPT_USE_SYSTEM_PREFERRED_RNG));
            if (FAILED(Status))
            {
                CoTaskMemFree(Random);
                return Status;
            }
            return CwWrapMemory(Random, Length, Length, Buffer);
        }

        STDMETHODIMP
        GenerateRandomNumber(
            UINT32 *Value) override
        {
            *Value = 0;
            return CwFromStatus(BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(Value), sizeof(*Value),
                                                BCRYPT_USE_SYSTEM_PREFERRED_RNG));
        }

        STDMETHODIMP
        CreateFromByteArray(
            UINT32 Size,
            BYTE *Value,
            wss::IBuffer **Buffer) override
        {
            return CwCopyToBuffer(Value, Size, Buffer);
        }

        STDMETHODIMP
        CopyToByteArray(
            wss::IBuffer *Buffer,
            UINT32 *Size,
            BYTE **Value) override
        {
            BYTE *Data;
            UINT32 Length;

            *Size = 0;
            *Value = nullptr;

            const HRESULT Status = CwReadBuffer(Buffer, &Data, &Length);
            if (FAILED(Status))
                return Status;

            if (Length)
            {
                *Value = static_cast<BYTE *>(CoTaskMemAlloc(Length));
                if (!*Value)
                    return E_OUTOFMEMORY;
                CopyMemory(*Value, Data, Length);
            }
            *Size = Length;
            return S_OK;
        }

        STDMETHODIMP
        DecodeFromHexString(
            HSTRING Value,
            wss::IBuffer **Buffer) override
        {
            return BufferFromText(TextForm::Hex, Value, Buffer);
        }

        STDMETHODIMP
        EncodeToHexString(
            wss::IBuffer *Buffer,
            HSTRING *Value) override
        {
            HSTRING_BUFFER Pending = nullptr;
            PWSTR Chars;
            BYTE *Data;
            UINT32 Size;

            *Value = nullptr;

            HRESULT Status = CwReadBuffer(Buffer, &Data, &Size);
            if (FAILED(Status) || Size == 0)
                return Status;

            Status = WindowsPreallocateStringBuffer(Size * 2, &Chars, &Pending);
            if (FAILED(Status))
                return Status;

            for (UINT32 Index = 0; Index < Size; Index++)
            {
                *Chars++ = HexDigits[Data[Index] >> 4];
                *Chars++ = HexDigits[Data[Index] & 0xF];
            }

            Status = WindowsPromoteStringBuffer(Pending, Value);
            if (FAILED(Status))
                WindowsDeleteStringBuffer(Pending);
            return Status;
        }

        STDMETHODIMP
        DecodeFromBase64String(
            HSTRING Value,
            wss::IBuffer **Buffer) override
        {
            return BufferFromText(TextForm::Base64, Value, Buffer);
        }

        STDMETHODIMP
        EncodeToBase64String(
            wss::IBuffer *Buffer,
            HSTRING *Value) override
        {
            HSTRING_BUFFER Pending = nullptr;
            PWSTR Chars;
            BYTE *Data;
            UINT32 Size;

            *Value = nullptr;

            HRESULT Status = CwReadBuffer(Buffer, &Data, &Size);
            if (FAILED(Status) || Size == 0)
                return Status;

            Status = WindowsPreallocateStringBuffer(4 * ((Size + 2) / 3), &Chars, &Pending);
            if (FAILED(Status))
                return Status;

            for (UINT32 Index = 0; Index < Size; Index += 3)
            {
                const UINT32 Left = Size - Index;
                const ULONG Group = (Data[Index] << 16) | ((Left > 1 ? Data[Index + 1] : 0) << 8) |
                                    (Left > 2 ? Data[Index + 2] : 0);

                *Chars++ = Base64Digits[(Group >> 18) & 0x3F];
                *Chars++ = Base64Digits[(Group >> 12) & 0x3F];
                *Chars++ = Left > 1 ? Base64Digits[(Group >> 6) & 0x3F] : L'=';
                *Chars++ = Left > 2 ? Base64Digits[Group & 0x3F] : L'=';
            }

            Status = WindowsPromoteStringBuffer(Pending, Value);
            if (FAILED(Status))
                WindowsDeleteStringBuffer(Pending);
            return Status;
        }

        STDMETHODIMP
        ConvertStringToBinary(
            HSTRING Value,
            wsc::BinaryStringEncoding Encoding,
            wss::IBuffer **Buffer) override
        {
            *Buffer = nullptr;
            switch (Encoding)
            {
                case wsc::BinaryStringEncoding_Utf8:
                    return BufferFromText(TextForm::Utf8, Value, Buffer);
                case wsc::BinaryStringEncoding_Utf16LE:
                    return BufferFromText(TextForm::Utf16Le, Value, Buffer);
                case wsc::BinaryStringEncoding_Utf16BE:
                    return BufferFromText(TextForm::Utf16Be, Value, Buffer);
                default:
                    return E_NOTIMPL;
            }
        }

        STDMETHODIMP
        ConvertBinaryToString(
            wsc::BinaryStringEncoding Encoding,
            wss::IBuffer *Buffer,
            HSTRING *Value) override
        {
            BYTE *Data;
            UINT32 Size;

            *Value = nullptr;

            const HRESULT Status = CwReadBuffer(Buffer, &Data, &Size);
            if (FAILED(Status))
                return Status;

            switch (Encoding)
            {
                case wsc::BinaryStringEncoding_Utf8:
                    return TextFromUtf8(Data, Size, Value);
                case wsc::BinaryStringEncoding_Utf16LE:
                    return TextFromUtf16(Data, Size, false, Value);
                case wsc::BinaryStringEncoding_Utf16BE:
                    return TextFromUtf16(Data, Size, true, Value);
                default:
                    return S_OK;
            }
        }
    };
}

HRESULT
CwCreateBufferFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<CryptographicBufferFactory>(Factory);
}
