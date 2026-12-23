/*
 * PROJECT:     ReactOS Windows.Globalization
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Data.Text.WordsSegmenter and SelectableWordsSegmenter
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "datatext.hpp"

#include <algorithm>
#include <atomic>

/* Characters tokenized past a window edge when an iterator runs out of segments */
#define DT_WINDOW_STEP 40

/* Tibetan tsheg, kept with the word before it like trailing space */
#define DT_TIBETAN_TSHEG 0x0F0B

namespace
{

/* How far past the requested end tokenizing may run */
enum class LazyMode
{
    None,
    Expand,
    Single
};

/* Serializes all use of the shared word breakers */
SRWLOCK DtWorkLock = SRWLOCK_INIT;

class WorkLock
{
public:
    WorkLock() noexcept
    {
        AcquireSRWLockExclusive(&DtWorkLock);
    }

    ~WorkLock()
    {
        ReleaseSRWLockExclusive(&DtWorkLock);
    }

    WorkLock(const WorkLock &) = delete;
    WorkLock &operator=(const WorkLock &) = delete;
};

bool
IsAsciiDigit(
    _In_ WCHAR Character)
{
    return Character >= L'0' && Character <= L'9';
}

class AlternateWordForm final : public rt::Object<AlternateWordForm, wdt::IAlternateWordForm>
{
public:
    static const wchar_t *ClassName() { return L"Windows.Data.Text.AlternateWordForm"; }

    AlternateWordForm(
        _In_ UINT32 Start,
        _In_ UINT32 Length,
        _In_ wdt::AlternateNormalizationFormat Format) noexcept : m_Segment{ Start, Length }, m_Format(Format)
    {
    }

    rt::String &Text() noexcept { return m_Text; }
    const wdt::TextSegment &Segment() const noexcept { return m_Segment; }

    /* Alternates the breaker gave as plain source positions take their text from the source */
    HRESULT
    FillFromSource(
        _In_ PCWSTR Source)
    {
        if (m_Text.Get())
            return S_OK;
        return m_Text.Set(std::wstring_view(Source + m_Segment.StartPosition, m_Segment.Length));
    }

    STDMETHODIMP
    get_SourceTextSegment(
        _Out_ wdt::TextSegment *Value) override
    {
        if (!Value)
            return E_POINTER;
        *Value = m_Segment;
        return S_OK;
    }

    STDMETHODIMP
    get_AlternateText(
        _Out_ HSTRING *Value) override
    {
        return m_Text.CopyTo(Value);
    }

    STDMETHODIMP
    get_NormalizationFormat(
        _Out_ wdt::AlternateNormalizationFormat *Value) override
    {
        if (!Value)
            return E_POINTER;
        *Value = m_Format;
        return S_OK;
    }

private:
    rt::String m_Text;
    wdt::TextSegment m_Segment;
    wdt::AlternateNormalizationFormat m_Format;
};

using ALTERNATES = std::vector<rt::ComPtr<AlternateWordForm>>;

class WordSegment final : public rt::Object<WordSegment, wdt::IWordSegment>
{
public:
    static const wchar_t *ClassName() { return L"Windows.Data.Text.WordSegment"; }

    HRESULT
    Initialize(
        _In_ PCWSTR Source,
        _In_ std::wstring_view Word,
        _In_ UINT32 Start,
        _In_ UINT32 Length,
        _In_ const ALTERNATES &Alternates)
    {
        HRESULT Status = m_Text.Set(Word);
        if (FAILED(Status))
            return Status;

        m_Segment = { Start, Length };
        m_ProcessingEnd = Start + Length;

        std::vector<rt::ComPtr<wdt::IAlternateWordForm>> Forms;
        try
        {
            for (const rt::ComPtr<AlternateWordForm> &Alternate : Alternates)
            {
                Status = Alternate->FillFromSource(Source);
                if (FAILED(Status))
                    return Status;
                Forms.emplace_back(Alternate.Get());

                const wdt::TextSegment &Range = Alternate->Segment();
                m_ProcessingEnd = std::max(m_ProcessingEnd, Range.StartPosition + Range.Length);
            }
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        return DtCreateObjectView<wdt::AlternateWordForm, wdt::IAlternateWordForm>(std::move(Forms), m_Forms.Put());
    }

    UINT32 Start() const noexcept { return m_Segment.StartPosition; }
    UINT32 End() const noexcept { return m_Segment.StartPosition + m_Segment.Length; }
    UINT32 ProcessingEnd() const noexcept { return m_ProcessingEnd; }

    STDMETHODIMP
    get_Text(
        _Out_ HSTRING *Value) override
    {
        return m_Text.CopyTo(Value);
    }

    STDMETHODIMP
    get_SourceTextSegment(
        _Out_ wdt::TextSegment *Value) override
    {
        if (!Value)
            return E_POINTER;
        *Value = m_Segment;
        return S_OK;
    }

    STDMETHODIMP
    get_AlternateForms(
        _Outptr_ wfc::IVectorView<wdt::AlternateWordForm *> **Value) override
    {
        return m_Forms.CopyTo(Value);
    }

private:
    rt::String m_Text;
    wdt::TextSegment m_Segment{};
    UINT32 m_ProcessingEnd = 0;
    rt::ComPtr<wfc::IVectorView<wdt::AlternateWordForm *>> m_Forms;
};

class SelectableWordSegment final : public rt::Object<SelectableWordSegment, wdt::ISelectableWordSegment>
{
public:
    static const wchar_t *ClassName() { return L"Windows.Data.Text.SelectableWordSegment"; }

