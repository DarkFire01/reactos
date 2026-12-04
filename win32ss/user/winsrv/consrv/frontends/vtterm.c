/*
 * PROJECT:     ReactOS Console Server DLL
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Virtual terminal sequence processing for text-mode screen buffers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *******************************************************************/

#include <consrv.h>

#define NDEBUG
#include <debug.h>

/* DEFINITIONS ****************************************************************/

#define VT_PARAM_LIMIT      32
#define VT_SUBPARAM_LIMIT   6
#define VT_VALUE_LIMIT      32767
#define VT_OSC_LIMIT        1024
#define VT_REPLY_LIMIT      256
#define VT_TAB_BYTES        (32768 / 8)

/* Parser states */
typedef enum _VT_PARSE_STATE
{
    VtGround = 0,
    VtEscape,
    VtEscapeInter,
    VtCsiEntry,
    VtCsiParam,
    VtCsiInter,
    VtCsiIgnore,
    VtOscParam,
    VtOscString,
    VtOscEscape,
    VtStringIgnore,
    VtStringEscape
} VT_PARSE_STATE;

/* Character sets that can be designated into G0..G3 */
#define VT_CHARSET_ASCII        0
#define VT_CHARSET_DEC_GRAPHICS 1
#define VT_CHARSET_UK           2

/* Color kinds; the order matters for the bold brightening rule */
#define VT_COLOR_DEFAULT    0
#define VT_COLOR_INDEX16    1
#define VT_COLOR_INDEX256   2
#define VT_COLOR_RGB        3

/* Rendition flags. The legacy-visible ones reuse the COMMON_LVB bits. */
#define VT_ATTR_BOLD        0x0001
#define VT_ATTR_FAINT       0x0002
#define VT_ATTR_ITALIC      0x0004
#define VT_ATTR_BLINK       0x0008
#define VT_ATTR_INVISIBLE   0x0010
#define VT_ATTR_CROSSED     0x0020
#define VT_ATTR_UNDERLINE   0x0040
#define VT_ATTR_DUNDERLINE  0x0080
#define VT_ATTR_LEGACY_MASK (COMMON_LVB_GRID_HORIZONTAL | COMMON_LVB_GRID_LVERTICAL | \
                             COMMON_LVB_GRID_RVERTICAL | COMMON_LVB_REVERSE_VIDEO | \
                             COMMON_LVB_UNDERSCORE)

/* Output modes kept by the engine; input modes live on the console */
#define VT_MODE_ORIGIN          0x00000001
#define VT_MODE_INSERT          0x00000002
#define VT_MODE_BRACKETED_PASTE 0x00000004
#define VT_MODE_CURSOR_BLINK    0x00000008

/* Builds a dispatch key out of a private prefix, an intermediate and a final */
#define VT_ID(Prefix, Inter, Final) \
    (((ULONG)(UCHAR)(Prefix) << 16) | ((ULONG)(UCHAR)(Inter) << 8) | (ULONG)(UCHAR)(Final))

typedef struct _VT_RENDITION
{
    UCHAR FgKind;
    UCHAR FgIndex;
    UCHAR BgKind;
    UCHAR BgIndex;
    USHORT Flags;
} VT_RENDITION, *PVT_RENDITION;

typedef struct _VT_CHARSETS
{
    UCHAR Designation[4];
    UCHAR Invoked;
    UCHAR SingleShift;
} VT_CHARSETS, *PVT_CHARSETS;

typedef struct _VT_SAVED_CURSOR
{
    SHORT Column;
    SHORT Row;
    BOOLEAN OriginMode;
    BOOLEAN DelayedWrap;
    VT_RENDITION Rendition;
    VT_CHARSETS Charsets;
} VT_SAVED_CURSOR, *PVT_SAVED_CURSOR;

typedef struct _CONIO_VT_STATE
{
    /* Parser */
    VT_PARSE_STATE State;
    WCHAR Prefix;
    WCHAR Inter;
    UCHAR InterCount;
    USHORT ParamCount;
    BOOLEAN ParamOverflow;
    BOOLEAN SubOverflow;
    UCHAR SubCount[VT_PARAM_LIMIT];
    SHORT Param[VT_PARAM_LIMIT][1 + VT_SUBPARAM_LIMIT];
    ULONG OscId;
    BOOLEAN OscIdValid;
    USHORT OscLength;
    WCHAR Osc[VT_OSC_LIMIT];

    /* Output state */
    VT_RENDITION Rendition;
    USHORT LastLegacy;
    VT_CHARSETS Charsets;
    ULONG Modes;
    SHORT MarginTop;
    SHORT MarginBottom;
    SHORT ViewTop;
    BOOLEAN ViewTopValid;
    BOOLEAN DelayedWrap;
    COORD WrapPosition;
    WCHAR LastPrinted;
    BOOLEAN AcceptC1;
    VT_SAVED_CURSOR Saved[2];

    /* Alternate screen */
    BOOLEAN AltActive;
    PCHAR_INFO AltSave;
    COORD AltSaveSize;
    COORD AltSaveCursor;

    /* Pending replies to the input buffer */
    USHORT ReplyLength;
    WCHAR Reply[VT_REPLY_LIMIT];

    UCHAR TabStops[VT_TAB_BYTES];
} CONIO_VT_STATE, *PCONIO_VT_STATE;

/* Per-write context */
typedef struct _VT_CONTEXT
{
    PFRONTEND FrontEnd;
    PCONSRV_CONSOLE Console;
    PTEXTMODE_SCREEN_BUFFER Buff;
    PCONIO_VT_STATE Vt;
    BOOL Attrib;
    SHORT Width;
    SHORT Height;
    SHORT ViewTop;
    SHORT ViewHeight;
    SHORT DirtyTop;
    SHORT DirtyBottom;
    BOOLEAN RedrawAll;
    BOOLEAN ViewMoved;
} VT_CONTEXT, *PVT_CONTEXT;

/* GLOBALS ********************************************************************/

/* 256-color index to legacy index. The first 16 also swap ANSI and Windows order. */
static const UCHAR VtIndexedToLegacy[256] =
{
    0x0, 0x4, 0x2, 0x6, 0x1, 0x5, 0x3, 0x7, 0x8, 0xC, 0xA, 0xE, 0x9, 0xD, 0xB, 0xF,
    0x0, 0x1, 0x1, 0x1, 0x9, 0x9, 0x2, 0x1, 0x1, 0x1, 0x1, 0x1, 0x2, 0x2, 0x3, 0x3,
    0x3, 0x3, 0x2, 0x2, 0xB, 0xB, 0x3, 0x3, 0xA, 0xA, 0xB, 0xB, 0xB, 0xB, 0xA, 0xA,
    0xA, 0xA, 0xB, 0xB, 0x5, 0x5, 0x5, 0x5, 0x1, 0x1, 0x8, 0x8, 0x1, 0x1, 0x9, 0x9,
    0x2, 0x2, 0x3, 0x3, 0x3, 0x3, 0x2, 0x2, 0xB, 0xB, 0x3, 0x3, 0xA, 0xA, 0xB, 0xB,
    0xB, 0xB, 0xA, 0xA, 0xA, 0xA, 0xB, 0xB, 0x4, 0xD, 0x5, 0x5, 0x5, 0x5, 0x4, 0xD,
    0xD, 0xD, 0xD, 0xD, 0x6, 0x8, 0x8, 0x8, 0x9, 0x9, 0xA, 0xA, 0xB, 0xB, 0x3, 0x3,
    0xA, 0xA, 0xB, 0xB, 0xB, 0xB, 0xA, 0xA, 0xA, 0xA, 0xB, 0xB, 0x4, 0xD, 0xD, 0xD,
    0xD, 0xD, 0x4, 0xC, 0xD, 0xD, 0xD, 0xD, 0x6, 0x6, 0x8, 0x8, 0x9, 0x9, 0x6, 0x6,
    0x7, 0x7, 0x7, 0x7, 0xA, 0xE, 0xE, 0xE, 0x7, 0x7, 0xA, 0xA, 0xE, 0xE, 0xB, 0xB,
    0x4, 0xC, 0xD, 0xD, 0xD, 0xD, 0x4, 0xC, 0xD, 0xD, 0xD, 0xD, 0x6, 0x6, 0xC, 0xC,
    0x7, 0x7, 0x6, 0x6, 0x7, 0x7, 0x7, 0x7, 0x6, 0xE, 0xE, 0xE, 0x7, 0x7, 0xE, 0xE,
    0xE, 0xE, 0xF, 0xF, 0xC, 0xC, 0xD, 0xD, 0xD, 0xD, 0xC, 0xC, 0xC, 0xC, 0xD, 0xD,
    0x6, 0xC, 0xC, 0xC, 0x7, 0x7, 0x6, 0x6, 0x7, 0x7, 0x7, 0x7, 0x6, 0xE, 0xE, 0xE,
    0x7, 0x7, 0xE, 0xE, 0xE, 0xE, 0xF, 0xF, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x8, 0x8,
    0x8, 0x8, 0x8, 0x8, 0x8, 0x8, 0x8, 0x8, 0x7, 0x7, 0x7, 0x7, 0x7, 0x7, 0xF, 0xF,
};

/* RGB to legacy index, keyed by 3 bits of red, 3 of green and 2 of blue */
static const UCHAR VtRgbToLegacy[256] =
{
    0x0, 0x1, 0x1, 0x9, 0x0, 0x0, 0x1, 0x1, 0x2, 0x1, 0x1, 0x1, 0x2, 0x8, 0x1, 0x9,
    0x2, 0x2, 0x3, 0x3, 0x2, 0x2, 0xB, 0x3, 0xA, 0xA, 0xB, 0xB, 0xA, 0xA, 0xA, 0xB,
    0x0, 0x5, 0x1, 0x1, 0x0, 0x0, 0x1, 0x1, 0x8, 0x1, 0x1, 0x1, 0x2, 0x8, 0x1, 0x9,
    0x2, 0x2, 0x3, 0x3, 0x2, 0x2, 0xB, 0x3, 0xA, 0xA, 0xA, 0xB, 0xA, 0xA, 0xA, 0xB,
    0x5, 0x5, 0x5, 0x1, 0x4, 0x5, 0x1, 0x1, 0x8, 0x8, 0x1, 0x9, 0x2, 0x8, 0x9, 0x9,
    0x2, 0x2, 0x3, 0x3, 0x2, 0x2, 0xB, 0x3, 0xA, 0xA, 0xB, 0xB, 0xA, 0xA, 0xA, 0xB,
    0x4, 0x5, 0x5, 0x1, 0x4, 0x5, 0x5, 0x1, 0x8, 0x5, 0x5, 0x1, 0x8, 0x8, 0x9, 0x9,
    0x2, 0x2, 0x8, 0x9, 0xA, 0x2, 0xB, 0x3, 0xA, 0xA, 0xB, 0xB, 0xA, 0xA, 0xA, 0xB,
    0x4, 0xD, 0x5, 0x5, 0x4, 0xD, 0x5, 0x5, 0x4, 0xD, 0xD, 0xD, 0x6, 0x8, 0xD, 0x9,
    0x6, 0x8, 0x8, 0x9, 0xA, 0xA, 0xB, 0x3, 0xA, 0xA, 0xB, 0xB, 0xA, 0xA, 0xA, 0xB,
    0x4, 0xD, 0xD, 0xD, 0x4, 0xD, 0xD, 0xD, 0x4, 0xC, 0xD, 0xD, 0x6, 0xC, 0xD, 0xD,
    0x6, 0x6, 0x8, 0x9, 0x6, 0x6, 0x7, 0x7, 0xA, 0xE, 0xE, 0x7, 0xA, 0xA, 0xE, 0xB,
    0x4, 0xC, 0xD, 0xD, 0x4, 0xC, 0xD, 0xD, 0x4, 0xC, 0xD, 0xD, 0x6, 0xC, 0xC, 0xD,
    0x6, 0x6, 0xC, 0x7, 0x6, 0x6, 0x7, 0x7, 0x6, 0xE, 0xE, 0x7, 0xE, 0xE, 0xE, 0xF,
    0xC, 0xC, 0xD, 0xD, 0xC, 0xC, 0xD, 0xD, 0xC, 0xC, 0xC, 0xD, 0xC, 0xC, 0xC, 0xD,
    0x6, 0xC, 0xC, 0x7, 0x6, 0x6, 0x7, 0x7, 0x6, 0xE, 0xE, 0x7, 0xE, 0xE, 0xE, 0xF,
};

