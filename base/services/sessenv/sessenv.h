/*
 * PROJECT:     ReactOS Remote Desktop Services
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Shared definitions of the Remote Desktop Configuration service
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#ifndef _SESSENV_H_
#define _SESSENV_H_

#include <stdarg.h>

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winsvc.h>
#include <wincrypt.h>
#include <sddl.h>
#include <aclapi.h>
#include <strsafe.h>

#include <svc.h>

#define SE_KEY_WINSTATIONS  L"SYSTEM\\CurrentControlSet\\Control\\Terminal Server\\WinStations"

/* certmgr.c */
DWORD
SeCertManagerStart(
    _In_ HANDLE StopEvent);

VOID
SeCertManagerStop(VOID);

#endif /* _SESSENV_H_ */
