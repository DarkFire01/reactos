/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Bind records shared by the UMDF driver stub, the host and class extensions
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <wudfloader.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The framework's private fxldr.h and wdfldr.h carry the same records; include those first if both are needed */
#ifndef __FXLDR_H__

typedef struct _WDF_VERSION
{
    ULONG Major;
    ULONG Minor;
    ULONG Build;
} WDF_VERSION;

typedef struct _WDF_BIND_INFO
{
    ULONG Size;
    PWCHAR Component;
    WDF_VERSION Version;
    ULONG FuncCount;
    VOID (NTAPI **FuncTable)(VOID);
    PVOID Module;
} WDF_BIND_INFO, *PWDF_BIND_INFO;

/* Size is set to sizeof(WDF_BIND_INFO2) so the framework knows the pointers follow */
typedef struct _WDF_BIND_INFO2
{
    WDF_BIND_INFO V1;
    ULONG *MinimumVersionRequired;
    BOOLEAN *ClientVersionHigherThanFramework;
    ULONG *FuncCountPtr;
    ULONG *StructCountPtr;
    size_t **StructTable;
} WDF_BIND_INFO2, *PWDF_BIND_INFO2;

#endif /* __FXLDR_H__ */

/* Called by the stub in place of VersionBindClass when the class bind record names it */
typedef
NTSTATUS
(NTAPI *PFN_WUDF_CLIENT_BIND_CLASS)(
    _In_ PFN_WUDF_VERSION_BIND_CLASS BindFunction,
    _In_ PVOID Context,
    _In_ struct _WDF_BIND_INFO *BindInfo,
    _In_ PVOID *ComponentGlobals,
    _In_ struct _WDF_CLASS_BIND_INFO *ClassBindInfo);

typedef
VOID
(NTAPI *PFN_WUDF_CLIENT_UNBIND_CLASS)(
    _In_ PFN_WUDF_VERSION_UNBIND_CLASS UnbindFunction,
    _In_ PVOID Context,
    _In_ struct _WDF_BIND_INFO *BindInfo,
    _In_ PVOID *ComponentGlobals,
    _In_ struct _WDF_CLASS_BIND_INFO *ClassBindInfo);

#ifndef __WDFLDR_H__

typedef
NTSTATUS
(NTAPI *PFN_CLASS_LIBRARY_INIT)(VOID);

typedef
VOID
(NTAPI *PFN_CLASS_LIBRARY_DEINIT)(VOID);

typedef
NTSTATUS
(NTAPI *PFN_CLASS_LIBRARY_BIND_CLIENT)(
    _In_ struct _WDF_CLASS_BIND_INFO *ClassBindInfo,
    _In_ PVOID *ComponentGlobals);

typedef
VOID
(NTAPI *PFN_CLASS_LIBRARY_UNBIND_CLIENT)(
    _In_ struct _WDF_CLASS_BIND_INFO *ClassBindInfo,
    _In_ PVOID *ComponentGlobals);

typedef struct _WDF_CLASS_VERSION
{
    ULONG Major;
    ULONG Minor;
    ULONG Build;
} WDF_CLASS_VERSION, *PWDF_CLASS_VERSION;

/* 80 bytes on x64 */
typedef struct _WDF_CLASS_BIND_INFO
{
    ULONG Size;
    PWCHAR ClassName;
    WDF_CLASS_VERSION Version;
    VOID (NTAPI **FunctionTable)(VOID);
    ULONG FunctionTableCount;
    PVOID ClassBindInfo;
    PFN_WUDF_CLIENT_BIND_CLASS ClientBindClass;
    PFN_WUDF_CLIENT_UNBIND_CLASS ClientUnbindClass;
    PVOID ClassModule;
} WDF_CLASS_BIND_INFO, *PWDF_CLASS_BIND_INFO;

typedef struct _WDF_CLASS_LIBRARY_INFO
{
    ULONG Size;
    WDF_CLASS_VERSION Version;
    PFN_CLASS_LIBRARY_INIT ClassLibraryInitialize;
    PFN_CLASS_LIBRARY_DEINIT ClassLibraryDeinitialize;
    PFN_CLASS_LIBRARY_BIND_CLIENT ClassLibraryBindClient;
    PFN_CLASS_LIBRARY_UNBIND_CLIENT ClassLibraryUnbindClient;
} WDF_CLASS_LIBRARY_INFO, *PWDF_CLASS_LIBRARY_INFO;

#endif /* __WDFLDR_H__ */

/* The long class record: the base record plus pointers to the client's version globals, 120 bytes on x64 */
typedef struct _WUDF_CLASS_BIND_INFO_V2
{
    WDF_CLASS_BIND_INFO V1;
    ULONG *MinimumVersionRequired;
    BOOLEAN *ClientVersionHigherThanFramework;
    ULONG *FuncCountPtr;
    ULONG *StructCountPtr;
    size_t **StructTable;
} WUDF_CLASS_BIND_INFO_V2, *PWUDF_CLASS_BIND_INFO_V2;

#ifndef __WDFLDR_H__
/* The stub saves WUDF_LOADER_INTERFACE.RegisterClassLibrary here before DriverEntry runs */
extern PFN_WUDF_REGISTER_CLASS_LIBRARY WdfRegisterClassLibrary;
#endif

#ifdef __cplusplus
}
#endif
