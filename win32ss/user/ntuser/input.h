#pragma once

#include <ndk/kbd.h>
#include <hidclass.h>

typedef struct tagKBDFILE
{
    HEAD head;
    struct tagKBDFILE *pkfNext;
    WCHAR awchKF[20];
    HANDLE hBase;
    PKBDTABLES pKbdTbl;
    ULONG Size;
    PKBDNLSTABLES pKbdNlsTbl;
} KBDFILE, *PKBDFILE;

typedef struct tagKL
{
    HEAD head;
    struct tagKL *pklNext;
    struct tagKL *pklPrev;
    DWORD dwKL_Flags;
    HKL hkl;
    PKBDFILE spkf;
    DWORD dwFontSigs;
    UINT iBaseCharset;
    USHORT CodePage;
    WCHAR wchDiacritic;
    PIMEINFOEX piiex;
} KL, *PKL;

typedef struct _ATTACHINFO
{
  struct _ATTACHINFO *paiNext;
  PTHREADINFO pti1;
  PTHREADINFO pti2;
} ATTACHINFO, *PATTACHINFO;

extern PATTACHINFO gpai;

/* Input devices */
typedef struct _MOUSE_DEVICE_INFO
{
    MOUSE_ATTRIBUTES Attributes;
    MOUSE_INPUT_DATA Data;
} MOUSE_DEVICE_INFO, *PMOUSE_DEVICE_INFO;

typedef struct _KEYBOARD_DEVICE_INFO
{
    KEYBOARD_ATTRIBUTES Attributes;
    KEYBOARD_INPUT_DATA Data;
} KEYBOARD_DEVICE_INFO, *PKEYBOARD_DEVICE_INFO;

typedef struct _HID_DEVICE_INFO
{
    PHIDP_PREPARSED_DATA PreparsedData;
    HID_COLLECTION_INFORMATION CollectionInformation;
    HIDP_CAPS Caps;

    /* Touch screens: the report being read and the parser state, see touch.c */
    PCHAR ReportBuffer;
    ULONG ReportLength;
    PVOID TouchContext;
    BOOLEAN Touchpad;
    BOOLEAN InteractiveCtrl;
} HID_DEVICE_INFO, *PHID_DEVICE_INFO;

typedef struct _INPUT_DEVICE_INFO
{
    struct _INPUT_DEVICE_INFO *pNextDeviceInfo;
    UNICODE_STRING DeviceName;
    HANDLE Handle;
    IO_STATUS_BLOCK Iosb;
    NTSTATUS Status;
    ULONG DeviceType;
    union
    {
        MOUSE_DEVICE_INFO Mouse;
        KEYBOARD_DEVICE_INFO Keyboard;
        HID_DEVICE_INFO Hid;
    };
} INPUT_DEVICE_INFO, *PINPUT_DEVICE_INFO;

/* Key States */
#define KS_DOWN_BIT      0x80
#define KS_LOCK_BIT      0x01
/* Scan Codes */
#define SC_KEY_UP        0x8000
/* lParam bits */
#define LP_DO_NOT_CARE_BIT (1<<25) // For GetKeyNameText

/* General */
CODE_SEG("INIT") NTSTATUS NTAPI InitInputImpl(VOID);
CODE_SEG("INIT") NTSTATUS NTAPI InitRawInputImpl(VOID);
VOID NTAPI RawInputThreadMain(VOID);
BOOL FASTCALL IntBlockInput(PTHREADINFO W32Thread, BOOL BlockIt);
NTSTATUS FASTCALL UserAttachThreadInput(PTHREADINFO,PTHREADINFO,BOOL);
BOOL FASTCALL IsRemoveAttachThread(PTHREADINFO);
VOID FASTCALL DoTheScreenSaver(VOID);
#define ThreadHasInputAccess(W32Thread) (TRUE)

