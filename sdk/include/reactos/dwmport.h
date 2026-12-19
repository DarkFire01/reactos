/*
 * PROJECT:     ReactOS Desktop Window Manager
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Messages win32k sends to the DWM session port
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Window state changes, sent as kernel datagrams after DwmKernelStartup */
#define DWM_PORT_WINDOW_NOTIFICATION 0x40000100

typedef struct _DWM_WINDOW_NOTIFICATION
{
    PORT_MESSAGE Header;
    ULONG Command;
    ULONG Event;
    ULONG64 Window;
    ULONG64 InsertAfter;
    RECT WindowRect;
    RECT ClientRect;
    ULONG Style;
    ULONG ExStyle;
    ULONG ProcessId;
    ULONG Reserved;
} DWM_WINDOW_NOTIFICATION, *PDWM_WINDOW_NOTIFICATION;

/*
 * A sprite represents a redirected window. The command values and
 * payload sizes are the ones Windows sends, and the receiver requires the sizes exactly.
 */
#define DWM_PORT_CREATE_SPRITE      0x40000002
#define DWM_PORT_DESTROY_SPRITE     0x40000003
#define DWM_PORT_DIRTY_SPRITE       0x40000004
#define DWM_PORT_ZORDER_SPRITE      0x40000005
#define DWM_PORT_UPDATE_SPRITE      0x40000006
#define DWM_PORT_SHOW_SPRITE        0x40000007

/* UpdateSprite flags */
#define DWM_SPRITE_VISIBLE          0x00000001
#define DWM_SPRITE_NEW_SURFACE      0x00000008
#define DWM_SPRITE_LAYERED          0x00000010  /* ours: Attributes holds UpdateLayeredWindow's blending */
#define DWM_SPRITE_CONSTANT_ALPHA   0x00000020  /* ours: Attributes.Blend holds SetLayeredWindowAttributes' alpha */

/* ZOrderSprite insert-after values that are not sprites */
#define DWM_SPRITE_INSERT_TOP       0
#define DWM_SPRITE_INSERT_BOTTOM    1

#include <pshpack4.h>

/* The window as a sprite update describes it */
typedef struct _DWM_SPRITE_WINDOW
{
    RECT WindowRect;
    RECT ClientRect;
    ULONG Style;
    ULONG ExStyle;
    ULONG ExStyle2;
    ULONG ActiveFrame;
    ULONG64 DesktopId;
    UCHAR Reserved[0x40];
    ULONG ContentDpi;       /* ours: what the window draws at when the DWM stretches it to ScreenDpi, else 0 */
    ULONG ScreenDpi;
    ULONG Reserved2[2];
} DWM_SPRITE_WINDOW, *PDWM_SPRITE_WINDOW;

typedef struct _DWM_CREATE_SPRITE
{
    PORT_MESSAGE Header;
    ULONG Command;
    ULONG64 Sprite;
    ULONG64 Window;
    RECT Rect;
    ULONG Flags;
    DWM_SPRITE_WINDOW Info;
    ULONG ExpWinVer;
} DWM_CREATE_SPRITE, *PDWM_CREATE_SPRITE;

/* How the DWM blends an UpdateLayeredWindow surface, which holds premultiplied alpha */
typedef struct _DWM_LAYERED_ATTRIBUTES
{
    COLORREF Key;               /* already applied to the surface's alpha */
    BLENDFUNCTION Blend;
    ULONG Flags;                /* ULW_* */
} DWM_LAYERED_ATTRIBUTES, *PDWM_LAYERED_ATTRIBUTES;

typedef struct _DWM_UPDATE_SPRITE
{
    PORT_MESSAGE Header;
    ULONG Command;
    ULONG64 Sprite;
    ULONG Flags;
    ULONG HasInfo;
    DWM_SPRITE_WINDOW Info;
    DWM_LAYERED_ATTRIBUTES Attributes;
    ULONG64 Surface;            /* the logical surface, read with NtGdiHLSurfGetInformation */
    ULONG SurfaceKind;
    ULONG Width;
    ULONG Height;
    ULONG64 Sync;
} DWM_UPDATE_SPRITE, *PDWM_UPDATE_SPRITE;

typedef struct _DWM_SPRITE_HANDLE
{
    PORT_MESSAGE Header;
    ULONG Command;
    ULONG64 Sprite;
} DWM_SPRITE_HANDLE, *PDWM_SPRITE_HANDLE;

typedef struct _DWM_SHOW_SPRITE
{
    PORT_MESSAGE Header;
    ULONG Command;
    ULONG64 Sprite;
    ULONG Show;
} DWM_SHOW_SPRITE, *PDWM_SHOW_SPRITE;

typedef struct _DWM_ZORDER_SPRITE
{
    PORT_MESSAGE Header;
    ULONG Command;
    ULONG64 Sprite;
    ULONG64 InsertAfter;
} DWM_ZORDER_SPRITE, *PDWM_ZORDER_SPRITE;

/* Whether the DWM draws the cursor, which it does while the display has no hardware pointer */
#define DWM_PORT_SOFTWARE_CURSOR    0x400000A0

typedef struct _DWM_SOFTWARE_CURSOR
{
    PORT_MESSAGE Header;
    ULONG Command;
    ULONG Enable;
} DWM_SOFTWARE_CURSOR, *PDWM_SOFTWARE_CURSOR;

/* A display mode or topology changed; the DWM opens its outputs again. The payload is the command alone */
#define DWM_PORT_DISPLAY_MODE_CHANGE 0x40000036

typedef struct _DWM_DISPLAY_MODE_CHANGE
{
    PORT_MESSAGE Header;
    ULONG Command;
} DWM_DISPLAY_MODE_CHANGE, *PDWM_DISPLAY_MODE_CHANGE;

