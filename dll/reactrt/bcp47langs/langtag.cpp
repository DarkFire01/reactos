/*
 * PROJECT:     ReactOS BCP47 Language Classes
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Language tag parsing, validation and formatting
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "bcp47core.hpp"
#include <algorithm>

#define LANG_ID_QPS 6097
#define LANG_ID_QUT 6211
#define LANG_ID_BE 14
#define LANG_ID_CA 23
#define LANG_ID_EN 38
#define LANG_ID_ZH 189
#define LANG_ID_SPECIAL_COMPARE 7534
#define VARIANT_TARASK 75
#define VARIANT_VALENCIA 81
#define REGION_ID_US 265
#define REGION_ID_GB 89
#define REGION_ID_UNKNOWN 312
#define REGION_ID_LAST_ALPHA 312

static const WCHAR UserProfileKey[] = L"Control Panel\\International\\User Profile";

static
BOOLEAN
IsLetter(
    _In_ WCHAR Char)
{
    return (WCHAR)((Char | 0x20) - L'a') <= 25;
}

static
BOOLEAN
IsDigit(
    _In_ WCHAR Char)
{
    return Char >= L'0' && Char <= L'9';
}

static
BOOLEAN
SameText(
    _In_ PCWSTR Left,
    _In_ PCWSTR Right)
{
    return CompareStringOrdinal(Left, -1, Right, -1, TRUE) == CSTR_EQUAL;
}

/* Letters only, five bits each, ending at a dash or the terminator */
static
BOOLEAN
PackLetters(
    _In_ PCWSTR Text,
    _Out_ ULONGLONG *Code)
{
    ULONGLONG Value = 0;
    ULONG Count = 0;

    *Code = 0;
    for (; *Text && *Text != L'-'; Text++)
    {
        if (!IsLetter(*Text) || ++Count > 8)
            return FALSE;
        Value = (Value << 5) + ((*Text | 0x20) - L'a' + 1);
    }
    *Code = Value;
    return TRUE;
}

/* Region codes are either letters or digits stored as four bit values behind a marker */
static
BOOLEAN
PackRegion(
    _In_ PCWSTR Text,
    _Out_ ULONGLONG *Code)
{
    ULONGLONG Value = 0;
    ULONG Count = 0;
    INT Mode = 0;

    *Code = 0;
    for (; *Text && *Text != L'-'; Text++)
    {
        if (++Count > 8)
            return FALSE;
        if (IsDigit(*Text))
        {
            if (Mode == 1)
                return FALSE;
            if (Mode == 0)
            {
                Mode = 2;
                Value = 0x10;
            }
            Value = (Value << 4) + (*Text - L'0' + 1);
        }
        else if (IsLetter(*Text))
        {
            if (Mode == 2)
                return FALSE;
            Mode = 1;
            Value = (Value << 5) + ((*Text | 0x20) - L'a' + 1);
        }
        else
        {
            return FALSE;
        }
    }
    *Code = Value;
    return TRUE;
}

static
BOOLEAN
LookupMap(
    _In_reads_(Count) const ULONG *Map,
    _In_ size_t Count,
    _In_ USHORT Id,
    _In_ BOOLEAN Alias,
    _Out_opt_ PUSHORT Value)
{
    ULONG Key = ((ULONG)Id << 16) | (Alias ? 0x8000 : 0);
    const ULONG *End = Map + Count;
    const ULONG *Hit;

    Hit = std::lower_bound(Map, End, Key, [](ULONG Entry, ULONG Wanted)
    {
        return (Entry & 0xFFFF8000) < Wanted;
    });
    if (Hit == End || (*Hit & 0xFFFF8000) != Key)
        return FALSE;
    if (Value)
        *Value = (USHORT)(*Hit & 0x7FFF);
    return TRUE;
}

static
const USHORT *
FindCode(
    _In_reads_(Count) const USHORT *Codes,
    _In_ size_t Count,
    _In_ ULONGLONG Code)
{
    USHORT Key = (USHORT)Code;
    const USHORT *End = Codes + Count;
    const USHORT *Hit;

    Hit = std::lower_bound(Codes, End, Key, [](USHORT Entry, USHORT Wanted)
    {
        return (USHORT)(Entry >> 1) < Wanted;
    });
    if (Hit == End || (USHORT)(*Hit >> 1) != Key)
        return nullptr;
    return Hit;
}

static
USHORT
FindLanguage(
    _In_ ULONGLONG Code,
    _In_ BOOLEAN FollowAlias)
{
    const USHORT *Hit = FindCode(LtLanguageCodes, LT_LANGUAGE_COUNT, Code);
    USHORT Id, Alias;

    if (!Hit)
        return 0;
    Id = (USHORT)(Hit - LtLanguageCodes + 1);
    if (FollowAlias && (*Hit & 1) && LookupMap(LtLanguageMap, ARRAYSIZE(LtLanguageMap), Id, TRUE, &Alias))
        Id = Alias;
    return Id;
}

static
USHORT
FindScript(
    _In_ ULONGLONG Code)
{
    const ULONG *End = LtScriptCodes + LT_SCRIPT_COUNT;
    const ULONG *Hit = std::lower_bound(LtScriptCodes, End, (ULONG)Code);

    if (Hit == End || *Hit != (ULONG)Code)
        return 0;
    return (USHORT)(Hit - LtScriptCodes + 1);
}

static
USHORT
FindRegion(
    _In_ ULONGLONG Code)
{
    const USHORT *Hit = FindCode(LtRegionCodes, LT_REGION_COUNT, Code);
    USHORT Id, Alias;

    if (!Hit)
        return 0;
    Id = (USHORT)(Hit - LtRegionCodes + 1);
    if ((*Hit & 1) && LookupMap(LtRegionAliases, ARRAYSIZE(LtRegionAliases), Id, FALSE, &Alias))
        Id = Alias;
    return Id;
}

/* First entry with the same language that agrees on every field the key sets */
static
const ULONGLONG *
MatchPacked(
    _In_reads_(Count) const ULONGLONG *Table,
    _In_ size_t Count,
    _In_ ULONGLONG Key)
{
    const ULONGLONG *End = Table + Count;
    ULONGLONG Lang = Key & LT_LANG_MASK;
    ULONGLONG Mask = LT_LANG_MASK;
    auto Range = std::equal_range(Table, End, Lang, [](ULONGLONG Left, ULONGLONG Right)
    {
        return (Left & LT_LANG_MASK) < (Right & LT_LANG_MASK);
    });

    if (Key & LT_SCRIPT_MASK)
        Mask |= LT_SCRIPT_MASK;
    if (Key & LT_REGION_MASK)
        Mask |= LT_REGION_MASK;
    if (Key & LT_VARIANT_MASK)
        Mask |= LT_VARIANT_MASK;

    for (const ULONGLONG *Entry = Range.first; Entry != Range.second; Entry++)
    {
        if ((*Entry & Mask) == (Key & Mask))
            return Entry;
    }
    return nullptr;
}

