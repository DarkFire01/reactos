/*
 * PROJECT:     ReactOS Win32k subsystem
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Window bands, immersive processes and the shell's window management access
 */

#include <win32k.h>
DBG_DEFAULT_CHANNEL(UserWnd);

/* CreateWindowInBandEx type flags */
#define CWIB_TYPE_IMMERSIVE         0x00000001
#define CWIB_TYPE_BROKERED          0x00000002
#define CWIB_TYPE_VALID             0x00000007

/* What EnableShellWindowManagementBehavior can turn on */
#define SHELL_WND_BEHAVIOR_VALID    0x0000007F

/* Modern windows may live in the desktop band */
static BOOLEAN gbModernOnDesktop = FALSE;

/* Each shell window set hands out a new generation, so stale grants never match */
static ULONG gIamGeneration = 0;

/* Position of each band counted from the bottom of the top level z-order */
static const UCHAR gBandRank[ZBID_LAST + 1] =
{
    0,  /* ZBID_DEFAULT sorts like the desktop band */
    0,  /* ZBID_DESKTOP */
    17, /* ZBID_UIACCESS */
    15, /* ZBID_IMMERSIVE_IHM */
    10, /* ZBID_IMMERSIVE_NOTIFICATION */
    7,  /* ZBID_IMMERSIVE_APPCHROME */
    8,  /* ZBID_IMMERSIVE_MOGO */
    11, /* ZBID_IMMERSIVE_EDGY */
    4,  /* ZBID_IMMERSIVE_INACTIVEMOBODY */
    3,  /* ZBID_IMMERSIVE_INACTIVEDOCK */
    6,  /* ZBID_IMMERSIVE_ACTIVEMOBODY */
    5,  /* ZBID_IMMERSIVE_ACTIVEDOCK */
    2,  /* ZBID_IMMERSIVE_BACKGROUND */
    9,  /* ZBID_IMMERSIVE_SEARCH */
    16, /* ZBID_GENUINE_WINDOWS */
    1,  /* ZBID_IMMERSIVE_RESTRICTED */
    12, /* ZBID_SYSTEM_TOOLS */
    13, /* ZBID_LOCK */
    14, /* ZBID_ABOVELOCK_UX */
};

static
ULONG
IntBandRank(
    _In_ ULONG Band)
{
    return (Band <= ZBID_LAST) ? gBandRank[Band] : 0;
}

BOOLEAN
FASTCALL
IntIsValidBand(
    _In_ ULONG Band)
{
    return (Band >= ZBID_DESKTOP && Band <= ZBID_LAST);
}

/* Whether the window's siblings are sorted by band */
static
BOOLEAN
IntIsBandedWindow(
    _In_ PWND Wnd)
{
    return (Wnd->spwndParent != NULL && UserIsDesktopWindow(Wnd->spwndParent));
}

/* Rank of a sibling relative to the window being placed: below zero sorts under it */
static
LONG
IntBandCompare(
    _In_ PWND Sibling,
    _In_ PWND Wnd)
{
    return (LONG)IntBandRank(Sibling->ZBand) - (LONG)IntBandRank(Wnd->ZBand);
}

/**
 * @brief
 * Moves an insertion point so that a top level window stays inside its band.
 *
 * @param[in] After
 * The sibling to link after, NULL for the top of the list.
 */
PWND
FASTCALL
IntBandClampInsertAfter(
    _In_ PWND Wnd,
    _In_opt_ PWND After)
{
    PWND Next;

    if (!IntIsBandedWindow(Wnd))
        return After;

    /* Climb out of a lower band */
    while (After != NULL && IntBandCompare(After, Wnd) < 0)
        After = After->spwndPrev;

    /* Sink below every higher band */
    Next = After ? After->spwndNext : Wnd->spwndParent->spwndChild;
    while (Next != NULL && IntBandCompare(Next, Wnd) > 0)
    {
        After = Next;
        Next = Next->spwndNext;
    }

    return After;
}

/* The first sibling HWND_TOP may consider, skipping higher bands */
PWND
FASTCALL
IntBandTopSibling(
    _In_ PWND Wnd)
{
    PWND Sibling = Wnd->spwndParent->spwndChild;

    if (!IntIsBandedWindow(Wnd))
        return Sibling;

    while (Sibling != NULL && IntBandCompare(Sibling, Wnd) > 0)
        Sibling = Sibling->spwndNext;
    return Sibling;
}

/* Whether a sibling belongs to a band under the window's */
BOOLEAN
FASTCALL
IntBandIsBelow(
    _In_ PWND Wnd,
    _In_ PWND Sibling)
{
    return IntIsBandedWindow(Wnd) && IntBandCompare(Sibling, Wnd) < 0;
}

/**
 * @brief
 * Decides how the calling process may use bands, the way Windows does when it connects:
 * an .imrsiv section makes an app container an immersive app and anything else at medium
 * integrity or above a broker. Code signing is not checked, ReactOS has no code integrity.
 */
