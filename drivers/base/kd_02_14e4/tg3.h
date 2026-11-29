/*
 * PROJECT:     ReactOS Broadcom KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     NetXtreme (tg3 class) definitions
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include "kdbcm.h"

/* PCI configuration space ****************************************************/

#define TG3PCI_COMMAND              0x04
#define TG3PCI_CACHELINESZ          0x0C
#define TG3PCI_BASE0_LOW            0x10
#define TG3PCI_BASE0_HIGH           0x14
#define TG3PCI_SUBSYSVENID          0x2C
#define TG3PCI_IRQ_LINE             0x3C
#define TG3PCI_X_COMMAND            0x40
#define TG3PCI_PM_CTRL_STAT         0x44
#define TG3PCI_X_TARGET_CTRL        0x4C
#define TG3PCI_RETRY_CTRL           0x64
#define TG3PCI_MISC_HOST_CTRL       0x68
#define TG3PCI_DMA_RW_CTRL          0x6C
#define TG3PCI_PCISTATE             0x70
#define TG3PCI_CLOCK_CTRL           0x74
#define TG3PCI_REG_BASE_ADDR        0x78
#define TG3PCI_MEM_WIN_BASE_ADDR    0x7C
#define TG3PCI_REG_DATA             0x80
#define TG3PCI_MEM_WIN_DATA         0x84
#define TG3PCI_MSI_DATA_LEGACY      0xB4
#define TG3PCI_DUAL_MAC_CTRL        0xB8
#define TG3PCI_PRODID_ASICREV       0xBC
#define TG3PCI_PCIE_DEVCTL          0xD8
#define TG3PCI_PCIE_LNKCTL          0xDC

#define PCI_COMMAND_MEMORY_SERR     0x0142
#define PCI_COMMAND_ENABLE          0x0006
#define PCI_COMMAND_MWI             0x0010

#define MISC_HOST_CTRL_MASK_PCI_INT 0x00000002
#define MISC_HOST_CTRL_TAGGED_STATUS 0x00000200
#define MISC_HOST_CTRL_DEFAULT      0x0000009A

#define PCISTATE_CONV_PCI_MODE      0x00000004
#define PCISTATE_RETRY_SAME_DMA     0x00002000
#define CLOCK_CTRL_DELAY_PCI_GRANT  0x80000000

#define DUAL_MAC_CTRL_ID            0x00000004

/* Mailboxes ******************************************************************/

#define MAILBOX_INTERRUPT_0         0x0204
#define MAILBOX_RCV_STD_PROD_IDX    0x026C
#define MAILBOX_RCV_JUMBO_PROD_IDX  0x0274
#define MAILBOX_RCV_MINI_PROD_IDX   0x027C
#define MAILBOX_RCVRET_CON_IDX_0    0x0284
#define MAILBOX_SNDHOST_PROD_IDX_0  0x0304
#define MAILBOX_SNDNIC_PROD_IDX_0   0x0384

/* MAC block ******************************************************************/

#define MAC_MODE                    0x0400
#define MAC_STATUS                  0x0404
#define MAC_EVENT                   0x0408
#define MAC_LED_CTRL                0x040C
#define MAC_ADDR_0_HIGH             0x0410
#define MAC_ADDR_0_LOW              0x0414
#define MAC_TX_BACKOFF_SEED         0x0438
#define MAC_RX_MTU_SIZE             0x043C
#define MAC_MI_COM                  0x044C
#define MAC_MI_STAT                 0x0450
#define MAC_MI_MODE                 0x0454
#define MAC_TX_MODE                 0x045C
#define MAC_TX_LENGTHS              0x0464
#define MAC_RX_MODE                 0x0468
#define MAC_HASH_REG_0              0x0470
#define MAC_RCV_RULE_0              0x0480
#define MAC_RCV_VALUE_0             0x0484
#define MAC_RCV_RULE_1              0x0488
#define MAC_RCV_VALUE_1             0x048C
#define MAC_RCV_RULE_CFG            0x0500

#define MAC_MODE_HALF_DUPLEX        0x00000002
#define MAC_MODE_PORT_MODE_MASK     0x0000000C
#define MAC_MODE_PORT_MODE_MII      0x00000004
#define MAC_MODE_PORT_MODE_GMII     0x00000008
#define MAC_MODE_PORT_INT_LPBACK    0x00000010
#define MAC_MODE_LINK_POLARITY      0x00000400
#define MAC_MODE_RXSTAT_ENABLE      0x00000800
#define MAC_MODE_TXSTAT_ENABLE      0x00004000
#define MAC_MODE_RXSTAT_CLEAR       0x00001000
#define MAC_MODE_TXSTAT_CLEAR       0x00008000
#define MAC_MODE_RX_ENABLE_ALL      0x00E0D800
#define MAC_MODE_FHDE_ENABLE        0x00200000
#define MAC_MODE_APE_ENABLE         0x18000000

#define MAC_STATUS_LNKSTATE_CHANGED 0x00001000
#define MAC_STATUS_MI_INTERRUPT     0x00800000
#define MAC_EVENT_LNKSTATE_CHANGED  0x00001000
#define MAC_EVENT_MI_INTERRUPT      0x00800000

#define MAC_MI_COM_BUSY             0x20000000
#define MAC_MI_COM_CMD_WRITE        0x0120
#define MAC_MI_COM_CMD_READ         0x0140
#define MAC_MI_STAT_10MBPS_MODE     0x00000002
#define MAC_MI_MODE_AUTO_POLL       0x00000010
#define MAC_MI_MODE_DEFAULT         0x000C0000

#define MAC_TX_MODE_FLOW_CTRL       0x00000010
#define MAC_RX_MODE_FLOW_CTRL       0x00000004
#define MAC_RX_MODE_KEEP_VLAN_TAG   0x00000080
#define MAC_RX_MODE_PROMISC         0x00000100
#define MAC_RX_MODE_RSS_DEFAULT     0x01700000

#define MAC_TX_LENGTHS_DEFAULT      0x00002620

/* Receive and send engines ***************************************************/

