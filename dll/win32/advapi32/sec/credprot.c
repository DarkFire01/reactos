/*
 * PROJECT:     ReactOS system libraries
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Credential protection (CredProtect and friends)
 */

#include <advapi32.h>
#include <wincred.h>

WINE_DEFAULT_DEBUG_CHANNEL(advapi);

/*
 * A protected string is a marshaled binary blob credential:
 * "@@", the type character, a five character tag, the blob length and
 * the blob. The blob is the owner logon id followed by the encrypted
 * secret, padded to 8 bytes with the secret length in the last DWORD.
 */

#define CREDP_TAG_CHARS 5

static const WCHAR CredpUserTag[CREDP_TAG_CHARS] = {0x07, 0x08, 0x0C, 0x0A, 0x0D};
static const WCHAR CredpSystemTag[CREDP_TAG_CHARS] = {0x08, 0x07, 0x0C, 0x0A, 0x0D};
static const CHAR CredpDigits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789#-";

typedef struct _CREDP_BLOB
{
    CRED_MARSHAL_TYPE Type;
    PUCHAR Data;
    ULONG Length;
} CREDP_BLOB, *PCREDP_BLOB;

/* Characters needed for Length bytes, 6 bits per character */
static
ULONG
CredpEncodedChars(
    _In_ ULONG Length)
{
    static const UCHAR Tail[3] = {0, 2, 3};

    return (Length / 3) * 4 + Tail[Length % 3];
}

static
VOID
CredpEncode(
    _Inout_ PWSTR *Cursor,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    ULONG Group;
    ULONG Count;
    ULONG Chars;
    ULONG Index;

    while (Length != 0)
    {
        Count = min(Length, 3);
        Group = Data[0];
        if (Count > 1)
            Group |= (ULONG)Data[1] << 8;
        if (Count > 2)
            Group |= (ULONG)Data[2] << 16;

        Chars = Count + 1;
        for (Index = 0; Index < Chars; Index++)
        {
            **Cursor = CredpDigits[(Group >> (Index * 6)) & 0x3F];
            (*Cursor)++;
        }

        Data += Count;
        Length -= Count;
    }
}

static
BOOLEAN
CredpDigitValue(
    _In_ WCHAR Char,
    _Out_ PULONG Value)
{
    if (Char >= L'A' && Char <= L'Z')
        *Value = Char - L'A';
    else if (Char >= L'a' && Char <= L'z')
        *Value = Char - L'a' + 26;
    else if (Char >= L'0' && Char <= L'9')
        *Value = Char - L'0' + 52;
    else if (Char == L'#')
        *Value = 62;
    else if (Char == L'-')
        *Value = 63;
    else
        return FALSE;

    return TRUE;
}

static
BOOLEAN
CredpDecode(
    _Inout_ PCWSTR *Cursor,
    _In_ PCWSTR End,
    _Out_writes_bytes_(Length) PUCHAR Data,
    _In_ ULONG Length)
{
    ULONG Group;
    ULONG Count;
    ULONG Value;
    ULONG Index;

    while (Length != 0)
    {
        Count = min(Length, 3);
        if ((ULONG)(End - *Cursor) < Count + 1)
            return FALSE;

        Group = 0;
        for (Index = 0; Index <= Count; Index++)
        {
            if (!CredpDigitValue((*Cursor)[Index], &Value))
                return FALSE;
            Group |= Value << (Index * 6);
        }
        *Cursor += Count + 1;

        for (Index = 0; Index < Count; Index++)
            Data[Index] = (UCHAR)(Group >> (Index * 8));

        Data += Count;
        Length -= Count;
    }

    return TRUE;
}

/**
 * @brief Parses a marshaled binary blob credential.
 *
 * @return ERROR_SUCCESS, ERROR_INVALID_PARAMETER when the string is not a
 * marshaled credential of a known shape, or ERROR_NOT_ENOUGH_MEMORY.
 * Types other than blobs are reported with an empty blob.
 */
