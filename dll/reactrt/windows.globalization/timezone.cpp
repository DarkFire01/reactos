/*
 * PROJECT:     ReactOS Windows.Globalization
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Time zone rules and IANA ids over the registry time zones
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.globalization.hpp"

#include <algorithm>

namespace
{
    const INT64 TicksPerMinute = 600000000LL;

    /**
     * @brief
     * Registry time zone keys and the IANA ids that map to them, from the CLDR
     * windowsZones data. The first id is the one a zone reports.
     */
    struct ZONE_NAMES
    {
        PCWSTR Key;
        PCWSTR Ids;
    };

    const ZONE_NAMES ZoneTable[] = {
        { L"Dateline Standard Time", L"Etc/GMT+12" },
        { L"UTC-11", L"Etc/GMT+11 Pacific/Pago_Pago Pacific/Niue Pacific/Midway" },
        { L"Aleutian Standard Time", L"America/Adak" },
        { L"Hawaiian Standard Time", L"Pacific/Honolulu Pacific/Rarotonga Pacific/Tahiti Etc/GMT+10" },
        { L"Marquesas Standard Time", L"Pacific/Marquesas" },
        { L"Alaskan Standard Time", L"America/Anchorage America/Juneau America/Metlakatla America/Nome America/Sitka America/Yakutat" },
        { L"UTC-09", L"Etc/GMT+9 Pacific/Gambier" },
        { L"Pacific Standard Time (Mexico)", L"America/Tijuana America/Santa_Isabel" },
        { L"UTC-08", L"Etc/GMT+8 Pacific/Pitcairn" },
        { L"Pacific Standard Time", L"America/Los_Angeles America/Vancouver PST8PDT" },
        { L"US Mountain Standard Time", L"America/Phoenix America/Creston America/Dawson_Creek America/Fort_Nelson America/Hermosillo Etc/GMT+7" },
        { L"Mountain Standard Time (Mexico)", L"America/Mazatlan" },
        { L"Mountain Standard Time", L"America/Denver America/Edmonton America/Cambridge_Bay America/Inuvik America/Boise America/Ciudad_Juarez MST7MDT" },
        { L"Yukon Standard Time", L"America/Whitehorse America/Dawson" },
        { L"Central America Standard Time", L"America/Guatemala America/Belize America/Costa_Rica Pacific/Galapagos America/Tegucigalpa America/Managua America/El_Salvador Etc/GMT+6" },
        { L"Central Standard Time", L"America/Chicago America/Winnipeg America/Rainy_River America/Rankin_Inlet America/Resolute America/Matamoros America/Indiana/Knox America/Indiana/Tell_City America/Menominee America/North_Dakota/Beulah America/North_Dakota/Center America/North_Dakota/New_Salem America/Ojinaga CST6CDT" },
        { L"Easter Island Standard Time", L"Pacific/Easter" },
        { L"Central Standard Time (Mexico)", L"America/Mexico_City America/Bahia_Banderas America/Merida America/Monterrey America/Chihuahua" },
        { L"Canada Central Standard Time", L"America/Regina America/Swift_Current" },
        { L"SA Pacific Standard Time", L"America/Bogota America/Rio_Branco America/Eirunepe America/Coral_Harbour America/Guayaquil America/Jamaica America/Cayman America/Panama America/Lima Etc/GMT+5" },
        { L"Eastern Standard Time (Mexico)", L"America/Cancun" },
        { L"Eastern Standard Time", L"America/New_York America/Nassau America/Toronto America/Iqaluit America/Montreal America/Nipigon America/Pangnirtung America/Thunder_Bay America/Detroit America/Indiana/Petersburg America/Indiana/Vincennes America/Indiana/Winamac America/Kentucky/Monticello America/Louisville EST5EDT" },
        { L"Haiti Standard Time", L"America/Port-au-Prince" },
        { L"Cuba Standard Time", L"America/Havana" },
        { L"US Eastern Standard Time", L"America/Indianapolis America/Indiana/Marengo America/Indiana/Vevay" },
        { L"Turks And Caicos Standard Time", L"America/Grand_Turk" },
        { L"Paraguay Standard Time", L"America/Asuncion" },
        { L"Atlantic Standard Time", L"America/Halifax Atlantic/Bermuda America/Glace_Bay America/Goose_Bay America/Moncton America/Thule" },
        { L"Venezuela Standard Time", L"America/Caracas" },
        { L"Central Brazilian Standard Time", L"America/Cuiaba America/Campo_Grande" },
        { L"SA Western Standard Time", L"America/La_Paz America/Antigua America/Anguilla America/Aruba America/Barbados America/St_Barthelemy America/Kralendijk America/Manaus America/Boa_Vista America/Porto_Velho America/Blanc-Sablon America/Curacao America/Dominica America/Santo_Domingo America/Grenada America/Guadeloupe America/Guyana America/St_Kitts America/St_Lucia America/Marigot America/Martinique America/Montserrat America/Puerto_Rico America/Lower_Princes America/Port_of_Spain America/St_Vincent America/Tortola America/St_Thomas Etc/GMT+4" },
        { L"Pacific SA Standard Time", L"America/Santiago" },
        { L"Newfoundland Standard Time", L"America/St_Johns" },
        { L"Tocantins Standard Time", L"America/Araguaina" },
        { L"E. South America Standard Time", L"America/Sao_Paulo" },
        { L"SA Eastern Standard Time", L"America/Cayenne Antarctica/Rothera Antarctica/Palmer America/Fortaleza America/Belem America/Maceio America/Recife America/Santarem Atlantic/Stanley America/Paramaribo Etc/GMT+3" },
        { L"Argentina Standard Time", L"America/Buenos_Aires America/Argentina/La_Rioja America/Argentina/Rio_Gallegos America/Argentina/Salta America/Argentina/San_Juan America/Argentina/San_Luis America/Argentina/Tucuman America/Argentina/Ushuaia America/Catamarca America/Cordoba America/Jujuy America/Mendoza" },
        { L"Greenland Standard Time", L"America/Godthab" },
        { L"Montevideo Standard Time", L"America/Montevideo" },
        { L"Magallanes Standard Time", L"America/Punta_Arenas" },
        { L"Saint Pierre Standard Time", L"America/Miquelon" },
        { L"Bahia Standard Time", L"America/Bahia" },
        { L"UTC-02", L"Etc/GMT+2 America/Noronha Atlantic/South_Georgia" },
        { L"Azores Standard Time", L"Atlantic/Azores America/Scoresbysund" },
        { L"Cape Verde Standard Time", L"Atlantic/Cape_Verde Etc/GMT+1" },
        { L"UTC", L"UTC Etc/GMT America/Danmarkshavn" },
        { L"GMT Standard Time", L"Europe/London Atlantic/Canary Atlantic/Faeroe Europe/Guernsey Europe/Dublin Europe/Isle_of_Man Europe/Jersey Europe/Lisbon Atlantic/Madeira" },
        { L"Greenwich Standard Time", L"Atlantic/Reykjavik Africa/Ouagadougou Africa/Abidjan Africa/Accra Africa/Banjul Africa/Conakry Africa/Bissau Africa/Monrovia Africa/Bamako Africa/Nouakchott Atlantic/St_Helena Africa/Freetown Africa/Dakar Africa/Lome" },
        { L"Sao Tome Standard Time", L"Africa/Sao_Tome" },
        { L"Morocco Standard Time", L"Africa/Casablanca Africa/El_Aaiun" },
        { L"W. Europe Standard Time", L"Europe/Berlin Europe/Andorra Europe/Vienna Europe/Zurich Europe/Busingen Europe/Gibraltar Europe/Rome Europe/Vaduz Europe/Luxembourg Europe/Monaco Europe/Malta Europe/Amsterdam Europe/Oslo Europe/Stockholm Arctic/Longyearbyen Europe/San_Marino Europe/Vatican" },
        { L"Central Europe Standard Time", L"Europe/Budapest Europe/Tirane Europe/Prague Europe/Podgorica Europe/Belgrade Europe/Ljubljana Europe/Bratislava" },
        { L"Romance Standard Time", L"Europe/Paris Europe/Brussels Europe/Copenhagen Europe/Madrid Africa/Ceuta" },
        { L"Central European Standard Time", L"Europe/Warsaw Europe/Sarajevo Europe/Zagreb Europe/Skopje" },
        { L"W. Central Africa Standard Time", L"Africa/Lagos Africa/Luanda Africa/Porto-Novo Africa/Kinshasa Africa/Bangui Africa/Brazzaville Africa/Douala Africa/Algiers Africa/Libreville Africa/Malabo Africa/Niamey Africa/Ndjamena Africa/Tunis Etc/GMT-1" },
        { L"Jordan Standard Time", L"Asia/Amman" },
        { L"GTB Standard Time", L"Europe/Bucharest Asia/Nicosia Asia/Famagusta Europe/Athens" },
        { L"Middle East Standard Time", L"Asia/Beirut" },
        { L"Egypt Standard Time", L"Africa/Cairo" },
        { L"E. Europe Standard Time", L"Europe/Chisinau" },
        { L"Syria Standard Time", L"Asia/Damascus" },
        { L"West Bank Standard Time", L"Asia/Hebron Asia/Gaza" },
        { L"South Africa Standard Time", L"Africa/Johannesburg Africa/Bujumbura Africa/Gaborone Africa/Lubumbashi Africa/Maseru Africa/Blantyre Africa/Maputo Africa/Kigali Africa/Mbabane Africa/Lusaka Africa/Harare Etc/GMT-2" },
        { L"FLE Standard Time", L"Europe/Kiev Europe/Mariehamn Europe/Sofia Europe/Tallinn Europe/Helsinki Europe/Vilnius Europe/Riga Europe/Uzhgorod Europe/Zaporozhye" },
        { L"Israel Standard Time", L"Asia/Jerusalem" },
        { L"South Sudan Standard Time", L"Africa/Juba" },
        { L"Kaliningrad Standard Time", L"Europe/Kaliningrad" },
        { L"Sudan Standard Time", L"Africa/Khartoum" },
        { L"Libya Standard Time", L"Africa/Tripoli" },
        { L"Namibia Standard Time", L"Africa/Windhoek" },
        { L"Arabic Standard Time", L"Asia/Baghdad" },
        { L"Turkey Standard Time", L"Europe/Istanbul" },
        { L"Arab Standard Time", L"Asia/Riyadh Asia/Bahrain Asia/Kuwait Asia/Qatar Asia/Aden" },
        { L"Belarus Standard Time", L"Europe/Minsk" },
        { L"Russian Standard Time", L"Europe/Moscow Europe/Kirov Europe/Simferopol" },
        { L"E. Africa Standard Time", L"Africa/Nairobi Antarctica/Syowa Africa/Djibouti Africa/Asmera Africa/Addis_Ababa Indian/Comoro Indian/Antananarivo Africa/Mogadishu Africa/Dar_es_Salaam Africa/Kampala Indian/Mayotte Etc/GMT-3" },
        { L"Volgograd Standard Time", L"Europe/Volgograd" },
        { L"Iran Standard Time", L"Asia/Tehran" },
        { L"Arabian Standard Time", L"Asia/Dubai Asia/Muscat Etc/GMT-4" },
        { L"Astrakhan Standard Time", L"Europe/Astrakhan Europe/Ulyanovsk" },
        { L"Azerbaijan Standard Time", L"Asia/Baku" },
        { L"Russia Time Zone 3", L"Europe/Samara" },
        { L"Mauritius Standard Time", L"Indian/Mauritius Indian/Reunion Indian/Mahe" },
        { L"Saratov Standard Time", L"Europe/Saratov" },
        { L"Georgian Standard Time", L"Asia/Tbilisi" },
        { L"Caucasus Standard Time", L"Asia/Yerevan" },
        { L"Afghanistan Standard Time", L"Asia/Kabul" },
        { L"West Asia Standard Time", L"Asia/Tashkent Antarctica/Mawson Asia/Oral Asia/Aqtau Asia/Aqtobe Asia/Atyrau Indian/Maldives Indian/Kerguelen Asia/Dushanbe Asia/Ashgabat Asia/Samarkand Etc/GMT-5" },
        { L"Qyzylorda Standard Time", L"Asia/Qyzylorda" },
        { L"Ekaterinburg Standard Time", L"Asia/Yekaterinburg" },
        { L"Pakistan Standard Time", L"Asia/Karachi" },
        { L"India Standard Time", L"Asia/Calcutta" },
        { L"Sri Lanka Standard Time", L"Asia/Colombo" },
        { L"Nepal Standard Time", L"Asia/Katmandu" },
        { L"Central Asia Standard Time", L"Asia/Bishkek Antarctica/Vostok Asia/Urumqi Indian/Chagos Asia/Almaty Asia/Qostanay Etc/GMT-6" },
        { L"Bangladesh Standard Time", L"Asia/Dhaka Asia/Thimphu" },
        { L"Omsk Standard Time", L"Asia/Omsk" },
        { L"Myanmar Standard Time", L"Asia/Rangoon Indian/Cocos" },
        { L"SE Asia Standard Time", L"Asia/Bangkok Antarctica/Davis Indian/Christmas Asia/Jakarta Asia/Pontianak Asia/Phnom_Penh Asia/Vientiane Asia/Saigon Etc/GMT-7" },
        { L"Altai Standard Time", L"Asia/Barnaul" },
        { L"W. Mongolia Standard Time", L"Asia/Hovd" },
        { L"North Asia Standard Time", L"Asia/Krasnoyarsk Asia/Novokuznetsk" },
        { L"N. Central Asia Standard Time", L"Asia/Novosibirsk" },
        { L"Tomsk Standard Time", L"Asia/Tomsk" },
        { L"China Standard Time", L"Asia/Shanghai Asia/Hong_Kong Asia/Macau" },
        { L"North Asia East Standard Time", L"Asia/Irkutsk" },
        { L"Singapore Standard Time", L"Asia/Singapore Asia/Brunei Asia/Makassar Asia/Kuala_Lumpur Asia/Kuching Asia/Manila Etc/GMT-8" },
        { L"W. Australia Standard Time", L"Australia/Perth" },
        { L"Taipei Standard Time", L"Asia/Taipei" },
        { L"Ulaanbaatar Standard Time", L"Asia/Ulaanbaatar Asia/Choibalsan" },
        { L"Aus Central W. Standard Time", L"Australia/Eucla" },
        { L"Transbaikal Standard Time", L"Asia/Chita" },
        { L"Tokyo Standard Time", L"Asia/Tokyo Asia/Jayapura Pacific/Palau Asia/Dili Etc/GMT-9" },
        { L"North Korea Standard Time", L"Asia/Pyongyang" },
        { L"Korea Standard Time", L"Asia/Seoul" },
        { L"Yakutsk Standard Time", L"Asia/Yakutsk Asia/Khandyga" },
        { L"Cen. Australia Standard Time", L"Australia/Adelaide Australia/Broken_Hill" },
        { L"AUS Central Standard Time", L"Australia/Darwin" },
        { L"E. Australia Standard Time", L"Australia/Brisbane Australia/Lindeman" },
        { L"AUS Eastern Standard Time", L"Australia/Sydney Australia/Melbourne" },
        { L"West Pacific Standard Time", L"Pacific/Port_Moresby Antarctica/DumontDUrville Pacific/Truk Pacific/Guam Pacific/Saipan Etc/GMT-10" },
        { L"Tasmania Standard Time", L"Australia/Hobart Australia/Currie Antarctica/Macquarie" },
        { L"Vladivostok Standard Time", L"Asia/Vladivostok Asia/Ust-Nera" },
        { L"Lord Howe Standard Time", L"Australia/Lord_Howe" },
        { L"Bougainville Standard Time", L"Pacific/Bougainville" },
        { L"Russia Time Zone 10", L"Asia/Srednekolymsk" },
        { L"Magadan Standard Time", L"Asia/Magadan" },
        { L"Norfolk Standard Time", L"Pacific/Norfolk" },
        { L"Sakhalin Standard Time", L"Asia/Sakhalin" },
        { L"Central Pacific Standard Time", L"Pacific/Guadalcanal Antarctica/Casey Pacific/Ponape Pacific/Kosrae Pacific/Noumea Pacific/Efate Etc/GMT-11" },
        { L"Russia Time Zone 11", L"Asia/Kamchatka Asia/Anadyr" },
        { L"New Zealand Standard Time", L"Pacific/Auckland Antarctica/McMurdo" },
        { L"UTC+12", L"Etc/GMT-12 Pacific/Tarawa Pacific/Majuro Pacific/Kwajalein Pacific/Nauru Pacific/Funafuti Pacific/Wake Pacific/Wallis" },
        { L"Fiji Standard Time", L"Pacific/Fiji" },
        { L"Chatham Islands Standard Time", L"Pacific/Chatham" },
        { L"UTC+13", L"Etc/GMT-13 Pacific/Enderbury Pacific/Fakaofo" },
        { L"Tonga Standard Time", L"Pacific/Tongatapu" },
        { L"Samoa Standard Time", L"Pacific/Apia" },
        { L"Line Islands Standard Time", L"Pacific/Kiritimati Etc/GMT-14" },
    };

    /* Links the tz database keeps for renamed zones, and the canonical id each reports */
    const ZONE_NAMES ZoneLinks[] = {
        { L"Asia/Kolkata", L"Asia/Calcutta" },
        { L"Asia/Kathmandu", L"Asia/Katmandu" },
        { L"Asia/Yangon", L"Asia/Rangoon" },
        { L"Asia/Ho_Chi_Minh", L"Asia/Saigon" },
        { L"Europe/Kyiv", L"Europe/Kiev" },
        { L"America/Nuuk", L"America/Godthab" },
        { L"Pacific/Chuuk", L"Pacific/Truk" },
        { L"Pacific/Pohnpei", L"Pacific/Ponape" },
        { L"Pacific/Kanton", L"Pacific/Enderbury" },
        { L"Atlantic/Faroe", L"Atlantic/Faeroe" },
        { L"Africa/Asmara", L"Africa/Asmera" },
        { L"America/Argentina/Buenos_Aires", L"America/Buenos_Aires" },
        { L"America/Argentina/Catamarca", L"America/Catamarca" },
        { L"America/Argentina/Cordoba", L"America/Cordoba" },
        { L"America/Argentina/Jujuy", L"America/Jujuy" },
        { L"America/Argentina/Mendoza", L"America/Mendoza" },
        { L"America/Indiana/Indianapolis", L"America/Indianapolis" },
        { L"America/Kentucky/Louisville", L"America/Louisville" },
        { L"America/Atikokan", L"America/Coral_Harbour" },
        { L"Asia/Ulan_Bator", L"Asia/Ulaanbaatar" },
        { L"Etc/UTC", L"UTC" },
        { L"Etc/UCT", L"UTC" },
        { L"Etc/Universal", L"UTC" },
        { L"Etc/Zulu", L"UTC" },
        { L"Etc/GMT+0", L"Etc/GMT" },
        { L"Etc/GMT-0", L"Etc/GMT" },
        { L"Etc/GMT0", L"Etc/GMT" },
        { L"Etc/Greenwich", L"Etc/GMT" },
        { L"GMT", L"Etc/GMT" },
    };

    /* Calls Visit for each id of a table entry until it returns true */
    template <class Visitor>
    bool
    ForEachId(
        _In_ PCWSTR Ids,
        _In_ Visitor Visit)
    {
        std::wstring_view Rest(Ids);

        while (!Rest.empty())
        {
            size_t Space = Rest.find(L' ');
            std::wstring_view Id = Rest.substr(0, Space);

            if (Visit(Id))
                return true;
            if (Space == std::wstring_view::npos)
                break;
            Rest.remove_prefix(Space + 1);
        }
        return false;
    }

    /* The canonical IANA id and the registry key for an id, or false */
    bool
    MatchIana(
        _In_ std::wstring_view Requested,
        _Out_ std::wstring &Canonical,
        _Out_ std::wstring &Key)
    {
        std::wstring_view Wanted = Requested;

        for (const ZONE_NAMES &Link : ZoneLinks)
        {
            if (GlEqualNoCase(Link.Key, Requested))
            {
                Wanted = Link.Ids;
                break;
            }
        }
        for (const ZONE_NAMES &Entry : ZoneTable)
        {
            bool Found = ForEachId(Entry.Ids, [&](std::wstring_view Id)
            {
                if (!GlEqualNoCase(Id, Wanted))
                    return false;
                Canonical = Id;
                return true;
            });
            if (Found)
            {
                Key = Entry.Key;
                return true;
            }
        }
        return false;
    }

    std::wstring
    IanaForKey(
        _In_ PCWSTR Key)
    {
        for (const ZONE_NAMES &Entry : ZoneTable)
        {
            if (GlEqualNoCase(Entry.Key, Key))
                return std::wstring(Entry.Ids, wcscspn(Entry.Ids, L" "));
        }
        return L"Etc/Unknown";
    }

    /* Loads the per-year rules once so conversions do not hit the registry */
    VOID
    LoadYears(
        _Inout_ GL_ZONE &Zone)
    {
        DWORD First = 0;
        DWORD Last = 0;

        Zone.Years.clear();
        Zone.FirstYear = 0;
        if (GetDynamicTimeZoneInformationEffectiveYears(&Zone.Info, &First, &Last) != ERROR_SUCCESS || Last < First || Last - First > 400)
            return;
        for (DWORD Year = First; Year <= Last; Year++)
        {
            TIME_ZONE_INFORMATION Rule;
            if (!GetTimeZoneInformationForYear((USHORT)Year, &Zone.Info, &Rule))
            {
                Zone.Years.clear();
                return;
            }
            Zone.Years.push_back(Rule);
        }
        Zone.FirstYear = (INT32)First;
    }

    /* The rule in effect for a year: clamped to the effective years, else the zone's own */
    TIME_ZONE_INFORMATION
    RuleForYear(
        _In_ const GL_ZONE &Zone,
        _In_ INT32 Year)
    {
        TIME_ZONE_INFORMATION Rule;

        if (Zone.Years.empty())
        {
            ZeroMemory(&Rule, sizeof(Rule));
            Rule.Bias = Zone.Info.Bias;
            Rule.StandardBias = Zone.Info.StandardBias;
            Rule.DaylightBias = Zone.Info.DaylightBias;
            Rule.StandardDate = Zone.Info.StandardDate;
            Rule.DaylightDate = Zone.Info.DaylightDate;
        }
        else
        {
            INT32 Index = std::clamp(Year - Zone.FirstYear, 0, (INT32)Zone.Years.size() - 1);
            Rule = Zone.Years[Index];
        }
        if (Zone.Info.DynamicDaylightTimeDisabled)
        {
            Rule.DaylightDate.wMonth = 0;
            Rule.StandardDate.wMonth = 0;
        }
        return Rule;
    }

    /* Local ticks since 0001-01-01 of a transition date in Year, or -1 when the rule has none */
    INT64
    TransitionLocal(
        _In_ const SYSTEMTIME &When,
        _In_ INT32 Year)
    {
        INT64 Fixed;
        INT32 Month = When.wMonth;
        INT32 Day;

        if (Month < 1 || Month > 12)
            return -1;
        if (When.wYear != 0)
        {
            if (When.wYear != Year)
                return -1;
            Fixed = GlFixedFromGregorian(Year, Month, When.wDay);
        }
        else
        {
            INT64 First = GlFixedFromGregorian(Year, Month, 1);
            INT32 Length = GlGregorianMonthDays(Year, Month);
            INT32 FirstWeekday = (INT32)((First + 1) % 7);

            Day = 1 + (When.wDayOfWeek - FirstWeekday + 7) % 7 + 7 * (std::max<INT32>(When.wDay, 1) - 1);
            while (Day > Length)
                Day -= 7;
            Fixed = First + Day - 1;
        }
        return Fixed * GL_TICKS_PER_DAY + When.wHour * 60 * TicksPerMinute + When.wMinute * TicksPerMinute +
               When.wSecond * GL_TICKS_PER_SECOND + When.wMilliseconds * 10000LL;
    }

    struct TRANSITION
    {
        INT64 Utc;
        INT64 Before;
        INT64 After;
    };

    /* Offsets are local minus UTC, in ticks */
    INT64
    StandardOffset(
        _In_ const TIME_ZONE_INFORMATION &Rule)
    {
        return -(INT64)(Rule.Bias + Rule.StandardBias) * TicksPerMinute;
    }

    INT64
    DaylightOffset(
        _In_ const TIME_ZONE_INFORMATION &Rule)
    {
        return -(INT64)(Rule.Bias + Rule.DaylightBias) * TicksPerMinute;
    }

    /* Transitions of Year and its neighbors, in UTC order */
    std::vector<TRANSITION>
    Transitions(
        _In_ const GL_ZONE &Zone,
        _In_ INT32 Year,
        _Out_ INT64 &Initial)
    {
        std::vector<TRANSITION> List;
        INT64 Offset = 0;
        bool Started = false;

        for (INT32 Current = std::max(Year - 1, 1); Current <= std::min(Year + 1, 9999); Current++)
        {
            TIME_ZONE_INFORMATION Rule = RuleForYear(Zone, Current);
            INT64 Standard = StandardOffset(Rule);
            INT64 Daylight = DaylightOffset(Rule);
            INT64 Start = TransitionLocal(Rule.DaylightDate, Current);
            INT64 End = TransitionLocal(Rule.StandardDate, Current);
            bool HasDaylight = Rule.DaylightDate.wMonth != 0 && Start >= 0 && End >= 0;
            INT64 YearStart = GlFixedFromGregorian(Current, 1, 1) * GL_TICKS_PER_DAY;
            INT64 January = (HasDaylight && End < Start) ? Daylight : Standard;

            if (!Started)
            {
                Initial = January;
                Offset = January;
                Started = true;
            }
            else if (January != Offset)
            {
                List.push_back(TRANSITION{ YearStart - Offset, Offset, January });
                Offset = January;
            }
            if (!HasDaylight)
                continue;

            TRANSITION Begin{ Start - Standard, Standard, Daylight };
            TRANSITION Finish{ End - Daylight, Daylight, Standard };
            if (Start < End)
            {
                List.push_back(Begin);
                List.push_back(Finish);
                Offset = Standard;
            }
            else
            {
                List.push_back(Finish);
                List.push_back(Begin);
                Offset = Daylight;
            }
        }
        std::sort(List.begin(), List.end(), [](const TRANSITION &Left, const TRANSITION &Right) { return Left.Utc < Right.Utc; });
        return List;
    }

    INT32
    YearOfTicks(
        _In_ INT64 Ticks)
    {
        INT32 Year;
        INT32 Month;
        INT32 Day;

        GlGregorianFromFixed(std::clamp<INT64>(Ticks / GL_TICKS_PER_DAY, 0, 3652058), Year, Month, Day);
        return Year;
    }

    INT64
    OffsetAt(
        _In_ const GL_ZONE &Zone,
        _In_ INT64 Utc,
        _Out_opt_ bool *Daylight)
    {
        INT64 Initial = 0;
        std::vector<TRANSITION> List = Transitions(Zone, YearOfTicks(Utc), Initial);
        INT64 Offset = Initial;
        TIME_ZONE_INFORMATION Rule = RuleForYear(Zone, YearOfTicks(Utc));

        for (const TRANSITION &Change : List)
        {
            if (Change.Utc > Utc)
                break;
            Offset = Change.After;
        }
        if (Daylight)
            *Daylight = Rule.DaylightDate.wMonth != 0 && Offset == DaylightOffset(Rule) && Offset != StandardOffset(Rule);
        return Offset;
    }
}

