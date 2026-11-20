/*
 * PROJECT:     uACPI-NT
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     uACPI interpreter bring up and teardown
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <uacpint.h>
#include <uacpi/notify.h>
#include <uacpi/tables.h>
#include <uacpi/registers.h>
#include <uacpi/acpi.h>
#define NDEBUG
#include <debug.h>

/* Runs at DISPATCH_LEVEL from the SCI DPC or at PASSIVE_LEVEL from a work item */
static
uacpi_status
UacpiNtGlobalNotify(
    _In_opt_ uacpi_handle Context,
    _In_ uacpi_namespace_node *Node,
    _In_ uacpi_u64 Value)
{
    UNREFERENCED_PARAMETER(Context);

    DPRINT("uACPI-NT: Notify(%.4s, 0x%I64X)\n", uacpi_namespace_node_name(Node).text, Value);
    UacpiNtRouteNotify(Node, (ULONG)Value);
    return UACPI_STATUS_OK;
}

static
VOID
NTAPI
UacpiNtInstallEventHandlers(
    _In_ PUACPINT_FDO Fdo)
{
    uacpi_status UacpiStatus;

    /* A handler on the root sees notifies for every node */
    UacpiStatus = uacpi_install_notify_handler(uacpi_namespace_root(), UacpiNtGlobalNotify, NULL);
    if (uacpi_unlikely_error(UacpiStatus))
        DPRINT1("uACPI-NT: global Notify handler failed: %s\n",
                uacpi_status_to_string(UacpiStatus));
    else
        DPRINT("uACPI-NT: global Notify handler installed\n");

    /* The resource hub must be bound before enumeration, failure is not fatal */
    UacpiNtConnectResourceHub();
    UacpiNtSerialBusInit();

    UacpiNtFixedButtonInit(Fdo);
}

/* Status bits of the fixed events, written back to clear them */
#define UACPINT_PM1_STATUS_BITS (ACPI_PM1_STS_TMR_STS_MASK | \
                                 ACPI_PM1_STS_BM_STS_MASK | \
                                 ACPI_PM1_STS_GBL_STS_MASK | \
                                 ACPI_PM1_STS_PWRBTN_STS_MASK | \
                                 ACPI_PM1_STS_SLPBTN_STS_MASK | \
                                 ACPI_PM1_STS_RTC_STS_MASK | \
                                 ACPI_PM1_STS_PCIEXP_WAKE_STS_MASK | \
                                 ACPI_PM1_STS_WAKE_STS_MASK)

/* Clears one FADT GPE block, half of the block is status and each byte covers 8 GPEs */
static
VOID
NTAPI
UacpiNtClearGpeBlock(
    _In_ BOOLEAN Present,
    _In_ UCHAR BlockLength,
    _In_ ULONG Base)
{
    ULONG Count;
    ULONG Index;

    if (!Present || BlockLength < 2)
        return;

    Count = (BlockLength / 2) * 8;
    for (Index = 0; Index < Count; Index++)
        uacpi_clear_gpe(NULL, (uacpi_u16)(Base + Index));
}

uacpi_status
NTAPI
UacpiNtClearAllEvents(VOID)
{
    struct acpi_fadt *Fadt;
    uacpi_status UacpiStatus;

    UacpiStatus = uacpi_table_fadt(&Fadt);
    if (uacpi_unlikely_error(UacpiStatus) || !Fadt)
        return UacpiStatus;

    /* Hardware reduced platforms have no fixed events or FADT GPE blocks */
    if (Fadt->flags & ACPI_HW_REDUCED_ACPI)
        return UACPI_STATUS_OK;

    UacpiStatus = uacpi_write_register(UACPI_REGISTER_PM1_STS, UACPINT_PM1_STATUS_BITS);
    if (uacpi_unlikely_error(UacpiStatus))
        return UacpiStatus;

    UacpiNtClearGpeBlock(Fadt->x_gpe0_blk.address || Fadt->gpe0_blk, Fadt->gpe0_blk_len, 0);
    UacpiNtClearGpeBlock(Fadt->x_gpe1_blk.address || Fadt->gpe1_blk, Fadt->gpe1_blk_len,
                         Fadt->gpe1_base);
    return UACPI_STATUS_OK;
}

/* Masks every GPE and clears pending events so a level SCI cannot storm */
static
VOID
NTAPI
UacpiNtQuiesceEvents(VOID)
{
    uacpi_status UacpiStatus;

    UacpiStatus = uacpi_disable_all_gpes();
    if (uacpi_unlikely_error(UacpiStatus))
        DPRINT1("uACPI-NT: disabling GPEs failed: %s\n", uacpi_status_to_string(UacpiStatus));

    UacpiStatus = UacpiNtClearAllEvents();
    if (uacpi_unlikely_error(UacpiStatus))
        DPRINT1("uACPI-NT: clearing events failed: %s\n", uacpi_status_to_string(UacpiStatus));
}

