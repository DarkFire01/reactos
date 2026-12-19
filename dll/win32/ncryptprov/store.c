/*
 * PROJECT:     ReactOS Microsoft Software Key Storage Provider
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Key files: naming, layout, DPAPI protection and security
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

#include "ncryptprov.h"
#include <userenv.h>

WINE_DEFAULT_DEBUG_CHANNEL(ncryptprov);

/* Key file layout: a header of 11 DWORDs, the key name, then the blobs of slot 1 and slot 2 */
#define NKP_FILE_VERSION        1
#define NKP_FILE_HEADER_DWORDS  11
#define NKP_FILE_HEADER_SIZE    (NKP_FILE_HEADER_DWORDS * sizeof(DWORD))

/* Per slot: algorithm type, public properties, protected private properties, protected key */
typedef struct _NKP_FILE_SLOT
{
    DWORD TypeId;
    PBYTE Public;
    DWORD PublicSize;
    PBYTE PrivateProperties;
    DWORD PrivatePropertiesSize;
    PBYTE PrivateKey;
    DWORD PrivateKeySize;
} NKP_FILE_SLOT, *PNKP_FILE_SLOT;

typedef struct _NKP_FILE_IMAGE
{
    PBYTE Buffer;
    DWORD Size;
    PWSTR Name;
    NKP_FILE_SLOT Slots[2];
} NKP_FILE_IMAGE, *PNKP_FILE_IMAGE;

/* Serialized property record header */
typedef struct _NKP_PROPERTY_RECORD
{
    DWORD TotalSize;
    DWORD Id;
    DWORD Reserved;
    DWORD NameSize;
    DWORD ValueSize;
} NKP_PROPERTY_RECORD, *PNKP_PROPERTY_RECORD;

#define NKP_PROPID_PUBLIC_KEY   10

static const char NkpPropertyEntropy[] = "6jnkd5J3ZdQDtrsu";
static const char NkpKeyEntropy[] = "xT5rZW5qVVbrvpuA";

static const WCHAR NkpMachineKeysSddl[] = L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FR;;;WD)";
static const WCHAR NkpSystemKeysSddl[] = L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)";
static const WCHAR NkpMachineFileSddl[] = L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)";

static CRITICAL_SECTION NkpStoreLock;
static LIST_ENTRY NkpEnumStates = { &NkpEnumStates, &NkpEnumStates };

typedef struct _NKP_ENUM_LINK
{
    LIST_ENTRY Link;
    PNKP_ENUM_STATE State;
} NKP_ENUM_LINK, *PNKP_ENUM_LINK;

VOID
NkpStoreInitialize(VOID)
{
    InitializeCriticalSection(&NkpStoreLock);
}

VOID
NkpStoreUninitialize(VOID)
{
    DeleteCriticalSection(&NkpStoreLock);
}

/* Paths */

static
SECURITY_STATUS
NkpConcat(
    _Outptr_ PWSTR *Result,
    _In_ LPCWSTR First,
    _In_opt_ LPCWSTR Second,
    _In_opt_ LPCWSTR Third)
{
    SIZE_T Chars;
    PWSTR Buffer;

    Chars = wcslen(First) + (Second ? wcslen(Second) : 0) + (Third ? wcslen(Third) : 0) + 1;
    Buffer = NkpAlloc(Chars * sizeof(WCHAR));
    if (!Buffer)
        return NTE_NO_MEMORY;

    StringCchCopyW(Buffer, Chars, First);
    if (Second)
        StringCchCatW(Buffer, Chars, Second);
    if (Third)
        StringCchCatW(Buffer, Chars, Third);

    *Result = Buffer;
    return ERROR_SUCCESS;
}

static
HANDLE
NkpOpenCallerToken(VOID)
{
    HANDLE Token;

    if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &Token))
        return Token;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
        return Token;
    return NULL;
}

/* LocalSystem, LocalService and NetworkService keep their keys under SystemKeys */
static
BOOLEAN
NkpIsServiceAccount(
    _In_ HANDLE Token)
{
    BYTE Buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    PTOKEN_USER User = (PTOKEN_USER)Buffer;
    DWORD Size;

    if (!GetTokenInformation(Token, TokenUser, Buffer, sizeof(Buffer), &Size))
        return FALSE;

    return IsWellKnownSid(User->User.Sid, WinLocalSystemSid) ||
           IsWellKnownSid(User->User.Sid, WinLocalServiceSid) ||
           IsWellKnownSid(User->User.Sid, WinNetworkServiceSid);
}

/* Root folder and the relative part below it that holds the key files */
static
SECURITY_STATUS
NkpGetStoreRoot(
    _In_ BOOLEAN Machine,
    _Outptr_ PWSTR *Root,
    _Out_ LPCWSTR *Relative)
{
    WCHAR Path[MAX_PATH];
    DWORD Chars = ARRAYSIZE(Path);
    HANDLE Token;
    BOOLEAN Service;
    BOOL Ok;

    if (Machine)
    {
        if (!GetAllUsersProfileDirectoryW(Path, &Chars))
            return HRESULT_FROM_WIN32(GetLastError());
        *Relative = L"Microsoft\\Crypto\\Keys\\";
        return NkpConcat(Root, Path, NULL, NULL);
    }

    Token = NkpOpenCallerToken();
    if (!Token)
        return HRESULT_FROM_WIN32(GetLastError());

    Service = NkpIsServiceAccount(Token);
    if (Service)
    {
        Ok = GetAllUsersProfileDirectoryW(Path, &Chars);
        *Relative = L"Microsoft\\Crypto\\SystemKeys\\";
    }
    else
    {
        Ok = GetUserProfileDirectoryW(Token, Path, &Chars);
        *Relative = L"Microsoft\\Crypto\\Keys\\";
    }
    CloseHandle(Token);

    if (!Ok)
        return NTE_FAIL;

    if (Service)
        return NkpConcat(Root, Path, NULL, NULL);
    return NkpConcat(Root, Path, L"\\AppData\\Roaming", NULL);
}

