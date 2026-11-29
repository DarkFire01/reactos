/*
 * PROJECT:     ReactOS Qualcomm Atheros KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Global header for kd_02_1969
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <ntifs.h>
#include <arc/arc.h>
#include <kdnetshareddata.h>
#include <kdnetextensibility.h>

/* PCI identity ***************************************************************/

#define ATL_PCI_VENDOR_ID           0x1969

#define ATL_DEV_L2C                 0x1062
#define ATL_DEV_L1C                 0x1063
#define ATL_DEV_L1D                 0x1073
#define ATL_DEV_L1D_2               0x1083
#define ATL_DEV_L2CB                0x2060
#define ATL_DEV_L2CB2               0x2062
#define ATL_DEV_AR8162              0x1090
#define ATL_DEV_AR8161              0x1091

/* Chip classes, as the module tells them apart */
#define ATL_CHIP_UNSUPPORTED        0
#define ATL_CHIP_L1C                1
#define ATL_CHIP_L2C                2
#define ATL_CHIP_L1D                3
#define ATL_CHIP_L2CB               4
#define ATL_CHIP_ALX_GIGA           5
#define ATL_CHIP_ALX_FAST           6

/* Config space offsets the module touches directly */
#define ATL_PCI_CFG_DEVICE_ID       0x02
#define ATL_PCI_CFG_COMMAND         0x04
#define ATL_PCI_CFG_REVISION        0x08
#define ATL_PCI_CFG_SUBVENDOR_ID    0x2C
#define ATL_PCI_CFG_SUBSYSTEM_ID    0x2E
#define ATL_PCI_CFG_PMCSR           0x44
#define ATL_PCI_CFG_DEV_STATUS      0x62

#define ATL_PCI_COMMAND_DECODE      0x0007
#define ATL_PCI_COMMAND_INTX_OFF    0x0400
#define ATL_PCI_DEV_STATUS_ERRORS   0x000F

/* The revision byte holds the stepping above bit 3 */
#define ATL_REV_SHIFT               3
#define ATL_REV_A0                  0
#define ATL_REV_A1                  1
#define ATL_REV_B0                  2
#define ATL_REV_WITH_CR             0x02
#define ATL_REV_L2CB_C0             0xC0

/* MMIO registers *************************************************************/

#define ATL_REG_DEV_CTRL            0x0060
#define ATL_DEV_CTRL_MAXRRS_SHIFT   12
#define ATL_DEV_CTRL_MAXRRS_MASK    0x7
#define ATL_DEV_CTRL_MAXRRS_MIN     2

#define ATL_REG_LNK_CTRL            0x0068
#define ATL_LNK_CTRL_EXT_SYNC       0x00000080

#define ATL_REG_MSIX_MASK           0x0090

#define ATL_REG_UE_SVRT             0x010C
#define ATL_UE_SVRT_DLP             0x00000010
#define ATL_UE_SVRT_FCP             0x00002000

#define ATL_REG_EFLD                0x0204
#define ATL_EFLD_START              0x00000001
#define ATL_EFLD_BUSY               0x00000021
#define ATL_EFLD_PRESENT            0x00000600

#define ATL_REG_SLD                 0x0218
#define ATL_SLD_START               0x00000800
#define ATL_SLD_BUSY                0x00001800

#define ATL_REG_PHYMISC             0x1000
#define ATL_PHYMISC_FORCE_RCV_DET   0x00000004
#define ATL_PHYMISC_PATCH_MASK      0x00FF0000
#define ATL_PHYMISC_PATCH_VALUE     0x00A00000

#define ATL_REG_PHYMISC2            0x1004
#define ATL_PHYMISC2_SERDES_TH      0x000F0000

#define ATL_REG_PDLL_TRNS1          0x1104
#define ATL_PDLL_TRNS1_D3PLLOFF_EN  0x00000800

#define ATL_REG_TWSI_DBG            0x1108
#define ATL_TWSI_DBG_DEV_EXIST      0x20000000

