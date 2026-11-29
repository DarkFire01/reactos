/*
 * PROJECT:     ReactOS Broadcom KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     NetXtreme chip discovery, reset, rings and packet flow
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "tg3.h"

#define TG3_FW_WAIT_POLLS       80000
#define TG3_BLOCK_STOP_POLLS    20
#define TG3_BLOCK_STOP_US       200
#define TG3_CPU_HALT_POLLS      10000
#define TG3_LEGACY_SHARED_SIZE  59520
#define TG3_TX_REPORT_SLOTS     32

#define TG3_RESET_KIND_INIT     1
#define TG3_RESET_KIND_SHUTDOWN 2
#define TG3_RESET_KIND_SUSPEND  4

#define TG3_CPU_RX              1
#define TG3_CPU_TX              2

/* Fast Ethernet only parts, vendor in the low word */
static const ULONG Tg3FastEthernetIds[] =
{
    0x170D14E4, 0x170E14E4, 0x164D14E4, 0x166E14E4, 0x167E14E4, 0x171214E4, 0x171314E4,
    0x167F14E4, 0x16A014E4, 0x169414E4, 0x166D14E4, 0x16B214E4, 0x16B614E4
};

/* Receive and send engines in the order a halt stops them */
static const USHORT Tg3StopFirst[] =
{
    MAC_RX_MODE, RCVBDI_MODE, RCVLPC_MODE, RCVLSC_MODE, RCVDBDI_MODE, RCVDCC_MODE,
    RCVCC_MODE, SNDBDS_MODE, SNDBDI_MODE, SNDDATAI_MODE, RDMAC_MODE, SNDDATAC_MODE,
    DMAC_MODE, SNDBDC_MODE
};

static const USHORT Tg3StopSecond[] = { MAC_TX_MODE, HOSTCC_MODE, WDMAC_MODE, MBFREE_MODE };
static const USHORT Tg3StopLast[] = { BUFMGR_MODE, MEMARB_MODE };

/* Send engines started last, with their enable values */
typedef struct _TG3_REG_WRITE
{
    USHORT Register;
    ULONG Value;
} TG3_REG_WRITE;

static const TG3_REG_WRITE Tg3StartSend[] =
{
    { SNDDATAC_MODE, ENABLE_BIT },
    { SNDBDC_MODE, BUFMGR_MODE_ENABLE_ATTN },
    { RCVBDI_MODE, BUFMGR_MODE_ENABLE_ATTN },
    { RCVDBDI_MODE, RCVDBDI_MODE_DEFAULT },
    { SNDDATAI_MODE, ENABLE_BIT },
    { SNDBDI_MODE, BUFMGR_MODE_ENABLE_ATTN },
    { SNDBDS_MODE, BUFMGR_MODE_ENABLE_ATTN }
};

/* MEMORY *********************************************************************/

/**
 * @brief Carves a 64 byte aligned, zeroed block out of the driver memory.
 */
static
BOOLEAN
Tg3Allocate(
    _In_ PTG3_ADAPTER Adapter,
    _In_ ULONG Size,
    _Out_ PVOID *Virtual,
    _Out_opt_ PPHYSICAL_ADDRESS Physical)
{
    ULONG Rounded = (Size + TG3_ALLOC_ALIGN - 1) & ~(TG3_ALLOC_ALIGN - 1);

    *Virtual = Adapter->Memory + Adapter->MemoryUsed;
    if (Physical != NULL)
        Physical->QuadPart = Adapter->MemoryPhysical.QuadPart + Adapter->MemoryUsed;

    Adapter->MemoryUsed += Rounded;
    if (Adapter->MemoryUsed > Adapter->MemoryLength)
        return FALSE;

    RtlZeroMemory(*Virtual, Rounded);
    return TRUE;
}

static
ULONG
Tg3CoalesceAllocation(
    _In_ PTG3_ADAPTER Adapter)
{
    if (TG3_CHIPREV(Adapter->ChipRevId) == CHIPREV_5700_BX)
        return Adapter->CoalesceBufferSize + TG3_COALESCE_EXTRA_5700BX;

    return Adapter->CoalesceBufferSize;
}

ULONG
NTAPI
Tg3MemoryRequired(
    _In_ PTG3_ADAPTER Adapter)
{
    ULONG Shared = TG3_LEGACY_SHARED_SIZE;

    if (Adapter->CoalesceBufferSize != 0)
        Shared += Tg3CoalesceAllocation(Adapter) * Adapter->TxPacketCount;

    return TG3_PACKET_SIZE * (Adapter->TxPacketCount + Adapter->RxPacketCount) +
           TG3_RX_BUFFER_SIZE * Adapter->RxPacketCount + Shared;
}

/* Packet counts and interrupt coalescing for polled operation */
VOID
NTAPI
Tg3DefaultConfig(
    _In_ PTG3_ADAPTER Adapter)
{
    Adapter->TxPacketCount = TG3_TX_PACKETS;
    Adapter->RxPacketCount = TG3_RX_PACKETS;
    Adapter->CoalesceBufferSize = TG3_COALESCE_BUFFER;
}

/* CHIP CONTROL ***************************************************************/

static
VOID
Tg3EnableMemoryArbiter(
    _In_ PTG3_ADAPTER Adapter)
{
    ULONG Value = 0;

    if (Tg3Is571xClass(Adapter))
        Value = Tg3Read(Adapter, MEMARB_MODE);

    Tg3Write(Adapter, MEMARB_MODE, Value | ENABLE_BIT);
}

static
BOOLEAN
Tg3HaltCpu(
    _In_ PTG3_ADAPTER Adapter,
    _In_ ULONG Cpu)
{
    ULONG Mode = RX_CPU_MODE, State = RX_CPU_STATE;
    ULONG Index;

    if (Cpu != TG3_CPU_RX)
    {
        /* The 5705 class has no TX CPU */
        if (Tg3Is5705Class(Adapter))
            return FALSE;

        Mode = TX_CPU_MODE;
        State = TX_CPU_STATE;
    }

    for (Index = 0; Index < TG3_CPU_HALT_POLLS; Index++)
    {
        Tg3Write(Adapter, State, 0xFFFFFFFF);
        Tg3Write(Adapter, Mode, TX_RX_CPU_HALT);
        if (Tg3Read(Adapter, Mode) & TX_RX_CPU_HALT)
            break;
    }

    if (Cpu == TG3_CPU_RX)
    {
        Tg3Write(Adapter, State, 0xFFFFFFFF);
        Tg3Write(Adapter, Mode, TX_RX_CPU_HALT);
        Tg3Delay(10);
    }

    return Index == TG3_CPU_HALT_POLLS;
}

/* Clears a stale MSI or PM register value on parts that keep it */
static
VOID
Tg3ClearInterruptState(
    _In_ PTG3_ADAPTER Adapter)
{
    ULONG Asic = TG3_ASIC(Adapter->ChipRevId);
    ULONG Offset = TG3PCI_MSI_DATA_LEGACY;

    if (Asic == ASIC_REV_5717 || Asic == ASIC_REV_5718 || Asic == ASIC_REV_5719 ||
        Asic == ASIC_REV_5720 || Asic == 0x5724 || Asic == ASIC_REV_57766 ||
        Asic == ASIC_REV_57765 || Asic == ASIC_REV_5762)
    {
        Offset = TG3PCI_PM_CTRL_STAT;
    }

    if (BcmReadConfig32(Offset) == 0)
        BcmWriteConfig32(Offset, 0);
}

static
VOID
Tg3DisableInterrupts(
    _In_ PTG3_ADAPTER Adapter)
{
    Tg3Write(Adapter, TG3PCI_MISC_HOST_CTRL, Adapter->MiscHostCtrl | MISC_HOST_CTRL_MASK_PCI_INT);
    Tg3Write(Adapter, MAILBOX_INTERRUPT_0, 1);
}

VOID
NTAPI
Tg3EnableInterrupts(
    _In_ PTG3_ADAPTER Adapter)
{
    if (Adapter->InterruptsMasked)
    {
        Tg3Write(Adapter, TG3PCI_MISC_HOST_CTRL, Adapter->MiscHostCtrl | MISC_HOST_CTRL_MASK_PCI_INT);
        Tg3Write(Adapter, MAILBOX_INTERRUPT_0, 0);
        return;
    }

    Tg3Write(Adapter, TG3PCI_MISC_HOST_CTRL, Adapter->MiscHostCtrl & ~MISC_HOST_CTRL_MASK_PCI_INT);
    Tg3Write(Adapter, MAILBOX_INTERRUPT_0, 0);
    if (Adapter->StatusBlock->Status & SD_STATUS_UPDATED)
        Tg3SetLocalCtrl(Adapter, Adapter->GrcLocalCtrl | GRC_LCLCTRL_INT_ON_ATTN);
}

/* Clears an engine's enable bit and gives it a moment to stop */
static
VOID
Tg3StopBlock(
    _In_ PTG3_ADAPTER Adapter,
    _In_ ULONG Register)
{
    ULONG Index;

    Tg3Write(Adapter, Register, Tg3Read(Adapter, Register) & ~ENABLE_BIT);
    for (Index = 0; Index < TG3_BLOCK_STOP_POLLS; Index++)
    {
        if ((Tg3Read(Adapter, Register) & ENABLE_BIT) == 0)
            break;

        Tg3Delay(TG3_BLOCK_STOP_US);
    }
}

static
VOID
Tg3StopBlocks(
    _In_ PTG3_ADAPTER Adapter,
    _In_reads_(Count) const USHORT *List,
    _In_ ULONG Count)
{
    ULONG Index;

    for (Index = 0; Index < Count; Index++)
        Tg3StopBlock(Adapter, List[Index]);
}