#define SNDDATAI_MODE               0x0C00
#define SNDDATAI_STATSCTRL          0x0C08
#define SNDDATAI_STATSENAB          0x0C0C
#define SNDDATAC_MODE               0x1000
#define SNDBDS_MODE                 0x1400
#define SNDBDI_MODE                 0x1800
#define SNDBDC_MODE                 0x1C00
#define RCVLPC_MODE                 0x2000
#define RCVLPC_CONFIG               0x2010
#define RCVLPC_STATSCTRL            0x2014
#define RCVLPC_STATS_ENABLE         0x2018
#define RCVDBDI_MODE                0x2400
#define RCVDBDI_JUMBO_FLAGS         0x2448
#define RCVDBDI_STD_BD_HIGH         0x2450
#define RCVDBDI_STD_BD_LOW          0x2454
#define RCVDBDI_STD_FLAGS           0x2458
#define RCVDBDI_STD_NIC_ADDR        0x245C
#define RCVDBDI_MINI_FLAGS          0x2468
#define RCVDCC_MODE                 0x2800
#define RCVBDI_MODE                 0x2C00
#define RCVBDI_STD_THRESH           0x2C18
#define STD_REPLENISH_LWM           0x2D00
#define JMB_REPLENISH_LWM           0x2D04
#define RCVCC_MODE                  0x3000
#define RCVLSC_MODE                 0x3400
#define MBFREE_MODE                 0x3800
#define HOSTCC_MODE                 0x3C00
#define HOSTCC_RXCOL_TICKS          0x3C08
#define HOSTCC_TXCOL_TICKS          0x3C0C
#define HOSTCC_RXMAX_FRAMES         0x3C10
#define HOSTCC_TXMAX_FRAMES         0x3C14
#define HOSTCC_RXCOAL_TICK_INT      0x3C18
#define HOSTCC_TXCOAL_TICK_INT      0x3C1C
#define HOSTCC_RXCOAL_MAXF_INT      0x3C20
#define HOSTCC_TXCOAL_MAXF_INT      0x3C24
#define HOSTCC_STAT_COAL_TICKS      0x3C28
#define HOSTCC_STATS_BLK_HOST_HIGH  0x3C30
#define HOSTCC_STATS_BLK_HOST_LOW   0x3C34
#define HOSTCC_STATUS_BLK_HOST_HIGH 0x3C38
#define HOSTCC_STATUS_BLK_HOST_LOW  0x3C3C
#define HOSTCC_STATS_BLK_NIC_ADDR   0x3C40
#define HOSTCC_STATUS_BLK_NIC_ADDR  0x3C44
#define MEMARB_MODE                 0x4000
#define BUFMGR_MODE                 0x4400
#define BUFMGR_MB_POOL_ADDR         0x4408
#define BUFMGR_MB_POOL_SIZE         0x440C
#define BUFMGR_MB_RDMA_LOW_WATER    0x4410
#define BUFMGR_MB_MACRX_LOW_WATER   0x4414
#define BUFMGR_MB_HIGH_WATER        0x4418
#define BUFMGR_DMA_DESC_POOL_ADDR   0x442C
#define BUFMGR_DMA_DESC_POOL_SIZE   0x4430
#define BUFMGR_DMA_LOW_WATER        0x4434
#define BUFMGR_DMA_HIGH_WATER       0x4438
#define BUFMGR_RX_MB_FREE           0x4450
#define RDMAC_MODE                  0x4800
#define RDMAC_RSRVCTRL              0x4900
#define RDMAC_LSO_CRPTEN_CTRL       0x4910
#define RDMAC_LENGTH_0              0x4BE0
#define RDMAC_LENGTH_1              0x4BE4
#define WDMAC_MODE                  0x4C00
#define RX_CPU_MODE                 0x5000
#define RX_CPU_STATE                0x5004
#define TX_CPU_MODE                 0x5400
#define TX_CPU_STATE                0x5404
#define FTQ_RESET                   0x5C00
#define MSGINT_MODE                 0x6000
#define DMAC_MODE                   0x6400
#define GRC_MODE                    0x6800
#define GRC_MISC_CFG                0x6804
#define GRC_LOCAL_CTRL              0x6808
#define GRC_RX_CPU_EVENT            0x6810
#define GRC_EEPROM_ADDR             0x6838
#define GRC_EEPROM_DATA             0x683C

#define ENABLE_BIT                  0x00000002
#define RESET_BIT                   0x00000001

#define RCVLPC_CONFIG_DEFAULT       0x00000181
#define RCVLPC_STATSENAB_ALL        0x00FFFFFF
#define RCVDBDI_DISABLE_RING        0x00000002
#define RCVDBDI_STD_NIC_DEFAULT     0x00006000
#define RCVDBDI_STD_FLAGS_DEFAULT   0x06000000
#define RCVDBDI_STD_FLAGS_57XX      0x000017B8
#define RCVDCC_ATTN_ENABLE          0x00000004
#define RCVDBDI_MODE_DEFAULT        0x00000012
#define BUFMGR_MODE_ENABLE_ATTN     0x00000006
#define DMA_DESC_POOL_DEFAULT       0x00002000
#define HOSTCC_STATS_NIC_DEFAULT    0x00000300
#define HOSTCC_STATUS_NIC_DEFAULT   0x00000B00
#define WDMAC_MODE_ENABLE_ALL       0x000003FE
#define RDMAC_MODE_ENABLE_ALL       0x000003FE
#define RDMAC_MODE_SPLIT_ENABLE     0x00000BFE
#define RDMAC_RSRVCTRL_FIFO_OFLW    0x00000004
#define RDMAC_CRPTEN_5719           0x02000000
#define RDMAC_CRPTEN_5720           0x00200000
#define RDMAC_MAX_DMA_LENGTH        0x05EE
#define TX_MODE_ENABLE              0x00000002
#define RX_MODE_ENABLE_DEFAULT      0x00000402
#define RX_MODE_ENABLE_PROMISC_HW   0x00000482
#define FTQ_RESET_ALL               0xFFFFFFFF
#define TX_RX_CPU_HALT              0x00000400

