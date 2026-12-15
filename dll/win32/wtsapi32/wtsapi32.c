/* Copyright 2005 Ulrich Czekalla
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include <stdarg.h>
#include <stdlib.h>
#include <stdio.h>
#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "winbase.h"
#include "wine/winternl.h"
#include "wtsapi32.h"
#include "wine/debug.h"
#include "wine/heap.h"
#ifdef __REACTOS__
#include "winnls.h"
#include <winsta_undoc.h>
#endif

WINE_DEFAULT_DEBUG_CHANNEL(wtsapi);

#ifdef __REACTOS__ /* FIXME: Inspect */
#define GetCurrentProcessToken() ((HANDLE)~(ULONG_PTR)3)
#endif

/************************************************************
 *                WTSCloseServer  (WTSAPI32.@)
 */
void WINAPI WTSCloseServer(HANDLE hServer)
{
#ifdef __REACTOS__
    WinStationCloseServer(hServer);
#else
    FIXME("Stub %p\n", hServer);
#endif
}

/************************************************************
 *                WTSConnectSessionA  (WTSAPI32.@)
 */
BOOL WINAPI WTSConnectSessionA(ULONG LogonId, ULONG TargetLogonId, PSTR pPassword, BOOL bWait)
{
   FIXME("Stub %d %d (%s) %d\n", LogonId, TargetLogonId, debugstr_a(pPassword), bWait);
   return TRUE;
}

/************************************************************
 *                WTSConnectSessionW  (WTSAPI32.@)
 */
BOOL WINAPI WTSConnectSessionW(ULONG LogonId, ULONG TargetLogonId, PWSTR pPassword, BOOL bWait)
{
   FIXME("Stub %d %d (%s) %d\n", LogonId, TargetLogonId, debugstr_w(pPassword), bWait);
   return TRUE;
}

/************************************************************
 *                WTSDisconnectSession  (WTSAPI32.@)
 */
BOOL WINAPI WTSDisconnectSession(HANDLE hServer, DWORD SessionId, BOOL bWait)
{
#ifdef __REACTOS__
    return WinStationDisconnect(hServer, SessionId, (BOOLEAN)(bWait != FALSE));
#else
    FIXME("Stub %p 0x%08x %d\n", hServer, SessionId, bWait);
    return TRUE;
#endif
}

/************************************************************
 *                WTSEnableChildSessions  (WTSAPI32.@)
 */
BOOL WINAPI WTSEnableChildSessions(BOOL enable)
{
    FIXME("Stub %d\n", enable);
    return TRUE;
}


/************************************************************
 *                WTSEnumerateProcessesExW  (WTSAPI32.@)
 */
BOOL WINAPI WTSEnumerateProcessesExW(HANDLE server, DWORD *level, DWORD session_id, WCHAR **info, DWORD *count)
{
    FIXME("Stub %p %p %d %p %p\n", server, level, session_id, info, count);
    if (count) *count = 0;
    return FALSE;
}

/************************************************************
 *                WTSEnumerateProcessesExA  (WTSAPI32.@)
 */
BOOL WINAPI WTSEnumerateProcessesExA(HANDLE server, DWORD *level, DWORD session_id, char **info, DWORD *count)
{
    FIXME("Stub %p %p %d %p %p\n", server, level, session_id, info, count);
    if (count) *count = 0;
    return FALSE;
}

/************************************************************
 *                WTSEnumerateProcessesA  (WTSAPI32.@)
 */
BOOL WINAPI WTSEnumerateProcessesA(HANDLE hServer, DWORD Reserved, DWORD Version,
    PWTS_PROCESS_INFOA* ppProcessInfo, DWORD* pCount)
{
    FIXME("Stub %p 0x%08x 0x%08x %p %p\n", hServer, Reserved, Version,
          ppProcessInfo, pCount);

    if (!ppProcessInfo || !pCount) return FALSE;

    *pCount = 0;
    *ppProcessInfo = NULL;

    return TRUE;
}

/************************************************************
 *                WTSEnumerateProcessesW  (WTSAPI32.@)
 */
BOOL WINAPI WTSEnumerateProcessesW(HANDLE hServer, DWORD Reserved, DWORD Version,
    PWTS_PROCESS_INFOW* ppProcessInfo, DWORD* pCount)
{
    WTS_PROCESS_INFOW *processInfo;
    SYSTEM_PROCESS_INFORMATION *spi;
    ULONG size = 0x4000;
    void *buf = NULL;
    NTSTATUS status;
    DWORD count;
    WCHAR *name;

    if (!ppProcessInfo || !pCount || Reserved != 0 || Version != 1)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    if (hServer != WTS_CURRENT_SERVER_HANDLE)
    {
        SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
        return FALSE;
    }

    do
    {
        size *= 2;
        HeapFree(GetProcessHeap(), 0, buf);
        buf = HeapAlloc(GetProcessHeap(), 0, size);
        if (!buf)
        {
            SetLastError(ERROR_OUTOFMEMORY);
            return FALSE;
        }
        status = NtQuerySystemInformation(SystemProcessInformation, buf, size, NULL);
    }
    while (status == STATUS_INFO_LENGTH_MISMATCH);

    if (status != STATUS_SUCCESS)
    {
        HeapFree(GetProcessHeap(), 0, buf);
        SetLastError(RtlNtStatusToDosError(status));
        return FALSE;
    }

    spi = buf;
    count = size = 0;
    for (;;)
    {
        size += sizeof(WTS_PROCESS_INFOW) + spi->ProcessName.Length + sizeof(WCHAR);
        count++;
        if (spi->NextEntryOffset == 0) break;
        spi = (SYSTEM_PROCESS_INFORMATION *)(((PCHAR)spi) + spi->NextEntryOffset);
    }

    processInfo = HeapAlloc(GetProcessHeap(), 0, size);
    if (!processInfo)
    {
        HeapFree(GetProcessHeap(), 0, buf);
        SetLastError(ERROR_OUTOFMEMORY);
        return FALSE;
    }
    name = (WCHAR *)&processInfo[count];

    *ppProcessInfo = processInfo;
    *pCount = count;

    spi = buf;
    while (count--)
    {
        processInfo->SessionId = 0;
        processInfo->ProcessId = HandleToUlong(spi->UniqueProcessId);
        processInfo->pProcessName = name;
        processInfo->pUserSid = NULL;
        memcpy( name, spi->ProcessName.Buffer, spi->ProcessName.Length );
        name[ spi->ProcessName.Length/sizeof(WCHAR) ] = 0;

        processInfo++;
        name += (spi->ProcessName.Length + sizeof(WCHAR))/sizeof(WCHAR);
        spi = (SYSTEM_PROCESS_INFORMATION *)(((PCHAR)spi) + spi->NextEntryOffset);
    }

    HeapFree(GetProcessHeap(), 0, buf);
    return TRUE;
}

