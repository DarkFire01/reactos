/*
 * PROJECT:     ReactOS CNG Key Isolation Service
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Internal definitions
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

#ifndef _KEYISO_H_
#define _KEYISO_H_

#include <stdarg.h>
#include <wchar.h>

#include <ntstatus.h>
#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winsvc.h>
#include <sddl.h>
#include <ntsecapi.h>
#include <bcrypt.h>
#include <ncrypt.h>
#include <ncrypt_provider.h>
#include <strsafe.h>

#define NTOS_MODE_USER
#include <ndk/rtlfuncs.h>
#include <ndk/obfuncs.h>
#include <ndk/psfuncs.h>
#include <ndk/sefuncs.h>
#include <ndk/setypes.h>

#include <keyiso_s.h>

#include <wine/debug.h>

/** Provider property that carries the client process id; only the service may set it. */
#define KIP_CLIENT_PID_PROPERTY     L"MSSP/Client Process ID"

/** Longest property name the service forwards, in characters. */
#define KIP_MAX_PROPERTY_CHARS      64

/** Longest algorithm or key name copied back to a client, in characters. */
#define KIP_MAX_NAME_CHARS          512

/** Fixed ncalrpc endpoint used when the endpoint mapper cannot resolve the interface. */
#define KIP_FIXED_ENDPOINT          L"keyiso"

/**
 * Caller supplied stop block. The service fills it on start; the host calls
 * Callback(Context) once StopEvent is signaled.
 */
typedef VOID (NTAPI *PKEYISO_STOP_CALLBACK)(
    _In_ PVOID Context);

typedef struct _KEYISO_STOP_CONTEXT
{
    PKEYISO_STOP_CALLBACK Callback;
    HANDLE StopEvent;
    PVOID Context;
} KEYISO_STOP_CONTEXT, *PKEYISO_STOP_CONTEXT;

struct _KIP_OBJECT;

typedef NTSTATUS (*PKIP_DESTROY)(
    _In_ struct _KIP_OBJECT *Object);

/** Common header of every handle backed object. */
typedef struct _KIP_OBJECT
{
    BOOLEAN Closing;
    volatile LONG64 RefCount;
    LIST_ENTRY Link;
    ULONGLONG Id;
    PKIP_DESTROY Destroy;
} KIP_OBJECT, *PKIP_OBJECT;

/** Id keyed list of objects of one kind. */
typedef struct _KIP_TABLE
{
    RTL_CRITICAL_SECTION Lock;
    LIST_ENTRY Head;
    ULONGLONG LastId;
} KIP_TABLE, *PKIP_TABLE;

/** Loaded provider image, shared by every provider object that uses it. */
typedef struct _KIP_IMAGE
{
    struct _KIP_IMAGE *Next;
    HMODULE Module;
    ULONG RefCount;
    WCHAR Name[ANYSIZE_ARRAY];
} KIP_IMAGE, *PKIP_IMAGE;

typedef struct _KIP_PROVIDER
{
    KIP_OBJECT Header;
    PKIP_IMAGE Image;
    NCRYPT_KEY_STORAGE_FUNCTION_TABLE Table;
    NCRYPT_PROV_HANDLE Handle;
    RTL_CRITICAL_SECTION EventLock;
    LIST_ENTRY Events;
} KIP_PROVIDER, *PKIP_PROVIDER;

typedef struct _KIP_KEY
{
    KIP_OBJECT Header;
    PKIP_PROVIDER Provider;
    NCRYPT_KEY_HANDLE Handle;
} KIP_KEY, *PKIP_KEY;

typedef struct _KIP_SECRET
{
    KIP_OBJECT Header;
    PKIP_PROVIDER Provider;
    NCRYPT_SECRET_HANDLE Handle;
} KIP_SECRET, *PKIP_SECRET;