/* Default script for a language that has no entry in the script map */
static
USHORT
FallbackScript(
    _In_ USHORT Lang)
{
    switch (Lang)
    {
        case 5611:
            return LT_SCRIPT_ARAB;
        case 107:
        case 184:
        case 2137:
        case 2558:
        case 6229:
            return LT_SCRIPT_LATN;
        default:
            return 0;
    }
}

/* Region index in LtRegionInfo at or after a region id */
static
ULONG
RegionInfoIndex(
    _In_ ULONG Id)
{
    ULONG Index;

    for (Index = 0; Index < ARRAYSIZE(LtRegionInfo) - 1; Index++)
    {
        if (LtRegionInfo[Index].Id >= Id)
            break;
    }
    return Index;
}

static
USHORT
ContainerOf(
    _In_ USHORT Numeric)
{
    ULONG Index;

    if (Numeric <= 1)
        return 0;
    for (Index = ARRAYSIZE(LtRegionInfo) - 1; Index > 0; Index--)
    {
        if (LtRegionInfo[Index].Numeric == Numeric)
            return LtRegionInfo[Index].Container;
    }
    return 1;
}

static
ULONG
RegionIdFromText(
    _In_ PCWSTR Text)
{
    INT Numeric = _wtoi(Text);
    ULONGLONG Code;
    ULONG Index;

    if (Numeric > 0)
    {
        for (Index = 0; Index < ARRAYSIZE(LtRegionInfo); Index++)
        {
            if (LtRegionInfo[Index].Numeric == Numeric)
                return LtRegionInfo[Index].Id;
        }
        return 0;
    }
    if (!PackRegion(Text, &Code))
        return 0;
    return FindRegion(Code);
}

LangTag::LangTag()
{
    Reset();
}

LangTag::LangTag(
    _In_opt_ PCWSTR Tag,
    _In_ BOOLEAN Strict)
{
    Reset();
    m_Strict = Strict;
    Load(Tag);
}

LangTag::LangTag(
    _In_ ULONGLONG Packed)
{
    USHORT Lang = LT_LANG_OF(Packed);
    USHORT Script = LT_SCRIPT_OF(Packed);
    USHORT Region = LT_REGION_OF(Packed);
    USHORT Variant = LT_VARIANT_OF(Packed);
    USHORT Derived = 0, Default;
    BOOLEAN Implied = FALSE;
    const ULONGLONG *Hit;

    Reset();
    m_State = StParsed | StChecked | StWellFormed;
    if (Lang < LT_LANGUAGE_COUNT + 1 && Script >= 1 && Script <= LT_SCRIPT_COUNT &&
        Region < LT_REGION_COUNT + 1 && Variant < LT_VARIANT_LIMIT)
    {
        m_State |= StValid;
    }

    if (Region)
    {
        Hit = MatchPacked(LtRegionScriptTags, ARRAYSIZE(LtRegionScriptTags), Packed & ~LT_SCRIPT_MASK);
        if (Hit)
        {
            Derived = LT_SCRIPT_OF(*Hit);
            if (!MatchPacked(LtParentTags, ARRAYSIZE(LtParentTags), LT_PACK(Lang, Derived, 0, 0)))
                Region = 0;
        }
    }

    if (Lang >= 1 && Lang <= LT_LANGUAGE_COUNT && LookupMap(LtLanguageMap, ARRAYSIZE(LtLanguageMap), Lang, FALSE, &Default))
    {
        if (!Derived)
            Derived = Default;
        Implied = (Derived == Default);
    }
    else if (!Derived && (!(Lang >= 1 && Lang <= LT_LANGUAGE_COUNT) || !(Derived = FallbackScript(Lang))))
    {
        Derived = 0;
    }

    if (Derived)
    {
        if (!Script)
        {
            m_State |= StValid;
            Script = Derived;
            Packed |= (ULONGLONG)Derived << 16;
        }
        if (Implied && Derived != Script)
            Implied = FALSE;
    }

    m_Packed = Packed;
    m_Present = (Lang ? LT_LANGUAGE : 0) | (Script ? LT_SCRIPT : 0) | (Region ? LT_REGION : 0) | (Variant ? LT_VARIANT : 0);
    if ((m_State & StValid) && !Lang)
        m_State &= ~(StValid | StWellFormed);
    m_Language = Lang;
    m_Script = Script;
    m_Region = Region;
    m_Variant = Variant;
    m_ScriptImplied = Implied;
}

