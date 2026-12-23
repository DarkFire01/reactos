/*
 * PROJECT:     ReactOS Internet Runtime Utilities
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Foundation.WwwFormUrlDecoder and its entries
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "iertutil.hpp"

namespace
{
    /* A decoded name or value; a field that failed to decode is absent rather than empty */
    struct FORM_FIELD
    {
        std::wstring Text;
        bool Present = false;
    };

    class DecoderEntry final : public rt::Object<DecoderEntry, wf::IWwwFormUrlDecoderEntry>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.WwwFormUrlDecoderEntry"; }
        static bool Agile() noexcept { return false; }

        HRESULT
        Initialize(
            _In_ const FORM_FIELD &Name,
            _In_ const FORM_FIELD &Value) noexcept
        {
            HRESULT Status = m_Name.Set(Name.Text);
            if (SUCCEEDED(Status))
                Status = m_Value.Set(Value.Text);
            return Status;
        }

        STDMETHODIMP
        get_Name(
            HSTRING *Value) override
        {
            return m_Name.CopyTo(Value);
        }

        STDMETHODIMP
        get_Value(
            HSTRING *Value) override
        {
            return m_Value.CopyTo(Value);
        }

    private:
        rt::String m_Name;
        rt::String m_Value;
    };

    using EntryList = std::vector<rt::ComPtr<wf::IWwwFormUrlDecoderEntry>>;

    class DecoderIterator final : public rt::Object<DecoderIterator, wfc::IIterator<wf::IWwwFormUrlDecoderEntry *>>
    {
    public:
        static const wchar_t *
        ClassName()
        {
            return L"Windows.Foundation.Collections.IIterator`1<Windows.Foundation.IWwwFormUrlDecoderEntry>";
        }

        static bool Agile() noexcept { return false; }

        DecoderIterator(
            _In_ IInspectable *Owner,
            _In_ const EntryList &Entries) noexcept : m_Owner(Owner), m_Entries(Entries)
        {
        }

        STDMETHODIMP
        get_Current(
            wf::IWwwFormUrlDecoderEntry **Current) override
        {
            if (!Current)
                return E_POINTER;
            *Current = nullptr;
            if (m_Index >= m_Entries.size())
                return E_INVALIDARG;
            return m_Entries[m_Index].CopyTo(Current);
        }

        STDMETHODIMP
        get_HasCurrent(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Index < m_Entries.size();
            return S_OK;
        }

        STDMETHODIMP
        MoveNext(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = FALSE;
            if (m_Index >= m_Entries.size())
                return E_BOUNDS;
            m_Index++;
            *Value = m_Index < m_Entries.size();
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            UINT32 Capacity,
            wf::IWwwFormUrlDecoderEntry **Items,
            UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            *Actual = 0;
            while (*Actual < Capacity && m_Index < m_Entries.size())
                m_Entries[m_Index++].CopyTo(&Items[(*Actual)++]);
            return S_OK;
        }

    private:
        /* Keeps the decoder, and so the entry list, alive */
        rt::ComPtr<IInspectable> m_Owner;
        const EntryList &m_Entries;
        size_t m_Index = 0;
    };

    class Decoder final : public rt::Object<Decoder,
                                            wf::IWwwFormUrlDecoderRuntimeClass,
                                            wfc::IIterable<wf::IWwwFormUrlDecoderEntry *>,
                                            wfc::IVectorView<wf::IWwwFormUrlDecoderEntry *>>
    {
    public:
        static constexpr ULONG WeakReferenceSlot = 1;
        static const wchar_t *ClassName() { return L"Windows.Foundation.WwwFormUrlDecoder"; }

        HRESULT
        Initialize(
            _In_ std::wstring_view Query)
        {
            /* The fields of a pair are separated by the first '=', pairs by every '&' */
            if (Query.empty() || Query.front() != L'?')
                return S_OK;
            Query.remove_prefix(1);

            std::vector<std::wstring_view> Pairs;
            for (;;)
            {
                const size_t Split = Query.find(L'&');
                Pairs.push_back(Query.substr(0, Split));
                if (Split == std::wstring_view::npos)
                    break;
                Query.remove_prefix(Split + 1);
            }

            /* A field that fails leaves its pair partly empty; only a failure in the last pair empties the list */
            HRESULT Status = S_OK;
            for (std::wstring_view Pair : Pairs)
            {
                const size_t Equals = Pair.find(L'=');
                FORM_FIELD Name, Value;

                Status = IuDecodeFormField(Pair.substr(0, Equals), Name.Text);
                Name.Present = SUCCEEDED(Status);
                if (SUCCEEDED(Status))
                {
                    const std::wstring_view Rest = Equals == std::wstring_view::npos ? std::wstring_view() : Pair.substr(Equals + 1);
                    Status = IuDecodeFormField(Rest, Value.Text);
                    Value.Present = SUCCEEDED(Status);
                }
                if (!Name.Present)
                    Name.Text.clear();
                if (!Value.Present)
                    Value.Text.clear();
                m_Fields.push_back({ std::move(Name), std::move(Value) });
            }

            if (Status == E_INVALIDARG || Status == HRESULT_FROM_WIN32(ERROR_NO_UNICODE_TRANSLATION))
            {
                m_Fields.clear();
                return S_OK;
            }
            if (FAILED(Status))
                return Status;

            for (const auto &Field : m_Fields)
            {
                rt::ComPtr<DecoderEntry> Entry = rt::Make<DecoderEntry>();
                if (!Entry)
                    return E_OUTOFMEMORY;
                Status = Entry->Initialize(Field.first, Field.second);
                if (FAILED(Status))
                    return Status;
                m_Entries.emplace_back(Entry.Get());
            }
            return S_OK;
        }

        STDMETHODIMP
        GetFirstValueByName(
            HSTRING Name,
            HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;

            /* The name is compared up to its first null, as a C string */
            const wchar_t *Raw = WindowsGetStringRawBuffer(Name, nullptr);
            const std::wstring_view Wanted(Raw ? Raw : L"");
            for (const auto &Field : m_Fields)
            {
                if (!Field.first.Present || Field.first.Text != Wanted)
                    continue;
                if (!Field.second.Present)
                    return E_POINTER;
                return rt::MakeString(Field.second.Text, Value);
            }
            return E_INVALIDARG;
        }

        STDMETHODIMP
        First(
            wfc::IIterator<wf::IWwwFormUrlDecoderEntry *> **Iterator) override
        {
            return rt::MakeAs<wfc::IIterator<wf::IWwwFormUrlDecoderEntry *>>(new (std::nothrow) DecoderIterator(Identity(), m_Entries),
                                                                             Iterator);
        }

        STDMETHODIMP
        GetAt(
            UINT32 Index,
            wf::IWwwFormUrlDecoderEntry **Item) override
        {
            if (!Item)
                return E_POINTER;
            *Item = nullptr;
            if (Index >= m_Entries.size())
                return E_INVALIDARG;
            return m_Entries[Index].CopyTo(Item);
        }

        STDMETHODIMP
        get_Size(
            UINT32 *Size) override
        {
            if (!Size)
                return E_POINTER;
            *Size = static_cast<UINT32>(m_Entries.size());
            return S_OK;
        }

        /* Entries match by name and value, not by identity */
        STDMETHODIMP
        IndexOf(
            wf::IWwwFormUrlDecoderEntry *Item,
            UINT32 *Index,
            boolean *Found) override
        {
            if (!Item || !Index || !Found)
                return E_POINTER;
            *Index = 0;
            *Found = FALSE;

            rt::String Name, Value;
            if (FAILED(Item->get_Name(Name.Put())) || FAILED(Item->get_Value(Value.Put())))
                return S_OK;
            for (size_t Position = 0; Position < m_Fields.size(); Position++)
            {
                if (m_Fields[Position].first.Text == Name.View() && m_Fields[Position].second.Text == Value.View())
                {
                    *Index = static_cast<UINT32>(Position);
                    *Found = TRUE;
                    break;
                }
            }
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            UINT32 Start,
            UINT32 Capacity,
            wf::IWwwFormUrlDecoderEntry **Items,
            UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            *Actual = 0;
            if (Start > m_Entries.size())
                return E_BOUNDS;
            for (size_t Position = Start; Position < m_Entries.size() && *Actual < Capacity; Position++)
                m_Entries[Position].CopyTo(&Items[(*Actual)++]);
            return S_OK;
        }

    private:
        std::vector<std::pair<FORM_FIELD, FORM_FIELD>> m_Fields;
        EntryList m_Entries;
    };

    class DecoderFactory final : public rt::ActivationFactory<DecoderFactory, wf::IWwwFormUrlDecoderRuntimeClassFactory>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.WwwFormUrlDecoder"; }

        /* The query may leave out its leading '?' */
        STDMETHODIMP
        CreateWwwFormUrlDecoder(
            HSTRING Query,
            wf::IWwwFormUrlDecoderRuntimeClass **Decoder) override
        {
            if (!Query || !Decoder)
                return E_POINTER;
            *Decoder = nullptr;
            if (rt::View(Query).front() == L'?')
                return IuCreateDecoder(Query, Decoder);

            try
            {
                const std::wstring Prefixed = L"?" + std::wstring(rt::View(Query));
                return IuCreateDecoder(rt::StringReference(Prefixed).Get(), Decoder);
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }
    };
}

HRESULT
IuCreateDecoder(
    _In_opt_ HSTRING Query,
    _Outptr_ wf::IWwwFormUrlDecoderRuntimeClass **Result) noexcept
{
    *Result = nullptr;
    rt::ComPtr<Decoder> Created = rt::Make<Decoder>();
    if (!Created)
        return E_OUTOFMEMORY;

    try
    {
        /* The query is read as a C string, so it ends at its first null */
        const wchar_t *Raw = WindowsGetStringRawBuffer(Query, nullptr);
        const HRESULT Status = Created->Initialize(std::wstring_view(Raw ? Raw : L""));
        if (FAILED(Status))
            return Status;
    }
    catch (const std::bad_alloc &)
    {
        return E_OUTOFMEMORY;
    }
    *Result = Created.Detach();
    return S_OK;
}

HRESULT
IuCreateDecoderFactory(
    IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<DecoderFactory>(Factory);
}
