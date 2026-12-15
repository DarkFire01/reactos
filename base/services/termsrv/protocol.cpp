/*
 * PROJECT:     ReactOS Remote Desktop Services
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What TermService hands the RDP protocol before a connection is accepted
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "termsrv.h"

#define NDEBUG
#include <debug.h>

/* Values of RegQueryMonitorSettings when nothing is configured */
#define TS_MONITORS_MAX         16
#define TS_RESOLUTION_MIN       200
#define TS_RESOLUTION_MAX       8192

/* Lowest MinEncryptionLevel that goes with an SSL security layer */
#define TS_SSL_MIN_ENCRYPTION   2

/* Access mask of each entry of the default listener security */
#define TS_LISTENER_ALL_ACCESS  0x000F03BF

/* FUNCTIONS ****************************************************************/

static
BOOL
TsQueryBinary(
    _In_ HKEY Key,
    _In_ PCWSTR Name,
    _Out_writes_bytes_(Size) PVOID Buffer,
    _In_ DWORD Size,
    _Out_ PLONG Error)
{
    DWORD Type;

    *Error = RegQueryValueExW(Key, Name, NULL, &Type, (PBYTE)Buffer, &Size);
    return *Error == ERROR_SUCCESS;
}

static
BOOL
TsIsEmptyHash(
    _In_reads_bytes_(Size) const BYTE *Hash,
    _In_ ULONG Size)
{
    ULONG Index;

    for (Index = 0; Index < Size; Index++)
    {
        if (Hash[Index])
            return FALSE;
    }

    return TRUE;
}

/**
 * @brief
 * The certificate of a listener: its own SSLCertificateSHA1Hash in "My",
 * then TemplateCertificate, then the self signed one SessionEnv keeps.
 */
static
LONG
TsReadCertificate(
    _In_ HKEY Listener,
    _Inout_ PRDP_SSL_INFO SslInfo)
{
    HKEY WinStations = NULL;
    LONG Error;

    SslInfo->CertificateSource = RDP_CERT_SOURCE_LISTENER;
    if (TsQueryBinary(Listener, L"SSLCertificateSHA1Hash", SslInfo->CertificateHash,
                      sizeof(SslInfo->CertificateHash), &Error) &&
        !TsIsEmptyHash(SslInfo->CertificateHash, sizeof(SslInfo->CertificateHash)))
    {
        return ERROR_SUCCESS;
    }

    if (Error != ERROR_SUCCESS && Error != ERROR_FILE_NOT_FOUND)
        goto Failed;

    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, TS_KEY_WINSTATIONS, 0, KEY_READ, &WinStations);
    if (Error != ERROR_SUCCESS)
        goto Failed;

    SslInfo->CertificateSource = RDP_CERT_SOURCE_TEMPLATE;
    if (TsQueryBinary(WinStations, L"TemplateCertificate", SslInfo->CertificateHash,
                      sizeof(SslInfo->CertificateHash), &Error) &&
        !TsIsEmptyHash(SslInfo->CertificateHash, sizeof(SslInfo->CertificateHash)))
    {
        RegCloseKey(WinStations);
        return ERROR_SUCCESS;
    }

    if (Error != ERROR_SUCCESS && Error != ERROR_FILE_NOT_FOUND)
        goto Failed;

    SslInfo->CertificateSource = RDP_CERT_SOURCE_SELF_SIGNED;
    if (!TsQueryBinary(WinStations, L"SelfSignedCertificate", SslInfo->CertificateHash,
                       sizeof(SslInfo->CertificateHash), &Error))
    {
        goto Failed;
    }

    /* Without SelfSignedCertStore the store stays "My" */
    if (!TsQueryBinary(WinStations, L"SelfSignedCertStore", SslInfo->StoreName,
                       sizeof(SslInfo->StoreName), &Error) &&
        Error != ERROR_FILE_NOT_FOUND)
    {
        goto Failed;
    }

    SslInfo->StoreName[ARRAYSIZE(SslInfo->StoreName) - 1] = UNICODE_NULL;
    RegCloseKey(WinStations);
    return ERROR_SUCCESS;

Failed:
    SslInfo->CertificateSource = RDP_CERT_SOURCE_NONE;
    if (WinStations)
        RegCloseKey(WinStations);
    return Error;
}

/**
 * @brief
 * The security settings of a listener merged with group policy, like
 * RegWinstationQuerySecurityConfig_Merged. A listener with no usable
 * certificate gets an empty hash and the protocol makes do.
 */
