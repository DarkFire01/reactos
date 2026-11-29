/*
 * PROJECT:     ReactOS Mellanox KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     ConnectX-4 and later through the NODNIC interface
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kdmlx.h"

#define MLX5_TRACE_LINE_SIZE        64
#define MLX5_FAILURE_TRACE_PERIOD   10

MLX5_STATS Mlx5Stats;

static CHAR Mlx5TraceLine[MLX5_TRACE_LINE_SIZE];

/* ConnectX-4 through ConnectX-8 physical functions and BlueField-2/3 */
static const USHORT Mlx5DeviceIds[] =
{
    0x1013, 0x1015, 0x1017, 0x1019, 0x101B, 0x101D, 0x101F,
    0x1021, 0x1023, 0x1025, 0x1027, 0x1029, 0x102B, 0x102F,
    0xA2D6, 0xA2DC
};

/* FUNCTIONS ******************************************************************/

BOOLEAN
Mlx5IsSupported(
    _In_ struct _DEBUG_DEVICE_DESCRIPTOR *Device)
{
    ULONG Index;

    if (Device->VendorID != MLX_PCI_VENDOR_ID)
        return MlxFail(L"Device is not a Mellanox device.");

    for (Index = 0; Index < RTL_NUMBER_OF(Mlx5DeviceIds); Index++)
    {
        if (Mlx5DeviceIds[Index] == Device->DeviceID)
            return TRUE;
    }

    return FALSE;
}

static
ULONG
Mlx5ReadBe32(
    _In_reads_(4) const UCHAR *Bytes)
{
    return ((ULONG)Bytes[0] << 24) | ((ULONG)Bytes[1] << 16) | ((ULONG)Bytes[2] << 8) | Bytes[3];
}

static
ULONG
Mlx5Log2Exact(
    _In_ ULONG Value)
{
    if (Value == 0 || (Value & (Value - 1)) != 0)
        return MAXULONG;

    return MlxCeilLog2(Value);
}

/**
 * @brief Reads one CQE, fetching the body only once software owns it.
 *
 * Dword 15 holds the owner bit and opcode and is always refreshed.
 */
static
VOID
Mlx5ReadCqe(
    _In_ PMLX5_ADAPTER Adapter,
    _In_ ULONG Index,
    _Inout_updates_(MLX5_CQ_ENTRY_SIZE / sizeof(ULONG)) PULONG Cqe)
{
    PULONG Entry = (PULONG)Adapter->Cq[Index];

    MlxCopySwapped(&Cqe[MLX5_CQE_OP_OWN], &Entry[MLX5_CQE_OP_OWN], sizeof(ULONG));
    if ((Cqe[MLX5_CQE_OP_OWN] & MLX5_CQE_OWNER) != Adapter->CqOwner &&
        ((Cqe[MLX5_CQE_OP_OWN] & 0xFF) >> MLX5_CQE_OPCODE_SHIFT) != MLX5_CQE_INVALID)
    {
        KeMemoryBarrier();
        MlxCopySwapped(Cqe, Entry, MLX5_CQ_ENTRY_SIZE);
    }
}

/**
 * @brief Publishes a queue's producer counter to the card.
 *
 * Without a UAR doorbell the send counter goes through the NODNIC register instead.
 */
static
VOID
Mlx5RingDoorbell(
    _In_ PMLX5_ADAPTER Adapter,
    _In_ ULONG Queue)
{
    PULONG Record;
    ULONG Value;

    Adapter->DoorbellCounter[Queue]++;

    if (Queue == MLX5_QUEUE_SEND && Adapter->TxDoorbell == NULL)
    {
        Mlx5NodnicWrite(&Adapter->Gateway, NODNIC_SEND_RING + NODNIC_RING_DOORBELL,
                        (ULONG)Adapter->DoorbellCounter[Queue] << 8);
        return;
    }

    /* The receive counter sits in the first dword of its record, the send one in the second */
    Record = &Adapter->DoorbellRecord[Queue][Queue];
    MlxCopySwapped(&Value, Record, sizeof(Value));
    Value = (Value & 0xFFFF0000) | Adapter->DoorbellCounter[Queue];
    MlxCopySwapped(Record, &Value, sizeof(Value));
    KeMemoryBarrier();
}

/**
 * @brief Reaps completions: send buffers go back on the free list, receive
 * slots get their length or the error marker.
 */