VOID
FASTCALL
UserDecideImmersiveType(
    _Inout_ PPROCESSINFO ppi,
    _In_ PEPROCESS Process)
{
    HANDLE hToken;
    NTSTATUS Status;
    ULONG Value, Length, Rid = 0;
    BOOLEAN AppContainer = FALSE, Immersive = FALSE;
    UCHAR Buffer[sizeof(TOKEN_MANDATORY_LABEL) + SECURITY_MAX_SID_SIZE];
    PTOKEN_MANDATORY_LABEL Label = (PTOKEN_MANDATORY_LABEL)Buffer;

    ppi->ImmersiveType = IMMERSIVE_PROCESS_NONE;
    ppi->UIAccess = FALSE;

    if (Process != PsGetCurrentProcess())
        return;

    Status = ZwOpenProcessTokenEx(NtCurrentProcess(), TOKEN_QUERY, OBJ_KERNEL_HANDLE, &hToken);
    if (!NT_SUCCESS(Status))
        return;

    if (NT_SUCCESS(ZwQueryInformationToken(hToken, TokenUIAccess, &Value, sizeof(Value), &Length)))
        ppi->UIAccess = (Value != 0);
    if (NT_SUCCESS(ZwQueryInformationToken(hToken, TokenIsAppContainer, &Value, sizeof(Value), &Length)))
        AppContainer = (Value != 0);
    if (NT_SUCCESS(ZwQueryInformationToken(hToken, TokenIntegrityLevel, Buffer, sizeof(Buffer), &Length)) &&
        RtlValidSid(Label->Label.Sid))
    {
        Rid = *RtlSubAuthoritySid(Label->Label.Sid, *RtlSubAuthorityCountSid(Label->Label.Sid) - 1);
    }
    ZwClose(hToken);

    _SEH2_TRY
    {
        PIMAGE_NT_HEADERS NtHeaders = RtlImageNtHeader(Process->SectionBaseAddress);
        PIMAGE_SECTION_HEADER Section;
        USHORT Index;

        if (NtHeaders)
        {
            Section = IMAGE_FIRST_SECTION(NtHeaders);
            for (Index = 0; Index < NtHeaders->FileHeader.NumberOfSections; Index++, Section++)
            {
                if (RtlCompareMemory(Section->Name, ".imrsiv", IMAGE_SIZEOF_SHORT_NAME) == IMAGE_SIZEOF_SHORT_NAME)
                {
                    Immersive = TRUE;
                    break;
                }
            }
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Immersive = FALSE;
    }
    _SEH2_END;

    if (!Immersive)
        return;

    if (AppContainer)
        ppi->ImmersiveType = IMMERSIVE_PROCESS_APP;
    else if (Rid >= SECURITY_MANDATORY_MEDIUM_RID)
        ppi->ImmersiveType = IMMERSIVE_PROCESS_BROKER;
    else
        WARN("Low integrity immersive image in process %p gets no band rights\n", Process);
}

BOOLEAN
FASTCALL
IntIsImmersiveBroker(
    _In_ PPROCESSINFO ppi)
{
    PEPROCESS Process = ppi->peProcess;

    if (ppi->ImmersiveType == IMMERSIVE_PROCESS_BROKER)
        return TRUE;
    return (Process == gpepCSRSS || IntDwmIsProcess(Process));
}

/**
 * @brief
 * Whether a process may put a window in a band.
 *
 * @param[in] Relative
 * The owner or parent the window gets, if any: an owner in the UI access band lets its
 * owned windows join it.
 */
BOOLEAN
FASTCALL
IntIsValidBandForProcess(
    _In_ PPROCESSINFO ppi,
    _In_ ULONG Band,
    _In_opt_ PWND Relative)
{
    if (IntIsImmersiveBroker(ppi))
        return TRUE;

    if (ppi->ImmersiveType == IMMERSIVE_PROCESS_APP)
    {
        switch (Band)
        {
            case ZBID_DESKTOP:
                return gbModernOnDesktop;
            case ZBID_IMMERSIVE_NOTIFICATION:
            case ZBID_IMMERSIVE_MOGO:
            case ZBID_IMMERSIVE_INACTIVEMOBODY:
            case ZBID_IMMERSIVE_INACTIVEDOCK:
            case ZBID_IMMERSIVE_ACTIVEMOBODY:
            case ZBID_IMMERSIVE_ACTIVEDOCK:
            case ZBID_IMMERSIVE_SEARCH:
            case ZBID_IMMERSIVE_RESTRICTED:
            case ZBID_LOCK:
            case ZBID_ABOVELOCK_UX:
                return TRUE;
        }
        return FALSE;
    }

    if (Band == ZBID_DESKTOP)
        return TRUE;
    if (Band != ZBID_UIACCESS)
        return FALSE;
    return ppi->UIAccess || (Relative && Relative->ZBand == ZBID_UIACCESS);
}

/**
 * @brief
 * Picks the band of a window being created.
 *
 * @return
 * ERROR_SUCCESS, or the error CreateWindowInBand fails with.
 */
DWORD
FASTCALL
IntResolveCreateBand(
    _In_ PTHREADINFO pti,
    _In_ const CREATESTRUCTW *Cs,
    _In_opt_ PWND ParentWindow,
    _In_opt_ PWND OwnerWindow,
    _In_ ULONG RequestedBand,
    _In_ ULONG TypeFlags,
    _Out_ PULONG pBand)
{
    PPROCESSINFO ppi = pti->ppi;
    PWND Relative;
    ULONG Band = RequestedBand;

    *pBand = ZBID_DESKTOP;

    if (TypeFlags & ~CWIB_TYPE_VALID)
        return ERROR_INVALID_PARAMETER;
    if ((TypeFlags & CWIB_TYPE_IMMERSIVE) && ppi->ImmersiveType == IMMERSIVE_PROCESS_NONE)
        return ERROR_ACCESS_DENIED;
    if ((TypeFlags & CWIB_TYPE_BROKERED) && !IntIsImmersiveBroker(ppi))
        return ERROR_ACCESS_DENIED;

    if (Band != ZBID_DEFAULT)
    {
        if (!IntIsValidBand(Band) || Band == ZBID_IMMERSIVE_RESTRICTED)
            return ERROR_INVALID_PARAMETER;

        /* A modern app reaches the desktop band only when that is enabled */
        if (ppi->ImmersiveType == IMMERSIVE_PROCESS_APP && Band == ZBID_DESKTOP &&
            (!gbModernOnDesktop || !(TypeFlags & CWIB_TYPE_IMMERSIVE)))
        {
            return ERROR_INVALID_PARAMETER;
        }
    }

    Relative = OwnerWindow;
    if (Relative == NULL && ParentWindow != NULL && !UserIsDesktopWindow(ParentWindow))
        Relative = ParentWindow;

    if (Relative != NULL)
    {
        ULONG RelativeBand = Relative->ZBand ? Relative->ZBand : ZBID_DESKTOP;

        if (Band == ZBID_DEFAULT)
            Band = RelativeBand;
        else if (Band != RelativeBand)
            return ERROR_INVALID_PARAMETER;
    }
    else if (Band == ZBID_DEFAULT)
    {
        Band = ((Cs->dwExStyle & WS_EX_TOPMOST) && ppi->UIAccess) ? ZBID_UIACCESS : ZBID_DESKTOP;
    }

    if (!IntIsValidBandForProcess(ppi, Band, Relative))
        return ERROR_ACCESS_DENIED;

    *pBand = Band;
    return ERROR_SUCCESS;
}

/* Gives a window and all of its children a band */
static
VOID
IntSetWindowTreeBand(
    _In_ PWND Wnd,
    _In_ ULONG Band)
{
    PWND Child;

    Wnd->ZBand = Band;
    for (Child = Wnd->spwndChild; Child; Child = Child->spwndNext)
        IntSetWindowTreeBand(Child, Band);
}

/* Whether a window, or one of its children, is owned by Root */
static
BOOLEAN
IntIsInOwnedTree(
    _In_ PWND Wnd,
    _In_ PWND Root)
{
    PWND Owner, Child;

    for (Owner = Wnd->spwndOwner; Owner; Owner = Owner->spwndOwner)
    {
        if (Owner == Root)
            return TRUE;
    }

    for (Child = Wnd->spwndChild; Child; Child = Child->spwndNext)
    {
        if (IntIsInOwnedTree(Child, Root))
            return TRUE;
    }
    return FALSE;
}

/**
 * @brief
 * Moves a window's group to another band: its root owner and every window of the old band
 * that root owns, keeping their order inside the group.
 */
static
VOID
IntSetWindowGroupBand(
    _In_ PWND Window,
    _In_ ULONG Band)
{
    PWND Root, Sibling, *List;
    ULONG OldBand, Count = 0, Index;

    Root = UserGetAncestor(Window, GA_ROOTOWNER);
    if (!Root)
        Root = Window;
    OldBand = Root->ZBand;

    for (Sibling = Root->spwndParent->spwndChild; Sibling; Sibling = Sibling->spwndNext)
    {
        if (Sibling->ZBand == OldBand && (Sibling == Root || IntIsInOwnedTree(Sibling, Root)))
            Count++;
    }
    if (Count == 0)
        return;

    List = ExAllocatePoolWithTag(PagedPool, Count * sizeof(*List), USERTAG_WINDOWLIST);
    if (!List)
    {
        IntSetWindowTreeBand(Root, Band);
        return;
    }

    Index = 0;
    for (Sibling = Root->spwndParent->spwndChild; Sibling && Index < Count; Sibling = Sibling->spwndNext)
    {
        if (Sibling->ZBand == OldBand && (Sibling == Root || IntIsInOwnedTree(Sibling, Root)))
            List[Index++] = Sibling;
    }

    /* Link from the bottom of the group up so each one lands above the last */
    while (Index > 0)
    {
        Index -= 1;
        Sibling = List[Index];

        IntUnlinkWindow(Sibling);
        if (Band != ZBID_DESKTOP)
        {
            Sibling->state &= ~WNDS_TOGGLETOPMOST;
            Sibling->ExStyle &= ~WS_EX_TOPMOST;
        }
        IntSetWindowTreeBand(Sibling, Band);
        IntLinkHwnd(Sibling, HWND_TOP);
    }

    ExFreePoolWithTag(List, USERTAG_WINDOWLIST);
}

/* Whether a thread was granted immersive app manager access on its desktop */
BOOLEAN
FASTCALL
IntIamAccessGranted(
    _In_ PTHREADINFO pti)
{
    PDESKTOP Desktop = pti->rpdesk;

    return (Desktop != NULL && Desktop->IamGeneration != 0 &&
            pti->IamDesktop == Desktop && pti->IamGeneration == Desktop->IamGeneration);
}

/* Whether the thread took its desktop's IAM key */
static
BOOLEAN
IntIsIamThread(
    _In_ PTHREADINFO pti)
{
    PDESKTOP Desktop = pti->rpdesk;

    return (Desktop != NULL && Desktop->IamThreadId != NULL &&
            Desktop->IamThreadId == PsGetThreadId(pti->pEThread));
}

BOOLEAN
FASTCALL
IntIsShellProcess(
    _In_ PTHREADINFO pti)
{
    return (pti->pDeskInfo != NULL && pti->pDeskInfo->ppiShellProcess == pti->ppi);
}

/* A new shell window was set: old grants stop working and a new key waits for the shell */
VOID
FASTCALL
IntIamResetDesktop(
    _Inout_ PDESKTOP Desktop)
{
    LARGE_INTEGER Counter = KeQueryPerformanceCounter(NULL);
    ULONG Seed = Counter.LowPart ^ (ULONG)(ULONG_PTR)Desktop ^ (ULONG)KeQueryInterruptTime();
    ULONG64 Key;

    gIamGeneration += 1;
    if (gIamGeneration == 0)
        gIamGeneration = 1;

    Key = ((ULONG64)RtlRandomEx(&Seed) << 33) ^ ((ULONG64)RtlRandomEx(&Seed) << 2) ^ RtlRandomEx(&Seed);

    Desktop->IamGeneration = gIamGeneration;
    Desktop->IamKey = Key;
    Desktop->IamKeyAvailable = TRUE;
    Desktop->IamThreadId = NULL;
    Desktop->hwndShellWndManagement = NULL;
    Desktop->ShellWndBehavior = 0;
}

VOID
FASTCALL
IntIamThreadCleanup(
    _In_ PTHREADINFO pti)
{
    PDESKTOP Desktop = pti->rpdesk;

    if (Desktop && IntIsIamThread(pti))
        Desktop->IamThreadId = NULL;
    pti->IamDesktop = NULL;
    pti->IamGeneration = 0;
}

/* The window the shell registered for window arrangement, if it still exists */
static
PWND
IntGetShellWndManagementWindow(
    _In_ PDESKTOP Desktop)
{
    PWND Window;

    if (!Desktop || !Desktop->hwndShellWndManagement)
        return NULL;

    Window = ValidateHwndNoErr(Desktop->hwndShellWndManagement);
    if (!Window || (Window->state & WNDS_DESTROYED))
    {
        Desktop->hwndShellWndManagement = NULL;
        return NULL;
    }
    return Window;
}

/* Desktop and message windows take no part in shell window management */
static
PWND
IntValidateManagedWindow(
    _In_ HWND hWnd)
{
    PWND Window = UserGetWindowObject(hWnd);

    if (Window && (UserIsDesktopWindow(Window) || UserIsMessageWindow(Window)))
        return NULL;
    return Window;
}

/**
 * @brief
 * Reads the band of a window.
 */
BOOL
APIENTRY
NtUserGetWindowBand(
    _In_ HWND hWnd,
    _Out_ PDWORD pdwBand)
{
    PWND Window;
    BOOL Ret = FALSE;

    UserEnterShared();

    Window = UserGetWindowObject(hWnd);
    if (!Window)
        goto Exit;

    if (!pdwBand)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Exit;
    }

    _SEH2_TRY
    {
        ProbeForWrite(pdwBand, sizeof(*pdwBand), sizeof(ULONG));
        *pdwBand = Window->ZBand ? Window->ZBand : ZBID_DESKTOP;
        Ret = TRUE;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
    }
    _SEH2_END;

Exit:
    UserLeave();
    return Ret;
}

