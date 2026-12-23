/*
 * PROJECT:     ReactOS AppModel Deployment
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Declarations shared by the parts of the deployment library
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include "appxdeploy.hpp"
#include <sddl.h>
#include <aclapi.h>

/* Largest AppxManifest.xml read */
#define AX_MANIFEST_MAX_SIZE    0x1000000

/* An owned registry key */
class AxKey
{
public:
    AxKey() = default;
    AxKey(const AxKey &) = delete;
    AxKey &operator=(const AxKey &) = delete;
    ~AxKey() { Close(); }

    LONG
    Create(
        _In_ HKEY Parent,
        _In_ const std::wstring &Path,
        _In_opt_ PSECURITY_ATTRIBUTES Security = nullptr);

    LONG
    Open(
        _In_ HKEY Parent,
        _In_ const std::wstring &Path,
        _In_ REGSAM Access = KEY_READ);

    VOID Close();
    HKEY Get() const { return m_Key; }

    LONG
    SetString(
        _In_ PCWSTR Name,
        _In_ const std::wstring &Value,
        _In_ DWORD Type = REG_SZ);

    LONG
    SetDword(
        _In_ PCWSTR Name,
        _In_ DWORD Value);

    LONG
    SetNone(
        _In_ PCWSTR Name);

    LONG
    SetMultiString(
        _In_ PCWSTR Name,
        _In_ const std::vector<std::wstring> &Values);

    LONG
    SetBinary(
        _In_ PCWSTR Name,
        _In_reads_bytes_(Size) const VOID *Data,
        _In_ DWORD Size);

    LONG
    ReadString(
        _In_ PCWSTR Name,
        _Out_ std::wstring &Value) const;

    LONG
    ReadDword(
        _In_ PCWSTR Name,
        _Out_ PDWORD Value) const;

    LONG
    SubKeys(
        _Out_ std::vector<std::wstring> &Names) const;

private:
    HKEY m_Key = nullptr;
};

/* The StateRepository cache in the registry, the package store kernel.appcore reads */
class AxStore
{
public:
    HRESULT
    Open(
        _In_ HKEY Machine);

    LONG
    Find(
        _In_ PCWSTR Table,
        _In_ PCWSTR Index,
        _In_ const std::wstring &Key,
        _Out_ PULONG64 Id);

    LONG
    Enum(
        _In_ PCWSTR Table,
        _In_ PCWSTR Index,
        _In_ const std::wstring &Key,
        _Out_ std::vector<ULONG64> &Ids);

    LONG
    NewRow(
        _In_ PCWSTR Table,
        _Out_ PULONG64 Id,
        _Out_ AxKey &Row);

    LONG
    OpenRow(
        _In_ PCWSTR Table,
        _In_ ULONG64 Id,
        _Out_ AxKey &Row,
        _In_ REGSAM Access = KEY_READ);

    LONG
    DeleteRow(
        _In_ PCWSTR Table,
        _In_ ULONG64 Id);

    LONG
    AddIndex(
        _In_ PCWSTR Table,
        _In_ PCWSTR Index,
        _In_ const std::wstring &Key,
        _In_ ULONG64 Id);

    LONG
    RemoveIndex(
        _In_ PCWSTR Table,
        _In_ PCWSTR Index,
        _In_ const std::wstring &Key,
        _In_ ULONG64 Id);

    LONG
    IndexKeys(
        _In_ PCWSTR Table,
        _In_ PCWSTR Index,
        _Out_ std::vector<std::wstring> &Keys);

    LONG MarkValid();

private:
    AxKey m_Cache;
};

/* Ids are lowercase hexadecimal without leading zeros; joined keys use '^' */
std::wstring
AxFormatId(
    _In_ ULONG64 Id);

bool
AxParseId(
    _In_ const std::wstring &Text,
    _Out_ PULONG64 Id);

std::wstring
AxJoinIds(
    _In_ ULONG64 First,
    _In_ ULONG64 Second);

/* The user and package rows of the cache, store.cpp */
LONG
AxFindUser(
    _In_ AxStore &Store,
    _In_ PSID Sid,
    _In_ bool Create,
    _Out_ PULONG64 User);

bool
AxIsRegistered(
    _In_ AxStore &Store,
    _In_ ULONG64 User,
    _In_ ULONG64 Package);

struct AxPackageRow
{
    ULONG64 Id = 0;
    std::wstring FullName;
    DWORD Family = 0;
    DWORD Type = 0;
    DWORD Flags2 = 0;
    std::wstring InstalledLocation;
};

LONG
AxReadPackage(
    _In_ AxStore &Store,
    _In_ ULONG64 Id,
    _Out_ AxPackageRow &Package);

struct AxResolved
{
    ULONG64 Package = 0;
    std::wstring FullName;
};

