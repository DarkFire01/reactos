/*
 * PROJECT:     ReactOS Mellanox KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Global header for kd_02_15b3
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <ntifs.h>
#include <arc/arc.h>
#include <kdnetshareddata.h>
#include <kdnetextensibility.h>

#define MLX_PCI_VENDOR_ID           0x15B3

#define MLX_PACKET_SIZE             2048
#define MLX_HANDLE_INDEX(Handle)    ((Handle) & ~HANDLE_FLAGS)

#define MLX_TRACE(Format, ...)                                                  \
    do                                                                          \
    {                                                                           \
        if (KdNetDbgPrintf != NULL)                                             \
            KdNetDbgPrintf((PCHAR)"[%s:%d] " Format, __FUNCTION__, __LINE__,    \
                           ##__VA_ARGS__);                                      \
    } while (0)

/* Device memory is big endian, one dword at a time */
static inline
VOID
MlxCopySwapped(
    _Out_writes_bytes_(Length) PVOID Destination,
    _In_reads_bytes_(Length) const VOID *Source,
    _In_ ULONG Length)
{
    PULONG Out = Destination;
    const ULONG *In = Source;
    ULONG Index;

    for (Index = 0; Index < Length / sizeof(ULONG); Index++)
        Out[Index] = RtlUlongByteSwap(In[Index]);
}

static inline
BOOLEAN
MlxFail(
    _In_ PCWSTR Message)
{
    KdNetErrorString = (PWCHAR)Message;
    return FALSE;
}

static inline
ULONG
MlxCeilLog2(
    _In_ ULONG Value)
{
    ULONG Log = 0;

    while ((1UL << Log) < Value)
        Log++;

    return Log;
}

/* ConnectX-3 (mlx4) **********************************************************/

#define MLX4_HCR_OFFSET             0x80680
#define MLX4_RESET_OFFSET           0xF0010
#define MLX4_RESET_VALUE            1

/* User access region page the queues are bound to */
#define MLX4_UAR_INDEX              0x80
#define MLX4_UAR_SEND_DOORBELL      ((MLX4_UAR_INDEX * PAGE_SIZE) + 0x14)
#define MLX4_UAR_BAR                2

/* HCR dwords */
#define MLX4_HCR_IN_PARAM_HIGH      0
#define MLX4_HCR_IN_PARAM_LOW       1
#define MLX4_HCR_IN_MODIFIER        2
#define MLX4_HCR_OUT_PARAM_HIGH     3
#define MLX4_HCR_OUT_PARAM_LOW      4
#define MLX4_HCR_STATUS             6

#define MLX4_HCR_GO_BIT             (1UL << 23)
#define MLX4_HCR_TOGGLE_SHIFT       21
#define MLX4_HCR_OPMOD_SHIFT        12
#define MLX4_HCR_STATUS_SHIFT       24
#define MLX4_HCR_OPCODE_MASK        0xFFF

#define MLX4_CMD_POLL_COUNT         10000
#define MLX4_CMD_POLL_US            1000
#define MLX4_MAILBOX_SIZE           PAGE_SIZE

/* Command flags */
#define MLX4_CMD_IN_IMMEDIATE       0x01
#define MLX4_CMD_IN_MAILBOX         0x03
#define MLX4_CMD_OUT_IMMEDIATE      0x04
#define MLX4_CMD_OUT_MAILBOX        0x0C
#define MLX4_CMD_ADD_FUNCTION       0x10

