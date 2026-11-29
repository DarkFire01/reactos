/*
 * PROJECT:     ReactOS Mellanox KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     ConnectX-3 host command register interface
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kdmlx.h"

/* Config space is saved around a reset, apart from these two dwords */
#define MLX4_RESET_KEEP_FIRST       0x58
#define MLX4_RESET_KEEP_SECOND      0x5C
#define MLX4_RESET_SAVE_SIZE        0x100
#define MLX4_RESET_SETTLE_US        200000
#define MLX4_RESET_POLL_COUNT       500

#define MLX4_PCI_COMMAND_DECODE     (PCI_ENABLE_IO_SPACE | PCI_ENABLE_MEMORY_SPACE | PCI_ENABLE_BUS_MASTER)
#define MLX4_PCI_LATENCY_TIMER      0x0D
#define MLX4_PCI_MIN_LATENCY        0x20

#define MLX4_IN_MBOX                MLX4_CMD_IN_MAILBOX
#define MLX4_OUT_MBOX               MLX4_CMD_OUT_MAILBOX
#define MLX4_FUNC                   MLX4_CMD_ADD_FUNCTION

const MLX4_COMMAND Mlx4CmdQueryDevCap = { MLX4_CMD_QUERY_DEV_CAP, MLX4_OUT_MBOX };
const MLX4_COMMAND Mlx4CmdQueryFw = { MLX4_CMD_QUERY_FW, MLX4_OUT_MBOX };
const MLX4_COMMAND Mlx4CmdInitHca = { MLX4_CMD_INIT_HCA, MLX4_IN_MBOX };
const MLX4_COMMAND Mlx4CmdCloseHca = { MLX4_CMD_CLOSE_HCA, 0 };
const MLX4_COMMAND Mlx4CmdInitPort = { MLX4_CMD_INIT_PORT, 0 };
const MLX4_COMMAND Mlx4CmdClosePort = { MLX4_CMD_CLOSE_PORT, 0 };
const MLX4_COMMAND Mlx4CmdSetPort = { MLX4_CMD_SET_PORT, MLX4_IN_MBOX };
const MLX4_COMMAND Mlx4CmdSw2HwMpt = { MLX4_CMD_SW2HW_MPT, MLX4_IN_MBOX | MLX4_FUNC };
const MLX4_COMMAND Mlx4CmdWriteMtt = { MLX4_CMD_WRITE_MTT, MLX4_IN_MBOX };
const MLX4_COMMAND Mlx4CmdMapEq = { MLX4_CMD_MAP_EQ, MLX4_CMD_IN_IMMEDIATE };
const MLX4_COMMAND Mlx4CmdSw2HwEq = { MLX4_CMD_SW2HW_EQ, MLX4_IN_MBOX | MLX4_FUNC };
const MLX4_COMMAND Mlx4CmdHw2SwEq = { MLX4_CMD_HW2SW_EQ, MLX4_FUNC };
const MLX4_COMMAND Mlx4CmdSw2HwCq = { MLX4_CMD_SW2HW_CQ, MLX4_IN_MBOX | MLX4_FUNC };
const MLX4_COMMAND Mlx4CmdHw2SwCq = { MLX4_CMD_HW2SW_CQ, MLX4_FUNC };
const MLX4_COMMAND Mlx4CmdRst2InitQp = { MLX4_CMD_RST2INIT_QP, MLX4_IN_MBOX | MLX4_FUNC };
const MLX4_COMMAND Mlx4CmdInit2RtrQp = { MLX4_CMD_INIT2RTR_QP, MLX4_IN_MBOX | MLX4_FUNC };
const MLX4_COMMAND Mlx4CmdRtr2RtsQp = { MLX4_CMD_RTR2RTS_QP, MLX4_IN_MBOX | MLX4_FUNC };
const MLX4_COMMAND Mlx4Cmd2RstQp = { MLX4_CMD_2RST_QP, MLX4_FUNC };
const MLX4_COMMAND Mlx4CmdWriteMcg = { MLX4_CMD_WRITE_MCG, MLX4_IN_MBOX };
const MLX4_COMMAND Mlx4CmdMgidHash = { MLX4_CMD_MGID_HASH, MLX4_IN_MBOX | MLX4_CMD_OUT_IMMEDIATE };
const MLX4_COMMAND Mlx4CmdQueryPort = { MLX4_CMD_QUERY_PORT, MLX4_OUT_MBOX };
const MLX4_COMMAND Mlx4CmdRunFw = { MLX4_CMD_RUN_FW, 0 };
const MLX4_COMMAND Mlx4CmdUnmapIcm = { MLX4_CMD_UNMAP_ICM, MLX4_CMD_IN_IMMEDIATE };
const MLX4_COMMAND Mlx4CmdMapIcm = { MLX4_CMD_MAP_ICM, MLX4_IN_MBOX };
const MLX4_COMMAND Mlx4CmdUnmapIcmAux = { MLX4_CMD_UNMAP_ICM_AUX, 0 };
const MLX4_COMMAND Mlx4CmdMapIcmAux = { MLX4_CMD_MAP_ICM_AUX, MLX4_IN_MBOX };
const MLX4_COMMAND Mlx4CmdSetIcmSize = { MLX4_CMD_SET_ICM_SIZE, MLX4_CMD_IN_IMMEDIATE | MLX4_CMD_OUT_IMMEDIATE };
const MLX4_COMMAND Mlx4CmdUnmapFa = { MLX4_CMD_UNMAP_FA, 0 };
const MLX4_COMMAND Mlx4CmdMapFa = { MLX4_CMD_MAP_FA, MLX4_IN_MBOX };

