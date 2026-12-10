/*
 * PROJECT:         ReactOS HAL
 * LICENSE:         GPL - See COPYING in the top level directory
 * FILE:            hal/halx86/generic/reboot.c
 * PURPOSE:         Reboot functions
 * PROGRAMMERS:     Alex Ionescu (alex.ionescu@reactos.org)
 *                  Eric Kohl
 */

/* INCLUDES ******************************************************************/

#include <hal.h>

/* GLOBALS *******************************************************************/

/* Microseconds the reset path waits on the CMOS lock before going on without it */
#define HALP_REBOOT_LOCK_WAIT_US    1000

/* PRIVATE FUNCTIONS *********************************************************/

/**
 * @brief
 * Takes the CMOS lock for the reset path. A holder that never lets go,
 * such as a processor that died with it, must not keep the machine up.
 */
static
VOID
HalpTakeCmosLockForReboot(VOID)
{
    ULONG Waited;
    KIRQL OldIrql;

    /* Callers may come in at PASSIVE_LEVEL, and the machine is going down anyway */
    KeRaiseIrql(HIGH_LEVEL, &OldIrql);
    _disable();

    for (Waited = 0; Waited < HALP_REBOOT_LOCK_WAIT_US; Waited++)
    {
        if (KeTryToAcquireSpinLockAtDpcLevel(&HalpSystemHardwareLock))
            return;

        YieldProcessor();
        KeStallExecutionProcessor(1);
    }
}

DECLSPEC_NORETURN
VOID
HalpReboot(VOID)
{
    PHYSICAL_ADDRESS PhysicalAddress;
    UCHAR Data;
    PVOID ZeroPageMapping;

    /* The warm boot flag only means something to a BIOS */
    if (!HalBootViaEfi)
    {
        PhysicalAddress.QuadPart = 0;
        ZeroPageMapping = HalpMapPhysicalMemory64(PhysicalAddress, 1);
        if (ZeroPageMapping)
            ((PUSHORT)ZeroPageMapping)[0x239] = 0x1234;
    }

    /* Lock CMOS Access (and disable interrupts) */
    HalpTakeCmosLockForReboot();

    /* Setup control register B */
    WRITE_PORT_UCHAR((PUCHAR)0x70, 0x0B);
    KeStallExecutionProcessor(1);

    /* Read periodic register and clear the interrupt enable */
    Data = READ_PORT_UCHAR((PUCHAR)0x71);
    WRITE_PORT_UCHAR((PUCHAR)0x71, Data & ~0x40);
    KeStallExecutionProcessor(1);

    /* Setup control register A */
    WRITE_PORT_UCHAR((PUCHAR)0x70, 0x0A);
    KeStallExecutionProcessor(1);

    /* Read divider rate and reset it */
    Data = READ_PORT_UCHAR((PUCHAR)0x71);
    WRITE_PORT_UCHAR((PUCHAR)0x71, (Data & ~0x9) | 0x06);
    KeStallExecutionProcessor(1);

    /* Reset neutral CMOS address */
    WRITE_PORT_UCHAR((PUCHAR)0x70, 0x15);
    KeStallExecutionProcessor(1);

    /* Flush write buffers and send the reset command, a second time if the first was lost */
    KeFlushWriteBuffer();
    HalpWriteResetCommand();
    HalpWriteResetCommand();

    /* Halt the CPU */
    for (;;)
        __halt();
}

/* PUBLIC FUNCTIONS **********************************************************/

#ifndef _MINIHAL_
/*
 * @implemented
 */
VOID
NTAPI
HalReturnToFirmware(
    _In_ FIRMWARE_REENTRY Action)
{
    switch (Action)
    {
        case HalPowerDownRoutine:
        {
            /* Soft off first, a machine that stays on gets reset instead */
            HalpPowerOffMachine();
            break;
        }

        case HalHaltRoutine:
        case HalRestartRoutine:
        case HalRebootRoutine:
            break;

        default:
        {
            DbgPrint("HalReturnToFirmware called!\n");
            DbgBreakPoint();
            break;
        }
    }

    /* The display is left alone, its device may already be in D3 */
    HalpReboot();
}
#endif // _MINIHAL_

/* EOF */