static
VOID
Mlx5ServiceCq(
    _In_ PMLX5_ADAPTER Adapter)
{
    ULONG Cqe[MLX5_CQ_ENTRY_SIZE / sizeof(ULONG)];
    ULONG OpOwn;
    ULONG Opcode;
    ULONG Counter;
    PVOID Buffer;
    ULONG Length;

    RtlZeroMemory(Cqe, sizeof(Cqe));
    Mlx5ReadCqe(Adapter, Adapter->CqConsumer, Cqe);

    while ((Cqe[MLX5_CQE_OP_OWN] & MLX5_CQE_OWNER) != Adapter->CqOwner)
    {
        OpOwn = Cqe[MLX5_CQE_OP_OWN];
        Opcode = (OpOwn & 0xFF) >> MLX5_CQE_OPCODE_SHIFT;
        Counter = OpOwn >> MLX5_CQE_COUNTER_SHIFT;

        if (Opcode == MLX5_CQE_REQ || Opcode == MLX5_CQE_REQ_ERR)
        {
            Buffer = Adapter->TxInFlight[Counter & (Adapter->SqSize - 1)];
            *(PVOID *)Buffer = Adapter->TxFreeList;
            Adapter->TxFreeList = Buffer;
            Mlx5Stats.OutstandingSendBuffers--;
            Mlx5Stats.OutstandingSends--;
        }
        else if (Opcode == MLX5_CQE_RESP_SEND || Opcode == MLX5_CQE_RESP_ERR)
        {
            Length = Cqe[MLX5_CQE_BYTE_COUNT] & 0xFFFF;
            if (Length > MLX_PACKET_SIZE)
                Length = MLX5_RX_ERROR;

            Adapter->RxLength[Counter & (Adapter->RqSize - 1)] = (USHORT)Length;
        }

        if (++Adapter->CqConsumer >= Adapter->CqSize)
        {
            Adapter->CqConsumer = 0;
            Adapter->CqOwner ^= 1;
        }

        Mlx5ReadCqe(Adapter, Adapter->CqConsumer, Cqe);
    }
}

/* Tracing ********************************************************************/

static
PCHAR
Mlx5AppendString(
    _Inout_ PCHAR Out,
    _In_ PCSTR Text)
{
    while (*Text != ANSI_NULL)
        *Out++ = *Text++;

    *Out = ANSI_NULL;
    return Out;
}

static
PCHAR
Mlx5AppendHex(
    _Inout_ PCHAR Out,
    _In_ ULONG Value)
{
    CHAR Digits[8];
    ULONG Count = 0;
    ULONG Nibble;

    do
    {
        Nibble = Value & 0xF;
        Digits[Count++] = (CHAR)((Nibble < 10) ? ('0' + Nibble) : ('A' + Nibble - 10));
        Value >>= 4;
    } while (Value != 0 && Count < sizeof(Digits));

    while (Count != 0)
        *Out++ = Digits[--Count];

    *Out = ANSI_NULL;
    return Out;
}

static
PCSTR
Mlx5CqeName(
    _In_ ULONG Opcode)
{
    switch (Opcode)
    {
        case MLX5_CQE_REQ:
            return "REQUESTOR";
        case MLX5_CQE_RESP_SEND:
            return "RESPONDER_SEND";
        case MLX5_CQE_REQ_ERR:
            return "REQUESTOR_ERROR";
        case MLX5_CQE_RESP_ERR:
            return "RESPONDER_ERROR";
        default:
            return "<something we don't handle>";
    }
}

static
VOID
Mlx5TraceCq(
    _In_ PMLX5_ADAPTER Adapter,
    _In_ PCSTR Title)
{
    ULONG Cqe[MLX5_CQ_ENTRY_SIZE / sizeof(ULONG)];
    PCHAR Out;
    ULONG Index;

    RtlZeroMemory(Cqe, sizeof(Cqe));
    MLX_TRACE("%s\n\r\n", Title);

    for (Index = 0; Index < Adapter->CqSize; Index++)
    {
        Mlx5ReadCqe(Adapter, Index, Cqe);

        Out = Mlx5AppendString(Mlx5TraceLine, (Index == Adapter->CqConsumer) ? "--> " : "    ");
        Out = Mlx5AppendHex(Out, Index);
        Out = Mlx5AppendString(Out, ":  ");
        if ((Cqe[MLX5_CQE_OP_OWN] & MLX5_CQE_OWNER) == Adapter->CqOwner)
            Mlx5AppendString(Out, "[hardware]");
        else
            Mlx5AppendString(Out, Mlx5CqeName((Cqe[MLX5_CQE_OP_OWN] & 0xFF) >> MLX5_CQE_OPCODE_SHIFT));

        MLX_TRACE("%s\r\n", Mlx5TraceLine);
    }
}

