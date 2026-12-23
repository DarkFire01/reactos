/*
 * PROJECT:     ReactOS Windows.Globalization
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations of the Windows.Data.Text and Collation classes
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include "windows.globalization.hpp"
#include "datatext_abi.hpp"

#include <indexsrv.h>

#include <rt/async.hpp>

/* Returned by an IWordSink or a text source to end BreakText */
#ifndef WBREAK_E_END_OF_TEXT
#define WBREAK_E_END_OF_TEXT ((HRESULT)0x80041780L)
#endif

/* Unicode property tables, unicodetables.cpp */
struct DT_RANGE
{
    UINT32 First;
    UINT32 Last;
};

struct DT_VALUE_RANGE
{
    UINT32 First;
    UINT32 Last;
    UINT32 Value;
};

extern const DT_RANGE DtAlphabeticRanges[];
extern const ULONG DtAlphabeticRangesCount;
extern const DT_RANGE DtLowercaseRanges[];
extern const ULONG DtLowercaseRangesCount;
extern const DT_RANGE DtUppercaseRanges[];
extern const ULONG DtUppercaseRangesCount;
extern const DT_RANGE DtCasedRanges[];
extern const ULONG DtCasedRangesCount;
extern const DT_RANGE DtIdStartRanges[];
extern const ULONG DtIdStartRangesCount;
extern const DT_RANGE DtIdContinueRanges[];
extern const ULONG DtIdContinueRangesCount;
extern const DT_RANGE DtGraphemeBaseRanges[];
extern const ULONG DtGraphemeBaseRangesCount;
extern const DT_RANGE DtGraphemeExtendRanges[];
extern const ULONG DtGraphemeExtendRangesCount;
extern const DT_RANGE DtWhiteSpaceRanges[];
extern const ULONG DtWhiteSpaceRangesCount;
extern const DT_VALUE_RANGE DtCategoryRanges[];
extern const ULONG DtCategoryRangesCount;
extern const DT_VALUE_RANGE DtNumericRanges[];
extern const ULONG DtNumericRangesCount;
extern const DT_VALUE_RANGE DtBreakRanges[];
extern const ULONG DtBreakRangesCount;
extern const DT_VALUE_RANGE DtScriptRanges[];
extern const ULONG DtScriptRangesCount;
extern const bool DtSpacelessScripts[];
extern const ULONG DtSpacelessScriptsCount;

/* Word break class of a code point, as the default segmenter sees it */
enum DT_BREAK_CLASS : UINT32
{
    DtBreakOther = 0,
    DtBreakLetter = 1,
    DtBreakNumeric = 2,
    DtBreakRegional = 3,
    DtBreakKatakana = 4,
    DtBreakCr = 5,
    DtBreakLf = 6,
    DtBreakNewline = 7,
    DtBreakExtend = 8,
    DtBreakFormat = 9,
    DtBreakJamoV = 10,
    DtBreakJamoT = 11,
    DtBreakMidLetter = 12,
    DtBreakMidNum = 13,
    DtBreakMidNumLet = 14,
    DtBreakExtendNumLet = 15,
    DtBreakJavanese = 16,
    DtBreakPangkon = 17
};

bool
DtInRanges(
    _In_reads_(Count) const DT_RANGE *Ranges,
    _In_ ULONG Count,
    _In_ UINT32 Codepoint);

UINT32
DtRangeValue(
    _In_reads_(Count) const DT_VALUE_RANGE *Ranges,
    _In_ ULONG Count,
    _In_ UINT32 Codepoint,
    _In_ UINT32 Default);

bool
DtIsAlphabetic(
    _In_ UINT32 Codepoint);

bool
DtIsWhiteSpace(
    _In_ UINT32 Codepoint);

DT_BREAK_CLASS
DtBreakClassOf(
    _In_ UINT32 Codepoint);

/* Collation index tables, collationtables.cpp */
#define GC_NO_STRING 0xFFFF

