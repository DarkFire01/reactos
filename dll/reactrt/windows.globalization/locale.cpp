/*
 * PROJECT:     ReactOS Windows.Globalization
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Picks NLS locales for language lists and reads their data
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.globalization.hpp"

namespace
{
    struct CalendarName
    {
        PCWSTR Name;
        CALID Id;
    };

    const CalendarName CalendarNames[] =
    {
        { L"GregorianCalendar", CAL_GREGORIAN },
        { L"HebrewCalendar", CAL_HEBREW },
        { L"HijriCalendar", CAL_HIJRI },
        { L"JapaneseCalendar", CAL_JAPAN },
        { L"JulianCalendar", 13 },
        { L"KoreanCalendar", CAL_KOREA },
        { L"TaiwanCalendar", CAL_TAIWAN },
        { L"ThaiCalendar", CAL_THAI },
        { L"UmAlQuraCalendar", CAL_UMALQURA },
        { L"PersianCalendar", CAL_PERSIAN },
        { L"ChineseLunarCalendar", 15 },
    };

    const CalendarName CldrCalendars[] =
    {
        { L"gregory", CAL_GREGORIAN },
        { L"hebrew", CAL_HEBREW },
        { L"islamic", CAL_HIJRI },
        { L"persian", CAL_PERSIAN },
        { L"chinese", 15 },
        { L"japanese", CAL_JAPAN },
        { L"dangi", CAL_KOREA },
        { L"roc", CAL_TAIWAN },
        { L"buddhist", CAL_THAI },
        { L"islamicc", CAL_UMALQURA },
    };

    std::wstring
    UserLocale(VOID)
    {
        WCHAR Name[LOCALE_NAME_MAX_LENGTH];

        if (GetUserDefaultLocaleName(Name, ARRAYSIZE(Name)) > 1)
            return Name;
        return L"en-US";
    }

    /* Real NLS data rather than a locale built from a bare tag */
    bool
    IsNlsLocale(
        _In_ const std::wstring &Name)
    {
        DWORD Constructed = 1;

        if (Name.empty())
            return false;
        if (GetLocaleInfoEx(Name.c_str(), LOCALE_ICONSTRUCTEDLOCALE | LOCALE_RETURN_NUMBER, (LPWSTR)&Constructed, sizeof(Constructed) / sizeof(WCHAR)) > 0)
            return Constructed == 0;
        return IsValidLocaleName(Name.c_str()) != FALSE;
    }

    /* The closest NLS locale for a tag, empty when nothing close exists */
    std::wstring
    ClosestLocale(
        _In_ const std::wstring &Tag)
    {
        std::wstring Plain = GlRemoveUnicodeExtension(Tag);
        WCHAR Resolved[LOCALE_NAME_MAX_LENGTH];

        if (IsNlsLocale(Plain))
            return Plain;
        if (ResolveLocaleName(Plain.c_str(), Resolved, ARRAYSIZE(Resolved)) > 1 && IsNlsLocale(Resolved))
            return Resolved;
        return std::wstring();
    }

    /* The tag spoken of: the NLS name carrying the -u- keywords of the language asked for */
    GL_LOCALE
    MakeLocale(
        _In_ const std::wstring &Nls,
        _In_ const std::wstring &Requested)
    {
        GL_LOCALE Locale;
        std::vector<std::pair<std::wstring, std::wstring>> Keywords;
        GL_TAG Tag;

        Locale.Nls = Nls;
        if (GlParseTag(Requested, Tag))
        {
            for (const auto &Extension : Tag.Extensions)
            {
                if (Extension.first != L'u')
                    continue;
                static const PCWSTR Keys[] = { L"ca", L"co", L"cu", L"fw", L"hc", L"ms", L"nu" };
                for (PCWSTR Key : Keys)
                {
                    std::wstring Value = GlUnicodeKeyword(Requested, Key);
                    if (!Value.empty())
                        Keywords.emplace_back(Key, std::move(Value));
                }
            }
        }
        Locale.Language = GlNormalizeTag(GlReplaceUnicodeExtension(Nls, Keywords));
        if (Locale.Language.empty())
            Locale.Language = Nls;
        return Locale;
    }

    BOOL
    CALLBACK
    CollectCalendarValue(
        _In_ LPWSTR Value,
        _In_ CALID Calendar,
        _In_opt_ LPWSTR Reserved,
        _In_ LPARAM Context)
    {
        UNREFERENCED_PARAMETER(Calendar);
        UNREFERENCED_PARAMETER(Reserved);
        try
        {
            reinterpret_cast<GL_STRINGS *>(Context)->emplace_back(Value);
        }
        catch (...)
        {
            return FALSE;
        }
        return TRUE;
    }
}

