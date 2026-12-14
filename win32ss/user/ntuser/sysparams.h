#pragma once

// Create one struct
// Make usable for different users (multiple structs!)

#define SPI_TABLE1_MIN 1
#define SPI_TABLE1_MAX 119
#define SPI_TABLE2_MIN 4096
#define SPI_TABLE2_MAX 4171
#define SPI_TABLE3_MIN 8192
#define SPI_TABLE3_MAX 8215

#define SPIF_PROTECT 0x80000

/* win32k builds for NT 5.2 but still answers these Vista parameters */
#ifndef SPI_GETWHEELSCROLLCHARS
#define SPI_GETWHEELSCROLLCHARS         0x006C
#define SPI_SETWHEELSCROLLCHARS         0x006D
#define SPI_GETDISABLEOVERLAPPEDCONTENT 0x1040
#define SPI_SETDISABLEOVERLAPPEDCONTENT 0x1041
#define SPI_GETCLIENTAREAANIMATION      0x1042
#define SPI_SETCLIENTAREAANIMATION      0x1043
#define SPI_GETCLEARTYPE                0x1048
#define SPI_SETCLEARTYPE                0x1049
#define SPI_GETSPEECHRECOGNITION        0x104A
#define SPI_SETSPEECHRECOGNITION        0x104B
#endif

#ifndef SPI_GETMESSAGEDURATION
#define SPI_GETMESSAGEDURATION          0x2016
#define SPI_SETMESSAGEDURATION          0x2017
#endif

#ifndef SPI_GETTOUCHPREDICTIONPARAMETERS
#define SPI_GETTOUCHPREDICTIONPARAMETERS 0x009C
#define SPI_SETTOUCHPREDICTIONPARAMETERS 0x009D
#endif
#ifndef SPI_GETTOUCHPADPARAMETERS
#define SPI_GETTOUCHPADPARAMETERS       0x00AE
#define SPI_SETTOUCHPADPARAMETERS       0x00AF
#endif
#ifndef SPI_GETCONTACTVISUALIZATION
#define SPI_GETCONTACTVISUALIZATION     0x2018
#define SPI_SETCONTACTVISUALIZATION     0x2019
#endif
#define SPI_GETCONTACTMODIFIERKEYS      0x202C
#define SPI_SETCONTACTMODIFIERKEYS      0x202D

#ifndef SPI_GETGESTUREVISUALIZATION
#define SPI_GETGESTUREVISUALIZATION     0x201A
#define SPI_SETGESTUREVISUALIZATION     0x201B
#define GESTUREVISUALIZATION_PRESSANDHOLD 0x0008
#define GESTUREVISUALIZATION_RIGHTTAP   0x0010
#endif
#ifndef SPI_GETPENVISUALIZATION
#define SPI_GETPENVISUALIZATION         0x201E
#define SPI_SETPENVISUALIZATION         0x201F
#define PENVISUALIZATION_ON             0x0023
#endif

/* Touch and pen settings used by the touch input stack, not in the SDK */
#define SPIP_GETTOUCHSETTINGS           0x0092
#define SPIP_SETTOUCHSETTINGS           0x0093
#define SPIP_GETPENSETTINGS             0x0094
#define SPIP_SETPENSETTINGS             0x0095
#define SPIP_GETPENMODESETTINGS         0x0096
#define SPIP_SETPENMODESETTINGS         0x0097
#define SPIP_GETFLICKMAP                0x0098
#define SPIP_SETFLICKMAP                0x0099
#define SPIP_GETCUSTOMFLICK             0x009A
#define SPIP_SETCUSTOMFLICK             0x009B

typedef enum _USERPREFMASKS
{
    UPM_ACTIVEWINDOWTRACKING = 0x01,
    UPM_MENUANIMATION = 0x02,
    UPM_COMBOBOXANIMATION = 0x04,
    UPM_LISTBOXSMOOTHSCROLLING = 0x08,
    UPM_GRADIENTCAPTIONS = 0x10,
    UPM_KEYBOARDCUES = 0x20,
    UPM_ACTIVEWNDTRKZORDER = 0x40,
    UPM_HOTTRACKING = 0x80,
    UPM_RESERVED = 0x100,
    UPM_MENUFADE = 0x200,
    UPM_SELECTIONFADE = 0x400,
    UPM_TOOLTIPANIMATION = 0x800,
    UPM_TOOLTIPFADE = 0x1000,
    UPM_CURSORSHADOW = 0x2000,
    UPM_CLICKLOCK = 0x8000,
    UPM_FLATMENU = 0x20000,
    UPM_DROPSHADOW = 0x40000,
    // room for more
    UPM_UIEFFECTS = 0x80000000,
    UPM_DEFAULT = 0x80003E9E
} USERPREFMASKS;

typedef enum
{
    wmCenter = 0,
    wmTile,
    wmStretch,
    wmFit,
    wmFill
} WALLPAPER_MODE;

