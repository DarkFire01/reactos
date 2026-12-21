/*
 * PROJECT:     ReactOS Win32k subsystem
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     DWM sprites and their redirection surfaces
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <win32k.h>
#include <reactos/dwmport.h>

DBG_DEFAULT_CHANNEL(UserMisc);

#ifndef WS_EX_NOREDIRECTIONBITMAP
#define WS_EX_NOREDIRECTIONBITMAP 0x00200000
#endif

typedef struct _DWM_SPRITE
{
    LIST_ENTRY Link;
    PWND Window;
    HWND Parent;
    ULONG64 Handle;
    PLOGICAL_SURFACE Surface;   /* none for a window created without a redirection bitmap */
    RECT WindowRect;
    RECT ClientRect;            /* as last sent */
    BOOLEAN Child;
    BOOLEAN Visible;
    BOOLEAN ActiveFrame;
    BOOLEAN RendersFrame;
    BOOLEAN Layered;            /* UpdateLayeredWindow gave it a layer, so its DCs draw nowhere */
    BOOLEAN HasRegion;          /* the DWM was last sent a window region */
    RECT FrameMargins;          /* as last sent: left, top, right, bottom */
} DWM_SPRITE, *PDWM_SPRITE;

/* Every sprite; only touched with the user lock held exclusively */
static LIST_ENTRY gDwmSprites = { &gDwmSprites, &gDwmSprites };
static ULONG64 gNextSprite = 0x100;
static ULONG gDwmChildSprites;

/* The window whose caption button the DWM last showed under the pointer */
static HWND ghwndDwmHover = NULL;

static
PDWM_SPRITE
IntDwmFindSprite(
    _In_ PWND Window)
{
    PLIST_ENTRY Entry;
    PDWM_SPRITE Sprite;

    for (Entry = gDwmSprites.Flink; Entry != &gDwmSprites; Entry = Entry->Flink)
    {
        Sprite = CONTAINING_RECORD(Entry, DWM_SPRITE, Link);
        if (Sprite->Window == Window)
            return Sprite;
    }
    return NULL;
}

/* A layered child draws into its own surface, as do its unredirected descendants. */
PWND
FASTCALL
IntDwmGetRedirectedWindow(
    _In_ PWND Window,
    _Out_opt_ HBITMAP *phbm)
{
    PWND Desktop = UserGetDesktopWindow();
    PWND TopLevel = Window;
    PDWM_SPRITE Sprite;

    if (phbm)
        *phbm = NULL;
    if (IsListEmpty(&gDwmSprites) || !Desktop || !Window)
        return NULL;

    Sprite = NULL;
    while (TopLevel->spwndParent)
    {
        if (gDwmChildSprites || TopLevel->spwndParent == Desktop)
            Sprite = IntDwmFindSprite(TopLevel);
        if (Sprite || TopLevel->spwndParent == Desktop)
            break;
        TopLevel = TopLevel->spwndParent;
    }

    /* Without a surface GDI draws where it always did, and the DWM shows none of it */
    if (!Sprite || !Sprite->Surface)
        return NULL;

    if (phbm)
        *phbm = Sprite->Surface->hbm;
    return TopLevel;
}

BOOLEAN
FASTCALL
IntDwmIsRedirected(
    _In_ PWND Window)
{
    return !IsListEmpty(&gDwmSprites) && IntDwmFindSprite(Window) != NULL;
}

/* The size of the surface a redirected top level window draws into */
BOOLEAN
FASTCALL
IntDwmGetSurfaceSize(
    _In_ PWND Window,
    _Out_ PSIZEL Size)
{
    PDWM_SPRITE Sprite = IntDwmFindSprite(Window);

    if (!Sprite || !Sprite->Surface)
    {
        Size->cx = Size->cy = 0;
        return FALSE;
    }
    *Size = Sprite->Surface->Size;
    return TRUE;
}

/* The DWM draws the frame of a window that has a sizing border or a caption, as dwmredir decides */
static
BOOLEAN
IntDwmRendersFrame(
    _In_ PWND Window)
{
    return Window->spwndParent == UserGetDesktopWindow() &&
           ((Window->style & WS_THICKFRAME) || (Window->style & WS_CAPTION) == WS_CAPTION);
}

/* Tells the window, and so the theme, whether the DWM draws its frame */
static
VOID
IntDwmSendNcRendering(
    _In_ PDWM_SPRITE Sprite,
    _In_ BOOLEAN Enabled)
{
    if (Sprite->RendersFrame == Enabled || (Sprite->Window->state & WNDS_DESTROYED))
        return;
    Sprite->RendersFrame = Enabled;
    co_IntSendMessageNoWait(UserHMGetHandle(Sprite->Window), WM_DWMNCRENDERINGCHANGED, Enabled, 0);
}

/* Where a rectangle of the window lands on the screen; one the DWM stretches lives at 96 DPI */
static
VOID
IntDwmScreenRect(
    _In_ PWND Window,
    _Inout_ PRECT Rect)
{
    if (Window->DpiVirtualized)
        UserDpiRectFromVirtual(Rect);
}

static
LONG
IntDwmScreenLength(
    _In_ PWND Window,
    _In_ LONG Length)
{
    return Window->DpiVirtualized ? UserDpiFromVirtual(Length) : Length;
}

/*
 * Where the frame the DWM draws ends: past the visible border the resize border is invisible, and
 * a maximized window shows none of its frame but the caption. False for a window not composed.
 */
