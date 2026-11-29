/*
 * PROJECT:     ReactOS Fungible KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Global header for kd_02_1dad
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <ntifs.h>
#include <arc/arc.h>
#include <kdnetshareddata.h>
#include <kdnetextensibility.h>

/* PCI identity ***************************************************************/

#define FUN_PCI_VENDOR_ID               0x1DAD
#define FUN_PCI_DEVICE_ETH_PF           0x0101
#define FUN_PCI_DEVICE_ETH_PF2          0x010A

#define FUN_PCI_CFG_COMMAND             0x04
#define FUN_PCI_COMMAND_MEM_MASTER      0x0006

/* Controller registers, laid out like NVMe *********************************/

#define FUN_REG_CAP                     0x00
#define FUN_REG_CC                      0x14
#define FUN_REG_CSTS                    0x1C
#define FUN_REG_AQA                     0x24
#define FUN_REG_ASQ                     0x28
#define FUN_REG_ACQ                     0x30
#define FUN_REG_DOORBELLS               0x1000

#define FUN_CAP_TIMEOUT_SHIFT           24
#define FUN_CAP_TIMEOUT_MASK            0xFF
#define FUN_CAP_STRIDE_SHIFT            32
#define FUN_CAP_STRIDE_MASK             0xF

/* CAP.TO counts 500 ms units; one ready poll is 1 ms */
#define FUN_READY_POLLS_PER_TIMEOUT     500
#define FUN_READY_POLL_US               1000

#define FUN_CC_ENABLE                   0x00000001
#define FUN_CC_MPS_MASK                 0x00000780
#define FUN_CC_IOSQES_SHIFT             16
#define FUN_CC_IOCQES_SHIFT             20
#define FUN_CC_QES_MASK                 0xF
#define FUN_CC_QES_64                   6

#define FUN_CSTS_READY                  0x00000001
#define FUN_CSTS_FATAL                  0x00000002
#define FUN_CSTS_UNREADABLE             0xFFFFFFFF

/* Queue geometry *************************************************************/

#define FUN_ADMIN_DEPTH                 32
#define FUN_ADMIN_ENTRY_SIZE            64
#define FUN_DATA_DEPTH                  128
#define FUN_DATA_ENTRY_SIZE             64
#define FUN_DATA_BUFFERS                (FUN_DATA_DEPTH - 1)
#define FUN_BUFFER_SIZE                 0x1000
#define FUN_BUFFER_SIZE_LOG2            12
#define FUN_RQE_SIZE_LOG2               3
#define FUN_SQE_SIZE_LOG2               6
#define FUN_HEAD_WB_SIZE_LOG2           3

/* AQA holds depth minus one for both admin queues */
#define FUN_AQA_VALUE                   (((FUN_ADMIN_DEPTH - 1) << 16) | (FUN_ADMIN_DEPTH - 1))

/* Doorbell slots: SQs even, CQs odd */
#define FUN_DB_ADMIN_SQ                 0
#define FUN_DB_ADMIN_CQ                 1
#define FUN_DB_RQ                       2
#define FUN_DB_RX_CQ                    3
#define FUN_DB_TX_SQ                    4

/* Device object IDs this module creates */
#define FUN_ADMIN_CQ_ID                 0
#define FUN_RX_QUEUE_ID                 1
#define FUN_TX_QUEUE_ID                 2
#define FUN_PORT_ID                     0
#define FUN_FLOW_ID                     0
#define FUN_HCI_ID_INVALID              0xFFFFFFFF
#define FUN_INTID_NONE                  0xFFFF

/* Admin interface, see Linux fungible/funcore/fun_hci.h ********************/

#define FUN_ADMIN_OP_BIND               0x01
#define FUN_ADMIN_OP_EPCQ               0x11
#define FUN_ADMIN_OP_EPSQ               0x12
#define FUN_ADMIN_OP_PORT               0x13
#define FUN_ADMIN_OP_ETH                0x14
#define FUN_ADMIN_OP_VI                 0x15

