#include "license.h"
#include <bcrypt.h>
#include <strsafe.h>

namespace Rdp
{
struct Field
{
    const BYTE *Data;
    ULONG Size;
};

static bool
Hash(
    _In_ PCWSTR Algorithm,
    _In_reads_(Count) const Field *Parts,
    _In_ ULONG Count,
    _Out_writes_(Length) BYTE *Result,
    _In_ ULONG Length)
{
    BCRYPT_ALG_HANDLE Provider;
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&Provider, Algorithm, NULL, 0)))
        return false;
    BCRYPT_HASH_HANDLE Handle;
    NTSTATUS Status = BCryptCreateHash(Provider, &Handle, NULL, 0, NULL, 0, 0);
    if (BCRYPT_SUCCESS(Status))
    {
        for (ULONG Index = 0; Index < Count && BCRYPT_SUCCESS(Status); ++Index)
        {
            Status = BCryptHashData(Handle, (PUCHAR)Parts[Index].Data, Parts[Index].Size, 0);
        }
        if (BCRYPT_SUCCESS(Status))
            Status = BCryptFinishHash(Handle, Result, Length, 0);
        BCryptDestroyHash(Handle);
    }
    BCryptCloseAlgorithmProvider(Provider, 0);
    return BCRYPT_SUCCESS(Status);
}

bool
CertificateDigest(
    _In_ PCCERT_CONTEXT Certificate,
    _Out_writes_(32) BYTE *Digest)
{
    Field Encoded = {Certificate->pbCertEncoded, Certificate->cbCertEncoded};
    return Encoded.Size && Hash(BCRYPT_SHA256_ALGORITHM, &Encoded, 1, Digest, 32);
}

static bool
ExpandSecret(
    _In_reads_(48) const BYTE *Secret,
    _In_reads_(32) const BYTE *First,
    _In_reads_(32) const BYTE *Second,
    _Out_writes_(48) BYTE *Result)
{
    BYTE Label[3];
    BYTE Digest[20];
    bool Success = true;
    for (ULONG Index = 0; Index < 3 && Success; ++Index)
    {
        FillMemory(Label, sizeof(Label), 'A' + Index);
        Field Inner[] = {{Label, Index + 1}, {Secret, 48}, {First, 32}, {Second, 32}};
        Field Outer[] = {{Secret, 48}, {Digest, sizeof(Digest)}};
        Success = Hash(BCRYPT_SHA1_ALGORITHM, Inner, ARRAYSIZE(Inner), Digest, sizeof(Digest)) &&
                  Hash(BCRYPT_MD5_ALGORITHM, Outer, ARRAYSIZE(Outer), Result + Index * 16, 16);
    }
    SecureZeroMemory(Digest, sizeof(Digest));
    return Success;
}

bool
LicenseKeys::Derive(
    _In_reads_(48) const BYTE *Secret,
    _In_reads_(32) const BYTE *Client,
    _In_reads_(32) const BYTE *Server)
{
    BYTE Master[48], Session[48];
    Field Final[] = {{Session + 16, 16}, {Client, 32}, {Server, 32}};
    bool Success = ExpandSecret(Secret, Client, Server, Master) &&
                   ExpandSecret(Master, Server, Client, Session) &&
                   Hash(BCRYPT_MD5_ALGORITHM, Final, ARRAYSIZE(Final), Encryption, sizeof(Encryption));
    if (Success)
        CopyMemory(Salt, Session, sizeof(Salt));
    SecureZeroMemory(Master, sizeof(Master));
    SecureZeroMemory(Session, sizeof(Session));
    return Success;
}

bool
LicenseKeys::Sign(
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size,
    _Out_writes_(16) BYTE *Digest)
{
    BYTE Pad[48], Inner[20];
    Field First[] = {{Salt, 16}, {Pad, 40}, {(const BYTE *)&Size, 4}, {Data, Size}};
    Field Second[] = {{Salt, 16}, {Pad, 48}, {Inner, 20}};
    FillMemory(Pad, sizeof(Pad), 0x36);
    if (!Hash(BCRYPT_SHA1_ALGORITHM, First, ARRAYSIZE(First), Inner, sizeof(Inner)))
        return false;
    FillMemory(Pad, sizeof(Pad), 0x5c);
    return Hash(BCRYPT_MD5_ALGORITHM, Second, ARRAYSIZE(Second), Digest, 16);
}