/* Creates each missing folder below the root; Keys and SystemKeys get their own DACL */
static
SECURITY_STATUS
NkpCreateStoreDirectories(
    _In_ LPCWSTR Root,
    _In_ LPCWSTR Relative,
    _In_ BOOLEAN Machine)
{
    SECURITY_ATTRIBUTES Attributes;
    PSECURITY_DESCRIPTOR Sd;
    SECURITY_STATUS Status;
    LPCWSTR Sddl;
    PWSTR Path;
    PWSTR Component;
    PWSTR Cursor;
    DWORD Error;

    Status = NkpConcat(&Path, Root, L"\\", Relative);
    if (Status != ERROR_SUCCESS)
        return Status;

    Component = Path + wcslen(Root) + 1;
    for (Cursor = Component; *Cursor; Cursor++)
    {
        if (*Cursor != L'\\')
            continue;

        *Cursor = UNICODE_NULL;

        Sddl = NULL;
        if (Machine && !wcscmp(Component, L"Keys"))
            Sddl = NkpMachineKeysSddl;
        else if (!wcscmp(Component, L"SystemKeys"))
            Sddl = NkpSystemKeysSddl;

        Sd = NULL;
        if (Sddl && !ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl, SDDL_REVISION_1, &Sd, NULL))
        {
            Error = GetLastError();
            NkpFree(Path);
            return HRESULT_FROM_WIN32(Error);
        }

        Attributes.nLength = sizeof(Attributes);
        Attributes.lpSecurityDescriptor = Sd;
        Attributes.bInheritHandle = FALSE;

        if (!CreateDirectoryW(Path, Sd ? &Attributes : NULL))
        {
            Error = GetLastError();
            if (Error != ERROR_ALREADY_EXISTS)
            {
                if (Sd)
                    LocalFree(Sd);
                NkpFree(Path);
                return HRESULT_FROM_WIN32(Error);
            }
        }

        if (Sd)
            LocalFree(Sd);

        *Cursor = L'\\';
        Component = Cursor + 1;
    }

    NkpFree(Path);
    return ERROR_SUCCESS;
}

static
SECURITY_STATUS
NkpReadMachineGuid(
    _Out_writes_(Chars) PWSTR Buffer,
    _In_ DWORD Chars)
{
    DWORD Size = Chars * sizeof(WCHAR);
    DWORD Type;
    HKEY Key;
    LONG Error;

    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Cryptography", 0,
                          KEY_QUERY_VALUE | KEY_WOW64_64KEY, &Key);
    if (Error != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Error);

    Error = RegQueryValueExW(Key, L"MachineGuid", NULL, &Type, (PBYTE)Buffer, &Size);
    RegCloseKey(Key);

    if (Error != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Error);
    if (Type != REG_SZ || Size < sizeof(WCHAR))
        return NTE_FAIL;

    Buffer[min(Size / sizeof(WCHAR), Chars - 1)] = UNICODE_NULL;
    return ERROR_SUCCESS;
}

static
SECURITY_STATUS
NkpGetMachineGuid(
    _Out_writes_(Chars) PWSTR Buffer,
    _In_ DWORD Chars)
{
    HCRYPTPROV Provider;

    if (NkpReadMachineGuid(Buffer, Chars) == ERROR_SUCCESS)
        return ERROR_SUCCESS;

    /* advapi32 writes the value the first time a CSP context is opened */
    if (CryptAcquireContextW(&Provider, NULL, NULL, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT))
        CryptReleaseContext(Provider, 0);

    return NkpReadMachineGuid(Buffer, Chars);
}

SECURITY_STATUS
NkpBuildFileName(
    _In_ LPCWSTR KeyName,
    _Outptr_ PWSTR *FileName)
{
    BCRYPT_ALG_HANDLE Md5;
    WCHAR Guid[64];
    DWORD Digest[4];
    SECURITY_STATUS Status;
    NTSTATUS NtStatus;
    SIZE_T Bytes;
    PWSTR Lower;
    PWSTR Name;

    Bytes = (wcslen(KeyName) + 1) * sizeof(WCHAR);
    Lower = NkpAlloc(Bytes);
    if (!Lower)
        return NTE_NO_MEMORY;
    memcpy(Lower, KeyName, Bytes);
    _wcslwr(Lower);

    NtStatus = BCryptOpenAlgorithmProvider(&Md5, BCRYPT_MD5_ALGORITHM, NULL, 0);
    if (NT_SUCCESS(NtStatus))
    {
        NtStatus = BCryptHash(Md5, NULL, 0, (PUCHAR)Lower, (ULONG)Bytes, (PUCHAR)Digest, sizeof(Digest));
        BCryptCloseAlgorithmProvider(Md5, 0);
    }
    NkpFree(Lower);
    if (!NT_SUCCESS(NtStatus))
        return NkpMapStatus(NtStatus);

    Status = NkpGetMachineGuid(Guid, ARRAYSIZE(Guid));
    if (Status != ERROR_SUCCESS)
        return NTE_FAIL;

    Bytes = (32 + 1 + wcslen(Guid) + 1) * sizeof(WCHAR);
    Name = NkpAlloc(Bytes);
    if (!Name)
        return NTE_NO_MEMORY;

    StringCbPrintfW(Name, Bytes, L"%08lx%08lx%08lx%08lx_%s", Digest[0], Digest[1], Digest[2], Digest[3], Guid);
    *FileName = Name;
    return ERROR_SUCCESS;
}

/* Full path of the file that holds a key */
static
SECURITY_STATUS
NkpGetKeyPath(
    _In_ LPCWSTR KeyName,
    _In_ BOOLEAN Machine,
    _In_ BOOLEAN Create,
    _Outptr_ PWSTR *Path)
{
    SECURITY_STATUS Status;
    LPCWSTR Relative;
    PWSTR FileName;
    PWSTR Directory;
    PWSTR Root;

    Status = NkpBuildFileName(KeyName, &FileName);
    if (Status != ERROR_SUCCESS)
        return Status;

    Status = NkpGetStoreRoot(Machine, &Root, &Relative);
    if (Status != ERROR_SUCCESS)
    {
        NkpFree(FileName);
        return Status;
    }

    if (Create)
        Status = NkpCreateStoreDirectories(Root, Relative, Machine);

    if (Status == ERROR_SUCCESS)
        Status = NkpConcat(&Directory, Root, L"\\", Relative);

    if (Status == ERROR_SUCCESS)
    {
        Status = NkpConcat(Path, Directory, FileName, NULL);
        NkpFree(Directory);
    }

    NkpFree(Root);
    NkpFree(FileName);
    return Status;
}

/* File image */

