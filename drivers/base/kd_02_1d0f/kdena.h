/*
 * PROJECT:     ReactOS Amazon ENA KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Global header for kd_02_1d0f
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <ntifs.h>
#include <arc/arc.h>
#include <kdnetshareddata.h>
#include <kdnetextensibility.h>

#define ENA_PCI_VENDOR_ID               0x1D0F
#define ENA_PCI_CLASS_NETWORK           0x02

/* Size Windows reports for the hardware context */
#define ENA_CONTEXT_SIZE                4412488

#define ENA_PACKET_SIZE                 1600
#define ENA_MAX_MTU                     1600
#define ENA_MAX_QUEUE_DEPTH             256
#define ENA_TX_SLOTS                    (ENA_MAX_QUEUE_DEPTH / 2)
#define ENA_TX_POLL_US                  10
#define ENA_TX_TIMEOUT_US               1000000
#define ENA_LINK_SPEED_MBPS             1000
#define ENA_LINK_FULL_DUPLEX            1

/* Host info reported to the device */
#define ENA_ADMIN_OS_WINDOWS            2
#define ENA_DRIVER_VERSION              0x00030202
#define ENA_SPEC_VERSION                0x0200
#define ENA_DEBUG_AREA_SIZE             3200

/* Registers, BAR 0 */
#define ENA_REGS_VERSION_OFF            0x00
#define ENA_REGS_CONTROLLER_VERSION_OFF 0x04
#define ENA_REGS_CAPS_OFF               0x08
#define ENA_REGS_AQ_BASE_LO_OFF         0x10
#define ENA_REGS_AQ_BASE_HI_OFF         0x14
#define ENA_REGS_AQ_CAPS_OFF            0x18
#define ENA_REGS_ACQ_BASE_LO_OFF        0x20
#define ENA_REGS_ACQ_BASE_HI_OFF        0x24
#define ENA_REGS_ACQ_CAPS_OFF           0x28
#define ENA_REGS_AQ_DB_OFF              0x2C
#define ENA_REGS_DEV_CTL_OFF            0x54
#define ENA_REGS_DEV_STS_OFF            0x58
#define ENA_REGS_MMIO_REG_READ_OFF      0x5C
#define ENA_REGS_MMIO_RESP_LO_OFF       0x60
#define ENA_REGS_MMIO_RESP_HI_OFF       0x64

#define ENA_REGS_CAPS_RESET_TIMEOUT_SHIFT   1
#define ENA_REGS_CAPS_RESET_TIMEOUT_MASK    0x3E
#define ENA_REGS_CAPS_DMA_ADDR_WIDTH_SHIFT  8
#define ENA_REGS_CAPS_DMA_ADDR_WIDTH_MASK   0xFF00
#define ENA_REGS_CAPS_ADMIN_CMD_TO_SHIFT    16
#define ENA_REGS_CAPS_ADMIN_CMD_TO_MASK     0xF0000

#define ENA_REGS_DEV_STS_READY_MASK                 0x01
#define ENA_REGS_DEV_STS_RESET_IN_PROGRESS_MASK     0x08

#define ENA_REGS_DEV_CTL_DEV_RESET_MASK             0x01
#define ENA_REGS_DEV_CTL_RESET_REASON_EXT_SHIFT     24
#define ENA_REGS_DEV_CTL_RESET_REASON_SHIFT         28
#define ENA_REGS_RESET_OS_TRIGGER                   9
#define ENA_REGS_RESET_GENERIC                      13

#define ENA_REGS_AQ_CAPS_AQ_ENTRY_SIZE_SHIFT        16
#define ENA_CTRL_VERSION_MASK                       0x00FFFFFF

#define ENA_MMIO_READ_TIMEOUT           0xFFFFFFFF
#define ENA_REG_READ_TIMEOUT            200000
#define ENA_MMIO_REQ_ID_BASE            0xDEAD
#define ENA_DMA_WIDTH_MIN               32
#define ENA_DMA_WIDTH_MAX               48

#define ENA_ADMIN_QUEUE_DEPTH           32
#define ENA_ADMIN_TIMEOUT_US            3000000
#define ENA_ADMIN_POLL_US               100000
#define ENA_RESET_UNIT_US               100000
#define ENA_RESET_POLL_MIN_US           100
#define ENA_RESET_POLL_MAX_US           5000
#define ENA_RESET_POLL_MAX_SHIFT        16

/* Admin opcodes */
#define ENA_ADMIN_CREATE_SQ             1
#define ENA_ADMIN_DESTROY_SQ            2
#define ENA_ADMIN_CREATE_CQ             3
#define ENA_ADMIN_DESTROY_CQ            4
#define ENA_ADMIN_GET_FEATURE           8
#define ENA_ADMIN_SET_FEATURE           9
#define ENA_ADMIN_GET_STATS             11

