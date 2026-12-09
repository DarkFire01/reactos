/*
 * PROJECT:     ReactOS Game Controller Stack
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Gaming Input Protocol message handling and device state machine
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "xboxgip.h"

#define NDEBUG
#include <debug.h>

#define GIP_MAX_VARINT   4
#define GIP_ACK_PAYLOAD  9

/* Default player LED: steady on at a moderate brightness */
#define GIP_LED_PATTERN_ON   1
#define GIP_LED_INTENSITY    20

/* Rumble payload: all four motors enabled */
#define GIP_RUMBLE_MOTORS    0x0F
#define GIP_RUMBLE_PAYLOAD   9
#define GIP_OUTPUT_REPORT    8

/* Status bits that say the device is still powered */
#define GIP_STATUS_POWERED   0xC0

/** Work found while the lock is held, carried out once it is dropped. */
typedef struct _GIP_EFFECTS
{
    GIP_OUTBOX Outbox;
    USHORT Reports;
    USHORT Announce;
    USHORT Withdraw;
} GIP_EFFECTS, *PGIP_EFFECTS;

/**
 * @brief
 * Reads one little endian base 128 length field at Offset and moves past it.
 */
static
BOOLEAN
NTAPI
GipReadVarint(
    _In_reads_bytes_(Available) const UCHAR *Message,
    _In_ SIZE_T Available,
    _Inout_ PULONG Offset,
    _Out_ PULONG Value)
{
    ULONG Index;

    *Value = 0;

    for (Index = 0; Index < GIP_MAX_VARINT && *Offset < Available; Index++)
    {
        UCHAR Byte = Message[*Offset];

        *Value |= (ULONG)(Byte & 0x7F) << (7 * Index);
        *Offset += 1;

        if ((Byte & 0x80) == 0)
            return TRUE;
    }

    return FALSE;
}

/**
 * @brief
 * Parses the header of one message. Returns the header size, or zero if it is
 * malformed or runs past the buffer.
 */
ULONG
NTAPI
GipParseHeader(
    _In_reads_bytes_(Available) const UCHAR *Message,
    _In_ SIZE_T Available,
    _Out_ PULONG PayloadLength,
    _Out_ PULONG Extra)
{
    ULONG Offset = 3;

    *PayloadLength = 0;
    *Extra = 0;

    if (Available < 4)
        return 0;

    if (!GipReadVarint(Message, Available, &Offset, PayloadLength))
        return 0;

    if ((Message[1] & GIP_FLAG_CHUNKED) && !GipReadVarint(Message, Available, &Offset, Extra))
        return 0;

    if (*PayloadLength > Available - Offset)
        return 0;

    return Offset;
}

UCHAR
NTAPI
GipNextSequence(
    _Inout_ PUCHAR Counter)
{
    UCHAR Current = *Counter;

    if (Current == 0)
        Current = 1;

    *Counter = (Current == 0xFF) ? 1 : (UCHAR)(Current + 1);
    return Current;
}

VOID
NTAPI
GipQueueMessage(
    _Inout_ PGIP_OUTBOX Outbox,
    _In_ UCHAR Command,
    _In_ UCHAR Flags,
    _In_ UCHAR Sequence,
    _In_reads_bytes_opt_(Length) const UCHAR *Payload,
    _In_ ULONG Length)
{
    PUCHAR Out;
    ULONG Offset = 3;
    ULONG Value = Length;

    if (Outbox->Count >= RTL_NUMBER_OF(Outbox->Data) || Length + 3 + GIP_MAX_VARINT > GIP_MAX_MESSAGE)
    {
        DPRINT1("Outgoing message 0x%02x dropped\n", Command);
        return;
    }

    Out = Outbox->Data[Outbox->Count];
    Out[0] = Command;
    Out[1] = Flags;
    Out[2] = Sequence;

    do
    {
        Out[Offset] = (UCHAR)(Value & 0x7F);
        Value >>= 7;
        if (Value != 0)
            Out[Offset] |= 0x80;
        Offset += 1;
    } while (Value != 0);

    if (Length != 0 && Payload != NULL)
        RtlCopyMemory(Out + Offset, Payload, Length);

    Outbox->Length[Outbox->Count] = Offset + Length;
    Outbox->Count += 1;
}