/************************************************************
 *                WTSEnumerateServersA  (WTSAPI32.@)
 */
BOOL WINAPI WTSEnumerateServersA(LPSTR pDomainName, DWORD Reserved, DWORD Version, PWTS_SERVER_INFOA *ppServerInfo, DWORD *pCount)
{
    FIXME("Stub %s 0x%08x 0x%08x %p %p\n", debugstr_a(pDomainName), Reserved, Version, ppServerInfo, pCount);
    return FALSE;
}

/************************************************************
 *                WTSEnumerateServersW  (WTSAPI32.@)
 */
BOOL WINAPI WTSEnumerateServersW(LPWSTR pDomainName, DWORD Reserved, DWORD Version, PWTS_SERVER_INFOW *ppServerInfo, DWORD *pCount)
{
    FIXME("Stub %s 0x%08x 0x%08x %p %p\n", debugstr_w(pDomainName), Reserved, Version, ppServerInfo, pCount);
    return FALSE;
}


#ifdef __REACTOS__
/* Fills in what one session entry points to and returns the bytes it takes */
static
SIZE_T
WtsSessionStrings(
    _In_ HANDLE hServer,
    _In_ PSESSIONIDW Session,
    _Out_opt_ PWINSTATIONINFORMATION Information)
{
    WINSTATIONINFORMATION Info;
    ULONG Length;

    RtlZeroMemory(&Info, sizeof(Info));
    WinStationQueryInformationW(hServer, Session->SessionId, WinStationInformation, &Info, sizeof(Info), &Length);
    if (Information)
        *Information = Info;

    return (wcslen(Session->WinStationName) + wcslen(Info.UserName) + wcslen(Info.Domain) + 3) * sizeof(WCHAR);
}

static
PWSTR
WtsAppendString(
    _Inout_ PWSTR *Cursor,
    _In_ PCWSTR Source)
{
    PWSTR Start = *Cursor;
    SIZE_T Length = wcslen(Source) + 1;

    memcpy(Start, Source, Length * sizeof(WCHAR));
    *Cursor += Length;
    return Start;
}
#endif

/************************************************************
 *                WTSEnumerateEnumerateSessionsExW  (WTSAPI32.@)
 */
#ifdef __REACTOS__
BOOL WINAPI WTSEnumerateSessionsExW(HANDLE server, DWORD *level, DWORD filter, WTS_SESSION_INFO_1W **info, DWORD *count)
{
    WINSTATIONINFORMATION Information;
    PWTS_SESSION_INFO_1W Entries;
    PSESSIONIDW Ids = NULL;
    ULONG Total = 0, Index;
    SIZE_T Size;
    PWSTR Cursor;

    if (!level || *level != 1 || filter || !info || !count)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    *info = NULL;
    *count = 0;

    if (!WinStationEnumerateW(server, &Ids, &Total))
        return FALSE;

    Size = max(Total, 1) * sizeof(*Entries);
    for (Index = 0; Index < Total; Index++)
        Size += WtsSessionStrings(server, &Ids[Index], NULL);

    Entries = LocalAlloc(LMEM_ZEROINIT, Size);
    if (!Entries)
    {
        WinStationFreeMemory(Ids);
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }

    Cursor = (PWSTR)&Entries[max(Total, 1)];
    for (Index = 0; Index < Total; Index++)
    {
        WtsSessionStrings(server, &Ids[Index], &Information);
        Entries[Index].ExecEnvId = Ids[Index].SessionId;
        Entries[Index].SessionId = Ids[Index].SessionId;
        Entries[Index].State = (WTS_CONNECTSTATE_CLASS)Ids[Index].State;
        Entries[Index].pSessionName = WtsAppendString(&Cursor, Ids[Index].WinStationName);
        Entries[Index].pUserName = WtsAppendString(&Cursor, Information.UserName);
        Entries[Index].pDomainName = WtsAppendString(&Cursor, Information.Domain);
    }

    WinStationFreeMemory(Ids);

    *info = Entries;
    *count = Total;
    return TRUE;
}
#else
BOOL WINAPI WTSEnumerateSessionsExW(HANDLE server, DWORD *level, DWORD filter, WTS_SESSION_INFO_1W* info, DWORD *count)
{
    FIXME("Stub %p %p %d %p %p\n", server, level, filter, info, count);
    if (count) *count = 0;
    return FALSE;
}
#endif

/************************************************************
 *                WTSEnumerateEnumerateSessionsExA  (WTSAPI32.@)
 */
