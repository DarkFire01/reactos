/*
 * PROJECT:     ReactOS Broadcom KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     KDNET entry points, packet path and family selection
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kdbcm.h"

/* Have the whole image kept across hibernation, early in resume */
#define KDEXT_HIBER_FLAGS   0x10000
#define KDEXT_HIBER_TAG     'endK'

PKDNET_EXTENSIBILITY_IMPORTS KdNetExtensibilityImports;
PKDNET_SHARED_DATA BcmKdNet;

/* The family that claimed the device, kept across a restart */
static const BCM_FAMILY *BcmActiveFamily;

/* Families in the order they get a chance to claim the device */
static const BCM_FAMILY *const BcmFamilies[] =
{
    &Tg3Family,
    &Bnx2Family,
    &Bnx2xFamily,
    &BnxtFamily
};

static ULONG BcmRxGood;
static ULONG BcmRxBad;
static ULONG BcmTxWaitFailures;

/* DEVICE ACCESS **************************************************************/

ULONG
NTAPI
BcmReadConfig32(
    _In_ ULONG Offset)
{
    struct _DEBUG_DEVICE_DESCRIPTOR *Device = BcmKdNet->Device;
    ULONG Value = 0;

    KdGetPciDataByOffset(Device->Bus, Device->Slot, &Value, Offset, sizeof(Value));
    return Value;
}

VOID
NTAPI
BcmWriteConfig32(
    _In_ ULONG Offset,
    _In_ ULONG Value)
{
    struct _DEBUG_DEVICE_DESCRIPTOR *Device = BcmKdNet->Device;

    KdSetPciDataByOffset(Device->Bus, Device->Slot, &Value, Offset, sizeof(Value));
}

ULONG
NTAPI
BcmReadBar32(
    _In_ ULONG Offset)
{
    PUCHAR Base = BcmKdNet->Device->BaseAddress[0].TranslatedAddress;

    return READ_REGISTER_ULONG((PULONG)(Base + Offset));
}

VOID
NTAPI
BcmWriteBar32(
    _In_ ULONG Offset,
    _In_ ULONG Value)
{
    PUCHAR Base = BcmKdNet->Device->BaseAddress[0].TranslatedAddress;

    WRITE_REGISTER_ULONG((PULONG)(Base + Offset), Value);
}

PHYSICAL_ADDRESS
NTAPI
BcmPhysical(
    _In_ PVOID Address)
{
    return KdGetPhysicalAddress(Address);
}

/* PACKET PATH ****************************************************************/

static
NTSTATUS
BcmWaitForTransmit(VOID)
{
    BOOLEAN Done;
    ULONG Tries;

    if (!BcmActiveFamily->PollTransmit(&Done))
        return STATUS_UNSUCCESSFUL;

    for (Tries = BCM_TX_POLL_COUNT; !Done; )
    {
        if (--Tries == 0)
            return STATUS_IO_TIMEOUT;

        KeStallExecutionProcessor(BCM_TX_POLL_US);
        if (!BcmActiveFamily->PollTransmit(&Done))
            return STATUS_UNSUCCESSFUL;
    }

    return STATUS_SUCCESS;
}

static
VOID
NTAPI
BcmShutdownController(
    _In_opt_ PVOID Adapter)
{
    UNREFERENCED_PARAMETER(Adapter);

    if (BcmActiveFamily == NULL)
        return;

    BcmActiveFamily->Shutdown();
    BcmActiveFamily->Stop();
}

