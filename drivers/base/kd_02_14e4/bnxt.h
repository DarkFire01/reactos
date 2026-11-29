/*
 * PROJECT:     ReactOS Broadcom KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     NetXtreme-C/E (bnxt) definitions
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include "kdbcm.h"

/* PCI configuration space ****************************************************/

#define BNXT_PCI_COMMAND            0x04
#define BNXT_PCI_REVISION           0x08
#define BNXT_PCI_CACHE_LINE         0x0C
#define BNXT_PCI_BAR0               0x10
#define BNXT_PCI_BAR1               0x14
#define BNXT_PCI_SUBSYSTEM          0x2C
#define BNXT_PCI_INTERRUPT          0x3C
#define BNXT_PCI_DEVICE_CAPS        0x98

#define BNXT_PCI_COMMAND_MASTER     0x0004
#define BNXT_PCI_COMMAND_INTX_OFF   0x0400

/* Config space window into BAR 0 (index 0) and the doorbell BAR (index 1) */
#define BNXT_PCI_WINDOW_ADDRESS     0x78
#define BNXT_PCI_WINDOW_DATA        0x80

/* BAR 0 *********************************************************************/

#define BNXT_GRC_WINDOW_BASE        0x0400
#define BNXT_GRC_WINDOW             0x1000
#define BNXT_GRC_PAGE_MASK          0xFFFFF000
#define BNXT_GRC_OFFSET_MASK        0x00000FFF

#define BNXT_HWRM_CHANNEL           0x0000
#define BNXT_HWRM_TRIGGER           0x0100

#define BNXT_CHIP_NUM_REG           0x00260048
#define BNXT_CHIP_REV_REG           0x0026004C
#define BNXT_CHIP_METAL_REG         0x00260050

#define BNXT_CHIP_NUM_MASK          0xFFFF0000
#define BNXT_CHIP_FAMILY_MASK       0xFFFCFFFF
#define BNXT_CHIP_57508             0x17500000
#define BNXT_CHIP_57508_LAST        0x17530000
#define BNXT_CHIP_57608             0x17600000
#define BNXT_CHIP_57608_LAST        0x17630000

/* Chip classes */
#define BNXT_CHIP_NQ_COMPLETIONS    0x0001  /* completions land on the notification ring */
#define BNXT_CHIP_P7                0x0004
#define BNXT_CHIP_P5_PLUS           0x0008

/* Doorbells *****************************************************************/

#define BNXT_DB_OFFSET              0x00
#define BNXT_DB_P7_OFFSET           0x0C

#define BNXT_DB_KEY_TX              0x00000000
#define BNXT_DB_KEY_RX              0x10000000
#define BNXT_DB_KEY_CP              0x20000000
#define BNXT_DB_IDX_VALID           0x04000000
#define BNXT_DB_NQ_ARM              0xF0000000

#define BNXT_DB_P7_TX               0x0A000000
#define BNXT_DB_P7_RX               0x2A000000
#define BNXT_DB_P7_CQ               0x6A000000
#define BNXT_DB_P7_NQ_ARM           0xBA000000
#define BNXT_DB_P7_EPOCH            0x00010000
#define BNXT_DB_P7_TOGGLE_SHIFT     17

/* HWRM **********************************************************************/

#define HWRM_VER_GET                0x0000
#define HWRM_ERROR_RECOVERY_QCFG    0x000C
#define HWRM_FUNC_VF_CFG            0x000F
#define HWRM_FUNC_RESET             0x0011
#define HWRM_FUNC_QCAPS             0x0015
#define HWRM_FUNC_QCFG              0x0016
#define HWRM_FUNC_CFG               0x0017
#define HWRM_FUNC_DRV_UNRGTR        0x001A
#define HWRM_FUNC_DRV_RGTR          0x001D
#define HWRM_PORT_PHY_CFG           0x0020
#define HWRM_PORT_PHY_QCFG          0x0027
#define HWRM_PORT_PHY_QCAPS         0x002A
#define HWRM_QUEUE_QPORTCFG         0x0030
#define HWRM_VNIC_ALLOC             0x0040
#define HWRM_VNIC_FREE              0x0041
#define HWRM_VNIC_CFG               0x0042
#define HWRM_RING_ALLOC             0x0050
#define HWRM_RING_FREE              0x0051
#define HWRM_RING_GRP_ALLOC         0x0060
#define HWRM_RING_GRP_FREE          0x0061
#define HWRM_CFA_L2_FILTER_ALLOC    0x0090
#define HWRM_CFA_L2_FILTER_FREE     0x0091
#define HWRM_CFA_L2_SET_RX_MASK     0x0093
#define HWRM_STAT_CTX_ALLOC         0x00B0
#define HWRM_STAT_CTX_FREE          0x00B1
#define HWRM_FUNC_RESOURCE_QCAPS    0x0190
#define HWRM_FUNC_BACKING_STORE_CFG 0x0193
#define HWRM_NVM_GET_VARIABLE       0xFFF1

#define HWRM_NA_SIGNATURE           0xFFFF
#define HWRM_RESP_POISON            0xDEADBEEF
#define HWRM_RESP_VALID             1
#define HWRM_SHORT_REQ_SIGNATURE    0x4321
#define HWRM_MAX_REQ_DWORDS         0x20
#define HWRM_SHORT_REQ_DWORDS       16
#define HWRM_DEFAULT_TIMEOUT        500
#define HWRM_MAX_FAILURES           5
#define HWRM_POLL_US                100