#ifdef __REACTOS__
BOOL WINAPI WTSEnumerateSessionsExA(HANDLE server, DWORD *level, DWORD filter, WTS_SESSION_INFO_1A **info, DWORD *count)
{
    PWTS_SESSION_INFO_1W Wide = NULL;
    PWTS_SESSION_INFO_1A Entries;
    DWORD Total = 0, Index;
    SIZE_T Size;
    PSTR Cursor;

    if (!info || !count)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    *info = NULL;
    *count = 0;

    if (!WTSEnumerateSessionsExW(server, level, filter, &Wide, &Total))
        return FALSE;

    Size = max(Total, 1) * sizeof(*Entries);
    for (Index = 0; Index < Total; Index++)
    {
        Size += WideCharToMultiByte(CP_ACP, 0, Wide[Index].pSessionName, -1, NULL, 0, NULL, NULL);
        Size += WideCharToMultiByte(CP_ACP, 0, Wide[Index].pUserName, -1, NULL, 0, NULL, NULL);
        Size += WideCharToMultiByte(CP_ACP, 0, Wide[Index].pDomainName, -1, NULL, 0, NULL, NULL);
    }

    Entries = LocalAlloc(LMEM_ZEROINIT, Size);
    if (!Entries)
    {
        WTSFreeMemory(Wide);
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }

    Cursor = (PSTR)&Entries[max(Total, 1)];
    for (Index = 0; Index < Total; Index++)
    {
        Entries[Index].ExecEnvId = Wide[Index].ExecEnvId;
        Entries[Index].SessionId = Wide[Index].SessionId;
        Entries[Index].State = Wide[Index].State;
        Entries[Index].pSessionName = Cursor;
        Cursor += WideCharToMultiByte(CP_ACP, 0, Wide[Index].pSessionName, -1, Cursor, (int)(Size - (Cursor - (PSTR)Entries)), NULL, NULL);
        Entries[Index].pUserName = Cursor;
        Cursor += WideCharToMultiByte(CP_ACP, 0, Wide[Index].pUserName, -1, Cursor, (int)(Size - (Cursor - (PSTR)Entries)), NULL, NULL);
        Entries[Index].pDomainName = Cursor;
        Cursor += WideCharToMultiByte(CP_ACP, 0, Wide[Index].pDomainName, -1, Cursor, (int)(Size - (Cursor - (PSTR)Entries)), NULL, NULL);
    }

    WTSFreeMemory(Wide);

    *info = Entries;
    *count = Total;
    return TRUE;
}
#else
BOOL WINAPI WTSEnumerateSessionsExA(HANDLE server, DWORD *level, DWORD filter, WTS_SESSION_INFO_1A* info, DWORD *count)
{
    FIXME("Stub %p %p %d %p %p\n", server, level, filter, info, count);
    if (count) *count = 0;
    return FALSE;
}
#endif

/************************************************************
 *                WTSEnumerateEnumerateSessionsA  (WTSAPI32.@)
 */
BOOL WINAPI WTSEnumerateSessionsA(HANDLE hServer, DWORD Reserved, DWORD Version,
    PWTS_SESSION_INFOA* ppSessionInfo, DWORD* pCount)
{
#ifdef __REACTOS__
    PWTS_SESSION_INFOW Wide = NULL;
    PWTS_SESSION_INFOA Entries;
    DWORD Total = 0, Index;
    SIZE_T Size;
    PSTR Cursor;

    if (Reserved || Version != 1)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    if (!ppSessionInfo || !pCount)
    {
        SetLastError(ERROR_INVALID_USER_BUFFER);
        return FALSE;
    }

    *ppSessionInfo = NULL;
    *pCount = 0;

    if (!WTSEnumerateSessionsW(hServer, Reserved, Version, &Wide, &Total))
        return FALSE;

    Size = Total * sizeof(*Entries);
    for (Index = 0; Index < Total; Index++)
        Size += WideCharToMultiByte(CP_ACP, 0, Wide[Index].pWinStationName, -1, NULL, 0, NULL, NULL);

    Entries = LocalAlloc(LMEM_ZEROINIT, Size);
    if (!Entries)
    {
        WTSFreeMemory(Wide);
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }

    Cursor = (PSTR)&Entries[Total];
    for (Index = 0; Index < Total; Index++)
    {
        Entries[Index].SessionId = Wide[Index].SessionId;
        Entries[Index].State = Wide[Index].State;
        Entries[Index].pWinStationName = Cursor;
        Cursor += WideCharToMultiByte(CP_ACP, 0, Wide[Index].pWinStationName, -1, Cursor, (int)(Size - (Cursor - (PSTR)Entries)), NULL, NULL);
    }

    WTSFreeMemory(Wide);

    *ppSessionInfo = Entries;
    *pCount = Total;
    return TRUE;
#else
    static int once;

    if (!once++) FIXME("Stub %p 0x%08x 0x%08x %p %p\n", hServer, Reserved, Version,
          ppSessionInfo, pCount);

    if (!ppSessionInfo || !pCount) return FALSE;

    *pCount = 0;
    *ppSessionInfo = NULL;

    return TRUE;
#endif
}

/************************************************************
 *                WTSEnumerateEnumerateSessionsW  (WTSAPI32.@)
 */
BOOL WINAPI WTSEnumerateSessionsW(HANDLE hServer, DWORD Reserved, DWORD Version,
    PWTS_SESSION_INFOW* ppSessionInfo, DWORD* pCount)
{
#ifdef __REACTOS__
    PWTS_SESSION_INFOW Entries;
    PSESSIONIDW Ids = NULL;
    ULONG Total = 0, Index;
    SIZE_T Size;
    PWSTR Cursor;

    if (Reserved || Version != 1)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    if (!ppSessionInfo || !pCount)
    {
        SetLastError(ERROR_INVALID_USER_BUFFER);
        return FALSE;
    }

    *ppSessionInfo = NULL;
    *pCount = 0;

    if (!WinStationEnumerateW(hServer, &Ids, &Total))
        return FALSE;

    if (!Ids || !Total)
    {
        WinStationFreeMemory(Ids);
        SetLastError(ERROR_NO_MORE_ITEMS);
        return FALSE;
    }

    /* The names live right behind the array, in the same block */
    Size = Total * sizeof(*Entries);
    for (Index = 0; Index < Total; Index++)
        Size += (wcslen(Ids[Index].WinStationName) + 1) * sizeof(WCHAR);

    Entries = LocalAlloc(LMEM_ZEROINIT, Size);
    if (!Entries)
    {
        WinStationFreeMemory(Ids);
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }

    Cursor = (PWSTR)&Entries[Total];
    for (Index = 0; Index < Total; Index++)
    {
        Entries[Index].SessionId = Ids[Index].SessionId;
        Entries[Index].State = (WTS_CONNECTSTATE_CLASS)Ids[Index].State;
        Entries[Index].pWinStationName = WtsAppendString(&Cursor, Ids[Index].WinStationName);
    }

    WinStationFreeMemory(Ids);

    *ppSessionInfo = Entries;
    *pCount = Total;
    return TRUE;
#else
    FIXME("Stub %p 0x%08x 0x%08x %p %p\n", hServer, Reserved, Version,
          ppSessionInfo, pCount);

    if (!ppSessionInfo || !pCount) return FALSE;

    *pCount = 0;
    *ppSessionInfo = NULL;

    return TRUE;
#endif
}

