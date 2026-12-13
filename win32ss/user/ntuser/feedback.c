/*
 * PROJECT:     ReactOS Win32k subsystem
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Per window visual feedback settings
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <win32k.h>
#include <reactos/dwmport.h>
DBG_DEFAULT_CHANNEL(UserMisc);

/* FEEDBACK_TYPE values run from 1 to this */
#define FEEDBACK_LAST_TYPE          13

/* FeedbackGet flag: ask the parent chain when the window has no setting */
#define FEEDBACK_GET_INHERIT        0x1

/*
 * The settings of a window live in one system property. The low word holds
 * the value of each type, the high word marks which types were set.
 */
#define FEEDBACK_VALUE_BIT(Type)    (1UL << (Type))
#define FEEDBACK_SET_BIT(Type)      (0x10000UL << (Type))

static ATOM AtomFeedback;

static
ATOM
UserFeedbackAtom(VOID)
{
    if (!AtomFeedback)
        AtomFeedback = IntAddGlobalAtom(L"SysFeedback", TRUE);

    return AtomFeedback;
}

static
ULONG
UserReadFeedbackBits(
    _In_ PWND Window)
{
    ATOM Atom = UserFeedbackAtom();

    if (!Atom)
        return 0;

    return HandleToUlong(UserGetProp(Window, Atom, TRUE));
}

static
BOOL
UserWriteFeedbackBits(
    _In_ PWND Window,
    _In_ ULONG Bits)
{
    ATOM Atom = UserFeedbackAtom();

    if (!Atom)
        return FALSE;

    if (!Bits)
    {
        UserRemoveProp(Window, Atom, TRUE);
        return TRUE;
    }

    return UserSetProp(Window, Atom, UlongToHandle(Bits), TRUE);
}

/* The setting of a window, or with Inherit of the nearest parent up to the top level window that has one */
static
BOOLEAN
UserFindFeedbackSetting(
    _In_opt_ PWND Window,
    _In_ ULONG Feedback,
    _In_ BOOLEAN Inherit,
    _Out_ PULONG Value)
{
    ULONG Bits;

    *Value = 0;
    for (; Window; Window = Window->spwndParent)
    {
        Bits = UserReadFeedbackBits(Window);
        if (Bits & FEEDBACK_SET_BIT(Feedback))
        {
            *Value = (Bits & FEEDBACK_VALUE_BIT(Feedback)) ? 1 : 0;
            return TRUE;
        }

        if (!Inherit || IntIsTopLevelWindow(Window))
            break;
    }
    return FALSE;
}

/* Contact visualization: what the DWM is told about touch and pen contacts */

/* The FEEDBACK_TYPE values the visualization reads */
#define FEEDBACK_CONTACT_VISUAL     1   /* FEEDBACK_TOUCH_CONTACTVISUALIZATION */
#define FEEDBACK_BARREL_VISUAL      2   /* FEEDBACK_PEN_BARRELVISUALIZATION */
#define FEEDBACK_NO_CONTACT_VISUAL  13  /* undocumented: turns the visual of new contacts off */

/* SPI_GETCONTACTVISUALIZATION values */
#define CONTACT_VISUAL_OFF          0
#define CONTACT_VISUAL_PRESENTATION 2

/* Visualization state of one pointer */
#define CONTACT_STATE_SHOWN         0x01
#define CONTACT_STATE_FORCED        0x02    /* shown whatever its window says */
#define CONTACT_STATE_HIDDEN        0x04    /* HidePointerContactVisualization took the visual away */
#define CONTACT_STATE_BARREL_KNOWN  0x08
#define CONTACT_STATE_BARREL        0x10

#define CONTACT_STATE_SLOTS         32

typedef struct _CONTACT_STATE
{
    UINT32 PointerId;       /* 0 for a free slot */
    ULONG Flags;
} CONTACT_STATE, *PCONTACT_STATE;

static CONTACT_STATE gContactStates[CONTACT_STATE_SLOTS];

