/*
 * PROJECT:     ReactOS Qualcomm KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Controller power, clocks and PHY through the kddwc SoC support
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "../kddwc/kddwc.h"

/* Generic timer, running at the rate firmware left in CNTFRQ */
#define KD5143_CNTFRQ_EL0               ARM64_SYSREG(3, 3, 14, 0, 0)
#define KD5143_CNTVCT_EL0               ARM64_SYSREG(3, 3, 14, 0, 2)

/* Mapped register pages, kept for the life of the system */
#define KD5143_MAPPED_PAGES             32

/* The SoC code traces only when this is set, and nothing sets it: phone screens are not used */
PKDDWC_BOOT_PRINT KdDwcBootPrint;

static ULONG64 Kd5143MappedPhysical[KD5143_MAPPED_PAGES];
static PUCHAR Kd5143MappedVirtual[KD5143_MAPPED_PAGES];
static ULONG Kd5143MappedCount;

NTSTATUS
NTAPI
Kd5143PowerUp(
    _In_opt_ PCHAR SocName);

/* SUPPORT FOR THE SOC CODE ***************************************************/

ULONG64
NTAPI
KdDwcMicroseconds(VOID)
{
    ULONG64 Frequency = _ReadStatusReg(KD5143_CNTFRQ_EL0) & 0xFFFFFFFF;
    ULONG64 Count;

    if (Frequency == 0)
        return 0;

    __isb(_ARM64_BARRIER_SY);
    Count = _ReadStatusReg(KD5143_CNTVCT_EL0);
    return (Count / Frequency) * 1000000 + ((Count % Frequency) * 1000000) / Frequency;
}

VOID
NTAPI
KdDwcStall(
    _In_ ULONG Microseconds)
{
    ULONG64 Start = KdDwcMicroseconds();

    while (KdDwcMicroseconds() - Start < Microseconds)
        YieldProcessor();
}

ULONG
NTAPI
KdDwcRead(
    _In_ PUCHAR Base,
    _In_ ULONG Offset)
{
    return READ_REGISTER_ULONG((volatile ULONG *)(Base + Offset));
}

VOID
NTAPI
KdDwcWrite(
    _In_ PUCHAR Base,
    _In_ ULONG Offset,
    _In_ ULONG Value)
{
    WRITE_REGISTER_ULONG((volatile ULONG *)(Base + Offset), Value);
}

VOID
NTAPI
KdDwcModify(
    _In_ PUCHAR Base,
    _In_ ULONG Offset,
    _In_ ULONG Clear,
    _In_ ULONG Set)
{
    KdDwcWrite(Base, Offset, (KdDwcRead(Base, Offset) & ~Clear) | Set);
}

BOOLEAN
NTAPI
KdDwcWaitFor(
    _In_ PUCHAR Base,
    _In_ ULONG Offset,
    _In_ ULONG Mask,
    _In_ ULONG Value,
    _In_ ULONG TimeoutUs)
{
    ULONG64 Start = KdDwcMicroseconds();

    while ((KdDwcRead(Base, Offset) & Mask) != Value)
    {
        if (KdDwcMicroseconds() - Start > TimeoutUs)
            return FALSE;

        YieldProcessor();
    }

    return TRUE;
}

PUCHAR
NTAPI
KdDwcMapRegister(
    _In_ ULONG64 PhysicalAddress)
{
    PHYSICAL_ADDRESS Page;
    PUCHAR Base;
    ULONG i;

    Page.QuadPart = PhysicalAddress & ~(ULONG64)(PAGE_SIZE - 1);
    for (i = 0; i < Kd5143MappedCount; i++)
    {
        if (Kd5143MappedPhysical[i] == (ULONG64)Page.QuadPart)
            return Kd5143MappedVirtual[i] + (PhysicalAddress & (PAGE_SIZE - 1));
    }

    if (Kd5143MappedCount == KD5143_MAPPED_PAGES)
        return NULL;

    Base = KdMapPhysicalMemory64(Page, 1);
    if (Base == NULL)
        return NULL;

    Kd5143MappedPhysical[Kd5143MappedCount] = Page.QuadPart;
    Kd5143MappedVirtual[Kd5143MappedCount] = Base;
    Kd5143MappedCount++;
    return Base + (PhysicalAddress & (PAGE_SIZE - 1));
}

/* POWER UP *******************************************************************/

/**
 * @brief Gives the controller back the votes, clocks and PHY firmware dropped at exit.
 *
 * The Windows module trusts firmware to leave the controller running and only
 * applies the DBG2 fixups. Firmware on these phones drops the bus votes and the
 * clocks when it exits, so the kddwc SoC code brings them back first. An SoC it
 * does not know is left as firmware left it.
 *
 * @param[in] SocName
 * The DWCSOC option, or NULL to pick the SoC from the ACPI tables.
 */
NTSTATUS
NTAPI
Kd5143PowerUp(
    _In_opt_ PCHAR SocName)
{
    const KDDWC_PLATFORM *Platform;
    PUCHAR Core, Glue;
    ULONG Id;

    Platform = KdDwcFindPlatform(NULL, SocName);
    if (Platform == NULL)
        return STATUS_SUCCESS;

    if (Platform->Rpmh != NULL && !KdDwcVoteRpmh(Platform->Rpmh))
        KdDwcTrace("some RPMh votes did not go through\n");

    /* Without its clocks the core would stall the bus on the first access */
    if (!Platform->PowerUp(Platform))
        return STATUS_DEVICE_NOT_READY;

    Core = KdDwcMapRegister(Platform->CoreBase + KDDWC_CORE_PAGE_OFFSET);
    Glue = KdDwcMapRegister(Platform->CoreBase + KDDWC_GLUE_PAGE_OFFSET);
    if (Core == NULL || Glue == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Core -= (Platform->CoreBase + KDDWC_CORE_PAGE_OFFSET) & (PAGE_SIZE - 1);
    Glue -= (Platform->CoreBase + KDDWC_GLUE_PAGE_OFFSET) & (PAGE_SIZE - 1);

    /* With no SuperSpeed PHY behind it, the pipe side of the core runs from the UTMI clock */
    KdDwcModify(Glue, QSCR_GENERAL_CFG, 0, QSCR_GENERAL_CFG_PIPE_CLK_GATE);
    KdDwcRead(Glue, QSCR_GENERAL_CFG);
    KdDwcStall(100);
    KdDwcModify(Glue, QSCR_GENERAL_CFG, 0, QSCR_GENERAL_CFG_UTMI_AS_PIPE | QSCR_GENERAL_CFG_PHYSTATUS_SW);
    KdDwcStall(100);
    KdDwcModify(Glue, QSCR_GENERAL_CFG, QSCR_GENERAL_CFG_PIPE_CLK_GATE, 0);

    Id = KdDwcRead(Core, DWC_GSNPSID);
    if ((Id & 0xFFFF0000) != 0x55330000 && (Id & 0xFFFF0000) != 0x33310000)
        return STATUS_DEVICE_DOES_NOT_EXIST;

    /* The PHY comes up with the core holding it awake */
    KdDwcModify(Core, DWC_GUSB3PIPECTL, DWC_GUSB3PIPECTL_UX_EXIT_PX | DWC_GUSB3PIPECTL_SUSPHY, 0);
    KdDwcModify(Core, DWC_GUSB2PHYCFG, DWC_GUSB2PHYCFG_SUSPEND, 0);

    if (Platform->StartPhy != NULL && !Platform->StartPhy(Platform))
        return STATUS_DEVICE_NOT_READY;

    return STATUS_SUCCESS;
}