/**
 * @brief
 * The locale formatters use: the first language when NLS knows it, else the
 * closest NLS locale to any language in the list, else the user locale.
 */
HRESULT
GlBestLocale(
    _In_ const GL_STRINGS &Languages,
    _Out_ GL_LOCALE &Locale)
{
    try
    {
        if (!Languages.empty())
        {
            std::wstring First = GlRemoveUnicodeExtension(Languages[0]);
            if (IsNlsLocale(First))
            {
                Locale = MakeLocale(First, Languages[0]);
                return S_OK;
            }
        }
        for (const std::wstring &Language : Languages)
        {
            std::wstring Nls = ClosestLocale(Language);
            if (!Nls.empty())
            {
                Locale = MakeLocale(Nls, Languages[0]);
                return S_OK;
            }
        }
        Locale = MakeLocale(UserLocale(), Languages.empty() ? std::wstring() : Languages[0]);
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
    return S_OK;
}

/**
 * @brief
 * Like GlBestLocale but the locale must also have data for Calendar; failing that,
 * the calendar's home locale is used.
 */
HRESULT
GlBestCalendarLocale(
    _In_ const GL_STRINGS &Languages,
    _In_ CALID Calendar,
    _Out_ GL_LOCALE &Locale)
{
    try
    {
        if (!Languages.empty())
        {
            std::wstring First = GlRemoveUnicodeExtension(Languages[0]);
            if (IsNlsLocale(First) && GlLocaleSupportsCalendar(First, Calendar))
            {
                Locale = MakeLocale(First, Languages[0]);
                return S_OK;
            }
        }
        for (const std::wstring &Language : Languages)
        {
            std::wstring Nls = ClosestLocale(Language);
            if (!Nls.empty() && GlLocaleSupportsCalendar(Nls, Calendar))
            {
                Locale = MakeLocale(Nls, Language);
                return S_OK;
            }
        }

        PCWSTR Home = nullptr;
        switch (Calendar)
        {
            case CAL_HEBREW: Home = L"he-IL"; break;
            case CAL_JAPAN: Home = L"ja-JP"; break;
            case CAL_HIJRI: Home = L"ar-SA"; break;
            case CAL_THAI: Home = L"th-TH"; break;
            case 15: Home = L"zh-CN"; break;
            case CAL_PERSIAN: Home = L"fa-IR"; break;
            case CAL_UMALQURA: Home = L"ar-SA"; break;
            default: break;
        }
        std::wstring Nls = Home ? std::wstring(Home) : UserLocale();
        Locale = MakeLocale(Nls, Nls);
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
    return S_OK;
}

/* The user's own locale is read by its null name so user overrides apply */
std::wstring
GlLocaleString(
    _In_ const std::wstring &Nls,
    _In_ LCTYPE Type)
{
    PCWSTR Name = GlEqualNoCase(Nls, UserLocale()) ? LOCALE_NAME_USER_DEFAULT : Nls.c_str();
    int Length = GetLocaleInfoEx(Name, Type, nullptr, 0);
    std::wstring Value;

    if (Length <= 0)
        return Value;
    Value.resize(Length);
    Length = GetLocaleInfoEx(Name, Type, Value.data(), Length);
    if (Length <= 0)
        return std::wstring();
    Value.resize(Length - 1);
    return Value;
}

bool
GlLocaleNumber(
    _In_ const std::wstring &Nls,
    _In_ LCTYPE Type,
    _Out_ DWORD &Value)
{
    PCWSTR Name = GlEqualNoCase(Nls, UserLocale()) ? LOCALE_NAME_USER_DEFAULT : Nls.c_str();

    Value = 0;
    return GetLocaleInfoEx(Name, Type | LOCALE_RETURN_NUMBER, (LPWSTR)&Value, sizeof(Value) / sizeof(WCHAR)) > 0;
}

GL_STRINGS
GlCalendarValues(
    _In_ const std::wstring &Nls,
    _In_ CALID Calendar,
    _In_ CALTYPE Type)
{
    GL_STRINGS Values;

    EnumCalendarInfoExEx(CollectCalendarValue, Nls.c_str(), Calendar, nullptr, Type, (LPARAM)&Values);
    if (Values.empty())
    {
        WCHAR Buffer[256];
        if (GetCalendarInfoEx(Nls.c_str(), Calendar, nullptr, Type, Buffer, ARRAYSIZE(Buffer), nullptr) > 1)
            Values.emplace_back(Buffer);
    }
    return Values;
}

bool
GlLocaleSupportsCalendar(
    _In_ const std::wstring &Nls,
    _In_ CALID Calendar)
{
    WCHAR Buffer[128];

    if (Calendar == (CALID)-1 || !IsNlsLocale(Nls))
        return false;
    return GetCalendarInfoEx(Nls.c_str(), Calendar, nullptr, CAL_SSHORTDATE, Buffer, ARRAYSIZE(Buffer), nullptr) > 0;
}

CALID
GlCalendarFromCldr(
    _In_ std::wstring_view Type)
{
    std::wstring_view Base = Type.substr(0, Type.find(L'-'));

    if (Base.empty())
        return (CALID)-1;
    for (const CalendarName &Entry : CldrCalendars)
    {
        if (GlEqualNoCase(Entry.Name, Base))
            return Entry.Id;
    }
    return (CALID)-1;
}

/* The -u-ca calendar when the locale has data for it, else LOCALE_ICALENDARTYPE */
CALID
GlDefaultCalendar(
    _In_ const GL_LOCALE &Locale)
{
    CALID Calendar = GlCalendarFromCldr(GlUnicodeKeyword(Locale.Language, L"ca"));
    DWORD Type = CAL_GREGORIAN;

    if (GlLocaleSupportsCalendar(Locale.Nls, Calendar))
        return Calendar;
    if (!GlLocaleNumber(Locale.Nls, LOCALE_ICALENDARTYPE, Type) || Type == 0)
        Type = CAL_GREGORIAN;
    return Type;
}

CALID
GlCalendarFromName(
    _In_ std::wstring_view Name)
{
    for (const CalendarName &Entry : CalendarNames)
    {
        if (Name == Entry.Name)
            return Entry.Id;
    }
    return (CALID)-1;
}

PCWSTR
GlCalendarName(
    _In_ CALID Calendar)
{
    /* The Gregorian variants all report as GregorianCalendar */
    switch (Calendar)
    {
        case CAL_GREGORIAN_US:
        case CAL_GREGORIAN_ME_FRENCH:
        case CAL_GREGORIAN_ARABIC:
        case CAL_GREGORIAN_XLIT_ENGLISH:
        case CAL_GREGORIAN_XLIT_FRENCH:
            return L"GregorianCalendar";
        default:
            break;
    }
    for (const CalendarName &Entry : CalendarNames)
    {
        if (Entry.Id == Calendar)
            return Entry.Name;
    }
    return L"GregorianCalendar";
}

/* An H outside quoted text means a 24 hour picture */
bool
GlIs24HourPicture(
    _In_ std::wstring_view Picture)
{
    bool Quoted = false;

    for (WCHAR Ch : Picture)
    {
        if (Ch == L'\'')
            Quoted = !Quoted;
        else if (!Quoted && Ch == L'H')
            return true;
    }
    return false;
}

/**
 * @brief
 * The language a formatter reports: -u-ca stays only for the calendar in use and
 * -u-nu only for the numeral system in use.
 */
std::wstring
GlResolvedLanguage(
    _In_ const GL_LOCALE &Locale,
    _In_ CALID Calendar,
    _In_ std::wstring_view Numerals)
{
    std::vector<std::pair<std::wstring, std::wstring>> Keywords;
    std::wstring Type = GlUnicodeKeyword(Locale.Language, L"ca");
    std::wstring Result;

    if (!Type.empty() && GlCalendarFromCldr(Type) == Calendar)
        Keywords.emplace_back(L"ca", Type);
    Type = GlUnicodeKeyword(Locale.Language, L"nu");
    if (!Type.empty() && GlEqualNoCase(Type, Numerals))
        Keywords.emplace_back(L"nu", Type);

    Result = GlNormalizeTag(GlReplaceUnicodeExtension(Locale.Language, Keywords));
    return Result.empty() ? Locale.Language : Result;
}
