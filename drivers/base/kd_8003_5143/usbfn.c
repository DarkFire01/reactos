/*
 * PROJECT:     ReactOS Qualcomm KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     USB function presenting an Ethernet link to the host, as EEM or as a raw bulk pipe
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kd5143.h"

/* Packet handle bits: the transfer, then which of its packets */
#define HANDLE_INDEX(Handle)            ((Handle) & 0xFFFF)
#define HANDLE_PACKET(Handle)           (((Handle) & ~HANDLE_FLAGS) >> 16)
#define HANDLE_MAKE(Index, Packet)      ((Index) | ((ULONG)(Packet) << 16))

/* The handle of a received packet put back together from two transfers */
#define HANDLE_REASSEMBLED              KD5143_BUFFER_COUNT

/* First buffers of each pool, the control endpoint keeps buffer 0 */
#define FIRST_TX_BUFFER                 1
#define FIRST_RX_BUFFER                 (FIRST_TX_BUFFER + KD5143_TX_BUFFERS)

/* Bugcheck raised on a handle the transport never handed out */
#define KD5143_BAD_HANDLE_BUGCHECK      0xEA

/* EEM framing: a big endian header, and a CRC field that may hold a sentinel instead */
#define EEM_COMMAND                     0x8000
#define EEM_CRC_PRESENT                 0x4000
#define EEM_LENGTH_MASK                 0x07FF
#define EEM_COMMAND_CODE_MASK           0x3800
#define EEM_HEADER_BYTES                2
#define EEM_CRC_BYTES                   4
#define EEM_OVERHEAD                    (EEM_HEADER_BYTES + EEM_CRC_BYTES)
#define EEM_SENTINEL                    0xEFBEADDE
#define EEM_REASSEMBLY_BYTES            (EEM_LENGTH_MASK + EEM_HEADER_BYTES)

/* SET_CONTROL_LINE_STATE value that turns the raw bulk function into EEM */
#define VIRTETH_SWITCH_TO_EEM           0xEEEE

/* Vendor request that fetches the Microsoft OS descriptors */
#define MS_OS_VENDOR_CODE               0x21
#define MS_OS_COMPAT_ID                 4
#define MS_OS_EXTENDED_PROPERTIES       5

/* How long the host gets to attach and then to connect, in microseconds */
#define ATTACH_TIMEOUT_US               3000000
#define ATTACH_TIMEOUT_INTEL_US         10000000

/* How long a control transfer stage may take */
#define CONTROL_TIMEOUT_US              1000000
#define CONTROL_STEP_US                 100

/* Bounce slots hold one frame each */
#define BOUNCE_SLOT_BYTES               2004

/* How long shutdown lets queued frames drain */
#define SHUTDOWN_DRAIN_US               500000

typedef enum _TRANSFER_STATE
{
    TransferFree,
    TransferQueued,
    TransferBusy,
    TransferDone
} TRANSFER_STATE;

typedef struct _USBFN_TRANSFER
{
    PUCHAR Buffer;
    ULONG Length;
    TRANSFER_STATE State;
    ULONG Submissions;
    ULONG Next;

    /* Packets handed to kdnet out of this transfer, and the transfer's own hold on it */
    ULONG References;
    ULONG PacketIndex;
    PUCHAR Packet[KD5143_PACKETS_PER_BUFFER];
    ULONG PacketLength[KD5143_PACKETS_PER_BUFFER];
} USBFN_TRANSFER, *PUSBFN_TRANSFER;

typedef struct _USBFN_FIFO
{
    ULONG Head;
    ULONG Tail;
} USBFN_FIFO;

typedef struct _USBFN_BOUNCE_SLOT
{
    ULONG Handle;
    ULONG Flags;
    UCHAR Data[BOUNCE_SLOT_BYTES];
} USBFN_BOUNCE_SLOT;

typedef struct _USBFN_BOUNCE_RING
{
    USBFN_BOUNCE_SLOT Slots[KD5143_BUFFER_COUNT];
    ULONG Head;
    ULONG Tail;
} USBFN_BOUNCE_RING;

typedef struct _USBFN
{
    PKDNET_SHARED_DATA KdNet;
    PKD5143_DMA Dma;

    BOOLEAN Initialized;
    BOOLEAN Started;
    BOOLEAN Attached;
    BOOLEAN Configured;
    BOOLEAN Connected;
    BOOLEAN Eem;
    BOOLEAN ForcedEem;
    BOOLEAN Bounce;
    BOOLEAN RestartRequested;
    BOOLEAN LinkDown;
    BOOLEAN LinkUp;

#ifdef KD5143_PCH
    /* The last send was part of a SuperSpeed EEM burst, cleared by any IN transfer */
    BOOLEAN Burst;
#endif

    ULONG BusSpeed;
    UCHAR Configuration;
    USHORT DeviceStatus;
    UCHAR LineCoding[8];
    UCHAR Mac[MAC_ADDRESS_SIZE];

    ULONG AttachTimeout;
    ULONG ConnectTimeout;

    /* A SETUP that arrived while a control transfer was waiting */
    BOOLEAN SetupStashed;
    UCHAR StashedSetup[8];

    /* Control endpoint transfer in progress */
    BOOLEAN Ep0Busy;
    ULONG Ep0Length;

    USBFN_TRANSFER Transfers[KD5143_BUFFER_COUNT];
    USBFN_FIFO TxFree;
    USBFN_FIFO RxDone;
    ULONG TxInFlight;
    LONG OpenTx;

    /* EEM receive parsing */
    LONG CurrentRx;
    ULONG RxOffset;
    BOOLEAN ReassemblyReady;
    ULONG ReassemblyLength;
    UCHAR Reassembly[EEM_REASSEMBLY_BYTES];
} USBFN, *PUSBFN;

static USBFN UsbFn;

/* What the boot options asked for, restored whenever the function starts over */
static BOOLEAN UsbFnEemOption = TRUE;
static BOOLEAN UsbFnForcedEemOption = FALSE;

static USBFN_BOUNCE_RING UsbFnTxBounce;
static USBFN_BOUNCE_RING UsbFnRxBounce;

#ifdef KD5143_SOC_POWER
static PCSTR UsbFnSocName;
#endif

/* DESCRIPTORS ****************************************************************/

/* The raw bulk function, which the Windows kdnet host driver binds through WinUSB */
static const UCHAR VirtEthDevice[18] =
{
    18, 1, 0x00, 0x02, 0x00, 0x00, 0x00, 64,
    0x5E, 0x04, 0x44, 0x06, 0x00, 0x01, 1, 2, 3, 1
};

static UCHAR VirtEthConfiguration[32] =
{
    9, 2, 32, 0, 1, 1, 0, 0xC0, 50,
    9, 4, 0, 0, 2, 0xFF, 0xFF, 0xFF, 0,
    7, 5, 0x01, 2, 0x00, 0x02, 0,
    7, 5, 0x81, 2, 0x00, 0x02, 0
};

/* CDC EEM at full and high speed */
static const UCHAR EemDevice[18] =
{
    18, 1, 0x00, 0x02, 0x00, 0x00, 0x00, 64,
    0x5E, 0x04, 0x4D, 0x06, 0x00, 0x01, 1, 2, 3, 1
};

static UCHAR EemConfiguration[32] =
{
    9, 2, 32, 0, 1, 1, 0, 0xC0, 50,
    9, 4, 0, 0, 2, 0x02, 0x0C, 0x07, 0,
    7, 5, 0x01, 2, 0x00, 0x02, 0,
    7, 5, 0x81, 2, 0x00, 0x02, 0
};

/* CDC EEM at SuperSpeed, with endpoint companions */
static const UCHAR EemSuperDevice[18] =
{
    18, 1, 0x00, 0x03, 0x00, 0x00, 0x00, 64,
    0x5E, 0x04, 0x5F, 0x06, 0x00, 0x01, 1, 2, 3, 1
};

static UCHAR EemSuperConfiguration[44] =
{
    9, 2, 44, 0, 1, 1, 0, 0xC0, 100,
    9, 4, 0, 0, 2, 0x02, 0x0C, 0x07, 0,
    7, 5, 0x01, 2, 0x00, 0x04, 0,
    6, 0x30, 15, 0, 0, 0,
    7, 5, 0x81, 2, 0x00, 0x04, 0,
    6, 0x30, 4, 0, 0, 0
};

static const UCHAR BosDescriptor[22] =
{
    5, 15, 22, 0, 2,
    7, 16, 2, 0x02, 0x00, 0x00, 0x00,
    10, 16, 3, 0x00, 0x0C, 0x00, 0x02, 0x0A, 0xFF, 0x07
};

static const UCHAR LanguageString[4] = { 4, 3, 0x09, 0x04 };

static const UCHAR ManufacturerString[20] =
{
    20, 3, 'M', 0, 'i', 0, 'c', 0, 'r', 0, 'o', 0, 's', 0, 'o', 0, 'f', 0, 't', 0
};

static const UCHAR VirtEthProductString[28] =
{
    28, 3, 'K', 0, 'd', 0, 'N', 0, 'e', 0, 't', 0, ' ', 0,
    'V', 0, 'i', 0, 'r', 0, 't', 0, 'E', 0, 't', 0, 'h', 0
};

static const UCHAR EemProductString[20] =
{
    20, 3, 'K', 0, 'd', 0, 'N', 0, 'e', 0, 't', 0, ' ', 0, 'E', 0, 'E', 0, 'M', 0
};

static const UCHAR MsOsString[18] =
{
    18, 3, 'M', 0, 'S', 0, 'F', 0, 'T', 0, '1', 0, '0', 0, '0', 0, MS_OS_VENDOR_CODE, 0
};

static const UCHAR MsCompatId[40] =
{
    40, 0, 0, 0, 0x00, 0x01, 4, 0, 1, 0, 0, 0, 0, 0, 0, 0,
    0, 1, 'W', 'I', 'N', 'U', 'S', 'B', 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0
};

