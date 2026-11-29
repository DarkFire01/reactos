/*
 * PROJECT:     ReactOS Microsoft Azure Network Adapter KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Ethernet vport bring up and the kdnet packet interface
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kdmana.h"

#define MANA_BAR0_OFFSET        0x10
#define MANA_BAR1_OFFSET        0x14
#define MANA_BAR_ADDRESS_MASK   0xFFFFFFF0
#define MANA_BAR_TYPE_MASK      0x6
#define MANA_BAR_TYPE_64BIT     0x4

MANA_ADAPTER ManaAdapter;

/* FUNCTIONS ******************************************************************/

BOOLEAN
ManaIsSupported(
    _In_opt_ struct _DEBUG_DEVICE_DESCRIPTOR *Device)
{
    if (Device == NULL)
    {
        KdNetErrorString = L"Device descriptor is NULL.";
        return FALSE;
    }

    if (Device->VendorID != MANA_PCI_VENDOR_ID)
    {
        KdNetErrorString = L"Device is not a MANA device.";
        return FALSE;
    }

    if (Device->DeviceID != MANA_PCI_DEVICE_PF)
    {
        MANA_TRACE("Device 0x%X is not supported\r\n", Device->DeviceID);
        return FALSE;
    }

    return TRUE;
}

/**
 * @brief Finds the mapping kdnet made for BAR0.
 */
static
NTSTATUS
ManaFindBar(
    _Inout_ PMANA_ADAPTER Adapter)
{
    struct _DEBUG_DEVICE_DESCRIPTOR *Device = Adapter->KdNet->Device;
    PDEBUG_DEVICE_ADDRESS Bar;
    ULONG64 Config = 0;
    ULONG64 Address;
    ULONG64 Physical;
    ULONG Index;

    KdGetPciDataByOffset(Device->Bus, Device->Slot, &Config, MANA_BAR0_OFFSET, sizeof(Config));
    Address = Config & MANA_BAR_ADDRESS_MASK;
    if ((Config & MANA_BAR_TYPE_MASK) == MANA_BAR_TYPE_64BIT)
    {
        KdGetPciDataByOffset(Device->Bus, Device->Slot, &Config, MANA_BAR1_OFFSET, sizeof(Config));
        Address |= Config << 32;
    }

    for (Index = 0; Index < MAXIMUM_DEBUG_BARS; Index++)
    {
        Bar = &Device->BaseAddress[Index];
        if (!Bar->Valid || Bar->Type != CmResourceTypeMemory || Bar->TranslatedAddress == NULL)
            continue;

        Physical = KdGetPhysicalAddress(Bar->TranslatedAddress).QuadPart;
        if (Physical == Address)
        {
            Adapter->Bar = Bar->TranslatedAddress;
            return STATUS_SUCCESS;
        }

        MANA_TRACE("BAR %u at 0x%I64x is not BAR0 0x%I64x\r\n", Index, Physical, Address);
    }

    return STATUS_UNSUCCESSFUL;
}

/**
 * @brief Reads the permanent MAC address once the device has loaded it.
 */
static
NTSTATUS
ManaReadMacAddress(
    _Inout_ PMANA_ADAPTER Adapter)
{
    PUCHAR Zone = Adapter->Gdma.MacZone;
    PUCHAR Target = Adapter->KdNet->TargetMacAddress;
    ULONG64 Value;
    ULONG Waited = 0;
    ULONG Index;

    while (!(READ_REGISTER_ULONG64((PULONG64)(Zone + MANA_MAC_STATUS)) & MANA_MAC_STATUS_READY))
    {
        KeStallExecutionProcessor(MANA_MAC_POLL_US);
        Waited += MANA_MAC_POLL_US;
        if (Waited >= MANA_MAC_TIMEOUT_US)
            return STATUS_UNSUCCESSFUL;
    }

    Value = READ_REGISTER_ULONG64((PULONG64)(Zone + MANA_MAC_EEPROM));
    if ((Value >> 60) != MANA_MAC_EEPROM_VALID)
    {
        MANA_TRACE("MAC address 0x%I64x is not valid\r\n", Value);
        return STATUS_UNSUCCESSFUL;
    }

    /* The register holds the address with its first byte at the top */
    for (Index = 0; Index < MAC_ADDRESS_SIZE; Index++)
        Target[MAC_ADDRESS_SIZE - 1 - Index] = (UCHAR)(Value >> (8 * Index));

    RtlCopyMemory(Adapter->Gdma.MacAddress, Target, MAC_ADDRESS_SIZE);
    MANA_TRACE("MAC %02x:%02x:%02x:%02x:%02x:%02x\r\n",
               Target[0], Target[1], Target[2], Target[3], Target[4], Target[5]);
    return STATUS_SUCCESS;
}

/**
 * @brief Finds the register window of the Ethernet client.
 */