/* FUNCTIONS ******************************************************************/

static
ULONG
Mlx4ReadHcr(
    _In_ PMLX4_ADAPTER Adapter,
    _In_ ULONG Index)
{
    return RtlUlongByteSwap(READ_REGISTER_ULONG(&Adapter->Hcr[Index]));
}

static
VOID
Mlx4WriteHcr(
    _In_ PMLX4_ADAPTER Adapter,
    _In_ ULONG Index,
    _In_ ULONG Value)
{
    WRITE_REGISTER_ULONG(&Adapter->Hcr[Index], RtlUlongByteSwap(Value));
    KeMemoryBarrier();
}

/**
 * @brief Waits for the go bit to drop with the toggle bit matching ours.
 *
 * @param[out] Status
 * Optionally receives the status byte of the last command.
 */
static
BOOLEAN
Mlx4WaitHcr(
    _In_ PMLX4_ADAPTER Adapter,
    _Out_opt_ PULONG Status)
{
    BOOLEAN Ready = FALSE;
    ULONG Value = 0;
    ULONG Tries;

    for (Tries = 0; Tries < MLX4_CMD_POLL_COUNT; Tries++)
    {
        Value = Mlx4ReadHcr(Adapter, MLX4_HCR_STATUS);
        if (!(Value & MLX4_HCR_GO_BIT) &&
            ((Value >> MLX4_HCR_TOGGLE_SHIFT) & 1) == Adapter->HcrToggle)
        {
            Ready = TRUE;
            break;
        }

        KeStallExecutionProcessor(MLX4_CMD_POLL_US);
    }

    if (Status != NULL)
        *Status = Value >> MLX4_HCR_STATUS_SHIFT;

    return Ready;
}

/**
 * @brief Runs one firmware command through the HCR and polls for it.
 *
 * Mailbox parameters are byte swapped into the context's mailbox pages,
 * immediate ones travel in the parameter registers.
 */