/* Links use window handles, independently of the lifetime of the sprite. */
#define DWM_PORT_CHILD_LINK         0x40000012
#define DWM_PORT_CHILD_UNLINK       0x40000013

typedef struct _DWM_CHILD_LINK
{
    PORT_MESSAGE Header;
    ULONG Command;
    ULONG64 Window;
    ULONG64 Parent;
    ULONG64 InsertAfter;
    ULONG Band;
} DWM_CHILD_LINK, *PDWM_CHILD_LINK;

typedef struct _DWM_CHILD_UNLINK
{
    PORT_MESSAGE Header;
    ULONG Command;
    ULONG64 Window;
    ULONG64 Parent;
} DWM_CHILD_UNLINK, *PDWM_CHILD_UNLINK;

/* Where the window's client area and content are. */
#define DWM_PORT_CHILD_MOVE_SIZE    0x40000015

typedef struct _DWM_CHILD_MOVE_SIZE
{
    PORT_MESSAGE Header;
    ULONG Command;
    ULONG64 Window;
    RECT WindowRect;
    RECT ClientRect;
    RECT ContentRect;
    LONG BorderThickness;
} DWM_CHILD_MOVE_SIZE, *PDWM_CHILD_MOVE_SIZE;

/* The frame the DWM draws, from the window's style alone; an application may cover it with its client area */
#define DWM_PORT_FRAME_MARGINS_CHANGE   0x40000054

typedef struct _DWM_FRAME_MARGINS_CHANGE
{
    PORT_MESSAGE Header;
    ULONG Command;
    ULONG64 Window;
    LONG Left;
    LONG Right;
    LONG Top;
    LONG Bottom;
} DWM_FRAME_MARGINS_CHANGE, *PDWM_FRAME_MARGINS_CHANGE;

typedef struct _DWM_DIRTY_SPRITE
{
    PORT_MESSAGE Header;
    ULONG Command;
    ULONG DirtyFlags;
    ULONG64 Sprite;
    ULONG64 Token;
} DWM_DIRTY_SPRITE, *PDWM_DIRTY_SPRITE;

/*
 * A region the DWM clips a window by, in window coordinates, sent in as many messages as its
 * rectangles take; First and Total place each message's rectangles. Total is zero when the window
 * has none, and an empty region is one empty rectangle.
 */
#define DWM_PORT_VIS_RGN_UPDATE     0x4000009E

/* VisRgnUpdate kinds */
#define DWM_VIS_RGN_WINDOW_REGION   2   /* SetWindowRgn's */

#ifdef _WIN64
#define DWM_VIS_RGN_MAX_RECTS       27
#else
#define DWM_VIS_RGN_MAX_RECTS       12
#endif

typedef struct _DWM_VIS_RGN_UPDATE
{
    PORT_MESSAGE Header;
    ULONG Command;
    ULONG64 Window;
    ULONG First;
    ULONG Total;
    ULONG Kind;
    ULONG Count;
    RECT Rects[DWM_VIS_RGN_MAX_RECTS];
} DWM_VIS_RGN_UPDATE, *PDWM_VIS_RGN_UPDATE;

/* What the frame the DWM draws shows: the window's icons, its caption text and whether it is active */
#define DWM_PORT_ICON_CHANGE        0x40000008
#define DWM_PORT_TEXT_CHANGE        0x40000009
#define DWM_PORT_ACTIVATION_CHANGE  0x4000000C

typedef struct _DWM_WINDOW_HANDLE
{
    PORT_MESSAGE Header;
    ULONG Command;
    ULONG64 Window;
} DWM_WINDOW_HANDLE, *PDWM_WINDOW_HANDLE;

/* A flip swapchain bound to a window: its composition surface, opened into the DWM, or none to unbind */
#define DWM_PORT_BIND_SWAPCHAIN     0x4000003B

typedef struct _DWM_BIND_SWAPCHAIN
{
    PORT_MESSAGE Header;
    ULONG Command;
    ULONG64 Window;
    ULONG64 Surface;            /* the DWM owns and closes this handle */
} DWM_BIND_SWAPCHAIN, *PDWM_BIND_SWAPCHAIN;

typedef struct _DWM_ACTIVATION_CHANGE
{
    PORT_MESSAGE Header;
    ULONG Command;
    ULONG64 Window;
    ULONG Active;
} DWM_ACTIVATION_CHANGE, *PDWM_ACTIVATION_CHANGE;

typedef struct _DWM_ICON_CHANGE
{
    PORT_MESSAGE Header;
    ULONG Command;
    ULONG64 Window;
    ULONG64 Icon;
    ULONG64 SmallIcon;
} DWM_ICON_CHANGE, *PDWM_ICON_CHANGE;

/*
 * A request the DWM answers in place: what of its frame is under a point. The DWM shows hover
 * and pressed caption buttons from these; Captured is the hit test code of a button being tracked.
 */
#define DWM_PORT_HIT_TEST_QUERY     0x40000018
#define DWM_HIT_TEST_NONE           (-2)

typedef struct _DWM_HIT_TEST_QUERY
{
    PORT_MESSAGE Header;
    ULONG Command;
    ULONG64 Window;
    ULONG Message;
    POINT Point;
    ULONG64 WParam;
    ULONG64 LParam;
    LONG Captured;
    LONG HitTest;               /* out */
    ULONG Handled;              /* out */
} DWM_HIT_TEST_QUERY, *PDWM_HIT_TEST_QUERY;

/*
 * Requests applications make through dwmapi on a connection of their own to the session port.
 * The DWM answers each in place, with Result. Windows carries these over ALPC; the command values
 * are its own.
 */
#define DWM_API_HIT_TEST            0x40000018
#define DWM_API_EXTEND_FRAME        0x4000001A
#define DWM_API_MOUSE_LEAVE         0x4000001B
#define DWM_API_ENABLE_BLUR_BEHIND  0x40000022

