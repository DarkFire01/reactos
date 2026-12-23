/*
 * PROJECT:     ReactOS Windows.Globalization
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Word breakers behind the Windows.Data.Text segmenters
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "datatext.hpp"

#include <algorithm>
#include <atomic>
#include <map>

/* Lowest closeness at which an installed word breaker serves a language */
#define DT_MIN_CLOSENESS        75
#define DT_INSTALLED_MAX_TOKEN  1024
#define DT_NEUTRAL_MAX_TOKEN    0xFFFFFFFF

/* How many characters before the start index are inspected for script and spaces */
#define DT_SCRIPT_WINDOW        38
#define DT_SPACE_WINDOW         500
#define DT_MAX_SCRIPTS          5

namespace
{

/* What one piece of text is to the default segmenter */
enum class TokenKind
{
    None,
    Other,
    Newline,
    Regional,
    Katakana,
    Letter,
    MidLetter,
    MidNum,
    MidNumLet,
    Numeric,
    ExtendNumLet,
    Pangkon,
    Javanese
};

struct DT_TOKEN
{
    PCWSTR Start;
    PCWSTR End;
    TokenKind Kind;
    bool Content;
};

bool
IsTrailingClass(
    _In_ DT_BREAK_CLASS Class)
{
    return Class == DtBreakExtend || Class == DtBreakFormat || Class == DtBreakJamoV || Class == DtBreakJamoT;
}

UINT32
ReadCodepoint(
    _Inout_ PCWSTR &Cursor,
    _In_ PCWSTR End)
{
    UINT32 Value = *Cursor++;

    if (IS_HIGH_SURROGATE(Value) && Cursor != End && IS_LOW_SURROGATE(*Cursor))
    {
        Value = 0x10000 + ((Value - 0xD800) << 10) + (*Cursor - 0xDC00);
        Cursor++;
    }
    return Value;
}

/* Reads the token at Position: one code point and the extending marks after it */
DT_TOKEN
ReadToken(
    _In_ PCWSTR Position,
    _In_ PCWSTR End)
{
    DT_TOKEN Token = { Position, Position, TokenKind::None, false };
    bool ForcedContent = true;

    if (Position == End)
        return Token;

    PCWSTR Cursor = Position;
    UINT32 Codepoint = ReadCodepoint(Cursor, End);

    switch (DtBreakClassOf(Codepoint))
    {
        case DtBreakLetter:
            Token.Kind = TokenKind::Letter;
            break;
        case DtBreakNumeric:
            Token.Kind = TokenKind::Numeric;
            break;
        case DtBreakRegional:
            Token.Kind = TokenKind::Regional;
            break;
        case DtBreakKatakana:
            Token.Kind = TokenKind::Katakana;
            break;
        case DtBreakJavanese:
            Token.Kind = TokenKind::Javanese;
            break;
        case DtBreakCr:
        case DtBreakLf:
        case DtBreakNewline:
            /* Line ends stand alone and never carry marks */
            Token.Kind = TokenKind::Newline;
            Token.End = Cursor;
            return Token;
        case DtBreakMidLetter:
            Token.Kind = TokenKind::MidLetter;
            ForcedContent = false;
            break;
        case DtBreakMidNum:
            Token.Kind = TokenKind::MidNum;
            ForcedContent = false;
            break;
        case DtBreakMidNumLet:
            Token.Kind = TokenKind::MidNumLet;
            ForcedContent = false;
            break;
        case DtBreakExtendNumLet:
            Token.Kind = TokenKind::ExtendNumLet;
            ForcedContent = false;
            break;
        case DtBreakPangkon:
            Token.Kind = TokenKind::Pangkon;
            ForcedContent = false;
            break;
        default:
            Token.Kind = TokenKind::Other;
            ForcedContent = false;
            break;
    }
    Token.Content = ForcedContent || DtIsAlphabetic(Codepoint);

    while (Cursor != End)
    {
        PCWSTR Next = Cursor;

        if (!IsTrailingClass(DtBreakClassOf(ReadCodepoint(Next, End))))
            break;
        Cursor = Next;
    }
    Token.End = Cursor;
    return Token;
}

/* Splits one chunk of text into words the way the Unicode default segmenter does */
class WordScanner
{
public:
    WordScanner(
        _In_ PCWSTR Begin,
        _In_ PCWSTR End,
        _In_ bool JoinMidLetter) : m_End(End), m_JoinMidLetter(JoinMidLetter)
    {
        m_Token = ReadToken(Begin, End);
    }

