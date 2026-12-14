/*
 * PROJECT:     ReactOS Console Configuration DLL
 * LICENSE:     GPL - See COPYING in the top level directory
 * FILE:        dll/cpl/console/host.c
 * PURPOSE:     Console host selection page
 */

#include "console.h"

#define NDEBUG
#include <debug.h>

#define CONSOLE_HOST_KEY    L"SYSTEM\\CurrentControlSet\\Control\\Console"
#define CONSOLE_HOST_VALUE  L"UseConsoleDriver"

/* Value read when the page opened, and whether this user may change it */
static DWORD HostConfigured = 0;
static BOOL HostWritable = FALSE;

static
DWORD
ReadConsoleHostSetting(VOID)
{
    HKEY hKey;
    DWORD Value = 0;
    DWORD Type;
    DWORD Size = sizeof(Value);

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, CONSOLE_HOST_KEY, 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS)
        return 0;

    if (RegQueryValueExW(hKey, CONSOLE_HOST_VALUE, NULL, &Type, (PBYTE)&Value, &Size) != ERROR_SUCCESS ||
        Type != REG_DWORD || Size != sizeof(Value))
    {
        Value = 0;
    }

    RegCloseKey(hKey);
    return (Value != 0);
}

static
BOOL
CanWriteConsoleHostSetting(VOID)
{
    HKEY hKey;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, CONSOLE_HOST_KEY, 0, KEY_SET_VALUE, &hKey) != ERROR_SUCCESS)
        return FALSE;

    RegCloseKey(hKey);
    return TRUE;
}

static
LONG
WriteConsoleHostSetting(
    _In_ DWORD Value)
{
    HKEY hKey;
    LONG Error;

    Error = RegCreateKeyExW(HKEY_LOCAL_MACHINE,
                            CONSOLE_HOST_KEY,
                            0,
                            NULL,
                            REG_OPTION_NON_VOLATILE,
                            KEY_SET_VALUE,
                            NULL,
                            &hKey,
                            NULL);
    if (Error != ERROR_SUCCESS)
        return Error;

    Error = RegSetValueExW(hKey, CONSOLE_HOST_VALUE, 0, REG_DWORD, (PBYTE)&Value, sizeof(Value));
    RegCloseKey(hKey);
    return Error;
}

static
VOID
ShowConsoleHostMessage(
    _In_ HWND hDlg,
    _In_ UINT StringId,
    _In_ UINT Icon)
{
    WCHAR szCaption[64];
    WCHAR szText[256];

    if (!LoadStringW(hApplet, IDS_CPLNAME, szCaption, ARRAYSIZE(szCaption)) ||
        !LoadStringW(hApplet, StringId, szText, ARRAYSIZE(szText)))
    {
        return;
    }

    MessageBoxW(hDlg, szText, szCaption, MB_OK | Icon);
}

static
VOID
UpdateConsoleHostPage(
    _In_ HWND hDlg)
{
    WCHAR szText[128];

    if (LoadStringW(hApplet,
                    HostConfigured ? IDS_HOST_DRIVER : IDS_HOST_LEGACY,
                    szText,
                    ARRAYSIZE(szText)))
    {
        SetDlgItemTextW(hDlg, IDC_STATIC_HOST_CURRENT, szText);
    }

    CheckRadioButton(hDlg,
                     IDC_RADIO_HOST_LEGACY,
                     IDC_RADIO_HOST_DRIVER,
                     HostConfigured ? IDC_RADIO_HOST_DRIVER : IDC_RADIO_HOST_LEGACY);

    EnableDlgItem(hDlg, IDC_RADIO_HOST_LEGACY, HostWritable);
    EnableDlgItem(hDlg, IDC_RADIO_HOST_DRIVER, HostWritable);
    ShowWindow(GetDlgItem(hDlg, IDC_STATIC_HOST_ADMIN), HostWritable ? SW_HIDE : SW_SHOW);
}

static
BOOL
ApplyConsoleHostPage(
    _In_ HWND hDlg)
{
    DWORD Selected;
    LONG Error;

    Selected = (IsDlgButtonChecked(hDlg, IDC_RADIO_HOST_DRIVER) == BST_CHECKED);
    if (!HostWritable || Selected == HostConfigured)
        return TRUE;

    Error = WriteConsoleHostSetting(Selected);
    if (Error != ERROR_SUCCESS)
    {
        DPRINT1("Writing the console host setting failed, error %ld\n", Error);
        ShowConsoleHostMessage(hDlg, IDS_HOST_WRITE_FAILED, MB_ICONERROR);
        return FALSE;
    }

    HostConfigured = Selected;
    UpdateConsoleHostPage(hDlg);
    ShowConsoleHostMessage(hDlg, IDS_HOST_RESTART, MB_ICONINFORMATION);
    return TRUE;
}

INT_PTR
CALLBACK
HostProc(
    _In_ HWND hDlg,
    _In_ UINT uMsg,
    _In_ WPARAM wParam,
    _In_ LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            HostConfigured = ReadConsoleHostSetting();
            HostWritable = CanWriteConsoleHostSetting();
            UpdateConsoleHostPage(hDlg);
            return TRUE;
        }

        case WM_NOTIFY:
        {
            LPPSHNOTIFY lppsn = (LPPSHNOTIFY)lParam;

            if (lppsn->hdr.code == PSN_APPLY)
            {
                SetWindowLongPtrW(hDlg,
                                  DWLP_MSGRESULT,
                                  ApplyConsoleHostPage(hDlg) ? PSNRET_NOERROR : PSNRET_INVALID_NOCHANGEPAGE);
                return TRUE;
            }
            break;
        }

        case WM_COMMAND:
        {
            if (HIWORD(wParam) == BN_CLICKED &&
                (LOWORD(wParam) == IDC_RADIO_HOST_LEGACY || LOWORD(wParam) == IDC_RADIO_HOST_DRIVER))
            {
                PropSheet_Changed(GetParent(hDlg), hDlg);
            }
            break;
        }

        default:
            break;
    }

    return FALSE;
}