/* Feature ids */
#define ENA_ADMIN_DEVICE_ATTRIBUTES     1
#define ENA_ADMIN_MAX_QUEUES_NUM        2
#define ENA_ADMIN_HW_HINTS              3
#define ENA_ADMIN_LLQ                   4
#define ENA_ADMIN_MAX_QUEUES_EXT        7
#define ENA_ADMIN_STATELESS_OFFLOAD_CONFIG 11
#define ENA_ADMIN_MTU                   14
#define ENA_ADMIN_AENQ_CONFIG           26
#define ENA_ADMIN_HOST_ATTR_CONFIG      28

/* Device capabilities */
#define ENA_ADMIN_CUSTOMER_METRICS          2
#define ENA_ADMIN_EXTENDED_RESET_REASONS    3
#define ENA_ADMIN_CDESC_MBZ                 4

#define ENA_ADMIN_GET_STATS_TYPE_CUSTOMER_METRICS   4
#define ENA_ADMIN_CUSTOMER_METRICS_SUPPORT_MASK     0x3F
#define ENA_ADMIN_CUSTOMER_METRICS_MIN_SUPPORT_MASK 0x1F

/* Admin completion status */
#define ENA_ADMIN_SUCCESS                       0
#define ENA_ADMIN_RESOURCE_ALLOCATION_FAILURE   1
#define ENA_ADMIN_BAD_OPCODE                    2
#define ENA_ADMIN_UNSUPPORTED_OPCODE            3
#define ENA_ADMIN_MALFORMED_REQUEST             4
#define ENA_ADMIN_ILLEGAL_PARAMETER             5
#define ENA_ADMIN_UNKNOWN_ERROR                 6
#define ENA_ADMIN_RESOURCE_BUSY                 7

#define ENA_ADMIN_PHASE_MASK            0x01
#define ENA_ADMIN_COMMAND_ID_MASK       0x0FFF

/* Queue placement and direction */
#define ENA_ADMIN_PLACEMENT_POLICY_HOST 1
#define ENA_ADMIN_PLACEMENT_POLICY_DEV  3
#define ENA_QUEUE_DIRECTION_TX          0
#define ENA_QUEUE_DIRECTION_RX          1
#define ENA_ADMIN_SQ_DIRECTION_TX       1
#define ENA_ADMIN_SQ_DIRECTION_RX       2
#define ENA_ADMIN_SQ_DIRECTION_SHIFT    5
#define ENA_ADMIN_SQ_PHYS_CONTIGUOUS    0x01
#define ENA_ADMIN_CQ_INTERRUPT_MODE     0x20
#define ENA_ADMIN_CQ_ENTRY_SIZE_MASK    0x1F
#define ENA_MAX_IO_QUEUES               2
#define ENA_TX_QID                      0
#define ENA_RX_QID                      1
#define ENA_NO_MSIX_VECTOR              0xFFFFFFFF

/* LLQ configuration */
#define ENA_ADMIN_INLINE_HEADER                 1
#define ENA_ADMIN_SINGLE_DESC_PER_ENTRY         1
#define ENA_ADMIN_MULTIPLE_DESCS_PER_ENTRY      2
#define ENA_ADMIN_LIST_ENTRY_SIZE_128B          1
#define ENA_ADMIN_LIST_ENTRY_SIZE_192B          2
#define ENA_ADMIN_LIST_ENTRY_SIZE_256B          4
#define ENA_ADMIN_LLQ_NUM_DESCS_BEFORE_HEADER_1 1
#define ENA_ADMIN_LLQ_NUM_DESCS_BEFORE_HEADER_2 2
#define ENA_ADMIN_LLQ_NUM_DESCS_BEFORE_HEADER_4 4
#define ENA_ADMIN_LLQ_NUM_DESCS_BEFORE_HEADER_8 8
#define ENA_ADMIN_DISABLE_META_CACHING          0x01
#define ENA_ADMIN_LIMIT_TX_BURST                0x02
#define ENA_LLQ_BOUNCE_BUFFERS                  4
#define ENA_LLQ_MAX_ENTRY_SIZE                  256
#define ENA_LLQ_DEV_OFFSET                      PAGE_SIZE

/* I/O descriptors */
#define ENA_IO_DESC_SIZE                16
#define ENA_TX_CDESC_SIZE               8
#define ENA_RX_CDESC_SIZE               16

#define ENA_ETH_IO_TX_DESC_REQ_ID_HI_SHIFT      16
#define ENA_ETH_IO_TX_DESC_PHASE_SHIFT          24
#define ENA_ETH_IO_TX_DESC_FIRST_MASK           0x04000000
#define ENA_ETH_IO_TX_DESC_LAST_MASK            0x08000000
#define ENA_ETH_IO_TX_DESC_COMP_REQ_MASK        0x10000000
#define ENA_ETH_IO_TX_DESC_REQ_ID_LO_SHIFT      22
#define ENA_ETH_IO_TX_DESC_HEADER_LENGTH_SHIFT  24