static
NTSTATUS
ManaFindClient(
    _Inout_ PMANA_ADAPTER Adapter)
{
    PUCHAR Registers = Adapter->Gdma.Registers;
    PUCHAR Client;
    ULONG64 Offset;
    ULONG Size;
    ULONG Vendor;
    ULONG Role;
    ULONG Index;

    for (Index = 0; Index < MANA_REG_CLIENT_COUNT; Index++)
    {
        Client = Registers + MANA_REG_CLIENT_BASE + Index * MANA_REG_CLIENT_STRIDE;
        Offset = READ_REGISTER_ULONG64((PULONG64)(Client + MANA_REG_CLIENT_OFFSET));
        Size = READ_REGISTER_ULONG((PULONG)(Client + MANA_REG_CLIENT_SIZE));
        Vendor = READ_REGISTER_ULONG((PULONG)(Client + MANA_REG_CLIENT_ID)) >> 16;
        Role = (USHORT)READ_REGISTER_ULONG((PULONG)(Client + MANA_REG_CLIENT_ID));

        if (Vendor == MANA_PCI_VENDOR_ID && Role == MANA_CLIENT_ROLE_ETH)
        {
            Adapter->Port.ClientRegs = Registers + Offset;
            Adapter->Port.ClientIndex = Index;
            MANA_TRACE("Client %u at 0x%I64x, 0x%X bytes\r\n", Index, Offset, Size);
            return STATUS_SUCCESS;
        }
    }

    MANA_TRACE("No Ethernet client\r\n");
    return STATUS_UNSUCCESSFUL;
}

/* GDMA MESSAGES **************************************************************/

static
NTSTATUS
ManaQueryMaxResources(
    _Inout_ PMANA_GDMA Gdma)
{
    GDMA_GENERAL_REQ Request;
    GDMA_QUERY_MAX_RESOURCES_RESP Response;
    NTSTATUS Status;

    RtlZeroMemory(&Request, sizeof(Request));
    RtlZeroMemory(&Response, sizeof(Response));
    ManaInitRequest(&Request.Hdr, GDMA_QUERY_MAX_RESOURCES, sizeof(Request), sizeof(Response),
                    GDMA_DEVICE_HWC);

    Status = ManaHwcRequest(Gdma, GDMA_QUERY_MAX_RESOURCES, &Request, sizeof(Request),
                            sizeof(Response), &Response);
    if (!NT_SUCCESS(Status))
        return Status;

    if ((LONG)Response.Hdr.Status < 0)
        return (NTSTATUS)Response.Hdr.Status;

    Gdma->Resources = Response;
    return STATUS_SUCCESS;
}

static
NTSTATUS
ManaListDevices(
    _Inout_ PMANA_GDMA Gdma)
{
    GDMA_GENERAL_REQ Request;
    GDMA_LIST_DEVICES_RESP Response;
    NTSTATUS Status;
    ULONG Index;

    RtlZeroMemory(&Request, sizeof(Request));
    RtlZeroMemory(&Response, sizeof(Response));
    ManaInitRequest(&Request.Hdr, GDMA_LIST_DEVICES, sizeof(Request), sizeof(Response),
                    GDMA_DEVICE_HWC);

    Status = ManaHwcRequest(Gdma, GDMA_LIST_DEVICES, &Request, sizeof(Request),
                            sizeof(Response), &Response);
    if (!NT_SUCCESS(Status))
        return Status;

    if ((LONG)Response.Hdr.Status < 0)
        return (NTSTATUS)Response.Hdr.Status;

    if (Response.NumOfDevs > GDMA_MAX_DEVICES)
    {
        MANA_TRACE("Host lists %u devices\r\n", Response.NumOfDevs);
        return STATUS_UNSUCCESSFUL;
    }

    for (Index = 0; Index < Response.NumOfDevs; Index++)
    {
        if ((USHORT)Response.Devs[Index] == GDMA_DEVICE_MANA)
        {
            Gdma->DevId = Response.Devs[Index];
            break;
        }
    }

    return STATUS_SUCCESS;
}

static
NTSTATUS
ManaRegisterDevice(
    _Inout_ PMANA_GDMA Gdma,
    _Inout_ PMANA_PORT Port)
{
    GDMA_GENERAL_REQ Request;
    GDMA_REGISTER_DEVICE_RESP Response;
    NTSTATUS Status;

    RtlZeroMemory(&Request, sizeof(Request));
    RtlZeroMemory(&Response, sizeof(Response));
    ManaInitRequest(&Request.Hdr, GDMA_REGISTER_DEVICE, sizeof(Request), sizeof(Response),
                    Gdma->DevId);

    Status = ManaHwcRequest(Gdma, GDMA_REGISTER_DEVICE, &Request, sizeof(Request),
                            sizeof(Response), &Response);
    if (!NT_SUCCESS(Status))
        return Status;

    if ((LONG)Response.Hdr.Status < 0)
        return (NTSTATUS)Response.Hdr.Status;

    Port->Pdid = Response.Pdid;
    Gdma->GpaMkey = Response.GpaMkey;
    Port->DoorbellId = Response.DbId;
    return STATUS_SUCCESS;
}

static
NTSTATUS
ManaDeregisterDevice(
    _Inout_ PMANA_GDMA Gdma)
{
    GDMA_GENERAL_REQ Request;
    GDMA_GENERAL_RESP Response;
    NTSTATUS Status;

    RtlZeroMemory(&Request, sizeof(Request));
    RtlZeroMemory(&Response, sizeof(Response));
    ManaInitRequest(&Request.Hdr, GDMA_DEREGISTER_DEVICE, sizeof(Request), sizeof(Response),
                    Gdma->DevId);

    Status = ManaHwcRequest(Gdma, GDMA_DEREGISTER_DEVICE, &Request, sizeof(Request),
                            sizeof(Response), &Response);
    if (!NT_SUCCESS(Status))
        return Status;

    if ((LONG)Response.Hdr.Status < 0)
        return (NTSTATUS)Response.Hdr.Status;

    return STATUS_SUCCESS;
}