/*
 * Ours: the shared surface a GPU presenter draws a window's client area into, and word of a new
 * frame in it. Windows uses every value up to 0x400000A1, so ours start at 0x40000180.
 */
#define DWM_API_GET_SHARED_SURFACE      0x40000180
#define DWM_API_UPDATE_SHARED_SURFACE   0x40000181

/* The shell's transition requests and the clip of a window's accent blur */
#define DWM_API_BEGIN_TRANSITION        0x40000049
#define DWM_API_END_TRANSITION          0x4000004A  /* one way, sent as a datagram */
#define DWM_API_UPDATE_ACCENT_BLUR_RECT 0x40000081

/* Thumbnails, iconic bitmaps and live preview */
#define DWM_API_REGISTER_THUMBNAIL      0x4000001F
#define DWM_API_UPDATE_THUMBNAIL        0x40000020
#define DWM_API_UNREGISTER_THUMBNAIL    0x40000021
#define DWM_API_QUERY_THUMBNAIL_SIZE    0x40000023
#define DWM_API_ACTIVATE_LIVE_PREVIEW   0x40000039
#define DWM_API_SET_ICONIC_THUMBNAIL    0x4000003A
#define DWM_API_QUERY_THUMBNAIL_TYPE    0x4000003C
#define DWM_API_SET_ICONIC_LIVE_PREVIEW 0x4000003D
#define DWM_API_INVALIDATE_ICONIC       0x4000003E

/* Ours: DwmSetWindowAttribute's attributes the DWM acts on */
#define DWM_API_SET_WINDOW_ATTRIBUTE    0x40000182

/* As many of a blur region's rectangles as a port message holds; a region with more sends its bounds */
#define DWM_BLUR_BEHIND_MAX_RECTS   12

typedef struct _DWM_API_REQUEST
{
    PORT_MESSAGE Header;
    ULONG Command;
    LONG Result;
} DWM_API_REQUEST, *PDWM_API_REQUEST;

typedef struct _DWM_WINDOW_REQUEST
{
    PORT_MESSAGE Header;
    ULONG Command;
    LONG Result;
    ULONG64 Window;
} DWM_WINDOW_REQUEST, *PDWM_WINDOW_REQUEST;

/* DwmDefWindowProc's question about a frame the application draws itself; as DWM_HIT_TEST_QUERY */
typedef struct _DWM_HIT_TEST_REQUEST
{
    PORT_MESSAGE Header;
    ULONG Command;
    LONG Result;
    ULONG64 Window;
    ULONG Message;
    POINT Point;
    ULONG64 WParam;
    ULONG64 LParam;
    LONG Captured;
    LONG HitTest;               /* out */
    ULONG Handled;              /* out */
} DWM_HIT_TEST_REQUEST, *PDWM_HIT_TEST_REQUEST;

typedef struct _DWM_EXTEND_FRAME_REQUEST
{
    PORT_MESSAGE Header;
    ULONG Command;
    LONG Result;
    ULONG64 Window;
    LONG Left;                  /* MARGINS; a negative one turns the whole window to glass */
    LONG Right;
    LONG Top;
    LONG Bottom;
} DWM_EXTEND_FRAME_REQUEST, *PDWM_EXTEND_FRAME_REQUEST;

typedef struct _DWM_BLUR_BEHIND_REQUEST
{
    PORT_MESSAGE Header;
    ULONG Command;
    LONG Result;
    ULONG64 Window;
    ULONG Flags;                /* DWM_BB_*: which of the fields below to take */
    ULONG Enable;
    ULONG TransitionOnMaximized;
    ULONG RectCount;            /* with DWM_BB_BLURREGION, zero is the whole client area */
    RECT Rects[DWM_BLUR_BEHIND_MAX_RECTS];  /* client coordinates */
} DWM_BLUR_BEHIND_REQUEST, *PDWM_BLUR_BEHIND_REQUEST;

/* DwmpDxGetWindowSharedSurface and DwmpDxUpdateWindowSharedSurface */
typedef struct _DWM_SHARED_SURFACE_REQUEST
{
    PORT_MESSAGE Header;
    ULONG Command;
    LONG Result;
    ULONG64 Window;
    LUID AdapterLuid;
    ULONG Format;               /* DXGI_FORMAT; in, the one asked for, and out, the surface's */
    ULONG Flags;
    ULONG64 Surface;            /* out: global share handle of the surface */
    ULONG64 UpdateId;           /* out on a get, in on an update */
    ULONG HasUpdateRect;        /* in on an update: UpdateRect is set, otherwise the whole surface changed */
    RECT UpdateRect;            /* surface coordinates */
} DWM_SHARED_SURFACE_REQUEST, *PDWM_SHARED_SURFACE_REQUEST;

/* A thumbnail is named by the id its process gave it; the DWM keys it by that process too */
typedef struct _DWM_REGISTER_THUMBNAIL_REQUEST
{
    PORT_MESSAGE Header;
    ULONG Command;
    LONG Result;
    ULONG Thumbnail;
    ULONG Flags;
    ULONG64 Destination;
    ULONG64 Source;
} DWM_REGISTER_THUMBNAIL_REQUEST, *PDWM_REGISTER_THUMBNAIL_REQUEST;

/* DWM_THUMBNAIL_PROPERTIES, field for field */
typedef struct _DWM_UPDATE_THUMBNAIL_REQUEST
{
    PORT_MESSAGE Header;
    ULONG Command;
    LONG Result;
    ULONG Thumbnail;
    ULONG Flags;                /* DWM_TNP_* */
    RECT Destination;
    RECT Source;
    ULONG Opacity;
    ULONG Visible;
    ULONG SourceClientAreaOnly;
} DWM_UPDATE_THUMBNAIL_REQUEST, *PDWM_UPDATE_THUMBNAIL_REQUEST;

