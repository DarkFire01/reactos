/*
 * PROJECT:     ReactOS AppModel Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations of kernel.appcore.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_NO_STATUS
#define WIN32_LEAN_AND_MEAN
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winerror.h>
#include <sddl.h>

/* This module implements the AppModel exports instead of importing them */
#undef WINBASEAPI
#define WINBASEAPI
#include <appmodel.h>
#undef WIN32_NO_STATUS
#include <ntstatus.h>

#define NTOS_MODE_USER
extern "C"
{
#include <ndk/rtlfuncs.h>
#include <ndk/sefuncs.h>
#include <ndk/setypes.h>
#include <ndk/psfuncs.h>
#include <ndk/obfuncs.h>
}

/* Package types of the StateRepository cache, Package\Data\<id>\PackageType */
#define AC_TYPE_MAIN            0x01
#define AC_TYPE_FRAMEWORK       0x02
#define AC_TYPE_RESOURCE        0x04
#define AC_TYPE_BUNDLE          0x08
#define AC_TYPE_OPTIONAL        0x20

/* Package\Data\<id>\Flags and Flags2 bits that change what the runtime reports */
#define AC_FLAG_DEVELOPMENT     0x00000001
#define AC_FLAG2_MACHINE        0x00001000

/* PACKAGE_INFO.flags bits naming the node's place in its graph */
#define AC_NODE_HEAD            0x00000010
#define AC_NODE_DIRECT          0x00000020

/* Heap helpers, all on the process heap */
_Must_inspect_result_
_Ret_maybenull_
_Post_writable_byte_size_(Size)
PVOID
AcAlloc(
    _In_ SIZE_T Size);

VOID
AcFree(
    _In_opt_ PVOID Block);

_Must_inspect_result_
_Ret_maybenull_
PWSTR
AcDuplicateString(
    _In_reads_(Length) PCWCH Text,
    _In_ SIZE_T Length);

/* Package identity parsing and formatting, identity.cpp */
typedef struct _AC_FULL_NAME
{
    PCWCH Name;
    ULONG NameLength;
    PCWCH ResourceId;
    ULONG ResourceIdLength;
    PCWCH PublisherId;
    UINT32 Architecture;
    UINT64 Version;
} AC_FULL_NAME, *PAC_FULL_NAME;

_Must_inspect_result_
LONG
AcParseFullName(
    _In_ PCWSTR FullName,
    _Out_ PAC_FULL_NAME Parts);

LONG
AcHashPublisher(
    _In_reads_(Length) PCWCH Publisher,
    _In_ ULONG Length,
    _Out_writes_(13) PWCH PublisherId);

/* Token identity, token.cpp */
typedef struct _AC_TOKEN_IDENTITY
{
    PVOID Buffer;
    PCUNICODE_STRING FullName;
    PCUNICODE_STRING ApplicationId;
} AC_TOKEN_IDENTITY, *PAC_TOKEN_IDENTITY;

_Must_inspect_result_
LONG
AcReadTokenIdentity(
    _In_ HANDLE Token,
    _In_ BOOLEAN RequirePackage,
    _Out_ PAC_TOKEN_IDENTITY Identity);

VOID
AcFreeTokenIdentity(
    _Inout_ PAC_TOKEN_IDENTITY Identity);

/* The StateRepository cache in the registry, store.cpp */
typedef struct _AC_PACKAGE_ROW
{
    ULONG64 Id;
    PWSTR FullName;
    DWORD Family;
    DWORD Type;
    DWORD Flags;
    DWORD Flags2;
    DWORD Origin;
    PWSTR InstalledLocation;
    PWSTR MutableLink;
} AC_PACKAGE_ROW, *PAC_PACKAGE_ROW;

_Must_inspect_result_
LONG
AcStoreOpen(
    _Out_ PHKEY Store);

_Must_inspect_result_
LONG
AcStoreFind(
    _In_ HKEY Store,
    _In_ PCWSTR Table,
    _In_ PCWSTR Index,
    _In_ PCWSTR Key,
    _Out_ PULONG64 Id);

_Must_inspect_result_
LONG
AcStoreEnum(
    _In_ HKEY Store,
    _In_ PCWSTR Table,
    _In_ PCWSTR Index,
    _In_ PCWSTR Key,
    _In_ DWORD Position,
    _Out_ PULONG64 Id);

_Must_inspect_result_
LONG
AcStoreOpenRow(
    _In_ HKEY Store,
    _In_ PCWSTR Table,
    _In_ ULONG64 Id,
    _Out_ PHKEY Row);

_Must_inspect_result_
LONG
AcStoreReadString(
    _In_ HKEY Row,
    _In_ PCWSTR Name,
    _Outptr_result_maybenull_ PWSTR *Text);

_Must_inspect_result_
LONG
AcStoreReadDword(
    _In_ HKEY Row,
    _In_ PCWSTR Name,
    _Out_ PDWORD Data);

_Must_inspect_result_
LONG
AcStoreReadPackage(
    _In_ HKEY Store,
    _In_ ULONG64 Id,
    _Out_ PAC_PACKAGE_ROW Package);

