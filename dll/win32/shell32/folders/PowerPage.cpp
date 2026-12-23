#include <precomp.h>
#include "DesktopPages.h"

namespace Panel
{
namespace
{
/* Public power GUIDs from potypes.h are absent from the user mode headers. */
static const GUID GUID_MAX_POWER_SAVINGS =
    {0xA1841308, 0x3541, 0x4FAB, {0xBC, 0x81, 0xF7, 0x15, 0x56, 0xF2, 0x0B, 0x4A}};
static const GUID GUID_MIN_POWER_SAVINGS =
    {0x8C5E7FDA, 0xE8BF, 0x4A96, {0x9A, 0x85, 0xA6, 0xE2, 0x3A, 0x8C, 0x63, 0x5C}};
static const GUID GUID_TYPICAL_POWER_SAVINGS =
    {0x381B4222, 0xF694, 0x41F0, {0x96, 0x85, 0xFF, 0x5B, 0xB2, 0x60, 0xDF, 0x2E}};
static const GUID GUID_VIDEO_SUBGROUP =
    {0x7516B95F, 0xF776, 0x4464, {0x8C, 0x53, 0x06, 0x16, 0x7F, 0x40, 0xCC, 0x99}};
static const GUID GUID_VIDEO_POWERDOWN_TIMEOUT =
    {0x3C0BC021, 0xC8A8, 0x4E07, {0xA9, 0x73, 0x6B, 0x14, 0xCB, 0xCB, 0x2B, 0x7E}};
static const GUID GUID_DISK_SUBGROUP =
    {0x0012EE47, 0x9041, 0x4B5D, {0x9B, 0x77, 0x53, 0x5F, 0xBA, 0x8B, 0x14, 0x42}};
static const GUID GUID_DISK_POWERDOWN_TIMEOUT =
    {0x6738E2C4, 0xE8A5, 0x4A42, {0xB1, 0x6A, 0xE0, 0x40, 0xE7, 0x69, 0x75, 0x6E}};
static const GUID GUID_SLEEP_SUBGROUP =
    {0x238C9FA8, 0x0AAD, 0x41ED, {0x83, 0xF4, 0x97, 0xBE, 0x24, 0x2C, 0x8F, 0x20}};
static const GUID GUID_STANDBY_TIMEOUT =
    {0x29F6C1DB, 0x86DA, 0x48C5, {0x9F, 0xDB, 0xF2, 0xB6, 0x7B, 0x1F, 0x44, 0xDA}};
static const GUID GUID_SYSTEM_BUTTON_SUBGROUP =
    {0x4F971E89, 0xEEBD, 0x4455, {0xA8, 0xDE, 0x9E, 0x59, 0x04, 0x0E, 0x73, 0x47}};
static const GUID GUID_POWERBUTTON_ACTION =
    {0x7648EFA3, 0xDD9C, 0x4E3E, {0xB5, 0x66, 0x50, 0xF9, 0x29, 0x38, 0x62, 0x80}};
static const GUID GUID_SLEEPBUTTON_ACTION =
    {0x96996BC0, 0xAD50, 0x47EC, {0x92, 0x3B, 0x6F, 0x41, 0x87, 0x4D, 0xD9, 0xEB}};
static const GUID GUID_LIDCLOSE_ACTION =
    {0x5CA83367, 0x6E45, 0x459F, {0xA2, 0x7B, 0x47, 0x6B, 0x1D, 0x01, 0xC9, 0x36}};

enum
{
    PlanGroup = 100, PlanSource, PlanName, NameLabel, SourceLabel,
    Plugged, Battery, Rule, Notice, LabelBase = 130, SettingBase = 150,
    FirstPlan = 1200, PlanStride = 3
};

struct Setting
{
    const GUID *Group;
    const GUID *Key;
    UINT Label;
};

static const Setting Timers[] =
{
    {&GUID_VIDEO_SUBGROUP, &GUID_VIDEO_POWERDOWN_TIMEOUT, IDS_PWR_DISPLAY},
    {&GUID_SLEEP_SUBGROUP, &GUID_STANDBY_TIMEOUT, IDS_PWR_SLEEP},
    {&GUID_DISK_SUBGROUP, &GUID_DISK_POWERDOWN_TIMEOUT, IDS_PWR_DISK}
};

static const Setting Buttons[] =
{
    {&GUID_SYSTEM_BUTTON_SUBGROUP, &GUID_POWERBUTTON_ACTION, IDS_PWR_PRESSPOWER},
    {&GUID_SYSTEM_BUTTON_SUBGROUP, &GUID_SLEEPBUTTON_ACTION, IDS_PWR_PRESSSLEEP},
    {&GUID_SYSTEM_BUTTON_SUBGROUP, &GUID_LIDCLOSE_ACTION, IDS_PWR_CLOSELID}
};

struct Plan
{
    GUID Id;
    WCHAR Name[260];
    WCHAR Description[512];
};

struct Change
{
    GUID Scheme;
    const Setting *Option;
    bool Dc;
    DWORD Before, After;
};

struct String
{
    WCHAR Value[256] = {};

