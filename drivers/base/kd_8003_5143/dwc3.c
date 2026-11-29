/*
 * PROJECT:     ReactOS Qualcomm KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Synopsys DWC3 device controller driven by polling
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kd5143.h"

/* Register offsets from the start of the controller window */
#define DWC3_GCTL                   0xC110
#define DWC3_GCTL_RAMCLKSEL_MASK    0x000000C0
#define DWC3_GCTL_RAMCLKSEL_PIPE    0x00000040
#define DWC3_GCTL_PRTCAP_OTG        0x00001000
#ifdef KD5143_PCH
#define DWC3_GCTL_DEVICE_SETUP      0x00002000
#else
#define DWC3_GCTL_DEVICE_SETUP      0x00012000
#endif
#define DWC3_GUSB2PHYCFG            0xC200
#define DWC3_GUSB2PHYCFG_HS_SETUP   0x00020000
#define DWC3_GUSB3PIPECTL           0xC2C0
#define DWC3_GUSB3PIPECTL_SS_SETUP  0x00000040
#define DWC3_GUSB3PIPECTL_PHYSOFTRST 0x80000000
#define DWC3_GEVNTADRLO             0xC400
#define DWC3_GEVNTADRHI             0xC404
#define DWC3_GEVNTSIZ               0xC408
#define DWC3_GEVNTSIZ_KEEP          0x7FFF0000
#define DWC3_GEVNTCOUNT             0xC40C
#define DWC3_DCFG                   0xC700
#define DWC3_DCFG_SPEED_KEEP        0xFFBFFFFC
#define DWC3_DCFG_SPEED_MASK        0x00000003
#define DWC3_DCFG_SPEED_SUPER       0x00000004
#define DWC3_DCFG_LPM_CAP           0x00400000
#define DWC3_DCFG_ADDRESS_MASK      0x000003F8
#define DWC3_DCTL                   0xC704
#define DWC3_DCTL_RUN_STOP          0x80000000
#define DWC3_DCTL_CSFTRST           0x40000000
#define DWC3_DCTL_ULSTCHNG_MASK     0x000001E0
#define DWC3_DCTL_ULSTCHNG_RXDET    0x000000A0
#define DWC3_DEVTEN                 0xC708
#define DWC3_DEVTEN_EVENTS          0x0000025F
#define DWC3_DSTS                   0xC70C
#define DWC3_DSTS_SPEED_MASK        0x00000007
#define DWC3_DSTS_SPEED_FRAMES      0x00000003
#define DWC3_DSTS_SOFFN(Status)     (((Status) >> 3) & 0x3FFF)
#define DWC3_DSTS_DEVCTRLHLT        0x00400000
#define DWC3_DGCMDPAR               0xC710
#define DWC3_DGCMD                  0xC714
#define DWC3_DGCMD_PERIODIC_PARAMS  0x00000002
#define DWC3_DALEPENA               0xC720
#define DWC3_DEPCMDPAR2(Ep)         (0xC800 + (Ep) * 16)
#define DWC3_DEPCMDPAR1(Ep)         (0xC804 + (Ep) * 16)
#define DWC3_DEPCMDPAR0(Ep)         (0xC808 + (Ep) * 16)
#define DWC3_DEPCMD(Ep)             (0xC80C + (Ep) * 16)
#define DWC3_ENDPOINT_COMMANDS      32

/* Endpoint commands */
#define DEPCMD_SETEPCONFIG          0x0001
#define DEPCMD_SETTRANSFRESOURCE    0x0002
#define DEPCMD_SETSTALL             0x0004
#define DEPCMD_CLEARSTALL           0x0005
#define DEPCMD_STARTTRANSFER        0x0006
#define DEPCMD_UPDATETRANSFER       0x0007
#define DEPCMD_DEPSTARTCFG          0x0009
#define DEPCMD_CMDIOC               0x0100
#define DEPCMD_CMDACT               0x0400
#define DEPCMD_PARAM(Value)         ((ULONG)(Value) << 16)

/* TRB control word */
#define TRB_HWO                     0x00000001
#define TRB_LST                     0x00000002
#define TRB_CSP                     0x00000008
#define TRB_TYPE_MASK               0x000003F0
#define TRB_TYPE_NORMAL             0x00000010
#define TRB_TYPE_SETUP              0x00000020
#define TRB_TYPE_STATUS2            0x00000030
#define TRB_TYPE_STATUS3            0x00000040
#define TRB_TYPE_DATA               0x00000050
#define TRB_TYPE_LINK               0x00000080
#define TRB_ISP_IMI                 0x00000400
#define TRB_IOC                     0x00000800
#define TRB_SIZE_MASK               0x00FFFFFF

/* Event buffer entries */
#define EVENT_DEVICE                0x00000001
#define EVENT_ENDPOINT(Event)       (((Event) >> 1) & 0x1F)
#define EVENT_EP_TYPE(Event)        ((Event) & 0x3C0)
#define EVENT_EP_COMPLETE           0x040
#define EVENT_EP_IN_PROGRESS        0x080
#define EVENT_EP_NOT_READY          0x0C0
#define EVENT_EP_COMMAND_DONE       0x1C0
#define EVENT_DEV_TYPE(Event)       (((Event) >> 8) & 0xF)
#define EVENT_DEV_DISCONNECT        0
#define EVENT_DEV_RESET             1
#define EVENT_DEV_CONNECT_DONE      2
#define EVENT_DEV_LINK_CHANGE       3
#define EVENT_DEV_LONG              12

/* Device event types left alone: wakeup, hibernation, suspend, start of frame, erratic and command done */
#define EVENT_DEV_IGNORED           0x0EB0

#define EVENT_ENTRIES               1024

/* DBG2 OEM data register fixups: a signature and a count, then 16 byte entries */
#define FIXUP_SIGNATURE             0x46495832
#define FIXUP_TARGET_BAR0           0x00
#define FIXUP_TARGET_BAR1           0x01
#define FIXUP_TARGET_DELAY          0xFF
#define FIXUP_AFTER_RESET           1
#define FIXUP_BEFORE_RUN            2
#define FIXUP_AT_CONNECT            3
#define OEM_DATA_MAX                0x100

/* Most transfers waiting on one endpoint */
#define QUEUE_DEPTH                 KD5143_RING_TRBS

