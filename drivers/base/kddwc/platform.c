/*
 * PROJECT:     ReactOS DWC3 Kernel Debugger Transport
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     SoC selection and the clock, reset and PHY steps the SoC files share
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "kddwc.h"
#include <drivers/acpi/acpi.h>

/* Clock controller register bits */
#define GCC_GDSC_SW_COLLAPSE            0x00000001
#define GCC_GDSC_HW_CONTROL             0x00000002
#define GCC_GDSC_SW_OVERRIDE            0x00000004
#define GCC_GDSC_WAIT_MASK              0x00FFF000
#define GCC_GDSC_WAIT_VALUES            0x00282000
#define GCC_GDSC_PWR_ON                 0x80000000
#define GCC_RCG_UPDATE                  0x00000001
#define GCC_RCG_ROOT_EN                 0x00000002
#define GCC_RCG_ROOT_OFF                0x80000000
#define GCC_RCG_CFG_MASK                0x0013371F
#define GCC_PLL_LOCK_DET                0x80000000
#define GCC_CBCR_ENABLE                 0x00000001
#define GCC_CBCR_CLK_OFF                0x80000000

/* QUSB2 PHY, the same offsets in its first and second generation */
#define QUSB2_PLL_STATUS                0x01A0
#define QUSB2_PLL_STATUS_CORE_READY     0x01
#define QUSB2_POWERDOWN                 0x0210
#define QUSB2_POWERDOWN_POWER_DOWN      0x01
#define QUSB2_TUNE1_HSTX_MASK           0xF0
#define QUSB2_TUNE1_HSTX_SHIFT          4

/* Mock UTMI post divider field, 0 divides by one */
#define GCC_POSTDIV_MASK                0x0000000F

/* Synopsys 7 nm and 5 nm high speed PHY */
#define SNPS_UTMI_CTRL0                 0x3C
#define SNPS_UTMI_CTRL0_SLEEPM          0x01
#define SNPS_UTMI_CTRL5                 0x50
#define SNPS_UTMI_CTRL5_POR             0x02
#define SNPS_COMMON0                    0x54
#define SNPS_COMMON0_SIDDQ              0x04
#define SNPS_COMMON0_FSEL_MASK          0x70
#define SNPS_COMMON1                    0x58
#define SNPS_COMMON1_VBUSVLDEXTSEL0     0x10
#define SNPS_COMMON1_PLLBTUNE           0x20
#define SNPS_COMMON2                    0x5C
#define SNPS_COMMON2_VREGBYPASS         0x01
#define SNPS_CTRL1                      0x60
#define SNPS_CTRL1_VBUSVLDEXT0          0x01
#define SNPS_CTRL2                      0x64
#define SNPS_CTRL2_SUSPEND_N            0x04
#define SNPS_CTRL2_SUSPEND_N_SEL        0x08
#define SNPS_CFG0                       0x94
#define SNPS_CFG0_CMN_CTRL_OVERRIDE     0x02
#define SNPS_REFCLK_CTRL                0xA0
#define SNPS_REFCLK_CTRL_SEL_HIGH       0x02

/* Synopsys eUSB2 PHY, beyond what it shares with the 7 nm one */
#define EUSB2_COMMON0_PHY_ENABLE        0x01
#define EUSB2_COMMON0_SIDDQ_SEL         0x02
#define EUSB2_COMMON0_RETENABLEN        0x08
#define EUSB2_PLL_CTRL1                 0x58
#define EUSB2_PLL_CTRL2                 0x5C
#define EUSB2_PLL_CTRL3                 0x60
#define EUSB2_PLL_CTRL4                 0x68
#define EUSB2_PLL_CTRL5                 0x6C
#define EUSB2_PLL_CTRL6                 0x70
#define EUSB2_TX_CTRL8                  0x78
#define EUSB2_TX_CTRL9                  0x7C
#define EUSB2_HS_CTRL2_VBUS_DET_EXT_SEL 0x10
#define EUSB2_CMN_CTRL0                 0x98
#define EUSB2_CMN_CTRL0_TESTBURNIN      0x40
#define EUSB2_FSEL_SEL                  0xB8
#define EUSB2_FSEL_SEL_REGISTER         0x01
#define EUSB2_APB_COMMAND               0x130
#define EUSB2_APB_COMMAND_LOGIC_RESET   0x04

