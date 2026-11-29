/*
 * PROJECT:     ReactOS Realtek KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Controller bring up and the polled packet path
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kdrtl.h"

#define RTL_RESET_POLLS             200
#define RTL_TX_TIMEOUT_POLLS        100000
#define RTL_HANDLE_INDEX_MASK       0x1FFFFFFF

/* Receive statistics, kept for inspection from a debugger */
ULONG KdRtlRxOk;
ULONG KdRtlRxError;
ULONG KdRtlRxNoDescriptor;
ULONG KdRtlRxFifoOverflow;

static const UCHAR RtlTxConfig780Chips[] = { 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51, 52, 53, 77, 78, 79, 80, 81, 82, 83, 84, 85, 86, 87, 0 };
static const UCHAR RtlRxConfig2470FChips[] = { 35, 36, 37, 38, 39, 40, 73, 74, 75, 76, 0 };
static const UCHAR RtlRxConfig70FChips[] = { 15, 16, 17, 18, 69, 70, 71, 72, 0 };

/* FUNCTIONS ******************************************************************/

VOID
RtlSetMulticast(
    _In_ PRTL_ADAPTER Adapter,
    _In_ ULONG Low,
    _In_ ULONG High)
{
    BOOLEAN Unlock = RTL_CHIP_IN(Adapter, 6, 7);

    if (Unlock)
        RtlUnlockConfig(Adapter);
    RtlWrite32(Adapter, MAR0, Low);
    RtlWrite32(Adapter, MAR0 + 4, High);
    if (Unlock)
        RtlLockConfig(Adapter);
}

static
VOID
RtlStopRx(
    _In_ PRTL_ADAPTER Adapter)
{
    RtlWrite32(Adapter, RxConfig, RtlRead32(Adapter, RxConfig) & ~0x3F);
}

static
VOID
RtlKickTx(
    _In_ PRTL_ADAPTER Adapter)
{
    UCHAR Mode = Adapter->Profile->TxPollMode;

    if (Mode == 2)
        RtlWrite32(Adapter, TxPoll_8125, 1);
    else if (Mode == 1)
        RtlWrite16(Adapter, TxPoll_8125, 1);
    else
        RtlWrite8(Adapter, TxPoll, TxCmdPoll);
}

/**
 * @brief Soft resets the MAC and reapplies the chip fixups.
 */
NTSTATUS
RtlResetAdapter(
    _In_ PRTL_ADAPTER Adapter)
{
    PWCHAR Saved = KdNetErrorString;
    NTSTATUS Status = STATUS_UNSUCCESSFUL;
    ULONG Count;

    KdNetErrorString = L"NIC reset timed out.";
    RtlDisableInterrupts(Adapter);
    RtlStopRx(Adapter);
    RtlWrite8(Adapter, ChipCmd, 0);
    RtlAckInterrupts(Adapter, RtlGetInterruptStatus(Adapter));
    RtlSetMulticast(Adapter, 0, 0);

    if (Adapter->Chip == 13)
        RtlWrite32(Adapter, TxConfig, 0x60000);

    RtlWrite8(Adapter, ChipCmd, CmdReset);
    for (Count = 0; Count < RTL_RESET_POLLS; Count++)
    {
        KeStallExecutionProcessor(10);
        if (!(RtlRead8(Adapter, ChipCmd) & CmdReset))
        {
            Status = STATUS_SUCCESS;
            KdNetErrorString = Saved;
            break;
        }
    }

    if (Adapter->Chip == 13)
        RtlWrite32(Adapter, TxConfig, 0);

    if (NT_SUCCESS(Status))
        Status = RtlPatchHardware(Adapter);

    return Status;
}