static
VOID
NkpFreeImage(
    _Inout_ PNKP_FILE_IMAGE Image)
{
    if (Image->Buffer)
    {
        SecureZeroMemory(Image->Buffer, Image->Size);
        NkpFree(Image->Buffer);
    }
    NkpFree(Image->Name);
    ZeroMemory(Image, sizeof(*Image));
}

static
SECURITY_STATUS
NkpParseImage(
    _Inout_ PNKP_FILE_IMAGE Image)
{
    DWORD *Header = (DWORD *)Image->Buffer;
    DWORD Total;
    DWORD Offset;
    ULONG Index;
    PBYTE Cursor;

    if (Image->Size < NKP_FILE_HEADER_SIZE || Header[0] != NKP_FILE_VERSION || (Header[2] & 1))
        return NTE_KEYSET_ENTRY_BAD;

    /* Every length must fit and the sum must stay inside the file */
    Total = NKP_FILE_HEADER_SIZE;
    for (Index = 2; Index < NKP_FILE_HEADER_DWORDS; Index++)
    {
        if (Index == 3 || Index == 7)
            continue;
        if (Header[Index] >= Image->Size || Total + Header[Index] < Total)
            return NTE_KEYSET_ENTRY_BAD;
        Total += Header[Index];
    }
    if (Total > Image->Size)
        return NTE_KEYSET_ENTRY_BAD;

    Image->Name = NkpAllocZero(Header[2] + sizeof(WCHAR));
    if (!Image->Name)
        return NTE_NO_MEMORY;
    memcpy(Image->Name, Image->Buffer + NKP_FILE_HEADER_SIZE, Header[2]);

    Cursor = Image->Buffer + NKP_FILE_HEADER_SIZE + Header[2];
    for (Index = 0; Index < 2; Index++)
    {
        PNKP_FILE_SLOT Slot = &Image->Slots[Index];

        Offset = 3 + Index * 4;
        Slot->TypeId = Header[Offset];
        Slot->PublicSize = Header[Offset + 1];
        Slot->PrivatePropertiesSize = Header[Offset + 2];
        Slot->PrivateKeySize = Header[Offset + 3];

        Slot->Public = Cursor;
        Cursor += Slot->PublicSize;
        Slot->PrivateProperties = Cursor;
        Cursor += Slot->PrivatePropertiesSize;
        Slot->PrivateKey = Cursor;
        Cursor += Slot->PrivateKeySize;
    }

    return ERROR_SUCCESS;
}

static
SECURITY_STATUS
NkpLoadImage(
    _In_ LPCWSTR Path,
    _Out_ PNKP_FILE_IMAGE Image)
{
    LARGE_INTEGER Size;
    SECURITY_STATUS Status;
    HANDLE File;
    DWORD Read;
    DWORD Error;

    ZeroMemory(Image, sizeof(*Image));

    File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
    {
        Error = GetLastError();
        if (Error == ERROR_FILE_NOT_FOUND || Error == ERROR_PATH_NOT_FOUND)
            return NTE_BAD_KEYSET;
        return HRESULT_FROM_WIN32(Error);
    }

    if (!GetFileSizeEx(File, &Size) || Size.HighPart || Size.LowPart > 0x6400000)
    {
        CloseHandle(File);
        return NTE_KEYSET_ENTRY_BAD;
    }

    Image->Size = Size.LowPart;
    Image->Buffer = NkpAlloc(max(Image->Size, 1));
    if (!Image->Buffer)
    {
        CloseHandle(File);
        return NTE_NO_MEMORY;
    }

    if (!ReadFile(File, Image->Buffer, Image->Size, &Read, NULL) || Read != Image->Size)
    {
        Error = GetLastError();
        CloseHandle(File);
        NkpFreeImage(Image);
        return HRESULT_FROM_WIN32(Error);
    }
    CloseHandle(File);

    Status = NkpParseImage(Image);
    if (Status != ERROR_SUCCESS)
        NkpFreeImage(Image);
    return Status;
}

/* Writes the name and both slots as one new file */
static
SECURITY_STATUS
NkpSaveImage(
    _In_ LPCWSTR Path,
    _In_ LPCWSTR Name,
    _In_ NKP_FILE_SLOT Slots[2])
{
    DWORD Header[NKP_FILE_HEADER_DWORDS];
    DWORD NameSize = (DWORD)(wcslen(Name) * sizeof(WCHAR));
    DWORD Total;
    DWORD Written;
    DWORD Error;
    ULONG Index;
    HANDLE File;
    PBYTE Buffer;
    PBYTE Cursor;

    ZeroMemory(Header, sizeof(Header));
    Header[0] = NKP_FILE_VERSION;
    Header[2] = NameSize;
    Total = NKP_FILE_HEADER_SIZE + NameSize;

    for (Index = 0; Index < 2; Index++)
    {
        Header[3 + Index * 4] = Slots[Index].TypeId;
        Header[4 + Index * 4] = Slots[Index].PublicSize;
        Header[5 + Index * 4] = Slots[Index].PrivatePropertiesSize;
        Header[6 + Index * 4] = Slots[Index].PrivateKeySize;
        Total += Slots[Index].PublicSize + Slots[Index].PrivatePropertiesSize + Slots[Index].PrivateKeySize;
    }

    Buffer = NkpAlloc(Total);
    if (!Buffer)
        return NTE_NO_MEMORY;

    memcpy(Buffer, Header, sizeof(Header));
    Cursor = Buffer + sizeof(Header);
    memcpy(Cursor, Name, NameSize);
    Cursor += NameSize;
    for (Index = 0; Index < 2; Index++)
    {
        memcpy(Cursor, Slots[Index].Public, Slots[Index].PublicSize);
        Cursor += Slots[Index].PublicSize;
        memcpy(Cursor, Slots[Index].PrivateProperties, Slots[Index].PrivatePropertiesSize);
        Cursor += Slots[Index].PrivatePropertiesSize;
        memcpy(Cursor, Slots[Index].PrivateKey, Slots[Index].PrivateKeySize);
        Cursor += Slots[Index].PrivateKeySize;
    }

    File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_SYSTEM, NULL);
    if (File == INVALID_HANDLE_VALUE)
    {
        Error = GetLastError();
        NkpFree(Buffer);
        return HRESULT_FROM_WIN32(Error);
    }

    Error = ERROR_SUCCESS;
    if (!WriteFile(File, Buffer, Total, &Written, NULL) || Written != Total)
        Error = GetLastError();
    CloseHandle(File);
    NkpFree(Buffer);

    return Error == ERROR_SUCCESS ? ERROR_SUCCESS : HRESULT_FROM_WIN32(Error);
}