struct GC_GROUP
{
    UINT16 Label;
    UINT16 First;
    UINT16 End;
};

struct GC_ALPHABET
{
    PCWSTR SortName;
    UINT16 FirstGroup;
    UINT16 GroupCount;
};

extern const WCHAR GcStringPool[];
extern const GC_GROUP GcGroups[];
extern const GC_ALPHABET GcAlphabets[];
extern const ULONG GcAlphabetCount;
extern const GC_ALPHABET GcFallbackGroups;
extern const GC_ALPHABET GcCommonGroups;

/* Word breakers, wordbreaker.cpp */
using DT_BREAKER = std::shared_ptr<rt::ComPtr<IWordBreaker>>;

/* The breaker the segmenters use for Language and the language it was installed for */
HRESULT
DtGetWordBreaker(
    _In_ std::wstring_view Language,
    _Out_ DT_BREAKER &Breaker,
    _Out_ std::wstring &Resolved) noexcept;

/* Where tokenizing near Index may safely start; scripts written without spaces search further back */
UINT32
DtFindBreakStart(
    _In_ PCWSTR Text,
    _In_ UINT32 Index);

bool
DtIsKnownBoundary(
    _In_ PCWSTR Text,
    _In_ UINT32 Index);

/* Runtime class names of the generic instances handed out */
template <>
struct rt::InterfaceName<wfc::IVectorView<wdt::WordSegment *>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IVectorView`1<Windows.Data.Text.WordSegment>";
};

template <>
struct rt::InterfaceName<wfc::IVectorView<wdt::SelectableWordSegment *>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IVectorView`1<Windows.Data.Text.SelectableWordSegment>";
};

template <>
struct rt::InterfaceName<wfc::IVectorView<wdt::AlternateWordForm *>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IVectorView`1<Windows.Data.Text.AlternateWordForm>";
};

template <>
struct rt::InterfaceName<wfc::IVectorView<wdt::TextPhoneme *>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IVectorView`1<Windows.Data.Text.TextPhoneme>";
};

template <>
struct rt::InterfaceName<wfc::IVectorView<wgc::CharacterGrouping *>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IVectorView`1<Windows.Globalization.Collation.CharacterGrouping>";
};

template <>
struct rt::InterfaceName<wfc::IIterator<wdt::WordSegment *>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IIterator`1<Windows.Data.Text.WordSegment>";
};

template <>
struct rt::InterfaceName<wfc::IIterator<wdt::SelectableWordSegment *>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IIterator`1<Windows.Data.Text.SelectableWordSegment>";
};

template <>
struct rt::InterfaceName<wfc::IIterator<wdt::AlternateWordForm *>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IIterator`1<Windows.Data.Text.AlternateWordForm>";
};

template <>
struct rt::InterfaceName<wfc::IIterator<wdt::TextPhoneme *>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IIterator`1<Windows.Data.Text.TextPhoneme>";
};

template <>
struct rt::InterfaceName<wfc::IIterator<wgc::CharacterGrouping *>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IIterator`1<Windows.Globalization.Collation.CharacterGrouping>";
};

/* An iterator over a shared, fixed list of runtime class objects */
template <class Logical, class Abi>
class DtObjectIterator final : public rt::Object<DtObjectIterator<Logical, Abi>, wfc::IIterator<Logical *>>
{
public:
    using DT_ITEMS = std::shared_ptr<const std::vector<rt::ComPtr<Abi>>>;

    static const wchar_t *ClassName() { return rt::InterfaceName<wfc::IIterator<Logical *>>::Value; }

    explicit DtObjectIterator(
        _In_ DT_ITEMS Items) noexcept : m_Items(std::move(Items))
    {
    }

