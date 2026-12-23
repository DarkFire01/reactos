/*
 * PROJECT:     ReactOS Windows.Globalization
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Globalization.DateTimeFormatting.DateTimeFormatter
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.globalization.hpp"

#include <algorithm>

namespace
{
    const WCHAR Ltr = 0x200E;
    const WCHAR Rtl = 0x200F;

    /* Template constituents; the bit values are what the template getter walks */
    enum : DWORD
    {
        PartYear = 0x8,
        PartYearAbbreviated = 0x10,
        PartYearFull = 0x20,
        PartMonth = 0x40,
        PartMonthAbbreviated = 0x80,
        PartMonthFull = 0x100,
        PartMonthNumeric = 0x200,
        PartDayOfWeek = 0x400,
        PartDayOfWeekAbbreviated = 0x800,
        PartDayOfWeekFull = 0x1000,
        PartDay = 0x2000,
        PartHour = 0x4000,
        PartMinute = 0x8000,
        PartSecond = 0x10000,
        PartZone = 0x20000,
        PartZoneAbbreviated = 0x40000,
        PartZoneFull = 0x80000,
        PartLongDate = 0x100000,
        PartShortDate = 0x200000,
        PartLongTime = 0x400000,
        PartShortTime = 0x800000,
        PartNoPeriod = 0x1000000,

        GroupYear = 0x38,
        GroupMonth = 0x3C0,
        GroupDayOfWeek = 0x1C00,
        GroupZone = 0xE0000,
        GroupKeywords = 0xF00000,
        GroupDate = 0x3FF8,
        GroupTime = PartHour | PartMinute | PartSecond,
    };

    struct TEMPLATE_PART
    {
        DWORD Flag;
        PCWSTR Name;
    };

    const TEMPLATE_PART TemplateParts[] = {
        { PartLongDate, L"longdate" },
        { PartShortDate, L"shortdate" },
        { PartLongTime, L"longtime" },
        { PartShortTime, L"shorttime" },
        { PartYear, L"year" },
        { PartYearAbbreviated, L"year.abbreviated" },
        { PartYearFull, L"year.full" },
        { PartMonth, L"month" },
        { PartMonthAbbreviated, L"month.abbreviated" },
        { PartMonthFull, L"month.full" },
        { PartMonthNumeric, L"month.numeric" },
        { PartDay, L"day" },
        { PartDayOfWeek, L"dayofweek" },
        { PartDayOfWeekAbbreviated, L"dayofweek.abbreviated" },
        { PartDayOfWeekFull, L"dayofweek.full" },
        { PartHour, L"hour" },
        { PartMinute, L"minute" },
        { PartSecond, L"second" },
        { PartZone, L"timezone" },
        { PartZoneAbbreviated, L"timezone.abbreviated" },
        { PartZoneFull, L"timezone.full" },
        { PartNoPeriod, L"period.none" },
    };

    /* Adds one constituent, rejecting duplicates and keyword mixes */
    HRESULT
    AddPart(
        _Inout_ DWORD &Flags,
        _In_ DWORD Part)
    {
        static const DWORD Groups[] = { GroupYear, GroupMonth, GroupDayOfWeek, GroupZone, PartDay, PartHour, PartMinute, PartSecond };

        if ((Flags & GroupKeywords) && !(Part & GroupKeywords))
            return GlOriginate(E_INVALIDARG, L"formatTemplate");
        for (DWORD Group : Groups)
        {
            if ((Part & Group) && (Flags & Group))
                return GlOriginate(E_INVALIDARG, L"formatTemplate");
        }
        if ((Part & (PartLongDate | PartShortDate)) && (Flags & ~(PartLongTime | PartShortTime)))
            return GlOriginate(E_INVALIDARG, L"formatTemplate");
        if ((Part & (PartLongTime | PartShortTime)) && (Flags & ~(PartLongDate | PartShortDate)))
            return GlOriginate(E_INVALIDARG, L"formatTemplate");
        Flags |= Part;
        return S_OK;
    }

    /* Space separated template words; false when one is not a known word */
    bool
    ParseTemplate(
        _In_ std::wstring_view Text,
        _Out_ DWORD &Flags,
        _Out_ HRESULT &Status)
    {
        Flags = 0;
        Status = S_OK;
        while (!Text.empty())
        {
            size_t Start = Text.find_first_not_of(L' ');
            if (Start == std::wstring_view::npos)
                break;
            Text.remove_prefix(Start);
            size_t End = Text.find(L' ');
            std::wstring_view Word = Text.substr(0, End);
            const TEMPLATE_PART *Found = nullptr;

            for (const TEMPLATE_PART &Part : TemplateParts)
            {
                if (Word == Part.Name)
                {
                    Found = &Part;
                    break;
                }
            }
            if (!Found)
                return false;
            Status = AddPart(Flags, Found->Flag);
            if (FAILED(Status))
                return true;
            if (End == std::wstring_view::npos)
                break;
            Text.remove_prefix(End);
        }
        return Flags != 0;
    }

    bool
    HasPrefixNoCase(
        _In_ const std::wstring &Name,
        _In_ PCWSTR Language)
    {
        size_t Length = wcslen(Language);

        if (GlEqualNoCase(Name, Language))
            return true;
        return Name.size() > Length && Name[Length] == L'-' && _wcsnicmp(Name.c_str(), Language, Length) == 0;
    }

    struct SUFFIX_PATTERN
    {
        PCWSTR Locales;
        PCWSTR Calendar;
        PCWSTR Pattern;
    };

    /* Locale words for bare years and days; {} is the number */
    const SUFFIX_PATTERN YearPatterns[] = {
        { L"az az-Latn az-Latn-AZ", nullptr, L"{}-c\u00FC il" },
        { L"ba ba-RU", nullptr, L"{} \u0439" },
        { L"bg bg-BG ru ru-RU", nullptr, L"{} \u0433." },
        { L"ja ja-JP", L"JapaneseCalendar", L"{era.abbreviated}\u200E {}\u5E74" },
        { L"ja ja-JP", nullptr, L"{}\u5E74" },
        { L"ka ka-GE", nullptr, L"{} \u10EC\u10D4\u10DA\u10D8" },
        { L"kk kk-KZ", nullptr, L"{} \u0436." },
        { L"ko ko-KR", L"KoreanCalendar", L"{era.abbreviated}\u200E {}\uB144" },
        { L"ko ko-KR", nullptr, L"{}\uB144" },
        { L"ky ky-KG", nullptr, L"{}-\u0436." },
        { L"lt lt-LT", nullptr, L"{} m." },
        { L"lv lv-LV", nullptr, L"{}. gada" },
        { L"sah sah-RU tg tg-Cyrl tg-Cyrl-TJ", nullptr, L"{} \u0441." },
        { L"th th-TH", L"ThaiCalendar", L"{era.abbreviated}{}" },
        { L"tk tk-TM", nullptr, L"{} \u00FDyl." },
        { L"tt tt-RU", nullptr, L"{} \u0435\u043B" },
        { L"uk uk-UA", nullptr, L"{} \u0440." },
        { L"uz uz-Latn uz-Latn-UZ", nullptr, L"{} yil" },
        { L"uz-Cyrl uz-Cyrl-UZ", nullptr, L"{} \u0439\u0438\u043B" },
        { L"zh zh-CN zh-HK zh-MO zh-SG", nullptr, L"{}\u5E74" },
        { L"zh-TW", L"TaiwanCalendar", L"{era.abbreviated}{}\u5E74" },
        { L"zh-TW", nullptr, L"{}\u5E74" },
    };

    const SUFFIX_PATTERN DayPatterns[] = {
        { L"ja ja-JP zh zh-CN zh-HK zh-MO zh-SG zh-TW", nullptr, L"{}\u65E5" },
        { L"ko ko-KR", nullptr, L"{}\uC77C" },
    };

    bool
    ListHasNoCase(
        _In_ PCWSTR List,
        _In_ const std::wstring &Name)
    {
        std::wstring_view Rest(List);

        while (!Rest.empty())
        {
            size_t Space = Rest.find(L' ');
            if (GlEqualNoCase(Rest.substr(0, Space), Name))
                return true;
            if (Space == std::wstring_view::npos)
                break;
            Rest.remove_prefix(Space + 1);
        }
        return false;
    }

    /* The Is24HourTimeFormat test: an H outside quotes */
    bool
    Is24HourPicture(
        _In_ std::wstring_view Picture)
    {
        return GlIs24HourPicture(Picture);
    }

    bool
    IsHebrewText(
        _In_ WCHAR Ch)
    {
        return (Ch >= 0x0590 && Ch <= 0x05FF) || (Ch >= 0xFB1D && Ch <= 0xFB4F);
    }

    bool
    HasNameToken(
        _In_ const std::wstring &Pattern)
    {
        static const PCWSTR Names[] = { L"{month.full}", L"{month.abbreviated}", L"{month.solo.full}", L"{month.solo.abbreviated}",
                                        L"{dayofweek.full}", L"{dayofweek.abbreviated}", L"{dayofweek.solo.full}",
                                        L"{dayofweek.solo.abbreviated}" };

        for (PCWSTR Name : Names)
        {
            if (Pattern.find(Name) != std::wstring::npos)
                return true;
        }
        return false;
    }

    VOID
    AppendUnique(
        _Inout_ GL_STRINGS &List,
        _In_ const std::wstring &Item)
    {
        if (std::find(List.begin(), List.end(), Item) == List.end())
            List.push_back(Item);
    }

    /* Escapes braces in literal text */
    VOID
    AppendLiteral(
        _Inout_ std::wstring &Out,
        _In_ std::wstring_view Text)
    {
        for (WCHAR Ch : Text)
        {
            if (Ch == L'{')
                Out += L"{openbrace}";
            else if (Ch == L'}')
                Out += L"{closebrace}";
            else
                Out += Ch;
        }
    }

    /**
     * @brief
     * Turns an NLS date or time picture into a pattern. Each field and each run
     * of literal text is preceded by the direction mark Mark.
     */
    std::wstring
    PatternFromPicture(
        _In_ std::wstring_view Picture,
        _In_ WCHAR Mark,
        _In_ CALID Calendar)
    {
        static const std::wstring_view Fields(L"yMdgHhmst");
        std::wstring Out;
        bool HasDay = false;
        bool InLiteral = false;
        size_t Index = 0;

        for (size_t Scan = 0; Scan < Picture.size();)
        {
            if (Picture[Scan] == L'\'')
            {
                size_t Close = Scan + 1;
                while (Close < Picture.size())
                {
                    if (Picture[Close] == L'\'' && Close + 1 < Picture.size() && Picture[Close + 1] == L'\'')
                        Close += 2;
                    else if (Picture[Close] == L'\'')
                        break;
                    else
                        Close++;
                }
                Scan = Close + 1;
                continue;
            }
            size_t Run = Scan;
            while (Run < Picture.size() && Picture[Run] == Picture[Scan])
                Run++;
            if (Picture[Scan] == L'd' && Run - Scan <= 2)
                HasDay = true;
            Scan = Run;
        }

        auto Literal = [&](std::wstring_view Text)
        {
            if (Text.empty())
                return;
            if (!InLiteral)
            {
                Out += Mark;
                InLiteral = true;
            }
            AppendLiteral(Out, Text);
        };

        while (Index < Picture.size())
        {
            WCHAR Ch = Picture[Index];

            if (Ch == L'\'')
            {
                std::wstring Text;
                size_t Close = Index + 1;
                while (Close < Picture.size())
                {
                    if (Picture[Close] == L'\'' && Close + 1 < Picture.size() && Picture[Close + 1] == L'\'')
                    {
                        Text += L'\'';
                        Close += 2;
                    }
                    else if (Picture[Close] == L'\'')
                    {
                        break;
                    }
                    else
                    {
                        Text += Picture[Close++];
                    }
                }
                if (Close >= Picture.size())
                {
                    /* An unclosed quote is plain text */
                    Literal(Picture.substr(Index, 1));
                    Index++;
                    continue;
                }
                Literal(Text);
                Index = Close + 1;
                continue;
            }
            if (Fields.find(Ch) == std::wstring_view::npos)
            {
                Literal(Picture.substr(Index, 1));
                Index++;
                continue;
            }

            size_t Run = Index;
            while (Run < Picture.size() && Picture[Run] == Ch)
                Run++;
            size_t Count = Run - Index;
            Index = Run;
            InLiteral = false;
            Out += Mark;

            switch (Ch)
            {
                case L'd':
                    if (Count == 1)
                        Out += L"{day.integer}";
                    else if (Count == 2)
                        Out += L"{day.integer(2)}";
                    else if (Count == 3)
                        Out += HasDay ? L"{dayofweek.abbreviated}" : L"{dayofweek.solo.abbreviated}";
                    else
                        Out += HasDay ? L"{dayofweek.full}" : L"{dayofweek.solo.full}";
                    break;
                case L'M':
                    if (Count == 1)
                        Out += L"{month.integer}";
                    else if (Count == 2)
                        Out += L"{month.integer(2)}";
                    else if (Count == 3)
                        Out += HasDay ? L"{month.abbreviated}" : L"{month.solo.abbreviated}";
                    else
                        Out += HasDay ? L"{month.full}" : L"{month.solo.full}";
                    break;
                case L'y':
                    if (Count == 1)
                        Out += L"{year.abbreviated}";
                    else if (Count == 2)
                        Out += L"{year.abbreviated(2)}";
                    else
                        Out += Calendar == CAL_HEBREW ? L"{year.abbreviated(3)}" : L"{year.full}";
                    break;
                case L'g':
                    Out += Count == 1 ? L"{era.abbreviated(1)}" : L"{era.abbreviated}";
                    break;
                case L'h':
                case L'H':
                    Out += Count == 1 ? L"{hour.integer}" : L"{hour.integer(2)}";
                    break;
                case L'm':
                    Out += Count == 1 ? L"{minute.integer}" : L"{minute.integer(2)}";
                    break;
                case L's':
                    Out += Count == 1 ? L"{second.integer}" : L"{second.integer(2)}";
                    break;
                case L't':
                    Out += Count == 1 ? L"{period.abbreviated(1)}" : L"{period.abbreviated}";
                    break;
            }
        }
        return Out;
    }

    /* Splits a pattern into literal text and {tokens} */
    template <class Visitor>
    VOID
    WalkTokens(
        _In_ std::wstring_view Pattern,
        _In_ Visitor Visit)
    {
        size_t Index = 0;

        while (Index < Pattern.size())
        {
            size_t Open = Pattern.find(L'{', Index);
            size_t Close = Open == std::wstring_view::npos ? Open : Pattern.find(L'}', Open);

            if (Open == std::wstring_view::npos || Close == std::wstring_view::npos)
            {
                Visit(Pattern.substr(Index), false);
                return;
            }
            if (Open > Index)
                Visit(Pattern.substr(Index, Open - Index), false);
            Visit(Pattern.substr(Open, Close - Open + 1), true);
            Index = Close + 1;
        }
    }

    bool
    StartsWith(
        _In_ std::wstring_view Text,
        _In_ std::wstring_view Prefix)
    {
        return Text.substr(0, Prefix.size()) == Prefix;
    }

    /* Distance of one candidate token to the request; INT32_MAX rejects it */
    INT32
    MatchToken(
        _In_ std::wstring_view Token,
        _In_ DWORD Request,
        _Inout_ DWORD &Covered,
        _Out_ std::wstring &Replacement)
    {
        const INT32 Reject = INT32_MAX;
        bool WithDay = (Request & PartDay) != 0;

        Replacement = Token;
        if (Token == L"{year.full}" || StartsWith(Token, L"{year.abbreviated"))
        {
            if (!(Request & GroupYear))
                return Reject;
            Covered |= GroupYear;
            if (Token == L"{year.full}" && (Request & PartYearAbbreviated))
            {
                Replacement = L"{year.abbreviated}";
                return 100;
            }
            if (Token != L"{year.full}" && (Request & PartYearFull))
            {
                Replacement = L"{year.full}";
                return 100;
            }
            return 0;
        }
        if (Token == L"{month.full}" || Token == L"{month.solo.full}")
        {
            if (!(Request & GroupMonth))
                return Reject;
            Covered |= GroupMonth;
            if (Request & PartMonthAbbreviated)
            {
                Replacement = WithDay ? L"{month.abbreviated}" : L"{month.solo.abbreviated}";
                return 1;
            }
            return (Request & PartMonthNumeric) ? 64 : 0;
        }
        if (Token == L"{month.abbreviated}" || Token == L"{month.solo.abbreviated}")
        {
            if (!(Request & GroupMonth))
                return Reject;
            Covered |= GroupMonth;
            if (Request & PartMonthFull)
            {
                Replacement = WithDay ? L"{month.full}" : L"{month.solo.full}";
                return 1000000;
            }
            return (Request & PartMonthNumeric) ? 64 : 0;
        }
        if (StartsWith(Token, L"{month.integer"))
        {
            if (!(Request & GroupMonth))
                return Reject;
            Covered |= GroupMonth;
            if (Request & PartMonthFull)
                return 1000000;
            return (Request & PartMonthAbbreviated) ? 64 : 0;
        }
        if (StartsWith(Token, L"{day.integer"))
        {
            if (!(Request & PartDay))
                return Reject;
            Covered |= PartDay;
            return 0;
        }
        if (Token == L"{dayofweek.full}" || Token == L"{dayofweek.solo.full}")
        {
            if (!(Request & GroupDayOfWeek))
                return Reject;
            Covered |= GroupDayOfWeek;
            if (Request & PartDayOfWeekAbbreviated)
            {
                Replacement = WithDay ? L"{dayofweek.abbreviated}" : L"{dayofweek.solo.abbreviated}";
                return 1;
            }
            return 0;
        }
        if (Token == L"{dayofweek.abbreviated}" || Token == L"{dayofweek.solo.abbreviated}")
        {
            if (!(Request & GroupDayOfWeek))
                return Reject;
            Covered |= GroupDayOfWeek;
            if (Request & PartDayOfWeekFull)
            {
                Replacement = WithDay ? L"{dayofweek.full}" : L"{dayofweek.solo.full}";
                return 1;
            }
            return 0;
        }

        static const struct
        {
            PCWSTR Prefix;
            DWORD Part;
        } Times[] = { { L"{hour.integer", PartHour }, { L"{minute.integer", PartMinute }, { L"{second.integer", PartSecond } };
        for (const auto &Time : Times)
        {
            if (StartsWith(Token, Time.Prefix))
            {
                if (!(Request & Time.Part))
                    return Reject;
                Covered |= Time.Part;
                return 0;
            }
        }
        if (Token == L"{openbrace}" || Token == L"{closebrace}")
            return 0;
        if (StartsWith(Token, L"{era."))
            return 5;
        if (StartsWith(Token, L"{period."))
            return 15;
        return Reject;
    }

    /* Candidates that carry exactly the requested parts, closest first, unrequested forms rewritten */
    GL_STRINGS
    ResolvePatterns(
        _In_ DWORD Request,
        _In_ const GL_STRINGS &Candidates)
    {
        GL_STRINGS Result;
        INT64 Best = 0x7FFFFFFE;

        for (const std::wstring &Candidate : Candidates)
        {
            std::wstring Rewritten;
            DWORD Covered = 0;
            INT64 Sum = 0;
            bool Rejected = false;

            WalkTokens(Candidate, [&](std::wstring_view Piece, bool Token)
            {
                std::wstring Replacement;
                INT32 Cost;

                if (Rejected)
                    return;
                if (!Token)
                {
                    Rewritten += Piece;
                    return;
                }
                Cost = MatchToken(Piece, Request, Covered, Replacement);
                if (Cost == INT32_MAX || Cost > Best)
                {
                    Rejected = true;
                    return;
                }
                Sum += Cost;
                Rewritten += Replacement;
            });
            if (Rejected || (Request & Covered) != Request || Sum > Best)
                continue;
            if (Sum < Best)
            {
                Result.clear();
                Best = Sum;
            }
            AppendUnique(Result, Rewritten);
        }
        return Result;
    }

    /* Removes the period token and its surrounding literal text */
    std::wstring
    DropPeriod(
        _In_ const std::wstring &Pattern)
    {
        std::wstring Result = Pattern;
        size_t Search = 0;

        for (;;)
        {
            size_t Token = Result.find(L"{period", Search);
            if (Token == std::wstring::npos)
                break;
            size_t Start = Result.rfind(L'}', Token);
            Start = Start == std::wstring::npos ? 0 : Start + 1;
            size_t Close = Result.find(L'}', Token);
            if (Close == std::wstring::npos)
                break;
            size_t End = Result.find(L'{', Close + 1);
            if (End == std::wstring::npos)
                End = Result.size();
            Result.erase(Start, End - Start);
            Search = Start;
        }
        return Result;
    }

    enum class FIELD
    {
        Literal,
        Era,
        Year,
        Month,
        Day,
        DayOfWeek,
        Period,
        Hour,
        Minute,
        Second,
        Zone
    };

    enum class FORM
    {
        None,
        Integer,
        Full,
        Abbreviated,
        SoloFull,
        SoloAbbreviated
    };

    struct PIECE
    {
        FIELD Field = FIELD::Literal;
        FORM Form = FORM::None;
        INT32 Digits = 0;
        bool HasDigits = false;
        std::wstring Text;
    };

    /* Parses one {type.form(n)} token */
    HRESULT
    ParsePiece(
        _In_ std::wstring_view Body,
        _Out_ PIECE &Piece)
    {
        static const struct
        {
            PCWSTR Name;
            FIELD Field;
        } Fields[] = { { L"era", FIELD::Era }, { L"year", FIELD::Year }, { L"month", FIELD::Month }, { L"day", FIELD::Day },
                       { L"dayofweek", FIELD::DayOfWeek }, { L"period", FIELD::Period }, { L"hour", FIELD::Hour },
                       { L"minute", FIELD::Minute }, { L"second", FIELD::Second }, { L"timezone", FIELD::Zone } };
        static const struct
        {
            PCWSTR Name;
            FORM Form;
        } Forms[] = { { L"integer", FORM::Integer }, { L"full", FORM::Full }, { L"abbreviated", FORM::Abbreviated },
                      { L"solo.full", FORM::SoloFull }, { L"solo.abbreviated", FORM::SoloAbbreviated } };
        size_t Dot = Body.find(L'.');
        std::wstring_view Type;
        std::wstring_view Rest;

        if (Dot == std::wstring_view::npos)
            return E_INVALIDARG;
        Type = Body.substr(0, Dot);
        Rest = Body.substr(Dot + 1);
        Piece = PIECE();
        for (const auto &Entry : Fields)
        {
            if (Type == Entry.Name)
                Piece.Field = Entry.Field;
        }
        if (Piece.Field == FIELD::Literal)
            return E_INVALIDARG;
        if (Rest.size() >= 3 && Rest[Rest.size() - 3] == L'(' && Rest.back() == L')' && Rest[Rest.size() - 2] >= L'1' && Rest[Rest.size() - 2] <= L'9')
        {
            Piece.Digits = Rest[Rest.size() - 2] - L'0';
            Piece.HasDigits = true;
            Rest.remove_suffix(3);
        }
        for (const auto &Entry : Forms)
        {
            if (Rest == Entry.Name)
                Piece.Form = Entry.Form;
        }
        if (Piece.Form == FORM::None)
            return E_INVALIDARG;
        if (Piece.Form == FORM::Integer && !Piece.HasDigits)
            Piece.Digits = 1;
        return S_OK;
    }

    HRESULT
    ParsePattern(
        _In_ std::wstring_view Pattern,
        _Out_ std::vector<PIECE> &Pieces)
    {
        HRESULT Status = S_OK;
        bool Real = false;

        Pieces.clear();
        WalkTokens(Pattern, [&](std::wstring_view Piece, bool Token)
        {
            PIECE Item;

            if (FAILED(Status))
                return;
            if (!Token || Piece == L"{openbrace}" || Piece == L"{closebrace}")
            {
                Item.Text = !Token ? std::wstring(Piece) : std::wstring(Piece == L"{openbrace}" ? L"{" : L"}");
                if (!Pieces.empty() && Pieces.back().Field == FIELD::Literal)
                    Pieces.back().Text += Item.Text;
                else
                    Pieces.push_back(std::move(Item));
                return;
            }
            Status = ParsePiece(Piece.substr(1, Piece.size() - 2), Item);
            if (SUCCEEDED(Status))
            {
                Pieces.push_back(std::move(Item));
                Real = true;
            }
        });
        if (FAILED(Status) || !Real)
            return GlOriginate(E_INVALIDARG, L"formatTemplate");
        return S_OK;
    }

    std::once_flag GannenOnce;
    bool UseGannen = false;

    VOID
    CheckGannen()
    {
        std::call_once(GannenOnce, []
        {
            WCHAR Buffer[3] = {};
            UseGannen = GetCalendarInfoEx(L"ja-JP", CAL_JAPAN, nullptr, 0x3D, Buffer, ARRAYSIZE(Buffer), nullptr) == 0 || Buffer[0] != L'1';
        });
    }

    BOOL
    CALLBACK
    CollectTimeFormat(
        _In_ LPWSTR Format,
        _In_ LPARAM Context)
    {
        reinterpret_cast<GL_STRINGS *>(Context)->emplace_back(Format);
        return TRUE;
    }

    std::wstring
    UserLocaleName()
    {
        WCHAR Name[LOCALE_NAME_MAX_LENGTH] = {};

        GetUserDefaultLocaleName(Name, ARRAYSIZE(Name));
        return Name;
    }

    class DateTimeFormatter final : public rt::Object<DateTimeFormatter, wgd::IDateTimeFormatter, wgd::IDateTimeFormatter2>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Globalization.DateTimeFormatting.DateTimeFormatter"; }

        /**
         * @brief
         * Builds the formatter. Calendar and Clock may be empty for the locale defaults;
         * Template is either a template or a pattern when Flags is zero.
         */
        HRESULT
        Initialize(
            _In_ std::wstring_view Template,
            _In_ DWORD Flags,
            _In_ GL_STRINGS Languages,
            _In_ std::wstring Region,
            _In_ std::wstring_view CalendarName,
            _In_ std::wstring_view ClockName,
            _In_ bool ShortTimeClock)
        {
            HRESULT Status;

            m_Languages = std::move(Languages);
            m_Region = std::move(Region);
            if (!CalendarName.empty())
            {
                m_CalId = GlCalendarFromName(CalendarName);
                if (m_CalId == (CALID)-1)
                    return GlOriginate(E_INVALIDARG, L"calendar");
                if (ClockName != L"24HourClock" && ClockName != L"12HourClock")
                    return GlOriginate(E_INVALIDARG, L"clock");
                Status = GlBestCalendarLocale(m_Languages, m_CalId, m_Locale);
                if (FAILED(Status))
                    return Status;
                m_CalendarName = CalendarName;
                m_ClockName = ClockName;
            }
            else
            {
                Status = GlBestLocale(m_Languages, m_Locale);
                if (FAILED(Status))
                    return Status;
                m_CalId = GlDefaultCalendar(m_Locale);
                m_CalendarName = GlCalendarName(m_CalId);
                std::wstring Picture = GlLocaleString(m_Locale.Nls, ShortTimeClock ? LOCALE_SSHORTTIME : LOCALE_STIMEFORMAT);
                m_ClockName = Is24HourPicture(Picture) ? L"24HourClock" : L"12HourClock";
            }

            if (Flags == 0)
            {
                HRESULT TemplateStatus;
                if (Template.find(L'\0') != std::wstring_view::npos)
                    return GlOriginate(E_INVALIDARG, L"formatTemplate");
                if (ParseTemplate(Template, Flags, TemplateStatus))
                {
                    if (FAILED(TemplateStatus))
                        return TemplateStatus;
                }
                else
                {
                    Flags = 0;
                }
            }
            m_Flags = Flags;
            if (m_Flags == 0)
            {
                m_Patterns.assign(1, std::wstring(Template));
                m_WorkingCalendar = m_CalendarName;
            }
            else
            {
                Status = ComputePatterns();
                if (FAILED(Status))
                    return Status;
            }
            if (m_Patterns.empty())
                return E_BOUNDS;
            return BuildPattern();
        }

        /* IDateTimeFormatter */
        STDMETHODIMP
        get_Languages(
            _Outptr_ wfc::IVectorView<HSTRING> **Value) override
        {
            return GlCreateStringView(m_Languages, Value);
        }

        STDMETHODIMP
        get_GeographicRegion(
            _Out_ HSTRING *Value) override
        {
            return rt::MakeString(m_Region, Value);
        }

        STDMETHODIMP
        get_Calendar(
            _Out_ HSTRING *Value) override
        {
            return rt::MakeString(m_CalendarName, Value);
        }

        STDMETHODIMP
        get_Clock(
            _Out_ HSTRING *Value) override
        {
            return rt::MakeString(m_ClockName, Value);
        }

        STDMETHODIMP
        get_NumeralSystem(
            _Out_ HSTRING *Value) override
        {
            return m_Calendar->get_NumeralSystem(Value);
        }

        STDMETHODIMP
        put_NumeralSystem(
            _In_ HSTRING Value) override
        {
            return m_Calendar->put_NumeralSystem(Value);
        }

        STDMETHODIMP
        get_Patterns(
            _Outptr_ wfc::IVectorView<HSTRING> **Value) override
        {
            return GlCreateStringView(m_Patterns, Value);
        }

        STDMETHODIMP
        get_Template(
            _Out_ HSTRING *Value) override
        {
            std::wstring Text;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            try
            {
                for (const TEMPLATE_PART &Part : TemplateParts)
                {
                    if ((m_Flags & Part.Flag) == Part.Flag)
                    {
                        if (!Text.empty())
                            Text += L' ';
                        Text += Part.Name;
                    }
                }
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return rt::MakeString(Text, Value);
        }

        STDMETHODIMP
        Format(
            _In_ wf::DateTime Value,
            _Out_ HSTRING *Result) override
        {
            return Render(Value, nullptr, Result);
        }

        STDMETHODIMP
        get_IncludeYear(
            _Out_ wgd::YearFormat *Value) override
        {
            return Include(Value, { { PartYear, 1 }, { PartYearAbbreviated, 2 }, { PartYearFull, 3 } });
        }

        STDMETHODIMP
        get_IncludeMonth(
            _Out_ wgd::MonthFormat *Value) override
        {
            return Include(Value, { { PartMonth, 1 }, { PartMonthAbbreviated, 2 }, { PartMonthFull, 3 }, { PartMonthNumeric, 4 } });
        }

        STDMETHODIMP
        get_IncludeDayOfWeek(
            _Out_ wgd::DayOfWeekFormat *Value) override
        {
            return Include(Value, { { PartDayOfWeek, 1 }, { PartDayOfWeekAbbreviated, 2 }, { PartDayOfWeekFull, 3 } });
        }

        STDMETHODIMP
        get_IncludeDay(
            _Out_ wgd::DayFormat *Value) override
        {
            return Include(Value, { { PartDay, 1 } });
        }

        STDMETHODIMP
        get_IncludeHour(
            _Out_ wgd::HourFormat *Value) override
        {
            return Include(Value, { { PartHour, 1 } });
        }

        STDMETHODIMP
        get_IncludeMinute(
            _Out_ wgd::MinuteFormat *Value) override
        {
            return Include(Value, { { PartMinute, 1 } });
        }

        STDMETHODIMP
        get_IncludeSecond(
            _Out_ wgd::SecondFormat *Value) override
        {
            return Include(Value, { { PartSecond, 1 } });
        }

        STDMETHODIMP
        get_ResolvedLanguage(
            _Out_ HSTRING *Value) override
        {
            rt::String Numerals;
            HRESULT Status;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            Status = m_Calendar->get_NumeralSystem(Numerals.Put());
            if (FAILED(Status))
                return Status;
            try
            {
                return rt::MakeString(GlResolvedLanguage(m_Locale, m_CalId, rt::View(Numerals.Get())), Value);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        get_ResolvedGeographicRegion(
            _Out_ HSTRING *Value) override
        {
            return rt::MakeString(L"ZZ", Value);
        }

        /* IDateTimeFormatter2 */
        STDMETHODIMP
        FormatUsingTimeZone(
            _In_ wf::DateTime Datetime,
            _In_ HSTRING TimeZoneId,
            _Out_ HSTRING *Result) override
        {
            if (!TimeZoneId)
                return GlOriginate(E_INVALIDARG, L"timeZone");
            return Render(Datetime, TimeZoneId, Result);
        }

        /* Applies the -u-nu- extension of the locale, as the Languages constructor does */
        HRESULT
        ApplyLocaleNumerals()
        {
            std::wstring Numerals = GlUnicodeKeyword(m_Locale.Language, L"nu");

            if (Numerals.empty())
                return S_OK;
            return m_Calendar->put_NumeralSystem(rt::StringReference(Numerals).Get());
        }

    private:
        template <class Enum>
        HRESULT
        Include(
            _Out_ Enum *Value,
            _In_ std::initializer_list<std::pair<DWORD, INT32>> Map) const
        {
            INT32 Found = 0;
            int Count = 0;

            if (!Value)
                return E_POINTER;
            for (const auto &Entry : Map)
            {
                if (m_Flags & Entry.first)
                {
                    Found = Entry.second;
                    Count++;
                }
            }
            if (Count > 1)
                return E_UNEXPECTED;
            *Value = (Enum)Found;
            return S_OK;
        }

        /* Swaps the marks of an LTR pattern for he and he-IL outside the Hebrew calendar */
        VOID
        VerifyMarks(
            _Inout_ std::wstring &Pattern) const
        {
            if (!m_CheckScript)
                return;
            if (std::any_of(Pattern.begin(), Pattern.end(), IsHebrewText) || HasNameToken(Pattern))
                return;
            for (WCHAR &Ch : Pattern)
            {
                if (Ch == Ltr)
                    Ch = Rtl;
                else if (Ch == Rtl)
                    Ch = Ltr;
            }
        }

        std::wstring
        SelectSuffix(
            _In_ const SUFFIX_PATTERN *Table,
            _In_ size_t Count,
            _In_ PCWSTR Replacement) const
        {
            std::wstring Pattern = L"{}";
            std::wstring Result;
            size_t Hole;

            for (size_t Index = 0; Index < Count; Index++)
            {
                if (ListHasNoCase(Table[Index].Locales, m_Locale.Nls) && (!Table[Index].Calendar || m_WorkingCalendar == Table[Index].Calendar))
                {
                    Pattern = Table[Index].Pattern;
                    break;
                }
            }
            Hole = Pattern.find(L"{}");
            Result = Pattern.substr(0, Hole) + m_Mark + Replacement + m_Mark + Pattern.substr(Hole + 2);
            if (Result.empty() || Result[0] != m_Mark)
                Result.insert(Result.begin(), m_Mark);
            if (!Result.empty() && Result.back() == m_Mark)
                Result.pop_back();
            VerifyMarks(Result);
            return Result;
        }

        /* Date pictures of one CALTYPE, the user override first for the user's own calendar */
        VOID
        AppendNlsPatterns(
            _Inout_ GL_STRINGS &Out,
            _In_ CALTYPE Type) const
        {
            GL_STRINGS Batch;
            GL_STRINGS Pictures;
            DWORD UserCalendar = 0;

            if (GlEqualNoCase(m_Locale.Nls, UserLocaleName()) && GlLocaleNumber(m_Locale.Nls, LOCALE_ICALENDARTYPE, UserCalendar) &&
                UserCalendar == m_WorkingId && (Type == CAL_SLONGDATE || Type == CAL_SSHORTDATE))
            {
                std::wstring Override = GlLocaleString(m_Locale.Nls, Type == CAL_SLONGDATE ? LOCALE_SLONGDATE : LOCALE_SSHORTDATE);
                if (!Override.empty())
                    Pictures.push_back(std::move(Override));
            }
            for (std::wstring &Value : GlCalendarValues(m_Locale.Nls, m_WorkingId, Type))
                Pictures.push_back(std::move(Value));
            for (const std::wstring &Picture : Pictures)
            {
                std::wstring Pattern = PatternFromPicture(Picture, m_Mark, m_WorkingId);
                VerifyMarks(Pattern);
                AppendUnique(Batch, Pattern);
            }
            for (const std::wstring &Pattern : Batch)
                Out.push_back(Pattern);
        }

        GL_STRINGS
        AllDatePatterns() const
        {
            GL_STRINGS All;

            AppendNlsPatterns(All, CAL_SLONGDATE);
            AppendNlsPatterns(All, CAL_SSHORTDATE);
            AppendNlsPatterns(All, CAL_SYEARMONTH);
            AppendNlsPatterns(All, CAL_SMONTHDAY);
            AppendNlsPatterns(All, 0x3A);
            return All;
        }

        std::wstring
        ZoneToken() const
        {
            if (m_Flags & PartZoneFull)
                return L"{timezone.full}";
            return L"{timezone.abbreviated}";
        }

        HRESULT
        TimePatterns(
            _In_ bool Long,
            _Out_ GL_STRINGS &Out) const
        {
            GL_STRINGS Pictures;
            bool Want24 = m_ClockName == L"24HourClock";

            Out.clear();
            if (!EnumTimeFormatsEx(CollectTimeFormat, m_Locale.Nls.c_str(), Long ? 0 : TIME_NOSECONDS, (LPARAM)&Pictures))
            {
                DWORD Error = GetLastError();
                return Error ? HRESULT_FROM_WIN32(Error) : E_FAIL;
            }
            if (Pictures.empty())
                return E_FAIL;
            for (const std::wstring &Picture : Pictures)
            {
                if (Is24HourPicture(Picture) == Want24)
                    AppendUnique(Out, PatternFromPicture(Picture, Ltr, CAL_GREGORIAN));
            }
            if (Out.empty())
            {
                std::wstring Fallback = L"\u200E{hour.integer}\u200E:\u200E{minute.integer(2)}";
                if (Long)
                    Fallback += L"\u200E:\u200E{second.integer(2)}";
                if (!Want24)
                    Fallback += L"\u200E \u200E{period.abbreviated}";
                Out.push_back(Fallback);
            }
            if (m_Flags & GroupZone)
            {
                for (std::wstring &Pattern : Out)
                {
                    WCHAR First = Pattern.empty() ? Ltr : Pattern[0];
                    Pattern = Pattern + First + L' ' + First + ZoneToken();
                    VerifyMarks(Pattern);
                }
            }
            return S_OK;
        }

        /* Rewrites hour and minute patterns for an hour only request */
        static
        std::wstring
        HourOnly(
            _In_ const std::wstring &Pattern,
            _In_ bool Clock24)
        {
            size_t Minute = Pattern.find(L"{minute.integer");
            size_t MinuteEnd = Minute == std::wstring::npos ? Minute : Pattern.find(L'}', Minute);

            if (MinuteEnd == std::wstring::npos)
                return Pattern;
            if (Clock24)
                return Pattern.substr(0, Minute) + L"00" + Pattern.substr(MinuteEnd + 1);

            size_t Hour = Pattern.find(L"{hour.integer");
            size_t HourEnd = Hour == std::wstring::npos ? Hour : Pattern.find(L'}', Hour);
            if (HourEnd == std::wstring::npos || HourEnd > Minute)
                return Pattern;
            return Pattern.substr(0, HourEnd + 1) + Pattern.substr(MinuteEnd + 1);
        }

        HRESULT
        DatePatterns(
            _Out_ GL_STRINGS &Out) const
        {
            DWORD Year = m_Flags & GroupYear;
            DWORD Month = m_Flags & GroupMonth;
            DWORD Day = m_Flags & PartDay;
            DWORD Week = m_Flags & GroupDayOfWeek;
            std::wstring Mark(1, m_Mark);

            Out.clear();
            if (!Year && !Month && Week)
            {
                if (Day)
                {
                    const std::wstring &Nls = m_Locale.Nls;
                    if (HasPrefixNoCase(Nls, L"da") || HasPrefixNoCase(Nls, L"de"))
                        Out.push_back(L"\u200E{day.integer}. \u200E{dayofweek.abbreviated}");
                    else if (HasPrefixNoCase(Nls, L"ja"))
                        Out.push_back(L"\u200E{day.integer}\u65E5 \u200E({dayofweek.abbreviated}\u200E)");
                    else if (HasPrefixNoCase(Nls, L"zh"))
                        Out.push_back(L"\u200E{day.integer}\u65E5 \u200E({dayofweek.full}\u200E)");
                    else if (HasPrefixNoCase(Nls, L"ko"))
                        Out.push_back(L"\u200E{day.integer}\uC77C \u200E({dayofweek.full}\u200E)");
                    else
                        Out.push_back(Mark + L"{dayofweek.abbreviated}" + Mark + L" " + Mark + L"{day.integer}");
                }
                else
                {
                    Out.push_back(Mark + ((Week & PartDayOfWeekAbbreviated) ? L"{dayofweek.abbreviated}" : L"{dayofweek.full}"));
                }
                return S_OK;
            }
            if (!(m_Flags & GroupDate))
            {
                if (m_Flags & PartLongDate)
                    AppendNlsPatterns(Out, CAL_SLONGDATE);
                else if (m_Flags & PartShortDate)
                    AppendNlsPatterns(Out, CAL_SSHORTDATE);
                return S_OK;
            }

            std::wstring Default = Mark;
            if (Week)
                Default += L"{dayOfWeek.full}, ";
            if (Year)
            {
                Default += L"{year.full}-";
                if (Month && Day)
                    Default += L"{month.integer}-{day.integer}";
                else if (Month && !Week)
                    Default += L"{month.integer}";
                else
                    return GlOriginate(E_INVALIDARG, L"formatTemplate");
            }
            else if (Month && Day)
            {
                Default += L"{month.abbreviated} {day.integer}";
            }
            else
            {
                return GlOriginate(E_INVALIDARG, L"formatTemplate");
            }

            DWORD Request = m_Flags & GroupDate;
            if ((Request & PartMonthAbbreviated) && !Week)
            {
                if (HasPrefixNoCase(m_Locale.Nls, L"ja") || HasPrefixNoCase(m_Locale.Nls, L"ko"))
                    Request = (Request & ~PartMonthAbbreviated) | PartMonthFull;
                else if (HasPrefixNoCase(m_Locale.Nls, L"zh"))
                    Request = (Request & ~PartMonthAbbreviated) | PartMonthNumeric;
            }

            GL_STRINGS All = AllDatePatterns();
            GL_STRINGS Found = ResolvePatterns(Request, All);
            if (Found.empty() && (Request & GroupDayOfWeek))
            {
                for (const std::wstring &Base : ResolvePatterns(Request & ~GroupDayOfWeek, All))
                {
                    Found.push_back(Mark + ((Request & PartDayOfWeekAbbreviated) ? L"{dayofweek.abbreviated}" : L"{dayofweek.full}") +
                                    Mark + L", " + Base);
                }
            }
            if (Found.empty())
                Found = ResolvePatterns(Request, GL_STRINGS{ Default });
            for (const std::wstring &Pattern : Found)
                AppendUnique(Out, Pattern);
            return S_OK;
        }

        /* Patterns for a single constituent, or false when the template has more */
        bool
        SinglePattern(
            _Out_ std::wstring &Pattern) const
        {
            std::wstring Mark(1, m_Mark);

            switch (m_Flags)
            {
                case PartDayOfWeek:
                case PartDayOfWeekFull:
                    Pattern = Mark + L"{dayofweek.solo.full}";
                    return true;
                case PartDayOfWeekAbbreviated:
                    Pattern = Mark + L"{dayofweek.solo.abbreviated}";
                    return true;
                case PartMonth:
                case PartMonthFull:
                    Pattern = Mark + L"{month.solo.full}";
                    return true;
                case PartMonthAbbreviated:
                    Pattern = Mark + L"{month.solo.abbreviated}";
                    return true;
                case PartMonthNumeric:
                    Pattern = Mark + L"{month.integer}";
                    return true;
                case PartYear:
                case PartYearFull:
                    Pattern = SelectSuffix(YearPatterns, ARRAYSIZE(YearPatterns), L"{year.full}");
                    return true;
                case PartYearAbbreviated:
                    Pattern = SelectSuffix(YearPatterns, ARRAYSIZE(YearPatterns), L"{year.abbreviated}");
                    return true;
                case PartDay:
                    Pattern = SelectSuffix(DayPatterns, ARRAYSIZE(DayPatterns), L"{day.integer}");
                    return true;
                case PartZone:
                case PartZoneAbbreviated:
                case PartZoneFull:
                    Pattern = Mark + ZoneToken();
                    return true;
                default:
                    return false;
            }
        }

        HRESULT
        ComputePatterns()
        {
            DWORD Layout = 0;
            bool HasDate = (m_Flags & (GroupDate | PartLongDate | PartShortDate)) != 0;
            std::wstring Single;
            GL_STRINGS Dates;
            GL_STRINGS Times;
            HRESULT Status;

            m_Mark = (GlLocaleNumber(m_Locale.Nls, LOCALE_IREADINGLAYOUT, Layout) && Layout == 1) ? Rtl : Ltr;
            m_CheckScript = (m_Locale.Nls == L"he" || m_Locale.Nls == L"he-IL") && m_CalendarName != L"HebrewCalendar";
            m_WorkingCalendar = m_CalendarName;
            m_WorkingId = m_CalId;
            if (!HasDate)
            {
                GL_LOCALE Plain;
                m_WorkingCalendar = L"GregorianCalendar";
                m_WorkingId = CAL_GREGORIAN;
                if (SUCCEEDED(GlBestLocale(m_Languages, Plain)))
                    m_Locale = Plain;
            }

            m_Patterns.clear();
            if (SinglePattern(Single))
            {
                m_Patterns.push_back(Single);
                return S_OK;
            }

            if (HasDate)
            {
                Status = DatePatterns(Dates);
                if (FAILED(Status))
                    return Status;
            }

            DWORD Clock = m_Flags & GroupTime;
            if (Clock == GroupTime)
            {
                Status = TimePatterns(true, Times);
            }
            else if (Clock == (PartHour | PartMinute))
            {
                Status = TimePatterns(false, Times);
            }
            else if (Clock == PartHour)
            {
                Status = TimePatterns(false, Times);
                for (std::wstring &Pattern : Times)
                    Pattern = HourOnly(Pattern, m_ClockName == L"24HourClock");
            }
            else if (Clock != 0)
            {
                return GlOriginate(E_INVALIDARG, L"formatTemplate");
            }
            else if (m_Flags & PartLongTime)
            {
                Status = TimePatterns(true, Times);
            }
            else if (m_Flags & PartShortTime)
            {
                Status = TimePatterns(false, Times);
            }
            else if (m_Flags & GroupZone)
            {
                return GlOriginate(E_INVALIDARG, L"formatTemplate");
            }
            else
            {
                Status = S_OK;
            }
            if (FAILED(Status))
                return Status;
            if (m_Flags & PartNoPeriod)
            {
                for (std::wstring &Pattern : Times)
                    Pattern = DropPeriod(Pattern);
            }

            if (Times.empty())
            {
                m_Patterns = std::move(Dates);
                return S_OK;
            }
            if (!HasDate)
            {
                m_Patterns = std::move(Times);
                return S_OK;
            }
            if (m_Flags & GroupDate)
            {
                bool Year = (m_Flags & GroupYear) != 0;
                bool Month = (m_Flags & GroupMonth) != 0;
                bool Day = (m_Flags & PartDay) != 0;
                bool Week = (m_Flags & GroupDayOfWeek) != 0;
                bool Allowed = (Month && Day) || (!Year && !Month && Week);

                if (!Allowed)
                    return GlOriginate(E_INVALIDARG, L"formatTemplate");
            }
            for (const std::wstring &Date : Dates)
            {
                WCHAR First = Date.empty() ? m_Mark : Date[0];
                for (const std::wstring &Time : Times)
                    m_Patterns.push_back(Date + First + L' ' + Time);
            }
            return S_OK;
        }

        HRESULT
        BuildPattern()
        {
            rt::String Numerals;
            HRESULT Status;
            bool TimeOnly = true;

            Status = ParsePattern(m_Patterns[0], m_Pieces);
            if (FAILED(Status))
                return Status;
            Status = GlCreateCalendar(m_Languages, m_WorkingCalendar.c_str(), m_ClockName.c_str(), m_Calendar.Put());
            if (FAILED(Status))
                return Status;
            if (m_WorkingCalendar == L"JapaneseCalendar")
                CheckGannen();

            for (const PIECE &Piece : m_Pieces)
            {
                if (Piece.Field != FIELD::Literal && Piece.Field != FIELD::Period && Piece.Field != FIELD::Hour &&
                    Piece.Field != FIELD::Minute && Piece.Field != FIELD::Second)
                {
                    TimeOnly = false;
                }
            }
            if (TimeOnly && SUCCEEDED(m_Calendar->get_NumeralSystem(Numerals.Put())) && rt::View(Numerals.Get()) == L"Hebr")
                m_Calendar->put_NumeralSystem(rt::StringReference(L"Latn").Get());
            m_HasYearWord = m_Patterns[0].find(L'\u5E74') != std::wstring::npos;
            return S_OK;
        }

        static
        HRESULT
        Append(
            _Inout_ std::wstring &Out,
            _In_ HRESULT Status,
            _In_ rt::String &Text)
        {
            if (SUCCEEDED(Status))
                Out += rt::View(Text.Get());
            return Status;
        }

        HRESULT
        RenderPiece(
            _In_ wg::ICalendar *Calendar,
            _In_ const PIECE &Piece,
            _Inout_ std::wstring &Out) const
        {
            rt::String Text;
            INT32 Digits = Piece.Digits;
            bool Plain = Piece.Form == FORM::Full || Piece.Form == FORM::SoloFull;

            if (Plain && Piece.HasDigits)
                return GlOriginate(E_INVALIDARG, L"formatTemplate");
            switch (Piece.Field)
            {
                case FIELD::Era:
                    if (Piece.Form == FORM::Abbreviated)
                        return Append(Out, Calendar->EraAsString(Digits, Text.Put()), Text);
                    break;
                case FIELD::Year:
                    if (Piece.Form == FORM::Abbreviated && !(m_WorkingCalendar == L"JapaneseCalendar" && !Piece.HasDigits))
                        return Append(Out, Calendar->YearAsTruncatedString(Piece.HasDigits ? Digits : 2, Text.Put()), Text);
                    if (Piece.Form == FORM::Abbreviated || Piece.Form == FORM::Full)
                    {
                        INT32 Year = 0;
                        if (UseGannen && m_HasYearWord && m_WorkingCalendar == L"JapaneseCalendar" && SUCCEEDED(Calendar->get_Year(&Year)) && Year == 1)
                        {
                            Out += L'\u5143';
                            return S_OK;
                        }
                        if (Piece.HasDigits && Piece.Form == FORM::Full)
                            return Append(Out, Calendar->YearAsPaddedString(Digits, Text.Put()), Text);
                        return Append(Out, Calendar->YearAsString(Text.Put()), Text);
                    }
                    break;
                case FIELD::Month:
                    switch (Piece.Form)
                    {
                        case FORM::Integer: return Append(Out, Calendar->MonthAsPaddedNumericString(Digits, Text.Put()), Text);
                        case FORM::Abbreviated: return Append(Out, Calendar->MonthAsString(Digits, Text.Put()), Text);
                        case FORM::Full: return Append(Out, Calendar->MonthAsFullString(Text.Put()), Text);
                        case FORM::SoloAbbreviated: return Append(Out, Calendar->MonthAsSoloString(Digits, Text.Put()), Text);
                        case FORM::SoloFull: return Append(Out, Calendar->MonthAsFullSoloString(Text.Put()), Text);
                        default: break;
                    }
                    break;
                case FIELD::Day:
                    if (Piece.Form == FORM::Integer)
                        return Append(Out, Calendar->DayAsPaddedString(Digits, Text.Put()), Text);
                    break;
                case FIELD::DayOfWeek:
                    switch (Piece.Form)
                    {
                        case FORM::Abbreviated: return Append(Out, Calendar->DayOfWeekAsString(Digits, Text.Put()), Text);
                        case FORM::Full: return Append(Out, Calendar->DayOfWeekAsFullString(Text.Put()), Text);
                        case FORM::SoloAbbreviated: return Append(Out, Calendar->DayOfWeekAsSoloString(Digits, Text.Put()), Text);
                        case FORM::SoloFull: return Append(Out, Calendar->DayOfWeekAsFullSoloString(Text.Put()), Text);
                        default: break;
                    }
                    break;
                case FIELD::Period:
                    if (Piece.Form == FORM::Abbreviated)
                        return Append(Out, Calendar->PeriodAsString(Digits, Text.Put()), Text);
                    break;
                case FIELD::Hour:
                    if (Piece.Form == FORM::Integer)
                        return Append(Out, Calendar->HourAsPaddedString(Digits, Text.Put()), Text);
                    break;
                case FIELD::Minute:
                    if (Piece.Form == FORM::Integer)
                        return Append(Out, Calendar->MinuteAsPaddedString(Digits, Text.Put()), Text);
                    break;
                case FIELD::Second:
                    if (Piece.Form == FORM::Integer)
                        return Append(Out, Calendar->SecondAsPaddedString(Digits, Text.Put()), Text);
                    break;
                case FIELD::Zone:
                {
                    rt::ComPtr<wg::ITimeZoneOnCalendar> Zone;
                    HRESULT Status = Calendar->QueryInterface(__uuidof(wg::ITimeZoneOnCalendar), Zone.PutVoid());
                    if (FAILED(Status))
                        return Status;
                    if (Piece.Form == FORM::Abbreviated)
                        return Append(Out, Zone->TimeZoneAsString(Digits, Text.Put()), Text);
                    if (Piece.Form == FORM::Full)
                        return Append(Out, Zone->TimeZoneAsFullString(Text.Put()), Text);
                    break;
                }
                default:
                    Out += Piece.Text;
                    return S_OK;
            }
            return GlOriginate(E_INVALIDARG, L"formatTemplate");
        }

        HRESULT
        Render(
            _In_ wf::DateTime Value,
            _In_opt_ HSTRING Zone,
            _Out_ HSTRING *Result)
        {
            rt::ComPtr<wg::ICalendar> Calendar;
            std::wstring Out;
            HRESULT Status;

            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            Status = m_Calendar->Clone(Calendar.Put());
            if (SUCCEEDED(Status) && Zone)
            {
                rt::ComPtr<wg::ITimeZoneOnCalendar> OnZone;
                Status = Calendar->QueryInterface(__uuidof(wg::ITimeZoneOnCalendar), OnZone.PutVoid());
                if (SUCCEEDED(Status))
                    Status = OnZone->ChangeTimeZone(Zone);
            }
            if (SUCCEEDED(Status))
                Status = Calendar->SetDateTime(Value);
            if (FAILED(Status))
                return Status;
            try
            {
                for (const PIECE &Piece : m_Pieces)
                {
                    Status = RenderPiece(Calendar.Get(), Piece, Out);
                    if (FAILED(Status))
                        return Status;
                }
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return rt::MakeString(Out, Result);
        }

        GL_STRINGS m_Languages;
        std::wstring m_Region = L"ZZ";
        GL_LOCALE m_Locale;
        CALID m_CalId = CAL_GREGORIAN;
        CALID m_WorkingId = CAL_GREGORIAN;
        std::wstring m_CalendarName;
        std::wstring m_WorkingCalendar;
        std::wstring m_ClockName;
        DWORD m_Flags = 0;
        WCHAR m_Mark = Ltr;
        bool m_CheckScript = false;
        bool m_HasYearWord = false;
        GL_STRINGS m_Patterns;
        std::vector<PIECE> m_Pieces;
        rt::ComPtr<wg::ICalendar> m_Calendar;
    };

    struct PARTS
    {
        wgd::YearFormat Year;
        wgd::MonthFormat Month;
        wgd::DayFormat Day;
        wgd::DayOfWeekFormat DayOfWeek;
        wgd::HourFormat Hour;
        wgd::MinuteFormat Minute;
        wgd::SecondFormat Second;
    };

    /* Template flags from the factory enums */
    HRESULT
    FlagsFromParts(
        _In_ const PARTS &Parts,
        _Out_ DWORD &Flags)
    {
        static const DWORD Years[] = { 0, PartYear, PartYearAbbreviated, PartYearFull };
        static const DWORD Months[] = { 0, PartMonth, PartMonthAbbreviated, PartMonthFull, PartMonthNumeric };
        static const DWORD Weeks[] = { 0, PartDayOfWeek, PartDayOfWeekAbbreviated, PartDayOfWeekFull };

        Flags = 0;
        if ((UINT32)Parts.Year >= ARRAYSIZE(Years))
            return GlOriginate(E_INVALIDARG, L"yearFormat");
        if ((UINT32)Parts.Month >= ARRAYSIZE(Months))
            return GlOriginate(E_INVALIDARG, L"monthFormat");
        if ((UINT32)Parts.Day > 1)
            return GlOriginate(E_INVALIDARG, L"dayFormat");
        if ((UINT32)Parts.DayOfWeek >= ARRAYSIZE(Weeks))
            return GlOriginate(E_INVALIDARG, L"dayOfWeekFormat");
        if ((UINT32)Parts.Hour > 1)
            return GlOriginate(E_INVALIDARG, L"hourFormat");
        if ((UINT32)Parts.Minute > 1)
            return GlOriginate(E_INVALIDARG, L"minuteFormat");
        if ((UINT32)Parts.Second > 1)
            return GlOriginate(E_INVALIDARG, L"secondFormat");
        Flags = Years[Parts.Year] | Months[Parts.Month] | Weeks[Parts.DayOfWeek];
        if (Parts.Day)
            Flags |= PartDay;
        if (Parts.Hour)
            Flags |= PartHour;
        if (Parts.Minute)
            Flags |= PartMinute;
        if (Parts.Second)
            Flags |= PartSecond;
        return Flags ? S_OK : E_INVALIDARG;
    }

    struct CONTEXT_ARGS
    {
        wfc::IIterable<HSTRING> *Languages = nullptr;
        bool HasLanguages = false;
        HSTRING Region = nullptr;
        HSTRING Calendar = nullptr;
        HSTRING Clock = nullptr;
        bool HasContext = false;
        bool LocaleNumerals = false;
    };

    HRESULT
    MakeFormatter(
        _In_ std::wstring_view Template,
        _In_ DWORD Flags,
        _In_ const CONTEXT_ARGS &Args,
        _Outptr_ wgd::IDateTimeFormatter **Result)
    {
        rt::ComPtr<DateTimeFormatter> Created;
        GL_STRINGS Languages;
        std::wstring Region = L"ZZ";
        HRESULT Status;

        if (!Result)
            return E_POINTER;
        *Result = nullptr;
        try
        {
            if (Args.HasLanguages)
            {
                if (!Args.Languages)
                    return GlOriginate(E_POINTER, L"languages");
                Status = GlReadLanguages(Args.Languages, Languages);
                if (FAILED(Status))
                    return Status;
            }
            else
            {
                Languages = GlUserLanguages();
            }
            if (Args.HasContext)
            {
                if (rt::HasEmbeddedNull(Args.Region) || !GlIsSupportedRegion(rt::View(Args.Region)))
                    return GlOriginate(E_INVALIDARG, L"geographicRegion");
                Region = rt::View(Args.Region);
                if (GlCalendarFromName(rt::View(Args.Calendar)) == (CALID)-1)
                    return GlOriginate(E_INVALIDARG, L"calendar");
            }
            Created = rt::Make<DateTimeFormatter>();
            if (!Created)
                return E_OUTOFMEMORY;
            Status = Created->Initialize(Template, Flags, std::move(Languages), std::move(Region),
                                         Args.HasContext ? rt::View(Args.Calendar) : std::wstring_view(),
                                         Args.HasContext ? rt::View(Args.Clock) : std::wstring_view(),
                                         Flags == 0 && Template.find(L"shorttime") != std::wstring_view::npos);
            if (SUCCEEDED(Status) && Args.LocaleNumerals)
                Status = Created->ApplyLocaleNumerals();
        }
        catch (HRESULT Error)
        {
            return Error;
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        if (FAILED(Status))
            return Status;
        *Result = static_cast<wgd::IDateTimeFormatter *>(Created.Detach());
        return S_OK;
    }

    HRESULT
    MakeFromParts(
        _In_ const PARTS &Parts,
        _In_ const CONTEXT_ARGS &Args,
        _Outptr_ wgd::IDateTimeFormatter **Result)
    {
        DWORD Flags;
        HRESULT Status;

        if (!Result)
            return E_POINTER;
        *Result = nullptr;
        Status = FlagsFromParts(Parts, Flags);
        if (FAILED(Status))
            return Status;
        return MakeFormatter(std::wstring_view(), Flags, Args, Result);
    }

    class DateTimeFormatterFactory final : public rt::ActivationFactory<DateTimeFormatterFactory, wgd::IDateTimeFormatterFactory, wgd::IDateTimeFormatterStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Globalization.DateTimeFormatting.DateTimeFormatter"; }

        STDMETHODIMP
        CreateDateTimeFormatter(
            _In_ HSTRING FormatTemplate,
            _Outptr_ wgd::IDateTimeFormatter **Result) override
        {
            return MakeFormatter(rt::View(FormatTemplate), 0, CONTEXT_ARGS(), Result);
        }

        STDMETHODIMP
        CreateDateTimeFormatterLanguages(
            _In_ HSTRING FormatTemplate,
            _In_ wfc::IIterable<HSTRING> *Languages,
            _Outptr_ wgd::IDateTimeFormatter **Result) override
        {
            CONTEXT_ARGS Args;

            Args.Languages = Languages;
            Args.HasLanguages = true;
            Args.LocaleNumerals = true;
            return MakeFormatter(rt::View(FormatTemplate), 0, Args, Result);
        }

        STDMETHODIMP
        CreateDateTimeFormatterContext(
            _In_ HSTRING FormatTemplate,
            _In_ wfc::IIterable<HSTRING> *Languages,
            _In_ HSTRING GeographicRegion,
            _In_ HSTRING Calendar,
            _In_ HSTRING Clock,
            _Outptr_ wgd::IDateTimeFormatter **Result) override
        {
            return MakeFormatter(rt::View(FormatTemplate), 0, Context(Languages, GeographicRegion, Calendar, Clock), Result);
        }

        STDMETHODIMP
        CreateDateTimeFormatterDate(
            _In_ wgd::YearFormat YearFormat,
            _In_ wgd::MonthFormat MonthFormat,
            _In_ wgd::DayFormat DayFormat,
            _In_ wgd::DayOfWeekFormat DayOfWeekFormat,
            _Outptr_ wgd::IDateTimeFormatter **Result) override
        {
            PARTS Parts{ YearFormat, MonthFormat, DayFormat, DayOfWeekFormat, wgd::HourFormat_None, wgd::MinuteFormat_None, wgd::SecondFormat_None };
            return MakeFromParts(Parts, CONTEXT_ARGS(), Result);
        }

        STDMETHODIMP
        CreateDateTimeFormatterTime(
            _In_ wgd::HourFormat HourFormat,
            _In_ wgd::MinuteFormat MinuteFormat,
            _In_ wgd::SecondFormat SecondFormat,
            _Outptr_ wgd::IDateTimeFormatter **Result) override
        {
            PARTS Parts{ wgd::YearFormat_None, wgd::MonthFormat_None, wgd::DayFormat_None, wgd::DayOfWeekFormat_None, HourFormat, MinuteFormat, SecondFormat };
            return MakeFromParts(Parts, CONTEXT_ARGS(), Result);
        }

        STDMETHODIMP
        CreateDateTimeFormatterDateTimeLanguages(
            _In_ wgd::YearFormat YearFormat,
            _In_ wgd::MonthFormat MonthFormat,
            _In_ wgd::DayFormat DayFormat,
            _In_ wgd::DayOfWeekFormat DayOfWeekFormat,
            _In_ wgd::HourFormat HourFormat,
            _In_ wgd::MinuteFormat MinuteFormat,
            _In_ wgd::SecondFormat SecondFormat,
            _In_ wfc::IIterable<HSTRING> *Languages,
            _Outptr_ wgd::IDateTimeFormatter **Result) override
        {
            PARTS Parts{ YearFormat, MonthFormat, DayFormat, DayOfWeekFormat, HourFormat, MinuteFormat, SecondFormat };
            CONTEXT_ARGS Args;

            Args.Languages = Languages;
            Args.HasLanguages = true;
            return MakeFromParts(Parts, Args, Result);
        }

        STDMETHODIMP
        CreateDateTimeFormatterDateTimeContext(
            _In_ wgd::YearFormat YearFormat,
            _In_ wgd::MonthFormat MonthFormat,
            _In_ wgd::DayFormat DayFormat,
            _In_ wgd::DayOfWeekFormat DayOfWeekFormat,
            _In_ wgd::HourFormat HourFormat,
            _In_ wgd::MinuteFormat MinuteFormat,
            _In_ wgd::SecondFormat SecondFormat,
            _In_ wfc::IIterable<HSTRING> *Languages,
            _In_ HSTRING GeographicRegion,
            _In_ HSTRING Calendar,
            _In_ HSTRING Clock,
            _Outptr_ wgd::IDateTimeFormatter **Result) override
        {
            PARTS Parts{ YearFormat, MonthFormat, DayFormat, DayOfWeekFormat, HourFormat, MinuteFormat, SecondFormat };
            return MakeFromParts(Parts, Context(Languages, GeographicRegion, Calendar, Clock), Result);
        }

        STDMETHODIMP
        get_LongDate(
            _Outptr_ wgd::IDateTimeFormatter **Value) override
        {
            return MakeFormatter(L"longdate", 0, CONTEXT_ARGS(), Value);
        }

        STDMETHODIMP
        get_LongTime(
            _Outptr_ wgd::IDateTimeFormatter **Value) override
        {
            return MakeFormatter(L"longtime", 0, CONTEXT_ARGS(), Value);
        }

        STDMETHODIMP
        get_ShortDate(
            _Outptr_ wgd::IDateTimeFormatter **Value) override
        {
            return MakeFormatter(L"shortdate", 0, CONTEXT_ARGS(), Value);
        }

        STDMETHODIMP
        get_ShortTime(
            _Outptr_ wgd::IDateTimeFormatter **Value) override
        {
            return MakeFormatter(L"shorttime", 0, CONTEXT_ARGS(), Value);
        }

    private:
        static
        CONTEXT_ARGS
        Context(
            _In_ wfc::IIterable<HSTRING> *Languages,
            _In_ HSTRING Region,
            _In_ HSTRING Calendar,
            _In_ HSTRING Clock)
        {
            CONTEXT_ARGS Args;

            Args.Languages = Languages;
            Args.HasLanguages = true;
            Args.Region = Region;
            Args.Calendar = Calendar;
            Args.Clock = Clock;
            Args.HasContext = true;
            return Args;
        }
    };
}

HRESULT
GlCreateDateTimeFormatterFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<DateTimeFormatterFactory>(Factory);
}