/* Per command multipliers on the firmware's default timeout */
#define HWRM_TIMEOUT_SCALE_LONG     60
#define HWRM_TIMEOUT_SCALE_NVM      1000
#define HWRM_TIMEOUT_SCALE          10

#define HWRM_INTF_MAJOR             1
#define HWRM_INTF_MINOR             10
#define HWRM_INTF_UPDATE            2
#define HWRM_INTF_MAJOR_MAX         2

#define VER_GET_DEV_CAPS_SHORT_CMD_SUPPORTED    0x00000004
#define VER_GET_DEV_CAPS_SHORT_CMD_REQUIRED     0x00000008

#define FUNC_RESET_LEVEL_RESETME                1

#define FUNC_QCAPS_FLAGS_ERROR_RECOVERY_CAPABLE 0x00800000
#define FUNC_QCAPS_FLAGS_EXT_RESTRICTED         0x00000004

#define FUNC_QCFG_FLAGS_MULTI_HOST              0x0020
#define FUNC_QCFG_FLAGS_PREBOOT_LEGACY_L2_RINGS 0x0100

#define FUNC_DRV_RGTR_FLAGS_16BIT_VER_MODE      0x00000004
#define FUNC_DRV_RGTR_FLAGS_EXTRA               0x00000200
#define FUNC_DRV_RGTR_ENABLES                   0x00000013
#define FUNC_DRV_RGTR_OS_TYPE_UEFI              0x8000
#define FUNC_DRV_RGTR_VER_MAJOR                 230
#define FUNC_DRV_RGTR_VER_MINOR                 0
#define FUNC_DRV_RGTR_VER_UPDATE                154
#define FUNC_DRV_RGTR_ASYNC_LINK_STATUS         0x00000001

#define FUNC_DRV_UNRGTR_PREPARE_FOR_SHUTDOWN    0x00000001

#define FUNC_BACKING_STORE_CFG_PREBOOT_MODE     0x00000001

#define FUNC_CFG_FLAGS_P5_RINGS                 0x02000000
#define FUNC_CFG_ENABLES_RESOURCES              0x00080138
#define FUNC_CFG_ENABLES_P5                     0x00200080
#define FUNC_CFG_ENABLES_ASYNC_EVENT_CR         0x00004000

#define FUNC_VF_CFG_ENABLES_ASYNC_EVENT_CR      0x00000004

#define PORT_PHY_QCFG_LINK_LINK                 2

#define PORT_PHY_QCAPS_FLAGS_FORCE_ALLOWED      0x08

#define PORT_PHY_CFG_FLAGS_RESET_PHY            0x00000001
#define PORT_PHY_CFG_FLAGS_FORCE                0x00000004
#define PORT_PHY_CFG_ENABLES_AUTO               0x00000017
#define PORT_PHY_CFG_ENABLES_FORCE_PAM4         0x00000800
#define PORT_PHY_CFG_ENABLES_P5                 0x00001000
#define PORT_PHY_CFG_AUTO_MODE_SPEED_MASK       4
#define PORT_PHY_CFG_AUTO_DUPLEX_BOTH           2
#define PORT_PHY_CFG_AUTO_PAUSE_DEFAULT         7

#define RING_ALLOC_TYPE_L2_CMPL                 0
#define RING_ALLOC_TYPE_TX                      1
#define RING_ALLOC_TYPE_RX                      2
#define RING_ALLOC_TYPE_NQ                      5
#define RING_ALLOC_ENABLES_NQ_RING_ID_VALID     0x00000080
#define RING_ALLOC_ENABLES_RX_BUF_SIZE_VALID    0x00000100
#define RING_ALLOC_PAGE_SIZE                    8
#define RING_ALLOC_NQ_PAGE_SIZE                 12
#define RING_ALLOC_INT_MODE_MSIX                2
#define RING_ALLOC_INT_MODE_POLL                3

#define VNIC_ALLOC_FLAGS_DEFAULT                0x00000001
#define VNIC_CFG_FLAGS_VLAN_STRIP_MODE          0x00000002
#define VNIC_CFG_ENABLES_LEGACY                 0x00000011
#define VNIC_CFG_ENABLES_P5                     0x00000070

#define CFA_L2_FILTER_ALLOC_FLAGS_PATH_RX       0x00000001
#define CFA_L2_FILTER_ALLOC_FLAGS_VF            0x00000009
#define CFA_L2_FILTER_ALLOC_ENABLES             0x00008003

#define CFA_L2_SET_RX_MASK_MCAST                0x00000002
#define CFA_L2_SET_RX_MASK_ALL_MCAST            0x00000004
#define CFA_L2_SET_RX_MASK_BCAST                0x00000008
#define CFA_L2_SET_RX_MASK_PROMISCUOUS          0x00000010

/* NVM options read for the port link and VLAN setup */
#define NVM_OPTION_LINK_0                       203
#define NVM_OPTION_FLOW_CONTROL                 204
#define NVM_OPTION_LINK_SPEED                   205
#define NVM_OPTION_LINK_2                       210
#define NVM_OPTION_LINK_3                       213
#define NVM_OPTION_VLAN_ID                      357
#define NVM_OPTION_VLAN_ENABLE                  358

/* Completion records ********************************************************/

#define CMPL_TYPE_MASK              0x003F
#define CMPL_TYPE_TX_L2             0x00
#define CMPL_TYPE_SKIP_TWO          0x0F
#define CMPL_TYPE_RX_L2             0x11
#define CMPL_TYPE_RX_L2_V3          0x17
#define CMPL_TYPE_SKIP_ONE          0x1A
#define CMPL_TYPE_HWRM_ASYNC_EVENT  0x2E
#define CMPL_TYPE_NQ_NOTIFICATION   0x30
#define CMPL_TOGGLE_SHIFT           6
#define CMPL_VALID                  0x01