/**
 * @brief Describes a physically contiguous ring to the device.
 */
static
NTSTATUS
ManaCreateDmaRegion(
    _Inout_ PMANA_GDMA Gdma,
    _In_ ULONG Length,
    _In_ ULONG PageSize,
    _In_ ULONG64 Physical,
    _Out_ PULONG64 Region)
{
    GDMA_CREATE_DMA_REGION_REQ Request;
    GDMA_CREATE_DMA_REGION_RESP Response;
    ULONG Pages = Length / PageSize;
    ULONG RequestSize;
    NTSTATUS Status;
    ULONG Index;

    if (Pages > GDMA_MAX_REGION_PAGES)
    {
        MANA_TRACE("DMA region of %u pages is too big\r\n", Pages);
        return STATUS_UNSUCCESSFUL;
    }

    RequestSize = FIELD_OFFSET(GDMA_CREATE_DMA_REGION_REQ, PageAddrList[Pages]);
    RtlZeroMemory(&Request, RequestSize);
    RtlZeroMemory(&Response, sizeof(Response));
    ManaInitRequest(&Request.Hdr, GDMA_CREATE_DMA_REGION, RequestSize, sizeof(Response),
                    Gdma->DevId);

    Request.Length = Length;
    Request.OffsetInPage = 0;
    Request.PageCount = Pages;
    Request.PageAddrListLen = Pages;
    for (Index = 0; Index < Pages; Index++)
        Request.PageAddrList[Index] = Physical + (ULONG64)Index * PageSize;

    Status = ManaHwcRequest(Gdma, GDMA_CREATE_DMA_REGION, &Request, RequestSize,
                            sizeof(Response), &Response);
    if (!NT_SUCCESS(Status))
        return Status;

    if ((LONG)Response.Hdr.Status < 0)
    {
        MANA_TRACE("Create DMA region refused 0x%X\r\n", Response.Hdr.Status);
        return (NTSTATUS)Response.Hdr.Status;
    }

    *Region = Response.DmaRegionHandle;
    return STATUS_SUCCESS;
}

/* MANA MESSAGES **************************************************************/

/**
 * @brief Sends a MANA message whose response is only a status.
 *
 * @param[in] StrictStatus
 * Any nonzero status fails the call, otherwise only negative ones do.
 */
static
NTSTATUS
ManaPortRequest(
    _In_ ULONG Type,
    _Inout_ PGDMA_REQ_HDR Request,
    _In_ ULONG RequestSize,
    _Out_writes_bytes_(ResponseSize) PGDMA_RESP_HDR Response,
    _In_ ULONG ResponseSize,
    _In_ BOOLEAN StrictStatus)
{
    NTSTATUS Status;

    Status = ManaHwcRequest(&ManaAdapter.Gdma, Type, Request, RequestSize, ResponseSize, Response);
    if (!NT_SUCCESS(Status))
        return Status;

    if ((StrictStatus && Response->Status != 0) || (LONG)Response->Status < 0)
    {
        MANA_TRACE("Message 0x%X refused 0x%X\r\n", Type, Response->Status);
        return STATUS_UNSUCCESSFUL;
    }

    return STATUS_SUCCESS;
}

static
NTSTATUS
ManaQueryDevConfig(
    _Inout_ PMANA_PORT Port)
{
    MANA_QUERY_DEV_CONFIG_REQ Request;
    MANA_QUERY_DEV_CONFIG_RESP Response;

    UNREFERENCED_PARAMETER(Port);

    RtlZeroMemory(&Request, sizeof(Request));
    RtlZeroMemory(&Response, sizeof(Response));
    ManaInitRequest(&Request.Hdr, MANA_QUERY_DEV_CONFIG, sizeof(Request), sizeof(Response),
                    ManaAdapter.Gdma.DevId);
    Request.Hdr.Resp.MsgVersion = 2;
    Request.ProtoMajorVer = MANA_DEV_CONFIG_MAJOR;
    Request.ProtoMinorVer = MANA_DEV_CONFIG_MINOR;
    Request.ProtoMicroVer = MANA_DEV_CONFIG_MICRO;

    return ManaPortRequest(MANA_QUERY_DEV_CONFIG, &Request.Hdr, sizeof(Request),
                           &Response.Hdr, sizeof(Response), FALSE);
}

/**
 * @brief Reads the vport MAC address, the host may hand out a new one.
 */
static
NTSTATUS
ManaQueryVport(
    _Inout_ PMANA_PORT Port)
{
    MANA_QUERY_VPORT_CONFIG_REQ Request;
    MANA_QUERY_VPORT_CONFIG_RESP Response;
    NTSTATUS Status;

    RtlZeroMemory(&Request, sizeof(Request));
    RtlZeroMemory(&Response, sizeof(Response));
    ManaInitRequest(&Request.Hdr, MANA_QUERY_VPORT_CONFIG, sizeof(Request), sizeof(Response),
                    ManaAdapter.Gdma.DevId);
    Request.VportIndex = 0;

    Status = ManaPortRequest(MANA_QUERY_VPORT_CONFIG, &Request.Hdr, sizeof(Request),
                             &Response.Hdr, sizeof(Response), TRUE);
    if (!NT_SUCCESS(Status))
        return Status;

    if (RtlCompareMemory(Port->MacAddress, Response.MacAddr, MAC_ADDRESS_SIZE) != MAC_ADDRESS_SIZE)
    {
        MANA_TRACE("Vport MAC changed to %02x:%02x:%02x:%02x:%02x:%02x\r\n",
                   Response.MacAddr[0], Response.MacAddr[1], Response.MacAddr[2],
                   Response.MacAddr[3], Response.MacAddr[4], Response.MacAddr[5]);
        RtlCopyMemory(ManaAdapter.KdNet->TargetMacAddress, Response.MacAddr, MAC_ADDRESS_SIZE);
    }

    RtlCopyMemory(Port->MacAddress, Response.MacAddr, MAC_ADDRESS_SIZE);
    return STATUS_SUCCESS;
}

