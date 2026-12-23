/*
 * PROJECT:     ReactOS Windows.Globalization
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Globalization.Collation.CharacterGroupings
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "datatext.hpp"

/* Longest glyph, stripped glyph and mapped label the lookup works with */
#define GC_GLYPH_LENGTH     260

/* Bytes of sort key requested, and bytes searched for the end of the primary weights */
#define GC_SORTKEY_REQUEST  130
#define GC_SORTKEY_SCAN     0x103

namespace
{

/* A string of the group tables, or null for an absent one */
PCWSTR
PoolString(
    _In_ UINT16 Offset)
{
    return Offset == GC_NO_STRING ? nullptr : &GcStringPool[Offset];
}

/* The label shown for a group; "!" stands for the symbols group */
PCWSTR
DisplayLabel(
    _In_ PCWSTR Label)
{
    if (Label[0] == L'!' && Label[1] == UNICODE_NULL)
        return L"&";
    return Label;
}

/* CompareStringEx minus two, with an absent string counting as a failed compare */
int
CompareText(
    _In_ PCWSTR SortName,
    _In_ PCWSTR Text,
    _In_opt_ PCWSTR Other)
{
    int Result = Other ? CompareStringEx(SortName, NORM_LINGUISTIC_CASING, Text, -1, Other, -1, nullptr, nullptr, 0) : 0;
    return Result - CSTR_EQUAL;
}

/* Below zero when Text sorts before Group, zero inside it, above zero after it */
int
Placement(
    _In_ PCWSTR SortName,
    _In_ PCWSTR Text,
    _In_ const GC_GROUP &Group)
{
    if (CompareText(SortName, Text, PoolString(Group.End)) >= 0)
        return 1;

    int BeforeStart = CompareText(SortName, Text, PoolString(Group.First));
    return BeforeStart < 0 ? -1 : 0;
}

/* Binary search of a group table; overlapping matches resolve to the earliest group */
const GC_GROUP *
SearchGroups(
    _In_ PCWSTR SortName,
    _In_ const GC_ALPHABET &Alphabet,
    _In_ PCWSTR Text)
{
    const GC_GROUP *Groups = &GcGroups[Alphabet.FirstGroup];
    size_t Low = 0;
    size_t High = Alphabet.GroupCount;

    while (Low < High)
    {
        size_t Middle = Low + (High - Low) / 2;
        int Where = Placement(SortName, Text, Groups[Middle]);

        if (Where < 0)
        {
            High = Middle;
        }
        else if (Where > 0)
        {
            Low = Middle + 1;
        }
        else
        {
            while (Middle != 0 && Placement(SortName, Text, Groups[Middle - 1]) == 0)
                Middle--;
            return &Groups[Middle];
        }
    }
    return nullptr;
}

/* The groups of a sort name, falling back through its resolved locale to the Latin set */
const GC_ALPHABET &
DefaultAlphabet(
    _In_ PCWSTR SortName)
{
    size_t Low = 0;
    size_t High = GcAlphabetCount;

    while (Low < High)
    {
        size_t Middle = Low + (High - Low) / 2;
        int Order = CompareStringOrdinal(GcAlphabets[Middle].SortName, -1, SortName, -1, TRUE);

        if (Order == CSTR_GREATER_THAN)
        {
            High = Middle;
        }
        else if (Order == CSTR_LESS_THAN)
        {
            Low = Middle + 1;
        }
        else
        {
            while (Middle != 0 && CompareStringOrdinal(GcAlphabets[Middle - 1].SortName, -1, SortName, -1, TRUE) == CSTR_EQUAL)
                Middle--;
            return GcAlphabets[Middle];
        }
    }

    WCHAR Resolved[LOCALE_NAME_MAX_LENGTH] = {};
    if (!ResolveLocaleName(SortName, Resolved, ARRAYSIZE(Resolved)) ||
        CompareStringOrdinal(SortName, -1, Resolved, -1, TRUE) == CSTR_EQUAL)
    {
        return GcFallbackGroups;
    }
    return DefaultAlphabet(Resolved);
}

const GC_GROUP *
SearchDefaultThenCommon(
    _In_ PCWSTR SortName,
    _In_ PCWSTR Text)
{
    const GC_GROUP *Found = SearchGroups(SortName, DefaultAlphabet(SortName), Text);

    if (!Found)
        Found = SearchGroups(SortName, GcCommonGroups, Text);
    return Found;
}

WORD
CharacterType(
    _In_ DWORD Kind,
    _In_ WCHAR Character,
    _Out_ bool &Known)
{
    WORD Type = 0;

    Known = GetStringTypeW(Kind, &Character, 1, &Type) != FALSE;
    return Type;
}

/* Whether a character can start a glyph: letters, symbols and private use, not spaces or marks */
bool
IsGlyphStart(
    _In_ WCHAR Character)
{
    bool Known;
    WORD Type = CharacterType(CT_CTYPE3, Character, Known);

    if (!Known)
        return false;
    if (Type & (C3_ALPHA | C3_HIGHSURROGATE))
        return true;
    if (Character == L' ' || Character == 0x3000 || (Type & (C3_LOWSURROGATE | C3_NONSPACING)))
        return false;
    if ((Type & C3_DIACRITIC) && !(Type & C3_SYMBOL))
        return false;
    if (Type == 0)
        return Character >= 0xE000 && Character <= 0xF8FF;

    WORD Basic = CharacterType(CT_CTYPE1, Character, Known);
    return Known && !(Basic & (C1_SPACE | C1_CNTRL | C1_BLANK));
}

/* Copies the first glyph of Text and points Start at it */
HRESULT
FirstGlyph(
    _In_ PCWSTR Text,
    _Out_writes_(GC_GLYPH_LENGTH) PWSTR Glyph,
    _Out_ PCWSTR &Start)
{
    Start = nullptr;
    Glyph[0] = UNICODE_NULL;

    PCWSTR Cursor = Text;
    while (*Cursor && !IsGlyphStart(*Cursor))
        Cursor++;
    if (!*Cursor)
        return E_FAIL;

    PCWSTR End = Cursor + 1;
    while (*End)
    {
        bool Known;
        WORD Type = CharacterType(CT_CTYPE3, *End, Known);

        if (!Known || !(Type & (C3_LOWSURROGATE | C3_DIACRITIC | C3_NONSPACING)) || (Type & (C3_ALPHA | C3_HIGHSURROGATE)))
            break;
        End++;
    }

    size_t Length = End - Cursor;
    if (Length >= GC_GLYPH_LENGTH)
        return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
    memcpy(Glyph, Cursor, Length * sizeof(*Glyph));
    Glyph[Length] = UNICODE_NULL;
    Start = Cursor;
    return S_OK;
}

HRESULT
LastErrorResult(VOID)
{
    DWORD Error = GetLastError();
    return Error ? HRESULT_FROM_WIN32(Error) : E_FAIL;
}

/* Removes the marks of Glyph when its sort key carries diacritic weights */
HRESULT
StripMarks(
    _In_ PCWSTR SortName,
    _In_ PCWSTR Glyph,
    _Out_writes_(GC_GLYPH_LENGTH) PWSTR Stripped)
{
    BYTE Key[GC_SORTKEY_SCAN + 1] = {};

    Stripped[0] = UNICODE_NULL;
    if (!LCMapStringEx(SortName, LCMAP_SORTKEY, Glyph, -1, reinterpret_cast<PWSTR>(Key), GC_SORTKEY_REQUEST, nullptr, nullptr, 0))
        return LastErrorResult();

    /* Primary weights end at the first 1; a second 1 right after means no diacritic weights */
    size_t Mark = 0;
    while (Mark < GC_SORTKEY_SCAN && Key[Mark] != 1)
        Mark++;
    if (Mark == GC_SORTKEY_SCAN || Key[Mark + 1] == 1)
    {
        size_t Length = wcslen(Glyph);

        if (Length >= GC_GLYPH_LENGTH)
            return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
        memcpy(Stripped, Glyph, (Length + 1) * sizeof(*Stripped));
        return S_OK;
    }

    WCHAR Decomposed[GC_GLYPH_LENGTH + 4] = {};
    if (!NormalizeString(NormalizationD, Glyph, -1, Decomposed, GC_GLYPH_LENGTH))
        return LastErrorResult();

    size_t Kept = 0;
    for (PCWSTR Cursor = Decomposed; *Cursor; Cursor++)
    {
        WORD Type = 0;

        if (!GetStringTypeW(CT_CTYPE3, Cursor, 1, &Type))
            return LastErrorResult();
        if (Type & (C3_NONSPACING | C3_DIACRITIC))
            continue;
        if (Kept + 1 >= GC_GLYPH_LENGTH)
        {
            Stripped[0] = UNICODE_NULL;
            return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
        }
        Stripped[Kept++] = *Cursor;
    }
    Stripped[Kept] = UNICODE_NULL;
    return S_OK;
}

/* The label of the group Text belongs to under SortName */
HRESULT
GroupLabel(
    _In_ PCWSTR SortName,
    _In_ PCWSTR Text,
    _Out_ std::wstring &Label)
{
    const GC_GROUP *Found = SearchDefaultThenCommon(SortName, Text);

    if (!Found)
    {
        /* Look again from the first glyph, then make a label from the glyph itself */
        WCHAR Glyph[GC_GLYPH_LENGTH];
        PCWSTR Start;

        if (SUCCEEDED(FirstGlyph(Text, Glyph, Start)))
            Found = SearchDefaultThenCommon(SortName, Start);

        if (!Found)
        {
            WCHAR Stripped[GC_GLYPH_LENGTH];
            WCHAR Mapped[GC_GLYPH_LENGTH];

            HRESULT Status = StripMarks(SortName, Glyph, Stripped);
            if (FAILED(Status))
                return Status;
            if (!LCMapStringEx(SortName, LCMAP_UPPERCASE | LCMAP_HIRAGANA | LCMAP_HALFWIDTH | LCMAP_LINGUISTIC_CASING, Stripped, -1,
                               Mapped, ARRAYSIZE(Mapped), nullptr, nullptr, 0))
            {
                return LastErrorResult();
            }
            Label = Mapped;
            return S_OK;
        }
    }

    PCWSTR Display = PoolString(Found->Label);
    if (!Display || !PoolString(Found->First))
        return E_FAIL;
    Label = Display;
    return S_OK;
}

/* The NLS sort name for a language, or for the user locale when there is none */
HRESULT
SortNameOf(
    _In_opt_ HSTRING Language,
    _Out_ std::wstring &SortName)
{
    WCHAR Name[LOCALE_NAME_MAX_LENGTH] = {};

    if (!Language)
    {
        if (!GetUserDefaultLocaleName(Name, ARRAYSIZE(Name)))
            return LastErrorResult();
        SortName = Name;
        return S_OK;
    }

    if (!GlIsWellFormedTag(rt::View(Language)))
        return E_INVALIDARG;
    if (!GetLocaleInfoEx(WindowsGetStringRawBuffer(Language, nullptr), LOCALE_SNAME, Name, ARRAYSIZE(Name)))
        return LastErrorResult();

    DWORD Constructed = 0;
    if (!GetLocaleInfoEx(Name, LOCALE_ICONSTRUCTEDLOCALE | LOCALE_RETURN_NUMBER, reinterpret_cast<PWSTR>(&Constructed),
                         sizeof(Constructed) / sizeof(WCHAR)))
    {
        return LastErrorResult();
    }
    if (Constructed == 1 && !ResolveLocaleName(Name, Name, ARRAYSIZE(Name)))
        return LastErrorResult();

    SortName = Name;
    return S_OK;
}

class CharacterGrouping final : public rt::Object<CharacterGrouping, wgc::ICharacterGrouping>
{
public:
    static const wchar_t *ClassName() { return L"Windows.Globalization.Collation.CharacterGrouping"; }

