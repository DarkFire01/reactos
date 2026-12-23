#include <precomp.h>
#include "PanelCatalog.h"
#include "ViewTextFilter.h"

namespace Panel
{
struct Task
{
    int Group;
    UINT Text;
    PCWSTR Target;
    PCWSTR Page;
    PCWSTR Keywords;
    bool Featured;
};

static const Task Tasks[] =
{
    {5, IDS_CP_INFO, SystemName, NULL, L"computer RAM memory processor version build architecture", true},
    {5, IDS_SYS_RENAME, SystemName, L"ComputerName", L"rename domain workgroup", false},
    {5, IDS_SYS_ADVANCED, SystemName, L"Advanced", L"advanced performance startup recovery profiles", false},
    {5, IDS_SYS_ENVIRONMENT, SystemName, L"EnvironmentVariables", L"path environment variables", false},
    {5, IDS_SYS_PERFORMANCE, SystemName, L"Performance", L"visual effects processor scheduling", false},
    {5, IDS_SYS_VIRTUAL, SystemName, L"VirtualMemory", L"paging file pagefile swap", false},
    {5, IDS_SYS_STARTUP, SystemName, L"StartupAndRecovery", L"boot crash dump debugging", false},
    {5, IDS_CP_POWER, PowerName, NULL, L"energy battery sleep power plans", true},
    {5, IDS_PWR_CHANGE, PowerName, L"pagePlanSettings", L"sleep display monitor timeout disk", false},
    {5, IDS_PWR_ACTIONS, PowerName, L"pageGlobalSettings", L"buttons lid shut down power", false},
    {5, IDS_PWR_CREATE, PowerName, L"CreatePlan", L"new power plan", false},
    {3, IDS_CP_NETSTATUS, CenterName, NULL, L"network sharing status internet access wireless Wi-Fi", true},
    {3, IDS_PAGE_NETSETUP, CenterName, L"SetUp", L"connect wireless Wi-Fi Ethernet", false},
    {3, IDS_CP_DIAGNOSE, CenterName, L"Diagnose", L"troubleshoot network connection repair", false},
    {3, IDS_CP_CONNECT, ConnectionsName, NULL, L"adapter ethernet TCP/IP IPv4 DNS properties", false},
    {3, IDS_CP_INTERNET, L"Microsoft.InternetOptions", NULL, L"browser proxy", true},
    {2, IDS_CP_AUDIO, L"Microsoft.Sound", NULL, L"volume speaker microphone playback", true},
    {2, IDS_CP_MOUSE, L"Microsoft.Mouse", NULL, L"buttons pointers cursor", true},
    {2, IDS_CP_KEYBOARD, L"Microsoft.Keyboard", NULL, L"repeat typing", false},
    {8, IDS_CP_PROGRAM, L"Microsoft.ProgramsAndFeatures", NULL, L"software remove application", true},
    {9, IDS_CP_USERS, AccountsName, NULL, L"sign in profile", true},
    {9, IDS_ACCT_OTHERS, AccountsName, L"ManageAccounts", L"users groups create account", true},
    {9, IDS_ACCT_PICTURE, AccountsName, L"ChangePicture", L"photo avatar", false},
    {9, IDS_ACCT_NAME, AccountsName, L"ChangeName", L"display name", false},
    {9, IDS_ACCT_PASSWORD, AccountsName, L"ChangePassword", L"password", false},
    {1, IDS_CP_WALLPAPER, L"Microsoft.Personalization", L"pageWallpaper", L"wallpaper picture", true},
    {1, IDS_CP_COLOR, L"Microsoft.Personalization", L"pageColorization", L"appearance theme colors", true},
    {1, IDS_CP_RESOLUTION, L"Microsoft.Display", L"Settings", L"display monitor pixels", true},
    {1, IDS_CP_SCREEN, L"Microsoft.Personalization", L"1", L"screensaver", false},
    {6, IDS_CP_TIME, L"Microsoft.DateAndTime", NULL, L"clock time zone", true},
    {6, IDS_CP_LANG, L"Microsoft.RegionAndLanguage", NULL, L"language format currency", true},
    {7, IDS_CP_EASE, L"Microsoft.EaseOfAccessCenter", NULL, L"sticky keys high contrast", true}
};

struct Entry
{
    Entry *Next;
    Entry *NextVisible;
    UINT Rank;
    TaskLink *Extensions;
    Item App;
    LPITEMIDLIST Child;
    WCHAR Label[MAX_PATH];
    WCHAR Comment[MAX_PATH];
    HICON Icon;
};

enum Role { Picture, GroupLink, ItemLink, ActionLink, ViewChoice, Navigation };

struct Link
{
    Link *Next;
    HWND Button;
    Role Kind;
    int Destination;
    Entry *Source;
    const Task *Action;
    const TaskLink *Extension;
    HICON Image;
    RECT Area;
    bool Hot;
};

class CPanelView :
    public CComObjectRootEx<CComMultiThreadModelNoCS>,
    public IShellView,
    public IViewTextFilter
{
    CComPtr<IShellBrowser> m_Browser;
    CComPtr<IShellFolder2> m_Folder;
    HWND m_Window;
    HWND m_Page;
    Entry *m_Items;
    Link *m_Links;
    HFONT m_Font, m_Heading, m_Underline, m_Title;
    int m_Group, m_Dpi, m_Header, m_Side, m_Scroll, m_Limit;
    GUID m_Scheme;
    bool m_Compact, m_Layout, m_Contrast;
    WCHAR m_Query[MAX_PATH];
    WCHAR m_Caption[128];
    WCHAR m_Choice[80];

    int Px(_In_ int Value) const { return MulDiv(Value, m_Dpi, 96); }
    void ClearLinks();
    void ClearItems();
    void Insert(_In_ LPITEMIDLIST Child, _In_ LPCITEMIDLIST RootPidl);
    void Layout();
    void Draw(_In_ const DRAWITEMSTRUCT &Draw);
    void Paint();
    void Activate(_In_ const Link &Target);
    void Browse(_In_ int Group);
    void Scroll(_In_ int Offset);
    bool Matches(_In_ const Entry &Source, _In_opt_ const Task *Action, _In_opt_ const TaskLink *Extra = NULL);
    void Add(_In_ Role Kind, _In_z_ PCWSTR Label, _In_ int X, _In_ int Y,
             _In_ int Width, _In_ int Height, _In_ int Group, _In_opt_ Entry *Source = NULL,
             _In_opt_ const Task *Action = NULL, _In_opt_ HICON Image = NULL, _In_opt_ const TaskLink *Extra = NULL);
    static LRESULT CALLBACK WindowProc(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK LinkProc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);

public:
    CPanelView() : m_Window(NULL), m_Page(NULL), m_Items(NULL), m_Links(NULL), m_Font(NULL), m_Heading(NULL),
        m_Underline(NULL), m_Title(NULL), m_Group(Home), m_Dpi(96), m_Header(0), m_Side(0),
        m_Scroll(0), m_Limit(0), m_Compact(false), m_Layout(false), m_Contrast(false)
    {
        m_Query[0] = m_Caption[0] = 0;
    }

    ~CPanelView()
    {
        ClearItems();
        DeleteObject(m_Font);
        DeleteObject(m_Heading);
        DeleteObject(m_Underline);
        DeleteObject(m_Title);
    }

    HRESULT Initialize(_In_ const PageTarget &Target)
    {
        m_Group = Target.Id;
        m_Scheme = Target.Scheme;
        m_Compact = SmallIcons();
        return S_OK;
    }

    STDMETHOD(GetWindow)(_Out_ HWND *Result) override;
    STDMETHOD(ContextSensitiveHelp)(_In_ BOOL) override { return E_NOTIMPL; }
    STDMETHOD(TranslateAccelerator)(_In_ MSG *Message) override;
    STDMETHOD(EnableModeless)(_In_ BOOL) override { return S_OK; }
    STDMETHOD(UIActivate)(_In_ UINT State) override;
    STDMETHOD(Refresh)() override;
    STDMETHOD(CreateViewWindow)(_In_opt_ IShellView *, _In_ LPCFOLDERSETTINGS,
        _In_ IShellBrowser *Browser, _In_ RECT *Bounds, _Out_ HWND *Result) override;
    STDMETHOD(DestroyViewWindow)() override;
    STDMETHOD(GetCurrentInfo)(_Out_ LPFOLDERSETTINGS Settings) override;
    STDMETHOD(AddPropertySheetPages)(_In_ DWORD, _In_ LPFNSVADDPROPSHEETPAGE, _In_ LPARAM) override { return E_NOTIMPL; }
    STDMETHOD(SaveViewState)() override { return S_OK; }
    STDMETHOD(SelectItem)(_In_opt_ PCUITEMID_CHILD, _In_ SVSIF) override { return E_NOTIMPL; }
    STDMETHOD(GetItemObject)(_In_ UINT, _In_ REFIID, _COM_Outptr_ void **Result) override
    {
        *Result = NULL;
        return E_NOINTERFACE;
    }

    STDMETHOD(FilterByCondition)(_In_opt_ IUnknown *) override { return E_NOTIMPL; }
    STDMETHOD(FilterByText)(_In_opt_z_ PCWSTR Query, _In_opt_z_ PCWSTR) override;
    STDMETHOD(StackByProperty)(_In_ REFPROPERTYKEY) override { return E_NOTIMPL; }
    STDMETHOD(FilterContent)() override { return E_NOTIMPL; }

    BEGIN_COM_MAP(CPanelView)
        COM_INTERFACE_ENTRY_IID(IID_IShellView, IShellView)
        COM_INTERFACE_ENTRY_IID(IID_IOleWindow, IOleWindow)
        COM_INTERFACE_ENTRY_IID(SHELL32_IID_IViewTextFilter, IViewTextFilter)
    END_COM_MAP()
};

HRESULT
CreateView(
    _In_ const PageTarget &Target,
    _In_ REFIID Riid,
    _COM_Outptr_ void **Result)
{
    if (SHRestricted(REST_NOCONTROLPANEL))
        return E_ACCESSDENIED;
    return ShellObjectCreatorInit<CPanelView>(Target, Riid, Result);
}

void
CPanelView::ClearLinks()
{
    if (m_Window && GetDlgItem(m_Window, 1))
        DestroyWindow(GetDlgItem(m_Window, 1));
    while (m_Links)
    {
        Link *link = m_Links;
        m_Links = link->Next;
        if (m_Window)
            DestroyWindow(link->Button);
        delete link;
    }
}

void
CPanelView::ClearItems()
{
    ClearLinks();
    while (m_Items)
    {
        Entry *item = m_Items;
        m_Items = item->Next;
        DestroyIcon(item->Icon);
        FreeTasks(item->Extensions);
        ILFree(item->Child);
        delete item;
    }
}

void
CPanelView::Insert(
    _In_ LPITEMIDLIST Child,
    _In_ LPCITEMIDLIST RootPidl)
{
    CComHeapPtr<ITEMIDLIST> owned(Child);
    STRRET name;
    if (FAILED(m_Folder->GetDisplayNameOf(Child, SHGDN_NORMAL, &name)))
        return;
    WCHAR label[MAX_PATH];
    if (FAILED(StrRetToBufW(&name, Child, label, ARRAYSIZE(label))) || !label[0])
        return;
    Item app;
    Describe(Child, app);
    if (!Allowed(app, label))
        return;
    if (!lstrcmpiW(app.Name, L"Microsoft.Display"))
        LoadStringW(shell32_hInstance, IDS_CP_DISPLAY, label, ARRAYSIZE(label));

    for (Entry *existing = m_Items; existing; existing = existing->Next)
    {
        if ((app.Name[0] && !lstrcmpiW(existing->App.Name, app.Name)) ||
            (app.File[0] && app.Index == existing->App.Index && !lstrcmpiW(app.File, existing->App.File)))
            return;
    }
    Entry **at = &m_Items;
    while (*at && lstrcmpiW((*at)->Label, label) < 0)
        at = &(*at)->Next;
    Entry *item = new Entry();
    if (!item)
        return;
    item->Next = *at;
    *at = item;
    item->App = app;
    item->Child = owned.Detach();
    item->Extensions = ReadTasks(app);
    StringCchCopyW(item->Label, ARRAYSIZE(item->Label), label);
    SHELLDETAILS details;
    if (SUCCEEDED(m_Folder->GetDetailsOf(Child, 1, &details)))
        StrRetToBufW(&details.str, Child, item->Comment, ARRAYSIZE(item->Comment));
    CComHeapPtr<ITEMIDLIST> absolute(ILCombine(RootPidl, Child));
    SHFILEINFOW info = {};
    if (absolute && SHGetFileInfoW((PCWSTR)absolute.m_pData, 0, &info, sizeof(info), SHGFI_PIDL | SHGFI_ICON))
        item->Icon = info.hIcon;
    if (!item->Icon)
        item->Icon = CopyIcon(LoadIconW(shell32_hInstance, MAKEINTRESOURCEW(IDI_SHELL_CONTROL_PANEL3)));

    if (!lstrcmpiW(app.Name, L"Microsoft.Display"))
    {
        Item personal;
        if (FAILED(Resolve(L"Microsoft.Personalization", personal)) || !Allowed(personal, NULL))
            return;
        Entry *other = new Entry();
        if (!other)
            return;
        other->App = personal;
        other->Icon = CopyIcon(item->Icon);
        other->Child = ILClone(Child);
        LoadStringW(shell32_hInstance, IDS_CP_PERSONAL, other->Label, ARRAYSIZE(other->Label));
        at = &m_Items;
        while (*at && lstrcmpiW((*at)->Label, other->Label) < 0)
            at = &(*at)->Next;
        other->Next = *at;
        *at = other;
    }
}

STDMETHODIMP
CPanelView::Refresh()
{
    if (!m_Window)
        return E_FAIL;
    ClearItems();
    m_Folder.Release();
    if (IsPage(m_Group) && !*m_Query)
    {
        if (m_Page)
            DestroyWindow(m_Page);
        ShowScrollBar(m_Window, SB_VERT, FALSE);
        m_Page = CreateSettingsPage(m_Window, m_Browser, m_Group, m_Scheme);
        return m_Page ? S_OK : E_FAIL;
    }
    CComHeapPtr<ITEMIDLIST> root;
    HRESULT hr = SHGetSpecialFolderLocation(m_Window, CSIDL_CONTROLS, &root);
    if (SUCCEEDED(hr))
        hr = SHBindToObject(NULL, root, NULL, IID_PPV_ARG(IShellFolder2, &m_Folder));
    CComPtr<IEnumIDList> items;
    if (SUCCEEDED(hr))
        hr = m_Folder->EnumObjects(m_Window, SHCONTF_FOLDERS | SHCONTF_NONFOLDERS, &items);
    if (SUCCEEDED(hr) && items)
    {
        LPITEMIDLIST child;
        ULONG fetched;
        while (items->Next(1, &child, &fetched) == S_OK)
            Insert(child, root);
        Item center;
        WCHAR name[MAX_PATH];
        if (SUCCEEDED(Resolve(CenterName, center)) &&
            LoadStringW(shell32_hInstance, IDS_PAGE_NETCENTER, name, ARRAYSIZE(name)) &&
            Allowed(center, name))
        {
            Entry **at = &m_Items;
            while (*at && lstrcmpiW((*at)->Label, name) < 0)
                at = &(*at)->Next;
            Entry *item = new Entry();
            if (item)
            {
                item->App = center;
                item->Icon = CopyIcon(LoadIconW(shell32_hInstance, MAKEINTRESOURCEW(IDI_SHELL_NETWORK_CONNECTIONS)));
                StringCchCopyW(item->Label, ARRAYSIZE(item->Label), name);
                item->Next = *at;
                *at = item;
            }
        }
    }
    Layout();
    return hr;
}

STDMETHODIMP
CPanelView::FilterByText(
    _In_opt_z_ PCWSTR Query,
    _In_opt_z_ PCWSTR)
{
    if (!Query)
        Query = L"";
    if (lstrcmpW(Query, m_Query))
    {
        StringCchCopyW(m_Query, ARRAYSIZE(m_Query), Query);
        StrTrimW(m_Query, L" \t");
        m_Scroll = 0;
        if (IsPage(m_Group) && (m_Page || !*m_Query))
        {
            if (m_Page)
                DestroyWindow(m_Page);
            m_Page = NULL;
            return Refresh();
        }
        Layout();
    }
    return S_OK;
}

bool
CPanelView::Matches(
    _In_ const Entry &Source,
    _In_opt_ const Task *Action,
    _In_opt_ const TaskLink *Extra)
{
    if (!m_Query[0])
        return true;
    WCHAR text[160] = {};
    if (Action)
        LoadStringW(shell32_hInstance, Action->Text, text, ARRAYSIZE(text));
    PCWSTR caption = Extra ? Extra->Caption : text;
    PCWSTR keywords = Extra ? Extra->Keywords : Action ? Action->Keywords : Source.Comment;
    WCHAR query[MAX_PATH];
    StringCchCopyW(query, ARRAYSIZE(query), m_Query);
    for (PWSTR word = query; word && *word; )
    {
        PWSTR next = wcspbrk(word, L" \t");
        if (next)
            *next++ = 0;
        if (*word && !StrStrIW(Source.Label, word) && !StrStrIW(Source.App.Name, word) &&
            !StrStrIW(caption, word) && !StrStrIW(keywords, word))
            return false;
        word = next;
    }
    return true;
}

void
CPanelView::Add(
    _In_ Role Kind,
    _In_z_ PCWSTR Label,
    _In_ int X,
    _In_ int Y,
    _In_ int Width,
    _In_ int Height,
    _In_ int Group,
    _In_opt_ Entry *Source,
    _In_opt_ const Task *Action,
    _In_opt_ HICON Image,
    _In_opt_ const TaskLink *Extra)
{
    Link *link = new Link();
    if (!link)
        return;
    link->Kind = Kind;
    link->Destination = Group;
    link->Source = Source;
    link->Action = Action;
    link->Extension = Extra;
    link->Image = Image;
    SetRect(&link->Area, X, Y, X + Width, Y + Height);
    link->Button = CreateWindowExW(0, WC_BUTTONW, Label,
        WS_VISIBLE | WS_CHILD | (Kind == Picture ? 0 : WS_TABSTOP) | BS_OWNERDRAW | BS_NOTIFY,
        X, Y - m_Scroll, Width, Height, m_Window, NULL, shell32_hInstance, NULL);
    if (!link->Button)
    {
        delete link;
        return;
    }
    SetWindowSubclass(link->Button, LinkProc, 1, (DWORD_PTR)link);
    link->Next = m_Links;
    m_Links = link;
}

static bool
Belongs(
    _In_ const Entry &Source,
    _In_ const Task &Action)
{
    return !lstrcmpiW(Action.Target, Action.Target[0] == L'{' ? Source.App.ClassId : Source.App.Name);
}

void
CPanelView::Layout()
{
    if (!m_Window || m_Layout)
        return;
    m_Layout = true;
    SendMessageW(m_Window, WM_SETREDRAW, FALSE, 0);
    ClearLinks();
    RECT client;
    GetClientRect(m_Window, &client);
    int width = client.right;
    bool query = !!m_Query[0];
    bool home = m_Group == Home && !query;
    bool grid = m_Group == All && !query;
    bool sidebar = !home && width >= Px(570);
    m_Side = sidebar ? Px(174) : 0;
    int left = m_Side + Px(22);
    int space = max(Px(100), width - left - Px(16));
    WCHAR text[160];
    LoadStringW(shell32_hInstance, query ? IDS_CP_RESULTS : home ? IDS_CP_HEADING : Title(m_Group),
                m_Caption, ARRAYSIZE(m_Caption));
    int y = Px(18);
    if (!home)
    {
        LoadStringW(shell32_hInstance, IDS_CP_HOME, text, ARRAYSIZE(text));
        Add(Navigation, text, Px(12), y, Px(154), Px(24), Home);
        if (!sidebar)
            y += Px(28);
        else if (!grid)
        {
            int top = y + Px(40);
            for (const auto &group : Categories)
            {
                LoadStringW(shell32_hInstance, group.Title, text, ARRAYSIZE(text));
                Add(Navigation, text, Px(6), top, m_Side - Px(12), Px(36), group.Id);
                top += Px(36);
            }
        }
    }
    m_Header = y;
    if (home || grid)
    {
        LoadStringW(shell32_hInstance, IDS_CP_VIEW, text, ARRAYSIZE(text));
        LoadStringW(shell32_hInstance, home ? IDS_CP_CATEGORY : m_Compact ? IDS_CP_SMALL : IDS_CP_LARGE,
                    m_Choice, ARRAYSIZE(m_Choice));
        WCHAR choice[160];
        StringCchPrintfW(choice, ARRAYSIZE(choice), L"%s:  %s", text, m_Choice);
        if (space < Px(426))
            y += Px(30);
        Add(ViewChoice, choice, left + space - Px(155), y, Px(155), Px(26), m_Group);
    }
    y += Px(42);
    int start = y;
    if (home)
    {
        int columns = space >= Px(555) ? 2 : 1;
        int stride = space / columns;
        int bottom = y;
        for (UINT i = 0; i < ARRAYSIZE(Categories); ++i)
        {
            const Category &group = Categories[i];
            if (i == 4 && columns == 2)
                y = start;
            int x = left + (i / 4) * (columns - 1) * stride;
            int top = y;
            LoadStringW(shell32_hInstance, group.Title, text, ARRAYSIZE(text));
            HICON icon = (HICON)LoadImageW(shell32_hInstance, MAKEINTRESOURCEW(group.Icon),
                                           IMAGE_ICON, Px(48), Px(48), LR_SHARED);
            Add(Picture, text, x, y, Px(50), Px(50), group.Id, NULL, NULL, icon);
            Add(GroupLink, text, x + Px(56), y, stride - Px(60), Px(26), group.Id);
            y += Px(26);
            for (const auto &task : Tasks)
            {
                if (task.Group != group.Id || !task.Featured)
                    continue;
                for (Entry *item = m_Items; item; item = item->Next)
                {
                    if (!Belongs(*item, task))
                        continue;
                    LoadStringW(shell32_hInstance, task.Text, text, ARRAYSIZE(text));
                    Add(ActionLink, text, x + Px(56), y, stride - Px(60), Px(19), group.Id, item, &task);
                    y += Px(19);
                    break;
                }
            }
            y = max(top + Px(columns == 2 ? 102 : 80), y + Px(14));
            bottom = max(y, bottom);
        }
        y = bottom;
    }
    else
    {
        int columns = grid ? max(1, space / Px(m_Compact ? 170 : 182)) : 1;
        int stride = space / columns;
        int row = Px(grid && m_Compact ? 30 : 50);
        int count = 0;
        Entry *visibleItems = NULL;
        Entry **last = &visibleItems;
        for (Entry *item = m_Items; item; item = item->Next)
        {
            item->Rank = ARRAYSIZE(Tasks);
            if (!query && m_Group > 0)
            {
                if (!(item->App.Groups & (1u << m_Group)))
                    continue;
                for (UINT i = 0; i < ARRAYSIZE(Tasks); ++i)
                {
                    if (Tasks[i].Group == m_Group && Belongs(*item, Tasks[i]))
                    {
                        item->Rank = i;
                        break;
                    }
                }
            }
            Entry **place = last;
            if (item->Rank < ARRAYSIZE(Tasks))
            {
                place = &visibleItems;
                while (*place && (*place)->Rank <= item->Rank)
                    place = &(*place)->NextVisible;
            }
            item->NextVisible = *place;
            if (!*place)
                last = &item->NextVisible;
            *place = item;
        }
        for (Entry *item = visibleItems; item; item = item->NextVisible)
        {
            bool visible = Matches(*item, NULL);
            for (const auto &task : Tasks)
            {
                if (query && Belongs(*item, task) && Matches(*item, &task))
                    visible = true;
            }
            for (TaskLink *extra = item->Extensions; extra && !visible; extra = extra->Next)
                visible = Matches(*item, NULL, extra);
            if (!visible)
                continue;
            int x = left + (count % columns) * stride;
            int top = y;
            Add(ItemLink, item->Label, x, y, stride - Px(4), grid ? row : Px(36),
                m_Group, item, NULL, item->Icon);
            ++count;
            if (grid)
            {
                if (!(count % columns))
                    y += row;
                continue;
            }
            y += Px(36);
            for (const auto &task : Tasks)
            {
                if ((query || task.Group == m_Group) && Belongs(*item, task) && Matches(*item, &task))
                {
                    LoadStringW(shell32_hInstance, task.Text, text, ARRAYSIZE(text));
                    Add(ActionLink, text, x + Px(44), y, stride - Px(48), Px(20), m_Group, item, &task);
                    y += Px(20);
                }
            }
            for (TaskLink *extra = item->Extensions; extra; extra = extra->Next)
            {
                if ((query || (extra->Groups & (1u << m_Group))) && Matches(*item, NULL, extra))
                {
                    Add(ActionLink, extra->Caption, x + Px(44), y, stride - Px(48), Px(20),
                        m_Group, item, NULL, NULL, extra);
                    y += Px(20);
                }
            }
            y = max(top + Px(50), y + Px(10));
        }
        if (count % columns)
            y += row;
        if (!count)
        {
            LoadStringW(shell32_hInstance, IDS_CP_EMPTY, text, ARRAYSIZE(text));
            HWND empty = CreateWindowExW(0, WC_STATICW, text, WS_VISIBLE | WS_CHILD, left, y, space, Px(28),
                                         m_Window, (HMENU)1, shell32_hInstance, NULL);
            SendMessageW(empty, WM_SETFONT, (WPARAM)m_Font, TRUE);
        }
    }
    int height = max(y + Px(10), sidebar && !grid ? Px(354) : 0);
    m_Limit = max(0, height - client.bottom);
    SCROLLINFO info = {sizeof(info), SIF_RANGE | SIF_PAGE | SIF_POS, 0, height - 1,
                       (UINT)client.bottom, min(m_Scroll, m_Limit)};
    SetScrollInfo(m_Window, SB_VERT, &info, TRUE);
    Scroll(info.nPos);
    SendMessageW(m_Window, WM_SETREDRAW, TRUE, 0);
    RedrawWindow(m_Window, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN);
    m_Layout = false;
}

void
CPanelView::Scroll(
    _In_ int Offset)
{
    Offset = min(max(Offset, 0), m_Limit);
    if (m_Scroll == Offset)
        return;
    m_Scroll = Offset;
    SetScrollPos(m_Window, SB_VERT, m_Scroll, TRUE);
    for (Link *link = m_Links; link; link = link->Next)
    {
        SetWindowPos(link->Button, NULL, link->Area.left, link->Area.top - Offset, 0, 0,
                     SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER);
    }
    InvalidateRect(m_Window, NULL, FALSE);
}

static void
Solid(
    _In_ HDC Dc,
    _In_ RECT Bounds,
    _In_ COLORREF Color)
{
    SetDCBrushColor(Dc, Color);
    FillRect(Dc, &Bounds, (HBRUSH)GetStockObject(DC_BRUSH));
}

void
CPanelView::Draw(
    _In_ const DRAWITEMSTRUCT &Draw)
{
    DWORD_PTR data;
    if (!GetWindowSubclass(Draw.hwndItem, LinkProc, 1, &data))
        return;
    Link *link = (Link *)data;
    bool side = link->Kind == Navigation && m_Side;
    bool active = side && link->Destination == m_Group && !m_Query[0];
    bool heading = link->Kind == GroupLink || (link->Kind == ItemLink && (m_Group != All || m_Query[0]));
    bool hover = link->Hot || (Draw.itemState & ODS_SELECTED);
    RECT rect = Draw.rcItem;
    HDC dc = Draw.hDC;
    int saved = SaveDC(dc);
    COLORREF back = GetSysColor(COLOR_WINDOW);
    if (side && !m_Contrast)
        back = active ? RGB(207, 231, 246) : RGB(234, 244, 250);
    Solid(dc, rect, back);
    if (side)
        InflateRect(&rect, -Px(6), 0);
    if (link->Kind == Picture)
    {
        if (link->Image)
            DrawIconEx(dc, 0, 0, link->Image, Px(48), Px(48), 0, NULL, DI_NORMAL);
    }
    else
    {
        if (link->Kind == ItemLink)
        {
            int size = heading || !m_Compact ? Px(32) : Px(16);
            if (link->Image)
                DrawIconEx(dc, 0, (rect.bottom - size) / 2, link->Image, size, size, 0, NULL, DI_NORMAL);
            rect.left += size + Px(12);
        }
        WCHAR label[MAX_PATH];
        GetWindowTextW(link->Button, label, ARRAYSIZE(label));
        SetBkMode(dc, TRANSPARENT);
        COLORREF ink = heading ? RGB(19, 112, 27) : RGB(0, 92, 166);
        if (hover)
            ink = RGB(0, 128, 205);
        SetTextColor(dc, m_Contrast ? GetSysColor(COLOR_HOTLIGHT) : ink);
        SelectObject(dc, heading ? m_Heading : hover ? m_Underline : m_Font);
        UINT flags = DT_NOPREFIX | DT_END_ELLIPSIS;
        if (link->Kind == ViewChoice)
        {
            flags |= DT_RIGHT;
            rect.right -= Px(18);
            int x = rect.right + Px(8), y = rect.bottom / 2 - Px(1);
            for (int i = 0; i < 4; ++i)
                Solid(dc, RECT{x - Px(3 - i), y + Px(i), x + Px(4 - i), y + Px(i + 1)}, GetTextColor(dc));
        }
        if (side || link->Kind == ItemLink)
        {
            RECT size = rect;
            DrawTextW(dc, label, -1, &size, DT_WORDBREAK | DT_CALCRECT | DT_NOPREFIX);
            if (size.bottom <= rect.bottom)
            {
                rect.top = (rect.bottom - size.bottom) / 2;
                flags |= DT_WORDBREAK;
            }
            else
                flags |= DT_SINGLELINE | DT_VCENTER;
        }
        else
            flags |= DT_SINGLELINE | DT_VCENTER;
        DrawTextW(dc, label, -1, &rect, flags);
    }
    if (Draw.itemState & ODS_FOCUS)
        DrawFocusRect(dc, &Draw.rcItem);
    RestoreDC(dc, saved);
}

void
CPanelView::Paint()
{
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(m_Window, &ps);
    RECT r;
    GetClientRect(m_Window, &r);
    FillRect(dc, &r, GetSysColorBrush(COLOR_WINDOW));
    if (m_Side && !m_Contrast)
    {
        Solid(dc, RECT{0, 0, m_Side, r.bottom}, RGB(234, 244, 250));
        Solid(dc, RECT{m_Side - 1, 0, m_Side, r.bottom}, RGB(193, 214, 226));
    }
    int top = m_Header - m_Scroll;
    RECT title = {m_Side + Px(22), top, r.right - Px(12), top + Px(28)};
    SetTextColor(dc, m_Contrast ? GetSysColor(COLOR_WINDOWTEXT) : RGB(0, 77, 141));
    SetBkMode(dc, TRANSPARENT);
    HGDIOBJ old = SelectObject(dc, m_Title);
    DrawTextW(dc, m_Caption, -1, &title, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
    SelectObject(dc, old);
    EndPaint(m_Window, &ps);
}

void
CPanelView::Browse(
    _In_ int Group)
{
    WCHAR path[80];
    if (Group == Home)
        StringCchCopyW(path, ARRAYSIZE(path), Root);
    else
        StringCchPrintfW(path, ARRAYSIZE(path), L"%s\\%d", Root, Group);
    CComHeapPtr<ITEMIDLIST> next;
    CComPtr<IShellBrowser> browser = m_Browser;
    if (browser && SUCCEEDED(SHParseDisplayName(path, NULL, &next, 0, NULL)))
        browser->BrowseObject(next, SBSP_ABSOLUTE | SBSP_SAMEBROWSER);
}

void
CPanelView::Activate(
    _In_ const Link &Target)
{
    if (Target.Kind == ViewChoice)
    {
        HMENU menu = CreatePopupMenu();
        if (!menu)
            return;
        UINT ids[] = {IDS_CP_CATEGORY, IDS_CP_LARGE, IDS_CP_SMALL};
        for (UINT i = 0; i < ARRAYSIZE(ids); ++i)
        {
            WCHAR text[64];
            LoadStringW(shell32_hInstance, ids[i], text, ARRAYSIZE(text));
            AppendMenuW(menu, MF_STRING, i + 1, text);
        }
        CheckMenuRadioItem(menu, 1, 3, m_Group == Home ? 1 : m_Compact ? 3 : 2, MF_BYCOMMAND);
        RECT r;
        GetWindowRect(Target.Button, &r);
        UINT choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTALIGN | TPM_NONOTIFY,
                                     r.right, r.bottom, 0, m_Window, NULL);
        DestroyMenu(menu);
        if (!choice || !m_Window)
            return;
        int destination = choice == 1 ? Home : All;
        m_Compact = choice == 3;
        SaveView(destination, m_Compact);
        if (m_Group == destination)
            Layout();
        else
            Browse(destination);
        return;
    }
    if (!Target.Source)
    {
        Browse(Target.Destination);
        return;
    }
    Entry *item = Target.Source;
    if (!Allowed(item->App, item->Label))
        return;
    HRESULT hr;
    if (Target.Extension)
    {
        Item destination;
        hr = Resolve(Target.Extension->Target, destination);
        if (SUCCEEDED(hr))
            hr = Allowed(destination, NULL) ? Launch(m_Window, destination, Target.Extension->Page, m_Browser) : E_ACCESSDENIED;
    }
    else if ((item->App.File[0] && item->App.Name[0]) ||
             !lstrcmpiW(item->App.Name, CenterName) || !lstrcmpiW(item->App.Name, ConnectionsName))
    {
        PCWSTR page = Target.Action ? Target.Action->Page : NULL;
        hr = Launch(m_Window, item->App, page, m_Browser);
    }
    else
    {
        CComPtr<IContextMenu> menu;
        PCUITEMID_CHILD child = item->Child;
        hr = m_Folder->GetUIObjectOf(m_Window, 1, &child, IID_IContextMenu, NULL, (void **)&menu);
        if (SUCCEEDED(hr))
        {
            HMENU popup = CreatePopupMenu();
            hr = menu->QueryContextMenu(popup, 0, 1, 0x7fff, CMF_DEFAULTONLY);
            UINT id = GetMenuDefaultItem(popup, FALSE, 0);
            if (id == (UINT)-1)
                id = GetMenuItemID(popup, 0);
            DestroyMenu(popup);
            if (SUCCEEDED(hr))
            {
                CMINVOKECOMMANDINFO command = {sizeof(command)};
                command.hwnd = m_Window;
                command.lpVerb = MAKEINTRESOURCEA(id > 0 && id < 0x8000 ? id - 1 : 0);
                command.nShow = SW_SHOWNORMAL;
                hr = menu->InvokeCommand(&command);
            }
        }
    }
    if (FAILED(hr) && m_Window)
    {
        WCHAR text[128];
        LoadStringW(shell32_hInstance, IDS_CP_UNAVAILABLE, text, ARRAYSIZE(text));
        MessageBoxW(m_Window, text, m_Caption, MB_ICONERROR);
    }
}

LRESULT
CALLBACK
CPanelView::LinkProc(
    _In_ HWND Window,
    _In_ UINT Msg,
    _In_ WPARAM WParam,
    _In_ LPARAM LParam,
    _In_ UINT_PTR Id,
    _In_ DWORD_PTR Data)
{
    Link *link = (Link *)Data;
    if (Msg == WM_NCDESTROY)
        RemoveWindowSubclass(Window, LinkProc, Id);
    if (Msg == WM_SETCURSOR)
    {
        SetCursor(LoadCursorW(NULL, IDC_HAND));
        return TRUE;
    }
    if (Msg == WM_MOUSEMOVE && !link->Hot)
    {
        TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, Window};
        TrackMouseEvent(&track);
        link->Hot = true;
        InvalidateRect(Window, NULL, FALSE);
    }
    if (Msg == WM_MOUSELEAVE)
    {
        link->Hot = false;
        InvalidateRect(Window, NULL, FALSE);
    }
    return DefSubclassProc(Window, Msg, WParam, LParam);
}

