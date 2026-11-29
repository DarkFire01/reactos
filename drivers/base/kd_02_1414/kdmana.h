/*
 * PROJECT:     ReactOS Microsoft Azure Network Adapter KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Global header for kd_02_1414
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <ntifs.h>
#include <arc/arc.h>
#include <kdnetshareddata.h>
#include <kdnetextensibility.h>

#define MANA_PCI_VENDOR_ID              0x1414
#define MANA_PCI_DEVICE_PF              0x00B9

#define MANA_TRACE(Format, ...)                                                 \
    do                                                                          \
    {                                                                           \
        if (KdNetDbgPrintf != NULL)                                             \
            KdNetDbgPrintf((PCHAR)"[%s:%d] " Format, __FUNCTION__, __LINE__,    \
                           ##__VA_ARGS__);                                      \
    } while (0)

/* GDMA register file at the start of BAR0 */
#define MANA_REG_VERSION                0x000
#define MANA_REG_CLIENT_BASE            0x008
#define MANA_REG_CLIENT_STRIDE          0x010
#define MANA_REG_CLIENT_OFFSET          0x000
#define MANA_REG_CLIENT_ID              0x008
#define MANA_REG_CLIENT_SIZE            0x00C
#define MANA_REG_CLIENT_COUNT           4
#define MANA_REG_CAP_OFFSET             0x048
#define MANA_REG_CAP_SIZE               0x050
#define MANA_REG_STATUS_OFFSET          0x058
#define MANA_REG_CONTROL_OFFSET         0x060
#define MANA_REG_SQ_CTX_OFFSET          0x068
#define MANA_REG_SQ_CTX_SIZE            0x070
#define MANA_REG_RQ_CTX_OFFSET          0x078
#define MANA_REG_RQ_CTX_SIZE            0x080
#define MANA_REG_CQ_CTX_OFFSET          0x088
#define MANA_REG_CQ_CTX_SIZE            0x090
#define MANA_REG_EQ_CTX_OFFSET          0x098
#define MANA_REG_EQ_CTX_SIZE            0x0A0
#define GDMA_PF_REG_DB_PAGE_OFF         0x0C8
#define GDMA_PF_REG_DB_PAGE_SIZE        0x0D0
#define MANA_REG_CQ_MOD_OFFSET          0x0D8
#define MANA_REG_CQ_MOD_SIZE            0x0E0
#define MANA_REG_SCHED_OFFSET           0x0E8
#define MANA_REG_SCHED_SIZE             0x0F0
#define GDMA_SRIOV_REG_CFG_BASE_OFF     0x108
#define MANA_REG_SRIOV_SIZE             0x110
#define MANA_REG_DEBUG_OFFSET           0x118
#define MANA_REG_DEBUG_SIZE             0x120
#define MANA_REG_MAC_OFFSET             0x138

/* Capability block, every limit is the low 24 bits of its register */
#define MANA_CAP_MAX_SQ                 0x08
#define MANA_CAP_MAX_RQ                 0x10
#define MANA_CAP_MAX_CQ                 0x18
#define MANA_CAP_MAX_EQ                 0x20
#define MANA_CAP_MAX_CQ_MOD             0x28
#define MANA_CAP_NUM_VFS                0x30
#define MANA_CAP_MAX_DB_PAGES           0x38
#define MANA_CAP_MAX_MOD_CQ             0x40
#define MANA_CAP_NUM_PFS                0x50
#define MANA_CAP_MAX_MSIX               0x58
#define MANA_CAP_LIMIT_MASK             0xFFFFFF

/* SR-IOV block */
#define GDMA_PF_REG_SHM_OFF             0x70
#define MANA_SRIOV_SHM_SIZE             0x78

/* Permanent address zone */
#define MANA_MAC_STATUS                 0x18
#define MANA_MAC_STATUS_READY           (1ULL << 56)
#define MANA_MAC_EEPROM                 0x48
#define MANA_MAC_EEPROM_VALID           8
#define MANA_MAC_POLL_US                100000
#define MANA_MAC_TIMEOUT_US             60000000

