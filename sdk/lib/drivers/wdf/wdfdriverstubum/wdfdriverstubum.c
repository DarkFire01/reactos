/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Driver stub that binds a UMDF 2 driver to the framework and its class extensions
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H
#include <windef.h>
#include <winbase.h>
#undef WIN32_NO_STATUS

#include <wdmdefs.h>
#include <wdf.h>
#include <wudfbind.h>

#define FX_STUB_COMPONENT L"WUDFx02000"

/* Supplied by the driver this library is linked into */
NTSTATUS
NTAPI
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath);

/* wdf.h defines this as selectany in each driver source file */
extern ULONG WdfMinimumVersionRequired;

const WDFFUNC *WdfFunctions;
PWDF_DRIVER_GLOBALS WdfDriverGlobals;
PFN_WUDF_REGISTER_CLASS_LIBRARY WdfRegisterClassLibrary;

BOOLEAN WdfClientVersionHigherThanFramework;
ULONG WdfFunctionCount;
ULONG WdfStructureCount;
WDF_STRUCT_INFO WdfStructures;

static ULONG FxStubDbgPrintOn;

static WDF_BIND_INFO2 FxStubBindInfo =
{
    {
        sizeof(WDF_BIND_INFO2),
        FX_STUB_COMPONENT,
        { __WUDF_MAJOR_VERSION, __WUDF_MINOR_VERSION, 0 },
        WdfFunctionTableNumEntries,
        (VOID (NTAPI **)(VOID))&WdfFunctions,
        NULL
    },
    &WdfMinimumVersionRequired,
    &WdfClientVersionHigherThanFramework,
    &WdfFunctionCount,
    &WdfStructureCount,
    &WdfStructures
};

/*
 * Class extension clients put their WDF_CLASS_BIND_INFO records in ".kmdfclassbind$b".
 * The linker sorts the section by suffix, so these two markers bracket every record.
 */
#if defined(__GNUC__)
#define FX_STUB_SECTION(_Name_) __attribute__((section(_Name_), used, aligned(sizeof(PVOID))))
#else
#pragma section(".kmdfclassbind$a", read, write)
#pragma section(".kmdfclassbind$c", read, write)
#define FX_STUB_SECTION(_Name_) __declspec(allocate(_Name_))
#endif

FX_STUB_SECTION(".kmdfclassbind$a") static PVOID FxStubClassBindStart = NULL;
FX_STUB_SECTION(".kmdfclassbind$c") static PVOID FxStubClassBindEnd = NULL;

/* The 120 byte record adds five pointers to the client's version globals */
#define FX_STUB_CLASS_BIND_SIZE_V1 sizeof(WDF_CLASS_BIND_INFO)
#define FX_STUB_CLASS_BIND_SIZE_V2 (sizeof(WDF_CLASS_BIND_INFO) + 5 * sizeof(PVOID))

#define FX_STUB_TRACE(...) \
    do \
    { \
        if (FxStubDbgPrintOn) \
            DbgPrintEx(DPFLTR_DEFAULT_ID, DPFLTR_INFO_LEVEL, __VA_ARGS__); \
    } while (0)

/**
 * @brief
 * Checks that a class bind record has a known size and ends before the end marker.
 */
static
BOOLEAN
FxStubIsClassRecord(
    _In_ PWDF_CLASS_BIND_INFO Entry,
    _In_ PUCHAR End)
{
    PUCHAR Base = (PUCHAR)Entry;

    if (Entry->Size == FX_STUB_CLASS_BIND_SIZE_V1)
        return (Base + FX_STUB_CLASS_BIND_SIZE_V1) <= End;

    if (Entry->Size == FX_STUB_CLASS_BIND_SIZE_V2)
        return (Base + FX_STUB_CLASS_BIND_SIZE_V2) <= End;

    return FALSE;
}

/**
 * @brief
 * Binds every class extension this driver declared a record for.
 *
 * @param[in] Loader
 * The loader interface the host passed to FxDriverEntryUm.
 *
 * @param[in] Context
 * The host context passed back to the loader routines.
 *
 * @return
 * STATUS_SUCCESS, STATUS_INVALID_IMAGE_FORMAT for a malformed section, or the
 * status of the first bind that failed.
 */