static
NTSTATUS
ManaRegisterHwVport(
    _Inout_ PMANA_PORT Port)
{
    MANA_REGISTER_HW_VPORT_REQ Request;
    MANA_HANDLE_RESP Response;
    NTSTATUS Status;

    RtlZeroMemory(&Request, sizeof(Request));
    RtlZeroMemory(&Response, sizeof(Response));
    ManaInitRequest(&Request.Hdr, MANA_REGISTER_HW_PORT, sizeof(Request), sizeof(Response),
                    ManaAdapter.Gdma.DevId);
    Request.AttachedGfid = (USHORT)Port->AttachedGfid;
    Request.IsPfDefaultVport = 1;
    Request.AllowAllEtherTypes = 1;

    Status = ManaPortRequest(MANA_REGISTER_HW_PORT, &Request.Hdr, sizeof(Request),
                             &Response.Hdr, sizeof(Response), TRUE);
    if (NT_SUCCESS(Status))
        Port->Vport = Response.Handle;

    return Status;
}

static
NTSTATUS
ManaConfigVportTx(
    _Inout_ PMANA_PORT Port)
{
    MANA_CONFIG_VPORT_REQ Request;
    MANA_CONFIG_VPORT_RESP Response;
    NTSTATUS Status;

    RtlZeroMemory(&Request, sizeof(Request));
    RtlZeroMemory(&Response, sizeof(Response));
    ManaInitRequest(&Request.Hdr, MANA_CONFIG_VPORT_TX, sizeof(Request), sizeof(Response),
                    ManaAdapter.Gdma.DevId);
    Request.Vport = Port->Vport;
    Request.Pdid = Port->Pdid;
    Request.DoorbellPageId = Port->DoorbellId;

    Status = ManaPortRequest(MANA_CONFIG_VPORT_TX, &Request.Hdr, sizeof(Request),
                             &Response.Hdr, sizeof(Response), TRUE);
    if (NT_SUCCESS(Status))
    {
        Port->TxVportOffset = Response.TxVportOffset;
        Port->ShortFormAllowed = Response.ShortFormAllowed;
    }

    return Status;
}

static
NTSTATUS
ManaConfigVportRx(
    _Inout_ PMANA_PORT Port,
    _In_ BOOLEAN Enable)
{
    MANA_CFG_RX_STEER_REQ Request;
    GDMA_GENERAL_RESP Response;

    RtlZeroMemory(&Request, sizeof(Request));
    RtlZeroMemory(&Response, sizeof(Response));
    ManaInitRequest(&Request.Hdr, MANA_CONFIG_VPORT_RX, sizeof(Request), sizeof(Response),
                    ManaAdapter.Gdma.DevId);
    Request.Hdr.Req.MsgVersion = 2;
    Request.Vport = Port->Vport;
    Request.RxEnable = Enable;
    Request.UpdateDefaultRxObj = 1;
    Request.DefaultRxObj = Port->RxWqObj;

    return ManaPortRequest(MANA_CONFIG_VPORT_RX, &Request.Hdr, sizeof(Request),
                           &Response.Hdr, sizeof(Response), TRUE);
}

static
NTSTATUS
ManaCreateWqObject(
    _Inout_ PMANA_PORT Port,
    _Inout_ PMANA_QUEUE Wq,
    _Inout_ PMANA_QUEUE Cq,
    _Out_ PULONG64 Object)
{
    MANA_CREATE_WQOBJ_REQ Request;
    MANA_CREATE_WQOBJ_RESP Response;
    NTSTATUS Status;

    RtlZeroMemory(&Request, sizeof(Request));
    RtlZeroMemory(&Response, sizeof(Response));
    ManaInitRequest(&Request.Hdr, MANA_CREATE_WQ_OBJ, sizeof(Request), sizeof(Response),
                    ManaAdapter.Gdma.DevId);
    Request.Vport = Port->Vport;
    Request.WqType = Wq->Type;
    Request.WqGdmaRegion = Wq->DmaRegion;
    Request.CqGdmaRegion = Cq->DmaRegion;
    Request.WqSize = Wq->RingSize;
    Request.CqSize = Cq->RingSize;
    Request.CqModerationCtxId = Cq->ModerationCtxId;
    Request.CqParentQid = 0xFFFF;

    Status = ManaPortRequest(MANA_CREATE_WQ_OBJ, &Request.Hdr, sizeof(Request),
                             &Response.Hdr, sizeof(Response), FALSE);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Response.WqObj == MANA_INVALID_HANDLE)
    {
        MANA_TRACE("Host returned no WQ object\r\n");
        return STATUS_UNSUCCESSFUL;
    }

    *Object = Response.WqObj;
    Wq->Id = Response.WqId;
    Cq->Id = Response.CqId;
    return STATUS_SUCCESS;
}