    /* Finds the next word with content; false once the text is used up */
    bool
    NextWord(
        _Out_ PCWSTR &WordStart,
        _Out_ PCWSTR &WordEnd)
    {
        while (m_Token.Start != m_End)
        {
            WordStart = m_Token.Start;
            m_WordContent = m_Token.Content;
            ScanWord();
            if (m_WordContent)
            {
                WordEnd = m_Token.Start;
                return true;
            }
        }
        return false;
    }

private:
    bool
    Step()
    {
        m_WordContent = m_WordContent || m_Token.Content;
        m_Token = ReadToken(m_Token.End, m_End);
        return m_Token.Start != m_End;
    }

    void
    StepOver(
        _In_ TokenKind Kind)
    {
        while (Step() && m_Token.Kind == Kind)
            ;
    }

    /* Takes the token after the current one when it has the kind given */
    bool
    JoinThrough(
        _In_ TokenKind Kind)
    {
        DT_TOKEN Ahead = ReadToken(m_Token.End, m_End);

        if (Ahead.Kind != Kind)
            return false;
        m_WordContent = m_WordContent || m_Token.Content;
        m_Token = Ahead;
        return true;
    }

    void
    ScanWord()
    {
        TokenKind Kind = m_Token.Kind;

        for (;;)
        {
            switch (Kind)
            {
                case TokenKind::Regional:
                case TokenKind::Newline:
                    StepOver(Kind);
                    return;

                case TokenKind::Letter:
                    StepOver(Kind);
                    if (m_Token.Kind == TokenKind::ExtendNumLet || m_Token.Kind == TokenKind::Numeric)
                        break;
                    if ((m_Token.Kind == TokenKind::MidLetter || m_Token.Kind == TokenKind::MidNumLet) &&
                        m_JoinMidLetter && JoinThrough(TokenKind::Letter))
                    {
                        break;
                    }
                    return;

                case TokenKind::Katakana:
                    StepOver(Kind);
                    if (m_Token.Kind == TokenKind::ExtendNumLet)
                        break;
                    return;

                case TokenKind::Numeric:
                    StepOver(Kind);
                    if (m_Token.Kind == TokenKind::Letter || m_Token.Kind == TokenKind::ExtendNumLet)
                        break;
                    if ((m_Token.Kind == TokenKind::MidNum || m_Token.Kind == TokenKind::MidNumLet) &&
                        JoinThrough(TokenKind::Numeric))
                    {
                        break;
                    }
                    return;

                case TokenKind::ExtendNumLet:
                    StepOver(Kind);
                    if (m_Token.Kind == TokenKind::Katakana || m_Token.Kind == TokenKind::Letter ||
                        m_Token.Kind == TokenKind::Numeric)
                    {
                        break;
                    }
                    return;

                case TokenKind::Javanese:
                    /* A pangkon joins the Javanese letters on both sides of it */
                    if (Step() && m_Token.Kind == TokenKind::Pangkon && Step() && m_Token.Kind == TokenKind::Javanese)
                        Step();
                    return;

                default:
                    Step();
                    return;
            }
            Kind = m_Token.Kind;
        }
    }

