/*
 * PROJECT:     ReactOS Fungible KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Admin queue and controller commands
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kdfun.h"

typedef struct _FUN_ERRNO_STATUS
{
    UCHAR Errno;
    NTSTATUS Status;
} FUN_ERRNO_STATUS;

/* Firmware reports Linux errno values in the response ret byte */
static const FUN_ERRNO_STATUS FunErrnoTable[] =
{
    { 1,   STATUS_ACCESS_DENIED },
    { 2,   STATUS_NOT_FOUND },
    { 3,   STATUS_NOT_FOUND },
    { 5,   STATUS_IO_DEVICE_ERROR },
    { 6,   STATUS_NO_SUCH_DEVICE },
    { 7,   STATUS_BUFFER_OVERFLOW },
    { 8,   STATUS_INVALID_IMAGE_FORMAT },
    { 11,  STATUS_RETRY },
    { 12,  STATUS_NO_MEMORY },
    { 13,  STATUS_ACCESS_DENIED },
    { 16,  STATUS_DEVICE_BUSY },
    { 17,  STATUS_OBJECT_NAME_COLLISION },
    { 19,  STATUS_NO_SUCH_DEVICE },
    { 22,  STATUS_INVALID_PARAMETER },
    { 38,  STATUS_NOT_IMPLEMENTED },
    { 71,  STATUS_PROTOCOL_NOT_SUPPORTED },
    { 77,  STATUS_INVALID_HANDLE },
    { 91,  STATUS_PROTOCOL_NOT_SUPPORTED },
    { 92,  STATUS_PROTOCOL_NOT_SUPPORTED },
    { 93,  STATUS_PROTOCOL_NOT_SUPPORTED },
    { 95,  STATUS_NOT_SUPPORTED },
    { 97,  STATUS_INVALID_ADDRESS },
    { 98,  STATUS_ADDRESS_ALREADY_EXISTS },
    { 99,  STATUS_INSTANCE_NOT_AVAILABLE },
    { 101, STATUS_NETWORK_UNREACHABLE },
    { 104, STATUS_CONNECTION_RESET },
    { 106, STATUS_CONNECTION_IN_USE },
    { 107, STATUS_CONNECTION_DISCONNECTED },
    { 110, STATUS_IO_TIMEOUT },
    { 111, STATUS_CONNECTION_REFUSED },
    { 160, STATUS_IO_TIMEOUT },
    { 161, STATUS_IO_TIMEOUT },
    { 162, STATUS_IO_TIMEOUT },
    { 163, STATUS_IO_TIMEOUT },
    { 164, STATUS_IO_TIMEOUT },
    { 165, STATUS_INVALID_NETWORK_RESPONSE },
};

static
NTSTATUS
FunErrnoToStatus(
    _In_ ULONG Errno)
{
    ULONG i;

    if (Errno == 0)
        return STATUS_SUCCESS;

    for (i = 0; i < RTL_NUMBER_OF(FunErrnoTable); i++)
    {
        if (FunErrnoTable[i].Errno == Errno)
            return FunErrnoTable[i].Status;
    }

    return STATUS_UNSUCCESSFUL;
}

PULONG
FunDoorbell(
    _In_ PFUN_ADAPTER Adapter,
    _In_ ULONG Index)
{
    return (PULONG)(Adapter->Bar + FUN_REG_DOORBELLS) + Index * Adapter->DoorbellStride;
}

static
VOID
FunHandleAdminEvent(
    _Inout_ PFUN_ADAPTER Adapter,
    _In_ PFUN_ADMIN_CQE Cqe)
{
    PFUN_PORT_EVENT Event = &Cqe->Event;

    if (Event->Header.Op != FUN_ADMIN_OP_PORT ||
        Event->SubOp != FUN_ADMIN_SUBOP_NOTIFY ||
        RtlUshortByteSwap(Event->PortId) != FUN_PORT_ID)
    {
        return;
    }

    if (((Event->LinkState | Event->MissedEvents) & FUN_PORT_FLAG_MAC_UP) == 0)
        return;

    /* kdnet treats a nonzero duplex as link up */
    Adapter->KdNet->LinkSpeed = RtlUlongByteSwap(Event->Speed) * FUN_PORT_SPEED_UNIT_MBPS;
    Adapter->KdNet->LinkDuplex = 1;
}