/* Transmit and receive configuration for the chip family */
static
VOID
RtlStartTxRx(
    _In_ PRTL_ADAPTER Adapter)
{
    ULONG Chip = Adapter->Chip;
    ULONG RxCfg;

    if (RTL_CHIP_IN(Adapter, 54, 68) || Chip == 1)
    {
        RtlWrite32(Adapter, TxConfig, 0x03000700);
        if (RTL_CHIP_IN(Adapter, 56, 68))
            RxCfg = RTL_CHIP_IN(Adapter, 65, 68) ? 0xC04D0F : 0xC04F0F;
        else
            RxCfg = RTL_CHIP_IN(Adapter, 65, 68) ? 0xC0450F : 0xC0470F;
        RtlWrite32(Adapter, RxConfig, RxCfg);

        if (Adapter->Profile->LtrMode == 4)
        {
            RtlWrite16(Adapter, 0xD8, RtlRead16(Adapter, 0xD8) & 0xFFFD);
            RtlWrite32(Adapter, RxConfig, RtlRead32(Adapter, RxConfig) & 0xFEFFFFFF);
        }

        RtlWrite8(Adapter, 0x57, 1);
        RtlWrite8(Adapter, ChipCmd, CmdRxEnb | CmdTxEnb);
        return;
    }

    if (RtlChipInList(Adapter, RtlTxConfig780Chips))
    {
        RtlWrite32(Adapter, TxConfig, 0x03000780);
        RtlWrite32(Adapter, RxConfig, 0x2470F);
    }
    else if (RtlChipInList(Adapter, RtlRxConfig2470FChips))
    {
        RtlWrite32(Adapter, TxConfig, 0x03000700);
        RtlWrite32(Adapter, RxConfig, 0x2470F);
    }
    else if (RtlChipInList(Adapter, RtlRxConfig70FChips))
    {
        RtlWrite32(Adapter, TxConfig, 0x03000700);
        RtlWrite32(Adapter, RxConfig, 0x70F);
    }
    else if (Chip == 26)
    {
        RtlWrite32(Adapter, TxConfig, 0x03000100);
        RtlWrite32(Adapter, RxConfig, 0x70F);
    }
    else
    {
        if (RTL_CHIP_IN(Adapter, 27, 34))
        {
            RtlWrite32(Adapter, TxConfig, 0x03000700);
            RtlWrite32(Adapter, RxConfig, 0x2470F);
        }
        else if (RTL_CHIP_IN(Adapter, 8, 14))
        {
            RtlWrite32(Adapter, TxConfig, 0x03000700);
            RtlWrite32(Adapter, RxConfig, (Chip == 8 || Chip == 11) ? 0xE50F : 0xE70F);
        }
        else if (RTL_CHIP_IN(Adapter, 19, 25))
        {
            RtlWrite32(Adapter, TxConfig, 0x03000700);
            RtlWrite32(Adapter, RxConfig, 0x70F);
        }
        else if (RTL_CHIP_IN(Adapter, 3, 7))
        {
            RtlWrite8(Adapter, ChipCmd, CmdRxEnb | CmdTxEnb);
            RtlWrite32(Adapter, TxConfig, 0x03000700);
            RtlWrite32(Adapter, RxConfig, 0xE70F);
            return;
        }
        else
        {
            return;
        }

        RtlWrite8(Adapter, ChipCmd, CmdRxEnb | CmdTxEnb);
        return;
    }

    RtlWrite8(Adapter, 0x57, 1);
    RtlWrite8(Adapter, ChipCmd, CmdRxEnb | CmdTxEnb);
}

