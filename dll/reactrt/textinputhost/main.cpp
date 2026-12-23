/*
 * PROJECT:     ReactOS Text Input Host
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Touch keyboard window the input service shows and hides
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/*
 * Windows runs the touch keyboard as a XAML app in TextInputHost.exe. This host draws the keyboard with
 * GDI in a topmost window that never takes activation, so keys go to the window that has focus.
 */

#define WIN32_LEAN_AND_MEAN
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>

#include <textinputserver.hpp>

#include "layouts.hpp"

namespace
{
    /* CoreInputViewKind values the host handles */
    constexpr ULONG TihKindDefault = 0;
    constexpr ULONG TihKindKeyboard = 1;
    constexpr ULONG TihKindEmoji = 3;
    constexpr ULONG TihKindSymbols = 4;
    constexpr ULONG TihSupportedKinds = (1UL << TihKindDefault) | (1UL << TihKindKeyboard) | (1UL << TihKindEmoji) | (1UL << TihKindSymbols);

    /* CoreInputViewOcclusionKind_Docked */
    constexpr ULONG TihOcclusionDocked = 0;

    constexpr UINT_PTR TihRepeatTimer = 1;
    constexpr UINT TihKeyGap = 6;
    constexpr UINT TihMaximumKeys = 16;

    struct TIH_STATE
    {
        HWND Window;
        BOOLEAN Visible;
        ULONG Kind;
        TIH_PAGE Page;
        BOOLEAN Shift;
        BOOLEAN CapsLock;
        DWORD LastShiftTime;
        const TIH_KEY *Pressed;
        ULONG ReportSequence;
        RECT KeyRects[TihRowCount][TihMaximumKeys];
        HFONT Font;
    };

    TIH_STATE Tih;

    VOID
    TihReportView(VOID)
    {
        TIS_KEYBOARD_VIEW View = {};
        COPYDATASTRUCT Data;
        DWORD_PTR Result;
        RECT Window;
        HWND Server;

        Server = FindWindowExW(HWND_MESSAGE, nullptr, TIS_SERVER_WINDOW_CLASS, nullptr);
        if (!Server)
            return;

        Tih.ReportSequence += 1;
        View.Visible = Tih.Visible;
        View.Kind = Tih.Kind;
        View.SupportedKinds = TihSupportedKinds;
        if (Tih.Visible && GetWindowRect(Tih.Window, &Window))
        {
            View.Count = 1;
            View.Occlusions[0].Id = Tih.ReportSequence;
            View.Occlusions[0].X = static_cast<FLOAT>(Window.left);
            View.Occlusions[0].Y = static_cast<FLOAT>(Window.top);
            View.Occlusions[0].Width = static_cast<FLOAT>(Window.right - Window.left);
            View.Occlusions[0].Height = static_cast<FLOAT>(Window.bottom - Window.top);
            View.Occlusions[0].Kind = TihOcclusionDocked;
        }

        Data.dwData = TisViewReportData;
        Data.cbData = sizeof(View);
        Data.lpData = &View;
        SendMessageTimeoutW(Server, WM_COPYDATA, reinterpret_cast<WPARAM>(Tih.Window), reinterpret_cast<LPARAM>(&Data),
                            SMTO_ABORTIFHUNG, 1000, &Result);
    }

    /* Docked along the bottom of the work area of the monitor the focused window is on */
    VOID
    TihPlaceWindow(VOID)
    {
        MONITORINFO Monitor = {};
        HWND Foreground = GetForegroundWindow();
        LONG Width;
        LONG Height;
        LONG WorkHeight;

        Monitor.cbSize = sizeof(Monitor);
        if (!GetMonitorInfoW(MonitorFromWindow(Foreground, MONITOR_DEFAULTTOPRIMARY), &Monitor))
            return;

        Width = Monitor.rcWork.right - Monitor.rcWork.left;
        WorkHeight = Monitor.rcWork.bottom - Monitor.rcWork.top;
        Height = WorkHeight * 2 / 5;
        if (Height < 200)
            Height = 200;
        if (Height > 340)
            Height = 340;
        if (Height > WorkHeight)
            Height = WorkHeight;

        SetWindowPos(Tih.Window, HWND_TOPMOST, Monitor.rcWork.left, Monitor.rcWork.bottom - Height, Width, Height, SWP_NOACTIVATE);
    }