/* How long a control status stage waits for the host to ask for it, in microseconds */
#define STATUS_WAIT_US              4000
#define STATUS_WAIT_STEP_US         100

/* Bounds on the endpoint command poll delay */
#define COMMAND_DELAY_MIN_US        20
#define COMMAND_DELAY_MAX_US        2000

/* USB 3 PHY workaround of the Bay Trail device controller, a write to 0:16.0 offset 0xA0 */
#define BYT_VENDOR_ID               0x8086
#define BYT_DEVICE_ID               0x0F37
#define BYT_CONFIG_ADDRESS_PORT     0xCF8
#define BYT_CONFIG_DATA_PORT        0xCFC
#define BYT_PHY_CONFIG_ADDRESS      0x8000B0A0

/* A transfer handed to the controller, in the order its TRBs were queued */
typedef struct _DWC3_PENDING
{
    PKD5143_TRB Trb;
    LONG Buffer;
    ULONG Requested;
} DWC3_PENDING;

typedef struct _DWC3_ENDPOINT
{
    ULONG Next;
    ULONG Done;
    ULONG Free;
    UCHAR Resource;
    DWC3_PENDING Queue[QUEUE_DEPTH];
    ULONG QueueHead;
    ULONG QueueCount;
} DWC3_ENDPOINT;

typedef struct _DWC3_CONTROLLER
{
    PUCHAR Base;
    PUCHAR Bar1;
    PKD5143_DMA Dma;
    ULONG64 DmaAddress;

    ULONG EventIndex;
    ULONG BusSpeed;
    BOOLEAN Configured;

    /* Set while a control status stage waits for its not ready event */
    BOOLEAN StatusWait;
    BOOLEAN StatusReady;

    /* SET_SEL carries data on an OUT request, its status stage goes out as IN */
    BOOLEAN SelPending;
    ULONG SelLength;
    UCHAR Sel[6];

#ifdef KD5143_PCH
    /* The device behind the controller, for the Bay Trail workaround */
    USHORT VendorId;
    USHORT DeviceId;
    KD_NAMESPACE_ENUM NameSpace;
#endif

    DWC3_ENDPOINT Endpoints[KD5143_ENDPOINTS];
} DWC3_CONTROLLER;

static DWC3_CONTROLLER Dwc;
static ULONG DwcCommandDelay = 100;

static UCHAR DwcOemData[OEM_DATA_MAX];
static ULONG DwcOemLength;

/* REGISTERS ******************************************************************/

static
ULONG
DwcRead(
    _In_ ULONG Offset)
{
    return READ_REGISTER_ULONG((PULONG)(Dwc.Base + Offset));
}

static
VOID
DwcWrite(
    _In_ ULONG Offset,
    _In_ ULONG Value)
{
    WRITE_REGISTER_ULONG((PULONG)(Dwc.Base + Offset), Value);
}

static
ULONG64
DwcPhysical(
    _In_ const VOID *Pointer)
{
    return Dwc.DmaAddress + (ULONG64)((const UCHAR *)Pointer - (const UCHAR *)Dwc.Dma);
}

/**
 * @brief Issues an endpoint command once the previous one has left the register.
 *
 * Completion is not waited for. A command that needs its result reports it
 * through a command done event.
 */
static
VOID
DwcEndpointCommand(
    _In_ ULONG Endpoint,
    _In_ ULONG Command,
    _In_ ULONG Parameter0,
    _In_ ULONG Parameter1,
    _In_ ULONG Parameter2)
{
    ULONG Busy;

    do
    {
        Busy = DwcRead(DWC3_DEPCMD(Endpoint)) & DEPCMD_CMDACT;
        KeStallExecutionProcessor(DwcCommandDelay);
    } while (Busy);

    DwcWrite(DWC3_DEPCMDPAR0(Endpoint), Parameter0);
    DwcWrite(DWC3_DEPCMDPAR1(Endpoint), Parameter1);
    DwcWrite(DWC3_DEPCMDPAR2(Endpoint), Parameter2);
    DwcWrite(DWC3_DEPCMD(Endpoint), Command | DEPCMD_CMDACT);
}

static
VOID
DwcWaitCommandIdle(
    _In_ ULONG Endpoint)
{
    while (DwcRead(DWC3_DEPCMD(Endpoint)) & DEPCMD_CMDACT)
        YieldProcessor();
}

/**
 * @brief Applies the register fixups the firmware put in the DBG2 OEM data for one stage.
 *
 * @param[in] Stage
 * After the soft reset, before the run bit is set, or at connect.
 */
static
VOID
DwcApplyFixups(
    _In_ UCHAR Stage)
{
    ULONG Signature, Count, Offset, Keep, Set, i;
    PUCHAR Entry, Window;
    PULONG Register;

    if (DwcOemLength < 12)
        return;

    Kd5143CopyMemory(&Signature, &DwcOemData[4], sizeof(Signature));
    Kd5143CopyMemory(&Count, &DwcOemData[8], sizeof(Count));
    if (Signature != FIXUP_SIGNATURE)
        return;

    for (i = 0; i < Count && 12 + (i + 1) * 16 <= DwcOemLength; i++)
    {
        Entry = &DwcOemData[12 + i * 16];
        if (Entry[1] != Stage)
            continue;

        if (Entry[0] == FIXUP_TARGET_DELAY)
        {
            KeStallExecutionProcessor(1000);
            continue;
        }

        if (Entry[0] == FIXUP_TARGET_BAR0)
            Window = Dwc.Base;
        else if (Entry[0] == FIXUP_TARGET_BAR1)
            Window = Dwc.Bar1;
        else
            continue;

        if (Window == NULL)
            continue;

        Kd5143CopyMemory(&Offset, &Entry[4], sizeof(Offset));
        Kd5143CopyMemory(&Keep, &Entry[8], sizeof(Keep));
        Kd5143CopyMemory(&Set, &Entry[12], sizeof(Set));

        Register = (PULONG)(Window + Offset);
        WRITE_REGISTER_ULONG(Register, (READ_REGISTER_ULONG(Register) & Keep) | Set);
    }
}