static
VOID
Mlx5TraceHealthBuffer(
    _In_ PMLX5_ADAPTER Adapter,
    _In_ UCHAR Syndrome,
    _In_ PCSTR Title)
{
    PMLX5_GATEWAY Gateway = &Adapter->Gateway;
    ULONG Value = 0;
    ULONG Index;

    MLX_TRACE("%s\n\r\n", Title);

    /* Syndrome 1 is a firmware assert, its variables come first */
    if (Syndrome == 1)
    {
        for (Index = 0; Index < MLX5_HEALTH_ASSERT_VARS; Index++)
        {
            Mlx5HealthRead(Gateway, MLX5_HEALTH_ASSERT_VAR0 + (Index * sizeof(ULONG)), &Value);
            MLX_TRACE("assert_var%d:  %08x\r\n", (INT)Index, Value);
        }

        Mlx5HealthRead(Gateway, MLX5_HEALTH_ASSERT_EXISTPTR, &Value);
        MLX_TRACE("assert_existptr:  %08x\r\n", Value);
        Mlx5HealthRead(Gateway, MLX5_HEALTH_ASSERT_CALLRA, &Value);
        MLX_TRACE("assert_callra:  %08x\r\n", Value);
    }

    Mlx5HealthRead(Gateway, MLX5_HEALTH_FW_VERSION, &Value);
    MLX_TRACE("fw_version:  %08x\r\n", Value);
    Mlx5HealthRead(Gateway, MLX5_HEALTH_HW_ID, &Value);
    MLX_TRACE("hw_id:  %08x\r\n", Value);
    Mlx5HealthRead(Gateway, MLX5_HEALTH_RECOVERY, &Value);
    MLX_TRACE("recovery flow required:  %s\n\r\n", (Value & 0x80000000) ? "TRUE" : "FALSE");
    Mlx5HealthRead(Gateway, MLX5_HEALTH_SYNDROME, &Value);
    MLX_TRACE("irisc_index:  %02x\tsynd:  %02x\text_synd:  %04x\n\r\n",
              Value >> 24, (Value >> 16) & 0xFF, Value & 0xFFFF);
}

/**
 * @brief Dumps what the card says about its own health.
 *
 * The external syndrome comes from the health counter word, the internal one
 * from the health buffer. A mismatch is worth a full dump.
 */
static
VOID
Mlx5TraceCardHealth(
    _In_ PMLX5_ADAPTER Adapter,
    _In_ PCSTR Title)
{
    PMLX5_GATEWAY Gateway = &Adapter->Gateway;
    ULONG Health = 0;
    ULONG Internal = 0;
    ULONG Event = 0;
    ULONG Counter;
    UCHAR Syndrome;

    MLX_TRACE("%s\n\r\n", Title);

    if (Mlx5GatewayRead(Gateway, MLX5_INIT_HEALTH_COUNTER, &Health))
    {
        Syndrome = (UCHAR)(Health >> 24);
        Counter = Health & 0xFFFFFF;

        if (Mlx5Stats.LastHealthCounter != 0 && Counter == Mlx5Stats.LastHealthCounter)
            MLX_TRACE("Card Counter appears to be stuck!\r\n");

        Mlx5Stats.LastHealthCounter = Counter;
        if (Syndrome != 0)
        {
            MLX_TRACE("We've got a health syndrome of %02x!\n\r\n", Syndrome);
            Mlx5TraceHealthBuffer(Adapter, Syndrome, "Here's the health buffer:");
        }

        if (Mlx5HealthRead(Gateway, MLX5_HEALTH_SYNDROME, &Internal) && Syndrome != (UCHAR)(Internal >> 16))
        {
            MLX_TRACE("The two syndromes don't match!  external = %02x, internal = %02x\n\r\n",
                      Syndrome, (Internal >> 16) & 0xFF);
            if (Syndrome == 0)
                Mlx5TraceHealthBuffer(Adapter, (UCHAR)(Internal >> 16), "Looking at the full health buffer...");
        }
    }

    Mlx5NodnicRead(Gateway, NODNIC_PORT_STATE, &Event);
    if (Event & NODNIC_PORT_RESET_NEEDED)
        MLX_TRACE("Event word says a driver reset is needed!\r\n");
}

static
VOID
Mlx5TraceStatus(
    _In_ PMLX5_ADAPTER Adapter,
    _In_ PCSTR Title)
{
    MLX_TRACE("%s\n\r\n", Title);
    MLX_TRACE("OutstandingSendBuffers:  %d\r\n", Mlx5Stats.OutstandingSendBuffers);
    MLX_TRACE("OutstandingSends:  %d\r\n", Mlx5Stats.OutstandingSends);
    Mlx5TraceCardHealth(Adapter, "Looking for card health problems...");
    Mlx5TraceCq(Adapter, "Here's the CQ:");
}

