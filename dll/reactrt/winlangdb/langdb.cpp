/*
 * PROJECT:     ReactOS Languages Database
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Language database lookup, search and listing
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "winlangdb.hpp"

#include <algorithm>

#define WLD_NO_TAG              (~0ULL)
#define WLD_SEARCH_FLAGS        (NORM_LINGUISTIC_CASING | FIND_FROMSTART | NORM_IGNOREWIDTH | \
                                 LINGUISTIC_IGNOREDIACRITIC | LINGUISTIC_IGNORECASE)

typedef const WLD_LANGUAGE *PCWLD_LANGUAGE;
typedef std::vector<PCWLD_LANGUAGE> WldEntryList;

static const WCHAR WldTokenDelimiters[] = L" -;,()[]";

struct WldPseudoInfo
{
    PCWSTR Tag;
    ULONG Script;
};

static const WldPseudoInfo WldPseudoScripts[] =
{
    { L"qps-ploc", WLD_SCRIPT_LATIN },
    { L"qps-ploca", WLD_SCRIPT_JAPANESE },
    { L"qps-plocm", WLD_SCRIPT_ARABIC },
    { L"ar-ploc-SA", WLD_SCRIPT_ARABIC },
    { L"ja-ploc-JP", WLD_SCRIPT_JAPANESE },
    { L"en-locr-US", WLD_SCRIPT_LATIN },
};

static
INT
WldIndexOf(
    _In_ PCWLD_LANGUAGE Entry)
{
    return (INT)(Entry - WldLanguages);
}

/* Entries sharing the language and script subtags of the given compact tag */
static
std::pair<PCWLD_LANGUAGE, PCWLD_LANGUAGE>
WldLanguageScriptRange(
    _In_ ULONGLONG CompactTag)
{
    PCWLD_LANGUAGE First = WldLanguages;
    PCWLD_LANGUAGE Last = WldLanguages + WLD_LANGUAGE_COUNT;
    ULONGLONG Key = CompactTag & WLD_LANG_SCRIPT_MASK;

    First = std::lower_bound(First, Last, Key,
        [](const WLD_LANGUAGE &Entry, ULONGLONG Value)
        {
            return (Entry.Tag & WLD_LANG_SCRIPT_MASK) < Value;
        });
    Last = std::upper_bound(First, Last, Key,
        [](ULONGLONG Value, const WLD_LANGUAGE &Entry)
        {
            return Value < (Entry.Tag & WLD_LANG_SCRIPT_MASK);
        });
    return std::make_pair(First, Last);
}

static
PCWLD_LANGUAGE
WldGetEntry(
    _In_ ULONGLONG Tag)
{
    PCWLD_LANGUAGE Last = WldLanguages + WLD_LANGUAGE_COUNT;
    PCWLD_LANGUAGE Entry;

    Entry = std::lower_bound(WldLanguages, Last, Tag,
        [](const WLD_LANGUAGE &Item, ULONGLONG Value)
        {
            return Item.Tag < Value;
        });
    if (Entry == Last || Entry->Tag != Tag)
        WldThrow(E_FAIL);
    return Entry;
}

/* Compact tag of a tag that round trips through the compact form, or WLD_NO_TAG */
static
ULONGLONG
WldGetCompactTag(
    _In_ PCWSTR Tag)
{
    ULONGLONG CompactTag;
    std::wstring RoundTrip;

    if (!WldIsWellFormed(Tag))
        WldThrow(E_INVALIDARG);
    if (!WldIsValid(Tag) || WldIsPseudoLanguage(Tag))
        return WLD_NO_TAG;

    CompactTag = WldCompactTagFromTag(Tag);
    RoundTrip = WldTagFromCompactTag(CompactTag);
    if (!WldAreEquivalent(Tag, RoundTrip.c_str()))
        return WLD_NO_TAG;
    return CompactTag;
}