BOOLEAN
FASTCALL
IntDwmGetFrameBounds(
    _In_ PWND Window,
    _Out_ PRECT Bounds)
{
    PDWM_SPRITE Sprite = IntDwmFindSprite(Window);
    const RECT *Margins;
    LONG Border;

    *Bounds = Window->rcWindow;
    IntDwmScreenRect(Window, Bounds);
    if (!Sprite)
        return FALSE;

    Margins = &Sprite->FrameMargins;
    Border = (gpsi->dmLogPixels + USER_DEFAULT_SCREEN_DPI / 2) / USER_DEFAULT_SCREEN_DPI;
    if (Window->style & WS_MAXIMIZE)
    {
        Bounds->left += Margins->left;
        Bounds->top += Margins->bottom;
        Bounds->right -= Margins->right;
        Bounds->bottom -= Margins->bottom;
    }
    else if (!(gspv.highcontrast.dwFlags & HCF_HIGHCONTRASTON))
    {
        Bounds->left += max(Margins->left - Border, 0);
        Bounds->right -= max(Margins->right - Border, 0);
        Bounds->bottom -= max(Margins->bottom - Border, 0);
    }
    return TRUE;
}

static
VOID
IntDwmDescribeWindow(
    _In_ PWND Window,
    _Out_ PDWM_SPRITE_WINDOW Info)
{
    RtlZeroMemory(Info, sizeof(*Info));
    Info->WindowRect = Window->rcWindow;
    Info->ClientRect = Window->rcClient;
    IntDwmScreenRect(Window, &Info->WindowRect);
    IntDwmScreenRect(Window, &Info->ClientRect);
    if (Window->DpiVirtualized)
    {
        Info->ContentDpi = USER_VIRTUAL_DPI;
        Info->ScreenDpi = gpsi->dmLogPixels;
    }
    Info->Style = Window->style;
    Info->ExStyle = Window->ExStyle;
    Info->ExStyle2 = Window->ExStyle2;
    Info->ActiveFrame = (Window->state & WNDS_ACTIVEFRAME) != 0;
    Info->DesktopId = (ULONG64)(ULONG_PTR)Window->head.rpdesk;
}

static
VOID
IntDwmSendUpdateSprite(
    _In_ PDWM_SPRITE Sprite,
    _In_ BOOLEAN NewSurface)
{
    DWM_UPDATE_SPRITE Message;
    BYTE Alpha;

    RtlZeroMemory(&Message, sizeof(Message));
    Message.Command = DWM_PORT_UPDATE_SPRITE;
    Message.Sprite = Sprite->Handle;
    Message.Flags = Sprite->Visible ? DWM_SPRITE_VISIBLE : 0;
    Message.HasInfo = TRUE;
    IntDwmDescribeWindow(Sprite->Window, &Message.Info);
    if (IntGetLayeredWindowLayer(Sprite->Window, &Message.Attributes))
    {
        Message.Flags |= DWM_SPRITE_LAYERED;
    }
    else if (IntGetLayeredWindowAlpha(Sprite->Window, &Alpha))
    {
        Message.Flags |= DWM_SPRITE_CONSTANT_ALPHA;
        Message.Attributes.Flags = ULW_ALPHA;
        Message.Attributes.Blend.BlendOp = AC_SRC_OVER;
        Message.Attributes.Blend.SourceConstantAlpha = Alpha;
    }
    if (Sprite->Surface)
    {
        if (NewSurface)
            Message.Flags |= DWM_SPRITE_NEW_SURFACE;
        Message.Surface = Sprite->Surface->Handle;
        Message.SurfaceKind = DWM_SURFACE_SECTION;
        Message.Width = Sprite->Surface->Size.cx;
        Message.Height = Sprite->Surface->Size.cy;
    }
    IntDwmSendMessage(&Message.Header, sizeof(Message));
}

/* An UpdateLayeredWindow image goes into the surface; the window itself draws nothing there */
static
VOID
IntDwmCopyLayer(
    _In_ PDWM_SPRITE Sprite,
    _In_opt_ const RECTL *prclDirty)
{
    PSURFACE psurf;
    RECTL rcl;
    ULONG64 Notify;

    if (!Sprite->Surface)
        return;

    psurf = SURFACE_ShareLockSurface(Sprite->Surface->hbm);
    if (!psurf)
        return;

    if (IntCopyLayeredWindowLayer(Sprite->Window, psurf, prclDirty))
    {
        rcl.left = 0;
        rcl.top = 0;
        rcl.right = psurf->SurfObj.sizlBitmap.cx;
        rcl.bottom = psurf->SurfObj.sizlBitmap.cy;
        if (prclDirty)
            RECTL_bIntersectRect(&rcl, &rcl, prclDirty);
        if (!RECTL_bIsEmptyRect(&rcl) && GreAccumulateLogicalSurfaceDirty(psurf, &rcl, &Notify))
        {
            if (!NT_SUCCESS(IntDwmNotifyDirtySprite(Notify)))
                GreCancelLogicalSurfaceNotify(psurf);
        }
    }
    SURFACE_ShareUnlockSurface(psurf);
}

/* The color a background brush paints: a system color index plus one, or a solid brush */
static
BOOLEAN
IntDwmGetFillColor(
    _In_opt_ HBRUSH Brush,
    _Out_ COLORREF *Color)
{
    PBRUSH pbrush;
    BOOLEAN Solid;

    *Color = 0;
    if (!Brush)
        return FALSE;

    if ((ULONG_PTR)Brush - 1 <= COLOR_MENUBAR)
    {
        *Color = IntGetSysColor((INT)((ULONG_PTR)Brush - 1));
        return TRUE;
    }

    pbrush = BRUSH_ShareLockBrush(Brush);
    if (!pbrush)
        return FALSE;
    Solid = (pbrush->flAttrs & BR_IS_SOLID) != 0;
    if (Solid)
        *Color = pbrush->BrushAttr.lbColor & 0x00FFFFFF;
    BRUSH_ShareUnlockBrush(pbrush);
    return Solid;
}