    /* Rows split the height evenly; keys split each row by their width units */
    VOID
    TihLayoutKeys(VOID)
    {
        RECT Client;
        LONG RowHeight;

        ZeroMemory(Tih.KeyRects, sizeof(Tih.KeyRects));
        if (!GetClientRect(Tih.Window, &Client))
            return;
        RowHeight = (Client.bottom - TihKeyGap) / TihRowCount;

        for (UINT Row = 0; Row < TihRowCount; Row++)
        {
            const TIH_ROW &Keys = TihLayout::Pages[Tih.Page][Row];
            UINT Units = 0;
            LONG Left = TihKeyGap;
            LONG Available = Client.right - TihKeyGap;

            for (UINT Index = 0; Index < Keys.Count; Index++)
                Units += Keys.Keys[Index].Width;
            if (!Units)
                continue;

            for (UINT Index = 0; Index < Keys.Count && Index < TihMaximumKeys; Index++)
            {
                RECT &Rect = Tih.KeyRects[Row][Index];

                Rect.left = Left;
                Rect.top = TihKeyGap + static_cast<LONG>(Row) * RowHeight;
                Rect.right = Left + MulDiv(Available - TihKeyGap, Keys.Keys[Index].Width, Units) - TihKeyGap;
                Rect.bottom = Rect.top + RowHeight - TihKeyGap;
                Left = Rect.right + TihKeyGap;
            }
        }
    }

    const TIH_KEY *
    TihHitTest(
        _In_ POINT Point)
    {
        for (UINT Row = 0; Row < TihRowCount; Row++)
        {
            const TIH_ROW &Keys = TihLayout::Pages[Tih.Page][Row];

            for (UINT Index = 0; Index < Keys.Count && Index < TihMaximumKeys; Index++)
            {
                if (PtInRect(&Tih.KeyRects[Row][Index], Point))
                    return &Keys.Keys[Index];
            }
        }
        return nullptr;
    }

    VOID
    TihSendKey(
        _In_ WORD Key,
        _In_ BOOLEAN Up)
    {
        INPUT Input = {};

        Input.type = INPUT_KEYBOARD;
        Input.ki.wVk = Key;
        Input.ki.wScan = static_cast<WORD>(MapVirtualKeyW(Key, MAPVK_VK_TO_VSC));
        if (Up)
            Input.ki.dwFlags |= KEYEVENTF_KEYUP;
        if (Key == VK_LEFT || Key == VK_RIGHT || Key == VK_UP || Key == VK_DOWN || Key == VK_DELETE)
            Input.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
        SendInput(1, &Input, sizeof(Input));
    }

    VOID
    TihSendUnit(
        _In_ WCHAR Unit,
        _In_ BOOLEAN Up)
    {
        INPUT Input = {};

        Input.type = INPUT_KEYBOARD;
        Input.ki.wScan = Unit;
        Input.ki.dwFlags = KEYEVENTF_UNICODE | (Up ? KEYEVENTF_KEYUP : 0);
        SendInput(1, &Input, sizeof(Input));
    }

    /*
     * Characters the keyboard layout has a key for go in as that key, so applications see ordinary key
     * strokes. Anything else, emoji included, goes in as Unicode packets.
     */
    VOID
    TihSendText(
        _In_ PCWSTR Text)
    {
        const BOOLEAN Upper = Tih.Shift || Tih.CapsLock;

        for (PCWSTR Current = Text; *Current; Current++)
        {
            WCHAR Character = *Current;
            SHORT Mapping;

            if (Upper && IsCharLowerW(Character))
                CharUpperBuffW(&Character, 1);

            Mapping = (Character >= 0xD800 && Character <= 0xDFFF) ? -1 : VkKeyScanW(Character);
            if (Mapping == -1 || (HIBYTE(Mapping) & 6))
            {
                TihSendUnit(Character, FALSE);
                TihSendUnit(Character, TRUE);
                continue;
            }

            if (HIBYTE(Mapping) & 1)
                TihSendKey(VK_SHIFT, FALSE);
            TihSendKey(LOBYTE(Mapping), FALSE);
            TihSendKey(LOBYTE(Mapping), TRUE);
            if (HIBYTE(Mapping) & 1)
                TihSendKey(VK_SHIFT, TRUE);
        }
    }

