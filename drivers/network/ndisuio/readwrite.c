/*
 * COPYRIGHT:   See COPYING in the top level directory
 * PROJECT:     ReactOS NDIS User I/O driver
 * FILE:        readwrite.c
 * PURPOSE:     Handles IRP_MJ_READ and IRP_MJ_WRITE
 * PROGRAMMERS: Cameron Gutman (cameron.gutman@reactos.org)
 */

#include "ndisuio.h"

#define NDEBUG
#include <debug.h>

static
NTSTATUS
NTAPI
NduCompleteRead(
    _Inout_ PIRP Irp,
    _In_ NTSTATUS Status,
    _In_opt_ PNDISUIO_PACKET_ENTRY Packet)
{
    ULONG Length = 0;

    if (Packet != NULL)
    {
        Length = IoGetCurrentIrpStackLocation(Irp)->Parameters.Read.Length;
        Length = min(Length, Packet->PacketLength);
        RtlCopyMemory(Irp->AssociatedIrp.SystemBuffer, Packet->PacketData, Length);
        ExFreePool(Packet);
    }

    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = Length;
    IoCompleteRequest(Irp, Length ? IO_NETWORK_INCREMENT : IO_NO_INCREMENT);
    return Status;
}

static
VOID
NTAPI
ReadIrpCancel(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp)
{
    UNREFERENCED_PARAMETER(DeviceObject);

    RemoveEntryList(&Irp->Tail.Overlay.ListEntry);
    IoReleaseCancelSpinLock(Irp->CancelIrql);
    NduCompleteRead(Irp, STATUS_CANCELLED, NULL);
}

_Use_decl_annotations_
VOID
NTAPI
NduCancelReads(
    PNDISUIO_ADAPTER_CONTEXT Adapter,
    PFILE_OBJECT FileObject)
{
    LIST_ENTRY Canceled;
    PLIST_ENTRY Entry, Next;
    KIRQL OldIrql;
    PIRP Irp;

    InitializeListHead(&Canceled);
    IoAcquireCancelSpinLock(&OldIrql);
    if (!FileObject)
        Adapter->Stopping = TRUE;

    for (Entry = Adapter->ReadQueue.Flink; Entry != &Adapter->ReadQueue; Entry = Next)
    {
        Next = Entry->Flink;
        Irp = CONTAINING_RECORD(Entry, IRP, Tail.Overlay.ListEntry);
        if (FileObject && IoGetCurrentIrpStackLocation(Irp)->FileObject != FileObject)
            continue;

        IoSetCancelRoutine(Irp, NULL);
        RemoveEntryList(Entry);
        InsertTailList(&Canceled, Entry);
    }
    IoReleaseCancelSpinLock(OldIrql);

    while (!IsListEmpty(&Canceled))
    {
        Entry = RemoveHeadList(&Canceled);
        Irp = CONTAINING_RECORD(Entry, IRP, Tail.Overlay.ListEntry);
        NduCompleteRead(Irp, STATUS_CANCELLED, NULL);
    }
}

