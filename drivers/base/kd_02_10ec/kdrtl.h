/*
 * PROJECT:     ReactOS Realtek KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Global header for kd_02_10ec
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <ntifs.h>
#include <arc/arc.h>
#include <kdnetshareddata.h>
#include <kdnetextensibility.h>

#define RTL_ARRAY_COUNT(a)          (sizeof(a) / sizeof((a)[0]))

#define REALTEK_VENDOR_ID           0x10EC

/* MAC registers, names follow the Linux r8169 driver */
#define MAC0                        0x00
#define MAR0                        0x08
#define TxDescStartAddrLow          0x20
#define TxDescStartAddrHigh         0x24
#define ChipCmd                     0x37
#define TxPoll                      0x38
#define IntrMask_8125               0x38
#define IntrMask                    0x3C
#define IntrStatus_8125             0x3C
#define IntrStatus                  0x3E
#define TxConfig                    0x40
#define RxConfig                    0x44
#define Cfg9346                     0x50
#define Config0                     0x51
#define Config2                     0x53
#define Config3                     0x54
#define Config5                     0x56
#define TimeIntr                    0x58
#define PHYAR                       0x60
#define CSIDR                       0x64
#define CSIAR                       0x68
#define PHYstatus                   0x6C
#define ERIDR                       0x70
#define ERIAR                       0x74
#define OCP_SLOW_KICK               0x7C
#define EPHYAR                      0x80
#define LED_CTRL                    0x82
#define TxPoll_8125                 0x90
#define OCPDR                       0xB0
#define OCPAR                       0xB4
#define GPHY_OCP                    0xB8
#define MISC_1                      0xD0
#define DBG_REG                     0xD1
#define CONFIG_D2                   0xD2
#define CONFIG_D3                   0xD3
#define RxMaxSize                   0xDA
#define EFUSEAR                     0xDC
#define CPlusCmd                    0xE0
#define RxDescAddrLow               0xE4
#define RxDescAddrHigh              0xE8
#define MaxTxPacketSize             0xEC
#define CONFIG_EF                   0xEF
#define MISC                        0xF0
#define CONFIG_F1                   0xF1
#define CONFIG_F2                   0xF2
#define CONFIG_F3                   0xF3
#define CONFIG_F4                   0xF4
#define CONFIG_F5                   0xF5
#define PHY_IO_AR                   0xF8
#define DASH_RX_CTRL                0xF8
#define DASH_TX_CTRL                0xF9
#define DASH_IB_CTRL                0xFB
#define SDS_CMD                     0x2348
#define SDS_ADDR                    0x234A
#define SDS_DATA_IN                 0x234C
#define SDS_DATA_OUT                0x234E
#define SDS_CTRL_A                  0x233E
#define SDS_RESET                   0x2350
#define SDS_LINK                    0x233A
#define LTR_CTRL_8125               0x4500
#define PCI_CTRL_8125               0x4800
#define PHY_CTRL_8126               0x6048

#define CmdReset                    0x10
#define CmdRxEnb                    0x08
#define CmdTxEnb                    0x04
#define Cfg9346_Unlock              0xC0
#define TxCmdPoll                   0x40

#define RxOK                        0x0001
#define RxErr                       0x0002
#define TxOK                        0x0004
#define TxErr                       0x0008
#define RxOverflow                  0x0010
#define RxFIFOOver                  0x0040

#define LinkStatus                  0x02
#define FullDup                     0x01
#define _10bps                      0x04
#define _100bps                     0x08
#define _1000bpsF                   0x10
#define _500bps                     0x80000
#define _2500bpsF                   0x400
#define _2500bpsL                   0x800
#define _5000bpsF                   0x1000
#define _10000bpsF                  0x4000

/* MII registers */
#define MII_BMCR                    0x00
#define MII_BMSR                    0x01
#define MII_ADVERTISE               0x04
#define MII_EXPANSION               0x06
#define MII_CTRL1000                0x09
#define MII_PAGE                    0x1F
#define BMCR_RESET                  0x8000
#define BMCR_ANENABLE               0x1000
#define BMCR_ANRESTART              0x0200
#define BMCR_PDOWN                  0x0800
#define BMSR_ANEGCOMPLETE           0x0020