#define FUN_ADMIN_SUBOP_CREATE          0x10
#define FUN_ADMIN_SUBOP_DESTROY         0x11
#define FUN_ADMIN_SUBOP_READ            0x15
#define FUN_ADMIN_SUBOP_WRITE           0x16
#define FUN_ADMIN_SUBOP_NOTIFY          0x17

#define FUN_ADMIN_BIND_TYPE_EPCQ        0x1
#define FUN_ADMIN_BIND_TYPE_EPSQ        0x2
#define FUN_ADMIN_BIND_TYPE_PORT        0x3
#define FUN_ADMIN_BIND_TYPE_VI          0x5
#define FUN_ADMIN_BIND_TYPE_ETH         0x6

#define FUN_ADMIN_PORT_KEY_MACADDR      0x06
#define FUN_ADMIN_PORT_KEY_ENABLE       0x09
#define FUN_ADMIN_PORT_KEY_DISABLE      0x0A
#define FUN_PORT_KEY_SHIFT              56
#define FUN_MAC_ADDRESS_MASK            0x0000FFFFFFFFFFFFULL

#define FUN_PORT_FLAG_MAC_UP            0x02
#define FUN_PORT_SPEED_UNIT_MBPS        10

#define FUN_ADMIN_EPSQ_CREATE_FLAG_HEAD_WB_ADDRESS  0x0010
#define FUN_ADMIN_EPSQ_CREATE_FLAG_RQ               0x0080
#define FUN_ADMIN_EPCQ_CREATE_FLAG_RQ               0x0080

/* Extra EPCQ flag the device expects next to the RQ flag */
#define FUN_ADMIN_EPCQ_CREATE_FLAG_HIGH 0x0800

/* Command budget and link wait, in 1 ms admin CQ polls */
#define FUN_ADMIN_POLL_US               1000
#define FUN_ADMIN_DEFAULT_POLLS         2000
#define FUN_LINK_POLL_STEP              100
#define FUN_LINK_POLL_LIMIT             2000

/* Tx completion waits, in microseconds */
#define FUN_TX_POLL_US                  10
#define FUN_TX_SEND_TIMEOUT_US          100000
#define FUN_TX_SHUTDOWN_TIMEOUT_US      250000

/* Rx doorbells are batched */
#define FUN_RX_DOORBELL_BATCH           32

#define FUN_CQE_PHASE                   0x0001
#define FUN_CQE_EVENT_SQHD              0xFFFF

#define FUN_ETH_OP_TX                   0x01
#define FUN_DATAOP_GL                   0x02

#define FUN_CONTEXT_SIZE                0x108000

/* Wire structures, all multi-byte fields big endian ************************/

#include <pshpack1.h>

typedef struct _FUN_ADMIN_HEADER
{
    UCHAR Op;
    UCHAR Len8;
    USHORT Flags;
    UCHAR SubOff8;
    UCHAR Ret;
    USHORT Cid;
} FUN_ADMIN_HEADER, *PFUN_ADMIN_HEADER;

typedef struct _FUN_ADMIN_SUBOP
{
    UCHAR SubOp;
    UCHAR Reserved;
    USHORT Flags;
    ULONG Id;
} FUN_ADMIN_SUBOP, *PFUN_ADMIN_SUBOP;

typedef struct _FUN_SIMPLE_REQUEST
{
    FUN_ADMIN_HEADER Header;
    FUN_ADMIN_SUBOP Sub;
} FUN_SIMPLE_REQUEST, *PFUN_SIMPLE_REQUEST;

typedef struct _FUN_BIND_ENTRY
{
    UCHAR Type;
    UCHAR Reserved[3];
    ULONG Id;
} FUN_BIND_ENTRY, *PFUN_BIND_ENTRY;

typedef struct _FUN_BIND_REQUEST
{
    FUN_ADMIN_HEADER Header;
    FUN_BIND_ENTRY Entry[2];
} FUN_BIND_REQUEST, *PFUN_BIND_REQUEST;