/* Bring-up *******************************************************************/

/**
 * @brief Checks the NODNIC revision and features and reads the ring limits.
 */
static
BOOLEAN
Mlx5ProbeNodnic(
    _In_ PMLX5_ADAPTER Adapter)
{
    struct _DEBUG_DEVICE_DESCRIPTOR *Device = Adapter->KdNet->Device;
    PMLX5_GATEWAY Gateway = &Adapter->Gateway;
    PDEBUG_DEVICE_ADDRESS Bar;
    ULONG UarIndex, LogUarPage;
    ULONG Value = 0;
    ULONG Entries;

    Mlx5NodnicRead(Gateway, NODNIC_DEVICE, &Value);
    if ((Value >> 24) != NODNIC_DEVICE_REVISION)
        return MlxFail(L"Unexpected NODNIC revision found in card, giving up.");

    if (!(Value & NODNIC_DEVICE_PROMISCUOUS))
        return MlxFail(L"Promiscuous mode not supported, giving up.");

    if (((Value >> 16) & 0xFF) != NODNIC_DEVICE_FORMAT)
        return MlxFail(L"Wrong hardware format found in card, giving up.");

    Mlx5NodnicRead(Gateway, NODNIC_FEATURES, &Value);
    if (!(Value & NODNIC_FEATURE_DBR_ADDRESS))
        return MlxFail(L"support_dbr_addr bit is not set!  We require this feature.  Giving up.");

    Adapter->TxDoorbell = NULL;
    if (Value & NODNIC_FEATURE_UAR_DOORBELL)
    {
        UarIndex = 0;
        LogUarPage = 0;
        Mlx5NodnicRead(Gateway, NODNIC_UAR_INDEX, &UarIndex);
        Mlx5NodnicRead(Gateway, NODNIC_LOG_UAR_PAGE, &LogUarPage);

        Bar = &Device->BaseAddress[0];
        if (!Bar->Valid || Bar->Type != CmResourceTypeMemory || Bar->TranslatedAddress == NULL)
            return MlxFail(L"Could not set uar doorbell address.");

        Adapter->TxDoorbell = (PULONG)(Bar->TranslatedAddress + (ULONG)((1UL << LogUarPage) * UarIndex) +
                                       NODNIC_UAR_DOORBELL_OFFSET);
    }

    /* The working buffer bounds both rings */
    Mlx5NodnicRead(Gateway, NODNIC_RING_LOG_SIZE, &Value);
    Entries = 1UL << ((Value >> 24) & 0x1F);
    Adapter->SqSize = min(Entries / MLX5_SQ_ENTRY_SIZE, MLX5_SQ_MAX_ENTRIES);
    Adapter->RqSize = min(Entries / MLX5_RQ_ENTRY_SIZE, MLX5_RQ_MAX_ENTRIES);

    /* Only reported, the bring-up carries on */
    Mlx5NodnicRead(Gateway, NODNIC_CQE_FORMAT, &Value);
    if ((Value >> 28) != NODNIC_CQE_FORMAT_V1)
        MlxFail(L"Wrong cqe format found in card, giving up.");

    Mlx5NodnicRead(Gateway, NODNIC_MEMORY_KEY, &Adapter->MemoryKey);
    return TRUE;
}

static
BOOLEAN
Mlx5SetRing(
    _In_ PMLX5_ADAPTER Adapter,
    _In_ ULONG Ring,
    _In_ PVOID Buffer,
    _In_ ULONG LogSize)
{
    PHYSICAL_ADDRESS Address = KdGetPhysicalAddress(Buffer);

    return Mlx5NodnicWrite(&Adapter->Gateway, Ring + NODNIC_RING_ADDRESS_HIGH, Address.HighPart) &&
           Mlx5NodnicWrite(&Adapter->Gateway, Ring + NODNIC_RING_ADDRESS_LOW, Address.LowPart | LogSize);
}

