/*
 * PROJECT:     ReactOS Credential Security Support Provider
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     CREDSSP package: TLS through Schannel, then TSSSP inside the TLS channel
 */

#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <winnls.h>
#define SECURITY_WIN32
#include <sspi.h>
#include <wincrypt.h>
#include <schannel.h>
#include <credssp.h>

#include <wine/debug.h>

WINE_DEFAULT_DEBUG_CHANNEL(credssp);

#define CSSP_PACKAGE_NAME       L"CREDSSP"
#define CSSP_TLS_PACKAGE        L"Schannel"
#define CSSP_NEGO_PACKAGE       L"Negotiate"
#define CSSP_PACKAGE_COMMENT    L"Microsoft CredSSP Security Provider"
#define CSSP_CAPABILITIES       (SECPKG_FLAG_INTEGRITY | SECPKG_FLAG_PRIVACY | SECPKG_FLAG_CONNECTION | \
                                 SECPKG_FLAG_MULTI_REQUIRED | SECPKG_FLAG_IMPERSONATION | \
                                 SECPKG_FLAG_ACCEPT_WIN32_NAME | SECPKG_FLAG_STREAM | \
                                 SECPKG_FLAG_MUTUAL_AUTH | SECPKG_FLAG_APPCONTAINER_CHECKS)

/* Schannel revocation handling forced on for the TLS leg */
#define CSSP_TLS_CRED_FLAGS     (SCH_CRED_REVOCATION_CHECK_CHAIN_EXCLUDE_ROOT | \
                                 SCH_CRED_IGNORE_NO_REVOCATION_CHECK | \
                                 SCH_CRED_IGNORE_REVOCATION_OFFLINE)

/* Context progress */
#define CSSP_TLS_DONE           0x1
#define CSSP_TSSSP_STARTED      0x2
#define CSSP_TSSSP_DONE         0x4

#define CSSP_TLS_ATTRIBUTES     (ASC_RET_STREAM | ASC_RET_CONNECTION | ASC_RET_ALLOCATED_MEMORY)

/* Certificate blob formats understood by TSSSP */
#define CSSP_CERT_BLOB_HASH         1
#define CSSP_CERT_BLOB_HASH_STORE   2
#define CSSP_CERT_BLOB_ENCODED      3

#ifndef SECPKG_ID_NONE
#define SECPKG_ID_NONE 0xFFFF
#endif

#ifndef SCH_MACHINE_CERT_HASH
#define SCH_MACHINE_CERT_HASH 0x00000001

typedef struct _SCHANNEL_CERT_HASH
{
    DWORD dwLength;
    DWORD dwFlags;
    HCRYPTPROV hProv;
    BYTE ShaHash[20];
} SCHANNEL_CERT_HASH, *PSCHANNEL_CERT_HASH;

typedef struct _SCHANNEL_CERT_HASH_STORE
{
    DWORD dwLength;
    DWORD dwFlags;
    HCRYPTPROV hProv;
    BYTE ShaHash[20];
    WCHAR pwszStoreName[128];
} SCHANNEL_CERT_HASH_STORE, *PSCHANNEL_CERT_HASH_STORE;
#endif

typedef struct _CSSP_CREDENTIAL
{
    CredHandle Schannel;
    CredHandle Tsssp;
    PULONG CertificateBlob;
    ULONG CertificateBlobLength;
} CSSP_CREDENTIAL, *PCSSP_CREDENTIAL;

typedef struct _CSSP_CONTEXT
{
    CtxtHandle Schannel;
    CtxtHandle Tsssp;
    ULONG State;
    ULONG TlsAttributes;
    union
    {
        SecPkgContext_StreamSizes Stream;
        SecPkgContext_Sizes Connection;
    } Sizes;
    PUCHAR Pending;
    ULONG PendingLength;
    ULONG Consumed;

    /* Client side only */
    BOOLEAN Client;
    BOOLEAN HasTsssp;
    BOOLEAN FirstOwned;
    PWSTR Target;
    SecBuffer First;
    SecBufferDesc FirstDesc;
    ULONG FirstCapacity;
    ULONG FirstAttributes;
    TimeStamp FirstExpiry;
    PUCHAR Chain;
    ULONG ChainLength;
    PUCHAR Ocsp;
    ULONG OcspLength;
} CSSP_CONTEXT, *PCSSP_CONTEXT;

static ULONG CsspMaxToken;


/* HELPERS *****************************************************************/

static
PVOID
CsspAlloc(
    _In_ SIZE_T Size)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
}


static
VOID
CsspFree(
    _In_opt_ PVOID Buffer)
{
    if (Buffer != NULL)
        HeapFree(GetProcessHeap(), 0, Buffer);
}


static
PCSSP_CREDENTIAL
CsspCredential(
    _In_opt_ PCredHandle Handle)
{
    return Handle ? (PCSSP_CREDENTIAL)Handle->dwUpper : NULL;
}


static
PCSSP_CONTEXT
CsspContext(
    _In_opt_ PCtxtHandle Handle)
{
    return Handle ? (PCSSP_CONTEXT)Handle->dwUpper : NULL;
}


static
VOID
CsspSetHandle(
    _Out_opt_ PSecHandle Handle,
    _In_ PVOID Object)
{
    if (Handle == NULL)
        return;

    Handle->dwLower = 0;
    Handle->dwUpper = (ULONG_PTR)Object;
}


static
SECURITY_STATUS
CsspInitMaxToken(VOID)
{
    PSecPkgInfoW Info = NULL;
    ULONG TlsMax;
    ULONG NegoMax;
    SECURITY_STATUS Status;

    if (CsspMaxToken != 0)
        return SEC_E_OK;

    Status = QuerySecurityPackageInfoW((SEC_WCHAR*)CSSP_TLS_PACKAGE, &Info);
    if (Status != SEC_E_OK)
        return Status;
    TlsMax = Info->cbMaxToken;
    FreeContextBuffer(Info);

    Status = QuerySecurityPackageInfoW((SEC_WCHAR*)CSSP_NEGO_PACKAGE, &Info);
    if (Status != SEC_E_OK)
        return Status;
    NegoMax = max(Info->cbMaxToken + 200, 1024);
    FreeContextBuffer(Info);

    CsspMaxToken = TlsMax + NegoMax;
    return SEC_E_OK;
}


static
SECURITY_STATUS
CsspCopyPackageInfo(
    _Out_ PSecPkgInfoW *PackageInfo)
{
    PSecPkgInfoW Info;
    SIZE_T NameSize = sizeof(CSSP_PACKAGE_NAME);
    SIZE_T CommentSize = sizeof(CSSP_PACKAGE_COMMENT);

    *PackageInfo = NULL;

    Info = CsspAlloc(sizeof(*Info) + NameSize + CommentSize);
    if (Info == NULL)
        return SEC_E_INSUFFICIENT_MEMORY;

    Info->fCapabilities = CSSP_CAPABILITIES;
    Info->wVersion = 1;
    Info->wRPCID = SECPKG_ID_NONE;
    Info->cbMaxToken = CsspMaxToken;
    Info->Name = (SEC_WCHAR*)(Info + 1);
    Info->Comment = (SEC_WCHAR*)((PUCHAR)Info->Name + NameSize);
    CopyMemory(Info->Name, CSSP_PACKAGE_NAME, NameSize);
    CopyMemory(Info->Comment, CSSP_PACKAGE_COMMENT, CommentSize);

    *PackageInfo = Info;
    return SEC_E_OK;
}


/**
 * @brief Builds the server certificate blob TSSSP binds the public key from.
 *
 * Only one server credential is allowed. The blob is {format, size, data}
 * followed by one spare DWORD.
 */
static
SECURITY_STATUS
CsspGetCertificateBlob(
    _In_ PVOID SchannelCred,
    _Out_ PULONG *Blob,
    _Out_ PULONG BlobLength)
{
    DWORD Version = *(PDWORD)SchannelCred;
    DWORD Count;
    DWORD Format;
    PVOID Creds;
    PCCERT_CONTEXT Certificate;
    PULONG Header;
    ULONG Size;
    ULONG DataSize;
    ULONG Type;

    *Blob = NULL;
    *BlobLength = 0;

    if (Version == SCH_CREDENTIALS_VERSION)
    {
        PSCH_CREDENTIALS Cred = SchannelCred;

        Count = Cred->cCreds;
        Creds = Cred->paCred;
        Format = Cred->dwCredFormat;
    }
    else if (Version == SCHANNEL_CRED_VERSION)
    {
        PSCHANNEL_CRED Cred = SchannelCred;

        Count = Cred->cCreds;
        Creds = Cred->paCred;
        Format = Cred->dwCredFormat;
    }
    else
    {
        return SEC_E_INVALID_PARAMETER;
    }

    if (Count != 1 || Creds == NULL)
        return SEC_E_INVALID_PARAMETER;

    /* Hash formats put the hash structure where the certificate array would be */
    if (Format & SCH_CRED_FORMAT_CERT_HASH)
    {
        Type = CSSP_CERT_BLOB_HASH;
        DataSize = sizeof(SCHANNEL_CERT_HASH);
    }
    else if (Format & SCH_CRED_FORMAT_CERT_HASH_STORE)
    {
        Type = CSSP_CERT_BLOB_HASH_STORE;
        DataSize = sizeof(SCHANNEL_CERT_HASH_STORE);
    }
    else
    {
        Certificate = *(PCCERT_CONTEXT*)Creds;
        if (Certificate == NULL)
            return SEC_E_INVALID_PARAMETER;

        Type = CSSP_CERT_BLOB_ENCODED;
        DataSize = Certificate->cbCertEncoded;
        Creds = Certificate->pbCertEncoded;
    }

    Size = DataSize + 3 * sizeof(ULONG);
    if (Size < DataSize)
        return SEC_E_INVALID_PARAMETER;

    Header = CsspAlloc(Size);
    if (Header == NULL)
        return SEC_E_INSUFFICIENT_MEMORY;

    Header[0] = Type;
    Header[1] = DataSize;
    CopyMemory(&Header[2], Creds, DataSize);

    *Blob = Header;
    *BlobLength = Size;
    return SEC_E_OK;
}