/* Port read and write carry a single key/value word */
typedef struct _FUN_PORT_KEY_REQUEST
{
    FUN_ADMIN_HEADER Header;
    FUN_ADMIN_SUBOP Sub;
    ULONG64 KeyData;
} FUN_PORT_KEY_REQUEST, *PFUN_PORT_KEY_REQUEST;

/* Ethernet and VI create share one layout */
typedef struct _FUN_FLOW_REQUEST
{
    FUN_ADMIN_HEADER Header;
    FUN_ADMIN_SUBOP Sub;
    ULONG Reserved;
    ULONG PortId;
} FUN_FLOW_REQUEST, *PFUN_FLOW_REQUEST;

typedef struct _FUN_EPCQ_CREATE_REQUEST
{
    FUN_ADMIN_HEADER Header;
    FUN_ADMIN_SUBOP Sub;
    ULONG EpsqId;
    UCHAR Reserved1;
    UCHAR EntrySizeLog2;
    USHORT Entries;
    ULONG64 Address;
    USHORT Tailroom;
    UCHAR Headroom;
    UCHAR IntCoalKBytes;
    UCHAR IntCoalEntries;
    UCHAR IntCoalUsecs;
    USHORT IntId;
    ULONG ScanStartId;
    ULONG ScanEndId;
    USHORT TphCpuId;
    UCHAR Reserved3[6];
} FUN_EPCQ_CREATE_REQUEST, *PFUN_EPCQ_CREATE_REQUEST;

typedef struct _FUN_EPSQ_CREATE_REQUEST
{
    FUN_ADMIN_HEADER Header;
    FUN_ADMIN_SUBOP Sub;
    ULONG EpcqId;
    UCHAR Reserved1;
    UCHAR EntrySizeLog2;
    USHORT Entries;
    ULONG64 Address;
    UCHAR Reserved2[3];
    UCHAR IntCoalKBytes;
    UCHAR IntCoalEntries;
    UCHAR IntCoalUsecs;
    USHORT IntId;
    ULONG ScanStartId;
    ULONG ScanEndId;
    UCHAR Reserved3[4];
    USHORT TphCpuId;
    UCHAR BufferSizeLog2;
    UCHAR HeadWbSizeLog2;
    ULONG64 HeadWbAddress;
} FUN_EPSQ_CREATE_REQUEST, *PFUN_EPSQ_CREATE_REQUEST;

typedef struct _FUN_CQE_INFO
{
    USHORT SqHead;
    USHORT SqId;
    USHORT Cid;
    USHORT SfPhase;
} FUN_CQE_INFO, *PFUN_CQE_INFO;

typedef struct _FUN_PORT_EVENT
{
    FUN_ADMIN_HEADER Header;
    UCHAR SubOp;
    UCHAR Reserved;
    USHORT PortId;
    ULONG Speed;
    UCHAR LinkState;
    UCHAR MissedEvents;
} FUN_PORT_EVENT, *PFUN_PORT_EVENT;

typedef struct _FUN_ADMIN_CQE
{
    union
    {
        FUN_ADMIN_HEADER Header;
        FUN_PORT_EVENT Event;
        UCHAR Data[FUN_ADMIN_ENTRY_SIZE - sizeof(FUN_CQE_INFO)];
    };
    FUN_CQE_INFO Info;
} FUN_ADMIN_CQE, *PFUN_ADMIN_CQE;

typedef struct _FUN_ETH_CQE
{
    UCHAR Op;
    UCHAR Len8;
    UCHAR Nsgl;
    UCHAR ReprIdn;
    ULONG PacketLength;
    UCHAR Reserved[FUN_DATA_ENTRY_SIZE - 8 - sizeof(FUN_CQE_INFO)];
    FUN_CQE_INFO Info;
} FUN_ETH_CQE, *PFUN_ETH_CQE;