bool
LicenseKeys::Transform(
    _Inout_updates_bytes_(Size) BYTE *Data,
    _In_ ULONG Size)
{
    HCRYPTPROV Provider;
    if (!CryptAcquireContextW(&Provider, NULL, MS_ENHANCED_PROV_W, PROV_RSA_FULL,
                              CRYPT_VERIFYCONTEXT | CRYPT_SILENT))
    {
        return false;
    }
    struct
    {
        BLOBHEADER Header;
        DWORD Length;
        BYTE Bytes[16];
    } Blob = {{PLAINTEXTKEYBLOB, CUR_BLOB_VERSION, 0, CALG_RC4}, sizeof(Encryption)};
    CopyMemory(Blob.Bytes, Encryption, sizeof(Encryption));
    HCRYPTKEY Key;
    bool Success = CryptImportKey(Provider, (BYTE *)&Blob, sizeof(Blob), 0, 0, &Key) != FALSE;
    SecureZeroMemory(&Blob, sizeof(Blob));
    if (Success)
    {
        DWORD Length = Size;
        Success = CryptEncrypt(Key, 0, TRUE, 0, Data, &Length, Size) && Length == Size;
        CryptDestroyKey(Key);
    }
    CryptReleaseContext(Provider, 0);
    return Success;
}

class Reader
{
    const BYTE *Bytes;
    ULONG Left;

public:
    Reader(
        _In_reads_bytes_(Size) const BYTE *Data,
        _In_ ULONG Size) : Bytes(Data), Left(Size)
    {
    }

    bool Empty() const
    {
        return !Left;
    }

    bool
    Take(
        _In_ ULONG Size,
        _Out_ Field &Part)
    {
        if (Size > Left)
            return false;
        Part.Data = Bytes;
        Part.Size = Size;
        Bytes += Size;
        Left -= Size;
        return true;
    }

    bool
    Number(
        _Out_ ULONG &Value)
    {
        Field Part;
        if (!Take(4, Part))
            return false;
        CopyMemory(&Value, Part.Data, 4);
        return true;
    }

    bool
    Sized(
        _Out_ Field &Part)
    {
        ULONG Size;
        return Number(Size) && Size && Take(Size, Part);
    }

    bool
    Text(
        _Out_ Field &Part)
    {
        return Sized(Part) && !(Part.Size & 1) &&
               !Part.Data[Part.Size - 1] && !Part.Data[Part.Size - 2];
    }

    bool
    Blob(
        _In_ USHORT Type,
        _Out_ Field &Part)
    {
        ULONG Header;
        if (!Number(Header) || (Type && LOWORD(Header) != Type))
            return false;
        return Take(HIWORD(Header), Part);
    }
};

class LicensePacket
{
    LicenseReply &Buffer;
    bool Valid = true;

public:
    LicensePacket(
        _Out_ LicenseReply &Output,
        _In_ const Connection &State,
        _In_ BYTE Type,
        _In_ BYTE Version) : Buffer(Output)
    {
        BYTE Header[] = {3, 0, 0, 0, 2, 0xf0, 0x80, 0x64, HIBYTE(State.User), LOBYTE(State.User),
                         HIBYTE(State.Global), LOBYTE(State.Global), 0x70, 0, 0, 0x80, 0, 0, 0,
                         Type, (BYTE)(Version | 0x80), 0, 0};
        CopyMemory(Buffer.Data, Header, sizeof(Header));
        Buffer.Size = sizeof(Header);
    }

    void
    Bytes(
        _In_reads_bytes_(Length) const void *Data,
        _In_ ULONG Length)
    {
        if (!Valid || Length > sizeof(Buffer.Data) - Buffer.Size)
        {
            Valid = false;
            return;
        }
        CopyMemory(Buffer.Data + Buffer.Size, Data, Length);
        Buffer.Size += Length;
    }