/* DEC Special Graphics for 0x5F..0x7E */
static const WCHAR VtDecGraphics[32] =
{
    0x0020, 0x2666, 0x2592, 0x2409, 0x240C, 0x240D, 0x240A, 0x00B0,
    0x00B1, 0x2424, 0x240B, 0x2518, 0x2510, 0x250C, 0x2514, 0x253C,
    0x23BA, 0x23BB, 0x2500, 0x23BC, 0x23BD, 0x251C, 0x2524, 0x2534,
    0x252C, 0x2502, 0x2264, 0x2265, 0x03C0, 0x2260, 0x00A3, 0x00B7,
};

/* RENDITION ******************************************************************/

static
UCHAR
VtColorToLegacy(
    _In_ UCHAR Kind,
    _In_ UCHAR Index,
    _In_ UCHAR DefaultIndex)
{
    switch (Kind)
    {
        case VT_COLOR_DEFAULT:
            return DefaultIndex;
        case VT_COLOR_RGB:
            return Index;
        default:
            return VtIndexedToLegacy[Index];
    }
}

static
USHORT
VtRenditionToLegacy(
    _In_ PTEXTMODE_SCREEN_BUFFER Buff,
    _In_ PVT_RENDITION Rendition)
{
    USHORT Default = Buff->VtDefaultAttrib;
    USHORT Fg, Bg, Attr;

    Fg = VtColorToLegacy(Rendition->FgKind, Rendition->FgIndex, Default & 0x0F);
    Bg = VtColorToLegacy(Rendition->BgKind, Rendition->BgIndex, (Default >> 4) & 0x0F);

    if ((Rendition->Flags & VT_ATTR_BOLD) && Rendition->FgKind <= VT_COLOR_INDEX16)
        Fg |= FOREGROUND_INTENSITY;

    /* Underline and conceal are not visible in the legacy attribute */
    Attr = Fg | (Bg << 4) | (Rendition->Flags & VT_ATTR_LEGACY_MASK);
    return Attr;
}

static
VOID
VtRenditionFromLegacy(
    _In_ PTEXTMODE_SCREEN_BUFFER Buff,
    _In_ USHORT Attr,
    _Out_ PVT_RENDITION Rendition)
{
    USHORT Default = Buff->VtDefaultAttrib;
    UCHAR Fg = Attr & 0x0F;
    UCHAR Bg = (Attr >> 4) & 0x0F;

    RtlZeroMemory(Rendition, sizeof(*Rendition));
    Rendition->Flags = Attr & VT_ATTR_LEGACY_MASK;

    /* A nibble matching the buffer default stays a default color */
    if (Fg != (Default & 0x0F))
    {
        Rendition->FgKind = VT_COLOR_INDEX16;
        Rendition->FgIndex = VtIndexedToLegacy[Fg];
    }
    if (Bg != ((Default >> 4) & 0x0F))
    {
        Rendition->BgKind = VT_COLOR_INDEX16;
        Rendition->BgIndex = VtIndexedToLegacy[Bg];
    }
}

static
VOID
VtCommitRendition(
    _Inout_ PVT_CONTEXT Ctx)
{
    USHORT Attr = VtRenditionToLegacy(Ctx->Buff, &Ctx->Vt->Rendition);

    Ctx->Buff->ScreenDefaultAttrib = Attr;
    Ctx->Vt->LastLegacy = Attr;
}

/* Attributes used to blank cells: current colors, no rendition flags */
static
USHORT
VtEraseAttrib(
    _In_ PVT_CONTEXT Ctx)
{
    VT_RENDITION Erase = Ctx->Vt->Rendition;

    Erase.Flags = 0;
    return VtRenditionToLegacy(Ctx->Buff, &Erase);
}

/* STATE **********************************************************************/

static
VOID
VtResetCharsets(
    _Out_ PVT_CHARSETS Charsets)
{
    RtlZeroMemory(Charsets, sizeof(*Charsets));
}

static
VOID
VtResetTabStops(
    _Inout_ PCONIO_VT_STATE Vt)
{
    ULONG Column;

    RtlZeroMemory(Vt->TabStops, sizeof(Vt->TabStops));
    for (Column = 8; Column < VT_TAB_BYTES * 8; Column += 8)
        Vt->TabStops[Column / 8] |= 1;
}

static
BOOLEAN
VtIsTabStop(
    _In_ PCONIO_VT_STATE Vt,
    _In_ LONG Column)
{
    return (Vt->TabStops[Column / 8] & (1 << (Column % 8))) != 0;
}

static
VOID
VtResetSavedCursor(
    _Out_ PVT_SAVED_CURSOR Saved)
{
    RtlZeroMemory(Saved, sizeof(*Saved));
    Saved->Column = 1;
    Saved->Row = 1;
}

static
PCONIO_VT_STATE
VtGetState(
    _Inout_ PTEXTMODE_SCREEN_BUFFER Buff)
{
    PCONIO_VT_STATE Vt = Buff->VtState;

    if (Vt)
        return Vt;

    Vt = ConsoleAllocHeap(HEAP_ZERO_MEMORY, sizeof(*Vt));
    if (!Vt)
        return NULL;

    VtResetTabStops(Vt);
    VtResetSavedCursor(&Vt->Saved[0]);
    VtResetSavedCursor(&Vt->Saved[1]);
    VtRenditionFromLegacy(Buff, Buff->ScreenDefaultAttrib, &Vt->Rendition);
    Vt->LastLegacy = Buff->ScreenDefaultAttrib;
    Vt->Modes = VT_MODE_CURSOR_BLINK;

    Buff->VtState = Vt;
    return Vt;
}

/**
 * @brief Drops any partially parsed sequence.
 */
VOID
NTAPI
ConioVtResetParser(
    _Inout_ PTEXTMODE_SCREEN_BUFFER Buff)
{
    if (Buff->VtState)
        Buff->VtState->State = VtGround;
}

/**
 * @brief Forgets the VT viewport so the next write starts from the visible one.
 */
VOID
NTAPI
ConioVtResetView(
    _Inout_ PTEXTMODE_SCREEN_BUFFER Buff)
{
    if (Buff->VtState)
        Buff->VtState->ViewTopValid = FALSE;
}

VOID
NTAPI
ConioVtFreeState(
    _Inout_ PTEXTMODE_SCREEN_BUFFER Buff)
{
    PCONIO_VT_STATE Vt = Buff->VtState;

    if (!Vt)
        return;

    if (Vt->AltSave)
        ConsoleFreeHeap(Vt->AltSave);

    ConsoleFreeHeap(Vt);
    Buff->VtState = NULL;
}

/* REPLIES ********************************************************************/

static
VOID
VtReply(
    _Inout_ PVT_CONTEXT Ctx,
    _In_z_ PCWSTR Text)
{
    PCONIO_VT_STATE Vt = Ctx->Vt;
    SIZE_T Length = wcslen(Text);

    if (Length > (SIZE_T)(VT_REPLY_LIMIT - Vt->ReplyLength))
        return;

    RtlCopyMemory(&Vt->Reply[Vt->ReplyLength], Text, Length * sizeof(WCHAR));
    Vt->ReplyLength += (USHORT)Length;
}

static
VOID
VtReplyFormat(
    _Inout_ PVT_CONTEXT Ctx,
    _In_z_ _Printf_format_string_ PCWSTR Format,
    ...)
{
    WCHAR Text[64];
    va_list Args;

    va_start(Args, Format);
    if (SUCCEEDED(StringCchVPrintfW(Text, ARRAYSIZE(Text), Format, Args)))
        VtReply(Ctx, Text);
    va_end(Args);
}

/* BUFFER HELPERS *************************************************************/

static
VOID
VtMarkDirty(
    _Inout_ PVT_CONTEXT Ctx,
    _In_ LONG Top,
    _In_ LONG Bottom)
{
    if (Top < Ctx->DirtyTop)
        Ctx->DirtyTop = (SHORT)Top;
    if (Bottom > Ctx->DirtyBottom)
        Ctx->DirtyBottom = (SHORT)Bottom;
}

static
LONG
VtViewBottom(
    _In_ PVT_CONTEXT Ctx)
{
    return Ctx->ViewTop + Ctx->ViewHeight - 1;
}

static
VOID
VtFillRow(
    _Inout_ PVT_CONTEXT Ctx,
    _In_ LONG Row,
    _In_ LONG Left,
    _In_ LONG Right,
    _In_ WCHAR Char,
    _In_ USHORT Attr)
{
    PCHAR_INFO Cell;

    if (Left < 0)
        Left = 0;
    if (Right >= Ctx->Width)
        Right = Ctx->Width - 1;
    if (Left > Right)
        return;

    Cell = ConioCoordToPointer(Ctx->Buff, Left, Row);
    for (; Left <= Right; Left++, Cell++)
    {
        Cell->Char.UnicodeChar = Char;
        Cell->Attributes = Attr;
    }

    VtMarkDirty(Ctx, Row, Row);
}

static
VOID
VtFillRows(
    _Inout_ PVT_CONTEXT Ctx,
    _In_ LONG Top,
    _In_ LONG Bottom,
    _In_ WCHAR Char,
    _In_ USHORT Attr)
{
    for (; Top <= Bottom; Top++)
        VtFillRow(Ctx, Top, 0, Ctx->Width - 1, Char, Attr);
}

/**
 * @brief Moves rows Top..Bottom by Delta (negative is up) and blanks the gap.
 */
static
VOID
VtScrollRows(
    _Inout_ PVT_CONTEXT Ctx,
    _In_ LONG Top,
    _In_ LONG Bottom,
    _In_ LONG Delta,
    _In_ USHORT Attr)
{
    LONG Count = Bottom - Top + 1;
    LONG Shift = (Delta < 0) ? -Delta : Delta;
    LONG Row;
    SIZE_T RowBytes = Ctx->Width * sizeof(CHAR_INFO);

    if (Count <= 0 || Delta == 0)
        return;
    if (Shift > Count)
        Shift = Count;

    if (Delta < 0)
    {
        for (Row = Top; Row + Shift <= Bottom; Row++)
        {
            RtlCopyMemory(ConioCoordToPointer(Ctx->Buff, 0, Row),
                          ConioCoordToPointer(Ctx->Buff, 0, Row + Shift),
                          RowBytes);
        }
        VtFillRows(Ctx, Bottom - Shift + 1, Bottom, L' ', Attr);
    }
    else
    {
        for (Row = Bottom; Row - Shift >= Top; Row--)
        {
            RtlCopyMemory(ConioCoordToPointer(Ctx->Buff, 0, Row),
                          ConioCoordToPointer(Ctx->Buff, 0, Row - Shift),
                          RowBytes);
        }
        VtFillRows(Ctx, Top, Top + Shift - 1, L' ', Attr);
    }

    VtMarkDirty(Ctx, Top, Bottom);
}

/**
 * @brief Moves cells Left..Right of a row by Delta (negative is left) and blanks the gap.
 */
