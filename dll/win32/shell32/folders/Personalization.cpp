#include <precomp.h>
#include "DesktopPages.h"

namespace Panel
{
namespace
{
const WCHAR DesktopKey[] = L"Control Panel\\Desktop";
const WCHAR SlideKey[] = L"Control Panel\\Personalization\\Desktop Slideshow";
const WCHAR DwmKey[] = L"Software\\Microsoft\\Windows\\DWM";
const WCHAR ThemeKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\ThemeManager";
const WCHAR RunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
const DWORD DefaultColor = 0x45409EFE;
const DWORD Colors[] =
{
    0x409EFE, 0x28778C, 0x3195A2, 0x5E9C39, 0xB29C39, 0xE48B35, 0xB84635, 0xC76894,
    0x9A68BC, 0x675BAA, 0x425488, 0x68533C, 0x978276, 0xA0A9B0, 0x546777, 0x263344
};
const PCWSTR ColorNames[] =
{
    L"Orbit", L"Lagoon", L"Teal", L"Leaf", L"Gold", L"Tangerine", L"Ruby", L"Rose",
    L"Lilac", L"Iris", L"Midnight", L"Coffee", L"Sand", L"Silver", L"Slate", L"Graphite"
};
const int Positions[] = {10, 6, 2, 0, 0};
const int Intervals[] = {10000, 30000, 60000, 300000, 900000, 1800000, 3600000, 86400000};
enum { ThemeStart = 100, PhotoStart = 200, ColorStart = 300, BrowsePictures = 400,
       Intensity, Transparency, CustomColor, Swatch, GroupName, Position, Interval, IntervalLabel,
       PositionLabel, SelectAll, ClearAll, IntensityLabel, PictureLabel, PreviewStart = 450 };

DWORD
ReadNumber(
    _In_z_ PCWSTR Key,
    _In_z_ PCWSTR Name,
    _In_ DWORD Fallback)
{
    DWORD value, size = sizeof(value), type;
    return SHGetValueW(HKEY_CURRENT_USER, Key, Name, &type, &value, &size) == ERROR_SUCCESS &&
           type == REG_DWORD && size == sizeof(value) ? value : Fallback;
}

bool
WriteNumber(
    _In_z_ PCWSTR Key,
    _In_z_ PCWSTR Name,
    _In_ DWORD Value)
{
    return SHSetValueW(HKEY_CURRENT_USER, Key, Name, REG_DWORD, &Value, sizeof(Value)) == ERROR_SUCCESS;
}

bool
WriteText(
    _In_z_ PCWSTR Key, _In_z_ PCWSTR Name, _In_z_ PCWSTR Value)
{
    return SHSetValueW(HKEY_CURRENT_USER, Key, Name, REG_SZ, Value,
                       (lstrlenW(Value) + 1) * sizeof(WCHAR)) == ERROR_SUCCESS;
}

void
ReadText(
    _In_z_ PCWSTR Key, _In_z_ PCWSTR Name, _Out_writes_(MAX_PATH) PWSTR Text)
{
    DWORD size = MAX_PATH * sizeof(WCHAR), type;
    if (SHGetValueW(HKEY_CURRENT_USER, Key, Name, &type, Text, &size) != ERROR_SUCCESS ||
        (type != REG_SZ && type != REG_EXPAND_SZ))
        Text[0] = 0;
    Text[MAX_PATH - 1] = 0;
}

COLORREF
SwapColors(
    _In_ DWORD Color)
{
    return RGB(GetBValue(Color), GetGValue(Color), GetRValue(Color));
}

bool
ChangeColor(
    _In_ DWORD Argb, _In_ bool Preview)
{
    struct Parameters
    {
        DWORD Color, Glow, Balance, GlowBalance, Blur, Enabled, Attribute;
    };
    Parameters values = {Argb, 0, 27, 0, 73, 1, 0};
    HMODULE module = LoadLibraryW(L"dwmapi.dll");
    HRESULT result = E_FAIL;
    if (module)
    {
        typedef HRESULT (WINAPI *Read)(Parameters *);
        typedef HRESULT (WINAPI *Write)(const Parameters *, BOOL);
        Read get = (Read)GetProcAddress(module, "DwmpGetColorizationParameters");
        Write set = (Write)GetProcAddress(module, "DwmpSetColorizationParameters");
        Parameters current;
        if (get && SUCCEEDED(get(&current)))
            values = current;
        values.Color = Argb;
        if (set && FindWindowW(L"Dwm", NULL))
            result = set(&values, TRUE);
        FreeLibrary(module);
    }
    if (Preview)
        return SUCCEEDED(result);
    if (FAILED(result) && FindWindowW(L"Dwm", NULL))
        return false;
    if (!WriteNumber(DwmKey, L"ColorizationColor", Argb) ||
        !WriteNumber(DwmKey, L"ColorizationOpaqueBlend", (Argb >> 24) == 255))
        return false;
    SendNotifyMessageW(HWND_BROADCAST, WM_DWMCOLORIZATIONCOLORCHANGED, Argb, (Argb >> 24) == 255);
    return true;
}

bool
SetComposition(
    _In_ bool Glass)
{
    HWND dwm = FindWindowW(L"Dwm", NULL);
    if (Glass != !!dwm)
    {
        HANDLE process;
        if (!Glass)
        {
            DWORD pid = 0;
            GetWindowThreadProcessId(dwm, &pid);
            process = OpenProcess(SYNCHRONIZE, FALSE, pid);
            if (!process)
                return false;
            if (!PostMessageW(dwm, WM_CLOSE, 0, 0))
            {
                CloseHandle(process);
                return false;
            }
        }
        else
        {
            WCHAR path[MAX_PATH];
            if (!GetSystemDirectoryW(path, ARRAYSIZE(path)) || !PathAppendW(path, L"dwm.exe"))
                return false;
            STARTUPINFOW startup = {sizeof(startup)};
            PROCESS_INFORMATION info = {};
            if (!CreateProcessW(path, NULL, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &info))
                return false;
            CloseHandle(info.hThread);
            process = info.hProcess;
        }
        /* The notification window disappears before the compositor releases its display. */
        DWORD start = GetTickCount();
        bool ready = false;
        while (GetTickCount() - start < 20000)
        {
            DWORD state = MsgWaitForMultipleObjects(1, &process, FALSE, 50, QS_SENDMESSAGE);
            if (state == WAIT_OBJECT_0 || state == WAIT_FAILED)
            {
                ready = !Glass && state == WAIT_OBJECT_0;
                break;
            }
            if (state == WAIT_OBJECT_0 + 1)
            {
                MSG msg;
                PeekMessageW(&msg, NULL, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
            }
            if (Glass && FindWindowW(L"Dwm", NULL))
            {
                ready = true;
                break;
            }
        }
        CloseHandle(process);
        if (!ready)
            return false;
        if (!Glass)
            RedrawWindow(NULL, NULL, NULL, RDW_FRAME | RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN);
    }
    WCHAR run[MAX_PATH];
    ReadText(RunKey, L"DWM", run);
    if (Glass)
    {
        const WCHAR cmd[] = L"%SystemRoot%\\system32\\dwm.exe";
        return SHSetValueW(HKEY_CURRENT_USER, RunKey, L"DWM", REG_EXPAND_SZ, cmd, sizeof(cmd)) == ERROR_SUCCESS;
    }
    if (run[0] && !lstrcmpiW(PathFindFileNameW(run), L"dwm.exe"))
        return SHDeleteValueW(HKEY_CURRENT_USER, RunKey, L"DWM") == ERROR_SUCCESS;
    return true;
}

bool
ThemeDirectory(
    _Out_writes_(MAX_PATH) PWSTR Path)
{
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA | CSIDL_FLAG_CREATE, NULL, 0, Path)) ||
        !PathAppendW(Path, L"ReactOS\\Themes"))
        return false;
    return PathIsDirectoryW(Path) || SHCreateDirectoryExW(NULL, Path, NULL) == ERROR_SUCCESS;
}

