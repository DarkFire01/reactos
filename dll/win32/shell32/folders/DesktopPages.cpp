#include <precomp.h>
#include "DesktopPages.h"

namespace Panel
{
void
Fill(
    _In_ HDC DC,
    _In_ RECT Area,
    _In_ COLORREF Color)
{
    SetDCBrushColor(DC, Color);
    FillRect(DC, &Area, (HBRUSH)GetStockObject(DC_BRUSH));
}

void
Border(
    _In_ HDC DC,
    _In_ RECT Area,
    _In_ COLORREF Color)
{
    SetDCBrushColor(DC, Color);
    FrameRect(DC, &Area, (HBRUSH)GetStockObject(DC_BRUSH));
}

HBITMAP
Picture(
    _In_z_ PCWSTR Path,
    _In_ int Width,
    _In_ int Height)
{
    if (!*Path || PathIsUNCW(Path))
        return NULL;
    if (!lstrcmpiW(PathFindExtensionW(Path), L".bmp"))
        return (HBITMAP)LoadImageW(NULL, Path, IMAGE_BITMAP, Width, Height, LR_LOADFROMFILE | LR_CREATEDIBSECTION);
    CComPtr<IStream> stream;
    if (FAILED(SHCreateStreamOnFileW(Path, STGM_READ | STGM_SHARE_DENY_WRITE, &stream)))
        return NULL;
    return Picture(stream, Width, Height);
}

HBITMAP
Picture(
    _In_ IStream *Stream,
    _In_ int Width,
    _In_ int Height)
{
    CComPtr<IPicture> image;
    OLE_HANDLE source = 0;
    SHORT type;
    if (FAILED(OleLoadPicture(Stream, 0, FALSE, IID_IPicture, (void **)&image)) ||
        FAILED(image->get_Type(&type)) || type != PICTYPE_BITMAP ||
        FAILED(image->get_Handle(&source)))
        return NULL;
    return (HBITMAP)CopyImage((HANDLE)(ULONG_PTR)source, IMAGE_BITMAP, Width, Height, LR_CREATEDIBSECTION);
}

DesktopPage::DesktopPage() : References(1), Sizing(true), ScrollY(0), Pane(NULL), Window(NULL),
    Font(NULL), Heading(NULL), Small(NULL), Underline(NULL), Page(0), Dpi(96),
    Left(0), Space(0), Side(0), Contrast(false)
{
}

DesktopPage::~DesktopPage()
{
    DeleteObject(Font);
    DeleteObject(Heading);
    DeleteObject(Small);
    DeleteObject(Underline);
    DeleteObject(Pane);
}

void
DesktopPage::Release()
{
    if (!--References)
        delete this;
}

HWND
DesktopPage::Add(
    _In_ int Id,
    _In_z_ PCWSTR Class,
    _In_z_ PCWSTR Text,
    _In_ DWORD Style,
    _In_ int X,
    _In_ int Y,
    _In_ int Width,
    _In_ int Height,
    _In_ DWORD ExStyle)
{
    HWND control = Child(Id);
    if (!control)
    {
        control = CreateWindowExW(ExStyle, Class, Text, WS_CHILD | WS_VISIBLE | Style,
                                  0, 0, 0, 0, Window, (HMENU)(INT_PTR)Id, shell32_hInstance, NULL);
        SendMessageW(control, WM_SETFONT, (WPARAM)(Id == Headline ? Heading : Font), FALSE);
    }
    SetWindowPos(control, NULL, Px(X), Px(Y) - ScrollY, Px(max(1, Width)), Px(Height),
                 SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
    return control;
}

HWND
DesktopPage::Label(
    _In_ int Id, _In_z_ PCWSTR Text, _In_ int X, _In_ int Y, _In_ int Width)
{
    return Add(Id, WC_STATICW, Text, SS_CENTERIMAGE | SS_ENDELLIPSIS | SS_NOPREFIX, X, Y, Width, 23);
}

HWND
DesktopPage::Button(
    _In_ int Id, _In_z_ PCWSTR Text, _In_ int X, _In_ int Y, _In_ int Width)
{
    return Add(Id, WC_BUTTONW, Text, BS_PUSHBUTTON | WS_TABSTOP, X, Y, Width, 25);
}

HWND
DesktopPage::Combo(
    _In_ int Id, _In_ int X, _In_ int Y, _In_ int Width)
{
    return Add(Id, WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, X, Y, Width, 232);
}

HWND
DesktopPage::Link(
    _In_ int Id, _In_z_ PCWSTR Text, _In_ int X, _In_ int Y, _In_ int Width)
{
    return Add(Id, WC_BUTTONW, Text, BS_OWNERDRAW | BS_NOTIFY | WS_TABSTOP, X, Y, Width, 24);
}

void
DesktopPage::TitleText(
    _In_z_ PCWSTR Text,
    _In_z_ PCWSTR Detail)
{
    Add(Headline, WC_STATICW, Text, SS_CENTERIMAGE | SS_ENDELLIPSIS | SS_NOPREFIX, Left, 17, Space, 28);
    Label(Caption, Detail, Left, 46, Space);
}

void
DesktopPage::Text(
    _In_ HDC DC, _In_ RECT Area, _In_z_ PCWSTR Label, _In_ HFONT Face,
    _In_ COLORREF Color, _In_ UINT Align)
{
    SelectObject(DC, Face);
    SetTextColor(DC, Contrast ? GetSysColor(COLOR_WINDOWTEXT) : Color);
    SetBkMode(DC, TRANSPARENT);
    DrawTextW(DC, Label, -1, &Area, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS | Align);
}

void
DesktopPage::Tile(
    _In_ const DRAWITEMSTRUCT &Draw,
    _In_ bool Selected)
{
    RECT r = Draw.rcItem;
    bool hot = !!(Draw.itemState & (ODS_SELECTED | ODS_FOCUS | ODS_HOTLIGHT));
    FillRect(Draw.hDC, &r, GetSysColorBrush(COLOR_WINDOW));
    if (Selected || hot)
    {
        if (!Contrast)
            Fill(Draw.hDC, r, Selected ? RGB(215, 239, 254) : RGB(237, 249, 255));
        Border(Draw.hDC, r, Contrast ? GetSysColor(COLOR_WINDOWTEXT) : RGB(108, 177, 221));
    }
    if (Draw.itemState & ODS_FOCUS)
    {
        InflateRect(&r, -2, -2);
        DrawFocusRect(Draw.hDC, &r);
    }
}

void
DesktopPage::PaintLink(
    _In_ const DRAWITEMSTRUCT &Draw)
{
    RECT r = Draw.rcItem;
    WCHAR label[128];
    GetWindowTextW(Draw.hwndItem, label, ARRAYSIZE(label));
    bool nav = GetPropW(Draw.hwndItem, L"PanelSide") != NULL;
    FillRect(Draw.hDC, &r, nav && !Contrast ? Pane : GetSysColorBrush(COLOR_WINDOW));
    bool hot = (Draw.itemState & (ODS_SELECTED | ODS_FOCUS | ODS_HOTLIGHT)) != 0;
    Text(Draw.hDC, r, label, hot ? Underline : Font, RGB(0, 102, 170));
    if (Draw.itemState & ODS_FOCUS)
        DrawFocusRect(Draw.hDC, &r);
}

void
DesktopPage::Go(
    _In_ int Id,
    _In_opt_ const GUID *Scheme)
{
    Destination = Scheme ? *Scheme : GUID_NULL;
    PostMessageW(Window, PageJump, Id, 0);
}

void
DesktopPage::Error(
    _In_z_ PCWSTR Text)
{
    MessageBoxW(Window, Text, L"Control Panel", MB_ICONWARNING | MB_OK);
}

void
DesktopPage::Command(
    _In_ int Id,
    _In_ int Code)
{
    switch (Id)
    {
        case GoHome: Go(Home); return;
        case GoAppearance: Go(1); return;
        case GoPersonal: Go(Personalize); return;
        case GoBackground: Go(Wallpaper); return;
        case GoColor: Go(WindowColor); return;
        case GoResolution: Go(Resolution); return;
        case GoSound: SHELL_ExecuteControlPanelCPL(Window, L"mmsys.cpl,,1"); return;
        case GoSaver: SHELL_ExecuteControlPanelCPL(Window, L"desk.cpl,,1"); return;
        case GoMouse: SHELL_ExecuteControlPanelCPL(Window, L"main.cpl"); return;
        case GoIcons: SHELL_ExecuteControlPanelCPL(Window, L"desk.cpl,,@Desktop"); return;
        case GoAdvanced: SHELL_ExecuteControlPanelCPL(Window, L"desk.cpl,,@Appearance"); return;
        case GoScale: SHELL_ExecuteControlPanelCPL(Window, L"dwmcpl.cpl"); return;
        case GoAdapter: SHELL_ExecuteControlPanelCPL(Window, L"desk.cpl,,@Settings"); return;
        default: Select(Id, Code); return;
    }
}

void
DesktopPage::Scroll(
    _In_ int Value)
{
    SetScrollPos(Window, SB_VERT, Value, TRUE);
    int next = GetScrollPos(Window, SB_VERT);
    int delta = ScrollY - next;
    ScrollY = next;
    if (delta)
        ScrollWindowEx(Window, 0, delta, NULL, NULL, NULL, NULL, SW_SCROLLCHILDREN | SW_INVALIDATE);
}

void
DesktopPage::Reflow()
{
    if (Sizing)
        return;
    Sizing = true;
    RECT r;
    GetClientRect(Window, &r);
    int width = MulDiv(r.right, 96, Dpi);
    Side = width >= 655 ? 174 : 0;
    Left = Side + 21;
    Space = max(width - Left - 18, 260);
    int y = 18;
    auto nav = [&](int id, PCWSTR name)
    {
        HWND link = Link(id, name, 13, y, 157);
        SetPropW(link, L"PanelSide", (HANDLE)1);
        ShowWindow(link, Side ? SW_SHOWNOACTIVATE : SW_HIDE);
        y += 27;
    };
    nav(GoHome, L"Control Panel Home");
    y += 14;
    if (Page >= NetworkCenter && Page <= NetworkDiagnostics)
    {
        if (Page != NetworkCenter && PageAllowed(NetworkCenter))
            nav(GoNetwork, L"Network and Sharing Center");
        if (Page != Connections && PageAllowed(Connections))
            nav(GoConnections, L"Change adapter settings");
        nav(GoWireless, L"Manage wireless networks");
        y += 17;
        nav(GoInternet, L"Internet Options");
        nav(GoDeviceManager, L"Device Manager");
    }
    else if (Page < SystemInfo && Page != Personalize && PageAllowed(Personalize))
        nav(GoPersonal, L"Personalization");
    if (Page == Personalize)
    {
        if (PageAllowed(Wallpaper))
            nav(GoIcons, L"Desktop settings");
        nav(GoMouse, L"Change mouse pointers");
    }
    if (Page < NetworkCenter && Page != Resolution && PageAllowed(Resolution))
        nav(GoResolution, L"Screen resolution");
    if (Page == Resolution)
        nav(GoScale, L"Change display scale");
    if (Page == WindowColor)
        nav(GoAdvanced, L"Advanced appearance");
    int height = Px(Layout());
    SCROLLINFO info = {sizeof(info), SIF_PAGE | SIF_RANGE, 0, height - 1, (UINT)r.bottom};
    SetScrollInfo(Window, SB_VERT, &info, TRUE);
    Scroll(ScrollY);
    RedrawWindow(Window, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
    Sizing = false;
    RECT after;
    GetClientRect(Window, &after);
    if (after.right != r.right)
        PostMessageW(Window, WM_SIZE, 0, 0);
}

LRESULT
CALLBACK
DesktopPage::WindowProc(
    _In_ HWND Wnd, _In_ UINT Msg, _In_ WPARAM Param, _In_ LPARAM Data)
{
    DesktopPage *page = (DesktopPage *)GetWindowLongPtrW(Wnd, GWLP_USERDATA);
    if (Msg == WM_NCCREATE)
    {
        page = (DesktopPage *)((CREATESTRUCTW *)Data)->lpCreateParams;
        page->Window = Wnd;
        ++page->References;
        SetWindowLongPtrW(Wnd, GWLP_USERDATA, (LONG_PTR)page);
    }
    if (!page)
        return DefWindowProcW(Wnd, Msg, Param, Data);
    switch (Msg)
    {
        case WM_NCDESTROY:
            SetWindowLongPtrW(Wnd, GWLP_USERDATA, 0);
            page->Window = NULL;
            page->Release();
            break;
        case WM_SIZE:
            page->Reflow();
            return 0;
        case WM_COMMAND:
            if (HIWORD(Param) == BN_SETFOCUS && Data)
            {
                RECT r;
                GetWindowRect((HWND)Data, &r);
                MapWindowPoints(NULL, Wnd, (POINT *)&r, 2);
                RECT bounds;
                GetClientRect(Wnd, &bounds);
                if (r.top < 0 || r.bottom > bounds.bottom)
                    page->Scroll(page->ScrollY + (r.top < 0 ? r.top : r.bottom - bounds.bottom));
            }
            if (HIWORD(Param) == BN_CLICKED || HIWORD(Param) == CBN_SELCHANGE)
            {
                ++page->References;
                page->Command(LOWORD(Param), HIWORD(Param));
                page->Release();
            }
            return 0;
        case PageJump:
        {
            CComPtr<IShellBrowser> browser = page->Browser;
            GUID scheme = page->Destination;
            if (FAILED(Navigate(Wnd, browser, (int)Param, &scheme)) && IsWindow(Wnd))
                MessageBoxW(Wnd, L"ReactOS could not open this page.", L"Control Panel", MB_ICONWARNING);
            return 0;
        }
        case WM_NOTIFY:
            if (Data && ((NMHDR *)Data)->code == NM_CUSTOMDRAW)
                return page->CustomDraw(*(NMCUSTOMDRAW *)Data);
            break;
        case WM_DRAWITEM:
        {
            const auto &draw = *(DRAWITEMSTRUCT *)Data;
            int saved = SaveDC(draw.hDC);
            if (draw.CtlID >= GoHome && draw.CtlID < GoMore)
                page->PaintLink(draw);
            else
                page->Draw(draw);
            RestoreDC(draw.hDC, saved);
            return TRUE;
        }
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN:
        {
            HDC dc = (HDC)Param;
            SetBkColor(dc, GetSysColor(COLOR_WINDOW));
            SetTextColor(dc, GetDlgCtrlID((HWND)Data) == Headline && !page->Contrast ?
                         RGB(0, 77, 141) : GetSysColor(COLOR_WINDOWTEXT));
            return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
        }
        case WM_ERASEBKGND: return 1;
        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(Wnd, &ps);
            RECT r;
            GetClientRect(Wnd, &r);
            FillRect(dc, &r, GetSysColorBrush(COLOR_WINDOW));
            if (page->Side && !page->Contrast)
            {
                r.right = page->Px(page->Side);
                FillRect(dc, &r, page->Pane);
                r.left = r.right - 1;
                Fill(dc, r, RGB(193, 214, 226));
            }
            EndPaint(Wnd, &ps);
            return 0;
        }
        case WM_MOUSEWHEEL:
            page->Scroll(page->ScrollY - MulDiv(GET_WHEEL_DELTA_WPARAM(Param), page->Px(60), WHEEL_DELTA));
            return 0;
        case WM_VSCROLL:
            if (!Data)
            {
                int y = page->ScrollY;
                RECT r;
                GetClientRect(Wnd, &r);
                switch (LOWORD(Param))
                {
                    case SB_LINEUP: y -= page->Px(22); break;
                    case SB_LINEDOWN: y += page->Px(22); break;
                    case SB_PAGEUP: y -= r.bottom; break;
                    case SB_PAGEDOWN: y += r.bottom; break;
                    case SB_THUMBTRACK:
                    case SB_THUMBPOSITION: y = HIWORD(Param); break;
                }
                page->Scroll(y);
                return 0;
            }
            break;
        case WM_DESTROY:
        case WM_TIMER:
        case WM_DISPLAYCHANGE:
        case WM_HSCROLL:
            page->Update(Msg, Param, Data);
            return 0;
    }
    return DefWindowProcW(Wnd, Msg, Param, Data);
}

HWND
DesktopPage::Create(
    _In_ HWND Parent, _In_ IShellBrowser *Site, _In_ int Id)
{
    WNDCLASSW wc = {};
    wc.lpfnWndProc = WindowProc;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hInstance = shell32_hInstance;
    wc.lpszClassName = L"ReactOSDesktopPage";
    RegisterClassW(&wc);
    Browser = Site;
    Page = Id;
    HIGHCONTRASTW hc = {sizeof(hc)};
    SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0);
    Contrast = !!(hc.dwFlags & HCF_HIGHCONTRASTON);
    Pane = CreateSolidBrush(RGB(234, 244, 250));
    HDC dc = GetDC(Parent);
    Dpi = GetDeviceCaps(dc, LOGPIXELSY);
    ReleaseDC(Parent, dc);
    LOGFONTW lf = {};
    SystemParametersInfoW(SPI_GETICONTITLELOGFONT, sizeof(lf), &lf, 0);
    if (!Contrast)
        StringCchCopyW(lf.lfFaceName, ARRAYSIZE(lf.lfFaceName), L"Source Sans Pro");
    lf.lfHeight = -Px(13);
    lf.lfWeight = FW_NORMAL;
    Font = CreateFontIndirectW(&lf);
    lf.lfUnderline = TRUE;
    Underline = CreateFontIndirectW(&lf);
    lf.lfUnderline = FALSE;
    lf.lfHeight = -Px(19);
    Heading = CreateFontIndirectW(&lf);
    lf.lfHeight = -Px(12);
    Small = CreateFontIndirectW(&lf);
    RECT r;
    GetClientRect(Parent, &r);
    HWND result = CreateWindowExW(WS_EX_CONTROLPARENT, wc.lpszClassName, NULL,
                                 WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
                                 0, 0, r.right, r.bottom, Parent, NULL, wc.hInstance, this);
    if (result)
    {
        Load();
        // WM_SIZE can arrive during creation, before the page has its data.
        Sizing = false;
        Reflow();
        ShowWindow(result, SW_SHOWNOACTIVATE);
    }
    Release();
    return result;
}

HWND
CreateSettingsPage(
    _In_ HWND Parent,
    _In_ IShellBrowser *Browser,
    _In_ int Id,
    _In_ REFGUID Scheme)
{
    if (!PageAllowed(Id))
        return NULL;
    DesktopPage *page = Id >= AccountsHome ? NewAccountsPage() :
                        Id >= PowerOptions ? NewPowerPage(Scheme) :
                        Id == SystemInfo ? NewSystemPage() :
                        Id >= NetworkCenter ? NewNetworkPage() :
                        Id == Resolution ? NewResolution() : NewPersonalization();
    return page ? page->Create(Parent, Browser, Id) : NULL;
}
}