#define GRC_MODE_HOST_DEFAULT       0x04030034
#define GRC_MODE_SWAP_DEFAULT       0x00000012
#define GRC_MODE_PCIE_HI_1K_EN      0x00400000
#define GRC_MISC_CFG_CORECLK_RESET  0x00000001
#define GRC_MISC_CFG_GPHY_KEEP_PWR  0x04000000
#define GRC_MISC_CFG_DISABLE_GRC_RESET_ON_PCIE 0x20000000
#define GRC_MISC_CFG_BOARD_SHIFT    13
#define GRC_MISC_CFG_BOARD_MASK     0x0F
#define GRC_LCLCTRL_INT_ON_ATTN     0x00000004
#define GRC_LCLCTRL_AUTO_SEEPROM    0x01000000
#define GRC_LCLCTRL_DEFAULT         0x00009008
#define GRC_LCLCTRL_KEEP_MASK       0x00000080
#define GRC_LCLCTRL_GPIO_UART_SEL   0x00000010
#define GRC_RX_CPU_DRIVER_EVENT     0x00004000

#define EEPROM_ADDR_DEFAULT         0x203C0000
#define EEPROM_ADDR_READ_START      0x82000000
#define EEPROM_ADDR_KEEP_MASK       0x63FF0000
#define EEPROM_ADDR_COMPLETE        0x40000000

/* NVRAM interface ************************************************************/

#define NVRAM_CMD                   0x7000
#define NVRAM_ADDR                  0x700C
#define NVRAM_RDDATA                0x7010
#define NVRAM_CFG1                  0x7014
#define NVRAM_CFG2                  0x7018
#define NVRAM_CFG3                  0x701C
#define NVRAM_SWARB                 0x7020
#define NVRAM_ACCESS                0x7024
#define NVRAM_WRITE1                0x7028
#define NVRAM_AUTOSENSE_STATUS      0x7038
#define NVRAM_SOFTWARE_STRAP        0x703C

#define NVRAM_CMD_READ_DWORD        0x00000198
#define NVRAM_CMD_DONE              0x00000008
#define NVRAM_ADDR_MASK             0x00FFFFFF
#define NVRAM_SWARB_REQ_SET1        0x00000002
#define NVRAM_SWARB_REQ_CLR1        0x00000020
#define NVRAM_SWARB_GNT1            0x00000200
#define NVRAM_ACCESS_ENABLE         0x00000001
#define NVRAM_CFG1_PROTECT_MODE     0x08000000
#define NVRAM_CFG1_COMPAT_BYPASS    0x80000000
#define NVRAM_CFG1_VENDOR_MASK      0x03000003
#define NVRAM_CFG1_5752_VENDOR_MASK 0x03C00003

/* Firmware, PCIe and power blocks ********************************************/

#define CPMU_CTRL                   0x3600
#define CPMU_LSPD_10MB_CLK          0x3604
#define CPMU_LSPD_1000MB_CLK        0x3610
#define CPMU_LNK_AWARE_PWRMD        0x3618
#define CPMU_CLCK_ORIDE_ENABLE      0x3624
#define CPMU_PADRNG_CTL             0x362C
#define CPMU_GEN2_PRODID_ASICREV    0x3658
#define CPMU_EEE_MODE               0x36B0
#define CPMU_EEE_DBTMR1             0x36B4
#define CPMU_EEE_DBTMR2             0x36B8
#define CPMU_EEE_LNKIDL_CTRL        0x36BC
#define CPMU_EEE_CTRL               0x36D0
#define OTP_MODE                    0x7500
#define OTP_CTRL                    0x7504
#define OTP_STATUS                  0x7508
#define OTP_ADDRESS                 0x750C
#define OTP_READ_DATA               0x7514
#define PCIE_TLDLPL_PORT            0x7C00
#define PCIE_PL_LO_PHYCTL1          0x7C14
#define PCIE_PL_LO_PHYCTL5          0x7D28
#define PCIE_PL_LO_PHYCTL9          0x7D54
#define PCIE_PHY_TSTCTL             0x7E2C

#define CPMU_CTRL_GPHY_10MB_RXONLY  0x00010000
#define CPMU_CLCK_ORIDE_MAC_ORIDE   0x80000000
#define CPMU_LSPD_10MB_6_25MHZ      0x00130000
#define CPMU_EEE_MODE_APE_TX_DET    0x00000080
#define CPMU_EEE_MODE_SND_IDX_DET   0x00000308
#define CPMU_EEE_MODE_ENABLE_5785   0x00100348
#define CPMU_EEE_MODE_ENABLE        0x00100308
#define CPMU_EEE_LNKIDL_PCIE_UART   0x01000004
#define CPMU_EEE_CTRL_EXIT_MASK     0x000001F8
#define CPMU_EEE_DBTMR_DEFAULT      0x07FF07FF
#define CPMU_PADRNG_FUNC_SHIFT      30
#define CPMU_PADRNG_FUNC_ID         0x20000000
#define PCIE_TLDLPL_DATA_FIFO_FIX   0x02000000
#define PCIE_PL_LO_PHYCTL1_L1PLLPD  0x80000000
#define PCIE_PL_LO_PHYCTL5_DEFAULT  0x0183003A
#define PCIE_PL_LO_PHYCTL9_DEFAULT  0x00007080
#define PCIE_PHY_TSTCTL_PSCRAM      0x00000060
#define PCIE_PHY_TSTCTL_PCIE10      0x00000020
#define PCIE_LNKCTL_CLKREQ_EN       0x00000100
#define PCIE_LNKCTL_ASPM_MASK       0x00000003
#define PCIE_DEVCTL_DISABLE_BITS    0xFFFFF7EF
#define PCIE_GEN2_SERDES_WORKAROUND 0x00008000

