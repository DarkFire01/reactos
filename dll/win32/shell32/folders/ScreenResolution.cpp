#include <precomp.h>
#include "DesktopPages.h"


namespace Panel
{
namespace
{
enum
{
    Map = 500, Detect, Identify, Displays, Sizes, Rates, Orientations, Topology, Primary,
    MonitorLabel, SizeLabel, FrequencyLabel, OrientationLabel, TopologyLabel, ModeLine
};

struct Display
{
    WCHAR Device[CCHDEVICENAME], Name[192];
    DEVMODEW Initial, Pending, Saved;
    RECT Bounds;
    bool Active, Enabled, SavedMode;
    HWND Tag;
};

bool
SameMode(
    _In_ const DEVMODEW &First, _In_ const DEVMODEW &Second)
{
    return First.dmPelsWidth == Second.dmPelsWidth && First.dmPelsHeight == Second.dmPelsHeight &&
           First.dmPosition.x == Second.dmPosition.x && First.dmPosition.y == Second.dmPosition.y &&
           First.dmDisplayOrientation == Second.dmDisplayOrientation &&
           (First.dmDisplayFrequency == Second.dmDisplayFrequency ||
            (First.dmDisplayFrequency <= 1 && Second.dmDisplayFrequency <= 1));
}

LONG
SwitchMode(
    _In_ const Display &Screen, _In_ const DEVMODEW &Mode,
    _In_ bool Enabled, _In_ bool Primary, _In_ DWORD Flags)
{
    DEVMODEW dm = Mode;
    dm.dmSize = sizeof(dm);
    dm.dmDriverExtra = 0;
    dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_POSITION;
    if (!Enabled)
        dm.dmPelsWidth = dm.dmPelsHeight = 0;
    else
    {
        if (dm.dmBitsPerPel)
            dm.dmFields |= DM_BITSPERPEL;
        if (dm.dmDisplayFrequency > 1)
            dm.dmFields |= DM_DISPLAYFREQUENCY;
        if ((Mode.dmFields & DM_DISPLAYORIENTATION) || dm.dmDisplayOrientation)
            dm.dmFields |= DM_DISPLAYORIENTATION;
    }
    return ChangeDisplaySettingsExW(Screen.Device, &dm, NULL, Flags | (Primary ? CDS_SET_PRIMARY : 0), NULL);
}

INT_PTR
CALLBACK
KeepDialog(
    _In_ HWND Dialog, _In_ UINT Msg, _In_ WPARAM Param, _In_ LPARAM Data)
{
    switch (Msg)
    {
        case WM_INITDIALOG:
        {
            RECT r;
            GetWindowRect(Dialog, &r);
            SetWindowPos(Dialog, HWND_TOPMOST, max(0L, (GetSystemMetrics(SM_CXSCREEN) - r.right + r.left) / 2),
                         max(0L, (GetSystemMetrics(SM_CYSCREEN) - r.bottom + r.top) / 2), 0, 0, SWP_NOSIZE);
            SetWindowLongPtrW(Dialog, DWLP_USER, GetTickCount());
            if (!SetTimer(Dialog, 1, 200, NULL))
            {
                EndDialog(Dialog, IDCANCEL);
                return TRUE;
            }
            SendMessageW(Dialog, WM_TIMER, 1, 0);
            SetFocus(GetDlgItem(Dialog, IDCANCEL));
            return FALSE;
        }
        case WM_TIMER:
        {
            DWORD elapsed = GetTickCount() - (DWORD)GetWindowLongPtrW(Dialog, DWLP_USER);
            if (elapsed >= 15000)
                EndDialog(Dialog, IDCANCEL);
            else
            {
                WCHAR text[110];
                StringCchPrintfW(text, ARRAYSIZE(text), L"Reverting to the previous settings in %lu seconds.",
                                 15 - elapsed / 1000);
                SetDlgItemTextW(Dialog, IDC_REVERT_TIME, text);
            }
            return TRUE;
        }
        case WM_CLOSE:
            EndDialog(Dialog, IDCANCEL);
            return TRUE;
        case WM_COMMAND:
            if (LOWORD(Param) == IDOK || LOWORD(Param) == IDCANCEL)
            {
                KillTimer(Dialog, 1);
                EndDialog(Dialog, LOWORD(Param));
                return TRUE;
            }
            break;
    }
    return FALSE;
}

class DisplayPage : public DesktopPage
{
    Display Screens[16] = {};
    int Count = 0, Current = 0, Main = 0, PreviousMain = 0;
    int Drag = -1;
    POINT Origin = {};
    POINTL OldPosition = {};
    int MapScale = 1;
    bool Busy = false;