static
DWORD
CredpParseBlob(
    _In_ PCWSTR String,
    _Out_ PCREDP_BLOB Blob)
{
    PCWSTR Cursor;
    PCWSTR End;
    PCWSTR Tag;
    ULONG Type;
    ULONG Length;
    PVOID Other;
    CRED_MARSHAL_TYPE OtherType;

    RtlZeroMemory(Blob, sizeof(*Blob));

    End = String + wcslen(String);
    if (End - String <= 2 || String[0] != L'@' || String[1] != L'@')
        return ERROR_INVALID_PARAMETER;

    if (!CredpDigitValue(String[2], &Type))
        return ERROR_INVALID_PARAMETER;

    if (Type != BinaryBlobCredential && Type != BinaryBlobForSystem)
    {
        /* Let the general unmarshaler judge the other shapes */
        if (!CredUnmarshalCredentialW(String, &OtherType, &Other))
            return ERROR_INVALID_PARAMETER;
        CredFree(Other);
        Blob->Type = OtherType;
        return ERROR_SUCCESS;
    }

    Cursor = String + 3;
    Tag = (Type == BinaryBlobCredential) ? CredpUserTag : CredpSystemTag;
    if ((ULONG)(End - Cursor) < CREDP_TAG_CHARS ||
        RtlCompareMemory(Cursor, Tag, sizeof(CredpUserTag)) != sizeof(CredpUserTag))
    {
        return ERROR_INVALID_PARAMETER;
    }
    Cursor += CREDP_TAG_CHARS;

    if (!CredpDecode(&Cursor, End, (PUCHAR)&Length, sizeof(Length)))
        return ERROR_INVALID_PARAMETER;

    /* Blob lengths are even and never zero */
    if (Length == 0 || (Length & 1) || CredpEncodedChars(Length) != (ULONG)(End - Cursor))
        return ERROR_INVALID_PARAMETER;

    Blob->Data = LocalAlloc(LMEM_FIXED, Length);
    if (Blob->Data == NULL)
        return ERROR_NOT_ENOUGH_MEMORY;

    if (!CredpDecode(&Cursor, End, Blob->Data, Length) || Cursor != End)
    {
        LocalFree(Blob->Data);
        Blob->Data = NULL;
        return ERROR_INVALID_PARAMETER;
    }

    Blob->Type = Type;
    Blob->Length = Length;
    return ERROR_SUCCESS;
}

static
VOID
CredpFreeSecret(
    _In_opt_ PVOID Buffer,
    _In_ SIZE_T Length)
{
    if (Buffer == NULL)
        return;

    RtlSecureZeroMemory(Buffer, Length);
    LocalFree(Buffer);
}

/* Drops the impersonation of the calling thread, keeping the token to restore */
static
NTSTATUS
CredpRevertToProcess(
    _Out_ PHANDLE SavedToken)
{
    HANDLE Null = NULL;
    NTSTATUS Status;

    *SavedToken = NULL;

    Status = NtOpenThreadToken(NtCurrentThread(), TOKEN_IMPERSONATE | TOKEN_QUERY, TRUE, SavedToken);
    if (Status == STATUS_NO_TOKEN)
        return STATUS_SUCCESS;
    if (!NT_SUCCESS(Status))
        return Status;

    Status = NtSetInformationThread(NtCurrentThread(), ThreadImpersonationToken, &Null, sizeof(Null));
    if (!NT_SUCCESS(Status))
    {
        NtClose(*SavedToken);
        *SavedToken = NULL;
    }
    return Status;
}

static
VOID
CredpRestoreImpersonation(
    _In_opt_ HANDLE SavedToken)
{
    if (SavedToken == NULL)
        return;

    NtSetInformationThread(NtCurrentThread(), ThreadImpersonationToken, &SavedToken, sizeof(SavedToken));
    NtClose(SavedToken);
}

/* The logon session of the effective token */
static
NTSTATUS
CredpCurrentLogonId(
    _Out_ PLUID LogonId)
{
    TOKEN_STATISTICS Statistics;
    HANDLE Token;
    ULONG Returned;
    NTSTATUS Status;

    Status = NtOpenThreadToken(NtCurrentThread(), TOKEN_QUERY, TRUE, &Token);
    if (Status == STATUS_NO_TOKEN)
        Status = NtOpenProcessToken(NtCurrentProcess(), TOKEN_QUERY, &Token);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = NtQueryInformationToken(Token, TokenStatistics, &Statistics, sizeof(Statistics), &Returned);
    NtClose(Token);
    if (NT_SUCCESS(Status))
        *LogonId = Statistics.AuthenticationId;
    return Status;
}