NTSTATUS
NTAPI
UacpiNtBringUpInterpreter(
    _In_ PUACPINT_FDO Fdo)
{
    uacpi_status UacpiStatus;
    NTSTATUS Status;

    PAGED_CODE();

    /* uACPI may schedule work and signal from here on */
    UacpiNtHostDeferInitialize();

    /* Enter ACPI mode and honor _OSI */
    UacpiStatus = uacpi_initialize(0);
    if (uacpi_unlikely_error(UacpiStatus))
    {
        DPRINT1("uACPI-NT: uacpi_initialize failed: %s\n", uacpi_status_to_string(UacpiStatus));
        return STATUS_UNSUCCESSFUL;
    }

    /* GPIO regions must have their handler before they exist, so no _REG runs early */
    UacpiNtGpioRegionInit();

    /* Loads the DSDT and SSDTs, the SCI is recorded here */
    UacpiStatus = uacpi_namespace_load();
    if (uacpi_unlikely_error(UacpiStatus))
    {
        DPRINT1("uACPI-NT: uacpi_namespace_load failed: %s\n", uacpi_status_to_string(UacpiStatus));
        return STATUS_UNSUCCESSFUL;
    }

    UacpiNtHalPmHandshake();
    UacpiNtIrqLibInitialize();
    UacpiNtResInitialize();
    UacpiNtQuiesceEvents();

    /* The SCI needs IrqLib and has to be up before any GPE is enabled */
    Status = UacpiNtHostConnectSci();
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("uACPI-NT: SCI connect failed 0x%lx\n", Status);
        return Status;
    }

    UacpiNtHalStartPmTimer();

    /* _INI methods often read the EC */
    UacpiNtEcInitialize();

    UacpiStatus = uacpi_namespace_initialize();
    if (uacpi_unlikely_error(UacpiStatus))
    {
        DPRINT1("uACPI-NT: uacpi_namespace_initialize failed: %s\n",
                uacpi_status_to_string(UacpiStatus));
        return STATUS_UNSUCCESSFUL;
    }

    /* Drivers that tell SoC revisions apart read these, firmware patches them at boot */
    {
        static const char *const Names[] = { "\\_SB.SOID", "\\_SB.SIDV", "\\_SB.SVMJ", "\\_SB.SVMI", "\\_SB.SDFE" };
        uacpi_u64 Value;
        ULONG Index;

        for (Index = 0; Index < RTL_NUMBER_OF(Names); Index++)
        {
            if (uacpi_likely_success(uacpi_eval_simple_integer(NULL, Names[Index], &Value)))
                DPRINT1("uACPI-NT: %s = 0x%I64x\n", Names[Index], Value);
        }
    }

    /* The display driver programs whatever panel GPU0._ROM describes */
    {
        uacpi_namespace_node *Gpu;
        uacpi_object *Args[3], *Result = NULL;
        uacpi_object_array ArgList;
        uacpi_data_view View;
        const char *Name, *End;

        if (uacpi_likely_success(uacpi_namespace_node_find(NULL, "\\_SB.GPU0", &Gpu)))
        {
            Args[0] = uacpi_object_create_integer(0);
            Args[1] = uacpi_object_create_integer(0x200);
            Args[2] = uacpi_object_create_integer(0x8010);
            ArgList.objects = Args;
            ArgList.count = 3;
            if (Args[0] && Args[1] && Args[2] &&
                uacpi_likely_success(uacpi_eval_typed(Gpu, "_ROM", &ArgList, UACPI_OBJECT_BUFFER_BIT, &Result)) &&
                uacpi_likely_success(uacpi_object_get_string_or_buffer(Result, &View)))
            {
                Name = strstr(View.const_text, "<PanelDescription>");
                End = Name ? strstr(Name, "</PanelDescription>") : NULL;
                if (Name && End)
                    DPRINT1("uACPI-NT: GPU0 panel '%.*s'\n", (int)(End - Name - 18), Name + 18);
                else
                    DPRINT1("uACPI-NT: GPU0 _ROM has no panel description\n");
            }
            if (Result)
                uacpi_object_unref(Result);
            if (Args[0])
                uacpi_object_unref(Args[0]);
            if (Args[1])
                uacpi_object_unref(Args[1]);
            if (Args[2])
                uacpi_object_unref(Args[2]);
        }
    }

    UacpiNtPlatformOscNegotiate();
    UacpiNtPowerResInit();

    /* Handlers go in first, a GPE firing during install can deadlock */
    UacpiNtInstallEventHandlers(Fdo);

    /*
     * Wake GPEs are marked per device on WAIT_WAKE, not here. A failure only costs the
     * runtime GPE methods, the namespace still serves every device.
     */
    UacpiStatus = uacpi_finalize_gpe_initialization();
    if (uacpi_unlikely_error(UacpiStatus))
    {
        DPRINT1("uACPI-NT: uacpi_finalize_gpe_initialization failed: %s\n",
                uacpi_status_to_string(UacpiStatus));
    }

    UacpiNtRegisterFirmwareTables(Fdo->Shared.Self->DriverObject);

    Fdo->InterpreterReady = TRUE;
    DPRINT("uACPI-NT: interpreter up\n");
    return STATUS_SUCCESS;
}

/* Everything that can still reach uACPI goes first, then its whole state is reset */
VOID
NTAPI
UacpiNtTearDownInterpreter(
    _In_ PUACPINT_FDO Fdo)
{
    PAGED_CODE();

    UacpiNtMsiDiagDisarm();
    UacpiNtUnregisterFirmwareTables(Fdo->Shared.Self->DriverObject);
    Fdo->InterpreterReady = FALSE;

    if (GlobalAcpiFdo == Fdo)
        GlobalAcpiFdo = NULL;

    /* Disconnects the SCI and drains pending work before the namespace is freed */
    uacpi_state_reset();
}