static
VOID
Mlx5FillReceiveQueue(
    _In_ PMLX5_ADAPTER Adapter)
{
    PHYSICAL_ADDRESS Address;
    ULONG Wqe[MLX5_RQ_ENTRY_SIZE / sizeof(ULONG)];
    ULONG Index;

    for (Index = 0; Index < Adapter->RqSize; Index++)
    {
        Adapter->RxLength[Index] = MLX5_RX_EMPTY;

        Address = KdGetPhysicalAddress(Adapter->RxBuffer[Index]);
        Wqe[0] = MLX_PACKET_SIZE;
        Wqe[1] = Adapter->MemoryKey;
        Wqe[2] = Address.HighPart;
        Wqe[3] = Address.LowPart;
        MlxCopySwapped(Adapter->Rq[Index], Wqe, sizeof(Wqe));
        KeMemoryBarrier();
    }

    Adapter->RxConsumer = 0;
    Adapter->RqProducer = 0;
    Adapter->DoorbellCounter[MLX5_QUEUE_RECEIVE] = (USHORT)(Adapter->RqSize - 1);
}

/**
 * @brief Chains every send buffer onto the free list and invalidates the send ring.
 */
static
VOID
Mlx5ResetSendQueue(
    _In_ PMLX5_ADAPTER Adapter)
{
    ULONG Wqe[MLX5_SQ_ENTRY_SIZE / sizeof(ULONG)];
    ULONG Index;

    for (Index = 0; Index + 1 < Adapter->SqSize; Index++)
        *(PVOID *)Adapter->TxBuffer[Index] = Adapter->TxBuffer[Index + 1];

    *(PVOID *)Adapter->TxBuffer[Index] = NULL;
    Adapter->TxFreeList = Adapter->TxBuffer[0];
    Adapter->WqeCounter = 0;
    Adapter->SqProducer = 0;
    Adapter->DoorbellCounter[MLX5_QUEUE_SEND] = 0;

    RtlFillMemory(Wqe, sizeof(Wqe), 0xFF);
    for (Index = 0; Index < Adapter->SqSize; Index++)
    {
        MlxCopySwapped(Adapter->Sq[Index], Wqe, sizeof(Wqe));
        KeMemoryBarrier();
    }
}

static
VOID
Mlx5ReportMac(
    _In_ PMLX5_ADAPTER Adapter)
{
    PKDNET_SHARED_DATA KdNet = Adapter->KdNet;
    ULONG Value = 0;
    ULONG Index;

    Mlx5NodnicRead(&Adapter->Gateway, NODNIC_MAC_HIGH, &Value);
    KdNet->TargetMacAddress[0] = (UCHAR)(Value >> 8);
    KdNet->TargetMacAddress[1] = (UCHAR)Value;

    Mlx5NodnicRead(&Adapter->Gateway, NODNIC_MAC_LOW, &Value);
    for (Index = 0; Index < 4; Index++)
        KdNet->TargetMacAddress[2 + Index] = (UCHAR)(Value >> (8 * (3 - Index)));

    KdNet->LinkSpeed = 100000;
    KdNet->LinkDuplex = 1;
}

/**
 * @brief Hands the rings to the NODNIC port, opens it and waits for the link.
 */
