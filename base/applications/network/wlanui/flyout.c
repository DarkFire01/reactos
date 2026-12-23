/*
 * PROJECT:     ReactOS Wireless Network Connection
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Notification area and wireless network flyout
 */

#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <shellapi.h>
#include <dbt.h>
#include <dwmapi.h>
#include <strsafe.h>

#include "resource.h"
#include "wifi.h"

#define WM_WIFI_TRAY (WM_APP + 2)
#define WM_WIFI_OPEN (WM_APP + 3)
#define WIFI_POLL 1
#define WIFI_DEVICE_CHANGE 2

static const GUID NetworkIcon =
    { 0x7820ae74, 0x23e3, 0x4229, { 0x82, 0xc1, 0xe4, 0x1c, 0xb6, 0x7d, 0x5b, 0x9c } };
static const WCHAR WindowClass[] = L"ReactOS_WirelessFlyout";

static HINSTANCE Instance;
static HWND Window, List, Adapter, Key;
static HBRUSH PanelBrush;
static HFONT TitleFont, TextFont, LinkFont;
static UINT Dpi, TaskbarCreated, Notice;
static BOOL Tray, Added, Glass, Busy, ScanPending, Joining, InMenu;
static DWORD Dismissed;
static ST_WIFI_OPERATION Operation;
static PST_WIFI_JOB State, Pending;
static GUID SelectedInterface;
static BOOL HaveInterface;
static int Width, Height, ListTop, ListBottom, Footer, RowHeight, Frame;
static WLAN_AVAILABLE_NETWORK Current;
static WCHAR Strings[IDS_UNCONFIRMED - IDS_WIFI + 1][112];

static LPCWSTR
Text(
    _In_ UINT Id)
{
    return Strings[Id - IDS_WIFI];
}

static int
Px(
    _In_ int Value)
{
    return MulDiv(Value, Dpi, 96);
}

static VOID
Fill(
    _In_ HDC Dc,
    _In_ int Left,
    _In_ int Top,
    _In_ int Right,
    _In_ int Bottom,
    _In_ COLORREF Color)
{
    RECT Area = { Left, Top, Right, Bottom };
    COLORREF Old = SetDCBrushColor(Dc, Color);
    FillRect(Dc, &Area, GetStockObject(DC_BRUSH));
    SetDCBrushColor(Dc, Old);
}

static VOID
Label(
    _In_ HDC Dc,
    _In_ HFONT Font,
    _In_ LPCWSTR Name,
    _In_ RECT Area,
    _In_ COLORREF Color,
    _In_ UINT Flags)
{
    HGDIOBJ Old = SelectObject(Dc, Font);
    SetTextColor(Dc, Color);
    SetBkMode(Dc, TRANSPARENT);
    DrawTextW(Dc, Name, -1, &Area, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX | Flags);
    SelectObject(Dc, Old);
}

static VOID
SignalBars(
    _In_ HDC Dc,
    _In_ int X,
    _In_ int Y,
    _In_ DWORD Quality)
{
    int Count = (int)((min(Quality, 100) + 19) / 20);
    for (int i = 0; i < 5; ++i)
    {
        int Left = X + Px(i * 4);
        int Top = Y - Px(4 + 3 * i);
        Fill(Dc, Left, Top, Left + Px(3), Y, i < Count ? RGB(46, 118, 50) : RGB(177, 190, 201));
        Fill(Dc, Left + 1, Top + 1, Left + Px(3) - 1, Y - 1,
             i < Count ? RGB(135, 217, 85) : RGB(232, 239, 243));
    }
}

static HICON
MakeTrayIcon(
    _In_ BOOL Connected,
    _In_ DWORD Quality)
{
    BITMAPINFO Info = {0};
    DWORD *Bits;
    Info.bmiHeader.biSize = sizeof(Info.bmiHeader);
    Info.bmiHeader.biWidth = 16;
    Info.bmiHeader.biHeight = -16;
    Info.bmiHeader.biPlanes = 1;
    Info.bmiHeader.biBitCount = 32;
    HBITMAP Color = CreateDIBSection(NULL, &Info, DIB_RGB_COLORS, (PVOID *)&Bits, NULL, 0);
    if (!Color)
        return NULL;

    WORD Mask[16] = {0};
    int Count = Connected ? (int)((min(Quality, 100) + 19) / 20) : 0;
    for (int y = 0; y < 16; ++y)
    {
        for (int x = 0; x < 16; ++x)
        {
            int Bar = x / 3;
            int Top = 12 - 3 * Bar;
            DWORD Pixel = 0;
            if (Bar < 5 && y >= Top)
                Pixel = (x % 3 == 0 || y == Top || y == 15) ? 0xff24435b :
                        Bar < Count ? 0xffffffff : 0xff91a7b6;
            if (!Connected && x >= 8 && y >= 8)
            {
                int Distance = min(abs(x - y), abs(x + y - 23));
                if (Distance < 3)
                    Pixel = Distance < 2 ? 0xffed3924 : 0xffffffff;
            }
            Bits[y * 16 + x] = Pixel;
            if (!Pixel)
                ((BYTE *)Mask)[2 * y + x / 8] |= 0x80 >> (x % 8);
        }
    }

    ICONINFO Icon = {TRUE, 0, 0, CreateBitmap(16, 16, 1, 1, Mask), Color};
    HICON Result = Icon.hbmMask ? CreateIconIndirect(&Icon) : NULL;
    DeleteObject(Icon.hbmMask);
    DeleteObject(Color);
    return Result;
}

