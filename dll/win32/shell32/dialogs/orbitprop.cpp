/*
 * PROJECT:     ReactOS
 * LICENSE:     LGPL-2.1-or-later
 * PURPOSE:     Orbit shell property pages
 */

#include "precomp.h"
#include "orbitprop.h"
#include <math.h>
#include <sddl.h>

namespace OrbitProperties
{
using namespace OrbitDialog;

void
ReportError(
    _In_ HWND Page,
    _In_ DWORD Error,
    _In_opt_ PCWSTR Path)
{
    WCHAR title[MAX_PATH], message[512];
    GetWindowTextW(GetParent(Page), title, _countof(title));
    if (!FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                        NULL, Error, 0, message, _countof(message), NULL))
        StringCchPrintfW(message, _countof(message), L"0x%08X", Error);
    CStringW text;
    if (Path)
    {
        text = Path;
        text += L"\r\n\r\n";
    }
    text += message;
    MessageBoxW(Page, text, title, MB_ICONERROR);
}

static
LRESULT
CALLBACK
PageProc(
    _In_ HWND Page,
    _In_ UINT Message,
    _In_ WPARAM Param,
    _In_ LPARAM Data,
    _In_ UINT_PTR Id,
    _In_ DWORD_PTR Context)
{
    switch (Message)
    {
        case WM_SHOWWINDOW:
            if (Param)
                EnableThemeDialogTexture(Page, ETDT_DISABLE);
            break;
        case WM_NOTIFY:
        {
            const NMHDR *header = (const NMHDR *)Data;
            if (header->idFrom == IDC_PROP_LIST && header->code == LVN_KEYDOWN &&
                ((const NMLVKEYDOWN *)Data)->wVKey == 'C' && GetKeyState(VK_CONTROL) < 0)
            {
                CopyList(header->hwndFrom);
                return TRUE;
            }
            break;
        }
        case WM_ERASEBKGND:
        {
            RECT rc;
            GetClientRect(Page, &rc);
            FillRect((HDC)Param, &rc, (HBRUSH)GetStockObject(WHITE_BRUSH));
            return TRUE;
        }
        case WM_CTLCOLORBTN:
        case WM_CTLCOLORSTATIC:
        {
            HDC dc = (HDC)Param;
            Brush(dc, Paper);
            int control = GetDlgCtrlID((HWND)Data);
            if (control == IDC_PROP_HEADING || control == IDC_PROP_COUNT || control == IDC_PROP_STORAGE)
                SetTextColor(dc, RGB(0, 93, 161));
            return (LRESULT)GetStockObject(WHITE_BRUSH);
        }
        case WM_DRAWITEM:
        {
            const DRAWITEMSTRUCT *item = (const DRAWITEMSTRUCT *)Data;
            if (item->CtlID < IDC_PROP_RULE || item->CtlID > IDC_PROP_RULE + 232)
                break;

            RECT rc = item->rcItem;
            rc.bottom = rc.top + 1;
            FillRect(item->hDC, &rc, Brush(item->hDC, RGB(199, 218, 232)));
            return TRUE;
        }
        case WM_NCDESTROY:
            RemoveWindowSubclass(Page, PageProc, Id);
            if (Context)
                DeleteObject((HFONT)Context);
            break;
    }
    return DefSubclassProc(Page, Message, Param, Data);
}

void
Attach(
    _In_ HWND Page,
    _In_ LPCPROPSHEETPAGEW Info)
{
    UINT_PTR id = (UINT_PTR)Info->pszTemplate;
    if (id < IDD_ORBIT_FILE || id > IDD_ORBIT_ACCESS)
        return;

    HFONT heading = NULL;
    LOGFONTW lf;
    if ((GetDlgItem(Page, IDC_PROP_HEADING) || GetDlgItem(Page, IDC_PROP_COUNT)) &&
        GetObjectW((HFONT)SendMessageW(Page, WM_GETFONT, 0, 0), sizeof(lf), &lf))
    {
        lf.lfHeight = MulDiv(lf.lfHeight, 5, 4);
        heading = CreateFontIndirectW(&lf);
    }

    if (!SetWindowSubclass(Page, PageProc, id, (DWORD_PTR)heading))
    {
        if (heading)
            DeleteObject(heading);
        return;
    }
    if (heading)
    {
        for (HWND child = GetWindow(Page, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT))
        {
            int control = GetDlgCtrlID(child);
            if (control == IDC_PROP_HEADING || control == IDC_PROP_COUNT || control == IDC_PROP_STORAGE)
                SendMessageW(child, WM_SETFONT, (WPARAM)heading, FALSE);
        }
    }
}