/* Finds the language tag a transient LCID was handed out for */
static
BOOLEAN
FindTransientTag(
    _In_ LCID Lcid,
    _Out_writes_(Count) PWSTR Name,
    _In_ DWORD Count)
{
    HKEY Profile, Language;
    WCHAR ValueName[88];
    BOOLEAN Found = FALSE;
    DWORD Index, Value, NameLength, Data, DataSize, Type;
    LONG Status;
    UINT Parsed;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, UserProfileKey, 0, KEY_READ, &Profile) != ERROR_SUCCESS)
        return FALSE;

    for (Index = 0; !Found; Index++)
    {
        NameLength = Count;
        if (RegEnumKeyExW(Profile, Index, Name, &NameLength, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
            break;
        if (RegOpenKeyExW(Profile, Name, 0, KEY_READ, &Language) != ERROR_SUCCESS)
            continue;
        for (Value = 0; !Found; Value++)
        {
            NameLength = ARRAYSIZE(ValueName);
            DataSize = sizeof(Data);
            Data = 0;
            Status = RegEnumValueW(Language, Value, ValueName, &NameLength, nullptr, &Type, (LPBYTE)&Data, &DataSize);
            if (Status == ERROR_MORE_DATA)
                continue;
            if (Status != ERROR_SUCCESS)
                break;
            if (CompareStringOrdinal(ValueName, NameLength, L"TransientLangId", 15, TRUE) == CSTR_EQUAL)
                Found = (Data == Lcid);
            else if (swscanf(ValueName, L"%04x", &Parsed) == 1)
                Found = (Parsed == Lcid);
        }
        RegCloseKey(Language);
    }
    RegCloseKey(Profile);
    return Found;
}

LangTag::LangTag(
    _In_ LCID Lcid)
{
    WCHAR Name[LT_MAX_TAG + 1];
    LANGID LangId = LANGIDFROMLCID(Lcid);
    BOOLEAN Named = FALSE;
    PCWSTR Placeholder = nullptr;
    INT Length;

    Reset();
    Name[0] = UNICODE_NULL;

    /* Only the first four transient ids map back through the user profile */
    if (((LangId - 0x2000) & 0xF3FF) == 0)
    {
        Named = FindTransientTag(LangId, Name, ARRAYSIZE(Name));
        if (!Named)
        {
            switch (LangId)
            {
                case 0x2000: Placeholder = L"qaa-Latn"; break;
                case 0x2400: Placeholder = L"qab-Latn"; break;
                case 0x2800: Placeholder = L"qac-Latn"; break;
                case 0x2C00: Placeholder = L"qad-Latn"; break;
            }
            if (Placeholder)
            {
                wcscpy_s(Name, ARRAYSIZE(Name), Placeholder);
                Named = TRUE;
            }
        }
    }
    else if (LangId)
    {
        Length = LCIDToLocaleName(LangId, Name, ARRAYSIZE(Name), LOCALE_ALLOW_NEUTRAL_NAMES);
        if (Length > 0)
        {
            PWSTR Sort = wcschr(Name, L'_');
            if (Sort)
                *Sort = UNICODE_NULL;
            Named = TRUE;
        }
    }

    if (!Named)
    {
        m_State = StParsed | StChecked;
        return;
    }

    Load(Name);
    if (!LT_SCRIPT_OF(m_Packed))
        m_Packed |= (ULONGLONG)LT_SCRIPT_LATN << 16;
}

void
LangTag::Reset()
{
    m_Strict = TRUE;
    m_State = 0;
    m_ScriptImplied = FALSE;
    m_Text.clear();
    m_HasText = FALSE;
    m_Present = 0;
    ZeroMemory(m_Fields, sizeof(m_Fields));
    m_Whole.Start = 0;
    m_Whole.Length = 0;
    m_Language = 0;
    m_Script = 0;
    m_Region = 0;
    m_Variant = 0;
    m_Extlang = 0;
    m_Packed = 0;
}

void
LangTag::Mark(
    _In_ ULONG Field,
    _In_ const Span &Part)
{
    if (m_Present & (1 << Field))
    {
        m_Fields[Field].Length += Part.Length + 1;
    }
    else
    {
        m_Present |= (1 << Field);
        m_Fields[Field] = Part;
    }
}

BOOLEAN
LangTag::Parse(
    _In_ PCWSTR Tag)
{
    enum { DoBad, DoLanguage, DoThree, DoFour, DoNumericVariant, DoRegion, DoNumericRegion, DoVariant, DoSingleton, DoExtension, DoPrivate, DoHalt };
    size_t Length = 86, Index;
    Span Part = { 0, 0 };
    ULONG Letters = 0, Digits = 0, State = 0;
    BOOLEAN Accept = TRUE, Halt = FALSE, Extlang = FALSE, OpenSingleton = FALSE;

    if (m_State & StParsed)
        return IsWellFormed();

    if (Tag)
    {
        Length = wcsnlen(Tag, 85);
        if (Length == 85)
            Length = 86;
    }

    m_State = (m_State & (StLegacy | StIrregular | StChecked)) | StParsed;
    m_Present = LT_ALL;
    m_Whole.Start = 0;
    m_Whole.Length = 0;
    if (Length < 2 || Length > LT_MAX_TAG)
    {
        Accept = FALSE;
        Halt = TRUE;
    }
    else
    {
        m_Whole.Length = (UCHAR)Length;
    }

    for (Index = 0; Accept && !Halt && Index <= Length; Index++)
    {
        WCHAR Char = Tag[Index];
        INT Action;

        if (IsLetter(Char) || IsDigit(Char))
        {
            if (!Part.Length)
                Part.Start = (UCHAR)Index;
            Part.Length++;
            if (IsDigit(Char))
                Digits++;
            else
                Letters++;
            continue;
        }

        if ((Char != L'-' && Char != UNICODE_NULL) || Part.Length < 1 || Part.Length > 8)
        {
            Accept = FALSE;
            Halt = TRUE;
            continue;
        }

        switch (State)
        {
            case 0:
                Action = (Part.Length == 1) ? DoSingleton :
                         (Part.Length <= 3) ? DoLanguage :
                         (Part.Length == 4) ? DoFour : DoBad;
                break;
            case 1:
            case 2:
                Action = (Part.Length == 1) ? DoSingleton :
                         (Part.Length == 2) ? DoRegion :
                         (Part.Length == 3) ? ((State == 1) ? DoThree : DoNumericRegion) :
                         (Part.Length == 4) ? DoFour : DoVariant;
                break;
            case 3:
                Action = (Part.Length == 1) ? DoSingleton :
                         (Part.Length == 2) ? DoRegion :
                         (Part.Length == 3) ? DoNumericRegion :
                         (Part.Length == 4) ? DoNumericVariant : DoVariant;
                break;
            case 4:
                Action = (Part.Length == 1) ? DoSingleton :
                         (Part.Length <= 3) ? DoHalt :
                         (Part.Length == 4) ? DoNumericVariant : DoVariant;
                break;
            case 5:
                Action = (Part.Length == 1) ? DoSingleton : DoExtension;
                break;
            default:
                Action = DoPrivate;
                break;
        }

        /* Records a field and moves on while the tag is still acceptable */
        auto Advance = [&](BOOLEAN Ok, ULONG Field, ULONG Next)
        {
            if (!Accept)
                return;
            Mark(Field, Part);
            State = Next;
            Accept = Ok;
        };

        if (Action == DoFour && Digits)
            Action = DoNumericVariant;

        switch (Action)
        {
            case DoLanguage:
                Mark(0, Part);
                State = 1;
                Accept = (Digits == 0);
                break;

            case DoRegion:
                if (Digits)
                {
                    Accept = FALSE;
                    Halt = TRUE;
                    break;
                }
                Mark(3, Part);
                State = 4;
                break;

            case DoThree:
                if (Digits)
                {
                    if (Letters)
                    {
                        Accept = FALSE;
                        Halt = TRUE;
                        break;
                    }
                    Mark(3, Part);
                    State = 4;
                    break;
                }
                if (Extlang)
                {
                    Accept = FALSE;
                    Halt = TRUE;
                    break;
                }
                Advance(TRUE, 1, 1);
                Extlang = TRUE;
                break;

            case DoFour:
                Mark(2, Part);
                State = 3;
                break;

            case DoNumericVariant:
                Advance(IsDigit(Tag[Part.Start]), 4, 4);
                break;

            case DoNumericRegion:
                if (Letters)
                {
                    Accept = FALSE;
                    Halt = TRUE;
                    break;
                }
                Advance(TRUE, 3, 4);
                break;

            case DoVariant:
                Mark(4, Part);
                State = 4;
                break;

            case DoSingleton:
                if (OpenSingleton)
                {
                    Accept = FALSE;
                    Halt = TRUE;
                    break;
                }
                if ((Tag[Part.Start] | 0x20) == L'x')
                {
                    Advance(TRUE, 6, 6);
                }
                else if (Part.Start == 0)
                {
                    Halt = TRUE;
                    if (!(m_State & StIrregular))
                        Accept = FALSE;
                }
                else
                {
                    OpenSingleton = TRUE;
                    Advance(TRUE, 5, 5);
                }
                break;

            case DoExtension:
                OpenSingleton = FALSE;
                Advance(TRUE, 5, 5);
                break;

            case DoPrivate:
                m_State |= StPrivate;
                Advance(TRUE, 6, 6);
                break;

            case DoHalt:
                Halt = TRUE;
                if (!(m_State & StIrregular))
                    Accept = FALSE;
                break;

            default:
                Accept = FALSE;
                Halt = TRUE;
                break;
        }

        Part.Length = 0;
        Letters = 0;
        Digits = 0;
    }

    if (Accept)
    {
        if (State == 5 && m_Fields[5].Length <= 3)
            Accept = FALSE;
        else if (State == 6 && m_Fields[6].Length <= 2)
            Accept = FALSE;
    }

    if (Accept)
        m_State |= StWellFormed;
    else
        m_State &= ~StWellFormed;
    return IsWellFormed();
}

BOOLEAN
LangTag::Validate(
    _In_ PCWSTR Tag)
{
    USHORT Lang = 0, Script = 0, Region = 0, Variant = 0, Extlang = 0;
    BOOLEAN Implied = FALSE;
    ULONGLONG Code;
    PCWSTR Text = Tag;

    m_Packed = 0;

    if (!(m_State & StParsed))
    {
        m_State &= ~(StIrregular | StLegacy);
        if (Tag)
        {
            for (const LT_LEGACY_TAG &Legacy : LtLegacyTags)
            {
                if (!SameText(Tag, Legacy.Tag))
                    continue;
                m_State |= StLegacy;
                if (Legacy.Preferred[0])
                    Text = Legacy.Preferred;
                else
                    m_State |= StIrregular;
                break;
            }
        }
    }

    if (!Parse(Text) || (m_State & StChecked))
        goto Done;

    if (!PackLetters(Text, &Code))
    {
        m_State &= ~StValid;
        goto Done;
    }
    m_State |= StValid;

    if (m_Present & LT_LANGUAGE)
    {
        Lang = FindLanguage(Code, TRUE);
        if (!Lang)
        {
            if (m_Whole.Length >= 3 && CompareStringOrdinal(Text, 3, L"qut", 3, TRUE) == CSTR_EQUAL)
                Lang = LANG_ID_QUT;
        }
        else if (Lang == LANG_ID_QPS)
        {
            if (SameText(Text, L"qps-ploc") || SameText(Text, L"qps-latn-x-sh"))
            {
                Lang = LANG_ID_EN;
                Script = LT_SCRIPT_LATN;
                Region = REGION_ID_US;
                Implied = TRUE;
                m_State |= StPseudo;
            }
            else if (SameText(Text, L"qps-plocm") || SameText(Text, L"qps-ploca"))
            {
                BOOLEAN Mirrored = SameText(Text, L"qps-plocm");

                Lang = Mirrored ? 8 : 77;
                Script = Mirrored ? LT_SCRIPT_ARAB : 68;
                if (Mirrored)
                    Region = 221;
                Implied = TRUE;
                m_State |= StPseudo;
                m_Present = LT_ALL | LT_SCRIPT | LT_LANGUAGE;
                m_Fields[2].Start = 4;
                m_Fields[2].Length = 5;
            }
        }
        if (!Lang)
            m_State &= ~StValid;
    }
    else
    {
        if (!(m_State & StIrregular) && !((m_State & StPrivate) && m_Fields[6].Start == 0))
            m_State &= ~StWellFormed;
        m_State &= ~StValid;
    }

    if (!(m_State & StPseudo))
    {
        if (m_Present & LT_EXTLANG)
        {
            ULONGLONG ExtCode;

            if (PackLetters(Text + m_Fields[1].Start, &ExtCode))
            {
                const USHORT *Entry = FindCode(LtLanguageCodes, LT_LANGUAGE_COUNT, ExtCode);
                USHORT Prefix, Alias;

                if (Entry)
                {
                    USHORT Id = (USHORT)(Entry - LtLanguageCodes + 1);

                    if (LookupMap(LtExtlangMap, ARRAYSIZE(LtExtlangMap), Id, TRUE, &Prefix) && Prefix == Lang)
                    {
                        if ((*Entry & 1) && LookupMap(LtLanguageMap, ARRAYSIZE(LtLanguageMap), Id, TRUE, &Alias))
                            Id = Alias;
                        Lang = Id;
                        m_Fields[0] = m_Fields[1];
                        m_Present &= ~LT_EXTLANG;
                    }
                }
                if (m_Present & LT_EXTLANG)
                    Extlang = (USHORT)ExtCode;
            }
        }

        if (m_Present & LT_SCRIPT)
        {
            if (PackLetters(Text + m_Fields[2].Start, &Code))
                Script = FindScript(Code);
            if (!Script)
            {
                if (SameText(Text, L"ar-ploc-SA"))
                {
                    Script = LT_SCRIPT_ARAB;
                    Region = 221;
                }
                else if (SameText(Text, L"ja-ploc-JP"))
                {
                    Script = 68;
                }
                else if (SameText(Text, L"en-locr-US"))
                {
                    Script = LT_SCRIPT_LATN;
                    Region = REGION_ID_US;
                }
                if (Script)
                {
                    m_State |= StPseudo | StValid;
                    Implied = TRUE;
                }
            }
            if (!Script)
                m_State &= ~StValid;
        }
    }

    if (m_State & StPseudo)
    {
        m_State |= StChecked;
        goto Done;
    }

    if (m_Present & LT_REGION)
    {
        if (PackRegion(Text + m_Fields[3].Start, &Code))
            Region = FindRegion(Code);
        if (!Region)
            m_State &= ~StValid;
    }

    if (m_Present & LT_VARIANT)
    {
        if (Lang == LANG_ID_CA && SameText(Text + m_Fields[4].Start, L"valencia"))
            Variant = VARIANT_VALENCIA;
        else if (Lang == LANG_ID_BE && SameText(Text + m_Fields[4].Start, L"tarask"))
            Variant = VARIANT_TARASK;
    }

    if (m_State & StValid)
    {
        USHORT Chosen = Script, Default;
        BOOLEAN Matches = FALSE;

        if (Region)
        {
            const ULONGLONG *Hit = MatchPacked(LtRegionScriptTags, ARRAYSIZE(LtRegionScriptTags), LT_PACK(Lang, Script, Region, Variant));

            if (Hit)
            {
                if (!Script)
                    Chosen = LT_SCRIPT_OF(*Hit);
                if (!MatchPacked(LtParentTags, ARRAYSIZE(LtParentTags), LT_PACK(Lang, Chosen, 0, 0)) && m_Strict)
                    Region = 0;
            }
        }

        if (Lang >= 1 && Lang <= LT_LANGUAGE_COUNT && LookupMap(LtLanguageMap, ARRAYSIZE(LtLanguageMap), Lang, FALSE, &Default))
        {
            if (!Chosen)
                Chosen = Default;
            Matches = (Chosen == Default);
        }
        else if (!Chosen && Lang >= 1 && Lang <= LT_LANGUAGE_COUNT)
        {
            Chosen = FallbackScript(Lang);
        }

        if (Chosen)
        {
            Script = Chosen;
            Implied = Matches;
        }

        if (!Script)
            m_State &= ~StValid;
        if (Script && !(m_Present & LT_SCRIPT))
        {
            m_Present |= LT_SCRIPT;
            m_Fields[2].Length = 0;
        }
    }

    if (m_State & StIrregular)
    {
        m_State |= StWellFormed;
        if (Script)
            m_State |= StValid;
        else
            m_State &= ~StValid;
    }
    m_State |= StChecked;

Done:
    m_Language = Lang;
    m_Extlang = Extlang;
    m_Script = Script;
    m_Region = Region;
    m_Variant = Variant;
    m_ScriptImplied = Implied;
    m_Packed = LT_PACK(Lang, Script, Region, Variant);
    return IsValid();
}

BOOLEAN
LangTag::Load(
    _In_ PCWSTR Tag)
{
    BOOLEAN Valid = Validate(Tag);
    BOOLEAN KeepText = FALSE;
    size_t Length;

    if (!(m_State & (StWellFormed | StPrivate)))
        return Valid;

    if ((m_State & (StIrregular | StPseudo | StPrivate)) || (m_Present & (LT_VARIANT | LT_EXTENSION | LT_PRIVATE)))
    {
        KeepText = TRUE;
    }
    else if (!(m_State & StValid))
    {
        KeepText = !m_Language ||
                   (m_Language == LANG_ID_QUT && SameText(Tag, L"qut")) ||
                   (!m_Extlang && (m_Present & LT_EXTLANG)) ||
                   (!m_Script && (m_Present & LT_SCRIPT)) ||
                   (!m_Region && (m_Present & LT_REGION));
    }

    if (!KeepText || !Tag)
        return Valid;

    Length = wcsnlen(Tag, 85);
    if (Length == 85)
        return Valid;

    m_Text.assign(Tag, Length);
    m_HasText = TRUE;

    auto Recase = [&](ULONG Field, BOOLEAN Upper)
    {
        size_t End = std::min<size_t>(m_Fields[Field].Start + m_Fields[Field].Length, m_Text.size());

        for (size_t Pos = m_Fields[Field].Start; Pos < End; Pos++)
        {
            WCHAR &Char = m_Text[Pos];

            if (Upper && Char >= L'a' && Char <= L'z')
                Char -= 0x20;
            else if (!Upper && Char >= L'A' && Char <= L'Z')
                Char += 0x20;
        }
    };

    if (m_Present & LT_LANGUAGE)
        Recase(0, FALSE);
    if ((m_Present & LT_SCRIPT) && m_Fields[2].Length == 4 && !IsPseudo())
    {
        Recase(2, FALSE);
        if (m_Fields[2].Start < m_Text.size() && m_Text[m_Fields[2].Start] >= L'a' && m_Text[m_Fields[2].Start] <= L'z')
            m_Text[m_Fields[2].Start] -= 0x20;
    }
    if (m_Present & LT_REGION)
        Recase(3, TRUE);
    if (m_Present & LT_VARIANT)
        Recase(4, FALSE);
    if (m_Present & LT_EXTENSION)
        Recase(5, FALSE);
    if (m_Present & LT_PRIVATE)
        Recase(6, FALSE);
    return Valid;
}

HRESULT
LangTag::Format(
    _In_ ULONG Fields,
    _Out_ std::wstring &Out) const
{
    WCHAR Buffer[LT_MAX_TAG + 1];
    size_t Pos = 0, Room = LT_MAX_TAG;
    BOOLEAN First = TRUE;
    HRESULT hr;
    ULONG Field;

    Out.clear();

    if (Fields & LT_MUI)
    {
        if (!IsPseudo())
        {
            ULONGLONG Target = 0;
            const ULONGLONG *Hit = MatchPacked(LtMuiVariantTags, ARRAYSIZE(LtMuiVariantTags), m_Packed);

            if (Hit && *Hit == m_Packed)
            {
                Target = *Hit;
            }
            else
            {
                ULONGLONG Key = m_Packed & (LT_LANG_MASK | LT_SCRIPT_MASK);

                Hit = nullptr;
                if (LT_SCRIPT_OF(Key))
                    Hit = MatchPacked(LtMuiScriptTags, ARRAYSIZE(LtMuiScriptTags), Key);
                if (!Hit)
                    Hit = MatchPacked(LtMuiTags, ARRAYSIZE(LtMuiTags), Key & LT_LANG_MASK);
                if (Hit)
                    Target = *Hit;
            }

            if (Target)
            {
                LangTag Mui(Target);
                BOOLEAN NoScript = MatchPacked(LtMuiNoScriptTags, ARRAYSIZE(LtMuiNoScriptTags), Target & LT_LANG_MASK) != nullptr;

                return Mui.Format(NoScript ? (LT_LANGUAGE | LT_REGION) : 0x7F, Out);
            }
        }
        Fields = (Fields ^ LT_MUI) | 0x7F;
    }

    if (Fields & LT_ALL)
        Fields = (Fields ^ LT_ALL) | 0x7F;
    else if (Fields == LT_SCRIPT)
        Fields = LT_SCRIPT | LT_FORCE_SCRIPT;

    const BOOLEAN Force = (Fields & (LT_SCRIPT | LT_FORCE_SCRIPT)) == (LT_SCRIPT | LT_FORCE_SCRIPT);
    const BOOLEAN ScriptOnly = (Fields == (LT_SCRIPT | LT_FORCE_SCRIPT));

    hr = IsWellFormed() ? S_OK : HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    Buffer[0] = UNICODE_NULL;

    auto Put = [&](WCHAR Char)
    {
        Buffer[Pos++] = Char;
        Room--;
    };

    auto Separate = [&]()
    {
        if (First)
            First = FALSE;
        else
            Put(L'-');
    };

    /* Copies one subtag out of the kept text, returns FALSE to stop formatting */
    auto CopyField = [&](ULONG Index) -> BOOLEAN
    {
        Span Part;
        size_t Copied;

        if (!m_HasText)
            return TRUE;
        if (First && (m_State & StIrregular) && (Fields & 0x1F) == 0x1F)
        {
            Part = m_Whole;
            Field = 8;
        }
        else
        {
            if (!(m_Present & (1 << Index)))
                return TRUE;
            Part = m_Fields[Index];
            if (!First)
            {
                if (!Part.Start)
                {
                    hr = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
                    return FALSE;
                }
                Part.Start--;
                Part.Length++;
            }
        }
        if (Part.Length >= Room)
            return TRUE;
        for (Copied = 0; Copied < Part.Length && Part.Start + Copied < m_Text.size(); Copied++)
            Put(m_Text[Part.Start + Copied]);
        First = FALSE;
        return TRUE;
    };

    auto PutLanguageCode = [&](USHORT Code)
    {
        INT Count = (Code > 0x3FF) ? 3 : 2;

        while (Room && Count)
        {
            Count--;
            Put((WCHAR)(((Code >> (5 * Count)) & 0x1F) + L'a' - 1));
        }
    };

    for (Field = 0; SUCCEEDED(hr) && Field < 8; Field++)
    {
        if (!(Fields & (1 << Field)))
            continue;

        switch (Field)
        {
            case 0:
            case 1:
            {
                USHORT Lang = LT_LANG_OF(m_Packed);
                USHORT Code;

                if (m_HasText)
                {
                    CopyField(Field);
                    break;
                }
                if (Field == 1 && !(m_Present & LT_EXTLANG))
                    break;
                if (Lang < 1 || Lang > LT_LANGUAGE_COUNT)
                    break;
                Code = First ? (USHORT)(LtLanguageCodes[Lang - 1] >> 1) : m_Extlang;
                if (Code)
                {
                    if (!First)
                        Put(L'-');
                    PutLanguageCode(Code);
                }
                First = FALSE;
                break;
            }

            case 2:
            {
                BOOLEAN TextScript = m_HasText && m_Fields[2].Length && (!IsPseudo() || !ScriptOnly);
                BOOLEAN Missing = !(m_Present & LT_SCRIPT) && !Force;
                USHORT Script = LT_SCRIPT_OF(m_Packed);
                ULONG Code;

                if ((TextScript || Missing) && ((m_Present & LT_SCRIPT) || !ScriptOnly))
                {
                    CopyField(Field);
                    break;
                }
                if (Script > LT_SCRIPT_COUNT || (m_ScriptImplied && !Force))
                    break;
                if (Room < (size_t)(First ? 4 : 5))
                {
                    hr = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
                    break;
                }
                Code = LtScriptCodes[(Script ? Script : LT_SCRIPT_ZZZZ) - 1];
                if (!Code)
                    break;
                Separate();
                for (INT Shift = 15, Count = 0; Room && Shift >= 0; Shift -= 5, Count++)
                    Put((WCHAR)((Count ? L'a' : L'A') + ((Code >> Shift) & 0x1F) - 1));
                break;
            }

            case 3:
            {
                USHORT Region = LT_REGION_OF(m_Packed);
                USHORT Code;

                if (m_HasText)
                {
                    CopyField(Field);
                    break;
                }
                if (Region < 1 || Region > LT_REGION_COUNT)
                    break;
                Code = (USHORT)(LtRegionCodes[Region - 1] >> 1);
                if (!Code)
                    break;
                Separate();
                if (Code & 0x1000)
                {
                    for (INT Count = 2; Room && Count >= 0; Count--)
                        Put((WCHAR)(L'0' + ((Code >> (4 * Count)) & 0xF) - 1));
                }
                else
                {
                    for (INT Count = 1; Room && Count >= 0; Count--)
                        Put((WCHAR)(L'A' + ((Code >> (5 * Count)) & 0x1F) - 1));
                }
                break;
            }

            case 4:
            {
                PCWSTR Name;

                if (m_HasText)
                {
                    CopyField(Field);
                    break;
                }
                if (m_Variant == VARIANT_VALENCIA)
                    Name = L"valencia";
                else if (m_Variant == VARIANT_TARASK)
                    Name = L"tarask";
                else
                    break;
                Separate();
                for (; *Name && Room; Name++)
                    Put(*Name);
                if (*Name)
                    hr = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
                break;
            }

            default:
                CopyField(Field);
                break;
        }
    }

    Buffer[Pos] = UNICODE_NULL;
    Out.assign(Buffer, Pos);
    return hr;
}

HRESULT
LangTag::RegionAffinity(
    _In_ const LangTag &Other,
    _Inout_ PINT Score) const
{
    USHORT Mine = LT_REGION_OF(m_Packed);
    USHORT Theirs = LT_REGION_OF(Other.m_Packed);
    INT Result = *Score;
    HRESULT hr = S_OK;
    std::wstring Left, Right;

    if (Result < 75)
        return S_OK;

    if (Mine == Theirs)
        Result = 90;
    else if (!Mine || !Theirs || Mine == REGION_ID_UNKNOWN || Theirs == REGION_ID_UNKNOWN)
        Result = 80;

    if (Mine > REGION_ID_LAST_ALPHA || Theirs > REGION_ID_LAST_ALPHA)
    {
        hr = Format(LT_REGION, Left);
        if (SUCCEEDED(hr))
            hr = Other.Format(LT_REGION, Right);
        if (FAILED(hr))
        {
            *Score = Result;
            return hr;
        }

        ULONG MyId = RegionIdFromText(Left.c_str());
        ULONG TheirId = RegionIdFromText(Right.c_str());

        if (MyId && TheirId)
        {
            if (MyId == TheirId)
            {
                *Score = 88;
                return S_OK;
            }

            const LT_REGION_INFO &MyInfo = LtRegionInfo[RegionInfoIndex(MyId)];
            const LT_REGION_INFO &TheirInfo = LtRegionInfo[RegionInfoIndex(TheirId)];

            /* Each step up the containment tree costs a quarter */
            auto Climb = [](USHORT Target, USHORT Start) -> double
            {
                double Weight = 0.75;
                USHORT Current = Start;

                while (Current != Target)
                {
                    Weight -= 0.25;
                    if (Weight == 0.0)
                        break;
                    Current = ContainerOf(Current);
                }
                return Weight;
            };

            double Weight = Climb(TheirInfo.Numeric, MyInfo.Container);
            if (Weight == 0.0)
                Weight = Climb(MyInfo.Numeric, TheirInfo.Container);

            if (Weight > 0.2)
            {
                *Score = (Weight <= 0.4) ? 84 : (Weight <= 0.7) ? 86 : 88;
                return S_OK;
            }
        }
    }

    if (Result < 80 && LT_LANG_OF(m_Packed) == LANG_ID_EN)
    {
        auto NearUs = [](USHORT Region) { return Region == 191 || Region == 144; };

        if (Mine == REGION_ID_US)
            Result = NearUs(Theirs) ? 77 : 76;
        else if (Theirs == REGION_ID_US)
            Result = NearUs(Mine) ? 77 : 76;
        else if (Mine == REGION_ID_GB)
            Result = NearUs(Theirs) ? 76 : 77;
        else if (Theirs == REGION_ID_GB)
            Result = NearUs(Mine) ? 76 : 77;

        if (Result >= 76)
        {
            *Score = Result;
            return S_OK;
        }
    }

    if (Result < 76)
    {
        if (SUCCEEDED(Format(0x7F, Left)) && SUCCEEDED(Other.Format(LT_MUI, Right)) && SameText(Left.c_str(), Right.c_str()))
            Result = 76;
        hr = Format(LT_MUI, Left);
        if (SUCCEEDED(hr))
        {
            hr = Other.Format(0x7F, Right);
            if (SUCCEEDED(hr) && SameText(Left.c_str(), Right.c_str()))
                Result = 76;
        }
    }

    *Score = Result;
    return hr;
}

HRESULT
LangTag::Compare(
    _In_ const LangTag &Other,
    _Out_ double *Score) const
{
    const HRESULT NoMatch = HRESULT_FROM_WIN32(ERROR_NO_MATCH);
    HRESULT hr = NoMatch;
    INT Points = 0;
    ULONGLONG Mine = m_Packed, Theirs = Other.m_Packed;

    if (!Score)
        return E_POINTER;
    *Score = 0.0;
    if (!IsValid() || !Other.IsValid())
        return NoMatch;

    if ((Mine & LT_LANG_MASK) == (Theirs & LT_LANG_MASK))
        Points = 50;
    if ((Mine & LT_SCRIPT_MASK) == (Theirs & LT_SCRIPT_MASK))
        Points = Points ? 75 : 40;

    if ((Mine & LT_REGION_MASK) != (Theirs & LT_REGION_MASK))
    {
        if (Points == 75)
            RegionAffinity(Other, &Points);
    }
    else if (Points == 75)
    {
        Points = 90;
        if ((Mine & LT_VARIANT_MASK) == (Theirs & LT_VARIANT_MASK))
        {
            if (m_Present & LT_VARIANT)
                Points = 97;
            if (m_HasText && Other.m_HasText)
            {
                if (SameText(m_Text.c_str(), Other.m_Text.c_str()))
                    Points = 100;
            }
            else if (!m_HasText && !Other.m_HasText)
            {
                Points = 100;
            }
        }
    }
    else if (!Points)
    {
        Points = 10;
    }

    BOOLEAN Scored = FALSE;

    if (IsPseudo() == Other.IsPseudo())
    {
        INT Order = CSTR_EQUAL;

        if (IsPseudo())
            Order = CompareStringOrdinal(m_Text.c_str(), -1, Other.m_Text.c_str(), -1, TRUE);
        if (Order == 0)
        {
            Points = 10;
            Scored = TRUE;
        }
        else if (Order == CSTR_EQUAL)
        {
            Scored = (Points != 0);
        }
        else if (Points >= 75)
        {
            Points = 40;
            Scored = TRUE;
        }
        else if (Points)
        {
            Points = 10;
            Scored = TRUE;
        }
    }
    else if (Points >= 75)
    {
        Points = 40;
        Scored = TRUE;
    }
    else if (Points)
    {
        Points = 10;
        Scored = TRUE;
    }

    if (Scored)
    {
        hr = S_OK;
        *Score = Points / 100.0;
        if (*Score > 0.65)
            return S_OK;
    }

    if ((Mine & LT_LANG_MASK) == ((ULONGLONG)LANG_ID_SPECIAL_COMPARE << 24) ||
        (Theirs & LT_LANG_MASK) == ((ULONGLONG)LANG_ID_SPECIAL_COMPARE << 24))
    {
        USHORT MyScript = LT_SCRIPT_OF(Mine);
        USHORT TheirScript = LT_SCRIPT_OF(Theirs);

        if (*Score == 0.4)
        {
            *Score = 0.65;
            hr = S_OK;
        }
        else if (!(((MyScript && MyScript != LT_SCRIPT_ZZZZ) || *Score >= 0.6) &&
                   ((TheirScript && TheirScript != LT_SCRIPT_ZZZZ) || *Score >= 0.6)))
        {
            *Score = 0.6;
            hr = S_OK;
        }
    }
    return hr;
}

HRESULT
LangTag::GetAbbreviation(
    _Out_ std::wstring &Out) const
{
    const ULONGLONG Keys[] =
    {
        m_Packed,
        m_Packed & (LT_LANG_MASK | LT_SCRIPT_MASK),
        m_Packed & LT_LANG_MASK
    };

    Out.clear();
    if (!IsWellFormed())
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);

    for (ULONGLONG Key : Keys)
    {
        USHORT Lang = LT_LANG_OF(Key);
        USHORT Script = LT_SCRIPT_OF(Key);
        USHORT Variant = LT_VARIANT_OF(Key);
        const LT_ABBREVIATION *End = LtAbbreviations + ARRAYSIZE(LtAbbreviations);
        const LT_ABBREVIATION *Entry = std::lower_bound(LtAbbreviations, End, Lang, [](const LT_ABBREVIATION &Item, USHORT Wanted)
        {
            return LT_LANG_OF(Item.Packed) < Wanted;
        });

        for (; Entry != End && LT_LANG_OF(Entry->Packed) == Lang; Entry++)
        {
            /* A key without script takes the first entry of its language */
            if (Script && LT_SCRIPT_OF(Entry->Packed) != Script)
                continue;
            if (LT_VARIANT_OF(Entry->Packed) == Variant)
            {
                Out = Entry->Text;
                return S_OK;
            }
            if (!Script)
                break;
        }
    }
    return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
}

