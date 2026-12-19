#include "site.h"
#include "resource.h"
#include "settings.h"
#include <commdlg.h>
#include <shlobj.h>
#include <strsafe.h>

static const WCHAR Caption[] = L"Remote Desktop Connection";
static const WCHAR FrameClass[] = L"ReactOS.RemoteDesktop";
static const UINT SessionEvent = WM_APP + 1;
static const ULONG Depths[] = {8, 15, 16, 24, 32};

struct Profile
{
    Settings Data;
    WCHAR Path[MAX_PATH];
    WCHAR User[514];
    bool Public;
    bool Default;
};

static void
ShowError(
    _In_opt_ HWND Owner,
    _In_z_ PCWSTR Action,
    _In_ DWORD Error)
{
    WCHAR Message[768], Reason[512] = {};
    if (Error == ERROR_NOT_SUPPORTED)
        StringCchCopyW(Reason, ARRAYSIZE(Reason), L"This connection requires an unsupported option.");
    else
        FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                       NULL, HRESULT_FACILITY(Error) == FACILITY_WIN32 ? HRESULT_CODE(Error) : Error,
                       0, Reason, ARRAYSIZE(Reason), NULL);
    StringCchPrintfW(Message, ARRAYSIZE(Message), L"%s\n\n%s (0x%08lX)", Action, Reason, Error);
    MessageBoxW(Owner, Message, Caption, MB_ICONERROR);
}

static void
ShowConnectionError(
    _In_z_ PCWSTR Server,
    _In_ HRESULT Status)
{
    PCWSTR Reason;
    switch (Status)
    {
        case SEC_E_MUTUAL_AUTH_FAILED:
            Reason = L"CredSSP could not authenticate the remote computer. Accepting a certificate "
                     L"warning does not establish trust for CredSSP. Check the full computer name "
                     L"and ask your administrator to verify the Remote Desktop certificate and "
                     L"its trust chain on this computer.";
            break;
        case SEC_E_UNTRUSTED_ROOT:
        case CERT_E_UNTRUSTEDROOT:
        case CERT_E_UNTRUSTEDCA:
            Reason = L"This computer does not trust the certificate issuer. "
                     L"Ask your administrator to verify the server certificate and its issuing authority.";
            break;
        case CERT_E_CHAINING:
            Reason = L"The certificate chain is incomplete. Ask your administrator to check "
                     L"the intermediate certificates on the server.";
            break;
        case CERT_E_CN_NO_MATCH:
        case SEC_E_WRONG_PRINCIPAL:
            Reason = L"The server identity does not match the requested name. "
                     L"Check the full computer name before reconnecting.";
            break;
        case SEC_E_CERT_EXPIRED:
        case CERT_E_EXPIRED:
            Reason = L"The certificate is outside its validity period. Check the date and time "
                     L"on this computer and ask your administrator to verify the certificate.";
            break;
        case CERT_E_REVOKED:
            Reason = L"The server certificate has been revoked. Ask your administrator to replace it.";
            break;
        case CERT_E_WRONG_USAGE:
            Reason = L"The certificate does not permit server authentication.";
            break;
        case SEC_E_CERT_UNKNOWN:
            Reason = L"Remote Desktop could not obtain or validate the server certificate.";
            break;
        default:
            ShowError(NULL, L"Remote Desktop could not establish the connection.", Status);
            return;
    }

    WCHAR Message[768];
    StringCchPrintfW(Message, ARRAYSIZE(Message),
                     L"Remote Desktop could not verify the identity of %s.\n\n%s\n\nError 0x%08lX",
                     Server, Reason, (ULONG)Status);
    MessageBoxW(NULL, Message, Caption, MB_ICONERROR);
}