#define ASYNC_EVENT_LINK_STATUS_CHANGE  0x0000
#define ASYNC_EVENT_RESET_NOTIFY        0x0008
#define ASYNC_EVENT_ERROR_RECOVERY      0x0009
#define ASYNC_LINK_STATUS_UP            0x00000001
#define ASYNC_RESET_REASON_MASK         0x0000FF00
#define ASYNC_RESET_REASON_FATAL        0x00000200

#define RX_ERRORS_TOLERATED_A       0x20
#define RX_ERRORS_TOLERATED_B       0x21
#define RX_ERRORS_FIRST_ERROR       0x02

#define RX_BD_TYPE_RX_PROD_PKT      0x0004
#define TX_BD_FLAGS_PACKET_END      0x0040
#define TX_BD_FLAGS_COAL_NOW        0x8000
#define TX_BD_BD_COUNT_SHIFT        8
#define TX_BD_LHINT_512_TO_1023     0x2000
#define TX_BD_LHINT_1024_TO_2047    0x4000
#define TX_BD_LHINT_2048_AND_ABOVE  0x6000

/* Driver configuration *******************************************************/

#define BNXT_MEMORY_REQUIRED        0x006DD064
#define BNXT_MEMORY_ALIGN           0xFF
#define BNXT_P5_RING_ALIGN          0xFFF
#define BNXT_HWRM_PAGE_SIZE         0x1000
#define BNXT_HWRM_PAGES_SIZE        0x2000

#define BNXT_TX_RING_SIZE           1024
#define BNXT_RX_RING_SIZE           2048
#define BNXT_CMPL_RING_SIZE         4096
#define BNXT_BUFFER_SIZE            0x600
#define BNXT_PACKET_SLOT            736
#define BNXT_CMPL_RING_BYTES        0x10000
#define BNXT_MIN_FRAME              60
#define BNXT_ETH_ADDRESSES          12
#define BNXT_VLAN_HEADER            4

#define BNXT_LINK_POLLS             600
#define BNXT_LINK_POLL_US           1000000
#define BNXT_DRAIN_POLLS            10000
#define BNXT_DRAIN_IDLE_POLLS       99
#define BNXT_DRAIN_POLL_US          100
#define BNXT_SHUTDOWN_DELAY_US      100

#define BNXT_FW_HEALTHY             0x8000
#define BNXT_FW_POLL_US             1000000
#define BNXT_FW_WAIT_UNIT_US        100000
#define BNXT_FW_MIN_WAIT_US         10
#define BNXT_FW_DEFAULT_MIN_DSECS   20

/* UNDI states the front end walks the family through */
#define BNXT_STATE_STOPPED          0
#define BNXT_STATE_STARTED          1
#define BNXT_STATE_INITIALIZED      2

/* Function flags gathered from the firmware */
#define BNXT_FUNC_PARTITION_A       0x0004
#define BNXT_FUNC_MULTI_HOST        0x0008
#define BNXT_FUNC_VF                0x0040
#define BNXT_FUNC_RESOURCES_KNOWN   0x0080
#define BNXT_FUNC_LEGACY_RINGS      0x0100
#define BNXT_FUNC_PARTITION_B       0x0200

/* Receive filter, as the front end sets it */
#define BNXT_RX_UNICAST             0x00000001
#define BNXT_RX_MCAST_LIST          0x00000002
#define BNXT_RX_ALL_MCAST           0x00000004
#define BNXT_RX_BROADCAST           0x00000008
#define BNXT_RX_PROMISCUOUS         0x00010000

/* HWRM short command support from VER_GET */
#define BNXT_HWRM_SHORT_SUPPORTED   0x01
#define BNXT_HWRM_SHORT_REQUIRED    0x02

/* Link states */
#define BNXT_LINK_UP                4
#define BNXT_LINK_DOWN              5

/* Speed setting codes from NVM */
#define BNXT_SPEED_1G               3
#define BNXT_SPEED_10G              6
#define BNXT_SPEED_25G              8
#define BNXT_SPEED_40G              9
#define BNXT_SPEED_50G              10
#define BNXT_SPEED_100G             11
#define BNXT_SPEED_PAM4_FIRST       12
#define BNXT_SPEED_PAM4_LAST        14

/* Supported speed bits kept from PORT_PHY_QCFG */
#define BNXT_PHY_SPEED_1G           0x0001
#define BNXT_PHY_SPEED_10G          0x0002
#define BNXT_PHY_SPEED_25G          0x0004
#define BNXT_PHY_SPEED_40G          0x0008
#define BNXT_PHY_SPEED_50G          0x0010
#define BNXT_PHY_SPEED_100G         0x0020
#define BNXT_PHY_SPEED_100M         0x8000

/* HWRM message layouts ******************************************************/

#include <pshpack1.h>

typedef struct _HWRM_INPUT_HEADER
{
    USHORT ReqType;
    USHORT CmplRing;
    USHORT SeqId;
    USHORT TargetId;
    ULONG64 RespAddr;
} HWRM_INPUT_HEADER, *PHWRM_INPUT_HEADER;

typedef struct _HWRM_OUTPUT_HEADER
{
    USHORT ErrorCode;
    USHORT ReqType;
    USHORT SeqId;
    USHORT RespLen;
} HWRM_OUTPUT_HEADER, *PHWRM_OUTPUT_HEADER;