static VOID
NetworkName(
    _In_ const DOT11_SSID *Ssid,
    _Out_writes_(Count) LPWSTR Name,
    _In_ DWORD Count)
{
    StSsidText(Ssid, Name, Count);
    if (!Name[0])
        StringCchCopyW(Name, Count, Text(IDS_HIDDEN));
    for (LPWSTR Ch = Name; *Ch; ++Ch)
    {
        if (*Ch < L' ')
            *Ch = L' ';
    }
}

static VOID
UpdateTray(
    _In_ BOOL Remove)
{
    if (!Tray)
        return;
    NOTIFYICONDATAW Data = {sizeof(Data)};
    Data.hWnd = Window;
    Data.uID = 1;
    Data.uFlags = NIF_GUID;
    Data.guidItem = NetworkIcon;
    if (Remove || !HaveInterface)
    {
        if (Added)
            Shell_NotifyIconW(NIM_DELETE, &Data);
        Added = FALSE;
        return;
    }

    BOOL Connected = State && State->Connected;
    DWORD Quality = 0;
    Data.uCallbackMessage = WM_WIFI_TRAY;
    Data.uFlags |= NIF_TIP | NIF_MESSAGE | NIF_ICON;
    if (Connected)
    {
        WCHAR Name[64];
        NetworkName(&State->Connection.wlanAssociationAttributes.dot11Ssid, Name, _countof(Name));
        Quality = State->Connection.wlanAssociationAttributes.wlanSignalQuality;
        StringCchPrintfW(Data.szTip, _countof(Data.szTip), Text(IDS_STATUS), Name, min(Quality, 100));
    }
    else
    {
        UINT Id = !State ? IDS_CHECKING : State->OpenError ? IDS_NO_SERVICE :
                  !HaveInterface ? IDS_NO_ADAPTER : IDS_NOT_CONNECTED;
        StringCchPrintfW(Data.szTip, _countof(Data.szTip), L"%s: %s", Text(IDS_WIFI), Text(Id));
    }

    Data.hIcon = MakeTrayIcon(Connected, Quality);
    if (!Data.hIcon)
        return;
    if (!Added || !Shell_NotifyIconW(NIM_MODIFY, &Data))
    {
        Added = Shell_NotifyIconW(NIM_ADD, &Data);
        if (Added)
        {
            Data.uVersion = NOTIFYICON_VERSION_4;
            Shell_NotifyIconW(NIM_SETVERSION, &Data);
        }
    }
    DestroyIcon(Data.hIcon);
}

static PWLAN_AVAILABLE_NETWORK
SelectedNetwork(VOID)
{
    int Index = ListBox_GetCurSel(List);
    if (Index == LB_ERR)
        return NULL;
    return (PWLAN_AVAILABLE_NETWORK)ListBox_GetItemData(List, Index);
}

static BOOL
IsCurrent(
    _In_ const WLAN_AVAILABLE_NETWORK *Network)
{
    return State && State->Connected &&
           StSameSsid(&Network->dot11Ssid, &State->Connection.wlanAssociationAttributes.dot11Ssid);
}

static BOOL
CanConnect(
    _In_ const WLAN_AVAILABLE_NETWORK *Network)
{
    return Network->dot11Ssid.uSSIDLength && Network->bNetworkConnectable && StCanJoin(Network);
}

static VOID
InsertNetwork(
    _In_ PWLAN_AVAILABLE_NETWORK Network)
{
    if (!Network->dot11Ssid.uSSIDLength && !IsCurrent(Network))
        return;
    int Index = 0;
    for (; Index < ListBox_GetCount(List); ++Index)
    {
        PWLAN_AVAILABLE_NETWORK Other = (PWLAN_AVAILABLE_NETWORK)ListBox_GetItemData(List, Index);
        if (IsCurrent(Network) || (!IsCurrent(Other) && Network->wlanSignalQuality > Other->wlanSignalQuality))
            break;
    }
    WCHAR Name[64];
    NetworkName(&Network->dot11Ssid, Name, _countof(Name));
    Index = ListBox_InsertString(List, Index, Name);
    if (Index >= 0)
        ListBox_SetItemData(List, Index, (LPARAM)Network);
}

