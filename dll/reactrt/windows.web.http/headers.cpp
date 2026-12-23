/*
 * PROJECT:     ReactOS Web Runtime
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Request, response and content header collections
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.web.http.hpp"

/* Largest number of seconds a TimeSpan can hold */
static constexpr UINT64 MaxSeconds = INT64_MAX / 10000000;

/* How a known header's value is checked when it is added with validation */
enum class HeaderSyntax
{
    Text,
    List,
    TokenList,
    Products,
    Date,
    Number64,
    Number32,
    Seconds,
    Uri,
    MediaType,
    Credentials,
    Base64,
    Host
};

struct KnownHeader
{
    PCWSTR Name;
    PCWSTR Separator;
    HeaderSyntax Syntax;
};

static constexpr KnownHeader KnownHeaders[] = {
    { L"Accept", L", ", HeaderSyntax::List },
    { L"Accept-Encoding", L", ", HeaderSyntax::List },
    { L"Accept-Language", L", ", HeaderSyntax::List },
    { L"Age", L", ", HeaderSyntax::Seconds },
    { L"Allow", L", ", HeaderSyntax::TokenList },
    { L"Authorization", L", ", HeaderSyntax::Credentials },
    { L"Cache-Control", L", ", HeaderSyntax::List },
    { L"Connection", L", ", HeaderSyntax::TokenList },
    { L"Content-Disposition", L", ", HeaderSyntax::Text },
    { L"Content-Encoding", L", ", HeaderSyntax::TokenList },
    { L"Content-Language", L", ", HeaderSyntax::TokenList },
    { L"Content-Length", L", ", HeaderSyntax::Number64 },
    { L"Content-Location", L", ", HeaderSyntax::Uri },
    { L"Content-MD5", L", ", HeaderSyntax::Base64 },
    { L"Content-Range", L", ", HeaderSyntax::Text },
    { L"Content-Type", L", ", HeaderSyntax::MediaType },
    { L"Cookie", L"; ", HeaderSyntax::List },
    { L"Date", L", ", HeaderSyntax::Date },
    { L"Expect", L", ", HeaderSyntax::List },
    { L"Expires", L", ", HeaderSyntax::Date },
    { L"From", L", ", HeaderSyntax::Text },
    { L"Host", L", ", HeaderSyntax::Host },
    { L"If-Modified-Since", L", ", HeaderSyntax::Date },
    { L"If-Unmodified-Since", L", ", HeaderSyntax::Date },
    { L"Last-Modified", L", ", HeaderSyntax::Date },
    { L"Location", L", ", HeaderSyntax::Uri },
    { L"Max-Forwards", L", ", HeaderSyntax::Number32 },
    { L"Proxy-Authenticate", L", ", HeaderSyntax::List },
    { L"Proxy-Authorization", L", ", HeaderSyntax::Credentials },
    { L"Referer", L", ", HeaderSyntax::Uri },
    { L"Retry-After", L", ", HeaderSyntax::Text },
    { L"Transfer-Encoding", L", ", HeaderSyntax::List },
    { L"User-Agent", L" ", HeaderSyntax::Products },
    { L"WWW-Authenticate", L", ", HeaderSyntax::List },
};

static constexpr PCWSTR ContentHeaderNames[] = {
    L"Content-Disposition", L"Content-Encoding", L"Content-Language", L"Content-Length", L"Content-Location",
    L"Content-MD5",         L"Content-Range",    L"Content-Type",     L"Expires",        L"Last-Modified",
};

static const KnownHeader *
FindKnownHeader(
    _In_ std::wstring_view Name)
{
    for (const KnownHeader &Header : KnownHeaders)
    {
        if (HttpEqualsNoCase(Header.Name, Name))
            return &Header;
    }
    return nullptr;
}

bool
HttpIsContentHeader(
    _In_ std::wstring_view Name)
{
    for (PCWSTR Known : ContentHeaderNames)
    {
        if (HttpEqualsNoCase(Known, Name))
            return true;
    }
    return false;
}

/* Calls Visit for each comma separated element, skipping empty ones; false stops the walk */
template <class Visitor>
static bool
ForEachElement(
    _In_ std::wstring_view Text,
    _In_ Visitor Visit)
{
    bool Any = false;

    while (true)
    {
        const size_t Comma = Text.find(L',');
        const std::wstring_view Element = HttpTrim(Text.substr(0, Comma));
        if (!Element.empty())
        {
            Any = true;
            if (!Visit(Element))
                return false;
        }
        if (Comma == std::wstring_view::npos)
            break;
        Text.remove_prefix(Comma + 1);
    }
    return Any;
}

/* User-Agent style: product tokens with an optional version, and comments in parentheses */
static bool
CheckProducts(
    _In_ std::wstring_view Text)
{
    bool Any = false;

    Text = HttpTrim(Text);
    while (!Text.empty())
    {
        if (Text.front() == L'(')
        {
            int Depth = 0;
            size_t Index = 0;
            for (; Index < Text.size(); Index++)
            {
                if (Text[Index] == L'(')
                    Depth++;
                else if (Text[Index] == L')' && --Depth == 0)
                    break;
            }
            if (Depth)
                return false;
            Text.remove_prefix(Index + 1);
        }
        else
        {
            size_t End = Text.find_first_of(L" \t");
            std::wstring_view Product = Text.substr(0, End);
            const size_t Slash = Product.find(L'/');
            if (!HttpIsToken(Product.substr(0, Slash)))
                return false;
            if (Slash != std::wstring_view::npos && !HttpIsToken(Product.substr(Slash + 1)))
                return false;
            Text.remove_prefix(End == std::wstring_view::npos ? Text.size() : End);
        }
        Any = true;
        Text = HttpTrim(Text);
    }
    return Any;
}

static bool
CheckSyntax(
    _In_ HeaderSyntax Syntax,
    _In_ std::wstring_view Value)
{
    UINT64 Number;
    wf::DateTime Date;
    std::vector<BYTE> Bytes;

    switch (Syntax)
    {
        case HeaderSyntax::Text:
            return true;
        case HeaderSyntax::List:
            return !HttpTrim(Value).empty();
        case HeaderSyntax::TokenList:
            return ForEachElement(Value, [](std::wstring_view Element) { return HttpIsToken(Element); });
        case HeaderSyntax::Products:
            return CheckProducts(Value);
        case HeaderSyntax::Date:
            return HttpParseDate(Value, &Date);
        case HeaderSyntax::Number64:
            return HttpParseNumber(Value, UINT64_MAX, &Number);
        case HeaderSyntax::Number32:
            return HttpParseNumber(Value, UINT32_MAX, &Number);
        case HeaderSyntax::Seconds:
            return HttpParseNumber(Value, MaxSeconds, &Number);
        case HeaderSyntax::Uri:
            return !HttpTrim(Value).empty();
        case HeaderSyntax::MediaType:
            return HttpParseMediaType(Value, nullptr);
        case HeaderSyntax::Credentials:
            return HttpParseCredentials(Value, nullptr);
        case HeaderSyntax::Base64:
            return HttpDecodeBase64(Value, Bytes);
        case HeaderSyntax::Host:
            Value = HttpTrim(Value);
            return !Value.empty() && Value.find_first_of(L" \t,/") == std::wstring_view::npos;
    }
    return false;
}

