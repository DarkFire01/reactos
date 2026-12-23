/*
 * COPYRIGHT:        GPL, see COPYING in the top level directory
 * PROJECT:          ReactOS win32 kernel mode subsystem server
 * PURPOSE:          System parameters functions
 * FILE:             win32ss/user/ntuser/sysparams.c
 * PROGRAMER:        Timo Kreuzer (timo.kreuzer@reactos.org)
 */

// TODO:
// - Check all values that are in Winsta in ROS.
// - Does setting invalid fonts work?
// - Save appropriate text metrics.

#include <win32k.h>
DBG_DEFAULT_CHANNEL(UserSysparams);

SPIVALUES gspv;
BOOL gbSpiInitialized = FALSE;
BOOL g_PaintDesktopVersion = FALSE;
BOOL g_bWindowSnapEnabled = TRUE;

/*
 * The displays' resolution, and the one the user's metrics were last written at. A metric in the
 * registry is twips when negative, else pixels at that older resolution.
 */
static INT giSpiDpi = 96;
static INT giSpiAppliedDpi = 96;
#define REG2METRIC(reg) (reg > 0 ? EngMulDiv(reg, giSpiDpi, giSpiAppliedDpi) : ((-(reg) * giSpiDpi + 720) / 1440))
#define METRIC2REG(met) (-((((met) * 1440)- 0) / giSpiDpi))

#define REQ_INTERACTIVE_WINSTA(err) \
do { \
    if (GetW32ProcessInfo()->prpwinsta != InputWindowStation) \
    { \
        if (GetW32ProcessInfo()->prpwinsta == NULL) \
        { \
            ERR("NtUserSystemParametersInfo called without active window station, and it requires an interactive one\n"); \
        } \
        else \
        { \
            ERR("NtUserSystemParametersInfo requires interactive window station (current is '%wZ')\n", \
                &(OBJECT_HEADER_TO_NAME_INFO(OBJECT_TO_OBJECT_HEADER(GetW32ProcessInfo()->prpwinsta))->Name)); \
        } \
        EngSetLastError(err); \
        return 0; \
    } \
} while (0)

static const WCHAR* KEY_MOUSE = L"Control Panel\\Mouse";
static const WCHAR* VAL_MOUSE1 = L"MouseThreshold1";
static const WCHAR* VAL_MOUSE2 = L"MouseThreshold2";
static const WCHAR* VAL_MOUSE3 = L"MouseSpeed";
static const WCHAR* VAL_MOUSETRAILS = L"MouseTrails";
static const WCHAR* VAL_DBLCLKWIDTH = L"DoubleClickWidth";
static const WCHAR* VAL_DBLCLKHEIGHT = L"DoubleClickHeight";
static const WCHAR* VAL_DBLCLKTIME = L"DoubleClickSpeed";
static const WCHAR* VAL_SNAPDEFBTN = L"SnapToDefaultButton";
static const WCHAR* VAL_SWAP = L"SwapMouseButtons";
static const WCHAR* VAL_HOVERTIME = L"MouseHoverTime";
static const WCHAR* VAL_HOVERWIDTH = L"MouseHoverWidth";
static const WCHAR* VAL_HOVERHEIGHT = L"MouseHoverHeight";
static const WCHAR* VAL_SENSITIVITY = L"MouseSensitivity";

static const WCHAR* KEY_DESKTOP = L"Control Panel\\Desktop";
static const WCHAR* VAL_SCRTO = L"ScreenSaveTimeOut";
static const WCHAR* VAL_SCRNSV = L"SCRNSAVE.EXE";
static const WCHAR* VAL_SCRACT = L"ScreenSaveActive";
static const WCHAR* VAL_GRID = L"GridGranularity";
static const WCHAR* VAL_DRAG = L"DragFullWindows";
static const WCHAR* VAL_DRAGHEIGHT = L"DragHeight";
static const WCHAR* VAL_DRAGWIDTH = L"DragWidth";
static const WCHAR* VAL_FONTSMOOTHING = L"FontSmoothing";
static const WCHAR* VAL_FONTSMOOTHINGTYPE = L"FontSmoothingType";
static const WCHAR* VAL_FONTSMOOTHINGCONTRAST = L"FontSmoothingGamma";
static const WCHAR* VAL_FONTSMOOTHINGORIENTATION = L"FontSmoothingOrientation";
static const WCHAR* VAL_SCRLLLINES = L"WheelScrollLines";
static const WCHAR* VAL_CLICKLOCKTIME = L"ClickLockTime";
static const WCHAR* VAL_PAINTDESKVER = L"PaintDesktopVersion";
static const WCHAR* VAL_CARETRATE = L"CursorBlinkRate";
static const WCHAR* VAL_CARETWIDTH = L"CaretWidth";
static const WCHAR* VAL_SCRLLCHARS = L"WheelScrollChars";
static const WCHAR* VAL_USERPREFMASK = L"UserPreferencesMask";
static const WCHAR* VAL_SNAP_ENABLED = L"WindowArrangementActive";
static const WCHAR* VAL_SNAP_DOCKMOVING = L"DockMoving";

static const WCHAR* KEY_MDALIGN = L"Software\\Microsoft\\Windows NT\\CurrentVersion\\Windows";
static const WCHAR* VAL_MDALIGN = L"MenuDropAlignment";

static const WCHAR* KEY_METRIC = L"Control Panel\\Desktop\\WindowMetrics";
static const WCHAR* VAL_BORDER = L"BorderWidth";
static const WCHAR* VAL_ICONSPC = L"IconSpacing";
static const WCHAR* VAL_ICONVSPC = L"IconVerticalspacing";
static const WCHAR* VAL_ITWRAP = L"IconTitleWrap";

static const WCHAR* KEY_SOUND = L"Control Panel\\Sound";
static const WCHAR* VAL_BEEP = L"Beep";

static const WCHAR* KEY_KBD = L"Control Panel\\Keyboard";
static const WCHAR* VAL_KBDSPD = L"KeyboardSpeed";
static const WCHAR* VAL_KBDDELAY = L"KeyboardDelay";

static const WCHAR* KEY_INPUT_METHOD = L"Control Panel\\Input Method";
// static const WCHAR* VAL_ENABLE_HEXNUMPAD = L"EnableHexNumpad";

static const WCHAR* KEY_ACCESSIBILITY = L"Control Panel\\Accessibility";
static const WCHAR* VAL_MESSAGEDURATION = L"MessageDuration";

static const WCHAR* KEY_SHOWSNDS = L"Control Panel\\Accessibility\\ShowSounds";
static const WCHAR* KEY_KDBPREF = L"Control Panel\\Accessibility\\Keyboard Preference";
static const WCHAR* KEY_SCRREAD = L"Control Panel\\Accessibility\\Blind Access";
static const WCHAR* VAL_ON = L"On";

static const WCHAR* KEY_MOUSEKEYS = L"Control Panel\\Accessibility\\MouseKeys";
static const WCHAR* VAL_MOUSEKEYS_FLAGS = L"Flags";
static const WCHAR* VAL_MOUSEKEYS_MAX = L"MaximumSpeed";
static const WCHAR* VAL_MOUSEKEYS_TIMETOMAX = L"TimeToMaximumSpeed";

/** Loading the settings ******************************************************/

static
INT
SpiLoadDWord(PCWSTR pwszKey, PCWSTR pwszValue, INT iValue)
{
    DWORD Result;
    if (!RegReadUserSetting(pwszKey, pwszValue, REG_DWORD, &Result, sizeof(Result)))
    {
        return iValue;
    }
    return Result;
}

static
INT
SpiLoadInt(PCWSTR pwszKey, PCWSTR pwszValue, INT iValue)
{
    WCHAR awcBuffer[12];
    ULONG cbSize;

    cbSize = sizeof(awcBuffer);
    if (!RegReadUserSetting(pwszKey, pwszValue, REG_SZ, awcBuffer, cbSize))
    {
        return iValue;
    }
    return _wtoi(awcBuffer);
}

static
DWORD
SpiLoadUserPrefMask(DWORD dValue)
{
    DWORD Result;
    if (!RegReadUserSetting(KEY_DESKTOP, VAL_USERPREFMASK, REG_BINARY, &Result, sizeof(Result)))
    {
        return dValue;
    }
    return Result;
}

static
DWORD
SpiLoadTimeOut(VOID)
{   // Must have the string!
    WCHAR szApplicationName[MAX_PATH];
    RtlZeroMemory(&szApplicationName, sizeof(szApplicationName));
    if (!RegReadUserSetting(KEY_DESKTOP, VAL_SCRNSV, REG_SZ, &szApplicationName, sizeof(szApplicationName)))
    {
        return 0;
    }
    if (szApplicationName[0] == 0) return 0;
    return SpiLoadInt(KEY_DESKTOP, VAL_SCRTO, 600);
}

static
INT
SpiLoadMouse(PCWSTR pwszValue, INT iValue)
{
    return SpiLoadInt(KEY_MOUSE, pwszValue, iValue);
}

static
INT
SpiLoadMetric(PCWSTR pwszValue, INT iValue)
{
    INT iRegVal;

    /* The default is in pixels at 96 DPI */
    iRegVal = SpiLoadInt(KEY_METRIC, pwszValue, -(iValue * 1440 / 96));
    TRACE("Loaded metric setting '%S', iValue=%d(reg:%d), ret=%d(reg:%d)\n",
           pwszValue, iValue, METRIC2REG(iValue), REG2METRIC(iRegVal), iRegVal);
    return REG2METRIC(iRegVal);
}

static
VOID
SpiLoadFont(PLOGFONTW plfOut, LPWSTR pwszValueName, PLOGFONTW plfDefault)
{
    BOOL bResult;

    bResult = RegReadUserSetting(KEY_METRIC,
                                 pwszValueName,
                                 REG_BINARY,
                                 plfOut,
                                 sizeof(LOGFONTW));
    if (bResult)
    {
        plfOut->lfHeight = EngMulDiv(plfOut->lfHeight, giSpiDpi, giSpiAppliedDpi);
    }
    else
    {
        *plfOut = *plfDefault;
        plfOut->lfHeight = EngMulDiv(plfOut->lfHeight, giSpiDpi, 96);
    }
}

static
VOID
SpiFixupValues(VOID)
{
    /* Fixup values */
    gspv.ncm.iCaptionWidth = max(gspv.ncm.iCaptionWidth, 8);
    gspv.ncm.iBorderWidth = max(gspv.ncm.iBorderWidth, 1);
    gspv.ncm.iScrollWidth = max(gspv.ncm.iScrollWidth, 8);
    gspv.ncm.iScrollHeight = max(gspv.ncm.iScrollHeight, 8);
//    gspv.ncm.iMenuHeight = max(gspv.ncm.iMenuHeight, gspv.tmMenuFont.tmHeight);
//    gspv.ncm.iMenuHeight = max(gspv.ncm.iMenuHeight,
//                               2 + gspv.tmMenuFont.tmHeight +
//                               gspv.tmMenuFont.tmExternalLeading);
    if (gspv.iDblClickTime == 0) gspv.iDblClickTime = 500;

    // FIXME: Hack!!!
    gspv.tmMenuFont.tmHeight = EngMulDiv(11, giSpiDpi, 96);
    gspv.tmMenuFont.tmExternalLeading = 2;

    gspv.tmCaptionFont.tmHeight = EngMulDiv(11, giSpiDpi, 96);
    gspv.tmCaptionFont.tmExternalLeading = 2;

}

static
VOID
SpiResetPointerDeviceSettings(VOID);

static
VOID
SpiInitTouchInputStatus(VOID);

static
VOID
SpiUpdatePerUserSystemParameters(VOID)
{
    static LOGFONTW lf1 = {-11, 0, 0, 0, FW_NORMAL, FALSE, FALSE,
                           FALSE, ANSI_CHARSET, 0, 0, DEFAULT_QUALITY,
                           VARIABLE_PITCH | FF_SWISS, L"MS Sans Serif"};
    static LOGFONTW lf2 = {-11, 0, 0, 0, FW_BOLD, FALSE, FALSE,
                           FALSE, ANSI_CHARSET, 0, 0, DEFAULT_QUALITY,
                           VARIABLE_PITCH | FF_SWISS, L"MS Sans Serif"};

    TRACE("Enter SpiUpdatePerUserSystemParameters\n");

    /* Clear the structure */
    RtlZeroMemory(&gspv, sizeof(gspv));

    /* A user's own resolution replaces the machine's from their logon on, as it does on Windows */
    giSpiDpi = (INT)SpiLoadDWord(KEY_DESKTOP, L"LogPixels", PDEVOBJ_usGetDisplayDpi());
    if (giSpiDpi != PDEVOBJ_usGetDisplayDpi())
    {
        PDEVOBJ_vSetDisplayDpi((USHORT)giSpiDpi);
        IntUpdateStockFontsForDpi();
    }
    giSpiDpi = PDEVOBJ_usGetDisplayDpi();
    if (gpsi)
        gpsi->dmLogPixels = (USHORT)giSpiDpi;
    giSpiAppliedDpi = (INT)SpiLoadDWord(KEY_METRIC, L"AppliedDPI", 96);
    if (giSpiAppliedDpi < 72 || giSpiAppliedDpi > 480)
        giSpiAppliedDpi = 96;

    /* From 144 DPI on the DWM stretches unaware applications, unless the user asked for XP style scaling */
    UserSetDpiVirtualizationPolicy(SpiLoadDWord(L"Software\\Microsoft\\Windows\\DWM", L"UseDpiScaling",
                                                giSpiDpi >= 144) != 0);

    /* Load mouse settings */
    gspv.caiMouse.FirstThreshold = SpiLoadMouse(VAL_MOUSE1, 6);
    gspv.caiMouse.SecondThreshold = SpiLoadMouse(VAL_MOUSE2, 10);
    gspv.caiMouse.Acceleration = SpiLoadMouse(VAL_MOUSE3, 1);
    gspv.iMouseSpeed = SpiLoadMouse(VAL_SENSITIVITY, 10);
    gspv.bMouseBtnSwap = SpiLoadMouse(VAL_SWAP, 0);
    gspv.bSnapToDefBtn = SpiLoadMouse(VAL_SNAPDEFBTN, 0);
    gspv.iMouseTrails = SpiLoadMouse(VAL_MOUSETRAILS, 0);
    gspv.iDblClickTime = SpiLoadMouse(VAL_DBLCLKTIME, 500);
    gspv.iDblClickWidth = SpiLoadMouse(VAL_DBLCLKWIDTH, 4);
    gspv.iDblClickHeight = SpiLoadMouse(VAL_DBLCLKHEIGHT, 4);
    gspv.iMouseHoverTime = SpiLoadMouse(VAL_HOVERTIME, 400);
    gspv.iMouseHoverWidth = SpiLoadMouse(VAL_HOVERWIDTH, 4);
    gspv.iMouseHoverHeight = SpiLoadMouse(VAL_HOVERHEIGHT, 4);

    /* Load keyboard settings */
    gspv.dwKbdSpeed = SpiLoadInt(KEY_KBD, VAL_KBDSPD, 31);
    gspv.iKbdDelay = SpiLoadInt(KEY_KBD, VAL_KBDDELAY, 1);

    /* Load NONCLIENTMETRICS */
    gspv.ncm.cbSize = sizeof(NONCLIENTMETRICSW);
    gspv.ncm.iBorderWidth = SpiLoadMetric(VAL_BORDER, 1);
    gspv.ncm.iScrollWidth = SpiLoadMetric(L"ScrollWidth", 16);
    gspv.ncm.iScrollHeight = SpiLoadMetric(L"ScrollHeight", 16);
    gspv.ncm.iCaptionWidth = SpiLoadMetric(L"CaptionWidth", 19);
    gspv.ncm.iCaptionHeight = SpiLoadMetric(L"CaptionHeight", 19);
    gspv.ncm.iSmCaptionWidth = SpiLoadMetric(L"SmCaptionWidth", 12);
    gspv.ncm.iSmCaptionHeight = SpiLoadMetric(L"SmCaptionHeight", 15);
    gspv.ncm.iMenuWidth = SpiLoadMetric(L"MenuWidth", 18);
    gspv.ncm.iMenuHeight = SpiLoadMetric(L"MenuHeight", 18);
#if (WINVER >= 0x0600)
    gspv.ncm.iPaddedBorderWidth = SpiLoadMetric(L"PaddedBorderWidth", 18);
#endif
    SpiLoadFont(&gspv.ncm.lfCaptionFont, L"CaptionFont", &lf2);
    SpiLoadFont(&gspv.ncm.lfSmCaptionFont, L"SmCaptionFont", &lf1);
    SpiLoadFont(&gspv.ncm.lfMenuFont, L"MenuFont", &lf1);
    SpiLoadFont(&gspv.ncm.lfStatusFont, L"StatusFont", &lf1);
    SpiLoadFont(&gspv.ncm.lfMessageFont, L"MessageFont", &lf1);

    /* Load MINIMIZEDMETRICS */
    gspv.mm.cbSize = sizeof(MINIMIZEDMETRICS);
    gspv.mm.iWidth = SpiLoadMetric(L"MinWidth", 160);
    gspv.mm.iHorzGap = SpiLoadMetric(L"MinHorzGap", 160);
    gspv.mm.iVertGap = SpiLoadMetric(L"MinVertGap", 24);
    gspv.mm.iArrange = SpiLoadInt(KEY_METRIC, L"MinArrange", ARW_HIDE);

    /* Load ICONMETRICS */
    gspv.im.cbSize = sizeof(ICONMETRICSW);
    gspv.im.iHorzSpacing = SpiLoadMetric(VAL_ICONSPC, 64);
    gspv.im.iVertSpacing = SpiLoadMetric(VAL_ICONVSPC, 64);
    gspv.im.iTitleWrap = SpiLoadMetric(VAL_ITWRAP, 1);
    SpiLoadFont(&gspv.im.lfFont, L"IconFont", &lf1);

    /* Load desktop settings */
    gspv.bDragFullWindows = SpiLoadInt(KEY_DESKTOP, VAL_DRAG, 0);
    gspv.iWheelScrollLines = SpiLoadInt(KEY_DESKTOP, VAL_SCRLLLINES, 3);
    gspv.dwMouseClickLockTime = SpiLoadDWord(KEY_DESKTOP, VAL_CLICKLOCKTIME, 1200);
    if (gpsi)
        gpsi->dtCaretBlink = SpiLoadInt(KEY_DESKTOP, VAL_CARETRATE, 530);
    gspv.dwCaretWidth = SpiLoadDWord(KEY_DESKTOP, VAL_CARETWIDTH, 1);
    gspv.dwUserPrefMask = SpiLoadUserPrefMask(UPM_DEFAULT);
    gspv.bMouseClickLock = (gspv.dwUserPrefMask & UPM_CLICKLOCK) != 0;
    gspv.bMouseCursorShadow = (gspv.dwUserPrefMask & UPM_CURSORSHADOW) != 0;
    gspv.bFontSmoothing = SpiLoadInt(KEY_DESKTOP, VAL_FONTSMOOTHING, 2) == 2;
    gspv.uiFontSmoothingType = SpiLoadDWord(KEY_DESKTOP, VAL_FONTSMOOTHINGTYPE, FE_FONTSMOOTHINGCLEARTYPE);
    gspv.uiFontSmoothingContrast = SpiLoadDWord(KEY_DESKTOP, VAL_FONTSMOOTHINGCONTRAST, 1400);
    gspv.uiFontSmoothingOrientation = SpiLoadDWord(KEY_DESKTOP, VAL_FONTSMOOTHINGORIENTATION, 1);
    gspv.ulMessageDuration = SpiLoadDWord(KEY_ACCESSIBILITY, VAL_MESSAGEDURATION, 5);
    SpiResetPointerDeviceSettings();
    gspv.uiWheelScrollChars = SpiLoadInt(KEY_DESKTOP, VAL_SCRLLCHARS, 3);

    /* Some hardcoded values for now */

    gspv.tmCaptionFont.tmAveCharWidth = 6;
    gspv.bBeep = TRUE;
    gspv.uiFocusBorderWidth = 1;
    gspv.uiFocusBorderHeight = 1;
    gspv.bMenuDropAlign = 0;
    gspv.dwMenuShowDelay = SpiLoadInt(KEY_DESKTOP, L"MenuShowDelay", 400);
    gspv.dwForegroundFlashCount = 3;

    gspv.iScrSaverTimeout = SpiLoadTimeOut();
    gspv.bScrSaverActive = FALSE;
    gspv.bScrSaverRunning = FALSE;
#if(WINVER >= 0x0600)
    gspv.bScrSaverSecure = FALSE;
#endif

    gspv.bFastTaskSwitch = TRUE;
    gspv.bClientAreaAnimation = TRUE;

    gspv.accesstimeout.cbSize = sizeof(ACCESSTIMEOUT);
    gspv.filterkeys.cbSize = sizeof(FILTERKEYS);
    gspv.togglekeys.cbSize = sizeof(TOGGLEKEYS);
    gspv.mousekeys.cbSize = sizeof(MOUSEKEYS);
    gspv.mousekeys.dwFlags = SpiLoadInt(KEY_MOUSEKEYS, VAL_MOUSEKEYS_FLAGS, 62);
    gspv.mousekeys.iMaxSpeed = SpiLoadInt(KEY_MOUSEKEYS, VAL_MOUSEKEYS_MAX, 80);
    gspv.mousekeys.iTimeToMaxSpeed = SpiLoadInt(KEY_MOUSEKEYS, VAL_MOUSEKEYS_TIMETOMAX, 3000);
    gspv.mousekeys.iCtrlSpeed = 8; // FIXME
    gspv.stickykeys.cbSize = sizeof(STICKYKEYS);
    gspv.serialkeys.cbSize = sizeof(SERIALKEYS);
    gspv.soundsentry.cbSize = sizeof(SOUNDSENTRYW);
    gspv.highcontrast.cbSize = sizeof(HIGHCONTRASTW);
    gspv.animationinfo.cbSize = sizeof(ANIMATIONINFO);
    gspv.animationinfo.iMinAnimate = SpiLoadInt(KEY_METRIC, L"MinAnimate", TRUE);

    g_bWindowSnapEnabled = SpiLoadInt(KEY_DESKTOP, VAL_SNAP_ENABLED, TRUE);
    gspv.bDockMoving = SpiLoadInt(KEY_DESKTOP, VAL_SNAP_DOCKMOVING, TRUE);

    /* Make sure we don't use broken values */
    SpiFixupValues();

    /* Update SystemMetrics */
    InitMetrics();

    if (gbSpiInitialized && gpsi)
    {
        if (gspv.bKbdPref) gpsi->dwSRVIFlags |= SRVINFO_KBDPREF;
        if (SPITESTPREF(UPM_KEYBOARDCUES)) gpsi->PUSIFlags |= PUSIF_KEYBOARDCUES;
        if (SPITESTPREF(UPM_COMBOBOXANIMATION)) gpsi->PUSIFlags |= PUSIF_COMBOBOXANIMATION;
        if (SPITESTPREF(UPM_LISTBOXSMOOTHSCROLLING)) gpsi->PUSIFlags |= PUSIF_LISTBOXSMOOTHSCROLLING;
    }

    gbEnableHexNumpad = SpiLoadInt(KEY_INPUT_METHOD, L"EnableHexNumpad", FALSE);

    gdwLanguageToggleKey = UserGetLanguageToggle(L"Language Hotkey", 1);
    gdwLayoutToggleKey = UserGetLanguageToggle(L"Layout Hotkey", 2);
}