static
BOOLEAN
CsspDerComplete(
    _In_reads_bytes_(Length) PUCHAR Data,
    _In_ ULONG Length,
    _Out_ PBOOLEAN Complete)
{
    ULONG Content;
    ULONG Header;
    ULONG Count;
    ULONG Index;

    *Complete = FALSE;

    if (Length < 2)
        return TRUE;

    if (Data[1] < 0x80)
    {
        Content = Data[1];
        Header = 2;
    }
    else
    {
        Count = Data[1] & 0x7F;
        if (Count == 0 || Count > 4)
            return FALSE;
        if (Length < 2 + Count)
            return TRUE;

        Content = 0;
        for (Index = 0; Index < Count; Index++)
            Content = (Content << 8) | Data[2 + Index];
        Header = 2 + Count;
    }

    *Complete = (Content <= Length - Header);
    return TRUE;
}


/**
 * @brief Strips TLS from the first input buffer, leaving one whole TSRequest.
 *
 * Records are opened until the plaintext holds a complete DER element.
 * When the data runs out the plaintext so far is kept, and the caller
 * hands the same bytes back with more appended.
 */
static
SECURITY_STATUS
CsspDecryptToken(
    _Inout_ PCSSP_CONTEXT Context,
    _Inout_ PSecBufferDesc Input)
{
    PSecBuffer Token;
    SecBuffer Buffers[4];
    SecBufferDesc Desc;
    PSecBuffer Data;
    PSecBuffer Extra;
    PUCHAR Work = NULL;
    ULONG Total = 0;
    ULONG Remaining = 0;
    ULONG Plain = 0;
    ULONG Index;
    ULONG Length;
    BOOLEAN Complete;
    SECURITY_STATUS Status;

    if (Input->cBuffers == 0 || Input->pBuffers == NULL ||
        Input->pBuffers[0].cbBuffer == 0 || Input->pBuffers[0].pvBuffer == NULL)
    {
        Status = SEC_E_INVALID_PARAMETER;
        goto Quit;
    }

    Token = &Input->pBuffers[0];

    if (!(Context->TlsAttributes & ASC_RET_STREAM))
    {
        ULONG64 Prefix;

        /* Message mode: a 64 bit trailer length, the trailer, then the data */
        if (!(Context->TlsAttributes & ASC_RET_CONNECTION) || Token->cbBuffer < sizeof(Prefix))
        {
            Status = SEC_E_INVALID_TOKEN;
            goto Quit;
        }

        CopyMemory(&Prefix, Token->pvBuffer, sizeof(Prefix));
        if (Prefix > MAXDWORD)
        {
            Status = SEC_E_INVALID_TOKEN;
            goto Quit;
        }
        if (Prefix > Token->cbBuffer - sizeof(Prefix))
        {
            Status = SEC_E_INVALID_TOKEN;
            goto Quit;
        }

        Length = (ULONG)Prefix;
        Buffers[0].BufferType = SECBUFFER_TOKEN;
        Buffers[0].cbBuffer = Length;
        Buffers[0].pvBuffer = (PUCHAR)Token->pvBuffer + sizeof(Prefix);
        Buffers[1].BufferType = SECBUFFER_DATA;
        Buffers[1].cbBuffer = Token->cbBuffer - Length - sizeof(Prefix);
        Buffers[1].pvBuffer = (PUCHAR)Buffers[0].pvBuffer + Length;
        Desc.ulVersion = SECBUFFER_VERSION;
        Desc.cBuffers = 2;
        Desc.pBuffers = Buffers;

        Status = DecryptMessage(&Context->Schannel, &Desc, 0, NULL);
        if (Status == SEC_E_OK)
        {
            MoveMemory(Token->pvBuffer, Buffers[1].pvBuffer, Buffers[1].cbBuffer);
            Token->cbBuffer = Buffers[1].cbBuffer;
        }
        goto Quit;
    }

    if (Input->cBuffers < 2 || Context->Consumed >= Token->cbBuffer)
    {
        Status = SEC_E_INVALID_PARAMETER;
        goto Quit;
    }

    Total = Token->cbBuffer;
    Remaining = Total - Context->Consumed;

    Work = CsspAlloc(Total);
    if (Work == NULL)
    {
        Status = SEC_E_INSUFFICIENT_MEMORY;
        goto Quit;
    }
    CopyMemory(Work, Token->pvBuffer, Total);

    /* Plaintext from earlier calls sits in front of the unread records */
    Plain = Context->PendingLength;
    if (Plain != 0)
        CopyMemory(Work, Context->Pending, Plain);

    for (;;)
    {
        Buffers[0].BufferType = SECBUFFER_DATA;
        Buffers[0].cbBuffer = Remaining;
        Buffers[0].pvBuffer = Work + Total - Remaining;
        for (Index = 1; Index < ARRAYSIZE(Buffers); Index++)
        {
            Buffers[Index].BufferType = SECBUFFER_EMPTY;
            Buffers[Index].cbBuffer = 0;
            Buffers[Index].pvBuffer = NULL;
        }
        Desc.ulVersion = SECBUFFER_VERSION;
        Desc.cBuffers = ARRAYSIZE(Buffers);
        Desc.pBuffers = Buffers;

        Status = DecryptMessage(&Context->Schannel, &Desc, 0, NULL);
        if (Status != SEC_E_OK && Status != SEC_I_RENEGOTIATE)
            break;

        Data = NULL;
        Extra = NULL;
        for (Index = 0; Index < ARRAYSIZE(Buffers); Index++)
        {
            if (Buffers[Index].BufferType == SECBUFFER_DATA)
                Data = &Buffers[Index];
            else if (Buffers[Index].BufferType == SECBUFFER_EXTRA)
                Extra = &Buffers[Index];
        }

        if (Data == NULL)
        {
            Status = SEC_E_INTERNAL_ERROR;
            break;
        }

        /* A client hands the handshake record back to Schannel; a server does not renegotiate */
        if (Status == SEC_I_RENEGOTIATE)
        {
            if (Context->Client)
            {
                if (Extra != NULL && Extra->cbBuffer <= Token->cbBuffer)
                {
                    MoveMemory(Token->pvBuffer, Extra->pvBuffer, Extra->cbBuffer);
                    Token->cbBuffer = Extra->cbBuffer;
                }
                else
                {
                    Status = SEC_E_INTERNAL_ERROR;
                }
            }
            break;
        }

        MoveMemory(Work + Plain, Data->pvBuffer, Data->cbBuffer);
        Plain += Data->cbBuffer;
        Remaining = Extra ? Extra->cbBuffer : 0;

        if (!CsspDerComplete(Work, Plain, &Complete))
        {
            Status = SEC_E_INVALID_TOKEN;
            break;
        }

        if (Complete)
        {
            CopyMemory(Token->pvBuffer, Work, Plain);
            Token->cbBuffer = Plain;
            if (Extra != NULL)
            {
                Input->pBuffers[1].cbBuffer = Extra->cbBuffer;
                Input->pBuffers[1].BufferType = Extra->BufferType;
            }
            Status = SEC_E_OK;
            break;
        }

        if (Extra == NULL)
        {
            Status = SEC_E_INCOMPLETE_MESSAGE;
            break;
        }
    }

Quit:
    if (Context->Pending != NULL)
    {
        SecureZeroMemory(Context->Pending, Context->PendingLength);
        CsspFree(Context->Pending);
        Context->Pending = NULL;
    }

    if (Status == SEC_E_INCOMPLETE_MESSAGE && Work != NULL)
    {
        Context->Pending = Work;
        Context->PendingLength = Plain;
        Context->Consumed = Total - Remaining;
    }
    else
    {
        if (Work != NULL)
        {
            SecureZeroMemory(Work, Total);
            CsspFree(Work);
        }
        Context->PendingLength = 0;
        Context->Consumed = 0;
    }

    return Status;
}


/**
 * @brief Puts the TSSSP answer in the first output buffer into TLS records.
 */
