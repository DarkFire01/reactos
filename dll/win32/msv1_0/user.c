/*
 * PROJECT:     Authentication Package DLL
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     NTLM Functions returned from SpUserModeInitialize (PSECPKG_USER_FUNCTION_TABLE)
 * COPYRIGHT:   Copyright 2019-2020 Andreas Maier <staubim@quantentunnel.de>
 */

#include "precomp.h"

#include "wine/debug.h"
WINE_DEFAULT_DEBUG_CHANNEL(msv1_0);

NTSTATUS
NTAPI
SpInstanceInit(
    _In_ ULONG Version,
    _In_ PSECPKG_DLL_FUNCTIONS FunctionTable,
    _Inout_ PVOID *UserFunctions)
{
    TRACE("SpInstanceInit(Version 0x%lx, 0x%p, 0x%p)\n",
          Version, FunctionTable, UserFunctions);

    UsrFunctions = FunctionTable;

    /* Inside lsass the LSA half keeps its mode */
    if (NtlmMode == NtlmUnknownMode)
        NtlmMode = NtlmUserMode;

    return STATUS_SUCCESS;
}


static
PVOID
NtlmUserAlloc(
    _In_ ULONG Size)
{
    PVOID Buffer;

    if (UsrFunctions == NULL || UsrFunctions->AllocateHeap == NULL)
        return NULL;

    Buffer = UsrFunctions->AllocateHeap(Size);
    if (Buffer != NULL)
        RtlZeroMemory(Buffer, Size);
    return Buffer;
}


/* Runs one signing operation under the context lock */
static
NTSTATUS
NtlmUserSignOrSeal(
    _In_ LSA_SEC_HANDLE ContextHandle,
    _Inout_ PSecBufferDesc Message,
    _In_ BOOLEAN Verify,
    _In_ BOOLEAN Seal)
{
    PNTLM_USER_CONTEXT Context;
    PSecBuffer Stream = NULL;
    PSecBuffer Data = NULL;
    SecBuffer Split[2];
    SecBufferDesc SplitDesc;
    PSecBufferDesc Effective = Message;
    ULONG Index;
    NTSTATUS Status;

    if (Message == NULL)
        return SEC_E_INVALID_TOKEN;

    /* A stream buffer holds the signature followed by the data */
    if (Verify)
    {
        for (Index = 0; Index < Message->cBuffers; Index++)
        {
            ULONG Type = Message->pBuffers[Index].BufferType & ~SECBUFFER_ATTRMASK;

            if (Type == SECBUFFER_STREAM && Stream == NULL)
                Stream = &Message->pBuffers[Index];
            else if (Type == SECBUFFER_DATA && Data == NULL)
                Data = &Message->pBuffers[Index];
        }

        if (Stream != NULL)
        {
            if (Data == NULL)
                return SEC_E_INVALID_TOKEN;
            if (Stream->pvBuffer == NULL || Stream->cbBuffer < sizeof(NTLM_MESSAGE_SIGNATURE))
                return SEC_E_INCOMPLETE_MESSAGE;

            Split[0].BufferType = SECBUFFER_TOKEN;
            Split[0].cbBuffer = sizeof(NTLM_MESSAGE_SIGNATURE);
            Split[0].pvBuffer = Stream->pvBuffer;
            Split[1].BufferType = SECBUFFER_DATA;
            Split[1].cbBuffer = Stream->cbBuffer - sizeof(NTLM_MESSAGE_SIGNATURE);
            Split[1].pvBuffer = (PUCHAR)Stream->pvBuffer + sizeof(NTLM_MESSAGE_SIGNATURE);
            SplitDesc.ulVersion = SECBUFFER_VERSION;
            SplitDesc.cBuffers = ARRAYSIZE(Split);
            SplitDesc.pBuffers = Split;
            Effective = &SplitDesc;
        }
    }

    Context = NtlmReferenceUserContext(ContextHandle);
    if (Context == NULL)
        return SEC_E_INVALID_HANDLE;

    NtlmLockUserContexts();
    if (Verify)
        Status = NtlmSessionVerifySignature(&Context->Session, Effective, Seal);
    else
        Status = NtlmSessionMakeSignature(&Context->Session, Effective, Seal);
    NtlmUnlockUserContexts();

    if (NT_SUCCESS(Status) && Stream != NULL)
    {
        Data->pvBuffer = Split[1].pvBuffer;
        Data->cbBuffer = Split[1].cbBuffer;
    }

    NtlmDereferenceUserContext(Context);
    return Status;
}