BOOL
InitSysParams(VOID)
{
    SpiUpdatePerUserSystemParameters();
    gbSpiInitialized = TRUE;
    return TRUE;
}


BOOL
APIENTRY
NtUserUpdatePerUserSystemParameters(
    DWORD dwReserved,
    BOOL bEnable)
{
    BOOL bResult;
    UINT OldDpi;

    TRACE("Enter NtUserUpdatePerUserSystemParameters\n");
    UserEnterExclusive();

    /* A logon or a new setting can change the displays' resolution under windows that already exist */
    OldDpi = PDEVOBJ_usGetDisplayDpi();
    SpiUpdatePerUserSystemParameters();
    SpiInitTouchInputStatus();
    MenuUpdateFonts();
    co_UserNotifyDpiChange(OldDpi, PDEVOBJ_usGetDisplayDpi());
    if(bEnable)
        g_PaintDesktopVersion = SpiLoadDWord(KEY_DESKTOP, VAL_PAINTDESKVER, 0);
    else
        g_PaintDesktopVersion = FALSE;
    bResult = TRUE;

    TRACE("Leave NtUserUpdatePerUserSystemParameters, returning %d\n", bResult);
    UserLeave();

    return bResult;
}


/** Storing the settings ******************************************************/

static
VOID
SpiStoreDWord(PCWSTR pwszKey, PCWSTR pwszValue, DWORD Value)
{
    RegWriteUserSetting(pwszKey,
                        pwszValue,
                        REG_DWORD,
                        &Value,
                        sizeof(Value));
}

static
VOID
SpiStoreSz(PCWSTR pwszKey, PCWSTR pwszValue, PCWSTR pwsz)
{
    RegWriteUserSetting(pwszKey,
                        pwszValue,
                        REG_SZ,
                        pwsz,
                        (wcslen(pwsz) + 1) * sizeof(WCHAR));
}

static
VOID
SpiStoreSzInt(PCWSTR pwszKey, PCWSTR pwszValue, INT iValue)
{
    WCHAR awcBuffer[15];

    _itow(iValue, awcBuffer, 10);
    RegWriteUserSetting(pwszKey,
                        pwszValue,
                        REG_SZ,
                        awcBuffer,
                        (wcslen(awcBuffer) + 1) * sizeof(WCHAR));
}

static
VOID
SpiStoreMetric(LPCWSTR pwszValue, INT iValue)
{
    SpiStoreSzInt(KEY_METRIC, pwszValue, METRIC2REG(iValue));
}

/* What an application the DWM stretches reads instead: the settings at 96 DPI */
static
BOOL
SpiIsCallerVirtualized(VOID)
{
    return UserIsThreadDpiVirtualized(PsGetCurrentThreadWin32Thread());
}

static
VOID
SpiVirtualizeFont(
    _Inout_ PLOGFONTW plf)
{
    plf->lfHeight = UserDpiToVirtual(plf->lfHeight);
}

static
VOID
SpiVirtualizeNonClientMetrics(
    _Inout_ PNONCLIENTMETRICSW pncm)
{
    pncm->iBorderWidth = UserDpiToVirtual(pncm->iBorderWidth);
    pncm->iScrollWidth = UserDpiToVirtual(pncm->iScrollWidth);
    pncm->iScrollHeight = UserDpiToVirtual(pncm->iScrollHeight);
    pncm->iCaptionWidth = UserDpiToVirtual(pncm->iCaptionWidth);
    pncm->iCaptionHeight = UserDpiToVirtual(pncm->iCaptionHeight);
    pncm->iSmCaptionWidth = UserDpiToVirtual(pncm->iSmCaptionWidth);
    pncm->iSmCaptionHeight = UserDpiToVirtual(pncm->iSmCaptionHeight);
    pncm->iMenuWidth = UserDpiToVirtual(pncm->iMenuWidth);
    pncm->iMenuHeight = UserDpiToVirtual(pncm->iMenuHeight);
#if (WINVER >= 0x0600)
    pncm->iPaddedBorderWidth = UserDpiToVirtual(pncm->iPaddedBorderWidth);
#endif
    SpiVirtualizeFont(&pncm->lfCaptionFont);
    SpiVirtualizeFont(&pncm->lfSmCaptionFont);
    SpiVirtualizeFont(&pncm->lfMenuFont);
    SpiVirtualizeFont(&pncm->lfStatusFont);
    SpiVirtualizeFont(&pncm->lfMessageFont);
}

/* Fonts stay at the resolution the user's other metrics were written at */
static
VOID
SpiStoreFont(PCWSTR pwszValue, LOGFONTW* plogfont)
{
    LOGFONTW lf = *plogfont;

    lf.lfHeight = EngMulDiv(lf.lfHeight, giSpiAppliedDpi, giSpiDpi);
    RegWriteUserSetting(KEY_METRIC,
                        pwszValue,
                        REG_BINARY,
                        &lf,
                        sizeof(LOGFONTW));
}


/** Get/Set value *************************************************************/

