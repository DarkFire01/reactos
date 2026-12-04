/*
 * PROJECT:     ReactOS Console Server DLL
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Virtual terminal input translation of key events
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *******************************************************************/

#include "consrv.h"

#define NDEBUG
#include <debug.h>

/* DEFINITIONS ****************************************************************/

#define VT_KEY_OUTPUT_LIMIT 40
#define VT_KEY_BATCH        64

#define VT_ALT_KEYS     (LEFT_ALT_PRESSED | RIGHT_ALT_PRESSED)
#define VT_CTRL_KEYS    (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)
#define VT_MODIFIERS    (VT_ALT_KEYS | VT_CTRL_KEYS | SHIFT_PRESSED)

/* Modifier requirements of a mapping entry; zero accepts any state */
#define VT_REQ_ANY      0x00
#define VT_REQ_CTRL     0x01
#define VT_REQ_SHIFT    0x02

typedef struct _VT_KEY_MAPPING
{
    WORD VirtualKey;
    UCHAR Required;
    PCWSTR Sequence;
} VT_KEY_MAPPING, *PVT_KEY_MAPPING;

typedef const VT_KEY_MAPPING *PCVT_KEY_MAPPING;

/* Translation output */
typedef struct _VT_KEY_OUTPUT
{
    ULONG Length;
    WCHAR Text[VT_KEY_OUTPUT_LIMIT];
} VT_KEY_OUTPUT, *PVT_KEY_OUTPUT;

/* GLOBALS ********************************************************************/

/* Keys whose sequence takes an xterm modifier parameter in place of the '*' */
static const VT_KEY_MAPPING VtModifiedKeys[] =
{
    { VK_UP,     VT_REQ_ANY, L"\x1b[1;*A" },
    { VK_DOWN,   VT_REQ_ANY, L"\x1b[1;*B" },
    { VK_RIGHT,  VT_REQ_ANY, L"\x1b[1;*C" },
    { VK_LEFT,   VT_REQ_ANY, L"\x1b[1;*D" },
    { VK_HOME,   VT_REQ_ANY, L"\x1b[1;*H" },
    { VK_END,    VT_REQ_ANY, L"\x1b[1;*F" },
    { VK_F1,     VT_REQ_ANY, L"\x1b[1;*P" },
    { VK_F2,     VT_REQ_ANY, L"\x1b[1;*Q" },
    { VK_F3,     VT_REQ_ANY, L"\x1b[1;*R" },
    { VK_F4,     VT_REQ_ANY, L"\x1b[1;*S" },
    { VK_INSERT, VT_REQ_ANY, L"\x1b[2;*~" },
    { VK_DELETE, VT_REQ_ANY, L"\x1b[3;*~" },
    { VK_PRIOR,  VT_REQ_ANY, L"\x1b[5;*~" },
    { VK_NEXT,   VT_REQ_ANY, L"\x1b[6;*~" },
    { VK_F5,     VT_REQ_ANY, L"\x1b[15;*~" },
    { VK_F6,     VT_REQ_ANY, L"\x1b[17;*~" },
    { VK_F7,     VT_REQ_ANY, L"\x1b[18;*~" },
    { VK_F8,     VT_REQ_ANY, L"\x1b[19;*~" },
    { VK_F9,     VT_REQ_ANY, L"\x1b[20;*~" },
    { VK_F10,    VT_REQ_ANY, L"\x1b[21;*~" },
    { VK_F11,    VT_REQ_ANY, L"\x1b[23;*~" },
    { VK_F12,    VT_REQ_ANY, L"\x1b[24;*~" },
};

/* Fixed sequences for specific modifier combinations */
static const VT_KEY_MAPPING VtSimpleModifiedKeys[] =
{
    { VK_TAB,    VT_REQ_CTRL,  L"\t" },
    { VK_TAB,    VT_REQ_SHIFT, L"\x1b[Z" },
    { VK_DIVIDE, VT_REQ_CTRL,  L"\x1f" },
    { '1',       VT_REQ_CTRL,  L"1" },
    { '3',       VT_REQ_CTRL,  L"\x1b" },
    { '4',       VT_REQ_CTRL,  L"\x1c" },
    { '5',       VT_REQ_CTRL,  L"\x1d" },
    { '6',       VT_REQ_CTRL,  L"\x1e" },
    { '7',       VT_REQ_CTRL,  L"\x1f" },
    { '8',       VT_REQ_CTRL,  L"\x7f" },
    { '9',       VT_REQ_CTRL,  L"9" },
};

