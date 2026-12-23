#include <precomp.h>
#include "DesktopPages.h"
#include <reactos/buildno.h>
#include <reactos/version.h>
#include <lm.h>
#include <lmjoin.h>

namespace Panel
{
namespace
{
enum
{
    EditionHeading = 100, EditionName, BuildLabel, Emblem, HardwareHeading,
    NameHeading, ToolsHeading, FirstRow
};

enum Field
{
    Model, Processor, Memory, Architecture, Computer, FullName, Description, Membership, FieldCount
};

struct Property
{
    UINT Title;
    WCHAR Value[256];
};

class SystemPage : public DesktopPage
{
    Property Fields[FieldCount] = {};
    WCHAR Edition[64] = {};
    WCHAR Build[128] = {};
    HFONT Section = NULL;
    HICON Logo = NULL;
    bool ShowPower = false;
    bool ShowNetwork = false;
    bool Ready = false;

    void ReadMemory();
    void ReadHardware();
    void ReadIdentity();
    bool CopyInformation();
    int Rows(_In_ int First, _In_ int Last, _In_ int Y);
    void Load() override;
    int Layout() override;
    void Draw(_In_ const DRAWITEMSTRUCT &Draw) override;
    void Select(_In_ int Id, _In_ int Code) override;

public:
    ~SystemPage() override
    {
        if (Logo)
            DestroyIcon(Logo);
        if (Section)
            DeleteObject(Section);
    }
};

struct Resource
{
    WCHAR Value[128] = {};

    explicit Resource(_In_ UINT Id)
    {
        LoadStringW(shell32_hInstance, Id, Value, ARRAYSIZE(Value));
    }

    operator PCWSTR() const { return Value; }
};

static void
ReadString(
    _In_z_ PCWSTR Key,
    _In_z_ PCWSTR Name,
    _Out_writes_z_(Count) PWSTR Value,
    _In_ DWORD Count)
{
    DWORD bytes = Count * sizeof(*Value);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, Key, Name, RRF_RT_REG_SZ, NULL, Value, &bytes))
        Value[0] = 0;
    else
        StrTrimW(Value, L" \t");
}

void
SystemPage::ReadMemory()
{
    MEMORYSTATUSEX status = {sizeof(status)};
    ULONGLONG usable = GlobalMemoryStatusEx(&status) ? status.ullTotalPhys : 0;
    ULONGLONG installed = 0;
    typedef BOOL (WINAPI *ReadInstalledMemory)(PULONGLONG);
    auto read = (ReadInstalledMemory)GetProcAddress(GetModuleHandleW(L"kernel32.dll"),
                                                   "GetPhysicallyInstalledSystemMemory");
    Property &memory = Fields[Memory];
    if (read && read(&installed) && installed && installed <= MAXLONGLONG / 1024 &&
        installed * 1024 >= usable)
    {
        memory.Title = IDS_SYS_RAM;
        WCHAR total[48], available[48];
        StrFormatByteSizeW(installed * 1024, total, ARRAYSIZE(total));
        StrFormatByteSizeW(usable, available, ARRAYSIZE(available));
        if (usable && lstrcmpW(total, available))
            StringCchPrintfW(memory.Value, ARRAYSIZE(memory.Value), Resource(IDS_SYS_BOTH), total, available);
        else
            StringCchCopyW(memory.Value, ARRAYSIZE(memory.Value), total);
    }
    else
    {
        memory.Title = IDS_SYS_USABLE;
        if (usable)
            StrFormatByteSizeW(usable, memory.Value, ARRAYSIZE(memory.Value));
    }
}