#define ATL_REG_DMA_DBG             0x1114
#define ATL_DMA_DBG_VENDOR_MSG      0x00000001

#define ATL_REG_OTP_CTRL            0x12F0
#define ATL_OTP_CTRL_CLK_EN         0x00000002

#define ATL_REG_PMCTRL              0x12F8
#define ATL_PMCTRL_L1_EN            0x00000008
#define ATL_PMCTRL_L0S_EN           0x00001000
#define ATL_PMCTRL_TXL1_AFTER_L0S   0x00002000
#define ATL_PMCTRL_L1_TIMER_MASK    0x000F0000
#define ATL_PMCTRL_L1_TIMER_SHIFT   16
#define ATL_PMCTRL_L1_SRDS_EN       0x00000030
#define ATL_PMCTRL_CLKREQ_EN        0x10000000
#define ATL_PMCTRL_ASPM_FCEN        0x40000000

#define ATL_REG_LTSSM_ID_CTRL       0x12FC
#define ATL_LTSSM_ID_WRO_EN         0x00001000

#define ATL_REG_MASTER              0x1400
#define ATL_MASTER_DMA_MAC_RST      0x00000001
#define ATL_MASTER_WAKEN_25M        0x00000020
#define ATL_MASTER_OOB_DIS          0x00000040
#define ATL_MASTER_SYSALVTIMER_EN   0x00000080
#define ATL_MASTER_IRQMOD1_EN       0x00000400
#define ATL_MASTER_IRQMOD2_EN       0x00000800
#define ATL_MASTER_PCLKSEL_SRDS     0x00001000
#define ATL_MASTER_OTP_FLG          0x80000000

#define ATL_REG_IRQ_MODU_TIMER      0x1408

#define ATL_REG_PHY_CTRL            0x140C
#define ATL_PHY_CTRL_DSPRST_OUT     0x00000001
#define ATL_PHY_CTRL_KEEP_MASK      0xFFFD9F5A
#define ATL_PHY_CTRL_HIB_EN         0x00000C00
#define ATL_PHY_CTRL_RST_ANALOG     0x00001000

#define ATL_REG_MAC_STS             0x1410
#define ATL_MAC_STS_QUEUES_BUSY     0x0000000C
#define ATL_MAC_STS_IDLE_MASK       0x0000000F

#define ATL_REG_MDIO                0x1414
#define ATL_MDIO_MODE_EXT           0x40000000
#define ATL_MDIO_BUSY               0x08000000
#define ATL_MDIO_CLK_25MD128        0x07000000
#define ATL_MDIO_START              0x00800000
#define ATL_MDIO_SPRES_PRMBL        0x00400000
#define ATL_MDIO_OP_READ            0x00200000
#define ATL_MDIO_REG_SHIFT          16
#define ATL_MDIO_REG_MASK           0x1F

#define ATL_REG_LINK_STATUS         0x1418

#define ATL_REG_SERDES              0x1424
#define ATL_SERDES_MACCLK_SLWDWN    0x00020000
#define ATL_SERDES_PHYCLK_SLWDWN    0x00040000

#define ATL_REG_LPI_DECISN_TIMER    0x143C
#define ATL_LPI_DECISN_TIMER_L2CB   32000

#define ATL_REG_LPI_CTRL            0x1440
#define ATL_LPI_CTRL_EN             0x00000001

#define ATL_REG_MDIO_EXTN           0x1448
#define ATL_MDIO_EXTN_DEVAD_SHIFT   16
#define ATL_MDIO_EXTN_DEVAD_MASK    0x1F

#define ATL_REG_IDLE_DECISN_TIMER   0x1474
#define ATL_IDLE_DECISN_TIMER_DEF   0x400

