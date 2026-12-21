/*
 * PROJECT:     ReactOS ARM64 HAL
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Private HAL definitions
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

/* GIC CPU interface registers */
#define ARM64_ICC_PMR_EL1       ARM64_SYSREG(3, 0, 4, 6, 0)
#define ARM64_ICC_RPR_EL1       ARM64_SYSREG(3, 0, 12, 11, 3)
#define ARM64_ICC_SGI1R_EL1     ARM64_SYSREG(3, 0, 12, 11, 5)
#define ARM64_ICC_IAR1_EL1      ARM64_SYSREG(3, 0, 12, 12, 0)
#define ARM64_ICC_EOIR1_EL1     ARM64_SYSREG(3, 0, 12, 12, 1)
#define ARM64_ICC_BPR1_EL1      ARM64_SYSREG(3, 0, 12, 12, 3)
#define ARM64_ICC_CTLR_EL1      ARM64_SYSREG(3, 0, 12, 12, 4)
#define ARM64_ICC_SRE_EL1       ARM64_SYSREG(3, 0, 12, 12, 5)
#define ARM64_ICC_IGRPEN1_EL1   ARM64_SYSREG(3, 0, 12, 12, 7)

/* Interrupt IDs */
#define GIC_SGI_COUNT           16
#define GIC_PPI_FIRST           16
#define GIC_SPI_FIRST           32
#define GIC_MAX_INTID           1019
#define GIC_SPURIOUS_INTID      1023

/* Default generic timer interrupt when the GTDT is missing */
#define HALP_VIRTUAL_TIMER_INTID    27

/* Every interrupt gets a GIC priority from its IRQL, higher IRQL is more urgent */
#define HalpIrqlToPriority(Irql)    ((UCHAR)((HIGH_LEVEL - (Irql)) << 4))

/* CNTV_CTL_EL0 interrupt mask */
#define HALP_CNTV_CTL_IMASK         0x2

/* 10 ms clock, in 100 ns units */
#define HALP_CLOCK_INCREMENT        100000

/* ACPI tables the HAL consumes, see the ACPI 6.5 specification */
#define MADT_SIGNATURE  'CIPA'
#define GTDT_SIGNATURE  'TDTG'

#define MADT_TYPE_GICC          0x0B
#define MADT_TYPE_GICD          0x0C
#define MADT_TYPE_GICR          0x0E

#define FADT_ARM_PSCI_COMPLIANT 0x0001
#define FADT_ARM_PSCI_USE_HVC   0x0002

#include <pshpack1.h>
typedef struct _HALP_MADT
{
    DESCRIPTION_HEADER Header;
    ULONG LocalInterruptControllerAddress;
    ULONG Flags;
    UCHAR Entries[ANYSIZE_ARRAY];
} HALP_MADT, *PHALP_MADT;

typedef struct _HALP_MADT_ENTRY
{
    UCHAR Type;
    UCHAR Length;
} HALP_MADT_ENTRY, *PHALP_MADT_ENTRY;

typedef struct _HALP_MADT_GICC
{
    UCHAR Type;
    UCHAR Length;
    USHORT Reserved;
    ULONG CpuInterfaceNumber;
    ULONG AcpiProcessorUid;
    ULONG Flags;
    ULONG ParkingProtocolVersion;
    ULONG PerformanceInterruptGsiv;
    ULONG64 ParkedAddress;
    ULONG64 PhysicalBaseAddress;
    ULONG64 Gicv;
    ULONG64 Gich;
    ULONG VgicMaintenanceInterrupt;
    ULONG64 GicrBaseAddress;
    ULONG64 Mpidr;
} HALP_MADT_GICC, *PHALP_MADT_GICC;

typedef struct _HALP_MADT_GICD
{
    UCHAR Type;
    UCHAR Length;
    USHORT Reserved;
    ULONG GicId;
    ULONG64 PhysicalBaseAddress;
    ULONG SystemVectorBase;
    UCHAR GicVersion;
    UCHAR Reserved2[3];
} HALP_MADT_GICD, *PHALP_MADT_GICD;