typedef struct _HWRM_SHORT_INPUT
{
    USHORT ReqType;
    USHORT Signature;
    USHORT TargetId;
    USHORT Size;
    ULONG64 ReqAddr;
} HWRM_SHORT_INPUT;

/* Requests that only carry a few words after the header */
typedef struct _HWRM_SMALL_INPUT
{
    HWRM_INPUT_HEADER Header;
    union
    {
        struct
        {
            UCHAR Major;
            UCHAR Minor;
            UCHAR Update;
        } Version;
        struct
        {
            ULONG Enables;
            USHORT VfId;
            UCHAR Level;
        } Reset;
        struct
        {
            ULONG Flags;
            USHORT PortId;
        } QueuePort;
        struct
        {
            USHORT Cr;
            USHORT Rr;
            USHORT Ar;
            USHORT Sc;
        } RingGroup;
        USHORT Id16;
        ULONG Id32;
        ULONG64 Id64;
    };
} HWRM_SMALL_INPUT, *PHWRM_SMALL_INPUT;

typedef struct _HWRM_RING_FREE_INPUT
{
    HWRM_INPUT_HEADER Header;
    UCHAR RingType;
    UCHAR Unused0;
    USHORT RingId;
    UCHAR Unused1[12];
} HWRM_RING_FREE_INPUT;

typedef struct _HWRM_STAT_CTX_ALLOC_INPUT
{
    HWRM_INPUT_HEADER Header;
    ULONG64 StatsDmaAddr;
    ULONG UpdatePeriodMs;
    UCHAR Flags;
    UCHAR Unused[3];
} HWRM_STAT_CTX_ALLOC_INPUT;

typedef struct _HWRM_NVM_GET_VARIABLE_INPUT
{
    HWRM_INPUT_HEADER Header;
    ULONG64 DestDataAddr;
    USHORT DataLen;
    USHORT OptionNum;
    USHORT Dimensions;
    USHORT Index[4];
    UCHAR Flags;
    UCHAR Unused;
} HWRM_NVM_GET_VARIABLE_INPUT;

typedef struct _HWRM_FUNC_VF_CFG_INPUT
{
    HWRM_INPUT_HEADER Header;
    ULONG Enables;
    USHORT Mtu;
    USHORT GuestVlan;
    USHORT AsyncEventCr;
    UCHAR DefaultMac[6];
    UCHAR Unused[24];
} HWRM_FUNC_VF_CFG_INPUT;

typedef struct _HWRM_FUNC_DRV_RGTR_INPUT
{
    HWRM_INPUT_HEADER Header;
    ULONG Flags;
    ULONG Enables;
    USHORT OsType;
    UCHAR VerMajor8;
    UCHAR VerMinor8;
    UCHAR VerUpdate8;
    UCHAR Unused0[3];
    ULONG Timestamp;
    UCHAR Unused1[4];
    ULONG VfReqForward[8];
    ULONG AsyncEventForward[8];
    USHORT VerMajor;
    USHORT VerMinor;
    USHORT VerUpdate;
    USHORT VerPatch;
} HWRM_FUNC_DRV_RGTR_INPUT;

typedef struct _HWRM_FUNC_CFG_INPUT
{
    HWRM_INPUT_HEADER Header;
    USHORT Fid;
    USHORT NumMsix;
    ULONG Flags;
    ULONG Enables;
    USHORT AdminMtu;
    USHORT Mru;
    USHORT NumRssCosCtxs;
    USHORT NumCmplRings;
    USHORT NumTxRings;
    USHORT NumRxRings;
    USHORT NumL2Ctxs;
    USHORT NumVnics;
    USHORT NumStatCtxs;
    USHORT NumHwRingGroups;
    UCHAR DefaultMac[6];
    USHORT DefaultVlan;
    ULONG DefaultIp[4];
    ULONG MinBandwidth;
    ULONG MaxBandwidth;
    USHORT AsyncEventCr;
    UCHAR Unused[38];
} HWRM_FUNC_CFG_INPUT;

typedef struct _HWRM_FUNC_BACKING_STORE_CFG_INPUT
{
    HWRM_INPUT_HEADER Header;
    ULONG Flags;
    UCHAR Unused[316];
} HWRM_FUNC_BACKING_STORE_CFG_INPUT;

typedef struct _HWRM_PORT_PHY_CFG_INPUT
{
    HWRM_INPUT_HEADER Header;
    ULONG Flags;
    ULONG Enables;
    USHORT PortId;
    USHORT ForceLinkSpeed;
    UCHAR AutoMode;
    UCHAR AutoDuplex;
    UCHAR AutoPause;
    UCHAR Unused0;
    USHORT AutoLinkSpeed;
    USHORT AutoLinkSpeedMask;
    UCHAR WireSpeed;
    UCHAR Loopback;
    UCHAR ForcePause;
    UCHAR Unused1;
    ULONG Preemphasis;
    USHORT EeeLinkSpeedMask;
    USHORT Unused2;
    ULONG TxLpiTimer;
    ULONG Unused3;
} HWRM_PORT_PHY_CFG_INPUT;