static
PCONTACT_STATE
ContactStateFind(
    _In_ UINT32 PointerId,
    _In_ BOOLEAN Create)
{
    PCONTACT_STATE Free = NULL;
    ULONG Index;

    for (Index = 0; Index < CONTACT_STATE_SLOTS; Index++)
    {
        if (gContactStates[Index].PointerId == PointerId)
            return &gContactStates[Index];
        if (!Free && !gContactStates[Index].PointerId)
            Free = &gContactStates[Index];
    }

    if (!Create || !Free)
        return NULL;

    Free->PointerId = PointerId;
    Free->Flags = 0;
    return Free;
}

/* A pointer nothing is known about is shown */
static
BOOLEAN
ContactStateShown(
    _In_ UINT32 PointerId,
    _Inout_ PBOOLEAN Hidden)
{
    PCONTACT_STATE State = ContactStateFind(PointerId, FALSE);

    if (!State)
        return TRUE;

    *Hidden = (State->Flags & CONTACT_STATE_HIDDEN) != 0;
    return (State->Flags & (CONTACT_STATE_SHOWN | CONTACT_STATE_FORCED)) != 0;
}

static
BOOLEAN
ContactStateUpdate(
    _In_ UINT32 PointerId,
    _In_ BOOLEAN Shown,
    _In_opt_ const BOOLEAN *Forced,
    _In_ BOOLEAN Hidden)
{
    PCONTACT_STATE State = ContactStateFind(PointerId, FALSE);
    ULONG Flags;

    if (!State)
        return FALSE;

    Flags = State->Flags & ~(CONTACT_STATE_SHOWN | CONTACT_STATE_HIDDEN);
    if (Shown)
        Flags |= CONTACT_STATE_SHOWN;
    if (Hidden)
        Flags |= CONTACT_STATE_HIDDEN;
    if (Forced)
        Flags = *Forced ? (Flags | CONTACT_STATE_FORCED) : (Flags & ~CONTACT_STATE_FORCED);
    State->Flags = Flags;
    return TRUE;
}

/**
 * @brief
 * Whether a touch contact is shown. A new contact takes its window's setting, unless presentation
 * mode or an indirect device forces it on; later frames keep what the contact went down with.
 * Hidden comes back set for the frame that ends a visual HidePointerContactVisualization took away.
 */
static
BOOLEAN
ContactTouchShown(
    _In_ const POINTER_INFO *Info,
    _In_ BOOLEAN Off,
    _In_ BOOLEAN Forced,
    _Out_ PBOOLEAN Hidden)
{
    PWND Window = ValidateHwndNoErr(Info->hwndTarget);
    BOOLEAN Shown = !Off;
    BOOLEAN Keep = FALSE;
    ULONG Value;

    *Hidden = FALSE;

    if (Info->pointerFlags & POINTER_FLAG_DOWN)
    {
        if (Forced)
        {
            Shown = TRUE;
            Keep = TRUE;
        }
        else if (Shown && UserFindFeedbackSetting(Window, FEEDBACK_CONTACT_VISUAL, TRUE, &Value))
        {
            Shown = (Value != 0);
        }

        if (Shown && UserFindFeedbackSetting(Window, FEEDBACK_NO_CONTACT_VISUAL, TRUE, &Value) && Value)
        {
            Shown = FALSE;
            Keep = FALSE;
        }

        ContactStateUpdate(Info->pointerId, Shown, &Keep, FALSE);
        return Shown;
    }

    if (Info->pointerFlags & POINTER_FLAG_UP)
    {
        Shown = ContactStateShown(Info->pointerId, Hidden);
        ContactStateUpdate(Info->pointerId, TRUE, NULL, FALSE);
        return Shown;
    }

    if (Info->pointerFlags & POINTER_FLAG_INCONTACT)
    {
        Shown = ContactStateShown(Info->pointerId, Hidden);
        if (*Hidden)
        {
            ContactStateUpdate(Info->pointerId, Shown, NULL, FALSE);
            if (Shown)
                *Hidden = FALSE;
        }
    }
    return Shown;
}

