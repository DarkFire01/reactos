/*
 * PROJECT:     ReactOS Emulex OneConnect KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Global header for kd_02_10df and kd_02_19a2
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <ntifs.h>
#include <arc/arc.h>
#include <kdnetshareddata.h>
#include <kdnetextensibility.h>

/* PCI identity ***************************************************************/

#define BE_VENDOR_EMULEX                0x10DF
#define BE_VENDOR_SERVERENGINES         0x19A2

#define BE_PCI_CFG_REVISION             0x08
#define BE_PCI_CFG_SLI_INTF             0x58

/* SLI_INTF register in config space */
#define BE_SLI_INTF_VALID_MASK          0xE0000000
#define BE_SLI_INTF_VALID               0xC0000000
#define BE_SLI_INTF_FT_VF               0x00000001
#define BE_SLI_INTF_REV(x)              (((x) >> 4) & 0xF)
#define BE_SLI_INTF_FAMILY(x)           (((x) >> 8) & 0xF)
#define BE_SLI_INTF_IF_TYPE(x)          (((x) >> 12) & 0xF)
#define BE_SLI_INTF_HINT1(x)            (((x) >> 16) & 0xFF)
#define BE_SLI_REV_4                    4
#define BE_SLI_HINT1_SLIPORT            2
#define BE_SLI_IF_TYPE_2                2

/* ASIC family reported in SLI_INTF */
#define BE_FAMILY_BE2                   0x0
#define BE_FAMILY_BE3                   0x1
#define BE_FAMILY_SKYHAWK               0x2
#define BE_FAMILY_LANCER_A0             0xA
#define BE_FAMILY_LANCER_B0             0xB
#define BE_FAMILY_SKYHAWK_B             0xF

/* Chip codes: generation in bits 15:8, PCI revision in bits 7:0 */
#define BE_CHIP_BE2                     0x100
#define BE_CHIP_BE3                     0x200
#define BE_CHIP_SKYHAWK                 0x300
#define BE_CHIP_LANCER                  0xB00

/* CSR BAR (pcicfg shadow) registers ******************************************/

#define BE_CSR_UE_STATUS_LOW            0x0A0
#define BE_CSR_UE_STATUS_HIGH           0x0A4
#define BE_CSR_UE_MASK_LOW              0x0A8
#define BE_CSR_UE_MASK_HIGH             0x0AC
#define BE_CSR_SEMAPHORE_BE             0x07C
#define BE_CSR_SEMAPHORE_SH             0x094
#define BE_CSR_INT_CTRL                 0x0FC
#define BE_CSR_FUNC_NUM_SH              0x200
#define BE_CSR_SLIPORT_STATUS           0x404
#define BE_CSR_SLIPORT_CONTROL          0x408

#define BE_INT_CTRL_HOSTINTR            0x20000000
#define BE_INT_CTRL_BIT1                0x00000002
#define BE_INT_CTRL_PFUNC(x)            (((x) >> 26) & 0x7)

#define BE_POST_STAGE_MASK              0x0000FFFF
#define BE_POST_STAGE_ARMFW_READY       0xC000
#define BE_POST_ERROR                   0x80000000

#define BE_SLIPORT_STATUS_ERR           0x80000000
#define BE_SLIPORT_STATUS_RN            0x01000000
#define BE_SLIPORT_STATUS_RDY           0x00800000
#define BE_SLIPORT_CONTROL_RESET        0x08400000

/* Doorbell BAR registers *****************************************************/

#define BE_DB_RQ                        0x100
#define BE_DB_CQ                        0x120
#define BE_DB_MBOX                      0x160
#define BE_DB_TXULP_DEFAULT             0x060

#define BE_DB_RQ_ID_MASK                0x3FF
#define BE_DB_RQ_POSTED_ONE             (1 << 24)
#define BE_DB_CQ_ID_MASK                0x3FF
#define BE_DB_CQ_POPPED_ONE             (1 << 16)
#define BE_DB_TX_ID_MASK                0x7FF
#define BE_DB_TX_POSTED_TWO             (2 << 16)

