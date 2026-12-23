/*
 * PROJECT:     ReactOS Internet Runtime Utilities
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Foundation.Uri over the IUri parser of urlmon
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "iertutil.hpp"

namespace
{
    /* How a Uri reads its text; relative references are parsed the same way but may lack a scheme */
    const DWORD UriParseFlags = Uri_CREATE_ALLOW_IMPLICIT_FILE_SCHEME | Uri_CREATE_NO_DECODE_EXTRA_INFO |
                                Uri_CREATE_CANONICALIZE | Uri_CREATE_CRACK_UNKNOWN_SCHEMES |
                                Uri_CREATE_PRE_PROCESS_HTML_URI | Uri_CREATE_NO_IE_SETTINGS |
                                Uri_CREATE_NORMALIZE_INTL_CHARACTERS;
    const DWORD RelativeParseFlags = UriParseFlags | Uri_CREATE_ALLOW_RELATIVE;

    /* AbsoluteCanonicalUri and DisplayIri come from the raw text parsed again with extra info decoded */
    const DWORD CanonicalParseFlags = Uri_CREATE_ALLOW_IMPLICIT_FILE_SCHEME | Uri_CREATE_CANONICALIZE |
                                      Uri_CREATE_CRACK_UNKNOWN_SCHEMES | Uri_CREATE_PRE_PROCESS_HTML_URI |
                                      Uri_CREATE_NO_IE_SETTINGS | Uri_CREATE_NORMALIZE_INTL_CHARACTERS |
                                      Uri_CREATE_CANONICALIZE_ABSOLUTE;

    /* The text properties a Uri keeps once read */
    enum URI_TEXT
    {
        UriAbsolute = 0,
        UriDisplay,
        UriDomain,
        UriExtension,
        UriFragment,
        UriHost,
        UriPassword,
        UriPath,
        UriQuery,
        UriRaw,
        UriScheme,
        UriUserName,
        UriIdnHost,
        UriTextCount
    };

    struct URI_TEXT_SOURCE
    {
        Uri_PROPERTY Property;
        DWORD Flags;
    };

    /* Host names show as Unicode everywhere except in the IDN host Suspicious compares against */
    const URI_TEXT_SOURCE TextSources[UriTextCount] = {
        { Uri_PROPERTY_ABSOLUTE_URI, Uri_DISPLAY_NO_PUNYCODE },
        { Uri_PROPERTY_DISPLAY_URI, Uri_DISPLAY_NO_PUNYCODE },
        { Uri_PROPERTY_DOMAIN, Uri_DISPLAY_NO_PUNYCODE },
        { Uri_PROPERTY_EXTENSION, 0 },
        { Uri_PROPERTY_FRAGMENT, 0 },
        { Uri_PROPERTY_HOST, Uri_DISPLAY_NO_PUNYCODE },
        { Uri_PROPERTY_PASSWORD, 0 },
        { Uri_PROPERTY_PATH, 0 },
        { Uri_PROPERTY_QUERY, 0 },
        { Uri_PROPERTY_RAW_URI, 0 },
        { Uri_PROPERTY_SCHEME_NAME, 0 },
        { Uri_PROPERTY_USER_NAME, 0 },
        { Uri_PROPERTY_HOST, Uri_DISPLAY_IDN_HOST },
    };

    /* Parses text up to its first null, the way it reaches the parser as a C string */
    HRESULT
    ParseUri(
        _In_ HSTRING Text,
        _In_ DWORD Flags,
        _Outptr_ IUri **Parsed)
    {
        const wchar_t *Raw = WindowsGetStringRawBuffer(Text, nullptr);
        return CreateUri(Raw ? Raw : L"", Flags, 0, Parsed);
    }

    /* A string from a property BSTR, which may be null and is read up to its first null */
    HRESULT
    StringFromBstr(
        _In_opt_ BSTR Text,
        _Out_ rt::String &Out)
    {
        const wchar_t *Source = Text ? Text : L"";
        return Out.Set(std::wstring_view(Source, wcslen(Source)));
    }

    /* Parses the raw text of any Uri implementation again */
    HRESULT
    ReparseUri(
        _In_ wf::IUriRuntimeClass *Source,
        _Outptr_ IUri **Parsed)
    {
        rt::String Raw;
        HRESULT Status = Source->get_RawUri(Raw.Put());
        if (FAILED(Status))
            return Status;
        return ParseUri(Raw.Get(), UriParseFlags, Parsed);
    }

    HRESULT MakeUri(IUri *Parsed, wf::IUriRuntimeClass **Instance);

    /* The Uri for Relative resolved against Base */
    HRESULT
    CombineWith(
        _In_ IUri *Base,
        _In_ HSTRING Relative,
        _Outptr_ wf::IUriRuntimeClass **Instance)
    {
        rt::ComPtr<IUri> Reference, Combined;
        HRESULT Status = ParseUri(Relative, RelativeParseFlags, Reference.Put());
        if (FAILED(Status))
            return Status;
        Status = CoInternetCombineIUri(Base, Reference.Get(), 0, Combined.Put(), 0);
        if (FAILED(Status))
            return Status;
        return MakeUri(Combined.Get(), Instance);
    }

    class Uri final : public rt::Object<Uri, wf::IUriRuntimeClass, wf::IUriRuntimeClassWithAbsoluteCanonicalUri, wf::IStringable>
    {
    public:
        static constexpr ULONG WeakReferenceSlot = 1;
        static const wchar_t *ClassName() { return L"Windows.Foundation.Uri"; }

        explicit Uri(
            _In_ IUri *Parsed) noexcept : m_Parsed(Parsed)
        {
        }

        STDMETHODIMP get_AbsoluteUri(HSTRING *Value) override { return Text(UriAbsolute, Value); }
        STDMETHODIMP get_DisplayUri(HSTRING *Value) override { return Text(UriDisplay, Value); }
        STDMETHODIMP get_Domain(HSTRING *Value) override { return Text(UriDomain, Value); }
        STDMETHODIMP get_Extension(HSTRING *Value) override { return Text(UriExtension, Value); }
        STDMETHODIMP get_Fragment(HSTRING *Value) override { return Text(UriFragment, Value); }
        STDMETHODIMP get_Host(HSTRING *Value) override { return Text(UriHost, Value); }
        STDMETHODIMP get_Password(HSTRING *Value) override { return Text(UriPassword, Value); }
        STDMETHODIMP get_Path(HSTRING *Value) override { return Text(UriPath, Value); }
        STDMETHODIMP get_Query(HSTRING *Value) override { return Text(UriQuery, Value); }
        STDMETHODIMP get_RawUri(HSTRING *Value) override { return Text(UriRaw, Value); }
        STDMETHODIMP get_SchemeName(HSTRING *Value) override { return Text(UriScheme, Value); }
        STDMETHODIMP get_UserName(HSTRING *Value) override { return Text(UriUserName, Value); }
        STDMETHODIMP ToString(HSTRING *Value) override { return Text(UriAbsolute, Value); }

        STDMETHODIMP
        get_QueryParsed(
            wf::IWwwFormUrlDecoderRuntimeClass **Decoder) override
        {
            if (!Decoder)
                return E_POINTER;
            *Decoder = nullptr;

            std::lock_guard<std::mutex> Guard(m_Lock);
            if (!m_Decoder)
            {
                rt::String Query;
                HRESULT Status = TextLocked(UriQuery, Query);
                if (SUCCEEDED(Status))
                    Status = IuCreateDecoder(Query.Get(), m_Decoder.Put());
                if (FAILED(Status))
                    return Status;
            }
            return m_Decoder.CopyTo(Decoder);
        }

        /* The first read hands back what the parser said, so a URI without a port answers S_FALSE once */
        STDMETHODIMP
        get_Port(
            INT32 *Port) override
        {
            if (!Port)
                return E_POINTER;
            *Port = 0;

            std::lock_guard<std::mutex> Guard(m_Lock);
            HRESULT Status = S_OK;
            if (!m_PortReady)
            {
                DWORD Value = 0;
                Status = m_Parsed->GetPort(&Value);
                if (FAILED(Status))
                    return Status;
                m_Port = static_cast<INT32>(Value);
                m_PortReady = true;
            }
            *Port = m_Port;
            return Status;
        }

        /* A host whose IDN form differs from its Unicode form may be spoofing another */
        STDMETHODIMP
        get_Suspicious(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = FALSE;

            std::lock_guard<std::mutex> Guard(m_Lock);
            rt::String Idn, Unicode;
            HRESULT Status = TextLocked(UriIdnHost, Idn);
            if (SUCCEEDED(Status))
                Status = TextLocked(UriHost, Unicode);
            if (FAILED(Status))
                return Status;
            *Value = Idn.View() != Unicode.View();
            return S_OK;
        }

        STDMETHODIMP
        Equals(
            wf::IUriRuntimeClass *Other,
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = FALSE;
            if (!Other)
                return E_POINTER;

            rt::ComPtr<IUri> Parsed;
            HRESULT Status = ReparseUri(Other, Parsed.Put());
            if (FAILED(Status))
                return Status;
            BOOL Equal = FALSE;
            Status = m_Parsed->IsEqual(Parsed.Get(), &Equal);
            if (FAILED(Status))
                return Status;
            *Value = Equal == TRUE;
            return S_OK;
        }

        STDMETHODIMP
        CombineUri(
            HSTRING Relative,
            wf::IUriRuntimeClass **Instance) override
        {
            if (!Instance)
                return E_POINTER;
            *Instance = nullptr;
            if (!Relative)
                return E_POINTER;

            rt::ComPtr<IUri> Base;
            HRESULT Status = ReparseUri(this, Base.Put());
            if (FAILED(Status))
                return Status;
            return CombineWith(Base.Get(), Relative, Instance);
        }

        STDMETHODIMP
        get_AbsoluteCanonicalUri(
            HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            std::lock_guard<std::mutex> Guard(m_Lock);
            const HRESULT Status = CanonicalForms();
            if (FAILED(Status))
                return Status;
            return m_AbsoluteCanonical.CopyTo(Value);
        }

        STDMETHODIMP
        get_DisplayIri(
            HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            std::lock_guard<std::mutex> Guard(m_Lock);
            const HRESULT Status = CanonicalForms();
            if (FAILED(Status))
                return Status;
            return m_DisplayIri.CopyTo(Value);
        }

    private:
        HRESULT
        Text(
            _In_ URI_TEXT Which,
            _Out_ HSTRING *Value)
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;

            std::lock_guard<std::mutex> Guard(m_Lock);
            rt::String Result;
            const HRESULT Status = TextLocked(Which, Result);
            if (FAILED(Status))
                return Status;
            *Value = Result.Detach();
            return S_OK;
        }

        /* Reads a text property the first time it is asked for; failures are not kept */
        HRESULT
        TextLocked(
            _In_ URI_TEXT Which,
            _Out_ rt::String &Value)
        {
            if (!m_TextReady[Which])
            {
                BSTR Property = nullptr;
                HRESULT Status = m_Parsed->GetPropertyBSTR(TextSources[Which].Property, &Property, TextSources[Which].Flags);
                if (SUCCEEDED(Status))
                    Status = StringFromBstr(Property, m_Texts[Which]);
                SysFreeString(Property);
                if (FAILED(Status))
                    return Status;
                m_TextReady[Which] = true;
            }
            Value = m_Texts[Which];
            return S_OK;
        }

        HRESULT
        CanonicalForms()
        {
            if (m_CanonicalReady)
                return S_OK;

            rt::String Raw;
            rt::ComPtr<IUri> Canonical;
            BSTR Absolute = nullptr, Display = nullptr;
            HRESULT Status = TextLocked(UriRaw, Raw);
            if (SUCCEEDED(Status))
                Status = ParseUri(Raw.Get(), CanonicalParseFlags, Canonical.Put());
            if (SUCCEEDED(Status))
                Status = Canonical->GetPropertyBSTR(Uri_PROPERTY_ABSOLUTE_URI, &Absolute, Uri_PUNYCODE_IDN_HOST);
            if (SUCCEEDED(Status))
                Status = StringFromBstr(Absolute, m_AbsoluteCanonical);
            if (SUCCEEDED(Status))
                Status = Canonical->GetPropertyBSTR(Uri_PROPERTY_DISPLAY_URI, &Display, Uri_DISPLAY_NO_PUNYCODE);
            if (SUCCEEDED(Status))
                Status = StringFromBstr(Display, m_DisplayIri);
            SysFreeString(Absolute);
            SysFreeString(Display);
            if (SUCCEEDED(Status))
                m_CanonicalReady = true;
            return Status;
        }

        rt::ComPtr<IUri> m_Parsed;
        std::mutex m_Lock;
        rt::String m_Texts[UriTextCount];
        bool m_TextReady[UriTextCount] = {};
        rt::String m_AbsoluteCanonical;
        rt::String m_DisplayIri;
        bool m_CanonicalReady = false;
        INT32 m_Port = 0;
        bool m_PortReady = false;
        rt::ComPtr<wf::IWwwFormUrlDecoderRuntimeClass> m_Decoder;
    };

    HRESULT
    MakeUri(
        _In_ IUri *Parsed,
        _Outptr_ wf::IUriRuntimeClass **Instance)
    {
        return rt::MakeAs<wf::IUriRuntimeClass>(new (std::nothrow) Uri(Parsed), Instance);
    }

    class UriFactory final : public rt::ActivationFactory<UriFactory, wf::IUriRuntimeClassFactory, wf::IUriEscapeStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.Uri"; }

        STDMETHODIMP
        CreateUri(
            HSTRING Text,
            wf::IUriRuntimeClass **Instance) override
        {
            if (!Instance)
                return E_POINTER;
            *Instance = nullptr;
            if (!Text)
                return E_POINTER;

            rt::ComPtr<IUri> Parsed;
            const HRESULT Status = ParseUri(Text, UriParseFlags, Parsed.Put());
            if (FAILED(Status))
                return Status;
            return MakeUri(Parsed.Get(), Instance);
        }

        STDMETHODIMP
        CreateWithRelativeUri(
            HSTRING Base,
            HSTRING Relative,
            wf::IUriRuntimeClass **Instance) override
        {
            if (!Instance)
                return E_POINTER;
            *Instance = nullptr;
            if (!Base || !Relative)
                return E_POINTER;

            rt::ComPtr<IUri> Parsed;
            const HRESULT Status = ParseUri(Base, UriParseFlags, Parsed.Put());
            if (FAILED(Status))
                return Status;
            return CombineWith(Parsed.Get(), Relative, Instance);
        }

        STDMETHODIMP
        UnescapeComponent(
            HSTRING Text,
            HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (rt::HasEmbeddedNull(Text))
                return E_INVALIDARG;

            try
            {
                std::wstring Unescaped;
                const HRESULT Status = IuUnescapeComponent(rt::View(Text), Unescaped);
                if (FAILED(Status))
                    return Status;
                return rt::MakeString(Unescaped, Value);
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        EscapeComponent(
            HSTRING Text,
            HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (rt::HasEmbeddedNull(Text))
                return E_INVALIDARG;

            try
            {
                std::wstring Escaped;
                const HRESULT Status = IuEscapeComponent(rt::View(Text), Escaped);
                if (FAILED(Status))
                    return Status;
                return rt::MakeString(Escaped, Value);
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }
    };
}

HRESULT
IuCreateUriFactory(
    IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<UriFactory>(Factory);
}
