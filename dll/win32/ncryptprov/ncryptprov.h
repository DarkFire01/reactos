/*
 * PROJECT:     ReactOS Microsoft Software Key Storage Provider
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Internal definitions
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

#ifndef _NCRYPTPROV_H_
#define _NCRYPTPROV_H_

#include <stdarg.h>
#include <wchar.h>

#include <ntstatus.h>
#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winnls.h>
#include <ndk/rtlfuncs.h>
#include <wincrypt.h>
#include <bcrypt.h>
#include <ncrypt.h>
#include <ncrypt_provider.h>
#include <sddl.h>
#include <strsafe.h>

#include <wine/debug.h>

#ifndef NT_SUCCESS
#define NT_SUCCESS(Status) (((NTSTATUS)(Status)) >= 0)
#endif

/** Provider property the isolation server sets to the client's process id. */
#define NKP_CLIENT_PID_PROPERTY     L"MSSP/Client Process ID"

#define NKP_PROVIDER_MAGIC  0x5650534B
#define NKP_KEY_MAGIC       0x4B50534B
#define NKP_SECRET_MAGIC    0x5350534B
#define NKP_ENUM_MAGIC      0x4550534B

/* Property ids recorded in key files */
#define NKP_PROPID_CUSTOM           0
#define NKP_PROPID_EXPORT_POLICY    3
#define NKP_PROPID_KEY_USAGE        5
#define NKP_PROPID_UI_POLICY        12

#define NKP_MAX_PROPERTY_NAME       64

/** One entry of the supported algorithm list. */
typedef struct _NKP_ALGORITHM
{
    LPCWSTR Name;
    LPCWSTR Group;
    DWORD Class;
    DWORD Operations;
    DWORD TypeId;
    LPCWSTR PrivateBlob;
    LPCWSTR PublicBlob;
    DWORD DefaultKeySpec;
    DWORD MinLength;
    DWORD MaxLength;
    DWORD Increment;
    DWORD DefaultLength;
    LPCWSTR Curve;
    LPCWSTR BCryptName;
} NKP_ALGORITHM, *PNKP_ALGORITHM;
typedef const NKP_ALGORITHM *PCNKP_ALGORITHM;

typedef struct _NKP_PROPERTY
{
    LIST_ENTRY Link;
    DWORD Id;
    BOOLEAN Persist;
    BOOLEAN Private;
    WCHAR Name[NKP_MAX_PROPERTY_NAME + 1];
    DWORD Size;
    BYTE Value[ANYSIZE_ARRAY];
} NKP_PROPERTY, *PNKP_PROPERTY;

typedef struct _NKP_PROVIDER
{
    ULONG Magic;
    DWORD ClientProcessId;
    PWSTR Name;
    PWSTR UseContext;
    PWSTR AlternateLocation;
} NKP_PROVIDER, *PNKP_PROVIDER;

typedef struct _NKP_KEY
{
    ULONG Magic;
    PNKP_PROVIDER Provider;
    PCNKP_ALGORITHM Algorithm;
    PCNKP_ALGORITHM CurveAlgorithm;
    PWSTR Name;
    DWORD LegacyKeySpec;
    DWORD CreateFlags;
    BOOLEAN Machine;
    BOOLEAN Finalized;
    BOOLEAN Persisted;
    BOOLEAN CreatedHere;
    BOOLEAN PublicOnly;
    DWORD Length;
    DWORD ExportPolicy;
    DWORD KeyUsage;
    PBYTE Parameters;
    DWORD ParametersSize;
    PBYTE PendingBlob;
    DWORD PendingBlobSize;
    LPCWSTR PendingBlobType;
    PWSTR PendingSddl;
    DWORD PendingSddlFlags;
    BCRYPT_KEY_HANDLE Handle;
    BCRYPT_KEY_HANDLE SignHandle;
    LIST_ENTRY Properties;
} NKP_KEY, *PNKP_KEY;

typedef struct _NKP_SECRET
{
    ULONG Magic;
    BCRYPT_SECRET_HANDLE Handle;
} NKP_SECRET, *PNKP_SECRET;

/* local.c */
PCNKP_ALGORITHM
NkpFindAlgorithm(
    _In_ LPCWSTR Name);

PCNKP_ALGORITHM
NkpFindAlgorithmByType(
    _In_ DWORD TypeId);

PNKP_PROPERTY
NkpFindProperty(
    _In_ PNKP_KEY Key,
    _In_ LPCWSTR Name);

SECURITY_STATUS
NkpSetProperty(
    _Inout_ PNKP_KEY Key,
    _In_ DWORD Id,
    _In_ LPCWSTR Name,
    _In_reads_bytes_(Size) const VOID *Value,
    _In_ DWORD Size,
    _In_ BOOLEAN Persist,
    _In_ BOOLEAN Private);

DWORD
NkpGetDwordProperty(
    _In_ PNKP_KEY Key,
    _In_ LPCWSTR Name);

VOID
NkpFreeKeyObject(
    _In_ PNKP_KEY Key);