#define ATL_REG_MAC_CTRL            0x1480
#define ATL_MAC_CTRL_TX_EN          0x00000001
#define ATL_MAC_CTRL_RX_EN          0x00000002
#define ATL_MAC_CTRL_TXFC_EN        0x00000004
#define ATL_MAC_CTRL_RXFC_EN        0x00000008
#define ATL_MAC_CTRL_LPBACK_EN      0x00000010
#define ATL_MAC_CTRL_FULLD          0x00000020
#define ATL_MAC_CTRL_CRC_PAD        0x000000C0
#define ATL_MAC_CTRL_VLANSTRIP      0x00004000
#define ATL_MAC_CTRL_PROMISC_EN     0x00008000
#define ATL_MAC_CTRL_SPEED_10_100   0x00100000
#define ATL_MAC_CTRL_SPEED_1000     0x00200000
#define ATL_MAC_CTRL_MULTIALL_EN    0x02000000
#define ATL_MAC_CTRL_BRD_EN         0x04000000
#define ATL_MAC_CTRL_SINGLE_PAUSE   0x10000000
#define ATL_MAC_CTRL_HASH_ALG_HI5B  0x20000000
#define ATL_MAC_CTRL_WOLSPED_SWEN   0x40000000
#define ATL_MAC_CTRL_FAST_PAUSE     0x80000000

#define ATL_REG_STAD0               0x1488
#define ATL_REG_STAD1               0x148C
#define ATL_REG_HASH_TBL0           0x1490
#define ATL_REG_HASH_TBL1           0x1494
#define ATL_REG_MTU                 0x149C
#define ATL_REG_WOL0                0x14A0

/* On-chip SRAM layout, only programmed for the L2C-B */
#define ATL_REG_SRAM_RFD0_INFO      0x1500
#define ATL_REG_SRAM_TRD_ADDR       0x1518
#define ATL_REG_SRAM_RXF_ADDR       0x1520
#define ATL_REG_SRAM_RXF_LEN        0x1524
#define ATL_REG_SRAM_TXF_ADDR       0x1528
#define ATL_REG_SRAM_TXF_LEN        0x152C
#define ATL_REG_SRAM_LOAD_PTR       0x1534
#define ATL_SRAM_RXF_LEN_MASK       0xFFF
#define ATL_SRAM_RXF_LEN_8K         0x2000

#define ATL_REG_RX_BASE_ADDR_HI     0x1540
#define ATL_REG_TX_BASE_ADDR_HI     0x1544
#define ATL_REG_RFD_ADDR_LO         0x1550
#define ATL_REG_RFD_RING_SZ         0x1560
#define ATL_REG_RFD_BUF_SZ          0x1564
#define ATL_REG_RRD_ADDR_LO         0x1568
#define ATL_REG_RRD_RING_SZ         0x1578
#define ATL_REG_TPD_PRI0_ADDR_LO    0x1580
#define ATL_REG_TPD_RING_SZ         0x1584

#define ATL_REG_TXQ0                0x1590
#define ATL_TXQ0_EN                 0x00000020
#define ATL_TXQ0_DEFAULT            0x020000D5
#define ATL_TXQ0_L2CB               0x004000D5

#define ATL_REG_TXQ1                0x1594
#define ATL_TXQ1_JUMBO_TSO_MAX      0x1C00
#define ATL_TXQ1_ERRLGPKT_DROP_EN   0x00000800

#define ATL_REG_TXF_WATER_MARK      0x1598

#define ATL_REG_RXQ0                0x15A0
#define ATL_RXQ0_EN                 0x80000000
#define ATL1C_RXQ0_DEFAULT          0x00800080
#define ATL1C_RXQ0_ASPM_THRUPUT     0x00000003
#define ALX_RXQ0_DEFAULT            0x208100BC
#define ALX_RXQ0_ASPM_THRESH_GIGA   0x00000003

#define ATL_REG_RXQ2                0x15A8
#define ATL_RXQ2_XOFF_THRESH        0x00C00000
#define ATL_RXQ2_XON_MASK           0xFFF
#define ATL_RXF_FLOW_CTRL_RSVD      3136
#define ATL_MTU_STD_ALGN            1536

