/*
 * PROJECT:     Authentication Package DLL
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Manage user mode contexts (create, destroy, reference)
 * COPYRIGHT:   Copyright 2019-2020 Andreas Maier <staubim@quantentunnel.de>
 */

#pragma once

/* A context the LSA half finished and handed over */
typedef struct _NTLM_USER_CONTEXT
{
    LIST_ENTRY Entry;
    LONG References;
    LSA_SEC_HANDLE Handle;
    NTLM_SESSION Session;
    ULONG ContextAttributes;
    HANDLE Token;
    TimeStamp Expiry;
    UNICODE_STRING UserName;
    UNICODE_STRING DomainName;
    BOOLEAN HasClientTarget;
    UNICODE_STRING ClientTarget;
} NTLM_USER_CONTEXT, *PNTLM_USER_CONTEXT;

NTSTATUS
NTAPI
UsrSpInitUserModeContext(
    _In_ LSA_SEC_HANDLE ContextHandle,
    _In_ PSecBuffer PackedContext);

PNTLM_USER_CONTEXT
NtlmReferenceUserContext(
    _In_ LSA_SEC_HANDLE ContextHandle);

VOID
NtlmDereferenceUserContext(
    _In_ PNTLM_USER_CONTEXT Context);

BOOLEAN
NtlmRemoveUserContext(
    _In_ LSA_SEC_HANDLE ContextHandle);

VOID
NtlmLockUserContexts(VOID);

VOID
NtlmUnlockUserContexts(VOID);