    void
    Number(
        _In_ ULONG Value)
    {
        Bytes(&Value, 4);
    }

    void
    Blob(
        _In_ ULONG Type,
        _In_reads_bytes_(Length) const BYTE *Value,
        _In_ ULONG Length)
    {
        Number(Type | (Length << 16));
        Bytes(Value, Length);
    }

    bool Finish()
    {
        if (!Valid)
            return false;
        ULONG Size = Buffer.Size;
        Buffer.Data[2] = HIBYTE(Size);
        Buffer.Data[3] = LOBYTE(Size);
        Buffer.Data[13] = 0x80 | HIBYTE(Size - 15);
        Buffer.Data[14] = LOBYTE(Size - 15);
        Buffer.Data[21] = LOBYTE(Size - 19);
        Buffer.Data[22] = HIBYTE(Size - 19);
        return true;
    }
};

static bool
ValidateLeaf(
    _In_ PCCERT_CONTEXT Leaf,
    _In_ HCERTSTORE ChainStore)
{
    CERT_CHAIN_PARA Options = {};
    Options.cbSize = sizeof(Options);
    PCCERT_CHAIN_CONTEXT Chain;
    if (!CertGetCertificateChain(NULL, Leaf, NULL, ChainStore, &Options,
                                 CERT_CHAIN_CACHE_ONLY_URL_RETRIEVAL, NULL, &Chain))
    {
        return false;
    }
    bool Trusted = Chain->TrustStatus.dwErrorStatus == CERT_TRUST_NO_ERROR;
    CertFreeCertificateChain(Chain);
    return Trusted;
}

static bool
ServerKey(
    _In_ const Field &Certificate,
    _In_opt_ PCCERT_CONTEXT Peer,
    _Out_ BCRYPT_KEY_HANDLE *Key)
{
    if (!Certificate.Size)
    {
        return Peer && CryptImportPublicKeyInfoEx2(X509_ASN_ENCODING,
                       &Peer->pCertInfo->SubjectPublicKeyInfo, 0, NULL, Key);
    }
    Reader Chain(Certificate.Data, Certificate.Size);
    ULONG Type, Count;
    if (!Chain.Number(Type) || (Type & 0x7fffffff) != 2 || !Chain.Number(Count) ||
        !Count || Count > 64)
    {
        return false;
    }

    HCERTSTORE Store = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, NULL);
    if (!Store)
        return false;
    PCCERT_CONTEXT Leaf = NULL;
    bool Success = false;
    for (ULONG Index = 0; Index < Count; ++Index)
    {
        Field Der;
        if (!Chain.Sized(Der) ||
            !CertAddEncodedCertificateToStore(Store, X509_ASN_ENCODING, Der.Data, Der.Size,
                                               CERT_STORE_ADD_ALWAYS, Index + 1 == Count ? &Leaf : NULL))
        {
            break;
        }
    }
    if (Leaf)
    {
        Field Padding;
        if ((Chain.Empty() || (Chain.Take(8 + 4 * Count, Padding) && Chain.Empty())) &&
            ValidateLeaf(Leaf, Store))
        {
            Success = CryptImportPublicKeyInfoEx2(X509_ASN_ENCODING,
                         &Leaf->pCertInfo->SubjectPublicKeyInfo, 0, NULL, Key) != FALSE;
        }
        CertFreeCertificateContext(Leaf);
    }
    CertCloseStore(Store, 0);
    return Success;
}