static
VOID
VtScrollColumns(
    _Inout_ PVT_CONTEXT Ctx,
    _In_ LONG Row,
    _In_ LONG Left,
    _In_ LONG Right,
    _In_ LONG Delta,
    _In_ USHORT Attr)
{
    PCHAR_INFO Line = ConioCoordToPointer(Ctx->Buff, 0, Row);
    LONG Count = Right - Left + 1;
    LONG Shift = (Delta < 0) ? -Delta : Delta;

    if (Count <= 0 || Delta == 0)
        return;
    if (Shift > Count)
        Shift = Count;

    if (Delta < 0)
    {
        RtlMoveMemory(&Line[Left], &Line[Left + Shift], (Count - Shift) * sizeof(CHAR_INFO));
        VtFillRow(Ctx, Row, Right - Shift + 1, Right, L' ', Attr);
    }
    else
    {
        RtlMoveMemory(&Line[Left + Shift], &Line[Left], (Count - Shift) * sizeof(CHAR_INFO));
        VtFillRow(Ctx, Row, Left, Left + Shift - 1, L' ', Attr);
    }

    VtMarkDirty(Ctx, Row, Row);
}

/* Pushes the top buffer row into history and blanks the new bottom row */
static
VOID
VtIncrementCircular(
    _Inout_ PVT_CONTEXT Ctx,
    _In_ USHORT Attr)
{
    PTEXTMODE_SCREEN_BUFFER Buff = Ctx->Buff;

    Buff->VirtualY = (USHORT)((Buff->VirtualY + 1) % Ctx->Height);
    VtFillRow(Ctx, Ctx->Height - 1, 0, Ctx->Width - 1, L' ', Attr);
    Ctx->RedrawAll = TRUE;
}

/* CURSOR *********************************************************************/

/**
 * @brief Returns the effective vertical margins as absolute buffer rows.
 */
static
VOID
VtGetMargins(
    _Inout_ PVT_CONTEXT Ctx,
    _Out_ PLONG Top,
    _Out_ PLONG Bottom)
{
    PCONIO_VT_STATE Vt = Ctx->Vt;
    LONG Last = Ctx->ViewHeight - 1;
    LONG MarginTop = Vt->MarginTop;
    LONG MarginBottom = Vt->MarginBottom;

    if (MarginTop >= Last)
    {
        Vt->MarginTop = Vt->MarginBottom = 0;
        MarginTop = MarginBottom = 0;
    }

    if (MarginTop >= MarginBottom)
    {
        MarginTop = 0;
        MarginBottom = Last;
    }
    else if (MarginBottom > Last)
    {
        MarginBottom = Last;
    }

    *Top = Ctx->ViewTop + MarginTop;
    *Bottom = Ctx->ViewTop + MarginBottom;
}

static
VOID
VtClearDelayedWrap(
    _Inout_ PVT_CONTEXT Ctx)
{
    Ctx->Vt->DelayedWrap = FALSE;
}

static
BOOLEAN
VtIsWrapPending(
    _In_ PVT_CONTEXT Ctx)
{
    PCONIO_VT_STATE Vt = Ctx->Vt;
    PTEXTMODE_SCREEN_BUFFER Buff = Ctx->Buff;

    return Vt->DelayedWrap &&
           Vt->WrapPosition.X == Buff->CursorPosition.X &&
           Vt->WrapPosition.Y == Buff->CursorPosition.Y;
}

static
VOID
VtSetCursor(
    _Inout_ PVT_CONTEXT Ctx,
    _In_ LONG Column,
    _In_ LONG Row)
{
    Ctx->Buff->CursorPosition.X = (SHORT)Column;
    Ctx->Buff->CursorPosition.Y = (SHORT)Row;
    VtClearDelayedWrap(Ctx);
}

/**
 * @brief Cursor movement shared by the CUx, CHA, VPA and CUP families.
 *
 * An absolute coordinate is zero based and relative to the viewport or the
 * margins in origin mode; a relative one is added to the current position.
 */
static
VOID
VtMoveCursor(
    _Inout_ PVT_CONTEXT Ctx,
    _In_ BOOLEAN RowAbsolute,
    _In_ LONG RowValue,
    _In_ BOOLEAN ColumnAbsolute,
    _In_ LONG ColumnValue,
    _In_ BOOLEAN ClampToMargins)
{
    PTEXTMODE_SCREEN_BUFFER Buff = Ctx->Buff;
    BOOLEAN Origin = (Ctx->Vt->Modes & VT_MODE_ORIGIN) != 0;
    LONG MarginTop, MarginBottom;
    LONG CurrentRow = Buff->CursorPosition.Y;
    LONG Row, Column;

    VtGetMargins(Ctx, &MarginTop, &MarginBottom);

    Row = RowAbsolute ? (Origin ? MarginTop : Ctx->ViewTop) : CurrentRow;
    Column = ColumnAbsolute ? 0 : Buff->CursorPosition.X;

    Row += RowValue;
    Column += ColumnValue;

    Row = max(Ctx->ViewTop, min(Row, VtViewBottom(Ctx)));
    Column = max(0, min(Column, Ctx->Width - 1));

    if (ClampToMargins || Origin)
    {
        if (CurrentRow >= MarginTop)
            Row = max(Row, MarginTop);
        if (CurrentRow <= MarginBottom)
            Row = min(Row, MarginBottom);
    }

    VtSetCursor(Ctx, Column, Row);
}

static
VOID
VtLineFeed(
    _Inout_ PVT_CONTEXT Ctx,
    _In_ BOOLEAN WithReturn)
{
    PTEXTMODE_SCREEN_BUFFER Buff = Ctx->Buff;
    LONG MarginTop, MarginBottom;
    LONG ViewBottom = VtViewBottom(Ctx);
    LONG Column = WithReturn ? 0 : Buff->CursorPosition.X;
    LONG Row = Buff->CursorPosition.Y;
    USHORT Erase = VtEraseAttrib(Ctx);

    VtGetMargins(Ctx, &MarginTop, &MarginBottom);

    if (Row != MarginBottom)
    {
        VtSetCursor(Ctx, Column, min(Row + 1, ViewBottom));
        return;
    }

    if (MarginTop > Ctx->ViewTop || Ctx->Vt->AltActive)
    {
        /* Partial margins, or the alternate screen which has no history */
        VtScrollRows(Ctx, MarginTop, MarginBottom, -1, Erase);
    }
    else if (ViewBottom + 1 >= Ctx->Height)
    {
        /* The view sits on the last buffer row: recycle the oldest row */
        VtIncrementCircular(Ctx, Erase);
        if (MarginBottom < ViewBottom)
            VtScrollRows(Ctx, MarginBottom, ViewBottom, 1, Erase);
    }
    else
    {
        /* Slide the view down into unused buffer space */
        Ctx->ViewTop++;
        Buff->ViewOrigin.Y = Ctx->ViewTop;
        Ctx->ViewMoved = TRUE;
        Row++;

        if (MarginBottom < ViewBottom)
            VtScrollRows(Ctx, Row, ViewBottom + 1, 1, Erase);
        else
            VtFillRow(Ctx, Row, 0, Ctx->Width - 1, L' ', Erase);
    }

    VtSetCursor(Ctx, Column, Row);
}

static
VOID
VtReverseLineFeed(
    _Inout_ PVT_CONTEXT Ctx)
{
    PTEXTMODE_SCREEN_BUFFER Buff = Ctx->Buff;
    LONG MarginTop, MarginBottom;

    VtGetMargins(Ctx, &MarginTop, &MarginBottom);

    if (Buff->CursorPosition.Y == MarginTop)
    {
        VtScrollRows(Ctx, MarginTop, MarginBottom, 1, VtEraseAttrib(Ctx));
        VtClearDelayedWrap(Ctx);
    }
    else if (Buff->CursorPosition.Y > Ctx->ViewTop)
    {
        VtSetCursor(Ctx, Buff->CursorPosition.X, Buff->CursorPosition.Y - 1);
    }
}

static
VOID
VtForwardTab(
    _Inout_ PVT_CONTEXT Ctx,
    _In_ LONG Count)
{
    PCONIO_VT_STATE Vt = Ctx->Vt;
    LONG Column = Ctx->Buff->CursorPosition.X;
    LONG Last = Ctx->Width - 1;
    BOOLEAN WasPending = VtIsWrapPending(Ctx);

    while (Column < Last && Count > 0)
    {
        Column++;
        if (VtIsTabStop(Vt, Column))
            Count--;
    }

    VtSetCursor(Ctx, Column, Ctx->Buff->CursorPosition.Y);

    /* Tabbing does not cancel a pending wrap */
    if (WasPending)
    {
        Vt->DelayedWrap = TRUE;
        Vt->WrapPosition = Ctx->Buff->CursorPosition;
    }
}

static
VOID
VtBackwardTab(
    _Inout_ PVT_CONTEXT Ctx,
    _In_ LONG Count)
{
    LONG Column = Ctx->Buff->CursorPosition.X;

    while (Column > 0 && Count > 0)
    {
        Column--;
        if (VtIsTabStop(Ctx->Vt, Column))
            Count--;
    }

    VtSetCursor(Ctx, Column, Ctx->Buff->CursorPosition.Y);
}

/* PRINTING *******************************************************************/

static
VOID
VtPutCell(
    _Inout_ PVT_CONTEXT Ctx,
    _In_ LONG Column,
    _In_ LONG Row,
    _In_ WCHAR Char,
    _In_ USHORT Flags)
{
    PCHAR_INFO Cell = ConioCoordToPointer(Ctx->Buff, Column, Row);

    Cell->Char.UnicodeChar = Char;
    if (Ctx->Attrib)
        Cell->Attributes = Ctx->Buff->ScreenDefaultAttrib;
    Cell->Attributes = (Cell->Attributes & ~COMMON_LVB_SBCSDBCS) | Flags;
}

/* Blanks the other half of any double-width glyph that overlaps the given cells */
static
VOID
VtBreakWideGlyphs(
    _Inout_ PVT_CONTEXT Ctx,
    _In_ LONG Column,
    _In_ LONG Row,
    _In_ LONG Cells)
{
    PCHAR_INFO Cell;

    Cell = ConioCoordToPointer(Ctx->Buff, Column, Row);
    if ((Cell->Attributes & COMMON_LVB_TRAILING_BYTE) && Column > 0)
        VtPutCell(Ctx, Column - 1, Row, L' ', 0);

    if (Column + Cells < Ctx->Width)
    {
        Cell = ConioCoordToPointer(Ctx->Buff, Column + Cells, Row);
        if (Cell->Attributes & COMMON_LVB_TRAILING_BYTE)
            VtPutCell(Ctx, Column + Cells, Row, L' ', 0);
    }
}

static
WCHAR
VtTranslateChar(
    _Inout_ PCONIO_VT_STATE Vt,
    _In_ WCHAR Char)
{
    UCHAR Set;

    if (Vt->Charsets.SingleShift)
    {
        Set = Vt->Charsets.Designation[Vt->Charsets.SingleShift];
        Vt->Charsets.SingleShift = 0;
    }
    else
    {
        Set = Vt->Charsets.Designation[Vt->Charsets.Invoked];
    }

    if (Set == VT_CHARSET_DEC_GRAPHICS && Char >= 0x5F && Char <= 0x7E)
        return VtDecGraphics[Char - 0x5F];
    if (Set == VT_CHARSET_UK && Char == L'#')
        return 0x00A3;

    return Char;
}

