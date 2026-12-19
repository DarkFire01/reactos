/*
 * PROJECT:     ReactOS Schannel
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Module entry, package tables and memory helpers
 */

#include "schanp.h"

#define NDEBUG
#include <debug.h>

BOOLEAN WINAPI SystemFunction036(PVOID Buffer, ULONG Length);

static const WCHAR SchanCommentW[] = L"Schannel Security Package";
static const WCHAR SchanDefaultTlsW[] = L"Default TLS SSP";

static PCWSTR SchanPackageNames[] =
{
    UNISP_NAME_W,
    SCHANNEL_NAME_W,
    SchanDefaultTlsW
};

static SECPKG_FUNCTION_TABLE SchanLsaTables[2];
static SECPKG_USER_FUNCTION_TABLE SchanUserTables[2];

PVOID
SchanAlloc(
    _In_ SIZE_T Size)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
}

VOID
SchanFree(
    _In_opt_ PVOID Ptr)
{
    if (Ptr)
        HeapFree(GetProcessHeap(), 0, Ptr);
}

PVOID
SchanAllocAligned(
    _In_ SIZE_T Size)
{
    PVOID Ptr = _aligned_malloc(Size, 32);

    if (Ptr)
        ZeroMemory(Ptr, Size);
    return Ptr;
}

VOID
SchanFreeAligned(
    _In_opt_ PVOID Ptr)
{
    if (Ptr)
        _aligned_free(Ptr);
}

BOOLEAN
SchanRandom(
    _Out_writes_bytes_(Size) PVOID Buffer,
    _In_ SIZE_T Size)
{
    return SystemFunction036(Buffer, (ULONG)Size);
}

/* SymCrypt environment hooks */
SYMCRYPT_ENVIRONMENT_DEFS(WindowsUsermodeWin8_1nLater);

PVOID
SYMCRYPT_CALL
SymCryptCallbackAlloc(
    _In_ SIZE_T Size)
{
    return _aligned_malloc(Size, SYMCRYPT_ASYM_ALIGN_VALUE);
}

VOID
SYMCRYPT_CALL
SymCryptCallbackFree(
    _In_ PVOID Ptr)
{
    _aligned_free(Ptr);
}

SYMCRYPT_ERROR
SYMCRYPT_CALL
SymCryptCallbackRandom(
    _Out_writes_bytes_(Size) PBYTE Buffer,
    _In_ SIZE_T Size)
{
    return SchanRandom(Buffer, Size) ? SYMCRYPT_NO_ERROR : SYMCRYPT_EXTERNAL_FAILURE;
}

SYMCRYPT_ERROR
SYMCRYPT_CALL
SymCryptRsaSignVerifyPct(
    _In_ PCSYMCRYPT_RSAKEY Key)
{
    UNREFERENCED_PARAMETER(Key);
    return SYMCRYPT_NO_ERROR;
}

SYMCRYPT_ERROR
SYMCRYPT_CALL
SymCryptDsaPct(
    _In_ PCSYMCRYPT_DLKEY Key)
{
    UNREFERENCED_PARAMETER(Key);
    return SYMCRYPT_NO_ERROR;
}

SYMCRYPT_ERROR
SYMCRYPT_CALL
SymCryptEcDsaPct(
    _In_ PCSYMCRYPT_ECKEY Key)
{
    UNREFERENCED_PARAMETER(Key);
    return SYMCRYPT_NO_ERROR;
}

/* FIPS self tests are not run in this module */
VOID
SYMCRYPT_CALL
SymCryptRsaSelftest(VOID)
{
}

VOID
SYMCRYPT_CALL
SymCryptEcDsaSelftest(VOID)
{
}

VOID
SYMCRYPT_CALL
SymCryptEcDhSecretAgreementSelftest(VOID)
{
}

UINT32 g_SymCryptFipsSelftestsPerformed;

static
VOID
SchanFillPackageInfo(
    _Out_ PSecPkgInfoW Info,
    _In_ PCWSTR Name)
{
    Info->fCapabilities = SCHAN_PACKAGE_CAPS;
    Info->wVersion = 1;
    Info->wRPCID = UNISP_RPC_ID;
    Info->cbMaxToken = SCHAN_PACKAGE_MAX_TOKEN;
    Info->Name = (SEC_WCHAR *)Name;
    Info->Comment = (SEC_WCHAR *)SchanCommentW;
}