// FIXME: get rid of the flags and only use this from um. kernel can access data directly.
static
UINT_PTR
SpiMemCopy(PVOID pvDst, PVOID pvSrc, ULONG cbSize, BOOL bProtect)
{
    NTSTATUS Status = STATUS_SUCCESS;

    if (bProtect)
    {
        _SEH2_TRY
        {
            RtlCopyMemory(pvDst, pvSrc, cbSize);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }
    else
    {
        RtlCopyMemory(pvDst, pvSrc, cbSize);
    }

    if (!NT_SUCCESS(Status))
    {
        SetLastNtError(Status);
        ERR("SpiMemCopy failed, pvDst=%p, pvSrc=%p, bProtect=%d\n", pvDst, pvSrc, bProtect);
    }

    return NT_SUCCESS(Status);
}

/* Reading needs the attribute right on the process window station, interactive or not */
static inline
BOOL
SpiCanRead(VOID)
{
    PPROCESSINFO ppi = PsGetCurrentProcessWin32Process();

    if (gpidLogon != PsGetCurrentProcessId() &&
        !RtlAreAllAccessesGranted(ppi->amwinsta, WINSTA_READATTRIBUTES))
    {
        EngSetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }

    return TRUE;
}

static inline
UINT_PTR
SpiGet(PVOID pvParam, PVOID pvData, ULONG cbSize, FLONG fl)
{
    if (!SpiCanRead())
        return 0;
    return SpiMemCopy(pvParam, pvData, cbSize, fl & SPIF_PROTECT);
}

static inline
UINT_PTR
SpiSet(PVOID pvData, PVOID pvParam, ULONG cbSize, FLONG fl)
{
    REQ_INTERACTIVE_WINSTA(ERROR_REQUIRES_INTERACTIVE_WINDOWSTATION);
    return SpiMemCopy(pvData, pvParam, cbSize, fl & SPIF_PROTECT);
}

static inline
UINT_PTR
SpiGetEx(PVOID pvParam, PVOID pvData, ULONG cbSize, FLONG fl)
{
    ULONG cbBufSize;
    /* Get the cbSite member from UM memory */
    if (!SpiCanRead() || !SpiMemCopy(&cbBufSize, pvParam, sizeof(ULONG), fl & SPIF_PROTECT))
        return 0;
    /* Verify the correct size */
    if (cbBufSize != cbSize)
        return 0;
    return SpiGet(pvParam, pvData, cbSize, fl);
}

static inline
UINT_PTR
SpiGetInt(PVOID pvParam, PVOID piValue, FLONG fl)
{
    return SpiGet(pvParam, piValue, sizeof(INT), fl);
}

static inline
UINT_PTR
SpiSetYesNo(BOOL *pbData, BOOL bValue, PCWSTR pwszKey, PCWSTR pwszValue, FLONG fl)
{
    REQ_INTERACTIVE_WINSTA(ERROR_REQUIRES_INTERACTIVE_WINDOWSTATION);
    *pbData = bValue ? TRUE : FALSE;
    if (fl & SPIF_UPDATEINIFILE)
    {
        SpiStoreSz(pwszKey, pwszValue, bValue ? L"Yes" : L"No");
    }
    return (UINT_PTR)pwszKey;
}

static inline
UINT_PTR
SpiSetBool(BOOL *pbData, INT iValue, PCWSTR pwszKey, PCWSTR pwszValue, FLONG fl)
{
    REQ_INTERACTIVE_WINSTA(ERROR_REQUIRES_INTERACTIVE_WINDOWSTATION);
    *pbData = iValue ? TRUE : FALSE;
    if (fl & SPIF_UPDATEINIFILE)
    {
        SpiStoreSzInt(pwszKey, pwszValue, iValue);
    }
    return (UINT_PTR)pwszKey;
}

static inline
UINT_PTR
SpiSetDWord(PVOID pvData, INT iValue, PCWSTR pwszKey, PCWSTR pwszValue, FLONG fl)
{
    REQ_INTERACTIVE_WINSTA(ERROR_REQUIRES_INTERACTIVE_WINDOWSTATION);
    *(INT*)pvData = iValue;
    if (fl & SPIF_UPDATEINIFILE)
    {
        SpiStoreDWord(pwszKey, pwszValue, iValue);
    }
    return (UINT_PTR)pwszKey;
}

static inline
UINT_PTR
SpiSetInt(PVOID pvData, INT iValue, PCWSTR pwszKey, PCWSTR pwszValue, FLONG fl)
{
    REQ_INTERACTIVE_WINSTA(ERROR_REQUIRES_INTERACTIVE_WINDOWSTATION);
    *(INT*)pvData = iValue;
    if (fl & SPIF_UPDATEINIFILE)
    {
        SpiStoreSzInt(pwszKey, pwszValue, iValue);
    }
    return (UINT_PTR)pwszKey;
}

static inline
UINT_PTR
SpiSetMetric(PVOID pvData, INT iValue, PCWSTR pwszValue, FLONG fl)
{
    REQ_INTERACTIVE_WINSTA(ERROR_REQUIRES_INTERACTIVE_WINDOWSTATION);
    *(INT*)pvData = iValue;
    if (fl & SPIF_UPDATEINIFILE)
    {
        SpiStoreMetric(pwszValue, iValue);
    }
    return (UINT_PTR)KEY_METRIC;
}

static inline
UINT_PTR
SpiSetUserPref(DWORD dwMask, PVOID pvValue, FLONG fl)
{
    DWORD dwRegMask;
    BOOL bValue = PtrToUlong(pvValue);

    REQ_INTERACTIVE_WINSTA(ERROR_REQUIRES_INTERACTIVE_WINDOWSTATION);

    /* Set or clear bit according to bValue */
    gspv.dwUserPrefMask = bValue ? gspv.dwUserPrefMask | dwMask :
                                   gspv.dwUserPrefMask & ~dwMask;

    if (fl & SPIF_UPDATEINIFILE)
    {
        /* Read current value */
        if (!RegReadUserSetting(KEY_DESKTOP,
                                VAL_USERPREFMASK,
                                REG_BINARY,
                                &dwRegMask,
                                sizeof(DWORD)))
        {
            WARN("Failed to read UserPreferencesMask setting\n");
            dwRegMask = 0;
        }

        /* Set or clear bit according to bValue */
        dwRegMask = bValue ? (dwRegMask | dwMask) : (dwRegMask & ~dwMask);

        /* write back value */
        RegWriteUserSetting(KEY_DESKTOP,
                            VAL_USERPREFMASK,
                            REG_BINARY,
                            &dwRegMask,
                            sizeof(DWORD));
    }

    return (UINT_PTR)KEY_DESKTOP;
}

static inline
UINT_PTR
SpiGetUserPref(DWORD dwMask, PVOID pvParam, FLONG fl)
{
    INT iValue = gspv.dwUserPrefMask & dwMask ? 1 : 0;
    return SpiGetInt(pvParam, &iValue, fl);
}

HBITMAP
IntStretchWallpaper(
    _In_ PWND pwndDesktop,
    _In_ HBITMAP hBitmap);

static
UINT_PTR
SpiSetWallpaper(PVOID pvParam, FLONG fl)
{
    UNICODE_STRING ustr;
    WCHAR awc[MAX_PATH];
    BOOL bResult;
    HBITMAP hbmp, hOldBitmap;
    SURFACE *psurfBmp;
    ULONG ulTile, ulStyle;

    REQ_INTERACTIVE_WINSTA(ERROR_REQUIRES_INTERACTIVE_WINDOWSTATION);

    if (!pvParam)
    {
        /* FIXME: Reset Wallpaper to registry value */
        return (UINT_PTR)KEY_DESKTOP;
    }

    /* Capture UNICODE_STRING */
    bResult = SpiMemCopy(&ustr, pvParam, sizeof(ustr), fl & SPIF_PROTECT);
    if (!bResult)
    {
        return 0;
    }
    if (ustr.Length > MAX_PATH * sizeof(WCHAR))
    {
        return 0;
    }

    /* Copy the string buffer name */
    bResult = SpiMemCopy(gspv.awcWallpaper, ustr.Buffer, ustr.Length, fl & SPIF_PROTECT);
    if (!bResult)
    {
        return 0;
    }

    /* Update the UNICODE_STRING */
    gspv.ustrWallpaper.Buffer = gspv.awcWallpaper;
    gspv.ustrWallpaper.MaximumLength = MAX_PATH * sizeof(WCHAR);
    gspv.ustrWallpaper.Length = ustr.Length;
    gspv.awcWallpaper[ustr.Length / sizeof(WCHAR)] = 0;

    TRACE("SpiSetWallpaper, name=%S\n", gspv.awcWallpaper);

    /* Update registry */
    if (fl & SPIF_UPDATEINIFILE)
    {
        SpiStoreSz(KEY_DESKTOP, L"Wallpaper", gspv.awcWallpaper);
    }

    /* Got a filename? */
    if (gspv.awcWallpaper[0] != 0)
    {
        /* Convert file name to nt file name */
        ustr.Buffer = awc;
        ustr.MaximumLength = MAX_PATH * sizeof(WCHAR);
        ustr.Length = 0;
        if (!W32kDosPathNameToNtPathName(gspv.awcWallpaper, &ustr))
        {
            ERR("W32kDosPathNameToNtPathName failed\n");
            return 0;
        }

        /* Load the Bitmap */
        hbmp = UserLoadImage(ustr.Buffer);
        if (!hbmp)
        {
            ERR("UserLoadImage failed\n");
            return 0;
        }

        /* Try to get the size of the wallpaper */
        if (!(psurfBmp = SURFACE_ShareLockSurface(hbmp)))
        {
            GreDeleteObject(hbmp);
            return 0;
        }

        gspv.cxWallpaper = psurfBmp->SurfObj.sizlBitmap.cx;
        gspv.cyWallpaper = psurfBmp->SurfObj.sizlBitmap.cy;
        gspv.WallpaperMode = wmCenter;

        SURFACE_ShareUnlockSurface(psurfBmp);

        /* Change the bitmap's ownership */
        GreSetObjectOwner(hbmp, GDI_OBJ_HMGR_PUBLIC);

        /* Yes, Windows really loads the current setting from the registry. */
        ulTile = SpiLoadInt(KEY_DESKTOP, L"TileWallpaper", 0);
        ulStyle = SpiLoadInt(KEY_DESKTOP, L"WallpaperStyle", 0);
        TRACE("SpiSetWallpaper: ulTile=%lu, ulStyle=%lu\n", ulTile, ulStyle);

        /* Check the values we found in the registry */
        if (ulTile && !ulStyle)
        {
            gspv.WallpaperMode = wmTile;
        }
        else if (!ulTile && ulStyle)
        {
            if (ulStyle == 2)
            {
                gspv.WallpaperMode = wmStretch;
            }
            else if (ulStyle == 6)
            {
                gspv.WallpaperMode = wmFit;
            }
            else if (ulStyle == 10)
            {
                gspv.WallpaperMode = wmFill;
            }
        }
    }
    else
    {
        /* Remove wallpaper */
        gspv.cxWallpaper = 0;
        gspv.cyWallpaper = 0;
        hbmp = NULL;
    }

    /* Take care of the old wallpaper, if any */
    hOldBitmap = gspv.hbmWallpaper;
    if(hOldBitmap != NULL)
    {
        /* Delete the old wallpaper */
        GreSetObjectOwner(hOldBitmap, GDI_OBJ_HMGR_POWNED);
        GreDeleteObject(hOldBitmap);
    }

    /* Set the new wallpaper */
    if (gspv.WallpaperMode == wmStretch ||
        gspv.WallpaperMode == wmFit ||
        gspv.WallpaperMode == wmFill)
    {
        gspv.hbmWallpaper = IntStretchWallpaper(UserGetDesktopWindow(), hbmp);
    }
    else
    {
        gspv.hbmWallpaper = hbmp;
    }

    NtUserRedrawWindow(UserGetShellWindow(), NULL, NULL, RDW_INVALIDATE | RDW_ERASE);


    return (UINT_PTR)KEY_DESKTOP;
}

static BOOL
SpiNotifyNCMetricsChanged(VOID)
{
    PWND pwndDesktop, pwndCurrent;
    HWND *ahwnd;
    USER_REFERENCE_ENTRY Ref;
    int i;

    pwndDesktop = UserGetDesktopWindow();
    ASSERT(pwndDesktop);

    ahwnd = IntWinListChildren(pwndDesktop);
    if(!ahwnd)
        return FALSE;

    for (i = 0; ahwnd[i]; i++)
    {
        pwndCurrent = UserGetWindowObject(ahwnd[i]);
        if(!pwndCurrent)
            continue;

        UserRefObjectCo(pwndCurrent, &Ref);
        co_WinPosSetWindowPos(pwndCurrent, 0, pwndCurrent->rcWindow.left,pwndCurrent->rcWindow.top,
                                              pwndCurrent->rcWindow.right-pwndCurrent->rcWindow.left
                                              ,pwndCurrent->rcWindow.bottom - pwndCurrent->rcWindow.top,
                              SWP_FRAMECHANGED|SWP_NOACTIVATE|SWP_NOCOPYBITS|
                              SWP_NOMOVE|SWP_NOZORDER|SWP_NOREDRAW);
        UserDerefObjectCo(pwndCurrent);
    }

    ExFreePoolWithTag(ahwnd, USERTAG_WINDOWLIST);

    return TRUE;
}

/** Touch, pen and touchpad settings ******************************************/

/* A DWORD of the pointer device settings; dwCurrent is SPI_DEVSET_UNSET when the user never stored one */
typedef struct _SPI_DEVSET
{
    PCWSTR pwszName;
    DWORD dwDefault;
    DWORD dwCurrent;
} SPI_DEVSET, *PSPI_DEVSET;

#define SPI_DEVSET_UNSET                0xFFFFFFFF
#define SPI_DEVSET_TRUE                 0xFFFFFFFF

/* SPIP_GETTOUCHSETTINGS slots; the settings table skips the MultiTouch slot */
#define SPI_TOUCH_PANNINGDISABLED       0
#define SPI_TOUCH_TOUCHGATE             6
#define SPI_TOUCH_SETTINGS              16
#define SPI_TOUCH_SLOT_MULTITOUCH       4
#define SPI_TOUCH_SLOTS                 17

#define SPI_PEN_FLICKMODE               6
#define SPI_PEN_SETTINGS                10
#define SPI_PENMODE_SETTINGS            7

#define SPI_PREDICTION_LATENCY          0
#define SPI_PREDICTION_SAMPLETIME       1
#define SPI_PREDICTION_USEHWTIMESTAMP   2
#define SPI_PREDICTION_SETTINGS         3
#define SPI_PREDICTION_SLOTS            4
#define SPI_PREDICTION_TIME_MAX         60

/* Pen flick directions, counterclockwise from left */
#define SPI_FLICK_LEFT                  0
#define SPI_FLICK_RIGHT                 4
#define SPI_FLICK_DIRECTIONS            8
#define SPI_FLICK_GUID_CCH              125

/* SPIP_GETFLICKMAP layout: the action of every direction */
typedef struct _SPI_FLICK_MAP
{
    GUID aActions[SPI_FLICK_DIRECTIONS];
} SPI_FLICK_MAP, *PSPI_FLICK_MAP;

/* SPIP_GETCUSTOMFLICK layout; the caller names the action, the rest is read back */
typedef struct _SPI_CUSTOM_FLICK
{
    GUID Action;
    DWORD dwModifierKeys;
    DWORD dwKeyCode;
    DWORD cbFriendlyName;
    WCHAR awcFriendlyName[MAX_PATH];
} SPI_CUSTOM_FLICK, *PSPI_CUSTOM_FLICK;

C_ASSERT(sizeof(SPI_FLICK_MAP) == 128);
C_ASSERT(sizeof(SPI_CUSTOM_FLICK) == 548);

typedef struct _SPI_FLICK_ACTION
{
    PCWSTR pwszDirection;
    GUID guidAction;
} SPI_FLICK_ACTION;

/* PrecisionTouchPad registry values */
#define SPI_TPV_SENSITIVITY             0
#define SPI_TPV_CURSORSPEED             1
#define SPI_TPV_FEEDBACKINTENSITY       2
#define SPI_TPV_CLICKFORCE              3
#define SPI_TPV_FIRSTOPTION             4
#define SPI_TPV_ZONEWIDTH               14
#define SPI_TPV_ZONEHEIGHT              15
#define SPI_TPV_AUTOPAN                 16
#define SPI_TPV_BOOSTEDPAN              17
#define SPI_TPV_PANSENSITIVITY          18
#define SPI_TPV_ZOOMSENSITIVITY         19
#define SPI_TPV_SINGLEFINGERPAN         20
#define SPI_TPV_SETTINGS                21

/* Touchpad status bits */
#define SPI_TP_ST_PRESENT               0x01
#define SPI_TP_ST_LEGACY                0x02
#define SPI_TP_ST_MOUSE                 0x04
#define SPI_TP_ST_ENABLED               0x08
#define SPI_TP_ST_ACTIVE                0x10
#define SPI_TP_ST_FEEDBACK              0x20
#define SPI_TP_ST_CLICKFORCE            0x40

/* Touchpad user option bits, in PrecisionTouchPad value order */
#define SPI_TP_OPT_ALLOWWITHMOUSE       0x001
#define SPI_TP_OPT_FEEDBACK             0x002
#define SPI_TP_OPT_TAP                  0x004
#define SPI_TP_OPT_TAPANDDRAG           0x008
#define SPI_TP_OPT_TWOFINGERTAP         0x010
#define SPI_TP_OPT_RIGHTCLICKZONE       0x020
#define SPI_TP_OPT_MOUSEACCEL           0x040
#define SPI_TP_OPT_PAN                  0x080
#define SPI_TP_OPT_ZOOM                 0x100
#define SPI_TP_OPT_SCROLLREVERSED       0x200
#define SPI_TP_OPT_COUNT                10
#define SPI_TP_OPT_MASK                 0x3FF
#define SPI_TP_OPT_SETBYREGISTRY        (SPI_TP_OPT_MOUSEACCEL | SPI_TP_OPT_SCROLLREVERSED)
#define SPI_TP_OPT_DEFAULT              (SPI_TP_OPT_MASK & ~SPI_TP_OPT_SETBYREGISTRY)

/* Touchpad gesture bits; the low two come from the device */
#define SPI_TP_GST_DEVICE               0x01
#define SPI_TP_GST_HARDWARE             0x03

/* Touchpad buttons: clickpad, left, right */
#define SPI_TP_BTN_MASK                 0x07
#define SPI_TP_GST_AUTOPAN              0x04
#define SPI_TP_GST_BOOSTEDPAN           0x08
#define SPI_TP_GST_USER                 (SPI_TP_GST_AUTOPAN | SPI_TP_GST_BOOSTEDPAN)

/* Version 0 only bits */
#define SPI_TPL_FEEDBACK                0x40
#define SPI_TPL_MULTICONTACT            0x20
#define SPI_TPL_INTENSITY_SHIFT         8
#define SPI_TPL_CLICKFORCE_SHIFT        16

#define SPI_TP_PERCENT_MAX              100
#define SPI_TP_SENSITIVITY_MAX          4
#define SPI_TP_SENSITIVITY_LOW          3
#define SPI_TP_SPEED_MIN                1
#define SPI_TP_SPEED_MAX                20
#define SPI_TP_SINGLEFINGERPAN_MAX      2
#define SPI_TP_MULTICONTACT_MIN         4

/* Touchpad parameters, version 0xFFFFFFFF; versions 1 and 2 are prefixes of it */
typedef struct _SPI_TOUCHPAD_STATE
{
    DWORD dwVersion;
    DWORD dwMaxContacts;
    DWORD dwLegacyFeatures;
    DWORD dwStatus;
    DWORD dwOptions;
    DWORD dwSensitivity;
    DWORD dwCursorSpeed;
    DWORD dwFeedbackIntensity;
    DWORD dwClickForce;
    DWORD dwZoneWidth;
    DWORD dwZoneHeight;
    DWORD dwButtons;
    DWORD dwGestures;
    DWORD dwPanSensitivity;
    DWORD dwZoomSensitivity;
    DWORD dwSingleFingerPan;
} SPI_TOUCHPAD_STATE, *PSPI_TOUCHPAD_STATE;

/* Touchpad parameters, version 0 */
typedef struct _SPI_TOUCHPAD_LEGACY
{
    DWORD dwVersion;
    DWORD dwLegacyFeatures;
    DWORD dwSensitivity;
    DWORD dwFlags;
    DWORD dwCursorSpeed;
    DWORD dwFlagsEx;
} SPI_TOUCHPAD_LEGACY, *PSPI_TOUCHPAD_LEGACY;

C_ASSERT(sizeof(SPI_TOUCHPAD_STATE) == 64);
C_ASSERT(sizeof(SPI_TOUCHPAD_LEGACY) == 24);

/* Where a touchpad bit lives in the version 0 layout */
typedef struct _SPI_TP_LEGACY_BIT
{
    BOOL bFlagsEx;
    DWORD dwLegacy;
    BOOL bOption;
    DWORD dwBit;
} SPI_TP_LEGACY_BIT;

static const SPI_TP_LEGACY_BIT gaTouchpadLegacyBits[] =
{
    { FALSE, 0x00000001, FALSE, SPI_TP_ST_ENABLED },
    { FALSE, 0x00000008, TRUE,  SPI_TP_OPT_SCROLLREVERSED },
    { FALSE, 0x00000010, FALSE, SPI_TP_ST_LEGACY },
    { FALSE, 0x00000080, TRUE,  SPI_TP_OPT_PAN },
    { FALSE, 0x00000100, TRUE,  SPI_TP_OPT_ZOOM },
    { FALSE, 0x00000200, TRUE,  SPI_TP_OPT_TAP },
    { FALSE, 0x00000400, TRUE,  SPI_TP_OPT_TWOFINGERTAP },
    { TRUE,  0x00000001, TRUE,  SPI_TP_OPT_ALLOWWITHMOUSE },
    { TRUE,  0x00000002, TRUE,  SPI_TP_OPT_RIGHTCLICKZONE },
    { TRUE,  0x00000004, TRUE,  SPI_TP_OPT_TAPANDDRAG },
    { TRUE,  0x00000008, FALSE, SPI_TP_ST_ACTIVE },
    { TRUE,  0x00000010, FALSE, SPI_TP_ST_MOUSE },
    { TRUE,  0x00000040, TRUE,  SPI_TP_OPT_MOUSEACCEL },
    { TRUE,  0x00000080, FALSE, SPI_TP_ST_FEEDBACK },
    { TRUE,  0x01000000, TRUE,  SPI_TP_OPT_FEEDBACK },
    { TRUE,  0x02000000, FALSE, SPI_TP_ST_CLICKFORCE },
};

static const WCHAR* KEY_WISP_TOUCH = L"Software\\Microsoft\\Wisp\\Touch";
static const WCHAR* KEY_WISP_MULTITOUCH = L"Software\\Microsoft\\Wisp\\MultiTouch";
static const WCHAR* KEY_WISP_PEN = L"Software\\Microsoft\\Wisp\\Pen\\SysEventParameters";
static const WCHAR* KEY_FLICKCOMMANDS = L"Software\\Microsoft\\Wisp\\Pen\\SysEventParameters\\FlickCommands";
static const WCHAR* KEY_CUSTOMFLICKS = L"Software\\Microsoft\\Wisp\\Pen\\SysEventParameters\\CustomFlickCommands";
static const WCHAR* KEY_TOUCHPREDICTION = L"Software\\Microsoft\\TouchPrediction";
static const WCHAR* KEY_PRECISIONTOUCHPAD = L"Software\\Microsoft\\Windows\\CurrentVersion\\PrecisionTouchPad";
static const WCHAR* KEY_PRECISIONTOUCHPAD_STATUS = L"Software\\Microsoft\\Windows\\CurrentVersion\\PrecisionTouchPad\\Status";
static const WCHAR* KEY_TABLETPC_POLICY = L"Software\\Policies\\Microsoft\\TabletPC";
static const WCHAR* KEY_CURSORS = L"Control Panel\\Cursors";
static const WCHAR* VAL_GESTUREVIS = L"GestureVisualization";
static const WCHAR* VAL_PENVIS = L"PenVisualization";
static const WCHAR* VAL_CONTACTVIS = L"ContactVisualization";

static SPI_DEVSET gaTouchSettings[SPI_TOUCH_SETTINGS] =
{
    { L"PanningDisabled", 0, 0 },
    { L"Inertia", 1, 1 },
    { L"Bouncing", 1, 1 },
    { L"Friction", 50, 50 },
    { L"TouchModeN_DtapDist", 50, 50 },
    { L"TouchModeN_DtapTime", 50, 50 },
    { L"TouchGate", 1, 1 },
    { L"TouchModeN_HoldTime_Animation", 50, 50 },
    { L"TouchModeN_HoldTime_BeforeAnimation", 50, 50 },
    { L"TouchMode_hold", 1, 1 },
    { L"Mobile_Inertia_Enabled", 0, 0 },
    { L"Minimum_Velocity", 0, 0 },
    { L"Thumb_Flick_Enabled", 1, 1 },
    { L"Left_Edgy_Enabled", 1, 1 },
    { L"Right_Edgy_Enabled", 1, 1 },
    { L"DualPressAndHold_Enabled", 1, 1 },
};

static SPI_DEVSET gMultiTouchSetting = { L"MultiTouchEnabled", 1, 1 };

static SPI_DEVSET gaPenSettings[SPI_PEN_SETTINGS] =
{
    { L"Splash", 50, 50 },
    { L"DblDist", 50, 50 },
    { L"DblTime", 300, 300 },
    { L"TapTime", 100, 100 },
    { L"WaitTime", 300, 300 },
    { L"HoldTime", 2300, 2300 },
    { L"FlickMode", 1, 1 },
    { L"FlickTolerance", 50, 50 },
    { L"LeftEdgyEnabled", 1, 1 },
    { L"RightEdgyEnabled", 1, 1 },
};

static SPI_DEVSET gaPenModeSettings[SPI_PENMODE_SETTINGS] =
{
    { L"SguiMode", 0, 0 },
    { L"HoldMode", 1, 1 },
    { L"MouseInputResolutionX", 0, 0 },
    { L"MouseInputResolutionY", 0, 0 },
    { L"MouseInputFrequency", 0, 0 },
    { L"EraseEnable", 1, 1 },
    { L"RightMaskEnable", 1, 1 },
};

static SPI_DEVSET gaPredictionSettings[SPI_PREDICTION_SETTINGS] =
{
    { L"Latency", 8, 8 },
    { L"SampleTime", 8, 8 },
    { L"UseHWTimeStamp", 1, 1 },
};

static SPI_DEVSET gaTouchpadSettings[SPI_TPV_SETTINGS] =
{
    { L"AAPThreshold", 2, 2 },
    { L"CursorSpeed", 10, 10 },
    { L"FeedbackIntensity", 50, 50 },
    { L"ClickForceSensitivity", 50, 50 },
    { L"LeaveOnWithMouse", 1, 1 },
    { L"FeedbackEnabled", 1, 1 },
    { L"TapsEnabled", 1, 1 },
    { L"TapAndDrag", 1, 1 },
    { L"TwoFingerTapEnabled", 1, 1 },
    { L"RightClickZoneEnabled", 1, 1 },
    { L"HonorMouseAccelSetting", 0, 0 },
    { L"PanEnabled", 1, 1 },
    { L"ZoomEnabled", 1, 1 },
    { L"ScrollDirection", 0, 0 },
    { L"RightClickZoneWidth", 0, 0 },
    { L"RightClickZoneHeight", 0, 0 },
    { L"EdgeAutoPanningEnabled", 1, 1 },
    { L"BoostedPanningEnabled", 1, 1 },
    { L"PanSensitivity", 50, 50 },
    { L"ZoomSensitivity", 50, 50 },
    { L"SingleFingerPanMode", 0, 0 },
};

static const SPI_TOUCHPAD_STATE gTouchpadDefaults =
{
    0xFFFFFFFF, 0, 0, SPI_TP_ST_ACTIVE, SPI_TP_OPT_DEFAULT,
    2, 10, 50, 50, 0, 0,
    0, SPI_TP_GST_USER, 50, 50, 0
};

static SPI_TOUCHPAD_STATE gTouchpadState;

static BOOL gbTouchLoaded;
static BOOL gbMultiTouchLoaded;
static BOOL gbPenLoaded;
static BOOL gbPenModeLoaded;
static BOOL gbPredictionReady;
static BOOL gbTouchpadLoaded;

/* Back, forward, up and down on the axes; the diagonals have no action */
static const SPI_FLICK_ACTION gaFlickDefaults[SPI_FLICK_DIRECTIONS] =
{
    { L"Left",      { 0x58c33841, 0x4557, 0x4846, { 0xb8, 0x26, 0xbb, 0x88, 0xb8, 0x45, 0x71, 0x9f } } },
    { L"UpLeft",    { 0xcefa51bc, 0x8e42, 0x47f3, { 0xac, 0xb1, 0x8c, 0x6a, 0xa5, 0xec, 0xdf, 0xeb } } },
    { L"Up",        { 0x4653d974, 0x8512, 0x4502, { 0xa0, 0x1a, 0xd4, 0xf6, 0x3c, 0x83, 0x90, 0x80 } } },
    { L"UpRight",   { 0xcefa51bc, 0x8e42, 0x47f3, { 0xac, 0xb1, 0x8c, 0x6a, 0xa5, 0xec, 0xdf, 0xeb } } },
    { L"Right",     { 0xc267b8de, 0x068e, 0x4fa8, { 0xab, 0x4f, 0x32, 0x3b, 0xf9, 0x1e, 0x30, 0x4e } } },
    { L"DownRight", { 0xcefa51bc, 0x8e42, 0x47f3, { 0xac, 0xb1, 0x8c, 0x6a, 0xa5, 0xec, 0xdf, 0xeb } } },
    { L"Down",      { 0x441a7051, 0x76e6, 0x4357, { 0x9b, 0x3d, 0x85, 0xf0, 0x37, 0x2d, 0xc8, 0xf7 } } },
    { L"DownLeft",  { 0xcefa51bc, 0x8e42, 0x47f3, { 0xac, 0xb1, 0x8c, 0x6a, 0xa5, 0xec, 0xdf, 0xeb } } },
};

static SPI_FLICK_ACTION gaFlickActions[SPI_FLICK_DIRECTIONS];
static BOOL gbFlickMapLoaded;
static BOOL gbFlickMapMirrored;

/* Status\Enabled of the PrecisionTouchPad key, read at logon */
static SPI_DEVSET gTouchpadEnabledSetting = { L"Enabled", 1, 1 };

/* Touch screen input is dropped while the TouchGate setting is off */
static BOOLEAN gbTouchInputEnabled = TRUE;

static
NTSTATUS
SpiDevSetOpenKey(
    _In_ BOOL bMachine,
    _In_z_ PCWSTR pwszSubKey,
    _In_ BOOL bCreate,
    _In_ ACCESS_MASK DesiredAccess,
    _Out_ PHANDLE phKey)
{
    NTSTATUS Status;
    UNICODE_STRING usUser, usPath;
    OBJECT_ATTRIBUTES ObjectAttributes;
    WCHAR awcPath[MAX_PATH];

    *phKey = NULL;
    RtlInitEmptyUnicodeString(&usPath, awcPath, sizeof(awcPath));

    if (bMachine)
    {
        Status = RtlAppendUnicodeToString(&usPath, L"\\Registry\\Machine");
    }
    else
    {
        Status = RtlFormatCurrentUserKeyPath(&usUser);
        if (!NT_SUCCESS(Status))
            return Status;

        Status = RtlAppendUnicodeStringToString(&usPath, &usUser);
        RtlFreeUnicodeString(&usUser);
    }

    if (NT_SUCCESS(Status))
        Status = RtlAppendUnicodeToString(&usPath, L"\\");
    if (NT_SUCCESS(Status))
        Status = RtlAppendUnicodeToString(&usPath, pwszSubKey);
    if (!NT_SUCCESS(Status))
        return Status;

    InitializeObjectAttributes(&ObjectAttributes,
                               &usPath,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL,
                               NULL);

    if (bCreate)
        return ZwCreateKey(phKey, DesiredAccess, &ObjectAttributes, 0, NULL, 0, NULL);

    return ZwOpenKey(phKey, DesiredAccess, &ObjectAttributes);
}

/* Only a REG_DWORD updates the setting, but any value that fits counts as found */
static
NTSTATUS
SpiDevSetQuery(
    _In_ HANDLE hKey,
    _Inout_ PSPI_DEVSET pSetting)
{
    ULONG aulInfo[(FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION, Data) + sizeof(DWORD)) / sizeof(ULONG)];
    PKEY_VALUE_PARTIAL_INFORMATION pInfo = (PKEY_VALUE_PARTIAL_INFORMATION)aulInfo;
    UNICODE_STRING usName;
    ULONG cbResult;
    NTSTATUS Status;

    RtlInitUnicodeString(&usName, pSetting->pwszName);
    Status = ZwQueryValueKey(hKey,
                             &usName,
                             KeyValuePartialInformation,
                             pInfo,
                             sizeof(aulInfo),
                             &cbResult);
    if (NT_SUCCESS(Status) && pInfo->Type == REG_DWORD)
        RtlCopyMemory(&pSetting->dwCurrent, pInfo->Data, sizeof(pSetting->dwCurrent));

    return Status;
}

static
BOOL
SpiDevSetLoad(
    _In_z_ PCWSTR pwszKey,
    _In_ BOOL bCreate,
    _Inout_updates_(cSettings) PSPI_DEVSET pSettings,
    _In_ ULONG cSettings,
    _In_ BOOL bMissingIsDefault)
{
    HANDLE hKey;
    ULONG i;

    if (!NT_SUCCESS(SpiDevSetOpenKey(FALSE, pwszKey, bCreate, KEY_READ, &hKey)))
        return FALSE;

    for (i = 0; i < cSettings; i++)
    {
        if (!NT_SUCCESS(SpiDevSetQuery(hKey, &pSettings[i])))
            pSettings[i].dwCurrent = bMissingIsDefault ? pSettings[i].dwDefault : SPI_DEVSET_UNSET;
    }

    ZwClose(hKey);
    return TRUE;
}

static
BOOL
SpiDevSetStore(
    _In_z_ PCWSTR pwszKey,
    _In_ BOOL bCreate,
    _In_reads_(cSettings) PSPI_DEVSET pSettings,
    _In_ ULONG cSettings)
{
    UNICODE_STRING usName;
    NTSTATUS Status;
    HANDLE hKey;
    ULONG i;

    Status = SpiDevSetOpenKey(FALSE, pwszKey, bCreate, KEY_WRITE, &hKey);
    if (!NT_SUCCESS(Status))
        return FALSE;

    for (i = 0; i < cSettings && NT_SUCCESS(Status); i++)
    {
        RtlInitUnicodeString(&usName, pSettings[i].pwszName);
        Status = ZwSetValueKey(hKey,
                               &usName,
                               0,
                               REG_DWORD,
                               &pSettings[i].dwCurrent,
                               sizeof(pSettings[i].dwCurrent));
    }

    ZwClose(hKey);
    return NT_SUCCESS(Status);
}

static
DWORD
SpiDevSetValue(
    _In_ const SPI_DEVSET *pSetting)
{
    return pSetting->dwCurrent == SPI_DEVSET_UNSET ? pSetting->dwDefault : pSetting->dwCurrent;
}

/* A machine wide value replaces the user's when it differs from the default */
static
VOID
SpiDevSetMachineOverride(
    _In_z_ PCWSTR pwszKey,
    _Inout_ PSPI_DEVSET pSetting)
{
    SPI_DEVSET Machine = *pSetting;
    HANDLE hKey;

    if (!NT_SUCCESS(SpiDevSetOpenKey(TRUE, pwszKey, FALSE, KEY_READ, &hKey)))
        return;

    if (NT_SUCCESS(SpiDevSetQuery(hKey, &Machine)) && Machine.dwCurrent != Machine.dwDefault)
        pSetting->dwCurrent = Machine.dwCurrent;

    ZwClose(hKey);
}

static
VOID
SpiDevSetReset(
    _Inout_updates_(cSettings) PSPI_DEVSET pSettings,
    _In_ ULONG cSettings)
{
    ULONG i;

    for (i = 0; i < cSettings; i++)
        pSettings[i].dwCurrent = pSettings[i].dwDefault;
}

static
BOOL
SpiDevSetWrite(
    _In_z_ PCWSTR pwszKey,
    _Inout_updates_(cSettings) PSPI_DEVSET pSettings,
    _In_reads_(cSettings) const DWORD *pdwValues,
    _In_ ULONG cSettings,
    _Inout_ PBOOL pbLoaded,
    _In_ FLONG fl)
{
    BOOL bResult = TRUE;
    ULONG i;

    for (i = 0; i < cSettings; i++)
        pSettings[i].dwCurrent = pdwValues[i];

    if (fl & SPIF_UPDATEINIFILE)
        bResult = SpiDevSetStore(pwszKey, TRUE, pSettings, cSettings);

    if (bResult)
        *pbLoaded = TRUE;

    return bResult;
}

static
VOID
SpiResetPointerDeviceSettings(VOID)
{
    SpiDevSetReset(gaTouchSettings, SPI_TOUCH_SETTINGS);
    SpiDevSetReset(&gMultiTouchSetting, 1);
    SpiDevSetReset(gaPenSettings, SPI_PEN_SETTINGS);
    SpiDevSetReset(gaPenModeSettings, SPI_PENMODE_SETTINGS);
    SpiDevSetReset(gaPredictionSettings, SPI_PREDICTION_SETTINGS);
    SpiDevSetReset(gaTouchpadSettings, SPI_TPV_SETTINGS);

    gbTouchLoaded = FALSE;
    gbMultiTouchLoaded = FALSE;
    gbPenLoaded = FALSE;
    gbPenModeLoaded = FALSE;
    gbPredictionReady = FALSE;
    gbTouchpadLoaded = FALSE;
    gTouchpadState = gTouchpadDefaults;

    RtlCopyMemory(gaFlickActions, gaFlickDefaults, sizeof(gaFlickActions));
    gbFlickMapLoaded = FALSE;
    gbFlickMapMirrored = FALSE;

    SpiDevSetReset(&gTouchpadEnabledSetting, 1);
    SpiDevSetLoad(KEY_PRECISIONTOUCHPAD_STATUS, FALSE, &gTouchpadEnabledSetting, 1, TRUE);

    gspv.dwGestureVisualization = SpiLoadDWord(KEY_CURSORS,
                                               VAL_GESTUREVIS,
                                               GESTUREVISUALIZATION_PRESSANDHOLD | GESTUREVISUALIZATION_RIGHTTAP);
    gspv.dwPenVisualization = SpiLoadDWord(KEY_CURSORS, VAL_PENVIS, PENVISUALIZATION_ON);
    gspv.dwContactVisualization = SpiLoadDWord(KEY_CURSORS, VAL_CONTACTVIS, 1);
}