/* Keeps the 5719 and 5720 read DMA from splitting long requests badly */
static
VOID
Tg3RdmaWorkaround(
    _In_ PTG3_ADAPTER Adapter)
{
    ULONG Lengths[2];
    PUSHORT Length = (PUSHORT)Lengths;
    ULONG Control, Bit;
    ULONG Index;

    if (!Adapter->RdmaWorkaround)
        return;

    Lengths[0] = Tg3Read(Adapter, RDMAC_LENGTH_0);
    Lengths[1] = Tg3Read(Adapter, RDMAC_LENGTH_1);
    Control = Tg3Read(Adapter, RDMAC_LSO_CRPTEN_CTRL);

    for (Index = 0; Index < 4; Index++)
    {
        if (Length[Index] > RDMAC_MAX_DMA_LENGTH)
            break;
    }

    Bit = TG3_ASIC(Adapter->ChipRevId) == ASIC_REV_5719 ? RDMAC_CRPTEN_5719 : RDMAC_CRPTEN_5720;
    if (Index == 4)
    {
        Adapter->RdmaWorkaround = FALSE;
        Control &= ~Bit;
    }
    else
    {
        Control |= Bit;
    }

    Tg3Write(Adapter, RDMAC_LSO_CRPTEN_CTRL, Control);
}

/**
 * @brief Resets the core and waits for the bootcode to come back.
 *
 * @param[in] Kind
 * What the management firmware is told the driver is doing.
 */
static
VOID
Tg3ResetChip(
    _In_ PTG3_ADAPTER Adapter,
    _In_ ULONG Kind)
{
    ULONG Asic = TG3_ASIC(Adapter->ChipRevId);
    ULONG Saved10Mb = 0, Saved1000Mb = 0, SavedAware = 0;
    ULONG LinkControl = 0;
    ULONG Value, Reset;
    ULONG Index;
    BOOLEAN KeepClocks;

    Tg3EnableMemoryArbiter(Adapter);
    Tg3Delay(1);
    Tg3WriteSram(NIC_SRAM_FIRMWARE_MBOX, NIC_SRAM_FIRMWARE_MBOX_MAGIC1);
    Tg3NvramAcquireLock(Adapter);
    Tg3WriteSram(NIC_SRAM_FW_DRV_STATE_MBOX, Kind);

    if (Adapter->PcieClass && Tg3Read(Adapter, PCIE_PHY_TSTCTL) == PCIE_PHY_TSTCTL_PSCRAM)
        Tg3Write(Adapter, PCIE_PHY_TSTCTL, PCIE_PHY_TSTCTL_PCIE10);

    Reset = GRC_MISC_CFG_GPHY_KEEP_PWR | GRC_MISC_CFG_CORECLK_RESET;
    if (Adapter->PcieClass)
    {
        if (Asic == ASIC_REV_5784 || Asic == ASIC_REV_5761)
        {
            LinkControl = BcmReadConfig32(TG3PCI_PCIE_LNKCTL);
            if ((LinkControl & PCIE_LNKCTL_CLKREQ_EN) && (LinkControl & PCIE_LNKCTL_ASPM_MASK) == PCIE_LNKCTL_ASPM_MASK)
            {
                BcmWriteConfig32(TG3PCI_PCIE_LNKCTL, LinkControl & ~PCIE_LNKCTL_CLKREQ_EN);
                Tg3Delay(10);
            }
        }

        Tg3Write(Adapter, GRC_MISC_CFG, Tg3Read(Adapter, GRC_MISC_CFG) | GRC_MISC_CFG_DISABLE_GRC_RESET_ON_PCIE);
        if (Adapter->ChipRevId == CHIPREV_ID_5750_A0)
            BcmWriteConfig32(TG3PCI_CLOCK_CTRL, 0x00101000);

        Reset |= GRC_MISC_CFG_DISABLE_GRC_RESET_ON_PCIE;
    }

    if ((Adapter->Flags & TG3_FLAG_APE) && !Tg3ApeFirmwareNotReady(Adapter))
    {
        Tg3ApeInitLocks(Adapter);
        Tg3ApeLock(Adapter, APE_LOCK_GRC);
    }

    if (Adapter->Flags & TG3_FLAG_APE_PHY_LOCK)
        Tg3ApeLock(Adapter, APE_LOCK_PHY0);

    Tg3Write(Adapter, GRC_MISC_CFG, Reset);
    Tg3Delay(40);

    if (Adapter->Flags & TG3_FLAG_APE_PHY_LOCK)
        Tg3ApeUnlock(Adapter, APE_LOCK_PHY0);

    if (Adapter->Flags & TG3_FLAG_APE)
        Tg3ApeUnlock(Adapter, APE_LOCK_GRC);

    if (Adapter->PcieClass && Adapter->ChipRevId == CHIPREV_ID_5750_A0)
        Tg3Delay(500000);

    BcmWriteConfig32(TG3PCI_COMMAND, Adapter->PciCommand);
    BcmWriteConfig32(TG3PCI_MISC_HOST_CTRL, Adapter->MiscHostCtrl);
    if (Adapter->PciX)
        BcmWriteConfig32(TG3PCI_X_COMMAND, Adapter->PciXCommand);

    Tg3EnableMemoryArbiter(Adapter);

    /* Aspen parts without NVRAM lose their link aware clocks over a reset */
    KeepClocks = Tg3IsAspen(Adapter) && Adapter->NvramType == TG3_NVRAM_TYPE_NONE;
    if (KeepClocks)
    {
        Saved10Mb = Tg3Read(Adapter, CPMU_LSPD_10MB_CLK);
        Saved1000Mb = Tg3Read(Adapter, CPMU_LSPD_1000MB_CLK);
        SavedAware = Tg3Read(Adapter, CPMU_LNK_AWARE_PWRMD);
        Tg3Write(Adapter, CPMU_LSPD_10MB_CLK, 0);
        Tg3Write(Adapter, CPMU_LSPD_1000MB_CLK, 0);
        Tg3Write(Adapter, CPMU_LNK_AWARE_PWRMD, 0);
    }

    Value = GRC_MODE_SWAP_DEFAULT;
    if (Adapter->Flags & TG3_FLAG_APE)
        Value |= Tg3Read(Adapter, GRC_MODE);
    Tg3Write(Adapter, GRC_MODE, Value);

    for (Index = 0; Index < TG3_FW_WAIT_POLLS; Index++)
    {
        if (Tg3ReadSram(NIC_SRAM_FIRMWARE_MBOX) == NIC_SRAM_FIRMWARE_DONE)
            break;

        Tg3Delay(10);
    }

    if (KeepClocks)
    {
        Tg3Write(Adapter, CPMU_LSPD_10MB_CLK, Saved10Mb);
        Tg3Write(Adapter, CPMU_LSPD_1000MB_CLK, Saved1000Mb);
        Tg3Write(Adapter, CPMU_LNK_AWARE_PWRMD, SavedAware);
    }

    Tg3WriteSram(NIC_SRAM_FW_DRV_STATE_MBOX, Kind);
    Tg3Delay(10000);

    if (Adapter->DeviceId == TG3_DEV_5720)
        Tg3Write(Adapter, CPMU_CLCK_ORIDE_ENABLE, Tg3Read(Adapter, CPMU_CLCK_ORIDE_ENABLE) & ~CPMU_CLCK_ORIDE_MAC_ORIDE);

    if (Adapter->ChipRevId == CHIPREV_ID_57765_A0 && Adapter->NvramType == TG3_NVRAM_TYPE_SELFBOOT_HW)
    {
        Value = Tg3Read(Adapter, GRC_MODE) | GRC_MODE_PCIE_HI_1K_EN;
        Tg3Write(Adapter, GRC_MODE, Value);
        Tg3Write(Adapter, PCIE_PL_LO_PHYCTL1, Tg3Read(Adapter, PCIE_PL_LO_PHYCTL1) | PCIE_PL_LO_PHYCTL1_L1PLLPD);
        Tg3Write(Adapter, GRC_MODE, Value & ~GRC_MODE_PCIE_HI_1K_EN);
        Tg3Write(Adapter, TG3PCI_DMA_RW_CTRL, Tg3Read(Adapter, TG3PCI_DMA_RW_CTRL) & 0xFFFFFC7F);
    }

    if (Tg3Is575xClass(Adapter))
    {
        BcmWriteConfig32(TG3PCI_PCIE_DEVCTL, BcmReadConfig32(TG3PCI_PCIE_DEVCTL) & PCIE_DEVCTL_DISABLE_BITS);
        if (Adapter->ChipRevId == CHIPREV_ID_5750_A0)
        {
            Tg3WriteIndirect(TG3_IND_PCIE_SERDES_CTRL,
                             Tg3ReadIndirect(TG3_IND_PCIE_SERDES_CTRL) | PCIE_GEN2_SERDES_WORKAROUND);
        }
    }

    if (Adapter->PcieClass)
    {
        if (Asic == ASIC_REV_5784 || Asic == ASIC_REV_5761)
        {
            BcmWriteConfig32(TG3PCI_PCIE_LNKCTL, LinkControl);
            Tg3Delay(10);
        }

        if (Adapter->ChipRevId != CHIPREV_ID_5750_A0)
            Tg3Write(Adapter, PCIE_TLDLPL_PORT, Tg3Read(Adapter, PCIE_TLDLPL_PORT) | PCIE_TLDLPL_DATA_FIFO_FIX);
    }

    BcmWriteConfig32(TG3PCI_CACHELINESZ, Adapter->CacheLineReg);
    Tg3WriteIndirect(TG3_IND_SUBSYS_ID, Adapter->SubsystemVendorId | ((ULONG)Adapter->SubsystemId << 16));

    if (Adapter->ChipRevId == 0x57780000)
        Tg3Write(Adapter, PCIE_PL_LO_PHYCTL5, PCIE_PL_LO_PHYCTL5_DEFAULT);

    if ((Adapter->DeviceId >= 0x1690 && Adapter->DeviceId <= 0x1692) || Adapter->DeviceId == 0x1694)
        Tg3Write(Adapter, PCIE_PL_LO_PHYCTL9, PCIE_PL_LO_PHYCTL9_DEFAULT);
}

/* RINGS **********************************************************************/