/************************************************************
 *                WTSFreeMemory (WTSAPI32.@)
 */
void WINAPI WTSFreeMemory(PVOID pMemory)
{
#ifdef __REACTOS__
    if (pMemory)
        LocalFree(pMemory);
#else
    heap_free(pMemory);
#endif
}

/************************************************************
 *                WTSFreeMemoryExA (WTSAPI32.@)
 */
BOOL WINAPI WTSFreeMemoryExA(WTS_TYPE_CLASS type, void *ptr, ULONG nmemb)
{
    TRACE("%d %p %d\n", type, ptr, nmemb);
#ifdef __REACTOS__
    WTSFreeMemory(ptr);
#else
    heap_free(ptr);
#endif
    return TRUE;
}

/************************************************************
 *                WTSFreeMemoryExW (WTSAPI32.@)
 */
BOOL WINAPI WTSFreeMemoryExW(WTS_TYPE_CLASS type, void *ptr, ULONG nmemb)
{
    TRACE("%d %p %d\n", type, ptr, nmemb);
#ifdef __REACTOS__
    WTSFreeMemory(ptr);
#else
    heap_free(ptr);
#endif
    return TRUE;
}


/************************************************************
 *                WTSLogoffSession (WTSAPI32.@)
 */
BOOL WINAPI WTSLogoffSession(HANDLE hserver, DWORD session_id, BOOL bwait)
{
#ifdef __REACTOS__
    return WinStationReset(hserver, session_id, (BOOLEAN)(bwait != FALSE));
#else
    FIXME("(%p, 0x%x, %d): stub\n", hserver, session_id, bwait);
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
#endif
}


/************************************************************
 *                WTSOpenServerExW (WTSAPI32.@)
 */
HANDLE WINAPI WTSOpenServerExW(WCHAR *server_name)
{
#ifdef __REACTOS__
    return WinStationOpenServerW(server_name);
#else
    FIXME("(%s) stub\n", debugstr_w(server_name));
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return NULL;
#endif
}

/************************************************************
 *                WTSOpenServerExA (WTSAPI32.@)
 */
HANDLE WINAPI WTSOpenServerExA(char *server_name)
{
#ifdef __REACTOS__
    return WTSOpenServerA(server_name);
#else
    FIXME("(%s) stub\n", debugstr_a(server_name));
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return NULL;
#endif
}

/************************************************************
 *                WTSOpenServerA (WTSAPI32.@)
 */
HANDLE WINAPI WTSOpenServerA(LPSTR pServerName)
{
#ifdef __REACTOS__
    WCHAR *name = NULL;
    HANDLE server;
    int length;

    if (pServerName)
    {
        length = MultiByteToWideChar(CP_ACP, 0, pServerName, -1, NULL, 0);
        name = LocalAlloc(LMEM_FIXED, length * sizeof(WCHAR));
        if (!name)
        {
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return NULL;
        }
        MultiByteToWideChar(CP_ACP, 0, pServerName, -1, name, length);
    }

    server = WinStationOpenServerW(name);
    LocalFree(name);
    return server;
#else
    FIXME("(%s) stub\n", debugstr_a(pServerName));
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return NULL;
#endif
}

/************************************************************
 *                WTSOpenServerW (WTSAPI32.@)
 */
HANDLE WINAPI WTSOpenServerW(LPWSTR pServerName)
{
#ifdef __REACTOS__
    return WinStationOpenServerW(pServerName);
#else
    FIXME("(%s) stub\n", debugstr_w(pServerName));
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return NULL;
#endif
}

#ifdef __REACTOS__
/* Answers the classes WinStationInformation carries, the way Windows does */
static
BOOL
WtsQueryFromWinStation(
    _In_ HANDLE hServer,
    _In_ DWORD SessionId,
    _In_ WTS_INFO_CLASS WTSInfoClass,
    _Out_ LPWSTR *Buffer,
    _Out_ DWORD *BytesReturned)
{
    WINSTATIONINFORMATION Information;
    PCWSTR Source;
    ULONG Length;
    SIZE_T Size;
    PVOID Output;

    RtlZeroMemory(&Information, sizeof(Information));
    if (!WinStationQueryInformationW(hServer,
                                     SessionId,
                                     WinStationInformation,
                                     &Information,
                                     sizeof(Information),
                                     &Length))
    {
        return FALSE;
    }

    switch (WTSInfoClass)
    {
        case WTSConnectState:
            Output = LocalAlloc(LMEM_ZEROINIT, sizeof(DWORD));
            if (!Output)
            {
                SetLastError(ERROR_NOT_ENOUGH_MEMORY);
                return FALSE;
            }
            *(PDWORD)Output = Information.ConnectState;
            *Buffer = Output;
            *BytesReturned = sizeof(DWORD);
            return TRUE;

        case WTSUserName:
            Source = Information.UserName;
            break;

        case WTSWinStationName:
            Source = Information.WinStationName;
            break;

        default:
            Source = Information.Domain;
            break;
    }

    Size = (wcslen(Source) + 1) * sizeof(WCHAR);
    Output = LocalAlloc(LMEM_ZEROINIT, Size);
    if (!Output)
    {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }

    memcpy(Output, Source, Size);
    *Buffer = Output;
    *BytesReturned = (DWORD)Size;
    return TRUE;
}

