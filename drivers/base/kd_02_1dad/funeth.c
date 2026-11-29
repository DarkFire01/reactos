/*
 * PROJECT:     ReactOS Fungible KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Controller bring-up and the packet path
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kdfun.h"

static
PUCHAR
FunMapRegisters(
    _In_ struct _DEBUG_DEVICE_DESCRIPTOR *Device)
{
    PDEBUG_DEVICE_ADDRESS Bar0 = &Device->BaseAddress[0];
    USHORT Command;
    USHORT NewCommand;

    if (!Bar0->Valid || Bar0->Type != CmResourceTypeMemory || Bar0->TranslatedAddress == NULL)
    {
        KdNetErrorString = (PWCHAR)L"BAR0 is not a valid memory resource";
        return NULL;
    }

    Command = 0;
    KdGetPciDataByOffset(Device->Bus, Device->Slot, &Command, FUN_PCI_CFG_COMMAND, sizeof(Command));

    NewCommand = Command | FUN_PCI_COMMAND_MEM_MASTER;
    if (NewCommand != Command)
        KdSetPciDataByOffset(Device->Bus, Device->Slot, &NewCommand, FUN_PCI_CFG_COMMAND, sizeof(NewCommand));

    return Bar0->TranslatedAddress;
}

static
ULONG64
FunPhysical(
    _In_ PVOID Va)
{
    return KdGetPhysicalAddress(Va).QuadPart;
}

/* Bring-up *******************************************************************/

static
NTSTATUS
FunCreatePort(
    _Inout_ PFUN_ADAPTER Adapter)
{
    FUN_PORT_KEY_REQUEST Request;
    PUCHAR Mac = Adapter->KdNet->TargetMacAddress;
    ULONG64 Address;
    NTSTATUS Status;
    ULONG i;

    /* The create reply is read back into a port key sized buffer */
    RtlZeroMemory(&Request, sizeof(Request));
    Request.Header.Op = FUN_ADMIN_OP_PORT;
    Request.Header.Len8 = sizeof(FUN_SIMPLE_REQUEST) / 8;
    Request.Sub.SubOp = FUN_ADMIN_SUBOP_CREATE;
    Status = FunAdminSubmit(Adapter, &Request, &Request, sizeof(Request));
    if (!NT_SUCCESS(Status))
    {
        KdNetErrorString = (PWCHAR)L"Failed to create port";
        return Status;
    }

    Status = FunBindObjects(Adapter,
                            FUN_ADMIN_BIND_TYPE_PORT, FUN_PORT_ID,
                            FUN_ADMIN_BIND_TYPE_EPCQ, FUN_ADMIN_CQ_ID);
    if (!NT_SUCCESS(Status))
    {
        KdNetErrorString = (PWCHAR)L"Failed to bind port to the admin CQ";
        goto DestroyPort;
    }

    RtlZeroMemory(&Request, sizeof(Request));
    Request.Header.Op = FUN_ADMIN_OP_PORT;
    Request.Header.Len8 = sizeof(Request) / 8;
    Request.Sub.SubOp = FUN_ADMIN_SUBOP_READ;
    Request.KeyData = RtlUlonglongByteSwap((ULONG64)FUN_ADMIN_PORT_KEY_MACADDR << FUN_PORT_KEY_SHIFT);
    Status = FunAdminSubmit(Adapter, &Request, &Request, sizeof(Request));
    if (!NT_SUCCESS(Status))
    {
        KdNetErrorString = (PWCHAR)L"Failed to read port MAC";
        goto DestroyPort;
    }

    Address = RtlUlonglongByteSwap(Request.KeyData) & FUN_MAC_ADDRESS_MASK;
    for (i = 0; i < MAC_ADDRESS_SIZE; i++)
        Mac[i] = (UCHAR)(Address >> ((MAC_ADDRESS_SIZE - 1 - i) * 8));

    return STATUS_SUCCESS;

DestroyPort:
    FunDestroyObject(Adapter, FUN_ADMIN_OP_PORT, FUN_PORT_ID);
    return Status;
}

