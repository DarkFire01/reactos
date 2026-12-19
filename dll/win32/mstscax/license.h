#pragma once

#include "wire.h"
#include <wincrypt.h>

namespace Rdp
{
bool
CertificateDigest(
    _In_ PCCERT_CONTEXT Certificate,
    _Out_writes_(32) BYTE *Digest);

struct LicenseKeys
{
    BYTE Salt[16];
    BYTE Encryption[16];

    bool
    Derive(
        _In_reads_(48) const BYTE *Secret,
        _In_reads_(32) const BYTE *Client,
        _In_reads_(32) const BYTE *Server);

    bool
    Transform(
        _Inout_updates_bytes_(Size) BYTE *Data,
        _In_ ULONG Size);

    bool
    Sign(
        _In_reads_bytes_(Size) const BYTE *Data,
        _In_ ULONG Size,
        _Out_writes_(16) BYTE *Digest);
};

struct LicenseReply
{
    BYTE Data[16384];
    ULONG Size;
};

class LicenseClient
{
    enum Phase
    {
        Initial,
        Requested,
        Presented,
        Challenged,
        Completed
    };

    Phase Current = Initial;
    ULONG Retries = 0;
    BYTE Version = 0;
    BYTE Hardware[20] = {};
    BYTE ServerId[32] = {};
    BYTE Product[32] = {};
    BYTE Scopes[32][32] = {};
    ULONG ScopeCount = 0;
    LicenseKeys Keys = {};
    BYTE Scratch[16384] = {};

    HRESULT
    Request(
        _In_ Connection &State,
        _In_ PCWSTR Server,
        _In_opt_ PCWSTR User,
        _In_opt_ PCCERT_CONTEXT Peer);

    HRESULT
    Challenge(
        _In_ Connection &State);

    HRESULT
    Accept(
        _Inout_ Connection &State);

    HRESULT
    Unseal(
        _In_ const Connection &State,
        _In_ ULONG Offset,
        _Out_ ULONG *Size);

public:
    LicenseReply Reply = {};
    bool Send = false;

    ~LicenseClient();

    void Clear();

    HRESULT
    Process(
        _Inout_ Connection &State,
        _In_ PCWSTR Server,
        _In_opt_ PCWSTR User,
        _In_opt_ PCCERT_CONTEXT Peer);
};
}