#define ENA_ETH_IO_TX_META_DESC_EXT_VALID_MASK      0x00004000
#define ENA_ETH_IO_TX_META_DESC_ETH_META_TYPE_MASK  0x00100000
#define ENA_ETH_IO_TX_META_DESC_META_STORE_MASK     0x00200000
#define ENA_ETH_IO_TX_META_DESC_META_DESC_MASK      0x00800000
#define ENA_ETH_IO_TX_META_DESC_PHASE_SHIFT         24
#define ENA_ETH_IO_TX_META_DESC_FIRST_MASK          0x04000000

#define ENA_ETH_IO_RX_DESC_PHASE_MASK       0x01
#define ENA_ETH_IO_RX_DESC_FIRST_MASK       0x04
#define ENA_ETH_IO_RX_DESC_LAST_MASK        0x08
#define ENA_ETH_IO_RX_DESC_COMP_REQ_MASK    0x10

#define ENA_ETH_IO_RX_CDESC_MBZ_MASK        0x00020080
#define ENA_ETH_IO_RX_CDESC_PHASE_SHIFT     24
#define ENA_ETH_IO_RX_CDESC_FIRST_MASK      0x04000000
#define ENA_ETH_IO_RX_CDESC_LAST_MASK       0x08000000

#define ENA_ETH_IO_TX_CDESC_PHASE_MASK      0x01
#define ENA_ETH_IO_TX_CDESC_MBZ_MASK        0xC0

/* PCI configuration space */
#define ENA_PCI_COMMAND_OFFSET          0x04
#define ENA_PCI_COMMAND_ENABLE          0x0006
#define ENA_PCI_HEADER_TYPE_OFFSET      0x0E
#define ENA_PCI_HEADER_BRIDGE           0x01
#define ENA_PCI_HEADER_MULTIFUNCTION    0x80
#define ENA_PCI_BAR_OFFSET              0x10
#define ENA_PCI_SECONDARY_BUS_OFFSET    0x19
#define ENA_PCI_MEMORY_WINDOW_OFFSET    0x20
#define ENA_PCI_MAX_DEVICES             32
#define ENA_PCI_MAX_FUNCTIONS           8
#define ENA_PCI_BAR_IO                  0x01
#define ENA_PCI_BAR_PREFETCH            0x08
#define ENA_PCI_BAR_FLAGS               0x0F
#define ENA_PCI_WINDOW_SHIFT            16
#define ENA_PCI_WINDOW_GRANULE          0x000FFFFF
#define ENA_PCI_FIRST_BAR               2

/* Debug serial output */
#define ENA_SERIAL_DEFAULT_BASE         0x090A0000
#define ENA_SERIAL_PORT_LIMIT           0x1000
#define ENA_SERIAL_LSR                  5
#define ENA_SERIAL_LSR_THRE             0x20
#define ENA_SERIAL_POLL_US              10
#define ENA_SERIAL_NONE                 0
#define ENA_SERIAL_PORT                 1
#define ENA_SERIAL_MMIO                 3

/* Bytes that frame each log line when SERDBGLOG is given */
#define ENA_LOG_MARKER_START            0xAF
#define ENA_LOG_MARKER_END              0xFF

extern BOOLEAN EnaLogMarkers;