static
VOID
DwcSetAddress(
    _In_ ULONG Address)
{
    ULONG Config = DwcRead(DWC3_DCFG);

    DwcWrite(DWC3_DCFG, (Config & ~DWC3_DCFG_ADDRESS_MASK) | ((Address << 3) & DWC3_DCFG_ADDRESS_MASK));
}

/* TRANSFER RINGS *************************************************************/

static
VOID
DwcQueuePush(
    _Inout_ DWC3_ENDPOINT *Endpoint,
    _In_ PKD5143_TRB Trb,
    _In_ LONG Buffer,
    _In_ ULONG Requested)
{
    DWC3_PENDING *Slot;

    if (Endpoint->QueueCount == QUEUE_DEPTH)
        return;

    Slot = &Endpoint->Queue[(Endpoint->QueueHead + Endpoint->QueueCount) % QUEUE_DEPTH];
    Slot->Trb = Trb;
    Slot->Buffer = Buffer;
    Slot->Requested = Requested;
    Endpoint->QueueCount++;
}

static
BOOLEAN
DwcQueuePop(
    _Inout_ DWC3_ENDPOINT *Endpoint,
    _Out_ DWC3_PENDING *Pending)
{
    if (Endpoint->QueueCount == 0)
        return FALSE;

    *Pending = Endpoint->Queue[Endpoint->QueueHead];
    Endpoint->QueueHead = (Endpoint->QueueHead + 1) % QUEUE_DEPTH;
    Endpoint->QueueCount--;
    return TRUE;
}

static
VOID
DwcStartRing(
    _In_ ULONG Physical)
{
    ULONG64 Address = DwcPhysical(&Dwc.Dma->Rings[Physical][0]);

    DwcEndpointCommand(Physical,
                       DEPCMD_STARTTRANSFER | DEPCMD_CMDIOC,
                       (ULONG)(Address >> 32),
                       (ULONG)Address,
                       0);
}

/**
 * @brief Takes the next free TRB of an endpoint's ring.
 *
 * The ring is used up to its last entry, which is a link TRB. A bulk ring
 * stops at the end and is started again when its last transfer completes.
 */
static
PKD5143_TRB
DwcTakeTrb(
    _In_ ULONG Physical)
{
    DWC3_ENDPOINT *Endpoint = &Dwc.Endpoints[Physical];
    PKD5143_TRB Trb;

    if (Endpoint->Free == 0)
    {
        Kd5143Trace(KD5143_MODULE ": endpoint %lu has no free TRB\n", Physical);
        return NULL;
    }

    Trb = &Dwc.Dma->Rings[Physical][Endpoint->Next];
    Trb->BufferLow = 0;
    Trb->BufferHigh = 0;
    Trb->Size = 0;
    Trb->Control = 0;

    Endpoint->Next++;
    if (Endpoint->Next >= KD5143_RING_TRBS - 1)
    {
        Endpoint->Next = 0;
        if (Physical > 1)
            Trb->Control |= TRB_LST;
    }

    Endpoint->Free--;
    return Trb;
}

/* Returns the TRB the controller finished, NULL when it still owns it */
static
PKD5143_TRB
DwcRetireTrb(
    _In_ ULONG Physical)
{
    DWC3_ENDPOINT *Endpoint = &Dwc.Endpoints[Physical];
    PKD5143_TRB Trb;

    if (Endpoint->Free >= KD5143_RING_TRBS - 1)
        return NULL;

    Trb = &Dwc.Dma->Rings[Physical][Endpoint->Done];
    if (Trb->Control & TRB_HWO)
        return NULL;

    Endpoint->Done++;
    if (Endpoint->Done >= KD5143_RING_TRBS - 1)
    {
        Endpoint->Done = 0;
        if (Physical > 1)
            DwcStartRing(Physical);
    }

    Endpoint->Free++;
    return Trb;
}

/**
 * @brief Points an eight byte transfer of the control OUT endpoint at the setup buffer.
 *
 * @param[in] Type
 * TRB_TYPE_SETUP for the next SETUP packet.
 */
static
VOID
DwcArmSetupBuffer(
    _In_ ULONG Type)
{
    PKD5143_TRB Trb;
    ULONG64 Address;

    Trb = DwcTakeTrb(0);
    if (Trb == NULL)
        return;

    DwcQueuePush(&Dwc.Endpoints[0], Trb, -1, 8);

    Address = DwcPhysical(Dwc.Dma->Setup);
    Trb->BufferLow = (ULONG)Address;
    Trb->BufferHigh = (ULONG)(Address >> 32);
    Trb->Size = 8;
    Trb->Control = (Trb->Control & ~TRB_TYPE_MASK) | Type | TRB_LST | TRB_IOC | TRB_HWO;

    Address = DwcPhysical(Trb);
    DwcEndpointCommand(0, DEPCMD_STARTTRANSFER, (ULONG)(Address >> 32), (ULONG)Address, 0);
}

/* Arms the control endpoint for the next SETUP packet */
static
VOID
DwcArmSetup(VOID)
{
    DwcArmSetupBuffer(TRB_TYPE_SETUP);
}

/**
 * @brief Configures one endpoint, and for a fresh one sets up its ring.
 *
 * @param[in] Modify
 * TRUE to change the packet size of a running endpoint.
 *
 * @param[in] Descriptor
 * Its endpoint descriptor.
 *
 * @param[in] Companion
 * Its SuperSpeed companion descriptor, or NULL.
 */