static inline
ULONG
SpiTouchSlot(
    _In_ ULONG iSetting)
{
    return iSetting < SPI_TOUCH_SLOT_MULTITOUCH ? iSetting : iSetting + 1;
}

static
VOID
SpiTouchLoad(VOID)
{
    if (!gbTouchLoaded && !SpiDevSetLoad(KEY_WISP_TOUCH, FALSE, gaTouchSettings, SPI_TOUCH_SETTINGS, FALSE))
        return;

    if (!gbMultiTouchLoaded && !SpiDevSetLoad(KEY_WISP_MULTITOUCH, FALSE, &gMultiTouchSetting, 1, FALSE))
        return;

    gbTouchLoaded = TRUE;
    gbMultiTouchLoaded = TRUE;
}

static
VOID
SpiTouchRead(
    _Out_writes_(SPI_TOUCH_SLOTS) PDWORD pdwData)
{
    DWORD dwPanningDisabled;
    ULONG i;

    if (!gbTouchLoaded || !gbMultiTouchLoaded)
        SpiTouchLoad();

    /* As on Pro and Enterprise: no edition defaults, only these machine wide overrides */
    SpiDevSetMachineOverride(KEY_WISP_TOUCH, &gaTouchSettings[SPI_TOUCH_PANNINGDISABLED]);
    SpiDevSetMachineOverride(KEY_WISP_TOUCH, &gaTouchSettings[SPI_TOUCH_TOUCHGATE]);
    SpiDevSetMachineOverride(KEY_WISP_MULTITOUCH, &gMultiTouchSetting);

    /* Slot 0 reports panning as enabled, also when the user never stored a value */
    dwPanningDisabled = gaTouchSettings[SPI_TOUCH_PANNINGDISABLED].dwCurrent;
    pdwData[0] = (dwPanningDisabled == 0 || dwPanningDisabled == SPI_DEVSET_UNSET);

    for (i = SPI_TOUCH_PANNINGDISABLED + 1; i < SPI_TOUCH_SETTINGS; i++)
        pdwData[SpiTouchSlot(i)] = SpiDevSetValue(&gaTouchSettings[i]);

    if (!gbMultiTouchLoaded)
        SpiDevSetLoad(KEY_WISP_MULTITOUCH, FALSE, &gMultiTouchSetting, 1, FALSE);

    pdwData[SPI_TOUCH_SLOT_MULTITOUCH] = SpiDevSetValue(&gMultiTouchSetting);
}

static
BOOL
SpiTouchWrite(
    _In_reads_(SPI_TOUCH_SLOTS) const DWORD *pdwData,
    _In_ FLONG fl)
{
    BOOL bResult = TRUE;
    ULONG i;

    gaTouchSettings[SPI_TOUCH_PANNINGDISABLED].dwCurrent = (pdwData[0] == 0);
    for (i = SPI_TOUCH_PANNINGDISABLED + 1; i < SPI_TOUCH_SETTINGS; i++)
        gaTouchSettings[i].dwCurrent = pdwData[SpiTouchSlot(i)];

    /* TouchGate takes effect even when storing it fails */
    gbTouchInputEnabled = (pdwData[SpiTouchSlot(SPI_TOUCH_TOUCHGATE)] != 0);

    if ((fl & SPIF_UPDATEINIFILE) &&
        !SpiDevSetStore(KEY_WISP_TOUCH, TRUE, gaTouchSettings, SPI_TOUCH_SETTINGS))
    {
        return FALSE;
    }

    gbTouchLoaded = TRUE;
    gMultiTouchSetting.dwCurrent = pdwData[SPI_TOUCH_SLOT_MULTITOUCH];

    if (fl & SPIF_UPDATEINIFILE)
        bResult = SpiDevSetStore(KEY_WISP_MULTITOUCH, TRUE, &gMultiTouchSetting, 1);

    if (bResult)
        gbMultiTouchLoaded = TRUE;

    return bResult;
}

/**
 * @brief Tells whether touch screen reports reach the input stack.
 */
BOOLEAN
NTAPI
UserIsTouchInputEnabled(VOID)
{
    return gbTouchInputEnabled;
}

/* A logon only ever turns touch input off, never back on */
static
VOID
SpiInitTouchInputStatus(VOID)
{
    DWORD adwTouch[SPI_TOUCH_SLOTS];

    RtlZeroMemory(adwTouch, sizeof(adwTouch));
    SpiTouchRead(adwTouch);
    if (adwTouch[SpiTouchSlot(SPI_TOUCH_TOUCHGATE)] == 0)
        gbTouchInputEnabled = FALSE;
}

static
BOOL
SpiFlicksBlockedByPolicy(VOID)
{
    SPI_DEVSET Prevent = { L"PreventFlicks", 0, 0 };

    SpiDevSetMachineOverride(KEY_TABLETPC_POLICY, &Prevent);
    if (Prevent.dwCurrent != 0)
        return TRUE;

    return SpiDevSetLoad(KEY_TABLETPC_POLICY, FALSE, &Prevent, 1, FALSE) && Prevent.dwCurrent == 1;
}

static
VOID
SpiPenRead(
    _Out_writes_(SPI_PEN_SETTINGS) PDWORD pdwData)
{
    ULONG i;

    if (!gbPenLoaded)
        gbPenLoaded = SpiDevSetLoad(KEY_WISP_PEN, FALSE, gaPenSettings, SPI_PEN_SETTINGS, FALSE);

    for (i = 0; i < SPI_PEN_SETTINGS; i++)
        pdwData[i] = SpiDevSetValue(&gaPenSettings[i]);

    if (SpiFlicksBlockedByPolicy())
        pdwData[SPI_PEN_FLICKMODE] = 0;
}

/* Reads again on every call until a set marks the values as loaded */
static
VOID
SpiPenModeRead(
    _Out_writes_(SPI_PENMODE_SETTINGS) PDWORD pdwData)
{
    ULONG i;

    if (!gbPenModeLoaded)
        SpiDevSetLoad(KEY_WISP_PEN, FALSE, gaPenModeSettings, SPI_PENMODE_SETTINGS, FALSE);

    for (i = 0; i < SPI_PENMODE_SETTINGS; i++)
        pdwData[i] = SpiDevSetValue(&gaPenModeSettings[i]);
}

/* A string value cut to cchMax - 1 characters and to the end of its data */
static
NTSTATUS
SpiDevSetQueryString(
    _In_ HANDLE hKey,
    _In_z_ PCWSTR pwszName,
    _Out_writes_z_(cchMax) PWSTR pwszBuffer,
    _In_ ULONG cchMax)
{
    PKEY_VALUE_PARTIAL_INFORMATION pInfo;
    UNICODE_STRING usName;
    PWCHAR pwcData;
    ULONG cbInfo, cbResult, cchData;
    NTSTATUS Status;

    cbInfo = FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION, Data) + cchMax * sizeof(WCHAR);
    pInfo = ExAllocatePoolZero(PagedPool, cbInfo, TAG_STRING);
    if (!pInfo)
        return STATUS_NO_MEMORY;

    RtlInitUnicodeString(&usName, pwszName);
    Status = ZwQueryValueKey(hKey, &usName, KeyValuePartialInformation, pInfo, cbInfo, &cbResult);
    if (NT_SUCCESS(Status))
    {
        cchData = min(pInfo->DataLength / sizeof(WCHAR), cchMax);
        if (cchData != 0)
        {
            pwcData = (PWCHAR)pInfo->Data;
            pwcData[cchData - 1] = UNICODE_NULL;
            Status = RtlStringCchCopyW(pwszBuffer, cchMax, pwcData);
        }
        else
        {
            Status = STATUS_INTERNAL_ERROR;
        }
    }

    ExFreePoolWithTag(pInfo, TAG_STRING);
    return Status;
}

static
BOOL
SpiIsDefaultUILanguageRtl(VOID)
{
    static const USHORT ausRtlPrimary[] =
    {
        LANG_ARABIC, LANG_HEBREW, LANG_URDU, LANG_PERSIAN, LANG_SINDHI, LANG_SYRIAC,
        LANG_PASHTO, LANG_DIVEHI, LANG_UIGHUR, LANG_DARI, LANG_CENTRAL_KURDISH
    };
    static const LANGID aRtlLocales[] =
    {
        MAKELANGID(LANG_PUNJABI, SUBLANG_PUNJABI_PAKISTAN),
        MAKELANGID(LANG_MONGOLIAN, SUBLANG_MONGOLIAN_PRC),
        MAKELANGID(LANG_KASHMIRI, SUBLANG_KASHMIRI_SASIA),
        MAKELANGID(LANG_PUNJABI, 0x1F),
        MAKELANGID(LANG_MONGOLIAN, 0x1F)
    };
    LANGID LangId = 0;
    ULONG i;

    if (!NT_SUCCESS(ZwQueryDefaultUILanguage(&LangId)))
        return FALSE;

    for (i = 0; i < _countof(ausRtlPrimary); i++)
    {
        if (PRIMARYLANGID(LangId) == ausRtlPrimary[i])
            return TRUE;
    }

    for (i = 0; i < _countof(aRtlLocales); i++)
    {
        if (LangId == aRtlLocales[i])
            return TRUE;
    }

    return FALSE;
}

/**
 * @brief Reads the pen flick actions; fails until all eight were read once or a set stored them.
 */
static
BOOL
SpiFlickMapRead(
    _Inout_ PSPI_FLICK_MAP pMap)
{
    static const GUID guidNone = { 0 };
    WCHAR awcGuid[SPI_FLICK_GUID_CCH];
    UNICODE_STRING usGuid;
    GUID guidSwap;
    NTSTATUS Status;
    HANDLE hKey;
    BOOL bRtl;
    ULONG i;

    if (!gbFlickMapLoaded)
    {
        /* Back and forward trade places for a right to left UI */
        bRtl = SpiIsDefaultUILanguageRtl();
        if (bRtl != gbFlickMapMirrored)
        {
            guidSwap = gaFlickActions[SPI_FLICK_LEFT].guidAction;
            gaFlickActions[SPI_FLICK_LEFT].guidAction = gaFlickActions[SPI_FLICK_RIGHT].guidAction;
            gaFlickActions[SPI_FLICK_RIGHT].guidAction = guidSwap;
            gbFlickMapMirrored = bRtl;
        }

        Status = SpiDevSetOpenKey(FALSE, KEY_FLICKCOMMANDS, FALSE, KEY_READ, &hKey);
        if (NT_SUCCESS(Status))
        {
            /* What was parsed reaches the caller even when a later direction fails */
            for (i = 0; i < SPI_FLICK_DIRECTIONS && NT_SUCCESS(Status); i++)
            {
                Status = SpiDevSetQueryString(hKey, gaFlickActions[i].pwszDirection, awcGuid, _countof(awcGuid));
                if (!NT_SUCCESS(Status))
                    break;

                RtlInitUnicodeString(&usGuid, awcGuid);
                Status = RtlGUIDFromString(&usGuid, &pMap->aActions[i]);

                /* An all zero action keeps the current one */
                if (NT_SUCCESS(Status) &&
                    !RtlEqualMemory(&pMap->aActions[i], &guidNone, sizeof(guidNone)))
                {
                    gaFlickActions[i].guidAction = pMap->aActions[i];
                }
            }

            if (NT_SUCCESS(Status))
                gbFlickMapLoaded = TRUE;

            ZwClose(hKey);
        }
    }

    if (!gbFlickMapLoaded)
        return FALSE;

    for (i = 0; i < SPI_FLICK_DIRECTIONS; i++)
        pMap->aActions[i] = gaFlickActions[i].guidAction;

    return TRUE;
}

/* The key has to exist, also when nothing is stored */
static
BOOL
SpiFlickMapWrite(
    _In_ const SPI_FLICK_MAP *pMap,
    _In_ FLONG fl)
{
    UNICODE_STRING usName, usGuid;
    NTSTATUS Status;
    HANDLE hKey;
    ULONG i;

    Status = SpiDevSetOpenKey(FALSE, KEY_FLICKCOMMANDS, FALSE, KEY_WRITE, &hKey);
    if (!NT_SUCCESS(Status))
        return FALSE;

    for (i = 0; i < SPI_FLICK_DIRECTIONS; i++)
    {
        if (fl & SPIF_UPDATEINIFILE)
        {
            Status = RtlStringFromGUID(&pMap->aActions[i], &usGuid);
            if (NT_SUCCESS(Status))
            {
                RtlInitUnicodeString(&usName, gaFlickActions[i].pwszDirection);
                Status = ZwSetValueKey(hKey, &usName, 0, REG_SZ, usGuid.Buffer, usGuid.MaximumLength);
                RtlFreeUnicodeString(&usGuid);
            }
        }

        /* The direction that failed to store still takes its new action */
        gaFlickActions[i].guidAction = pMap->aActions[i];
        if (!NT_SUCCESS(Status))
            break;
    }

    ZwClose(hKey);

    if (!NT_SUCCESS(Status))
        return FALSE;

    gbFlickMapLoaded = TRUE;
    return TRUE;
}

static
NTSTATUS
SpiCustomFlickOpenKey(
    _In_ const GUID *pAction,
    _In_ BOOL bCreate,
    _In_ ACCESS_MASK DesiredAccess,
    _Out_ PHANDLE phKey)
{
    WCHAR awcPath[MAX_PATH];
    UNICODE_STRING usPath, usGuid;
    NTSTATUS Status;

    *phKey = NULL;
    Status = RtlStringFromGUID(pAction, &usGuid);
    if (!NT_SUCCESS(Status))
        return Status;

    RtlInitEmptyUnicodeString(&usPath, awcPath, sizeof(awcPath));
    Status = RtlAppendUnicodeToString(&usPath, KEY_CUSTOMFLICKS);
    if (NT_SUCCESS(Status))
        Status = RtlAppendUnicodeToString(&usPath, L"\\");
    if (NT_SUCCESS(Status))
        Status = RtlAppendUnicodeStringToString(&usPath, &usGuid);
    RtlFreeUnicodeString(&usGuid);

    /* SpiDevSetOpenKey takes a terminated string */
    if (NT_SUCCESS(Status) && usPath.Length >= usPath.MaximumLength)
        Status = STATUS_BUFFER_TOO_SMALL;
    if (!NT_SUCCESS(Status))
        return Status;

    awcPath[usPath.Length / sizeof(WCHAR)] = UNICODE_NULL;
    return SpiDevSetOpenKey(FALSE, awcPath, bCreate, DesiredAccess, phKey);
}

static
BOOL
SpiCustomFlickRead(
    _Inout_ PSPI_CUSTOM_FLICK pFlick)
{
    SPI_DEVSET Modifiers = { L"ModifierKeys", 0, 0 };
    SPI_DEVSET KeyCode = { L"KeyCode", 0, 0 };
    NTSTATUS Status;
    HANDLE hKey;

    Status = SpiCustomFlickOpenKey(&pFlick->Action, FALSE, KEY_READ, &hKey);
    if (!NT_SUCCESS(Status))
        return FALSE;

    Status = SpiDevSetQuery(hKey, &Modifiers);
    if (NT_SUCCESS(Status))
    {
        pFlick->dwModifierKeys = Modifiers.dwCurrent;
        Status = SpiDevSetQuery(hKey, &KeyCode);
    }
    if (NT_SUCCESS(Status))
    {
        pFlick->dwKeyCode = KeyCode.dwCurrent;
        Status = SpiDevSetQueryString(hKey,
                                      L"FriendlyName",
                                      pFlick->awcFriendlyName,
                                      _countof(pFlick->awcFriendlyName));
    }

    ZwClose(hKey);
    return NT_SUCCESS(Status);
}

/* Stored right away, SPIF_UPDATEINIFILE or not */
static
BOOL
SpiCustomFlickWrite(
    _In_ const SPI_CUSTOM_FLICK *pFlick)
{
    UNICODE_STRING usName;
    NTSTATUS Status;
    HANDLE hKey;

    Status = SpiCustomFlickOpenKey(&pFlick->Action, TRUE, KEY_WRITE, &hKey);
    if (!NT_SUCCESS(Status))
        return FALSE;

    RtlInitUnicodeString(&usName, L"ModifierKeys");
    Status = ZwSetValueKey(hKey, &usName, 0, REG_DWORD, (PVOID)&pFlick->dwModifierKeys, sizeof(pFlick->dwModifierKeys));
    if (NT_SUCCESS(Status))
    {
        RtlInitUnicodeString(&usName, L"KeyCode");
        Status = ZwSetValueKey(hKey, &usName, 0, REG_DWORD, (PVOID)&pFlick->dwKeyCode, sizeof(pFlick->dwKeyCode));
    }
    if (NT_SUCCESS(Status))
    {
        RtlInitUnicodeString(&usName, L"FriendlyName");
        Status = ZwSetValueKey(hKey, &usName, 0, REG_SZ, (PVOID)pFlick->awcFriendlyName, pFlick->cbFriendlyName);
    }

    ZwClose(hKey);
    return NT_SUCCESS(Status);
}

static
DWORD
SpiPredictionTime(
    _In_ const SPI_DEVSET *pSetting)
{
    if (pSetting->dwCurrent == SPI_DEVSET_UNSET)
        return pSetting->dwDefault;

    return min(pSetting->dwCurrent, SPI_PREDICTION_TIME_MAX);
}

/* The key is created once, then the values are read again on every call */
static
BOOL
SpiPredictionRead(
    _Inout_updates_(SPI_PREDICTION_SLOTS) PDWORD pdwData)
{
    if (!gbPredictionReady)
    {
        gbPredictionReady = SpiDevSetLoad(KEY_TOUCHPREDICTION,
                                          TRUE,
                                          gaPredictionSettings,
                                          SPI_PREDICTION_SETTINGS,
                                          FALSE);
        if (!gbPredictionReady)
            return FALSE;
    }

    SpiDevSetLoad(KEY_TOUCHPREDICTION, FALSE, gaPredictionSettings, SPI_PREDICTION_SETTINGS, FALSE);

    pdwData[1] = SpiPredictionTime(&gaPredictionSettings[SPI_PREDICTION_LATENCY]);
    pdwData[2] = SpiPredictionTime(&gaPredictionSettings[SPI_PREDICTION_SAMPLETIME]);
    pdwData[3] = SpiDevSetValue(&gaPredictionSettings[SPI_PREDICTION_USEHWTIMESTAMP]);
    return TRUE;
}

static
BOOL
SpiPredictionWrite(
    _In_reads_(SPI_PREDICTION_SLOTS) const DWORD *pdwData,
    _In_ FLONG fl)
{
    if (pdwData[1] <= SPI_PREDICTION_TIME_MAX)
        gaPredictionSettings[SPI_PREDICTION_LATENCY].dwCurrent = pdwData[1];
    if (pdwData[2] <= SPI_PREDICTION_TIME_MAX)
        gaPredictionSettings[SPI_PREDICTION_SAMPLETIME].dwCurrent = pdwData[2];
    gaPredictionSettings[SPI_PREDICTION_USEHWTIMESTAMP].dwCurrent = pdwData[3];

    if (!(fl & SPIF_UPDATEINIFILE))
        return TRUE;

    return SpiDevSetStore(KEY_TOUCHPREDICTION, FALSE, gaPredictionSettings, SPI_PREDICTION_SETTINGS);
}

static
ULONG
SpiTouchpadParamSize(
    _In_ DWORD dwVersion)
{
    switch (dwVersion)
    {
        case 0:
            return sizeof(SPI_TOUCHPAD_LEGACY);
        case 1:
            return FIELD_OFFSET(SPI_TOUCHPAD_STATE, dwButtons);
        case 2:
            return FIELD_OFFSET(SPI_TOUCHPAD_STATE, dwGestures);
        case 0xFFFFFFFF:
            return sizeof(SPI_TOUCHPAD_STATE);
    }

    return 0;
}

static
VOID
SpiTouchpadUpdateActive(VOID)
{
    PSPI_TOUCHPAD_STATE pState = &gTouchpadState;

    if (gpsi && gpsi->aiSysMet[SM_MOUSEPRESENT])
        pState->dwStatus |= SPI_TP_ST_MOUSE;
    else
        pState->dwStatus &= ~SPI_TP_ST_MOUSE;

    if ((pState->dwOptions & SPI_TP_OPT_ALLOWWITHMOUSE) || !(pState->dwStatus & SPI_TP_ST_MOUSE))
        pState->dwStatus |= SPI_TP_ST_ACTIVE;
    else
        pState->dwStatus &= ~SPI_TP_ST_ACTIVE;
}