/* Opcodes, see the Linux mlx4 driver */
#define MLX4_CMD_QUERY_DEV_CAP      0x003
#define MLX4_CMD_QUERY_FW           0x004
#define MLX4_CMD_INIT_HCA           0x007
#define MLX4_CMD_CLOSE_HCA          0x008
#define MLX4_CMD_INIT_PORT          0x009
#define MLX4_CMD_CLOSE_PORT         0x00A
#define MLX4_CMD_SET_PORT           0x00C
#define MLX4_CMD_SW2HW_MPT          0x00D
#define MLX4_CMD_WRITE_MTT          0x011
#define MLX4_CMD_MAP_EQ             0x012
#define MLX4_CMD_SW2HW_EQ           0x013
#define MLX4_CMD_HW2SW_EQ           0x014
#define MLX4_CMD_SW2HW_CQ           0x016
#define MLX4_CMD_HW2SW_CQ           0x017
#define MLX4_CMD_RST2INIT_QP        0x019
#define MLX4_CMD_INIT2RTR_QP        0x01A
#define MLX4_CMD_RTR2RTS_QP         0x01B
#define MLX4_CMD_2RST_QP            0x021
#define MLX4_CMD_WRITE_MCG          0x026
#define MLX4_CMD_MGID_HASH          0x027
#define MLX4_CMD_QUERY_PORT         0x043
#define MLX4_CMD_RUN_FW             0xFF6
#define MLX4_CMD_UNMAP_ICM          0xFF9
#define MLX4_CMD_MAP_ICM            0xFFA
#define MLX4_CMD_UNMAP_ICM_AUX      0xFFB
#define MLX4_CMD_MAP_ICM_AUX        0xFFC
#define MLX4_CMD_SET_ICM_SIZE       0xFFD
#define MLX4_CMD_UNMAP_FA           0xFFE
#define MLX4_CMD_MAP_FA             0xFFF

#define MLX4_SET_PORT_GENERAL       0x000
#define MLX4_SET_PORT_MAC_TABLE     0x200

#define MLX4_FW_INTERFACE_REV       3
#define MLX4_FW_MAX_PAGES           0x640
#define MLX4_ICM_AUX_MAX_PAGES      0x8200
#define MLX4_ICM_VIRTUAL_SIZE       0x1000000000ULL
#define MLX4_ICM_AREA_SIZE          0x40000
#define MLX4_ICM_TABLES             5
#define MLX4_ICM_MC_ALIGN           0x4000

#define MLX4_MAX_MTT_PAGES          0x1FE
#define MLX4_MTT_BITMAP_BITS        64
#define MLX4_MTT_PRESENT            1

#define MLX4_MPT_KEY_PREFIX         0x77
#define MLX4_PD                     0xFFFF

#define MLX4_EQ_ENTRIES             32
#define MLX4_EQ_LOG_SIZE            5
#define MLX4_CQ_ENTRIES             4096
#define MLX4_CQ_LOG_SIZE            12
#define MLX4_CQ_ENTRY_SIZE          32
#define MLX4_SQ_ENTRIES             1024
#define MLX4_SQ_ENTRY_SIZE          32
#define MLX4_RQ_ENTRIES             2048
#define MLX4_RQ_ENTRY_SIZE          16
#define MLX4_TX_LOOKAHEAD           4

/* Context and queue state */
#define MLX4_STATE_FIRED            0xA00
#define MLX4_EQ_OVERRUN_IGNORE      0x20000
#define MLX4_OWNER_BIT              0x80
#define MLX4_CQE_IS_SEND            0x40
#define MLX4_CQE_OPCODE_MASK        0x1F
#define MLX4_CQE_OPCODE_ERROR       0x1E

#define MLX4_WQE_OWNER              0x80000000
#define MLX4_WQE_OPCODE_SEND        0x0A
#define MLX4_WQE_SEND_DS            2
#define MLX4_WQE_SEND_FLAGS         0x0E

#define MLX4_FRAME_SIZE             1518
#define MLX4_RX_FRAME_SIZE          1522
#define MLX4_RX_EMPTY               0xFFFF
#define MLX4_TX_FREE                0xFFFF
#define MLX4_TX_BUSY                0
#define MLX4_TX_WAITING             1
#define MLX4_TX_FAILED              2

