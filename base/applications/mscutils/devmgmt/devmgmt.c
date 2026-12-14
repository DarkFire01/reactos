/*
 * PROJECT:     ReactOS Device Management
 * LICENSE:     GPL - See COPYING in the top level directory
 * FILE:        base/applications/mscutils/devmgmt/devmgmt.c
 * PURPOSE:     Bootstrap for the device manager
 * COPYRIGHT:   Copyright 2006 Ged Murphy <gedmurphy@gmail.com>
 */

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winuser.h>

#include <cfgmgr32.h>
#include <devmgr.h>
#include <appdark.h>

/* The windows belong to devmgr, so they are opted in from thread hooks */
static const WCHAR c_szDarkProp[] = L"DevMgmtDark";
static HHOOK g_hCbtHook;
static HHOOK g_hCallHook;

static
LRESULT
CALLBACK
DevMgmtCbtProc(
    _In_ INT nCode,
    _In_ WPARAM wParam,
    _In_ LPARAM lParam)
{
    HWND hwnd = (HWND)wParam;

    /* By the first activation the window has its children */
    if (nCode == HCBT_ACTIVATE && !GetPropW(hwnd, c_szDarkProp))
    {
        SetPropW(hwnd, c_szDarkProp, (HANDLE)TRUE);
        AppDarkAttachWindow(hwnd);
    }

    return CallNextHookEx(g_hCbtHook, nCode, wParam, lParam);
}

static
LRESULT
CALLBACK
DevMgmtCallWndProc(
    _In_ INT nCode,
    _In_ WPARAM wParam,
    _In_ LPARAM lParam)
{
    PCWPSTRUCT pMsg = (PCWPSTRUCT)lParam;

    if (nCode == HC_ACTION &&
        pMsg->message == WM_SETTINGCHANGE &&
        GetPropW(pMsg->hwnd, c_szDarkProp))
    {
        AppDarkOnSettingChange(pMsg->hwnd, pMsg->lParam);
    }

    return CallNextHookEx(g_hCallHook, nCode, wParam, lParam);
}

int WINAPI
wWinMain(HINSTANCE hThisInstance,
         HINSTANCE hPrevInstance,
         LPWSTR lpCmdLine,
         int nCmdShow)
{
    DWORD dwThreadId = GetCurrentThreadId();
    DWORD dwError = ERROR_SUCCESS;

    if (AppDarkInitialize())
    {
        g_hCbtHook = SetWindowsHookExW(WH_CBT, DevMgmtCbtProc, NULL, dwThreadId);
        g_hCallHook = SetWindowsHookExW(WH_CALLWNDPROC, DevMgmtCallWndProc, NULL, dwThreadId);
    }

    if (!DeviceManager_ExecuteW(NULL,
                                hThisInstance,
                                NULL,
                                nCmdShow))
    {
        dwError = GetLastError();
    }

    if (g_hCallHook)
        UnhookWindowsHookEx(g_hCallHook);
    if (g_hCbtHook)
        UnhookWindowsHookEx(g_hCbtHook);

    return dwError;
}