static
NTSTATUS
NTAPI
SchanGetInfoUnified(
    _Out_ PSecPkgInfoW Info)
{
    SchanFillPackageInfo(Info, UNISP_NAME_W);
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
SchanGetInfoSchannel(
    _Out_ PSecPkgInfoW Info)
{
    SchanFillPackageInfo(Info, SCHANNEL_NAME_W);
    return STATUS_SUCCESS;
}

NTSTATUS
WINAPI
SpLsaModeInitialize(
    _In_ ULONG LsaVersion,
    _Out_ PULONG PackageVersion,
    _Out_ PSECPKG_FUNCTION_TABLE *Tables,
    _Out_ PULONG TableCount)
{
    if (LsaVersion != SECPKG_INTERFACE_VERSION)
        return STATUS_INVALID_PARAMETER;

    SchanLsaTables[0].GetInfo = SchanGetInfoUnified;
    SchanLsaTables[1].GetInfo = SchanGetInfoSchannel;

    *PackageVersion = SECPKG_INTERFACE_VERSION;
    *Tables = SchanLsaTables;
    *TableCount = ARRAYSIZE(SchanLsaTables);
    return STATUS_SUCCESS;
}

NTSTATUS
WINAPI
SpUserModeInitialize(
    _In_ ULONG LsaVersion,
    _Out_ PULONG PackageVersion,
    _Out_ PSECPKG_USER_FUNCTION_TABLE *Tables,
    _Out_ PULONG TableCount)
{
    if (LsaVersion != SECPKG_INTERFACE_VERSION)
        return STATUS_INVALID_PARAMETER;

    *PackageVersion = SECPKG_INTERFACE_VERSION;
    *Tables = SchanUserTables;
    *TableCount = ARRAYSIZE(SchanUserTables);
    return STATUS_SUCCESS;
}

SECURITY_STATUS
SEC_ENTRY
SchanEnumerateSecurityPackagesW(
    _Out_ PULONG Count,
    _Out_ PSecPkgInfoW *Info)
{
    SIZE_T Size = sizeof(SecPkgInfoW) * ARRAYSIZE(SchanPackageNames);
    PSecPkgInfoW List;
    PWSTR Strings;
    ULONG i;

    for (i = 0; i < ARRAYSIZE(SchanPackageNames); i++)
        Size += (wcslen(SchanPackageNames[i]) + wcslen(SchanCommentW) + 2) * sizeof(WCHAR);

    List = SchanAlloc(Size);
    if (!List)
        return SEC_E_INSUFFICIENT_MEMORY;

    Strings = (PWSTR)(List + ARRAYSIZE(SchanPackageNames));
    for (i = 0; i < ARRAYSIZE(SchanPackageNames); i++)
    {
        SchanFillPackageInfo(&List[i], SchanPackageNames[i]);
        List[i].Name = Strings;
        wcscpy(Strings, SchanPackageNames[i]);
        Strings += wcslen(Strings) + 1;
        List[i].Comment = Strings;
        wcscpy(Strings, SchanCommentW);
        Strings += wcslen(Strings) + 1;
    }

    *Count = ARRAYSIZE(SchanPackageNames);
    *Info = List;
    return SEC_E_OK;
}

SECURITY_STATUS
SEC_ENTRY
SchanEnumerateSecurityPackagesA(
    _Out_ PULONG Count,
    _Out_ PSecPkgInfoA *Info)
{
    SIZE_T Size = sizeof(SecPkgInfoA) * ARRAYSIZE(SchanPackageNames);
    PSecPkgInfoA List;
    PSTR Strings;
    ULONG i;
    int Chars;

    for (i = 0; i < ARRAYSIZE(SchanPackageNames); i++)
    {
        Size += WideCharToMultiByte(CP_ACP, 0, SchanPackageNames[i], -1, NULL, 0, NULL, NULL);
        Size += WideCharToMultiByte(CP_ACP, 0, SchanCommentW, -1, NULL, 0, NULL, NULL);
    }

    List = SchanAlloc(Size);
    if (!List)
        return SEC_E_INSUFFICIENT_MEMORY;

    Strings = (PSTR)(List + ARRAYSIZE(SchanPackageNames));
    for (i = 0; i < ARRAYSIZE(SchanPackageNames); i++)
    {
        List[i].fCapabilities = SCHAN_PACKAGE_CAPS;
        List[i].wVersion = 1;
        List[i].wRPCID = UNISP_RPC_ID;
        List[i].cbMaxToken = SCHAN_PACKAGE_MAX_TOKEN;
        List[i].Name = Strings;
        Chars = WideCharToMultiByte(CP_ACP, 0, SchanPackageNames[i], -1, Strings,
                                    (int)(Size - ((PBYTE)Strings - (PBYTE)List)), NULL, NULL);
        Strings += Chars;
        List[i].Comment = Strings;
        Chars = WideCharToMultiByte(CP_ACP, 0, SchanCommentW, -1, Strings,
                                    (int)(Size - ((PBYTE)Strings - (PBYTE)List)), NULL, NULL);
        Strings += Chars;
    }

    *Count = ARRAYSIZE(SchanPackageNames);
    *Info = List;
    return SEC_E_OK;
}

SECURITY_STATUS
SEC_ENTRY
SchanQuerySecurityPackageInfoW(
    _In_ SEC_WCHAR *PackageName,
    _Out_ PSecPkgInfoW *Info)
{
    ULONG Count, i;
    PSecPkgInfoW List;
    SECURITY_STATUS Status;

    if (!PackageName || !Info)
        return SEC_E_INVALID_PARAMETER;

    Status = SchanEnumerateSecurityPackagesW(&Count, &List);
    if (Status != SEC_E_OK)
        return Status;

    for (i = 0; i < Count; i++)
    {
        if (!_wcsicmp(List[i].Name, PackageName))
        {
            /* Move the match to the front so one free releases it */
            List[0].fCapabilities = List[i].fCapabilities;
            List[0].Name = List[i].Name;
            List[0].Comment = List[i].Comment;
            *Info = List;
            return SEC_E_OK;
        }
    }

    SchanFree(List);
    return SEC_E_SECPKG_NOT_FOUND;
}

SECURITY_STATUS
SEC_ENTRY
SchanQuerySecurityPackageInfoA(
    _In_ SEC_CHAR *PackageName,
    _Out_ PSecPkgInfoA *Info)
{
    ULONG Count, i;
    PSecPkgInfoA List;
    SECURITY_STATUS Status;

    if (!PackageName || !Info)
        return SEC_E_INVALID_PARAMETER;

    Status = SchanEnumerateSecurityPackagesA(&Count, &List);
    if (Status != SEC_E_OK)
        return Status;

    for (i = 0; i < Count; i++)
    {
        if (!_stricmp(List[i].Name, PackageName))
        {
            List[0].Name = List[i].Name;
            List[0].Comment = List[i].Comment;
            *Info = List;
            return SEC_E_OK;
        }
    }

    SchanFree(List);
    return SEC_E_SECPKG_NOT_FOUND;
}

SECURITY_STATUS
SEC_ENTRY
SchanFreeContextBuffer(
    _In_opt_ PVOID Buffer)
{
    SchanFree(Buffer);
    return SEC_E_OK;
}

SECURITY_STATUS
SEC_ENTRY
SchanCompleteAuthToken(
    _In_ PCtxtHandle Context,
    _In_ PSecBufferDesc Token)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Token);
    return SEC_E_UNSUPPORTED_FUNCTION;
}