#define KDDWC_CLOCK_TIMEOUT_US          10000
#define KDDWC_DOMAIN_TIMEOUT_US         100000

static const KDDWC_PLATFORM* const KdDwcPlatforms[] =
{
    &KdDwcPlatformMsm8994,
    &KdDwcPlatformMsm8998,
    &KdDwcPlatformSdm845,
    &KdDwcPlatformSm8150,
    &KdDwcPlatformSc8180x,
    &KdDwcPlatformSc7180,
    &KdDwcPlatformSc7280,
    &KdDwcPlatformSm8350,
    &KdDwcPlatformSc8280xp,
    &KdDwcPlatformX1e80100
};

/* SELECTION ******************************************************************/

/* Compares a padded ACPI header field with a name, ignoring the trailing spaces */
static
BOOLEAN
KdDwcSameId(
    _In_reads_(8) const CHAR* Field,
    _In_ PCSTR Name)
{
    ULONG i;

    for (i = 0; i < 8 && Name[i] != ANSI_NULL; i++)
    {
        if (RtlUpperChar(Field[i]) != RtlUpperChar(Name[i]))
            return FALSE;
    }

    return (i == 8) || (Field[i] == ' ') || (Field[i] == ANSI_NULL);
}

static
const KDDWC_PLATFORM*
KdDwcMatchId(
    _In_ const DESCRIPTION_HEADER* Header)
{
    ULONG i, j;

    KdDwcTrace("ACPI %.4s OEM table ID '%.8s'\n", (PCSTR)&Header->Signature, Header->OEMTableID);

    for (i = 0; i < RTL_NUMBER_OF(KdDwcPlatforms); i++)
    {
        for (j = 0; j < RTL_NUMBER_OF(KdDwcPlatforms[i]->AcpiIds); j++)
        {
            if (KdDwcPlatforms[i]->AcpiIds[j] != NULL &&
                KdDwcSameId((const CHAR*)Header->OEMTableID, KdDwcPlatforms[i]->AcpiIds[j]))
            {
                return KdDwcPlatforms[i];
            }
        }
    }

    return NULL;
}

/*
 * The DSDT is not in the root table, the FADT points at it. Only its header is
 * read, a byte at a time, since the debugger maps it as device memory.
 */
static
BOOLEAN
KdDwcReadDsdtHeader(
    _In_ const FADT* Fadt,
    _Out_ PDESCRIPTION_HEADER Header)
{
    PHYSICAL_ADDRESS Address;
    volatile UCHAR* Mapped;
    PUCHAR Copy = (PUCHAR)Header;
    ULONG i;

    Address.QuadPart = 0;
    if (Fadt->Header.Length >= FIELD_OFFSET(FADT, x_dsdt) + sizeof(Fadt->x_dsdt))
        Address = Fadt->x_dsdt;
    if (Address.QuadPart == 0)
        Address.QuadPart = Fadt->dsdt;
    if (Address.QuadPart == 0)
        return FALSE;

    Mapped = KdMapPhysicalMemory64(Address, 1);
    if (Mapped == NULL)
        return FALSE;

    for (i = 0; i < sizeof(*Header); i++)
        Copy[i] = Mapped[i];

    KdUnmapVirtualAddress((PVOID)Mapped, 1);
    return Header->Signature == DSDT_SIGNATURE;
}

/**
 * @brief Picks the SoC by name, or by what its firmware's ACPI tables call it.
 *
 * @param[in] LoaderBlock
 * The loader block, for the ACPI tables. NULL once the HAL has found them itself.
 *
 * @param[in] Name
 * A SoC name from the command line, or NULL to look at the ACPI tables.
 */
