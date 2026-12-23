/*
 * PROJECT:     ReactOS Modern Resource Technology
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Qualifier context, per qualifier scoring and candidate ranking
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "mrmcorer.hpp"

#include <algorithm>
#include <cwchar>
#include <optional>

namespace
{
    const wchar_t *const QualifierNames[MrmQualifierCount] = {
        L"Language", L"Contrast", L"Scale", L"HomeRegion", L"TargetSize", L"LayoutDirection",
        L"Theme", L"AlternateForm", L"DXFeatureLevel", L"Configuration", L"DeviceFamily", L"Custom",
    };

    std::mutex OverrideLock;
    std::optional<std::wstring> OverrideValues[MrmQualifierCount];

    /* Scores are kept in thousandths, truncated the way the file's fallback scores are */
    constexpr int FullScore = 1000;

    int
    Thousandths(
        _In_ double Value)
    {
        if (Value <= 0)
            return 0;
        return static_cast<int>(Value * FullScore + 1e-6);
    }

    bool
    ParseNumber(
        _In_ std::wstring_view Text,
        _Out_ int *Value)
    {
        *Value = 0;
        if (Text.empty() || Text.size() > 9)
            return false;
        for (WCHAR Char : Text)
        {
            if (Char < L'0' || Char > L'9')
                return false;
            *Value = *Value * 10 + (Char - L'0');
        }
        return true;
    }

    std::wstring_view
    Trim(
        _In_ std::wstring_view Text)
    {
        while (!Text.empty() && (Text.front() == L' ' || Text.front() == L'\t'))
            Text.remove_prefix(1);
        while (!Text.empty() && (Text.back() == L' ' || Text.back() == L'\t'))
            Text.remove_suffix(1);
        return Text;
    }

    /* A BCP 47 tag reduced to the parts that matter for matching */
    struct LANGUAGE_TAG
    {
        std::wstring Language;
        std::wstring Script;
        std::wstring Region;
    };

    bool
    IsAlpha(
        _In_ std::wstring_view Text)
    {
        for (WCHAR Char : Text)
        {
            if (!((Char >= L'a' && Char <= L'z') || (Char >= L'A' && Char <= L'Z')))
                return false;
        }
        return !Text.empty();
    }

    bool
    IsDigits(
        _In_ std::wstring_view Text)
    {
        for (WCHAR Char : Text)
        {
            if (Char < L'0' || Char > L'9')
                return false;
        }
        return !Text.empty();
    }

    std::wstring
    Lower(
        _In_ std::wstring_view Text)
    {
        std::wstring Result(Text);
        for (WCHAR &Char : Result)
            Char = static_cast<WCHAR>(towlower(Char));
        return Result;
    }

    /* Script a language is written in when its tag names none; languages written in several have none */
    const wchar_t *
    UsualScript(
        _In_ const std::wstring &Language)
    {
        static const struct
        {
            const wchar_t *Language;
            const wchar_t *Script;
        } Table[] = {
            { L"ar", L"arab" }, { L"fa", L"arab" }, { L"ur", L"arab" }, { L"he", L"hebr" }, { L"el", L"grek" },
            { L"ru", L"cyrl" }, { L"uk", L"cyrl" }, { L"bg", L"cyrl" }, { L"be", L"cyrl" }, { L"mk", L"cyrl" },
            { L"kk", L"cyrl" }, { L"ky", L"cyrl" }, { L"tt", L"cyrl" }, { L"mn", L"cyrl" },
            { L"ja", L"jpan" }, { L"ko", L"kore" }, { L"th", L"thai" }, { L"hi", L"deva" }, { L"mr", L"deva" },
            { L"ne", L"deva" }, { L"bn", L"beng" }, { L"ta", L"taml" }, { L"te", L"telu" }, { L"km", L"khmr" },
            { L"ka", L"geor" }, { L"hy", L"armn" }, { L"am", L"ethi" }, { L"si", L"sinh" }, { L"lo", L"laoo" },
        };
        static const wchar_t *const Several[] = { L"zh", L"sr", L"uz", L"az", L"bs", L"pa", L"ha", L"iu", L"ks", L"sd", L"tg", L"ff" };
        for (const wchar_t *Entry : Several)
        {
            if (Language == Entry)
                return nullptr;
        }
        for (const auto &Entry : Table)
        {
            if (Language == Entry.Language)
                return Entry.Script;
        }
        return L"latn";
    }

    bool
    ParseTag(
        _In_ std::wstring_view Text,
        _Out_ LANGUAGE_TAG &Tag)
    {
        Tag = LANGUAGE_TAG();
        size_t Part = 0;

        while (!Text.empty())
        {
            const size_t Dash = Text.find(L'-');
            const std::wstring_view Piece = Text.substr(0, Dash);
            Text = Dash == std::wstring_view::npos ? std::wstring_view() : Text.substr(Dash + 1);
            if (Piece.empty())
                return false;

            if (Part == 0)
            {
                /* Withdrawn codes still name their languages */
                static const wchar_t *const Renamed[][2] = { { L"iw", L"he" }, { L"in", L"id" }, { L"ji", L"yi" }, { L"jw", L"jv" }, { L"mo", L"ro" } };
                if (!IsAlpha(Piece) || Piece.size() > 8)
                    return false;
                Tag.Language = Lower(Piece);
                for (const auto &Entry : Renamed)
                {
                    if (Tag.Language == Entry[0])
                        Tag.Language = Entry[1];
                }
            }
            else if (Piece.size() == 4 && IsAlpha(Piece) && Tag.Script.empty() && Tag.Region.empty())
            {
                Tag.Script = Lower(Piece);
            }
            else if (((Piece.size() == 2 && IsAlpha(Piece)) || (Piece.size() == 3 && IsDigits(Piece))) && Tag.Region.empty())
            {
                Tag.Region = Lower(Piece);
            }
            else if (!IsAlpha(Piece) && !IsDigits(Piece))
            {
                return false;
            }
            Part++;
        }
        if (Tag.Language.empty())
            return false;

        /* Chinese gets its script from the region; other languages drop the script they always use */
        if (Tag.Language == L"zh" && Tag.Script.empty())
        {
            if (Tag.Region == L"tw" || Tag.Region == L"hk" || Tag.Region == L"mo")
                Tag.Script = L"hant";
            else if (Tag.Region == L"cn" || Tag.Region == L"sg" || Tag.Region == L"my")
                Tag.Script = L"hans";
        }
        const wchar_t *Usual = UsualScript(Tag.Language);
        if (Usual && Tag.Script == Usual)
            Tag.Script.clear();
        return true;
    }

    bool
    InList(
        _In_ const std::wstring &Region,
        _In_ std::initializer_list<const wchar_t *> Regions)
    {
        for (const wchar_t *Entry : Regions)
        {
            if (Region == Entry)
                return true;
        }
        return false;
    }

    bool
    RegionWithin(
        _In_ std::wstring_view Inner,
        _In_ std::wstring_view Outer);

    /* Closeness of two regional variants of one language and script */
    int
    RegionCloseness(
        _In_ const LANGUAGE_TAG &Left,
        _In_ const LANGUAGE_TAG &Right)
    {
        static const std::initializer_list<const wchar_t *> LatinAmerica = {
            L"ar", L"bo", L"cl", L"co", L"cr", L"cu", L"do", L"ec", L"gt", L"hn", L"mx", L"ni", L"pa", L"pe",
            L"pr", L"py", L"sv", L"uy", L"ve" };
        static const std::initializer_list<const wchar_t *> PortugueseWorld = {
            L"ao", L"cv", L"gw", L"mo", L"mz", L"st", L"tl", L"ch", L"lu", L"gq" };

        /* A numeric area is close to every region inside it */
        if ((IsDigits(Left.Region) && RegionWithin(Right.Region, Left.Region)) ||
            (IsDigits(Right.Region) && RegionWithin(Left.Region, Right.Region)))
        {
            return 986;
        }

        if (Left.Language == L"es")
        {
            if (InList(Left.Region, LatinAmerica) && InList(Right.Region, LatinAmerica))
                return 976;
        }
        else if (Left.Language == L"pt")
        {
            if ((Left.Region == L"pt" && InList(Right.Region, PortugueseWorld)) ||
                (Right.Region == L"pt" && InList(Left.Region, PortugueseWorld)))
            {
                return 976;
            }
        }
        else if (Left.Language == L"en")
        {
            if (Left.Region == L"us" || Right.Region == L"us")
                return 976;
            return 977;
        }
        return 975;
    }

    /* How close a candidate language is to one context language, in thousandths */
    int
    LanguageCloseness(
        _In_ std::wstring_view Candidate,
        _In_ std::wstring_view Wanted)
    {
        LANGUAGE_TAG Have;
        LANGUAGE_TAG Want;
        if (!ParseTag(Candidate, Have) || !ParseTag(Wanted, Want))
            return 0;

        if (Have.Language == L"und")
            return Want.Language == L"und" ? FullScore : 960;
        if (Have.Language != Want.Language || Have.Script != Want.Script)
            return 0;
        if (Have.Region == Want.Region)
            return FullScore;
        if (Have.Region.empty() || Want.Region.empty())
        {
            /* Japanese is only spoken in one region, so the bare tag means that region */
            const std::wstring &Region = Have.Region.empty() ? Want.Region : Have.Region;
            if (Have.Language == L"ja" && Region == L"jp")
                return FullScore;
            return 980;
        }
        return RegionCloseness(Have, Want);
    }

    /* Each position of the context language list scores in its own band; the last band runs down to zero */
    double
    LanguageBandTop(
        _In_ size_t Position)
    {
        static const double Tops[] = { 1.0, 0.9, 0.8, 0.7, 0.6, 0.5, 0.4, 0.3, 0.25, 0.2, 0.15, 0.1, 0.05 };
        return Position < ARRAYSIZE(Tops) ? Tops[Position] : 0.0;
    }

    int
    ScoreLanguage(
        _In_ std::wstring_view Candidate,
        _In_ std::wstring_view Context)
    {
        if (Context.empty())
            return 0;

        int Best = 0;
        size_t BestPosition = 0;
        size_t Position = 0;
        while (true)
        {
            const size_t End = Context.find(L';');
            const int Closeness = LanguageCloseness(Candidate, Context.substr(0, End));
            /* A later entry wins a tie */
            if (Closeness > 0 && Closeness >= Best)
            {
                Best = Closeness;
                BestPosition = Position;
            }
            if (End == std::wstring_view::npos)
                break;
            Context.remove_prefix(End + 1);
            Position++;
        }
        if (Best == 0)
            return 0;

        if (BestPosition >= 12)
            BestPosition = 12;
        const double Top = LanguageBandTop(BestPosition);
        const double Next = LanguageBandTop(BestPosition + 1);
        return Thousandths(Top - (1.0 - Best / 1000.0) * (Top - Next) * 10.0);
    }

    int
    ScoreScale(
        _In_ std::wstring_view Candidate,
        _In_ std::wstring_view Context)
    {
        int Have;
        int Want;
        if (Context.empty() || !ParseNumber(Candidate, &Have) || !ParseNumber(Context, &Want) || Want <= 0)
            return 0;
        if (Have == Want)
            return FullScore;

        /* Bigger assets scale down well up to twice the size, then half to full size, then the rest */
        const int Half = Want / 2;
        double Score;
        if (Have < Half)
            Score = Half > 50 ? 0.01 + 0.23 * (Have - 50) / (Half - 50) : 0.01;
        else if (Have < Want)
            Score = 0.5 + 0.25 * (Have - Half) / (Want - Half);
        else if (Have <= 2 * Want)
            Score = 1.0 - 0.25 * (Have - Want) / Want;
        else
            Score = 1000 > 2 * Want ? 0.5 - 0.25 * (Have - 2 * Want) / (1000 - 2 * Want) : 0.01;
        return Thousandths(Score);
    }

    int
    ScoreTargetSize(
        _In_ std::wstring_view Candidate,
        _In_ std::wstring_view Context)
    {
        int Have;
        int Want;
        if (Context.empty() || !ParseNumber(Candidate, &Have) || !ParseNumber(Context, &Want))
            return 0;
        if (Have == Want)
            return FullScore;
        return Have > Want ? 750 : 500;
    }

    int
    ScoreContrast(
        _In_ std::wstring_view Candidate,
        _In_ std::wstring_view Context)
    {
        if (MrmEqual(Candidate, Context))
            return FullScore;
        if (MrmEqual(Candidate, L"standard") || MrmEqual(Context, L"standard"))
            return 0;
        /* Any high contrast asset beats none in a high contrast mode; white ones fit dark modes badly */
        if (MrmEqual(Candidate, L"high"))
            return 500;
        if (MrmEqual(Candidate, L"white") || MrmEqual(Context, L"white"))
            return 100;
        if (MrmEqual(Candidate, L"black"))
            return 500;
        return 0;
    }

    int
    ScoreDeviceFamily(
        _In_ std::wstring_view Candidate,
        _In_ std::wstring_view Context)
    {
        if (MrmEqual(Candidate, Context))
            return FullScore;
        if (MrmEqual(Candidate, L"Universal"))
            return 500;
        if (MrmEqual(Context, L"Core") && MrmEqual(Candidate, L"Desktop"))
            return 250;
        return 0;
    }

    int
    ScoreFeatureLevel(
        _In_ std::wstring_view Candidate,
        _In_ std::wstring_view Context)
    {
        static const wchar_t *const Levels[] = { L"DX9", L"DX10", L"DX11", L"DX12" };
        /* Rows are the context level, columns the candidate level */
        static const int Scores[4][4] = {
            { FullScore, 0, 0, 0 },
            { 750, FullScore, 0, 0 },
            { 250, 750, FullScore, 0 },
            { 250, 500, 750, FullScore },
        };
        int Have = -1;
        int Want = -1;
        for (int Level = 0; Level < 4; Level++)
        {
            if (MrmEqual(Candidate, Levels[Level]))
                Have = Level;
            if (MrmEqual(Context, Levels[Level]))
                Want = Level;
        }
        if (Have < 0 || Want < 0)
            return MrmEqual(Candidate, Context) ? FullScore : 0;
        return Scores[Want][Have];
    }

    int
    ScoreCustom(
        _In_ std::wstring_view Candidate,
        _In_ std::wstring_view Context)
    {
        size_t Position = 0;
        while (true)
        {
            const size_t End = Context.find(L';');
            if (MrmEqual(Trim(Context.substr(0, End)), Candidate))
            {
                const float Score = 1.0f - 0.1f * static_cast<float>(Position);
                return Score > 0 ? static_cast<int>(Score * FullScore) : 0;
            }
            if (End == std::wstring_view::npos)
                return 0;
            Context.remove_prefix(End + 1);
            Position++;
        }
    }

    /* UN M.49 parent of each geographic location, from the system's geo table */
    struct GEO_NODE
    {
        GEOID Id;
        GEOID Parent;
        std::wstring Iso2;
        std::wstring Number;
    };

    std::vector<GEO_NODE> GeoNodes;
    std::once_flag GeoOnce;

    BOOL
    CALLBACK
    CollectGeo(
        _In_ GEOID Id)
    {
        WCHAR Text[16];
        GEO_NODE Node{ Id, 0 };

        if (GetGeoInfoW(Id, GEO_ISO2, Text, ARRAYSIZE(Text), 0))
            Node.Iso2 = Lower(Text);
        if (GetGeoInfoW(Id, GEO_ISO_UN_NUMBER, Text, ARRAYSIZE(Text), 0))
            Node.Number = Text;
        if (GetGeoInfoW(Id, GEO_PARENT, Text, ARRAYSIZE(Text), 0))
            Node.Parent = static_cast<GEOID>(wcstol(Text, nullptr, 10));
        try
        {
            GeoNodes.push_back(std::move(Node));
        }
        catch (...)
        {
            return FALSE;
        }
        return TRUE;
    }

    const GEO_NODE *
    FindGeo(
        _In_ std::wstring_view Code)
    {
        const bool Number = IsDigits(Code);
        const std::wstring Key = Lower(Code);
        for (const GEO_NODE &Node : GeoNodes)
        {
            if (Number ? Node.Number.size() && wcstol(Node.Number.c_str(), nullptr, 10) == wcstol(Key.c_str(), nullptr, 10) : Node.Iso2 == Key)
                return &Node;
        }
        return nullptr;
    }

    void
    LoadGeo()
    {
        std::call_once(GeoOnce, []()
        {
            EnumSystemGeoID(GEOCLASS_NATION, 0, CollectGeo);
            EnumSystemGeoID(GEOCLASS_REGION, 0, CollectGeo);
        });
    }

    const GEO_NODE *
    GeoParent(
        _In_ const GEO_NODE *Node)
    {
        for (const GEO_NODE &Candidate : GeoNodes)
        {
            if (Candidate.Id == Node->Parent && Candidate.Id != Node->Id)
                return &Candidate;
        }
        return nullptr;
    }

    bool
    RegionWithin(
        _In_ std::wstring_view Inner,
        _In_ std::wstring_view Outer)
    {
        LoadGeo();
        const GEO_NODE *Area = FindGeo(Outer);
        const GEO_NODE *Here = FindGeo(Inner);
        for (int Steps = 0; Area && Here && Steps < 6; Steps++)
        {
            Here = GeoParent(Here);
            if (Here && Here->Id == Area->Id)
                return true;
        }
        return false;
    }

    /* Each step up the containment tree from the context region costs a quarter; -1 means unusable */
    int
    ScoreHomeRegion(
        _In_ std::wstring_view Candidate,
        _In_ std::wstring_view Context)
    {
        if (MrmEqual(Candidate, Context))
            return FullScore;

        LoadGeo();
        const GEO_NODE *Have = FindGeo(Candidate);
        if (!Have)
            return -1;
        const GEO_NODE *Here = FindGeo(Context);
        for (int Steps = 0; Here && Steps < 4; Steps++)
        {
            if (Here->Id == Have->Id)
                return FullScore - 250 * Steps;
            Here = GeoParent(Here);
        }
        return 0;
    }

    /* Score of one qualifier against the context, or -1 when the qualifier makes its set unusable */
    int
    Score(
        _In_ const MRM_CONDITION &Condition,
        _In_ const MRM_CONTEXT &Context)
    {
        if (Condition.Kind >= MrmQualifierCount)
            return 0;
        const std::wstring &Want = Context.Values[Condition.Kind];

        switch (Condition.Kind)
        {
            case MrmLanguage:
                return ScoreLanguage(Condition.Value, Want);
            case MrmScale:
                return ScoreScale(Condition.Value, Want);
            case MrmTargetSize:
                return ScoreTargetSize(Condition.Value, Want);
            case MrmContrast:
                return ScoreContrast(Condition.Value, Want);
            case MrmDeviceFamily:
                return ScoreDeviceFamily(Condition.Value, Want);
            case MrmDXFeatureLevel:
                return ScoreFeatureLevel(Condition.Value, Want);
            case MrmCustom:
                return ScoreCustom(Condition.Value, Want);
            case MrmHomeRegion:
                return ScoreHomeRegion(Condition.Value, Want);
            default:
                return MrmEqual(Condition.Value, Want) ? FullScore : 0;
        }
    }

    struct SCORED_QUALIFIER
    {
        const MRM_CONDITION *Condition;
        int Score;
    };

    struct SCORED_SET
    {
        size_t Slot;
        std::vector<SCORED_QUALIFIER> Qualifiers;
        MRM_VERDICT Verdict;
        UINT LeadPriority = 0;
        int LeadScore = 0;
    };

    SCORED_SET
    ScoreSet(
        _In_ const MRM_CONTEXT &Context,
        _In_ const PRI_CANDIDATE &Candidate,
        _In_ size_t Slot)
    {
        SCORED_SET Set;
        bool Unusable = false;
        bool SharedPriority = false;

        Set.Slot = Slot;
        Set.Verdict.Match = true;
        Set.Verdict.Default = !Candidate.Conditions.empty();
        Set.Verdict.MatchOrDefault = true;
        for (const MRM_CONDITION &Condition : Candidate.Conditions)
        {
            int Value = Score(Condition, Context);
            if (Value < 0)
            {
                Unusable = true;
                Value = 0;
            }
            if (!Set.Qualifiers.empty() && Set.Qualifiers.back().Condition->Priority == Condition.Priority)
                SharedPriority = true;
            Set.Qualifiers.push_back({ &Condition, Value });

            Set.Verdict.Match = Set.Verdict.Match && Value > 0;
            Set.Verdict.Default = Set.Verdict.Default && Condition.Fallback > 0;
            Set.Verdict.MatchOrDefault = Set.Verdict.MatchOrDefault && (Value > 0 || Condition.Fallback > 0);
        }
        if (Unusable)
            Set.Verdict = MRM_VERDICT();

        /* Ranked by the most important qualifier that matched; a set without qualifiers counts as a full match */
        if (Candidate.Conditions.empty())
        {
            Set.LeadScore = FullScore;
        }
        else
        {
            for (const SCORED_QUALIFIER &Entry : Set.Qualifiers)
            {
                if (Entry.Score <= 0)
                    continue;
                if (Entry.Condition->Priority > Set.LeadPriority || Set.LeadScore == 0)
                {
                    Set.LeadPriority = Entry.Condition->Priority;
                    Set.LeadScore = Entry.Score;
                }
                else if (Entry.Condition->Priority == Set.LeadPriority)
                {
                    Set.LeadScore = std::max(Set.LeadScore, Entry.Score);
                }
            }
        }

        if (SharedPriority)
        {
            std::stable_sort(Set.Qualifiers.begin(), Set.Qualifiers.end(), [](const SCORED_QUALIFIER &Left, const SCORED_QUALIFIER &Right)
            {
                if (Left.Condition->Priority != Right.Condition->Priority)
                    return Left.Condition->Priority > Right.Condition->Priority;
                return Left.Score > Right.Score;
            });
        }
        return Set;
    }

    /* Order of two equally scored values of one qualifier; negative puts Left first */
    int
    CompareValues(
        _In_ UINT Kind,
        _In_ const std::wstring &Wanted,
        _In_ const MRM_CONDITION &Left,
        _In_ const MRM_CONDITION &Right)
    {
        if (Kind == MrmScale || Kind == MrmTargetSize)
        {
            int Want = 0;
            int Have = 0;
            int Other = 0;
            ParseNumber(Wanted, &Want);
            if (ParseNumber(Left.Value, &Have) && ParseNumber(Right.Value, &Other) && Have != Other)
            {
                /* Nearest first on either side, bigger ones ahead of smaller ones */
                const bool LeftAbove = Have >= Want;
                const bool RightAbove = Other >= Want;
                if (LeftAbove != RightAbove)
                    return LeftAbove ? -1 : 1;
                if (LeftAbove)
                    return Have < Other ? -1 : 1;
                return Have > Other ? -1 : 1;
            }
        }

        /* Otherwise the greater value wins, ignoring case */
        const int Order = CompareStringOrdinal(Left.Value.data(), static_cast<int>(Left.Value.size()),
                                               Right.Value.data(), static_cast<int>(Right.Value.size()), TRUE);
        if (Order == CSTR_GREATER_THAN)
            return -1;
        if (Order == CSTR_LESS_THAN)
            return 1;
        if (Left.Fallback != Right.Fallback)
            return Left.Fallback > Right.Fallback ? -1 : 1;
        return 0;
    }

    /* Walks both sets qualifier by qualifier; negative puts Left first */
    int
    CompareDetails(
        _In_ const MRM_CONTEXT &Context,
        _In_ const SCORED_SET &Left,
        _In_ const SCORED_SET &Right)
    {
        const size_t Count = std::max(Left.Qualifiers.size(), Right.Qualifiers.size());

        for (size_t Index = 0; Index < Count; Index++)
        {
            const bool LeftDone = Index >= Left.Qualifiers.size();
            const bool RightDone = Index >= Right.Qualifiers.size();

            /* An extra qualifier helps only when it matched */
            if (LeftDone)
                return Right.Qualifiers[Index].Score > 0 ? 1 : -1;
            if (RightDone)
                return Left.Qualifiers[Index].Score > 0 ? -1 : 1;

            const SCORED_QUALIFIER &Mine = Left.Qualifiers[Index];
            const SCORED_QUALIFIER &Theirs = Right.Qualifiers[Index];
            if (Mine.Condition->Priority != Theirs.Condition->Priority)
            {
                if (Mine.Condition->Priority > Theirs.Condition->Priority)
                    return Mine.Score > 0 ? -1 : 1;
                return Theirs.Score > 0 ? 1 : -1;
            }

            if ((Mine.Score > 0) != (Theirs.Score > 0))
                return Mine.Score > 0 ? -1 : 1;
            if (Mine.Score > 0 && Mine.Score != Theirs.Score)
                return Mine.Score > Theirs.Score ? -1 : 1;
            if (Mine.Score == 0)
            {
                if ((Mine.Condition->Fallback > 0) != (Theirs.Condition->Fallback > 0))
                    return Mine.Condition->Fallback > 0 ? -1 : 1;
                if (Mine.Condition->Fallback != Theirs.Condition->Fallback)
                    return Mine.Condition->Fallback > Theirs.Condition->Fallback ? -1 : 1;
            }
            if (Mine.Condition->Kind == Theirs.Condition->Kind && Mine.Condition->Kind < MrmQualifierCount)
            {
                const int Order = CompareValues(Mine.Condition->Kind, Context.Values[Mine.Condition->Kind], *Mine.Condition, *Theirs.Condition);
                if (Order)
                    return Order;
            }
        }
        return 0;
    }

    bool
    RanksBefore(
        _In_ const MRM_CONTEXT &Context,
        _In_ const SCORED_SET &Left,
        _In_ const SCORED_SET &Right)
    {
        if (Left.Verdict.Match != Right.Verdict.Match)
            return Left.Verdict.Match;

        if (Left.Verdict.Match)
        {
            if (Left.LeadPriority != Right.LeadPriority)
                return Left.LeadPriority > Right.LeadPriority;
            if (Left.LeadScore != Right.LeadScore)
                return Left.LeadScore > Right.LeadScore;
        }
        else if (Left.Verdict.MatchOrDefault != Right.Verdict.MatchOrDefault)
        {
            return Left.Verdict.MatchOrDefault;
        }

        const int Order = CompareDetails(Context, Left, Right);
        if (Order)
            return Order < 0;
        /* A later set wins a full tie */
        return Left.Slot > Right.Slot;
    }

    std::wstring
    PreferredLanguages()
    {
        typedef BOOL (WINAPI *PFN_PREFERRED)(DWORD, PULONG, PZZWSTR, PULONG);
        const HMODULE Kernel = GetModuleHandleW(L"kernel32.dll");
        const auto Preferred = reinterpret_cast<PFN_PREFERRED>(GetProcAddress(Kernel, "GetThreadPreferredUILanguages"));
        const DWORD Flags = MUI_LANGUAGE_NAME | MUI_MERGE_SYSTEM_FALLBACK | MUI_MERGE_USER_FALLBACK;
        std::wstring Result;

        ULONG Count = 0;
        ULONG Size = 0;
        if (Preferred && Preferred(Flags, &Count, nullptr, &Size) && Size > 1)
        {
            std::wstring List(Size, L'\0');
            if (Preferred(Flags, &Count, List.data(), &Size))
            {
                for (const WCHAR *Entry = List.c_str(); *Entry; Entry += wcslen(Entry) + 1)
                {
                    if (!Result.empty())
                        Result += L';';
                    Result += Entry;
                }
            }
        }
        if (Result.empty())
        {
            WCHAR Name[LOCALE_NAME_MAX_LENGTH];
            if (GetLocaleInfoW(GetUserDefaultUILanguage(), LOCALE_SNAME, Name, ARRAYSIZE(Name)))
                Result = Name;
        }
        return Result;
    }

    std::wstring
    DisplayScale()
    {
        typedef int (WINAPI *PFN_DEVICE_SCALE)(int);
        int Scale = 0;

        /* The device scale steps of shcore, which round 150 percent displays down to 140 */
        if (HMODULE Shcore = LoadLibraryW(L"shcore.dll"))
        {
            if (auto Device = reinterpret_cast<PFN_DEVICE_SCALE>(GetProcAddress(Shcore, "GetScaleFactorForDevice")))
                Scale = Device(0);
            FreeLibrary(Shcore);
        }
        if (Scale <= 0)
        {
            HDC Screen = GetDC(nullptr);
            const int Dpi = Screen ? GetDeviceCaps(Screen, LOGPIXELSX) : 96;
            if (Screen)
                ReleaseDC(nullptr, Screen);
            Scale = Dpi >= 168 ? 180 : (Dpi >= 134 ? 140 : 100);
        }
        return std::to_wstring(Scale);
    }

    std::wstring
    ContrastMode()
    {
        HIGHCONTRASTW Contrast = { sizeof(Contrast) };
        if (!SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(Contrast), &Contrast, 0) || !(Contrast.dwFlags & HCF_HIGHCONTRASTON))
            return L"standard";

        auto Luma = [](COLORREF Color)
        {
            return GetRValue(Color) * 299 + GetGValue(Color) * 587 + GetBValue(Color) * 114;
        };
        const int Window = Luma(GetSysColor(COLOR_WINDOW));
        const int Text = Luma(GetSysColor(COLOR_WINDOWTEXT));
        if (Window > Text)
            return L"white";
        if (Window < Text)
            return L"black";
        return L"high";
    }

    std::wstring
    AppTheme()
    {
        static const HKEY Roots[] = { HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE };
        for (HKEY Root : Roots)
        {
            DWORD Light = 0;
            DWORD Size = sizeof(Light);
            if (RegGetValueW(Root, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme",
                             RRF_RT_REG_DWORD, nullptr, &Light, &Size) == ERROR_SUCCESS)
            {
                return Light ? L"light" : L"dark";
            }
        }
        return L"light";
    }

    std::wstring
    HomeRegion()
    {
        WCHAR Text[16];
        const GEOID Nation = GetUserGeoID(GEOCLASS_NATION);
        if (Nation != GEOID_NOT_AVAILABLE && GetGeoInfoW(Nation, GEO_ISO2, Text, ARRAYSIZE(Text), 0) && Text[0])
            return Text;
        const GEOID Region = GetUserGeoID(GEOCLASS_REGION);
        if (Region != GEOID_NOT_AVAILABLE && GetGeoInfoW(Region, GEO_ISO_UN_NUMBER, Text, ARRAYSIZE(Text), 0) && Text[0])
            return Text;
        return L"001";
    }

    std::wstring
    LayoutDirection(
        _In_ const std::wstring &Languages)
    {
        typedef int (WINAPI *PFN_LOCALE_INFO)(LPCWSTR, LCTYPE, LPWSTR, int);
        const auto Info = reinterpret_cast<PFN_LOCALE_INFO>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetLocaleInfoEx"));
        const std::wstring First = Languages.substr(0, Languages.find(L';'));
        DWORD Layout = 0;

        if (Info && !First.empty() && Info(First.c_str(), LOCALE_IREADINGLAYOUT | LOCALE_RETURN_NUMBER, reinterpret_cast<LPWSTR>(&Layout), sizeof(Layout) / sizeof(WCHAR)))
            return Layout == 1 ? L"RTL" : L"LTR";
        return L"LTR";
    }

    std::wstring
    DeviceFamily()
    {
        typedef DWORD (NTAPI *PFN_FAMILY)(PDWORD, PDWORD, PWSTR, PWSTR);
        const auto Convert = reinterpret_cast<PFN_FAMILY>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlConvertDeviceFamilyInfoToString"));
        WCHAR Family[64] = {};
        WCHAR Form[64] = {};
        DWORD FamilySize = sizeof(Family);
        DWORD FormSize = sizeof(Form);

        if (!Convert || Convert(&FamilySize, &FormSize, Family, Form) != 0 || !Family[0])
            return L"Desktop";

        std::wstring Name(Family);
        if (Name.compare(0, 8, L"Windows.") == 0)
            Name.erase(0, 8);
        std::replace(Name.begin(), Name.end(), L'.', L'_');
        return Name;
    }

    std::wstring
    Configuration()
    {
        WCHAR Value[16];
        const DWORD Length = GetEnvironmentVariableW(L"MS_CONFIGURATION_ATTRIBUTE_VALUE", Value, ARRAYSIZE(Value));
        if (Length >= 1 && Length <= 8)
            return Value;
        return std::wstring();
    }
}