#define BE_MBOX_DB_READY                0x1
#define BE_MBOX_DB_HI                   0x2

/* Mailbox command interface **************************************************/

#define BE_WRB_SIZE                     256
#define BE_WRB_EMBEDDED                 0x1

#define BE_SUBSYS_COMMON                1
#define BE_SUBSYS_ETH                   3

#define BE_OP_COMMON_MAC_QUERY          1
#define BE_OP_COMMON_LINK_STATUS        5
#define BE_OP_COMMON_CQ_CREATE          12
#define BE_OP_COMMON_EQ_CREATE          13
#define BE_OP_COMMON_IF_CREATE          50
#define BE_OP_COMMON_IF_DESTROY         51
#define BE_OP_COMMON_CQ_DESTROY         54
#define BE_OP_COMMON_EQ_DESTROY         55
#define BE_OP_COMMON_SET_LINK_SPEED     57
#define BE_OP_COMMON_QUERY_FW_CONFIG    58
#define BE_OP_COMMON_FUNCTION_RESET     61
#define BE_OP_COMMON_GET_PHY_DETAILS    102
#define BE_OP_COMMON_SET_DRIVER_CAPS    103

#define BE_OP_ETH_TX_CREATE             7
#define BE_OP_ETH_RX_CREATE             8
#define BE_OP_ETH_TX_DESTROY            9
#define BE_OP_ETH_RX_DESTROY            10

/* A driver capabilities reply of 2 still counts as success */
#define BE_STATUS_DRIVER_CAPS_PARTIAL   0x02

#define BE_MBOX_TIMEOUT                 10000000
#define BE_RESET_TIMEOUT                20000000
#define BE_POST_TIMEOUT                 400000
#define BE_SLIPORT_RESET_TIMEOUT        20000

/* Interface flags */
#define BE_IF_FLAGS_PROMISCUOUS         0x008
#define BE_IF_FLAGS_BROADCAST           0x010
#define BE_IF_FLAGS_UNTAGGED            0x020
#define BE_IF_FLAGS_MCAST_PROMISCUOUS   0x200

#define BE_FW_MODE_NIC                  0x00000002
#define BE_FW_CAPS_PROMISCUOUS          0x00000004

#define BE_DRIVER_CAPS                  0x6

#define BE_PHY_INTERFACE_BASET_10G      6
#define BE_LINK_SPEED_1G                3
#define BE_LINK_SPEED_AUTO_V0           3
#define BE_LINK_SPEED_AUTO_V1           2
#define BE_DUPLEX_FULL                  2

/* Queue context fields */
#define BE_CQ_COUNT_SHIFT               27
#define BE_CQ_CTX_VALID                 0x20000000
#define BE_CQ_CTX_SOLEVENT              0x40000000
#define BE_CQ_CTX_V0_EQID_SHIFT         22
#define BE_CQ_CTX_V0_FUNC_SHIFT         4
#define BE_CQ_PAGE_SIZE_4K              1

#define BE_EQ_CTX_VALID                 0x20000000
#define BE_EQ_CTX_COUNT_1024            (2 << 26)
#define BE_EQ_CTX_FUNC_SHIFT            4
#define BE_EQ_CTX_DELAY_MAX             (0x3FF << 13)

#define BE_TX_RING_TYPE_STANDARD        2
#define BE_TX_ULP_NUM                   1
#define BE_TX_QUEUE_SIZE_256            9
#define BE_TX_CTX_V0_SIZE_SHIFT         16
#define BE_TX_CTX_V0_VALID              0x80000000
#define BE_TX_CTX_V0_FUNC_SHIFT         14
#define BE_TX_CTX_V0_CQ_VALID           0x40000000
#define BE_TX_CTX_V0_EXTRA              0x00008000

#define BE_RX_FRAG_SIZE_2K              11
#define BE_RX_MAX_FRAME                 1514

/* Ring sizes and buffer layout ***********************************************/

