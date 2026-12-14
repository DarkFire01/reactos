; Functions exported by Win 2K3 SP2
@ stdcall ActivateKeyboardLayout(long long) NtUserActivateKeyboardLayout
@ stdcall -version=0x600+ AddClipboardFormatListener(ptr) NtUserAddClipboardFormatListener
@ stdcall AdjustWindowRect(ptr long long)
@ stdcall AdjustWindowRectEx(ptr long long long)
@ stdcall AlignRects(ptr long long long)
@ stdcall AllowForegroundActivation()
@ stdcall AllowSetForegroundWindow(long)
@ stdcall AnimateWindow(long long long)
@ stdcall AnyPopup()
@ stdcall AppendMenuA(long long long ptr)
@ stdcall AppendMenuW(long long long ptr)
@ stdcall ArrangeIconicWindows(long)
@ stdcall AttachThreadInput(long long long) NtUserAttachThreadInput
@ stdcall BeginDeferWindowPos(long)
@ stdcall BeginPaint(long ptr) NtUserBeginPaint
@ stdcall BlockInput(long) NtUserBlockInput
@ stdcall BringWindowToTop(long)
@ stdcall BroadcastSystemMessage(long ptr long long long) BroadcastSystemMessageA
@ stdcall BroadcastSystemMessageA(long ptr long long long)
@ stdcall BroadcastSystemMessageExA(long ptr long long long ptr)
@ stdcall BroadcastSystemMessageExW(long ptr long long long ptr)
@ stdcall BroadcastSystemMessageW(long ptr long long long)
@ stdcall BuildReasonArray(ptr)
@ stdcall CalcMenuBar(long long long long long) NtUserCalcMenuBar
@ stdcall -version=0x601+ CalculatePopupWindowPosition(ptr ptr long ptr ptr) NtUserCalculatePopupWindowPosition
@ stdcall CallMsgFilter(ptr long) CallMsgFilterA
@ stdcall CallMsgFilterA(ptr long)
@ stdcall CallMsgFilterW(ptr long)
@ stdcall CallNextHookEx(long long long long)
@ stdcall CallWindowProcA(ptr long long long long)
@ stdcall CallWindowProcW(ptr long long long long)
@ stdcall CascadeChildWindows(long long)
@ stdcall CascadeWindows(long long ptr long ptr)
@ stdcall ChangeClipboardChain(long long) NtUserChangeClipboardChain
@ stdcall ChangeDisplaySettingsA(ptr long)
@ stdcall ChangeDisplaySettingsExA(str ptr long long ptr)
@ stdcall ChangeDisplaySettingsExW(wstr ptr long long ptr)
@ stdcall ChangeDisplaySettingsW(ptr long)
@ stdcall ChangeMenuA(long long ptr long long)
@ stdcall ChangeMenuW(long long ptr long long)
@ stdcall -version=0x600+ ChangeWindowMessageFilter(ptr long)
@ stdcall -version=0x601+ ChangeWindowMessageFilterEx(ptr long long ptr)
@ stdcall CharLowerA(str)
@ stdcall CharLowerBuffA(str long)
@ stdcall CharLowerBuffW(wstr long)
@ stdcall CharLowerW(wstr)
@ stdcall CharNextA(str)
@ stdcall CharNextExA(long str long)
@ stdcall CharNextW(wstr)
@ stdcall CharPrevA(str str)
@ stdcall CharPrevExA(long str str long)
@ stdcall CharPrevW(wstr wstr)
@ stdcall CharToOemA(str ptr)
@ stdcall CharToOemBuffA(str ptr long)
@ stdcall CharToOemBuffW(wstr ptr long)
@ stdcall CharToOemW(wstr ptr)
@ stdcall CharUpperA(str)
@ stdcall CharUpperBuffA(str long)
@ stdcall CharUpperBuffW(wstr long)
@ stdcall CharUpperW(wstr)
@ stdcall CheckDlgButton(long long long)
@ stdcall CheckMenuItem(long long long)
@ stdcall CheckMenuRadioItem(long long long long long)
@ stdcall CheckRadioButton(long long long long)
@ stdcall ChildWindowFromPoint(long double)
@ stdcall ChildWindowFromPointEx(long double long) ; Direct call NtUserChildWindowFromPointEx
@ stdcall CliImmSetHotKey(long long long ptr)
@ stdcall ClientThreadSetup()
@ stdcall ClientToScreen(long ptr)
@ stdcall ClipCursor(ptr) NtUserClipCursor
@ stdcall CloseClipboard() NtUserCloseClipboard
@ stdcall CloseDesktop(long) NtUserCloseDesktop
@ stdcall -version=0x601+ CloseGestureInfoHandle(ptr)
@ stdcall -version=0x601+ CloseTouchInputHandle(ptr) NtUserCloseTouchInputHandle
@ stdcall CloseWindow(long)
@ stdcall CloseWindowStation(long) NtUserCloseWindowStation
@ stdcall -version=0x601+ ConsoleControl(long ptr long)
@ stdcall CopyAcceleratorTableA(long ptr long)
@ stdcall CopyAcceleratorTableW(long ptr long) NtUserCopyAcceleratorTable
@ stdcall CopyIcon(long)
@ stdcall CopyImage(long long long long long)
@ stdcall CopyRect(ptr ptr)
@ stdcall CountClipboardFormats() NtUserCountClipboardFormats
@ stdcall CreateAcceleratorTableA(ptr long)
@ stdcall CreateAcceleratorTableW(ptr long) NtUserCreateAcceleratorTable
@ stdcall CreateCaret(long long long long) NtUserCreateCaret
@ stdcall CreateCursor(long long long long long ptr ptr)
@ stdcall CreateDesktopA(str str ptr long long ptr)
@ stdcall CreateDesktopW(wstr wstr ptr long long ptr)
@ stdcall CreateDialogIndirectParamA(long ptr long ptr long)
@ stdcall CreateDialogIndirectParamAorW(long ptr long ptr long long)
@ stdcall CreateDialogIndirectParamW(long ptr long ptr long)
@ stdcall CreateDialogParamA(long ptr long ptr long)
@ stdcall CreateDialogParamW(long ptr long ptr long)
@ stdcall CreateIcon(long long long long long ptr ptr)
@ stdcall CreateIconFromResource (ptr long long long)
@ stdcall CreateIconFromResourceEx(ptr long long long long long long)
@ stdcall CreateIconIndirect(ptr)
@ stdcall CreateMDIWindowA(ptr ptr long long long long long long long long)
@ stdcall CreateMDIWindowW(ptr ptr long long long long long long long long)
@ stdcall CreateMenu()
@ stdcall CreatePopupMenu()
@ stdcall CreateSystemThreads(long)
@ stdcall -version=0xA00+ CreateSyntheticPointerDevice(long long long)
@ stdcall CreateWindowExA(long str str long long long long long long long long ptr)
@ stdcall CreateWindowExW(long wstr wstr long long long long long long long long ptr)
@ stdcall -version=0xA00+ CreateWindowInBand(long wstr wstr long long long long long ptr ptr ptr ptr long)
@ stdcall -version=0xA00+ CreateWindowInBandEx(long wstr wstr long long long long long ptr ptr ptr ptr long long)
@ stdcall CreateWindowStationA(str long long ptr)
@ stdcall CreateWindowStationW(wstr long long ptr)
@ stdcall CsrBroadcastSystemMessageExW(long ptr long long long ptr)
@ stdcall CtxInitUser32()
# DbgWin32HeapFail
# DbgWin32HeapStat
@ stdcall DdeAbandonTransaction(long long long)
@ stdcall DdeAccessData(long ptr)
@ stdcall DdeAddData(long ptr long long)
@ stdcall DdeClientTransaction(ptr long long long long long long ptr)
@ stdcall DdeCmpStringHandles(long long)
@ stdcall DdeConnect(long long long ptr)
@ stdcall DdeConnectList(long long long long ptr)
@ stdcall DdeCreateDataHandle(long ptr long long long long long)
@ stdcall DdeCreateStringHandleA(long str long)
@ stdcall DdeCreateStringHandleW(long wstr long)
@ stdcall DdeDisconnect(long)
@ stdcall DdeDisconnectList(long)
@ stdcall DdeEnableCallback(long long long)
@ stdcall DdeFreeDataHandle(long)
@ stdcall DdeFreeStringHandle(long long)
@ stdcall DdeGetData(long ptr long long)
@ stdcall DdeGetLastError(long)
@ stdcall DdeGetQualityOfService(long long ptr) ; Direct call NtUserDdeGetQualityOfService
@ stdcall DdeImpersonateClient(long)
@ stdcall DdeInitializeA(ptr ptr long long)
@ stdcall DdeInitializeW(ptr ptr long long)
@ stdcall DdeKeepStringHandle(long long)
@ stdcall DdeNameService(long long long long)
@ stdcall DdePostAdvise(long long long)
@ stdcall DdeQueryConvInfo(long long ptr)
@ stdcall DdeQueryNextServer(long long)
@ stdcall DdeQueryStringA(long long ptr long long)
@ stdcall DdeQueryStringW(long long ptr long long)
@ stdcall DdeReconnect(long)
@ stdcall DdeSetQualityOfService(long ptr ptr) ; Direct call NtUserDdeSetQualityOfService
@ stdcall DdeSetUserHandle (long long long)
@ stdcall DdeUnaccessData(long)
@ stdcall DdeUninitialize(long)
@ stdcall DefDlgProcA(long long long long)
@ stdcall DefDlgProcW(long long long long)
@ stdcall DefFrameProcA(long long long long long)
@ stdcall DefFrameProcW(long long long long long)
@ stdcall DefMDIChildProcA(long long long long)
@ stdcall DefMDIChildProcW(long long long long)
@ stdcall DefRawInputProc(ptr long long)
@ stdcall DefWindowProcA(long long long long)
@ stdcall DefWindowProcW(long long long long)
@ stdcall DeferWindowPos(long long long long long long long long) ; Direct call NtUserDeferWindowPos
@ stdcall DeleteMenu(long long long) NtUserDeleteMenu
@ stdcall DeregisterShellHookWindow (long)
@ stdcall DestroyAcceleratorTable(long)
@ stdcall DestroyCaret()
@ stdcall DestroyCursor(long)
@ stdcall DestroyIcon(long)
@ stdcall DestroyMenu(long) NtUserDestroyMenu
@ stdcall DestroyReasons(ptr)
@ stdcall DestroyWindow(long) NtUserDestroyWindow
@ stdcall DeviceEventWorker(long long long long long)
@ stdcall DialogBoxIndirectParamA(long ptr long ptr long)
@ stdcall DialogBoxIndirectParamAorW(long ptr long ptr long long)
@ stdcall DialogBoxIndirectParamW(long ptr long ptr long)
@ stdcall DialogBoxParamA(long str long ptr long)
@ stdcall DialogBoxParamW(long wstr long ptr long)
@ stdcall DisableProcessWindowsGhosting()
@ stdcall DispatchMessageA(ptr)
@ stdcall DispatchMessageW(ptr)
@ stdcall -version=0x600+ DisplayConfigGetDeviceInfo(ptr)
@ stdcall -version=0x600+ DisplayConfigSetDeviceInfo(ptr)
@ stdcall DisplayExitWindowsWarnings(long)
@ stdcall DlgDirListA(long str long long long)
@ stdcall DlgDirListComboBoxA(long ptr long long long)
@ stdcall DlgDirListComboBoxW(long ptr long long long)
@ stdcall DlgDirListW(long wstr long long long)
@ stdcall DlgDirSelectComboBoxExA(long ptr long long)
@ stdcall DlgDirSelectComboBoxExW(long ptr long long)
@ stdcall DlgDirSelectExA(long ptr long long)
@ stdcall DlgDirSelectExW(long ptr long long)
@ stdcall DragDetect(long double) ; Direct call NtUserDragDetect
@ stdcall DragObject(long long long long long) NtUserDragObject
@ stdcall DrawAnimatedRects(long long ptr ptr) NtUserDrawAnimatedRects
@ stdcall DrawCaption(long long ptr long)
@ stdcall DrawCaptionTempA(long long ptr long long str long)
@ stdcall DrawCaptionTempW(long long ptr long long wstr long)
@ stdcall DrawEdge(long ptr long long)
@ stdcall DrawFocusRect(long ptr)
@ stdcall DrawFrame(long ptr long long)
@ stdcall DrawFrameControl(long ptr long long)
@ stdcall DrawIcon(long long long long)
@ stdcall DrawIconEx(long long long long long long long long long)
@ stdcall DrawMenuBar(long)
@ stdcall DrawMenuBarTemp(long long long long long) NtUserDrawMenuBarTemp
@ stdcall DrawStateA(long long ptr long long long long long long long)
@ stdcall DrawStateW(long long ptr long long long long long long long)
@ stdcall DrawTextA(long str long ptr long)
@ stdcall DrawTextExA(long str long ptr long ptr)
@ stdcall DrawTextExW(long wstr long ptr long ptr)
@ stdcall DrawTextW(long wstr long ptr long)
@ stdcall DwmKernelShutdown() NtUserDwmKernelShutdown
@ stdcall DwmKernelStartup() NtUserDwmKernelStartup
@ stdcall EditWndProc(long long long long) EditWndProcA
@ stdcall EmptyClipboard() NtUserEmptyClipboard
@ stdcall EnableMenuItem(long long long)
@ stdcall EnableScrollBar(long long long)
@ stdcall EnableWindow(long long)
@ stdcall EndDeferWindowPos(long)
@ stdcall EndDialog(long long)
@ stdcall EndMenu() NtUserEndMenu
@ stdcall EndPaint(long ptr) NtUserEndPaint
@ stdcall EndTask(ptr long long)
@ stdcall -version=0x602+ EnableMouseInPointer(long) NtUserEnableMouseInPointer
@ stdcall -version=0xA00+ EnableOneCoreTransformMode() NtEnableOneCoreTransformMode
@ stdcall EnterReaderModeHelper(ptr)
@ stdcall EnumChildWindows(long ptr long)
@ stdcall EnumClipboardFormats(long)
@ stdcall EnumDesktopWindows(long ptr ptr)
@ stdcall EnumDesktopsA(ptr ptr long)
@ stdcall EnumDesktopsW(ptr ptr long)
@ stdcall EnumDisplayDevicesA(ptr long ptr long)
@ stdcall EnumDisplayDevicesW(ptr long ptr long)
@ stdcall EnumDisplayMonitors(long ptr ptr long) ; Direct call NtUserEnumDisplayMonitors
@ stdcall EnumDisplaySettingsA(str long ptr)
@ stdcall EnumDisplaySettingsExA(str long ptr long)
@ stdcall EnumDisplaySettingsExW(wstr long ptr long)
@ stdcall EnumDisplaySettingsW(wstr long ptr )
@ stdcall EnumPropsA(long ptr)
@ stdcall EnumPropsExA(long ptr long)
@ stdcall EnumPropsExW(long ptr long)
@ stdcall EnumPropsW(long ptr)
@ stdcall EnumThreadWindows(long ptr long)
@ stdcall EnumWindowStationsA(ptr long)
@ stdcall EnumWindowStationsW(ptr long)
@ stdcall EnumWindows(ptr long)
@ stdcall EqualRect(ptr ptr)
@ stdcall -version=0x602+ EvaluateProximityToRect(ptr ptr ptr)
@ stdcall ExcludeUpdateRgn(long long) NtUserExcludeUpdateRgn
@ stdcall ExitWindowsEx(long long)
@ stdcall FillRect(long ptr long)
@ stdcall FindWindowA(str str)
@ stdcall FindWindowExA(long long str str)
@ stdcall FindWindowExW(long long wstr wstr)
@ stdcall FindWindowW(wstr wstr)
@ stdcall FlashWindow(long long)
@ stdcall FlashWindowEx(ptr) NtUserFlashWindowEx
@ stdcall FrameRect(long ptr long)
@ stdcall FreeDDElParam(long long)
@ stdcall GetActiveWindow()
@ stdcall GetAltTabInfo(long long ptr ptr long) GetAltTabInfoA
@ stdcall GetAltTabInfoA(long long ptr ptr long)
@ stdcall GetAltTabInfoW(long long ptr ptr long)
@ stdcall GetAncestor(ptr long) ; Direct call NtUserGetAncestor
@ stdcall GetAppCompatFlags(long)
@ stdcall GetAppCompatFlags2(long)
@ stdcall GetAsyncKeyState(long)
@ stdcall -version=0x602+ GetAutoRotationState(ptr) NtUserGetAutoRotationState
@ stdcall GetCapture()
@ stdcall GetCaretBlinkTime() NtUserGetCaretBlinkTime
@ stdcall GetCaretPos(ptr) NtUserGetCaretPos
@ stdcall GetClassInfoA(long str ptr)
@ stdcall GetClassInfoExA(long str ptr)
@ stdcall GetClassInfoExW(long wstr ptr)
@ stdcall GetClassInfoW(long wstr ptr)
@ stdcall GetClassLongA(long long)
@ stdcall -arch=x86_64,arm64 GetClassLongPtrA(ptr long)
@ stdcall -arch=x86_64,arm64 GetClassLongPtrW(ptr long)
@ stdcall GetClassLongW(long long)
@ stdcall GetClassNameA(long ptr long)
@ stdcall GetClassNameW(long ptr long)
@ stdcall GetClassWord(long long)
@ stdcall GetClientRect(long long)
@ stdcall GetClipCursor(ptr) NtUserGetClipCursor
@ stdcall -version=0xA00+ GetClipboardAccessToken(ptr long) NtUserGetClipboardAccessToken
@ stdcall GetClipboardData(long)
@ stdcall GetClipboardFormatNameA(long ptr long)
@ stdcall GetClipboardFormatNameW(long ptr long)
@ stdcall GetClipboardOwner() NtUserGetClipboardOwner
@ stdcall GetClipboardSequenceNumber() NtUserGetClipboardSequenceNumber
@ stdcall GetClipboardViewer() NtUserGetClipboardViewer
@ stdcall GetComboBoxInfo(long ptr) ; Direct call NtUserGetComboBoxInfo
@ stdcall GetCursor()
@ stdcall GetCursorFrameInfo(long long long long long)
@ stdcall GetCursorInfo(ptr) NtUserGetCursorInfo
@ stdcall GetCursorPos(ptr)
@ stdcall -version=0x602+ GetCurrentInputMessageSource(ptr) NtUserGetCurrentInputMessageSource
@ stdcall -version=0x600+ GetPhysicalCursorPos(ptr)
@ stdcall GetDC(long) NtUserGetDC
@ stdcall GetDCEx(long long long) NtUserGetDCEx
# GetDbgTagFlags
@ stdcall GetDesktopWindow()
@ stdcall GetDialogBaseUnits()
@ stdcall -version=0x602+ GetDisplayAutoRotationPreferences(ptr) NtUserGetDisplayAutoRotationPreferences
@ stdcall -version=0x600+ GetDisplayConfigBufferSizes(long ptr ptr)
@ stdcall GetDlgCtrlID(long)
@ stdcall GetDlgItem(long long)
@ stdcall GetDlgItemInt(long long ptr long)
@ stdcall GetDlgItemTextA(long long ptr long)
@ stdcall GetDlgItemTextW(long long ptr long)
@ stdcall GetDoubleClickTime() NtUserGetDoubleClickTime
@ stdcall -version=0x601+ GetDpiForMonitorInternal(ptr long ptr ptr)
@ stdcall -version=0xA00+ GetDpiForSystem()
@ stdcall -version=0xA00+ GetDpiForWindow(ptr)
@ stdcall GetFocus()
@ stdcall GetForegroundWindow() NtUserGetForegroundWindow
@ stdcall GetGUIThreadInfo(long ptr) NtUserGetGUIThreadInfo
@ stdcall -version=0x601+ GetGestureConfig(long long long ptr ptr long)
@ stdcall -version=0x601+ GetGestureExtraArgs(long long ptr)
@ stdcall -version=0x601+ GetGestureInfo(long ptr)
@ stdcall GetGuiResources(long long) NtUserGetGuiResources
@ stdcall GetIconInfo(long ptr)
@ stdcall -version=0x600+ GetIconInfoExA(ptr ptr)
@ stdcall -version=0x600+ GetIconInfoExW(ptr ptr)
@ stdcall GetInputDesktop()
@ stdcall GetInputState()
@ stdcall GetInternalWindowPos(long ptr ptr) NtUserGetInternalWindowPos
@ stdcall GetKBCodePage()
@ stdcall GetKeyNameTextA(long ptr long)
@ stdcall GetKeyNameTextW(long ptr long)
@ stdcall GetKeyState(long)
@ stdcall GetKeyboardLayout(long)
@ stdcall GetKeyboardLayoutList(long ptr) NtUserGetKeyboardLayoutList
@ stdcall GetKeyboardLayoutNameA(ptr)
@ stdcall GetKeyboardLayoutNameW(ptr)
@ stdcall GetKeyboardState(ptr) NtUserGetKeyboardState
@ stdcall GetKeyboardType(long)
@ stdcall GetLastActivePopup(long)
@ stdcall GetLastInputInfo(ptr)
@ stdcall GetLayeredWindowAttributes(long ptr ptr ptr) NtUserGetLayeredWindowAttributes
@ stdcall GetListBoxInfo(long) NtUserGetListBoxInfo
@ stdcall GetMenu(long)
@ stdcall GetMenuBarInfo(long long long ptr) NtUserGetMenuBarInfo
@ stdcall GetMenuCheckMarkDimensions()
@ stdcall GetMenuContextHelpId(long)
@ stdcall GetMenuDefaultItem(long long long)
@ stdcall GetMenuInfo(long ptr)
@ stdcall GetMenuItemCount(long)
@ stdcall GetMenuItemID(long long)
@ stdcall GetMenuItemInfoA(long long long ptr)
@ stdcall GetMenuItemInfoW(long long long ptr)
@ stdcall GetMenuItemRect(long long long ptr) NtUserGetMenuItemRect
@ stdcall GetMenuState(long long long)
@ stdcall GetMenuStringA(long long ptr long long)
@ stdcall GetMenuStringW(long long ptr long long)
@ stdcall GetMessageA(ptr long long long)
@ stdcall GetMessageExtraInfo()
@ stdcall GetMessagePos()
@ stdcall GetMessageTime()
@ stdcall GetMessageW(ptr long long long)
@ stdcall GetMonitorInfoA(long ptr)
@ stdcall GetMonitorInfoW(long ptr)
@ stdcall GetMouseMovePointsEx(long ptr ptr long long) NtUserGetMouseMovePointsEx
@ stdcall GetNextDlgGroupItem(long long long)
@ stdcall GetNextDlgTabItem(long long long)
@ stdcall GetOpenClipboardWindow() NtUserGetOpenClipboardWindow
@ stdcall GetParent(long)
@ stdcall -version=0x602+ GetPointerCursorId(long ptr) NtUserGetPointerCursorId
@ stdcall -version=0x602+ GetPointerInfo(long ptr)
@ stdcall -version=0x602+ GetPointerFrameInfo(long ptr ptr)
@ stdcall -version=0x602+ GetPointerFrameInfoHistory(long ptr ptr ptr)
@ stdcall -version=0x602+ GetPointerInfoHistory(long ptr ptr)
@ stdcall -version=0x602+ GetPointerTouchInfo(long ptr)
@ stdcall -version=0x602+ GetPointerTouchInfoHistory(long ptr ptr)
@ stdcall -version=0x601+ GetPointerDevices(ptr ptr) NtUserGetPointerDevices
@ stdcall -version=0x602+ GetPointerType(long ptr) NtUserGetPointerType
@ stdcall GetPriorityClipboardFormat(ptr long) NtUserGetPriorityClipboardFormat
@ stdcall GetProcessDefaultLayout(ptr)
@ stdcall -version=0xA00+ GetProcessDpiAwarenessInternal(long ptr)
@ stdcall GetProcessWindowStation() NtUserGetProcessWindowStation
@ stdcall GetProgmanWindow ()
@ stdcall GetPropA(long str)
@ stdcall GetPropW(long wstr)
@ stdcall GetQueueStatus(long)
@ stdcall GetRawInputBuffer(ptr ptr long)
@ stdcall GetRawInputData(ptr long ptr ptr long) NtUserGetRawInputData
@ stdcall GetRawInputDeviceInfoA(ptr long ptr ptr)
@ stdcall GetRawInputDeviceInfoW(ptr long ptr ptr) NtUserGetRawInputDeviceInfo
@ stdcall GetRawInputDeviceList(ptr ptr long) NtUserGetRawInputDeviceList
@ stdcall GetReasonTitleFromReasonCode(long long long)
@ stdcall GetRegisteredRawInputDevices(ptr ptr long) NtUserGetRegisteredRawInputDevices
# GetRipFlags
@ stdcall GetScrollBarInfo(long long ptr) ; NtUserGetScrollBarInfo
@ stdcall GetScrollInfo(long long ptr)
@ stdcall GetScrollPos(long long)
@ stdcall GetScrollRange(long long ptr ptr)
@ stdcall GetShellWindow()
@ stdcall GetSubMenu(long long)
@ stdcall GetSysColor(long)
@ stdcall GetSysColorBrush(long)
@ stdcall GetSystemMenu(long long) ; NtUserGetSystemMenu
@ stdcall GetSystemMetrics(long)
@ stdcall GetTabbedTextExtentA(long str long long ptr)
@ stdcall GetTabbedTextExtentW(long wstr long long ptr)
@ stdcall GetTaskmanWindow ()
@ stdcall GetThreadDesktop(long)
@ stdcall GetTitleBarInfo(long ptr) NtUserGetTitleBarInfo
@ stdcall GetTopWindow(long)
@ stdcall -version=0x601+ GetTouchInputInfo(long long ptr long)
@ stdcall GetUpdateRect(long ptr long)
@ stdcall GetUpdateRgn(long long long)
@ stdcall -version=0x600+ GetUpdatedClipboardFormats(ptr long ptr) NtUserGetUpdatedClipboardFormats
@ stdcall GetUserObjectInformationA(long long ptr long ptr)
@ stdcall GetUserObjectInformationW(long long ptr long ptr) NtUserGetObjectInformation
@ stdcall GetUserObjectSecurity (long ptr ptr long ptr)
@ stdcall GetWinStationInfo(ptr)
@ stdcall GetWindow(long long)
@ stdcall -version=0xA00+ GetWindowBand(ptr ptr) NtUserGetWindowBand
@ stdcall -version=0x601+ GetWindowCompositionAttribute(ptr ptr) NtUserGetWindowCompositionAttribute
@ stdcall -version=0x601+ GetWindowCompositionInfo(ptr ptr) NtUserGetWindowCompositionInfo
@ stdcall GetWindowContextHelpId(long)
@ stdcall GetWindowDC(long) NtUserGetWindowDC
@ stdcall -version=0x601+ GetWindowDisplayAffinity(long ptr)
@ stdcall -version=0x602+ GetWindowFeedbackSetting(ptr long long ptr ptr) NtUserGetWindowFeedbackSetting
@ stdcall GetWindowInfo(long ptr)
@ stdcall GetWindowLongA(long long)
@ stdcall -arch=x86_64,arm64 GetWindowLongPtrA(ptr long)
@ stdcall -arch=x86_64,arm64 GetWindowLongPtrW(ptr long)
@ stdcall GetWindowLongW(long long)
@ stdcall -version=0x601+ GetWindowMinimizeRect(ptr ptr) NtUserGetWindowMinimizeRect
@ stdcall GetWindowModuleFileName(long ptr long) GetWindowModuleFileNameA
@ stdcall GetWindowModuleFileNameA(long ptr long)
@ stdcall GetWindowModuleFileNameW(long ptr long)
@ stdcall GetWindowPlacement(long ptr) NtUserGetWindowPlacement
@ stdcall GetWindowRect(long ptr)
@ stdcall GetWindowRgn(long long)
@ stdcall GetWindowRgnBox(long ptr)
@ stdcall GetWindowTextA(long ptr long)
@ stdcall GetWindowTextLengthA(long)
@ stdcall GetWindowTextLengthW(long)
@ stdcall GetWindowTextW(long ptr long)
@ stdcall GetWindowThreadProcessId(long ptr)
@ stdcall GetWindowWord(long long)
@ stdcall -version=0x600+ GhostWindowFromHungWindow(ptr) NtUserGhostWindowFromHungWindow
@ stdcall GrayStringA(long long ptr long long long long long long)
@ stdcall GrayStringW(long long ptr long long long long long long)
@ stdcall HideCaret(long) NtUserHideCaret
@ stdcall HiliteMenuItem(long long long long) NtUserHiliteMenuItem
@ stdcall -version=0x600+ HungWindowFromGhostWindow(ptr) NtUserHungWindowFromGhostWindow
@ stdcall IMPGetIMEA(long ptr)
@ stdcall IMPGetIMEW(long ptr)
@ stdcall IMPQueryIMEA(ptr)
@ stdcall IMPQueryIMEW(ptr)
@ stdcall IMPSetIMEA(long ptr)
@ stdcall IMPSetIMEW(long ptr)
@ stdcall ImpersonateDdeClientWindow(long long) ; Direct call NtUserImpersonateDdeClientWindow
@ stdcall InSendMessage()
@ stdcall InSendMessageEx(ptr)
@ stdcall InflateRect(ptr long long)
@ stdcall InitializeLpkHooks(ptr)
@ stdcall InitializeWin32EntryTable(ptr)
@ stdcall InsertMenuA(long long long long ptr)
@ stdcall InsertMenuItemA(long long long ptr)
@ stdcall InsertMenuItemW(long long long ptr)
@ stdcall InsertMenuW(long long long long ptr)
@ stdcall -stub -version=0x600+ InternalGetWindowIcon(ptr long)
@ stdcall InternalGetWindowText(long long long)
@ stdcall IntersectRect(ptr ptr ptr)
@ stdcall InvalidateRect(long ptr long) NtUserInvalidateRect
@ stdcall InvalidateRgn(long long long) NtUserInvalidateRgn
@ stdcall InvertRect(long ptr)
@ stdcall IsCharAlphaA(long)
@ stdcall IsCharAlphaNumericA(long)
@ stdcall IsCharAlphaNumericW(long)
@ stdcall IsCharAlphaW(long)
@ stdcall IsCharLowerA(long)
@ stdcall IsCharLowerW(long)
@ stdcall IsCharUpperA(long)
@ stdcall IsCharUpperW(long)
@ stdcall IsChild(long long)
@ stdcall IsClipboardFormatAvailable(long) NtUserIsClipboardFormatAvailable
@ stdcall IsDialogMessage(long ptr) IsDialogMessageA
@ stdcall IsDialogMessageA(long ptr)
@ stdcall IsDialogMessageW(long ptr)
@ stdcall IsDlgButtonChecked(long long)
@ stdcall IsGUIThread(long)
@ stdcall IsHungAppWindow(long)
@ stdcall IsIconic(long)
@ stdcall -version=0x602+ IsImmersiveProcess(ptr)
@ stdcall IsMenu(long)
@ stdcall -version=0x602+ IsMouseInPointerEnabled() NtUserIsMouseInPointerEnabled
@ stdcall -version=0xA00+ IsOneCoreTransformMode() NtIsOneCoreTransformMode
@ stdcall -stub IsProcess16Bit()
@ stdcall -version=0x600+ IsProcessDPIAware()
@ stdcall IsRectEmpty(ptr)
@ stdcall IsSETEnabled()
@ stdcall IsServerSideWindow(long)
@ stdcall -version=0x602+ InitializeTouchInjection(long long) NtUserInitializeTouchInjection
@ stdcall -version=0x602+ InjectTouchInput(long ptr) NtUserInjectTouchInput
@ stdcall -version=0x601+ IsTouchWindow(long ptr) NtUserIsTouchWindow
@ stdcall -version=0xA00+ IsThreadDesktopComposited()
@ stdcall -version=0x601+ IsTopLevelWindow(ptr) NtUserIsTopLevelWindow
@ stdcall -version=0xA00+ IsValidDpiAwarenessContext(long)
@ stdcall IsWinEventHookInstalled(long)
@ stdcall IsWindow(long)
@ stdcall IsWindowEnabled(long)
@ stdcall IsWindowInDestroy(long)
@ stdcall -version=0x600+ IsWindowRedirectedForPrint(long)
@ stdcall -version=0xA00+ IsWindowArranged(long)
@ stdcall IsWindowUnicode(long)
@ stdcall IsWindowVisible(long)
@ stdcall -stub IsWow64Message()
@ stdcall IsZoomed(long)
@ stdcall KillSystemTimer(long long)
@ stdcall KillTimer(long long) NtUserKillTimer
@ stdcall LoadAcceleratorsA(long str)
@ stdcall LoadAcceleratorsW(long wstr)
@ stdcall LoadBitmapA(long str)
@ stdcall LoadBitmapW(long wstr)
@ stdcall LoadCursorA(long str)
@ stdcall LoadCursorFromFileA(str)
@ stdcall LoadCursorFromFileW(wstr)
@ stdcall LoadCursorW(long wstr)
@ stdcall LoadIconA(long str)
@ stdcall LoadIconW(long wstr)
@ stdcall LoadImageA(long str long long long long)
@ stdcall LoadImageW(long wstr long long long long)
@ stdcall LoadKeyboardLayoutA(str long)
@ stdcall LoadKeyboardLayoutEx(long ptr long)
@ stdcall LoadKeyboardLayoutW(wstr long)
@ stdcall LoadLocalFonts()
@ stdcall LoadMenuA(long str)
@ stdcall LoadMenuIndirectA(ptr)
@ stdcall LoadMenuIndirectW(ptr)
@ stdcall LoadMenuW(long wstr)
@ stdcall LoadRemoteFonts()
@ stdcall LoadStringA(long long ptr long)
@ stdcall LoadStringW(long long ptr long)
@ stdcall LockSetForegroundWindow (long)
@ stdcall LockWindowStation(long) NtUserLockWindowStation
@ stdcall LockWindowUpdate(long) NtUserLockWindowUpdate
@ stdcall LockWorkStation() NtUserLockWorkStation
@ stdcall -version=0x600+ LogicalToPhysicalPoint(long ptr)
@ stdcall -version=0x602+ LogicalToPhysicalPointForPerMonitorDPI(long ptr)
@ stdcall LookupIconIdFromDirectory(ptr long)
@ stdcall LookupIconIdFromDirectoryEx(ptr long long long long)
@ stdcall MBToWCSEx(long str long wstr long long)
@ stdcall MB_GetString(ptr)
@ stdcall MapDialogRect(long ptr)
@ stdcall -version=0xA00+ MapPointsByVisualIdentifier(ptr ptr long ptr ptr) NtUserMapPointsByVisualIdentifier
@ stdcall MapVirtualKeyA(long long)
@ stdcall MapVirtualKeyExA(long long long)
@ stdcall MapVirtualKeyExW(long long long)
@ stdcall MapVirtualKeyW(long long)
@ stdcall MapWindowPoints(long long ptr long)
@ stdcall MenuItemFromPoint(long long double) NtUserMenuItemFromPoint
@ stdcall MenuWindowProcA (long ptr long long long)
@ stdcall MenuWindowProcW (long ptr long long long)
@ stdcall MessageBeep(long)
@ stdcall MessageBoxA(long str str long)
@ stdcall MessageBoxExA(long str str long long)
@ stdcall MessageBoxExW(long wstr wstr long long)
@ stdcall MessageBoxIndirectA(ptr)
@ stdcall MessageBoxIndirectW(ptr)
@ stdcall MessageBoxTimeoutA(ptr str str long long long)
@ stdcall MessageBoxTimeoutW(ptr wstr wstr long long long)
@ stdcall MessageBoxW(long wstr wstr long)
@ stdcall ModifyMenuA(long long long long ptr)
@ stdcall ModifyMenuW(long long long long ptr)
@ stdcall MonitorFromPoint(double long)
@ stdcall MonitorFromRect(ptr long)
@ stdcall MonitorFromWindow(long long)
@ stdcall MoveWindow(long long long long long long) NtUserMoveWindow
@ stdcall MsgWaitForMultipleObjects(long ptr long long long)
@ stdcall MsgWaitForMultipleObjectsEx(long ptr long long long)
@ stdcall NotifyWinEvent(long long long long)
@ stdcall OemKeyScan(long)
@ stdcall OemToCharA(ptr ptr)
@ stdcall OemToCharBuffA(ptr ptr long)
@ stdcall OemToCharBuffW(ptr ptr long)
@ stdcall OemToCharW(ptr ptr)
@ stdcall OffsetRect(ptr long long)
@ stdcall OpenClipboard(long)
@ stdcall OpenDesktopA(str long long long)
@ stdcall OpenDesktopW(wstr long long long)
@ stdcall OpenIcon(long)
@ stdcall OpenInputDesktop(long long long) NtUserOpenInputDesktop
@ stdcall OpenWindowStationA(str long long)
@ stdcall OpenWindowStationW(wstr long long)
@ stdcall PackDDElParam(long long long)
@ stdcall -version=0x602+ PackTouchHitTestingProximityEvaluation(ptr ptr)
@ stdcall PaintDesktop(long) NtUserPaintDesktop
@ stdcall PaintMenuBar(long long long long long long) NtUserPaintMenuBar
@ stdcall PeekMessageA(ptr long long long long)
@ stdcall PeekMessageW(ptr long long long long)
@ stdcall PostMessageA(long long long long)
@ stdcall PostMessageW(long long long long)
@ stdcall PostQuitMessage(long)
@ stdcall PostThreadMessageA(long long long long)
@ stdcall PostThreadMessageW(long long long long)
@ stdcall PrintWindow(ptr ptr long) NtUserPrintWindow
@ stdcall PrivateExtractIconExA(str long ptr ptr long)
@ stdcall PrivateExtractIconExW(wstr long ptr ptr long)
@ stdcall PrivateExtractIconsA(str long long long ptr ptr long long)
@ stdcall PrivateExtractIconsW(wstr long long long ptr ptr long long)
# PrivateSetDbgTag
# PrivateSetRipFlags
@ stdcall PtInRect(ptr double)
@ stdcall -version=0x600+ QueryDisplayConfig(long ptr ptr ptr ptr ptr)
@ stdcall QuerySendMessage(ptr) NtUserQuerySendMessage
@ stdcall RealChildWindowFromPoint(long double) ; Direct call NtUserRealChildWindowFromPoint
@ stdcall RealGetWindowClass(long ptr long) RealGetWindowClassA
@ stdcall RealGetWindowClassA(long ptr long)
@ stdcall RealGetWindowClassW(long ptr long)
@ stdcall ReasonCodeNeedsBugID(long)
@ stdcall ReasonCodeNeedsComment(long)
@ stdcall RecordShutdownReason(long)
@ stdcall RedrawWindow(long ptr long long) NtUserRedrawWindow
@ stdcall RegisterClassA(ptr)
@ stdcall RegisterClassExA(ptr)
@ stdcall RegisterClassExW(ptr)
@ stdcall RegisterClassW(ptr)
@ stdcall -version=0xA00+ RegisterCloakedNotification(ptr long) NtUserRegisterCloakedNotification
@ stdcall RegisterClipboardFormatA(str)
@ stdcall RegisterClipboardFormatW(wstr)
@ stdcall RegisterDeviceNotificationA(long ptr long) RegisterDeviceNotificationW
@ stdcall RegisterDeviceNotificationW(long ptr long)
@ stdcall RegisterHotKey(long long long long) NtUserRegisterHotKey
@ stdcall RegisterLogonProcess(long long)
@ stdcall RegisterMessagePumpHook(ptr)
@ stdcall -version=0x602+ RegisterPointerDeviceNotifications(ptr long) NtUserRegisterPointerDeviceNotifications
@ stdcall -version=0x602+ RegisterPointerInputTarget(ptr long)
@ stdcall -version=0xA00+ RegisterPointerInputTargetEx(ptr long long)
@ stdcall -version=0x600+ RegisterPowerSettingNotification(long ptr long)
@ stdcall -version=0x602+ RegisterSuspendResumeNotification(ptr long)
@ stdcall -import RegisterRawInputDevices(ptr long long) NtUserRegisterRawInputDevices
@ stdcall RegisterServicesProcess(long)
@ stdcall RegisterShellHookWindow(long)
@ stdcall RegisterSystemThread(long long)
@ stdcall RegisterTasklist(long) NtUserRegisterTasklist
@ stdcall -version=0x602+ RegisterTouchHitTestingWindow(long long)
@ stdcall -version=0x601+ RegisterTouchWindow(long long)
@ stdcall RegisterSessionPort(ptr) NtUserRegisterSessionPort
@ stdcall RegisterUserApiHook(ptr)
@ stdcall RegisterWindowMessageA(str)
@ stdcall RegisterWindowMessageW(wstr)
@ stdcall ReleaseCapture()
@ stdcall ReleaseDC(long long)
@ stdcall -version=0x600+ RemoveClipboardFormatListener(long) NtUserRemoveClipboardFormatListener
@ stdcall RemoveMenu(long long long) NtUserRemoveMenu
@ stdcall RemovePropA(long str)
@ stdcall RemovePropW(long wstr)
@ stdcall ReplyMessage(long)
# ResolveDesktopForWOW
@ stdcall ReuseDDElParam(long long long long long)
@ stdcall ScreenToClient(long ptr)
@ stdcall ScrollChildren(long long long long)
@ stdcall ScrollDC(long long long ptr ptr long ptr)
@ stdcall ScrollWindow(long long long ptr ptr)
@ stdcall ScrollWindowEx(long long long ptr ptr long ptr long)
@ stdcall SendDlgItemMessageA(long long long long long)
@ stdcall SendDlgItemMessageW(long long long long long)
@ stdcall SendIMEMessageExA(long long)
@ stdcall SendIMEMessageExW(long long)
@ stdcall SendInput(long ptr long) NtUserSendInput
@ stdcall SendMessageA(long long long long)
@ stdcall SendMessageCallbackA(long long long long ptr long)
@ stdcall SendMessageCallbackW(long long long long ptr long)
@ stdcall SendMessageTimeoutA(long long long long long long ptr)
@ stdcall SendMessageTimeoutW(long long long long long long ptr)
@ stdcall SendMessageW(long long long long)
@ stdcall SendNotifyMessageA(long long long long)
@ stdcall SendNotifyMessageW(long long long long)
@ stdcall SetActiveWindow(long) NtUserSetActiveWindow
@ stdcall SetCapture(long) NtUserSetCapture
@ stdcall SetCaretBlinkTime(long)
@ stdcall SetCaretPos(long long)
@ stdcall SetClassLongA(long long long)
@ stdcall -arch=x86_64,arm64 SetClassLongPtrA(ptr long ptr)
@ stdcall -arch=x86_64,arm64 SetClassLongPtrW(ptr long ptr)
@ stdcall SetClassLongW(long long long)
@ stdcall SetClassWord(long long long) ; Direct call NtUserSetClassWord
@ stdcall SetClipboardData(long long)
@ stdcall SetClipboardViewer(long) NtUserSetClipboardViewer
@ stdcall SetConsoleReserveKeys(long long) NtUserSetConsoleReserveKeys
@ stdcall SetCursor(long) NtUserSetCursor
@ stdcall SetCursorContents(ptr ptr) NtUserSetCursorContents
@ stdcall SetCursorPos(long long)
# SetDbgTag
@ stdcall SetDebugErrorLevel(long)
@ stdcall SetDeskWallpaper(ptr)
@ stdcall -version=0x602+ SetDisplayAutoRotationPreferences(long) NtUserSetDisplayAutoRotationPreferences
@ stdcall -version=0x600+ SetDisplayConfig(long ptr long ptr long)
@ stdcall SetDlgItemInt(long long long long)
@ stdcall SetDlgItemTextA(long long str)
@ stdcall SetDlgItemTextW(long long wstr)
@ stdcall SetDoubleClickTime(long)
@ stdcall SetFocus(long) NtUserSetFocus
@ stdcall SetForegroundWindow(long)
@ stdcall -version=0x601+ SetGestureConfig(ptr long long ptr long)
@ stdcall SetInternalWindowPos(long long ptr ptr) NtUserSetInternalWindowPos
@ stdcall SetKeyboardState(ptr) NtUserSetKeyboardState
@ stdcall SetLastErrorEx(long long)
@ stdcall SetLayeredWindowAttributes(ptr long long long) NtUserSetLayeredWindowAttributes
@ stdcall SetLogonNotifyWindow(long) ; Direct call NtUserSetLogonNotifyWindow
@ stdcall SetMenu(long long)
@ stdcall SetMenuContextHelpId(long long) NtUserSetMenuContextHelpId
@ stdcall SetMenuDefaultItem(long long long) NtUserSetMenuDefaultItem
@ stdcall SetMenuInfo(long ptr)
@ stdcall SetMenuItemBitmaps(long long long long long)
@ stdcall SetMenuItemInfoA(long long long ptr)
@ stdcall SetMenuItemInfoW(long long long ptr)
@ stdcall SetMessageExtraInfo(long)
@ stdcall SetMessageQueue(long)
@ stdcall SetParent(long long) NtUserSetParent
@ stdcall -version=0x600+ SetProcessDPIAware()
@ stdcall SetProcessDefaultLayout(long)
@ stdcall -version=0xA00+ SetProcessDpiAwarenessContext(long)
@ stdcall -version=0xA00+ SetProcessDpiAwarenessInternal(long)
@ stdcall SetProcessWindowStation(long) NtUserSetProcessWindowStation
@ stdcall SetProgmanWindow (long)
@ stdcall SetPropA(long str long)
@ stdcall SetPropW(long wstr long)
@ stdcall SetRect(ptr long long long long)
@ stdcall SetRectEmpty(ptr)
# SetRipFlags
@ stdcall SetScrollInfo(long long ptr long) ; Direct call NtUserSetScrollInfo
@ stdcall SetScrollPos(long long long long)
@ stdcall SetScrollRange(long long long long long)
@ stdcall SetShellWindow(long)
@ stdcall SetShellWindowEx(long long) NtUserSetShellWindowEx
@ stdcall SetSysColors(long ptr ptr)
@ stdcall SetSysColorsTemp(ptr ptr long)
@ stdcall SetSystemCursor(long long)
@ stdcall SetSystemMenu(long long) ; NtUserSetSystemMenu
@ stdcall SetSystemTimer(long long long ptr) NtUserSetSystemTimer
@ stdcall SetTaskmanWindow (long)
@ stdcall SetThreadDesktop(long) NtUserSetThreadDesktop
@ stdcall SetTimer(long long long ptr) NtUserSetTimer
@ stdcall -version=0x602+ SetCoalescableTimer(ptr long long ptr long)
@ stdcall SetUserObjectInformationA(long long ptr long) NtUserSetObjectInformation
@ stdcall SetUserObjectInformationW(long long ptr long) NtUserSetObjectInformation
@ stdcall SetUserObjectSecurity(long ptr ptr)
@ stdcall SetWinEventHook(long long long ptr long long long)
@ stdcall -version=0x601+ SetWindowCompositionAttribute(ptr ptr) NtUserSetWindowCompositionAttribute
@ stdcall -version=0xA00+ SetWindowCompositionTransition(ptr long ptr ptr ptr ptr ptr) NtUserSetWindowCompositionTransition
@ stdcall -version=0xA00+ SetWindowBand(ptr ptr long) NtUserSetWindowBand
@ stdcall SetWindowContextHelpId(long long)
@ stdcall -version=0x601+ SetWindowDisplayAffinity(long long)
@ stdcall -version=0x602+ SetWindowFeedbackSetting(ptr long long long ptr) NtUserSetWindowFeedbackSetting
@ stdcall SetWindowLongA(long long long)
@ stdcall -arch=x86_64,arm64 SetWindowLongPtrA(ptr long ptr)
@ stdcall -arch=x86_64,arm64 SetWindowLongPtrW(ptr long ptr)
@ stdcall SetWindowLongW(long long long)
@ stdcall SetWindowPlacement(long ptr) NtUserSetWindowPlacement
@ stdcall SetWindowPos(long long long long long long long) NtUserSetWindowPos
@ stdcall SetWindowRgn(long long long)
@ stdcall SetWindowStationUser(long long long long)
@ stdcall SetWindowTextA(long str)
@ stdcall SetWindowTextW(long wstr)
@ stdcall SetWindowWord(long long long) ; Direct call NtUserSetWindowWord
@ stdcall SetWindowsHookA(long ptr)
@ stdcall SetWindowsHookExA(long long long long)
@ stdcall SetWindowsHookExW(long long long long)
@ stdcall SetWindowsHookW(long ptr)
@ stdcall ShowCaret(long) NtUserShowCaret
@ stdcall ShowCursor(long)
@ stdcall ShowOwnedPopups(long long)
@ stdcall ShowScrollBar(long long long) NtUserShowScrollBar
@ stdcall ShowStartGlass(long)
@ stdcall ShowWindow(long long) NtUserShowWindow
@ stdcall ShowWindowAsync(long long) NtUserShowWindowAsync
@ stdcall -version=0x600+ ShutdownBlockReasonCreate(long wstr)
@ stdcall -version=0x600+ ShutdownBlockReasonDestroy(long)
@ stdcall SoftModalMessageBox(ptr)
@ stdcall SubtractRect(ptr ptr ptr)
@ stdcall SwapMouseButton(long)
@ stdcall SwitchDesktop(long) NtUserSwitchDesktop
@ stdcall SwitchToThisWindow(long long)
@ stdcall SystemParametersInfoA(long long ptr long)
@ stdcall SystemParametersInfoW(long long ptr long)
@ stdcall TabbedTextOutA(long long long str long long ptr long)
@ stdcall TabbedTextOutW(long long long wstr long long ptr long)
@ stdcall TileChildWindows(long long)
@ stdcall TileWindows(long long ptr long ptr)
@ stdcall ToAscii(long long ptr ptr long)
@ stdcall ToAsciiEx(long long ptr ptr long long)
@ stdcall ToUnicode(long long ptr ptr long long)
@ stdcall ToUnicodeEx(long long ptr ptr long long long)
@ stdcall TrackMouseEvent(ptr) NtUserTrackMouseEvent
@ stdcall TrackPopupMenu(long long long long long long ptr)
@ stdcall TrackPopupMenuEx(long long long long long ptr) NtUserTrackPopupMenuEx
@ stdcall TranslateAccelerator(long long ptr) TranslateAcceleratorA
@ stdcall TranslateAcceleratorA(long long ptr)
@ stdcall TranslateAcceleratorW(long long ptr)
@ stdcall TranslateMDISysAccel(long ptr)
@ stdcall TranslateMessage(ptr)
@ stdcall TranslateMessageEx(ptr long)
@ stdcall UnhookWinEvent(long) NtUserUnhookWinEvent
@ stdcall UnhookWindowsHook(long ptr)
@ stdcall UnhookWindowsHookEx(long) NtUserUnhookWindowsHookEx
@ stdcall UnionRect(ptr ptr ptr)
@ stdcall UnloadKeyboardLayout(ptr)
@ stdcall UnlockWindowStation(long) NtUserUnlockWindowStation
@ stdcall UnpackDDElParam(long long ptr ptr)
@ stdcall UnregisterClassA(str long)
@ stdcall UnregisterClassW(wstr long)
@ stdcall UnregisterDeviceNotification(long)
@ stdcall UnregisterHotKey(long long) NtUserUnregisterHotKey
@ stdcall UnregisterMessagePumpHook()
@ stdcall -version=0x601+ UnregisterTouchWindow(ptr)
@ stdcall -version=0x602+ UnregisterPointerInputTarget(ptr long)
@ stdcall -version=0xA00+ UnregisterPointerInputTargetEx(ptr long)
@ stdcall -version=0x600+ UnregisterPowerSettingNotification(ptr)
@ stdcall -version=0x602+ UnregisterSuspendResumeNotification(ptr)
@ stdcall UnregisterSessionPort() NtUserUnregisterSessionPort
@ stdcall UnregisterUserApiHook() NtUserUnregisterUserApiHook
@ stdcall -version=0xA00+ UpdateDefaultDesktopThumbnail(ptr ptr ptr long long) NtUserUpdateDefaultDesktopThumbnail
@ stdcall UpdateLayeredWindow(long long ptr ptr long ptr long ptr long)
@ stdcall UpdateLayeredWindowIndirect(long ptr)
@ stdcall UpdatePerUserSystemParameters(long long)
@ stdcall UpdateWindow(long)
@ stdcall User32InitializeImmEntryTable(ptr)
@ stdcall UserClientDllInitialize(ptr long ptr) DllMain
@ stdcall UserHandleGrantAccess(ptr ptr long) NtUserUserHandleGrantAccess
@ stdcall UserLpkPSMTextOut(long long long wstr long long)
@ stdcall UserLpkTabbedTextOut(long long long long long long long long long long long long)
@ stdcall UserRealizePalette(long)
@ stdcall UserRegisterWowHandlers(ptr ptr)
# VRipOutput
# VTagOutput
@ stdcall ValidateRect(long ptr) NtUserValidateRect
@ stdcall ValidateRgn(long long)
@ stdcall VkKeyScanA(long)
@ stdcall VkKeyScanExA(long long)
@ stdcall VkKeyScanExW(long long)
@ stdcall VkKeyScanW(long)
@ stdcall WCSToMBEx(long wstr long str long long)
@ stdcall WINNLSEnableIME(long long)
@ stdcall WINNLSGetEnableStatus(long)
@ stdcall WINNLSGetIMEHotkey(long)
@ stdcall WaitForInputIdle(long long)
@ stdcall WaitMessage() NtUserWaitMessage
@ stdcall Win32PoolAllocationStats(long long long long long)
@ stdcall WinHelpA(long str long long)
@ stdcall WinHelpW(long wstr long long)
@ stdcall WindowFromDC(long)
@ stdcall WindowFromPoint(double)
@ stdcall -version=0x600+ WindowFromPhysicalPoint(double)
@ stdcall keybd_event(long long long long)
@ stdcall mouse_event(long long long long long)
@ varargs wsprintfA(ptr str)
@ varargs wsprintfW(ptr wstr)
@ stdcall wvsprintfA(ptr str ptr)
@ stdcall wvsprintfW(ptr wstr ptr)