static
NTSTATUS
NTAPI
BcmGetRxPacket(
    _In_ PVOID Adapter,
    _Out_ PULONG Handle,
    _Out_ PVOID *Packet,
    _Out_ PULONG Length)
{
    PBCM_CONTEXT Context = Adapter;
    ULONG FrameLength;

    if (Context == NULL || Handle == NULL || Packet == NULL || Length == NULL)
        return STATUS_INVALID_PARAMETER;

    if (!BcmActiveFamily->PollReceive(&FrameLength))
    {
        BcmRxBad++;
        return STATUS_IO_TIMEOUT;
    }

    if (FrameLength == 0)
        return STATUS_IO_TIMEOUT;

    if (!BcmActiveFamily->Receive(Context->RxFrame, sizeof(Context->RxFrame)))
    {
        BcmRxBad++;
        return STATUS_IO_TIMEOUT;
    }

    BcmRxGood++;
    Context->RxLength = FrameLength;
    *Packet = Context->RxFrame;
    *Length = FrameLength;
    *Handle = 0;
    return STATUS_SUCCESS;
}

static
VOID
NTAPI
BcmReleaseRxPacket(
    _In_ PVOID Adapter,
    _In_ ULONG Handle)
{
    PBCM_CONTEXT Context = Adapter;

    UNREFERENCED_PARAMETER(Handle);

    Context->RxLength = 0;
    RtlZeroMemory(Context->RxFrame, sizeof(Context->RxFrame));
}