void
SystemPage::ReadHardware()
{
    static const WCHAR bios[] = L"HARDWARE\\DESCRIPTION\\System\\BIOS";
    static const WCHAR cpu[] = L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0";
    WCHAR vendor[128], product[128];
    ReadString(bios, L"SystemManufacturer", vendor, ARRAYSIZE(vendor));
    ReadString(bios, L"SystemProductName", product, ARRAYSIZE(product));
    Property &model = Fields[Model];
    if (product[0])
    {
        model.Title = IDS_SYS_MODEL;
        if (vendor[0] && StrStrIW(product, vendor) != product)
            StringCchPrintfW(model.Value, ARRAYSIZE(model.Value), L"%s %s", vendor, product);
        else
            StringCchCopyW(model.Value, ARRAYSIZE(model.Value), product);
    }
    Property &processor = Fields[Processor];
    processor.Title = IDS_SYS_PROCESSOR;
    ReadString(cpu, L"ProcessorNameString", processor.Value, ARRAYSIZE(processor.Value));
    if (!processor.Value[0])
        ReadString(cpu, L"Identifier", processor.Value, ARRAYSIZE(processor.Value));

    SYSTEM_INFO info;
    GetNativeSystemInfo(&info);
    UINT architecture = 0;
    UINT bits = sizeof(void *) * 8;
    switch (info.wProcessorArchitecture)
    {
        case PROCESSOR_ARCHITECTURE_AMD64:
            architecture = IDS_SYS_CPU_64;
            bits = 64;
            break;
        case PROCESSOR_ARCHITECTURE_INTEL:
            architecture = IDS_SYS_CPU_32;
            bits = 32;
            break;
#ifdef PROCESSOR_ARCHITECTURE_ARM64
        case PROCESSOR_ARCHITECTURE_ARM64:
            architecture = IDS_SYS_CPU_ARM64;
            bits = 64;
            break;
#endif
        case PROCESSOR_ARCHITECTURE_ARM:
            architecture = IDS_SYS_CPU_ARM;
            bits = 32;
            break;
    }
    Property &type = Fields[Architecture];
    type.Title = IDS_SYS_TYPE;
    if (architecture)
        StringCchPrintfW(type.Value, ARRAYSIZE(type.Value), Resource(IDS_SYS_PLATFORM),
                         bits, Resource(architecture).Value);
    else
        StringCchPrintfW(type.Value, ARRAYSIZE(type.Value), Resource(IDS_SYS_BITS), bits);
    ReadMemory();
}

void
SystemPage::ReadIdentity()
{
    Property &name = Fields[Computer];
    Property &full = Fields[FullName];
    Property &description = Fields[Description];
    name.Title = IDS_SYS_NAME;
    full.Title = IDS_SYS_FULLNAME;
    DWORD length = ARRAYSIZE(name.Value);
    if (!GetComputerNameW(name.Value, &length))
        name.Value[0] = 0;
    length = ARRAYSIZE(full.Value) - 1;
    if (!GetComputerNameExW(ComputerNameDnsFullyQualified, full.Value, &length) || !full.Value[0])
        StringCchCopyW(full.Value, ARRAYSIZE(full.Value), name.Value);
    else
        StrTrimW(full.Value, L".");

    ReadString(L"SYSTEM\\CurrentControlSet\\Services\\LanmanServer\\Parameters", L"srvcomment",
               description.Value, ARRAYSIZE(description.Value));
    if (description.Value[0])
        description.Title = IDS_SYS_DESCRIPTION;

    Property &group = Fields[Membership];
    group.Title = IDS_SYS_WORKGROUP;
    NETSETUP_JOIN_STATUS joined = NetSetupUnknownStatus;
    LPWSTR domain = NULL;
    if (NetGetJoinInformation(NULL, &domain, &joined) == NERR_Success)
    {
        if (joined == NetSetupDomainName)
            group.Title = IDS_SYS_DOMAIN;
        if (joined == NetSetupUnjoined)
            StringCchCopyW(group.Value, ARRAYSIZE(group.Value), Resource(IDS_SYS_UNJOINED));
        else if (domain && (joined == NetSetupDomainName || joined == NetSetupWorkgroupName))
            StringCchCopyW(group.Value, ARRAYSIZE(group.Value), domain);
        NetApiBufferFree(domain);
    }
}