#define ATL_REG_RXD_DMA_CTRL        0x15AC

#define ATL_REG_DMA                 0x15C0
#define ATL_DMA_DEFAULT             0x00047C04
#define ATL_DMA_RREQ_BLEN_SHIFT     4
#define ATL_DMA_RCHNL_SEL_SHIFT     26
#define ATL_DMA_RCHNL_SEL_MASK      0x3

#define ATL_REG_SMB_TIMER           0x15C4
#define ATL_REG_TINT_TPD_THRSHLD    0x15C8
#define ATL_REG_TINT_TIMER          0x15CC
#define ATL_REG_RFD_PIDX            0x15E0
#define ATL_REG_TPD_PRI0_PIDX       0x15F2
#define ATL_REG_TPD_PRI0_CIDX       0x15F6

#define ATL_REG_ISR                 0x1600
#define ATL_ISR_DIS                 0x80000000
#define ATL_REG_IMR                 0x1604

#define ATL_REG_INT_RETRIG          0x1608
#define ATL_INT_RETRIG_TO           20000

#define ATL_REG_DRV                 0x1804
#define ATL_DRV_PHY_MASK            0x03E00000
#define ATL_DRV_PHY_PAUSE           0x00200000
#define ATL_DRV_PHY_DUPLEX          0x00400000
#define ATL_DRV_PHY_10              0x00800000
#define ATL_DRV_PHY_100             0x01000000
#define ATL_DRV_PHY_1000            0x02000000
#define ATL_DRV_PHY_AUTO            0x04000000

#define ATL_REG_CLK_GATE            0x1814
#define ATL1C_CLK_GATE_ALL          0x1F
#define ALX_CLK_GATE_ALL            0x3F

/* Windows writes this pattern once it has accepted the chip */
#define ATL_REG_CHIP_PROBE          0x190C
#define ATL_CHIP_PROBE_PATTERN      0x11111111

#define ATL_REG_HQTPD               0x193C
#define ATL_HQTPD_DEFAULT           0x80000555

#define ATL_REG_MISC                0x19C0
#define ATL_MISC_INTNLOSC_OPEN      0x00000008
#define ATL_MISC_ISO_EN             0x00001000
#define ATL_MISC_PSW_OCP_DEF        0x00E00000

#define ATL_REG_MISC2               0x19C8
#define ATL_MISC2_CALB_START        0x00000001

#define ATL_REG_MISC3               0x19CC
#define ATL_MISC3_25M_NOTO_INTNL    0x00000001
#define ATL_MISC3_25M_BY_SW         0x00000002

/* PHY registers **************************************************************/

#define ATL_MII_BMCR                0x00
#define ATL_BMCR_FULLDPLX           0x0100
#define ATL_BMCR_ANRESTART          0x0200
#define ATL_BMCR_ANENABLE           0x1000
#define ATL_BMCR_SPEED100           0x2000
#define ATL_BMCR_RESET              0x8000

#define ATL_MII_BMSR                0x01
#define ATL_BMSR_LSTATUS            0x0004

#define ATL_MII_ADVERTISE           0x04
#define ATL_ADVERTISE_10HALF        0x0020
#define ATL_ADVERTISE_10FULL        0x0040
#define ATL_ADVERTISE_100HALF       0x0080
#define ATL_ADVERTISE_100FULL       0x0100
#define ATL_ADVERTISE_PAUSE         0x0C00
#define ATL_ADVERTISE_RESERVED      0x1000

#define ATL_MII_CTRL1000            0x09
#define ATL_ADVERTISE_1000FULL      0x0200

#define ATL_MII_GIGA_PSSR           0x11
#define ATL_GIGA_PSSR_DPLX          0x2000
#define ATL_GIGA_PSSR_SPD_DPLX_RES  0x0800
#define ATL_GIGA_PSSR_SPEED_MASK    0xC000
#define ATL_GIGA_PSSR_10            0x0000
#define ATL_GIGA_PSSR_100           0x4000
#define ATL_GIGA_PSSR_1000          0x8000

