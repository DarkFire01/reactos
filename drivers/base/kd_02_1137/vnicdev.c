/*
 * PROJECT:     ReactOS Cisco VIC KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     vNIC device commands and resource discovery
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kdvic.h"

/* A waiting device command is polled this often, this many times */
#define VNIC_DEVCMD_POLL_US     50
#define VNIC_DEVCMD_POLL_TRIES  2000

NTSTATUS
NTAPI
VnicDevCommand(
    _Inout_ PVIC_ADAPTER Adapter,
    _In_ ULONG Command,
    _Inout_ PULONG64 Arg0,
    _Inout_ PULONG64 Arg1)
{
    PVNIC_DEVCMD DevCmd = Adapter->DevCmd;
    NTSTATUS Status = STATUS_UNSUCCESSFUL;
    ULONG DeviceStatus;
    ULONG Tries;
    ULONG Index;

    /* The remaining arguments keep what the last command left behind */
    Adapter->Args[0] = *Arg0;
    Adapter->Args[1] = *Arg1;

    DeviceStatus = READ_REGISTER_ULONG(&DevCmd->Status);
    if (DeviceStatus == VNIC_STATUS_GONE || (DeviceStatus & STAT_BUSY))
        goto Done;

    if (Command & _CMD_DIR_WRITE)
    {
        for (Index = 0; Index < VNIC_DEVCMD_NARGS; Index++)
            WRITE_REGISTER_ULONG64(&DevCmd->Args[Index], Adapter->Args[Index]);
        KeMemoryBarrier();
    }

    WRITE_REGISTER_ULONG(&DevCmd->Command, Command);
    if (Command & _CMD_FLAGS_NOWAIT)
    {
        Status = STATUS_SUCCESS;
        goto Done;
    }

    for (Tries = 0; Tries < VNIC_DEVCMD_POLL_TRIES; Tries++)
    {
        KeStallExecutionProcessor(VNIC_DEVCMD_POLL_US);
        DeviceStatus = READ_REGISTER_ULONG(&DevCmd->Status);
        if (DeviceStatus == VNIC_STATUS_GONE)
            goto Done;
        if (!(DeviceStatus & STAT_BUSY))
            break;
    }
    if (Tries == VNIC_DEVCMD_POLL_TRIES)
        goto Done;

    if (DeviceStatus & STAT_ERROR)
    {
        /* Old firmware does not know CMD_CAPABILITY; the answer still comes back */
        if (Command != CMD_CAPABILITY ||
            (ULONG)READ_REGISTER_ULONG64(&DevCmd->Args[0]) != ERR_ECMDUNKNOWN)
            goto Done;
    }
    else if (!(Command & _CMD_DIR_READ))
    {
        Status = STATUS_SUCCESS;
        goto Done;
    }

    KeMemoryBarrier();
    for (Index = 0; Index < VNIC_DEVCMD_NARGS; Index++)
        Adapter->Args[Index] = READ_REGISTER_ULONG64(&DevCmd->Args[Index]);
    Status = STATUS_SUCCESS;

Done:
    *Arg0 = Adapter->Args[0];
    *Arg1 = Adapter->Args[1];
    return Status;
}

NTSTATUS
NTAPI
VnicSimpleCommand(
    _Inout_ PVIC_ADAPTER Adapter,
    _In_ ULONG Command,
    _In_ ULONG64 Arg0)
{
    ULONG64 Arg1 = 0;

    return VnicDevCommand(Adapter, Command, &Arg0, &Arg1);
}

NTSTATUS
NTAPI
VnicSetNotify(
    _Inout_ PVIC_ADAPTER Adapter,
    _In_ ULONG64 NotifyAddress)
{
    ULONG64 Arg1;

    /* Upper half selects the interrupt; none is wanted */
    Arg1 = ((ULONG64)VNIC_NOTIFY_INTR_DISABLE << 32) | sizeof(Adapter->Notify);
    return VnicDevCommand(Adapter, CMD_NOTIFY, &NotifyAddress, &Arg1);
}

NTSTATUS
NTAPI
VnicAddressCommand(
    _Inout_ PVIC_ADAPTER Adapter,
    _In_ ULONG Command,
    _In_reads_(MAC_ADDRESS_SIZE) PUCHAR Address)
{
    ULONG64 Arg0 = 0;
    ULONG64 Arg1 = 0;

    RtlCopyMemory(&Arg0, Address, MAC_ADDRESS_SIZE);
    return VnicDevCommand(Adapter, Command, &Arg0, &Arg1);
}