/* Keyboard */
CODE_SEG("INIT") NTSTATUS NTAPI InitKeyboardImpl(VOID);
VOID NTAPI UserInitKeyboard(HANDLE hKeyboardDevice);
PKL W32kGetDefaultKeyLayout(VOID);
VOID NTAPI UserProcessKeyboardInput(PINPUT_DEVICE_INFO pDeviceInfo, PKEYBOARD_INPUT_DATA pKeyInput);
BOOL NTAPI UserSendKeyboardInput(KEYBDINPUT *pKbdInput, BOOL bInjected);
PKL NTAPI UserHklToKbl(HKL hKl);
BOOL NTAPI UserSetDefaultInputLang(HKL hKl);
extern DWORD gdwLanguageToggleKey;
extern DWORD gdwLayoutToggleKey;
extern BOOL gbEnableHexNumpad;

/* Mouse */
WORD FASTCALL UserGetMouseButtonsState(VOID);
VOID NTAPI UserProcessMouseInput(PINPUT_DEVICE_INFO pDeviceInfo, PMOUSE_INPUT_DATA pMouseInputData);
BOOL NTAPI UserSendMouseInput(MOUSEINPUT *pMouseInput, BOOL bInjected);

/* Touch */
BOOLEAN NTAPI UserInitTouchDevice(_Inout_ struct _INPUT_DEVICE_INFO *DeviceInfo);
VOID NTAPI UserCleanupTouchDevice(_Inout_ struct _INPUT_DEVICE_INFO *DeviceInfo);
VOID NTAPI UserProcessTouchReport(_In_ struct _INPUT_DEVICE_INFO *DeviceInfo, _In_reads_bytes_(Length) PCHAR Report, _In_ ULONG Length);
BOOLEAN UserDestroyTouchInput(_In_ PVOID Object);

/* Touchpad */
extern PKTIMER gTouchpadTimer;
BOOLEAN NTAPI UserInitTouchpadSupport(VOID);
BOOLEAN NTAPI UserInitTouchpadDevice(_Inout_ struct _INPUT_DEVICE_INFO *DeviceInfo);
VOID NTAPI UserCleanupTouchpadDevice(_Inout_ struct _INPUT_DEVICE_INFO *DeviceInfo);
VOID NTAPI UserProcessTouchpadReport(_In_ struct _INPUT_DEVICE_INFO *DeviceInfo, _In_reads_bytes_(Length) PCHAR Report, _In_ ULONG Length);
VOID NTAPI UserTouchpadTimer(VOID);
VOID NTAPI UserTouchpadConfigArrived(_In_ PUNICODE_STRING Name, _In_reads_bytes_(ModeLength) PUCHAR ModeReport, _In_ ULONG ModeLength, _In_reads_bytes_opt_(SwitchLength) PUCHAR SwitchReport, _In_ ULONG SwitchLength);
VOID NTAPI UserTouchpadArrived(_In_ PUNICODE_STRING Name);
ULONG NTAPI UserQueryTouchpads(_Out_ PULONG MaxContacts, _Out_ PULONG PhysicalButtons);

/* Interactive controls */
extern PKTIMER gInteractiveCtrlTimer;
BOOLEAN NTAPI UserInitInteractiveCtrlSupport(VOID);
BOOLEAN NTAPI UserInitInteractiveCtrlDevice(_Inout_ struct _INPUT_DEVICE_INFO *DeviceInfo);
VOID NTAPI UserCleanupInteractiveCtrlDevice(_Inout_ struct _INPUT_DEVICE_INFO *DeviceInfo);
VOID NTAPI UserProcessInteractiveCtrlReport(_In_ struct _INPUT_DEVICE_INFO *DeviceInfo, _In_reads_bytes_(Length) PCHAR Report, _In_ ULONG Length);
VOID NTAPI UserInteractiveCtrlTimer(VOID);
BOOLEAN NTAPI UserInteractiveCtrlSuppressesTouch(_In_ struct _INPUT_DEVICE_INFO *TouchDevice, _In_ USHORT LinkCollection, _In_ LONG RawX, _In_ LONG RawY);
VOID NTAPI UserInteractiveCtrlDigitizerGone(_In_ struct _INPUT_DEVICE_INFO *DeviceInfo);

