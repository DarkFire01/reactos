/*
 * PROJECT:     ReactOS Cisco VIC KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Controller bring-up and packet transfer
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kdvic.h"

#define VIC_OPEN_POLL_US        50
#define VIC_LINK_POLL_US        1000
#define VIC_LINK_POLL_TRIES     2000
#define VIC_TX_POLL_TRIES       100000

static ULONG VicContextSize;

static
UCHAR
VicCompletionColor(
    _In_ PUCHAR TypeColor)
{
    return READ_REGISTER_UCHAR(TypeColor) >> CQ_DESC_COLOR_SHIFT;
}

static
USHORT
VicRxBufferLength(
    _In_ PVIC_ADAPTER Adapter)
{
    ULONG Length = Adapter->Mtu + VIC_VLAN_ETH_HLEN;

    return (USHORT)min(Length, VIC_BUFFER_SIZE);
}

static
PVNIC_CQ_CTRL
VicCqCtrl(
    _In_ PVIC_ADAPTER Adapter,
    _In_ ULONG Queue)
{
    return (PVNIC_CQ_CTRL)((PUCHAR)Adapter->CqCtrl + Queue * VNIC_RES_STRIDE);
}

ULONG
NTAPI
VicQueryContextSize(
    _In_ struct _DEBUG_DEVICE_DESCRIPTOR *Device)
{
    KDNET_SHARED_DATA ProbeKdNet;
    VIC_ADAPTER Probe;
    ULONG Buffers;

    if (VicContextSize != 0)
        return VicContextSize;

    /* Ask the firmware for the ring sizes through a scratch adapter */
    RtlZeroMemory(&ProbeKdNet, sizeof(ProbeKdNet));
    RtlZeroMemory(&Probe, sizeof(Probe));
    ProbeKdNet.Device = Device;
    Probe.KdNet = &ProbeKdNet;

    if (NT_SUCCESS(VnicReadEnetConfig(&Probe)))
        Buffers = Probe.WqDescCount + Probe.RqDescCount;
    else
        Buffers = 2 * VIC_MAX_DESCS;

    VicContextSize = (ULONG)VIC_CONTEXT_FIXED_SIZE + Buffers * VIC_BUFFER_SIZE;
    return VicContextSize;
}

static
VOID
VicSetupWq(
    _In_ PVIC_ADAPTER Adapter)
{
    PVNIC_WQ_CTRL Ctrl = Adapter->WqCtrl;

    WRITE_REGISTER_ULONG64(&Ctrl->RingBase, KdGetPhysicalAddress(Adapter->Rings->WqDesc).QuadPart);
    WRITE_REGISTER_ULONG(&Ctrl->RingSize, Adapter->WqDescCount);
    WRITE_REGISTER_ULONG(&Ctrl->FetchIndex, 0);
    WRITE_REGISTER_ULONG(&Ctrl->PostedIndex, 0);
    WRITE_REGISTER_ULONG(&Ctrl->CqIndex, VIC_CQ_WQ);
    WRITE_REGISTER_ULONG(&Ctrl->ErrorInterruptEnable, 0);
    WRITE_REGISTER_ULONG(&Ctrl->ErrorInterruptOffset, 0);
    WRITE_REGISTER_ULONG(&Ctrl->ErrorStatus, 0);
}

static
VOID
VicSetupRq(
    _In_ PVIC_ADAPTER Adapter)
{
    PVNIC_RQ_CTRL Ctrl = Adapter->RqCtrl;
    ULONG FetchIndex;

    /* Resume where the hardware fetch pointer already is */
    FetchIndex = READ_REGISTER_ULONG(&Ctrl->FetchIndex);
    if (FetchIndex == VNIC_STATUS_GONE)
        FetchIndex = 0;

    WRITE_REGISTER_ULONG64(&Ctrl->RingBase, KdGetPhysicalAddress(Adapter->Rings->RqDesc).QuadPart);
    WRITE_REGISTER_ULONG(&Ctrl->RingSize, Adapter->RqDescCount);
    WRITE_REGISTER_ULONG(&Ctrl->CqIndex, VIC_CQ_RQ);
    WRITE_REGISTER_ULONG(&Ctrl->ErrorInterruptEnable, 0);
    WRITE_REGISTER_ULONG(&Ctrl->ErrorInterruptOffset, 0);
    WRITE_REGISTER_ULONG(&Ctrl->DcaSelect, 0);
    WRITE_REGISTER_ULONG(&Ctrl->ErrorStatus, 0);
    WRITE_REGISTER_ULONG(&Ctrl->FetchIndex, FetchIndex);
    WRITE_REGISTER_ULONG(&Ctrl->PostedIndex, FetchIndex);
}