NTSTATUS
NTAPI
VnicDevInit(
    _Inout_ PVIC_ADAPTER Adapter)
{
    ULONG64 Arg0 = CMD_INIT;
    ULONG64 Arg1 = 0;
    NTSTATUS Status;

    Status = VnicDevCommand(Adapter, CMD_CAPABILITY, &Arg0, &Arg1);
    if (NT_SUCCESS(Status) && Arg0 == 0)
        return VnicSimpleCommand(Adapter, CMD_INIT, 0);

    /* CMD_INIT_v1 leaves adding the default MAC filter to the driver */
    Arg0 = 0;
    Arg1 = 0;
    Status = VnicDevCommand(Adapter, CMD_INIT_v1, &Arg0, &Arg1);
    if (!NT_SUCCESS(Status) || !(Arg0 & CMD_INITF_DEFAULT_MAC))
        return Status;

    Status = VnicDevCommand(Adapter, CMD_GET_MAC_ADDR, &Arg0, &Arg1);
    if (!NT_SUCCESS(Status))
        return Status;

    return VnicDevCommand(Adapter, CMD_ADDR_ADD, &Arg0, &Arg1);
}

static
NTSTATUS
VnicReadResources(
    _Inout_ PVIC_ADAPTER Adapter)
{
    PVNIC_RESOURCE_HEADER Header = (PVNIC_RESOURCE_HEADER)Adapter->Bar;
    PVNIC_RESOURCE Entry;
    PCWSTR Message;
    PUCHAR Base;
    UCHAR Type;
    UCHAR BarIndex;
    ULONG Offset;
    ULONG Count;

    if (Header == NULL)
    {
        KdNetErrorString = (PWCHAR)L"KdCiscoVic: Invalid Cisco Vic configuration. Invalid adapter Base Address.";
        return STATUS_UNSUCCESSFUL;
    }

    if (READ_REGISTER_ULONG(&Header->Magic) != VNIC_RES_MAGIC)
    {
        KdNetErrorString = (PWCHAR)L"KdCiscoVic: Invalid Cisco Vic configuration. Invalid Resource Magic.";
        return STATUS_UNSUCCESSFUL;
    }

    if (READ_REGISTER_ULONG(&Header->Version) != VNIC_RES_VERSION)
    {
        KdNetErrorString = (PWCHAR)L"KdCiscoVic: Invalid Cisco Vic configuration. Invalid Resource Version.";
        return STATUS_UNSUCCESSFUL;
    }

    for (Entry = (PVNIC_RESOURCE)(Header + 1); ; Entry++)
    {
        Type = READ_REGISTER_UCHAR(&Entry->Type);
        if (Type == RES_TYPE_EOL)
            break;

        BarIndex = READ_REGISTER_UCHAR(&Entry->Bar);
        Offset = READ_REGISTER_ULONG(&Entry->BarOffset);
        Count = READ_REGISTER_ULONG(&Entry->Count);

        /* Only resources in the BAR we found are reachable */
        if (BarIndex != 0 || Adapter->BarLength == 0)
            continue;

        Base = Adapter->Bar + Offset;
        Message = NULL;

        /* The first entry of each queue type is the one used */
        switch (Type)
        {
            case RES_TYPE_WQ:
                if (Adapter->WqCount == 0)
                {
                    Adapter->WqCount = Count;
                    Adapter->WqCtrl = (PVNIC_WQ_CTRL)Base;
                }
                Message = L"KdCiscoVic: Invalid Cisco Vic configuration. (WQ) Not enough BarLength.";
                break;

            case RES_TYPE_RQ:
                if (Adapter->RqCount == 0)
                {
                    Adapter->RqCount = Count;
                    Adapter->RqCtrl = (PVNIC_RQ_CTRL)Base;
                }
                Message = L"KdCiscoVic: Invalid Cisco Vic configuration. (RQ) Not enough BarLength.";
                break;

            case RES_TYPE_CQ:
                if (Adapter->CqCount == 0)
                {
                    Adapter->CqCount = Count;
                    Adapter->CqCtrl = (PVNIC_CQ_CTRL)Base;
                }
                Message = L"KdCiscoVic: Invalid Cisco Vic configuration. (CQ) Not enough BarLength.";
                break;

            case RES_TYPE_DEVCMD:
                Adapter->DevCmd = (PVNIC_DEVCMD)Base;
                break;
        }

        if (Message != NULL && Offset + Count * VNIC_RES_STRIDE > Adapter->BarLength)
        {
            KdNetErrorString = (PWCHAR)Message;
            return STATUS_UNSUCCESSFUL;
        }
    }

    if (Adapter->WqCount == 0 ||
        Adapter->RqCount == 0 ||
        Adapter->CqCount < VIC_CQ_COUNT ||
        Adapter->DevCmd == NULL)
    {
        KdNetErrorString = (PWCHAR)L"KdCiscoVic: Invalid Cisco Vic configuration. Not enough resources. "
                                   L"Minimum Required: 1 wq, 1 rq, 2 cq, 1 devcmd";
        return STATUS_UNSUCCESSFUL;
    }

    return STATUS_SUCCESS;
}

