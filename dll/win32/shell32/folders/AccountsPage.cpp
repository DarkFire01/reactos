#include <precomp.h>
#include "DesktopPages.h"
#include <lm.h>
#include <cpl.h>
#include <reactos/shacct.h>

namespace Panel
{
namespace
{
enum
{
    ReturnHome = 100, Manage, NewUser, Advanced, Properties, ChangeName, ChangePicture,
    ChangePassword, Browse, Identity, Separator, NameEdit, OldEdit, NewEdit, ConfirmEdit, FieldLabel,
    FirstPhoto = 150, FirstUser = 1200, PhotoSize = 96
};

struct Words
{
    WCHAR Value[256] = {};

    explicit Words(_In_ UINT Id)
    {
        LoadStringW(shell32_hInstance, Id, Value, ARRAYSIZE(Value));
    }

    operator PCWSTR() const { return Value; }
};

struct Account
{
    WCHAR Login[UNLEN + 1];
    WCHAR Full[256];
    UINT Role;
    DWORD Flags;
    HBITMAP Image;

    PCWSTR Display() const { return Full[0] ? Full : Login; }
};

bool
LockedPicture()
{
    const WCHAR key[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Policies\\Explorer";
    DWORD value = 0, size = sizeof(value);
    if (SHGetValueW(HKEY_LOCAL_MACHINE, key, L"UseDefaultTile", NULL, &value, &size) != ERROR_SUCCESS)
    {
        size = sizeof(value);
        if (SHGetValueW(HKEY_CURRENT_USER, key, L"UseDefaultTile", NULL, &value, &size) != ERROR_SUCCESS)
            return false;
    }
    return value != 0;
}

bool
CurrentAccount(
    _Out_ Account &User)
{
    WCHAR login[UNLEN + 1];
    DWORD size = ARRAYSIZE(login);
    HANDLE token;
    if (!GetUserNameW(login, &size) || !OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return false;
    union
    {
        TOKEN_USER Info;
        BYTE Storage[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    } data;
    BOOL found = GetTokenInformation(token, TokenUser, &data, sizeof(data), &size);
    CloseHandle(token);
    USER_INFO_4 *info;
    if (!found || NetUserGetInfo(NULL, login, 4, (LPBYTE *)&info) != NERR_Success)
        return false;

    bool matches = info->usri4_user_sid && EqualSid(data.Info.User.Sid, info->usri4_user_sid);
    if (matches)
    {
        StringCchCopyW(User.Login, ARRAYSIZE(User.Login), login);
        if (info->usri4_full_name)
            StringCchCopyW(User.Full, ARRAYSIZE(User.Full), info->usri4_full_name);
        User.Flags = info->usri4_flags;
        PSID sid = data.Info.User.Sid;
        DWORD rid = *GetSidSubAuthority(sid, *GetSidSubAuthorityCount(sid) - 1);
        User.Role = rid == DOMAIN_USER_RID_GUEST ? IDS_ACCT_GUEST :
                    info->usri4_priv == USER_PRIV_ADMIN ? IDS_ACCT_ADMIN : IDS_ACCT_STANDARD;
    }
    NetApiBufferFree(info);
    return matches;
}

bool
DrawSquare(
    _In_ HDC DC,
    _In_ HBITMAP Image,
    _In_ RECT Area)
{
    BITMAP bitmap;
    if (!Image || !GetObjectW(Image, sizeof(bitmap), &bitmap))
        return false;
    HDC src = CreateCompatibleDC(DC);
    if (!src)
        return false;
    int side = min(bitmap.bmWidth, bitmap.bmHeight);
    HGDIOBJ old = SelectObject(src, Image);
    int mode = SetStretchBltMode(DC, HALFTONE);
    SetBrushOrgEx(DC, 0, 0, NULL);
    BOOL ok = StretchBlt(DC, Area.left, Area.top, Area.right - Area.left, Area.bottom - Area.top,
                         src, (bitmap.bmWidth - side) / 2, (bitmap.bmHeight - side) / 2, side, side, SRCCOPY);
    SetStretchBltMode(DC, mode);
    SelectObject(src, old);
    DeleteDC(src);
    return !!ok;
}

HBITMAP
PhotoFromFile(
    _In_z_ PCWSTR Path)
{
    WCHAR full[MAX_PATH];
    DWORD length = ExpandEnvironmentStringsW(Path, full, ARRAYSIZE(full));
    if (!length || length > ARRAYSIZE(full))
        return NULL;
    HBITMAP source = Picture(full, 0, 0);
    if (!source)
        return NULL;
    RECT area = {0, 0, PhotoSize, PhotoSize};
    HDC screen = GetDC(NULL);
    HDC dc = CreateCompatibleDC(screen);
    HBITMAP result = CreateCompatibleBitmap(screen, PhotoSize, PhotoSize);
    ReleaseDC(NULL, screen);
    HGDIOBJ old = SelectObject(dc, result);
    bool ok = dc && result && old && DrawSquare(dc, source, area);
    SelectObject(dc, old);
    DeleteDC(dc);
    DeleteObject(source);
    if (!ok)
    {
        DeleteObject(result);
        return NULL;
    }
    return result;
}

HBITMAP
ReadPhoto(
    _In_ const BLOB &Blob)
{
    if (!Blob.pBlobData || Blob.cbSize < 8)
        return NULL;
    const DWORD *header = (const DWORD *)Blob.pBlobData;
    if (header[0] != 1 || header[1] > 9)
        return NULL;

    DWORD offset = 8;
    for (DWORD i = 0; i < header[1] && Blob.cbSize - offset >= 8; ++i)
    {
        const DWORD *part = (const DWORD *)(Blob.pBlobData + offset);
        offset += 8;
        if (!part[1] || part[1] % 4 || part[1] > Blob.cbSize - offset)
            return NULL;
        if (part[0] == 1)
        {
            CComPtr<IStream> stream;
            stream.Attach(SHCreateMemStream(Blob.pBlobData + offset, part[1]));
            return stream ? Picture(stream, PhotoSize, PhotoSize) : NULL;
        }
        offset += part[1];
    }
    return NULL;
}

HBITMAP
AccountPhoto(
    _In_ ILocalUserAccounts *Service,
    _In_z_ PCWSTR Name)
{
    CComPtr<IPropertyStore> store;
    PROPVARIANT value = {};
    HBITMAP image = NULL;
    if (SUCCEEDED(Service->FindByName(Name, &store)) &&
        SUCCEEDED(store->GetValue(PKEY_SAM_UserPicture, &value)) && value.vt == VT_BLOB)
        image = ReadPhoto(value.blob);
    PropVariantClear(&value);
    return image;
}

HRESULT
WritePhoto(
    _In_ ILocalUserAccounts *Service,
    _In_z_ PCWSTR Name,
    _In_opt_ HBITMAP Image)
{
    CComPtr<IPropertyStore> store;
    HRESULT hr = Service->FindByName(Name, &store);
    if (FAILED(hr))
        return hr;
    PROPVARIANT value = {};
    CComHeapPtr<BYTE> bytes;
    if (Image)
    {
        // Explorer reads two DWORD-aligned elements, a format string and a complete BMP file.
        const DWORD pixels = PhotoSize * PhotoSize * 3;
        const DWORD start = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
        const DWORD length = (start + pixels + 3) & ~3u;
        const struct
        {
            DWORD Version, Count;
            DWORD FormatTag, FormatLength;
            WCHAR Extension[4];
            DWORD ImageTag, ImageLength;
        } header = {1, 2, 0, sizeof(L"bmp"), L"bmp", 1, length};
        DWORD total = sizeof(header) + length;
        if (!bytes.Allocate(total))
            return E_OUTOFMEMORY;
        ZeroMemory(bytes.m_pData, total);
        CopyMemory(bytes.m_pData, &header, sizeof(header));
        BYTE *bmp = bytes.m_pData + sizeof(header);
        BITMAPFILEHEADER file = {0x4D42, start + pixels, 0, 0, start};
        BITMAPINFO info = {};
        info.bmiHeader.biSize = sizeof(info.bmiHeader);
        info.bmiHeader.biWidth = info.bmiHeader.biHeight = PhotoSize;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 24;
        info.bmiHeader.biSizeImage = pixels;
        HDC dc = GetDC(NULL);
        int lines = GetDIBits(dc, Image, 0, PhotoSize, bmp + start, &info, DIB_RGB_COLORS);
        ReleaseDC(NULL, dc);
        if (lines != PhotoSize)
            return E_FAIL;
        CopyMemory(bmp, &file, sizeof(file));
        CopyMemory(bmp + sizeof(file), &info.bmiHeader, sizeof(info.bmiHeader));
        value.vt = VT_BLOB;
        value.blob.cbSize = total;
        value.blob.pBlobData = bytes.m_pData;
    }
    hr = store->SetValue(PKEY_SAM_UserPicture, value);
    return SUCCEEDED(hr) ? store->Commit() : hr;
}

class AccountsPage : public DesktopPage
{
    CComPtr<ILocalUserAccounts> Service;
    CSimpleArray<Account> Users;
    Account Self = {};
    bool Local = false, Admin = false, Locked = false, ListError = false;
    HBITMAP Photos[5] = {};
    int Chosen = -1;

    ~AccountsPage() override;
    void Load() override;
    void Enumerate();
    int Layout() override;
    void Select(_In_ int Id, _In_ int Code) override;
    void Draw(_In_ const DRAWITEMSTRUCT &Draw) override;
    void Frame(_In_ HDC DC, _In_ RECT Area, _In_opt_ HBITMAP Photo);
    void BrowsePhoto();
    void OpenManager(_In_opt_z_ PCWSTR Action);
    bool SavePassword();
    void SaveChanges();
};

AccountsPage::~AccountsPage()
{
    for (HBITMAP photo : Photos)
        DeleteObject(photo);
    DeleteObject(Self.Image);
    for (int i = 0; i < Users.GetSize(); ++i)
        DeleteObject(Users[i].Image);
}

void
AccountsPage::Enumerate()
{
    DWORD read, total, resume = 0;
    NET_API_STATUS status;
    do
    {
        USER_INFO_3 *rows = NULL;
        status = NetUserEnum(NULL, 3, FILTER_NORMAL_ACCOUNT, (LPBYTE *)&rows, MAX_PREFERRED_LENGTH,
                             &read, &total, &resume);
        if (status != NERR_Success && status != ERROR_MORE_DATA)
        {
            ListError = true;
            break;
        }
        for (DWORD i = 0; i < read; ++i)
        {
            const USER_INFO_3 &row = rows[i];
            Account item = {};
            StringCchCopyW(item.Login, ARRAYSIZE(item.Login), row.usri3_name);
            if (row.usri3_full_name)
                StringCchCopyW(item.Full, ARRAYSIZE(item.Full), row.usri3_full_name);
            item.Flags = row.usri3_flags;
            item.Role = row.usri3_user_id == DOMAIN_USER_RID_GUEST ? IDS_ACCT_GUEST :
                        row.usri3_priv == USER_PRIV_ADMIN ? IDS_ACCT_ADMIN : IDS_ACCT_STANDARD;
            if (!Locked && Service)
                item.Image = AccountPhoto(Service, item.Login);
            if (Users.GetSize() >= 0xffff - FirstUser || !Users.Add(item))
            {
                DeleteObject(item.Image);
                ListError = true;
                break;
            }
        }
        NetApiBufferFree(rows);
    } while (!ListError && status == ERROR_MORE_DATA && read);
}

void
AccountsPage::Load()
{
    Local = CurrentAccount(Self);
    Admin = !!IsUserAnAdmin();
    Locked = LockedPicture();
    if (!Local)
    {
        DWORD size = ARRAYSIZE(Self.Login);
        if (!GetUserNameW(Self.Login, &size) || !Self.Login[0])
            StringCchCopyW(Self.Login, ARRAYSIZE(Self.Login), Words(IDS_ACCT_CURRENT));
        Self.Role = IDS_ACCT_CURRENT;
    }
    if (!Locked)
        CoCreateInstance(CLSID_LocalUserAccounts, NULL, CLSCTX_INPROC_SERVER,
                         IID_ILocalUserAccounts, (void **)&Service);

    Photos[0] = PhotoFromFile(L"%ProgramData%\\Microsoft\\User Account Pictures\\user.bmp");
    Photos[1] = PhotoFromFile(L"%ProgramData%\\Microsoft\\User Account Pictures\\guest.bmp");
    if (Page == AccountList)
        Enumerate();
    else if (Local && Service)
        Self.Image = AccountPhoto(Service, Self.Login);

    if (Page == AccountPicture && !Locked)
    {
        Photos[2] = PhotoFromFile(L"%SystemRoot%\\Web\\Wallpaper\\Orbit.bmp");
        Photos[3] = PhotoFromFile(L"%SystemRoot%\\Web\\Wallpaper\\Horizon.bmp");
    }
}

int
AccountsPage::Layout()
{
    int sideY = 59;
    auto navigation = [&](int id, UINT title)
    {
        HWND link = Link(id, Words(title), 13, sideY, 157);
        SetPropW(link, L"PanelSide", (HANDLE)1);
        ShowWindow(link, Side ? SW_SHOWNOACTIVATE : SW_HIDE);
        sideY += 27;
    };
    if (Page != AccountsHome)
        navigation(ReturnHome, IDS_ACCT_HOME);
    if (Page != AccountList && Page != AccountsHome)
        navigation(Manage, IDS_ACCT_MANAGE);
    if (Admin)
        navigation(Advanced, IDS_ACCT_ADVANCED);

    int y = 82;
    if (Page == AccountList)
    {
        TitleText(Words(IDS_ACCT_CHOOSE), Words(Admin ? IDS_ACCT_OTHERS_DESC : IDS_ACCT_LOCAL));
        int cols = Space >= 450 ? 2 : 1;
        int width = min(310, (Space - 10 * (cols - 1)) / cols);
        for (int i = 0; i < Users.GetSize(); ++i)
        {
            const Account &user = Users[i];
            bool edit = Admin || (Local && !lstrcmpiW(Self.Login, user.Login));
            Add(FirstUser + i, edit ? WC_BUTTONW : WC_STATICW, user.Display(),
                edit ? BS_OWNERDRAW | BS_NOTIFY | WS_TABSTOP : SS_OWNERDRAW,
                Left + (i % cols) * (width + 10), y + i / cols * 86, width, 80);
        }
        y += ((Users.GetSize() + cols - 1) / cols) * 86;
        if (ListError || !Users.GetSize())
        {
            Label(Status, Words(ListError ? IDS_ACCT_ERROR : IDS_ACCT_EMPTY), Left, y, Space);
            y += 32;
        }
        if (Admin)
        {
            Link(NewUser, Words(IDS_ACCT_CREATE), Left, y + 12, min(245, Space));
            y += 45;
        }
        if (!Side)
        {
            ShowWindow(Link(ReturnHome, Words(IDS_ACCT_HOME), Left, y, Space), SW_SHOWNOACTIVATE);
            y += 28;
        }
        return y + 24;
    }

    bool compact = Space < 465;
    int width = compact ? Space : 215;
    int area = compact ? Space : Space - width - 14;
    int x = compact ? Left : Left + area + 14;
    if (Page == AccountsHome)
    {
        TitleText(Words(IDS_ACCT_TITLE), Local ? L"" : Words(IDS_ACCT_SESSION).Value);
        if (Local)
            y = 62;
        Add(Identity, Locked ? WC_STATICW : WC_BUTTONW, Self.Display(),
            Locked ? SS_OWNERDRAW : BS_OWNERDRAW | BS_NOTIFY | WS_TABSTOP, x, y, width, 96);
        if (compact)
            y += 110;
        auto task = [&](int id, UINT title)
        {
            Link(id, Words(title), Left, y, area);
            y += 32;
        };
        if (Local && !(Self.Flags & UF_PASSWD_CANT_CHANGE))
            task(ChangePassword, IDS_ACCT_PASSWORD);
        if (!Locked)
            task(ChangePicture, Local ? IDS_ACCT_PICTURE : IDS_ACCT_PIC_PREVIEW);
        if (Local)
            task(ChangeName, IDS_ACCT_NAME);
        if (Local && Admin)
            task(Properties, IDS_ACCT_PROPS);
        Add(Separator, WC_STATICW, L"", SS_OWNERDRAW, Left, y + 3, area, 1);
        y += 17;
        task(Manage, IDS_ACCT_OTHERS);
        if (Admin)
        {
            task(NewUser, IDS_ACCT_CREATE);
            if (!Side)
                ShowWindow(Link(Advanced, Words(IDS_ACCT_ADVANCED), Left, y, area), SW_SHOWNOACTIVATE);
        }
        return max(220, y + 48);
    }

    bool picture = Page == AccountPicture;
    bool name = Page == AccountName;
    bool allowed = Local && (picture ? (!Locked && Service) : name || !(Self.Flags & UF_PASSWD_CANT_CHANGE));
    UINT title = picture ? IDS_ACCT_PIC_TITLE : name ? IDS_ACCT_NAME_TITLE : IDS_ACCT_PASS_TITLE;
    UINT detail = picture ? IDS_ACCT_PIC_DESC : IDS_ACCT_NAME_DESC;
    if (picture && Locked)
        detail = IDS_ACCT_POLICY;
    else if (!Local)
    {
        if (picture)
            title = IDS_ACCT_PIC_PREVIEW;
        detail = picture ? IDS_ACCT_PICTURES : IDS_ACCT_SESSION;
    }
    else if (!allowed)
        detail = picture ? IDS_ACCT_PIC_ERROR : IDS_ACCT_PASS_DENIED;
    TitleText(Words(title), allowed && Page == AccountPassword ? Self.Display() : Words(detail).Value);
    if (picture && !Locked)
    {
        const UINT labels[] = {IDS_ACCT_DEFAULT, IDS_ACCT_GUEST, 0, 0, IDS_ACCT_CUSTOM};
        int cols = max(1, min(5, Space / 85));
        int count = 0;
        for (int i = 0; i < (int)ARRAYSIZE(Photos); ++i)
        {
            if (!Photos[i])
                continue;
            Words caption(labels[i]);
            PCWSTR label = i == 2 ? L"Orbit" : i == 3 ? L"Horizon" : caption.Value;
            Add(FirstPhoto + i, WC_BUTTONW, label, BS_OWNERDRAW | BS_NOTIFY | WS_TABSTOP,
                Left + count % cols * 85, y + count / cols * 85, 80, 80);
            ++count;
        }
        y += ((count + cols - 1) / cols) * 85 + 8;
        Link(Browse, Words(IDS_ACCT_BROWSE), Left, y, Space);
        y += 41;
    }
    else if (allowed)
    {
        const UINT fields[] = {IDS_ACCT_OLD, IDS_ACCT_NEW, IDS_ACCT_CONFIRM};
        for (int i = 0; i < (name ? 1 : 3); ++i)
        {
            int id = name ? NameEdit : OldEdit + i;
            Label(FieldLabel + i, Words(name ? IDS_ACCT_NEW_NAME : fields[i]), Left, y, Space);
            HWND edit = Add(id, WC_EDITW, name ? Self.Display() : L"", WS_TABSTOP | ES_AUTOHSCROLL |
                            (name ? 0 : ES_PASSWORD), Left, y + 25, min(314, Space), 24, WS_EX_CLIENTEDGE);
            SendMessageW(edit, EM_SETLIMITTEXT, name ? ARRAYSIZE(Self.Full) - 1 : PWLEN, 0);
            y += 60;
        }
        y += 16;
    }
    UINT action = picture ? IDS_ACCT_SAVE_PIC : name ? IDS_ACCT_SAVE_NAME : IDS_ACCT_SAVE_PASS;
    Add(Separator, WC_STATICW, L"", SS_OWNERDRAW, Left, y, Space, 1);
    y += 14;
    if (allowed)
        EnableWindow(Button(Save, Words(action), Left + Space - 242, y, 145), !picture || Chosen >= 0);
    Button(Cancel, Words(IDS_ACCT_CANCEL), Left + Space - 88, y, 88);
    return y + 56;
}

void
AccountsPage::Frame(
    _In_ HDC DC,
    _In_ RECT Area,
    _In_opt_ HBITMAP Photo)
{
    Border(DC, Area, Contrast ? GetSysColor(COLOR_WINDOWTEXT) : RGB(92, 128, 153));
    InflateRect(&Area, -1, -1);
    FillRect(DC, &Area, GetSysColorBrush(COLOR_WINDOW));
    InflateRect(&Area, -Px(3), -Px(3));
    if (!DrawSquare(DC, Photo, Area))
    {
        int size = min(Px(32), Area.right - Area.left);
        HICON icon = (HICON)LoadImageW(shell32_hInstance, MAKEINTRESOURCEW(IDI_SHELL_USER_ACCOUNTS),
                                       IMAGE_ICON, size, size, LR_SHARED);
        DrawIconEx(DC, (Area.left + Area.right - size) / 2, (Area.top + Area.bottom - size) / 2,
                   icon, size, size, 0, NULL, DI_NORMAL);
    }
}

void
AccountsPage::Draw(
    _In_ const DRAWITEMSTRUCT &Draw)
{
    int id = Draw.CtlID;
    RECT area = Draw.rcItem;
    if (id == Separator)
    {
        Fill(Draw.hDC, area, Contrast ? GetSysColor(COLOR_WINDOWTEXT) : RGB(205, 224, 237));
        return;
    }
    if (id >= FirstPhoto && id < FirstPhoto + (int)ARRAYSIZE(Photos))
    {
        Tile(Draw, Chosen == id - FirstPhoto);
        InflateRect(&area, -Px(7), -Px(7));
        Frame(Draw.hDC, area, Photos[id - FirstPhoto]);
        return;
    }
    if (id != Identity && (id < FirstUser || id >= FirstUser + Users.GetSize()))
    {
        PaintLink(Draw);
        return;
    }
    const Account &user = id == Identity ? Self : Users[id - FirstUser];
    Tile(Draw, false);
    int size = Px(id == Identity ? 76 : 60);
    int y = (area.bottom - size) / 2;
    RECT face = {Px(7), y, Px(7) + size, y + size};
    HBITMAP fallback = user.Role == IDS_ACCT_GUEST && Photos[1] ? Photos[1] : Photos[0];
    Frame(Draw.hDC, face, user.Image ? user.Image : fallback);
    area.left = face.right + Px(10);
    area.right -= Px(4);
    bool disabled = !!(user.Flags & UF_ACCOUNTDISABLE);
    Words role(user.Role);
    bool showLogin = !disabled && user.Full[0] && lstrcmpiW(user.Full, user.Login) &&
                     lstrcmpiW(role, user.Login);
    area.top = (area.bottom - Px(disabled || showLogin ? 54 : 36)) / 2;
    area.bottom = area.top + Px(18);
    Text(Draw.hDC, area, user.Display(), Font, RGB(0, 51, 102));
    OffsetRect(&area, 0, Px(18));
    Text(Draw.hDC, area, role, Font, RGB(68, 76, 86));
    if (disabled || showLogin)
    {
        OffsetRect(&area, 0, Px(18));
        Text(Draw.hDC, area, disabled ? Words(IDS_ACCT_DISABLED).Value : user.Login, Small, RGB(93, 100, 108));
    }
}

void
AccountsPage::BrowsePhoto()
{
    WCHAR path[MAX_PATH] = {}, filter[320] = {};
    LoadStringW(shell32_hInstance, IDS_ACCT_FILTER, filter, ARRAYSIZE(filter));
    StringCchCopyW(filter + lstrlenW(filter) + 1, ARRAYSIZE(filter) - lstrlenW(filter) - 1,
                   L"*.bmp;*.jpg;*.jpeg;*.gif");
    OPENFILENAMEW open = {sizeof(open)};
    open.hwndOwner = Window;
    open.lpstrFile = path;
    open.nMaxFile = ARRAYSIZE(path);
    open.lpstrFilter = filter;
    open.Flags = OFN_FILEMUSTEXIST | OFN_EXPLORER | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
    if (!GetOpenFileNameW(&open) || !IsWindow(Window))
        return;
    HBITMAP image = PhotoFromFile(path);
    if (!image)
    {
        Error(Words(IDS_ACCT_PIC_BAD));
        return;
    }
    Chosen = ARRAYSIZE(Photos) - 1;
    DeleteObject(Photos[Chosen]);
    Photos[Chosen] = image;
    Reflow();
    InvalidateRect(Window, NULL, TRUE);
}

void
AccountsPage::OpenManager(
    _In_opt_z_ PCWSTR Action)
{
    WCHAR path[MAX_PATH];
    UINT length = GetSystemDirectoryW(path, ARRAYSIZE(path));
    if (!length || length >= ARRAYSIZE(path) || !PathAppendW(path, L"usrmgr.cpl"))
        return;
    HMODULE module = LoadLibraryW(path);
    APPLET_PROC applet = module ? (APPLET_PROC)GetProcAddress(module, "CPlApplet") : NULL;
    HWND owner = GetAncestor(Window, GA_ROOT);
    bool opened = false;
    if (applet && applet(owner, CPL_INIT, 0, 0))
    {
        if (Action)
            opened = !!applet(owner, CPL_STARTWPARMSW, 0, (LPARAM)Action);
        else
        {
            applet(owner, CPL_DBLCLK, 0, 0);
            opened = true;
        }
        applet(owner, CPL_EXIT, 0, 0);
    }
    if (module)
        FreeLibrary(module);
    if (!IsWindow(Window))
        return;
    if (!opened)
    {
        Error(Words(IDS_ACCT_CPL_ERROR));
        return;
    }
    SHChangeNotify(SHCNE_EXTENDED_EVENT, SHCNF_DWORD | SHCNF_FLUSHNOWAIT, UlongToPtr(11), NULL);
    CComPtr<IShellView> view;
    if (SUCCEEDED(Browser->QueryActiveShellView(&view)) && view)
        view->Refresh();
}

bool
AccountsPage::SavePassword()
{
    WCHAR machine[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD size = ARRAYSIZE(machine);
    WCHAR fields[3][PWLEN + 1] = {};
    for (int i = 0; i < 3; ++i)
        GetDlgItemTextW(Window, OldEdit + i, fields[i], ARRAYSIZE(fields[i]));
    UINT message = 0;
    if (!fields[1][0] || wcscmp(fields[1], fields[2]))
        message = IDS_ACCT_MISMATCH;
    else if (!GetComputerNameW(machine, &size) ||
             NetUserChangePassword(machine, Self.Login, fields[0], fields[1]) != NERR_Success)
        message = IDS_ACCT_PASS_ERROR;
    SecureZeroMemory(fields, sizeof(fields));
    for (int i = 0; i < 3; ++i)
        SetDlgItemTextW(Window, OldEdit + i, L"");
    if (message)
    {
        Error(Words(message));
        SetFocus(Child(OldEdit));
    }
    return !message;
}

void
AccountsPage::SaveChanges()
{
    Account current = {};
    if (!Local || !CurrentAccount(current) || lstrcmpiW(current.Login, Self.Login))
    {
        Error(Words(IDS_ACCT_DENIED));
        return;
    }
    if (Page == AccountPicture)
    {
        if (LockedPicture() || !Service || Chosen < 0 || Chosen >= (int)ARRAYSIZE(Photos) ||
            !Photos[Chosen] || FAILED(WritePhoto(Service, Self.Login, Chosen ? Photos[Chosen] : NULL)))
        {
            Error(Words(IDS_ACCT_PIC_ERROR));
            return;
        }
    }
    else if (Page == AccountName)
    {
        WCHAR display[ARRAYSIZE(Self.Full)];
        GetDlgItemTextW(Window, NameEdit, display, ARRAYSIZE(display));
        StrTrimW(display, L" \t");
        if (!display[0])
        {
            Error(Words(IDS_ACCT_MISSING));
            SetFocus(Child(NameEdit));
            return;
        }
        USER_INFO_1011 info = {display};
        NET_API_STATUS status = NetUserSetInfo(NULL, Self.Login, 1011, (LPBYTE)&info, NULL);
        if (status != NERR_Success)
        {
            Error(Words(status == ERROR_ACCESS_DENIED ? IDS_ACCT_DENIED : IDS_ACCT_NAME_ERROR));
            return;
        }
    }
    else if (Page != AccountPassword || (current.Flags & UF_PASSWD_CANT_CHANGE) || !SavePassword())
        return;
    SHChangeNotify(SHCNE_EXTENDED_EVENT, SHCNF_DWORD | SHCNF_FLUSHNOWAIT, UlongToPtr(11), NULL);
    Go(AccountsHome);
}

void
AccountsPage::Select(
    _In_ int Id,
    _In_ int Code)
{
    if (Code != BN_CLICKED)
        return;
    if (Id >= FirstPhoto && Id < FirstPhoto + (int)ARRAYSIZE(Photos))
    {
        if (Chosen >= 0)
            InvalidateRect(Child(FirstPhoto + Chosen), NULL, FALSE);
        Chosen = Id - FirstPhoto;
        InvalidateRect(Child(Id), NULL, FALSE);
        if (Child(Save))
            EnableWindow(Child(Save), TRUE);
        return;
    }
    if (Id == Properties || (Id >= FirstUser && Id < FirstUser + Users.GetSize()))
    {
        PCWSTR login = Id == Properties ? Self.Login : Users[Id - FirstUser].Login;
        if (Id != Properties && Local && !lstrcmpiW(Self.Login, login))
            Go(AccountsHome);
        else if (Admin)
        {
            WCHAR action[UNLEN + 6];
            StringCchPrintfW(action, ARRAYSIZE(action), L"User:%s", login);
            OpenManager(action);
        }
        return;
    }
    switch (Id)
    {
        case ReturnHome:
        case Cancel: Go(AccountsHome); break;
        case Manage: Go(AccountList); break;
        case ChangeName: Go(AccountName); break;
        case ChangePassword: Go(AccountPassword); break;
        case Identity:
        case ChangePicture: Go(AccountPicture); break;
        case Browse: BrowsePhoto(); break;
        case Save: SaveChanges(); break;
        case Advanced:
        case NewUser:
            if (Admin)
                OpenManager(Id == NewUser ? L"Create" : NULL);
            break;
    }
}
}

DesktopPage *
NewAccountsPage()
{
    return new AccountsPage();
}
}

