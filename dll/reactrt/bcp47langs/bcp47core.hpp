/*
 * PROJECT:     ReactOS BCP47 Language Classes
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Language tag engine shared by the bcp47langs exports
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include "bcp47langs.hpp"
#include <cstdlib>
#include <cwchar>
#include <string>
#include <utility>
#include <vector>

/* Longest tag accepted by the parser */
#define LT_MAX_TAG 84

/* Subtag selection bits for LangTag::Format */
#define LT_LANGUAGE     0x001
#define LT_EXTLANG      0x002
#define LT_SCRIPT       0x004
#define LT_REGION       0x008
#define LT_VARIANT      0x010
#define LT_EXTENSION    0x020
#define LT_PRIVATE      0x040
#define LT_ALL          0x080
#define LT_FORCE_SCRIPT 0x100
#define LT_MUI          0x400

#define LT_BASE_FIELDS (LT_LANGUAGE | LT_EXTLANG | LT_SCRIPT | LT_REGION | LT_VARIANT)

/* Packed tag layout: language(14) script(8) region(9) variant(7) */
#define LT_PACK(Lang, Script, Region, Variant) \
    (((((((ULONGLONG)(Lang) << 8) | (Script)) << 9) | (Region)) << 7) | (Variant))
#define LT_LANG_OF(Packed)    ((USHORT)(((Packed) >> 24) & 0x3FFF))
#define LT_SCRIPT_OF(Packed)  ((USHORT)(((Packed) >> 16) & 0xFF))
#define LT_REGION_OF(Packed)  ((USHORT)(((Packed) >> 7) & 0x1FF))
#define LT_VARIANT_OF(Packed) ((USHORT)((Packed) & 0x7F))
#define LT_LANG_MASK    0x3FFF000000ULL
#define LT_SCRIPT_MASK  0x0000FF0000ULL
#define LT_REGION_MASK  0x000000FF80ULL
#define LT_VARIANT_MASK 0x000000007FULL

#define LT_LANGUAGE_COUNT 8645
#define LT_SCRIPT_COUNT   237
#define LT_REGION_COUNT   341
#define LT_VARIANT_LIMIT  85

/* Script ids used by the engine */
#define LT_SCRIPT_ARAB 5
#define LT_SCRIPT_LATN 85
#define LT_SCRIPT_ZZZZ 236

typedef struct _LT_REGION_INFO
{
    ULONG Id;
    USHORT Numeric;
    USHORT Container;
} LT_REGION_INFO;

typedef struct _LT_LEGACY_TAG
{
    PCWSTR Tag;
    PCWSTR Preferred;
} LT_LEGACY_TAG;

typedef struct _LT_ABBREVIATION
{
    ULONGLONG Packed;
    PCWSTR Text;
} LT_ABBREVIATION;

typedef enum _LT_DIRECTION
{
    LtDirectionLtr = 0,
    LtDirectionRtl = 1,
    LtDirectionTtbLtr = 2,
    LtDirectionTtbRtl = 3
} LT_DIRECTION;

extern const USHORT LtLanguageCodes[LT_LANGUAGE_COUNT];
extern const USHORT LtRegionCodes[LT_REGION_COUNT];
extern const ULONG LtScriptCodes[LT_SCRIPT_COUNT];
extern const ULONG LtLanguageMap[209];
extern const ULONG LtExtlangMap[234];
extern const ULONG LtRegionAliases[6];
extern const ULONGLONG LtRegionScriptTags[228];
extern const ULONGLONG LtParentTags[106];
extern const ULONGLONG LtMuiTags[105];
extern const ULONGLONG LtMuiNoScriptTags[15];
extern const ULONGLONG LtMuiVariantTags[9];
extern const ULONGLONG LtMuiScriptTags[4];
extern const ULONG LtRtlScripts[29];
extern const ULONG LtTopDownLtrScripts[2];
extern const ULONG LtTopDownRtlScripts[2];
extern const LT_REGION_INFO LtRegionInfo[281];
extern const LT_LEGACY_TAG LtLegacyTags[26];
extern const LT_ABBREVIATION LtAbbreviations[473];