static
NTSTATUS
VnicReadDevSpec(
    _Inout_ PVIC_ADAPTER Adapter,
    _In_ ULONG Offset,
    _In_ ULONG Size,
    _Out_ PULONG64 Value)
{
    ULONG64 Arg1 = Size;

    *Value = Offset;
    return VnicDevCommand(Adapter, CMD_DEV_SPEC, Value, &Arg1);
}

NTSTATUS
NTAPI
VnicReadEnetConfig(
    _Inout_ PVIC_ADAPTER Adapter)
{
    struct _DEBUG_DEVICE_DESCRIPTOR *Device = Adapter->KdNet->Device;
    PDEBUG_DEVICE_ADDRESS BaseAddress = NULL;
    NTSTATUS Status;
    ULONG64 Value;
    ULONG Index;

    if (Device->BaseClass != VIC_PCI_CLASS_NETWORK ||
        Device->VendorID != PCI_VENDOR_ID_CISCO ||
        Device->DeviceID != PCI_DEVICE_ID_CISCO_VIC_ENET)
    {
        KdNetErrorString = (PWCHAR)L"KdCiscoVic: Not a Cisco Vic network controller.";
        return STATUS_NO_SUCH_DEVICE;
    }

    for (Index = 0; Index < MAXIMUM_DEBUG_BARS; Index++)
    {
        if (Device->BaseAddress[Index].Valid &&
            Device->BaseAddress[Index].Type == CmResourceTypeMemory &&
            Device->BaseAddress[Index].TranslatedAddress != NULL)
        {
            BaseAddress = &Device->BaseAddress[Index];
            break;
        }
    }

    if (BaseAddress == NULL)
    {
        KdNetErrorString = (PWCHAR)L"KdCiscoVic: No valid device register base address found.";
        return STATUS_UNSUCCESSFUL;
    }

    Adapter->Bar = BaseAddress->TranslatedAddress;
    Adapter->BarLength = BaseAddress->Length;

    Status = VnicReadResources(Adapter);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = VnicReadDevSpec(Adapter, VNIC_ENET_CONFIG_WQ_DESC_COUNT, sizeof(ULONG), &Value);
    Adapter->WqDescCount = (ULONG)Value;
    if (!NT_SUCCESS(Status))
        goto ConfigFailed;

    Status = VnicReadDevSpec(Adapter, VNIC_ENET_CONFIG_RQ_DESC_COUNT, sizeof(ULONG), &Value);
    Adapter->RqDescCount = (ULONG)Value;
    if (!NT_SUCCESS(Status))
        goto ConfigFailed;

    Status = VnicReadDevSpec(Adapter, VNIC_ENET_CONFIG_MTU, sizeof(USHORT), &Value);
    Adapter->Mtu = (USHORT)Value;
    if (!NT_SUCCESS(Status))
        goto ConfigFailed;

    if (Adapter->Mtu < VIC_MIN_MTU || Adapter->Mtu > VIC_BUFFER_SIZE ||
        Adapter->WqDescCount == 0 || Adapter->WqDescCount > VIC_MAX_DESCS ||
        Adapter->RqDescCount == 0 || Adapter->RqDescCount > VIC_MAX_DESCS)
    {
        KdNetErrorString = (PWCHAR)L"KdCiscoVic: Either mtu size or rq desc count or wq desc count "
                                   L"is not within the supported configuration limits.";
        return STATUS_UNSUCCESSFUL;
    }

    return STATUS_SUCCESS;

ConfigFailed:
    KdNetErrorString = (PWCHAR)L"KdCiscoVic: Failed to obtain enet config.";
    return Status;
}
