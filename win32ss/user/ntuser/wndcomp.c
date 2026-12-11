/*
 * PROJECT:     ReactOS Win32k subsystem
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Window composition attributes
 */

#include <win32k.h>
DBG_DEFAULT_CHANNEL(UserWnd);

/* Who cloaked a window */
#define CLOAK_SOURCE_APP        0x00000001
#define CLOAK_SOURCE_SHELL      0x00000002
#define CLOAK_INHERITED         0x00000004

#ifndef EVENT_OBJECT_CLOAKED
#define EVENT_OBJECT_CLOAKED    0x00008017
#define EVENT_OBJECT_UNCLOAKED  0x00008018
#endif

/* What WCA_EVER_UNCLOAKED reads back when set */
#define EVER_UNCLOAKED_VALUE    0x00000020

/* Bytes each attribute's data takes */
static const UCHAR gAttribSize[WCA_LAST + 1] =
{
    0,  /* unused */
    4,  /* WCA_NCRENDERING_ENABLED */
    4,  /* WCA_NCRENDERING_POLICY */
    4,  /* WCA_TRANSITIONS_FORCEDISABLED */
    4,  /* WCA_ALLOW_NCPAINT */
    16, /* WCA_CAPTION_BUTTON_BOUNDS */
    4,  /* WCA_NONCLIENT_RTL_LAYOUT */
    4,  /* WCA_FORCE_ICONIC_REPRESENTATION */
    16, /* WCA_EXTENDED_FRAME_BOUNDS */
    4,  /* WCA_HAS_ICONIC_BITMAP */
    4,  /* WCA_THEME_ATTRIBUTES */
    4,  /* WCA_NCRENDERING_EXILED */
    20, /* WCA_NCADORNMENTINFO */
    4,  /* WCA_EXCLUDED_FROM_LIVEPREVIEW */
    4,  /* WCA_VIDEO_OVERLAY_ACTIVE */
    4,  /* WCA_FORCE_ACTIVEWINDOW_APPEARANCE */
    4,  /* WCA_DISALLOW_PEEK */
    4,  /* WCA_CLOAK */
    4,  /* WCA_CLOAKED */
    16, /* WCA_ACCENT_POLICY */
    4,  /* WCA_FREEZE_REPRESENTATION */
    4,  /* WCA_EVER_UNCLOAKED */
    8,  /* WCA_VISUAL_OWNER */
};

/* Largest attribute data, so values can be captured on the stack */
#define MAX_ATTRIB_SIZE 24

/* The top level window above a window, or the window itself */
static
PWND
IntGetTopLevelAncestor(
    _In_ PWND Window)
{
    while (Window && Window->spwndParent && !IntIsTopLevelWindow(Window))
        Window = Window->spwndParent;
    return (Window && IntIsTopLevelWindow(Window)) ? Window : NULL;
}

/* Layered children of a top level window carry their own composition state */
static
BOOLEAN
IntIsTopLevelOrLayeredChild(
    _In_ PWND Window)
{
    if (IntIsTopLevelWindow(Window))
        return TRUE;
    return (Window->ExStyle & WS_EX_LAYERED) && IntGetTopLevelAncestor(Window) != NULL;
}

static
ULONG
IntCloakSources(
    _In_ PWND Window)
{
    ULONG Sources = 0;

    if (Window->Composition.Flags & WNDCF_CLOAKEDBYAPP)
        Sources |= CLOAK_SOURCE_APP;
    if (Window->Composition.Flags & WNDCF_CLOAKEDBYSHELL)
        Sources |= CLOAK_SOURCE_SHELL;
    return Sources;
}

/* Who keeps a window cloaked, counting the windows it lives in */
static
ULONG
IntGetEffectiveCloakState(
    _In_ PWND Window)
{
    PWND Node;
    ULONG Sources;

    for (Node = Window; Node; Node = Node->spwndParent)
    {
        if (IntIsTopLevelOrLayeredChild(Node))
        {
            Sources = IntCloakSources(Node);
            if (Sources)
                return (Node == Window) ? Sources : (Sources | CLOAK_INHERITED);
        }
        if (IntIsTopLevelWindow(Node))
            break;
    }
    return 0;
}

