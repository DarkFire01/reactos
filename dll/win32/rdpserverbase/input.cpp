/*
 * PROJECT:     ReactOS Remote Desktop
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Client input to KEYBOARD_INPUT_DATA and MOUSE_INPUT_DATA
 */

#include "rdpwdp.h"

/* Fast path event codes */
#define FP_EVENT_SCANCODE   0
#define FP_EVENT_MOUSE      1
#define FP_EVENT_MOUSEX     2
#define FP_EVENT_SYNC       3
#define FP_EVENT_UNICODE    4
#define FP_EVENT_RELMOUSE   5
#define FP_EVENT_QOE        6

/* Slow path message types */
#define SP_EVENT_SYNC       0x0000
#define SP_EVENT_SCANCODE   0x0004
#define SP_EVENT_UNICODE    0x0005
#define SP_EVENT_MOUSE      0x8001
#define SP_EVENT_MOUSEX     0x8002
#define SP_EVENT_RELMOUSE   0x8004

/* Pointer flags */
#define PTR_WHEEL           0x0200
#define PTR_HWHEEL          0x0400
#define PTR_MOVE            0x0800
#define PTR_DOWN            0x8000
#define PTRX_DOWN           0x8000

/* Flags win32k understands from the terminal input device */
#define RDP_KEY_TERMSRV_SET_LED  0x0008
#define RDP_KEY_TERMSRV_VKPACKET 0x0020

/** @brief Collects up to RDP_INPUT_BATCH records of one kind before handing them on. */
class CRdpInputBatch
{
public:
    CRdpInputBatch(
        _In_ IRdpInputSink *Sink)
        : m_Sink(Sink),
          m_KeyCount(0),
          m_MouseCount(0)
    {
    }

    ~CRdpInputBatch()
    {
        Flush();
    }

    VOID
    AddKey(
        _In_ const KEYBOARD_INPUT_DATA *Key)
    {
        if (m_MouseCount || m_KeyCount == RDP_INPUT_BATCH)
            Flush();
        m_Keys[m_KeyCount++] = *Key;
    }

    VOID
    AddMouse(
        _In_ const MOUSE_INPUT_DATA *Mouse)
    {
        if (m_KeyCount || m_MouseCount == RDP_INPUT_BATCH)
            Flush();
        m_Mice[m_MouseCount++] = *Mouse;
    }

    VOID
    Flush()
    {
        if (m_KeyCount)
            m_Sink->Keyboard(m_Keys, m_KeyCount);
        if (m_MouseCount)
            m_Sink->Mouse(m_Mice, m_MouseCount);
        m_KeyCount = 0;
        m_MouseCount = 0;
    }

private:
    IRdpInputSink *m_Sink;
    ULONG m_KeyCount;
    ULONG m_MouseCount;
    KEYBOARD_INPUT_DATA m_Keys[RDP_INPUT_BATCH];
    MOUSE_INPUT_DATA m_Mice[RDP_INPUT_BATCH];
};

static
VOID
RdpTrackKey(
    _Inout_ PRDP_INPUT_STATE State,
    _In_ const KEYBOARD_INPUT_DATA *Key)
{
    ULONG Index = (Key->MakeCode & 0xFF) + ((Key->Flags & KEY_E0) ? 256 : 0);

    if (Index >= 512 || (Key->Flags & RDP_KEY_TERMSRV_VKPACKET))
        return;
    if (Key->Flags & KEY_BREAK)
        State->KeysDown[Index / 8] &= ~(1 << (Index % 8));
    else
        State->KeysDown[Index / 8] |= (1 << (Index % 8));
}

static
VOID
RdpEmitKey(
    _Inout_ PRDP_INPUT_STATE State,
    _Inout_ CRdpInputBatch *Batch,
    _In_ USHORT MakeCode,
    _In_ USHORT Flags)
{
    KEYBOARD_INPUT_DATA Key;

    ZeroMemory(&Key, sizeof(Key));
    Key.MakeCode = MakeCode;
    Key.Flags = Flags;
    RdpTrackKey(State, &Key);
    Batch->AddKey(&Key);
}