class LangTag
{
public:
    LangTag();
    explicit LangTag(
        _In_opt_ PCWSTR Tag,
        _In_ BOOLEAN Strict = TRUE);
    explicit LangTag(
        _In_ ULONGLONG Packed);
    explicit LangTag(
        _In_ LCID Lcid);

    BOOLEAN IsWellFormed() const { return (m_State & StWellFormed) != 0; }
    BOOLEAN IsValid() const { return (m_State & StValid) != 0; }
    BOOLEAN IsPseudo() const { return (m_State & StPseudo) != 0; }
    ULONGLONG Packed() const { return m_Packed; }
    ULONG Present() const { return m_Present; }

    HRESULT Format(
        _In_ ULONG Fields,
        _Out_ std::wstring &Out) const;
    HRESULT Compare(
        _In_ const LangTag &Other,
        _Out_ double *Score) const;
    HRESULT GetAbbreviation(
        _Out_ std::wstring &Out) const;
    LT_DIRECTION GetDirection(
        _Out_opt_ PBOOLEAN Known = nullptr) const;

    std::wstring Normalize() const;
    std::wstring NeutralForm() const;
    std::wstring NlsForm() const;
    HRESULT MuiForm(
        _Out_ std::wstring &Out) const;
    HRESULT ExtensionSingletons(
        _Out_ std::wstring &Out) const;
    HRESULT ExtensionText(
        _In_ WCHAR Singleton,
        _Out_ std::wstring &Out) const;
    LCID NlsLcid() const;
    LCID Lcid() const;

private:
    enum
    {
        StParsed = 0x01,
        StChecked = 0x02,
        StWellFormed = 0x04,
        StValid = 0x08,
        StIrregular = 0x10,
        StPseudo = 0x20,
        StPrivate = 0x40,
        StLegacy = 0x80
    };

    struct Span
    {
        UCHAR Start;
        UCHAR Length;
    };

    void Reset();
    BOOLEAN Parse(
        _In_ PCWSTR Tag);
    BOOLEAN Validate(
        _In_ PCWSTR Tag);
    BOOLEAN Load(
        _In_ PCWSTR Tag);
    void Mark(
        _In_ ULONG Field,
        _In_ const Span &Part);
    HRESULT RegionAffinity(
        _In_ const LangTag &Other,
        _Inout_ PINT Score) const;
    std::wstring MuiFallback() const;

    BOOLEAN m_Strict;
    UCHAR m_State;
    BOOLEAN m_ScriptImplied;
    std::wstring m_Text;
    BOOLEAN m_HasText;
    ULONG m_Present;
    Span m_Fields[7];
    Span m_Whole;
    USHORT m_Language;
    USHORT m_Script;
    USHORT m_Region;
    USHORT m_Variant;
    USHORT m_Extlang;
    ULONGLONG m_Packed;
};

/* Helpers shared by the export files */
BOOLEAN
LtIsTransientLcid(
    _In_ LCID Lcid);

std::vector<std::wstring>
LtSplitList(
    _In_opt_ PCWSTR List,
    _In_ WCHAR Delimiter);

std::wstring
LtJoinList(
    _In_ const std::vector<std::wstring> &Items,
    _In_ WCHAR Delimiter);

INT
LtDistance(
    _In_ PCWSTR Left,
    _In_ PCWSTR Right);

HRESULT
LtMakeHString(
    _In_ const std::wstring &Text,
    _Outptr_result_maybenull_ HSTRING *Out);

PCWSTR
LtRawString(
    _In_opt_ HSTRING Text,
    _Out_opt_ UINT32 *Length = nullptr);

BOOLEAN
LtHasEmbeddedNull(
    _In_opt_ HSTRING Text);

std::wstring
LtLanguageName(
    _In_ PCWSTR Tag);

LCID
LtLcidFromTag(
    _In_ PCWSTR Tag,
    _In_opt_ HKEY LanguageKey);

/* Current user language list, normalized, as GetUserLanguages reports it */
std::vector<std::wstring>
LtReadUserLanguages();

/* Display languages installed on the system */
std::vector<std::wstring>
LtInstalledLanguages();