/* Posts every free receive buffer to the standard ring */
VOID
NTAPI
Tg3PostRxBuffers(
    _In_ PTG3_ADAPTER Adapter)
{
    PTG3_PACKET Packet;
    PTG3_RX_BD Bd;
    ULONG Posted = 0;

    while ((Packet = Tg3QueuePop(&Adapter->RxFree)) != NULL)
    {
        /* Only standard ring buffers are posted, anything else is dropped */
        if (!Packet->StdRing)
            break;

        Bd = &Adapter->StdRing[Adapter->StdProducer];
        Bd->Flags = RXD_FLAG_END;
        Bd->Length = TG3_RX_BUFFER_SIZE;
        Bd->AddressLow = Packet->BufferPhysical.LowPart;
        Bd->AddressHigh = Packet->BufferPhysical.HighPart;
        Bd->Opaque = (ULONG)((PUCHAR)Packet - Adapter->PacketBase);
        Adapter->StdProducer = (Adapter->StdProducer + 1) & (TG3_STD_RING_SIZE - 1);
        Posted++;
    }

    if (Posted != 0)
    {
        KeMemoryBarrier();
        Tg3Write(Adapter, MAILBOX_RCV_STD_PROD_IDX, Adapter->StdProducer);
        Adapter->StdPosted += Posted;
    }
}

static
VOID
Tg3ServiceRx(
    _In_ PTG3_ADAPTER Adapter)
{
    volatile TG3_STATUS_BLOCK *Status = Adapter->StatusBlock;
    PTG3_PACKET Packet;
    PTG3_RX_BD Bd;
    ULONG Consumer = Adapter->RetConsumer;

    while (Consumer != Status->Index[0].RxProducer)
    {
        Bd = &Adapter->RetRing[Consumer];
        Packet = (PTG3_PACKET)(Adapter->PacketBase + Bd->Opaque);

        if (Bd->ErrorFlags == 0 || Bd->ErrorFlags == RXD_ERR_ODD_NIBBLE)
        {
            Packet->Status = 0;
            Packet->Flags = 0;
            Packet->Length = Bd->Length - 4;
            if (Bd->Flags & RXD_FLAG_VLAN)
            {
                Packet->Flags |= 1;
                Packet->VlanTag = Bd->VlanTag;
            }

            if (Bd->Flags & RXD_FLAG_TCPUDP_CSUM)
            {
                Packet->Flags |= 2;
                Packet->TcpUdpChecksum = Bd->IpChecksum;
            }

            if (Bd->Flags & RXD_FLAG_IS_TCP)
                Packet->Flags |= 8;

            if (Bd->Flags & RXD_FLAG_IP_CSUM)
            {
                Packet->IpChecksum = Bd->TcpUdpChecksum;
                Packet->Flags |= 4;
            }
        }
        else
        {
            /* Errored frames keep whatever length the buffer had last */
            Packet->Status = 1;
        }

        if (Packet->StdRing)
            Adapter->StdPosted--;

        Tg3QueuePush(&Adapter->RxReceived, Packet);
        Consumer = (Consumer + 1) & (Adapter->RetRingSize - 1);
    }

    Adapter->RetConsumer = Consumer;
    Tg3Write(Adapter, MAILBOX_RCVRET_CON_IDX_0, Consumer);
}

/**
 * @brief Moves queued packets onto the send ring while descriptors last.
 */
static
VOID
Tg3SendPending(
    _In_ PTG3_ADAPTER Adapter)
{
    PTG3_PACKET Packet;
    PTG3_TX_BD Bd;
    ULONG Producer;
    ULONG LengthFlags;
    ULONG Asic = TG3_ASIC(Adapter->ChipRevId);

    if (Asic == ASIC_REV_5719 || Asic == ASIC_REV_5720)
        Tg3RdmaWorkaround(Adapter);

    while ((Packet = Tg3QueuePeek(&Adapter->TxPending)) != NULL)
    {
        if (Packet->FragmentCount >= Adapter->SendFreeBds)
            return;

        Adapter->SendFreeBds -= Packet->FragmentCount;

        /* Every frame here is one fragment */
        Producer = Adapter->SendProducer;
        Bd = &Adapter->SendRing[Producer];
        Bd->AddressHigh = Packet->FramePhysical.HighPart;
        Bd->AddressLow = Packet->FramePhysical.LowPart;
        LengthFlags = Packet->FragmentLength << 16;
        if (Packet->Flags & 1)
            LengthFlags |= TXD_FLAG_VLAN;
        if (Packet->Flags & 0x10)
            LengthFlags |= TXD_FLAG_COAL_NOW;
        Bd->VlanTag = Packet->VlanTag;
        Producer = (Producer + 1) & (TG3_SEND_RING_SIZE - 1);

        LengthFlags |= TXD_FLAG_END;
        if (Packet->Length < TG3_MIN_FRAME_5700 && TG3_CHIPREV(Adapter->ChipRevId) == CHIPREV_5700_AX)
            LengthFlags = (LengthFlags & 0xFFFF) | (TG3_MIN_FRAME_5700 << 16);
        Bd->LengthFlags = LengthFlags;

        Tg3QueuePop(&Adapter->TxPending);
        Tg3QueuePush(&Adapter->TxActive, Packet);
        Adapter->SendProducer = Producer;

        KeMemoryBarrier();
        Tg3Write(Adapter, MAILBOX_SNDHOST_PROD_IDX_0, Producer);
        if (TG3_CHIPREV(Adapter->ChipRevId) == CHIPREV_5700_BX)
            Tg3Write(Adapter, MAILBOX_SNDHOST_PROD_IDX_0, Producer);
    }
}

VOID
NTAPI
Tg3QueueSend(
    _In_ PTG3_ADAPTER Adapter,
    _In_ PTG3_PACKET Packet)
{
    Tg3QueuePush(&Adapter->TxPending, Packet);
    Tg3SendPending(Adapter);
}

VOID
NTAPI
Tg3ServiceInterrupts(
    _In_ PTG3_ADAPTER Adapter)
{
    volatile TG3_STATUS_BLOCK *Status = Adapter->StatusBlock;
    PTG3_PACKET Packet;
    BOOLEAN LinkChange;
    ULONG MacStatus;
    ULONG Consumer;

    if (Adapter->LinkChangeMode != 1)
    {
        LinkChange = (Status->Status & SD_STATUS_LINK_CHG) != 0;
        Status->Status = 0;
    }
    else
    {
        Status->Status = 0;
        MacStatus = Tg3Read(Adapter, MAC_STATUS);
        if (Adapter->PhyIntMode == 1 && (MacStatus & MAC_STATUS_MI_INTERRUPT))
            LinkChange = TRUE;
        else
            LinkChange = (MacStatus & MAC_STATUS_LNKSTATE_CHANGED) != 0;
    }

    if (LinkChange && !Adapter->LinkPollingOff)
        Tg3SetupPhy(Adapter);

    Tg3ServiceRx(Adapter);

    Consumer = Adapter->SendConsumer;
    while (Consumer != Status->Index[0].TxConsumer)
    {
        Packet = Tg3QueuePop(&Adapter->TxActive);
        if (Packet == NULL)
            break;

        Packet->Status = 0;
        Tg3QueuePush(&Adapter->TxDone, Packet);
        Consumer = (Consumer + Packet->FragmentCount) & (TG3_SEND_RING_SIZE - 1);
        Adapter->SendFreeBds += Packet->FragmentCount;
    }

    Adapter->SendConsumer = Consumer;

    if (Adapter->RxReceived.Count != 0)
        Tg3PostRxBuffers(Adapter);

    if (Adapter->TxPending.Count != 0)
        Tg3SendPending(Adapter);
}

/* RECEIVE FILTER *************************************************************/

VOID
NTAPI
Tg3SetMacAddress(
    _In_ PTG3_ADAPTER Adapter,
    _In_reads_(6) PUCHAR Address)
{
    ULONG Index;

    for (Index = 0; Index < 4; Index++)
    {
        Tg3Write(Adapter, MAC_ADDR_0_HIGH + 8 * Index, (Address[0] << 8) | Address[1]);
        Tg3Write(Adapter, MAC_ADDR_0_LOW + 8 * Index,
                 ((ULONG)Address[2] << 24) | (Address[3] << 16) | (Address[4] << 8) | Address[5]);
    }
}

VOID
NTAPI
Tg3SetReceiveMask(
    _In_ PTG3_ADAPTER Adapter,
    _In_ ULONG Mask)
{
    ULONG Known = TG3_RX_MASK_UNICAST | TG3_RX_MASK_MULTICAST | TG3_RX_MASK_ALL_MULTICAST |
                  TG3_RX_MASK_BROADCAST | TG3_RX_MASK_FLOW_RECEIVE | TG3_RX_MASK_PROMISCUOUS;
    ULONG Mode, Extra;
    ULONG Rule0, Rule1, Value;
    ULONG Rules, Index;

    Mode = Adapter->RxMode;
    if (Mask & TG3_RX_MASK_PROMISCUOUS)
    {
        Mode = (Mode & ~(MAC_RX_MODE_KEEP_VLAN_TAG | MAC_RX_MODE_PROMISC)) | MAC_RX_MODE_PROMISC;
    }
    else
    {
        Mode &= ~MAC_RX_MODE_PROMISC;
        if ((Adapter->Flags & TG3_FLAG_VLAN_STRIP) == 0)
            Mode |= MAC_RX_MODE_KEEP_VLAN_TAG;
    }

    if (Mask & ~Known)
        return;

    Extra = (Mask & TG3_RX_MASK_FLOW_RECEIVE) ? 0x60 : 0;
    if (Tg3IsSawtooth(Adapter) || Tg3IsLogan(Adapter))
        Extra |= MAC_RX_MODE_RSS_DEFAULT;

    Adapter->RxMode = (Mode & ~0x60) | Extra;
    Tg3Write(Adapter, MAC_RX_MODE, Adapter->RxMode);
    Adapter->ReceiveMask = Mask;

    /* No multicast list is ever loaded, so its hash stays empty */
    Value = (Mask & TG3_RX_MASK_ALL_MULTICAST) ? 0xFFFFFFFF : 0;
    for (Index = 0; Index < 4; Index++)
        Tg3Write(Adapter, MAC_HASH_REG_0 + 4 * Index, Value);

    if (Mask & TG3_RX_MASK_BROADCAST)
    {
        Rule0 = 0x42000000;
        Rule1 = 0x42000000;
        Value = 0x7FFFFFFF;
    }
    else
    {
        Rule0 = 0xC2000000;
        Rule1 = 0x86000004;
        Value = 0xFFFFFFFF;
    }

    Tg3Write(Adapter, MAC_RCV_RULE_0, Rule0);
    Tg3Write(Adapter, MAC_RCV_VALUE_0, Value);
    Tg3Write(Adapter, MAC_RCV_RULE_1, Rule1);
    Tg3Write(Adapter, MAC_RCV_VALUE_1, Value);

    Rules = (Adapter->Flags & TG3_FLAG_ASF_NEW_HANDSHAKE) ? 12 : 16;
    for (Index = 2; Index < Rules; Index++)
    {
        Tg3Write(Adapter, MAC_RCV_RULE_0 + 8 * Index, 0);
        Tg3Write(Adapter, MAC_RCV_VALUE_0 + 8 * Index, 0);
    }
}