/**
 * @brief Encrypts a secret and marshals it as a protected string.
 *
 * Protected is NULL when Length is zero. LogonId receives the owner logon.
 */
static
NTSTATUS
CredpSeal(
    _In_ ULONG Flags,
    _In_reads_bytes_(Length) const VOID *Secret,
    _In_ ULONG Length,
    _Out_ PWSTR *Protected,
    _Out_ PLUID LogonId)
{
    BOOLEAN ForSystem = (Flags & CRED_PROTECT_TO_SYSTEM) != 0;
    HANDLE Saved = NULL;
    PUCHAR Sealed;
    ULONG SealedLength;
    ULONG BlobLength;
    PWSTR String;
    PWSTR Cursor;
    NTSTATUS Status;

    *Protected = NULL;
    RtlZeroMemory(LogonId, sizeof(*LogonId));

    if (Secret == NULL || Length == 0)
        return STATUS_SUCCESS;

    /* Room for the length trailer, then whole encryption blocks */
    SealedLength = (Length + sizeof(ULONG) + RTL_ENCRYPT_MEMORY_SIZE - 1) & ~(RTL_ENCRYPT_MEMORY_SIZE - 1);
    BlobLength = sizeof(LUID) + SealedLength;

    Sealed = LocalAlloc(LMEM_ZEROINIT, BlobLength);
    if (Sealed == NULL)
        return STATUS_NO_MEMORY;

    if (Flags & CRED_PROTECT_AS_SELF)
    {
        Status = CredpRevertToProcess(&Saved);
        if (!NT_SUCCESS(Status))
            goto Quit;
    }

    Status = CredpCurrentLogonId(LogonId);
    if (NT_SUCCESS(Status))
    {
        RtlCopyMemory(Sealed, LogonId, sizeof(*LogonId));
        RtlCopyMemory(Sealed + sizeof(LUID), Secret, Length);
        RtlCopyMemory(Sealed + BlobLength - sizeof(ULONG), &Length, sizeof(Length));

        Status = RtlEncryptMemory(Sealed + sizeof(LUID),
                                  SealedLength,
                                  ForSystem ? RTL_ENCRYPT_OPTION_FOR_SYSTEM : RTL_ENCRYPT_OPTION_SAME_LOGON);
    }

    CredpRestoreImpersonation(Saved);
    if (!NT_SUCCESS(Status))
        goto Quit;

    /* "@@", type, tag, encoded length, encoded blob, terminator */
    String = LocalAlloc(LMEM_FIXED,
                        (3 + CREDP_TAG_CHARS + CredpEncodedChars(sizeof(ULONG)) +
                         CredpEncodedChars(BlobLength) + 1) * sizeof(WCHAR));
    if (String == NULL)
    {
        Status = STATUS_NO_MEMORY;
        goto Quit;
    }

    String[0] = L'@';
    String[1] = L'@';
    String[2] = CredpDigits[ForSystem ? BinaryBlobForSystem : BinaryBlobCredential];
    RtlCopyMemory(&String[3], ForSystem ? CredpSystemTag : CredpUserTag, sizeof(CredpUserTag));
    Cursor = &String[3 + CREDP_TAG_CHARS];
    CredpEncode(&Cursor, (const UCHAR *)&BlobLength, sizeof(BlobLength));
    CredpEncode(&Cursor, Sealed, BlobLength);
    *Cursor = UNICODE_NULL;

    *Protected = String;

Quit:
    CredpFreeSecret(Sealed, BlobLength);
    return Status;
}