/**
 * @brief
 * Moves a top level window, with the windows it owns, to another band and places it there.
 * Only a thread the shell granted immersive app manager access may do this.
 */
BOOL
APIENTRY
NtUserSetWindowBand(
    _In_ HWND hWnd,
    _In_opt_ HWND hwndInsertAfter,
    _In_ DWORD dwBand)
{
    PTHREADINFO pti;
    PWND Window, After = NULL;
    USER_REFERENCE_ENTRY Ref;
    DWORD Error = ERROR_SUCCESS;
    BOOL Ret = FALSE;

    UserEnterExclusive();
    pti = PsGetCurrentThreadWin32Thread();

    Window = IntValidateManagedWindow(hWnd);
    if (!Window)
        goto Exit;

    if (hwndInsertAfter != HWND_TOP && hwndInsertAfter != HWND_BOTTOM &&
        hwndInsertAfter != HWND_TOPMOST && hwndInsertAfter != HWND_NOTOPMOST)
    {
        After = IntValidateManagedWindow(hwndInsertAfter);
        if (!After)
            goto Exit;
    }

    if (After && After->ZBand != dwBand && After->ZBand != Window->ZBand)
        Error = ERROR_ACCESS_DENIED;
    else if (!IntIamAccessGranted(pti))
        Error = ERROR_ACCESS_DENIED;
    else if (!IntIsValidBand(dwBand))
        Error = ERROR_INVALID_PARAMETER;
    else if (!IntIsValidBandForProcess(pti->ppi, dwBand, NULL) ||
             dwBand == ZBID_IMMERSIVE_RESTRICTED ||
             Window->ZBand == ZBID_IMMERSIVE_RESTRICTED)
        Error = ERROR_ACCESS_DENIED;
    else if (!IntIsBandedWindow(Window) || (Window->state2 & WNDS2_INDESTROY))
        Error = ERROR_INVALID_PARAMETER;
    else if (After && After->ZBand != dwBand)
        Error = ERROR_INVALID_PARAMETER;
    else if ((hwndInsertAfter == HWND_TOPMOST || hwndInsertAfter == HWND_NOTOPMOST) && dwBand != ZBID_DESKTOP)
        Error = ERROR_INVALID_PARAMETER;

    if (Error != ERROR_SUCCESS)
    {
        EngSetLastError(Error);
        goto Exit;
    }

    UserRefObjectCo(Window, &Ref);
    if (Window->ZBand != dwBand)
        IntSetWindowGroupBand(Window, dwBand);
    Ret = co_WinPosSetWindowPos(Window,
                                hwndInsertAfter,
                                0, 0, 0, 0,
                                SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE);
    UserDerefObjectCo(Window);

Exit:
    UserLeave();
    return Ret;
}