BOOLEAN
Mlx4Command(
    _In_ PMLX4_ADAPTER Adapter,
    _In_ PCMLX4_COMMAND Command,
    _In_ UCHAR OpModifier,
    _In_reads_bytes_opt_(InSize) const VOID *In,
    _In_ ULONG InSize,
    _In_ ULONG InModifier,
    _Out_writes_bytes_opt_(OutSize) PVOID Out,
    _In_ ULONG OutSize)
{
    PHYSICAL_ADDRESS Mailbox;
    PCI_SLOT_NUMBER SlotNumber;
    ULONG64 Immediate;
    ULONG Function = 0;
    ULONG ParamLow;
    ULONG Status;

    if (InSize > MLX4_MAILBOX_SIZE || OutSize > MLX4_MAILBOX_SIZE)
        return FALSE;

    if (!Mlx4WaitHcr(Adapter, NULL))
        return FALSE;

    Adapter->HcrToggle ^= 1;

    if (Command->Flags & MLX4_CMD_ADD_FUNCTION)
    {
        SlotNumber.u.AsULONG = Adapter->KdNet->Device->Slot;
        Function = SlotNumber.u.bits.FunctionNumber;
    }

    if ((Command->Flags & MLX4_CMD_IN_MAILBOX) == MLX4_CMD_IN_MAILBOX)
    {
        RtlZeroMemory(Adapter->InMailbox, sizeof(Adapter->InMailbox));
        MlxCopySwapped(Adapter->InMailbox, In, InSize);
        Mailbox = KdGetPhysicalAddress(Adapter->InMailbox);
        Mlx4WriteHcr(Adapter, MLX4_HCR_IN_PARAM_HIGH, Mailbox.HighPart);
        ParamLow = Mailbox.LowPart;
    }
    else
    {
        Immediate = 0;
        if (Command->Flags & MLX4_CMD_IN_IMMEDIATE)
            RtlCopyMemory(&Immediate, In, min(InSize, sizeof(Immediate)));

        Mlx4WriteHcr(Adapter, MLX4_HCR_IN_PARAM_HIGH, (ULONG)(Immediate >> 32));
        ParamLow = (ULONG)Immediate;
    }

    Mlx4WriteHcr(Adapter, MLX4_HCR_IN_PARAM_LOW, ParamLow | Function);
    Mlx4WriteHcr(Adapter, MLX4_HCR_IN_MODIFIER, InModifier);

    if ((Command->Flags & MLX4_CMD_OUT_MAILBOX) == MLX4_CMD_OUT_MAILBOX)
    {
        RtlZeroMemory(Adapter->OutMailbox, sizeof(Adapter->OutMailbox));
        Mailbox = KdGetPhysicalAddress(Adapter->OutMailbox);
        Mlx4WriteHcr(Adapter, MLX4_HCR_OUT_PARAM_HIGH, Mailbox.HighPart);
        Mlx4WriteHcr(Adapter, MLX4_HCR_OUT_PARAM_LOW, Mailbox.LowPart);
    }

    Mlx4WriteHcr(Adapter,
                 MLX4_HCR_STATUS,
                 (Command->Opcode & MLX4_HCR_OPCODE_MASK) |
                 ((ULONG)(OpModifier & 0xF) << MLX4_HCR_OPMOD_SHIFT) |
                 ((ULONG)Adapter->HcrToggle << MLX4_HCR_TOGGLE_SHIFT) |
                 MLX4_HCR_GO_BIT);

    if (!Mlx4WaitHcr(Adapter, &Status) || Status != 0)
        return FALSE;

    if ((Command->Flags & MLX4_CMD_OUT_MAILBOX) == MLX4_CMD_OUT_MAILBOX)
    {
        MlxCopySwapped(Out, Adapter->OutMailbox, OutSize);
    }
    else if (Command->Flags & MLX4_CMD_OUT_IMMEDIATE)
    {
        Immediate = (ULONG64)Mlx4ReadHcr(Adapter, MLX4_HCR_OUT_PARAM_HIGH) << 32;
        Immediate |= Mlx4ReadHcr(Adapter, MLX4_HCR_OUT_PARAM_LOW);
        RtlCopyMemory(Out, &Immediate, min(OutSize, sizeof(Immediate)));
    }

    return TRUE;
}