INT
WldFind(
    _In_ PCWSTR Tag)
{
    ULONGLONG CompactTag = WldGetCompactTag(Tag);
    INT Match = -1;

    if (CompactTag == WLD_NO_TAG)
        return -1;

    auto Range = WldLanguageScriptRange(CompactTag);
    for (PCWLD_LANGUAGE Entry = Range.first; Entry != Range.second; Entry++)
    {
        if ((Entry->Tag & WLD_TAG_MASK) == (CompactTag & WLD_TAG_MASK))
            return WldIndexOf(Entry);

        /* A region-less entry also answers for the locale NLS resolves it to */
        if (!(Entry->Tag & WLD_REGION_MASK))
        {
            std::wstring EntryTag = WldTagFromCompactTag(Entry->Tag);
            std::wstring NlsTag = WldValidNlsTag(EntryTag.c_str());

            if (!NlsTag.empty() && WldAreEquivalent(Tag, NlsTag.c_str()))
                Match = WldIndexOf(Entry);
        }
    }
    return Match;
}

/* NLS name of a database tag, falling back to its NLS form, its language and then the tag */
static
std::wstring
WldEntryLocaleName(
    _In_ const std::wstring &Tag,
    _In_ LCTYPE Type)
{
    std::wstring Name = WldLocaleName(Tag.c_str(), Type);
    std::wstring NlsTag;
    SIZE_T Dash;

    if (!Name.empty())
        return Name;

    NlsTag = WldValidNlsTag(Tag.c_str());
    if (!NlsTag.empty())
    {
        Name = WldLocaleName(NlsTag.c_str(), Type);
        if (!Name.empty())
            return Name;
    }

    Dash = Tag.find(L'-');
    if (Dash != std::wstring::npos)
    {
        Name = WldLocaleName(Tag.substr(0, Dash).c_str(), Type);
        if (!Name.empty())
            return Name;
    }
    return Tag;
}

static
std::wstring
WldEntryNativeName(
    _In_ PCWLD_LANGUAGE Entry)
{
    if (!(Entry->Flags & WLD_FLAG_NATIVE_NAME))
        return std::wstring();
    return WldEntryLocaleName(WldTagFromCompactTag(Entry->Tag), LOCALE_SNATIVEDISPLAYNAME);
}

static
std::wstring
WldEntryLocalizedName(
    _In_ PCWLD_LANGUAGE Entry)
{
    if (!(Entry->Flags & WLD_FLAG_LOCALIZED_NAME))
        return std::wstring();
    return WldEntryLocaleName(WldTagFromCompactTag(Entry->Tag), LOCALE_SLOCALIZEDDISPLAYNAME);
}

static
std::wstring
WldEntryEnglishName(
    _In_ PCWLD_LANGUAGE Entry)
{
    if (!Entry->Tag)
        return std::wstring();
    return WldInvariantLanguageName(Entry->Tag);
}

static
std::wstring
WldEntryScriptName(
    _In_ PCWLD_LANGUAGE Entry)
{
    if (Entry->Script >= WLD_SCRIPT_COUNT)
        return std::wstring();
    return std::wstring(WldScripts[Entry->Script].Name);
}

static
std::wstring
WldWithTag(
    _In_ const std::wstring &Name,
    _In_ const std::wstring &Tag)
{
    return Name + L" (" + Tag + L")";
}

static
WldLanguageInfo
WldPseudoLanguageInfo(
    _In_ PCWSTR Tag)
{
    WldLanguageInfo Info;

    for (const WldPseudoInfo &Pseudo : WldPseudoScripts)
    {
        if (CompareStringOrdinal(Tag, -1, Pseudo.Tag, -1, TRUE) != CSTR_EQUAL)
            continue;

        Info.Native = WldLocaleName(Pseudo.Tag, LOCALE_SNATIVEDISPLAYNAME);
        if (Info.Native.empty())
            Info.Native = Pseudo.Tag;
        Info.English = Info.Native;
        Info.Localized = WldLocaleName(Pseudo.Tag, LOCALE_SLOCALIZEDDISPLAYNAME);
        if (Info.Localized.empty())
            Info.Localized = Pseudo.Tag;
        Info.Script = WldScripts[Pseudo.Script].Name;
        Info.Cached = Info.Localized;
        return Info;
    }

    WldThrow(E_FAIL);
}