static
LRESULT
CALLBACK
SheetProc(
    _In_ HWND Sheet,
    _In_ UINT Message,
    _In_ WPARAM Param,
    _In_ LPARAM Data,
    _In_ UINT_PTR Id,
    _In_ DWORD_PTR Context)
{
    if (Message == WM_ERASEBKGND)
    {
        LRESULT result = DefSubclassProc(Sheet, Message, Param, Data);
        RECT rc, button;
        if (GetWindowRect(GetDlgItem(Sheet, IDOK), &button))
        {
            MapWindowPoints(NULL, Sheet, (POINT *)&button, 2);
            GetClientRect(Sheet, &rc);
            Footer((HDC)Param, rc, button.top - (rc.bottom - button.bottom) / 2);
        }
        return result;
    }
    if (Message == WM_NCDESTROY)
        RemoveWindowSubclass(Sheet, SheetProc, Id);
    return DefSubclassProc(Sheet, Message, Param, Data);
}

int
CALLBACK
SheetCallback(
    _In_ HWND Sheet,
    _In_ UINT Message,
    _In_ LPARAM Param)
{
    if (Message == PSCB_INITIALIZED)
        SetWindowSubclass(Sheet, SheetProc, 0, 0);
    return 0;
}

void
InitList(
    _In_ HWND List)
{
    RECT rc;
    GetClientRect(List, &rc);
    int width = max(1, rc.right);
    ListView_SetExtendedListViewStyle(List, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    ListView_SetTextColor(List, Text);
    for (int i = 0; i < 2; ++i)
    {
        WCHAR heading[80];
        LoadStringW(shell32_hInstance, i ? IDS_PROP_VALUE : IDS_PROP_LABEL, heading, _countof(heading));
        LVCOLUMNW col = { LVCF_WIDTH | LVCF_TEXT };
        col.pszText = heading;
        col.cx = i ? width - width / 3 : width / 3;
        ListView_InsertColumn(List, i, &col);
    }
}

void
AddRow(
    _In_ HWND List,
    _In_ UINT Label,
    _In_opt_ PCWSTR Value)
{
    if (!Value || !*Value)
        return;

    WCHAR name[100];
    LoadStringW(shell32_hInstance, Label, name, _countof(name));
    LVITEMW item = { LVIF_TEXT };
    item.iItem = ListView_GetItemCount(List);
    item.pszText = name;
    int row = ListView_InsertItem(List, &item);
    if (row >= 0)
        ListView_SetItemText(List, row, 1, const_cast<PWSTR>(Value));
}

void
CopyList(
    _In_ HWND List)
{
    CStringW text;
    BOOL selected = ListView_GetSelectedCount(List) != 0;
    for (int row = 0; row < ListView_GetItemCount(List); ++row)
    {
        if (selected && !ListView_GetItemState(List, row, LVIS_SELECTED))
            continue;
        WCHAR value[1024];
        ListView_GetItemText(List, row, 0, value, _countof(value));
        text += value;
        text += L"\t";
        ListView_GetItemText(List, row, 1, value, _countof(value));
        text += value;
        text += L"\r\n";
    }

    SIZE_T size = (text.GetLength() + 1) * sizeof(WCHAR);
    HGLOBAL block = GlobalAlloc(GMEM_MOVEABLE, size);
    if (!block)
        return;
    PVOID dest = GlobalLock(block);
    if (dest)
    {
        CopyMemory(dest, (PCWSTR)text, size);
        GlobalUnlock(block);
        if (OpenClipboard(List))
        {
            if (EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, block))
                block = NULL;
            CloseClipboard();
        }
    }
    if (block)
        GlobalFree(block);
}

static
CStringW
AccessLabel(
    _In_ UINT Id)
{
    WCHAR label[100];
    LoadStringW(shell32_hInstance, Id, label, _countof(label));
    return CStringW(label);
}

