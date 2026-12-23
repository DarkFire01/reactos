/*
 * PROJECT:     ReactOS AppModel Deployment
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Package names, package SIDs and hashing
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.hpp"
#include <bcrypt.h>

/* kernel.appcore export without a public declaration */
extern "C"
LONG
WINAPI
PackageSidFromFamilyName(
    _In_ PCWSTR packageFamilyName,
    _Outptr_ PSID *packageSid);

HRESULT
AxDeriveNames(
    _Inout_ AxManifest &Manifest)
{
    WCHAR Buffer[PACKAGE_FULL_NAME_MAX_LENGTH + 1];
    PACKAGE_ID Id = {};
    UINT32 Length;
    LONG Status;

    Id.processorArchitecture = Manifest.Architecture;
    Id.version.Version = Manifest.Version;
    Id.name = (PWSTR)Manifest.Name.c_str();
    Id.publisher = (PWSTR)Manifest.Publisher.c_str();
    Id.resourceId = Manifest.ResourceId.empty() ? nullptr : (PWSTR)Manifest.ResourceId.c_str();

    Length = RTL_NUMBER_OF(Buffer);
    Status = PackageFullNameFromId(&Id, &Length, Buffer);
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);
    Manifest.FullName = Buffer;

    Length = RTL_NUMBER_OF(Buffer);
    Status = PackageFamilyNameFromId(&Id, &Length, Buffer);
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);
    Manifest.FamilyName = Buffer;
    return S_OK;
}

HRESULT
AxPackageSid(
    _In_ const std::wstring &FamilyName,
    _Out_ std::vector<BYTE> &Sid)
{
    PSID Derived;
    LONG Status;

    Sid.clear();
    Status = PackageSidFromFamilyName(FamilyName.c_str(), &Derived);
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);
    Sid.assign((PBYTE)Derived, (PBYTE)Derived + GetLengthSid(Derived));
    FreeSid(Derived);
    return S_OK;
}

VOID
AxCapabilitySid(
    _In_ PSID PackageSid,
    _Out_ std::vector<BYTE> &Sid)
{
    Sid.assign((PBYTE)PackageSid, (PBYTE)PackageSid + GetLengthSid(PackageSid));
    *GetSidSubAuthority((PSID)Sid.data(), 0) = SECURITY_CAPABILITY_BASE_RID;
}

std::wstring
AxSidString(
    _In_ PSID Sid)
{
    std::wstring Text;
    PWSTR Converted;

    if (ConvertSidToStringSidW(Sid, &Converted))
    {
        Text = Converted;
        LocalFree(Converted);
    }
    return Text;
}

HRESULT
AxSha256(
    _In_ const std::vector<std::pair<const VOID *, ULONG>> &Parts,
    _Out_writes_bytes_(32) PUCHAR Digest)
{
    BCRYPT_ALG_HANDLE Provider;
    BCRYPT_HASH_HANDLE Hash;
    NTSTATUS Status;

    Status = BCryptOpenAlgorithmProvider(&Provider, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
    if (!BCRYPT_SUCCESS(Status))
        return HRESULT_FROM_NT(Status);

    Status = BCryptCreateHash(Provider, &Hash, nullptr, 0, nullptr, 0, 0);
    if (BCRYPT_SUCCESS(Status))
    {
        for (const auto &Part : Parts)
        {
            if (!BCRYPT_SUCCESS(Status))
                break;
            if (Part.second)
                Status = BCryptHashData(Hash, (PUCHAR)Part.first, Part.second, 0);
        }
        if (BCRYPT_SUCCESS(Status))
            Status = BCryptFinishHash(Hash, Digest, 32, 0);
        BCryptDestroyHash(Hash);
    }
    BCryptCloseAlgorithmProvider(Provider, 0);
    return BCRYPT_SUCCESS(Status) ? S_OK : HRESULT_FROM_NT(Status);
}