static
LONG
TsQuerySecurityConfig(
    _In_ PCWSTR Name,
    _Out_ PRDP_SSL_INFO SslInfo)
{
    WCHAR Path[MAX_PATH];
    DWORD Value;
    HKEY Key;
    LONG Error;

    if (FAILED(StringCchPrintfW(Path, ARRAYSIZE(Path), L"%s\\%s", TS_KEY_WINSTATIONS, Name)))
        return ERROR_INVALID_NAME;

    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_READ, &Key);
    if (Error != ERROR_SUCCESS)
        return Error;

    SslInfo->SecurityLayer = (BYTE)TsRegReadDword(Key, NULL, L"SecurityLayer", RDP_SECURITY_LAYER_SSL);
    SslInfo->UserAuthentication = (BYTE)TsRegReadDword(Key, NULL, L"UserAuthentication", 0);
    SslInfo->AllowNegotiation = (BYTE)TsRegReadDword(Key, NULL, L"fAllowSecProtocolNegotiation", 1);
    StringCchCopyW(SslInfo->StoreName, ARRAYSIZE(SslInfo->StoreName), L"My");

    if (TsReadCertificate(Key, SslInfo) != ERROR_SUCCESS)
        ZeroMemory(SslInfo->CertificateHash, sizeof(SslInfo->CertificateHash));

    RegCloseKey(Key);

    if (TsPolicyDword(L"SecurityLayer", &Value))
        SslInfo->SecurityLayer = (BYTE)Value;
    if (TsPolicyDword(L"UserAuthentication", &Value))
        SslInfo->UserAuthentication = (BYTE)Value;

    return ERROR_SUCCESS;
}

/* Group policy if set, else the value of the listener */
static
DWORD
TsMergedDword(
    _In_ PCWSTR Listener,
    _In_ PCWSTR Name,
    _In_ DWORD Default)
{
    DWORD Value;

    if (TsPolicyDword(Name, &Value))
        return Value;

    return TsListenerDword(Listener, Name, Default);
}

/**
 * @brief
 * Like CConnectionEx::ReadSSL: an SSL security layer needs at least
 * client compatible encryption, a layer that is out of range becomes SSL.
 */
VOID
TsReadSslInfo(
    _In_ PCWSTR Listener,
    _Out_ PRDP_SSL_INFO SslInfo,
    _Inout_ PBYTE MinEncryptionLevel)
{
    LONG Error;

    ZeroMemory(SslInfo, sizeof(*SslInfo));

    Error = TsQuerySecurityConfig(Listener, SslInfo);
    if (Error != ERROR_SUCCESS)
    {
        DPRINT1("termsrv: no security configuration for %S, %ld\n", Listener, Error);
        SslInfo->SecurityLayer = RDP_SECURITY_LAYER_RDP;
        ZeroMemory(SslInfo->CertificateHash, sizeof(SslInfo->CertificateHash));
        return;
    }

    if (SslInfo->SecurityLayer > 3 ||
        (SslInfo->SecurityLayer == RDP_SECURITY_LAYER_SSL && *MinEncryptionLevel < TS_SSL_MIN_ENCRYPTION))
    {
        DPRINT1("termsrv: %S has security layer %u with encryption level %u\n",
                Listener, SslInfo->SecurityLayer, *MinEncryptionLevel);

        if (SslInfo->SecurityLayer > 3)
            SslInfo->SecurityLayer = RDP_SECURITY_LAYER_SSL;

        if (*MinEncryptionLevel < TS_SSL_MIN_ENCRYPTION)
            *MinEncryptionLevel = TS_SSL_MIN_ENCRYPTION;
    }
}

static
DWORD
TsClampResolution(
    _In_ DWORD Value)
{
    if (Value < TS_RESOLUTION_MIN)
        return TS_RESOLUTION_MIN;

    return min(Value, (DWORD)TS_RESOLUTION_MAX);
}