/* Shared memory channel used to bring the hardware channel up */
#define SMC_APERTURE_DWORDS             8
#define SMC_LAST_DWORD                  7
#define SMC_OWNER_BIT                   31
#define SHMEM_VF_RESET_STATE            0xFFFFFFFF
#define SMC_MSG_TYPE_ESTABLISH_HWC      1
#define SMC_MSG_TYPE_DESTROY_HWC        2
#define SMC_MSG_TYPE_QUERY_HWC          3
#define SMC_POLL_US                     10000
#define SMC_TIMEOUT_US                  60000000
#define SMC_QUERY_RETRIES               3
#define SMC_QUERY_RETRY_US              1000000

#define SMC_HDR_TYPE(Hdr)               ((Hdr) & 7)
#define SMC_HDR_VERSION(Hdr)            (((Hdr) >> 3) & 7)
#define SMC_HDR_IS_RESPONSE(Hdr)        (((Hdr) >> 7) & 1)
#define SMC_HDR_STATUS(Hdr)             (((Hdr) >> 8) & 0xFF)

/* Doorbell page layout */
#define DOORBELL_OFFSET_SQ              0x000
#define DOORBELL_OFFSET_RQ              0x400
#define DOORBELL_OFFSET_CQ              0x800
#define DOORBELL_OFFSET_EQ              0xFF8

#define GDMA_SQ                         1
#define GDMA_RQ                         2
#define GDMA_CQ                         3
#define GDMA_EQ                         4

#define GDMA_WQE_BU_SIZE                32
#define GDMA_CQE_SIZE                   64
#define GDMA_EQE_SIZE                   16
#define GDMA_CQE_OWNER_BITS             3
#define GDMA_CQE_OWNER_MASK             7
#define GDMA_MAX_SQE_SIZE               512
#define GDMA_MAX_RQE_SIZE               256

#define GDMA_EQE_HWC_INIT_EQ_ID_DB      129
#define GDMA_EQE_HWC_INIT_DATA          130
#define GDMA_EQE_HWC_INIT_DONE          131
#define GDMA_EQE_POLL_US                2
#define GDMA_EQE_TIMEOUT_US             1000000

#define HWC_INIT_DATA_CQID              1
#define HWC_INIT_DATA_RQID              2
#define HWC_INIT_DATA_SQID              3
#define HWC_INIT_DATA_QUEUE_DEPTH       4
#define HWC_INIT_DATA_MAX_REQUEST       5
#define HWC_INIT_DATA_MAX_RESPONSE      6
#define HWC_INIT_DATA_MAX_NUM_CQS       7
#define HWC_INIT_DATA_PDID              8
#define HWC_INIT_DATA_GPA_MKEY          9
#define HWC_INIT_DATA_PF_DEST_RQ_ID     10
#define HWC_INIT_DATA_PF_DEST_CQ_ID     11
#define HWC_INIT_DATA_COUNT             11

#define CQE_RX_OKAY                     1
#define CQE_TX_OKAY                     32
#define MANA_CQE_COMPLETION             1
#define MANA_CQE_TYPE(Word)             ((Word) & 0x3F)
#define MANA_CQE_CLIENT(Word)           (((Word) >> 6) & 3)

#define MANA_CQ_POLL_US                 2
#define MANA_CQ_TIMEOUT_US              1000000
#define MANA_HWC_RESPONSE_RETRIES       10

/* GDMA and MANA management messages */
#define GDMA_VERIFY_VF_DRIVER_VERSION   1
#define GDMA_QUERY_MAX_RESOURCES        2
#define GDMA_LIST_DEVICES               3
#define GDMA_REGISTER_DEVICE            4
#define GDMA_DEREGISTER_DEVICE          5
#define GDMA_CREATE_DMA_REGION          25
#define MANA_QUERY_DEV_CONFIG           0x20001
#define MANA_CONFIG_VPORT_TX            0x20003
#define MANA_CREATE_WQ_OBJ              0x20004
#define MANA_DESTROY_WQ_OBJ             0x20005
#define MANA_CONFIG_VPORT_RX            0x20007
#define MANA_QUERY_VPORT_CONFIG         0x20008
#define MANA_REGISTER_FILTER            0x28000
#define MANA_DEREGISTER_FILTER          0x28001
#define MANA_REGISTER_HW_PORT           0x28003
#define MANA_DEREGISTER_HW_PORT         0x28004