#define BE_EQ_RING_SIZE                 0x1000
#define BE_TX_CQ_RING_SIZE              0x1000
#define BE_TX_RING_SIZE                 0x1000
#define BE_RX_CQ_RING_SIZE              0x4000
#define BE_RX_RING_SIZE                 0x2000

#define BE_BUFFER_SIZE                  2048
#define BE_BUFFER_SLOTS_MAX             1025
#define BE_HANDLE_INDEX_MASK            0x1FFFFFFF
#define BE_MAX_TX_LENGTH                1514
#define BE_TX_TIMEOUT                   100000

#define BE_CONTEXT_SIZE                 0x2169F4

/* Queue entries **************************************************************/

typedef struct _BE_CQ_ENTRY
{
    ULONG Dword[4];
} BE_CQ_ENTRY, *PBE_CQ_ENTRY;

#define BE_CQE_VALID                    0x80000000
#define BE_RX_CQE_LENGTH(e)             (((e)->Dword[0] >> 16) & 0x3FFF)
#define BE_RX_CQE_FLUSH_MASK            0xE0000000
#define BE_RX_CQE_VALID_DWORD           2
#define BE_TX_CQE_VALID_DWORD           3

typedef struct _BE_RX_ENTRY
{
    ULONG AddressHigh;
    ULONG AddressLow;
} BE_RX_ENTRY, *PBE_RX_ENTRY;

#define BE_TXHDR_COMPLETE               0x00000001
#define BE_TXHDR_CRC                    0x00000004
#define BE_TXHDR_NUM_WRB_MASK           0x0003E000
#define BE_TXHDR_NUM_WRB(n)             ((n) << 13)

typedef union _BE_TX_ENTRY
{
    struct
    {
        ULONG Reserved[2];
        ULONG Control;
        USHORT Length;
        USHORT VlanTag;
    } Header;
    struct
    {
        ULONG AddressHigh;
        ULONG AddressLow;
        ULONG Reserved;
        USHORT Length;
        USHORT Reserved2;
    } Fragment;
} BE_TX_ENTRY, *PBE_TX_ENTRY;

/* Mailbox WRB layout *********************************************************/

typedef struct _BE_CMD_HEADER
{
    UCHAR Opcode;
    UCHAR Subsystem;
    UCHAR Port;
    UCHAR Domain;
    union
    {
        ULONG Timeout;
        struct
        {
            UCHAR Status;
            UCHAR AdditionalStatus;
            USHORT Reserved;
        };
    };
    ULONG RequestLength;
    UCHAR Version;
    UCHAR Reserved2[3];
} BE_CMD_HEADER, *PBE_CMD_HEADER;

typedef struct _BE_WRB
{
    ULONG Flags;
    ULONG PayloadLength;
    ULONG Tag[2];
    ULONG Reserved;
    BE_CMD_HEADER Header;
    UCHAR Payload[BE_WRB_SIZE - 20 - sizeof(BE_CMD_HEADER)];
} BE_WRB, *PBE_WRB;

C_ASSERT(sizeof(BE_WRB) == BE_WRB_SIZE);

/* Command payloads, laid out as the firmware reads them */
#include <pshpack1.h>
typedef struct _BE_REQ_QUEUE_CREATE
{
    USHORT NumPages;
    UCHAR PageSize;
    UCHAR Reserved;
    ULONG Context[4];
    ULONG64 Pages[8];
} BE_REQ_QUEUE_CREATE, *PBE_REQ_QUEUE_CREATE;

typedef struct _BE_REQ_RX_CREATE
{
    USHORT CqId;
    UCHAR FragSize;
    UCHAR NumPages;
    ULONG64 Pages[2];
    ULONG InterfaceId;
    USHORT MaxFrameSize;
    USHORT Reserved;
    ULONG RssQueue;
} BE_REQ_RX_CREATE, *PBE_REQ_RX_CREATE;