/* The monitor limits of a listener, like RegQueryMonitorSettings */
VOID
TsReadMonitorConfig(
    _In_ PCWSTR Listener,
    _Out_writes_bytes_(RDP_CONNECTION_KEY_SIZE) PBYTE Config)
{
    DWORD Limits[3], Value;

    C_ASSERT(sizeof(Limits) == RDP_CONNECTION_KEY_SIZE);

    Limits[0] = TsListenerDword(Listener, L"MaxMonitors", TS_MONITORS_MAX);
    if (!Limits[0])
        Limits[0] = 1;
    Limits[0] = min(Limits[0], (DWORD)TS_MONITORS_MAX);

    Limits[1] = TsClampResolution(TsListenerDword(Listener, L"MaxXResolution", TS_RESOLUTION_MAX));
    Limits[2] = TsClampResolution(TsListenerDword(Listener, L"MaxYResolution", TS_RESOLUTION_MAX));

    if (TsPolicyDword(L"MaxMonitors", &Value))
        Limits[0] = Value;
    if (TsPolicyDword(L"MaxXResolution", &Value) && TsPolicyDword(L"MaxYResolution", &Limits[2]))
        Limits[1] = Value;

    CopyMemory(Config, Limits, sizeof(Limits));
}

/* What SendPolicyData gets: settings of the listener with group policy on top */
VOID
TsBuildPolicyData(
    _In_ PCWSTR Listener,
    _In_ BYTE MinEncryptionLevel,
    _Out_ PWTS_POLICY_DATA Policy)
{
    ZeroMemory(Policy, sizeof(*Policy));

    Policy->fDisableEncryption = TsMergedDword(Listener, L"fDisableEncryption", 0) != 0;
    Policy->fDisableAutoReconnect = TsMergedDword(Listener, L"fDisableAutoReconnect", 0) != 0;
    Policy->ColorDepth = TsMergedDword(Listener, L"ColorDepth", 0) & 7;
    Policy->MinEncryptionLevel = MinEncryptionLevel;
    Policy->fDisableCpm = TsMergedDword(Listener, L"fDisableCpm", 0) != 0;
    Policy->fDisableCdm = TsMergedDword(Listener, L"fDisableCdm", 0) != 0;
    Policy->fDisableCcm = TsMergedDword(Listener, L"fDisableCcm", 0) != 0;
    Policy->fDisableLPT = TsMergedDword(Listener, L"fDisableLPT", 0) != 0;
    Policy->fDisableClip = TsMergedDword(Listener, L"fDisableClip", 0) != 0;
    Policy->fDisablePNPRedir = TsMergedDword(Listener, L"fDisablePNPRedir", 0) != 0;
}

BYTE
TsMinEncryptionLevel(
    _In_ PCWSTR Listener)
{
    return (BYTE)TsMergedDword(Listener, L"MinEncryptionLevel", TS_SSL_MIN_ENCRYPTION);
}

/* A self relative copy of a binary security descriptor value, LocalAlloc memory */
static
BOOL
TsReadSecurityValue(
    _In_ PCWSTR SubKey,
    _In_ PCWSTR Name,
    _Out_ PSECURITY_DESCRIPTOR *Descriptor,
    _Out_ PULONG Size)
{
    DWORD Length = 0, Type;
    PBYTE Buffer;
    HKEY Key;
    LONG Error;

    *Descriptor = NULL;
    *Size = 0;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, SubKey, 0, KEY_QUERY_VALUE, &Key) != ERROR_SUCCESS)
        return FALSE;

    Error = RegQueryValueExW(Key, Name, NULL, &Type, NULL, &Length);
    if (Error != ERROR_SUCCESS || Type != REG_BINARY || !Length)
    {
        RegCloseKey(Key);
        return FALSE;
    }

    Buffer = (PBYTE)LocalAlloc(LMEM_FIXED, Length);
    if (!Buffer)
    {
        RegCloseKey(Key);
        return FALSE;
    }

    Error = RegQueryValueExW(Key, Name, NULL, &Type, Buffer, &Length);
    RegCloseKey(Key);

    if (Error != ERROR_SUCCESS || !IsValidSecurityDescriptor(Buffer))
    {
        LocalFree(Buffer);
        return FALSE;
    }

    *Descriptor = Buffer;
    *Size = GetSecurityDescriptorLength(Buffer);
    return TRUE;
}

/**
 * @brief
 * Like CTSSecurityDescriptor::CreateDefault: owned by the account of the
 * service, full listener access for SYSTEM and Administrators.
 */