/** Provider enumeration state kept on behalf of a client. */
typedef struct _KIP_ENUM_STATE
{
    RTL_CRITICAL_SECTION Lock;
    LIST_ENTRY Link;
    ULONGLONG Id;
    PKIP_PROVIDER Provider;
    PVOID State;
} KIP_ENUM_STATE, *PKIP_ENUM_STATE;

/** Notification event registered with a provider and duplicated into the client. */
typedef struct _KIP_NOTIFY_EVENT
{
    LIST_ENTRY Link;
    HANDLE ProviderEvent;
    ULONGLONG ClientEvent;
} KIP_NOTIFY_EVENT, *PKIP_NOTIFY_EVENT;

/** Per client state behind a KEYISO_CONTEXT_HANDLE. */
typedef struct _KIP_CONTEXT
{
    ULONG ClientPid;
    LIST_ENTRY Link;
    KIP_TABLE Providers;
    KIP_TABLE Keys;
    KIP_TABLE Secrets;
    RTL_CRITICAL_SECTION EnumLock;
    LIST_ENTRY EnumStates;
    ULONGLONG LastEnumId;
} KIP_CONTEXT, *PKIP_CONTEXT;

/* service.c */
extern RTL_CRITICAL_SECTION KipResourceLock;

/* context.c */
_Ret_maybenull_
PVOID
KipAlloc(
    _In_ SIZE_T Size);

VOID
KipFree(
    _In_opt_ PVOID Buffer);

VOID
KipFreeSecure(
    _In_opt_ PVOID Buffer);

NTSTATUS
KipInitializeLoader(VOID);

VOID
KipUninitializeLoader(VOID);

SECURITY_STATUS
KipNormalizeStatus(
    _In_ LONG Status);

SECURITY_STATUS
KipCreateContext(
    _In_ RPC_BINDING_HANDLE Binding,
    _Out_ PKIP_CONTEXT *Context);

SECURITY_STATUS
KipRundownContext(
    _In_opt_ PKIP_CONTEXT Context);

VOID
KipRundownAllContexts(VOID);

LONG64
KipReferenceObject(
    _In_ PKIP_OBJECT Object);

NTSTATUS
KipReleaseObject(
    _In_ PKIP_OBJECT Object);

VOID
KipInsertObject(
    _In_ PKIP_TABLE Table,
    _In_ PKIP_OBJECT Object,
    _Out_ ULONGLONG *Id);

_Ret_maybenull_
PKIP_OBJECT
KipLookupObject(
    _In_ PKIP_TABLE Table,
    _In_ ULONGLONG Id,
    _In_ BOOLEAN Claim);

VOID
KipReviveObject(
    _In_ PKIP_TABLE Table,
    _In_ PKIP_OBJECT Object);

NTSTATUS
KipUnlinkObject(
    _In_ PKIP_TABLE Table,
    _In_ PKIP_OBJECT Object);

SECURITY_STATUS
KipCloseObject(
    _In_ PKIP_TABLE Table,
    _In_ ULONGLONG Id);

SECURITY_STATUS
KipOpenProvider(
    _In_ PKIP_CONTEXT Context,
    _In_ LPCWSTR ProviderName,
    _In_ DWORD Flags,
    _Out_ ULONGLONG *Id);

NTSTATUS
KipDestroyKey(
    _In_ PKIP_OBJECT Object);

NTSTATUS
KipDestroySecret(
    _In_ PKIP_OBJECT Object);

VOID
KipInsertEnumState(
    _In_ PKIP_CONTEXT Context,
    _In_ PKIP_ENUM_STATE EnumState,
    _Out_ ULONGLONG *Id);

_Ret_maybenull_
PKIP_ENUM_STATE
KipLookupEnumState(
    _In_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Id,
    _In_ BOOLEAN Unlink);

VOID
KipDestroyEnumState(
    _In_ PKIP_ENUM_STATE EnumState);

/* crypt.c */
SECURITY_STATUS
KipIsAlgSupported(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Provider,
    _In_ LPCWSTR AlgId,
    _In_ DWORD Flags);