static bool
WrapSecret(
    _In_ BCRYPT_KEY_HANDLE Key,
    _In_reads_(48) const BYTE *Secret,
    _Out_writes_(1032) BYTE *Output,
    _Out_ ULONG *Length)
{
    ULONG Bits, Returned;
    if (!BCRYPT_SUCCESS(BCryptGetProperty(Key, BCRYPT_KEY_LENGTH, (PUCHAR)&Bits,
                                         sizeof(Bits), &Returned, 0)) ||
        Bits < 512 || Bits > 8192 || Bits % 8)
    {
        return false;
    }
    ULONG Size = Bits / 8;
    BYTE Input[1024] = {}, Cipher[1024];
    for (ULONG Index = 0; Index < 48; ++Index)
        Input[Size - 1 - Index] = Secret[Index];
    NTSTATUS Status = BCryptEncrypt(Key, Input, Size, NULL, NULL, 0,
                                    Cipher, Size, &Returned, BCRYPT_PAD_NONE);
    SecureZeroMemory(Input, sizeof(Input));
    if (!BCRYPT_SUCCESS(Status) || Returned != Size)
        return false;
    for (ULONG Index = 0; Index < Size; ++Index)
        Output[Index] = Cipher[Size - Index - 1];
    ZeroMemory(Output + Size, 8);
    *Length = Size + 8;
    return true;
}

static bool
ProductKey(
    _In_ const Field &Version,
    _In_ const Field &Company,
    _In_ const Field &Product,
    _Out_writes_(32) BYTE *Digest)
{
    Field Fields[] = {Version, Company, Product};
    return Hash(BCRYPT_SHA256_ALGORITHM, Fields, ARRAYSIZE(Fields), Digest, 32);
}

static bool
ScopeKey(
    _In_reads_(32) const BYTE *ServerId,
    _In_reads_(32) const BYTE *Product,
    _In_ const Field &Scope,
    _Out_writes_(32) BYTE *Digest)
{
    Field Fields[] = {{ServerId, 32}, {Product, 32}, Scope};
    return Scope.Size && !Scope.Data[Scope.Size - 1] &&
           Hash(BCRYPT_SHA256_ALGORITHM, Fields, ARRAYSIZE(Fields), Digest, 32);
}

static const WCHAR StorePath[] = L"Software\\ReactOS\\Terminal Server Client\\Licenses";

static void
ValueName(
    _In_reads_(32) const BYTE *Index,
    _Out_writes_(65) PWSTR Name)
{
    static const WCHAR Hex[] = L"0123456789ABCDEF";
    for (ULONG Byte = 0; Byte < 32; ++Byte)
    {
        Name[2 * Byte] = Hex[Index[Byte] >> 4];
        Name[2 * Byte + 1] = Hex[Index[Byte] & 15];
    }
    Name[64] = 0;
}

static ULONG
LoadLicense(
    _In_reads_(32) const BYTE *Index,
    _Out_writes_bytes_(Capacity) BYTE *Data,
    _In_ ULONG Capacity)
{
    HKEY Key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, StorePath, 0, KEY_QUERY_VALUE, &Key))
        return 0;
    WCHAR Name[65];
    ValueName(Index, Name);
    ULONG Size = 0;
    DWORD Type, Length = 0;
    if (!RegQueryValueExW(Key, Name, NULL, &Type, NULL, &Length) &&
        Type == REG_BINARY && Length && Length <= 65536)
    {
        DATA_BLOB Blob = {Length, (BYTE *)HeapAlloc(GetProcessHeap(), 0, Length)};
        if (Blob.pbData)
        {
            DATA_BLOB Plain = {}, Entropy = {32, (BYTE *)Index};
            if (!RegQueryValueExW(Key, Name, NULL, &Type, Blob.pbData, &Blob.cbData) &&
                Type == REG_BINARY && CryptUnprotectData(&Blob, NULL, &Entropy, NULL,
                                                        NULL, CRYPTPROTECT_UI_FORBIDDEN, &Plain))
            {
                if (Plain.cbData <= Capacity)
                {
                    Size = Plain.cbData;
                    CopyMemory(Data, Plain.pbData, Size);
                }
                SecureZeroMemory(Plain.pbData, Plain.cbData);
                LocalFree(Plain.pbData);
            }
            HeapFree(GetProcessHeap(), 0, Blob.pbData);
        }
    }
    RegCloseKey(Key);
    return Size;
}