/* Raw input */
extern BOOLEAN RawInputEnabled;
HRAWINPUT FASTCALL UserCreateRawInput(PTHREADINFO pti,
                                      DWORD dwType,
                                      HANDLE hDevice,
                                      WPARAM wParam,
                                      CONST VOID *pData,
                                      UINT cbData);
BOOL FASTCALL UserGetRawInputTarget(DWORD dwType,
                                    PTHREADINFO *ppti,
                                    HWND *phwndTarget,
                                    WPARAM *pwParam);
BOOL FASTCALL UserFreeRawInput(PUSER_MESSAGE_QUEUE MessageQueue, HRAWINPUT hRawInput);
VOID FASTCALL UserUpdatePrevRawInput(PTHREADINFO pti, CONST MSG *pMsg);
VOID FASTCALL IntSetInputMessageSource(PTHREADINFO pti, CONST MSG *pMsg);
VOID FASTCALL UserCleanupRawInput(PUSER_MESSAGE_QUEUE MessageQueue);

/* IMM */
UINT FASTCALL IntImmProcessKey(
    _In_ PUSER_MESSAGE_QUEUE MessageQueue,
    _In_ PWND pWnd,
    _In_ UINT uMsg,
    _In_ WPARAM wParam,
    _In_ LPARAM lParam);
VOID FASTCALL IntFreeImeHotKeys(VOID);

extern DWORD gSystemFS;
extern UINT gSystemCPCharSet; 
#define KBD_UPDATE_LEDS      0x1
#define KBD_UPDATE_TYPEMATIC 0x2
extern LONG gKeyboardFlags;
extern PKEVENT gKeyboardUpdatesEvent;
extern PTHREADINFO ptiRawInput;
extern BYTE gafAsyncKeyState[256 * 2 / 8]; // 2 bits per key
extern PINPUT_DEVICE_INFO gpInputDeviceInfo;
extern PERESOURCE gpDeviceInfoListMutex;

FORCEINLINE
VOID
AcquireDeviceInfoListMutex(VOID)
{
    KeEnterCriticalRegion();
    ExAcquireResourceExclusiveLite(gpDeviceInfoListMutex, TRUE);
}

FORCEINLINE
VOID
ReleaseDeviceInfoListMutex(VOID)
{
    ExReleaseResourceLite(gpDeviceInfoListMutex);
    KeLeaveCriticalRegion();
}

#define GET_KS_BYTE(vk) ((vk) * 2 / 8)
#define GET_KS_DOWN_BIT(vk) (1 << (((vk) % 4)*2))
#define GET_KS_LOCK_BIT(vk) (1 << (((vk) % 4)*2 + 1))
#define IS_KEY_DOWN(ks, vk) (((ks)[GET_KS_BYTE(vk)] & GET_KS_DOWN_BIT(vk)) ? TRUE : FALSE)
#define IS_KEY_LOCKED(ks, vk) (((ks)[GET_KS_BYTE(vk)] & GET_KS_LOCK_BIT(vk)) ? TRUE : FALSE)
#define SET_KEY_DOWN(ks, vk, down) (ks)[GET_KS_BYTE(vk)] = ((down) ? \
                                                            ((ks)[GET_KS_BYTE(vk)] | GET_KS_DOWN_BIT(vk)) : \
                                                            ((ks)[GET_KS_BYTE(vk)] & ~GET_KS_DOWN_BIT(vk)))
#define SET_KEY_LOCKED(ks, vk, down) (ks)[GET_KS_BYTE(vk)] = ((down) ? \
                                                              ((ks)[GET_KS_BYTE(vk)] | GET_KS_LOCK_BIT(vk)) : \
                                                              ((ks)[GET_KS_BYTE(vk)] & ~GET_KS_LOCK_BIT(vk)))

extern PKL gspklBaseLayout;
extern KEYBOARD_INDICATOR_PARAMETERS gIndicators;
extern KEYBOARD_ATTRIBUTES gKeyboardInfo;