BOOLEAN
FASTCALL
IntIsWindowCloaked(
    _In_ PWND Window)
{
    return IntGetEffectiveCloakState(Window) != 0;
}

/* Whether the window's frame is drawn by the compositor */
static
ULONG
IntGetNcRenderingEnabled(
    _In_ PWND Window)
{
    if (Window->ExStyle & WS_EX_LAYERED)
        return FALSE;
    if (Window->Composition.Flags & WNDCF_NCRENDERINGEXILED)
        return FALSE;

    switch (Window->Composition.NcRenderingPolicy)
    {
        case 0: /* follows the window style */
            return (Window->style & WS_THICKFRAME) || (Window->style & WS_CAPTION) == WS_CAPTION;
        case 2: /* forced on */
            return TRUE;
    }
    return FALSE;
}

/* Where the caption buttons sit, relative to the window */
static
VOID
IntGetCaptionButtonBounds(
    _In_ PWND Window,
    _Out_ PRECT Bounds)
{
    LONG Width = Window->rcWindow.right - Window->rcWindow.left;
    LONG Border, Buttons = 0;

    RtlZeroMemory(Bounds, sizeof(*Bounds));
    if ((Window->style & WS_CAPTION) != WS_CAPTION || !(Window->style & WS_SYSMENU))
        return;

    if (Window->style & WS_THICKFRAME)
        Border = UserGetSystemMetrics(SM_CXFRAME);
    else
        Border = UserGetSystemMetrics(SM_CXDLGFRAME);

    Buttons = 1;
    if (Window->style & (WS_MINIMIZEBOX | WS_MAXIMIZEBOX))
        Buttons += 2;
    else if (Window->ExStyle & WS_EX_CONTEXTHELP)
        Buttons += 1;

    Bounds->right = Width - Border;
    Bounds->left = Bounds->right - Buttons * UserGetSystemMetrics(SM_CXSIZE);
    Bounds->top = Border;
    Bounds->bottom = Bounds->top + UserGetSystemMetrics(SM_CYSIZE);
}