typedef struct _HALP_MADT_GICR
{
    UCHAR Type;
    UCHAR Length;
    USHORT Reserved;
    ULONG64 DiscoveryRangeBaseAddress;
    ULONG DiscoveryRangeLength;
} HALP_MADT_GICR, *PHALP_MADT_GICR;

typedef struct _HALP_GTDT
{
    DESCRIPTION_HEADER Header;
    ULONG64 CntControlBasePhysicalAddress;
    ULONG Reserved;
    ULONG SecureEl1TimerGsiv;
    ULONG SecureEl1TimerFlags;
    ULONG NonSecureEl1TimerGsiv;
    ULONG NonSecureEl1TimerFlags;
    ULONG VirtualEl1TimerGsiv;
    ULONG VirtualEl1TimerFlags;
} HALP_GTDT, *PHALP_GTDT;
#include <poppack.h>

/* Distributor registers, and one redistributor frame pair without virtual LPIs */
#define HALP_GICD_SIZE          0x10000
#define HALP_GICR_FRAME_SIZE    0x20000

/* GICv2 memory mapped CPU interface, GICC_DIR sits in the second page */
#define HALP_GICC_SIZE          0x2000

/* One MCFG allocation */
#define HALP_MAX_ECAM_WINDOWS   16

typedef struct _HALP_ECAM_WINDOW
{
    PHYSICAL_ADDRESS Base;
    USHORT Segment;
    UCHAR StartBus;
    UCHAR EndBus;
} HALP_ECAM_WINDOW, *PHALP_ECAM_WINDOW;

/* What the ACPI tables told us about the platform */
typedef struct _HALP_PLATFORM
{
    PHYSICAL_ADDRESS GicdBase;
    PHYSICAL_ADDRESS GicrBase;
    ULONG GicrLength;
    /* Without a GICR range every GICC entry names the redistributor of its processor */
    ULONG64 GiccMpidr[MAXIMUM_PROCESSORS];
    ULONG64 GiccGicr[MAXIMUM_PROCESSORS];
    ULONG GiccCount;
    PHYSICAL_ADDRESS GiccBase;
    UCHAR GicVersion;
    ULONG TimerIntId;
    USHORT ArmBootFlags;
    PHYSICAL_ADDRESS RootTable;
    HALP_ECAM_WINDOW Ecam[HALP_MAX_ECAM_WINDOWS];
    ULONG EcamCount;
} HALP_PLATFORM, *PHALP_PLATFORM;

extern HALP_PLATFORM HalpPlatform;
extern ULONG HalpBusType;
extern ULONG64 HalpTimerFrequency;

/* MPIDR of each logical processor, by processor number */
extern ULONG64 HalpProcessorMpidr[MAXIMUM_PROCESSORS];

/* Each started processor's PCR, by processor number */
extern PKPCR HalpProcessorPcr[MAXIMUM_PROCESSORS];

/* Enabled processors in MADT order, the boot processor is one of them */
extern ULONG64 HalpMadtMpidr[MAXIMUM_PROCESSORS];
extern ULONG HalpMadtCount;

/* What a secondary processor reads in HalpApTrampoline, offsets match mp.s */
typedef struct _HALP_AP_START
{
    ULONG64 Mair;
    ULONG64 Tcr;
    ULONG64 Sctlr;
    ULONG64 Cpacr;
    ULONG64 IdentityRoot;
    ULONG64 Root;
    ULONG64 Stack;
    ULONG64 Entry;
    ULONG64 Argument;
    ULONG64 PageVa;
    volatile ULONG64 Progress;
    ULONG64 Vbar;
} HALP_AP_START, *PHALP_AP_START;