/* The user's PrecisionTouchPad values are applied once, over whatever is current */
static
VOID
SpiTouchpadLoad(VOID)
{
    PSPI_TOUCHPAD_STATE pState = &gTouchpadState;
    PSPI_DEVSET pValues = gaTouchpadSettings;
    DWORD dwBit;
    ULONG i;

    if (gbTouchpadLoaded || !SpiDevSetLoad(KEY_PRECISIONTOUCHPAD, FALSE, pValues, SPI_TPV_SETTINGS, TRUE))
        return;

    if (pValues[SPI_TPV_SENSITIVITY].dwCurrent <= SPI_TP_SENSITIVITY_MAX)
        pState->dwSensitivity = pValues[SPI_TPV_SENSITIVITY].dwCurrent;
    if (pValues[SPI_TPV_CURSORSPEED].dwCurrent - SPI_TP_SPEED_MIN <= SPI_TP_SPEED_MAX - SPI_TP_SPEED_MIN)
        pState->dwCursorSpeed = pValues[SPI_TPV_CURSORSPEED].dwCurrent;
    if (pValues[SPI_TPV_FEEDBACKINTENSITY].dwCurrent <= SPI_TP_PERCENT_MAX)
        pState->dwFeedbackIntensity = pValues[SPI_TPV_FEEDBACKINTENSITY].dwCurrent;
    if (pValues[SPI_TPV_CLICKFORCE].dwCurrent <= SPI_TP_PERCENT_MAX)
        pState->dwClickForce = pValues[SPI_TPV_CLICKFORCE].dwCurrent;
    if (pValues[SPI_TPV_ZONEWIDTH].dwCurrent <= SPI_TP_PERCENT_MAX)
        pState->dwZoneWidth = pValues[SPI_TPV_ZONEWIDTH].dwCurrent;
    if (pValues[SPI_TPV_ZONEHEIGHT].dwCurrent <= SPI_TP_PERCENT_MAX)
        pState->dwZoneHeight = pValues[SPI_TPV_ZONEHEIGHT].dwCurrent;
    if (pValues[SPI_TPV_PANSENSITIVITY].dwCurrent <= SPI_TP_PERCENT_MAX)
        pState->dwPanSensitivity = pValues[SPI_TPV_PANSENSITIVITY].dwCurrent;
    if (pValues[SPI_TPV_ZOOMSENSITIVITY].dwCurrent <= SPI_TP_PERCENT_MAX)
        pState->dwZoomSensitivity = pValues[SPI_TPV_ZOOMSENSITIVITY].dwCurrent;
    if (pValues[SPI_TPV_SINGLEFINGERPAN].dwCurrent <= SPI_TP_SINGLEFINGERPAN_MAX)
        pState->dwSingleFingerPan = pValues[SPI_TPV_SINGLEFINGERPAN].dwCurrent;

    /* Mouse acceleration and reversed scrolling are only ever turned on here, the rest only off */
    for (i = 0; i < SPI_TP_OPT_COUNT; i++)
    {
        dwBit = 1 << i;
        if (dwBit & SPI_TP_OPT_SETBYREGISTRY)
        {
            if (pValues[SPI_TPV_FIRSTOPTION + i].dwCurrent)
                pState->dwOptions |= dwBit;
        }
        else if (!pValues[SPI_TPV_FIRSTOPTION + i].dwCurrent)
        {
            pState->dwOptions &= ~dwBit;
        }
    }

    if (!pValues[SPI_TPV_AUTOPAN].dwCurrent)
        pState->dwGestures &= ~SPI_TP_GST_AUTOPAN;
    if (!pValues[SPI_TPV_BOOSTEDPAN].dwCurrent)
        pState->dwGestures &= ~SPI_TP_GST_BOOSTEDPAN;

    gbTouchpadLoaded = TRUE;
}

static
VOID
SpiTouchpadPackLegacy(
    _Out_ PSPI_TOUCHPAD_LEGACY pLegacy)
{
    const SPI_TOUCHPAD_STATE *pState = &gTouchpadState;
    const SPI_TP_LEGACY_BIT *pMap;
    DWORD dwSource;
    ULONG i;

    RtlZeroMemory(pLegacy, sizeof(*pLegacy));
    pLegacy->dwLegacyFeatures = pState->dwLegacyFeatures;
    pLegacy->dwSensitivity = pState->dwSensitivity;
    pLegacy->dwCursorSpeed = pState->dwCursorSpeed;

    for (i = 0; i < _countof(gaTouchpadLegacyBits); i++)
    {
        pMap = &gaTouchpadLegacyBits[i];
        dwSource = pMap->bOption ? pState->dwOptions : pState->dwStatus;
        if (!(dwSource & pMap->dwBit))
            continue;

        if (pMap->bFlagsEx)
            pLegacy->dwFlagsEx |= pMap->dwLegacy;
        else
            pLegacy->dwFlags |= pMap->dwLegacy;
    }

    if (pState->dwOptions & SPI_TP_OPT_FEEDBACK)
        pLegacy->dwFlags |= SPI_TPL_FEEDBACK;
    if (pState->dwMaxContacts >= SPI_TP_MULTICONTACT_MIN)
        pLegacy->dwFlagsEx |= SPI_TPL_MULTICONTACT;

    pLegacy->dwFlagsEx |= (pState->dwFeedbackIntensity & 0xFF) << SPI_TPL_INTENSITY_SHIFT;
    pLegacy->dwFlagsEx |= (pState->dwClickForce & 0xFF) << SPI_TPL_CLICKFORCE_SHIFT;
}

static
VOID
SpiTouchpadUnpackLegacy(
    _In_ const SPI_TOUCHPAD_LEGACY *pLegacy,
    _Inout_ PSPI_TOUCHPAD_STATE pNew)
{
    const SPI_TP_LEGACY_BIT *pMap;
    DWORD dwFlags;
    ULONG i;

    pNew->dwOptions = 0;
    pNew->dwSensitivity = pLegacy->dwSensitivity;
    pNew->dwCursorSpeed = pLegacy->dwCursorSpeed;

    /* Both bytes are signed, a negative one fails the range check */
    pNew->dwFeedbackIntensity = (DWORD)(LONG)(CHAR)(pLegacy->dwFlagsEx >> SPI_TPL_INTENSITY_SHIFT);
    pNew->dwClickForce = (DWORD)(LONG)(CHAR)(pLegacy->dwFlagsEx >> SPI_TPL_CLICKFORCE_SHIFT);
    pNew->dwZoneWidth = gTouchpadState.dwZoneWidth;
    pNew->dwZoneHeight = gTouchpadState.dwZoneHeight;

    for (i = 0; i < _countof(gaTouchpadLegacyBits); i++)
    {
        pMap = &gaTouchpadLegacyBits[i];
        if (!pMap->bOption)
            continue;

        dwFlags = pMap->bFlagsEx ? pLegacy->dwFlagsEx : pLegacy->dwFlags;
        if (dwFlags & pMap->dwLegacy)
            pNew->dwOptions |= pMap->dwBit;
    }
}

static
VOID
SpiTouchpadRead(
    _Inout_ PSPI_TOUCHPAD_STATE pData)
{
    PSPI_TOUCHPAD_STATE pState = &gTouchpadState;
    DWORD dwVersion = pData->dwVersion;
    BOOL bLowSensitivity;
    ULONG ulMaxContacts, ulButtons;

    SpiTouchpadLoad();

    /* Device state is gathered again on every read. No legacy touchpad, haptics or click force is known here */
    pState->dwStatus &= ~(SPI_TP_ST_PRESENT | SPI_TP_ST_LEGACY | SPI_TP_ST_ENABLED |
                          SPI_TP_ST_FEEDBACK | SPI_TP_ST_CLICKFORCE);
    if (gTouchpadEnabledSetting.dwCurrent != 0)
        pState->dwStatus |= SPI_TP_ST_ENABLED;
    pState->dwMaxContacts = 0;
    pState->dwButtons &= ~SPI_TP_BTN_MASK;
    pState->dwGestures = (pState->dwGestures & ~SPI_TP_GST_HARDWARE) | SPI_TP_GST_DEVICE;

    if (UserQueryTouchpads(&ulMaxContacts, &ulButtons) != 0)
    {
        pState->dwStatus |= SPI_TP_ST_PRESENT;
        pState->dwMaxContacts = ulMaxContacts;
        pState->dwButtons |= ulButtons & SPI_TP_BTN_MASK;
    }
    else
    {
        pState->dwGestures &= ~SPI_TP_GST_DEVICE;
    }

    SpiTouchpadUpdateActive();

    bLowSensitivity = pState->dwSensitivity == SPI_TP_SENSITIVITY_MAX &&
                      (pState->dwStatus & SPI_TP_ST_LEGACY) &&
                      !(pState->dwStatus & SPI_TP_ST_PRESENT);

    RtlZeroMemory(pData, sizeof(*pData));

    if (dwVersion == 0)
    {
        SpiTouchpadPackLegacy((PSPI_TOUCHPAD_LEGACY)pData);
        if (bLowSensitivity)
            ((PSPI_TOUCHPAD_LEGACY)pData)->dwSensitivity = SPI_TP_SENSITIVITY_LOW;
        return;
    }

    RtlCopyMemory(pData, pState, SpiTouchpadParamSize(dwVersion));
    pData->dwVersion = dwVersion;
    if (bLowSensitivity)
        pData->dwSensitivity = SPI_TP_SENSITIVITY_LOW;
}

static
BOOL
SpiTouchpadWrite(
    _In_ const SPI_TOUCHPAD_STATE *pData,
    _In_ FLONG fl)
{
    PSPI_TOUCHPAD_STATE pState = &gTouchpadState;
    PSPI_DEVSET pValues = gaTouchpadSettings;
    SPI_TOUCHPAD_STATE New = *pData;
    ULONG i;

    if (pData->dwVersion == 0)
        SpiTouchpadUnpackLegacy((const SPI_TOUCHPAD_LEGACY *)pData, &New);

    /* Only the full layout carries the gesture settings */
    if (pData->dwVersion != 0xFFFFFFFF)
    {
        New.dwGestures = pState->dwGestures & SPI_TP_GST_USER;
        New.dwPanSensitivity = pState->dwPanSensitivity;
        New.dwZoomSensitivity = pState->dwZoomSensitivity;
        New.dwSingleFingerPan = pState->dwSingleFingerPan;
    }

    if (New.dwSensitivity > SPI_TP_SENSITIVITY_MAX)
        New.dwSensitivity = pState->dwSensitivity;
    if (New.dwCursorSpeed - SPI_TP_SPEED_MIN > SPI_TP_SPEED_MAX - SPI_TP_SPEED_MIN)
        New.dwCursorSpeed = pState->dwCursorSpeed;
    if (New.dwFeedbackIntensity > SPI_TP_PERCENT_MAX)
        New.dwFeedbackIntensity = pState->dwFeedbackIntensity;
    if (New.dwClickForce > SPI_TP_PERCENT_MAX)
        New.dwClickForce = pState->dwClickForce;
    if (New.dwZoneWidth > SPI_TP_PERCENT_MAX)
        New.dwZoneWidth = pState->dwZoneWidth;
    if (New.dwZoneHeight > SPI_TP_PERCENT_MAX)
        New.dwZoneHeight = pState->dwZoneHeight;
    if (New.dwPanSensitivity > SPI_TP_PERCENT_MAX)
        New.dwPanSensitivity = pState->dwPanSensitivity;
    if (New.dwZoomSensitivity > SPI_TP_PERCENT_MAX)
        New.dwZoomSensitivity = pState->dwZoomSensitivity;
    if (New.dwSingleFingerPan > SPI_TP_SINGLEFINGERPAN_MAX)
        New.dwSingleFingerPan = pState->dwSingleFingerPan;

    pValues[SPI_TPV_SENSITIVITY].dwCurrent = New.dwSensitivity;
    pValues[SPI_TPV_CURSORSPEED].dwCurrent = New.dwCursorSpeed;
    pValues[SPI_TPV_FEEDBACKINTENSITY].dwCurrent = New.dwFeedbackIntensity;
    pValues[SPI_TPV_CLICKFORCE].dwCurrent = New.dwClickForce;
    pValues[SPI_TPV_ZONEWIDTH].dwCurrent = New.dwZoneWidth;
    pValues[SPI_TPV_ZONEHEIGHT].dwCurrent = New.dwZoneHeight;
    pValues[SPI_TPV_PANSENSITIVITY].dwCurrent = New.dwPanSensitivity;
    pValues[SPI_TPV_ZOOMSENSITIVITY].dwCurrent = New.dwZoomSensitivity;
    pValues[SPI_TPV_SINGLEFINGERPAN].dwCurrent = New.dwSingleFingerPan;

    /* Switches are stored the way a one bit BOOL field reads back, as 0 or -1 */
    for (i = 0; i < SPI_TP_OPT_COUNT; i++)
        pValues[SPI_TPV_FIRSTOPTION + i].dwCurrent = (New.dwOptions & (1 << i)) ? SPI_DEVSET_TRUE : 0;
    pValues[SPI_TPV_AUTOPAN].dwCurrent = (New.dwGestures & SPI_TP_GST_AUTOPAN) ? SPI_DEVSET_TRUE : 0;
    pValues[SPI_TPV_BOOSTEDPAN].dwCurrent = (New.dwGestures & SPI_TP_GST_BOOSTEDPAN) ? SPI_DEVSET_TRUE : 0;

    if ((fl & SPIF_UPDATEINIFILE) &&
        !SpiDevSetStore(KEY_PRECISIONTOUCHPAD, TRUE, pValues, SPI_TPV_SETTINGS))
    {
        return FALSE;
    }

    pState->dwOptions = (pState->dwOptions & ~SPI_TP_OPT_MASK) | (New.dwOptions & SPI_TP_OPT_MASK);
    pState->dwGestures = (pState->dwGestures & ~SPI_TP_GST_USER) | (New.dwGestures & SPI_TP_GST_USER);
    pState->dwSensitivity = New.dwSensitivity;
    pState->dwCursorSpeed = New.dwCursorSpeed;
    pState->dwFeedbackIntensity = New.dwFeedbackIntensity;
    pState->dwClickForce = New.dwClickForce;
    pState->dwZoneWidth = New.dwZoneWidth;
    pState->dwZoneHeight = New.dwZoneHeight;
    pState->dwPanSensitivity = New.dwPanSensitivity;
    pState->dwZoomSensitivity = New.dwZoomSensitivity;
    pState->dwSingleFingerPan = New.dwSingleFingerPan;

    SpiTouchpadUpdateActive();
    return TRUE;
}

static
BOOL
SpiCheckWinstaAccess(
    _In_ ACCESS_MASK DesiredAccess)
{
    PPROCESSINFO ppi;

    if (DesiredAccess & WINSTA_WRITEATTRIBUTES)
        return CheckWinstaAttributeAccess(DesiredAccess);

    ppi = PsGetCurrentProcessWin32Process();
    if (gpidLogon != PsGetCurrentProcessId() && !RtlAreAllAccessesGranted(ppi->amwinsta, DesiredAccess))
    {
        EngSetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }

    return TRUE;
}

static
BOOL
SpiProbeParam(
    _In_ PVOID pvParam,
    _In_ ULONG cbSize,
    _In_ BOOL bWrite,
    _In_ FLONG fl)
{
    NTSTATUS Status = STATUS_SUCCESS;

    if (!(fl & SPIF_PROTECT))
        return TRUE;

    _SEH2_TRY
    {
        if (bWrite)
            ProbeForWrite(pvParam, cbSize, sizeof(DWORD));
        else
            ProbeForRead(pvParam, cbSize, sizeof(DWORD));
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (!NT_SUCCESS(Status))
    {
        SetLastNtError(Status);
        return FALSE;
    }

    return TRUE;
}

typedef union _SPI_POINTER_DEVICE_DATA
{
    DWORD adwValues[SPI_TOUCH_SLOTS];
    SPI_TOUCHPAD_STATE Touchpad;
    SPI_FLICK_MAP FlickMap;
    SPI_CUSTOM_FLICK CustomFlick;
} SPI_POINTER_DEVICE_DATA;

/* Get and set of the touch, pen, flick, prediction and touchpad structures */
static
UINT_PTR
SpiGetSetPointerDevice(
    _In_ UINT uiAction,
    _In_ UINT uiParam,
    _Inout_ PVOID pvParam,
    _In_ FLONG fl)
{
    SPI_POINTER_DEVICE_DATA Data;
    PDWORD pdwData = Data.adwValues;
    BOOL bGet = !(uiAction & 1);
    BOOL bChanged = FALSE;
    BOOL bResult = TRUE;
    PCWSTR pwszKey = NULL;
    ULONG cbData;

    RtlZeroMemory(&Data, sizeof(Data));

    /* Sizes are checked before anything else */
    switch (uiAction)
    {
        case SPIP_GETTOUCHSETTINGS:
        case SPIP_SETTOUCHSETTINGS:
            cbData = SPI_TOUCH_SLOTS * sizeof(DWORD);
            break;

        case SPIP_GETPENSETTINGS:
        case SPIP_SETPENSETTINGS:
            cbData = SPI_PEN_SETTINGS * sizeof(DWORD);
            break;

        case SPIP_GETPENMODESETTINGS:
        case SPIP_SETPENMODESETTINGS:
            cbData = SPI_PENMODE_SETTINGS * sizeof(DWORD);
            break;

        case SPIP_GETFLICKMAP:
        case SPIP_SETFLICKMAP:
            cbData = sizeof(Data.FlickMap);
            break;

        case SPIP_GETCUSTOMFLICK:
        case SPIP_SETCUSTOMFLICK:
            cbData = sizeof(Data.CustomFlick);
            break;

        case SPI_GETTOUCHPREDICTIONPARAMETERS:
        case SPI_SETTOUCHPREDICTIONPARAMETERS:
            cbData = SPI_PREDICTION_SLOTS * sizeof(DWORD);
            break;

        case SPI_GETTOUCHPADPARAMETERS:
        case SPI_SETTOUCHPADPARAMETERS:
            if (!SpiProbeParam(pvParam, sizeof(DWORD), FALSE, fl) ||
                !SpiMemCopy(&Data.Touchpad.dwVersion, pvParam, sizeof(DWORD), fl & SPIF_PROTECT))
            {
                return 0;
            }
            cbData = SpiTouchpadParamSize(Data.Touchpad.dwVersion);
            if (cbData == 0 || uiParam < cbData)
            {
                EngSetLastError(ERROR_INVALID_PARAMETER);
                return 0;
            }
            break;

        default:
            EngSetLastError(ERROR_INVALID_PARAMETER);
            return 0;
    }

    /* The prediction set and the touchpad actions take any uiParam that fits */
    if (uiAction != SPI_SETTOUCHPREDICTIONPARAMETERS &&
        uiAction != SPI_GETTOUCHPADPARAMETERS &&
        uiAction != SPI_SETTOUCHPADPARAMETERS &&
        uiParam != cbData)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }

    /* A get only reads the first DWORD, but the custom flick one reads the action it is asked about */
    if (!SpiProbeParam(pvParam, cbData, bGet, fl) ||
        !SpiMemCopy(&Data,
                    pvParam,
                    (bGet && uiAction != SPIP_GETCUSTOMFLICK) ? sizeof(DWORD) : cbData,
                    fl & SPIF_PROTECT))
    {
        return 0;
    }

    if (uiAction == SPIP_SETCUSTOMFLICK && Data.CustomFlick.cbFriendlyName > MAX_PATH)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }

    /* The pen, flick and prediction actions check the window station, the touch and touchpad ones do not */
    if (uiAction >= SPIP_GETPENSETTINGS &&
        uiAction <= SPI_SETTOUCHPREDICTIONPARAMETERS &&
        !SpiCheckWinstaAccess(WINSTA_READATTRIBUTES))
    {
        return 0;
    }

    switch (uiAction)
    {
        case SPIP_GETTOUCHSETTINGS:
            SpiTouchRead(pdwData);
            break;

        case SPIP_SETTOUCHSETTINGS:
            bResult = bChanged = SpiTouchWrite(pdwData, fl);
            pwszKey = KEY_WISP_TOUCH;
            break;

        case SPIP_GETPENSETTINGS:
            SpiPenRead(pdwData);
            break;

        case SPIP_SETPENSETTINGS:
            bChanged = SpiDevSetWrite(KEY_WISP_PEN, gaPenSettings, pdwData, SPI_PEN_SETTINGS, &gbPenLoaded, fl);
            pwszKey = KEY_WISP_PEN;
            break;

        case SPIP_GETPENMODESETTINGS:
            SpiPenModeRead(pdwData);
            break;

        case SPIP_SETPENMODESETTINGS:
            bChanged = SpiDevSetWrite(KEY_WISP_PEN,
                                      gaPenModeSettings,
                                      pdwData,
                                      SPI_PENMODE_SETTINGS,
                                      &gbPenModeLoaded,
                                      fl);
            pwszKey = KEY_WISP_PEN;
            break;

        case SPIP_GETFLICKMAP:
            bResult = SpiFlickMapRead(&Data.FlickMap);
            break;

        case SPIP_SETFLICKMAP:
            bChanged = SpiFlickMapWrite(&Data.FlickMap, fl);
            pwszKey = L"";
            break;

        case SPIP_GETCUSTOMFLICK:
            bResult = SpiCustomFlickRead(&Data.CustomFlick);
            break;

        case SPIP_SETCUSTOMFLICK:
            bChanged = SpiCustomFlickWrite(&Data.CustomFlick);
            pwszKey = L"";
            break;

        case SPI_GETTOUCHPREDICTIONPARAMETERS:
            bResult = SpiPredictionRead(pdwData);
            break;

        case SPI_SETTOUCHPREDICTIONPARAMETERS:
            bChanged = SpiPredictionWrite(pdwData, fl);
            pwszKey = KEY_TOUCHPREDICTION;
            break;

        case SPI_GETTOUCHPADPARAMETERS:
            SpiTouchpadRead(&Data.Touchpad);
            break;

        case SPI_SETTOUCHPADPARAMETERS:
            bResult = bChanged = SpiTouchpadWrite(&Data.Touchpad, fl);
            pwszKey = KEY_PRECISIONTOUCHPAD;
            break;
    }

    /* A get hands the buffer back even when it failed */
    if (bGet)
        return SpiMemCopy(pvParam, &Data, cbData, fl & SPIF_PROTECT) ? bResult : 0;

    return bChanged ? (UINT_PTR)pwszKey : bResult;
}

/* Get and set of the visualization values under Control Panel\Cursors */
static
UINT_PTR
SpiGetSetCursorsDWord(
    _Inout_ PDWORD pdwData,
    _In_ UINT uiParam,
    _Inout_ PVOID pvParam,
    _In_z_ PCWSTR pwszValue,
    _In_ BOOL bGet,
    _In_ ACCESS_MASK DesiredAccess,
    _In_ FLONG fl)
{
    DWORD dwValue = PtrToUlong(pvParam);

    if (uiParam != 0)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }

    if (DesiredAccess && !SpiCheckWinstaAccess(DesiredAccess))
        return 0;

    if (bGet)
    {
        if (!SpiProbeParam(pvParam, sizeof(*pdwData), TRUE, fl))
            return 0;

        return SpiMemCopy(pvParam, pdwData, sizeof(*pdwData), fl & SPIF_PROTECT);
    }

    if (fl & SPIF_UPDATEINIFILE)
    {
        if (!RegWriteUserSetting(KEY_CURSORS, pwszValue, REG_DWORD, &dwValue, sizeof(dwValue)))
            return 0;

        *pdwData = dwValue;
        return (UINT_PTR)KEY_CURSORS;
    }

    *pdwData = dwValue;
    return 1;
}