static
NTSTATUS
FunCreateRxCq(
    _Inout_ PFUN_ADAPTER Adapter,
    _In_ ULONG64 RingAddress)
{
    FUN_EPCQ_CREATE_REQUEST Request;

    RtlZeroMemory(&Request, sizeof(Request));
    Request.Header.Op = FUN_ADMIN_OP_EPCQ;
    Request.Header.Len8 = sizeof(Request) / 8;
    Request.Sub.SubOp = FUN_ADMIN_SUBOP_CREATE;
    Request.Sub.Flags = RtlUshortByteSwap(FUN_ADMIN_EPCQ_CREATE_FLAG_RQ | FUN_ADMIN_EPCQ_CREATE_FLAG_HIGH);
    Request.Sub.Id = RtlUlongByteSwap(FUN_RX_QUEUE_ID);
    Request.EpsqId = RtlUlongByteSwap(FUN_RX_QUEUE_ID);
    Request.EntrySizeLog2 = FUN_SQE_SIZE_LOG2;
    Request.Entries = RtlUshortByteSwap(FUN_DATA_DEPTH - 1);
    Request.Address = RtlUlonglongByteSwap(RingAddress);
    Request.IntId = FUN_INTID_NONE;

    return FunAdminSubmit(Adapter, &Request, &Request, sizeof(FUN_SIMPLE_REQUEST));
}

static
NTSTATUS
FunCreateFlow(
    _Inout_ PFUN_ADAPTER Adapter,
    _In_ UCHAR Op)
{
    FUN_FLOW_REQUEST Request;

    RtlZeroMemory(&Request, sizeof(Request));
    Request.Header.Op = Op;
    Request.Header.Len8 = sizeof(Request) / 8;
    Request.Sub.SubOp = FUN_ADMIN_SUBOP_CREATE;

    return FunAdminSubmit(Adapter, &Request, NULL, 0);
}

static
VOID
FunDestroyDataPath(
    _Inout_ PFUN_ADAPTER Adapter)
{
    FunDestroyObject(Adapter, FUN_ADMIN_OP_EPSQ, FUN_TX_QUEUE_ID);
    FunDestroyObject(Adapter, FUN_ADMIN_OP_ETH, FUN_FLOW_ID);
    FunDestroyObject(Adapter, FUN_ADMIN_OP_VI, FUN_FLOW_ID);
    FunDestroyObject(Adapter, FUN_ADMIN_OP_EPCQ, FUN_RX_QUEUE_ID);
    FunDestroyObject(Adapter, FUN_ADMIN_OP_EPSQ, FUN_RX_QUEUE_ID);
}

static
NTSTATUS
FunCreateDataPath(
    _Inout_ PFUN_ADAPTER Adapter)
{
    ULONG64 TxSqAddress = FunPhysical(Adapter->TxSq);
    ULONG64 RxCqAddress = FunPhysical(Adapter->RxCq);
    ULONG64 RqAddress = FunPhysical(Adapter->Rq);
    ULONG64 HeadWbAddress = FunPhysical((PVOID)&Adapter->TxHeadWriteBack);
    NTSTATUS Status;
    USHORT i;

    Status = FunCreateSq(Adapter, FUN_ADMIN_EPSQ_CREATE_FLAG_RQ, FUN_RX_QUEUE_ID, 0,
                         RqAddress, 0, FUN_BUFFER_SIZE_LOG2);
    if (!NT_SUCCESS(Status))
    {
        KdNetErrorString = (PWCHAR)L"Failed to allocate packet RQ";
        return Status;
    }

    Status = FunCreateRxCq(Adapter, RxCqAddress);
    if (!NT_SUCCESS(Status))
    {
        KdNetErrorString = (PWCHAR)L"Failed to allocate packet CQ";
        goto DestroyRq;
    }

    Status = FunCreateFlow(Adapter, FUN_ADMIN_OP_VI);
    if (!NT_SUCCESS(Status))
    {
        KdNetErrorString = (PWCHAR)L"Failed to allocate virtual interface";
        goto DestroyCq;
    }

    /* Hand every Rx buffer to the device */
    Adapter->RqDoorbell = FunDoorbell(Adapter, FUN_DB_RQ);
    Adapter->RxCqDoorbell = FunDoorbell(Adapter, FUN_DB_RX_CQ);
    Adapter->RxCqPhase = 1;
    for (i = 0; i < FUN_DATA_BUFFERS; i++)
    {
        Adapter->Rq[i] = RtlUlonglongByteSwap(FunPhysical(&Adapter->RxBuffer[i]));
        Adapter->RqSlotBuffer[i] = i;
    }
    Adapter->RqProduce = FUN_DATA_BUFFERS;
    WRITE_REGISTER_ULONG(Adapter->RqDoorbell, Adapter->RqProduce);

    Status = FunCreateFlow(Adapter, FUN_ADMIN_OP_ETH);
    if (!NT_SUCCESS(Status))
    {
        KdNetErrorString = (PWCHAR)L"Failed to allocate Tx Ethernet";
        goto DestroyVi;
    }

    Status = FunCreateSq(Adapter, FUN_ADMIN_EPSQ_CREATE_FLAG_HEAD_WB_ADDRESS, FUN_TX_QUEUE_ID,
                         FUN_SQE_SIZE_LOG2, TxSqAddress, HeadWbAddress, 0);
    if (!NT_SUCCESS(Status))
    {
        KdNetErrorString = (PWCHAR)L"Failed to allocate packet SQ";
        goto DestroyEth;
    }

    /* Free Tx buffers are chained through their first word */
    Adapter->TxDoorbell = FunDoorbell(Adapter, FUN_DB_TX_SQ);
    for (i = 0; i < FUN_DATA_BUFFERS; i++)
        Adapter->TxBuffer[i].NextFree = i + 1;

    Status = FunBindObjects(Adapter,
                            FUN_ADMIN_BIND_TYPE_EPSQ, FUN_TX_QUEUE_ID,
                            FUN_ADMIN_BIND_TYPE_ETH, FUN_FLOW_ID);
    if (!NT_SUCCESS(Status))
    {
        KdNetErrorString = (PWCHAR)L"Binding SQ to ETH failed";
        goto DestroyTxSq;
    }

    Status = FunBindObjects(Adapter,
                            FUN_ADMIN_BIND_TYPE_VI, FUN_FLOW_ID,
                            FUN_ADMIN_BIND_TYPE_EPCQ, FUN_RX_QUEUE_ID);
    if (!NT_SUCCESS(Status))
    {
        KdNetErrorString = (PWCHAR)L"Binding VI to CQ failed";
        goto DestroyTxSq;
    }

    return STATUS_SUCCESS;

DestroyTxSq:
    FunDestroyObject(Adapter, FUN_ADMIN_OP_EPSQ, FUN_TX_QUEUE_ID);
DestroyEth:
    FunDestroyObject(Adapter, FUN_ADMIN_OP_ETH, FUN_FLOW_ID);
DestroyVi:
    FunDestroyObject(Adapter, FUN_ADMIN_OP_VI, FUN_FLOW_ID);
DestroyCq:
    FunDestroyObject(Adapter, FUN_ADMIN_OP_EPCQ, FUN_RX_QUEUE_ID);
DestroyRq:
    FunDestroyObject(Adapter, FUN_ADMIN_OP_EPSQ, FUN_RX_QUEUE_ID);
    return Status;
}