static
SECURITY_STATUS
CsspEncryptToken(
    _In_ PCSSP_CONTEXT Context,
    _Inout_ PSecBufferDesc Output,
    _In_ ULONG Capacity)
{
    PSecBuffer Token;
    SecBuffer Buffers[4];
    SecBufferDesc Desc;
    PUCHAR Out;
    ULONG Overhead;
    ULONG64 Size;
    ULONG Written = 0;
    ULONG Done = 0;
    ULONG Chunk;
    SECURITY_STATUS Status = SEC_E_OK;

    if (Output->cBuffers == 0 || Output->pBuffers == NULL ||
        Output->pBuffers[0].cbBuffer == 0 || Output->pBuffers[0].pvBuffer == NULL)
    {
        return SEC_E_INVALID_PARAMETER;
    }

    Token = &Output->pBuffers[0];

    if (Context->TlsAttributes & ASC_RET_STREAM)
    {
        Overhead = Context->Sizes.Stream.cbHeader + Context->Sizes.Stream.cbTrailer;
        if (Overhead < Context->Sizes.Stream.cbHeader || Context->Sizes.Stream.cbMaximumMessage == 0)
            return STATUS_INTEGER_OVERFLOW;

        Size = (ULONG64)Overhead * (Token->cbBuffer / Context->Sizes.Stream.cbMaximumMessage + 1);
        if (Size > MAXDWORD || Token->cbBuffer + (ULONG)Size < Token->cbBuffer)
            return STATUS_INTEGER_OVERFLOW;

        Out = CsspAlloc(Token->cbBuffer + (ULONG)Size);
        if (Out == NULL)
            return SEC_E_INSUFFICIENT_MEMORY;

        while (Done < Token->cbBuffer)
        {
            Chunk = min(Context->Sizes.Stream.cbMaximumMessage, Token->cbBuffer - Done);

            Buffers[0].BufferType = SECBUFFER_STREAM_HEADER;
            Buffers[0].cbBuffer = Context->Sizes.Stream.cbHeader;
            Buffers[0].pvBuffer = Out + Written;
            Buffers[1].BufferType = SECBUFFER_DATA;
            Buffers[1].cbBuffer = Chunk;
            Buffers[1].pvBuffer = Out + Written + Buffers[0].cbBuffer;
            Buffers[2].BufferType = SECBUFFER_STREAM_TRAILER;
            Buffers[2].cbBuffer = Context->Sizes.Stream.cbTrailer;
            Buffers[2].pvBuffer = (PUCHAR)Buffers[1].pvBuffer + Chunk;
            Buffers[3].BufferType = SECBUFFER_EMPTY;
            Buffers[3].cbBuffer = 0;
            Buffers[3].pvBuffer = NULL;
            CopyMemory(Buffers[1].pvBuffer, (PUCHAR)Token->pvBuffer + Done, Chunk);
            Done += Chunk;

            Desc.ulVersion = SECBUFFER_VERSION;
            Desc.cBuffers = ARRAYSIZE(Buffers);
            Desc.pBuffers = Buffers;

            Status = EncryptMessage(&Context->Schannel, 0, &Desc, 0);
            if (Status != SEC_E_OK)
            {
                CsspFree(Out);
                return SEC_E_INTERNAL_ERROR;
            }

            Written += Buffers[0].cbBuffer + Buffers[1].cbBuffer + Buffers[2].cbBuffer;
        }
    }
    else if (Context->TlsAttributes & ASC_RET_CONNECTION)
    {
        ULONG64 Prefix;
        ULONG Trailer = Context->Sizes.Connection.cbSecurityTrailer;

        if (Token->cbBuffer + Trailer < Trailer || Token->cbBuffer + Trailer + sizeof(Prefix) < Trailer)
            return STATUS_INTEGER_OVERFLOW;

        Out = CsspAlloc(Token->cbBuffer + Trailer + sizeof(Prefix));
        if (Out == NULL)
            return SEC_E_INSUFFICIENT_MEMORY;

        Buffers[0].BufferType = SECBUFFER_TOKEN;
        Buffers[0].cbBuffer = Trailer;
        Buffers[0].pvBuffer = Out + sizeof(Prefix);
        Buffers[1].BufferType = SECBUFFER_DATA;
        Buffers[1].cbBuffer = Token->cbBuffer;
        Buffers[1].pvBuffer = Out + sizeof(Prefix) + Trailer;
        CopyMemory(Buffers[1].pvBuffer, Token->pvBuffer, Token->cbBuffer);

        Desc.ulVersion = SECBUFFER_VERSION;
        Desc.cBuffers = 2;
        Desc.pBuffers = Buffers;

        Status = EncryptMessage(&Context->Schannel, 0, &Desc, 0);
        if (Status != SEC_E_OK)
        {
            CsspFree(Out);
            return SEC_E_INTERNAL_ERROR;
        }

        /* Close the gap a shorter trailer leaves */
        MoveMemory(Out + sizeof(Prefix) + Buffers[0].cbBuffer, Buffers[1].pvBuffer, Buffers[1].cbBuffer);
        Prefix = Buffers[0].cbBuffer;
        CopyMemory(Out, &Prefix, sizeof(Prefix));
        Written = sizeof(Prefix) + Buffers[0].cbBuffer + Buffers[1].cbBuffer;
    }
    else
    {
        return SEC_E_INVALID_TOKEN;
    }

    if (Context->TlsAttributes & ASC_RET_ALLOCATED_MEMORY)
    {
        FreeContextBuffer(Token->pvBuffer);
        Token->pvBuffer = Out;
    }
    else
    {
        if (Written <= Capacity)
            CopyMemory(Token->pvBuffer, Out, Written);
        else
            Status = SEC_E_BUFFER_TOO_SMALL;
        CsspFree(Out);
    }

    Token->cbBuffer = Written;
    return Status;
}


/* PROVIDER FUNCTIONS ******************************************************/

static
SECURITY_STATUS
SEC_ENTRY
CsspEnumerateSecurityPackagesW(
    _Out_ PULONG pcPackages,
    _Out_ PSecPkgInfoW *ppPackageInfo)
{
    SECURITY_STATUS Status;

    *pcPackages = 0;

    Status = CsspInitMaxToken();
    if (Status != SEC_E_OK)
        return Status;

    Status = CsspCopyPackageInfo(ppPackageInfo);
    if (Status != SEC_E_OK)
        return Status;

    *pcPackages = 1;
    return SEC_E_OK;
}


static
SECURITY_STATUS
SEC_ENTRY
CsspQuerySecurityPackageInfoW(
    _In_ SEC_WCHAR *pszPackageName,
    _Out_ PSecPkgInfoW *ppPackageInfo)
{
    SECURITY_STATUS Status;

    if (pszPackageName == NULL || _wcsicmp(pszPackageName, CSSP_PACKAGE_NAME) != 0)
        return SEC_E_SECPKG_NOT_FOUND;

    Status = CsspInitMaxToken();
    if (Status != SEC_E_OK)
        return Status;

    return CsspCopyPackageInfo(ppPackageInfo);
}


/**
 * @brief Acquires the Schannel and TSSSP credentials behind one CREDSSP credential.
 *
 * pAuthData is a CREDSSP_CRED, a CREDSSP_CRED_EX, or directly a Schannel
 * or password credential, picked by its first DWORD.
 */
static
SECURITY_STATUS
SEC_ENTRY
CsspAcquireCredentialsHandleW(
    _In_opt_ SEC_WCHAR *pszPrincipal,
    _In_ SEC_WCHAR *pszPackage,
    _In_ ULONG fCredentialUse,
    _In_opt_ PVOID pvLogonId,
    _In_opt_ PVOID pAuthData,
    _In_opt_ SEC_GET_KEY_FN pGetKeyFn,
    _In_opt_ PVOID pvGetKeyArgument,
    _Out_ PCredHandle phCredential,
    _Out_opt_ PTimeStamp ptsExpiry)
{
    PCSSP_CREDENTIAL Credential;
    PVOID SchannelCred = NULL;
    PVOID SpnegoCred = NULL;
    PDWORD FlagsField = NULL;
    DWORD SavedFlags = 0;
    CredHandle Tls;
    CredHandle Tsssp;
    SECURITY_STATUS Status;

    if (pszPackage == NULL || _wcsnicmp(pszPackage, CSSP_PACKAGE_NAME, ARRAYSIZE(CSSP_PACKAGE_NAME)) != 0)
        return SEC_E_SECPKG_NOT_FOUND;

    if (pAuthData != NULL)
    {
        switch (*(PDWORD)pAuthData)
        {
            case CredsspPasswordCreds:
            case CredsspCertificateCreds:
                SpnegoCred = pAuthData;
                break;

            case CredsspSchannelCreds:
                SchannelCred = pAuthData;
                break;

            case CredsspCredEx:
                SchannelCred = ((PCREDSSP_CRED_EX)pAuthData)->Cred.pSchannelCred;
                SpnegoCred = pAuthData;
                break;

            default:
                SchannelCred = ((PCREDSSP_CRED)pAuthData)->pSchannelCred;
                SpnegoCred = ((PCREDSSP_CRED)pAuthData)->pSpnegoCred;
                break;
        }
    }

    if (SchannelCred != NULL)
    {
        if (*(PDWORD)SchannelCred == SCH_CREDENTIALS_VERSION)
            FlagsField = &((PSCH_CREDENTIALS)SchannelCred)->dwFlags;
        else
            FlagsField = &((PSCHANNEL_CRED)SchannelCred)->dwFlags;

        SavedFlags = *FlagsField;
        *FlagsField = SavedFlags | CSSP_TLS_CRED_FLAGS;
    }

    Status = AcquireCredentialsHandleW(pszPrincipal,
                                       (SEC_WCHAR*)CSSP_TLS_PACKAGE,
                                       fCredentialUse,
                                       pvLogonId,
                                       SchannelCred,
                                       pGetKeyFn,
                                       pvGetKeyArgument,
                                       &Tls,
                                       ptsExpiry);

    if (FlagsField != NULL)
        *FlagsField = SavedFlags;

    if (Status != SEC_E_OK)
        return Status;

    Status = AcquireCredentialsHandleW(pszPrincipal,
                                       (SEC_WCHAR*)TS_SSP_NAME,
                                       fCredentialUse,
                                       pvLogonId,
                                       SpnegoCred,
                                       pGetKeyFn,
                                       pvGetKeyArgument,
                                       &Tsssp,
                                       ptsExpiry);
    if (Status != SEC_E_OK)
    {
        FreeCredentialsHandle(&Tls);
        return Status;
    }

    Credential = CsspAlloc(sizeof(*Credential));
    if (Credential == NULL)
    {
        Status = SEC_E_INSUFFICIENT_MEMORY;
        goto Fail;
    }

    /* The server binds its certificate into the exchange */
    if (fCredentialUse & SECPKG_CRED_INBOUND)
    {
        Status = SEC_E_INVALID_PARAMETER;
        if (SchannelCred != NULL)
        {
            Status = CsspGetCertificateBlob(SchannelCred,
                                            &Credential->CertificateBlob,
                                            &Credential->CertificateBlobLength);
        }
        if (Status != SEC_E_OK)
        {
            CsspFree(Credential);
            goto Fail;
        }
    }

    Credential->Schannel = Tls;
    Credential->Tsssp = Tsssp;
    CsspSetHandle(phCredential, Credential);
    return SEC_E_OK;

Fail:
    FreeCredentialsHandle(&Tls);
    FreeCredentialsHandle(&Tsssp);
    return Status;
}


static
SECURITY_STATUS
SEC_ENTRY
CsspFreeCredentialsHandle(
    _In_ PCredHandle phCredential)
{
    PCSSP_CREDENTIAL Credential = CsspCredential(phCredential);
    SECURITY_STATUS Result = SEC_E_OK;
    SECURITY_STATUS Status;

    if (Credential == NULL)
        return SEC_E_INVALID_HANDLE;

    Status = FreeCredentialsHandle(&Credential->Schannel);
    if (Status != SEC_E_OK)
        Result = Status;
    Status = FreeCredentialsHandle(&Credential->Tsssp);
    if (Status != SEC_E_OK)
        Result = Status;

    CsspFree(Credential->CertificateBlob);
    CsspFree(Credential);
    return Result;
}


/* Requirements for the TLS leg: no delegation or mutual auth there, the server certificate is TSSSP's to judge */
#define CSSP_TLS_CLIENT_REQ(Req)    (((Req) & ~(ISC_REQ_DELEGATE | ISC_REQ_MUTUAL_AUTH)) | ISC_REQ_MANUAL_CRED_VALIDATION)