static
VOID
IntDwmFillSurfaceRect(
    _Inout_ PSURFACE psurf,
    _In_ LONG Left,
    _In_ LONG Top,
    _In_ LONG Right,
    _In_ LONG Bottom,
    _In_ COLORREF Color)
{
    ULONG Pixel = ((ULONG)GetRValue(Color) << 16) | ((ULONG)GetGValue(Color) << 8) | GetBValue(Color);
    PULONG Row;
    LONG x, y;

    for (y = Top; y < Bottom; y++)
    {
        Row = (PULONG)((PUCHAR)psurf->SurfObj.pvScan0 + y * psurf->SurfObj.lDelta);
        for (x = Left; x < Right; x++)
            Row[x] = Pixel;
    }
}

/**
 * @brief Gives a new redirection surface what the window showed before it paints into it.
 *
 * A resized window keeps its old pixels where they still fit and its class background past them;
 * a window composed for the first time with a frame starts in the window color.
 */
static
VOID
IntDwmPrepareNewSurface(
    _In_ PWND Window,
    _In_ PLOGICAL_SURFACE Surface,
    _In_opt_ PLOGICAL_SURFACE Old)
{
    PSURFACE psurf, psurfOld;
    COLORREF Color;
    BOOLEAN Fill;
    LONG Width, Height, CopyWidth = 0, CopyHeight = 0, y;

    if (Old)
    {
        Fill = IntDwmGetFillColor(Window->pcls->hbrBackground, &Color);
        /* Standard dialogs paint their own background and have no class brush. */
        if (!Fill && Window->pcls->atomClassName == gpsi->atomSysClass[ICLS_DIALOG] &&
            (Window->style & WS_CAPTION) == WS_CAPTION &&
            !(Window->ExStyle & (WS_EX_LAYERED | WS_EX_TRANSPARENT)))
        {
            Color = IntGetSysColor(COLOR_WINDOW);
            Fill = TRUE;
        }
    }
    else
    {
        if (Window->rcWindow.left == Window->rcClient.left && Window->rcWindow.top == Window->rcClient.top)
            return;
        Fill = TRUE;
        Color = IntGetSysColor(COLOR_WINDOW);
    }

    psurf = SURFACE_ShareLockSurface(Surface->hbm);
    if (!psurf)
        return;
    Width = psurf->SurfObj.sizlBitmap.cx;
    Height = psurf->SurfObj.sizlBitmap.cy;

    psurfOld = Old ? SURFACE_ShareLockSurface(Old->hbm) : NULL;
    if (psurfOld)
    {
        CopyWidth = min(Width, psurfOld->SurfObj.sizlBitmap.cx);
        CopyHeight = min(Height, psurfOld->SurfObj.sizlBitmap.cy);
        for (y = 0; y < CopyHeight; y++)
        {
            RtlCopyMemory((PUCHAR)psurf->SurfObj.pvScan0 + y * psurf->SurfObj.lDelta,
                          (PUCHAR)psurfOld->SurfObj.pvScan0 + y * psurfOld->SurfObj.lDelta,
                          CopyWidth * sizeof(ULONG));
        }
        SURFACE_ShareUnlockSurface(psurfOld);
    }

    if (Fill)
    {
        IntDwmFillSurfaceRect(psurf, CopyWidth, 0, Width, CopyHeight, Color);
        IntDwmFillSurfaceRect(psurf, 0, CopyHeight, Width, Height, Color);
    }
    SURFACE_ShareUnlockSurface(psurf);
}

static
VOID
IntDwmSendShowSprite(
    _In_ PDWM_SPRITE Sprite)
{
    DWM_SHOW_SPRITE Message;

    RtlZeroMemory(&Message, sizeof(Message));
    Message.Command = DWM_PORT_SHOW_SPRITE;
    Message.Sprite = Sprite->Handle;
    Message.Show = Sprite->Visible;
    IntDwmSendMessage(&Message.Header, sizeof(Message));
}

/* Places a sprite under the nearest sprite above it, or on top when there is none */
static
VOID
IntDwmSendZOrderSprite(
    _In_ PDWM_SPRITE Sprite)
{
    DWM_ZORDER_SPRITE Message;
    PDWM_SPRITE Above = NULL;
    PWND Window;

    for (Window = Sprite->Window->spwndPrev; Window && !Above; Window = Window->spwndPrev)
        Above = IntDwmFindSprite(Window);

    RtlZeroMemory(&Message, sizeof(Message));
    Message.Command = DWM_PORT_ZORDER_SPRITE;
    Message.Sprite = Sprite->Handle;
    Message.InsertAfter = Above ? Above->Handle : DWM_SPRITE_INSERT_TOP;
    IntDwmSendMessage(&Message.Header, sizeof(Message));
}

/*
 * The part of the window the DWM shows of what GDI drew: the window less its classic frame,
 * and at the top less the caption too, but never less than the client area.
 */
static
VOID
IntDwmCalculateContentRect(
    _In_ PWND Window,
    _Out_ PRECT Content,
    _Out_ PLONG BorderThickness)
{
    SIZE Border;
    LONG Caption = 0;
    ULONG Scope = UserDpiBeginWindowScope(Window);

    UserGetWindowBorders(Window->style, Window->ExStyle, &Border, FALSE);
    if ((Window->style & WS_CAPTION) == WS_CAPTION)
        Caption = UserGetSystemMetrics((Window->ExStyle & WS_EX_TOOLWINDOW) ? SM_CYSMCAPTION : SM_CYCAPTION);
    UserDpiEndWindowScope(Scope);

    *Content = Window->rcWindow;
    RECTL_vInflateRect((PRECTL)Content, -Border.cx, -Border.cy);
    Content->top += Caption;
    RECTL_bUnionRect((PRECTL)Content, (PRECTL)Content, (PRECTL)&Window->rcClient);
    RECTL_bIntersectRect((PRECTL)Content, (PRECTL)Content, (PRECTL)&Window->rcWindow);
    IntDwmScreenRect(Window, Content);
    *BorderThickness = IntDwmScreenLength(Window, Border.cx);
}

