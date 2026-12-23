/*
 * PROJECT:     ReactOS Text Input Host
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Key layouts of the touch keyboard
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

enum TIH_ACTION
{
    TihText,
    TihKey,
    TihShift,
    TihPage,
    TihHide
};

enum TIH_PAGE
{
    TihPageLetters,
    TihPageSymbols,
    TihPageEmoji,
    TihPageCount
};

struct TIH_KEY
{
    PCWSTR Label;
    TIH_ACTION Action;
    /* Typed text for TihText, the virtual key for TihKey, the page for TihPage */
    PCWSTR Text;
    WORD Value;
    /* Width in key units */
    BYTE Width;
};

struct TIH_ROW
{
    const TIH_KEY *Keys;
    UINT Count;
};

constexpr UINT TihRowCount = 4;

/* Labels of keys that act rather than type */
#define TIH_LABEL_BACK  L"\x232B"
#define TIH_LABEL_ENTER L"\x21B5"
#define TIH_LABEL_SHIFT L"\x21E7"
#define TIH_LABEL_LEFT  L"\x2190"
#define TIH_LABEL_RIGHT L"\x2192"
#define TIH_LABEL_HIDE  L"\x2328\x2193"
#define TIH_LABEL_EMOJI L"\x263A"

#define TIH_TEXT(Character) { L##Character, TihText, L##Character, 0, 2 }

namespace TihLayout
{
    constexpr TIH_KEY LettersRow1[] = {
        TIH_TEXT("q"), TIH_TEXT("w"), TIH_TEXT("e"), TIH_TEXT("r"), TIH_TEXT("t"),
        TIH_TEXT("y"), TIH_TEXT("u"), TIH_TEXT("i"), TIH_TEXT("o"), TIH_TEXT("p"),
        { TIH_LABEL_BACK, TihKey, nullptr, VK_BACK, 3 },
    };
    constexpr TIH_KEY LettersRow2[] = {
        { L"Tab", TihKey, nullptr, VK_TAB, 2 },
        TIH_TEXT("a"), TIH_TEXT("s"), TIH_TEXT("d"), TIH_TEXT("f"), TIH_TEXT("g"),
        TIH_TEXT("h"), TIH_TEXT("j"), TIH_TEXT("k"), TIH_TEXT("l"),
        { TIH_LABEL_ENTER, TihKey, nullptr, VK_RETURN, 3 },
    };
    constexpr TIH_KEY LettersRow3[] = {
        { TIH_LABEL_SHIFT, TihShift, nullptr, 0, 3 },
        TIH_TEXT("z"), TIH_TEXT("x"), TIH_TEXT("c"), TIH_TEXT("v"), TIH_TEXT("b"),
        TIH_TEXT("n"), TIH_TEXT("m"), TIH_TEXT(","), TIH_TEXT("."), TIH_TEXT("?"),
    };
    constexpr TIH_KEY LettersRow4[] = {
        { L"&123", TihPage, nullptr, TihPageSymbols, 3 },
        { TIH_LABEL_EMOJI, TihPage, nullptr, TihPageEmoji, 2 },
        { L" ", TihText, L" ", 0, 12 },
        { TIH_LABEL_LEFT, TihKey, nullptr, VK_LEFT, 2 },
        { TIH_LABEL_RIGHT, TihKey, nullptr, VK_RIGHT, 2 },
        { TIH_LABEL_HIDE, TihHide, nullptr, 0, 3 },
    };