static
BOOLEAN
IntCaptureAttribData(
    _In_ PWINDOWCOMPOSITIONATTRIBDATA pData,
    _Out_ PWINDOWCOMPOSITIONATTRIBDATA Captured,
    _In_ BOOLEAN Write)
{
    BOOLEAN Ok = TRUE;

    _SEH2_TRY
    {
        ProbeForRead(pData, sizeof(*pData), sizeof(ULONG));
        *Captured = *pData;
        if ((ULONG)Captured->cbData != 0)
        {
            if (Write)
                ProbeForWrite(Captured->pvData, (ULONG)Captured->cbData, sizeof(ULONG));
            else
                ProbeForRead(Captured->pvData, (ULONG)Captured->cbData, sizeof(ULONG));
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
        Ok = FALSE;
    }
    _SEH2_END;
    return Ok;
}

/* The size of an attribute's data, after checking the caller gave enough */
static
NTSTATUS
IntCheckAttribSize(
    _In_ const WINDOWCOMPOSITIONATTRIBDATA *Data,
    _Out_ PULONG pSize)
{
    *pSize = 0;
    if (Data->Attrib < WCA_NCRENDERING_ENABLED || Data->Attrib > WCA_LAST)
        return STATUS_INVALID_PARAMETER;

    *pSize = gAttribSize[Data->Attrib];
    if ((ULONG)Data->cbData < *pSize)
        return STATUS_BUFFER_TOO_SMALL;
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Reads one composition attribute of a window.
 */
BOOL
APIENTRY
NtUserGetWindowCompositionAttribute(
    _In_ HWND hWnd,
    _Inout_ PWINDOWCOMPOSITIONATTRIBDATA pData)
{
    WINDOWCOMPOSITIONATTRIBDATA Data;
    UCHAR Value[MAX_ATTRIB_SIZE];
    PWND Window;
    ULONG Size;
    NTSTATUS Status;

    if (!IntCaptureAttribData(pData, &Data, TRUE))
        return FALSE;

    Status = IntCheckAttribSize(&Data, &Size);
    if (!NT_SUCCESS(Status))
    {
        SetLastNtError(Status);
        return FALSE;
    }

    RtlZeroMemory(Value, sizeof(Value));

    UserEnterShared();

    Window = ValidateHwndNoErr(hWnd);
    if (!Window)
    {
        Status = STATUS_INVALID_HANDLE;
    }
    else if (Data.Attrib == WCA_CLOAKED)
    {
        *(PULONG)Value = IntGetEffectiveCloakState(Window);
    }
    else if (Data.Attrib == WCA_EVER_UNCLOAKED)
    {
        *(PULONG)Value = (Window->ShellFlags & WNDSF_EVERUNCLOAKED) ? EVER_UNCLOAKED_VALUE : 0;
    }
    else if (!IntIsTopLevelWindow(Window) &&
             !(Data.Attrib == WCA_FREEZE_REPRESENTATION && IntIsTopLevelOrLayeredChild(Window)))
    {
        Status = STATUS_INVALID_HANDLE;
    }
    else if (Data.Attrib == WCA_NCRENDERING_ENABLED)
    {
        *(PULONG)Value = IntGetNcRenderingEnabled(Window);
    }
    else if (Data.Attrib == WCA_FREEZE_REPRESENTATION)
    {
        *(PULONG)Value = (Window->Composition.Flags & WNDCF_FROZEN) ? 1 : 0;
    }
    else if (!IntDwmIsActive())
    {
        /* The rest only means something while the desktop is composed */
        Status = STATUS_INVALID_HANDLE;
    }
    else
    {
        switch (Data.Attrib)
        {
            case WCA_EXTENDED_FRAME_BOUNDS:
                /* The compositor draws no invisible borders around the frame */
                *(PRECT)Value = Window->rcWindow;
                break;

            case WCA_CAPTION_BUTTON_BOUNDS:
                IntGetCaptionButtonBounds(Window, (PRECT)Value);
                break;

            case WCA_NCADORNMENTINFO:
                Status = STATUS_NOT_SUPPORTED;
                break;

            default:
                Status = STATUS_INVALID_PARAMETER;
                break;
        }
    }

    UserLeave();

    if (!NT_SUCCESS(Status))
    {
        SetLastNtError(Status);
        return FALSE;
    }

    _SEH2_TRY
    {
        RtlCopyMemory(Data.pvData, Value, Size);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
        _SEH2_YIELD(return FALSE);
    }
    _SEH2_END;

    return TRUE;
}

/* Sets or clears one boolean composition attribute */
static
VOID
IntSetCompositionFlag(
    _In_ PWND Window,
    _In_ ULONG Flag,
    _In_ ULONG Value)
{
    if (Value)
        Window->Composition.Flags |= Flag;
    else
        Window->Composition.Flags &= ~Flag;
}

/**
 * @brief
 * Cloaks or uncloaks a window on behalf of the application or of the shell. The window keeps
 * its place and visibility: a cloaked window is only left out by the compositor.
 */
static
NTSTATUS
IntSetWindowCloak(
    _In_ PWND Window,
    _In_ ULONG Cloak,
    _In_ ULONG Source)
{
    ULONG Before = IntCloakSources(Window);
    BOOLEAN WasCloaked, IsCloaked;

    if (Cloak && Before == Source)
        return STATUS_SUCCESS;

    if (Source & CLOAK_SOURCE_APP)
        IntSetCompositionFlag(Window, WNDCF_CLOAKEDBYAPP, Cloak);
    if (Source & CLOAK_SOURCE_SHELL)
        IntSetCompositionFlag(Window, WNDCF_CLOAKEDBYSHELL, Cloak);

    if (!(Window->Composition.Flags & WNDCF_CLOAKEDBYSHELL))
        Window->ShellFlags |= WNDSF_EVERUNCLOAKED;

    WasCloaked = (Before != 0);
    IsCloaked = (IntCloakSources(Window) != 0);
    if (WasCloaked != IsCloaked)
    {
        IntNotifyWinEvent(IsCloaked ? EVENT_OBJECT_CLOAKED : EVENT_OBJECT_UNCLOAKED,
                          Window,
                          OBJID_WINDOW,
                          CHILDID_SELF,
                          0);
    }
    return STATUS_SUCCESS;
}

/* Stores one attribute the caller may change, the window being top level */
static
NTSTATUS
IntSetCompositionAttribute(
    _In_ PWND Window,
    _In_ ULONG Attrib,
    _In_reads_bytes_(MAX_ATTRIB_SIZE) const UCHAR *Value)
{
    PWNDCOMPOSITION Comp = &Window->Composition;
    ULONG Flag = *(const ULONG *)Value != 0;

    switch (Attrib)
    {
        case WCA_NCRENDERING_POLICY:
            Comp->NcRenderingPolicy = *(const ULONG *)Value;
            break;

        case WCA_TRANSITIONS_FORCEDISABLED:
            IntSetCompositionFlag(Window, WNDCF_NOTRANSITIONS, Flag);
            break;

        case WCA_ALLOW_NCPAINT:
            IntSetCompositionFlag(Window, WNDCF_ALLOWNCPAINT, Flag);
            break;

        case WCA_NONCLIENT_RTL_LAYOUT:
            IntSetCompositionFlag(Window, WNDCF_NONCLIENTRTLLAYOUT, Flag);
            break;

        case WCA_FORCE_ICONIC_REPRESENTATION:
            IntSetCompositionFlag(Window, WNDCF_FORCEICONIC, Flag);
            break;

        case WCA_EXTENDED_FRAME_BOUNDS:
        {
            const RECT *Margin = (const RECT *)Value;

            /* Only the compositor says where a frame really ends */
            if (!IntDwmIsCurrentProcess())
                return STATUS_INVALID_PARAMETER;
            Comp->ExtendedFrameMargin[0] = (SHORT)Margin->left;
            Comp->ExtendedFrameMargin[1] = (SHORT)Margin->right;
            Comp->ExtendedFrameMargin[2] = (SHORT)Margin->top;
            Comp->ExtendedFrameMargin[3] = (SHORT)Margin->bottom;
            break;
        }

        case WCA_HAS_ICONIC_BITMAP:
            IntSetCompositionFlag(Window, WNDCF_HASICONICBITMAP, Flag);
            break;

        case WCA_THEME_ATTRIBUTES:
            /* Handed to the compositor only, nothing is kept */
            break;

        case WCA_NCRENDERING_EXILED:
            IntSetCompositionFlag(Window, WNDCF_NCRENDERINGEXILED, Flag);
            break;

        case WCA_EXCLUDED_FROM_LIVEPREVIEW:
            IntSetCompositionFlag(Window, WNDCF_EXCLUDEDFROMPEEK, Flag);
            break;

        case WCA_FORCE_ACTIVEWINDOW_APPEARANCE:
            IntSetCompositionFlag(Window, WNDCF_FORCEACTIVE, Flag);
            break;

        case WCA_DISALLOW_PEEK:
            IntSetCompositionFlag(Window, WNDCF_DISALLOWPEEK, Flag);
            break;

        case WCA_ACCENT_POLICY:
            RtlCopyMemory(Comp->AccentPolicy, Value, sizeof(Comp->AccentPolicy));
            break;

        case WCA_FREEZE_REPRESENTATION:
            /* A frozen window also offers its frozen image as iconic bitmap */
            IntSetCompositionFlag(Window, WNDCF_FROZEN, Flag);
            IntSetCompositionFlag(Window, WNDCF_HASICONICBITMAP, Flag);
            break;

        case WCA_VISUAL_OWNER:
            RtlCopyMemory(&Comp->VisualOwner, Value, sizeof(Comp->VisualOwner));
            break;

        default:
            return STATUS_INVALID_PARAMETER;
    }
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Changes one composition attribute of a window.
 */
BOOL
APIENTRY
NtUserSetWindowCompositionAttribute(
    _In_ HWND hWnd,
    _In_ PWINDOWCOMPOSITIONATTRIBDATA pData)
{
    WINDOWCOMPOSITIONATTRIBDATA Data;
    UCHAR Value[MAX_ATTRIB_SIZE];
    PTHREADINFO pti;
    PWND Window;
    ULONG Size;
    NTSTATUS Status;

    if (!IntCaptureAttribData(pData, &Data, FALSE))
        return FALSE;

    RtlZeroMemory(Value, sizeof(Value));
    Status = IntCheckAttribSize(&Data, &Size);
    if (NT_SUCCESS(Status))
    {
        _SEH2_TRY
        {
            RtlCopyMemory(Value, Data.pvData, Size);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }
    if (!NT_SUCCESS(Status))
    {
        SetLastNtError(Status);
        return FALSE;
    }

    UserEnterExclusive();
    pti = PsGetCurrentThreadWin32Thread();

    Window = ValidateHwndNoErr(hWnd);
    if (!Window)
    {
        Status = STATUS_INVALID_HANDLE;
    }
    else if (Data.Attrib == WCA_CLOAK && IntIsTopLevelOrLayeredChild(Window) &&
             Window->ZBand != ZBID_IMMERSIVE_RESTRICTED)
    {
        ULONG Source, Cloak = *(PULONG)Value;

        /* The shell may cloak anything, an application only its own desktop windows */
        if (IntIamAccessGranted(pti))
            Source = CLOAK_SOURCE_SHELL;
        else if (Window->head.pti->ppi == pti->ppi &&
                 !(pti->ppi->ImmersiveType == IMMERSIVE_PROCESS_APP && IntIsTopLevelWindow(Window)))
            Source = CLOAK_SOURCE_APP;
        else
            Source = 0;

        if (Source == 0)
            Status = STATUS_ACCESS_DENIED;
        else if (!Cloak && Window->spwndOwner && (IntGetEffectiveCloakState(Window->spwndOwner) & Source))
            Status = STATUS_INVALID_PARAMETER;
        else
            Status = IntSetWindowCloak(Window, Cloak, Source);
    }
    else if (IntIsTopLevelWindow(Window) ||
             (Data.Attrib == WCA_FREEZE_REPRESENTATION && IntIsTopLevelOrLayeredChild(Window)))
    {
        Status = IntSetCompositionAttribute(Window, Data.Attrib, Value);
    }
    else
    {
        Status = STATUS_INVALID_HANDLE;
    }

    UserLeave();

    if (!NT_SUCCESS(Status))
    {
        SetLastNtError(Status);
        return FALSE;
    }
    return TRUE;
}

/**
 * @brief
 * Reads every composition attribute a window keeps at once.
 */
BOOL
APIENTRY
NtUserGetWindowCompositionInfo(
    _In_ HWND hWnd,
    _Out_ PWNDCOMPOSITION pInfo)
{
    WNDCOMPOSITION Info;
    PWND Window;
    BOOL Ret = FALSE;

    _SEH2_TRY
    {
        ProbeForWrite(pInfo, sizeof(*pInfo), sizeof(ULONG));
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
        _SEH2_YIELD(return FALSE);
    }
    _SEH2_END;

    UserEnterShared();
    Window = ValidateHwndNoErr(hWnd);
    if (Window && IntIsTopLevelOrLayeredChild(Window))
    {
        Info = Window->Composition;
        Info.Flags &= WNDCF_ALL;
        Ret = TRUE;
    }
    UserLeave();

    if (!Ret)
    {
        SetLastNtError(STATUS_INVALID_HANDLE);
        return FALSE;
    }

    _SEH2_TRY
    {
        *pInfo = Info;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
        Ret = FALSE;
    }
    _SEH2_END;

    return Ret;
}