/* ADAPTER DISCOVERY **********************************************************/

static
BOOLEAN
Tg3IsFastEthernet(
    _In_ ULONG VendorDevice)
{
    ULONG Index;

    for (Index = 0; Index < RTL_NUMBER_OF(Tg3FastEthernetIds); Index++)
    {
        if (Tg3FastEthernetIds[Index] == VendorDevice)
            return TRUE;
    }

    return FALSE;
}

/* Unpacks a MAC address kept as a 16 bit high half and a 32 bit low half */
static
VOID
Tg3UnpackAddress(
    _Out_writes_(6) PUCHAR Address,
    _In_ ULONG High,
    _In_ ULONG Low)
{
    Address[0] = (UCHAR)(High >> 8);
    Address[1] = (UCHAR)High;
    Address[2] = (UCHAR)(Low >> 24);
    Address[3] = (UCHAR)(Low >> 16);
    Address[4] = (UCHAR)(Low >> 8);
    Address[5] = (UCHAR)Low;
}

static
VOID
Tg3ReadPermanentAddress(
    _In_ PTG3_ADAPTER Adapter,
    _In_ ULONG RegisterHigh,
    _In_ ULONG RegisterLow)
{
    static const USHORT LegacyOffsets[] = { 0x7C, 0xCC, 0x208, 0x258 };
    ULONG High, Low;
    ULONG Offset;

    if (Adapter->NvramType == TG3_NVRAM_TYPE_NONE)
    {
        High = RegisterHigh;
        Low = RegisterLow;
    }
    else if (Adapter->NvramType != TG3_NVRAM_TYPE_EEPROM)
    {
        /* Self boot images keep one address per function */
        if (Adapter->FunctionNumber != 0)
        {
            Offset = 4 * Adapter->FunctionNumber;
            High = Tg3NvramRead(Adapter, Offset + 0x1C) >> 16;
            Low = Tg3NvramRead(Adapter, Offset + 0x34);
        }
        else
        {
            High = Tg3NvramRead(Adapter, 0);
            Low = Tg3NvramRead(Adapter, 4);
        }
    }
    else
    {
        Offset = LegacyOffsets[min(Adapter->FunctionNumber, 3)];
        High = Tg3NvramRead(Adapter, Offset);
        Low = Tg3NvramRead(Adapter, Offset + 4);
    }

    Tg3UnpackAddress(Adapter->PermanentAddress, High, Low);
}

/* Reads the configuration the bootcode leaves in NIC SRAM */
static
VOID
Tg3ReadSharedConfig(
    _In_ PTG3_ADAPTER Adapter,
    _Out_ PBOOLEAN Present,
    _Out_ PBOOLEAN Serdes,
    _Out_ PULONG PhyId)
{
    ULONG Config, Id;

    *Present = FALSE;
    *Serdes = FALSE;
    *PhyId = 0;

    Adapter->Flags = TG3_FLAG_VLAN_STRIP;
    if (Tg3ReadSram(NIC_SRAM_DATA_SIG) != NIC_SRAM_FIRMWARE_MBOX_MAGIC1)
        return;

    *Present = TRUE;
    Config = Tg3ReadSram(NIC_SRAM_DATA_CFG);
    if (!Tg3IsSawtooth(Adapter) || Adapter->ChipRevId == 0x05717000)
        *Serdes = (Config & NVCFG_PHY_TYPE_MASK) == NVCFG_PHY_TYPE_FIBER;
    else
        *Serdes = (Tg3Read(Adapter, 0x05B4) & SERDES_FIBER_5704_MAC) != 0;

    switch (Tg3ReadSram(NIC_SRAM_DATA_CFG_2) & NVCFG2_LED_MODE_MASK)
    {
        case NVCFG2_LED_MODE_MAC:
            if ((Config & NVCFG_LED_MODE_MASK) == NVCFG_LED_MODE_PHY_1)
                Adapter->LedMode = 1;
            else if ((Config & NVCFG_LED_MODE_MASK) == NVCFG_LED_MODE_PHY_2)
                Adapter->LedMode = 2;
            break;

        case NVCFG2_LED_MODE_PHY_1:
            Adapter->LedMode = 4;
            break;

        case NVCFG2_LED_MODE_PHY_2:
            Adapter->LedMode = 3;
            break;

        default:
            Adapter->LedMode = 5;
            break;
    }

    if (Tg3ReadSram(NIC_SRAM_DATA_CFG_2) & NVCFG2_CAPACITIVE_COUPLING)
        Adapter->Flags |= TG3_FLAG_CAPACITIVE;

    if (Config & NVCFG_ASF_ENABLE)
        Adapter->Flags |= TG3_FLAG_ASF;

    if (Config & NVCFG_ASF_NEW_HANDSHAKE)
        Adapter->Flags |= TG3_FLAG_ASF_NEW_HANDSHAKE;

    if ((Config & NVCFG_APE_ENABLE) && (Config & NVCFG_ASF_NEW_HANDSHAKE))
    {
        Adapter->Flags = (Adapter->Flags | TG3_FLAG_APE) & ~TG3_FLAG_ASF_NEW_HANDSHAKE;
        Tg3Write(Adapter, GRC_MODE, Tg3Read(Adapter, GRC_MODE) | 0x00010000);
    }

    if (Config & NVCFG_EEE_ENABLE)
        Adapter->Flags |= TG3_FLAG_EEE;

    if (Config & NVCFG_SHARED_100)
        Adapter->SharedConfig100 = TRUE;

    /* The bootcode keeps the ID in MII register order */
    Id = Tg3ReadSram(NIC_SRAM_DATA_PHY_ID);
    if (Id != 0)
        *PhyId = (Id & 0x3FF) | (((Id >> 16) | ((Id & 0xFFFFFC00) << 6)) << 10);

    Adapter->SerdesPreemphasis = (Tg3ReadSram(NIC_SRAM_DATA_CFG_2) & NVCFG2_SERDES_PREEMPHASIS) != 0;
}

static
BOOLEAN
Tg3IsKnownPhy(
    _In_ ULONG PhyId)
{
    ULONG Id = PhyId & TG3_PHY_ID_MASK;

    return Id == TG3_PHY_ID_BCM5400 || Id == TG3_PHY_ID_BCM5401 || Id == TG3_PHY_ID_BCM5411 ||
           Id == TG3_PHY_ID_BCM5701 || Id == TG3_PHY_ID_BCM8002;
}

/**
 * @brief Reads the PHY ID and decides how the PHY is driven.
 *
 * PHYs this module does not know by ID are driven as a BCM5701.
 */
static
VOID
Tg3IdentifyPhy(
    _In_ PTG3_ADAPTER Adapter,
    _In_ BOOLEAN SharedPresent,
    _In_ BOOLEAN Serdes,
    _In_ ULONG SharedPhyId)
{
    ULONG Value, Id;

    Tg3ReadPhy(Adapter, MII_PHYSID1, &Value);
    Adapter->PhyId = Value << 10;
    Tg3ReadPhy(Adapter, MII_PHYSID2, &Value);
    Adapter->PhyId |= ((Value & 0xFFFFFC00) << 16) | (Value & 0x3FF);

    Id = Adapter->PhyId & TG3_PHY_ID_MASK;
    if (Id == TG3_PHY_ID_BCM8002)
    {
        Adapter->Flags |= TG3_FLAG_FIBER;
    }
    else if (Id == TG3_PHY_ID_BCMAC131)
    {
        Adapter->Gigabit = FALSE;
    }
    else if (Id != TG3_PHY_ID_BCM5785_GPHY && Id != TG3_PHY_ID_BCM50610 &&
             Id != TG3_PHY_ID_BCM50610M && Id != TG3_PHY_ID_BCM57780_GPHY &&
             Id != TG3_PHY_ID_BCM50612)
    {
        if (SharedPresent)
        {
            Adapter->PhyId = SharedPhyId;
            if (Serdes)
                Adapter->Flags |= TG3_FLAG_FIBER;
        }
        else if (TG3_ASIC(Adapter->ChipRevId) != ASIC_REV_5700)
        {
            Adapter->PhyId = TG3_PHY_ID_BCM5701;
            return;
        }
    }

    if (!Tg3IsKnownPhy(Adapter->PhyId) && (Adapter->Flags & TG3_FLAG_FIBER) == 0)
        Adapter->PhyId = TG3_PHY_ID_BCM5701;
}

/* First touches of a copper PHY after power on */
static
VOID
Tg3PreparePhy(
    _In_ PTG3_ADAPTER Adapter)
{
    ULONG Asic = TG3_ASIC(Adapter->ChipRevId);
    ULONG Value;

    Adapter->LinkPollingOff = FALSE;
    Tg3ReadPhy(Adapter, MII_BMSR, &Value);
    Tg3ReadPhy(Adapter, MII_BMSR, &Value);
    if ((Value & BMSR_LSTATUS) && !Adapter->ResetPhyOnInit)
        return;

    if ((Adapter->Flags & TG3_FLAG_ASF) && Tg3IsEarlyChip(Adapter))
    {
        Tg3ResetPhy(Adapter, TRUE);
        Tg3WritePhy(Adapter, MII_CTRL1000, Adapter->Gigabit ? ADVERTISE_1000_ALL : 0);
        Tg3WritePhy(Adapter, MII_BMCR, BMCR_ANENABLE_RESTART);
    }

    if (Asic == ASIC_REV_5703)
    {
        Tg3WritePhy(Adapter, MII_TG3_AUX_CTRL, AUXCTL_SMDSP_ENABLE);
        Tg3WritePhy(Adapter, MII_TG3_DSP_ADDRESS, 0x201F);
        Tg3WritePhy(Adapter, MII_TG3_DSP_RW_PORT, 0x2AAA);
    }

    if (Adapter->ChipRevId == CHIPREV_ID_5704_A0)
    {
        Tg3WritePhy(Adapter, MII_TG3_MISC_SHDW, MISC_SHDW_5701_DSP);
        Tg3WritePhy(Adapter, MII_TG3_MISC_SHDW, MISC_SHDW_5701_DSP);
    }

    if (Adapter->WireSpeed && Asic != ASIC_REV_5785 && Asic != ASIC_REV_5906)
    {
        Tg3ReadPhy(Adapter, MII_TG3_AUX_CTRL, &Value);
        Tg3WritePhy(Adapter, MII_TG3_AUX_CTRL, (USHORT)(Value | AUXCTL_MISC_WREN | 0x17));
        Tg3WritePhy(Adapter, MII_TG3_AUX_CTRL, (USHORT)(Value | 0x17));
    }
}