/**
 * @brief
 * Whether a window is a child of its desktop window.
 */
BOOL
APIENTRY
NtUserIsTopLevelWindow(
    _In_ HWND hWnd)
{
    PWND Window;
    BOOL Ret = FALSE;

    UserEnterShared();
    Window = UserGetWindowObject(hWnd);
    if (Window)
        Ret = IntIsTopLevelWindow(Window);
    UserLeave();
    return Ret;
}

/**
 * @brief
 * Hands the desktop's immersive app manager key to the shell, once per shell window.
 */
BOOL
APIENTRY
NtUserAcquireIAMKey(
    _Out_ PULONG64 pKey)
{
    PTHREADINFO pti;
    PDESKTOP Desktop;
    BOOL Ret = FALSE;

    UserEnterExclusive();
    pti = PsGetCurrentThreadWin32Thread();
    Desktop = pti->rpdesk;

    if (!Desktop || !IntIsShellProcess(pti) || !pti->pDeskInfo->spwndShell ||
        Desktop->IamThreadId != NULL || !Desktop->IamKeyAvailable)
    {
        EngSetLastError(ERROR_ACCESS_DENIED);
        goto Exit;
    }

    _SEH2_TRY
    {
        ProbeForWrite(pKey, sizeof(*pKey), sizeof(ULONG));
        *pKey = Desktop->IamKey;
        Ret = TRUE;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
    }
    _SEH2_END;

    if (Ret)
    {
        Desktop->IamThreadId = PsGetThreadId(pti->pEThread);
        Desktop->IamKeyAvailable = FALSE;
    }

Exit:
    UserLeave();
    return Ret;
}