/* Hands out a LocalAlloc copy the caller frees with WTSFreeMemory */
static
BOOL
WtsReturnCopy(
    _In_reads_bytes_(Size) const VOID *Source,
    _In_ DWORD Size,
    _Out_ LPWSTR *Buffer,
    _Out_ DWORD *BytesReturned)
{
    PVOID Output;

    Output = LocalAlloc(LMEM_ZEROINIT, Size);
    if (!Output)
    {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }

    memcpy(Output, Source, Size);
    *Buffer = Output;
    *BytesReturned = Size;
    return TRUE;
}

static
BOOL
WtsReturnString(
    _In_ PCWSTR Source,
    _Out_ LPWSTR *Buffer,
    _Out_ DWORD *BytesReturned)
{
    return WtsReturnCopy(Source, (DWORD)((wcslen(Source) + 1) * sizeof(WCHAR)), Buffer, BytesReturned);
}

/* Address families of WINSTATIONCLIENTW, same values as AF_* */
#define WTS_FAMILY_UNSPEC   0
#define WTS_FAMILY_INET     2
#define WTS_FAMILY_IPX      6
#define WTS_FAMILY_INET6    23

/* Turns the address text of the client data into the binary form */
static
VOID
WtsParseClientAddress(
    _Inout_ PWINSTATIONCLIENTW Client,
    _Out_ PWTS_CLIENT_ADDRESS Address)
{
    PCWSTR Text = Client->ClientAddress;
    USHORT Part[4] = {0};
    USHORT Digit;
    ULONG Index;

    RtlZeroMemory(Address, sizeof(*Address));
    Address->AddressFamily = Client->ClientAddressFamily;
    Client->ClientAddress[CLIENTADDRESS_LENGTH] = UNICODE_NULL;

    switch (Address->AddressFamily)
    {
        case WTS_FAMILY_UNSPEC:
            WideCharToMultiByte(CP_ACP, 0, Text, -1, (LPSTR)Address->Address,
                                sizeof(Address->Address), NULL, NULL);
            break;

        case WTS_FAMILY_INET:
            swscanf(Text, L"%hu.%hu.%hu.%hu", &Part[0], &Part[1], &Part[2], &Part[3]);
            for (Index = 0; Index < 4; Index++)
                Address->Address[2 + Index] = (BYTE)Part[Index];
            break;

        case WTS_FAMILY_IPX:
            _wcsupr(Client->ClientAddress);
            for (Index = 0; Index < 10 && *Text; Index++)
            {
                if (*Text == L':')
                    Text++;
                Digit = 0;
                swscanf(Text, L"%2hX", &Digit);
                Address->Address[Index] = (BYTE)Digit;
                Text += 2;
            }
            break;

        case WTS_FAMILY_INET6:
        {
            /* Here the text field holds the eight address words */
            const USHORT *Words = (const USHORT *)Client->ClientAddress;

            for (Index = 0; Index < 8; Index++)
            {
                Address->Address[2 + Index * 2] = HIBYTE(Words[Index]);
                Address->Address[3 + Index * 2] = LOBYTE(Words[Index]);
            }
            break;
        }

        default:
            break;
    }
}

/* The client classes come from WinStationClient, served by TermService */
static
BOOL
WtsQueryClientData(
    _In_ HANDLE hServer,
    _In_ DWORD SessionId,
    _In_ WTS_INFO_CLASS WTSInfoClass,
    _Out_ LPWSTR *Buffer,
    _Out_ DWORD *BytesReturned)
{
    PWINSTATIONCLIENTW Client;
    WTS_CLIENT_ADDRESS Address;
    WTS_CLIENT_DISPLAY Display;
    ULONG Length;
    BOOL Result;

    Client = LocalAlloc(LMEM_ZEROINIT, sizeof(*Client));
    if (!Client)
    {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }

    if (!WinStationQueryInformationW(hServer,
                                     SessionId,
                                     WinStationClient,
                                     Client,
                                     sizeof(*Client),
                                     &Length))
    {
        LocalFree(Client);
        return FALSE;
    }

    switch (WTSInfoClass)
    {
        case WTSClientBuildNumber:
            Result = WtsReturnCopy(&Client->ClientBuildNumber, sizeof(ULONG), Buffer, BytesReturned);
            break;

        case WTSClientName:
            Result = WtsReturnString(Client->ClientName, Buffer, BytesReturned);
            break;

        case WTSClientDirectory:
            Result = WtsReturnString(Client->ClientDirectory, Buffer, BytesReturned);
            break;

        case WTSClientProductId:
            Result = WtsReturnCopy(&Client->ClientProductId, sizeof(USHORT), Buffer, BytesReturned);
            break;

        case WTSClientHardwareId:
            Result = WtsReturnCopy(&Client->ClientHardwareId, sizeof(ULONG), Buffer, BytesReturned);
            break;

        case WTSClientAddress:
            WtsParseClientAddress(Client, &Address);
            Result = WtsReturnCopy(&Address, sizeof(Address), Buffer, BytesReturned);
            break;

        case WTSClientDisplay:
            Display.HorizontalResolution = Client->HRes;
            Display.VerticalResolution = Client->VRes;
            Display.ColorDepth = Client->ColorDepth;
            Result = WtsReturnCopy(&Display, sizeof(Display), Buffer, BytesReturned);
            break;

        default:
            Result = WtsReturnCopy(&Client->ProtocolType, sizeof(USHORT), Buffer, BytesReturned);
            break;
    }

    SecureZeroMemory(Client, sizeof(*Client));
    LocalFree(Client);
    return Result;
}
#endif

