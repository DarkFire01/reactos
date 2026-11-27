/*
 * PROJECT:     ReactOS WiFiCx
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Binding to NetAdapterCx as its WiFi media extension
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/*
 * A media extension needs the 2.6 entries the public 2.4 stub leaves out,
 * so the class is bound here with the whole table.
 */

#define NET_STUB

#include <ntddk.h>
#include <wdf.h>
#include <netadaptercx.h>
#include "../netadaptercx/reactos/inc/wdfcx.h"
#include <wdfldr.h>
#include "../netadaptercx/reactos/inc/netfuncenum.h"

PNET_DRIVER_GLOBALS NetDriverGlobals;
NETFUNC NetFunctions[NetFunctionTableNumEntriesAll];

BOOLEAN NetClientVersionHigherThanFramework = FALSE;
ULONG NetFunctionCount = NetFunctionTableNumEntriesAll;
ULONG NetStructureCount = NET_STRUCTURE_TABLE_NUM_ENTRIES_ALL;
WDF_STRUCT_INFO NetStructures = NULL;
PCWSTR NetFrameworkExtensionName = L"NetAdapterCx";

/* 2.6 is the oldest NetAdapterCx with the media extension entries */
static ULONG WxNetMinimumVersion = 6;

#if defined(__GNUC__)
#define WX_CLASS_BIND_SECTION __attribute__((section(".kmdfclassbind$b"), used, aligned(4)))
#else
#pragma section(".kmdfclassbind$b", read, write)
#define WX_CLASS_BIND_SECTION __declspec(allocate(".kmdfclassbind$b"))
#endif

/* The long form, so NetAdapterCx fills in what it has of the table */
WX_CLASS_BIND_SECTION WDF_CLASS_BIND_INFO2 WxNetClassBindInfo =
{
    {
        sizeof(WDF_CLASS_BIND_INFO2),
        (PWCHAR)L"NetAdapterCx",
        { 2, 6, 0 },
        (VOID (NTAPI **)(VOID))NetFunctions,
        NetFunctionTableNumEntriesAll,
        &NetDriverGlobals,
        NULL,
        NULL,
        NULL
    },
    &WxNetMinimumVersion,
    &NetClientVersionHigherThanFramework,
    &NetFunctionCount,
    &NetStructureCount,
    &NetStructures
};