const KDDWC_PLATFORM*
NTAPI
KdDwcFindPlatform(
    _In_opt_ PLOADER_PARAMETER_BLOCK LoaderBlock,
    _In_opt_ PCSTR Name)
{
    const KDDWC_PLATFORM* Platform = NULL;
    DESCRIPTION_HEADER Dsdt;
    PFADT Fadt;
    ULONG i, j;

    if (Name != NULL)
    {
        for (i = 0; i < RTL_NUMBER_OF(KdDwcPlatforms); i++)
        {
            for (j = 0; KdDwcPlatforms[i]->Name[j] != ANSI_NULL; j++)
            {
                if (RtlUpperChar(Name[j]) != KdDwcPlatforms[i]->Name[j])
                    break;
            }

            if (KdDwcPlatforms[i]->Name[j] == ANSI_NULL &&
                (Name[j] == ANSI_NULL || Name[j] == ' ' || Name[j] == '/'))
            {
                return KdDwcPlatforms[i];
            }
        }

        KdDwcTrace("unknown SoC name\n");
        return NULL;
    }

    /* The ARM64 HAL keeps its own copy of the root table, so a caller without the loader block still finds them */
    if (KdGetAcpiTablePhase0 == NULL)
        return NULL;

    /* Qualcomm firmware gives its static tables a generic ID, only the DSDT names the SoC */
    Fadt = KdGetAcpiTablePhase0(LoaderBlock, FADT_SIGNATURE);
    if (Fadt == NULL)
    {
        KdDwcTrace("no FADT\n");
        return NULL;
    }

    if (KdDwcReadDsdtHeader(Fadt, &Dsdt))
        Platform = KdDwcMatchId(&Dsdt);
    else
        KdDwcTrace("the FADT has no usable DSDT\n");

    if (Platform == NULL)
        Platform = KdDwcMatchId(&Fadt->Header);

    KdUnmapVirtualAddress(Fadt, BYTES_TO_PAGES(Fadt->Header.Length));
    return Platform;
}

/* CLOCKS AND RESETS **********************************************************/

/**
 * @brief Brings a power domain into the state the clock driver keeps it in and turns it on.
 *
 * Software alone controls it afterwards: hardware control and the override
 * are cleared and the wait times are the clock driver's, whether firmware
 * left the domain on or off.
 */
BOOLEAN
NTAPI
KdDwcPowerDomainOn(
    _In_ ULONG64 Gdscr)
{
    PUCHAR Register = KdDwcMapRegister(Gdscr);
    ULONG Value;

    if (Register == NULL)
        return FALSE;

    Value = KdDwcRead(Register, 0);
    KdDwcTrace("power domain 0x%I64x is 0x%lx\n", Gdscr, Value);

    Value &= ~(GCC_GDSC_HW_CONTROL | GCC_GDSC_SW_OVERRIDE | GCC_GDSC_WAIT_MASK);
    Value |= GCC_GDSC_WAIT_VALUES;
    KdDwcWrite(Register, 0, Value);

    if (!(Value & GCC_GDSC_SW_COLLAPSE) && (Value & GCC_GDSC_PWR_ON))
        return TRUE;

    KdDwcWrite(Register, 0, Value & ~GCC_GDSC_SW_COLLAPSE);
    if (!KdDwcWaitFor(Register, 0, GCC_GDSC_PWR_ON, GCC_GDSC_PWR_ON, KDDWC_DOMAIN_TIMEOUT_US))
    {
        KdDwcTrace("power domain 0x%I64x stayed off: 0x%lx\n", Gdscr, KdDwcRead(Register, 0));
        return FALSE;
    }

    KdDwcStall(1);
    KdDwcTrace("power domain 0x%I64x now 0x%lx\n", Gdscr, KdDwcRead(Register, 0));
    return TRUE;
}

/**
 * @brief Points a clock root at a source and divider, the way the clock driver configures it.
 *
 * The root is held on while the new setting latches, and hardware clock
 * control is cleared so only software decides when it runs.
 *
 * @param[in] CmdRcgr
 * Physical address of the root's command register, its configuration follows it.
 *
 * @param[in] Config
 * Source select and divider.
 */