C_ASSERT(FIELD_OFFSET(HALP_AP_START, IdentityRoot) == 0x20);
C_ASSERT(FIELD_OFFSET(HALP_AP_START, PageVa) == 0x48);
C_ASSERT(FIELD_OFFSET(HALP_AP_START, Progress) == 0x50);
C_ASSERT(FIELD_OFFSET(HALP_AP_START, Vbar) == 0x58);

/* A processor's GIC CPU interface after setup, for bring up on new platforms */
typedef struct _HALP_GIC_CPU_STATE
{
    ULONG Waker;
    ULONG Group;
    ULONG Enable;
    ULONG Sre;
    ULONG Ctlr;
    ULONG GroupEnable;
    ULONG DistributorControl;
    UCHAR IpiPriority;
    BOOLEAN NoSgi;
    volatile ULONG Acknowledged;
    volatile ULONG Spurious;
} HALP_GIC_CPU_STATE, *PHALP_GIC_CPU_STATE;

extern HALP_GIC_CPU_STATE HalpGicCpuState[MAXIMUM_PROCESSORS];

/* mp.s */
VOID
HalpApTrampoline(VOID);

VOID
HalpApTrampolineEnd(VOID);

/* mp.c */
VOID
NTAPI
HalpStartProcessorClocks(VOID);

/* The loader console with DEBUGPORT=SCREEN, only while the boot processor is set up */
extern ULONG (*HalpEarlyPrint)(const char *Format, ...);

#define HalpEarlyTrace(...) \
    do { if (HalpEarlyPrint) HalpEarlyPrint(__VA_ARGS__); } while (0)

/* acpi.c */
VOID
NTAPI
HalpAcpiInitialize(
    _In_ PLOADER_PARAMETER_BLOCK LoaderBlock);

PVOID
NTAPI
HalAcpiGetTable(
    _In_opt_ PLOADER_PARAMETER_BLOCK LoaderBlock,
    _In_ ULONG Signature);

/* halpnp.c */
#define HALP_INTERRUPT_CONTROLLER_PIC   0
#define HALP_INTERRUPT_CONTROLLER_APIC  1
extern ULONG HalpInterruptControllerType;
extern PWCHAR HalHardwareIdString;

NTSTATUS
NTAPI
HaliInitPowerManagement(
    _In_ PPM_DISPATCH_TABLE PmDriverDispatchTable,
    _Out_ PPM_DISPATCH_TABLE *PmHalDispatchTable);

NTSTATUS
NTAPI
HalpQueryAcpiResourceRequirements(
    _Out_ PIO_RESOURCE_REQUIREMENTS_LIST *Requirements);

NTSTATUS
NTAPI
HalpQueryPicLineTranslator(
    _Out_writes_bytes_(Size) PVOID Interface,
    _In_ ULONG Size,
    _Out_ PULONG Length);

/* halpnpdd.c */
NTSTATUS
NTAPI
HaliInitPnpDriver(VOID);

/* mmconfig.c */
NTSTATUS
NTAPI
HalpPublishMmConfigRanges(VOID);

/* cache.s */
ULONG64
HalpCallEfiFirmware(
    _In_ PVOID Function,
    _In_ ULONG64 Argument1,
    _In_ ULONG64 Argument2,
    _In_ ULONG64 Argument3,
    _In_ ULONG64 Argument4,
    _In_ ULONG64 Argument5);

VOID
HalpSweepDcacheRange(
    _In_ PVOID BaseAddress,
    _In_ SIZE_T Length);

/* misc.c */
CODE_SEG("INIT")
VOID
HalpInitializeEfiRuntime(
    _In_ PLOADER_PARAMETER_BLOCK LoaderBlock);

NTSTATUS
NTAPI
HalpOpenRegistryKey(
    _Out_ PHANDLE KeyHandle,
    _In_opt_ HANDLE RootKey,
    _In_ PUNICODE_STRING KeyName,
    _In_ ACCESS_MASK DesiredAccess,
    _In_ BOOLEAN Create);

