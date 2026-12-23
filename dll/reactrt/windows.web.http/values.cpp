/*
 * PROJECT:     ReactOS Web Runtime
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Name-value, media type and credentials header values
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.web.http.hpp"

using ParameterVector = HttpVector<wwhh::HttpNameValueHeaderValue *>;

namespace
{
    bool
    IsTokenChar(
        _In_ wchar_t Char)
    {
        return HttpIsToken(std::wstring_view(&Char, 1));
    }

    /* Spaces, tabs and folded line breaks */
    size_t
    SkipSpace(
        _In_ std::wstring_view Text,
        _In_ size_t Position)
    {
        while (Position < Text.size())
        {
            if (Text[Position] == L' ' || Text[Position] == L'\t')
            {
                Position++;
                continue;
            }
            if (Text[Position] == L'\r' && Position + 2 < Text.size() && Text[Position + 1] == L'\n' &&
                (Text[Position + 2] == L' ' || Text[Position + 2] == L'\t'))
            {
                Position += 3;
                continue;
            }
            break;
        }
        return Position;
    }

    size_t
    TokenEnd(
        _In_ std::wstring_view Text,
        _In_ size_t Position)
    {
        while (Position < Text.size() && IsTokenChar(Text[Position]))
            Position++;
        return Position;
    }

    /* End of a quoted string starting at Position, or Position when it is not one */
    size_t
    QuotedEnd(
        _In_ std::wstring_view Text,
        _In_ size_t Position)
    {
        if (Position >= Text.size() || Text[Position] != L'"')
            return Position;
        for (size_t Index = Position + 1; Index < Text.size(); Index++)
        {
            if (Text[Index] == L'\\')
            {
                Index++;
                continue;
            }
            if (Text[Index] == L'"')
                return Index + 1;
        }
        return Position;
    }

    std::wstring
    Unquote(
        _In_ std::wstring_view Quoted)
    {
        std::wstring Plain;

        for (size_t Index = 1; Index + 1 < Quoted.size(); Index++)
        {
            if (Quoted[Index] == L'\\' && Index + 2 < Quoted.size())
                Index++;
            Plain.push_back(Quoted[Index]);
        }
        return Plain;
    }

    int
    HexValue(
        _In_ wchar_t Char)
    {
        if (Char >= L'0' && Char <= L'9')
            return Char - L'0';
        if (Char >= L'a' && Char <= L'f')
            return Char - L'a' + 10;
        if (Char >= L'A' && Char <= L'F')
            return Char - L'A' + 10;
        return -1;
    }

    /* charset'language'percent-encoded text, as extended parameters carry it */
    bool
    DecodeExtended(
        _In_ std::wstring_view Text,
        _Out_ std::wstring &Decoded)
    {
        Decoded.clear();
        const size_t First = Text.find(L'\'');
        if (First == std::wstring_view::npos)
            return false;
        const size_t Second = Text.find(L'\'', First + 1);
        if (Second == std::wstring_view::npos)
            return false;

        const std::wstring_view Charset = Text.substr(0, First);
        UINT CodePage;
        if (HttpEqualsNoCase(Charset, L"utf-8"))
            CodePage = CP_UTF8;
        else if (HttpEqualsNoCase(Charset, L"iso-8859-1"))
            CodePage = 28591;
        else
            return false;

        std::string Bytes;
        for (size_t Index = Second + 1; Index < Text.size(); Index++)
        {
            if (Text[Index] == L'%')
            {
                if (Index + 2 >= Text.size() || HexValue(Text[Index + 1]) < 0 || HexValue(Text[Index + 2]) < 0)
                    return false;
                Bytes.push_back(static_cast<char>(HexValue(Text[Index + 1]) * 16 + HexValue(Text[Index + 2])));
                Index += 2;
            }
            else if (Text[Index] > 0x7F)
            {
                return false;
            }
            else
            {
                Bytes.push_back(static_cast<char>(Text[Index]));
            }
        }
        if (Bytes.empty())
            return true;

        const int Length = MultiByteToWideChar(CodePage, MB_ERR_INVALID_CHARS, Bytes.data(), static_cast<int>(Bytes.size()), nullptr, 0);
        if (Length <= 0)
            return false;
        Decoded.resize(Length);
        MultiByteToWideChar(CodePage, MB_ERR_INVALID_CHARS, Bytes.data(), static_cast<int>(Bytes.size()), Decoded.data(), Length);
        return true;
    }

    std::wstring
    EncodeExtended(
        _In_ std::wstring_view Text)
    {
        static constexpr wchar_t Hex[] = L"0123456789ABCDEF";
        std::wstring Encoded = L"UTF-8''";

        const int Length = WideCharToMultiByte(CP_UTF8, 0, Text.data(), static_cast<int>(Text.size()), nullptr, 0, nullptr, nullptr);
        if (Length <= 0)
            return Encoded;
        std::string Bytes(Length, '\0');
        WideCharToMultiByte(CP_UTF8, 0, Text.data(), static_cast<int>(Text.size()), Bytes.data(), Length, nullptr, nullptr);
        for (const char Byte : Bytes)
        {
            const BYTE Value = static_cast<BYTE>(Byte);
            if (Value < 0x80 && IsTokenChar(Value) && Value != '%' && Value != '\'' && Value != '*')
            {
                Encoded.push_back(Value);
            }
            else
            {
                Encoded.push_back(L'%');
                Encoded.push_back(Hex[Value >> 4]);
                Encoded.push_back(Hex[Value & 0xF]);
            }
        }
        return Encoded;
    }

    /* Wraps text in quotes, escaping quotes, backslashes and control characters */
    std::wstring
    Quote(
        _In_ std::wstring_view Text)
    {
        std::wstring Quoted = L"\"";

        for (const wchar_t Char : Text)
        {
            if (Char == L'"' || Char == L'\\' || Char == 0x7F || Char < 0x20)
                Quoted.push_back(L'\\');
            Quoted.push_back(Char);
        }
        Quoted.push_back(L'"');
        return Quoted;
    }

    class NameValueObject final : public rt::Object<NameValueObject, wwhh::IHttpNameValueHeaderValue, wf::IStringable>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Web.Http.Headers.HttpNameValueHeaderValue"; }

        HRESULT
        Initialize(
            _In_ std::wstring_view Name,
            _In_ std::wstring_view Value)
        {
            HRESULT Status = m_Name.Set(Name);
            if (SUCCEEDED(Status))
                Status = m_Value.Set(Value);
            return Status;
        }

        std::wstring_view NameView() const { return m_Name.View(); }

        STDMETHODIMP
        get_Name(
            _Out_ HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            return m_Name.CopyTo(Value);
        }

        STDMETHODIMP
        get_Value(
            _Out_ HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Guard(m_Lock);
            return m_Value.CopyTo(Value);
        }

        STDMETHODIMP
        put_Value(
            _In_opt_ HSTRING Value) override
        {
            std::scoped_lock Guard(m_Lock);
            return m_Value.Duplicate(Value);
        }

        /* Extended names get RFC 5987 text; values that are not tokens, and file names, get quoted */
        STDMETHODIMP
        ToString(
            _Out_ HSTRING *Result) override
        {
            std::wstring Text;

            if (!Result)
                return E_POINTER;
            try
            {
                std::scoped_lock Guard(m_Lock);
                const std::wstring_view Name = m_Name.View();
                const std::wstring_view Value = m_Value.View();
                Text.assign(Name);
                if (!Value.empty())
                {
                    Text.push_back(L'=');
                    if (!Name.empty() && Name.back() == L'*')
                        Text.append(EncodeExtended(Value));
                    else if (!HttpIsToken(Value) || Name == L"filename" || Name == L"name")
                        Text.append(Quote(Value));
                    else
                        Text.append(Value);
                }
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return rt::MakeString(Text, Result);
        }

    private:
        std::mutex m_Lock;
        rt::String m_Name;
        rt::String m_Value;
    };

    HRESULT
    MakeNameValue(
        _In_ std::wstring_view Name,
        _In_ std::wstring_view Value,
        _COM_Outptr_ wwhh::IHttpNameValueHeaderValue **Result)
    {
        *Result = nullptr;
        rt::ComPtr<NameValueObject> Created = rt::Make<NameValueObject>();
        if (!Created)
            return E_OUTOFMEMORY;
        HRESULT Status = Created->Initialize(Name, Value);
        if (FAILED(Status))
            return Status;
        *Result = Created.Detach();
        return S_OK;
    }

    /* name[=value] at Position; the value is a token or a quoted string */
    bool
    ParseNameValue(
        _In_ std::wstring_view Text,
        _Inout_ size_t *Position,
        _COM_Outptr_result_maybenull_ wwhh::IHttpNameValueHeaderValue **Result)
    {
        *Result = nullptr;
        const size_t NameStart = *Position;
        const size_t NameEnd = TokenEnd(Text, NameStart);
        if (NameEnd == NameStart)
            return false;
        const std::wstring_view Name = Text.substr(NameStart, NameEnd - NameStart);

        size_t Cursor = SkipSpace(Text, NameEnd);
        std::wstring Value;
        if (Cursor < Text.size() && Text[Cursor] == L'=')
        {
            Cursor = SkipSpace(Text, Cursor + 1);
            size_t ValueEnd = QuotedEnd(Text, Cursor);
            if (ValueEnd == Cursor)
                ValueEnd = TokenEnd(Text, Cursor);
            if (ValueEnd == Cursor)
                return false;
            const std::wstring_view Raw = Text.substr(Cursor, ValueEnd - Cursor);
            const bool Extended = Name.back() == L'*' && DecodeExtended(Raw, Value);
            if (!Extended)
                Value = Raw.front() == L'"' ? Unquote(Raw) : std::wstring(Raw);
            Cursor = SkipSpace(Text, ValueEnd);
        }
        else
        {
            Cursor = NameEnd;
        }

        if (FAILED(MakeNameValue(Name, Value, Result)))
            return false;
        *Position = Cursor;
        return true;
    }

    /* Parameters each led by Separator, such as "; charset=utf-8" */
    bool
    ParseParameters(
        _In_ std::wstring_view Text,
        _Inout_ size_t *Position,
        _In_ wchar_t Separator,
        _In_ ParameterVector *Parameters)
    {
        size_t Cursor = *Position;

        while (true)
        {
            Cursor = SkipSpace(Text, Cursor);
            if (Cursor >= Text.size() || Text[Cursor] != Separator)
                break;
            Cursor = SkipSpace(Text, Cursor + 1);
            rt::ComPtr<wwhh::IHttpNameValueHeaderValue> Item;
            if (!ParseNameValue(Text, &Cursor, Item.Put()))
                return false;
            if (FAILED(Parameters->Append(Item.Get())))
                return false;
        }
        *Position = Cursor;
        return true;
    }

    HRESULT
    FindParameter(
        _In_ ParameterVector *Parameters,
        _In_ std::wstring_view Name,
        _In_ bool RemoveIt,
        _COM_Outptr_result_maybenull_ wwhh::IHttpNameValueHeaderValue **Found)
    {
        UINT32 Count = 0;

        *Found = nullptr;
        Parameters->get_Size(&Count);
        for (UINT32 Index = 0; Index < Count; Index++)
        {
            rt::ComPtr<wwhh::IHttpNameValueHeaderValue> Item;
            rt::String ItemName;
            HRESULT Status = Parameters->GetAt(Index, Item.Put());
            if (SUCCEEDED(Status))
                Status = Item->get_Name(ItemName.Put());
            if (FAILED(Status))
                return Status;
            if (!HttpEqualsNoCase(ItemName.View(), Name))
                continue;
            if (RemoveIt)
            {
                Status = Parameters->RemoveAt(Index);
                if (FAILED(Status))
                    return Status;
            }
            *Found = Item.Detach();
            return S_OK;
        }
        return S_OK;
    }

    /* Each parameter's text, joined by Separator and a space; Leading puts one before the first too */
    HRESULT
    ParametersText(
        _In_ ParameterVector *Parameters,
        _In_ wchar_t Separator,
        _In_ bool Leading,
        _Out_ std::wstring &Text)
    {
        UINT32 Count = 0;

        Text.clear();
        Parameters->get_Size(&Count);
        for (UINT32 Index = 0; Index < Count; Index++)
        {
            rt::ComPtr<wwhh::IHttpNameValueHeaderValue> Item;
            std::wstring ItemText;
            HRESULT Status = Parameters->GetAt(Index, Item.Put());
            if (SUCCEEDED(Status))
                Status = HttpObjectText(Item.Get(), ItemText);
            if (FAILED(Status))
                return Status;
            if (Leading || !Text.empty())
            {
                Text.push_back(Separator);
                Text.push_back(L' ');
            }
            Text.append(ItemText);
        }
        return S_OK;
    }

    /* type/subtype with nothing around the slash */
    bool
    IsMediaTypeText(
        _In_ std::wstring_view Text)
    {
        const size_t Slash = Text.find(L'/');

        if (Slash == std::wstring_view::npos)
            return false;
        return HttpIsToken(Text.substr(0, Slash)) && HttpIsToken(Text.substr(Slash + 1));
    }

    class MediaTypeObject final : public rt::Object<MediaTypeObject, wwhh::IHttpMediaTypeHeaderValue, wf::IStringable>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Web.Http.Headers.HttpMediaTypeHeaderValue"; }

        HRESULT
        Initialize(
            _In_ std::wstring_view MediaType)
        {
            m_Parameters = rt::Make<ParameterVector>();
            if (!m_Parameters)
                return E_OUTOFMEMORY;
            return m_MediaType.Set(MediaType);
        }

        ParameterVector *Parameters() { return m_Parameters.Get(); }

        STDMETHODIMP
        get_CharSet(
            _Out_ HSTRING *Value) override
        {
            rt::ComPtr<wwhh::IHttpNameValueHeaderValue> Found;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            HRESULT Status = FindParameter(m_Parameters.Get(), L"charset", false, Found.Put());
            if (FAILED(Status) || !Found)
                return Status;
            return Found->get_Value(Value);
        }

        /* An empty value drops the first charset parameter */
        STDMETHODIMP
        put_CharSet(
            _In_opt_ HSTRING Value) override
        {
            rt::ComPtr<wwhh::IHttpNameValueHeaderValue> Found;

            if (WindowsGetStringLen(Value) == 0)
                return FindParameter(m_Parameters.Get(), L"charset", true, Found.Put());

            HRESULT Status = FindParameter(m_Parameters.Get(), L"charset", false, Found.Put());
            if (FAILED(Status))
                return Status;
            if (Found)
                return Found->put_Value(Value);
            Status = MakeNameValue(L"charset", rt::View(Value), Found.Put());
            if (FAILED(Status))
                return Status;
            return m_Parameters->Append(Found.Get());
        }

        STDMETHODIMP
        get_MediaType(
            _Out_ HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Guard(m_Lock);
            return m_MediaType.CopyTo(Value);
        }

        STDMETHODIMP
        put_MediaType(
            _In_opt_ HSTRING Value) override
        {
            if (!IsMediaTypeText(rt::View(Value)))
                return HttpOriginate(E_INVALIDARG, L"value");
            std::scoped_lock Guard(m_Lock);
            return m_MediaType.Duplicate(Value);
        }

        STDMETHODIMP
        get_Parameters(
            _COM_Outptr_ NameValueVector **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Parameters.Get();
            (*Value)->AddRef();
            return S_OK;
        }

        STDMETHODIMP
        ToString(
            _Out_ HSTRING *Result) override
        {
            std::wstring Text;
            std::wstring Tail;

            if (!Result)
                return E_POINTER;
            HRESULT Status = ParametersText(m_Parameters.Get(), L';', true, Tail);
            if (FAILED(Status))
                return Status;
            {
                std::scoped_lock Guard(m_Lock);
                Text.assign(m_MediaType.View());
            }
            Text.append(Tail);
            return rt::MakeString(Text, Result);
        }

    private:
        std::mutex m_Lock;
        rt::String m_MediaType;
        rt::ComPtr<ParameterVector> m_Parameters;
    };

    class CredentialsObject final : public rt::Object<CredentialsObject, wwhh::IHttpCredentialsHeaderValue, wf::IStringable>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Web.Http.Headers.HttpCredentialsHeaderValue"; }

        HRESULT
        Initialize(
            _In_ std::wstring_view Scheme,
            _In_ std::wstring_view Token)
        {
            m_Parameters = rt::Make<ParameterVector>();
            if (!m_Parameters)
                return E_OUTOFMEMORY;
            HRESULT Status = m_Scheme.Set(Scheme);
            if (SUCCEEDED(Status))
                Status = m_Token.Set(Token);
            return Status;
        }

        ParameterVector *Parameters() { return m_Parameters.Get(); }

        STDMETHODIMP
        get_Parameters(
            _COM_Outptr_ NameValueVector **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Parameters.Get();
            (*Value)->AddRef();
            return S_OK;
        }

        STDMETHODIMP
        get_Scheme(
            _Out_ HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            return m_Scheme.CopyTo(Value);
        }

        STDMETHODIMP
        get_Token(
            _Out_ HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            return m_Token.CopyTo(Value);
        }

        /* "scheme token", or "scheme name=value, ..." when there is no token */
        STDMETHODIMP
        ToString(
            _Out_ HSTRING *Result) override
        {
            std::wstring Text;
            std::wstring Tail;

            if (!Result)
                return E_POINTER;
            if (m_Token.Empty())
            {
                HRESULT Status = ParametersText(m_Parameters.Get(), L',', false, Tail);
                if (FAILED(Status))
                    return Status;
            }
            else
            {
                Tail.assign(m_Token.View());
            }
            Text.assign(m_Scheme.View());
            if (!Tail.empty())
            {
                Text.push_back(L' ');
                Text.append(Tail);
            }
            return rt::MakeString(Text, Result);
        }

    private:
        rt::String m_Scheme;
        rt::String m_Token;
        rt::ComPtr<ParameterVector> m_Parameters;
    };

    HRESULT
    MakeCredentials(
        _In_ std::wstring_view Scheme,
        _In_ std::wstring_view Token,
        _Out_ rt::ComPtr<CredentialsObject> &Result)
    {
        Result = rt::Make<CredentialsObject>();
        if (!Result)
            return E_OUTOFMEMORY;
        return Result->Initialize(Scheme, Token);
    }

    /* token68: letters, digits and -._~+/ followed by any number of '=' */
    size_t
    Token68End(
        _In_ std::wstring_view Text,
        _In_ size_t Position)
    {
        const size_t Start = Position;

        while (Position < Text.size())
        {
            const wchar_t Char = Text[Position];
            if ((Char >= L'a' && Char <= L'z') || (Char >= L'A' && Char <= L'Z') || (Char >= L'0' && Char <= L'9') ||
                Char == L'-' || Char == L'.' || Char == L'_' || Char == L'~' || Char == L'+' || Char == L'/')
                Position++;
            else
                break;
        }
        if (Position == Start)
            return Start;
        while (Position < Text.size() && Text[Position] == L'=')
            Position++;
        return Position;
    }

    /* name=value pairs separated by commas; every pair needs a value */
    bool
    ParseAuthParameters(
        _In_ std::wstring_view Text,
        _In_ size_t Position,
        _In_ ParameterVector *Parameters)
    {
        while (true)
        {
            const size_t NameEnd = TokenEnd(Text, Position);
            const size_t Equals = SkipSpace(Text, NameEnd);
            if (NameEnd == Position || Equals >= Text.size() || Text[Equals] != L'=')
                return false;
            rt::ComPtr<wwhh::IHttpNameValueHeaderValue> Item;
            if (!ParseNameValue(Text, &Position, Item.Put()) || FAILED(Parameters->Append(Item.Get())))
                return false;
            Position = SkipSpace(Text, Position);
            if (Position == Text.size())
                return true;
            if (Text[Position] != L',')
                return false;
            Position = SkipSpace(Text, Position + 1);
        }
    }

    class NameValueFactory final
        : public rt::ActivationFactory<NameValueFactory, wwhh::IHttpNameValueHeaderValueFactory, wwhh::IHttpNameValueHeaderValueStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Web.Http.Headers.HttpNameValueHeaderValue"; }

        STDMETHODIMP
        CreateFromName(
            _In_ HSTRING Name,
            _COM_Outptr_ wwhh::IHttpNameValueHeaderValue **Value) override
        {
            return CreateFromNameWithValue(Name, nullptr, Value);
        }

        STDMETHODIMP
        CreateFromNameWithValue(
            _In_ HSTRING Name,
            _In_opt_ HSTRING Value,
            _COM_Outptr_ wwhh::IHttpNameValueHeaderValue **Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            if (!HttpIsToken(rt::View(Name)))
                return HttpOriginate(E_INVALIDARG, L"name");
            return MakeNameValue(rt::View(Name), rt::View(Value), Result);
        }

        STDMETHODIMP
        Parse(
            _In_ HSTRING Input,
            _COM_Outptr_ wwhh::IHttpNameValueHeaderValue **Result) override
        {
            boolean Parsed;

            HRESULT Status = TryParse(Input, Result, &Parsed);
            if (FAILED(Status))
                return Status;
            return Parsed ? S_OK : HttpOriginate(E_INVALIDARG, L"input");
        }

        STDMETHODIMP
        TryParse(
            _In_ HSTRING Input,
            _COM_Outptr_result_maybenull_ wwhh::IHttpNameValueHeaderValue **Result,
            _Out_ boolean *Parsed) override
        {
            if (!Result || !Parsed)
                return E_POINTER;
            *Result = nullptr;
            *Parsed = FALSE;

            const std::wstring_view Text = rt::View(Input);
            size_t Position = SkipSpace(Text, 0);
            rt::ComPtr<wwhh::IHttpNameValueHeaderValue> Item;
            if (!ParseNameValue(Text, &Position, Item.Put()) || SkipSpace(Text, Position) != Text.size())
                return S_OK;
            *Result = Item.Detach();
            *Parsed = TRUE;
            return S_OK;
        }
    };

    class MediaTypeFactory final
        : public rt::ActivationFactory<MediaTypeFactory, wwhh::IHttpMediaTypeHeaderValueFactory, wwhh::IHttpMediaTypeHeaderValueStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Web.Http.Headers.HttpMediaTypeHeaderValue"; }

        STDMETHODIMP
        Create(
            _In_ HSTRING MediaType,
            _COM_Outptr_ wwhh::IHttpMediaTypeHeaderValue **Value) override
        {
            if (!Value)
                return E_POINTER;
            return HttpCreateMediaType(rt::View(MediaType), Value);
        }

        STDMETHODIMP
        Parse(
            _In_ HSTRING Input,
            _COM_Outptr_ wwhh::IHttpMediaTypeHeaderValue **Result) override
        {
            boolean Parsed;

            HRESULT Status = TryParse(Input, Result, &Parsed);
            if (FAILED(Status))
                return Status;
            return Parsed ? S_OK : HttpOriginate(E_INVALIDARG, L"input");
        }

        STDMETHODIMP
        TryParse(
            _In_ HSTRING Input,
            _COM_Outptr_result_maybenull_ wwhh::IHttpMediaTypeHeaderValue **Result,
            _Out_ boolean *Parsed) override
        {
            if (!Result || !Parsed)
                return E_POINTER;
            *Parsed = HttpParseMediaType(rt::View(Input), Result);
            return S_OK;
        }
    };

    class CredentialsFactory final
        : public rt::ActivationFactory<CredentialsFactory, wwhh::IHttpCredentialsHeaderValueFactory, wwhh::IHttpCredentialsHeaderValueStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Web.Http.Headers.HttpCredentialsHeaderValue"; }

        STDMETHODIMP
        CreateFromScheme(
            _In_ HSTRING Scheme,
            _COM_Outptr_ wwhh::IHttpCredentialsHeaderValue **Value) override
        {
            return CreateFromSchemeWithToken(Scheme, nullptr, Value);
        }

        STDMETHODIMP
        CreateFromSchemeWithToken(
            _In_ HSTRING Scheme,
            _In_opt_ HSTRING Token,
            _COM_Outptr_ wwhh::IHttpCredentialsHeaderValue **Value) override
        {
            rt::ComPtr<CredentialsObject> Created;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (!HttpIsToken(rt::View(Scheme)))
                return HttpOriginate(E_INVALIDARG, L"scheme");
            HRESULT Status = MakeCredentials(rt::View(Scheme), rt::View(Token), Created);
            if (FAILED(Status))
                return Status;
            *Value = Created.Detach();
            return S_OK;
        }

        STDMETHODIMP
        Parse(
            _In_ HSTRING Input,
            _COM_Outptr_ wwhh::IHttpCredentialsHeaderValue **Result) override
        {
            boolean Parsed;

            HRESULT Status = TryParse(Input, Result, &Parsed);
            if (FAILED(Status))
                return Status;
            return Parsed ? S_OK : HttpOriginate(E_INVALIDARG, L"input");
        }

        STDMETHODIMP
        TryParse(
            _In_ HSTRING Input,
            _COM_Outptr_result_maybenull_ wwhh::IHttpCredentialsHeaderValue **Result,
            _Out_ boolean *Parsed) override
        {
            if (!Result || !Parsed)
                return E_POINTER;
            *Parsed = HttpParseCredentials(rt::View(Input), Result);
            return S_OK;
        }
    };
}