#define GDMA_DEVICE_HWC                 1
#define GDMA_DEVICE_MANA                2
#define GDMA_MAX_DEVICES                64
#define GDMA_MAX_REGION_PAGES           128
#define MANA_ACTIVITY_ID                5678
#define MANA_INVALID_HANDLE             0xFFFFFFFFFFFFFFFFULL

/* What this driver reports in the version handshake */
#define MANA_PROTOCOL_VERSION           1
#define MANA_DRIVER_VERSION             0x10700
#define MANA_OS_TYPE                    0x20
#define MANA_DEV_CONFIG_MAJOR           0
#define MANA_DEV_CONFIG_MINOR           1
#define MANA_DEV_CONFIG_MICRO           1

/* Ethernet client the kdnet port runs on */
#define MANA_CLIENT_ROLE_ETH            0x4C

#define MANA_TX_OOB_OUTER_IPV4          (1 << 2)
#define MANA_TX_OOB_OUTER_IPV6          (1 << 3)
#define MANA_TX_OOB_VCQ_SHIFT           8
#define MANA_ETHERTYPE_OFFSET           12
#define MANA_ETHERTYPE_IPV6             0x86DD

#define MANA_HWC_QUEUE_SIZE             PAGE_SIZE
#define MANA_HWC_RESPONSES              32
#define MANA_RX_BUFFERS                 128
#define MANA_TX_BUFFERS                 1
#define MANA_RX_PACKET_COUNT            4
#define MANA_HANDLE_INDEX(Handle)       ((Handle) & ~HANDLE_FLAGS)

#define MANA_CONTEXT_SIZE               0x2B5000

#include <pshpack1.h>

typedef struct _GDMA_MSG_HDR
{
    ULONG HdrType;
    ULONG MsgType;
    USHORT MsgVersion;
    USHORT HwcMsgId;
    ULONG MsgSize;
} GDMA_MSG_HDR, *PGDMA_MSG_HDR;

typedef struct _GDMA_REQ_HDR
{
    GDMA_MSG_HDR Req;
    GDMA_MSG_HDR Resp;
    ULONG DevId;
    ULONG ActivityId;
} GDMA_REQ_HDR, *PGDMA_REQ_HDR;

typedef struct _GDMA_RESP_HDR
{
    GDMA_MSG_HDR Response;
    ULONG DevId;
    ULONG ActivityId;
    ULONG Status;
    ULONG Reserved;
} GDMA_RESP_HDR, *PGDMA_RESP_HDR;

typedef struct _GDMA_SGE
{
    ULONG64 Address;
    ULONG MemKey;
    ULONG Size;
} GDMA_SGE, *PGDMA_SGE;

typedef struct _GDMA_GENERAL_REQ
{
    GDMA_REQ_HDR Hdr;
} GDMA_GENERAL_REQ;

typedef struct _GDMA_GENERAL_RESP
{
    GDMA_RESP_HDR Hdr;
} GDMA_GENERAL_RESP;

typedef struct _GDMA_VERIFY_VER_REQ
{
    GDMA_REQ_HDR Hdr;
    ULONG64 ProtocolVerMin;
    ULONG64 ProtocolVerMax;
    ULONG64 DrvCapFlags[4];
    ULONG64 DrvVer;
    ULONG OsType;
    UCHAR Reserved[540];
} GDMA_VERIFY_VER_REQ;

typedef struct _GDMA_VERIFY_VER_RESP
{
    GDMA_RESP_HDR Hdr;
    UCHAR Reserved[40];
} GDMA_VERIFY_VER_RESP;

