/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     NetAdapterCx client binding for drivers built in tree
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

/*
 * The descriptor below lands in .kmdfclassbind, which wdfdriverentry walks to
 * bind the class before the client's DriverEntry and unbind it at unload.
 */

#define NET_STUB

#include <ntddk.h>
#include <wdf.h>
#include <netadaptercx.h>
#include <wdfldr.h>

#ifndef NET_VERSION_MAJOR
#error NET_VERSION_MAJOR is not defined
#endif
#ifndef NET_VERSION_MINOR
#error NET_VERSION_MINOR is not defined
#endif

PNET_DRIVER_GLOBALS NetDriverGlobals;
NETFUNC NetFunctions[NetFunctionTableNumEntries];

/* Bound with the original layout, so the framework never trims these tables */
BOOLEAN NetClientVersionHigherThanFramework = FALSE;
ULONG NetFunctionCount = NetFunctionTableNumEntries;
ULONG NetStructureCount = NET_STRUCTURE_TABLE_NUM_ENTRIES;
WDF_STRUCT_INFO NetStructures = NULL;
PCWSTR NetFrameworkExtensionName = L"NetAdapterCx";

#if defined(__GNUC__)
#define NET_CLASS_BIND_SECTION __attribute__((section(".kmdfclassbind$b"), used, aligned(4)))
#else
#pragma section(".kmdfclassbind$b", read, write)
#define NET_CLASS_BIND_SECTION __declspec(allocate(".kmdfclassbind$b"))
#endif

NET_CLASS_BIND_SECTION WDF_CLASS_BIND_INFO NetClassBindInfo =
{
    sizeof(WDF_CLASS_BIND_INFO),
    (PWCHAR)L"NetAdapterCx",
    { NET_VERSION_MAJOR, NET_VERSION_MINOR, 0 },
    (VOID (NTAPI **)(VOID))NetFunctions,
    NetFunctionTableNumEntries,
    &NetDriverGlobals,
    NULL,
    NULL,
    NULL
};