/* Interrupt and LED modes from the chip, the board vendor and the PHY type */
static
VOID
Tg3PickLinkModes(
    _In_ PTG3_ADAPTER Adapter)
{
    ULONG ChipRev = TG3_CHIPREV(Adapter->ChipRevId);
    BOOLEAN Classic = TG3_ASIC(Adapter->ChipRevId) == ASIC_REV_5700;
    BOOLEAN Fiber = (Adapter->Flags & TG3_FLAG_FIBER) != 0;

    if (Fiber)
        Adapter->PhyIntMode = 2;

    if (Adapter->TaggedStatus && (Adapter->ChipRevId == 0x7200 || ChipRev == CHIPREV_5700_AX || ChipRev == CHIPREV_5700_BX))
        Adapter->TaggedStatus = FALSE;

    Adapter->HostCoalMode = (ChipRev == CHIPREV_5700_AX || ChipRev == CHIPREV_5700_BX) ? 0x600 : 0x700;

    if (Adapter->PhyIntMode == 0)
        Adapter->PhyIntMode = Classic ? 1 : 2;
    else if (Adapter->PhyIntMode == 3 && (ChipRev == CHIPREV_5700_AX || ChipRev == CHIPREV_5700_BX))
        Adapter->PhyIntMode = 1;

    if (Adapter->LinkChangeMode == 0)
        Adapter->LinkChangeMode = Classic ? 1 : 2;

    if (Tg3IsEarlyChip(Adapter))
    {
        /* Dell boards wire the link LED to the PHY */
        if (Adapter->SubsystemVendorId == 0x1028)
            Adapter->LedMode = 2;

        if (Classic)
        {
            if (Fiber)
                Adapter->LedMode = 1;
            return;
        }
    }

    if (Fiber)
    {
        Adapter->LedMode = 1;
    }
    else if (Adapter->LedMode == 2)
    {
        Adapter->PhyIntMode = 1;
        Adapter->LinkChangeMode = 1;
    }
}

/**
 * @brief Reads the chip identity and configuration and sets up the PHY.
 *
 * @param[in] Probe
 * TRUE to stop once the configuration is known, before the PHY is touched.
 */
BOOLEAN
NTAPI
Tg3GetAdapterInfo(
    _In_ PTG3_ADAPTER Adapter,
    _In_ BOOLEAN Probe)
{
    ULONG VendorDevice, Value, Misc;
    ULONG AddressHigh, AddressLow;
    ULONG SharedPhyId;
    ULONG Asic;
    BOOLEAN SharedPresent, Serdes;

    VendorDevice = BcmReadConfig32(0);
    Adapter->VendorId = (USHORT)VendorDevice;
    Adapter->DeviceId = (USHORT)(VendorDevice >> 16);
    if (!Tg3IsSupportedId(VendorDevice))
        return FALSE;

    Adapter->Gigabit = !Tg3IsFastEthernet(VendorDevice);
    BcmReadConfig32(TG3PCI_IRQ_LINE);

    Adapter->ChipRevId = BcmReadConfig32(TG3PCI_MISC_HOST_CTRL) >> 16;
    if (TG3_ASIC(Adapter->ChipRevId) == ASIC_REV_USE_PROD_ID_REG)
    {
        if (Tg3IsSawtooth(Adapter) || Tg3IsAspen(Adapter) || Tg3IsLogan(Adapter))
            Adapter->ChipRevId = Tg3Read(Adapter, CPMU_GEN2_PRODID_ASICREV);
        else
            Adapter->ChipRevId = BcmReadConfig32(TG3PCI_PRODID_ASICREV);
    }

    Value = BcmReadConfig32(TG3PCI_SUBSYSVENID);
    Adapter->SubsystemVendorId = (USHORT)Value;
    Adapter->SubsystemId = (USHORT)(Value >> 16);
    Adapter->CacheLineReg = BcmReadConfig32(TG3PCI_CACHELINESZ);
    BcmReadConfig32(TG3PCI_BASE0_HIGH);
    BcmReadConfig32(TG3PCI_BASE0_LOW);

    /* The 5700 B steppings in PCI-X mode need their writes through config space */
    Adapter->IndirectWrites = FALSE;
    if (BcmReadConfig32(TG3PCI_PCISTATE) & PCISTATE_CONV_PCI_MODE)
    {
        Adapter->PciX = FALSE;
    }
    else
    {
        Adapter->PciX = TRUE;
        if (TG3_CHIPREV(Adapter->ChipRevId) == CHIPREV_5700_BX)
        {
            Adapter->IndirectWrites = TRUE;
            Value = BcmReadConfig32(TG3PCI_X_TARGET_CTRL);
            BcmWriteConfig32(TG3PCI_X_TARGET_CTRL, (Value & ~3UL) | 0x8000);
        }
    }

    Value = BcmReadConfig32(TG3PCI_COMMAND) | PCI_COMMAND_ENABLE;
    if (Adapter->IndirectWrites)
        Value |= PCI_COMMAND_MEMORY_SERR;
    Adapter->PciCommand = Value & ~PCI_COMMAND_MWI;
    BcmWriteConfig32(TG3PCI_COMMAND, Adapter->PciCommand);

    Adapter->MiscHostCtrl = MISC_HOST_CTRL_DEFAULT;
    BcmWriteConfig32(TG3PCI_MISC_HOST_CTRL, Adapter->MiscHostCtrl);
    Tg3Write(Adapter, TG3PCI_MISC_HOST_CTRL, Adapter->MiscHostCtrl);
    Tg3Write(Adapter, GRC_MODE, GRC_MODE_SWAP_DEFAULT);

    Misc = Tg3Read(Adapter, GRC_MISC_CFG);
    Adapter->BondId = (UCHAR)((Misc >> GRC_MISC_CFG_BOARD_SHIFT) & GRC_MISC_CFG_BOARD_MASK);
    if (Adapter->ChipRevId == CHIPREV_ID_5752_A0_HW && ((Misc >> GRC_MISC_CFG_BOARD_SHIFT) & 0x0B) == 0)
        Adapter->ChipRevId = CHIPREV_ID_5752_A0;

    Asic = TG3_ASIC(Adapter->ChipRevId);
    Adapter->PcieClass = Tg3Is575xClass(Adapter);

    Adapter->FunctionNumber = 0;
    if (Asic == ASIC_REV_5704 || Tg3Is571xClass(Adapter))
    {
        if (Tg3Read(Adapter, TG3PCI_DUAL_MAC_CTRL) & DUAL_MAC_CTRL_ID)
            Adapter->FunctionNumber = 1;
    }

    if (Tg3IsSawtooth(Adapter))
    {
        Value = Tg3Read(Adapter, CPMU_PADRNG_CTL);
        if (Adapter->DeviceId == TG3_DEV_5719 || Adapter->DeviceId == TG3_DEV_5720 ||
            Adapter->ChipRevId == 0x05717200)
        {
            Adapter->FunctionNumber = (UCHAR)(Value >> CPMU_PADRNG_FUNC_SHIFT);
        }
        else if (Value & CPMU_PADRNG_FUNC_ID)
        {
            Adapter->FunctionNumber = 1;
        }
    }

    Tg3NvramInit(Adapter);

    Adapter->NvramType = TG3_NVRAM_TYPE_EEPROM;
    Value = Tg3NvramRead(Adapter, 0);
    if (Value != TG3_NVRAM_MAGIC)
    {
        Adapter->NvramType = TG3_NVRAM_TYPE_NONE;
        if ((Value & TG3_NVRAM_SELFBOOT_MASK) == TG3_NVRAM_SELFBOOT_FORMAT1)
        {
            Adapter->NvramType = TG3_NVRAM_TYPE_SELFBOOT;
            if (Asic == ASIC_REV_57780 || Tg3IsAspen(Adapter))
                Adapter->NvramType = TG3_NVRAM_TYPE_SELFBOOT_HW;
        }
    }

    if (Tg3IsSawtooth(Adapter))
        Tg3ApeInitSharedMemory(Adapter);

    AddressLow = Tg3Read(Adapter, MAC_ADDR_0_LOW);
    AddressHigh = Tg3Read(Adapter, MAC_ADDR_0_HIGH) & 0xFFFF;
    Tg3ReadPermanentAddress(Adapter, AddressHigh, AddressLow);

    if (AddressLow != 0)
        Tg3UnpackAddress(Adapter->StationAddress, AddressHigh, AddressLow);
    else
        RtlCopyMemory(Adapter->StationAddress, Adapter->PermanentAddress, sizeof(Adapter->StationAddress));

    /* Defaults, then the polled configuration on top */
    Adapter->InterruptsMasked = FALSE;
    Adapter->ResetPhyOnInit = TRUE;
    Adapter->TaggedStatus = FALSE;
    Adapter->PhyIntMode = 0;
    Adapter->LinkChangeMode = 0;
    Adapter->RenegotiatePending = FALSE;
    Adapter->LedMode = 0;
    Adapter->LinkStatus = TG3_LINK_DOWN;
    Adapter->DelayPciGrant = TRUE;
    Adapter->OneDmaAtOnce = 0xFFFFFFFF;
    Adapter->SplitMode = 0xFFFFFFFF;
    Adapter->SplitMaxRead = 0xFFFFFFFF;
    Adapter->RefillOnReset = TRUE;
    Adapter->WireSpeed = 0xFFFFFFFF;
    Adapter->LinkPollingOff = TRUE;
    Adapter->FlowCapability = TG3_FLOW_AUTO;
    Tg3DefaultConfig(Adapter);

    Adapter->MbufBase = 0x8000;
    Adapter->MbufSize = (Asic == ASIC_REV_5704) ? 0x10000 : 0x18000;
    if (Adapter->WireSpeed == 0xFFFFFFFF)
        Adapter->WireSpeed = 1;

    if (Asic == ASIC_REV_5704 && Adapter->BondId == 2)
    {
        if (Adapter->SplitMode == 0xFFFFFFFF)
            Adapter->SplitMode = 1;

        if (Adapter->SplitMaxRead == 0xFFFFFFFF || Adapter->SplitMaxRead - 1 > 2)
            Adapter->SplitMaxRead = 3;
    }
    else
    {
        Adapter->SplitMode = 0;
    }

    if (Adapter->PciX && (Asic == ASIC_REV_5704 || Tg3Is571xClass(Adapter)))
    {
        Value = (BcmReadConfig32(TG3PCI_X_COMMAND) & 0xFF81FFFF) | 0x00080000;
        if (Adapter->BondId == 2)
            Value |= (Adapter->SplitMaxRead & 7) << 20;
        Adapter->PciXCommand = Value;
        BcmWriteConfig32(TG3PCI_X_COMMAND, Value);
    }

    Tg3EnableMemoryArbiter(Adapter);
    Tg3ReadSharedConfig(Adapter, &SharedPresent, &Serdes, &SharedPhyId);

    Adapter->RetRingSize = Tg3Is5705Class(Adapter) ? TG3_RET_RING_SIZE_5705 : TG3_RET_RING_SIZE;
    if (Probe)
        return TRUE;

    if (Adapter->Flags & TG3_FLAG_ASF_NEW_HANDSHAKE)
    {
        Tg3AsfSendMailbox(Adapter, FWCMD_NICDRV_PAUSE_FW);
        Tg3HaltCpu(Adapter, TG3_CPU_RX);
        Tg3HaltCpu(Adapter, TG3_CPU_TX);
    }

    Adapter->PhyAddress = 1;
    if (Tg3IsSawtooth(Adapter))
        Adapter->PhyAddress = Adapter->FunctionNumber + (Serdes ? 8 : 1);

    Adapter->MiMode = MAC_MI_MODE_DEFAULT;
    Tg3Write(Adapter, MAC_MI_MODE, Adapter->MiMode);
    Tg3Delay(40);

    Tg3IdentifyPhy(Adapter, SharedPresent, Serdes, SharedPhyId);
    if ((Adapter->Flags & TG3_FLAG_FIBER) == 0)
        Tg3PreparePhy(Adapter);

    if (Adapter->ChipRevId == 0x05784100)
        Tg3ReadOtp(Adapter);

    Tg3PhyWorkarounds(Adapter);
    Tg3PickLinkModes(Adapter);
    return TRUE;
}