#define GUID_PROPERTY_NAME \
    'D', 0, 'e', 0, 'v', 0, 'i', 0, 'c', 0, 'e', 0, 'I', 0, 'n', 0, 't', 0, 'e', 0, 'r', 0, \
    'f', 0, 'a', 0, 'c', 0, 'e', 0, 'G', 0, 'U', 0, 'I', 0, 'D', 0, 0, 0

#define GUID_PROPERTY_VALUE \
    '{', 0, '6', 0, '2', 0, '7', 0, 'f', 0, 'a', 0, 'b', 0, '5', 0, '1', 0, '-', 0, \
    '6', 0, 'd', 0, 'e', 0, 'f', 0, '-', 0, '4', 0, '6', 0, 'c', 0, 'c', 0, '-', 0, \
    '9', 0, '3', 0, '3', 0, '1', 0, '-', 0, 'c', 0, '4', 0, '3', 0, '0', 0, 'b', 0, \
    'a', 0, '8', 0, 'd', 0, '9', 0, '9', 0, '0', 0, '5', 0, '}', 0, 0, 0

/* The interface GUID the host's kdnet driver looks for */
static const UCHAR MsExtendedProperties[142] =
{
    142, 0, 0, 0, 0x00, 0x01, 5, 0, 1, 0,
    132, 0, 0, 0, 1, 0, 0, 0, 40, 0,
    GUID_PROPERTY_NAME,
    78, 0, 0, 0,
    GUID_PROPERTY_VALUE
};

C_ASSERT(sizeof(MsExtendedProperties) == 142);

/* The descriptors served right now */
static const UCHAR *UsbFnDevice = VirtEthDevice;
static PUCHAR UsbFnConfiguration = VirtEthConfiguration;
static const UCHAR *UsbFnProduct = VirtEthProductString;

/* HELPERS ********************************************************************/

VOID
NTAPI
Kd5143CopyMemory(
    _Out_writes_bytes_(Length) PVOID Destination,
    _In_reads_bytes_(Length) const VOID *Source,
    _In_ ULONG Length)
{
    volatile UCHAR *To = Destination;
    const volatile UCHAR *From = Source;
    ULONG i;

    for (i = 0; i < Length; i++)
        To[i] = From[i];
}

VOID
NTAPI
Kd5143ZeroMemory(
    _Out_writes_bytes_(Length) PVOID Destination,
    _In_ ULONG Length)
{
    volatile UCHAR *To = Destination;
    ULONG i;

    for (i = 0; i < Length; i++)
        To[i] = 0;
}

#ifndef KD5143_PCH
static
CHAR
UsbFnUpper(
    _In_ CHAR Character)
{
    if (Character >= 'a' && Character <= 'z')
        return (CHAR)(Character - 'a' + 'A');

    return Character;
}
#endif

PCSTR
NTAPI
Kd5143FindOption(
    _In_opt_ PCSTR Options,
    _In_ PCSTR Name)
{
    PCSTR Current;
    ULONG i;

    if (Options == NULL)
        return NULL;

    for (Current = Options; *Current != ANSI_NULL; Current++)
    {
#ifdef KD5143_PCH
        /* The PCH build matches the case exactly */
        for (i = 0; Name[i] != ANSI_NULL && Current[i] == Name[i]; i++)
            ;
#else
        for (i = 0; Name[i] != ANSI_NULL && UsbFnUpper(Current[i]) == Name[i]; i++)
            ;
#endif

        if (Name[i] == ANSI_NULL)
            return Current + i;
    }

    return NULL;
}

/* An option name counts only when a separator or the end follows it */
static
BOOLEAN
UsbFnHasWord(
    _In_opt_ PCSTR Options,
    _In_ PCSTR Name)
{
    PCSTR Rest = Kd5143FindOption(Options, Name);

    if (Rest == NULL)
        return FALSE;

    return *Rest == ANSI_NULL || *Rest == ' ' || *Rest == ',';
}

static
ULONG
UsbFnCrc32(
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    ULONG Crc = 0xFFFFFFFF;
    ULONG i, Bit;

    for (i = 0; i < Length; i++)
    {
        Crc ^= Data[i];
        for (Bit = 0; Bit < 8; Bit++)
            Crc = (Crc >> 1) ^ ((Crc & 1) ? 0xEDB88320 : 0);
    }

    return ~Crc;
}

/* FIFO of transfers, linked through the transfers themselves */
static
VOID
UsbFnPush(
    _Inout_ USBFN_FIFO *Fifo,
    _In_ ULONG Index)
{
    UsbFn.Transfers[Index].Next = MAXULONG;
    if (Fifo->Tail == MAXULONG)
        Fifo->Head = Index;
    else
        UsbFn.Transfers[Fifo->Tail].Next = Index;

    Fifo->Tail = Index;
}

static
ULONG
UsbFnPop(
    _Inout_ USBFN_FIFO *Fifo)
{
    ULONG Index = Fifo->Head;

    if (Index == MAXULONG)
        return MAXULONG;

    Fifo->Head = UsbFn.Transfers[Index].Next;
    if (Fifo->Head == MAXULONG)
        Fifo->Tail = MAXULONG;

    UsbFn.Transfers[Index].Next = MAXULONG;
    return Index;
}

static
VOID
UsbFnResetFifo(
    _Out_ USBFN_FIFO *Fifo)
{
    Fifo->Head = MAXULONG;
    Fifo->Tail = MAXULONG;
}

static
LONG
UsbFnBufferIndex(
    _In_opt_ PUCHAR Buffer)
{
    ULONG i;

    for (i = 0; i < KD5143_BUFFER_COUNT; i++)
    {
        if (UsbFn.Transfers[i].Buffer == Buffer)
            return (LONG)i;
    }

    return -1;
}

#ifdef KD5143_PCH
/*
 * The controller window is kept right after the DMA block, as Windows keeps its
 * controller state there. Finding it cleared means the context was lost to hibernation.
 */
static
PVOID *
UsbFnControllerMark(VOID)
{
    return (PVOID *)(UsbFn.Dma + 1);
}
#endif

/* DESCRIPTOR SELECTION *******************************************************/

static
ULONG
UsbFnConfigurationLength(VOID)
{
    return UsbFnConfiguration[2] | (UsbFnConfiguration[3] << 8);
}

/**
 * @brief Picks the device and configuration descriptors for a bus speed and function.
 *
 * Below SuperSpeed both functions have descriptors, at SuperSpeed only EEM does.
 */
static
VOID
UsbFnSelectDescriptors(
    _In_ ULONG BusSpeed)
{
    if (BusSpeed >= KD5143_SPEED_LOW && BusSpeed <= KD5143_SPEED_HIGH)
    {
        UsbFnDevice = UsbFn.Eem ? EemDevice : VirtEthDevice;
        UsbFnConfiguration = UsbFn.Eem ? EemConfiguration : VirtEthConfiguration;
    }
    else if (BusSpeed == KD5143_SPEED_SUPER)
    {
        UsbFnDevice = EemSuperDevice;
        UsbFnConfiguration = EemSuperConfiguration;
    }
}

/* The bulk packet size goes into both endpoint descriptors */
static
VOID
UsbFnSetBulkPacketSize(
    _In_ ULONG BusSpeed)
{
    PUCHAR Config = UsbFnConfiguration;

    switch (BusSpeed)
    {
        case KD5143_SPEED_HIGH:
            Config[22] = 0x00;
            Config[23] = 0x02;
            Config[29] = 0x00;
            Config[30] = 0x02;
            break;

        case KD5143_SPEED_SUPER:
            Config[22] = 0x00;
            Config[23] = 0x04;
            Config[35] = 0x00;
            Config[36] = 0x04;
            break;

        default:
            Config[22] = 64;
            Config[23] = 0x00;
            Config[29] = 64;
            Config[30] = 0x00;
            break;
    }
}

/* TRANSFERS ******************************************************************/

static
VOID
UsbFnTransferRx(
    _In_ ULONG Index)
{
    PUSBFN_TRANSFER Transfer = &UsbFn.Transfers[Index];

    Transfer->State = TransferQueued;
    if (UsbFn.Connected && NT_SUCCESS(Kd5143UdcTransfer(1, FALSE, Transfer->Buffer, KD5143_BUFFER_BYTES)))
        Transfer->State = TransferBusy;
}

/**
 * @brief Sends a transfer's data, or drops it back to the free pool when no host is connected.
 */
static
VOID
UsbFnTransferTx(
    _In_ ULONG Index,
    _In_ ULONG Length)
{
    PUSBFN_TRANSFER Transfer = &UsbFn.Transfers[Index];

#ifdef KD5143_PCH
    UsbFn.Burst = FALSE;
#endif

    if (!UsbFn.Connected || !NT_SUCCESS(Kd5143UdcTransfer(1, TRUE, Transfer->Buffer, Length)))
    {
        if (Transfer->Submissions == 0)
        {
            Transfer->State = TransferFree;
            UsbFnPush(&UsbFn.TxFree, Index);
        }
        return;
    }

    Transfer->State = TransferBusy;
    Transfer->Submissions++;
    UsbFn.TxInFlight++;
}

/* A transfer that ends on a packet boundary needs a zero length packet after it */
static
VOID
UsbFnSendZeroLengthIfNeeded(
    _In_ ULONG Index,
    _In_ ULONG Length)
{
    USHORT PacketSize;

    if (Kd5143UdcSendsZeroLength())
        return;

    if (Length == 0 || UsbFn.BusSpeed == KD5143_SPEED_UNKNOWN || UsbFn.Transfers[Index].State != TransferBusy)
        return;

    PacketSize = Kd5143UdcMaxPacket(UsbFn.BusSpeed, 2);
    if (PacketSize != 0 && (Length & (PacketSize - 1)) == 0)
        UsbFnTransferTx(Index, 0);
}

static
VOID
UsbFnCompleteTx(
    _In_ ULONG Index)
{
    PUSBFN_TRANSFER Transfer = &UsbFn.Transfers[Index];

    if (UsbFn.TxInFlight != 0)
        UsbFn.TxInFlight--;

    if (Transfer->Submissions != 0)
        Transfer->Submissions--;

    if (Transfer->Submissions == 0 && Transfer->State == TransferBusy)
    {
        Transfer->State = TransferFree;
        UsbFnPush(&UsbFn.TxFree, Index);
    }
}

