/*
 * PROJECT:     ReactOS shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Shell classes the desktop process serves to other processes
 */

#pragma once

/* wParam: TRUE to start serving, FALSE to stop. lParam: local server index. Returns TRUE when served */
#define WM_DESKTOP_LOCAL_SERVER (WM_USER + 24) /* 0x418 */

LRESULT
SHELL32_DesktopLocalServer(
    _In_ BOOL Serve,
    _In_ LPARAM Index);

VOID
SHELL32_DesktopRevokeLocalServers(VOID);

EXTERN_C
HRESULT
WINAPI
SHCreateLocalServer(
    _In_ REFCLSID rclsid,
    _In_ DWORD dwClsContext,
    _In_ REFIID riid,
    _Outptr_ void **ppv);