/* DPAPI */

static
SECURITY_STATUS
NkpProtect(
    _In_ LPCWSTR Description,
    _In_ const char *Entropy,
    _In_ BOOLEAN Machine,
    _In_reads_bytes_(Size) PBYTE Data,
    _In_ DWORD Size,
    _Outptr_result_bytebuffer_(*OutSize) PBYTE *Out,
    _Out_ DWORD *OutSize)
{
    CRYPTPROTECT_PROMPTSTRUCT Prompt;
    DATA_BLOB Input;
    DATA_BLOB Extra;
    DATA_BLOB Output;
    DWORD Delay = 10;
    DWORD Error = ERROR_SUCCESS;
    ULONG Attempt;

    Input.pbData = Data;
    Input.cbData = Size;
    Extra.pbData = (PBYTE)Entropy;
    Extra.cbData = (DWORD)strlen(Entropy) + 1;
    ZeroMemory(&Prompt, sizeof(Prompt));
    Prompt.cbSize = sizeof(Prompt);

    for (Attempt = 0; ; Attempt++)
    {
        if (CryptProtectData(&Input, Description, &Extra, NULL, &Prompt,
                             Machine ? CRYPTPROTECT_LOCAL_MACHINE : CRYPTPROTECT_UI_FORBIDDEN, &Output))
        {
            break;
        }

        Error = GetLastError();
        if (Error == RPC_S_UNKNOWN_IF)
            return HRESULT_FROM_WIN32(ERROR_SERVICE_NOT_ACTIVE);
        if (Error != RPC_S_SERVER_TOO_BUSY || Attempt >= 5)
            return HRESULT_FROM_WIN32(Error);
        Sleep(Delay);
        Delay *= 2;
    }

    *Out = NkpAlloc(Output.cbData);
    if (!*Out)
    {
        LocalFree(Output.pbData);
        return NTE_NO_MEMORY;
    }
    memcpy(*Out, Output.pbData, Output.cbData);
    *OutSize = Output.cbData;
    LocalFree(Output.pbData);
    return ERROR_SUCCESS;
}

static
SECURITY_STATUS
NkpUnprotect(
    _In_ const char *Entropy,
    _In_reads_bytes_(Size) PBYTE Data,
    _In_ DWORD Size,
    _Outptr_result_bytebuffer_(*OutSize) PBYTE *Out,
    _Out_ DWORD *OutSize)
{
    DATA_BLOB Input;
    DATA_BLOB Extra;
    DATA_BLOB Output;

    Input.pbData = Data;
    Input.cbData = Size;
    Extra.pbData = (PBYTE)Entropy;
    Extra.cbData = (DWORD)strlen(Entropy) + 1;

    if (!CryptUnprotectData(&Input, NULL, &Extra, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &Output))
        return HRESULT_FROM_WIN32(GetLastError());

    *Out = NkpAlloc(max(Output.cbData, 1));
    if (!*Out)
    {
        SecureZeroMemory(Output.pbData, Output.cbData);
        LocalFree(Output.pbData);
        return NTE_NO_MEMORY;
    }
    memcpy(*Out, Output.pbData, Output.cbData);
    *OutSize = Output.cbData;
    SecureZeroMemory(Output.pbData, Output.cbData);
    LocalFree(Output.pbData);
    return ERROR_SUCCESS;
}

/* Properties */

static
DWORD
NkpRecordSize(
    _In_ LPCWSTR Name,
    _In_ DWORD ValueSize)
{
    return sizeof(NKP_PROPERTY_RECORD) + (DWORD)(wcslen(Name) * sizeof(WCHAR)) + ValueSize;
}

static
PBYTE
NkpPutRecord(
    _Out_ PBYTE Out,
    _In_ DWORD Id,
    _In_ LPCWSTR Name,
    _In_reads_bytes_(ValueSize) const VOID *Value,
    _In_ DWORD ValueSize)
{
    PNKP_PROPERTY_RECORD Record = (PNKP_PROPERTY_RECORD)Out;
    DWORD NameSize = (DWORD)(wcslen(Name) * sizeof(WCHAR));

    Record->TotalSize = sizeof(*Record) + NameSize + ValueSize;
    Record->Id = Id;
    Record->Reserved = 0;
    Record->NameSize = NameSize;
    Record->ValueSize = ValueSize;
    Out += sizeof(*Record);
    memcpy(Out, Name, NameSize);
    Out += NameSize;
    memcpy(Out, Value, ValueSize);
    return Out + ValueSize;
}