VOID
AcStoreFreePackage(
    _Inout_ PAC_PACKAGE_ROW Package);

_Must_inspect_result_
LONG
AcStoreFindUser(
    _In_ HKEY Store,
    _In_opt_ PSID Sid,
    _Out_ PULONG64 User);

_Must_inspect_result_
LONG
AcStoreIsRegistered(
    _In_ HKEY Store,
    _In_ ULONG64 User,
    _In_ ULONG64 Package,
    _Out_ PBOOLEAN Registered);

_Must_inspect_result_
LONG
AcStoreReadPublisher(
    _In_ HKEY Store,
    _In_ DWORD Family,
    _Outptr_result_maybenull_ PWSTR *Publisher);

/* Package graphs and PACKAGE_INFO buffers, packageinfo.cpp */

/* One package of a graph with everything a PACKAGE_INFO entry needs */
typedef struct _AC_GRAPH_NODE
{
    UINT32 Flags;
    UINT32 Class;
    UINT32 Architecture;
    UINT64 Version;
    PWSTR FullName;
    PWSTR Publisher;
    PWSTR InstalledLocation;
    PWSTR MutableLink;
    AC_FULL_NAME Parts;
    ULONG64 StoreId;
} AC_GRAPH_NODE, *PAC_GRAPH_NODE;

/* What a PACKAGE_INFO_REFERENCE points to */
typedef struct _AC_PACKAGE_GRAPH
{
    ULONG NodeCount;
    AC_GRAPH_NODE *Nodes;
    ULONG ApplicationCount;
    PWSTR *Applications;
} AC_PACKAGE_GRAPH, *PAC_PACKAGE_GRAPH;

/* The package graph of the calling process, null when it has no package identity; token.cpp */
_Ret_maybenull_
const AC_PACKAGE_GRAPH *
AcCurrentPackageGraph(VOID);

_Must_inspect_result_
LONG
AcOpenPackageGraph(
    _In_opt_ PSID User,
    _In_ PCWSTR FullName,
    _Out_ PACKAGE_INFO_REFERENCE *Reference);

VOID
AcClosePackageGraph(
    _In_ PACKAGE_INFO_REFERENCE Reference);

_Must_inspect_result_
LONG
AcWritePackageGraph(
    _In_ PACKAGE_INFO_REFERENCE Reference,
    _In_ UINT32 Flags,
    _In_ PackagePathType PathType,
    _Inout_ UINT32 *BufferLength,
    _Out_writes_bytes_opt_(*BufferLength) BYTE *Buffer,
    _Out_opt_ UINT32 *Count,
    _Out_ PBOOLEAN Skipped);

_Must_inspect_result_
LONG
AcFullPackageId(
    _In_ PCWSTR FullName,
    _Inout_ UINT32 *BufferLength,
    _Out_writes_bytes_opt_(*BufferLength) BYTE *Buffer);

_Must_inspect_result_
LONG
AcStagedPackagePath(
    _In_ PCWSTR FullName,
    _In_ BOOLEAN ForUser,
    _In_ PackagePathType PathType,
    _Inout_ UINT32 *PathLength,
    _Out_writes_opt_(*PathLength) PWSTR Path);

/* Dynamic dependency types of the Windows SDK that the ReactOS appmodel.h does not carry yet */
#ifndef __PACKAGEDEPENDENCY_CONTEXT_DEFINED__
#define __PACKAGEDEPENDENCY_CONTEXT_DEFINED__
DECLARE_HANDLE(PACKAGEDEPENDENCY_CONTEXT);

typedef enum CreatePackageDependencyOptions
{
    CreatePackageDependencyOptions_None = 0,
    CreatePackageDependencyOptions_DoNotVerifyDependencyResolution = 0x00000001,
    CreatePackageDependencyOptions_ScopeIsSystem = 0x00000002,
} CreatePackageDependencyOptions;

typedef enum PackageDependencyLifetimeKind
{
    PackageDependencyLifetimeKind_Process = 0,
    PackageDependencyLifetimeKind_FilePath = 1,
    PackageDependencyLifetimeKind_RegistryKey = 2,
} PackageDependencyLifetimeKind;

typedef enum AddPackageDependencyOptions
{
    AddPackageDependencyOptions_None = 0,
    AddPackageDependencyOptions_PrependIfRankCollision = 0x00000001,
} AddPackageDependencyOptions;

typedef enum AddPackageDependencyOptions2
{
    AddPackageDependencyOptions2_None = 0,
    AddPackageDependencyOptions2_PrependIfRankCollision = 0x00000001,
    AddPackageDependencyOptions2_SpecifiedPackageFamilyOnly = 0x00000002,
} AddPackageDependencyOptions2;

typedef enum PackageDependencyProcessorArchitectures
{
    PackageDependencyProcessorArchitectures_None = 0,
    PackageDependencyProcessorArchitectures_Neutral = 0x00000001,
    PackageDependencyProcessorArchitectures_X86 = 0x00000002,
    PackageDependencyProcessorArchitectures_X64 = 0x00000004,
    PackageDependencyProcessorArchitectures_Arm = 0x00000008,
    PackageDependencyProcessorArchitectures_Arm64 = 0x00000010,
    PackageDependencyProcessorArchitectures_X86A64 = 0x00000020,
} PackageDependencyProcessorArchitectures;