INT64
GlFixedFromGregorian(
    _In_ INT32 Year,
    _In_ INT32 Month,
    _In_ INT32 Day)
{
    INT64 Prior = Year - 1;
    INT64 Days = 365 * Prior + Prior / 4 - Prior / 100 + Prior / 400;
    static const INT32 MonthStart[] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };

    Days += MonthStart[Month - 1];
    if (Month > 2 && GlIsGregorianLeap(Year))
        Days++;
    return Days + Day - 1;
}

bool
GlIsGregorianLeap(
    _In_ INT32 Year)
{
    return (Year % 4 == 0 && Year % 100 != 0) || Year % 400 == 0;
}

INT32
GlGregorianMonthDays(
    _In_ INT32 Year,
    _In_ INT32 Month)
{
    static const INT32 Lengths[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };

    if (Month == 2 && GlIsGregorianLeap(Year))
        return 29;
    return Lengths[Month - 1];
}

VOID
GlGregorianFromFixed(
    _In_ INT64 Fixed,
    _Out_ INT32 &Year,
    _Out_ INT32 &Month,
    _Out_ INT32 &Day)
{
    INT64 Cycles400 = Fixed / 146097;
    INT64 Rest = Fixed % 146097;
    INT64 Cycles100 = std::min<INT64>(Rest / 36524, 3);
    INT64 Cycles4;
    INT64 Years;
    INT32 DayOfYear;

    Rest -= Cycles100 * 36524;
    Cycles4 = Rest / 1461;
    Rest %= 1461;
    Years = std::min<INT64>(Rest / 365, 3);
    Rest -= Years * 365;

    Year = (INT32)(Cycles400 * 400 + Cycles100 * 100 + Cycles4 * 4 + Years + 1);
    DayOfYear = (INT32)Rest;
    for (Month = 1; Month < 12; Month++)
    {
        INT32 Length = GlGregorianMonthDays(Year, Month);
        if (DayOfYear < Length)
            break;
        DayOfYear -= Length;
    }
    Day = DayOfYear + 1;
}

