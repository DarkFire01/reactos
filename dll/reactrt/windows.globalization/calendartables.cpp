/*
 * PROJECT:     ReactOS Windows.Globalization
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Astronomical and tabular calendar data shared by the calendar engines
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.globalization.hpp"
#include "calendartables.hpp"

#include <algorithm>
#include <array>
#include <cmath>

/* First new moon of the table, 1900-12-22 */
#define GL_FIRST_NEW_MOON 693950
#define GL_NEW_MOON_COUNT 2489

/* One bit per lunation, set when it lasts 30 days rather than 29 */
constexpr BYTE GlLunationBits[] =
{
    0x4A, 0x5D, 0xA9, 0x2B, 0xD9, 0x25, 0xDB, 0x54, 0xAB, 0xAA, 0x56, 0x59, 0x2B, 0x75, 0xA5, 0xAE,
    0x64, 0x97, 0xEC, 0x92, 0xAE, 0xD2, 0x56, 0x59, 0xAB, 0xB4, 0x95, 0xDA, 0x92, 0x5D, 0xD2, 0x4B,
    0xBA, 0x49, 0x5B, 0xA9, 0xAD, 0xD4, 0x56, 0x6A, 0x4B, 0x75, 0x49, 0x2F, 0xE9, 0x26, 0x6D, 0xA5,
    0xAE, 0xD4, 0x56, 0x6A, 0x2D, 0xB5, 0x25, 0xBB, 0xA4, 0x9B, 0xB4, 0x93, 0xBA, 0x52, 0x5B, 0xAA,
    0x55, 0xD5, 0xAA, 0x6A, 0x93, 0x6E, 0xD2, 0x4E, 0xEA, 0x4A, 0x6D, 0xA9, 0x36, 0xD5, 0xAA, 0xAA,
    0x55, 0xB6, 0x4A, 0x5B, 0xA9, 0x2B, 0x75, 0xA5, 0xBA, 0x54, 0xAB, 0xAA, 0x55, 0xD5, 0x2A, 0x6D,
    0xA5, 0xAE, 0xD4, 0x95, 0xEC, 0x92, 0x6D, 0xAA, 0x56, 0x55, 0xAB, 0xB4, 0x95, 0xBA, 0x52, 0x5B,
    0xB2, 0x4B, 0x76, 0x49, 0x57, 0x69, 0xAB, 0xB4, 0x55, 0xDA, 0x4A, 0x6D, 0xC9, 0x2E, 0xE9, 0x25,
    0xDD, 0xA4, 0xAD, 0xD4, 0x56, 0x6A, 0x4B, 0xB5, 0xA5, 0xBA, 0xA4, 0x97, 0x74, 0x93, 0xB6, 0x52,
    0x57, 0x6A, 0x4D, 0xB5, 0xA6, 0xDA, 0x92, 0x6D, 0xD2, 0x4D, 0xDA, 0x4A, 0x5D, 0xA9, 0x2D, 0xD5,
    0xAA, 0x6A, 0x55, 0xB5, 0x49, 0x37, 0x69, 0x27, 0x75, 0xA5, 0xB6, 0x54, 0xAB, 0xAA, 0x55, 0xD5,
    0x2A, 0x5D, 0xA5, 0xAD, 0xD4, 0x95, 0xBA, 0x92, 0x5D, 0xAA, 0x55, 0xD5, 0xAA, 0x6C, 0x95, 0xB6,
    0x52, 0x57, 0x72, 0x4B, 0x76, 0xC9, 0x56, 0x59, 0xAB, 0xAC, 0x55, 0xDA, 0x4A, 0x5D, 0xA9, 0x2D,
    0xD9, 0x25, 0xBD, 0xA4, 0xAB, 0xB4, 0x55, 0x5A, 0x4B, 0x6D, 0xA5, 0xB6, 0x64, 0x97, 0xF4, 0x92,
    0xAE, 0xD2, 0x56, 0x6A, 0x4B, 0xB5, 0xA5, 0xDA, 0x92, 0x5D, 0xD2, 0x4B, 0xBA, 0x49, 0x5B, 0xA9,
    0x2B, 0xB5, 0xA6, 0x6A, 0x53, 0x75, 0x49, 0x37, 0xE9, 0x26, 0x6D, 0xA5, 0xAE, 0xD4, 0x96, 0x6A,
    0x55, 0xB5, 0x2A, 0x5B, 0xA5, 0xAB, 0xB4, 0x95, 0xBA, 0x52, 0x5B, 0xAA, 0x55, 0xD5, 0xAA, 0x6A,
    0x95, 0xAE, 0xD2, 0x56, 0xEA, 0x4A, 0x6E, 0xC9, 0x4E, 0xD9, 0xAA, 0x6A, 0x55, 0xB6, 0x4A, 0x5B,
    0xA9, 0x2B, 0xB9, 0x25, 0xBB, 0x64, 0xAB, 0xB4, 0x55, 0xD6, 0x4A, 0x6D, 0xA5, 0xAE, 0xE4, 0x96,
    0xEC, 0xA2, 0x6E, 0xD2, 0x55, 0x5A, 0x4B,
};