typedef struct _BE_REQ_TX_CREATE
{
    UCHAR NumPages;
    UCHAR UlpNum;
    UCHAR Type;
    UCHAR BoundPort;
    union
    {
        struct
        {
            USHORT InterfaceId;
            UCHAR QueueSize;
            UCHAR Reserved0;
            ULONG Reserved1;
            USHORT CqId;
            USHORT Reserved2;
            ULONG Reserved3;
        };
        ULONG Context[4];
    };
    ULONG Reserved4[8];
    ULONG ContextV0Extra;
    ULONG Reserved5[3];
    ULONG64 Pages[8];
} BE_REQ_TX_CREATE, *PBE_REQ_TX_CREATE;

typedef struct _BE_RSP_TX_CREATE
{
    USHORT Cid;
    USHORT Rid;
    ULONG DoorbellOffset;
} BE_RSP_TX_CREATE, *PBE_RSP_TX_CREATE;

typedef struct _BE_REQ_IF_CREATE
{
    ULONG Version;
    ULONG CapabilityFlags;
    ULONG EnableFlags;
    UCHAR MacAddress[6];
    UCHAR Reserved;
    UCHAR PmacInvalid;
    ULONG VlanTag;
} BE_REQ_IF_CREATE, *PBE_REQ_IF_CREATE;

typedef struct _BE_REQ_MAC_QUERY
{
    UCHAR Type;
    UCHAR Permanent;
    USHORT InterfaceId;
    ULONG PmacId;
} BE_REQ_MAC_QUERY, *PBE_REQ_MAC_QUERY;

typedef struct _BE_RSP_MAC_QUERY
{
    USHORT Size;
    UCHAR MacAddress[6];
} BE_RSP_MAC_QUERY, *PBE_RSP_MAC_QUERY;

typedef struct _BE_RSP_LINK_STATUS
{
    UCHAR PhysicalPort;
    UCHAR MacDuplex;
    UCHAR MacSpeed;
    UCHAR MacFault;
    UCHAR MgmtMacDuplex;
    UCHAR MgmtMacSpeed;
    USHORT LinkSpeed;
    ULONG Reserved;
} BE_RSP_LINK_STATUS, *PBE_RSP_LINK_STATUS;

typedef struct _BE_RSP_PHY_DETAILS
{
    USHORT PhyType;
    USHORT InterfaceType;
    ULONG Reserved[5];
} BE_RSP_PHY_DETAILS, *PBE_RSP_PHY_DETAILS;

typedef struct _BE_RSP_FW_CONFIG
{
    ULONG ConfigNumber;
    ULONG AsicRevision;
    ULONG PhysicalPort;
    ULONG FunctionMode;
    ULONG Reserved[26];
    ULONG FunctionCaps;
} BE_RSP_FW_CONFIG, *PBE_RSP_FW_CONFIG;

typedef struct _BE_REQ_DRIVER_CAPS
{
    ULONG ValidCaps;
    ULONG Caps;
} BE_REQ_DRIVER_CAPS, *PBE_REQ_DRIVER_CAPS;

typedef struct _BE_REQ_LINK_SPEED_V0
{
    UCHAR Port;
    UCHAR Reserved;
    UCHAR Speed;
    UCHAR Reserved2;
} BE_REQ_LINK_SPEED_V0, *PBE_REQ_LINK_SPEED_V0;

typedef struct _BE_REQ_LINK_SPEED_V1
{
    UCHAR Port;
    UCHAR Reserved;
    USHORT Speed;
    ULONG Reserved2;
} BE_REQ_LINK_SPEED_V1, *PBE_REQ_LINK_SPEED_V1;
#include <poppack.h>

C_ASSERT(sizeof(BE_REQ_QUEUE_CREATE) == 84);
C_ASSERT(sizeof(BE_REQ_RX_CREATE) == 32);
C_ASSERT(sizeof(BE_REQ_TX_CREATE) == 132);
C_ASSERT(sizeof(BE_REQ_IF_CREATE) == 24);
C_ASSERT(sizeof(BE_RSP_FW_CONFIG) == 124);
C_ASSERT(sizeof(BE_RSP_PHY_DETAILS) == 24);
C_ASSERT(sizeof(BE_RSP_LINK_STATUS) == 12);