    HRESULT
    Initialize(
        _In_ PCWSTR Source,
        _In_ UINT32 Start,
        _In_ UINT32 Length)
    {
        m_Segment = { Start, Length };
        return m_Text.Set(std::wstring_view(Source + Start, Length));
    }

    UINT32 Start() const noexcept { return m_Segment.StartPosition; }
    UINT32 End() const noexcept { return m_Segment.StartPosition + m_Segment.Length; }
    UINT32 ProcessingEnd() const noexcept { return End(); }

    STDMETHODIMP
    get_Text(
        _Out_ HSTRING *Value) override
    {
        return m_Text.CopyTo(Value);
    }

    STDMETHODIMP
    get_SourceTextSegment(
        _Out_ wdt::TextSegment *Value) override
    {
        if (!Value)
            return E_POINTER;
        *Value = m_Segment;
        return S_OK;
    }

private:
    rt::String m_Text;
    wdt::TextSegment m_Segment{};
};

/* The source handed to the breaker: the whole text, with no more to come */
HRESULT
WINAPI
NoMoreText(
    _In_ TEXT_SOURCE *Source)
{
    UNREFERENCED_PARAMETER(Source);
    return WBREAK_E_END_OF_TEXT;
}

/* Common state of the sinks that collect words from a breaker */
class SinkBase : public IWordSink
{
public:
    SinkBase(
        _In_ PCWSTR Text,
        _In_ UINT32 Length,
        _In_ UINT32 Start,
        _In_ UINT32 End,
        _In_ bool KnownGood,
        _In_ LazyMode Lazy) noexcept
        : m_Text(Text), m_Length(Length), m_GoodStart(KnownGood ? Start : End), m_EndIndex(End), m_Lazy(Lazy)
    {
        m_Source.pfnFillTextBuffer = NoMoreText;
        m_Source.awcBuffer = Text;
        m_Source.iEnd = Length;
        m_Source.iCur = Start;
    }

    virtual ~SinkBase() = default;

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Iid,
        _COM_Outptr_ void **Object) override
    {
        if (!Object)
            return E_POINTER;
        if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, __uuidof(IWordSink)))
        {
            *Object = static_cast<IWordSink *>(this);
            AddRef();
            return S_OK;
        }
        *Object = nullptr;
        return E_NOINTERFACE;
    }

    STDMETHODIMP_(ULONG)
    AddRef() override
    {
        return ++m_References;
    }

    STDMETHODIMP_(ULONG)
    Release() override
    {
        ULONG Remaining = --m_References;

        if (Remaining == 0)
            delete this;
        return Remaining;
    }

    STDMETHODIMP
    StartAltPhrase() override
    {
        return S_OK;
    }

    STDMETHODIMP
    EndAltPhrase() override
    {
        return S_OK;
    }

    STDMETHODIMP
    PutBreak(
        _In_ WORDREP_BREAK_TYPE BreakType) override
    {
        UNREFERENCED_PARAMETER(BreakType);
        return S_OK;
    }

    /* Runs the breaker over the text and flushes what it left pending */
    HRESULT
    Run(
        _In_ IWordBreaker *Breaker)
    {
        HRESULT Status = Breaker->BreakText(&m_Source, this, nullptr);

        if (FAILED(Status) && Status != WBREAK_E_END_OF_TEXT)
            return Status;
        Status = PutWord(0, nullptr, 0, m_Length);
        if (FAILED(Status) && Status != WBREAK_E_END_OF_TEXT)
            return Status;
        return m_Failure;
    }

protected:
    /* Whether the breaker may stop now that a word ended at WordEnd */
    HRESULT
    Continue(
        _In_ UINT32 WordEnd)
    {
        if (m_EndIndex == m_Length || m_EndIndex > WordEnd)
            return S_OK;
        m_Stopped = true;
        return WBREAK_E_END_OF_TEXT;
    }

    VOID
    Extend(
        _In_ UINT32 WordEnd)
    {
        if (m_Lazy == LazyMode::Expand && m_EndIndex < WordEnd)
            m_EndIndex = WordEnd;
    }

    PCWSTR m_Text;
    UINT32 m_Length;
    UINT32 m_GoodStart;
    UINT32 m_EndIndex;
    LazyMode m_Lazy;
    bool m_Stopped = false;
    HRESULT m_Failure = S_OK;

private:
    std::atomic<ULONG> m_References{ 1 };
    TEXT_SOURCE m_Source;
};

/* Builds WordSegment objects, with normalized alternates for numbers, dates and times */
class WordsSink final : public SinkBase
{
public:
    using SinkBase::SinkBase;

    std::vector<rt::ComPtr<WordSegment>> Segments;

    STDMETHODIMP
    PutWord(
        _In_ ULONG Count,
        _In_reads_opt_(Count) const WCHAR *Word,
        _In_ ULONG SourceLength,
        _In_ ULONG SourcePosition) override
    {
        UINT32 WordEnd = SourcePosition + SourceLength;

        if (!m_Stopped && m_GoodStart < WordEnd)
        {
            PCWSTR Source = m_Text + SourcePosition;

            if (Count > 2 && Word && Word[0] == Word[1] && (Word[0] == L'N' || Word[0] == L'D' || Word[0] == L'T') &&
                !SameAsSource(Count, Word, SourceLength, Source))
            {
                /* A named entity becomes an alternate and the word keeps the source text */
                AddAlternate(Count, Word, SourceLength, SourcePosition);
                auto Plain = std::find_if(m_Alternates.begin(), m_Alternates.end(), [&](const rt::ComPtr<AlternateWordForm> &Item) {
                    return !Item->Text().Get() && Item->Segment().StartPosition == SourcePosition &&
                           Item->Segment().Length == SourceLength;
                });
                if (Plain != m_Alternates.end())
                    m_Alternates.erase(Plain);
                Word = Source;
                Count = SourceLength;
            }

            if (SourceLength != 0)
            {
                rt::ComPtr<WordSegment> Segment = rt::Make<WordSegment>();
                HRESULT Status = Segment ? Segment->Initialize(m_Text, std::wstring_view(Word, Count), SourcePosition,
                                                               SourceLength, m_Alternates)
                                         : E_OUTOFMEMORY;
                if (FAILED(Status))
                    return Fail(Status);
                try
                {
                    Segments.push_back(std::move(Segment));
                }
                catch (...)
                {
                    return Fail(E_OUTOFMEMORY);
                }
            }
            m_Alternates.clear();
        }
        return Continue(WordEnd);
    }