/* Client TLS attributes, kept with the bit values the server side uses */
static
ULONG
CsspClientTlsAttributes(
    _In_ ULONG Attributes)
{
    ULONG Result = Attributes & (ISC_RET_CONNECTION | ISC_RET_ALLOCATED_MEMORY);

    if (Attributes & ISC_RET_STREAM)
        Result |= ASC_RET_STREAM;
    return Result;
}


static
VOID
CsspFreeFirst(
    _Inout_ PCSSP_CONTEXT Context)
{
    if (Context->First.pvBuffer == NULL)
        return;

    SecureZeroMemory(Context->First.pvBuffer, Context->First.cbBuffer);
    if (Context->FirstOwned)
        CsspFree(Context->First.pvBuffer);
    else
        FreeContextBuffer(Context->First.pvBuffer);
    Context->First.pvBuffer = NULL;
    Context->First.cbBuffer = 0;
}


/**
 * @brief Collects what TSSSP needs to judge the server certificate.
 *
 * The chain is a run of {DWORD length, encoded certificate} starting with
 * the server certificate. A stapled OCSP response comes along when present.
 */
static
SECURITY_STATUS
CsspSerializeServerChain(
    _Inout_ PCSSP_CONTEXT Context,
    _In_ PCCERT_CONTEXT Certificate)
{
    CERT_CHAIN_PARA Para;
    PCCERT_CHAIN_CONTEXT Chain = NULL;
    PCERT_SIMPLE_CHAIN Simple;
    PCCERT_CONTEXT Element;
    PUCHAR Blob;
    PUCHAR Cursor;
    ULONG64 Total = 0;
    DWORD Size = 0;
    ULONG Index;
    SECURITY_STATUS Status = SEC_E_OK;

    if (CertGetCertificateContextProperty(Certificate, CERT_OCSP_RESPONSE_PROP_ID, NULL, &Size) && Size != 0)
    {
        Context->Ocsp = LocalAlloc(LPTR, Size);
        if (Context->Ocsp == NULL)
            return SEC_E_INSUFFICIENT_MEMORY;

        if (!CertGetCertificateContextProperty(Certificate, CERT_OCSP_RESPONSE_PROP_ID, Context->Ocsp, &Size))
        {
            LocalFree(Context->Ocsp);
            Context->Ocsp = NULL;
            return SEC_E_UNKNOWN_CREDENTIALS;
        }
        Context->OcspLength = Size;
    }

    ZeroMemory(&Para, sizeof(Para));
    Para.cbSize = sizeof(Para);
    if (!CertGetCertificateChain(NULL, Certificate, NULL, Certificate->hCertStore, &Para, 0, NULL, &Chain) ||
        Chain->cChain == 0)
    {
        Status = SEC_E_UNKNOWN_CREDENTIALS;
        goto Quit;
    }

    Simple = Chain->rgpChain[0];
    for (Index = 0; Index < Simple->cElement; Index++)
        Total += sizeof(DWORD) + (ULONG64)Simple->rgpElement[Index]->pCertContext->cbCertEncoded;

    if (Total > MAXDWORD)
    {
        Status = STATUS_INTEGER_OVERFLOW;
        goto Quit;
    }

    Blob = LocalAlloc(LPTR, (SIZE_T)Total);
    if (Blob == NULL)
    {
        Status = SEC_E_INSUFFICIENT_MEMORY;
        goto Quit;
    }

    Cursor = Blob;
    for (Index = 0; Index < Simple->cElement; Index++)
    {
        Element = Simple->rgpElement[Index]->pCertContext;
        CopyMemory(Cursor, &Element->cbCertEncoded, sizeof(DWORD));
        CopyMemory(Cursor + sizeof(DWORD), Element->pbCertEncoded, Element->cbCertEncoded);
        Cursor += sizeof(DWORD) + Element->cbCertEncoded;
    }

    Context->Chain = Blob;
    Context->ChainLength = (ULONG)Total;

Quit:
    if (Chain != NULL)
        CertFreeCertificateChain(Chain);
    return Status;
}


/* First call: open the TLS handshake and let TSSSP write its first request */
static
SECURITY_STATUS
CsspInitFirst(
    _In_ PCSSP_CREDENTIAL Credential,
    _In_opt_ SEC_WCHAR *pszTargetName,
    _In_ ULONG fContextReq,
    _In_ ULONG TargetDataRep,
    _Inout_opt_ PCtxtHandle phNewContext,
    _Inout_ PSecBufferDesc pOutput,
    _Out_ PULONG pfContextAttr,
    _Out_opt_ PTimeStamp ptsExpiry)
{
    PCSSP_CONTEXT Context;
    CtxtHandle Tls;
    SIZE_T TargetSize;
    ULONG Index;
    SECURITY_STATUS Status;

    if (phNewContext == NULL)
        return SEC_E_INVALID_HANDLE;

    Status = InitializeSecurityContextW(&Credential->Schannel,
                                        NULL,
                                        pszTargetName,
                                        CSSP_TLS_CLIENT_REQ(fContextReq),
                                        0,
                                        TargetDataRep,
                                        NULL,
                                        0,
                                        &Tls,
                                        pOutput,
                                        pfContextAttr,
                                        ptsExpiry);
    if (FAILED(Status))
        return Status;

    /* A TLS client cannot be done before the server spoke */
    if (Status != SEC_I_CONTINUE_NEEDED)
    {
        DeleteSecurityContext(&Tls);
        return SEC_E_INTERNAL_ERROR;
    }

    Context = CsspAlloc(sizeof(*Context));
    if (Context == NULL)
    {
        Status = SEC_E_INSUFFICIENT_MEMORY;
        goto Fail;
    }

    Context->Client = TRUE;
    Context->Schannel = Tls;
    Context->FirstDesc.ulVersion = pOutput->ulVersion;
    Context->FirstDesc.cBuffers = 1;
    Context->FirstDesc.pBuffers = &Context->First;
    Context->First.BufferType = SECBUFFER_TOKEN;

    if (!(*pfContextAttr & ISC_RET_ALLOCATED_MEMORY))
    {
        Status = CsspInitMaxToken();
        if (Status != SEC_E_OK)
            goto Fail;

        Context->First.pvBuffer = CsspAlloc(CsspMaxToken);
        if (Context->First.pvBuffer == NULL)
        {
            Status = SEC_E_INSUFFICIENT_MEMORY;
            goto Fail;
        }
        Context->First.cbBuffer = CsspMaxToken;
        Context->FirstCapacity = CsspMaxToken;
        Context->FirstOwned = TRUE;
    }

    Status = InitializeSecurityContextW(&Credential->Tsssp,
                                        NULL,
                                        pszTargetName,
                                        fContextReq,
                                        0,
                                        TargetDataRep,
                                        NULL,
                                        0,
                                        &Context->Tsssp,
                                        &Context->FirstDesc,
                                        &Context->FirstAttributes,
                                        &Context->FirstExpiry);
    if (FAILED(Status))
        goto Fail;
    Context->HasTsssp = TRUE;

    if (pszTargetName != NULL)
    {
        TargetSize = (wcslen(pszTargetName) + 1) * sizeof(WCHAR);
        Context->Target = CsspAlloc(TargetSize);
        if (Context->Target == NULL)
        {
            Status = SEC_E_INSUFFICIENT_MEMORY;
            goto Fail;
        }
        CopyMemory(Context->Target, pszTargetName, TargetSize);
    }

    CsspSetHandle(phNewContext, Context);
    return Status;

Fail:
    if (*pfContextAttr & ISC_RET_ALLOCATED_MEMORY)
    {
        for (Index = 0; Index < pOutput->cBuffers; Index++)
        {
            if (pOutput->pBuffers[Index].pvBuffer == NULL)
                continue;
            FreeContextBuffer(pOutput->pBuffers[Index].pvBuffer);
            pOutput->pBuffers[Index].pvBuffer = NULL;
            pOutput->pBuffers[Index].cbBuffer = 0;
        }
    }

    DeleteSecurityContext(&Tls);
    if (Context != NULL)
    {
        if (Context->HasTsssp)
            DeleteSecurityContext(&Context->Tsssp);
        CsspFreeFirst(Context);
        CsspFree(Context->Target);
        CsspFree(Context);
    }
    return Status;
}


/* The TLS handshake ended: learn the channel and the server certificate */
static
SECURITY_STATUS
CsspClientTlsDone(
    _Inout_ PCSSP_CONTEXT Context,
    _In_ ULONG Attributes)
{
    PCCERT_CONTEXT Certificate = NULL;
    SECURITY_STATUS Status;

    Context->State |= CSSP_TLS_DONE;
    Context->TlsAttributes = CsspClientTlsAttributes(Attributes);

    Status = QueryContextAttributesW(&Context->Schannel,
                                     (Context->TlsAttributes & ASC_RET_STREAM) ?
                                     SECPKG_ATTR_STREAM_SIZES : SECPKG_ATTR_SIZES,
                                     &Context->Sizes);
    if (FAILED(Status))
        return Status;

    Status = QueryContextAttributesW(&Context->Schannel, SECPKG_ATTR_REMOTE_CERT_CONTEXT, &Certificate);
    if (FAILED(Status))
        return Status;

    Status = CsspSerializeServerChain(Context, Certificate);
    CertFreeCertificateContext(Certificate);
    return Status;
}