/* Adapter state, at the start of the hardware context ************************/

struct _BE_ADAPTER;

typedef struct _BE_MAILBOX
{
    struct _BE_ADAPTER *Adapter;
    PULONG Doorbell;
    PBE_WRB Wrb;
} BE_MAILBOX, *PBE_MAILBOX;

typedef struct _BE_EQ
{
    struct _BE_ADAPTER *Adapter;
    PVOID Ring;
    USHORT Id;
} BE_EQ, *PBE_EQ;

typedef struct _BE_RQ
{
    struct _BE_ADAPTER *Adapter;
    PULONG CqDoorbell;
    PULONG RqDoorbell;
    PBE_RX_ENTRY Ring;
    PBE_CQ_ENTRY CqRing;
    PUCHAR Buffers;
    PULONG Lengths;
    ULONG Count;
    ULONG Posted;
    ULONG Consumed;
    USHORT CqId;
    USHORT RqId;
} BE_RQ, *PBE_RQ;

typedef struct _BE_SQ
{
    struct _BE_ADAPTER *Adapter;
    PULONG CqDoorbell;
    PULONG TxDoorbell;
    PBE_TX_ENTRY Ring;
    PBE_CQ_ENTRY CqRing;
    PUCHAR Buffer;
    PULONG Lengths;
    ULONG Head;
    ULONG Tail;
    USHORT CqId;
    USHORT SqId;
    USHORT RingId;
} BE_SQ, *PBE_SQ;

typedef struct _BE_ADAPTER
{
    PKDNET_SHARED_DATA KdNet;
    PUCHAR Csr;
    PUCHAR Doorbells;
    BE_MAILBOX Mailbox;
    BE_EQ Eq;
    BE_RQ Rq;
    BE_SQ Sq;
    ULONG PciFunction;
    ULONG InterfaceId;
    ULONG Chip;
    ULONG SliIntf;
    UCHAR Port;
} BE_ADAPTER, *PBE_ADAPTER;

#define BeReadCsr(a, o)         READ_REGISTER_ULONG((PULONG)((a)->Csr + (o)))
#define BeWriteCsr(a, o, v)     WRITE_REGISTER_ULONG((PULONG)((a)->Csr + (o)), (v))

/* becmd.c */
BOOLEAN
NTAPI
BeUeDetected(
    _In_ PBE_ADAPTER Adapter);

NTSTATUS
NTAPI
BeWaitForFirmware(
    _In_ PBE_ADAPTER Adapter);

VOID
NTAPI
BeMailboxInit(
    _Out_ PBE_MAILBOX Mailbox,
    _In_ PBE_ADAPTER Adapter);

NTSTATUS
NTAPI
BeFunctionInit(
    _In_ PBE_ADAPTER Adapter);

NTSTATUS
NTAPI
BeFunctionCleanup(
    _In_ PBE_ADAPTER Adapter);

NTSTATUS
NTAPI
BeQueryFirmwareConfig(
    _In_ PBE_ADAPTER Adapter,
    _Out_ PBE_RSP_FW_CONFIG Config);

NTSTATUS
NTAPI
BeSetDriverCaps(
    _In_ PBE_ADAPTER Adapter,
    _In_ ULONG Caps);

NTSTATUS
NTAPI
BeSetupPhy(
    _In_ PBE_ADAPTER Adapter);

NTSTATUS
NTAPI
BeQueryMacAddress(
    _In_ PBE_ADAPTER Adapter,
    _Out_ PBE_RSP_MAC_QUERY Mac);

NTSTATUS
NTAPI
BeGetLinkState(
    _In_ PBE_ADAPTER Adapter,
    _Out_ PULONG Speed,
    _Out_ PULONG FullDuplex);

NTSTATUS
NTAPI
BeCreateInterface(
    _In_ PBE_ADAPTER Adapter,
    _In_ ULONG Flags,
    _Out_ PULONG InterfaceId);

VOID
NTAPI
BeDestroyInterface(
    _In_ PBE_ADAPTER Adapter,
    _In_ ULONG InterfaceId);