static
NTSTATUS
ManaDestroyWqObject(
    _In_ ULONG Type,
    _In_ ULONG64 Object)
{
    MANA_DESTROY_WQOBJ_REQ Request;
    GDMA_GENERAL_RESP Response;

    RtlZeroMemory(&Request, sizeof(Request));
    RtlZeroMemory(&Response, sizeof(Response));
    ManaInitRequest(&Request.Hdr, MANA_DESTROY_WQ_OBJ, sizeof(Request), sizeof(Response),
                    ManaAdapter.Gdma.DevId);
    Request.WqType = Type;
    Request.WqObjHandle = Object;

    return ManaPortRequest(MANA_DESTROY_WQ_OBJ, &Request.Hdr, sizeof(Request),
                           &Response.Hdr, sizeof(Response), TRUE);
}

static
NTSTATUS
ManaRegisterFilter(
    _Inout_ PMANA_PORT Port)
{
    MANA_REGISTER_FILTER_REQ Request;
    MANA_HANDLE_RESP Response;
    NTSTATUS Status;

    RtlZeroMemory(&Request, sizeof(Request));
    RtlZeroMemory(&Response, sizeof(Response));
    ManaInitRequest(&Request.Hdr, MANA_REGISTER_FILTER, sizeof(Request), sizeof(Response),
                    ManaAdapter.Gdma.DevId);
    Request.Vport = Port->Vport;
    RtlCopyMemory(Request.MacAddr, Port->MacAddress, MAC_ADDRESS_SIZE);

    Status = ManaPortRequest(MANA_REGISTER_FILTER, &Request.Hdr, sizeof(Request),
                             &Response.Hdr, sizeof(Response), FALSE);
    if (NT_SUCCESS(Status))
        Port->Filter = Response.Handle;

    return Status;
}

/**
 * @brief Sends a message that takes one handle and answers with a status.
 */
static
NTSTATUS
ManaReleaseHandle(
    _In_ ULONG Type,
    _In_ ULONG64 Handle)
{
    MANA_HANDLE_REQ Request;
    GDMA_GENERAL_RESP Response;

    RtlZeroMemory(&Request, sizeof(Request));
    RtlZeroMemory(&Response, sizeof(Response));
    ManaInitRequest(&Request.Hdr, Type, sizeof(Request), sizeof(Response), ManaAdapter.Gdma.DevId);
    Request.Handle = Handle;

    return ManaPortRequest(Type, &Request.Hdr, sizeof(Request), &Response.Hdr, sizeof(Response), TRUE);
}

/* VPORT **********************************************************************/

static
VOID
ManaInitPortQueue(
    _In_ PMANA_PORT Port,
    _Out_ PMANA_QUEUE Queue,
    _In_ ULONG Type,
    _In_ PUCHAR Ring,
    _In_ ULONG RingSize)
{
    RtlZeroMemory(Queue, sizeof(*Queue));
    Queue->Type = Type;
    Queue->Ring = Ring;
    Queue->RingPa = KdGetPhysicalAddress(Ring).QuadPart;
    Queue->RingSize = RingSize;
    Queue->Pdid = Port->Pdid;
    Queue->DoorbellId = Port->DoorbellId;
    Queue->Gdma = &ManaAdapter.Gdma;
}

/**
 * @brief Hands a work queue and its completion queue to the device.
 */
static
NTSTATUS
ManaCreateWqPair(
    _Inout_ PMANA_PORT Port,
    _Inout_ PMANA_QUEUE Wq,
    _Inout_ PMANA_QUEUE Cq,
    _Out_ PULONG64 Object)
{
    PMANA_GDMA Gdma = &ManaAdapter.Gdma;
    ULONG Entries;
    NTSTATUS Status;

    Status = ManaCreateDmaRegion(Gdma, Wq->RingSize, Port->PageSize, Wq->RingPa, &Wq->DmaRegion);
    if (!NT_SUCCESS(Status))
    {
        MANA_TRACE("No DMA region for the WQ\r\n");
        return Status;
    }

    Status = ManaCreateDmaRegion(Gdma, Cq->RingSize, Port->PageSize, Cq->RingPa, &Cq->DmaRegion);
    if (!NT_SUCCESS(Status))
    {
        MANA_TRACE("No DMA region for the CQ\r\n");
        return Status;
    }

    Entries = Cq->RingSize / GDMA_CQE_SIZE;
    Cq->LogEntries = 0;
    while (Entries != 0 && !(Entries & (1UL << Cq->LogEntries)))
        Cq->LogEntries++;

    Cq->Type = GDMA_CQ;
    Cq->Head = 1UL << Cq->LogEntries;

    Status = ManaCreateWqObject(Port, Wq, Cq, Object);
    if (!NT_SUCCESS(Status))
    {
        MANA_TRACE("No WQ object\r\n");
        return Status;
    }

    RtlZeroMemory(Cq->Ring, Cq->RingSize);
    ManaRingDoorbell(Cq, Cq->Head, 0);
    return STATUS_SUCCESS;
}

/**
 * @brief Posts the next receive buffer to the receive queue.
 */
static
NTSTATUS
ManaPushRx(
    _Inout_ PMANA_PORT Port)
{
    PMANA_QUEUE Rq = &Port->RxRq;
    MANA_WORK_REQUEST Request;
    ULONG Slot;
    NTSTATUS Status;

    if ((Rq->Producer + 1) % Rq->Count == Rq->Consumer)
    {
        MANA_TRACE("Receive queue is full\r\n");
        return STATUS_UNSUCCESSFUL;
    }

    Slot = Rq->Producer;
    KeMemoryBarrier();
    Rq->Producer = (Rq->Producer + 1) % Rq->Count;

    RtlZeroMemory(&Request, sizeof(Request));
    Request.Sgl = &Port->RxSge[Slot];
    Request.SgeCount = 1;

    Status = ManaPostWork(Rq, &Request);
    if (!NT_SUCCESS(Status))
        MANA_TRACE("Posting a receive buffer failed\r\n");

    return Status;
}