#define ENA_LOG(Format, ...)                                                    \
    do                                                                          \
    {                                                                           \
        if (KdNetDbgPrintf != NULL)                                             \
        {                                                                       \
            if (EnaLogMarkers)                                                  \
                KdNetDbgPrintf((PCHAR)"%c%c", ENA_LOG_MARKER_START,             \
                               ENA_LOG_MARKER_START);                           \
            KdNetDbgPrintf((PCHAR)"[%s:%d] " Format, __FUNCTION__, __LINE__,    \
                           ##__VA_ARGS__);                                      \
            if (EnaLogMarkers)                                                  \
                KdNetDbgPrintf((PCHAR)"%c%c", ENA_LOG_MARKER_END,               \
                               ENA_LOG_MARKER_END);                             \
        }                                                                       \
    } while (0)

/* Admin queue wire formats */

typedef struct _ENA_AQ_COMMON
{
    USHORT CommandId;
    UCHAR Opcode;
    UCHAR Flags;
} ENA_AQ_COMMON, *PENA_AQ_COMMON;

typedef struct _ENA_ACQ_COMMON
{
    USHORT Command;
    UCHAR Status;
    UCHAR Flags;
    USHORT ExtendedStatus;
    USHORT SqHeadIndex;
} ENA_ACQ_COMMON, *PENA_ACQ_COMMON;

typedef struct _ENA_MEM_ADDR
{
    ULONG Low;
    USHORT High;
    USHORT Reserved;
} ENA_MEM_ADDR, *PENA_MEM_ADDR;

typedef struct _ENA_CTRL_BUFFER
{
    ULONG Length;
    ENA_MEM_ADDR Address;
} ENA_CTRL_BUFFER, *PENA_CTRL_BUFFER;

typedef struct _ENA_AQ_ENTRY
{
    ENA_AQ_COMMON Common;
    ULONG Data[15];
} ENA_AQ_ENTRY, *PENA_AQ_ENTRY;

typedef struct _ENA_ACQ_ENTRY
{
    ENA_ACQ_COMMON Common;
    ULONG Data[14];
} ENA_ACQ_ENTRY, *PENA_ACQ_ENTRY;

typedef struct _ENA_CREATE_SQ_CMD
{
    ENA_AQ_COMMON Common;
    UCHAR SqIdentity;
    UCHAR Reserved;
    UCHAR SqCaps2;
    UCHAR SqCaps3;
    USHORT CqIdx;
    USHORT SqDepth;
    ENA_MEM_ADDR SqBase;
    ENA_MEM_ADDR SqHeadWriteback;
    ULONG Reserved2[2];
} ENA_CREATE_SQ_CMD;

typedef struct _ENA_CREATE_SQ_RESP
{
    ENA_ACQ_COMMON Common;
    USHORT SqIdx;
    USHORT Reserved;
    ULONG SqDoorbellOffset;
    ULONG LlqDescriptorsOffset;
    ULONG LlqHeadersOffset;
} ENA_CREATE_SQ_RESP;

typedef struct _ENA_DESTROY_SQ_CMD
{
    ENA_AQ_COMMON Common;
    USHORT SqIdx;
    UCHAR SqIdentity;
    UCHAR Reserved;
} ENA_DESTROY_SQ_CMD;

typedef struct _ENA_CREATE_CQ_CMD
{
    ENA_AQ_COMMON Common;
    UCHAR CqCaps1;
    UCHAR CqCaps2;
    USHORT CqDepth;
    ULONG MsixVector;
    ENA_MEM_ADDR CqBase;
} ENA_CREATE_CQ_CMD;

typedef struct _ENA_CREATE_CQ_RESP
{
    ENA_ACQ_COMMON Common;
    USHORT CqIdx;
    USHORT CqActualDepth;
    ULONG NumaNodeRegisterOffset;
    ULONG CqHeadDbRegisterOffset;
    ULONG CqInterruptUnmaskRegisterOffset;
} ENA_CREATE_CQ_RESP;

typedef struct _ENA_DESTROY_CQ_CMD
{
    ENA_AQ_COMMON Common;
    USHORT CqIdx;
    USHORT Reserved;
} ENA_DESTROY_CQ_CMD;

typedef struct _ENA_DESTROY_RESP
{
    ENA_ACQ_COMMON Common;
} ENA_DESTROY_RESP;

typedef struct _ENA_DEVICE_ATTRIBUTES
{
    ULONG ImplId;
    ULONG DeviceVersion;
    ULONG SupportedFeatures;
    ULONG Capabilities;
    ULONG PhysAddrWidth;
    ULONG VirtAddrWidth;
    UCHAR MacAddress[6];
    UCHAR Reserved[2];
    ULONG MaxMtu;
} ENA_DEVICE_ATTRIBUTES;

typedef struct _ENA_MAX_QUEUES
{
    ULONG MaxSqNum;
    ULONG MaxSqDepth;
    ULONG MaxCqNum;
    ULONG MaxCqDepth;
    ULONG MaxLegacyLlqNum;
    ULONG MaxLegacyLlqDepth;
    ULONG MaxHeaderSize;
    USHORT MaxPacketTxDescs;
    USHORT MaxPacketRxDescs;
} ENA_MAX_QUEUES;

typedef struct _ENA_MAX_QUEUES_EXT
{
    UCHAR Version;
    UCHAR Reserved[3];
    ULONG MaxTxSqNum;
    ULONG MaxTxCqNum;
    ULONG MaxRxSqNum;
    ULONG MaxRxCqNum;
    ULONG MaxTxSqDepth;
    ULONG MaxTxCqDepth;
    ULONG MaxRxSqDepth;
    ULONG MaxRxCqDepth;
    ULONG MaxTxHeaderSize;
    USHORT MaxPerPacketTxDescs;
    USHORT MaxPerPacketRxDescs;
} ENA_MAX_QUEUES_EXT;

typedef struct _ENA_AENQ_GROUPS
{
    ULONG SupportedGroups;
    ULONG EnabledGroups;
} ENA_AENQ_GROUPS;

typedef struct _ENA_OFFLOAD
{
    ULONG Tx;
    ULONG RxSupported;
    ULONG RxEnabled;
} ENA_OFFLOAD;

typedef struct _ENA_HW_HINTS
{
    USHORT Value[16];
} ENA_HW_HINTS;

typedef struct _ENA_LLQ_FEATURE
{
    ULONG MaxLlqNum;
    ULONG MaxLlqDepth;
    USHORT HeaderLocationSupported;
    USHORT HeaderLocationEnabled;
    USHORT EntrySizeSupported;
    USHORT EntrySizeEnabled;
    USHORT DescsBeforeHeaderSupported;
    USHORT DescsBeforeHeaderEnabled;
    USHORT StrideSupported;
    USHORT StrideEnabled;
    UCHAR FeatureVersion;
    UCHAR EntrySizeRecommended;
    UCHAR Reserved[2];
    USHORT AccelFlags;
    USHORT AccelMaxTxBurstSize;
    ULONG Reserved2;
} ENA_LLQ_FEATURE;

typedef struct _ENA_FEATURE_CMD
{
    ENA_AQ_COMMON Common;
    ENA_CTRL_BUFFER ControlBuffer;
    UCHAR Flags;
    UCHAR FeatureId;
    UCHAR FeatureVersion;
    UCHAR Reserved;
    union
    {
        ULONG Mtu;
        struct
        {
            ENA_MEM_ADDR OsInfo;
            ENA_MEM_ADDR DebugArea;
            ULONG DebugAreaSize;
        } HostAttr;
        ENA_LLQ_FEATURE Llq;
        ULONG Raw[11];
    };
} ENA_FEATURE_CMD;

typedef struct _ENA_FEATURE_RESP
{
    ENA_ACQ_COMMON Common;
    union
    {
        ENA_DEVICE_ATTRIBUTES DevAttr;
        ENA_MAX_QUEUES MaxQueues;
        ENA_MAX_QUEUES_EXT MaxQueuesExt;
        ENA_AENQ_GROUPS Aenq;
        ENA_OFFLOAD Offload;
        ENA_HW_HINTS HwHints;
        ENA_LLQ_FEATURE Llq;
        ULONG Raw[14];
    };
} ENA_FEATURE_RESP;

typedef struct _ENA_GET_STATS_CMD
{
    ENA_AQ_COMMON Common;
    ENA_CTRL_BUFFER ControlBuffer;
    UCHAR Type;
    UCHAR Scope;
    USHORT Reserved;
    USHORT QueueIdx;
    USHORT DeviceId;
    ULONG64 RequestedMetrics;
} ENA_GET_STATS_CMD;

typedef struct _ENA_GET_STATS_RESP
{
    ENA_ACQ_COMMON Common;
    ULONG64 SupportedMetrics;
    ULONG Reserved[12];
} ENA_GET_STATS_RESP;

C_ASSERT(sizeof(ENA_AQ_ENTRY) == 64);
C_ASSERT(sizeof(ENA_ACQ_ENTRY) == 64);
C_ASSERT(sizeof(ENA_CREATE_SQ_CMD) == 36);
C_ASSERT(sizeof(ENA_CREATE_SQ_RESP) == 24);
C_ASSERT(sizeof(ENA_CREATE_CQ_CMD) == 20);
C_ASSERT(sizeof(ENA_CREATE_CQ_RESP) == 24);
C_ASSERT(sizeof(ENA_FEATURE_CMD) == 64);
C_ASSERT(sizeof(ENA_FEATURE_RESP) == 64);
C_ASSERT(sizeof(ENA_GET_STATS_CMD) == 32);
C_ASSERT(sizeof(ENA_GET_STATS_RESP) == 64);
C_ASSERT(sizeof(ENA_LLQ_FEATURE) == 36);

/* Host info block the device reads */
typedef struct _ENA_HOST_INFO
{
    ULONG OsType;
    UCHAR OsDistString[128];
    ULONG OsDist;
    UCHAR KernelVersionString[32];
    ULONG KernelVersion;
    ULONG DriverVersion;
    ULONG SupportedNetworkFeatures[2];
    USHORT SpecVersion;
    USHORT Bdf;
    USHORT NumCpus;
    USHORT Reserved;
    ULONG DriverSupportedFeatures;
} ENA_HOST_INFO;

C_ASSERT(sizeof(ENA_HOST_INFO) == 196);

/* I/O wire formats */

typedef struct _ENA_TX_DESC
{
    ULONG LenCtrl;
    ULONG MetaCtrl;
    ULONG AddressLow;
    ULONG AddressHighHeader;
} ENA_TX_DESC, *PENA_TX_DESC;

typedef struct _ENA_RX_DESC
{
    USHORT Length;
    UCHAR Reserved;
    UCHAR Ctrl;
    USHORT ReqId;
    USHORT Reserved2;
    ULONG AddressLow;
    USHORT AddressHigh;
    USHORT Reserved3;
} ENA_RX_DESC, *PENA_RX_DESC;

typedef struct _ENA_TX_CDESC
{
    USHORT ReqId;
    UCHAR Status;
    UCHAR Flags;
    USHORT SubQid;
    USHORT SqHeadIndex;
} ENA_TX_CDESC, *PENA_TX_CDESC;

typedef struct _ENA_RX_CDESC
{
    ULONG Status;
    USHORT Length;
    USHORT ReqId;
    ULONG Hash;
    USHORT SubQid;
    UCHAR Offset;
    UCHAR Reserved;
} ENA_RX_CDESC, *PENA_RX_CDESC;

C_ASSERT(sizeof(ENA_TX_DESC) == ENA_IO_DESC_SIZE);
C_ASSERT(sizeof(ENA_RX_DESC) == ENA_IO_DESC_SIZE);
C_ASSERT(sizeof(ENA_TX_CDESC) == ENA_TX_CDESC_SIZE);
C_ASSERT(sizeof(ENA_RX_CDESC) == ENA_RX_CDESC_SIZE);

typedef struct _ENA_MMIO_READ_RESP
{
    USHORT ReqId;
    USHORT RegOffset;
    ULONG RegValue;
} ENA_MMIO_READ_RESP, *PENA_MMIO_READ_RESP;

/* Host side state */

typedef enum _ENA_CMD_STATE
{
    EnaCmdSubmitted,
    EnaCmdCompleted,
    EnaCmdAborted
} ENA_CMD_STATE;

typedef struct _ENA_COMP_CTX
{
    PVOID Response;
    ULONG ResponseSize;
    ENA_CMD_STATE State;
    UCHAR CompStatus;
    UCHAR Opcode;
    BOOLEAN Occupied;
} ENA_COMP_CTX, *PENA_COMP_CTX;

typedef struct _ENA_ADMIN_QUEUE
{
    PENA_AQ_ENTRY SqEntries;
    PHYSICAL_ADDRESS SqPhys;
    PULONG SqDoorbell;
    USHORT SqHead;
    USHORT SqTail;
    UCHAR SqPhase;
    PENA_ACQ_ENTRY CqEntries;
    PHYSICAL_ADDRESS CqPhys;
    USHORT CqHead;
    UCHAR CqPhase;
    PENA_COMP_CTX CompCtx;
    ULONG CompletionTimeout;
    USHORT Depth;
    USHORT NextCmdId;
    LONG Outstanding;
    BOOLEAN Polling;
    BOOLEAN Running;
    ULONG64 Submitted;
    ULONG64 Completed;
    ULONG64 Aborted;
    ULONG64 OutOfSpace;
    ULONG64 NoCompletion;
} ENA_ADMIN_QUEUE, *PENA_ADMIN_QUEUE;

typedef struct _ENA_LLQ_INFO
{
    USHORT HeaderLocation;
    USHORT Stride;
    USHORT EntrySizeCtrl;
    USHORT EntrySize;
    USHORT DescsBeforeHeader;
    USHORT DescsPerEntry;
    USHORT MaxBurstEntries;
    BOOLEAN DisableMetaCaching;
} ENA_LLQ_INFO, *PENA_LLQ_INFO;

/* What the controller asks of the device's LLQ support */
typedef struct _ENA_LLQ_DEFAULTS
{
    ULONG HeaderLocation;
    ULONG EntrySizeCtrl;
    ULONG Stride;
    ULONG DescsBeforeHeader;
    USHORT EntrySize;
} ENA_LLQ_DEFAULTS, *PENA_LLQ_DEFAULTS;

typedef struct _ENA_DEVICE_FEATURES
{
    ENA_MAX_QUEUES MaxQueues;
    ENA_MAX_QUEUES_EXT MaxQueuesExt;
    ENA_DEVICE_ATTRIBUTES DevAttr;
    ENA_AENQ_GROUPS Aenq;
    ENA_OFFLOAD Offload;
    ENA_HW_HINTS HwHints;
    ENA_LLQ_FEATURE Llq;
} ENA_DEVICE_FEATURES, *PENA_DEVICE_FEATURES;

typedef struct _ENA_IO_SQ
{
    PUCHAR LlqBase;
    PUCHAR Ring;
    PHYSICAL_ADDRESS RingPhys;
    PULONG Doorbell;
    ULONG Direction;
    ULONG Placement;
    BOOLEAN DisableMetaCaching;
    ENA_LLQ_INFO Llq;
    PUCHAR Bounce;
    USHORT BounceIndex;
    USHORT DescsLeftInLine;
    USHORT BounceNextToUse;
    USHORT BounceSize;
    USHORT BounceCount;
    USHORT Depth;
    USHORT Qid;
    USHORT HwIndex;
    USHORT Tail;
    USHORT NextToComp;
    ULONG MaxHeaderSize;
    UCHAR Phase;
    UCHAR DescSize;
    UCHAR DmaBits;
    USHORT BurstLeft;
    UCHAR BounceArea[ENA_LLQ_BOUNCE_BUFFERS * ENA_LLQ_MAX_ENTRY_SIZE];
    UCHAR RingArea[ENA_MAX_QUEUE_DEPTH * ENA_IO_DESC_SIZE + PAGE_SIZE];
} ENA_IO_SQ, *PENA_IO_SQ;

typedef struct _ENA_IO_CQ
{
    PUCHAR Ring;
    PHYSICAL_ADDRESS RingPhys;
    PULONG UnmaskRegister;
    PULONG NumaRegister;
    ULONG MsixVector;
    ULONG Direction;
    USHORT RxDescCount;
    USHORT RxDescStart;
    USHORT Depth;
    USHORT Qid;
    USHORT HwIndex;
    USHORT Head;
    UCHAR Phase;
    UCHAR EntrySize;
    UCHAR RingArea[ENA_MAX_QUEUE_DEPTH * ENA_RX_CDESC_SIZE + PAGE_SIZE];
} ENA_IO_CQ, *PENA_IO_CQ;

typedef struct _ENA_QUEUE_PARAMS
{
    ULONG Placement;
    ULONG Direction;
    ULONG MsixVector;
    USHORT Depth;
    USHORT Qid;
} ENA_QUEUE_PARAMS, *PENA_QUEUE_PARAMS;

typedef struct _ENA_PACKET
{
    UCHAR Data[ENA_PACKET_SIZE];
    PHYSICAL_ADDRESS Phys;
} ENA_PACKET, *PENA_PACKET;

typedef struct _ENA_TX_SLOT
{
    USHORT ReqId;
    BOOLEAN Free;
} ENA_TX_SLOT;

typedef struct _ENA_STATS
{
    ULONG RxOutstanding;
    ULONG RxOutstandingMax;
    ULONG TxOutstanding;
    ULONG TxOutstandingMax;
    ULONG Errors;
    ULONG RxErrorRun;
    ULONG TxCompleted;
    ULONG RxPackets;
    ULONG RxBadDescCount;
    ULONG RxMaxDescCount;
    ULONG RxPacketErrors;
    ULONG RxEmpty;
    ULONG RxRefillErrors;
    ULONG TxNoSlot;
    ULONG TxPrepareErrors;
    ULONG TxAsync;
    ULONG TxInFlight;
    ULONG TxWaitTotalUs;
    ULONG TxWaitMaxUs;
    ULONG TxQueueFull;
    NTSTATUS TxLastError;
} ENA_STATS;

typedef struct _ENA_ADAPTER
{
    PKDNET_SHARED_DATA KdNet;
    PUCHAR RegBar;
    PUCHAR MemBar;

    ENA_ADMIN_QUEUE Admin;
    ENA_COMP_CTX CompCtx[ENA_ADMIN_QUEUE_DEPTH];

    PENA_MMIO_READ_RESP ReadResp;
    PHYSICAL_ADDRESS ReadRespPhys;
    ULONG RegReadTimeout;
    USHORT ReadSeq;
    BOOLEAN ReadLess;
    ULONG MinPollDelayUs;

    ULONG SupportedFeatures;
    ULONG Capabilities;
    ULONG DmaBits;
    ULONG TxPlacement;
    ULONG TxMaxHeaderSize;
    ENA_LLQ_INFO Llq;
    ULONG64 CustomerMetrics;
    USHORT QueueDepth;

    PUCHAR DebugArea;
    PHYSICAL_ADDRESS DebugAreaPhys;
    ULONG DebugAreaSize;
    PHYSICAL_ADDRESS HostInfoPhys;
    ENA_HOST_INFO HostInfo;

    ENA_IO_CQ Cq[ENA_MAX_IO_QUEUES];
    ENA_IO_SQ Sq[ENA_MAX_IO_QUEUES];

    ENA_TX_SLOT TxSlot[ENA_TX_SLOTS];
    USHORT TxFree[ENA_TX_SLOTS];
    LONG TxFreeTop;
    ENA_STATS Stats;

    ENA_PACKET TxPackets[ENA_MAX_QUEUE_DEPTH];
    ENA_PACKET RxPackets[ENA_MAX_QUEUE_DEPTH];

    DECLSPEC_ALIGN(8) UCHAR ReadRespArea[sizeof(ENA_MMIO_READ_RESP)];
    UCHAR DebugAreaData[ENA_DEBUG_AREA_SIZE];
    UCHAR AdminArea[2 * ENA_ADMIN_QUEUE_DEPTH * sizeof(ENA_AQ_ENTRY) + PAGE_SIZE];
} ENA_ADAPTER, *PENA_ADAPTER;

C_ASSERT(sizeof(ENA_ADAPTER) <= ENA_CONTEXT_SIZE);

/* Address mask for a DMA width, the shift wraps like the hardware shifter */
static inline
ULONG64
EnaDmaMask(
    _In_ UCHAR Bits)
{
    return ~0ULL >> ((64 - Bits) & 63);
}

/* enacom.c */
ULONG
EnaRegRead(
    _Inout_ PENA_ADAPTER Adapter,
    _In_ USHORT Offset);

VOID
EnaRegWrite(
    _In_ PENA_ADAPTER Adapter,
    _In_ ULONG Offset,
    _In_ ULONG Value);

NTSTATUS
EnaReadLessInit(
    _Inout_ PENA_ADAPTER Adapter);

NTSTATUS
EnaCheckVersion(
    _Inout_ PENA_ADAPTER Adapter);

ULONG
EnaReadDmaWidth(
    _Inout_ PENA_ADAPTER Adapter);

NTSTATUS
EnaAdminInit(
    _Inout_ PENA_ADAPTER Adapter);

VOID
EnaAdminDestroy(
    _Inout_ PENA_ADAPTER Adapter);

NTSTATUS
EnaSetHostAttributes(
    _Inout_ PENA_ADAPTER Adapter);

NTSTATUS
EnaGetDeviceFeatures(
    _Inout_ PENA_ADAPTER Adapter,
    _Out_ PENA_DEVICE_FEATURES Features);

NTSTATUS
EnaSetMtu(
    _Inout_ PENA_ADAPTER Adapter,
    _In_ ULONG Mtu);

NTSTATUS
EnaConfigurePlacement(
    _Inout_ PENA_ADAPTER Adapter,
    _In_ const ENA_LLQ_FEATURE *LlqFeature,
    _In_ PENA_LLQ_DEFAULTS Defaults);

NTSTATUS
EnaCreateQueue(
    _Inout_ PENA_ADAPTER Adapter,
    _In_ PENA_QUEUE_PARAMS Params);

VOID
EnaDestroyQueue(
    _Inout_ PENA_ADAPTER Adapter,
    _In_ USHORT Qid);

NTSTATUS
EnaDeviceReset(
    _Inout_ PENA_ADAPTER Adapter,
    _In_ ULONG Reason);

/* enaeth.c */
NTSTATUS
EnaAddRxBuffer(
    _Inout_ PENA_IO_SQ Sq,
    _In_ PHYSICAL_ADDRESS Address,
    _In_ USHORT Length,
    _In_ USHORT ReqId);

NTSTATUS
EnaReceive(
    _Inout_ PENA_ADAPTER Adapter,
    _Out_ PUSHORT Count,
    _Out_ PUSHORT Length,
    _Out_ PUSHORT ReqId);

NTSTATUS
EnaPrepareTx(
    _Inout_ PENA_IO_SQ Sq,
    _In_opt_ PVOID Header,
    _In_ USHORT HeaderLength,
    _In_ PHYSICAL_ADDRESS Address,
    _In_ USHORT Length,
    _In_ USHORT ReqId);

VOID
EnaRingDoorbell(
    _Inout_ PENA_IO_SQ Sq);

/* enapci.c */
NTSTATUS
EnaAssignBars(
    _Inout_ PENA_ADAPTER Adapter);

/* enanic.c */
NTSTATUS
NTAPI
EnaNicInitialize(
    _In_ PKDNET_SHARED_DATA KdNet);

VOID
NTAPI
EnaNicShutdown(
    _In_ PVOID Context);

NTSTATUS
NTAPI
EnaNicGetRx(
    _In_ PVOID Context,
    _Out_ PULONG Handle,
    _Out_ PVOID *Packet,
    _Out_ PULONG Length);

VOID
NTAPI
EnaNicReleaseRx(
    _In_ PVOID Context,
    _In_ ULONG Handle);

NTSTATUS
NTAPI
EnaNicGetTx(
    _In_ PVOID Context,
    _Out_ PULONG Handle);

NTSTATUS
NTAPI
EnaNicSendTx(
    _In_ PVOID Context,
    _In_ ULONG Handle,
    _In_ ULONG Length);

PVOID
NTAPI
EnaNicPacketAddress(
    _In_ PVOID Context,
    _In_ ULONG Handle);

ULONG
NTAPI
EnaNicPacketLength(
    _In_ PVOID Context,
    _In_ ULONG Handle);
