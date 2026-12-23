#include <precomp.h>
#include "DesktopPages.h"
#include "NetworkAdapters.h"

namespace Panel
{
namespace
{
enum
{
    Diagram = 100, ActiveTitle, SettingsTitle, Empty, RefreshList,
    SetUp, Join, Diagnose, Wired, Wireless, Options, Driver, BackToCenter,
    FirstAdapter = 1000,
    Poll = 1, Reload = 2
};

void
OpenTool(
    _In_ HWND Owner,
    _In_z_ PCWSTR File,
    _In_opt_z_ PCWSTR Arguments = NULL)
{
    WCHAR path[MAX_PATH];
    UINT size = GetSystemDirectoryW(path, ARRAYSIZE(path));
    if (!size || size >= ARRAYSIZE(path) || !PathAppendW(path, File) ||
        (INT_PTR)ShellExecuteW(Owner, NULL, path, Arguments, NULL, SW_SHOWNORMAL) <= 32)
        MessageBoxW(Owner, L"ReactOS could not open this program.", File, MB_ICONWARNING);
}

void
UpdateActivity(
    _In_ HWND Dialog,
    _In_ const NetworkAdapter &Adapter)
{
    WCHAR speed[128], sent[128], received[128];
    ReadTraffic(Adapter, speed, sent, received);
    SetDlgItemTextW(Dialog, IDC_NET_SPEED, speed);
    SetDlgItemTextW(Dialog, IDC_NET_SENT, sent);
    SetDlgItemTextW(Dialog, IDC_NET_RECEIVED, received);
}

INT_PTR
CALLBACK
StatusDialog(
    _In_ HWND Dialog,
    _In_ UINT Msg,
    _In_ WPARAM Param,
    _In_ LPARAM Data)
{
    auto adapter = (const NetworkAdapter *)GetWindowLongPtrW(Dialog, DWLP_USER);
    switch (Msg)
    {
        case WM_INITDIALOG:
        {
            adapter = (const NetworkAdapter *)Data;
            SetWindowLongPtrW(Dialog, DWLP_USER, Data);
            WCHAR title[300];
            StringCchPrintfW(title, ARRAYSIZE(title), L"%s Status", adapter->Name);
            SetWindowTextW(Dialog, title);
            SetDlgItemTextW(Dialog, IDC_NET_NAME, adapter->Name);
            SetDlgItemTextW(Dialog, IDC_NET_DEVICE, adapter->Device);
            if (adapter->Linked && adapter->Ssid[0])
            {
                StringCchPrintfW(title, ARRAYSIZE(title), L"%s (%lu%%)", adapter->Ssid, adapter->Signal);
                SetDlgItemTextW(Dialog, IDC_NET_STATE, title);
            }
            else
                SetDlgItemTextW(Dialog, IDC_NET_STATE, adapter->State());
            SetDlgItemTextW(Dialog, IDC_NET_IPV4, adapter->Address[0] ? adapter->Address : L"Not assigned");
            SetDlgItemTextW(Dialog, IDC_NET_MASK, adapter->Mask);
            SetDlgItemTextW(Dialog, IDC_NET_GATEWAY, adapter->Gateway[0] ? adapter->Gateway : L"None");
            SetDlgItemTextW(Dialog, IDC_NET_DNS, adapter->Dns[0] ? adapter->Dns : L"None");
            SetDlgItemTextW(Dialog, IDC_NET_MAC, adapter->Mac);
            EnableWindow(GetDlgItem(Dialog, IDC_NET_PROPERTIES), adapter->Present && adapter->Index);
            EnableWindow(GetDlgItem(Dialog, IDC_NET_TOGGLE), adapter->Present);
            if (adapter->Disabled)
                SetDlgItemTextW(Dialog, IDC_NET_TOGGLE, L"&Enable");
            UpdateActivity(Dialog, *adapter);
            SetTimer(Dialog, 1, 1000, NULL);
            return TRUE;
        }
        case WM_TIMER:
            if (adapter)
                UpdateActivity(Dialog, *adapter);
            return TRUE;
        case WM_COMMAND:
            if (HIWORD(Param) == BN_CLICKED)
            {
                EndDialog(Dialog, LOWORD(Param));
                return TRUE;
            }
            break;
    }
    return FALSE;
}

INT_PTR
CALLBACK
RenameDialog(
    _In_ HWND Dialog,
    _In_ UINT Msg,
    _In_ WPARAM Param,
    _In_ LPARAM Data)
{
    if (Msg == WM_INITDIALOG)
    {
        SetWindowLongPtrW(Dialog, DWLP_USER, Data);
        SendDlgItemMessageW(Dialog, IDC_NET_NAME, EM_SETLIMITTEXT, 255, 0);
        SetDlgItemTextW(Dialog, IDC_NET_NAME, (PCWSTR)Data);
        return TRUE;
    }
    if (Msg != WM_COMMAND)
        return FALSE;
    if (LOWORD(Param) == IDOK)
    {
        PWSTR name = (PWSTR)GetWindowLongPtrW(Dialog, DWLP_USER);
        GetDlgItemTextW(Dialog, IDC_NET_NAME, name, 256);
        StrTrimW(name, L" \t");
        if (!*name || wcspbrk(name, L"\\/:*?\"<>|\r\n"))
        {
            MessageBoxW(Dialog, L"Enter a valid connection name.", L"Network Connections", MB_ICONWARNING);
            return TRUE;
        }
    }
    else if (LOWORD(Param) != IDCANCEL)
        return FALSE;
    EndDialog(Dialog, LOWORD(Param));
    return TRUE;
}

enum { ShowStatus = 1, Rename, Toggle, Properties, Check };

class NetworkPage : public DesktopPage
{
    NetworkList *Current = NULL;
    NetworkList *Pending = NULL;
    WCHAR Computer[MAX_COMPUTERNAME_LENGTH + 1] = {};
    int Visible = 0;
    bool Busy = false;
    UINT Requested = ShowStatus;
    POINT MenuPoint = {};
    bool Failed = false;
    HFONT Section = NULL;
    struct PageIcon
    {
        UINT Id;
        int Size;
        HICON Image;
    };
    CSimpleArray<PageIcon> Images;

