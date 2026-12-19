/*
 * PROJECT:     ReactOS CNG Key Storage Router
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     DPAPI-NG protection descriptor entry points (not provided)
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

#include "ncryptp.h"

WINE_DEFAULT_DEBUG_CHANNEL(ncrypt);

/* Protection descriptors and protected streams are not implemented; callers get a clean error. */

SECURITY_STATUS
WINAPI
NCryptCreateProtectionDescriptor(
    _In_ LPCWSTR pwszDescriptorString,
    _In_ DWORD dwFlags,
    _Out_ PVOID *phDescriptor)
{
    FIXME("(%s, 0x%lx, %p) not supported\n", debugstr_w(pwszDescriptorString), dwFlags, phDescriptor);
    if (phDescriptor)
        *phDescriptor = NULL;
    return NTE_NOT_SUPPORTED;
}

SECURITY_STATUS
WINAPI
NCryptCloseProtectionDescriptor(
    _In_ PVOID hDescriptor)
{
    UNREFERENCED_PARAMETER(hDescriptor);
    return NTE_INVALID_HANDLE;
}

SECURITY_STATUS
WINAPI
NCryptGetProtectionDescriptorInfo(
    _In_ PVOID hDescriptor,
    _In_opt_ const NCRYPT_ALLOC_PARA *pMemPara,
    _In_ DWORD dwInfoType,
    _Out_ PVOID *ppvInfo)
{
    UNREFERENCED_PARAMETER(hDescriptor);
    UNREFERENCED_PARAMETER(pMemPara);
    UNREFERENCED_PARAMETER(dwInfoType);
    if (ppvInfo)
        *ppvInfo = NULL;
    return NTE_INVALID_HANDLE;
}

SECURITY_STATUS
WINAPI
NCryptProtectSecret(
    _In_ PVOID hDescriptor,
    _In_ DWORD dwFlags,
    _In_reads_bytes_(cbData) const BYTE *pbData,
    _In_ ULONG cbData,
    _In_opt_ const NCRYPT_ALLOC_PARA *pMemPara,
    _In_opt_ HWND hWnd,
    _Outptr_ BYTE **ppbProtectedBlob,
    _Out_ ULONG *pcbProtectedBlob)
{
    FIXME("(%p, 0x%lx, %p, %lu, %p, %p, %p, %p) not supported\n", hDescriptor, dwFlags, pbData, cbData, pMemPara,
          hWnd, ppbProtectedBlob, pcbProtectedBlob);
    return NTE_NOT_SUPPORTED;
}

SECURITY_STATUS
WINAPI
NCryptUnprotectSecret(
    _Out_opt_ PVOID *phDescriptor,
    _In_ DWORD dwFlags,
    _In_reads_bytes_(cbProtectedBlob) const BYTE *pbProtectedBlob,
    _In_ ULONG cbProtectedBlob,
    _In_opt_ const NCRYPT_ALLOC_PARA *pMemPara,
    _In_opt_ HWND hWnd,
    _Outptr_ BYTE **ppbData,
    _Out_ ULONG *pcbData)
{
    FIXME("(%p, 0x%lx, %p, %lu, %p, %p, %p, %p) not supported\n", phDescriptor, dwFlags, pbProtectedBlob,
          cbProtectedBlob, pMemPara, hWnd, ppbData, pcbData);
    return NTE_NOT_SUPPORTED;
}

SECURITY_STATUS
WINAPI
NCryptQueryProtectionDescriptorName(
    _In_ LPCWSTR pwszName,
    _Out_writes_opt_(*pcDescriptorString) LPWSTR pwszDescriptorString,
    _Inout_ SIZE_T *pcDescriptorString,
    _In_ DWORD dwFlags)
{
    UNREFERENCED_PARAMETER(pwszName);
    UNREFERENCED_PARAMETER(pwszDescriptorString);
    UNREFERENCED_PARAMETER(pcDescriptorString);
    UNREFERENCED_PARAMETER(dwFlags);
    return NTE_NOT_FOUND;
}

SECURITY_STATUS
WINAPI
NCryptRegisterProtectionDescriptorName(
    _In_ LPCWSTR pwszName,
    _In_opt_ LPCWSTR pwszDescriptorString,
    _In_ DWORD dwFlags)
{
    UNREFERENCED_PARAMETER(pwszName);
    UNREFERENCED_PARAMETER(pwszDescriptorString);
    UNREFERENCED_PARAMETER(dwFlags);
    return NTE_NOT_SUPPORTED;
}

SECURITY_STATUS
WINAPI
NCryptStreamOpenToProtect(
    _In_ PVOID hDescriptor,
    _In_ DWORD dwFlags,
    _In_opt_ HWND hWnd,
    _In_ PVOID pStreamInfo,
    _Out_ PVOID *phStream)
{
    UNREFERENCED_PARAMETER(hDescriptor);
    UNREFERENCED_PARAMETER(dwFlags);
    UNREFERENCED_PARAMETER(hWnd);
    UNREFERENCED_PARAMETER(pStreamInfo);
    if (phStream)
        *phStream = NULL;
    return NTE_NOT_SUPPORTED;
}

SECURITY_STATUS
WINAPI
NCryptStreamOpenToUnprotect(
    _In_ PVOID pStreamInfo,
    _In_ DWORD dwFlags,
    _In_opt_ HWND hWnd,
    _Out_ PVOID *phStream)
{
    UNREFERENCED_PARAMETER(pStreamInfo);
    UNREFERENCED_PARAMETER(dwFlags);
    UNREFERENCED_PARAMETER(hWnd);
    if (phStream)
        *phStream = NULL;
    return NTE_NOT_SUPPORTED;
}

SECURITY_STATUS
WINAPI
NCryptStreamOpenToUnprotectEx(
    _In_ PVOID pStreamInfo,
    _In_ DWORD dwFlags,
    _In_opt_ HWND hWnd,
    _Out_ PVOID *phStream)
{
    return NCryptStreamOpenToUnprotect(pStreamInfo, dwFlags, hWnd, phStream);
}

SECURITY_STATUS
WINAPI
NCryptStreamUpdate(
    _In_ PVOID hStream,
    _In_reads_bytes_(cbData) const BYTE *pbData,
    _In_ SIZE_T cbData,
    _In_ BOOL fFinal)
{
    UNREFERENCED_PARAMETER(hStream);
    UNREFERENCED_PARAMETER(pbData);
    UNREFERENCED_PARAMETER(cbData);
    UNREFERENCED_PARAMETER(fFinal);
    return NTE_INVALID_HANDLE;
}

SECURITY_STATUS
WINAPI
NCryptStreamClose(
    _In_ PVOID hStream)
{
    UNREFERENCED_PARAMETER(hStream);
    return NTE_INVALID_HANDLE;
}