/* PHY OCP registers on parts with a GPHY OCP window */
#define OCP_PHY_BASE                0xA400
#define OCP_PHY_STATE               0xA420
#define OCP_PHY_ALDPS               0xA430
#define OCP_PHY_INDEX               0xA436
#define OCP_PHY_DATA                0xA438
#define OCP_PHY_ADV_2500            0xA5D4
#define OCP_PHY_PATCH_CTRL          0xB820
#define OCP_PHY_PATCH_STATE         0xB800
#define OCP_PHY_PATCH_KEY           0xB82E
#define PHY_STATE_LAN_ON            3

/* Descriptors */
#define DescOwn                     0x80000000
#define RingEnd                     0x40000000
#define FirstFrag                   0x20000000
#define LastFrag                    0x10000000
#define RX_LENGTH_MASK              0x3FFF

#define RTL_TX_COUNT                128
#define RTL_RX_COUNT                256
#define RTL_BUFFER_SIZE             2048
#define RTL_RX_BUFFER_LENGTH        RTL_BUFFER_SIZE
#define RTL_RX_MAX_SIZE             1523
#define RTL_DESC_STRIDE             16

#define RTL_CHIP_COUNT              88

/* Polling budgets of the hardware handshakes, in iterations */
#define RTL_CMD_POLLS               20000
#define RTL_PHY_OCP_POLLS           100

typedef struct _RTL_DESC
{
    ULONG Opts1;
    ULONG Opts2;
    ULONG64 Address;
} RTL_DESC, *PRTL_DESC;

/**
 * @brief Per chip constants, indexed by chip version.
 *
 * Each member selects which variant of a configuration step the chip takes,
 * zero meaning the step does not apply.
 */
typedef struct _RTL_CHIP_PROFILE
{
    UCHAR IsPciExpress;
    UCHAR WakeCleanup;
    UCHAR WakeCleanupMode;
    UCHAR ClearMiscF2Bit3;
    UCHAR EfuseType;
    UCHAR ClockRequestMode;
    UCHAR AspmMode;
    UCHAR PhyOverOcp;
    UCHAR PhyC41Fix;
    UCHAR Eri1D0Mode;
    UCHAR EeeDisableMode;
    UCHAR PowerSaveMode;
    UCHAR LtrMode;
    UCHAR ClearD3Bit7;
    UCHAR Eri0B8Mode;
    UCHAR EriBeBit0;
    UCHAR ClearD0Bit7;
    UCHAR F4F2Mode;
    UCHAR D0F2Bit6Mode;
    UCHAR Legacy8169;
    UCHAR OobHandshake;
    UCHAR CsiFunction;
    UCHAR EriNeedsUnlock;
    UCHAR PatchAroundPowerSave;
    UCHAR MirrorMacAddress;
    UCHAR McuVersionSource;
    UCHAR LedRuntimeMode;
    UCHAR PhyA42Mode;
    UCHAR PhyStateMode;
    UCHAR McuE63EReset;
    UCHAR PhyBcdMode;
    UCHAR ClearConfig3Bit1;
    UCHAR SetMaxTxSize;
    UCHAR InterruptMode;
    UCHAR WidePhyStatus;
    UCHAR TxPollMode;
    UCHAR CableDetect;
    UCHAR CsiConfigSpace;
    UCHAR HasPhyPatch;
    UCHAR DashOcpMode;
    UCHAR DashType;
    UCHAR OcpSlowAccess;
    USHORT AspmConfigOffset;
    USHORT PhyPatchVersion;
    ULONG MaxLinkSpeed;
} RTL_CHIP_PROFILE, *PRTL_CHIP_PROFILE;

/* One configuration step, walked by RtlRunSteps */
typedef struct _RTL_STEP
{
    UCHAR Op;
    UCHAR Reg;
    USHORT Addr;
    USHORT Mask;
    USHORT Value;
} RTL_STEP, *PRTL_STEP;

enum
{
    RTL_STEP_END = 0,
    RTL_STEP_PHY_WRITE,
    RTL_STEP_PHY_UPDATE,
    RTL_STEP_PHY_READ,
    RTL_STEP_PHY_WRITE_SAVED,
    RTL_STEP_PHY_WRITE_TUNE,
    RTL_STEP_OCP_WRITE,
    RTL_STEP_OCP_UPDATE,
    RTL_STEP_OCP_READ,
    RTL_STEP_EPHY_WRITE,
    RTL_STEP_EPHY_UPDATE,
    RTL_STEP_EPHY_READ,
    RTL_STEP_MCU_UPDATE,
    RTL_STEP_PHY_IO_WRITE,
    RTL_STEP_MMIO_READ8,
    RTL_STEP_MMIO_READ32,
    RTL_STEP_MMIO_WRITE16,
    RTL_STEP_MMIO_UPDATE8,
    RTL_STEP_EFUSE_READ,
    RTL_STEP_STALL,
    RTL_STEP_STALL_PAIRS,
    RTL_STEP_WAIT_PHY_EQ,
    RTL_STEP_WAIT_PHY_NE,
    RTL_STEP_PATCH_REQUEST,
    RTL_STEP_PATCH_RELEASE,
    RTL_STEP_PATCH_KEY,
    RTL_STEP_PATCH_UNKEY,
    RTL_STEP_TGPHY_ACK,
    RTL_STEP_HOOK,
    RTL_STEP_FIRMWARE,
    RTL_STEP_IF_EQ,
    RTL_STEP_IF_NE,
    RTL_STEP_SKIP
};