    PCWSTR m_End;
    bool m_JoinMidLetter;
    DT_TOKEN m_Token;
    bool m_WordContent = false;
};

/* The breaker used when no installed one serves a language */
class NeutralWordBreaker final : public IWordBreaker
{
public:
    NeutralWordBreaker() noexcept
    {
        rt::ObjectCount.fetch_add(1);
    }

    ~NeutralWordBreaker()
    {
        rt::ObjectCount.fetch_sub(1);
    }

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Iid,
        _COM_Outptr_ void **Object) override
    {
        if (!Object)
            return E_POINTER;
        if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, __uuidof(IWordBreaker)))
        {
            *Object = static_cast<IWordBreaker *>(this);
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
    Init(
        _In_ BOOL Query,
        _In_ ULONG MaxTokenSize,
        _Out_ BOOL *License) override
    {
        UNREFERENCED_PARAMETER(Query);

        if (!License)
            return E_INVALIDARG;
        *License = TRUE;
        m_MaxTokenSize = std::max(MaxTokenSize, 1UL);
        return S_OK;
    }

    STDMETHODIMP
    BreakText(
        _In_ TEXT_SOURCE *Source,
        _In_ IWordSink *WordSink,
        _In_opt_ IPhraseSink *PhraseSink) override
    {
        if (!Source)
            return E_INVALIDARG;
        if (!WordSink)
            return PhraseSink ? E_POINTER : E_INVALIDARG;
        if (m_MaxTokenSize == 0)
            return E_FAIL;

        for (;;)
        {
            if (!Source->pfnFillTextBuffer || !Source->awcBuffer || Source->iCur > Source->iEnd)
                return E_INVALIDARG;

            PCWSTR Buffer = Source->awcBuffer;
            WordScanner Scanner(Buffer + Source->iCur, Buffer + Source->iEnd, false);
            PCWSTR WordStart;
            PCWSTR WordEnd;

            while (Scanner.NextWord(WordStart, WordEnd))
            {
                /* Words longer than the token limit go out in pieces */
                while (WordStart != WordEnd)
                {
                    ULONG Count = static_cast<ULONG>(std::min<size_t>(WordEnd - WordStart, m_MaxTokenSize));
                    HRESULT Status = WordSink->PutWord(Count, WordStart, Count, static_cast<ULONG>(WordStart - Buffer));

                    if (FAILED(Status))
                        return Status;
                    WordStart += Count;
                }
            }

            if (FAILED(Source->pfnFillTextBuffer(Source)))
                return S_OK;
        }
    }

    STDMETHODIMP
    ComposePhrase(
        _In_reads_opt_(NounLength) const WCHAR *Noun,
        _In_ ULONG NounLength,
        _In_reads_opt_(ModifierLength) const WCHAR *Modifier,
        _In_ ULONG ModifierLength,
        _In_ ULONG AttachmentType,
        _Out_writes_opt_(*PhraseLength) WCHAR *Phrase,
        _Inout_opt_ ULONG *PhraseLength) override
    {
        UNREFERENCED_PARAMETER(NounLength);
        UNREFERENCED_PARAMETER(ModifierLength);
        UNREFERENCED_PARAMETER(AttachmentType);

        if (PhraseLength && *PhraseLength)
        {
            if (Phrase)
                Phrase[0] = UNICODE_NULL;
            *PhraseLength = 0;
        }
        if (!Noun)
            return E_POINTER;
        return Modifier ? E_NOTIMPL : E_POINTER;
    }

    STDMETHODIMP
    GetLicenseToUse(
        _Outptr_ const WCHAR **License) override
    {
        if (!License)
            return E_INVALIDARG;
        *License = L"Copyright ReactOS Team. All rights reserved.";
        return S_OK;
    }

private:
    std::atomic<ULONG> m_References{ 1 };
    ULONG m_MaxTokenSize = 0;
};

struct DT_BREAKER_ENTRY
{
    CLSID Clsid;
    std::wstring Tag;
};