/************************************************************
 *                WTSQuerySessionInformationA  (WTSAPI32.@)
 */
BOOL WINAPI WTSQuerySessionInformationA(
    HANDLE hServer,
    DWORD SessionId,
    WTS_INFO_CLASS WTSInfoClass,
    LPSTR* Buffer,
    DWORD* BytesReturned)
{
#ifdef __REACTOS__
    const size_t wcsErrorCode = -1;
    LPWSTR buffer = NULL;
    LPSTR ansiBuffer = NULL;
    DWORD bytesReturned = 0;
    BOOL result = FALSE;
    size_t len;

    if (!BytesReturned || !Buffer)
    {
        SetLastError(ERROR_INVALID_USER_BUFFER);
        return FALSE;
    }

    if (!WTSQuerySessionInformationW(hServer, SessionId, WTSInfoClass, &buffer, &bytesReturned))
    {
        ansiBuffer = (LPSTR)buffer;
        *Buffer = ansiBuffer;
        *BytesReturned = bytesReturned;
        return FALSE;
    }

    switch (WTSInfoClass)
    {
        case WTSInitialProgram:
        case WTSApplicationName:
        case WTSWorkingDirectory:
        case WTSOEMId:
        case WTSUserName:
        case WTSWinStationName:
        case WTSDomainName:
        case WTSClientName:
        case WTSClientDirectory:
        {
            len = wcstombs(NULL, buffer, 0);
            if (len != wcsErrorCode)
            {
                len++;
                ansiBuffer = LocalAlloc(LMEM_ZEROINIT, len);
                if (ansiBuffer && (wcstombs(ansiBuffer, buffer, len) != wcsErrorCode))
                {
                    result = TRUE;
                    bytesReturned = len;
                }
            }
            WTSFreeMemory(buffer);
            break;
        }

        default:
        {
            result = TRUE;
            ansiBuffer = (LPSTR)buffer;
            break;
        }
    }

    *Buffer = ansiBuffer;
    *BytesReturned = bytesReturned;

    return result;
#else
    /* FIXME: Forward request to winsta.dll::WinStationQueryInformationA */
    FIXME("Stub %p 0x%08x %d %p %p\n", hServer, SessionId, WTSInfoClass,
        Buffer, BytesReturned);

    return FALSE;
#endif
}

/************************************************************
 *                WTSQuerySessionInformationW  (WTSAPI32.@)
 */
BOOL WINAPI WTSQuerySessionInformationW(
    HANDLE hServer,
    DWORD SessionId,
    WTS_INFO_CLASS WTSInfoClass,
    LPWSTR* Buffer,
    DWORD* BytesReturned)
{
#ifdef __REACTOS__
    if (!BytesReturned || !Buffer)
    {
        SetLastError(ERROR_INVALID_USER_BUFFER);
        return FALSE;
    }

#if (NTDDI_VERSION >= NTDDI_WS08)
    if (WTSInfoClass > WTSIsRemoteSession)
#else
    if (WTSInfoClass > WTSClientProtocolType)
#endif
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    if (WTSInfoClass == WTSUserName ||
        WTSInfoClass == WTSWinStationName ||
        WTSInfoClass == WTSDomainName ||
        WTSInfoClass == WTSConnectState)
    {
        if (WtsQueryFromWinStation(hServer, SessionId, WTSInfoClass, Buffer, BytesReturned))
            return TRUE;

        /* Without a session manager only the own session is answered, as before */
        if (GetLastError() != RPC_S_SERVER_UNAVAILABLE ||
            hServer != WTS_CURRENT_SERVER_HANDLE ||
            (SessionId != WTS_CURRENT_SESSION && SessionId != NtCurrentTeb()->Peb->SessionId) ||
            WTSInfoClass == WTSWinStationName ||
            WTSInfoClass == WTSDomainName)
        {
            return FALSE;
        }
    }

    if (WTSInfoClass >= WTSClientBuildNumber && WTSInfoClass <= WTSClientProtocolType)
        return WtsQueryClientData(hServer, SessionId, WTSInfoClass, Buffer, BytesReturned);

    switch (WTSInfoClass)
    {
        case WTSSessionId:
        {
            const DWORD size = sizeof(ULONG);
            ULONG* output = LocalAlloc(LMEM_ZEROINIT, size);
            if (!output)
            {
                SetLastError(ERROR_NOT_ENOUGH_MEMORY);
                return FALSE;
            }

            *output = (SessionId == WTS_CURRENT_SESSION) ? NtCurrentTeb()->Peb->SessionId : SessionId;
            *Buffer = (LPWSTR)output;
            *BytesReturned = size;
            return TRUE;
        }

        case WTSUserName:
        {
            WCHAR* username;
            DWORD count = 0;

            GetUserNameW(NULL, &count);
            if (GetLastError() != ERROR_INSUFFICIENT_BUFFER)
                return FALSE;
            username = LocalAlloc(LMEM_FIXED, count * sizeof(WCHAR));
            if (!username)
            {
                SetLastError(ERROR_NOT_ENOUGH_MEMORY);
                return FALSE;
            }

            GetUserNameW(username, &count);
            *Buffer = username;
            *BytesReturned = count * sizeof(WCHAR);
            return TRUE;
        }

        case WTSConnectState:
        {
            const DWORD size = sizeof(DWORD);
            WCHAR* output = LocalAlloc(LMEM_ZEROINIT, size);
            if (!output)
            {
                SetLastError(ERROR_NOT_ENOUGH_MEMORY);
                return FALSE;
            }

            *Buffer = output;
            *BytesReturned = size;
            return TRUE;
        }

#if (NTDDI_VERSION >= NTDDI_WS08)
        case WTSIdleTime:
        case WTSLogonTime:
        case WTSIncomingBytes:
        case WTSOutgoingBytes:
        case WTSIncomingFrames:
        case WTSOutgoingFrames:
        {
            SetLastError(ERROR_NOT_SUPPORTED);
            return FALSE;
        }
#endif /* (NTDDI_VERSION >= NTDDI_WS08) */

        default:
        {
            if (BytesReturned)
                *BytesReturned = 0;

            break;
        }
    }

    /* FIXME: Forward request to winsta.dll::WinStationQueryInformationW */
    FIXME("Stub %p 0x%08x %d %p %p\n", hServer, SessionId, WTSInfoClass,
        Buffer, BytesReturned);

    return FALSE;
#else
    /* FIXME: Forward request to winsta.dll::WinStationQueryInformationW */
    FIXME("Stub %p 0x%08x %d %p %p\n", hServer, SessionId, WTSInfoClass,
        Buffer, BytesReturned);

    if (WTSInfoClass == WTSUserName)
    {
        WCHAR *username;
        DWORD count = 0;

        GetUserNameW(NULL, &count);
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) return FALSE;
        if (!(username = heap_alloc(count * sizeof(WCHAR)))) return FALSE;
        GetUserNameW(username, &count);
        *Buffer = username;
        *BytesReturned = count * sizeof(WCHAR);
        return TRUE;
    }
    return FALSE;