bool
WallpaperFile(
    _In_z_ PCWSTR Source,
    _Out_writes_(MAX_PATH) PWSTR Path)
{
    if (!lstrcmpiW(PathFindExtensionW(Source), L".bmp"))
        return SUCCEEDED(StringCchCopyW(Path, MAX_PATH, Source));
    WCHAR folder[MAX_PATH];
    if (!ThemeDirectory(folder))
        return false;
    HBITMAP image = Picture(Source, 0, 0);
    if (!image)
        return false;
    BITMAP bm = {};
    GetObjectW(image, sizeof(bm), &bm);
    BITMAPINFO info = {};
    BITMAPINFOHEADER &header = info.bmiHeader;
    header.biSize = sizeof(header);
    header.biWidth = bm.bmWidth;
    header.biHeight = bm.bmHeight;
    header.biPlanes = 1;
    header.biBitCount = 24;
    ULONGLONG size = ((3ull * bm.bmWidth + 3) & ~3ull) * bm.bmHeight;
    bool ok = false;
    if (size && size <= 256 * 1024 * 1024)
    {
        DWORD bytes = (DWORD)size;
        CComHeapPtr<BYTE> bits;
        HDC dc = GetDC(NULL);
        if (bits.Allocate(bytes) && GetDIBits(dc, image, 0, bm.bmHeight, bits, &info, DIB_RGB_COLORS) == bm.bmHeight &&
            GetTempFileNameW(folder, L"ROS", 0, Path))
        {
            BITMAPFILEHEADER file = {};
            file.bfType = 0x4d42;
            file.bfOffBits = sizeof(file) + sizeof(header);
            file.bfSize = file.bfOffBits + bytes;
            HANDLE out = CreateFileW(Path, GENERIC_WRITE, 0, NULL, TRUNCATE_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
            if (out != INVALID_HANDLE_VALUE)
            {
                DWORD written;
                ok = WriteFile(out, &file, sizeof(file), &written, NULL) && written == sizeof(file) &&
                     WriteFile(out, &header, sizeof(header), &written, NULL) && written == sizeof(header) &&
                     WriteFile(out, bits, bytes, &written, NULL) && written == bytes;
                CloseHandle(out);
            }
            if (ok)
            {
                WCHAR bitmap[MAX_PATH];
                ok = SUCCEEDED(StringCchPrintfW(bitmap, MAX_PATH, L"%s.bmp", Path)) && MoveFileW(Path, bitmap);
                if (ok)
                    StringCchCopyW(Path, MAX_PATH, bitmap);
            }
            if (!ok)
                DeleteFileW(Path);
        }
        ReleaseDC(NULL, dc);
    }
    DeleteObject(image);
    return ok;
}

void
Blit(
    _In_ HDC DC, _In_ RECT Area, _In_opt_ HBITMAP Picture)
{
    BITMAP bm;
    if (!Picture || !GetObjectW(Picture, sizeof(bm), &bm))
    {
        FillRect(DC, &Area, GetSysColorBrush(COLOR_DESKTOP));
        return;
    }
    HDC memory = CreateCompatibleDC(DC);
    HGDIOBJ old = SelectObject(memory, Picture);
    SetStretchBltMode(DC, HALFTONE);
    SetBrushOrgEx(DC, 0, 0, NULL);
    StretchBlt(DC, Area.left, Area.top, Area.right - Area.left, Area.bottom - Area.top,
               memory, 0, 0, bm.bmWidth, bm.bmHeight, SRCCOPY);
    SelectObject(memory, old);
    DeleteDC(memory);
}

const WCHAR SessionThemes[] = L"Software\\ReactOS\\Explorer\\SessionThemes";

struct ThemeProfile
{
    WCHAR Path[MAX_PATH];
    bool Session;

    void Read(_In_z_ PCWSTR Section, _In_z_ PCWSTR Key, _Out_writes_(MAX_PATH) PWSTR Value) const
    {
        if (Session)
            ReadText(Path, Key, Value);
        else
            GetPrivateProfileStringW(Section, Key, L"", Value, MAX_PATH, Path);
    }

    DWORD Number(_In_z_ PCWSTR Section, _In_z_ PCWSTR Key, _In_ DWORD Default) const
    {
        WCHAR value[MAX_PATH];
        Read(Section, Key, value);
        return *value ? wcstoul(value, NULL, 0) : Default;
    }

    bool Write(_In_z_ PCWSTR Section, _In_z_ PCWSTR Key, _In_z_ PCWSTR Value) const
    {
        if (Session)
            return WriteText(Path, Key, Value);
        return !!WritePrivateProfileStringW(Section, Key, Value, Path);
    }
};

struct Style
{
    WCHAR Name[96], File[MAX_PATH], Background[MAX_PATH];
    ThemeProfile Profile;
    bool Glass, Saved;
    DWORD Color;
    int Position;
    HBITMAP Preview;
};

struct Photo
{
    WCHAR File[MAX_PATH];
    HBITMAP Preview;
    bool Checked;
};

INT_PTR
CALLBACK
NameDialog(
    _In_ HWND Dialog, _In_ UINT Msg, _In_ WPARAM Param, _In_ LPARAM Data)
{
    if (Msg == WM_INITDIALOG)
    {
        SetWindowLongPtrW(Dialog, DWLP_USER, Data);
        SendDlgItemMessageW(Dialog, IDC_DESKTOP_NAME, EM_SETLIMITTEXT, 65, 0);
        return TRUE;
    }
    if (Msg != WM_COMMAND)
        return FALSE;
    if (LOWORD(Param) == IDOK)
    {
        PWSTR name = (PWSTR)GetWindowLongPtrW(Dialog, DWLP_USER);
        GetDlgItemTextW(Dialog, IDC_DESKTOP_NAME, name, 66);
        StrTrimW(name, L" .\t");
        if (!name[0] || wcspbrk(name, L"\\/:*?\"<>|"))
        {
            MessageBoxW(Dialog, L"Enter a valid file name.", L"Save theme", MB_ICONWARNING);
            return TRUE;
        }
        EndDialog(Dialog, IDOK);
        return TRUE;
    }
    if (LOWORD(Param) == IDCANCEL)
        EndDialog(Dialog, IDCANCEL);
    return TRUE;
}

class PersonalPage : public DesktopPage
{
    Style Styles[32] = {};
    Photo Pictures[64] = {};
    int Count = 0, Selected = -1, CurrentPosition = 0;
    DWORD Original = 0, Color = 0;
    bool Live = false;
    WCHAR Current[MAX_PATH] = {}, Background[MAX_PATH] = {};
    HBITMAP Desktop = NULL;

    void Load() override;
    int Layout() override;
    void Draw(_In_ const DRAWITEMSTRUCT &Draw) override;
    LRESULT CustomDraw(_In_ const NMCUSTOMDRAW &Draw) override;
    void Select(_In_ int Id, _In_ int Code) override;
    void Update(_In_ UINT Msg, _In_ WPARAM Param, _In_ LPARAM Data) override;
    void AddStyle(_In_z_ PCWSTR Name, _In_z_ PCWSTR File, _In_ bool Glass);
    void AddPhoto(_In_z_ PCWSTR Path, _In_ bool Mark);
    void LoadStyle(_In_ int Installed, _In_z_ PCWSTR Name, _In_ const ThemeProfile &Profile);
    bool RestorePictures(_In_ const Style &Item);
    void SaveStyle();
    void Browse();
    void ApplyStyle(_In_ int Index);
    bool ApplyPictures();
    void Preview();
    void Miniature(_In_ HDC DC, _In_ RECT Area, _In_ const Style &Item);
public:
    ~PersonalPage()
    {
        for (auto &item : Styles)
            DeleteObject(item.Preview);
        for (auto &item : Pictures)
            DeleteObject(item.Preview);
        DeleteObject(Desktop);
    }
};

void
PersonalPage::AddStyle(
    _In_z_ PCWSTR Name,
    _In_z_ PCWSTR File,
    _In_ bool Glass)
{
    if (Count >= ARRAYSIZE(Styles))
        return;
    Style &item = Styles[Count];
    StringCchPrintfW(item.Name, ARRAYSIZE(item.Name), L"%s%s", Name,
                     !lstrcmpiW(Name, L"Orbit") ? Glass ? L" Glass" : L" Basic" : L"");
    StringCchCopyW(item.File, MAX_PATH, File);
    WCHAR root[MAX_PATH];
    GetWindowsDirectoryW(root, MAX_PATH);
    StringCchPrintfW(item.Background, MAX_PATH, L"%s\\Web\\Wallpaper\\%s.bmp", root, Name);
    if (!PathFileExistsW(item.Background))
        StringCchCopyW(item.Background, MAX_PATH, Background);
    item.Color = Color;
    item.Glass = Glass;
    item.Position = 0;
    if (!lstrcmpiW(File, Current) && Glass == !!FindWindowW(L"Dwm", NULL))
        Selected = Count;
    item.Preview = Picture(Selected == Count ? Background : item.Background, 192, 120);
    ++Count;
}

void
PersonalPage::AddPhoto(
    _In_z_ PCWSTR Path,
    _In_ bool Mark)
{
    if (!Path[0])
        return;
    for (int i = 0; i < Count; ++i)
    {
        if (!lstrcmpiW(Path, Pictures[i].File))
        {
            Pictures[i].Checked |= Mark;
            return;
        }
    }
    if (Count >= ARRAYSIZE(Pictures))
        return;
    Photo &item = Pictures[Count];
    item.Preview = Picture(Path, 192, 120);
    if (!item.Preview)
        return;
    StringCchCopyW(item.File, MAX_PATH, Path);
    item.Checked = Mark;
    ++Count;
}

void
PersonalPage::LoadStyle(
    _In_ int Installed, _In_z_ PCWSTR Name, _In_ const ThemeProfile &Profile)
{
    WCHAR file[MAX_PATH];
    Profile.Read(L"VisualStyles", L"Path", file);
    for (int i = 0; i < Installed && Count < ARRAYSIZE(Styles); ++i)
    {
        if (lstrcmpiW(file, Styles[i].File))
            continue;
        Style &item = Styles[Count];
        item.Saved = true;
        item.Profile = Profile;
        StringCchCopyW(item.File, MAX_PATH, file);
        StringCchCopyW(item.Name, ARRAYSIZE(item.Name), Name);
        Profile.Read(DesktopKey, L"Wallpaper", item.Background);
        item.Position = Profile.Number(L"Orbit", L"Position", 0);
        if ((UINT)item.Position >= ARRAYSIZE(Positions))
            item.Position = 0;
        item.Glass = !!Profile.Number(L"VisualStyles", L"Composition", 0);
        item.Color = Profile.Number(L"VisualStyles", L"ColorizationColor", DefaultColor);
        item.Preview = Picture(item.Background, 192, 120);
        if (!lstrcmpiW(Current, file) && !lstrcmpiW(Background, item.Background) &&
            item.Color == Color && item.Glass == !!FindWindowW(L"Dwm", NULL) && item.Position == CurrentPosition)
            Selected = Count;
        ++Count;
        return;
    }
}

void
PersonalPage::Load()
{
    WCHAR file[MAX_PATH], root[MAX_PATH], path[MAX_PATH], value[MAX_PATH];
    ReadText(ThemeKey, L"DllName", file);
    ExpandEnvironmentStringsW(file, Current, MAX_PATH);
    SystemParametersInfoW(SPI_GETDESKWALLPAPER, MAX_PATH, Background, 0);
    if (!*Background)
        ReadText(DesktopKey, L"Wallpaper", Background);
    ReadText(DesktopKey, L"WallpaperStyle", value);
    CurrentPosition = 0;
    for (int i = 0; i < 4; ++i)
        if (_wtoi(value) == Positions[i])
            CurrentPosition = i;
    ReadText(DesktopKey, L"TileWallpaper", value);
    if (_wtoi(value))
        CurrentPosition = 4;
    Original = Color = ReadNumber(DwmKey, L"ColorizationColor", DefaultColor);
    Desktop = Picture(Background, 192, 120);
    if (Page == WindowColor)
    {
        SendMessageW(Child(Intensity), TBM_SETRANGE, TRUE, MAKELONG(0, 254));
        SendMessageW(Child(Intensity), TBM_SETPOS, TRUE, min(254u, Color >> 24));
        CheckDlgButton(Window, Transparency, (Color >> 24) == 255 ? BST_UNCHECKED : BST_CHECKED);
        EnableWindow(Child(Intensity), (Color >> 24) != 255);
        return;
    }

    GetWindowsDirectoryW(root, MAX_PATH);
    WIN32_FIND_DATAW data;
    if (Page == Wallpaper)
    {
        PCWSTR positions[] = {L"Fill", L"Fit", L"Stretch", L"Center", L"Tile"};
        PCWSTR times[] = {L"10 seconds", L"30 seconds", L"1 minute", L"5 minutes",
                          L"15 minutes", L"30 minutes", L"1 hour", L"1 day"};
        for (PCWSTR name : positions)
            SendMessageW(Child(Position), CB_ADDSTRING, 0, (LPARAM)name);
        SendMessageW(Child(Position), CB_SETCURSEL, CurrentPosition, 0);
        int interval = ReadNumber(SlideKey, L"Interval", 1800000);
        for (int i = 0; i < ARRAYSIZE(times); ++i)
        {
            SendMessageW(Child(Interval), CB_ADDSTRING, 0, (LPARAM)times[i]);
            if (interval == Intervals[i])
                SendMessageW(Child(Interval), CB_SETCURSEL, i, 0);
        }
        AddPhoto(Background, true);
        DWORD count = min(64u, ReadNumber(SlideKey, L"OrbitCount", 0));
        for (DWORD i = 0; i < count; ++i)
        {
            StringCchPrintfW(file, MAX_PATH, L"OrbitPicture%lu", i);
            ReadText(SlideKey, file, path);
            AddPhoto(path, true);
        }
        PathAppendW(root, L"Web\\Wallpaper");
        PathCombineW(file, root, L"*");
        HANDLE find = FindFirstFileW(file, &data);
        if (find != INVALID_HANDLE_VALUE)
        {
            do
            {
                PCWSTR ext = PathFindExtensionW(data.cFileName);
                if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
                    (!lstrcmpiW(ext, L".bmp") || !lstrcmpiW(ext, L".jpg") || !lstrcmpiW(ext, L".jpeg")) &&
                    PathCombineW(path, root, data.cFileName))
                    AddPhoto(path, false);
            } while (FindNextFileW(find, &data));
            FindClose(find);
        }
        return;
    }
    PathAppendW(root, L"Resources\\Themes");
    PathCombineW(file, root, L"Orbit\\Orbit.msstyles");
    if (PathFileExistsW(file))
    {
        AddStyle(L"Orbit", file, false);
        AddStyle(L"Orbit", file, true);
    }
    PathCombineW(file, root, L"*");
    HANDLE find = FindFirstFileW(file, &data);
    if (find != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || data.cFileName[0] == L'.' ||
                !lstrcmpiW(data.cFileName, L"Orbit"))
                continue;
            if (SUCCEEDED(StringCchPrintfW(path, MAX_PATH, L"%s\\%s\\%s.msstyles",
                                          root, data.cFileName, data.cFileName)) && PathFileExistsW(path))
                AddStyle(data.cFileName, path, !!FindWindowW(L"Dwm", NULL));
        } while (FindNextFileW(find, &data));
        FindClose(find);
    }
    int installed = Count;
    ThemeProfile profile = {};
    if (ThemeDirectory(root))
    {
        PathCombineW(file, root, L"*.theme");
        find = FindFirstFileW(file, &data);
        if (find != INVALID_HANDLE_VALUE)
        {
            do
            {
                if (!PathCombineW(profile.Path, root, data.cFileName))
                    continue;
                PathRemoveExtensionW(data.cFileName);
                LoadStyle(installed, data.cFileName, profile);
            } while (Count < ARRAYSIZE(Styles) && FindNextFileW(find, &data));
            FindClose(find);
        }
    }
    HKEY key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, SessionThemes, 0, KEY_ENUMERATE_SUB_KEYS, &key) != ERROR_SUCCESS)
        return;
    profile.Session = true;
    for (DWORD i = 0; Count < ARRAYSIZE(Styles); ++i)
    {
        DWORD size = ARRAYSIZE(file);
        if (RegEnumKeyExW(key, i, file, &size, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;
        if (SUCCEEDED(StringCchPrintfW(profile.Path, MAX_PATH, L"%s\\%s", SessionThemes, file)))
            LoadStyle(installed, file, profile);
    }
    RegCloseKey(key);
}

int
PersonalPage::Layout()
{
    int x = Left, w = Space;
    if (Page == Personalize)
    {
        TitleText(L"Change the visuals and sounds on your computer",
                  L"Click a theme to apply it. You can change each setting below.");
        Label(GroupName, L"Installed themes", x, 82, w - 110);
        Button(Save, L"Save theme", x + w - 102, 80, 102);
        int cols = max(1, min(4, w / 151)), stride = w / cols;
        for (int i = 0; i < Count; ++i)
            Add(ThemeStart + i, WC_BUTTONW, Styles[i].Name, BS_OWNERDRAW | BS_NOTIFY | WS_TABSTOP,
                x + i % cols * stride, 117 + i / cols * 125, stride - 6, 120);
        int y = max(273, 131 + (Count + cols - 1) / cols * 125);
        Label(Footnote, L"Personalize this theme", x, y, w);
        const int ids[] = {GoBackground, GoColor, GoSound, GoSaver};
        const PCWSTR names[] = {L"Desktop Background", L"Window Color", L"Sounds", L"Screen Saver"};
        int actions = w >= 480 ? 4 : 2;
        for (int i = 0; i < 4; ++i)
        {
            HWND button = Add(PreviewStart + i, WC_BUTTONW, names[i], BS_OWNERDRAW | BS_NOTIFY | WS_TABSTOP,
                              x + i % actions * (w / actions), y + 34 + i / actions * 88, w / actions - 2, 85);
            EnableWindow(button, ids[i] == GoBackground ? PageAllowed(Wallpaper) :
                                 ids[i] == GoColor ? PageAllowed(WindowColor) :
                                 ids[i] != GoSaver || !SHRestricted(REST_NODISPSCREENSAVEPG));
        }
        Label(Status, L"", x, y + 43 + 352 / actions, w);
        return y + 78 + 352 / actions;
    }
    int y;
    if (Page == Wallpaper)
    {
        TitleText(L"Choose your desktop background", L"Select one picture, or select several to create a slide show.");
        Button(BrowsePictures, L"Browse...", x, 81, 94);
        Button(SelectAll, L"Select all", x + w - 196, 81, 92);
        Button(ClearAll, L"Clear all", x + w - 98, 81, 98);
        int cols = max(1, w / 126), stride = w / cols;
        for (int i = 0; i < Count; ++i)
            Add(PhotoStart + i, WC_BUTTONW, PathFindFileNameW(Pictures[i].File), BS_OWNERDRAW | BS_NOTIFY | WS_TABSTOP,
                x + i % cols * stride, 121 + i / cols * 102, stride - 5, 98);
        y = max(269, 138 + (Count + cols - 1) / cols * 102);
        Label(PositionLabel, L"Picture position", x, y, w / 2);
        Combo(Position, x, y + 25, w / 2 - 18);
        Label(IntervalLabel, L"Change picture every", x + w / 2, y, w / 2);
        Combo(Interval, x + w / 2, y + 25, w / 2 - 12);
        int checked = 0;
        for (int i = 0; i < Count; ++i)
            checked += Pictures[i].Checked;
        EnableWindow(Child(Interval), checked > 1);
        EnableWindow(Child(IntervalLabel), checked > 1);
        y += 79;
    }
    else
    {
        TitleText(L"Change the color of your window borders",
                  FindWindowW(L"Dwm", NULL) ? L"Choose a color and adjust its intensity." :
                  L"These colors apply when desktop composition is enabled.");
        int cols = w >= 440 ? 8 : 4, stride = min(w / cols, 70);
        for (int i = 0; i < ARRAYSIZE(Colors); ++i)
            Add(ColorStart + i, WC_BUTTONW, ColorNames[i], BS_OWNERDRAW | BS_NOTIFY | WS_TABSTOP,
                x + i % cols * stride, 88 + i / cols * 53, stride - 4, 49);
        y = 106 + 848 / cols;
        Add(Transparency, WC_BUTTONW, L"Enable transparency", BS_AUTOCHECKBOX | WS_TABSTOP,
            x, y, 180, 23);
        Label(IntensityLabel, L"Color intensity", x, y + 33, 105);
        Add(Intensity, TRACKBAR_CLASSW, L"", TBS_NOTICKS | WS_TABSTOP, x + 103, y + 33, w - 110, 30);
        Button(CustomColor, L"Custom color...", x, y + 83, 127);
        Add(Swatch, WC_STATICW, L"", SS_OWNERDRAW, x + 138, y + 82, w - 145, 27);
        y += 141;
    }
    Button(Save, L"Save changes", x + w - 213, y, 111);
    Button(Cancel, L"Cancel", x + w - 94, y, 94);
    return y + 44;
}

void
PersonalPage::Miniature(
    _In_ HDC DC, _In_ RECT Area, _In_ const Style &Item)
{
    Blit(DC, Area, Item.Preview);
    Border(DC, Area, RGB(93, 121, 142));
    int w = Area.right - Area.left, h = Area.bottom - Area.top;
    for (int i = 0; i < 2; ++i)
    {
        int x = Area.left + w * (13 + 17 * i) / 100, y = Area.top + h * (15 + 20 * i) / 100;
        RECT r = {x, y, x + w * 58 / 100, y + h / 2};
        COLORREF tint = Item.Glass ? SwapColors(Item.Color) : RGB(146, 188, 210);
        if (!Item.Glass && lstrcmpiW(PathFindFileNameW(Item.File), L"Orbit.msstyles"))
            tint = RGB(195, 206, 221);
        Fill(DC, r, tint);
        Border(DC, r, RGB(41, 78, 102));
        if (Item.Glass)
        {
            for (int k = 0; k < 6; ++k)
                Fill(DC, {x + Px(2), y + Px(1 + k), r.right - Px(2), y + Px(2 + k)},
                     RGB((GetRValue(tint) + 255 - 15 * k) / 2, (GetGValue(tint) + 255 - 10 * k) / 2, GetBValue(tint)));
        }
        Fill(DC, {r.left + Px(2), r.top + Px(8), r.right - Px(2), r.bottom - Px(2)}, RGB(249, 251, 253));
        if (i)
        {
            Fill(DC, {r.right - Px(13), y + Px(2), r.right - Px(3), y + Px(6)}, RGB(190, 61, 43));
            Fill(DC, {x + Px(3), y + Px(9), x + w / 7, r.bottom - Px(3)}, RGB(224, 236, 246));
        }
    }
}

LRESULT
PersonalPage::CustomDraw(
    _In_ const NMCUSTOMDRAW &Draw)
{
    if (Contrast || Draw.hdr.idFrom != Intensity)
        return CDRF_DODEFAULT;
    if (Draw.dwDrawStage == CDDS_PREPAINT)
        return CDRF_NOTIFYITEMDRAW;
    if (Draw.dwDrawStage != CDDS_ITEMPREPAINT)
        return CDRF_DODEFAULT;

    HDC dc = Draw.hdc;
    RECT r = Draw.rc;
    BOOL enabled = IsWindowEnabled(Draw.hdr.hwndFrom);
    COLORREF edge = enabled ? RGB(99, 136, 162) : RGB(182, 192, 197);
    COLORREF previous = GetDCBrushColor(dc);
    if (Draw.dwItemSpec == TBCD_CHANNEL)
    {
        Fill(dc, r, RGB(225, 234, 241));
        Border(dc, r, edge);
    }
    else if (Draw.dwItemSpec == TBCD_THUMB)
    {
        Fill(dc, r, enabled ? RGB(125, 193, 228) : RGB(229, 234, 237));
        RECT upper = r;
        upper.bottom = (r.top + r.bottom) / 2;
        Fill(dc, upper, RGB(234, 248, 255));
        Border(dc, r, Draw.uItemState & CDIS_HOT ? RGB(0, 95, 158) : edge);
        InflateRect(&r, -1, -1);
        Border(dc, r, RGB(255, 255, 255));
    }
    else
        return CDRF_DODEFAULT;
    SetDCBrushColor(dc, previous);
    return CDRF_SKIPDEFAULT;
}

void
PersonalPage::Draw(
    _In_ const DRAWITEMSTRUCT &Draw)
{
    HDC dc = Draw.hDC;
    RECT r = Draw.rcItem;
    int id = Draw.CtlID;
    if (id == Swatch || (id >= ColorStart && id < ColorStart + ARRAYSIZE(Colors)))
    {
        DWORD value = id == Swatch ? Color : Colors[id - ColorStart];
        Tile(Draw, id != Swatch && (Color & 0xffffff) == value);
        InflateRect(&r, -Px(6), -Px(5));
        COLORREF tint = SwapColors(value);
        Fill(dc, r, tint);
        RECT top = r;
        top.bottom = (r.top + r.bottom) / 2;
        Fill(dc, top, RGB((GetRValue(tint) * 2 + 255) / 3, (GetGValue(tint) * 2 + 255) / 3,
                          (GetBValue(tint) * 2 + 255) / 3));
        Border(dc, r, RGB(82, 110, 130));
        return;
    }
    int center = r.right / 2;
    PCWSTR label;
    if (id >= PreviewStart && id < PreviewStart + 4)
    {
        Tile(Draw, false);
        if (id == PreviewStart)
        {
            RECT pic = {center - Px(32), Px(13), center + Px(32), Px(53)};
            Blit(dc, pic, Desktop);
            Border(dc, pic, RGB(80, 97, 114));
        }
        else if (id == PreviewStart + 1)
        {
            for (int i = 0; i < 3; ++i)
            {
                RECT swatch = {center - Px(30) + i * Px(11), Px(11 + 6 * i),
                               center + Px(8) + i * Px(11), Px(40 + 6 * i)};
                Fill(dc, swatch, i == 0 ? RGB(198, 225, 244) : i == 1 ? RGB(122, 184, 216) : SwapColors(Color));
                Border(dc, swatch, RGB(78, 111, 146));
            }
        }
        else
        {
            int icon = id == PreviewStart + 2 ? IDI_SHELL_MUSIC_FILE : IDI_SHELL_DISPLAY;
            HICON image = (HICON)LoadImageW(shell32_hInstance, MAKEINTRESOURCEW(icon), IMAGE_ICON, Px(40), Px(40), LR_SHARED);
            DrawIconEx(dc, center - Px(20), Px(13), image, Px(40), Px(40), 0, NULL, DI_NORMAL);
        }
        WCHAR text[80];
        GetWindowTextW(Draw.hwndItem, text, ARRAYSIZE(text));
        r.top = Px(55);
        Text(dc, r, text, Font, IsWindowEnabled(Draw.hwndItem) ? RGB(0, 102, 170) : GetSysColor(COLOR_GRAYTEXT), DT_CENTER);
        return;
    }
    if (id >= ThemeStart && id < ThemeStart + Count)
    {
        const Style &item = Styles[id - ThemeStart];
        Tile(Draw, Selected == id - ThemeStart);
        int half = min(Px(72), center - Px(7));
        Miniature(dc, {center - half, Px(8), center + half, Px(92)}, item);
        label = item.Name;
    }
    else if (id >= PhotoStart && id < PhotoStart + Count)
    {
        const Photo &item = Pictures[id - PhotoStart];
        Tile(Draw, item.Checked);
        RECT pic = {Px(8), Px(7), r.right - Px(8), r.bottom - Px(23)};
        Blit(dc, pic, item.Preview);
        Border(dc, pic, RGB(104, 126, 151));
        RECT check = {Px(10), Px(9), Px(24), Px(23)};
        DrawFrameControl(dc, &check, DFC_BUTTON, DFCS_BUTTONCHECK | (item.Checked ? DFCS_CHECKED : 0));
        label = PathFindFileNameW(item.File);
    }
    else
        return;
    r.top = r.bottom - Px(23);
    Text(dc, r, label, Font, RGB(29, 53, 73), DT_CENTER);
}

bool
SetPictures(
    _In_reads_(Count) const PCWSTR *Paths, _In_ int Count, _In_ int PositionIndex, _In_ int Delay)
{
    if (Count < 1 || (UINT)PositionIndex >= ARRAYSIZE(Positions) || !PageAllowed(Wallpaper))
        return false;
    WCHAR style[16], oldStyle[MAX_PATH], oldTile[MAX_PATH];
    StringCchPrintfW(style, ARRAYSIZE(style), L"%d", Positions[PositionIndex]);
    ReadText(DesktopKey, L"WallpaperStyle", oldStyle);
    ReadText(DesktopKey, L"TileWallpaper", oldTile);
    if (!WriteText(DesktopKey, L"WallpaperStyle", style) ||
        !WriteText(DesktopKey, L"TileWallpaper", PositionIndex == 4 ? L"1" : L"0") ||
        !SystemParametersInfoW(SPI_SETDESKWALLPAPER, 0, (PVOID)Paths[0], SPIF_UPDATEINIFILE))
    {
        WriteText(DesktopKey, L"WallpaperStyle", oldStyle);
        WriteText(DesktopKey, L"TileWallpaper", oldTile);
        return false;
    }
    bool ok = WriteNumber(SlideKey, L"OrbitCount", 0);
    if (Count > 1)
    {
        for (int i = 0; i < Count && ok; ++i)
        {
            WCHAR name[32];
            StringCchPrintfW(name, ARRAYSIZE(name), L"OrbitPicture%d", i);
            ok = WriteText(SlideKey, name, Paths[i]);
        }
        ok = ok && WriteNumber(SlideKey, L"Interval", Delay) && WriteNumber(SlideKey, L"OrbitIndex", 0) &&
             WriteNumber(SlideKey, L"OrbitCount", Count);
    }
    SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, SPI_SETDESKWALLPAPER, 0,
                        SMTO_ABORTIFHUNG, 100, NULL);
    return ok;
}