/* Leap month of each Chinese year from 1901 to 2100 in hex, 0 when there is none */
constexpr char GlLeapMonths[] =
    "00500400206005002070050040020600500307006004002070"
    "050030800600400307005004080060040a0060050030800500"
    "40020700500409006004002060050030b00600500207005003"
    "08006004003070050040800600400307005004080060040020";

/* Muharram 1, 1318 AH */
#define GL_UMALQURA_START 693714

/* Month lengths of 1318 to 1500 AH, bit n set when month n + 1 has 30 days */
constexpr USHORT GlUmAlQuraMonths[] =
{
    0x2EA, 0x6E9, 0xED2, 0xEA4, 0xD4A, 0xA96, 0x536, 0xAB5, 0xDAA, 0xBA4, 0xB49, 0xA93,
    0x52B, 0xA57, 0x4B6, 0xAB5, 0x5AA, 0xD55, 0xD2A, 0xA56, 0x4AE, 0x95D, 0x2EC, 0x6D5,
    0x6AA, 0x555, 0x4AB, 0x95B, 0x2BA, 0x575, 0xBB2, 0x764, 0x749, 0x655, 0x2AB, 0x55B,
    0xADA, 0x6D4, 0xEC9, 0xD92, 0xD25, 0xA4D, 0x2AD, 0x56D, 0xB6A, 0xB52, 0xAA5, 0xA4B,
    0x497, 0x937, 0x2B6, 0x575, 0xD6A, 0xD52, 0xA96, 0x92D, 0x25D, 0x4DD, 0xADA, 0x5D4,
    0xDA9, 0xD52, 0xAAA, 0x4D6, 0x9B6, 0x374, 0x769, 0x752, 0x6A5, 0x54B, 0xAAB, 0x55A,
    0xAD5, 0xDD2, 0xDA4, 0xD49, 0xA95, 0x52D, 0xA5D, 0x55A, 0xAD5, 0x6AA, 0x695, 0x52B,
    0xA57, 0x4AE, 0x976, 0x56C, 0xB55, 0xAAA, 0xA55, 0x4AD, 0x95D, 0x2DA, 0x5D9, 0xDB2,
    0xBA4, 0xB4A, 0xA55, 0x2B5, 0x575, 0xB6A, 0xBD2, 0xBC4, 0xB89, 0xA95, 0x52D, 0x5AD,
    0xB6A, 0x6D4, 0xDC9, 0xD92, 0xAA6, 0x956, 0x2AE, 0x56D, 0x36A, 0xB55, 0xAAA, 0x94D,
    0x49D, 0x95D, 0x2BA, 0x5B5, 0x5AA, 0xD55, 0xA9A, 0x92E, 0x26E, 0x55D, 0xADA, 0x6D4,
    0x6A5, 0x54B, 0xA97, 0x54E, 0xAAE, 0x5AC, 0xBA9, 0xD92, 0xB25, 0x64B, 0xCAB, 0x55A,
    0xB55, 0x6D2, 0xEA5, 0xE4A, 0xA95, 0x52D, 0xAAD, 0x36C, 0x759, 0x6D2, 0x695, 0x52D,
    0xA5B, 0x4BA, 0x9BA, 0x3B4, 0xB69, 0xB52, 0xAA6, 0x4B6, 0x96D, 0x2EC, 0x6D9, 0xEB2,
    0xD54, 0xD2A, 0xA56, 0x4AE, 0x96D, 0xD6A, 0xB54, 0xB29, 0xA93, 0x52B, 0xA57, 0x536,
    0xAB5, 0x6AA, 0xE93,
};