/* Builds the public or the private property list of a key */
static
SECURITY_STATUS
NkpSerializeProperties(
    _In_ PNKP_KEY Key,
    _In_ BOOLEAN Private,
    _Outptr_result_bytebuffer_(*Size) PBYTE *Buffer,
    _Out_ DWORD *Size)
{
    PCNKP_ALGORITHM Exec = NkpExecAlgorithm(Key);
    PNKP_PROPERTY Property;
    PLIST_ENTRY Entry;
    FILETIME Modified;
    NTSTATUS NtStatus;
    ULONG PublicSize = 0;
    DWORD Policy;
    DWORD Total;
    PBYTE Out;
    PBYTE Cursor;

    Policy = Key->ExportPolicy & ~(NCRYPT_ALLOW_ARCHIVING_FLAG | NCRYPT_ALLOW_PLAINTEXT_ARCHIVING_FLAG);

    Total = 0;
    for (Entry = Key->Properties.Flink; Entry != &Key->Properties; Entry = Entry->Flink)
    {
        Property = CONTAINING_RECORD(Entry, NKP_PROPERTY, Link);
        if (Property->Persist && Property->Private == Private)
            Total += NkpRecordSize(Property->Name, Property->Size);
    }

    if (Private)
    {
        Total += NkpRecordSize(NCRYPT_EXPORT_POLICY_PROPERTY, sizeof(DWORD));
        Total += NkpRecordSize(NCRYPT_KEY_USAGE_PROPERTY, sizeof(DWORD));
    }
    else
    {
        NtStatus = BCryptExportKey(Key->Handle, NULL, Exec->PublicBlob, NULL, 0, &PublicSize, 0);
        if (!NT_SUCCESS(NtStatus))
            return NkpMapStatus(NtStatus);
        Total += NkpRecordSize(L"Modified", sizeof(FILETIME)) + sizeof(NKP_PROPERTY_RECORD) + PublicSize;
    }

    Out = NkpAllocZero(max(Total, 1));
    if (!Out)
        return NTE_NO_MEMORY;

    Cursor = Out;
    if (Private)
    {
        Cursor = NkpPutRecord(Cursor, NKP_PROPID_EXPORT_POLICY, NCRYPT_EXPORT_POLICY_PROPERTY, &Policy, sizeof(DWORD));
        Cursor = NkpPutRecord(Cursor, NKP_PROPID_KEY_USAGE, NCRYPT_KEY_USAGE_PROPERTY, &Key->KeyUsage, sizeof(DWORD));
    }
    else
    {
        GetSystemTimeAsFileTime(&Modified);
        Cursor = NkpPutRecord(Cursor, NKP_PROPID_CUSTOM, L"Modified", &Modified, sizeof(Modified));
    }

    for (Entry = Key->Properties.Flink; Entry != &Key->Properties; Entry = Entry->Flink)
    {
        Property = CONTAINING_RECORD(Entry, NKP_PROPERTY, Link);
        if (Property->Persist && Property->Private == Private && wcscmp(Property->Name, L"Modified"))
            Cursor = NkpPutRecord(Cursor, Property->Id, Property->Name, Property->Value, Property->Size);
    }

    if (!Private)
    {
        PNKP_PROPERTY_RECORD Record = (PNKP_PROPERTY_RECORD)Cursor;

        Record->TotalSize = sizeof(*Record) + PublicSize;
        Record->Id = NKP_PROPID_PUBLIC_KEY;
        Record->ValueSize = PublicSize;
        Cursor += sizeof(*Record);
        NtStatus = BCryptExportKey(Key->Handle, NULL, Exec->PublicBlob, Cursor, PublicSize, &PublicSize, 0);
        if (!NT_SUCCESS(NtStatus))
        {
            NkpFree(Out);
            return NkpMapStatus(NtStatus);
        }
        Cursor += PublicSize;
    }

    *Buffer = Out;
    *Size = (DWORD)(Cursor - Out);
    return ERROR_SUCCESS;
}

static
SECURITY_STATUS
NkpDeserializeProperties(
    _Inout_ PNKP_KEY Key,
    _In_reads_bytes_(Size) PBYTE Buffer,
    _In_ DWORD Size,
    _In_ BOOLEAN Private)
{
    PNKP_PROPERTY_RECORD Record;
    WCHAR Name[NKP_MAX_PROPERTY_NAME + 1];
    SECURITY_STATUS Status;
    DWORD Offset = 0;
    PBYTE Value;
    DWORD Data;

    while (Offset + sizeof(*Record) <= Size)
    {
        Record = (PNKP_PROPERTY_RECORD)(Buffer + Offset);
        if (Record->TotalSize < sizeof(*Record) ||
            Record->TotalSize > Size - Offset ||
            Record->NameSize > Record->TotalSize - sizeof(*Record) ||
            Record->ValueSize != Record->TotalSize - sizeof(*Record) - Record->NameSize ||
            (Record->NameSize & 1) ||
            Record->NameSize > NKP_MAX_PROPERTY_NAME * sizeof(WCHAR))
        {
            return NTE_KEYSET_ENTRY_BAD;
        }

        memcpy(Name, Record + 1, Record->NameSize);
        Name[Record->NameSize / sizeof(WCHAR)] = UNICODE_NULL;
        Value = (PBYTE)(Record + 1) + Record->NameSize;
        Offset += Record->TotalSize;

        if (Record->Id == NKP_PROPID_PUBLIC_KEY)
            continue;

        if (Private && Record->Id == NKP_PROPID_EXPORT_POLICY && Record->ValueSize == sizeof(DWORD))
        {
            memcpy(&Data, Value, sizeof(Data));
            Key->ExportPolicy = Data;
            continue;
        }
        if (Private && Record->Id == NKP_PROPID_KEY_USAGE && Record->ValueSize == sizeof(DWORD))
        {
            memcpy(&Data, Value, sizeof(Data));
            Key->KeyUsage = Data;
            continue;
        }
        if (!Name[0])
            continue;

        Status = NkpSetProperty(Key, Record->Id, Name, Value, Record->ValueSize, TRUE, Private);
        if (Status != ERROR_SUCCESS)
            return Status;
    }
    return ERROR_SUCCESS;
}

static
ULONG
NkpSlotIndex(
    _In_ DWORD LegacyKeySpec)
{
    return LegacyKeySpec == AT_SIGNATURE ? 1 : 0;
}

static
VOID
NkpFreeSlot(
    _Inout_ PNKP_FILE_SLOT Slot)
{
    NkpFree(Slot->Public);
    NkpFree(Slot->PrivateProperties);
    if (Slot->PrivateKey)
        SecureZeroMemory(Slot->PrivateKey, Slot->PrivateKeySize);
    NkpFree(Slot->PrivateKey);
    ZeroMemory(Slot, sizeof(*Slot));
}

/* Serializes and protects the key into one slot */
static
SECURITY_STATUS
NkpBuildSlot(
    _In_ PNKP_KEY Key,
    _Out_ PNKP_FILE_SLOT Slot)
{
    SECURITY_STATUS Status;
    PBYTE Plain = NULL;
    DWORD PlainSize = 0;

    ZeroMemory(Slot, sizeof(*Slot));
    Slot->TypeId = Key->Algorithm->TypeId;

    Status = NkpSerializeProperties(Key, FALSE, &Slot->Public, &Slot->PublicSize);
    if (Status != ERROR_SUCCESS)
        return Status;

    Status = NkpSerializeProperties(Key, TRUE, &Plain, &PlainSize);
    if (Status == ERROR_SUCCESS)
    {
        Status = NkpProtect(L"Private Key Properties", NkpPropertyEntropy, Key->Machine, Plain, PlainSize,
                            &Slot->PrivateProperties, &Slot->PrivatePropertiesSize);
        SecureZeroMemory(Plain, PlainSize);
        NkpFree(Plain);
    }

    if (Status == ERROR_SUCCESS)
        Status = NkpExportPrivateForStorage(Key, &Plain, &PlainSize);

    if (Status == ERROR_SUCCESS)
    {
        Status = NkpProtect(L"Private Key", NkpKeyEntropy, Key->Machine, Plain, PlainSize,
                            &Slot->PrivateKey, &Slot->PrivateKeySize);
        SecureZeroMemory(Plain, PlainSize);
        NkpFree(Plain);
    }

    if (Status != ERROR_SUCCESS)
        NkpFreeSlot(Slot);
    return Status;
}