/* QUERY_DEV_CAP, in host order dwords */
#define MLX4_DEVCAP_DWORDS          64
#define MLX4_DEVCAP_RSVD_QP         4
#define MLX4_DEVCAP_RSVD_SRQ        5
#define MLX4_DEVCAP_RSVD_CQ         6
#define MLX4_DEVCAP_RSVD_EQ         7
#define MLX4_DEVCAP_RSVD_MTT        8
#define MLX4_DEVCAP_PORTS           13
#define MLX4_DEVCAP_RSVD_EQ_COUNT   6
#define MLX4_DEVCAP_SZ_QPC          32
#define MLX4_DEVCAP_SZ_ALTC_AUXC    33
#define MLX4_DEVCAP_SZ_CQC_EQC      34
#define MLX4_DEVCAP_SZ_CMPT_SRQC    35
#define MLX4_DEVCAP_SZ_DMPT_MTT     36

/* QUERY_PORT output */
#define MLX4_PORT_LINK_UP           0x80000000
#define MLX4_PORT_ETHERNET          0x02000000
#define MLX4_PORT_MTU_MASK          0xFFFF
#define MLX4_MAX_PORTS              2
#define MLX4_PORT_POLL_COUNT        10000
#define MLX4_PORT_POLL_US           1000

/* Steering */
#define MLX4_MGM_ETHERNET           0x40000000
#define MLX4_MGM_MEMBERS            1
#define MLX4_STEER_PORT_SHIFT       16
#define MLX4_STEER_UNICAST          2

typedef struct _MLX4_ICM_TABLE
{
    ULONG64 Base;
    ULONG64 Size;
} MLX4_ICM_TABLE, *PMLX4_ICM_TABLE;

typedef struct _MLX4_COMMAND
{
    USHORT Opcode;
    UCHAR Flags;
} MLX4_COMMAND, *PMLX4_COMMAND;

typedef const MLX4_COMMAND *PCMLX4_COMMAND;

/* Lives in the hardware context kdnet allocates */
typedef struct _MLX4_ADAPTER
{
    UCHAR FirmwareArea[MLX4_FW_MAX_PAGES * PAGE_SIZE];
    UCHAR IcmAuxArea[MLX4_ICM_AUX_MAX_PAGES * PAGE_SIZE];
    UCHAR InMailbox[MLX4_MAILBOX_SIZE];
    UCHAR OutMailbox[MLX4_MAILBOX_SIZE];
    UCHAR IcmArea[MLX4_ICM_AREA_SIZE];
    UCHAR Cq[MLX4_CQ_ENTRIES][MLX4_CQ_ENTRY_SIZE];
    UCHAR Eq[PAGE_SIZE];
    UCHAR Sq[MLX4_SQ_ENTRIES][MLX4_SQ_ENTRY_SIZE];
    UCHAR Rq[MLX4_RQ_ENTRIES][MLX4_RQ_ENTRY_SIZE];
    UCHAR TxBuffer[MLX4_SQ_ENTRIES][MLX_PACKET_SIZE];
    UCHAR RxBuffer[MLX4_RQ_ENTRIES][MLX_PACKET_SIZE];
    UCHAR Unused[4 * PAGE_SIZE];
    USHORT RxLength[MLX4_RQ_ENTRIES];
    volatile USHORT TxState[MLX4_SQ_ENTRIES];
    PKDNET_SHARED_DATA KdNet;
    PUCHAR Bar0;
    PULONG Hcr;
    PUCHAR Uar;
    ULONG64 MttBitmap;
    ULONG CqDoorbell[2];
    ULONG RqDoorbell;
    ULONG Qpn;
    ULONG Cqn;
    ULONG Eqn;
    ULONG CqConsumer;
    ULONG RxConsumer;
    ULONG TxProducer;
    UCHAR HcrToggle;
    UCHAR CqOwner;
    ULONG DevCap[MLX4_DEVCAP_DWORDS];
    MLX4_ICM_TABLE Icm[MLX4_ICM_TABLES];
} MLX4_ADAPTER, *PMLX4_ADAPTER;

#define MLX4_CONTEXT_SIZE           0x8EB9000

C_ASSERT(FIELD_OFFSET(MLX4_ADAPTER, KdNet) == 0x8EB8800);
C_ASSERT(sizeof(MLX4_ADAPTER) <= MLX4_CONTEXT_SIZE);