static
CStringW
AccountName(
    _In_ PSID Sid)
{
    WCHAR name[256], domain[256];
    DWORD names = _countof(name), domains = _countof(domain);
    SID_NAME_USE use;
    CStringW value;
    if (LookupAccountSidW(NULL, Sid, name, &names, domain, &domains, &use))
    {
        if (*domain)
        {
            value = domain;
            value += L"\\";
        }
        value += name;
    }
    else
    {
        PWSTR text;
        if (ConvertSidToStringSidW(Sid, &text))
        {
            value = text;
            LocalFree(text);
        }
        else
            value = AccessLabel(IDS_PROP_UNAVAILABLE);
    }
    return value;
}

static
void
ShowAccess(
    _In_ HWND List,
    _In_ PCWSTR Path)
{
    ListView_DeleteAllItems(List);
    SetDlgItemTextW(GetParent(List), IDC_PROP_SOURCE, Path);

    DWORD size = 0;
    SECURITY_INFORMATION requested = OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION;
    GetFileSecurityW(Path, requested, NULL, 0, &size);
    PSECURITY_DESCRIPTOR sd = size ? (PSECURITY_DESCRIPTOR)LocalAlloc(LPTR, size) : NULL;
    if (!sd || !GetFileSecurityW(Path, requested, sd, size, &size) || !IsValidSecurityDescriptor(sd))
    {
        AddRow(List, IDS_PROP_DACL, AccessLabel(IDS_PROP_UNAVAILABLE));
        LocalFree(sd);
        return;
    }

    BOOL inherited, present;
    PSID owner;
    if (GetSecurityDescriptorOwner(sd, &owner, &inherited) && owner)
        AddRow(List, IDS_PROP_OWNER, AccountName(owner));

    PACL acl = NULL;
    if (!GetSecurityDescriptorDacl(sd, &present, &acl, &inherited))
        AddRow(List, IDS_PROP_DACL, AccessLabel(IDS_PROP_UNAVAILABLE));
    else if (!present || !acl)
        AddRow(List, IDS_PROP_DACL, AccessLabel(IDS_PROP_NO_DACL));
    else if (!acl->AceCount)
        AddRow(List, IDS_PROP_DACL, AccessLabel(IDS_PROP_EMPTY_DACL));
    else
    {
        for (DWORD i = 0; i < acl->AceCount; ++i)
        {
            PVOID raw;
            if (!GetAce(acl, i, &raw))
                break;
            const ACCESS_ALLOWED_ACE *ace = (ACCESS_ALLOWED_ACE *)raw;
            BYTE type = ace->Header.AceType;
            if (type != ACCESS_ALLOWED_ACE_TYPE && type != ACCESS_DENIED_ACE_TYPE)
            {
                AddRow(List, IDS_PROP_OTHER, AccessLabel(IDS_PROP_UNAVAILABLE));
                continue;
            }

            CStringW text = AccountName((PSID)&ace->SidStart);
            text += L": ";
            ACCESS_MASK mask = ace->Mask;
            if ((mask & FILE_ALL_ACCESS) == FILE_ALL_ACCESS || (mask & GENERIC_ALL))
                text += AccessLabel(IDS_PROP_FULL);
            else
            {
                static const struct { DWORD Mask; UINT Name; } rights[] =
                {
                    { FILE_READ_DATA | GENERIC_READ, IDS_PROP_READ },
                    { FILE_WRITE_DATA | GENERIC_WRITE, IDS_PROP_WRITE },
                    { FILE_EXECUTE | GENERIC_EXECUTE, IDS_PROP_EXECUTE },
                    { DELETE, IDS_PROP_DELETE }
                };
                BOOL any = FALSE;
                for (UINT j = 0; j < _countof(rights); ++j)
                {
                    if (mask & rights[j].Mask)
                    {
                        if (any)
                            text += L", ";
                        text += AccessLabel(rights[j].Name);
                        any = TRUE;
                    }
                }
                if (!any)
                    text += AccessLabel(IDS_PROP_OTHER);
            }
            if (ace->Header.AceFlags & INHERITED_ACE)
            {
                text += L", ";
                text += AccessLabel(IDS_PROP_INHERITED);
            }
            WCHAR bits[40];
            StringCchPrintfW(bits, _countof(bits), L" (0x%08lX)", mask);
            text += bits;
            AddRow(List, type == ACCESS_ALLOWED_ACE_TYPE ? IDS_PROP_ALLOW : IDS_PROP_DENY, text);
        }
    }
    LocalFree(sd);
}