namespace
{
    const double Pi = 3.141592653589793;
    const double MeanYear = 365.242189;
    const double SynodicMonth = 29.530588853;
    const double DaysPerDegree = MeanYear / 360.0;

    /* East longitudes of the observation sites */
    const double TehranLongitude = 232.5 - 180.0;
    const double BeijingLongitude = 296.42 - 180.0;
    const double ChinaZoneLongitude = 300.0 - 180.0;

    /* China moved to the 120 degree meridian on 1929-01-01 */
    const INT64 ChinaZoneSince = 704187;
    const INT64 ChineseEpoch = -963099;

    /* Solar longitudes are kept in [-180, 180) */
    const double WinterSolsticeLongitude = -90.0;
    const double SpringLongitude = 0.0;
    const double SpringWindow = 2.0;

    struct PERIODIC_TERM
    {
        double Amplitude;
        double Phase;
        double Rate;
    };

    /* Periodic terms of the solar longitude, Bretagnon and Simon */
    const PERIODIC_TERM SolarTerms[] =
    {
        { 403406.0, 270.54861, 0.9287892 },
        { 195207.0, 340.19128, 35999.1376958 },
        { 119433.0, 63.91854, 35999.4089666 },
        { 112392.0, 331.2622, 35998.7287385 },
        { 3891.0, 317.843, 71998.20261 },
        { 2819.0, 86.631, 71998.4403 },
        { 1721.0, 240.052, 36000.35726 },
        { 660.0, 310.26, 71997.4812 },
        { 350.0, 247.23, 32964.4678 },
        { 334.0, 260.87, -19.441 },
        { 314.0, 297.82, 445267.1117 },
        { 268.0, 343.14, 45036.884 },
        { 242.0, 166.79, 3.1008 },
        { 234.0, 81.53, 22518.4434 },
        { 158.0, 3.5, -19.9739 },
        { 132.0, 132.75, 65928.9345 },
        { 129.0, 182.95, 9038.0293 },
        { 114.0, 162.03, 3034.7684 },
        { 99.0, 29.8, 33718.148 },
        { 93.0, 266.4, 3034.448 },
        { 86.0, 249.2, -2280.773 },
        { 78.0, 157.6, 29929.992 },
        { 72.0, 257.8, 31556.493 },
        { 68.0, 185.1, 149.588 },
        { 64.0, 69.9, 9037.75 },
        { 46.0, 8.0, 107997.405 },
        { 38.0, 197.1, -4444.176 },
        { 37.0, 250.4, 151.771 },
        { 32.0, 65.3, 67555.316 },
        { 29.0, 162.7, 31556.08 },
        { 28.0, 341.5, -4561.54 },
        { 27.0, 291.6, 107996.706 },
        { 27.0, 98.5, 1221.655 },
        { 25.0, 146.7, 62894.167 },
        { 24.0, 110.0, 31437.369 },
        { 21.0, 5.2, 14578.298 },
        { 21.0, 342.6, -31931.757 },
        { 20.0, 230.9, 34777.243 },
        { 18.0, 256.1, 1221.999 },
        { 17.0, 45.3, 62894.511 },
        { 14.0, 242.9, -4442.039 },
        { 13.0, 115.2, 107997.909 },
        { 13.0, 151.8, 119.066 },
        { 13.0, 285.3, 16859.071 },
        { 12.0, 53.3, -4.578 },
        { 10.0, 126.6, 26895.292 },
        { 10.0, 205.7, -39.127 },
        { 10.0, 85.9, 12297.536 },
        { 10.0, 146.1, 90073.778 },
    };

    /* Dynamical minus universal time, as fractions of a day */
    const double Delta1620[] = { 196.58333, -4.0675, 0.0219167 };
    const double Delta1700[] = { 8.118780842, -0.005092142, 0.003336121, -0.0000266484 };
    const double Delta1800[] = { -0.000009, 0.003844, 0.083563, 0.865736, 4.867575, 15.845535,
                                 31.332267, 38.291999, 28.316289, 11.636204, 2.043794 };
    const double Delta1900[] = { -0.00002, 0.000297, 0.025184, -0.181133, 0.55304, -0.861938,
                                 0.677066, -0.212591 };