    STDMETHODIMP
    PutAltWord(
        _In_ ULONG Count,
        _In_reads_(Count) const WCHAR *Word,
        _In_ ULONG SourceLength,
        _In_ ULONG SourcePosition) override
    {
        if (m_Stopped)
            return S_OK;

        Extend(SourcePosition + SourceLength);
        if (Count == SourceLength && Word >= m_Text && Word < m_Text + m_Length)
        {
            /* Text taken straight from the source is filled in when the word is built */
            rt::ComPtr<AlternateWordForm> Alternate =
                rt::Make<AlternateWordForm>(SourcePosition, SourceLength, wdt::AlternateNormalizationFormat_NotNormalized);
            if (!Alternate)
                return Fail(E_OUTOFMEMORY);
            Keep(std::move(Alternate));
        }
        else
        {
            AddAlternate(Count, Word, SourceLength, SourcePosition);
        }
        return S_OK;
    }

private:
    static bool
    SameAsSource(
        _In_ ULONG Count,
        _In_reads_(Count) const WCHAR *Word,
        _In_ ULONG SourceLength,
        _In_ PCWSTR Source)
    {
        if (Count != SourceLength)
            return false;
        return Word == Source || CompareStringOrdinal(Word, Count, Source, SourceLength, FALSE) == CSTR_EQUAL;
    }

    /* NN<digits> numbers: D marks the decimal point and a trailing minus moves to the front */
    static std::wstring
    NumberText(
        _In_ ULONG Count,
        _In_reads_(Count) const WCHAR *Word)
    {
        if (Count <= 2 || Word[0] != L'N' || Word[1] != L'N')
            return {};

        std::wstring Text(Word + 2, Count - 2);
        size_t SearchFrom = 0;
        size_t Point = Text.find(L'D');

        if (Point == 0)
        {
            Text[0] = L'.';
            Text.insert(Text.begin(), L'0');
        }
        else if (Point != std::wstring::npos)
        {
            if (IsAsciiDigit(Text[Point - 1]) && Point + 1 < Text.size() && IsAsciiDigit(Text[Point + 1]))
                Text[Point] = L'.';
            SearchFrom = Point;
        }

        size_t Minus = Text.find(L'-', SearchFrom);
        if (Minus != std::wstring::npos && Minus != 0 && IsAsciiDigit(Text[Minus - 1]))
        {
            Text.erase(Minus, 1);
            Text.insert(Text.begin(), L'-');
        }
        return Text;
    }

    /* DD<yyyymmdd> dates as yyyy-mm-dd */
    static std::wstring
    DateText(
        _In_ ULONG Count,
        _In_reads_(Count) const WCHAR *Word)
    {
        if (Count != 10 || Word[0] != L'D' || Word[1] != L'D')
            return {};

        std::wstring Text(Word + 2, 8);
        Text.insert(4, 1, L'-');
        Text.insert(7, 1, L'-');
        return Text;
    }

    /* TT24<hhmmss> times as hh:mm:ss */
    static std::wstring
    TimeText(
        _In_ ULONG Count,
        _In_reads_(Count) const WCHAR *Word)
    {
        if (Count != 10 || Word[0] != L'T' || Word[1] != L'T' || Word[2] != L'2' || Word[3] != L'4')
            return {};

        std::wstring Text(Word + 4, 6);
        Text.insert(2, 1, L':');
        Text.insert(5, 1, L':');
        return Text;
    }

    VOID
    AddAlternate(
        _In_ ULONG Count,
        _In_reads_(Count) const WCHAR *Word,
        _In_ ULONG SourceLength,
        _In_ ULONG SourcePosition)
    {
        wdt::AlternateNormalizationFormat Format = wdt::AlternateNormalizationFormat_NotNormalized;
        std::wstring Text;

        try
        {
            switch (Count ? Word[0] : UNICODE_NULL)
            {
                case L'N':
                    Text = NumberText(Count, Word);
                    Format = IsAsciiDigit(Text.empty() ? UNICODE_NULL : Text.back()) ? wdt::AlternateNormalizationFormat_Number
                                                                                    : wdt::AlternateNormalizationFormat_Currency;
                    break;
                case L'D':
                    Text = DateText(Count, Word);
                    Format = wdt::AlternateNormalizationFormat_Date;
                    break;
                case L'T':
                    Text = TimeText(Count, Word);
                    Format = wdt::AlternateNormalizationFormat_Time;
                    break;
            }
            if (Text.empty())
            {
                Format = wdt::AlternateNormalizationFormat_NotNormalized;
                Text.assign(Word, Count);
            }
        }
        catch (...)
        {
            Fail(E_OUTOFMEMORY);
            return;
        }

        rt::ComPtr<AlternateWordForm> Alternate = rt::Make<AlternateWordForm>(SourcePosition, SourceLength, Format);
        if (!Alternate)
        {
            Fail(E_OUTOFMEMORY);
            return;
        }

        /* The text ends at its first null, as a C string would */
        HRESULT Status = Alternate->Text().Set(std::wstring_view(Text.c_str()));
        if (FAILED(Status))
        {
            Fail(Status);
            return;
        }
        Keep(std::move(Alternate));
    }