SECURITY_STATUS
SEC_ENTRY
SchanImpersonateSecurityContext(
    _In_ PCtxtHandle Context)
{
    UNREFERENCED_PARAMETER(Context);
    return SEC_E_NO_IMPERSONATION;
}

SECURITY_STATUS
SEC_ENTRY
SchanRevertSecurityContext(
    _In_ PCtxtHandle Context)
{
    UNREFERENCED_PARAMETER(Context);
    return SEC_E_NO_IMPERSONATION;
}

/* TLS contexts offer no detached signatures */
SECURITY_STATUS
SEC_ENTRY
SchanMakeSignature(
    _In_ PCtxtHandle Context,
    _In_ ULONG Qop,
    _In_ PSecBufferDesc Message,
    _In_ ULONG SequenceNumber)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Qop);
    UNREFERENCED_PARAMETER(Message);
    UNREFERENCED_PARAMETER(SequenceNumber);
    return SEC_E_UNSUPPORTED_FUNCTION;
}

SECURITY_STATUS
SEC_ENTRY
SchanVerifySignature(
    _In_ PCtxtHandle Context,
    _In_ PSecBufferDesc Message,
    _In_ ULONG SequenceNumber,
    _Out_opt_ PULONG Qop)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Message);
    UNREFERENCED_PARAMETER(SequenceNumber);
    UNREFERENCED_PARAMETER(Qop);
    return SEC_E_UNSUPPORTED_FUNCTION;
}