/* Sends the first TSRequest right behind the last handshake flight */
static
SECURITY_STATUS
CsspAppendFirst(
    _Inout_ PCSSP_CONTEXT Context,
    _Inout_ PSecBufferDesc pOutput,
    _In_ ULONG Capacity)
{
    PSecBuffer Out = &pOutput->pBuffers[0];
    PUCHAR Joined;
    SECURITY_STATUS Status;

    Status = CsspEncryptToken(Context, &Context->FirstDesc, Context->FirstCapacity);
    if (FAILED(Status))
        return Status;

    if (Context->TlsAttributes & ASC_RET_ALLOCATED_MEMORY)
    {
        /* The encrypted copy replaced the TSSSP buffer and is ours now */
        Context->FirstOwned = TRUE;

        Joined = CsspAlloc(Out->cbBuffer + Context->First.cbBuffer);
        if (Joined == NULL)
            return SEC_E_INSUFFICIENT_MEMORY;

        CopyMemory(Joined, Out->pvBuffer, Out->cbBuffer);
        FreeContextBuffer(Out->pvBuffer);
        Out->pvBuffer = Joined;
    }
    else if (Capacity < Out->cbBuffer + Context->First.cbBuffer)
    {
        return SEC_E_INSUFFICIENT_MEMORY;
    }

    CopyMemory((PUCHAR)Out->pvBuffer + Out->cbBuffer, Context->First.pvBuffer, Context->First.cbBuffer);
    Out->cbBuffer += Context->First.cbBuffer;
    CsspFreeFirst(Context);

    Context->State |= CSSP_TSSSP_STARTED;
    return SEC_I_CONTINUE_NEEDED;
}


/* Feeds one server TSRequest to TSSSP, with the server chain on the first round */
static
SECURITY_STATUS
CsspClientTsssp(
    _In_ PCSSP_CREDENTIAL Credential,
    _Inout_ PCSSP_CONTEXT Context,
    _In_ ULONG fContextReq,
    _In_ ULONG TargetDataRep,
    _Inout_ PSecBufferDesc pInput,
    _Inout_ PSecBufferDesc pOutput,
    _Out_ PULONG pfContextAttr,
    _Out_opt_ PTimeStamp ptsExpiry)
{
    SecBuffer Buffers[3];
    PSecBuffer SavedBuffers;
    ULONG SavedCount;
    ULONG Count = 1;
    SECURITY_STATUS Status;

    Buffers[0] = pInput->pBuffers[0];
    if (Context->Chain != NULL)
    {
        Buffers[Count].BufferType = SECBUFFER_TOKEN | SECBUFFER_READONLY;
        Buffers[Count].cbBuffer = Context->ChainLength;
        Buffers[Count].pvBuffer = Context->Chain;
        Count++;

        if (Context->Ocsp != NULL)
        {
            Buffers[Count].BufferType = SECBUFFER_TOKEN | SECBUFFER_READONLY;
            Buffers[Count].cbBuffer = Context->OcspLength;
            Buffers[Count].pvBuffer = Context->Ocsp;
            Count++;
        }
    }

    SavedBuffers = pInput->pBuffers;
    SavedCount = pInput->cBuffers;
    pInput->pBuffers = Buffers;
    pInput->cBuffers = Count;

    Status = InitializeSecurityContextW(&Credential->Tsssp,
                                        &Context->Tsssp,
                                        Context->Target,
                                        fContextReq,
                                        0,
                                        TargetDataRep,
                                        pInput,
                                        0,
                                        &Context->Tsssp,
                                        pOutput,
                                        pfContextAttr,
                                        ptsExpiry);

    pInput->pBuffers = SavedBuffers;
    pInput->cBuffers = SavedCount;

    /* The chain is only needed once */
    if (Context->Chain != NULL)
    {
        LocalFree(Context->Chain);
        Context->Chain = NULL;
        Context->ChainLength = 0;
    }

    if (Status == SEC_E_OK)
        Context->State |= CSSP_TSSSP_DONE;
    return Status;
}


/**
 * @brief Client side of CredSSP.
 *
 * The first call opens TLS and has TSSSP write its first request, which
 * rides out behind the last handshake flight. After that every server
 * TSRequest is opened from TLS for TSSSP, and every TSSSP answer goes
 * back out through TLS.
 */
static
SECURITY_STATUS
SEC_ENTRY
CsspInitializeSecurityContextW(
    _In_opt_ PCredHandle phCredential,
    _In_opt_ PCtxtHandle phContext,
    _In_opt_ SEC_WCHAR *pszTargetName,
    _In_ ULONG fContextReq,
    _In_ ULONG Reserved1,
    _In_ ULONG TargetDataRep,
    _In_opt_ PSecBufferDesc pInput,
    _In_ ULONG Reserved2,
    _Inout_opt_ PCtxtHandle phNewContext,
    _Inout_opt_ PSecBufferDesc pOutput,
    _Out_ PULONG pfContextAttr,
    _Out_opt_ PTimeStamp ptsExpiry)
{
    PCSSP_CREDENTIAL Credential = CsspCredential(phCredential);
    PCSSP_CONTEXT Context = CsspContext(phContext);
    SecBuffer Original;
    SECURITY_STATUS Result;
    SECURITY_STATUS Status;
    ULONG Capacity;

    UNREFERENCED_PARAMETER(Reserved1);
    UNREFERENCED_PARAMETER(Reserved2);

    if (Credential == NULL)
        return SEC_E_INVALID_HANDLE;

    if (pOutput == NULL || pOutput->pBuffers == NULL)
        return SEC_E_INVALID_TOKEN;

    if (pfContextAttr == NULL)
        return SEC_E_INVALID_PARAMETER;

    if (Context == NULL)
    {
        if (phContext != NULL)
            return SEC_E_INVALID_HANDLE;

        return CsspInitFirst(Credential, pszTargetName, fContextReq, TargetDataRep,
                             phNewContext, pOutput, pfContextAttr, ptsExpiry);
    }

    Original = pOutput->pBuffers[0];
    Capacity = Original.cbBuffer;

    if (!(Context->State & CSSP_TLS_DONE))
    {
        CsspSetHandle(phNewContext, Context);

        Status = InitializeSecurityContextW(&Credential->Schannel,
                                            &Context->Schannel,
                                            Context->Target,
                                            CSSP_TLS_CLIENT_REQ(fContextReq),
                                            0,
                                            TargetDataRep,
                                            pInput,
                                            0,
                                            &Context->Schannel,
                                            pOutput,
                                            pfContextAttr,
                                            ptsExpiry);
        if (Status != SEC_E_OK)
            return Status;

        Status = CsspClientTlsDone(Context, *pfContextAttr);
        if (FAILED(Status))
            return Status;

        if (pOutput->pBuffers[0].cbBuffer != 0)
            return CsspAppendFirst(Context, pOutput, Capacity);

        /* No closing flight: the first request goes out on its own below */
        if ((fContextReq & ISC_REQ_ALLOCATE_MEMORY) &&
            pOutput->pBuffers[0].pvBuffer != NULL &&
            pOutput->pBuffers[0].pvBuffer != Original.pvBuffer)
        {
            FreeContextBuffer(pOutput->pBuffers[0].pvBuffer);
        }
        pOutput->pBuffers[0] = Original;
    }

    if (Context->State & CSSP_TSSSP_DONE)
    {
        CsspSetHandle(phNewContext, Context);
        return InitializeSecurityContextW(&Credential->Schannel,
                                          &Context->Schannel,
                                          Context->Target,
                                          CSSP_TLS_CLIENT_REQ(fContextReq),
                                          0,
                                          TargetDataRep,
                                          pInput,
                                          0,
                                          &Context->Schannel,
                                          pOutput,
                                          pfContextAttr,
                                          ptsExpiry);
    }

    if (Context->State & CSSP_TSSSP_STARTED)
    {
        if (pInput == NULL)
            return SEC_E_INVALID_PARAMETER;

        Status = CsspDecryptToken(Context, pInput);
        if (Status == SEC_I_RENEGOTIATE)
        {
            Status = InitializeSecurityContextW(&Credential->Schannel,
                                                &Context->Schannel,
                                                Context->Target,
                                                CSSP_TLS_CLIENT_REQ(fContextReq),
                                                0,
                                                TargetDataRep,
                                                pInput,
                                                0,
                                                &Context->Schannel,
                                                pOutput,
                                                pfContextAttr,
                                                ptsExpiry);
            return (Status == SEC_E_OK) ? SEC_I_CONTINUE_NEEDED : Status;
        }
        if (Status != SEC_E_OK)
            return Status;

        Result = CsspClientTsssp(Credential, Context, fContextReq, TargetDataRep,
                                 pInput, pOutput, pfContextAttr, ptsExpiry);
        if (FAILED(Result))
            return Result;
    }
    else
    {
        /* The first request goes out by itself */
        if (Context->TlsAttributes & ASC_RET_ALLOCATED_MEMORY)
        {
            pOutput->pBuffers[0] = Context->First;
            Context->First.pvBuffer = NULL;
            Context->First.cbBuffer = 0;
        }
        else
        {
            if (pOutput->pBuffers[0].cbBuffer < Context->First.cbBuffer)
                return SEC_E_INSUFFICIENT_MEMORY;

            pOutput->pBuffers[0].cbBuffer = Context->First.cbBuffer;
            pOutput->pBuffers[0].BufferType = Context->First.BufferType;
            CopyMemory(pOutput->pBuffers[0].pvBuffer, Context->First.pvBuffer, Context->First.cbBuffer);
            CsspFreeFirst(Context);
        }

        if (ptsExpiry != NULL)
            *ptsExpiry = Context->FirstExpiry;
        *pfContextAttr = Context->FirstAttributes;
        Context->State |= CSSP_TSSSP_STARTED;
        Result = SEC_I_CONTINUE_NEEDED;
    }

    if (pOutput->pBuffers[0].cbBuffer != 0)
    {
        Status = CsspEncryptToken(Context, pOutput, Capacity);
        if (FAILED(Status))
            return Status;
    }

    CsspSetHandle(phNewContext, Context);
    return Result;
}