    VOID
    Keep(
        _In_ rt::ComPtr<AlternateWordForm> Alternate)
    {
        try
        {
            m_Alternates.push_back(std::move(Alternate));
        }
        catch (...)
        {
            Fail(E_OUTOFMEMORY);
        }
    }

    HRESULT
    Fail(
        _In_ HRESULT Status)
    {
        if (SUCCEEDED(m_Failure))
            m_Failure = Status;
        m_Stopped = true;
        return Status;
    }

    ALTERNATES m_Alternates;
};

/* Builds SelectableWordSegment objects that cover the text, trailing spaces included */
class SelectableSink final : public SinkBase
{
public:
    SelectableSink(
        _In_ PCWSTR Text,
        _In_ UINT32 Length,
        _In_ UINT32 Start,
        _In_ UINT32 End,
        _In_ bool KnownGood,
        _In_ LazyMode Lazy) noexcept
        : SinkBase(Text, Length, Start, End, KnownGood, Lazy), m_SelectionEnd(Start)
    {
    }

    std::vector<rt::ComPtr<SelectableWordSegment>> Segments;

    STDMETHODIMP
    PutWord(
        _In_ ULONG Count,
        _In_reads_opt_(Count) const WCHAR *Word,
        _In_ ULONG SourceLength,
        _In_ ULONG SourcePosition) override
    {
        UNREFERENCED_PARAMETER(Count);
        UNREFERENCED_PARAMETER(Word);

        UINT32 WordEnd = SourcePosition + SourceLength;

        if (!m_Stopped && m_GoodStart < WordEnd && SourcePosition <= m_Length)
        {
            /* Text the breaker skipped becomes runs of non-space then space */
            while (m_SelectionEnd < SourcePosition)
            {
                UINT32 From = m_SelectionEnd;

                std::erase_if(m_AltEnds, [From](UINT32 End) { return End <= From; });

                UINT32 To = From;
                while (To < SourcePosition && !IsAltEnd(To) && !DtIsWhiteSpace(m_Text[To]))
                    To++;
                while (To < SourcePosition && !IsAltEnd(To) && DtIsWhiteSpace(m_Text[To]))
                    To++;
                if (To <= From)
                    break;
                if (!Emit(From, To))
                    return m_Failure;
            }

            if (SourceLength != 0)
            {
                UINT32 To = WordEnd;

                while (To < m_Length && (DtIsWhiteSpace(m_Text[To]) || m_Text[To] == DT_TIBETAN_TSHEG))
                    To++;
                if (SourcePosition < m_Length && To <= m_Length && !Emit(SourcePosition, To))
                    return m_Failure;
            }
        }
        return Continue(WordEnd);
    }

    STDMETHODIMP
    PutAltWord(
        _In_ ULONG Count,
        _In_reads_(Count) const WCHAR *Word,
        _In_ ULONG SourceLength,
        _In_ ULONG SourcePosition) override
    {
        UNREFERENCED_PARAMETER(Count);
        UNREFERENCED_PARAMETER(Word);

        try
        {
            m_AltEnds.push_back(SourcePosition + SourceLength);
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        Extend(SourcePosition + SourceLength);
        return S_OK;
    }

private:
    bool
    IsAltEnd(
        _In_ UINT32 Position) const
    {
        return std::find(m_AltEnds.begin(), m_AltEnds.end(), Position) != m_AltEnds.end();
    }

    bool
    Emit(
        _In_ UINT32 From,
        _In_ UINT32 To)
    {
        rt::ComPtr<SelectableWordSegment> Segment = rt::Make<SelectableWordSegment>();
        HRESULT Status = Segment ? Segment->Initialize(m_Text, From, To - From) : E_OUTOFMEMORY;

        if (SUCCEEDED(Status))
        {
            try
            {
                Segments.push_back(std::move(Segment));
            }
            catch (...)
            {
                Status = E_OUTOFMEMORY;
            }
        }
        if (FAILED(Status))
        {
            if (SUCCEEDED(m_Failure))
                m_Failure = Status;
            m_Stopped = true;
            return false;
        }
        m_SelectionEnd = To;
        return true;
    }

    UINT32 m_SelectionEnd;
    std::vector<UINT32> m_AltEnds;
};

/* Runs a sink of type Sink over Text and takes its segments */
template <class Sink, class Segment>
HRESULT
RunSink(
    _In_ IWordBreaker *Breaker,
    _In_ PCWSTR Text,
    _In_ UINT32 Length,
    _In_ UINT32 Start,
    _In_ UINT32 End,
    _In_ bool KnownGood,
    _In_ LazyMode Lazy,
    _Out_ std::vector<rt::ComPtr<Segment>> &Segments)
{
    Segments.clear();

    rt::ComPtr<Sink> Collector = rt::Adopt(new (std::nothrow) Sink(Text, Length, Start, End, KnownGood, Lazy));
    if (!Collector)
        return E_OUTOFMEMORY;

    HRESULT Status = Collector->Run(Breaker);
    if (SUCCEEDED(Status))
        Segments = std::move(Collector->Segments);
    return Status;
}

HRESULT
TokenizeWords(
    _In_ IWordBreaker *Breaker,
    _In_ PCWSTR Text,
    _In_ UINT32 Length,
    _In_ UINT32 Start,
    _In_ UINT32 End,
    _In_ LazyMode Lazy,
    _In_ bool KnownGood,
    _Out_ std::vector<rt::ComPtr<WordSegment>> &Segments)
{
    if (!KnownGood)
    {
        Start = DtFindBreakStart(Text, Start);
        KnownGood = DtIsKnownBoundary(Text, Start);
    }
    return RunSink<WordsSink>(Breaker, Text, Length, Start, End, KnownGood, Lazy, Segments);
}

/* Moves Position back to a boundary, then past any spaces that follow it */
VOID
FindSelectableStart(
    _In_ PCWSTR Text,
    _In_ UINT32 Length,
    _In_ UINT32 Index,
    _Out_ UINT32 &Position,
    _Out_ bool &KnownGood)
{
    Position = DtFindBreakStart(Text, Index);
    KnownGood = DtIsKnownBoundary(Text, Position);

    UINT32 Back = Position;
    while (Back != 0 && DtIsWhiteSpace(Text[Back - 1]))
        Back--;
    if (Back == 0)
    {
        Position = 0;
        KnownGood = true;
        return;
    }

    while (Position != Length && DtIsWhiteSpace(Text[Position]))
        Position++;
}

HRESULT
TokenizeSelectable(
    _In_ IWordBreaker *Breaker,
    _In_ PCWSTR Text,
    _In_ UINT32 Length,
    _In_ UINT32 Start,
    _In_ UINT32 End,
    _In_ LazyMode Lazy,
    _In_ bool KnownGood,
    _Out_ std::vector<rt::ComPtr<SelectableWordSegment>> &Segments)
{
    if (!KnownGood)
    {
        UINT32 Position;

        FindSelectableStart(Text, Length, Start, Position, KnownGood);
        if (Position > Start)
            FindSelectableStart(Text, Length, Start > DT_WINDOW_STEP ? Start - DT_WINDOW_STEP : 0, Position, KnownGood);
        Start = Position;
    }
    return RunSink<SelectableSink>(Breaker, Text, Length, Start, End, KnownGood, Lazy, Segments);
}

struct WordTraits
{
    using Logical = wdt::WordSegment;
    using Abi = wdt::IWordSegment;
    using Segment = WordSegment;
    using Handler = wdt::IWordSegmentsTokenizingHandler;