    const double MeanLongitude[] = { 280.46645, 36000.76983, 0.0003032 };
    const double MeanAnomaly[] = { 357.5291, 35999.0503, -0.0001559, -0.00000048 };
    const double OrbitEccentricity[] = { 0.016708617, -0.000042037, -0.0000001236 };
    const double EclipticObliquity[] = { 23.43929111111111, -0.013004166666666667,
                                         -1.638888888888889e-07, 5.03611111111111e-07 };
    const double NutationA[] = { 124.9, -1934.134, 0.002063 };
    const double NutationB[] = { 201.11, 72001.5377, 0.00057 };

    constexpr std::array<INT64, GL_NEW_MOON_COUNT>
    BuildNewMoons()
    {
        std::array<INT64, GL_NEW_MOON_COUNT> Days{};
        INT64 Day = GL_FIRST_NEW_MOON;

        for (size_t Index = 0; Index < Days.size(); Index++)
        {
            Days[Index] = Day;
            if (Index + 1 < Days.size())
                Day += ((GlLunationBits[Index / 8] >> (Index % 8)) & 1) ? 30 : 29;
        }
        return Days;
    }

    constexpr std::array<INT64, ARRAYSIZE(GlUmAlQuraMonths) + 1>
    BuildUmAlQuraStarts()
    {
        std::array<INT64, ARRAYSIZE(GlUmAlQuraMonths) + 1> Starts{};

        Starts[0] = GL_UMALQURA_START;
        for (size_t Year = 0; Year < ARRAYSIZE(GlUmAlQuraMonths); Year++)
        {
            INT64 Length = 0;
            for (INT32 Month = 0; Month < 12; Month++)
                Length += ((GlUmAlQuraMonths[Year] >> Month) & 1) ? 30 : 29;
            Starts[Year + 1] = Starts[Year] + Length;
        }
        return Starts;
    }

    constexpr std::array<INT64, GL_NEW_MOON_COUNT> NewMoons = BuildNewMoons();
    constexpr std::array<INT64, ARRAYSIZE(GlUmAlQuraMonths) + 1> UmAlQuraStarts = BuildUmAlQuraStarts();

    double
    Radians(
        _In_ double Degrees)
    {
        return Degrees * Pi / 180.0;
    }

    /* Sum of Coefficients[n] * X^n, the powers built up term by term */
    template <size_t Count>
    double
    Polynomial(
        _In_ const double (&Coefficients)[Count],
        _In_ double X)
    {
        double Sum = Coefficients[0];
        double Power = 1.0;

        for (size_t Index = 1; Index < Count; Index++)
        {
            Power *= X;
            Sum += Power * Coefficients[Index];
        }
        return Sum;
    }

    /* Degrees reduced to [0, 360) */
    double
    Circle(
        _In_ double Degrees)
    {
        double Value = Degrees - floor(Degrees / 360.0) * 360.0;

        return Value < 0.0 ? Value + 360.0 : Value;
    }

    /* Degrees reduced to [-180, 180) */
    double
    Signed(
        _In_ double Degrees)
    {
        return Circle(Degrees + 180.0) - 180.0;
    }

    double
    CenturiesFrom1900(
        _In_ INT32 Year)
    {
        return (double)(GlFixedFromGregorian(Year, 7, 1) - 693595) / 36525.0;
    }

    /* Moments count days from 0001-01-01 00:00 as day 1, the way fixed days plus one do */
    double
    DynamicalOffset(
        _In_ double Moment)
    {
        INT32 Year;
        INT32 Month;
        INT32 Day;

        GlGregorianFromFixed((INT64)floor(Moment - 1.0), Year, Month, Day);
        if (Year >= 2020 || Year < 1620)
        {
            double Days = (double)(GlFixedFromGregorian(Year, 1, 1) - 660723) + 0.5;
            return (Days * Days / 41048480.0 - 15.0) / 86400.0;
        }
        if (Year >= 1988)
            return (double)(Year - 1933) / 86400.0;
        if (Year >= 1900)
            return Polynomial(Delta1900, CenturiesFrom1900(Year));
        if (Year >= 1800)
            return Polynomial(Delta1800, CenturiesFrom1900(Year));
        if (Year >= 1700)
            return Polynomial(Delta1700, (double)(Year - 1700)) / 86400.0;
        return Polynomial(Delta1620, (double)(Year - 1600)) / 86400.0;
    }

