/*
 * PROJECT:     ReactOS Services
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Query/Set the required privileges of a service
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "sc.h"

BOOL
QueryPrivileges(
    _In_ LPCTSTR ServiceName)
{
    SC_HANDLE hManager = NULL;
    SC_HANDLE hService = NULL;
    LPSERVICE_REQUIRED_PRIVILEGES_INFO pInfo = NULL;
    DWORD cbBytesNeeded = 0;
    LPCTSTR pszName;
    BOOL bResult = TRUE;
    BOOL bFirst = TRUE;

    hManager = OpenSCManager(NULL, NULL, SC_MANAGER_CONNECT);
    if (hManager == NULL)
    {
        _tprintf(_T("[SC] OpenSCManager FAILED %lu:\n\n"), GetLastError());
        bResult = FALSE;
        goto done;
    }

    hService = OpenService(hManager, ServiceName, SERVICE_QUERY_CONFIG);
    if (hService == NULL)
    {
        _tprintf(_T("[SC] OpenService FAILED %lu:\n\n"), GetLastError());
        bResult = FALSE;
        goto done;
    }

    if (!QueryServiceConfig2(hService,
                             SERVICE_CONFIG_REQUIRED_PRIVILEGES_INFO,
                             NULL,
                             0,
                             &cbBytesNeeded))
    {
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER)
        {
            _tprintf(_T("[SC] QueryServiceConfig2 FAILED %lu:\n\n"), GetLastError());
            bResult = FALSE;
            goto done;
        }
    }

    pInfo = HeapAlloc(GetProcessHeap(), 0, cbBytesNeeded);
    if (pInfo == NULL)
    {
        SetLastError(ERROR_OUTOFMEMORY);
        _tprintf(_T("[SC] HeapAlloc FAILED %lu:\n\n"), GetLastError());
        bResult = FALSE;
        goto done;
    }

    if (!QueryServiceConfig2(hService,
                             SERVICE_CONFIG_REQUIRED_PRIVILEGES_INFO,
                             (LPBYTE)pInfo,
                             cbBytesNeeded,
                             &cbBytesNeeded))
    {
        _tprintf(_T("[SC] QueryServiceConfig2 FAILED %lu:\n\n"), GetLastError());
        bResult = FALSE;
        goto done;
    }

    _tprintf(_T("[SC] QueryServiceConfig2 SUCCESS\n\n"));
    _tprintf(_T("SERVICE_NAME: %s\n"), ServiceName);

    if (pInfo->pmszRequiredPrivileges == NULL)
        goto done;

    for (pszName = pInfo->pmszRequiredPrivileges; *pszName != 0; pszName += _tcslen(pszName) + 1)
    {
        if (bFirst)
            _tprintf(_T("        PRIVILEGES       : %s\n"), pszName);
        else
            _tprintf(_T("                         : %s\n"), pszName);

        bFirst = FALSE;
    }

done:
    if (bResult == FALSE)
        ReportLastError();

    if (pInfo != NULL)
        HeapFree(GetProcessHeap(), 0, pInfo);

    if (hService)
        CloseServiceHandle(hService);

    if (hManager)
        CloseServiceHandle(hManager);

    return bResult;
}


BOOL
SetPrivileges(
    _In_ LPCTSTR ServiceName,
    _In_ LPCTSTR Privileges)
{
    SC_HANDLE hManager = NULL;
    SC_HANDLE hService = NULL;
    SERVICE_REQUIRED_PRIVILEGES_INFO Info;
    LPTSTR pszList = NULL;
    SIZE_T cchList;
    SIZE_T i;
    BOOL bResult = TRUE;

    /* Turn the slash separated names into a double terminated list */
    cchList = _tcslen(Privileges) + 2;
    pszList = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, cchList * sizeof(TCHAR));
    if (pszList == NULL)
    {
        SetLastError(ERROR_OUTOFMEMORY);
        _tprintf(_T("[SC] HeapAlloc FAILED %lu:\n\n"), GetLastError());
        bResult = FALSE;
        goto done;
    }

    for (i = 0; Privileges[i] != 0; i++)
        pszList[i] = (Privileges[i] == _T('/')) ? 0 : Privileges[i];

    Info.pmszRequiredPrivileges = pszList;

    hManager = OpenSCManager(NULL, NULL, SC_MANAGER_CONNECT);
    if (hManager == NULL)
    {
        _tprintf(_T("[SC] OpenSCManager FAILED %lu:\n\n"), GetLastError());
        bResult = FALSE;
        goto done;
    }

    hService = OpenService(hManager, ServiceName, SERVICE_CHANGE_CONFIG);
    if (hService == NULL)
    {
        _tprintf(_T("[SC] OpenService FAILED %lu:\n\n"), GetLastError());
        bResult = FALSE;
        goto done;
    }

    if (!ChangeServiceConfig2(hService, SERVICE_CONFIG_REQUIRED_PRIVILEGES_INFO, &Info))
    {
        _tprintf(_T("[SC] ChangeServiceConfig2 FAILED %lu:\n\n"), GetLastError());
        bResult = FALSE;
        goto done;
    }

    _tprintf(_T("[SC] ChangeServiceConfig2 SUCCESS\n"));

done:
    if (bResult == FALSE)
        ReportLastError();

    if (pszList != NULL)
        HeapFree(GetProcessHeap(), 0, pszList);

    if (hService)
        CloseServiceHandle(hService);

    if (hManager)
        CloseServiceHandle(hManager);

    return bResult;
}