/**
 * @brief
 * Grants or revokes immersive app manager access for the calling shell thread.
 */
BOOL
APIENTRY
NtUserEnableIAMAccess(
    _In_ ULONG64 Key,
    _In_ BOOL bEnable)
{
    PTHREADINFO pti;
    PDESKTOP Desktop;
    BOOL Ret = FALSE;

    UserEnterExclusive();
    pti = PsGetCurrentThreadWin32Thread();
    Desktop = pti->rpdesk;

    if (!Desktop || !IntIsShellProcess(pti) || !pti->pDeskInfo->spwndShell ||
        Desktop->IamThreadId == NULL || Key != Desktop->IamKey)
    {
        EngSetLastError(ERROR_ACCESS_DENIED);
        goto Exit;
    }

    if (bEnable)
    {
        pti->IamDesktop = Desktop;
        pti->IamGeneration = Desktop->IamGeneration;
    }
    else
    {
        pti->IamDesktop = NULL;
        pti->IamGeneration = 0;
    }
    Ret = TRUE;

Exit:
    UserLeave();
    return Ret;
}

/**
 * @brief
 * Drops the remembered foreground window of a desktop that is not taking input.
 */
BOOL
APIENTRY
NtUserClearForeground(VOID)
{
    PTHREADINFO pti;
    BOOL Ret = FALSE;

    UserEnterExclusive();
    pti = PsGetCurrentThreadWin32Thread();

    if (pti->rpdesk == gpdeskInputDesktop || !IntIamAccessGranted(pti))
    {
        EngSetLastError(ERROR_ACCESS_DENIED);
        goto Exit;
    }

    if (pti->rpdesk && pti->rpdesk->spwndForeground)
        UserAssignmentUnlock((PVOID*)&pti->rpdesk->spwndForeground);
    Ret = TRUE;

Exit:
    UserLeave();
    return Ret;
}