typedef struct _FUN_ETH_TX_REQUEST
{
    UCHAR Op;
    UCHAR Len8;
    USHORT Flags;
    UCHAR SubOff8;
    UCHAR ReprIdn;
    USHORT EncapProto;
    USHORT Offload[8];
    struct
    {
        UCHAR Nsgl;
        UCHAR Flags;
        UCHAR NGather;
        UCHAR NScatter;
        ULONG TotalLength;
    } DataOp;
    struct
    {
        UCHAR SubOp;
        UCHAR Flags;
        USHORT Offset;
        ULONG Length;
        ULONG64 Address;
    } Gather;
} FUN_ETH_TX_REQUEST, *PFUN_ETH_TX_REQUEST;

typedef union _FUN_SQE
{
    UCHAR Raw[FUN_ADMIN_ENTRY_SIZE];
} FUN_SQE, *PFUN_SQE;

typedef union _FUN_TX_SQE
{
    FUN_ETH_TX_REQUEST Request;
    UCHAR Raw[FUN_DATA_ENTRY_SIZE];
} FUN_TX_SQE, *PFUN_TX_SQE;

#include <poppack.h>

C_ASSERT(sizeof(FUN_SIMPLE_REQUEST) == 16);
C_ASSERT(sizeof(FUN_BIND_REQUEST) == 24);
C_ASSERT(sizeof(FUN_PORT_KEY_REQUEST) == 24);
C_ASSERT(sizeof(FUN_FLOW_REQUEST) == 24);
C_ASSERT(sizeof(FUN_EPCQ_CREATE_REQUEST) == 56);
C_ASSERT(sizeof(FUN_EPSQ_CREATE_REQUEST) == 64);
C_ASSERT(sizeof(FUN_ADMIN_CQE) == FUN_ADMIN_ENTRY_SIZE);
C_ASSERT(sizeof(FUN_ETH_CQE) == FUN_DATA_ENTRY_SIZE);
C_ASSERT(sizeof(FUN_ETH_TX_REQUEST) == 48);

/* Hardware context ***********************************************************/

typedef union _FUN_BUFFER
{
    USHORT NextFree;
    UCHAR Data[FUN_BUFFER_SIZE];
} FUN_BUFFER, *PFUN_BUFFER;

/* Lives in the hardware context kdnet allocates, which is page aligned */
typedef struct _FUN_ADAPTER
{
    union
    {
        FUN_SQE AdminSq[FUN_ADMIN_DEPTH];
        UCHAR AdminSqPage[FUN_BUFFER_SIZE];
    };
    union
    {
        FUN_ADMIN_CQE AdminCq[FUN_ADMIN_DEPTH];
        UCHAR AdminCqPage[FUN_BUFFER_SIZE];
    };
    FUN_TX_SQE TxSq[FUN_DATA_DEPTH];
    FUN_ETH_CQE RxCq[FUN_DATA_DEPTH];
    union
    {
        ULONG64 Rq[FUN_DATA_DEPTH];
        UCHAR RqPage[FUN_BUFFER_SIZE];
    };
    FUN_BUFFER TxBuffer[FUN_DATA_BUFFERS];
    FUN_BUFFER RxBuffer[FUN_DATA_BUFFERS];

    /* Software state, in the last page */
    PKDNET_SHARED_DATA KdNet;
    PUCHAR Bar;
    ULONG ControllerConfig;
    ULONG ReadyPolls;
    ULONG DoorbellStride;
    BOOLEAN AdminDisabled;

    PULONG AdminSqDoorbell;
    PULONG AdminCqDoorbell;
    USHORT AdminSqTail;
    USHORT AdminCqHead;
    UCHAR AdminCqPhase;

    PULONG TxDoorbell;
    USHORT TxProduce;
    USHORT TxConsume;
    USHORT TxFreeHead;
    USHORT TxSlotBuffer[FUN_DATA_DEPTH];

    PULONG RqDoorbell;
    PULONG RxCqDoorbell;
    USHORT RxCqHead;
    UCHAR RxCqPhase;
    USHORT RqConsume;
    USHORT RqProduce;
    ULONG RqPending;
    USHORT RqSlotBuffer[FUN_DATA_DEPTH];
    USHORT RxLength[FUN_DATA_BUFFERS];

    /* Device writes the Tx SQ head here */
    volatile ULONG64 TxHeadWriteBack;
} FUN_ADAPTER, *PFUN_ADAPTER;

