/*
 * PROJECT:     ReactOS Kerberos Security Package
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     User mode half: per message calls and context attributes
 */

#include "kerbp.h"

WINE_DEFAULT_DEBUG_CHANNEL(kerberos);

#ifndef SECPKG_ATTR_IS_LOOPBACK
#define SECPKG_ATTR_IS_LOOPBACK 37
#endif

/* A mapped context living in the client process */
typedef struct _KRB_USER_CONTEXT
{
    LIST_ENTRY Link;
    LONG RefCount;
    LSA_SEC_HANDLE Handle;
    KRB_GSS_STATE Gss;
    HANDLE Token;
    LARGE_INTEGER StartTime;
    LARGE_INTEGER EndTime;
    LUID LogonId;
    UNICODE_STRING ClientName;
    UNICODE_STRING ClientRealm;
    UNICODE_STRING TargetName;
} KRB_USER_CONTEXT, *PKRB_USER_CONTEXT;

static LIST_ENTRY KrbUserContexts = { &KrbUserContexts, &KrbUserContexts };

/* HELPERS ******************************************************************/

static
VOID
KrbFreeUserContext(
    _In_ PKRB_USER_CONTEXT Context)
{
    if (Context->Token != NULL)
        NtClose(Context->Token);

    KrbFreeString(&Context->ClientName);
    KrbFreeString(&Context->ClientRealm);
    KrbFreeString(&Context->TargetName);
    RtlSecureZeroMemory(&Context->Gss, sizeof(Context->Gss));
    KrbFree(Context);
}


static
PKRB_USER_CONTEXT
KrbLookupUserContext(
    _In_ LSA_SEC_HANDLE Handle,
    _In_ BOOLEAN Unlink)
{
    PKRB_USER_CONTEXT Found = NULL;
    PLIST_ENTRY Entry;

    RtlEnterCriticalSection(&KrbLock);

    for (Entry = KrbUserContexts.Flink; Entry != &KrbUserContexts; Entry = Entry->Flink)
    {
        PKRB_USER_CONTEXT Context = CONTAINING_RECORD(Entry, KRB_USER_CONTEXT, Link);

        if (Context->Handle != Handle)
            continue;

        if (Unlink)
        {
            RemoveEntryList(&Context->Link);
            InitializeListHead(&Context->Link);
        }
        else
        {
            Context->RefCount++;
        }
        Found = Context;
        break;
    }

    RtlLeaveCriticalSection(&KrbLock);
    return Found;
}


static
VOID
KrbReleaseUserContext(
    _In_ PKRB_USER_CONTEXT Context)
{
    LONG Count;

    RtlEnterCriticalSection(&KrbLock);
    Count = --Context->RefCount;
    RtlLeaveCriticalSection(&KrbLock);

    if (Count == 0)
        KrbFreeUserContext(Context);
}


static
NTSTATUS
KrbTakePackedString(
    _Inout_ PUCHAR *Cursor,
    _In_ PUCHAR End,
    _In_ USHORT Length,
    _Out_ PUNICODE_STRING String)
{
    if ((Length & 1) != 0 || (SIZE_T)(End - *Cursor) < Length)
        return SEC_E_INVALID_TOKEN;

    *Cursor += Length;
    return KrbDupWide(String, (PCWSTR)(*Cursor - Length), Length / sizeof(WCHAR));
}