/* Decrypts the blob of a protected string; Secret is NULL for an empty secret */
static
NTSTATUS
CredpOpen(
    _In_ ULONG Flags,
    _In_ PCREDP_BLOB Blob,
    _Out_ PUCHAR *Secret,
    _Out_ PULONG SecretLength,
    _Out_ PULONG BufferLength)
{
    BOOLEAN ForSystem = (Blob->Type == BinaryBlobForSystem);
    HANDLE Saved = NULL;
    LUID Owner;
    LUID Current;
    PUCHAR Plain;
    ULONG Length;
    ULONG Stored;
    NTSTATUS Status;

    *Secret = NULL;
    *SecretLength = 0;
    *BufferLength = 0;

    if (Blob->Length < sizeof(LUID))
        return STATUS_INVALID_PARAMETER;

    RtlCopyMemory(&Owner, Blob->Data, sizeof(Owner));
    Length = Blob->Length - sizeof(LUID);
    if (Length == 0)
        return STATUS_SUCCESS;

    Plain = LocalAlloc(LMEM_FIXED, Length);
    if (Plain == NULL)
        return STATUS_NO_MEMORY;
    RtlCopyMemory(Plain, Blob->Data + sizeof(LUID), Length);

    if (Flags & CRED_PROTECT_AS_SELF)
    {
        Status = CredpRevertToProcess(&Saved);
        if (!NT_SUCCESS(Status))
            goto Quit;
    }

    /* User protection only opens in the logon session that sealed it */
    Status = STATUS_SUCCESS;
    if (!ForSystem)
    {
        Status = CredpCurrentLogonId(&Current);
        if (NT_SUCCESS(Status) && !RtlEqualLuid(&Owner, &Current))
            Status = STATUS_NOT_CAPABLE;
    }

    if (NT_SUCCESS(Status))
    {
        Status = RtlDecryptMemory(Plain,
                                  Length,
                                  ForSystem ? RTL_ENCRYPT_OPTION_FOR_SYSTEM : RTL_ENCRYPT_OPTION_SAME_LOGON);
    }

    CredpRestoreImpersonation(Saved);

    if (NT_SUCCESS(Status))
    {
        Stored = 0;
        if (Length >= sizeof(ULONG))
            RtlCopyMemory(&Stored, Plain + Length - sizeof(ULONG), sizeof(Stored));
        if (Stored == 0 || Stored > Length - sizeof(ULONG))
            Status = STATUS_INVALID_PARAMETER;
    }

Quit:
    if (!NT_SUCCESS(Status))
    {
        CredpFreeSecret(Plain, Length);
        return Status;
    }

    *Secret = Plain;
    *SecretLength = Stored;
    *BufferLength = Length;
    return STATUS_SUCCESS;
}

static
BOOL
CredpFail(
    _In_ NTSTATUS Status)
{
    SetLastError(RtlNtStatusToDosError(Status));
    return FALSE;
}

/*
 * @implemented
 */
BOOL
WINAPI
CredProtectEx(
    _In_ ULONG Flags,
    _In_reads_(cchCredentials) LPWSTR pszCredentials,
    _In_ DWORD cchCredentials,
    _Out_writes_to_opt_(*pcchMaxChars, *pcchMaxChars) LPWSTR pszProtectedCredentials,
    _Inout_ DWORD *pcchMaxChars,
    _Out_opt_ CRED_PROTECTION_TYPE *ProtectionType)
{
    static const LUID SystemLogon = SYSTEM_LUID;
    PWSTR Protected = NULL;
    LUID Owner;
    DWORD Needed = 0;
    NTSTATUS Status;

    if (pszCredentials == NULL || pcchMaxChars == NULL ||
        (*pcchMaxChars != 0 && pszProtectedCredentials == NULL) ||
        (Flags & ~(CRED_PROTECT_AS_SELF | CRED_PROTECT_TO_SYSTEM)) != 0)
    {
        return CredpFail(STATUS_INVALID_PARAMETER);
    }

    Status = CredpSeal(Flags, pszCredentials, cchCredentials * sizeof(WCHAR), &Protected, &Owner);
    if (!NT_SUCCESS(Status))
        return CredpFail(Status);

    if (Protected != NULL)
        Needed = (DWORD)wcslen(Protected) + 1;

    if (Needed > *pcchMaxChars)
    {
        Status = STATUS_BUFFER_TOO_SMALL;
    }
    else
    {
        if (Needed != 0)
            RtlCopyMemory(pszProtectedCredentials, Protected, Needed * sizeof(WCHAR));

        if (ProtectionType != NULL)
        {
            if (Flags & CRED_PROTECT_TO_SYSTEM)
                *ProtectionType = CredForSystemProtection;
            else if (RtlEqualLuid(&Owner, &SystemLogon))
                *ProtectionType = CredTrustedProtection;
            else
                *ProtectionType = CredUserProtection;
        }
    }
    *pcchMaxChars = Needed;

    if (Protected != NULL)
        LocalFree(Protected);

    return NT_SUCCESS(Status) ? TRUE : CredpFail(Status);
}