BOOLEAN
NTAPI
KdDwcConfigureRoot(
    _In_ ULONG64 CmdRcgr,
    _In_ ULONG Config)
{
    PUCHAR Register = KdDwcMapRegister(CmdRcgr);
    BOOLEAN Ok;

    if (Register == NULL)
        return FALSE;

    KdDwcTrace("clock root 0x%I64x was 0x%lx 0x%lx\n", CmdRcgr, KdDwcRead(Register, 0), KdDwcRead(Register, 4));

    KdDwcModify(Register, 0, 0, GCC_RCG_ROOT_EN);
    if (!KdDwcWaitFor(Register, 0, GCC_RCG_ROOT_OFF, 0, KDDWC_CLOCK_TIMEOUT_US))
        KdDwcTrace("clock root 0x%I64x did not come on\n", CmdRcgr);

    KdDwcModify(Register, 4, GCC_RCG_CFG_MASK, Config);
    KdDwcModify(Register, 0, 0, GCC_RCG_UPDATE);
    Ok = KdDwcWaitFor(Register, 0, GCC_RCG_UPDATE, 0, KDDWC_CLOCK_TIMEOUT_US);
    KdDwcModify(Register, 0, GCC_RCG_ROOT_EN, 0);

    if (!Ok)
        KdDwcTrace("clock root 0x%I64x did not take 0x%lx\n", CmdRcgr, Config);

    return Ok;
}

/**
 * @brief Votes a PLL on for the application processor and waits for it to lock.
 *
 * @param[in] Mode
 * Physical address of the PLL's mode register.
 *
 * @param[in] Vote
 * Physical address of the application processor's PLL vote register.
 *
 * @param[in] VoteBit
 * The PLL's bit in that register.
 */
BOOLEAN
NTAPI
KdDwcPllOn(
    _In_ ULONG64 Mode,
    _In_ ULONG64 Vote,
    _In_ ULONG VoteBit)
{
    PUCHAR VoteRegister = KdDwcMapRegister(Vote);
    PUCHAR ModeRegister = KdDwcMapRegister(Mode);

    if (VoteRegister == NULL || ModeRegister == NULL)
        return FALSE;

    KdDwcModify(VoteRegister, 0, 0, VoteBit);
    if (!KdDwcWaitFor(ModeRegister, 0, GCC_PLL_LOCK_DET, GCC_PLL_LOCK_DET, KDDWC_CLOCK_TIMEOUT_US))
    {
        KdDwcTrace("PLL 0x%I64x did not lock: 0x%lx\n", Mode, KdDwcRead(ModeRegister, 0));
        return FALSE;
    }

    return TRUE;
}

/**
 * @brief Makes sure a clock branch runs, enabling it only when it is off.
 */
BOOLEAN
NTAPI
KdDwcClockOn(
    _In_ ULONG64 Cbcr)
{
    PUCHAR Register = KdDwcMapRegister(Cbcr);

    if (Register == NULL)
        return FALSE;

    KdDwcTrace("clock 0x%I64x is 0x%lx\n", Cbcr, KdDwcRead(Register, 0));
    if (!(KdDwcRead(Register, 0) & GCC_CBCR_CLK_OFF))
        return TRUE;

    KdDwcModify(Register, 0, 0, GCC_CBCR_ENABLE);
    if (!KdDwcWaitFor(Register, 0, GCC_CBCR_CLK_OFF, 0, KDDWC_CLOCK_TIMEOUT_US))
    {
        KdDwcTrace("clock 0x%I64x stayed off\n", Cbcr);
        return FALSE;
    }

    KdDwcTrace("clock 0x%I64x now 0x%lx\n", Cbcr, KdDwcRead(Register, 0));
    return TRUE;
}

/**
 * @brief Votes a clock branch on through the application processor's vote register and waits for it to run.
 *
 * @param[in] Vote
 * Physical address of the vote register.
 *
 * @param[in] VoteBit
 * The branch's bit in it.
 *
 * @param[in] Cbcr
 * Physical address of the branch's own register, which reports whether it runs.
 */
BOOLEAN
NTAPI
KdDwcVoteClockOn(
    _In_ ULONG64 Vote,
    _In_ ULONG VoteBit,
    _In_ ULONG64 Cbcr)
{
    PUCHAR VoteRegister = KdDwcMapRegister(Vote);
    PUCHAR Register = KdDwcMapRegister(Cbcr);

    if (VoteRegister == NULL || Register == NULL)
        return FALSE;

    KdDwcTrace("voted clock 0x%I64x is 0x%lx\n", Cbcr, KdDwcRead(Register, 0));
    KdDwcModify(VoteRegister, 0, 0, VoteBit);
    if (!KdDwcWaitFor(Register, 0, GCC_CBCR_CLK_OFF, 0, KDDWC_CLOCK_TIMEOUT_US))
    {
        KdDwcTrace("voted clock 0x%I64x stayed off\n", Cbcr);
        return FALSE;
    }

    return TRUE;
}