/*
 * The headers of one collection in the order they were added. A header set through a typed property
 * keeps the value object, so changes made to that object show up in the header text.
 */
class HeaderStore
{
public:
    struct Entry
    {
        std::wstring Name;
        std::wstring Value;
        rt::ComPtr<IInspectable> Parsed;
    };

    explicit HeaderStore(
        _In_ HeaderOwner Owner) : m_Owner(Owner)
    {
    }

    std::mutex Lock;

    Entry *
    Find(
        _In_ std::wstring_view Name)
    {
        for (Entry &Item : m_Entries)
        {
            if (HttpEqualsNoCase(Item.Name, Name))
                return &Item;
        }
        return nullptr;
    }

    static std::wstring
    TextOf(
        _In_ const Entry &Item)
    {
        std::wstring Text;

        if (!Item.Parsed)
            return Item.Value;
        HttpObjectText(Item.Parsed.Get(), Text);
        return Text;
    }

    std::vector<Entry> &Entries() { return m_Entries; }

    /* Content headers live on the content, every other header off it */
    HRESULT
    CheckAllowed(
        _In_ std::wstring_view Name)
    {
        const bool Content = HttpIsContentHeader(Name);

        if ((m_Owner == HeaderOwner::Content) != Content)
            return HttpOriginate(E_ILLEGAL_METHOD_CALL, nullptr);
        return S_OK;
    }

    HRESULT
    Append(
        _In_ std::wstring_view Name,
        _In_ std::wstring_view Value)
    {
        HRESULT Status = CheckAllowed(Name);
        if (FAILED(Status))
            return Status;
        if (!HttpIsToken(Name))
            return HttpOriginate(E_INVALIDARG, L"name");
        if (!HttpIsValueText(Value))
            return HttpOriginate(E_INVALIDARG, L"value");

        std::scoped_lock Guard(Lock);
        Entry *Existing = Find(Name);
        const KnownHeader *Known = FindKnownHeader(Name);
        std::wstring Combined = Existing ? TextOf(*Existing) : std::wstring();
        if (!Combined.empty())
            Combined.append(Known ? Known->Separator : L", ");
        Combined.append(Value);
        if (Known && !CheckSyntax(Known->Syntax, Combined))
            return HttpOriginate(E_INVALIDARG, L"value");
        return Store(Existing, Name, std::move(Combined));
    }

    /* Only the name is checked; the value goes in as it is */
    HRESULT
    AppendRaw(
        _In_ std::wstring_view Name,
        _In_ std::wstring_view Value)
    {
        HRESULT Status = CheckAllowed(Name);
        if (FAILED(Status))
            return Status;
        if (!HttpIsToken(Name))
            return E_INVALIDARG;

        std::scoped_lock Guard(Lock);
        Entry *Existing = Find(Name);
        const KnownHeader *Known = FindKnownHeader(Name);
        std::wstring Combined = Existing ? TextOf(*Existing) : std::wstring();
        if (!Combined.empty())
            Combined.append(Known ? Known->Separator : L", ");
        Combined.append(Value);
        return Store(Existing, Name, std::move(Combined));
    }

    /* Replaces a header with a text value, or removes it when Value is null */
    HRESULT
    Set(
        _In_ std::wstring_view Name,
        _In_opt_ const std::wstring *Value)
    {
        std::scoped_lock Guard(Lock);
        Remove(Name);
        if (!Value)
            return S_OK;
        return Store(nullptr, Name, *Value);
    }