/*
 * @implemented
 */
BOOL
WINAPI
CredProtectW(
    _In_ BOOL fAsSelf,
    _In_reads_(cchCredentials) LPWSTR pszCredentials,
    _In_ DWORD cchCredentials,
    _Out_writes_to_opt_(*pcchMaxChars, *pcchMaxChars) LPWSTR pszProtectedCredentials,
    _Inout_ DWORD *pcchMaxChars,
    _Out_opt_ CRED_PROTECTION_TYPE *ProtectionType)
{
    return CredProtectEx(fAsSelf ? CRED_PROTECT_AS_SELF : 0,
                         pszCredentials,
                         cchCredentials,
                         pszProtectedCredentials,
                         pcchMaxChars,
                         ProtectionType);
}

/*
 * @implemented
 */
BOOL
WINAPI
CredUnprotectEx(
    _In_ ULONG Flags,
    _In_reads_(cchProtectedCredentials) LPWSTR pszProtectedCredentials,
    _In_ DWORD cchProtectedCredentials,
    _Out_writes_to_opt_(*pcchMaxChars, *pcchMaxChars) LPWSTR pszCredentials,
    _Inout_ DWORD *pcchMaxChars)
{
    CREDP_BLOB Blob;
    PUCHAR Secret = NULL;
    ULONG SecretLength = 0;
    ULONG BufferLength = 0;
    const WCHAR *Source;
    DWORD Chars;
    DWORD Error;
    NTSTATUS Status = STATUS_SUCCESS;

    if (pszProtectedCredentials == NULL || pcchMaxChars == NULL ||
        (*pcchMaxChars != 0 && pszCredentials == NULL) ||
        (Flags & ~(CRED_PROTECT_AS_SELF | CRED_PROTECT_TO_SYSTEM)) != 0)
    {
        return CredpFail(STATUS_INVALID_PARAMETER);
    }

    Error = CredpParseBlob(pszProtectedCredentials, &Blob);
    if (Error == ERROR_INVALID_PARAMETER)
    {
        /* Not protected at all: hand the string back as it is */
        Source = pszProtectedCredentials;
        Chars = cchProtectedCredentials;
    }
    else
    {
        if (Error != ERROR_SUCCESS)
            Status = STATUS_NO_MEMORY;
        else if (Blob.Type != BinaryBlobCredential &&
                 !(Blob.Type == BinaryBlobForSystem && (Flags & CRED_PROTECT_TO_SYSTEM)))
            Status = STATUS_INVALID_PARAMETER;
        else
            Status = CredpOpen(Flags, &Blob, &Secret, &SecretLength, &BufferLength);

        if (Blob.Data != NULL)
            LocalFree(Blob.Data);

        if (!NT_SUCCESS(Status))
            return CredpFail(Status);

        Source = (const WCHAR *)Secret;
        Chars = SecretLength / sizeof(WCHAR);
    }

    if (Chars > *pcchMaxChars)
        Status = STATUS_BUFFER_TOO_SMALL;
    else if (Chars != 0)
        RtlCopyMemory(pszCredentials, Source, Chars * sizeof(WCHAR));
    *pcchMaxChars = Chars;

    CredpFreeSecret(Secret, BufferLength);
    return NT_SUCCESS(Status) ? TRUE : CredpFail(Status);
}

/*
 * @implemented
 */