/* Unregistering a thumbnail, or a question about it */
typedef struct _DWM_THUMBNAIL_REQUEST
{
    PORT_MESSAGE Header;
    ULONG Command;
    LONG Result;
    ULONG Thumbnail;
    ULONG Type;                 /* out: what the thumbnail shows */
    SIZE Size;                  /* out: the size of what it shows */
} DWM_THUMBNAIL_REQUEST, *PDWM_THUMBNAIL_REQUEST;

/* What a thumbnail shows, as DwmpQueryThumbnailType answers */
#define DWM_THUMBNAIL_TYPE_LIVE         0
#define DWM_THUMBNAIL_TYPE_SNAPSHOT     1   /* the window as it was before it was minimized */
#define DWM_THUMBNAIL_TYPE_NONE         2
#define DWM_THUMBNAIL_TYPE_ICONIC_WAIT  3   /* asked the window for its iconic bitmap */
#define DWM_THUMBNAIL_TYPE_ICONIC       4

/*
 * Aero Peek: the windows the shell shows over the desktop, behind InsertBehind. A window of 0
 * shows the desktop. Windows holds Count window handles, then Count RECTs when HasRects is set,
 * each giving where its window is shown; an empty one keeps the window's own place.
 */
#ifdef _WIN64
#define DWM_LIVE_PREVIEW_MAX_WINDOWS    16
#else
#define DWM_LIVE_PREVIEW_MAX_WINDOWS    8
#endif

typedef struct _DWM_LIVE_PREVIEW_REQUEST
{
    PORT_MESSAGE Header;
    ULONG Command;
    LONG Result;
    ULONG Activate;
    ULONG Count;
    ULONG64 InsertBehind;
    ULONG Trigger;              /* LIVEPREVIEW_TRIGGER, 1 to 6 */
    ULONG Sequence;             /* how many peeks the caller started */
    ULONG HasRects;
    ULONG Reserved;
    ULONG64 Windows[ANYSIZE_ARRAY];
} DWM_LIVE_PREVIEW_REQUEST, *PDWM_LIVE_PREVIEW_REQUEST;

#define DWM_LIVE_PREVIEW_REQUEST_SIZE(Count, HasRects) \
    ((ULONG)(FIELD_OFFSET(DWM_LIVE_PREVIEW_REQUEST, Windows) + (Count) * sizeof(ULONG64) + \
             ((HasRects) ? (Count) * sizeof(RECT) : 0)))

/* The rectangles that follow a live preview request's window handles */
#define DWM_LIVE_PREVIEW_RECTS(Request) ((RECT*)&(Request)->Windows[(Request)->Count])

/*
 * A system transition the shell is about to start. Target picks one of several of the same kind,
 * and Clock is the animation clock the DWM runs it on.
 */
typedef struct _DWM_BEGIN_TRANSITION_REQUEST
{
    PORT_MESSAGE Header;
    ULONG Command;
    LONG Result;
    LONG Transition;
    GUID Target;                /* GUID_NULL for any */
    GUID Clock;                 /* out */
    LARGE_INTEGER Time;         /* QueryPerformanceCounter when the shell asked */
} DWM_BEGIN_TRANSITION_REQUEST, *PDWM_BEGIN_TRANSITION_REQUEST;

typedef struct _DWM_END_TRANSITION_NOTIFICATION
{
    PORT_MESSAGE Header;
    ULONG Command;
    LONG Transition;            /* -1 ends nothing */
} DWM_END_TRANSITION_NOTIFICATION, *PDWM_END_TRANSITION_NOTIFICATION;

/* Where a window's accent blur shows, in window coordinates; an empty rectangle lifts the clip */
typedef struct _DWM_ACCENT_BLUR_REQUEST
{
    PORT_MESSAGE Header;
    ULONG Command;
    LONG Result;
    ULONG64 Window;
    RECT Rect;
} DWM_ACCENT_BLUR_REQUEST, *PDWM_ACCENT_BLUR_REQUEST;

/*
 * An iconic bitmap's premultiplied 32bpp top down pixels, in a section the sender made. Section is
 * the sender's handle; the DWM duplicates it and the sender closes its own once answered.
 */
typedef struct _DWM_ICONIC_BITMAP_REQUEST
{
    PORT_MESSAGE Header;
    ULONG Command;
    LONG Result;
    ULONG64 Window;
    ULONG64 Section;
    ULONG Width;
    ULONG Height;
    ULONG Flags;                /* DWM_SIT_* */
    ULONG HasOrigin;            /* live preview: Origin is where the client area is in the bitmap's frame */
    POINT Origin;
} DWM_ICONIC_BITMAP_REQUEST, *PDWM_ICONIC_BITMAP_REQUEST;

typedef struct _DWM_WINDOW_ATTRIBUTE_REQUEST
{
    PORT_MESSAGE Header;
    ULONG Command;
    LONG Result;
    ULONG64 Window;
    ULONG Attribute;            /* DWMWA_* */
    ULONG Value;
} DWM_WINDOW_ATTRIBUTE_REQUEST, *PDWM_WINDOW_ATTRIBUTE_REQUEST;

/*
 * Ours: Windows.Graphics.Capture. A capture is kept per connection; when the connection closes the
 * DWM stops it. Frames go into the buffers DWM_CAPTURE_SHARED names, and Event is set after each.
 */
#define DWM_API_START_CAPTURE       0x40000183
#define DWM_API_STOP_CAPTURE        0x40000184
#define DWM_API_CAPTURE_DISCONNECT  0x40000185  /* dwmredir to udwm: Connection closed */