/**
 * @brief Reports whether a voted clock branch runs. Its enable bit is in a vote register, so it is not written.
 */
BOOLEAN
NTAPI
KdDwcVotedClockIsOn(
    _In_ ULONG64 Cbcr)
{
    PUCHAR Register = KdDwcMapRegister(Cbcr);

    if (Register == NULL)
        return FALSE;

    KdDwcTrace("voted clock 0x%I64x is 0x%lx\n", Cbcr, KdDwcRead(Register, 0));
    if (KdDwcRead(Register, 0) & GCC_CBCR_CLK_OFF)
    {
        KdDwcTrace("voted clock 0x%I64x is off\n", Cbcr);
        return FALSE;
    }

    return TRUE;
}

/**
 * @brief Tells whether a power domain is on and its clock branches run, from the clock controller alone.
 *
 * @param[in] Gcc
 * Physical base of the clock controller.
 *
 * @param[in] PowerDomain
 * Offset of the domain's GDSC.
 *
 * @param[in] Branches
 * Offsets of the branches the controller needs.
 *
 * @param[in] Count
 * Number of branches.
 */
BOOLEAN
NTAPI
KdDwcClocksRunning(
    _In_ ULONG64 Gcc,
    _In_ ULONG PowerDomain,
    _In_reads_(Count) const ULONG* Branches,
    _In_ ULONG Count)
{
    PUCHAR Register = KdDwcMapRegister(Gcc + PowerDomain);
    ULONG i;

    if (Register == NULL || !(KdDwcRead(Register, 0) & GCC_GDSC_PWR_ON))
        return FALSE;

    for (i = 0; i < Count; i++)
    {
        Register = KdDwcMapRegister(Gcc + Branches[i]);
        if (Register == NULL || (KdDwcRead(Register, 0) & GCC_CBCR_CLK_OFF))
            return FALSE;
    }

    return TRUE;
}

VOID
NTAPI
KdDwcPulseReset(
    _In_ ULONG64 Bcr)
{
    PUCHAR Register = KdDwcMapRegister(Bcr);

    if (Register == NULL)
        return;

    KdDwcTrace("pulsing reset 0x%I64x\n", Bcr);
    KdDwcModify(Register, 0, 0, 1);
    KdDwcStall(150);
    KdDwcModify(Register, 0, 1, 0);
    KdDwcStall(150);
    KdDwcTrace("reset 0x%I64x released\n", Bcr);
}

/**
 * @brief Brings a controller's clocks up the way the clock driver does after firmware let them go.
 *
 * GPLL0 is voted on, the power domain turned on, the roots set to their rates,
 * the block reset while its branches are still off, then each branch enabled.
 */
BOOLEAN
NTAPI
KdDwcRunClockPlan(
    _In_ const KDDWC_CLOCK_PLAN* Plan)
{
    PUCHAR Register;
    ULONG i;

    if (Plan->Gpll0Vote != 0 &&
        !KdDwcPllOn(Plan->GccBase + Plan->Gpll0Mode, Plan->GccBase + Plan->Gpll0Vote, Plan->Gpll0VoteBit))
    {
        return FALSE;
    }

    if (!KdDwcPowerDomainOn(Plan->GccBase + Plan->PowerDomain))
        return FALSE;

    if (Plan->MasterRcgr != 0 && !KdDwcConfigureRoot(Plan->GccBase + Plan->MasterRcgr, Plan->MasterConfig))
        return FALSE;

    if (Plan->MockUtmiRcgr != 0 && !KdDwcConfigureRoot(Plan->GccBase + Plan->MockUtmiRcgr, Plan->MockUtmiConfig))
        return FALSE;

    if (Plan->MockUtmiPostDiv != 0)
    {
        Register = KdDwcMapRegister(Plan->GccBase + Plan->MockUtmiPostDiv);
        if (Register == NULL)
            return FALSE;
        KdDwcModify(Register, 0, GCC_POSTDIV_MASK, 0);
    }

    if (Plan->Bcr != 0)
        KdDwcPulseReset(Plan->GccBase + Plan->Bcr);

    for (i = 0; i < Plan->BranchCount; i++)
    {
        if (!KdDwcClockOn(Plan->GccBase + Plan->Branches[i]))
            return FALSE;
    }

    return TRUE;
}