static
VOID
NTAPI
GipQueueAck(
    _Inout_ PGIP_OUTBOX Outbox,
    _In_ UCHAR Command,
    _In_ UCHAR Flags,
    _In_ UCHAR Sequence,
    _In_ ULONG Received,
    _In_ ULONG Remaining)
{
    UCHAR Payload[GIP_ACK_PAYLOAD] = {0};

    Payload[1] = Command;
    Payload[2] = Flags & (GIP_FLAG_SYSTEM | GIP_FLAG_CLIENT_MASK);
    RtlCopyMemory(&Payload[3], &Received, sizeof(Received));
    Payload[7] = (UCHAR)Remaining;
    Payload[8] = (UCHAR)(Remaining >> 8);

    GipQueueMessage(Outbox,
                    GIP_CMD_ACK,
                    GIP_FLAG_SYSTEM | (Flags & GIP_FLAG_CLIENT_MASK),
                    Sequence,
                    Payload,
                    sizeof(Payload));
}

static
VOID
NTAPI
GipQueueSetState(
    _In_ PGIP_BUS Bus,
    _Inout_ PGIP_OUTBOX Outbox,
    _In_ UCHAR Client,
    _In_ UCHAR State)
{
    GipQueueMessage(Outbox,
                    GIP_CMD_SET_STATE,
                    GIP_FLAG_SYSTEM | Client,
                    GipNextSequence(&Bus->SystemSequence),
                    &State,
                    sizeof(State));
}

static
VOID
NTAPI
GipDropAssembly(
    _Inout_ PGIP_CLIENT Client)
{
    if (Client->Assembly != NULL)
        ExFreePoolWithTag(Client->Assembly, GIP_POOL_TAG);

    Client->Assembly = NULL;
    Client->AssemblyTotal = 0;
    Client->AssemblyReceived = 0;
}

/**
 * @brief
 * Ends a client: the HID child goes away and everything learned is forgotten.
 */
static
VOID
NTAPI
GipRetireClient(
    _In_ PGIP_BUS Bus,
    _Inout_ PGIP_EFFECTS Effects,
    _In_ UCHAR Index)
{
    PGIP_CLIENT Client = &Bus->Clients[Index];

    GipDropAssembly(Client);

    if (Client->HidIndicated)
    {
        Effects->Withdraw |= (USHORT)(1 << Index);
        Client->HidIndicated = FALSE;
    }

    Client->State = GipClientGone;
    Client->RemoveRequested = FALSE;
    Client->RumblePending = FALSE;
    Client->Metadata.Valid = FALSE;
}

/**
 * @brief
 * Forgets the whole device. Clients that were set up are told to power off.
 */
static
VOID
NTAPI
GipRetireDevice(
    _In_ PGIP_BUS Bus,
    _Inout_ PGIP_EFFECTS Effects,
    _In_ BOOLEAN PowerOff)
{
    UCHAR Index;

    for (Index = 0; Index < GIP_MAX_CLIENTS; Index++)
    {
        if (Bus->Clients[Index].State == GipClientIdle)
            continue;

        if (PowerOff && Bus->Clients[Index].State >= GipClientConfigure && Bus->Clients[Index].State != GipClientGone)
            GipQueueSetState(Bus, &Effects->Outbox, Index, GIP_STATE_OFF);

        GipRetireClient(Bus, Effects, Index);
        Bus->Clients[Index].State = GipClientIdle;
    }

    Bus->Known = FALSE;
}

VOID
NTAPI
GipResetBus(
    _In_ PGIP_BUS Bus)
{
    GIP_EFFECTS Effects;
    KIRQL Irql;
    UCHAR Index;

    RtlZeroMemory(&Effects, sizeof(Effects));

    KeAcquireSpinLock(&Bus->Lock, &Irql);
    GipRetireDevice(Bus, &Effects, FALSE);
    KeReleaseSpinLock(&Bus->Lock, Irql);

    for (Index = 0; Index < GIP_MAX_CLIENTS; Index++)
    {
        if (Effects.Withdraw & (1 << Index))
            GipHidWithdraw(Bus, Index);
    }
}