typedef struct _DWM_CAPTURE_REQUEST
{
    PORT_MESSAGE Header;
    ULONG Command;
    LONG Result;
    ULONG64 Window;             /* a top level window, or 0 */
    ULONG64 Monitor;            /* or a monitor */
    ULONG64 Section;            /* start: the sender's handles, which the DWM duplicates */
    ULONG64 Event;
    ULONG64 Connection;         /* filled in by the DWM */
    ULONG Capture;              /* out on a start, in on a stop */
    ULONG Reserved;
    SIZE Size;                  /* out: what is captured now */
} DWM_CAPTURE_REQUEST, *PDWM_CAPTURE_REQUEST;

#include <poppack.h>

/* What a capture buffer is doing; the generation in the high bits says which set of buffers it is in */
#define DWM_CAPTURE_MAX_BUFFERS     16
#define DWM_CAPTURE_SLOT_FREE       0   /* the DWM may draw into it */
#define DWM_CAPTURE_SLOT_DRAWING    1
#define DWM_CAPTURE_SLOT_READY      2   /* holds a frame nobody took yet */
#define DWM_CAPTURE_SLOT_TAKEN      3   /* the client holds the frame */

#define DWM_CAPTURE_GENERATION_MASK         0x0FFFFFFF
#define DWM_CAPTURE_SLOT(Generation, Kind)  ((LONG)((((ULONG)(Generation) & DWM_CAPTURE_GENERATION_MASK) << 4) | (Kind)))
#define DWM_CAPTURE_SLOT_KIND(State)        ((ULONG)(State) & 0xF)

/* DWM_CAPTURE_SHARED flags */
#define DWM_CAPTURE_CURSOR          0x00000001  /* the pointer is drawn into the frames */

typedef struct _DWM_CAPTURE_SLOT
{
    volatile LONG State;
    ULONG ContentWidth;         /* what was drawn, which may be larger or smaller than the buffer */
    ULONG ContentHeight;
    ULONG Reserved;
    ULONG64 Texture;            /* global share handle of the client's buffer */
    LONG64 Frame;               /* the frame number it holds */
    LONG64 Time;                /* QueryPerformanceCounter when it was composed */
} DWM_CAPTURE_SLOT, *PDWM_CAPTURE_SLOT;

/*
 * The section a capture shares with the DWM. Generation is odd while the client replaces its
 * buffers; every slot of a set carries the set's generation.
 */
typedef struct _DWM_CAPTURE_SHARED
{
    volatile LONG Generation;
    volatile LONG Closed;       /* the DWM sets it once the window or monitor is gone */
    volatile LONG Flags;        /* DWM_CAPTURE_* */
    ULONG Count;
    ULONG Width;
    ULONG Height;
    ULONG Format;               /* DXGI_FORMAT of every buffer */
    ULONG Reserved;
    volatile LONG64 Frames;     /* frames composed so far */
    DWM_CAPTURE_SLOT Slots[DWM_CAPTURE_MAX_BUFFERS];
} DWM_CAPTURE_SHARED, *PDWM_CAPTURE_SHARED;

C_ASSERT(sizeof(DWM_CAPTURE_SLOT) == 40);
C_ASSERT(FIELD_OFFSET(DWM_CAPTURE_SHARED, Frames) == 32);

#define DWM_PORT_DATA_SIZE(Type) ((ULONG)(sizeof(Type) - sizeof(PORT_MESSAGE)))

C_ASSERT(sizeof(DWM_SPRITE_WINDOW) == 0x88);
C_ASSERT(sizeof(DWM_LAYERED_ATTRIBUTES) == 0xC);
C_ASSERT(DWM_PORT_DATA_SIZE(DWM_CREATE_SPRITE) == 0xB4);
C_ASSERT(DWM_PORT_DATA_SIZE(DWM_UPDATE_SPRITE) == 0xC4);
C_ASSERT(DWM_PORT_DATA_SIZE(DWM_SPRITE_HANDLE) == 0x0C);
C_ASSERT(DWM_PORT_DATA_SIZE(DWM_SHOW_SPRITE) == 0x10);
C_ASSERT(DWM_PORT_DATA_SIZE(DWM_ZORDER_SPRITE) == 0x14);
C_ASSERT(DWM_PORT_DATA_SIZE(DWM_DIRTY_SPRITE) == 0x18);
C_ASSERT(DWM_PORT_DATA_SIZE(DWM_CHILD_LINK) == 0x20);
C_ASSERT(DWM_PORT_DATA_SIZE(DWM_CHILD_UNLINK) == 0x14);
C_ASSERT(DWM_PORT_DATA_SIZE(DWM_CHILD_MOVE_SIZE) == 0x40);
C_ASSERT(DWM_PORT_DATA_SIZE(DWM_FRAME_MARGINS_CHANGE) == 0x1C);
C_ASSERT(DWM_PORT_DATA_SIZE(DWM_WINDOW_HANDLE) == 0x0C);
C_ASSERT(DWM_PORT_DATA_SIZE(DWM_BIND_SWAPCHAIN) == 0x14);
C_ASSERT(DWM_PORT_DATA_SIZE(DWM_ACTIVATION_CHANGE) == 0x10);
C_ASSERT(DWM_PORT_DATA_SIZE(DWM_ICON_CHANGE) == 0x1C);
C_ASSERT(DWM_PORT_DATA_SIZE(DWM_HIT_TEST_QUERY) == 0x34);
C_ASSERT(FIELD_OFFSET(DWM_VIS_RGN_UPDATE, Rects) - sizeof(PORT_MESSAGE) == 0x1C);
C_ASSERT(sizeof(DWM_VIS_RGN_UPDATE) <= PORT_MAXIMUM_MESSAGE_LENGTH);
C_ASSERT(sizeof(DWM_UPDATE_THUMBNAIL_REQUEST) <= PORT_MAXIMUM_MESSAGE_LENGTH);
C_ASSERT(sizeof(DWM_ICONIC_BITMAP_REQUEST) <= PORT_MAXIMUM_MESSAGE_LENGTH);
C_ASSERT(sizeof(DWM_CAPTURE_REQUEST) <= PORT_MAXIMUM_MESSAGE_LENGTH);
C_ASSERT(DWM_LIVE_PREVIEW_REQUEST_SIZE(DWM_LIVE_PREVIEW_MAX_WINDOWS, TRUE) <= PORT_MAXIMUM_MESSAGE_LENGTH);
C_ASSERT(sizeof(DWM_BEGIN_TRANSITION_REQUEST) <= PORT_MAXIMUM_MESSAGE_LENGTH);