/* Indirect register space for APE and the PCIe serdes */
#define TG3_IND_PCIE_SERDES_CTRL    0x000000C4
#define TG3_IND_SUBSYS_ID           0x0000002C
#define APE_EVENT                   0x0001000C
#define APE_EVENT_1                 0x00000001
#define APE_MUTEX_BASE              0x00010000
#define APE_SEG_SIG                 0x00014000
#define APE_FW_STATUS               0x0001400C
#define APE_HOST_SEG_SIG            0x00014200
#define APE_HOST_SEG_LEN            0x00014204
#define APE_HOST_INIT_COUNT         0x00014208
#define APE_HOST_DRIVER_ID          0x0001420C
#define APE_HOST_BEHAVIOR           0x00014210
#define APE_HOST_HEARTBEAT_INT      0x00014214
#define APE_HOST_DRVR_STATE         0x0001421C
#define APE_EVENT_STATUS            0x00014300
#define APE_SHMEM_BASE              0x00014300

#define APE_SEG_SIG_MAGIC           0x41504521
#define APE_FW_STATUS_CHECK         0xF0000100
#define APE_FW_STATUS_READY         0x00000100
#define APE_HOST_SEG_SIG_MAGIC      0x484F5354
#define APE_HOST_SEG_LEN_MAGIC      0x00000020
#define APE_HOST_BEHAVIOR_NO_PHYLOCK 0x00000001
#define APE_HOST_DRIVER_ID_VALUE    0x130F0010
#define APE_SHMEM_MAGIC             0x50524F54
#define APE_SHMEM_LENGTH            0x0000001C
#define APE_EVENT_STATUS_PENDING    0x80000000
#define APE_LOCK_GRANT_DRIVER       0x00001000
#define APE_LOCK_PHY0               0
#define APE_LOCK_GRC                1
#define APE_LOCK_MEM                4

#define APE_DRIVER_UNLOAD           0
#define APE_DRIVER_START            1
#define APE_DRIVER_SUSPEND          2

/* NIC SRAM, reached through the memory window */
#define NIC_SRAM_STATS_START        0x0300
#define NIC_SRAM_STATS_END          0x0B00
#define NIC_SRAM_SEND_RCB           0x0100
#define NIC_SRAM_RCV_RET_RCB        0x0200
#define NIC_SRAM_FIRMWARE_MBOX      0x0B50
#define NIC_SRAM_DATA_SIG           0x0B54
#define NIC_SRAM_DATA_CFG           0x0B58
#define NIC_SRAM_DATA_PHY_ID        0x0B74
#define NIC_SRAM_FW_CMD_MBOX        0x0B78
#define NIC_SRAM_FW_DRV_STATE_MBOX  0x0C04
#define NIC_SRAM_DATA_CFG_2         0x0D38

#define NIC_SRAM_FIRMWARE_MBOX_MAGIC1 0x4B657654
#define NIC_SRAM_FIRMWARE_MBOX_MAGIC2 0x4B657654
#define NIC_SRAM_FIRMWARE_DONE      0xB49A89AB
#define NIC_SRAM_FW_ASF_PAUSE       0x55555555
#define NIC_SRAM_FW_ASF_PAUSED      0xAAAAAAAA
#define NIC_SRAM_FW_DRV_STATE_ASF   0x80000001
#define FWCMD_NICDRV_PAUSE_FW       0x00000002

#define BDINFO_FLAGS_DISABLED       0x00000002
#define BDINFO_SEND_RING_DEFAULT    0x00004000
#define BDINFO_SEND_NIC_RING        0x02000000

/* NIC_SRAM_DATA_CFG bits */
#define NVCFG_LED_MODE_MASK         0x0000000C
#define NVCFG_LED_MODE_PHY_1        0x00000004
#define NVCFG_LED_MODE_PHY_2        0x00000008
#define NVCFG_PHY_TYPE_MASK         0x00000030
#define NVCFG_PHY_TYPE_COPPER       0x00000010
#define NVCFG_PHY_TYPE_FIBER        0x00000020
#define NVCFG_ASF_ENABLE            0x00000040
#define NVCFG_ASF_NEW_HANDSHAKE     0x00000080
#define NVCFG_SHARED_100            0x00000100
#define NVCFG_EEE_ENABLE            0x00001000
#define NVCFG_APE_ENABLE            0x00200000
#define NVCFG2_LED_MODE_MASK        0x00018000
#define NVCFG2_LED_MODE_MAC         0x00000000
#define NVCFG2_LED_MODE_PHY_1       0x00008000
#define NVCFG2_LED_MODE_PHY_2       0x00010000
#define NVCFG2_LED_MODE_SHARED      0x00018000
#define NVCFG2_RESET_ON_HALT        0x00002000
#define NVCFG2_CAPACITIVE_COUPLING  0x00020000
#define NVCFG2_SERDES_PREEMPHASIS   0x00040000
#define SERDES_FIBER_5704_MAC       0x00000100

/* Chip revisions *************************************************************/

#define TG3_ASIC(Rev)               ((Rev) >> 12)
#define TG3_CHIPREV(Rev)            ((Rev) >> 8)

#define ASIC_REV_5700               0x07
#define ASIC_REV_5701               0x00
#define ASIC_REV_5703               0x01
#define ASIC_REV_5704               0x02
#define ASIC_REV_5752               0x06
#define ASIC_REV_5906               0x0C
#define ASIC_REV_USE_PROD_ID_REG    0x0F
#define ASIC_REV_5717               0x5717
#define ASIC_REV_5718               0x5718
#define ASIC_REV_5719               0x5719
#define ASIC_REV_5720               0x5720
#define ASIC_REV_5761               0x5761
#define ASIC_REV_5762               0x5762
#define ASIC_REV_5784               0x5784
#define ASIC_REV_5785               0x5785
#define ASIC_REV_57765              0x57785
#define ASIC_REV_57766              0x57766
#define ASIC_REV_57780              0x57780

#define CHIPREV_5700_AX             0x70
#define CHIPREV_5700_BX             0x71
#define CHIPREV_5700_CX             0x72
#define CHIPREV_5703_AX             0x10
#define CHIPREV_5704_AX             0x20