/* The MTU3 class revision sets the endpoints up once per configuration */
static
NTSTATUS
UsbFnEnableEndpoints(VOID)
{
#ifdef KD5143_MTU3
    if (UsbFn.Configured)
    {
        Kd5143Trace(KD5143_MODULE ": already configured\n");
        return STATUS_SUCCESS;
    }
#endif

    return Kd5143UdcConfigureEndpoints(UsbFnConfiguration, UsbFnConfigurationLength());
}

/**
 * @brief Enables the data endpoints and gives the controller every receive buffer.
 *
 * Transfers given to an endpoint before a reset are given again, the ring they were on is gone.
 */
static
NTSTATUS
UsbFnConfigure(VOID)
{
#ifdef KD5143_PCH
    PUSBFN_TRANSFER Transfer;
#endif
    ULONG Index;
    NTSTATUS Status;

    UsbFn.CurrentRx = -1;
    UsbFn.RxOffset = 0;
    UsbFn.ReassemblyReady = FALSE;
    UsbFn.ReassemblyLength = 0;
    UsbFn.OpenTx = -1;

    Status = UsbFnEnableEndpoints();
    if (!NT_SUCCESS(Status))
        return Status;

#ifdef KD5143_PCH
    /* The controller gets every transfer whether or not the host listens, the in flight count carries on */
    for (Index = FIRST_TX_BUFFER; Index < FIRST_RX_BUFFER; Index++)
    {
        Transfer = &UsbFn.Transfers[Index];
        if (Transfer->State != TransferBusy)
            continue;

        Status = Kd5143UdcTransfer(1, TRUE, Transfer->Buffer, Transfer->Length);
        if (!NT_SUCCESS(Status))
            return Status;

        Transfer->Submissions = 1;
        UsbFn.TxInFlight++;
    }

    for (Index = FIRST_RX_BUFFER; Index < KD5143_BUFFER_COUNT; Index++)
    {
        Transfer = &UsbFn.Transfers[Index];
        if (Transfer->State != TransferQueued && Transfer->State != TransferBusy)
            continue;

        Status = Kd5143UdcTransfer(1, FALSE, Transfer->Buffer, KD5143_BUFFER_BYTES);
        if (!NT_SUCCESS(Status))
            return Status;

        Transfer->State = TransferBusy;
    }
#else
    UsbFn.TxInFlight = 0;
    for (Index = FIRST_TX_BUFFER; Index < FIRST_RX_BUFFER; Index++)
    {
        if (UsbFn.Transfers[Index].State == TransferBusy)
        {
            UsbFn.Transfers[Index].Submissions = 0;
            UsbFnTransferTx(Index, UsbFn.Transfers[Index].Length);
        }
    }

    for (Index = FIRST_RX_BUFFER; Index < KD5143_BUFFER_COUNT; Index++)
    {
        if (UsbFn.Transfers[Index].State == TransferQueued || UsbFn.Transfers[Index].State == TransferBusy)
            UsbFnTransferRx(Index);
    }
#endif

    return STATUS_SUCCESS;
}

#ifndef KD5143_PCH
/* The host connecting hands the receive buffers queued while nobody listened to the controller */
static
VOID
UsbFnArmQueuedRx(VOID)
{
    ULONG Index;

    for (Index = FIRST_RX_BUFFER; Index < KD5143_BUFFER_COUNT; Index++)
    {
        if (UsbFn.Transfers[Index].State == TransferQueued)
            UsbFnTransferRx(Index);
    }
}
#endif

/* EVENTS *********************************************************************/

static
VOID
UsbFnSetupPacket(
    _In_reads_(8) const UCHAR *Setup);

/**
 * @brief Tells kdnet to start its network over when the host connects or the cable comes back.
 */
static
VOID
UsbFnCheckRestart(
    _In_ BOOLEAN WasConnected)
{
    if ((!WasConnected && UsbFn.Connected) || (UsbFn.LinkDown && UsbFn.LinkUp))
    {
        UsbFn.KdNet->RestartKdnet = 1;
        UsbFn.RestartRequested = TRUE;
        UsbFn.LinkDown = FALSE;
        UsbFn.LinkUp = FALSE;
        Kd5143Trace(KD5143_MODULE ": host connected, restarting the network\n");
    }

#ifndef KD5143_PCH
    if (!WasConnected && UsbFn.Connected)
        UsbFnArmQueuedRx();
#endif
}

/**
 * @brief Handles one controller event.
 *
 * @param[in] Nested
 * TRUE while a control transfer waits; a SETUP arriving then is kept for later.
 *
 * @param[out] Idle
 * TRUE when the controller had nothing to report.
 */
static
NTSTATUS
UsbFnEventHandler(
    _In_ BOOLEAN Nested,
    _Out_opt_ PBOOLEAN Idle)
{
    BOOLEAN WasConnected = UsbFn.Connected;
    KD5143_EVENT Event;
    UCHAR Setup[8];
    NTSTATUS Status;
    LONG Index;

    if (!Nested && UsbFn.SetupStashed)
    {
        Kd5143CopyMemory(Setup, UsbFn.StashedSetup, sizeof(Setup));
        UsbFn.SetupStashed = FALSE;
        UsbFnSetupPacket(Setup);
        if (Idle != NULL)
            *Idle = FALSE;
        return STATUS_SUCCESS;
    }

    Status = Kd5143UdcPoll(&Event);
    if (!NT_SUCCESS(Status))
        return Status;

    switch (Event.Type)
    {
        case Kd5143EventSetup:
            if (Nested)
            {
                Kd5143CopyMemory(UsbFn.StashedSetup, Event.Setup, sizeof(UsbFn.StashedSetup));
                UsbFn.SetupStashed = TRUE;
            }
            else
            {
                UsbFnSetupPacket(Event.Setup);
            }
            break;

        case Kd5143EventOutDone:
        case Kd5143EventInDone:
            if (Event.Endpoint == 0)
            {
                UsbFn.Ep0Busy = FALSE;
                UsbFn.Ep0Length = (Event.Status == 1) ? Event.Length : 0;
                break;
            }

            Index = UsbFnBufferIndex(Event.Buffer);
            if (Index < 0)
                break;

            if (Event.Type == Kd5143EventInDone)
            {
                UsbFnCompleteTx((ULONG)Index);
            }
            else if (UsbFn.Transfers[Index].State == TransferBusy)
            {
                UsbFn.Transfers[Index].State = TransferDone;
                UsbFn.Transfers[Index].Length = (Event.Status == 1) ? Event.Length : 0;
                UsbFnPush(&UsbFn.RxDone, (ULONG)Index);
            }
            break;

        case Kd5143EventReset:
            Kd5143Trace(KD5143_MODULE ": reset\n");
            UsbFn.Attached = TRUE;
            UsbFn.Configured = FALSE;
            UsbFn.Connected = FALSE;
            UsbFn.LinkDown = FALSE;
            UsbFn.LinkUp = FALSE;
            break;

        case Kd5143EventDetach:
            Kd5143Trace(KD5143_MODULE ": detach\n");
            UsbFn.Attached = FALSE;
            UsbFn.Configured = FALSE;
            UsbFn.Connected = FALSE;
            break;

        case Kd5143EventAttach:
            UsbFn.Attached = TRUE;
            UsbFn.Configured = FALSE;
            UsbFn.Connected = FALSE;
            break;

        case Kd5143EventSpeed:
            UsbFnSelectDescriptors(Event.Length);
            UsbFnSetBulkPacketSize(Event.Length);
            UsbFn.BusSpeed = Event.Length;
#ifdef KD5143_MTU3
            /* A speed means the link is up again */
            UsbFn.LinkDown = FALSE;
            UsbFn.LinkUp = TRUE;
            UsbFn.Attached = TRUE;
#endif
            break;

        case Kd5143EventLinkDown:
            Kd5143Trace(KD5143_MODULE ": cable disconnected\n");
            UsbFn.LinkDown = TRUE;
            UsbFn.LinkUp = FALSE;
#ifdef KD5143_MTU3
            UsbFn.Attached = FALSE;
            UsbFn.Configured = FALSE;
#endif
            break;

        case Kd5143EventLinkUp:
            Kd5143Trace(KD5143_MODULE ": cable connected\n");
            UsbFn.LinkUp = TRUE;
#ifdef KD5143_MTU3
            UsbFn.LinkDown = FALSE;
            UsbFn.Attached = TRUE;
#endif
            break;

        default:
            break;
    }

    if (Idle != NULL)
        *Idle = (Event.Type == Kd5143EventNone);

    if (Event.Type != Kd5143EventNone && UsbFn.KdNet != NULL)
        UsbFnCheckRestart(WasConnected);

    return STATUS_SUCCESS;
}

/* Runs the controller until it has nothing more to say, at most 64 events */
static
NTSTATUS
UsbFnProcessEvents(VOID)
{
    BOOLEAN Idle = FALSE;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG i;

    for (i = 0; i < 64 && !Idle; i++)
    {
        Status = UsbFnEventHandler(FALSE, &Idle);
        if (!NT_SUCCESS(Status))
            break;
    }

    return Status;
}

/* CONTROL ENDPOINT ***********************************************************/