/* Copies a slot of an existing image so it survives a rewrite */
static
SECURITY_STATUS
NkpCopySlot(
    _In_ PNKP_FILE_SLOT Source,
    _Out_ PNKP_FILE_SLOT Target)
{
    ZeroMemory(Target, sizeof(*Target));
    if (!Source->TypeId)
        return ERROR_SUCCESS;

    Target->TypeId = Source->TypeId;
    Target->PublicSize = Source->PublicSize;
    Target->PrivatePropertiesSize = Source->PrivatePropertiesSize;
    Target->PrivateKeySize = Source->PrivateKeySize;
    Target->Public = NkpAlloc(max(Source->PublicSize, 1));
    Target->PrivateProperties = NkpAlloc(max(Source->PrivatePropertiesSize, 1));
    Target->PrivateKey = NkpAlloc(max(Source->PrivateKeySize, 1));
    if (!Target->Public || !Target->PrivateProperties || !Target->PrivateKey)
    {
        NkpFreeSlot(Target);
        return NTE_NO_MEMORY;
    }

    memcpy(Target->Public, Source->Public, Source->PublicSize);
    memcpy(Target->PrivateProperties, Source->PrivateProperties, Source->PrivatePropertiesSize);
    memcpy(Target->PrivateKey, Source->PrivateKey, Source->PrivateKeySize);
    return ERROR_SUCCESS;
}

static
SECURITY_STATUS
NkpApplySddl(
    _In_ LPCWSTR Path,
    _In_ LPCWSTR Sddl,
    _In_ SECURITY_INFORMATION Information)
{
    SECURITY_DESCRIPTOR_CONTROL Control;
    PSECURITY_DESCRIPTOR Sd;
    DWORD Revision;
    DWORD Error = ERROR_SUCCESS;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl, SDDL_REVISION_1, &Sd, NULL))
        return HRESULT_FROM_WIN32(GetLastError());

    if (!GetSecurityDescriptorControl(Sd, &Control, &Revision))
    {
        Error = GetLastError();
        LocalFree(Sd);
        return HRESULT_FROM_WIN32(Error);
    }

    if (Information & DACL_SECURITY_INFORMATION)
    {
        Information |= (Control & SE_DACL_PROTECTED) ? PROTECTED_DACL_SECURITY_INFORMATION :
                                                       UNPROTECTED_DACL_SECURITY_INFORMATION;
    }
    if (Information & SACL_SECURITY_INFORMATION)
    {
        Information |= (Control & SE_SACL_PROTECTED) ? PROTECTED_SACL_SECURITY_INFORMATION :
                                                       UNPROTECTED_SACL_SECURITY_INFORMATION;
    }

    if (!SetFileSecurityW(Path, Information, Sd))
        Error = GetLastError();

    LocalFree(Sd);
    return Error == ERROR_SUCCESS ? ERROR_SUCCESS : HRESULT_FROM_WIN32(Error);
}

SECURITY_STATUS
NkpWriteKey(
    _In_ PNKP_KEY Key)
{
    NKP_FILE_SLOT Slots[2];
    NKP_FILE_IMAGE Image;
    SECURITY_STATUS Status;
    BOOLEAN Existed;
    ULONG Index;
    ULONG Other;
    PWSTR Path;

    if (!Key->Name || !Key->Algorithm || !Key->Handle)
        return NTE_BAD_KEY_STATE;

    Status = NkpGetKeyPath(Key->Name, Key->Machine, TRUE, &Path);
    if (Status != ERROR_SUCCESS)
        return Status;

    Index = NkpSlotIndex(Key->LegacyKeySpec);
    Other = 1 - Index;
    ZeroMemory(Slots, sizeof(Slots));

    EnterCriticalSection(&NkpStoreLock);

    Status = NkpLoadImage(Path, &Image);
    Existed = Status == ERROR_SUCCESS;
    if (Existed)
    {
        Status = NkpCopySlot(&Image.Slots[Other], &Slots[Other]);
        NkpFreeImage(&Image);
    }
    else
    {
        Status = ERROR_SUCCESS;
    }

    if (Status == ERROR_SUCCESS)
        Status = NkpBuildSlot(Key, &Slots[Index]);

    if (Status == ERROR_SUCCESS)
        Status = NkpSaveImage(Path, Key->Name, Slots);

    if (Status == ERROR_SUCCESS && !Existed && Key->Machine)
        Status = NkpApplySddl(Path, NkpMachineFileSddl, DACL_SECURITY_INFORMATION);

    LeaveCriticalSection(&NkpStoreLock);

    NkpFreeSlot(&Slots[0]);
    NkpFreeSlot(&Slots[1]);
    NkpFree(Path);
    return Status;
}

/* Picks the slot an open uses; spec 0 falls back to slot 2 for signature only algorithms */
static
SECURITY_STATUS
NkpSelectSlot(
    _Inout_ PNKP_KEY Key,
    _In_ PNKP_FILE_IMAGE Image,
    _Out_ PNKP_FILE_SLOT *Slot)
{
    DWORD First = Image->Slots[0].TypeId;
    DWORD Second = Image->Slots[1].TypeId;

    if (First >= 0x30004 && First <= 0x3000B && Key->LegacyKeySpec)
        return NTE_INVALID_PARAMETER;

    if (!Key->LegacyKeySpec && !First && (Second == 0x30001 || Second == 0x30003))
        Key->LegacyKeySpec = AT_SIGNATURE;

    *Slot = &Image->Slots[NkpSlotIndex(Key->LegacyKeySpec)];
    if (!(*Slot)->PublicSize || !(*Slot)->PrivateKeySize)
        return NTE_NO_KEY;
    return ERROR_SUCCESS;
}