/* Names for a tag the database does not list */
static
WldLanguageInfo
WldUnlistedLanguageInfo(
    _In_ PCWSTR Tag)
{
    WldLanguageInfo Info;
    std::wstring Normalized;
    ULONGLONG CompactTag;
    ULONG Language;

    if (!WldIsWellFormed(Tag))
        WldThrow(E_INVALIDARG);
    if (WldIsPseudoLanguage(Tag))
        return WldPseudoLanguageInfo(Tag);

    Normalized = WldNormalizeTag(Tag);
    CompactTag = WldCompactTagFromTag(Normalized.c_str());
    Language = WLD_TAG_LANGUAGE(CompactTag);
    Info.Cached = Tag;
    if (Language)
    {
        Info.English = WldWithTag(WldInvariantLanguageName(CompactTag), Normalized);
        Info.Cached = Info.English;
        if (Language - WLD_PRIVATE_LANGUAGE_FIRST < WLD_PRIVATE_LANGUAGE_COUNT)
            Info.Localized = Info.English;
    }
    Info.Script = WldScriptName(WLD_TAG_SCRIPT(CompactTag));
    return Info;
}

/* Names for an unlisted tag whose language and script match a listed entry */
static
WldLanguageInfo
WldDerivedLanguageInfo(
    _In_ PCWSTR Tag,
    _In_ PCWLD_LANGUAGE Entry)
{
    WldLanguageInfo Info;
    std::wstring Display;

    if (!WldIsWellFormed(Tag))
        WldThrow(E_INVALIDARG);

    Display = WldNormalizeTag(Tag);
    if (Display.empty())
        Display = Tag;

    Info.Native = WldEntryNativeName(Entry);
    if (!Info.Native.empty())
        Info.Native = WldWithTag(Info.Native, Display);
    Info.Localized = WldEntryLocalizedName(Entry);
    Info.Cached = Info.Localized.empty() ? std::wstring(Tag) : Info.Localized;
    if (!Info.Localized.empty())
        Info.Localized = WldWithTag(Info.Localized, Display);
    Info.English = WldEntryEnglishName(Entry);
    if (!Info.English.empty())
        Info.English = WldWithTag(Info.English, Display);
    Info.Script = WldEntryScriptName(Entry);
    return Info;
}

WldLanguageInfo
WldLookup(
    _In_opt_ PCWSTR Tag)
{
    WldLanguageInfo Info;
    ULONGLONG BaseTag;
    INT Index;

    if (!Tag)
        WldThrow(E_POINTER);
    if (!*Tag)
        WldThrow(E_INVALIDARG);

    Index = WldFind(Tag);
    if (Index != -1)
    {
        PCWLD_LANGUAGE Entry = &WldLanguages[Index];

        Info.Native = WldEntryNativeName(Entry);
        Info.Localized = WldEntryLocalizedName(Entry);
        Info.English = WldEntryEnglishName(Entry);
        Info.Script = WldEntryScriptName(Entry);
        Info.Cached = Info.Localized.empty() ? std::wstring(Tag) : Info.Localized;
        return Info;
    }

    if (!WldIsWellFormed(Tag))
        WldThrow(E_INVALIDARG);

    if (!WldIsPseudoLanguage(Tag))
    {
        BaseTag = WldCompactTagFromTag(Tag) & WLD_LANG_SCRIPT_MASK;
        if (WLD_TAG_LANGUAGE(BaseTag))
        {
            std::wstring Base = WldTagFromCompactTag(BaseTag);

            Index = WldFind(Base.c_str());
            if (Index != -1)
                return WldDerivedLanguageInfo(Tag, &WldLanguages[Index]);
        }
    }
    return WldUnlistedLanguageInfo(Tag);
}