/* kdpci.c, shared with the x86 HALs. It keeps one of these per debug device. */
typedef union _PCI_TYPE1_CFG_CYCLE_BITS
{
    struct
    {
        ULONG InUse:2;
        ULONG RegisterNumber:6;
        ULONG FunctionNumber:3;
        ULONG DeviceNumber:5;
        ULONG BusNumber:8;
        ULONG Reserved2:8;
    };
    ULONG AsULONG;
} PCI_TYPE1_CFG_CYCLE_BITS, *PPCI_TYPE1_CFG_CYCLE_BITS;

CODE_SEG("INIT")
NTSTATUS
NTAPI
HalpSetupPciDeviceForDebugging(
    _In_opt_ PVOID LoaderBlock,
    _Inout_ PDEBUG_DEVICE_DESCRIPTOR PciDevice);

CODE_SEG("INIT")
NTSTATUS
NTAPI
HalpReleasePciDeviceForDebugging(
    _Inout_ PDEBUG_DEVICE_DESCRIPTOR PciDevice);

CODE_SEG("INIT")
ULONG
NTAPI
HalpGetPciDataByOffset(
    _In_ ULONG BusNumber,
    _In_ ULONG SlotNumber,
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Offset,
    _In_ ULONG Length);

CODE_SEG("INIT")
ULONG
NTAPI
HalpSetPciDataByOffset(
    _In_ ULONG BusNumber,
    _In_ ULONG SlotNumber,
    _In_reads_bytes_(Length) PVOID Buffer,
    _In_ ULONG Offset,
    _In_ ULONG Length);

CODE_SEG("INIT")
VOID
NTAPI
HalpRegisterPciDebuggingDeviceInfo(VOID);

/* pci.c */
ULONG
NTAPI
HalpPciRawConfig(
    _In_ ULONG Bus,
    _In_ PCI_SLOT_NUMBER Slot,
    _Inout_updates_bytes_(Length) PVOID Buffer,
    _In_ ULONG Offset,
    _In_ ULONG Length,
    _In_ BOOLEAN Write);

ULONG
NTAPI
HalpPciReadConfig(
    _In_ ULONG Bus,
    _In_ PCI_SLOT_NUMBER Slot,
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Offset,
    _In_ ULONG Length);

ULONG
NTAPI
HalpPciWriteConfig(
    _In_ ULONG Bus,
    _In_ PCI_SLOT_NUMBER Slot,
    _In_reads_bytes_(Length) PVOID Buffer,
    _In_ ULONG Offset,
    _In_ ULONG Length);

extern BOOLEAN HalpPCIConfigInitialized;

CODE_SEG("INIT")
ULONG
HalpPhase0GetPciDataByOffset(
    _In_ ULONG Bus,
    _In_ PCI_SLOT_NUMBER PciSlot,
    _Out_writes_bytes_all_(Length) PVOID Buffer,
    _In_ ULONG Offset,
    _In_ ULONG Length);

CODE_SEG("INIT")
ULONG
HalpPhase0SetPciDataByOffset(
    _In_ ULONG Bus,
    _In_ PCI_SLOT_NUMBER PciSlot,
    _In_reads_bytes_(Length) PVOID Buffer,
    _In_ ULONG Offset,
    _In_ ULONG Length);

/* gic.c */
VOID
NTAPI
HalpGicInitializeDistributor(VOID);

VOID
NTAPI
HalpGicInitializeCpu(
    _In_ ULONG ProcessorNumber);

VOID
NTAPI
HalpGicSetPriority(
    _In_ ULONG IntId,
    _In_ UCHAR Priority);

BOOLEAN
NTAPI
HalpGicEnableInterrupt(
    _In_ ULONG IntId,
    _In_ KINTERRUPT_MODE Mode);

VOID
NTAPI
HalpGicDisableInterrupt(
    _In_ ULONG IntId);

VOID
NTAPI
HalpGicUnmaskInterrupt(
    _In_ ULONG IntId);