static
VOID
NTAPI
GipHandleHello(
    _In_ PGIP_BUS Bus,
    _In_ UCHAR Index,
    _In_reads_bytes_(Length) const UCHAR *Payload,
    _In_ ULONG Length)
{
    PGIP_CLIENT Client = &Bus->Clients[Index];
    struct _GIP_HID *Hid;

    if (Length < GIP_HELLO_SIZE)
        return;

    if (Client->State != GipClientIdle && Client->State != GipClientGone)
        return;

    if (Index == 0)
    {
        RtlCopyMemory(&Bus->DeviceId, Payload, sizeof(Bus->DeviceId));
        Bus->Transport = (Length > 40) ? Payload[40] : 1;
        Bus->Known = TRUE;
    }

    /* The HID child of an earlier life may still be on its way out */
    Hid = Client->Hid;
    RtlZeroMemory(Client, sizeof(*Client));
    Client->Hid = Hid;
    Client->VendorId = (USHORT)(Payload[8] | (Payload[9] << 8));
    Client->ProductId = (USHORT)(Payload[10] | (Payload[11] << 8));
    Client->FirmwareMajor = (USHORT)(Payload[12] | (Payload[13] << 8));
    Client->FirmwareMinor = (USHORT)(Payload[14] | (Payload[15] << 8));
    Client->FirmwareBuild = (USHORT)(Payload[16] | (Payload[17] << 8));
    Client->FirmwareRevision = (USHORT)(Payload[18] | (Payload[19] << 8));
    Client->Sequence = 1;
    Client->State = GipClientArrived;

    DPRINT1("Client %u arrived, %04x:%04x firmware %u.%u.%u\n",
            Index, Client->VendorId, Client->ProductId,
            Client->FirmwareMajor, Client->FirmwareMinor, Client->FirmwareBuild);
}

/**
 * @brief
 * The metadata must cover the firmware the hello reported, unless the hello carried
 * no version at all.
 */
static
BOOLEAN
NTAPI
GipMetadataMatches(
    _In_ PGIP_CLIENT Client,
    _In_ PGIP_METADATA Metadata)
{
    UCHAR Index;

    if (Metadata->Virtual)
        return FALSE;

    if (Client->FirmwareMajor == 0 && Client->FirmwareMinor == 0 &&
        Client->FirmwareBuild == 0 && Client->FirmwareRevision == 0)
    {
        return TRUE;
    }

    for (Index = 0; Index < Metadata->FirmwareCount; Index++)
    {
        if (Metadata->Firmware[Index][0] == Client->FirmwareMajor &&
            Metadata->Firmware[Index][1] == Client->FirmwareMinor)
        {
            return TRUE;
        }
    }

    return FALSE;
}

static
VOID
NTAPI
GipHandleMetadata(
    _In_ PGIP_BUS Bus,
    _In_ UCHAR Index,
    _In_reads_bytes_(Length) const UCHAR *Payload,
    _In_ ULONG Length)
{
    PGIP_CLIENT Client = &Bus->Clients[Index];

    if (Client->State != GipClientArrived)
        return;

    if (!GipParseMetadata(Payload, Length, &Client->Metadata))
    {
        DPRINT1("Client %u sent metadata that does not parse\n", Index);
        return;
    }

    if (!GipMetadataMatches(Client, &Client->Metadata))
    {
        DPRINT1("Client %u metadata does not match its firmware\n", Index);
        Client->Metadata.Valid = FALSE;
        return;
    }

    Client->State = GipClientConfigure;
}

static
VOID
NTAPI
GipHandleStatus(
    _In_ PGIP_BUS Bus,
    _Inout_ PGIP_EFFECTS Effects,
    _In_ UCHAR Index,
    _In_reads_bytes_(Length) const UCHAR *Payload,
    _In_ ULONG Length)
{
    PGIP_CLIENT Client = &Bus->Clients[Index];

    if (Length < 4)
        return;

    if ((Payload[0] & GIP_STATUS_POWERED) != 0)
    {
        Client->Status = Payload[0];
        return;
    }

    /* Powered off: answer with power off right away, the transport may be waiting */
    DPRINT1("Client %u reports power off\n", Index);

    if (Index == 0)
    {
        GipRetireDevice(Bus, Effects, TRUE);
        return;
    }

    if (Client->State >= GipClientConfigure && Client->State != GipClientGone)
        GipQueueSetState(Bus, &Effects->Outbox, Index, GIP_STATE_OFF);

    GipRetireClient(Bus, Effects, Index);
}

/**
 * @brief
 * Collects one chunk of a chunked message. Returns TRUE once the whole message is
 * in Client->Assembly. Received and Remaining are what the acknowledgement reports.
 */