static void
ShowProfile(
    _In_ HWND Window,
    _In_ const Profile &File)
{
    WCHAR AddressText[272];
    FormatAddress(File.Data, AddressText, ARRAYSIZE(AddressText));
    SetDlgItemTextW(Window, IDC_ADDRESS, AddressText);
    SetDlgItemTextW(Window, IDC_USER, File.User);
    SetDlgItemInt(Window, IDC_WIDTH, File.Data.Width, FALSE);
    SetDlgItemInt(Window, IDC_HEIGHT, File.Data.Height, FALSE);
    for (UINT Index = 0; Index < ARRAYSIZE(Depths); ++Index)
    {
        if (Depths[Index] == File.Data.Depth)
            SendDlgItemMessageW(Window, IDC_DEPTH, CB_SETCURSEL, Index, 0);
    }
    CheckDlgButton(Window, IDC_ADMIN, File.Data.Admin);
    CheckDlgButton(Window, IDC_FULLSCREEN, File.Data.Full);
    CheckDlgButton(Window, IDC_SPAN, File.Data.Span);
    PCWSTR Status = File.Data.Other ? L"Some file settings were skipped." : File.Path;
    SetDlgItemTextW(Window, IDC_STATUS, File.Public ? L"Public mode" : Status);
    EnableWindow(GetDlgItem(Window, IDC_SAVE), !File.Public && *File.Path);
    EnableWindow(GetDlgItem(Window, IDC_SAVE_AS), !File.Public);
}

static bool
ReadProfile(
    _In_ HWND Window,
    _Inout_ Profile &File)
{
    WCHAR Text[272];
    Settings Data = File.Data;
    Data.Port = 3389;
    GetDlgItemTextW(Window, IDC_ADDRESS, Text, ARRAYSIZE(Text));
    if (!Address(Data, Text))
    {
        MessageBoxW(Window, L"Enter a computer name or address and an optional port from 1 to 65535.",
                    Caption, MB_ICONWARNING);
        SetFocus(GetDlgItem(Window, IDC_ADDRESS));
        return false;
    }
    Data.Width = GetDlgItemInt(Window, IDC_WIDTH, NULL, FALSE);
    Data.Height = GetDlgItemInt(Window, IDC_HEIGHT, NULL, FALSE);
    if (Data.Width < 200 || Data.Height < 200 || Data.Width > 8192 || Data.Height > 8192)
    {
        MessageBoxW(Window, L"Enter a width and height from 200 to 8192 pixels.", Caption, MB_ICONWARNING);
        return false;
    }
    UINT Index = (UINT)SendDlgItemMessageW(Window, IDC_DEPTH, CB_GETCURSEL, 0, 0);
    if (Index >= ARRAYSIZE(Depths))
        return false;
    Data.Depth = Depths[Index];
    Data.Admin = IsDlgButtonChecked(Window, IDC_ADMIN) == BST_CHECKED;
    Data.Full = IsDlgButtonChecked(Window, IDC_FULLSCREEN) == BST_CHECKED;
    Data.Span = IsDlgButtonChecked(Window, IDC_SPAN) == BST_CHECKED;
    File.Data = Data;
    GetDlgItemTextW(Window, IDC_USER, File.User, ARRAYSIZE(File.User));
    return true;
}