/* Whether a pen's barrel button shows; read from its window when the pen arrives or touches down */
static
BOOLEAN
ContactBarrelShown(
    _In_ const POINTER_INFO *Info)
{
    PCONTACT_STATE State = ContactStateFind(Info->pointerId, FALSE);
    PWND Window;
    ULONG Value;
    BOOLEAN Shown;

    if (State && (State->Flags & CONTACT_STATE_BARREL_KNOWN) &&
        !(Info->pointerFlags & (POINTER_FLAG_NEW | POINTER_FLAG_DOWN)))
    {
        return (State->Flags & CONTACT_STATE_BARREL) != 0;
    }

    Shown = TRUE;
    Window = ValidateHwndNoErr(Info->hwndTarget);
    if (Window && UserFindFeedbackSetting(Window, FEEDBACK_BARREL_VISUAL, TRUE, &Value))
        Shown = (Value != 0);

    if (State)
    {
        State->Flags |= CONTACT_STATE_BARREL_KNOWN;
        State->Flags = Shown ? (State->Flags | CONTACT_STATE_BARREL) : (State->Flags & ~CONTACT_STATE_BARREL);
    }
    return Shown;
}

static
VOID
ContactDescribe(
    _In_ const POINTER_INFO *Info,
    _In_ BOOLEAN Indirect,
    _In_ BOOLEAN Barrel,
    _In_ BOOLEAN Hidden,
    _Out_ PDWM_INPUT_CONTACT Contact)
{
    RtlZeroMemory(Contact, sizeof(*Contact));
    Contact->PointerId = Info->pointerId;
    Contact->Location = Info->ptPixelLocation;
    if (Indirect)
        Contact->Flags |= DWM_CONTACT_INDIRECT;

    if (Info->pointerType == PT_TOUCH)
    {
        const POINTER_TOUCH_INFO *Touch = CONTAINING_RECORD(Info, POINTER_TOUCH_INFO, pointerInfo);

        Contact->Kind = DWM_CONTACT_TOUCH;
        if (Touch->touchMask & TOUCH_MASK_CONTACTAREA)
            Contact->Contact = Touch->rcContact;
    }
    else
    {
        const POINTER_PEN_INFO *Pen = CONTAINING_RECORD(Info, POINTER_PEN_INFO, pointerInfo);

        Contact->Kind = DWM_CONTACT_PEN;
        if (Barrel && (Pen->penFlags & PEN_FLAG_BARREL))
            Contact->Flags |= DWM_CONTACT_BARREL;
        if (Pen->penFlags & PEN_FLAG_ERASER)
            Contact->Flags |= DWM_CONTACT_ERASER;
    }

    if (Info->pointerFlags & POINTER_FLAG_INCONTACT)
        Contact->State = Hidden ? DWM_CONTACT_UP : DWM_CONTACT_DOWN;
    else
        Contact->State = (Info->pointerFlags & POINTER_FLAG_INRANGE) ? DWM_CONTACT_HOVER : DWM_CONTACT_UP;

    if (gspv.dwContactModifierKeys)
    {
        if (IS_KEY_DOWN(gafAsyncKeyState, VK_SHIFT))
            Contact->Flags |= DWM_CONTACT_SHIFT;
        if (IS_KEY_DOWN(gafAsyncKeyState, VK_CONTROL))
            Contact->Flags |= DWM_CONTACT_CONTROL;
        if (IS_KEY_DOWN(gafAsyncKeyState, VK_LMENU))
            Contact->Flags |= DWM_CONTACT_LEFT_ALT;
        if (IS_KEY_DOWN(gafAsyncKeyState, VK_RMENU))
            Contact->Flags |= DWM_CONTACT_RIGHT_ALT;
        if (IS_KEY_DOWN(gafAsyncKeyState, VK_LWIN) || IS_KEY_DOWN(gafAsyncKeyState, VK_RWIN))
            Contact->Flags |= DWM_CONTACT_WIN;
    }
}