/* Condition sources of RTL_STEP_IF_EQ and RTL_STEP_IF_NE */
#define RTL_STEP_SOURCE_SAVED       0
#define RTL_STEP_SOURCE_SAVED_HIGH  1
#define RTL_STEP_SOURCE_FLAGS       2

#define RTL_STEP_FLAG_RAM_CODE      0x0001
#define RTL_STEP_FLAG_BOARD_A       0x0002
#define RTL_STEP_FLAG_BOARD_B       0x0004
#define RTL_STEP_FLAG_BOARD_C       0x0008
#define RTL_STEP_FLAG_LATE_REV      0x0010
#define RTL_STEP_FLAG_BOARD_D       0x0020
#define RTL_STEP_FLAG_EFUSE_TUNE    0x0040
#define RTL_STEP_FLAG_TUNE_A        0x0080
#define RTL_STEP_FLAG_TUNE_B        0x0100
#define RTL_STEP_FLAG_DASH_13       0x0200

/* Row helpers for the step tables, the update forms take a keep mask then the bits to set */
#define PW(r, v)        { RTL_STEP_PHY_WRITE, r, 0, 0, v }
#define PU(r, m, v)     { RTL_STEP_PHY_UPDATE, r, 0, m, v }
#define PR(r)           { RTL_STEP_PHY_READ, r, 0, 0, 0 }
#define PWS(r, m, v)    { RTL_STEP_PHY_WRITE_SAVED, r, 0, m, v }
#define PWT(r)          { RTL_STEP_PHY_WRITE_TUNE, r, 0, 0, 0 }
#define OW(a, v)        { RTL_STEP_OCP_WRITE, 0, a, 0, v }
#define OU(a, m, v)     { RTL_STEP_OCP_UPDATE, 0, a, m, v }
#define OR(a)           { RTL_STEP_OCP_READ, 0, a, 0, 0 }
#define EW(r, v)        { RTL_STEP_EPHY_WRITE, r, 0, 0, v }
#define EU(r, m, v)     { RTL_STEP_EPHY_UPDATE, r, 0, m, v }
#define ER(r)           { RTL_STEP_EPHY_READ, r, 0, 0, 0 }
#define MU(a, m, v)     { RTL_STEP_MCU_UPDATE, 0, a, m, v }
#define PIO(r, v)       { RTL_STEP_PHY_IO_WRITE, r, 0, 0, v }
#define MR8(a)          { RTL_STEP_MMIO_READ8, 0, a, 0, 0 }
#define MR32(a)         { RTL_STEP_MMIO_READ32, 0, a, 0, 0 }
#define MW16(a, v)      { RTL_STEP_MMIO_WRITE16, 0, a, 0, v }
#define MU8(a, m, v)    { RTL_STEP_MMIO_UPDATE8, 0, a, m, v }
#define FR(a)           { RTL_STEP_EFUSE_READ, 0, a, 0, 0 }
#define ST(h, l)        { RTL_STEP_STALL, 0, 0, h, l }
#define STP(n)          { RTL_STEP_STALL_PAIRS, 0, n, 0, 0 }
#define WEQ(r, n, m, v) { RTL_STEP_WAIT_PHY_EQ, r, n, m, v }
#define WNE(r, n, m, v) { RTL_STEP_WAIT_PHY_NE, r, n, m, v }
#define PREQ            { RTL_STEP_PATCH_REQUEST }
#define PREL            { RTL_STEP_PATCH_RELEASE }
#define PKEY            { RTL_STEP_PATCH_KEY }
#define PUNKEY          { RTL_STEP_PATCH_UNKEY }
#define TGACK           { RTL_STEP_TGPHY_ACK }
#define HOOK(n)         { RTL_STEP_HOOK, n }
#define FW(i)           { RTL_STEP_FIRMWARE, 0, i }
#define IFEQ(s, n, m, v) { RTL_STEP_IF_EQ, s, n, m, v }
#define IFNE(s, n, m, v) { RTL_STEP_IF_NE, s, n, m, v }
#define SKIP(n)         { RTL_STEP_SKIP, 0, n }
#define END             { RTL_STEP_END }