static
NTSTATUS
ManaPopRx(
    _Inout_ PMANA_PORT Port,
    _Out_ PULONG Slot)
{
    PMANA_QUEUE Rq = &Port->RxRq;

    if (Rq->Consumer == Rq->Producer)
    {
        MANA_TRACE("No receive buffer to take\r\n");
        return STATUS_UNSUCCESSFUL;
    }

    *Slot = Rq->Consumer;
    KeMemoryBarrier();
    Rq->Consumer = (Rq->Consumer + 1) % Rq->Count;
    return STATUS_SUCCESS;
}

static
NTSTATUS
ManaFillRx(
    _Inout_ PMANA_PORT Port)
{
    PMANA_QUEUE Rq = &Port->RxRq;
    NTSTATUS Status;
    ULONG Index;

    Rq->Consumer = 0;
    Rq->Producer = 0;
    for (Index = 0; Index < Rq->Count; Index++)
    {
        Port->RxSge[Index].Address = Port->RxBuffersPa + (ULONG64)Index * Port->PageSize;
        Port->RxSge[Index].MemKey = Port->RxMemKey;
        Port->RxSge[Index].Size = Port->PageSize;
    }

    /* One slot stays empty so a full ring differs from an empty one */
    for (Index = 0; Index + 1 < Rq->Count; Index++)
    {
        Status = ManaPushRx(Port);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    return STATUS_SUCCESS;
}

static
VOID
ManaInitPortBuffers(
    _Inout_ PMANA_ADAPTER Adapter)
{
    PMANA_PORT Port = &Adapter->Port;
    PMANA_DMA_MEMORY Memory = Adapter->Memory;

    RtlCopyMemory(Port->MacAddress, Adapter->Gdma.MacAddress, MAC_ADDRESS_SIZE);
    Port->PageSize = PAGE_SIZE;

    Port->RxBuffers = &Memory->RxBuffers[0][0];
    Port->RxBuffersPa = KdGetPhysicalAddress(Port->RxBuffers).QuadPart;
    RtlZeroMemory(Port->RxBuffers, sizeof(Memory->RxBuffers));
    RtlZeroMemory(Port->RxLength, sizeof(Port->RxLength));

    Port->TxBuffers = &Memory->TxBuffers[0][0];
    Port->TxBuffersPa = KdGetPhysicalAddress(Port->TxBuffers).QuadPart;
    Port->TxBufferSize = PAGE_SIZE;
    RtlZeroMemory(Port->TxBuffers, sizeof(Memory->TxBuffers));
    RtlZeroMemory(Port->TxLength, sizeof(Port->TxLength));
    RtlZeroMemory(Port->TxBusy, sizeof(Port->TxBusy));
    Port->TxIndex = 0;
}

/**
 * @brief Registers the Ethernet client and builds its vport and queues.
 */
static
NTSTATUS
ManaStartPort(
    _Inout_ PMANA_ADAPTER Adapter)
{
    PMANA_GDMA Gdma = &Adapter->Gdma;
    PMANA_PORT Port = &Adapter->Port;
    PMANA_DMA_MEMORY Memory = Adapter->Memory;
    NTSTATUS Status;

    Status = ManaQueryMaxResources(Gdma);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = ManaListDevices(Gdma);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = ManaRegisterDevice(Gdma, Port);
    if (!NT_SUCCESS(Status))
        return Status;

    Port->RxMemKey = Gdma->GpaMkey;
    Port->TxMemKey = Gdma->GpaMkey;

    Status = ManaQueryDevConfig(Port);
    if (!NT_SUCCESS(Status))
        return Status;

    Port->AttachedGfid = 1;
    Status = ManaQueryVport(Port);
    if (NT_SUCCESS(Status))
        Status = ManaRegisterHwVport(Port);
    if (NT_SUCCESS(Status))
        Status = ManaConfigVportTx(Port);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Port->PageSize == 0)
        Port->PageSize = PAGE_SIZE;

    ManaInitPortQueue(Port, &Port->TxSq, GDMA_SQ, Memory->TxSqRing, Port->PageSize);
    ManaInitPortQueue(Port, &Port->TxCq, GDMA_CQ, Memory->TxCqRing, Port->PageSize);
    Status = ManaCreateWqPair(Port, &Port->TxSq, &Port->TxCq, &Port->TxWqObj);
    if (!NT_SUCCESS(Status))
        return Status;

    ManaInitPortQueue(Port, &Port->RxRq, GDMA_RQ, Memory->RxRqRing,
                      (ULONG)ALIGN_UP_BY(PAGE_SIZE, Port->PageSize));
    Port->RxRq.Count = MANA_RX_BUFFERS;
    ManaInitPortQueue(Port, &Port->RxCq, GDMA_CQ, Memory->RxCqRing,
                      (ULONG)ALIGN_UP_BY(MANA_RX_BUFFERS * GDMA_CQE_SIZE, Port->PageSize));
    Status = ManaCreateWqPair(Port, &Port->RxRq, &Port->RxCq, &Port->RxWqObj);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = ManaRegisterFilter(Port);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = ManaFillRx(Port);
    if (!NT_SUCCESS(Status))
        return Status;

    return ManaConfigVportRx(Port, TRUE);
}