    static constexpr const wchar_t *IterableName = L"Windows.Data.Text.IterableWordSegment";
    static constexpr const wchar_t *ReverseIterableName = L"Windows.Data.Text.ReverseIterableWordSegment";
    static constexpr const wchar_t *IteratorName = L"Windows.Data.Text.WordSegmentIterator";
    static constexpr const wchar_t *ReverseIteratorName = L"Windows.Data.Text.WordSegmentReverseIterator";

    static HRESULT
    Tokenize(
        _In_ IWordBreaker *Breaker,
        _In_ PCWSTR Text,
        _In_ UINT32 Length,
        _In_ UINT32 Start,
        _In_ UINT32 End,
        _In_ LazyMode Lazy,
        _In_ bool KnownGood,
        _Out_ std::vector<rt::ComPtr<Segment>> &Segments)
    {
        return TokenizeWords(Breaker, Text, Length, Start, End, Lazy, KnownGood, Segments);
    }
};

struct SelectableTraits
{
    using Logical = wdt::SelectableWordSegment;
    using Abi = wdt::ISelectableWordSegment;
    using Segment = SelectableWordSegment;
    using Handler = wdt::ISelectableWordSegmentsTokenizingHandler;

    static constexpr const wchar_t *IterableName = L"Windows.Data.Text.IterableSelectableWordSegment";
    static constexpr const wchar_t *ReverseIterableName = L"Windows.Data.Text.ReverseIterableSelectableWordSegment";
    static constexpr const wchar_t *IteratorName = L"Windows.Data.Text.SelectableWordSegmentIterator";
    static constexpr const wchar_t *ReverseIteratorName = L"Windows.Data.Text.SelectableWordSegmentReverseIterator";

    static HRESULT
    Tokenize(
        _In_ IWordBreaker *Breaker,
        _In_ PCWSTR Text,
        _In_ UINT32 Length,
        _In_ UINT32 Start,
        _In_ UINT32 End,
        _In_ LazyMode Lazy,
        _In_ bool KnownGood,
        _Out_ std::vector<rt::ComPtr<Segment>> &Segments)
    {
        return TokenizeSelectable(Breaker, Text, Length, Start, End, Lazy, KnownGood, Segments);
    }
};

/* What an iterable shares with the iterators it hands out */
template <class Traits>
struct SEGMENT_SOURCE
{
    DT_BREAKER Breaker;
    std::shared_ptr<const std::wstring> Text;
    std::vector<rt::ComPtr<typename Traits::Segment>> Segments;
    UINT32 Start = 0;
    std::atomic<bool> Valid{ true };
};

template <class Traits, bool Reverse>
class SegmentIterator final : public rt::Object<SegmentIterator<Traits, Reverse>, wfc::IIterator<typename Traits::Logical *>>
{
    using Abi = typename Traits::Abi;
    using SEGMENTS = std::vector<rt::ComPtr<typename Traits::Segment>>;

public:
    static const wchar_t *ClassName() { return Reverse ? Traits::ReverseIteratorName : Traits::IteratorName; }

    HRESULT
    Initialize(
        _In_ std::shared_ptr<SEGMENT_SOURCE<Traits>> Source)
    {
        m_Source = std::move(Source);
        try
        {
            m_Segments = m_Source->Segments;
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }

        m_Current = 0;
        while (m_Current < m_Segments.size() && m_Source->Start >= m_Segments[m_Current]->End())
            m_Current++;
        TrackProcessingEnd(0);

        if (!Reverse)
            return S_OK;
        boolean Ignored;
        return StepBack(&Ignored);
    }