bool
PersonalPage::ApplyPictures()
{
    WCHAR files[64][MAX_PATH];
    PCWSTR paths[64];
    int n = 0;
    for (int i = 0; i < Count; ++i)
    {
        if (Pictures[i].Checked)
        {
            if (!WallpaperFile(Pictures[i].File, files[n]))
                return false;
            paths[n] = files[n];
            ++n;
        }
    }
    int position = (int)SendMessageW(Child(Position), CB_GETCURSEL, 0, 0);
    int interval = (int)SendMessageW(Child(Interval), CB_GETCURSEL, 0, 0);
    return SetPictures(paths, n, position, interval >= 0 ? Intervals[interval] : 1800000);
}

void
PersonalPage::Browse()
{
    CComHeapPtr<WCHAR> buffer;
    if (!buffer.Allocate(16384))
        return;
    ZeroMemory(buffer.m_pData, 16384 * sizeof(WCHAR));
    OPENFILENAMEW open = {sizeof(open)};
    open.hwndOwner = Window;
    open.lpstrFilter = L"Desktop pictures (*.bmp, *.jpg, *.jpeg)\0*.bmp;*.jpg;*.jpeg\0";
    open.lpstrFile = buffer;
    open.nMaxFile = 16384;
    open.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_ALLOWMULTISELECT | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&open))
        return;
    for (int i = 0; i < Count; ++i)
        Pictures[i].Checked = false;
    PCWSTR next = open.lpstrFile + lstrlenW(open.lpstrFile) + 1;
    if (!*next)
        AddPhoto(open.lpstrFile, true);
    else
    {
        while (*next)
        {
            WCHAR path[MAX_PATH];
            if (PathCombineW(path, open.lpstrFile, next))
                AddPhoto(path, true);
            next += lstrlenW(next) + 1;
        }
    }
    Reflow();
}

