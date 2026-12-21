/*
 * PROJECT:     ReactOS Control Panel
 * LICENSE:     LGPL-2.1-or-later
 * PURPOSE:     File and protocol associations
 */

#include <windows.h>
#include <cpl.h>
#include <commctrl.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <strsafe.h>
#include "../../win32/shell32/dialogs/orbitdialog.h"
#include "resource.h"

static HINSTANCE g_Instance;

struct Association
{
    WCHAR Name[MAX_PATH];
    WCHAR Description[MAX_PATH];
    WCHAR Application[MAX_PATH];
    int Icon;
    BOOL Protocol;
};

struct DefaultPage
{
    HWND Dialog;
    HWND List;
    HFONT Heading;
    HDSA Items;
    int Column;
    int Direction;
};

static
void
LookupProgram(
    _Inout_ Association *Item)
{
    DWORD count = _countof(Item->Application);
    if (FAILED(AssocQueryStringW(ASSOCF_IGNOREBASECLASS,
                                 ASSOCSTR_FRIENDLYAPPNAME, Item->Name, L"open",
                                 Item->Application, &count)) || !Item->Application[0])
    {
        LoadStringW(g_Instance, IDS_NONE, Item->Application, _countof(Item->Application));
    }
}

static
void
ReadAssociations(
    _In_ DefaultPage *Page,
    _In_ HKEY Root,
    _In_ BOOL UserOnly)
{
    for (DWORD i = 0; ; ++i)
    {
        Association item = {};
        DWORD count = _countof(item.Name);
        LSTATUS status = RegEnumKeyExW(Root, i, item.Name, &count, NULL, NULL, NULL, NULL);
        if (status == ERROR_MORE_DATA)
            continue;
        if (status != ERROR_SUCCESS)
            break;
        if (count < 2)
            continue;
        item.Protocol = *item.Name != L'.';
        if (UserOnly)
        {
            WCHAR choice[MAX_PATH + 16];
            StringCchPrintfW(choice, _countof(choice), L"%s\\UserChoice", item.Name);
            HKEY key;
            if (item.Protocol || SHGetValueW(Root, choice, L"ProgId", NULL, NULL, NULL))
                continue;
            if (!RegOpenKeyExW(HKEY_CLASSES_ROOT, item.Name, 0, KEY_READ, &key))
            {
                RegCloseKey(key);
                continue;
            }
        }
        if (item.Protocol)
        {
            if (SHGetValueW(Root, item.Name, L"URL Protocol", NULL, NULL, NULL))
                continue;
            DWORD bytes = sizeof(item.Description);
            if (RegGetValueW(Root, item.Name, NULL, RRF_RT_REG_SZ, NULL, item.Description, &bytes))
                LoadStringW(g_Instance, IDS_PROTOCOL, item.Description, _countof(item.Description));
            else if (!StrCmpNIW(item.Description, L"URL:", 4))
                MoveMemory(item.Description, item.Description + 4,
                           (lstrlenW(item.Description + 4) + 1) * sizeof(WCHAR));
            SHFILEINFOW info = {};
            if (SHGetFileInfoW(L"link.url", FILE_ATTRIBUTE_NORMAL, &info, sizeof(info),
                               SHGFI_USEFILEATTRIBUTES | SHGFI_SMALLICON | SHGFI_SYSICONINDEX))
                item.Icon = info.iIcon;
        }
        else
        {
            SHFILEINFOW info = {};
            if (SHGetFileInfoW(item.Name, FILE_ATTRIBUTE_NORMAL, &info, sizeof(info),
                               SHGFI_USEFILEATTRIBUTES | SHGFI_SMALLICON | SHGFI_SYSICONINDEX | SHGFI_TYPENAME))
            {
                item.Icon = info.iIcon;
                StringCchCopyW(item.Description, _countof(item.Description), info.szTypeName);
            }
            if (!*item.Description)
                LoadStringW(g_Instance, IDS_FILE, item.Description, _countof(item.Description));
        }
        LookupProgram(&item);
        if (DSA_InsertItem(Page->Items, DSA_APPEND, &item) < 0)
            break;
    }
}