    STDMETHODIMP
    get_Current(
        _Outptr_result_maybenull_ Abi **Current) override
    {
        if (!Current)
            return E_POINTER;
        *Current = nullptr;
        if (!m_Source->Valid)
            return E_ILLEGAL_METHOD_CALL;
        if (!HasCurrent())
            return E_BOUNDS;
        *Current = m_Segments[m_Current].Get();
        (*Current)->AddRef();
        return S_OK;
    }

    STDMETHODIMP
    get_HasCurrent(
        _Out_ boolean *Value) override
    {
        if (!Value)
            return E_POINTER;
        *Value = FALSE;
        if (!m_Source->Valid)
            return E_ILLEGAL_METHOD_CALL;
        *Value = HasCurrent();
        return S_OK;
    }

    STDMETHODIMP
    MoveNext(
        _Out_ boolean *Value) override
    {
        if (!Value)
            return E_POINTER;
        *Value = FALSE;
        return Reverse ? StepBack(Value) : StepForward(Value);
    }

    STDMETHODIMP
    GetMany(
        _In_ UINT32 Capacity,
        _Out_writes_to_(Capacity, *Actual) Abi **Items,
        _Out_ UINT32 *Actual) override
    {
        if (!Actual || (Capacity && !Items))
            return E_POINTER;
        *Actual = 0;
        if (!m_Source->Valid)
            return E_ILLEGAL_METHOD_CALL;

        while (*Actual < Capacity && HasCurrent())
        {
            Items[*Actual] = m_Segments[m_Current].Get();
            Items[*Actual]->AddRef();
            (*Actual)++;

            boolean Ignored;
            HRESULT Status = MoveNext(&Ignored);
            if (FAILED(Status))
                return Status;
        }
        return S_OK;
    }

private:
    bool
    HasCurrent() const
    {
        return !m_BeforeBegin && m_Current < m_Segments.size();
    }

    VOID
    TrackProcessingEnd(
        _In_ size_t From)
    {
        for (size_t Index = From; Index < m_Segments.size(); Index++)
            m_ProcessingEnd = std::max(m_ProcessingEnd, m_Segments[Index]->ProcessingEnd());
    }

    HRESULT
    Tokenize(
        _In_ UINT32 Start,
        _In_ UINT32 End,
        _In_ bool KnownGood,
        _Out_ SEGMENTS &Segments)
    {
        const std::wstring &Text = *m_Source->Text;
        return Traits::Tokenize(m_Source->Breaker->Get(), Text.c_str(), static_cast<UINT32>(Text.size()), Start, End,
                                LazyMode::Expand, KnownGood, Segments);
    }