typedef struct _GDMA_QUERY_MAX_RESOURCES_RESP
{
    GDMA_RESP_HDR Hdr;
    ULONG Status;
    ULONG MaxSq;
    ULONG MaxRq;
    ULONG MaxCq;
    ULONG MaxEq;
    ULONG MaxDb;
    ULONG MaxMst;
    ULONG MaxCqModCtx;
    ULONG MaxModCq;
    ULONG MaxMsix;
} GDMA_QUERY_MAX_RESOURCES_RESP;

typedef struct _GDMA_LIST_DEVICES_RESP
{
    GDMA_RESP_HDR Hdr;
    ULONG NumOfDevs;
    ULONG Reserved;
    ULONG Devs[GDMA_MAX_DEVICES];
} GDMA_LIST_DEVICES_RESP;

typedef struct _GDMA_REGISTER_DEVICE_RESP
{
    GDMA_RESP_HDR Hdr;
    ULONG Pdid;
    ULONG GpaMkey;
    ULONG DbId;
} GDMA_REGISTER_DEVICE_RESP;

typedef struct _GDMA_CREATE_DMA_REGION_REQ
{
    GDMA_REQ_HDR Hdr;
    ULONG64 Length;
    ULONG OffsetInPage;
    ULONG PageType;
    ULONG PageCount;
    ULONG PageAddrListLen;
    ULONG64 PageAddrList[GDMA_MAX_REGION_PAGES];
} GDMA_CREATE_DMA_REGION_REQ;

typedef struct _GDMA_CREATE_DMA_REGION_RESP
{
    GDMA_RESP_HDR Hdr;
    ULONG64 DmaRegionHandle;
} GDMA_CREATE_DMA_REGION_RESP;

typedef struct _MANA_QUERY_DEV_CONFIG_REQ
{
    GDMA_REQ_HDR Hdr;
    ULONG64 DrvCapFlags[4];
    ULONG ProtoMajorVer;
    ULONG ProtoMinorVer;
    ULONG ProtoMicroVer;
    ULONG Reserved;
} MANA_QUERY_DEV_CONFIG_REQ;

typedef struct _MANA_QUERY_DEV_CONFIG_RESP
{
    GDMA_RESP_HDR Hdr;
    ULONG64 PfCapFlags[4];
    USHORT MaxNumVports;
    UCHAR Reserved[14];
} MANA_QUERY_DEV_CONFIG_RESP;

typedef struct _MANA_QUERY_VPORT_CONFIG_REQ
{
    GDMA_REQ_HDR Hdr;
    ULONG VportIndex;
} MANA_QUERY_VPORT_CONFIG_REQ;

typedef struct _MANA_QUERY_VPORT_CONFIG_RESP
{
    GDMA_RESP_HDR Hdr;
    ULONG MaxNumSq;
    ULONG MaxNumRq;
    ULONG NumIndirectionEnt;
    ULONG Reserved1;
    UCHAR MacAddr[MAC_ADDRESS_SIZE];
    UCHAR Reserved2[2];
    ULONG64 Vport;
} MANA_QUERY_VPORT_CONFIG_RESP;

typedef struct _MANA_REGISTER_HW_VPORT_REQ
{
    GDMA_REQ_HDR Hdr;
    USHORT AttachedGfid;
    UCHAR IsPfDefaultVport;
    UCHAR Reserved1;
    UCHAR AllowAllEtherTypes;
    UCHAR Reserved2[3];
} MANA_REGISTER_HW_VPORT_REQ;

typedef struct _MANA_HANDLE_RESP
{
    GDMA_RESP_HDR Hdr;
    ULONG64 Handle;
} MANA_HANDLE_RESP;

typedef struct _MANA_HANDLE_REQ
{
    GDMA_REQ_HDR Hdr;
    ULONG64 Handle;
} MANA_HANDLE_REQ;

typedef struct _MANA_CONFIG_VPORT_REQ
{
    GDMA_REQ_HDR Hdr;
    ULONG64 Vport;
    ULONG Pdid;
    ULONG DoorbellPageId;
} MANA_CONFIG_VPORT_REQ;