static
BOOLEAN
NTAPI
GipCollectChunk(
    _Inout_ PGIP_CLIENT Client,
    _In_ UCHAR Command,
    _In_ UCHAR Flags,
    _In_reads_bytes_(Length) const UCHAR *Payload,
    _In_ ULONG Length,
    _In_ ULONG Extra,
    _Out_ PULONG Received,
    _Out_ PULONG Remaining)
{
    ULONG Offset;

    *Received = 0;
    *Remaining = 0;

    if (Flags & GIP_FLAG_CHUNK_START)
    {
        GipDropAssembly(Client);

        if (Extra == 0 || Extra > GIP_MAX_ASSEMBLY)
            return FALSE;

        Client->Assembly = ExAllocatePoolZero(NonPagedPoolNx, Extra, GIP_POOL_TAG);
        if (Client->Assembly == NULL)
            return FALSE;

        Client->AssemblyTotal = Extra;
        Client->AssemblyCommand = Command;
        Client->AssemblyFlags = Flags;
        Offset = 0;
    }
    else
    {
        Offset = Extra;
    }

    if (Client->Assembly == NULL || Client->AssemblyCommand != Command)
    {
        /* A closing chunk after the message was already handed on */
        *Received = Offset;
        return FALSE;
    }

    if (Offset > Client->AssemblyTotal || Length > Client->AssemblyTotal - Offset)
    {
        GipDropAssembly(Client);
        return FALSE;
    }

    RtlCopyMemory(Client->Assembly + Offset, Payload, Length);
    if (Offset + Length > Client->AssemblyReceived)
        Client->AssemblyReceived = Offset + Length;

    *Received = Client->AssemblyReceived;
    *Remaining = Client->AssemblyTotal - Client->AssemblyReceived;

    return (Client->AssemblyReceived == Client->AssemblyTotal);
}

/**
 * @brief
 * Acts on one complete message, already acknowledged if it asked for it.
 */
static
VOID
NTAPI
GipDispatchMessage(
    _In_ PGIP_BUS Bus,
    _Inout_ PGIP_EFFECTS Effects,
    _In_ UCHAR Command,
    _In_ UCHAR Flags,
    _In_reads_bytes_(Length) const UCHAR *Payload,
    _In_ ULONG Length)
{
    UCHAR Index = Flags & GIP_FLAG_CLIENT_MASK;
    PGIP_CLIENT Client = &Bus->Clients[Index];

    if (Flags & GIP_FLAG_SYSTEM)
    {
        switch (Command)
        {
            case GIP_CMD_HELLO:
                GipHandleHello(Bus, Index, Payload, Length);
                return;

            case GIP_CMD_STATUS:
                GipHandleStatus(Bus, Effects, Index, Payload, Length);
                return;

            case GIP_CMD_METADATA:
                GipHandleMetadata(Bus, Index, Payload, Length);
                return;

            case GIP_CMD_KEY:
                if (GipTranslateInput(Client, Command, Flags, Payload, Length))
                    Effects->Reports |= (USHORT)(1 << Index);
                return;

            default:
                return;
        }
    }

    if (Command != GIP_CMD_INPUT || !Client->Metadata.Valid || !Client->Metadata.InputDeclared)
        return;

    if (GipTranslateInput(Client, Command, Flags, Payload, Length))
        Effects->Reports |= (USHORT)(1 << Index);
}

static
VOID
NTAPI
GipProcessMessage(
    _In_ PGIP_BUS Bus,
    _Inout_ PGIP_EFFECTS Effects,
    _In_reads_bytes_(Header + PayloadLength) const UCHAR *Message,
    _In_ ULONG Header,
    _In_ ULONG PayloadLength,
    _In_ ULONG Extra)
{
    UCHAR Command = Message[0];
    UCHAR Flags = Message[1];
    UCHAR Sequence = Message[2];
    PGIP_CLIENT Client = &Bus->Clients[Flags & GIP_FLAG_CLIENT_MASK];
    const UCHAR *Payload = Message + Header;
    ULONG Received = PayloadLength;
    ULONG Remaining = 0;
    BOOLEAN Complete = TRUE;

    /* Nothing counts until client 0 introduced the device */
    if (!Bus->Known &&
        (Command != GIP_CMD_HELLO ||
         (Flags & (GIP_FLAG_SYSTEM | GIP_FLAG_CLIENT_MASK)) != GIP_FLAG_SYSTEM ||
         PayloadLength < GIP_HELLO_SIZE))
    {
        return;
    }

    if (Flags & GIP_FLAG_CHUNKED)
    {
        Complete = GipCollectChunk(Client, Command, Flags, Payload, PayloadLength, Extra, &Received, &Remaining);
    }

    if ((Flags & GIP_FLAG_NEED_ACK) && !(Command == GIP_CMD_ACK && (Flags & GIP_FLAG_SYSTEM)))
        GipQueueAck(&Effects->Outbox, Command, Flags, Sequence, Received, Remaining);

    if (!Complete)
        return;

    if (Flags & GIP_FLAG_CHUNKED)
    {
        GipDispatchMessage(Bus, Effects, Command, Flags & ~(GIP_FLAG_CHUNKED | GIP_FLAG_CHUNK_START),
                           Client->Assembly, Client->AssemblyTotal);
        GipDropAssembly(Client);
        return;
    }

    GipDispatchMessage(Bus, Effects, Command, Flags, Payload, PayloadLength);
}