/* Copies a string into a NUL terminated buffer from the client heap */
static
NTSTATUS
KrbHeapString(
    _In_ PCUNICODE_STRING Source,
    _Out_ PWSTR *Target)
{
    PWSTR Buffer;

    Buffer = KrbUser->AllocateHeap(Source->Length + sizeof(WCHAR));
    if (Buffer == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    if (Source->Length != 0)
        RtlCopyMemory(Buffer, Source->Buffer, Source->Length);
    Buffer[Source->Length / sizeof(WCHAR)] = UNICODE_NULL;
    *Target = Buffer;
    return STATUS_SUCCESS;
}


static
NTSTATUS
KrbHeapWide(
    _In_z_ PCWSTR Source,
    _Out_ PWSTR *Target)
{
    UNICODE_STRING String;

    RtlInitUnicodeString(&String, Source);
    return KrbHeapString(&String, Target);
}


/* "Realm\Name" unless the name already carries a realm */
static
NTSTATUS
KrbHeapFullName(
    _In_ PKRB_USER_CONTEXT Context,
    _Out_ PWSTR *Target)
{
    UNICODE_STRING Full;
    NTSTATUS Status;
    USHORT Chars;

    for (Chars = 0; Chars < Context->ClientName.Length / sizeof(WCHAR); Chars++)
    {
        if (Context->ClientName.Buffer[Chars] == L'@')
            return KrbHeapString(&Context->ClientName, Target);
    }

    Full.MaximumLength = Context->ClientRealm.Length + sizeof(WCHAR) + Context->ClientName.Length;
    Full.Length = 0;
    Full.Buffer = KrbAlloc(Full.MaximumLength);
    if (Full.Buffer == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    if (Context->ClientRealm.Length != 0)
    {
        RtlAppendUnicodeStringToString(&Full, &Context->ClientRealm);
        RtlAppendUnicodeToString(&Full, L"\\");
    }
    RtlAppendUnicodeStringToString(&Full, &Context->ClientName);

    Status = KrbHeapString(&Full, Target);
    KrbFree(Full.Buffer);
    return Status;
}


static
VOID
KrbLocalTime(
    _In_ PLARGE_INTEGER System,
    _Out_ PTimeStamp Local)
{
    LARGE_INTEGER Result;

    if (System->QuadPart == KRB_NEVER_EXPIRES || System->QuadPart == 0)
        Result = *System;
    else
        RtlSystemTimeToLocalTime(System, &Result);

    Local->LowPart = Result.LowPart;
    Local->HighPart = Result.HighPart;
}


/* SecPkgInfoW with both strings in the same block */
static
NTSTATUS
KrbHeapPackageInfo(
    _Out_ PSecPkgInfoW *Info)
{
    PSecPkgInfoW Block;
    ULONG Size;

    Size = sizeof(*Block) + sizeof(KRB_PACKAGE_NAME) + sizeof(KRB_PACKAGE_COMMENT);
    Block = KrbUser->AllocateHeap(Size);
    if (Block == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Block->fCapabilities = KRB_CAPABILITIES;
    Block->wVersion = KRB_PACKAGE_VERSION;
    Block->wRPCID = KRB_RPC_ID;
    Block->cbMaxToken = KrbParams.MaxTokenSize ? KrbParams.MaxTokenSize : KRB_MAX_TOKEN;
    Block->Name = (SEC_WCHAR *)(Block + 1);
    Block->Comment = Block->Name + ARRAYSIZE(KRB_PACKAGE_NAME);
    RtlCopyMemory(Block->Name, KRB_PACKAGE_NAME, sizeof(KRB_PACKAGE_NAME));
    RtlCopyMemory(Block->Comment, KRB_PACKAGE_COMMENT, sizeof(KRB_PACKAGE_COMMENT));
    *Info = Block;
    return STATUS_SUCCESS;
}


static
PCWSTR
KrbCipherName(
    _In_ LONG EType)
{
    switch (EType)
    {
        case KRB_ETYPE_AES256_SHA1:
            return L"Kerberos AES256-CTS-HMAC-SHA1-96";
        case KRB_ETYPE_AES128_SHA1:
            return L"Kerberos AES128-CTS-HMAC-SHA1-96";
        case KRB_ETYPE_AES256_SHA384:
            return L"Kerberos AES256-CTS-HMAC-SHA384-192";
        case KRB_ETYPE_AES128_SHA256:
            return L"Kerberos AES128-CTS-HMAC-SHA256-128";
        case KRB_ETYPE_RC4_HMAC:
            return L"RSADSI RC4-HMAC";
        default:
            return NULL;
    }
}


static
PCWSTR
KrbChecksumName(
    _In_ LONG ChecksumType)
{
    switch (ChecksumType)
    {
        case KRB_CKSUM_HMAC_SHA1_AES128:
        case KRB_CKSUM_HMAC_SHA1_AES256:
            return L"HMAC-SHA1-96";
        case KRB_CKSUM_HMAC_SHA256_AES128:
            return L"HMAC-SHA256-128";
        case KRB_CKSUM_HMAC_SHA384_AES256:
            return L"HMAC-SHA384-192";
        case KRB_CKSUM_HMAC_MD5:
            return L"HMAC-MD5";
        default:
            return NULL;
    }
}


static
NTSTATUS
KrbQueryKeyInfo(
    _In_ PKRB_USER_CONTEXT Context,
    _Out_ PSecPkgContext_KeyInfoW Info)
{
    LONG Checksum = KrbChecksumForEType(Context->Gss.Key.EType);
    PCWSTR CipherName = KrbCipherName(Context->Gss.Key.EType);
    PCWSTR SignName = KrbChecksumName(Checksum);
    NTSTATUS Status;

    RtlZeroMemory(Info, sizeof(*Info));

    if (CipherName == NULL || SignName == NULL)
        return STATUS_NOT_SUPPORTED;

    Info->EncryptAlgorithm = Context->Gss.Key.EType;
    Info->SignatureAlgorithm = Checksum;
    Info->KeySize = 8 * Context->Gss.Key.Length;

    Status = KrbHeapWide(CipherName, &Info->sEncryptAlgorithmName);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = KrbHeapWide(SignName, &Info->sSignatureAlgorithmName);
    if (!NT_SUCCESS(Status))
    {
        KrbUser->FreeHeap(Info->sEncryptAlgorithmName);
        Info->sEncryptAlgorithmName = NULL;
    }
    return Status;
}


/* Server contexts report flags in ASC_RET form */
static
ULONG
KrbUserFlags(
    _In_ PKRB_USER_CONTEXT Context)
{
    static const ULONG Moved[][2] =
    {
        { ISC_RET_EXTENDED_ERROR, ASC_RET_EXTENDED_ERROR },
        { ISC_RET_INTEGRITY, ASC_RET_INTEGRITY },
        { ISC_RET_IDENTIFY, ASC_RET_IDENTIFY },
        { ISC_RET_NULL_SESSION, ASC_RET_NULL_SESSION },
    };
    ULONG Isc = Context->Gss.Attributes;
    ULONG Result;
    ULONG Index;

    if (!(Context->Gss.Flags & KRB_CTX_SERVER))
        return Isc;

    Result = Isc & 0xF3F;
    for (Index = 0; Index < ARRAYSIZE(Moved); Index++)
    {
        if (Isc & Moved[Index][0])
            Result |= Moved[Index][1];
    }
    return Result;
}


/* USER MODE TABLE **********************************************************/

static
NTSTATUS
NTAPI
KrbInitUserModeContext(
    _In_ LSA_SEC_HANDLE ContextHandle,
    _In_ PSecBuffer PackedContext)
{
    PKRB_PACKED_CONTEXT Packed = PackedContext->pvBuffer;
    PKRB_USER_CONTEXT Context = NULL;
    PKRB_USER_CONTEXT Old;
    PUCHAR Cursor;
    PUCHAR End;
    NTSTATUS Status;

    TRACE("KrbInitUserModeContext(0x%Ix)\n", ContextHandle);

    if (Packed == NULL || PackedContext->cbBuffer < sizeof(*Packed) ||
        Packed->Size > PackedContext->cbBuffer || Packed->KeyLength > KRB_MAX_KEY_SIZE)
    {
        Status = SEC_E_INVALID_TOKEN;
        goto Quit;
    }

    Context = KrbAlloc(sizeof(*Context));
    if (Context == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Quit;
    }

    Context->RefCount = 1;
    Context->Handle = ContextHandle;
    Context->Gss.Key.EType = Packed->KeyType;
    Context->Gss.Key.Length = Packed->KeyLength;
    RtlCopyMemory(Context->Gss.Key.Value, Packed->Key, Packed->KeyLength);
    Context->Gss.Flags = Packed->Flags;
    Context->Gss.Attributes = Packed->Attributes;
    Context->Gss.SendSeq = Packed->SendSeq;
    Context->Gss.RecvSeq = Packed->RecvSeq;
    Context->Token = (HANDLE)(ULONG_PTR)Packed->Token;
    Context->StartTime = Packed->StartTime;
    Context->EndTime = Packed->EndTime;
    Context->LogonId = Packed->LogonId;

    /* The token belongs to the context from here on */
    Packed->Token = 0;

    Cursor = (PUCHAR)(Packed + 1);
    End = (PUCHAR)Packed + Packed->Size;
    Status = KrbTakePackedString(&Cursor, End, Packed->ClientNameLength, &Context->ClientName);
    if (NT_SUCCESS(Status))
        Status = KrbTakePackedString(&Cursor, End, Packed->ClientRealmLength, &Context->ClientRealm);
    if (NT_SUCCESS(Status))
        Status = KrbTakePackedString(&Cursor, End, Packed->TargetNameLength, &Context->TargetName);
    if (!NT_SUCCESS(Status))
        goto Quit;

    /* A re-mapped handle replaces the earlier context */
    Old = KrbLookupUserContext(ContextHandle, TRUE);
    if (Old != NULL)
        KrbReleaseUserContext(Old);

    RtlEnterCriticalSection(&KrbLock);
    InsertHeadList(&KrbUserContexts, &Context->Link);
    RtlLeaveCriticalSection(&KrbLock);
    Context = NULL;
    Status = STATUS_SUCCESS;

Quit:
    if (Context != NULL)
        KrbFreeUserContext(Context);

    if (Packed != NULL)
    {
        RtlSecureZeroMemory(Packed, min(PackedContext->cbBuffer, sizeof(*Packed)));
        KrbUser->FreeHeap(Packed);
        PackedContext->pvBuffer = NULL;
    }
    return Status;
}


static
NTSTATUS
NTAPI
KrbMakeSignature(
    _In_ LSA_SEC_HANDLE ContextHandle,
    _In_ ULONG QualityOfProtection,
    _Inout_ PSecBufferDesc MessageBuffers,
    _In_ ULONG MessageSequenceNumber)
{
    PKRB_USER_CONTEXT Context;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(MessageSequenceNumber);

    if (QualityOfProtection != 0)
        return SEC_E_QOP_NOT_SUPPORTED;

    Context = KrbLookupUserContext(ContextHandle, FALSE);
    if (Context == NULL)
        return SEC_E_INVALID_HANDLE;

    Status = KrbGssMakeSignature(&Context->Gss, MessageBuffers);
    KrbReleaseUserContext(Context);
    return Status;
}


static
NTSTATUS
NTAPI
KrbVerifySignature(
    _In_ LSA_SEC_HANDLE ContextHandle,
    _Inout_ PSecBufferDesc MessageBuffers,
    _In_ ULONG MessageSequenceNumber,
    _Out_ PULONG QualityOfProtection)
{
    PKRB_USER_CONTEXT Context;
    NTSTATUS Status;
    ULONG Qop = 0;

    UNREFERENCED_PARAMETER(MessageSequenceNumber);

    Context = KrbLookupUserContext(ContextHandle, FALSE);
    if (Context == NULL)
        return SEC_E_INVALID_HANDLE;

    Status = KrbGssVerifySignature(&Context->Gss, MessageBuffers, &Qop);
    KrbReleaseUserContext(Context);

    if (QualityOfProtection != NULL)
        *QualityOfProtection = Qop;
    return Status;
}


static
NTSTATUS
NTAPI
KrbSealMessage(
    _In_ LSA_SEC_HANDLE ContextHandle,
    _In_ ULONG QualityOfProtection,
    _Inout_ PSecBufferDesc MessageBuffers,
    _In_ ULONG MessageSequenceNumber)
{
    PKRB_USER_CONTEXT Context;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(MessageSequenceNumber);

    Context = KrbLookupUserContext(ContextHandle, FALSE);
    if (Context == NULL)
        return SEC_E_INVALID_HANDLE;

    Status = KrbGssSeal(&Context->Gss, QualityOfProtection, MessageBuffers);
    KrbReleaseUserContext(Context);
    return Status;
}


static
NTSTATUS
NTAPI
KrbUnsealMessage(
    _In_ LSA_SEC_HANDLE ContextHandle,
    _Inout_ PSecBufferDesc MessageBuffers,
    _In_ ULONG MessageSequenceNumber,
    _Out_ PULONG QualityOfProtection)
{
    PKRB_USER_CONTEXT Context;
    NTSTATUS Status;
    ULONG Qop = 0;

    UNREFERENCED_PARAMETER(MessageSequenceNumber);

    Context = KrbLookupUserContext(ContextHandle, FALSE);
    if (Context == NULL)
        return SEC_E_INVALID_HANDLE;

    Status = KrbGssUnseal(&Context->Gss, MessageBuffers, &Qop);
    KrbReleaseUserContext(Context);

    if (QualityOfProtection != NULL)
        *QualityOfProtection = Qop;
    return Status;
}


static
NTSTATUS
NTAPI
KrbGetContextToken(
    _In_ LSA_SEC_HANDLE ContextHandle,
    _Out_ PHANDLE ImpersonationToken)
{
    PKRB_USER_CONTEXT Context;
    NTSTATUS Status = STATUS_SUCCESS;

    if (ImpersonationToken == NULL)
        return STATUS_INVALID_PARAMETER;

    Context = KrbLookupUserContext(ContextHandle, FALSE);
    if (Context == NULL)
        return SEC_E_INVALID_HANDLE;

    *ImpersonationToken = Context->Token;
    if (Context->Token == NULL)
        Status = SEC_E_NO_IMPERSONATION;

    KrbReleaseUserContext(Context);
    return Status;
}


static
NTSTATUS
NTAPI
KrbQueryContextAttributes(
    _In_ LSA_SEC_HANDLE ContextHandle,
    _In_ ULONG ContextAttribute,
    _Inout_ PVOID Buffer)
{
    PKRB_USER_CONTEXT Context;
    NTSTATUS Status = STATUS_SUCCESS;

    TRACE("KrbQueryContextAttributes(0x%Ix %lu)\n", ContextHandle, ContextAttribute);

    Context = KrbLookupUserContext(ContextHandle, FALSE);
    if (Context == NULL)
        return SEC_E_INVALID_HANDLE;

    switch (ContextAttribute)
    {
        case SECPKG_ATTR_SIZES:
            KrbGssSizes(&Context->Gss, Buffer);
            break;

        case SECPKG_ATTR_NAMES:
        {
            PSecPkgContext_NamesW Names = Buffer;

            Status = KrbHeapFullName(Context, &Names->sUserName);
            break;
        }

        case SECPKG_ATTR_LIFESPAN:
        {
            PSecPkgContext_Lifespan Life = Buffer;

            KrbLocalTime(&Context->StartTime, &Life->tsStart);
            KrbLocalTime(&Context->EndTime, &Life->tsExpiry);
            break;
        }

        case SECPKG_ATTR_DCE_INFO:
        {
            PSecPkgContext_DceInfo Dce = Buffer;
            PWSTR Name = NULL;

            Dce->AuthzSvc = 1;
            Status = KrbHeapFullName(Context, &Name);
            Dce->pPac = Name;
            break;
        }

        case SECPKG_ATTR_KEY_INFO:
            Status = KrbQueryKeyInfo(Context, Buffer);
            break;

        case SECPKG_ATTR_SESSION_KEY:
        {
            PSecPkgContext_SessionKey Key = Buffer;

            Key->SessionKeyLength = Context->Gss.Key.Length;
            Key->SessionKey = KrbUser->AllocateHeap(max(Context->Gss.Key.Length, 1));
            if (Key->SessionKey == NULL)
            {
                Status = STATUS_INSUFFICIENT_RESOURCES;
                break;
            }
            RtlCopyMemory(Key->SessionKey, Context->Gss.Key.Value, Context->Gss.Key.Length);
            break;
        }

        case SECPKG_ATTR_PACKAGE_INFO:
        {
            PSecPkgContext_PackageInfoW Package = Buffer;

            Status = KrbHeapPackageInfo(&Package->PackageInfo);
            break;
        }

        case SECPKG_ATTR_NEGOTIATION_INFO:
        {
            PSecPkgContext_NegotiationInfoW Nego = Buffer;

            Status = KrbHeapPackageInfo(&Nego->PackageInfo);
            Nego->NegotiationState = SECPKG_NEGOTIATION_COMPLETE;
            break;
        }

        case SECPKG_ATTR_FLAGS:
        {
            PSecPkgContext_Flags Flags = Buffer;

            Flags->Flags = KrbUserFlags(Context);
            break;
        }

        case SECPKG_ATTR_TARGET_INFORMATION:
        {
            PSecPkgContext_TargetInformation Target = Buffer;

            if (Target == NULL)
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }

            /* No marshalled target info is kept for these contexts */
            Target->MarshalledTargetInfoLength = 0;
            Target->MarshalledTargetInfo = NULL;
            break;
        }

        case SECPKG_ATTR_ACCESS_TOKEN:
        {
            PSecPkgContext_AccessToken Access = Buffer;

            if (Context->Token == NULL)
            {
                Status = SEC_E_NO_IMPERSONATION;
                break;
            }
            Access->AccessToken = Context->Token;
            break;
        }

        case SECPKG_ATTR_CLIENT_SPECIFIED_TARGET:
        {
            PSecPkgContext_ClientSpecifiedTarget Target = Buffer;

            if (Target == NULL)
            {
                Status = STATUS_INVALID_PARAMETER;
                break;
            }
            if (Context->TargetName.Length == 0)
            {
                Status = SEC_E_TARGET_UNKNOWN;
                break;
            }
            Status = KrbHeapString(&Context->TargetName, &Target->sTargetName);
            break;
        }

        case SECPKG_ATTR_IS_LOOPBACK:
            if (!(Context->Gss.Flags & KRB_CTX_SERVER) && (Context->Gss.Attributes & ISC_RET_DATAGRAM))
            {
                Status = STATUS_NOT_SUPPORTED;
                break;
            }
            *(PULONG)Buffer = FALSE;
            break;

        default:
            Status = STATUS_NOT_SUPPORTED;
            break;
    }

    KrbReleaseUserContext(Context);
    return Status;
}


static
NTSTATUS
NTAPI
KrbCompleteAuthToken(
    _In_ LSA_SEC_HANDLE ContextHandle,
    _In_ PSecBufferDesc InputBuffer)
{
    UNREFERENCED_PARAMETER(ContextHandle);
    UNREFERENCED_PARAMETER(InputBuffer);
    return STATUS_SUCCESS;
}


static
NTSTATUS
NTAPI
KrbDeleteUserModeContext(
    _In_ LSA_SEC_HANDLE ContextHandle)
{
    PKRB_USER_CONTEXT Context;

    Context = KrbLookupUserContext(ContextHandle, TRUE);
    if (Context != NULL)
        KrbReleaseUserContext(Context);

    return STATUS_SUCCESS;
}


static
NTSTATUS
NTAPI
KrbUserNotSupported(VOID)
{
    return SEC_E_UNSUPPORTED_FUNCTION;
}


SECPKG_USER_FUNCTION_TABLE KrbUserTable =
{
    SpInstanceInit,
    KrbInitUserModeContext,
    KrbMakeSignature,
    KrbVerifySignature,
    KrbSealMessage,
    KrbUnsealMessage,
    KrbGetContextToken,
    KrbQueryContextAttributes,
    KrbCompleteAuthToken,
    KrbDeleteUserModeContext,
    (SpFormatCredentialsFn *)KrbUserNotSupported,
    (SpMarshallSupplementalCredsFn *)KrbUserNotSupported,
    (SpExportSecurityContextFn *)KrbUserNotSupported,
    (SpImportSecurityContextFn *)KrbUserNotSupported,
};