static
UINT_PTR
SpiGetSet(UINT uiAction, UINT uiParam, PVOID pvParam, FLONG fl)
{
    switch (uiAction)
    {
        case SPI_GETBEEP:
            return SpiGetInt(pvParam, &gspv.bBeep, fl);

        case SPI_SETBEEP:
            return SpiSetYesNo(&gspv.bBeep, uiParam, KEY_SOUND, VAL_BEEP, fl);

        case SPI_GETMOUSE:
            return SpiGet(pvParam, &gspv.caiMouse, 3 * sizeof(INT), fl);

        case SPI_SETMOUSE:
            if (!SpiSet(&gspv.caiMouse, pvParam, 3 * sizeof(INT), fl))
                return 0;
            if (fl & SPIF_UPDATEINIFILE)
            {
                SpiStoreSzInt(KEY_MOUSE, VAL_MOUSE1, gspv.caiMouse.FirstThreshold);
                SpiStoreSzInt(KEY_MOUSE, VAL_MOUSE2, gspv.caiMouse.SecondThreshold);
                SpiStoreSzInt(KEY_MOUSE, VAL_MOUSE3, gspv.caiMouse.Acceleration);
            }
            return (UINT_PTR)KEY_MOUSE;

        case SPI_GETBORDER:
            return SpiGetInt(pvParam, &gspv.ncm.iBorderWidth, fl);

        case SPI_SETBORDER:
            uiParam = max(uiParam, 1);
            return SpiSetInt(&gspv.ncm.iBorderWidth, uiParam, KEY_METRIC, VAL_BORDER, fl);

        case SPI_GETKEYBOARDSPEED:
            return SpiGetInt(pvParam, &gspv.dwKbdSpeed, fl);

        case SPI_SETKEYBOARDSPEED:
            if (!SpiSetInt(&gspv.dwKbdSpeed, uiParam, KEY_KBD, VAL_KBDSPD, fl))
                return 0;
            InterlockedOr(&gKeyboardFlags, KBD_UPDATE_TYPEMATIC);
            KeSetEvent(gKeyboardUpdatesEvent, IO_NO_INCREMENT, FALSE);
            return (UINT_PTR)KEY_KBD;

        case SPI_LANGDRIVER:
            ERR("SPI_LANGDRIVER is unimplemented\n");
            break;

        case SPI_GETSCREENSAVETIMEOUT:
            return SpiGetInt(pvParam, &gspv.iScrSaverTimeout, fl);

        case SPI_SETSCREENSAVETIMEOUT:
            return SpiSetInt(&gspv.iScrSaverTimeout, uiParam, KEY_DESKTOP, VAL_SCRTO, fl);

        case SPI_GETSCREENSAVEACTIVE:
            return SpiGetInt(pvParam, &gspv.bScrSaverActive, fl);

        case SPI_SETSCREENSAVEACTIVE:
            return SpiSetInt(&gspv.bScrSaverActive, uiParam, KEY_DESKTOP, VAL_SCRACT, fl);

        case SPI_GETGRIDGRANULARITY:
            return SpiGetInt(pvParam, &gspv.uiGridGranularity, fl);

        case SPI_SETGRIDGRANULARITY:
            return SpiSetInt(&gspv.uiGridGranularity, uiParam, KEY_DESKTOP, VAL_GRID, fl);

        case SPI_GETDESKWALLPAPER:
            uiParam = min(uiParam, gspv.ustrWallpaper.Length / sizeof(WCHAR) + 1);
            return SpiGet(pvParam, gspv.awcWallpaper, uiParam * sizeof(WCHAR), fl);

        case SPI_SETDESKWALLPAPER:
            return SpiSetWallpaper(pvParam, fl);

        case SPI_SETDESKPATTERN:
            ERR("SPI_SETDESKPATTERN is unimplemented\n");
            break;

        case SPI_GETKEYBOARDDELAY:
            return SpiGetInt(pvParam, &gspv.iKbdDelay, fl);

        case SPI_SETKEYBOARDDELAY:
            if (!SpiSetInt(&gspv.iKbdDelay, uiParam, KEY_KBD, VAL_KBDDELAY, fl))
                return 0;
            InterlockedOr(&gKeyboardFlags, KBD_UPDATE_TYPEMATIC);
            KeSetEvent(gKeyboardUpdatesEvent, IO_NO_INCREMENT, FALSE);
            return (UINT_PTR)KEY_KBD;

        case SPI_ICONHORIZONTALSPACING:
            if (pvParam)
            {
                return SpiGetInt(pvParam, &gspv.im.iHorzSpacing, fl);
            }
            uiParam = max(uiParam, 32);
            return SpiSetMetric(&gspv.im.iHorzSpacing, uiParam, VAL_ICONSPC, fl);

        case SPI_ICONVERTICALSPACING:
            if (pvParam)
            {
                return SpiGetInt(pvParam, &gspv.im.iVertSpacing, fl);
            }
            uiParam = max(uiParam, 32);
            return SpiSetMetric(&gspv.im.iVertSpacing, uiParam, VAL_ICONVSPC, fl);

        case SPI_GETICONTITLEWRAP:
            return SpiGetInt(pvParam, &gspv.im.iTitleWrap, fl);

        case SPI_SETICONTITLEWRAP:
            return SpiSetInt(&gspv.im.iTitleWrap, uiParam, KEY_METRIC, VAL_ITWRAP, fl);

        case SPI_GETMENUDROPALIGNMENT:
            return SpiGetInt(pvParam, &gspv.bMenuDropAlign, fl);

        case SPI_SETMENUDROPALIGNMENT:
            return SpiSetBool(&gspv.bMenuDropAlign, uiParam, KEY_MDALIGN, VAL_MDALIGN, fl);

        case SPI_SETDOUBLECLKWIDTH:
            return SpiSetInt(&gspv.iDblClickWidth, uiParam, KEY_MOUSE, VAL_DBLCLKWIDTH, fl);

        case SPI_SETDOUBLECLKHEIGHT:
            return SpiSetInt(&gspv.iDblClickHeight, uiParam, KEY_MOUSE, VAL_DBLCLKHEIGHT, fl);

        case SPI_GETICONTITLELOGFONT:
        {
            LOGFONTW lf = gspv.im.lfFont;
            if (SpiIsCallerVirtualized())
                SpiVirtualizeFont(&lf);
            return SpiGet(pvParam, &lf, sizeof(LOGFONTW), fl);
        }

        case SPI_SETICONTITLELOGFONT:
            if (!SpiSet(&gspv.im.lfFont, pvParam, sizeof(LOGFONTW), fl))
                return 0;
            if (fl & SPIF_UPDATEINIFILE)
            {
                SpiStoreFont(L"IconFont", &gspv.im.lfFont);
            }
            return (UINT_PTR)KEY_METRIC;

        case SPI_SETDOUBLECLICKTIME:
            return SpiSetInt(&gspv.iDblClickTime, uiParam, KEY_MOUSE, VAL_DBLCLKTIME, fl);

        case SPI_SETMOUSEBUTTONSWAP:
            return SpiSetInt(&gspv.bMouseBtnSwap, uiParam, KEY_MOUSE, VAL_SWAP, fl);

        case SPI_GETFASTTASKSWITCH:
            return SpiGetInt(pvParam, &gspv.bFastTaskSwitch, fl);

        case SPI_SETFASTTASKSWITCH:
            /* According to Winetest this one is unimplemented */
            return 1;

        case SPI_GETDRAGFULLWINDOWS:
            return SpiGetInt(pvParam, &gspv.bDragFullWindows, fl);

        case SPI_SETDRAGFULLWINDOWS:
            return SpiSetInt(&gspv.bDragFullWindows, uiParam, KEY_DESKTOP, VAL_DRAG, fl);

        case SPI_GETNONCLIENTMETRICS:
        {
            NONCLIENTMETRICSW ncm = gspv.ncm;
            if (SpiIsCallerVirtualized())
                SpiVirtualizeNonClientMetrics(&ncm);
            return SpiGet(pvParam, &ncm, sizeof(NONCLIENTMETRICSW), fl);
        }

        case SPI_SETNONCLIENTMETRICS:
        {
            LPNONCLIENTMETRICSW metrics = (LPNONCLIENTMETRICSW)pvParam;

            /* Fixup user's structure size */
            metrics->cbSize = sizeof(NONCLIENTMETRICSW);

            if (!SpiSet(&gspv.ncm, metrics, sizeof(NONCLIENTMETRICSW), fl))
                return 0;
            MenuUpdateFonts();

            if (fl & SPIF_UPDATEINIFILE)
            {
                SpiStoreMetric(VAL_BORDER, gspv.ncm.iBorderWidth);
                SpiStoreMetric(L"ScrollWidth", gspv.ncm.iScrollWidth);
                SpiStoreMetric(L"ScrollHeight", gspv.ncm.iScrollHeight);
                SpiStoreMetric(L"CaptionWidth", gspv.ncm.iCaptionWidth);
                SpiStoreMetric(L"CaptionHeight", gspv.ncm.iCaptionHeight);
                SpiStoreMetric(L"SmCaptionWidth", gspv.ncm.iSmCaptionWidth);
                SpiStoreMetric(L"SmCaptionHeight", gspv.ncm.iSmCaptionHeight);
                SpiStoreMetric(L"MenuWidth", gspv.ncm.iMenuWidth);
                SpiStoreMetric(L"MenuHeight", gspv.ncm.iMenuHeight);
#if (WINVER >= 0x0600)
                SpiStoreMetric(L"PaddedBorderWidth", gspv.ncm.iPaddedBorderWidth);
#endif
                SpiStoreFont(L"CaptionFont", &gspv.ncm.lfCaptionFont);
                SpiStoreFont(L"SmCaptionFont", &gspv.ncm.lfSmCaptionFont);
                SpiStoreFont(L"MenuFont", &gspv.ncm.lfMenuFont);
                SpiStoreFont(L"StatusFont", &gspv.ncm.lfStatusFont);
                SpiStoreFont(L"MessageFont", &gspv.ncm.lfMessageFont);
            }

            if(!SpiNotifyNCMetricsChanged())
                return 0;

            return (UINT_PTR)KEY_METRIC;
        }

        case SPI_GETMINIMIZEDMETRICS:
        {
            MINIMIZEDMETRICS mm = gspv.mm;
            if (SpiIsCallerVirtualized())
            {
                mm.iWidth = UserDpiToVirtual(mm.iWidth);
                mm.iHorzGap = UserDpiToVirtual(mm.iHorzGap);
                mm.iVertGap = UserDpiToVirtual(mm.iVertGap);
            }
            return SpiGet(pvParam, &mm, sizeof(MINIMIZEDMETRICS), fl);
        }

        case SPI_SETMINIMIZEDMETRICS:
        {
            LPMINIMIZEDMETRICS metrics = (LPMINIMIZEDMETRICS)pvParam;

            /* Fixup user's structure size */
            metrics->cbSize = sizeof(MINIMIZEDMETRICS);

            if (!SpiSet(&gspv.mm, metrics, sizeof(MINIMIZEDMETRICS), fl))
                return 0;

            gspv.mm.iWidth = max(0, gspv.mm.iWidth);
            gspv.mm.iHorzGap = max(0, gspv.mm.iHorzGap);
            gspv.mm.iVertGap = max(0, gspv.mm.iVertGap);
            gspv.mm.iArrange = gspv.mm.iArrange & 0xf;

            if (fl & SPIF_UPDATEINIFILE)
            {
                SpiStoreMetric(L"MinWidth", gspv.mm.iWidth);
                SpiStoreMetric(L"MinHorzGap", gspv.mm.iHorzGap);
                SpiStoreMetric(L"MinVertGap", gspv.mm.iVertGap);
                SpiStoreMetric(L"MinArrange", gspv.mm.iArrange);
            }

            return (UINT_PTR)KEY_METRIC;
        }

        case SPI_GETICONMETRICS:
        {
            ICONMETRICSW im = gspv.im;
            if (SpiIsCallerVirtualized())
            {
                im.iHorzSpacing = UserDpiToVirtual(im.iHorzSpacing);
                im.iVertSpacing = UserDpiToVirtual(im.iVertSpacing);
                SpiVirtualizeFont(&im.lfFont);
            }
            return SpiGet(pvParam, &im, sizeof(ICONMETRICSW), fl);
        }

        case SPI_SETICONMETRICS:
        {
            LPICONMETRICSW metrics = (LPICONMETRICSW)pvParam;

            /* Fixup user's structure size */
            metrics->cbSize = sizeof(ICONMETRICSW);

            if (!SpiSet(&gspv.im, metrics, sizeof(ICONMETRICSW), fl))
                return 0;

            if (fl & SPIF_UPDATEINIFILE)
            {
                SpiStoreMetric(VAL_ICONSPC, gspv.im.iHorzSpacing);
                SpiStoreMetric(VAL_ICONVSPC, gspv.im.iVertSpacing);
                SpiStoreMetric(VAL_ITWRAP, gspv.im.iTitleWrap);
                SpiStoreFont(L"IconFont", &gspv.im.lfFont);
            }
            return (UINT_PTR)KEY_METRIC;
        }

        case SPI_GETWORKAREA:
        {
            PMONITOR pmonitor = UserGetPrimaryMonitor();
            RECT rcWork;

            if(!pmonitor)
                return 0;

            rcWork = pmonitor->rcWork;
            if (SpiIsCallerVirtualized())
                UserDpiRectToVirtual(&rcWork);
            return SpiGet(pvParam, &rcWork, sizeof(RECTL), fl);
        }

        case SPI_SETWORKAREA:
        {
            PMONITOR pmonitor;
            RECTL rcWorkArea, rcIntersect;

            if (!pvParam)
                return 0;

            RtlCopyMemory(&rcWorkArea, pvParam, sizeof(rcWorkArea));

            /* fail if empty */
            if (RECTL_bIsEmptyRect(&rcWorkArea))
                return 0;

            /* get the nearest monitor */
            pmonitor = UserMonitorFromRect(&rcWorkArea, MONITOR_DEFAULTTONEAREST);
            if (!pmonitor)
                return 0;

            /* fail unless work area is completely in monitor */
            if (!RECTL_bIntersectRect(&rcIntersect, &pmonitor->rcMonitor, &rcWorkArea) ||
                !RtlEqualMemory(&rcIntersect, &rcWorkArea, sizeof(rcIntersect)))
            {
                return 0;
            }

            if (!SpiSet(&pmonitor->rcWork, pvParam, sizeof(RECTL), fl))
                return 0;

            if (fl & SPIF_UPDATEINIFILE)
            {
                // FIXME: What to do?
            }
            return (UINT_PTR)KEY_DESKTOP;
        }

        case SPI_SETPENWINDOWS:
            ERR("SPI_SETPENWINDOWS is unimplemented\n");
            break;

        case SPI_GETFILTERKEYS:
        {
            LPFILTERKEYS FilterKeys = (LPFILTERKEYS)pvParam;

            if (uiParam != 0 && uiParam != sizeof(FILTERKEYS))
                return 0;

            if (!FilterKeys || FilterKeys->cbSize != sizeof(FILTERKEYS))
                return 0;

            return SpiGet(pvParam, &gspv.filterkeys, sizeof(FILTERKEYS), fl);
        }

        case SPI_SETFILTERKEYS:
        {
            LPFILTERKEYS FilterKeys = (LPFILTERKEYS)pvParam;

            if (uiParam != 0 && uiParam != sizeof(FILTERKEYS))
                return 0;

            if (!FilterKeys || FilterKeys->cbSize != sizeof(FILTERKEYS))
                return 0;

            if (!SpiSet(&gspv.filterkeys, pvParam, sizeof(FILTERKEYS), fl))
                return 0;

            if (fl & SPIF_UPDATEINIFILE)
            {
                // FIXME: What to do?
            }
            return (UINT_PTR)KEY_DESKTOP;
        }

        case SPI_GETTOGGLEKEYS:
        {
            LPTOGGLEKEYS ToggleKeys = (LPTOGGLEKEYS)pvParam;

            if (uiParam != 0 && uiParam != sizeof(TOGGLEKEYS))
                return 0;

            if (!ToggleKeys || ToggleKeys->cbSize != sizeof(TOGGLEKEYS))
                return 0;

            return SpiGet(pvParam, &gspv.togglekeys, sizeof(TOGGLEKEYS), fl);
        }

        case SPI_SETTOGGLEKEYS:
        {
            LPTOGGLEKEYS ToggleKeys = (LPTOGGLEKEYS)pvParam;

            if (uiParam != 0 && uiParam != sizeof(TOGGLEKEYS))
                return 0;

            if (!ToggleKeys || ToggleKeys->cbSize != sizeof(TOGGLEKEYS))
                return 0;

            if (!SpiSet(&gspv.togglekeys, pvParam, sizeof(TOGGLEKEYS), fl))
                return 0;

            if (fl & SPIF_UPDATEINIFILE)
            {
                // FIXME: What to do?
            }
            return (UINT_PTR)KEY_DESKTOP;
        }

        case SPI_GETMOUSEKEYS:
        {
            LPMOUSEKEYS MouseKeys = (LPMOUSEKEYS)pvParam;

            if (uiParam != 0 && uiParam != sizeof(MOUSEKEYS))
                return 0;

            if (!MouseKeys || MouseKeys->cbSize != sizeof(MOUSEKEYS))
                return 0;

            return SpiGet(pvParam, &gspv.mousekeys, sizeof(MOUSEKEYS), fl);
        }

        case SPI_SETMOUSEKEYS:
        {
            LPMOUSEKEYS MouseKeys = (LPMOUSEKEYS)pvParam;

            if (uiParam != 0 && uiParam != sizeof(MOUSEKEYS))
                return 0;

            if (!MouseKeys || MouseKeys->cbSize != sizeof(MOUSEKEYS))
                return 0;

            if (!SpiSet(&gspv.mousekeys, pvParam, sizeof(MOUSEKEYS), fl))
                return 0;

            if (fl & SPIF_UPDATEINIFILE)
            {
                SpiStoreSzInt(KEY_MOUSEKEYS, VAL_MOUSEKEYS_FLAGS, gspv.mousekeys.dwFlags);
                SpiStoreSzInt(KEY_MOUSEKEYS, VAL_MOUSEKEYS_MAX, gspv.mousekeys.iMaxSpeed);
                SpiStoreSzInt(KEY_MOUSEKEYS, VAL_MOUSEKEYS_TIMETOMAX, gspv.mousekeys.iTimeToMaxSpeed);
            }
            return (UINT_PTR)KEY_DESKTOP;
        }

        case SPI_GETSHOWSOUNDS:
            return SpiGetInt(pvParam, &gspv.bShowSounds, fl);

        case SPI_SETSHOWSOUNDS:
            return SpiSetBool(&gspv.bShowSounds, uiParam, KEY_SHOWSNDS, VAL_ON, fl);

        case SPI_GETSTICKYKEYS:
        {
            LPSTICKYKEYS StickyKeys = (LPSTICKYKEYS)pvParam;

            if (uiParam != 0 && uiParam != sizeof(STICKYKEYS))
                return 0;

            if (!StickyKeys || StickyKeys->cbSize != sizeof(STICKYKEYS))
                return 0;

            return SpiGetEx(pvParam, &gspv.stickykeys, sizeof(STICKYKEYS), fl);
        }

        case SPI_SETSTICKYKEYS:
        {
            LPSTICKYKEYS StickyKeys = (LPSTICKYKEYS)pvParam;

            if (uiParam != 0 && uiParam != sizeof(STICKYKEYS))
                return 0;

            if (!StickyKeys || StickyKeys->cbSize != sizeof(STICKYKEYS))
                return 0;

            if (!SpiSet(&gspv.stickykeys, pvParam, sizeof(STICKYKEYS), fl))
                return 0;

            if (fl & SPIF_UPDATEINIFILE)
            {
                // FIXME: What to do?
            }
            return (UINT_PTR)KEY_DESKTOP;
        }

        case SPI_GETACCESSTIMEOUT:
        {
            LPACCESSTIMEOUT AccessTimeout = (LPACCESSTIMEOUT)pvParam;

            if (uiParam != 0 && uiParam != sizeof(ACCESSTIMEOUT))
                return 0;

            if (!AccessTimeout || AccessTimeout->cbSize != sizeof(ACCESSTIMEOUT))
                return 0;

            return SpiGetEx(pvParam, &gspv.accesstimeout, sizeof(ACCESSTIMEOUT), fl);
        }

        case SPI_SETACCESSTIMEOUT:
        {
            LPACCESSTIMEOUT AccessTimeout = (LPACCESSTIMEOUT)pvParam;

            if (uiParam != 0 && uiParam != sizeof(ACCESSTIMEOUT))
            {
                return 0;
            }

            if (!AccessTimeout || AccessTimeout->cbSize != sizeof(ACCESSTIMEOUT))
            {
                return 0;
            }

            if (!SpiSet(&gspv.accesstimeout, pvParam, sizeof(ACCESSTIMEOUT), fl))
                return 0;

            if (fl & SPIF_UPDATEINIFILE)
            {
                // FIXME: What to do?
            }
            return (UINT_PTR)KEY_DESKTOP;
        }

        case SPI_GETSERIALKEYS:
        {
            LPSERIALKEYS SerialKeys = (LPSERIALKEYS)pvParam;

            if (uiParam != 0 && uiParam != sizeof(SERIALKEYS))
                return 0;

            if (!SerialKeys || SerialKeys->cbSize != sizeof(SERIALKEYS))
                return 0;

            return SpiGet(pvParam, &gspv.serialkeys, sizeof(SERIALKEYS), fl);
        }

        case SPI_SETSERIALKEYS:
        {
            LPSERIALKEYS SerialKeys = (LPSERIALKEYS)pvParam;

            if (uiParam != 0 && uiParam != sizeof(SERIALKEYS))
                return 0;

            if (!SerialKeys || SerialKeys->cbSize != sizeof(SERIALKEYS))
                return 0;

            if (!SpiSet(&gspv.serialkeys, pvParam, sizeof(SERIALKEYS), fl))
                return 0;

            if (fl & SPIF_UPDATEINIFILE)
            {
                // FIXME: What to do?
            }
            return (UINT_PTR)KEY_DESKTOP;
        }

        case SPI_GETSOUNDSENTRY:
        {
            LPSOUNDSENTRYW SoundsEntry = (LPSOUNDSENTRYW)pvParam;

            if (uiParam != 0 && uiParam != sizeof(SOUNDSENTRYW))
                return 0;

            if (!SoundsEntry || SoundsEntry->cbSize != sizeof(SOUNDSENTRYW))
                return 0;

            return SpiGet(pvParam, &gspv.soundsentry, sizeof(SOUNDSENTRYW), fl);
        }

        case SPI_SETSOUNDSENTRY:
        {
            LPSOUNDSENTRYW SoundsEntry = (LPSOUNDSENTRYW)pvParam;

            if (uiParam != 0 && uiParam != sizeof(SOUNDSENTRYW))
                return 0;

            if (!SoundsEntry || SoundsEntry->cbSize != sizeof(SOUNDSENTRYW))
                return 0;

            if (!SpiSet(&gspv.soundsentry, pvParam, sizeof(SOUNDSENTRYW), fl))
                return 0;

            if (fl & SPIF_UPDATEINIFILE)
            {
                // FIXME: What to do?
            }
            return (UINT_PTR)KEY_DESKTOP;
        }

        case SPI_GETHIGHCONTRAST:
        {
            LPHIGHCONTRASTW highcontrast = (LPHIGHCONTRASTW)pvParam;

            if (uiParam != 0 && uiParam != sizeof(HIGHCONTRASTW))
                return 0;

            if (!highcontrast || highcontrast->cbSize != sizeof(HIGHCONTRASTW))
                return 0;

            return SpiGet(pvParam, &gspv.highcontrast, sizeof(HIGHCONTRASTW), fl);
        }

        case SPI_SETHIGHCONTRAST:
        {
            LPHIGHCONTRASTW highcontrast = (LPHIGHCONTRASTW)pvParam;

            if (uiParam != 0 && uiParam != sizeof(HIGHCONTRASTW))
                return 0;

            if (!highcontrast || highcontrast->cbSize != sizeof(HIGHCONTRASTW))
                return 0;

            if (!SpiSet(&gspv.highcontrast, pvParam, sizeof(HIGHCONTRASTW), fl))
                return 0;

            if (fl & SPIF_UPDATEINIFILE)
            {
                // FIXME: What to do?
            }
            return (UINT_PTR)KEY_DESKTOP;
        }

        case SPI_GETKEYBOARDPREF:
            return SpiGetInt(pvParam, &gspv.bKbdPref, fl);

        case SPI_SETKEYBOARDPREF:
            return SpiSetBool(&gspv.bKbdPref, uiParam, KEY_KDBPREF, VAL_ON, fl);

        case SPI_GETSCREENREADER:
            return SpiGetInt(pvParam, &gspv.bScreenReader, fl);

        case SPI_SETSCREENREADER:
            return SpiSetBool(&gspv.bScreenReader, uiParam, KEY_SCRREAD, VAL_ON, fl);

        case SPI_GETANIMATION:
            return SpiGet(pvParam, &gspv.animationinfo, sizeof(ANIMATIONINFO), fl);

        case SPI_SETANIMATION:
            if (!SpiSet(&gspv.animationinfo, pvParam, sizeof(ANIMATIONINFO), fl))
                return 0;
            if (fl & SPIF_UPDATEINIFILE)
                SpiStoreSzInt(KEY_METRIC, L"MinAnimate", gspv.animationinfo.iMinAnimate);
            return (UINT_PTR)KEY_DESKTOP;

        case SPI_GETFONTSMOOTHING:
            return SpiGetInt(pvParam, &gspv.bFontSmoothing, fl);

        case SPI_SETFONTSMOOTHING:
            gspv.bFontSmoothing = !!uiParam;
            if (fl & SPIF_UPDATEINIFILE)
            {
                SpiStoreSzInt(KEY_DESKTOP, VAL_FONTSMOOTHING, gspv.bFontSmoothing ? 2 : 0);
            }
            return (UINT_PTR)KEY_DESKTOP;

        case SPI_SETDRAGWIDTH:
            return SpiSetInt(&gspv.iDragWidth, uiParam, KEY_DESKTOP, VAL_DRAGWIDTH, fl);

        case SPI_SETDRAGHEIGHT:
            return SpiSetInt(&gspv.iDragHeight, uiParam, KEY_DESKTOP, VAL_DRAGHEIGHT, fl);

        case SPI_SETHANDHELD:
            return SpiSetBool(&gspv.bHandHeld, uiParam, KEY_DESKTOP, L"HandHeld", fl);

        case SPI_GETLOWPOWERTIMEOUT:
            return SpiGetInt(pvParam, &gspv.iLowPwrTimeout, fl);

        case SPI_GETPOWEROFFTIMEOUT:
            return SpiGetInt(pvParam, &gspv.iPwrOffTimeout, fl);

        case SPI_SETLOWPOWERTIMEOUT:
            return SpiSetInt(&gspv.iLowPwrTimeout, uiParam, KEY_DESKTOP, L"LowPowerTimeOut", fl);

        case SPI_SETPOWEROFFTIMEOUT:
            return SpiSetInt(&gspv.iPwrOffTimeout, uiParam, KEY_DESKTOP, L"PowerOffTimeOut", fl);

        case SPI_GETLOWPOWERACTIVE:
            return SpiGetInt(pvParam, &gspv.bLowPwrActive, fl);

        case SPI_GETPOWEROFFACTIVE:
            return SpiGetInt(pvParam, &gspv.bPwrOffActive, fl);

        case SPI_SETLOWPOWERACTIVE:
            return SpiSetBool(&gspv.bLowPwrActive, uiParam, KEY_DESKTOP, L"LowPowerActive", fl);

        case SPI_SETPOWEROFFACTIVE:
            return SpiSetBool(&gspv.bPwrOffActive, uiParam, KEY_DESKTOP, L"PowerOffActive", fl);

        case SPI_SETCURSORS:
            ERR("SPI_SETCURSORS is unimplemented\n");
            break;

        case SPI_SETICONS:
            ERR("SPI_SETICONS is unimplemented\n");
            break;

        case SPI_GETDEFAULTINPUTLANG:
            if (!gspklBaseLayout)
                return FALSE;

            return SpiGet(pvParam, &gspklBaseLayout->hkl, sizeof(HKL), fl);

        case SPI_SETDEFAULTINPUTLANG:
        {
            HKL hkl;

            /* Note: SPIF_UPDATEINIFILE is not supported */
            if ((fl & SPIF_UPDATEINIFILE) || !SpiSet(&hkl, pvParam, sizeof(hkl), fl))
                return FALSE;

            return UserSetDefaultInputLang(hkl);
        }

        case SPI_SETLANGTOGGLE:
            gdwLayoutToggleKey = UserGetLanguageToggle(L"Layout Hotkey", 2);
            gdwLanguageToggleKey = UserGetLanguageToggle(L"Language Hotkey", 1);
            return gdwLanguageToggleKey;

        case SPI_GETWINDOWSEXTENSION:
            ERR("SPI_GETWINDOWSEXTENSION is unimplemented\n");
            break;

        case SPI_GETMOUSETRAILS:
            return SpiGetInt(pvParam, &gspv.iMouseTrails, fl);

        case SPI_SETMOUSETRAILS:
            return SpiSetInt(&gspv.iMouseTrails, uiParam, KEY_MOUSE, VAL_MOUSETRAILS, fl);

        case SPI_GETSNAPTODEFBUTTON:
            return SpiGetInt(pvParam, &gspv.bSnapToDefBtn, fl);

        case SPI_SETSNAPTODEFBUTTON:
            return SpiSetBool(&gspv.bSnapToDefBtn, uiParam, KEY_MOUSE, VAL_SNAPDEFBTN, fl);

        case SPI_GETMOUSEHOVERWIDTH:
            return SpiGetInt(pvParam, &gspv.iMouseHoverWidth, fl);

        case SPI_SETMOUSEHOVERWIDTH:
            return SpiSetInt(&gspv.iMouseHoverWidth, uiParam, KEY_MOUSE, VAL_HOVERWIDTH, fl);

        case SPI_GETMOUSEHOVERHEIGHT:
            return SpiGetInt(pvParam, &gspv.iMouseHoverHeight, fl);

        case SPI_SETMOUSEHOVERHEIGHT:
            return SpiSetInt(&gspv.iMouseHoverHeight, uiParam, KEY_MOUSE, VAL_HOVERHEIGHT, fl);

        case SPI_GETMOUSEHOVERTIME:
            return SpiGetInt(pvParam, &gspv.iMouseHoverTime, fl);

        case SPI_SETMOUSEHOVERTIME:
           /* See https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-systemparametersinfoa
            * copy text from it, if some agument why xp and 2003 behovir diffent
            * only if they do not have SP install
            * " Windows Server 2003 and Windows XP: The operating system does not
            *   enforce the use of USER_TIMER_MAXIMUM and USER_TIMER_MINIMUM until
            *   Windows Server 2003 SP1 and Windows XP SP2 "
            */
            return SpiSetInt(&gspv.iMouseHoverTime, uiParam, KEY_MOUSE, VAL_HOVERTIME, fl);

        case SPI_GETWHEELSCROLLLINES:
            return SpiGetInt(pvParam, &gspv.iWheelScrollLines, fl);

        case SPI_SETWHEELSCROLLLINES:
            return SpiSetInt(&gspv.iWheelScrollLines, uiParam, KEY_DESKTOP, VAL_SCRLLLINES, fl);

        case SPI_GETMENUSHOWDELAY:
            return SpiGetInt(pvParam, &gspv.dwMenuShowDelay, fl);

        case SPI_SETMENUSHOWDELAY:
            return SpiSetInt(&gspv.dwMenuShowDelay, uiParam, KEY_DESKTOP, L"MenuShowDelay", fl);

        case SPI_GETWHEELSCROLLCHARS:
            return SpiGetInt(pvParam, &gspv.uiWheelScrollChars, fl);

        case SPI_SETWHEELSCROLLCHARS:
            return SpiSetInt(&gspv.uiWheelScrollChars, uiParam, KEY_DESKTOP, VAL_SCRLLCHARS, fl);
        case SPI_GETSHOWIMEUI:
            return SpiGetInt(pvParam, &gspv.bShowImeUi, fl);

        case SPI_SETSHOWIMEUI:
            return SpiSetBool(&gspv.bShowImeUi, uiParam, KEY_DESKTOP, L"", fl);

        case SPI_GETMOUSESPEED:
            return SpiGetInt(pvParam, &gspv.iMouseSpeed, fl);

        case SPI_SETMOUSESPEED:
        {
            /* Allowed range is [1:20] */
            if ((INT_PTR)pvParam < 1 || (INT_PTR)pvParam > 20)
                return 0;
            else
                return SpiSetInt(&gspv.iMouseSpeed, (INT_PTR)pvParam, KEY_MOUSE, VAL_SENSITIVITY, fl);
        }

        case SPI_GETSCREENSAVERRUNNING:
            return SpiGetInt(pvParam, &gspv.bScrSaverRunning, fl);

        case SPI_SETSCREENSAVERRUNNING:
            // FIXME: also return value?
            return SpiSetBool(&gspv.bScrSaverRunning, uiParam, KEY_MOUSE, L"", fl);

#if(WINVER >= 0x0600)
        case SPI_GETAUDIODESCRIPTION:
            return SpiGet(pvParam, &gspv.audiodescription, sizeof(AUDIODESCRIPTION), fl);

        case SPI_SETAUDIODESCRIPTION:
            ERR("SPI_SETAUDIODESCRIPTION is unimplemented\n");
            break;

        case SPI_GETSCREENSAVESECURE:
            return SpiGetInt(pvParam, &gspv.bScrSaverSecure, fl);

        case SPI_SETSCREENSAVESECURE:
            return SpiSetBool(&gspv.bScrSaverSecure, uiParam, KEY_DESKTOP, L"ScreenSaverIsSecure", fl);
#endif

        case SPI_GETACTIVEWINDOWTRACKING:
            return SpiGetUserPref(UPM_ACTIVEWINDOWTRACKING, pvParam, fl);

        case SPI_SETACTIVEWINDOWTRACKING:
            return SpiSetUserPref(UPM_ACTIVEWINDOWTRACKING, pvParam, fl);

        case SPI_GETMENUANIMATION:
            return SpiGetUserPref(UPM_MENUANIMATION, pvParam, fl);

        case SPI_SETMENUANIMATION:
            return SpiSetUserPref(UPM_MENUANIMATION, pvParam, fl);

        case SPI_GETCOMBOBOXANIMATION:
            return SpiGetUserPref(UPM_COMBOBOXANIMATION, pvParam, fl);

        case SPI_SETCOMBOBOXANIMATION:
            return SpiSetUserPref(UPM_COMBOBOXANIMATION, pvParam, fl);

        case SPI_GETLISTBOXSMOOTHSCROLLING:
            return SpiGetUserPref(UPM_LISTBOXSMOOTHSCROLLING, pvParam, fl);

        case SPI_SETLISTBOXSMOOTHSCROLLING:
            return SpiSetUserPref(UPM_LISTBOXSMOOTHSCROLLING, pvParam, fl);

        case SPI_GETGRADIENTCAPTIONS:
        {
            if (NtGdiGetDeviceCaps(ScreenDeviceContext, BITSPIXEL) <= 8)
            {
                INT iValue = 0;
                return SpiGetInt(pvParam, &iValue, fl);
            }
            else
            {
                return SpiGetUserPref(UPM_GRADIENTCAPTIONS, pvParam, fl);
            }
        }

        case SPI_SETGRADIENTCAPTIONS:
            return SpiSetUserPref(UPM_GRADIENTCAPTIONS, pvParam, fl);

        case SPI_GETKEYBOARDCUES:
            return SpiGetUserPref(UPM_KEYBOARDCUES, pvParam, fl);

        case SPI_SETKEYBOARDCUES:
            return SpiSetUserPref(UPM_KEYBOARDCUES, pvParam, fl);

        case SPI_GETACTIVEWNDTRKZORDER:
            return SpiGetUserPref(UPM_ACTIVEWNDTRKZORDER, pvParam, fl);

        case SPI_SETACTIVEWNDTRKZORDER:
            return SpiSetUserPref(UPM_ACTIVEWNDTRKZORDER, pvParam, fl);

        case SPI_GETHOTTRACKING:
            return SpiGetUserPref(UPM_HOTTRACKING, pvParam, fl);

        case SPI_SETHOTTRACKING:
            return SpiSetUserPref(UPM_HOTTRACKING, pvParam, fl);

        case SPI_GETMENUFADE:
            return SpiGetUserPref(UPM_MENUFADE, pvParam, fl);

        case SPI_SETMENUFADE:
            return SpiSetUserPref(UPM_MENUFADE, pvParam, fl);

        case SPI_GETSELECTIONFADE:
            return SpiGetUserPref(UPM_SELECTIONFADE, pvParam, fl);

        case SPI_SETSELECTIONFADE:
            return SpiSetUserPref(UPM_SELECTIONFADE, pvParam, fl);

        case SPI_GETTOOLTIPANIMATION:
            return SpiGetUserPref(UPM_TOOLTIPANIMATION, pvParam, fl);

        case SPI_SETTOOLTIPANIMATION:
            return SpiSetUserPref(UPM_TOOLTIPANIMATION, pvParam, fl);

        case SPI_GETTOOLTIPFADE:
            return SpiGetUserPref(UPM_TOOLTIPFADE, pvParam, fl);

        case SPI_SETTOOLTIPFADE:
            return SpiSetUserPref(UPM_TOOLTIPFADE, pvParam, fl);

        case SPI_GETCURSORSHADOW:
            return SpiGetUserPref(UPM_CURSORSHADOW, pvParam, fl);

        case SPI_SETCURSORSHADOW:
            gspv.bMouseCursorShadow = PtrToUlong(pvParam);
            return SpiSetUserPref(UPM_CURSORSHADOW, pvParam, fl);

        case SPI_GETUIEFFECTS:
            return SpiGetUserPref(UPM_UIEFFECTS, pvParam, fl);

        case SPI_SETUIEFFECTS:
            return SpiSetUserPref(UPM_UIEFFECTS, pvParam, fl);

        case SPI_GETMOUSESONAR:
            return SpiGetInt(pvParam, &gspv.bMouseSonar, fl);

        case SPI_SETMOUSESONAR:
            return SpiSetBool(&gspv.bMouseSonar, uiParam, KEY_MOUSE, L"", fl);

        case SPI_GETMOUSECLICKLOCK:
            return SpiGetUserPref(UPM_CLICKLOCK, pvParam, fl);

        case SPI_SETMOUSECLICKLOCK:
            gspv.bMouseClickLock = PtrToUlong(pvParam);
            return SpiSetUserPref(UPM_CLICKLOCK, pvParam, fl);

        case SPI_GETMOUSEVANISH:
            return SpiGetInt(pvParam, &gspv.bMouseVanish, fl);

        case SPI_SETMOUSEVANISH:
            return SpiSetBool(&gspv.bMouseVanish, uiParam, KEY_MOUSE, L"", fl);

        case SPI_GETFLATMENU:
            return SpiGetUserPref(UPM_FLATMENU, pvParam, fl);

        case SPI_SETFLATMENU:
            return SpiSetUserPref(UPM_FLATMENU, pvParam, fl);

        case SPI_GETDROPSHADOW:
            return SpiGetUserPref(UPM_DROPSHADOW, pvParam, fl);

        case SPI_SETDROPSHADOW:
            return SpiSetUserPref(UPM_DROPSHADOW, pvParam, fl);

        case SPI_GETBLOCKSENDINPUTRESETS:
            return SpiGetInt(pvParam, &gspv.bBlockSendInputResets, fl);

        case SPI_SETBLOCKSENDINPUTRESETS:
            return SpiSetBool(&gspv.bBlockSendInputResets, uiParam, KEY_MOUSE, L"", fl);

        case SPI_GETDISABLEOVERLAPPEDCONTENT:
            return SpiGetInt(pvParam, &gspv.bDisableOverlappedContent, fl);

        case SPI_SETDISABLEOVERLAPPEDCONTENT:
            return SpiSetBool(&gspv.bDisableOverlappedContent, uiParam, KEY_MOUSE, L"", fl);

        case SPI_GETCLIENTAREAANIMATION:
            return SpiGetInt(pvParam, &gspv.bClientAreaAnimation, fl);

        case SPI_SETCLIENTAREAANIMATION:
            return SpiSetBool(&gspv.bClientAreaAnimation, uiParam, KEY_MOUSE, L"", fl);

        case SPI_GETCLEARTYPE:
            return SpiGetInt(pvParam, &gspv.bClearType, fl);

        case SPI_SETCLEARTYPE:
            return SpiSetBool(&gspv.bClearType, uiParam, KEY_MOUSE, L"", fl);

        case SPI_GETSPEECHRECOGNITION:
            return SpiGetInt(pvParam, &gspv.bSpeechRecognition, fl);

        case SPI_SETSPEECHRECOGNITION:
            return SpiSetBool(&gspv.bSpeechRecognition, uiParam, KEY_MOUSE, L"", fl);

        case SPI_GETFOREGROUNDLOCKTIMEOUT:
            return SpiGetInt(pvParam, &gspv.dwForegroundLockTimeout, fl);

        case SPI_SETFOREGROUNDLOCKTIMEOUT:
            return SpiSetInt(&gspv.dwForegroundLockTimeout, uiParam, KEY_MOUSE, L"", fl);

        case SPI_GETACTIVEWNDTRKTIMEOUT:
            return SpiGetInt(pvParam, &gspv.dwActiveTrackingTimeout, fl);

        case SPI_SETACTIVEWNDTRKTIMEOUT:
            return SpiSetInt(&gspv.dwActiveTrackingTimeout, uiParam, KEY_MOUSE, L"", fl);

        case SPI_GETFOREGROUNDFLASHCOUNT:
            return SpiGetInt(pvParam, &gspv.dwForegroundFlashCount, fl);

        case SPI_SETFOREGROUNDFLASHCOUNT:
            return SpiSetInt(&gspv.dwForegroundFlashCount, uiParam, KEY_MOUSE, L"", fl);

        case SPI_GETCARETWIDTH:
            return SpiGetInt(pvParam, &gspv.dwCaretWidth, fl);

        case SPI_SETCARETWIDTH:
            return SpiSetDWord(&gspv.dwCaretWidth, PtrToUlong(pvParam), KEY_DESKTOP, VAL_CARETWIDTH, fl);

        case SPI_GETMOUSECLICKLOCKTIME:
            return SpiGetInt(pvParam, &gspv.dwMouseClickLockTime, fl);

        case SPI_SETMOUSECLICKLOCKTIME:
            return SpiSetDWord(&gspv.dwMouseClickLockTime, uiParam, KEY_DESKTOP, VAL_CLICKLOCKTIME, fl);

        case SPI_GETFONTSMOOTHINGTYPE:
            return SpiGetInt(pvParam, &gspv.uiFontSmoothingType, fl);

        case SPI_SETFONTSMOOTHINGTYPE:
            return SpiSetDWord(&gspv.uiFontSmoothingType, PtrToUlong(pvParam), KEY_DESKTOP, VAL_FONTSMOOTHINGTYPE, fl);

        case SPI_GETFONTSMOOTHINGCONTRAST:
            return SpiGetInt(pvParam, &gspv.uiFontSmoothingContrast, fl);

        case SPI_SETFONTSMOOTHINGCONTRAST:
            return SpiSetDWord(&gspv.uiFontSmoothingContrast, PtrToUlong(pvParam), KEY_DESKTOP, VAL_FONTSMOOTHINGCONTRAST, fl);

        case SPI_GETFOCUSBORDERWIDTH:
            return SpiGetInt(pvParam, &gspv.uiFocusBorderWidth, fl);

        case SPI_SETFOCUSBORDERWIDTH:
            return SpiSetInt(&gspv.uiFocusBorderWidth, uiParam, KEY_MOUSE, L"", fl);

        case SPI_GETFOCUSBORDERHEIGHT:
            return SpiGetInt(pvParam, &gspv.uiFocusBorderHeight, fl);

        case SPI_SETFOCUSBORDERHEIGHT:
            return SpiSetInt(&gspv.uiFocusBorderHeight, uiParam, KEY_MOUSE, L"", fl);

        case SPI_GETFONTSMOOTHINGORIENTATION:
            return SpiGetInt(pvParam, &gspv.uiFontSmoothingOrientation, fl);

        case SPI_SETFONTSMOOTHINGORIENTATION:
            return SpiSetDWord(&gspv.uiFontSmoothingOrientation, PtrToUlong(pvParam), KEY_DESKTOP, VAL_FONTSMOOTHINGORIENTATION, fl);

        case SPI_GETMESSAGEDURATION:
            return SpiGetInt(pvParam, &gspv.ulMessageDuration, fl);

        case SPI_SETMESSAGEDURATION:
            return SpiSetDWord(&gspv.ulMessageDuration, PtrToUlong(pvParam), KEY_ACCESSIBILITY, VAL_MESSAGEDURATION, fl);

        case SPI_GETWINARRANGING:
            return SpiGetInt(pvParam, &g_bWindowSnapEnabled, fl);
        case SPI_SETWINARRANGING:
            return SpiSetInt(&g_bWindowSnapEnabled, uiParam, KEY_DESKTOP, VAL_SNAP_ENABLED, fl);

        case SPI_GETDOCKMOVING:
            return SpiGetInt(pvParam, &gspv.bDockMoving, fl);
        case SPI_SETDOCKMOVING:
            return SpiSetInt(&gspv.bDockMoving, uiParam, KEY_DESKTOP, VAL_SNAP_DOCKMOVING, fl);

        case SPIP_GETTOUCHSETTINGS:
        case SPIP_SETTOUCHSETTINGS:
        case SPIP_GETPENSETTINGS:
        case SPIP_SETPENSETTINGS:
        case SPIP_GETPENMODESETTINGS:
        case SPIP_SETPENMODESETTINGS:
        case SPIP_GETFLICKMAP:
        case SPIP_SETFLICKMAP:
        case SPIP_GETCUSTOMFLICK:
        case SPIP_SETCUSTOMFLICK:
        case SPI_GETTOUCHPREDICTIONPARAMETERS:
        case SPI_SETTOUCHPREDICTIONPARAMETERS:
        case SPI_GETTOUCHPADPARAMETERS:
        case SPI_SETTOUCHPADPARAMETERS:
            return SpiGetSetPointerDevice(uiAction, uiParam, pvParam, fl);

        case SPI_GETGESTUREVISUALIZATION:
            return SpiGetSetCursorsDWord(&gspv.dwGestureVisualization, uiParam, pvParam, VAL_GESTUREVIS, TRUE, WINSTA_READATTRIBUTES, fl);
        case SPI_SETGESTUREVISUALIZATION:
            return SpiGetSetCursorsDWord(&gspv.dwGestureVisualization, uiParam, pvParam, VAL_GESTUREVIS, FALSE, WINSTA_WRITEATTRIBUTES, fl);

        case SPI_GETCONTACTVISUALIZATION:
            return SpiGetSetCursorsDWord(&gspv.dwContactVisualization, uiParam, pvParam, VAL_CONTACTVIS, TRUE, 0, fl);
        case SPI_SETCONTACTVISUALIZATION:
            return SpiGetSetCursorsDWord(&gspv.dwContactVisualization, uiParam, pvParam, VAL_CONTACTVIS, FALSE, 0, fl);

        /* Kept for the session only */
        case SPI_GETCONTACTMODIFIERKEYS:
            return SpiGetInt(pvParam, &gspv.dwContactModifierKeys, fl);
        case SPI_SETCONTACTMODIFIERKEYS:
            gspv.dwContactModifierKeys = (PtrToUlong(pvParam) != 0);
            return 1;

        case SPI_GETPENVISUALIZATION:
            return SpiGetSetCursorsDWord(&gspv.dwPenVisualization, uiParam, pvParam, VAL_PENVIS, TRUE, 0, fl);
        case SPI_SETPENVISUALIZATION:
            return SpiGetSetCursorsDWord(&gspv.dwPenVisualization, uiParam, pvParam, VAL_PENVIS, FALSE, 0, fl);

        /* The following are undocumented, but valid SPI values */
        case 0x1010:
        case 0x1011:
        case 0x1028:
        case 0x1029:
        case 0x102A:
        case 0x102B:
        case 0x102C:
        case 0x102D:
        case 0x102E:
        case 0x102F:
        case 0x1030:
        case 0x1031:
        case 0x1032:
        case 0x1033:
        case 0x1034:
        case 0x1035:
        case 0x1036:
        case 0x1037:
        case 0x1038:
        case 0x1039:
        case 0x103A:
        case 0x103B:
        case 0x103C:
        case 0x103D:
            ERR("Undocumented SPI value %x is unimplemented\n", uiAction);
            break;

        default:
            ERR("Invalid SPI value: %u\n", uiAction);
            EngSetLastError(ERROR_INVALID_PARAMETER);
            return 0;
    }

    return 0;
}