#define CHIPREV_ID_5703_A2          0x1002
#define CHIPREV_ID_5704_A0          0x2000
#define CHIPREV_ID_5704_A1          0x2001
#define CHIPREV_ID_5704_B0          0x2100
#define CHIPREV_ID_5750_A0          0x4000
#define CHIPREV_ID_5752_A0_HW       0x5000
#define CHIPREV_ID_5752_A0          0x6000
#define CHIPREV_ID_5705_A0          0x3000
#define CHIPREV_ID_5755_A0          0xA000
#define CHIPREV_ID_5719_A0          0x05719000
#define CHIPREV_ID_5719_A1          0x05719001
#define CHIPREV_ID_5720_A0          0x05720000
#define CHIPREV_ID_57765_A0         0x57785000
#define CHIPREV_ID_57765_B0         0x57785100
#define CHIPREV_ID_5784_A0          0x05784000

#define TG3_DEV_5717                0x1655
#define TG3_DEV_5719                0x1657
#define TG3_DEV_5720                0x165F
#define TG3_DEV_57766               0x1686
#define TG3_DEV_57787               0x1641

/* PHY ************************************************************************/

#define MII_BMCR                    0x00
#define MII_BMSR                    0x01
#define MII_PHYSID1                 0x02
#define MII_PHYSID2                 0x03
#define MII_ADVERTISE               0x04
#define MII_LPA                     0x05
#define MII_CTRL1000                0x09
#define MII_MMD_CTRL                0x0D
#define MII_MMD_DATA                0x0E
#define MII_TG3_EXT_CTRL            0x10
#define MII_TG3_PCS_STAT            0x16
#define MII_TG3_DSP_RW_PORT         0x15
#define MII_TG3_DSP_CONTROL         0x16
#define MII_TG3_DSP_ADDRESS         0x17
#define MII_TG3_AUX_CTRL            0x18
#define MII_TG3_AUX_STAT            0x19
#define MII_TG3_ISTAT               0x1A
#define MII_TG3_IMASK               0x1B
#define MII_TG3_MISC_SHDW           0x1C

#define BMCR_RESET                  0x8000
#define BMCR_ANENABLE_RESTART       0x1200
#define BMCR_ANENABLE               0x1000
#define BMCR_LOOPBACK_1000_FULL     0x4140
#define BMCR_SPEED1000_FULL         0x0140
#define BMCR_FULLDPLX               0x0100
#define BMCR_SPEED100               0x2000
#define BMCR_SPEED1000              0x0040
#define BMCR_LOOPBACK               0x4000
#define BMSR_LSTATUS                0x0004
#define ADVERTISE_ALL_10_100        0x01E1
#define ADVERTISE_ALL_MASK          0x01E0
#define ADVERTISE_PAUSE_CAP         0x0400
#define ADVERTISE_PAUSE_ASYM        0x0800
#define ADVERTISE_PAUSE_MASK        0x0C00
#define ADVERTISE_1000_ALL          0x0300
#define ADVERTISE_1000_MASTER       0x1800
#define CTRL1000_AS_MASTER          0x1800
#define EXT_CTRL_LNK3_LED_MODE      0x0002
#define EXT_CTRL_TBI                0x3000

#define AUX_STAT_SPDMASK            0x0700
#define AUX_STAT_10HALF             0x0100
#define AUX_STAT_10FULL             0x0200
#define AUX_STAT_100HALF            0x0300
#define AUX_STAT_100_4              0x0400
#define AUX_STAT_100FULL            0x0500
#define AUX_STAT_1000HALF           0x0600
#define AUX_STAT_1000FULL           0x0700
#define AUX_STAT_ANY_ACTIVITY       0xE0B8

#define AUXCTL_SHDWSEL_AUXCTL       0x0000
#define AUXCTL_SMDSP_ENABLE         0x0C00
#define AUXCTL_SMDSP_DISABLE        0x0400
#define AUXCTL_TX_6DB               0x0C20
#define AUXCTL_MISC_READ            0x7007
#define AUXCTL_MISC_WIRESPD         0x0010
#define AUXCTL_MISC_WREN            0x8000
#define AUXCTL_ACTL_TX_6DB          0x0400
#define AUXCTL_PHY_LOOPBACK         0x0002
#define TG3_PCS_SIGNAL_DETECT       0x0040
#define MISC_SHDW_SCR5_READ         0x7C00
#define MISC_SHDW_APD_SEL           0x0040
#define MISC_SHDW_CABLE_ENERGY      0x0030
#define MISC_SHDW_LINK_ENERGY       0x0020
#define MISC_SHDW_5701_DSP          0x8D68
#define MISC_SHDW_57780_AUTO_MDIX   0x941F

#define DSP_TAP1_STEP               0x0200
#define DSP_TAP_PORT_SHIFT          13
#define DSP_CONTROL_LOAD            0x0002
#define DSP_CONTROL_START           0x0202
#define DSP_CONTROL_READ            0x0082
#define DSP_CONTROL_READ_RESULT     0x0802
#define DSP_CONTROL_BUSY            0x1000
#define DSP_TEST_PORT_SELECT        0x8005
#define DSP_TEST_PORT_ENABLE        0x0800
#define DSP_TEST_PORT_RESTORE       0x8200
#define DSP_RECOVER_ADDR            0x000B
#define DSP_RECOVER_STEP1           0x4001
#define DSP_RECOVER_STEP2           0x4005
#define DSP_EEE_CTRL                0x001A
#define DSP_TAP26                   0x001A
#define DSP_EXP8                    0x0F08
#define DSP_EXP8_REJ2MHZ            0x0201
#define DSP_EXP96                   0x0F96
#define DSP_EXP97                   0x0F97
#define DSP_EXP75                   0x0F75
#define DSP_CH34TP2                 0x4022
#define DSP_CH34TP2_HIBW01          0x01FF
#define DSP_APD_5785_SEL            0x0FF0
#define DSP_APD_5785_CTRL           0x0FFF
#define DSP_APD_5785_TIMER          0x0021

#define MDIO_MMD_AN                 0x0007
#define MDIO_MMD_AN_DATA            0x4007
#define MDIO_AN_EEE_ADV             0x003C
#define MDIO_AN_EEE_ADV_100_1000    0x0006
#define MDIO_AN_EEE_LPABLE          0x803E