static VOID
LoadNetworks(VOID)
{
    SendMessageW(List, WM_SETREDRAW, FALSE, 0);
    ListBox_ResetContent(List);
    ComboBox_ResetContent(Adapter);
    if (State->Interfaces)
    {
        for (DWORD i = 0; i < State->Interfaces->dwNumberOfItems; ++i)
        {
            WLAN_INTERFACE_INFO *Info = &State->Interfaces->InterfaceInfo[i];
            int Index = ComboBox_AddString(Adapter, Info->strInterfaceDescription);
            if (Index >= 0 && IsEqualGUID(&SelectedInterface, &Info->InterfaceGuid))
                ComboBox_SetCurSel(Adapter, Index);
        }
    }

    BOOL Found = FALSE;
    if (State->Networks)
    {
        for (DWORD i = 0; i < State->Networks->dwNumberOfItems; ++i)
        {
            PWLAN_AVAILABLE_NETWORK Network = &State->Networks->Network[i];
            if (IsCurrent(Network))
                Found = TRUE;
            InsertNetwork(Network);
        }
    }

    if (State->Connected && !Found)
    {
        ZeroMemory(&Current, sizeof(Current));
        Current.dot11Ssid = State->Connection.wlanAssociationAttributes.dot11Ssid;
        Current.wlanSignalQuality = State->Connection.wlanAssociationAttributes.wlanSignalQuality;
        Current.bSecurityEnabled = State->Connection.wlanSecurityAttributes.bSecurityEnabled;
        Current.dot11DefaultAuthAlgorithm = State->Connection.wlanSecurityAttributes.dot11AuthAlgorithm;
        InsertNetwork(&Current);
    }
    SendMessageW(List, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(List, NULL, TRUE);
}

static VOID
PositionFlyout(VOID)
{
    NOTIFYICONIDENTIFIER Id = {sizeof(Id)};
    Id.hWnd = Window;
    Id.uID = 1;
    Id.guidItem = NetworkIcon;
    RECT Anchor;
    HWND Taskbar = FindWindowW(L"Shell_TrayWnd", NULL);
    BOOL HaveAnchor = Added && SUCCEEDED(Shell_NotifyIconGetRect(&Id, &Anchor)) &&
                      !IsRectEmpty(&Anchor);
    if (!HaveAnchor && !GetWindowRect(Taskbar, &Anchor))
        SetRectEmpty(&Anchor);

    MONITORINFO Monitor = {sizeof(Monitor)};
    GetMonitorInfoW(MonitorFromRect(&Anchor, MONITOR_DEFAULTTOPRIMARY), &Monitor);
    RECT Work = Monitor.rcWork;
    int Gap = Px(5);
    int X = Work.right - Width - Gap;
    int Y = Work.bottom - Height - Gap;
    if (!IsRectEmpty(&Anchor))
    {
        if (Anchor.right <= Work.left || Anchor.left >= Work.right)
        {
            if (Anchor.right <= Work.left)
                X = Work.left + Gap;
            if (HaveAnchor)
                Y = min(Y, (Anchor.top + Anchor.bottom - Height) / 2);
        }
        else
        {
            if (Anchor.bottom <= Work.top)
                Y = Work.top + Gap;
            if (HaveAnchor)
                X = min(X, (Anchor.left + Anchor.right - Width) / 2);
        }
    }
    SetWindowPos(Window, HWND_TOPMOST, max(Work.left, X), max(Work.top, Y), Width, Height,
                 SWP_NOACTIVATE | SWP_NOCOPYBITS);
}

static VOID
SetFrame(VOID)
{
    BOOL Enabled = FALSE;
    MARGINS Margins = {Frame, Frame, Frame, Frame};
    DwmIsCompositionEnabled(&Enabled);
    Glass = Enabled && SUCCEEDED(DwmExtendFrameIntoClientArea(Window, &Margins));
}

static VOID
Place(
    _In_ UINT Id,
    _In_ BOOL Visible,
    _In_ int X,
    _In_ int Y,
    _In_ int W,
    _In_ int H)
{
    HWND Control = GetDlgItem(Window, Id);
    SetWindowPos(Control, NULL, X, Y, W, H, SWP_NOZORDER | SWP_NOACTIVATE |
                 (Visible ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
}

static VOID
Layout(VOID)
{
    PWLAN_AVAILABLE_NETWORK Pick = SelectedNetwork();
    BOOL Connected = Pick && IsCurrent(Pick);
    BOOL Action = Pick && (Connected || CanConnect(Pick));
    BOOL Password = Action && !Connected && Pick->bSecurityEnabled && Joining;
    int Count = ListBox_GetCount(List);
    int Extra = Count ? Px(Password ? 87 : 42) : 0;
    int Left = Frame + Px(11);
    int Right = Width - Left;
    int Button = Px(90);
    int Gap = Px(6);
    int ScanY = Frame + Px(59);

    ListTop = Frame + Px(89);
    ListBottom = ListTop + (Count ? min(Count, 7) * RowHeight : Px(50));
    Footer = ListBottom + Extra;
    int NewHeight = Footer + Px(37) + Frame;
    if (Height != NewHeight || !IsWindowVisible(Window))
    {
        Height = NewHeight;
        PositionFlyout();
    }

    Place(IDC_ADAPTER, ComboBox_GetCount(Adapter) > 1, Left, ScanY,
          Right - Left - Px(82), Px(150));
    Place(IDC_SCAN, TRUE, Right - Px(72), ScanY, Px(72), Px(23));
    Place(IDC_NETWORKS, Count > 0, Frame + 1, ListTop, Width - 2 * Frame - 2, ListBottom - ListTop);
    Place(IDC_KEYLABEL, Password, Left, ListBottom + Px(5), Right - Left, Px(18));
    Place(IDC_KEY, Password, Left, ListBottom + Px(25), Right - Left, Px(22));
    Place(IDC_CONNECT, Action, Right - Button, Footer - Px(32), Button, Px(24));
    Place(IDC_CANCEL_JOIN, Password, Right - Button * 2 - Gap, Footer - Px(32), Button, Px(24));
    Place(IDC_SETTINGS, TRUE, Frame + 1, Footer + 1, Width - 2 * Frame - 2, Height - Footer - Frame - 2);

    SetDlgItemTextW(Window, IDC_CONNECT, Text(Connected ? IDS_DISCONNECT : IDS_CONNECT));
    EnableWindow(GetDlgItem(Window, IDC_CONNECT), !Busy);
    EnableWindow(GetDlgItem(Window, IDC_SCAN), !Busy);
    EnableWindow(Adapter, !Busy);
    EnableWindow(Key, !Busy);
    EnableWindow(GetDlgItem(Window, IDC_CANCEL_JOIN), !Busy);
    RedrawWindow(Window, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
}

static VOID
PaintHeader(
    _In_ HDC Dc)
{
    BOOL Connected = State && State->Connected;
    WCHAR Name[64];
    LPCWSTR Title = Text(IDS_NOT_CONNECTED);
    LPCWSTR Subtitle = Text(IDS_NO_NETWORK);
    if (Connected)
    {
        NetworkName(&State->Connection.wlanAssociationAttributes.dot11Ssid, Name, _countof(Name));
        Title = Name;
        Subtitle = Text(IDS_CONNECTED);
    }
    else if (!State || (Busy && !HaveInterface))
        Subtitle = Text(IDS_CHECKING);
    else if (State->OpenError)
        Subtitle = Text(IDS_NO_SERVICE);
    else if (!HaveInterface)
        Subtitle = Text(IDS_NO_ADAPTER);
    else if (ListBox_GetCount(List) > 0)
        Subtitle = Text(IDS_AVAILABLE);

    if (Busy && Operation != StWifiStatus)
        Subtitle = Text(Operation == StWifiConnect ? IDS_CONNECTING :
                        Operation == StWifiDisconnect ? IDS_DISCONNECTING : IDS_SCANNING);
    else if (Notice)
        Subtitle = Text(Notice);

    HICON Icon = LoadImageW(Instance, MAKEINTRESOURCEW(Connected ? IDI_WLANUI : IDI_OFFLINE),
                            IMAGE_ICON, Px(32), Px(32), LR_SHARED);
    DrawIconEx(Dc, Frame + Px(11), Frame + Px(11), Icon, Px(32), Px(32), 0, NULL, DI_NORMAL);
    RECT R = {Frame + Px(53), Frame + Px(7), Width - Frame - Px(7), Frame + Px(29)};
    Label(Dc, TitleFont, Title, R, RGB(15, 68, 110), 0);
    R.top = R.bottom;
    R.bottom += Px(18);
    Label(Dc, TextFont, Subtitle, R, Notice ? RGB(155, 54, 23) : RGB(57, 74, 87), 0);
}

static VOID
PaintFlyout(
    _In_ HDC Dc)
{
    int L = Frame, R = Width - Frame, T = Frame + Px(52);
    int Edge = Height - Frame;
    COLORREF Line = RGB(184, 209, 226);
    Fill(Dc, 0, 0, Width, Height, Glass ? RGB(0, 0, 0) : RGB(144, 188, 210));
    RECT Border = {0, 0, Width, Height};
    SetDCBrushColor(Dc, RGB(44, 84, 113));
    FrameRect(Dc, &Border, GetStockObject(DC_BRUSH));
    InflateRect(&Border, -1, -1);
    SetDCBrushColor(Dc, RGB(209, 231, 241));
    FrameRect(Dc, &Border, GetStockObject(DC_BRUSH));
    Fill(Dc, L - 1, L - 1, R + 1, Edge + 1, RGB(83, 124, 150));
    Fill(Dc, L, L, R, Edge, RGB(255, 255, 255));
    PaintHeader(Dc);

    Fill(Dc, L, T, R, ListTop, RGB(233, 244, 251));
    Fill(Dc, L, T, R, T + 1, Line);
    Fill(Dc, L, ListTop - 1, R, ListTop, Line);
    if (ComboBox_GetCount(Adapter) <= 1)
    {
        RECT Heading = {L + Px(11), T, R - Px(87), ListTop};
        Label(Dc, TextFont, Text(IDS_NETWORKS), Heading, RGB(25, 73, 112), 0);
    }

    if (!ListBox_GetCount(List))
    {
        UINT Id = !State || Busy ? IDS_CHECKING : State->OpenError ? IDS_SERVICE_HELP :
                  !HaveInterface ? IDS_ADAPTER_HELP : IDS_EMPTY_HELP;
        RECT Hint = {L + Px(8), ListTop, R - Px(8), ListBottom};
        Label(Dc, TextFont, Text(Id), Hint, RGB(64, 79, 93), DT_CENTER);
    }

    PWLAN_AVAILABLE_NETWORK Pick = SelectedNetwork();
    if (Footer > ListBottom)
    {
        RECT Panel = {L, ListBottom, R, Footer};
        FillRect(Dc, &Panel, PanelBrush);
        Fill(Dc, L, ListBottom, R, ListBottom + 1, Line);
        if (!Pick)
        {
            RECT Hint = {L + Px(11), ListBottom, R - Px(11), Footer};
            Label(Dc, TextFont, Text(IDS_SELECT), Hint, RGB(35, 70, 97), 0);
        }
        else if (!Joining)
        {
            BOOL Supported = IsCurrent(Pick) || CanConnect(Pick);
            RECT Info = {L + Px(11), ListBottom, R - Px(Supported ? 109 : 10), Footer};
            WCHAR Detail[96];
            StringCchPrintfW(Detail, _countof(Detail), Text(IDS_STATUS), StSecurityText(Pick),
                             min(Pick->wlanSignalQuality, 100));
            Label(Dc, TextFont, Supported ? Detail : Text(IDS_UNSUPPORTED), Info, RGB(35, 70, 97), 0);
        }
    }
    Fill(Dc, L, Footer, R, Footer + 1, Line);
}

static VOID
DrawItem(
    _In_ const DRAWITEMSTRUCT *Draw)
{
    RECT Area = Draw->rcItem;
    HDC Dc = Draw->hDC;
    if (Draw->CtlID == IDC_SETTINGS)
    {
        UINT Id = State && State->OpenError ? IDS_SERVICE :
                  State && !HaveInterface ? IDS_NO_DEVICE : IDS_CONNECTIONS;
        Fill(Dc, Area.left, Area.top, Area.right, Area.bottom, RGB(239, 246, 251));
        SetBkMode(Dc, TRANSPARENT);
        SetTextColor(Dc, (Draw->itemState & ODS_SELECTED) ? RGB(0, 47, 99) : RGB(0, 94, 167));
        HGDIOBJ Font = SelectObject(Dc, LinkFont);
        DrawTextW(Dc, Text(Id), -1, &Area, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_HIDEPREFIX);
        SelectObject(Dc, Font);
    }
    else if (Draw->CtlID == IDC_NETWORKS && Draw->itemID != (UINT)-1 && Draw->itemData)
    {
        PWLAN_AVAILABLE_NETWORK Network = (PWLAN_AVAILABLE_NETWORK)Draw->itemData;
        WCHAR Name[64];
        NetworkName(&Network->dot11Ssid, Name, _countof(Name));
        BOOL Selected = !!(Draw->itemState & ODS_SELECTED);
        Fill(Dc, Area.left, Area.top, Area.right, Area.bottom, RGB(255, 255, 255));
        if (Selected)
        {
            RECT Hot = Area;
            InflateRect(&Hot, -Px(3), -1);
            Fill(Dc, Hot.left, Hot.top, Hot.right, Hot.bottom, RGB(132, 185, 221));
            InflateRect(&Hot, -1, -1);
            Fill(Dc, Hot.left, Hot.top, Hot.right, Hot.bottom, RGB(218, 239, 253));
        }

        RECT Item = Area;
        Item.left += Px(11);
        Item.right -= Px(118);
        Label(Dc, TextFont, Name, Item, RGB(18, 41, 64), 0);
        Item.left = Item.right + Px(3);
        Item.right = Area.right - Px(40);
        BOOL Here = IsCurrent(Network);
        Label(Dc, TextFont, Text(Here ? IDS_CONNECTED : Network->bSecurityEnabled ? IDS_SECURED : IDS_OPEN),
              Item, Here ? RGB(37, 113, 54) : RGB(85, 106, 124), DT_RIGHT);
        SignalBars(Dc, Area.right - Px(29), (Area.top + Area.bottom) / 2 + Px(8), Network->wlanSignalQuality);
    }
    if (Draw->itemState & ODS_FOCUS)
    {
        InflateRect(&Area, -Px(4), -Px(2));
        DrawFocusRect(Dc, &Area);
    }
}

static VOID
ClearKey(VOID)
{
    SetWindowTextW(Key, L"");
    SendMessageW(Key, EM_EMPTYUNDOBUFFER, 0, 0);
    Joining = FALSE;
}

static VOID
Request(
    _In_ ST_WIFI_OPERATION Action,
    _In_opt_ const WLAN_AVAILABLE_NETWORK *Network)
{
    if (Busy)
    {
        if (Action == StWifiScan)
            ScanPending = TRUE;
        return;
    }

    PST_WIFI_JOB Job = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Job));
    if (Job)
    {
        Job->Window = Window;
        Job->Operation = Action;
        Job->HaveInterface = HaveInterface;
        Job->InterfaceGuid = SelectedInterface;
        if (Network)
            Job->Network = *Network;
        if (Action == StWifiConnect && Network && Network->bSecurityEnabled)
            GetWindowTextW(Key, Job->Passphrase, _countof(Job->Passphrase));

        HANDLE Thread = CreateThread(NULL, 0, StWifiWorker, Job, 0, NULL);
        if (Thread)
        {
            CloseHandle(Thread);
            Pending = Job;
            Busy = TRUE;
            Operation = Action;
            Notice = 0;
            if (Action == StWifiConnect)
                ClearKey();
        }
        else
            StFreeJob(Job);
    }
    if (!Busy)
        Notice = IDS_WORK_ERROR;
    if (IsWindowVisible(Window))
        Layout();
}

static VOID
Complete(
    _In_ PST_WIFI_JOB Job)
{
    Busy = FALSE;
    if (Job->Interfaces)
    {
        HaveInterface = Job->Interfaces->dwNumberOfItems != 0;
        SelectedInterface = Job->HaveInterface || !HaveInterface ? Job->InterfaceGuid :
                            Job->Interfaces->InterfaceInfo[0].InterfaceGuid;
    }
    PST_WIFI_JOB Old = State;
    State = Job;
    if (Job->Operation == StWifiConnect)
    {
        if (Job->Error)
            Notice = IDS_JOIN_ERROR;
        else if (!Job->Connected || !IsCurrent(&Job->Network))
            Notice = IDS_UNCONFIRMED;
    }
    else if (Job->Operation == StWifiDisconnect && Job->Error)
        Notice = IDS_LEAVE_ERROR;
    else if (Job->Error || Job->ListError)
        Notice = IDS_SCAN_ERROR;

    ClearKey();
    LoadNetworks();
    if (Old)
        StFreeJob(Old);
    UpdateTray(FALSE);
    if (IsWindowVisible(Window))
    {
        Layout();
        if (ScanPending)
        {
            ScanPending = FALSE;
            Request(StWifiScan, NULL);
        }
        else if (GetFocus() == Window || !IsWindowVisible(GetFocus()))
            SetFocus(ListBox_GetCount(List) ? List : GetDlgItem(Window, IDC_SCAN));
    }
}

static VOID
ConnectSelected(VOID)
{
    PWLAN_AVAILABLE_NETWORK Pick = SelectedNetwork();
    if (!Pick || Busy)
        return;
    if (IsCurrent(Pick))
    {
        Request(StWifiDisconnect, Pick);
        return;
    }
    if (!CanConnect(Pick))
        return;
    if (Pick->bSecurityEnabled)
    {
        if (!Joining)
        {
            Joining = TRUE;
            Layout();
            SetFocus(Key);
            return;
        }
        if (GetWindowTextLengthW(Key) < ST_PASSPHRASE_MIN)
        {
            Notice = IDS_KEY_ERROR;
            InvalidateRect(Window, NULL, FALSE);
            SetFocus(Key);
            return;
        }
    }
    Request(StWifiConnect, Pick);
}

static VOID
HideFlyout(VOID)
{
    if (!IsWindowVisible(Window))
        return;
    Dismissed = GetTickCount();
    ClearKey();
    ScanPending = FALSE;
    ShowWindow(Window, SW_HIDE);
    ListBox_SetCurSel(List, -1);
    if (!Tray && !Busy)
        PostQuitMessage(0);
}

static VOID
ShowFlyout(VOID)
{
    if (!IsWindowVisible(Window))
    {
        SetFrame();
        Request(StWifiScan, NULL);
        Layout();
        ShowWindow(Window, SW_SHOWNORMAL);
    }
    SetForegroundWindow(Window);
    SetFocus(ListBox_GetCount(List) ? List : GetDlgItem(Window, IDC_SCAN));
}

static VOID
OpenControl(
    _In_ LPCWSTR File,
    _In_opt_ LPCWSTR Parameters)
{
    WCHAR Path[MAX_PATH];
    UINT Length = GetSystemDirectoryW(Path, _countof(Path));
    if (!Length || Length >= _countof(Path))
        return;
    if (FAILED(StringCchCatW(Path, _countof(Path), L"\\")) ||
        FAILED(StringCchCatW(Path, _countof(Path), File)))
        return;
    HideFlyout();
    ShellExecuteW(NULL, NULL, Path, Parameters, NULL, SW_SHOWNORMAL);
}

static VOID
TrayMenu(VOID)
{
    HMENU Menu = CreatePopupMenu();
    if (!Menu)
        return;
    AppendMenuW(Menu, MF_STRING, IDM_FLYOUT, Text(IDS_ADAPTER_MENU));
    AppendMenuW(Menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(Menu, MF_STRING, IDM_CONNECTIONS, Text(IDS_CONNECTIONS));
    SetMenuDefaultItem(Menu, IDM_FLYOUT, FALSE);
    POINT Point;
    GetCursorPos(&Point);
    HideFlyout();
    InMenu = TRUE;
    SetForegroundWindow(Window);
    UINT Id = TrackPopupMenu(Menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_BOTTOMALIGN | TPM_RIGHTALIGN,
                             Point.x, Point.y, 0, Window, NULL);
    DestroyMenu(Menu);
    InMenu = FALSE;
    if (Id == IDM_FLYOUT)
        ShowFlyout();
    else if (Id == IDM_CONNECTIONS)
        OpenControl(L"control.exe", L"/name Microsoft.NetworkAndSharingCenter");
}

static VOID
Command(
    _In_ UINT Id,
    _In_ UINT Code)
{
    switch (Id)
    {
        case IDC_NETWORKS:
            if (Code == LBN_SELCHANGE)
            {
                ClearKey();
                Notice = 0;
                Layout();
            }
            else if (Code == LBN_DBLCLK)
                ConnectSelected();
            break;

        case IDC_ADAPTER:
            if (Code == CBN_SELCHANGE && State && State->Interfaces && !Busy)
            {
                UINT Index = ComboBox_GetCurSel(Adapter);
                if (Index < State->Interfaces->dwNumberOfItems)
                {
                    ClearKey();
                    ListBox_ResetContent(List);
                    SelectedInterface = State->Interfaces->InterfaceInfo[Index].InterfaceGuid;
                    HaveInterface = TRUE;
                    State->Connected = FALSE;
                    Request(StWifiScan, NULL);
                }
            }
            break;

        case IDC_SCAN:
            ClearKey();
            ListBox_SetCurSel(List, -1);
            Request(StWifiScan, NULL);
            break;

        case IDC_CONNECT:
        case IDOK:
            ConnectSelected();
            break;

        case IDC_CANCEL_JOIN:
        case IDCANCEL:
            if (Joining)
            {
                ClearKey();
                Notice = 0;
                Layout();
                SetFocus(List);
            }
            else
                HideFlyout();
            break;

        case IDC_SETTINGS:
            if (State && State->OpenError)
                OpenControl(L"servman.exe", NULL);
            else if (State && !HaveInterface)
                OpenControl(L"devmgmt.exe", NULL);
            else
                OpenControl(L"control.exe", L"/name Microsoft.NetworkAndSharingCenter");
            break;
    }
}

static INT_PTR
CALLBACK
FlyoutProc(
    _In_ HWND Dialog,
    _In_ UINT Message,
    _In_ WPARAM Param,
    _In_ LPARAM Data)
{
    if (Message == TaskbarCreated && Message != 0)
    {
        Added = FALSE;
        UpdateTray(FALSE);
        return TRUE;
    }

    switch (Message)
    {
        case WM_INITDIALOG:
        {
            Window = Dialog;
            List = GetDlgItem(Window, IDC_NETWORKS);
            Adapter = GetDlgItem(Window, IDC_ADAPTER);
            Key = GetDlgItem(Window, IDC_KEY);
            SetWindowLongPtrW(List, GWL_STYLE, GetWindowLongPtrW(List, GWL_STYLE) & ~WS_BORDER);
            SetWindowLongPtrW(List, GWL_EXSTYLE, GetWindowLongPtrW(List, GWL_EXSTYLE) & ~WS_EX_CLIENTEDGE);
            TextFont = (HFONT)SendMessageW(Dialog, WM_GETFONT, 0, 0);
            LOGFONTW Font = {0};
            GetObjectW(TextFont, sizeof(Font), &Font);
            Font.lfUnderline = TRUE;
            LinkFont = CreateFontIndirectW(&Font);
            Font.lfUnderline = FALSE;
            Font.lfHeight = -Px(16);
            TitleFont = CreateFontIndirectW(&Font);
            PanelBrush = CreateSolidBrush(RGB(242, 249, 253));
            SendMessageW(Key, EM_SETLIMITTEXT, ST_PASSPHRASE_MAX, 0);
            SendMessageW(List, LB_SETITEMHEIGHT, 0, RowHeight);
            SetTimer(Window, WIFI_POLL, 20000, NULL);
            return TRUE;
        }

        case WM_WIFI_TRAY:
            switch (LOWORD(Data))
            {
                case NIN_SELECT:
                case NIN_KEYSELECT:
                    if (IsWindowVisible(Window))
                    {
                        if (LOWORD(Data) != NIN_KEYSELECT)
                            HideFlyout();
                    }
                    else if (!Dismissed || GetTickCount() - Dismissed > 250)
                        ShowFlyout();
                    break;
                case WM_CONTEXTMENU:
                    TrayMenu();
                    break;
            }
            return TRUE;

        case WM_WIFI_OPEN:
            ShowFlyout();
            return TRUE;

        case WM_WIFI_DONE:
            if (!Pending || Pending != (PST_WIFI_JOB)Data)
                return TRUE;
            Pending = NULL;
            Complete((PST_WIFI_JOB)Data);
            if (!Tray && !IsWindowVisible(Window))
                PostQuitMessage(0);
            return TRUE;

        case WM_ACTIVATE:
            if (LOWORD(Param) == WA_INACTIVE && !InMenu)
                HideFlyout();
            break;

        case WM_CLOSE:
            HideFlyout();
            return TRUE;

        case WM_DEVICECHANGE:
            if (Param == DBT_DEVNODES_CHANGED || Param == DBT_DEVICEARRIVAL ||
                Param == DBT_DEVICEREMOVECOMPLETE)
                SetTimer(Window, WIFI_DEVICE_CHANGE, 700, NULL);
            break;

        case WM_TIMER:
            if (Param == WIFI_DEVICE_CHANGE && !Busy)
            {
                KillTimer(Window, WIFI_DEVICE_CHANGE);
                Request(IsWindowVisible(Window) ? StWifiScan : StWifiStatus, NULL);
            }
            else if (Param == WIFI_POLL && !Busy)
            {
                if (!IsWindowVisible(Window))
                    Request(StWifiStatus, NULL);
                else if (!SelectedNetwork() && !ComboBox_GetDroppedState(Adapter))
                    Request(StWifiScan, NULL);
            }
            break;

        case WM_COMMAND:
            Command(LOWORD(Param), HIWORD(Param));
            return TRUE;

        case WM_MEASUREITEM:
            ((MEASUREITEMSTRUCT *)Data)->itemHeight = RowHeight;
            return TRUE;

        case WM_DRAWITEM:
            DrawItem((const DRAWITEMSTRUCT *)Data);
            return TRUE;

        case WM_CTLCOLORSTATIC:
            if ((HWND)Data == GetDlgItem(Window, IDC_KEYLABEL))
            {
                SetBkMode((HDC)Param, TRANSPARENT);
                return (INT_PTR)PanelBrush;
            }
            break;

        case WM_ERASEBKGND:
            return TRUE;

        case WM_PAINT:
        {
            PAINTSTRUCT Paint;
            HDC Dc = BeginPaint(Window, &Paint);
            PaintFlyout(Dc);
            EndPaint(Window, &Paint);
            return TRUE;
        }

        case WM_DWMCOMPOSITIONCHANGED:
            if (Window && IsWindowVisible(Window))
            {
                SetFrame();
                InvalidateRect(Window, NULL, FALSE);
            }
            break;

        case WM_DISPLAYCHANGE:
        case WM_SETTINGCHANGE:
            if (Window && IsWindowVisible(Window))
                PositionFlyout();
            break;

        case WM_DESTROY:
            KillTimer(Window, WIFI_POLL);
            KillTimer(Window, WIFI_DEVICE_CHANGE);
            UpdateTray(TRUE);
            DeleteObject(PanelBrush);
            DeleteObject(TitleFont);
            DeleteObject(LinkFont);
            PostQuitMessage(0);
            return TRUE;
    }
    return FALSE;
}

int
RunWirelessFlyout(
    _In_ HINSTANCE Module,
    _In_ BOOL StartInTray)
{
    Instance = Module;
    Tray = StartInTray;
    HWND Previous = FindWindowW(WindowClass, NULL);
    if (Previous)
    {
        if (!Tray)
        {
            SetForegroundWindow(Previous);
            PostMessageW(Previous, WM_WIFI_OPEN, 0, 0);
        }
        return 0;
    }

    WNDCLASSW Class = {0};
    Class.lpfnWndProc = DefDlgProcW;
    Class.cbWndExtra = DLGWINDOWEXTRA;
    Class.hInstance = Instance;
    Class.hCursor = LoadCursorW(NULL, IDC_ARROW);
    Class.lpszClassName = WindowClass;
    Class.style = CS_DROPSHADOW;
    if (!RegisterClassW(&Class))
        return 1;

    HDC Dc = GetDC(NULL);
    Dpi = GetDeviceCaps(Dc, LOGPIXELSX);
    ReleaseDC(NULL, Dc);
    Frame = Px(6);
    RowHeight = Px(31);
    Width = Px(336);
    for (UINT Id = IDS_WIFI; Id <= IDS_UNCONFIRMED; ++Id)
        LoadStringW(Instance, Id, Strings[Id - IDS_WIFI], _countof(Strings[0]));
    TaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    if (!CreateDialogParamW(Instance, MAKEINTRESOURCEW(IDD_FLYOUT), NULL, FlyoutProc, 0))
        return 1;

    if (Tray)
        Request(StWifiStatus, NULL);
    else
        ShowFlyout();

    MSG Message;
    while (GetMessageW(&Message, NULL, 0, 0) > 0)
    {
        if (Message.message == WM_KEYDOWN && Message.wParam == VK_RETURN &&
            (Message.hwnd == Key || Message.hwnd == List))
        {
            ConnectSelected();
            continue;
        }
        if (!IsDialogMessageW(Window, &Message))
        {
            TranslateMessage(&Message);
            DispatchMessageW(&Message);
        }
    }
    DestroyWindow(Window);
    return 0;
}