static BOOL
SpiGetSetProbeBuffer(UINT uiAction, UINT uiParam, PVOID pvParam)
{
    BOOL bToUser = TRUE;
    ULONG cbSize = 0;

    switch (uiAction)
    {
        case SPI_GETBEEP:
        case SPI_GETBORDER:
        case SPI_GETKEYBOARDSPEED:
        case SPI_GETSCREENSAVETIMEOUT:
        case SPI_GETSCREENSAVEACTIVE:
        case SPI_GETGRIDGRANULARITY:
        case SPI_GETKEYBOARDDELAY:
        case SPI_GETICONTITLEWRAP:
        case SPI_GETMENUDROPALIGNMENT:
        case SPI_GETFASTTASKSWITCH:
        case SPI_GETDRAGFULLWINDOWS:
        case SPI_GETSHOWSOUNDS:
        case SPI_GETKEYBOARDPREF:
        case SPI_GETSCREENREADER:
        case SPI_GETFONTSMOOTHING:
        case SPI_GETLOWPOWERTIMEOUT:
        case SPI_GETPOWEROFFTIMEOUT:
        case SPI_GETLOWPOWERACTIVE:
        case SPI_GETPOWEROFFACTIVE:
        case SPI_GETMOUSETRAILS:
        case SPI_GETSNAPTODEFBUTTON:
        case SPI_GETMOUSEHOVERWIDTH:
        case SPI_GETMOUSEHOVERHEIGHT:
        case SPI_GETMOUSEHOVERTIME:
        case SPI_GETWHEELSCROLLLINES:
        case SPI_GETMENUSHOWDELAY:
        case SPI_GETWHEELSCROLLCHARS:
        case SPI_GETSHOWIMEUI:
        case SPI_GETMOUSESPEED:
        case SPI_GETSCREENSAVERRUNNING:
#if(WINVER >= 0x0600)
        case SPI_GETSCREENSAVESECURE:
#endif
        case SPI_GETACTIVEWINDOWTRACKING:
        case SPI_GETMENUANIMATION:
        case SPI_GETCOMBOBOXANIMATION:
        case SPI_GETLISTBOXSMOOTHSCROLLING:
        case SPI_GETGRADIENTCAPTIONS:
        case SPI_GETKEYBOARDCUES:
        case SPI_GETACTIVEWNDTRKZORDER:
        case SPI_GETHOTTRACKING:
        case SPI_GETMENUFADE:
        case SPI_GETSELECTIONFADE:
        case SPI_GETTOOLTIPANIMATION:
        case SPI_GETTOOLTIPFADE:
        case SPI_GETCURSORSHADOW:
        case SPI_GETUIEFFECTS:
        case SPI_GETMOUSESONAR:
        case SPI_GETMOUSECLICKLOCK:
        case SPI_GETMOUSEVANISH:
        case SPI_GETFLATMENU:
        case SPI_GETDROPSHADOW:
        case SPI_GETBLOCKSENDINPUTRESETS:
        case SPI_GETDISABLEOVERLAPPEDCONTENT:
        case SPI_GETCLIENTAREAANIMATION:
        case SPI_GETCLEARTYPE:
        case SPI_GETSPEECHRECOGNITION:
        case SPI_GETFOREGROUNDLOCKTIMEOUT:
        case SPI_GETACTIVEWNDTRKTIMEOUT:
        case SPI_GETFOREGROUNDFLASHCOUNT:
        case SPI_GETCARETWIDTH:
        case SPI_GETMOUSECLICKLOCKTIME:
        case SPI_GETFONTSMOOTHINGTYPE:
        case SPI_GETFONTSMOOTHINGCONTRAST:
        case SPI_GETFOCUSBORDERWIDTH:
        case SPI_GETFOCUSBORDERHEIGHT:
        case SPI_GETFONTSMOOTHINGORIENTATION:
        case SPI_GETMESSAGEDURATION:
            cbSize = sizeof(INT);
            break;

        case SPI_ICONHORIZONTALSPACING:
        case SPI_ICONVERTICALSPACING:
            if (pvParam) cbSize = sizeof(INT);
            break;

        case SPI_GETMOUSE:
            cbSize = 3 * sizeof(INT);
            break;

        case SPI_GETDESKWALLPAPER:
            cbSize = min(uiParam, gspv.ustrWallpaper.Length / sizeof(WCHAR) + 1) * sizeof(WCHAR);
            break;

        case SPI_GETICONTITLELOGFONT:
            cbSize = sizeof(LOGFONTW);
            break;

        case SPI_GETNONCLIENTMETRICS:
            cbSize = sizeof(NONCLIENTMETRICSW);
            break;

        case SPI_GETMINIMIZEDMETRICS:
            cbSize = sizeof(MINIMIZEDMETRICS);
            break;

        case SPI_GETICONMETRICS:
            cbSize = sizeof(ICONMETRICSW);
            break;

        case SPI_GETWORKAREA:
            cbSize = sizeof(RECTL);
            break;

        case SPI_GETFILTERKEYS:
            cbSize = sizeof(FILTERKEYS);
            break;

        case SPI_GETTOGGLEKEYS:
            cbSize = sizeof(TOGGLEKEYS);
            break;

        case SPI_GETMOUSEKEYS:
            cbSize = sizeof(MOUSEKEYS);
            break;

        case SPI_GETSTICKYKEYS:
            cbSize = sizeof(STICKYKEYS);
            break;

        case SPI_GETACCESSTIMEOUT:
            cbSize = sizeof(ACCESSTIMEOUT);
            break;

        case SPI_GETSERIALKEYS:
            cbSize = sizeof(SERIALKEYS);
            break;

        case SPI_GETSOUNDSENTRY:
            cbSize = sizeof(SOUNDSENTRYW);
            break;

        case SPI_GETHIGHCONTRAST:
            cbSize = sizeof(HIGHCONTRASTW);
            break;

        case SPI_GETANIMATION:
            cbSize = sizeof(ANIMATIONINFO);
            break;

        case SPI_GETDEFAULTINPUTLANG:
            cbSize = sizeof(HKL);
            break;

#if(WINVER >= 0x0600)
        case SPI_GETAUDIODESCRIPTION:
            cbSize = sizeof(AUDIODESCRIPTION);
            break;
#endif

        case SPI_SETMOUSE:
            cbSize = 3 * sizeof(INT);
            bToUser = FALSE;
            break;

        case SPI_SETICONTITLELOGFONT:
            cbSize = sizeof(LOGFONTW);
            bToUser = FALSE;
            break;

        case SPI_SETNONCLIENTMETRICS:
            cbSize = sizeof(NONCLIENTMETRICSW);
            bToUser = FALSE;
            break;

        case SPI_SETMINIMIZEDMETRICS:
            cbSize = sizeof(MINIMIZEDMETRICS);
            bToUser = FALSE;
            break;

        case SPI_SETICONMETRICS:
            cbSize = sizeof(ICONMETRICSW);
            bToUser = FALSE;
            break;

        case SPI_SETWORKAREA:
            cbSize = sizeof(RECTL);
            bToUser = FALSE;
            break;

        case SPI_SETFILTERKEYS:
            cbSize = sizeof(FILTERKEYS);
            bToUser = FALSE;
            break;

        case SPI_SETTOGGLEKEYS:
            cbSize = sizeof(TOGGLEKEYS);
            bToUser = FALSE;
            break;

        case SPI_SETMOUSEKEYS:
            cbSize = sizeof(MOUSEKEYS);
            bToUser = FALSE;
            break;

        case SPI_SETSTICKYKEYS:
            cbSize = sizeof(STICKYKEYS);
            bToUser = FALSE;
            break;

        case SPI_SETACCESSTIMEOUT:
            cbSize = sizeof(ACCESSTIMEOUT);
            bToUser = FALSE;
            break;

        case SPI_SETSERIALKEYS:
            cbSize = sizeof(SERIALKEYS);
            bToUser = FALSE;
            break;

        case SPI_SETSOUNDSENTRY:
            cbSize = sizeof(SOUNDSENTRYW);
            bToUser = FALSE;
            break;

        case SPI_SETHIGHCONTRAST:
            cbSize = sizeof(HIGHCONTRASTW);
            bToUser = FALSE;
            break;

        case SPI_SETANIMATION:
            cbSize = sizeof(ANIMATIONINFO);
            bToUser = FALSE;
            break;

        case SPI_SETDEFAULTINPUTLANG:
            cbSize = sizeof(HKL);
            bToUser = FALSE;
            break;

        case SPI_SETMOUSESPEED:
            cbSize = sizeof(INT);
            bToUser = FALSE;
            break;
    }

    if (cbSize)
    {
        _SEH2_TRY
        {
            if (bToUser)
            {
                ProbeForWrite(pvParam, cbSize, sizeof(UCHAR));
            }
            else
            {
                ProbeForRead(pvParam, cbSize, sizeof(UCHAR));
            }
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            _SEH2_YIELD(return FALSE);
        }
        _SEH2_END;
    }

    return TRUE;
}