    static LRESULT CALLBACK AdapterProc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
    void Request();
    void Load() override;
    int Layout() override;
    void Select(_In_ int Id, _In_ int Code) override;
    void Draw(_In_ const DRAWITEMSTRUCT &Draw) override;
    void Update(_In_ UINT Msg, _In_ WPARAM Param, _In_ LPARAM Data) override;
    void Action(_In_ int Id, _In_ int Y, _In_z_ PCWSTR Name);
    void Icon(_In_ HDC DC, _In_ UINT Id, _In_ int X, _In_ int Y, _In_ int Size);
    void Map(_In_ HDC DC, _In_ RECT Area);
    void Row(_In_ const DRAWITEMSTRUCT &Draw, _In_ const NetworkAdapter &Adapter);
    void CommandFor(_In_ int Index, _In_ UINT Choice, _In_opt_ const POINT *Point);
    void RunCommand(_In_ const NetworkAdapter &Adapter, _In_ UINT Choice);
    ~NetworkPage() override;
};

NetworkPage::~NetworkPage()
{
    if (Current)
        Current->Release();
    if (Pending)
        Pending->Release();
    for (int i = 0; i < Images.GetSize(); ++i)
        DestroyIcon(Images[i].Image);
    DeleteObject(Section);
}

void
NetworkPage::Request()
{
    if (Pending)
        return;
    KillTimer(Window, Reload);
    Pending = NetworkList::Start();
    Failed = !Pending;
    if (Pending)
        SetTimer(Window, Poll, 120, NULL);
    else
    {
        Reflow();
        SetTimer(Window, Reload, 5000, NULL);
    }
}

void
NetworkPage::Load()
{
    DWORD size = ARRAYSIZE(Computer);
    GetComputerNameW(Computer, &size);
    LOGFONTW font;
    if (GetObjectW(Font, sizeof(font), &font))
    {
        font.lfHeight = -Px(15);
        Section = CreateFontIndirectW(&font);
    }
    if (Page != NetworkSetup)
        Request();
}

void
NetworkPage::Update(
    _In_ UINT Msg,
    _In_ WPARAM Param,
    _In_ LPARAM Data)
{
    if (Msg != WM_TIMER || Busy)
        return;
    if (Param == Reload)
        Request();
    if (Param != Poll || !Pending || !InterlockedCompareExchange(&Pending->Complete, 0, 0))
        return;
    KillTimer(Window, Poll);
    if (!Current || !Current->Equal(*Pending))
    {
        if (Current)
            Current->Release();
        Current = Pending;
        Pending = NULL;
        Reflow();
    }
    else
    {
        Pending->Release();
        Pending = NULL;
    }
    SetTimer(Window, Reload, 5000, NULL);
}

void
NetworkPage::Action(
    _In_ int Id,
    _In_ int Y,
    _In_z_ PCWSTR Name)
{
    Add(Id, WC_BUTTONW, Name, BS_OWNERDRAW | WS_TABSTOP | BS_NOTIFY, Left, Y, Space, 52);
}

int
NetworkPage::Layout()
{
    bool center = Page == NetworkCenter;
    bool diagnostics = Page == NetworkDiagnostics;
    if (Page == NetworkSetup)
    {
        TitleText(L"Set up a new connection or network", L"Choose how to connect this computer.");
        Action(Wireless, 83, L"Connect to a wireless network");
        if (PageAllowed(Connections))
            Action(Wired, 142, L"Set up a wired connection");
        Action(Driver, 201, L"Install or check a network adapter");
        Action(Options, 260, L"Configure Internet settings");
        return 332;
    }
    int y;
    if (center)
    {
        Add(Headline, WC_STATICW, L"View your basic network information and set up connections",
            SS_CENTERIMAGE | SS_ENDELLIPSIS | SS_NOPREFIX, Left, 16, Space, 27);
        Add(Diagram, WC_STATICW, L"Network map", SS_OWNERDRAW, Left, 53, Space, 89);
        Add(ActiveTitle, WC_STATICW, L"View your active networks", SS_OWNERDRAW, Left, 147, Space, 26);
        y = 180;
    }
    else
    {
        TitleText(diagnostics ? L"Troubleshoot network problems" : L"Network Connections",
                  diagnostics ? L"Check the link, IPv4 address, gateway and DNS settings for each adapter." :
                                L"Select a connection for status and properties. Right-click for more options.");
        y = 80;
    }
    int count = 0;
    int height = diagnostics ? 80 : 61;
    for (int i = 0; Current && i < Current->Items.GetSize(); ++i)
    {
        const auto &adapter = Current->Items[i];
        if (center && (!adapter.Linked || adapter.Disabled || adapter.Problem))
            continue;
        WCHAR caption[400];
        StringCchPrintfW(caption, ARRAYSIZE(caption), L"%s, %s", adapter.Name, adapter.State());
        HWND row = Add(FirstAdapter + count, WC_BUTTONW, caption, BS_OWNERDRAW | BS_NOTIFY | WS_TABSTOP,
                       Left, y, Space, height);
        SetWindowTextW(row, caption);
        SetWindowSubclass(row, AdapterProc, 1, (DWORD_PTR)this);
        SetWindowLongPtrW(row, GWLP_USERDATA, i);
        y += height + 3;
        ++count;
    }
    for (int i = count; i < Visible; ++i)
        DestroyWindow(Child(FirstAdapter + i));
    Visible = count;
    if (!count)
    {
        PCWSTR text = Failed || (Current && Current->Error) ? L"Could not read the network configuration." :
                      !Current ? L"Checking network connections..." :
                      !Current->Items.GetSize() ? L"No network adapters were found." :
                      L"You are not connected to any networks.";
        HWND empty = Label(Empty, text, Left + 6, y + 5, Space - 10);
        SetWindowTextW(empty, text);
        y += 47;
    }
    else if (Child(Empty))
        DestroyWindow(Child(Empty));
    if (center)
    {
        Add(SettingsTitle, WC_STATICW, L"Change your networking settings", SS_OWNERDRAW, Left, y + 9, Space, 26);
        y += 40;
        Action(SetUp, y, L"Set up a new connection or network");
        Action(Join, y + 53, L"Connect to a network");
        Action(Diagnose, y + 106, L"Troubleshoot problems");
        y += 165;
    }
    else
    {
        Button(RefreshList, L"&Refresh", Left + Space - 87, y + 12, 87);
        Link(BackToCenter, diagnostics ? L"Network and Sharing Center" : L"Troubleshoot problems",
             Left, y + 12, Space - 98);
        y += 55;
        if (!count)
        {
            Action(Driver, y, L"Check network adapters");
            y += 52;
        }
        else if (Child(Driver))
            DestroyWindow(Child(Driver));
    }
    return y + 18;
}

void
NetworkPage::Icon(
    _In_ HDC DC, _In_ UINT Id, _In_ int X, _In_ int Y, _In_ int Size)
{
    int pixels = Px(Size);
    for (int i = 0; i < Images.GetSize(); ++i)
    {
        if (Images[i].Id == Id && Images[i].Size == pixels)
        {
            DrawIconEx(DC, X, Y, Images[i].Image, pixels, pixels, 0, NULL, DI_NORMAL);
            return;
        }
    }
    HICON image = (HICON)LoadImageW(shell32_hInstance, MAKEINTRESOURCEW(Id), IMAGE_ICON,
                                   pixels, pixels, LR_DEFAULTCOLOR);
    if (!image)
        return;
    DrawIconEx(DC, X, Y, image, pixels, pixels, 0, NULL, DI_NORMAL);
    PageIcon icon = {Id, pixels, image};
    if (!Images.Add(icon))
        DestroyIcon(image);
}

void
NetworkPage::Map(
    _In_ HDC DC,
    _In_ RECT Area)
{
    const NetworkAdapter *best = NULL;
    int count = 0;
    for (int i = 0; Current && i < Current->Items.GetSize(); ++i)
    {
        const auto &item = Current->Items[i];
        if (!item.Linked)
            continue;
        ++count;
        if (!best || (!best->HasAddress() && item.HasAddress()) ||
            (!best->HasRoute() && item.HasRoute()))
            best = &item;
    }
    int width = Area.right / 3;
    COLORREF ink = Contrast ? GetSysColor(COLOR_WINDOWTEXT) : RGB(43, 143, 91);
    COLORREF dim = Contrast ? ink : RGB(162, 178, 188);
    for (int i = 0; i < 2; ++i)
    {
        int middle = width * (i + 1);
        bool active = i ? best && best->HasRoute() : best != NULL;
        int half = max(Px(4), width / 2 - Px(27));
        RECT line = {middle - half, Px(23), middle + half, Px(25)};
        if (i && active)
        {
            for (int x = line.left; x < line.right; x += Px(9))
            {
                RECT dash = {x, line.top, min(x + Px(6), line.right), line.bottom};
                Fill(DC, dash, dim);
            }
        }
        else
            Fill(DC, line, active ? ink : dim);
        if (Current && !Failed && !Current->Error && !active && (!i || best))
        {
            RECT gap = {middle - Px(10), Px(16), middle + Px(10), Px(32)};
            FillRect(DC, &gap, GetSysColorBrush(COLOR_WINDOW));
            for (int n = -5; n <= 5; ++n)
            {
                for (int sign = -1; sign <= 1; sign += 2)
                {
                    RECT dot = {middle + Px(n - 1), Px(23 + sign * n), middle + Px(n + 1), Px(25 + sign * n)};
                    Fill(DC, dot, Contrast ? ink : RGB(193, 54, 30));
                }
            }
        }
    }
    const UINT images[] = {IDI_SHELL_MY_COMPUTER, IDI_SHELL_NETWORK, IDI_SHELL_ENTIRE_NETWORK};
    PCWSTR names[] =
    {
        Computer[0] ? Computer : L"Computer",
        count > 1 ? L"Multiple networks" : best && best->Ssid[0] ? best->Ssid : L"Network",
        L"Internet"
    };
    PCWSTR details[] =
    {
        L"This computer",
        best ? best->State() : Current ? L"Not connected" : L"Checking...",
        best && best->HasRoute() ? L"Access unverified" : Current ? L"No connection" : L""
    };
    for (int i = 0; i < 3; ++i)
    {
        Icon(DC, images[i], width * i + (width - Px(48)) / 2, 0, 48);
        RECT label = {width * i, Px(49), width * (i + 1), Px(68)};
        Text(DC, label, names[i], Font, RGB(24, 49, 72), DT_CENTER);
        OffsetRect(&label, 0, Px(17));
        Text(DC, label, details[i], Small, RGB(84, 100, 112), DT_CENTER);
    }
}

PCWSTR
Diagnosis(
    _In_ const NetworkAdapter &Adapter)
{
    if (Adapter.Disabled)
        return L"Enable this adapter to connect.";
    if (Adapter.Problem || !Adapter.Index)
        return L"Check the device and its driver in Device Manager.";
    if (!Adapter.Linked)
        return Adapter.Wireless ? L"Choose a wireless network to connect." : L"Check the network cable and router.";
    if (!Adapter.HasAddress())
        return L"Check the IPv4 settings and the DHCP server.";
    if (!Adapter.HasRoute())
        return L"No default gateway. Only local destinations may be reachable.";
    if (!Adapter.Dns[0])
        return L"No DNS server was found for this connection.";
    return L"Local settings look correct. Internet access has not been tested.";
}

void
NetworkPage::Row(
    _In_ const DRAWITEMSTRUCT &Draw,
    _In_ const NetworkAdapter &Adapter)
{
    Tile(Draw, false);
    RECT area = Draw.rcItem;
    HDC dc = Draw.hDC;
    bool diagnostics = Page == NetworkDiagnostics;
    bool hot = (Draw.itemState & (ODS_FOCUS | ODS_SELECTED | ODS_HOTLIGHT)) != 0;
    UINT glyph = Page == NetworkCenter ? IDI_SHELL_NETWORK_HOME : IDI_SHELL_NETWORK_CONNECTIONS;
    if (diagnostics)
        glyph = IDI_SHELL_FIND_COMPUTER;
    Icon(dc, glyph, Px(10), (area.bottom - Px(32)) / 2, 32);
    if (!Adapter.Linked)
        Icon(dc, IDI_SHELL_DISCONNECT, Px(29), area.bottom / 2 + Px(2), 16);
    PCWSTR type = Adapter.Wireless ? L"Wi-Fi" : L"Ethernet";
    const COLORREF link = RGB(0, 102, 170), ink = RGB(26, 42, 53), sub = RGB(80, 98, 110);
    bool wide = area.right >= Px(430);
    int start = Px(55);
    int split = wide ? area.right / 2 : area.right - Px(6);
    RECT top = {start, Px(8), split - Px(7), Px(30)};
    RECT bottom = {start, Px(30), split - Px(7), Px(51)};
    if (Page == NetworkCenter && wide)
    {
        int col = area.right * 43 / 100;
        top.right = bottom.right = col - Px(7);
        Text(dc, top, Adapter.Ssid[0] ? Adapter.Ssid : L"Network", Font, ink);
        Text(dc, bottom, type, Font, sub);
        top.left = bottom.left = col;
        top.right = bottom.right = col + Px(82);
        Text(dc, top, L"IPv4 address", Font, ink);
        Text(dc, bottom, L"Connection", Font, ink);
        top.left = bottom.left = col + Px(87);
        top.right = bottom.right = area.right - Px(4);
        Text(dc, top, Adapter.Address[0] ? Adapter.Address : Adapter.State(), Font, sub);
        Text(dc, bottom, Adapter.Name, hot ? Underline : Font, link);
        return;
    }
    Text(dc, top, Adapter.Name, hot ? Underline : Font, link);
    Text(dc, bottom, !wide ? Adapter.State() : Adapter.Device[0] ? Adapter.Device : type, Font, sub);
    if (wide)
    {
        top.left = bottom.left = split;
        top.right = bottom.right = area.right - Px(6);
        Text(dc, top, Adapter.State(), Font, ink);
        Text(dc, bottom, Adapter.Address[0] ? Adapter.Address : type, Font, sub);
    }
    if (diagnostics)
    {
        RECT advice = {start, Px(51), area.right - Px(5), Px(73)};
        Text(dc, advice, Diagnosis(Adapter), Font, ink);
    }
}

void
NetworkPage::Draw(
    _In_ const DRAWITEMSTRUCT &Draw)
{
    RECT r = Draw.rcItem;
    HDC dc = Draw.hDC;
    UINT id = Draw.CtlID;
    WCHAR title[128];
    GetWindowTextW(Draw.hwndItem, title, ARRAYSIZE(title));
    FillRect(dc, &r, GetSysColorBrush(COLOR_WINDOW));
    if (id == Diagram)
    {
        Map(dc, r);
        return;
    }
    if (id == ActiveTitle || id == SettingsTitle)
    {
        Text(dc, r, title, Section ? Section : Font, RGB(19, 89, 148));
        SIZE size;
        GetTextExtentPoint32W(dc, title, lstrlenW(title), &size);
        RECT rule = {size.cx + Px(9), r.bottom / 2, r.right, r.bottom / 2 + Px(1)};
        if (rule.left < rule.right)
            Fill(dc, rule, Contrast ? GetSysColor(COLOR_WINDOWTEXT) : RGB(198, 215, 225));
        return;
    }
    if (id == BackToCenter)
    {
        Tile(Draw, false);
        Text(dc, r, title, Font, RGB(0, 102, 170));
        return;
    }
    if (id >= FirstAdapter)
    {
        int index = (int)GetWindowLongPtrW(Draw.hwndItem, GWLP_USERDATA);
        if (Current && index >= 0 && index < Current->Items.GetSize())
            Row(Draw, Current->Items[index]);
        return;
    }

    UINT icon;
    PCWSTR hint;
    switch (id)
    {
        case SetUp:
            icon = IDI_SHELL_NEW_NETWORK_FOLDER;
            hint = L"Choose a wired or wireless connection and configure the adapter.";
            break;
        case Join:
        case Wireless:
            icon = IDI_SHELL_NETWORK_CONNECTIONS;
            hint = L"View available Wi-Fi networks and connect or disconnect.";
            break;
        case Diagnose:
            icon = IDI_SHELL_FIND_COMPUTER;
            hint = L"Check your adapters and find out what is preventing a connection.";
            break;
        case Driver:
            icon = IDI_SHELL_SETTINGS_FOLDER;
            hint = L"Open Device Manager to check hardware and drivers.";
            break;
        case Wired:
            icon = IDI_SHELL_COMPUTERS_NEAR_ME;
            hint = L"Plug in your cable. Choose an adapter to change IPv4 or DNS settings.";
            break;
        case Options:
            icon = IDI_SHELL_INTERNET_DATE;
            hint = L"Change proxy and connection options in Internet Properties.";
            break;
        default:
            return;
    }
    Tile(Draw, false);
    bool hot = (Draw.itemState & (ODS_FOCUS | ODS_SELECTED | ODS_HOTLIGHT)) != 0;
    Icon(dc, icon, Px(10), Px(9), 32);
    RECT line = {Px(55), Px(3), r.right - Px(5), Px(25)};
    Text(dc, line, title, hot ? Underline : Font, RGB(0, 102, 170));
    OffsetRect(&line, 0, Px(20));
    Text(dc, line, hint, Font, RGB(61, 72, 79));
}

LRESULT
CALLBACK
NetworkPage::AdapterProc(
    _In_ HWND Row, _In_ UINT Msg, _In_ WPARAM Param, _In_ LPARAM Data,
    _In_ UINT_PTR Id, _In_ DWORD_PTR Context)
{
    if (Msg == WM_CONTEXTMENU || (Msg == WM_KEYDOWN && Param == VK_F2))
    {
        auto page = (NetworkPage *)Context;
        page->MenuPoint = {GET_X_LPARAM(Data), GET_Y_LPARAM(Data)};
        if (Msg == WM_CONTEXTMENU && Data == -1)
        {
            RECT area;
            GetWindowRect(Row, &area);
            page->MenuPoint = {area.left + page->Px(54), area.bottom};
        }
        page->Requested = Msg == WM_CONTEXTMENU ? 0 : Rename;
        SendMessageW(GetParent(Row), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(Row), BN_CLICKED), (LPARAM)Row);
        return 0;
    }
    return DefSubclassProc(Row, Msg, Param, Data);
}

void
NetworkPage::RunCommand(
    _In_ const NetworkAdapter &Adapter, _In_ UINT Choice)
{
    if (Choice == ShowStatus)
    {
        INT_PTR result = DialogBoxParamW(shell32_hInstance, MAKEINTRESOURCEW(IDD_NET_STATUS), Window,
                                         StatusDialog, (LPARAM)&Adapter);
        if (result == IDC_NET_PROPERTIES)
            Choice = Properties;
        else if (result == IDC_NET_TOGGLE)
            Choice = Toggle;
        else if (result == IDC_NET_DIAGNOSE)
            Choice = Check;
        else
            return;
    }
    if (!Window)
        return;
    switch (Choice)
    {
        case Check:
            if (Page != NetworkDiagnostics)
                Go(NetworkDiagnostics);
            else
                MessageBoxW(Window, Diagnosis(Adapter), Adapter.Name, MB_ICONINFORMATION);
            break;
        case Rename:
        {
            if (!Adapter.Present)
                return;
            WCHAR name[256];
            StringCchCopyW(name, ARRAYSIZE(name), Adapter.Name);
            if (DialogBoxParamW(shell32_hInstance, MAKEINTRESOURCEW(IDD_NET_RENAME), Window,
                                RenameDialog, (LPARAM)name) != IDOK || !Window)
                return;
            for (int i = 0; i < Current->Items.GetSize(); ++i)
            {
                auto &entry = Current->Items[i];
                if (!lstrcmpiW(name, entry.Name) && lstrcmpiW(entry.Id, Adapter.Id))
                {
                    Error(L"Another connection already uses that name.");
                    return;
                }
            }
            if (FAILED(EditConnection(Window, Adapter, name)))
                Error(L"ReactOS could not rename this connection. Check your permissions.");
            break;
        }
        case Toggle:
        {
            if (!Adapter.Present)
                return;
            WCHAR question[390];
            StringCchPrintfW(question, ARRAYSIZE(question), Adapter.Disabled ? L"Enable %s?" :
                             L"Disable %s? This will interrupt connections that use this adapter.", Adapter.Name);
            if (MessageBoxW(Window, question, L"Network Connections",
                            MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES || !Window)
                return;
            HRESULT hr = ChangeDeviceState(Adapter);
            if (FAILED(hr))
            {
                StringCchPrintfW(question, ARRAYSIZE(question), L"ReactOS could not %s this adapter (0x%08lX).",
                                 Adapter.Disabled ? L"enable" : L"disable", (ULONG)hr);
                Error(question);
            }
            else if (hr != S_OK)
                MessageBoxW(Window, L"Restart ReactOS to finish changing this adapter.",
                            L"Network Connections", MB_ICONINFORMATION);
            break;
        }
        case Properties:
            if (FAILED(EditConnection(Window, Adapter, NULL)))
                Error(L"ReactOS could not open the properties for this connection.");
            break;
    }
}

void
NetworkPage::CommandFor(
    _In_ int Index, _In_ UINT Choice, _In_opt_ const POINT *Point)
{
    if (!Current || Index < 0 || Index >= Current->Items.GetSize() || Busy)
        return;
    Busy = true;
    const NetworkAdapter adapter = Current->Items[Index];
    if (Point)
    {
        HMENU menu = CreatePopupMenu();
        UINT state = adapter.Present ? MF_STRING : MF_GRAYED;
        AppendMenuW(menu, state, Toggle, adapter.Disabled ? L"&Enable" : L"&Disable");
        AppendMenuW(menu, MF_STRING, ShowStatus, L"&Status");
        AppendMenuW(menu, MF_STRING, Check, L"Dia&gnose");
        AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
        AppendMenuW(menu, state, Rename, L"&Rename\tF2");
        AppendMenuW(menu, adapter.Present && adapter.Index ? MF_STRING : MF_GRAYED, Properties, L"&Properties");
        SetMenuDefaultItem(menu, ShowStatus, FALSE);
        Choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY,
                                Point->x, Point->y, 0, Window, NULL);
        DestroyMenu(menu);
    }
    if (Window && Choice)
        RunCommand(adapter, Choice);
    Busy = false;
    if (Window)
    {
        if (Pending)
        {
            Pending->Release();
            Pending = NULL;
        }
        Request();
    }
}

void
NetworkPage::Select(
    _In_ int Id,
    _In_ int Code)
{
    if (Id >= FirstAdapter)
    {
        UINT choice = Requested;
        Requested = ShowStatus;
        CommandFor((int)GetWindowLongPtrW(Child(Id), GWLP_USERDATA), choice, choice ? NULL : &MenuPoint);
        return;
    }
    switch (Id)
    {
        case GoNetwork: Go(NetworkCenter); break;
        case BackToCenter: Go(Page == NetworkDiagnostics ? NetworkCenter : NetworkDiagnostics); break;
        case GoConnections:
        case Wired: Go(Connections); break;
        case SetUp: Go(NetworkSetup); break;
        case Diagnose: Go(NetworkDiagnostics); break;
        case RefreshList: Request(); break;
        case Join:
        case Wireless:
        case GoWireless: OpenTool(Window, L"wlanui.exe", L"/flyout"); break;
        case GoDeviceManager:
        case Driver: OpenTool(Window, L"devmgmt.exe"); break;
        case GoInternet:
        case Options:
        {
            Item entry;
            if (FAILED(Resolve(L"Microsoft.InternetOptions", entry)) || !Allowed(entry, NULL) ||
                FAILED(Launch(Window, entry, NULL, Browser)))
                Error(L"Internet Options is unavailable.");
            break;
        }
    }
}
}

DesktopPage *
NewNetworkPage()
{
    return new NetworkPage();
}
}