HRESULT
AxResolveDependencies(
    _In_ AxStore &Store,
    _In_ ULONG64 User,
    _In_ const AxManifest &Manifest,
    _Out_ std::vector<AxResolved> &Suppliers,
    _Out_ std::wstring &Error);

/* Options are the AX_REGISTER_* ones */
HRESULT
AxWriteStore(
    _In_ AxStore &Store,
    _In_ ULONG64 User,
    _In_ const AxManifest &Manifest,
    _In_ const std::vector<AxResolved> &Suppliers,
    _In_ DWORD Options,
    _In_opt_ PCWSTR ExternalLocation);

HRESULT
AxRemoveFromStore(
    _In_ AxStore &Store,
    _In_ ULONG64 User,
    _In_ ULONG64 Package,
    _Out_ bool &PackageRemoved);

/* AppxManifest.xml read out of memory, manifest.cpp; the manifest has no folder */
HRESULT
AxReadManifest(
    _In_reads_bytes_(Size) const VOID *Data,
    _In_ SIZE_T Size,
    _Out_ AxManifest &Manifest,
    _Out_ std::wstring &Error);

/* Package names and SIDs, identity.cpp */
HRESULT
AxDeriveNames(
    _Inout_ AxManifest &Manifest);

HRESULT
AxPackageSid(
    _In_ const std::wstring &FamilyName,
    _Out_ std::vector<BYTE> &Sid);

/* The package capability SID: S-1-15-3 with the sub authorities of the package SID */
VOID
AxCapabilitySid(
    _In_ PSID PackageSid,
    _Out_ std::vector<BYTE> &Sid);

std::wstring
AxSidString(
    _In_ PSID Sid);

HRESULT
AxSha256(
    _In_ const std::vector<std::pair<const VOID *, ULONG>> &Parts,
    _Out_writes_bytes_(32) PUCHAR Digest);

/* A SID as its bytes */
typedef std::vector<BYTE> AxSid;

/* The three SID lists of a package's CapAuthz key, in the order the runtime returns them */
struct AxCapabilitySids
{
    std::vector<AxSid> Capabilities;
    std::vector<AxSid> Devices;
    std::vector<AxSid> Custom;
};

/* The capability SID of a name, the same one DeriveCapabilitySidsFromName gives, capability.cpp */
HRESULT
AxNamedCapabilitySid(
    _In_ const std::wstring &Name,
    _Out_ AxSid &Sid);

/* Capability SIDs of the manifest's capabilities and the CapAuthz store, capability.cpp */
HRESULT
AxBuildCapabilities(
    _In_ const AxManifest &Manifest,
    _In_ PSID PackageSid,
    _In_ bool DevelopmentMode,
    _Out_ AxCapabilitySids &Sids);

HRESULT
AxWriteCapabilities(
    _In_ const AxRoots &Roots,
    _In_ const std::wstring &FullName,
    _In_ PSID PackageSid,
    _In_ const AxCapabilitySids &Sids);

/* Removes the CapAuthz key; Windows does so when the package itself goes */
HRESULT
AxDeleteCapabilities(
    _In_ const AxRoots &Roots,
    _In_ const std::wstring &FullName);

/* Activatable classes and servers, activation.cpp */
HRESULT
AxWriteClasses(
    _In_ const AxRoots &Roots,
    _In_ const AxManifest &Manifest,
    _In_ PSID PackageSid);

HRESULT
AxDeleteClasses(
    _In_ const AxRoots &Roots,
    _In_ const std::wstring &FullName);

/* AppContainer mapping and package data folders, container.cpp */
HRESULT
AxWriteContainer(
    _In_ const AxRoots &Roots,
    _In_ const AxManifest &Manifest,
    _In_ PSID PackageSid);

HRESULT
AxDeleteContainer(
    _In_ const AxRoots &Roots,
    _In_ const std::wstring &FamilyName,
    _In_ PSID PackageSid);

/* App execution aliases of the full trust applications, alias.cpp */
HRESULT
AxWriteAliases(
    _In_ const AxRoots &Roots,
    _In_ const AxManifest &Manifest);

HRESULT
AxDeleteAliases(
    _In_ const AxRoots &Roots,
    _In_ const std::wstring &FamilyName);

/* Removes a folder tree, container.cpp */
HRESULT
AxDeleteTree(
    _In_ const std::wstring &Path);

/* The installed files of a package, package.cpp */
HRESULT
AxDeleteInstalledFiles(
    _In_ const AxRoots &Roots,
    _In_ const std::wstring &FullName,
    _In_ const std::wstring &InstalledLocation);

/* printf into a string */
std::wstring
AxFormat(
    _In_z_ _Printf_format_string_ PCWSTR Format,
    ...);