bool
MrmEqual(
    _In_ std::wstring_view Left,
    _In_ std::wstring_view Right)
{
    if (Left.size() != Right.size())
        return false;
    if (Left.empty())
        return true;
    return CompareStringOrdinal(Left.data(), static_cast<int>(Left.size()), Right.data(), static_cast<int>(Right.size()), TRUE) == CSTR_EQUAL;
}

int
MrmQualifierFromName(
    _In_ std::wstring_view Name)
{
    for (int Kind = 0; Kind < MrmQualifierCount; Kind++)
    {
        if (MrmEqual(Name, QualifierNames[Kind]))
            return Kind;
    }
    return -1;
}

const wchar_t *
MrmQualifierName(
    _In_ UINT Kind)
{
    return Kind < MrmQualifierCount ? QualifierNames[Kind] : L"";
}

void
MrmGetDefaultContext(
    _Out_ MRM_CONTEXT &Context)
{
    Context = MRM_CONTEXT();
    Context.Values[MrmLanguage] = PreferredLanguages();
    Context.Values[MrmContrast] = ContrastMode();
    Context.Values[MrmScale] = DisplayScale();
    Context.Values[MrmHomeRegion] = HomeRegion();
    Context.Values[MrmLayoutDirection] = LayoutDirection(Context.Values[MrmLanguage]);
    Context.Values[MrmTheme] = AppTheme();
    Context.Values[MrmConfiguration] = Configuration();
    Context.Values[MrmDeviceFamily] = DeviceFamily();

    std::scoped_lock Lock(OverrideLock);
    for (int Kind = 0; Kind < MrmQualifierCount; Kind++)
    {
        if (OverrideValues[Kind])
            Context.Values[Kind] = *OverrideValues[Kind];
    }
}