static
VOID
VtPrintChar(
    _Inout_ PVT_CONTEXT Ctx,
    _In_ WCHAR Char)
{
    PTEXTMODE_SCREEN_BUFFER Buff = Ctx->Buff;
    PCONIO_VT_STATE Vt = Ctx->Vt;
    BOOLEAN AutoWrap = (Buff->Mode & ENABLE_WRAP_AT_EOL_OUTPUT) != 0;
    LONG Cells = (Ctx->Console->IsCJK && IS_FULL_WIDTH(Char)) ? 2 : 1;
    LONG Column, Row;

    if (AutoWrap && VtIsWrapPending(Ctx))
        VtLineFeed(Ctx, TRUE);

    if (Cells > Ctx->Width)
        return;

    /* A wide glyph that does not fit goes to the next line */
    if (Buff->CursorPosition.X + Cells > Ctx->Width)
    {
        if (AutoWrap)
        {
            VtBreakWideGlyphs(Ctx, Buff->CursorPosition.X, Buff->CursorPosition.Y, 1);
            VtPutCell(Ctx, Buff->CursorPosition.X, Buff->CursorPosition.Y, L' ', 0);
            VtMarkDirty(Ctx, Buff->CursorPosition.Y, Buff->CursorPosition.Y);
            VtLineFeed(Ctx, TRUE);
        }
        else
        {
            Buff->CursorPosition.X = (SHORT)(Ctx->Width - Cells);
        }
    }

    Column = Buff->CursorPosition.X;
    Row = Buff->CursorPosition.Y;

    if (Vt->Modes & VT_MODE_INSERT)
        VtScrollColumns(Ctx, Row, Column, Ctx->Width - 1, Cells, VtEraseAttrib(Ctx));

    VtBreakWideGlyphs(Ctx, Column, Row, Cells);

    if (Cells == 2)
    {
        VtPutCell(Ctx, Column, Row, Char, COMMON_LVB_LEADING_BYTE);
        VtPutCell(Ctx, Column + 1, Row, Char, COMMON_LVB_TRAILING_BYTE);
    }
    else
    {
        VtPutCell(Ctx, Column, Row, Char, 0);
    }
    VtMarkDirty(Ctx, Row, Row);

    if (Column + Cells < Ctx->Width)
    {
        VtSetCursor(Ctx, Column + Cells, Row);
    }
    else
    {
        VtSetCursor(Ctx, Ctx->Width - 1, Row);
        if (AutoWrap)
        {
            Vt->DelayedWrap = TRUE;
            Vt->WrapPosition = Buff->CursorPosition;
        }
    }

    Vt->LastPrinted = Char;
}

/* C0 controls */
static
VOID
VtExecute(
    _Inout_ PVT_CONTEXT Ctx,
    _In_ WCHAR Char)
{
    PTEXTMODE_SCREEN_BUFFER Buff = Ctx->Buff;

    switch (Char)
    {
        case 0x07:
            Ctx->FrontEnd->Vtbl->RingBell(Ctx->FrontEnd);
            break;

        case 0x08:
            VtMoveCursor(Ctx, FALSE, 0, FALSE, -1, TRUE);
            break;

        case 0x09:
            VtForwardTab(Ctx, 1);
            break;

        case 0x0A:
        case 0x0B:
        case 0x0C:
            VtLineFeed(Ctx, !(Buff->Mode & DISABLE_NEWLINE_AUTO_RETURN));
            break;

        case 0x0D:
            VtSetCursor(Ctx, 0, Buff->CursorPosition.Y);
            break;

        case 0x0E:
            Ctx->Vt->Charsets.Invoked = 1;
            break;

        case 0x0F:
            Ctx->Vt->Charsets.Invoked = 0;
            break;

        case 0x1A:
            VtPrintChar(Ctx, 0x2426);
            break;

        default:
            break;
    }

    Ctx->Vt->LastPrinted = 0;
}

/* ERASING ********************************************************************/

static
BOOLEAN
VtRowIsBlank(
    _In_ PVT_CONTEXT Ctx,
    _In_ LONG Row,
    _Out_ PLONG LastColumn)
{
    PCHAR_INFO Line = ConioCoordToPointer(Ctx->Buff, 0, Row);
    LONG Column;

    for (Column = Ctx->Width - 1; Column >= 0; Column--)
    {
        WCHAR Char = Line[Column].Char.UnicodeChar;

        if (Char != L' ' && Char != UNICODE_NULL)
        {
            *LastColumn = Column;
            return FALSE;
        }
    }

    *LastColumn = 0;
    return TRUE;
}

/* ED 2: scroll the used part of the buffer above a fresh, empty view */
static
VOID
VtEraseAll(
    _Inout_ PVT_CONTEXT Ctx)
{
    PTEXTMODE_SCREEN_BUFFER Buff = Ctx->Buff;
    LONG CursorOffset = Buff->CursorPosition.Y - Ctx->ViewTop;
    LONG NewTop = 0;
    LONG Overflow, Row, LastColumn = 0;

    if (Ctx->Vt->AltActive)
    {
        VtFillRows(Ctx, Ctx->ViewTop, VtViewBottom(Ctx), L' ', VtEraseAttrib(Ctx));
        return;
    }

    for (Row = Ctx->Height - 1; Row >= 0; Row--)
    {
        if (!VtRowIsBlank(Ctx, Row, &LastColumn))
            break;
    }
    if (Row > 0 || (Row == 0 && LastColumn > 0))
        NewTop = Row + 1;

    Overflow = NewTop + Ctx->ViewHeight - Ctx->Height;
    if (Overflow > 0)
    {
        for (Row = 0; Row < Overflow; Row++)
            VtIncrementCircular(Ctx, Buff->VtDefaultAttrib);
        NewTop -= Overflow;
    }

    if (NewTop != Ctx->ViewTop)
    {
        Ctx->ViewTop = (SHORT)NewTop;
        Buff->ViewOrigin.Y = (SHORT)NewTop;
        Ctx->ViewMoved = TRUE;
    }

    Buff->CursorPosition.Y = (SHORT)(NewTop + CursorOffset);
    VtFillRows(Ctx, NewTop, VtViewBottom(Ctx), L' ', VtEraseAttrib(Ctx));
}

/* ED 3: keep only the view, moved to the top of the buffer */
static
VOID
VtEraseScrollback(
    _Inout_ PVT_CONTEXT Ctx)
{
    PTEXTMODE_SCREEN_BUFFER Buff = Ctx->Buff;
    LONG Top = Ctx->ViewTop;
    LONG Row;

    if (Ctx->Vt->AltActive)
        return;

    if (Top > 0)
    {
        for (Row = 0; Row < Ctx->ViewHeight; Row++)
        {
            RtlCopyMemory(ConioCoordToPointer(Buff, 0, Row),
                          ConioCoordToPointer(Buff, 0, Row + Top),
                          Ctx->Width * sizeof(CHAR_INFO));
        }
    }

    VtFillRows(Ctx, Ctx->ViewHeight, Ctx->Height - 1, L' ', Buff->VtDefaultAttrib);

    Ctx->ViewTop = 0;
    Buff->ViewOrigin.Y = 0;
    Buff->CursorPosition.Y = (SHORT)(Buff->CursorPosition.Y - Top);
    Ctx->ViewMoved = TRUE;
    Ctx->RedrawAll = TRUE;
}

static
VOID
VtEraseInDisplay(
    _Inout_ PVT_CONTEXT Ctx,
    _In_ LONG Type)
{
    PTEXTMODE_SCREEN_BUFFER Buff = Ctx->Buff;
    LONG Row = Buff->CursorPosition.Y;
    LONG Column = Buff->CursorPosition.X;
    USHORT Erase;

    VtClearDelayedWrap(Ctx);

    switch (Type)
    {
        case 0:
            Erase = VtEraseAttrib(Ctx);
            VtFillRow(Ctx, Row, Column, Ctx->Width - 1, L' ', Erase);
            VtFillRows(Ctx, Row + 1, VtViewBottom(Ctx), L' ', Erase);
            break;

        case 1:
            Erase = VtEraseAttrib(Ctx);
            VtFillRows(Ctx, Ctx->ViewTop, Row - 1, L' ', Erase);
            VtFillRow(Ctx, Row, 0, Column, L' ', Erase);
            break;

        case 2:
            VtEraseAll(Ctx);
            break;

        case 3:
            VtEraseScrollback(Ctx);
            break;

        default:
            break;
    }
}

static
VOID
VtEraseInLine(
    _Inout_ PVT_CONTEXT Ctx,
    _In_ LONG Type)
{
    PTEXTMODE_SCREEN_BUFFER Buff = Ctx->Buff;
    LONG Row = Buff->CursorPosition.Y;
    LONG Column = Buff->CursorPosition.X;
    USHORT Erase = VtEraseAttrib(Ctx);

    VtClearDelayedWrap(Ctx);

    switch (Type)
    {
        case 0:
            VtFillRow(Ctx, Row, Column, Ctx->Width - 1, L' ', Erase);
            break;
        case 1:
            VtFillRow(Ctx, Row, 0, Column, L' ', Erase);
            break;
        case 2:
            VtFillRow(Ctx, Row, 0, Ctx->Width - 1, L' ', Erase);
            break;
        default:
            break;
    }
}

static
VOID
VtInsertDeleteLines(
    _Inout_ PVT_CONTEXT Ctx,
    _In_ LONG Delta)
{
    PTEXTMODE_SCREEN_BUFFER Buff = Ctx->Buff;
    LONG MarginTop, MarginBottom;
    LONG Row = Buff->CursorPosition.Y;

    VtGetMargins(Ctx, &MarginTop, &MarginBottom);
    if (Row < MarginTop || Row > MarginBottom)
        return;

    VtScrollRows(Ctx, Row, MarginBottom, Delta, VtEraseAttrib(Ctx));
    VtSetCursor(Ctx, 0, Row);
}

static
VOID
VtInsertDeleteChars(
    _Inout_ PVT_CONTEXT Ctx,
    _In_ LONG Delta)
{
    PTEXTMODE_SCREEN_BUFFER Buff = Ctx->Buff;

    VtScrollColumns(Ctx,
                    Buff->CursorPosition.Y,
                    Buff->CursorPosition.X,
                    Ctx->Width - 1,
                    Delta,
                    VtEraseAttrib(Ctx));
    VtClearDelayedWrap(Ctx);
}

static
VOID
VtScrollMargins(
    _Inout_ PVT_CONTEXT Ctx,
    _In_ LONG Delta)
{
    LONG MarginTop, MarginBottom;

    VtGetMargins(Ctx, &MarginTop, &MarginBottom);
    VtScrollRows(Ctx, MarginTop, MarginBottom, Delta, VtEraseAttrib(Ctx));
}

/* MODES **********************************************************************/

static
VOID
VtSaveCursor(
    _Inout_ PVT_CONTEXT Ctx)
{
    PCONIO_VT_STATE Vt = Ctx->Vt;
    PVT_SAVED_CURSOR Saved = &Vt->Saved[Vt->AltActive ? 1 : 0];
    LONG MarginTop, MarginBottom;

    Saved->Column = Ctx->Buff->CursorPosition.X + 1;
    Saved->Row = Ctx->Buff->CursorPosition.Y - Ctx->ViewTop + 1;
    Saved->OriginMode = (Vt->Modes & VT_MODE_ORIGIN) != 0;
    if (Saved->OriginMode)
    {
        VtGetMargins(Ctx, &MarginTop, &MarginBottom);
        Saved->Row -= (SHORT)(MarginTop - Ctx->ViewTop);
    }
    Saved->DelayedWrap = VtIsWrapPending(Ctx);
    Saved->Rendition = Vt->Rendition;
    Saved->Charsets = Vt->Charsets;
}

static
VOID
VtRestoreCursor(
    _Inout_ PVT_CONTEXT Ctx)
{
    PCONIO_VT_STATE Vt = Ctx->Vt;
    PVT_SAVED_CURSOR Saved = &Vt->Saved[Vt->AltActive ? 1 : 0];

    if (Saved->OriginMode)
        Vt->Modes |= VT_MODE_ORIGIN;
    else
        Vt->Modes &= ~VT_MODE_ORIGIN;

    VtMoveCursor(Ctx, TRUE, Saved->Row - 1, TRUE, Saved->Column - 1, FALSE);

    if (Saved->DelayedWrap)
    {
        Vt->DelayedWrap = TRUE;
        Vt->WrapPosition = Ctx->Buff->CursorPosition;
    }

    Vt->Rendition = Saved->Rendition;
    Vt->Charsets = Saved->Charsets;
    VtCommitRendition(Ctx);
}

