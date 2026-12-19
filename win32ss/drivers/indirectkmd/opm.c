/*
 * PROJECT:     ReactOS Indirect Display Kernel-Mode Driver
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     I2C, OPM, SRM and Miracast forwarding
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "indirectkmd.h"

#define NDEBUG
#include <debug.h>

#define IKMD_OPM_INFO_SIZE              0x1000

NTSTATUS
NTAPI
IkmdI2cTransmit(
    _In_ PVOID Context,
    _In_ ULONG ChildUid,
    _In_ ULONG Address,
    _In_ ULONG DataLength,
    _In_reads_bytes_(DataLength) PVOID Data)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(Context);
    PIKMD_KMSG_I2C_TRANSMIT Message;
    ULONG Size;
    NTSTATUS Status;

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    if (!Device->I2cSupport)
        return STATUS_NOT_SUPPORTED;

    Size = FIELD_OFFSET(IKMD_KMSG_I2C_TRANSMIT, Data) + DataLength;
    if (Size == 0)
        return STATUS_NO_MEMORY;

    Message = ExAllocatePool2(POOL_FLAG_PAGED, Size, IKMD_MSG_TAG);
    if (!Message)
        return STATUS_NO_MEMORY;

    Message->Header.Type = IkmdKMsgI2cTransmit;
    Message->TargetIndex = ChildUid - IKMD_CHILD_UID_BASE;
    Message->Address = Address;
    Message->DataLength = DataLength;
    RtlCopyMemory(Message->Data, Data, DataLength);

    Status = IkmdSendSyncMessage(Device, Size, Message, 0, NULL, Device->TimeoutI2c);

    ExFreePoolWithTag(Message, IKMD_MSG_TAG);
    return Status;
}

NTSTATUS
NTAPI
IkmdI2cReceive(
    _In_ PVOID Context,
    _In_ ULONG ChildUid,
    _In_ ULONG Address,
    _In_ ULONG Flags,
    _In_ ULONG DataLength,
    _Out_writes_bytes_(DataLength) PVOID Data)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(Context);
    IKMD_KMSG_I2C_RECEIVE Message;

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    if (!Device->I2cSupport)
        return STATUS_NOT_SUPPORTED;

    RtlZeroMemory(&Message, sizeof(Message));
    Message.Header.Type = IkmdKMsgI2cReceive;
    Message.TargetIndex = ChildUid - IKMD_CHILD_UID_BASE;
    Message.Address = Address;
    Message.Flags = Flags;
    Message.DataLength = DataLength;

    return IkmdSendSyncMessage(Device, sizeof(Message), &Message, DataLength, Data, Device->TimeoutI2c);
}

NTSTATUS
NTAPI
IkmdI2cTransmitReceive(
    _In_ PVOID Context,
    _In_ ULONG ChildUid,
    _In_ ULONG TransmitAddress,
    _In_ ULONG TransmitLength,
    _In_reads_bytes_(TransmitLength) PVOID TransmitData,
    _In_ ULONG ReceiveAddress,
    _In_ ULONG ReceiveFlags,
    _In_ ULONG ReceiveLength,
    _Out_writes_bytes_(ReceiveLength) PVOID ReceiveData)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(Context);
    PIKMD_KMSG_I2C_TRANSMIT_RECEIVE Message;
    ULONG Size;
    NTSTATUS Status;

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    if (!Device->I2cSupport)
        return STATUS_NOT_SUPPORTED;

    /* Without atomic support the host sees two separate transactions */
    if (!Device->AtomicI2cSupport)
    {
        Status = IkmdI2cTransmit(Context, ChildUid, TransmitAddress, TransmitLength, TransmitData);
        if (!NT_SUCCESS(Status))
            return Status;

        return IkmdI2cReceive(Context, ChildUid, ReceiveAddress, ReceiveFlags, ReceiveLength, ReceiveData);
    }

    Size = FIELD_OFFSET(IKMD_KMSG_I2C_TRANSMIT_RECEIVE, Data) + TransmitLength;
    if (Size == 0)
        return STATUS_NO_MEMORY;

    Message = ExAllocatePool2(POOL_FLAG_PAGED, Size, IKMD_MSG_TAG);
    if (!Message)
        return STATUS_NO_MEMORY;

    Message->Header.Type = IkmdKMsgI2cTransmitReceive;
    Message->TargetIndex = ChildUid - IKMD_CHILD_UID_BASE;
    Message->ReceiveAddress = ReceiveAddress;
    Message->ReceiveFlags = ReceiveFlags;
    Message->TransmitAddress = TransmitAddress;
    Message->TransmitLength = TransmitLength;
    RtlCopyMemory(Message->Data, TransmitData, TransmitLength);

    Status = IkmdSendSyncMessage(Device, Size, Message, ReceiveLength, ReceiveData, Device->TimeoutI2c);

    ExFreePoolWithTag(Message, IKMD_MSG_TAG);
    return Status;
}