/* Firmware lists the 8125D second revision loads directly */
#define RTL_FIRMWARE_8125D_2A       16
#define RTL_FIRMWARE_8125D_2B       17

typedef struct _RTL_FIRMWARE
{
    const USHORT *Words;
    ULONG Count;
} RTL_FIRMWARE;

/* Driver state, after the rings and buffers in the hardware context */
typedef struct _RTL_ADAPTER
{
    PUCHAR Mmio;
    ULONG Chip;
    ULONG LinkUp;
    ULONG RxIndex;
    ULONG TxIndex;
    ULONG HalfDuplex;
    ULONG FullDuplex;
    PKDNET_SHARED_DATA KdNet;
    const RTL_CHIP_PROFILE *Profile;
    ULONG Subsystem;
    ULONG MaxLinkSpeed;
    ULONG DashVersion;
    ULONG SdsMode;
    ULONG PhyWriteMask;
    ULONG StepValue;
    USHORT StepFlags;
    USHORT PhyPage;
    USHORT McuVersion;
    USHORT McuRevision;
    USHORT EfuseTuneValue;
    USHORT PhyPatchVersion;
    USHORT LoadedPatchVersion;
    UCHAR UnknownChip;
    UCHAR LateRevision;
    UCHAR BoardQuirkA;
    UCHAR BoardQuirkB;
    UCHAR BoardQuirkC;
    UCHAR GigabyteBoard;
    UCHAR PatchAroundOob;
    UCHAR McuSubRevision;
    UCHAR DashOcpMode;
    UCHAR DashType;
    UCHAR OcpSlowAccess;
    UCHAR DashEnabled;
    UCHAR DashOcpAllowed;
    UCHAR EfuseTune;
    UCHAR TuneA;
    UCHAR TuneB;
    UCHAR AdvertiseFix;
    UCHAR SgmiiMode;
    UCHAR PhyPatchLoaded;
} RTL_ADAPTER, *PRTL_ADAPTER;

/* Hardware context layout, sized like the Windows module */
typedef struct _RTL_CONTEXT
{
    RTL_DESC TxDesc[RTL_TX_COUNT];
    UCHAR TxDescPad[PAGE_SIZE - RTL_TX_COUNT * sizeof(RTL_DESC)];
    RTL_DESC RxDesc[RTL_RX_COUNT];
    UCHAR TxBuffer[RTL_TX_COUNT][RTL_BUFFER_SIZE];
    UCHAR RxBuffer[RTL_RX_COUNT][RTL_BUFFER_SIZE];
    RTL_ADAPTER Adapter;
    UCHAR AdapterPad[0xD0 - sizeof(RTL_ADAPTER)];
} RTL_CONTEXT, *PRTL_CONTEXT;

C_ASSERT(FIELD_OFFSET(RTL_CONTEXT, RxDesc) == 0x1000);
C_ASSERT(FIELD_OFFSET(RTL_CONTEXT, TxBuffer) == 0x2000);
C_ASSERT(FIELD_OFFSET(RTL_CONTEXT, Adapter) == 0xC2000);

#define RTL_CONTEXT_SIZE            0xC20D0
C_ASSERT(sizeof(RTL_CONTEXT) == RTL_CONTEXT_SIZE);

#define RTL_ADAPTER_FROM(Ctx)       (&((PRTL_CONTEXT)(Ctx))->Adapter)
#define RTL_CONTEXT_FROM(Ad)        CONTAINING_RECORD(Ad, RTL_CONTEXT, Adapter)
#define RTL_CHIP_IN(Ad, Lo, Hi)     ((Ad)->Chip >= (Lo) && (Ad)->Chip <= (Hi))

extern const RTL_CHIP_PROFILE RtlChipProfiles[RTL_CHIP_COUNT];
extern const RTL_STEP *const RtlPhyConfigSteps[RTL_CHIP_COUNT];
extern const RTL_STEP *const RtlEphyConfigSteps[RTL_CHIP_COUNT];
extern const RTL_STEP *const RtlAldpsOffSteps[RTL_CHIP_COUNT];
extern const RTL_FIRMWARE RtlFirmwareTable[];

