/*
 * PROJECT:     ReactOS Windows.Globalization
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Globalization.Calendar and its calendar engines
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.globalization.hpp"
#include "calendartables.hpp"

#include <algorithm>
#include <cmath>
#include <memory>

namespace
{
    const INT64 NanosPerSecond = 1000000000LL;
    const INT64 NanosPerMinute = 60 * NanosPerSecond;
    const INT64 NanosPerHour = 60 * NanosPerMinute;
    const INT64 NanosPerDay = 24 * NanosPerHour;
    const INT64 LastGregorianDay = 3652058;
    const INT32 WholeName = 0x7FFFFFFF;
    const double MeanTropicalYear = 365.242189;

    /* Lets CopyTo recognize calendars of this module */
    struct __declspec(uuid("0ca51cc6-17cf-4642-b08e-473dcc3ca3ef")) ICalendarSelf : IUnknown
    {
    };

    struct YMD
    {
        INT32 Year;
        INT32 Month;
        INT32 Day;
    };

    /**
     * @brief
     * Date arithmetic of one calendar system over fixed days. Year is continuous
     * across eras; ShownYear and InnerYear map it to the year an era displays.
     */
    class Engine
    {
    public:
        virtual ~Engine() = default;
        virtual INT64 MinFixed() const = 0;
        virtual INT64 MaxFixed() const = 0;
        virtual YMD Split(INT64 Fixed) const = 0;
        virtual INT64 Join(const YMD &Date) const = 0;
        virtual INT32 DaysIn(INT32 Year, INT32 Month) const = 0;
        virtual INT32 MonthsIn(INT32 Year) const { UNREFERENCED_PARAMETER(Year); return 12; }
        virtual bool IsLeap(INT32 Year) const { UNREFERENCED_PARAMETER(Year); return false; }
        virtual INT32 FirstEra() const { return 1; }
        virtual INT32 NumberOfEras() const { return 1; }
        virtual INT32 EraOf(INT64 Fixed) const { UNREFERENCED_PARAMETER(Fixed); return 1; }
        virtual INT64 EraStart(INT32 Era) const { UNREFERENCED_PARAMETER(Era); return MinFixed(); }
        virtual INT64 EraEnd(INT32 Era) const { UNREFERENCED_PARAMETER(Era); return MaxFixed(); }
        INT32 LastEra() const { return FirstEra() + NumberOfEras() - 1; }

        /* The month a year repeats, shown with the number before it; 0 when none */
        virtual
        INT32
        LeapMonth(
            _In_ INT32 Year) const
        {
            UNREFERENCED_PARAMETER(Year);
            return 0;
        }

        virtual
        INT32
        ShownYear(
            _In_ INT32 Era,
            _In_ const YMD &Date) const
        {
            UNREFERENCED_PARAMETER(Era);
            return Date.Year;
        }

        virtual
        INT32
        InnerYear(
            _In_ INT32 Era,
            _In_ INT32 Shown,
            _In_ INT32 Month) const
        {
            UNREFERENCED_PARAMETER(Era);
            UNREFERENCED_PARAMETER(Month);
            return Shown;
        }

        /* First and last fixed day the era covers inside the supported range */
        INT64 Lower(INT32 Era) const { return std::max(MinFixed(), EraStart(Era)); }
        INT64 Upper(INT32 Era) const { return std::min(MaxFixed(), EraEnd(Era)); }
    };

    /* Gregorian, and the calendars that only renumber its years */
    class GregorianEngine : public Engine
    {
    public:
        GregorianEngine(
            _In_ INT64 First,
            _In_ INT32 Offset) :
            m_First(First),
            m_Offset(Offset)
        {
        }

        INT64 MinFixed() const override { return m_First; }
        INT64 MaxFixed() const override { return LastGregorianDay; }

        YMD
        Split(
            _In_ INT64 Fixed) const override
        {
            YMD Date;

            GlGregorianFromFixed(Fixed, Date.Year, Date.Month, Date.Day);
            return Date;
        }

        INT64
        Join(
            _In_ const YMD &Date) const override
        {
            return GlFixedFromGregorian(Date.Year, Date.Month, Date.Day);
        }

        INT32
        DaysIn(
            _In_ INT32 Year,
            _In_ INT32 Month) const override
        {
            return GlGregorianMonthDays(Year, Month);
        }

        bool
        IsLeap(
            _In_ INT32 Year) const override
        {
            return GlIsGregorianLeap(Year);
        }

        INT32
        ShownYear(
            _In_ INT32 Era,
            _In_ const YMD &Date) const override
        {
            UNREFERENCED_PARAMETER(Era);
            return Date.Year + m_Offset;
        }

        INT32
        InnerYear(
            _In_ INT32 Era,
            _In_ INT32 Shown,
            _In_ INT32 Month) const override
        {
            UNREFERENCED_PARAMETER(Era);
            UNREFERENCED_PARAMETER(Month);
            return Shown - m_Offset;
        }

    private:
        INT64 m_First;
        INT32 m_Offset;
    };

    /* Thai solar years began in April until 1941 */
    class ThaiEngine final : public GregorianEngine
    {
    public:
        ThaiEngine() : GregorianEngine(0, 543) {}

        INT32
        ShownYear(
            _In_ INT32 Era,
            _In_ const YMD &Date) const override
        {
            UNREFERENCED_PARAMETER(Era);
            return Date.Year + ((Date.Year < 1941 && Date.Month <= 3) ? 542 : 543);
        }

        INT32
        InnerYear(
            _In_ INT32 Era,
            _In_ INT32 Shown,
            _In_ INT32 Month) const override
        {
            UNREFERENCED_PARAMETER(Era);
            return (Shown - 542 < 1941 && Month <= 3) ? Shown - 542 : Shown - 543;
        }
    };

    struct JAPANESE_ERA
    {
        INT64 Start;
        INT32 StartYear;
        std::wstring Name;
        std::wstring Abbreviation;
    };

    /* Eras from the NLS registry list, or the built-in list when it looks incomplete */
    std::vector<JAPANESE_ERA>
    LoadJapaneseEras()
    {
        std::vector<JAPANESE_ERA> Eras;
        HKEY Key;

        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"System\\CurrentControlSet\\Control\\Nls\\Calendars\\Japanese\\Eras", 0, KEY_READ, &Key) == ERROR_SUCCESS)
        {
            for (DWORD Index = 0;; Index++)
            {
                WCHAR Name[64];
                WCHAR Data[128];
                DWORD NameLength = ARRAYSIZE(Name);
                DWORD DataSize = sizeof(Data) - sizeof(WCHAR);
                DWORD Type;
                int Year;
                int Month;
                int Day;

                if (RegEnumValueW(Key, Index, Name, &NameLength, nullptr, &Type, (BYTE *)Data, &DataSize) != ERROR_SUCCESS)
                    break;
                if (Type != REG_SZ || NameLength < 10 || swscanf(Name, L"%4d%*1c%2d%*1c%2d", &Year, &Month, &Day) != 3)
                    continue;
                if (Year < 1 || Year > 9999 || Month < 1 || Month > 12 || Day < 1 || Day > GlGregorianMonthDays(Year, Month))
                    continue;
                Data[DataSize / sizeof(WCHAR)] = L'\0';

                std::wstring_view Text(Data);
                size_t Split = Text.find(L'_');
                size_t Next = Split == std::wstring_view::npos ? Split : Text.find(L'_', Split + 1);
                JAPANESE_ERA Era;
                Era.Start = GlFixedFromGregorian(Year, Month, Day);
                Era.StartYear = Year;
                Era.Name = Text.substr(0, Split);
                Era.Abbreviation = Split == std::wstring_view::npos ? Era.Name : std::wstring(Text.substr(Split + 1, Next - Split - 1));
                Eras.push_back(std::move(Era));
            }
            RegCloseKey(Key);
        }
        std::sort(Eras.begin(), Eras.end(), [](const JAPANESE_ERA &Left, const JAPANESE_ERA &Right) { return Left.Start < Right.Start; });
        if (Eras.size() >= 4 && Eras[0].Start <= GlFixedFromGregorian(1868, 1, 1))
            return Eras;

        Eras.clear();
        Eras.push_back({ GlFixedFromGregorian(1868, 1, 1), 1868, L"明治", L"明" });
        Eras.push_back({ GlFixedFromGregorian(1912, 7, 30), 1912, L"大正", L"大" });
        Eras.push_back({ GlFixedFromGregorian(1926, 12, 25), 1926, L"昭和", L"昭" });
        Eras.push_back({ GlFixedFromGregorian(1989, 1, 8), 1989, L"平成", L"平" });
        Eras.push_back({ GlFixedFromGregorian(2019, 5, 1), 2019, L"令和", L"令" });
        return Eras;
    }

    class JapaneseEngine final : public GregorianEngine
    {
    public:
        JapaneseEngine() :
            GregorianEngine(GlFixedFromGregorian(1868, 1, 1), 0),
            m_Eras(LoadJapaneseEras())
        {
        }

        INT32 NumberOfEras() const override { return (INT32)m_Eras.size(); }

        INT32
        EraOf(
            _In_ INT64 Fixed) const override
        {
            INT32 Era = 1;

            for (size_t Index = 1; Index < m_Eras.size(); Index++)
            {
                if (Fixed >= m_Eras[Index].Start)
                    Era = (INT32)Index + 1;
            }
            return Era;
        }

        INT64
        EraStart(
            _In_ INT32 Era) const override
        {
            return m_Eras[Era - 1].Start;
        }

        INT64
        EraEnd(
            _In_ INT32 Era) const override
        {
            return (size_t)Era < m_Eras.size() ? m_Eras[Era].Start - 1 : LastGregorianDay;
        }

        INT32
        ShownYear(
            _In_ INT32 Era,
            _In_ const YMD &Date) const override
        {
            return Date.Year - m_Eras[Era - 1].StartYear + 1;
        }

        INT32
        InnerYear(
            _In_ INT32 Era,
            _In_ INT32 Shown,
            _In_ INT32 Month) const override
        {
            UNREFERENCED_PARAMETER(Month);
            return m_Eras[Era - 1].StartYear + Shown - 1;
        }

        const JAPANESE_ERA &Era(INT32 Index) const { return m_Eras[Index - 1]; }

    private:
        std::vector<JAPANESE_ERA> m_Eras;
    };

    class JulianEngine final : public Engine
    {
    public:
        INT64 MinFixed() const override { return 0; }
        INT64 MaxFixed() const override { return LastGregorianDay; }

        bool
        IsLeap(
            _In_ INT32 Year) const override
        {
            return Year % 4 == 0;
        }

        INT32
        DaysIn(
            _In_ INT32 Year,
            _In_ INT32 Month) const override
        {
            if (Month == 2)
                return IsLeap(Year) ? 29 : 28;
            return GlGregorianMonthDays(1, Month);
        }

        INT64
        Join(
            _In_ const YMD &Date) const override
        {
            INT64 Days = 365LL * (Date.Year - 1) + (Date.Year - 1) / 4 - 2;

            for (INT32 Month = 1; Month < Date.Month; Month++)
                Days += DaysIn(Date.Year, Month);
            return Days + Date.Day - 1;
        }

        YMD
        Split(
            _In_ INT64 Fixed) const override
        {
            INT64 Days = Fixed + 2;
            YMD Date;

            Date.Year = (INT32)(Days / 1461 * 4);
            Days %= 1461;
            Date.Year += (INT32)std::min<INT64>(Days / 365, 3) + 1;
            Days -= std::min<INT64>(Days / 365, 3) * 365;
            for (Date.Month = 1; Date.Month < 12 && Days >= DaysIn(Date.Year, Date.Month); Date.Month++)
                Days -= DaysIn(Date.Year, Date.Month);
            Date.Day = (INT32)Days + 1;
            return Date;
        }
    };

    /* Hebrew calendar with months counted from Tishri */
    class HebrewEngine final : public Engine
    {
    public:
        INT64 MinFixed() const override { return 577813; }
        INT64 MaxFixed() const override { return 817683; }

        bool
        IsLeap(
            _In_ INT32 Year) const override
        {
            return (7 * Year + 1) % 19 < 7;
        }

        INT32
        MonthsIn(
            _In_ INT32 Year) const override
        {
            return IsLeap(Year) ? 13 : 12;
        }

        INT32
        DaysIn(
            _In_ INT32 Year,
            _In_ INT32 Month) const override
        {
            INT64 Length = NewYear(Year + 1) - NewYear(Year);

            switch (Month)
            {
                case 2: return Length % 10 == 5 ? 30 : 29;
                case 3: return Length % 10 == 3 ? 29 : 30;
                case 6: return IsLeap(Year) ? 30 : 29;
                default: break;
            }
            /* Past Adar the months alternate 30 and 29, shifted by the leap month */
            if (Month >= 7 && IsLeap(Year))
                Month--;
            return (Month % 2 == 1) ? 30 : 29;
        }

        INT64
        Join(
            _In_ const YMD &Date) const override
        {
            INT64 Days = NewYear(Date.Year);

            for (INT32 Month = 1; Month < Date.Month; Month++)
                Days += DaysIn(Date.Year, Month);
            return Days + Date.Day - 1;
        }

        YMD
        Split(
            _In_ INT64 Fixed) const override
        {
            YMD Date;
            INT64 Days;

            Date.Year = (INT32)((Fixed - Epoch) * 98496 / 35975351) + 1;
            while (NewYear(Date.Year + 1) <= Fixed)
                Date.Year++;
            while (NewYear(Date.Year) > Fixed)
                Date.Year--;
            Days = Fixed - NewYear(Date.Year);
            for (Date.Month = 1; Date.Month < MonthsIn(Date.Year) && Days >= DaysIn(Date.Year, Date.Month); Date.Month++)
                Days -= DaysIn(Date.Year, Date.Month);
            Date.Day = (INT32)Days + 1;
            return Date;
        }

    private:
        static constexpr INT64 Epoch = -1373428;

        /* Days from the epoch to the molad of Tishri, with the first postponement rule */
        static
        INT64
        Elapsed(
            _In_ INT32 Year)
        {
            INT64 Months = (235LL * Year - 234) / 19;
            INT64 Parts = 12084 + 13753 * Months;
            INT64 Days = 29 * Months + Parts / 25920;

            return ((3 * (Days + 1)) % 7 < 3) ? Days + 1 : Days;
        }

        static
        INT64
        NewYear(
            _In_ INT32 Year)
        {
            INT64 Previous = Elapsed(Year - 1);
            INT64 Present = Elapsed(Year);
            INT64 Next = Elapsed(Year + 1);
            INT64 Delay = 0;

            if (Next - Present == 356)
                Delay = 2;
            else if (Present - Previous == 382)
                Delay = 1;
            return Epoch + Present + Delay;
        }
    };

    /* Tabular Hijri with the user's day adjustment */
    class HijriEngine : public Engine
    {
    public:
        HijriEngine(
            _In_ INT32 Advance,
            _In_ INT64 First,
            _In_ INT64 Last) :
            m_Epoch(227013 - Advance),
            m_First(First),
            m_Last(Last)
        {
            if (m_First < 0)
                m_First = m_Epoch;
            if (m_Last < 0)
                m_Last = Join(YMD{ 9666, 4, 3 + Advance });
        }

        INT64 MinFixed() const override { return m_First; }
        INT64 MaxFixed() const override { return m_Last; }

        bool
        IsLeap(
            _In_ INT32 Year) const override
        {
            return (14 + 11 * Year) % 30 < 11;
        }

        INT32
        DaysIn(
            _In_ INT32 Year,
            _In_ INT32 Month) const override
        {
            if (Month == 12)
                return IsLeap(Year) ? 30 : 29;
            return (Month % 2 == 1) ? 30 : 29;
        }

        INT64
        Join(
            _In_ const YMD &Date) const override
        {
            return m_Epoch + 354LL * (Date.Year - 1) + (3 + 11LL * Date.Year) / 30 + 29LL * (Date.Month - 1) + Date.Month / 2 + Date.Day - 1;
        }

        YMD
        Split(
            _In_ INT64 Fixed) const override
        {
            YMD Date;
            INT64 Days;

            Date.Year = (INT32)((30 * (Fixed - m_Epoch) + 10646) / 10631);
            while (Join(YMD{ Date.Year + 1, 1, 1 }) <= Fixed)
                Date.Year++;
            while (Date.Year > 1 && Join(YMD{ Date.Year, 1, 1 }) > Fixed)
                Date.Year--;
            Days = Fixed - Join(YMD{ Date.Year, 1, 1 });
            for (Date.Month = 1; Date.Month < 12 && Days >= DaysIn(Date.Year, Date.Month); Date.Month++)
                Days -= DaysIn(Date.Year, Date.Month);
            Date.Day = (INT32)Days + 1;
            return Date;
        }

    private:
        INT64 m_Epoch;
        INT64 m_First;
        INT64 m_Last;
    };

    /* Solar Hijri, each year beginning with the first noon at Tehran after the vernal equinox */
    class PersianEngine final : public Engine
    {
    public:
        PersianEngine() :
            m_First(Join(YMD{ 1, 1, 1 }))
        {
        }

        INT64 MinFixed() const override { return m_First; }
        INT64 MaxFixed() const override { return LastGregorianDay; }

        bool
        IsLeap(
            _In_ INT32 Year) const override
        {
            return Join(YMD{ Year + 1, 1, 1 }) - Join(YMD{ Year, 1, 1 }) == 366;
        }

        INT32
        DaysIn(
            _In_ INT32 Year,
            _In_ INT32 Month) const override
        {
            if (Month <= 6)
                return 31;
            if (Month <= 11)
                return 30;
            return IsLeap(Year) ? 30 : 29;
        }

        INT64
        Join(
            _In_ const YMD &Date) const override
        {
            INT32 Passed = Date.Year > 0 ? Date.Year - 1 : Date.Year;
            INT64 Estimate = GL_PERSIAN_EPOCH + (INT64)((double)Passed * MeanTropicalYear) + 180;

            return GlPersianNewYear(Estimate) + DaysBefore(Date.Month) + Date.Day - 1;
        }

        YMD
        Split(
            _In_ INT64 Fixed) const override
        {
            INT64 NewYear = GlPersianNewYear(Fixed);
            INT32 Ordinal = (INT32)(Fixed - NewYear);
            YMD Date;

            Date.Year = (INT32)floor((double)(NewYear - GL_PERSIAN_EPOCH) / MeanTropicalYear + 0.5);
            if (Date.Year >= 0)
                Date.Year++;
            Date.Month = Ordinal < 186 ? Ordinal / 31 + 1 : (Ordinal - 6) / 30 + 1;
            Date.Day = Ordinal - DaysBefore(Date.Month) + 1;
            return Date;
        }

    private:
        /* Six months of 31 days, five of 30 and the last of 29 or 30 */
        static
        INT32
        DaysBefore(
            _In_ INT32 Month)
        {
            return Month <= 7 ? 31 * (Month - 1) : 30 * (Month - 1) + 6;
        }

        INT64 m_First;
    };

    /* Umm al-Qura, the month lengths Saudi Arabia publishes for 1318 to 1500 AH */
    class UmAlQuraEngine final : public Engine
    {
    public:
        INT64 MinFixed() const override { return GlUmAlQuraYearStart(GL_UMALQURA_FIRST_YEAR); }
        INT64 MaxFixed() const override { return GlUmAlQuraYearStart(GL_UMALQURA_LAST_YEAR + 1) - 1; }

        INT32
        DaysIn(
            _In_ INT32 Year,
            _In_ INT32 Month) const override
        {
            return GlUmAlQuraMonthDays(Year, Month);
        }

        INT64
        Join(
            _In_ const YMD &Date) const override
        {
            INT64 Days = GlUmAlQuraYearStart(Date.Year);

            for (INT32 Month = 1; Month < Date.Month; Month++)
                Days += DaysIn(Date.Year, Month);
            return Days + Date.Day - 1;
        }

        YMD
        Split(
            _In_ INT64 Fixed) const override
        {
            YMD Date;
            INT64 Days;

            Date.Year = GL_UMALQURA_FIRST_YEAR + (INT32)((Fixed - MinFixed()) / 355);
            while (Date.Year > GL_UMALQURA_FIRST_YEAR && GlUmAlQuraYearStart(Date.Year) > Fixed)
                Date.Year -= 1;
            while (Date.Year < GL_UMALQURA_LAST_YEAR && GlUmAlQuraYearStart(Date.Year + 1) <= Fixed)
                Date.Year++;
            Days = Fixed - GlUmAlQuraYearStart(Date.Year);
            for (Date.Month = 1; Date.Month < 12 && Days >= DaysIn(Date.Year, Date.Month); Date.Month++)
                Days -= DaysIn(Date.Year, Date.Month);
            Date.Day = (INT32)Days + 1;
            return Date;
        }
    };

    /**
     * @brief
     * Chinese lunisolar calendar. Eras are sixty year cycles, the 79th starting in 1984;
     * Year counts from the epoch so it runs on across cycles. Months follow the new moon
     * table from the new year, so a leap year has a 13th month.
     */
    class ChineseLunarEngine final : public Engine
    {
    public:
        ChineseLunarEngine() :
            m_First(GlChineseYearStart(GL_CHINESE_FIRST_YEAR)),
            m_Last(Join(YMD{ GL_CHINESE_LAST_YEAR, 12, 29 }))
        {
        }

        INT64 MinFixed() const override { return m_First; }
        INT64 MaxFixed() const override { return m_Last; }
        INT32 FirstEra() const override { return Cycle(GL_CHINESE_FIRST_YEAR); }
        INT32 NumberOfEras() const override { return Cycle(GL_CHINESE_LAST_YEAR) - Cycle(GL_CHINESE_FIRST_YEAR) + 1; }

        INT32
        LeapMonth(
            _In_ INT32 Year) const override
        {
            return GlChineseLeapMonth(Year);
        }

        INT32
        MonthsIn(
            _In_ INT32 Year) const override
        {
            return LeapMonth(Year) ? 13 : 12;
        }

        bool
        IsLeap(
            _In_ INT32 Year) const override
        {
            return MonthsIn(Year) == 13;
        }

        INT32
        DaysIn(
            _In_ INT32 Year,
            _In_ INT32 Month) const override
        {
            INT32 Lunation = GlLunationBefore(Join(YMD{ Year, Month, 1 }) + 1);

            return (INT32)(GlNewMoon(Lunation + 1) - GlNewMoon(Lunation));
        }

        INT64
        Join(
            _In_ const YMD &Date) const override
        {
            INT64 NewYear = GlChineseYearStart(Date.Year);
            INT64 Start = NewYear;

            if (Date.Month != 1)
                Start = GlNewMoon(GlLunationBefore(NewYear + 1) + Date.Month - 1);
            return Start + Date.Day - 1;
        }

        YMD
        Split(
            _In_ INT64 Fixed) const override
        {
            INT32 First = GlLunationBefore(GlChineseNewYear(Fixed) + 1);
            INT32 Current = GlLunationBefore(Fixed + 1);
            YMD Date;

            /* The year is read half a year into it, clear of the new year */
            Date.Year = GlChineseYearsSinceEpoch(GlNewMoon(First + 6)) + 1;
            Date.Month = Current - First + 1;
            Date.Day = (INT32)(Fixed - GlNewMoon(Current)) + 1;
            return Date;
        }

        INT32
        EraOf(
            _In_ INT64 Fixed) const override
        {
            return Cycle(Split(Fixed).Year);
        }

        INT64
        EraStart(
            _In_ INT32 Era) const override
        {
            if (Era <= FirstEra())
                return m_First;
            return GlChineseYearStart((Era - 2) * 60 + 1);
        }

        INT64
        EraEnd(
            _In_ INT32 Era) const override
        {
            if (Era >= LastEra())
                return m_Last;
            return EraStart(Era + 1) - 1;
        }

        INT32
        ShownYear(
            _In_ INT32 Era,
            _In_ const YMD &Date) const override
        {
            UNREFERENCED_PARAMETER(Era);
            return (Date.Year - 1) % 60 + 1;
        }

        INT32
        InnerYear(
            _In_ INT32 Era,
            _In_ INT32 Shown,
            _In_ INT32 Month) const override
        {
            UNREFERENCED_PARAMETER(Month);
            return (Era - 2) * 60 + Shown;
        }

    private:
        static
        INT32
        Cycle(
            _In_ INT32 Year)
        {
            return (Year - 1) / 60 + 2;
        }

        INT64 m_First;
        INT64 m_Last;
    };

    /* AddHijriDate as the regional settings write it */
    INT32
    HijriAdvance()
    {
        WCHAR Value[64] = {};
        DWORD Size = sizeof(Value) - sizeof(WCHAR);
        std::wstring_view Text;

        if (RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\International", L"AddHijriDate", RRF_RT_REG_SZ, nullptr, Value, &Size) != ERROR_SUCCESS)
            return 0;
        Text = Value;
        if (Text.substr(0, 12) != L"AddHijriDate")
            return 0;
        Text.remove_prefix(12);
        if (Text.empty())
            return -1;
        if (Text == L"+1")
            return 1;
        if (Text == L"+2")
            return 2;
        if (Text == L"-2")
            return -2;
        return 0;
    }

    std::unique_ptr<Engine>
    MakeEngine(
        _In_ CALID Calendar)
    {
        switch (Calendar)
        {
            case CAL_HEBREW:
                return std::make_unique<HebrewEngine>();
            case CAL_HIJRI:
                return std::make_unique<HijriEngine>(HijriAdvance(), -1, -1);
            case CAL_UMALQURA:
                return std::make_unique<UmAlQuraEngine>();
            case CAL_PERSIAN:
                return std::make_unique<PersianEngine>();
            case CAL_JAPAN:
                return std::make_unique<JapaneseEngine>();
            case CAL_KOREA:
                return std::make_unique<GregorianEngine>(0, 2333);
            case CAL_TAIWAN:
                return std::make_unique<GregorianEngine>(GlFixedFromGregorian(1912, 1, 1), -1911);
            case CAL_THAI:
                return std::make_unique<ThaiEngine>();
            case CAL_JULIAN:
                return std::make_unique<JulianEngine>();
            case CAL_CHINESELUNAR:
                return std::make_unique<ChineseLunarEngine>();
            default:
                return std::make_unique<GregorianEngine>(0, 0);
        }
    }

    /* Digits shared by a calendar and its clones, as the formatter object is on Windows */
    struct NUMERALS
    {
        std::mutex Lock;
        std::wstring Digits = L"0123456789";
        bool Hebrew = false;
    };

    INT64
    Distance(
        _In_ INT32 Ideal,
        _In_ size_t Length)
    {
        INT64 Gap = (INT64)Ideal - (INT64)Length;

        return Gap < 0 ? -Gap : Gap;
    }

    /* Picks between a full and an abbreviated name by distance to IdealLength */
    std::wstring
    Closest(
        _In_ INT32 Ideal,
        _In_ const std::wstring &Full,
        _In_ const std::wstring &Short)
    {
        INT64 FullDistance = Distance(Ideal, Full.size());
        INT64 ShortDistance = Distance(Ideal, Short.size());

        return FullDistance < ShortDistance ? Full : Short;
    }

    class Calendar final : public rt::Object<Calendar, wg::ICalendar, wg::ITimeZoneOnCalendar>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Globalization.Calendar"; }

        Calendar() :
            m_Numerals(std::make_shared<NUMERALS>())
        {
        }

        HRESULT
        QueryExtra(
            _In_ REFIID Iid,
            _Outptr_ void **Result)
        {
            if (Iid != __uuidof(ICalendarSelf))
                return E_NOINTERFACE;
            AddRef();
            *Result = static_cast<wg::ICalendar *>(this);
            return S_OK;
        }

        /* The default calendar and clock of the best locale for Languages */
        HRESULT
        InitializeDefault(
            _In_ GL_STRINGS Languages)
        {
            HRESULT Status;
            CALID Id;

            m_Languages = std::move(Languages);
            Status = GlBestLocale(m_Languages, m_Locale);
            if (FAILED(Status))
                return Status;
            Status = LoadZone(nullptr);
            if (FAILED(Status))
                return Status;
            Id = GlDefaultCalendar(m_Locale);
            Status = SelectCalendar(GlCalendarName(Id), false);
            if (FAILED(Status))
                return Status;
            m_CalId = Id;
            Status = SelectClock(GlIs24HourPicture(GlLocaleString(m_Locale.Nls, LOCALE_STIMEFORMAT)) ? L"24HourClock" : L"12HourClock");
            if (FAILED(Status))
                return Status;
            return InitializeState();
        }

        HRESULT
        Initialize(
            _In_ GL_STRINGS Languages,
            _In_ std::wstring_view CalendarName,
            _In_ std::wstring_view ClockName,
            _In_opt_ const std::wstring_view *ZoneId)
        {
            HRESULT Status;

            m_Languages = std::move(Languages);
            Status = LoadZone(nullptr);
            if (SUCCEEDED(Status))
                Status = SelectCalendar(CalendarName, true);
            if (SUCCEEDED(Status))
                Status = SelectClock(ClockName);
            if (SUCCEEDED(Status) && ZoneId)
                Status = LoadZone(ZoneId);
            if (SUCCEEDED(Status))
                Status = InitializeState();
            return Status;
        }

        /* ICalendar */
        STDMETHODIMP
        Clone(
            _Outptr_ wg::ICalendar **Value) override
        {
            rt::ComPtr<Calendar> Copy;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            Copy = rt::Make<Calendar>();
            if (!Copy)
                return E_OUTOFMEMORY;
            try
            {
                CopyInto(*Copy.Get());
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            *Value = static_cast<wg::ICalendar *>(Copy.Detach());
            return S_OK;
        }

        STDMETHODIMP
        SetToMin() override
        {
            return Guard([&] { return MoveLocal(m_Engine->MinFixed(), 0, true, false); });
        }

        STDMETHODIMP
        SetToMax() override
        {
            return Guard([&] { return MoveLocal(m_Engine->MaxFixed(), NanosPerDay - 1, true, false); });
        }

        STDMETHODIMP
        get_Languages(
            _Outptr_ wfc::IVectorView<HSTRING> **Value) override
        {
            return GlCreateStringView(m_Languages, Value);
        }

        STDMETHODIMP
        get_NumeralSystem(
            _Out_ HSTRING *Value) override
        {
            return Text(Value, [&]
            {
                std::lock_guard Hold(m_Numerals->Lock);
                return m_Numerals->Hebrew ? std::wstring(L"Hebr") : GlNumeralName(m_Numerals->Digits);
            });
        }

        STDMETHODIMP
        put_NumeralSystem(
            _In_ HSTRING Value) override
        {
            std::wstring_view Name = rt::View(Value);
            std::wstring Digits;

            try
            {
                std::lock_guard Hold(m_Numerals->Lock);
                if (GlEqualNoCase(Name, L"Hebr"))
                {
                    m_Numerals->Hebrew = true;
                    return S_OK;
                }
                if (!GlNumeralDigits(Name, Digits))
                    return GlOriginate(E_INVALIDARG, L"numeralSystem");
                m_Numerals->Digits = std::move(Digits);
                m_Numerals->Hebrew = false;
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        STDMETHODIMP
        GetCalendarSystem(
            _Out_ HSTRING *Value) override
        {
            return rt::MakeString(m_CalendarName, Value);
        }

        STDMETHODIMP
        ChangeCalendarSystem(
            _In_ HSTRING Value) override
        {
            try
            {
                return SelectCalendar(rt::View(Value), true);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        GetClock(
            _Out_ HSTRING *Value) override
        {
            return rt::MakeString(m_ClockName, Value);
        }

        STDMETHODIMP
        ChangeClock(
            _In_ HSTRING Value) override
        {
            try
            {
                return SelectClock(rt::View(Value));
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        GetDateTime(
            _Out_ wf::DateTime *Result) override
        {
            if (!Result)
                return E_POINTER;
            return Guard([&]
            {
                Result->UniversalTime = UtcTicks() - GL_TICKS_TO_1601;
                return S_OK;
            });
        }

        STDMETHODIMP
        SetDateTime(
            _In_ wf::DateTime Value) override
        {
            if (Value.UniversalTime < -GL_TICKS_TO_1601 || Value.UniversalTime > INT64_MAX - GL_TICKS_TO_1601)
                return E_INVALIDARG;
            return Guard([&] { return MoveUtc(Value.UniversalTime + GL_TICKS_TO_1601, 0); });
        }

        STDMETHODIMP
        SetToNow() override
        {
            return Guard([&] { return Now(); });
        }

        STDMETHODIMP
        get_FirstEra(
            _Out_ INT32 *Value) override
        {
            return Number(Value, m_Engine->FirstEra());
        }

        STDMETHODIMP
        get_LastEra(
            _Out_ INT32 *Value) override
        {
            return Number(Value, m_Engine->LastEra());
        }

        STDMETHODIMP
        get_NumberOfEras(
            _Out_ INT32 *Value) override
        {
            return Number(Value, m_Engine->NumberOfEras());
        }

        STDMETHODIMP
        get_Era(
            _Out_ INT32 *Value) override
        {
            return Number(Value, Era());
        }

        STDMETHODIMP
        put_Era(
            _In_ INT32 Value) override
        {
            return Guard([&] { return SetEra(Value); });
        }

        STDMETHODIMP
        AddEras(
            _In_ INT32 Eras) override
        {
            return Guard([&] { return SetEra(Era() + Eras); });
        }

        STDMETHODIMP
        EraAsFullString(
            _Out_ HSTRING *Result) override
        {
            return Text(Result, [&] { return EraName(WholeName); });
        }

        STDMETHODIMP
        EraAsString(
            _In_ INT32 IdealLength,
            _Out_ HSTRING *Result) override
        {
            if (IdealLength < 0)
                return GlOriginate(E_INVALIDARG, L"idealLength");
            return Text(Result, [&] { return EraName(IdealLength); });
        }

        STDMETHODIMP
        get_FirstYearInThisEra(
            _Out_ INT32 *Value) override
        {
            return Number(Value, FirstYear());
        }

        STDMETHODIMP
        get_LastYearInThisEra(
            _Out_ INT32 *Value) override
        {
            return Number(Value, LastYear());
        }

        STDMETHODIMP
        get_NumberOfYearsInThisEra(
            _Out_ INT32 *Value) override
        {
            return Number(Value, LastYear() - FirstYear() + 1);
        }

        STDMETHODIMP
        get_Year(
            _Out_ INT32 *Value) override
        {
            return Number(Value, Year());
        }

        STDMETHODIMP
        put_Year(
            _In_ INT32 Value) override
        {
            return Guard([&] { return SetYear(Value); });
        }

        STDMETHODIMP
        AddYears(
            _In_ INT32 Years) override
        {
            return Guard([&] { return StepYears(Years); });
        }

        STDMETHODIMP
        YearAsString(
            _Out_ HSTRING *Result) override
        {
            return Text(Result, [&] { return Format(Year(), 1); });
        }

        STDMETHODIMP
        YearAsTruncatedString(
            _In_ INT32 RemainingDigits,
            _Out_ HSTRING *Result) override
        {
            if (RemainingDigits <= 0)
                return GlOriginate(E_INVALIDARG, L"remainingDigits");
            return Text(Result, [&] { return TruncatedYear(RemainingDigits); });
        }

        STDMETHODIMP
        YearAsPaddedString(
            _In_ INT32 MinDigits,
            _Out_ HSTRING *Result) override
        {
            return Padded(Result, Year(), MinDigits);
        }

        STDMETHODIMP
        get_FirstMonthInThisYear(
            _Out_ INT32 *Value) override
        {
            return Number(Value, FirstMonth());
        }

        STDMETHODIMP
        get_LastMonthInThisYear(
            _Out_ INT32 *Value) override
        {
            return Number(Value, LastMonth());
        }

        STDMETHODIMP
        get_NumberOfMonthsInThisYear(
            _Out_ INT32 *Value) override
        {
            return Number(Value, LastMonth() - FirstMonth() + 1);
        }

        STDMETHODIMP
        get_Month(
            _Out_ INT32 *Value) override
        {
            return Number(Value, Today().Month);
        }

        STDMETHODIMP
        put_Month(
            _In_ INT32 Value) override
        {
            return Guard([&] { return SetMonth(Value); });
        }

        STDMETHODIMP
        AddMonths(
            _In_ INT32 Months) override
        {
            return Guard([&] { return StepMonths(Months); });
        }

        STDMETHODIMP
        MonthAsFullString(
            _Out_ HSTRING *Result) override
        {
            return Text(Result, [&] { return MonthName(WholeName, true); });
        }

        STDMETHODIMP
        MonthAsString(
            _In_ INT32 IdealLength,
            _Out_ HSTRING *Result) override
        {
            if (IdealLength < 0)
                return GlOriginate(E_INVALIDARG, L"idealLength");
            return Text(Result, [&] { return MonthName(IdealLength, true); });
        }

        STDMETHODIMP
        MonthAsFullSoloString(
            _Out_ HSTRING *Result) override
        {
            return Text(Result, [&] { return MonthName(WholeName, false); });
        }

        STDMETHODIMP
        MonthAsSoloString(
            _In_ INT32 IdealLength,
            _Out_ HSTRING *Result) override
        {
            if (IdealLength < 0)
                return GlOriginate(E_INVALIDARG, L"idealLength");
            return Text(Result, [&] { return MonthName(IdealLength, false); });
        }

        STDMETHODIMP
        MonthAsNumericString(
            _Out_ HSTRING *Result) override
        {
            return Text(Result, [&] { return MonthNumber(1); });
        }

        STDMETHODIMP
        MonthAsPaddedNumericString(
            _In_ INT32 MinDigits,
            _Out_ HSTRING *Result) override
        {
            if (MinDigits <= 0)
                return GlOriginate(E_INVALIDARG, L"minDigits");
            return Text(Result, [&] { return MonthNumber(MinDigits); });
        }

        STDMETHODIMP
        AddWeeks(
            _In_ INT32 Weeks) override
        {
            return Guard([&] { return StepDays(7LL * Weeks); });
        }

        STDMETHODIMP
        get_FirstDayInThisMonth(
            _Out_ INT32 *Value) override
        {
            return Number(Value, FirstDay());
        }

        STDMETHODIMP
        get_LastDayInThisMonth(
            _Out_ INT32 *Value) override
        {
            return Number(Value, LastDay());
        }

        STDMETHODIMP
        get_NumberOfDaysInThisMonth(
            _Out_ INT32 *Value) override
        {
            return Number(Value, LastDay() - FirstDay() + 1);
        }

        STDMETHODIMP
        get_Day(
            _Out_ INT32 *Value) override
        {
            return Number(Value, Today().Day);
        }

        STDMETHODIMP
        put_Day(
            _In_ INT32 Value) override
        {
            return Guard([&] { return SetDay(Value); });
        }

        STDMETHODIMP
        AddDays(
            _In_ INT32 Days) override
        {
            return Guard([&] { return StepDays(Days); });
        }

        STDMETHODIMP
        DayAsString(
            _Out_ HSTRING *Result) override
        {
            return Text(Result, [&] { return Format(Today().Day, 1); });
        }

        STDMETHODIMP
        DayAsPaddedString(
            _In_ INT32 MinDigits,
            _Out_ HSTRING *Result) override
        {
            return Padded(Result, Today().Day, MinDigits);
        }

        STDMETHODIMP
        get_DayOfWeek(
            _Out_ wg::DayOfWeek *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = (wg::DayOfWeek)Weekday();
            return S_OK;
        }

        STDMETHODIMP
        DayOfWeekAsFullString(
            _Out_ HSTRING *Result) override
        {
            return Text(Result, [&] { return WeekdayName(WholeName); });
        }

        STDMETHODIMP
        DayOfWeekAsString(
            _In_ INT32 IdealLength,
            _Out_ HSTRING *Result) override
        {
            if (IdealLength < 0)
                return GlOriginate(E_INVALIDARG, L"idealLength");
            return Text(Result, [&] { return WeekdayName(IdealLength); });
        }

        STDMETHODIMP
        DayOfWeekAsFullSoloString(
            _Out_ HSTRING *Result) override
        {
            return Text(Result, [&] { return WeekdayName(WholeName); });
        }

        STDMETHODIMP
        DayOfWeekAsSoloString(
            _In_ INT32 IdealLength,
            _Out_ HSTRING *Result) override
        {
            if (IdealLength < 0)
                return GlOriginate(E_INVALIDARG, L"idealLength");
            return Text(Result, [&] { return WeekdayName(IdealLength); });
        }

        STDMETHODIMP
        get_FirstPeriodInThisDay(
            _Out_ INT32 *Value) override
        {
            return Number(Value, 1);
        }

        STDMETHODIMP
        get_LastPeriodInThisDay(
            _Out_ INT32 *Value) override
        {
            return Number(Value, 24 / m_Hours);
        }

        STDMETHODIMP
        get_NumberOfPeriodsInThisDay(
            _Out_ INT32 *Value) override
        {
            return Number(Value, 24 / m_Hours);
        }

        STDMETHODIMP
        get_Period(
            _Out_ INT32 *Value) override
        {
            return Number(Value, Period());
        }

        STDMETHODIMP
        put_Period(
            _In_ INT32 Value) override
        {
            if (Value < 1 || Value > 24 / m_Hours)
                return GlOriginate(E_INVALIDARG, L"period");
            return Guard([&]
            {
                INT64 Within = m_Nanos % (m_Hours * NanosPerHour);
                return SetTime((Value - 1) * m_Hours * NanosPerHour + Within, L"period");
            });
        }

        STDMETHODIMP
        AddPeriods(
            _In_ INT32 Periods) override
        {
            if (m_Hours == 24)
                return AddDays(Periods);
            return Guard([&] { return StepLocalTime((INT64)Periods * 12 * NanosPerHour, Periods >= 0); });
        }

        STDMETHODIMP
        PeriodAsFullString(
            _Out_ HSTRING *Result) override
        {
            return Text(Result, [&] { return PeriodName(WholeName); });
        }

        STDMETHODIMP
        PeriodAsString(
            _In_ INT32 IdealLength,
            _Out_ HSTRING *Result) override
        {
            if (IdealLength < 0)
                return GlOriginate(E_INVALIDARG, L"idealLength");
            return Text(Result, [&] { return PeriodName(IdealLength); });
        }

        STDMETHODIMP
        get_FirstHourInThisPeriod(
            _Out_ INT32 *Value) override
        {
            return Number(Value, m_Hours == 12 ? 12 : 0);
        }

        STDMETHODIMP
        get_LastHourInThisPeriod(
            _Out_ INT32 *Value) override
        {
            return Number(Value, m_Hours == 12 ? 11 : 23);
        }

        STDMETHODIMP
        get_NumberOfHoursInThisPeriod(
            _Out_ INT32 *Value) override
        {
            return Number(Value, m_Hours);
        }

        STDMETHODIMP
        get_Hour(
            _Out_ INT32 *Value) override
        {
            return Number(Value, Hour());
        }

        STDMETHODIMP
        put_Hour(
            _In_ INT32 Value) override
        {
            INT64 Hour24;

            if (m_Hours == 12)
            {
                if (Value < 1 || Value > 12)
                    return GlOriginate(E_INVALIDARG, L"hour");
                Hour24 = (Value % 12) + (Period() - 1) * 12;
            }
            else
            {
                if (Value < 0 || Value > 23)
                    return GlOriginate(E_INVALIDARG, L"hour");
                Hour24 = Value;
            }
            return Guard([&] { return SetTime(Hour24 * NanosPerHour + m_Nanos % NanosPerHour, L"hour"); });
        }

        STDMETHODIMP
        AddHours(
            _In_ INT32 Hours) override
        {
            return Guard([&] { return StepElapsed((INT64)Hours * NanosPerHour); });
        }

        STDMETHODIMP
        HourAsString(
            _Out_ HSTRING *Result) override
        {
            return Text(Result, [&] { return Format(Hour(), 1); });
        }

        STDMETHODIMP
        HourAsPaddedString(
            _In_ INT32 MinDigits,
            _Out_ HSTRING *Result) override
        {
            return Padded(Result, Hour(), MinDigits);
        }

        STDMETHODIMP
        get_Minute(
            _Out_ INT32 *Value) override
        {
            return Number(Value, (INT32)((m_Nanos / NanosPerMinute) % 60));
        }

        STDMETHODIMP
        put_Minute(
            _In_ INT32 Value) override
        {
            if (Value < 0 || Value > 59)
                return GlOriginate(E_INVALIDARG, L"minute");
            return Guard([&]
            {
                INT64 Hours = m_Nanos / NanosPerHour;
                return SetTime(Hours * NanosPerHour + Value * NanosPerMinute + m_Nanos % NanosPerMinute, L"minute");
            });
        }

        STDMETHODIMP
        AddMinutes(
            _In_ INT32 Minutes) override
        {
            return Guard([&] { return StepElapsed((INT64)Minutes * NanosPerMinute); });
        }

        STDMETHODIMP
        MinuteAsString(
            _Out_ HSTRING *Result) override
        {
            return Text(Result, [&] { return Format((INT32)((m_Nanos / NanosPerMinute) % 60), 1); });
        }

        STDMETHODIMP
        MinuteAsPaddedString(
            _In_ INT32 MinDigits,
            _Out_ HSTRING *Result) override
        {
            return Padded(Result, (INT32)((m_Nanos / NanosPerMinute) % 60), MinDigits);
        }

        STDMETHODIMP
        get_Second(
            _Out_ INT32 *Value) override
        {
            return Number(Value, (INT32)((m_Nanos / NanosPerSecond) % 60));
        }

        STDMETHODIMP
        put_Second(
            _In_ INT32 Value) override
        {
            if (Value < 0 || Value > 59)
                return GlOriginate(E_INVALIDARG, L"second");
            return Guard([&]
            {
                INT64 Minutes = m_Nanos / NanosPerMinute;
                return SetTime(Minutes * NanosPerMinute + Value * NanosPerSecond + m_Nanos % NanosPerSecond, L"second");
            });
        }

        STDMETHODIMP
        AddSeconds(
            _In_ INT32 Seconds) override
        {
            return Guard([&] { return StepElapsed((INT64)Seconds * NanosPerSecond); });
        }

        STDMETHODIMP
        SecondAsString(
            _Out_ HSTRING *Result) override
        {
            return Text(Result, [&] { return Format((INT32)((m_Nanos / NanosPerSecond) % 60), 1); });
        }

        STDMETHODIMP
        SecondAsPaddedString(
            _In_ INT32 MinDigits,
            _Out_ HSTRING *Result) override
        {
            return Padded(Result, (INT32)((m_Nanos / NanosPerSecond) % 60), MinDigits);
        }

        STDMETHODIMP
        get_Nanosecond(
            _Out_ INT32 *Value) override
        {
            return Number(Value, (INT32)(m_Nanos % NanosPerSecond));
        }

        STDMETHODIMP
        put_Nanosecond(
            _In_ INT32 Value) override
        {
            if (Value < 0 || Value >= NanosPerSecond)
                return GlOriginate(E_INVALIDARG, L"nanosecond");
            return Guard([&] { return SetTime(m_Nanos - m_Nanos % NanosPerSecond + Value, L"nanosecond"); });
        }

        STDMETHODIMP
        AddNanoseconds(
            _In_ INT32 Nanoseconds) override
        {
            return Guard([&] { return StepElapsed(Nanoseconds); });
        }

        STDMETHODIMP
        NanosecondAsString(
            _Out_ HSTRING *Result) override
        {
            return Text(Result, [&] { return Format((INT32)(m_Nanos % NanosPerSecond), 1); });
        }

        STDMETHODIMP
        NanosecondAsPaddedString(
            _In_ INT32 MinDigits,
            _Out_ HSTRING *Result) override
        {
            return Padded(Result, (INT32)(m_Nanos % NanosPerSecond), MinDigits);
        }

        STDMETHODIMP
        Compare(
            _In_ wg::ICalendar *Other,
            _Out_ INT32 *Result) override
        {
            wf::DateTime Mine;
            wf::DateTime Theirs;
            INT32 MyNanos = 0;
            INT32 TheirNanos = 0;
            HRESULT Status;

            if (!Other || !Result)
                return E_POINTER;
            Status = GetDateTime(&Mine);
            if (SUCCEEDED(Status))
                Status = Other->GetDateTime(&Theirs);
            if (SUCCEEDED(Status))
                Status = get_Nanosecond(&MyNanos);
            if (SUCCEEDED(Status))
                Status = Other->get_Nanosecond(&TheirNanos);
            if (FAILED(Status))
                return Status;
            if (Mine.UniversalTime != Theirs.UniversalTime)
                *Result = Mine.UniversalTime < Theirs.UniversalTime ? -1 : 1;
            else
                *Result = MyNanos == TheirNanos ? 0 : (MyNanos < TheirNanos ? -1 : 1);
            return S_OK;
        }

        STDMETHODIMP
        CompareDateTime(
            _In_ wf::DateTime Other,
            _Out_ INT32 *Result) override
        {
            wf::DateTime Mine;
            HRESULT Status;

            if (!Result)
                return E_POINTER;
            Status = GetDateTime(&Mine);
            if (FAILED(Status))
                return Status;
            if (Mine.UniversalTime != Other.UniversalTime)
                *Result = Mine.UniversalTime < Other.UniversalTime ? -1 : 1;
            else
                *Result = (m_Nanos % 100) != 0 ? 1 : 0;
            return S_OK;
        }

        STDMETHODIMP
        CopyTo(
            _In_ wg::ICalendar *Other) override
        {
            rt::ComPtr<ICalendarSelf> Self;

            if (!Other)
                return E_POINTER;
            if (FAILED(Other->QueryInterface(__uuidof(ICalendarSelf), Self.PutVoid())))
                return E_FAIL;
            if (static_cast<wg::ICalendar *>(this) == Other)
                return S_OK;
            try
            {
                CopyInto(*static_cast<Calendar *>(Other));
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        STDMETHODIMP
        get_FirstMinuteInThisHour(
            _Out_ INT32 *Value) override
        {
            return Number(Value, 0);
        }

        STDMETHODIMP
        get_LastMinuteInThisHour(
            _Out_ INT32 *Value) override
        {
            return Number(Value, 59);
        }

        STDMETHODIMP
        get_NumberOfMinutesInThisHour(
            _Out_ INT32 *Value) override
        {
            return Number(Value, 60);
        }

        STDMETHODIMP
        get_FirstSecondInThisMinute(
            _Out_ INT32 *Value) override
        {
            return Number(Value, 0);
        }

        STDMETHODIMP
        get_LastSecondInThisMinute(
            _Out_ INT32 *Value) override
        {
            return Number(Value, 59);
        }

        STDMETHODIMP
        get_NumberOfSecondsInThisMinute(
            _Out_ INT32 *Value) override
        {
            return Number(Value, 60);
        }

        STDMETHODIMP
        get_ResolvedLanguage(
            _Out_ HSTRING *Value) override
        {
            return Text(Value, [&]
            {
                std::wstring Numerals;
                {
                    std::lock_guard Hold(m_Numerals->Lock);
                    Numerals = m_Numerals->Hebrew ? std::wstring(L"Hebr") : GlNumeralName(m_Numerals->Digits);
                }
                return GlResolvedLanguage(m_Locale, m_CalId, Numerals);
            });
        }

        STDMETHODIMP
        get_IsDaylightSavingTime(
            _Out_ boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            return Guard([&]
            {
                bool Daylight = false;
                GlLocalFromUtc(*m_Zone, UtcTicks(), &Daylight);
                *Value = Daylight;
                return S_OK;
            });
        }

        /* ITimeZoneOnCalendar */
        STDMETHODIMP
        GetTimeZone(
            _Out_ HSTRING *Value) override
        {
            return rt::MakeString(m_Zone->Id, Value);
        }

        STDMETHODIMP
        ChangeTimeZone(
            _In_ HSTRING TimeZoneId) override
        {
            std::wstring_view Id = rt::View(TimeZoneId);

            if (rt::HasEmbeddedNull(TimeZoneId))
                return GlOriginate(E_INVALIDARG, L"timeZoneId");
            return Guard([&]
            {
                INT64 Utc = UtcTicks();
                INT64 Rest = m_Nanos % 100;
                HRESULT Status = LoadZone(&Id);

                if (FAILED(Status))
                    return Status;
                return MoveUtc(Utc, Rest);
            });
        }

        STDMETHODIMP
        TimeZoneAsFullString(
            _Out_ HSTRING *Result) override
        {
            return Text(Result, [&] { return ZoneName(); });
        }

        STDMETHODIMP
        TimeZoneAsString(
            _In_ INT32 IdealLength,
            _Out_ HSTRING *Result) override
        {
            if (IdealLength < 0)
                return GlOriginate(E_INVALIDARG, L"idealLength");
            return Text(Result, [&] { return ZoneName(); });
        }

        /* Locale data the date formatter shares with its calendar */
        const GL_LOCALE &Locale() const { return m_Locale; }
        CALID CalendarId() const { return m_CalId; }

    private:
        template <class Action>
        static
        HRESULT
        Guard(
            _In_ Action Run) noexcept
        {
            try
            {
                return Run();
            }
            catch (HRESULT Status)
            {
                return Status;
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

        template <class Producer>
        static
        HRESULT
        Text(
            _Out_ HSTRING *Out,
            _In_ Producer Build) noexcept
        {
            if (!Out)
                return E_POINTER;
            *Out = nullptr;
            return Guard([&] { return rt::MakeString(Build(), Out); });
        }

        static
        HRESULT
        Number(
            _Out_ INT32 *Out,
            _In_ INT32 Value)
        {
            if (!Out)
                return E_POINTER;
            *Out = Value;
            return S_OK;
        }

        HRESULT
        Padded(
            _Out_ HSTRING *Out,
            _In_ INT32 Value,
            _In_ INT32 MinDigits)
        {
            if (MinDigits <= 0)
                return GlOriginate(E_INVALIDARG, L"minDigits");
            return Text(Out, [&] { return Format(Value, MinDigits); });
        }

        std::wstring
        Format(
            _In_ INT32 Value,
            _In_ INT32 MinDigits)
        {
            std::lock_guard Hold(m_Numerals->Lock);

            if (m_Numerals->Hebrew)
                return GlHebrewNumber(Value);
            if (Value < 0)
                return std::wstring();
            return GlFormatInteger((UINT64)Value, MinDigits, m_Numerals->Digits);
        }

        HRESULT
        LoadZone(
            _In_opt_ const std::wstring_view *Id)
        {
            auto Zone = std::make_shared<GL_ZONE>();
            HRESULT Status = Id ? GlFindZone(*Id, *Zone) : GlDefaultZone(*Zone);

            if (Status == E_INVALIDARG)
                return GlOriginate(E_INVALIDARG, L"timeZoneId");
            if (FAILED(Status))
                return Status;
            m_Zone = std::move(Zone);
            return S_OK;
        }

        HRESULT
        SelectCalendar(
            _In_ std::wstring_view Name,
            _In_ bool Relocate)
        {
            CALID Id = GlCalendarFromName(Name);
            std::unique_ptr<Engine> Next;
            GL_LOCALE Locale;
            HRESULT Status;

            if (Id == (CALID)-1)
                return GlOriginate(E_INVALIDARG, L"calendar");
            Next = MakeEngine(Id);
            if (!Next)
                return GlOriginate(E_INVALIDARG, L"calendar");
            if (m_Ready && (m_Fixed < Next->MinFixed() || m_Fixed > Next->MaxFixed()))
                return E_INVALIDARG;
            if (Relocate)
            {
                Status = GlBestCalendarLocale(m_Languages, Id, Locale);
                if (FAILED(Status))
                    return Status;
                m_Locale = std::move(Locale);
            }
            m_Engine = std::move(Next);
            m_CalId = Id;
            m_CalendarName = Name;
            return S_OK;
        }

        HRESULT
        SelectClock(
            _In_ std::wstring_view Name)
        {
            if (Name == L"24HourClock")
            {
                m_Hours = 24;
                m_Am.clear();
                m_Pm.clear();
            }
            else if (Name == L"12HourClock")
            {
                m_Hours = 12;
                m_Am = GlLocaleString(m_Locale.Nls, LOCALE_S1159);
                m_Pm = GlLocaleString(m_Locale.Nls, LOCALE_S2359);
            }
            else
            {
                return GlOriginate(E_INVALIDARG, L"clock");
            }
            m_ClockName = Name;
            return S_OK;
        }

        /* Numerals of the date formatter, then the time */
        HRESULT
        InitializeState()
        {
            GL_LOCALE Formatting;
            std::wstring Numbering = GlUnicodeKeyword(m_Locale.Language, L"nu");

            if (SUCCEEDED(GlBestLocale(m_Languages, Formatting)))
                m_Numerals->Digits = GlLocaleDigits(Formatting);
            if (GlEqualNoCase(Numbering, L"hebr"))
                m_Numerals->Hebrew = true;
            else if (Numbering.empty() && m_CalId == CAL_HEBREW && (m_Locale.Nls == L"he" || m_Locale.Nls == L"he-IL"))
                m_Numerals->Hebrew = true;
            return Now();
        }

        HRESULT
        Now()
        {
            FILETIME Time;
            ULARGE_INTEGER Value;

            GetSystemTimePreciseAsFileTime(&Time);
            Value.LowPart = Time.dwLowDateTime;
            Value.HighPart = Time.dwHighDateTime;
            if ((INT64)Value.QuadPart < 0)
                return E_BOUNDS;
            return MoveUtc((INT64)Value.QuadPart + GL_TICKS_TO_1601, 0);
        }

        /* UTC ticks since 0001-01-01 of the current local time */
        INT64
        UtcTicks() const
        {
            return GlUtcFromLocal(*m_Zone, m_Fixed * GL_TICKS_PER_DAY + m_Nanos / 100, true, m_Second);
        }

        /* Lands on a UTC instant, Rest being the nanoseconds below one tick */
        HRESULT
        MoveUtc(
            _In_ INT64 Utc,
            _In_ INT64 Rest)
        {
            INT64 Local = GlLocalFromUtc(*m_Zone, Utc, nullptr);
            INT64 Fixed = Local >= 0 ? Local / GL_TICKS_PER_DAY : -1;

            if (Fixed < m_Engine->MinFixed() || Fixed > m_Engine->MaxFixed())
                return E_INVALIDARG;
            m_Fixed = Fixed;
            m_Nanos = (Local - Fixed * GL_TICKS_PER_DAY) * 100 + Rest;
            m_Second = GlUtcFromLocal(*m_Zone, Local, true, false) != Utc;
            m_Ready = true;
            return S_OK;
        }

        /* Lands on a local wall time; skipped and repeated times resolve by direction */
        HRESULT
        MoveLocal(
            _In_ INT64 Fixed,
            _In_ INT64 Nanos,
            _In_ bool Forward,
            _In_ bool Second)
        {
            if (Fixed < m_Engine->MinFixed() || Fixed > m_Engine->MaxFixed())
                return E_INVALIDARG;
            return MoveUtc(GlUtcFromLocal(*m_Zone, Fixed * GL_TICKS_PER_DAY + Nanos / 100, Forward, Second), Nanos % 100);
        }

        HRESULT
        SetTime(
            _In_ INT64 Nanos,
            _In_ PCWSTR Name)
        {
            INT64 OldFixed = m_Fixed;
            INT64 OldNanos = m_Nanos;
            bool OldSecond = m_Second;
            HRESULT Status = MoveLocal(m_Fixed, Nanos, true, m_Second);

            if (FAILED(Status))
            {
                m_Fixed = OldFixed;
                m_Nanos = OldNanos;
                m_Second = OldSecond;
                return GlOriginate(E_INVALIDARG, Name);
            }
            return S_OK;
        }

        HRESULT
        StepElapsed(
            _In_ INT64 Nanos)
        {
            INT64 Total = UtcTicks() * 100 + m_Nanos % 100 + Nanos;

            if (Total < 0)
                return E_INVALIDARG;
            return MoveUtc(Total / 100, Total % 100);
        }

        HRESULT
        StepLocalTime(
            _In_ INT64 Nanos,
            _In_ bool Forward)
        {
            INT64 Total = m_Nanos + Nanos;
            INT64 Days = Total / NanosPerDay;

            Total %= NanosPerDay;
            if (Total < 0)
            {
                Total += NanosPerDay;
                Days--;
            }
            return MoveLocal(m_Fixed + Days, Total, Forward, !Forward);
        }

        HRESULT
        StepDays(
            _In_ INT64 Days)
        {
            return MoveLocal(m_Fixed + Days, m_Nanos, Days >= 0, Days <= 0);
        }

        YMD Today() const { return m_Engine->Split(m_Fixed); }
        INT32 Era() const { return m_Engine->EraOf(m_Fixed); }
        INT32 Year() const { return m_Engine->ShownYear(Era(), Today()); }
        INT32 Weekday() const { return (INT32)((m_Fixed + 1) % 7); }
        INT32 Period() const { return (INT32)((m_Nanos / (m_Hours * NanosPerHour)) % (24 / m_Hours)) + 1; }

        INT32
        Hour() const
        {
            INT32 Value = (INT32)((m_Nanos / NanosPerHour) % m_Hours);

            return (m_Hours == 12 && Value == 0) ? 12 : Value;
        }

        INT32
        FirstYear() const
        {
            INT32 Current = Era();
            return m_Engine->ShownYear(Current, m_Engine->Split(m_Engine->Lower(Current)));
        }

        INT32
        LastYear() const
        {
            INT32 Current = Era();
            return m_Engine->ShownYear(Current, m_Engine->Split(m_Engine->Upper(Current)));
        }

        INT32
        FirstMonth() const
        {
            YMD Low = m_Engine->Split(m_Engine->Lower(Era()));
            return Low.Year == Today().Year ? Low.Month : 1;
        }

        INT32
        LastMonth() const
        {
            YMD Date = Today();
            YMD High = m_Engine->Split(m_Engine->Upper(Era()));
            return High.Year == Date.Year ? High.Month : m_Engine->MonthsIn(Date.Year);
        }

        INT32
        FirstDay() const
        {
            YMD Date = Today();
            YMD Low = m_Engine->Split(m_Engine->Lower(Era()));
            return (Low.Year == Date.Year && Low.Month == Date.Month) ? Low.Day : 1;
        }

        INT32
        LastDay() const
        {
            YMD Date = Today();
            YMD High = m_Engine->Split(m_Engine->Upper(Era()));
            return (High.Year == Date.Year && High.Month == Date.Month) ? High.Day : m_Engine->DaysIn(Date.Year, Date.Month);
        }

        /* Clamps a date into its month and the era, then moves there */
        HRESULT
        MoveToDate(
            _In_ YMD Date,
            _In_ INT32 InEra,
            _In_ bool Forward)
        {
            Date.Month = std::clamp(Date.Month, 1, m_Engine->MonthsIn(Date.Year));
            Date.Day = std::clamp(Date.Day, 1, m_Engine->DaysIn(Date.Year, Date.Month));
            INT64 Fixed = std::clamp(m_Engine->Join(Date), m_Engine->Lower(InEra), m_Engine->Upper(InEra));
            return MoveLocal(Fixed, m_Nanos, Forward, !Forward);
        }

        HRESULT
        SetEra(
            _In_ INT32 Value)
        {
            YMD Date = Today();
            INT32 Current = Era();

            if (Value < m_Engine->FirstEra() || Value > m_Engine->LastEra())
                return GlOriginate(E_INVALIDARG, L"era");
            if (Value == Current)
                return S_OK;
            Date.Year = m_Engine->InnerYear(Value, m_Engine->ShownYear(Current, Date), Date.Month);
            return MoveToDate(Date, Value, Value > Current);
        }

        HRESULT
        SetYear(
            _In_ INT32 Value)
        {
            YMD Date = Today();
            INT32 Current = Era();

            if (Value < FirstYear() || Value > LastYear())
                return GlOriginate(E_INVALIDARG, L"year");
            Date.Year = m_Engine->InnerYear(Current, Value, Date.Month);
            return MoveToDate(Date, Current, true);
        }

        HRESULT
        SetMonth(
            _In_ INT32 Value)
        {
            YMD Date = Today();

            if (Value < FirstMonth() || Value > LastMonth())
                return GlOriginate(E_INVALIDARG, L"month");
            Date.Month = Value;
            return MoveToDate(Date, Era(), true);
        }

        HRESULT
        SetDay(
            _In_ INT32 Value)
        {
            YMD Date = Today();
            INT64 OldFixed = m_Fixed;
            INT64 OldNanos = m_Nanos;
            bool OldSecond = m_Second;
            INT64 Target;
            HRESULT Status;

            if (Value < FirstDay() || Value > LastDay())
                return GlOriginate(E_INVALIDARG, L"day");
            Date.Day = Value;
            Target = m_Engine->Join(Date);
            Status = MoveLocal(Target, m_Nanos, true, m_Second);
            if (FAILED(Status) || m_Fixed != Target)
            {
                m_Fixed = OldFixed;
                m_Nanos = OldNanos;
                m_Second = OldSecond;
                return GlOriginate(E_INVALIDARG, L"day");
            }
            return S_OK;
        }

        HRESULT
        StepYears(
            _In_ INT32 Years)
        {
            YMD Date = Today();
            INT64 Year = (INT64)Date.Year + Years;

            if (Year < m_Engine->Split(m_Engine->MinFixed()).Year || Year > m_Engine->Split(m_Engine->MaxFixed()).Year)
                return GlOriginate(E_INVALIDARG, L"years");
            Date.Year = (INT32)Year;
            Date.Month = std::min(Date.Month, m_Engine->MonthsIn(Date.Year));
            Date.Day = std::min(Date.Day, m_Engine->DaysIn(Date.Year, Date.Month));
            INT64 Fixed = m_Engine->Join(Date);
            if (Fixed < m_Engine->MinFixed() || Fixed > m_Engine->MaxFixed())
                return GlOriginate(E_INVALIDARG, L"years");
            return MoveLocal(Fixed, m_Nanos, Years >= 0, Years <= 0);
        }

        HRESULT
        StepMonths(
            _In_ INT32 Months)
        {
            YMD Date = Today();
            INT32 Lowest = m_Engine->Split(m_Engine->MinFixed()).Year;
            INT32 Highest = m_Engine->Split(m_Engine->MaxFixed()).Year;
            INT64 Left = Months;

            while (Left > 0)
            {
                INT32 Remaining = m_Engine->MonthsIn(Date.Year) - Date.Month;
                if (Left <= Remaining)
                {
                    Date.Month += (INT32)Left;
                    break;
                }
                Left -= Remaining + 1;
                if (++Date.Year > Highest)
                    return GlOriginate(E_INVALIDARG, L"months");
                Date.Month = 1;
            }
            while (Left < 0)
            {
                if (-Left < Date.Month)
                {
                    Date.Month += (INT32)Left;
                    break;
                }
                Left += Date.Month;
                if (--Date.Year < Lowest)
                    return GlOriginate(E_INVALIDARG, L"months");
                Date.Month = m_Engine->MonthsIn(Date.Year);
            }
            Date.Day = std::min(Date.Day, m_Engine->DaysIn(Date.Year, Date.Month));
            INT64 Fixed = m_Engine->Join(Date);
            if (Fixed < m_Engine->MinFixed() || Fixed > m_Engine->MaxFixed())
                return GlOriginate(E_INVALIDARG, L"months");
            return MoveLocal(Fixed, m_Nanos, Months >= 0, Months <= 0);
        }

        /* The first value of a calendar string, E_FAIL when the locale has none */
        std::wstring
        Lookup(
            _In_ CALTYPE Type)
        {
            GL_STRINGS Values = GlCalendarValues(m_Locale.Nls, m_CalId, Type);

            if (Values.empty() && (Type & CAL_RETURN_GENITIVE_NAMES))
                Values = GlCalendarValues(m_Locale.Nls, m_CalId, Type & ~CAL_RETURN_GENITIVE_NAMES);
            if (Values.empty())
                throw E_FAIL;
            return Values[0];
        }

        /* A month after a Chinese leap month shows the number before it, the leap month itself with an asterisk */
        std::wstring
        MonthNumber(
            _In_ INT32 MinDigits)
        {
            YMD Date = Today();
            INT32 Leap = m_Engine->LeapMonth(Date.Year);

            if (Leap == 0 || Date.Month <= Leap)
                return Format(Date.Month, MinDigits);
            if (Date.Month - 1 == Leap)
                return Format(Leap, MinDigits) + L"*";
            return Format(Date.Month - 1, MinDigits);
        }

        std::wstring
        MonthName(
            _In_ INT32 Ideal,
            _In_ bool Genitive)
        {
            YMD Date = Today();
            INT32 Index = Date.Month;
            CALTYPE Flag = Genitive ? CAL_RETURN_GENITIVE_NAMES : 0;
            std::wstring Full;

            if (m_CalId == CAL_HEBREW)
            {
                bool Leap = m_Engine->IsLeap(Date.Year);
                if (Leap && Date.Month == 6)
                    return L"אדר א";
                if (!Leap && Date.Month >= 7)
                    Index = Date.Month + 1;
            }
            if (Genitive && m_Locale.Nls.size() >= 3 && _wcsnicmp(m_Locale.Nls.c_str(), L"zh-", 3) == 0)
                return Format(Date.Month, 1) + L"月";

            if (Ideal == 0)
                return Lookup((CAL_SABBREVMONTHNAME1 + Index - 1) | Flag);
            Full = Lookup((CAL_SMONTHNAME1 + Index - 1) | Flag);
            if ((size_t)Ideal >= Full.size())
                return Full;
            return Closest(Ideal, Full, Lookup((CAL_SABBREVMONTHNAME1 + Index - 1) | Flag));
        }

        std::wstring
        WeekdayName(
            _In_ INT32 Ideal)
        {
            INT32 Index = Weekday() == 0 ? 7 : Weekday();
            std::wstring Full;
            std::wstring Short;
            std::wstring Abbreviated;

            if (Ideal == 0)
                return Lookup(CAL_SABBREVDAYNAME1 + Index - 1);
            Full = Lookup(CAL_SDAYNAME1 + Index - 1);
            Short = Lookup(CAL_SSHORTESTDAYNAME1 + Index - 1);
            if ((size_t)Ideal >= Full.size())
                return Full;
            Abbreviated = Lookup(CAL_SABBREVDAYNAME1 + Index - 1);

            INT64 FullDistance = Distance(Ideal, Full.size());
            INT64 AbbreviatedDistance = Distance(Ideal, Abbreviated.size());
            INT64 ShortDistance = Distance(Ideal, Short.size());
            if (FullDistance < AbbreviatedDistance)
                return Full;
            if (ShortDistance <= AbbreviatedDistance)
                return Short;
            return Abbreviated;
        }

        std::wstring
        EraName(
            _In_ INT32 Ideal)
        {
            std::wstring Full;
            std::wstring Short;

            if (m_CalId == CAL_JAPAN)
            {
                const JAPANESE_ERA &Info = static_cast<const JapaneseEngine *>(m_Engine.get())->Era(Era());
                Full = Info.Name;
                Short = Info.Abbreviation;
            }
            else
            {
                Full = Lookup(CAL_SERASTRING);
            }
            if (Ideal == 0 || (size_t)Ideal >= Full.size())
                return Full;
            if (m_CalId != CAL_JAPAN)
                Short = Lookup(CAL_SABBREVERASTRING);
            return Closest(Ideal, Full, Short);
        }

        std::wstring
        PeriodName(
            _In_ INT32 Ideal) const
        {
            std::wstring Name;

            if (m_Hours == 24)
                return Name;
            if (Period() == 1)
                Name = m_Am;
            else
                Name = (m_Am == m_Pm) ? m_Pm + L"." : m_Pm;

            WCHAR AmFirst = m_Am.empty() ? L'\0' : m_Am[0];
            WCHAR PmFirst = m_Pm.empty() ? L'\0' : m_Pm[0];
            if (Ideal == 1 && AmFirst != PmFirst)
                return std::wstring(1, Name.empty() ? L'\0' : Name[0]);
            return Name;
        }

        std::wstring
        TruncatedYear(
            _In_ INT32 Remaining)
        {
            INT32 Value = Year();
            INT32 Digits = Remaining;

            for (; Digits <= 9; Digits++)
            {
                INT64 Scale = 1;
                for (INT32 Index = 0; Index < Digits; Index++)
                    Scale *= 10;
                if (Value % Scale == Value)
                    break;
                std::wstring Text = Format((INT32)(Value % Scale), Digits);
                if (!Text.empty())
                    return Text;
            }
            return Format(Value, std::min(Digits, 9));
        }

        std::wstring
        ZoneName()
        {
            bool Daylight = false;

            GlLocalFromUtc(*m_Zone, UtcTicks(), &Daylight);
            return Daylight ? m_Zone->Info.DaylightName : m_Zone->Info.StandardName;
        }

        VOID
        CopyInto(
            _Inout_ Calendar &Target) const
        {
            Target.m_Languages = m_Languages;
            Target.m_Locale = m_Locale;
            Target.m_CalId = m_CalId;
            Target.m_CalendarName = m_CalendarName;
            Target.m_ClockName = m_ClockName;
            Target.m_Hours = m_Hours;
            Target.m_Am = m_Am;
            Target.m_Pm = m_Pm;
            Target.m_Engine = MakeEngine(m_CalId);
            Target.m_Fixed = m_Fixed;
            Target.m_Nanos = m_Nanos;
            Target.m_Second = m_Second;
            Target.m_Zone = m_Zone;
            Target.m_Numerals = m_Numerals;
            Target.m_Ready = m_Ready;
        }

        GL_STRINGS m_Languages;
        GL_LOCALE m_Locale;
        CALID m_CalId = CAL_GREGORIAN;
        std::wstring m_CalendarName;
        std::wstring m_ClockName;
        INT32 m_Hours = 24;
        std::wstring m_Am;
        std::wstring m_Pm;
        std::unique_ptr<Engine> m_Engine = std::make_unique<GregorianEngine>(0, 0);
        INT64 m_Fixed = 0;
        INT64 m_Nanos = 0;
        bool m_Second = false;
        bool m_Ready = false;
        std::shared_ptr<GL_ZONE> m_Zone;
        std::shared_ptr<NUMERALS> m_Numerals;
    };

    HRESULT
    ReadArguments(
        _In_opt_ wfc::IIterable<HSTRING> *Languages,
        _Out_ GL_STRINGS &List)
    {
        if (!Languages)
            return GlOriginate(E_POINTER, L"languages");
        return GlReadLanguages(Languages, List);
    }

    class CalendarFactory final : public rt::ActivationFactory<CalendarFactory, wg::ICalendarFactory, wg::ICalendarFactory2>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Globalization.Calendar"; }

        STDMETHODIMP
        ActivateInstance(
            _Outptr_ IInspectable **Instance) override
        {
            rt::ComPtr<Calendar> Created;
            HRESULT Status;

            if (!Instance)
                return E_POINTER;
            *Instance = nullptr;
            Created = rt::Make<Calendar>();
            if (!Created)
                return E_OUTOFMEMORY;
            try
            {
                Status = Created->InitializeDefault(GlUserLanguages());
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            if (FAILED(Status))
                return Status;
            *Instance = Created->Identity();
            Created.Detach();
            return S_OK;
        }

        STDMETHODIMP
        CreateCalendarDefaultCalendarAndClock(
            _In_ wfc::IIterable<HSTRING> *Languages,
            _Outptr_ wg::ICalendar **Result) override
        {
            rt::ComPtr<Calendar> Created;
            GL_STRINGS List;
            HRESULT Status;

            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            Status = ReadArguments(Languages, List);
            if (FAILED(Status))
                return Status;
            Created = rt::Make<Calendar>();
            if (!Created)
                return E_OUTOFMEMORY;
            try
            {
                Status = Created->InitializeDefault(std::move(List));
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            if (FAILED(Status))
                return Status;
            *Result = static_cast<wg::ICalendar *>(Created.Detach());
            return S_OK;
        }

        STDMETHODIMP
        CreateCalendar(
            _In_ wfc::IIterable<HSTRING> *Languages,
            _In_ HSTRING CalendarName,
            _In_ HSTRING Clock,
            _Outptr_ wg::ICalendar **Result) override
        {
            return Create(Languages, CalendarName, Clock, nullptr, Result);
        }

        STDMETHODIMP
        CreateCalendarWithTimeZone(
            _In_ wfc::IIterable<HSTRING> *Languages,
            _In_ HSTRING CalendarName,
            _In_ HSTRING Clock,
            _In_ HSTRING TimeZoneId,
            _Outptr_ wg::ICalendar **Result) override
        {
            if (rt::HasEmbeddedNull(TimeZoneId))
                return GlOriginate(E_INVALIDARG, L"timeZoneId");
            return Create(Languages, CalendarName, Clock, &TimeZoneId, Result);
        }

    private:
        static
        HRESULT
        Create(
            _In_ wfc::IIterable<HSTRING> *Languages,
            _In_ HSTRING CalendarName,
            _In_ HSTRING Clock,
            _In_opt_ const HSTRING *TimeZoneId,
            _Outptr_ wg::ICalendar **Result)
        {
            rt::ComPtr<Calendar> Created;
            GL_STRINGS List;
            HRESULT Status;

            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            Status = ReadArguments(Languages, List);
            if (FAILED(Status))
                return Status;
            Created = rt::Make<Calendar>();
            if (!Created)
                return E_OUTOFMEMORY;
            try
            {
                std::wstring_view Zone = TimeZoneId ? rt::View(*TimeZoneId) : std::wstring_view();
                Status = Created->Initialize(std::move(List), rt::View(CalendarName), rt::View(Clock), TimeZoneId ? &Zone : nullptr);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            if (FAILED(Status))
                return Status;
            *Result = static_cast<wg::ICalendar *>(Created.Detach());
            return S_OK;
        }
    };
}

HRESULT
GlCreateCalendarFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<CalendarFactory>(Factory);
}

HRESULT
GlCreateCalendar(
    _In_ const GL_STRINGS &Languages,
    _In_opt_ PCWSTR CalendarName,
    _In_opt_ PCWSTR Clock,
    _Outptr_ wg::ICalendar **Result) noexcept
{
    rt::ComPtr<Calendar> Created = rt::Make<Calendar>();
    HRESULT Status;

    if (!Result)
        return E_POINTER;
    *Result = nullptr;
    if (!Created)
        return E_OUTOFMEMORY;
    try
    {
        Status = Created->InitializeDefault(Languages);
        if (SUCCEEDED(Status) && CalendarName)
            Status = Created->ChangeCalendarSystem(rt::StringReference(CalendarName).Get());
        if (SUCCEEDED(Status) && Clock)
            Status = Created->ChangeClock(rt::StringReference(Clock).Get());
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
    if (FAILED(Status))
        return Status;
    *Result = static_cast<wg::ICalendar *>(Created.Detach());
    return S_OK;
}