static
VOID
VtSetMargins(
    _Inout_ PVT_CONTEXT Ctx,
    _In_ LONG Top,
    _In_ LONG Bottom,
    _In_ BOOLEAN HomeCursor)
{
    PCONIO_VT_STATE Vt = Ctx->Vt;
    LONG Height = Ctx->ViewHeight;

    if (Top == 0)
        Top = 1;
    if (Bottom == 0)
        Bottom = Height;

    if (Top >= Bottom || Bottom > Height)
        return;

    if (Top == 1 && Bottom == Height)
    {
        Vt->MarginTop = Vt->MarginBottom = 0;
    }
    else
    {
        Vt->MarginTop = (SHORT)(Top - 1);
        Vt->MarginBottom = (SHORT)(Bottom - 1);
    }

    if (HomeCursor)
        VtMoveCursor(Ctx, TRUE, 0, TRUE, 0, FALSE);
}

static
VOID
VtEnterAltScreen(
    _Inout_ PVT_CONTEXT Ctx)
{
    PCONIO_VT_STATE Vt = Ctx->Vt;
    PTEXTMODE_SCREEN_BUFFER Buff = Ctx->Buff;
    LONG Row;

    if (Vt->AltActive)
        return;

    VtSaveCursor(Ctx);

    Vt->AltSave = ConsoleAllocHeap(0, (SIZE_T)Ctx->Width * Ctx->ViewHeight * sizeof(CHAR_INFO));
    if (!Vt->AltSave)
        return;

    for (Row = 0; Row < Ctx->ViewHeight; Row++)
    {
        RtlCopyMemory(&Vt->AltSave[Row * Ctx->Width],
                      ConioCoordToPointer(Buff, 0, Ctx->ViewTop + Row),
                      Ctx->Width * sizeof(CHAR_INFO));
    }
    Vt->AltSaveSize.X = Ctx->Width;
    Vt->AltSaveSize.Y = Ctx->ViewHeight;
    Vt->AltSaveCursor.X = Buff->CursorPosition.X;
    Vt->AltSaveCursor.Y = Buff->CursorPosition.Y - Ctx->ViewTop;

    Vt->AltActive = TRUE;
    VtResetSavedCursor(&Vt->Saved[1]);
    VtFillRows(Ctx, Ctx->ViewTop, VtViewBottom(Ctx), L' ', VtEraseAttrib(Ctx));
}

static
VOID
VtLeaveAltScreen(
    _Inout_ PVT_CONTEXT Ctx)
{
    PCONIO_VT_STATE Vt = Ctx->Vt;
    PTEXTMODE_SCREEN_BUFFER Buff = Ctx->Buff;
    LONG Rows, Columns, Row;

    if (!Vt->AltActive)
        return;

    Vt->AltActive = FALSE;

    Rows = min(Vt->AltSaveSize.Y, Ctx->ViewHeight);
    Columns = min(Vt->AltSaveSize.X, Ctx->Width);
    for (Row = 0; Row < Rows; Row++)
    {
        RtlCopyMemory(ConioCoordToPointer(Buff, 0, Ctx->ViewTop + Row),
                      &Vt->AltSave[Row * Vt->AltSaveSize.X],
                      Columns * sizeof(CHAR_INFO));
    }
    VtMarkDirty(Ctx, Ctx->ViewTop, VtViewBottom(Ctx));

    VtSetCursor(Ctx,
                min(Vt->AltSaveCursor.X, Ctx->Width - 1),
                Ctx->ViewTop + min(Vt->AltSaveCursor.Y, Ctx->ViewHeight - 1));

    ConsoleFreeHeap(Vt->AltSave);
    Vt->AltSave = NULL;

    VtRestoreCursor(Ctx);
}

static
VOID
VtSetCursorVisible(
    _Inout_ PVT_CONTEXT Ctx,
    _In_ BOOLEAN Visible)
{
    Ctx->Buff->CursorInfo.bVisible = Visible;
    if ((PCONSOLE_SCREEN_BUFFER)Ctx->Buff == Ctx->Console->ActiveBuffer)
        Ctx->FrontEnd->Vtbl->SetCursorInfo(Ctx->FrontEnd, (PCONSOLE_SCREEN_BUFFER)Ctx->Buff);
}

static
VOID
VtSetModeBit(
    _Inout_ PCONIO_VT_STATE Vt,
    _In_ ULONG Bit,
    _In_ BOOLEAN Enable)
{
    if (Enable)
        Vt->Modes |= Bit;
    else
        Vt->Modes &= ~Bit;
}

/* Private modes that belong to the console input side */
static
ULONG
VtInputModeFromPrivate(
    _In_ LONG Mode)
{
    switch (Mode)
    {
        case 1:
            return VT_INPUT_CURSOR_KEYS;
        case 8:
            return VT_INPUT_AUTO_REPEAT;
        case 66:
            return VT_INPUT_KEYPAD;
        case 67:
            return VT_INPUT_BACKARROW;
        case 1000:
            return VT_INPUT_MOUSE_DEFAULT;
        case 1002:
            return VT_INPUT_MOUSE_BUTTONS;
        case 1003:
            return VT_INPUT_MOUSE_ANY;
        case 1004:
            return VT_INPUT_FOCUS;
        case 1005:
            return VT_INPUT_MOUSE_UTF8;
        case 1006:
            return VT_INPUT_MOUSE_SGR;
        case 1007:
            return VT_INPUT_ALT_SCROLL;
        case 9001:
            return VT_INPUT_WIN32;
        default:
            return 0;
    }
}

/**
 * @brief Applies an SM/RM or DECSET/DECRST mode. Returns FALSE when unknown.
 */
static
BOOLEAN
VtSetMode(
    _Inout_ PVT_CONTEXT Ctx,
    _In_ BOOLEAN Private,
    _In_ LONG Mode,
    _In_ BOOLEAN Enable)
{
    PCONIO_VT_STATE Vt = Ctx->Vt;
    PTEXTMODE_SCREEN_BUFFER Buff = Ctx->Buff;
    ULONG InputMode;

    if (!Private)
    {
        switch (Mode)
        {
            case 4:
                VtSetModeBit(Vt, VT_MODE_INSERT, Enable);
                return TRUE;
            case 20:
                /* LNM only moves while the output and input line feed modes agree */
                if (!(Buff->Mode & DISABLE_NEWLINE_AUTO_RETURN) !=
                    !!(Ctx->Console->VtInputModes & VT_INPUT_LINE_FEED))
                {
                    return TRUE;
                }
                if (Enable)
                    Buff->Mode &= ~DISABLE_NEWLINE_AUTO_RETURN;
                else
                    Buff->Mode |= DISABLE_NEWLINE_AUTO_RETURN;
                ConioVtSetInputMode(Ctx->Console, VT_INPUT_LINE_FEED, Enable);
                return TRUE;
            default:
                return FALSE;
        }
    }

    InputMode = VtInputModeFromPrivate(Mode);
    if (InputMode)
    {
        ConioVtSetInputMode(Ctx->Console, InputMode, Enable);
        return TRUE;
    }

    switch (Mode)
    {
        case 6:
            VtSetModeBit(Vt, VT_MODE_ORIGIN, Enable);
            VtMoveCursor(Ctx, TRUE, 0, TRUE, 0, FALSE);
            return TRUE;

        case 7:
            if (Enable)
                Buff->Mode |= ENABLE_WRAP_AT_EOL_OUTPUT;
            else
                Buff->Mode &= ~ENABLE_WRAP_AT_EOL_OUTPUT;
            return TRUE;

        case 12:
            VtSetModeBit(Vt, VT_MODE_CURSOR_BLINK, Enable);
            return TRUE;

        case 25:
            VtSetCursorVisible(Ctx, Enable);
            return TRUE;

        case 1049:
            if (Enable)
                VtEnterAltScreen(Ctx);
            else
                VtLeaveAltScreen(Ctx);
            return TRUE;

        case 2004:
            VtSetModeBit(Vt, VT_MODE_BRACKETED_PASTE, Enable);
            return TRUE;

        default:
            return FALSE;
    }
}

/* DECRQM state: 0 unknown, 1 set, 2 reset */
static
LONG
VtQueryMode(
    _In_ PVT_CONTEXT Ctx,
    _In_ BOOLEAN Private,
    _In_ LONG Mode)
{
    PCONIO_VT_STATE Vt = Ctx->Vt;
    PTEXTMODE_SCREEN_BUFFER Buff = Ctx->Buff;
    ULONG InputMode;
    BOOLEAN Set;

    if (!Private)
    {
        switch (Mode)
        {
            case 4:
                Set = (Vt->Modes & VT_MODE_INSERT) != 0;
                break;
            case 20:
                Set = !(Buff->Mode & DISABLE_NEWLINE_AUTO_RETURN);
                break;
            default:
                return 0;
        }
        return Set ? 1 : 2;
    }

    InputMode = VtInputModeFromPrivate(Mode);
    if (InputMode)
        return (Ctx->Console->VtInputModes & InputMode) ? 1 : 2;

    switch (Mode)
    {
        case 6:
            Set = (Vt->Modes & VT_MODE_ORIGIN) != 0;
            break;
        case 7:
            Set = (Buff->Mode & ENABLE_WRAP_AT_EOL_OUTPUT) != 0;
            break;
        case 12:
            Set = (Vt->Modes & VT_MODE_CURSOR_BLINK) != 0;
            break;
        case 25:
            Set = Buff->CursorInfo.bVisible != FALSE;
            break;
        case 1049:
            Set = Vt->AltActive;
            break;
        case 2004:
            Set = (Vt->Modes & VT_MODE_BRACKETED_PASTE) != 0;
            break;
        default:
            return 0;
    }

    return Set ? 1 : 2;
}

static
VOID
VtSoftReset(
    _Inout_ PVT_CONTEXT Ctx)
{
    PCONIO_VT_STATE Vt = Ctx->Vt;

    VtSetCursorVisible(Ctx, TRUE);
    Vt->Modes &= ~(VT_MODE_INSERT | VT_MODE_ORIGIN);
    Ctx->Buff->Mode |= ENABLE_WRAP_AT_EOL_OUTPUT;
    ConioVtSetInputMode(Ctx->Console, VT_INPUT_CURSOR_KEYS | VT_INPUT_KEYPAD, FALSE);
    Vt->MarginTop = Vt->MarginBottom = 0;
    VtResetCharsets(&Vt->Charsets);
    RtlZeroMemory(&Vt->Rendition, sizeof(Vt->Rendition));
    VtCommitRendition(Ctx);
    VtResetSavedCursor(&Vt->Saved[0]);
    VtResetSavedCursor(&Vt->Saved[1]);
}

static
VOID
VtHardReset(
    _Inout_ PVT_CONTEXT Ctx)
{
    PCONIO_VT_STATE Vt = Ctx->Vt;

    VtLeaveAltScreen(Ctx);
    VtSoftReset(Ctx);
    VtEraseInDisplay(Ctx, 2);
    VtEraseInDisplay(Ctx, 3);
    VtMoveCursor(Ctx, TRUE, 0, TRUE, 0, FALSE);
    if (Ctx->Console->VtInputModes & VT_INPUT_LINE_FEED)
        Ctx->Buff->Mode |= DISABLE_NEWLINE_AUTO_RETURN;
    Ctx->Console->VtInputModes = VT_INPUT_DEFAULT_MODES;
    Vt->Modes = VT_MODE_CURSOR_BLINK;
    VtResetTabStops(Vt);
    Vt->LastPrinted = 0;
}

static
VOID
VtAlignmentPattern(
    _Inout_ PVT_CONTEXT Ctx)
{
    PCONIO_VT_STATE Vt = Ctx->Vt;

    VtFillRows(Ctx, Ctx->ViewTop, VtViewBottom(Ctx), L'E', Ctx->Buff->VtDefaultAttrib);
    Vt->Rendition.Flags = 0;
    VtCommitRendition(Ctx);
    Vt->Modes &= ~VT_MODE_ORIGIN;
    Ctx->Buff->Mode &= ~ENABLE_WRAP_AT_EOL_OUTPUT;
    Vt->MarginTop = Vt->MarginBottom = 0;
    VtMoveCursor(Ctx, TRUE, 0, TRUE, 0, FALSE);
}

