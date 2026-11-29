/*
 * PROJECT:     ReactOS MediaTek KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     MediaTek MTU3 USB device controller driven by polling
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kd5143.h"

/* Device MAC registers, the first DBG2 window */
#define U3D_LV1ISR                  0x0000
#define U3D_LV1IER                  0x0004
#define U3D_LV1IESR                 0x0008
#define U3D_LV1IECR                 0x000C
#define U3D_EPISR                   0x0080
#define U3D_EPIER                   0x0084
#define U3D_EPIESR                  0x0088
#define U3D_EPIECR                  0x008C
#define U3D_EP0CSR                  0x0100
#define U3D_RXCOUNT0                0x0108
#define U3D_TXCSR0(Ep)              (0x0100 + (Ep) * 16)
#define U3D_TXCSR1(Ep)              (0x0104 + (Ep) * 16)
#define U3D_TXCSR2(Ep)              (0x0108 + (Ep) * 16)
#define U3D_RXCSR0(Ep)              (0x0200 + (Ep) * 16)
#define U3D_RXCSR1(Ep)              (0x0204 + (Ep) * 16)
#define U3D_RXCSR2(Ep)              (0x0208 + (Ep) * 16)
#define U3D_RXCSR3(Ep)              (0x020C + (Ep) * 16)
#define U3D_FIFO(Ep)                (0x0300 + (Ep) * 16)
#define U3D_QCR1                    0x0404
#define U3D_QCR3                    0x040C
#define U3D_QFCR                    0x0428
#define U3D_TXQHIAR(Ep)             (0x0480 + (Ep) * 4)
#define U3D_RXQHIAR(Ep)             (0x04C0 + (Ep) * 4)
#define U3D_TXQCSR(Ep)              (0x0500 + (Ep) * 16)
#define U3D_TXQSAR(Ep)              (0x0504 + (Ep) * 16)
#define U3D_TXQCPR(Ep)              (0x0508 + (Ep) * 16)
#define U3D_RXQCSR(Ep)              (0x0600 + (Ep) * 16)
#define U3D_RXQSAR(Ep)              (0x0604 + (Ep) * 16)
#define U3D_RXQCPR(Ep)              (0x0608 + (Ep) * 16)
#define U3D_QISAR0                  0x0700
#define U3D_QIER0                   0x0704
#define U3D_QIESR0                  0x0708
#define U3D_QIECR0                  0x070C
#define U3D_QISAR1                  0x0710
#define U3D_QIER1                   0x0714
#define U3D_QIESR1                  0x0718
#define U3D_QIECR1                  0x071C
#define U3D_TQERRIR0                0x0780
#define U3D_TQERRIESR0              0x0788
#define U3D_TQERRIECR0              0x078C
#define U3D_RQERRIR0                0x07C0
#define U3D_RQERRIESR0              0x07C8
#define U3D_RQERRIECR0              0x07CC
#define U3D_RQERRIR1                0x07D0
#define U3D_RQERRIESR1              0x07D8
#define U3D_RQERRIECR1              0x07DC
#define U3D_DEVICE_CONF             0x0800
#define U3D_EP_RST                  0x0804
#define U3D_DEV_LINK_INTR_ENABLE    0x0850
#define U3D_DEV_LINK_INTR           0x0854
#define U3D_MISC_CTRL               0x0C84
#define U3D_LTSSM_CTRL              0x1410
#define U3D_USB3_CONFIG             0x141C
#define U3D_LTSSM_INTR_ENABLE       0x153C
#define U3D_LTSSM_INTR              0x1540
#define U3D_U3U2_SWITCH_CTRL        0x1570
#define U3D_LINK_POWER_CONTROL      0x1610
#define U3D_POWER_MANAGEMENT        0x2404
#define U3D_USB2_TEST_MODE          0x2414
#define U3D_COMMON_USB_INTR_ENABLE  0x2418
#define U3D_COMMON_USB_INTR         0x241C
#define U3D_LINK_RESET_INFO         0x2424

/* IP power and port control, the second DBG2 window */
#define U3D_SSUSB_IP_PW_CTRL0       0x0000
#define U3D_SSUSB_IP_PW_CTRL1       0x0004
#define U3D_SSUSB_IP_PW_CTRL2       0x0008
#define U3D_SSUSB_IP_PW_STS1        0x0010
#define U3D_SSUSB_IP_PW_STS2        0x0014
#define U3D_SSUSB_IP_DEV_CAP        0x0028
#define U3D_SSUSB_U3_CTRL_0P        0x0030
#define U3D_SSUSB_U2_CTRL_0P        0x0050
#define U3D_SSUSB_DEV_RST_CTRL      0x0098

/* U3D_LV1ISR */
#define BMU_INTR                    0x00000001
#define QMU_INTR                    0x00000002
#define MAC3_INTR                   0x00000004
#define MAC2_INTR                   0x00000010
#define EP_CTRL_INTR                0x00000020
#define LV1_ENABLED_INTRS           0x00000037

/* U3D_EP0CSR, the bits a plain write would clear are masked out of read values */
#define EP0_RXPKTRDY                0x00010000
#define EP0_SETUPPKTRDY             0x00020000
#define EP0_TXPKTRDY                0x00040000
#define EP0_DATAEND                 0x00080000
#define EP0_DPHTX                   0x00100000
#define EP0_SENTSTALL               0x00400000
#define EP0_SENDSTALL               0x02000000
#define EP0_MAXPKTSZ_MASK           0x000003FF
#define EP0_W1C_BITS                (EP0_RXPKTRDY | EP0_SETUPPKTRDY | EP0_SENTSTALL)
#define EP0_KEEP_ON_ENABLE          0x8FBCFC00
#define EP0_KEEP_ON_READ            (~(EP0_SETUPPKTRDY | EP0_SENTSTALL))
#define EP0_KEEP_ON_OUT_SETUP       (~(EP0_RXPKTRDY | EP0_DPHTX | EP0_SENTSTALL))
#define EP0_KEEP_ON_UNSTALL         (~(EP0_RXPKTRDY | EP0_SETUPPKTRDY | EP0_SENDSTALL))

/* U3D_TXCSR0 and U3D_RXCSR0 */
#define EP_RXPKTRDY                 0x00010000
#define EP_SENDSTALL                0x00200000
#define EP_SENTSTALL                0x00400000
#define EP_DMAREQEN                 0x20000000
#define EP_MAX_PACKET_MASK          0x000007FF

/* U3D_TXCSR1 and U3D_RXCSR1 */
#define EP_SLOT_ONE                 0x00000100
#define EP_BURST_MASK               0x0000000F

/* U3D_TXCSR2 and U3D_RXCSR2: FIFO address in 16 byte units and segment size as a power of two */
#define EP_FIFOADDR_MASK            0x00001FFF
#define EP_FIFOSEGSIZE(Log2)        ((ULONG)(Log2) << 16)

/* U3D_RXCSR3 */
#define EP_RX_COUNT(Value)          (((Value) >> 16) & 0x7FF)

/* U3D_TXQCSR and U3D_RXQCSR */
#define QMU_Q_START                 0x00000001
#define QMU_Q_RESUME                0x00000002
#define QMU_Q_STOP                  0x00000004
#define QMU_Q_ACTIVE                0x00008000

/* U3D_QHIAR: bits 32 to 35 of the start and of the current GPD address */
#define QMU_START_ADDR_HI_MASK      0x0000000F
#define QMU_CUR_ADDR_HI(Value)      (((Value) >> 8) & 0xF)

/* U3D_QISAR0, U3D_QIESR0: done bits, transmit queues low and receive queues high */
#define QMU_TX_DONE(Ep)             (1UL << (Ep))
#define QMU_RX_DONE(Ep)             (0x10000UL << (Ep))

/* U3D_QISAR1 groups the queue error sources */
#define QMU_TX_ERRORS               0x00000006
#define QMU_RX_ERRORS               0x00060000
#define QMU_RX_ZLP_ERROR            0x00100000
#define QMU_ERROR_INTRS             0x00160006

/* U3D_TQERRIESR0, U3D_RQERRIESR0: length and checksum errors of a queue */
#define QMU_LEN_CS_ERR(Ep)          (0x10001UL << (Ep))
#define QMU_RX_ZLP_ERR(Ep)          (0x10000UL << (Ep))

/* U3D_QCR1 sends a ZLP as the GPD asks, U3D_QCR3 governs received ZLPs */
#define QMU_TX_ZLP(Ep)              (1UL << (Ep))
#define QMU_RX_ZLP(Ep)              (1UL << (Ep))
#define QMU_RX_COZ(Ep)              (0x10000UL << (Ep))