/* The frame of the window's style, whatever its client area covers; nothing for a window without one */
static
VOID
IntDwmSendFrameMargins(
    _In_ PDWM_SPRITE Sprite)
{
    PWND Window = Sprite->Window;
    DWM_FRAME_MARGINS_CHANGE Message;
    RECT Margins = { 0, 0, 0, 0 };
    SIZE Border;
    ULONG Scope;

    if (IntDwmRendersFrame(Window))
    {
        Scope = UserDpiBeginWindowScope(Window);
        UserGetWindowBorders(Window->style, Window->ExStyle, &Border, FALSE);
        Margins.left = Margins.right = Border.cx;
        Margins.top = Margins.bottom = Border.cy;
        if ((Window->style & WS_CAPTION) == WS_CAPTION)
            Margins.top += UserGetSystemMetrics((Window->ExStyle & WS_EX_TOOLWINDOW) ? SM_CYSMCAPTION : SM_CYCAPTION);
        UserDpiEndWindowScope(Scope);
        Margins.left = IntDwmScreenLength(Window, Margins.left);
        Margins.right = IntDwmScreenLength(Window, Margins.right);
        Margins.top = IntDwmScreenLength(Window, Margins.top);
        Margins.bottom = IntDwmScreenLength(Window, Margins.bottom);
    }
    if (RtlEqualMemory(&Margins, &Sprite->FrameMargins, sizeof(Margins)))
        return;
    Sprite->FrameMargins = Margins;

    RtlZeroMemory(&Message, sizeof(Message));
    Message.Command = DWM_PORT_FRAME_MARGINS_CHANGE;
    Message.Window = (ULONG64)(ULONG_PTR)UserHMGetHandle(Window);
    Message.Left = Margins.left;
    Message.Right = Margins.right;
    Message.Top = Margins.top;
    Message.Bottom = Margins.bottom;
    IntDwmSendMessage(&Message.Header, sizeof(Message));
}

static
VOID
IntDwmSendChildMoveSize(
    _In_ PWND Window)
{
    DWM_CHILD_MOVE_SIZE Message;

    RtlZeroMemory(&Message, sizeof(Message));
    Message.Command = DWM_PORT_CHILD_MOVE_SIZE;
    Message.Window = (ULONG64)(ULONG_PTR)UserHMGetHandle(Window);
    Message.WindowRect = Window->rcWindow;
    Message.ClientRect = Window->rcClient;
    IntDwmScreenRect(Window, &Message.WindowRect);
    IntDwmScreenRect(Window, &Message.ClientRect);
    IntDwmCalculateContentRect(Window, &Message.ContentRect, &Message.BorderThickness);
    IntDwmSendMessage(&Message.Header, sizeof(Message));
}

/* Sends the region SetWindowRgn gave a composed window, a message per handful of its rectangles */
VOID
FASTCALL
IntDwmNotifyWindowRegion(
    _In_ PWND Window)
{
    PDWM_SPRITE Sprite = IntDwmFindSprite(Window);
    static const RECTL Empty = { 0, 0, 0, 0 };
    DWM_VIS_RGN_UPDATE Message;
    PREGION Region = NULL;
    const RECTL *Rects = NULL;
    ULONG Total = 0;
    ULONG First = 0;
    ULONG Index;

    if (!Sprite)
        return;

    if (Window->hrgnClip)
        Region = REGION_LockRgn(Window->hrgnClip);
    if (Region)
    {
        Total = Region->rdh.nCount;
        Rects = Region->Buffer;
        if (!Total)
        {
            Total = 1;
            Rects = &Empty;
        }
    }

    /* Nothing to take back from a window that never had one */
    if (Total || Sprite->HasRegion)
    {
        Sprite->HasRegion = Total != 0;
        do
        {
            RtlZeroMemory(&Message, sizeof(Message));
            Message.Command = DWM_PORT_VIS_RGN_UPDATE;
            Message.Window = (ULONG64)(ULONG_PTR)UserHMGetHandle(Window);
            Message.First = First;
            Message.Total = Total;
            Message.Kind = DWM_VIS_RGN_WINDOW_REGION;
            Message.Count = min(Total - First, DWM_VIS_RGN_MAX_RECTS);
            for (Index = 0; Index < Message.Count; Index++)
            {
                Message.Rects[Index] = *(const RECT *)&Rects[First + Index];
                IntDwmScreenRect(Window, &Message.Rects[Index]);
            }
            IntDwmSendMessage(&Message.Header, FIELD_OFFSET(DWM_VIS_RGN_UPDATE, Rects) + Message.Count * sizeof(RECT));
            First += Message.Count;
        } while (First < Total);
    }

    if (Region)
        REGION_UnlockRgn(Region);
}