/* KDNET INTERFACE ************************************************************/

NTSTATUS
NTAPI
ManaInitializeController(
    _In_ PKDNET_SHARED_DATA KdNet)
{
    PMANA_ADAPTER Adapter = &ManaAdapter;
    NTSTATUS Status;

    if (KdNet == NULL || KdNet->Device == NULL)
        return STATUS_INVALID_PARAMETER;

    if (!ManaIsSupported(KdNet->Device))
    {
        KdNetErrorString = L"Not a supported MSFT Mana device.";
        return STATUS_NO_SUCH_DEVICE;
    }

    /* A restart keeps what was learned about the GDMA block */
    if (Adapter->Memory != NULL)
    {
        RtlZeroMemory(&Adapter->Gdma.Hwc, sizeof(Adapter->Gdma.Hwc));
        RtlZeroMemory(&Adapter->Port, sizeof(Adapter->Port));
    }

    Adapter->KdNet = KdNet;
    Adapter->Memory = KdNet->Hardware;

    Status = ManaFindBar(Adapter);
    if (!NT_SUCCESS(Status))
        return Status;

    Adapter->Gdma.Registers = Adapter->Bar;
    Status = ManaInitializeRegisters(&Adapter->Gdma);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = ManaReadMacAddress(Adapter);
    if (!NT_SUCCESS(Status))
        return Status;

    Adapter->Gdma.GpaMkey = 0;
    Status = ManaStartHwc(&Adapter->Gdma, Adapter->Memory);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = ManaFindClient(Adapter);
    if (!NT_SUCCESS(Status))
        return Status;

    ManaInitPortBuffers(Adapter);
    Status = ManaStartPort(Adapter);
    if (!NT_SUCCESS(Status))
        MANA_TRACE("Starting the vport failed 0x%X\r\n", Status);

    return Status;
}

VOID
NTAPI
ManaShutdownController(
    _In_ PVOID Context)
{
    PMANA_PORT Port = &ManaAdapter.Port;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Context);

    Status = ManaConfigVportRx(Port, FALSE);
    if (NT_SUCCESS(Status))
        Status = ManaReleaseHandle(MANA_DEREGISTER_FILTER, Port->Filter);
    if (NT_SUCCESS(Status))
        Status = ManaDestroyWqObject(GDMA_RQ, Port->RxWqObj);
    if (NT_SUCCESS(Status))
        Status = ManaDestroyWqObject(GDMA_SQ, Port->TxWqObj);
    if (NT_SUCCESS(Status))
        Status = ManaReleaseHandle(MANA_DEREGISTER_HW_PORT, Port->Vport);
    if (NT_SUCCESS(Status))
        Status = ManaDeregisterDevice(&ManaAdapter.Gdma);
    if (NT_SUCCESS(Status))
        Status = ManaStopHwc(&ManaAdapter.Gdma);

    if (!NT_SUCCESS(Status))
        MANA_TRACE("Shutdown stopped at 0x%X\r\n", Status);
}

NTSTATUS
NTAPI
ManaGetTxPacket(
    _In_ PVOID Context,
    _Out_ PULONG Handle)
{
    PMANA_PORT Port = &ManaAdapter.Port;
    MANA_COMPLETION Completion;
    ULONG Index;

    UNREFERENCED_PARAMETER(Context);

    /* A late send completion frees the buffer */
    RtlZeroMemory(&Completion, sizeof(Completion));
    if (ManaPollCq(&Port->TxCq, &Completion, 1, TRUE) > 0)
        Port->TxBusy[Port->TxIndex] = 0;

    if (Port->TxBufferSize > Port->PageSize || Port->TxBuffers == NULL)
    {
        MANA_TRACE("No usable transmit buffer\r\n");
        return STATUS_INVALID_PARAMETER;
    }

    Index = Port->TxIndex;
    if (Port->TxBusy[Index])
    {
        MANA_TRACE("Transmit buffer %u busy\r\n", Index);
        return STATUS_IO_TIMEOUT;
    }

    KeMemoryBarrier();
    Port->TxIndex = (Port->TxIndex + 1) % MANA_TX_BUFFERS;
    *Handle = Index | TRANSMIT_HANDLE;
    return STATUS_SUCCESS;
}

/**
 * @brief Sends one frame and waits for its completion.
 */