static
std::vector<std::wstring>
WldTokenize(
    _In_ const std::wstring &Text)
{
    std::vector<std::wstring> Tokens;
    SIZE_T Start = 0;

    while (Start < Text.size())
    {
        SIZE_T End = Text.find_first_of(WldTokenDelimiters, Start);

        if (End == std::wstring::npos)
        {
            Tokens.push_back(Text.substr(Start));
            break;
        }

        /* Only a leading delimiter run can leave an empty token here */
        Tokens.push_back(Text.substr(Start, End - Start));
        Start = Text.find_first_not_of(WldTokenDelimiters, End);
        if (Start == std::wstring::npos)
            break;
    }
    return Tokens;
}

/* Every query token has to start a distinct name token */
static
BOOLEAN
WldPrefixMatchTokens(
    _Inout_ std::vector<std::wstring> &Names,
    _Inout_ std::vector<std::wstring> &Queries)
{
    SIZE_T NameCount = Names.size();
    SIZE_T QueryCount = Queries.size();

    if (Queries.empty())
        return TRUE;

    for (SIZE_T NameIndex = 0; NameIndex < NameCount; NameIndex++)
    {
        for (SIZE_T QueryIndex = 0; QueryIndex < QueryCount; QueryIndex++)
        {
            const std::wstring &Name = Names[NameIndex];
            const std::wstring &Query = Queries[QueryIndex];

            if (FindNLSStringEx(NULL, WLD_SEARCH_FLAGS, Name.c_str(), (INT)Name.size(),
                                Query.c_str(), (INT)Query.size(), NULL, NULL, NULL, 0) != 0)
            {
                continue;
            }

            std::wstring SavedName = Names[NameIndex];
            std::wstring SavedQuery = Queries[QueryIndex];

            Names.erase(Names.begin() + NameIndex);
            Queries.erase(Queries.begin() + QueryIndex);
            if (WldPrefixMatchTokens(Names, Queries))
                return TRUE;
            Queries.insert(Queries.begin() + QueryIndex, SavedQuery);
            Names.insert(Names.begin() + NameIndex, SavedName);
        }
    }
    return FALSE;
}

static
BOOLEAN
WldWordListsMatch(
    _In_ const std::wstring &Name,
    _In_ const std::wstring &Query)
{
    std::vector<std::wstring> QueryTokens = WldTokenize(Query);
    std::vector<std::wstring> NameTokens = WldTokenize(Name);

    if (NameTokens.empty() || NameTokens.size() < QueryTokens.size())
        return FALSE;
    return WldPrefixMatchTokens(NameTokens, QueryTokens);
}

/* Alias names are resource only data and are not searched */
static
BOOLEAN
WldMatchesLanguage(
    _In_ PCWLD_LANGUAGE Entry,
    _In_ const std::wstring &Query)
{
    return WldWordListsMatch(WldTagFromCompactTag(Entry->Tag), Query) ||
           WldWordListsMatch(WldEntryNativeName(Entry), Query) ||
           WldWordListsMatch(WldEntryLocalizedName(Entry), Query) ||
           WldWordListsMatch(WldEntryEnglishName(Entry), Query);
}

static
BOOLEAN
WldMatchesQuery(
    _In_ PCWLD_LANGUAGE Entry,
    _In_ const std::wstring &Query,
    _In_ BOOLEAN LeavesOnly)
{
    if (!LeavesOnly)
        return WldMatchesLanguage(Entry, Query);
    if (Entry->Flags & WLD_FLAG_HAS_CHILDREN)
        return FALSE;
    if ((Entry->Flags & WLD_FLAG_VISIBLE) || !Entry->Parent)
        return WldMatchesLanguage(Entry, Query);

    /* A hidden leaf only shows up when its parent would not */
    return WldMatchesLanguage(Entry, Query) && !WldMatchesLanguage(WldGetEntry(Entry->Parent), Query);
}