LT_DIRECTION
LangTag::GetDirection(
    _Out_opt_ PBOOLEAN Known) const
{
    ULONG Script = LT_SCRIPT_OF(m_Packed);

    if (Known)
        *Known = IsValid();
    if (!IsValid())
        return LtDirectionLtr;
    for (ULONG Id : LtRtlScripts)
    {
        if (Id == Script)
            return LtDirectionRtl;
    }
    for (ULONG Id : LtTopDownLtrScripts)
    {
        if (Id == Script)
            return LtDirectionTtbLtr;
    }
    for (ULONG Id : LtTopDownRtlScripts)
    {
        if (Id == Script)
            return LtDirectionTtbRtl;
    }
    return LtDirectionLtr;
}

HRESULT
LangTag::ExtensionSingletons(
    _Out_ std::wstring &Out) const
{
    std::wstring Tail;
    BOOLEAN HasPrivate = FALSE;
    HRESULT hr;
    size_t Pos = 0;

    Out.clear();
    hr = Format(LT_EXTENSION | LT_PRIVATE, Tail);
    if (FAILED(hr))
        return hr;

    while (Pos < Tail.size())
    {
        size_t Dash = Tail.find(L'-', Pos);
        size_t End = (Dash == std::wstring::npos) ? Tail.size() : Dash;

        if (End - Pos == 1)
        {
            if (Tail[Pos] == L'x')
            {
                HasPrivate = TRUE;
                break;
            }
            Out.push_back(Tail[Pos]);
        }
        Pos = End + 1;
    }

    std::sort(Out.begin(), Out.end());
    if (std::adjacent_find(Out.begin(), Out.end()) != Out.end())
    {
        Out.clear();
        return E_INVALIDARG;
    }
    if (HasPrivate)
        Out.push_back(L'x');
    return S_OK;
}