/* PARAMETERS *****************************************************************/

/* Returns the value of parameter Index, or Default when omitted */
static
LONG
VtParam(
    _In_ PCONIO_VT_STATE Vt,
    _In_ ULONG Index,
    _In_ LONG Default)
{
    if (Index >= Vt->ParamCount || Vt->Param[Index][0] < 0)
        return Default;
    return Vt->Param[Index][0];
}

/* Count parameters treat zero as one */
static
LONG
VtCount(
    _In_ PCONIO_VT_STATE Vt,
    _In_ ULONG Index)
{
    LONG Value = VtParam(Vt, Index, 1);

    return (Value > 0) ? Value : 1;
}

static
LONG
VtSubParam(
    _In_ PCONIO_VT_STATE Vt,
    _In_ ULONG Index,
    _In_ ULONG Sub)
{
    if (Sub >= Vt->SubCount[Index] || Vt->Param[Index][Sub] < 0)
        return 0;
    return Vt->Param[Index][Sub];
}

/* GRAPHICS RENDITION *********************************************************/

static
VOID
VtSetExtendedColor(
    _Inout_ PVT_RENDITION Rendition,
    _In_ BOOLEAN Foreground,
    _In_ UCHAR Kind,
    _In_ UCHAR Index)
{
    if (Foreground)
    {
        Rendition->FgKind = Kind;
        Rendition->FgIndex = Index;
    }
    else
    {
        Rendition->BgKind = Kind;
        Rendition->BgIndex = Index;
    }
}

static
UCHAR
VtRgbIndex(
    _In_ LONG Red,
    _In_ LONG Green,
    _In_ LONG Blue)
{
    return VtRgbToLegacy[(Red & 0xE0) | ((Green >> 3) & 0x1C) | (Blue >> 6)];
}

/**
 * @brief Parses an extended color starting at parameter Index.
 * @return The number of parameters consumed after Index.
 */
static
ULONG
VtParseExtendedColor(
    _In_ PCONIO_VT_STATE Vt,
    _In_ ULONG Index,
    _In_ BOOLEAN Apply,
    _In_ BOOLEAN Foreground)
{
    PVT_RENDITION Rendition = &Vt->Rendition;
    LONG Type, Red, Green, Blue, Color;

    /* Colon form keeps everything inside one parameter */
    if (Vt->SubCount[Index] > 1)
    {
        Type = VtSubParam(Vt, Index, 1);
        if (Type == 5)
        {
            Color = VtSubParam(Vt, Index, 2);
            if (Apply && Color <= 255)
                VtSetExtendedColor(Rendition, Foreground, VT_COLOR_INDEX256, (UCHAR)Color);
        }
        else if (Type == 2)
        {
            Red = VtSubParam(Vt, Index, 3);
            Green = VtSubParam(Vt, Index, 4);
            Blue = VtSubParam(Vt, Index, 5);
            if (Apply && Red <= 255 && Green <= 255 && Blue <= 255)
                VtSetExtendedColor(Rendition, Foreground, VT_COLOR_RGB, VtRgbIndex(Red, Green, Blue));
        }
        return 0;
    }

    Type = VtParam(Vt, Index + 1, 0);
    if (Type == 5)
    {
        Color = VtParam(Vt, Index + 2, 0);
        if (Apply && Color <= 255)
            VtSetExtendedColor(Rendition, Foreground, VT_COLOR_INDEX256, (UCHAR)Color);
        return 2;
    }
    if (Type == 2)
    {
        Red = VtParam(Vt, Index + 2, 0);
        Green = VtParam(Vt, Index + 3, 0);
        Blue = VtParam(Vt, Index + 4, 0);
        if (Apply && Red <= 255 && Green <= 255 && Blue <= 255)
            VtSetExtendedColor(Rendition, Foreground, VT_COLOR_RGB, VtRgbIndex(Red, Green, Blue));
        return 4;
    }
    return 1;
}

static
VOID
VtSelectGraphicRendition(
    _Inout_ PVT_CONTEXT Ctx)
{
    PCONIO_VT_STATE Vt = Ctx->Vt;
    PVT_RENDITION Rendition = &Vt->Rendition;
    ULONG Count = max(Vt->ParamCount, 1);
    ULONG Index;
    LONG Option;

    for (Index = 0; Index < Count; Index++)
    {
        Option = VtParam(Vt, Index, 0);

        if (Option >= 30 && Option <= 37)
        {
            VtSetExtendedColor(Rendition, TRUE, VT_COLOR_INDEX16, (UCHAR)(Option - 30));
            continue;
        }
        if (Option >= 40 && Option <= 47)
        {
            VtSetExtendedColor(Rendition, FALSE, VT_COLOR_INDEX16, (UCHAR)(Option - 40));
            continue;
        }
        if (Option >= 90 && Option <= 97)
        {
            VtSetExtendedColor(Rendition, TRUE, VT_COLOR_INDEX16, (UCHAR)(Option - 90 + 8));
            continue;
        }
        if (Option >= 100 && Option <= 107)
        {
            VtSetExtendedColor(Rendition, FALSE, VT_COLOR_INDEX16, (UCHAR)(Option - 100 + 8));
            continue;
        }

        switch (Option)
        {
            case 0:
                RtlZeroMemory(Rendition, sizeof(*Rendition));
                break;
            case 1:
                Rendition->Flags |= VT_ATTR_BOLD;
                break;
            case 2:
                Rendition->Flags |= VT_ATTR_FAINT;
                break;
            case 3:
                Rendition->Flags |= VT_ATTR_ITALIC;
                break;
            case 4:
                Rendition->Flags = (Rendition->Flags & ~VT_ATTR_DUNDERLINE) | VT_ATTR_UNDERLINE;
                break;
            case 5:
            case 6:
                Rendition->Flags |= VT_ATTR_BLINK;
                break;
            case 7:
                Rendition->Flags |= COMMON_LVB_REVERSE_VIDEO;
                break;
            case 8:
                Rendition->Flags |= VT_ATTR_INVISIBLE;
                break;
            case 9:
                Rendition->Flags |= VT_ATTR_CROSSED;
                break;
            case 21:
                Rendition->Flags = (Rendition->Flags & ~VT_ATTR_UNDERLINE) | VT_ATTR_DUNDERLINE;
                break;
            case 22:
                Rendition->Flags &= ~(VT_ATTR_BOLD | VT_ATTR_FAINT);
                break;
            case 23:
                Rendition->Flags &= ~VT_ATTR_ITALIC;
                break;
            case 24:
                Rendition->Flags &= ~(VT_ATTR_UNDERLINE | VT_ATTR_DUNDERLINE);
                break;
            case 25:
                Rendition->Flags &= ~VT_ATTR_BLINK;
                break;
            case 27:
                Rendition->Flags &= ~COMMON_LVB_REVERSE_VIDEO;
                break;
            case 28:
                Rendition->Flags &= ~VT_ATTR_INVISIBLE;
                break;
            case 29:
                Rendition->Flags &= ~VT_ATTR_CROSSED;
                break;
            case 38:
                Index += VtParseExtendedColor(Vt, Index, TRUE, TRUE);
                break;
            case 39:
                Rendition->FgKind = VT_COLOR_DEFAULT;
                Rendition->FgIndex = 0;
                break;
            case 48:
                Index += VtParseExtendedColor(Vt, Index, TRUE, FALSE);
                break;
            case 49:
                Rendition->BgKind = VT_COLOR_DEFAULT;
                Rendition->BgIndex = 0;
                break;
            case 53:
                Rendition->Flags |= COMMON_LVB_GRID_HORIZONTAL;
                break;
            case 55:
                Rendition->Flags &= ~COMMON_LVB_GRID_HORIZONTAL;
                break;
            case 58:
                /* Underline color has nowhere to go in a legacy cell */
                Index += VtParseExtendedColor(Vt, Index, FALSE, FALSE);
                break;
            default:
                break;
        }
    }

    VtCommitRendition(Ctx);
}

/* REPORTS ********************************************************************/

static
VOID
VtCursorReport(
    _Inout_ PVT_CONTEXT Ctx,
    _In_ BOOLEAN Extended)
{
    LONG MarginTop, MarginBottom;
    LONG Row = Ctx->Buff->CursorPosition.Y - Ctx->ViewTop + 1;
    LONG Column = Ctx->Buff->CursorPosition.X + 1;

    if (Ctx->Vt->Modes & VT_MODE_ORIGIN)
    {
        VtGetMargins(Ctx, &MarginTop, &MarginBottom);
        Row -= MarginTop - Ctx->ViewTop;
    }

    if (Extended)
        VtReplyFormat(Ctx, L"\x1b[?%ld;%ld;1R", Row, Column);
    else
        VtReplyFormat(Ctx, L"\x1b[%ld;%ldR", Row, Column);
}

static
VOID
VtStatusReport(
    _Inout_ PVT_CONTEXT Ctx,
    _In_ BOOLEAN Private)
{
    LONG Type = VtParam(Ctx->Vt, 0, 0);
    PCWSTR Answer = NULL;

    if (!Private)
    {
        if (Type == 5)
            VtReply(Ctx, L"\x1b[0n");
        else if (Type == 6)
            VtCursorReport(Ctx, FALSE);
        return;
    }

    switch (Type)
    {
        case 6:
            VtCursorReport(Ctx, TRUE);
            return;
        case 15:
            Answer = L"?13";
            break;
        case 25:
            Answer = L"?23";
            break;
        case 26:
            Answer = L"?27;0;0;5";
            break;
        case 55:
            Answer = L"?53";
            break;
        case 56:
            Answer = L"?57;0";
            break;
        case 75:
            Answer = L"?70";
            break;
        case 85:
            Answer = L"?83";
            break;
        default:
            return;
    }

    VtReplyFormat(Ctx, L"\x1b[%sn", Answer);
}

static
VOID
VtWindowManipulation(
    _Inout_ PVT_CONTEXT Ctx)
{
    PFRONTEND FrontEnd = Ctx->FrontEnd;
    HWND Window;

    switch (VtParam(Ctx->Vt, 0, 0))
    {
        case 1:
        case 2:
            Window = FrontEnd->Vtbl->GetConsoleWindowHandle(FrontEnd);
            if (Window)
                ShowWindowAsync(Window, (VtParam(Ctx->Vt, 0, 0) == 1) ? SW_RESTORE : SW_MINIMIZE);
            break;

        case 7:
            Ctx->RedrawAll = TRUE;
            break;

        case 18:
            VtReplyFormat(Ctx, L"\x1b[8;%d;%dt", Ctx->Buff->ViewSize.Y, Ctx->Buff->ViewSize.X);
            break;

        default:
            DPRINT("VT: window function %ld not handled\n", VtParam(Ctx->Vt, 0, 0));
            break;
    }
}

/* DISPATCH *******************************************************************/