    VOID
    TihSetPage(
        _In_ TIH_PAGE Page)
    {
        Tih.Page = Page;
        Tih.Shift = FALSE;
        Tih.CapsLock = FALSE;
        TihLayoutKeys();
        InvalidateRect(Tih.Window, nullptr, FALSE);
    }

    VOID
    TihShowKeyboard(
        _In_ ULONG Kind)
    {
        Tih.Kind = Kind;
        if (Kind == TihKindEmoji)
            Tih.Page = TihPageEmoji;
        else if (Kind == TihKindSymbols)
            Tih.Page = TihPageSymbols;
        else
            Tih.Page = TihPageLetters;
        Tih.Shift = FALSE;
        Tih.CapsLock = FALSE;

        TihPlaceWindow();
        TihLayoutKeys();
        ShowWindow(Tih.Window, SW_SHOWNOACTIVATE);
        InvalidateRect(Tih.Window, nullptr, FALSE);
        Tih.Visible = TRUE;
        TihReportView();
    }

    VOID
    TihHideKeyboard(VOID)
    {
        KillTimer(Tih.Window, TihRepeatTimer);
        if (GetCapture() == Tih.Window)
            ReleaseCapture();
        Tih.Pressed = nullptr;
        ShowWindow(Tih.Window, SW_HIDE);
        if (!Tih.Visible)
            return;
        Tih.Visible = FALSE;
        TihReportView();
    }

    VOID
    TihActivate(
        _In_ const TIH_KEY *Key)
    {
        switch (Key->Action)
        {
            case TihText:
                TihSendText(Key->Text);
                if (Tih.Shift && !Tih.CapsLock)
                {
                    Tih.Shift = FALSE;
                    InvalidateRect(Tih.Window, nullptr, FALSE);
                }
                break;

            case TihKey:
                TihSendKey(Key->Value, FALSE);
                TihSendKey(Key->Value, TRUE);
                break;

            /* A second tap within the double click time locks the shift */
            case TihShift:
            {
                const DWORD Now = GetTickCount();

                if (Tih.CapsLock)
                {
                    Tih.CapsLock = FALSE;
                    Tih.Shift = FALSE;
                }
                else if (Tih.Shift && Now - Tih.LastShiftTime <= GetDoubleClickTime())
                {
                    Tih.CapsLock = TRUE;
                }
                else
                {
                    Tih.Shift = !Tih.Shift;
                }
                Tih.LastShiftTime = Now;
                InvalidateRect(Tih.Window, nullptr, FALSE);
                break;
            }

            case TihPage:
                TihSetPage(static_cast<TIH_PAGE>(Key->Value));
                break;

            case TihHide:
                TihHideKeyboard();
                break;
        }
    }

    BOOLEAN
    TihRepeats(
        _In_ const TIH_KEY *Key)
    {
        return Key->Action == TihKey && Key->Value != VK_RETURN && Key->Value != VK_TAB;
    }

