/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Loader interfaces the host passes to drivers and to the framework
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#ifdef __cplusplus
extern "C" {
struct IWudfHost;
struct IUMDFPlatform;
#else
typedef struct IWudfHost IWudfHost;
typedef struct IUMDFPlatform IUMDFPlatform;
#endif

struct _WDF_BIND_INFO;
struct _WDF_CLASS_BIND_INFO;
struct _WDF_CLASS_LIBRARY_INFO;
struct _WDF_LIBRARY_INFO;

typedef
NTSTATUS
(NTAPI *PFN_WUDF_VERSION_BIND)(
    _In_ PVOID Context,
    _In_ struct _WDF_BIND_INFO *BindInfo,
    _Out_ PVOID **ComponentGlobals);

typedef
NTSTATUS
(NTAPI *PFN_WUDF_VERSION_UNBIND)(
    _In_ PVOID Context,
    _In_ struct _WDF_BIND_INFO *BindInfo,
    _In_ PVOID *ComponentGlobals);

typedef
NTSTATUS
(NTAPI *PFN_WUDF_VERSION_BIND_CLASS)(
    _In_ PVOID Context,
    _In_ struct _WDF_BIND_INFO *BindInfo,
    _In_ PVOID *ComponentGlobals,
    _In_ struct _WDF_CLASS_BIND_INFO *ClassBindInfo);

typedef
VOID
(NTAPI *PFN_WUDF_VERSION_UNBIND_CLASS)(
    _In_ PVOID Context,
    _In_ struct _WDF_BIND_INFO *BindInfo,
    _In_ PVOID *ComponentGlobals,
    _In_ struct _WDF_CLASS_BIND_INFO *ClassBindInfo);

typedef
NTSTATUS
(NTAPI *PFN_WUDF_REGISTER_CLASS_LIBRARY)(
    _In_ struct _WDF_CLASS_LIBRARY_INFO *ClassLibraryInfo,
    _In_ PUNICODE_STRING SourceString,
    _In_ PCUNICODE_STRING ObjectName);

typedef struct _WUDFLDR_DIAGS
{
    union
    {
        ULONG DiagFlags;
        struct
        {
            ULONG DbgPrintOn : 1;
            ULONG Reserved : 31;
        } DiagFlagsByName;
    };
} WUDFLDR_DIAGS, *PWUDFLDR_DIAGS;

/* Passed to FxDriverEntryUm. The driver stub requires Size >= sizeof(*Loader). */
typedef struct _WUDF_LOADER_INTERFACE
{
    ULONG Size;
    PFN_WUDF_VERSION_BIND VersionBind;
    PFN_WUDF_VERSION_UNBIND VersionUnbind;
    PFN_WUDF_VERSION_BIND_CLASS VersionBindClass;
    PFN_WUDF_VERSION_UNBIND_CLASS VersionUnbindClass;
    PFN_WUDF_REGISTER_CLASS_LIBRARY RegisterClassLibrary;
    WUDFLDR_DIAGS WudfLdrDiags;
} WUDF_LOADER_INTERFACE, *PWUDF_LOADER_INTERFACE;

/* Passed to FxFrameworkEntryUm. The framework has its own copy in fxframeworkstubum.h. */
typedef
NTSTATUS
(NTAPI *PFN_WUDF_REGISTER_LIBRARY)(
    _In_ PVOID Context,
    _In_ struct _WDF_LIBRARY_INFO *LibraryInfo);

typedef struct _WUDF_LOADER_FX_INTERFACE
{
    ULONG Size;
    PFN_WUDF_REGISTER_LIBRARY RegisterLibrary;
    IWudfHost *pIWudfHost;
    IUMDFPlatform *pUMDFPlatform;
} WUDF_LOADER_FX_INTERFACE, *PWUDF_LOADER_FX_INTERFACE;

#ifdef __cplusplus
}
#endif
