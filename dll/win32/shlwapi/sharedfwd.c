/*
 * PROJECT:     ReactOS Shell Lightweight Utility Library
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared memory ordinals, served by shcore so every caller sees one handle format
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <stdarg.h>

#include <windef.h>
#include <winbase.h>

/* shcore ordinals 181 to 187 */
#define SHCORE_ORD_MAPHANDLE     181
#define SHCORE_ORD_ALLOCSHARED   182
#define SHCORE_ORD_LOCKSHAREDEX  183
#define SHCORE_ORD_LOCKSHARED    184
#define SHCORE_ORD_UNLOCKSHARED  186
#define SHCORE_ORD_FREESHARED    187

typedef HANDLE (WINAPI *PFN_SHMAPHANDLE)(HANDLE, DWORD, DWORD, DWORD, DWORD);
typedef HANDLE (WINAPI *PFN_SHALLOCSHARED)(const void *, DWORD, DWORD);
typedef PVOID (WINAPI *PFN_SHLOCKSHAREDEX)(HANDLE, DWORD, BOOL);
typedef PVOID (WINAPI *PFN_SHLOCKSHARED)(HANDLE, DWORD);
typedef BOOL (WINAPI *PFN_SHUNLOCKSHARED)(PVOID);
typedef BOOL (WINAPI *PFN_SHFREESHARED)(HANDLE, DWORD);

/**
 * Looks the shcore export up by ordinal. Binding by name would pick up shell32's
 * forwarders of the same names, which lead straight back here.
 */
static
FARPROC
ShlwapiSharedProc(
    _In_ WORD Ordinal)
{
    HMODULE Shcore = GetModuleHandleW(L"shcore.dll");

    if (!Shcore)
        return NULL;

    return GetProcAddress(Shcore, (LPCSTR)(ULONG_PTR)Ordinal);
}

/*************************************************************************
 * @   [SHLWAPI.7]
 */
HANDLE
WINAPI
ShlwapiAllocShared(
    _In_opt_ const void *Data,
    _In_ DWORD Size,
    _In_ DWORD ProcessId)
{
    PFN_SHALLOCSHARED Proc = (PFN_SHALLOCSHARED)ShlwapiSharedProc(SHCORE_ORD_ALLOCSHARED);

    if (!Proc)
        return NULL;

    return Proc(Data, Size, ProcessId);
}

/*************************************************************************
 * @   [SHLWAPI.8]
 */
PVOID
WINAPI
ShlwapiLockShared(
    _In_ HANDLE Shared,
    _In_ DWORD ProcessId)
{
    PFN_SHLOCKSHARED Proc = (PFN_SHLOCKSHARED)ShlwapiSharedProc(SHCORE_ORD_LOCKSHARED);

    if (!Proc)
        return NULL;

    return Proc(Shared, ProcessId);
}

/*************************************************************************
 * @   [SHLWAPI.9]
 */
BOOL
WINAPI
ShlwapiUnlockShared(
    _In_ PVOID View)
{
    PFN_SHUNLOCKSHARED Proc = (PFN_SHUNLOCKSHARED)ShlwapiSharedProc(SHCORE_ORD_UNLOCKSHARED);

    if (!Proc)
        return FALSE;

    return Proc(View);
}

/*************************************************************************
 * @   [SHLWAPI.10]
 */
BOOL
WINAPI
ShlwapiFreeShared(
    _In_opt_ HANDLE Shared,
    _In_ DWORD ProcessId)
{
    PFN_SHFREESHARED Proc = (PFN_SHFREESHARED)ShlwapiSharedProc(SHCORE_ORD_FREESHARED);

    if (!Proc)
        return FALSE;

    return Proc(Shared, ProcessId);
}

/*************************************************************************
 * @   [SHLWAPI.11]
 */
HANDLE
WINAPI
ShlwapiMapHandle(
    _In_opt_ HANDLE Source,
    _In_ DWORD SourceProcessId,
    _In_ DWORD TargetProcessId,
    _In_ DWORD Access,
    _In_ DWORD Options)
{
    PFN_SHMAPHANDLE Proc = (PFN_SHMAPHANDLE)ShlwapiSharedProc(SHCORE_ORD_MAPHANDLE);

    if (!Proc)
        return NULL;

    return Proc(Source, SourceProcessId, TargetProcessId, Access, Options);
}

/*************************************************************************
 * @   [SHLWAPI.510]
 */
PVOID
WINAPI
ShlwapiLockSharedEx(
    _In_ HANDLE Shared,
    _In_ DWORD ProcessId,
    _In_ BOOL WriteAccess)
{
    PFN_SHLOCKSHAREDEX Proc = (PFN_SHLOCKSHAREDEX)ShlwapiSharedProc(SHCORE_ORD_LOCKSHAREDEX);

    if (!Proc)
        return NULL;

    return Proc(Shared, ProcessId, WriteAccess);
}