VOID
NTAPI
HalpGicSendSgi(
    _In_ ULONG IntId,
    _In_ KAFFINITY TargetSet);

ULONG
NTAPI
HalpGicAcknowledge(VOID);

VOID
NTAPI
HalpGicEndOfInterrupt(
    _In_ ULONG IntId);

VOID
NTAPI
HalpGicSetPriorityMask(
    _In_ UCHAR Priority);

BOOLEAN
NTAPI
HalpGicIsVersion2(VOID);

BOOLEAN
NTAPI
HalpGicMapProcessor(
    _In_ ULONG ProcessorNumber,
    _In_ ULONG64 Mpidr);

/* irql.c */
VOID
NTAPI
HalpSetPriorityMask(
    _In_ KIRQL Irql);

/* memory.c */
CODE_SEG("INIT")
ULONG64
NTAPI
HalpAllocPhysicalMemory(
    _In_ PLOADER_PARAMETER_BLOCK LoaderBlock,
    _In_ ULONG64 MaxAddress,
    _In_ PFN_NUMBER PageCount,
    _In_ BOOLEAN Aligned);

PVOID
NTAPI
HalpMapPhysicalMemory(
    _In_ PHYSICAL_ADDRESS PhysicalAddress,
    _In_ PFN_COUNT PageCount,
    _In_ BOOLEAN Device);

PVOID
NTAPI
HalpMapPhysicalMemory64(
    _In_ PHYSICAL_ADDRESS PhysicalAddress,
    _In_ PFN_COUNT PageCount);

PVOID
NTAPI
HalpMapDebugMemory(
    _In_ PHYSICAL_ADDRESS PhysicalAddress,
    _In_ PFN_COUNT PageCount);

VOID
NTAPI
HalpUnmapVirtualAddress(
    _In_ PVOID VirtualAddress,
    _In_ PFN_COUNT PageCount);

/* Kernel exports the HAL drives */
VOID
FASTCALL
KeUpdateSystemTime(
    _In_ PKTRAP_FRAME TrapFrame,
    _In_ ULONG Increment,
    _In_ KIRQL OldIrql);

/* timer.c */
VOID
NTAPI
HalpInitializeClock(VOID);

VOID
NTAPI
HalpStartClockInterrupt(VOID);

VOID
NTAPI
HalpStartProcessorClock(
    _In_ ULONG ProcessorNumber);

/* Kernel export, the clock of every processor but the first one calls it */
VOID
NTAPI
KeUpdateRunTime(
    _In_ PKTRAP_FRAME TrapFrame,
    _In_ KIRQL Irql);

/* secint.c */

/* GSIVs past the GIC that a secondary controller, such as a GPIO block, serves */
#define HALP_SECONDARY_GSIV_BASE    KI_SECONDARY_VECTOR_BASE
#define HALP_SECONDARY_GSIV_COUNT   KI_SECONDARY_VECTORS

#define HalpIsSecondaryGsiv(Gsiv) \
    (((Gsiv) >= HALP_SECONDARY_GSIV_BASE) && ((Gsiv) - HALP_SECONDARY_GSIV_BASE < HALP_SECONDARY_GSIV_COUNT))

/* The line a secondary GSIV is delivered through */
typedef struct _HALP_PRIMARY_LINE
{
    USHORT Size;
    USHORT Version;
    ULONG PrimaryGsiv;
    KIRQL PrimaryIrql;
    GROUP_AFFINITY PrimaryAffinity;
    KINTERRUPT_MODE InterruptMode;
    KINTERRUPT_POLARITY Polarity;
} HALP_PRIMARY_LINE, *PHALP_PRIMARY_LINE;