HRESULT
GlDefaultZone(
    _Out_ GL_ZONE &Zone)
{
    ZeroMemory(&Zone.Info, sizeof(Zone.Info));
    if (GetDynamicTimeZoneInformation(&Zone.Info) == TIME_ZONE_ID_INVALID)
    {
        DWORD Error = GetLastError();
        return Error ? HRESULT_FROM_WIN32(Error) : E_UNEXPECTED;
    }
    try
    {
        Zone.Id = IanaForKey(Zone.Info.TimeZoneKeyName);
        LoadYears(Zone);
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
    return S_OK;
}

HRESULT
GlFindZone(
    _In_ std::wstring_view Id,
    _Out_ GL_ZONE &Zone)
{
    std::wstring Canonical;
    std::wstring Key;

    try
    {
        if (GlEqualNoCase(Id, L"Etc/Unknown"))
            return GlDefaultZone(Zone);
        if (!MatchIana(Id, Canonical, Key))
            return E_INVALIDARG;

        for (DWORD Index = 0;; Index++)
        {
            DYNAMIC_TIME_ZONE_INFORMATION Info;

            ZeroMemory(&Info, sizeof(Info));
            if (EnumDynamicTimeZoneInformation(Index, &Info) != ERROR_SUCCESS)
                break;
            if (GlEqualNoCase(Info.TimeZoneKeyName, Key))
            {
                Zone.Info = Info;
                Zone.Id = Canonical;
                LoadYears(Zone);
                return S_OK;
            }
        }
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
    return E_INVALIDARG;
}

INT64
GlLocalFromUtc(
    _In_ const GL_ZONE &Zone,
    _In_ INT64 Utc,
    _Out_opt_ bool *Daylight)
{
    return Utc + OffsetAt(Zone, Utc, Daylight);
}

INT64
GlUtcFromLocal(
    _In_ const GL_ZONE &Zone,
    _In_ INT64 Local,
    _In_ bool Forward,
    _In_ bool Second)
{
    INT64 Initial = 0;
    std::vector<TRANSITION> List = Transitions(Zone, YearOfTicks(Local), Initial);
    std::vector<INT64> Offsets{ Initial };
    std::vector<INT64> Valid;

    for (const TRANSITION &Change : List)
        Offsets.push_back(Change.After);
    std::sort(Offsets.begin(), Offsets.end());
    Offsets.erase(std::unique(Offsets.begin(), Offsets.end()), Offsets.end());

    for (INT64 Offset : Offsets)
    {
        INT64 Candidate = Local - Offset;
        if (OffsetAt(Zone, Candidate, nullptr) == Offset)
            Valid.push_back(Candidate);
    }
    if (!Valid.empty())
    {
        std::sort(Valid.begin(), Valid.end());
        return Second ? Valid.back() : Valid.front();
    }

    /* A skipped time: the transition the wall clock jumps over */
    for (const TRANSITION &Change : List)
    {
        if (Change.After > Change.Before && Local >= Change.Utc + Change.Before && Local < Change.Utc + Change.After)
            return Forward ? Change.Utc : Change.Utc - 1;
    }
    return Local - Initial;
}