/* PHY identifiers as this module packs them */
#define TG3_PHY_ID_MASK             0xFFFFFFF0
#define TG3_PHY_ID_BCM5400          0x60008040
#define TG3_PHY_ID_BCM5401          0x60008050
#define TG3_PHY_ID_BCM5411          0x60008070
#define TG3_PHY_ID_BCM5701          0x60008110
#define TG3_PHY_ID_BCM8002          0x60010140
#define TG3_PHY_ID_BCMAC131         0xBC050C70
#define TG3_PHY_ID_BCM50610         0xBC050D60
#define TG3_PHY_ID_BCM50610M        0xBC050D70
#define TG3_PHY_ID_BCM5785_GPHY     0x5C0D8A60
#define TG3_PHY_ID_BCM57780_GPHY    0x5C0D8920
#define TG3_PHY_ID_BCM50612         0xBC050CA0

/* Shared definitions *********************************************************/

#define TG3_STD_RING_SIZE           512
#define TG3_SEND_RING_SIZE          512
#define TG3_RET_RING_SIZE           1024
#define TG3_RET_RING_SIZE_5705      512
#define TG3_STATUS_BLOCK_SIZE       128
#define TG3_STATS_BLOCK_SIZE        2048
#define TG3_RX_BUFFER_SIZE          1536
#define TG3_MTU                     1514
#define TG3_COALESCE_BUFFER         64
#define TG3_COALESCE_EXTRA_5700BX   544
#define TG3_PACKET_SIZE             832
#define TG3_RX_PACKETS              192
#define TG3_TX_PACKETS              16
#define TG3_QUEUE_RX_SLOTS          801
#define TG3_QUEUE_TX_SLOTS          601
#define TG3_ALLOC_ALIGN             64

#define RXD_FLAG_END                0x0004
#define RXD_FLAG_VLAN               0x0040
#define RXD_FLAG_TCPUDP_CSUM        0x1000
#define RXD_FLAG_IP_CSUM            0x2000
#define RXD_FLAG_IS_TCP             0x4000
#define RXD_ERR_ODD_NIBBLE          0x0010
#define TXD_FLAG_END                0x0004
#define TXD_FLAG_VLAN               0x0040
#define TXD_FLAG_COAL_NOW           0x8000
#define TG3_MIN_FRAME_5700          60

#define SD_STATUS_UPDATED           0x00000001
#define SD_STATUS_LINK_CHG          0x00000002

/* Adapter flags gathered from the shared memory config */
#define TG3_FLAG_ASF                0x0001
#define TG3_FLAG_ASF_NEW_HANDSHAKE  0x0002
#define TG3_FLAG_VLAN_STRIP         0x0004
#define TG3_FLAG_APE                0x0008
#define TG3_FLAG_EEE                0x0010
#define TG3_FLAG_FIBER              0x0020
#define TG3_FLAG_CAPACITIVE         0x0040
#define TG3_FLAG_EEE_ACTIVE         0x0080
#define TG3_FLAG_APE_PHY_LOCK       0x0100
#define TG3_FLAG_PHY_FAST           0x0200

/* Receive mask bits */
#define TG3_RX_MASK_UNICAST         0x00000001
#define TG3_RX_MASK_MULTICAST       0x00000002
#define TG3_RX_MASK_ALL_MULTICAST   0x00000004
#define TG3_RX_MASK_BROADCAST       0x00000008
#define TG3_RX_MASK_FLOW_RECEIVE    0x00000010
#define TG3_RX_MASK_PROMISCUOUS     0x00010000
#define TG3_RX_MASK_DEFAULT         0x0000000B

/* Link states and speeds as the PHY code keeps them */
#define TG3_LINK_UP                 4
#define TG3_LINK_DOWN               5
#define TG3_LINK_RETRY              6

#define TG3_SPEED_NONE              0
#define TG3_SPEED_10                1
#define TG3_SPEED_100               2
#define TG3_SPEED_1000              3
#define TG3_DUPLEX_HALF             1
#define TG3_DUPLEX_FULL             2

#define TG3_FLOW_AUTO               0x80000000
#define TG3_FLOW_RECEIVE            0x00000001
#define TG3_FLOW_TRANSMIT           0x00000002

#define TG3_NVRAM_TYPE_EEPROM       0
#define TG3_NVRAM_TYPE_SELFBOOT     1
#define TG3_NVRAM_TYPE_SELFBOOT_HW  2
#define TG3_NVRAM_TYPE_NONE         15
#define TG3_NVRAM_MAGIC             0x669955AA
#define TG3_NVRAM_SELFBOOT_MASK     0xFF000000
#define TG3_NVRAM_SELFBOOT_FORMAT1  0xA5000000

#define TG3_NVRAM_MODE_FLASH        0
#define TG3_NVRAM_MODE_EEPROM       1
#define TG3_NVRAM_MODE_UNBUFFERED   2
#define TG3_NVRAM_PAGE_ATMEL        264
#define TG3_NVRAM_PAGE_DEFAULT      256
#define TG3_NVRAM_PAGE_EEPROM       4

/* Hardware structures ********************************************************/

typedef struct _TG3_STATUS_BLOCK
{
    ULONG Status;
    ULONG Tag;
    USHORT RxJumboConsumer;
    USHORT RxStdConsumer;
    USHORT RxMiniConsumer;
    USHORT Reserved;
    struct
    {
        USHORT RxProducer;
        USHORT TxConsumer;
    } Index[16];
} TG3_STATUS_BLOCK, *PTG3_STATUS_BLOCK;

typedef struct _TG3_RX_BD
{
    ULONG AddressHigh;
    ULONG AddressLow;
    USHORT Length;
    USHORT Index;
    USHORT Flags;
    USHORT Type;
    USHORT TcpUdpChecksum;
    USHORT IpChecksum;
    USHORT VlanTag;
    USHORT ErrorFlags;
    ULONG Reserved;
    ULONG Opaque;
} TG3_RX_BD, *PTG3_RX_BD;

typedef struct _TG3_TX_BD
{
    ULONG AddressHigh;
    ULONG AddressLow;
    ULONG LengthFlags;
    ULONG VlanTag;
} TG3_TX_BD, *PTG3_TX_BD;