/* NtGdiHLSurfGetInformation classes */
#define HLSURF_INFO_SURFACE_DATA    3
#define HLSURF_INFO_DIRTY_REGION    4

/* What the DWM learns about a logical surface */
typedef struct _DWM_SURFACE_DATA
{
    ULONG Type;                 /* DWM_SURFACE_* */
    ULONG Width;
    ULONG Height;
    ULONG Format;               /* BMF_32BPP */
    LONG Stride;
    ULONG Reserved;
    ULONG64 Cookie;             /* changes whenever the backing is replaced */
    ULONG64 Luid;
    ULONG64 Handle;             /* DWM_SURFACE_SECTION: a section handle opened into the caller */
} DWM_SURFACE_DATA, *PDWM_SURFACE_DATA;

C_ASSERT(sizeof(DWM_SURFACE_DATA) == 48);

#define DWM_SURFACE_NONE            0
#define DWM_SURFACE_SECTION         1
#define DWM_SURFACE_SHARED_HANDLE   2

/* In: Region, a region handle of the caller's; out: Dirty is TRUE and Region holds what changed */
typedef struct _DWM_SURFACE_DIRTY
{
    ULONG Dirty;
    ULONG Reserved;
    ULONG64 Region;
    UCHAR Reserved2[40];
} DWM_SURFACE_DIRTY, *PDWM_SURFACE_DIRTY;

C_ASSERT(sizeof(DWM_SURFACE_DIRTY) == 56);

/* DwmShowContact: whether the DWM draws its visual for a pointer contact */
#define DWM_API_SHOW_CONTACT        0x40000043

typedef struct _DWM_SHOW_CONTACT_REQUEST
{
    PORT_MESSAGE Header;
    ULONG Command;
    LONG Result;
    ULONG PointerId;
    ULONG ShowContact;          /* DWMSC_* flags */
} DWM_SHOW_CONTACT_REQUEST, *PDWM_SHOW_CONTACT_REQUEST;

/*
 * dwmapi ordinal 180: the shared projected shadow casters for a window's two shadow scenes, or
 * none to stop it casting. The DWM opens both handles in its own process and closes them.
 */
#define DWM_API_ADD_PROJECTED_SHADOW_CASTER 0x40000083

typedef struct _DWM_SHADOW_CASTER_REQUEST
{
    PORT_MESSAGE Header;
    ULONG Command;
    LONG Result;
    ULONG64 Window;
    ULONG64 Caster;             /* zero together with SecondCaster, or both set */
    ULONG64 SecondCaster;
} DWM_SHADOW_CASTER_REQUEST, *PDWM_SHADOW_CASTER_REQUEST;

/*
 * Animation clocks the shell and the DWM's storyboards share. Value is the timeout for a create,
 * the duration for a begin and the time kind for a get or set; Time is a QueryPerformanceCounter
 * time, or the clock's trigger handle for a token.
 */
#define DWM_API_CREATE_ANIMATION_CLOCK      0x40000065
#define DWM_API_BEGIN_ANIMATION_CLOCK       0x40000066
#define DWM_API_END_ANIMATION_CLOCK         0x40000067
#define DWM_API_GET_ANIMATION_CLOCK_TIME    0x40000068
#define DWM_API_SET_ANIMATION_CLOCK_TIME    0x40000069
#define DWM_API_GET_ANIMATION_CLOCK_TOKEN   0x4000006A

/* Clock time kinds */
#define DWM_ANIMATION_CLOCK_START           0
#define DWM_ANIMATION_CLOCK_CANCEL          1

typedef struct _DWM_ANIMATION_CLOCK_REQUEST
{
    PORT_MESSAGE Header;
    ULONG Command;
    LONG Result;
    GUID Clock;
    ULONG Value;
    ULONG Reserved;
    ULONG64 Time;               /* in for a set, out for a get or a token */
} DWM_ANIMATION_CLOCK_REQUEST, *PDWM_ANIMATION_CLOCK_REQUEST;

/* DwmpSetColorizationParameters, in the order Windows sends them */
#define DWM_API_SET_COLORIZATION    0x40000029
#define DWM_API_GET_COLORIZATION    0x4000002A

typedef struct _DWM_COLORIZATION_REQUEST
{
    PORT_MESSAGE Header;
    ULONG Command;
    LONG Result;
    ULONG Color;                /* 0xAARRGGBB */
    ULONG Afterglow;
    ULONG ColorBalance;
    ULONG AfterglowBalance;
    ULONG BlurBalance;
    ULONG EnableWindowColorization;
    ULONG GlassAttribute;
    ULONG Reserved;
} DWM_COLORIZATION_REQUEST, *PDWM_COLORIZATION_REQUEST;

/*
 * DwmpTransitionBitmap: a bitmap shown in a window's place while it plays Transition from From to
 * To. The pixels are premultiplied 32bpp top down in a section, as an iconic bitmap's.
 */
#define DWM_API_TRANSITION_BITMAP   0x4000007F

