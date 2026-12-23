/*
 * PROJECT:     ReactOS Windows.Globalization
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Calendar, clock, numeral system and currency identifier statics
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.globalization.hpp"

/* One string property whose value is Text */
#define GL_IDENTIFIER(Name, Text) \
    STDMETHODIMP \
    get_##Name( \
        _Out_ HSTRING *Value) override \
    { \
        return rt::MakeString(Text, Value); \
    }

#define GL_WIDE_TEXT(Text) L##Text
#define GL_WIDE(Text) GL_WIDE_TEXT(Text)

/* A property whose value is its own name */
#define GL_CODE(Name) GL_IDENTIFIER(Name, GL_WIDE(#Name))

namespace
{
    class CalendarIdentifiers final
        : public rt::ActivationFactory<CalendarIdentifiers, wg::ICalendarIdentifiersStatics, wg::ICalendarIdentifiersStatics2,
                                       wg::ICalendarIdentifiersStatics3>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Globalization.CalendarIdentifiers"; }

        GL_IDENTIFIER(Gregorian, L"GregorianCalendar")
        GL_IDENTIFIER(Hebrew, L"HebrewCalendar")
        GL_IDENTIFIER(Hijri, L"HijriCalendar")
        GL_IDENTIFIER(Japanese, L"JapaneseCalendar")
        GL_IDENTIFIER(Julian, L"JulianCalendar")
        GL_IDENTIFIER(Korean, L"KoreanCalendar")
        GL_IDENTIFIER(Taiwan, L"TaiwanCalendar")
        GL_IDENTIFIER(Thai, L"ThaiCalendar")
        GL_IDENTIFIER(UmAlQura, L"UmAlQuraCalendar")
        GL_IDENTIFIER(Persian, L"PersianCalendar")
        GL_IDENTIFIER(ChineseLunar, L"ChineseLunarCalendar")
        GL_IDENTIFIER(JapaneseLunar, L"JapaneseLunarCalendar")
        GL_IDENTIFIER(KoreanLunar, L"KoreanLunarCalendar")
        GL_IDENTIFIER(TaiwanLunar, L"TaiwanLunarCalendar")
        GL_IDENTIFIER(VietnameseLunar, L"VietnameseLunarCalendar")
    };

    class ClockIdentifiers final : public rt::ActivationFactory<ClockIdentifiers, wg::IClockIdentifiersStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Globalization.ClockIdentifiers"; }

        GL_IDENTIFIER(TwelveHour, L"12HourClock")
        GL_IDENTIFIER(TwentyFourHour, L"24HourClock")
    };

    class NumeralSystemIdentifiers final
        : public rt::ActivationFactory<NumeralSystemIdentifiers, wg::INumeralSystemIdentifiersStatics, wg::INumeralSystemIdentifiersStatics2>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Globalization.NumeralSystemIdentifiers"; }

        GL_CODE(Arab)
        GL_CODE(ArabExt)
        GL_CODE(Bali)
        GL_CODE(Beng)
        GL_CODE(Cham)
        GL_CODE(Deva)
        GL_CODE(FullWide)
        GL_CODE(Gujr)
        GL_CODE(Guru)
        GL_CODE(HaniDec)
        GL_CODE(Java)
        GL_CODE(Kali)
        GL_CODE(Khmr)
        GL_CODE(Knda)
        GL_CODE(Lana)
        GL_CODE(LanaTham)
        GL_CODE(Laoo)
        GL_CODE(Latn)
        GL_CODE(Lepc)
        GL_CODE(Limb)
        GL_CODE(Mlym)
        GL_CODE(Mong)
        GL_CODE(Mtei)
        GL_CODE(Mymr)
        GL_CODE(MymrShan)
        GL_CODE(Nkoo)
        GL_CODE(Olck)
        GL_CODE(Orya)
        GL_CODE(Saur)
        GL_CODE(Sund)
        GL_CODE(Talu)
        GL_CODE(TamlDec)
        GL_CODE(Telu)
        GL_CODE(Thai)
        GL_CODE(Tibt)
        GL_CODE(Vaii)
        GL_CODE(Brah)
        GL_CODE(Osma)
        GL_CODE(MathBold)
        GL_CODE(MathDbl)
        GL_CODE(MathSans)
        GL_CODE(MathSanb)
        GL_CODE(MathMono)
        GL_CODE(ZmthBold)
        GL_CODE(ZmthDbl)
        GL_CODE(ZmthSans)
        GL_CODE(ZmthSanb)
        GL_CODE(ZmthMono)
    };

    class CurrencyIdentifiers final
        : public rt::ActivationFactory<CurrencyIdentifiers, wg::ICurrencyIdentifiersStatics, wg::ICurrencyIdentifiersStatics2,
                                       wg::ICurrencyIdentifiersStatics3>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Globalization.CurrencyIdentifiers"; }

        GL_CODE(AED)
        GL_CODE(AFN)
        GL_CODE(ALL)
        GL_CODE(AMD)
        GL_CODE(ANG)
        GL_CODE(AOA)
        GL_CODE(ARS)
        GL_CODE(AUD)
        GL_CODE(AWG)
        GL_CODE(AZN)
        GL_CODE(BAM)
        GL_CODE(BBD)
        GL_CODE(BDT)
        GL_CODE(BGN)
        GL_CODE(BHD)
        GL_CODE(BIF)
        GL_CODE(BMD)
        GL_CODE(BND)
        GL_CODE(BOB)
        GL_CODE(BRL)
        GL_CODE(BSD)
        GL_CODE(BTN)
        GL_CODE(BWP)
        GL_CODE(BYR)
        GL_CODE(BZD)
        GL_CODE(CAD)
        GL_CODE(CDF)
        GL_CODE(CHF)
        GL_CODE(CLP)
        GL_CODE(CNY)
        GL_CODE(COP)
        GL_CODE(CRC)
        GL_CODE(CUP)
        GL_CODE(CVE)
        GL_CODE(CZK)
        GL_CODE(DJF)
        GL_CODE(DKK)
        GL_CODE(DOP)
        GL_CODE(DZD)
        GL_CODE(EGP)
        GL_CODE(ERN)
        GL_CODE(ETB)
        GL_CODE(EUR)
        GL_CODE(FJD)
        GL_CODE(FKP)
        GL_CODE(GBP)
        GL_CODE(GEL)
        GL_CODE(GHS)
        GL_CODE(GIP)
        GL_CODE(GMD)
        GL_CODE(GNF)
        GL_CODE(GTQ)
        GL_CODE(GYD)
        GL_CODE(HKD)
        GL_CODE(HNL)
        GL_CODE(HRK)
        GL_CODE(HTG)
        GL_CODE(HUF)
        GL_CODE(IDR)
        GL_CODE(ILS)
        GL_CODE(INR)
        GL_CODE(IQD)
        GL_CODE(IRR)
        GL_CODE(ISK)
        GL_CODE(JMD)
        GL_CODE(JOD)
        GL_CODE(JPY)
        GL_CODE(KES)
        GL_CODE(KGS)
        GL_CODE(KHR)
        GL_CODE(KMF)
        GL_CODE(KPW)
        GL_CODE(KRW)
        GL_CODE(KWD)
        GL_CODE(KYD)
        GL_CODE(KZT)
        GL_CODE(LAK)
        GL_CODE(LBP)
        GL_CODE(LKR)
        GL_CODE(LRD)
        GL_CODE(LSL)
        GL_CODE(LTL)
        GL_CODE(LVL)
        GL_CODE(LYD)
        GL_CODE(MAD)
        GL_CODE(MDL)
        GL_CODE(MGA)
        GL_CODE(MKD)
        GL_CODE(MMK)
        GL_CODE(MNT)
        GL_CODE(MOP)
        GL_CODE(MRO)
        GL_CODE(MUR)
        GL_CODE(MVR)
        GL_CODE(MWK)
        GL_CODE(MXN)
        GL_CODE(MYR)
        GL_CODE(MZN)
        GL_CODE(NAD)
        GL_CODE(NGN)
        GL_CODE(NIO)
        GL_CODE(NOK)
        GL_CODE(NPR)
        GL_CODE(NZD)
        GL_CODE(OMR)
        GL_CODE(PAB)
        GL_CODE(PEN)
        GL_CODE(PGK)
        GL_CODE(PHP)
        GL_CODE(PKR)
        GL_CODE(PLN)
        GL_CODE(PYG)
        GL_CODE(QAR)
        GL_CODE(RON)
        GL_CODE(RSD)
        GL_CODE(RUB)
        GL_CODE(RWF)
        GL_CODE(SAR)
        GL_CODE(SBD)
        GL_CODE(SCR)
        GL_CODE(SDG)
        GL_CODE(SEK)
        GL_CODE(SGD)
        GL_CODE(SHP)
        GL_CODE(SLL)
        GL_CODE(SOS)
        GL_CODE(SRD)
        GL_CODE(STD)
        GL_CODE(SYP)
        GL_CODE(SZL)
        GL_CODE(THB)
        GL_CODE(TJS)
        GL_CODE(TMT)
        GL_CODE(TND)
        GL_CODE(TOP)
        GL_CODE(TRY)
        GL_CODE(TTD)
        GL_CODE(TWD)
        GL_CODE(TZS)
        GL_CODE(UAH)
        GL_CODE(UGX)
        GL_CODE(USD)
        GL_CODE(UYU)
        GL_CODE(UZS)
        GL_CODE(VEF)
        GL_CODE(VND)
        GL_CODE(VUV)
        GL_CODE(WST)
        GL_CODE(XAF)
        GL_CODE(XCD)
        GL_CODE(XOF)
        GL_CODE(XPF)
        GL_CODE(XXX)
        GL_CODE(YER)
        GL_CODE(ZAR)
        GL_CODE(ZMW)
        GL_CODE(ZWL)
        GL_CODE(BYN)
        GL_CODE(MRU)
        GL_CODE(SSP)
        GL_CODE(STN)
        GL_CODE(VES)
    };
}

HRESULT
GlCreateCalendarIdentifiersFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<CalendarIdentifiers>(Factory);
}

HRESULT
GlCreateClockIdentifiersFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<ClockIdentifiers>(Factory);
}

HRESULT
GlCreateNumeralIdentifiersFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<NumeralSystemIdentifiers>(Factory);
}

HRESULT
GlCreateCurrencyIdentifiersFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<CurrencyIdentifiers>(Factory);
}