/* Checks shared by the calls the shell's window manager makes on other threads' windows */
static
DWORD
IntCheckShellWndManagementCaller(
    _In_ PTHREADINFO pti,
    _Out_ PWND *ppwndManager)
{
    PWND Manager = IntGetShellWndManagementWindow(pti->rpdesk);

    *ppwndManager = Manager;
    if (!Manager || !IntIamAccessGranted(pti) || Manager->head.pti->ppi != pti->ppi)
        return ERROR_ACCESS_DENIED;
    return ERROR_SUCCESS;
}

static
BOOLEAN
IntCaptureRect(
    _In_ const RECT *pSource,
    _Out_ PRECT pRect)
{
    BOOLEAN Ok = TRUE;

    _SEH2_TRY
    {
        ProbeForRead(pSource, sizeof(*pRect), sizeof(ULONG));
        *pRect = *pSource;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
        Ok = FALSE;
    }
    _SEH2_END;
    return Ok;
}

/**
 * @brief
 * The shell places another thread's window, and gives the rectangle it restores to.
 */
BOOL
APIENTRY
NtUserSetWindowArrangement(
    _In_ HWND hWnd,
    _In_ const RECT *pWindowRect,
    _In_opt_ const RECT *pRestoreRect,
    _In_ DWORD dwFlags)
{
    PTHREADINFO pti;
    PWND Window, Manager;
    RECT WindowRect, RestoreRect;
    USER_REFERENCE_ENTRY Ref;
    DWORD Error;
    BOOL Ret = FALSE;

    UserEnterExclusive();
    pti = PsGetCurrentThreadWin32Thread();

    Window = IntValidateManagedWindow(hWnd);
    if (!Window)
        goto Exit;

    Error = IntCheckShellWndManagementCaller(pti, &Manager);
    if (Error == ERROR_SUCCESS && (Window->head.pti == pti || (dwFlags & ~3)))
        Error = ERROR_INVALID_PARAMETER;
    if (Error == ERROR_SUCCESS && (MsqIsHung(Window->head.pti, MSQ_HUNG) || IntIsGhostWindow(Window)))
        Error = ERROR_INVALID_STATE;
    if (Error == ERROR_SUCCESS && !(dwFlags & 1) && !CanForceFG(pti->ppi))
        Error = ERROR_ACCESS_DENIED;
    if (Error != ERROR_SUCCESS)
    {
        EngSetLastError(Error);
        goto Exit;
    }

    if (!IntCaptureRect(pWindowRect, &WindowRect))
        goto Exit;
    if (pRestoreRect && !IntCaptureRect(pRestoreRect, &RestoreRect))
        goto Exit;

    UserRefObjectCo(Window, &Ref);
    if (pRestoreRect)
    {
        WinPosInitInternalPos(Window, (PRECTL)&Window->rcWindow);
        Window->InternalPos.NormalRect = RestoreRect;
    }
    Ret = co_WinPosSetWindowPos(Window,
                                NULL,
                                WindowRect.left,
                                WindowRect.top,
                                WindowRect.right - WindowRect.left,
                                WindowRect.bottom - WindowRect.top,
                                SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
    UserDerefObjectCo(Window);

Exit:
    UserLeave();
    return Ret;
}

/**
 * @brief
 * The shell asks another thread's window to take one of the arranged show states.
 */
BOOL
APIENTRY
NtUserSetWindowShowState(
    _In_ HWND hWnd,
    _In_ DWORD dwShowState,
    _In_ DWORD dwReserved,
    _In_opt_ const RECT *pRect)
{
    PTHREADINFO pti;
    PWND Window, Manager;
    RECT Rect;
    DWORD Error;
    BOOL Ret = FALSE;

    UserEnterExclusive();
    pti = PsGetCurrentThreadWin32Thread();

    Window = IntValidateManagedWindow(hWnd);
    if (!Window)
        goto Exit;

    Error = IntCheckShellWndManagementCaller(pti, &Manager);
    if (Error == ERROR_SUCCESS && Window->head.pti != pti)
    {
        if (dwReserved != 0)
            Error = ERROR_INVALID_FLAGS;
        else if (dwShowState > 5)
            Error = ERROR_INVALID_PARAMETER;
    }
    else if (Error == ERROR_SUCCESS)
    {
        Error = ERROR_INVALID_PARAMETER;
    }
    if (Error != ERROR_SUCCESS)
    {
        EngSetLastError(Error);
        goto Exit;
    }

    if (pRect)
    {
        PMONITOR Monitor;
        RECT Visible;

        if (!IntCaptureRect(pRect, &Rect))
            goto Exit;
        Monitor = UserMonitorFromRect((PRECTL)&Window->rcWindow, MONITOR_DEFAULTTONEAREST);
        if (!Monitor || !RECTL_bIntersectRect((PRECTL)&Visible, (PRECTL)&Rect, (PRECTL)&Monitor->rcWork))
        {
            EngSetLastError(ERROR_INVALID_PARAMETER);
            goto Exit;
        }
        WinPosInitInternalPos(Window, (PRECTL)&Window->rcWindow);
        Window->InternalPos.NormalRect = Rect;
    }

    /* The arranged states themselves are not modeled, the request is accepted */
    Ret = TRUE;

Exit:
    UserLeave();
    return Ret;
}

/**
 * @brief
 * The shell tells win32k the tracking sizes it allows a window it sizes.
 */
BOOL
APIENTRY
NtUserUpdateWindowTrackingInfo(
    _In_ HWND hWnd,
    _In_ const SIZE *pMaxTrack,
    _In_ const SIZE *pMinTrack)
{
    PTHREADINFO pti;
    PWND Window, Manager;
    SIZE MaxTrack, MinTrack;
    BOOL Ret = FALSE;

    UserEnterExclusive();
    pti = PsGetCurrentThreadWin32Thread();

    Window = IntValidateManagedWindow(hWnd);
    if (!Window)
        goto Exit;

    if (!(pti->rpdesk && (pti->rpdesk->ShellWndBehavior & SHELL_WND_BEHAVIOR_VALID) && IntIsTopLevelWindow(Window)))
    {
        EngSetLastError(ERROR_INVALID_STATE);
        goto Exit;
    }
    if (IntCheckShellWndManagementCaller(pti, &Manager) != ERROR_SUCCESS)
    {
        EngSetLastError(ERROR_ACCESS_DENIED);
        goto Exit;
    }

    _SEH2_TRY
    {
        ProbeForRead(pMaxTrack, sizeof(MaxTrack), sizeof(ULONG));
        MaxTrack = *pMaxTrack;
        ProbeForRead(pMinTrack, sizeof(MinTrack), sizeof(ULONG));
        MinTrack = *pMinTrack;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
        _SEH2_YIELD(goto Exit);
    }
    _SEH2_END;

    if (MaxTrack.cx <= 0 || MaxTrack.cy <= 0 || MinTrack.cx <= 0 || MinTrack.cy <= 0 ||
        MaxTrack.cx < MinTrack.cx || MaxTrack.cy < MinTrack.cy)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Exit;
    }

    Ret = TRUE;

Exit:
    UserLeave();
    return Ret;
}

