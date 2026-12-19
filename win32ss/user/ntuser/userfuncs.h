#pragma once

FORCEINLINE PMENU UserGetMenuObject(HMENU hMenu)
{
   PMENU pMenu = UserGetObject(gHandleTable, hMenu, TYPE_MENU);
   if (!pMenu)
   {
      EngSetLastError(ERROR_INVALID_MENU_HANDLE);
   }
   return pMenu;
}

#define ASSERT_REFS_CO(_obj_) \
{ \
   LONG ref = ((PHEAD)_obj_)->cLockObj;\
   if (!(ref >= 1)){ \
      ERR_CH(UserObj, "ASSERT: obj 0x%p, refs %ld\n", _obj_, ref); \
      ASSERT(FALSE); \
   } \
}

#if 0
#define ASSERT_REFS_CO(_obj_) \
{ \
   PSINGLE_LIST_ENTRY e; \
   BOOL gotit=FALSE; \
   LONG ref = ((PHEAD)_obj_)->cLockObj;\
   if (!(ref >= 1)){ \
      ERR_CH(UserObj, "obj 0x%p, refs %i\n", _obj_, ref); \
      ASSERT(FALSE); \
   } \
   \
   e = PsGetCurrentThreadWin32Thread()->ReferencesList.Next; \
   while (e) \
   { \
      PUSER_REFERENCE_ENTRY ref = CONTAINING_RECORD(e, USER_REFERENCE_ENTRY, Entry); \
      if (ref->obj == _obj_){ gotit=TRUE; break; } \
      e = e->Next; \
   } \
   ASSERT(gotit); \
}
#endif

#define DUMP_REFS(obj) TRACE_CH(UserObj,"obj 0x%x, refs %i\n",obj, ((PHEAD)obj)->cLockObj)

PWND FASTCALL IntGetWindowObject(HWND hWnd);

/*************** DDE.C ****************/

BOOL FASTCALL IntDdeSendMessageHook(PWND,UINT,WPARAM,LPARAM);
BOOL APIENTRY IntDdePostMessageHook(IN PWND,IN UINT,IN WPARAM,IN OUT LPARAM*,IN OUT LONG_PTR*);
BOOL APIENTRY IntDdeGetMessageHook(PMSG,LONG_PTR);

/*************** MAIN.C ***************/

NTSTATUS NTAPI InitThreadCallback(PETHREAD Thread);

/*************** WINSTA.C ***************/

HWINSTA FASTCALL UserGetProcessWindowStation(VOID);

/*************** FOCUS.C ***************/

HWND FASTCALL UserGetActiveWindow(VOID);

HWND FASTCALL UserGetForegroundWindow(VOID);

HWND FASTCALL co_UserSetFocus(PWND Window);

/*************** WINDC.C ***************/

INT FASTCALL UserReleaseDC(PWND Window, HDC hDc, BOOL EndPaint);
HDC FASTCALL UserGetDCEx(PWND Window OPTIONAL, HANDLE ClipRegion, ULONG Flags);
HDC FASTCALL UserGetWindowDC(PWND Wnd);

/*************** SESSION.C ***************/

extern PRTL_ATOM_TABLE gAtomTable;
NTSTATUS FASTCALL InitSessionImpl(VOID);

/*************** METRIC.C ***************/

BOOL NTAPI InitMetrics(VOID);
LONG NTAPI UserGetSystemMetrics(ULONG Index);
BOOL FASTCALL UserIsDBCSEnabled(VOID);
BOOL FASTCALL UserIsIMMEnabled(VOID);
BOOL FASTCALL UserIsCTFIMEEnabled(VOID);

/*************** KEYBOARD.C ***************/

DWORD FASTCALL UserGetKeyState(DWORD key);
DWORD FASTCALL UserGetKeyboardType(DWORD TypeFlag);
HKL FASTCALL UserGetKeyboardLayout(DWORD dwThreadId);


/*************** MISC.C ***************/

int
__cdecl
_scwprintf(
    const wchar_t *format,
    ...);

BOOL FASTCALL
UserSystemParametersInfo(
  UINT uiAction,
  UINT uiParam,
  PVOID pvParam,
  UINT fWinIni);