/* U3D_DEVICE_CONF */
#define SSUSB_DEV_SPEED_MASK        0x00000007
#define DEV_ADDR(Address)           (((ULONG)(Address) & 0x7F) << 24)

/* U3D_EP_RST */
#define EP_RST(In, Ep)              (((In) ? 0x10000UL : 1UL) << (Ep))

/* U3D_DEV_LINK_INTR */
#define SSUSB_DEV_SPEED_CHG_INTR    0x00000001

/* U3D_MISC_CTRL */
#define VBUS_FRC_EN_AND_ON          0x00000003

/* U3D_LTSSM_CTRL */
#define SOFT_U3_EXIT_EN             0x00000004

/* U3D_USB3_CONFIG */
#define USB3_EN                     0x00000001

/* U3D_LTSSM_INTR */
#define HOT_RST_INTR                0x00000010
#define WARM_RST_INTR               0x00000020
#define ENTER_U3_INTR               0x00000400
#define VBUS_RISE_INTR              0x00008000
#define VBUS_FALL_INTR              0x00010000
#define LTSSM_HANDLED_INTRS         0x0001A430
#define LTSSM_HANDLED_KEEP          0x00018430

/* U3D_U3U2_SWITCH_CTRL */
#define SOFTCON_CLR_AUTO_EN         0x00000001

/* U3D_LINK_POWER_CONTROL: U1 and U2 requests and acceptance */
#define LINK_U1_U2_CONTROL          0x00000303

/* U3D_POWER_MANAGEMENT */
#define SUSPENDM_ENABLE             0x00000001
#define HS_ENABLE                   0x00000020
#define SOFT_CONN                   0x00000040
#define LPM_HRWE                    0x00000400

/* U3D_USB2_TEST_MODE */
#define U2U3_AUTO_SWITCH            0x00000400

/* U3D_COMMON_USB_INTR */
#define SUSPEND_INTR                0x00000001
#define RESUME_INTR                 0x00000002
#define RESET_INTR                  0x00000004
#define COMMON_USB_ENABLED_INTRS    (SUSPEND_INTR | RESUME_INTR | RESET_INTR)

/* U3D_LINK_RESET_INFO */
#define WTCHRP_MASK                 0x000F0000

/* IP power control and status */
#define SSUSB_IP_SW_RST             0x00000001
#define SSUSB_IP_HOST_PDN           0x00000001
#define SSUSB_IP_DEV_PDN            0x00000001
#define SSUSB_SYSPLL_STABLE         0x00000001
#define SSUSB_REF_RST_B_STS         0x00000100
#define SSUSB_SYS125_RST_B_STS      0x00000400
#define SSUSB_U3_MAC_RST_B_STS      0x00010000
#define SSUSB_U2_MAC_SYS_RST_B_STS  0x00000001
#define SSUSB_DEV_SW_RST            0x00000001
#define SSUSB_IP_DEV_U3_PORTS       0x000000FF

/* Port control */
#define SSUSB_PORT_DIS              0x00000001
#define SSUSB_PORT_PDN              0x00000002
#define SSUSB_PORT_HOST_SEL         0x00000004
#define SSUSB_U2_PORT_VBUSVALID     0x00000200
#define SSUSB_U2_PORT_FORCE_IDDIG   0x00000800
#define SSUSB_U2_PORT_RG_IDDIG      0x00001000
#define SSUSB_U3_PORT_SSP_SPEED     0x00000200
#define SSUSB_U3_PORT_SPEED_EXTRA   0x00000400

/* GPD flags word */
#define GPD_FLAGS_HWO               0x00000001
#define GPD_FLAGS_ZLP               0x00000040
#define GPD_FLAGS_IOC               0x00000080
#define GPD_LENGTH_MASK             0x000FFFFF
#define GPD_RX_BUFFER_LENGTH(Bytes) ((ULONG)(Bytes) << 12)
#define GPD_NEXT_HI(Address)        ((ULONG)((Address) >> 32) << 28)
#define GPD_BUFFER_HI(Address)      (((ULONG)((Address) >> 32) & 0xF) << 24)

/* Largest transfer one GPD can describe */
#define GPD_MAX_LENGTH              0x100000

/* Bus speeds as DEVICE_CONF reports them */
#define DEVICE_CONF_FULL            1
#define DEVICE_CONF_HIGH            3
#define DEVICE_CONF_SUPER           4
#define DEVICE_CONF_SUPER_PLUS      5

/* Bus speed above SuperSpeed, which the class layer has no descriptors for */
#define MTU3_SPEED_SUPER_PLUS       5

/* Endpoint slots: control, unused, then OUT and IN of endpoints 1 to 3 */
#define MTU3_SLOT(Ep, In)           ((ULONG)(Ep) * 2 + ((In) ? 1 : 0))
#define MTU3_FIRST_DATA_SLOT        2

/* Control endpoint stages */
#define EP0_IDLE                    0
#define EP0_RX                      1
#define EP0_TX                      2
#define EP0_TX_END                  3

/* Completion status of a request a suspend took back */
#define REQUEST_ABORTED             (-14)

/* Requests: one per transfer buffer, then the control endpoint's own */
#define MTU3_EP0_REQUEST            KD5143_BUFFER_COUNT
#define MTU3_NO_REQUEST             (-1)

/* Register polls */
#define WAIT_TIMEOUT_STATUS         ((NTSTATUS)0xFFFFFEFE)

typedef struct _MTU3_REQUEST
{
    PUCHAR Buffer;
    ULONG64 Physical;
    ULONG Length;
    ULONG Actual;
    BOOLEAN In;
    BOOLEAN ZeroLength;
    PKD5143_GPD Gpd;
    LONG Next;
} MTU3_REQUEST, *PMTU3_REQUEST;

typedef struct _MTU3_ENDPOINT
{
    /* Requests queued on the endpoint, oldest first */
    LONG Head;
    LONG Tail;

    UCHAR Number;
    BOOLEAN In;
    USHORT MaxPacket;
    UCHAR MaxBurst;
    ULONG Mask;
    PUCHAR Fifo;

    /* The endpoint's GPD ring */
    PKD5143_GPD Ring;
    PKD5143_GPD Last;
    ULONG64 RingPhysical;
    PKD5143_GPD Enqueue;
    PKD5143_GPD Dequeue;
} MTU3_ENDPOINT, *PMTU3_ENDPOINT;

typedef struct _MTU3
{
    PUCHAR Mac;
    PUCHAR Ippc;
    PKD5143_DMA Dma;
    ULONG64 DmaPhysical;

    BOOLEAN SuperSpeedPort;
    BOOLEAN Ready;
    BOOLEAN ZeroLength;
    ULONG Ep0State;
    ULONG Speed;
    ULONG TxFifoBase;
    ULONG RxFifoBase;

    MTU3_ENDPOINT Endpoints[KD5143_ENDPOINTS];
    ULONG EnabledMask;
    ULONG StallMask;
    UCHAR Setup[8];
    MTU3_REQUEST Requests[KD5143_BUFFER_COUNT + 1];
} MTU3, *PMTU3;

C_ASSERT(sizeof(KD5143_DMA) == 0x71000);
C_ASSERT(sizeof(MTU3) <= KD5143_CONTROLLER_BYTES);

/* Kept in the hardware context, after the DMA block */
static PMTU3 Mtu;

/* REGISTERS ******************************************************************/

static
ULONG
Mtu3Read(
    _In_ ULONG Offset)
{
    return READ_REGISTER_ULONG((PULONG)(Mtu->Mac + Offset));
}

static
VOID
Mtu3Write(
    _In_ ULONG Offset,
    _In_ ULONG Value)
{
    WRITE_REGISTER_ULONG((PULONG)(Mtu->Mac + Offset), Value);
}

static
VOID
Mtu3SetBits(
    _In_ ULONG Offset,
    _In_ ULONG Bits)
{
    Mtu3Write(Offset, Mtu3Read(Offset) | Bits);
}

static
VOID
Mtu3ClearBits(
    _In_ ULONG Offset,
    _In_ ULONG Bits)
{
    Mtu3Write(Offset, Mtu3Read(Offset) & ~Bits);
}

static
ULONG
IppcRead(
    _In_ ULONG Offset)
{
    return READ_REGISTER_ULONG((PULONG)(Mtu->Ippc + Offset));
}

static
VOID
IppcSetBits(
    _In_ ULONG Offset,
    _In_ ULONG Bits)
{
    WRITE_REGISTER_ULONG((PULONG)(Mtu->Ippc + Offset), IppcRead(Offset) | Bits);
}

static
VOID
IppcClearBits(
    _In_ ULONG Offset,
    _In_ ULONG Bits)
{
    WRITE_REGISTER_ULONG((PULONG)(Mtu->Ippc + Offset), IppcRead(Offset) & ~Bits);
}