HRESULT
LangTag::ExtensionText(
    _In_ WCHAR Singleton,
    _Out_ std::wstring &Out) const
{
    std::wstring Singletons, Tail;
    WCHAR Wanted = towlower(Singleton);
    size_t Pos = 0, Begin = std::wstring::npos, Finish;
    HRESULT hr;

    Out.clear();
    hr = ExtensionSingletons(Singletons);
    if (FAILED(hr))
        return hr;
    if (Singletons.find(Wanted) == std::wstring::npos)
        return S_OK;

    hr = Format(LT_EXTENSION | LT_PRIVATE, Tail);
    if (FAILED(hr))
        return hr;

    Finish = Tail.size();
    while (Pos < Finish)
    {
        size_t Dash = Tail.find(L'-', Pos + 1);
        size_t End = (Dash == std::wstring::npos) ? Tail.size() : Dash;

        if (End - Pos == 1)
        {
            if (Tail[Pos] == Wanted)
            {
                Begin = (End == Tail.size()) ? End : End + 1;
            }
            else if (Begin != std::wstring::npos)
            {
                Finish = Pos - 1;
                break;
            }
            if (Tail[Pos] == L'x')
                break;
        }
        Pos = (End == Tail.size()) ? End : End + 1;
    }

    if (Begin != std::wstring::npos && Begin < Finish)
        Out = Tail.substr(Begin, Finish - Begin);
    return S_OK;
}