HRESULT
MrmSetContextValue(
    _Inout_ MRM_CONTEXT &Context,
    _In_ std::wstring_view Name,
    _In_ std::wstring_view Value)
{
    if (Name.empty())
        return E_INVALIDARG;
    const int Kind = MrmQualifierFromName(Name);
    if (Kind < 0)
        return MrmError(ERROR_NOT_FOUND);

    int Number;
    if ((Kind == MrmScale || Kind == MrmTargetSize) && !Value.empty() && !ParseNumber(Value, &Number))
        return MrmError(ERROR_MRM_INVALID_QUALIFIER_VALUE);
    Context.Values[Kind] = Value;
    return S_OK;
}

HRESULT
MrmSetGlobalValue(
    _In_ std::wstring_view Name,
    _In_ std::wstring_view Value)
{
    MRM_CONTEXT Check;
    const HRESULT Status = MrmSetContextValue(Check, Name, Value);
    if (FAILED(Status))
        return Status;

    std::scoped_lock Lock(OverrideLock);
    OverrideValues[MrmQualifierFromName(Name)] = std::wstring(Value);
    return S_OK;
}

void
MrmResetGlobalValue(
    _In_opt_ const std::wstring_view *Name)
{
    std::scoped_lock Lock(OverrideLock);
    for (int Kind = 0; Kind < MrmQualifierCount; Kind++)
    {
        if (!Name || MrmEqual(*Name, QualifierNames[Kind]))
            OverrideValues[Kind].reset();
    }
}