static void
ChooseProfile(
    _In_ HWND Window,
    _Inout_ Profile &File,
    _In_ UINT CommandId)
{
    bool Open = CommandId == IDC_OPEN;
    if (!Open && (File.Public || !ReadProfile(Window, File)))
        return;
    WCHAR Path[MAX_PATH] = {};
    if (CommandId == IDC_SAVE)
    {
        StringCchCopyW(Path, ARRAYSIZE(Path), File.Path);
    }
    else
    {
        OPENFILENAMEW Picker = {};
        Picker.lStructSize = sizeof(Picker);
        Picker.hwndOwner = Window;
        Picker.lpstrFile = Path;
        Picker.nMaxFile = ARRAYSIZE(Path);
        Picker.lpstrFilter = L"Remote Desktop files (*.rdp)\0*.rdp\0";
        Picker.lpstrDefExt = L"rdp";
        Picker.Flags = OFN_EXPLORER | OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY |
                       (Open ? OFN_FILEMUSTEXIST : OFN_OVERWRITEPROMPT);
        if (!(Open ? GetOpenFileNameW(&Picker) : GetSaveFileNameW(&Picker)))
            return;
    }
    if (Open)
    {
        Settings Data = {{}, 3389, 1024, 768, 32};
        DWORD Error = LoadSettings(Path, Data);
        if (Error)
        {
            ShowError(Window, L"Could not open the connection file.", Error);
            return;
        }
        File.Data = Data;
        SecureZeroMemory(File.User, sizeof(File.User));
    }
    else
    {
        if (File.Data.Other && MessageBoxW(Window,
                L"Only supported display and connection settings will be saved. "
                L"Other entries, including any saved sign-in information, will be omitted.\n\nContinue?",
                Caption, MB_YESNO | MB_DEFBUTTON2 | MB_ICONWARNING) != IDYES)
        {
            return;
        }
        DWORD Error = SaveSettings(Path, File.Data);
        if (Error)
        {
            ShowError(Window, L"Could not save the connection file.", Error);
            return;
        }
        File.Data.Other = false;
    }
    if (CommandId != IDC_SAVE)
        File.Default = false;
    StringCchCopyW(File.Path, ARRAYSIZE(File.Path), Path);
    ShowProfile(Window, File);
}

static INT_PTR
CALLBACK
ConnectionDialog(
    _In_ HWND Window,
    _In_ UINT Message,
    _In_ WPARAM Param,
    _In_ LPARAM Value)
{
    Profile *File = (Profile *)GetWindowLongPtrW(Window, DWLP_USER);
    if (Message == WM_INITDIALOG)
    {
        File = (Profile *)Value;
        SetWindowLongPtrW(Window, DWLP_USER, Value);
        HICON Icon = LoadIconW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(IDI_REMOTE));
        SendMessageW(Window, WM_SETICON, ICON_BIG, (LPARAM)Icon);
        SendDlgItemMessageW(Window, IDC_ADDRESS, EM_SETLIMITTEXT, 270, 0);
        SendDlgItemMessageW(Window, IDC_USER, EM_SETLIMITTEXT, ARRAYSIZE(File->User) - 1, 0);
        for (UINT Index = 0; Index < ARRAYSIZE(Depths); ++Index)
        {
            WCHAR Text[16];
            StringCchPrintfW(Text, ARRAYSIZE(Text), L"%lu bit", Depths[Index]);
            SendDlgItemMessageW(Window, IDC_DEPTH, CB_ADDSTRING, 0, (LPARAM)Text);
        }
        ShowProfile(Window, *File);
        return TRUE;
    }
    if (Message != WM_COMMAND || !File)
        return FALSE;
    switch (LOWORD(Param))
    {
        case IDC_SPAN:
            if (IsDlgButtonChecked(Window, IDC_SPAN))
                CheckDlgButton(Window, IDC_FULLSCREEN, BST_CHECKED);
            break;
        case IDC_FULLSCREEN:
            if (!IsDlgButtonChecked(Window, IDC_FULLSCREEN))
                CheckDlgButton(Window, IDC_SPAN, BST_UNCHECKED);
            break;
        case IDC_OPEN:
        case IDC_SAVE:
        case IDC_SAVE_AS:
            ChooseProfile(Window, *File, LOWORD(Param));
            break;
        case IDOK:
            if (ReadProfile(Window, *File))
                EndDialog(Window, IDOK);
            break;
        case IDCANCEL:
            EndDialog(Window, IDCANCEL);
            break;
        default:
            return FALSE;
    }
    return TRUE;
}

static HRESULT
SetOption(
    _In_ IDispatch *SettingsObject,
    _In_ DISPID Id,
    _In_ LONG Value)
{
    VARIANT Argument;
    VariantInit(&Argument);
    if (Id == 108 || Id == 212)
    {
        V_VT(&Argument) = VT_I4;
        V_I4(&Argument) = Value;
    }
    else
    {
        V_VT(&Argument) = VT_BOOL;
        V_BOOL(&Argument) = Value ? VARIANT_TRUE : VARIANT_FALSE;
    }
    DISPID Put = DISPID_PROPERTYPUT;
    DISPPARAMS Arguments = {&Argument, &Put, 1, 1};
    return SettingsObject->Invoke(Id, IID_NULL, LOCALE_USER_DEFAULT, DISPATCH_PROPERTYPUT,
                                  &Arguments, NULL, NULL, NULL);
}