/* Runs one control stage on buffer 0 and waits for it while the host is attached */
static
NTSTATUS
UsbFnControlStage(
    _In_ BOOLEAN In,
    _In_ ULONG Length)
{
    ULONG Waited;
    NTSTATUS Status;

    UsbFn.Ep0Busy = TRUE;
    UsbFn.Ep0Length = 0;
    Status = Kd5143UdcTransfer(0, In, UsbFn.Transfers[0].Buffer, Length);
#ifdef KD5143_PCH
    if (In)
        UsbFn.Burst = FALSE;
#endif
    if (!NT_SUCCESS(Status))
    {
        UsbFn.Ep0Busy = FALSE;
        return Status;
    }

    for (Waited = 0; Waited < CONTROL_TIMEOUT_US; Waited += CONTROL_STEP_US)
    {
        if (!NT_SUCCESS(UsbFnEventHandler(TRUE, NULL)) || !UsbFn.Attached)
            break;

        if (!UsbFn.Ep0Busy)
            return STATUS_SUCCESS;

        KeStallExecutionProcessor(CONTROL_STEP_US);
    }

    if (UsbFn.Ep0Busy)
        Kd5143Trace(KD5143_MODULE ": control transfer still active, giving it up\n");

    UsbFn.Ep0Busy = FALSE;
    return STATUS_UNSUCCESSFUL;
}

/*
 * Status stages: the Synopsys build runs them as transfers of their own, the
 * MTU3 controller answers them itself once the data stage is through.
 */
#ifdef KD5143_MTU3
#define UsbFnStatusStage(In)    STATUS_SUCCESS
#else
#define UsbFnStatusStage(In)    UsbFnControlStage((In), 0)
#endif