VOID FASTCALL IntSetWindowState(PWND, UINT);
VOID FASTCALL IntClearWindowState(PWND, UINT);
PTHREADINFO FASTCALL IntTID2PTI(HANDLE);
HBRUSH FASTCALL GetControlBrush(PWND,HDC,UINT);
HBRUSH FASTCALL GetControlColor(PWND,PWND,HDC,UINT);

NTSTATUS
GetProcessLuid(
    IN PETHREAD Thread OPTIONAL,
    IN PEPROCESS Process OPTIONAL,
    OUT PLUID Luid);

/*************** MESSAGE.C ***************/

BOOL FASTCALL UserPostMessage(HWND Wnd,UINT Msg, WPARAM wParam, LPARAM lParam);

/*************** WINDOW.C ***************/

PWND FASTCALL UserGetWindowObject(HWND hWnd);
VOID FASTCALL co_DestroyThreadWindows(struct _ETHREAD *Thread);
HWND FASTCALL UserGetShellWindow(VOID);
HDC FASTCALL UserGetDCEx(PWND Window OPTIONAL, HANDLE ClipRegion, ULONG Flags);
BOOLEAN co_UserDestroyWindow(PVOID Object);
PWND FASTCALL UserGetAncestor(PWND Wnd, UINT Type);
BOOL APIENTRY DefSetText(PWND Wnd, PCWSTR WindowText);
DWORD FASTCALL IntGetWindowContextHelpId( PWND pWnd );

/*************** MENU.C ***************/

HMENU FASTCALL UserCreateMenu(PDESKTOP Desktop, BOOL PopupMenu);
BOOL FASTCALL UserSetMenuDefaultItem(PMENU Menu, UINT uItem, UINT fByPos);
BOOL FASTCALL UserDestroyMenu(HMENU hMenu);

/************** NONCLIENT **************/

VOID FASTCALL DefWndDoSizeMove(PWND pwnd, WORD wParam);
LRESULT NC_DoNCPaint(PWND,HDC,INT);
void FASTCALL NC_GetSysPopupPos(PWND, RECT *);
LRESULT NC_HandleNCActivate( PWND Wnd, WPARAM wParam, LPARAM lParam );
LRESULT NC_HandleNCCalcSize( PWND wnd, WPARAM wparam, RECTL *winRect, BOOL Suspended );
VOID NC_DrawFrame( HDC hDC, RECT *CurrentRect, BOOL Active, DWORD Style, DWORD ExStyle);
VOID UserDrawCaptionBar( PWND pWnd, HDC hDC, INT Flags);
void FASTCALL NC_GetInsideRect(PWND Wnd, RECT *rect);
LRESULT NC_HandleNCLButtonDown(PWND Wnd, WPARAM wParam, LPARAM lParam);
LRESULT NC_HandleNCLButtonDblClk(PWND Wnd, WPARAM wParam, LPARAM lParam);
LRESULT NC_HandleNCRButtonDown( PWND wnd, WPARAM wParam, LPARAM lParam );

/************** DEFWND **************/

HBRUSH FASTCALL DefWndControlColor(HDC hDC,UINT ctlType);
BOOL UserDrawSysMenuButton(PWND pWnd, HDC hDC, LPRECT Rect, BOOL Down);
BOOL UserPaintCaption(PWND pWnd, INT Flags);
PWND FASTCALL DWP_GetEnabledPopup(PWND pWnd);

/************** LAYERED **************/

BOOL FASTCALL SetLayeredStatus(PWND pWnd, BYTE set);
BOOL FASTCALL GetLayeredStatus(PWND pWnd);
VOID FASTCALL IntDestroyLayeredWindow(_In_ PWND pWnd);
BOOL FASTCALL IntGetLayeredWindowLayer(_In_ PWND pWnd, _Out_opt_ struct _DWM_LAYERED_ATTRIBUTES *pAttributes);
BOOL FASTCALL IntGetLayeredWindowAlpha(_In_ PWND pWnd, _Out_ PBYTE pAlpha);
BOOL FASTCALL IntCopyLayeredWindowLayer(_In_ PWND pWnd, _Inout_ PSURFACE psurfDst, _In_opt_ const RECTL *prclDirty);

/************** INPUT CONTEXT **************/