    explicit String(_In_ UINT Id)
    {
        LoadStringW(shell32_hInstance, Id, Value, ARRAYSIZE(Value));
    }

    operator PCWSTR() const { return Value; }
};

static bool
ActiveScheme(
    _Out_ GUID &Id)
{
    GUID *scheme = NULL;
    if (PowerGetActiveScheme(NULL, &scheme) != ERROR_SUCCESS)
        return false;
    Id = *scheme;
    LocalFree(scheme);
    return true;
}

static bool
Stock(
    _In_ REFGUID Id)
{
    return IsEqualGUID(Id, GUID_TYPICAL_POWER_SAVINGS) || IsEqualGUID(Id, GUID_MAX_POWER_SAVINGS) ||
           IsEqualGUID(Id, GUID_MIN_POWER_SAVINGS);
}

static DWORD
ReadValue(
    _In_ REFGUID Id,
    _In_ const Setting &Option,
    _In_ bool Dc,
    _Out_ DWORD &Value)
{
    auto read = Dc ? PowerReadDCValueIndex : PowerReadACValueIndex;
    return read(NULL, &Id, Option.Group, Option.Key, &Value);
}

static bool
WriteValue(
    _In_ const Change &Value,
    _In_ bool Reverse)
{
    auto write = Value.Dc ? PowerWriteDCValueIndex : PowerWriteACValueIndex;
    return write(NULL, &Value.Scheme, Value.Option->Group, Value.Option->Key,
                 Reverse ? Value.Before : Value.After) == ERROR_SUCCESS;
}

static bool
AddChoice(
    _In_ HWND Combo,
    _In_z_ PCWSTR Label,
    _In_ DWORD Value,
    _In_ DWORD Current)
{
    LRESULT row = SendMessageW(Combo, CB_ADDSTRING, 0, (LPARAM)Label);
    if (row < 0)
        return false;
    SendMessageW(Combo, CB_SETITEMDATA, row, Value);
    if (Value == Current)
        SendMessageW(Combo, CB_SETCURSEL, row, 0);
    return true;
}

static void
FillTimers(
    _In_ HWND Combo,
    _In_ DWORD Current)
{
    static const UINT minutes[] = {1, 2, 3, 4, 5, 10, 15, 20, 25, 30, 45, 60, 120, 180, 240, 300};
    WCHAR label[80];
    for (UINT count : minutes)
    {
        if (count == 1 || count == 60)
            StringCchCopyW(label, ARRAYSIZE(label), String(count == 1 ? IDS_PWR_MINUTE : IDS_PWR_HOUR));
        else if (count < 60)
            StringCchPrintfW(label, ARRAYSIZE(label), String(IDS_PWR_MINUTES), count);
        else
            StringCchPrintfW(label, ARRAYSIZE(label), String(IDS_PWR_HOURS), count / 60);
        AddChoice(Combo, label, count * 60, Current);
    }
    AddChoice(Combo, String(IDS_PWR_NEVER), 0, Current);
    if (SendMessageW(Combo, CB_GETCURSEL, 0, 0) == CB_ERR)
    {
        StringCchPrintfW(label, ARRAYSIZE(label), String(IDS_PWR_SECONDS), Current);
        AddChoice(Combo, label, Current, Current);
    }
}

class PowerPage : public DesktopPage
{
    CSimpleArray<Plan> Plans;
    GUID Active = {}, Target;
    SYSTEM_POWER_CAPABILITIES Caps = {};
    bool Ready = false, Valid = false, Expanded = false, HasBattery = false;
    bool CanSleep = false, CanHibernate = false, ShowSystem = false;
    bool Available[3] = {};
    DWORD Original[6] = {};
    HFONT Section = NULL;