void
SystemPage::Load()
{
    LOGFONTW lf = {};
    if (GetObjectW(Font, sizeof(lf), &lf))
    {
        lf.lfHeight = -Px(15);
        Section = CreateFontIndirectW(&lf);
    }
    Logo = (HICON)LoadImageW(shell32_hInstance, MAKEINTRESOURCEW(IDI_SHELL_ORBIT),
                             IMAGE_ICON, Px(64), Px(64), LR_DEFAULTCOLOR);
    StringCchPrintfW(Edition, ARRAYSIZE(Edition), L"ReactOS %u.%u.%u",
                     KERNEL_VERSION_MAJOR, KERNEL_VERSION_MINOR, KERNEL_VERSION_PATCH_LEVEL);
    StringCchPrintfW(Build, ARRAYSIZE(Build), Resource(IDS_SYS_BUILD), TEXT(KERNEL_VERSION_BUILD_STR));
    ReadHardware();
    ReadIdentity();
    for (Property &field : Fields)
    {
        if (field.Title && !field.Value[0])
            StringCchCopyW(field.Value, ARRAYSIZE(field.Value), Resource(IDS_SYS_UNAVAILABLE));
    }
    ShowPower = PageAllowed(PowerOptions);
    ShowNetwork = PageAllowed(NetworkCenter);
    Ready = true;
}

int
SystemPage::Rows(
    _In_ int First,
    _In_ int Last,
    _In_ int Y)
{
    int offset = min(165, Space / 3);
    bool compact = Space < 440;
    for (int i = First; i <= Last; ++i)
    {
        const Property &field = Fields[i];
        if (!field.Title)
            continue;
        int id = FirstRow + 2 * i;
        Label(id, Resource(field.Title), Left + 12, Y, compact ? Space - 12 : offset - 16);
        if (compact)
            Y += 20;
        int x = compact ? 24 : offset;
        Label(id + 1, field.Value, Left + x, Y, Space - x);
        Y += 23;
    }
    return Y;
}

int
SystemPage::Layout()
{
    if (!Ready)
        return 0;
    Add(Headline, WC_STATICW, Resource(IDS_SYS_HEADING), SS_CENTERIMAGE | SS_ENDELLIPSIS | SS_NOPREFIX,
        Left, 17, Space, 28);
    auto heading = [&](int id, UINT title, int y)
    {
        Add(id, WC_STATICW, Resource(title), SS_OWNERDRAW, Left, y, Space, 25);
    };

    heading(EditionHeading, IDS_SYS_EDITION, 52);
    bool emblem = Logo && Space >= 365;
    int width = Space - (emblem ? 105 : 12);
    Label(EditionName, Edition, Left + 12, 78, width);
    Label(BuildLabel, Build, Left + 12, 101, width);
    Link(GoLicense, Resource(IDS_SYS_LICENSE), Left + 12, 124, width);
    if (Logo)
    {
        HWND icon = Add(Emblem, WC_STATICW, L"", SS_OWNERDRAW, Left + Space - 80, 81, 64, 64);
        ShowWindow(icon, emblem ? SW_SHOWNOACTIVATE : SW_HIDE);
    }

    heading(HardwareHeading, IDS_PAGE_SYSTEM, 152);
    int y = Rows(Model, Architecture, 178) + 8;
    heading(NameHeading, IDS_SYS_COMPUTER, y);
    y = Rows(Computer, Membership, y + 26);
    Link(GoComputerName, Resource(IDS_SYS_CHANGE), Left + 12, y, 126);
    if (Space < 340)
        y += 24;
    int x = Space < 340 ? 12 : min(165, Space / 2);
    Link(GoCopySystem, Resource(IDS_SYS_COPY), Left + x, y, Space - x);
    y += 32;
    heading(ToolsHeading, IDS_SYS_TOOLS, y);
    y += 26;
    bool columns = Space >= 365;
    int stride = columns ? Space / 2 : Space;
    auto pair = [&](int id, UINT title, int second, UINT other)
    {
        Link(id, Resource(title), Left + 12, y, stride - 12);
        if (!columns)
            y += 24;
        Link(second, Resource(other), Left + 12 + (columns ? stride : 0), y, stride - 12);
        y += 24;
    };
    pair(GoPerformance, IDS_SYS_PERFORMANCE, GoEnvironment, IDS_SYS_ENVIRONMENT);
    pair(GoVirtualMemory, IDS_SYS_VIRTUAL, GoStartup, IDS_SYS_STARTUP);

    int top = 59;
    auto nav = [&](int id, UINT title)
    {
        HWND link = Link(id, Resource(title), Side ? 13 : Left + 12, Side ? top : y,
                         Side ? Side - 17 : Space - 12);
        if (Side)
        {
            SetPropW(link, L"PanelSide", (HANDLE)1);
            top += 27;
        }
        else
        {
            RemovePropW(link, L"PanelSide");
            y += 24;
        }
    };
    nav(GoDeviceManager, IDS_SYS_DEVICE);
    nav(GoSystemAdvanced, IDS_SYS_ADVANCED);
    top += 17;
    if (ShowPower)
        nav(GoPower, IDS_SYS_POWER);
    if (ShowNetwork)
        nav(GoNetwork, IDS_PAGE_NETCENTER);
    return y + 16;
}