#define ATL_MII_IER                 0x12
#define ATL_IER_LINK_CHANGE         0x0C00

#define ATL_MII_DBG_ADDR            0x1D
#define ATL_MII_DBG_DATA            0x1E
#define ATL_MII_DBG_ADDR_DONE       0x3F

/* Debug port registers */
#define ATL_PHYDBG_ANACTRL          0x00
#define ATL_ANACTRL_DEF             0x02EF
#define ATL_ANACTRL_GATE_80         0x0080
#define ATL_PHYDBG_SYSMODCTRL       0x04
#define ATL_SYSMODCTRL_IECHOADJ_DEF 0xBB8B
#define ATL1C_SYSMODCTRL_HIB_DEF    0x88BB
#define ATL_PHYDBG_SRDSYSMOD        0x05
#define ATL_SRDSYSMOD_DEF           0x2C46
#define ATL_PHYDBG_0A               0x0A
#define ATL_PHYDBG_0A_BIT13         0x2000
#define ATL_PHYDBG_HIBNEG           0x0B
#define ATL_HIBNEG_PSHIB_EN         0x8000
#define ALX_HIBNEG_NOHIB            0x2C40
#define ATL_PHYDBG_TST10BTCFG       0x12
#define ATL_TST10BTCFG_DEF          0x4C04
#define ATL_PHYDBG_AZ_ANADECT       0x15
#define ATL_AZ_ANADECT_DEF          0x3220
#define ATL_PHYDBG_LEGCYPS          0x29
#define ATL_LEGCYPS_EN              0x8000
#define ATL_LEGCYPS_DEF             0x129D
#define ATL1C_LEGCYPS_HIB_DEF       0x36DD
#define ATL_PHYDBG_TST100BTCFG      0x36
#define ATL1C_TST100BTCFG_DEF       0xE1AC
#define ALX_TST100BTCFG_DEF         0xE12C
#define ATL_PHYDBG_GREENCFG         0x3B
#define ATL_GREENCFG_08             0x0008
#define ALX_GREENCFG_DEF            0x7078
#define ATL_PHYDBG_GREENCFG2        0x3D
#define ATL_GREENCFG2_BP_GREEN      0x8000
#define ATL_GREENCFG2_GATE_DFSE_EN  0x0080
#define ATL_PHYDBG_3E               0x3E
#define ATL_PHYDBG_3E_BIT15         0x8000

/* Extended (clause 45 style) PHY registers */
#define ATL_MIIEXT_PCS              3
#define ATL_MIIEXT_ANEG             7

#define ATL_MIIEXT_LOCAL_EEEADV     0x003C
#define ATL_EEEADV_L2CB             0x0002
#define ALX_EEEADV_DEF              0x0006
#define ATL_MIIEXT_CLDCTRL3         0x8003
#define ATL_CLDCTRL3_DEF            0x4D19
#define ATL_CLDCTRL3_L1D2_DEF       0x5D19
#define ATL_CLDCTRL3_PATCHED        0xDD19
#define ATL_CLDCTRL3_BP_CABLE1TH    0x8000
#define ATL_MIIEXT_CLDCTRL5         0x8005
#define ATL_CLDCTRL5_BP_VD_HLFBIAS  0x4000
#define ATL_MIIEXT_CLDCTRL7         0x8007
#define ATL_CLDCTRL7_L2CB2_DEF      0x0175
#define ATL_MIIEXT_CLDCTRL8         0x8008
#define ATL_CLDCTRL8_DEF            0x2034
#define ATL_MIIEXT_VDRVBIAS         0x8009
#define ATL_VDRVBIAS_DEF            0xE003
#define ATL_VDRVBIAS_L1D2_DEF       0x18C0
#define ATL_MIIEXT_CLDCTRL11        0x800B
#define ATL_CLDCTRL11_L2CB2_DEF     0x0094
#define ATL_MIIEXT_CLDCTRL12        0x800C
#define ATL_CLDCTRL12_L2CB2_DEF     0x00EB
#define ATL_MIIEXT_CLDCTRL13        0x800D
#define ATL_CLDCTRL13_L1D2_DEF      0x003F
#define ATL_MIIEXT_NLP78            0x8027
#define ATL_NLP78_120M_DEF          0x8A05
#define ATL_MIIEXT_VDRVBIAS_ALX     0x8062
#define ATL_VDRVBIAS_ALX_DEF        0x0003