static
VOID
DwcConfigureEndpoint(
    _In_ BOOLEAN Modify,
    _In_reads_(7) const UCHAR *Descriptor,
    _In_opt_ const UCHAR *Companion)
{
    UCHAR Number = Descriptor[2] & 0x0F;
    BOOLEAN In = (Descriptor[2] & 0x80) != 0;
    ULONG Physical = Number * 2 + (In ? 1 : 0);
    USHORT PacketSize = (USHORT)(Descriptor[4] | (Descriptor[5] << 8));
    ULONG Parameter0, Parameter1;
    DWC3_ENDPOINT *Endpoint;
    PKD5143_TRB Ring;

    if (Physical >= KD5143_ENDPOINTS)
        return;

    /* Endpoint type, packet size, the TX FIFO an IN endpoint uses, and its burst */
    Parameter0 = ((Descriptor[3] & 3) << 1) | ((PacketSize & 0x7FF) << 3);
    if (In)
        Parameter0 |= (ULONG)Number << 17;
    if (Companion != NULL)
        Parameter0 |= (ULONG)(Companion[2] & 0xF) << 22;
    if (Modify)
        Parameter0 |= 0x80000000;

    /* Transfer complete and in progress events, not ready too on the control endpoint */
    Parameter1 = Number ? 0x300 : 0x700;
    if (Descriptor[6])
        Parameter1 |= (ULONG)(Descriptor[6] - 1) << 16;
    Parameter1 |= Physical << 25;
    if (Companion != NULL && (Companion[3] & 0x1F))
        Parameter1 |= 1 << 24;

    DwcEndpointCommand(Physical, DEPCMD_SETEPCONFIG, Parameter0, Parameter1, 0);
    if (Modify)
        return;

    Endpoint = &Dwc.Endpoints[Physical];
    Ring = Dwc.Dma->Rings[Physical];
    Kd5143ZeroMemory(Ring, sizeof(Dwc.Dma->Rings[Physical]));
    Ring[KD5143_RING_TRBS - 1].Control = TRB_TYPE_LINK | TRB_HWO;

    Endpoint->Free = KD5143_RING_TRBS - 1;
    Endpoint->Next = 0;
    Endpoint->Done = 0;
    Endpoint->QueueHead = 0;
    Endpoint->QueueCount = 0;

    DwcEndpointCommand(Physical, DEPCMD_SETTRANSFRESOURCE, 1, 0, 0);
    DwcWaitCommandIdle(Physical);
    DwcWrite(DWC3_DALEPENA, DwcRead(DWC3_DALEPENA) | (1 << Physical));

    /* A bulk ring runs from here on, transfers are added to it with update commands */
    if (Number != 0)
        DwcStartRing(Physical);
}

static
VOID
DwcConfigureControl(
    _In_ BOOLEAN Modify,
    _In_ USHORT PacketSize)
{
    UCHAR Descriptor[7];

    Descriptor[0] = 7;
    Descriptor[1] = 5;
    Descriptor[2] = 0x00;
    Descriptor[3] = 0;
    Descriptor[4] = (UCHAR)(PacketSize & 0xFF);
    Descriptor[5] = (UCHAR)(PacketSize >> 8);
    Descriptor[6] = 0;
    DwcConfigureEndpoint(Modify, Descriptor, NULL);

    Descriptor[2] = 0x80;
    DwcConfigureEndpoint(Modify, Descriptor, NULL);
}

/* CONTROLLER *****************************************************************/

#ifdef KD5143_PCH

/* Bay Trail needs a configuration write while its USB 3 PHY is held in reset */
static
VOID
DwcBayTrailFixup(VOID)
{
    ULONG Pipe;

    if (Dwc.NameSpace != KdNameSpacePCI || Dwc.VendorId != BYT_VENDOR_ID || Dwc.DeviceId != BYT_DEVICE_ID)
        return;

    Kd5143Trace(KD5143_MODULE ": Bay Trail PHY workaround\n");

    Pipe = DwcRead(DWC3_GUSB3PIPECTL) | DWC3_GUSB3PIPECTL_PHYSOFTRST;
    DwcWrite(DWC3_GUSB3PIPECTL, Pipe);
    WRITE_PORT_ULONG((PULONG)(ULONG_PTR)BYT_CONFIG_ADDRESS_PORT, BYT_PHY_CONFIG_ADDRESS);
    WRITE_PORT_ULONG((PULONG)(ULONG_PTR)BYT_CONFIG_DATA_PORT, 0);
    DwcWrite(DWC3_GUSB3PIPECTL, Pipe & ~DWC3_GUSB3PIPECTL_PHYSOFTRST);
}

/* Leaves no endpoint command of an earlier owner behind */
static
VOID
DwcClearEndpointCommands(VOID)
{
    ULONG Endpoint;

    for (Endpoint = 0; Endpoint < DWC3_ENDPOINT_COMMANDS; Endpoint++)
    {
        DwcWrite(DWC3_DEPCMDPAR0(Endpoint), 0);
        DwcWrite(DWC3_DEPCMDPAR1(Endpoint), 0);
        DwcWrite(DWC3_DEPCMDPAR2(Endpoint), 0);
        DwcWrite(DWC3_DEPCMD(Endpoint), 0);
    }
}

#endif

/**
 * @brief Soft resets the device logic and brings it back running, with the control endpoint armed.
 */
static
VOID
DwcResetController(VOID)
{
    ULONG Control;
#ifndef KD5143_PCH
    ULONG64 Start, Frequency;
#endif

    Control = DwcRead(DWC3_DCTL);
    if (Control & DWC3_DCTL_RUN_STOP)
    {
        DwcWrite(DWC3_DCTL, Control & ~DWC3_DCTL_RUN_STOP);
        DwcWrite(DWC3_DCTL, DwcRead(DWC3_DCTL) & ~DWC3_DCTL_RUN_STOP);

#ifdef KD5143_PCH
        /* The PCH build waits for the halt as long as it takes */
        while (!(DwcRead(DWC3_DSTS) & DWC3_DSTS_DEVCTRLHLT))
            YieldProcessor();
#else
        Start = KdReadCycleCounter(&Frequency);
        while (!(DwcRead(DWC3_DSTS) & DWC3_DSTS_DEVCTRLHLT) &&
               KdReadCycleCounter(NULL) - Start < Frequency)
        {
            YieldProcessor();
        }
#endif
    }

#ifdef KD5143_PCH
    DwcBayTrailFixup();
    DwcClearEndpointCommands();
#endif

    DwcWrite(DWC3_DCTL, DwcRead(DWC3_DCTL) | DWC3_DCTL_CSFTRST);
    while (DwcRead(DWC3_DCTL) & DWC3_DCTL_CSFTRST)
        YieldProcessor();

    DwcApplyFixups(FIXUP_AFTER_RESET);

    DwcWrite(DWC3_GCTL, (DwcRead(DWC3_GCTL) & ~DWC3_GCTL_PRTCAP_OTG) | DWC3_GCTL_DEVICE_SETUP);
    DwcRead(DWC3_GCTL);

    /* One event buffer, its interrupt left unmasked as the Windows driver leaves it */
    DwcWrite(DWC3_GEVNTADRHI, (ULONG)(DwcPhysical(Dwc.Dma->Events) >> 32));
    DwcWrite(DWC3_GEVNTADRLO, (ULONG)DwcPhysical(Dwc.Dma->Events));
    DwcWrite(DWC3_GEVNTSIZ, (DwcRead(DWC3_GEVNTSIZ) & DWC3_GEVNTSIZ_KEEP) | sizeof(Dwc.Dma->Events));
    DwcWrite(DWC3_GEVNTCOUNT, DwcRead(DWC3_GEVNTCOUNT) & 0xFFFF0000);
    Dwc.EventIndex = 0;

    /* SuperSpeed unless the firmware's fixups limit it, the PCH build also offers LPM */
#ifdef KD5143_PCH
    DwcWrite(DWC3_DCFG, (DwcRead(DWC3_DCFG) & ~DWC3_DCFG_SPEED_MASK) | DWC3_DCFG_LPM_CAP | DWC3_DCFG_SPEED_SUPER);
#else
    DwcWrite(DWC3_DCFG, (DwcRead(DWC3_DCFG) & DWC3_DCFG_SPEED_KEEP) | DWC3_DCFG_SPEED_SUPER);
#endif
    DwcWrite(DWC3_DEVTEN, DwcRead(DWC3_DEVTEN) | DWC3_DEVTEN_EVENTS);

    DwcEndpointCommand(0, DEPCMD_DEPSTARTCFG, 0, 0, 0);
    DwcConfigureControl(FALSE, 512);
    DwcArmSetup();

    DwcApplyFixups(FIXUP_BEFORE_RUN);
    DwcWrite(DWC3_DCTL, DwcRead(DWC3_DCTL) | DWC3_DCTL_RUN_STOP);
}