/* Redraws a window into the surface it now has */
static
VOID
IntDwmRepaintWindow(
    _In_ PWND Window)
{
    DceResetActiveDCEs(Window);
    co_UserRedrawWindow(Window, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
}

/* Skip GDI children that draw into their ancestor's bitmap. */
static
PWND
IntDwmVisualParent(
    _In_ PWND Window,
    _Out_ PBOOLEAN Visible)
{
    PWND Desktop = UserGetDesktopWindow();
    PWND Parent = Window->spwndParent;

    *Visible = (Window->style & WS_VISIBLE) != 0;
    while (Parent && Parent != Desktop && Parent->spwndParent != Desktop)
    {
        if (IntDwmFindSprite(Parent))
            break;
        if (!(Parent->style & WS_VISIBLE))
            *Visible = FALSE;
        Parent = Parent->spwndParent;
    }
    return Parent;
}

static
VOID
IntDwmLinkSprite(
    _Inout_ PDWM_SPRITE Sprite,
    _In_ PWND Parent)
{
    DWM_CHILD_LINK Link;
    DWM_CHILD_UNLINK Unlink;
    HWND Handle = UserHMGetHandle(Parent);
    PWND Window = Sprite->Window;
    PWND Above;

    if (Sprite->Parent == Handle)
        return;

    if (Sprite->Parent)
    {
        RtlZeroMemory(&Unlink, sizeof(Unlink));
        Unlink.Command = DWM_PORT_CHILD_UNLINK;
        Unlink.Window = (ULONG64)(ULONG_PTR)UserHMGetHandle(Window);
        Unlink.Parent = (ULONG64)(ULONG_PTR)Sprite->Parent;
        IntDwmSendMessage(&Unlink.Header, sizeof(Unlink));
    }

    if (Sprite->Child)
        gDwmChildSprites -= 1;
    Sprite->Child = Parent != UserGetDesktopWindow();
    if (Sprite->Child)
        gDwmChildSprites++;
    Sprite->Parent = Handle;

    for (Above = Window->spwndPrev; Above && !IntDwmFindSprite(Above); Above = Above->spwndPrev)
        ;

    RtlZeroMemory(&Link, sizeof(Link));
    Link.Command = DWM_PORT_CHILD_LINK;
    Link.Window = (ULONG64)(ULONG_PTR)UserHMGetHandle(Window);
    Link.Parent = (ULONG64)(ULONG_PTR)Handle;
    Link.InsertAfter = Above ? (ULONG64)(ULONG_PTR)UserHMGetHandle(Above) : 0;
    IntDwmSendMessage(&Link.Header, sizeof(Link));
}

static
BOOLEAN
IntDwmShouldCompose(
    _In_ PWND Window)
{
    return IntDwmIsKernelStarted() &&
           (Window->spwndParent == UserGetDesktopWindow() || (Window->ExStyle & WS_EX_LAYERED)) &&
           (Window->style & WS_VISIBLE) &&
           !(Window->state & WNDS_DESTROYED);
}

/* A redirected window keeps its sprite across changes of parent. */
static
VOID
IntDwmComposeWindow(
    _In_ PWND Window)
{
    DWM_CREATE_SPRITE Message;
    PDWM_SPRITE Sprite;
    PWND Parent;
    BOOLEAN Visible;

    if (!IntDwmShouldCompose(Window) || IntDwmFindSprite(Window))
        return;

    Parent = IntDwmVisualParent(Window, &Visible);
    if (!Parent)
        return;

    Sprite = ExAllocatePoolZero(PagedPool, sizeof(*Sprite), TAG_SPRITE);
    if (!Sprite)
        return;

    Sprite->Window = Window;
    Sprite->Handle = gNextSprite++;
    Sprite->WindowRect = Window->rcWindow;
    Sprite->ClientRect = Window->rcClient;
    Sprite->Visible = Visible;
    Sprite->ActiveFrame = (Window->state & WNDS_ACTIVEFRAME) != 0;
    if (!(Window->ExStyle & WS_EX_NOREDIRECTIONBITMAP))
    {
        Sprite->Surface = GreCreateLogicalSurface(Window->rcWindow.right - Window->rcWindow.left,
                                                  Window->rcWindow.bottom - Window->rcWindow.top,
                                                  Sprite->Handle);
        if (!Sprite->Surface)
        {
            ERR("No redirection surface for %p\n", UserHMGetHandle(Window));
            ExFreePoolWithTag(Sprite, TAG_SPRITE);
            return;
        }
        IntDwmPrepareNewSurface(Window, Sprite->Surface, NULL);
    }
    InsertTailList(&gDwmSprites, &Sprite->Link);
    if (Parent == UserGetDesktopWindow())
        Sprite->Parent = UserHMGetHandle(Parent);
    else
        IntDwmLinkSprite(Sprite, Parent);

    RtlZeroMemory(&Message, sizeof(Message));
    Message.Command = DWM_PORT_CREATE_SPRITE;
    Message.Sprite = Sprite->Handle;
    Message.Window = (ULONG64)(ULONG_PTR)UserHMGetHandle(Window);
    Message.Rect = Window->rcWindow;
    IntDwmScreenRect(Window, &Message.Rect);
    IntDwmDescribeWindow(Window, &Message.Info);
    Message.ExpWinVer = Window->head.pti->dwExpWinVer;
    IntDwmSendMessage(&Message.Header, sizeof(Message));

    IntDwmSendZOrderSprite(Sprite);
    IntDwmSendShowSprite(Sprite);
    IntDwmCopyLayer(Sprite, NULL);
    IntDwmSendUpdateSprite(Sprite, TRUE);
    IntDwmSendFrameMargins(Sprite);
    IntDwmSendChildMoveSize(Window);
    IntDwmNotifyWindowRegion(Window);
    IntDwmNotifyIconChange(Window);
    if (IntDwmRendersFrame(Window))
        IntDwmSendNcRendering(Sprite, TRUE);
    IntDwmRepaintWindow(Window);
}

static
VOID
IntDwmDestroySprite(
    _In_ PDWM_SPRITE Sprite,
    _In_ BOOLEAN Notify)
{
    DWM_SPRITE_HANDLE Message;

    RemoveEntryList(&Sprite->Link);
    if (Sprite->Child)
        gDwmChildSprites -= 1;
    if (ghwndDwmHover == UserHMGetHandle(Sprite->Window))
        ghwndDwmHover = NULL;
    IntDwmSendNcRendering(Sprite, FALSE);

    if (Notify)
    {
        RtlZeroMemory(&Message, sizeof(Message));
        Message.Command = DWM_PORT_DESTROY_SPRITE;
        Message.Sprite = Sprite->Handle;
        IntDwmSendMessage(&Message.Header, sizeof(Message));
    }

    /* Its DCs go back to the screen before the surface goes away */
    if (Sprite->Surface)
    {
        if (!(Sprite->Window->state & WNDS_DESTROYED))
            DceResetActiveDCEs(Sprite->Window);
        GreDeleteLogicalSurface(Sprite->Surface);
    }
    ExFreePoolWithTag(Sprite, TAG_SPRITE);
}

/* A move only moves the sprite; a new size needs a new surface and a repaint */
static
VOID
IntDwmMoveSprite(
    _In_ PDWM_SPRITE Sprite)
{
    PWND Window = Sprite->Window;
    PLOGICAL_SURFACE Old;
    LONG Width = Window->rcWindow.right - Window->rcWindow.left;
    LONG Height = Window->rcWindow.bottom - Window->rcWindow.top;
    BOOLEAN Resized;

    /* A new style can change the frame without moving the window */
    IntDwmSendFrameMargins(Sprite);
    if (RtlEqualMemory(&Sprite->WindowRect, &Window->rcWindow, sizeof(RECT)))
    {
        /* A recalculated frame moves the client area inside a window that stays put */
        if (!RtlEqualMemory(&Sprite->ClientRect, &Window->rcClient, sizeof(RECT)))
        {
            Sprite->ClientRect = Window->rcClient;
            IntDwmSendChildMoveSize(Window);
            IntDwmSendUpdateSprite(Sprite, FALSE);
        }
        return;
    }

    Resized = Width != Sprite->WindowRect.right - Sprite->WindowRect.left ||
              Height != Sprite->WindowRect.bottom - Sprite->WindowRect.top;
    Sprite->WindowRect = Window->rcWindow;
    Sprite->ClientRect = Window->rcClient;

    IntDwmSendChildMoveSize(Window);
    if (!Resized || !Sprite->Surface)
    {
        IntDwmSendUpdateSprite(Sprite, FALSE);
        return;
    }

    Old = Sprite->Surface;
    Sprite->Surface = GreCreateLogicalSurface(Width, Height, Sprite->Handle);
    if (!Sprite->Surface)
    {
        Sprite->Surface = Old;
        IntDwmSendUpdateSprite(Sprite, FALSE);
        return;
    }

    IntDwmPrepareNewSurface(Window, Sprite->Surface, Old);
    IntDwmCopyLayer(Sprite, NULL);
    IntDwmSendUpdateSprite(Sprite, TRUE);
    DceResetActiveDCEs(Window);
    GreDeleteLogicalSurface(Old);
    co_UserRedrawWindow(Window, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
}

/* UpdateLayeredWindow changed the image or how it blends */
VOID
FASTCALL
IntDwmLayeredWindowUpdated(
    _In_ PWND Window,
    _In_opt_ const RECTL *prclDirty)
{
    PDWM_SPRITE Sprite = IntDwmFindSprite(Window);

    if (!Sprite)
        return;

    if (!Sprite->Layered)
    {
        Sprite->Layered = TRUE;
        DceResetActiveDCEs(Window);
    }
    if (prclDirty)
        IntDwmCopyLayer(Sprite, prclDirty);
    IntDwmSendUpdateSprite(Sprite, FALSE);
}

static
VOID
IntDwmSyncSpriteParent(
    _Inout_ PDWM_SPRITE Sprite)
{
    BOOLEAN Visible;
    PWND Parent = IntDwmVisualParent(Sprite->Window, &Visible);

    if ((!Parent || !Visible) && Sprite->Visible)
    {
        Sprite->Visible = FALSE;
        IntDwmSendShowSprite(Sprite);
    }
    if (!Parent)
        return;

    if (Sprite->Parent != UserHMGetHandle(Parent))
    {
        IntDwmLinkSprite(Sprite, Parent);
        IntDwmSendNcRendering(Sprite, IntDwmRendersFrame(Sprite->Window));
        DceResetActiveDCEs(Sprite->Window);
        IntDwmSendFrameMargins(Sprite);
        IntDwmSendChildMoveSize(Sprite->Window);
        IntDwmSendUpdateSprite(Sprite, FALSE);
    }

    if (Visible && !Sprite->Visible)
    {
        Sprite->Visible = TRUE;
        IntDwmSendShowSprite(Sprite);
    }
}

/* Visit parents first and siblings from bottom to top. */
static
PWND
IntDwmNextInSubtree(
    _In_ PWND Root,
    _In_ PWND Window)
{
    if (Window->spwndChild)
    {
        Window = Window->spwndChild;
        while (Window->spwndNext)
            Window = Window->spwndNext;
        return Window;
    }

    while (Window != Root && !Window->spwndPrev)
        Window = Window->spwndParent;
    return Window == Root ? NULL : Window->spwndPrev;
}

/* SetWindowPos moves descendants without sending each one a position event. */
static
VOID
IntDwmSyncDescendants(
    _In_ PWND Window)
{
    PDWM_SPRITE Sprite;
    PWND Child;
    LONG Dx, Dy;

    if (!gDwmChildSprites)
        return;

    for (Child = IntDwmNextInSubtree(Window, Window); Child; Child = IntDwmNextInSubtree(Window, Child))
    {
        Sprite = IntDwmFindSprite(Child);
        if (!Sprite || !Sprite->Child)
            continue;

        IntDwmSyncSpriteParent(Sprite);
        Dx = Child->rcWindow.left - Sprite->WindowRect.left;
        Dy = Child->rcWindow.top - Sprite->WindowRect.top;
        if (Dx || Dy)
        {
            RECTL_vOffsetRect(&Sprite->WindowRect, Dx, Dy);
            RECTL_vOffsetRect(&Sprite->ClientRect, Dx, Dy);
            IntDwmSendChildMoveSize(Child);
        }
    }
}

/* A visible child can gain or lose a surface when its layered style changes. */
VOID
FASTCALL
IntDwmLayeredAttributesChanged(
    _In_ PWND Window)
{
    PDWM_SPRITE Sprite;

    if (!IntDwmIsKernelStarted())
        return;

    Sprite = IntDwmFindSprite(Window);
    if (Window->spwndParent != UserGetDesktopWindow())
    {
        if (!Sprite && (Window->ExStyle & WS_EX_LAYERED))
        {
            IntDwmComposeWindow(Window);
            IntDwmSyncDescendants(Window);
            return;
        }
        if (Sprite && !(Window->ExStyle & WS_EX_LAYERED))
        {
            IntDwmDestroySprite(Sprite, TRUE);
            IntDwmSyncDescendants(Window);
            IntDwmRepaintWindow(Window);
            return;
        }
    }
    if (Sprite)
        IntDwmSendUpdateSprite(Sprite, FALSE);
}

/* SetWindowPos gave the window a new rectangle; the surface follows before anything paints at the new size */
VOID
FASTCALL
IntDwmWindowRectChanged(
    _In_ PWND Window)
{
    PDWM_SPRITE Sprite = IntDwmFindSprite(Window);

    if (Sprite && Sprite->Visible)
        IntDwmMoveSprite(Sprite);
    IntDwmSyncDescendants(Window);
}

/* The screen's resolution changed under a window the DWM stretches; its rectangles stay, its scale does not */
VOID
FASTCALL
IntDwmScaleChanged(
    _In_ PWND Window)
{
    PDWM_SPRITE Sprite = IntDwmFindSprite(Window);

    if (!Sprite)
        return;
    IntDwmSendUpdateSprite(Sprite, FALSE);
    IntDwmSendFrameMargins(Sprite);
    IntDwmSendChildMoveSize(Window);
}

VOID
FASTCALL
IntDwmSpriteWinEvent(
    _In_ DWORD Event,
    _In_ PWND Window)
{
    PDWM_SPRITE Sprite;

    if (!gDwmChildSprites && Window->spwndParent != UserGetDesktopWindow() &&
        Event != EVENT_OBJECT_PARENTCHANGE && !(Window->ExStyle & WS_EX_LAYERED))
        return;

    Sprite = IntDwmFindSprite(Window);
    switch (Event)
    {
        case EVENT_OBJECT_SHOW:
            if (!Sprite)
            {
                IntDwmComposeWindow(Window);
            }
            else
            {
                IntDwmSyncSpriteParent(Sprite);
                if (Sprite->Visible)
                    IntDwmMoveSprite(Sprite);
            }
            IntDwmSyncDescendants(Window);
            break;

        case EVENT_OBJECT_PARENTCHANGE:
            if (Sprite)
                IntDwmSyncSpriteParent(Sprite);
            IntDwmSyncDescendants(Window);
            break;

        case EVENT_OBJECT_HIDE:
            if (Sprite && Sprite->Visible)
            {
                Sprite->Visible = FALSE;
                IntDwmSendShowSprite(Sprite);
            }
            IntDwmSyncDescendants(Window);
            break;

        case EVENT_OBJECT_LOCATIONCHANGE:
            if (Sprite)
                IntDwmMoveSprite(Sprite);
            break;

        case EVENT_OBJECT_REORDER:
            if (Sprite)
                IntDwmSendZOrderSprite(Sprite);
            break;

        case EVENT_OBJECT_DESTROY:
            if (Sprite)
                IntDwmDestroySprite(Sprite, TRUE);
            break;
    }
}

/* A window that goes away without its destroy event still loses its sprite */
VOID
FASTCALL
IntDwmWindowFreed(
    _In_ PWND Window)
{
    PDWM_SPRITE Sprite = IntDwmFindSprite(Window);

    if (Sprite)
        IntDwmDestroySprite(Sprite, TRUE);
    IntDwmSwapChainWindowFreed(Window);
}

VOID
FASTCALL
IntDwmComposeAll(VOID)
{
    PWND Desktop = UserGetDesktopWindow();
    PWND Window;

    if (!Desktop)
        return;

    for (Window = IntDwmNextInSubtree(Desktop, Desktop); Window; Window = IntDwmNextInSubtree(Desktop, Window))
        IntDwmComposeWindow(Window);
}

/* Takes every window off its sprite; the DWM is gone, so nothing is sent */
VOID
FASTCALL
IntDwmDecomposeAll(VOID)
{
    while (!IsListEmpty(&gDwmSprites))
        IntDwmDestroySprite(CONTAINING_RECORD(gDwmSprites.Flink, DWM_SPRITE, Link), FALSE);
}

VOID
FASTCALL
IntDwmNotifyActivation(
    _In_ PWND Window)
{
    DWM_ACTIVATION_CHANGE Message;
    PDWM_SPRITE Sprite = IntDwmFindSprite(Window);
    BOOLEAN Active = (Window->state & WNDS_ACTIVEFRAME) != 0;

    if (!Sprite || Sprite->ActiveFrame == Active)
        return;
    Sprite->ActiveFrame = Active;

    RtlZeroMemory(&Message, sizeof(Message));
    Message.Command = DWM_PORT_ACTIVATION_CHANGE;
    Message.Window = (ULONG64)(ULONG_PTR)UserHMGetHandle(Window);
    Message.Active = Active;
    IntDwmSendMessage(&Message.Header, sizeof(Message));
}

/* The DWM reads the text itself */
VOID
FASTCALL
IntDwmNotifyTextChange(
    _In_ PWND Window)
{
    DWM_WINDOW_HANDLE Message;

    if (!IntDwmFindSprite(Window))
        return;

    RtlZeroMemory(&Message, sizeof(Message));
    Message.Command = DWM_PORT_TEXT_CHANGE;
    Message.Window = (ULONG64)(ULONG_PTR)UserHMGetHandle(Window);
    IntDwmSendMessage(&Message.Header, sizeof(Message));
}

/* The icons WM_SETICON gave the window; without them the DWM falls back to the class icons */
VOID
FASTCALL
IntDwmNotifyIconChange(
    _In_ PWND Window)
{
    DWM_ICON_CHANGE Message;

    if (!IntDwmFindSprite(Window))
        return;

    RtlZeroMemory(&Message, sizeof(Message));
    Message.Command = DWM_PORT_ICON_CHANGE;
    Message.Window = (ULONG64)(ULONG_PTR)UserHMGetHandle(Window);
    Message.Icon = (ULONG64)(ULONG_PTR)UserGetProp(Window, gpsi->atomIconProp, TRUE);
    Message.SmallIcon = (ULONG64)(ULONG_PTR)UserGetProp(Window, gpsi->atomIconSmProp, TRUE);
    IntDwmSendMessage(&Message.Header, sizeof(Message));
}

static
BOOLEAN
co_IntDwmHitTestQuery(
    _In_ PWND Window,
    _In_ POINT Point,
    _In_ UINT Message,
    _In_ LONG Captured,
    _Out_ PUSHORT HitTest)
{
    DWM_HIT_TEST_QUERY Query;
    USER_REFERENCE_ENTRY Ref;
    NTSTATUS Status;

    *HitTest = HTNOWHERE;

    RtlZeroMemory(&Query, sizeof(Query));
    Query.Command = DWM_PORT_HIT_TEST_QUERY;
    Point = UserDpiWindowPointToScreen(Window, Point);
    Query.Window = (ULONG64)(ULONG_PTR)UserHMGetHandle(Window);
    Query.Message = Message;
    Query.Point = Point;
    Query.WParam = Captured != DWM_HIT_TEST_NONE ? MK_LBUTTON : 0;
    Query.LParam = MAKELONG(Point.x, Point.y);
    Query.Captured = Captured;
    Query.HitTest = DWM_HIT_TEST_NONE;

    UserRefObjectCo(Window, &Ref);
    Status = IntDwmSendSyncMessage(&Query.Header, sizeof(Query));
    UserDerefObjectCo(Window);

    if (!NT_SUCCESS(Status) || !Query.Handled)
        return FALSE;
    *HitTest = (USHORT)Query.HitTest;
    return TRUE;
}

/*
 * Asks the DWM about a point on the frame of a composed window before the window is sent
 * WM_NCHITTEST. The DWM claims its caption buttons and shows the one under the pointer as hot.
 */
BOOLEAN
FASTCALL
co_IntDwmHitTestFrame(
    _In_ PWND Window,
    _In_ POINT Point,
    _Out_ PUSHORT HitTest)
{
    *HitTest = HTNOWHERE;
    if (Window->spwndParent != UserGetDesktopWindow() || !IntDwmFindSprite(Window) ||
        RECTL_bPointInRect(&Window->rcClient, Point.x, Point.y))
        return FALSE;

    if (!co_IntDwmHitTestQuery(Window, Point, WM_MOUSEMOVE, DWM_HIT_TEST_NONE, HitTest))
    {
        if (ghwndDwmHover == UserHMGetHandle(Window))
            ghwndDwmHover = NULL;
        return FALSE;
    }

    ghwndDwmHover = UserHMGetHandle(Window);
    return TRUE;
}

/* Once the pointer is somewhere else, the DWM is told so it drops the hot button */
VOID
FASTCALL
co_IntDwmLeaveFrame(
    _In_opt_ PWND Found,
    _In_ POINT Point,
    _In_ USHORT HitTest)
{
    PWND Desktop = UserGetDesktopWindow();
    PWND Hover;
    PWND TopLevel = Found;
    USHORT Ignored;

    if (!ghwndDwmHover)
        return;

    Hover = ValidateHwndNoErr(ghwndDwmHover);
    if (!Hover)
    {
        ghwndDwmHover = NULL;
        return;
    }

    while (TopLevel && TopLevel->spwndParent && TopLevel->spwndParent != Desktop)
        TopLevel = TopLevel->spwndParent;

    /* Another thread's hit test of the same window says nothing about its frame */
    if (TopLevel == Hover &&
        (Found->head.pti != PsGetCurrentThreadWin32Thread() ||
         HitTest == HTMINBUTTON || HitTest == HTMAXBUTTON || HitTest == HTCLOSE || HitTest == HTHELP))
        return;

    ghwndDwmHover = NULL;
    co_IntDwmHitTestQuery(Hover, UserDpiScreenPointToWindow(Hover, Point), WM_MOUSEMOVE, DWM_HIT_TEST_NONE, &Ignored);
}

/* One step of tracking a caption button the DWM draws: TRUE while the pointer is on it */
BOOLEAN
FASTCALL
co_IntDwmTrackCaptionButton(
    _In_ PWND Window,
    _In_ POINT Point,
    _In_ LONG Captured)
{
    USHORT HitTest;

    if (!co_IntDwmHitTestQuery(Window, Point, WM_MOUSEMOVE, Captured, &HitTest))
        return FALSE;
    return Captured != DWM_HIT_TEST_NONE && HitTest == Captured;
}

NTSTATUS
NTAPI
IntDwmNotifyDirtySprite(
    _In_ ULONG64 Sprite)
{
    DWM_DIRTY_SPRITE Message;

    RtlZeroMemory(&Message, sizeof(Message));
    Message.Command = DWM_PORT_DIRTY_SPRITE;
    Message.DirtyFlags = 1;
    Message.Sprite = Sprite;
    return IntDwmSendMessage(&Message.Header, sizeof(Message));
}