NTSTATUS
NTAPI
IkmdOpmGetCertificateSize(
    _In_ PVOID Context,
    _In_ DXGKMDT_CERTIFICATE_TYPE CertificateType,
    _Out_ PULONG CertificateSize)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(Context);
    IKMD_KMSG_OPM_CERT_SIZE Message;
    ULONG Size = 0;
    NTSTATUS Status;

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    RtlZeroMemory(&Message, sizeof(Message));
    Message.Header.Type = IkmdKMsgOpmGetCertificateSize;
    Message.CertificateType = CertificateType;

    Status = IkmdSendSyncMessage(Device, sizeof(Message), &Message, sizeof(Size), &Size, Device->TimeoutOpm);
    if (NT_SUCCESS(Status))
        *CertificateSize = Size;

    return Status;
}

NTSTATUS
NTAPI
IkmdOpmGetCertificate(
    _In_ PVOID Context,
    _In_ DXGKMDT_CERTIFICATE_TYPE CertificateType,
    _In_ ULONG CertificateSize,
    _Out_writes_bytes_(CertificateSize) PVOID Certificate)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(Context);
    IKMD_KMSG_OPM_CERT Message;

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    RtlZeroMemory(&Message, sizeof(Message));
    Message.Header.Type = IkmdKMsgOpmGetCertificate;
    Message.CertificateType = CertificateType;
    Message.CertificateSize = CertificateSize;

    return IkmdSendSyncMessage(Device, sizeof(Message), &Message, CertificateSize, Certificate, Device->TimeoutOpm);
}

NTSTATUS
NTAPI
IkmdOpmCreateProtectedOutput(
    _In_ PVOID Context,
    _In_ ULONG ChildUid,
    _In_ DXGKMDT_OPM_VIDEO_OUTPUT_SEMANTICS Semantics,
    _Out_ PHANDLE ProtectedOutput)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(Context);
    IKMD_KMSG_OPM_CREATE Message;
    HANDLE Handle = NULL;
    NTSTATUS Status;

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    RtlZeroMemory(&Message, sizeof(Message));
    Message.Header.Type = IkmdKMsgOpmCreateProtectedOutput;
    Message.TargetIndex = ChildUid - IKMD_CHILD_UID_BASE;
    Message.Semantics = Semantics;

    Status = IkmdSendSyncMessage(Device, sizeof(Message), &Message, sizeof(Handle), &Handle, Device->TimeoutOpm);
    if (NT_SUCCESS(Status))
        *ProtectedOutput = Handle;

    return Status;
}

NTSTATUS
NTAPI
IkmdOpmGetRandomNumber(
    _In_ PVOID Context,
    _In_ HANDLE ProtectedOutput,
    _Out_ PDXGKMDT_OPM_RANDOM_NUMBER RandomNumber)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(Context);
    IKMD_KMSG_OPM_HANDLE Message;
    DXGKMDT_OPM_RANDOM_NUMBER Random;
    NTSTATUS Status;

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    RtlZeroMemory(&Message, sizeof(Message));
    RtlZeroMemory(&Random, sizeof(Random));
    Message.Header.Type = IkmdKMsgOpmGetRandomNumber;
    Message.ProtectedOutput = ProtectedOutput;

    Status = IkmdSendSyncMessage(Device, sizeof(Message), &Message, sizeof(Random), &Random, Device->TimeoutOpm);
    if (NT_SUCCESS(Status))
        *RandomNumber = Random;

    return Status;
}

NTSTATUS
NTAPI
IkmdOpmSetSigningKey(
    _In_ PVOID Context,
    _In_ HANDLE ProtectedOutput,
    _In_ CONST DXGKMDT_OPM_ENCRYPTED_PARAMETERS *Parameters)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(Context);
    IKMD_KMSG_OPM_SIGNING_KEY Message;

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    RtlZeroMemory(&Message, sizeof(Message));
    Message.Header.Type = IkmdKMsgOpmSetSigningKey;
    Message.ProtectedOutput = ProtectedOutput;
    Message.Parameters = *Parameters;

    return IkmdSendSyncMessage(Device, sizeof(Message), &Message, 0, NULL, Device->TimeoutOpm);
}