typedef struct _MANA_CONFIG_VPORT_RESP
{
    GDMA_RESP_HDR Hdr;
    USHORT TxVportOffset;
    UCHAR ShortFormAllowed;
    UCHAR Reserved;
} MANA_CONFIG_VPORT_RESP;

typedef struct _MANA_CREATE_WQOBJ_REQ
{
    GDMA_REQ_HDR Hdr;
    ULONG64 Vport;
    ULONG WqType;
    ULONG Reserved;
    ULONG64 WqGdmaRegion;
    ULONG64 CqGdmaRegion;
    ULONG WqSize;
    ULONG CqSize;
    ULONG CqModerationCtxId;
    ULONG CqParentQid;
} MANA_CREATE_WQOBJ_REQ;

typedef struct _MANA_CREATE_WQOBJ_RESP
{
    GDMA_RESP_HDR Hdr;
    ULONG WqId;
    ULONG CqId;
    ULONG64 WqObj;
} MANA_CREATE_WQOBJ_RESP;

typedef struct _MANA_DESTROY_WQOBJ_REQ
{
    GDMA_REQ_HDR Hdr;
    ULONG WqType;
    ULONG Reserved;
    ULONG64 WqObjHandle;
} MANA_DESTROY_WQOBJ_REQ;

typedef struct _MANA_CFG_RX_STEER_REQ
{
    GDMA_REQ_HDR Hdr;
    ULONG64 Vport;
    USHORT NumIndirEntries;
    USHORT IndirTabOffset;
    ULONG RxEnable;
    ULONG RssEnable;
    UCHAR UpdateDefaultRxObj;
    UCHAR UpdateHashKey;
    UCHAR UpdateIndirTab;
    UCHAR Reserved1;
    ULONG64 DefaultRxObj;
    UCHAR HashKey[40];
    UCHAR CqeCoalescingEnable;
    UCHAR Reserved2[7];
} MANA_CFG_RX_STEER_REQ;

typedef struct _MANA_REGISTER_FILTER_REQ
{
    GDMA_REQ_HDR Hdr;
    ULONG64 Vport;
    UCHAR MacAddr[MAC_ADDRESS_SIZE];
    UCHAR Reserved1[4];
    USHORT Reserved2;
    ULONG Reserved3[3];
} MANA_REGISTER_FILTER_REQ;

/* What a work request leaves in its completion queue entry */
typedef struct _GDMA_CQE
{
    ULONG Data[15];
    ULONG Info;
} GDMA_CQE, *PGDMA_CQE;

typedef struct _GDMA_EQE
{
    ULONG Details[3];
    ULONG Info;
} GDMA_EQE, *PGDMA_EQE;

/* Receive completion as the Ethernet client writes it */
typedef struct _MANA_RX_PACKET_INFO
{
    USHORT PacketLength;
    USHORT Reserved1;
    ULONG Reserved2;
    ULONG PacketHash;
} MANA_RX_PACKET_INFO;

typedef struct _MANA_RXCOMP_OOB
{
    ULONG Header;
    ULONG VlanInfo;
    MANA_RX_PACKET_INFO PacketInfo[MANA_RX_PACKET_COUNT];
} MANA_RXCOMP_OOB, *PMANA_RXCOMP_OOB;

/* Hardware channel receive completion */
typedef struct _HWC_RX_OOB
{
    ULONG Flags;
    ULONG SrcVirtWq;
    ULONG Reserved2;
    ULONG WqeOffset;
    ULONG WqeAddrHigh;
    ULONG ClientDataUnit;
    ULONG TxOobDataSize;
    ULONG ChunkOffset;
} HWC_RX_OOB, *PHWC_RX_OOB;

typedef struct _HWC_TX_OOB
{
    ULONG VrqId;
    ULONG VrcqId;
    ULONG VscqId;
    ULONG VsqId;
    ULONG Reserved[2];
} HWC_TX_OOB, *PHWC_TX_OOB;