static
VOID
NTAPI
GipApplyEffects(
    _In_ PGIP_BUS Bus,
    _In_ PGIP_EFFECTS Effects)
{
    UCHAR Index;

    GipFlushOutbox(Bus, &Effects->Outbox);

    for (Index = 0; Index < GIP_MAX_CLIENTS; Index++)
    {
        if (Effects->Withdraw & (1 << Index))
            GipHidWithdraw(Bus, Index);

        if (Effects->Announce & (1 << Index))
            GipHidAnnounce(Bus, Index);

        if (Effects->Reports & (1 << Index))
            GipHidPostReport(Bus, Index);
    }
}

/**
 * @brief
 * Handles one receive buffer from the transport: the link header, then any number
 * of messages back to back.
 */
VOID
NTAPI
GipProcessPacket(
    _In_ PGIP_BUS Bus,
    _In_reads_bytes_(Length) const UCHAR *Packet,
    _In_ SIZE_T Length)
{
    GIP_EFFECTS Effects;
    ULONG PayloadLength;
    ULONG Header;
    ULONG Extra;
    SIZE_T Offset;
    KIRQL Irql;

    if (Length <= GIP_LINK_HEADER)
        return;

    RtlZeroMemory(&Effects, sizeof(Effects));

    KeAcquireSpinLock(&Bus->Lock, &Irql);

    for (Offset = GIP_LINK_HEADER; Offset < Length; Offset += Header + PayloadLength)
    {
        Header = GipParseHeader(Packet + Offset, Length - Offset, &PayloadLength, &Extra);
        if (Header == 0)
            break;

        GipProcessMessage(Bus, &Effects, Packet + Offset, Header, PayloadLength, Extra);
    }

    KeReleaseSpinLock(&Bus->Lock, Irql);

    GipApplyEffects(Bus, &Effects);
}

static
VOID
NTAPI
GipQueueRumble(
    _In_ PGIP_CLIENT Client,
    _Inout_ PGIP_OUTBOX Outbox,
    _In_ UCHAR Index,
    _In_ ULONGLONG Now)
{
    GipQueueMessage(Outbox, GIP_CMD_RUMBLE, Index, GipNextSequence(&Client->Sequence),
                    Client->Rumble, sizeof(Client->Rumble));
    Client->RumblePending = FALSE;
    Client->LastRumble = Now;
}

/**
 * @brief
 * Takes one step for one client. Returns TRUE if something was sent, which uses
 * up this tick for the whole device.
 */
static
BOOLEAN
NTAPI
GipStepClient(
    _In_ PGIP_BUS Bus,
    _Inout_ PGIP_EFFECTS Effects,
    _In_ UCHAR Index,
    _In_ ULONGLONG Now)
{
    PGIP_CLIENT Client = &Bus->Clients[Index];
    UCHAR Led[3] = { 0, GIP_LED_PATTERN_ON, GIP_LED_INTENSITY };
    UCHAR Security[2] = { 1, 0 };

    switch (Client->State)
    {
        case GipClientArrived:
            if (Client->LastRequest != 0 && Now - Client->LastRequest < GIP_METADATA_RETRY_MS)
                return FALSE;

            if (Client->Tries >= GIP_METADATA_TRIES)
            {
                DPRINT1("Client %u never sent metadata\n", Index);
                GipRetireClient(Bus, Effects, Index);
                return FALSE;
            }

            Client->Tries += 1;
            Client->LastRequest = Now;
            GipQueueMessage(&Effects->Outbox, GIP_CMD_METADATA, GIP_FLAG_SYSTEM | Index,
                            GipNextSequence(&Bus->SystemSequence), NULL, 0);
            return TRUE;

        case GipClientConfigure:
            GipQueueSetState(Bus, &Effects->Outbox, Index, GIP_STATE_ON);

            if (Index != 0)
            {
                Client->State = GipClientReady;
                return TRUE;
            }

            GipQueueMessage(&Effects->Outbox, GIP_CMD_LED, GIP_FLAG_SYSTEM,
                            GipNextSequence(&Bus->SystemSequence), Led, sizeof(Led));
            Client->State = GipClientAuthenticate;
            return TRUE;

        case GipClientAuthenticate:
            /* Device authentication needs devauthe; only opted out devices get the go ahead */
            if (Client->Metadata.OptOut)
            {
                GipQueueMessage(&Effects->Outbox, GIP_CMD_SECURITY, GIP_FLAG_SYSTEM,
                                GipNextSequence(&Bus->SecuritySequence), Security, sizeof(Security));
            }
            else
            {
                DPRINT1("Client %u needs device authentication, continuing without it\n", Index);
            }

            Client->State = GipClientReady;
            return Client->Metadata.OptOut;

        case GipClientReady:
            if (Client->Metadata.HidLength >= 9 && !Client->HidIndicated)
            {
                Client->HidIndicated = TRUE;
                Effects->Announce |= (USHORT)(1 << Index);
            }

            Client->State = GipClientRunning;
            return FALSE;

        case GipClientRunning:
            if (!Client->RumblePending || Now - Client->LastRumble < GIP_RUMBLE_GAP_MS)
                return FALSE;

            GipQueueRumble(Client, &Effects->Outbox, Index, Now);
            return TRUE;

        default:
            return FALSE;
    }
}