std::wstring
LangTag::Normalize() const
{
    std::wstring Base, Singletons, Part;

    if (FAILED(Format(LT_BASE_FIELDS, Base)))
        return std::wstring();
    if (!(m_Present & (LT_EXTENSION | LT_PRIVATE)))
        return Base;

    std::wstring Result = LangTag(Base.c_str()).Normalize();
    BOOLEAN NeedDash = !Base.empty();

    if (FAILED(ExtensionSingletons(Singletons)))
        return Result;
    for (WCHAR Singleton : Singletons)
    {
        if (NeedDash)
            Result.push_back(L'-');
        NeedDash = TRUE;
        Result.push_back(Singleton);
        Result.push_back(L'-');
        ExtensionText(Singleton, Part);
        Result += Part;
    }
    return Result;
}

std::wstring
LangTag::NeutralForm() const
{
    std::wstring Out;

    Format(LT_LANGUAGE | LT_EXTLANG | LT_SCRIPT, Out);
    return Out;
}

std::wstring
LangTag::NlsForm() const
{
    std::wstring Normal = Normalize();
    WCHAR Resolved[LOCALE_NAME_MAX_LENGTH + 1];
    DWORD Neutral = 0;
    double Score = 0.0;

    if (!GetLocaleInfoEx(Normal.c_str(), LOCALE_INEUTRAL | LOCALE_RETURN_NUMBER, (LPWSTR)&Neutral, sizeof(Neutral) / sizeof(WCHAR)))
        return Normal;
    if (!ResolveLocaleName(Normal.c_str(), Resolved, ARRAYSIZE(Resolved)) || !Resolved[0])
        return Normal;
    if (Neutral == 1)
        return Resolved;

    LangTag Candidate(Resolved);
    if (SUCCEEDED(Compare(Candidate, &Score)) && Score == 1.0)
        return Resolved;
    return Normal;
}

