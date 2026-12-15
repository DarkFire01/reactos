/*
 * PROJECT:     ReactOS Application Information Service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Precompiled header
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#ifndef _APPINFO_PCH_
#define _APPINFO_PCH_

#include <stdarg.h>
#include <stdio.h>

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winsvc.h>
#include <winuser.h>
#include <winbase_undoc.h>
#include <svc.h>
#include <userenv.h>
#include <strsafe.h>

#define NTOS_MODE_USER
#include <ndk/rtlfuncs.h>
#include <ndk/setypes.h>
#include <ndk/sefuncs.h>
#include <ndk/obfuncs.h>
#include <ndk/psfuncs.h>
#include <ndk/mmfuncs.h>

#include <appinfo_s.h>
#include <uacprompt.h>

#include <wine/debug.h>

extern PSVCHOST_GLOBAL_DATA AiServiceGlobals;

/* kernel32 */
DWORD
WINAPI
CheckElevationEnabled(
    _Out_ PBOOL Enabled);

DWORD
WINAPI
CheckElevation(
    _In_ LPCWSTR ExePath,
    _Inout_ PDWORD Flags,
    _In_opt_ HANDLE TokenHandle,
    _Out_opt_ PDWORD RunLevel,
    _Out_opt_ PDWORD Reason);

/* appinfo.c */
DWORD
AiStartRpcServer(VOID);

VOID
AiStopRpcServer(VOID);

#endif /* _APPINFO_PCH_ */