/* Whether a window's awareness is one of the per monitor ones */
static
BOOLEAN
IntIsPerMonitorWindow(
    _In_ PWND Window)
{
    return (Window->DpiAwareness == USER_DPI_PER_MONITOR_AWARE ||
            Window->DpiAwareness == USER_DPI_PER_MONITOR_AWARE_V2);
}

/**
 * @brief
 * Lets the children of a per monitor aware top level window see DPI changes.
 */
BOOL
APIENTRY
NtUserEnableChildWindowDpiMessage(
    _In_ HWND hWnd,
    _In_ BOOL bEnable)
{
    PWND Window;
    BOOL Ret = FALSE;

    UserEnterExclusive();

    Window = UserGetWindowObject(hWnd);
    if (Window && IntIsPerMonitorWindow(Window) && IntIsTopLevelWindow(Window))
    {
        if (bEnable)
            Window->ShellFlags |= WNDSF_CHILDDPIMESSAGE;
        else
            Window->ShellFlags &= ~WNDSF_CHILDDPIMESSAGE;
        Ret = TRUE;
    }

    UserLeave();
    return Ret;
}

BOOL
APIENTRY
NtUserIsChildWindowDpiMessageEnabled(
    _In_ HWND hWnd)
{
    PWND Window, Top;
    BOOL Ret = FALSE;

    UserEnterShared();

    Window = UserGetWindowObject(hWnd);
    if (Window && IntIsPerMonitorWindow(Window))
    {
        for (Top = Window; Top && Top->spwndParent; Top = Top->spwndParent)
        {
            if (IntIsTopLevelWindow(Top))
                break;
        }

        if (Top == Window)
            Ret = TRUE;
        else if (Top && (Top->ShellFlags & WNDSF_CHILDDPIMESSAGE))
            Ret = TRUE;
    }

    UserLeave();
    return Ret;
}

