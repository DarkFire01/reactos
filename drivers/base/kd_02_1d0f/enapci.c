/*
 * PROJECT:     ReactOS Amazon ENA KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     BAR assignment for devices the firmware left unconfigured
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kdena.h"

typedef struct _ENA_BAR_INFO
{
    ULONG Size;
    BOOLEAN Prefetchable;
    BOOLEAN Memory;
    USHORT Flags;
} ENA_BAR_INFO, *PENA_BAR_INFO;

/* Free part of the parent bridge memory window */
typedef struct _ENA_PCI_WINDOW
{
    ULONG Base;
    ULONG Limit;
} ENA_PCI_WINDOW, *PENA_PCI_WINDOW;

/*
 * Walks the buses below Bus looking for the bridge whose secondary bus is Bus.
 * Bus 0 is never searched and only multifunction bridges have their functions
 * scanned, as on Windows.
 */
static
NTSTATUS
EnaFindParentBridge(
    _In_ ULONG Bus,
    _Out_ PULONG BridgeBus,
    _Out_ PULONG BridgeSlot)
{
    PCI_SLOT_NUMBER Slot;
    NTSTATUS Status = STATUS_DEVICE_CONFIGURATION_ERROR;
    ULONG Candidate;
    ULONG Device;
    ULONG Function;
    ULONG Functions;
    UCHAR Header = 0;
    UCHAR Secondary = 0;

    *BridgeBus = 0;
    *BridgeSlot = 0;
    ENA_LOG("ENTER: %s\r\n", __FUNCTION__);

    for (Candidate = Bus - 1; Candidate != 0; Candidate--)
    {
        ENA_LOG("Bus %X:\r\n", Candidate);

        KdGetPciDataByOffset(Candidate, 0, &Header, ENA_PCI_HEADER_TYPE_OFFSET, sizeof(Header));
        if (!(Header & ENA_PCI_HEADER_BRIDGE))
            continue;

        Functions = (Header & ENA_PCI_HEADER_MULTIFUNCTION) ? ENA_PCI_MAX_FUNCTIONS : 0;

        for (Device = 0; Device < ENA_PCI_MAX_DEVICES; Device++)
        {
            for (Function = 0; Function < Functions; Function++)
            {
                ENA_LOG(" - Device %X Function %X:\r\n", Device, Function);

                Slot.u.AsULONG = 0;
                Slot.u.bits.DeviceNumber = Device;
                Slot.u.bits.FunctionNumber = Function;
                KdGetPciDataByOffset(Candidate, Slot.u.AsULONG, &Secondary,
                                     ENA_PCI_SECONDARY_BUS_OFFSET, sizeof(Secondary));

                ENA_LOG(" - - Secondary bus %X:\r\n", Secondary);

                if (Secondary == Bus)
                {
                    *BridgeBus = Candidate;
                    *BridgeSlot = Slot.u.AsULONG;
                    Status = STATUS_SUCCESS;
                    goto Exit;
                }
            }
        }
    }

Exit:
    ENA_LOG("EXIT[%X]: %s\r\n", Status, __FUNCTION__);
    return Status;
}

static
NTSTATUS
EnaGetBridgeWindow(
    _In_ ULONG Bus,
    _Out_ PENA_PCI_WINDOW Window)
{
    NTSTATUS Status = STATUS_DEVICE_CONFIGURATION_ERROR;
    ULONG BridgeBus;
    ULONG BridgeSlot;
    ULONG Range = 0;

    ENA_LOG("ENTER: %s\r\n", __FUNCTION__);
    RtlZeroMemory(Window, sizeof(*Window));

    if (NT_SUCCESS(EnaFindParentBridge(Bus, &BridgeBus, &BridgeSlot)))
    {
        KdGetPciDataByOffset(BridgeBus, BridgeSlot, &Range, ENA_PCI_MEMORY_WINDOW_OFFSET, sizeof(Range));
        if ((Range & 0xFFFF) != 0 && (Range >> 16) != 0)
        {
            Window->Base = (Range & 0xFFFF) << ENA_PCI_WINDOW_SHIFT;
            Window->Limit = (((Range >> 16) << ENA_PCI_WINDOW_SHIFT) | ENA_PCI_WINDOW_GRANULE) + 1;

            ENA_LOG("Bridge aperture memory base: %X\r\n", Window->Base);
            ENA_LOG("Bridge aperture memory limit: %X\r\n", Window->Limit);
            Status = STATUS_SUCCESS;
        }
    }

    ENA_LOG("EXIT[%X]: %s\r\n", Status, __FUNCTION__);
    return Status;
}