static
BOOLEAN
Mlx5OpenPort(
    _In_ PMLX5_ADAPTER Adapter)
{
    static const ULONG Rings[MLX5_QUEUES] = { NODNIC_RECEIVE_RING, NODNIC_SEND_RING };
    PMLX5_GATEWAY Gateway = &Adapter->Gateway;
    PHYSICAL_ADDRESS Address;
    ULONG Value = 0;
    ULONG LogSize;
    ULONG Queue;
    ULONG Tries;

    Mlx5NodnicRead(Gateway, NODNIC_PORT_STATE, &Value);
    if (!(Value & NODNIC_PORT_ETHERNET))
        return MlxFail(L"Port 1 is Infiniband, not Ethernet!");

    Mlx5ReportMac(Adapter);

    LogSize = Mlx5Log2Exact(Adapter->SqSize * MLX5_SQ_ENTRY_SIZE);
    if (LogSize == MAXULONG)
        return MlxFail(L"send queue is not a power-of-2 size!");

    Mlx5SetRing(Adapter, NODNIC_SEND_RING, Adapter->Sq, LogSize);

    LogSize = Mlx5Log2Exact(Adapter->RqSize * MLX5_RQ_ENTRY_SIZE);
    if (LogSize == MAXULONG)
        return MlxFail(L"receive queue is not a power-of-2 size!");

    Mlx5SetRing(Adapter, NODNIC_RECEIVE_RING, Adapter->Rq, LogSize);

    for (Queue = 0; Queue < MLX5_QUEUES; Queue++)
    {
        RtlZeroMemory(Adapter->DoorbellRecord[Queue], sizeof(Adapter->DoorbellRecord[Queue]));
        Address = KdGetPhysicalAddress(Adapter->DoorbellRecord[Queue]);
        Mlx5NodnicWrite(Gateway, Rings[Queue] + NODNIC_RING_DBR_LOW, Address.LowPart);
        Mlx5NodnicWrite(Gateway, Rings[Queue] + NODNIC_RING_DBR_HIGH, Address.HighPart);
    }

    /* The card asks for its CQ size through the low bits of the address register */
    Mlx5NodnicRead(Gateway, NODNIC_CQ_ADDRESS_LOW, &Value);
    LogSize = Value & 0xFF;
    Adapter->CqSize = 1UL << (Value & 31);
    if (Adapter->CqSize > MLX5_CQ_MAX_ENTRIES)
        return MlxFail(L"card is asking for a bigger cq than we can provide.");

    Address = KdGetPhysicalAddress(Adapter->Cq);
    Mlx5NodnicWrite(Gateway, NODNIC_CQ_ADDRESS_HIGH, Address.HighPart);
    Mlx5NodnicWrite(Gateway, NODNIC_CQ_ADDRESS_LOW, (Address.LowPart & ~(PAGE_SIZE - 1)) | (LogSize & 0x3F));
    Mlx5NodnicRead(Gateway, NODNIC_DEVICE, &Value);

    Address = KdGetPhysicalAddress(Adapter->Eq);
    Mlx5NodnicWrite(Gateway, NODNIC_EQ_ADDRESS_HIGH, Address.HighPart);
    Mlx5NodnicWrite(Gateway, NODNIC_EQ_ADDRESS_LOW, Address.LowPart & ~(PAGE_SIZE - 1));
    Mlx5NodnicWrite(Gateway, NODNIC_EQ_CONFIG, 0);

    Mlx5NodnicRead(Gateway, NODNIC_PORT_CONTROL, &Value);
    Value |= NODNIC_PORT_OPEN;
    Mlx5NodnicWrite(Gateway, NODNIC_PORT_CONTROL, Value);
    Value |= NODNIC_PORT_ENABLE;
    Mlx5NodnicWrite(Gateway, NODNIC_PORT_CONTROL, Value);

    for (Tries = 0; ; )
    {
        Mlx5NodnicRead(Gateway, NODNIC_PORT_STATE, &Value);
        if ((Value & NODNIC_PORT_STATE_MASK) == NODNIC_PORT_STATE_ACTIVE)
        {
            Mlx5NodnicRead(Gateway, NODNIC_SQ_NUMBER, &Adapter->SqNumber);
            return TRUE;
        }

        if ((Value & NODNIC_PORT_STATE_MASK) != NODNIC_PORT_STATE_DOWN)
            return MlxFail(L"Found port to be in some unknown or unexpected state.  Giving up.");

        KeStallExecutionProcessor(NODNIC_PORT_POLL_US);
        if (++Tries >= NODNIC_PORT_POLL_COUNT)
        {
            Mlx5HealthRead(Gateway, MLX5_HEALTH_SYNDROME, &Value);
            return MlxFail(L"Found port to still be down after bringing it up.  Giving up.");
        }
    }
}

NTSTATUS
NTAPI
Mlx5InitializeController(
    _In_ PKDNET_SHARED_DATA KdNet)
{
    ULONG Cqe[MLX5_CQ_ENTRY_SIZE / sizeof(ULONG)];
    PMLX5_ADAPTER Adapter;
    ULONG Index;

    if (KdNet->Device->VendorID != MLX_PCI_VENDOR_ID)
    {
        MlxFail(L"Not a Mellanox device.");
        return STATUS_NO_SUCH_DEVICE;
    }

    if (!Mlx5IsSupported(KdNet->Device))
    {
        MlxFail(L"Not a supported Mellanox device.");
        return STATUS_NO_SUCH_DEVICE;
    }

    Adapter = KdNet->Hardware;
    Adapter->KdNet = KdNet;

    if (!Mlx5GatewayOpen(KdNet->Device->Bus, KdNet->Device->Slot, &Adapter->Gateway))
    {
        MlxFail(L"Could not initialize No Dram Nic");
        MLX_TRACE("Failed initialization:  couldn't init nodnic\n\r\n");
        return STATUS_UNSUCCESSFUL;
    }

    if (!Mlx5ProbeNodnic(Adapter))
    {
        MlxFail(L"Could not initialize Adapter");
        MLX_TRACE("Failed initialization:  couldn't init Adapter\n\r\n");
        return STATUS_UNSUCCESSFUL;
    }

    /* Every CQE starts out owned by hardware */
    RtlZeroMemory(Cqe, sizeof(Cqe));
    Cqe[MLX5_CQE_OP_OWN] = MLX5_CQE_OWNER;
    for (Index = 0; Index < MLX5_CQ_MAX_ENTRIES; Index++)
    {
        MlxCopySwapped(Adapter->Cq[Index], Cqe, sizeof(Cqe));
        KeMemoryBarrier();
    }

    Adapter->CqConsumer = 0;
    Adapter->CqOwner = MLX5_CQE_OWNER;

    Mlx5FillReceiveQueue(Adapter);
    Mlx5ResetSendQueue(Adapter);

    if (!Mlx5OpenPort(Adapter))
    {
        MLX_TRACE("Failed initialization:  couldn't init port\n\r\n");
        return STATUS_UNSUCCESSFUL;
    }

    Mlx5RingDoorbell(Adapter, MLX5_QUEUE_RECEIVE);
    MLX_TRACE("Initialization succeeded.\n\r\n");
    return STATUS_SUCCESS;
}