PIMC FASTCALL UserCreateInputContext(_In_ ULONG_PTR dwClientImcData);
VOID UserFreeInputContext(_In_opt_ PVOID Object);
BOOLEAN UserDestroyInputContext(_In_opt_ PVOID Object);

PVOID
AllocInputContextObject(
    _In_ PDESKTOP pDesk,
    _In_ PTHREADINFO pti,
    _In_ SIZE_T Size,
    _Out_ PVOID* HandleOwner);

/************************* dwm.c *************************/

VOID
FASTCALL
IntDwmNotifyWinEvent(
    _In_ DWORD Event,
    _In_opt_ PWND Window,
    _In_ LONG ObjectId);

VOID
FASTCALL
IntDwmProcessCleanup(
    _In_ PPROCESSINFO ProcessInfo);

BOOLEAN
FASTCALL
IntDwmIsCurrentProcess(VOID);

BOOLEAN
FASTCALL
IntDwmIsActive(VOID);

PEPROCESS
FASTCALL
IntDwmReferenceProcess(VOID);

BOOLEAN
FASTCALL
IntDwmIsProcess(
    _In_ PEPROCESS Process);

VOID
FASTCALL
IntDwmProcessShutdown(
    _In_ PPROCESSINFO ProcessInfo);

NTSTATUS
FASTCALL
IntDwmSendMessage(
    _Inout_ PPORT_MESSAGE Header,
    _In_ ULONG TotalLength);

NTSTATUS
FASTCALL
IntDwmSendSyncMessage(
    _Inout_ PPORT_MESSAGE Header,
    _In_ ULONG TotalLength);

BOOLEAN
FASTCALL
IntDwmIsKernelStarted(VOID);

/************************* comptrans.c *************************/

VOID
FASTCALL
IntDwmNotifyCompositionAttribute(
    _In_ PWND Window,
    _In_ ULONG Attribute,
    _In_reads_bytes_(Size) const VOID *Data,
    _In_ ULONG Size);

VOID
FASTCALL
IntDwmSetSoftwareCursor(
    _In_ BOOLEAN Software);

VOID
FASTCALL
IntDwmNotifyDisplayModeChange(VOID);

/************************* sprite.c *************************/

PWND
FASTCALL
IntDwmGetRedirectedWindow(
    _In_ PWND Window,
    _Out_opt_ HBITMAP *phbm);

BOOLEAN
FASTCALL
IntDwmIsRedirected(
    _In_ PWND Window);

BOOLEAN
FASTCALL
IntDwmGetSurfaceSize(
    _In_ PWND Window,
    _Out_ PSIZEL Size);

BOOLEAN
FASTCALL
IntDwmGetFrameBounds(
    _In_ PWND Window,
    _Out_ PRECT Bounds);

VOID
FASTCALL
IntDwmWindowRectChanged(
    _In_ PWND Window);

VOID
FASTCALL
IntDwmLayeredWindowUpdated(
    _In_ PWND Window,
    _In_opt_ const RECTL *prclDirty);

VOID
FASTCALL
IntDwmLayeredAttributesChanged(
    _In_ PWND Window);

VOID
FASTCALL
IntDwmScaleChanged(
    _In_ PWND Window);

VOID
FASTCALL
IntDwmNotifyWindowRegion(
    _In_ PWND Window);

VOID
FASTCALL
IntDwmSpriteWinEvent(
    _In_ DWORD Event,
    _In_ PWND Window);

VOID
FASTCALL
IntDwmWindowFreed(
    _In_ PWND Window);

VOID
FASTCALL
IntDwmSwapChainWindowFreed(
    _In_ PWND Window);

VOID
FASTCALL
IntDwmComposeAll(VOID);

VOID
FASTCALL
IntDwmNotifyActivation(
    _In_ PWND Window);

VOID
FASTCALL
IntDwmNotifyTextChange(
    _In_ PWND Window);

VOID
FASTCALL
IntDwmNotifyIconChange(
    _In_ PWND Window);

BOOLEAN
FASTCALL
co_IntDwmHitTestFrame(
    _In_ PWND Window,
    _In_ POINT Point,
    _Out_ PUSHORT HitTest);

VOID
FASTCALL
co_IntDwmLeaveFrame(
    _In_opt_ PWND Found,
    _In_ POINT Point,
    _In_ USHORT HitTest);