/* RESET **********************************************************************/

static
VOID
Tg3Abort(
    _In_ PTG3_ADAPTER Adapter)
{
    volatile TG3_STATUS_BLOCK *Status = Adapter->StatusBlock;
    PTG3_PACKET Packet;
    ULONG Index;

    Tg3DisableInterrupts(Adapter);
    Tg3StopBlocks(Adapter, Tg3StopFirst, RTL_NUMBER_OF(Tg3StopFirst));

    Adapter->MacMode &= ~MAC_MODE_FHDE_ENABLE;
    Tg3Write(Adapter, MAC_MODE, Adapter->MacMode);

    Tg3StopBlocks(Adapter, Tg3StopSecond, RTL_NUMBER_OF(Tg3StopSecond));
    Tg3Write(Adapter, FTQ_RESET, FTQ_RESET_ALL);
    Tg3Write(Adapter, FTQ_RESET, 0);
    Tg3StopBlocks(Adapter, Tg3StopLast, RTL_NUMBER_OF(Tg3StopLast));

    while ((Packet = Tg3QueuePop(&Adapter->TxActive)) != NULL)
    {
        Packet->Status = 8;
        Tg3QueuePush(&Adapter->TxDone, Packet);
    }

    while ((Packet = Tg3QueuePop(&Adapter->TxPending)) != NULL)
    {
        Tg3QueuePush(&Adapter->TxDone, Packet);
        Packet->Status = 8;
    }

    Tg3ServiceRx(Adapter);

    /* Buffers the chip never filled go back to the free list */
    for (Index = Status->RxStdConsumer; Index != Adapter->StdProducer; Index = (Index + 1) & (TG3_STD_RING_SIZE - 1))
        Tg3QueuePush(&Adapter->RxFree, (PTG3_PACKET)(Adapter->PacketBase + Adapter->StdRing[Index].Opaque));

    Adapter->StdProducer = 0;
    Status->Status = 0;
    Status->RxStdConsumer = 0;
    Status->RxJumboConsumer = 0;
    Status->RxMiniConsumer = 0;

    if (Tg3IsSawtooth(Adapter) || Tg3IsLogan(Adapter))
    {
        Tg3Write(Adapter, MAC_RX_MODE, MAC_RX_MODE_RSS_DEFAULT);
        Tg3Write(Adapter, MAC_TX_MODE, 0x12);
    }
}

VOID
NTAPI
Tg3Halt(
    _In_ PTG3_ADAPTER Adapter)
{
    if (Adapter->Flags & TG3_FLAG_ASF_NEW_HANDSHAKE)
        Tg3AsfSendMailbox(Adapter, FWCMD_NICDRV_PAUSE_FW);

    Tg3Abort(Adapter);
    Tg3ResetChip(Adapter, (Adapter->Flags & TG3_FLAG_ASF_NEW_HANDSHAKE) ? TG3_RESET_KIND_SHUTDOWN : TG3_RESET_KIND_SUSPEND);

    if ((Tg3ReadSram(NIC_SRAM_DATA_CFG_2) & NVCFG2_RESET_ON_HALT) && TG3_ASIC(Adapter->ChipRevId) == ASIC_REV_57766)
        Tg3Write(Adapter, CPMU_EEE_MODE, Tg3Read(Adapter, CPMU_EEE_MODE) | CPMU_EEE_MODE_APE_TX_DET);

    if (Adapter->Flags & TG3_FLAG_APE)
        Tg3ApeDriverState(Adapter, APE_DRIVER_UNLOAD);

    Tg3ClearInterruptState(Adapter);
}

/* DMA read and write control as each bus and chip wants it */
static
VOID
Tg3ProgramDma(
    _In_ PTG3_ADAPTER Adapter)
{
    ULONG Asic = TG3_ASIC(Adapter->ChipRevId);
    ULONG Value;

    if (TG3_CHIPREV(Adapter->ChipRevId) == CHIPREV_5700_AX)
    {
        Value = 0x76000000;
    }
    else if (!Adapter->PciX)
    {
        Value = Tg3Is5705Class(Adapter) ? 0x763F0000 : 0x763F000F;
    }
    else if (Tg3Is571xClass(Adapter))
    {
        Value = 0x76140000;
    }
    else if (Asic == ASIC_REV_5703 || Asic == ASIC_REV_5704)
    {
        /* Windows takes the clock control field as the whole value here */
        Value = Tg3Read(Adapter, TG3PCI_CLOCK_CTRL) & 0x1F;
        if (Value == 6 || Value == 7)
            Adapter->OneDmaAtOnce = 1;
    }
    else
    {
        Value = 0x761B000F;
    }

    if (Tg3IsEarlyChip(Adapter))
        Value |= (Adapter->OneDmaAtOnce == 1) ? 0x4800 : 0x0800;
    else if (Adapter->OneDmaAtOnce == 1)
        Value |= 0x4000;

    if (Tg3Is571xClass(Adapter))
        Value |= 0x8000;

    Adapter->DmaRwCtrl = Value;
    Tg3Write(Adapter, TG3PCI_DMA_RW_CTRL, Value);
}

static
VOID
Tg3ProgramRings(
    _In_ PTG3_ADAPTER Adapter)
{
    ULONG Index;
    ULONG Flags;

    Tg3Write(Adapter, RCVDBDI_STD_BD_HIGH, Adapter->StdRingPhysical.HighPart);
    Tg3Write(Adapter, RCVDBDI_STD_BD_LOW, Adapter->StdRingPhysical.LowPart);

    if (!Tg3Is5705Class(Adapter))
        Flags = RCVDBDI_STD_FLAGS_DEFAULT;
    else if (Tg3IsSawtooth(Adapter) || Tg3IsAspen(Adapter) || Tg3IsLogan(Adapter))
        Flags = ((ULONG)Adapter->RetRingSize << 16) | RCVDBDI_STD_FLAGS_57XX;
    else
        Flags = (ULONG)Adapter->RetRingSize << 16;

    Tg3Write(Adapter, RCVDBDI_STD_FLAGS, Flags);
    if (!Tg3IsSawtooth(Adapter))
        Tg3Write(Adapter, RCVDBDI_STD_NIC_ADDR, RCVDBDI_STD_NIC_DEFAULT);

    Tg3Write(Adapter, RCVDBDI_JUMBO_FLAGS, RCVDBDI_DISABLE_RING);
    Tg3Write(Adapter, RCVDBDI_MINI_FLAGS, RCVDBDI_DISABLE_RING);
    Tg3Write(Adapter, RCVBDI_STD_THRESH, 2);

    /* Only the first send ring is used */
    for (Index = 0; Index < 16; Index++)
        Tg3WriteSram(NIC_SRAM_SEND_RCB + 16 * Index + 8, BDINFO_FLAGS_DISABLED);

    Adapter->SendProducer = 0;
    Adapter->SendConsumer = 0;
    Tg3Write(Adapter, MAILBOX_SNDHOST_PROD_IDX_0, 0);
    Tg3Write(Adapter, MAILBOX_SNDNIC_PROD_IDX_0, 0);
    Tg3WriteSram(NIC_SRAM_SEND_RCB, Adapter->SendRingPhysical.HighPart);
    Tg3WriteSram(NIC_SRAM_SEND_RCB + 4, Adapter->SendRingPhysical.LowPart);
    if (!Tg3IsSawtooth(Adapter))
        Tg3WriteSram(NIC_SRAM_SEND_RCB + 12, BDINFO_SEND_RING_DEFAULT);
    Tg3WriteSram(NIC_SRAM_SEND_RCB + 8, BDINFO_SEND_NIC_RING);

    Adapter->SendFreeBds = TG3_SEND_RING_SIZE - 1;
    for (Index = 0; Index < TG3_SEND_RING_SIZE; Index++)
    {
        Adapter->SendRing[Index].AddressHigh = 0;
        Adapter->SendRing[Index].AddressLow = 0;
    }

    for (Index = 0; Index < 16; Index++)
        Tg3WriteSram(NIC_SRAM_RCV_RET_RCB + 16 * Index + 8, BDINFO_FLAGS_DISABLED);

    Adapter->RetConsumer = 0;
    Tg3WriteSram(NIC_SRAM_RCV_RET_RCB, Adapter->RetRingPhysical.HighPart);
    Tg3WriteSram(NIC_SRAM_RCV_RET_RCB + 4, Adapter->RetRingPhysical.LowPart);
    Tg3WriteSram(NIC_SRAM_RCV_RET_RCB + 12, 0);
    Tg3WriteSram(NIC_SRAM_RCV_RET_RCB + 8, (ULONG)Adapter->RetRingSize << 16);

    Tg3Write(Adapter, MAILBOX_RCV_STD_PROD_IDX, 0);
    Tg3Write(Adapter, MAILBOX_RCV_JUMBO_PROD_IDX, 0);
    Tg3Write(Adapter, MAILBOX_RCV_MINI_PROD_IDX, 0);
    Adapter->StdPosted = 0;
    Adapter->StdProducer = 0;
}