typedef struct _HWRM_RING_ALLOC_INPUT
{
    HWRM_INPUT_HEADER Header;
    ULONG Enables;
    UCHAR RingType;
    UCHAR Unused0;
    USHORT Unused1;
    ULONG64 PageTableAddr;
    ULONG FirstByteOffset;
    UCHAR PageSize;
    UCHAR PageTableDepth;
    USHORT Unused2;
    ULONG Length;
    USHORT LogicalId;
    USHORT CmplRingId;
    USHORT QueueId;
    USHORT RxBufferSize;
    USHORT RxRingId;
    USHORT NqRingId;
    USHORT RingArbCfg;
    USHORT Unused3;
    ULONG Reserved3;
    ULONG StatCtxId;
    ULONG Reserved4;
    ULONG MaxBandwidth;
    UCHAR InterruptMode;
    UCHAR Unused4[3];
    ULONG64 CqHandle;
} HWRM_RING_ALLOC_INPUT;

typedef struct _HWRM_VNIC_CFG_INPUT
{
    HWRM_INPUT_HEADER Header;
    ULONG Flags;
    ULONG Enables;
    USHORT VnicId;
    USHORT DefaultRingGroup;
    USHORT RssRule;
    USHORT CosRule;
    USHORT LbRule;
    USHORT Mru;
    USHORT DefaultRxRingId;
    USHORT DefaultCmplRingId;
    USHORT QueueId;
    UCHAR RxCsumMode;
    UCHAR L2CqeMode;
    ULONG RawQpId;
} HWRM_VNIC_CFG_INPUT;

typedef struct _HWRM_CFA_L2_FILTER_ALLOC_INPUT
{
    HWRM_INPUT_HEADER Header;
    ULONG Flags;
    ULONG Enables;
    UCHAR L2Addr[6];
    UCHAR Unused0[2];
    UCHAR L2AddrMask[6];
    USHORT L2OuterVlan;
    USHORT L2OuterVlanMask;
    USHORT L2InnerVlan;
    USHORT L2InnerVlanMask;
    UCHAR Unused1[2];
    UCHAR TunnelL2Addr[6];
    UCHAR Unused2[2];
    UCHAR TunnelL2AddrMask[6];
    USHORT TunnelOuterVlan;
    USHORT TunnelOuterVlanMask;
    USHORT TunnelInnerVlan;
    USHORT TunnelInnerVlanMask;
    UCHAR SrcType;
    UCHAR Unused3;
    ULONG SrcId;
    UCHAR TunnelType;
    UCHAR Unused4;
    USHORT DstId;
    USHORT MirrorVnicId;
    UCHAR PriorityHint;
    UCHAR Unused5;
    ULONG Unused6;
    ULONG64 L2FilterIdHint;
} HWRM_CFA_L2_FILTER_ALLOC_INPUT;

typedef struct _HWRM_CFA_L2_SET_RX_MASK_INPUT
{
    HWRM_INPUT_HEADER Header;
    ULONG VnicId;
    ULONG Mask;
    ULONG64 McTableAddr;
    ULONG NumMcEntries;
    ULONG Unused0;
    ULONG64 VlanTagTableAddr;
    ULONG NumVlanTags;
    ULONG Unused1;
} HWRM_CFA_L2_SET_RX_MASK_INPUT;

/* Responses whose first field after the header is an ID */
typedef struct _HWRM_ID_OUTPUT
{
    HWRM_OUTPUT_HEADER Header;
    union
    {
        USHORT Id16;
        ULONG Id32;
        ULONG64 Id64;
    };
} HWRM_ID_OUTPUT, *PHWRM_ID_OUTPUT;

typedef struct _HWRM_VER_GET_OUTPUT
{
    HWRM_OUTPUT_HEADER Header;
    UCHAR Unused0[16];
    ULONG DevCapsCfg;
    UCHAR Unused1[94];
    USHORT DefReqTimeout;
    UCHAR Unused2[4];
    USHORT IntfMajor;
    USHORT IntfMinor;
    UCHAR Unused3[36];
    USHORT MaxExtReqLen;
} HWRM_VER_GET_OUTPUT, *PHWRM_VER_GET_OUTPUT;

typedef struct _HWRM_FUNC_QCAPS_OUTPUT
{
    HWRM_OUTPUT_HEADER Header;
    USHORT Fid;
    UCHAR PortId;
    UCHAR Unused0;
    ULONG Flags;
    UCHAR MacAddress[6];
    UCHAR Unused1[66];
    ULONG FlagsExt;
} HWRM_FUNC_QCAPS_OUTPUT, *PHWRM_FUNC_QCAPS_OUTPUT;

typedef struct _HWRM_FUNC_QCFG_OUTPUT
{
    HWRM_OUTPUT_HEADER Header;
    USHORT Fid;
    UCHAR PortId;
    UCHAR Unused0;
    USHORT Vlan;
    USHORT Flags;
    UCHAR MacAddress[6];
    USHORT PciId;
    UCHAR Unused1[18];
    USHORT Partition;
    UCHAR Unused2[62];
    UCHAR Restricted;
} HWRM_FUNC_QCFG_OUTPUT, *PHWRM_FUNC_QCFG_OUTPUT;

typedef struct _HWRM_FUNC_RESOURCE_QCAPS_OUTPUT
{
    HWRM_OUTPUT_HEADER Header;
    UCHAR Unused0[10];
    USHORT MinCmplRings;
    UCHAR Unused1[2];
    USHORT MinTxRings;
    UCHAR Unused2[2];
    USHORT MinRxRings;
    UCHAR Unused3[10];
    USHORT MinStatCtx;
    UCHAR Unused4[2];
    USHORT MinHwRingGroups;
} HWRM_FUNC_RESOURCE_QCAPS_OUTPUT, *PHWRM_FUNC_RESOURCE_QCAPS_OUTPUT;