static
NTSTATUS
FunBringUpLink(
    _Inout_ PFUN_ADAPTER Adapter)
{
    PKDNET_SHARED_DATA KdNet = Adapter->KdNet;
    NTSTATUS Status;
    ULONG Waited;

    Status = FunWritePortKey(Adapter, FUN_ADMIN_PORT_KEY_ENABLE, 1);
    if (!NT_SUCCESS(Status))
    {
        KdNetErrorString = (PWCHAR)L"Failed to enable port";
        return Status;
    }

    /* Link events arrive on the admin CQ */
    for (Waited = 0; KdNet->LinkDuplex == 0 && Waited < FUN_LINK_POLL_LIMIT; Waited += FUN_LINK_POLL_STEP)
        FunAdminPoll(Adapter, NULL, 0, FUN_LINK_POLL_STEP, NULL);

    if (KdNet->LinkDuplex != 0)
        return STATUS_SUCCESS;

    KdNetErrorString = (PWCHAR)L"Link did not come up";
    FunWritePortKey(Adapter, FUN_ADMIN_PORT_KEY_DISABLE, 0);
    return STATUS_DEVICE_NOT_READY;
}

NTSTATUS
NTAPI
KdFunInitializeController(
    _In_ PKDNET_SHARED_DATA KdNet)
{
    struct _DEBUG_DEVICE_DESCRIPTOR *Device = KdNet->Device;
    PFUN_ADAPTER Adapter;
    ULONG64 Capabilities;
    ULONG Config;
    NTSTATUS Status;

    if (Device->VendorID != FUN_PCI_VENDOR_ID)
    {
        KdNetErrorString = (PWCHAR)L"Bad device vendor ID";
        return STATUS_UNSUCCESSFUL;
    }

    if (Device->DeviceID != FUN_PCI_DEVICE_ETH_PF2 && Device->DeviceID != FUN_PCI_DEVICE_ETH_PF)
    {
        KdNetErrorString = (PWCHAR)L"Unsupported device ID";
        return STATUS_UNSUCCESSFUL;
    }

    Adapter = KdNet->Hardware;
    KdNetErrorString = NULL;
    RtlZeroMemory(Adapter, FUN_CONTEXT_SIZE);
    Adapter->KdNet = KdNet;

    Adapter->Bar = FunMapRegisters(Device);
    if (Adapter->Bar == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Capabilities = READ_REGISTER_ULONG64((PULONG64)(Adapter->Bar + FUN_REG_CAP));
    Adapter->ReadyPolls = FUN_READY_POLLS_PER_TIMEOUT *
                          (((ULONG)(Capabilities >> FUN_CAP_TIMEOUT_SHIFT) & FUN_CAP_TIMEOUT_MASK) + 1);
    Adapter->DoorbellStride = 1UL << ((ULONG)(Capabilities >> FUN_CAP_STRIDE_SHIFT) & FUN_CAP_STRIDE_MASK);

    /* 64 byte admin entries, 4 KB controller pages */
    Config = Adapter->ControllerConfig;
    Config &= ~(FUN_CC_QES_MASK << FUN_CC_IOCQES_SHIFT);
    Config |= FUN_CC_QES_64 << FUN_CC_IOCQES_SHIFT;
    Config &= ~(FUN_CC_QES_MASK << FUN_CC_IOSQES_SHIFT);
    Config |= FUN_CC_QES_64 << FUN_CC_IOSQES_SHIFT;
    Config &= ~FUN_CC_MPS_MASK;
    Adapter->ControllerConfig = Config;

    Status = FunStartAdminQueue(Adapter);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = FunCreatePort(Adapter);
    if (!NT_SUCCESS(Status))
        goto Disable;

    Status = FunCreateDataPath(Adapter);
    if (!NT_SUCCESS(Status))
        goto DestroyPort;

    Status = FunBringUpLink(Adapter);
    if (NT_SUCCESS(Status))
        return STATUS_SUCCESS;

    FunDestroyDataPath(Adapter);
DestroyPort:
    FunDestroyObject(Adapter, FUN_ADMIN_OP_PORT, FUN_PORT_ID);
Disable:
    FunSetControllerEnable(Adapter, 1, 0);
    return Status;
}

/* Packet path ****************************************************************/

static
NTSTATUS
FunReclaimTx(
    _Inout_ PFUN_ADAPTER Adapter,
    _In_ ULONG TimeoutUs)
{
    USHORT Head;
    USHORT Buffer;

    for (;;)
    {
        Head = (USHORT)RtlUlonglongByteSwap(Adapter->TxHeadWriteBack);
        KeMemoryBarrier();

        while (Adapter->TxConsume != Head)
        {
            Buffer = Adapter->TxSlotBuffer[Adapter->TxConsume];
            Adapter->TxBuffer[Buffer].NextFree = Adapter->TxFreeHead;
            Adapter->TxFreeHead = Buffer;
            Adapter->TxConsume = (Adapter->TxConsume + 1) % FUN_DATA_DEPTH;
        }

        if (Adapter->TxProduce == Head)
            return STATUS_SUCCESS;

        if (TimeoutUs < FUN_TX_POLL_US)
            return STATUS_IO_TIMEOUT;

        TimeoutUs -= FUN_TX_POLL_US;
        KeStallExecutionProcessor(FUN_TX_POLL_US);
    }
}

VOID
NTAPI
KdFunShutdownController(
    _In_ PVOID Adapter)
{
    if (!NT_SUCCESS(FunReclaimTx(Adapter, FUN_TX_SHUTDOWN_TIMEOUT_US)))
        KdNetErrorString = (PWCHAR)L"Shut down with pending Tx packets";

    FunWritePortKey(Adapter, FUN_ADMIN_PORT_KEY_DISABLE, 0);
    FunDestroyDataPath(Adapter);
    FunDestroyObject(Adapter, FUN_ADMIN_OP_PORT, FUN_PORT_ID);
    FunSetControllerEnable(Adapter, 1, 0);
}

NTSTATUS
NTAPI
KdFunGetTxPacket(
    _In_ PVOID Adapter,
    _Out_ PULONG Handle)
{
    PFUN_ADAPTER Nic = Adapter;
    USHORT Buffer;

    if (Nic->TxFreeHead >= FUN_DATA_BUFFERS)
        FunReclaimTx(Nic, 0);

    Buffer = Nic->TxFreeHead;
    if (Buffer >= FUN_DATA_BUFFERS)
        return STATUS_IO_TIMEOUT;

    Nic->TxFreeHead = Nic->TxBuffer[Buffer].NextFree;
    *Handle = Buffer | TRANSMIT_HANDLE;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
KdFunSendTxPacket(
    _In_ PVOID Adapter,
    _In_ ULONG Handle,
    _In_ ULONG Length)
{
    PFUN_ADAPTER Nic = Adapter;
    USHORT Buffer = (USHORT)Handle;
    PFUN_ETH_TX_REQUEST Request = &Nic->TxSq[Nic->TxProduce].Request;
    ULONG64 Address;
    ULONG WireLength;

    Address = FunPhysical(&Nic->TxBuffer[Buffer]);
    WireLength = RtlUlongByteSwap(Length);

    /* One gather entry covering the whole frame, no offloads */
    RtlZeroMemory(Request, sizeof(*Request));
    Request->Op = FUN_ETH_OP_TX;
    Request->Len8 = sizeof(*Request) / 8;
    Request->SubOff8 = FIELD_OFFSET(FUN_ETH_TX_REQUEST, DataOp);
    Request->DataOp.Nsgl = 1;
    Request->DataOp.NGather = 1;
    Request->DataOp.TotalLength = WireLength;
    Request->Gather.SubOp = FUN_DATAOP_GL;
    Request->Gather.Length = WireLength;
    Request->Gather.Address = RtlUlonglongByteSwap(Address);

    Nic->TxSlotBuffer[Nic->TxProduce] = Buffer;
    Nic->TxProduce = (Nic->TxProduce + 1) % FUN_DATA_DEPTH;
    WRITE_REGISTER_ULONG(Nic->TxDoorbell, Nic->TxProduce);

    if (Handle & TRANSMIT_ASYNC)
        return STATUS_SUCCESS;

    return FunReclaimTx(Nic, FUN_TX_SEND_TIMEOUT_US);
}

NTSTATUS
NTAPI
KdFunGetRxPacket(
    _In_ PVOID Adapter,
    _Out_ PULONG Handle,
    _Out_ PVOID *Packet,
    _Out_ PULONG Length)
{
    PFUN_ADAPTER Nic = Adapter;
    PFUN_ETH_CQE Cqe = &Nic->RxCq[Nic->RxCqHead];
    USHORT Buffer;
    ULONG FrameLength;

    if ((RtlUshortByteSwap(Cqe->Info.SfPhase) & FUN_CQE_PHASE) != Nic->RxCqPhase)
        return STATUS_IO_TIMEOUT;

    KeMemoryBarrier();

    Buffer = Nic->RqSlotBuffer[Nic->RqConsume];
    FrameLength = RtlUlongByteSwap(Cqe->PacketLength);

    *Handle = Buffer;
    *Packet = &Nic->RxBuffer[Buffer];
    *Length = FrameLength;
    Nic->RxLength[Buffer] = (USHORT)FrameLength;

    Nic->RqConsume = (Nic->RqConsume + 1) % FUN_DATA_DEPTH;
    if (++Nic->RxCqHead >= FUN_DATA_DEPTH)
    {
        Nic->RxCqHead = 0;
        Nic->RxCqPhase ^= 1;
    }

    return STATUS_SUCCESS;
}

VOID
NTAPI
KdFunReleaseRxPacket(
    _In_ PVOID Adapter,
    _In_ ULONG Handle)
{
    PFUN_ADAPTER Nic = Adapter;
    USHORT Buffer = (USHORT)Handle;
    USHORT Slot = Nic->RqProduce;

    Nic->Rq[Slot] = RtlUlonglongByteSwap(FunPhysical(&Nic->RxBuffer[Buffer]));
    Nic->RqSlotBuffer[Slot] = Buffer;
    Nic->RqProduce = (Slot + 1) % FUN_DATA_DEPTH;

    /* Return the CQ head and new buffers in batches */
    if (++Nic->RqPending >= FUN_RX_DOORBELL_BATCH)
    {
        WRITE_REGISTER_ULONG(Nic->RxCqDoorbell, Nic->RxCqHead);
        WRITE_REGISTER_ULONG(Nic->RqDoorbell, Nic->RqProduce);
        Nic->RqPending = 0;
    }
}

PVOID
NTAPI
KdFunGetPacketAddress(
    _In_ PVOID Adapter,
    _In_ ULONG Handle)
{
    PFUN_ADAPTER Nic = Adapter;
    USHORT Buffer = (USHORT)Handle;

    if (Handle & TRANSMIT_HANDLE)
        return &Nic->TxBuffer[Buffer];

    return &Nic->RxBuffer[Buffer];
}

ULONG
NTAPI
KdFunGetPacketLength(
    _In_ PVOID Adapter,
    _In_ ULONG Handle)
{
    PFUN_ADAPTER Nic = Adapter;

    if (Handle & TRANSMIT_HANDLE)
        return FUN_BUFFER_SIZE;

    return Nic->RxLength[(USHORT)Handle];
}