typedef struct _MLX4_STATS
{
    ULONG GetRxPacket;
    ULONG ReleaseRxPacket;
    ULONG ReceiveCompletion;
    ULONG ReceiveErrors;
    ULONG ReceiveLengthPegged;
    ULONG GetTxPacket;
    ULONG NoTxPacketsAvailable;
    ULONG SendTxPacket;
    ULONG SendCompletion;
    ULONG SendErrors;
    ULONG SendCompletions[MLX4_SQ_ENTRIES];
    ULONG ReceiveCompletions[MLX4_RQ_ENTRIES];
} MLX4_STATS;

extern MLX4_STATS Mlx4Stats;

/* mlx4cmd.c */
extern const MLX4_COMMAND Mlx4CmdQueryDevCap;
extern const MLX4_COMMAND Mlx4CmdQueryFw;
extern const MLX4_COMMAND Mlx4CmdInitHca;
extern const MLX4_COMMAND Mlx4CmdCloseHca;
extern const MLX4_COMMAND Mlx4CmdInitPort;
extern const MLX4_COMMAND Mlx4CmdClosePort;
extern const MLX4_COMMAND Mlx4CmdSetPort;
extern const MLX4_COMMAND Mlx4CmdSw2HwMpt;
extern const MLX4_COMMAND Mlx4CmdWriteMtt;
extern const MLX4_COMMAND Mlx4CmdMapEq;
extern const MLX4_COMMAND Mlx4CmdSw2HwEq;
extern const MLX4_COMMAND Mlx4CmdHw2SwEq;
extern const MLX4_COMMAND Mlx4CmdSw2HwCq;
extern const MLX4_COMMAND Mlx4CmdHw2SwCq;
extern const MLX4_COMMAND Mlx4CmdRst2InitQp;
extern const MLX4_COMMAND Mlx4CmdInit2RtrQp;
extern const MLX4_COMMAND Mlx4CmdRtr2RtsQp;
extern const MLX4_COMMAND Mlx4Cmd2RstQp;
extern const MLX4_COMMAND Mlx4CmdWriteMcg;
extern const MLX4_COMMAND Mlx4CmdMgidHash;
extern const MLX4_COMMAND Mlx4CmdQueryPort;
extern const MLX4_COMMAND Mlx4CmdRunFw;
extern const MLX4_COMMAND Mlx4CmdUnmapIcm;
extern const MLX4_COMMAND Mlx4CmdMapIcm;
extern const MLX4_COMMAND Mlx4CmdUnmapIcmAux;
extern const MLX4_COMMAND Mlx4CmdMapIcmAux;
extern const MLX4_COMMAND Mlx4CmdSetIcmSize;
extern const MLX4_COMMAND Mlx4CmdUnmapFa;
extern const MLX4_COMMAND Mlx4CmdMapFa;

BOOLEAN
Mlx4Command(
    _In_ PMLX4_ADAPTER Adapter,
    _In_ PCMLX4_COMMAND Command,
    _In_ UCHAR OpModifier,
    _In_reads_bytes_opt_(InSize) const VOID *In,
    _In_ ULONG InSize,
    _In_ ULONG InModifier,
    _Out_writes_bytes_opt_(OutSize) PVOID Out,
    _In_ ULONG OutSize);

BOOLEAN
Mlx4AttachHcr(
    _In_ PMLX4_ADAPTER Adapter);

BOOLEAN
Mlx4ResetDevice(
    _In_ PMLX4_ADAPTER Adapter);

VOID
Mlx4EnablePci(
    _In_ PMLX4_ADAPTER Adapter);

/* mlx4.c */
NTSTATUS NTAPI Mlx4InitializeController(_In_ PKDNET_SHARED_DATA KdNet);
VOID NTAPI Mlx4ShutdownController(_In_ PVOID Adapter);
NTSTATUS NTAPI Mlx4GetTxPacket(_In_ PVOID Adapter, _Out_ PULONG Handle);
NTSTATUS NTAPI Mlx4SendTxPacket(_In_ PVOID Adapter, _In_ ULONG Handle, _In_ ULONG Length);
NTSTATUS NTAPI Mlx4GetRxPacket(_In_ PVOID Adapter, _Out_ PULONG Handle, _Out_ PVOID *Packet, _Out_ PULONG Length);
VOID NTAPI Mlx4ReleaseRxPacket(_In_ PVOID Adapter, _In_ ULONG Handle);
PVOID NTAPI Mlx4GetPacketAddress(_In_ PVOID Adapter, _In_ ULONG Handle);
ULONG NTAPI Mlx4GetPacketLength(_In_ PVOID Adapter, _In_ ULONG Handle);