/* Polls a register until the masked value matches, Count times Delay microseconds at most */
static
NTSTATUS
Mtu3WaitFor(
    _In_ PULONG Register,
    _In_ ULONG Mask,
    _In_ ULONG Value,
    _In_ ULONG Delay,
    _In_ LONG Count)
{
    LONG Tries;

    for (Tries = 0; Tries < Count; Tries++)
    {
        if ((READ_REGISTER_ULONG(Register) & Mask) == Value)
            return STATUS_SUCCESS;

        KeStallExecutionProcessor(Delay);
    }

    return WAIT_TIMEOUT_STATUS;
}

/* FIFO ***********************************************************************/

/* Reads whole words from the FIFO, then the tail out of one more word */
static
VOID
Mtu3ReadFifoBytes(
    _In_ PMTU3_ENDPOINT Endpoint,
    _Out_writes_bytes_(Length) PUCHAR Data,
    _In_ ULONG Length)
{
    ULONG Words = Length / sizeof(ULONG);
    ULONG Word, i;

    for (i = 0; i < Words; i++)
    {
        Word = READ_REGISTER_ULONG((PULONG)Endpoint->Fifo);
        Kd5143CopyMemory(Data + i * sizeof(ULONG), &Word, sizeof(Word));
    }

    if (Length % sizeof(ULONG))
    {
        Word = READ_REGISTER_ULONG((PULONG)Endpoint->Fifo);
        Kd5143CopyMemory(Data + Words * sizeof(ULONG), &Word, Length % sizeof(ULONG));
    }
}

/* Writes whole words, then a halfword and a byte for the tail */
static
VOID
Mtu3WriteFifoBytes(
    _In_ PMTU3_ENDPOINT Endpoint,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    ULONG Offset = Length & ~(ULONG)3;
    USHORT Half;
    ULONG Word, i;

    for (i = 0; i < Offset; i += sizeof(ULONG))
    {
        Kd5143CopyMemory(&Word, Data + i, sizeof(Word));
        WRITE_REGISTER_ULONG((PULONG)Endpoint->Fifo, Word);
    }

    if (Length & 2)
    {
        Kd5143CopyMemory(&Half, Data + Offset, sizeof(Half));
        WRITE_REGISTER_USHORT((PUSHORT)Endpoint->Fifo, Half);
        Offset += 2;
    }

    if (Length & 1)
        WRITE_REGISTER_UCHAR(Endpoint->Fifo, Data[Offset]);
}

/* REQUESTS *******************************************************************/

static
PMTU3_REQUEST
Mtu3FirstRequest(
    _In_ PMTU3_ENDPOINT Endpoint)
{
    return (Endpoint->Head == MTU3_NO_REQUEST) ? NULL : &Mtu->Requests[Endpoint->Head];
}

static
VOID
Mtu3QueueRequest(
    _Inout_ PMTU3_ENDPOINT Endpoint,
    _In_ LONG Index)
{
    Mtu->Requests[Index].Next = MTU3_NO_REQUEST;
    if (Endpoint->Tail == MTU3_NO_REQUEST)
        Endpoint->Head = Index;
    else
        Mtu->Requests[Endpoint->Tail].Next = Index;

    Endpoint->Tail = Index;
}

static
VOID
Mtu3EmptyQueue(
    _Out_ PMTU3_ENDPOINT Endpoint)
{
    Endpoint->Head = MTU3_NO_REQUEST;
    Endpoint->Tail = MTU3_NO_REQUEST;
}

/**
 * @brief Takes the oldest request off an endpoint and reports it to the class layer.
 *
 * @param[in] Completion
 * Zero when the transfer finished, REQUEST_ABORTED when it was taken back.
 */
static
VOID
Mtu3CompleteRequest(
    _Inout_ PMTU3_ENDPOINT Endpoint,
    _In_ LONG Completion,
    _Out_ PKD5143_EVENT Event)
{
    PMTU3_REQUEST Request = Mtu3FirstRequest(Endpoint);

    if (Request == NULL)
        return;

    Endpoint->Head = Request->Next;
    if (Endpoint->Head == MTU3_NO_REQUEST)
        Endpoint->Tail = MTU3_NO_REQUEST;
    Request->Next = MTU3_NO_REQUEST;

    Event->Type = Request->In ? Kd5143EventInDone : Kd5143EventOutDone;
    Event->In = Request->In;
    Event->Status = Completion ? 2 : 1;
    Event->Length = Completion ? 0 : Request->Actual;
    Event->Endpoint = Endpoint->Number;
    Event->Buffer = Request->Buffer;
}

/* GPD RINGS ******************************************************************/

static
PKD5143_GPD
Mtu3NextGpd(
    _In_ PMTU3_ENDPOINT Endpoint,
    _In_ PKD5143_GPD Gpd)
{
    return (Gpd >= Endpoint->Last) ? Endpoint->Ring : Gpd + 1;
}

static
ULONG64
Mtu3GpdPhysical(
    _In_ PMTU3_ENDPOINT Endpoint,
    _In_ PKD5143_GPD Gpd)
{
    ULONG Index = (ULONG)(Gpd - Endpoint->Ring);

    return (Index < KD5143_QUEUE_GPDS) ? Endpoint->RingPhysical + Index * sizeof(*Gpd) : 0;
}

/* The GPD the queue manager works on, from the queue's current address registers */
static
PKD5143_GPD
Mtu3CurrentGpd(
    _In_ PMTU3_ENDPOINT Endpoint)
{
    ULONG64 Current;
    ULONG64 Index;

    if (Endpoint->In)
    {
        Current = Mtu3Read(U3D_TXQCPR(Endpoint->Number)) |
                  ((ULONG64)QMU_CUR_ADDR_HI(Mtu3Read(U3D_TXQHIAR(Endpoint->Number))) << 32);
    }
    else
    {
        Current = Mtu3Read(U3D_RXQCPR(Endpoint->Number)) |
                  ((ULONG64)QMU_CUR_ADDR_HI(Mtu3Read(U3D_RXQHIAR(Endpoint->Number))) << 32);
    }

    Index = (Current - Endpoint->RingPhysical) / sizeof(KD5143_GPD);
    return (Index < KD5143_QUEUE_GPDS) ? &Endpoint->Ring[Index] : NULL;
}

/* Points the ring back at its start, the GPDs in it no longer count */
static
VOID
Mtu3ResetRing(
    _Inout_ PMTU3_ENDPOINT Endpoint)
{
    Endpoint->Ring->Flags &= ~GPD_FLAGS_HWO;
    Endpoint->RingPhysical = Mtu->DmaPhysical + ((PUCHAR)Endpoint->Ring - (PUCHAR)Mtu->Dma);
    Endpoint->Last = Endpoint->Ring + KD5143_QUEUE_GPDS - 1;
    Endpoint->Enqueue = Endpoint->Ring;
    Endpoint->Dequeue = Endpoint->Ring;
}

/**
 * @brief Writes a request into the GPD at the enqueue point and hands it to the queue manager.
 *
 * The next GPD is cleared first so the hardware stops there.
 */
static
VOID
Mtu3InsertGpd(
    _Inout_ PMTU3_ENDPOINT Endpoint,
    _Inout_ PMTU3_REQUEST Request)
{
    PKD5143_GPD Gpd = Endpoint->Enqueue;
    PKD5143_GPD Next;
    ULONG64 NextPhysical;

    Gpd->Flags = 0;
    Gpd->Buffer = (ULONG)Request->Physical;

    Next = Mtu3NextGpd(Endpoint, Gpd);
    Endpoint->Enqueue = Next;
    NextPhysical = Mtu3GpdPhysical(Endpoint, Next);
    Next->Flags &= ~GPD_FLAGS_HWO;

    if (Endpoint->In)
    {
        Gpd->Length = Request->Length & GPD_LENGTH_MASK;
        Gpd->Flags = GPD_NEXT_HI(NextPhysical) | GPD_BUFFER_HI(Request->Physical);
        Gpd->Next = (ULONG)NextPhysical;
        if (Request->ZeroLength)
            Gpd->Flags |= GPD_FLAGS_ZLP;
    }
    else
    {
        Gpd->Flags = GPD_RX_BUFFER_LENGTH(Request->Length);
        Gpd->Next = (ULONG)NextPhysical;
        Gpd->Length = GPD_NEXT_HI(NextPhysical) | GPD_BUFFER_HI(Request->Physical);
    }

    KeMemoryBarrier();
    Gpd->Flags |= GPD_FLAGS_HWO | GPD_FLAGS_IOC;
    Request->Gpd = Gpd;
}