/* Reads only the clock controller, so it can run whatever state the controller is in */
BOOLEAN
NTAPI
KdDwcClockPlanRunning(
    _In_ const KDDWC_CLOCK_PLAN* Plan)
{
    return KdDwcClocksRunning(Plan->GccBase, Plan->PowerDomain, Plan->Branches, Plan->BranchCount);
}

/* QUSB2 PHY ******************************************************************/

BOOLEAN
NTAPI
KdDwcQusb2IsRunning(
    _In_ ULONG64 Phy)
{
    PUCHAR Base = KdDwcMapRegister(Phy);

    if (Base == NULL)
        return FALSE;

    return !(KdDwcRead(Base, QUSB2_POWERDOWN) & QUSB2_POWERDOWN_POWER_DOWN) &&
           (KdDwcRead(Base, QUSB2_PLL_STATUS) & QUSB2_PLL_STATUS_CORE_READY);
}

/**
 * @brief Resets and programs a QUSB2 PHY, then powers it up and checks its PLL.
 *
 * The PHY's supplies come from the PMIC and are left as firmware set them.
 *
 * @param[in] Phy
 * Physical base of the PHY.
 *
 * @param[in] PhyBcr
 * Its block reset in the clock controller.
 *
 * @param[in] PowerDownBits
 * The bits that hold it powered down and clamped while it is programmed.
 *
 * @param[in] Table
 * The setup writes, in order.
 *
 * @param[in] Count
 * Number of writes in the table.
 *
 * @param[in] Tuning
 * Board tuning applied over the table, or NULL.
 *
 * @param[in] TuningCount
 * Number of tuning changes.
 *
 * @param[in] Trim
 * Where the fused transmit current trim is and which register takes it, NULL for none.
 */
BOOLEAN
NTAPI
KdDwcStartQusb2(
    _In_ ULONG64 Phy,
    _In_ ULONG64 PhyBcr,
    _In_ UCHAR PowerDownBits,
    _In_reads_(Count) const KDDWC_REG_WRITE* Table,
    _In_ ULONG Count,
    _In_reads_opt_(TuningCount) const KDDWC_REG_MODIFY* Tuning,
    _In_ ULONG TuningCount,
    _In_opt_ const KDDWC_QUSB2_TRIM* Trim)
{
    PUCHAR Base = KdDwcMapRegister(Phy);
    PUCHAR Fuse;
    ULONG Value;
    ULONG i;

    if (Base == NULL)
        return FALSE;

    KdDwcPulseReset(PhyBcr);

    KdDwcTrace("reading QUSB2 0x%I64x at %p\n", Phy, Base);
    KdDwcTrace("QUSB2 powerdown 0x%lx\n", KdDwcRead(Base, QUSB2_POWERDOWN));
    KdDwcModify(Base, QUSB2_POWERDOWN, 0, PowerDownBits);
    for (i = 0; i < Count; i++)
        KdDwcWrite(Base, Table[i].Offset, Table[i].Value);

    for (i = 0; i < TuningCount; i++)
        KdDwcModify(Base, Tuning[i].Offset, Tuning[i].Clear, Tuning[i].Set);

    /* The factory trim wins over the board's transmit current when it was programmed */
    Fuse = (Trim != NULL) ? KdDwcMapRegister(Trim->Fuse) : NULL;
    if (Fuse != NULL)
    {
        Value = (READ_REGISTER_UCHAR(Fuse) >> Trim->Shift) & Trim->Mask;
        KdDwcTrace("QUSB2 transmit trim fuse %lu\n", Value);
        if (Value != 0)
            KdDwcModify(Base, Trim->Tune, QUSB2_TUNE1_HSTX_MASK, Value << QUSB2_TUNE1_HSTX_SHIFT);
    }

    KdDwcTrace("QUSB2 programmed, powering up\n");
    KdDwcModify(Base, QUSB2_POWERDOWN, QUSB2_POWERDOWN_POWER_DOWN, 0);
    KdDwcStall(260);
    KdDwcTrace("QUSB2 PLL status 0x%lx\n", KdDwcRead(Base, QUSB2_PLL_STATUS));

    if (!(KdDwcRead(Base, QUSB2_PLL_STATUS) & QUSB2_PLL_STATUS_CORE_READY))
    {
        KdDwcTrace("QUSB2 PLL did not lock: 0x%lx\n", KdDwcRead(Base, QUSB2_PLL_STATUS));
        return FALSE;
    }

    return TRUE;
}