class Session : public ClientSite
{
    IMsRdpClient *Client = NULL;
    IOleObject *Object = NULL;
    IOleInPlaceObject *InPlace = NULL;
    IConnectionPoint *Point = NULL;
    DWORD Cookie = 0;
    HWND Child = NULL;
    bool Closing = false;
    bool Connected = false;
    bool Full = false;
    bool Span = false;
    bool Ended = false;
    HRESULT Failure = S_OK;
    WCHAR Detail[192] = {};
    RECT Restore = {};
    WCHAR Title[352] = {};

    HRESULT
    STDMETHODCALLTYPE
    Invoke(
        _In_ DISPID Id,
        _In_ REFIID Iid,
        _In_ LCID Locale,
        _In_ WORD Flags,
        _In_ DISPPARAMS *Args,
        _Out_opt_ VARIANT *Result,
        _Out_opt_ EXCEPINFO *Exception,
        _Out_opt_ UINT *Error) override
    {
        if ((Id < 1 || Id > 4) && Id != 10)
            return DISP_E_MEMBERNOTFOUND;
        LONG Reason = 0;
        if ((Id == 4 || Id == 10) && Args && Args->cArgs == 1 && V_VT(Args->rgvarg) == VT_I4)
            Reason = V_I4(Args->rgvarg);
        if (Id == 10 && (Reason == HRESULT_FROM_WIN32(ERROR_INVALID_DATA) ||
                         Reason == HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED) ||
                         Reason == HRESULT_FROM_WIN32(ERROR_CONNECTION_ABORTED) ||
                         Reason == HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED)))
        {
            IErrorInfo *Info = NULL;
            if (GetErrorInfo(0, &Info) == S_OK && Info)
            {
                BSTR Text = NULL;
                if (SUCCEEDED(Info->GetDescription(&Text)) && Text)
                    StringCchCopyW(Detail, ARRAYSIZE(Detail), Text);
                SysFreeString(Text);
                Info->Release();
            }
        }
        PostMessageW(Parent, SessionEvent, Id, Reason);
        return S_OK;
    }

    void Toggle()
    {
        Full = !Full;
        RECT Area;
        if (Full)
        {
            GetWindowRect(Parent, &Restore);
            MONITORINFO Monitor = {sizeof(Monitor)};
            GetMonitorInfoW(MonitorFromWindow(Parent, MONITOR_DEFAULTTONEAREST), &Monitor);
            Area = Monitor.rcMonitor;
            if (Span)
            {
                Area.left = GetSystemMetrics(SM_XVIRTUALSCREEN);
                Area.top = GetSystemMetrics(SM_YVIRTUALSCREEN);
                Area.right = Area.left + GetSystemMetrics(SM_CXVIRTUALSCREEN);
                Area.bottom = Area.top + GetSystemMetrics(SM_CYVIRTUALSCREEN);
            }
        }
        else
        {
            Area = Restore;
        }
        Client->put_FullScreen(Full ? VARIANT_TRUE : VARIANT_FALSE);
        SetWindowLongPtrW(Parent, GWL_STYLE, (Full ? WS_POPUP : WS_OVERLAPPEDWINDOW) |
                          WS_VISIBLE | WS_CLIPCHILDREN);
        SetWindowPos(Parent, HWND_TOP, Area.left, Area.top, Area.right - Area.left,
                     Area.bottom - Area.top, SWP_FRAMECHANGED);
    }

    static LRESULT
    CALLBACK
    WindowProc(
        _In_ HWND Window,
        _In_ UINT Message,
        _In_ WPARAM Param,
        _In_ LPARAM Value)
    {
        Session *Host = (Session *)GetWindowLongPtrW(Window, GWLP_USERDATA);
        if (Message == WM_NCCREATE)
        {
            Host = (Session *)((CREATESTRUCTW *)Value)->lpCreateParams;
            SetWindowLongPtrW(Window, GWLP_USERDATA, (LONG_PTR)Host);
        }
        if (!Host)
            return DefWindowProcW(Window, Message, Param, Value);
        switch (Message)
        {
            case WM_SIZE:
                if (Host->InPlace && Param != SIZE_MINIMIZED)
                {
                    RECT Area;
                    GetClientRect(Window, &Area);
                    Host->InPlace->SetObjectRects(&Area, &Area);
                }
                return 0;
            case WM_SETFOCUS:
                if (Host->Child)
                    SetFocus(Host->Child);
                return 0;
            case WM_CLOSE:
                if (!Host->Closing && Host->Client)
                {
                    Host->Closing = true;
                    SetWindowTextW(Window, L"Disconnecting");
                    if (FAILED(Host->Client->Disconnect()))
                        Host->Ended = true;
                }
                return 0;
            case SessionEvent:
                if (Param == 2)
                {
                    Host->Connected = true;
                    SetWindowTextW(Window, Host->Title);
                    SetFocus(Host->Child);
                }
                else if (Param == 4)
                {
                    if (Value == 1)
                        Host->Closing = true;
                    Host->Ended = true;
                }
                else if (Param == 10 && FAILED((HRESULT)Value))
                {
                    Host->Failure = (HRESULT)Value;
                }
                return 0;
        }
        return DefWindowProcW(Window, Message, Param, Value);
    }

    HRESULT
    CreateClient(
        _In_ HMODULE Module,
        _In_ const Profile &File)
    {
        typedef DWORD (WINAPI *VERSION)();
        typedef HRESULT (WINAPI *GETCLASS)(REFCLSID, REFIID, void **);
        VERSION Version = (VERSION)GetProcAddress(Module, "DllGetTscCtlVer");
        GETCLASS GetClass = (GETCLASS)GetProcAddress(Module, "DllGetClassObject");
        if (!GetClass || !Version || !Version())
            return HRESULT_FROM_WIN32(ERROR_BAD_FORMAT);
        IClassFactory *Factory;
        HRESULT Status = GetClass(__uuidof(MsRdpClientNotSafeForScripting), IID_PPV_ARGS(&Factory));
        if (FAILED(Status))
            return Status;
        Status = Factory->CreateInstance(NULL, IID_PPV_ARGS(&Client));
        Factory->Release();
        if (FAILED(Status))
            return Status;

        BSTR Target = SysAllocString(File.Data.Host);
        BSTR Name = SysAllocString(File.User);
        BSTR Progress = SysAllocString(L"Connecting to the remote computer...");
        Status = Target && Name && Progress ? Client->put_Server(Target) : E_OUTOFMEMORY;
        if (SUCCEEDED(Status) && *File.User)
            Status = Client->put_UserName(Name);
        if (SUCCEEDED(Status))
            Status = Client->put_ConnectingText(Progress);
        SysFreeString(Target);
        SysFreeString(Name);
        SysFreeString(Progress);
        if (SUCCEEDED(Status))
            Status = Client->put_DesktopWidth(File.Data.Width);
        if (SUCCEEDED(Status))
            Status = Client->put_DesktopHeight(File.Data.Height);
        if (SUCCEEDED(Status))
            Status = Client->put_ColorDepth(File.Data.Depth);
        IDispatch *Advanced = NULL;
        if (SUCCEEDED(Status))
            Status = Client->get_AdvancedSettings2(&Advanced);
        if (SUCCEEDED(Status))
            Status = SetOption(Advanced, 108, File.Data.Port);
        if (SUCCEEDED(Status))
            Status = SetOption(Advanced, 212, File.Data.RequireAuthentication ? 1 : 2);
        if (SUCCEEDED(Status) && File.Data.Admin)
            Status = SetOption(Advanced, 227, 1);
        if (SUCCEEDED(Status) && File.Public)
            Status = SetOption(Advanced, 217, 1);
        if (Advanced)
            Advanced->Release();
        if (FAILED(Status))
            return Status;

        IConnectionPointContainer *Container;
        Status = Client->QueryInterface(IID_PPV_ARGS(&Container));
        if (FAILED(Status))
            return Status;
        Status = Container->FindConnectionPoint(__uuidof(IMsTscAxEvents), &Point);
        Container->Release();
        if (SUCCEEDED(Status))
            Status = Point->Advise(static_cast<IDispatch *>(this), &Cookie);
        if (SUCCEEDED(Status))
            Status = Client->QueryInterface(IID_PPV_ARGS(&Object));
        if (SUCCEEDED(Status))
            Status = Client->QueryInterface(IID_PPV_ARGS(&InPlace));
        if (SUCCEEDED(Status))
            Status = Object->SetClientSite(this);
        RECT Area;
        GetClientRect(Parent, &Area);
        if (SUCCEEDED(Status))
            Status = Object->DoVerb(OLEIVERB_INPLACEACTIVATE, NULL, this, 0, Parent, &Area);
        if (SUCCEEDED(Status))
            Status = InPlace->GetWindow(&Child);
        return Status;
    }