static
BOOL
TsCreateDefaultSecurity(
    _Out_ PSECURITY_DESCRIPTOR *Descriptor,
    _Out_ PULONG Size)
{
    BYTE Buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    PTOKEN_USER User = (PTOKEN_USER)Buffer;
    PSECURITY_DESCRIPTOR Relative = NULL;
    SECURITY_DESCRIPTOR Absolute;
    BYTE SystemSid[SECURITY_MAX_SID_SIZE], AdminSid[SECURITY_MAX_SID_SIZE];
    DWORD SystemSize = sizeof(SystemSid), AdminSize = sizeof(AdminSid);
    DWORD Length, AclSize;
    HANDLE Token;
    PACL Acl = NULL;
    BOOL Done = FALSE;

    *Descriptor = NULL;
    *Size = 0;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
        return FALSE;

    if (!GetTokenInformation(Token, TokenUser, User, sizeof(Buffer), &Length))
    {
        CloseHandle(Token);
        return FALSE;
    }
    CloseHandle(Token);

    if (!CreateWellKnownSid(WinLocalSystemSid, NULL, SystemSid, &SystemSize) ||
        !CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, AdminSid, &AdminSize))
    {
        return FALSE;
    }

    AclSize = sizeof(ACL) + 2 * sizeof(ACCESS_ALLOWED_ACE) + SystemSize + AdminSize;
    Acl = (PACL)LocalAlloc(LMEM_FIXED, AclSize);
    if (!Acl)
        return FALSE;

    if (!InitializeAcl(Acl, AclSize, ACL_REVISION) ||
        !AddAccessAllowedAce(Acl, ACL_REVISION, TS_LISTENER_ALL_ACCESS, SystemSid) ||
        !AddAccessAllowedAce(Acl, ACL_REVISION, TS_LISTENER_ALL_ACCESS, AdminSid) ||
        !InitializeSecurityDescriptor(&Absolute, SECURITY_DESCRIPTOR_REVISION) ||
        !SetSecurityDescriptorOwner(&Absolute, User->User.Sid, FALSE) ||
        !SetSecurityDescriptorGroup(&Absolute, User->User.Sid, FALSE) ||
        !SetSecurityDescriptorDacl(&Absolute, TRUE, Acl, FALSE))
    {
        goto Exit;
    }

    Length = 0;
    MakeSelfRelativeSD(&Absolute, NULL, &Length);
    Relative = LocalAlloc(LMEM_FIXED, Length);
    if (!Relative || !MakeSelfRelativeSD(&Absolute, Relative, &Length))
        goto Exit;

    *Descriptor = Relative;
    *Size = Length;
    Relative = NULL;
    Done = TRUE;

Exit:
    if (Relative)
        LocalFree(Relative);
    LocalFree(Acl);
    return Done;
}

/**
 * @brief
 * The security of a listener: its own Security value, then DefaultSecurity
 * of WinStations, then the built in default.
 */
BOOL
TsLoadListenerSecurity(
    _In_ PCWSTR Listener,
    _Out_ PSECURITY_DESCRIPTOR *Descriptor,
    _Out_ PULONG Size)
{
    WCHAR Path[MAX_PATH];

    if (SUCCEEDED(StringCchPrintfW(Path, ARRAYSIZE(Path), L"%s\\%s", TS_KEY_WINSTATIONS, Listener)) &&
        TsReadSecurityValue(Path, L"Security", Descriptor, Size))
    {
        return TRUE;
    }

    if (TsReadSecurityValue(TS_KEY_WINSTATIONS, L"DefaultSecurity", Descriptor, Size))
        return TRUE;

    return TsCreateDefaultSecurity(Descriptor, Size);
}

/* A session directory redirector hands the protocol no listener security */
BOOL
TsIsSessionDirectoryRedirector(VOID)
{
    return TsRegReadDword(HKEY_LOCAL_MACHINE, TS_KEY_TERMINAL_SERVER, L"SessionDirectoryRedirector", 0) != 0;
}

/**
 * @brief
 * Like UpdateWddmModeSettings: remote sessions use the indirect display
 * driver when composition is there, unless LoadWddmIddDriver says no. The
 * protocol then has no video channel to hand out.
 */
BOOL
TsIsWddmMode(VOID)
{
    HMODULE Module;

    Module = LoadLibraryExW(L"udwm.dll", NULL, LOAD_LIBRARY_AS_DATAFILE);
    if (!Module)
        return FALSE;
    FreeLibrary(Module);

    return TsRegReadDword(HKEY_LOCAL_MACHINE, TS_KEY_WINSTATIONS, L"LoadWddmIddDriver", 1) != 0;
}