LRESULT
CALLBACK
CPanelView::WindowProc(
    _In_ HWND Window,
    _In_ UINT Msg,
    _In_ WPARAM WParam,
    _In_ LPARAM LParam)
{
    CPanelView *view = (CPanelView *)GetWindowLongPtrW(Window, GWLP_USERDATA);
    if (Msg == WM_NCCREATE)
    {
        view = (CPanelView *)((CREATESTRUCTW *)LParam)->lpCreateParams;
        view->m_Window = Window;
        SetWindowLongPtrW(Window, GWLP_USERDATA, (LONG_PTR)view);
    }
    if (!view)
        return DefWindowProcW(Window, Msg, WParam, LParam);
    switch (Msg)
    {
        case WM_SIZE:
            if (view->m_Page)
                MoveWindow(view->m_Page, 0, 0, LOWORD(LParam), HIWORD(LParam), TRUE);
            else if (view->m_Folder)
                view->Layout();
            return 0;
        case WM_PAINT:
            view->Paint();
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_DRAWITEM:
            view->Draw(*(DRAWITEMSTRUCT *)LParam);
            return TRUE;
        case WM_COMMAND:
        {
            DWORD_PTR data;
            if (!LParam || !GetWindowSubclass((HWND)LParam, LinkProc, 1, &data))
                break;
            const Link &link = *(Link *)data;
            if (HIWORD(WParam) == BN_CLICKED)
            {
                CComPtr<IShellView> keep = view;
                view->Activate(link);
            }
            else if (HIWORD(WParam) == BN_SETFOCUS)
            {
                RECT client;
                GetClientRect(Window, &client);
                if (client.bottom < view->Px(48) || view->m_Layout)
                    return 0;
                if (link.Area.top < view->m_Scroll)
                    view->Scroll(link.Area.top);
                else if (link.Area.bottom > view->m_Scroll + client.bottom)
                    view->Scroll(link.Area.bottom - client.bottom);
            }
            return 0;
        }
        case WM_MOUSEWHEEL:
            view->Scroll(view->m_Scroll - MulDiv(GET_WHEEL_DELTA_WPARAM(WParam), view->Px(60), WHEEL_DELTA));
            return 0;
        case WM_VSCROLL:
        {
            SCROLLINFO info = {sizeof(info), SIF_ALL};
            GetScrollInfo(Window, SB_VERT, &info);
            switch (LOWORD(WParam))
            {
                case SB_LINEUP: info.nPos -= view->Px(20); break;
                case SB_LINEDOWN: info.nPos += view->Px(20); break;
                case SB_PAGEUP: info.nPos -= info.nPage; break;
                case SB_PAGEDOWN: info.nPos += info.nPage; break;
                case SB_THUMBTRACK: info.nPos = info.nTrackPos; break;
                case SB_TOP: info.nPos = 0; break;
                case SB_BOTTOM: info.nPos = info.nMax; break;
            }
            view->Scroll(info.nPos);
            return 0;
        }
        case WM_NCDESTROY:
            view->m_Window = NULL;
            view->m_Page = NULL;
            SetWindowLongPtrW(Window, GWLP_USERDATA, 0);
            break;
    }
    return DefWindowProcW(Window, Msg, WParam, LParam);
}