SECURITY_STATUS
NkpReadKey(
    _Inout_ PNKP_KEY Key)
{
    NKP_FILE_IMAGE Image;
    PNKP_FILE_SLOT Slot;
    SECURITY_STATUS Status;
    PBYTE Plain = NULL;
    DWORD PlainSize = 0;
    PWSTR Path;

    Status = NkpGetKeyPath(Key->Name, Key->Machine, FALSE, &Path);
    if (Status != ERROR_SUCCESS)
        return Status;

    EnterCriticalSection(&NkpStoreLock);
    Status = NkpLoadImage(Path, &Image);
    LeaveCriticalSection(&NkpStoreLock);
    NkpFree(Path);
    if (Status != ERROR_SUCCESS)
        return Status;

    Status = NkpSelectSlot(Key, &Image, &Slot);
    if (Status != ERROR_SUCCESS)
        goto Done;

    /* The stored spelling of the name wins */
    if (wcscmp(Image.Name, Key->Name))
    {
        NkpFree(Key->Name);
        Key->Name = Image.Name;
        Image.Name = NULL;
    }

    Status = NkpDeserializeProperties(Key, Slot->Public, Slot->PublicSize, FALSE);
    if (Status != ERROR_SUCCESS)
        goto Done;

    if (Slot->PrivatePropertiesSize)
    {
        Status = NkpUnprotect(NkpPropertyEntropy, Slot->PrivateProperties, Slot->PrivatePropertiesSize,
                              &Plain, &PlainSize);
        if (Status != ERROR_SUCCESS)
            goto Done;

        Status = NkpDeserializeProperties(Key, Plain, PlainSize, TRUE);
        SecureZeroMemory(Plain, PlainSize);
        NkpFree(Plain);
        if (Status != ERROR_SUCCESS)
            goto Done;
    }

    Status = NkpUnprotect(NkpKeyEntropy, Slot->PrivateKey, Slot->PrivateKeySize, &Plain, &PlainSize);
    if (Status != ERROR_SUCCESS)
        goto Done;

    Status = NkpInitializeKeyFromStore(Key, Slot->TypeId, Plain, PlainSize);
    SecureZeroMemory(Plain, PlainSize);
    NkpFree(Plain);

Done:
    NkpFreeImage(&Image);
    return Status;
}

SECURITY_STATUS
NkpKeyFileExists(
    _In_ PNKP_KEY Key,
    _Out_ PBOOLEAN Exists)
{
    NKP_FILE_IMAGE Image;
    SECURITY_STATUS Status;
    PWSTR Path;

    *Exists = FALSE;

    Status = NkpGetKeyPath(Key->Name, Key->Machine, FALSE, &Path);
    if (Status != ERROR_SUCCESS)
        return Status;

    EnterCriticalSection(&NkpStoreLock);
    Status = NkpLoadImage(Path, &Image);
    LeaveCriticalSection(&NkpStoreLock);
    NkpFree(Path);

    if (Status == NTE_BAD_KEYSET)
        return ERROR_SUCCESS;
    if (Status != ERROR_SUCCESS)
    {
        /* A damaged file is replaced like an existing one */
        *Exists = TRUE;
        return ERROR_SUCCESS;
    }

    *Exists = Image.Slots[NkpSlotIndex(Key->LegacyKeySpec)].TypeId != 0;
    NkpFreeImage(&Image);
    return ERROR_SUCCESS;
}

SECURITY_STATUS
NkpDeleteKeyFile(
    _In_ PNKP_KEY Key)
{
    NKP_FILE_SLOT Slots[2];
    NKP_FILE_IMAGE Image;
    SECURITY_STATUS Status;
    ULONG Other;
    PWSTR Path;

    Status = NkpGetKeyPath(Key->Name, Key->Machine, FALSE, &Path);
    if (Status != ERROR_SUCCESS)
        return Status;

    Other = 1 - NkpSlotIndex(Key->LegacyKeySpec);
    ZeroMemory(Slots, sizeof(Slots));

    EnterCriticalSection(&NkpStoreLock);

    Status = NkpLoadImage(Path, &Image);
    if (Status == ERROR_SUCCESS && Image.Slots[Other].TypeId)
    {
        /* The other key of the container stays */
        Status = NkpCopySlot(&Image.Slots[Other], &Slots[Other]);
        if (Status == ERROR_SUCCESS)
            Status = NkpSaveImage(Path, Image.Name, Slots);
        NkpFreeSlot(&Slots[Other]);
    }
    else if (Status == ERROR_SUCCESS || Status == NTE_KEYSET_ENTRY_BAD)
    {
        Status = ERROR_SUCCESS;
        if (!DeleteFileW(Path))
            Status = HRESULT_FROM_WIN32(GetLastError());
    }

    LeaveCriticalSection(&NkpStoreLock);

    NkpFreeImage(&Image);
    NkpFree(Path);
    return Status;
}

SECURITY_STATUS
NkpGetKeyFileSecurity(
    _In_ PNKP_KEY Key,
    _In_ SECURITY_INFORMATION Information,
    _Out_writes_bytes_to_opt_(OutputSize, *Result) PBYTE Output,
    _In_ DWORD OutputSize,
    _Out_ DWORD *Result)
{
    SECURITY_STATUS Status;
    DWORD Needed = 0;
    PWSTR Path;

    Status = NkpGetKeyPath(Key->Name, Key->Machine, FALSE, &Path);
    if (Status != ERROR_SUCCESS)
        return Status;

    GetFileSecurityW(Path, Information, NULL, 0, &Needed);
    if (!Needed)
    {
        Status = HRESULT_FROM_WIN32(GetLastError());
        NkpFree(Path);
        return Status;
    }

    *Result = Needed;
    if (!Output)
    {
        NkpFree(Path);
        return ERROR_SUCCESS;
    }
    if (OutputSize < Needed)
    {
        NkpFree(Path);
        return NTE_BUFFER_TOO_SMALL;
    }

    if (!GetFileSecurityW(Path, Information, Output, OutputSize, &Needed))
        Status = HRESULT_FROM_WIN32(GetLastError());
    *Result = Needed;

    NkpFree(Path);
    return Status;
}

SECURITY_STATUS
NkpSetKeyFileSecurity(
    _In_ PNKP_KEY Key,
    _In_ LPCWSTR Sddl,
    _In_ SECURITY_INFORMATION Information)
{
    SECURITY_STATUS Status;
    PWSTR Path;

    Status = NkpGetKeyPath(Key->Name, Key->Machine, FALSE, &Path);
    if (Status != ERROR_SUCCESS)
        return Status;

    Status = NkpApplySddl(Path, Sddl, Information);
    NkpFree(Path);
    return Status;
}

/* Enumeration */