static
VOID
VicSetupCq(
    _In_ PVNIC_CQ_CTRL Ctrl,
    _In_ PVOID Ring,
    _In_ ULONG Entries)
{
    WRITE_REGISTER_ULONG64(&Ctrl->RingBase, KdGetPhysicalAddress(Ring).QuadPart);
    WRITE_REGISTER_ULONG(&Ctrl->RingSize, Entries);
    WRITE_REGISTER_ULONG(&Ctrl->FlowControlEnable, 0);
    WRITE_REGISTER_ULONG(&Ctrl->ColorEnable, 1);
    WRITE_REGISTER_ULONG(&Ctrl->CqHead, 0);
    WRITE_REGISTER_ULONG(&Ctrl->CqTail, 0);
    WRITE_REGISTER_ULONG(&Ctrl->CqTailColor, 1);
    WRITE_REGISTER_ULONG(&Ctrl->InterruptEnable, 0);
    WRITE_REGISTER_ULONG(&Ctrl->CqEntryEnable, 1);
    WRITE_REGISTER_ULONG(&Ctrl->CqMessageEnable, 0);
    WRITE_REGISTER_ULONG(&Ctrl->InterruptOffset, 0);
    WRITE_REGISTER_ULONG64(&Ctrl->CqMessageAddr, 0);
}

static
VOID
VicFillRings(
    _In_ PVIC_ADAPTER Adapter)
{
    PVIC_RINGS Rings = Adapter->Rings;
    ULONG Index;

    for (Index = 0; Index < Adapter->WqDescCount; Index++)
    {
        PWQ_ENET_DESC Desc = &Rings->WqDesc[Index];

        Desc->Address = KdGetPhysicalAddress(Adapter->TxBuffers + Index * VIC_BUFFER_SIZE).QuadPart;
        Desc->MssLoopback = 0;
        Desc->HeaderLengthFlags = WQ_ENET_FLAGS_EOP | WQ_ENET_FLAGS_CQ_ENTRY;
        Desc->VlanTag = 0;
    }

    for (Index = 0; Index < Adapter->RqDescCount; Index++)
    {
        PRQ_ENET_DESC Desc = &Rings->RqDesc[Index];

        Desc->Address = KdGetPhysicalAddress(Adapter->RxBuffers + Index * VIC_BUFFER_SIZE).QuadPart;
        Desc->LengthType = VicRxBufferLength(Adapter);
    }

    KeMemoryBarrier();
    WRITE_REGISTER_ULONG(&Adapter->RqCtrl->PostedIndex, Adapter->RqDescCount - 1);
}