NTSTATUS
NTAPI
RtlInitializeController(
    _In_ PKDNET_SHARED_DATA KdNet)
{
    PRTL_CONTEXT Context = KdNet->Hardware;
    PRTL_ADAPTER Adapter = &Context->Adapter;
    struct _DEBUG_DEVICE_DESCRIPTOR *Device = KdNet->Device;
    PHYSICAL_ADDRESS Phys;
    NTSTATUS Status;
    ULONG Index;
    USHORT Command;

    Adapter->KdNet = KdNet;

    if (Device->BaseClass != PCI_CLASS_NETWORK_CTLR || Device->VendorID != REALTEK_VENDOR_ID)
    {
        KdNetErrorString = L"Not a Realtek network controller.";
        return STATUS_NO_SUCH_DEVICE;
    }

    for (Index = 0; Index < MAXIMUM_DEBUG_BARS; Index++)
    {
        if (Device->BaseAddress[Index].Valid &&
            Device->BaseAddress[Index].Type == CmResourceTypeMemory &&
            Device->BaseAddress[Index].TranslatedAddress)
        {
            break;
        }
    }

    if (Index == MAXIMUM_DEBUG_BARS)
    {
        KdNetErrorString = L"No valid device register BaseAddress found.";
        return STATUS_UNSUCCESSFUL;
    }

    Adapter->Mmio = Device->BaseAddress[Index].TranslatedAddress;

    Status = RtlIdentifyChip(Adapter);
    if (!NT_SUCCESS(Status))
        return Status;

    RtlLoadChipParameters(Adapter);
    RtlPrepareHardware(Adapter);
    RtlSetupPciConfig(Adapter);
    RtlDisableInterrupts(Adapter);
    RtlWrite8(Adapter, ChipCmd, 0);
    RtlStopRx(Adapter);
    RtlAckInterrupts(Adapter, RtlGetInterruptStatus(Adapter));

    Status = RtlInitializePciePhy(Adapter);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = RtlInitializePhy(Adapter);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = RtlResetAdapter(Adapter);
    if (!NT_SUCCESS(Status))
        return Status;

    /* C+ command defaults by generation */
    if (!RTL_CHIP_IN(Adapter, 54, 68) && Adapter->Chip != 1)
    {
        if (RTL_CHIP_IN(Adapter, 3, 7))
        {
            Command = RTL_CHIP_IN(Adapter, 5, 7) ? 0xC8 : 0x40C8;
            RtlWrite16(Adapter, CPlusCmd, Command);
            RtlWrite16(Adapter, CPlusCmd, RtlRead16(Adapter, CPlusCmd) | 0x10);
        }
        else
        {
            RtlWrite16(Adapter, CPlusCmd, 0xC0);
        }
    }

    Adapter->TxIndex = 0;
    Adapter->RxIndex = 0;

    for (Index = 0; Index < MAC_ADDRESS_SIZE; Index++)
        KdNet->TargetMacAddress[Index] = RtlRead8(Adapter, MAC0 + Index);

    if (Adapter->Profile->SetMaxTxSize)
        RtlWrite8(Adapter, MaxTxPacketSize, 0x3F);

    for (Index = 0; Index < RTL_TX_COUNT; Index++)
    {
        Phys = KdGetPhysicalAddress(Context->TxBuffer[Index]);
        Context->TxDesc[Index].Opts2 = 0;
        Context->TxDesc[Index].Address = Phys.QuadPart;
        Context->TxDesc[Index].Opts1 = FirstFrag | LastFrag | ((Index == RTL_TX_COUNT - 1) ? RingEnd : 0);
    }

    Phys = KdGetPhysicalAddress(Context->TxDesc);
    RtlWrite32(Adapter, TxDescStartAddrLow, Phys.LowPart);
    RtlWrite32(Adapter, TxDescStartAddrHigh, Phys.HighPart);

    for (Index = 0; Index < RTL_RX_COUNT; Index++)
    {
        Phys = KdGetPhysicalAddress(Context->RxBuffer[Index]);
        Context->RxDesc[Index].Opts2 = 0;
        Context->RxDesc[Index].Address = Phys.QuadPart;
        Context->RxDesc[Index].Opts1 = DescOwn | RTL_RX_BUFFER_LENGTH | ((Index == RTL_RX_COUNT - 1) ? RingEnd : 0);
    }

    Phys = KdGetPhysicalAddress(Context->RxDesc);
    RtlWrite32(Adapter, RxDescAddrLow, Phys.LowPart);
    RtlWrite32(Adapter, RxDescAddrHigh, Phys.HighPart);

    RtlWrite16(Adapter, RxMaxSize, RTL_RX_MAX_SIZE);
    RtlSetMulticast(Adapter, 0xFFFFFFFF, 0xFFFFFFFF);

    if (Adapter->Profile->OobHandshake == 1)
    {
        for (Index = 0; Index < 200; Index++)
        {
            Command = (USHORT)RtlEriRead(Adapter, 2, 0, 0x1AE, 0);
            KeStallExecutionProcessor(50);
            if (!(Command & 0x2000))
                break;
        }
    }

    RtlStartTxRx(Adapter);
    return Status;
}

