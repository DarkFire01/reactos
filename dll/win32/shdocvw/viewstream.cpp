/*
 * PROJECT:     ReactOS shdocvw
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Retired view stream export
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "objects.h"

/*************************************************************************
 * SHGetViewStream [SHDOCVW.200]
 *
 * Windows 11 retired this export and returns no stream; ExplorerFrame keeps
 * its own view stream code.
 */
EXTERN_C
IStream *
WINAPI
SHGetViewStream(
    _In_opt_ PCIDLIST_ABSOLUTE pidl,
    _In_ DWORD grfMode,
    _In_opt_ PCWSTR pszName,
    _In_opt_ PCWSTR pszStreamMRU,
    _In_opt_ PCWSTR pszStreams)
{
    UNREFERENCED_PARAMETER(pidl);
    UNREFERENCED_PARAMETER(grfMode);
    UNREFERENCED_PARAMETER(pszName);
    UNREFERENCED_PARAMETER(pszStreamMRU);
    UNREFERENCED_PARAMETER(pszStreams);
    return NULL;
}