    /* Replaces a header with a value object, or removes it when Object is null */
    HRESULT
    SetObject(
        _In_ std::wstring_view Name,
        _In_opt_ IInspectable *Object)
    {
        std::scoped_lock Guard(Lock);
        Remove(Name);
        if (!Object)
            return S_OK;
        try
        {
            m_Entries.push_back(Entry{ std::wstring(Name), std::wstring(), rt::ComPtr<IInspectable>(Object) });
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        return S_OK;
    }

    bool
    Remove(
        _In_ std::wstring_view Name)
    {
        for (auto Item = m_Entries.begin(); Item != m_Entries.end(); ++Item)
        {
            if (HttpEqualsNoCase(Item->Name, Name))
            {
                m_Entries.erase(Item);
                return true;
            }
        }
        return false;
    }

    HRESULT
    Text(
        _In_ std::wstring_view Name,
        _Out_ std::wstring &Value,
        _Out_ bool *Present)
    {
        std::scoped_lock Guard(Lock);
        Entry *Item = Find(Name);

        *Present = Item != nullptr;
        Value = Item ? TextOf(*Item) : std::wstring();
        return S_OK;
    }

    /* The value object of a header, made from its text the first time it is asked for */
    template <class Interface, class Parser>
    HRESULT
    Object(
        _In_ std::wstring_view Name,
        _In_ Parser Parse,
        _COM_Outptr_result_maybenull_ Interface **Value)
    {
        std::scoped_lock Guard(Lock);
        Entry *Item = Find(Name);

        *Value = nullptr;
        if (!Item)
            return S_OK;
        if (!Item->Parsed)
        {
            rt::ComPtr<Interface> Created;
            if (!Parse(std::wstring_view(Item->Value), Created.Put()) || !Created)
                return S_OK;
            Item->Parsed = Created.Get();
            Item->Value.clear();
        }
        return Item->Parsed->QueryInterface(__uuidof(Interface), reinterpret_cast<void **>(Value));
    }

    HRESULT
    Snapshot(
        _Out_ std::vector<std::pair<std::wstring, std::wstring>> &Headers)
    {
        std::scoped_lock Guard(Lock);

        try
        {
            Headers.clear();
            for (const Entry &Item : m_Entries)
                Headers.emplace_back(Item.Name, TextOf(Item));
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        return S_OK;
    }

private:
    HRESULT
    Store(
        _In_opt_ Entry *Existing,
        _In_ std::wstring_view Name,
        _In_ std::wstring Value)
    {
        try
        {
            if (Existing)
            {
                Existing->Value = std::move(Value);
                Existing->Parsed.Reset();
            }
            else
            {
                m_Entries.push_back(Entry{ std::wstring(Name), std::move(Value), nullptr });
            }
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        return S_OK;
    }

    HeaderOwner m_Owner;
    std::vector<Entry> m_Entries;
};

/* Private way back from a collection interface to the store behind it */
struct __declspec(uuid("6f3b0e8a-3c71-4d2e-9a55-1b0f7d6e2c41")) __declspec(novtable) IHeaderStoreAccess : IUnknown
{
    virtual HeaderStore *STDMETHODCALLTYPE Store() = 0;
};

namespace
{
    using HeaderEntries = std::vector<rt::MapEntry<HSTRING, HSTRING>>;

    HRESULT
    MakeEntries(
        _In_ HeaderStore &Store,
        _Out_ std::shared_ptr<const HeaderEntries> &Out)
    {
        std::vector<std::pair<std::wstring, std::wstring>> Headers;
        HRESULT Status = Store.Snapshot(Headers);
        if (FAILED(Status))
            return Status;

        try
        {
            auto Entries = std::make_shared<HeaderEntries>(Headers.size());
            for (size_t Index = 0; Index < Headers.size(); Index++)
            {
                Status = (*Entries)[Index].Key.Set(Headers[Index].first);
                if (SUCCEEDED(Status))
                {
                    rt::String Value;
                    Status = Value.Set(Headers[Index].second);
                    if (SUCCEEDED(Status))
                        Status = (*Entries)[Index].Value.Store(Value.Get(), false);
                }
                if (FAILED(Status))
                    return Status;
            }
            Out = std::move(Entries);
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        return S_OK;
    }

    HRESULT
    FindEntry(
        _In_ const HeaderEntries &Entries,
        _In_ HSTRING Key,
        _Out_ const rt::MapEntry<HSTRING, HSTRING> **Found)
    {
        *Found = nullptr;
        for (const auto &Entry : Entries)
        {
            if (HttpEqualsNoCase(Entry.Key.View(), rt::View(Key)))
            {
                *Found = &Entry;
                return S_OK;
            }
        }
        return E_BOUNDS;
    }

    /* A fixed copy of the headers handed out by GetView */
    class HeaderMapView final
        : public rt::Object<HeaderMapView, wfc::IMapView<HSTRING, HSTRING>, wfc::IIterable<HeaderPair *>>
    {
    public:
        static const wchar_t *ClassName() { return rt::InterfaceName<wfc::IMapView<HSTRING, HSTRING>>::Value; }

        explicit HeaderMapView(
            _In_ std::shared_ptr<const HeaderEntries> Entries) : m_Entries(std::move(Entries))
        {
        }

        STDMETHODIMP
        Lookup(
            _In_ HSTRING Key,
            _Out_ HSTRING *Value) override
        {
            const rt::MapEntry<HSTRING, HSTRING> *Entry;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            HRESULT Status = FindEntry(*m_Entries, Key, &Entry);
            if (FAILED(Status))
                return Status;
            return Entry->Value.CopyOut(Value);
        }

        STDMETHODIMP
        get_Size(
            _Out_ UINT32 *Size) override
        {
            if (!Size)
                return E_POINTER;
            *Size = static_cast<UINT32>(m_Entries->size());
            return S_OK;
        }

        STDMETHODIMP
        HasKey(
            _In_ HSTRING Key,
            _Out_ boolean *Found) override
        {
            const rt::MapEntry<HSTRING, HSTRING> *Entry;

            if (!Found)
                return E_POINTER;
            *Found = SUCCEEDED(FindEntry(*m_Entries, Key, &Entry));
            return S_OK;
        }

        STDMETHODIMP
        Split(
            _Out_ wfc::IMapView<HSTRING, HSTRING> **First,
            _Out_ wfc::IMapView<HSTRING, HSTRING> **Second) override
        {
            if (!First || !Second)
                return E_POINTER;
            *First = nullptr;
            *Second = nullptr;
            return S_OK;
        }

        STDMETHODIMP
        First(
            _COM_Outptr_ wfc::IIterator<HeaderPair *> **Iterator) override
        {
            if (!Iterator)
                return E_POINTER;
            return rt::MakeAs<wfc::IIterator<HeaderPair *>>(new (std::nothrow) rt::ListIterator<HSTRING, HSTRING>(m_Entries, true), Iterator);
        }

    private:
        std::shared_ptr<const HeaderEntries> m_Entries;
    };

    /* What every collection shares: the map, ToString and the two append methods */
    template <class Derived, class Typed>
    class HeaderCollection
        : public rt::Object<Derived, Typed, wfc::IMap<HSTRING, HSTRING>, wfc::IIterable<HeaderPair *>, wf::IStringable,
                            rt::Cloaked<IHeaderStoreAccess>>
    {
    public:
        explicit HeaderCollection(
            _In_ std::shared_ptr<HeaderStore> Store) : m_Store(std::move(Store))
        {
        }

        HeaderStore *STDMETHODCALLTYPE Store() override { return m_Store.get(); }

        STDMETHODIMP
        Append(
            _In_ HSTRING Name,
            _In_ HSTRING Value) override
        {
            return m_Store->Append(rt::View(Name), rt::View(Value));
        }

        STDMETHODIMP
        TryAppendWithoutValidation(
            _In_ HSTRING Name,
            _In_ HSTRING Value,
            _Out_ boolean *Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = SUCCEEDED(m_Store->AppendRaw(rt::View(Name), rt::View(Value)));
            return S_OK;
        }

        STDMETHODIMP
        Lookup(
            _In_ HSTRING Key,
            _Out_ HSTRING *Value) override
        {
            std::wstring Text;
            bool Present;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            m_Store->Text(rt::View(Key), Text, &Present);
            if (!Present)
                return E_BOUNDS;
            return rt::MakeString(Text, Value);
        }

        STDMETHODIMP
        get_Size(
            _Out_ UINT32 *Size) override
        {
            if (!Size)
                return E_POINTER;
            std::scoped_lock Guard(m_Store->Lock);
            *Size = static_cast<UINT32>(m_Store->Entries().size());
            return S_OK;
        }

        STDMETHODIMP
        HasKey(
            _In_ HSTRING Key,
            _Out_ boolean *Found) override
        {
            if (!Found)
                return E_POINTER;
            std::scoped_lock Guard(m_Store->Lock);
            *Found = m_Store->Find(rt::View(Key)) != nullptr;
            return S_OK;
        }

        STDMETHODIMP
        GetView(
            _COM_Outptr_ wfc::IMapView<HSTRING, HSTRING> **View) override
        {
            std::shared_ptr<const HeaderEntries> Entries;

            if (!View)
                return E_POINTER;
            *View = nullptr;
            HRESULT Status = MakeEntries(*m_Store, Entries);
            if (FAILED(Status))
                return Status;
            return rt::MakeAs<wfc::IMapView<HSTRING, HSTRING>>(new (std::nothrow) HeaderMapView(std::move(Entries)), View);
        }

        /* An existing header is dropped and the new value goes through Append */
        STDMETHODIMP
        Insert(
            _In_ HSTRING Key,
            _In_ HSTRING Value,
            _Out_ boolean *Replaced) override
        {
            if (!Replaced)
                return E_POINTER;
            *Replaced = FALSE;
            HRESULT Status = m_Store->CheckAllowed(rt::View(Key));
            if (FAILED(Status))
                return Status;
            {
                std::scoped_lock Guard(m_Store->Lock);
                *Replaced = m_Store->Remove(rt::View(Key));
            }
            return m_Store->Append(rt::View(Key), rt::View(Value));
        }

        STDMETHODIMP
        Remove(
            _In_ HSTRING Key) override
        {
            std::scoped_lock Guard(m_Store->Lock);
            return m_Store->Remove(rt::View(Key)) ? S_OK : E_BOUNDS;
        }

        STDMETHODIMP
        Clear() override
        {
            std::scoped_lock Guard(m_Store->Lock);
            m_Store->Entries().clear();
            return S_OK;
        }

        STDMETHODIMP
        First(
            _COM_Outptr_ wfc::IIterator<HeaderPair *> **Iterator) override
        {
            std::shared_ptr<const HeaderEntries> Entries;

            if (!Iterator)
                return E_POINTER;
            *Iterator = nullptr;
            HRESULT Status = MakeEntries(*m_Store, Entries);
            if (FAILED(Status))
                return Status;
            return rt::MakeAs<wfc::IIterator<HeaderPair *>>(new (std::nothrow) rt::ListIterator<HSTRING, HSTRING>(std::move(Entries), true), Iterator);
        }

        STDMETHODIMP
        ToString(
            _Out_ HSTRING *Value) override
        {
            std::wstring Text;

            if (!Value)
                return E_POINTER;
            HRESULT Status = HttpHeaderBlock(static_cast<wf::IStringable *>(this), Text);
            if (FAILED(Status))
                return Status;
            return rt::MakeString(Text, Value);
        }

    protected:
        /* Typed getters and setters for the common value kinds */
        HRESULT
        GetDate(
            _In_ PCWSTR Name,
            _COM_Outptr_result_maybenull_ wf::IReference<wf::DateTime> **Value)
        {
            std::wstring Text;
            wf::DateTime Date;
            bool Present;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            m_Store->Text(Name, Text, &Present);
            if (!Present || !HttpParseDate(Text, &Date))
                return S_OK;
            return HttpBoxDateTime(Date, Value);
        }

        HRESULT
        PutDate(
            _In_ PCWSTR Name,
            _In_opt_ wf::IReference<wf::DateTime> *Value)
        {
            wf::DateTime Date;

            if (!Value)
                return m_Store->Set(Name, nullptr);
            HRESULT Status = Value->get_Value(&Date);
            if (FAILED(Status))
                return Status;
            const std::wstring Text = HttpFormatDate(Date);
            return m_Store->Set(Name, &Text);
        }

        HRESULT
        GetNumber(
            _In_ PCWSTR Name,
            _In_ UINT64 Limit,
            _Out_ UINT64 *Number,
            _Out_ bool *Present)
        {
            std::wstring Text;

            *Number = 0;
            m_Store->Text(Name, Text, Present);
            if (*Present && !HttpParseNumber(Text, Limit, Number))
                *Present = false;
            return S_OK;
        }

        HRESULT
        PutText(
            _In_ PCWSTR Name,
            _In_opt_ const std::wstring *Text)
        {
            return m_Store->Set(Name, Text);
        }

        HRESULT
        GetUri(
            _In_ PCWSTR Name,
            _COM_Outptr_result_maybenull_ wf::IUriRuntimeClass **Value)
        {
            std::wstring Text;
            bool Present;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            m_Store->Text(Name, Text, &Present);
            if (!Present || FAILED(HttpCreateUri(HttpTrim(Text), Value)))
                return S_OK;
            return S_OK;
        }

        HRESULT
        PutUri(
            _In_ PCWSTR Name,
            _In_opt_ wf::IUriRuntimeClass *Value)
        {
            std::wstring Text;

            if (!Value)
                return m_Store->Set(Name, nullptr);
            HRESULT Status = HttpUriText(Value, Text);
            if (FAILED(Status))
                return Status;
            return m_Store->Set(Name, &Text);
        }

        template <class Interface>
        HRESULT
        PutObject(
            _In_ PCWSTR Name,
            _In_opt_ Interface *Value)
        {
            return m_Store->SetObject(Name, reinterpret_cast<IInspectable *>(Value));
        }

        template <class Collection>
        HRESULT
        GetList(
            _In_ PCWSTR Name,
            _COM_Outptr_ typename Collection::RtListInterface **Value);

        std::shared_ptr<HeaderStore> m_Store;
    };

    /* Runtime class names of the header value collections */
    template <class Interface>
    struct ListName;

#define HTTP_LIST_NAME(Interface, Name)                                                                                \
    template <>                                                                                                        \
    struct ListName<wwhh::Interface>                                                                                   \
    {                                                                                                                  \
        static constexpr const wchar_t *Value = L"Windows.Web.Http.Headers." Name;                                     \
    }

    HTTP_LIST_NAME(IHttpMediaTypeWithQualityHeaderValueCollection, L"HttpMediaTypeWithQualityHeaderValueCollection");
    HTTP_LIST_NAME(IHttpContentCodingWithQualityHeaderValueCollection, L"HttpContentCodingWithQualityHeaderValueCollection");
    HTTP_LIST_NAME(IHttpLanguageRangeWithQualityHeaderValueCollection, L"HttpLanguageRangeWithQualityHeaderValueCollection");
    HTTP_LIST_NAME(IHttpConnectionOptionHeaderValueCollection, L"HttpConnectionOptionHeaderValueCollection");
    HTTP_LIST_NAME(IHttpCookiePairHeaderValueCollection, L"HttpCookiePairHeaderValueCollection");
    HTTP_LIST_NAME(IHttpExpectationHeaderValueCollection, L"HttpExpectationHeaderValueCollection");
    HTTP_LIST_NAME(IHttpTransferCodingHeaderValueCollection, L"HttpTransferCodingHeaderValueCollection");
    HTTP_LIST_NAME(IHttpProductInfoHeaderValueCollection, L"HttpProductInfoHeaderValueCollection");
    HTTP_LIST_NAME(IHttpContentCodingHeaderValueCollection, L"HttpContentCodingHeaderValueCollection");
    HTTP_LIST_NAME(IHttpLanguageHeaderValueCollection, L"HttpLanguageHeaderValueCollection");
    HTTP_LIST_NAME(IHttpMethodHeaderValueCollection, L"HttpMethodHeaderValueCollection");
    HTTP_LIST_NAME(IHttpChallengeHeaderValueCollection, L"HttpChallengeHeaderValueCollection");
    HTTP_LIST_NAME(IHttpCacheDirectiveHeaderValueCollection, L"HttpCacheDirectiveHeaderValueCollection");

#undef HTTP_LIST_NAME

    /* Shared part of a typed value collection: it reads and adds to one header of its owner */
    template <class Derived, class Interface>
    class HeaderListBase : public rt::Object<Derived, Interface, wf::IStringable>
    {
    public:
        using RtListInterface = Interface;

        static const wchar_t *ClassName() { return ListName<Interface>::Value; }

        HeaderListBase(
            _In_ std::shared_ptr<HeaderStore> Store,
            _In_ PCWSTR Name) : m_Store(std::move(Store)), m_Name(Name)
        {
        }

        STDMETHODIMP
        ParseAdd(
            _In_ HSTRING Input) override
        {
            if (FAILED(m_Store->Append(m_Name, rt::View(Input))))
                return HttpOriginate(E_INVALIDARG, L"input");
            return S_OK;
        }

        STDMETHODIMP
        TryParseAdd(
            _In_ HSTRING Input,
            _Out_ boolean *Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = SUCCEEDED(m_Store->Append(m_Name, rt::View(Input)));
            return S_OK;
        }

        STDMETHODIMP
        ToString(
            _Out_ HSTRING *Value) override
        {
            std::wstring Text;
            bool Present;

            if (!Value)
                return E_POINTER;
            m_Store->Text(m_Name, Text, &Present);
            return rt::MakeString(Text, Value);
        }

    protected:
        std::shared_ptr<HeaderStore> m_Store;
        PCWSTR m_Name;
    };

    template <class Interface>
    class HeaderList final : public HeaderListBase<HeaderList<Interface>, Interface>
    {
    public:
        using HeaderListBase<HeaderList<Interface>, Interface>::HeaderListBase;
    };

    /* Cache-Control adds typed access to the directives that carry a number of seconds */
    class CacheDirectiveList final : public HeaderListBase<CacheDirectiveList, wwhh::IHttpCacheDirectiveHeaderValueCollection>
    {
    public:
        using HeaderListBase::HeaderListBase;

        STDMETHODIMP
        get_MaxAge(
            _COM_Outptr_result_maybenull_ wf::IReference<wf::TimeSpan> **Value) override
        {
            return GetSeconds(L"max-age", Value);
        }

        STDMETHODIMP
        put_MaxAge(
            _In_opt_ wf::IReference<wf::TimeSpan> *Value) override
        {
            return PutSeconds(L"max-age", Value);
        }

        STDMETHODIMP
        get_MaxStale(
            _COM_Outptr_result_maybenull_ wf::IReference<wf::TimeSpan> **Value) override
        {
            return GetSeconds(L"max-stale", Value);
        }

        STDMETHODIMP
        put_MaxStale(
            _In_opt_ wf::IReference<wf::TimeSpan> *Value) override
        {
            return PutSeconds(L"max-stale", Value);
        }

        STDMETHODIMP
        get_MinFresh(
            _COM_Outptr_result_maybenull_ wf::IReference<wf::TimeSpan> **Value) override
        {
            return GetSeconds(L"min-fresh", Value);
        }

        STDMETHODIMP
        put_MinFresh(
            _In_opt_ wf::IReference<wf::TimeSpan> *Value) override
        {
            return PutSeconds(L"min-fresh", Value);
        }

        STDMETHODIMP
        get_SharedMaxAge(
            _COM_Outptr_result_maybenull_ wf::IReference<wf::TimeSpan> **Value) override
        {
            return GetSeconds(L"s-maxage", Value);
        }

        STDMETHODIMP
        put_SharedMaxAge(
            _In_opt_ wf::IReference<wf::TimeSpan> *Value) override
        {
            return PutSeconds(L"s-maxage", Value);
        }

    private:
        static bool
        IsDirective(
            _In_ std::wstring_view Element,
            _In_ std::wstring_view Directive,
            _Out_ std::wstring_view *Argument)
        {
            const size_t Equals = Element.find(L'=');

            *Argument = std::wstring_view();
            if (!HttpEqualsNoCase(HttpTrim(Element.substr(0, Equals)), Directive))
                return false;
            if (Equals != std::wstring_view::npos)
                *Argument = HttpTrim(Element.substr(Equals + 1));
            return true;
        }

        HRESULT
        GetSeconds(
            _In_ PCWSTR Directive,
            _COM_Outptr_result_maybenull_ wf::IReference<wf::TimeSpan> **Value)
        {
            std::wstring Text;
            bool Present;
            UINT64 Seconds = 0;
            bool Found = false;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            m_Store->Text(m_Name, Text, &Present);
            ForEachElement(Text, [&](std::wstring_view Element)
            {
                std::wstring_view Argument;
                if (IsDirective(Element, Directive, &Argument))
                    Found = HttpParseNumber(Argument, MaxSeconds, &Seconds);
                return !Found;
            });
            if (!Found)
                return S_OK;
            return HttpBoxTimeSpan(wf::TimeSpan{ static_cast<INT64>(Seconds) * 10000000 }, Value);
        }

        HRESULT
        PutSeconds(
            _In_ PCWSTR Directive,
            _In_opt_ wf::IReference<wf::TimeSpan> *Value)
        {
            std::wstring Text;
            std::wstring Rebuilt;
            bool Present;

            m_Store->Text(m_Name, Text, &Present);
            ForEachElement(Text, [&](std::wstring_view Element)
            {
                std::wstring_view Argument;
                if (!IsDirective(Element, Directive, &Argument))
                {
                    if (!Rebuilt.empty())
                        Rebuilt.append(L", ");
                    Rebuilt.append(Element);
                }
                return true;
            });
            if (Value)
            {
                wf::TimeSpan Span;
                HRESULT Status = Value->get_Value(&Span);
                if (FAILED(Status))
                    return Status;
                if (!Rebuilt.empty())
                    Rebuilt.append(L", ");
                Rebuilt.append(Directive);
                Rebuilt.append(L"=");
                Rebuilt.append(std::to_wstring(Span.Duration / 10000000));
            }
            return m_Store->Set(m_Name, Rebuilt.empty() ? nullptr : &Rebuilt);
        }
    };

    template <class Derived, class Typed>
    template <class Collection>
    HRESULT
    HeaderCollection<Derived, Typed>::GetList(
        _In_ PCWSTR Name,
        _COM_Outptr_ typename Collection::RtListInterface **Value)
    {
        if (!Value)
            return E_POINTER;
        return rt::MakeAs<typename Collection::RtListInterface>(new (std::nothrow) Collection(m_Store, Name), Value);
    }

    class RequestHeaders final : public HeaderCollection<RequestHeaders, wwhh::IHttpRequestHeaderCollection>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Web.Http.Headers.HttpRequestHeaderCollection"; }
        using HeaderCollection::HeaderCollection;

        STDMETHODIMP
        get_Accept(
            _COM_Outptr_ wwhh::IHttpMediaTypeWithQualityHeaderValueCollection **Value) override
        {
            return GetList<HeaderList<wwhh::IHttpMediaTypeWithQualityHeaderValueCollection>>(L"Accept", Value);
        }

        STDMETHODIMP
        get_AcceptEncoding(
            _COM_Outptr_ wwhh::IHttpContentCodingWithQualityHeaderValueCollection **Value) override
        {
            return GetList<HeaderList<wwhh::IHttpContentCodingWithQualityHeaderValueCollection>>(L"Accept-Encoding", Value);
        }

        STDMETHODIMP
        get_AcceptLanguage(
            _COM_Outptr_ wwhh::IHttpLanguageRangeWithQualityHeaderValueCollection **Value) override
        {
            return GetList<HeaderList<wwhh::IHttpLanguageRangeWithQualityHeaderValueCollection>>(L"Accept-Language", Value);
        }

        STDMETHODIMP
        get_Authorization(
            _COM_Outptr_result_maybenull_ wwhh::IHttpCredentialsHeaderValue **Value) override
        {
            if (!Value)
                return E_POINTER;
            return m_Store->Object<wwhh::IHttpCredentialsHeaderValue>(L"Authorization", HttpParseCredentials, Value);
        }

        STDMETHODIMP
        put_Authorization(
            _In_opt_ wwhh::IHttpCredentialsHeaderValue *Value) override
        {
            return PutObject(L"Authorization", Value);
        }

        STDMETHODIMP
        get_CacheControl(
            _COM_Outptr_ wwhh::IHttpCacheDirectiveHeaderValueCollection **Value) override
        {
            return GetList<CacheDirectiveList>(L"Cache-Control", Value);
        }

        STDMETHODIMP
        get_Connection(
            _COM_Outptr_ wwhh::IHttpConnectionOptionHeaderValueCollection **Value) override
        {
            return GetList<HeaderList<wwhh::IHttpConnectionOptionHeaderValueCollection>>(L"Connection", Value);
        }

        STDMETHODIMP
        get_Cookie(
            _COM_Outptr_ wwhh::IHttpCookiePairHeaderValueCollection **Value) override
        {
            return GetList<HeaderList<wwhh::IHttpCookiePairHeaderValueCollection>>(L"Cookie", Value);
        }

        STDMETHODIMP
        get_Date(
            _COM_Outptr_result_maybenull_ wf::IReference<wf::DateTime> **Value) override
        {
            return GetDate(L"Date", Value);
        }

        STDMETHODIMP
        put_Date(
            _In_opt_ wf::IReference<wf::DateTime> *Value) override
        {
            return PutDate(L"Date", Value);
        }

        STDMETHODIMP
        get_Expect(
            _COM_Outptr_ wwhh::IHttpExpectationHeaderValueCollection **Value) override
        {
            return GetList<HeaderList<wwhh::IHttpExpectationHeaderValueCollection>>(L"Expect", Value);
        }

        STDMETHODIMP
        get_From(
            _Out_ HSTRING *Value) override
        {
            std::wstring Text;
            bool Present;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            m_Store->Text(L"From", Text, &Present);
            if (!Present)
                return S_OK;
            return rt::MakeString(Text, Value);
        }

        STDMETHODIMP
        put_From(
            _In_opt_ HSTRING Value) override
        {
            if (WindowsIsStringEmpty(Value))
                return PutText(L"From", nullptr);
            if (!HttpIsValueText(rt::View(Value)))
                return HttpOriginate(E_INVALIDARG, L"value");
            const std::wstring Text(rt::View(Value));
            return PutText(L"From", &Text);
        }

        /* Windows.Networking.HostName has no implementation here */
        STDMETHODIMP
        get_Host(
            _COM_Outptr_result_maybenull_ IInspectable **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            return E_NOTIMPL;
        }

        STDMETHODIMP
        put_Host(
            _In_opt_ IInspectable *Value) override
        {
            if (!Value)
                return PutText(L"Host", nullptr);
            return E_NOTIMPL;
        }

        STDMETHODIMP
        get_IfModifiedSince(
            _COM_Outptr_result_maybenull_ wf::IReference<wf::DateTime> **Value) override
        {
            return GetDate(L"If-Modified-Since", Value);
        }

        STDMETHODIMP
        put_IfModifiedSince(
            _In_opt_ wf::IReference<wf::DateTime> *Value) override
        {
            return PutDate(L"If-Modified-Since", Value);
        }

        STDMETHODIMP
        get_IfUnmodifiedSince(
            _COM_Outptr_result_maybenull_ wf::IReference<wf::DateTime> **Value) override
        {
            return GetDate(L"If-Unmodified-Since", Value);
        }

        STDMETHODIMP
        put_IfUnmodifiedSince(
            _In_opt_ wf::IReference<wf::DateTime> *Value) override
        {
            return PutDate(L"If-Unmodified-Since", Value);
        }

        STDMETHODIMP
        get_MaxForwards(
            _COM_Outptr_result_maybenull_ wf::IReference<UINT32> **Value) override
        {
            UINT64 Number;
            bool Present;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            GetNumber(L"Max-Forwards", UINT32_MAX, &Number, &Present);
            if (!Present)
                return S_OK;
            return HttpBoxUInt32(static_cast<UINT32>(Number), Value);
        }

        STDMETHODIMP
        put_MaxForwards(
            _In_opt_ wf::IReference<UINT32> *Value) override
        {
            UINT32 Number;

            if (!Value)
                return PutText(L"Max-Forwards", nullptr);
            HRESULT Status = Value->get_Value(&Number);
            if (FAILED(Status))
                return Status;
            const std::wstring Text = std::to_wstring(Number);
            return PutText(L"Max-Forwards", &Text);
        }

        STDMETHODIMP
        get_ProxyAuthorization(
            _COM_Outptr_result_maybenull_ wwhh::IHttpCredentialsHeaderValue **Value) override
        {
            if (!Value)
                return E_POINTER;
            return m_Store->Object<wwhh::IHttpCredentialsHeaderValue>(L"Proxy-Authorization", HttpParseCredentials, Value);
        }

        STDMETHODIMP
        put_ProxyAuthorization(
            _In_opt_ wwhh::IHttpCredentialsHeaderValue *Value) override
        {
            return PutObject(L"Proxy-Authorization", Value);
        }

        STDMETHODIMP
        get_Referer(
            _COM_Outptr_result_maybenull_ wf::IUriRuntimeClass **Value) override
        {
            return GetUri(L"Referer", Value);
        }

        STDMETHODIMP
        put_Referer(
            _In_opt_ wf::IUriRuntimeClass *Value) override
        {
            return PutUri(L"Referer", Value);
        }

        STDMETHODIMP
        get_TransferEncoding(
            _COM_Outptr_ wwhh::IHttpTransferCodingHeaderValueCollection **Value) override
        {
            return GetList<HeaderList<wwhh::IHttpTransferCodingHeaderValueCollection>>(L"Transfer-Encoding", Value);
        }

        STDMETHODIMP
        get_UserAgent(
            _COM_Outptr_ wwhh::IHttpProductInfoHeaderValueCollection **Value) override
        {
            return GetList<HeaderList<wwhh::IHttpProductInfoHeaderValueCollection>>(L"User-Agent", Value);
        }
    };

    class ResponseHeaders final : public HeaderCollection<ResponseHeaders, wwhh::IHttpResponseHeaderCollection>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Web.Http.Headers.HttpResponseHeaderCollection"; }
        using HeaderCollection::HeaderCollection;

        STDMETHODIMP
        get_Age(
            _COM_Outptr_result_maybenull_ wf::IReference<wf::TimeSpan> **Value) override
        {
            UINT64 Seconds;
            bool Present;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            GetNumber(L"Age", MaxSeconds, &Seconds, &Present);
            if (!Present)
                return S_OK;
            return HttpBoxTimeSpan(wf::TimeSpan{ static_cast<INT64>(Seconds) * 10000000 }, Value);
        }

        STDMETHODIMP
        put_Age(
            _In_opt_ wf::IReference<wf::TimeSpan> *Value) override
        {
            wf::TimeSpan Span;

            if (!Value)
                return PutText(L"Age", nullptr);
            HRESULT Status = Value->get_Value(&Span);
            if (FAILED(Status))
                return Status;
            const std::wstring Text = std::to_wstring(Span.Duration / 10000000);
            return PutText(L"Age", &Text);
        }

        STDMETHODIMP
        get_Allow(
            _COM_Outptr_ wwhh::IHttpMethodHeaderValueCollection **Value) override
        {
            return GetList<HeaderList<wwhh::IHttpMethodHeaderValueCollection>>(L"Allow", Value);
        }

        STDMETHODIMP
        get_CacheControl(
            _COM_Outptr_ wwhh::IHttpCacheDirectiveHeaderValueCollection **Value) override
        {
            return GetList<CacheDirectiveList>(L"Cache-Control", Value);
        }

        STDMETHODIMP
        get_Connection(
            _COM_Outptr_ wwhh::IHttpConnectionOptionHeaderValueCollection **Value) override
        {
            return GetList<HeaderList<wwhh::IHttpConnectionOptionHeaderValueCollection>>(L"Connection", Value);
        }

        STDMETHODIMP
        get_Date(
            _COM_Outptr_result_maybenull_ wf::IReference<wf::DateTime> **Value) override
        {
            return GetDate(L"Date", Value);
        }

        STDMETHODIMP
        put_Date(
            _In_opt_ wf::IReference<wf::DateTime> *Value) override
        {
            return PutDate(L"Date", Value);
        }

        STDMETHODIMP
        get_Location(
            _COM_Outptr_result_maybenull_ wf::IUriRuntimeClass **Value) override
        {
            return GetUri(L"Location", Value);
        }

        STDMETHODIMP
        put_Location(
            _In_opt_ wf::IUriRuntimeClass *Value) override
        {
            return PutUri(L"Location", Value);
        }

        STDMETHODIMP
        get_ProxyAuthenticate(
            _COM_Outptr_ wwhh::IHttpChallengeHeaderValueCollection **Value) override
        {
            return GetList<HeaderList<wwhh::IHttpChallengeHeaderValueCollection>>(L"Proxy-Authenticate", Value);
        }

        /* HttpDateOrDeltaHeaderValue has no implementation here */
        STDMETHODIMP
        get_RetryAfter(
            _COM_Outptr_result_maybenull_ IInspectable **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            return E_NOTIMPL;
        }

        STDMETHODIMP
        put_RetryAfter(
            _In_opt_ IInspectable *Value) override
        {
            if (!Value)
                return PutText(L"Retry-After", nullptr);
            return E_NOTIMPL;
        }

        STDMETHODIMP
        get_TransferEncoding(
            _COM_Outptr_ wwhh::IHttpTransferCodingHeaderValueCollection **Value) override
        {
            return GetList<HeaderList<wwhh::IHttpTransferCodingHeaderValueCollection>>(L"Transfer-Encoding", Value);
        }

        STDMETHODIMP
        get_WwwAuthenticate(
            _COM_Outptr_ wwhh::IHttpChallengeHeaderValueCollection **Value) override
        {
            return GetList<HeaderList<wwhh::IHttpChallengeHeaderValueCollection>>(L"WWW-Authenticate", Value);
        }
    };

    class ContentHeaders final : public HeaderCollection<ContentHeaders, wwhh::IHttpContentHeaderCollection>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Web.Http.Headers.HttpContentHeaderCollection"; }
        using HeaderCollection::HeaderCollection;

        /* HttpContentDispositionHeaderValue has no implementation here */
        STDMETHODIMP
        get_ContentDisposition(
            _COM_Outptr_result_maybenull_ IInspectable **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            return E_NOTIMPL;
        }

        STDMETHODIMP
        put_ContentDisposition(
            _In_opt_ IInspectable *Value) override
        {
            if (!Value)
                return PutText(L"Content-Disposition", nullptr);
            return E_NOTIMPL;
        }

        STDMETHODIMP
        get_ContentEncoding(
            _COM_Outptr_ wwhh::IHttpContentCodingHeaderValueCollection **Value) override
        {
            return GetList<HeaderList<wwhh::IHttpContentCodingHeaderValueCollection>>(L"Content-Encoding", Value);
        }

        STDMETHODIMP
        get_ContentLanguage(
            _COM_Outptr_ wwhh::IHttpLanguageHeaderValueCollection **Value) override
        {
            return GetList<HeaderList<wwhh::IHttpLanguageHeaderValueCollection>>(L"Content-Language", Value);
        }

        STDMETHODIMP
        get_ContentLength(
            _COM_Outptr_result_maybenull_ wf::IReference<UINT64> **Value) override
        {
            UINT64 Length;
            bool Present;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            GetNumber(L"Content-Length", UINT64_MAX, &Length, &Present);
            if (!Present)
                return S_OK;
            return HttpBoxUInt64(Length, Value);
        }

        STDMETHODIMP
        put_ContentLength(
            _In_opt_ wf::IReference<UINT64> *Value) override
        {
            UINT64 Length;

            if (!Value)
                return PutText(L"Content-Length", nullptr);
            HRESULT Status = Value->get_Value(&Length);
            if (FAILED(Status))
                return Status;
            const std::wstring Text = std::to_wstring(Length);
            return PutText(L"Content-Length", &Text);
        }

        STDMETHODIMP
        get_ContentLocation(
            _COM_Outptr_result_maybenull_ wf::IUriRuntimeClass **Value) override
        {
            return GetUri(L"Content-Location", Value);
        }

        STDMETHODIMP
        put_ContentLocation(
            _In_opt_ wf::IUriRuntimeClass *Value) override
        {
            return PutUri(L"Content-Location", Value);
        }

        STDMETHODIMP
        get_ContentMD5(
            _COM_Outptr_result_maybenull_ wss::IBuffer **Value) override
        {
            std::wstring Text;
            std::vector<BYTE> Bytes;
            bool Present;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            m_Store->Text(L"Content-MD5", Text, &Present);
            if (!Present || !HttpDecodeBase64(Text, Bytes))
                return S_OK;
            return HttpCopyToBuffer(Bytes.data(), static_cast<UINT32>(Bytes.size()), Value);
        }

        STDMETHODIMP
        put_ContentMD5(
            _In_opt_ wss::IBuffer *Value) override
        {
            UINT32 Length;
            BYTE *Bytes;

            if (!Value)
                return PutText(L"Content-MD5", nullptr);
            HRESULT Status = Value->get_Length(&Length);
            if (SUCCEEDED(Status))
                Status = HttpBufferBytes(Value, &Bytes);
            if (FAILED(Status))
                return Status;
            const std::wstring Text = HttpEncodeBase64(Bytes, Length);
            return PutText(L"Content-MD5", &Text);
        }

        /* HttpContentRangeHeaderValue has no implementation here */
        STDMETHODIMP
        get_ContentRange(
            _COM_Outptr_result_maybenull_ IInspectable **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            return E_NOTIMPL;
        }

        STDMETHODIMP
        put_ContentRange(
            _In_opt_ IInspectable *Value) override
        {
            if (!Value)
                return PutText(L"Content-Range", nullptr);
            return E_NOTIMPL;
        }

        STDMETHODIMP
        get_ContentType(
            _COM_Outptr_result_maybenull_ wwhh::IHttpMediaTypeHeaderValue **Value) override
        {
            if (!Value)
                return E_POINTER;
            return m_Store->Object<wwhh::IHttpMediaTypeHeaderValue>(L"Content-Type", HttpParseMediaType, Value);
        }

        STDMETHODIMP
        put_ContentType(
            _In_opt_ wwhh::IHttpMediaTypeHeaderValue *Value) override
        {
            return PutObject(L"Content-Type", Value);
        }

        STDMETHODIMP
        get_Expires(
            _COM_Outptr_result_maybenull_ wf::IReference<wf::DateTime> **Value) override
        {
            return GetDate(L"Expires", Value);
        }

        STDMETHODIMP
        put_Expires(
            _In_opt_ wf::IReference<wf::DateTime> *Value) override
        {
            return PutDate(L"Expires", Value);
        }

        STDMETHODIMP
        get_LastModified(
            _COM_Outptr_result_maybenull_ wf::IReference<wf::DateTime> **Value) override
        {
            return GetDate(L"Last-Modified", Value);
        }

        STDMETHODIMP
        put_LastModified(
            _In_opt_ wf::IReference<wf::DateTime> *Value) override
        {
            return PutDate(L"Last-Modified", Value);
        }
    };

    class ContentHeadersFactory final : public rt::ActivationFactory<ContentHeadersFactory>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Web.Http.Headers.HttpContentHeaderCollection"; }

        STDMETHODIMP
        ActivateInstance(
            _COM_Outptr_ IInspectable **Instance) override
        {
            if (!Instance)
                return E_POINTER;
            return HttpCreateHeaderCollection(HeaderOwner::Content, Instance);
        }
    };
}