struct GuidLess
{
    bool
    operator()(
        _In_ const GUID &Left,
        _In_ const GUID &Right) const
    {
        return memcmp(&Left, &Right, sizeof(Left)) < 0;
    }
};

/* Installed word breakers by language, and the breakers made so far by CLSID */
class BreakerRegistry
{
public:
    HRESULT
    EnsureLoaded()
    {
        std::scoped_lock Lock(m_Lock);

        if (m_Loaded)
            return S_OK;

        HRESULT Status = Load();
        if (SUCCEEDED(Status))
            m_Loaded = true;
        return Status;
    }

    DT_BREAKER_ENTRY
    FindBest(
        _In_ std::wstring_view Language) const
    {
        const DT_BREAKER_ENTRY *Found = FindInstalled(Language);

        if (!Found)
        {
            WCHAR Resolved[LOCALE_NAME_MAX_LENGTH];
            std::wstring Name(Language);

            if (ResolveLocaleName(Name.c_str(), Resolved, ARRAYSIZE(Resolved)) > 0)
                Found = FindInstalled(Resolved);
        }
        if (Found)
            return *Found;
        return DT_BREAKER_ENTRY{ GUID_NULL, L"und" };
    }

    HRESULT
    GetBreaker(
        _In_ std::wstring_view Language,
        _Out_ DT_BREAKER &Breaker,
        _Out_ std::wstring &Resolved)
    {
        DT_BREAKER_ENTRY Entry = FindBest(Language);

        Breaker.reset();
        {
            std::scoped_lock Lock(m_Lock);
            auto Cached = m_Breakers.find(Entry.Clsid);

            if (Cached != m_Breakers.end())
                Breaker = Cached->second.lock();
        }

        if (!Breaker)
        {
            HRESULT Status = CreateBreaker(Entry.Clsid, Breaker);
            if (FAILED(Status))
                return Status;
        }

        /* Report the language of a breaker that really loaded, and "und" for the fallback */
        DT_BREAKER_ENTRY Served = FindBest(Language);
        bool Loaded;
        {
            std::scoped_lock Lock(m_Lock);
            Loaded = m_Breakers.find(Served.Clsid) != m_Breakers.end();
        }
        Resolved = Loaded ? Served.Tag : FindBest(L"und").Tag;
        return S_OK;
    }

private:
    static UINT32
    Closeness(
        _In_ std::wstring_view Wanted,
        _In_ std::wstring_view Offered)
    {
        GL_TAG WantedTag;
        GL_TAG OfferedTag;

        if (!GlParseTag(Wanted, WantedTag) || !GlParseTag(Offered, OfferedTag))
            return 0;
        if (!GlEqualNoCase(WantedTag.Language, OfferedTag.Language))
            return 0;

        std::wstring WantedScript = GlScriptOf(Wanted);
        std::wstring OfferedScript = GlScriptOf(Offered);
        if (!WantedScript.empty() && !OfferedScript.empty() && !GlEqualNoCase(WantedScript, OfferedScript))
            return 50;

        UINT32 Score = 100;
        if (!WantedTag.Region.empty() && !OfferedTag.Region.empty() && !GlEqualNoCase(WantedTag.Region, OfferedTag.Region))
            Score -= 5;
        else if (WantedTag.Region.empty() != OfferedTag.Region.empty())
            Score -= 2;
        return Score;
    }

    const DT_BREAKER_ENTRY *
    FindInstalled(
        _In_ std::wstring_view Language) const
    {
        const DT_BREAKER_ENTRY *Best = nullptr;
        UINT32 BestScore = DT_MIN_CLOSENESS - 1;

        for (const DT_BREAKER_ENTRY &Entry : m_Entries)
        {
            UINT32 Score = Closeness(Language, Entry.Tag);

            if (Score > BestScore)
            {
                Best = &Entry;
                BestScore = Score;
            }
        }
        return Best;
    }