VOID
NTAPI
Mlx5ShutdownController(
    _In_ PVOID Context)
{
    PMLX5_ADAPTER Adapter = Context;
    ULONG Value = 0;

    Mlx5NodnicRead(&Adapter->Gateway, NODNIC_PORT_CONTROL, &Value);
    Value &= ~NODNIC_PORT_OPEN;
    Mlx5NodnicWrite(&Adapter->Gateway, NODNIC_PORT_CONTROL, Value);
    Mlx5GatewayClose(&Adapter->Gateway);
    MLX_TRACE("Shutdown done.\n\r\n");
}

/* Packet path ****************************************************************/

static
VOID
Mlx5NoteTxFailure(
    _In_ PMLX5_ADAPTER Adapter)
{
    if (Mlx5Stats.ConsecutiveFailures == 0)
    {
        Mlx5TraceStatus(Adapter, "WE JUST FAILED!");
        Mlx5Stats.ConsecutiveFailures++;
        return;
    }

    if (Mlx5Stats.ConsecutiveFailures++ == MLX5_FAILURE_TRACE_PERIOD - 1)
        Mlx5TraceStatus(Adapter, "10 failures later...");
}

NTSTATUS
NTAPI
Mlx5GetTxPacket(
    _In_ PVOID Context,
    _Out_ PULONG Handle)
{
    PMLX5_ADAPTER Adapter = Context;
    PUCHAR Buffer = Adapter->TxFreeList;

    if (Buffer == NULL)
    {
        Mlx5NoteTxFailure(Adapter);
        Mlx5Stats.NoTxPacketsAvailable++;
        return STATUS_IO_TIMEOUT;
    }

    Mlx5Stats.ConsecutiveFailures = 0;
    Mlx5Stats.GetTxPacket++;
    Adapter->TxFreeList = *(PVOID *)Buffer;
    *Handle = (ULONG)((Buffer - &Adapter->TxBuffer[0][0]) / MLX_PACKET_SIZE) | TRANSMIT_HANDLE;
    Mlx5Stats.OutstandingSendBuffers++;
    return STATUS_SUCCESS;
}

/**
 * @brief Posts one frame with its first 16 bytes inlined in the Ethernet segment.
 */