/* Message written through the shared memory window to start the channel */
typedef struct _SMC_ESTABLISH_MSG
{
    UCHAR Frames[24];
    USHORT FramesHigh;
    USHORT EqMsixIndex;
    ULONG Header;
} SMC_ESTABLISH_MSG;

#include <poppack.h>

C_ASSERT(sizeof(GDMA_REQ_HDR) == 40);
C_ASSERT(sizeof(GDMA_RESP_HDR) == 32);
C_ASSERT(sizeof(GDMA_VERIFY_VER_REQ) == 640);
C_ASSERT(sizeof(GDMA_VERIFY_VER_RESP) == 72);
C_ASSERT(sizeof(GDMA_QUERY_MAX_RESOURCES_RESP) == 72);
C_ASSERT(sizeof(GDMA_LIST_DEVICES_RESP) == 296);
C_ASSERT(sizeof(GDMA_REGISTER_DEVICE_RESP) == 44);
C_ASSERT(sizeof(GDMA_CREATE_DMA_REGION_RESP) == 40);
C_ASSERT(sizeof(MANA_QUERY_DEV_CONFIG_REQ) == 88);
C_ASSERT(sizeof(MANA_QUERY_DEV_CONFIG_RESP) == 80);
C_ASSERT(sizeof(MANA_QUERY_VPORT_CONFIG_REQ) == 44);
C_ASSERT(sizeof(MANA_QUERY_VPORT_CONFIG_RESP) == 64);
C_ASSERT(sizeof(MANA_REGISTER_HW_VPORT_REQ) == 48);
C_ASSERT(sizeof(MANA_HANDLE_RESP) == 40);
C_ASSERT(sizeof(MANA_HANDLE_REQ) == 48);
C_ASSERT(sizeof(MANA_CONFIG_VPORT_REQ) == 56);
C_ASSERT(sizeof(MANA_CONFIG_VPORT_RESP) == 36);
C_ASSERT(sizeof(MANA_CREATE_WQOBJ_REQ) == 88);
C_ASSERT(sizeof(MANA_CREATE_WQOBJ_RESP) == 48);
C_ASSERT(sizeof(MANA_DESTROY_WQOBJ_REQ) == 56);
C_ASSERT(sizeof(MANA_CFG_RX_STEER_REQ) == 120);
C_ASSERT(sizeof(MANA_REGISTER_FILTER_REQ) == 72);
C_ASSERT(sizeof(GDMA_CQE) == GDMA_CQE_SIZE);
C_ASSERT(sizeof(GDMA_EQE) == GDMA_EQE_SIZE);
C_ASSERT(sizeof(HWC_TX_OOB) == 24);
C_ASSERT(sizeof(SMC_ESTABLISH_MSG) == SMC_APERTURE_DWORDS * sizeof(ULONG));

/* A completion copied out of the ring */
typedef struct _MANA_COMPLETION
{
    ULONG Data[15];
    ULONG WqNumber;
    BOOLEAN IsSq;
} MANA_COMPLETION, *PMANA_COMPLETION;

/* One work request before it is written into a ring */
typedef struct _MANA_WORK_REQUEST
{
    PGDMA_SGE Sgl;
    ULONG SgeCount;
    ULONG InlineOobSize;
    const VOID *InlineOob;
    ULONG WqeUnits;
} MANA_WORK_REQUEST, *PMANA_WORK_REQUEST;

struct _MANA_GDMA;

typedef struct _MANA_QUEUE
{
    ULONG Type;
    ULONG Id;
    PUCHAR Ring;
    ULONG64 RingPa;
    ULONG RingSize;

    /* Work queues count in 32 byte units, event and completion queues in entries */
    ULONG Head;
    ULONG Tail;

    ULONG DoorbellId;
    ULONG MemKey;
    ULONG Pdid;
    ULONG LogEntries;
    ULONG ModerationCtxId;
    ULONG64 DmaRegion;

    /* Receive buffer bookkeeping */
    ULONG Consumer;
    ULONG Producer;
    ULONG Count;

    struct _MANA_GDMA *Gdma;
} MANA_QUEUE, *PMANA_QUEUE;