    /* Julian centuries of dynamical time since J2000 */
    double
    Centuries(
        _In_ double Moment)
    {
        return (DynamicalOffset(Moment) + Moment - 730120.5) / 36525.0;
    }

    /* Apparent solar longitude in [-180, 180), with aberration and nutation */
    double
    SolarLongitude(
        _In_ double Moment)
    {
        double C = Centuries(Moment);
        double Sum = 0.0;
        double Lambda;
        double Nutation;

        for (const PERIODIC_TERM &Term : SolarTerms)
            Sum = Sum + sin(Radians(C * Term.Rate + Term.Phase)) * Term.Amplitude;
        Lambda = Sum * 0.000005729577951308232 + C * 36000.76953744 + 282.7771834;
        Lambda = Lambda + cos(Radians(C * 35999.01848 + 177.63)) * 0.0000974 - 0.005575;
        Nutation = sin(Radians(Polynomial(NutationA, C))) * -0.004778 - sin(Radians(Polynomial(NutationB, C))) * 0.0003667;
        return Signed(Lambda + Nutation);
    }

    /* Apparent minus mean solar time in days, at most half a day either way */
    double
    EquationOfTime(
        _In_ double Moment)
    {
        double C = Centuries(Moment);
        double Lambda = Polynomial(MeanLongitude, C);
        double Anomaly = Polynomial(MeanAnomaly, C);
        double E = Polynomial(OrbitEccentricity, C);
        double Y = tan(Radians(Polynomial(EclipticObliquity, C) * 0.5));
        double Equation;

        Y = Y * Y;
        Equation = sin(Radians(Lambda + Lambda)) * Y
                 - sin(Radians(Anomaly)) * (E + E)
                 + sin(Radians(Anomaly)) * (E * 4.0 * Y) * cos(Radians(Lambda + Lambda))
                 - sin(Radians(Lambda * 4.0)) * (Y * Y * 0.5)
                 - sin(Radians(Anomaly + Anomaly)) * (E * E * 1.25);
        Equation = Equation / (2.0 * Pi);
        return copysign(std::min(fabs(Equation), 0.5), Equation);
    }

    /* Universal moment of apparent noon on Day at Longitude */
    double
    Midday(
        _In_ double Day,
        _In_ double Longitude)
    {
        double Apparent = Day + 0.5;
        double Local = Apparent - EquationOfTime(Apparent - Longitude / 360.0);

        return Local - Longitude / 360.0;
    }

    /* A moment shortly before Moment when the sun last stood at Target */
    double
    SunLastAt(
        _In_ double Target,
        _In_ double Moment)
    {
        double Behind = Signed(SolarLongitude(Moment) - Target);
        double Guess;

        if (Behind < 0.0)
            Behind += 360.0;
        Guess = Moment - Behind * DaysPerDegree;
        return fmin(Guess - Signed(SolarLongitude(Guess) - Target) * DaysPerDegree, Moment);
    }

    double
    ChinaLongitude(
        _In_ INT64 Fixed)
    {
        return Fixed >= ChinaZoneSince ? ChinaZoneLongitude : BeijingLongitude;
    }

    double
    ChinaNoon(
        _In_ INT64 Fixed)
    {
        return Midday((double)(Fixed + 1), ChinaLongitude(Fixed));
    }

    INT64
    WinterSolsticeBefore(
        _In_ INT64 Fixed)
    {
        double Day = floor(SunLastAt(WinterSolsticeLongitude, ChinaNoon(Fixed + 1))) - 1.0;

        for (INT32 Try = 0; Try < 3; Try++, Day += 1.0)
        {
            if (SolarLongitude(ChinaNoon((INT64)Day)) > WinterSolsticeLongitude)
                break;
        }
        return (INT64)Day - 1;
    }

    /* Thirty degree sector of the sun at the start of the Chinese day, compared for equality only */
    INT32
    SolarSector(
        _In_ INT64 Fixed)
    {
        double Moment = (double)(Fixed + 1) - ChinaLongitude(Fixed) / 360.0;

        return (INT32)(-SolarLongitude(Moment) / 30.0);
    }