/**
 * @brief Reads the speed the link came up at and sets the core and control endpoint for it.
 */
static
ULONG
DwcConnectDone(VOID)
{
    ULONG Speed = DwcRead(DWC3_DSTS) & DWC3_DSTS_SPEED_MASK;
    ULONG RamClock = 0;
    ULONG PhyRegister = DWC3_GUSB2PHYCFG;
    ULONG PhyBits = DWC3_GUSB2PHYCFG_HS_SETUP;
    USHORT PacketSize = 64;

    switch (Speed)
    {
        case 4:
            Dwc.BusSpeed = KD5143_SPEED_SUPER;
            PacketSize = 512;
            RamClock = DWC3_GCTL_RAMCLKSEL_PIPE;
            PhyRegister = DWC3_GUSB3PIPECTL;
            PhyBits = DWC3_GUSB3PIPECTL_SS_SETUP;
            break;

        case 0:
            Dwc.BusSpeed = KD5143_SPEED_HIGH;
            break;

        case 2:
            Dwc.BusSpeed = KD5143_SPEED_LOW;
            PacketSize = 8;
            break;

        default:
            Dwc.BusSpeed = KD5143_SPEED_FULL;
            break;
    }

    Kd5143Trace(KD5143_MODULE ": connected at speed %lu\n", Dwc.BusSpeed);

    DwcWrite(DWC3_GCTL, (DwcRead(DWC3_GCTL) & ~DWC3_GCTL_RAMCLKSEL_MASK) | RamClock);
    DwcWrite(PhyRegister, DwcRead(PhyRegister) | PhyBits);
    DwcApplyFixups(FIXUP_AT_CONNECT);

    DwcConfigureControl(TRUE, PacketSize);
    return Dwc.BusSpeed;
}

/* Reset and disconnect drop the address, a disconnect also asks the link to look for the host again */
static
VOID
DwcCleanConnection(
    _In_ BOOLEAN Disconnect)
{
    if (Disconnect)
        DwcWrite(DWC3_DCTL, (DwcRead(DWC3_DCTL) & ~DWC3_DCTL_ULSTCHNG_MASK) | DWC3_DCTL_ULSTCHNG_RXDET);

    DwcSetAddress(0);
}

/* Link state changes that mean the cable went away or came back */
static
BOOLEAN
DwcIsLinkDown(
    _In_ ULONG State)
{
    return (Dwc.BusSpeed == KD5143_SPEED_SUPER || Dwc.BusSpeed == KD5143_SPEED_HIGH) && State == 4;
}

static
BOOLEAN
DwcIsLinkUp(
    _In_ ULONG State)
{
    if (Dwc.BusSpeed == KD5143_SPEED_SUPER)
        return State == 5;

    return Dwc.BusSpeed == KD5143_SPEED_HIGH && State == 0;
}

/* Exit latencies from SET_SEL go to the core as its periodic parameters */
static
VOID
DwcSetPeriodicParameters(
    _In_ ULONG Value)
{
    DwcWrite(DWC3_DGCMDPAR, Value);
    DwcWrite(DWC3_DGCMD, (DwcRead(DWC3_DGCMD) & ~0xFF) | DWC3_DGCMD_PERIODIC_PARAMS);
    Dwc.SelPending = FALSE;
    Dwc.SelLength = 0;
}

/**
 * @brief Finishes the oldest transfer of an endpoint and describes it.
 *
 * @return TRUE when Event was filled in.
 */