BOOL
FASTCALL
UserSystemParametersInfo(
    UINT uiAction,
    UINT uiParam,
    PVOID pvParam,
    UINT fWinIni)
{
    ULONG_PTR ulResult;
    PPROCESSINFO ppi = PsGetCurrentProcessWin32Process();

    ASSERT(ppi);

    if (!gbSpiInitialized)
    {
        KeRosDumpStackFrames(NULL, 20);
        //ASSERT(FALSE);
        return FALSE;
    }

    /* Get a pointer to the current Windowstation */
    if (!ppi->prpwinsta)
    {
        ERR("UserSystemParametersInfo called without active window station.\n");
        //ASSERT(FALSE);
        //return FALSE;
    }

    if ((fWinIni & SPIF_PROTECT) && !SpiGetSetProbeBuffer(uiAction, uiParam, pvParam))
    {
        EngSetLastError(ERROR_NOACCESS);
        return FALSE;
    }

    /* Do the actual operation */
    ulResult = SpiGetSet(uiAction, uiParam, pvParam, fWinIni);

    /* Did we change something? */
    if (ulResult > 1)
    {
        SpiFixupValues();

        /* Update system metrics */
        InitMetrics();

        /* Send notification to toplevel windows, if requested */
        if (fWinIni & SPIF_SENDCHANGE)
        {
            /* Send WM_SETTINGCHANGE to all toplevel windows */
            co_IntSendMessageTimeout(HWND_BROADCAST,
                                     WM_SETTINGCHANGE,
                                     (WPARAM)uiAction,
                                     (LPARAM)ulResult,
                                     SMTO_NORMAL,
                                     100,
                                     &ulResult);
        }
        ulResult = 1;
    }

    return ulResult;
}

static
BOOL
IntSpiChangesSettings(
    _In_ UINT Action,
    _In_opt_ PVOID Data)
{
    switch (Action)
    {
        case SPI_ICONHORIZONTALSPACING:
        case SPI_ICONVERTICALSPACING:
            return Data == NULL;
        case SPI_SETTOUCHPREDICTIONPARAMETERS:
        case SPI_SETTOUCHPADPARAMETERS:
        case SPI_SETBEEP:
        case SPI_SETMOUSE:
        case SPI_SETBORDER:
        case SPI_SETKEYBOARDSPEED:
        case SPI_SETSCREENSAVETIMEOUT:
        case SPI_SETSCREENSAVEACTIVE:
        case SPI_SETGRIDGRANULARITY:
        case SPI_SETDESKWALLPAPER:
        case SPI_SETDESKPATTERN:
        case SPI_SETKEYBOARDDELAY:
        case SPI_SETICONTITLEWRAP:
        case SPI_SETMENUDROPALIGNMENT:
        case SPI_SETDOUBLECLKWIDTH:
        case SPI_SETDOUBLECLKHEIGHT:
        case SPI_SETICONTITLELOGFONT:
        case SPI_SETDOUBLECLICKTIME:
        case SPI_SETMOUSEBUTTONSWAP:
        case SPI_SETFASTTASKSWITCH:
        case SPI_SETDRAGFULLWINDOWS:
        case SPI_SETNONCLIENTMETRICS:
        case SPI_SETMINIMIZEDMETRICS:
        case SPI_SETICONMETRICS:
        case SPI_SETWORKAREA:
        case SPI_SETPENWINDOWS:
        case SPI_SETFILTERKEYS:
        case SPI_SETTOGGLEKEYS:
        case SPI_SETMOUSEKEYS:
        case SPI_SETSHOWSOUNDS:
        case SPI_SETSTICKYKEYS:
        case SPI_SETACCESSTIMEOUT:
        case SPI_SETSERIALKEYS:
        case SPI_SETSOUNDSENTRY:
        case SPI_SETHIGHCONTRAST:
        case SPI_SETKEYBOARDPREF:
        case SPI_SETSCREENREADER:
        case SPI_SETANIMATION:
        case SPI_SETFONTSMOOTHING:
        case SPI_SETDRAGWIDTH:
        case SPI_SETDRAGHEIGHT:
        case SPI_SETHANDHELD:
        case SPI_SETLOWPOWERTIMEOUT:
        case SPI_SETPOWEROFFTIMEOUT:
        case SPI_SETLOWPOWERACTIVE:
        case SPI_SETPOWEROFFACTIVE:
        case SPI_SETCURSORS:
        case SPI_SETICONS:
        case SPI_SETDEFAULTINPUTLANG:
        case SPI_SETLANGTOGGLE:
        case SPI_SETMOUSETRAILS:
        case SPI_SETSNAPTODEFBUTTON:
        case SPI_SETMOUSEHOVERWIDTH:
        case SPI_SETMOUSEHOVERHEIGHT:
        case SPI_SETMOUSEHOVERTIME:
        case SPI_SETWHEELSCROLLLINES:
        case SPI_SETMENUSHOWDELAY:
        case SPI_SETWHEELSCROLLCHARS:
        case SPI_SETSHOWIMEUI:
        case SPI_SETMOUSESPEED:
        case SPI_SETSCREENSAVERRUNNING:
#ifdef SPI_SETAUDIODESCRIPTION
        case SPI_SETAUDIODESCRIPTION:
#endif
#ifdef SPI_SETSCREENSAVESECURE
        case SPI_SETSCREENSAVESECURE:
#endif
        case SPI_SETACTIVEWINDOWTRACKING:
        case SPI_SETMENUANIMATION:
        case SPI_SETCOMBOBOXANIMATION:
        case SPI_SETLISTBOXSMOOTHSCROLLING:
        case SPI_SETGRADIENTCAPTIONS:
        case SPI_SETKEYBOARDCUES:
        case SPI_SETACTIVEWNDTRKZORDER:
        case SPI_SETHOTTRACKING:
        case SPI_SETMENUFADE:
        case SPI_SETSELECTIONFADE:
        case SPI_SETTOOLTIPANIMATION:
        case SPI_SETTOOLTIPFADE:
        case SPI_SETCURSORSHADOW:
        case SPI_SETUIEFFECTS:
        case SPI_SETMOUSESONAR:
        case SPI_SETMOUSECLICKLOCK:
        case SPI_SETMOUSEVANISH:
        case SPI_SETFLATMENU:
        case SPI_SETDROPSHADOW:
        case SPI_SETBLOCKSENDINPUTRESETS:
        case SPI_SETDISABLEOVERLAPPEDCONTENT:
        case SPI_SETCLIENTAREAANIMATION:
        case SPI_SETCLEARTYPE:
        case SPI_SETSPEECHRECOGNITION:
        case SPI_SETFOREGROUNDLOCKTIMEOUT:
        case SPI_SETACTIVEWNDTRKTIMEOUT:
        case SPI_SETFOREGROUNDFLASHCOUNT:
        case SPI_SETCARETWIDTH:
        case SPI_SETMOUSECLICKLOCKTIME:
        case SPI_SETFONTSMOOTHINGTYPE:
        case SPI_SETFONTSMOOTHINGCONTRAST:
        case SPI_SETFOCUSBORDERWIDTH:
        case SPI_SETFOCUSBORDERHEIGHT:
        case SPI_SETFONTSMOOTHINGORIENTATION:
        case SPI_SETMESSAGEDURATION:
        case SPI_SETWINARRANGING:
        case SPI_SETDOCKMOVING:
        case SPI_SETGESTUREVISUALIZATION:
        case SPI_SETCONTACTVISUALIZATION:
        case SPI_SETCONTACTMODIFIERKEYS:
        case SPI_SETPENVISUALIZATION:
            return TRUE;
        default:
            return FALSE;
    }
}

BOOL
APIENTRY
NtUserSystemParametersInfo(
    UINT uiAction,
    UINT uiParam,
    PVOID pvParam,
    UINT fWinIni)
{
    BOOL bResult;

    TRACE("Enter NtUserSystemParametersInfo(%u)\n", uiAction);
    UserEnterExclusive();

    if (IntJobRestricted(JOB_OBJECT_UILIMIT_SYSTEMPARAMETERS) &&
        IntSpiChangesSettings(uiAction, pvParam))
    {
        EngSetLastError(ERROR_ACCESS_DENIED);
        UserLeave();
        return FALSE;
    }

    // FIXME: Get rid of the flags and only use this from um. kernel can access data directly.
    /* Set UM memory protection flag */
    fWinIni |= SPIF_PROTECT;

    /* Call internal function */
    bResult = UserSystemParametersInfo(uiAction, uiParam, pvParam, fWinIni);

    TRACE("Leave NtUserSystemParametersInfo, returning %d\n", bResult);
    UserLeave();

    return bResult;
}

/* EOF */