#endif
}

/************************************************************
 *                WTSQueryUserToken (WTSAPI32.@)
 */
BOOL WINAPI WTSQueryUserToken(ULONG session_id, PHANDLE token)
{
    FIXME("%u %p semi-stub!\n", session_id, token);

    if (!token)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    return DuplicateHandle(GetCurrentProcess(), GetCurrentProcessToken(),
                           GetCurrentProcess(), token,
                           0, FALSE, DUPLICATE_SAME_ACCESS);
}

/************************************************************
 *                WTSQueryUserConfigA (WTSAPI32.@)
 */
BOOL WINAPI WTSQueryUserConfigA(LPSTR pServerName, LPSTR pUserName, WTS_CONFIG_CLASS WTSConfigClass, LPSTR *ppBuffer, DWORD *pBytesReturned)
{
   FIXME("Stub (%s) (%s) 0x%08x %p %p\n", debugstr_a(pServerName), debugstr_a(pUserName), WTSConfigClass,
        ppBuffer, pBytesReturned);
   return FALSE;
}

/************************************************************
 *                WTSQueryUserConfigW (WTSAPI32.@)
 */
BOOL WINAPI WTSQueryUserConfigW(LPWSTR pServerName, LPWSTR pUserName, WTS_CONFIG_CLASS WTSConfigClass, LPWSTR *ppBuffer, DWORD *pBytesReturned)
{
   FIXME("Stub (%s) (%s) 0x%08x %p %p\n", debugstr_w(pServerName), debugstr_w(pUserName), WTSConfigClass,
        ppBuffer, pBytesReturned);
   return FALSE;
}


/************************************************************
 *                WTSRegisterSessionNotification (WTSAPI32.@)
 */
BOOL WINAPI WTSRegisterSessionNotification(HWND hWnd, DWORD dwFlags)
{
    FIXME("Stub %p 0x%08x\n", hWnd, dwFlags);
    return TRUE;
}

/************************************************************
 *                WTSRegisterSessionNotificationEx (WTSAPI32.@)
 */
BOOL WINAPI WTSRegisterSessionNotificationEx(HANDLE hServer, HWND hWnd, DWORD dwFlags)
{
    FIXME("Stub %p %p 0x%08x\n", hServer, hWnd, dwFlags);
    return FALSE;
}


/************************************************************
 *                WTSSendMessageA (WTSAPI32.@)
 */
BOOL WINAPI WTSSendMessageA(HANDLE hServer, DWORD SessionId, LPSTR pTitle, DWORD TitleLength, LPSTR pMessage,
   DWORD MessageLength, DWORD Style, DWORD Timeout, DWORD *pResponse, BOOL bWait)
{
   FIXME("Stub %p 0x%08x (%s) %d (%s) %d 0x%08x %d %p %d\n", hServer, SessionId, debugstr_a(pTitle), TitleLength, debugstr_a(pMessage), MessageLength, Style, Timeout, pResponse, bWait);
   return FALSE;
}

/************************************************************
 *                WTSSendMessageW (WTSAPI32.@)
 */
BOOL WINAPI WTSSendMessageW(HANDLE hServer, DWORD SessionId, LPWSTR pTitle, DWORD TitleLength, LPWSTR pMessage,
   DWORD MessageLength, DWORD Style, DWORD Timeout, DWORD *pResponse, BOOL bWait)
{
   FIXME("Stub %p 0x%08x (%s) %d (%s) %d 0x%08x %d %p %d\n", hServer, SessionId, debugstr_w(pTitle), TitleLength, debugstr_w(pMessage), MessageLength, Style, Timeout, pResponse, bWait);
   return FALSE;
}

/************************************************************
 *                WTSSetUserConfigA (WTSAPI32.@)
 */
BOOL WINAPI WTSSetUserConfigA(LPSTR pServerName, LPSTR pUserName, WTS_CONFIG_CLASS WTSConfigClass, LPSTR pBuffer, DWORD DataLength)
{
   FIXME("Stub (%s) (%s) 0x%08x %p %d\n", debugstr_a(pServerName), debugstr_a(pUserName), WTSConfigClass,pBuffer, DataLength);
   return FALSE;
}

/************************************************************
 *                WTSSetUserConfigW (WTSAPI32.@)
 */
BOOL WINAPI WTSSetUserConfigW(LPWSTR pServerName, LPWSTR pUserName, WTS_CONFIG_CLASS WTSConfigClass, LPWSTR pBuffer, DWORD DataLength)
{
   FIXME("Stub (%s) (%s) 0x%08x %p %d\n", debugstr_w(pServerName), debugstr_w(pUserName), WTSConfigClass,pBuffer, DataLength);
   return FALSE;
}