void
PersonalPage::SaveStyle()
{
    WCHAR name[80], folder[MAX_PATH], argb[24], pos[10], style[10];
    if (DialogBoxParamW(shell32_hInstance, MAKEINTRESOURCEW(IDD_SAVE_DESKTOP), Window,
                        NameDialog, (LPARAM)name) != IDOK)
        return;
    if (Count >= ARRAYSIZE(Styles) || !*Current)
    {
        Error(L"The current theme cannot be saved.");
        return;
    }
    ThemeProfile profile = {};
    if (ThemeDirectory(folder))
    {
        if (FAILED(StringCchPrintfW(profile.Path, MAX_PATH, L"%s\\%s.theme", folder, name)))
        {
            Error(L"Choose a shorter name for the theme.");
            return;
        }
        HANDLE file = CreateFileW(profile.Path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (file == INVALID_HANDLE_VALUE)
        {
            Error(L"Could not create the theme file. Check the name and try again.");
            return;
        }
        const WCHAR mark = 0xfeff;
        DWORD written;
        BOOL unicode = WriteFile(file, &mark, sizeof(mark), &written, NULL);
        CloseHandle(file);
        if (!unicode || written != sizeof(mark))
        {
            DeleteFileW(profile.Path);
            Error(L"The theme file could not be written.");
            return;
        }
    }
    else
    {
        if (MessageBoxW(Window, L"The profile folder is unavailable. Save the theme for this session only?",
                        L"Save theme", MB_YESNO | MB_ICONQUESTION) != IDYES)
            return;
        profile.Session = true;
        StringCchPrintfW(profile.Path, MAX_PATH, L"%s\\%s", SessionThemes, name);
        HKEY key;
        DWORD created;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, profile.Path, 0, NULL, REG_OPTION_VOLATILE,
                            KEY_SET_VALUE, NULL, &key, &created) != ERROR_SUCCESS)
        {
            Error(L"Could not create a temporary theme.");
            return;
        }
        RegCloseKey(key);
        if (created != REG_CREATED_NEW_KEY)
        {
            Error(L"A theme with this name already exists. Choose a different name.");
            return;
        }
    }
    SystemParametersInfoW(SPI_GETDESKWALLPAPER, MAX_PATH, Background, 0);
    StringCchPrintfW(argb, ARRAYSIZE(argb), L"0x%08lX", Color);
    StringCchPrintfW(pos, ARRAYSIZE(pos), L"%d", CurrentPosition);
    StringCchPrintfW(style, ARRAYSIZE(style), L"%d", Positions[CurrentPosition]);
    bool ok = profile.Write(L"Theme", L"DisplayName", name) &&
              profile.Write(L"VisualStyles", L"Path", Current) &&
              profile.Write(L"VisualStyles", L"Composition", FindWindowW(L"Dwm", NULL) ? L"1" : L"0") &&
              profile.Write(L"VisualStyles", L"ColorizationColor", argb) &&
              profile.Write(DesktopKey, L"Wallpaper", Background) &&
              profile.Write(DesktopKey, L"WallpaperStyle", style) &&
              profile.Write(DesktopKey, L"TileWallpaper", CurrentPosition == 4 ? L"1" : L"0") &&
              profile.Write(L"Orbit", L"Position", pos);
    DWORD count = ReadNumber(SlideKey, L"OrbitCount", 0), first = ReadNumber(SlideKey, L"OrbitIndex", 0);
    if (count > 1 && count <= ARRAYSIZE(Pictures) && first < count)
    {
        WCHAR key[40], path[MAX_PATH];
        for (DWORD i = 0; i < count && ok; ++i)
        {
            StringCchPrintfW(key, ARRAYSIZE(key), L"OrbitPicture%lu", (i + first) % count);
            ReadText(SlideKey, key, path);
            if (!i && lstrcmpiW(path, Background))
                break;
            if (!i)
            {
                StringCchPrintfW(key, ARRAYSIZE(key), L"%lu", ReadNumber(SlideKey, L"Interval", 1800000));
                ok = profile.Write(L"Slideshow", L"Interval", key);
            }
            StringCchPrintfW(key, ARRAYSIZE(key), L"Item%luPath", i);
            ok = ok && profile.Write(L"Slideshow", key, path);
        }
    }
    if (!ok)
    {
        if (profile.Session)
            RegDeleteKeyW(HKEY_CURRENT_USER, profile.Path);
        else
            DeleteFileW(profile.Path);
        Error(L"Could not save the current theme.");
        return;
    }
    for (auto &item : Styles)
    {
        DeleteObject(item.Preview);
        item = {};
    }
    Count = 0;
    Selected = -1;
    DeleteObject(Desktop);
    Load();
    Reflow();
}