public:
    PCWSTR ErrorDetail() const
    {
        return Detail;
    }

    ~Session()
    {
        if (Point)
        {
            if (Cookie)
                Point->Unadvise(Cookie);
            Point->Release();
        }
        if (Object)
        {
            Object->Close(OLECLOSE_NOSAVE);
            Object->SetClientSite(NULL);
            Object->Release();
        }
        if (InPlace)
            InPlace->Release();
        if (Client)
            Client->Release();
        if (Parent)
        {
            SetWindowLongPtrW(Parent, GWLP_USERDATA, 0);
            DestroyWindow(Parent);
        }
    }

    HRESULT
    Run(
        _In_ HINSTANCE Instance,
        _In_ HMODULE Module,
        _In_ const Profile &File)
    {
        WNDCLASSW Class = {};
        Class.lpfnWndProc = WindowProc;
        Class.hInstance = Instance;
        Class.hIcon = LoadIconW(Instance, MAKEINTRESOURCEW(IDI_REMOTE));
        Class.hCursor = LoadCursorW(NULL, IDC_ARROW);
        Class.lpszClassName = FrameClass;
        if (!RegisterClassW(&Class) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
            return HRESULT_FROM_WIN32(GetLastError());

        StringCchPrintfW(Title, ARRAYSIZE(Title), L"%s - %s", File.Data.Host, Caption);
        DWORD Style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
        RECT Area = {0, 0, (LONG)File.Data.Width, (LONG)File.Data.Height};
        AdjustWindowRect(&Area, Style, FALSE);
        RECT Work;
        if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &Work, 0))
            return E_FAIL;
        Parent = CreateWindowW(FrameClass, L"Connecting", Style, CW_USEDEFAULT, CW_USEDEFAULT,
                               min(Area.right - Area.left, Work.right - Work.left),
                               min(Area.bottom - Area.top, Work.bottom - Work.top),
                               NULL, NULL, Instance, this);
        if (!Parent)
            return HRESULT_FROM_WIN32(GetLastError());
        HRESULT Status = CreateClient(Module, File);
        if (FAILED(Status))
            return Status;
        Span = File.Data.Span;
        if (File.Data.Full)
            Toggle();
        ShowWindow(Parent, SW_SHOW);
        Status = Client->Connect();
        if (Status == HRESULT_FROM_WIN32(ERROR_CANCELLED))
            return S_FALSE;
        if (FAILED(Status))
            return Status;
        MSG Message;
        while (!Ended)
        {
            if (GetMessageW(&Message, NULL, 0, 0) <= 0)
            {
                SendMessageW(Parent, WM_CLOSE, 0, 0);
                continue;
            }
            if ((Message.message == WM_KEYDOWN || Message.message == WM_SYSKEYDOWN) &&
                (Message.wParam == VK_CANCEL || Message.wParam == VK_PAUSE) &&
                GetKeyState(VK_CONTROL) < 0 && GetKeyState(VK_MENU) < 0)
            {
                if (!(Message.lParam & (1L << 30)))
                    Toggle();
                continue;
            }
            TranslateMessage(&Message);
            DispatchMessageW(&Message);
        }
        if (FAILED(Failure))
            return Failure;
        if (Connected)
            return S_OK;
        return Closing ? S_FALSE : HRESULT_FROM_WIN32(ERROR_CONNECTION_ABORTED);
    }
};