static
WldEntryList
WldTakeMatching(
    _In_ PCWLD_LANGUAGE First,
    _In_ PCWLD_LANGUAGE Last,
    _In_ const std::wstring &Query,
    _In_ BOOLEAN LeavesOnly)
{
    WldEntryList Matches;

    for (PCWLD_LANGUAGE Entry = First; Entry != Last; Entry++)
    {
        if (WldMatchesQuery(Entry, Query, LeavesOnly))
            Matches.push_back(Entry);
    }
    return Matches;
}

static
WldEntryList
WldChildEntries(
    _In_ PCWSTR Tag)
{
    WldEntryList Children;
    ULONGLONG CompactTag = WldGetCompactTag(Tag);

    if (CompactTag == WLD_NO_TAG)
        return Children;

    auto Range = WldLanguageScriptRange(CompactTag);
    if (Range.first == Range.second)
        return Children;
    if ((Range.first->Tag & WLD_TAG_MASK) != (CompactTag & WLD_TAG_MASK) ||
        !(Range.first->Flags & WLD_FLAG_HAS_CHILDREN))
    {
        return Children;
    }

    for (PCWLD_LANGUAGE Entry = Range.first + 1; Entry != Range.second; Entry++)
    {
        if ((Entry->Flags & WLD_FLAG_VISIBLE) && Entry->Parent)
            Children.push_back(Entry);
    }
    return Children;
}

static
BOOLEAN
WldListContainsTag(
    _In_ const WldEntryList &Entries,
    _In_ ULONGLONG Tag)
{
    for (PCWLD_LANGUAGE Entry : Entries)
    {
        if (Entry->Tag == Tag)
            return TRUE;
    }
    return FALSE;
}

/* Index of the entry a non-normalized query names, or -1 */
static
INT
WldFindAliasedQuery(
    _In_ PCWSTR Query)
{
    std::wstring Normalized;

    if (!WldIsWellFormed(Query))
        return -1;

    Normalized = WldNormalizeTag(Query);
    if (Normalized.empty() || Normalized == Query)
        return -1;
    return WldFind(Query);
}

static
VOID
WldAppendAliasedEntry(
    _In_ PCWSTR Query,
    _Inout_ WldEntryList &Entries)
{
    INT Index = WldFindAliasedQuery(Query);

    if (Index == -1)
        return;
    if (!WldListContainsTag(Entries, WldLanguages[Index].Tag))
        Entries.push_back(&WldLanguages[Index]);
}

static
VOID
WldAppendAliasedLeafEntries(
    _In_ PCWSTR Query,
    _Inout_ WldEntryList &Entries)
{
    INT Index = WldFindAliasedQuery(Query);
    ULONGLONG CompactTag;

    if (Index == -1 || WldListContainsTag(Entries, WldLanguages[Index].Tag))
        return;

    CompactTag = WldGetCompactTag(Query);
    if (CompactTag == WLD_NO_TAG)
        return;

    auto Range = WldLanguageScriptRange(CompactTag);
    if (Range.first == Range.second ||
        (Range.first->Tag & WLD_TAG_MASK) != (CompactTag & WLD_TAG_MASK))
    {
        return;
    }

    for (PCWLD_LANGUAGE Entry = Range.first; Entry != Range.second; Entry++)
    {
        if ((Entry->Flags & WLD_FLAG_VISIBLE) && !(Entry->Flags & WLD_FLAG_HAS_CHILDREN))
            Entries.push_back(Entry);
    }
}

static
ULONGLONG
WldParentOrSelf(
    _In_ PCWLD_LANGUAGE Entry)
{
    return (Entry->Parent ? Entry->Parent : Entry->Tag) & WLD_TAG_MASK;
}