/* Queues a request on a data endpoint and lets the queue manager carry on */
static
NTSTATUS
Mtu3QueueTransfer(
    _Inout_ PMTU3_ENDPOINT Endpoint,
    _In_ LONG Index)
{
    PMTU3_REQUEST Request = &Mtu->Requests[Index];
    ULONG Csr;

    if (!Mtu->Ready)
        return STATUS_DEVICE_NOT_READY;

    Mtu3QueueRequest(Endpoint, Index);

    if (Request->Length >= GPD_MAX_LENGTH)
        return STATUS_BUFFER_OVERFLOW;

    if (Mtu3NextGpd(Endpoint, Endpoint->Enqueue) == Endpoint->Dequeue)
        return STATUS_PIPE_BUSY;

    Mtu3InsertGpd(Endpoint, Request);

    Csr = Endpoint->In ? U3D_TXQCSR(Endpoint->Number) : U3D_RXQCSR(Endpoint->Number);
    Mtu3Write(Csr, QMU_Q_RESUME);
    if (!(Mtu3Read(Csr) & QMU_Q_ACTIVE))
        Mtu3Write(Csr, QMU_Q_RESUME);

    return STATUS_SUCCESS;
}

/* Points the queue at the ring and enables its DMA, ZLP handling and error reports */
static
VOID
Mtu3StartQueue(
    _In_ PMTU3_ENDPOINT Endpoint)
{
    UCHAR Ep = Endpoint->Number;
    ULONG HighAddress = (ULONG)(Endpoint->RingPhysical >> 32) & QMU_START_ADDR_HI_MASK;
    ULONG Csr;

    if (Endpoint->In)
    {
        Mtu3Write(U3D_TXQSAR(Ep), (ULONG)Endpoint->RingPhysical);
        Mtu3Write(U3D_TXQHIAR(Ep), (Mtu3Read(U3D_TXQHIAR(Ep)) & ~QMU_START_ADDR_HI_MASK) | HighAddress);
        Mtu3SetBits(U3D_TXCSR0(Ep), EP_DMAREQEN);
        Mtu3SetBits(U3D_QCR1, QMU_TX_ZLP(Ep));
        Mtu3SetBits(U3D_TQERRIESR0, QMU_LEN_CS_ERR(Ep));
        Csr = U3D_TXQCSR(Ep);
    }
    else
    {
        Mtu3Write(U3D_RXQSAR(Ep), (ULONG)Endpoint->RingPhysical);
        Mtu3Write(U3D_RXQHIAR(Ep), (Mtu3Read(U3D_RXQHIAR(Ep)) & ~QMU_START_ADDR_HI_MASK) | HighAddress);
        Mtu3SetBits(U3D_RXCSR0(Ep), EP_DMAREQEN);
        Mtu3ClearBits(U3D_QCR3, QMU_RX_ZLP(Ep));
        Mtu3SetBits(U3D_QCR3, QMU_RX_COZ(Ep));
        Mtu3SetBits(U3D_RQERRIESR0, QMU_LEN_CS_ERR(Ep));
        Mtu3SetBits(U3D_RQERRIESR1, QMU_RX_ZLP_ERR(Ep));
        Csr = U3D_RXQCSR(Ep);
    }

    if (!(Mtu3Read(Csr) & QMU_Q_ACTIVE))
        Mtu3Write(Csr, QMU_Q_START);
}

/* ENDPOINTS ******************************************************************/

static
VOID
Mtu3FlushFifo(
    _In_ PMTU3_ENDPOINT Endpoint)
{
    ULONG Bit = Endpoint->Number ? EP_RST(Endpoint->In, Endpoint->Number) : 1;

    Mtu3SetBits(U3D_EP_RST, Bit);
    Mtu3ClearBits(U3D_EP_RST, Bit);
}

/* Lays out the endpoint's FIFO and CSRs, then starts its queue */
static
VOID
Mtu3SetupEndpoint(
    _In_ PMTU3_ENDPOINT Endpoint)
{
    UCHAR Ep = Endpoint->Number;
    ULONG Segment, FifoOffset, Fifo, Config, Slots;

    if (Ep == 0)
        return;

    if (Endpoint->MaxPacket <= 64)
        Segment = EP_FIFOSEGSIZE(6);
    else if (Endpoint->MaxPacket <= 512)
        Segment = EP_FIFOSEGSIZE(9);
    else
        Segment = EP_FIFOSEGSIZE(10);

    FifoOffset = Mtu->SuperSpeedPort ? ((ULONG)Ep << 11) : ((ULONG)Ep << 10);
    Config = (Endpoint->MaxPacket & EP_MAX_PACKET_MASK) | EP_DMAREQEN;
    Slots = (Endpoint->MaxBurst & EP_BURST_MASK) | ((ULONG)Endpoint->MaxBurst << 24) | EP_SLOT_ONE;

    Mtu3FlushFifo(Endpoint);
    if (Endpoint->In)
    {
        Fifo = (((Mtu->TxFifoBase + FifoOffset) >> 4) & EP_FIFOADDR_MASK) | Segment;
        Mtu3SetBits(U3D_QIESR0, QMU_TX_DONE(Ep));
        Mtu3Write(U3D_TXCSR0(Ep), Config);
        Mtu3Write(U3D_TXCSR1(Ep), Slots);
        Mtu3Write(U3D_TXCSR2(Ep), Fifo);
    }
    else
    {
        Fifo = (((Mtu->RxFifoBase + FifoOffset) >> 4) & EP_FIFOADDR_MASK) | Segment;
        Mtu3SetBits(U3D_QIESR0, QMU_RX_DONE(Ep));
        Mtu3Write(U3D_RXCSR0(Ep), Config);
        Mtu3Write(U3D_RXCSR1(Ep), Slots);
        Mtu3Write(U3D_RXCSR2(Ep), Fifo);
    }

    Mtu3StartQueue(Endpoint);
}

/* The control endpoint's packet size follows the bus speed */
static
VOID
Mtu3EnableEp0(VOID)
{
    PMTU3_ENDPOINT Ep0 = &Mtu->Endpoints[0];
    ULONG Csr;

    Ep0->Fifo = Mtu->Mac + U3D_FIFO(0);
    Ep0->Mask = QMU_TX_DONE(0) | QMU_RX_DONE(0);
    Mtu3EmptyQueue(Ep0);
    Ep0->Number = 0;
    Ep0->In = FALSE;
    Ep0->MaxPacket = (Mtu->Speed >= KD5143_SPEED_SUPER) ? 512 : 64;

    Csr = Mtu3Read(U3D_EP0CSR) & EP0_KEEP_ON_ENABLE;
    Mtu3Write(U3D_EP0CSR, (Csr & ~EP0_MAXPKTSZ_MASK) | (Ep0->MaxPacket & EP0_MAXPKTSZ_MASK));
    Mtu3SetBits(U3D_EPIESR, 1);
}

/**
 * @brief Stops every data queue and points its ring back at the start.
 *
 * The first endpoint found with requests still queued gives its oldest one back.
 */
static
VOID
Mtu3Suspend(
    _Out_ PKD5143_EVENT Event)
{
    PMTU3_ENDPOINT Endpoint;
    PULONG Csr;
    ULONG Slot;

    for (Slot = 1; Slot < KD5143_ENDPOINTS; Slot++)
    {
        Endpoint = &Mtu->Endpoints[Slot];
        if (Endpoint->Number == 0)
            continue;

        Csr = (PULONG)(Mtu->Mac + (Endpoint->In ? U3D_TXQCSR(Endpoint->Number) : U3D_RXQCSR(Endpoint->Number)));
        if (READ_REGISTER_ULONG(Csr) & QMU_Q_ACTIVE)
        {
            WRITE_REGISTER_ULONG(Csr, QMU_Q_STOP);
            Mtu3WaitFor(Csr, QMU_Q_ACTIVE, 0, 10, 100);
        }

        if (Endpoint->Ring != NULL)
            Mtu3ResetRing(Endpoint);

        if (Endpoint->Head != MTU3_NO_REQUEST)
        {
            Mtu3CompleteRequest(Endpoint, REQUEST_ABORTED, Event);
            return;
        }
    }
}

/* CONTROL ENDPOINT ***********************************************************/

static
VOID
Mtu3SetEp0Stall(
    _In_ BOOLEAN Stall,
    _In_ ULONG Extra)
{
    ULONG Csr = Mtu3Read(U3D_EP0CSR);

    if (Stall)
        Csr = (Csr & ~EP0_W1C_BITS) | Extra | EP0_SENDSTALL;
    else
        Csr = (Csr & EP0_KEEP_ON_UNSTALL) | EP0_SENTSTALL;

    Mtu3Write(U3D_EP0CSR, Csr);
    Mtu->Ep0State = EP0_IDLE;
}