MRM_VERDICT
MrmJudgeCandidate(
    _In_ const MRM_CONTEXT &Context,
    _In_ const PRI_CANDIDATE &Candidate)
{
    return ScoreSet(Context, Candidate, 0).Verdict;
}

int
MrmScoreQualifier(
    _In_ const MRM_CONDITION &Condition,
    _In_ const MRM_CONTEXT &Context)
{
    return Score(Condition, Context);
}

std::vector<size_t>
MrmRankCandidates(
    _In_ const MRM_CONTEXT &Context,
    _In_ std::span<const PRI_CANDIDATE> Candidates)
{
    std::vector<SCORED_SET> Sets;
    Sets.reserve(Candidates.size());
    for (size_t Slot = 0; Slot < Candidates.size(); Slot++)
        Sets.push_back(ScoreSet(Context, Candidates[Slot], Slot));

    /* Insertion keeps the order well defined even where the ranking is not transitive */
    std::vector<size_t> Order;
    Order.reserve(Sets.size());
    for (size_t Slot = 0; Slot < Sets.size(); Slot++)
    {
        size_t Position = Order.size();
        while (Position > 0 && RanksBefore(Context, Sets[Slot], Sets[Order[Position - 1]]))
            Position -= 1;
        Order.insert(Order.begin() + Position, Slot);
    }
    return Order;
}

HRESULT
MrmChooseCandidate(
    _In_ const MRM_CONTEXT &Context,
    _In_ std::span<const PRI_CANDIDATE> Candidates,
    _Out_ size_t *Best)
{
    *Best = 0;
    if (Candidates.empty())
        return MrmError(ERROR_MRM_NO_MATCH_OR_DEFAULT_CANDIDATE);

    const std::vector<size_t> Order = MrmRankCandidates(Context, Candidates);
    const MRM_VERDICT Verdict = ScoreSet(Context, Candidates[Order[0]], Order[0]).Verdict;
    if (!Verdict.Match && !Verdict.Default && !Verdict.MatchOrDefault)
        return MrmError(ERROR_MRM_NO_MATCH_OR_DEFAULT_CANDIDATE);
    *Best = Order[0];
    return S_OK;
}