NTSTATUS
NTAPI
VicStartController(
    _In_ PKDNET_SHARED_DATA KdNet)
{
    struct _DEBUG_DEVICE_DESCRIPTOR *Device = KdNet->Device;
    PVIC_ADAPTER Adapter;
    PCWSTR Message;
    NTSTATUS Status;
    ULONG64 Arg0;
    ULONG64 Arg1;
    ULONG Tries;

    if (Device->VendorID != PCI_VENDOR_ID_CISCO)
    {
        KdNetErrorString = (PWCHAR)L"KdCiscoVic: Not a Cisco Vic network controller.";
        return STATUS_NO_SUCH_DEVICE;
    }

    if (Device->Memory.Length < VicQueryContextSize(Device))
    {
        KdNetErrorString = (PWCHAR)L"KdCiscoVic: Vic initialization failed as Insufficient memory "
                                   L"was allocated for Adapter Context!";
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Adapter = KdNet->Hardware;
    Adapter->KdNet = KdNet;

    Status = VnicReadEnetConfig(Adapter);
    if (!NT_SUCCESS(Status))
        return Status;

    Adapter->Rings = ALIGN_UP_POINTER_BY((PUCHAR)Adapter + VIC_ADAPTER_AREA, VIC_RING_ALIGNMENT);
    Adapter->TxBuffers = (PUCHAR)(Adapter->Rings + 1);
    Adapter->RxBuffers = Adapter->TxBuffers + Adapter->WqDescCount * VIC_BUFFER_SIZE;

    Status = VnicSimpleCommand(Adapter, CMD_OPEN, 0);
    while (NT_SUCCESS(Status))
    {
        Arg0 = 0;
        Arg1 = 0;
        Status = VnicDevCommand(Adapter, CMD_OPEN_STATUS, &Arg0, &Arg1);
        if (!NT_SUCCESS(Status) || Arg0 == 0)
            break;
        KeStallExecutionProcessor(VIC_OPEN_POLL_US);
    }
    if (!NT_SUCCESS(Status))
    {
        KdNetErrorString = (PWCHAR)L"KdCiscoVic: Vic initialization failed as vnic_dev_open failed.";
        return Status;
    }

    Status = VnicSimpleCommand(Adapter, CMD_NIC_CFG, NIC_CFG_IG_VLAN_STRIP_EN);
    if (!NT_SUCCESS(Status))
    {
        Message = L"KdCiscoVic: Vic initialization failed as enic_set_nic_cfg failed.";
        goto Close;
    }

    Status = VnicSetNotify(Adapter, KdGetPhysicalAddress(&Adapter->Notify).QuadPart);
    if (!NT_SUCCESS(Status))
    {
        Message = L"KdCiscoVic: Vic initialization failed as vnic_dev_notify_setcmd failed.";
        goto Close;
    }

    Status = VnicSimpleCommand(Adapter, CMD_IG_VLAN_REWRITE_MODE, IG_VLAN_REWRITE_MODE_PRIORITY_TAG_DEFAULT_VLAN);
    if (!NT_SUCCESS(Status))
    {
        Message = L"KdCiscoVic: Vic initialization failed as vnic_dev_set_ig_vlan_rewrite_mode failed.";
        goto ClearNotify;
    }

    Status = VnicDevInit(Adapter);
    if (!NT_SUCCESS(Status))
    {
        Message = L"KdCiscoVic: Vic initialization failed as vnic_dev_init failed.";
        goto ClearNotify;
    }

    RtlZeroMemory(KdNet->TargetMacAddress, MAC_ADDRESS_SIZE);
    Arg0 = 0;
    Arg1 = 0;
    Status = VnicDevCommand(Adapter, CMD_GET_MAC_ADDR, &Arg0, &Arg1);
    if (!NT_SUCCESS(Status))
    {
        Message = L"KdCiscoVic: Vic initialization failed as vnic_dev_mac_addr failed.";
        goto ClearNotify;
    }
    RtlCopyMemory(KdNet->TargetMacAddress, &Arg0, MAC_ADDRESS_SIZE);

    Status = VnicAddressCommand(Adapter, CMD_ADDR_ADD, KdNet->TargetMacAddress);
    if (!NT_SUCCESS(Status))
    {
        Message = L"KdCiscoVic: Vic initialization failed as vnic_dev_add_addr failed.";
        goto ClearNotify;
    }

    VicSetupWq(Adapter);
    VicSetupCq(VicCqCtrl(Adapter, VIC_CQ_WQ), Adapter->Rings->WqCompletion, Adapter->WqDescCount);
    VicSetupRq(Adapter);
    VicSetupCq(VicCqCtrl(Adapter, VIC_CQ_RQ), Adapter->Rings->RqCompletion, Adapter->RqDescCount);
    VicFillRings(Adapter);

    /* The firmware updates the notify block once the uplink is up */
    for (Tries = 0; Tries < VIC_LINK_POLL_TRIES; Tries++)
    {
        if (READ_REGISTER_ULONG(&Adapter->Notify.LinkState) != 0)
            break;
        KeStallExecutionProcessor(VIC_LINK_POLL_US);
    }
    if (Tries == VIC_LINK_POLL_TRIES)
    {
        Status = STATUS_UNSUCCESSFUL;
        Message = L"KdCiscoVic: Vic initialization failed as Link up timed out.";
        goto DeleteAddress;
    }

    Status = VnicSimpleCommand(Adapter, CMD_PACKET_FILTER, CMD_PFILTER_DIRECTED | CMD_PFILTER_BROADCAST);
    if (!NT_SUCCESS(Status))
    {
        Message = L"KdCiscoVic: Vic initialization failed as vnic_dev_packet_filter failed.";
        goto DeleteAddress;
    }

    KdNet->LinkSpeed = Adapter->Notify.PortSpeed;
    KdNet->LinkDuplex = 1;

    WRITE_REGISTER_ULONG(&Adapter->WqCtrl->Enable, 1);
    WRITE_REGISTER_ULONG(&Adapter->RqCtrl->Enable, 1);
    Status = VnicSimpleCommand(Adapter, CMD_ENABLE, 0);
    if (NT_SUCCESS(Status))
        return Status;

    Message = L"KdCiscoVic: Vic initialization failed as vnic_dev_enable failed.";
    WRITE_REGISTER_ULONG(&Adapter->WqCtrl->Enable, 0);
    WRITE_REGISTER_ULONG(&Adapter->RqCtrl->Enable, 0);
    VnicSimpleCommand(Adapter, CMD_PACKET_FILTER, 0);

DeleteAddress:
    VnicAddressCommand(Adapter, CMD_ADDR_DEL, KdNet->TargetMacAddress);
ClearNotify:
    VnicSetNotify(Adapter, 0);
Close:
    VnicSimpleCommand(Adapter, CMD_CLOSE, 0);
    KdNetErrorString = (PWCHAR)Message;
    return Status;
}

VOID
NTAPI
VicStopController(
    _In_ PVOID Context)
{
    PVIC_ADAPTER Adapter = Context;
    PCQ_DESC Completion;
    ULONG Tries;

    /* Give the last frame a moment to complete */
    Completion = &Adapter->Rings->WqCompletion[READ_REGISTER_ULONG(&Adapter->WqCtrl->PostedIndex)];
    for (Tries = 0; Tries < VIC_TX_POLL_TRIES; Tries++)
    {
        if (VicCompletionColor(&Completion->TypeColor) != Adapter->TxColor)
            break;
        KeStallExecutionProcessor(1);
    }

    WRITE_REGISTER_ULONG(&Adapter->WqCtrl->Enable, 0);
    WRITE_REGISTER_ULONG(&Adapter->RqCtrl->Enable, 0);
    VnicSimpleCommand(Adapter, CMD_DISABLE, 0);
    VnicSimpleCommand(Adapter, CMD_PACKET_FILTER, 0);
    VnicAddressCommand(Adapter, CMD_ADDR_DEL, Adapter->KdNet->TargetMacAddress);
    VnicSetNotify(Adapter, 0);
    VnicSimpleCommand(Adapter, CMD_CLOSE, 0);
}

NTSTATUS
NTAPI
VicGetTxPacket(
    _In_ PVOID Context,
    _Out_ PULONG Handle)
{
    PVIC_ADAPTER Adapter = Context;
    PCQ_DESC Completions;
    UCHAR ExpectedNext;
    UCHAR Color;
    ULONG Index;
    ULONG Next;

    if (Adapter == NULL || Handle == NULL)
        return STATUS_INVALID_PARAMETER;

    Completions = Adapter->Rings->WqCompletion;
    Index = Adapter->TxIndex;
    Color = VicCompletionColor(&Completions[Index].TypeColor);
    Next = (Index + 1) % Adapter->WqDescCount;

    /* The following slot must also be free, it belongs to the next pass when the ring wraps */
    ExpectedNext = (Next == 0) ? !Adapter->TxColor : Adapter->TxColor;
    if (VicCompletionColor(&Completions[Next].TypeColor) != ExpectedNext)
        return STATUS_IO_TIMEOUT;

    if (Color != Adapter->TxColor)
        return STATUS_IO_TIMEOUT;

    *Handle = Index | TRANSMIT_HANDLE | ((ULONG)Color << VIC_TX_HANDLE_COLOR_SHIFT);

    if (Index + 1 >= Adapter->WqDescCount)
    {
        Adapter->TxIndex = 0;
        Adapter->TxColor = !Adapter->TxColor;
    }
    else
    {
        Adapter->TxIndex = Index + 1;
    }

    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
VicSendTxPacket(
    _In_ PVOID Context,
    _In_ ULONG Handle,
    _In_ ULONG Length)
{
    PVIC_ADAPTER Adapter = Context;
    PCQ_DESC Completion;
    UCHAR HandleColor;
    ULONG Index;
    ULONG Tries;

    if (Adapter == NULL || !(Handle & TRANSMIT_HANDLE))
        return STATUS_INVALID_PARAMETER;

    Index = Handle & VIC_TX_HANDLE_INDEX_MASK;
    if (Index >= Adapter->WqDescCount || Length > VIC_BUFFER_SIZE)
        return STATUS_INVALID_PARAMETER;

    Adapter->Rings->WqDesc[Index].Length = (USHORT)Length;
    KeMemoryBarrier();
    WRITE_REGISTER_ULONG(&Adapter->WqCtrl->PostedIndex, (Index + 1) % Adapter->WqDescCount);

    if (Handle & TRANSMIT_ASYNC)
        return STATUS_SUCCESS;

    /* Done once the completion entry flips away from the color the handle saw */
    HandleColor = (Handle >> VIC_TX_HANDLE_COLOR_SHIFT) & 1;
    Completion = &Adapter->Rings->WqCompletion[Index];
    for (Tries = 0; Tries < VIC_TX_POLL_TRIES; Tries++)
    {
        if (VicCompletionColor(&Completion->TypeColor) != HandleColor)
            return STATUS_SUCCESS;
        KeStallExecutionProcessor(1);
    }

    return STATUS_IO_TIMEOUT;
}

NTSTATUS
NTAPI
VicGetRxPacket(
    _In_ PVOID Context,
    _Out_ PULONG Handle,
    _Out_ PVOID *Packet,
    _Out_ PULONG Length)
{
    PVIC_ADAPTER Adapter = Context;
    PCQ_ENET_RQ_DESC Completion;
    ULONG Index;

    Index = Adapter->RxIndex;
    Completion = &Adapter->Rings->RqCompletion[Index];
    if (VicCompletionColor(&Completion->TypeColor) == Adapter->RxColor)
        return STATUS_IO_TIMEOUT;

    if (Index + 1 >= Adapter->RqDescCount)
    {
        Adapter->RxIndex = 0;
        Adapter->RxColor = !Adapter->RxColor;
    }
    else
    {
        Adapter->RxIndex = Index + 1;
    }

    /* Bad frames consume the slot without handing it out */
    if ((Completion->BytesWrittenFlags & CQ_ENET_RQ_DESC_FLAGS_TRUNCATED) ||
        (!(Completion->Flags & CQ_ENET_RQ_DESC_FLAGS_FCS_OK) &&
         (Completion->CompletedIndexFlags & CQ_ENET_RQ_DESC_FLAGS_EOP)) ||
        (Completion->CompletedIndexFlags & CQ_DESC_COMP_NDX_MASK) != Index)
        return STATUS_UNSUCCESSFUL;

    *Handle = Index;
    *Packet = Adapter->RxBuffers + Index * VIC_BUFFER_SIZE;
    *Length = Completion->BytesWrittenFlags & CQ_ENET_RQ_DESC_BYTES_WRITTEN_MASK;
    return STATUS_SUCCESS;
}

VOID
NTAPI
VicReleaseRxPacket(
    _In_ PVOID Context,
    _In_ ULONG Handle)
{
    PVIC_ADAPTER Adapter = Context;

    if (Handle >= Adapter->RqDescCount)
        return;

    Adapter->Rings->RqDesc[Handle].LengthType = VicRxBufferLength(Adapter);
    KeMemoryBarrier();
    WRITE_REGISTER_ULONG(&Adapter->RqCtrl->PostedIndex, Handle);
}

PVOID
NTAPI
VicGetPacketAddress(
    _In_ PVOID Context,
    _In_ ULONG Handle)
{
    PVIC_ADAPTER Adapter = Context;

    if (Handle & TRANSMIT_HANDLE)
        return Adapter->TxBuffers + (Handle & VIC_TX_HANDLE_INDEX_MASK) * VIC_BUFFER_SIZE;

    return Adapter->RxBuffers + Handle * VIC_BUFFER_SIZE;
}

ULONG
NTAPI
VicGetPacketLength(
    _In_ PVOID Context,
    _In_ ULONG Handle)
{
    PVIC_ADAPTER Adapter = Context;

    if (Handle & TRANSMIT_HANDLE)
        return VIC_BUFFER_SIZE;

    return Adapter->Rings->RqCompletion[Handle].BytesWrittenFlags & CQ_ENET_RQ_DESC_BYTES_WRITTEN_MASK;
}