static
NTSTATUS
EnaSizeBar(
    _In_ ULONG Bus,
    _In_ ULONG Slot,
    _In_ ULONG Bar,
    _Out_ PENA_BAR_INFO Info)
{
    NTSTATUS Status = STATUS_DEVICE_NOT_READY;
    ULONG Offset = ENA_PCI_BAR_OFFSET + Bar * sizeof(ULONG);
    ULONG Original = 0;
    ULONG Probe = MAXULONG;
    ULONG Value = 0;

    ENA_LOG("ENTER: %s\r\n", __FUNCTION__);
    RtlZeroMemory(Info, sizeof(*Info));

    KdGetPciDataByOffset(Bus, Slot, &Original, Offset, sizeof(Original));
    KdSetPciDataByOffset(Bus, Slot, &Probe, Offset, sizeof(Probe));
    KdGetPciDataByOffset(Bus, Slot, &Value, Offset, sizeof(Value));

    if (Value != 0)
    {
        Info->Flags = (USHORT)(Value & ENA_PCI_BAR_FLAGS);
        Info->Memory = !(Value & ENA_PCI_BAR_IO);
        if (Info->Memory)
        {
            Info->Prefetchable = (Value & ENA_PCI_BAR_PREFETCH) != 0;
            Info->Size = ~(Value & ~ENA_PCI_BAR_FLAGS) + 1;
        }

        KdSetPciDataByOffset(Bus, Slot, &Original, Offset, sizeof(Original));
        Status = STATUS_SUCCESS;
    }

    ENA_LOG("EXIT[%X]: %s\r\n", Status, __FUNCTION__);
    return Status;
}

static
NTSTATUS
EnaTakeFromWindow(
    _In_ ULONG Size,
    _Inout_ PENA_PCI_WINDOW Window,
    _Out_ PULONG Address)
{
    NTSTATUS Status = STATUS_NO_MEMORY;
    ULONG Next;

    ENA_LOG("ENTER: %s\r\n", __FUNCTION__);

    *Address = Window->Base;
    Next = (ULONG)ROUND_TO_PAGES(Size) + Window->Base;
    if (Next <= Window->Limit)
    {
        Window->Base = Next;
        Status = STATUS_SUCCESS;
    }

    ENA_LOG("EXIT[%X]: %s\r\n", Status, __FUNCTION__);
    return Status;
}

/**
 * @brief
 * Places the device BARs in the parent bridge window and maps them.
 *
 * BARs are tried from 2 upwards, wrapping to 0 and 1.
 */
NTSTATUS
EnaAssignBars(
    _Inout_ PENA_ADAPTER Adapter)
{
    PDEBUG_DEVICE_DESCRIPTOR Device = Adapter->KdNet->Device;
    ENA_BAR_INFO Bars[MAXIMUM_DEBUG_BARS];
    ENA_PCI_WINDOW Window = { 0 };
    PHYSICAL_ADDRESS Physical;
    NTSTATUS Status;
    ULONG Attempt;
    ULONG Bar;
    ULONG Address = 0;
    ULONG Size;
    USHORT Command = 0;
    PVOID Mapped;

    ENA_LOG("ENTER: %s\r\n", __FUNCTION__);

    KdGetPciDataByOffset(Device->Bus, Device->Slot, &Command, ENA_PCI_COMMAND_OFFSET, sizeof(Command));
    Command |= ENA_PCI_COMMAND_ENABLE;
    KdSetPciDataByOffset(Device->Bus, Device->Slot, &Command, ENA_PCI_COMMAND_OFFSET, sizeof(Command));

    Status = EnaGetBridgeWindow(Device->Bus, &Window);
    if (!NT_SUCCESS(Status))
        goto Exit;

    for (Attempt = ENA_PCI_FIRST_BAR; Attempt < ENA_PCI_FIRST_BAR + MAXIMUM_DEBUG_BARS; Attempt++)
    {
        Bar = Attempt % MAXIMUM_DEBUG_BARS;
        ENA_LOG("Attempt to map BAR %X\r\n", Bar);

        if (!NT_SUCCESS(EnaSizeBar(Device->Bus, Device->Slot, Bar, &Bars[Bar])))
        {
            ENA_LOG("BAR disabled\r\n");
            continue;
        }

        if (!Bars[Bar].Memory)
        {
            ENA_LOG("BAR not a memory BAR\r\n");
            continue;
        }

        Size = Bars[Bar].Size;
        Status = EnaTakeFromWindow(Size, &Window, &Address);
        if (!NT_SUCCESS(Status))
            goto Exit;

        KdSetPciDataByOffset(Device->Bus, Device->Slot, &Address,
                             ENA_PCI_BAR_OFFSET + Bar * sizeof(ULONG), sizeof(Address));
        ENA_LOG("Wrote %X to the BAR\r\n", Address);

        Physical.QuadPart = Address;
        Mapped = KdMapPhysicalMemory64(Physical, BYTES_TO_PAGES(Size), TRUE);
        if (Mapped == NULL)
        {
            Status = STATUS_NO_MEMORY;
            goto Exit;
        }

        Device->BaseAddress[Bar].TranslatedAddress = Mapped;
        Device->BaseAddress[Bar].Length = Size;
        Device->BaseAddress[Bar].Valid = TRUE;
        Device->BaseAddress[Bar].Type = CmResourceTypeMemory;
    }

    Status = STATUS_SUCCESS;

Exit:
    ENA_LOG("EXIT[%X]: %s\r\n", Status, __FUNCTION__);
    return Status;
}