static
VOID
VtCsiDispatch(
    _Inout_ PVT_CONTEXT Ctx,
    _In_ WCHAR Final)
{
    PCONIO_VT_STATE Vt = Ctx->Vt;
    PTEXTMODE_SCREEN_BUFFER Buff = Ctx->Buff;
    WCHAR Inter = (Vt->InterCount == 1) ? Vt->Inter : 0;
    ULONG Index;
    LONG Count;

    if (Vt->InterCount > 1)
        return;

    switch (VT_ID(Vt->Prefix, Inter, Final))
    {
        case VT_ID(0, 0, '@'):
            VtInsertDeleteChars(Ctx, VtCount(Vt, 0));
            break;
        case VT_ID(0, 0, 'A'):
            VtMoveCursor(Ctx, FALSE, -VtCount(Vt, 0), FALSE, 0, TRUE);
            break;
        case VT_ID(0, 0, 'B'):
            VtMoveCursor(Ctx, FALSE, VtCount(Vt, 0), FALSE, 0, TRUE);
            break;
        case VT_ID(0, 0, 'C'):
            VtMoveCursor(Ctx, FALSE, 0, FALSE, VtCount(Vt, 0), TRUE);
            break;
        case VT_ID(0, 0, 'D'):
            VtMoveCursor(Ctx, FALSE, 0, FALSE, -VtCount(Vt, 0), TRUE);
            break;
        case VT_ID(0, 0, 'E'):
            VtMoveCursor(Ctx, FALSE, VtCount(Vt, 0), TRUE, 0, TRUE);
            break;
        case VT_ID(0, 0, 'F'):
            VtMoveCursor(Ctx, FALSE, -VtCount(Vt, 0), TRUE, 0, TRUE);
            break;
        case VT_ID(0, 0, 'G'):
        case VT_ID(0, 0, '`'):
            VtMoveCursor(Ctx, FALSE, 0, TRUE, VtCount(Vt, 0) - 1, FALSE);
            break;
        case VT_ID(0, 0, 'H'):
        case VT_ID(0, 0, 'f'):
            VtMoveCursor(Ctx, TRUE, VtCount(Vt, 0) - 1, TRUE, VtCount(Vt, 1) - 1, FALSE);
            break;
        case VT_ID(0, 0, 'I'):
            VtForwardTab(Ctx, VtCount(Vt, 0));
            break;
        case VT_ID(0, 0, 'J'):
        case VT_ID('?', 0, 'J'):
            VtEraseInDisplay(Ctx, VtParam(Vt, 0, 0));
            break;
        case VT_ID(0, 0, 'K'):
        case VT_ID('?', 0, 'K'):
            VtEraseInLine(Ctx, VtParam(Vt, 0, 0));
            break;
        case VT_ID(0, 0, 'L'):
            VtInsertDeleteLines(Ctx, VtCount(Vt, 0));
            break;
        case VT_ID(0, 0, 'M'):
            VtInsertDeleteLines(Ctx, -VtCount(Vt, 0));
            break;
        case VT_ID(0, 0, 'P'):
            VtInsertDeleteChars(Ctx, -VtCount(Vt, 0));
            break;
        case VT_ID(0, 0, 'S'):
            VtScrollMargins(Ctx, -VtCount(Vt, 0));
            break;
        case VT_ID(0, 0, 'T'):
            if (Vt->ParamCount <= 1)
                VtScrollMargins(Ctx, VtCount(Vt, 0));
            break;
        case VT_ID(0, 0, 'X'):
            Count = VtCount(Vt, 0);
            VtFillRow(Ctx,
                      Buff->CursorPosition.Y,
                      Buff->CursorPosition.X,
                      min((LONG)Buff->CursorPosition.X + Count, (LONG)Ctx->Width) - 1,
                      L' ',
                      VtEraseAttrib(Ctx));
            VtClearDelayedWrap(Ctx);
            break;
        case VT_ID(0, 0, 'Z'):
            VtBackwardTab(Ctx, VtCount(Vt, 0));
            break;
        case VT_ID(0, 0, 'a'):
            VtMoveCursor(Ctx, FALSE, 0, FALSE, VtCount(Vt, 0), FALSE);
            break;
        case VT_ID(0, 0, 'b'):
            if (Vt->LastPrinted)
            {
                WCHAR Repeat = Vt->LastPrinted;

                for (Count = VtCount(Vt, 0); Count > 0; Count--)
                    VtPrintChar(Ctx, Repeat);
            }
            break;
        case VT_ID(0, 0, 'c'):
            if (VtParam(Vt, 0, 0) == 0)
                VtReply(Ctx, L"\x1b[?61;1;6;7;21;22;23;24;28;32;42;52c");
            break;
        case VT_ID('>', 0, 'c'):
            if (VtParam(Vt, 0, 0) == 0)
                VtReply(Ctx, L"\x1b[>0;10;1c");
            break;
        case VT_ID('=', 0, 'c'):
            if (VtParam(Vt, 0, 0) == 0)
                VtReply(Ctx, L"\x1bP!|00000000\x1b\\");
            break;
        case VT_ID(0, 0, 'd'):
            VtMoveCursor(Ctx, TRUE, VtCount(Vt, 0) - 1, FALSE, 0, FALSE);
            break;
        case VT_ID(0, 0, 'e'):
            VtMoveCursor(Ctx, FALSE, VtCount(Vt, 0), FALSE, 0, FALSE);
            break;
        case VT_ID(0, 0, 'g'):
            Count = VtParam(Vt, 0, 0);
            if (Count == 0)
                Vt->TabStops[Buff->CursorPosition.X / 8] &= ~(1 << (Buff->CursorPosition.X % 8));
            else if (Count == 3)
                RtlZeroMemory(Vt->TabStops, sizeof(Vt->TabStops));
            break;
        case VT_ID(0, 0, 'h'):
        case VT_ID(0, 0, 'l'):
        case VT_ID('?', 0, 'h'):
        case VT_ID('?', 0, 'l'):
            for (Index = 0; Index < max(Vt->ParamCount, 1); Index++)
                VtSetMode(Ctx, Vt->Prefix == '?', VtParam(Vt, Index, 0), Final == 'h');
            break;
        case VT_ID(0, 0, 'm'):
            VtSelectGraphicRendition(Ctx);
            break;
        case VT_ID(0, 0, 'n'):
            VtStatusReport(Ctx, FALSE);
            break;
        case VT_ID('?', 0, 'n'):
            VtStatusReport(Ctx, TRUE);
            break;
        case VT_ID(0, 0, 'r'):
            VtSetMargins(Ctx, VtParam(Vt, 0, 0), VtParam(Vt, 1, 0), TRUE);
            break;
        case VT_ID(0, 0, 's'):
            VtSaveCursor(Ctx);
            break;
        case VT_ID(0, 0, 'u'):
            VtRestoreCursor(Ctx);
            break;
        case VT_ID(0, 0, 't'):
            VtWindowManipulation(Ctx);
            break;
        case VT_ID(0, ' ', 'q'):
            /* Cursor shape is accepted; the frontends draw one style */
            break;
        case VT_ID(0, '!', 'p'):
            VtSoftReset(Ctx);
            break;
        case VT_ID(0, '$', 'p'):
        case VT_ID('?', '$', 'p'):
            Count = VtParam(Vt, 0, 0);
            VtReplyFormat(Ctx,
                          L"\x1b[%s%ld;%ld$y",
                          (Vt->Prefix == '?') ? L"?" : L"",
                          Count,
                          VtQueryMode(Ctx, Vt->Prefix == '?', Count));
            break;
        default:
            DPRINT("VT: unhandled CSI %c%c%c\n", Vt->Prefix ? Vt->Prefix : ' ', Inter ? Inter : ' ', Final);
            break;
    }
}

static
VOID
VtDesignateCharset(
    _Inout_ PCONIO_VT_STATE Vt,
    _In_ WCHAR Inter,
    _In_ WCHAR Final)
{
    UCHAR Set;

    switch (Final)
    {
        case 'B':
            Set = VT_CHARSET_ASCII;
            break;
        case '0':
            Set = VT_CHARSET_DEC_GRAPHICS;
            break;
        case 'A':
            Set = VT_CHARSET_UK;
            break;
        default:
            return;
    }

    Vt->Charsets.Designation[Inter - '('] = Set;
}

static
VOID
VtEscDispatch(
    _Inout_ PVT_CONTEXT Ctx,
    _In_ WCHAR Final)
{
    PCONIO_VT_STATE Vt = Ctx->Vt;
    PTEXTMODE_SCREEN_BUFFER Buff = Ctx->Buff;

    if (Vt->InterCount == 1)
    {
        if (Vt->Inter >= '(' && Vt->Inter <= '+')
            VtDesignateCharset(Vt, Vt->Inter, Final);
        else if (Vt->Inter == '#' && Final == '8')
            VtAlignmentPattern(Ctx);
        else if (Vt->Inter == ' ' && Final == '7')
            Vt->AcceptC1 = TRUE;
        return;
    }
    if (Vt->InterCount > 1)
        return;

    switch (Final)
    {
        case '7':
            VtSaveCursor(Ctx);
            break;
        case '8':
            VtRestoreCursor(Ctx);
            break;
        case '=':
            ConioVtSetInputMode(Ctx->Console, VT_INPUT_KEYPAD, TRUE);
            break;
        case '>':
            ConioVtSetInputMode(Ctx->Console, VT_INPUT_KEYPAD, FALSE);
            break;
        case 'D':
            VtLineFeed(Ctx, FALSE);
            break;
        case 'E':
            VtLineFeed(Ctx, TRUE);
            break;
        case 'H':
            Vt->TabStops[Buff->CursorPosition.X / 8] |= (1 << (Buff->CursorPosition.X % 8));
            break;
        case 'M':
            VtReverseLineFeed(Ctx);
            break;
        case 'N':
            Vt->Charsets.SingleShift = 2;
            break;
        case 'O':
            Vt->Charsets.SingleShift = 3;
            break;
        case 'c':
            VtHardReset(Ctx);
            break;
        case 'n':
            Vt->Charsets.Invoked = 2;
            break;
        case 'o':
            Vt->Charsets.Invoked = 3;
            break;
        default:
            break;
    }
}

static
VOID
VtOscDispatch(
    _Inout_ PVT_CONTEXT Ctx)
{
    PCONIO_VT_STATE Vt = Ctx->Vt;
    PCONSRV_CONSOLE Console = Ctx->Console;
    PWCHAR Title;
    USHORT Bytes;

    Vt->LastPrinted = 0;
    if (!Vt->OscIdValid || Vt->OscId > 2)
        return;

    Bytes = Vt->OscLength * sizeof(WCHAR);
    Title = ConsoleAllocHeap(HEAP_ZERO_MEMORY, Bytes + sizeof(WCHAR));
    if (!Title)
        return;

    RtlCopyMemory(Title, Vt->Osc, Bytes);

    if (Console->Title.Buffer)
        ConsoleFreeHeap(Console->Title.Buffer);

    Console->Title.Buffer = Title;
    Console->Title.Length = Bytes;
    Console->Title.MaximumLength = Bytes + sizeof(WCHAR);

    TermChangeTitle(Console);
}

/* PARSER *********************************************************************/

static
VOID
VtClearSequence(
    _Inout_ PCONIO_VT_STATE Vt)
{
    Vt->Prefix = 0;
    Vt->Inter = 0;
    Vt->InterCount = 0;
    Vt->ParamCount = 0;
    Vt->ParamOverflow = FALSE;
    Vt->SubOverflow = FALSE;
}

static
VOID
VtCollect(
    _Inout_ PCONIO_VT_STATE Vt,
    _In_ WCHAR Char)
{
    Vt->Inter = Char;
    if (Vt->InterCount < 2)
        Vt->InterCount++;
}

static
VOID
VtStartParam(
    _Inout_ PCONIO_VT_STATE Vt)
{
    ULONG Index = Vt->ParamCount++;
    ULONG Sub;

    Vt->SubCount[Index] = 1;
    Vt->SubOverflow = FALSE;
    for (Sub = 0; Sub <= VT_SUBPARAM_LIMIT; Sub++)
        Vt->Param[Index][Sub] = -1;
}

static
VOID
VtParamChar(
    _Inout_ PCONIO_VT_STATE Vt,
    _In_ WCHAR Char)
{
    ULONG Index;
    PSHORT Value;
    LONG Next;

    if (Vt->ParamCount == 0)
        VtStartParam(Vt);

    /* Anything past the parameter limits is swallowed */
    if (Char == L';')
    {
        if (Vt->ParamCount < VT_PARAM_LIMIT)
            VtStartParam(Vt);
        else
            Vt->ParamOverflow = TRUE;
        return;
    }
    if (Vt->ParamOverflow)
        return;

    Index = Vt->ParamCount - 1;

    if (Char == L':')
    {
        if (Vt->SubCount[Index] <= VT_SUBPARAM_LIMIT)
            Vt->SubCount[Index]++;
        else
            Vt->SubOverflow = TRUE;
        return;
    }
    if (Vt->SubOverflow)
        return;

    Value = &Vt->Param[Index][Vt->SubCount[Index] - 1];
    Next = ((*Value < 0) ? 0 : *Value) * 10 + (Char - L'0');
    *Value = (SHORT)min(Next, VT_VALUE_LIMIT);
}