typedef struct _HWRM_ERROR_RECOVERY_QCFG_OUTPUT
{
    HWRM_OUTPUT_HEADER Header;
    UCHAR Unused0[20];
    ULONG MaxBailoutTimeAfterReset;
    ULONG FwHealthStatusReg;
    UCHAR Unused1[8];
    ULONG ResetInProgressReg;
    ULONG ResetInProgressRegMask;
} HWRM_ERROR_RECOVERY_QCFG_OUTPUT, *PHWRM_ERROR_RECOVERY_QCFG_OUTPUT;

typedef struct _HWRM_PORT_PHY_QCFG_OUTPUT
{
    HWRM_OUTPUT_HEADER Header;
    UCHAR Link;
    UCHAR Unused0[5];
    USHORT SupportSpeeds;
} HWRM_PORT_PHY_QCFG_OUTPUT, *PHWRM_PORT_PHY_QCFG_OUTPUT;

typedef struct _HWRM_PORT_PHY_QCAPS_OUTPUT
{
    HWRM_OUTPUT_HEADER Header;
    UCHAR Flags;
} HWRM_PORT_PHY_QCAPS_OUTPUT, *PHWRM_PORT_PHY_QCAPS_OUTPUT;

typedef struct _HWRM_QUEUE_QPORTCFG_OUTPUT
{
    HWRM_OUTPUT_HEADER Header;
    UCHAR Unused0[7];
    UCHAR QueueId0;
} HWRM_QUEUE_QPORTCFG_OUTPUT, *PHWRM_QUEUE_QPORTCFG_OUTPUT;

/* Rings *********************************************************************/

typedef struct _BNXT_BD
{
    USHORT FlagsType;
    USHORT Length;
    ULONG Opaque;
    ULONG64 Address;
} BNXT_BD, *PBNXT_BD;

typedef struct _BNXT_CMPL
{
    USHORT Type;
    USHORT Info;
    ULONG Data2;
    union
    {
        USHORT ErrorsValid;
        struct
        {
            UCHAR Valid;
            UCHAR WaitMin;
        };
    };
    USHORT WaitMax;
    ULONG Data1;
} BNXT_CMPL, *PBNXT_CMPL;

#include <poppack.h>

C_ASSERT(sizeof(HWRM_INPUT_HEADER) == 16);
C_ASSERT(sizeof(HWRM_SHORT_INPUT) == 16);
C_ASSERT(sizeof(HWRM_SMALL_INPUT) == 24);
C_ASSERT(sizeof(HWRM_RING_FREE_INPUT) == 32);
C_ASSERT(sizeof(HWRM_STAT_CTX_ALLOC_INPUT) == 32);
C_ASSERT(sizeof(HWRM_NVM_GET_VARIABLE_INPUT) == 40);
C_ASSERT(sizeof(HWRM_FUNC_VF_CFG_INPUT) == 56);
C_ASSERT(sizeof(HWRM_FUNC_DRV_RGTR_INPUT) == 112);
C_ASSERT(sizeof(HWRM_FUNC_CFG_INPUT) == 120);
C_ASSERT(FIELD_OFFSET(HWRM_FUNC_CFG_INPUT, AsyncEventCr) == 80);
C_ASSERT(sizeof(HWRM_FUNC_BACKING_STORE_CFG_INPUT) == 336);
C_ASSERT(sizeof(HWRM_PORT_PHY_CFG_INPUT) == 56);
C_ASSERT(sizeof(HWRM_RING_ALLOC_INPUT) == 88);
C_ASSERT(FIELD_OFFSET(HWRM_RING_ALLOC_INPUT, InterruptMode) == 76);
C_ASSERT(sizeof(HWRM_VNIC_CFG_INPUT) == 48);
C_ASSERT(sizeof(HWRM_CFA_L2_FILTER_ALLOC_INPUT) == 96);
C_ASSERT(FIELD_OFFSET(HWRM_CFA_L2_FILTER_ALLOC_INPUT, DstId) == 78);
C_ASSERT(sizeof(HWRM_CFA_L2_SET_RX_MASK_INPUT) == 56);
C_ASSERT(FIELD_OFFSET(HWRM_VER_GET_OUTPUT, DevCapsCfg) == 24);
C_ASSERT(FIELD_OFFSET(HWRM_VER_GET_OUTPUT, DefReqTimeout) == 122);
C_ASSERT(FIELD_OFFSET(HWRM_VER_GET_OUTPUT, IntfMajor) == 128);
C_ASSERT(FIELD_OFFSET(HWRM_VER_GET_OUTPUT, MaxExtReqLen) == 168);
C_ASSERT(FIELD_OFFSET(HWRM_FUNC_QCAPS_OUTPUT, FlagsExt) == 88);
C_ASSERT(FIELD_OFFSET(HWRM_FUNC_QCFG_OUTPUT, Partition) == 42);
C_ASSERT(FIELD_OFFSET(HWRM_FUNC_QCFG_OUTPUT, Restricted) == 106);
C_ASSERT(FIELD_OFFSET(HWRM_FUNC_RESOURCE_QCAPS_OUTPUT, MinHwRingGroups) == 42);
C_ASSERT(FIELD_OFFSET(HWRM_ERROR_RECOVERY_QCFG_OUTPUT, ResetInProgressRegMask) == 48);
C_ASSERT(FIELD_OFFSET(HWRM_PORT_PHY_QCFG_OUTPUT, SupportSpeeds) == 14);
C_ASSERT(FIELD_OFFSET(HWRM_QUEUE_QPORTCFG_OUTPUT, QueueId0) == 15);
C_ASSERT(sizeof(BNXT_BD) == 16);
C_ASSERT(sizeof(BNXT_CMPL) == 16);