    static HRESULT
    ReadEntry(
        _In_ HKEY Root,
        _In_ PCWSTR Name,
        _Inout_ std::vector<DT_BREAKER_ENTRY> &Entries)
    {
        WCHAR ClassText[39];
        DWORD Size = sizeof(ClassText);
        LSTATUS Error = RegGetValueW(Root, Name, L"WBreakerClass", RRF_RT_REG_SZ, nullptr, ClassText, &Size);

        if (Error != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Error);

        CLSID Clsid = GUID_NULL;
        if (ClassText[0] != UNICODE_NULL)
        {
            HRESULT Status = CLSIDFromString(ClassText, &Clsid);
            if (FAILED(Status))
                return Status;
        }

        DWORD Locale = 0;
        Size = sizeof(Locale);
        Error = RegGetValueW(Root, Name, L"Locale", RRF_RT_REG_DWORD, nullptr, &Locale, &Size);
        if (Error != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Error);

        std::wstring Tag;
        if (Locale == 0x081A)
        {
            Tag = L"sr-Latn";
        }
        else if (Locale == 0x0C1A)
        {
            Tag = L"sr-Cyrl";
        }
        else if (Locale != 0)
        {
            WCHAR LocaleName[LOCALE_NAME_MAX_LENGTH];

            if (!LCIDToLocaleName(Locale, LocaleName, ARRAYSIZE(LocaleName), LOCALE_ALLOW_NEUTRAL_NAMES))
                return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
            Tag = LocaleName;
        }

        if (!Tag.empty() && !IsEqualGUID(Clsid, GUID_NULL))
            Entries.push_back({ Clsid, std::move(Tag) });
        return S_OK;
    }

    HRESULT
    Load()
    {
        HKEY Root;
        LSTATUS Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\ContentIndex\\Language", 0,
                                      KEY_ENUMERATE_SUB_KEYS | KEY_QUERY_VALUE, &Root);
        if (Error != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Error);

        std::vector<DT_BREAKER_ENTRY> Entries;
        HRESULT Status = S_OK;

        for (DWORD Index = 0;; Index++)
        {
            WCHAR Name[256];
            DWORD NameLength = ARRAYSIZE(Name);

            Error = RegEnumKeyExW(Root, Index, Name, &NameLength, nullptr, nullptr, nullptr, nullptr);
            if (Error == ERROR_NO_MORE_ITEMS)
                break;
            if (Error != ERROR_SUCCESS)
            {
                Status = HRESULT_FROM_WIN32(Error);
                break;
            }

            Status = ReadEntry(Root, Name, Entries);
            if (FAILED(Status))
                break;
        }
        RegCloseKey(Root);
        if (FAILED(Status))
            return Status;

        m_Entries = std::move(Entries);

        /* Khmu has no breaker of its own and borrows the Simplified Chinese one */
        if (!FindInstalled(L"khb"))
        {
            for (const DT_BREAKER_ENTRY &Entry : m_Entries)
            {
                if (GlEqualNoCase(Entry.Tag, L"zh-CN"))
                {
                    DT_BREAKER_ENTRY Copy{ Entry.Clsid, L"khb" };
                    m_Entries.push_back(std::move(Copy));
                    break;
                }
            }
        }