static HRESULT
Connect(
    _In_ HINSTANCE Instance,
    _In_ const Profile &File,
    _Out_writes_(Count) PWSTR Detail,
    _In_ SIZE_T Count)
{
    WCHAR Path[MAX_PATH];
    DWORD Length = GetModuleFileNameW(NULL, Path, ARRAYSIZE(Path));
    if (!Length || Length >= ARRAYSIZE(Path))
        return E_FAIL;
    PWSTR Name = wcsrchr(Path, L'\\');
    if (!Name || FAILED(StringCchCopyW(Name + 1, ARRAYSIZE(Path) - (Name + 1 - Path), L"mstscax.dll")))
        return E_FAIL;
    HMODULE Module = LoadLibraryW(Path);
    if (!Module)
        return HRESULT_FROM_WIN32(GetLastError());
    HRESULT Status;
    {
        Session Host;
        Status = Host.Run(Instance, Module, File);
        StringCchCopyW(Detail, Count, Host.ErrorDetail());
    }
    typedef HRESULT (WINAPI *CANUNLOAD)();
    CANUNLOAD CanUnload = (CANUNLOAD)GetProcAddress(Module, "DllCanUnloadNow");
    if (CanUnload && CanUnload() == S_OK)
        FreeLibrary(Module);
    return Status;
}