/* Cursor keys in normal and application mode */
static const VT_KEY_MAPPING VtCursorKeys[] =
{
    { VK_UP,    VT_REQ_ANY, L"\x1b[A" },
    { VK_DOWN,  VT_REQ_ANY, L"\x1b[B" },
    { VK_RIGHT, VT_REQ_ANY, L"\x1b[C" },
    { VK_LEFT,  VT_REQ_ANY, L"\x1b[D" },
    { VK_HOME,  VT_REQ_ANY, L"\x1b[H" },
    { VK_END,   VT_REQ_ANY, L"\x1b[F" },
};

static const VT_KEY_MAPPING VtCursorKeysApp[] =
{
    { VK_UP,    VT_REQ_ANY, L"\x1bOA" },
    { VK_DOWN,  VT_REQ_ANY, L"\x1bOB" },
    { VK_RIGHT, VT_REQ_ANY, L"\x1bOC" },
    { VK_LEFT,  VT_REQ_ANY, L"\x1bOD" },
    { VK_HOME,  VT_REQ_ANY, L"\x1bOH" },
    { VK_END,   VT_REQ_ANY, L"\x1bOF" },
};

/* Everything else; numeric and application keypad modes send the same */
static const VT_KEY_MAPPING VtFunctionKeys[] =
{
    { VK_TAB,    VT_REQ_ANY, L"\t" },
    { VK_PAUSE,  VT_REQ_ANY, L"\x1a" },
    { VK_ESCAPE, VT_REQ_ANY, L"\x1b" },
    { VK_INSERT, VT_REQ_ANY, L"\x1b[2~" },
    { VK_DELETE, VT_REQ_ANY, L"\x1b[3~" },
    { VK_PRIOR,  VT_REQ_ANY, L"\x1b[5~" },
    { VK_NEXT,   VT_REQ_ANY, L"\x1b[6~" },
    { VK_F1,     VT_REQ_ANY, L"\x1bOP" },
    { VK_F2,     VT_REQ_ANY, L"\x1bOQ" },
    { VK_F3,     VT_REQ_ANY, L"\x1bOR" },
    { VK_F4,     VT_REQ_ANY, L"\x1bOS" },
    { VK_F5,     VT_REQ_ANY, L"\x1b[15~" },
    { VK_F6,     VT_REQ_ANY, L"\x1b[17~" },
    { VK_F7,     VT_REQ_ANY, L"\x1b[18~" },
    { VK_F8,     VT_REQ_ANY, L"\x1b[19~" },
    { VK_F9,     VT_REQ_ANY, L"\x1b[20~" },
    { VK_F10,    VT_REQ_ANY, L"\x1b[21~" },
    { VK_F11,    VT_REQ_ANY, L"\x1b[23~" },
    { VK_F12,    VT_REQ_ANY, L"\x1b[24~" },
};

/* OUTPUT HELPERS *************************************************************/

static
VOID
VtOutputChar(
    _Inout_ PVT_KEY_OUTPUT Output,
    _In_ WCHAR Char)
{
    if (Output->Length < VT_KEY_OUTPUT_LIMIT)
        Output->Text[Output->Length++] = Char;
}

static
VOID
VtOutputString(
    _Inout_ PVT_KEY_OUTPUT Output,
    _In_z_ PCWSTR String)
{
    while (*String)
        VtOutputChar(Output, *String++);
}

static
VOID
VtOutputEscaped(
    _Inout_ PVT_KEY_OUTPUT Output,
    _In_ WCHAR Char)
{
    VtOutputChar(Output, L'\x1b');
    VtOutputChar(Output, Char);
}

/* Holds a high surrogate back until its partner arrives */
static
VOID
VtOutputTyped(
    _Inout_ PCONSRV_CONSOLE Console,
    _Inout_ PVT_KEY_OUTPUT Output,
    _In_ WCHAR Char)
{
    WCHAR High;

    if (IS_HIGH_SURROGATE(Char))
    {
        Console->VtHighSurrogate = Char;
        return;
    }

    High = Console->VtHighSurrogate;
    if (High)
    {
        Console->VtHighSurrogate = 0;

        /* An unpaired high surrogate swallows the next character */
        if (!IS_LOW_SURROGATE(Char))
            return;

        VtOutputChar(Output, High);
    }

    VtOutputChar(Output, Char);
}

/* MAPPING ********************************************************************/

