/*
 * PROJECT:     ReactOS crypt32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     NCrypt entry points loaded on demand
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

#ifndef _CRYPT32_CNGKEY_H_
#define _CRYPT32_CNGKEY_H_

/** NCrypt functions crypt32 uses, resolved from ncrypt.dll on first use. */
typedef struct _CNG_API
{
    SECURITY_STATUS (WINAPI *OpenStorageProvider)(NCRYPT_PROV_HANDLE *, LPCWSTR, DWORD);
    SECURITY_STATUS (WINAPI *OpenKey)(NCRYPT_PROV_HANDLE, NCRYPT_KEY_HANDLE *, LPCWSTR, DWORD, DWORD);
    SECURITY_STATUS (WINAPI *FreeObject)(NCRYPT_HANDLE);
    SECURITY_STATUS (WINAPI *FreeBuffer)(PVOID);
    BOOL (WINAPI *IsKeyHandle)(NCRYPT_KEY_HANDLE);
    SECURITY_STATUS (WINAPI *TranslateHandle)(NCRYPT_PROV_HANDLE *, NCRYPT_KEY_HANDLE *, HCRYPTPROV, HCRYPTKEY,
                                              DWORD, DWORD);
    SECURITY_STATUS (WINAPI *SignHash)(NCRYPT_KEY_HANDLE, VOID *, PBYTE, DWORD, PBYTE, DWORD, DWORD *, DWORD);
    SECURITY_STATUS (WINAPI *ExportKey)(NCRYPT_KEY_HANDLE, NCRYPT_KEY_HANDLE, LPCWSTR, NCryptBufferDesc *,
                                        PBYTE, DWORD, DWORD *, DWORD);
    SECURITY_STATUS (WINAPI *GetProperty)(NCRYPT_HANDLE, LPCWSTR, PBYTE, DWORD, DWORD *, DWORD);
    SECURITY_STATUS (WINAPI *SetProperty)(NCRYPT_HANDLE, LPCWSTR, PBYTE, DWORD, DWORD);
    SECURITY_STATUS (WINAPI *ImportKey)(NCRYPT_PROV_HANDLE, NCRYPT_KEY_HANDLE, LPCWSTR, NCryptBufferDesc *,
                                        NCRYPT_KEY_HANDLE *, PBYTE, DWORD, DWORD);
    SECURITY_STATUS (WINAPI *FinalizeKey)(NCRYPT_KEY_HANDLE, DWORD);
    SECURITY_STATUS (WINAPI *DeleteKey)(NCRYPT_KEY_HANDLE, DWORD);
    SECURITY_STATUS (WINAPI *EnumStorageProviders)(DWORD *, NCryptProviderName **, DWORD);
    SECURITY_STATUS (WINAPI *EnumKeys)(NCRYPT_PROV_HANDLE, LPCWSTR, NCryptKeyName **, PVOID *, DWORD);
} CNG_API, *PCNG_API;

const CNG_API *
CngGetApi(VOID);

BOOL
CngNewContainerName(
    _Outptr_ PWSTR *Name);

BOOL
CngCompareCertAndKey(
    _In_ PCCERT_CONTEXT Cert,
    _In_ HCRYPTPROV_OR_NCRYPT_KEY_HANDLE Key,
    _In_ DWORD KeySpec);

#endif /* _CRYPT32_CNGKEY_H_ */