typedef NTSTATUS (NTAPI *PHALP_SECONDARY_ENABLE)(_In_ PVOID Context, _In_ ULONG Gsiv, _In_ KINTERRUPT_MODE Mode, _In_ KINTERRUPT_POLARITY Polarity, _In_ PVOID ControllerContext);
typedef NTSTATUS (NTAPI *PHALP_SECONDARY_DISABLE)(_In_ PVOID Context, _In_ ULONG Gsiv);
typedef NTSTATUS (NTAPI *PHALP_SECONDARY_MASK)(_In_ PVOID Context, _In_ ULONG Flags, _In_ ULONG Gsiv);
typedef NTSTATUS (NTAPI *PHALP_SECONDARY_QUERY_PRIMARY)(_In_ PVOID Context, _In_ ULONG Gsiv, _Out_ PHALP_PRIMARY_LINE PrimaryLine);

#define HALP_SECONDARY_PROVIDER_VERSION 1

/* What a secondary controller registers with HalRegisterSecondaryInterruptInterface */
typedef struct _HALP_SECONDARY_PROVIDER
{
    USHORT Size;
    USHORT Version;
    PVOID Context;
    ULONG GsivBase;
    USHORT GsivSize;
    PDRIVER_OBJECT DriverObject;
    PHALP_SECONDARY_ENABLE EnableInterrupt;
    PHALP_SECONDARY_DISABLE DisableInterrupt;
    PHALP_SECONDARY_MASK MaskInterrupt;
    PHALP_SECONDARY_MASK UnmaskInterrupt;
    PHALP_SECONDARY_QUERY_PRIMARY QueryPrimaryInterrupt;
    PVOID RequestInterrupt;
    PVOID QueryLineInformation;
} HALP_SECONDARY_PROVIDER, *PHALP_SECONDARY_PROVIDER;

#define HALP_SECONDARY_INFORMATION_VERSION 1

/* What HalSecondaryInterruptInformation returns to a secondary controller */
typedef struct _HALP_SECONDARY_INFORMATION
{
    USHORT Version;
    ULONG GsivRangeStart;
    ULONG GsivRangeSize;
    PVOID MaskInterrupt;
    PVOID UnmaskInterrupt;
    PVOID InvokeIsrForGsiv;
    PVOID UnregisterInterface;
    PVOID RequestInterrupt;
} HALP_SECONDARY_INFORMATION, *PHALP_SECONDARY_INFORMATION;

VOID
NTAPI
HalpInitializeSecondaryInterrupts(VOID);

NTSTATUS
NTAPI
HalpQuerySecondaryInformation(
    _Out_writes_bytes_(BufferSize) PVOID Buffer,
    _In_ ULONG BufferSize,
    _Out_ PULONG ReturnedLength);

NTSTATUS
NTAPI
HalpRegisterSecondaryProvider(
    _In_reads_bytes_(BufferSize) PVOID Buffer,
    _In_ ULONG BufferSize);

BOOLEAN
NTAPI
HalpGetSecondaryVector(
    _In_ ULONG Gsiv,
    _Out_ PKIRQL Irql,
    _Out_ PKAFFINITY Affinity);

NTSTATUS
NTAPI
HalpEnableSecondaryLine(
    _In_ ULONG Gsiv,
    _In_ KINTERRUPT_MODE Mode,
    _In_ KINTERRUPT_POLARITY Polarity);

NTSTATUS
NTAPI
HalpDisableSecondaryLine(
    _In_ ULONG Gsiv);

/* irql.c */
NTSTATUS
NTAPI
HalpSetPrimaryLineMask(
    _In_ ULONG Gsiv,
    _In_ BOOLEAN Masked);

/* sysinfo.c */
NTSTATUS
NTAPI
HaliQuerySystemInformation(
    _In_ HAL_QUERY_INFORMATION_CLASS InformationClass,
    _In_ ULONG BufferSize,
    _Inout_ PVOID Buffer,
    _Out_ PULONG ReturnedLength);

NTSTATUS
NTAPI
HaliSetSystemInformation(
    _In_ HAL_SET_INFORMATION_CLASS InformationClass,
    _In_ ULONG BufferSize,
    _In_ PVOID Buffer);