static
BOOLEAN
VtMatchesRequirement(
    _In_ UCHAR Required,
    _In_ DWORD State)
{
    if (Required == VT_REQ_ANY)
        return TRUE;

    return (!!(Required & VT_REQ_SHIFT) == !!(State & SHIFT_PRESSED)) &&
           !(State & VT_ALT_KEYS) &&
           (!!(Required & VT_REQ_CTRL) == !!(State & VT_CTRL_KEYS));
}

static
PCVT_KEY_MAPPING
VtFindMapping(
    _In_reads_(Count) PCVT_KEY_MAPPING Table,
    _In_ ULONG Count,
    _In_ WORD VirtualKey,
    _In_ DWORD State)
{
    ULONG i;

    for (i = 0; i < Count; i++)
    {
        if (Table[i].VirtualKey == VirtualKey &&
            VtMatchesRequirement(Table[i].Required, State))
        {
            return &Table[i];
        }
    }

    return NULL;
}

static
WORD
VtNulKeyScan(VOID)
{
    return (WORD)VkKeyScanW(UNICODE_NULL);
}

/**
 * @brief Checks whether a key press produces the given character on this layout.
 */
static
BOOLEAN
VtKeyMakesChar(
    _In_ WORD VirtualKey,
    _In_ DWORD State,
    _In_ WCHAR Char)
{
    WORD Scan = (WORD)VkKeyScanW(Char);
    WORD Held = VirtualKey;

    if (VirtualKey != LOBYTE(Scan))
        return FALSE;

    if (State & SHIFT_PRESSED)
        Held |= 0x0100;
    if (State & VT_CTRL_KEYS)
        Held |= 0x0200;
    if (State & VT_ALT_KEYS)
        Held |= 0x0400;

    return (Scan & Held) == Scan;
}

static
BOOLEAN
VtTranslateModified(
    _In_ PKEY_EVENT_RECORD Key,
    _In_ DWORD State,
    _Inout_ PVT_KEY_OUTPUT Output)
{
    PCVT_KEY_MAPPING Mapping;
    BOOLEAN Question, Slash;
    PCWSTR Sequence;

    Mapping = VtFindMapping(VtModifiedKeys, ARRAYSIZE(VtModifiedKeys), Key->wVirtualKeyCode, State);
    if (Mapping)
    {
        WCHAR Parameter = L'1';

        if (State & SHIFT_PRESSED)
            Parameter += 1;
        if (State & VT_ALT_KEYS)
            Parameter += 2;
        if (State & VT_CTRL_KEYS)
            Parameter += 4;

        for (Sequence = Mapping->Sequence; *Sequence; Sequence++)
            VtOutputChar(Output, (*Sequence == L'*') ? Parameter : *Sequence);
        return TRUE;
    }

    Mapping = VtFindMapping(VtSimpleModifiedKeys, ARRAYSIZE(VtSimpleModifiedKeys), Key->wVirtualKeyCode, State);
    if (Mapping)
    {
        VtOutputString(Output, Mapping->Sequence);
        return TRUE;
    }

    /* Ctrl+/ and Ctrl+? wherever those characters live on the layout */
    if (!(State & VT_CTRL_KEYS))
        return FALSE;

    Question = VtKeyMakesChar(Key->wVirtualKeyCode, State, L'?');
    Slash = VtKeyMakesChar(Key->wVirtualKeyCode, State, L'/');
    if (!Question && !Slash)
        return FALSE;

    if (State & VT_ALT_KEYS)
        VtOutputChar(Output, L'\x1b');
    VtOutputChar(Output, Question ? 0x7F : 0x1F);
    return TRUE;
}

static
BOOLEAN
VtTranslateFromTables(
    _In_ PCONSRV_CONSOLE Console,
    _In_ PKEY_EVENT_RECORD Key,
    _In_ DWORD State,
    _Inout_ PVT_KEY_OUTPUT Output)
{
    WORD VirtualKey = Key->wVirtualKeyCode;
    PCVT_KEY_MAPPING Mapping;

    if (VirtualKey >= VK_END && VirtualKey <= VK_DOWN)
    {
        if (Console->VtInputModes & VT_INPUT_CURSOR_KEYS)
            Mapping = VtFindMapping(VtCursorKeysApp, ARRAYSIZE(VtCursorKeysApp), VirtualKey, State);
        else
            Mapping = VtFindMapping(VtCursorKeys, ARRAYSIZE(VtCursorKeys), VirtualKey, State);
    }
    else
    {
        Mapping = VtFindMapping(VtFunctionKeys, ARRAYSIZE(VtFunctionKeys), VirtualKey, State);
    }

    if (Mapping)
    {
        VtOutputString(Output, Mapping->Sequence);
        return TRUE;
    }

    if (Key->uChar.UnicodeChar)
    {
        VtOutputTyped(Console, Output, Key->uChar.UnicodeChar);
        return TRUE;
    }

    return FALSE;
}