/* English and Spanish pick between two MUI fallbacks using the system fallback lists */
std::wstring
LangTag::MuiFallback() const
{
    std::wstring Iso, Normal;
    PCWSTR Primary, Secondary, Builtin;
    WCHAR List[512];
    DWORD Size = sizeof(List);
    HKEY Key;
    LONG Status = ERROR_FILE_NOT_FOUND;

    Format(LT_LANGUAGE, Iso);
    if (Iso == L"en")
    {
        Primary = L"en-US";
        Secondary = L"en-GB";
        Builtin = L"en-AS;en-DM;en-GD;en-GU;en-LR;en-MH;en-PH;en-PR;en-PW;en-UM;en-US;en-VI";
    }
    else if (Iso == L"es")
    {
        Primary = L"es-ES";
        Secondary = L"es-MX";
        Builtin = L"es;es-ES;es-GQ;es-PH";
    }
    else
    {
        return std::wstring();
    }

    Normal = Normalize();
    if (Normal == Primary || Normal == Secondary)
        return Normal;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                      L"SYSTEM\\CurrentControlSet\\Control\\MUI\\LanguageSettings\\FallbackConfiguration",
                      0,
                      KEY_READ,
                      &Key) == ERROR_SUCCESS)
    {
        Status = RegGetValueW(Key, nullptr, Primary, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, List, &Size);
        RegCloseKey(Key);
    }
    if (Status != ERROR_SUCCESS)
        wcscpy_s(List, ARRAYSIZE(List), Builtin);

    for (const std::wstring &Item : LtSplitList(List, L';'))
    {
        if (LangTag(Item.c_str()).Normalize() == Normal)
            return Primary;
    }
    return Secondary;
}