bool
PersonalPage::RestorePictures(
    _In_ const Style &Item)
{
    WCHAR files[64][MAX_PATH];
    PCWSTR paths[64] = {Item.Background};
    int count = 0;
    DWORD interval = 0;
    if (Item.Saved)
    {
        interval = Item.Profile.Number(L"Slideshow", L"Interval", 0);
        for (; interval && count < ARRAYSIZE(files); ++count)
        {
            WCHAR key[40];
            StringCchPrintfW(key, ARRAYSIZE(key), L"Item%dPath", count);
            Item.Profile.Read(L"Slideshow", key, files[count]);
            if (!files[count][0])
                break;
            paths[count] = files[count];
        }
    }
    if (!count)
        count = 1;
    for (int i = 0; i < count; ++i)
    {
        if (PathIsRelativeW(paths[i]) || PathIsUNCW(paths[i]) ||
            lstrcmpiW(PathFindExtensionW(paths[i]), L".bmp") || !PathFileExistsW(paths[i]))
            return false;
    }
    if (!SetPictures(paths, count, Item.Position, interval))
        return false;
    CurrentPosition = Item.Position;
    StringCchCopyW(Background, MAX_PATH, paths[0]);
    DeleteObject(Desktop);
    Desktop = Picture(paths[0], 192, 120);
    return true;
}

