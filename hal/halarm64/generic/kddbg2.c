/*
 * PROJECT:     ReactOS ARM64 HAL
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Debug devices described by the DBG2 table instead of PCI
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES ******************************************************************/

#include <hal.h>
#define NDEBUG
#include <debug.h>

/* FUNCTIONS *****************************************************************/

/**
 * @brief Finds the DBG2 entry of the given port type and subtype.
 *
 * The table stays mapped, so the entry and its OEM data can be handed out.
 */
static
PDBG2_DEVICE_INFO
HalpFindDbg2Device(
    _In_ USHORT PortType,
    _In_ USHORT PortSubtype)
{
    PDBG2_DEVICE_INFO Device;
    PDBG2_TABLE Dbg2;
    PUCHAR Current, End;
    ULONG Index;

    Dbg2 = HalAcpiGetTable(NULL, DBG2_SIGNATURE);
    if (!Dbg2 || Dbg2->Header.Length < sizeof(*Dbg2))
        return NULL;

    End = (PUCHAR)Dbg2 + Dbg2->Header.Length;
    Current = (PUCHAR)Dbg2 + Dbg2->DeviceInfoOffset;

    for (Index = 0; Index < Dbg2->DeviceInfoCount; Index++)
    {
        Device = (PDBG2_DEVICE_INFO)Current;
        if (Current + sizeof(*Device) > End ||
            Device->Length < sizeof(*Device) ||
            Current + Device->Length > End)
        {
            break;
        }

        if (Device->PortType == PortType && Device->PortSubtype == PortSubtype)
            return Device;

        Current += Device->Length;
    }

    return NULL;
}

/**
 * @brief Maps the register windows a DBG2 entry lists into the descriptor's BARs.
 */
static
NTSTATUS
HalpMapDbg2Registers(
    _In_ PDBG2_DEVICE_INFO Entry,
    _Inout_ PDEBUG_DEVICE_DESCRIPTOR Device)
{
    PDEBUG_DEVICE_ADDRESS Bar;
    PGEN_ADDR Register;
    PULONG Size;
    ULONG Count, i;

    Count = min((ULONG)Entry->RegisterCount, (ULONG)MAXIMUM_DEBUG_BARS);
    if (Entry->BaseAddressOffset + Count * sizeof(*Register) > Entry->Length ||
        Entry->AddressSizeOffset + Count * sizeof(*Size) > Entry->Length)
    {
        return STATUS_INVALID_PARAMETER;
    }

    Register = (PGEN_ADDR)((PUCHAR)Entry + Entry->BaseAddressOffset);
    Size = (PULONG)((PUCHAR)Entry + Entry->AddressSizeOffset);

    for (i = 0; i < Count; i++)
    {
        Bar = &Device->BaseAddress[i];

        /* Only system memory windows can be reached this early */
        if (Register[i].AddressSpaceID != 0 || !Register[i].Address.QuadPart || !Size[i])
            continue;

        Bar->TranslatedAddress = HalpMapPhysicalMemory64(Register[i].Address,
                                                         BYTES_TO_PAGES(Size[i]));
        if (!Bar->TranslatedAddress)
            return STATUS_INSUFFICIENT_RESOURCES;

        Bar->Type = CmResourceTypeMemory;
        Bar->Valid = TRUE;
        Bar->Length = Size[i];
    }

    return STATUS_SUCCESS;
}

/**
 * @brief Sets up a debug device, from DBG2 when it carries the ACPI namespace, from PCI otherwise.
 *
 * The DBG2 path fills the BARs, OEM data and identity from the table entry that
 * matches the descriptor's port type and subtype, then allocates the context the
 * debugger asked for in the descriptor's memory requirements.
 */
CODE_SEG("INIT")
NTSTATUS
NTAPI
HalpSetupDebugDevice(
    _In_opt_ PVOID LoaderBlock,
    _Inout_ PDEBUG_DEVICE_DESCRIPTOR Device)
{
    PHYSICAL_ADDRESS PhysicalAddress;
    PDBG2_DEVICE_INFO Entry;
    PFN_NUMBER PageCount;
    ULONG64 MaxAddress;
    NTSTATUS Status;

    if (Device->NameSpace != KdNameSpaceACPI)
        return HalpSetupPciDeviceForDebugging(LoaderBlock, Device);

    if (Device->Initialized)
        return STATUS_SUCCESS;

    Entry = HalpFindDbg2Device(Device->PortType, Device->PortSubtype);
    if (!Entry)
        return STATUS_DEVICE_DOES_NOT_EXIST;

    Status = HalpMapDbg2Registers(Entry, Device);
    if (!NT_SUCCESS(Status))
        return Status;

    /* ACPI devices have no PCI identity, the subtype names the vendor */
    Device->VendorID = Device->PortSubtype;
    Device->DeviceID = 0;

    if (Entry->OemDataLength && Entry->OemDataOffset + Entry->OemDataLength <= Entry->Length)
    {
        Device->OemData = (PUCHAR)Entry + Entry->OemDataOffset;
        Device->OemDataLength = Entry->OemDataLength;
    }

    Device->Initialized = TRUE;
    Device->Configured = TRUE;

    if (!Device->Memory.Length)
        return STATUS_SUCCESS;

    if (!LoaderBlock)
        return STATUS_INVALID_PARAMETER_1;

    if (!Device->Memory.MaxEnd.QuadPart)
        Device->Memory.MaxEnd.QuadPart = (ULONG64)-1;

    MaxAddress = min(Device->Memory.MaxEnd.QuadPart, 0xFFFFFFFF);
    PageCount = BYTES_TO_PAGES(Device->Memory.Length);

    PhysicalAddress.QuadPart = HalpAllocPhysicalMemory(LoaderBlock, MaxAddress, PageCount, FALSE);
    Device->Memory.Start = PhysicalAddress;
    if (!PhysicalAddress.QuadPart)
        return STATUS_INSUFFICIENT_RESOURCES;

    Device->Memory.VirtualAddress = HalpMapDebugMemory(PhysicalAddress, PageCount);
    return Device->Memory.VirtualAddress ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
}