    STDMETHODIMP
    get_Current(
        _Out_ Abi **Current) override
    {
        if (!Current)
            return E_POINTER;
        *Current = nullptr;
        if (m_Index >= m_Items->size())
            return E_BOUNDS;
        return (*m_Items)[m_Index].CopyTo(Current);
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
        _Out_writes_to_(Capacity, *Actual) Abi **Items,
        _Out_ UINT32 *Actual) override
    {
        if (!Actual || (Capacity && !Items))
            return E_POINTER;
        *Actual = 0;
        while (*Actual < Capacity && m_Index < m_Items->size())
        {
            (*m_Items)[m_Index].CopyTo(&Items[*Actual]);
            m_Index++;
            (*Actual)++;
        }
        return S_OK;
    }

private:
    DT_ITEMS m_Items;
    size_t m_Index = 0;
};

/* A read only vector view of runtime class objects */
template <class Logical, class Abi>
class DtObjectView final : public rt::Object<DtObjectView<Logical, Abi>, wfc::IVectorView<Logical *>, wfc::IIterable<Logical *>>
{
public:
    using DT_ITEMS = std::shared_ptr<const std::vector<rt::ComPtr<Abi>>>;

    static const wchar_t *ClassName() { return rt::InterfaceName<wfc::IVectorView<Logical *>>::Value; }

    explicit DtObjectView(
        _In_ DT_ITEMS Items) noexcept : m_Items(std::move(Items))
    {
    }

    STDMETHODIMP
    GetAt(
        _In_ UINT32 Index,
        _Out_ Abi **Item) override
    {
        if (!Item)
            return E_POINTER;
        *Item = nullptr;
        if (Index >= m_Items->size())
            return E_BOUNDS;
        return (*m_Items)[Index].CopyTo(Item);
    }

    STDMETHODIMP
    get_Size(
        _Out_ UINT32 *Size) override
    {
        if (!Size)
            return E_POINTER;
        *Size = static_cast<UINT32>(m_Items->size());
        return S_OK;
    }

    STDMETHODIMP
    IndexOf(
        _In_opt_ Abi *Item,
        _Out_ UINT32 *Index,
        _Out_ boolean *Found) override
    {
        if (!Index || !Found)
            return E_POINTER;
        *Index = 0;
        *Found = FALSE;
        for (size_t Position = 0; Position < m_Items->size(); Position++)
        {
            if ((*m_Items)[Position].Get() == Item)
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
        _In_ UINT32 Start,
        _In_ UINT32 Capacity,
        _Out_writes_to_(Capacity, *Actual) Abi **Items,
        _Out_ UINT32 *Actual) override
    {
        if (!Actual || (Capacity && !Items))
            return E_POINTER;
        *Actual = 0;
        if (Start > m_Items->size())
            return E_BOUNDS;
        for (size_t Position = Start; Position < m_Items->size() && *Actual < Capacity; Position++)
        {
            (*m_Items)[Position].CopyTo(&Items[*Actual]);
            (*Actual)++;
        }
        return S_OK;
    }

    STDMETHODIMP
    First(
        _Outptr_ wfc::IIterator<Logical *> **Iterator) override
    {
        if (!Iterator)
            return E_POINTER;
        *Iterator = nullptr;
        return rt::MakeAs<wfc::IIterator<Logical *>>(new (std::nothrow) DtObjectIterator<Logical, Abi>(m_Items), Iterator);
    }

private:
    DT_ITEMS m_Items;
};

template <class Logical, class Abi>
HRESULT
DtCreateObjectView(
    _In_ std::vector<rt::ComPtr<Abi>> Items,
    _Outptr_ wfc::IVectorView<Logical *> **View) noexcept
{
    if (!View)
        return E_POINTER;
    *View = nullptr;
    try
    {
        auto Shared = std::make_shared<const std::vector<rt::ComPtr<Abi>>>(std::move(Items));
        return rt::MakeAs<wfc::IVectorView<Logical *>>(new (std::nothrow) DtObjectView<Logical, Abi>(std::move(Shared)), View);
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
}