C_ASSERT(sizeof(TG3_RX_BD) == 32);
C_ASSERT(sizeof(TG3_TX_BD) == 16);

/* Software structures ********************************************************/

/* Sized like the Windows packet descriptors, so ring cookies match */
typedef union _TG3_PACKET
{
    struct
    {
        ULONG Status;
        ULONG Length;
        USHORT Flags;
        USHORT VlanTag;
        ULONG FragmentCount;
        BOOLEAN StdRing;
        ULONG BufferSize;
        PUCHAR Buffer;
        PHYSICAL_ADDRESS BufferPhysical;
        ULONG FragmentLength;
        PVOID Frame;
        PHYSICAL_ADDRESS FramePhysical;
        USHORT TcpUdpChecksum;
        USHORT IpChecksum;
    };
    UCHAR Raw[TG3_PACKET_SIZE];
} TG3_PACKET, *PTG3_PACKET;

C_ASSERT(sizeof(TG3_PACKET) == TG3_PACKET_SIZE);

typedef struct _TG3_QUEUE
{
    ULONG Head;
    ULONG Count;
    ULONG Slots;
    PTG3_PACKET Entry[TG3_QUEUE_RX_SLOTS];
} TG3_QUEUE, *PTG3_QUEUE;

typedef struct _TG3_ADAPTER
{
    /* Identity */
    USHORT VendorId;
    USHORT DeviceId;
    USHORT SubsystemVendorId;
    USHORT SubsystemId;
    ULONG ChipRevId;
    ULONG CacheLineReg;
    ULONG PciCommand;
    ULONG PciXCommand;
    UCHAR BondId;
    UCHAR FunctionNumber;
    BOOLEAN PciX;
    BOOLEAN IndirectWrites;
    BOOLEAN Gigabit;
    BOOLEAN PcieClass;
    BOOLEAN SerdesPreemphasis;
    BOOLEAN RdmaWorkaround;
    USHORT Flags;
    UCHAR NvramType;
    UCHAR NvramMode;
    BOOLEAN NvramProtected;
    ULONG NvramPageSize;
    ULONG NvramSize;
    ULONG OtpValue;
    UCHAR StationAddress[6];
    UCHAR PermanentAddress[6];

    /* Configuration the bring up picks */
    ULONG MiscHostCtrl;
    ULONG GrcLocalCtrl;
    ULONG MacMode;
    ULONG RxMode;
    ULONG TxMode;
    ULONG MiMode;
    ULONG DmaRwCtrl;
    ULONG OneDmaAtOnce;
    ULONG SplitMode;
    ULONG SplitMaxRead;
    ULONG MbufBase;
    ULONG MbufSize;
    ULONG WireSpeed;
    ULONG HostCoalMode;
    BOOLEAN DelayPciGrant;
    BOOLEAN SharedConfig100;
    BOOLEAN TaggedStatus;
    BOOLEAN LinkPollingOff;
    BOOLEAN InterruptsMasked;
    BOOLEAN AdapterReady;
    BOOLEAN RefillOnReset;
    USHORT RetRingSize;
    ULONG TxPacketCount;
    ULONG RxPacketCount;
    ULONG CoalesceBufferSize;
    ULONG ReceiveMask;

    /* PHY state */
    ULONG PhyAddress;
    ULONG PhyId;
    ULONG PhyIntMode;
    ULONG LinkChangeMode;
    ULONG LedMode;
    BOOLEAN RenegotiatePending;
    BOOLEAN ResetPhyOnInit;
    ULONG MediaType;
    ULONG LineSpeed;
    ULONG OldLineSpeed;
    ULONG Duplex;
    ULONG LinkStatus;
    ULONG FlowCapability;
    ULONG FlowControl;

    /* Rings */
    PTG3_STATUS_BLOCK StatusBlock;
    PHYSICAL_ADDRESS StatusBlockPhysical;
    PVOID StatsBlock;
    PHYSICAL_ADDRESS StatsBlockPhysical;
    PTG3_RX_BD StdRing;
    PHYSICAL_ADDRESS StdRingPhysical;
    ULONG StdProducer;
    ULONG StdPosted;
    PTG3_RX_BD RetRing;
    PHYSICAL_ADDRESS RetRingPhysical;
    ULONG RetConsumer;
    PTG3_TX_BD SendRing;
    PHYSICAL_ADDRESS SendRingPhysical;
    ULONG SendProducer;
    ULONG SendConsumer;
    ULONG SendFreeBds;
    PUCHAR PacketBase;

    TG3_QUEUE RxFree;
    TG3_QUEUE RxReceived;
    TG3_QUEUE TxFree;
    TG3_QUEUE TxPending;
    TG3_QUEUE TxActive;
    TG3_QUEUE TxDone;

    /* Memory handed down by the front end */
    PUCHAR Memory;
    PHYSICAL_ADDRESS MemoryPhysical;
    ULONG MemoryLength;
    ULONG MemoryUsed;
    ULONG MemoryRequired;

    /* Command layer state */
    UCHAR State;
    BOOLEAN CableDetect;
    ULONG TxQueued;
    ULONG TxCompleted;
} TG3_ADAPTER, *PTG3_ADAPTER;

#define TG3_STATE_STOPPED           0
#define TG3_STATE_STARTED           1
#define TG3_STATE_INITIALIZED       2

extern TG3_ADAPTER Tg3Adapter;