static
VOID
NkpTrackEnum(
    _In_ PNKP_ENUM_STATE State,
    _In_ BOOLEAN Add)
{
    PNKP_ENUM_LINK Link;
    PLIST_ENTRY Entry;

    EnterCriticalSection(&NkpStoreLock);
    if (Add)
    {
        Link = NkpAlloc(sizeof(*Link));
        if (Link)
        {
            Link->State = State;
            InsertTailList(&NkpEnumStates, &Link->Link);
        }
    }
    else
    {
        for (Entry = NkpEnumStates.Flink; Entry != &NkpEnumStates; Entry = Entry->Flink)
        {
            Link = CONTAINING_RECORD(Entry, NKP_ENUM_LINK, Link);
            if (Link->State == State)
            {
                RemoveEntryList(&Link->Link);
                NkpFree(Link);
                break;
            }
        }
    }
    LeaveCriticalSection(&NkpStoreLock);
}

BOOLEAN
NkpIsEnumState(
    _In_ PVOID Buffer)
{
    PNKP_ENUM_LINK Link;
    PLIST_ENTRY Entry;
    BOOLEAN Found = FALSE;

    EnterCriticalSection(&NkpStoreLock);
    for (Entry = NkpEnumStates.Flink; Entry != &NkpEnumStates; Entry = Entry->Flink)
    {
        Link = CONTAINING_RECORD(Entry, NKP_ENUM_LINK, Link);
        if ((PVOID)Link->State == Buffer)
        {
            Found = TRUE;
            break;
        }
    }
    LeaveCriticalSection(&NkpStoreLock);
    return Found;
}

/* Builds one NCryptKeyName in a single allocation */
static
SECURITY_STATUS
NkpMakeKeyName(
    _In_ LPCWSTR Name,
    _In_ PCNKP_ALGORITHM Algorithm,
    _In_ DWORD LegacyKeySpec,
    _In_ BOOLEAN Machine,
    _Outptr_ NCryptKeyName **KeyName)
{
    NCryptKeyName *Result;
    SIZE_T NameChars = wcslen(Name) + 1;
    SIZE_T AlgChars = wcslen(Algorithm->Name) + 1;
    PWSTR Strings;

    Result = NkpAlloc(sizeof(*Result) + (NameChars + AlgChars) * sizeof(WCHAR));
    if (!Result)
        return NTE_NO_MEMORY;

    Strings = (PWSTR)(Result + 1);
    memcpy(Strings, Name, NameChars * sizeof(WCHAR));
    Result->pszName = Strings;
    Strings += NameChars;
    memcpy(Strings, Algorithm->Name, AlgChars * sizeof(WCHAR));
    Result->pszAlgid = Strings;
    Result->dwLegacyKeySpec = LegacyKeySpec;
    Result->dwFlags = Machine ? NCRYPT_MACHINE_KEY_FLAG : 0;

    *KeyName = Result;
    return ERROR_SUCCESS;
}

SECURITY_STATUS
NkpEnumNextKey(
    _Inout_ PNKP_ENUM_STATE State,
    _Outptr_ NCryptKeyName **KeyName)
{
    WIN32_FIND_DATAW Data;
    NKP_FILE_IMAGE Image;
    PCNKP_ALGORITHM Algorithm;
    SECURITY_STATUS Status;
    WCHAR Guid[64];
    LPCWSTR Relative;
    PWSTR Pattern;
    PWSTR Path;
    PWSTR Root;
    SIZE_T Length;
    SIZE_T GuidLength;
    ULONG Index;
    BOOL More;

    Status = NkpGetMachineGuid(Guid, ARRAYSIZE(Guid));
    if (Status != ERROR_SUCCESS)
        return NTE_NO_MORE_ITEMS;
    GuidLength = wcslen(Guid);

    if (State->Find == INVALID_HANDLE_VALUE && !State->Directory)
    {
        Status = NkpGetStoreRoot(State->Machine, &Root, &Relative);
        if (Status != ERROR_SUCCESS)
            return Status;
        Status = NkpConcat(&State->Directory, Root, L"\\", Relative);
        NkpFree(Root);
        if (Status != ERROR_SUCCESS)
            return Status;

        Status = NkpConcat(&Pattern, State->Directory, L"*", NULL);
        if (Status != ERROR_SUCCESS)
            return Status;

        State->Find = FindFirstFileW(Pattern, &Data);
        NkpFree(Pattern);
        if (State->Find == INVALID_HANDLE_VALUE)
            return NTE_NO_MORE_ITEMS;

        NkpTrackEnum(State, TRUE);
        More = TRUE;
    }
    else if (State->Find == INVALID_HANDLE_VALUE)
    {
        return NTE_NO_MORE_ITEMS;
    }
    else
    {
        More = FindNextFileW(State->Find, &Data);
    }

    for (; More; More = FindNextFileW(State->Find, &Data))
    {
        if (Data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;

        /* Only files made on this machine: 32 hex digits, '_' and the machine GUID */
        Length = wcslen(Data.cFileName);
        if (Length != 33 + GuidLength || Data.cFileName[32] != L'_' || _wcsicmp(Data.cFileName + 33, Guid))
            continue;

        if (NkpConcat(&Path, State->Directory, Data.cFileName, NULL) != ERROR_SUCCESS)
            return NTE_NO_MEMORY;

        EnterCriticalSection(&NkpStoreLock);
        Status = NkpLoadImage(Path, &Image);
        LeaveCriticalSection(&NkpStoreLock);
        NkpFree(Path);
        if (Status != ERROR_SUCCESS)
            continue;

        Index = Image.Slots[0].TypeId ? 0 : 1;
        Algorithm = NkpFindAlgorithmByType(Image.Slots[Index].TypeId);
        if (!Algorithm || !Image.Name[0])
        {
            NkpFreeImage(&Image);
            continue;
        }

        Status = NkpMakeKeyName(Image.Name, Algorithm, Index ? AT_SIGNATURE : 0, State->Machine, KeyName);
        NkpFreeImage(&Image);
        return Status;
    }

    FindClose(State->Find);
    State->Find = INVALID_HANDLE_VALUE;
    return NTE_NO_MORE_ITEMS;
}

VOID
NkpCloseEnum(
    _In_ PNKP_ENUM_STATE State)
{
    NkpTrackEnum(State, FALSE);
    if (State->Find != INVALID_HANDLE_VALUE)
        FindClose(State->Find);
    NkpFree(State->Directory);
    State->Magic = 0;
    NkpFree(State);
}