    void Load() override;
    int Layout() override;
    void Draw(_In_ const DRAWITEMSTRUCT &Draw) override;
    void Select(_In_ int Id, _In_ int Code) override;
    void Update(_In_ UINT Msg, _In_ WPARAM Param, _In_ LPARAM Data) override;
    void Scan();
    void Sync();
    void IdentifyDisplays();
    void HideTags();
    void Change(_In_ bool Close);
    bool Changed(_In_ int Index);
    bool Verify(_In_ int Index);
    void PopulateModes();
    void Align(_In_ int Index);
    static LRESULT CALLBACK MapProc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
};

int
DisplayPage::Layout()
{
    TitleText(L"Change the appearance of your displays", L"Select a display below. Drag the displays to match your desk.");
    int x = Left, w = Space;
    Add(Map, WC_STATICW, L"Display arrangement", SS_OWNERDRAW | SS_NOTIFY, x, 79, w - 103, 132);
    Button(Detect, L"Detect", x + w - 94, 79, 94);
    Button(Identify, L"Identify", x + w - 94, 111, 94);
    int y = 225;
    auto row = [&](int id, int label, PCWSTR name)
    {
        Label(label, name, x, y, 119);
        Combo(id, x + 122, y, min(w - 122, 358));
        y += 31;
    };
    row(Displays, MonitorLabel, L"Display");
    row(Sizes, SizeLabel, L"Resolution");
    row(Orientations, OrientationLabel, L"Orientation");
    row(Rates, FrequencyLabel, L"Refresh rate");
    row(Topology, TopologyLabel, L"Multiple displays");
    Add(Primary, WC_BUTTONW, L"Make this my main display", WS_TABSTOP | BS_AUTOCHECKBOX, x + 122, y, w - 122, 21);
    ShowWindow(Child(Topology), Count > 1 ? SW_SHOWNOACTIVATE : SW_HIDE);
    ShowWindow(Child(TopologyLabel), Count > 1 ? SW_SHOWNOACTIVATE : SW_HIDE);
    ShowWindow(Child(Primary), Count > 1 ? SW_SHOWNOACTIVATE : SW_HIDE);
    if (Count <= 1)
        y -= 31;
    else
        y += 28;
    Link(GoAdapter, L"Advanced settings", x, y + 2, 135);
    Label(ModeLine, L"", x + 140, y + 2, w - 140);
    y += 50;
    Button(Save, L"OK", x + w - 254, y, 78);
    Button(Cancel, L"Cancel", x + w - 166, y, 78);
    Button(Apply, L"Apply", x + w - 78, y, 78);
    return y + 43;
}

void
DisplayPage::Load()
{
    SetWindowSubclass(Child(Map), MapProc, 1, (DWORD_PTR)this);
    SendMessageW(Child(Topology), CB_ADDSTRING, 0, (LPARAM)L"Extend desktop to this display");
    SendMessageW(Child(Topology), CB_ADDSTRING, 0, (LPARAM)L"Disconnect this display");
    Scan();
}

void
DisplayPage::Scan()
{
    HideTags();
    SendMessageW(Child(Displays), CB_RESETCONTENT, 0, 0);
    Count = Current = Main = 0;
    DISPLAY_DEVICEW adapter = {sizeof(adapter)};
    for (DWORD i = 0; Count < ARRAYSIZE(Screens) && EnumDisplayDevicesW(NULL, i, &adapter, 0); ++i)
    {
        if (adapter.StateFlags & DISPLAY_DEVICE_MIRRORING_DRIVER)
            continue;
        Display &d = Screens[Count];
        ZeroMemory(&d, sizeof(d));
        StringCchCopyW(d.Device, ARRAYSIZE(d.Device), adapter.DeviceName);
        d.Initial.dmSize = d.Saved.dmSize = sizeof(DEVMODEW);
        d.SavedMode = !!EnumDisplaySettingsExW(d.Device, ENUM_REGISTRY_SETTINGS, &d.Saved, 0);
        d.Active = !!EnumDisplaySettingsExW(d.Device, ENUM_CURRENT_SETTINGS, &d.Initial, 0) &&
                   d.Initial.dmPelsWidth && d.Initial.dmPelsHeight &&
                   !!(adapter.StateFlags & (DISPLAY_DEVICE_ATTACHED_TO_DESKTOP | DISPLAY_DEVICE_PRIMARY_DEVICE));
        if (!d.Active && !EnumDisplaySettingsExW(d.Device, 0, &d.Initial, 0))
            continue;
        d.Pending = d.Initial;
        d.Enabled = d.Active;
        if (adapter.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE)
            Main = Count;
        DISPLAY_DEVICEW monitor = {sizeof(monitor)};
        bool connected = !!EnumDisplayDevicesW(d.Device, 0, &monitor, 0);
        PCWSTR name = connected ? monitor.DeviceString : L"";
        if (!*name || !lstrcmpiW(name, L"<unknown>"))
            name = adapter.DeviceString;
        if (!*name || !lstrcmpiW(name, L"<unknown>"))
            name = L"Generic monitor";
        StringCchPrintfW(d.Name, ARRAYSIZE(d.Name), L"%d. %s", Count + 1, name);
        SendMessageW(Child(Displays), CB_ADDSTRING, 0, (LPARAM)d.Name);
        ++Count;
    }
    PreviousMain = Current = Main;
    Sync();
    Reflow();
}

static void
Option(
    _In_ HWND Combo, _In_z_ PCWSTR Name, _In_ DWORD Value, _In_ bool Selected)
{
    int i = (int)SendMessageW(Combo, CB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)Name);
    if (i == CB_ERR)
        i = (int)SendMessageW(Combo, CB_ADDSTRING, 0, (LPARAM)Name);
    if (i >= 0)
    {
        SendMessageW(Combo, CB_SETITEMDATA, i, Value);
        if (Selected)
            SendMessageW(Combo, CB_SETCURSEL, i, 0);
    }
}

void
DisplayPage::PopulateModes()
{
    for (int id = Sizes; id <= Orientations; ++id)
        SendMessageW(Child(id), CB_RESETCONTENT, 0, 0);
    if (!Count)
        return;
    Display &d = Screens[Current];
    DEVMODEW &now = d.Pending;
    const PCWSTR rotations[] = {L"Landscape", L"Portrait", L"Landscape (flipped)", L"Portrait (flipped)"};
    auto add = [&](const DEVMODEW &mode)
    {
        if (!mode.dmPelsWidth || !mode.dmPelsHeight || mode.dmBitsPerPel != now.dmBitsPerPel)
            return;
        DWORD angle = mode.dmDisplayOrientation;
        if (angle >= ARRAYSIZE(rotations))
            return;
        Option(Child(Orientations), rotations[angle], angle, angle == now.dmDisplayOrientation);
        if (angle != now.dmDisplayOrientation)
            return;
        WCHAR name[64];
        StringCchPrintfW(name, ARRAYSIZE(name), L"%lu x %lu", mode.dmPelsWidth, mode.dmPelsHeight);
        bool size = mode.dmPelsWidth == now.dmPelsWidth && mode.dmPelsHeight == now.dmPelsHeight;
        Option(Child(Sizes), name, MAKELONG(mode.dmPelsWidth, mode.dmPelsHeight), size);
        if (size)
        {
            if (mode.dmDisplayFrequency > 1)
                StringCchPrintfW(name, ARRAYSIZE(name), L"%lu Hz", mode.dmDisplayFrequency);
            else
                StringCchCopyW(name, ARRAYSIZE(name), L"Adapter default");
            Option(Child(Rates), name, mode.dmDisplayFrequency, mode.dmDisplayFrequency == now.dmDisplayFrequency);
        }
    };
    DEVMODEW mode = {};
    mode.dmSize = sizeof(mode);
    for (DWORD i = 0; EnumDisplaySettingsExW(d.Device, i, &mode, EDS_ROTATEDMODE); ++i)
        add(mode);
    add(now);
}

bool
DisplayPage::Changed(
    _In_ int Index)
{
    const Display &d = Screens[Index];
    return d.Enabled != d.Active || (d.Enabled && (!SameMode(d.Initial, d.Pending) ||
           ((Index == Main) != (Index == PreviousMain))));
}

void
DisplayPage::Sync()
{
    Display &d = Screens[Current];
    SendMessageW(Child(Displays), CB_SETCURSEL, Current, 0);
    SendMessageW(Child(Topology), CB_SETCURSEL, d.Enabled ? 0 : 1, 0);
    CheckDlgButton(Window, Primary, Main == Current ? BST_CHECKED : BST_UNCHECKED);
    PopulateModes();
    EnableWindow(Child(Displays), Count > 1);
    EnableWindow(Child(Identify), Count != 0);
    EnableWindow(Child(Topology), Count > 1 && Current != Main);
    EnableWindow(Child(Primary), Count > 1 && Current != Main && d.Enabled);
    for (int id = Sizes; id <= Orientations; ++id)
        EnableWindow(Child(id), d.Enabled && SendMessageW(Child(id), CB_GETCOUNT, 0, 0) > 1);
    bool dirty = false;
    for (int i = 0; i < Count; ++i)
        dirty |= Changed(i);
    EnableWindow(Child(Apply), dirty);
    SetWindowTextW(Child(ModeLine), !Count ? L"No display detected" : !d.Enabled ? L"Disconnected" :
                   Current == Main ? L"This is your main display." : L"Extended desktop");
    InvalidateRect(Child(Map), NULL, FALSE);
}

void
DisplayPage::Draw(
    _In_ const DRAWITEMSTRUCT &Draw)
{
    HDC dc = Draw.hDC;
    RECT area = Draw.rcItem;
    Fill(dc, area, RGB(241, 247, 251));
    Border(dc, area, RGB(174, 199, 217));
    RECT desktop = {};
    int detached = 0;
    for (int i = 0; i < Count; ++i)
    {
        const DEVMODEW &dm = Screens[i].Pending;
        if (!Screens[i].Enabled)
        {
            ++detached;
            continue;
        }
        RECT r = {dm.dmPosition.x, dm.dmPosition.y, dm.dmPosition.x + (LONG)dm.dmPelsWidth,
                  dm.dmPosition.y + (LONG)dm.dmPelsHeight};
        UnionRect(&desktop, &desktop, &r);
    }
    int width = max(1L, desktop.right - desktop.left), height = max(1L, desktop.bottom - desktop.top);
    int space = max(1L, area.right - Px(44) * detached);
    MapScale = max(1, min(MulDiv(space - Px(34), 10000, width), MulDiv(area.bottom - Px(34), 10000, height)));
    int x = (space - MulDiv(width, MapScale, 10000)) / 2;
    int y = (area.bottom - MulDiv(height, MapScale, 10000)) / 2;
    int next = space;
    for (int i = 0; i < Count; ++i)
    {
        Display &d = Screens[i];
        const DEVMODEW &dm = d.Pending;
        RECT &r = d.Bounds;
        if (d.Enabled)
        {
            r.left = x + MulDiv(dm.dmPosition.x - desktop.left, MapScale, 10000);
            r.top = y + MulDiv(dm.dmPosition.y - desktop.top, MapScale, 10000);
            r.right = r.left + MulDiv(dm.dmPelsWidth, MapScale, 10000);
            r.bottom = r.top + MulDiv(dm.dmPelsHeight, MapScale, 10000);
        }
        else
        {
            SetRect(&r, next, area.bottom / 2 - Px(13), next + Px(36), area.bottom / 2 + Px(13));
            next += Px(44);
        }
        Fill(dc, r, i == Current ? RGB(33, 126, 196) : RGB(108, 133, 153));
        Border(dc, r, i == Current ? RGB(0, 71, 136) : RGB(71, 86, 109));
        RECT screen = r;
        InflateRect(&screen, -Px(3), -Px(3));
        for (int row = screen.top; row < screen.bottom; ++row)
        {
            int light = MulDiv(screen.bottom - row, 100, screen.bottom - screen.top);
            COLORREF tint = !d.Enabled ? RGB(148, 164, 177) : i == Current ?
                            RGB(4 + light / 2, 79 + light, 156 + light * 9 / 10) :
                            RGB(55 + light / 2, 86 + light / 2, 124 + light / 2);
            Fill(dc, {screen.left, row, screen.right, row + 1}, tint);
        }
        Border(dc, screen, RGB(200, 234, 255));
        WCHAR number[8];
        StringCchPrintfW(number, ARRAYSIZE(number), L"%d", i + 1);
        HFONT font = CreateFontW(-min(Px(46), (int)(r.bottom - r.top) / 2), 0, 0, 0, FW_NORMAL,
                                  FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Source Sans Pro");
        HGDIOBJ old = SelectObject(dc, font);
        Text(dc, screen, number, font, RGB(255, 255, 255), DT_CENTER);
        SelectObject(dc, old);
        DeleteObject(font);
    }
}

void
DisplayPage::Align(
    _In_ int Index)
{
    DEVMODEW &d = Screens[Index].Pending;
    int best = INT_MAX;
    POINTL target = d.dmPosition;
    for (int i = 0; i < Count; ++i)
    {
        if (i == Index || !Screens[i].Enabled)
            continue;
        DEVMODEW &other = Screens[i].Pending;
        auto snap = [&](LONG x, LONG y)
        {
            int distance = abs(d.dmPosition.x - x) + abs(d.dmPosition.y - y);
            if (distance < best)
            {
                best = distance;
                target.x = x;
                target.y = y;
            }
        };
        LONG x = other.dmPosition.x, y = other.dmPosition.y;
        LONG right = x + other.dmPelsWidth, bottom = y + other.dmPelsHeight;
        LONG nx = max(x - (LONG)d.dmPelsWidth + 1, min(d.dmPosition.x, right - 1));
        LONG ny = max(y - (LONG)d.dmPelsHeight + 1, min(d.dmPosition.y, bottom - 1));
        if (abs(nx - x) < 64)
            nx = x;
        if (abs(ny - y) < 64)
            ny = y;
        snap(right, ny);
        snap(x - d.dmPelsWidth, ny);
        snap(nx, bottom);
        snap(nx, y - d.dmPelsHeight);
    }
    d.dmPosition = target;
}

LRESULT
CALLBACK
DisplayPage::MapProc(
    _In_ HWND Wnd, _In_ UINT Msg, _In_ WPARAM Param, _In_ LPARAM Data,
    _In_ UINT_PTR Id, _In_ DWORD_PTR Context)
{
    DisplayPage *page = (DisplayPage *)Context;
    POINT point = {(short)LOWORD(Data), (short)HIWORD(Data)};
    if (Msg == WM_LBUTTONDOWN)
    {
        for (int i = 0; i < page->Count; ++i)
        {
            Display &d = page->Screens[i];
            if (!PtInRect(&d.Bounds, point))
                continue;
            page->Current = i;
            page->Sync();
            if (d.Enabled && i != page->Main)
            {
                page->Drag = i;
                page->Origin = point;
                page->OldPosition = d.Pending.dmPosition;
                SetCapture(Wnd);
            }
            break;
        }
        return 0;
    }
    if (page->Drag >= 0)
    {
        POINTL &pos = page->Screens[page->Drag].Pending.dmPosition;
        if (Msg == WM_MOUSEMOVE && (Param & MK_LBUTTON))
        {
            pos.x = page->OldPosition.x + MulDiv(point.x - page->Origin.x, 10000, page->MapScale);
            pos.y = page->OldPosition.y + MulDiv(point.y - page->Origin.y, 10000, page->MapScale);
            InvalidateRect(Wnd, NULL, FALSE);
        }
        else if (Msg == WM_LBUTTONUP)
        {
            page->Align(page->Drag);
            page->Drag = -1;
            ReleaseCapture();
            page->Sync();
        }
        else if (Msg == WM_CAPTURECHANGED)
        {
            pos = page->OldPosition;
            page->Drag = -1;
            page->Sync();
        }
    }
    return DefSubclassProc(Wnd, Msg, Param, Data);
}

void
DisplayPage::HideTags()
{
    KillTimer(Window, 2);
    for (int i = 0; i < Count; ++i)
    {
        if (Screens[i].Tag)
            DestroyWindow(Screens[i].Tag);
        Screens[i].Tag = NULL;
    }
}

void
DisplayPage::IdentifyDisplays()
{
    HideTags();
    for (int i = 0; i < Count; ++i)
    {
        Display &d = Screens[i];
        if (!d.Active)
            continue;
        WCHAR number[8];
        StringCchPrintfW(number, ARRAYSIZE(number), L"%d", i + 1);
        d.Tag = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_CLIENTEDGE,
            WC_STATICW, number, WS_POPUP | SS_CENTER | SS_CENTERIMAGE,
            d.Initial.dmPosition.x + Px(36), d.Initial.dmPosition.y + Px(36), Px(100), Px(80),
            GetAncestor(Window, GA_ROOT), NULL, shell32_hInstance, NULL);
        SendMessageW(d.Tag, WM_SETFONT, (WPARAM)Heading, FALSE);
        ShowWindow(d.Tag, SW_SHOWNOACTIVATE);
    }
    if (!SetTimer(Window, 2, 2400, NULL))
        HideTags();
}

void
DisplayPage::Update(
    _In_ UINT Msg, _In_ WPARAM Param, _In_ LPARAM Data)
{
    if (Msg == WM_DESTROY || (Msg == WM_TIMER && Param == 2))
        HideTags();
    if (Msg == WM_DISPLAYCHANGE && !Busy)
        Scan();
}

bool
DisplayPage::Verify(
    _In_ int Index)
{
    const Display &d = Screens[Index];
    DEVMODEW actual = {};
    actual.dmSize = sizeof(actual);
    if (!EnumDisplaySettingsExW(d.Device, ENUM_CURRENT_SETTINGS, &actual, 0) || !actual.dmPelsWidth)
        return !d.Enabled;
    if (!d.Enabled || !SameMode(d.Pending, actual))
        return false;
    DISPLAY_DEVICEW adapter = {sizeof(adapter)};
    for (DWORD i = 0; EnumDisplayDevicesW(NULL, i, &adapter, 0); ++i)
        if (!lstrcmpiW(adapter.DeviceName, d.Device))
            return !!(adapter.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) == (Index == Main);
    return false;
}

void
DisplayPage::Change(
    _In_ bool Close)
{
    if (Busy || !PageAllowed(Resolution))
        return;
    bool dirty = false;
    for (int i = 0; i < Count; ++i)
    {
        if (!Changed(i))
            continue;
        dirty = true;
        Display &d = Screens[i];
        if (SwitchMode(d, d.Pending, d.Enabled, Main != PreviousMain && i == Main, CDS_TEST) != DISP_CHANGE_SUCCESSFUL)
        {
            Error(L"The display driver cannot use these settings. Choose a different mode.");
            return;
        }
    }
    if (!dirty)
    {
        if (Close)
            Go(1);
        return;
    }
    HideTags();
    Busy = true;
    bool ok = true, accepted = false, persisted = false;
    for (int i = 0; i < Count && ok; ++i)
    {
        Display &d = Screens[i];
        if (Changed(i))
            ok = SwitchMode(d, d.Pending, d.Enabled, Main != PreviousMain && i == Main, 0) == DISP_CHANGE_SUCCESSFUL;
    }
    for (int i = 0; i < Count && ok; ++i)
        if (Changed(i))
            ok = Verify(i);
    if (ok)
        accepted = DialogBoxParamW(shell32_hInstance, MAKEINTRESOURCEW(IDD_KEEP_DISPLAY),
                                   GetAncestor(Window, GA_ROOT), KeepDialog, 0) == IDOK;
    if (accepted)
    {
        persisted = true;
        for (int i = 0; i < Count && ok; ++i)
        {
            Display &d = Screens[i];
            if (Changed(i))
                ok = SwitchMode(d, d.Pending, d.Enabled, Main != PreviousMain && i == Main,
                                CDS_UPDATEREGISTRY | CDS_NORESET) == DISP_CHANGE_SUCCESSFUL;
        }
    }
    if (!accepted || !ok)
    {
        bool restored = true;
        for (int i = 0; i < Count; ++i)
        {
            Display &d = Screens[i];
            if (!Changed(i))
                continue;
            bool primary = Main != PreviousMain && i == PreviousMain;
            if (SwitchMode(d, d.Initial, d.Active, primary, CDS_RESET) != DISP_CHANGE_SUCCESSFUL)
                restored = false;
            if (persisted && SwitchMode(d, d.SavedMode ? d.Saved : d.Initial, d.Active, primary,
                                        CDS_UPDATEREGISTRY | CDS_NORESET) != DISP_CHANGE_SUCCESSFUL)
                restored = false;
        }
        if (!restored)
            Error(L"Some display settings could not be restored. Check your displays before continuing.");
        else if (!ok)
            Error(L"The driver could not apply this configuration. Your previous settings were restored.");
    }
    Busy = false;
    Scan();
    if (accepted && ok && Close)
        Go(1);
}

void
DisplayPage::Select(
    _In_ int Id, _In_ int Code)
{
    if (Busy)
        return;
    if (Id == Detect)
        Scan();
    else if (Id == Identify)
        IdentifyDisplays();
    else if (Id == Apply || Id == Save)
        Change(Id == Save);
    else if (Id == Cancel)
        Go(1);
    else if (Count && Id == Primary)
    {
        POINTL offset = Screens[Current].Pending.dmPosition;
        for (int i = 0; i < Count; ++i)
        {
            Screens[i].Pending.dmPosition.x -= offset.x;
            Screens[i].Pending.dmPosition.y -= offset.y;
        }
        Main = Current;
        Sync();
    }
    else if (Count && Code == CBN_SELCHANGE)
    {
        int index = (int)SendMessageW(Child(Id), CB_GETCURSEL, 0, 0);
        if (index < 0)
            return;
        Display &d = Screens[Current];
        DWORD value = (DWORD)SendMessageW(Child(Id), CB_GETITEMDATA, index, 0);
        if (Id == Displays && index < Count)
            Current = index;
        else if (Id == Rates)
            d.Pending.dmDisplayFrequency = value;
        else if (Id == Topology && Current != Main)
        {
            d.Enabled = index == 0;
            if (d.Enabled)
                Align(Current);
        }
        else if (Id == Sizes || Id == Orientations)
        {
            DEVMODEW mode = {};
            mode.dmSize = sizeof(mode);
            for (DWORD i = 0; EnumDisplaySettingsExW(d.Device, i, &mode, EDS_ROTATEDMODE); ++i)
            {
                if (mode.dmBitsPerPel != d.Initial.dmBitsPerPel)
                    continue;
                if (Id == Sizes && (mode.dmPelsWidth != LOWORD(value) || mode.dmPelsHeight != HIWORD(value) ||
                                    mode.dmDisplayOrientation != d.Pending.dmDisplayOrientation))
                    continue;
                if (Id == Orientations && mode.dmDisplayOrientation != value)
                    continue;
                mode.dmPosition = d.Pending.dmPosition;
                d.Pending = mode;
                if (Id == Orientations || mode.dmDisplayFrequency == d.Initial.dmDisplayFrequency)
                    break;
            }
        }
        Sync();
    }
}
}

DesktopPage *
NewResolution()
{
    return new DisplayPage();
}
}
