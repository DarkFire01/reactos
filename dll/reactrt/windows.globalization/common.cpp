/*
 * PROJECT:     ReactOS Windows.Globalization
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     String collections and argument helpers shared by the classes
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.globalization.hpp"

namespace
{
    using SharedStrings = std::shared_ptr<GL_STRINGS>;

    /* Iterator over a snapshot of strings */
    class StringIterator final : public rt::Object<StringIterator, wfc::IIterator<HSTRING>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.Collections.IIterator`1<String>"; }

        explicit StringIterator(
            _In_ SharedStrings Items) noexcept : m_Items(std::move(Items))
        {
        }

        STDMETHODIMP
        get_Current(
            _Out_ HSTRING *Current) override
        {
            if (!Current)
                return E_POINTER;
            *Current = nullptr;
            if (m_Index >= m_Items->size())
                return E_BOUNDS;
            return rt::MakeString((*m_Items)[m_Index], Current);
        }

        STDMETHODIMP
        get_HasCurrent(
            _Out_ boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Index < m_Items->size();
            return S_OK;
        }

        STDMETHODIMP
        MoveNext(
            _Out_ boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            if (m_Index < m_Items->size())
                m_Index++;
            *Value = m_Index < m_Items->size();
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            _In_ UINT32 Capacity,
            _Out_writes_to_(Capacity, *Actual) HSTRING *Items,
            _Out_ UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            *Actual = 0;
            while (*Actual < Capacity && m_Index < m_Items->size())
            {
                HRESULT Status = rt::MakeString((*m_Items)[m_Index], &Items[*Actual]);
                if (FAILED(Status))
                    return Status;
                m_Index++;
                (*Actual)++;
            }
            return S_OK;
        }

    private:
        SharedStrings m_Items;
        size_t m_Index = 0;
    };

    HRESULT
    CopyAt(
        _In_ const GL_STRINGS &Items,
        _In_ UINT32 Index,
        _Out_ HSTRING *Item)
    {
        if (!Item)
            return E_POINTER;
        *Item = nullptr;
        if (Index >= Items.size())
            return E_BOUNDS;
        return rt::MakeString(Items[Index], Item);
    }

    HRESULT
    Find(
        _In_ const GL_STRINGS &Items,
        _In_ HSTRING Value,
        _Out_ UINT32 *Index,
        _Out_ boolean *Found)
    {
        if (!Index || !Found)
            return E_POINTER;
        *Index = 0;
        *Found = FALSE;
        for (size_t Position = 0; Position < Items.size(); Position++)
        {
            if (Items[Position] == rt::View(Value))
            {
                *Index = (UINT32)Position;
                *Found = TRUE;
                break;
            }
        }
        return S_OK;
    }

    HRESULT
    CopyMany(
        _In_ const GL_STRINGS &Items,
        _In_ UINT32 Start,
        _In_ UINT32 Capacity,
        _Out_writes_to_(Capacity, *Actual) HSTRING *Out,
        _Out_ UINT32 *Actual)
    {
        if (!Actual || (Capacity && !Out))
            return E_POINTER;
        *Actual = 0;
        if (Start > Items.size())
            return E_BOUNDS;
        for (size_t Position = Start; Position < Items.size() && *Actual < Capacity; Position++)
        {
            HRESULT Status = rt::MakeString(Items[Position], &Out[*Actual]);
            if (FAILED(Status))
                return Status;
            (*Actual)++;
        }
        return S_OK;
    }

    class StringView final : public rt::Object<StringView, wfc::IVectorView<HSTRING>, wfc::IIterable<HSTRING>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.Collections.IVectorView`1<String>"; }

        explicit StringView(
            _In_ SharedStrings Items) noexcept : m_Items(std::move(Items))
        {
        }

        STDMETHODIMP
        GetAt(
            _In_ UINT32 Index,
            _Out_ HSTRING *Item) override
        {
            return CopyAt(*m_Items, Index, Item);
        }

        STDMETHODIMP
        get_Size(
            _Out_ UINT32 *Size) override
        {
            if (!Size)
                return E_POINTER;
            *Size = (UINT32)m_Items->size();
            return S_OK;
        }

        STDMETHODIMP
        IndexOf(
            _In_ HSTRING Value,
            _Out_ UINT32 *Index,
            _Out_ boolean *Found) override
        {
            return Find(*m_Items, Value, Index, Found);
        }

        STDMETHODIMP
        GetMany(
            _In_ UINT32 Start,
            _In_ UINT32 Capacity,
            _Out_writes_to_(Capacity, *Actual) HSTRING *Items,
            _Out_ UINT32 *Actual) override
        {
            return CopyMany(*m_Items, Start, Capacity, Items, Actual);
        }

        STDMETHODIMP
        First(
            _Outptr_ wfc::IIterator<HSTRING> **Iterator) override
        {
            return rt::MakeAs<wfc::IIterator<HSTRING>>(new (std::nothrow) StringIterator(m_Items), Iterator);
        }

    private:
        SharedStrings m_Items;
    };

    /* A changeable list; views and iterators work on a copy taken when they are made */
    class StringVector final : public rt::Object<StringVector, wfc::IVector<HSTRING>, wfc::IIterable<HSTRING>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.Collections.IVector`1<String>"; }

        explicit StringVector(
            _In_ GL_STRINGS Items) noexcept : m_Items(std::move(Items))
        {
        }

        STDMETHODIMP
        GetAt(
            _In_ UINT32 Index,
            _Out_ HSTRING *Item) override
        {
            std::lock_guard Guard(m_Lock);
            return CopyAt(m_Items, Index, Item);
        }

        STDMETHODIMP
        get_Size(
            _Out_ UINT32 *Size) override
        {
            std::lock_guard Guard(m_Lock);
            if (!Size)
                return E_POINTER;
            *Size = (UINT32)m_Items.size();
            return S_OK;
        }

        STDMETHODIMP
        GetView(
            _Outptr_ wfc::IVectorView<HSTRING> **View) override
        {
            std::lock_guard Guard(m_Lock);
            return GlCreateStringView(m_Items, View);
        }

        STDMETHODIMP
        IndexOf(
            _In_ HSTRING Value,
            _Out_ UINT32 *Index,
            _Out_ boolean *Found) override
        {
            std::lock_guard Guard(m_Lock);
            return Find(m_Items, Value, Index, Found);
        }

        STDMETHODIMP
        SetAt(
            _In_ UINT32 Index,
            _In_ HSTRING Value) override
        {
            std::lock_guard Guard(m_Lock);
            if (Index >= m_Items.size())
                return E_BOUNDS;
            return Store(Value, [&](std::wstring &&Text) { m_Items[Index] = std::move(Text); });
        }

        STDMETHODIMP
        InsertAt(
            _In_ UINT32 Index,
            _In_ HSTRING Value) override
        {
            std::lock_guard Guard(m_Lock);
            if (Index > m_Items.size())
                return E_BOUNDS;
            return Store(Value, [&](std::wstring &&Text) { m_Items.insert(m_Items.begin() + Index, std::move(Text)); });
        }

        STDMETHODIMP
        RemoveAt(
            _In_ UINT32 Index) override
        {
            std::lock_guard Guard(m_Lock);
            if (Index >= m_Items.size())
                return E_BOUNDS;
            m_Items.erase(m_Items.begin() + Index);
            return S_OK;
        }

        STDMETHODIMP
        Append(
            _In_ HSTRING Value) override
        {
            std::lock_guard Guard(m_Lock);
            return Store(Value, [&](std::wstring &&Text) { m_Items.push_back(std::move(Text)); });
        }

        STDMETHODIMP
        RemoveAtEnd() override
        {
            std::lock_guard Guard(m_Lock);
            if (m_Items.empty())
                return E_BOUNDS;
            m_Items.pop_back();
            return S_OK;
        }

        STDMETHODIMP
        Clear() override
        {
            std::lock_guard Guard(m_Lock);
            m_Items.clear();
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            _In_ UINT32 Start,
            _In_ UINT32 Capacity,
            _Out_writes_to_(Capacity, *Actual) HSTRING *Items,
            _Out_ UINT32 *Actual) override
        {
            std::lock_guard Guard(m_Lock);
            return CopyMany(m_Items, Start, Capacity, Items, Actual);
        }

        STDMETHODIMP
        ReplaceAll(
            _In_ UINT32 Count,
            _In_reads_(Count) HSTRING *Items) override
        {
            GL_STRINGS Fresh;

            if (Count && !Items)
                return E_POINTER;
            try
            {
                for (UINT32 Index = 0; Index < Count; Index++)
                    Fresh.emplace_back(rt::View(Items[Index]));
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            std::lock_guard Guard(m_Lock);
            m_Items = std::move(Fresh);
            return S_OK;
        }

        STDMETHODIMP
        First(
            _Outptr_ wfc::IIterator<HSTRING> **Iterator) override
        {
            SharedStrings Snapshot;

            std::lock_guard Guard(m_Lock);
            try
            {
                Snapshot = std::make_shared<GL_STRINGS>(m_Items);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return rt::MakeAs<wfc::IIterator<HSTRING>>(new (std::nothrow) StringIterator(std::move(Snapshot)), Iterator);
        }

    private:
        template <class Apply>
        static
        HRESULT
        Store(
            _In_ HSTRING Value,
            _In_ Apply Change)
        {
            try
            {
                Change(std::wstring(rt::View(Value)));
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        std::mutex m_Lock;
        GL_STRINGS m_Items;
    };
}

/**
 * @brief
 * Originates an error the way the Windows implementation does, naming the bad parameter.
 */
HRESULT
GlOriginate(
    _In_ HRESULT Status,
    _In_ PCWSTR Name) noexcept
{
    RoOriginateErrorW(Status, 0, Name);
    return Status;
}

HRESULT
GlCreateStringView(
    _In_ const GL_STRINGS &Items,
    _Outptr_ wfc::IVectorView<HSTRING> **View) noexcept
{
    SharedStrings Copy;

    if (!View)
        return E_POINTER;
    *View = nullptr;
    try
    {
        Copy = std::make_shared<GL_STRINGS>(Items);
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
    return rt::MakeAs<wfc::IVectorView<HSTRING>>(new (std::nothrow) StringView(std::move(Copy)), View);
}

HRESULT
GlCreateStringVector(
    _In_ const GL_STRINGS &Items,
    _Outptr_ wfc::IVector<HSTRING> **Vector) noexcept
{
    if (!Vector)
        return E_POINTER;
    *Vector = nullptr;
    try
    {
        return rt::MakeAs<wfc::IVector<HSTRING>>(new (std::nothrow) StringVector(GL_STRINGS(Items)), Vector);
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
}

HRESULT
GlReadStrings(
    _In_ wfc::IIterable<HSTRING> *Source,
    _Out_ GL_STRINGS &Items) noexcept
{
    rt::ComPtr<wfc::IIterator<HSTRING>> Cursor;
    boolean More = FALSE;
    HRESULT Status;

    Items.clear();
    if (!Source)
        return E_POINTER;
    Status = Source->First(Cursor.Put());
    if (SUCCEEDED(Status))
        Status = Cursor->get_HasCurrent(&More);
    while (SUCCEEDED(Status) && More)
    {
        rt::String Item;

        Status = Cursor->get_Current(Item.Put());
        if (FAILED(Status))
            break;
        try
        {
            Items.emplace_back(Item.View());
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        Status = Cursor->MoveNext(&More);
    }
    return Status;
}

/**
 * @brief
 * Reads the languages argument of a factory method; every tag must be well formed.
 */
HRESULT
GlReadLanguages(
    _In_opt_ wfc::IIterable<HSTRING> *Source,
    _Out_ GL_STRINGS &Items) noexcept
{
    HRESULT Status;

    if (!Source)
        return GlOriginate(E_POINTER, L"languages");
    Status = GlReadStrings(Source, Items);
    if (FAILED(Status))
        return Status;
    for (const std::wstring &Item : Items)
    {
        if (!GlIsWellFormedTag(Item))
            return GlOriginate(E_INVALIDARG, L"languages");
    }
    if (Items.empty())
        return GlOriginate(E_INVALIDARG, L"languages");
    return S_OK;
}

bool
GlEqualNoCase(
    _In_ std::wstring_view Left,
    _In_ std::wstring_view Right) noexcept
{
    return CompareStringOrdinal(Left.data(), (int)Left.size(), Right.data(), (int)Right.size(), TRUE) == CSTR_EQUAL;
}
