/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Driver and framework module table
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "hostp.h"

/*
 * Loaded drivers and framework libraries live in g_ModuleTable. Loading,
 * binding through WUDF_LOADER_INTERFACE and the in flight recorder lookups
 * come with D1.
 */

/* Error reporting asks which kind of module a service or image is; 0 is unknown */
ULONG
NTAPI
HostCheckForIfrInformation(
    _In_opt_ PWSTR ServiceName,
    _Inout_ PWSTR ImagePath)
{
    UNREFERENCED_PARAMETER(ServiceName);
    UNREFERENCED_PARAMETER(ImagePath);
    return 0;
}

HRESULT
NTAPI
HostSearchForMatchingIfrInformation(
    _In_ PWSTR ImagePath,
    _Out_ PUSHORT NumberOfLogs,
    _Out_ PUSHORT SizeOfHeader,
    _Out_ PVOID *LogInformation,
    _Out_ PVOID *LogHeader)
{
    UNREFERENCED_PARAMETER(ImagePath);

    *NumberOfLogs = 0;
    *SizeOfHeader = 0;
    *LogInformation = NULL;
    *LogHeader = NULL;

    return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
}
