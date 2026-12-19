/*
 * PROJECT:     ReactOS Indirect Display Driver Class Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Client side globals and class bind record for IddCx drivers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H
#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <wingdi.h>
#include <objbase.h>
#undef WIN32_NO_STATUS

#include <wdmdefs.h>
#include <wdf.h>
#include <wudfbind.h>

#define IDD_STUB
#include <IddCx.h>

PFN_IDD_CX IddFunctions[IddFunctionTableNumEntries];
PIDD_DRIVER_GLOBALS IddDriverGlobals;

BOOLEAN IddClientVersionHigherThanFramework;
ULONG IddFunctionCount;
ULONG IddStructureCount;
WDF_STRUCT_INFO IddStructures;
PCWSTR IddFrameworkExtensionName = L"IddCx";

static WCHAR IddStubClassName[] = L"IddCx";

/* The UMDF driver stub walks ".kmdfclassbind" and hands this record to the host */
#if defined(__GNUC__)
#define IDD_STUB_SECTION __attribute__((section(".kmdfclassbind$b"), used, aligned(sizeof(PVOID))))
#else
#pragma section(".kmdfclassbind$b", read, write)
#define IDD_STUB_SECTION __declspec(allocate(".kmdfclassbind$b"))
#endif

EXTERN_C IDD_STUB_SECTION WUDF_CLASS_BIND_INFO_V2 IddClassBindInfo =
{
    {
        sizeof(WUDF_CLASS_BIND_INFO_V2),
        IddStubClassName,
        { IDDCX_VERSION_MAJOR, IDDCX_VERSION_MINOR, 0 },
        (VOID (NTAPI **)(VOID))IddFunctions,
        IddFunctionTableNumEntries,
        &IddDriverGlobals,
        NULL,
        NULL,
        NULL
    },
    &IddMinimumVersionRequired,
    &IddClientVersionHigherThanFramework,
    &IddFunctionCount,
    &IddStructureCount,
    &IddStructures
};

/* Keep the record when the linker drops unreferenced data */
#if defined(_MSC_VER)
#if defined(_M_IX86)
#pragma comment(linker, "/include:_IddClassBindInfo")
#else
#pragma comment(linker, "/include:IddClassBindInfo")
#endif
#endif