static
VOID
Tg3ProgramCoalescing(
    _In_ PTG3_ADAPTER Adapter)
{
    /* Polled operation: one frame per update, no extra ticks in interrupts */
    static const TG3_REG_WRITE Values[] =
    {
        { HOSTCC_RXCOL_TICKS, 10 },
        { HOSTCC_TXCOL_TICKS, 10 },
        { HOSTCC_RXMAX_FRAMES, 1 },
        { HOSTCC_TXMAX_FRAMES, 1 },
        { HOSTCC_RXCOAL_TICK_INT, 0 },
        { HOSTCC_TXCOAL_TICK_INT, 0 },
        { HOSTCC_RXCOAL_MAXF_INT, 0 },
        { HOSTCC_TXCOAL_MAXF_INT, 0 }
    };
    ULONG Index;

    Tg3Write(Adapter, HOSTCC_MODE, 0);
    for (Index = 0; Index < RTL_NUMBER_OF(Values); Index++)
        Tg3Write(Adapter, Values[Index].Register, Values[Index].Value);

    Tg3Write(Adapter, HOSTCC_STATUS_BLK_HOST_HIGH, Adapter->StatusBlockPhysical.HighPart);
    Tg3Write(Adapter, HOSTCC_STATUS_BLK_HOST_LOW, Adapter->StatusBlockPhysical.LowPart);
    Tg3Write(Adapter, HOSTCC_STATS_BLK_HOST_HIGH, Adapter->StatsBlockPhysical.HighPart);
    Tg3Write(Adapter, HOSTCC_STATS_BLK_HOST_LOW, Adapter->StatsBlockPhysical.LowPart);
    Tg3Write(Adapter, HOSTCC_STAT_COAL_TICKS, 1000000);
    Tg3Write(Adapter, HOSTCC_STATS_BLK_NIC_ADDR, HOSTCC_STATS_NIC_DEFAULT);
    Tg3Write(Adapter, HOSTCC_STATUS_BLK_NIC_ADDR, HOSTCC_STATUS_NIC_DEFAULT);
    Tg3Write(Adapter, HOSTCC_MODE, Adapter->HostCoalMode | ENABLE_BIT);
}

static
BOOLEAN
Tg3HasReservedReadControl(
    _In_ PTG3_ADAPTER Adapter)
{
    ULONG Asic = TG3_ASIC(Adapter->ChipRevId);

    return Asic == ASIC_REV_5761 || Asic == ASIC_REV_5762 || Asic == ASIC_REV_5784 ||
           Asic == ASIC_REV_5785 || Asic == ASIC_REV_57766 || Asic == ASIC_REV_57780 ||
           Asic == ASIC_REV_57765 || Asic == ASIC_REV_5717 || Asic == ASIC_REV_5719 ||
           Asic == ASIC_REV_5720;
}

/**
 * @brief Resets the chip and brings every block up for polled use.
 */
static
VOID
Tg3ResetAdapter(
    _In_ PTG3_ADAPTER Adapter)
{
    volatile TG3_STATUS_BLOCK *Status = Adapter->StatusBlock;
    ULONG Value, LastWritten;
    ULONG Index;
    BOOLEAN Sawtooth = Tg3IsSawtooth(Adapter);

    BcmWriteConfig32(TG3PCI_MISC_HOST_CTRL, Adapter->MiscHostCtrl);
    if (Adapter->Flags & TG3_FLAG_ASF_NEW_HANDSHAKE)
        Tg3AsfSendMailbox(Adapter, FWCMD_NICDRV_PAUSE_FW);

    Tg3ClearInterruptState(Adapter);
    Tg3DisableInterrupts(Adapter);
    if (Adapter->AdapterReady)
        Tg3Abort(Adapter);

    Tg3ResetChip(Adapter, (Adapter->Flags & TG3_FLAG_ASF_NEW_HANDSHAKE) ? TG3_RESET_KIND_INIT : TG3_RESET_KIND_SUSPEND);
    if (Adapter->Flags & TG3_FLAG_APE)
        Tg3ApeDriverState(Adapter, APE_DRIVER_START);

    if (!Tg3Is575xClass(Adapter) && Adapter->DelayPciGrant)
        Tg3Write(Adapter, TG3PCI_CLOCK_CTRL, Tg3Read(Adapter, TG3PCI_CLOCK_CTRL) | CLOCK_CTRL_DELAY_PCI_GRANT);

    if (Adapter->ChipRevId == CHIPREV_ID_5704_A0 && Adapter->PciX)
        Tg3Write(Adapter, TG3PCI_PCISTATE, Tg3Read(Adapter, TG3PCI_PCISTATE) | PCISTATE_RETRY_SAME_DMA);

    if (Adapter->TaggedStatus)
        Adapter->MiscHostCtrl |= MISC_HOST_CTRL_TAGGED_STATUS;

    if ((Adapter->Flags & TG3_FLAG_APE) || Sawtooth || Tg3IsLogan(Adapter))
        Adapter->MacMode |= Tg3Read(Adapter, MAC_MODE) | MAC_MODE_APE_ENABLE;
    Tg3Write(Adapter, MAC_MODE, Adapter->MacMode);

    if (!Tg3Is5705Class(Adapter))
    {
        for (Index = NIC_SRAM_STATS_START; Index < NIC_SRAM_STATS_END; Index += 4)
            Tg3WriteSram(Index, 0);
    }

    Status->Status = 0;
    Status->RxStdConsumer = 0;
    Status->RxJumboConsumer = 0;
    Status->RxMiniConsumer = 0;
    for (Index = 0; Index < 16; Index++)
    {
        Status->Index[Index].RxProducer = 0;
        Status->Index[Index].TxConsumer = 0;
    }

    for (Index = 0; Index < TG3_STD_RING_SIZE; Index++)
    {
        Adapter->StdRing[Index].AddressHigh = 0;
        Adapter->StdRing[Index].AddressLow = 0;
    }

    if (Adapter->ChipRevId >= CHIPREV_ID_5704_B0 && TG3_ASIC(Adapter->ChipRevId) == ASIC_REV_5704)
        BcmWriteConfig32(TG3PCI_RETRY_CTRL, BcmReadConfig32(TG3PCI_RETRY_CTRL) | 0x34000000);

    if (!Sawtooth)
        Tg3ProgramDma(Adapter);

    Tg3Write(Adapter, GRC_MODE, GRC_MODE_HOST_DEFAULT);

    /* Buffer manager pools */
    if (!Tg3Is5705Class(Adapter))
    {
        Tg3Write(Adapter, BUFMGR_MB_POOL_ADDR, Adapter->MbufBase);
        Tg3Write(Adapter, BUFMGR_MB_POOL_SIZE, Adapter->MbufSize);
        Tg3Write(Adapter, BUFMGR_DMA_DESC_POOL_ADDR, DMA_DESC_POOL_DEFAULT);
        Tg3Write(Adapter, BUFMGR_DMA_DESC_POOL_SIZE, DMA_DESC_POOL_DEFAULT);
    }

    Tg3Write(Adapter, BUFMGR_MB_RDMA_LOW_WATER, Sawtooth ? 48 : 64);
    if (TG3_ASIC(Adapter->ChipRevId) == ASIC_REV_5906)
    {
        Tg3Write(Adapter, BUFMGR_MB_MACRX_LOW_WATER, 4);
        Tg3Write(Adapter, BUFMGR_MB_HIGH_WATER, 16);
    }
    else
    {
        Tg3Write(Adapter, BUFMGR_MB_MACRX_LOW_WATER, Sawtooth ? 16 : 32);
        Tg3Write(Adapter, BUFMGR_MB_HIGH_WATER, 96);
    }

    Tg3Write(Adapter, BUFMGR_DMA_LOW_WATER, 5);
    Tg3Write(Adapter, BUFMGR_DMA_HIGH_WATER, 10);
    if (Sawtooth)
    {
        Tg3Write(Adapter, STD_REPLENISH_LWM, 32);
        Tg3Write(Adapter, JMB_REPLENISH_LWM, 16);
    }

    Tg3Write(Adapter, BUFMGR_MODE, BUFMGR_MODE_ENABLE_ATTN);
    Tg3Delay(10);

    Tg3ProgramRings(Adapter);

    /* MAC */
    Value = 0;
    for (Index = 0; Index < sizeof(Adapter->StationAddress); Index++)
        Value += Adapter->StationAddress[Index];
    Tg3Write(Adapter, MAC_TX_BACKOFF_SEED, Value & 0x3FF);
    Tg3Write(Adapter, MAC_RX_MTU_SIZE, TG3_MTU + ((Adapter->Flags & TG3_FLAG_VLAN_STRIP) ? 8 : 4));
    Tg3Write(Adapter, MAC_TX_LENGTHS, MAC_TX_LENGTHS_DEFAULT);
    Tg3Write(Adapter, MAC_RCV_RULE_CFG, 8);
    Tg3Write(Adapter, RCVLPC_CONFIG, RCVLPC_CONFIG_DEFAULT);
    if (!Tg3Is575xClass(Adapter) && !Tg3Is571xClass(Adapter))
        Tg3Write(Adapter, RCVLPC_STATS_ENABLE, RCVLPC_STATSENAB_ALL);
    Tg3Write(Adapter, RCVLPC_STATSCTRL, 1);
    Tg3Write(Adapter, SNDDATAI_STATSENAB, RCVLPC_STATSENAB_ALL);
    Tg3Write(Adapter, SNDDATAI_STATSCTRL, 3);

    Tg3ProgramCoalescing(Adapter);

    Tg3Write(Adapter, RCVCC_MODE, BUFMGR_MODE_ENABLE_ATTN);
    Tg3Write(Adapter, RCVLPC_MODE, ENABLE_BIT);
    Tg3Write(Adapter, RCVLSC_MODE, BUFMGR_MODE_ENABLE_ATTN);

    Adapter->MacMode |= MAC_MODE_RX_ENABLE_ALL;
    Tg3Write(Adapter, MAC_MODE, Adapter->MacMode);

    Adapter->GrcLocalCtrl = GRC_LCLCTRL_DEFAULT;
    Tg3SetLocalCtrl(Adapter, GRC_LCLCTRL_DEFAULT);
    Tg3Delay(20);

    Tg3Write(Adapter, MAILBOX_INTERRUPT_0, 0);
    if (!Tg3Is5705Class(Adapter))
        Tg3Write(Adapter, DMAC_MODE, ENABLE_BIT);

    Tg3Write(Adapter, WDMAC_MODE, WDMAC_MODE_ENABLE_ALL);
    LastWritten = (Adapter->SplitMode == 1) ? RDMAC_MODE_SPLIT_ENABLE : RDMAC_MODE_ENABLE_ALL;
    Tg3Write(Adapter, RDMAC_MODE, LastWritten);
    if (Tg3HasReservedReadControl(Adapter))
    {
        LastWritten = Tg3Read(Adapter, RDMAC_RSRVCTRL) | RDMAC_RSRVCTRL_FIFO_OFLW;
        Tg3Write(Adapter, RDMAC_RSRVCTRL, LastWritten);
    }

    Tg3Write(Adapter, RCVDCC_MODE, BUFMGR_MODE_ENABLE_ATTN);
    if (!Tg3Is5705Class(Adapter))
        Tg3Write(Adapter, MBFREE_MODE, ENABLE_BIT);

    for (Index = 0; Index < RTL_NUMBER_OF(Tg3StartSend); Index++)
        Tg3Write(Adapter, Tg3StartSend[Index].Register, Tg3StartSend[Index].Value);

    Adapter->TxMode = TX_MODE_ENABLE;
    if (TG3_ASIC(Adapter->ChipRevId) == ASIC_REV_5719 || TG3_ASIC(Adapter->ChipRevId) == ASIC_REV_5720)
    {
        Adapter->RdmaWorkaround = TRUE;
        Tg3RdmaWorkaround(Adapter);
    }
    Tg3Write(Adapter, MAC_TX_MODE, Adapter->TxMode);

    Adapter->RxMode = (Adapter->Flags & TG3_FLAG_VLAN_STRIP) ? RX_MODE_ENABLE_DEFAULT : RX_MODE_ENABLE_PROMISC_HW;
    if (Sawtooth)
        Adapter->RxMode |= MAC_RX_MODE_RSS_DEFAULT;
    Tg3Write(Adapter, MAC_RX_MODE, Adapter->RxMode);

    Adapter->MiMode = MAC_MI_MODE_DEFAULT;
    Tg3Write(Adapter, MAC_MI_MODE, Adapter->MiMode);

    /* Without an LED mode the last value written to the DMA block is reused */
    if (Adapter->LedMode >= 1 && Adapter->LedMode <= 5)
        LastWritten = 0x400 << Adapter->LedMode;
    Tg3Write(Adapter, MAC_LED_CTRL, LastWritten);

    Tg3Write(Adapter, MAC_MI_STAT, 1);
    Tg3SetMacAddress(Adapter, Adapter->StationAddress);
    Tg3SetReceiveMask(Adapter, Adapter->ReceiveMask);

    if ((Adapter->Flags & TG3_FLAG_ASF_NEW_HANDSHAKE) && Tg3Is575xClass(Adapter))
        Tg3WriteSram(NIC_SRAM_FW_DRV_STATE_MBOX, NIC_SRAM_FW_DRV_STATE_ASF);

    Tg3SetupPhy(Adapter);
    if (Adapter->RefillOnReset)
        Tg3PostRxBuffers(Adapter);

    if (Adapter->AdapterReady)
        Tg3EnableInterrupts(Adapter);
}