/* ConnectX-4 and later (mlx5 NODNIC) *****************************************/

/* Vendor specific capability gateway into the initialization segment */
#define MLX5_VSC_CAP_ID             PCI_CAPABILITY_ID_VENDOR_SPECIFIC
#define MLX5_VSC_SPACE              0x04
#define MLX5_VSC_STATUS             0x07
#define MLX5_VSC_COUNTER            0x08
#define MLX5_VSC_SEMAPHORE          0x0C
#define MLX5_VSC_ADDRESS            0x10
#define MLX5_VSC_DATA               0x14

#define MLX5_VSC_SPACE_GATEWAY      4
#define MLX5_VSC_SPACE_SUPPORTED    0x20
#define MLX5_VSC_FLAG               0x80000000
#define MLX5_VSC_FLAG_POLL_US       10
#define MLX5_VSC_LOCK_POLL_US       5000

/* Initialization segment */
#define MLX5_INIT_NIC_INTERFACE     0x014
#define MLX5_INIT_STATUS            0x1FC
#define MLX5_INIT_HEALTH_BUFFER     0x200
#define MLX5_INIT_HEALTH_END        0x240
#define MLX5_INIT_NODNIC_OFFSET     0x240
#define MLX5_INIT_HEALTH_COUNTER    0x1010

#define MLX5_NIC_INTERFACE_DISABLED 0x100
#define MLX5_NIC_INTERFACE_NODNIC   0x200
#define MLX5_INIT_BUSY              0x80000000
#define MLX5_INIT_NODNIC_SUPPORTED  0x04000000
#define MLX5_INIT_POLL_US           100

/* Health buffer words */
#define MLX5_HEALTH_ASSERT_VAR0     0x00
#define MLX5_HEALTH_ASSERT_EXISTPTR 0x20
#define MLX5_HEALTH_ASSERT_CALLRA   0x24
#define MLX5_HEALTH_FW_VERSION      0x30
#define MLX5_HEALTH_HW_ID           0x34
#define MLX5_HEALTH_RECOVERY        0x38
#define MLX5_HEALTH_SYNDROME        0x3C
#define MLX5_HEALTH_ASSERT_VARS     5

/* NODNIC registers */
#define NODNIC_DEVICE               0x000
#define NODNIC_DEVICE_REVISION      1
#define NODNIC_DEVICE_FORMAT        1
#define NODNIC_DEVICE_PROMISCUOUS   0x4000
#define NODNIC_RING_LOG_SIZE        0x004
#define NODNIC_MEMORY_KEY           0x008
#define NODNIC_CQE_FORMAT           0x00C
#define NODNIC_CQE_FORMAT_V1        1
#define NODNIC_FEATURES             0x01C
#define NODNIC_FEATURE_DBR_ADDRESS  0x80000000
#define NODNIC_FEATURE_UAR_DOORBELL 0x20000000
#define NODNIC_LOG_UAR_PAGE         0x020
#define NODNIC_UAR_INDEX            0x208

#define NODNIC_PORT_STATE           0x100
#define NODNIC_PORT_STATE_MASK      0x0F
#define NODNIC_PORT_STATE_DOWN      0
#define NODNIC_PORT_STATE_ACTIVE    3
#define NODNIC_PORT_ETHERNET        0x10
#define NODNIC_PORT_RESET_NEEDED    0x80000000
#define NODNIC_PORT_CONTROL         0x104
#define NODNIC_PORT_OPEN            0x80000000
#define NODNIC_PORT_ENABLE          0x20000000
#define NODNIC_MAC_HIGH             0x108
#define NODNIC_MAC_LOW              0x10C
#define NODNIC_CQ_ADDRESS_HIGH      0x168
#define NODNIC_CQ_ADDRESS_LOW       0x16C
#define NODNIC_EQ_ADDRESS_HIGH      0x170
#define NODNIC_EQ_ADDRESS_LOW       0x174
#define NODNIC_EQ_CONFIG            0x178
#define NODNIC_SEND_RING            0x180
#define NODNIC_RECEIVE_RING         0x1C0
#define NODNIC_SQ_NUMBER            0x18C