/**
 * @brief Translates one key event. Returns FALSE when the record should be
 *        queued untouched; TRUE with an empty output drops it.
 */
static
BOOLEAN
VtTranslateKey(
    _Inout_ PCONSRV_CONSOLE Console,
    _In_ PKEY_EVENT_RECORD Key,
    _Out_ PVT_KEY_OUTPUT Output)
{
    ULONG Modes = Console->VtInputModes;
    WORD VirtualKey = Key->wVirtualKeyCode;
    WCHAR Char = Key->uChar.UnicodeChar;
    DWORD State = Key->dwControlKeyState;
    BOOLEAN Repeated, Ctrl;
    WCHAR Mapped;

    Output->Length = 0;

    if (Modes & VT_INPUT_WIN32)
    {
        WCHAR Text[VT_KEY_OUTPUT_LIMIT];

        if (SUCCEEDED(StringCchPrintfW(Text, ARRAYSIZE(Text), L"\x1b[%u;%u;%u;%u;%u;%u_",
                                       Key->wVirtualKeyCode,
                                       Key->wVirtualScanCode,
                                       (USHORT)Key->uChar.UnicodeChar,
                                       Key->bKeyDown ? 1 : 0,
                                       (USHORT)Key->dwControlKeyState,
                                       Key->wRepeatCount)))
        {
            VtOutputString(Output, Text);
        }
        return TRUE;
    }

    Repeated = Console->VtLastKeyValid && Console->VtLastKey == VirtualKey;

    if (!Key->bKeyDown)
    {
        if (Repeated)
            Console->VtLastKeyValid = FALSE;
        return FALSE;
    }

    if (Repeated && !(Modes & VT_INPUT_AUTO_REPEAT))
        return TRUE;

    Console->VtLastKey = VirtualKey;
    Console->VtLastKeyValid = TRUE;

    if (VirtualKey == VK_BACK)
    {
        Ctrl = (State & VT_CTRL_KEYS) != 0;
        Mapped = (Ctrl == !!(Modes & VT_INPUT_BACKARROW)) ? 0x7F : 0x08;

        if (State & VT_ALT_KEYS)
            VtOutputEscaped(Output, Mapped);
        else
            VtOutputChar(Output, Mapped);
        return TRUE;
    }

    if (VirtualKey == VK_RETURN && (Modes & VT_INPUT_LINE_FEED))
    {
        VtOutputString(Output, L"\r\n");
        return TRUE;
    }

    /* AltGr arrives as right Alt plus left Ctrl and is not a modifier here */
    if ((State & (RIGHT_ALT_PRESSED | LEFT_CTRL_PRESSED)) == (RIGHT_ALT_PRESSED | LEFT_CTRL_PRESSED))
        State &= ~(RIGHT_ALT_PRESSED | LEFT_CTRL_PRESSED);

    if ((State & VT_ALT_KEYS) && (State & VT_CTRL_KEYS))
    {
        WCHAR Base = Char ? Char : VirtualKey;

        if (Base == L' ' || (Base >= L'A' && Base <= L'Z'))
        {
            VtOutputEscaped(Output, Base & 0x1F);
            return TRUE;
        }
        if (!Char && VirtualKey == LOBYTE(VtNulKeyScan()))
        {
            VtOutputEscaped(Output, UNICODE_NULL);
            return TRUE;
        }
    }

    if ((State & VT_MODIFIERS) && VtTranslateModified(Key, State, Output))
        return TRUE;

    if (State & VT_ALT_KEYS)
    {
        if (!(State & VT_CTRL_KEYS) && Char)
        {
            VtOutputEscaped(Output, Char);
            return TRUE;
        }
    }
    else if (State & VT_CTRL_KEYS)
    {
        if (Char == L' ' || (!Char && VirtualKey == LOBYTE(VtNulKeyScan())))
        {
            VtOutputTyped(Console, Output, UNICODE_NULL);
            return TRUE;
        }
        if (!Char)
        {
            Mapped = (WCHAR)MapVirtualKeyW(VirtualKey, MAPVK_VK_TO_CHAR);
            if (Mapped)
            {
                VtOutputTyped(Console, Output, Mapped & 0x1F);
                return TRUE;
            }
        }
    }

    return VtTranslateFromTables(Console, Key, State, Output);
}

/* PUBLIC *********************************************************************/