HRESULT
LangTag::MuiForm(
    _Out_ std::wstring &Out) const
{
    Out = MuiFallback();
    if (!Out.empty())
        return S_OK;
    return Format(LT_MUI, Out);
}

LCID
LangTag::NlsLcid() const
{
    std::wstring Normal;
    DWORD Lcid = 0;

    if ((m_Packed & LT_LANG_MASK) == ((ULONGLONG)LANG_ID_ZH << 24))
    {
        if (LT_SCRIPT_OF(m_Packed) == 0x38)
            return 1028;
        if (LT_SCRIPT_OF(m_Packed) == 0x37)
            return 2052;
    }

    Normal = Normalize();
    if (SameText(Normal.c_str(), L"ar-ploc-SA"))
        return 2559;
    if (SameText(Normal.c_str(), L"ja-ploc-JP"))
        return 1534;
    if (SameText(Normal.c_str(), L"en-locr-US"))
        return 1281;
    if (SameText(Normal.c_str(), L"qps-Latn-x-sh"))
        return 2305;

    GetLocaleInfoEx(Normal.c_str(), LOCALE_ILANGUAGE | LOCALE_RETURN_NUMBER, (LPWSTR)&Lcid, sizeof(Lcid) / sizeof(WCHAR));
    if ((Lcid & 0x3FF) == 0)
        Lcid = 0;
    return Lcid;
}

LCID
LangTag::Lcid() const
{
    LCID Result = NlsLcid();
    std::wstring Normal;
    HKEY Key;

    if (Result)
        return Result;

    Normal = std::wstring(UserProfileKey) + L"\\" + Normalize();
    if (RegOpenKeyExW(HKEY_CURRENT_USER, Normal.c_str(), 0, KEY_READ, &Key) == ERROR_SUCCESS)
    {
        Result = LtLcidFromTag(nullptr, Key);
        RegCloseKey(Key);
    }
    return Result;
}

BOOLEAN
LtIsTransientLcid(
    _In_ LCID Lcid)
{
    return ((Lcid - 0x2000) & ~0xC00) == 0 || ((Lcid - 0x3000) & ~0xC00) == 0 ||
           ((Lcid - 0x4000) & ~0xC00) == 0;
}

/* Reads TransientLangId from an open language key when the tag has no NLS LCID */
LCID
LtLcidFromTag(
    _In_ PCWSTR Tag,
    _In_opt_ HKEY LanguageKey)
{
    DWORD Value = 0, Size = sizeof(Value);
    LCID Result = 0;

    if (Tag)
        Result = LangTag(Tag).NlsLcid();
    if (!Result && LanguageKey &&
        RegGetValueW(LanguageKey, nullptr, L"TransientLangId", RRF_RT_REG_DWORD, nullptr, &Value, &Size) == ERROR_SUCCESS)
    {
        Result = Value;
    }
    return Result;
}
