/*
 * PROJECT:     Authentication Package DLL
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Manage user mode contexts (create, destroy, reference)
 * COPYRIGHT:   Copyright 2019-2020 Andreas Maier <staubim@quantentunnel.de>
 */

#include "precomp.h"

#include "wine/debug.h"
WINE_DEFAULT_DEBUG_CHANNEL(msv1_0);

static LIST_ENTRY NtlmUserContextList = {&NtlmUserContextList, &NtlmUserContextList};
static RTL_CRITICAL_SECTION NtlmUserContextLock;
static LONG NtlmUserContextLockReady;


static
VOID
NtlmInitUserContextLock(VOID)
{
    LONG State = InterlockedCompareExchange(&NtlmUserContextLockReady, 1, 0);

    if (State == 0)
    {
        RtlInitializeCriticalSection(&NtlmUserContextLock);
        InterlockedExchange(&NtlmUserContextLockReady, 2);
        return;
    }

    while (NtlmUserContextLockReady != 2)
        YieldProcessor();
}


VOID
NtlmLockUserContexts(VOID)
{
    NtlmInitUserContextLock();
    RtlEnterCriticalSection(&NtlmUserContextLock);
}


VOID
NtlmUnlockUserContexts(VOID)
{
    RtlLeaveCriticalSection(&NtlmUserContextLock);
}


static
VOID
NtlmFreeUserContext(
    _In_ PNTLM_USER_CONTEXT Context)
{
    if (Context->Token != NULL)
        NtClose(Context->Token);

    if (Context->UserName.Buffer != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, Context->UserName.Buffer);
    if (Context->DomainName.Buffer != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, Context->DomainName.Buffer);
    if (Context->ClientTarget.Buffer != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, Context->ClientTarget.Buffer);

    RtlSecureZeroMemory(Context, sizeof(*Context));
    RtlFreeHeap(RtlGetProcessHeap(), 0, Context);
}


static
PNTLM_USER_CONTEXT
NtlmFindUserContextLocked(
    _In_ LSA_SEC_HANDLE ContextHandle)
{
    PLIST_ENTRY Entry;
    PNTLM_USER_CONTEXT Context;

    for (Entry = NtlmUserContextList.Flink; Entry != &NtlmUserContextList; Entry = Entry->Flink)
    {
        Context = CONTAINING_RECORD(Entry, NTLM_USER_CONTEXT, Entry);
        if (Context->Handle == ContextHandle)
            return Context;
    }

    return NULL;
}


PNTLM_USER_CONTEXT
NtlmReferenceUserContext(
    _In_ LSA_SEC_HANDLE ContextHandle)
{
    PNTLM_USER_CONTEXT Context;

    NtlmLockUserContexts();
    Context = NtlmFindUserContextLocked(ContextHandle);
    if (Context != NULL)
        Context->References++;
    NtlmUnlockUserContexts();

    return Context;
}


VOID
NtlmDereferenceUserContext(
    _In_ PNTLM_USER_CONTEXT Context)
{
    BOOLEAN Free;

    NtlmLockUserContexts();
    Free = (--Context->References == 0);
    NtlmUnlockUserContexts();

    if (Free)
        NtlmFreeUserContext(Context);
}


BOOLEAN
NtlmRemoveUserContext(
    _In_ LSA_SEC_HANDLE ContextHandle)
{
    PNTLM_USER_CONTEXT Context;

    NtlmLockUserContexts();
    Context = NtlmFindUserContextLocked(ContextHandle);
    if (Context != NULL)
        RemoveEntryList(&Context->Entry);
    NtlmUnlockUserContexts();

    if (Context == NULL)
        return FALSE;

    NtlmDereferenceUserContext(Context);
    return TRUE;
}


static
BOOLEAN
NtlmUnpackString(
    _Out_ PUNICODE_STRING String,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ USHORT Length)
{
    String->Buffer = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, Length + sizeof(WCHAR));
    if (String->Buffer == NULL)
        return FALSE;

    if (Length != 0)
        RtlCopyMemory(String->Buffer, Data, Length);
    String->Length = Length;
    String->MaximumLength = Length + sizeof(WCHAR);
    return TRUE;
}


/**
 * @brief Builds the user mode half of a context from what LSA packed.
 *
 * The packed buffer came from the SECPKG_DLL_FUNCTIONS heap and is freed here.
 */
NTSTATUS
NTAPI
UsrSpInitUserModeContext(
    _In_ LSA_SEC_HANDLE ContextHandle,
    _In_ PSecBuffer PackedContext)
{
    PNTLM_PACKED_CONTEXT Packed;
    PNTLM_USER_CONTEXT Context;
    PNTLM_USER_CONTEXT Old;
    PUCHAR Strings;
    NTSTATUS Status = STATUS_SUCCESS;

    TRACE("UsrSpInitUserModeContext(0x%Ix %p)\n", ContextHandle, PackedContext);

    if (PackedContext == NULL || PackedContext->pvBuffer == NULL)
        return STATUS_INVALID_PARAMETER;

    Packed = PackedContext->pvBuffer;
    if (PackedContext->cbBuffer < sizeof(*Packed) ||
        Packed->Size > PackedContext->cbBuffer ||
        (ULONG)Packed->UserNameLength + Packed->DomainNameLength + Packed->ClientTargetLength >
        Packed->Size - sizeof(*Packed))
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Quit;
    }

    Context = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Context));
    if (Context == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Quit;
    }

    Context->References = 1;
    Context->Handle = ContextHandle;
    Context->ContextAttributes = Packed->ContextAttributes;
    Context->Token = (HANDLE)(ULONG_PTR)Packed->Token;
    RtlCopyMemory(&Context->Expiry, &Packed->Expiry, sizeof(Context->Expiry));

    /* Seal state restarts from the keys; only sequence numbers carry over */
    NtlmSessionInit(&Context->Session,
                    Packed->NegotiateFlags,
                    Packed->Server != 0,
                    Packed->SessionKey,
                    Packed->SendSeq,
                    Packed->RecvSeq);

    Strings = (PUCHAR)(Packed + 1);
    Context->HasClientTarget = (Packed->HasClientTarget != 0);
    if (!NtlmUnpackString(&Context->UserName, Strings, Packed->UserNameLength) ||
        !NtlmUnpackString(&Context->DomainName, Strings + Packed->UserNameLength, Packed->DomainNameLength) ||
        !NtlmUnpackString(&Context->ClientTarget,
                          Strings + Packed->UserNameLength + Packed->DomainNameLength,
                          Packed->ClientTargetLength))
    {
        Context->Token = NULL;
        NtlmFreeUserContext(Context);
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Quit;
    }

    NtlmLockUserContexts();
    Old = NtlmFindUserContextLocked(ContextHandle);
    if (Old != NULL)
        RemoveEntryList(&Old->Entry);
    InsertTailList(&NtlmUserContextList, &Context->Entry);
    NtlmUnlockUserContexts();

    if (Old != NULL)
        NtlmDereferenceUserContext(Old);

Quit:
    RtlSecureZeroMemory(PackedContext->pvBuffer, PackedContext->cbBuffer);
    if (UsrFunctions != NULL && UsrFunctions->FreeHeap != NULL)
        UsrFunctions->FreeHeap(PackedContext->pvBuffer);
    PackedContext->pvBuffer = NULL;
    PackedContext->cbBuffer = 0;
    return Status;
}