NTSTATUS NTAPI
ConDrvWriteConsoleInput(IN PCONSOLE Console,
                        IN PCONSOLE_INPUT_BUFFER InputBuffer,
                        IN BOOLEAN AppendToEnd,
                        IN PINPUT_RECORD InputRecord,
                        IN ULONG NumEventsToWrite,
                        OUT PULONG NumEventsWritten OPTIONAL);

/**
 * @brief Builds the key press that carries one character of terminal input.
 */
VOID
NTAPI
ConioVtCharToRecord(
    _In_ WCHAR Char,
    _Out_ PINPUT_RECORD Record)
{
    PKEY_EVENT_RECORD Key = &Record->Event.KeyEvent;

    RtlZeroMemory(Record, sizeof(*Record));
    Record->EventType = KEY_EVENT;
    Key->bKeyDown = TRUE;
    Key->wRepeatCount = 1;
    Key->uChar.UnicodeChar = Char;

    /* NUL is sent as the key that types it */
    if (Char == UNICODE_NULL)
    {
        WORD Scan = VtNulKeyScan();

        Key->wVirtualKeyCode = LOBYTE(Scan);
        if (Scan & 0x0100)
            Key->dwControlKeyState |= SHIFT_PRESSED;
        if (Scan & 0x0200)
            Key->dwControlKeyState |= LEFT_CTRL_PRESSED;
        if (Scan & 0x0400)
            Key->dwControlKeyState |= LEFT_ALT_PRESSED;
    }
}

/**
 * @brief Applies a terminal input mode change.
 */
VOID
NTAPI
ConioVtSetInputMode(
    _Inout_ PCONSRV_CONSOLE Console,
    _In_ ULONG Mode,
    _In_ BOOLEAN Enable)
{
    /* Mouse tracking modes are exclusive, and so are the encodings */
    if (Mode & VT_INPUT_MOUSE_TRACKING)
        Console->VtInputModes &= ~VT_INPUT_MOUSE_TRACKING;
    if ((Mode & VT_INPUT_MOUSE_ENCODING) && Enable)
        Console->VtInputModes &= ~VT_INPUT_MOUSE_ENCODING;

    if (Enable)
        Console->VtInputModes |= Mode;
    else
        Console->VtInputModes &= ~Mode;
}

/**
 * @brief Sends a focus change to a VT input reader, if it asked for them.
 */
VOID
NTAPI
ConioVtWriteFocus(
    _In_ PCONSRV_CONSOLE Console,
    _In_ BOOLEAN Focus)
{
    PCWSTR Sequence = Focus ? L"\x1b[I" : L"\x1b[O";

    if (Console->VtInputModes & VT_INPUT_FOCUS)
        ConioWriteInputString(Console, Sequence, (ULONG)wcslen(Sequence));
}

/**
 * @brief Queues input records, translating key events for a VT input reader.
 */
NTSTATUS
NTAPI
ConioVtWriteInput(
    _Inout_ PCONSRV_CONSOLE Console,
    _In_reads_(Count) PINPUT_RECORD Records,
    _In_ ULONG Count,
    _Out_ PULONG Written)
{
    INPUT_RECORD Batch[VT_KEY_BATCH];
    VT_KEY_OUTPUT Output;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Queued = 0;
    ULONG Done, i, j;

    *Written = 0;

    for (i = 0; i < Count && NT_SUCCESS(Status); i++)
    {
        if (Records[i].EventType == KEY_EVENT &&
            VtTranslateKey(Console, &Records[i].Event.KeyEvent, &Output))
        {
            for (j = 0; j < Output.Length; j++)
            {
                if (Queued == VT_KEY_BATCH)
                {
                    Status = ConDrvWriteConsoleInput((PCONSOLE)Console, &Console->InputBuffer,
                                                     TRUE, Batch, Queued, &Done);
                    Queued = 0;
                }
                ConioVtCharToRecord(Output.Text[j], &Batch[Queued++]);
            }
        }
        else
        {
            if (Queued == VT_KEY_BATCH)
            {
                Status = ConDrvWriteConsoleInput((PCONSOLE)Console, &Console->InputBuffer,
                                                 TRUE, Batch, Queued, &Done);
                Queued = 0;
            }
            Batch[Queued++] = Records[i];
        }

        ++*Written;
    }

    if (Queued && NT_SUCCESS(Status))
    {
        Status = ConDrvWriteConsoleInput((PCONSOLE)Console, &Console->InputBuffer,
                                         TRUE, Batch, Queued, &Done);
    }

    return Status;
}

/* EOF */
