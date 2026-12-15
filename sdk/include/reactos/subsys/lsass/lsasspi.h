/*
 * PROJECT:     ReactOS LSA
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Wire format of SSPI calls between secur32 and lsasrv
 */

#ifndef __INCLUDE_LSASS_LSASSPI_H
#define __INCLUDE_LSASS_LSASSPI_H

/*
 * Every request and reply is one flat blob. Variable data follows the
 * fixed part and is addressed by byte offsets from the start of the blob.
 * The reply blob is allocated in the caller's process with
 * NtAllocateVirtualMemory and released by the caller.
 */

typedef enum _LSA_SSPI_FUNCTION
{
    LsaSspiEnumeratePackages = 0,
    LsaSspiAcquireCredentials,
    LsaSspiFreeCredentials,
    LsaSspiInitializeContext,
    LsaSspiAcceptContext,
    LsaSspiDeleteContext,
    LsaSspiQueryContextAttributes,
    LsaSspiQueryCredentialsAttributes,
    LsaSspiApplyControlToken,
    LsaSspiMaximumFunction
} LSA_SSPI_FUNCTION;

typedef struct _LSA_SSPI_BUFFER
{
    ULONG BufferType;
    ULONG Length;
    ULONG Offset;
    ULONG MaximumLength;
} LSA_SSPI_BUFFER, *PLSA_SSPI_BUFFER;

typedef struct _LSA_SSPI_PACKAGE
{
    ULONG PackageId;
    ULONG Capabilities;
    USHORT Version;
    USHORT RpcId;
    ULONG MaxToken;
    ULONG NameOffset;
    ULONG CommentOffset;
    ULONG DllNameOffset;
} LSA_SSPI_PACKAGE, *PLSA_SSPI_PACKAGE;

typedef struct _LSA_SSPI_ENUM_REPLY
{
    ULONG PackageCount;
    LSA_SSPI_PACKAGE Packages[ANYSIZE_ARRAY];
} LSA_SSPI_ENUM_REPLY, *PLSA_SSPI_ENUM_REPLY;

typedef struct _LSA_SSPI_ACQUIRE_REQUEST
{
    ULONG PackageId;
    ULONG CredentialUse;
    LUID LogonId;
    ULONG PrincipalOffset;
    ULONG PrincipalLength;
    ULONG64 AuthData;
} LSA_SSPI_ACQUIRE_REQUEST, *PLSA_SSPI_ACQUIRE_REQUEST;

typedef struct _LSA_SSPI_ACQUIRE_REPLY
{
    ULONG64 CredentialHandle;
    LARGE_INTEGER Expiry;
} LSA_SSPI_ACQUIRE_REPLY, *PLSA_SSPI_ACQUIRE_REPLY;

typedef struct _LSA_SSPI_HANDLE_REQUEST
{
    ULONG PackageId;
    ULONG Attribute;
    ULONG64 Handle;
    ULONG BufferCount;
    ULONG BufferOffset;
} LSA_SSPI_HANDLE_REQUEST, *PLSA_SSPI_HANDLE_REQUEST;

typedef struct _LSA_SSPI_CONTEXT_REQUEST
{
    ULONG PackageId;
    ULONG ContextRequirements;
    ULONG64 CredentialHandle;
    ULONG64 ContextHandle;
    ULONG TargetDataRep;
    ULONG TargetOffset;
    ULONG TargetLength;
    ULONG InputCount;
    ULONG InputOffset;
    ULONG OutputCount;
    ULONG OutputOffset;
} LSA_SSPI_CONTEXT_REQUEST, *PLSA_SSPI_CONTEXT_REQUEST;

typedef struct _LSA_SSPI_CONTEXT_REPLY
{
    ULONG64 ContextHandle;
    ULONG PackageId;
    ULONG ContextAttributes;
    LARGE_INTEGER Expiry;
    ULONG MappedContext;
    ULONG ContextDataOffset;
    ULONG ContextDataLength;
    ULONG OutputCount;
    ULONG OutputOffset;
} LSA_SSPI_CONTEXT_REPLY, *PLSA_SSPI_CONTEXT_REPLY;

/* Query replies carry the attribute structure; strings it points to follow it */
typedef struct _LSA_SSPI_QUERY_REPLY
{
    ULONG Length;
    ULONG Offset;
} LSA_SSPI_QUERY_REPLY, *PLSA_SSPI_QUERY_REPLY;

#endif /* __INCLUDE_LSASS_LSASSPI_H */