HRESULT
HttpCreateHeaderCollection(
    _In_ HeaderOwner Owner,
    _COM_Outptr_ IInspectable **Collection)
{
    std::shared_ptr<HeaderStore> Store;

    *Collection = nullptr;
    try
    {
        Store = std::make_shared<HeaderStore>(Owner);
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }

    switch (Owner)
    {
        case HeaderOwner::Request:
            return rt::MakeAs<IInspectable>(new (std::nothrow) RequestHeaders(std::move(Store)), Collection);
        case HeaderOwner::Response:
            return rt::MakeAs<IInspectable>(new (std::nothrow) ResponseHeaders(std::move(Store)), Collection);
        case HeaderOwner::Content:
            return rt::MakeAs<IInspectable>(new (std::nothrow) ContentHeaders(std::move(Store)), Collection);
    }
    return E_INVALIDARG;
}

static HeaderStore *
StoreOf(
    _In_ IUnknown *Collection)
{
    rt::ComPtr<IHeaderStoreAccess> Access;

    if (!Collection || FAILED(Collection->QueryInterface(__uuidof(IHeaderStoreAccess), Access.PutVoid())))
        return nullptr;
    return Access->Store();
}

HRESULT
HttpHeaderList(
    _In_ IUnknown *Collection,
    _Out_ std::vector<std::pair<std::wstring, std::wstring>> &Headers)
{
    HeaderStore *Store = StoreOf(Collection);

    Headers.clear();
    if (!Store)
        return E_NOINTERFACE;
    return Store->Snapshot(Headers);
}