/* Speed capabilities handed to the PHY setup */
#define ATL_CAP_10_HALF             0x01
#define ATL_CAP_10_FULL             0x02
#define ATL_CAP_100_HALF            0x04
#define ATL_CAP_100_FULL            0x08
#define ATL_CAP_1000_FULL           0x10
#define ATL_CAP_FAST                0x0F
#define ATL_CAP_GIGA                0x1F

/* Descriptors ****************************************************************/

#define ATL_TX_RING_SIZE            127
#define ATL_RX_RING_SIZE            256
#define ATL_BUFFER_SIZE             2048
#define ATL_MTU                     0x7F8
#define ATL_MAX_FRAME_LENGTH        0xFFFF
#define ATL_FCS_LENGTH              4

#define ATL_TPD_ETHTYPE             0x00020000
#define ATL_TPD_EOP                 0x80000000

#define ATL_RRD_PKTLEN_MASK         0x3FFF
#define ATL_RRD_UPDATED             0x80000000

/* Low bits of a transmit handle carry the descriptor index */
#define ATL_HANDLE_INDEX_MASK       (~HANDLE_FLAGS)

typedef struct _ATL_TPD
{
    USHORT Length;
    USHORT VlanTag;
    ULONG Flags;
    ULONG64 Address;
} ATL_TPD, *PATL_TPD;

typedef struct _ATL_RRD
{
    ULONG Checksum;
    ULONG RssHash;
    ULONG Info;
    ULONG Status;
} ATL_RRD, *PATL_RRD;

/* Lives in the hardware context kdnet allocates, layout matches Windows */
typedef struct _ATL_ADAPTER
{
    ATL_TPD TxRing[ATL_TX_RING_SIZE];
    ATL_RRD RxReturnRing[ATL_RX_RING_SIZE];
    ULONG64 RxFreeRing[ATL_RX_RING_SIZE];
    UCHAR TxBuffer[ATL_BUFFER_SIZE];
    UCHAR RxBuffer[ATL_RX_RING_SIZE][ATL_BUFFER_SIZE];
    USHORT TxProducer;
    USHORT RxProducer;
    USHORT SubVendorId;
    USHORT SubSystemId;
    USHORT DeviceId;
    UCHAR Revision;
    UCHAR DmaChannels;
    BOOLEAN CableDetectPatch;
    BOOLEAN PhyMiscPatch;
    BOOLEAN ExtSyncPatch;
    BOOLEAN LinkPatch;
    PUCHAR Registers;
    ULONG Chip;
    ULONG RxConsumer;
    ULONG TxConsumer;
    PKDNET_SHARED_DATA KdNet;
} ATL_ADAPTER, *PATL_ADAPTER;

#ifdef _WIN64
C_ASSERT(FIELD_OFFSET(ATL_ADAPTER, TxProducer) == 534512);
C_ASSERT(FIELD_OFFSET(ATL_ADAPTER, Registers) == 534528);
C_ASSERT(FIELD_OFFSET(ATL_ADAPTER, KdNet) == 534552);
C_ASSERT(sizeof(ATL_ADAPTER) == 534560);
#endif

#define ATL_CONTEXT_SIZE ((ULONG)sizeof(ATL_ADAPTER))

/* MDIO access flags */
#define ATL_MDIO_EXTENDED           0x01
#define ATL_MDIO_FAST               0x02