static
VOID
ContactSend(
    _In_reads_(Count) const DWM_INPUT_CONTACT *Contacts,
    _In_ ULONG Count)
{
    DWM_NATURAL_INPUT_CONTACTS Message;
    ULONG Sent, Chunk;

    for (Sent = 0; Sent < Count; Sent += Chunk)
    {
        Chunk = min(Count - Sent, (ULONG)DWM_CONTACTS_PER_MESSAGE);

        RtlZeroMemory(&Message, FIELD_OFFSET(DWM_NATURAL_INPUT_CONTACTS, Contacts));
        Message.Command = DWM_PORT_NATURAL_INPUT_CONTACTS;
        Message.Count = Chunk;
        Message.Bytes = Chunk * sizeof(DWM_INPUT_CONTACT);
        Message.Desktop = (ULONG64)(ULONG_PTR)gpdeskInputDesktop;
        RtlCopyMemory(Message.Contacts, &Contacts[Sent], Message.Bytes);
        if (!NT_SUCCESS(IntDwmSendMessage(&Message.Header,
                                          FIELD_OFFSET(DWM_NATURAL_INPUT_CONTACTS, Contacts) + Message.Bytes)))
        {
            break;
        }
    }
}

/**
 * @brief
 * Runs the contact visualization for one pointer frame and, while the desktop is composed, sends
 * the DWM every contact that shows. Samples are Count pointer infos of touch or pen type, Stride
 * bytes apart, each the start of its POINTER_TOUCH_INFO or POINTER_PEN_INFO.
 *
 * @param[in] Indirect
 * The device is indirect, such as a touch pad.
 *
 * @param[in] Mode
 * The device's visualization: 2 shows every contact, 3 none.
 */
VOID
NTAPI
UserFeedbackVisualizeFrame(
    _In_reads_bytes_(Count * Stride) const VOID *Samples,
    _In_ ULONG Count,
    _In_ ULONG Stride,
    _In_ BOOLEAN Indirect,
    _In_ ULONG Mode)
{
    DWM_INPUT_CONTACT Contacts[CONTACT_STATE_SLOTS];
    const POINTER_INFO *Info;
    PCONTACT_STATE State;
    BOOLEAN Composed = IntDwmIsKernelStarted();
    BOOLEAN Off = (gspv.dwContactVisualization == CONTACT_VISUAL_OFF);
    BOOLEAN Forced = (Mode == 2 || gspv.dwContactVisualization == CONTACT_VISUAL_PRESENTATION);
    BOOLEAN Shown, Hidden, Barrel;
    ULONG Index, Used = 0;

    for (Index = 0; Index < Count; Index++)
    {
        Info = (const POINTER_INFO *)((const UCHAR *)Samples + Index * Stride);
        if (Info->pointerType != PT_TOUCH && Info->pointerType != PT_PEN)
            continue;

        /* The state lives as long as the pointer is in range */
        State = ContactStateFind(Info->pointerId, TRUE);

        if (Mode != 3)
        {
            Hidden = FALSE;
            Shown = (Info->pointerType != PT_TOUCH) || ContactTouchShown(Info, Off, Forced, &Hidden);
            if ((Shown || Hidden) && Composed && Used < CONTACT_STATE_SLOTS)
            {
                Barrel = (Info->pointerType == PT_PEN) ? ContactBarrelShown(Info) : TRUE;
                ContactDescribe(Info, Indirect && Mode == 2, Barrel, Hidden, &Contacts[Used++]);
            }
        }

        if (State && !(Info->pointerFlags & (POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT)))
            RtlZeroMemory(State, sizeof(*State));
    }

    if (Used)
        ContactSend(Contacts, Used);
}

/**
 * @brief
 * Takes the visual of a contact away. The DWM is told the contact went up with its next frame and
 * hears nothing more of it until it touches down again.
 */
BOOL
APIENTRY
NtUserHidePointerContactVisualization(
    _In_ UINT32 PointerId)
{
    BOOL Ret;

    UserEnterExclusive();
    if (PointerId < 2 || PointerId > 0xFFFF)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        Ret = FALSE;
    }
    else
    {
        Ret = ContactStateUpdate(PointerId, FALSE, NULL, TRUE);
    }
    UserLeave();
    return Ret;
}

/**
 * @brief
 * Sets or clears one feedback setting of a window owned by the caller.
 */