NTSTATUS
FunAdminPoll(
    _Inout_ PFUN_ADAPTER Adapter,
    _Out_writes_bytes_opt_(ResponseLength) PVOID Response,
    _In_ ULONG ResponseLength,
    _In_ ULONG Polls,
    _Out_opt_ PULONG Ret)
{
    NTSTATUS Status = STATUS_IO_TIMEOUT;
    USHORT Head = Adapter->AdminCqHead;
    PFUN_ADMIN_CQE Cqe;
    ULONG Length;

    while (Polls != 0)
    {
        Cqe = &Adapter->AdminCq[Head];

        if ((RtlUshortByteSwap(Cqe->Info.SfPhase) & FUN_CQE_PHASE) != Adapter->AdminCqPhase)
        {
            /* Stop once the ring drains after a completion */
            if (NT_SUCCESS(Status))
                break;

            KeStallExecutionProcessor(FUN_ADMIN_POLL_US);
            Polls--;
            continue;
        }

        KeMemoryBarrier();

        if (Cqe->Info.SqHead == FUN_CQE_EVENT_SQHD)
        {
            FunHandleAdminEvent(Adapter, Cqe);
        }
        else
        {
            if (Ret != NULL)
                *Ret = Cqe->Header.Ret;

            if (Response != NULL)
            {
                Length = min((ULONG)Cqe->Header.Len8 * 8, ResponseLength);
                RtlCopyMemory(Response, Cqe, Length);
            }

            Status = STATUS_SUCCESS;
        }

        if (++Head >= FUN_ADMIN_DEPTH)
        {
            Head = 0;
            Adapter->AdminCqPhase ^= 1;
        }
    }

    if (Head != Adapter->AdminCqHead)
    {
        Adapter->AdminCqHead = Head;
        WRITE_REGISTER_ULONG(Adapter->AdminCqDoorbell, Head);
    }

    return Status;
}

NTSTATUS
FunAdminSubmit(
    _Inout_ PFUN_ADAPTER Adapter,
    _In_ PVOID Request,
    _Out_writes_bytes_opt_(ResponseLength) PVOID Response,
    _In_ ULONG ResponseLength)
{
    PFUN_ADMIN_HEADER Header = Request;
    ULONG Csts;
    ULONG Length;
    ULONG Ret;
    NTSTATUS Status;

    if (Adapter->AdminDisabled)
        return STATUS_IO_DEVICE_ERROR;

    Csts = READ_REGISTER_ULONG((PULONG)(Adapter->Bar + FUN_REG_CSTS));
    if ((Csts & FUN_CSTS_FATAL) || !(Csts & FUN_CSTS_READY))
    {
        KdNetErrorString = (PWCHAR)L"Admin queue not accepting commands";
        Adapter->AdminDisabled = TRUE;
        return STATUS_IO_DEVICE_ERROR;
    }

    Length = (ULONG)Header->Len8 * 8;
    if (Length > FUN_ADMIN_ENTRY_SIZE)
    {
        KdNetErrorString = (PWCHAR)L"Admin command too large";
        return STATUS_BUFFER_OVERFLOW;
    }

    RtlCopyMemory(&Adapter->AdminSq[Adapter->AdminSqTail], Request, Length);
    Adapter->AdminSqTail = (Adapter->AdminSqTail + 1) % FUN_ADMIN_DEPTH;
    WRITE_REGISTER_ULONG(Adapter->AdminSqDoorbell, Adapter->AdminSqTail);

    Ret = 0;
    Status = FunAdminPoll(Adapter, Response, ResponseLength, FUN_ADMIN_DEFAULT_POLLS, &Ret);
    if (!NT_SUCCESS(Status))
    {
        KdNetErrorString = (PWCHAR)L"Admin command timed out";
        Adapter->AdminDisabled = TRUE;
        return Status;
    }

    return FunErrnoToStatus(Ret);
}

static
NTSTATUS
FunCheckReady(
    _In_ PFUN_ADAPTER Adapter,
    _In_ ULONG Expected)
{
    ULONG Csts;

    Csts = READ_REGISTER_ULONG((PULONG)(Adapter->Bar + FUN_REG_CSTS));
    if (Csts == FUN_CSTS_UNREADABLE)
    {
        KdNetErrorString = (PWCHAR)L"Could not read CSTS";
        return STATUS_IO_DEVICE_ERROR;
    }

    return ((Csts & FUN_CSTS_READY) == Expected) ? STATUS_SUCCESS : STATUS_DEVICE_NOT_READY;
}

NTSTATUS
FunSetControllerEnable(
    _Inout_ PFUN_ADAPTER Adapter,
    _In_ ULONG From,
    _In_ ULONG To)
{
    NTSTATUS Status;
    ULONG Poll;

    Status = FunCheckReady(Adapter, From);
    if (Status != STATUS_SUCCESS)
        return Status;

    Adapter->ControllerConfig = (Adapter->ControllerConfig & ~FUN_CC_ENABLE) | (To & FUN_CC_ENABLE);
    WRITE_REGISTER_ULONG((PULONG)(Adapter->Bar + FUN_REG_CC), Adapter->ControllerConfig);

    for (Poll = 0; Poll < Adapter->ReadyPolls; Poll++)
    {
        Status = FunCheckReady(Adapter, To);
        if (Status != STATUS_DEVICE_NOT_READY)
            return Status;

        KeStallExecutionProcessor(FUN_READY_POLL_US);
    }

    KdNetErrorString = (PWCHAR)L"CSTS.RDY did not reach target value";
    return STATUS_IO_TIMEOUT;
}