/* Sync releases every key and button still down, then sets the lock lights */
static
VOID
RdpDoSync(
    _Inout_ PRDP_INPUT_STATE State,
    _Inout_ CRdpInputBatch *Batch,
    _In_ ULONG ToggleFlags)
{
    static const USHORT ButtonUp[5] =
    {
        MOUSE_LEFT_BUTTON_UP, MOUSE_RIGHT_BUTTON_UP, MOUSE_MIDDLE_BUTTON_UP,
        MOUSE_BUTTON_4_UP, MOUSE_BUTTON_5_UP
    };
    KEYBOARD_INPUT_DATA Key;

    for (ULONG Index = 0; Index < 512; Index++)
    {
        if (State->KeysDown[Index / 8] & (1 << (Index % 8)))
            RdpEmitKey(State, Batch, (USHORT)(Index & 0xFF), (USHORT)(KEY_BREAK | ((Index >= 256) ? KEY_E0 : 0)));
    }

    for (ULONG i = 0; i < 5; i++)
    {
        if (State->ButtonDown[i])
        {
            MOUSE_INPUT_DATA Mouse;

            ZeroMemory(&Mouse, sizeof(Mouse));
            Mouse.Flags = MOUSE_MOVE_ABSOLUTE | MOUSE_VIRTUAL_DESKTOP;
            Mouse.ButtonFlags = ButtonUp[i];
            State->ButtonDown[i] = FALSE;
            Batch->AddMouse(&Mouse);
        }
    }

    ZeroMemory(&Key, sizeof(Key));
    Key.MakeCode = 0xFF;
    Key.Flags = RDP_KEY_TERMSRV_SET_LED;
    Key.ExtraInformation = ToggleFlags;
    Batch->AddKey(&Key);
}