BOOL
WINAPI
CredUnprotectW(
    _In_ BOOL fAsSelf,
    _In_reads_(cchProtectedCredentials) LPWSTR pszProtectedCredentials,
    _In_ DWORD cchProtectedCredentials,
    _Out_writes_to_opt_(*pcchMaxChars, *pcchMaxChars) LPWSTR pszCredentials,
    _Inout_ DWORD *pcchMaxChars)
{
    return CredUnprotectEx(fAsSelf ? CRED_PROTECT_AS_SELF : 0,
                           pszProtectedCredentials,
                           cchProtectedCredentials,
                           pszCredentials,
                           pcchMaxChars);
}

/*
 * @implemented
 */
BOOL
WINAPI
CredIsProtectedW(
    _In_ LPWSTR pszProtectedCredentials,
    _Out_ CRED_PROTECTION_TYPE *pProtectionType)
{
    static const LUID SystemLogon = SYSTEM_LUID;
    CREDP_BLOB Blob;
    LUID Owner;

    if (pszProtectedCredentials == NULL || pProtectionType == NULL)
        return CredpFail(STATUS_INVALID_PARAMETER);

    if (CredpParseBlob(pszProtectedCredentials, &Blob) != ERROR_SUCCESS ||
        (Blob.Type != BinaryBlobCredential && Blob.Type != BinaryBlobForSystem))
    {
        *pProtectionType = CredUnprotected;
    }
    else if (Blob.Length > sizeof(LUID))
    {
        RtlCopyMemory(&Owner, Blob.Data, sizeof(Owner));
        *pProtectionType = RtlEqualLuid(&Owner, &SystemLogon) ? CredTrustedProtection : CredUserProtection;
    }

    if (Blob.Data != NULL)
        LocalFree(Blob.Data);
    return TRUE;
}

/* A wide copy of an ANSI string, or NULL with the error in *Error */
static
PWSTR
CredpWideFromAnsi(
    _In_ LPCSTR String,
    _Out_ PDWORD Error,
    _Out_ PDWORD Bytes)
{
    PWSTR Wide;
    int Chars;

    *Error = ERROR_SUCCESS;
    *Bytes = 0;

    Chars = MultiByteToWideChar(CP_ACP, 0, String, -1, NULL, 0);
    if (Chars == 0)
    {
        *Error = ERROR_INVALID_PARAMETER;
        return NULL;
    }

    Wide = LocalAlloc(LMEM_ZEROINIT, Chars * sizeof(WCHAR));
    if (Wide == NULL)
    {
        *Error = ERROR_NOT_ENOUGH_MEMORY;
        return NULL;
    }

    MultiByteToWideChar(CP_ACP, 0, String, -1, Wide, Chars);
    *Bytes = Chars * sizeof(WCHAR);
    return Wide;
}

/* Copies a wide result into an ANSI buffer of Chars characters */
static
DWORD
CredpAnsiFromWide(
    _In_ PCWSTR Wide,
    _Out_writes_(Chars) LPSTR Ansi,
    _In_ DWORD Chars)
{
    PSTR Converted;
    int Bytes;

    Bytes = WideCharToMultiByte(CP_ACP, 0, Wide, -1, NULL, 0, NULL, NULL);
    if (Bytes == 0)
        return ERROR_INVALID_PARAMETER;

    Converted = LocalAlloc(LMEM_ZEROINIT, Bytes);
    if (Converted == NULL)
        return ERROR_NOT_ENOUGH_MEMORY;

    WideCharToMultiByte(CP_ACP, 0, Wide, -1, Converted, Bytes, NULL, NULL);
    RtlCopyMemory(Ansi, Converted, min((DWORD)Bytes, Chars));
    CredpFreeSecret(Converted, Bytes);
    return ERROR_SUCCESS;
}

/*
 * @implemented
 */