    INT64
    NewMoonAfter(
        _In_ INT64 Fixed)
    {
        return GlNewMoon(GlLunationBefore(Fixed + 1) + 1);
    }

    bool
    LacksMajorTerm(
        _In_ INT64 NewMoon)
    {
        return SolarSector(NewMoon) == SolarSector(NewMoonAfter(NewMoon));
    }

    /* The new year that follows the winter solstice on or before Fixed */
    INT64
    NewYearAfterSolstice(
        _In_ INT64 Fixed)
    {
        INT64 Solstice = WinterSolsticeBefore(Fixed);
        INT64 Following = WinterSolsticeBefore(Solstice + 370);
        INT64 Twelfth = NewMoonAfter(Solstice);
        INT64 Thirteenth = NewMoonAfter(Twelfth);
        INT64 LastEleventh = GlNewMoon(GlLunationBefore(Following + 1));
        INT32 Lunations = (INT32)floor((double)(LastEleventh - Twelfth) / SynodicMonth + 0.5);

        /* A thirteen month year skips the first month without a major solar term */
        if (Lunations == 12 && (LacksMajorTerm(Twelfth) || LacksMajorTerm(Thirteenth)))
            return NewMoonAfter(Thirteenth);
        return Thirteenth;
    }
}

INT64
GlPersianNewYear(
    _In_ INT64 Fixed)
{
    double Day = floor(SunLastAt(SpringLongitude, Midday((double)(Fixed + 1), TehranLongitude))) - 1.0;

    for (INT32 Try = 0; Try < 3; Try++, Day += 1.0)
    {
        double Longitude = SolarLongitude(Midday(Day, TehranLongitude));

        if (Longitude >= SpringLongitude && Longitude <= SpringLongitude + SpringWindow)
            break;
    }
    return (INT64)Day - 1;
}

INT64
GlChineseNewYear(
    _In_ INT64 Fixed)
{
    INT64 NewYear = NewYearAfterSolstice(Fixed);

    if (Fixed < NewYear)
        NewYear = NewYearAfterSolstice(Fixed - 180);
    return NewYear;
}

INT64
GlChineseYearStart(
    _In_ INT32 Year)
{
    double Middle = ((double)(Year - 1) + 0.5) * MeanYear + (double)ChineseEpoch;

    return GlChineseNewYear((INT64)floor(Middle));
}

INT32
GlChineseYearsSinceEpoch(
    _In_ INT64 Fixed)
{
    return (INT32)floor((double)(Fixed - ChineseEpoch) / MeanYear);
}

INT32
GlLunationBefore(
    _In_ INT64 Fixed)
{
    size_t Next = std::lower_bound(NewMoons.begin(), NewMoons.end(), Fixed) - NewMoons.begin();

    if (Next == 0 || Next >= NewMoons.size())
        return 0;
    return (INT32)Next - 1;
}

INT64
GlNewMoon(
    _In_ INT32 Index)
{
    return NewMoons[std::clamp<INT32>(Index, 0, (INT32)NewMoons.size() - 1)];
}

INT32
GlChineseLeapMonth(
    _In_ INT32 Year)
{
    INT32 Index = Year - GL_CHINESE_FIRST_YEAR;
    char Digit;

    if (Index < 0 || Index >= (INT32)(ARRAYSIZE(GlLeapMonths) - 1))
        return 0;
    Digit = GlLeapMonths[Index];
    return Digit <= '9' ? Digit - '0' : Digit - 'a' + 10;
}

INT64
GlUmAlQuraYearStart(
    _In_ INT32 Year)
{
    return UmAlQuraStarts[std::clamp(Year, GL_UMALQURA_FIRST_YEAR, GL_UMALQURA_LAST_YEAR + 1) - GL_UMALQURA_FIRST_YEAR];
}

INT32
GlUmAlQuraMonthDays(
    _In_ INT32 Year,
    _In_ INT32 Month)
{
    USHORT Lengths = GlUmAlQuraMonths[std::clamp(Year, GL_UMALQURA_FIRST_YEAR, GL_UMALQURA_LAST_YEAR) - GL_UMALQURA_FIRST_YEAR];

    return ((Lengths >> (std::clamp(Month, 1, 12) - 1)) & 1) ? 30 : 29;
}