/* rtlio.c */
UCHAR RtlRead8(_In_ PRTL_ADAPTER Adapter, _In_ ULONG Reg);
USHORT RtlRead16(_In_ PRTL_ADAPTER Adapter, _In_ ULONG Reg);
ULONG RtlRead32(_In_ PRTL_ADAPTER Adapter, _In_ ULONG Reg);
VOID RtlWrite8(_In_ PRTL_ADAPTER Adapter, _In_ ULONG Reg, _In_ UCHAR Value);
VOID RtlWrite16(_In_ PRTL_ADAPTER Adapter, _In_ ULONG Reg, _In_ USHORT Value);
VOID RtlWrite32(_In_ PRTL_ADAPTER Adapter, _In_ ULONG Reg, _In_ ULONG Value);
VOID RtlUnlockConfig(_In_ PRTL_ADAPTER Adapter);
VOID RtlLockConfig(_In_ PRTL_ADAPTER Adapter);
VOID RtlClearConfigBits(_In_ PRTL_ADAPTER Adapter, _In_ ULONG Index, _In_ UCHAR Bits);
ULONG RtlReadPci(_In_ PRTL_ADAPTER Adapter, _Out_writes_bytes_(Length) PVOID Buffer, _In_ ULONG Offset, _In_ ULONG Length);
ULONG RtlWritePci(_In_ PRTL_ADAPTER Adapter, _In_reads_bytes_(Length) PVOID Buffer, _In_ ULONG Offset, _In_ ULONG Length);
ULONG RtlCsiRead(_In_ PRTL_ADAPTER Adapter, _In_ UCHAR Function, _In_ USHORT Addr);
VOID RtlCsiWrite(_In_ PRTL_ADAPTER Adapter, _In_ UCHAR Function, _In_ USHORT Addr, _In_ ULONG Value);
VOID RtlCsiWriteOwn(_In_ PRTL_ADAPTER Adapter, _In_ USHORT Addr, _In_ ULONG Value);
UCHAR RtlReadConfigByte(_In_ PRTL_ADAPTER Adapter, _In_ USHORT Offset);
VOID RtlWriteConfigByte(_In_ PRTL_ADAPTER Adapter, _In_ USHORT Offset, _In_ UCHAR Value);
ULONG RtlEriRead(_In_ PRTL_ADAPTER Adapter, _In_ ULONG Size, _In_ UCHAR Type, _In_ USHORT Addr, _In_ ULONG Mask);
VOID RtlEriWrite(_In_ PRTL_ADAPTER Adapter, _In_ ULONG Size, _In_ UCHAR Type, _In_ USHORT Addr, _In_ ULONG Value, _In_ ULONG Mask);
ULONG RtlOcpRead(_In_ PRTL_ADAPTER Adapter, _In_ ULONG Size, _In_ USHORT Addr);
VOID RtlOcpWrite(_In_ PRTL_ADAPTER Adapter, _In_ ULONG Size, _In_ USHORT Addr, _In_ ULONG Value);
ULONG RtlDashRead(_In_ PRTL_ADAPTER Adapter, _In_ ULONG Size, _In_ USHORT Addr);
VOID RtlDashWrite(_In_ PRTL_ADAPTER Adapter, _In_ ULONG Size, _In_ USHORT Addr, _In_ ULONG Value);
USHORT RtlMcuRead(_In_ PRTL_ADAPTER Adapter, _In_ USHORT Addr);
VOID RtlMcuWrite(_In_ PRTL_ADAPTER Adapter, _In_ USHORT Addr, _In_ USHORT Value);
VOID RtlMcuUpdate(_In_ PRTL_ADAPTER Adapter, _In_ USHORT Addr, _In_ USHORT Clear, _In_ USHORT Set);
USHORT RtlPhyOcpRead(_In_ PRTL_ADAPTER Adapter, _In_ USHORT Addr);
VOID RtlPhyOcpWrite(_In_ PRTL_ADAPTER Adapter, _In_ USHORT Addr, _In_ USHORT Value);
VOID RtlPhyOcpUpdate(_In_ PRTL_ADAPTER Adapter, _In_ USHORT Addr, _In_ USHORT Clear, _In_ USHORT Set);
USHORT RtlPhyRead(_In_ PRTL_ADAPTER Adapter, _In_ UCHAR Reg);
VOID RtlPhyWrite(_In_ PRTL_ADAPTER Adapter, _In_ UCHAR Reg, _In_ USHORT Value);
VOID RtlPhyUpdate(_In_ PRTL_ADAPTER Adapter, _In_ UCHAR Reg, _In_ USHORT Clear, _In_ USHORT Set);
USHORT RtlPhyMappedRead(_In_ PRTL_ADAPTER Adapter, _In_ USHORT Page, _In_ UCHAR Reg);
VOID RtlPhyMappedWrite(_In_ PRTL_ADAPTER Adapter, _In_ USHORT Page, _In_ UCHAR Reg, _In_ USHORT Value);
VOID RtlPhyIoWrite(_In_ PRTL_ADAPTER Adapter, _In_ UCHAR Reg, _In_ USHORT Value);
USHORT RtlEphyRead(_In_ PRTL_ADAPTER Adapter, _In_ UCHAR Reg);
NTSTATUS RtlEphyWrite(_In_ PRTL_ADAPTER Adapter, _In_ UCHAR Reg, _In_ USHORT Value);
UCHAR RtlEfuseRead(_In_ PRTL_ADAPTER Adapter, _In_ ULONG Addr);
ULONG RtlGetPhyStatus(_In_ PRTL_ADAPTER Adapter);
ULONG RtlGetInterruptStatus(_In_ PRTL_ADAPTER Adapter);
VOID RtlAckInterrupts(_In_ PRTL_ADAPTER Adapter, _In_ ULONG Value);
VOID RtlDisableInterrupts(_In_ PRTL_ADAPTER Adapter);