HRESULT
HttpCreateMediaType(
    _In_ std::wstring_view MediaType,
    _COM_Outptr_ wwhh::IHttpMediaTypeHeaderValue **Value)
{
    *Value = nullptr;
    rt::ComPtr<MediaTypeObject> Created = rt::Make<MediaTypeObject>();
    if (!Created)
        return E_OUTOFMEMORY;
    HRESULT Status = Created->Initialize(MediaType);
    if (FAILED(Status))
        return Status;
    *Value = Created.Detach();
    return S_OK;
}

bool
HttpParseMediaType(
    _In_ std::wstring_view Text,
    _Out_opt_ wwhh::IHttpMediaTypeHeaderValue **Value)
{
    rt::ComPtr<MediaTypeObject> Created;

    if (Value)
        *Value = nullptr;

    size_t Position = SkipSpace(Text, 0);
    const size_t TypeEnd = TokenEnd(Text, Position);
    if (TypeEnd == Position)
        return false;
    size_t Slash = SkipSpace(Text, TypeEnd);
    if (Slash >= Text.size() || Text[Slash] != L'/')
        return false;
    const size_t SubtypeStart = SkipSpace(Text, Slash + 1);
    const size_t SubtypeEnd = TokenEnd(Text, SubtypeStart);
    if (SubtypeEnd == SubtypeStart)
        return false;

    std::wstring MediaType(Text.substr(Position, TypeEnd - Position));
    MediaType.push_back(L'/');
    MediaType.append(Text.substr(SubtypeStart, SubtypeEnd - SubtypeStart));

    Created = rt::Make<MediaTypeObject>();
    if (!Created || FAILED(Created->Initialize(MediaType)))
        return false;
    Position = SubtypeEnd;
    if (!ParseParameters(Text, &Position, L';', Created->Parameters()))
        return false;
    if (SkipSpace(Text, Position) != Text.size())
        return false;
    if (Value)
        *Value = Created.Detach();
    return true;
}