BOOLEAN
Mlx4AttachHcr(
    _In_ PMLX4_ADAPTER Adapter)
{
    PDEBUG_DEVICE_ADDRESS Bar = &Adapter->KdNet->Device->BaseAddress[0];

    if (!Bar->Valid || Bar->Type != CmResourceTypeMemory || Bar->TranslatedAddress == NULL)
        return FALSE;

    Adapter->Bar0 = Bar->TranslatedAddress;
    Adapter->Hcr = (PULONG)(Bar->TranslatedAddress + MLX4_HCR_OFFSET);
    Adapter->HcrToggle = 0;
    return TRUE;
}

static
BOOLEAN
Mlx4KeepAcrossReset(
    _In_ ULONG Offset)
{
    return Offset != MLX4_RESET_KEEP_FIRST && Offset != MLX4_RESET_KEEP_SECOND;
}

/**
 * @brief Software resets the chip, saving and restoring config space around it.
 *
 * @return FALSE when the function never answered config reads again.
 */
BOOLEAN
Mlx4ResetDevice(
    _In_ PMLX4_ADAPTER Adapter)
{
    struct _DEBUG_DEVICE_DESCRIPTOR *Device = Adapter->KdNet->Device;
    ULONG Saved[MLX4_RESET_SAVE_SIZE / sizeof(ULONG)];
    BOOLEAN Alive = FALSE;
    USHORT VendorId;
    ULONG Offset;
    ULONG Tries;

    for (Offset = 0; Offset < sizeof(Saved); Offset += sizeof(ULONG))
    {
        if (Mlx4KeepAcrossReset(Offset))
            KdGetPciDataByOffset(Device->Bus, Device->Slot, &Saved[Offset / sizeof(ULONG)], Offset, sizeof(ULONG));
    }

    WRITE_REGISTER_ULONG((PULONG)(Adapter->Bar0 + MLX4_RESET_OFFSET), RtlUlongByteSwap(MLX4_RESET_VALUE));
    KeMemoryBarrier();
    KeStallExecutionProcessor(MLX4_RESET_SETTLE_US);

    for (Tries = 0; Tries < MLX4_RESET_POLL_COUNT; Tries++)
    {
        VendorId = 0;
        KdGetPciDataByOffset(Device->Bus, Device->Slot, &VendorId,
                             FIELD_OFFSET(PCI_COMMON_CONFIG, VendorID), sizeof(VendorId));
        if (VendorId != PCI_INVALID_VENDORID)
        {
            Alive = TRUE;
            break;
        }
    }

    for (Offset = 0; Offset < sizeof(Saved); Offset += sizeof(ULONG))
    {
        if (Mlx4KeepAcrossReset(Offset))
            KdSetPciDataByOffset(Device->Bus, Device->Slot, &Saved[Offset / sizeof(ULONG)], Offset, sizeof(ULONG));
    }

    return Alive;
}

VOID
Mlx4EnablePci(
    _In_ PMLX4_ADAPTER Adapter)
{
    struct _DEBUG_DEVICE_DESCRIPTOR *Device = Adapter->KdNet->Device;
    USHORT Command = 0;
    USHORT NewCommand;
    UCHAR Latency = 0;

    KdGetPciDataByOffset(Device->Bus, Device->Slot, &Command,
                         FIELD_OFFSET(PCI_COMMON_CONFIG, Command), sizeof(Command));
    NewCommand = Command | MLX4_PCI_COMMAND_DECODE;
    if (NewCommand != Command)
    {
        KdSetPciDataByOffset(Device->Bus, Device->Slot, &NewCommand,
                             FIELD_OFFSET(PCI_COMMON_CONFIG, Command), sizeof(NewCommand));
    }

    KdGetPciDataByOffset(Device->Bus, Device->Slot, &Latency, MLX4_PCI_LATENCY_TIMER, sizeof(Latency));
    if (Latency < MLX4_PCI_MIN_LATENCY)
    {
        Latency = MLX4_PCI_MIN_LATENCY;
        KdSetPciDataByOffset(Device->Bus, Device->Slot, &Latency, MLX4_PCI_LATENCY_TIMER, sizeof(Latency));
    }
}