/* Returns 1 to send, 0 to drop, -1 to disconnect */
static
INT
RdpConvertPointer(
    _Inout_ PRDP_INPUT_STATE State,
    _In_ USHORT PointerFlags,
    _In_ USHORT X,
    _In_ USHORT Y,
    _In_ BOOL Extended,
    _In_ BOOL Relative,
    _Out_ PMOUSE_INPUT_DATA Mouse)
{
    ZeroMemory(Mouse, sizeof(*Mouse));

    if (!Extended && (PointerFlags & (PTR_WHEEL | PTR_HWHEEL)))
    {
        if (!(PointerFlags & 0x1FF))
            return 0;
        Mouse->ButtonFlags = (PointerFlags & PTR_WHEEL) ? MOUSE_WHEEL : MOUSE_HWHEEL;
        Mouse->ButtonData = PointerFlags & 0x1FF;
        if (PointerFlags & 0x100)
            Mouse->ButtonData |= 0xFE00;
        return 1;
    }

    Mouse->LastX = Relative ? (SHORT)X : X;
    Mouse->LastY = Relative ? (SHORT)Y : Y;
    Mouse->Flags = Relative ? MOUSE_VIRTUAL_DESKTOP : (MOUSE_MOVE_ABSOLUTE | MOUSE_VIRTUAL_DESKTOP);

    if (Relative && (PointerFlags & 3))
        Extended = TRUE;

    if (!Extended && (PointerFlags & PTR_MOVE))
        goto Position;

    if (Extended)
    {
        switch (PointerFlags & (PTRX_DOWN | 3))
        {
            case 1:
                if (!State->ButtonDown[3])
                    return 0;
                State->ButtonDown[3] = FALSE;
                Mouse->ButtonFlags = MOUSE_BUTTON_4_UP;
                break;
            case 2:
                if (!State->ButtonDown[4])
                    return 0;
                State->ButtonDown[4] = FALSE;
                Mouse->ButtonFlags = MOUSE_BUTTON_5_UP;
                break;
            case PTRX_DOWN | 1:
                State->ButtonDown[3] = TRUE;
                Mouse->ButtonFlags = MOUSE_BUTTON_4_DOWN;
                break;
            case PTRX_DOWN | 2:
                State->ButtonDown[4] = TRUE;
                Mouse->ButtonFlags = MOUSE_BUTTON_5_DOWN;
                break;
            default:
                return -1;
        }
        goto Position;
    }

    switch (PointerFlags & 0xF000)
    {
        case 0x1000:
            if (!State->ButtonDown[0])
                return 0;
            State->ButtonDown[0] = FALSE;
            Mouse->ButtonFlags = MOUSE_LEFT_BUTTON_UP;
            break;
        case 0x2000:
            if (!State->ButtonDown[1])
                return 0;
            State->ButtonDown[1] = FALSE;
            Mouse->ButtonFlags = MOUSE_RIGHT_BUTTON_UP;
            break;
        case 0x4000:
            if (!State->ButtonDown[2])
                return 0;
            State->ButtonDown[2] = FALSE;
            Mouse->ButtonFlags = MOUSE_MIDDLE_BUTTON_UP;
            break;
        case PTR_DOWN | 0x1000:
            State->ButtonDown[0] = TRUE;
            Mouse->ButtonFlags = MOUSE_LEFT_BUTTON_DOWN;
            break;
        case PTR_DOWN | 0x2000:
            State->ButtonDown[1] = TRUE;
            Mouse->ButtonFlags = MOUSE_RIGHT_BUTTON_DOWN;
            break;
        case PTR_DOWN | 0x4000:
            State->ButtonDown[2] = TRUE;
            Mouse->ButtonFlags = MOUSE_MIDDLE_BUTTON_DOWN;
            break;
        default:
            return -1;
    }

Position:
    if (Relative)
        return 1;

    /* Absolute positions go out normalized to 0..65535 over the desktop */
    if (State->Normalize)
    {
        if (!State->Width || !State->Height)
            return 0;
        Mouse->LastX = (LONG)((((ULONG)Mouse->LastX << 16) + 0x8000) / State->Width);
        Mouse->LastY = (LONG)((((ULONG)Mouse->LastY << 16) + 0x8000) / State->Height);
    }
    return 1;
}

static
BOOL
RdpHandlePointer(
    _Inout_ PRDP_INPUT_STATE State,
    _Inout_ CRdpInputBatch *Batch,
    _In_ USHORT PointerFlags,
    _In_ USHORT X,
    _In_ USHORT Y,
    _In_ BOOL Extended,
    _In_ BOOL Relative)
{
    MOUSE_INPUT_DATA Mouse;
    INT Result;

    Result = RdpConvertPointer(State, PointerFlags, X, Y, Extended, Relative, &Mouse);
    if (Result < 0)
        return FALSE;
    if (Result > 0)
        Batch->AddMouse(&Mouse);
    return TRUE;
}