/* First call: start the TLS handshake */
static
SECURITY_STATUS
CsspAcceptFirst(
    _In_ PCSSP_CREDENTIAL Credential,
    _In_opt_ PSecBufferDesc pInput,
    _In_ ULONG fContextReq,
    _In_ ULONG TargetDataRep,
    _Inout_opt_ PCtxtHandle phNewContext,
    _Inout_ PSecBufferDesc pOutput,
    _Out_ PULONG pfContextAttr,
    _Out_opt_ PTimeStamp ptsExpiry)
{
    PCSSP_CONTEXT Context;
    CtxtHandle Tls;
    SECURITY_STATUS Status;

    if (phNewContext == NULL)
        return SEC_E_INVALID_HANDLE;

    Status = AcceptSecurityContext(&Credential->Schannel,
                                   NULL,
                                   pInput,
                                   fContextReq & ~ASC_REQ_MUTUAL_AUTH,
                                   TargetDataRep,
                                   &Tls,
                                   pOutput,
                                   pfContextAttr,
                                   ptsExpiry);
    if (Status == SEC_I_CONTINUE_NEEDED)
    {
        Context = CsspAlloc(sizeof(*Context));
        if (Context == NULL)
        {
            DeleteSecurityContext(&Tls);
            return SEC_E_INSUFFICIENT_MEMORY;
        }

        Context->Schannel = Tls;
        CsspSetHandle(phNewContext, Context);
        return Status;
    }

    /* A TLS server cannot be done after one message */
    if (Status == SEC_E_OK)
        DeleteSecurityContext(&Tls);

    if (Status != SEC_E_INCOMPLETE_MESSAGE && Status != SEC_I_INCOMPLETE_CREDENTIALS)
        Status = SEC_E_INTERNAL_ERROR;

    return Status;
}


/**
 * @brief Server side of CredSSP.
 *
 * The first rounds run the TLS handshake. After that every input is a
 * TLS protected TSRequest that goes to TSSSP in the clear, and every
 * TSSSP answer goes back out through TLS.
 */
static
SECURITY_STATUS
SEC_ENTRY
CsspAcceptSecurityContext(
    _In_opt_ PCredHandle phCredential,
    _In_opt_ PCtxtHandle phContext,
    _In_opt_ PSecBufferDesc pInput,
    _In_ ULONG fContextReq,
    _In_ ULONG TargetDataRep,
    _Inout_opt_ PCtxtHandle phNewContext,
    _Inout_opt_ PSecBufferDesc pOutput,
    _Out_ PULONG pfContextAttr,
    _Out_opt_ PTimeStamp ptsExpiry)
{
    PCSSP_CREDENTIAL Credential = CsspCredential(phCredential);
    PCSSP_CONTEXT Context = CsspContext(phContext);
    SecBuffer TlsBuffers[2];
    SecBuffer TsBuffers[2];
    SecBufferDesc TlsDesc;
    SecBufferDesc TsDesc;
    SecBufferDesc SavedDesc;
    SecBuffer SavedOutput;
    SecBuffer SavedToken;
    PSecBuffer Token = NULL;
    PSecBuffer Empty = NULL;
    BOOLEAN TlsJustDone = FALSE;
    BOOLEAN TokenMoved = FALSE;
    ULONG Capacity;
    ULONG Index;
    ULONG Type;
    SECURITY_STATUS Status;

    if (Credential == NULL)
        return SEC_E_INVALID_HANDLE;

    if (pOutput == NULL || pOutput->pBuffers == NULL)
        return SEC_E_INVALID_TOKEN;

    if (Context == NULL)
    {
        if (phContext != NULL)
            return SEC_E_INVALID_HANDLE;

        return CsspAcceptFirst(Credential, pInput, fContextReq, TargetDataRep,
                               phNewContext, pOutput, pfContextAttr, ptsExpiry);
    }

    Capacity = pOutput->pBuffers[0].cbBuffer;
    SavedOutput = pOutput->pBuffers[0];

    if (!(Context->State & CSSP_TLS_DONE))
    {
        if (pInput == NULL || pInput->pBuffers == NULL || pInput->cBuffers == 0)
            return SEC_E_INVALID_PARAMETER;

        CsspSetHandle(phNewContext, Context);

        for (Index = 0; Index < pInput->cBuffers; Index++)
        {
            Type = pInput->pBuffers[Index].BufferType & ~SECBUFFER_ATTRMASK;
            if (Type == SECBUFFER_TOKEN && pInput->pBuffers[Index].cbBuffer != 0)
                Token = &pInput->pBuffers[Index];
            else if (Type == SECBUFFER_EMPTY)
                Empty = &pInput->pBuffers[Index];
        }

        if (Token == NULL)
            return SEC_E_INVALID_PARAMETER;

        TlsBuffers[0] = *Token;
        TlsBuffers[1].BufferType = SECBUFFER_EMPTY;
        TlsBuffers[1].cbBuffer = 0;
        TlsBuffers[1].pvBuffer = NULL;
        TlsDesc.ulVersion = SECBUFFER_VERSION;
        TlsDesc.cBuffers = ARRAYSIZE(TlsBuffers);
        TlsDesc.pBuffers = TlsBuffers;

        Status = AcceptSecurityContext(&Credential->Schannel,
                                       &Context->Schannel,
                                       &TlsDesc,
                                       fContextReq & ~ASC_REQ_MUTUAL_AUTH,
                                       TargetDataRep,
                                       &Context->Schannel,
                                       pOutput,
                                       pfContextAttr,
                                       ptsExpiry);
        if (Status != SEC_E_OK)
        {
            *Token = TlsBuffers[0];
            if (Empty != NULL)
                *Empty = TlsBuffers[1];
            return Status;
        }

        if (Empty != NULL)
            *Empty = TlsBuffers[1];

        Context->State |= CSSP_TLS_DONE;
        Context->TlsAttributes = *pfContextAttr & CSSP_TLS_ATTRIBUTES;

        Status = QueryContextAttributesW(&Context->Schannel,
                                         (Context->TlsAttributes & ASC_RET_STREAM) ?
                                         SECPKG_ATTR_STREAM_SIZES : SECPKG_ATTR_SIZES,
                                         &Context->Sizes);
        if (Status != SEC_E_OK)
            return Status;

        /* The last handshake flight goes out first */
        if (pOutput->pBuffers[0].cbBuffer != 0)
            return SEC_I_CONTINUE_NEEDED;

        if (TlsBuffers[1].cbBuffer == 0)
            return SEC_E_INVALID_TOKEN;

        /* The first TSRequest came along with the handshake */
        if (Token->cbBuffer < TlsBuffers[1].cbBuffer)
            return STATUS_INTEGER_OVERFLOW;

        SavedToken = *Token;
        Token->pvBuffer = (PUCHAR)Token->pvBuffer + Token->cbBuffer - TlsBuffers[1].cbBuffer;
        Token->cbBuffer = TlsBuffers[1].cbBuffer;
        TokenMoved = TRUE;
        TlsJustDone = TRUE;
    }

    if (Context->State & CSSP_TSSSP_DONE)
    {
        CsspSetHandle(phNewContext, Context);
        return AcceptSecurityContext(&Credential->Schannel,
                                     &Context->Schannel,
                                     pInput,
                                     fContextReq & ~ASC_REQ_MUTUAL_AUTH,
                                     TargetDataRep,
                                     &Context->Schannel,
                                     pOutput,
                                     pfContextAttr,
                                     ptsExpiry);
    }

    if (pInput != NULL)
    {
        Status = CsspDecryptToken(Context, pInput);
        if (Status != SEC_E_OK)
        {
            if (TokenMoved)
            {
                if (Status == SEC_E_INCOMPLETE_MESSAGE)
                {
                    if (Empty != NULL)
                    {
                        *Empty = *Token;
                        Empty->BufferType = SECBUFFER_EXTRA;
                        Status = SEC_I_CONTINUE_NEEDED;
                    }
                    else
                    {
                        Status = SEC_E_INVALID_PARAMETER;
                    }
                }
                *Token = SavedToken;
            }
            return Status;
        }

        if (!(Context->State & CSSP_TSSSP_STARTED))
        {
            if (TlsJustDone)
                pOutput->pBuffers[0] = SavedOutput;

            TsBuffers[0] = pInput->pBuffers[0];
            TsBuffers[0].BufferType = SECBUFFER_TOKEN;
            TsBuffers[1].BufferType = SECBUFFER_TOKEN | SECBUFFER_READONLY;
            TsBuffers[1].cbBuffer = Credential->CertificateBlobLength;
            TsBuffers[1].pvBuffer = Credential->CertificateBlob;
            TsDesc.cBuffers = 2;
        }
        else
        {
            TsBuffers[0] = pInput->pBuffers[0];
            TsDesc.cBuffers = 1;
        }
        TsDesc.ulVersion = SECBUFFER_VERSION;
        TsDesc.pBuffers = TsBuffers;
    }

    Status = AcceptSecurityContext(&Credential->Tsssp,
                                   (Context->State & CSSP_TSSSP_STARTED) ? &Context->Tsssp : NULL,
                                   pInput ? &TsDesc : NULL,
                                   fContextReq,
                                   TargetDataRep,
                                   &Context->Tsssp,
                                   pOutput,
                                   pfContextAttr,
                                   ptsExpiry);

    if (TokenMoved)
        *Token = SavedToken;

    if (FAILED(Status))
        return Status;

    CsspSetHandle(phNewContext, Context);

    if (Status != SEC_E_OK)
        Context->State |= CSSP_TSSSP_STARTED;
    else
        Context->State |= CSSP_TSSSP_DONE;

    if (pOutput->pBuffers[0].cbBuffer != 0)
    {
        SECURITY_STATUS EncryptStatus;

        SavedDesc = *pOutput;
        EncryptStatus = CsspEncryptToken(Context, &SavedDesc, Capacity);
        if (FAILED(EncryptStatus))
            Status = EncryptStatus;
    }

    return Status;
}


static
SECURITY_STATUS
SEC_ENTRY
CsspDeleteSecurityContext(
    _In_ PCtxtHandle phContext)
{
    PCSSP_CONTEXT Context = CsspContext(phContext);
    SECURITY_STATUS Result = SEC_E_OK;
    SECURITY_STATUS Status;

    if (Context == NULL)
        return SEC_E_INVALID_HANDLE;

    Status = DeleteSecurityContext(&Context->Schannel);
    if (Status != SEC_E_OK)
        Result = Status;

    if (Context->HasTsssp || (Context->State & (CSSP_TSSSP_STARTED | CSSP_TSSSP_DONE)))
    {
        Status = DeleteSecurityContext(&Context->Tsssp);
        if (Status != SEC_E_OK)
            Result = Status;
    }

    if (Context->Pending != NULL)
    {
        SecureZeroMemory(Context->Pending, Context->PendingLength);
        CsspFree(Context->Pending);
    }

    CsspFreeFirst(Context);
    CsspFree(Context->Target);
    if (Context->Chain != NULL)
        LocalFree(Context->Chain);
    if (Context->Ocsp != NULL)
        LocalFree(Context->Ocsp);

    CsspFree(Context);
    return Result;
}