static bool
SaveLicense(
    _In_reads_(32) const BYTE *Index,
    _In_ const Field &License)
{
    DATA_BLOB Blob = {License.Size, (BYTE *)License.Data};
    DATA_BLOB Protected = {}, Entropy = {32, (BYTE *)Index};
    if (!CryptProtectData(&Blob, NULL, &Entropy, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &Protected))
        return false;
    WCHAR Name[65];
    ValueName(Index, Name);
    HKEY Key;
    LONG Error = RegCreateKeyExW(HKEY_CURRENT_USER, StorePath, 0, NULL, 0, KEY_SET_VALUE,
                                  NULL, &Key, NULL);
    if (!Error)
    {
        Error = RegSetValueExW(Key, Name, 0, REG_BINARY, Protected.pbData, Protected.cbData);
        RegCloseKey(Key);
    }
    LocalFree(Protected.pbData);
    return !Error;
}

static bool
DeviceId(
    _In_z_ PCSTR Name,
    _Out_writes_(20) BYTE *Hardware)
{
    HKEY Key;
    WCHAR Machine[64] = {};
    DWORD Type, Size = sizeof(Machine);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Cryptography", 0,
                      KEY_QUERY_VALUE | KEY_WOW64_64KEY, &Key) == ERROR_SUCCESS)
    {
        if (RegQueryValueExW(Key, L"MachineGuid", NULL, &Type, (BYTE *)Machine, &Size) ||
            Type != REG_SZ)
        {
            Size = 0;
        }
        RegCloseKey(Key);
    }
    else
    {
        Size = 0;
    }
    ULONG Platform = 0x08010000;
    CopyMemory(Hardware, &Platform, 4);
    Field Identity = Size ? Field{(const BYTE *)Machine, Size} :
                            Field{(const BYTE *)Name, (ULONG)lstrlenA(Name)};
    return Hash(BCRYPT_MD5_ALGORITHM, &Identity, 1, Hardware + 4, 16);
}