PCNKP_ALGORITHM
NkpExecAlgorithm(
    _In_ PNKP_KEY Key);

SECURITY_STATUS
NkpGetAlgHandle(
    _In_ PCNKP_ALGORITHM Algorithm,
    _Out_ BCRYPT_ALG_HANDLE *Handle);

SECURITY_STATUS
NkpMapStatus(
    _In_ NTSTATUS Status);

/* blob.c */
SECURITY_STATUS
NkpImportKeyBlob(
    _Inout_ PNKP_KEY Key,
    _In_ LPCWSTR BlobType,
    _In_reads_bytes_(Size) PBYTE Blob,
    _In_ DWORD Size);

SECURITY_STATUS
NkpAlgorithmFromBlob(
    _In_ LPCWSTR BlobType,
    _In_reads_bytes_(Size) PBYTE Blob,
    _In_ DWORD Size,
    _Out_ PCNKP_ALGORITHM *Algorithm);

BOOLEAN
NkpIsPrivateBlobType(
    _In_ LPCWSTR BlobType);

LPCWSTR
NkpCanonicalBlobType(
    _In_ LPCWSTR BlobType);

SECURITY_STATUS
NkpExportKeyBlob(
    _In_ PNKP_KEY Key,
    _In_ LPCWSTR BlobType,
    _In_opt_ NCryptBufferDesc *Parameters,
    _Out_writes_bytes_to_opt_(OutputSize, *Result) PBYTE Output,
    _In_ DWORD OutputSize,
    _Out_ DWORD *Result);

SECURITY_STATUS
NkpExportPrivateForStorage(
    _In_ PNKP_KEY Key,
    _Outptr_result_bytebuffer_(*Size) PBYTE *Blob,
    _Out_ DWORD *Size);

/* store.c */
SECURITY_STATUS
NkpBuildFileName(
    _In_ LPCWSTR KeyName,
    _Outptr_ PWSTR *FileName);

SECURITY_STATUS
NkpInitializeKeyFromStore(
    _Inout_ PNKP_KEY Key,
    _In_ DWORD TypeId,
    _In_reads_bytes_(PrivateSize) PBYTE PrivateBlob,
    _In_ DWORD PrivateSize);

SECURITY_STATUS
NkpWriteKey(
    _In_ PNKP_KEY Key);

SECURITY_STATUS
NkpReadKey(
    _Inout_ PNKP_KEY Key);

SECURITY_STATUS
NkpKeyFileExists(
    _In_ PNKP_KEY Key,
    _Out_ PBOOLEAN Exists);

SECURITY_STATUS
NkpDeleteKeyFile(
    _In_ PNKP_KEY Key);

SECURITY_STATUS
NkpGetKeyFileSecurity(
    _In_ PNKP_KEY Key,
    _In_ SECURITY_INFORMATION Information,
    _Out_writes_bytes_to_opt_(OutputSize, *Result) PBYTE Output,
    _In_ DWORD OutputSize,
    _Out_ DWORD *Result);

SECURITY_STATUS
NkpSetKeyFileSecurity(
    _In_ PNKP_KEY Key,
    _In_ LPCWSTR Sddl,
    _In_ SECURITY_INFORMATION Information);

typedef struct _NKP_ENUM_STATE
{
    ULONG Magic;
    BOOLEAN Machine;
    HANDLE Find;
    PWSTR Directory;
} NKP_ENUM_STATE, *PNKP_ENUM_STATE;

SECURITY_STATUS
NkpEnumNextKey(
    _Inout_ PNKP_ENUM_STATE State,
    _Outptr_ NCryptKeyName **KeyName);

VOID
NkpCloseEnum(
    _In_ PNKP_ENUM_STATE State);

BOOLEAN
NkpIsEnumState(
    _In_ PVOID Buffer);

VOID
NkpStoreInitialize(VOID);

VOID
NkpStoreUninitialize(VOID);

/* main.c */
_Ret_maybenull_
PVOID
NkpAlloc(
    _In_ SIZE_T Size);

_Ret_maybenull_
PVOID
NkpAllocZero(
    _In_ SIZE_T Size);

VOID
NkpFree(
    _In_opt_ PVOID Buffer);

/** TRUE when this process hosts the key isolation service (lsass). */
BOOLEAN
NkpIsIsolationHost(VOID);

/* local.c: the in-process provider that owns keys and files */
extern const NCRYPT_KEY_STORAGE_FUNCTION_TABLE NkpLocalTable;

/* dispatch.c: the table handed to the router when keys stay in this process */
const NCRYPT_KEY_STORAGE_FUNCTION_TABLE *
NkpGetInProcessTable(VOID);

/**
 * client.c: KeyIso client. Same calling contract as a provider table; its handles
 * are its own and every call is forwarded to the isolation service.
 */
const NCRYPT_KEY_STORAGE_FUNCTION_TABLE *
NkpGetIsolationClientTable(VOID);

#endif /* _NCRYPTPROV_H_ */