/* Driver state **************************************************************/

/* A circular queue that fills and drains toward lower slots */
typedef struct _BNXT_QUEUE
{
    ULONG Head;
    ULONG Tail;
    ULONG Size;
    PVOID *Slots;
} BNXT_QUEUE, *PBNXT_QUEUE;

/* One frame buffer, carved out of driver memory in fixed size slots */
typedef struct _BNXT_PACKET
{
    PUCHAR Buffer;
    PHYSICAL_ADDRESS BufferPhysical;
    PHYSICAL_ADDRESS FragmentPhysical;
    ULONG FragmentLength;
    USHORT Length;
    USHORT HeaderGrowth;
    UCHAR FragmentCount;
} BNXT_PACKET, *PBNXT_PACKET;

C_ASSERT(sizeof(BNXT_PACKET) <= BNXT_PACKET_SLOT);

typedef struct _BNXT_DMA
{
    PVOID Virtual;
    PHYSICAL_ADDRESS Physical;
} BNXT_DMA, *PBNXT_DMA;

/* Producer side of a TX or RX descriptor ring */
typedef struct _BNXT_RING
{
    BNXT_DMA Ring;
    BNXT_DMA Packets;
    PBNXT_BD Cursor;
    USHORT Producer;
    USHORT Size;
    USHORT RingId;
    UCHAR Epoch;
} BNXT_RING, *PBNXT_RING;

/* Consumer side of a completion or notification ring */
typedef struct _BNXT_CMPL_RING
{
    BNXT_DMA Ring;
    USHORT Consumer;
    USHORT Size;
    USHORT RingId;
    UCHAR Valid;
    UCHAR Epoch;
} BNXT_CMPL_RING, *PBNXT_CMPL_RING;

typedef struct _BNXT_ADAPTER
{
    USHORT State;
    USHORT ChipFlags;
    ULONG ChipId;
    ULONG FuncFlags;
    ULONG FuncCapFlags;
    USHORT DeviceId;
    USHORT Fid;
    UCHAR PortId;
    UCHAR PfIndex;
    UCHAR HwrmShortFlags;
    UCHAR PhyFlags;
    BOOLEAN Restricted;
    BOOLEAN ResourcesAllocated;
    USHORT MaxReqLength;
    USHORT SeqId;
    ULONG LinkState;
    ULONG LinkConfig;
    ULONG VlanConfig;
    UCHAR SpeedSetting;
    USHORT SpeedMask;
    USHORT Vlan;
    USHORT TxVlanTag;
    USHORT Mtu;
    USHORT TxBufferCount;
    USHORT RxBufferCount;
    UCHAR PermanentMac[6];
    UCHAR CurrentMac[6];
    ULONG RxMask;

    /* Resource counts handed back through FUNC_CFG */
    USHORT NumCmplRings;
    USHORT NumTxRings;
    USHORT NumRxRings;
    USHORT NumHwRingGroups;
    USHORT NumStatCtxs;

    /* Firmware objects */
    ULONG VnicId;
    ULONG StatCtxId;
    ULONG RingGroupId;
    ULONG64 L2FilterId;
    UCHAR QueueId;

    /* Error recovery */
    BOOLEAN RecoveryEnabled;
    BOOLEAN RecoveryActive;
    UCHAR ResetWaitMin;
    ULONG MaxBailoutTime;
    ULONG FwHealthReg;
    ULONG ResetInProgressReg;
    ULONG ResetInProgressMask;

    /* Memory the front end handed over */
    PVOID Memory;
    ULONG MemoryLength;
    PHYSICAL_ADDRESS MemoryPhysical;
    PUCHAR Base;
    ULONG64 BasePhysical;
    ULONG MemoryUsed;
    ULONG MemoryLimit;

    /* HWRM response page and a scratch DMA page */
    BNXT_DMA Response;
    BNXT_DMA Scratch;

    BNXT_RING Tx;
    BNXT_RING Rx;
    BNXT_CMPL_RING Cmpl;
    BNXT_CMPL_RING Nq;
    ULONG NqToggle;

    BNXT_QUEUE TxFree;
    BNXT_QUEUE TxPosted;
    BNXT_QUEUE TxDone;
    BNXT_QUEUE RxFree;
    BNXT_QUEUE RxPosted;
    BNXT_QUEUE RxReceived;

    PVOID TxSlots[3][BNXT_TX_RING_SIZE];
    PVOID RxSlots[3][BNXT_RX_RING_SIZE];
} BNXT_ADAPTER, *PBNXT_ADAPTER;

extern BNXT_ADAPTER BnxtAdapter;

/* bnxthw.c */
VOID NTAPI BnxtWindowWrite(_In_ ULONG Bar, _In_ ULONG Offset, _In_ ULONG Value);
ULONG NTAPI BnxtGrcRead(_In_ ULONG Register);
ULONG NTAPI BnxtBarRead(_In_ ULONG Bar, _In_ ULONG Register);
VOID NTAPI BnxtSetCommand(_In_ ULONG Set, _In_ ULONG Clear);
VOID NTAPI BnxtQueueInit(_Out_ PBNXT_QUEUE Queue, _In_ PVOID *Slots, _In_ ULONG Size);
PVOID NTAPI BnxtQueuePop(_Inout_ PBNXT_QUEUE Queue);
PVOID NTAPI BnxtQueuePeek(_In_ PBNXT_QUEUE Queue);
BOOLEAN NTAPI BnxtQueuePush(_Inout_ PBNXT_QUEUE Queue, _In_ PVOID Item);
BOOLEAN NTAPI BnxtQueueEmpty(_In_ PBNXT_QUEUE Queue);
BOOLEAN NTAPI BnxtAllocate(_Inout_ PBNXT_ADAPTER Adapter, _Out_ PBNXT_DMA Dma, _In_ ULONG Size, _In_ ULONG AlignMask);
VOID NTAPI BnxtRingDoorbell(_In_ PBNXT_ADAPTER Adapter, _In_ ULONG Value, _In_ ULONG P7Value);
VOID NTAPI BnxtArmNq(_In_ PBNXT_ADAPTER Adapter, _In_ USHORT Index);