/* SYNOPSYS HIGH SPEED PHY ****************************************************/

BOOLEAN
NTAPI
KdDwcSnpsHsIsRunning(
    _In_ ULONG64 Phy)
{
    PUCHAR Base = KdDwcMapRegister(Phy);

    if (Base == NULL)
        return FALSE;

    return !(KdDwcRead(Base, SNPS_COMMON0) & SNPS_COMMON0_SIDDQ) &&
           !(KdDwcRead(Base, SNPS_UTMI_CTRL5) & SNPS_UTMI_CTRL5_POR);
}

/**
 * @brief Resets the Synopsys high speed PHY and brings it out of power down.
 *
 * VBUS valid comes from the external select, which is what device mode needs
 * with nothing else reporting it. The PHY has no lock status to check.
 */
BOOLEAN
NTAPI
KdDwcStartSnpsHs(
    _In_ ULONG64 Phy,
    _In_ ULONG64 PhyBcr)
{
    PUCHAR Base = KdDwcMapRegister(Phy);

    if (Base == NULL)
        return FALSE;

    KdDwcPulseReset(PhyBcr);

    /* Hold the common block in power on reset while it is set up */
    KdDwcModify(Base, SNPS_CFG0, 0, SNPS_CFG0_CMN_CTRL_OVERRIDE);
    KdDwcModify(Base, SNPS_UTMI_CTRL5, 0, SNPS_UTMI_CTRL5_POR);
    KdDwcModify(Base, SNPS_COMMON0, SNPS_COMMON0_FSEL_MASK, 0);
    KdDwcModify(Base, SNPS_COMMON1, 0, SNPS_COMMON1_PLLBTUNE);
    KdDwcModify(Base, SNPS_REFCLK_CTRL, 0, SNPS_REFCLK_CTRL_SEL_HIGH);
    KdDwcModify(Base, SNPS_COMMON1, 0, SNPS_COMMON1_VBUSVLDEXTSEL0);
    KdDwcModify(Base, SNPS_CTRL1, 0, SNPS_CTRL1_VBUSVLDEXT0);
    KdDwcModify(Base, SNPS_COMMON2, 0, SNPS_COMMON2_VREGBYPASS);
    KdDwcModify(Base, SNPS_CTRL2, 0, SNPS_CTRL2_SUSPEND_N_SEL | SNPS_CTRL2_SUSPEND_N);
    KdDwcModify(Base, SNPS_UTMI_CTRL0, 0, SNPS_UTMI_CTRL0_SLEEPM);

    /* Power up, then let the UTMI side run it again */
    KdDwcModify(Base, SNPS_COMMON0, SNPS_COMMON0_SIDDQ, 0);
    KdDwcModify(Base, SNPS_UTMI_CTRL5, SNPS_UTMI_CTRL5_POR, 0);
    KdDwcModify(Base, SNPS_CTRL2, SNPS_CTRL2_SUSPEND_N_SEL, 0);
    KdDwcModify(Base, SNPS_CFG0, SNPS_CFG0_CMN_CTRL_OVERRIDE, 0);
    KdDwcStall(100);

    return TRUE;
}

/* SYNOPSYS EUSB2 PHY *********************************************************/

/*
 * Set up with the common block held in power on reset: register selected
 * 19.2 MHz reference, PLL loop settings, external VBUS detection and the
 * reference transmit tuning. Applied in order.
 */