bool
HttpParseCredentials(
    _In_ std::wstring_view Text,
    _Out_opt_ wwhh::IHttpCredentialsHeaderValue **Value)
{
    rt::ComPtr<CredentialsObject> Created;

    if (Value)
        *Value = nullptr;

    const size_t Start = SkipSpace(Text, 0);
    const size_t SchemeEnd = TokenEnd(Text, Start);
    if (SchemeEnd == Start)
        return false;
    const std::wstring_view Scheme = Text.substr(Start, SchemeEnd - Start);
    const size_t Rest = SkipSpace(Text, SchemeEnd);

    if (Rest == Text.size())
    {
        if (FAILED(MakeCredentials(Scheme, std::wstring_view(), Created)))
            return false;
    }
    else
    {
        if (Rest == SchemeEnd)
            return false;
        if (FAILED(MakeCredentials(Scheme, std::wstring_view(), Created)))
            return false;
        if (!ParseAuthParameters(Text, Rest, Created->Parameters()))
        {
            Created->Parameters()->Clear();
            const size_t TokenStop = Token68End(Text, Rest);
            if (TokenStop == Rest || SkipSpace(Text, TokenStop) != Text.size())
                return false;
            if (FAILED(MakeCredentials(Scheme, Text.substr(Rest, TokenStop - Rest), Created)))
                return false;
        }
    }
    if (Value)
        *Value = Created.Detach();
    return true;
}

HRESULT
HttpCreateMediaTypeFactory(
    _COM_Outptr_ IActivationFactory **Factory)
{
    return rt::CreateFactory<MediaTypeFactory>(Factory);
}

HRESULT
HttpCreateCredentialsFactory(
    _COM_Outptr_ IActivationFactory **Factory)
{
    return rt::CreateFactory<CredentialsFactory>(Factory);
}

HRESULT
HttpCreateNameValueFactory(
    _COM_Outptr_ IActivationFactory **Factory)
{
    return rt::CreateFactory<NameValueFactory>(Factory);
}
