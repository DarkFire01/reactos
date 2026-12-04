/*
 * PROJECT:     ReactOS Security Support Provider Interface
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Opaque authentication identities and their string encoding
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <stdarg.h>
#include <limits.h>

#include <ntstatus.h>
#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winternl.h>
#include <rpc.h>
#include <sspi.h>

#include <wine/debug.h>

#ifndef NT_SUCCESS
#define NT_SUCCESS(Status) (((NTSTATUS)(Status)) >= 0)
#endif

WINE_DEFAULT_DEBUG_CHANNEL(sspicli);

/* Longest string, in characters, an identity may carry */
#define SSPI_MAX_STRING_CHARS 0x7FFD

/* Credential marshal types, as in CRED_MARSHAL_TYPE */
#define SSPI_MARSHAL_CERTIFICATE    1
#define SSPI_MARSHAL_USERNAME       2
#define SSPI_MARSHAL_BINARY_BLOB    3
#define SSPI_MARSHAL_PACKED_USER    4

/* Characters a marshaled binary blob credential starts with */
#define SSPI_BLOB_PREFIX_CHARS 8

/*
 * The blob a packed credentials string encodes. It is followed by the packed
 * password, then by the package list.
 */
typedef struct _SSPI_PACKED_STRING_BLOB
{
    USHORT HeaderLength;
    USHORT Reserved1;
    ULONG Flags;
    ULONG CredentialsOffset;
    USHORT CredentialsLength;
    USHORT Reserved2;
    ULONG PackageListOffset;
    USHORT PackageListLength;
    USHORT Reserved3;
} SSPI_PACKED_STRING_BLOB, *PSSPI_PACKED_STRING_BLOB;

/* Packed password credentials, laid out as SEC_WINNT_AUTH_PACKED_CREDENTIALS */
typedef struct _SSPI_PACKED_PASSWORD
{
    USHORT HeaderLength;
    USHORT StructureLength;
    GUID CredType;
    ULONG DataOffset;
    USHORT DataLength;
    USHORT Reserved;
} SSPI_PACKED_PASSWORD, *PSSPI_PACKED_PASSWORD;

C_ASSERT(sizeof(SSPI_PACKED_STRING_BLOB) == 24);
C_ASSERT(sizeof(SSPI_PACKED_PASSWORD) == 28);

/* SEC_WINNT_AUTH_DATA_TYPE_PASSWORD */
static const GUID SspiPasswordCredType =
    { 0x28bfc32f, 0x10f6, 0x4738, { 0x98, 0xd1, 0x1a, 0xc0, 0x61, 0xdf, 0x71, 0x6a } };