typedef struct _DWM_TRANSITION_BITMAP_REQUEST
{
    PORT_MESSAGE Header;
    ULONG Command;
    LONG Result;
    ULONG64 Window;
    ULONG Transition;
    RECT From;
    RECT To;
    ULONG64 Section;
    ULONG Width;
    ULONG Height;
} DWM_TRANSITION_BITMAP_REQUEST, *PDWM_TRANSITION_BITMAP_REQUEST;

/* DwmpQueryWindowThumbnailSourceSize: the size a thumbnail of the window shows */
#define DWM_API_QUERY_WINDOW_SOURCE_SIZE    0x40000024

typedef struct _DWM_WINDOW_SOURCE_SIZE_REQUEST
{
    PORT_MESSAGE Header;
    ULONG Command;
    LONG Result;
    ULONG64 Window;
    ULONG ClientOnly;
    SIZE Size;                  /* out */
} DWM_WINDOW_SOURCE_SIZE_REQUEST, *PDWM_WINDOW_SOURCE_SIZE_REQUEST;

/* The shell's immersive iconic thumbnails: the window it hears about them through, and a plain color */
#define DWM_API_SET_IMMERSIVE_NOTIFY_WINDOW 0x40000055  /* DWM_WINDOW_REQUEST, one way */
#define DWM_API_SET_IMMERSIVE_ICONIC_COLOR  0x40000056

typedef struct _DWM_IMMERSIVE_COLOR_REQUEST
{
    PORT_MESSAGE Header;
    ULONG Command;
    LONG Result;
    ULONG64 Window;
    ULONG Color;                /* COLORREF */
} DWM_IMMERSIVE_COLOR_REQUEST, *PDWM_IMMERSIVE_COLOR_REQUEST;

/* Touch feedback the shell draws through the DWM: a gesture, a flick and a tethered contact */
#define DWM_API_RENDER_GESTURE      0x40000041
#define DWM_API_RENDER_FLICK        0x40000042
#define DWM_API_TETHER_CONTACT      0x40000044  /* one way */

#define DWM_GESTURE_MAX_CONTACTS    2

typedef struct _DWM_GESTURE_REQUEST
{
    PORT_MESSAGE Header;
    ULONG Command;
    LONG Result;
    ULONG Gesture;              /* GESTURE_TYPE */
    ULONG Count;
    ULONG Ids[DWM_GESTURE_MAX_CONTACTS];
    POINT Points[DWM_GESTURE_MAX_CONTACTS];
} DWM_GESTURE_REQUEST, *PDWM_GESTURE_REQUEST;

typedef struct _DWM_FLICK_REQUEST
{
    PORT_MESSAGE Header;
    ULONG Command;
    LONG Result;
    ULONG Action;
    POINT Point;
} DWM_FLICK_REQUEST, *PDWM_FLICK_REQUEST;

typedef struct _DWM_TETHER_REQUEST
{
    PORT_MESSAGE Header;
    ULONG Command;
    LONG Result;
    ULONG PointerId;
    ULONG Enable;
    POINT Point;
} DWM_TETHER_REQUEST, *PDWM_TETHER_REQUEST;

/*
 * win32k to the DWM, one way, for every touch and pen pointer frame while the desktop is composed:
 * the contacts whose visualization is on, at most DWM_CONTACTS_PER_MESSAGE a message.
 */
#define DWM_PORT_NATURAL_INPUT_CONTACTS 0x40000040

#define DWM_CONTACTS_PER_MESSAGE    11

/* DWM_INPUT_CONTACT Kind */
#define DWM_CONTACT_TOUCH           1
#define DWM_CONTACT_PEN             2

/* DWM_INPUT_CONTACT State */
#define DWM_CONTACT_HOVER           1   /* in range, not touching */
#define DWM_CONTACT_DOWN            2   /* touching */
#define DWM_CONTACT_UP              3   /* lifted, out of range or its visual hidden */

/* DWM_INPUT_CONTACT Flags */
#define DWM_CONTACT_SHIFT           0x01    /* modifiers, only with the key state feedback setting */
#define DWM_CONTACT_CONTROL         0x02
#define DWM_CONTACT_LEFT_ALT        0x04
#define DWM_CONTACT_WIN             0x08
#define DWM_CONTACT_RIGHT_ALT       0x10
#define DWM_CONTACT_BARREL          0x20    /* pen barrel button, when barrel visualization is allowed */
#define DWM_CONTACT_ERASER          0x40
#define DWM_CONTACT_INDIRECT        0x80    /* an indirect device: a touchpad shown on the screen */

typedef struct _DWM_INPUT_CONTACT
{
    ULONG PointerId;
    POINT Location;             /* physical screen pixels */
    RECT Contact;               /* touch only, the contact area when the digitizer gives one */
    ULONG Kind;
    ULONG State;
    ULONG Flags;
} DWM_INPUT_CONTACT, *PDWM_INPUT_CONTACT;

C_ASSERT(sizeof(DWM_INPUT_CONTACT) == 40);

/* As long as its contacts: Bytes is Count of them */
#include <pshpack4.h>
typedef struct _DWM_NATURAL_INPUT_CONTACTS
{
    PORT_MESSAGE Header;
    ULONG Command;
    ULONG Count;
    ULONG Bytes;
    ULONG64 Desktop;            /* the input desktop the contacts are on */
    DWM_INPUT_CONTACT Contacts[DWM_CONTACTS_PER_MESSAGE];
} DWM_NATURAL_INPUT_CONTACTS, *PDWM_NATURAL_INPUT_CONTACTS;
#include <poppack.h>

C_ASSERT(FIELD_OFFSET(DWM_NATURAL_INPUT_CONTACTS, Contacts) - sizeof(PORT_MESSAGE) == 20);
C_ASSERT(sizeof(DWM_NATURAL_INPUT_CONTACTS) <= PORT_MAXIMUM_MESSAGE_LENGTH);