NTSTATUS
NTAPI
BeCreateEq(
    _In_ PBE_ADAPTER Adapter,
    _In_ PVOID Ring,
    _In_ SIZE_T Size,
    _Out_ PUSHORT Id);

NTSTATUS
NTAPI
BeCreateCq(
    _In_ PBE_ADAPTER Adapter,
    _In_ PVOID Ring,
    _In_ SIZE_T Size,
    _Out_ PUSHORT Id);

NTSTATUS
NTAPI
BeCreateRq(
    _In_ PBE_ADAPTER Adapter,
    _In_ USHORT InterfaceId,
    _In_ USHORT CqId,
    _In_ PVOID Ring,
    _In_ SIZE_T Size,
    _Out_ PUSHORT Id);

NTSTATUS
NTAPI
BeCreateSq(
    _In_ PBE_ADAPTER Adapter,
    _In_ USHORT InterfaceId,
    _In_ USHORT CqId,
    _In_ PVOID Ring,
    _In_ SIZE_T Size,
    _Out_ PUSHORT SqId,
    _Out_ PUSHORT RingId,
    _Out_ PULONG DoorbellOffset);

VOID
NTAPI
BeDestroyQueue(
    _In_ PBE_ADAPTER Adapter,
    _In_ UCHAR Subsystem,
    _In_ UCHAR Opcode,
    _In_ USHORT Id);

/* bequeue.c */
NTSTATUS
NTAPI
BeEqInit(
    _Inout_ PBE_EQ Eq,
    _In_ PBE_ADAPTER Adapter);

VOID
NTAPI
BeEqDestroy(
    _In_ PBE_EQ Eq);

NTSTATUS
NTAPI
BeRqInit(
    _Inout_ PBE_RQ Rq,
    _In_ PBE_ADAPTER Adapter,
    _In_ USHORT InterfaceId);

VOID
NTAPI
BeRqDestroy(
    _In_ PBE_RQ Rq);

NTSTATUS
NTAPI
BeRqPost(
    _Inout_ PBE_RQ Rq);

NTSTATUS
NTAPI
BeRqReceive(
    _Inout_ PBE_RQ Rq,
    _Out_ PULONG Handle,
    _Out_ PVOID *Packet,
    _Out_ PULONG Length);

NTSTATUS
NTAPI
BeSqInit(
    _Inout_ PBE_SQ Sq,
    _In_ PBE_ADAPTER Adapter,
    _In_ USHORT InterfaceId);

VOID
NTAPI
BeSqDestroy(
    _In_ PBE_SQ Sq);

NTSTATUS
NTAPI
BeSqAcquire(
    _Inout_ PBE_SQ Sq,
    _Out_ PULONG Handle);

NTSTATUS
NTAPI
BeSqTransmit(
    _Inout_ PBE_SQ Sq,
    _In_ ULONG Length,
    _In_ ULONG Timeout);

/* benic.c */
NTSTATUS
NTAPI
BeInitializeController(
    _In_ PKDNET_SHARED_DATA KdNet);

VOID
NTAPI
BeShutdownController(
    _In_ PVOID Adapter);

NTSTATUS
NTAPI
BeGetTxPacket(
    _In_ PVOID Adapter,
    _Out_ PULONG Handle);

NTSTATUS
NTAPI
BeSendTxPacket(
    _In_ PVOID Adapter,
    _In_ ULONG Handle,
    _In_ ULONG Length);

NTSTATUS
NTAPI
BeGetRxPacket(
    _In_ PVOID Adapter,
    _Out_ PULONG Handle,
    _Out_ PVOID *Packet,
    _Out_ PULONG Length);

VOID
NTAPI
BeReleaseRxPacket(
    _In_ PVOID Adapter,
    _In_ ULONG Handle);

PVOID
NTAPI
BeGetPacketAddress(
    _In_ PVOID Adapter,
    _In_ ULONG Handle);

ULONG
NTAPI
BeGetPacketLength(
    _In_ PVOID Adapter,
    _In_ ULONG Handle);