void
PersonalPage::ApplyStyle(
    _In_ int Index)
{
    if (!PageAllowed(Personalize) || !PageAllowed(WindowColor))
        return;
    Style &item = Styles[Index];
    HCURSOR old = SetCursor(LoadCursorW(NULL, IDC_WAIT));
    typedef HRESULT (WINAPI *SetStyle)(PCWSTR, PCWSTR, PCWSTR, UINT);
    HMODULE ux = LoadLibraryW(L"uxtheme.dll");
    SetStyle set = ux ? (SetStyle)GetProcAddress(ux, MAKEINTRESOURCEA(65)) : NULL;
    bool changed = lstrcmpiW(Current, item.File) != 0;
    bool ok = !changed || (set && SUCCEEDED(set(item.File, NULL, NULL, 0)));
    if (ok && !SetComposition(item.Glass))
    {
        if (changed && set && *Current)
            set(Current, NULL, NULL, 0);
        ok = false;
    }
    if (ux)
        FreeLibrary(ux);
    if (ok)
    {
        Selected = Index;
        StringCchCopyW(Current, MAX_PATH, item.File);
        if (item.Saved)
        {
            Color = item.Color;
            ok = ChangeColor(Color, false);
        }
        if (PageAllowed(Wallpaper) && *item.Background && (changed || item.Saved))
            ok = RestorePictures(item) && ok;
        RedrawWindow(Window, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN);
    }
    SetCursor(old);
    if (!ok)
        Error(L"ReactOS could not apply all the settings in this theme.");
}