static const KDDWC_REG_MODIFY KdDwcEusb2Setup[] =
{
    { SNPS_CFG0, 0, SNPS_CFG0_CMN_CTRL_OVERRIDE },
    { SNPS_UTMI_CTRL5, 0, SNPS_UTMI_CTRL5_POR },
    { SNPS_COMMON0, 0, EUSB2_COMMON0_PHY_ENABLE | EUSB2_COMMON0_RETENABLEN },
    { EUSB2_APB_COMMAND, 0, EUSB2_APB_COMMAND_LOGIC_RESET },
    { EUSB2_CMN_CTRL0, EUSB2_CMN_CTRL0_TESTBURNIN, 0 },
    { EUSB2_FSEL_SEL, 0, EUSB2_FSEL_SEL_REGISTER },
    { SNPS_COMMON0, SNPS_COMMON0_FSEL_MASK, 0 },
    { EUSB2_PLL_CTRL2, 0xFF, 0x90 },
    { EUSB2_PLL_CTRL3, 0xFF, 0x01 },
    { EUSB2_PLL_CTRL1, 0xFE, 0x00 },
    { EUSB2_PLL_CTRL4, 0xFF, 0x21 },
    { EUSB2_PLL_CTRL5, 0xDF, 0x50 },
    { EUSB2_PLL_CTRL6, 0x07, 0x00 },
    { SNPS_CTRL2, 0, EUSB2_HS_CTRL2_VBUS_DET_EXT_SEL },
    { EUSB2_TX_CTRL9, 0x7F, 0x48 },
    { EUSB2_TX_CTRL8, 0xF8, 0x18 },
    { SNPS_CTRL2, 0, SNPS_CTRL2_SUSPEND_N_SEL | SNPS_CTRL2_SUSPEND_N },
    { SNPS_UTMI_CTRL0, 0, SNPS_UTMI_CTRL0_SLEEPM }
};

/* Power up, then the UTMI side and the core take it over again */
static const KDDWC_REG_MODIFY KdDwcEusb2Release[] =
{
    { SNPS_COMMON0, 0, EUSB2_COMMON0_SIDDQ_SEL },
    { SNPS_COMMON0, SNPS_COMMON0_SIDDQ, 0 },
    { SNPS_UTMI_CTRL5, SNPS_UTMI_CTRL5_POR, 0 },
    { SNPS_CTRL2, SNPS_CTRL2_SUSPEND_N_SEL, 0 },
    { SNPS_CFG0, SNPS_CFG0_CMN_CTRL_OVERRIDE, 0 }
};

/**
 * @brief Resets the Synopsys eUSB2 PHY and programs it for a 19.2 MHz reference.
 *
 * Its repeater must be up before the reset, and VBUS comes from the glue
 * override like on the 7 nm PHY.
 *
 * @param[in] Phy
 * Physical base of the PHY.
 *
 * @param[in] PhyBcr
 * Its block reset in the clock controller.
 */
BOOLEAN
NTAPI
KdDwcStartEusb2(
    _In_ ULONG64 Phy,
    _In_ ULONG64 PhyBcr)
{
    PUCHAR Base = KdDwcMapRegister(Phy);
    ULONG i;

    if (Base == NULL)
        return FALSE;

    KdDwcPulseReset(PhyBcr);

    for (i = 0; i < RTL_NUMBER_OF(KdDwcEusb2Setup); i++)
        KdDwcModify(Base, KdDwcEusb2Setup[i].Offset, KdDwcEusb2Setup[i].Clear, KdDwcEusb2Setup[i].Set);

    for (i = 0; i < RTL_NUMBER_OF(KdDwcEusb2Release); i++)
        KdDwcModify(Base, KdDwcEusb2Release[i].Offset, KdDwcEusb2Release[i].Clear, KdDwcEusb2Release[i].Set);

    KdDwcStall(100);
    KdDwcTrace("eUSB2 PHY common 0x%lx UTMI 0x%lx\n", KdDwcRead(Base, SNPS_COMMON0), KdDwcRead(Base, SNPS_UTMI_CTRL5));
    return KdDwcSnpsHsIsRunning(Phy);
}