BOOLEAN
FASTCALL
co_IntDwmTrackCaptionButton(
    _In_ PWND Window,
    _In_ POINT Point,
    _In_ LONG Captured);

VOID
FASTCALL
IntDwmDecomposeAll(VOID);

/************************* dpi.c *************************/

ULONG
FASTCALL
UserGetThreadDpiAwareness(
    _In_ PTHREADINFO pti);

BOOL
FASTCALL
UserSetProcessDpiAwareness(
    _In_ ULONG Awareness);

ULONG
FASTCALL
UserGetProcessDpiAwareness(
    _In_opt_ HANDLE hProcess);

ULONG
FASTCALL
UserSetThreadDpiAwareness(
    _In_ ULONG Awareness);

VOID
FASTCALL
co_UserNotifyDpiChange(
    _In_ UINT OldDpi,
    _In_ UINT NewDpi);

VOID
FASTCALL
UserSetDpiVirtualizationPolicy(
    _In_ BOOLEAN bEnabled);

BOOLEAN
FASTCALL
UserIsDpiVirtualizationActive(VOID);

BOOLEAN
FASTCALL
UserIsThreadDpiVirtualized(
    _In_opt_ PTHREADINFO pti);

VOID
FASTCALL
UserUpdateClientDpi(
    _In_ PTHREADINFO pti);

VOID
FASTCALL
UserDecideProcessDpiVirtualization(
    _In_ PPROCESSINFO ppi);

INT
FASTCALL
UserDpiToVirtual(
    _In_ INT Value);

INT
FASTCALL
UserDpiFromVirtual(
    _In_ INT Value);

VOID
FASTCALL
UserDpiRectToVirtual(
    _Inout_ PRECT Rect);

VOID
FASTCALL
UserDpiRectFromVirtual(
    _Inout_ PRECT Rect);

/* THREADINFO.DpiMetricsScope */
#define USER_DPI_SCOPE_THREAD   0   /* the thread's own view */
#define USER_DPI_SCOPE_SCREEN   1   /* the screen's pixels */
#define USER_DPI_SCOPE_VIRTUAL  2   /* USER_VIRTUAL_DPI */

BOOLEAN
FASTCALL
UserDpiMetricsVirtualized(VOID);

ULONG
FASTCALL
UserDpiBeginWindowScope(
    _In_ PWND Window);

VOID
FASTCALL
UserDpiEndWindowScope(
    _In_ ULONG Old);

POINT
FASTCALL
UserDpiScreenPointToWindow(
    _In_ PWND Window,
    _In_ POINT Point);

POINT
FASTCALL
UserDpiWindowPointToScreen(
    _In_ PWND Window,
    _In_ POINT Point);

POINT
FASTCALL
UserDpiScreenPointToCaller(
    _In_ POINT Point);

POINT
FASTCALL
UserDpiCallerPointToScreen(
    _In_ POINT Point);

VOID
FASTCALL
UserDpiGetMonitorRects(
    _In_ PMONITOR pMonitor,
    _In_opt_ PWND Window,
    _Out_opt_ PRECT rcMonitor,
    _Out_opt_ PRECT rcWork);

/************************* dcomp.c *************************/

VOID
FASTCALL
IntDcompProcessCleanup(
    _In_ PEPROCESS Process);

BOOLEAN
FASTCALL
IntDcompIsCompositor(
    _In_ HANDLE Connection);

BOOLEAN
FASTCALL
IntDcompHasCompositor(VOID);

PVOID
FASTCALL
IntDcompSinkFromPoint(
    _In_ PWND Window,
    _In_ POINT Point);

VOID
FASTCALL
IntDcompDeleteSharedObject(
    _In_ PVOID Object);

/************************* compinput.c *************************/

/* What a composition object is, its body's first ULONG */
#define COMPOSITION_KIND_INPUT_SINK         1
#define COMPOSITION_KIND_SHARED_RESOURCE    2

NTSTATUS
FASTCALL
IntCompositionCreateObject(
    _In_ ULONG Kind,
    _In_ ULONG Size,
    _Out_ PVOID *Object);

POBJECT_TYPE
FASTCALL
IntCompositionObjectType(VOID);