HRESULT
LicenseClient::Request(
    _In_ Connection &State,
    _In_ PCWSTR Server,
    _In_opt_ PCWSTR User,
    _In_opt_ PCCERT_CONTEXT Peer)
{
    Reader Body(State.LicenseData + 4, State.LicenseSize - 4);
    Field Random, ProductVersion, Company, Id, Algorithms, Chain;
    if (!Body.Take(32, Random) || !Body.Take(4, ProductVersion) || !Body.Text(Company) ||
        !Body.Text(Id) || !Body.Blob(13, Algorithms) || Algorithms.Size != 4 ||
        !Body.Blob(3, Chain) || !Body.Number(ScopeCount) || !ScopeCount ||
        ScopeCount > ARRAYSIZE(Scopes))
    {
        return SEC_E_INVALID_TOKEN;
    }
    ULONG Algorithm;
    CopyMemory(&Algorithm, Algorithms.Data, 4);
    if (Algorithm != 1)
        return SEC_E_ALGORITHM_MISMATCH;
    Field Host = {(const BYTE *)Server, (ULONG)(wcslen(Server) * sizeof(*Server))};
    if (!Hash(BCRYPT_SHA256_ALGORITHM, &Host, 1, ServerId, sizeof(ServerId)) ||
        !ProductKey(ProductVersion, Company, Id, Product))
        return E_FAIL;
    for (ULONG Index = 0; Index < ScopeCount; ++Index)
    {
        Field Scope;
        if (!Body.Blob(14, Scope) || !ScopeKey(ServerId, Product, Scope, Scopes[Index]))
            return SEC_E_INVALID_TOKEN;
    }
    if (!Body.Empty())
        return SEC_E_INVALID_TOKEN;

    BCRYPT_KEY_HANDLE Key = NULL;
    if (!ServerKey(Chain, Peer, &Key))
    {
        LicensePacket Error(Reply, State, 0xff, Version);
        Error.Number(1);
        Error.Number(1);
        Error.Number(4);
        Send = Error.Finish();
        return SEC_E_UNTRUSTED_ROOT;
    }

    BYTE Secret[48], Client[32], Wrapped[1032];
    ULONG WrappedSize;
    bool Ready = BCRYPT_SUCCESS(BCryptGenRandom(NULL, Secret, sizeof(Secret), BCRYPT_USE_SYSTEM_PREFERRED_RNG)) &&
                 BCRYPT_SUCCESS(BCryptGenRandom(NULL, Client, sizeof(Client), BCRYPT_USE_SYSTEM_PREFERRED_RNG)) &&
                 Keys.Derive(Secret, Client, Random.Data) &&
                 WrapSecret(Key, Secret, Wrapped, &WrappedSize);
    SecureZeroMemory(Secret, sizeof(Secret));
    BCryptDestroyKey(Key);
    if (!Ready)
        return SEC_E_INTERNAL_ERROR;

    CHAR Computer[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD Characters = ARRAYSIZE(Computer);
    if (!GetComputerNameA(Computer, &Characters) || !DeviceId(Computer, Hardware))
        return E_FAIL;

    ULONG Cached = 0;
    for (ULONG Index = 0; !Cached && Index < ScopeCount; ++Index)
        Cached = LoadLicense(Scopes[Index], Scratch, sizeof(Scratch) - 128 - WrappedSize);

    LicensePacket Output(Reply, State, Cached ? 0x12 : 0x13, Version);
    Output.Number(1);
    Output.Bytes(Hardware, 4);
    Output.Bytes(Client, sizeof(Client));
    Output.Blob(2, Wrapped, WrappedSize);
    if (Cached)
    {
        BYTE Signature[16], Device[20];
        CopyMemory(Device, Hardware, sizeof(Device));
        if (!Keys.Sign(Device, sizeof(Device), Signature) || !Keys.Transform(Device, sizeof(Device)))
            return SEC_E_INTERNAL_ERROR;
        Output.Blob(1, Scratch, Cached);
        Output.Blob(9, Device, sizeof(Device));
        Output.Bytes(Signature, sizeof(Signature));
        Current = Presented;
    }
    else
    {
        CHAR Account[1024];
        int Length;
        if (User && *User)
        {
            Length = WideCharToMultiByte(CP_ACP, 0, User, -1, Account, sizeof(Account), NULL, NULL);
        }
        else
        {
            DWORD Count = sizeof(Account);
            Length = GetUserNameA(Account, &Count) ? (int)Count : 0;
        }
        if (Length <= 0)
            return E_INVALIDARG;
        Output.Blob(15, (BYTE *)Account, Length);
        Output.Blob(16, (BYTE *)Computer, Characters + 1);
        Current = Requested;
    }

    Send = Output.Finish();
    return Send ? S_OK : SEC_E_BUFFER_TOO_SMALL;
}

HRESULT
LicenseClient::Unseal(
    _In_ const Connection &State,
    _In_ ULONG Offset,
    _Out_ ULONG *Size)
{
    if (State.LicenseSize < Offset)
        return SEC_E_INVALID_TOKEN;
    Reader Body(State.LicenseData + Offset, State.LicenseSize - Offset);
    Field Encrypted, Mac;
    if (!Body.Blob(0, Encrypted) || !Encrypted.Size || Encrypted.Size > sizeof(Scratch) ||
        !Body.Take(16, Mac) || !Body.Empty())
    {
        return SEC_E_INVALID_TOKEN;
    }

    CopyMemory(Scratch, Encrypted.Data, Encrypted.Size);
    BYTE Expected[16];
    if (!Keys.Transform(Scratch, Encrypted.Size) || !Keys.Sign(Scratch, Encrypted.Size, Expected))
        return SEC_E_INTERNAL_ERROR;
    ULONG Difference = 0;
    for (ULONG Index = 0; Index < sizeof(Expected); ++Index)
        Difference |= Expected[Index] ^ Mac.Data[Index];
    if (Difference)
        return SEC_E_MESSAGE_ALTERED;
    *Size = Encrypted.Size;
    return S_OK;
}

HRESULT
LicenseClient::Challenge(
    _In_ Connection &State)
{
    ULONG Length;
    HRESULT Status = Unseal(State, 8, &Length);
    if (FAILED(Status))
        return Status;
    if (Length > sizeof(Scratch) - 64)
        return SEC_E_BUFFER_TOO_SMALL;

    USHORT Header[] = {0x100, 0x100, 3, (USHORT)Length};
    MoveMemory(Scratch + sizeof(Header), Scratch, Length);
    CopyMemory(Scratch, Header, sizeof(Header));
    Length += sizeof(Header);
    BYTE *Device = Scratch + Length;
    CopyMemory(Device, Hardware, sizeof(Hardware));
    BYTE Signature[16];
    if (!Keys.Sign(Scratch, Length + sizeof(Hardware), Signature) ||
        !Keys.Transform(Scratch, Length) || !Keys.Transform(Device, sizeof(Hardware)))
    {
        return SEC_E_INTERNAL_ERROR;
    }
    LicensePacket Output(Reply, State, 0x15, Version);
    Output.Blob(9, Scratch, Length);
    Output.Blob(9, Device, sizeof(Hardware));
    Output.Bytes(Signature, sizeof(Signature));
    Current = Challenged;
    Send = Output.Finish();
    return Send ? S_OK : SEC_E_BUFFER_TOO_SMALL;
}

HRESULT
LicenseClient::Accept(
    _Inout_ Connection &State)
{
    ULONG Length;
    HRESULT Status = Unseal(State, 4, &Length);
    if (FAILED(Status))
        return Status;

    Reader Body(Scratch, Length);
    Field ProductVersion, Scope, Company, Id, License;
    if (!Body.Take(4, ProductVersion) || !Body.Sized(Scope) || !Body.Text(Company) ||
        !Body.Text(Id) || !Body.Sized(License) || !Body.Empty())
    {
        return SEC_E_INVALID_TOKEN;
    }
    BYTE Digest[32], Index[32];
    if (!ProductKey(ProductVersion, Company, Id, Digest) || memcmp(Product, Digest, sizeof(Product)) ||
        !ScopeKey(ServerId, Product, Scope, Index))
    {
        return SEC_E_INVALID_TOKEN;
    }
    for (ULONG Entry = 0; Entry < ScopeCount; ++Entry)
    {
        if (memcmp(Index, Scopes[Entry], sizeof(Index)))
            continue;
        if (!SaveLicense(Index, License))
            OutputDebugStringW(L"mstscax: license cache write failed\n");
        State.Next = DemandActive;
        Clear();
        Current = Completed;
        return S_OK;
    }
    return SEC_E_INVALID_TOKEN;
}

void LicenseClient::Clear()
{
    SecureZeroMemory(&Keys, sizeof(Keys));
    SecureZeroMemory(Scratch, sizeof(Scratch));
    SecureZeroMemory(Hardware, sizeof(Hardware));
    SecureZeroMemory(&Reply, sizeof(Reply));
    Send = false;
    Current = Initial;
}

LicenseClient::~LicenseClient()
{
    Clear();
}

HRESULT
LicenseClient::Process(
    _Inout_ Connection &State,
    _In_ PCWSTR Server,
    _In_opt_ PCWSTR User,
    _In_opt_ PCCERT_CONTEXT Peer)
{
    Send = false;
    if (!State.LicenseData || State.LicenseSize < 4 || Current == Completed)
        return SEC_E_INVALID_TOKEN;
    const BYTE *Data = State.LicenseData;
    BYTE Protocol = Data[1] & 15;
    if (Current != Initial && Protocol != Version)
        return SEC_E_INVALID_TOKEN;
    Version = Protocol;
    switch (Data[0])
    {
        case 1:
            if (Current == Initial)
                return Request(State, Server, User, Peer);
            break;

        case 2:
            if (Current == Requested || Current == Presented)
                return Challenge(State);
            break;

        case 3:
        case 4:
            if (Current == Requested || Current == Presented || Current == Challenged)
                return Accept(State);
            break;

        case 0xff:
            if (State.LicenseSize >= 16 && ++Retries <= 3)
            {
                ULONG Transition;
                CopyMemory(&Transition, Data + 8, sizeof(Transition));
                if (Transition == 3)
                {
                    Clear();
                    return S_OK;
                }
                if (Transition == 4 && Reply.Size)
                {
                    Send = true;
                    return S_OK;
                }
            }
            break;
    }
    return SEC_E_INVALID_TOKEN;
}
}