/*
 * A live preview of more windows than a port message holds: the windows and rectangles go in a
 * section of the sender's, laid out as a request's Windows. dwmredir maps it and passes the request
 * on whole, so the request udwm sees never names a section.
 */
typedef struct _DWM_LIVE_PREVIEW_SECTION_REQUEST
{
    PORT_MESSAGE Header;
    ULONG Command;
    LONG Result;
    ULONG Activate;
    ULONG Count;
    ULONG64 InsertBehind;
    ULONG Trigger;
    ULONG Sequence;
    ULONG HasRects;
    ULONG Reserved;
    ULONG64 Section;
} DWM_LIVE_PREVIEW_SECTION_REQUEST, *PDWM_LIVE_PREVIEW_SECTION_REQUEST;

#define DWM_API_ACTIVATE_LIVE_PREVIEW_SECTION   0x40000186

/*
 * Kernel messages: a transition win32k passes on from SetWindowCompositionTransition, a
 * composition attribute that changed and the default desktop thumbnail of a window. The layouts
 * are the ones Windows sends.
 */
#define DWM_PORT_SET_COMPOSITION_ATTRIBUTE  0x4000002B
#define DWM_PORT_SET_TRANSITION             0x4000002C
#define DWM_PORT_UPDATE_DESKTOP_THUMBNAIL   0x4000004B
#define DWM_PORT_REGISTER_SHARED_THUMBNAIL  0x40000050

#include <pshpack4.h>
typedef struct _DWM_SET_TRANSITION
{
    PORT_MESSAGE Header;
    ULONG Command;
    ULONG64 Window;
    ULONG Transition;           /* DWMTRANSITION_TARGET */
    RECT From;
    RECT FromClient;
    RECT To;
    RECT ToClient;
    RECT Bounds;
} DWM_SET_TRANSITION, *PDWM_SET_TRANSITION;
#include <poppack.h>

/* DataLength is the attribute data's size past Data's offset */
#define DWM_COMPOSITION_ATTRIBUTE_MAX_DATA  24

typedef struct _DWM_SET_COMPOSITION_ATTRIBUTE
{
    PORT_MESSAGE Header;
    ULONG Command;
    ULONG Reserved;
    ULONG64 Window;
    ULONG Attribute;            /* WINDOWCOMPOSITIONATTRIB */
    ULONG Size;
    UCHAR Data[DWM_COMPOSITION_ATTRIBUTE_MAX_DATA];
} DWM_SET_COMPOSITION_ATTRIBUTE, *PDWM_SET_COMPOSITION_ATTRIBUTE;

/* The flag in Flags that takes the window's desktop thumbnail away */
#define DWM_DESKTOP_THUMBNAIL_REMOVE        0x00200000

#include <pshpack1.h>
typedef struct _DWM_UPDATE_DESKTOP_THUMBNAIL
{
    PORT_MESSAGE Header;
    ULONG Command;
    ULONG64 Window;
    RECT Destination;           /* in the window */
    RECT Monitor;               /* the part of the desktop shown */
    UCHAR Opacity;
    ULONG Flags;
} DWM_UPDATE_DESKTOP_THUMBNAIL, *PDWM_UPDATE_DESKTOP_THUMBNAIL;
#include <poppack.h>

C_ASSERT(DWM_PORT_DATA_SIZE(DWM_SHADOW_CASTER_REQUEST) - sizeof(LONG) == 28);
C_ASSERT(DWM_PORT_DATA_SIZE(DWM_COLORIZATION_REQUEST) - sizeof(LONG) == 36);
C_ASSERT(DWM_PORT_DATA_SIZE(DWM_SET_TRANSITION) == 0x60);
C_ASSERT(FIELD_OFFSET(DWM_SET_COMPOSITION_ATTRIBUTE, Data) - sizeof(PORT_MESSAGE) == 24);
C_ASSERT(DWM_PORT_DATA_SIZE(DWM_UPDATE_DESKTOP_THUMBNAIL) == 0x31);

/*
 * A thumbnail drawn into a visual the application shared through DirectComposition. Visual is the
 * shared resource's handle in the DWM's process, which closes it.
 */
#include <pshpack1.h>
typedef struct _DWM_SHARED_THUMBNAIL_PROPERTIES
{
    ULONG Flags;                /* DWM_TNP_* */
    RECT Destination;
    RECT Source;
    UCHAR Opacity;
    ULONG Visible;
    ULONG SourceClientAreaOnly;
} DWM_SHARED_THUMBNAIL_PROPERTIES, *PDWM_SHARED_THUMBNAIL_PROPERTIES;

typedef struct _DWM_REGISTER_SHARED_THUMBNAIL
{
    PORT_MESSAGE Header;
    ULONG Command;
    ULONG64 Destination;
    ULONG64 Source;
    ULONG SourceIsDesktop;      /* no source window */
    ULONG Mode;
    DWM_SHARED_THUMBNAIL_PROPERTIES Properties;
    ULONG64 ThumbnailId;        /* process id over the caller's counter */
    ULONG64 Visual;
} DWM_REGISTER_SHARED_THUMBNAIL, *PDWM_REGISTER_SHARED_THUMBNAIL;
#include <poppack.h>

C_ASSERT(sizeof(DWM_SHARED_THUMBNAIL_PROPERTIES) == 45);
C_ASSERT(DWM_PORT_DATA_SIZE(DWM_REGISTER_SHARED_THUMBNAIL) == 89);
C_ASSERT(sizeof(DWM_TRANSITION_BITMAP_REQUEST) <= PORT_MAXIMUM_MESSAGE_LENGTH);
C_ASSERT(sizeof(DWM_GESTURE_REQUEST) <= PORT_MAXIMUM_MESSAGE_LENGTH);

#ifdef __cplusplus
}
#endif