static
NTSTATUS
NTAPI
BcmGetTxPacket(
    _In_ PVOID Adapter,
    _Out_ PULONG Handle)
{
    PBCM_CONTEXT Context = Adapter;
    NTSTATUS Status;

    if (Context == NULL || Handle == NULL)
        return STATUS_INVALID_PARAMETER;

    if (Context->TxPending != 0)
    {
        Status = BcmWaitForTransmit();
        Context->TxPending = 0;
        if (!NT_SUCCESS(Status))
        {
            BcmTxWaitFailures++;
            return STATUS_IO_TIMEOUT;
        }
    }

    Context->TxLength = sizeof(Context->TxFrame);
    *Handle = BCM_TX_HANDLE;
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
BcmSendTxPacket(
    _In_ PVOID Adapter,
    _In_ ULONG Handle,
    _In_ ULONG Length)
{
    PBCM_CONTEXT Context = Adapter;

    if (Context == NULL || (Handle & BCM_TX_HANDLE) == 0)
        return STATUS_INVALID_PARAMETER;

    if (Length >= 0x10000 || (Handle & BCM_HANDLE_INDEX_MASK) != 0)
        return STATUS_INVALID_PARAMETER;

    Context->TxLength = Length;
    if (!BcmActiveFamily->Transmit(Context->TxFrame, Length))
        return STATUS_UNSUCCESSFUL;

    if (Handle & BCM_TX_ASYNC)
    {
        Context->TxPending = 1;
        return STATUS_SUCCESS;
    }

    Context->TxPending = 0;
    return BcmWaitForTransmit();
}

static
PVOID
NTAPI
BcmGetPacketAddress(
    _In_ PVOID Adapter,
    _In_ ULONG Handle)
{
    PBCM_CONTEXT Context = Adapter;

    if (Handle & BCM_TX_HANDLE)
        return Context->TxFrame;

    return Context->RxFrame;
}

static
ULONG
NTAPI
BcmGetPacketLength(
    _In_ PVOID Adapter,
    _In_ ULONG Handle)
{
    PBCM_CONTEXT Context = Adapter;

    if (Handle & BCM_TX_HANDLE)
        return Context->TxLength;

    return Context->RxLength;
}

/* BRING UP *******************************************************************/

/**
 * @brief Runs one family through the whole bring up sequence.
 *
 * @return STATUS_NO_SUCH_DEVICE when the family does not drive the device,
 * so the caller can offer it to the next one.
 */
static
NTSTATUS
BcmStartFamily(
    _In_ PKDNET_SHARED_DATA KdNet)
{
    const BCM_FAMILY *Family = BcmActiveFamily;
    PBCM_CONTEXT Context = KdNet->Hardware;
    BCM_INIT_PARAMS Params;
    BCM_INIT_INFO Info;
    BCM_INIT_RESULT Result;
    UCHAR Address[6];
    ULONG MemoryLength;
    ULONG LinkSpeed;
    ULONG LinkDuplex;
    ULONG Index;
    BOOLEAN Zero;

    BcmKdNet = KdNet;
    Context->KdNet = KdNet;

    Family->ResetState();
    if (!Family->IsSupported())
    {
        KdNetErrorString = L"This NIC is not supported.";
        return STATUS_NO_SUCH_DEVICE;
    }

    if (!Family->Probe())
    {
        KdNetErrorString = L"UNDI driver failed UndiDriverStart call.";
        goto Fail;
    }

    if (!Family->IsStopped())
    {
        KdNetErrorString = L"UNDI driver not in initial stopped state.";
        goto Fail;
    }

    if (!Family->Start())
    {
        KdNetErrorString = L"UNDI driver failed to start.";
        goto Fail;
    }

    RtlZeroMemory(&Info, sizeof(Info));
    if (!Family->GetInitInfo(&Info))
    {
        KdNetErrorString = L"UNDI driver failed to return initialization information.";
        goto Fail;
    }

    /* Everything past the context header is the driver's, in whole pages */
    MemoryLength = KdNet->Device->Memory.Length;
    if (MemoryLength >= BCM_CONTEXT_HEADER_SIZE)
        MemoryLength -= BCM_CONTEXT_HEADER_SIZE;

    Params.Memory = (PUCHAR)Context + BCM_DRIVER_MEMORY_OFFSET;
    Params.MemoryLength = MemoryLength & ~(PAGE_SIZE - 1);
    Params.TxBufferCount = BCM_FRONT_TX_BUFFERS;
    Params.TxBufferSize = Info.TxBufferSize;
    Params.RxBufferCount = BCM_FRONT_RX_BUFFERS;
    Params.RxBufferSize = Info.RxBufferSize;

    LinkSpeed = 0;
    LinkDuplex = 0;
    Result = Family->Initialize(&Params, &LinkSpeed, &LinkDuplex);
    if (Result != BcmInitSuccess)
    {
        if (Result == BcmInitNoMedia)
            KdNetErrorString = L"No valid link.  The network cable might not be properly connected.";
        else if (Result == BcmInitAlreadyDone)
            KdNetErrorString = L"UNDI driver already initialized!";
        else
            KdNetErrorString = L"UNDI driver failed initialization.";

        goto Fail;
    }

    KdNet->LinkSpeed = LinkSpeed;
    KdNet->LinkDuplex = LinkDuplex;

    if (!Family->DisableInterrupts())
    {
        KdNetErrorString = L"UNDI driver failed to mask interrupts.";
        goto Fail;
    }

    RtlZeroMemory(Address, sizeof(Address));
    if (!Family->GetStationAddress(Address))
    {
        KdNetErrorString = L"UNDI driver failed to return its MAC address.  "
                           L"Using the KDNET generated MAC address.";
        RtlZeroMemory(Address, sizeof(Address));
    }

    Zero = TRUE;
    for (Index = 0; Index < sizeof(Address); Index++)
    {
        if (Address[Index] != 0)
            Zero = FALSE;
    }

    if (!Zero)
    {
        RtlCopyMemory(KdNet->TargetMacAddress, Address, sizeof(Address));
    }
    else if (KdNetErrorString == NULL)
    {
        KdNetErrorString = L"UNDI driver returned a MAC address of zero.  "
                           L"Using the KDNET generated MAC address.";
    }

    if (Family->EnableReceive())
        return STATUS_SUCCESS;

    KdNetErrorString = L"UNDI driver failed to enable packet filtering.";

Fail:
    BcmShutdownController(NULL);
    return STATUS_UNSUCCESSFUL;
}

static
NTSTATUS
NTAPI
BcmInitializeController(
    _In_ PKDNET_SHARED_DATA KdNet)
{
    struct _DEBUG_DEVICE_DESCRIPTOR *Device = KdNet->Device;
    NTSTATUS Status = STATUS_NO_SUCH_DEVICE;
    ULONG Index;

    if (Device->BaseClass != PCI_CLASS_NETWORK_CTLR || Device->VendorID != BCM_PCI_VENDOR_ID)
    {
        KdNetErrorString = L"Not a Broadcom network controller.";
        BcmActiveFamily = NULL;
        return STATUS_NO_SUCH_DEVICE;
    }

    if (BcmActiveFamily != NULL)
    {
        Status = BcmStartFamily(KdNet);
    }
    else
    {
        for (Index = 0; Index < RTL_NUMBER_OF(BcmFamilies); Index++)
        {
            BcmActiveFamily = BcmFamilies[Index];
            Status = BcmStartFamily(KdNet);
            if (Status != STATUS_NO_SUCH_DEVICE)
                break;
        }
    }

    if (!NT_SUCCESS(Status))
    {
        BcmActiveFamily = NULL;
        return Status;
    }

    KdNetErrorString = NULL;
    return Status;
}

/* ENTRY POINTS ***************************************************************/

VOID
NTAPI
KdBcmSetHibernateRange(VOID)
{
    KdSetHiberRange(NULL, KDEXT_HIBER_FLAGS, (PVOID)KdBcmSetHibernateRange, 0, KDEXT_HIBER_TAG);
}

ULONG
NTAPI
KdBcmGetHardwareContextSize(
    _In_ struct _DEBUG_DEVICE_DESCRIPTOR *Device)
{
    ULONG Size = BCM_CONTEXT_SMALL;

    /* The 10G and NetXtreme-E drivers carve much larger rings */
    if (Device->VendorID == BCM_PCI_VENDOR_ID &&
        (Bnx2xIsDeviceId(Device->DeviceID) || BnxtIsDeviceId(Device->DeviceID)))
    {
        Size = BCM_CONTEXT_LARGE;
    }

    return (Size + (BCM_DRIVER_MEMORY_OFFSET + PAGE_SIZE - 1)) & ~(PAGE_SIZE - 1);
}

NTSTATUS
NTAPI
KdInitializeLibrary(
    _In_ PKDNET_EXTENSIBILITY_IMPORTS ImportTable,
    _In_opt_ PCHAR LoaderOptions,
    _Inout_ struct _DEBUG_DEVICE_DESCRIPTOR *Device)
{
    PKDNET_EXTENSIBILITY_EXPORTS Exports;

    UNREFERENCED_PARAMETER(LoaderOptions);

    KdNetExtensibilityImports = ImportTable;
    if (ImportTable == NULL || ImportTable->FunctionCount != KDNET_EXT_IMPORTS)
        return STATUS_INVALID_PARAMETER;

    Exports = ImportTable->Exports;
    if (Exports == NULL || Exports->FunctionCount != KDNET_EXT_EXPORTS)
        return STATUS_INVALID_PARAMETER;

    Exports->KdInitializeController = BcmInitializeController;
    Exports->KdShutdownController = BcmShutdownController;
    Exports->KdSetHibernateRange = KdBcmSetHibernateRange;
    Exports->KdGetRxPacket = BcmGetRxPacket;
    Exports->KdReleaseRxPacket = BcmReleaseRxPacket;
    Exports->KdGetTxPacket = BcmGetTxPacket;
    Exports->KdSendTxPacket = BcmSendTxPacket;
    Exports->KdGetPacketAddress = BcmGetPacketAddress;
    Exports->KdGetPacketLength = BcmGetPacketLength;
    Exports->KdGetHardwareContextSize = KdBcmGetHardwareContextSize;

    if (Device == NULL)
        return STATUS_INVALID_PARAMETER;

    Device->Memory.Length = KdBcmGetHardwareContextSize(Device);
    return STATUS_SUCCESS;
}