    /* Tokenizes the next window when the last known segment is reached */
    HRESULT
    GrowAtEnd()
    {
        UINT32 LastStart = m_Segments.back()->Start();
        UINT32 From = m_ProcessingEnd;

        if (From == m_Source->Text->size())
            return S_OK;

        SEGMENTS Added;
        HRESULT Status = Tokenize(From, From + DT_WINDOW_STEP, true, Added);
        if (FAILED(Status) || Added.empty())
            return Status;

        size_t OldCount = m_Segments.size();
        try
        {
            for (rt::ComPtr<typename Traits::Segment> &Segment : Added)
            {
                if (Segment->Start() > LastStart)
                    m_Segments.push_back(std::move(Segment));
            }
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        m_Current = OldCount - 1;
        TrackProcessingEnd(m_Current);
        return S_OK;
    }

    /* Tokenizes the window before the first known segment */
    HRESULT
    GrowAtStart()
    {
        if (m_Current >= m_Segments.size())
            return S_OK;

        UINT32 Position = m_Segments[m_Current]->Start();
        if (Position == 0)
            return S_OK;

        SEGMENTS Merged;
        HRESULT Status = Tokenize(Position > DT_WINDOW_STEP ? Position - DT_WINDOW_STEP : 0, Position, false, Merged);
        if (FAILED(Status) || Merged.empty())
            return Status;

        UINT32 NewLastStart = Merged.back()->Start();
        try
        {
            for (rt::ComPtr<typename Traits::Segment> &Segment : m_Segments)
            {
                if (Segment->Start() > NewLastStart)
                    Merged.push_back(std::move(Segment));
            }
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        m_Segments = std::move(Merged);

        m_Current = 0;
        while (m_Current < m_Segments.size() && m_Segments[m_Current]->Start() != Position)
            m_Current++;
        return S_OK;
    }

    HRESULT
    StepForward(
        _Out_ boolean *Value)
    {
        if (!m_Source->Valid)
            return E_ILLEGAL_METHOD_CALL;
        if (m_BeforeBegin)
        {
            m_Current = 0;
            m_BeforeBegin = false;
            *Value = TRUE;
            return S_OK;
        }
        if (m_Current >= m_Segments.size())
            return E_BOUNDS;
        if (m_Current + 1 == m_Segments.size())
        {
            HRESULT Status = GrowAtEnd();
            if (FAILED(Status))
                return Status;
        }
        m_Current++;
        *Value = HasCurrent();
        return S_OK;
    }

    HRESULT
    StepBack(
        _Out_ boolean *Value)
    {
        if (!m_Source->Valid)
            return E_ILLEGAL_METHOD_CALL;
        if (m_BeforeBegin)
            return E_BOUNDS;
        if (m_Current == 0)
        {
            HRESULT Status = GrowAtStart();
            if (FAILED(Status))
                return Status;
        }
        if (m_Current == 0)
            m_BeforeBegin = true;
        else
            m_Current--;
        *Value = HasCurrent();
        return S_OK;
    }

    std::shared_ptr<SEGMENT_SOURCE<Traits>> m_Source;
    SEGMENTS m_Segments;
    size_t m_Current = 0;
    bool m_BeforeBegin = false;
    UINT32 m_ProcessingEnd = 0;
};

template <class Traits, bool Reverse>
class SegmentIterable final : public rt::Object<SegmentIterable<Traits, Reverse>, wfc::IIterable<typename Traits::Logical *>>
{
public:
    static const wchar_t *ClassName() { return Reverse ? Traits::ReverseIterableName : Traits::IterableName; }

    HRESULT
    Initialize(
        _In_ const DT_BREAKER &Breaker,
        _In_ std::shared_ptr<const std::wstring> Text,
        _In_ UINT32 Start)
    {
        try
        {
            m_Source = std::make_shared<SEGMENT_SOURCE<Traits>>();
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        m_Source->Breaker = Breaker;
        m_Source->Text = std::move(Text);
        m_Source->Start = Start;

        const std::wstring &Source = *m_Source->Text;
        return Traits::Tokenize(Breaker->Get(), Source.c_str(), static_cast<UINT32>(Source.size()), Start, Start,
                                LazyMode::Expand, false, m_Source->Segments);
    }

    bool IsEmpty() const noexcept { return m_Source->Segments.empty(); }
    VOID Invalidate() noexcept { m_Source->Valid = false; }

    STDMETHODIMP
    First(
        _Outptr_ wfc::IIterator<typename Traits::Logical *> **Iterator) override
    {
        if (!Iterator)
            return E_POINTER;
        *Iterator = nullptr;
        if (!m_Source->Valid)
            return E_ILLEGAL_METHOD_CALL;

        rt::ComPtr<SegmentIterator<Traits, Reverse>> Created = rt::Make<SegmentIterator<Traits, Reverse>>();
        if (!Created)
            return E_OUTOFMEMORY;
        HRESULT Status = Created->Initialize(m_Source);
        if (FAILED(Status))
            return Status;
        *Iterator = Created.Detach();
        return S_OK;
    }

private:
    std::shared_ptr<SEGMENT_SOURCE<Traits>> m_Source;
};

/* Code shared by the two segmenters */
template <class Traits>
class SegmenterCore
{
public:
    using SEGMENTS = std::vector<rt::ComPtr<typename Traits::Segment>>;

    HRESULT
    Initialize(
        _In_ HSTRING Language)
    {
        if (rt::HasEmbeddedNull(Language) || !GlIsWellFormedTag(rt::View(Language)))
            return GlOriginate(E_INVALIDARG, L"language");

        std::wstring Resolved;
        HRESULT Status = DtGetWordBreaker(rt::View(Language), m_Breaker, Resolved);
        if (FAILED(Status))
            return Status;
        return m_Resolved.Set(Resolved);
    }

    HRESULT
    ResolvedLanguage(
        _Out_ HSTRING *Value)
    {
        return m_Resolved.CopyTo(Value);
    }

    HRESULT
    TokenAt(
        _In_ HSTRING Text,
        _In_ UINT32 StartIndex,
        _Outptr_result_maybenull_ typename Traits::Abi **Result)
    {
        if (!Result)
            return E_POINTER;
        *Result = nullptr;

        WorkLock Lock;
        UINT32 Length = 0;
        PCWSTR Buffer = WindowsGetStringRawBuffer(Text, &Length);

        if (StartIndex > Length - 1)
            return GlOriginate(E_BOUNDS, L"startIndex");
        if (Length == 0)
            return S_OK;

        SEGMENTS Segments;
        HRESULT Status = Traits::Tokenize(m_Breaker->Get(), Buffer, Length, StartIndex, StartIndex + 1, LazyMode::Single, false,
                                          Segments);
        if (FAILED(Status))
            return Status;

        for (rt::ComPtr<typename Traits::Segment> &Segment : Segments)
        {
            if (StartIndex < Segment->End())
            {
                *Result = Segment.Detach();
                break;
            }
        }
        return S_OK;
    }

    HRESULT
    Tokens(
        _In_ HSTRING Text,
        _Outptr_ wfc::IVectorView<typename Traits::Logical *> **Result)
    {
        if (!Result)
            return E_POINTER;
        *Result = nullptr;

        WorkLock Lock;
        UINT32 Length = 0;
        PCWSTR Buffer = WindowsGetStringRawBuffer(Text, &Length);

        SEGMENTS Segments;
        HRESULT Status = Traits::Tokenize(m_Breaker->Get(), Buffer, Length, 0, Length, LazyMode::None, true, Segments);
        if (FAILED(Status))
            return Status;

        std::vector<rt::ComPtr<typename Traits::Abi>> Items;
        try
        {
            for (const rt::ComPtr<typename Traits::Segment> &Segment : Segments)
                Items.emplace_back(Segment.Get());
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        return DtCreateObjectView<typename Traits::Logical, typename Traits::Abi>(std::move(Items), Result);
    }

    /* Hands the handler the words around StartIndex, both directions, valid only during the call */
    HRESULT
    Tokenize(
        _In_ HSTRING Text,
        _In_ UINT32 StartIndex,
        _In_opt_ typename Traits::Handler *Handler)
    {
        WorkLock Lock;
        UINT32 Length = 0;
        PCWSTR Buffer = WindowsGetStringRawBuffer(Text, &Length);

        if (StartIndex > Length)
            return GlOriginate(E_BOUNDS, L"startIndex");
        if (!Handler)
            return GlOriginate(E_POINTER, L"handler");

        std::shared_ptr<const std::wstring> Copy;
        try
        {
            Copy = std::make_shared<const std::wstring>(Buffer, Length);
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }

        rt::ComPtr<SegmentIterable<Traits, false>> Forward = rt::Make<SegmentIterable<Traits, false>>();
        if (!Forward)
            return E_OUTOFMEMORY;
        HRESULT Status = Forward->Initialize(m_Breaker, Copy, StartIndex);
        if (FAILED(Status) || Forward->IsEmpty())
            return Status;

        rt::ComPtr<SegmentIterable<Traits, true>> Backward = rt::Make<SegmentIterable<Traits, true>>();
        if (!Backward)
            return E_OUTOFMEMORY;
        Status = Backward->Initialize(m_Breaker, Copy, StartIndex);
        if (FAILED(Status))
            return Status;

        Status = Handler->Invoke(Backward.Get(), Forward.Get());
        Backward->Invalidate();
        Forward->Invalidate();
        return Status;
    }

private:
    DT_BREAKER m_Breaker;
    rt::String m_Resolved;
};

class WordsSegmenter final : public rt::Object<WordsSegmenter, wdt::IWordsSegmenter>
{
public:
    static const wchar_t *ClassName() { return L"Windows.Data.Text.WordsSegmenter"; }

    HRESULT
    Initialize(
        _In_ HSTRING Language)
    {
        return m_Core.Initialize(Language);
    }

    STDMETHODIMP
    get_ResolvedLanguage(
        _Out_ HSTRING *Value) override
    {
        return m_Core.ResolvedLanguage(Value);
    }

    STDMETHODIMP
    GetTokenAt(
        _In_ HSTRING Text,
        _In_ UINT32 StartIndex,
        _Outptr_result_maybenull_ wdt::IWordSegment **Result) override
    {
        return m_Core.TokenAt(Text, StartIndex, Result);
    }

    STDMETHODIMP
    GetTokens(
        _In_ HSTRING Text,
        _Outptr_ wfc::IVectorView<wdt::WordSegment *> **Result) override
    {
        return m_Core.Tokens(Text, Result);
    }

    STDMETHODIMP
    Tokenize(
        _In_ HSTRING Text,
        _In_ UINT32 StartIndex,
        _In_opt_ wdt::IWordSegmentsTokenizingHandler *Handler) override
    {
        return m_Core.Tokenize(Text, StartIndex, Handler);
    }

private:
    SegmenterCore<WordTraits> m_Core;
};

class SelectableWordsSegmenter final : public rt::Object<SelectableWordsSegmenter, wdt::ISelectableWordsSegmenter>
{
public:
    static const wchar_t *ClassName() { return L"Windows.Data.Text.SelectableWordsSegmenter"; }

    HRESULT
    Initialize(
        _In_ HSTRING Language)
    {
        return m_Core.Initialize(Language);
    }

    STDMETHODIMP
    get_ResolvedLanguage(
        _Out_ HSTRING *Value) override
    {
        return m_Core.ResolvedLanguage(Value);
    }

    STDMETHODIMP
    GetTokenAt(
        _In_ HSTRING Text,
        _In_ UINT32 StartIndex,
        _Outptr_result_maybenull_ wdt::ISelectableWordSegment **Result) override
    {
        return m_Core.TokenAt(Text, StartIndex, Result);
    }

    STDMETHODIMP
    GetTokens(
        _In_ HSTRING Text,
        _Outptr_ wfc::IVectorView<wdt::SelectableWordSegment *> **Result) override
    {
        return m_Core.Tokens(Text, Result);
    }

    STDMETHODIMP
    Tokenize(
        _In_ HSTRING Text,
        _In_ UINT32 StartIndex,
        _In_opt_ wdt::ISelectableWordSegmentsTokenizingHandler *Handler) override
    {
        return m_Core.Tokenize(Text, StartIndex, Handler);
    }

private:
    SegmenterCore<SelectableTraits> m_Core;
};

template <class Segmenter, class Interface>
HRESULT
CreateSegmenter(
    _In_ HSTRING Language,
    _Outptr_ Interface **Result)
{
    if (!Result)
        return E_POINTER;
    *Result = nullptr;

    rt::ComPtr<Segmenter> Created = rt::Make<Segmenter>();
    if (!Created)
        return E_OUTOFMEMORY;
    HRESULT Status = Created->Initialize(Language);
    if (FAILED(Status))
        return Status;
    *Result = Created.Detach();
    return S_OK;
}

class WordsSegmenterFactory final : public rt::ActivationFactory<WordsSegmenterFactory, wdt::IWordsSegmenterFactory>
{
public:
    static const wchar_t *ClassName() { return L"Windows.Data.Text.WordsSegmenter"; }

    STDMETHODIMP
    CreateWithLanguage(
        _In_ HSTRING Language,
        _Outptr_ wdt::IWordsSegmenter **Result) override
    {
        return CreateSegmenter<WordsSegmenter>(Language, Result);
    }
};

class SelectableWordsSegmenterFactory final
    : public rt::ActivationFactory<SelectableWordsSegmenterFactory, wdt::ISelectableWordsSegmenterFactory>
{
public:
    static const wchar_t *ClassName() { return L"Windows.Data.Text.SelectableWordsSegmenter"; }

    STDMETHODIMP
    CreateWithLanguage(
        _In_ HSTRING Language,
        _Outptr_ wdt::ISelectableWordsSegmenter **Result) override
    {
        return CreateSegmenter<SelectableWordsSegmenter>(Language, Result);
    }
};

}

HRESULT
GlCreateWordsSegmenterFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<WordsSegmenterFactory>(Factory);
}

HRESULT
GlCreateSelectableWordsSegmenterFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<SelectableWordsSegmenterFactory>(Factory);
}