static
BOOLEAN
DwcTransferDone(
    _In_ ULONG Physical,
    _Out_ PKD5143_EVENT Event)
{
    DWC3_ENDPOINT *Endpoint = &Dwc.Endpoints[Physical];
    DWC3_PENDING Pending;
    PKD5143_TRB Trb;
    ULONG Type;
#ifndef KD5143_PCH
    ULONG Value;
#endif

    Trb = DwcRetireTrb(Physical);
    if (!DwcQueuePop(Endpoint, &Pending))
        return FALSE;

    if (Trb == NULL || Trb != Pending.Trb)
    {
        Kd5143Trace(KD5143_MODULE ": endpoint %lu finished an unexpected TRB\n", Physical);
        return FALSE;
    }

    Type = Trb->Control & TRB_TYPE_MASK;

    if (Physical == 0 && Pending.Buffer == -1)
    {
        Kd5143CopyMemory(Event->Setup, Dwc.Dma->Setup, sizeof(Event->Setup));

        /* The address applies as soon as the request arrives */
        if ((Event->Setup[0] & 0x60) == 0 && Event->Setup[1] == 0x05)
        {
            DwcSetAddress(Event->Setup[2] | (Event->Setup[3] << 8));
        }
        else if ((Event->Setup[0] & 0x60) == 0 && Event->Setup[1] == 0x30)
        {
            if ((Event->Setup[6] | (Event->Setup[7] << 8)) == 6)
            {
                Dwc.SelPending = TRUE;
                Dwc.SelLength = 6;
#ifdef KD5143_PCH
                /* The latencies land in the setup buffer, the class layer only runs the status stage */
                DwcArmSetupBuffer(TRB_TYPE_STATUS3);
#endif
            }
        }
#ifdef KD5143_PCH
        else if (Type == TRB_TYPE_STATUS3 && Dwc.SelPending)
        {
            /* The Windows module never reads the latencies it took, it programs zero */
            DwcSetPeriodicParameters(0);
            return FALSE;
        }
#endif

        Event->Type = Kd5143EventSetup;
        return TRUE;
    }

    Event->Type = (Physical & 1) ? Kd5143EventInDone : Kd5143EventOutDone;
    Event->In = (Physical & 1) != 0;
    Event->Endpoint = (UCHAR)(Physical >> 1);
    Event->Status = 1;
    Event->Length = Pending.Requested - (Trb->Size & TRB_SIZE_MASK);
    Event->Buffer = (Pending.Buffer >= 0) ? Dwc.Dma->Buffers[Pending.Buffer] : NULL;

#ifdef KD5143_PCH
    if (Physical < 2 && (Type == TRB_TYPE_STATUS2 || Type == TRB_TYPE_STATUS3))
        DwcArmSetup();
#else
    if (Physical < 2 && (Type == TRB_TYPE_STATUS2 || Type == TRB_TYPE_STATUS3) && !Dwc.SelPending)
        DwcArmSetup();

    if (Dwc.SelPending && Event->Buffer != NULL && Physical < 2)
    {
        /* Exit latencies from SET_SEL go to the core as its periodic parameters */
        Kd5143CopyMemory(Dwc.Sel, Event->Buffer, Dwc.SelLength);
        Value = 0;
        if (Dwc.Sel[0])
            Value = Dwc.Sel[2] ? Dwc.Sel[4] : Dwc.Sel[1];
        if (Value > 0x7D)
            Value = 0;

        DwcSetPeriodicParameters(Value);
    }
#endif

    return TRUE;
}

/* EXPORTED TO THE CLASS LAYER ************************************************/

/**
 * @brief Reads the controller options from the boot options.
 *
 * SYNOPSYS_ENDPOINT_DELAY=microseconds sets the wait between endpoint command
 * polls, held between 20 and 2000.
 */
NTSTATUS
NTAPI
Kd5143UdcInitializeLibrary(
    _In_opt_ PCHAR LoaderOptions)
{
    PCSTR Option;
    ULONG Value = 0;
#ifdef KD5143_PCH
    BOOLEAN Negative;
#endif

    Option = Kd5143FindOption(LoaderOptions, "SYNOPSYS_ENDPOINT_DELAY");
    if (Option == NULL || *Option != '=')
        return STATUS_SUCCESS;

    Option++;
#ifdef KD5143_PCH
    /* Read as a signed number, a negative delay ends up at the maximum */
    while (*Option == ' ' || (*Option >= '\t' && *Option <= '\r'))
        Option++;

    Negative = (*Option == '-');
    if (*Option == '-' || *Option == '+')
        Option++;
#endif

    for (; *Option >= '0' && *Option <= '9'; Option++)
        Value = Value * 10 + (*Option - '0');

#ifdef KD5143_PCH
    if (Negative)
        Value = 0 - Value;
#endif

    DwcCommandDelay = min(max(Value, (ULONG)COMMAND_DELAY_MIN_US), (ULONG)COMMAND_DELAY_MAX_US);
    if (DwcCommandDelay != Value)
        Kd5143Trace(KD5143_MODULE ": endpoint delay %lu held to %lu\n", Value, DwcCommandDelay);

    return STATUS_SUCCESS;
}

/**
 * @brief Takes the controller over and starts it as a device.
 *
 * @param[in] Device
 * The debug device, whose first window is the controller and second the optional fixup target.
 *
 * @param[in] Dma
 * The non cached block the controller reads and writes.
 */
NTSTATUS
NTAPI
Kd5143UdcStart(
    _In_ struct _DEBUG_DEVICE_DESCRIPTOR *Device,
    _In_ PKD5143_DMA Dma)
{
    Dwc.Base = Device->BaseAddress[0].TranslatedAddress;
    Dwc.Bar1 = Device->BaseAddress[1].Valid ? Device->BaseAddress[1].TranslatedAddress : NULL;
    Dwc.Dma = Dma;
    Dwc.DmaAddress = KdGetPhysicalAddress(Dma).QuadPart;
    if (Dwc.Base == NULL)
        return STATUS_DEVICE_DOES_NOT_EXIST;

    if (DwcOemLength == 0 && Device->OemData != NULL && Device->OemDataLength < OEM_DATA_MAX)
    {
        Kd5143CopyMemory(DwcOemData, Device->OemData, Device->OemDataLength);
        DwcOemLength = Device->OemDataLength;
    }

#ifdef KD5143_PCH
    Dwc.VendorId = Device->VendorID;
    Dwc.DeviceId = Device->DeviceID;
    Dwc.NameSpace = Device->NameSpace;
#endif

    Dwc.Configured = FALSE;
    Dwc.StatusWait = FALSE;
    Dwc.SelPending = FALSE;
    Dwc.BusSpeed = KD5143_SPEED_UNKNOWN;
    Kd5143ZeroMemory(Dwc.Endpoints, sizeof(Dwc.Endpoints));
    Kd5143ZeroMemory(Dma, sizeof(*Dma));

    DwcResetController();
    return STATUS_SUCCESS;
}

/**
 * @brief Stops the device side and waits up to a quarter second for the core to halt.
 */