/* Moves received data from the FIFO into the oldest request of an endpoint */
static
ULONG
Mtu3DrainFifo(
    _In_ PMTU3_ENDPOINT Endpoint)
{
    PMTU3_REQUEST Request = Mtu3FirstRequest(Endpoint);
    ULONG Count;

    if (Request == NULL)
        return 0;

    if (Endpoint->Number)
        Count = EP_RX_COUNT(Mtu3Read(U3D_RXCSR3(Endpoint->Number)));
    else
        Count = Mtu3Read(U3D_RXCOUNT0);

    Count = min(Count, Request->Length - Request->Actual);
    Mtu3ReadFifoBytes(Endpoint, Request->Buffer + Request->Actual, Count);
    Request->Actual += Count;
    return Count;
}

/**
 * @brief Picks a SETUP packet out of the FIFO and starts the stage that follows it.
 *
 * SET_ADDRESS takes effect right away, a request without data is answered at once.
 */
static
VOID
Mtu3TakeSetup(
    _Out_ PKD5143_EVENT Event)
{
    PMTU3_ENDPOINT Ep0 = &Mtu->Endpoints[0];
    ULONG Csr = Mtu3Read(U3D_EP0CSR);
    USHORT Requested;
    UCHAR Setup[8];

    if (!(Csr & EP0_SETUPPKTRDY) || Mtu3Read(U3D_RXCOUNT0) != sizeof(Setup))
        return;

    Kd5143ZeroMemory(Setup, sizeof(Setup));
    Mtu3ReadFifoBytes(Ep0, Setup, sizeof(Setup));
    Kd5143CopyMemory(Mtu->Setup, Setup, sizeof(Setup));

    if (Setup[0] == 0x00 && Setup[1] == 0x05)
        Mtu3Write(U3D_DEVICE_CONF, DEV_ADDR(Setup[2]));

    Requested = (USHORT)(Setup[6] | (Setup[7] << 8));
    if (Requested == 0)
    {
        Csr = (Csr & ~EP0_W1C_BITS) | EP0_SETUPPKTRDY | EP0_DATAEND;
    }
    else if (Setup[0] & 0x80)
    {
        Csr = (Csr & ~EP0_W1C_BITS) | EP0_SETUPPKTRDY | EP0_DPHTX;
        Mtu->Ep0State = EP0_TX;
    }
    else
    {
        Mtu->Ep0State = EP0_RX;
        Csr = (Csr & EP0_KEEP_ON_OUT_SETUP) | EP0_SETUPPKTRDY;
    }

    Mtu3Write(U3D_EP0CSR, Csr);

    Event->Type = Kd5143EventSetup;
    Event->Length = sizeof(Setup);
    Kd5143CopyMemory(Event->Setup, Setup, sizeof(Setup));
}

/* Takes one OUT data packet; a short one or the last one ends the data stage */
static
VOID
Mtu3Ep0Receive(VOID)
{
    PMTU3_ENDPOINT Ep0 = &Mtu->Endpoints[0];
    PMTU3_REQUEST Request = Mtu3FirstRequest(Ep0);
    ULONG Csr = Mtu3Read(U3D_EP0CSR);
    ULONG Count;

    if (!(Csr & EP0_RXPKTRDY))
        return;

    Csr &= EP0_KEEP_ON_READ;
    Count = Mtu3DrainFifo(Ep0);
    Mtu3Write(U3D_EP0CSR, Csr | EP0_RXPKTRDY);

    /* Without a request the packet is dropped and the stage ends */
    if (Request == NULL || Count < Ep0->MaxPacket || Request->Actual == Request->Length)
    {
        Mtu->Ep0State = EP0_IDLE;
        Mtu3Write(U3D_EP0CSR, Csr | EP0_RXPKTRDY | EP0_DATAEND);
    }
    else
    {
        Mtu3Write(U3D_EP0CSR, Csr | EP0_RXPKTRDY);
    }
}

/* Sends the next IN data packet once the FIFO is free */
static
VOID
Mtu3Ep0Send(VOID)
{
    PMTU3_ENDPOINT Ep0 = &Mtu->Endpoints[0];
    PMTU3_REQUEST Request = Mtu3FirstRequest(Ep0);
    ULONG Csr = Mtu3Read(U3D_EP0CSR);
    ULONG Count;

    if ((Csr & EP0_TXPKTRDY) || !(Csr & EP0_DPHTX) || Request == NULL)
        return;

    Count = min(Request->Length - Request->Actual, (ULONG)Ep0->MaxPacket);
    Mtu3WriteFifoBytes(Ep0, Request->Buffer + Request->Actual, Count);
    Request->Actual += Count;

    Mtu3Write(U3D_EP0CSR, (Csr & ~EP0_W1C_BITS) | EP0_TXPKTRDY);
    if (Count < Ep0->MaxPacket || Request->Length == Request->Actual)
        Mtu->Ep0State = EP0_TX_END;
}

static
VOID
Mtu3Ep0Interrupt(
    _Out_ PKD5143_EVENT Event)
{
    PMTU3_ENDPOINT Ep0 = &Mtu->Endpoints[0];
    ULONG Csr = Mtu3Read(U3D_EP0CSR);

    if (Csr & EP0_SENTSTALL)
    {
        Mtu3SetEp0Stall(FALSE, 0);
        Csr = Mtu3Read(U3D_EP0CSR);
    }

    switch (Mtu->Ep0State)
    {
        case EP0_IDLE:
            Mtu3TakeSetup(Event);
            break;

        case EP0_RX:
            Mtu3Ep0Receive();
            if (Mtu->Ep0State == EP0_IDLE)
                Mtu3CompleteRequest(Ep0, 0, Event);
            break;

        case EP0_TX:
            Mtu3Ep0Send();
            break;

        case EP0_TX_END:
            Mtu3Write(U3D_EP0CSR, (Csr & ~EP0_W1C_BITS) | EP0_DATAEND);
            Mtu3CompleteRequest(Ep0, 0, Event);
            Mtu->Ep0State = EP0_IDLE;
            break;

        default:
            Mtu3SetEp0Stall(TRUE, 0);
            break;
    }
}

/* INTERRUPT SOURCES **********************************************************/

static
VOID
Mtu3SoftConnect(VOID)
{
    if (Mtu->SuperSpeedPort)
        Mtu3SetBits(U3D_USB3_CONFIG, USB3_EN);
    else
        Mtu3SetBits(U3D_POWER_MANAGEMENT, SOFT_CONN | SUSPENDM_ENABLE);
}

static
VOID
Mtu3SoftDisconnect(VOID)
{
    if (Mtu->SuperSpeedPort)
        Mtu3ClearBits(U3D_USB3_CONFIG, USB3_EN);
    else
        Mtu3ClearBits(U3D_POWER_MANAGEMENT, SOFT_CONN | SUSPENDM_ENABLE);
}

/* A bus reset forgets the enabled endpoints, the stalls and the data stage */
static
VOID
Mtu3BusReset(
    _Out_ PKD5143_EVENT Event)
{
    Mtu->Ep0State = EP0_IDLE;
    Mtu->EnabledMask = QMU_TX_DONE(0) | QMU_RX_DONE(0);
    Mtu->Ready = FALSE;
    Mtu->StallMask = 0;
    Event->Type = Kd5143EventReset;
}

/* A speed change brings the link up at that speed, a speed of zero takes it down */
static
VOID
Mtu3LinkInterrupt(
    _Out_ PKD5143_EVENT Event)
{
    ULONG Pending;

    Pending = Mtu3Read(U3D_DEV_LINK_INTR) & Mtu3Read(U3D_DEV_LINK_INTR_ENABLE);
    Mtu3Write(U3D_DEV_LINK_INTR, Pending);
    if (!(Pending & SSUSB_DEV_SPEED_CHG_INTR))
        return;

    switch (Mtu3Read(U3D_DEVICE_CONF) & SSUSB_DEV_SPEED_MASK)
    {
        case DEVICE_CONF_FULL:
            Mtu->Speed = KD5143_SPEED_FULL;
            break;

        case DEVICE_CONF_HIGH:
            Mtu->Speed = KD5143_SPEED_HIGH;
            break;

        case DEVICE_CONF_SUPER:
            Mtu->Speed = KD5143_SPEED_SUPER;
            break;

        case DEVICE_CONF_SUPER_PLUS:
            Mtu->Speed = MTU3_SPEED_SUPER_PLUS;
            break;

        default:
            Mtu->Speed = KD5143_SPEED_UNKNOWN;
            break;
    }

    if (Mtu->Speed != KD5143_SPEED_UNKNOWN)
    {
        Mtu3EnableEp0();
        Event->Type = Kd5143EventSpeed;
        Event->Length = Mtu->Speed;
    }
    else
    {
        Mtu3Suspend(Event);
        Event->Type = Kd5143EventLinkDown;
    }
}