static
NTSTATUS
FxStubBindClasses(
    _In_ PWUDF_LOADER_INTERFACE Loader,
    _In_ PVOID Context)
{
    PWDF_CLASS_BIND_INFO Entry;
    PULONG_PTR Cursor;
    PULONG_PTR End;
    NTSTATUS Status = STATUS_SUCCESS;

    Cursor = (PULONG_PTR)&FxStubClassBindStart + 1;
    End = (PULONG_PTR)&FxStubClassBindEnd;

    if ((PULONG_PTR)&FxStubClassBindStart > End)
    {
        DbgPrintEx(DPFLTR_DEFAULT_ID, DPFLTR_ERROR_LEVEL,
                   "FxStubBindClasses: class bind markers are out of order\n");
        return STATUS_INVALID_IMAGE_FORMAT;
    }

    for (;;)
    {
        /* The linker may pad between contributions with zeroes */
        while ((Cursor + 1) <= End && *Cursor == 0)
            Cursor++;

        if (Cursor >= End)
            return Status;

        Entry = (PWDF_CLASS_BIND_INFO)Cursor;
        if (!FxStubIsClassRecord(Entry, (PUCHAR)End))
        {
            DbgPrintEx(DPFLTR_DEFAULT_ID, DPFLTR_ERROR_LEVEL,
                       "FxStubBindClasses: bad class bind record at %p\n", Entry);
            return STATUS_INVALID_IMAGE_FORMAT;
        }

        if (Entry->ClientBindClass != NULL)
        {
            Status = Entry->ClientBindClass(Loader->VersionBindClass,
                                            Context,
                                            &FxStubBindInfo.V1,
                                            (PVOID *)WdfDriverGlobals,
                                            Entry);
        }
        else
        {
            Status = Loader->VersionBindClass(Context,
                                              &FxStubBindInfo.V1,
                                              (PVOID *)WdfDriverGlobals,
                                              Entry);
        }

        if (!NT_SUCCESS(Status))
        {
            DbgPrintEx(DPFLTR_DEFAULT_ID, DPFLTR_ERROR_LEVEL,
                       "FxStubBindClasses: class %S failed to bind, 0x%lx\n",
                       Entry->ClassName, Status);
            return Status;
        }

        Cursor = (PULONG_PTR)((PUCHAR)Entry + Entry->Size);
    }
}

/**
 * @brief
 * Driver image entry point the host calls after loading a UMDF 2 driver.
 *
 * Unbinding is left to the host, which unbinds the classes and the framework
 * when it releases the module.
 *
 * @param[in] LoaderInterface
 * WUDF_LOADER_INTERFACE from the host.
 *
 * @param[in] Context
 * Host context passed back to the loader routines.
 *
 * @param[in] DriverObject
 * The user mode driver object.
 *
 * @param[in] RegistryPath
 * The driver's service key path.
 *
 * @return
 * STATUS_SUCCESS or a failure from binding or from DriverEntry.
 */
__declspec(dllexport)
NTSTATUS
FxDriverEntryUm(
    _In_ PVOID LoaderInterface,
    _In_ PVOID Context,
    _In_ PVOID DriverObject,
    _In_ PUNICODE_STRING RegistryPath)
{
    PWUDF_LOADER_INTERFACE Loader = (PWUDF_LOADER_INTERFACE)LoaderInterface;
    NTSTATUS Status;

    if (Loader == NULL || Loader->Size < sizeof(*Loader))
    {
        DbgPrintEx(DPFLTR_DEFAULT_ID, DPFLTR_ERROR_LEVEL,
                   "FxDriverEntryUm: invalid loader interface 0x%lx\n", STATUS_INVALID_PARAMETER);
        return STATUS_INVALID_PARAMETER;
    }

    FxStubDbgPrintOn = Loader->WudfLdrDiags.DiagFlagsByName.DbgPrintOn;
    FX_STUB_TRACE("FxDriverEntryUm: driver object %p\n", DriverObject);

    WdfRegisterClassLibrary = Loader->RegisterClassLibrary;

    Status = Loader->VersionBind(Context, &FxStubBindInfo.V1, (PVOID **)&WdfDriverGlobals);
    if (!NT_SUCCESS(Status))
    {
        FX_STUB_TRACE("FxDriverEntryUm: VersionBind failed 0x%lx\n", Status);
        return Status;
    }

    Status = FxStubBindClasses(Loader, Context);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = DriverEntry((PDRIVER_OBJECT)DriverObject, RegistryPath);
    if (!NT_SUCCESS(Status))
    {
        DbgPrintEx(DPFLTR_DEFAULT_ID, DPFLTR_ERROR_LEVEL,
                   "FxDriverEntryUm: DriverEntry failed 0x%lx for %wZ\n", Status, RegistryPath);
        return Status;
    }

    FX_STUB_TRACE("FxDriverEntryUm: driver object %p is running\n", DriverObject);
    return STATUS_SUCCESS;
}