SECURITY_STATUS
KipEnumAlgorithms(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Provider,
    _In_ DWORD AlgOperations,
    _Inout_ DWORD *AlgCount,
    _Out_ KEYISO_ALGORITHM_NAME **AlgList,
    _In_ DWORD Flags);

SECURITY_STATUS
KipEnumKeys(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Provider,
    _In_opt_ LPCWSTR Scope,
    _Out_ KEYISO_KEY_NAME **KeyName,
    _Inout_ ULONGLONG *EnumState,
    _In_ DWORD Flags);

SECURITY_STATUS
KipFreeEnumBuffer(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Buffer);

SECURITY_STATUS
KipOpenKey(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Provider,
    _Out_ ULONGLONG *Key,
    _In_ LPCWSTR KeyName,
    _In_ DWORD LegacyKeySpec,
    _In_ DWORD Flags);

SECURITY_STATUS
KipCreatePersistedKey(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Provider,
    _Out_ ULONGLONG *Key,
    _In_ LPCWSTR AlgId,
    _In_opt_ LPCWSTR KeyName,
    _In_ DWORD LegacyKeySpec,
    _In_ DWORD Flags);

SECURITY_STATUS
KipGetProviderProperty(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Provider,
    _In_ LPCWSTR Property,
    _Out_writes_bytes_opt_(OutputSize) PBYTE Output,
    _In_ DWORD OutputSize,
    _Out_ DWORD *Result,
    _In_ DWORD Flags);

SECURITY_STATUS
KipSetProviderProperty(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Provider,
    _In_ LPCWSTR Property,
    _In_reads_bytes_(InputSize) PBYTE Input,
    _In_ DWORD InputSize,
    _In_ DWORD Flags);

SECURITY_STATUS
KipGetKeyProperty(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Key,
    _In_ LPCWSTR Property,
    _Out_writes_bytes_opt_(OutputSize) PBYTE Output,
    _In_ DWORD OutputSize,
    _Out_ DWORD *Result,
    _In_ DWORD Flags);

SECURITY_STATUS
KipSetKeyProperty(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Key,
    _In_ LPCWSTR Property,
    _In_reads_bytes_opt_(InputSize) PBYTE Input,
    _In_ DWORD InputSize,
    _In_ DWORD Flags);

SECURITY_STATUS
KipFinalizeKey(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Key,
    _In_ DWORD Flags);

SECURITY_STATUS
KipDeleteKey(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Key,
    _In_ DWORD Flags);

SECURITY_STATUS
KipEncrypt(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Key,
    _In_reads_bytes_(InputSize) PBYTE Input,
    _In_ DWORD InputSize,
    _In_opt_ PVOID PaddingInfo,
    _Out_writes_bytes_opt_(OutputSize) PBYTE Output,
    _In_ DWORD OutputSize,
    _Out_ DWORD *Result,
    _In_ DWORD Flags);

SECURITY_STATUS
KipDecrypt(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Key,
    _In_reads_bytes_(InputSize) PBYTE Input,
    _In_ DWORD InputSize,
    _In_opt_ PVOID PaddingInfo,
    _Out_writes_bytes_opt_(OutputSize) PBYTE Output,
    _In_ DWORD OutputSize,
    _Out_ DWORD *Result,
    _In_ DWORD Flags);

SECURITY_STATUS
KipImportKey(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Provider,
    _In_ ULONGLONG ImportKey,
    _In_ LPCWSTR BlobType,
    _In_opt_ KEYISO_BUFFER_DESC *ParameterList,
    _Out_ ULONGLONG *Key,
    _In_reads_bytes_(DataSize) PBYTE Data,
    _In_ DWORD DataSize,
    _In_ DWORD Flags);

SECURITY_STATUS
KipExportKey(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Key,
    _In_ ULONGLONG ExportKey,
    _In_ LPCWSTR BlobType,
    _In_opt_ KEYISO_BUFFER_DESC *ParameterList,
    _Out_writes_bytes_opt_(OutputSize) PBYTE Output,
    _In_ DWORD OutputSize,
    _Out_ DWORD *Result,
    _In_ DWORD Flags);

