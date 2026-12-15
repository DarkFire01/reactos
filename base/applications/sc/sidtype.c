/*
 * PROJECT:     ReactOS Services
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Query/Set the service SID type
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "sc.h"

static const struct
{
    LPCTSTR Name;
    DWORD Type;
} SidTypeNames[] =
{
    {_T("none"), SERVICE_SID_TYPE_NONE},
    {_T("unrestricted"), SERVICE_SID_TYPE_UNRESTRICTED},
    {_T("restricted"), SERVICE_SID_TYPE_RESTRICTED}
};


static
LPCTSTR
SidTypeToString(
    _In_ DWORD dwSidType)
{
    switch (dwSidType)
    {
        case SERVICE_SID_TYPE_UNRESTRICTED:
            return _T("UNRESTRICTED");

        case SERVICE_SID_TYPE_RESTRICTED:
            return _T("RESTRICTED");

        default:
            return _T("NONE");
    }
}


BOOL
QuerySidType(
    _In_ LPCTSTR ServiceName)
{
    SC_HANDLE hManager = NULL;
    SC_HANDLE hService = NULL;
    SERVICE_SID_INFO SidInfo;
    DWORD cbBytesNeeded = 0;
    BOOL bResult = TRUE;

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
                             SERVICE_CONFIG_SERVICE_SID_INFO,
                             (LPBYTE)&SidInfo,
                             sizeof(SidInfo),
                             &cbBytesNeeded))
    {
        _tprintf(_T("[SC] QueryServiceConfig2 FAILED %lu:\n\n"), GetLastError());
        bResult = FALSE;
        goto done;
    }

    _tprintf(_T("[SC] QueryServiceConfig2 SUCCESS\n\n"));
    _tprintf(_T("SERVICE_NAME: %s\n"), ServiceName);
    _tprintf(_T("SERVICE_SID_TYPE:  %s\n"), SidTypeToString(SidInfo.dwServiceSidType));

done:
    if (bResult == FALSE)
        ReportLastError();

    if (hService)
        CloseServiceHandle(hService);

    if (hManager)
        CloseServiceHandle(hManager);

    return bResult;
}


BOOL
SetSidType(
    _In_ LPCTSTR ServiceName,
    _In_ LPCTSTR SidType)
{
    SC_HANDLE hManager = NULL;
    SC_HANDLE hService = NULL;
    SERVICE_SID_INFO SidInfo;
    BOOL bResult = TRUE;
    BOOL bFound = FALSE;
    ULONG i;

    for (i = 0; i < ARRAYSIZE(SidTypeNames); i++)
    {
        if (!lstrcmpi(SidType, SidTypeNames[i].Name))
        {
            SidInfo.dwServiceSidType = SidTypeNames[i].Type;
            bFound = TRUE;
            break;
        }
    }

    if (!bFound)
    {
        SetSidTypeUsage();
        return FALSE;
    }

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

    if (!ChangeServiceConfig2(hService, SERVICE_CONFIG_SERVICE_SID_INFO, &SidInfo))
    {
        _tprintf(_T("[SC] ChangeServiceConfig2 FAILED %lu:\n\n"), GetLastError());
        bResult = FALSE;
        goto done;
    }

    _tprintf(_T("[SC] ChangeServiceConfig2 SUCCESS\n"));

done:
    if (bResult == FALSE)
        ReportLastError();

    if (hService)
        CloseServiceHandle(hService);

    if (hManager)
        CloseServiceHandle(hManager);

    return bResult;
}