/* Offsets inside a ring block */
#define NODNIC_RING_ADDRESS_HIGH    0x00
#define NODNIC_RING_ADDRESS_LOW     0x04
#define NODNIC_RING_DOORBELL        0x08
#define NODNIC_RING_DBR_HIGH        0x18
#define NODNIC_RING_DBR_LOW         0x1C

#define NODNIC_PORT_POLL_COUNT      100
#define NODNIC_PORT_POLL_US         100000
#define NODNIC_UAR_DOORBELL_OFFSET  0x800

#define MLX5_SQ_MAX_ENTRIES         1024
#define MLX5_SQ_ENTRY_SIZE          64
#define MLX5_RQ_MAX_ENTRIES         2048
#define MLX5_RQ_ENTRY_SIZE          16
#define MLX5_CQ_MAX_ENTRIES         0x2000
#define MLX5_CQ_ENTRY_SIZE          64
#define MLX5_EQ_AREA_SIZE           0x20000

#define MLX5_QUEUE_RECEIVE          0
#define MLX5_QUEUE_SEND             1
#define MLX5_QUEUES                 2

/* Completion entries, in host order dwords */
#define MLX5_CQE_BYTE_COUNT         11
#define MLX5_CQE_OP_OWN             15
#define MLX5_CQE_OWNER              0x01
#define MLX5_CQE_OPCODE_SHIFT       4
#define MLX5_CQE_REQ                0
#define MLX5_CQE_RESP_SEND          2
#define MLX5_CQE_REQ_ERR            13
#define MLX5_CQE_RESP_ERR           14
#define MLX5_CQE_INVALID            15
#define MLX5_CQE_COUNTER_SHIFT      16

/* Send work queue entry */
#define MLX5_WQE_OPCODE_SEND        0x0A
#define MLX5_WQE_DS_COUNT           4
#define MLX5_WQE_CQ_UPDATE          0x08
#define MLX5_INLINE_HEADER_SIZE     16

#define MLX5_RX_EMPTY               0
#define MLX5_RX_ERROR               0xFFFF

typedef struct _MLX5_GATEWAY
{
    ULONG Bus;
    ULONG Slot;
    UCHAR Cap;
    BOOLEAN Locked;
    ULONG NodnicBase;
} MLX5_GATEWAY, *PMLX5_GATEWAY;

typedef struct _MLX5_ADAPTER
{
    PKDNET_SHARED_DATA KdNet;
    PVOID TxFreeList;
    ULONG CqSize;
    ULONG SqNumber;
    ULONG MemoryKey;
    ULONG SqProducer;
    ULONG RxConsumer;
    ULONG RqProducer;
    ULONG CqConsumer;
    ULONG SqSize;
    ULONG RqSize;
    MLX5_GATEWAY Gateway;
    PULONG TxDoorbell;
    UCHAR CqOwner;
    DECLSPEC_ALIGN(PAGE_SIZE) UCHAR RxBuffer[MLX5_RQ_MAX_ENTRIES][MLX_PACKET_SIZE];
    UCHAR TxBuffer[MLX5_SQ_MAX_ENTRIES][MLX_PACKET_SIZE];
    UCHAR Rq[MLX5_RQ_MAX_ENTRIES][MLX5_RQ_ENTRY_SIZE];
    UCHAR Sq[MLX5_SQ_MAX_ENTRIES][MLX5_SQ_ENTRY_SIZE];
    UCHAR Cq[MLX5_CQ_MAX_ENTRIES][MLX5_CQ_ENTRY_SIZE];
    UCHAR Eq[MLX5_EQ_AREA_SIZE];
    PVOID TxInFlight[MLX5_SQ_MAX_ENTRIES];
    USHORT WqeCounter;
    USHORT Reserved;
    USHORT RxLength[MLX5_RQ_MAX_ENTRIES];
    USHORT DoorbellCounter[MLX5_QUEUES];
    ULONG DoorbellRecord[MLX5_QUEUES][2];
} MLX5_ADAPTER, *PMLX5_ADAPTER;