void
PersonalPage::Preview()
{
    int alpha = IsDlgButtonChecked(Window, Transparency) ?
                (int)SendMessageW(Child(Intensity), TBM_GETPOS, 0, 0) : 255;
    Color = (Color & 0xffffff) | ((DWORD)alpha << 24);
    EnableWindow(Child(Intensity), alpha != 255);
    InvalidateRect(Child(Swatch), NULL, FALSE);
    if (FindWindowW(L"Dwm", NULL))
        SetTimer(Window, 1, 90, NULL);
}

void
PersonalPage::Update(
    _In_ UINT Msg, _In_ WPARAM Param, _In_ LPARAM Data)
{
    if (Page != WindowColor)
        return;
    if (Msg == WM_HSCROLL && (HWND)Data == Child(Intensity))
        Preview();
    if (Msg == WM_TIMER && Param == 1)
    {
        KillTimer(Window, 1);
        Live = ChangeColor(Color, true) || Live;
    }
    if (Msg == WM_DESTROY && Live)
        ChangeColor(Original, true);
}

void
PersonalPage::Select(
    _In_ int Id, _In_ int Code)
{
    if (Code != BN_CLICKED)
        return;
    if (Id == Cancel)
        Go(Personalize);
    else if (Id == Save)
    {
        if (Page == Personalize)
            SaveStyle();
        else if (Page == Wallpaper)
        {
            if (ApplyPictures())
                Go(Personalize);
            else
                Error(L"Select a picture that ReactOS can read and try again.");
        }
        else
        {
            KillTimer(Window, 1);
            if (PageAllowed(WindowColor) && ChangeColor(Color, false))
            {
                Live = false;
                Go(Personalize);
            }
            else
                Error(L"The window color could not be applied.");
        }
    }
    else if (Page == Personalize && Id >= ThemeStart && Id < ThemeStart + Count)
        ApplyStyle(Id - ThemeStart);
    else if (Page == Personalize && Id >= PreviewStart && Id < PreviewStart + 4)
    {
        const int ids[] = {GoBackground, GoColor, GoSound, GoSaver};
        SendMessageW(Window, WM_COMMAND, ids[Id - PreviewStart], 0);
    }
    else if (Page == Wallpaper)
    {
        if (Id == BrowsePictures)
            Browse();
        else if (Id == SelectAll || Id == ClearAll)
        {
            for (int i = 0; i < Count; ++i)
                Pictures[i].Checked = Id == SelectAll;
        }
        else if (Id >= PhotoStart && Id < PhotoStart + Count)
            Pictures[Id - PhotoStart].Checked = !Pictures[Id - PhotoStart].Checked;
        Reflow();
        RedrawWindow(Window, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN);
    }
    else if (Page == WindowColor)
    {
        if (Id == CustomColor)
        {
            COLORREF custom[16] = {};
            CHOOSECOLORW choose = {sizeof(choose)};
            choose.hwndOwner = Window;
            choose.rgbResult = SwapColors(Color);
            choose.lpCustColors = custom;
            choose.Flags = CC_FULLOPEN | CC_RGBINIT;
            if (!ChooseColorW(&choose))
                return;
            Color = SwapColors(choose.rgbResult);
        }
        else if (Id >= ColorStart && Id < ColorStart + ARRAYSIZE(Colors))
            Color = Colors[Id - ColorStart];
        Preview();
        RedrawWindow(Window, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN);
    }
}
}

DesktopPage *
NewPersonalization()
{
    return new PersonalPage();
}
}