    int Find(_In_ REFGUID Id) const;
    bool ReadPlans();
    void Load() override;
    int Layout() override;
    void Select(_In_ int Id, _In_ int Code) override;
    void Draw(_In_ const DRAWITEMSTRUCT &Draw) override;
    void Update(_In_ UINT Msg, _In_ WPARAM Param, _In_ LPARAM Data) override;
    int Overview();
    int Editor();
    int Creator();
    int Navigation(_In_ int Y);
    void UpdateChecks();
    void SetChoices(_In_ HWND Control, _In_ DWORD Current);
    bool Changed() const;
    bool SaveValues();
    bool HasName(_In_z_ PCWSTR Name) const;
    void Restore();
    void Duplicate();
    void DeletePlan();

public:
    explicit PowerPage(_In_ REFGUID Id) : Target(Id) {}
    ~PowerPage() override
    {
        if (Section)
            DeleteObject(Section);
    }
};

int
PowerPage::Find(
    _In_ REFGUID Id) const
{
    for (int i = 0; i < Plans.GetSize(); ++i)
    {
        if (IsEqualGUID(Plans[i].Id, Id))
            return i;
    }
    return -1;
}

bool
PowerPage::ReadPlans()
{
    if (!ActiveScheme(Active))
        return false;
    for (ULONG index = 0; ; ++index)
    {
        Plan plan = {};
        DWORD size = sizeof(plan.Id);
        DWORD result = PowerEnumerate(NULL, NULL, NULL, ACCESS_SCHEME, index, (PUCHAR)&plan.Id, &size);
        if (result == ERROR_NO_MORE_ITEMS)
            break;
        if (result || size != sizeof(plan.Id) || FirstPlan + (index + 1) * PlanStride >= 0xffff)
            return false;
        size = sizeof(plan.Name) - sizeof(WCHAR);
        if (PowerReadFriendlyName(NULL, &plan.Id, NULL, NULL, (PUCHAR)plan.Name, &size) || !plan.Name[0])
            StringCchCopyW(plan.Name, ARRAYSIZE(plan.Name), String(IDS_PWR_UNKNOWN));
        size = sizeof(plan.Description) - sizeof(WCHAR);
        if (PowerReadDescription(NULL, &plan.Id, NULL, NULL, (PUCHAR)plan.Description, &size))
            plan.Description[0] = 0;
        if (!Plans.Add(plan))
            return false;
    }
    if (IsEqualGUID(Target, GUID_NULL))
        Target = Active;
    return Find(Active) >= 0 && Find(Target) >= 0;
}

void
PowerPage::Load()
{
    LOGFONTW face;
    if (GetObjectW(Font, sizeof(face), &face))
    {
        face.lfHeight = -Px(15);
        Section = CreateFontIndirectW(&face);
    }
    Valid = ReadPlans();
    ShowSystem = PageAllowed(SystemInfo);
    if (Page == PowerPlan || Page == PowerButtons)
    {
        SYSTEM_POWER_STATUS supply;
        bool known = !!GetPwrCapabilities(&Caps);
        HasBattery = Caps.SystemBatteriesPresent ||
                     (GetSystemPowerStatus(&supply) && supply.BatteryFlag != 255 &&
                      !(supply.BatteryFlag & 128));
        CanSleep = Caps.SystemS1 || Caps.SystemS2 || Caps.SystemS3;
        CanHibernate = Caps.SystemS4 && Caps.HiberFilePresent;
        Available[0] = Page == PowerPlan || !known || Caps.PowerButtonPresent;
        Available[1] = Page == PowerPlan ? CanSleep : !!Caps.SleepButtonPresent;
        Available[2] = Page == PowerPlan || Caps.LidPresent;
    }
    if (Valid && Page == PowerOptions)
        SetTimer(Window, 1, 2500, NULL);
    Ready = true;
}

int
PowerPage::Navigation(
    _In_ int Y)
{
    int top = 59;
    auto link = [&](int id, UINT label)
    {
        HWND wnd = Link(id, String(label), Side ? 13 : Left, Side ? top : Y, Side ? 157 : Space);
        if (Side)
        {
            SetPropW(wnd, L"PanelSide", (HANDLE)1);
            top += 27;
        }
        else
        {
            RemovePropW(wnd, L"PanelSide");
            Y += 25;
        }
    };
    if (Page != PowerOptions)
        link(GoPower, IDS_PWR_RETURN);
    if (Valid)
    {
        if (Page != PowerButtons)
            link(GoButtons, IDS_PWR_SIDEBUTTONS);
        if (Page != PowerCreate)
            link(GoCreate, IDS_PWR_SIDECREATE);
        if (Page != PowerPlan)
            link(GoPlan, IDS_PWR_SIDEEDIT);
    }
    top += 18;
    link(GoClassic, IDS_PWR_LEGACY);
    if (ShowSystem)
        link(GoSystem, IDS_PAGE_SYSTEM);
    return Y + 16;
}

int
PowerPage::Layout()
{
    if (!Ready)
        return 0;
    int y;
    if (!Valid)
    {
        TitleText(String(IDS_SYS_POWER), String(IDS_PWR_FAIL));
        y = 86;
    }
    else if (Page == PowerOptions)
        y = Overview();
    else if (Page == PowerCreate)
        y = Creator();
    else
        y = Editor();
    return Navigation(y);
}

void
PowerPage::UpdateChecks()
{
    for (int i = 0; i < Plans.GetSize(); ++i)
    {
        bool current = IsEqualGUID(Plans[i].Id, Active);
        CheckDlgButton(Window, FirstPlan + i * PlanStride, current ? BST_CHECKED : BST_UNCHECKED);
    }
}

void
PowerPage::Update(
    _In_ UINT Msg,
    _In_ WPARAM Param,
    _In_ LPARAM Data)
{
    if (Msg == WM_TIMER && Param == 1 && IsWindowVisible(Window))
    {
        GUID id;
        if (ActiveScheme(id) && !IsEqualGUID(Active, id) && Find(id) >= 0)
        {
            Active = id;
            Reflow();
        }
    }
}

int
PowerPage::Overview()
{
    TitleText(String(IDS_PWR_CHOOSE), String(IDS_PWR_INTRO));
    Add(PlanGroup, WC_STATICW, String(IDS_PWR_PREFERRED), SS_OWNERDRAW, Left, 83, Space, 26);
    int y = 117;
    int preferred = Find(GUID_TYPICAL_POWER_SAVINGS);
    int second = Find(Active);
    if (preferred == second)
        second = Find(GUID_MAX_POWER_SAVINGS);

    auto row = [&](int i, bool show)
    {
        if (i < 0)
            return;
        const Plan &plan = Plans[i];
        int radio = FirstPlan + i * PlanStride;
        if (!show)
        {
            for (int part = 0; part < PlanStride; ++part)
            {
                if (Child(radio + part))
                    ShowWindow(Child(radio + part), SW_HIDE);
            }
            return;
        }
        WCHAR name[340];
        if (i == preferred)
            StringCchPrintfW(name, ARRAYSIZE(name), String(IDS_PWR_RECOMMENDED), plan.Name);
        else
            StringCchCopyW(name, ARRAYSIZE(name), plan.Name);
        bool stacked = Space < 400;
        int edit = Space - 145;
        HWND choice = Add(radio, WC_BUTTONW, name, BS_RADIOBUTTON | BS_NOTIFY | WS_TABSTOP,
                          Left + 12, y, stacked ? Space - 12 : edit - 14, 24);
        HWND change = Link(radio + 1, String(IDS_PWR_CHANGE),
                           Left + (stacked ? 31 : edit), y + (stacked ? 25 : 0), 145);
        int detail = y + (stacked ? 51 : 24);
        HWND description = Add(radio + 2, WC_STATICW, plan.Description, SS_NOPREFIX | SS_LEFT,
                               Left + 31, detail, Space - 41, 39);
        ShowWindow(choice, SW_SHOWNOACTIVATE);
        ShowWindow(change, SW_SHOWNOACTIVATE);
        ShowWindow(description, SW_SHOWNOACTIVATE);
        y = detail + (plan.Description[0] ? 48 : 13);
    };
    row(preferred, true);
    row(second, true);
    if (Plans.GetSize() > (preferred >= 0) + (second >= 0))
    {
        HWND more = Add(GoMore, WC_BUTTONW, L"", BS_OWNERDRAW | WS_TABSTOP | BS_NOTIFY,
                        Left, y, Space, 28);
        SetWindowTextW(more, String(Expanded ? IDS_PWR_LESS : IDS_PWR_MORE));
        y += 33;
        for (int i = 0; i < Plans.GetSize(); ++i)
        {
            if (i != preferred && i != second)
                row(i, Expanded);
        }
    }
    UpdateChecks();
    return y + 15;
}

void
PowerPage::Draw(
    _In_ const DRAWITEMSTRUCT &Draw)
{
    if (Draw.CtlID >= FirstPlan)
    {
        PaintLink(Draw);
        return;
    }
    HDC dc = Draw.hDC;
    RECT r = Draw.rcItem;
    FillRect(dc, &r, GetSysColorBrush(COLOR_WINDOW));
    int mid = r.bottom / 2;
    if (Draw.CtlID != Rule)
    {
        WCHAR title[128];
        int len = GetWindowTextW(Draw.hwndItem, title, ARRAYSIZE(title));
        bool more = Draw.CtlID == GoMore;
        bool hot = more && (Draw.itemState & (ODS_SELECTED | ODS_FOCUS | ODS_HOTLIGHT));
        if (more)
        {
            int center = Px(7);
            for (int i = 0; i < Px(5); ++i)
            {
                int y = mid + (Expanded ? Px(2) - i : i - Px(2));
                int radius = Px(5) - i;
                RECT mark = {center - radius, y, center + radius + 1, y + 1};
                Fill(dc, mark, Contrast ? GetSysColor(COLOR_WINDOWTEXT) : RGB(45, 101, 144));
            }
            r.left = Px(20);
        }
        HFONT face = more ? (hot ? Underline : Font) : (Section ? Section : Font);
        Text(dc, r, title, face, RGB(19, 89, 148));
        SIZE size = {};
        GetTextExtentPoint32W(dc, title, len, &size);
        r.left += size.cx + Px(10);
        if (Draw.itemState & ODS_FOCUS)
            DrawFocusRect(dc, &Draw.rcItem);
    }
    r.top = mid;
    r.bottom = mid + 1;
    if (r.left < r.right)
        Fill(dc, r, Contrast ? GetSysColor(COLOR_WINDOWTEXT) : RGB(198, 215, 225));
}

bool
PowerPage::HasName(
    _In_z_ PCWSTR Name) const
{
    for (int i = 0; i < Plans.GetSize(); ++i)
    {
        if (!lstrcmpiW(Plans[i].Name, Name))
            return true;
    }
    return false;
}

int
PowerPage::Creator()
{
    TitleText(String(IDS_PWR_CREATE), String(IDS_PWR_TEMPLATE));
    Label(SourceLabel, String(IDS_PWR_FROM), Left, 92, Space);
    int width = min(Space, 355);
    HWND combo = Combo(PlanSource, Left, 118, width);
    if (!SendMessageW(combo, CB_GETCOUNT, 0, 0))
    {
        int selected = Find(Active);
        for (int i = 0; i < Plans.GetSize(); ++i)
            AddChoice(combo, Plans[i].Name, i, selected);
    }
    Label(NameLabel, String(IDS_PWR_NAME), Left, 158, Space);
    bool first = !Child(PlanName);
    HWND edit = Add(PlanName, WC_EDITW, L"", WS_TABSTOP | ES_AUTOHSCROLL,
                    Left, 184, width, 24, WS_EX_CLIENTEDGE);
    if (first)
    {
        WCHAR name[128];
        UINT suffix = 1;
        do
        {
            StringCchPrintfW(name, ARRAYSIZE(name), String(IDS_PWR_NEW), suffix++);
        } while (HasName(name));
        SendMessageW(edit, EM_LIMITTEXT, 128, 0);
        SendMessageW(edit, EM_SETMARGINS, EC_LEFTMARGIN, Px(4));
        SetWindowTextW(edit, name);
        SendMessageW(edit, EM_SETSEL, 0, -1);
    }
    Label(Notice, String(IDS_PWR_AUTO), Left, 216, Space);
    Add(Rule, WC_STATICW, L"", SS_OWNERDRAW, Left, 256, Space, 3);
    Button(Save, String(IDS_PWR_MAKE), Left + Space - 193, 275, 94);
    Button(Cancel, String(IDS_PWR_CANCEL), Left + Space - 90, 275, 90);
    return 324;
}

void
PowerPage::Duplicate()
{
    WCHAR name[129];
    GetDlgItemTextW(Window, PlanName, name, ARRAYSIZE(name));
    StrTrimW(name, L" \t");
    if (!name[0] || HasName(name))
    {
        Error(String(IDS_PWR_INVALID));
        SetFocus(Child(PlanName));
        return;
    }

    LRESULT index = SendDlgItemMessageW(Window, PlanSource, CB_GETCURSEL, 0, 0);
    if (index < 0 || index >= Plans.GetSize())
        return;
    GUID *copy = NULL;
    if (PowerDuplicateScheme(NULL, &Plans[index].Id, &copy))
    {
        Error(String(IDS_PWR_DUPFAIL));
        return;
    }
    String description(IDS_PWR_CUSTOM);
    DWORD status = PowerWriteFriendlyName(NULL, copy, NULL, NULL, (PUCHAR)name,
                                           (lstrlenW(name) + 1) * sizeof(WCHAR));
    if (!status)
        status = PowerWriteDescription(NULL, copy, NULL, NULL, (PUCHAR)description.Value,
                                       (lstrlenW(description) + 1) * sizeof(WCHAR));
    if (!status)
        status = PowerSetActiveScheme(NULL, copy);
    if (status)
        Error(String(PowerDeleteScheme(NULL, copy) ? IDS_PWR_ROLLBACK : IDS_PWR_DUPFAIL));
    else
        Go(PowerOptions);
    LocalFree(copy);
}

void
PowerPage::DeletePlan()
{
    if (Stock(Target) || IsEqualGUID(Target, Active))
        return;
    WCHAR message[512];
    StringCchPrintfW(message, ARRAYSIZE(message), String(IDS_PWR_CONFIRM), Plans[Find(Target)].Name);
    if (MessageBoxW(Window, message, String(IDS_SYS_POWER),
                    MB_YESNO | MB_DEFBUTTON2 | MB_ICONWARNING) != IDYES)
        return;
    if (PowerDeleteScheme(NULL, &Target))
        Error(String(IDS_PWR_DELETEFAIL));
    else
        Go(PowerOptions);
}

void
PowerPage::SetChoices(
    _In_ HWND Control,
    _In_ DWORD Current)
{
    SendMessageW(Control, CB_RESETCONTENT, 0, 0);
    if (Page == PowerPlan)
    {
        FillTimers(Control, Current);
        return;
    }
    AddChoice(Control, String(IDS_PWR_NOTHING), 0, Current);
    if (CanSleep || Current == 1)
        AddChoice(Control, String(IDS_PWR_SUSPEND), 1, Current);
    if (CanHibernate || Current == 2)
        AddChoice(Control, String(IDS_PWR_HIBERNATE), 2, Current);
    AddChoice(Control, String(IDS_PWR_OFF), 3, Current);
    if (Current > 3)
    {
        WCHAR label[64];
        StringCchPrintfW(label, ARRAYSIZE(label), String(IDS_PWR_OTHER), Current);
        AddChoice(Control, label, Current, Current);
    }
}

static bool
SelectedValue(
    _In_ HWND Control,
    _Out_ DWORD &Value)
{
    if (!Control || !IsWindowEnabled(Control))
        return false;
    LRESULT row = SendMessageW(Control, CB_GETCURSEL, 0, 0);
    if (row < 0)
        return false;
    Value = (DWORD)SendMessageW(Control, CB_GETITEMDATA, row, 0);
    return true;
}

bool
PowerPage::Changed() const
{
    for (int i = 0; i < ARRAYSIZE(Original); ++i)
    {
        DWORD value;
        if (SelectedValue(Child(SettingBase + i), value) && value != Original[i])
            return true;
    }
    return false;
}

int
PowerPage::Editor()
{
    const bool timers = Page == PowerPlan;
    const Setting *options = timers ? Timers : Buttons;
    if (timers)
    {
        WCHAR title[390];
        StringCchPrintfW(title, ARRAYSIZE(title), String(IDS_PWR_HEAD), Plans[Find(Target)].Name);
        TitleText(title, String(IDS_PWR_DETAIL));
    }
    else
        TitleText(String(IDS_PWR_ACTIONS), String(IDS_PWR_GLOBAL));

    if (!Available[0] && !Available[1] && !Available[2])
    {
        Label(Notice, String(IDS_PWR_NOBUTTON), Left, 100, Space);
        return 155;
    }

    int columns = HasBattery ? 2 : 1;
    int width = min(185, (Space - 201) / columns);
    bool stacked = width < 110;
    if (stacked)
        width = Space / columns;
    int first = stacked ? 0 : 201;
    if (HasBattery)
        Label(Battery, String(IDS_PWR_DC), Left + first, 96, width);
    Label(Plugged, String(IDS_PWR_AC), Left + first + (columns - 1) * width, 96, width);
    Add(PlanGroup, WC_STATICW, L"", SS_OWNERDRAW, Left, 120, Space, 4);
    int y = 137;
    for (int row = 0; row < 3; ++row)
    {
        if (!Available[row])
            continue;
        Label(LabelBase + row, String(options[row].Label), Left, y, stacked ? Space : first - 6);
        if (stacked)
            y += 24;
        for (int column = 0; column < columns; ++column)
        {
            bool dc = HasBattery && column == 0;
            int index = row * 2 + dc;
            HWND box = Combo(SettingBase + index, Left + first + column * width, y, width - 9);
            if (SendMessageW(box, CB_GETCOUNT, 0, 0))
                continue;
            if (ReadValue(Target, options[row], dc, Original[index]))
            {
                AddChoice(box, String(IDS_PWR_NOTAVAILABLE), 0, 0);
                EnableWindow(box, FALSE);
            }
            else
                SetChoices(box, Original[index]);
        }
        y += 41;
    }
    if (timers)
    {
        if (!CanSleep)
        {
            Label(Notice, String(IDS_PWR_UNSUPPORTED), Left, y, Space);
            y += 27;
        }
        if (Stock(Target))
        {
            Link(GoDefaults, String(IDS_PWR_DEFAULTS), Left, y, Space);
            y += 26;
        }
        else if (!IsEqualGUID(Active, Target))
        {
            Link(GoDelete, String(IDS_PWR_DELETE), Left, y, Space);
            y += 26;
        }
    }
    Add(Rule, WC_STATICW, L"", SS_OWNERDRAW, Left, y + 18, Space, 4);
    y += 38;
    EnableWindow(Button(Save, String(IDS_PWR_SAVE), Left + Space - 219, y, 120), Changed());
    Button(Cancel, String(IDS_PWR_CANCEL), Left + Space - 90, y, 90);
    return y + 47;
}

void
PowerPage::Restore()
{
    DWORD values[ARRAYSIZE(Original)] = {};
    for (int i = 0; i < ARRAYSIZE(Original); ++i)
    {
        HWND box = Child(SettingBase + i);
        if (!box || !IsWindowEnabled(box))
            continue;
        const Setting &option = Timers[i / 2];
        auto read = (i & 1) ? PowerReadDCDefaultIndex : PowerReadACDefaultIndex;
        if (read(NULL, &Target, option.Group, option.Key, &values[i]))
        {
            Error(String(IDS_PWR_RESETFAIL));
            return;
        }
    }
    for (int i = 0; i < ARRAYSIZE(Original); ++i)
    {
        HWND box = Child(SettingBase + i);
        if (box && IsWindowEnabled(box))
            SetChoices(box, values[i]);
    }
    EnableWindow(Child(Save), Changed());
}

bool
PowerPage::SaveValues()
{
    const bool global = Page == PowerButtons;
    const Setting *settings = global ? Buttons : Timers;
    CSimpleArray<Change> pending;
    for (int i = 0; i < ARRAYSIZE(Original); ++i)
    {
        DWORD value;
        if (!SelectedValue(Child(SettingBase + i), value) || value == Original[i])
            continue;
        for (int n = 0; n < Plans.GetSize(); ++n)
        {
            if (!global && !IsEqualGUID(Plans[n].Id, Target))
                continue;
            Change change = {Plans[n].Id, settings + i / 2, (i & 1) != 0, 0, value};
            if (ReadValue(change.Scheme, *change.Option, change.Dc, change.Before) ||
                (IsEqualGUID(change.Scheme, Target) && change.Before != Original[i]))
            {
                Error(String(IDS_PWR_STALE));
                return false;
            }
            if (change.Before != value && !pending.Add(change))
            {
                Error(String(IDS_PWR_NOACCESS));
                return false;
            }
        }
    }

    GUID current;
    if (!ActiveScheme(current))
    {
        Error(String(IDS_PWR_FAIL));
        return false;
    }
    int written = 0;
    while (written < pending.GetSize() && WriteValue(pending[written], false))
        ++written;
    if (written == pending.GetSize() &&
        ((!global && !IsEqualGUID(current, Target)) || PowerSetActiveScheme(NULL, &current) == ERROR_SUCCESS))
        return true;

    bool undone = true;
    while (written > 0)
    {
        --written;
        if (!WriteValue(pending[written], true))
            undone = false;
    }
    Error(String(undone ? IDS_PWR_NOACCESS : IDS_PWR_ROLLBACK));
    return false;
}

void
PowerPage::Select(
    _In_ int Id,
    _In_ int Code)
{
    if (Id >= FirstPlan && Page == PowerOptions)
    {
        int index = (Id - FirstPlan) / PlanStride;
        if (index >= Plans.GetSize())
            return;
        const GUID &scheme = Plans[index].Id;
        if ((Id - FirstPlan) % PlanStride == 1)
        {
            Go(PowerPlan, &scheme);
            return;
        }
        if (!IsEqualGUID(scheme, Active))
        {
            if (PowerSetActiveScheme(NULL, &scheme))
                Error(String(IDS_PWR_SWITCHFAIL));
            else
                Active = scheme;
            Reflow();
        }
        return;
    }
    if (Id >= SettingBase && Id < SettingBase + ARRAYSIZE(Original))
    {
        EnableWindow(Child(Save), Changed());
        return;
    }
    switch (Id)
    {
        case GoSystem: Go(SystemInfo); break;
        case GoPower:
        case Cancel: Go(PowerOptions); break;
        case GoPlan: Go(PowerPlan); break;
        case GoCreate: Go(PowerCreate); break;
        case GoButtons: Go(PowerButtons); break;
        case GoClassic: SHELL_ExecuteControlPanelCPL(Window, L"powercfg.cpl"); break;
        case GoDefaults: Restore(); break;
        case GoDelete: DeletePlan(); break;
        case GoMore:
            Expanded = !Expanded;
            Reflow();
            break;
        case Save:
            if (Page == PowerCreate)
                Duplicate();
            else if (SaveValues())
                Go(PowerOptions);
            break;
    }
}
}

DesktopPage *
NewPowerPage(
    _In_ REFGUID Scheme)
{
    return new PowerPage(Scheme);
}
}