/* bnxthwrm.c */
PVOID NTAPI BnxtHwrmSend(_Inout_ PBNXT_ADAPTER Adapter, _Inout_updates_bytes_(Size) PVOID Request, _In_ ULONG Size);
PVOID NTAPI BnxtHwrmCommand(_Inout_ PBNXT_ADAPTER Adapter, _In_ USHORT ReqType, _In_ ULONG64 Argument);
BOOLEAN NTAPI BnxtHwrmGetVersion(_Inout_ PBNXT_ADAPTER Adapter);
PVOID NTAPI BnxtHwrmFuncReset(_Inout_ PBNXT_ADAPTER Adapter);
BOOLEAN NTAPI BnxtHwrmFuncQcfg(_Inout_ PBNXT_ADAPTER Adapter);
BOOLEAN NTAPI BnxtHwrmDriverRegister(_Inout_ PBNXT_ADAPTER Adapter);
BOOLEAN NTAPI BnxtHwrmDriverUnregister(_Inout_ PBNXT_ADAPTER Adapter);
BOOLEAN NTAPI BnxtHwrmErrorRecoveryQcfg(_Inout_ PBNXT_ADAPTER Adapter);
PVOID NTAPI BnxtHwrmQueuePortConfig(_Inout_ PBNXT_ADAPTER Adapter);
BOOLEAN NTAPI BnxtHwrmBackingStore(_Inout_ PBNXT_ADAPTER Adapter);
VOID NTAPI BnxtHwrmResourceQcaps(_Inout_ PBNXT_ADAPTER Adapter);
BOOLEAN NTAPI BnxtHwrmFuncConfig(_Inout_ PBNXT_ADAPTER Adapter);
BOOLEAN NTAPI BnxtHwrmManufacturingInfo(_Inout_ PBNXT_ADAPTER Adapter);
BOOLEAN NTAPI BnxtHwrmPortPhyQcfg(_Inout_ PBNXT_ADAPTER Adapter);
VOID NTAPI BnxtHwrmPortPhyConfig(_Inout_ PBNXT_ADAPTER Adapter);
BOOLEAN NTAPI BnxtHwrmRingAlloc(_Inout_ PBNXT_ADAPTER Adapter, _In_ UCHAR RingType);
PVOID NTAPI BnxtHwrmRingFree(_Inout_ PBNXT_ADAPTER Adapter, _In_ UCHAR RingType, _In_ USHORT RingId);
BOOLEAN NTAPI BnxtHwrmFreeRings(_Inout_ PBNXT_ADAPTER Adapter);
PVOID NTAPI BnxtHwrmStatCtxAlloc(_Inout_ PBNXT_ADAPTER Adapter);
PVOID NTAPI BnxtHwrmRingGroupAlloc(_Inout_ PBNXT_ADAPTER Adapter);
PVOID NTAPI BnxtHwrmFuncVfConfig(_Inout_ PBNXT_ADAPTER Adapter);
BOOLEAN NTAPI BnxtHwrmSetAsyncEventCr(_Inout_ PBNXT_ADAPTER Adapter);
BOOLEAN NTAPI BnxtHwrmVnicConfig(_Inout_ PBNXT_ADAPTER Adapter);
BOOLEAN NTAPI BnxtHwrmL2FilterAlloc(_Inout_ PBNXT_ADAPTER Adapter);
PVOID NTAPI BnxtHwrmL2FilterFree(_Inout_ PBNXT_ADAPTER Adapter);
BOOLEAN NTAPI BnxtHwrmSetRxMask(_Inout_ PBNXT_ADAPTER Adapter, _In_ ULONG RxMask);

/* bnxtnic.c */
VOID NTAPI BnxtGetBasicInfo(_Inout_ PBNXT_ADAPTER Adapter);
BOOLEAN NTAPI BnxtGetDeviceInfo(_Inout_ PBNXT_ADAPTER Adapter);
VOID NTAPI BnxtLayoutMemory(_Inout_ PBNXT_ADAPTER Adapter);
BOOLEAN NTAPI BnxtQueryLink(_Inout_ PBNXT_ADAPTER Adapter);
BOOLEAN NTAPI BnxtInitResources(_Inout_ PBNXT_ADAPTER Adapter);
BOOLEAN NTAPI BnxtAllocResources(_Inout_ PBNXT_ADAPTER Adapter);
ULONG NTAPI BnxtPostRxBuffers(_Inout_ PBNXT_ADAPTER Adapter);
VOID NTAPI BnxtSendPacket(_Inout_ PBNXT_ADAPTER Adapter, _Inout_ PBNXT_PACKET Packet);
VOID NTAPI BnxtServiceRings(_Inout_ PBNXT_ADAPTER Adapter);
VOID NTAPI BnxtServiceInterrupt(_Inout_ PBNXT_ADAPTER Adapter);
VOID NTAPI BnxtShutdownChip(_Inout_ PBNXT_ADAPTER Adapter);