typedef struct _SPIVALUES
{
    /* Metrics */
    NONCLIENTMETRICSW ncm;
    MINIMIZEDMETRICS mm;
    ICONMETRICSW im;
    UINT uiFocusBorderWidth;
    UINT uiFocusBorderHeight;

    /* Accessibility */
    ACCESSTIMEOUT accesstimeout;
    HIGHCONTRASTW highcontrast;
    BOOL bScreenReader;
    BOOL bClientAreaAnimation;
    BOOL bDisableOverlappedContent;
    BOOL bSpeechRecognition;
#if(WINVER >= 0x0600)
    AUDIODESCRIPTION audiodescription;
    ULONG ulMsgDuration;
#endif

    /* Sound */
    SOUNDSENTRYW soundsentry;
    BOOL bShowSounds;
    BOOL bBeep;

    /* Mouse */
    CURSORACCELERATION_INFO caiMouse;
    MOUSEKEYS mousekeys;
    BOOL bMouseClickLock;
    BOOL bMouseCursorShadow;
    DWORD dwMouseClickLockTime;
    BOOL bMouseSonar;
    BOOL bMouseVanish;
    BOOL bMouseBtnSwap;
    BOOL bSmoothScrolling;
    INT iMouseSpeed;
    INT iMouseHoverWidth;
    INT iMouseHoverHeight;
    INT iMouseHoverTime;
    INT iDblClickWidth;
    INT iDblClickHeight;
    INT iDblClickTime;
    INT iDragWidth;
    INT iDragHeight;
    INT iMouseTrails;
    INT iWheelScrollLines;
    UINT uiWheelScrollChars;

    /* Keyboard */
    FILTERKEYS filterkeys;
    SERIALKEYS serialkeys;
    STICKYKEYS stickykeys;
    TOGGLEKEYS togglekeys;
    DWORD dwKbdSpeed;
    BOOL bKbdPref;
    HKL hklDefInputLang;
    INT iKbdDelay;

    /* Screen saver */
    INT iScrSaverTimeout;
    BOOL bScrSaverActive;
    BOOL bScrSaverRunning;
#if(WINVER >= 0x0600)
    BOOL bScrSaverSecure;
#endif

    /* Power */
    INT iLowPwrTimeout;
    INT iPwrOffTimeout;
    BOOL bLowPwrActive;
    BOOL bPwrOffActive;

    /* UI Effects */
    DWORD dwUserPrefMask;
    BOOL bFontSmoothing;
    UINT uiFontSmoothingType;
    UINT uiFontSmoothingContrast;
    UINT uiFontSmoothingOrientation;
    BOOL bDragFullWindows;
    BOOL bMenuDropAlign;
    DWORD dwMenuShowDelay;
    BOOL bBlockSendInputResets;
    BOOL bClearType;

    /* Seconds a notification stays up */
    ULONG ulMessageDuration;

    /* Text metrics */
    TEXTMETRICW tmMenuFont;
    TEXTMETRICW tmCaptionFont;

    /* Wallpaper */
    HANDLE hbmWallpaper;
    ULONG cxWallpaper, cyWallpaper;
    WALLPAPER_MODE WallpaperMode;
    UNICODE_STRING ustrWallpaper;
    WCHAR awcWallpaper[MAX_PATH + 1];

    BOOL bHandHeld;
    BOOL bFastTaskSwitch;
    UINT uiGridGranularity;

    ANIMATIONINFO animationinfo;
    BOOL bSnapToDefBtn;
    BOOL bShowImeUi;
    DWORD dwForegroundLockTimeout;
    DWORD dwActiveTrackingTimeout;
    DWORD dwForegroundFlashCount;
    DWORD dwCaretWidth;

    /* Snap */
    // BOOL bWinArranging; (g_bWindowSnapEnabled)
    BOOL bDockMoving;
    DWORD dwGestureVisualization;
    DWORD dwPenVisualization;
    DWORD dwContactVisualization;
    DWORD dwContactModifierKeys;   /* SPI 0x202C: contact visuals show the modifier keys */
    // BOOL bSnapSizing;
    // BOOL bDragFromMaximize;

//    SPI_LANGDRIVER
//    SPI_SETDESKPATTERN
//    SPI_SETPENWINDOWS
//    SPI_SETCURSORS
//    SPI_SETICONS
//    SPI_SETLANGTOGGLE
//    SPI_GETWINDOWSEXTENSION

} SPIVALUES, *PSPIVALUES;

typedef union _SPIBUFFER
{
    char ach[1];
    WCHAR awcWallpaper[MAX_PATH+1];
    FILTERKEYS fiterkeys;
    TOGGLEKEYS togglekeys;
    MOUSEKEYS mousekeys;
    STICKYKEYS stickykeys;
    ACCESSTIMEOUT accesstimeout;
    SERIALKEYS serialkeys;
    SOUNDSENTRYW soundsentry;
    NONCLIENTMETRICSW ncmetrics;
    MINIMIZEDMETRICS mmmetrics;
    ICONMETRICSW iconmetrics;
    HIGHCONTRASTW highcontrast;
    ANIMATIONINFO animationinfo;
#if(WINVER >= 0x0600)
    AUDIODESCRIPTION audiodescription;
#endif
} SPIBUFFER;

extern SPIVALUES gspv;
extern BOOL g_PaintDesktopVersion;

BOOL InitSysParams();
BOOLEAN NTAPI UserIsTouchInputEnabled(VOID);
#define SPITESTPREF(x) (gspv.dwUserPrefMask & x ? 1 : 0)