/* Registry locations of the language profile */
extern const PCWSTR LtProfileKey;
extern const PCWSTR LtDesktopKey;

BOOLEAN
LtRegGetString(
    _In_ HKEY Root,
    _In_opt_ PCWSTR Path,
    _In_ PCWSTR Name,
    _Out_ std::wstring &Out);

BOOLEAN
LtRegGetMultiString(
    _In_ HKEY Root,
    _In_opt_ PCWSTR Path,
    _In_ PCWSTR Name,
    _Out_ std::vector<std::wstring> &Out);

BOOLEAN
LtRegGetDword(
    _In_ HKEY Root,
    _In_opt_ PCWSTR Path,
    _In_ PCWSTR Name,
    _Out_ PDWORD Value);

LONG
LtRegSetString(
    _In_ HKEY Root,
    _In_opt_ PCWSTR Path,
    _In_ PCWSTR Name,
    _In_ const std::wstring &Value);

LONG
LtRegSetMultiString(
    _In_ HKEY Root,
    _In_opt_ PCWSTR Path,
    _In_ PCWSTR Name,
    _In_ const std::vector<std::wstring> &Items);

LONG
LtRegSetDword(
    _In_ HKEY Root,
    _In_opt_ PCWSTR Path,
    _In_ PCWSTR Name,
    _In_ DWORD Value);

LONG
LtRegDeleteValue(
    _In_ HKEY Root,
    _In_opt_ PCWSTR Path,
    _In_ PCWSTR Name);

/* Normalized tag, empty when the tag is not well formed */
std::wstring
LtNormalizeTag(
    _In_opt_ PCWSTR Tag);

/* MUI form of a tag, empty on failure */
std::wstring
LtMuiTag(
    _In_opt_ PCWSTR Tag);

/* Normalizes every item and drops the ones that fail */
void
LtNormalizeList(
    _Inout_ std::vector<std::wstring> &Items);

/* Drops repeated items, keeping the first */
void
LtUniqueList(
    _Inout_ std::vector<std::wstring> &Items);

BOOLEAN
LtListHas(
    _In_ const std::vector<std::wstring> &Items,
    _In_ const std::wstring &Item);

/* Normalizes and merges entries that share a prohibited script group */
void
LtCleanUserLanguages(
    _Inout_ std::vector<std::wstring> &Items,
    _In_ BOOLEAN PreferLast);

/* User display languages, most preferred first */
std::vector<std::wstring>
LtDisplayLanguages();

/* Raw user language list stored under a profile key */
std::vector<std::wstring>
LtProfileLanguages(
    _In_ HKEY Root,
    _In_ PCWSTR Path);

/* Applies the user language rules to a raw list, falling back to the display languages */
std::vector<std::wstring>
LtUserLanguagesFromRaw(
    _In_ std::vector<std::wstring> Raw);

/* Locale that best fits the user languages and the display language */
std::wstring
LtAppropriateLocale(
    _In_ const std::vector<std::wstring> &Languages,
    _In_ const std::wstring &DisplayLanguage);

/* Mode values of LtApplyUserLanguages */
#define LT_APPLY_FULL         0
#define LT_APPLY_KEEP_ORDER   1
#define LT_APPLY_PROFILE_ONLY 2

HRESULT
LtApplyUserLanguages(
    _In_ std::vector<std::wstring> Languages,
    _In_ BOOLEAN TypingPrediction,
    _In_ BOOLEAN Notify,
    _In_ ULONG Mode);

/* Resolves and stores the pending display language for a user language list */
void
LtWriteDisplayLanguages(
    _In_ const std::vector<std::wstring> &Languages);

void
LtUpdateUserLocale();

BOOLEAN
LtCurrentUserIsSystem();

void
LtNotifyLanguageChange();

/* Name and typed data of the values of a key in another user's serialized profile */
std::vector<std::pair<std::wstring, std::wstring>>
LtSerializedProfileValues(
    _In_ PSID Sid,
    _In_ PCWSTR KeyPath);

/* Languages of the current package, S_FALSE and an empty list when the process is not packaged */
HRESULT
LtCurrentAppLanguages(
    _Out_ std::vector<std::wstring> &Out);