static BOOL
CALLBACK
MonitorEntry(
    _In_ HMONITOR Monitor,
    _In_opt_ HDC Dc,
    _In_ LPRECT Bounds,
    _In_ LPARAM Context)
{
    MONITORINFOEXW Info = {};
    Info.cbSize = sizeof(Info);
    if (GetMonitorInfoW(Monitor, (LPMONITORINFO)&Info))
    {
        WCHAR Line[128];
        StringCchPrintfW(Line, ARRAYSIZE(Line), L"%s    %ld x %ld    (%ld, %ld)%s\n", Info.szDevice,
                         Bounds->right - Bounds->left, Bounds->bottom - Bounds->top,
                         Bounds->left, Bounds->top, Info.dwFlags & MONITORINFOF_PRIMARY ? L"  Primary" : L"");
        StringCchCatW((PWSTR)Context, 2048, Line);
    }
    return TRUE;
}

static bool
DefaultPath(
    _Out_writes_(MAX_PATH) PWSTR Path)
{
    WCHAR Folder[MAX_PATH] = {};
    DWORD Bytes = sizeof(Folder);
    LONG Error = RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Terminal Server Client\\Default",
                              L"RemoteDesktopFolder", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ,
                              NULL, Folder, &Bytes);
    if ((Error || !*Folder) &&
        FAILED(SHGetFolderPathW(NULL, CSIDL_PERSONAL, NULL, SHGFP_TYPE_CURRENT, Folder)))
    {
        return false;
    }
    SIZE_T Length = wcslen(Folder);
    if (!Length)
        return false;
    PCWSTR Separator = Folder[Length - 1] == L'\\' ? L"" : L"\\";
    return SUCCEEDED(StringCchPrintfW(Path, MAX_PATH, L"%s%sDefault.rdp", Folder, Separator));
}