/* Sends a data stage, then takes the status stage */
static
NTSTATUS
UsbFnWriteEp0(
    _In_reads_bytes_opt_(Length) const VOID *Data,
    _In_ ULONG Length)
{
    NTSTATUS Status;

    Length = min(Length, (ULONG)KD5143_BUFFER_BYTES);
    if (Length != 0)
    {
        Kd5143CopyMemory(UsbFn.Transfers[0].Buffer, Data, Length);
        Status = UsbFnControlStage(TRUE, Length);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    return UsbFnStatusStage(FALSE);
}

/* Takes an optional data stage, then sends the status stage */
static
NTSTATUS
UsbFnReadEp0(
    _Out_writes_bytes_opt_(*Length) PVOID Data,
    _Inout_opt_ PULONG Length)
{
    NTSTATUS Status;

    if (Length != NULL && *Length != 0)
    {
        *Length = min(*Length, (ULONG)KD5143_BUFFER_BYTES);
        Status = UsbFnControlStage(FALSE, *Length);
        if (!NT_SUCCESS(Status))
            return Status;

        *Length = min(*Length, UsbFn.Ep0Length);
        if (Data != NULL)
            Kd5143CopyMemory(Data, UsbFn.Transfers[0].Buffer, *Length);
    }

    return UsbFnStatusStage(TRUE);
}

static
NTSTATUS
UsbFnStallEp0(
    _In_ UCHAR RequestType)
{
    return Kd5143UdcSetStall(0, (RequestType & 0x80) == 0, TRUE);
}

static
USHORT
UsbFnWord(
    _In_reads_(2) const UCHAR *Bytes)
{
    return (USHORT)(Bytes[0] | (Bytes[1] << 8));
}

/* The serial number string is the MAC address as twelve hexadecimal digits */
static
ULONG
UsbFnSerialString(
    _Out_writes_bytes_(26) PUCHAR String)
{
    static const CHAR Digits[] = "0123456789ABCDEF";
    ULONG i;

    String[0] = 26;
    String[1] = 3;
    for (i = 0; i < MAC_ADDRESS_SIZE; i++)
    {
        String[2 + i * 4] = Digits[UsbFn.Mac[i] >> 4];
        String[3 + i * 4] = 0;
        String[4 + i * 4] = Digits[UsbFn.Mac[i] & 0xF];
        String[5 + i * 4] = 0;
    }

    return 26;
}

static
NTSTATUS
UsbFnGetDescriptor(
    _In_reads_(8) const UCHAR *Setup)
{
    USHORT Requested = UsbFnWord(&Setup[6]);
    const UCHAR *Descriptor;
    UCHAR Serial[26];
    ULONG Length;

    switch (Setup[3])
    {
        case 1:
            Kd5143Trace(KD5143_MODULE ": %s mode\n", UsbFn.Eem ? "EEM" : "VirtEth");
            Descriptor = UsbFnDevice;
            Length = Descriptor[0];
            break;

        case 2:
            Descriptor = UsbFnConfiguration;
            Length = UsbFnConfigurationLength();
            break;

        case 3:
            switch (Setup[2])
            {
                case 0:
                    return UsbFnWriteEp0(LanguageString, min(Requested, (USHORT)sizeof(LanguageString)));

                case 1:
                    return UsbFnWriteEp0(ManufacturerString, min(Requested, (USHORT)sizeof(ManufacturerString)));

                case 2:
                    Descriptor = UsbFnProduct;
                    Length = Descriptor[0];
                    break;

                case 3:
                    Length = UsbFnSerialString(Serial);
                    Descriptor = Serial;
                    break;

                case 0xEE:
                    return UsbFnWriteEp0(MsOsString, min(Requested, (USHORT)sizeof(MsOsString)));

                default:
                    return UsbFnStallEp0(Setup[0]);
            }
            break;

        case 15:
            return UsbFnWriteEp0(BosDescriptor, min(Requested, (USHORT)sizeof(BosDescriptor)));

        default:
            return UsbFnStallEp0(Setup[0]);
    }

    return UsbFnWriteEp0(Descriptor, min(Length, (ULONG)Requested));
}

/* SET_SEL carries six bytes of exit latencies, the MTU3 controller takes them itself */
static
NTSTATUS
UsbFnSetExitLatency(
    _In_reads_(8) const UCHAR *Setup)
{
#if defined(KD5143_MTU3)
    UNREFERENCED_PARAMETER(Setup);

    return STATUS_SUCCESS;
#elif defined(KD5143_PCH)
    /* The controller code takes the data stage itself */
    UNREFERENCED_PARAMETER(Setup);

    return UsbFnReadEp0(NULL, NULL);
#else
    UCHAR Latency[6];
    ULONG Length = sizeof(Latency);
    NTSTATUS Status;

    Status = UsbFnReadEp0(Latency, &Length);
    if (!NT_SUCCESS(Status))
        UsbFnStallEp0(Setup[0]);
    return Status;
#endif
}

static
NTSTATUS
UsbFnDeviceRequest(
    _In_reads_(8) const UCHAR *Setup)
{
    NTSTATUS Status;

    switch (Setup[1])
    {
        case 0x00:
            return UsbFnWriteEp0(&UsbFn.DeviceStatus, sizeof(UsbFn.DeviceStatus));

        case 0x01:
        case 0x03:
            /* Features of the device are taken, and refused when it is not configured */
            Status = UsbFnReadEp0(NULL, NULL);
            if (!UsbFn.Configured)
                UsbFnStallEp0(Setup[0]);
            return Status;

        case 0x05:
            /* The controller applied the address when the SETUP arrived */
            return UsbFnReadEp0(NULL, NULL);

        case 0x06:
            return UsbFnGetDescriptor(Setup);

        case 0x08:
            return UsbFnWriteEp0(&UsbFn.Configuration, 1);

        case 0x09:
            UsbFn.Configuration = Setup[2];
            Status = UsbFnEnableEndpoints();
            if (!NT_SUCCESS(Status))
            {
                UsbFnStallEp0(Setup[0]);
                return Status;
            }

            Status = UsbFnReadEp0(NULL, NULL);
            if (!NT_SUCCESS(Status))
                return Status;

            UsbFn.Configured = TRUE;
            if (UsbFn.Eem)
                return UsbFnConfigure();
            return STATUS_SUCCESS;

        case 0x30:
            return UsbFnSetExitLatency(Setup);

        case 0x31:
            return UsbFnReadEp0(NULL, NULL);
    }

    return UsbFnStallEp0(Setup[0]);
}

static
NTSTATUS
UsbFnEndpointRequest(
    _In_reads_(8) const UCHAR *Setup)
{
    UCHAR Endpoint = Setup[4] & 0x0F;
    BOOLEAN In = (Setup[4] & 0x80) != 0;
    USHORT Status;
    NTSTATUS Result;

    switch (Setup[1])
    {
        case 0x00:
            Status = Kd5143UdcIsStalled(Endpoint, In) ? 1 : 0;
            return UsbFnWriteEp0(&Status, sizeof(Status));

        case 0x01:
        case 0x03:
            if (UsbFnWord(&Setup[2]) != 0)
                break;

            Result = Kd5143UdcSetStall(Endpoint, In, Setup[1] == 0x03);
            if (NT_SUCCESS(Result))
                Result = UsbFnReadEp0(NULL, NULL);
            return Result;
    }

    return UsbFnStallEp0(Setup[0]);
}

static
NTSTATUS
UsbFnInterfaceClassRequest(
    _In_reads_(8) const UCHAR *Setup)
{
    USHORT Value = UsbFnWord(&Setup[2]);
    ULONG Length;
    NTSTATUS Status;

    switch (Setup[1])
    {
        case 0x20:
            Length = min((ULONG)UsbFnWord(&Setup[6]), (ULONG)sizeof(UsbFn.LineCoding));
            return UsbFnReadEp0(UsbFn.LineCoding, &Length);

        case 0x21:
            Length = min((ULONG)UsbFnWord(&Setup[6]), (ULONG)sizeof(UsbFn.LineCoding));
            return UsbFnWriteEp0(UsbFn.LineCoding, Length);

        case 0x22:
            Status = UsbFnReadEp0(NULL, NULL);
            if (!NT_SUCCESS(Status))
                return Status;

            /* The host's kdnet driver opens the link with this request */
            UsbFn.Connected = (Value != 0);
            if (UsbFn.Eem)
            {
                if (Value == 0)
                {
                    Kd5143Trace(KD5143_MODULE ": EEM mode was not set by SET_CONTROL_LINE_STATE\n");
                    return STATUS_UNSUCCESSFUL;
                }

                return STATUS_SUCCESS;
            }

            if (Value != 0)
                Status = UsbFnConfigure();
            if (Value == VIRTETH_SWITCH_TO_EEM)
                UsbFn.Eem = TRUE;
            return Status;
    }

    return UsbFnStallEp0(Setup[0]);
}

/* Only the raw bulk function hands out the Microsoft OS descriptors */
static
NTSTATUS
UsbFnVendorRequest(
    _In_reads_(8) const UCHAR *Setup)
{
    UCHAR Recipient = Setup[0] & 0x03;
    USHORT Index = UsbFnWord(&Setup[4]);
    USHORT Requested = UsbFnWord(&Setup[6]);

    if (UsbFn.Eem || Setup[1] != MS_OS_VENDOR_CODE || !(Setup[0] & 0x80) || Recipient > 1)
        return UsbFnStallEp0(Setup[0]);

    if (Recipient == 0 && Index == MS_OS_COMPAT_ID)
        return UsbFnWriteEp0(MsCompatId, min(Requested, (USHORT)sizeof(MsCompatId)));

    if (Index == MS_OS_EXTENDED_PROPERTIES)
        return UsbFnWriteEp0(MsExtendedProperties, min(Requested, (USHORT)sizeof(MsExtendedProperties)));

    return UsbFnStallEp0(Setup[0]);
}

static
VOID
UsbFnSetupPacket(
    _In_reads_(8) const UCHAR *Setup)
{
    UCHAR Type = Setup[0] & 0x60;
    UCHAR Recipient = Setup[0] & 0x03;

    Kd5143Trace(KD5143_MODULE ": SETUP %02x.%02x.%04x.%04x.%04x\n",
                Setup[0], Setup[1], UsbFnWord(&Setup[2]), UsbFnWord(&Setup[4]), UsbFnWord(&Setup[6]));

    if (Type == 0x00 && Recipient == 0)
        UsbFnDeviceRequest(Setup);
    else if (Type == 0x00 && Recipient == 2)
        UsbFnEndpointRequest(Setup);
    else if (Type == 0x20 && Recipient == 1)
        UsbFnInterfaceClassRequest(Setup);
    else if (Type == 0x40)
        UsbFnVendorRequest(Setup);
    else
        UsbFnStallEp0(Setup[0]);
}

/* BRING-UP *******************************************************************/

/**
 * @brief Starts the controller and lays out the transfer pools.
 *
 * Buffer 0 serves the control endpoint, the next ones form the transmit pool
 * and the rest wait as receive buffers for the host to configure the device.
 */
static
NTSTATUS
UsbFnStart(VOID)
{
    PUSBFN_TRANSFER Transfer;
    NTSTATUS Status;
    ULONG Index;

    UsbFn.BusSpeed = KD5143_SPEED_UNKNOWN;
    UsbFnResetFifo(&UsbFn.TxFree);
    UsbFnResetFifo(&UsbFn.RxDone);
    UsbFn.TxInFlight = 0;
    UsbFn.OpenTx = -1;
    UsbFn.CurrentRx = -1;

#ifdef KD5143_SOC_POWER
    Status = Kd5143PowerUp((PCHAR)UsbFnSocName);
    if (!NT_SUCCESS(Status))
        return Status;
#endif

    Status = Kd5143UdcStart(UsbFn.KdNet->Device, UsbFn.Dma);
    if (!NT_SUCCESS(Status))
        return Status;

#ifdef KD5143_PCH
    *UsbFnControllerMark() = UsbFn.KdNet->Device->BaseAddress[0].TranslatedAddress;
#endif

    UsbFn.Started = TRUE;

    for (Index = 0; Index < KD5143_BUFFER_COUNT; Index++)
    {
        Transfer = &UsbFn.Transfers[Index];
        Kd5143ZeroMemory(Transfer, sizeof(*Transfer));
        Transfer->Buffer = UsbFn.Dma->Buffers[Index];
        Transfer->Next = MAXULONG;

        if (Index >= FIRST_TX_BUFFER && Index < FIRST_RX_BUFFER)
            UsbFnPush(&UsbFn.TxFree, Index);
        else if (Index >= FIRST_RX_BUFFER)
            Transfer->State = TransferQueued;
    }

    return STATUS_SUCCESS;
}

/* Waits for the host to connect, longer once it has attached */
static
NTSTATUS
UsbFnWaitForConnection(VOID)
{
    ULONG Limit = UsbFn.AttachTimeout;
    ULONG Waited = 0;
    NTSTATUS Status = STATUS_SUCCESS;

    while (!UsbFn.Connected && Waited < Limit)
    {
        Status = UsbFnEventHandler(FALSE, NULL);
        if (!NT_SUCCESS(Status))
            break;

        if (Limit == UsbFn.AttachTimeout && UsbFn.Attached)
            Limit += UsbFn.ConnectTimeout;

        KeStallExecutionProcessor(100);
        Waited += 100;
    }

    Kd5143Trace(KD5143_MODULE ": connect status 0x%lx, connected %u\n", Status, UsbFn.Connected);
    return Status;
}

/* RX AND TX FOR KDNET ********************************************************/

/* Length of an EEM packet including its header, from the header */
static
ULONG
UsbFnEemPacketLength(
    _In_ USHORT Header)
{
    USHORT Code = Header & EEM_COMMAND_CODE_MASK;

    /* Commands other than the two echoes carry no payload */
    if ((Header & EEM_COMMAND) && Code >= 0x1000 && Code <= 0x2800)
        return EEM_HEADER_BYTES;

    return (Header & EEM_LENGTH_MASK) + EEM_HEADER_BYTES;
}

/* A data packet with a matching CRC, or the sentinel where no CRC was computed */
static
BOOLEAN
UsbFnEemValid(
    _In_reads_bytes_(Length) const UCHAR *Packet,
    _In_ ULONG Length)
{
    USHORT Header;
    ULONG Trailer, Expected;

    if (Length < EEM_HEADER_BYTES)
        return FALSE;

    Header = (USHORT)((Packet[0] << 8) | Packet[1]);
    if ((Header & EEM_COMMAND) || Header == 0)
        return FALSE;

    if (Length - EEM_HEADER_BYTES < EEM_CRC_BYTES)
    {
        Kd5143Trace(KD5143_MODULE ": EEM packet too short for CRC: Length=%lu\n", Length);
        return FALSE;
    }

    Kd5143CopyMemory(&Trailer, Packet + Length - EEM_CRC_BYTES, sizeof(Trailer));
    if (Header & EEM_CRC_PRESENT)
        Expected = UsbFnCrc32(Packet + EEM_HEADER_BYTES, Length - EEM_OVERHEAD);
    else
        Expected = EEM_SENTINEL;

    return Trailer == Expected;
}

/* Gives up on the receive transfer being parsed, handing it back once kdnet released its packets */
static
VOID
UsbFnFinishRx(
    _In_ ULONG Index)
{
    PUSBFN_TRANSFER Transfer = &UsbFn.Transfers[Index];

    UsbFn.CurrentRx = -1;
    UsbFn.RxOffset = 0;

    if (Transfer->References != 0)
        Transfer->References--;

    if (Transfer->References == 0)
    {
        Transfer->PacketIndex = 0;
        UsbFnTransferRx(Index);
    }
}

/**
 * @brief Takes the next EEM data packet out of the received transfers.
 *
 * One transfer can hold many packets, and a packet can run on into the next
 * transfer; such a packet is put together in a buffer of its own.
 */
static
NTSTATUS
UsbFnGetEemPacket(
    _Out_ PULONG Handle,
    _Out_ PVOID *Packet,
    _Out_ PULONG Length)
{
    PUSBFN_TRANSFER Transfer;
    ULONG Index, Remaining, Total, Needed;
    PUCHAR Data;
    USHORT Header;

    if (UsbFn.CurrentRx < 0)
    {
        Index = UsbFnPop(&UsbFn.RxDone);
        if (Index == MAXULONG)
            return STATUS_IO_TIMEOUT;

        Transfer = &UsbFn.Transfers[Index];
        if (Transfer->Length == 0)
        {
            UsbFnTransferRx(Index);
            return STATUS_IO_TIMEOUT;
        }

        UsbFn.CurrentRx = (LONG)Index;
        UsbFn.RxOffset = 0;
        Transfer->References = 1;
    }

    Index = (ULONG)UsbFn.CurrentRx;
    Transfer = &UsbFn.Transfers[Index];
    Data = Transfer->Buffer + UsbFn.RxOffset;
    Remaining = Transfer->Length - UsbFn.RxOffset;

    if (!UsbFn.ReassemblyReady && UsbFn.ReassemblyLength != 0)
    {
        /* The header may itself have been split */
#ifdef KD5143_PCH
        /* The Windows module takes the new transfer's first byte as the high half here */
        if (UsbFn.ReassemblyLength == 1)
            Header = (USHORT)((Transfer->Buffer[0] << 8) | UsbFn.Reassembly[1]);
#else
        if (UsbFn.ReassemblyLength == 1)
            Header = (USHORT)((UsbFn.Reassembly[0] << 8) | Data[0]);
#endif
        else
            Header = (USHORT)((UsbFn.Reassembly[0] << 8) | UsbFn.Reassembly[1]);
    }
    else
    {
        if (Remaining < EEM_HEADER_BYTES)
            goto RunsOn;

        Header = (USHORT)((Data[0] << 8) | Data[1]);
    }

    Total = UsbFnEemPacketLength(Header);
    if (Total > UsbFn.ReassemblyLength + Remaining)
        goto RunsOn;

    if (UsbFn.ReassemblyLength != 0)
    {
        Needed = Total - UsbFn.ReassemblyLength;
        Kd5143CopyMemory(&UsbFn.Reassembly[UsbFn.ReassemblyLength], Data, Needed);
        UsbFn.RxOffset += Needed;

        if (!UsbFnEemValid(UsbFn.Reassembly, Total))
        {
            UsbFn.ReassemblyLength = 0;
            return STATUS_IO_TIMEOUT;
        }

        UsbFn.ReassemblyLength = Total;
        UsbFn.ReassemblyReady = TRUE;
        *Handle = HANDLE_REASSEMBLED;
        *Packet = &UsbFn.Reassembly[EEM_HEADER_BYTES];
        *Length = Total - EEM_OVERHEAD;
        return STATUS_SUCCESS;
    }

    if (Transfer->References >= KD5143_PACKETS_PER_BUFFER)
        return STATUS_IO_TIMEOUT;

    if (!UsbFnEemValid(Data, Total))
    {
        /* Commands and damaged packets are stepped over */
        UsbFn.RxOffset += Total;
        if (UsbFn.RxOffset < Transfer->Length)
            return STATUS_IO_TIMEOUT;

        UsbFnFinishRx(Index);
        return STATUS_IO_TIMEOUT;
    }

    *Handle = HANDLE_MAKE(Index, Transfer->PacketIndex);
    *Packet = Data + EEM_HEADER_BYTES;
    *Length = Total - EEM_OVERHEAD;
    Transfer->Packet[Transfer->PacketIndex] = *Packet;
    Transfer->PacketLength[Transfer->PacketIndex] = *Length;
    Transfer->References++;
    Transfer->PacketIndex = (Transfer->PacketIndex + 1) % KD5143_PACKETS_PER_BUFFER;

    UsbFn.RxOffset += Total;
    if (UsbFn.RxOffset >= Transfer->Length)
    {
        UsbFn.CurrentRx = -1;
        UsbFn.RxOffset = 0;
        Transfer->References--;
    }

    return STATUS_SUCCESS;

RunsOn:
    /* A full transfer means the packet continues in the next one */
    if (Transfer->Length >= KD5143_BUFFER_BYTES)
    {
        if (UsbFn.ReassemblyReady)
            return STATUS_IO_TIMEOUT;

        if (UsbFn.ReassemblyLength + Remaining <= sizeof(UsbFn.Reassembly))
        {
            Kd5143CopyMemory(&UsbFn.Reassembly[UsbFn.ReassemblyLength], Data, Remaining);
            UsbFn.ReassemblyLength += Remaining;
        }
        else
        {
            UsbFn.ReassemblyLength = 0;
        }
    }

    UsbFnFinishRx(Index);
    return STATUS_IO_TIMEOUT;
}

/* Sends the transmit transfer still collecting packets */
static
VOID
UsbFnFlushOpenTx(VOID)
{
    ULONG Index;

    if (UsbFn.OpenTx < 0)
        return;

    Index = (ULONG)UsbFn.OpenTx;
    UsbFn.OpenTx = -1;

#ifdef KD5143_PCH
    /* Sent as it stands, packets still out keep their hold */
    UsbFnTransferTx(Index, UsbFn.Transfers[Index].Length);
#else
    if (UsbFn.Transfers[Index].References != 0 && --UsbFn.Transfers[Index].References == 0)
    {
        UsbFnTransferTx(Index, UsbFn.Transfers[Index].Length);
        UsbFnSendZeroLengthIfNeeded(Index, UsbFn.Transfers[Index].Length);
    }
#endif
}

#ifdef KD5143_PCH

/* Whether the open transfer has to go out before another packet is taken */
static
BOOLEAN
UsbFnOpenTxDone(
    _In_ PUSBFN_TRANSFER Transfer)
{
    ULONG Room = KD5143_BUFFER_BYTES - Transfer->Length;

    if (UsbFn.Burst)
    {
        return Transfer->References > 1 || Room <= KD5143_AGGREGATE_ROOM ||
               Transfer->PacketIndex + 1 >= KD5143_PACKETS_PER_BUFFER;
    }

    return !UsbFn.Eem || UsbFn.TxInFlight == 0 || Transfer->References > 1 ||
           Room <= KD5143_AGGREGATE_ROOM || Transfer->PacketIndex >= KD5143_PACKETS_PER_BUFFER;
}

/**
 * @brief Sends a burst packet of the open transfer.
 *
 * The transfer goes out once it is full, no other packet holds it, or two
 * transfers are already in flight; otherwise it keeps collecting.
 */
static
VOID
UsbFnSendBurst(
    _In_ ULONG Index)
{
    PUSBFN_TRANSFER Transfer = &UsbFn.Transfers[Index];
    ULONG Room = KD5143_BUFFER_BYTES - Transfer->Length;

    if (Transfer->PacketIndex < KD5143_PACKETS_PER_BUFFER && Transfer->References > 1 &&
        Room > KD5143_AGGREGATE_ROOM && UsbFn.TxInFlight < 2)
    {
        Transfer->References--;
        return;
    }

    Transfer->References = 0;
    UsbFnTransferTx(Index, Transfer->Length);
    UsbFn.OpenTx = -1;
    UsbFnSendZeroLengthIfNeeded(Index, Transfer->Length);
}

#endif

/* Whether the open transfer keeps collecting packets */
static
BOOLEAN
UsbFnKeepCollecting(
    _In_ PUSBFN_TRANSFER Transfer,
    _In_ BOOLEAN Async)
{
    ULONG Room = KD5143_BUFFER_BYTES - Transfer->Length;

    return UsbFn.Eem && Async && UsbFn.TxInFlight != 0 &&
           Transfer->PacketIndex < KD5143_PACKETS_PER_BUFFER && Room >= KD5143_AGGREGATE_ROOM;
}

static
NTSTATUS
UsbFnGetTx(
    _Out_ PULONG Handle)
{
    PUSBFN_TRANSFER Transfer;
    ULONG Index, Slot;
    NTSTATUS Status;

    Status = UsbFnProcessEvents();
    if (!NT_SUCCESS(Status))
        return Status;

    /* A transfer without room for another frame goes out now */
    if (UsbFn.OpenTx >= 0)
    {
        Transfer = &UsbFn.Transfers[UsbFn.OpenTx];
#ifdef KD5143_PCH
        if (UsbFnOpenTxDone(Transfer))
#else
        if (!UsbFnKeepCollecting(Transfer, TRUE) || Transfer->References > 1)
#endif
        {
            Index = (ULONG)UsbFn.OpenTx;
            UsbFn.OpenTx = -1;
#ifdef KD5143_PCH
            if (UsbFn.Burst)
            {
                /* A burst transfer drops every hold and goes */
                if (Transfer->References != 0)
                {
                    Transfer->References = 0;
                    UsbFnTransferTx(Index, Transfer->Length);
                }
            }
            else if (--Transfer->References == 0)
            {
                UsbFnTransferTx(Index, Transfer->Length);
            }
#else
            if (--Transfer->References == 0)
                UsbFnTransferTx(Index, Transfer->Length);
#endif
        }
    }

    if (UsbFn.OpenTx < 0)
    {
        Index = UsbFnPop(&UsbFn.TxFree);
        if (Index == MAXULONG)
        {
            KeStallExecutionProcessor(10);
            return STATUS_IO_TIMEOUT;
        }

        Transfer = &UsbFn.Transfers[Index];
        Transfer->PacketIndex = 0;
        Transfer->Length = 0;
        Transfer->References = 1;
        Transfer->State = TransferQueued;
        UsbFn.OpenTx = (LONG)Index;
    }

    Index = (ULONG)UsbFn.OpenTx;
    Transfer = &UsbFn.Transfers[Index];
    Slot = Transfer->PacketIndex;
    if (Slot >= KD5143_PACKETS_PER_BUFFER)
    {
        KdBugCheckEx(KD5143_BAD_HANDLE_BUGCHECK, 1, 1, 0, 0);
        *Handle = 0;
        return STATUS_UNSUCCESSFUL;
    }

    Transfer->Packet[Slot] = Transfer->Buffer + Transfer->Length + (UsbFn.Eem ? EEM_HEADER_BYTES : 0);
    Transfer->PacketLength[Slot] = KD5143_MAX_FRAME;
    Transfer->PacketIndex = (Slot + 1) % KD5143_PACKETS_PER_BUFFER;
    Transfer->References++;

    *Handle = HANDLE_MAKE(Index, Slot);
    return STATUS_SUCCESS;
}

static
NTSTATUS
UsbFnSendTx(
    _In_ ULONG Handle,
    _In_ ULONG Length)
{
    BOOLEAN Async = (Handle & TRANSMIT_ASYNC) != 0;
    ULONG Index = HANDLE_INDEX(Handle & ~HANDLE_FLAGS);
    ULONG Slot = HANDLE_PACKET(Handle);
    PUSBFN_TRANSFER Transfer;
    PUCHAR Frame;
    ULONG Waited;
    NTSTATUS Status;

    Status = UsbFnProcessEvents();
    if (!NT_SUCCESS(Status))
        return Status;

#ifdef KD5143_PCH
    /* Asynchronous SuperSpeed EEM sends that are not the last one collect without waiting */
    UsbFn.Burst = Async && UsbFn.BusSpeed == KD5143_SPEED_SUPER && UsbFn.Eem && !(Handle & TRANSMIT_LAST);

    if (Index >= KD5143_BUFFER_COUNT || Slot >= KD5143_PACKETS_PER_BUFFER)
#else
    if (Index < FIRST_TX_BUFFER || Index >= FIRST_RX_BUFFER || Slot >= KD5143_PACKETS_PER_BUFFER)
#endif
    {
        KdBugCheckEx(KD5143_BAD_HANDLE_BUGCHECK, 1, 2, 0, 0);
        return STATUS_INVALID_PARAMETER;
    }

    Transfer = &UsbFn.Transfers[Index];
    Frame = Transfer->Packet[Slot];

    /* EEM data packet: big endian length with the CRC field, the sentinel in place of a CRC */
    if (UsbFn.Eem)
    {
        Frame[-2] = (UCHAR)((Length + EEM_CRC_BYTES) >> 8);
        Frame[-1] = (UCHAR)(Length + EEM_CRC_BYTES);
        Frame[Length + 0] = 0xDE;
        Frame[Length + 1] = 0xAD;
        Frame[Length + 2] = 0xBE;
        Frame[Length + 3] = 0xEF;
        Length += EEM_OVERHEAD;
    }

    Transfer->Length += Length;

#ifdef KD5143_PCH
    if (UsbFn.OpenTx == (LONG)Index && UsbFn.Burst)
    {
        UsbFnSendBurst(Index);
        return STATUS_SUCCESS;
    }
#endif

    if (UsbFn.OpenTx == (LONG)Index && !UsbFnKeepCollecting(Transfer, Async))
    {
        UsbFn.OpenTx = -1;
        Transfer->References--;
    }

    if (--Transfer->References == 0)
    {
        UsbFnTransferTx(Index, Transfer->Length);
        UsbFnSendZeroLengthIfNeeded(Index, Transfer->Length);
    }

#ifdef KD5143_PCH
    if (!UsbFn.Configured || UsbFn.Burst)
        return STATUS_SUCCESS;
#else
    if (!UsbFn.Configured)
        return STATUS_SUCCESS;
#endif

    for (Waited = 0; Waited < 100; Waited++)
    {
        Status = UsbFnProcessEvents();
        if (!NT_SUCCESS(Status) || Transfer->State != TransferBusy)
            break;

        KeStallExecutionProcessor(10);
    }

    return Status;
}

static
NTSTATUS
UsbFnGetRx(
    _Out_ PULONG Handle,
    _Out_ PVOID *Packet,
    _Out_ PULONG Length)
{
    PUSBFN_TRANSFER Transfer;
    ULONG Index;
    NTSTATUS Status;

    Status = UsbFnProcessEvents();
    if (!NT_SUCCESS(Status))
        return Status;

    if (!UsbFn.Connected)
        return STATUS_IO_TIMEOUT;

    /* With nothing in flight a collecting transfer would wait forever */
#ifdef KD5143_PCH
    if ((UsbFn.Eem && UsbFn.TxInFlight == 0) || UsbFn.Burst)
        UsbFnFlushOpenTx();
#else
    if (UsbFn.Eem && UsbFn.TxInFlight == 0)
        UsbFnFlushOpenTx();
#endif

    if (UsbFn.Eem)
        return UsbFnGetEemPacket(Handle, Packet, Length);

    Index = UsbFnPop(&UsbFn.RxDone);
    if (Index == MAXULONG)
        return STATUS_IO_TIMEOUT;

    Transfer = &UsbFn.Transfers[Index];
    Transfer->References = 1;
    Transfer->PacketIndex = 0;
    Transfer->Packet[0] = Transfer->Buffer;
    Transfer->PacketLength[0] = Transfer->Length;

    *Handle = Index;
    *Packet = Transfer->Buffer;
    *Length = Transfer->Length;
    return STATUS_SUCCESS;
}

static
VOID
UsbFnReleaseRx(
    _In_ ULONG Handle)
{
    ULONG Index = HANDLE_INDEX(Handle & ~HANDLE_FLAGS);
    PUSBFN_TRANSFER Transfer;

    if (!NT_SUCCESS(UsbFnProcessEvents()))
        return;

    if (Index == HANDLE_REASSEMBLED)
    {
        UsbFn.ReassemblyLength = 0;
        UsbFn.ReassemblyReady = FALSE;
        return;
    }

#ifdef KD5143_PCH
    if (Index >= KD5143_BUFFER_COUNT)
#else
    if (Index < FIRST_RX_BUFFER || Index >= KD5143_BUFFER_COUNT)
#endif
    {
        KdBugCheckEx(KD5143_BAD_HANDLE_BUGCHECK, 1, 3, 0, 0);
        return;
    }

    Transfer = &UsbFn.Transfers[Index];
    if (Transfer->References != 0 && --Transfer->References == 0)
        UsbFnTransferRx(Index);
}

static
PVOID
UsbFnPacketAddress(
    _In_ ULONG Handle)
{
    ULONG Index = HANDLE_INDEX(Handle & ~HANDLE_FLAGS);
    ULONG Slot = HANDLE_PACKET(Handle);

#ifdef KD5143_MTU3
    if (!NT_SUCCESS(UsbFnProcessEvents()))
        return NULL;
#endif

    if (Index == HANDLE_REASSEMBLED)
        return &UsbFn.Reassembly[EEM_HEADER_BYTES];

    if (Index < KD5143_BUFFER_COUNT && Slot < KD5143_PACKETS_PER_BUFFER)
        return UsbFn.Transfers[Index].Packet[Slot];

    KdBugCheckEx(KD5143_BAD_HANDLE_BUGCHECK, 1, 4, 0, 0);
    return NULL;
}

static
ULONG
UsbFnPacketLength(
    _In_ ULONG Handle)
{
    ULONG Index = HANDLE_INDEX(Handle & ~HANDLE_FLAGS);
    ULONG Slot = HANDLE_PACKET(Handle);

#ifdef KD5143_MTU3
    if (!NT_SUCCESS(UsbFnProcessEvents()))
        return 0;
#endif

    if (Index == HANDLE_REASSEMBLED)
        return UsbFn.ReassemblyLength - EEM_OVERHEAD;

    if (Index < KD5143_BUFFER_COUNT && Slot < KD5143_PACKETS_PER_BUFFER)
        return UsbFn.Transfers[Index].PacketLength[Slot];

    KdBugCheckEx(KD5143_BAD_HANDLE_BUGCHECK, 1, 5, 0, 0);
    return 0;
}

/* BOUNCE RINGS ***************************************************************/

/*
 * Some controllers want kdnet to see packets in cached memory. Each packet is
 * then copied between the transfer and a slot of a ring, handed out in order.
 */

static
BOOLEAN
UsbFnRingFull(
    _In_ USBFN_BOUNCE_RING *Ring)
{
    return Ring->Tail == (Ring->Head + 1) % KD5143_BUFFER_COUNT;
}

static
VOID
UsbFnRingAdvance(
    _Inout_ PULONG Position)
{
    *Position = (*Position + 1) % KD5143_BUFFER_COUNT;
}

/* EXPORTS ********************************************************************/

/**
 * @brief Reads the function options and sets the memory the transport needs.
 *
 * The default is EEM. VIRTETH asks for the raw bulk function, EEM for EEM with
 * DHCP forced off on the kdnet side.
 */
NTSTATUS
NTAPI
Kd5143UsbFnInitializeLibrary(
    _In_opt_ PCHAR LoaderOptions,
    _Inout_ struct _DEBUG_DEVICE_DESCRIPTOR *Device)
{
    Device->Memory.Length = KD5143_MEMORY_BYTES;
    Device->Memory.Cached = FALSE;
    Device->Memory.Aligned = TRUE;

    /* Intel's xHCI debug capability needs longer for the host to bind */
    if (Device->NameSpace == KdNameSpacePCI && Device->BaseClass == 0x0C && Device->VendorID == 0x8086)
        UsbFn.AttachTimeout = ATTACH_TIMEOUT_INTEL_US;
    else
        UsbFn.AttachTimeout = ATTACH_TIMEOUT_US;
    UsbFn.ConnectTimeout = UsbFn.AttachTimeout;

    UsbFnEemOption = TRUE;
    UsbFnForcedEemOption = FALSE;

#ifdef KD5143_PCH
    /* Without boot options the PCH build stays on the raw bulk function */
    if (LoaderOptions == NULL)
        UsbFnEemOption = FALSE;
#endif

    if (UsbFnHasWord(LoaderOptions, "VIRTETH"))
    {
        UsbFnEemOption = FALSE;
    }
    else if (UsbFnHasWord(LoaderOptions, "EEM"))
    {
        UsbFnEemOption = TRUE;
        UsbFnForcedEemOption = TRUE;
    }

#ifdef KD5143_SOC_POWER
    UsbFnSocName = Kd5143FindOption(LoaderOptions, "DWCSOC=");
#endif
    return STATUS_SUCCESS;
}

ULONG
NTAPI
Kd5143GetHardwareContextSize(
    _In_ struct _DEBUG_DEVICE_DESCRIPTOR *Device)
{
    UNREFERENCED_PARAMETER(Device);

    return KD5143_CONTEXT_BYTES;
}

/* High and SuperSpeed look like a 100 Mbit full duplex link to kdnet, the rest like 10 Mbit */
static
VOID
UsbFnReportLink(
    _Inout_ PKDNET_SHARED_DATA KdNet)
{
    if (UsbFn.BusSpeed == KD5143_SPEED_HIGH || UsbFn.BusSpeed == KD5143_SPEED_SUPER)
    {
        KdNet->LinkSpeed = 100;
        KdNet->LinkDuplex = 1;
    }
    else
    {
        KdNet->LinkSpeed = 10;
        KdNet->LinkDuplex = 0;
    }

    if (KdNet->LinkState != NULL)
        *KdNet->LinkState = 1;
}

/**
 * @brief Starts the USB function and waits for the host to connect.
 *
 * Called again when kdnet restarts; a function already running only gets the
 * new shared data and gives kdnet back its MAC address.
 */
NTSTATUS
NTAPI
Kd5143InitializeController(
    _In_ PKDNET_SHARED_DATA KdNet,
    _In_ BOOLEAN Bounce)
{
    BOOLEAN Idle = FALSE;
    NTSTATUS Status;

#ifdef KD5143_PCH
    /* A running function whose context came back zeroed starts over */
    if (UsbFn.Initialized && UsbFn.Started && UsbFn.Dma != NULL && *UsbFnControllerMark() == NULL)
    {
        Kd5143Trace(KD5143_MODULE ": hibernation detected\n");
        UsbFn.Initialized = FALSE;
    }
#endif

    UsbFn.KdNet = KdNet;
    UsbFn.Bounce = Bounce;

    if (UsbFn.Bounce)
    {
        Kd5143ZeroMemory(&UsbFnTxBounce, sizeof(UsbFnTxBounce));
        Kd5143ZeroMemory(&UsbFnRxBounce, sizeof(UsbFnRxBounce));
    }

    if (UsbFn.Initialized)
    {
        Kd5143CopyMemory(KdNet->TargetMacAddress, UsbFn.Mac, MAC_ADDRESS_SIZE);
        if (UsbFn.Started)
            return STATUS_SUCCESS;
    }
    else
    {
        UsbFn.Dma = KdNet->Hardware;
        UsbFn.Eem = UsbFnEemOption;
        UsbFn.ForcedEem = UsbFnForcedEemOption;
        UsbFn.Initialized = TRUE;
        UsbFn.Started = FALSE;
        UsbFn.Attached = FALSE;
        UsbFn.Configured = FALSE;
        UsbFn.Connected = FALSE;
        UsbFn.RestartRequested = FALSE;
        UsbFn.LinkDown = FALSE;
        UsbFn.LinkUp = FALSE;

        if (UsbFn.Eem)
        {
            UsbFnSelectDescriptors(KD5143_SPEED_HIGH);
            UsbFnProduct = EemProductString;
        }
        else
        {
            UsbFnDevice = VirtEthDevice;
            UsbFnConfiguration = VirtEthConfiguration;
            UsbFnProduct = VirtEthProductString;
        }

        /* A locally administered style prefix on the address kdnet picked */
        KdNet->TargetMacAddress[0] = 0x00;
        KdNet->TargetMacAddress[1] = 0x11;
        Kd5143CopyMemory(UsbFn.Mac, KdNet->TargetMacAddress, MAC_ADDRESS_SIZE);
    }

    /* 38400 baud, one stop bit, no parity, eight data bits */
    UsbFn.LineCoding[0] = 0x00;
    UsbFn.LineCoding[1] = 0x96;
    UsbFn.LineCoding[2] = 0x00;
    UsbFn.LineCoding[3] = 0x00;
    UsbFn.LineCoding[4] = 0;
    UsbFn.LineCoding[5] = 0;
    UsbFn.LineCoding[6] = 8;
    UsbFn.DeviceStatus = 1;

    Status = UsbFnStart();
    if (!NT_SUCCESS(Status))
        return Status;

    while (!Idle)
    {
        Status = UsbFnEventHandler(FALSE, &Idle);
        if (!NT_SUCCESS(Status))
        {
            Kd5143UdcStop();
            UsbFn.Started = FALSE;
            return Status;
        }
    }

#ifndef KD5143_MTU3
    UsbFnReportLink(KdNet);
#endif

    Status = UsbFnWaitForConnection();
    if (NT_SUCCESS(Status))
    {
        if (UsbFn.Eem)
            KdNet->Flags |= KDX_EXTENDED_INITIAL_CONNECT;
        else
            KdNet->Flags &= ~KDX_EXTENDED_INITIAL_CONNECT;

        if (UsbFn.ForcedEem)
            KdNet->Flags |= KDX_FORCE_DHCP_OFF;
        else
            KdNet->Flags &= ~KDX_FORCE_DHCP_OFF;
    }

#ifdef KD5143_MTU3
    /* This class revision reports the link once the host had its chance to connect */
    UsbFnReportLink(KdNet);
#endif

    KdNet->RestartKdnet = 0;
    return Status;
}

/**
 * @brief Lets queued frames drain for up to half a second, then stops the controller.
 *
 * After a restart kdnet asked for, the next initialization starts from scratch.
 */
VOID
NTAPI
Kd5143ShutdownController(
    _In_ PVOID Adapter)
{
#ifdef KD5143_PCH
    ULONG Stamp;
    NTSTATUS Status;
#else
    ULONG64 Start, Frequency;
#endif

    UNREFERENCED_PARAMETER(Adapter);

#ifdef KD5143_PCH
    /* Timed by the frame counter, which stands still without a link */
    Stamp = Kd5143UdcFrameStamp();
    while (UsbFn.TxInFlight != 0)
    {
        Status = UsbFnEventHandler(FALSE, NULL);
        if (!NT_SUCCESS(Status) || Kd5143UdcMicrosecondsSince(Stamp) > SHUTDOWN_DRAIN_US)
            break;
    }
#else
    Start = KdReadCycleCounter(&Frequency);
    while (UsbFn.TxInFlight != 0 && KdReadCycleCounter(NULL) - Start < Frequency / 2)
    {
        if (!NT_SUCCESS(UsbFnEventHandler(FALSE, NULL)))
            break;
    }
#endif

    Kd5143UdcStop();
    UsbFn.Started = FALSE;

    if (UsbFn.RestartRequested)
    {
        Kd5143Trace(KD5143_MODULE ": USB restart done\n");
        UsbFn.RestartRequested = FALSE;
        UsbFn.Initialized = FALSE;
#ifdef KD5143_PCH
        UsbFn.Burst = FALSE;
#endif
    }
}

NTSTATUS
NTAPI
Kd5143GetTxPacket(
    _In_ PVOID Adapter,
    _Out_ PULONG Handle)
{
    USBFN_BOUNCE_SLOT *Slot;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Adapter);

    if (!UsbFn.Bounce)
        return UsbFnGetTx(Handle);

    if (UsbFnRingFull(&UsbFnTxBounce))
    {
        Kd5143Trace(KD5143_MODULE ": the transmit queue is full\n");
        KdNetErrorString = (PWCHAR)L"Unable to get a Tx packet.";
        return STATUS_IO_TIMEOUT;
    }

    Slot = &UsbFnTxBounce.Slots[UsbFnTxBounce.Head];
    Status = UsbFnGetTx(&Slot->Handle);
    if (!NT_SUCCESS(Status))
        return Status;

    Slot->Flags |= 1;
    *Handle = UsbFnTxBounce.Head | TRANSMIT_HANDLE;
    UsbFnRingAdvance(&UsbFnTxBounce.Head);
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
Kd5143SendTxPacket(
    _In_ PVOID Adapter,
    _In_ ULONG Handle,
    _In_ ULONG Length)
{
    USBFN_BOUNCE_SLOT *Slot;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Adapter);

    if (!UsbFn.Bounce)
        return UsbFnSendTx(Handle, Length);

    Slot = &UsbFnTxBounce.Slots[(Handle & ~HANDLE_FLAGS) % KD5143_BUFFER_COUNT];
    Slot->Handle = (Slot->Handle & ~HANDLE_FLAGS) | (Handle & HANDLE_FLAGS & ~TRANSMIT_HANDLE);

    Kd5143CopyMemory(UsbFnPacketAddress(Slot->Handle), Slot->Data, min(Length, (ULONG)BOUNCE_SLOT_BYTES));
    Status = UsbFnSendTx(Slot->Handle, Length);

    UsbFnTxBounce.Slots[UsbFnTxBounce.Tail].Flags &= ~1;
    UsbFnRingAdvance(&UsbFnTxBounce.Tail);
    return Status;
}