NTSTATUS
NTAPI
Mlx5SendTxPacket(
    _In_ PVOID Context,
    _In_ ULONG Handle,
    _In_ ULONG Length)
{
    PMLX5_ADAPTER Adapter = Context;
    ULONG Wqe[MLX5_SQ_ENTRY_SIZE / sizeof(ULONG)];
    PUCHAR Frame;
    PHYSICAL_ADDRESS Address;

    Mlx5Stats.SendTxPacket++;
    Mlx5ServiceCq(Adapter);

    Frame = Adapter->TxBuffer[MLX_HANDLE_INDEX(Handle)];
    RtlZeroMemory(Wqe, sizeof(Wqe));

    /* Control segment */
    Wqe[0] = ((ULONG)Adapter->WqeCounter++ << 8) | MLX5_WQE_OPCODE_SEND;
    Wqe[1] = (Adapter->SqNumber << 8) | MLX5_WQE_DS_COUNT;
    Wqe[2] = MLX5_WQE_CQ_UPDATE;

    /* Ethernet segment, inline header size and the header itself */
    Wqe[7] = (MLX5_INLINE_HEADER_SIZE << 16) | ((ULONG)Frame[0] << 8) | Frame[1];
    Wqe[8] = Mlx5ReadBe32(&Frame[2]);
    Wqe[9] = Mlx5ReadBe32(&Frame[6]);
    Wqe[10] = Mlx5ReadBe32(&Frame[10]);
    Wqe[11] = ((ULONG)Frame[14] << 24) | ((ULONG)Frame[15] << 16);

    /* Data segment for the rest */
    Address = KdGetPhysicalAddress(Frame + MLX5_INLINE_HEADER_SIZE);
    Wqe[12] = (Length - MLX5_INLINE_HEADER_SIZE) & 0x7FFFFFFF;
    Wqe[13] = Adapter->MemoryKey;
    Wqe[14] = Address.HighPart;
    Wqe[15] = Address.LowPart;

    MlxCopySwapped(Adapter->Sq[Adapter->SqProducer], Wqe, sizeof(Wqe));
    KeMemoryBarrier();
    Adapter->TxInFlight[Adapter->SqProducer] = Frame;

    Mlx5RingDoorbell(Adapter, MLX5_QUEUE_SEND);
    if (Adapter->TxDoorbell != NULL)
    {
        WRITE_REGISTER_ULONG(&Adapter->TxDoorbell[0], RtlUlongByteSwap(Wqe[0]));
        WRITE_REGISTER_ULONG(&Adapter->TxDoorbell[1], RtlUlongByteSwap(Wqe[1]));
    }

    if (++Adapter->SqProducer == Adapter->SqSize)
        Adapter->SqProducer = 0;

    Mlx5Stats.OutstandingSends++;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
Mlx5GetRxPacket(
    _In_ PVOID Context,
    _Out_ PULONG Handle,
    _Out_ PVOID *Packet,
    _Out_ PULONG Length)
{
    PMLX5_ADAPTER Adapter = Context;
    USHORT Size;
    ULONG Index;

    for (;;)
    {
        Mlx5Stats.GetRxPacket++;
        Mlx5ServiceCq(Adapter);

        Index = Adapter->RxConsumer;
        Size = Adapter->RxLength[Index];
        if (Size == MLX5_RX_EMPTY)
            return STATUS_IO_TIMEOUT;

        Adapter->RxConsumer = (Index + 1 < Adapter->RqSize) ? Index + 1 : 0;
        if (Size != MLX5_RX_ERROR)
            break;

        MLX_TRACE("%s:  RECEIVE_ERROR_MARKER\n\r\n", __FUNCTION__);
        Mlx5ReleaseRxPacket(Adapter, Index);
    }

    *Handle = Index;
    *Packet = Adapter->RxBuffer[Index];
    *Length = Size;
    return STATUS_SUCCESS;
}

VOID
NTAPI
Mlx5ReleaseRxPacket(
    _In_ PVOID Context,
    _In_ ULONG Handle)
{
    PMLX5_ADAPTER Adapter = Context;
    ULONG Wqe[MLX5_RQ_ENTRY_SIZE / sizeof(ULONG)];
    PHYSICAL_ADDRESS Address;
    PUCHAR Slot;

    if (Handle & HANDLE_FLAGS)
        return;

    Mlx5Stats.ReleaseRxPacket++;
    Adapter->RxLength[Handle] = MLX5_RX_EMPTY;

    /* Repost the buffer at the producer slot, which need not be its own */
    Slot = Adapter->Rq[Adapter->RqProducer];
    MlxCopySwapped(Wqe, Slot, sizeof(Wqe));
    Address = KdGetPhysicalAddress(Adapter->RxBuffer[Handle]);
    Wqe[2] = Address.HighPart;
    Wqe[3] = Address.LowPart;
    MlxCopySwapped(Slot, Wqe, sizeof(Wqe));
    KeMemoryBarrier();

    if (++Adapter->RqProducer >= Adapter->RqSize)
        Adapter->RqProducer = 0;

    Mlx5RingDoorbell(Adapter, MLX5_QUEUE_RECEIVE);
}

PVOID
NTAPI
Mlx5GetPacketAddress(
    _In_ PVOID Context,
    _In_ ULONG Handle)
{
    PMLX5_ADAPTER Adapter = Context;

    if (Handle & TRANSMIT_HANDLE)
        return Adapter->TxBuffer[MLX_HANDLE_INDEX(Handle)];

    return Adapter->RxBuffer[MLX_HANDLE_INDEX(Handle)];
}

ULONG
NTAPI
Mlx5GetPacketLength(
    _In_ PVOID Context,
    _In_ ULONG Handle)
{
    PMLX5_ADAPTER Adapter = Context;

    if (Handle & TRANSMIT_HANDLE)
        return MLX_PACKET_SIZE;

    return Adapter->RxLength[MLX_HANDLE_INDEX(Handle)];
}