/* rtlchip.c */
BOOLEAN RtlChipInList(_In_ PRTL_ADAPTER Adapter, _In_ const UCHAR *List);
NTSTATUS RtlIdentifyChip(_In_ PRTL_ADAPTER Adapter);
VOID RtlLoadChipParameters(_In_ PRTL_ADAPTER Adapter);
VOID RtlPrepareHardware(_In_ PRTL_ADAPTER Adapter);
VOID RtlSetupPciConfig(_In_ PRTL_ADAPTER Adapter);
NTSTATUS RtlPatchHardware(_In_ PRTL_ADAPTER Adapter);
VOID RtlTakeOverFromDash(_In_ PRTL_ADAPTER Adapter, _In_ BOOLEAN Driver);
VOID RtlClearPme(_In_ PRTL_ADAPTER Adapter);
VOID RtlAcquireOobMutex(_In_ PRTL_ADAPTER Adapter);
VOID RtlReleaseOobMutex(_In_ PRTL_ADAPTER Adapter);

/* rtlphy.c */
VOID RtlRunSteps(_In_ PRTL_ADAPTER Adapter, _In_opt_ const RTL_STEP *Steps);
BOOLEAN RtlPhyPatchRequest(_In_ PRTL_ADAPTER Adapter);
BOOLEAN RtlPhyPatchRelease(_In_ PRTL_ADAPTER Adapter);
BOOLEAN RtlCheckPhyPatchVersion(_In_ PRTL_ADAPTER Adapter);
VOID RtlDisableAldps(_In_ PRTL_ADAPTER Adapter);
NTSTATUS RtlInitializePciePhy(_In_ PRTL_ADAPTER Adapter);
NTSTATUS RtlInitializePhy(_In_ PRTL_ADAPTER Adapter);

/* rtlnic.c */
NTSTATUS NTAPI RtlInitializeController(_In_ PKDNET_SHARED_DATA KdNet);
VOID NTAPI RtlShutdownController(_In_ PVOID Context);
NTSTATUS NTAPI RtlGetTxPacket(_In_ PVOID Context, _Out_ PULONG Handle);
NTSTATUS NTAPI RtlSendTxPacket(_In_ PVOID Context, _In_ ULONG Handle, _In_ ULONG Length);
NTSTATUS NTAPI RtlGetRxPacket(_In_ PVOID Context, _Out_ PULONG Handle, _Out_ PVOID *Packet, _Out_ PULONG Length);
VOID NTAPI RtlReleaseRxPacket(_In_ PVOID Context, _In_ ULONG Handle);
PVOID NTAPI RtlGetPacketAddress(_In_ PVOID Context, _In_ ULONG Handle);
ULONG NTAPI RtlGetPacketLength(_In_ PVOID Context, _In_ ULONG Handle);
NTSTATUS RtlResetAdapter(_In_ PRTL_ADAPTER Adapter);
VOID RtlSetMulticast(_In_ PRTL_ADAPTER Adapter, _In_ ULONG Low, _In_ ULONG High);