NTSTATUS
NTAPI
Kd5143GetRxPacket(
    _In_ PVOID Adapter,
    _Out_ PULONG Handle,
    _Out_ PVOID *Packet,
    _Out_ PULONG Length)
{
    USBFN_BOUNCE_SLOT *Slot;
    NTSTATUS Status;
    ULONG Position;

    UNREFERENCED_PARAMETER(Adapter);

    if (!UsbFn.Bounce)
        return UsbFnGetRx(Handle, Packet, Length);

    if (UsbFnRingFull(&UsbFnRxBounce))
    {
        KdNetErrorString = (PWCHAR)L"Unable to receive more Rx Transfers.";
        return STATUS_IO_TIMEOUT;
    }

    Position = UsbFnRxBounce.Head;
    Slot = &UsbFnRxBounce.Slots[Position];
    Status = UsbFnGetRx(&Slot->Handle, Packet, Length);
    if (!NT_SUCCESS(Status))
        return Status;

    *Length = min(*Length, (ULONG)BOUNCE_SLOT_BYTES);
    Kd5143CopyMemory(Slot->Data, *Packet, *Length);
    *Handle = Position;
    *Packet = Slot->Data;
    Slot->Flags |= 1;
    UsbFnRingAdvance(&UsbFnRxBounce.Head);
    return STATUS_SUCCESS;
}