static
NTSTATUS
ManaTransmit(
    _Inout_ PMANA_PORT Port,
    _In_ PUCHAR Frame,
    _In_ ULONG Length)
{
    MANA_WORK_REQUEST Request;
    MANA_COMPLETION Completion;
    GDMA_SGE Sge;
    ULONG64 Oob;
    USHORT EtherType;
    NTSTATUS Status;

    /* Either byte order counts as IPv6 */
    EtherType = *(PUSHORT)(Frame + MANA_ETHERTYPE_OFFSET);
    if (EtherType == MANA_ETHERTYPE_IPV6 || EtherType == RtlUshortByteSwap(MANA_ETHERTYPE_IPV6))
        Oob = MANA_TX_OOB_OUTER_IPV6;
    else
        Oob = MANA_TX_OOB_OUTER_IPV4;

    Oob |= (ULONG)(Port->TxCq.Id << MANA_TX_OOB_VCQ_SHIFT);

    Sge.Address = KdGetPhysicalAddress(Frame).QuadPart;
    Sge.MemKey = Port->TxMemKey;
    Sge.Size = Length;

    RtlZeroMemory(&Request, sizeof(Request));
    Request.Sgl = &Sge;
    Request.SgeCount = 1;
    Request.InlineOobSize = sizeof(Oob);
    Request.InlineOob = &Oob;

    Status = ManaPostWork(&Port->TxSq, &Request);
    if (!NT_SUCCESS(Status))
    {
        KdNetErrorString = L"Error: The Tx completion status error";
        MANA_TRACE("Posting the frame failed 0x%X\r\n", Status);
        return Status;
    }

    RtlZeroMemory(&Completion, sizeof(Completion));
    if (ManaPollCq(&Port->TxCq, &Completion, 1, FALSE) != 1)
    {
        MANA_TRACE("No transmit completion\r\n");
        return STATUS_UNSUCCESSFUL;
    }

    Port->TxSq.Tail += Request.WqeUnits;
    if (MANA_CQE_TYPE(Completion.Data[0]) != CQE_TX_OKAY ||
        MANA_CQE_CLIENT(Completion.Data[0]) != MANA_CQE_COMPLETION)
    {
        MANA_TRACE("Transmit completion 0x%X\r\n", Completion.Data[0]);
        return STATUS_UNSUCCESSFUL;
    }

    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
ManaSendTxPacket(
    _In_ PVOID Context,
    _In_ ULONG Handle,
    _In_ ULONG Length)
{
    PMANA_PORT Port = &ManaAdapter.Port;
    ULONG Index = MANA_HANDLE_INDEX(Handle);
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Context);

    /* Stays busy when the send fails, a later completion clears it */
    Port->TxBusy[Index] = 1;
    Status = ManaTransmit(Port, Port->TxBuffers + (ULONG)(Handle << PAGE_SHIFT), Length);
    if (!NT_SUCCESS(Status))
    {
        MANA_TRACE("Send failed 0x%X\r\n", Status);
        return Status;
    }

    KeMemoryBarrier();
    Port->TxLength[Index] = Length;
    Port->TxBusy[Index] = 0;
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
ManaGetRxPacket(
    _In_ PVOID Context,
    _Out_ PULONG Handle,
    _Out_ PVOID *Packet,
    _Out_ PULONG Length)
{
    PMANA_PORT Port = &ManaAdapter.Port;
    MANA_COMPLETION Completion;
    PMANA_RXCOMP_OOB Oob = (PMANA_RXCOMP_OOB)Completion.Data;
    ULONG Total;
    ULONG Slot;
    ULONG Index;
    LONG Read;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Context);

    RtlZeroMemory(&Completion, sizeof(Completion));
    Read = ManaReadCqe(&Port->RxCq, &Completion);
    if (Read == 0)
        return STATUS_IO_TIMEOUT;

    if (Read < 0)
    {
        KdNetErrorString = L"Error: HW still owns the Rx queue entry";
        return STATUS_IO_TIMEOUT;
    }

    Port->RxRq.Tail++;
    if (MANA_CQE_TYPE(Oob->Header) != CQE_RX_OKAY ||
        MANA_CQE_CLIENT(Oob->Header) != MANA_CQE_COMPLETION)
    {
        KdNetErrorString = L"Error: The Rx completion status error";
        MANA_TRACE("Receive completion 0x%X\r\n", Oob->Header);
        return STATUS_IO_TIMEOUT;
    }

    Status = ManaPopRx(Port, &Slot);
    if (!NT_SUCCESS(Status))
        return Status;

    Total = 0;
    for (Index = 0; Index < MANA_RX_PACKET_COUNT; Index++)
        Total += Oob->PacketInfo[Index].PacketLength;

    *Handle = Slot;
    *Packet = Port->RxBuffers + (Slot << PAGE_SHIFT);
    *Length = Total;
    Port->RxLength[Slot] = Total;
    return STATUS_SUCCESS;
}

VOID
NTAPI
ManaReleaseRxPacket(
    _In_ PVOID Context,
    _In_ ULONG Handle)
{
    PMANA_PORT Port = &ManaAdapter.Port;

    UNREFERENCED_PARAMETER(Context);

    Port->RxLength[MANA_HANDLE_INDEX(Handle)] = 0;
    KeMemoryBarrier();
    if (!NT_SUCCESS(ManaPushRx(Port)))
        MANA_TRACE("Returning receive buffer %u failed\r\n", MANA_HANDLE_INDEX(Handle));
}

PVOID
NTAPI
ManaGetPacketAddress(
    _In_ PVOID Context,
    _In_ ULONG Handle)
{
    PMANA_PORT Port = &ManaAdapter.Port;

    UNREFERENCED_PARAMETER(Context);

    if (Handle & TRANSMIT_HANDLE)
        return Port->TxBuffers + (ULONG)(Handle << PAGE_SHIFT);

    return Port->RxBuffers + (ULONG)(Handle << PAGE_SHIFT);
}

ULONG
NTAPI
ManaGetPacketLength(
    _In_ PVOID Context,
    _In_ ULONG Handle)
{
    PMANA_PORT Port = &ManaAdapter.Port;

    UNREFERENCED_PARAMETER(Context);

    if (Handle & TRANSMIT_HANDLE)
        return Port->TxLength[MANA_HANDLE_INDEX(Handle)];

    return Port->RxLength[MANA_HANDLE_INDEX(Handle)];
}