/* USB 2 MAC: bus reset and suspend */
static
VOID
Mtu3CommonInterrupt(
    _Out_ PKD5143_EVENT Event)
{
    ULONG Pending;

    Pending = Mtu3Read(U3D_COMMON_USB_INTR) & Mtu3Read(U3D_COMMON_USB_INTR_ENABLE);
    Mtu3Write(U3D_COMMON_USB_INTR, Pending & ~(SUSPEND_INTR | RESET_INTR));

    if (Pending & RESET_INTR)
    {
        Mtu3Write(U3D_COMMON_USB_INTR, RESET_INTR);
        Mtu3BusReset(Event);
    }
    else if (Pending & SUSPEND_INTR)
    {
        Mtu3Write(U3D_COMMON_USB_INTR, SUSPEND_INTR);
        Mtu3Suspend(Event);
        Event->Type = Kd5143EventLinkDown;
    }
}

/* USB 3 link state machine: resets, VBUS and U3 */
static
VOID
Mtu3LtssmInterrupt(
    _Out_ PKD5143_EVENT Event)
{
    ULONG Pending;

    Pending = Mtu3Read(U3D_LTSSM_INTR) & Mtu3Read(U3D_LTSSM_INTR_ENABLE);
    Mtu3Write(U3D_LTSSM_INTR, Pending & ~LTSSM_HANDLED_KEEP);

    if (Pending & (HOT_RST_INTR | WARM_RST_INTR))
    {
        Mtu3Write(U3D_LTSSM_INTR, HOT_RST_INTR | WARM_RST_INTR);
        Mtu3BusReset(Event);
        return;
    }

    if (Pending & VBUS_FALL_INTR)
    {
        Mtu3Write(U3D_LTSSM_INTR, VBUS_FALL_INTR);
        Mtu3SoftDisconnect();
        Mtu3BusReset(Event);
        Event->Type = Kd5143EventLinkDown;
    }
    else if (Pending & VBUS_RISE_INTR)
    {
        Mtu3Write(U3D_LTSSM_INTR, VBUS_RISE_INTR);
        Mtu3SoftConnect();
        Event->Type = Kd5143EventLinkUp;
    }
    else if (Pending & ENTER_U3_INTR)
    {
        Mtu3Write(U3D_LTSSM_INTR, ENTER_U3_INTR);
        Mtu3Suspend(Event);
        Event->Type = Kd5143EventLinkDown;
    }
}

/**
 * @brief Retires the oldest finished GPD of a data endpoint.
 *
 * The done bit is acknowledged once the dequeue point caught up with the hardware.
 */
static
VOID
Mtu3RetireGpd(
    _In_ UCHAR Ep,
    _In_ BOOLEAN In,
    _Out_ PKD5143_EVENT Event)
{
    PMTU3_ENDPOINT Endpoint;
    PMTU3_REQUEST Request;
    PKD5143_GPD Gpd;
    ULONG Slot = MTU3_SLOT(Ep, In);

    if (Slot >= KD5143_ENDPOINTS)
        return;

    Endpoint = &Mtu->Endpoints[Slot];
    if (Endpoint->Number != Ep || Endpoint->In != In || Endpoint->Ring == NULL)
        return;

    Gpd = Endpoint->Dequeue;
    if (Gpd != Mtu3CurrentGpd(Endpoint) && !(Gpd->Flags & GPD_FLAGS_HWO))
    {
        Request = Mtu3FirstRequest(Endpoint);
        if (Request == NULL || Request->Gpd != Gpd)
            return;

        Request->Actual = Gpd->Length & GPD_LENGTH_MASK;
        Mtu3CompleteRequest(Endpoint, 0, Event);

        Gpd = Mtu3NextGpd(Endpoint, Gpd);
        Endpoint->Dequeue = Gpd;
    }

    if (Gpd == Mtu3CurrentGpd(Endpoint))
        Mtu3Write(U3D_QISAR0, In ? QMU_TX_DONE(Ep) : QMU_RX_DONE(Ep));
}

/* Queue errors are only acknowledged */
static
VOID
Mtu3QueueErrors(
    _In_ ULONG Pending)
{
    if (Pending & QMU_RX_ERRORS)
        Mtu3Write(U3D_RQERRIR0, Mtu3Read(U3D_RQERRIR0));

    if (Pending & QMU_RX_ZLP_ERROR)
        Mtu3Write(U3D_RQERRIR1, Mtu3Read(U3D_RQERRIR1));

    if (Pending & QMU_TX_ERRORS)
        Mtu3Write(U3D_TQERRIR0, Mtu3Read(U3D_TQERRIR0));
}

/* Queue manager: one finished GPD per call, receive before transmit for each endpoint */
static
VOID
Mtu3QueueInterrupt(
    _Out_ PKD5143_EVENT Event)
{
    ULONG Errors, Done;
    UCHAR Ep;

    Errors = Mtu3Read(U3D_QISAR1) & Mtu3Read(U3D_QIER1);
    Done = Mtu3Read(U3D_QISAR0) & Mtu3Read(U3D_QIER0);

    for (Ep = 1; Ep < KD5143_ENDPOINTS / 2 && Done != 0; Ep++)
    {
        if (Done & QMU_RX_DONE(Ep))
        {
            Mtu3RetireGpd(Ep, FALSE, Event);
            if (Event->Type != Kd5143EventNone)
                break;
        }

        if (Done & QMU_TX_DONE(Ep))
        {
            Mtu3RetireGpd(Ep, TRUE, Event);
            if (Event->Type != Kd5143EventNone)
                break;
        }
    }

    if (Errors)
        Mtu3QueueErrors(Errors);
}

/* BRING-UP *******************************************************************/

static
VOID
Mtu3DisableDevice(VOID)
{
    if (Mtu->SuperSpeedPort)
        IppcSetBits(U3D_SSUSB_U3_CTRL_0P, SSUSB_PORT_DIS | SSUSB_PORT_PDN);

    IppcSetBits(U3D_SSUSB_U2_CTRL_0P, SSUSB_PORT_DIS | SSUSB_PORT_PDN);
    IppcClearBits(U3D_SSUSB_U2_CTRL_0P, SSUSB_U2_PORT_FORCE_IDDIG);
    IppcSetBits(U3D_SSUSB_IP_PW_CTRL2, SSUSB_IP_DEV_PDN);
    IppcSetBits(U3D_SSUSB_IP_PW_CTRL1, SSUSB_IP_HOST_PDN);
    IppcSetBits(U3D_SSUSB_IP_PW_CTRL0, SSUSB_IP_SW_RST);
}

/* Powers the device side up, forces device mode and waits for its clocks */
static
NTSTATUS
Mtu3EnableDevice(VOID)
{
    ULONG Ready;
    NTSTATUS Status;

    IppcClearBits(U3D_SSUSB_IP_PW_CTRL0, SSUSB_IP_SW_RST);
    IppcClearBits(U3D_SSUSB_IP_PW_CTRL2, SSUSB_IP_DEV_PDN);
    IppcClearBits(U3D_SSUSB_U2_CTRL_0P,
                  SSUSB_PORT_DIS | SSUSB_PORT_PDN | SSUSB_PORT_HOST_SEL | SSUSB_U2_PORT_VBUSVALID);
    IppcSetBits(U3D_SSUSB_U2_CTRL_0P, SSUSB_U2_PORT_FORCE_IDDIG | SSUSB_U2_PORT_RG_IDDIG);
    if (Mtu->SuperSpeedPort)
        IppcClearBits(U3D_SSUSB_U3_CTRL_0P, SSUSB_PORT_DIS | SSUSB_PORT_PDN | SSUSB_PORT_HOST_SEL);

    Ready = SSUSB_SYSPLL_STABLE | SSUSB_REF_RST_B_STS | SSUSB_SYS125_RST_B_STS;
    if (Mtu->SuperSpeedPort)
        Ready |= SSUSB_U3_MAC_RST_B_STS;

    Status = Mtu3WaitFor((PULONG)(Mtu->Ippc + U3D_SSUSB_IP_PW_STS1), Ready, Ready, 100, 100);
    if (NT_SUCCESS(Status))
    {
        Status = Mtu3WaitFor((PULONG)(Mtu->Ippc + U3D_SSUSB_IP_PW_STS2),
                             SSUSB_U2_MAC_SYS_RST_B_STS, SSUSB_U2_MAC_SYS_RST_B_STS, 100, 100);
    }

    return Status;
}