    HRESULT
    Initialize(
        _In_ PCWSTR First,
        _In_ PCWSTR Label)
    {
        HRESULT Status = m_First.Set(First);
        if (FAILED(Status))
            return Status;
        return m_Label.Set(DisplayLabel(Label));
    }

    STDMETHODIMP
    get_First(
        _Out_ HSTRING *Value) override
    {
        return m_First.CopyTo(Value);
    }

    STDMETHODIMP
    get_Label(
        _Out_ HSTRING *Value) override
    {
        return m_Label.CopyTo(Value);
    }

private:
    rt::String m_First;
    rt::String m_Label;
};

class CharacterGroupings final : public rt::Object<CharacterGroupings, wgc::ICharacterGroupings,
                                                   wfc::IVectorView<wgc::CharacterGrouping *>, wfc::IIterable<wgc::CharacterGrouping *>>
{
public:
    static const wchar_t *ClassName() { return L"Windows.Globalization.Collation.CharacterGroupings"; }

    HRESULT
    Initialize(
        _In_opt_ HSTRING Language)
    {
        HRESULT Status = SortNameOf(Language, m_SortName);
        if (FAILED(Status))
            return Status;

        std::vector<rt::ComPtr<wgc::ICharacterGrouping>> Items;
        try
        {
            /* Gaps between groups are listed as unlabeled groups, as is the tail after the last one */
            const GC_ALPHABET &Alphabet = DefaultAlphabet(m_SortName.c_str());
            const GC_GROUP *Groups = &GcGroups[Alphabet.FirstGroup];

            if (Alphabet.GroupCount != 0)
            {
                PCWSTR PreviousEnd = PoolString(Groups[0].First);

                for (UINT16 Index = 0; Index < Alphabet.GroupCount; Index++)
                {
                    PCWSTR First = PoolString(Groups[Index].First);

                    if (CompareStringOrdinal(First, -1, PreviousEnd, -1, FALSE) != CSTR_EQUAL)
                    {
                        Status = Add(Items, PreviousEnd, L"");
                        if (FAILED(Status))
                            return Status;
                    }
                    Status = Add(Items, First, PoolString(Groups[Index].Label));
                    if (FAILED(Status))
                        return Status;
                    PreviousEnd = PoolString(Groups[Index].End);
                }
                Status = Add(Items, PreviousEnd, L"");
                if (FAILED(Status))
                    return Status;
            }
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }

        Status = DtCreateObjectView<wgc::CharacterGrouping, wgc::ICharacterGrouping>(std::move(Items), m_View.Put());
        if (FAILED(Status))
            return Status;
        return m_View.As(m_Iterable);
    }

    STDMETHODIMP
    Lookup(
        _In_ HSTRING Text,
        _Out_ HSTRING *Result) override
    {
        if (!Result)
            return E_POINTER;
        *Result = nullptr;
        if (rt::HasEmbeddedNull(Text))
            return E_INVALIDARG;

        try
        {
            std::wstring Label;
            HRESULT Status = GroupLabel(m_SortName.c_str(), WindowsGetStringRawBuffer(Text, nullptr), Label);
            if (FAILED(Status))
                return Status;
            return rt::MakeString(DisplayLabel(Label.c_str()), Result);
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
    }

    STDMETHODIMP
    GetAt(
        _In_ UINT32 Index,
        _Out_ wgc::ICharacterGrouping **Item) override
    {
        return m_View->GetAt(Index, Item);
    }

    STDMETHODIMP
    get_Size(
        _Out_ UINT32 *Size) override
    {
        return m_View->get_Size(Size);
    }

    STDMETHODIMP
    IndexOf(
        _In_opt_ wgc::ICharacterGrouping *Item,
        _Out_ UINT32 *Index,
        _Out_ boolean *Found) override
    {
        return m_View->IndexOf(Item, Index, Found);
    }

    STDMETHODIMP
    GetMany(
        _In_ UINT32 Start,
        _In_ UINT32 Capacity,
        _Out_writes_to_(Capacity, *Actual) wgc::ICharacterGrouping **Items,
        _Out_ UINT32 *Actual) override
    {
        return m_View->GetMany(Start, Capacity, Items, Actual);
    }

    STDMETHODIMP
    First(
        _Outptr_ wfc::IIterator<wgc::CharacterGrouping *> **Iterator) override
    {
        return m_Iterable->First(Iterator);
    }

private:
    static HRESULT
    Add(
        _Inout_ std::vector<rt::ComPtr<wgc::ICharacterGrouping>> &Items,
        _In_ PCWSTR First,
        _In_ PCWSTR Label)
    {
        rt::ComPtr<CharacterGrouping> Grouping = rt::Make<CharacterGrouping>();
        if (!Grouping)
            return E_OUTOFMEMORY;
        HRESULT Status = Grouping->Initialize(First ? First : L"", Label ? Label : L"");
        if (FAILED(Status))
            return Status;
        Items.emplace_back(Grouping.Get());
        return S_OK;
    }

    std::wstring m_SortName;
    rt::ComPtr<wfc::IVectorView<wgc::CharacterGrouping *>> m_View;
    rt::ComPtr<wfc::IIterable<wgc::CharacterGrouping *>> m_Iterable;
};

HRESULT
CreateGroupings(
    _In_opt_ HSTRING Language,
    _Outptr_ wgc::ICharacterGroupings **Result)
{
    rt::ComPtr<CharacterGroupings> Created = rt::Make<CharacterGroupings>();
    if (!Created)
        return E_OUTOFMEMORY;
    HRESULT Status = Created->Initialize(Language);
    if (FAILED(Status))
        return Status;
    *Result = Created.Detach();
    return S_OK;
}

class CharacterGroupingsFactory final : public rt::ActivationFactory<CharacterGroupingsFactory, wgc::ICharacterGroupingsFactory>
{
public:
    static const wchar_t *ClassName() { return L"Windows.Globalization.Collation.CharacterGroupings"; }

    STDMETHODIMP
    ActivateInstance(
        _Outptr_ IInspectable **Instance) override
    {
        if (!Instance)
            return E_POINTER;
        *Instance = nullptr;

        wgc::ICharacterGroupings *Created;
        HRESULT Status = CreateGroupings(nullptr, &Created);
        if (FAILED(Status))
            return Status;
        *Instance = Created;
        return S_OK;
    }

    STDMETHODIMP
    Create(
        _In_ HSTRING Language,
        _Outptr_ wgc::ICharacterGroupings **Result) override
    {
        if (!Result)
            return E_POINTER;
        *Result = nullptr;
        return CreateGroupings(Language, Result);
    }
};

}

HRESULT
GlCreateCharacterGroupingsFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<CharacterGroupingsFactory>(Factory);
}