SECURITY_STATUS
KipSignHash(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Key,
    _In_opt_ PVOID PaddingInfo,
    _In_reads_bytes_(HashSize) PBYTE Hash,
    _In_ DWORD HashSize,
    _Out_writes_bytes_opt_(SignatureSize) PBYTE Signature,
    _In_ DWORD SignatureSize,
    _Out_ DWORD *Result,
    _In_ DWORD Flags);

SECURITY_STATUS
KipVerifySignature(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Key,
    _In_opt_ PVOID PaddingInfo,
    _In_reads_bytes_(HashSize) PBYTE Hash,
    _In_ DWORD HashSize,
    _In_reads_bytes_(SignatureSize) PBYTE Signature,
    _In_ DWORD SignatureSize,
    _In_ DWORD Flags);

SECURITY_STATUS
KipNotifyChangeKey(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Provider,
    _Inout_ ULONGLONG *Event,
    _In_ DWORD Flags);

SECURITY_STATUS
KipSecretAgreement(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG PrivateKey,
    _In_ ULONGLONG PublicKey,
    _Out_ ULONGLONG *Secret,
    _In_ DWORD Flags);

SECURITY_STATUS
KipDeriveKey(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Secret,
    _In_ LPCWSTR Kdf,
    _In_opt_ KEYISO_BUFFER_DESC *ParameterList,
    _Out_writes_bytes_opt_(DerivedKeySize) PBYTE DerivedKey,
    _In_ DWORD DerivedKeySize,
    _Out_ DWORD *Result,
    _In_ DWORD Flags);

SECURITY_STATUS
KipKeyDerivation(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Key,
    _In_opt_ KEYISO_BUFFER_DESC *ParameterList,
    _Out_writes_bytes_opt_(DerivedKeySize) PBYTE DerivedKey,
    _In_ DWORD DerivedKeySize,
    _Out_ DWORD *Result,
    _In_ DWORD Flags);

SECURITY_STATUS
KipCreateClaim(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG SubjectKey,
    _In_ ULONGLONG AuthorityKey,
    _In_ DWORD ClaimType,
    _In_opt_ KEYISO_BUFFER_DESC *ParameterList,
    _Out_writes_bytes_opt_(ClaimBlobSize) PBYTE ClaimBlob,
    _In_ DWORD ClaimBlobSize,
    _Out_ DWORD *Result,
    _In_ DWORD Flags);

SECURITY_STATUS
KipVerifyClaim(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG SubjectKey,
    _In_ ULONGLONG AuthorityKey,
    _In_ DWORD ClaimType,
    _In_opt_ KEYISO_BUFFER_DESC *ParameterList,
    _In_reads_bytes_(ClaimBlobSize) PBYTE ClaimBlob,
    _In_ DWORD ClaimBlobSize,
    _Out_ KEYISO_BUFFER_DESC *Output,
    _In_ DWORD Flags);

SECURITY_STATUS
KipEncapsulate(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Key,
    _Out_writes_bytes_opt_(SecretKeySize) PBYTE SecretKey,
    _In_ DWORD SecretKeySize,
    _Out_ DWORD *SecretKeyResult,
    _Out_writes_bytes_opt_(CipherTextSize) PBYTE CipherText,
    _In_ DWORD CipherTextSize,
    _Out_ DWORD *CipherTextResult,
    _In_ DWORD Flags);

SECURITY_STATUS
KipDecapsulate(
    _In_opt_ PKIP_CONTEXT Context,
    _In_ ULONGLONG Key,
    _In_reads_bytes_(CipherTextSize) PBYTE CipherText,
    _In_ DWORD CipherTextSize,
    _Out_writes_bytes_opt_(SecretKeySize) PBYTE SecretKey,
    _In_ DWORD SecretKeySize,
    _Out_ DWORD *SecretKeyResult,
    _In_ DWORD Flags);

#endif /* _KEYISO_H_ */