/**
 * @brief Lays out rings and packets in the driver memory and resets the chip.
 */
BOOLEAN
NTAPI
Tg3InitializeAdapter(
    _In_ PTG3_ADAPTER Adapter)
{
    PHYSICAL_ADDRESS Physical, Coalesce;
    PTG3_PACKET Packet;
    PUCHAR Shared, Buffer;
    PVOID Block;
    ULONG Step;
    ULONG Index;

    Tg3QueueInit(&Adapter->RxFree, TG3_QUEUE_RX_SLOTS);
    Tg3QueueInit(&Adapter->RxReceived, TG3_QUEUE_RX_SLOTS);
    Tg3QueueInit(&Adapter->TxFree, TG3_QUEUE_TX_SLOTS);
    Tg3QueueInit(&Adapter->TxPending, TG3_QUEUE_TX_SLOTS);
    Tg3QueueInit(&Adapter->TxActive, TG3_QUEUE_TX_SLOTS);
    Tg3QueueInit(&Adapter->TxDone, TG3_QUEUE_TX_SLOTS);

    /* Status block, statistics, standard ring, return ring, send ring */
    if (!Tg3Allocate(Adapter, 32 * Adapter->RetRingSize + 26752, &Block, &Physical))
        return FALSE;

    Shared = Block;
    Adapter->StatusBlock = (PTG3_STATUS_BLOCK)Shared;
    Adapter->StatusBlockPhysical = Physical;
    Adapter->StatsBlock = Shared + TG3_STATUS_BLOCK_SIZE;
    Adapter->StatsBlockPhysical.QuadPart = Physical.QuadPart + TG3_STATUS_BLOCK_SIZE;
    Shared += TG3_STATUS_BLOCK_SIZE + TG3_STATS_BLOCK_SIZE;
    Physical.QuadPart += TG3_STATUS_BLOCK_SIZE + TG3_STATS_BLOCK_SIZE;

    Adapter->StdRing = (PTG3_RX_BD)Shared;
    Adapter->StdRingPhysical = Physical;
    Shared += TG3_STD_RING_SIZE * sizeof(TG3_RX_BD);
    Physical.QuadPart += TG3_STD_RING_SIZE * sizeof(TG3_RX_BD);

    Adapter->RetRing = (PTG3_RX_BD)Shared;
    Adapter->RetRingPhysical = Physical;
    Shared += Adapter->RetRingSize * sizeof(TG3_RX_BD);
    Physical.QuadPart += Adapter->RetRingSize * sizeof(TG3_RX_BD);

    Adapter->SendRing = (PTG3_TX_BD)Shared;
    Adapter->SendRingPhysical = Physical;

    Buffer = NULL;
    Coalesce.QuadPart = 0;
    if (Adapter->CoalesceBufferSize != 0)
    {
        if (!Tg3Allocate(Adapter, Tg3CoalesceAllocation(Adapter) * Adapter->TxPacketCount, &Block, &Coalesce))
            return FALSE;

        Buffer = Block;
    }

    if (!Tg3Allocate(Adapter, TG3_PACKET_SIZE * (Adapter->TxPacketCount + Adapter->RxPacketCount), &Block, NULL))
        return FALSE;

    Adapter->PacketBase = Block;
    Packet = Block;

    Step = Adapter->CoalesceBufferSize;
    if (TG3_CHIPREV(Adapter->ChipRevId) == CHIPREV_5700_BX)
        Step += 512;

    for (Index = 0; Index < Adapter->TxPacketCount; Index++, Packet++)
    {
        if (Buffer != NULL)
        {
            Packet->Buffer = Buffer;
            Packet->BufferPhysical = Coalesce;
            Buffer += Step;
            Coalesce.QuadPart += Step;
        }

        Tg3QueuePush(&Adapter->TxFree, Packet);
    }

    for (Index = 0; Index < Adapter->RxPacketCount; Index++, Packet++)
    {
        Packet->StdRing = TRUE;
        Packet->BufferSize = TG3_RX_BUFFER_SIZE;
        Tg3QueuePush(&Adapter->RxFree, Packet);
    }

    /* Give every receive packet its buffer, keeping the queue order */
    for (Index = 0; Index < Adapter->RxPacketCount; Index++)
    {
        Packet = Tg3QueuePop(&Adapter->RxFree);
        if (Packet == NULL)
            break;

        if (!Tg3Allocate(Adapter, Packet->BufferSize, &Block, &Physical))
            return FALSE;

        Packet->Buffer = Block;
        Packet->BufferPhysical = Physical;
        Tg3QueuePush(&Adapter->RxFree, Packet);
    }

    Adapter->ReceiveMask = TG3_RX_MASK_DEFAULT;
    Tg3Write(Adapter, TG3PCI_MEM_WIN_BASE_ADDR, 0);
    Tg3ResetAdapter(Adapter);
    Adapter->AdapterReady = TRUE;
    return TRUE;
}
