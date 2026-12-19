/*
 * PROJECT:     ReactOS CNG Key Storage Router
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Internal definitions
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

#ifndef _NCRYPTP_H_
#define _NCRYPTP_H_

#include <stdarg.h>

#include <ntstatus.h>
#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winnls.h>
#include <ndk/rtlfuncs.h>
#include <wincrypt.h>
#include <sddl.h>
#include <bcrypt.h>
#include <ncrypt.h>
#include <ncrypt_provider.h>
#include <sslprovider.h>
#include <strsafe.h>

#include <wine/debug.h>

#ifndef NT_SUCCESS
#define NT_SUCCESS(Status) (((NTSTATUS)(Status)) >= 0)
#endif

/* Router object tags. A handle points at one of these as its first field. */
#define NCP_PROVIDER_MAGIC  0x44440001
#define NCP_KEY_MAGIC       0x44440002
#define NCP_SECRET_MAGIC    0x44440003

/* Tags for the SSL interface objects, which carry their size first */
#define NCP_SSL_PROVIDER_MAGIC  0x44444441
#define NCP_SSL_KEY_MAGIC       0x44444442
#define NCP_SSL_HASH_MAGIC      0x44444443

/** One loaded provider image, shared by every handle opened on it. */
typedef struct _NCP_IMAGE
{
    struct _NCP_IMAGE *Next;
    PWSTR ImageName;
    HMODULE Module;
    ULONG References;
} NCP_IMAGE, *PNCP_IMAGE;

/** Router side of NCRYPT_PROV_HANDLE. */
typedef struct _NCP_PROVIDER
{
    ULONG Magic;
    LONG References;
    PNCP_IMAGE Image;
    NCRYPT_KEY_STORAGE_FUNCTION_TABLE Table;
    NCRYPT_PROV_HANDLE Handle;
    PWSTR Name;
} NCP_PROVIDER, *PNCP_PROVIDER;

/** Router side of NCRYPT_KEY_HANDLE and NCRYPT_SECRET_HANDLE. */
typedef struct _NCP_OBJECT
{
    ULONG Magic;
    PNCP_PROVIDER Provider;
    ULONG_PTR Handle;
} NCP_OBJECT, *PNCP_OBJECT;

/** Router side of an SSL provider handle. */
typedef struct _NCP_SSL_PROVIDER
{
    ULONG Size;
    ULONG Magic;
    ULONG Reserved;
    ULONG Closed;
    LONG References;
    PNCP_IMAGE Image;
    NCRYPT_SSL_FUNCTION_TABLE Table;
    NCRYPT_PROV_HANDLE Handle;
} NCP_SSL_PROVIDER, *PNCP_SSL_PROVIDER;

/** Router side of an SSL key or hash handle. */
typedef struct _NCP_SSL_OBJECT
{
    ULONG Size;
    ULONG Magic;
    ULONG Reserved;
    ULONG Owned;
    ULONG_PTR Handle;
    PNCP_SSL_PROVIDER Provider;
} NCP_SSL_OBJECT, *PNCP_SSL_OBJECT;

/* main.c */
_Ret_maybenull_
PVOID
NcpAlloc(
    _In_ SIZE_T Size);

_Ret_maybenull_
PVOID
NcpAllocZero(
    _In_ SIZE_T Size);

VOID
NcpFree(
    _In_opt_ PVOID Buffer);

SECURITY_STATUS
NcpNormalizeStatus(
    _In_ LONG Status);

typedef VOID (*PNCP_BUFFER_RELEASE)(_In_ PVOID Owner, _In_ PVOID Buffer);

NTSTATUS
NcpTrackBuffer(
    _In_ PVOID Owner,
    _In_ PVOID Buffer,
    _In_ PNCP_BUFFER_RELEASE Release);

BOOLEAN
NcpReleaseTrackedBuffer(
    _In_ PVOID Buffer);

/* loader.c */
NTSTATUS
NcpLoaderInitialize(VOID);

VOID
NcpLoaderUninitialize(VOID);

NTSTATUS
NcpLoadProvider(
    _In_ PCRYPT_PROVIDER_REF Reference,
    _In_ LPCWSTR ProviderName,
    _Out_writes_bytes_(TableSize) PVOID Table,
    _In_ SIZE_T TableSize,
    _Out_ PNCP_IMAGE *Image);

VOID
NcpUnloadProvider(
    _In_opt_ PNCP_IMAGE Image);

/* router.c */
PNCP_PROVIDER
NcpReferenceProvider(
    _In_ NCRYPT_PROV_HANDLE Handle);

VOID
NcpDereferenceProvider(
    _In_ PNCP_PROVIDER Provider);

PNCP_OBJECT
NcpValidateKey(
    _In_ NCRYPT_KEY_HANDLE Handle);

/* translate.c */
SECURITY_STATUS
NcpConvertLegacyPublicBlob(
    _Inout_ LPCWSTR *BlobType,
    _Inout_ PBYTE *Data,
    _Inout_ DWORD *DataSize,
    _Outptr_result_maybenull_ PBYTE *Converted);

/* sslif.c */
VOID
NcpSslInitialize(VOID);

VOID
NcpSslUninitialize(VOID);

#endif /* _NCRYPTP_H_ */