void
SystemPage::Draw(
    _In_ const DRAWITEMSTRUCT &Draw)
{
    HDC dc = Draw.hDC;
    RECT area = Draw.rcItem;
    FillRect(dc, &area, GetSysColorBrush(COLOR_WINDOW));
    if (Draw.CtlID == Emblem)
    {
        DrawIconEx(dc, 0, 0, Logo, area.right, area.bottom, 0, NULL, DI_NORMAL);
        return;
    }

    WCHAR caption[128];
    int length = GetWindowTextW(Draw.hwndItem, caption, ARRAYSIZE(caption));
    int saved = SaveDC(dc);
    Text(dc, area, caption, Section ? Section : Font, RGB(19, 89, 148));
    SIZE size;
    if (GetTextExtentPoint32W(dc, caption, length, &size))
    {
        area.left += size.cx + Px(9);
        area.top = (area.top + area.bottom) / 2;
        area.bottom = area.top + 1;
        if (area.right > area.left)
            Fill(dc, area, Contrast ? GetSysColor(COLOR_WINDOWTEXT) : RGB(198, 215, 225));
    }
    RestoreDC(dc, saved);
}

bool
SystemPage::CopyInformation()
{
    WCHAR text[4096];
    StringCchPrintfW(text, ARRAYSIZE(text), L"%s\r\n%s\r\n", Edition, Build);
    for (const Property &field : Fields)
    {
        if (!field.Title)
            continue;
        if (FAILED(StringCchCatW(text, ARRAYSIZE(text), Resource(field.Title))) ||
            FAILED(StringCchCatW(text, ARRAYSIZE(text), L"\t")) ||
            FAILED(StringCchCatW(text, ARRAYSIZE(text), field.Value)) ||
            FAILED(StringCchCatW(text, ARRAYSIZE(text), L"\r\n")))
        {
            return false;
        }
    }
    SIZE_T bytes = (lstrlenW(text) + 1) * sizeof(*text);
    HGLOBAL block = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!block)
        return false;

    void *buffer = GlobalLock(block);
    if (buffer)
    {
        CopyMemory(buffer, text, bytes);
        GlobalUnlock(block);
        if (OpenClipboard(Window))
        {
            bool copied = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, block);
            CloseClipboard();
            if (copied)
                return true;
        }
    }
    GlobalFree(block);
    return false;
}

void
SystemPage::Select(
    _In_ int Id,
    _In_ int Code)
{
    PCWSTR page = NULL;
    switch (Id)
    {
        case GoCopySystem:
            if (!CopyInformation())
                Error(Resource(IDS_SYS_COPY_FAILED));
            return;
        case GoDeviceManager:
            if ((INT_PTR)ShellExecuteW(Window, L"open", L"devmgmt.exe", NULL, NULL, SW_SHOWNORMAL) <= 32)
                Error(Resource(IDS_SYS_FAILED));
            return;
        case GoNetwork:
            Go(NetworkCenter);
            return;
        case GoPower: Go(PowerOptions); return;
        case GoComputerName: page = L"ComputerName"; break;
        case GoSystemAdvanced: page = L"Advanced"; break;
        case GoEnvironment: page = L"EnvironmentVariables"; break;
        case GoPerformance: page = L"Performance"; break;
        case GoVirtualMemory: page = L"VirtualMemory"; break;
        case GoStartup: page = L"StartupAndRecovery"; break;
        case GoLicense: page = L"License"; break;
        default: return;
    }
    Item entry;
    if (FAILED(Resolve(SystemName, entry)) || !Allowed(entry, NULL) || FAILED(Launch(Window, entry, page, Browser)))
        Error(Resource(IDS_SYS_FAILED));
}
}

DesktopPage *
NewSystemPage()
{
    return new SystemPage();
}
}