static const CHAR SspiMarshalAlphabet[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789#-";

static const WCHAR SspiNullUserName[] = L"@@@@";

static const WCHAR SspiBlobPrefix[SSPI_BLOB_PREFIX_CHARS] =
    { L'@', L'@', L'D', 0x07, 0x08, 0x0C, 0x0A, 0x0D };

/* HELPERS *******************************************************************/

/**
 * @brief
 * Converts the status of an identity operation to what the SSPI returns.
 */
static
SECURITY_STATUS
SspiStatusFromNt(
    _In_ NTSTATUS Status)
{
    /* Success and security status codes pass through */
    if (Status == STATUS_SUCCESS || (Status & 0x1FFF0000) == 0x00090000)
        return Status;

    switch (Status)
    {
        case STATUS_INVALID_PARAMETER:
            return SEC_E_INVALID_TOKEN;

        case STATUS_NO_MEMORY:
        case STATUS_INSUFFICIENT_RESOURCES:
            return SEC_E_INSUFFICIENT_MEMORY;

        case STATUS_NOT_SUPPORTED:
            return SEC_E_UNSUPPORTED_FUNCTION;

        default:
            return SEC_E_INTERNAL_ERROR;
    }
}

/**
 * @brief
 * Allocates a zeroed buffer that SspiLocalFree releases.
 */
static
PVOID
SspiAlloc(
    _In_ SIZE_T Size)
{
    return LocalAlloc(LPTR, Size);
}

/**
 * @brief
 * Frees a buffer after clearing it, for buffers that held a secret.
 */
static
VOID
SspiFreeSecret(
    _In_opt_ PVOID Buffer,
    _In_ SIZE_T Size)
{
    if (!Buffer)
        return;

    SecureZeroMemory(Buffer, Size);
    LocalFree(Buffer);
}

/**
 * @brief
 * Copies Length bytes of a string into a new terminated string.
 */
static
NTSTATUS
SspiCopyBytesAsString(
    _In_reads_bytes_(Length) const VOID *Source,
    _In_ SIZE_T Length,
    _Outptr_ PWSTR *Result)
{
    PWSTR Copy;

    /* Room for a terminator even when Length is odd */
    Copy = SspiAlloc(Length + 2 * sizeof(WCHAR));
    if (!Copy)
        return STATUS_NO_MEMORY;

    CopyMemory(Copy, Source, Length);
    *Result = Copy;
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Copies a counted identity string, converting it from ANSI when asked.
 */
static
NTSTATUS
SspiCopyIdentityString(
    _In_ const VOID *Source,
    _In_ ULONG Length,
    _In_ BOOLEAN Ansi,
    _Outptr_ PWSTR *Result)
{
    UNICODE_STRING Unicode;
    ANSI_STRING String;
    NTSTATUS Status;

    *Result = NULL;

    if (!Ansi)
        return SspiCopyBytesAsString(Source, (SIZE_T)Length * sizeof(WCHAR), Result);

    if (Length >= SSPI_MAX_STRING_CHARS)
        return STATUS_INVALID_PARAMETER;

    String.Length = (USHORT)Length;
    String.MaximumLength = (USHORT)Length;
    String.Buffer = (PCHAR)Source;

    Status = RtlAnsiStringToUnicodeString(&Unicode, &String, TRUE);
    if (!NT_SUCCESS(Status))
        return Status;

    /* Sized for the ANSI length too, which callers may count in characters */
    *Result = SspiAlloc(max(Unicode.Length, Length * sizeof(WCHAR)) + 2 * sizeof(WCHAR));
    if (*Result)
        CopyMemory(*Result, Unicode.Buffer, Unicode.Length);
    else
        Status = STATUS_NO_MEMORY;

    RtlFreeUnicodeString(&Unicode);
    return Status;
}

/**
 * @brief
 * Gives the length of an optional string, failing past the identity limit.
 */
static
NTSTATUS
SspiStringChars(
    _In_opt_z_ PCWSTR String,
    _Out_ PULONG Chars)
{
    SIZE_T Length = String ? wcslen(String) : 0;

    if (Length > SSPI_MAX_STRING_CHARS)
        return STATUS_INVALID_PARAMETER;

    *Chars = (ULONG)Length;
    return STATUS_SUCCESS;
}

static
BOOLEAN
SspiIsNullUserName(
    _In_opt_z_ PCWSTR UserName)
{
    return UserName && wcscmp(UserName, SspiNullUserName) == 0;
}

/**
 * @brief
 * Builds "Domain\User", or "User" alone when there is no domain.
 */
static
NTSTATUS
SspiJoinDomainUser(
    _In_reads_bytes_(UserBytes) const VOID *User,
    _In_ SIZE_T UserBytes,
    _In_reads_bytes_(DomainBytes) const VOID *Domain,
    _In_ SIZE_T DomainBytes,
    _Outptr_ PWSTR *Result)
{
    PUCHAR Joined;
    PUCHAR Cursor;

    Joined = SspiAlloc(UserBytes + DomainBytes + 3 * sizeof(WCHAR));
    if (!Joined)
        return STATUS_NO_MEMORY;

    Cursor = Joined;
    if (DomainBytes)
    {
        CopyMemory(Cursor, Domain, DomainBytes);
        Cursor += DomainBytes;
        *(UNALIGNED WCHAR *)Cursor = L'\\';
        Cursor += sizeof(WCHAR);
    }
    CopyMemory(Cursor, User, UserBytes);

    *Result = (PWSTR)Joined;
    return STATUS_SUCCESS;
}

/* CREDENTIAL MARSHALING *****************************************************/

/**
 * @brief
 * Gives how many characters Length bytes marshal to, six bits per character.
 */
static
ULONG
SspiMarshalChars(
    _In_ ULONG Length)
{
    ULONG Tail = Length % 3;

    return (Length / 3) * 4 + (Tail ? Tail + 1 : 0);
}

static
PWCHAR
SspiMarshalBytes(
    _Out_ PWCHAR Out,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length)
{
    const UCHAR *Bytes = Data;
    ULONG Offset;

    for (Offset = 0; Offset < Length; Offset += 3)
    {
        ULONG Take = min(Length - Offset, 3);
        ULONG Bits = 0;
        ULONG Char;

        CopyMemory(&Bits, Bytes + Offset, Take);

        /* n bytes take n + 1 characters */
        for (Char = 0; Char <= Take; Char++)
        {
            *Out++ = (WCHAR)SspiMarshalAlphabet[Bits & 0x3F];
            Bits >>= 6;
        }
    }

    return Out;
}

static
BOOLEAN
SspiUnmarshalChar(
    _Inout_ PCWSTR *Cursor,
    _In_ PCWSTR End,
    _Out_ PULONG Value)
{
    WCHAR Char;

    if (*Cursor >= End)
        return FALSE;

    Char = *(*Cursor)++;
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
SspiUnmarshalBytes(
    _Inout_ PCWSTR *Cursor,
    _In_ PCWSTR End,
    _Out_writes_bytes_(Length) PVOID Data,
    _In_ ULONG Length)
{
    PUCHAR Bytes = Data;
    ULONG Offset;

    for (Offset = 0; Offset < Length; Offset += 3)
    {
        ULONG Take = min(Length - Offset, 3);
        ULONG Bits = 0;
        ULONG Char;
        ULONG Value;

        for (Char = 0; Char <= Take; Char++)
        {
            if (!SspiUnmarshalChar(Cursor, End, &Value))
                return FALSE;

            Bits |= Value << (6 * Char);
        }

        CopyMemory(Bytes + Offset, &Bits, Take);
    }

    return TRUE;
}

/**
 * @brief
 * Marshals a sized credential as Prefix, the byte count, then the bytes.
 */
static
NTSTATUS
SspiMarshalSized(
    _In_reads_(PrefixChars) PCWSTR Prefix,
    _In_ ULONG PrefixChars,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length,
    _Outptr_ PWSTR *Result)
{
    PWCHAR Text;
    PWCHAR Cursor;
    ULONG Chars;

    Chars = PrefixChars + SspiMarshalChars(sizeof(Length)) + SspiMarshalChars(Length);
    Text = SspiAlloc((Chars + 1) * sizeof(WCHAR));
    if (!Text)
        return STATUS_INSUFFICIENT_RESOURCES;

    CopyMemory(Text, Prefix, PrefixChars * sizeof(WCHAR));
    Cursor = SspiMarshalBytes(Text + PrefixChars, &Length, sizeof(Length));
    Cursor = SspiMarshalBytes(Cursor, Data, Length);
    *Cursor = UNICODE_NULL;

    *Result = Text;
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Marshals a "Domain\User" name as a packed credentials user name.
 */
static
NTSTATUS
SspiMarshalPackedUser(
    _In_z_ PCWSTR Name,
    _Outptr_ PWSTR *Result)
{
    static const WCHAR Prefix[] = { L'@', L'@', L'E' };
    SIZE_T Length = wcslen(Name) * sizeof(WCHAR);

    if (Length == 0)
        return STATUS_INSUFFICIENT_RESOURCES;

    return SspiMarshalSized(Prefix, ARRAYSIZE(Prefix), Name, (ULONG)Length, Result);
}

/**
 * @brief
 * Unmarshals a credential made by CredMarshalCredential.
 *
 * @param[out] Type
 * The marshal type.
 *
 * @param[out] Data
 * The certificate hash, the terminated user name, or the blob, freed with
 * SspiLocalFree.
 *
 * @param[out] Length
 * The byte length of Data, not counting a terminator.
 *
 * @return
 * TRUE if the whole string is a well formed marshaled credential.
 */
static
BOOLEAN
SspiUnmarshalCredential(
    _In_opt_z_ PCWSTR Text,
    _Out_ PULONG Type,
    _Outptr_ PVOID *Data,
    _Out_ PULONG Length)
{
    PCWSTR Cursor;
    PCWSTR End;
    PUCHAR Buffer;
    ULONG Size = 0;
    SIZE_T Chars;

    *Data = NULL;

    if (!Text)
        return FALSE;

    Chars = wcslen(Text);
    if (Chars <= 2 || Text[0] != L'@' || Text[1] != L'@')
        return FALSE;

    Cursor = Text + 2;
    End = Text + Chars;
    if (!SspiUnmarshalChar(&Cursor, End, Type))
        return FALSE;

    switch (*Type)
    {
        case SSPI_MARSHAL_CERTIFICATE:
            Size = 20;
            break;

        case SSPI_MARSHAL_BINARY_BLOB:
            if ((ULONG_PTR)(End - Cursor) < SSPI_BLOB_PREFIX_CHARS - 3 ||
                memcmp(Cursor, SspiBlobPrefix + 3, (SSPI_BLOB_PREFIX_CHARS - 3) * sizeof(WCHAR)) != 0)
            {
                return FALSE;
            }
            Cursor += SSPI_BLOB_PREFIX_CHARS - 3;
            /* Fall through */

        case SSPI_MARSHAL_USERNAME:
        case SSPI_MARSHAL_PACKED_USER:
            /* Sizes are whole characters and never zero */
            if (!SspiUnmarshalBytes(&Cursor, End, &Size, sizeof(Size)) || Size == 0 || (Size & 1))
                return FALSE;
            break;

        default:
            return FALSE;
    }

    Buffer = SspiAlloc((SIZE_T)Size + sizeof(WCHAR));
    if (!Buffer)
        return FALSE;

    if (!SspiUnmarshalBytes(&Cursor, End, Buffer, Size) || Cursor != End)
    {
        LocalFree(Buffer);
        return FALSE;
    }

    *Data = Buffer;
    *Length = Size;
    return TRUE;
}

/* IDENTITY TO STRINGS *******************************************************/

/**
 * @brief
 * Builds the packed credentials string for a password and a package list.
 *
 * @param[in] Flags
 * The identity flags to record in the blob.
 *
 * @param[in] Password
 * The password, or NULL for none.
 *
 * @param[in] PackageList
 * The package list, or NULL when PackageChars is zero.
 */
static
NTSTATUS
SspiPackStrings(
    _In_ ULONG Flags,
    _In_opt_z_ PCWSTR Password,
    _In_reads_opt_(PackageChars) PCWSTR PackageList,
    _In_ ULONG PackageChars,
    _Outptr_ PWSTR *Result)
{
    PSSPI_PACKED_PASSWORD Packed = NULL;
    PSSPI_PACKED_STRING_BLOB Blob;
    ULONG PackedSize = 0;
    ULONG PasswordChars;
    ULONG BlobSize;
    ULONG Offset;
    NTSTATUS Status;

    Status = SspiStringChars(Password, &PasswordChars);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Password)
    {
        /* The structure length counts one spare terminator past the data */
        PackedSize = sizeof(*Packed) + PasswordChars * sizeof(WCHAR) + 2 * sizeof(WCHAR);
        if (PackedSize >= USHRT_MAX)
            return STATUS_INVALID_PARAMETER;

        Packed = SspiAlloc(PackedSize + sizeof(WCHAR));
        if (!Packed)
            return STATUS_NO_MEMORY;

        Packed->HeaderLength = sizeof(*Packed);
        Packed->StructureLength = (USHORT)PackedSize;
        Packed->CredType = SspiPasswordCredType;
        Packed->DataOffset = sizeof(*Packed);
        Packed->DataLength = (USHORT)(PasswordChars * sizeof(WCHAR));
        CopyMemory(Packed + 1, Password, Packed->DataLength);
    }

    BlobSize = sizeof(*Blob) + PackedSize + PackageChars * sizeof(WCHAR);
    if (BlobSize >= USHRT_MAX)
    {
        SspiFreeSecret(Packed, PackedSize);
        return STATUS_INVALID_PARAMETER;
    }

    Blob = SspiAlloc(BlobSize + sizeof(WCHAR));
    if (!Blob)
    {
        SspiFreeSecret(Packed, PackedSize);
        return STATUS_NO_MEMORY;
    }

    Blob->HeaderLength = sizeof(*Blob);
    Blob->Flags = Flags;
    Offset = sizeof(*Blob);

    if (Packed)
    {
        Blob->CredentialsOffset = Offset;
        Blob->CredentialsLength = (USHORT)PackedSize;
        CopyMemory((PUCHAR)Blob + Offset, Packed, PackedSize);
        Offset += PackedSize;
    }

    if (PackageChars)
    {
        Blob->PackageListOffset = Offset;
        Blob->PackageListLength = (USHORT)PackageChars;
        CopyMemory((PUCHAR)Blob + Offset, PackageList, PackageChars * sizeof(WCHAR));
    }

    /* The string leaves out the marker that starts a marshaled blob */
    Status = SspiMarshalSized(NULL, 0, Blob, BlobSize, Result);

    SspiFreeSecret(Blob, BlobSize);
    SspiFreeSecret(Packed, PackedSize);
    return Status;
}

/**
 * @brief
 * Encodes a SEC_WINNT_AUTH_IDENTITY_EX2 identity as strings.
 */
static
NTSTATUS
SspiEncodeIdentityEx2(
    _In_ const SEC_WINNT_AUTH_IDENTITY_EX2 *Identity,
    _Out_ PWSTR *UserName,
    _Out_ PWSTR *DomainName,
    _Out_opt_ PWSTR *PackedCredentials)
{
    const UCHAR *Base = (const UCHAR *)Identity;
    PSSPI_PACKED_STRING_BLOB Blob;
    PWSTR Joined;
    ULONG BlobSize;
    ULONG Aligned;
    ULONG Flags;
    NTSTATUS Status;

    if ((ULONG)Identity->UserLength + Identity->DomainLength >= SSPI_MAX_STRING_CHARS ||
        (Identity->Flags & SEC_WINNT_AUTH_IDENTITY_FLAGS_PROCESS_ENCRYPTED))
    {
        return STATUS_INVALID_PARAMETER;
    }

    if (!PackedCredentials || (!Identity->PackedCredentialsOffset && !Identity->PackageListLength))
    {
        /* Lengths here are in bytes */
        if (Identity->UserOffset)
        {
            Status = SspiCopyBytesAsString(Base + Identity->UserOffset, Identity->UserLength, UserName);
            if (!NT_SUCCESS(Status))
                return Status;
        }

        if (Identity->DomainOffset)
        {
            Status = SspiCopyBytesAsString(Base + Identity->DomainOffset, Identity->DomainLength, DomainName);
            if (!NT_SUCCESS(Status))
                return Status;
        }

        return STATUS_SUCCESS;
    }

    Status = SspiJoinDomainUser(Base + Identity->UserOffset,
                                Identity->UserLength,
                                Base + Identity->DomainOffset,
                                Identity->DomainLength,
                                &Joined);
    if (!NT_SUCCESS(Status))
        return Status;

    if (!Identity->UserLength && !Identity->DomainLength)
        Status = SspiCopyBytesAsString(SspiNullUserName, sizeof(SspiNullUserName) - sizeof(WCHAR), UserName);
    else
        Status = SspiMarshalPackedUser(Joined, UserName);

    LocalFree(Joined);
    if (!NT_SUCCESS(Status))
        return Status;

    BlobSize = sizeof(*Blob) + Identity->PackedCredentialsLength + Identity->PackageListLength;
    if (BlobSize >= USHRT_MAX)
        return STATUS_INVALID_PARAMETER;

    Aligned = (BlobSize + 1) & ~1UL;
    Blob = SspiAlloc(Aligned + sizeof(WCHAR));
    if (!Blob)
        return STATUS_NO_MEMORY;

    Flags = Identity->Flags;
    if (!Identity->DomainOffset)
        Flags |= SEC_WINNT_AUTH_IDENTITY_FLAGS_NULL_DOMAIN;
    if (!Identity->UserOffset)
        Flags |= SEC_WINNT_AUTH_IDENTITY_FLAGS_NULL_USER;

    Blob->HeaderLength = sizeof(*Blob);
    Blob->Flags = Flags;
    Blob->CredentialsOffset = sizeof(*Blob);
    Blob->CredentialsLength = Identity->PackedCredentialsLength;
    CopyMemory(Blob + 1, Base + Identity->PackedCredentialsOffset, Identity->PackedCredentialsLength);

    /* The package list length goes in as characters */
    Blob->PackageListOffset = sizeof(*Blob) + Identity->PackedCredentialsLength;
    Blob->PackageListLength = Identity->PackageListLength / sizeof(WCHAR);
    CopyMemory((PUCHAR)Blob + Blob->PackageListOffset,
               Base + Identity->PackageListOffset,
               Identity->PackageListLength);

    Status = SspiMarshalSized(NULL, 0, Blob, Aligned, PackedCredentials);

    SspiFreeSecret(Blob, Aligned);
    return Status;
}

/**
 * @brief
 * Splits a user name that is a marshaled "Domain\User" back into two names.
 * The part before the separator becomes the user name, as on Windows.
 */
static
NTSTATUS
SspiSplitPackedUser(
    _Inout_ PWSTR *UserName,
    _Inout_ PWSTR *DomainName)
{
    PWSTR Separator;
    PVOID Data;
    ULONG Length;
    ULONG Type;
    ULONG Chars;
    PWSTR Name;
    NTSTATUS Status;

    if (*DomainName && **DomainName)
        return STATUS_SUCCESS;

    if (SspiIsNullUserName(*UserName))
    {
        LocalFree(*UserName);
        LocalFree(*DomainName);
        *UserName = NULL;
        *DomainName = NULL;
        return STATUS_SUCCESS;
    }

    if (!SspiUnmarshalCredential(*UserName, &Type, &Data, &Length))
        return STATUS_SUCCESS;

    if (Type != SSPI_MARSHAL_PACKED_USER)
    {
        LocalFree(Data);
        return STATUS_SUCCESS;
    }

    LocalFree(*UserName);
    LocalFree(*DomainName);
    *UserName = NULL;
    *DomainName = NULL;

    Name = Data;
    Separator = wcschr(Name, L'\\');
    if (Separator)
    {
        *Separator = UNICODE_NULL;
        Status = SspiStringChars(Separator + 1, &Chars);
        if (NT_SUCCESS(Status))
            Status = SspiCopyBytesAsString(Separator + 1, Chars * sizeof(WCHAR), DomainName);

        if (!NT_SUCCESS(Status))
        {
            LocalFree(Data);
            return Status;
        }
    }

    Status = SspiStringChars(Name, &Chars);
    if (NT_SUCCESS(Status))
        Status = SspiCopyBytesAsString(Name, Chars * sizeof(WCHAR), UserName);

    LocalFree(Data);
    return Status;
}

/**
 * @brief
 * Encodes a SEC_WINNT_AUTH_IDENTITY or SEC_WINNT_AUTH_IDENTITY_EX identity as strings.
 */
static
NTSTATUS
SspiEncodeIdentity(
    _In_ PSEC_WINNT_AUTH_IDENTITY_OPAQUE Identity,
    _Out_ PWSTR *UserName,
    _Out_ PWSTR *DomainName,
    _Out_opt_ PWSTR *PackedCredentials)
{
    const SEC_WINNT_AUTH_IDENTITY_EXW *Ex = Identity;
    const SEC_WINNT_AUTH_IDENTITY_W *Plain = Identity;
    PWSTR PackageList = NULL;
    PWSTR Password = NULL;
    PWSTR Joined = NULL;
    BOOLEAN Packages = FALSE;
    ULONG UserChars;
    ULONG DomainChars;
    ULONG PasswordChars = 0;
    ULONG Flags;
    BOOLEAN Ansi;
    NTSTATUS Status;

    /* The EX form carries the plain one after its version and length */
    if (Ex->Version == SEC_WINNT_AUTH_IDENTITY_VERSION)
    {
        Plain = (const SEC_WINNT_AUTH_IDENTITY_W *)&Ex->User;
        Packages = (PackedCredentials && Ex->PackageListLength);
    }

    if (Plain->Flags & SEC_WINNT_AUTH_IDENTITY_FLAGS_PROCESS_ENCRYPTED)
        return STATUS_INVALID_PARAMETER;

    Ansi = !!(Plain->Flags & SEC_WINNT_AUTH_IDENTITY_ANSI);

    if (Plain->User)
    {
        Status = SspiCopyIdentityString(Plain->User, Plain->UserLength, Ansi, UserName);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    if (Plain->Domain)
    {
        Status = SspiCopyIdentityString(Plain->Domain, Plain->DomainLength, Ansi, DomainName);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    if (PackedCredentials && Plain->Password)
    {
        Status = SspiCopyIdentityString(Plain->Password, Plain->PasswordLength, Ansi, &Password);
        if (!NT_SUCCESS(Status))
            return Status;
        PasswordChars = (ULONG)wcslen(Password);
    }

    if (!Packages)
    {
        if (PackedCredentials)
        {
            *PackedCredentials = Password;
            return STATUS_SUCCESS;
        }

        return SspiSplitPackedUser(UserName, DomainName);
    }

    Status = SspiCopyIdentityString(Ex->PackageList, Ex->PackageListLength, Ansi, &PackageList);
    if (!NT_SUCCESS(Status))
        goto Done;

    /* The names move into a packed user name, the rest into the string */
    Status = SspiStringChars(*UserName, &UserChars);
    if (NT_SUCCESS(Status))
        Status = SspiStringChars(*DomainName, &DomainChars);
    if (NT_SUCCESS(Status))
        Status = SspiStringChars(Password, &PasswordChars);
    if (!NT_SUCCESS(Status))
        goto Done;

    Status = SspiJoinDomainUser(*UserName,
                                UserChars * sizeof(WCHAR),
                                *DomainName,
                                DomainChars * sizeof(WCHAR),
                                &Joined);
    if (!NT_SUCCESS(Status))
        goto Done;

    LocalFree(*DomainName);
    LocalFree(*UserName);
    *DomainName = NULL;
    *UserName = NULL;

    if (UserChars || DomainChars)
        Status = SspiMarshalPackedUser(Joined, UserName);
    else
        Status = SspiCopyBytesAsString(SspiNullUserName, sizeof(SspiNullUserName) - sizeof(WCHAR), UserName);
    if (!NT_SUCCESS(Status))
        goto Done;

    Flags = Plain->Flags;
    if (!Plain->Domain)
        Flags |= SEC_WINNT_AUTH_IDENTITY_FLAGS_NULL_DOMAIN;
    if (!Plain->User)
        Flags |= SEC_WINNT_AUTH_IDENTITY_FLAGS_NULL_USER;

    Status = SspiPackStrings(Flags, Password, PackageList, Ex->PackageListLength, PackedCredentials);

Done:
    LocalFree(Joined);
    LocalFree(PackageList);
    SspiFreeSecret(Password, (SIZE_T)PasswordChars * sizeof(WCHAR));
    return Status;
}

/**
 * @brief
 * Encodes an identity as a user name, a domain name and a packed credentials
 * string, each freed with SspiLocalFree.
 *
 * @param[in] AuthIdentity
 * The identity.
 *
 * @param[out] UserName
 * Receives the user name or NULL.
 *
 * @param[out] DomainName
 * Receives the domain name or NULL.
 *
 * @param[out] PackedCredentials
 * Optionally receives the password or packed credentials string.
 *
 * @return
 * SEC_E_OK or an SSPI error. A NULL identity gives STATUS_INVALID_PARAMETER,
 * unconverted, as on Windows.
 */
SECURITY_STATUS
SEC_ENTRY
SspiEncodeAuthIdentityAsStrings(
    _In_ PSEC_WINNT_AUTH_IDENTITY_OPAQUE AuthIdentity,
    _Outptr_result_maybenull_ PCWSTR *UserName,
    _Outptr_result_maybenull_ PCWSTR *DomainName,
    _Outptr_opt_result_maybenull_ PCWSTR *PackedCredentials)
{
    NTSTATUS Status;

    TRACE("%p %p %p %p\n", AuthIdentity, UserName, DomainName, PackedCredentials);

    if (!AuthIdentity)
        return STATUS_INVALID_PARAMETER;

    *UserName = NULL;
    *DomainName = NULL;
    if (PackedCredentials)
        *PackedCredentials = NULL;

    if (*(PULONG)AuthIdentity == SEC_WINNT_AUTH_IDENTITY_VERSION_2)
    {
        Status = SspiEncodeIdentityEx2(AuthIdentity,
                                       (PWSTR *)UserName,
                                       (PWSTR *)DomainName,
                                       (PWSTR *)PackedCredentials);
    }
    else
    {
        Status = SspiEncodeIdentity(AuthIdentity,
                                    (PWSTR *)UserName,
                                    (PWSTR *)DomainName,
                                    (PWSTR *)PackedCredentials);
    }

    if (!NT_SUCCESS(Status))
    {
        SspiLocalFree((PVOID)*UserName);
        SspiLocalFree((PVOID)*DomainName);
        *UserName = NULL;
        *DomainName = NULL;

        if (PackedCredentials)
        {
            SspiLocalFree((PVOID)*PackedCredentials);
            *PackedCredentials = NULL;
        }
    }

    return SspiStatusFromNt(Status);
}

/* STRINGS TO IDENTITY *******************************************************/

/**
 * @brief
 * Builds a marshalled SEC_WINNT_AUTH_IDENTITY_EX with its strings inline.
 */
static
NTSTATUS
SspiBuildIdentity(
    _In_opt_z_ PCWSTR UserName,
    _In_opt_z_ PCWSTR DomainName,
    _In_opt_z_ PCWSTR Password,
    _In_opt_z_ PCWSTR PackageList,
    _Outptr_ PSEC_WINNT_AUTH_IDENTITY_OPAQUE *AuthIdentity)
{
    PSEC_WINNT_AUTH_IDENTITY_EXW Identity;
    ULONG UserChars, DomainChars, PasswordChars, PackageChars;
    SIZE_T Size;
    PWCHAR Cursor;
    NTSTATUS Status;

    Status = SspiStringChars(UserName, &UserChars);
    if (NT_SUCCESS(Status))
        Status = SspiStringChars(DomainName, &DomainChars);
    if (NT_SUCCESS(Status))
        Status = SspiStringChars(Password, &PasswordChars);
    if (NT_SUCCESS(Status))
        Status = SspiStringChars(PackageList, &PackageChars);
    if (!NT_SUCCESS(Status))
        return Status;

    /* Each present string is stored with its terminator */
    Size = sizeof(*Identity);
    if (UserName)
        Size += (UserChars + 1) * sizeof(WCHAR);
    if (DomainName)
        Size += (DomainChars + 1) * sizeof(WCHAR);
    if (Password)
        Size += (PasswordChars + 1) * sizeof(WCHAR);
    if (PackageList)
        Size += (PackageChars + 1) * sizeof(WCHAR);

    Identity = SspiAlloc(Size + sizeof(WCHAR));
    if (!Identity)
        return STATUS_NO_MEMORY;

    Identity->Version = SEC_WINNT_AUTH_IDENTITY_VERSION;
    Identity->Length = sizeof(*Identity);
    Identity->Flags = SEC_WINNT_AUTH_IDENTITY_UNICODE | SEC_WINNT_AUTH_IDENTITY_MARSHALLED;
    Cursor = (PWCHAR)(Identity + 1);

    if (UserName)
    {
        Identity->User = Cursor;
        Identity->UserLength = UserChars;
        CopyMemory(Cursor, UserName, UserChars * sizeof(WCHAR));
        Cursor += UserChars + 1;
    }

    if (DomainName)
    {
        Identity->Domain = Cursor;
        Identity->DomainLength = DomainChars;
        CopyMemory(Cursor, DomainName, DomainChars * sizeof(WCHAR));
        Cursor += DomainChars + 1;
    }

    if (Password)
    {
        Identity->Password = Cursor;
        Identity->PasswordLength = PasswordChars;
        CopyMemory(Cursor, Password, PasswordChars * sizeof(WCHAR));
        Cursor += PasswordChars + 1;
    }

    if (PackageList)
    {
        Identity->PackageList = Cursor;
        Identity->PackageListLength = PackageChars;
        CopyMemory(Cursor, PackageList, PackageChars * sizeof(WCHAR));
    }

    *AuthIdentity = Identity;
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Decodes a packed credentials string made for a packed or null user name
 * and builds the identity it describes.
 *
 * @return
 * STATUS_SUCCESS, an error, or STATUS_MORE_PROCESSING_REQUIRED when the
 * strings are to be stored as given instead.
 */
static
NTSTATUS
SspiUnpackStrings(
    _In_z_ PCWSTR UserName,
    _In_opt_z_ PCWSTR PackedCredentials,
    _Outptr_ PSEC_WINNT_AUTH_IDENTITY_OPAQUE *AuthIdentity)
{
    PSSPI_PACKED_STRING_BLOB Blob;
    PSSPI_PACKED_PASSWORD Packed;
    PWSTR PackageList = NULL;
    PWSTR Password = NULL;
    PWSTR NameCopy = NULL;
    PWSTR Marked = NULL;
    PCWSTR FinalUser;
    PCWSTR FinalDomain;
    PWSTR UserPart = NULL;
    PVOID BlobData = NULL;
    PVOID NameData = NULL;
    ULONG BlobSize;
    ULONG NameSize;
    ULONG PackedChars;
    ULONG Type;
    ULONG End;
    BOOLEAN NullUser = SspiIsNullUserName(UserName);
    NTSTATUS Status;

    Status = SspiStringChars(PackedCredentials, &PackedChars);
    if (!NT_SUCCESS(Status))
        return Status;

    if (!NullUser)
    {
        if (!SspiUnmarshalCredential(UserName, &Type, &NameData, &NameSize))
            return STATUS_INSUFFICIENT_RESOURCES;

        if (Type != SSPI_MARSHAL_PACKED_USER)
        {
            Status = STATUS_MORE_PROCESSING_REQUIRED;
            goto Done;
        }
    }

    /* The string may or may not still carry the marker of a marshaled blob */
    Marked = SspiAlloc((PackedChars + SSPI_BLOB_PREFIX_CHARS + 2) * sizeof(WCHAR));
    if (!Marked)
    {
        Status = STATUS_NO_MEMORY;
        goto Done;
    }

    if (PackedChars >= SSPI_BLOB_PREFIX_CHARS &&
        memcmp(PackedCredentials, SspiBlobPrefix, sizeof(SspiBlobPrefix)) == 0)
    {
        CopyMemory(Marked, PackedCredentials, PackedChars * sizeof(WCHAR));
    }
    else
    {
        CopyMemory(Marked, SspiBlobPrefix, sizeof(SspiBlobPrefix));
        if (PackedChars)
            CopyMemory(Marked + SSPI_BLOB_PREFIX_CHARS, PackedCredentials, PackedChars * sizeof(WCHAR));
    }

    if (!SspiUnmarshalCredential(Marked, &Type, &BlobData, &BlobSize) ||
        Type != SSPI_MARSHAL_BINARY_BLOB)
    {
        Status = NullUser ? STATUS_MORE_PROCESSING_REQUIRED : STATUS_INVALID_PARAMETER;
        goto Done;
    }

    Blob = BlobData;
    if (BlobSize < sizeof(*Blob) || Blob->HeaderLength < sizeof(*Blob))
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Done;
    }

    if (Blob->CredentialsOffset)
    {
        End = Blob->CredentialsOffset + Blob->CredentialsLength;
        if (Blob->CredentialsOffset > BlobSize)
            Status = STATUS_INVALID_PARAMETER;
        else if (End < Blob->CredentialsOffset)
            Status = STATUS_INTEGER_OVERFLOW;
        else if (End > BlobSize)
            Status = STATUS_INVALID_PARAMETER;
        if (!NT_SUCCESS(Status))
            goto Done;

        Packed = (PSSPI_PACKED_PASSWORD)((PUCHAR)Blob + Blob->CredentialsOffset);
        if (Blob->CredentialsLength == 0)
        {
            Status = SspiCopyBytesAsString(L"", 0, &Password);
        }
        else if (Blob->CredentialsLength < sizeof(*Packed) ||
                 Packed->HeaderLength < sizeof(*Packed) ||
                 Packed->StructureLength > Blob->CredentialsLength)
        {
            Status = STATUS_INVALID_PARAMETER;
        }
        else if (!IsEqualGUID(&Packed->CredType, &SspiPasswordCredType))
        {
            /* Other credential types are kept as the caller gave them */
            Status = STATUS_MORE_PROCESSING_REQUIRED;
        }
        else
        {
            End = Packed->DataOffset + Packed->DataLength;
            if (Packed->DataOffset > Packed->StructureLength)
                Status = STATUS_INVALID_PARAMETER;
            else if (End < Packed->DataOffset)
                Status = STATUS_INTEGER_OVERFLOW;
            else if (End > Packed->StructureLength)
                Status = STATUS_INVALID_PARAMETER;
            else
                Status = SspiCopyBytesAsString((PUCHAR)Packed + Packed->DataOffset, Packed->DataLength, &Password);
        }

        if (!NT_SUCCESS(Status) || Status == STATUS_MORE_PROCESSING_REQUIRED)
            goto Done;
    }

    if (Blob->PackageListOffset)
    {
        End = Blob->PackageListOffset + Blob->PackageListLength * sizeof(WCHAR);
        if (Blob->PackageListOffset > BlobSize)
            Status = STATUS_INVALID_PARAMETER;
        else if (End < Blob->PackageListOffset)
            Status = STATUS_INTEGER_OVERFLOW;
        else if (End > BlobSize)
            Status = STATUS_INVALID_PARAMETER;
        else
            Status = SspiCopyBytesAsString((PUCHAR)Blob + Blob->PackageListOffset,
                                           Blob->PackageListLength * sizeof(WCHAR),
                                           &PackageList);
        if (!NT_SUCCESS(Status))
            goto Done;
    }

    /* A packed user name of "Domain\User" names both */
    if (NameData && *(PWSTR)NameData && wcschr(NameData, L'\\'))
    {
        ULONG Chars;
        PWSTR Separator;

        Status = SspiStringChars(NameData, &Chars);
        if (NT_SUCCESS(Status))
            Status = SspiCopyBytesAsString(NameData, Chars * sizeof(WCHAR), &NameCopy);
        if (!NT_SUCCESS(Status))
            goto Done;

        Separator = wcschr(NameCopy, L'\\');
        *Separator = UNICODE_NULL;
        UserPart = Separator + 1;
    }

    if (Blob->Flags & SEC_WINNT_AUTH_IDENTITY_FLAGS_NULL_USER)
        FinalUser = NULL;
    else if (UserPart)
        FinalUser = UserPart;
    else if (NameData)
        FinalUser = NameData;
    else
        FinalUser = L"";

    if (Blob->Flags & SEC_WINNT_AUTH_IDENTITY_FLAGS_NULL_DOMAIN)
        FinalDomain = NULL;
    else if (NameCopy)
        FinalDomain = NameCopy;
    else
        FinalDomain = L"";

    Status = SspiBuildIdentity(FinalUser, FinalDomain, Password, PackageList, AuthIdentity);

Done:
    if (Password)
        SspiFreeSecret(Password, wcslen(Password) * sizeof(WCHAR));
    LocalFree(PackageList);
    LocalFree(NameCopy);
    LocalFree(NameData);
    LocalFree(BlobData);
    LocalFree(Marked);
    return Status;
}

/**
 * @brief
 * Builds an identity from a user name, a domain name and a password or packed
 * credentials string. Free it with SspiFreeAuthIdentity.
 *
 * @return
 * SEC_E_OK or an SSPI error.
 */
SECURITY_STATUS
SEC_ENTRY
SspiEncodeStringsAsAuthIdentity(
    _In_opt_z_ PCWSTR UserName,
    _In_opt_z_ PCWSTR DomainName,
    _In_opt_z_ PCWSTR PackedCredentials,
    _Outptr_ PSEC_WINNT_AUTH_IDENTITY_OPAQUE *AuthIdentity)
{
    PWSTR NameCopy = NULL;
    PCWSTR User = UserName;
    PCWSTR Domain = DomainName;
    NTSTATUS Status = STATUS_MORE_PROCESSING_REQUIRED;

    TRACE("%s %s %p %p\n", debugstr_w(UserName), debugstr_w(DomainName), PackedCredentials, AuthIdentity);

    if (!UserName && !DomainName && !PackedCredentials)
        return SspiStatusFromNt(STATUS_INVALID_PARAMETER);

    if (User)
    {
        /* "Domain\User" with no separate domain is split in two */
        if (*User && (!Domain || !*Domain) && wcschr(User, L'\\'))
        {
            ULONG Chars;
            PWSTR Separator;

            Status = SspiStringChars(User, &Chars);
            if (NT_SUCCESS(Status))
                Status = SspiCopyBytesAsString(User, Chars * sizeof(WCHAR), &NameCopy);
            if (!NT_SUCCESS(Status))
                return SspiStatusFromNt(Status);

            Separator = wcschr(NameCopy, L'\\');
            *Separator = UNICODE_NULL;
            Domain = NameCopy;
            User = Separator + 1;
            Status = STATUS_MORE_PROCESSING_REQUIRED;
        }

        /* Only a packed or null user name comes with a packed string to decode */
        if (*User && !(Domain && *Domain))
        {
            ULONG Type;
            ULONG Length;
            PVOID Data;

            if (SspiIsNullUserName(User))
            {
                Status = SspiUnpackStrings(User, PackedCredentials, AuthIdentity);
            }
            else if (SspiUnmarshalCredential(User, &Type, &Data, &Length))
            {
                LocalFree(Data);
                Status = SspiUnpackStrings(User, PackedCredentials, AuthIdentity);
            }
        }
    }

    if (Status == STATUS_MORE_PROCESSING_REQUIRED)
        Status = SspiBuildIdentity(User, Domain, PackedCredentials, NULL, AuthIdentity);

    LocalFree(NameCopy);
    return SspiStatusFromNt(Status);
}

/* LIFETIME ******************************************************************/

/**
 * @brief
 * Clears the secret an identity holds, leaving the identity allocated.
 */
VOID
SEC_ENTRY
SspiZeroAuthIdentity(
    _In_opt_ PSEC_WINNT_AUTH_IDENTITY_OPAQUE AuthData)
{
    const SEC_WINNT_AUTH_IDENTITY_W *Plain = AuthData;
    PSEC_WINNT_AUTH_IDENTITY_EX2 Ex2 = AuthData;
    PSEC_WINNT_AUTH_IDENTITY_EXW Ex = AuthData;

    TRACE("%p\n", AuthData);

    if (!AuthData)
        return;

    /* Everything past the header of the packed form is secret */
    if (Ex2->Version == SEC_WINNT_AUTH_IDENTITY_VERSION_2)
    {
        SecureZeroMemory((PUCHAR)Ex2 + Ex2->cbHeaderLength, Ex2->cbStructureLength - Ex2->cbHeaderLength);
        return;
    }

    if (Ex->Version == SEC_WINNT_AUTH_IDENTITY_VERSION)
        Plain = (const SEC_WINNT_AUTH_IDENTITY_W *)&Ex->User;

    if (Plain->PasswordLength && Plain->Password)
    {
        SIZE_T Unit = (Plain->Flags & SEC_WINNT_AUTH_IDENTITY_ANSI) ? sizeof(CHAR) : sizeof(WCHAR);

        SecureZeroMemory(Plain->Password, Plain->PasswordLength * Unit);
    }
}

/**
 * @brief
 * Clears and frees an identity. Strings stored apart from it are freed too,
 * unless it is marshalled.
 */
VOID
SEC_ENTRY
SspiFreeAuthIdentity(
    _In_opt_ PSEC_WINNT_AUTH_IDENTITY_OPAQUE AuthData)
{
    PSEC_WINNT_AUTH_IDENTITY_EXW Ex = AuthData;
    PSEC_WINNT_AUTH_IDENTITY_W Plain = AuthData;

    TRACE("%p\n", AuthData);

    if (!AuthData)
        return;

    SspiZeroAuthIdentity(AuthData);

    if (Ex->Version != SEC_WINNT_AUTH_IDENTITY_VERSION_2)
    {
        if (Ex->Version == SEC_WINNT_AUTH_IDENTITY_VERSION)
        {
            Plain = (PSEC_WINNT_AUTH_IDENTITY_W)&Ex->User;
            if (!(Ex->Flags & SEC_WINNT_AUTH_IDENTITY_MARSHALLED) && Ex->PackageList)
            {
                SspiLocalFree(Ex->PackageList);
                Ex->PackageList = NULL;
            }
        }

        if (!(Plain->Flags & SEC_WINNT_AUTH_IDENTITY_MARSHALLED))
        {
            SspiLocalFree(Plain->User);
            SspiLocalFree(Plain->Domain);
            SspiLocalFree(Plain->Password);
            Plain->User = NULL;
            Plain->Domain = NULL;
            Plain->Password = NULL;
        }
    }

    SspiLocalFree(AuthData);
}

/**
 * @brief
 * Frees memory returned by the Sspi identity functions.
 */
VOID
SEC_ENTRY
SspiLocalFree(
    _In_opt_ PVOID DataBuffer)
{
    TRACE("%p\n", DataBuffer);

    if (DataBuffer)
        LocalFree(DataBuffer);
}