typedef struct FindPackageDependencyCriteria
{
    PSID User;
    BOOL ScopeIsSystem;
    PCWSTR PackageFamilyName;
} FindPackageDependencyCriteria;

typedef enum AppModelPackageFeature
{
    AppModelPackageFeature_SignedSBOM = 1,
} AppModelPackageFeature;

typedef enum _PackageOrigin2
{
    PackageOrigin2_Unknown = 0,
    PackageOrigin2_Unsigned = 1,
    PackageOrigin2_Inbox = 2,
    PackageOrigin2_Store = 3,
    PackageOrigin2_DeveloperUnsigned = 4,
    PackageOrigin2_DeveloperSigned = 5,
    PackageOrigin2_LineOfBusiness = 6,
    PackageOrigin2_SignedSBOM = 7,
} PackageOrigin2;
#endif

/* GetCurrentPackageInfo3 and GetPackageInfo3 info types past the path types */
#define AC_INFO_GENERATION      16
#define AC_INFO_ALIASES         17

/* Package\Data\<id>\Flags2 bit of a package staged from an MSIX file */
#define AC_FLAG2_MSIX           0x00000800

/* HRESULTs come back as Win32 codes from the LONG flavors when they wrap one */
#define AC_WIN32_FROM_HRESULT(Hr) ((((Hr) & 0x1FFF0000) == 0x00070000) ? (LONG)((Hr) & 0xFFFF) : (LONG)(Hr))

/* One graph of a PACKAGE_INFO array and how many of its leading nodes it gives, 0 for all */
typedef struct _AC_GRAPH_SLICE
{
    const AC_PACKAGE_GRAPH *Graph;
    ULONG NodeLimit;
} AC_GRAPH_SLICE, *PAC_GRAPH_SLICE;

/* Sizes, then writes, the PACKAGE_INFO array of several graphs; packageinfo.cpp */
_Must_inspect_result_
LONG
AcWriteGraphSlices(
    _In_reads_(SliceCount) const AC_GRAPH_SLICE *Slices,
    _In_ ULONG SliceCount,
    _In_ UINT32 Flags,
    _In_ UINT32 PathType,
    _Inout_ UINT32 *BufferLength,
    _Out_writes_bytes_opt_(*BufferLength) BYTE *Buffer,
    _Out_opt_ UINT32 *Count);

/* Opens the graph a machine wide registration of a package gives; packageinfo.cpp */
_Must_inspect_result_
LONG
AcOpenMachinePackageGraph(
    _In_ PCWSTR FullName,
    _Out_ PACKAGE_INFO_REFERENCE *Reference);

/* Makes a freshly read graph the static package graph of the calling process; token.cpp */
VOID
AcReplaceCurrentPackageGraph(
    _In_ PACKAGE_INFO_REFERENCE Reference);

/* Writing the package store, store.cpp */
_Must_inspect_result_
LONG
AcStoreOpenForWrite(
    _Out_ PHKEY Store);

_Must_inspect_result_
LONG
AcStoreNewRow(
    _In_ HKEY Store,
    _In_ PCWSTR Table,
    _Out_ PULONG64 Id,
    _Out_ PHKEY Row);

_Must_inspect_result_
LONG
AcStoreDeleteRow(
    _In_ HKEY Store,
    _In_ PCWSTR Table,
    _In_ ULONG64 Id);

_Must_inspect_result_
LONG
AcStoreAddIndex(
    _In_ HKEY Store,
    _In_ PCWSTR Table,
    _In_ PCWSTR Index,
    _In_ PCWSTR Key,
    _In_ ULONG64 Id);

_Must_inspect_result_
LONG
AcStoreRemoveIndex(
    _In_ HKEY Store,
    _In_ PCWSTR Table,
    _In_ PCWSTR Index,
    _In_ PCWSTR Key,
    _In_ ULONG64 Id);

_Must_inspect_result_
LONG
AcStoreReadQword(
    _In_ HKEY Row,
    _In_ PCWSTR Name,
    _Out_ PULONG64 Data);

_Must_inspect_result_
LONG
AcStoreAddUser(
    _In_ HKEY Store,
    _In_opt_ PSID Sid,
    _Out_ PULONG64 User);

VOID
AcStoreFormatId(
    _In_ ULONG64 Id,
    _Out_writes_(17) PWSTR Text);

/* The PACKAGE_INFO array of the process package graph and its other info types; dependency.cpp */
extern "C"
HRESULT
WINAPI
GetCurrentPackageInfo3(
    _In_ UINT32 flags,
    _In_ UINT32 packageInfoType,
    _Inout_ UINT32 *bufferLength,
    _Out_writes_bytes_opt_(*bufferLength) PVOID buffer,
    _Out_opt_ UINT32 *count);
