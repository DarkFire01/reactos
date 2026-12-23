#include <precomp.h>
#include "PanelCatalog.h"

namespace Panel
{
const WCHAR CenterName[] = L"Microsoft.NetworkAndSharingCenter";
const WCHAR ConnectionsName[] = L"Microsoft.NetworkConnections";
const WCHAR SystemName[] = L"Microsoft.System";
const WCHAR PowerName[] = L"Microsoft.PowerOptions";
const WCHAR AccountsName[] = L"Microsoft.UserAccounts";
static const WCHAR CenterId[] = L"{8E908FC9-BECC-40F6-915B-F4CA0E70D03D}";
static const WCHAR ConnectionsId[] = L"{7007ACC7-3202-11D1-AAD2-00805FC1270E}";
const CLSID FolderId = {0x26ee0668, 0xa00a, 0x44d7, {0x93, 0x71, 0xbe, 0xb0, 0x64, 0xc9, 0x86, 0x83}};
const WCHAR Root[] = L"::{26EE0668-A00A-44D7-9371-BEB064C98683}";
static const WCHAR Settings[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\ControlPanel";
static const WCHAR Policies[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\Explorer";
static const WCHAR Properties[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Control Panel\\Extended Properties\\";

const Category Categories[] =
{
    {5, IDS_CP_SYSTEM, IDI_SHELL_MY_COMPUTER},
    {3, IDS_CP_NETWORK, IDI_SHELL_NETWORK},
    {2, IDS_CP_DEVICES, IDI_SHELL_PRINTER},
    {8, IDS_CP_PROGRAMS, IDI_SHELL_ADD_REM_PROGRAMS},
    {9, IDS_CP_ACCOUNTS, IDI_SHELL_USER_ACCOUNTS},
    {1, IDS_CP_APPEARANCE, IDI_SHELL_DISPLAY},
    {6, IDS_CP_REGION, IDI_SHELL_INTERNET_DATE},
    {7, IDS_CP_ACCESS, IDI_SHELL_ACCESSIBILITY}
};

struct Applet
{
    PCWSTR File;
    PCWSTR Name;
    PCWSTR Id;
    PCWSTR Categories;
};

static const Applet Applets[] =
{
    {L"desk.cpl", L"Microsoft.Display", L"{C555438B-3C23-4769-A71F-B6D3D9B6053A}", L"1,2"},
    {L"desk.cpl", L"Microsoft.Personalization", L"{ED834ED6-4B5A-4bfe-8F11-A626DCB6A921}", L"1"},
    {L"main.cpl", L"Microsoft.Mouse", L"{6C8EEC18-8D75-41B2-A177-8831D59D2D50}", L"2"},
    {L"main.cpl", L"Microsoft.Keyboard", L"{725BE8F7-668E-4C7B-8F90-46BDB0936430}", L"2,6"},
    {L"sysdm.cpl", SystemName, L"{BB06C0E4-D293-4F75-8A90-CB05B6477EEE}", L"5"},
    {L"access.cpl", L"Microsoft.EaseOfAccessCenter", L"{D555645E-D4F8-4c29-A827-D93C859C4F2A}", L"7"},
    {L"appwiz.cpl", L"Microsoft.ProgramsAndFeatures", L"{7b81be6a-ce2b-4676-a29e-eb907a5126c5}", L"8"},
    {L"defaultprograms.cpl", L"Microsoft.DefaultPrograms", L"{17cd9488-1228-4b2f-88ce-4298e93e0966}", L"8"},
    {L"inetcpl.cpl", L"Microsoft.InternetOptions", L"{A3DD4F92-658A-410F-84FD-6FBBBEF2FFFE}", L"3"},
    {L"intl.cpl", L"Microsoft.RegionAndLanguage", L"{62D8ED13-C9D0-4CE8-A914-47DD628FB1B0}", L"6"},
    {L"mmsys.cpl", L"Microsoft.Sound", L"{F2DDFC82-8F12-4CDD-B7DC-D4FE1425AA4D}", L"2"},
    {L"powercfg.cpl", PowerName, L"{025A5937-A6BE-4686-A844-36FE4BEC8B6D}", L"5,2"},
    {L"telephon.cpl", L"Microsoft.PhoneAndModem", L"{40419485-C444-4567-851A-2DD7BFA1684D}", L"2"},
    {L"timedate.cpl", L"Microsoft.DateAndTime", L"{E2E7934B-DCE5-43C4-9576-7FE4F75E7480}", L"6"},
    {L"usrmgr.cpl", AccountsName, L"{60632754-C523-4B62-B45C-4172DA012619}", L"9"},
    {L"hdwwiz.cpl", L"", L"", L"2"},
    {L"bthprops.cpl", L"", L"", L"2"},
    {L"dwmcpl.cpl", L"", L"", L"1"},
    {L"joy.cpl", L"", L"", L"2"},
    {L"openglcfg.cpl", L"", L"", L"1,2"},
    {L"wined3dcfg.cpl", L"", L"", L"1,2"},
    {L"odbccp32i.cpl", L"", L"", L"5"},
};

int
Normalize(
    _In_ int Id)
{
    switch (Id)
    {
        case 4: return 2;
        case 10: return 5;
        case 11: return All;
        default: return Id >= 0 && Id <= 9 ? Id : Legacy;
    }
}

UINT
Title(
    _In_ int Id)
{
    if (IsPage(Id))
    {
        static const UINT names[] =
        {
            IDS_CP_PERSONAL, IDS_PAGE_BACKGROUND, IDS_PAGE_COLOR, IDS_PAGE_RESOLUTION,
            IDS_PAGE_NETCENTER, IDS_PAGE_CONNECTIONS, IDS_PAGE_NETSETUP, IDS_PAGE_DIAGNOSE,
            IDS_PAGE_SYSTEM, IDS_SYS_POWER, IDS_PWR_EDIT, IDS_PWR_BUTTONS, IDS_PWR_CREATE,
            IDS_ACCT_HOME, IDS_ACCT_MANAGE, IDS_ACCT_PICTURE, IDS_ACCT_NAME, IDS_ACCT_PASSWORD
        };
        C_ASSERT(ARRAYSIZE(names) == PageEnd - Personalize);
        return names[Id - Personalize];
    }
    for (const auto &group : Categories)
    {
        if (group.Id == Id)
            return group.Title;
    }
    return Id == All ? IDS_CP_ALL : IDS_CONTROLPANEL;
}

static bool
ReadFlag(
    _In_ HKEY RootKey,
    _In_z_ PCWSTR Path,
    _In_z_ PCWSTR Name,
    _Out_ BOOL &Value)
{
    DWORD size = sizeof(Value);
    return RegGetValueW(RootKey, Path, Name, RRF_RT_REG_DWORD, NULL, &Value, &size) == ERROR_SUCCESS;
}

static bool
FixedView(
    _Out_ BOOL &Classic)
{
    Classic = TRUE;
    if (GetSystemMetrics(SM_CLEANBOOT))
        return true;
    return ReadFlag(HKEY_LOCAL_MACHINE, Policies, L"ForceClassicControlPanel", Classic) ||
           ReadFlag(HKEY_CURRENT_USER, Policies, L"ForceClassicControlPanel", Classic);
}

int
Preferred()
{
    BOOL classic;
    if (FixedView(classic) || ReadFlag(HKEY_CURRENT_USER, Settings, L"StartupPage", classic))
        return classic ? All : Home;
    return Home;
}

bool
SmallIcons()
{
    BOOL compact;
    return ReadFlag(HKEY_CURRENT_USER, Settings, L"AllItemsIconView", compact) && compact;
}

void
SaveView(
    _In_ int Id,
    _In_ bool Small)
{
    BOOL classic;
    if (!FixedView(classic))
    {
        DWORD value = Id == All;
        SHSetValueW(HKEY_CURRENT_USER, Settings, L"StartupPage", REG_DWORD, &value, sizeof(value));
    }
    if (Id == All)
    {
        DWORD value = Small;
        SHSetValueW(HKEY_CURRENT_USER, Settings, L"AllItemsIconView", REG_DWORD, &value, sizeof(value));
    }
}

static bool
Listed(
    _In_z_ PCWSTR List,
    _In_ const Item &Entry,
    _In_opt_z_ PCWSTR Label)
{
    WCHAR key[MAX_PATH];
    StringCchPrintfW(key, ARRAYSIZE(key), L"%s\\%s", Policies, List);
    const HKEY roots[] = {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE};
    for (HKEY root : roots)
    {
        CRegKey values;
        if (values.Open(root, key, KEY_QUERY_VALUE) != ERROR_SUCCESS)
            continue;
        for (DWORD i = 0; ; ++i)
        {
            WCHAR name[MAX_PATH], data[MAX_PATH];
            DWORD length = ARRAYSIZE(name), bytes = sizeof(data), type;
            LONG error = RegEnumValueW(values, i, name, &length, NULL, &type, (BYTE *)data, &bytes);
            if (error == ERROR_MORE_DATA)
                continue;
            if (error)
                break;
            data[ARRAYSIZE(data) - 1] = 0;
            if (type == REG_SZ && bytes >= sizeof(WCHAR) && data[0] &&
                (!lstrcmpiW(data, Entry.Name) || !lstrcmpiW(data, PathFindFileNameW(Entry.File)) ||
                 (Label && !lstrcmpiW(data, Label))))
                return true;
        }
    }
    return false;
}

bool
Allowed(
    _In_ const Item &Entry,
    _In_opt_z_ PCWSTR Label)
{
    return !SHRestricted(REST_NOCONTROLPANEL) &&
           (!SHRestricted(REST_RESTRICTCPL) || Listed(L"RestrictCpl", Entry, Label)) &&
           (!SHRestricted(REST_DISALLOWCPL) || !Listed(L"DisallowCpl", Entry, Label));
}

static void
SetGroups(
    _Inout_ Item &Entry,
    _In_z_ PCWSTR List)
{
    Entry.Groups = 0;
    Entry.Primary = All;
    while (*List)
    {
        PWSTR end;
        LONG number = wcstol(List, &end, 10);
        while (*end == L' ')
            ++end;
        if (end != List && (!*end || *end == L','))
        {
            int id = Normalize(number);
            if (id > 0)
            {
                if (!Entry.Groups)
                    Entry.Primary = id;
                Entry.Groups |= 1u << id;
            }
        }
        List = wcschr(List, L',');
        if (!List)
            break;
        ++List;
    }
}

static bool
Property(
    _In_ HKEY RootKey,
    _In_z_ PCWSTR Key,
    _In_z_ PCWSTR Name,
    _Out_writes_(MAX_PATH) PWSTR Value)
{
    DWORD size = MAX_PATH * sizeof(WCHAR);
    return RegGetValueW(RootKey, Key, Name, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ,
                        NULL, Value, &size) == ERROR_SUCCESS;
}

static void
ReadClass(
    _Inout_ Item &Entry)
{
    WCHAR path[64], groups[MAX_PATH];
    StringCchPrintfW(path, ARRAYSIZE(path), L"CLSID\\%s", Entry.ClassId);
    Property(HKEY_CLASSES_ROOT, path, L"System.ApplicationName", Entry.Name);
    Property(HKEY_CLASSES_ROOT, path, L"System.Software.TasksFileUrl", Entry.TaskSource);
    if (Property(HKEY_CLASSES_ROOT, path, L"System.ControlPanel.Category", groups))
        SetGroups(Entry, groups);
    else
    {
        DWORD id, size = sizeof(id);
        if (!RegGetValueW(HKEY_CLASSES_ROOT, path, L"{305CA226-D286-468e-B848-2B2E8E697B74} 2",
                          RRF_RT_REG_DWORD, NULL, &id, &size) && Normalize(id) > 0)
        {
            Entry.Primary = Normalize(id);
            Entry.Groups = 1u << Entry.Primary;
        }
        else if (!lstrcmpiW(Entry.ClassId, ConnectionsId))
            SetGroups(Entry, L"3");
        else if (!lstrcmpiW(Entry.ClassId, L"{D20EA4E1-3957-11D2-A40B-0C5020524152}"))
            SetGroups(Entry, L"1");
    }
    if (!Entry.Name[0] && !lstrcmpiW(Entry.ClassId, ConnectionsId))
        StringCchCopyW(Entry.Name, ARRAYSIZE(Entry.Name), ConnectionsName);
}

static bool
Extended(
    _In_z_ PCWSTR PropertyName,
    _In_z_ PCWSTR File,
    _Out_writes_(MAX_PATH) PWSTR Value)
{
    WCHAR path[MAX_PATH], alternate[MAX_PATH];
    StringCchPrintfW(path, ARRAYSIZE(path), L"%s%s", Properties, PropertyName);
    bool expanded = !!PathUnExpandEnvStringsW(File, alternate, ARRAYSIZE(alternate));
    const HKEY roots[] = {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE};
    for (HKEY root : roots)
    {
        const PCWSTR names[] = {File, expanded ? alternate : NULL};
        for (PCWSTR name : names)
        {
            if (!name)
                continue;
            if (Property(root, path, name, Value))
                return true;
            DWORD group, bytes = sizeof(group);
            if (!RegGetValueW(root, path, name, RRF_RT_REG_DWORD, NULL, &group, &bytes))
            {
                StringCchPrintfW(Value, MAX_PATH, L"%u", group);
                return true;
            }
        }
    }
    return false;
}

static void
ReadProperties(
    _Inout_ Item &Entry)
{
    WCHAR value[MAX_PATH];
    if (Extended(L"System.ApplicationName", Entry.File, value))
        StringCchCopyW(Entry.Name, ARRAYSIZE(Entry.Name), value);
    Extended(L"System.Software.TasksFileUrl", Entry.File, Entry.TaskSource);
    if (Extended(L"System.ControlPanel.Category", Entry.File, value) ||
        Extended(L"{305CA226-D286-468e-B848-2B2E8E697B74} 2", Entry.File, value))
        SetGroups(Entry, value);
    if (Extended(L"System.Software.AppId", Entry.File, value))
    {
        GUID id;
        if (value[0] == L'{' && SUCCEEDED(IIDFromString(value, &id)))
            StringFromGUID2(id, Entry.ClassId, ARRAYSIZE(Entry.ClassId));
    }
}

static void
Identify(
    _Inout_ Item &Entry,
    _In_ const Applet &App)
{
    StringCchCopyW(Entry.Name, ARRAYSIZE(Entry.Name), App.Name);
    StringCchCopyW(Entry.ClassId, ARRAYSIZE(Entry.ClassId), App.Id);
    Entry.Index = !lstrcmpiW(App.Name, L"Microsoft.Keyboard");
    SetGroups(Entry, App.Categories);
}

void
Describe(
    _In_ PCUITEMID_CHILD Child,
    _Out_ Item &Entry)
{
    ZeroMemory(&Entry, sizeof(Entry));
    const PIDLCPanelStruct *data = PanelApplet(Child);
    if (!data)
    {
        const GUID *id = PanelClass(Child);
        if (id && StringFromGUID2(*id, Entry.ClassId, ARRAYSIZE(Entry.ClassId)))
            ReadClass(Entry);
        return;
    }

    StringCchCopyW(Entry.File, ARRAYSIZE(Entry.File), data->szName);
    WCHAR directory[MAX_PATH], path[MAX_PATH];
    GetSystemDirectoryW(directory, ARRAYSIZE(directory));
    for (const auto &app : Applets)
    {
        if (PathCombineW(path, directory, app.File) && !lstrcmpiW(path, Entry.File) &&
            (lstrcmpiW(app.File, L"main.cpl") || (data->appletIndex == 1) == !lstrcmpiW(app.Name, L"Microsoft.Keyboard")))
        {
            Identify(Entry, app);
            break;
        }
    }

    Entry.Index = data->appletIndex;
    ReadProperties(Entry);
}

static bool
FindClass(
    _In_ HKEY RootKey,
    _In_z_ PCWSTR Folder,
    _In_z_ PCWSTR Name,
    _Out_ Item &Entry)
{
    WCHAR path[MAX_PATH], id[64];
    StringCchPrintfW(path, ARRAYSIZE(path), L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\%s\\NameSpace", Folder);
    CRegKey space;
    if (space.Open(RootKey, path, KEY_ENUMERATE_SUB_KEYS))
        return false;
    for (DWORD i = 0; ; ++i)
    {
        LONG status = RegEnumKeyW(space, i, id, ARRAYSIZE(id));
        if (status == ERROR_MORE_DATA)
            continue;
        if (status)
            break;
        GUID guid;
        if (id[0] != L'{' || FAILED(IIDFromString(id, &guid)))
            continue;
        Item candidate = {};
        StringFromGUID2(guid, candidate.ClassId, ARRAYSIZE(candidate.ClassId));
        ReadClass(candidate);
        if (!lstrcmpiW(Name, candidate.Name))
        {
            Entry = candidate;
            return true;
        }
    }
    return false;
}

HRESULT
Resolve(
    _In_z_ PCWSTR Name,
    _Out_ Item &Entry)
{
    ZeroMemory(&Entry, sizeof(Entry));
    if (!*Name)
        return E_INVALIDARG;
    bool connections = !lstrcmpiW(Name, ConnectionsName) || !lstrcmpiW(Name, ConnectionsId);
    if (connections || !lstrcmpiW(Name, CenterName) || !lstrcmpiW(Name, CenterId))
    {
        StringCchCopyW(Entry.Name, ARRAYSIZE(Entry.Name), connections ? ConnectionsName : CenterName);
        StringCchCopyW(Entry.ClassId, ARRAYSIZE(Entry.ClassId), connections ? ConnectionsId : CenterId);
        SetGroups(Entry, L"3");
        return S_OK;
    }
    const HKEY roots[] = {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE};
    for (HKEY root : roots)
    {
        if (FindClass(root, L"ControlPanel", Name, Entry) ||
            FindClass(root, L"ControlPanelWOW64", Name, Entry))
            return S_OK;
    }
    WCHAR directory[MAX_PATH];
    GetSystemDirectoryW(directory, ARRAYSIZE(directory));
    for (const auto &app : Applets)
    {
        if (!lstrcmpiW(Name, app.Name) || (app.Id[0] && !lstrcmpiW(Name, app.Id)))
        {
            if (!PathCombineW(Entry.File, directory, app.File) || !PathFileExistsW(Entry.File))
                break;
            Identify(Entry, app);
            return S_OK;
        }
    }

    WCHAR key[MAX_PATH];
    StringCchPrintfW(key, ARRAYSIZE(key), L"%sSystem.ApplicationName", Properties);
    for (HKEY root : roots)
    {
        CRegKey values;
        if (values.Open(root, key, KEY_QUERY_VALUE))
            continue;
        for (DWORD i = 0; ; ++i)
        {
            WCHAR file[MAX_PATH], value[MAX_PATH];
            DWORD length = ARRAYSIZE(file);
            LONG error = RegEnumValueW(values, i, file, &length, NULL, NULL, NULL, NULL);
            if (error == ERROR_MORE_DATA)
                continue;
            if (error)
                break;
            if (!Property(root, key, file, value) || lstrcmpiW(value, Name))
                continue;
            DWORD count = ExpandEnvironmentStringsW(file, Entry.File, ARRAYSIZE(Entry.File));
            if (!count || count > ARRAYSIZE(Entry.File) || PathIsRelativeW(Entry.File) || !PathFileExistsW(Entry.File))
                continue;
            StringCchCopyW(Entry.Name, ARRAYSIZE(Entry.Name), Name);
            ReadProperties(Entry);
            return S_OK;
        }
    }
    return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
}

bool
IsPage(
    _In_ int Id)
{
    return Id >= Personalize && Id < PageEnd;
}

PCWSTR
PagePath(
    _In_ int Id)
{
    switch (Id)
    {
        case Personalize: return L"1\\::{ED834ED6-4B5A-4BFE-8F11-A626DCB6A921}";
        case Wallpaper: return L"1\\::{ED834ED6-4B5A-4BFE-8F11-A626DCB6A921}\\pageWallpaper";
        case WindowColor: return L"1\\::{ED834ED6-4B5A-4BFE-8F11-A626DCB6A921}\\pageColorization";
        case Resolution: return L"1\\::{C555438B-3C23-4769-A71F-B6D3D9B6053A}";
        case NetworkCenter: return L"3\\::{8E908FC9-BECC-40F6-915B-F4CA0E70D03D}";
        case Connections: return L"3\\::{7007ACC7-3202-11D1-AAD2-00805FC1270E}";
        case NetworkSetup: return L"3\\::{8E908FC9-BECC-40F6-915B-F4CA0E70D03D}\\SetUp";
        case NetworkDiagnostics: return L"3\\::{8E908FC9-BECC-40F6-915B-F4CA0E70D03D}\\Diagnose";
        case SystemInfo: return L"5\\::{BB06C0E4-D293-4F75-8A90-CB05B6477EEE}";
        case PowerOptions: return L"5\\::{025A5937-A6BE-4686-A844-36FE4BEC8B6D}";
        case PowerPlan: return L"5\\::{025A5937-A6BE-4686-A844-36FE4BEC8B6D}\\pagePlanSettings";
        case PowerButtons: return L"5\\::{025A5937-A6BE-4686-A844-36FE4BEC8B6D}\\pageGlobalSettings";
        case PowerCreate: return L"5\\::{025A5937-A6BE-4686-A844-36FE4BEC8B6D}\\CreatePlan";
        case AccountsHome: return L"9\\::{60632754-C523-4B62-B45C-4172DA012619}";
        case AccountList: return L"9\\::{60632754-C523-4B62-B45C-4172DA012619}\\ManageAccounts";
        case AccountPicture: return L"9\\::{60632754-C523-4B62-B45C-4172DA012619}\\ChangePicture";
        case AccountName: return L"9\\::{60632754-C523-4B62-B45C-4172DA012619}\\ChangeName";
        case AccountPassword: return L"9\\::{60632754-C523-4B62-B45C-4172DA012619}\\ChangePassword";
        default: return L"";
    }
}

bool
PageAllowed(
    _In_ int Id)
{
    if (!IsPage(Id) || SHRestricted(REST_NOCONTROLPANEL))
        return false;
    Item entry;
    if (Id == SystemInfo)
        return !SHRestricted(REST_MYCOMPNOPROP) && SUCCEEDED(Resolve(SystemName, entry)) && Allowed(entry, NULL);
    if (Id >= AccountsHome && Id < PageEnd)
        return SUCCEEDED(Resolve(AccountsName, entry)) && Allowed(entry, NULL);
    if (Id >= PowerOptions && Id <= PowerCreate)
        return SUCCEEDED(Resolve(PowerName, entry)) && Allowed(entry, NULL);
    if (Id >= NetworkCenter && Id <= NetworkDiagnostics)
        return SUCCEEDED(Resolve(Id == Connections ? ConnectionsName : CenterName, entry)) &&
               Allowed(entry, NULL);
    if (SHRestricted(REST_NODISPLAYCPL))
        return false;
    if (Id == Resolution && SHRestricted(REST_NODISPSETTINGSPG))
        return false;
    if (Id == Wallpaper && (SHRestricted(REST_NOCHANGINGWALLPAPER) || SHRestricted(REST_NODISPBACKGROUND)))
        return false;
    if (Id == WindowColor && SHRestricted(REST_NODISPLAYAPPEARANCEPAGE))
        return false;
    return SUCCEEDED(Resolve(Id == Resolution ? L"Microsoft.Display" : L"Microsoft.Personalization", entry)) &&
           Allowed(entry, NULL);
}

HRESULT
Navigate(
    _In_opt_ HWND Owner,
    _In_opt_ IShellBrowser *Browser,
    _In_ int Id,
    _In_opt_ const GUID *Scheme)
{
    if (SHRestricted(REST_NOCONTROLPANEL) || (IsPage(Id) && !PageAllowed(Id)))
        return E_ACCESSDENIED;
    WCHAR path[MAX_PATH];
    if (IsPage(Id))
        StringCchPrintfW(path, ARRAYSIZE(path), L"%s\\%s", Root, PagePath(Id));
    else if (Id == Home)
        StringCchCopyW(path, ARRAYSIZE(path), Root);
    else
        StringCchPrintfW(path, ARRAYSIZE(path), L"%s\\%d", Root, Id);
    if (Id == PowerPlan && Scheme && !IsEqualGUID(*Scheme, GUID_NULL))
    {
        WCHAR guid[39];
        if (!StringFromGUID2(*Scheme, guid, ARRAYSIZE(guid)) ||
            FAILED(StringCchCatW(path, ARRAYSIZE(path), L"\\")) ||
            FAILED(StringCchCatW(path, ARRAYSIZE(path), guid)))
            return E_INVALIDARG;
    }
    if (Browser)
    {
        CComHeapPtr<ITEMIDLIST> next;
        HRESULT hr = SHParseDisplayName(path, NULL, &next, 0, NULL);
        if (FAILED(hr))
            return hr;
        return Browser->BrowseObject(next, SBSP_ABSOLUTE | SBSP_SAMEBROWSER);
    }
    WCHAR args[MAX_PATH];
    StringCchPrintfW(args, ARRAYSIZE(args), L"/n,%s", path);
    PCWSTR host = GetShellWindow() ? L"explorer.exe" : L"filebrowser.exe";
    return (INT_PTR)ShellExecuteW(Owner, L"open", host, args, NULL, SW_SHOWNORMAL) > 32 ? S_OK : E_FAIL;
}

HRESULT
Launch(
    _In_opt_ HWND Owner,
    _In_ const Item &Entry,
    _In_opt_z_ PCWSTR Page,
    _In_opt_ IShellBrowser *Browser)
{
    WCHAR args[3 * MAX_PATH], cls[64];
    SHELLEXECUTEINFOW exec = {sizeof(exec)};
    exec.fMask = SEE_MASK_FLAG_DDEWAIT;
    exec.hwnd = Owner;
    exec.nShow = SW_SHOWNORMAL;
    if (!Page)
        Page = L"";
    if (wcspbrk(Page, L"\"\r\n") || lstrlenW(Page) >= MAX_PATH)
        return E_INVALIDARG;
    if (!lstrcmpiW(Entry.ClassId, ConnectionsId))
        return *Page ? E_INVALIDARG : Navigate(Owner, Browser, Connections);
    if (!lstrcmpiW(Entry.ClassId, CenterId))
    {
        if (!*Page)
            return Navigate(Owner, Browser, NetworkCenter);
        if (!lstrcmpiW(Page, L"SetUp"))
            return Navigate(Owner, Browser, NetworkSetup);
        if (!lstrcmpiW(Page, L"Diagnose"))
            return Navigate(Owner, Browser, NetworkDiagnostics);
        return E_INVALIDARG;
    }
    if (Entry.File[0])
    {
        if (!lstrcmpiW(Entry.Name, AccountsName))
        {
            if (!*Page)
                return Navigate(Owner, Browser, AccountsHome);
            if (!lstrcmpiW(Page, L"ManageAccounts"))
                return Navigate(Owner, Browser, AccountList);
            if (!lstrcmpiW(Page, L"ChangePicture"))
                return Navigate(Owner, Browser, AccountPicture);
            if (!lstrcmpiW(Page, L"ChangeName"))
                return Navigate(Owner, Browser, AccountName);
            if (!lstrcmpiW(Page, L"ChangePassword"))
                return Navigate(Owner, Browser, AccountPassword);
            return E_INVALIDARG;
        }
        if (!lstrcmpiW(Entry.Name, PowerName))
        {
            if (!*Page)
                return Navigate(Owner, Browser, PowerOptions);
            if (!lstrcmpiW(Page, L"pagePlanSettings"))
                return Navigate(Owner, Browser, PowerPlan);
            if (!lstrcmpiW(Page, L"pageGlobalSettings"))
                return Navigate(Owner, Browser, PowerButtons);
            if (!lstrcmpiW(Page, L"CreatePlan"))
                return Navigate(Owner, Browser, PowerCreate);
            return E_INVALIDARG;
        }
        if (!lstrcmpiW(Entry.Name, SystemName))
        {
            if (SHRestricted(REST_MYCOMPNOPROP))
                return E_ACCESSDENIED;
            if (!*Page)
                return Navigate(Owner, Browser, SystemInfo);
        }
        else if (!lstrcmpiW(Entry.Name, L"Microsoft.Display"))
        {
            if (!*Page || !lstrcmpiW(Page, L"Settings"))
                return Navigate(Owner, Browser, Resolution);
            else if (!lstrcmpiW(Page, L"DesktopBackground"))
                return Navigate(Owner, Browser, Wallpaper);
            else
                return E_INVALIDARG;
        }
        else if (!lstrcmpiW(Entry.Name, L"Microsoft.Personalization"))
        {
            if (!*Page)
                return Navigate(Owner, Browser, Personalize);
            else if (!lstrcmpiW(Page, L"pageWallpaper"))
                return Navigate(Owner, Browser, Wallpaper);
            else if (!lstrcmpiW(Page, L"pageColorization"))
                return Navigate(Owner, Browser, WindowColor);
            else if (lstrcmpW(Page, L"1"))
                return E_INVALIDARG;
            else if (SHRestricted(REST_NODISPSCREENSAVEPG))
                return E_ACCESSDENIED;
        }
        if (FAILED(StringCchPrintfW(args, ARRAYSIZE(args), L"shell32.dll,Control_RunDLL \"%s\",@%u%s%s",
                                    Entry.File, Entry.Index, *Page ? L"," : L"", Page)))
            return E_INVALIDARG;
        exec.lpFile = L"rundll32.exe";
        exec.lpParameters = args;
    }
    else
    {
        StringCchPrintfW(cls, ARRAYSIZE(cls), L"CLSID\\%s", Entry.ClassId);
        StringCchPrintfW(args, ARRAYSIZE(args), L"%s\\%d\\::%s%s%s", Root, Entry.Primary,
                         Entry.ClassId, *Page ? L"\\" : L"", Page);
        exec.fMask |= SEE_MASK_CLASSNAME;
        exec.lpClass = cls;
        exec.lpFile = args;
    }
    if (ShellExecuteExW(&exec))
        return S_OK;
    DWORD error = GetLastError();
    return error ? HRESULT_FROM_WIN32(error) : E_FAIL;
}
}