VOID
NTAPI
Kd5143ReleaseRxPacket(
    _In_ PVOID Adapter,
    _In_ ULONG Handle)
{
    UNREFERENCED_PARAMETER(Adapter);

    if (!UsbFn.Bounce)
    {
        UsbFnReleaseRx(Handle);
        return;
    }

    if (UsbFnRxBounce.Tail == UsbFnRxBounce.Head)
    {
        KdNetErrorString = (PWCHAR)L"Unable to release a transfer (Queue is empty).";
        Kd5143Trace(KD5143_MODULE ": unable to release a transfer, the queue is empty\n");
        return;
    }

    /* Releases come in the order the packets were handed out */
    if (UsbFnRxBounce.Tail == Handle)
    {
        KdNetErrorString = (PWCHAR)L"This transfer has been already released";
        Kd5143Trace(KD5143_MODULE ": this transfer has been already released\n");
        return;
    }

    UsbFnReleaseRx(UsbFnRxBounce.Slots[Handle % KD5143_BUFFER_COUNT].Handle);
    UsbFnRxBounce.Slots[UsbFnRxBounce.Tail].Flags &= ~1;
    UsbFnRingAdvance(&UsbFnRxBounce.Tail);
}

PVOID
NTAPI
Kd5143GetPacketAddress(
    _In_ PVOID Adapter,
    _In_ ULONG Handle)
{
    UNREFERENCED_PARAMETER(Adapter);

    if (!UsbFn.Bounce)
        return UsbFnPacketAddress(Handle);

    if (Handle & TRANSMIT_HANDLE)
        return UsbFnTxBounce.Slots[(Handle & ~HANDLE_FLAGS) % KD5143_BUFFER_COUNT].Data;

    return UsbFnRxBounce.Slots[(Handle & ~HANDLE_FLAGS) % KD5143_BUFFER_COUNT].Data;
}

ULONG
NTAPI
Kd5143GetPacketLength(
    _In_ PVOID Adapter,
    _In_ ULONG Handle)
{
    USBFN_BOUNCE_RING *Ring;

    UNREFERENCED_PARAMETER(Adapter);

    if (!UsbFn.Bounce)
        return UsbFnPacketLength(Handle);

    Ring = (Handle & TRANSMIT_HANDLE) ? &UsbFnTxBounce : &UsbFnRxBounce;
    return UsbFnPacketLength(Ring->Slots[(Handle & ~HANDLE_FLAGS) % KD5143_BUFFER_COUNT].Handle);
}