/**
 * @brief
 * Registers or removes the shell's message window that arranges windows.
 */
BOOL
FASTCALL
IntRegisterWindowArrangementCallout(
    _In_ PWND Window,
    _In_ BOOL bRegister)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
    PDESKTOP Desktop = pti->rpdesk;
    PWND Current;

    if ((pti->ppi->W32PF_flags & (W32PF_WOW | W32PF_WOW64)) || !IntIamAccessGranted(pti))
    {
        EngSetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }

    Current = IntGetShellWndManagementWindow(Desktop);
    if (!bRegister)
    {
        if (!Current)
            return TRUE;
        if (Current == Window && Current->head.pti == pti)
        {
            Desktop->hwndShellWndManagement = NULL;
            return TRUE;
        }
        EngSetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }

    if (Current)
    {
        EngSetLastError(ERROR_ALREADY_REGISTERED);
        return FALSE;
    }
    if (Window->head.pti != pti || !IntIsShellProcess(pti) || !IntIsIamThread(pti))
    {
        EngSetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    if (!UserIsMessageWindow(Window->spwndParent) || !IntIsPerMonitorWindow(Window))
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    Desktop->hwndShellWndManagement = UserHMGetHandle(Window);
    return TRUE;
}

/**
 * @brief
 * Turns shell window management behaviors on or off.
 *
 * @param[in] Mask
 * The behaviors to change.
 *
 * @param[in] Values
 * Their new state.
 */
BOOL
FASTCALL
IntEnableShellWindowManagementBehavior(
    _In_ DWORD Mask,
    _In_ DWORD Values)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
    PDESKTOP Desktop = pti->rpdesk;
    DWORD Behavior;

    if (!Desktop || !IntIamAccessGranted(pti))
    {
        EngSetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    if (Values & ~SHELL_WND_BEHAVIOR_VALID)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    Behavior = (Desktop->ShellWndBehavior & ~Mask) | (Mask & Values & SHELL_WND_BEHAVIOR_VALID);
    if (Behavior && !IntGetShellWndManagementWindow(Desktop))
    {
        Desktop->ShellWndBehavior = 0;
        EngSetLastError(ERROR_INVALID_STATE);
        return FALSE;
    }

    Desktop->ShellWndBehavior = Behavior;
    return TRUE;
}

/**
 * @brief
 * The core window a thread hosts for a modern app. No thread hosts one here.
 */
HWND
FASTCALL
IntGetModernAppWindow(
    _In_ PWND Window)
{
    UNREFERENCED_PARAMETER(Window);

    EngSetLastError(ERROR_INVALID_PARAMETER);
    return NULL;
}

/**
 * @brief
 * The shell asks another thread for a window's tracking sizes.
 */
BOOL
FASTCALL
IntGetWindowTrackInfoAsync(
    _In_ PWND Window)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
    PDESKTOP Desktop = pti->rpdesk;

    if (!IntIamAccessGranted(pti) || !IntIsShellProcess(pti) || Window->head.pti == pti ||
        !Desktop || !(Desktop->ShellWndBehavior & SHELL_WND_BEHAVIOR_VALID) ||
        !IntIsTopLevelWindow(Window) || MsqIsHung(Window->head.pti, MSQ_HUNG))
    {
        EngSetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }

    /* The sizes come back with WM_GETMINMAXINFO on the window's own thread */
    return UserPostMessage(UserHMGetHandle(Window), WM_NULL, 0, 0);
}

/**
 * @brief
 * Lets a per monitor aware process have its menus follow the monitor they show on.
 */
BOOL
FASTCALL
IntEnablePerMonitorMenuScaling(VOID)
{
    PTHREADINFO pti = PsGetCurrentThreadWin32Thread();
    ULONG Awareness = UserGetThreadDpiAwareness(pti);

    if (Awareness != USER_DPI_PER_MONITOR_AWARE && Awareness != USER_DPI_PER_MONITOR_AWARE_V2)
        return FALSE;

    pti->ppi->PerMonitorMenus = TRUE;
    return TRUE;
}
