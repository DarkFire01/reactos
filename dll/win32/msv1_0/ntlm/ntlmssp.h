/*
 * PROJECT:     Authentication Package DLL
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     NTLM security package internals shared by LSA and user mode
 */

#pragma once

#include "crypt.h"
#include "messages.h"

#define NTLM_PACKAGE_NAME       L"NTLM"
#define NTLM_PACKAGE_COMMENT    L"NTLM Security Package"
#define NTLM_MAX_TOKEN          2888
#define NTLM_CAPABILITIES       0x02882B37
#define NTLM_RPC_ID             RPC_C_AUTHN_WINNT

/* Session security state of one side of a finished context */
typedef struct _NTLM_SESSION
{
    ULONG NegotiateFlags;
    BOOLEAN Server;
    UCHAR SessionKey[16];
    UCHAR SendSignKey[16];
    UCHAR RecvSignKey[16];
    NTLM_RC4 SendSeal;
    NTLM_RC4 RecvSeal;
    ULONG SendSeq;
    ULONG RecvSeq;
} NTLM_SESSION, *PNTLM_SESSION;

/* What LSA hands to user mode when a context completes */
typedef struct _NTLM_PACKED_CONTEXT
{
    ULONG Size;
    ULONG NegotiateFlags;
    ULONG ContextAttributes;
    ULONG SendSeq;
    ULONG RecvSeq;
    ULONG Server;
    ULONG64 Token;
    LARGE_INTEGER Expiry;
    UCHAR SessionKey[16];
    USHORT UserNameLength;
    USHORT DomainNameLength;
    USHORT ClientTargetLength;
    USHORT HasClientTarget;
    /* WCHAR UserName[], DomainName[], ClientTarget[] */
} NTLM_PACKED_CONTEXT, *PNTLM_PACKED_CONTEXT;

/* session.c */
VOID
NtlmSessionInit(
    _Out_ PNTLM_SESSION Session,
    _In_ ULONG NegotiateFlags,
    _In_ BOOLEAN Server,
    _In_reads_bytes_(16) const UCHAR *SessionKey,
    _In_ ULONG SendSeq,
    _In_ ULONG RecvSeq);

NTSTATUS
NtlmSessionMakeSignature(
    _Inout_ PNTLM_SESSION Session,
    _In_ PSecBufferDesc Message,
    _In_ BOOLEAN Seal);

NTSTATUS
NtlmSessionVerifySignature(
    _Inout_ PNTLM_SESSION Session,
    _In_ PSecBufferDesc Message,
    _In_ BOOLEAN Unseal);

NTSTATUS
NtlmSessionSignBlob(
    _Inout_ PNTLM_SESSION Session,
    _In_reads_bytes_(Length) PVOID Data,
    _In_ ULONG Length,
    _Out_writes_bytes_(NTLM_MESSAGE_SIGNATURE_SIZE) PUCHAR Signature);

NTSTATUS
NtlmSessionVerifyBlob(
    _Inout_ PNTLM_SESSION Session,
    _In_reads_bytes_(Length) PVOID Data,
    _In_ ULONG Length,
    _In_reads_bytes_(SignatureLength) PUCHAR Signature,
    _In_ ULONG SignatureLength);

PSecBuffer
NtlmFindBuffer(
    _In_opt_ PSecBufferDesc Desc,
    _In_ ULONG Type);
