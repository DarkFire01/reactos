/*
 * PROJECT:     ReactOS SSL Protocol Provider
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     SymCrypt environment callbacks
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

#include "ncryptsslp.h"

SYMCRYPT_ENVIRONMENT_DEFS(WindowsUsermodeWin8_1nLater);

BOOLEAN
NspRandom(
    _Out_writes_bytes_(Size) PVOID Buffer,
    _In_ SIZE_T Size)
{
    return NT_SUCCESS(BCryptGenRandom(NULL, Buffer, (ULONG)Size, BCRYPT_USE_SYSTEM_PREFERRED_RNG));
}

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
    if (!NspRandom(Buffer, Size))
        return SYMCRYPT_EXTERNAL_FAILURE;
    return SYMCRYPT_NO_ERROR;
}

/* Pairwise consistency tests and FIPS self tests are not run in this module */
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