NTSTATUS
FASTCALL
IntCompInputWindowForType(
    _In_ PVOID SinkObject,
    _In_ ULONG InputType,
    _Out_ HWND *Window,
    _Out_opt_ PBOOLEAN Routed);

HWND
FASTCALL
IntCompInputDesktopWindow(
    _In_ ULONG InputType);

BOOL
FASTCALL
IntCompInputSetDesktopSink(
    _In_opt_ HANDLE SinkHandle,
    _In_ PLUID SinkId);

NTSTATUS
FASTCALL
IntCompInputAttachVisual(
    _In_opt_ HANDLE SinkHandle,
    _In_ ULONG64 Visual,
    _Inout_ PVOID *Current);

VOID
FASTCALL
IntCompInputDetachVisual(
    _Inout_ PVOID *Current);

PWND
FASTCALL
IntCompInputWindowFromPoint(
    _In_ PWND Hit,
    _In_ POINT Point,
    _In_ ULONG InputType);

PWND
FASTCALL
IntCompInputQueueWindowFromPoint(
    _In_ PWND TopLevel,
    _In_ POINT Point,
    _Out_opt_ PULONG ViewId);

VOID
FASTCALL
IntCompInputSignalAttempt(
    _In_ ULONG ViewId);

/************************* dcompframe.c *************************/

NTSTATUS
FASTCALL
IntDcompFrameInitialize(VOID);

VOID
FASTCALL
IntDcompFrameCompositorGone(VOID);

VOID
FASTCALL
IntDcompFrameProcessCleanup(
    _In_ PPROCESSINFO ProcessInfo);

/************************* zband.c *************************/

BOOLEAN
FASTCALL
IntIsValidBand(
    _In_ ULONG Band);

PWND
FASTCALL
IntBandClampInsertAfter(
    _In_ PWND Wnd,
    _In_opt_ PWND After);

PWND
FASTCALL
IntBandTopSibling(
    _In_ PWND Wnd);

BOOLEAN
FASTCALL
IntBandIsBelow(
    _In_ PWND Wnd,
    _In_ PWND Sibling);

VOID
FASTCALL
UserDecideImmersiveType(
    _Inout_ PPROCESSINFO ppi,
    _In_ PEPROCESS Process);

BOOLEAN
FASTCALL
IntIsImmersiveBroker(
    _In_ PPROCESSINFO ppi);

BOOLEAN
FASTCALL
IntIsValidBandForProcess(
    _In_ PPROCESSINFO ppi,
    _In_ ULONG Band,
    _In_opt_ PWND Relative);

DWORD
FASTCALL
IntResolveCreateBand(
    _In_ PTHREADINFO pti,
    _In_ const CREATESTRUCTW *Cs,
    _In_opt_ PWND ParentWindow,
    _In_opt_ PWND OwnerWindow,
    _In_ ULONG RequestedBand,
    _In_ ULONG TypeFlags,
    _Out_ PULONG pBand);

BOOLEAN
FASTCALL
IntIamAccessGranted(
    _In_ PTHREADINFO pti);

BOOLEAN
FASTCALL
IntIsShellProcess(
    _In_ PTHREADINFO pti);

VOID
FASTCALL
IntIamResetDesktop(
    _Inout_ struct _DESKTOP *Desktop);

VOID
FASTCALL
IntIamThreadCleanup(
    _In_ PTHREADINFO pti);

BOOL
FASTCALL
IntRegisterWindowArrangementCallout(
    _In_ PWND Window,
    _In_ BOOL bRegister);

BOOL
FASTCALL
IntEnableShellWindowManagementBehavior(
    _In_ DWORD Mask,
    _In_ DWORD Values);

HWND
FASTCALL
IntGetModernAppWindow(
    _In_ PWND Window);

BOOL
FASTCALL
IntGetWindowTrackInfoAsync(
    _In_ PWND Window);

BOOL
FASTCALL
IntEnablePerMonitorMenuScaling(VOID);

/************************* wndcomp.c *************************/

BOOLEAN
FASTCALL
IntIsWindowCloaked(
    _In_ PWND Window);

VOID
FASTCALL
IntCloakLikeOwner(
    _In_ PWND Window,
    _In_ BOOLEAN Created);

/* EOF */