/* Masks every interrupt source and clears what is pending */
static
VOID
Mtu3DisableInterrupts(VOID)
{
    static const ULONG Registers[] =
    {
        U3D_EPISR, U3D_QISAR0, U3D_QISAR1, U3D_TQERRIR0, U3D_RQERRIR0, U3D_RQERRIR1,
        U3D_LV1IECR, U3D_EPIECR, U3D_QIECR0, U3D_QIECR1, U3D_TQERRIECR0, U3D_RQERRIECR0,
        U3D_RQERRIECR1, U3D_COMMON_USB_INTR
    };
    ULONG i;

    for (i = 0; i < RTL_NUMBER_OF(Registers); i++)
        Mtu3Write(Registers[i], MAXULONG);
}

static
VOID
Mtu3InitializeRegisters(VOID)
{
    if (Mtu->SuperSpeedPort)
    {
        Mtu3ClearBits(U3D_LINK_POWER_CONTROL, LINK_U1_U2_CONTROL);
        Mtu3ClearBits(U3D_LTSSM_CTRL, SOFT_U3_EXIT_EN);
        Mtu3SetBits(U3D_USB2_TEST_MODE, U2U3_AUTO_SWITCH);
        Mtu3SetBits(U3D_U3U2_SWITCH_CTRL, SOFTCON_CLR_AUTO_EN);
    }

    Mtu3ClearBits(U3D_LINK_RESET_INFO, WTCHRP_MASK);
    Mtu3Write(U3D_DEVICE_CONF, 0);
    Mtu3ClearBits(U3D_MISC_CTRL, VBUS_FRC_EN_AND_ON);
    Mtu3SetBits(U3D_POWER_MANAGEMENT, LPM_HRWE);
    Mtu3Write(U3D_QFCR, MAXULONG);
}

/* Limits the speed the device offers the host */
static
VOID
Mtu3SetSpeed(
    _In_ ULONG Speed)
{
    switch (Speed)
    {
        case KD5143_SPEED_FULL:
            Mtu3ClearBits(U3D_USB3_CONFIG, USB3_EN);
            Mtu3ClearBits(U3D_POWER_MANAGEMENT, HS_ENABLE);
            break;

        case KD5143_SPEED_HIGH:
            Mtu3ClearBits(U3D_USB3_CONFIG, USB3_EN);
            Mtu3SetBits(U3D_POWER_MANAGEMENT, HS_ENABLE);
            break;

        case KD5143_SPEED_SUPER:
            Mtu3SetBits(U3D_POWER_MANAGEMENT, HS_ENABLE);
            IppcClearBits(U3D_SSUSB_U3_CTRL_0P, SSUSB_U3_PORT_SSP_SPEED);
            IppcClearBits(U3D_SSUSB_U3_CTRL_0P, SSUSB_U3_PORT_SPEED_EXTRA);
            break;

        default:
            Mtu3ClearBits(U3D_USB3_CONFIG, USB3_EN);
            IppcClearBits(U3D_SSUSB_U3_CTRL_0P, SSUSB_U3_PORT_SSP_SPEED);
            Mtu3SetBits(U3D_POWER_MANAGEMENT, HS_ENABLE);
            break;
    }
}

/* Resets the device side and brings it up with the link interrupts on */
static
VOID
Mtu3InitializeHardware(VOID)
{
    IppcSetBits(U3D_SSUSB_DEV_RST_CTRL, SSUSB_DEV_SW_RST);
    IppcClearBits(U3D_SSUSB_DEV_RST_CTRL, SSUSB_DEV_SW_RST);

    Mtu3DisableDevice();
    KeStallExecutionProcessor(50000);
    Mtu3EnableDevice();
    Mtu3DisableInterrupts();
    Mtu3InitializeRegisters();
    Mtu3SetSpeed(Mtu->Speed);

    Mtu3Write(U3D_LV1IESR, LV1_ENABLED_INTRS);
    Mtu3Write(U3D_COMMON_USB_INTR_ENABLE, COMMON_USB_ENABLED_INTRS);
    if (Mtu->SuperSpeedPort)
        Mtu3Write(U3D_LTSSM_INTR_ENABLE, LTSSM_HANDLED_INTRS);
    Mtu3Write(U3D_QIESR1, QMU_ERROR_INTRS);
    Mtu3Write(U3D_DEV_LINK_INTR_ENABLE, SSUSB_DEV_SPEED_CHG_INTR);

    Mtu3EnableEp0();
}

/* EXPORTS TO THE CLASS LAYER *************************************************/

/**
 * @brief Takes the controller over and connects it to the bus.
 *
 * @param[in] Device
 * The debug device, whose first window is the device MAC and second the IP power control.
 *
 * @param[in] Dma
 * The non cached block the queue manager reads and writes, the controller state follows it.
 */