BOOL
APIENTRY
NtUserSetWindowFeedbackSetting(
    _In_ HWND hWnd,
    _In_ ULONG Feedback,
    _In_ ULONG Flags,
    _In_ ULONG Size,
    _In_reads_bytes_opt_(Size) PVOID Configuration)
{
    PPROCESSINFO ppi;
    PWND Window;
    ULONG Bits;
    ULONG Value = 0;
    BOOL Clear = TRUE;
    BOOL Ret = FALSE;

    UserEnterExclusive();

    Window = UserGetWindowObject(hWnd);
    if (!Window)
        goto Leave;

    if (Feedback == 0 || Feedback > FEEDBACK_LAST_TYPE ||
        (Size && !Configuration) || Flags || (Size & ~sizeof(ULONG)))
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Leave;
    }

    /* Only the owning process may change it. The last error ends up cleared here */
    ppi = PsGetCurrentProcessWin32Process();
    if (!Window->head.pti || Window->head.pti->ppi != ppi)
    {
        EngSetLastError(ERROR_SUCCESS);
        goto Leave;
    }

    if (Configuration)
    {
        _SEH2_TRY
        {
            ProbeForRead(Configuration, sizeof(ULONG), sizeof(ULONG));
            Value = *(PULONG)Configuration;
            Clear = FALSE;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            SetLastNtError(_SEH2_GetExceptionCode());
            _SEH2_YIELD(goto Leave);
        }
        _SEH2_END;
    }

    Bits = UserReadFeedbackBits(Window);
    if (Clear)
    {
        Bits &= ~(FEEDBACK_SET_BIT(Feedback) | FEEDBACK_VALUE_BIT(Feedback));
    }
    else
    {
        Bits = (Bits | FEEDBACK_SET_BIT(Feedback)) & ~FEEDBACK_VALUE_BIT(Feedback);
        if (Value)
            Bits |= FEEDBACK_VALUE_BIT(Feedback);
    }

    Ret = UserWriteFeedbackBits(Window, Bits);

Leave:
    UserLeave();
    return Ret;
}

/**
 * @brief
 * Reads one feedback setting of a window, optionally falling back to its
 * parents up to the top level window.
 *
 * @return
 * TRUE when a setting was found. FALSE without an error when none was.
 */
BOOL
APIENTRY
NtUserGetWindowFeedbackSetting(
    _In_ HWND hWnd,
    _In_ ULONG Feedback,
    _In_ ULONG Flags,
    _Inout_ PULONG pSize,
    _Out_writes_bytes_opt_(*pSize) PVOID Configuration)
{
    PWND Window;
    ULONG Size;
    ULONG Bits;
    ULONG Value = 0;
    BOOL Ret = FALSE;

    UserEnterShared();

    Window = UserGetWindowObject(hWnd);
    if (!Window)
        goto Leave;

    if (Feedback == 0 || Feedback > FEEDBACK_LAST_TYPE || !pSize || (Flags & ~FEEDBACK_GET_INHERIT))
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Leave;
    }

    _SEH2_TRY
    {
        ProbeForRead(pSize, sizeof(*pSize), sizeof(ULONG));
        Size = *pSize;
        if (Size != sizeof(ULONG))
        {
            ProbeForWrite(pSize, sizeof(*pSize), sizeof(ULONG));
            *pSize = sizeof(ULONG);
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
        _SEH2_YIELD(goto Leave);
    }
    _SEH2_END;

    if (Configuration && Size < sizeof(ULONG))
    {
        EngSetLastError(ERROR_INSUFFICIENT_BUFFER);
        goto Leave;
    }

    while (Window)
    {
        Bits = UserReadFeedbackBits(Window);
        if (Bits & FEEDBACK_SET_BIT(Feedback))
        {
            Value = (Bits & FEEDBACK_VALUE_BIT(Feedback)) ? 1 : 0;
            Ret = TRUE;
            break;
        }

        if (!(Flags & FEEDBACK_GET_INHERIT) || IntIsTopLevelWindow(Window))
            break;

        Window = Window->spwndParent;
    }

    if (Configuration)
    {
        _SEH2_TRY
        {
            ProbeForWrite(Configuration, sizeof(ULONG), sizeof(ULONG));
            *(PULONG)Configuration = Value;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            SetLastNtError(_SEH2_GetExceptionCode());
            Ret = FALSE;
        }
        _SEH2_END;
    }

Leave:
    UserLeave();
    return Ret;
}

/* EOF */