BOOL
WINAPI
CredProtectA(
    _In_ BOOL fAsSelf,
    _In_reads_(cchCredentials) LPSTR pszCredentials,
    _In_ DWORD cchCredentials,
    _Out_writes_to_opt_(*pcchMaxChars, *pcchMaxChars) LPSTR pszProtectedCredentials,
    _Inout_ DWORD *pcchMaxChars,
    _Out_opt_ CRED_PROTECTION_TYPE *ProtectionType)
{
    PWSTR Credentials = NULL;
    PWSTR Output = NULL;
    DWORD CredentialsBytes = 0;
    DWORD Error = ERROR_INVALID_PARAMETER;

    if (pszCredentials != NULL && pcchMaxChars != NULL)
        Credentials = CredpWideFromAnsi(pszCredentials, &Error, &CredentialsBytes);
    if (Credentials == NULL)
        goto Quit;

    if (pszProtectedCredentials != NULL && *pcchMaxChars != 0)
    {
        Output = LocalAlloc(LMEM_ZEROINIT, *pcchMaxChars * sizeof(WCHAR));
        if (Output == NULL)
        {
            Error = ERROR_NOT_ENOUGH_MEMORY;
            goto Quit;
        }
    }

    if (!CredProtectEx(fAsSelf ? CRED_PROTECT_AS_SELF : 0,
                       Credentials,
                       cchCredentials,
                       Output,
                       pcchMaxChars,
                       ProtectionType))
    {
        Error = GetLastError();
        goto Quit;
    }

    Error = ERROR_SUCCESS;
    if (Output != NULL)
        Error = CredpAnsiFromWide(Output, pszProtectedCredentials, *pcchMaxChars);

Quit:
    CredpFreeSecret(Credentials, CredentialsBytes);
    if (Output != NULL)
        LocalFree(Output);
    if (Error != ERROR_SUCCESS)
    {
        SetLastError(Error);
        return FALSE;
    }
    return TRUE;
}

/*
 * @implemented
 */
BOOL
WINAPI
CredUnprotectA(
    _In_ BOOL fAsSelf,
    _In_reads_(cchProtectedCredentials) LPSTR pszProtectedCredentials,
    _In_ DWORD cchProtectedCredentials,
    _Out_writes_to_opt_(*pcchMaxChars, *pcchMaxChars) LPSTR pszCredentials,
    _Inout_ DWORD *pcchMaxChars)
{
    PWSTR Protected = NULL;
    PWSTR Output = NULL;
    DWORD ProtectedBytes = 0;
    DWORD OutputBytes = 0;
    DWORD Error = ERROR_INVALID_PARAMETER;

    if (pszProtectedCredentials != NULL && pcchMaxChars != NULL)
        Protected = CredpWideFromAnsi(pszProtectedCredentials, &Error, &ProtectedBytes);
    if (Protected == NULL)
        goto Quit;

    if (pszCredentials != NULL && *pcchMaxChars != 0)
    {
        /* One spare character keeps the converted result terminated */
        OutputBytes = (*pcchMaxChars + 1) * sizeof(WCHAR);
        Output = LocalAlloc(LMEM_ZEROINIT, OutputBytes);
        if (Output == NULL)
        {
            Error = ERROR_NOT_ENOUGH_MEMORY;
            goto Quit;
        }
    }

    if (!CredUnprotectEx(fAsSelf ? CRED_PROTECT_AS_SELF : 0,
                         Protected,
                         cchProtectedCredentials,
                         Output,
                         pcchMaxChars))
    {
        Error = GetLastError();
        goto Quit;
    }

    Error = ERROR_SUCCESS;
    if (Output != NULL)
        Error = CredpAnsiFromWide(Output, pszCredentials, *pcchMaxChars);

Quit:
    CredpFreeSecret(Protected, ProtectedBytes);
    CredpFreeSecret(Output, OutputBytes);
    if (Error != ERROR_SUCCESS)
    {
        SetLastError(Error);
        return FALSE;
    }
    return TRUE;
}

/*
 * @implemented
 */
BOOL
WINAPI
CredIsProtectedA(
    _In_ LPSTR pszProtectedCredentials,
    _Out_ CRED_PROTECTION_TYPE *pProtectionType)
{
    PWSTR Protected;
    DWORD Bytes;
    DWORD Error = ERROR_INVALID_PARAMETER;
    BOOL Result;

    if (pszProtectedCredentials != NULL)
    {
        Protected = CredpWideFromAnsi(pszProtectedCredentials, &Error, &Bytes);
        if (Protected != NULL)
        {
            Result = CredIsProtectedW(Protected, pProtectionType);
            LocalFree(Protected);
            return Result;
        }
    }

    SetLastError(Error);
    return FALSE;
}