STDMETHODIMP
CPanelView::GetWindow(
    _Out_ HWND *Result)
{
    if (!Result)
        return E_POINTER;
    *Result = m_Window;
    return m_Window ? S_OK : E_FAIL;
}

STDMETHODIMP
CPanelView::CreateViewWindow(
    _In_opt_ IShellView *,
    _In_ LPCFOLDERSETTINGS,
    _In_ IShellBrowser *Browser,
    _In_ RECT *Bounds,
    _Out_ HWND *Result)
{
    if (!Result || !Browser || !Bounds)
        return E_INVALIDARG;
    *Result = NULL;
    HWND parent;
    HRESULT hr = Browser->GetWindow(&parent);
    if (FAILED(hr))
        return hr;
    WNDCLASSW wc = {};
    wc.lpfnWndProc = WindowProc;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hInstance = shell32_hInstance;
    wc.lpszClassName = L"ReactOSControlPanelView";
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return HRESULT_FROM_WIN32(GetLastError());

    HIGHCONTRASTW contrast = {sizeof(contrast)};
    SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0);
    m_Contrast = !!(contrast.dwFlags & HCF_HIGHCONTRASTON);
    HDC dc = GetDC(parent);
    m_Dpi = GetDeviceCaps(dc, LOGPIXELSY);
    ReleaseDC(parent, dc);
    LOGFONTW font = {};
    SystemParametersInfoW(SPI_GETICONTITLELOGFONT, sizeof(font), &font, 0);
    font.lfQuality = CLEARTYPE_QUALITY;
    font.lfWeight = FW_NORMAL;
    if (!m_Contrast)
        StringCchCopyW(font.lfFaceName, ARRAYSIZE(font.lfFaceName), L"Source Sans Pro");
    font.lfHeight = -Px(13);
    m_Font = CreateFontIndirectW(&font);
    font.lfUnderline = TRUE;
    m_Underline = CreateFontIndirectW(&font);
    font.lfUnderline = FALSE;
    font.lfHeight = -Px(17);
    m_Heading = CreateFontIndirectW(&font);
    font.lfHeight = -Px(19);
    m_Title = CreateFontIndirectW(&font);

    m_Browser = Browser;
    HWND window = CreateWindowExW(WS_EX_CONTROLPARENT, wc.lpszClassName, NULL,
                                  WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS | WS_TABSTOP,
                                  Bounds->left, Bounds->top, Bounds->right - Bounds->left,
                                  Bounds->bottom - Bounds->top, parent, NULL, wc.hInstance, this);
    if (!window)
    {
        m_Browser.Release();
        return E_FAIL;
    }
    hr = Refresh();
    if (FAILED(hr))
    {
        DestroyViewWindow();
        return hr;
    }
    *Result = window;
    return S_OK;
}