NTSTATUS
NTAPI
Kd5143UdcStart(
    _In_ struct _DEBUG_DEVICE_DESCRIPTOR *Device,
    _In_ PKD5143_DMA Dma)
{
    ULONG Slot;

    if (Device->BaseAddress[0].TranslatedAddress == NULL || Device->BaseAddress[1].TranslatedAddress == NULL)
        return STATUS_DEVICE_DOES_NOT_EXIST;

    Mtu = (PMTU3)(Dma + 1);
    Mtu->Mac = Device->BaseAddress[0].TranslatedAddress;
    Mtu->Ippc = Device->BaseAddress[1].TranslatedAddress;
    Mtu->Dma = Dma;
    Mtu->DmaPhysical = KdGetPhysicalAddress(Dma).QuadPart;

    Mtu->Ready = FALSE;
    Mtu->Speed = KD5143_SPEED_UNKNOWN;
    Mtu->ZeroLength = TRUE;
    Kd5143ZeroMemory(Dma, sizeof(*Dma));

    Mtu->Ep0State = EP0_IDLE;
    Mtu->SuperSpeedPort = (IppcRead(U3D_SSUSB_IP_DEV_CAP) & SSUSB_IP_DEV_U3_PORTS) != 0;
    if (Mtu->SuperSpeedPort)
    {
        Mtu->Speed = KD5143_SPEED_SUPER;
        Mtu->TxFifoBase = 0;
        Mtu->RxFifoBase = 0;
    }
    else
    {
        Mtu->Speed = KD5143_SPEED_HIGH;
        Mtu->TxFifoBase = 0x200;
        Mtu->RxFifoBase = 0x1200;
    }

    Mtu->EnabledMask = QMU_TX_DONE(0) | QMU_RX_DONE(0);
    Mtu->StallMask = 0;

    /* Requests of an earlier start are gone with the queues */
    for (Slot = 0; Slot < KD5143_ENDPOINTS; Slot++)
        Mtu3EmptyQueue(&Mtu->Endpoints[Slot]);

    Mtu3InitializeHardware();
    Mtu3SoftConnect();
    KeStallExecutionProcessor(5000);
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
Kd5143UdcStop(VOID)
{
    if (Mtu == NULL)
        return STATUS_UNSUCCESSFUL;

    Mtu3SoftDisconnect();
    Mtu3DisableDevice();
    return STATUS_SUCCESS;
}

/**
 * @brief Works through the pending interrupt sources until one has an event for the class layer.
 *
 * @param[out] Event
 * Receives the event, of type none when nothing was pending.
 */
NTSTATUS
NTAPI
Kd5143UdcPoll(
    _Out_ PKD5143_EVENT Event)
{
    ULONG Pending;

    Kd5143ZeroMemory(Event, sizeof(*Event));
    if (Mtu == NULL)
        return STATUS_SUCCESS;

    do
    {
        Pending = Mtu3Read(U3D_LV1ISR) & Mtu3Read(U3D_LV1IER);

        if (Pending & EP_CTRL_INTR)
        {
            Mtu3LinkInterrupt(Event);
        }
        else if (Pending & MAC2_INTR)
        {
            Mtu3CommonInterrupt(Event);
        }
        else if (Pending & MAC3_INTR)
        {
            Mtu3LtssmInterrupt(Event);
        }
        else if (Pending & BMU_INTR)
        {
            if (Mtu3Read(U3D_EPISR) & Mtu3Read(U3D_EPIER) & 1)
            {
                Mtu3Write(U3D_EPISR, 1);
                Mtu3Ep0Interrupt(Event);
            }
        }
        else if (Pending & QMU_INTR)
        {
            Mtu3QueueInterrupt(Event);
        }
    } while (Pending != 0 && Event->Type == Kd5143EventNone);

    return STATUS_SUCCESS;
}

/**
 * @brief Enables the bulk endpoints a configuration descriptor lists and starts their queues.
 *
 * An endpoint already enabled since the last bus reset fails the whole configuration.
 */
NTSTATUS
NTAPI
Kd5143UdcConfigureEndpoints(
    _In_reads_bytes_(Length) const UCHAR *Configuration,
    _In_ ULONG Length)
{
    PMTU3_ENDPOINT Endpoint = NULL;
    NTSTATUS Status = STATUS_UNSUCCESSFUL;
    UCHAR Address, Ep;
    ULONG Offset, Slot, Mask;

    for (Offset = 0; Offset + 2 <= Length && Configuration[Offset] != 0; Offset += Configuration[Offset])
    {
        /* A SuperSpeed companion follows its endpoint */
        if (Configuration[Offset + 1] == 0x30 && Endpoint != NULL && Offset + 3 <= Length)
        {
            Endpoint->MaxBurst = Configuration[Offset + 2];
            continue;
        }

        Endpoint = NULL;
        if (Configuration[Offset + 1] != 5 || Offset + 7 > Length)
            continue;

        Address = Configuration[Offset + 2];
        Ep = Address & 0x0F;
        Slot = MTU3_SLOT(Ep, Address & 0x80);
        Mask = (Address & 0x80) ? QMU_TX_DONE(Ep) : QMU_RX_DONE(Ep);

        if (Ep == 0 || Slot < 1 || Slot >= KD5143_ENDPOINTS ||
            (Mtu->EnabledMask & Mask) || (Configuration[Offset + 3] & 3) != 2)
        {
            Mtu->EnabledMask = 0;
            return STATUS_INVALID_PARAMETER;
        }

        Endpoint = &Mtu->Endpoints[Slot];
        Mtu3EmptyQueue(Endpoint);
        Endpoint->Number = Ep;
        Endpoint->In = (Address & 0x80) != 0;
        Endpoint->Fifo = Mtu->Mac + U3D_FIFO(Ep);
        Endpoint->Mask = Mask;
        Endpoint->MaxPacket = (USHORT)((Configuration[Offset + 4] | (Configuration[Offset + 5] << 8)) & 0x7FF);
        Endpoint->Ring = Mtu->Dma->Queues[Slot];
        Kd5143ZeroMemory(Endpoint->Ring, sizeof(Mtu->Dma->Queues[Slot]));
        Endpoint->RingPhysical = Mtu->DmaPhysical + ((PUCHAR)Endpoint->Ring - (PUCHAR)Mtu->Dma);
        Endpoint->Last = Endpoint->Ring + KD5143_QUEUE_GPDS - 1;
        Endpoint->Enqueue = Endpoint->Ring;
        Endpoint->Dequeue = Endpoint->Ring;

        Mtu->EnabledMask |= Mask;
        Status = STATUS_SUCCESS;
    }

    for (Slot = MTU3_FIRST_DATA_SLOT; Slot < KD5143_ENDPOINTS; Slot++)
    {
        if (Mtu->Endpoints[Slot].Number != 0)
            Mtu3SetupEndpoint(&Mtu->Endpoints[Slot]);
    }

    Mtu->Ready = TRUE;
    return Status;
}

/**
 * @brief Starts a transfer on a transfer buffer.
 *
 * The control endpoint takes one request at a time and moves data through its
 * FIFO; the data endpoints get a GPD on their queue.
 */
NTSTATUS
NTAPI
Kd5143UdcTransfer(
    _In_ UCHAR Endpoint,
    _In_ BOOLEAN In,
    _In_ PUCHAR Buffer,
    _In_ ULONG Length)
{
    PMTU3_REQUEST Request;
    ULONG_PTR Offset;
    ULONG Index, Slot;

    if (Mtu == NULL)
        return STATUS_DEVICE_NOT_READY;

    if (Endpoint == 0)
    {
        if (Mtu->Endpoints[0].Head != MTU3_NO_REQUEST)
            return STATUS_PIPE_BUSY;

        Request = &Mtu->Requests[MTU3_EP0_REQUEST];
        Kd5143ZeroMemory(Request, sizeof(*Request));
        Request->Buffer = Buffer;
        Request->Length = Length;
        Request->In = In;
        Mtu3QueueRequest(&Mtu->Endpoints[0], MTU3_EP0_REQUEST);

        if (Mtu->Ep0State == EP0_TX)
            Mtu3Ep0Send();
        return STATUS_SUCCESS;
    }

    Offset = (ULONG_PTR)(Buffer - &Mtu->Dma->Buffers[0][0]);
    Index = (ULONG)(Offset / KD5143_BUFFER_BYTES);
    Slot = MTU3_SLOT(Endpoint, In);
    if (Buffer < &Mtu->Dma->Buffers[0][0] || Index >= KD5143_BUFFER_COUNT ||
        (Offset % KD5143_BUFFER_BYTES) != 0 || Slot >= KD5143_ENDPOINTS)
    {
        return STATUS_INVALID_PARAMETER;
    }

    Request = &Mtu->Requests[Index];
    Kd5143ZeroMemory(Request, sizeof(*Request));
    Request->Buffer = Buffer;
    Request->Physical = Mtu->DmaPhysical + (Buffer - (PUCHAR)Mtu->Dma);
    Request->Length = Length;
    Request->In = In;
    Request->ZeroLength = In;

    /* A request the queue cannot take stays queued without a GPD, as on Windows */
    Mtu3QueueTransfer(&Mtu->Endpoints[Slot], (LONG)Index);
    return STATUS_SUCCESS;
}

/**
 * @brief Sets or clears a stall. Clearing a data endpoint's stall also resets it.
 *
 * A stalled control request without a data stage acknowledges its SETUP too.
 */
NTSTATUS
NTAPI
Kd5143UdcSetStall(
    _In_ UCHAR Endpoint,
    _In_ BOOLEAN In,
    _In_ BOOLEAN Stall)
{
    PMTU3_ENDPOINT Target;
    ULONG Csr, Value, Bit;
    ULONG Slot;

    if (Mtu == NULL)
        return STATUS_DEVICE_NOT_READY;

    if (Endpoint == 0)
    {
        Mtu3SetEp0Stall(Stall, (Mtu->Setup[6] | Mtu->Setup[7]) ? 0 : EP0_SETUPPKTRDY);
        return STATUS_SUCCESS;
    }

    Slot = MTU3_SLOT(Endpoint, In);
    if (Slot >= KD5143_ENDPOINTS)
        return STATUS_INVALID_PARAMETER;

    Target = &Mtu->Endpoints[Slot];
    Csr = Target->In ? U3D_TXCSR0(Target->Number) : U3D_RXCSR0(Target->Number);
    Value = Mtu3Read(Csr);

    /* The receive side must not acknowledge a packet on the way */
    Value &= ~(EP_SENDSTALL | EP_SENTSTALL);
    if (!Target->In)
        Value &= ~EP_RXPKTRDY;

    Mtu3Write(Csr, Value | (Stall ? EP_SENDSTALL : EP_SENTSTALL));

    if (!Stall)
    {
        Bit = EP_RST(Target->In, Target->Number);
        Mtu3SetBits(U3D_EP_RST, Bit);
        Mtu3ClearBits(U3D_EP_RST, Bit);
    }

    Bit = Target->In ? (1UL << Target->Number) : (0x10000UL << Target->Number);
    if (Stall)
        Mtu->StallMask |= Bit;
    else
        Mtu->StallMask &= ~Bit;

    return STATUS_SUCCESS;
}

BOOLEAN
NTAPI
Kd5143UdcIsStalled(
    _In_ UCHAR Endpoint,
    _In_ BOOLEAN In)
{
    ULONG Bit = In ? (1UL << Endpoint) : (0x10000UL << Endpoint);

    return Mtu != NULL && (Mtu->StallMask & Bit) != 0;
}

/**
 * @brief The largest packet an endpoint type has at a speed.
 *
 * @param[in] Type
 * 0 control, 1 isochronous, 2 bulk, 3 interrupt.
 */
USHORT
NTAPI
Kd5143UdcMaxPacket(
    _In_ ULONG BusSpeed,
    _In_ UCHAR Type)
{
    switch (BusSpeed)
    {
        case KD5143_SPEED_FULL:
            return (Type == 1) ? 1023 : 64;

        case KD5143_SPEED_HIGH:
            return (Type == 2) ? 512 : ((Type == 0) ? 64 : 1024);

        case KD5143_SPEED_SUPER:
            return (Type == 0) ? 512 : 1024;
    }

    return 0;
}

/* The GPD's ZLP flag has the queue manager close packet sized transfers */
BOOLEAN
NTAPI
Kd5143UdcSendsZeroLength(VOID)
{
    return Mtu != NULL && Mtu->ZeroLength;
}