/**
 * @brief Attributes with the high bit set come from TSSSP, the rest from TLS.
 *
 * SECPKG_ALT_ATTR alone returns a copy of the TSSSP context handle.
 */
static
SECURITY_STATUS
SEC_ENTRY
CsspQueryContextAttributesW(
    _In_ PCtxtHandle phContext,
    _In_ ULONG ulAttribute,
    _Out_ PVOID pBuffer)
{
    PCSSP_CONTEXT Context = CsspContext(phContext);
    PCtxtHandle Copy;
    ULONG Attribute;

    if (Context == NULL)
        return SEC_E_INVALID_HANDLE;

    if (ulAttribute & SECPKG_ALT_ATTR)
    {
        Attribute = ulAttribute & ~SECPKG_ALT_ATTR;
        if (Attribute == 0)
        {
            if (!(Context->State & CSSP_TSSSP_DONE))
                return SEC_E_INVALID_HANDLE;

            Copy = CsspAlloc(sizeof(*Copy));
            if (Copy == NULL)
                return SEC_E_INSUFFICIENT_MEMORY;

            *Copy = Context->Tsssp;
            *(PCtxtHandle*)pBuffer = Copy;
            return SEC_E_OK;
        }

        return QueryContextAttributesW(&Context->Tsssp, Attribute, pBuffer);
    }

    if (!(Context->State & CSSP_TLS_DONE))
        return SEC_E_INVALID_HANDLE;

    return QueryContextAttributesW(&Context->Schannel, ulAttribute, pBuffer);
}


static
SECURITY_STATUS
SEC_ENTRY
CsspImpersonateSecurityContext(
    _In_ PCtxtHandle phContext)
{
    PCSSP_CONTEXT Context = CsspContext(phContext);

    if (Context == NULL)
        return SEC_E_INVALID_HANDLE;

    return ImpersonateSecurityContext(&Context->Tsssp);
}


static
SECURITY_STATUS
SEC_ENTRY
CsspRevertSecurityContext(
    _In_ PCtxtHandle phContext)
{
    PCSSP_CONTEXT Context = CsspContext(phContext);

    if (Context == NULL)
        return SEC_E_INVALID_HANDLE;

    return RevertSecurityContext(&Context->Tsssp);
}


static
SECURITY_STATUS
SEC_ENTRY
CsspQuerySecurityContextToken(
    _In_ PCtxtHandle phContext,
    _Out_ PVOID *Token)
{
    PCSSP_CONTEXT Context = CsspContext(phContext);

    if (Context == NULL)
        return SEC_E_INVALID_HANDLE;

    return QuerySecurityContextToken(&Context->Tsssp, Token);
}


static
SECURITY_STATUS
SEC_ENTRY
CsspApplyControlToken(
    _In_ PCtxtHandle phContext,
    _In_ PSecBufferDesc pInput)
{
    PCSSP_CONTEXT Context = CsspContext(phContext);

    if (Context == NULL)
        return SEC_E_INVALID_HANDLE;

    return ApplyControlToken(&Context->Schannel, pInput);
}


static
SECURITY_STATUS
SEC_ENTRY
CsspMakeSignature(
    _In_ PCtxtHandle phContext,
    _In_ ULONG fQOP,
    _In_ PSecBufferDesc pMessage,
    _In_ ULONG MessageSeqNo)
{
    PCSSP_CONTEXT Context = CsspContext(phContext);

    if (Context == NULL)
        return SEC_E_INVALID_HANDLE;

    return MakeSignature(&Context->Schannel, fQOP, pMessage, MessageSeqNo);
}


static
SECURITY_STATUS
SEC_ENTRY
CsspVerifySignature(
    _In_ PCtxtHandle phContext,
    _In_ PSecBufferDesc pMessage,
    _In_ ULONG MessageSeqNo,
    _Out_ PULONG pfQOP)
{
    PCSSP_CONTEXT Context = CsspContext(phContext);

    if (Context == NULL)
        return SEC_E_INVALID_HANDLE;

    return VerifySignature(&Context->Schannel, pMessage, MessageSeqNo, pfQOP);
}


static
SECURITY_STATUS
SEC_ENTRY
CsspEncryptMessage(
    _In_ PCtxtHandle phContext,
    _In_ ULONG fQOP,
    _In_ PSecBufferDesc pMessage,
    _In_ ULONG MessageSeqNo)
{
    PCSSP_CONTEXT Context = CsspContext(phContext);

    if (Context == NULL)
        return SEC_E_INVALID_HANDLE;

    return EncryptMessage(&Context->Schannel, fQOP, pMessage, MessageSeqNo);
}


static
SECURITY_STATUS
SEC_ENTRY
CsspDecryptMessage(
    _In_ PCtxtHandle phContext,
    _In_ PSecBufferDesc pMessage,
    _In_ ULONG MessageSeqNo,
    _Out_opt_ PULONG pfQOP)
{
    PCSSP_CONTEXT Context = CsspContext(phContext);

    if (Context == NULL)
        return SEC_E_INVALID_HANDLE;

    return DecryptMessage(&Context->Schannel, pMessage, MessageSeqNo, pfQOP);
}


static
SECURITY_STATUS
SEC_ENTRY
CsspSetCredentialsAttributesW(
    _In_ PCredHandle phCredential,
    _In_ ULONG ulAttribute,
    _In_reads_bytes_(cbBuffer) PVOID pBuffer,
    _In_ ULONG cbBuffer)
{
    PCSSP_CREDENTIAL Credential = CsspCredential(phCredential);

    if (Credential == NULL)
        return SEC_E_INVALID_HANDLE;

    return SetCredentialsAttributesW(&Credential->Tsssp, ulAttribute, pBuffer, cbBuffer);
}


static
SECURITY_STATUS
SEC_ENTRY
CsspFreeContextBuffer(
    _In_ PVOID pvContextBuffer)
{
    return FreeContextBuffer(pvContextBuffer);
}


static
SECURITY_STATUS
SEC_ENTRY
CsspUnsupported(VOID)
{
    return SEC_E_UNSUPPORTED_FUNCTION;
}


static SecurityFunctionTableW CsspFunctionTable;


/**
 * @brief Entry point secur32 uses to load the provider.
 */
PSecurityFunctionTableW
SEC_ENTRY
InitSecurityInterfaceW(VOID)
{
    PSecurityFunctionTableW Table = &CsspFunctionTable;

    Table->dwVersion = SECURITY_SUPPORT_PROVIDER_INTERFACE_VERSION_3;
    Table->EnumerateSecurityPackagesW = CsspEnumerateSecurityPackagesW;
    Table->QueryCredentialsAttributesW = (QUERY_CREDENTIALS_ATTRIBUTES_FN_W)CsspUnsupported;
    Table->AcquireCredentialsHandleW = CsspAcquireCredentialsHandleW;
    Table->FreeCredentialsHandle = CsspFreeCredentialsHandle;
    Table->InitializeSecurityContextW = CsspInitializeSecurityContextW;
    Table->AcceptSecurityContext = CsspAcceptSecurityContext;
    Table->CompleteAuthToken = (COMPLETE_AUTH_TOKEN_FN)CsspUnsupported;
    Table->DeleteSecurityContext = CsspDeleteSecurityContext;
    Table->ApplyControlToken = CsspApplyControlToken;
    Table->QueryContextAttributesW = CsspQueryContextAttributesW;
    Table->ImpersonateSecurityContext = CsspImpersonateSecurityContext;
    Table->RevertSecurityContext = CsspRevertSecurityContext;
    Table->MakeSignature = CsspMakeSignature;
    Table->VerifySignature = CsspVerifySignature;
    Table->FreeContextBuffer = CsspFreeContextBuffer;
    Table->QuerySecurityPackageInfoW = CsspQuerySecurityPackageInfoW;
    Table->Reserved3 = CsspEncryptMessage;
    Table->Reserved4 = CsspDecryptMessage;
    Table->ExportSecurityContext = (EXPORT_SECURITY_CONTEXT_FN)CsspUnsupported;
    Table->ImportSecurityContextW = (IMPORT_SECURITY_CONTEXT_FN_W)CsspUnsupported;
    Table->AddCredentialsW = (ADD_CREDENTIALS_FN_W)CsspUnsupported;
    Table->QuerySecurityContextToken = CsspQuerySecurityContextToken;
    Table->EncryptMessage = CsspEncryptMessage;
    Table->DecryptMessage = CsspDecryptMessage;
    Table->SetContextAttributesW = (SET_CONTEXT_ATTRIBUTES_FN_W)CsspUnsupported;
    Table->SetCredentialsAttributesW = CsspSetCredentialsAttributesW;

    return Table;
}


/* Exports under the names the system copy carries */

SECURITY_STATUS
SEC_ENTRY
SpAcceptSecurityContext(
    _In_opt_ PCredHandle phCredential,
    _In_opt_ PCtxtHandle phContext,
    _In_opt_ PSecBufferDesc pInput,
    _In_ ULONG fContextReq,
    _In_ ULONG TargetDataRep,
    _Inout_opt_ PCtxtHandle phNewContext,
    _Inout_opt_ PSecBufferDesc pOutput,
    _Out_ PULONG pfContextAttr,
    _Out_opt_ PTimeStamp ptsExpiry)
{
    return CsspAcceptSecurityContext(phCredential, phContext, pInput, fContextReq, TargetDataRep,
                                     phNewContext, pOutput, pfContextAttr, ptsExpiry);
}


SECURITY_STATUS
SEC_ENTRY
SpAcquireCredentialsHandleW(
    _In_opt_ SEC_WCHAR *pszPrincipal,
    _In_ SEC_WCHAR *pszPackage,
    _In_ ULONG fCredentialUse,
    _In_opt_ PVOID pvLogonId,
    _In_opt_ PVOID pAuthData,
    _In_opt_ SEC_GET_KEY_FN pGetKeyFn,
    _In_opt_ PVOID pvGetKeyArgument,
    _Out_ PCredHandle phCredential,
    _Out_opt_ PTimeStamp ptsExpiry)
{
    return CsspAcquireCredentialsHandleW(pszPrincipal, pszPackage, fCredentialUse, pvLogonId,
                                         pAuthData, pGetKeyFn, pvGetKeyArgument, phCredential,
                                         ptsExpiry);
}