STDMETHODIMP
CPanelView::DestroyViewWindow()
{
    if (m_Window)
        DestroyWindow(m_Window);
    ClearItems();
    m_Browser.Release();
    m_Folder.Release();
    return S_OK;
}

STDMETHODIMP
CPanelView::GetCurrentInfo(
    _Out_ LPFOLDERSETTINGS Settings)
{
    if (!Settings)
        return E_POINTER;
    Settings->ViewMode = m_Compact ? FVM_SMALLICON : FVM_ICON;
    Settings->fFlags = FWF_AUTOARRANGE;
    return S_OK;
}

STDMETHODIMP
CPanelView::UIActivate(
    _In_ UINT State)
{
    if (State == SVUIA_ACTIVATE_FOCUS && m_Window)
        SetFocus(GetNextDlgTabItem(m_Window, NULL, FALSE));
    return S_OK;
}

STDMETHODIMP
CPanelView::TranslateAccelerator(
    _In_ MSG *Message)
{
    if (!m_Window || Message->message != WM_KEYDOWN || !IsChild(m_Window, Message->hwnd))
        return S_FALSE;
    if (m_Page && Message->wParam != VK_F5)
        return IsDialogMessageW(m_Page, Message) ? S_OK : S_FALSE;
    if (Message->wParam == VK_TAB)
        SetFocus(GetNextDlgTabItem(m_Window, Message->hwnd, GetKeyState(VK_SHIFT) < 0));
    else if (Message->wParam == VK_RETURN)
        SendMessageW(Message->hwnd, BM_CLICK, 0, 0);
    else if (Message->wParam == VK_F5)
        return Refresh();
    else
        return S_FALSE;
    return S_OK;
}
}