/* Two matches under the same parent collapse into that parent */
static
VOID
WldCoalesceSiblings(
    _Inout_ WldEntryList &Entries)
{
    WldEntryList Unique;

    if (Entries.empty())
        return;

    std::sort(Entries.begin(), Entries.end(),
        [](PCWLD_LANGUAGE Left, PCWLD_LANGUAGE Right)
        {
            return WldParentOrSelf(Left) < WldParentOrSelf(Right);
        });

    for (SIZE_T i = 1; i < Entries.size(); i++)
    {
        if (WldParentOrSelf(Entries[i - 1]) != WldParentOrSelf(Entries[i]))
            continue;

        Entries[i - 1] = WldGetEntry(Entries[i - 1]->Parent);
        Entries[i] = WldGetEntry(Entries[i]->Parent);
    }

    for (PCWLD_LANGUAGE Entry : Entries)
    {
        if (!WldListContainsTag(Unique, Entry->Tag))
            Unique.push_back(Entry);
    }
    Entries.swap(Unique);
}

struct WldSortItem
{
    PCWLD_LANGUAGE Entry;
    std::wstring Localized;
    std::wstring Script;
};

static
std::vector<std::wstring>
WldSortedTags(
    _In_ const WldEntryList &Entries,
    _In_ INT SortOrder)
{
    std::vector<WldSortItem> Items;
    std::vector<std::wstring> Tags;

    if (SortOrder != WLD_SORT_DISPLAY_NAME && SortOrder != WLD_SORT_SCRIPT_DISPLAY_NAME)
        WldThrow(E_INVALIDARG);

    Items.reserve(Entries.size());
    for (PCWLD_LANGUAGE Entry : Entries)
        Items.push_back({ Entry, WldEntryLocalizedName(Entry), WldEntryScriptName(Entry) });

    if (SortOrder == WLD_SORT_DISPLAY_NAME)
    {
        std::sort(Items.begin(), Items.end(),
            [](const WldSortItem &Left, const WldSortItem &Right)
            {
                return WldCompareUserLocale(Left.Localized, Right.Localized) < 0;
            });
    }
    else
    {
        std::sort(Items.begin(), Items.end(),
            [](const WldSortItem &Left, const WldSortItem &Right)
            {
                INT Result = WldCompareUserLocale(Left.Script, Right.Script);

                if (!Result)
                    return WldCompareUserLocale(Left.Localized, Right.Localized) < 0;
                return Result < 0;
            });
    }

    Tags.reserve(Items.size());
    for (const WldSortItem &Item : Items)
        Tags.push_back(WldTagFromCompactTag(Item.Entry->Tag));

    WldNormalizeList(Tags);
    WldRemoveDuplicates(Tags);
    return Tags;
}

static
BOOLEAN
WldIsValidUserSuppliedTag(
    _In_ const std::wstring &Query)
{
    SIZE_T Length = Query.size();
    ULONGLONG CompactTag;
    ULONG Language;

    if (WldGetSubtagMap(Query.c_str()) & WLD_SUBTAG_EXTLANG)
        return FALSE;
    if (!WldIsValid(Query.c_str()))
        return FALSE;
    if (Length != 2 && Length != 3)
    {
        if (Length <= 4 || (Query[2] != L'-' && Query[3] != L'-'))
            return FALSE;
    }

    CompactTag = WldCompactTagFromTag(Query.c_str());
    Language = WLD_TAG_LANGUAGE(CompactTag);
    if (WldIsImeScript(WLD_TAG_SCRIPT(CompactTag)) ||
        Language == WldRestrictedLanguageIds[0] ||
        Language == WldRestrictedLanguageIds[1])
    {
        return Language == 77;
    }
    return TRUE;
}

/* A query that is itself a usable tag is answered with that tag alone */
static
std::wstring
WldQueryAsUserTag(
    _In_ const std::wstring &Query,
    _In_ BOOLEAN Enabled)
{
    INT Index;

    if (!Enabled || !WldIsWellFormed(Query.c_str()))
        return std::wstring();

    Index = WldFind(Query.c_str());
    if (Index == -1)
    {
        if (!WldIsValidUserSuppliedTag(Query))
            return std::wstring();
    }
    else
    {
        if (WldLanguages[Index].Flags & WLD_FLAG_HAS_CHILDREN)
            return std::wstring();
        if (Query.find(L'-') == std::wstring::npos)
            return std::wstring();
    }
    return WldNormalizeTag(Query.c_str());
}

