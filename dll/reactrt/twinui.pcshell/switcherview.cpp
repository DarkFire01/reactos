/*
 * PROJECT:     ReactOS Immersive Shell
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Win32 switcher view: a frame of DWM thumbnails standing in for the XAML hosts
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "multitaskingview.hpp"
#include <dwmapi.h>

extern "C" IMAGE_DOS_HEADER __ImageBase;

namespace
{
    constexpr WCHAR FrameClass[] = L"MultitaskingViewFrame";
    constexpr UINT_PTR RefreshTimer = 1;
    constexpr UINT RefreshPeriod = 500;
    constexpr size_t NoItem = static_cast<size_t>(-1);

    constexpr COLORREF FrameColor = RGB(32, 32, 32);
    constexpr COLORREF TileColor = RGB(44, 44, 44);
    constexpr COLORREF HoverColor = RGB(60, 60, 60);
    constexpr COLORREF SelectColor = RGB(0, 120, 215);
    constexpr COLORREF TextColor = RGB(240, 240, 240);
    constexpr COLORREF CloseHotColor = RGB(196, 43, 28);

    struct Tile
    {
        HWND Source = nullptr;
        HTHUMBNAIL Thumbnail = nullptr;
        HICON Icon = nullptr;
        HICON SmallIcon = nullptr;
        std::wstring Title;
        RECT Box = {};
        RECT Preview = {};
        RECT CloseBox = {};
    };

    /* What WM_GETICON answers, without waiting long on a hung window */
    HICON
    QueryIcon(
        _In_ HWND Window,
        _In_ WPARAM Kind)
    {
        DWORD_PTR Result = 0;

        if (SendMessageTimeoutW(Window, WM_GETICON, Kind, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 100, &Result) && Result)
            return reinterpret_cast<HICON>(Result);
        return nullptr;
    }

    HICON
    LargeIconOf(
        _In_ HWND Window)
    {
        HICON Icon = QueryIcon(Window, ICON_BIG);

        if (!Icon)
            Icon = reinterpret_cast<HICON>(GetClassLongPtrW(Window, GCLP_HICON));
        if (!Icon)
            Icon = LoadIconW(nullptr, IDI_APPLICATION);
        return Icon;
    }

    HICON
    SmallIconOf(
        _In_ HWND Window)
    {
        HICON Icon = QueryIcon(Window, ICON_SMALL2);

        if (!Icon)
            Icon = QueryIcon(Window, ICON_SMALL);
        if (!Icon)
            Icon = reinterpret_cast<HICON>(GetClassLongPtrW(Window, GCLP_HICONSM));
        if (!Icon)
            Icon = LargeIconOf(Window);
        return Icon;
    }

    std::wstring
    TitleOf(
        _In_ HWND Window)
    {
        WCHAR Buffer[256];
        DWORD_PTR Length = 0;

        Buffer[0] = UNICODE_NULL;
        if (!SendMessageTimeoutW(Window, WM_GETTEXT, ARRAYSIZE(Buffer), reinterpret_cast<LPARAM>(Buffer),
                                 SMTO_ABORTIFHUNG | SMTO_BLOCK, 100, &Length))
        {
            InternalGetWindowText(Window, Buffer, ARRAYSIZE(Buffer));
        }
        Buffer[ARRAYSIZE(Buffer) - 1] = UNICODE_NULL;
        return Buffer;
    }

    /* The size a window would show at, restored if it is minimized */
    SIZE
    SourceSizeOf(
        _In_ HWND Window)
    {
        RECT Rect = {};

        if (IsIconic(Window))
        {
            WINDOWPLACEMENT Placement = {};
            Placement.length = sizeof(Placement);
            if (GetWindowPlacement(Window, &Placement))
                Rect = Placement.rcNormalPosition;
        }
        else
        {
            GetWindowRect(Window, &Rect);
        }
        SIZE Size = { Rect.right - Rect.left, Rect.bottom - Rect.top };
        if (Size.cx <= 0 || Size.cy <= 0)
            Size = { 16, 10 };
        return Size;
    }

    /* Fits Size into Bounds, keeping its aspect ratio, centered */
    RECT
    FitInto(
        _In_ const RECT &Bounds,
        _In_ SIZE Size)
    {
        const LONG Width = Bounds.right - Bounds.left;
        const LONG Height = Bounds.bottom - Bounds.top;
        LONG FitWidth = Width;
        LONG FitHeight = MulDiv(Width, Size.cy, Size.cx);

        if (FitHeight > Height)
        {
            FitHeight = Height;
            FitWidth = MulDiv(Height, Size.cx, Size.cy);
        }
        RECT Result;
        Result.left = Bounds.left + (Width - FitWidth) / 2;
        Result.top = Bounds.top + (Height - FitHeight) / 2;
        Result.right = Result.left + FitWidth;
        Result.bottom = Result.top + FitHeight;
        return Result;
    }

    class Win32SwitcherView final : public mtv::ISwitcherView
    {
    public:
        Win32SwitcherView(
            _In_ mtv::SwitcherLayout Layout,
            _In_ mtv::ISwitcherViewSink *Sink) noexcept : m_Layout(Layout), m_Sink(Sink)
        {
        }

        ~Win32SwitcherView() override
        {
            ReleaseTiles();
            if (m_Window)
            {
                SetWindowLongPtrW(m_Window, GWLP_USERDATA, 0);
                DestroyWindow(m_Window);
            }
            if (m_Font)
                DeleteObject(m_Font);
        }

        HRESULT
        Show(
            _In_ const RECT &WorkArea,
            _In_ const std::vector<HWND> &Items,
            _In_ size_t Selected) override
        {
            HRESULT Status = EnsureWindow();
            if (FAILED(Status))
                return Status;

            m_WorkArea = WorkArea;
            Status = BuildTiles(Items);
            if (FAILED(Status))
                return Status;
            m_Selected = Selected;
            m_Hover = NoItem;
            Arrange();
            m_Visible = true;
            ShowWindow(m_Window, SW_SHOWNA);
            UpdateThumbnails();
            SetTimer(m_Window, RefreshTimer, RefreshPeriod, nullptr);
            InvalidateRect(m_Window, nullptr, FALSE);
            return S_OK;
        }

        VOID
        Hide() override
        {
            if (!m_Window)
                return;
            m_Visible = false;
            KillTimer(m_Window, RefreshTimer);
            ShowWindow(m_Window, SW_HIDE);
            ReleaseTiles();
        }

        VOID
        SetItems(
            _In_ const std::vector<HWND> &Items,
            _In_ size_t Selected) override
        {
            if (!m_Window || FAILED(BuildTiles(Items)))
                return;
            m_Selected = Selected;
            m_Hover = NoItem;
            Arrange();
            UpdateThumbnails();
            InvalidateRect(m_Window, nullptr, FALSE);
        }

        VOID
        Select(
            _In_ size_t Index) override
        {
            m_Selected = Index;
            if (m_Window)
                InvalidateRect(m_Window, nullptr, FALSE);
        }

        HRESULT
        TakeFocus() override
        {
            if (!m_Window)
                return E_UNEXPECTED;
            SetForegroundWindow(m_Window);
            SetFocus(m_Window);
            return S_OK;
        }

        size_t
        NeighborOf(
            _In_ size_t Index,
            _In_ UINT Direction) const override
        {
            const size_t Count = m_Tiles.size();

            if (!Count)
                return NoItem;
            if (Index >= Count)
                return 0;
            switch (Direction)
            {
                case mtv::ViewDirectionLeft:
                    return Index ? Index - 1 : Count - 1;
                case mtv::ViewDirectionRight:
                    return (Index + 1) % Count;
                case mtv::ViewDirectionUp:
                    return Index >= m_Columns ? Index - m_Columns : Index;
                case mtv::ViewDirectionDown:
                    return Index + m_Columns < Count ? Index + m_Columns : Index;
            }
            return Index;
        }

    private:
        HRESULT
        EnsureWindow()
        {
            static std::once_flag Registered;

            if (m_Window)
                return S_OK;

            std::call_once(Registered, [] {
                WNDCLASSEXW Class = {};
                Class.cbSize = sizeof(Class);
                Class.lpfnWndProc = WindowProc;
                Class.hInstance = reinterpret_cast<HINSTANCE>(&__ImageBase);
                Class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
                Class.lpszClassName = FrameClass;
                RegisterClassExW(&Class);
            });

            m_Window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, FrameClass, L"Task Switching", WS_POPUP,
                                       0, 0, 0, 0, nullptr, nullptr, reinterpret_cast<HINSTANCE>(&__ImageBase), this);
            if (!m_Window)
            {
                const DWORD Error = GetLastError();
                return Error ? HRESULT_FROM_WIN32(Error) : E_FAIL;
            }

            HDC Screen = GetDC(nullptr);
            m_Dpi = Screen ? GetDeviceCaps(Screen, LOGPIXELSY) : 96;
            if (Screen)
                ReleaseDC(nullptr, Screen);
            if (m_Dpi <= 0)
                m_Dpi = 96;

            NONCLIENTMETRICSW Metrics = {};
            Metrics.cbSize = sizeof(Metrics);
            if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(Metrics), &Metrics, 0))
                m_Font = CreateFontIndirectW(&Metrics.lfMessageFont);
            return S_OK;
        }

        INT
        Scale(
            _In_ INT Value) const
        {
            return MulDiv(Value, m_Dpi, 96);
        }

        HRESULT
        BuildTiles(
            _In_ const std::vector<HWND> &Items)
        {
            ReleaseTiles();
            try
            {
                m_Tiles.resize(Items.size());
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            for (size_t Index = 0; Index < Items.size(); Index++)
            {
                Tile &Item = m_Tiles[Index];
                Item.Source = Items[Index];
                Item.Icon = LargeIconOf(Item.Source);
                Item.SmallIcon = SmallIconOf(Item.Source);
                try
                {
                    Item.Title = TitleOf(Item.Source);
                }
                catch (...)
                {
                }
                if (FAILED(DwmRegisterThumbnail(m_Window, Item.Source, &Item.Thumbnail)))
                    Item.Thumbnail = nullptr;
            }
            return S_OK;
        }

        VOID
        ReleaseTiles()
        {
            for (Tile &Item : m_Tiles)
            {
                if (Item.Thumbnail)
                    DwmUnregisterThumbnail(Item.Thumbnail);
            }
            m_Tiles.clear();
        }

        /* Lays the tiles out in rows and sizes the frame around them */
        VOID
        Arrange()
        {
            const bool Grid = m_Layout == mtv::SwitcherLayout::Grid;
            const INT Padding = Scale(Grid ? 48 : 16);
            const INT Gap = Scale(Grid ? 24 : 12);
            const INT TitleHeight = Scale(32);
            const INT Inner = Scale(6);
            const LONG AreaWidth = m_WorkArea.right - m_WorkArea.left;
            const LONG AreaHeight = m_WorkArea.bottom - m_WorkArea.top;
            const LONG MaxWidth = Grid ? AreaWidth : AreaWidth - Scale(64);
            const LONG MaxHeight = Grid ? AreaHeight : AreaHeight * 4 / 5;
            const size_t Count = std::max<size_t>(m_Tiles.size(), 1);
            INT PreviewWidth = Scale(Grid ? 360 : 240);
            const INT MinimumWidth = Scale(80);
            size_t Columns = 1;
            size_t Rows = 1;

            for (;;)
            {
                const INT TileWidth = PreviewWidth + 2 * Inner;
                const INT TileHeight = TitleHeight + PreviewWidth * 5 / 8 + Inner;
                const LONG Fit = (MaxWidth - 2 * Padding + Gap) / (TileWidth + Gap);
                Columns = std::min<size_t>(Count, static_cast<size_t>(std::max<LONG>(Fit, 1)));
                Rows = (Count + Columns - 1) / Columns;
                const LONG Needed = 2 * Padding + static_cast<LONG>(Rows) * (TileHeight + Gap) - Gap;
                if (Needed <= MaxHeight || PreviewWidth <= MinimumWidth)
                    break;
                PreviewWidth = std::max(MinimumWidth, PreviewWidth * 9 / 10);
            }

            const INT TileWidth = PreviewWidth + 2 * Inner;
            const INT TileHeight = TitleHeight + PreviewWidth * 5 / 8 + Inner;
            const LONG ContentWidth = static_cast<LONG>(Columns) * (TileWidth + Gap) - Gap;
            const LONG ContentHeight = static_cast<LONG>(Rows) * (TileHeight + Gap) - Gap;

            RECT Frame;
            if (Grid)
            {
                Frame = m_WorkArea;
            }
            else
            {
                const LONG Width = ContentWidth + 2 * Padding;
                const LONG Height = ContentHeight + 2 * Padding;
                Frame.left = m_WorkArea.left + (AreaWidth - Width) / 2;
                Frame.top = m_WorkArea.top + (AreaHeight - Height) / 2;
                Frame.right = Frame.left + Width;
                Frame.bottom = Frame.top + Height;
            }

            const LONG FrameWidth = Frame.right - Frame.left;
            const LONG FrameHeight = Frame.bottom - Frame.top;
            const LONG Top = (FrameHeight - ContentHeight) / 2;
            m_Columns = Columns;
            for (size_t Index = 0; Index < m_Tiles.size(); Index++)
            {
                const size_t Row = Index / Columns;
                const size_t Column = Index % Columns;
                const size_t InRow = std::min(Columns, m_Tiles.size() - Row * Columns);
                const LONG RowWidth = static_cast<LONG>(InRow) * (TileWidth + Gap) - Gap;
                const LONG Left = (FrameWidth - RowWidth) / 2;
                Tile &Item = m_Tiles[Index];

                Item.Box.left = Left + static_cast<LONG>(Column) * (TileWidth + Gap);
                Item.Box.top = Top + static_cast<LONG>(Row) * (TileHeight + Gap);
                Item.Box.right = Item.Box.left + TileWidth;
                Item.Box.bottom = Item.Box.top + TileHeight;
                Item.Preview = { Item.Box.left + Inner, Item.Box.top + TitleHeight, Item.Box.right - Inner, Item.Box.bottom - Inner };
                Item.CloseBox = { Item.Box.right - TitleHeight, Item.Box.top, Item.Box.right, Item.Box.top + TitleHeight };
            }

            SetWindowPos(m_Window, HWND_TOPMOST, Frame.left, Frame.top, FrameWidth, FrameHeight, SWP_NOACTIVATE);
        }

        VOID
        UpdateThumbnails()
        {
            for (Tile &Item : m_Tiles)
            {
                if (!Item.Thumbnail)
                    continue;

                DWM_THUMBNAIL_PROPERTIES Properties = {};
                Properties.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE | DWM_TNP_OPACITY | DWM_TNP_SOURCECLIENTAREAONLY;
                Properties.rcDestination = FitInto(Item.Preview, SourceSizeOf(Item.Source));
                Properties.fVisible = TRUE;
                Properties.opacity = 255;
                Properties.fSourceClientAreaOnly = FALSE;
                if (FAILED(DwmUpdateThumbnailProperties(Item.Thumbnail, &Properties)))
                {
                    DwmUnregisterThumbnail(Item.Thumbnail);
                    Item.Thumbnail = nullptr;
                }
            }
        }

        size_t
        HitTest(
            _In_ POINT Point,
            _Out_ bool *OnClose) const
        {
            *OnClose = false;
            for (size_t Index = 0; Index < m_Tiles.size(); Index++)
            {
                if (!PtInRect(&m_Tiles[Index].Box, Point))
                    continue;
                *OnClose = PtInRect(&m_Tiles[Index].CloseBox, Point) != FALSE;
                return Index;
            }
            return NoItem;
        }

        VOID
        Paint(
            _In_ HDC Target)
        {
            RECT Client;
            GetClientRect(m_Window, &Client);

            HDC Memory = CreateCompatibleDC(Target);
            HBITMAP Bitmap = CreateCompatibleBitmap(Target, Client.right, Client.bottom);
            if (!Memory || !Bitmap)
            {
                if (Bitmap)
                    DeleteObject(Bitmap);
                if (Memory)
                    DeleteDC(Memory);
                return;
            }
            HGDIOBJ OldBitmap = SelectObject(Memory, Bitmap);
            HGDIOBJ OldFont = m_Font ? SelectObject(Memory, m_Font) : nullptr;

            FillSolid(Memory, Client, FrameColor);
            SetBkMode(Memory, TRANSPARENT);
            SetTextColor(Memory, TextColor);

            const INT Border = Scale(3);
            const INT IconSize = Scale(16);
            const INT LargeIcon = Scale(48);
            for (size_t Index = 0; Index < m_Tiles.size(); Index++)
            {
                const Tile &Item = m_Tiles[Index];
                const bool Selected = Index == m_Selected;
                const bool Hover = Index == m_Hover;

                if (Selected)
                {
                    RECT Outline = Item.Box;
                    InflateRect(&Outline, Border, Border);
                    FillSolid(Memory, Outline, SelectColor);
                }
                FillSolid(Memory, Item.Box, Hover ? HoverColor : TileColor);

                RECT TitleRect = { Item.Box.left + Scale(8), Item.Box.top, Item.CloseBox.left, Item.Preview.top };
                if (Item.SmallIcon)
                {
                    DrawIconEx(Memory, TitleRect.left, TitleRect.top + (TitleRect.bottom - TitleRect.top - IconSize) / 2,
                               Item.SmallIcon, IconSize, IconSize, 0, nullptr, DI_NORMAL);
                    TitleRect.left += IconSize + Scale(8);
                }
                DrawTextW(Memory, Item.Title.c_str(), -1, &TitleRect, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);

                if (Selected || Hover)
                {
                    if (Hover && m_HoverClose)
                        FillSolid(Memory, Item.CloseBox, CloseHotColor);
                    RECT Glyph = Item.CloseBox;
                    DrawTextW(Memory, L"\x00D7", -1, &Glyph, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX);
                }

                if (!Item.Thumbnail && Item.Icon)
                {
                    const RECT &Area = Item.Preview;
                    DrawIconEx(Memory, Area.left + (Area.right - Area.left - LargeIcon) / 2,
                               Area.top + (Area.bottom - Area.top - LargeIcon) / 2, Item.Icon, LargeIcon, LargeIcon,
                               0, nullptr, DI_NORMAL);
                }
            }

            BitBlt(Target, 0, 0, Client.right, Client.bottom, Memory, 0, 0, SRCCOPY);
            if (OldFont)
                SelectObject(Memory, OldFont);
            SelectObject(Memory, OldBitmap);
            DeleteObject(Bitmap);
            DeleteDC(Memory);
        }

        static VOID
        FillSolid(
            _In_ HDC Target,
            _In_ const RECT &Rect,
            _In_ COLORREF Color)
        {
            SetBkColor(Target, Color);
            ExtTextOutW(Target, 0, 0, ETO_OPAQUE, &Rect, nullptr, 0, nullptr);
        }

        VOID
        TrackHover(
            _In_ POINT Point)
        {
            bool OnClose;
            const size_t Index = HitTest(Point, &OnClose);

            if (!m_Tracking)
            {
                TRACKMOUSEEVENT Track = {};
                Track.cbSize = sizeof(Track);
                Track.dwFlags = TME_LEAVE;
                Track.hwndTrack = m_Window;
                m_Tracking = TrackMouseEvent(&Track) != FALSE;
            }
            if (Index == m_Hover && OnClose == m_HoverClose)
                return;
            const bool Moved = Index != m_Hover;
            m_Hover = Index;
            m_HoverClose = OnClose;
            InvalidateRect(m_Window, nullptr, FALSE);
            if (Moved && Index != NoItem)
                m_Sink->OnSelect(Index);
        }

        LRESULT
        HandleKey(
            _In_ UINT Message,
            _In_ WPARAM Key)
        {
            const bool Shift = GetKeyState(VK_SHIFT) < 0;

            switch (Key)
            {
                case VK_LEFT:
                    m_Sink->OnNavigate(mtv::ViewDirectionLeft);
                    break;
                case VK_RIGHT:
                    m_Sink->OnNavigate(mtv::ViewDirectionRight);
                    break;
                case VK_UP:
                    m_Sink->OnNavigate(mtv::ViewDirectionUp);
                    break;
                case VK_DOWN:
                    m_Sink->OnNavigate(mtv::ViewDirectionDown);
                    break;
                case VK_TAB:
                    m_Sink->OnNavigate(Shift ? mtv::ViewDirectionLeft : mtv::ViewDirectionRight);
                    break;
                case VK_RETURN:
                case VK_SPACE:
                    if (m_Selected < m_Tiles.size())
                        m_Sink->OnInvoke(m_Selected);
                    break;
                case VK_DELETE:
                    if (m_Selected < m_Tiles.size())
                        m_Sink->OnClose(m_Selected);
                    break;
                case VK_ESCAPE:
                    if (Message == WM_SYSKEYDOWN)
                        m_Sink->OnAltEscape();
                    else
                        m_Sink->OnDismissRequested();
                    break;
                default:
                    return 1;
            }
            return 0;
        }

        LRESULT
        HandleMessage(
            _In_ UINT Message,
            _In_ WPARAM WParam,
            _In_ LPARAM LParam)
        {
            switch (Message)
            {
                case WM_PAINT:
                {
                    PAINTSTRUCT PaintInfo;
                    HDC Target = BeginPaint(m_Window, &PaintInfo);
                    if (Target)
                    {
                        Paint(Target);
                        EndPaint(m_Window, &PaintInfo);
                    }
                    return 0;
                }
                case WM_ERASEBKGND:
                    return 1;
                case WM_MOUSEMOVE:
                    TrackHover({ CursorX(LParam), CursorY(LParam) });
                    return 0;
                case WM_MOUSELEAVE:
                    m_Tracking = false;
                    m_Hover = NoItem;
                    m_HoverClose = false;
                    InvalidateRect(m_Window, nullptr, FALSE);
                    return 0;
                case WM_LBUTTONUP:
                case WM_MBUTTONUP:
                {
                    bool OnClose;
                    const size_t Index = HitTest({ CursorX(LParam), CursorY(LParam) }, &OnClose);
                    if (Index == NoItem)
                    {
                        if (Message == WM_LBUTTONUP)
                            m_Sink->OnDismissRequested();
                    }
                    else if (OnClose || Message == WM_MBUTTONUP)
                    {
                        m_Sink->OnClose(Index);
                    }
                    else
                    {
                        m_Sink->OnInvoke(Index);
                    }
                    return 0;
                }
                case WM_KEYDOWN:
                case WM_SYSKEYDOWN:
                    if (!HandleKey(Message, WParam))
                        return 0;
                    break;
                case WM_KEYUP:
                case WM_SYSKEYUP:
                    if (WParam == VK_MENU || WParam == VK_LMENU || WParam == VK_RMENU)
                    {
                        m_Sink->OnAltReleased();
                        return 0;
                    }
                    break;
                case WM_ACTIVATE:
                    if (LOWORD(WParam) == WA_INACTIVE && m_Visible)
                        m_Sink->OnDismissRequested();
                    return 0;
                case WM_TIMER:
                    if (WParam == RefreshTimer)
                    {
                        m_Sink->OnRefresh();
                        if (m_Visible)
                            UpdateThumbnails();
                        return 0;
                    }
                    break;
                case WM_CLOSE:
                    m_Sink->OnDismissRequested();
                    return 0;
            }
            return DefWindowProcW(m_Window, Message, WParam, LParam);
        }

        static INT
        CursorX(
            _In_ LPARAM Param)
        {
            return static_cast<SHORT>(LOWORD(Param));
        }

        static INT
        CursorY(
            _In_ LPARAM Param)
        {
            return static_cast<SHORT>(HIWORD(Param));
        }

        static LRESULT
        CALLBACK
        WindowProc(
            _In_ HWND Window,
            _In_ UINT Message,
            _In_ WPARAM WParam,
            _In_ LPARAM LParam)
        {
            if (Message == WM_NCCREATE)
            {
                auto *Create = reinterpret_cast<CREATESTRUCTW *>(LParam);
                auto *Self = static_cast<Win32SwitcherView *>(Create->lpCreateParams);
                Self->m_Window = Window;
                SetWindowLongPtrW(Window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(Self));
            }

            auto *Self = reinterpret_cast<Win32SwitcherView *>(GetWindowLongPtrW(Window, GWLP_USERDATA));
            if (!Self)
                return DefWindowProcW(Window, Message, WParam, LParam);
            return Self->HandleMessage(Message, WParam, LParam);
        }

        mtv::SwitcherLayout m_Layout;
        mtv::ISwitcherViewSink *m_Sink;
        HWND m_Window = nullptr;
        HFONT m_Font = nullptr;
        INT m_Dpi = 96;
        RECT m_WorkArea = {};
        std::vector<Tile> m_Tiles;
        size_t m_Columns = 1;
        size_t m_Selected = NoItem;
        size_t m_Hover = NoItem;
        bool m_HoverClose = false;
        bool m_Tracking = false;
        bool m_Visible = false;
    };
}

HRESULT
mtv::CreateWin32SwitcherView(
    _In_ SwitcherLayout Layout,
    _In_ ISwitcherViewSink *Sink,
    _Out_ std::unique_ptr<ISwitcherView> *View) noexcept
{
    View->reset(new (std::nothrow) Win32SwitcherView(Layout, Sink));
    return *View ? S_OK : E_OUTOFMEMORY;
}