SECURITY_STATUS
SEC_ENTRY
SpCompleteAuthToken(
    _In_ PCtxtHandle phContext,
    _In_ PSecBufferDesc pToken)
{
    UNREFERENCED_PARAMETER(phContext);
    UNREFERENCED_PARAMETER(pToken);
    return SEC_E_UNSUPPORTED_FUNCTION;
}


SECURITY_STATUS
SEC_ENTRY
SpApplyControlToken(
    _In_ PCtxtHandle phContext,
    _In_ PSecBufferDesc pInput)
{
    return CsspApplyControlToken(phContext, pInput);
}


SECURITY_STATUS
SEC_ENTRY
SpDecryptMessage(
    _In_ PCtxtHandle phContext,
    _In_ PSecBufferDesc pMessage,
    _In_ ULONG MessageSeqNo,
    _Out_opt_ PULONG pfQOP)
{
    return CsspDecryptMessage(phContext, pMessage, MessageSeqNo, pfQOP);
}


SECURITY_STATUS
SEC_ENTRY
SpDeleteSecurityContext(
    _In_ PCtxtHandle phContext)
{
    return CsspDeleteSecurityContext(phContext);
}


SECURITY_STATUS
SEC_ENTRY
SpEncryptMessage(
    _In_ PCtxtHandle phContext,
    _In_ ULONG fQOP,
    _In_ PSecBufferDesc pMessage,
    _In_ ULONG MessageSeqNo)
{
    return CsspEncryptMessage(phContext, fQOP, pMessage, MessageSeqNo);
}


SECURITY_STATUS
SEC_ENTRY
SpEnumerateSecurityPackagesW(
    _Out_ PULONG pcPackages,
    _Out_ PSecPkgInfoW *ppPackageInfo)
{
    return CsspEnumerateSecurityPackagesW(pcPackages, ppPackageInfo);
}


SECURITY_STATUS
SEC_ENTRY
SpFreeContextBuffer(
    _In_ PVOID pvContextBuffer)
{
    return CsspFreeContextBuffer(pvContextBuffer);
}


SECURITY_STATUS
SEC_ENTRY
SpFreeCredentialsHandle(
    _In_ PCredHandle phCredential)
{
    return CsspFreeCredentialsHandle(phCredential);
}


SECURITY_STATUS
SEC_ENTRY
SpImpersonateSecurityContext(
    _In_ PCtxtHandle phContext)
{
    return CsspImpersonateSecurityContext(phContext);
}


SECURITY_STATUS
SEC_ENTRY
SpInitializeSecurityContextW(
    _In_opt_ PCredHandle phCredential,
    _In_opt_ PCtxtHandle phContext,
    _In_opt_ SEC_WCHAR *pszTargetName,
    _In_ ULONG fContextReq,
    _In_ ULONG Reserved1,
    _In_ ULONG TargetDataRep,
    _In_opt_ PSecBufferDesc pInput,
    _In_ ULONG Reserved2,
    _Inout_opt_ PCtxtHandle phNewContext,
    _Inout_opt_ PSecBufferDesc pOutput,
    _Out_ PULONG pfContextAttr,
    _Out_opt_ PTimeStamp ptsExpiry)
{
    return CsspInitializeSecurityContextW(phCredential, phContext, pszTargetName, fContextReq,
                                          Reserved1, TargetDataRep, pInput, Reserved2,
                                          phNewContext, pOutput, pfContextAttr, ptsExpiry);
}


SECURITY_STATUS
SEC_ENTRY
SpMakeSignature(
    _In_ PCtxtHandle phContext,
    _In_ ULONG fQOP,
    _In_ PSecBufferDesc pMessage,
    _In_ ULONG MessageSeqNo)
{
    return CsspMakeSignature(phContext, fQOP, pMessage, MessageSeqNo);
}


SECURITY_STATUS
SEC_ENTRY
SpQueryContextAttributesW(
    _In_ PCtxtHandle phContext,
    _In_ ULONG ulAttribute,
    _Out_ PVOID pBuffer)
{
    return CsspQueryContextAttributesW(phContext, ulAttribute, pBuffer);
}


SECURITY_STATUS
SEC_ENTRY
SpQuerySecurityContextToken(
    _In_ PCtxtHandle phContext,
    _Out_ PVOID *Token)
{
    return CsspQuerySecurityContextToken(phContext, Token);
}


SECURITY_STATUS
SEC_ENTRY
SpQuerySecurityPackageInfoW(
    _In_ SEC_WCHAR *pszPackageName,
    _Out_ PSecPkgInfoW *ppPackageInfo)
{
    return CsspQuerySecurityPackageInfoW(pszPackageName, ppPackageInfo);
}


SECURITY_STATUS
SEC_ENTRY
SpRevertSecurityContext(
    _In_ PCtxtHandle phContext)
{
    return CsspRevertSecurityContext(phContext);
}


SECURITY_STATUS
SEC_ENTRY
SpSetCredentialsAttributesW(
    _In_ PCredHandle phCredential,
    _In_ ULONG ulAttribute,
    _In_reads_bytes_(cbBuffer) PVOID pBuffer,
    _In_ ULONG cbBuffer)
{
    return CsspSetCredentialsAttributesW(phCredential, ulAttribute, pBuffer, cbBuffer);
}


SECURITY_STATUS
SEC_ENTRY
SpVerifySignature(
    _In_ PCtxtHandle phContext,
    _In_ PSecBufferDesc pMessage,
    _In_ ULONG MessageSeqNo,
    _Out_ PULONG pfQOP)
{
    return CsspVerifySignature(phContext, pMessage, MessageSeqNo, pfQOP);
}


SECURITY_STATUS
SEC_ENTRY
SpAddCredentialsW(
    _In_ PCredHandle hCredentials,
    _In_opt_ SEC_WCHAR *pszPrincipal,
    _In_ SEC_WCHAR *pszPackage,
    _In_ ULONG fCredentialUse,
    _In_opt_ PVOID pAuthData,
    _In_opt_ SEC_GET_KEY_FN pGetKeyFn,
    _In_opt_ PVOID pvGetKeyArgument,
    _Out_opt_ PTimeStamp ptsExpiry)
{
    UNREFERENCED_PARAMETER(hCredentials);
    UNREFERENCED_PARAMETER(pszPrincipal);
    UNREFERENCED_PARAMETER(pszPackage);
    UNREFERENCED_PARAMETER(fCredentialUse);
    UNREFERENCED_PARAMETER(pAuthData);
    UNREFERENCED_PARAMETER(pGetKeyFn);
    UNREFERENCED_PARAMETER(pvGetKeyArgument);
    UNREFERENCED_PARAMETER(ptsExpiry);
    return SEC_E_UNSUPPORTED_FUNCTION;
}


SECURITY_STATUS
SEC_ENTRY
SpChangeAccountPasswordW(
    _In_ SEC_WCHAR *pszPackageName,
    _In_ SEC_WCHAR *pszDomainName,
    _In_ SEC_WCHAR *pszAccountName,
    _In_ SEC_WCHAR *pszOldPassword,
    _In_ SEC_WCHAR *pszNewPassword,
    _In_ BOOLEAN bImpersonating,
    _In_ ULONG dwReserved,
    _Inout_ PSecBufferDesc pOutput)
{
    UNREFERENCED_PARAMETER(pszPackageName);
    UNREFERENCED_PARAMETER(pszDomainName);
    UNREFERENCED_PARAMETER(pszAccountName);
    UNREFERENCED_PARAMETER(pszOldPassword);
    UNREFERENCED_PARAMETER(pszNewPassword);
    UNREFERENCED_PARAMETER(bImpersonating);
    UNREFERENCED_PARAMETER(dwReserved);
    UNREFERENCED_PARAMETER(pOutput);
    return SEC_E_UNSUPPORTED_FUNCTION;
}


SECURITY_STATUS
SEC_ENTRY
SpExportSecurityContext(
    _In_ PCtxtHandle phContext,
    _In_ ULONG fFlags,
    _Out_ PSecBuffer pPackedContext,
    _Out_opt_ PVOID *pToken)
{
    UNREFERENCED_PARAMETER(phContext);
    UNREFERENCED_PARAMETER(fFlags);
    UNREFERENCED_PARAMETER(pPackedContext);
    UNREFERENCED_PARAMETER(pToken);
    return SEC_E_UNSUPPORTED_FUNCTION;
}


SECURITY_STATUS
SEC_ENTRY
SpImportSecurityContextW(
    _In_ SEC_WCHAR *pszPackage,
    _In_ PSecBuffer pPackedContext,
    _In_opt_ PVOID Token,
    _Out_ PCtxtHandle phContext)
{
    UNREFERENCED_PARAMETER(pszPackage);
    UNREFERENCED_PARAMETER(pPackedContext);
    UNREFERENCED_PARAMETER(Token);
    UNREFERENCED_PARAMETER(phContext);
    return SEC_E_UNSUPPORTED_FUNCTION;
}


SECURITY_STATUS
SEC_ENTRY
SpQueryCredentialsAttributesW(
    _In_ PCredHandle phCredential,
    _In_ ULONG ulAttribute,
    _Inout_ PVOID pBuffer)
{
    UNREFERENCED_PARAMETER(phCredential);
    UNREFERENCED_PARAMETER(ulAttribute);
    UNREFERENCED_PARAMETER(pBuffer);
    return SEC_E_UNSUPPORTED_FUNCTION;
}


SECURITY_STATUS
SEC_ENTRY
SpSetContextAttributesW(
    _In_ PCtxtHandle phContext,
    _In_ ULONG ulAttribute,
    _In_reads_bytes_(cbBuffer) PVOID pBuffer,
    _In_ ULONG cbBuffer)
{
    UNREFERENCED_PARAMETER(phContext);
    UNREFERENCED_PARAMETER(ulAttribute);
    UNREFERENCED_PARAMETER(pBuffer);
    UNREFERENCED_PARAMETER(cbBuffer);
    return SEC_E_UNSUPPORTED_FUNCTION;
}