        std::sort(m_Entries.begin(), m_Entries.end(), [](const DT_BREAKER_ENTRY &Left, const DT_BREAKER_ENTRY &Right) {
            return Left.Tag < Right.Tag;
        });
        return S_OK;
    }

    HRESULT
    CreateBreaker(
        _In_ REFCLSID Clsid,
        _Out_ DT_BREAKER &Breaker)
    {
        rt::ComPtr<IWordBreaker> Created;
        bool Neutral = IsEqualGUID(Clsid, GUID_NULL);
        bool Fallback = false;

        if (!Neutral)
        {
            HRESULT Status = CoCreateInstance(Clsid, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IWordBreaker), Created.PutVoid());

            /* A registered breaker whose server is gone falls back to the neutral one, uncached */
            if (Status == HRESULT_FROM_WIN32(ERROR_NOT_FOUND))
            {
                Neutral = true;
                Fallback = true;
            }
            else if (FAILED(Status))
            {
                return Status;
            }
        }

        if (Neutral)
        {
            Created = rt::Adopt<IWordBreaker>(new (std::nothrow) NeutralWordBreaker());
            if (!Created)
                return E_OUTOFMEMORY;
        }

        BOOL License = FALSE;
        HRESULT Status = Created->Init(TRUE, Neutral ? DT_NEUTRAL_MAX_TOKEN : DT_INSTALLED_MAX_TOKEN, &License);
        if (FAILED(Status))
            return Status;

        try
        {
            Breaker = std::make_shared<rt::ComPtr<IWordBreaker>>(std::move(Created));
            if (!Fallback)
            {
                std::scoped_lock Lock(m_Lock);
                m_Breakers[Clsid] = Breaker;
            }
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        return S_OK;
    }

    std::mutex m_Lock;
    bool m_Loaded = false;
    std::vector<DT_BREAKER_ENTRY> m_Entries;
    std::map<GUID, std::weak_ptr<rt::ComPtr<IWordBreaker>>, GuidLess> m_Breakers;
};

BreakerRegistry &
Registry()
{
    static BreakerRegistry Instance;
    return Instance;
}

/* Scripts whose words are not separated by spaces */
bool
HasSpacelessScript(
    _In_reads_(Length) PCWSTR Text,
    _In_ UINT32 Length,
    _Out_ bool &TooMany)
{
    UINT32 Seen[DT_MAX_SCRIPTS + 1];
    UINT32 SeenCount = 0;
    bool Spaceless = false;
    PCWSTR Cursor = Text;
    PCWSTR End = Text + Length;

    TooMany = false;
    while (Cursor != End)
    {
        UINT32 Script = DtRangeValue(DtScriptRanges, DtScriptRangesCount, ReadCodepoint(Cursor, End), 0);

        if (Script == 0 || std::find(Seen, Seen + SeenCount, Script) != Seen + SeenCount)
            continue;
        if (SeenCount == DT_MAX_SCRIPTS)
        {
            TooMany = true;
            return false;
        }
        Seen[SeenCount++] = Script;
        if (Script < DtSpacelessScriptsCount && DtSpacelessScripts[Script])
            Spaceless = true;
    }
    return Spaceless;
}

}

HRESULT
DtGetWordBreaker(
    _In_ std::wstring_view Language,
    _Out_ DT_BREAKER &Breaker,
    _Out_ std::wstring &Resolved) noexcept
{
    try
    {
        HRESULT Status = Registry().EnsureLoaded();
        if (FAILED(Status))
            return Status;
        return Registry().GetBreaker(Language, Breaker, Resolved);
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
}

UINT32
DtFindBreakStart(
    _In_ PCWSTR Text,
    _In_ UINT32 Index)
{
    UINT32 Scanned = 0;

    while (Scanned != DT_SCRIPT_WINDOW && Index != 0)
    {
        if (Text[Index] == L' ')
            return Index;
        Index--;
        Scanned++;
    }

    /* Text in scripts without spaces may break anywhere, so the position found is good enough */
    bool TooMany;
    if (Scanned == 0 || HasSpacelessScript(&Text[Index], Scanned, TooMany) || TooMany)
        return Index;

    while (Scanned != DT_SPACE_WINDOW && Index != 0)
    {
        if (Text[Index] == L' ')
            return Index;
        Scanned++;
        Index--;
    }
    return 0;
}

bool
DtIsKnownBoundary(
    _In_ PCWSTR Text,
    _In_ UINT32 Index)
{
    return Index == 0 || Text[Index] == L' ' || Text[Index - 1] == L' ';
}