C_ASSERT(FIELD_OFFSET(FUN_ADAPTER, TxSq) % FUN_BUFFER_SIZE == 0);
C_ASSERT(FIELD_OFFSET(FUN_ADAPTER, TxBuffer) % FUN_BUFFER_SIZE == 0);
C_ASSERT(FIELD_OFFSET(FUN_ADAPTER, RxBuffer) % FUN_BUFFER_SIZE == 0);
C_ASSERT(sizeof(FUN_ADAPTER) <= FUN_CONTEXT_SIZE);

/* funadmin.c */
PULONG
FunDoorbell(
    _In_ PFUN_ADAPTER Adapter,
    _In_ ULONG Index);

NTSTATUS
FunAdminPoll(
    _Inout_ PFUN_ADAPTER Adapter,
    _Out_writes_bytes_opt_(ResponseLength) PVOID Response,
    _In_ ULONG ResponseLength,
    _In_ ULONG Polls,
    _Out_opt_ PULONG Ret);

NTSTATUS
FunAdminSubmit(
    _Inout_ PFUN_ADAPTER Adapter,
    _In_ PVOID Request,
    _Out_writes_bytes_opt_(ResponseLength) PVOID Response,
    _In_ ULONG ResponseLength);

NTSTATUS
FunSetControllerEnable(
    _Inout_ PFUN_ADAPTER Adapter,
    _In_ ULONG From,
    _In_ ULONG To);

NTSTATUS
FunStartAdminQueue(
    _Inout_ PFUN_ADAPTER Adapter);

NTSTATUS
FunDestroyObject(
    _Inout_ PFUN_ADAPTER Adapter,
    _In_ UCHAR Op,
    _In_ ULONG Id);

NTSTATUS
FunBindObjects(
    _Inout_ PFUN_ADAPTER Adapter,
    _In_ UCHAR FirstType,
    _In_ ULONG FirstId,
    _In_ UCHAR SecondType,
    _In_ ULONG SecondId);

NTSTATUS
FunCreateSq(
    _Inout_ PFUN_ADAPTER Adapter,
    _In_ USHORT Flags,
    _In_ ULONG Id,
    _In_ UCHAR EntrySizeLog2,
    _In_ ULONG64 RingAddress,
    _In_ ULONG64 HeadWbAddress,
    _In_ UCHAR BufferSizeLog2);

NTSTATUS
FunWritePortKey(
    _Inout_ PFUN_ADAPTER Adapter,
    _In_ UCHAR Key,
    _In_ ULONG64 Value);

/* funeth.c */
NTSTATUS NTAPI KdFunInitializeController(_In_ PKDNET_SHARED_DATA KdNet);
VOID NTAPI KdFunShutdownController(_In_ PVOID Adapter);
NTSTATUS NTAPI KdFunGetTxPacket(_In_ PVOID Adapter, _Out_ PULONG Handle);
NTSTATUS NTAPI KdFunSendTxPacket(_In_ PVOID Adapter, _In_ ULONG Handle, _In_ ULONG Length);
NTSTATUS NTAPI KdFunGetRxPacket(_In_ PVOID Adapter, _Out_ PULONG Handle, _Out_ PVOID *Packet, _Out_ PULONG Length);
VOID NTAPI KdFunReleaseRxPacket(_In_ PVOID Adapter, _In_ ULONG Handle);
PVOID NTAPI KdFunGetPacketAddress(_In_ PVOID Adapter, _In_ ULONG Handle);
ULONG NTAPI KdFunGetPacketLength(_In_ PVOID Adapter, _In_ ULONG Handle);