    constexpr TIH_KEY SymbolsRow1[] = {
        TIH_TEXT("1"), TIH_TEXT("2"), TIH_TEXT("3"), TIH_TEXT("4"), TIH_TEXT("5"),
        TIH_TEXT("6"), TIH_TEXT("7"), TIH_TEXT("8"), TIH_TEXT("9"), TIH_TEXT("0"),
        { TIH_LABEL_BACK, TihKey, nullptr, VK_BACK, 3 },
    };
    constexpr TIH_KEY SymbolsRow2[] = {
        TIH_TEXT("@"), TIH_TEXT("#"), TIH_TEXT("$"), TIH_TEXT("%"), TIH_TEXT("&"),
        TIH_TEXT("*"), TIH_TEXT("-"), TIH_TEXT("+"), TIH_TEXT("("), TIH_TEXT(")"),
        { TIH_LABEL_ENTER, TihKey, nullptr, VK_RETURN, 3 },
    };
    constexpr TIH_KEY SymbolsRow3[] = {
        TIH_TEXT("!"), TIH_TEXT("\""), TIH_TEXT("'"), TIH_TEXT(":"), TIH_TEXT(";"),
        TIH_TEXT("/"), TIH_TEXT("="), TIH_TEXT("_"), TIH_TEXT(","), TIH_TEXT("."),
        TIH_TEXT("?"),
    };
    constexpr TIH_KEY SymbolsRow4[] = {
        { L"abc", TihPage, nullptr, TihPageLetters, 3 },
        { TIH_LABEL_EMOJI, TihPage, nullptr, TihPageEmoji, 2 },
        { L" ", TihText, L" ", 0, 12 },
        { TIH_LABEL_LEFT, TihKey, nullptr, VK_LEFT, 2 },
        { TIH_LABEL_RIGHT, TihKey, nullptr, VK_RIGHT, 2 },
        { TIH_LABEL_HIDE, TihHide, nullptr, 0, 3 },
    };

    constexpr TIH_KEY EmojiRow1[] = {
        TIH_TEXT("\xD83D\xDE00"), TIH_TEXT("\xD83D\xDE02"), TIH_TEXT("\xD83D\xDE0A"), TIH_TEXT("\xD83D\xDE0D"),
        TIH_TEXT("\xD83D\xDE0E"), TIH_TEXT("\xD83D\xDE22"), TIH_TEXT("\xD83D\xDE2E"), TIH_TEXT("\xD83D\xDE21"),
        TIH_TEXT("\xD83E\xDD14"), TIH_TEXT("\xD83D\xDE34"),
        { TIH_LABEL_BACK, TihKey, nullptr, VK_BACK, 3 },
    };
    constexpr TIH_KEY EmojiRow2[] = {
        TIH_TEXT("\xD83D\xDC4D"), TIH_TEXT("\xD83D\xDC4E"), TIH_TEXT("\xD83D\xDC4F"), TIH_TEXT("\xD83D\xDE4F"),
        TIH_TEXT("\xD83D\xDCAA"), TIH_TEXT("\xD83D\xDC4B"), TIH_TEXT("\x270C"), TIH_TEXT("\xD83D\xDC40"),
        TIH_TEXT("\xD83D\xDD25"), TIH_TEXT("\x2728"),
        { TIH_LABEL_ENTER, TihKey, nullptr, VK_RETURN, 3 },
    };
    constexpr TIH_KEY EmojiRow3[] = {
        TIH_TEXT("\x2764"), TIH_TEXT("\xD83D\xDC94"), TIH_TEXT("\x2B50"), TIH_TEXT("\x2600"),
        TIH_TEXT("\xD83C\xDF19"), TIH_TEXT("\xD83C\xDF89"), TIH_TEXT("\xD83C\xDF81"), TIH_TEXT("\x2615"),
        TIH_TEXT("\xD83C\xDF55"), TIH_TEXT("\xD83D\xDE80"), TIH_TEXT("\x2714"),
    };
    constexpr TIH_KEY EmojiRow4[] = {
        { L"abc", TihPage, nullptr, TihPageLetters, 3 },
        { L"&123", TihPage, nullptr, TihPageSymbols, 3 },
        { L" ", TihText, L" ", 0, 13 },
        { TIH_LABEL_LEFT, TihKey, nullptr, VK_LEFT, 2 },
        { TIH_LABEL_RIGHT, TihKey, nullptr, VK_RIGHT, 2 },
        { TIH_LABEL_HIDE, TihHide, nullptr, 0, 3 },
    };

#define TIH_ROW_OF(Keys) { Keys, ARRAYSIZE(Keys) }

    constexpr TIH_ROW Pages[TihPageCount][TihRowCount] = {
        { TIH_ROW_OF(LettersRow1), TIH_ROW_OF(LettersRow2), TIH_ROW_OF(LettersRow3), TIH_ROW_OF(LettersRow4) },
        { TIH_ROW_OF(SymbolsRow1), TIH_ROW_OF(SymbolsRow2), TIH_ROW_OF(SymbolsRow3), TIH_ROW_OF(SymbolsRow4) },
        { TIH_ROW_OF(EmojiRow1), TIH_ROW_OF(EmojiRow2), TIH_ROW_OF(EmojiRow3), TIH_ROW_OF(EmojiRow4) },
    };

#undef TIH_ROW_OF
}

#undef TIH_TEXT