static int
Start(
    _In_ HINSTANCE Instance,
    _In_ const Command &Options)
{
    if (Options.List)
    {
        WCHAR Text[2048] = {};
        EnumDisplayMonitors(NULL, NULL, MonitorEntry, (LPARAM)Text);
        MessageBoxW(NULL, Text, Caption, MB_OK);
        return 0;
    }
    Profile File = {};
    File.Data = {{}, 3389, 1024, 768, 32};
    File.Public = Options.Public;
    File.Default = !*Options.Path && !Options.Public;
    if (*Options.Path)
    {
        StringCchCopyW(File.Path, ARRAYSIZE(File.Path), Options.Path);
    }
    else if (File.Default)
    {
        if (!DefaultPath(File.Path))
            *File.Path = 0;
    }
    if (*File.Path)
    {
        DWORD Error = LoadSettings(File.Path, File.Data);
        if (Error && (!File.Default || Error != ERROR_FILE_NOT_FOUND))
        {
            ShowError(NULL, L"Could not read the connection settings.", Error);
            if (!File.Default)
                return 1;
            *File.Path = 0;
        }
    }
    Apply(File.Data, Options);
    if (Options.Edit || !*File.Data.Host || (!*Options.Overrides.Host && !*Options.Path) ||
        (*Options.Path && File.Data.Other))
    {
        INT_PTR Result = DialogBoxParamW(Instance, MAKEINTRESOURCEW(IDD_CONNECT), NULL,
                                         ConnectionDialog, (LPARAM)&File);
        if (Result != IDOK)
        {
            if (Result == -1)
                ShowError(NULL, L"Could not open the connection dialog.", GetLastError());
            return Result == -1;
        }
    }

    Profile SessionFile = File;
    if (File.Data.Span)
    {
        SessionFile.Data.Width = GetSystemMetrics(SM_CXVIRTUALSCREEN);
        SessionFile.Data.Height = GetSystemMetrics(SM_CYVIRTUALSCREEN);
        if (SessionFile.Data.Width > 8192 || SessionFile.Data.Height > 8192)
        {
            ShowError(NULL, L"The combined display is larger than 8192 pixels.", ERROR_INVALID_PARAMETER);
            return 1;
        }
    }
    else if (File.Data.Full && !Options.Overrides.Width && !Options.Overrides.Height)
    {
        SessionFile.Data.Width = GetSystemMetrics(SM_CXSCREEN);
        SessionFile.Data.Height = GetSystemMetrics(SM_CYSCREEN);
    }
    WCHAR Detail[192] = {};
    HRESULT Status = Connect(Instance, SessionFile, Detail, ARRAYSIZE(Detail));
    SecureZeroMemory(SessionFile.User, sizeof(SessionFile.User));
    SecureZeroMemory(File.User, sizeof(File.User));
    if (FAILED(Status))
    {
        if (*Detail)
            ShowError(NULL, Detail, Status);
        else
            ShowConnectionError(File.Data.Host, Status);
        return 1;
    }
    if (Status == S_OK && File.Default && !File.Public && *File.Path && !File.Data.Other)
    {
        DWORD Error = SaveSettings(File.Path, File.Data);
        if (Error)
            ShowError(NULL, L"Could not save Default.rdp.", Error);
    }
    return 0;
}

int
WINAPI
wWinMain(
    _In_ HINSTANCE Instance,
    _In_opt_ HINSTANCE Previous,
    _In_ PWSTR CommandLine,
    _In_ int Show)
{
    int Count;
    WCHAR **Args = CommandLineToArgvW(GetCommandLineW(), &Count);
    if (!Args)
        return 1;
    Command Options;
    DWORD Error = ParseCommand(Count, Args, Options);
    LocalFree(Args);
    if (Error || Options.Help)
    {
        MessageBoxW(NULL,
            L"mstsc [connection.rdp] [/v:computer[:port]] [/f] [/w:width] [/h:height]\n"
            L"          [/admin] [/public] [/prompt] [/span]\n"
            L"mstsc /edit connection.rdp\nmstsc /l\n\n"
            L"Use Ctrl+Alt+Break to toggle full screen.\n"
            L"Public mode skips Default.rdp and disables saving.\n"
            L"Credentials are requested at connection time.",
            Error ? L"Invalid or unsupported option" : Caption, Error ? MB_ICONWARNING : MB_OK);
        return Error != 0;
    }
    if (FAILED(OleInitialize(NULL)))
        return 1;
    int Result = Start(Instance, Options);
    OleUninitialize();
    return Result;
}