/* atlnic.c */
NTSTATUS NTAPI AtlInitializeController(_In_ PKDNET_SHARED_DATA KdNet);
VOID NTAPI AtlShutdownController(_In_ PVOID Adapter);
NTSTATUS NTAPI AtlGetTxPacket(_In_ PVOID Adapter, _Out_ PULONG Handle);
NTSTATUS NTAPI AtlSendTxPacket(_In_ PVOID Adapter, _In_ ULONG Handle, _In_ ULONG Length);
NTSTATUS NTAPI AtlGetRxPacket(_In_ PVOID Adapter, _Out_ PULONG Handle, _Out_ PVOID *Packet, _Out_ PULONG Length);
VOID NTAPI AtlReleaseRxPacket(_In_ PVOID Adapter, _In_ ULONG Handle);
PVOID NTAPI AtlGetPacketAddress(_In_ PVOID Adapter, _In_ ULONG Handle);
ULONG NTAPI AtlGetPacketLength(_In_ PVOID Adapter, _In_ ULONG Handle);

/* atlmac.c */
BOOLEAN AtlIsAlx(_In_ PATL_ADAPTER Adapter);
ULONG AtlRead32(_In_ PATL_ADAPTER Adapter, _In_ ULONG Offset);
USHORT AtlRead16(_In_ PATL_ADAPTER Adapter, _In_ ULONG Offset);
VOID AtlWrite32(_In_ PATL_ADAPTER Adapter, _In_ ULONG Offset, _In_ ULONG Value);
VOID AtlWrite16(_In_ PATL_ADAPTER Adapter, _In_ ULONG Offset, _In_ USHORT Value);
BOOLEAN AtlPollClear(_In_ PATL_ADAPTER Adapter, _In_ ULONG Offset, _In_ ULONG Mask, _In_ ULONG Tries,
                     _In_ ULONG DelayUs, _In_ BOOLEAN DelayFirst, _Out_opt_ PULONG LastValue);
VOID AtlReadPciConfig(_In_ PATL_ADAPTER Adapter, _Out_writes_bytes_(Length) PVOID Buffer,
                      _In_ ULONG Offset, _In_ ULONG Length);
VOID AtlWritePciConfig(_In_ PATL_ADAPTER Adapter, _In_reads_bytes_(Length) PVOID Buffer,
                       _In_ ULONG Offset, _In_ ULONG Length);
VOID AtlReadPermanentAddress(_In_ PATL_ADAPTER Adapter, _Out_writes_(6) PUCHAR Address);
BOOLEAN AtlStartHardware(_In_ PATL_ADAPTER Adapter);
VOID AtlApplyLinkSettings(_In_ PATL_ADAPTER Adapter);
BOOLEAN AtlResetMac(_In_ PATL_ADAPTER Adapter);

/* atlphy.c */
BOOLEAN AtlPhyRead(_In_ PATL_ADAPTER Adapter, _In_ ULONG Flags, _In_ UCHAR Device, _In_ USHORT Register,
                   _Out_ PUSHORT Data);
BOOLEAN AtlPhyWrite(_In_ PATL_ADAPTER Adapter, _In_ ULONG Flags, _In_ UCHAR Device, _In_ USHORT Register,
                    _In_ USHORT Data);
VOID AtlPhyDbgRead(_In_ PATL_ADAPTER Adapter, _In_ USHORT Register, _Out_ PUSHORT Data);
VOID AtlPhyDbgWrite(_In_ PATL_ADAPTER Adapter, _In_ USHORT Register, _In_ USHORT Data);
BOOLEAN AtlResetPhy(_In_ PATL_ADAPTER Adapter);
BOOLEAN AtlSetupPhyLink(_In_ PATL_ADAPTER Adapter, _In_ UCHAR Caps);
BOOLEAN AtlWaitForLink(_In_ PATL_ADAPTER Adapter, _In_ ULONG TimeoutMs);