/* Management channel to the host */
typedef struct _MANA_HWC
{
    BOOLEAN Ready;
    MANA_QUEUE Eq;
    MANA_QUEUE Cq;
    MANA_QUEUE Sq;
    MANA_QUEUE Rq;
    PUCHAR Request;
    ULONG64 RequestPa;
    ULONG RequestSize;
    PUCHAR Response;
    ULONG64 ResponsePa;
    ULONG ResponseSize;
    ULONG ResponseTotal;
    ULONG DestRqId;
    ULONG DestCqId;
} MANA_HWC, *PMANA_HWC;

typedef struct _MANA_GDMA
{
    PUCHAR Registers;
    ULONG VersionMajor;
    ULONG VersionMinor;
    ULONG VersionMicro;
    PUCHAR Capabilities;
    ULONG CapabilitiesSize;
    PUCHAR StatusRegs;
    PUCHAR ControlRegs;
    PUCHAR SqContexts;
    PUCHAR RqContexts;
    PUCHAR CqContexts;
    PUCHAR EqContexts;
    PUCHAR CqModContexts;
    PUCHAR Scheduler;
    PUCHAR Sriov;
    PUCHAR Debug;
    PUCHAR MacZone;
    PUCHAR Shmem;
    ULONG ShmemSize;
    PUCHAR Doorbells;
    ULONG DoorbellPageSize;

    /* Limits from the capability block */
    ULONG MaxSq;
    ULONG MaxRq;
    ULONG MaxCq;
    ULONG MaxEq;
    ULONG MaxCqMod;
    ULONG NumVfs;
    ULONG MaxDbPages;
    ULONG MaxModCq;
    ULONG NumPfs;
    ULONG MaxMsix;

    /* Limits the host hands this function */
    GDMA_QUERY_MAX_RESOURCES_RESP Resources;

    ULONG GpaMkey;
    ULONG DevId;
    MANA_HWC Hwc;
    UCHAR MacAddress[MAC_ADDRESS_SIZE];
} MANA_GDMA, *PMANA_GDMA;

/* Ethernet vport the debugger owns */
typedef struct _MANA_PORT
{
    PUCHAR ClientRegs;
    ULONG ClientIndex;
    ULONG Pdid;
    ULONG AttachedGfid;
    ULONG DoorbellId;
    ULONG RxMemKey;
    ULONG TxMemKey;
    ULONG PageSize;
    USHORT TxVportOffset;
    UCHAR ShortFormAllowed;
    UCHAR MacAddress[MAC_ADDRESS_SIZE];

    MANA_QUEUE TxSq;
    MANA_QUEUE TxCq;
    MANA_QUEUE RxRq;
    MANA_QUEUE RxCq;
    GDMA_SGE RxSge[MANA_RX_BUFFERS];

    PUCHAR RxBuffers;
    ULONG64 RxBuffersPa;
    ULONG RxLength[MANA_RX_BUFFERS];
    PUCHAR TxBuffers;
    ULONG64 TxBuffersPa;
    ULONG TxBufferSize;
    ULONG TxLength[MANA_TX_BUFFERS];
    ULONG TxBusy[MANA_TX_BUFFERS];
    ULONG TxIndex;

    ULONG64 Vport;
    ULONG64 Filter;
    ULONG64 TxWqObj;
    ULONG64 RxWqObj;
} MANA_PORT, *PMANA_PORT;