/************************************************************
 *                WTSShutdownSystem (WTSAPI32.@)
 */
BOOL WINAPI WTSShutdownSystem(HANDLE hServer, DWORD ShutdownFlag)
{
   FIXME("Stub %p 0x%08x\n", hServer,ShutdownFlag);
   return FALSE;
}

/************************************************************
 *                WTSStartRemoteControlSessionA (WTSAPI32.@)
 */
BOOL WINAPI WTSStartRemoteControlSessionA(LPSTR pTargetServerName, ULONG TargetLogonId, BYTE HotkeyVk, USHORT HotkeyModifiers)
{
   FIXME("Stub (%s) %d %d %d\n", debugstr_a(pTargetServerName), TargetLogonId, HotkeyVk, HotkeyModifiers);
   return FALSE;
}

/************************************************************
 *                WTSStartRemoteControlSessionW (WTSAPI32.@)
 */
BOOL WINAPI WTSStartRemoteControlSessionW(LPWSTR pTargetServerName, ULONG TargetLogonId, BYTE HotkeyVk, USHORT HotkeyModifiers)
{
   FIXME("Stub (%s) %d %d %d\n", debugstr_w(pTargetServerName), TargetLogonId, HotkeyVk, HotkeyModifiers);
   return FALSE;
}

/************************************************************
 *                WTSStopRemoteControlSession (WTSAPI32.@)
 */
BOOL WINAPI WTSStopRemoteControlSession(ULONG LogonId)
{
   FIXME("Stub %d\n",  LogonId);
   return FALSE;
}

/************************************************************
 *                WTSTerminateProcess (WTSAPI32.@)
 */
BOOL WINAPI WTSTerminateProcess(HANDLE hServer, DWORD ProcessId, DWORD ExitCode)
{
   FIXME("Stub %p %d %d\n", hServer, ProcessId, ExitCode);
   return FALSE;
}

/************************************************************
 *                WTSUnRegisterSessionNotification (WTSAPI32.@)
 */
BOOL WINAPI WTSUnRegisterSessionNotification(HWND hWnd)
{
    FIXME("Stub %p\n", hWnd);
    return FALSE;
}

/************************************************************
 *                WTSUnRegisterSessionNotification (WTSAPI32.@)
 */
BOOL WINAPI WTSUnRegisterSessionNotificationEx(HANDLE hServer, HWND hWnd)
{
    FIXME("Stub %p %p\n", hServer, hWnd);
    return FALSE;
}


/************************************************************
 *                WTSVirtualChannelClose (WTSAPI32.@)
 */
BOOL WINAPI WTSVirtualChannelClose(HANDLE hChannelHandle)
{
   FIXME("Stub %p\n", hChannelHandle);
   return FALSE;
}

/************************************************************
 *                WTSVirtualChannelOpen (WTSAPI32.@)
 */
HANDLE WINAPI WTSVirtualChannelOpen(HANDLE hServer, DWORD SessionId, LPSTR pVirtualName)
{
   FIXME("Stub %p %d (%s)\n", hServer, SessionId, debugstr_a(pVirtualName));
   return NULL;
}

/************************************************************
 *                WTSVirtualChannelOpen (WTSAPI32.@)
 */
HANDLE WINAPI WTSVirtualChannelOpenEx(DWORD SessionId, LPSTR pVirtualName, DWORD flags)
{
   FIXME("Stub %d (%s) %d\n",  SessionId, debugstr_a(pVirtualName), flags);
   return NULL;
}

/************************************************************
 *                WTSVirtualChannelPurgeInput (WTSAPI32.@)
 */
BOOL WINAPI WTSVirtualChannelPurgeInput(HANDLE hChannelHandle)
{
   FIXME("Stub %p\n", hChannelHandle);
   return FALSE;
}

/************************************************************
 *                WTSVirtualChannelPurgeOutput (WTSAPI32.@)
 */
BOOL WINAPI WTSVirtualChannelPurgeOutput(HANDLE hChannelHandle)
{
   FIXME("Stub %p\n", hChannelHandle);
   return FALSE;
}


/************************************************************
 *                WTSVirtualChannelQuery (WTSAPI32.@)
 */
BOOL WINAPI WTSVirtualChannelQuery(HANDLE hChannelHandle, WTS_VIRTUAL_CLASS WtsVirtualClass, PVOID *ppBuffer, DWORD *pBytesReturned)
{
   FIXME("Stub %p %d %p %p\n", hChannelHandle, WtsVirtualClass, ppBuffer, pBytesReturned);
   return FALSE;
}

/************************************************************
 *                WTSVirtualChannelRead (WTSAPI32.@)
 */
BOOL WINAPI WTSVirtualChannelRead(HANDLE hChannelHandle, ULONG TimeOut, PCHAR Buffer, ULONG BufferSize, PULONG pBytesRead)
{
   FIXME("Stub %p %d %p %d %p\n", hChannelHandle, TimeOut, Buffer, BufferSize, pBytesRead);
   return FALSE;
}

/************************************************************
 *                WTSVirtualChannelWrite (WTSAPI32.@)
 */
BOOL WINAPI WTSVirtualChannelWrite(HANDLE hChannelHandle, PCHAR Buffer, ULONG Length, PULONG pBytesWritten)
{
   FIXME("Stub %p %p %d %p\n", hChannelHandle, Buffer, Length, pBytesWritten);
   return FALSE;
}

/************************************************************
 *                WTSWaitSystemEvent (WTSAPI32.@)
 */
BOOL WINAPI WTSWaitSystemEvent(HANDLE hServer, DWORD Mask, DWORD* Flags)
{
    /* FIXME: Forward request to winsta.dll::WinStationWaitSystemEvent */
    FIXME("Stub %p 0x%08x %p\n", hServer, Mask, Flags);
    return FALSE;
}