    VOID
    TihPaint(
        _In_ HDC Target)
    {
        RECT Client;
        HDC Memory;
        HBITMAP Bitmap;
        HGDIOBJ OldBitmap;
        HGDIOBJ OldFont;
        HGDIOBJ OldPen;
        HBRUSH Background = CreateSolidBrush(RGB(32, 32, 32));
        HBRUSH Normal = CreateSolidBrush(RGB(62, 62, 62));
        HBRUSH Special = CreateSolidBrush(RGB(46, 46, 46));
        HBRUSH Active = CreateSolidBrush(RGB(0, 103, 192));
        HBRUSH Down = CreateSolidBrush(RGB(96, 96, 96));

        GetClientRect(Tih.Window, &Client);
        Memory = CreateCompatibleDC(Target);
        Bitmap = CreateCompatibleBitmap(Target, Client.right, Client.bottom);
        OldBitmap = SelectObject(Memory, Bitmap);
        OldFont = SelectObject(Memory, Tih.Font);
        OldPen = SelectObject(Memory, GetStockObject(NULL_PEN));

        FillRect(Memory, &Client, Background);
        SetBkMode(Memory, TRANSPARENT);
        SetTextColor(Memory, RGB(255, 255, 255));

        for (UINT Row = 0; Row < TihRowCount; Row++)
        {
            const TIH_ROW &Keys = TihLayout::Pages[Tih.Page][Row];

            for (UINT Index = 0; Index < Keys.Count && Index < TihMaximumKeys; Index++)
            {
                const TIH_KEY *Key = &Keys.Keys[Index];
                RECT Rect = Tih.KeyRects[Row][Index];
                HBRUSH Fill = (Key->Action == TihText) ? Normal : Special;
                WCHAR Label[8];

                if (Key->Action == TihShift && (Tih.Shift || Tih.CapsLock))
                    Fill = Active;
                if (Key == Tih.Pressed)
                    Fill = Down;

                SelectObject(Memory, Fill);
                RoundRect(Memory, Rect.left, Rect.top, Rect.right, Rect.bottom, 8, 8);

                lstrcpynW(Label, Key->Label, ARRAYSIZE(Label));
                if (Key->Action == TihText && (Tih.Shift || Tih.CapsLock))
                    CharUpperW(Label);
                DrawTextW(Memory, Label, -1, &Rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            }
        }

        BitBlt(Target, 0, 0, Client.right, Client.bottom, Memory, 0, 0, SRCCOPY);

        SelectObject(Memory, OldPen);
        SelectObject(Memory, OldFont);
        SelectObject(Memory, OldBitmap);
        DeleteObject(Bitmap);
        DeleteDC(Memory);
        DeleteObject(Background);
        DeleteObject(Normal);
        DeleteObject(Special);
        DeleteObject(Active);
        DeleteObject(Down);
    }

    VOID
    TihUpdateFont(VOID)
    {
        RECT Client;
        LONG Height;

        if (!GetClientRect(Tih.Window, &Client))
            return;
        Height = Client.bottom / static_cast<LONG>(TihRowCount) * 2 / 5;
        if (Height < 12)
            Height = 12;
        if (Tih.Font)
            DeleteObject(Tih.Font);
        Tih.Font = CreateFontW(-Height, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                               CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    }

    LRESULT
    CALLBACK
    TihWindowProc(
        _In_ HWND Window,
        _In_ UINT Message,
        _In_ WPARAM WParam,
        _In_ LPARAM LParam)
    {
        switch (Message)
        {
            case WM_MOUSEACTIVATE:
                return MA_NOACTIVATE;

            case WM_LBUTTONDOWN:
            {
                const POINT Point = { static_cast<SHORT>(LOWORD(LParam)), static_cast<SHORT>(HIWORD(LParam)) };

                Tih.Pressed = TihHitTest(Point);
                if (!Tih.Pressed)
                    return 0;
                SetCapture(Window);
                InvalidateRect(Window, nullptr, FALSE);
                if (TihRepeats(Tih.Pressed))
                {
                    TihActivate(Tih.Pressed);
                    SetTimer(Window, TihRepeatTimer, 500, nullptr);
                }
                return 0;
            }

            case WM_LBUTTONUP:
            {
                const POINT Point = { static_cast<SHORT>(LOWORD(LParam)), static_cast<SHORT>(HIWORD(LParam)) };
                const TIH_KEY *Pressed = Tih.Pressed;

                KillTimer(Window, TihRepeatTimer);
                Tih.Pressed = nullptr;
                if (GetCapture() == Window)
                    ReleaseCapture();
                InvalidateRect(Window, nullptr, FALSE);
                if (Pressed && !TihRepeats(Pressed) && TihHitTest(Point) == Pressed)
                    TihActivate(Pressed);
                return 0;
            }

            case WM_TIMER:
                if (WParam == TihRepeatTimer && Tih.Pressed)
                {
                    SetTimer(Window, TihRepeatTimer, 50, nullptr);
                    TihActivate(Tih.Pressed);
                }
                return 0;

            case WM_CAPTURECHANGED:
                if (reinterpret_cast<HWND>(LParam) != Window && Tih.Pressed)
                {
                    KillTimer(Window, TihRepeatTimer);
                    Tih.Pressed = nullptr;
                    InvalidateRect(Window, nullptr, FALSE);
                }
                return 0;

            case WM_SIZE:
                TihUpdateFont();
                TihLayoutKeys();
                InvalidateRect(Window, nullptr, FALSE);
                return 0;

            case WM_ERASEBKGND:
                return 1;

            case WM_PAINT:
            {
                PAINTSTRUCT Paint;
                HDC Target = BeginPaint(Window, &Paint);

                if (Target)
                {
                    TihPaint(Target);
                    EndPaint(Window, &Paint);
                }
                return 0;
            }

            case WM_DISPLAYCHANGE:
            case WM_SETTINGCHANGE:
                if (Tih.Visible)
                {
                    TihPlaceWindow();
                    TihReportView();
                }
                break;

            case TisHostRequestMessage:
                if (WParam == TisActionShow)
                    TihShowKeyboard(static_cast<ULONG>(LParam));
                else
                    TihHideKeyboard();
                return 0;

            case WM_CLOSE:
                TihHideKeyboard();
                return 0;

            case WM_DESTROY:
                if (Tih.Visible)
                {
                    Tih.Visible = FALSE;
                    TihReportView();
                }
                PostQuitMessage(0);
                return 0;
        }
        return DefWindowProcW(Window, Message, WParam, LParam);
    }

    /* "-ShowKind:<kind>" from the input service; FALSE when the host only starts */
    BOOLEAN
    TihParseShowKind(
        _In_ PCWSTR CommandLine,
        _Out_ ULONG *Kind)
    {
        static const WCHAR Switch[] = L"-ShowKind:";
        PCWSTR Found = nullptr;
        ULONG Value = 0;

        *Kind = 0;
        for (PCWSTR Current = CommandLine; Current && *Current; Current++)
        {
            if (CompareStringW(LOCALE_INVARIANT, NORM_IGNORECASE, Current, ARRAYSIZE(Switch) - 1, Switch, ARRAYSIZE(Switch) - 1) ==
                CSTR_EQUAL)
            {
                Found = Current + ARRAYSIZE(Switch) - 1;
                break;
            }
        }
        if (!Found)
            return FALSE;
        while (*Found >= L'0' && *Found <= L'9')
        {
            Value = Value * 10 + static_cast<ULONG>(*Found - L'0');
            Found++;
        }
        *Kind = Value;
        return TRUE;
    }
}

INT
WINAPI
wWinMain(
    _In_ HINSTANCE Instance,
    _In_opt_ HINSTANCE Previous,
    _In_ LPWSTR CommandLine,
    _In_ INT Show)
{
    WNDCLASSEXW Class = {};
    HANDLE Mutex;
    BOOLEAN ShowNow;
    ULONG Kind;
    MSG Message;

    UNREFERENCED_PARAMETER(Previous);
    UNREFERENCED_PARAMETER(Show);

    ShowNow = TihParseShowKind(CommandLine, &Kind);

    /* One keyboard per session; a second start hands its request to the first */
    Mutex = CreateMutexW(nullptr, FALSE, L"Local\\ReactOS.TextInputHost");
    if (Mutex && GetLastError() == ERROR_ALREADY_EXISTS)
    {
        HWND Running = FindWindowW(TIS_HOST_WINDOW_CLASS, nullptr);

        if (Running && ShowNow)
            PostMessageW(Running, TisHostRequestMessage, TisActionShow, Kind);
        CloseHandle(Mutex);
        return 0;
    }

    Class.cbSize = sizeof(Class);
    Class.lpfnWndProc = TihWindowProc;
    Class.hInstance = Instance;
    Class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    Class.lpszClassName = TIS_HOST_WINDOW_CLASS;
    if (!RegisterClassExW(&Class))
        return 1;

    Tih.Window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, TIS_HOST_WINDOW_CLASS, L"Touch keyboard",
                                 WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, Instance, nullptr);
    if (!Tih.Window)
        return 1;

    if (ShowNow)
        TihShowKeyboard(Kind);

    while (GetMessageW(&Message, nullptr, 0, 0) > 0)
    {
        TranslateMessage(&Message);
        DispatchMessageW(&Message);
    }

    if (Tih.Font)
        DeleteObject(Tih.Font);
    if (Mutex)
        CloseHandle(Mutex);
    return static_cast<INT>(Message.wParam);
}