#define MLX5_CONTEXT_SIZE           0x6BD000

C_ASSERT(FIELD_OFFSET(MLX5_ADAPTER, RxBuffer) == PAGE_SIZE);
C_ASSERT(sizeof(MLX5_ADAPTER) <= MLX5_CONTEXT_SIZE);
#ifdef _WIN64
C_ASSERT(FIELD_OFFSET(MLX5_ADAPTER, DoorbellRecord) == 0x6BC008);
C_ASSERT(ROUND_TO_PAGES(sizeof(MLX5_ADAPTER)) == MLX5_CONTEXT_SIZE);
#endif

typedef struct _MLX5_STATS
{
    ULONG GetRxPacket;
    ULONG ReleaseRxPacket;
    ULONG GetTxPacket;
    ULONG SendTxPacket;
    ULONG NoTxPacketsAvailable;
    ULONG ConsecutiveFailures;
    LONG OutstandingSendBuffers;
    LONG OutstandingSends;
    ULONG LastHealthCounter;
} MLX5_STATS;

extern MLX5_STATS Mlx5Stats;

/* mlx5gw.c */
BOOLEAN
Mlx5GatewayRead(
    _In_ PMLX5_GATEWAY Gateway,
    _In_ ULONG Address,
    _Out_ PULONG Value);

BOOLEAN
Mlx5GatewayWrite(
    _In_ PMLX5_GATEWAY Gateway,
    _In_ ULONG Address,
    _In_ ULONG Value);

BOOLEAN
Mlx5NodnicRead(
    _In_ PMLX5_GATEWAY Gateway,
    _In_ ULONG Register,
    _Out_ PULONG Value);

BOOLEAN
Mlx5NodnicWrite(
    _In_ PMLX5_GATEWAY Gateway,
    _In_ ULONG Register,
    _In_ ULONG Value);

BOOLEAN
Mlx5HealthRead(
    _In_ PMLX5_GATEWAY Gateway,
    _In_ ULONG Offset,
    _Out_ PULONG Value);

BOOLEAN
Mlx5GatewayOpen(
    _In_ ULONG Bus,
    _In_ ULONG Slot,
    _Out_ PMLX5_GATEWAY Gateway);

VOID
Mlx5GatewayClose(
    _In_ PMLX5_GATEWAY Gateway);

/* mlx5.c */
BOOLEAN
Mlx5IsSupported(
    _In_ struct _DEBUG_DEVICE_DESCRIPTOR *Device);

NTSTATUS NTAPI Mlx5InitializeController(_In_ PKDNET_SHARED_DATA KdNet);
VOID NTAPI Mlx5ShutdownController(_In_ PVOID Adapter);
NTSTATUS NTAPI Mlx5GetTxPacket(_In_ PVOID Adapter, _Out_ PULONG Handle);
NTSTATUS NTAPI Mlx5SendTxPacket(_In_ PVOID Adapter, _In_ ULONG Handle, _In_ ULONG Length);
NTSTATUS NTAPI Mlx5GetRxPacket(_In_ PVOID Adapter, _Out_ PULONG Handle, _Out_ PVOID *Packet, _Out_ PULONG Length);
VOID NTAPI Mlx5ReleaseRxPacket(_In_ PVOID Adapter, _In_ ULONG Handle);
PVOID NTAPI Mlx5GetPacketAddress(_In_ PVOID Adapter, _In_ ULONG Handle);
ULONG NTAPI Mlx5GetPacketLength(_In_ PVOID Adapter, _In_ ULONG Handle);
