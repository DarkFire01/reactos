#pragma once
#include "PanelCatalog.h"

namespace Panel
{
enum
{
    GoHome = 900, GoAppearance, GoPersonal, GoBackground, GoColor, GoResolution,
    GoSound, GoSaver, GoMouse, GoIcons, GoAdvanced, GoScale, GoAdapter,
    GoNetwork, GoConnections, GoWireless, GoInternet, GoDeviceManager,
    GoSystemAdvanced, GoComputerName, GoEnvironment, GoStartup, GoPerformance,
    GoVirtualMemory, GoLicense, GoCopySystem, GoPower,
    GoPlan, GoButtons, GoCreate, GoClassic, GoSystem, GoDefaults, GoDelete, GoMore,
    Headline, Caption, Footnote, Save, Cancel, Apply, Status,
    PageJump = WM_APP + 49
};

class DesktopPage
{
    static LRESULT CALLBACK WindowProc(HWND, UINT, WPARAM, LPARAM);
    LONG References;
    bool Sizing;
    int ScrollY;
    HBRUSH Pane;
    void Release();
    void Scroll(_In_ int Value);
    void Command(_In_ int Id, _In_ int Code);

protected:
    void PaintLink(_In_ const DRAWITEMSTRUCT &Draw);
    void Reflow();
    HWND Window;
    CComPtr<IShellBrowser> Browser;
    HFONT Font, Heading, Small, Underline;
    int Page, Dpi, Left, Space, Side;
    bool Contrast;

    virtual void Load() = 0;
    virtual int Layout() = 0;
    virtual void Select(_In_ int Id, _In_ int Code) = 0;
    virtual void Draw(_In_ const DRAWITEMSTRUCT &Draw) = 0;
    virtual LRESULT CustomDraw(_In_ const NMCUSTOMDRAW &Draw) { return CDRF_DODEFAULT; }
    virtual void Update(_In_ UINT Msg, _In_ WPARAM Param, _In_ LPARAM Data) {}

    int Px(_In_ int Value) const { return MulDiv(Value, Dpi, 96); }
    HWND Child(_In_ int Id) const { return GetDlgItem(Window, Id); }
    HWND Add(_In_ int Id, _In_z_ PCWSTR Class, _In_z_ PCWSTR Text, _In_ DWORD Style,
             _In_ int X, _In_ int Y, _In_ int Width, _In_ int Height, _In_ DWORD ExStyle = 0);
    HWND Label(_In_ int Id, _In_z_ PCWSTR Text, _In_ int X, _In_ int Y, _In_ int Width);
    HWND Button(_In_ int Id, _In_z_ PCWSTR Text, _In_ int X, _In_ int Y, _In_ int Width);
    HWND Link(_In_ int Id, _In_z_ PCWSTR Text, _In_ int X, _In_ int Y, _In_ int Width);
    HWND Combo(_In_ int Id, _In_ int X, _In_ int Y, _In_ int Width);
    void TitleText(_In_z_ PCWSTR Text, _In_z_ PCWSTR Detail);
    void Go(_In_ int Id, _In_opt_ const GUID *Scheme = NULL);
    GUID Destination = {};
    void Error(_In_z_ PCWSTR Text);
    void Text(_In_ HDC DC, _In_ RECT Area, _In_z_ PCWSTR Label, _In_ HFONT Face,
              _In_ COLORREF Color, _In_ UINT Align = DT_LEFT);
    void Tile(_In_ const DRAWITEMSTRUCT &Draw, _In_ bool Selected);
    virtual ~DesktopPage();

public:
    DesktopPage();
    HWND Create(_In_ HWND Parent, _In_ IShellBrowser *Site, _In_ int Id);
};

void Fill(_In_ HDC DC, _In_ RECT Area, _In_ COLORREF Color);
void Border(_In_ HDC DC, _In_ RECT Area, _In_ COLORREF Color);
DesktopPage *NewPersonalization();
DesktopPage *NewResolution();
DesktopPage *NewNetworkPage();
DesktopPage *NewSystemPage();
DesktopPage *NewPowerPage(_In_ REFGUID Scheme);
DesktopPage *NewAccountsPage();
HBITMAP Picture(_In_z_ PCWSTR Path, _In_ int Width, _In_ int Height);
HBITMAP Picture(_In_ IStream *Stream, _In_ int Width, _In_ int Height);
}