NTSTATUS
FunStartAdminQueue(
    _Inout_ PFUN_ADAPTER Adapter)
{
    PHYSICAL_ADDRESS SqAddress;
    PHYSICAL_ADDRESS CqAddress;

    Adapter->AdminCqPhase = 1;
    Adapter->AdminCqDoorbell = FunDoorbell(Adapter, FUN_DB_ADMIN_CQ);
    Adapter->AdminSqDoorbell = FunDoorbell(Adapter, FUN_DB_ADMIN_SQ);

    SqAddress = KdGetPhysicalAddress(Adapter->AdminSq);
    CqAddress = KdGetPhysicalAddress(Adapter->AdminCq);

    WRITE_REGISTER_ULONG((PULONG)(Adapter->Bar + FUN_REG_AQA), FUN_AQA_VALUE);
    WRITE_REGISTER_ULONG64((PULONG64)(Adapter->Bar + FUN_REG_ASQ), SqAddress.QuadPart);
    WRITE_REGISTER_ULONG64((PULONG64)(Adapter->Bar + FUN_REG_ACQ), CqAddress.QuadPart);

    return FunSetControllerEnable(Adapter, 0, 1);
}

static
VOID
FunInitHeader(
    _Out_ PFUN_ADMIN_HEADER Header,
    _In_ UCHAR Op,
    _In_ ULONG Size)
{
    Header->Op = Op;
    Header->Len8 = (UCHAR)(Size / 8);
}

NTSTATUS
FunDestroyObject(
    _Inout_ PFUN_ADAPTER Adapter,
    _In_ UCHAR Op,
    _In_ ULONG Id)
{
    FUN_SIMPLE_REQUEST Request;

    RtlZeroMemory(&Request, sizeof(Request));
    FunInitHeader(&Request.Header, Op, sizeof(Request));
    Request.Sub.SubOp = FUN_ADMIN_SUBOP_DESTROY;
    Request.Sub.Id = RtlUlongByteSwap(Id);

    return FunAdminSubmit(Adapter, &Request, NULL, 0);
}

NTSTATUS
FunBindObjects(
    _Inout_ PFUN_ADAPTER Adapter,
    _In_ UCHAR FirstType,
    _In_ ULONG FirstId,
    _In_ UCHAR SecondType,
    _In_ ULONG SecondId)
{
    FUN_BIND_REQUEST Request;

    RtlZeroMemory(&Request, sizeof(Request));
    FunInitHeader(&Request.Header, FUN_ADMIN_OP_BIND, sizeof(Request));
    Request.Entry[0].Type = FirstType;
    Request.Entry[0].Id = RtlUlongByteSwap(FirstId);
    Request.Entry[1].Type = SecondType;
    Request.Entry[1].Id = RtlUlongByteSwap(SecondId);

    return FunAdminSubmit(Adapter, &Request, NULL, 0);
}

NTSTATUS
FunCreateSq(
    _Inout_ PFUN_ADAPTER Adapter,
    _In_ USHORT Flags,
    _In_ ULONG Id,
    _In_ UCHAR EntrySizeLog2,
    _In_ ULONG64 RingAddress,
    _In_ ULONG64 HeadWbAddress,
    _In_ UCHAR BufferSizeLog2)
{
    FUN_EPSQ_CREATE_REQUEST Request;

    /* An RQ always carries 8 byte buffer descriptors */
    if (Flags & FUN_ADMIN_EPSQ_CREATE_FLAG_RQ)
        EntrySizeLog2 = FUN_RQE_SIZE_LOG2;

    RtlZeroMemory(&Request, sizeof(Request));
    FunInitHeader(&Request.Header, FUN_ADMIN_OP_EPSQ, sizeof(Request));
    Request.Sub.SubOp = FUN_ADMIN_SUBOP_CREATE;
    Request.Sub.Flags = RtlUshortByteSwap(Flags);
    Request.Sub.Id = RtlUlongByteSwap(Id);
    Request.EpcqId = RtlUlongByteSwap(FUN_HCI_ID_INVALID);
    Request.EntrySizeLog2 = EntrySizeLog2;
    Request.Entries = RtlUshortByteSwap(FUN_DATA_DEPTH - 1);
    Request.Address = RtlUlonglongByteSwap(RingAddress);
    Request.IntId = FUN_INTID_NONE;
    Request.BufferSizeLog2 = BufferSizeLog2;
    Request.HeadWbSizeLog2 = FUN_HEAD_WB_SIZE_LOG2;
    Request.HeadWbAddress = RtlUlonglongByteSwap(HeadWbAddress);

    return FunAdminSubmit(Adapter, &Request, &Request, sizeof(FUN_SIMPLE_REQUEST));
}

NTSTATUS
FunWritePortKey(
    _Inout_ PFUN_ADAPTER Adapter,
    _In_ UCHAR Key,
    _In_ ULONG64 Value)
{
    FUN_PORT_KEY_REQUEST Request;

    RtlZeroMemory(&Request, sizeof(Request));
    FunInitHeader(&Request.Header, FUN_ADMIN_OP_PORT, sizeof(Request));
    Request.Sub.SubOp = FUN_ADMIN_SUBOP_WRITE;
    Request.Sub.Id = RtlUlongByteSwap(FUN_PORT_ID);
    Request.KeyData = RtlUlonglongByteSwap(((ULONG64)Key << FUN_PORT_KEY_SHIFT) | Value);

    return FunAdminSubmit(Adapter, &Request, &Request, sizeof(Request));
}