NTSTATUS
NTAPI
UsrSpMakeSignature(
    _In_ LSA_SEC_HANDLE ContextHandle,
    _In_ ULONG QualityOfProtection,
    _Inout_ PSecBufferDesc MessageBuffers,
    _In_ ULONG MessageSequenceNumber)
{
    TRACE("UsrSpMakeSignature(0x%Ix 0x%lx %p 0x%lx)\n",
          ContextHandle, QualityOfProtection, MessageBuffers, MessageSequenceNumber);

    return NtlmUserSignOrSeal(ContextHandle, MessageBuffers, FALSE, FALSE);
}


NTSTATUS
NTAPI
UsrSpVerifySignature(
    _In_ LSA_SEC_HANDLE phContext,
    _In_ PSecBufferDesc pMessage,
    _In_ ULONG MessageSeqNo,
    _In_ PULONG pfQOP)
{
    TRACE("UsrSpVerifySignature(0x%Ix %p 0x%lx %p)\n",
          phContext, pMessage, MessageSeqNo, pfQOP);

    if (pfQOP != NULL)
        *pfQOP = 0;

    return NtlmUserSignOrSeal(phContext, pMessage, TRUE, FALSE);
}


NTSTATUS
NTAPI
UsrSpSealMessage(
    _In_ LSA_SEC_HANDLE ContextHandle,
    _In_ ULONG QualityOfProtection,
    _Inout_ PSecBufferDesc MessageBuffers,
    _In_ ULONG MessageSequenceNumber)
{
    TRACE("UsrSpSealMessage(0x%Ix 0x%lx %p 0x%lx)\n",
          ContextHandle, QualityOfProtection, MessageBuffers, MessageSequenceNumber);

    return NtlmUserSignOrSeal(ContextHandle,
                              MessageBuffers,
                              FALSE,
                              QualityOfProtection != SECQOP_WRAP_NO_ENCRYPT);
}


NTSTATUS
NTAPI
UsrSpUnsealMessage(
    _In_ LSA_SEC_HANDLE ContextHandle,
    _Inout_ PSecBufferDesc MessageBuffers,
    _In_ ULONG MessageSequenceNumber,
    _In_ PULONG QualityOfProtection)
{
    TRACE("UsrSpUnsealMessage(0x%Ix %p 0x%lx %p)\n",
          ContextHandle, MessageBuffers, MessageSequenceNumber, QualityOfProtection);

    if (QualityOfProtection != NULL)
        *QualityOfProtection = 0;

    return NtlmUserSignOrSeal(ContextHandle, MessageBuffers, TRUE, TRUE);
}


NTSTATUS
NTAPI
UsrSpGetContextToken(
    _In_ LSA_SEC_HANDLE ContextHandle,
    _Inout_ PHANDLE ImpersonationToken)
{
    PNTLM_USER_CONTEXT Context;
    NTSTATUS Status = STATUS_SUCCESS;

    TRACE("UsrSpGetContextToken(0x%Ix %p)\n", ContextHandle, ImpersonationToken);

    Context = NtlmReferenceUserContext(ContextHandle);
    if (Context == NULL)
        return SEC_E_INVALID_HANDLE;

    if (Context->Token == NULL)
        Status = SEC_E_NO_IMPERSONATION;
    else
        *ImpersonationToken = Context->Token;

    NtlmDereferenceUserContext(Context);
    return Status;
}