NTSTATUS
NTAPI
Kd5143UdcStop(VOID)
{
    ULONG64 Start, Frequency;
    ULONG Count;

    if (Dwc.Base == NULL)
        return STATUS_UNSUCCESSFUL;

    Start = KdReadCycleCounter(&Frequency);
    DwcWrite(DWC3_DCTL, DwcRead(DWC3_DCTL) & ~DWC3_DCTL_RUN_STOP);

    for (;;)
    {
        Count = DwcRead(DWC3_GEVNTCOUNT);
        if (Count)
            DwcWrite(DWC3_GEVNTCOUNT, Count);

        if (DwcRead(DWC3_DSTS) & DWC3_DSTS_DEVCTRLHLT)
            break;

        if (KdReadCycleCounter(NULL) - Start >= Frequency / 4)
            return STATUS_UNSUCCESSFUL;
    }

    Kd5143Trace(KD5143_MODULE ": controller halted\n");
    return STATUS_SUCCESS;
}

/**
 * @brief Works through the event buffer until one event for the class layer turns up.
 *
 * @param[out] Event
 * Receives the event, of type none when the buffer ran dry.
 */
NTSTATUS
NTAPI
Kd5143UdcPoll(
    _Out_ PKD5143_EVENT Event)
{
    ULONG Entry, Used, State;

    Kd5143ZeroMemory(Event, sizeof(*Event));

    while (Event->Type == Kd5143EventNone)
    {
        if ((DwcRead(DWC3_GEVNTCOUNT) & 0xFFFF) == 0)
            return STATUS_SUCCESS;

        Entry = READ_REGISTER_ULONG(&Dwc.Dma->Events[Dwc.EventIndex]);
        Used = 1;

        if (!(Entry & EVENT_DEVICE))
        {
            switch (EVENT_EP_TYPE(Entry))
            {
                case EVENT_EP_COMPLETE:
                case EVENT_EP_IN_PROGRESS:
                    DwcTransferDone(EVENT_ENDPOINT(Entry), Event);
                    break;

                case EVENT_EP_NOT_READY:
                    if (Dwc.StatusWait && EVENT_ENDPOINT(Entry) < 2)
                        Dwc.StatusReady = TRUE;
                    break;

                case EVENT_EP_COMMAND_DONE:
                    if (((Entry >> 24) & 0xF) == DEPCMD_STARTTRANSFER &&
                        EVENT_ENDPOINT(Entry) < KD5143_ENDPOINTS)
                    {
                        Dwc.Endpoints[EVENT_ENDPOINT(Entry)].Resource = (UCHAR)((Entry >> 16) & 0x7F);
                    }
                    break;
            }
        }
        else if (EVENT_DEV_TYPE(Entry) > 11 || !((EVENT_DEV_IGNORED >> EVENT_DEV_TYPE(Entry)) & 1))
        {
            switch (EVENT_DEV_TYPE(Entry))
            {
                case EVENT_DEV_DISCONNECT:
                    DwcCleanConnection(TRUE);
                    Event->Type = Kd5143EventDetach;
                    break;

                case EVENT_DEV_RESET:
                    DwcCleanConnection(FALSE);
                    Event->Type = Kd5143EventReset;
                    break;

                case EVENT_DEV_CONNECT_DONE:
                    Event->Type = Kd5143EventSpeed;
                    Event->Length = DwcConnectDone();
                    break;

                case EVENT_DEV_LINK_CHANGE:
                    State = (Entry >> 16) & 0xF;
                    if (DwcIsLinkDown(State))
                        Event->Type = Kd5143EventLinkDown;
                    else if (DwcIsLinkUp(State))
                        Event->Type = Kd5143EventLinkUp;
                    break;

                case EVENT_DEV_LONG:
                    /* Carries three more words */
                    Used = 4;
                    break;
            }
        }

#ifdef KD5143_PCH
        /* A long event running past the end restarts at the first entry */
        Dwc.EventIndex += Used;
        if (Dwc.EventIndex >= EVENT_ENTRIES)
            Dwc.EventIndex = 0;
#else
        Dwc.EventIndex = (Dwc.EventIndex + Used) % EVENT_ENTRIES;
#endif
        DwcWrite(DWC3_GEVNTCOUNT, Used * sizeof(ULONG));
    }

    return STATUS_SUCCESS;
}

/**
 * @brief Brings up every endpoint of a configuration descriptor.
 *
 * @param[in] Configuration
 * The whole configuration descriptor for the current speed.
 */
NTSTATUS
NTAPI
Kd5143UdcConfigureEndpoints(
    _In_reads_bytes_(Length) const UCHAR *Configuration,
    _In_ ULONG Length)
{
    const UCHAR *Current = Configuration;
    const UCHAR *End = Configuration + Length;
    const UCHAR *Companion;

    /* Transfer resources are handed out again from the first one after the control endpoint */
    DwcEndpointCommand(0, DEPCMD_DEPSTARTCFG | DEPCMD_PARAM(2), 0, 0, 0);

    while (Current + 2 <= End && Current[0] >= 2)
    {
        if (Current[1] == 5 && Current[0] >= 7)
        {
            Companion = Current + Current[0];
            if (Companion + 6 > End || Companion[1] != 0x30)
                Companion = NULL;

            DwcConfigureEndpoint(FALSE, Current, Companion);
        }

        Current += Current[0];
    }

    if (Dwc.BusSpeed == KD5143_SPEED_SUPER)
    {
        DwcWaitCommandIdle(0);
        DwcWrite(DWC3_DALEPENA, DwcRead(DWC3_DALEPENA) | 3);
        DwcWaitCommandIdle(0);
    }

    Dwc.Configured = TRUE;
    return STATUS_SUCCESS;
}

/**
 * @brief Waits for the host to ask for a control status stage before it is started.
 */
static
VOID
DwcWaitForStatusStage(VOID)
{
    KD5143_EVENT Ignored;
    ULONG Waited;

    Dwc.StatusWait = TRUE;
    Dwc.StatusReady = FALSE;

    for (Waited = 0; Waited < STATUS_WAIT_US; Waited += STATUS_WAIT_STEP_US)
    {
        Kd5143UdcPoll(&Ignored);
        if (Dwc.StatusReady)
            break;

        KeStallExecutionProcessor(STATUS_WAIT_STEP_US);
    }

    if (!Dwc.StatusReady)
        Kd5143Trace(KD5143_MODULE ": timed out waiting for the status stage\n");

    Dwc.StatusWait = FALSE;
}