VOID
NTAPI
RtlShutdownController(
    _In_ PVOID Context)
{
    PRTL_ADAPTER Adapter = RTL_ADAPTER_FROM(Context);

    RtlDisableInterrupts(Adapter);
    RtlStopRx(Adapter);
    KeStallExecutionProcessor(100000);
    RtlWrite8(Adapter, ChipCmd, CmdReset);
    KeStallExecutionProcessor(1000);
    RtlAckInterrupts(Adapter, RtlGetInterruptStatus(Adapter));
    RtlClearPme(Adapter);
    RtlTakeOverFromDash(Adapter, FALSE);
}

NTSTATUS
NTAPI
RtlGetTxPacket(
    _In_ PVOID Context,
    _Out_ PULONG Handle)
{
    PRTL_CONTEXT Ctx = Context;
    PRTL_ADAPTER Adapter;
    PRTL_DESC Desc;
    ULONG Index;

    if (!Context || !Handle)
        return STATUS_INVALID_PARAMETER;

    Adapter = &Ctx->Adapter;
    Index = Adapter->TxIndex;
    Desc = &Ctx->TxDesc[Index];
    if (Desc->Opts1 & DescOwn)
        return STATUS_IO_TIMEOUT;

    KeMemoryBarrier();
    *Handle = Index | TRANSMIT_HANDLE;
    Desc->Opts1 = FirstFrag | LastFrag | ((Index == RTL_TX_COUNT - 1) ? RingEnd : 0);
    Desc->Opts2 = 0;
    Adapter->TxIndex = (Index + 1 < RTL_TX_COUNT) ? Index + 1 : 0;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
RtlSendTxPacket(
    _In_ PVOID Context,
    _In_ ULONG Handle,
    _In_ ULONG Length)
{
    PRTL_CONTEXT Ctx = Context;
    PRTL_ADAPTER Adapter;
    PRTL_DESC Desc;
    ULONG Opts;
    ULONG Status;
    ULONG Wait;

    if (!Context || !(Handle & TRANSMIT_HANDLE))
        return STATUS_INVALID_PARAMETER;
    if (Length >= 0x10000 || (Handle & RTL_HANDLE_INDEX_MASK) >= RTL_TX_COUNT)
        return STATUS_INVALID_PARAMETER;

    Adapter = &Ctx->Adapter;
    Desc = &Ctx->TxDesc[Handle & RTL_HANDLE_INDEX_MASK];
    Opts = Desc->Opts1;
    if (Opts & DescOwn)
        return STATUS_IO_TIMEOUT;

    KeMemoryBarrier();

    /* The 8169 family can lose its transmitter, start over when it does */
    if (Adapter->Profile->Legacy8169 && !(RtlRead8(Adapter, ChipCmd) & CmdTxEnb))
    {
        RtlResetAdapter(Adapter);
        RtlWrite8(Adapter, ChipCmd, CmdRxEnb | CmdTxEnb);
        RtlWrite32(Adapter, TxConfig, 0x03000700);
        RtlWrite32(Adapter, RxConfig, 0xE70F);
        Adapter->TxIndex = 0;
        Adapter->RxIndex = 0;
        RtlSetMulticast(Adapter, 0xFFFFFFFF, 0xFFFFFFFF);
        return STATUS_UNSUCCESSFUL;
    }

    RtlAckInterrupts(Adapter, TxOK | TxErr | 0x80);
    Desc->Opts1 = (Opts & 0xFFFF0000) | (USHORT)Length | DescOwn;
    RtlKickTx(Adapter);

    if (Handle & TRANSMIT_ASYNC)
        return STATUS_SUCCESS;

    for (Wait = RTL_TX_TIMEOUT_POLLS;;)
    {
        if (!(Desc->Opts1 & DescOwn))
        {
            Status = RtlGetInterruptStatus(Adapter);
            if (Status & TxErr)
                return STATUS_UNSUCCESSFUL;
            if (Status & TxOK)
                return STATUS_SUCCESS;
        }

        if (--Wait == 0)
            return STATUS_IO_TIMEOUT;
        KeStallExecutionProcessor(1);
    }
}

NTSTATUS
NTAPI
RtlGetRxPacket(
    _In_ PVOID Context,
    _Out_ PULONG Handle,
    _Out_ PVOID *Packet,
    _Out_ PULONG Length)
{
    PRTL_CONTEXT Ctx = Context;
    PRTL_ADAPTER Adapter = &Ctx->Adapter;
    ULONG Index = Adapter->RxIndex;
    PRTL_DESC Desc = &Ctx->RxDesc[Index];

    if (Desc->Opts1 & DescOwn)
        return STATUS_IO_TIMEOUT;

    KeMemoryBarrier();
    *Packet = Ctx->RxBuffer[Index];
    *Length = Desc->Opts1 & RX_LENGTH_MASK;
    *Handle = Index;
    Adapter->RxIndex = (Index + 1 < RTL_RX_COUNT) ? Index + 1 : 0;
    return STATUS_SUCCESS;
}

VOID
NTAPI
RtlReleaseRxPacket(
    _In_ PVOID Context,
    _In_ ULONG Handle)
{
    PRTL_CONTEXT Ctx = Context;
    PRTL_ADAPTER Adapter = &Ctx->Adapter;
    PRTL_DESC Desc = &Ctx->RxDesc[Handle];
    volatile UCHAR *Buffer = Ctx->RxBuffer[Handle];
    ULONG Status;
    ULONG Index;

    for (Index = 0; Index < RTL_BUFFER_SIZE; Index++)
        Buffer[Index] = 0;

    Desc->Opts2 = 0;
    KeMemoryBarrier();
    Desc->Opts1 = DescOwn | RTL_RX_BUFFER_LENGTH | ((Handle == RTL_RX_COUNT - 1) ? RingEnd : 0);
    KeMemoryBarrier();

    Status = RtlGetInterruptStatus(Adapter);
    KdRtlRxOk += Status & RxOK;
    KdRtlRxError += (Status >> 1) & 1;
    KdRtlRxNoDescriptor += (Status >> 4) & 1;
    KdRtlRxFifoOverflow += (Status >> 6) & 1;
    RtlAckInterrupts(Adapter, Status & (RxOK | RxErr | RxOverflow | RxFIFOOver));
}

PVOID
NTAPI
RtlGetPacketAddress(
    _In_ PVOID Context,
    _In_ ULONG Handle)
{
    PRTL_CONTEXT Ctx = Context;

    if (Handle & TRANSMIT_HANDLE)
        return Ctx->TxBuffer[Handle & RTL_HANDLE_INDEX_MASK];

    return Ctx->RxBuffer[Handle];
}

ULONG
NTAPI
RtlGetPacketLength(
    _In_ PVOID Context,
    _In_ ULONG Handle)
{
    PRTL_CONTEXT Ctx = Context;

    if (Handle & TRANSMIT_HANDLE)
        return *(PUSHORT)&Ctx->TxDesc[Handle & RTL_HANDLE_INDEX_MASK];

    return Ctx->RxDesc[Handle].Opts1 & RX_LENGTH_MASK;
}