static
INT_PTR
CALLBACK
AccessProc(
    _In_ HWND Page,
    _In_ UINT Message,
    _In_ WPARAM Param,
    _In_ LPARAM Data)
{
    HWND list = GetDlgItem(Page, IDC_PROP_LIST);
    if (Message == WM_INITDIALOG)
    {
        LPCPROPSHEETPAGEW info = (LPCPROPSHEETPAGEW)Data;
        SetWindowLongPtrW(Page, DWLP_USER, info->lParam);
        Attach(Page, info);
        InitList(list);
        return TRUE;
    }
    if (Message == WM_NOTIFY && ((LPNMHDR)Data)->code == PSN_SETACTIVE)
        ShowAccess(list, (PCWSTR)GetWindowLongPtrW(Page, DWLP_USER));
    if (Message == WM_COMMAND && LOWORD(Param) == IDC_PROP_COPY)
        CopyList(list);
    return FALSE;
}

void
AddSecurity(
    _In_ PCWSTR Path,
    _In_ LPFNADDPROPSHEETPAGE Add,
    _In_ LPARAM Param)
{
    WCHAR root[MAX_PATH];
    DWORD flags;
    if (!GetVolumePathNameW(Path, root, _countof(root)) ||
        !GetVolumeInformationW(root, NULL, 0, NULL, NULL, &flags, NULL, 0) ||
        !(flags & FILE_PERSISTENT_ACLS))
        return;

    HPROPSHEETPAGE page = SH_CreatePropertySheetPage(IDD_ORBIT_ACCESS, AccessProc, (LPARAM)Path, NULL);
    AddPropSheetPage(page, Add, Param);
}

static
COLORREF
SliceColor(
    _In_ double X,
    _In_ double Y,
    _In_ double Ratio)
{
    double radius = X * X + Y * Y;
    double depth = 0.42;
    BOOL side = radius > 1;
    if (side)
    {
        if (Y < 0 || X * X > 1 || Y > depth + sqrt(1 - X * X))
            return Paper;
        Y = sqrt(1 - X * X);
    }

    double pos = (atan2(-Y, -X) + 3.14159265) / 6.28318531;
    BOOL used = Ratio >= 1 || (Ratio > 0 && pos < Ratio);
    double light = side ? 0.77 - 0.36 * X * X : 0.95 - 0.05 * Y;
    if (!side && radius > 0.94)
        light *= 0.81;
    if (used)
        return RGB((BYTE)(38 * light), (BYTE)(130 * light), (BYTE)(228 * light));
    return RGB((BYTE)(225 * light), (BYTE)(128 * light), (BYTE)(208 * light));
}

void
DrawUsage(
    _In_ const DRAWITEMSTRUCT *Item,
    _In_ double Ratio)
{
    HDC dc = Item->hDC;
    RECT rc = Item->rcItem;
    FillRect(dc, &rc, (HBRUSH)GetStockObject(WHITE_BRUSH));
    if (Ratio < 0)
        return;
    if (Item->CtlID != 14015)
    {
        FrameRect(dc, &rc, Brush(dc, RGB(60, 91, 125)));
        InflateRect(&rc, -1, -1);
        FillRect(dc, &rc, Brush(dc, SliceColor(0, 0, Item->CtlID == 14013 ? 1 : 0)));
        return;
    }

    int w = rc.right - rc.left, h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096)
        return;
    DWORD *pixels = (DWORD *)SHAlloc(w * h * sizeof(*pixels));
    if (!pixels)
        return;

    for (int y = 0; y < h; ++y)
    {
        for (int x = 0; x < w; ++x)
        {
            UINT r = 0, g = 0, b = 0;
            for (int dy = 0; dy < 3; ++dy)
            {
                for (int dx = 0; dx < 3; ++dx)
                {
                    double u = (x + (dx + 0.5) / 3) * 2 / w - 1;
                    double v = (y + (dy + 0.5) / 3) * 2.42 / h - 1;
                    COLORREF color = SliceColor(u, v, Ratio);
                    r += GetRValue(color);
                    g += GetGValue(color);
                    b += GetBValue(color);
                }
            }
            pixels[y * w + x] = RGB(b / 9, g / 9, r / 9);
        }
    }

    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = w;
    info.bmiHeader.biHeight = -h;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    SetDIBitsToDevice(dc, rc.left, rc.top, w, h, 0, 0, 0, h, pixels, &info, DIB_RGB_COLORS);
    SHFree(pixels);
}
}