; TODO, Handle Theses
@ stdcall -version=0x602+ GetPointerFrameTouchInfo(long ptr ptr)
@ stdcall -version=0xA00+ InjectSyntheticPointerInput(ptr ptr long) NtUserInjectPointerInput
@ stdcall -version=0x602+ EvaluateProximityToPolygon(long ptr ptr ptr)
@ stdcall -version=0x602+ GetPointerDevice(ptr ptr) NtUserGetPointerDevice
@ stdcall -version=0x602+ GetPointerPenInfo(long ptr)
@ stdcall -version=0x602+ GetPointerDeviceRects(ptr ptr ptr) NtUserGetPointerDeviceRects
@ stdcall -version=0x602+ GetPointerFrameTouchInfoHistory(long ptr ptr ptr)
@ stdcall -version=0x602+ GetPointerPenInfoHistory(long ptr ptr)
@ stdcall -version=0x602+ GetPointerInputTransform(long long ptr) NtUserGetPointerInputTransform
@ stdcall -version=0x602+ SkipPointerFrameMessages(long) NtUserDiscardPointerFrameMessages
@ stdcall -version=0x602+ GetPointerDeviceCursors(ptr ptr ptr) NtUserGetPointerDeviceCursors
@ stdcall -version=0x602+ GetPointerDeviceProperties(ptr ptr ptr) NtUserGetPointerDeviceProperties
@ stdcall -version=0x602+ GetPointerFramePenInfo(long ptr ptr)
@ stdcall -version=0x602+ GetPointerFramePenInfoHistory(long ptr ptr ptr)
@ stdcall -version=0xA00+ GetPointerFrameTimes(long long ptr) NtUserGetPointerFrameTimes
@ stdcall -version=0xA00+ GetPointerFrameArrivalTimes(long long ptr)
@ stdcall -version=0xA00+ GetRawPointerDeviceData(long long long ptr ptr) NtUserGetRawPointerDeviceData
@ stdcall -version=0xA00+ InjectPointerInput(ptr ptr long) NtUserInjectPointerInput
@ stdcall -version=0xA00+ DestroySyntheticPointerDevice(ptr) NtUserRemoveInjectionDevice
@ stdcall -version=0xA00+ GetPointerDeviceInputSpace(ptr ptr) NtUserGetPointerDeviceInputSpace
@ stdcall -version=0xA00+ GetPointerDeviceOrientation(ptr ptr) NtUserGetPointerDeviceOrientation
@ stdcall -version=0xA00+ InitializePointerDeviceInjection(long long ptr long ptr)
@ stdcall -version=0xA00+ InitializePointerDeviceInjectionEx(long long ptr long ptr ptr)
@ stdcall GetSystemMetricsForDpi(long long)
@ stdcall GetWindowDpiAwarenessContext(ptr)
@ stdcall GetDpiAwarenessContextForProcess(ptr)
@ stdcall GetWindowDpiHostingBehavior(ptr)
@ stdcall SetThreadDpiAwarenessContext(ptr)
@ stdcall SetThreadDpiHostingBehavior(long)
@ stdcall GetThreadDpiHostingBehavior()
@ stdcall AdjustWindowRectExForDpi(ptr long long long long)
@ stdcall AreDpiAwarenessContextsEqual(ptr ptr)
@ stdcall EnableNonClientDpiScaling(ptr)
@ stdcall GetAwarenessFromDpiAwarenessContext(ptr)
@ stdcall GetDpiFromDpiAwarenessContext(ptr)
@ stdcall GetSystemDpiForProcess(ptr)
@ stdcall GetThreadDpiAwarenessContext()
@ stdcall PhysicalToLogicalPoint(ptr ptr)
@ stdcall PhysicalToLogicalPointForPerMonitorDPI(ptr ptr)
@ stdcall SystemParametersInfoForDpi(long long ptr long long)
2508 stdcall -noname -version=0xA00+ NtUserPromotePointer(long long)
2509 stdcall -noname -version=0xA00+ NtUserAcquireIAMKey(ptr)
2510 stdcall -noname -version=0xA00+ NtUserEnableIAMAccess(int64 long)
2521 stdcall -version=0xA00+ GetProcessUIContextInformation(ptr ptr) NtUserGetProcessUIContextInformation
2538 stdcall -version=0xA00+ LayoutCompleted(ptr) NtUserLayoutCompleted
2539 stdcall -noname -version=0xA00+ NtUserHidePointerContactVisualization(long)
2541 stdcall -noname -version=0xA00+ NtUserGetQueueStatusReadonly(long)
2557 stub OrdinalUnknown
2560 stdcall -noname -version=0xA00+ GetHimetricScaleFactorFromPixelLocation(ptr int64 ptr ptr)
2561 stdcall -noname -version=0xA00+ EnableMouseInPointerForThread() NtUserEnableMouseInPointerForThread
2563 stdcall -noname -version=0xA00+ NtUserClearForeground()
2564 stdcall -noname -version=0xA00+ RegisterWindowArrangementCallout(ptr long)
2566 stdcall -noname -version=0xA00+ NtUserSetWindowArrangement(ptr ptr ptr long)
2567 stdcall -noname -version=0xA00+ EnableShellWindowManagementBehavior(long long)
2569 stdcall -noname -version=0xA00+ GetModernAppWindow(ptr)
2573 stdcall -noname -version=0xA00+ IsShellFrameWindow(ptr)
2574 stdcall -noname -version=0xA00+ IsShellManagedWindow(ptr)
2577 stdcall -noname -version=0xA00+ EnablePerMonitorDialogScaling()
2579 stdcall -noname -version=0xA00+ NtUserSetWindowShowState(ptr long long ptr)
2581 stdcall -noname -version=0xA00+ GetWindowTrackInfoAsync(ptr)
2582 stdcall -noname -version=0xA00+ ScheduleDispatchNotification(ptr) NtUserScheduleDispatchNotification
2584 stdcall -version=0xA00+ EnableModernAppWindowKeyboardIntercept(ptr long) NtUserEnableModernAppWindowKeyboardIntercept
2585 stdcall -noname -version=0xA00+ NtUserUpdateWindowTrackingInfo(ptr ptr ptr)
2588 stdcall -version=0xA00+ AcquireInteractiveControlBackgroundAccess(long long ptr) NtUserAcquireInteractiveControlBackgroundAccess
2589 stdcall -version=0xA00+ GetInteractiveControlInfo(long ptr) NtUserGetInteractiveControlInfo
2590 stdcall -version=0xA00+ GetInteractiveControlDeviceInfo(long ptr) NtUserGetInteractiveControlDeviceInfo
2591 stdcall -version=0xA00+ SendInteractiveControlHapticsReport(long long ptr) NtUserSendInteractiveControlHapticsReport
2592 stdcall -version=0xA00+ SetInteractiveControlFocus(long long ptr) NtUserSetInteractiveControlFocus
2593 stdcall -version=0xA00+ InteractiveControlQueryUsage(long long long long ptr) NtUserInteractiveControlQueryUsage
2594 stdcall -version=0xA00+ SetInteractiveCtrlRotationAngle(long long long long long) NtUserSetInteractiveCtrlRotationAngle
2595 stdcall -noname -version=0xA00+ NtUserSetProcessInteractionFlags(long long long)
2609 stdcall -version=0xA00+ GetInteractiveCtrlSupportedWaveforms(long ptr ptr) NtUserGetInteractiveCtrlSupportedWaveforms
2612 stdcall -noname -version=0xA00+ NtUserInitThreadCoreMessagingIocp(ptr)
2613 stdcall -noname -version=0xA00+ NtUserDrainThreadCoreMessagingCompletions()
2614 stdcall -version=0xA00+ GetResizeDCompositionSynchronizationObject(ptr ptr) NtUserGetResizeDCompositionSynchronizationObject
2615 stdcall -version=0xA00+ EnableResizeLayoutSynchronization(ptr long) NtUserEnableResizeLayoutSynchronization
2617 stdcall -version=0xA00+ IsResizeLayoutSynchronizationEnabled(ptr) NtUserIsResizeLayoutSynchronizationEnabled
2640 stdcall -noname -version=0xA00+ CreatePalmRejectionDelayZone(ptr ptr long ptr)
2645 stdcall -noname -version=0xA00+ DestroyPalmRejectionDelayZone(long)
2653 stdcall -noname -version=0xA00+ NtUserGetPointerProprietaryId(long ptr)
2656 stdcall -version=0xA00+ EnableMouseInPointerForWindow(ptr long) NtUserEnableMouseInPointerForWindow
2658 stdcall -version=0xA00+ SetDesktopVisualInputSink(ptr ptr) NtUserSetDesktopVisualInputSink
2669 stdcall -noname -version=0xA00+ NtUserInitThreadCoreMessagingIocp2(ptr ptr)
2670 stdcall -noname -version=0xA00+ NtUserDrainThreadCoreMessagingCompletions2(ptr)
2690 stdcall -version=0xA00+ CreateSyntheticPointerDevice2(ptr)
2691 stdcall -version=0xA00+ GetPointerTouchpadInfo(long ptr)
2692 stdcall -version=0xA00+ GetPointerTouchpadInfoHistory(long ptr ptr)
2693 stdcall -version=0xA00+ GetPointerFrameTouchpadInfo(long ptr ptr)
2694 stdcall -version=0xA00+ GetPointerFrameTouchpadInfoHistory(long ptr ptr ptr)
2702 stdcall -noname -version=0xA00+ EnablePerMonitorMenuScaling()
2704 stdcall -noname -version=0xA00+ NtUserEnableChildWindowDpiMessage(ptr long)
2705 stdcall -noname -version=0xA00+ NtUserIsChildWindowDpiMessageEnabled(ptr)
2707 stdcall -noname -version=0xA00+ GetWindowDPI(ptr)
2809 stdcall -version=0xA00+ GetLatestInputMessageData(ptr) NtUserGetLatestInputMessageData
2810 stdcall -version=0xA00+ GetPointerIdForPromotion() NtUserGetPointerIdForPromotion
2813 stdcall -version=0xA00+ GetKeyboardInputThreadId() NtUserGetKeyboardInputThreadId