/* Copies a string into a caller-freed buffer */
static
NTSTATUS
NtlmUserReturnString(
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length,
    _Out_ SEC_WCHAR **String)
{
    *String = NtlmUserAlloc(Length + sizeof(WCHAR));
    if (*String == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    if (Length != 0)
        RtlCopyMemory(*String, Data, Length);
    return STATUS_SUCCESS;
}


static
NTSTATUS
NtlmUserReturnPackageInfo(
    _Out_ PSecPkgInfoW *Info)
{
    ULONG NameSize = sizeof(NTLM_PACKAGE_NAME);
    ULONG CommentSize = sizeof(NTLM_PACKAGE_COMMENT);
    PSecPkgInfoW Package;

    Package = NtlmUserAlloc(sizeof(*Package) + NameSize + CommentSize);
    if (Package == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Package->fCapabilities = NTLM_CAPABILITIES;
    Package->wVersion = 1;
    Package->wRPCID = NTLM_RPC_ID;
    Package->cbMaxToken = NTLM_MAX_TOKEN;
    Package->Name = (SEC_WCHAR*)(Package + 1);
    Package->Comment = (SEC_WCHAR*)((PUCHAR)Package->Name + NameSize);
    RtlCopyMemory(Package->Name, NTLM_PACKAGE_NAME, NameSize);
    RtlCopyMemory(Package->Comment, NTLM_PACKAGE_COMMENT, CommentSize);

    *Info = Package;
    return STATUS_SUCCESS;
}


NTSTATUS
NTAPI
UsrSpQueryContextAttributes(
    _In_ LSA_SEC_HANDLE ContextHandle,
    _In_ ULONG ContextAttribute,
    _Inout_ PVOID Buffer)
{
    PNTLM_USER_CONTEXT Context;
    NTSTATUS Status = STATUS_SUCCESS;

    TRACE("UsrSpQueryContextAttributes(0x%Ix 0x%lx %p)\n", ContextHandle, ContextAttribute, Buffer);

    Context = NtlmReferenceUserContext(ContextHandle);
    if (Context == NULL)
        return SEC_E_INVALID_HANDLE;

    switch (ContextAttribute)
    {
        case SECPKG_ATTR_SIZES:
        {
            PSecPkgContext_Sizes Sizes = Buffer;

            Sizes->cbMaxToken = NTLM_MAX_TOKEN;
            Sizes->cbMaxSignature = NTLM_MESSAGE_SIGNATURE_SIZE;
            Sizes->cbBlockSize = 0;
            Sizes->cbSecurityTrailer = NTLM_MESSAGE_SIGNATURE_SIZE;
            break;
        }

        case SECPKG_ATTR_NAMES:
        {
            PSecPkgContext_NamesW Names = Buffer;
            ULONG Length = Context->UserName.Length;
            PUCHAR Out;

            if (Context->DomainName.Length != 0)
                Length += Context->DomainName.Length + sizeof(WCHAR);

            Names->sUserName = NtlmUserAlloc(Length + sizeof(WCHAR));
            if (Names->sUserName == NULL)
            {
                Status = STATUS_INSUFFICIENT_RESOURCES;
                break;
            }

            Out = (PUCHAR)Names->sUserName;
            if (Context->DomainName.Length != 0)
            {
                RtlCopyMemory(Out, Context->DomainName.Buffer, Context->DomainName.Length);
                Out += Context->DomainName.Length;
                *(PWCHAR)Out = L'\\';
                Out += sizeof(WCHAR);
            }
            RtlCopyMemory(Out, Context->UserName.Buffer, Context->UserName.Length);
            break;
        }

        case SECPKG_ATTR_CLIENT_SPECIFIED_TARGET:
        {
            PSecPkgContext_ClientSpecifiedTarget Target = Buffer;
            ULONG Length;

            if (Target == NULL)
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }

            /* Only a server that read a target name from the client has one */
            if (!Context->HasClientTarget)
            {
                Status = SEC_E_TARGET_UNKNOWN;
                break;
            }

            Length = min(Context->ClientTarget.Length, 0x7FFE * sizeof(WCHAR));
            Target->sTargetName = NtlmUserAlloc(Length + sizeof(WCHAR));
            if (Target->sTargetName == NULL)
            {
                Status = STATUS_INSUFFICIENT_RESOURCES;
                break;
            }

            if (Length != 0)
                RtlCopyMemory(Target->sTargetName, Context->ClientTarget.Buffer, Length);
            break;
        }

        case SECPKG_ATTR_LIFESPAN:
        {
            PSecPkgContext_Lifespan Lifespan = Buffer;

            Lifespan->tsStart.LowPart = 0;
            Lifespan->tsStart.HighPart = 0;
            Lifespan->tsExpiry = Context->Expiry;
            break;
        }

        case SECPKG_ATTR_SESSION_KEY:
        {
            PSecPkgContext_SessionKey Key = Buffer;

            Key->SessionKeyLength = sizeof(Context->Session.SessionKey);
            Key->SessionKey = NtlmUserAlloc(Key->SessionKeyLength);
            if (Key->SessionKey == NULL)
                Status = STATUS_INSUFFICIENT_RESOURCES;
            else
                RtlCopyMemory(Key->SessionKey, Context->Session.SessionKey, Key->SessionKeyLength);
            break;
        }

        case SECPKG_ATTR_PACKAGE_INFO:
        {
            PSecPkgContext_PackageInfoW Info = Buffer;

            Status = NtlmUserReturnPackageInfo(&Info->PackageInfo);
            break;
        }

        case SECPKG_ATTR_NEGOTIATION_INFO:
        {
            PSecPkgContext_NegotiationInfoW Info = Buffer;

            Info->NegotiationState = SECPKG_NEGOTIATION_COMPLETE;
            Status = NtlmUserReturnPackageInfo(&Info->PackageInfo);
            break;
        }

        case SECPKG_ATTR_FLAGS:
        {
            PSecPkgContext_Flags Flags = Buffer;

            Flags->Flags = Context->ContextAttributes;
            break;
        }

        case SECPKG_ATTR_ACCESS_TOKEN:
        {
            PSecPkgContext_AccessToken Token = Buffer;

            if (Context->Token == NULL)
                Status = SEC_E_NO_IMPERSONATION;
            else
                Token->AccessToken = Context->Token;
            break;
        }

        case SECPKG_ATTR_DCE_INFO:
        {
            PSecPkgContext_DceInfo Dce = Buffer;

            Dce->AuthzSvc = 0;
            Status = NtlmUserReturnString(Context->UserName.Buffer,
                                          Context->UserName.Length,
                                          (SEC_WCHAR**)&Dce->pPac);
            break;
        }

        default:
            Status = SEC_E_UNSUPPORTED_FUNCTION;
            break;
    }

    NtlmDereferenceUserContext(Context);
    return Status;
}


NTSTATUS
NTAPI
UsrSpCompleteAuthToken(
    _In_ LSA_SEC_HANDLE ContextHandle,
    _In_ PSecBufferDesc InputBuffer)
{
    TRACE("UsrSpCompleteAuthToken(0x%Ix %p)\n", ContextHandle, InputBuffer);
    return STATUS_SUCCESS;
}


NTSTATUS
NTAPI
UsrSpDeleteUserModeContext(
    _In_ LSA_SEC_HANDLE ContextHandle)
{
    TRACE("UsrSpDeleteUserModeContext(0x%Ix)\n", ContextHandle);

    if (!NtlmRemoveUserContext(ContextHandle))
        return SEC_E_INVALID_HANDLE;

    return STATUS_SUCCESS;
}


NTSTATUS
NTAPI
UsrSpFormatCredentials(
    _In_ PSecBuffer Credentials,
    _Inout_ PSecBuffer FormattedCredentials)
{
    TRACE("UsrSpFormatCredentials(%p %p)\n", Credentials, FormattedCredentials);
    return SEC_E_UNSUPPORTED_FUNCTION;
}


NTSTATUS
NTAPI
UsrSpMarshallSupplementalCreds(
    _In_ ULONG CredentialSize,
    _In_ PUCHAR Credentials,
    _Inout_ PULONG MarshalledCredSize,
    _Inout_ PVOID *MarshalledCreds)
{
    TRACE("UsrSpMarshallSupplementalCreds(0x%lx %p %p %p)\n",
          CredentialSize, Credentials, MarshalledCredSize, MarshalledCreds);
    return SEC_E_UNSUPPORTED_FUNCTION;
}


NTSTATUS
NTAPI
UsrSpExportSecurityContext(
    _In_ LSA_SEC_HANDLE phContext,
    _In_ ULONG fFlags,
    _Inout_ PSecBuffer pPackedContext,
    _Inout_ PHANDLE pToken)
{
    TRACE("UsrSpExportSecurityContext(0x%Ix 0x%lx %p %p)\n",
          phContext, fFlags, pPackedContext, pToken);
    return SEC_E_UNSUPPORTED_FUNCTION;
}


NTSTATUS
NTAPI
UsrSpImportSecurityContext(
    _In_ PSecBuffer pPackedContext,
    _In_ HANDLE Token,
    _Inout_ PLSA_SEC_HANDLE phContext)
{
    TRACE("UsrSpImportSecurityContext(%p %p %p)\n", pPackedContext, Token, phContext);
    return SEC_E_UNSUPPORTED_FUNCTION;
}