BOOL
RdpDecodeFastPathInput(
    _Inout_ PRDP_INPUT_STATE State,
    _In_reads_bytes_(Size) const BYTE *Pdu,
    _In_ ULONG Size,
    _In_ IRdpInputSink *Sink)
{
    RDP_READER Reader;
    CRdpInputBatch Batch(Sink);
    BYTE Header;
    ULONG Count;

    RdpReaderInit(&Reader, Pdu, Size);
    Header = RdpRead8(&Reader);
    if (RdpRead8(&Reader) & 0x80)
        RdpSkip(&Reader, 1);

    /* Signatures only exist with standard RDP security */
    if (Header & 0xC0)
        RdpSkip(&Reader, 8);

    Count = (Header >> 2) & 0x0F;
    if (Count == 0)
        Count = RdpRead8(&Reader);

    State->LastInputTime = GetTickCount64();

    while (Count-- && !Reader.Error)
    {
        BYTE EventHeader = RdpRead8(&Reader);
        BYTE Flags = EventHeader & 0x1F;

        switch (EventHeader >> 5)
        {
            case FP_EVENT_SCANCODE:
                RdpEmitKey(State, &Batch, RdpRead8(&Reader), Flags & (KEY_BREAK | KEY_E0 | KEY_E1));
                break;

            case FP_EVENT_MOUSE:
            case FP_EVENT_MOUSEX:
            {
                USHORT PointerFlags = RdpRead16(&Reader);
                USHORT X = RdpRead16(&Reader);
                USHORT Y = RdpRead16(&Reader);

                if (!Reader.Error &&
                    !RdpHandlePointer(State, &Batch, PointerFlags, X, Y, (EventHeader >> 5) == FP_EVENT_MOUSEX, FALSE))
                {
                    return FALSE;
                }
                break;
            }

            case FP_EVENT_SYNC:
                RdpDoSync(State, &Batch, Flags);
                break;

            case FP_EVENT_UNICODE:
                RdpEmitKey(State, &Batch, RdpRead16(&Reader), (USHORT)(RDP_KEY_TERMSRV_VKPACKET | (Flags & KEY_BREAK)));
                break;

            case FP_EVENT_RELMOUSE:
            {
                USHORT PointerFlags = RdpRead16(&Reader);
                USHORT X = RdpRead16(&Reader);
                USHORT Y = RdpRead16(&Reader);

                if (!State->RelativeMouse)
                    return FALSE;
                if (!Reader.Error && !RdpHandlePointer(State, &Batch, PointerFlags, X, Y, FALSE, TRUE))
                    return FALSE;
                break;
            }

            case FP_EVENT_QOE:
                RdpSkip(&Reader, 4);
                break;

            default:
                return FALSE;
        }
    }

    return !Reader.Error;
}

BOOL
RdpDecodeSlowPathInput(
    _Inout_ PRDP_INPUT_STATE State,
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size,
    _In_ IRdpInputSink *Sink)
{
    RDP_READER Reader;
    CRdpInputBatch Batch(Sink);
    USHORT Count;

    RdpReaderInit(&Reader, Data, Size);
    Count = RdpRead16(&Reader);
    RdpSkip(&Reader, 2);

    State->LastInputTime = GetTickCount64();

    while (Count-- && RdpReaderRemaining(&Reader) >= 12)
    {
        USHORT Type;
        USHORT Flags;
        USHORT A;
        USHORT B;

        RdpSkip(&Reader, 4);
        Type = RdpRead16(&Reader);
        Flags = RdpRead16(&Reader);
        A = RdpRead16(&Reader);
        B = RdpRead16(&Reader);

        switch (Type)
        {
            case SP_EVENT_SYNC:
                /* toggleFlags is the 32 bit value after the pad */
                RdpDoSync(State, &Batch, A | ((ULONG)B << 16));
                break;

            case SP_EVENT_SCANCODE:
                RdpEmitKey(State, &Batch, A, (USHORT)(((Flags >> 7) & (KEY_E0 | KEY_E1)) | ((Flags & 0x8000) ? KEY_BREAK : 0)));
                break;

            case SP_EVENT_UNICODE:
                RdpEmitKey(State, &Batch, A, (USHORT)(RDP_KEY_TERMSRV_VKPACKET | ((Flags & 0x8000) ? KEY_BREAK : 0)));
                break;

            case SP_EVENT_MOUSE:
            case SP_EVENT_MOUSEX:
                if (!RdpHandlePointer(State, &Batch, Flags, A, B, Type == SP_EVENT_MOUSEX, FALSE))
                    return FALSE;
                break;

            case SP_EVENT_RELMOUSE:
                if (!State->RelativeMouse || !RdpHandlePointer(State, &Batch, Flags, A, B, FALSE, TRUE))
                    return FALSE;
                break;

            default:
                return FALSE;
        }
    }

    return TRUE;
}