static
VOID
VtEnterEscape(
    _Inout_ PCONIO_VT_STATE Vt)
{
    VtClearSequence(Vt);
    Vt->State = VtEscape;
}

/* CAN and SUB abort any sequence, ESC restarts one */
static
BOOLEAN
VtHandleAbort(
    _Inout_ PVT_CONTEXT Ctx,
    _In_ WCHAR Char)
{
    PCONIO_VT_STATE Vt = Ctx->Vt;

    if (Char == 0x18 || Char == 0x1A)
    {
        Vt->State = VtGround;
        VtExecute(Ctx, Char);
        return TRUE;
    }
    if (Char == 0x1B)
    {
        VtEnterEscape(Vt);
        return TRUE;
    }
    return FALSE;
}

static
VOID
VtEscapeChar(
    _Inout_ PVT_CONTEXT Ctx,
    _In_ WCHAR Char)
{
    PCONIO_VT_STATE Vt = Ctx->Vt;

    if (Char < 0x20)
    {
        VtExecute(Ctx, Char);
        return;
    }
    if (Char == 0x7F)
        return;

    if (Char <= 0x2F)
    {
        VtCollect(Vt, Char);
        Vt->State = VtEscapeInter;
        return;
    }

    if (Vt->State == VtEscape)
    {
        switch (Char)
        {
            case L'[':
                Vt->State = VtCsiEntry;
                return;
            case L']':
                Vt->OscId = 0;
                Vt->OscIdValid = FALSE;
                Vt->OscLength = 0;
                Vt->State = VtOscParam;
                return;
            case L'P':
            case L'X':
            case L'^':
            case L'_':
                Vt->State = VtStringIgnore;
                return;
            default:
                break;
        }
    }

    Vt->State = VtGround;
    VtEscDispatch(Ctx, Char);
    Vt->LastPrinted = 0;
}

static
VOID
VtCsiChar(
    _Inout_ PVT_CONTEXT Ctx,
    _In_ WCHAR Char)
{
    PCONIO_VT_STATE Vt = Ctx->Vt;

    if (Char < 0x20)
    {
        VtExecute(Ctx, Char);
        return;
    }
    if (Char == 0x7F)
        return;

    if (Char >= 0x40 && Char <= 0x7E)
    {
        BOOLEAN Ignored = (Vt->State == VtCsiIgnore);

        Vt->State = VtGround;
        if (!Ignored)
        {
            VtCsiDispatch(Ctx, Char);
            Vt->LastPrinted = 0;
        }
        return;
    }

    switch (Vt->State)
    {
        case VtCsiEntry:
        case VtCsiParam:
            if ((Char >= L'0' && Char <= L'9') || Char == L';' || Char == L':')
            {
                VtParamChar(Vt, Char);
                Vt->State = VtCsiParam;
            }
            else if (Char >= 0x3C && Char <= 0x3F)
            {
                if (Vt->State == VtCsiEntry)
                {
                    Vt->Prefix = Char;
                    Vt->State = VtCsiParam;
                }
                else
                {
                    Vt->State = VtCsiIgnore;
                }
            }
            else if (Char <= 0x2F)
            {
                VtCollect(Vt, Char);
                Vt->State = VtCsiInter;
            }
            break;

        case VtCsiInter:
            if (Char <= 0x2F)
                VtCollect(Vt, Char);
            else
                Vt->State = VtCsiIgnore;
            break;

        default:
            break;
    }
}

static
VOID
VtOscChar(
    _Inout_ PVT_CONTEXT Ctx,
    _In_ WCHAR Char)
{
    PCONIO_VT_STATE Vt = Ctx->Vt;

    if (Char == 0x07)
    {
        Vt->State = VtGround;
        VtOscDispatch(Ctx);
        return;
    }
    if (Char == 0x1B)
    {
        Vt->State = VtOscEscape;
        return;
    }
    if (Char < 0x20)
        return;

    if (Vt->State == VtOscParam)
    {
        if (Char >= L'0' && Char <= L'9')
        {
            Vt->OscId = min(Vt->OscId * 10 + (Char - L'0'), VT_VALUE_LIMIT);
            Vt->OscIdValid = TRUE;
        }
        else if (Char == L';')
        {
            Vt->State = VtOscString;
        }
        else
        {
            Vt->OscIdValid = FALSE;
            Vt->State = VtOscString;
        }
        return;
    }

    if (Vt->OscLength < VT_OSC_LIMIT)
        Vt->Osc[Vt->OscLength++] = Char;
}

static
VOID
VtProcessChar(
    _Inout_ PVT_CONTEXT Ctx,
    _In_ WCHAR Char)
{
    PCONIO_VT_STATE Vt = Ctx->Vt;

    /* 8-bit controls are dropped unless DECAC1 enabled them */
    if (Char >= 0x80 && Char <= 0x9F)
    {
        if (!Vt->AcceptC1)
            return;
        VtProcessChar(Ctx, 0x1B);
        Char -= 0x40;
    }

    switch (Vt->State)
    {
        case VtGround:
            if (Char == 0x1B)
                VtEnterEscape(Vt);
            else if (Char < 0x20)
                VtExecute(Ctx, Char);
            else if (Char == 0x7F)
                Vt->LastPrinted = 0;
            else
                VtPrintChar(Ctx, VtTranslateChar(Vt, Char));
            break;

        case VtEscape:
        case VtEscapeInter:
            if (!VtHandleAbort(Ctx, Char))
                VtEscapeChar(Ctx, Char);
            break;

        case VtCsiEntry:
        case VtCsiParam:
        case VtCsiInter:
        case VtCsiIgnore:
            if (!VtHandleAbort(Ctx, Char))
                VtCsiChar(Ctx, Char);
            break;

        case VtOscParam:
        case VtOscString:
            if (Char == 0x18 || Char == 0x1A)
                VtHandleAbort(Ctx, Char);
            else
                VtOscChar(Ctx, Char);
            break;

        case VtOscEscape:
            if (Char == L'\\')
            {
                Vt->State = VtGround;
                VtOscDispatch(Ctx);
            }
            else
            {
                /* Anything but ST drops the string and starts a new escape */
                VtEnterEscape(Vt);
                VtProcessChar(Ctx, Char);
            }
            break;

        case VtStringIgnore:
            if (Char == 0x1B)
                Vt->State = VtStringEscape;
            else if (Char == 0x18 || Char == 0x1A)
                VtHandleAbort(Ctx, Char);
            break;

        case VtStringEscape:
            if (Char == L'\\')
            {
                Vt->State = VtGround;
            }
            else
            {
                VtEnterEscape(Vt);
                VtProcessChar(Ctx, Char);
            }
            break;
    }
}

/* PUBLIC *********************************************************************/

/**
 * @brief Writes a string to a text buffer, interpreting VT sequences.
 */
NTSTATUS
NTAPI
ConioVtWriteConsole(
    _In_ PFRONTEND FrontEnd,
    _Inout_ PTEXTMODE_SCREEN_BUFFER Buff,
    _In_reads_(Length) PWCHAR Buffer,
    _In_ DWORD Length,
    _In_ BOOL Attrib)
{
    PCONSRV_CONSOLE Console = FrontEnd->Console;
    BOOLEAN Active = ((PCONSOLE_SCREEN_BUFFER)Buff == Console->ActiveBuffer);
    WCHAR Reply[VT_REPLY_LIMIT];
    USHORT ReplyLength;
    SHORT OldCursorX, OldCursorY;
    SMALL_RECT Region;
    VT_CONTEXT Ctx;
    DWORD i;

    RtlZeroMemory(&Ctx, sizeof(Ctx));
    Ctx.Vt = VtGetState(Buff);
    if (!Ctx.Vt)
        return STATUS_NO_MEMORY;

    Ctx.FrontEnd = FrontEnd;
    Ctx.Console = Console;
    Ctx.Buff = Buff;
    Ctx.Attrib = Attrib;
    Ctx.Width = Buff->ScreenBufferSize.X;
    Ctx.Height = Buff->ScreenBufferSize.Y;
    Ctx.ViewHeight = min(max(Buff->ViewSize.Y, 1), Ctx.Height);
    Ctx.ViewTop = max(0, min(Buff->ViewOrigin.Y, Ctx.Height - Ctx.ViewHeight));
    Ctx.DirtyTop = Ctx.Height;
    Ctx.DirtyBottom = -1;

    OldCursorX = Buff->CursorPosition.X;
    OldCursorY = Buff->CursorPosition.Y;

    /*
     * Output goes to the VT viewport even if the user scrolled the window
     * away from it; otherwise bring the cursor into view.
     */
    if (Ctx.Vt->ViewTopValid &&
        Ctx.Vt->ViewTop + Ctx.ViewHeight <= Ctx.Height &&
        Buff->CursorPosition.Y >= Ctx.Vt->ViewTop &&
        Buff->CursorPosition.Y < Ctx.Vt->ViewTop + Ctx.ViewHeight)
    {
        Ctx.ViewTop = Ctx.Vt->ViewTop;
    }
    else if (Buff->CursorPosition.Y < Ctx.ViewTop)
        Ctx.ViewTop = Buff->CursorPosition.Y;
    else if (Buff->CursorPosition.Y > VtViewBottom(&Ctx))
        Ctx.ViewTop = Buff->CursorPosition.Y - Ctx.ViewHeight + 1;
    if (Ctx.ViewTop != Buff->ViewOrigin.Y)
    {
        Buff->ViewOrigin.Y = Ctx.ViewTop;
        Ctx.ViewMoved = TRUE;
    }

    /* Pick up attribute changes made through the console API */
    if (Buff->ScreenDefaultAttrib != Ctx.Vt->LastLegacy)
    {
        VtRenditionFromLegacy(Buff, Buff->ScreenDefaultAttrib, &Ctx.Vt->Rendition);
        Ctx.Vt->LastLegacy = Buff->ScreenDefaultAttrib;
    }

    for (i = 0; i < Length; i++)
        VtProcessChar(&Ctx, Buffer[i]);

    Ctx.Vt->ViewTop = Ctx.ViewTop;
    Ctx.Vt->ViewTopValid = TRUE;

    if (Active)
    {
        if (Ctx.ViewMoved)
            FrontEnd->Vtbl->ResizeTerminal(FrontEnd);

        Region.Left = 0;
        Region.Right = Ctx.Width - 1;
        if (Ctx.RedrawAll || Ctx.ViewMoved)
        {
            Region.Top = Ctx.ViewTop;
            Region.Bottom = (SHORT)VtViewBottom(&Ctx);
            FrontEnd->Vtbl->DrawRegion(FrontEnd, &Region);
        }
        else if (Ctx.DirtyTop <= Ctx.DirtyBottom)
        {
            Region.Top = Ctx.DirtyTop;
            Region.Bottom = Ctx.DirtyBottom;
            FrontEnd->Vtbl->DrawRegion(FrontEnd, &Region);
        }

        FrontEnd->Vtbl->SetScreenInfo(FrontEnd, (PCONSOLE_SCREEN_BUFFER)Buff, OldCursorX, OldCursorY);
    }

    /* Replies go last since waking a reader can echo back into this buffer */
    ReplyLength = Ctx.Vt->ReplyLength;
    if (ReplyLength)
    {
        RtlCopyMemory(Reply, Ctx.Vt->Reply, ReplyLength * sizeof(WCHAR));
        Ctx.Vt->ReplyLength = 0;
        ConioWriteInputString(Console, Reply, ReplyLength);
    }

    return STATUS_SUCCESS;
}

/* EOF */