/* Memory kdnet hands over, every queue ring and packet buffer */
typedef struct _MANA_DMA_MEMORY
{
    UCHAR HwcEqRing[MANA_HWC_QUEUE_SIZE];
    UCHAR HwcCqRing[MANA_HWC_QUEUE_SIZE];
    UCHAR HwcSqRing[MANA_HWC_QUEUE_SIZE];
    UCHAR HwcRqRing[MANA_HWC_QUEUE_SIZE];
    UCHAR HwcRequest[PAGE_SIZE];
    UCHAR HwcResponse[MANA_HWC_RESPONSES][PAGE_SIZE];
    UCHAR TxSqRing[PAGE_SIZE];
    UCHAR TxCqRing[PAGE_SIZE];
    UCHAR RxRqRing[PAGE_SIZE];
    UCHAR RxCqRing[2 * PAGE_SIZE];
    UCHAR RxBuffers[MANA_RX_BUFFERS][PAGE_SIZE];
    UCHAR TxBuffers[MANA_TX_BUFFERS][PAGE_SIZE];
} MANA_DMA_MEMORY, *PMANA_DMA_MEMORY;

C_ASSERT(sizeof(MANA_DMA_MEMORY) <= MANA_CONTEXT_SIZE);

typedef struct _MANA_ADAPTER
{
    PKDNET_SHARED_DATA KdNet;
    PUCHAR Bar;
    MANA_GDMA Gdma;
    MANA_PORT Port;
    PMANA_DMA_MEMORY Memory;
} MANA_ADAPTER, *PMANA_ADAPTER;

extern MANA_ADAPTER ManaAdapter;

/* gdma.c */
VOID
ManaRingDoorbell(
    _In_ PMANA_QUEUE Queue,
    _In_ ULONG Tail,
    _In_ UCHAR Extra);

LONG
ManaReadCqe(
    _Inout_ PMANA_QUEUE Cq,
    _Out_ PMANA_COMPLETION Completion);

LONG
ManaPollCq(
    _In_ PMANA_QUEUE Cq,
    _Out_writes_(Count) PMANA_COMPLETION Completions,
    _In_ LONG Count,
    _In_ BOOLEAN StopWhenEmpty);

NTSTATUS
ManaPostWork(
    _Inout_ PMANA_QUEUE Wq,
    _Inout_ PMANA_WORK_REQUEST Request);

NTSTATUS
ManaInitializeRegisters(
    _Inout_ PMANA_GDMA Gdma);

/* hwc.c */
NTSTATUS
ManaStartHwc(
    _Inout_ PMANA_GDMA Gdma,
    _In_ PMANA_DMA_MEMORY Memory);

NTSTATUS
ManaStopHwc(
    _Inout_ PMANA_GDMA Gdma);

VOID
ManaInitRequest(
    _Out_ PGDMA_REQ_HDR Hdr,
    _In_ ULONG Type,
    _In_ ULONG RequestSize,
    _In_ ULONG ResponseSize,
    _In_ ULONG DevId);

NTSTATUS
ManaHwcRequest(
    _Inout_ PMANA_GDMA Gdma,
    _In_ ULONG Type,
    _In_reads_bytes_(RequestSize) const VOID *Request,
    _In_ ULONG RequestSize,
    _In_ ULONG ResponseSize,
    _Out_writes_bytes_(ResponseSize) PVOID Response);

/* mana.c */
BOOLEAN
ManaIsSupported(
    _In_opt_ struct _DEBUG_DEVICE_DESCRIPTOR *Device);

NTSTATUS NTAPI ManaInitializeController(_In_ PKDNET_SHARED_DATA KdNet);
VOID NTAPI ManaShutdownController(_In_ PVOID Adapter);
NTSTATUS NTAPI ManaGetTxPacket(_In_ PVOID Adapter, _Out_ PULONG Handle);
NTSTATUS NTAPI ManaSendTxPacket(_In_ PVOID Adapter, _In_ ULONG Handle, _In_ ULONG Length);
NTSTATUS NTAPI ManaGetRxPacket(_In_ PVOID Adapter, _Out_ PULONG Handle, _Out_ PVOID *Packet, _Out_ PULONG Length);
VOID NTAPI ManaReleaseRxPacket(_In_ PVOID Adapter, _In_ ULONG Handle);
PVOID NTAPI ManaGetPacketAddress(_In_ PVOID Adapter, _In_ ULONG Handle);
ULONG NTAPI ManaGetPacketLength(_In_ PVOID Adapter, _In_ ULONG Handle);