/**
 * @brief
 * Periodic pass over the clients of the device, one sending step at most.
 */
VOID
NTAPI
GipProcessDevice(
    _In_ PGIP_BUS Bus)
{
    GIP_EFFECTS Effects;
    ULONGLONG Now = GipNow();
    KIRQL Irql;
    UCHAR Index;

    RtlZeroMemory(&Effects, sizeof(Effects));

    KeAcquireSpinLock(&Bus->Lock, &Irql);

    if (Bus->Known && Now - Bus->LastAction > GIP_ACTION_GAP_MS)
    {
        for (Index = 0; Index < GIP_MAX_CLIENTS; Index++)
        {
            if (GipStepClient(Bus, &Effects, Index, Now))
            {
                Bus->LastAction = Now;
                break;
            }
        }
    }

    KeReleaseSpinLock(&Bus->Lock, Irql);

    GipApplyEffects(Bus, &Effects);
}

/**
 * @brief
 * Sends an output report from the HID child. Gamepads turn it into a rumble command,
 * paced to one every 10 ms with the newest one waiting; anything else gets it as a
 * HID message.
 */
NTSTATUS
NTAPI
GipSendOutputReport(
    _In_ PGIP_BUS Bus,
    _In_ UCHAR Index,
    _In_reads_bytes_(Length) const UCHAR *Report,
    _In_ ULONG Length)
{
    GIP_OUTBOX Outbox;
    PGIP_CLIENT Client;
    ULONGLONG Now = GipNow();
    KIRQL Irql;

    if (Index >= GIP_MAX_CLIENTS || Report == NULL || Length == 0)
        return STATUS_INVALID_PARAMETER;

    Outbox.Count = 0;
    Client = &Bus->Clients[Index];

    KeAcquireSpinLock(&Bus->Lock, &Irql);

    if (!Client->Metadata.Valid || Client->Metadata.HidLength < 9)
    {
        KeReleaseSpinLock(&Bus->Lock, Irql);
        return STATUS_INVALID_PARAMETER;
    }

    if (!Client->Metadata.Gamepad)
    {
        GipQueueMessage(&Outbox, GIP_CMD_HID, GIP_FLAG_SYSTEM | Index,
                        GipNextSequence(&Bus->SystemSequence), Report, min(Length, GIP_MAX_MESSAGE - 8));
    }
    else
    {
        if (Length < GIP_OUTPUT_REPORT)
        {
            KeReleaseSpinLock(&Bus->Lock, Irql);
            return STATUS_INVALID_PARAMETER;
        }

        Client->Rumble[0] = 0;
        Client->Rumble[1] = GIP_RUMBLE_MOTORS;
        RtlCopyMemory(&Client->Rumble[2], &Report[1], GIP_OUTPUT_REPORT - 1);
        Client->RumblePending = TRUE;

        if (Now - Client->LastRumble >= GIP_RUMBLE_GAP_MS)
            GipQueueRumble(Client, &Outbox, Index, Now);
    }

    KeReleaseSpinLock(&Bus->Lock, Irql);

    GipFlushOutbox(Bus, &Outbox);
    return STATUS_SUCCESS;
}