/* tg3hw.c */
ULONG NTAPI Tg3Read(_In_ PTG3_ADAPTER Adapter, _In_ ULONG Register);
VOID NTAPI Tg3Write(_In_ PTG3_ADAPTER Adapter, _In_ ULONG Register, _In_ ULONG Value);
ULONG NTAPI Tg3ReadIndirect(_In_ ULONG Register);
VOID NTAPI Tg3WriteIndirect(_In_ ULONG Register, _In_ ULONG Value);
ULONG NTAPI Tg3ReadSram(_In_ ULONG Offset);
VOID NTAPI Tg3WriteSram(_In_ ULONG Offset, _In_ ULONG Value);
VOID NTAPI Tg3Delay(_In_ ULONG Microseconds);
BOOLEAN NTAPI Tg3Is5705Class(_In_ PTG3_ADAPTER Adapter);
BOOLEAN NTAPI Tg3Is571xClass(_In_ PTG3_ADAPTER Adapter);
BOOLEAN NTAPI Tg3Is575xClass(_In_ PTG3_ADAPTER Adapter);
BOOLEAN NTAPI Tg3IsPhy6G(_In_ PTG3_ADAPTER Adapter);
BOOLEAN NTAPI Tg3IsSawtooth(_In_ PTG3_ADAPTER Adapter);
BOOLEAN NTAPI Tg3IsAspen(_In_ PTG3_ADAPTER Adapter);
BOOLEAN NTAPI Tg3IsLogan(_In_ PTG3_ADAPTER Adapter);
BOOLEAN NTAPI Tg3IsSupportedId(_In_ ULONG VendorDevice);
BOOLEAN NTAPI Tg3IsEarlyChip(_In_ PTG3_ADAPTER Adapter);
VOID NTAPI Tg3SetLocalCtrl(_In_ PTG3_ADAPTER Adapter, _In_ ULONG Value);

/* tg3nvram.c */
VOID NTAPI Tg3NvramInit(_In_ PTG3_ADAPTER Adapter);
ULONG NTAPI Tg3NvramRead(_In_ PTG3_ADAPTER Adapter, _In_ ULONG Offset);
VOID NTAPI Tg3NvramAcquireLock(_In_ PTG3_ADAPTER Adapter);
VOID NTAPI Tg3ReadOtp(_In_ PTG3_ADAPTER Adapter);
VOID NTAPI Tg3ApeInitSharedMemory(_In_ PTG3_ADAPTER Adapter);
BOOLEAN NTAPI Tg3ApeFirmwareNotReady(_In_ PTG3_ADAPTER Adapter);
VOID NTAPI Tg3ApeInitLocks(_In_ PTG3_ADAPTER Adapter);
BOOLEAN NTAPI Tg3ApeLock(_In_ PTG3_ADAPTER Adapter, _In_ USHORT Lock);
VOID NTAPI Tg3ApeUnlock(_In_ PTG3_ADAPTER Adapter, _In_ USHORT Lock);
VOID NTAPI Tg3ApeDriverState(_In_ PTG3_ADAPTER Adapter, _In_ ULONG State);
VOID NTAPI Tg3AsfSendMailbox(_In_ PTG3_ADAPTER Adapter, _In_ ULONG Command);

/* tg3phy.c */
VOID NTAPI Tg3ReadPhy(_In_ PTG3_ADAPTER Adapter, _In_ UCHAR Register, _Out_ PULONG Value);
VOID NTAPI Tg3WritePhy(_In_ PTG3_ADAPTER Adapter, _In_ UCHAR Register, _In_ USHORT Value);
BOOLEAN NTAPI Tg3ResetPhy(_In_ PTG3_ADAPTER Adapter, _In_ BOOLEAN Reset);
VOID NTAPI Tg3PhyWorkarounds(_In_ PTG3_ADAPTER Adapter);
VOID NTAPI Tg3SetupPhy(_In_ PTG3_ADAPTER Adapter);
BOOLEAN NTAPI Tg3PhyLinkPresent(_In_ PTG3_ADAPTER Adapter);
VOID NTAPI Tg3WaitForLink(_In_ PTG3_ADAPTER Adapter);
BOOLEAN NTAPI Tg3RestartAutoNegCheck(_In_ PTG3_ADAPTER Adapter);
BOOLEAN NTAPI Tg3PhyCableAttached(_In_ PTG3_ADAPTER Adapter);
ULONG NTAPI Tg3PauseAdvertisement(_In_ PTG3_ADAPTER Adapter);

/* tg3fiber.c */
VOID NTAPI Tg3SetupFiberPhy(_In_ PTG3_ADAPTER Adapter);
VOID NTAPI Tg3SetupExternalPhy(_In_ PTG3_ADAPTER Adapter);

/* tg3nic.c */
BOOLEAN NTAPI Tg3GetAdapterInfo(_In_ PTG3_ADAPTER Adapter, _In_ BOOLEAN Probe);
BOOLEAN NTAPI Tg3InitializeAdapter(_In_ PTG3_ADAPTER Adapter);
VOID NTAPI Tg3EnableInterrupts(_In_ PTG3_ADAPTER Adapter);
VOID NTAPI Tg3Halt(_In_ PTG3_ADAPTER Adapter);
VOID NTAPI Tg3SetReceiveMask(_In_ PTG3_ADAPTER Adapter, _In_ ULONG Mask);
VOID NTAPI Tg3SetMacAddress(_In_ PTG3_ADAPTER Adapter, _In_reads_(6) PUCHAR Address);
VOID NTAPI Tg3ServiceInterrupts(_In_ PTG3_ADAPTER Adapter);
VOID NTAPI Tg3PostRxBuffers(_In_ PTG3_ADAPTER Adapter);
VOID NTAPI Tg3QueueSend(_In_ PTG3_ADAPTER Adapter, _In_ PTG3_PACKET Packet);
ULONG NTAPI Tg3MemoryRequired(_In_ PTG3_ADAPTER Adapter);
VOID NTAPI Tg3DefaultConfig(_In_ PTG3_ADAPTER Adapter);
VOID NTAPI Tg3SetFlowControl(_In_ PTG3_ADAPTER Adapter, _In_ ULONG LocalAdvertise, _In_ ULONG RemoteAdvertise);

/* Queue helpers */
VOID NTAPI Tg3QueueInit(_Out_ PTG3_QUEUE Queue, _In_ ULONG Slots);
BOOLEAN NTAPI Tg3QueuePush(_Inout_ PTG3_QUEUE Queue, _In_ PTG3_PACKET Packet);
PTG3_PACKET NTAPI Tg3QueuePop(_Inout_ PTG3_QUEUE Queue);
PTG3_PACKET NTAPI Tg3QueuePeek(_In_ PTG3_QUEUE Queue);