_Use_decl_annotations_
NTSTATUS
NTAPI
NduDispatchCleanup(
    PDEVICE_OBJECT DeviceObject,
    PIRP Irp)
{
    PFILE_OBJECT FileObject = IoGetCurrentIrpStackLocation(Irp)->FileObject;

    UNREFERENCED_PARAMETER(DeviceObject);
    if (FileObject->FsContext)
        NduCancelReads(FileObject->FsContext, FileObject);

    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
VOID
NTAPI
NduQueuePacket(
    PNDISUIO_ADAPTER_CONTEXT Adapter,
    PNDISUIO_PACKET_ENTRY Packet)
{
    PLIST_ENTRY Entry;
    PIRP Irp;
    KIRQL OldIrql;

    IoAcquireCancelSpinLock(&OldIrql);
    if (Adapter->Stopping)
    {
        IoReleaseCancelSpinLock(OldIrql);
        ExFreePool(Packet);
        return;
    }

    if (IsListEmpty(&Adapter->ReadQueue))
    {
        InsertTailList(&Adapter->PacketList, &Packet->ListEntry);
        IoReleaseCancelSpinLock(OldIrql);
        return;
    }

    Entry = RemoveHeadList(&Adapter->ReadQueue);
    Irp = CONTAINING_RECORD(Entry, IRP, Tail.Overlay.ListEntry);
    IoSetCancelRoutine(Irp, NULL);
    IoReleaseCancelSpinLock(OldIrql);
    NduCompleteRead(Irp, STATUS_SUCCESS, Packet);
}

_Use_decl_annotations_
NTSTATUS
NTAPI
NduDispatchRead(
    PDEVICE_OBJECT DeviceObject,
    PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    PNDISUIO_ADAPTER_CONTEXT Adapter;
    PNDISUIO_OPEN_ENTRY Open;
    PNDISUIO_PACKET_ENTRY Packet = NULL;
    PLIST_ENTRY Entry;
    KIRQL OldIrql;
    NTSTATUS Status;

    ASSERT(DeviceObject == GlobalDeviceObject);

    IoAcquireCancelSpinLock(&OldIrql);
    Adapter = Stack->FileObject->FsContext;
    Open = Stack->FileObject->FsContext2;
    if (!Adapter || Adapter->Stopping || !Open)
        Status = STATUS_DEVICE_NOT_CONNECTED;
    else if (Open->WriteOnly)
        Status = STATUS_INVALID_PARAMETER;
    else if (Irp->Cancel)
        Status = STATUS_CANCELLED;
    else if (Stack->Parameters.Read.Length == 0)
        Status = STATUS_SUCCESS;
    else if (!IsListEmpty(&Adapter->PacketList))
    {
        Entry = RemoveHeadList(&Adapter->PacketList);
        Packet = CONTAINING_RECORD(Entry, NDISUIO_PACKET_ENTRY, ListEntry);
        Status = STATUS_SUCCESS;
    }
    else
    {
        IoMarkIrpPending(Irp);
        IoSetCancelRoutine(Irp, ReadIrpCancel);
        InsertTailList(&Adapter->ReadQueue, &Irp->Tail.Overlay.ListEntry);
        IoReleaseCancelSpinLock(OldIrql);
        return STATUS_PENDING;
    }
    IoReleaseCancelSpinLock(OldIrql);
    return NduCompleteRead(Irp, Status, Packet);
}

NTSTATUS
NTAPI
NduDispatchWrite(PDEVICE_OBJECT DeviceObject,
                 PIRP Irp)
{
    PIO_STACK_LOCATION IrpSp = IoGetCurrentIrpStackLocation(Irp);
    PNDISUIO_ADAPTER_CONTEXT AdapterContext = IrpSp->FileObject->FsContext;
    PNDIS_PACKET Packet;
    NDIS_STATUS Status;
    ULONG BytesCopied = 0;

    ASSERT(DeviceObject == GlobalDeviceObject);

    /* Create a packet and buffer descriptor for this user buffer */
    Packet = CreatePacketFromPoolBuffer(AdapterContext,
                                        Irp->AssociatedIrp.SystemBuffer,
                                        IrpSp->Parameters.Write.Length);
    if (Packet)
    {
        /* Send it via NDIS */
        NdisSend(&Status,
                 AdapterContext->BindingHandle,
                 Packet);

        /* Wait for the send */
        if (Status == NDIS_STATUS_PENDING)
        {
            KeWaitForSingleObject(&AdapterContext->AsyncEvent,
                                  Executive,
                                  KernelMode,
                                  FALSE,
                                  NULL);
            Status = AdapterContext->AsyncStatus;
        }

        /* Check if it succeeded */
        if (Status == NDIS_STATUS_SUCCESS)
            BytesCopied = IrpSp->Parameters.Write.Length;

        CleanupAndFreePacket(Packet, FALSE);
    }
    else
    {
        /* No memory */
        Status = STATUS_NO_MEMORY;
    }

    /* Complete the IRP */
    Irp->IoStatus.Status = Status;
    Irp->IoStatus.Information = BytesCopied;
    IoCompleteRequest(Irp, IO_NETWORK_INCREMENT);

    return Status;
}