/**
 * @brief Queues one transfer on an endpoint.
 *
 * On the control endpoint the TRB type follows from the direction of the
 * request and of the transfer: a data stage, or a status stage that waits for
 * the host to ask for it.
 *
 * @param[in] Buffer
 * One of the transfer buffers of the DMA block.
 */
NTSTATUS
NTAPI
Kd5143UdcTransfer(
    _In_ UCHAR Endpoint,
    _In_ BOOLEAN In,
    _In_ PUCHAR Buffer,
    _In_ ULONG Length)
{
    ULONG Physical = Endpoint * 2 + (In ? 1 : 0);
    ULONG_PTR Offset;
    PKD5143_TRB Trb;
    ULONG64 Address;
    ULONG Index, Type;
    BOOLEAN DataStage;
    USHORT SetupLength;

    Offset = (ULONG_PTR)(Buffer - &Dwc.Dma->Buffers[0][0]);
    Index = (ULONG)(Offset / KD5143_BUFFER_BYTES);
    if (Buffer < &Dwc.Dma->Buffers[0][0] || Index >= KD5143_BUFFER_COUNT || (Offset % KD5143_BUFFER_BYTES) != 0)
    {
        Kd5143Trace(KD5143_MODULE ": transfer buffer %p is not one of ours\n", Buffer);
        return STATUS_INVALID_PARAMETER;
    }

    if (Physical >= KD5143_ENDPOINTS)
        return STATUS_INVALID_PARAMETER;

    Trb = DwcTakeTrb(Physical);
    if (Trb == NULL)
        return STATUS_INVALID_PARAMETER;

    Address = DwcPhysical(Buffer);
    Trb->BufferLow = (ULONG)Address;
    Trb->BufferHigh = (ULONG)(Address >> 32);
    Trb->Size = Length & TRB_SIZE_MASK;

    if (Endpoint == 0)
    {
        DwcQueuePush(&Dwc.Endpoints[Physical], Trb, (LONG)Index, Length);

        if (Dwc.Dma->Setup[0] & 0x80)
            DataStage = In;
#ifdef KD5143_PCH
        else
            DataStage = !In;
#else
        else
            DataStage = !In && !Dwc.SelPending;
#endif

        SetupLength = (USHORT)(Dwc.Dma->Setup[6] | (Dwc.Dma->Setup[7] << 8));
        if (DataStage)
            Type = TRB_TYPE_DATA;
        else
            Type = SetupLength ? TRB_TYPE_STATUS3 : TRB_TYPE_STATUS2;

        Trb->Control = (Trb->Control & ~TRB_TYPE_MASK) | Type;
        if (Type == TRB_TYPE_STATUS3 || (Type == TRB_TYPE_STATUS2 && In))
            DwcWaitForStatusStage();

        Trb->Control |= TRB_LST | TRB_IOC | TRB_HWO;

        Address = DwcPhysical(Trb);
        DwcEndpointCommand(Physical, DEPCMD_STARTTRANSFER, (ULONG)(Address >> 32), (ULONG)Address, 0);
        return STATUS_SUCCESS;
    }

    Type = TRB_TYPE_NORMAL;
    if (!In)
        Type |= TRB_CSP | TRB_ISP_IMI;

    Trb->Control = (Trb->Control & ~TRB_TYPE_MASK) | Type | TRB_IOC | TRB_HWO;

    DwcEndpointCommand(Physical,
                       DEPCMD_UPDATETRANSFER | DEPCMD_PARAM(Dwc.Endpoints[Physical].Resource) | DEPCMD_CMDIOC,
                       0,
                       0,
                       0);

    DwcQueuePush(&Dwc.Endpoints[Physical], Trb, (LONG)Index, Length);
    return STATUS_SUCCESS;
}

/**
 * @brief Stalls or clears an endpoint. Stalling the control endpoint arms it for the next request.
 */
NTSTATUS
NTAPI
Kd5143UdcSetStall(
    _In_ UCHAR Endpoint,
    _In_ BOOLEAN In,
    _In_ BOOLEAN Stall)
{
    ULONG Physical = Endpoint * 2 + (In ? 1 : 0);

    if (Physical >= KD5143_ENDPOINTS)
        return STATUS_INVALID_PARAMETER;

    DwcEndpointCommand(Physical, Stall ? DEPCMD_SETSTALL : DEPCMD_CLEARSTALL, 0, 0, 0);
    if (Stall && Endpoint == 0)
        DwcArmSetup();

    return STATUS_SUCCESS;
}

/* The stall state is not tracked, as in the Windows driver, so no endpoint reads as halted */
BOOLEAN
NTAPI
Kd5143UdcIsStalled(
    _In_ UCHAR Endpoint,
    _In_ BOOLEAN In)
{
    UNREFERENCED_PARAMETER(Endpoint);
    UNREFERENCED_PARAMETER(In);

    return FALSE;
}

/**
 * @brief The largest packet an endpoint type has at a speed, used to decide on a zero length packet.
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
            return (Type == 0 || Type == 2) ? (USHORT)(Type ? 512 : 64) : 1024;

        case KD5143_SPEED_SUPER:
            return (Type == 0) ? 512 : 1024;
    }

    return 0;
}

/* The class layer adds the zero length packet itself, the controller has no such flag */
BOOLEAN
NTAPI
Kd5143UdcSendsZeroLength(VOID)
{
    return FALSE;
}

#ifdef KD5143_PCH

/* The frame number the controller is on */
ULONG
NTAPI
Kd5143UdcFrameStamp(VOID)
{
    return DWC3_DSTS_SOFFN(DwcRead(DWC3_DSTS));
}

/**
 * @brief Time since a frame stamp, from the frame counter.
 *
 * Full and low speed count frames of a millisecond, the faster links 125
 * microsecond microframes. A counter that wrapped gives a huge value.
 */
ULONG
NTAPI
Kd5143UdcMicrosecondsSince(
    _In_ ULONG Stamp)
{
    ULONG Status = DwcRead(DWC3_DSTS);
    ULONG Frames = DWC3_DSTS_SOFFN(Status) - Stamp;

    return (Status & DWC3_DSTS_SPEED_FRAMES) ? Frames * 1000 : Frames * 125;
}

#endif