static
int
CALLBACK
CompareItems(
    _In_ LPARAM First,
    _In_ LPARAM Second,
    _In_ LPARAM Context)
{
    DefaultPage *page = (DefaultPage *)Context;
    Association *a = (Association *)First, *b = (Association *)Second;
    int result = 0;
    if (page->Column == 1)
        result = lstrcmpiW(a->Description, b->Description);
    else if (page->Column == 2)
        result = lstrcmpiW(a->Application, b->Application);
    if (!result)
        result = lstrcmpiW(a->Name, b->Name);
    return page->Direction * result;
}

static
Association *
GetSelection(
    _In_ DefaultPage *Page)
{
    LVITEMW item = {LVIF_PARAM};
    item.iItem = ListView_GetNextItem(Page->List, -1, LVNI_SELECTED);
    if (item.iItem < 0 || !ListView_GetItem(Page->List, &item))
        return NULL;
    return (Association *)item.lParam;
}

static
void
ShowItems(
    _In_ DefaultPage *Page)
{
    HWND list = Page->List;
    Association *current = GetSelection(Page);
    BOOL protocol = SendDlgItemMessageW(Page->Dialog, IDC_GROUP, CB_GETCURSEL, 0, 0) == 1;
    WCHAR query[128];
    GetDlgItemTextW(Page->Dialog, IDC_SEARCH, query, _countof(query));
    SendMessageW(list, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(list);
    for (int i = 0; i < DSA_GetItemCount(Page->Items); ++i)
    {
        Association *item = (Association *)DSA_GetItemPtr(Page->Items, i);
        if (protocol != item->Protocol ||
            (*query && !StrStrIW(item->Name, query) && !StrStrIW(item->Description, query) &&
             !StrStrIW(item->Application, query)))
            continue;

        LVITEMW row = {LVIF_TEXT | LVIF_IMAGE | LVIF_PARAM};
        row.iItem = ListView_GetItemCount(list);
        row.pszText = item->Name;
        row.iImage = item->Icon;
        row.lParam = (LPARAM)item;
        int index = ListView_InsertItem(list, &row);
        if (index < 0)
            continue;
        ListView_SetItemText(list, index, 1, item->Description);
        ListView_SetItemText(list, index, 2, item->Application);
        if (current == item)
            ListView_SetItemState(list, index, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    }
    ListView_SortItems(list, CompareItems, (LPARAM)Page);
    int selected = ListView_GetNextItem(list, -1, LVNI_SELECTED);
    if (selected < 0 && ListView_GetItemCount(list))
    {
        selected = 0;
        ListView_SetItemState(list, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    }
    if (selected >= 0)
        ListView_EnsureVisible(list, selected, FALSE);
    SendMessageW(list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(list, NULL, TRUE);

    WCHAR format[64], text[128];
    int count = ListView_GetItemCount(list);
    if (count == 1)
        LoadStringW(g_Instance, IDS_SINGLE, text, _countof(text));
    else
    {
        LoadStringW(g_Instance, IDS_COUNT, format, _countof(format));
        StringCchPrintfW(text, _countof(text), format, count);
    }
    SetDlgItemTextW(Page->Dialog, IDC_COUNT, text);
    if (selected < 0)
        EnableWindow(GetDlgItem(Page->Dialog, IDC_CHANGE), FALSE);
}

static
void
ChangeProgram(
    _In_ DefaultPage *Page)
{
    Association *item = GetSelection(Page);
    if (!item || !IsWindowEnabled(GetDlgItem(Page->Dialog, IDC_CHANGE)))
        return;

    OPENASINFO info = {NULL, item->Name, OAIF_REGISTER_EXT | OAIF_FORCE_REGISTRATION};
    if (item->Protocol)
        info.oaifInFlags |= OAIF_URL_PROTOCOL;
    HRESULT hr = SHOpenWithDialog(Page->Dialog, &info);
    if (hr == S_OK)
    {
        LookupProgram(item);
        ShowItems(Page);
    }
    else if (FAILED(hr) && hr != HRESULT_FROM_WIN32(ERROR_CANCELLED))
    {
        WCHAR text[128], title[64];
        LoadStringW(g_Instance, IDS_FAILED, text, _countof(text));
        GetWindowTextW(Page->Dialog, title, _countof(title));
        MessageBoxW(Page->Dialog, text, title, MB_ICONERROR);
    }
}

static
void
InitializePage(
    _In_ HWND Dialog,
    _Inout_ DefaultPage *Page)
{
    Page->Dialog = Dialog;
    Page->List = GetDlgItem(Dialog, IDC_TYPES);
    SendDlgItemMessageW(Dialog, IDC_SEARCH, EM_SETLIMITTEXT, 127, 0);
    Page->Direction = 1;
    OrbitDialog::Attach(Dialog);
    LOGFONTW font;
    if (GetObjectW((HFONT)SendMessageW(Dialog, WM_GETFONT, 0, 0), sizeof(font), &font))
    {
        font.lfHeight = MulDiv(font.lfHeight, 4, 3);
        Page->Heading = CreateFontIndirectW(&font);
        if (Page->Heading)
            SendDlgItemMessageW(Dialog, IDC_TITLE, WM_SETFONT, (WPARAM)Page->Heading, TRUE);
    }
    HWND list = Page->List;
    ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
    SHFILEINFOW file;
    HIMAGELIST icons = (HIMAGELIST)SHGetFileInfoW(L"document.txt", FILE_ATTRIBUTE_NORMAL,
                                                  &file, sizeof(file), SHGFI_SYSICONINDEX |
                                                  SHGFI_USEFILEATTRIBUTES | SHGFI_SMALLICON);
    ListView_SetImageList(list, icons, LVSIL_SMALL);
    RECT area;
    GetClientRect(list, &area);
    int widths[] = {18, 43, 39};
    WCHAR text[80];
    for (int i = 0; i < 3; ++i)
    {
        LVCOLUMNW column = {LVCF_WIDTH | LVCF_TEXT};
        LoadStringW(g_Instance, IDS_COLUMN_NAME + i, text, _countof(text));
        column.pszText = text;
        column.cx = MulDiv(area.right - GetSystemMetrics(SM_CXVSCROLL) - 2, widths[i], 100);
        ListView_InsertColumn(list, i, &column);
    }
    for (int i = IDS_FILES; i <= IDS_PROTOCOLS; ++i)
    {
        LoadStringW(g_Instance, i, text, _countof(text));
        SendDlgItemMessageW(Dialog, IDC_GROUP, CB_ADDSTRING, 0, (LPARAM)text);
    }
    SendDlgItemMessageW(Dialog, IDC_GROUP, CB_SETCURSEL, 0, 0);
    HCURSOR old = SetCursor(LoadCursorW(NULL, IDC_WAIT));
    ReadAssociations(Page, HKEY_CLASSES_ROOT, FALSE);
    HKEY user;
    if (!RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts",
                       0, KEY_READ, &user))
    {
        ReadAssociations(Page, user, TRUE);
        RegCloseKey(user);
    }
    ShowItems(Page);
    SetCursor(old);
}

static
INT_PTR
CALLBACK
DefaultDialog(
    _In_ HWND Dialog,
    _In_ UINT Message,
    _In_ WPARAM WParam,
    _In_ LPARAM LParam)
{
    DefaultPage *page = (DefaultPage *)GetWindowLongPtrW(Dialog, DWLP_USER);
    if (Message == WM_INITDIALOG)
    {
        SetWindowLongPtrW(Dialog, DWLP_USER, LParam);
        InitializePage(Dialog, (DefaultPage *)LParam);
        return TRUE;
    }
    if (!page)
        return FALSE;
    if (Message == WM_COMMAND)
    {
        switch (LOWORD(WParam))
        {
            case IDC_SEARCH:
            case IDC_GROUP:
                if (HIWORD(WParam) == EN_CHANGE || HIWORD(WParam) == CBN_SELCHANGE)
                    ShowItems(page);
                return TRUE;
            case IDC_CHANGE:
                ChangeProgram(page);
                return TRUE;
            case IDOK:
                if (GetFocus() == page->List || GetFocus() == GetDlgItem(Dialog, IDC_SEARCH))
                {
                    ChangeProgram(page);
                    return TRUE;
                }
                EndDialog(Dialog, IDOK);
                return TRUE;
            case IDCANCEL:
                EndDialog(Dialog, LOWORD(WParam));
                return TRUE;
        }
    }
    else if (Message == WM_NOTIFY && ((NMHDR *)LParam)->hwndFrom == page->List)
    {
        switch (((NMHDR *)LParam)->code)
        {
            case LVN_ITEMCHANGED:
            {
                Association *item = GetSelection(page);
                EnableWindow(GetDlgItem(Dialog, IDC_CHANGE), item && !SHRestricted(REST_NOFILEASSOCIATE) &&
                             !PathMatchSpecW(item->Name, L".exe;.bat;.cmd;.com;.pif;.scr;.lnk;file"));
                break;
            }
            case LVN_COLUMNCLICK:
            {
                int column = ((NMLISTVIEW *)LParam)->iSubItem;
                page->Direction = column == page->Column ? -page->Direction : 1;
                page->Column = column;
                ListView_SortItems(page->List, CompareItems, (LPARAM)page);
                break;
            }
            case NM_DBLCLK:
                if (((NMITEMACTIVATE *)LParam)->iItem >= 0)
                    ChangeProgram(page);
                break;
            case NM_RETURN:
                ChangeProgram(page);
                break;
        }
    }
    return FALSE;
}

extern "C"
LONG
WINAPI
CPlApplet(
    _In_opt_ HWND Owner,
    _In_ UINT Message,
    _In_ LPARAM Param1,
    _In_ LPARAM Param2)
{
    switch (Message)
    {
        case CPL_INIT:
        case CPL_GETCOUNT:
            return 1;
        case CPL_INQUIRE:
        {
            CPLINFO *info = (CPLINFO *)Param2;
            info->idIcon = IDI_DEFAULTS;
            info->idName = IDS_NAME;
            info->idInfo = IDS_DESCRIPTION;
            info->lData = 0;
            break;
        }
        case CPL_DBLCLK:
        case CPL_STARTWPARMSW:
        {
            INITCOMMONCONTROLSEX controls = {sizeof(controls), ICC_LISTVIEW_CLASSES};
            InitCommonControlsEx(&controls);
            HRESULT hr = CoInitialize(NULL);
            DefaultPage page = {};
            page.Items = DSA_Create(sizeof(Association), 32);
            if (page.Items)
            {
                DialogBoxParamW(g_Instance, MAKEINTRESOURCEW(IDD_DEFAULTS), Owner, DefaultDialog, (LPARAM)&page);
                DSA_Destroy(page.Items);
            }
            if (page.Heading)
                DeleteObject(page.Heading);
            if (SUCCEEDED(hr))
                CoUninitialize();
            return Message == CPL_STARTWPARMSW;
        }
    }
    return 0;
}

BOOL
WINAPI
DllMain(
    _In_ HINSTANCE Instance,
    _In_ DWORD Reason,
    _In_opt_ PVOID Reserved)
{
    if (Reason == DLL_PROCESS_ATTACH)
    {
        g_Instance = Instance;
        DisableThreadLibraryCalls(Instance);
    }
    return TRUE;
}