SecurityFunctionTableA SchanTableA =
{
    SECURITY_SUPPORT_PROVIDER_INTERFACE_VERSION,
    SchanEnumerateSecurityPackagesA,
    SchanQueryCredentialsAttributesA,
    SchanAcquireCredentialsHandleA,
    SchanFreeCredentialsHandle,
    NULL,
    SchanInitializeSecurityContextA,
    SchanAcceptSecurityContext,
    SchanCompleteAuthToken,
    SchanDeleteSecurityContext,
    SchanApplyControlToken,
    SchanQueryContextAttributesA,
    SchanImpersonateSecurityContext,
    SchanRevertSecurityContext,
    SchanMakeSignature,
    SchanVerifySignature,
    SchanFreeContextBuffer,
    SchanQuerySecurityPackageInfoA,
    NULL,
    NULL,
    NULL,
    NULL,
    NULL,
    NULL,
    NULL,
    SchanEncryptMessage,
    SchanDecryptMessage,
    NULL
};

SecurityFunctionTableW SchanTableW =
{
    SECURITY_SUPPORT_PROVIDER_INTERFACE_VERSION,
    SchanEnumerateSecurityPackagesW,
    SchanQueryCredentialsAttributesW,
    SchanAcquireCredentialsHandleW,
    SchanFreeCredentialsHandle,
    NULL,
    SchanInitializeSecurityContextW,
    SchanAcceptSecurityContext,
    SchanCompleteAuthToken,
    SchanDeleteSecurityContext,
    SchanApplyControlToken,
    SchanQueryContextAttributesW,
    SchanImpersonateSecurityContext,
    SchanRevertSecurityContext,
    SchanMakeSignature,
    SchanVerifySignature,
    SchanFreeContextBuffer,
    SchanQuerySecurityPackageInfoW,
    NULL,
    NULL,
    NULL,
    NULL,
    NULL,
    NULL,
    NULL,
    SchanEncryptMessage,
    SchanDecryptMessage,
    NULL,
    NULL
};

PSecurityFunctionTableW
WINAPI
SchanInitSecurityInterfaceW(VOID)
{
    return &SchanTableW;
}

PSecurityFunctionTableA
WINAPI
SchanInitSecurityInterfaceA(VOID)
{
    return &SchanTableA;
}

BOOL
WINAPI
SslEmptyCacheA(
    _In_opt_ LPSTR Target,
    _In_ DWORD Flags)
{
    UNREFERENCED_PARAMETER(Target);
    UNREFERENCED_PARAMETER(Flags);
    return TRUE;
}

BOOL
WINAPI
SslEmptyCacheW(
    _In_opt_ LPWSTR Target,
    _In_ DWORD Flags)
{
    UNREFERENCED_PARAMETER(Target);
    UNREFERENCED_PARAMETER(Flags);
    return TRUE;
}

BOOL
WINAPI
DllMain(
    _In_ HINSTANCE Instance,
    _In_ DWORD Reason,
    _In_opt_ PVOID Reserved)
{
    switch (Reason)
    {
        case DLL_PROCESS_ATTACH:
            DisableThreadLibraryCalls(Instance);
            SymCryptInit();
            if (!SchanHandleInit())
                return FALSE;
            if (!SchanCacheInit())
                return FALSE;
            break;

        case DLL_PROCESS_DETACH:
            if (Reserved)
                break;
            SchanCacheTerm();
            SchanCryptoTerm();
            SchanHandleTerm();
            break;
    }
    return TRUE;
}