NTSTATUS
NTAPI
IkmdOpmGetInformation(
    _In_ PVOID Context,
    _In_ HANDLE ProtectedOutput,
    _In_ CONST DXGKMDT_OPM_GET_INFO_PARAMETERS *Parameters,
    _Out_ PDXGKMDT_OPM_REQUESTED_INFORMATION Information)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(Context);
    PIKMD_KMSG_OPM_GET_INFO Message;
    PVOID Reply;
    NTSTATUS Status;

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    Message = ExAllocatePool2(POOL_FLAG_PAGED, sizeof(*Message), IKMD_TAG);
    Reply = ExAllocatePool2(POOL_FLAG_PAGED, IKMD_OPM_INFO_SIZE, IKMD_TAG);
    if (!Message || !Reply)
    {
        Status = STATUS_NO_MEMORY;
        goto Exit;
    }

    Message->Header.Type = IkmdKMsgOpmGetInformation;
    Message->ProtectedOutput = ProtectedOutput;
    Message->Parameters = *Parameters;

    Status = IkmdSendSyncMessage(Device, sizeof(*Message), Message, IKMD_OPM_INFO_SIZE, Reply, Device->TimeoutOpm);
    if (NT_SUCCESS(Status))
        RtlCopyMemory(Information, Reply, IKMD_OPM_INFO_SIZE);

Exit:
    if (Message)
        ExFreePoolWithTag(Message, IKMD_TAG);
    if (Reply)
        ExFreePoolWithTag(Reply, IKMD_TAG);
    return Status;
}

NTSTATUS
NTAPI
IkmdOpmGetCoppInformation(
    _In_ PVOID Context,
    _In_ HANDLE ProtectedOutput,
    _In_ PVOID Parameters,
    _Out_ PDXGKMDT_OPM_REQUESTED_INFORMATION Information)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(ProtectedOutput);
    UNREFERENCED_PARAMETER(Parameters);
    UNREFERENCED_PARAMETER(Information);

    PAGED_CODE();

    return STATUS_NOT_IMPLEMENTED;
}

NTSTATUS
NTAPI
IkmdOpmConfigure(
    _In_ PVOID Context,
    _In_ HANDLE ProtectedOutput,
    _In_ CONST DXGKMDT_OPM_CONFIGURE_PARAMETERS *Parameters,
    _In_ ULONG AdditionalSize,
    _In_reads_bytes_(AdditionalSize) PVOID Additional)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(Context);
    PIKMD_KMSG_OPM_CONFIGURE Message;
    ULONG Size;
    NTSTATUS Status;

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    if (AdditionalSize > MAXULONG - sizeof(*Message))
        return STATUS_INTEGER_OVERFLOW;

    Size = sizeof(*Message) + AdditionalSize;
    Message = ExAllocatePool2(POOL_FLAG_PAGED, Size, IKMD_TAG);
    if (!Message)
        return STATUS_NO_MEMORY;

    Message->Header.Type = IkmdKMsgOpmConfigure;
    Message->ProtectedOutput = ProtectedOutput;
    Message->Parameters = *Parameters;
    Message->AdditionalParametersSize = AdditionalSize;
    RtlCopyMemory(Message->AdditionalParameters, Additional, AdditionalSize);

    Status = IkmdSendSyncMessage(Device, Size, Message, 0, NULL, Device->TimeoutOpm);

    ExFreePoolWithTag(Message, IKMD_TAG);
    return Status;
}

NTSTATUS
NTAPI
IkmdOpmDestroyProtectedOutput(
    _In_ PVOID Context,
    _In_ HANDLE ProtectedOutput)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(Context);
    IKMD_KMSG_OPM_HANDLE Message;

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    RtlZeroMemory(&Message, sizeof(Message));
    Message.Header.Type = IkmdKMsgOpmDestroyProtectedOutput;
    Message.ProtectedOutput = ProtectedOutput;

    return IkmdSendSyncMessage(Device, sizeof(Message), &Message, 0, NULL, Device->TimeoutOpm);
}

NTSTATUS
NTAPI
IkmdIddGetOpmMftContext(
    _In_ PVOID Context,
    _In_ ULONG ChildUid,
    _Out_ PULONGLONG MftContext)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(Context);
    ULONG Index = ChildUid - IKMD_CHILD_UID_BASE;
    NTSTATUS Status = STATUS_SUCCESS;

    PAGED_CODE();

    if (!Device)
        return STATUS_INVALID_PARAMETER;

    ExEnterCriticalRegionAndAcquireResourceShared(&Device->Lock);

    if (!Device->ChannelReady)
        Status = STATUS_NOT_SUPPORTED;
    else if (Index >= Device->NumOutputs)
        Status = STATUS_INVALID_PARAMETER;
    else
        *MftContext = Device->Targets[Index].OpmContext;

    ExReleaseResourceAndLeaveCriticalRegion(&Device->Lock);
    return Status;
}