HRESULT
HttpHeaderText(
    _In_ IUnknown *Collection,
    _In_ PCWSTR Name,
    _Out_ std::wstring &Value,
    _Out_ bool *Present)
{
    HeaderStore *Store = StoreOf(Collection);

    Value.clear();
    *Present = false;
    if (!Store)
        return E_NOINTERFACE;
    return Store->Text(Name, Value, Present);
}

HRESULT
HttpHeaderSet(
    _In_ IUnknown *Collection,
    _In_ PCWSTR Name,
    _In_opt_ const std::wstring *Value)
{
    HeaderStore *Store = StoreOf(Collection);

    if (!Store)
        return E_NOINTERFACE;
    return Store->Set(Name, Value);
}

HRESULT
HttpHeaderAppendRaw(
    _In_ IUnknown *Collection,
    _In_ std::wstring_view Name,
    _In_ std::wstring_view Value,
    _Out_ bool *Added)
{
    HeaderStore *Store = StoreOf(Collection);

    *Added = false;
    if (!Store)
        return E_NOINTERFACE;
    *Added = SUCCEEDED(Store->AppendRaw(Name, Value));
    return S_OK;
}

HRESULT
HttpHeaderBlock(
    _In_ IUnknown *Collection,
    _Out_ std::wstring &Text)
{
    std::vector<std::pair<std::wstring, std::wstring>> Headers;

    Text.clear();
    HRESULT Status = HttpHeaderList(Collection, Headers);
    if (FAILED(Status))
        return Status;
    try
    {
        Text.append(L"{\r\n");
        for (const auto &Header : Headers)
        {
            Text.append(L"  ");
            Text.append(Header.first);
            Text.append(L": ");
            Text.append(Header.second);
            Text.append(L"\r\n");
        }
        Text.append(L"}");
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
    return S_OK;
}

HRESULT
HttpCreateContentHeadersFactory(
    _COM_Outptr_ IActivationFactory **Factory)
{
    return rt::CreateFactory<ContentHeadersFactory>(Factory);
}