std::vector<std::wstring>
WldGetChildLanguages(
    _In_opt_ PCWSTR Tag,
    _In_ INT SortOrder,
    _In_opt_ PCWSTR Query)
{
    std::vector<std::wstring> Result;
    WldEntryList Entries;
    BOOLEAN TopLevel;

    if (!Tag || !Query)
        WldThrow(E_POINTER);

    TopLevel = (*Tag == UNICODE_NULL);
    std::wstring UserTag = WldQueryAsUserTag(Query, TopLevel);
    if (!UserTag.empty())
    {
        Result.push_back(UserTag);
        return Result;
    }

    if (*Query)
    {
        if (!TopLevel)
        {
            WldEntryList Children = WldChildEntries(Tag);

            for (PCWLD_LANGUAGE Entry : Children)
            {
                if (WldMatchesQuery(Entry, Query, FALSE))
                    Entries.push_back(Entry);
            }
        }
        else
        {
            Entries = WldTakeMatching(WldLanguages, WldLanguages + WLD_LANGUAGE_COUNT, Query, FALSE);
            WldAppendAliasedEntry(Query, Entries);
            WldCoalesceSiblings(Entries);
        }
    }
    else if (!TopLevel)
    {
        Entries = WldChildEntries(Tag);
    }
    else
    {
        for (const WLD_LANGUAGE &Entry : WldLanguages)
        {
            if ((Entry.Flags & WLD_FLAG_VISIBLE) && !Entry.Parent)
                Entries.push_back(&Entry);
        }
    }

    return WldSortedTags(Entries, SortOrder);
}

std::vector<std::wstring>
WldGetLeafLanguages(
    _In_ INT SortOrder,
    _In_opt_ PCWSTR Query)
{
    std::vector<std::wstring> Result;
    WldEntryList Entries;

    if (!Query)
        WldThrow(E_POINTER);

    std::wstring UserTag = WldQueryAsUserTag(Query, TRUE);
    if (!UserTag.empty())
    {
        Result.push_back(UserTag);
        return Result;
    }

    if (*Query)
    {
        Entries = WldTakeMatching(WldLanguages, WldLanguages + WLD_LANGUAGE_COUNT, Query, TRUE);
        WldAppendAliasedLeafEntries(Query, Entries);
    }
    else
    {
        for (const WLD_LANGUAGE &Entry : WldLanguages)
        {
            if ((Entry.Flags & WLD_FLAG_VISIBLE) && !(Entry.Flags & WLD_FLAG_HAS_CHILDREN))
                Entries.push_back(&Entry);
        }
    }

    return WldSortedTags(Entries, SortOrder);
}

std::wstring
WldIsoScriptName(
    _In_opt_ PCWSTR Code)
{
    const WLD_SCRIPT *First = WldScripts;
    const WLD_SCRIPT *Last = WldScripts + WLD_SCRIPT_COUNT;
    const WLD_SCRIPT *Script;

    if (!Code)
        WldThrow(E_POINTER);
    if (!*Code)
        WldThrow(E_INVALIDARG);

    auto CodeLess = [](PCWSTR Left, PCWSTR Right)
    {
        INT Result = CompareStringOrdinal(Left, -1, Right, -1, TRUE);

        if (!Result)
        {
            HRESULT hr = WldResultFromLastError();

            WldThrow(SUCCEEDED(hr) ? E_FAIL : hr);
        }
        return Result == CSTR_LESS_THAN;
    };

    Script = std::lower_bound(First, Last, Code,
        [&CodeLess](const WLD_SCRIPT &Item, PCWSTR Value)
        {
            return CodeLess(Item.Code, Value);
        });
    if (Script == Last || CodeLess(Code, Script->Code))
        WldThrow(E_INVALIDARG);
    return std::wstring(Script->Name);
}