NTSTATUS
NTAPI
IkmdHandleSetSrmList(
    _In_ PIKMD_DEVICE Device,
    _In_ CONST IKMD_UREQ_SRM *Request)
{
    PVOID Buffer;
    NTSTATUS Status;

    if (!Request->BufferSize || !Request->Buffer)
        return STATUS_INVALID_PARAMETER;

    Buffer = ExAllocatePool2(POOL_FLAG_PAGED, Request->BufferSize, IKMD_TAG);
    if (!Buffer)
        return STATUS_NO_MEMORY;

    Status = IkmdCopyFromUser(Buffer, Request->BufferSize, Request->Buffer);
    if (NT_SUCCESS(Status))
        Status = Device->Idd.OpmSetSrmList(Device->Idd.Context, Request->BufferSize, Buffer);

    ExFreePoolWithTag(Buffer, IKMD_TAG);
    return Status;
}

NTSTATUS
NTAPI
IkmdHandleGetSrmListVersion(
    _In_ PIKMD_DEVICE Device,
    _In_ CONST IKMD_UREQ_SRM *Request,
    _Out_ PULONG Reply)
{
    PVOID Buffer = NULL;
    ULONG Requested = Request->BufferSize;
    ULONG_PTR Size = Requested;
    NTSTATUS Status;

    if (Requested)
    {
        Buffer = ExAllocatePool2(POOL_FLAG_PAGED, Requested, IKMD_TAG);
        if (!Buffer)
            return STATUS_NO_MEMORY;
    }

    /* dxgkrnl updates the size to what the version blob needs */
    Status = Device->Idd.OpmGetSrmListVersion(Device->Idd.Context, (PULONG)&Size, Buffer);

    if (Requested && (ULONG)Size > Requested)
    {
        Status = STATUS_INVALID_BUFFER_SIZE;
    }
    else
    {
        *Reply = (ULONG)Size;
        if (NT_SUCCESS(Status) && Requested)
            Status = IkmdCopyToUser(Buffer, (ULONG)Size, Request->Buffer);
    }

    if (Buffer)
        ExFreePoolWithTag(Buffer, IKMD_TAG);
    return Status;
}

NTSTATUS
NTAPI
IkmdMiracastQueryCaps(
    _In_ PVOID Context,
    _In_ ULONG CapsSize,
    _Out_ DXGK_MIRACAST_CAPS *Caps)
{
    UNREFERENCED_PARAMETER(Context);

    PAGED_CODE();

    if (!Caps || CapsSize < sizeof(*Caps))
        return STATUS_INVALID_PARAMETER;

    /* No Miracast session support beyond the IddCx path */
    RtlZeroMemory(Caps, sizeof(*Caps));
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
IkmdMiracastCreateContext(
    _In_ PVOID Context,
    _In_ DXGK_MIRACAST_DISPLAY_CALLBACKS *Callbacks,
    _Out_ PVOID *MiracastContext,
    _Out_ PULONG TargetId)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(Context);

    PAGED_CODE();

    if (!Device || !Callbacks || !MiracastContext || !TargetId)
        return STATUS_INVALID_PARAMETER;

    if (Device->MiracastActive)
        return STATUS_NOT_SUPPORTED;

    Device->MiracastCallbacks = *Callbacks;
    Device->MiracastActive = TRUE;
    Device->ChannelReady = TRUE;

    *MiracastContext = IKMD_MIRACAST_CONTEXT;
    *TargetId = IKMD_CHILD_UID_BASE;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
IkmdMiracastIoControl(
    _In_ PVOID Context,
    _In_ PVOID MiracastContext,
    _In_ ULONG InputSize,
    _In_ PVOID Input,
    _In_ ULONG OutputSize,
    _Out_ PVOID Output,
    _Out_ PULONG BytesReturned)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(InputSize);
    UNREFERENCED_PARAMETER(Input);
    UNREFERENCED_PARAMETER(OutputSize);
    UNREFERENCED_PARAMETER(Output);
    UNREFERENCED_PARAMETER(BytesReturned);

    PAGED_CODE();

    if (MiracastContext != IKMD_MIRACAST_CONTEXT)
        return STATUS_INVALID_PARAMETER_2;

    return STATUS_NOT_SUPPORTED;
}

VOID
NTAPI
IkmdMiracastDestroyContext(
    _In_ PVOID Context,
    _In_ PVOID MiracastContext)
{
    PIKMD_DEVICE Device = IkmdDeviceFromContext(Context);

    PAGED_CODE();

    if (!Device || MiracastContext != IKMD_MIRACAST_CONTEXT)
        return;

    if (Device->MiracastMonitorConnected &&
        (!NT_SUCCESS(IkmdHandleMonitorDisconnect(Device, 0)) || Device->MiracastMonitorConnected))
    {
        DPRINT1("Miracast monitor still connected on teardown\n");
    }

    Device->MiracastActive = FALSE;
    Device->ChannelReady = FALSE;
}
