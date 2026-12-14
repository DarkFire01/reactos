/*
 * PROJECT:     ReactOS Win32 Base API
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Console driver client definitions
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

/* WIRE FORMAT ****************************************************************/

/* Builds a console API number from its layer and its index in that layer */
#define CONDRV_API(Layer, Index)            (((ULONG)(Layer) << 24) | (ULONG)(Index))

#define CONDRV_API_GET_CP                   CONDRV_API(1, 0)
#define CONDRV_API_GET_MODE                 CONDRV_API(1, 1)
#define CONDRV_API_SET_MODE                 CONDRV_API(1, 2)
#define CONDRV_API_GET_INPUT_COUNT          CONDRV_API(1, 3)
#define CONDRV_API_GET_INPUT                CONDRV_API(1, 4)
#define CONDRV_API_READ                     CONDRV_API(1, 5)
#define CONDRV_API_WRITE                    CONDRV_API(1, 6)
#define CONDRV_API_NOTIFY_LAST_CLOSE        CONDRV_API(1, 7)
#define CONDRV_API_GET_LANGID               CONDRV_API(1, 8)
#define CONDRV_API_MAP_BITMAP               CONDRV_API(1, 9)

#define CONDRV_API_FILL_OUTPUT              CONDRV_API(2, 0)
#define CONDRV_API_CTRL_EVENT               CONDRV_API(2, 1)
#define CONDRV_API_SET_ACTIVE_BUFFER        CONDRV_API(2, 2)
#define CONDRV_API_FLUSH_INPUT              CONDRV_API(2, 3)
#define CONDRV_API_SET_CP                   CONDRV_API(2, 4)
#define CONDRV_API_GET_CURSOR_INFO          CONDRV_API(2, 5)
#define CONDRV_API_SET_CURSOR_INFO          CONDRV_API(2, 6)
#define CONDRV_API_GET_BUFFER_INFO          CONDRV_API(2, 7)
#define CONDRV_API_SET_BUFFER_INFO          CONDRV_API(2, 8)
#define CONDRV_API_SET_BUFFER_SIZE          CONDRV_API(2, 9)
#define CONDRV_API_SET_CURSOR_POSITION      CONDRV_API(2, 10)
#define CONDRV_API_GET_LARGEST_WINDOW       CONDRV_API(2, 11)
#define CONDRV_API_SCROLL_BUFFER            CONDRV_API(2, 12)
#define CONDRV_API_SET_TEXT_ATTRIBUTE       CONDRV_API(2, 13)
#define CONDRV_API_SET_WINDOW_INFO          CONDRV_API(2, 14)
#define CONDRV_API_READ_OUTPUT_STRING       CONDRV_API(2, 15)
#define CONDRV_API_WRITE_INPUT              CONDRV_API(2, 16)
#define CONDRV_API_WRITE_OUTPUT             CONDRV_API(2, 17)
#define CONDRV_API_WRITE_OUTPUT_STRING      CONDRV_API(2, 18)
#define CONDRV_API_READ_OUTPUT              CONDRV_API(2, 19)
#define CONDRV_API_GET_TITLE                CONDRV_API(2, 20)
#define CONDRV_API_SET_TITLE                CONDRV_API(2, 21)

#define CONDRV_API_GET_MOUSE_INFO           CONDRV_API(3, 1)
#define CONDRV_API_GET_FONT_SIZE            CONDRV_API(3, 3)
#define CONDRV_API_GET_CURRENT_FONT         CONDRV_API(3, 4)
#define CONDRV_API_SET_DISPLAY_MODE         CONDRV_API(3, 13)
#define CONDRV_API_GET_DISPLAY_MODE         CONDRV_API(3, 17)
#define CONDRV_API_GET_CONSOLE_WINDOW       CONDRV_API(3, 31)
#define CONDRV_API_GET_SELECTION_INFO       CONDRV_API(3, 40)
#define CONDRV_API_GET_PROCESS_LIST         CONDRV_API(3, 41)
#define CONDRV_API_GET_HISTORY              CONDRV_API(3, 42)
#define CONDRV_API_SET_HISTORY              CONDRV_API(3, 43)
#define CONDRV_API_SET_CURRENT_FONT         CONDRV_API(3, 44)

/* Element types of fill and string requests */
#define CONDRV_ELEMENT_ASCII                1
#define CONDRV_ELEMENT_UNICODE              2
#define CONDRV_ELEMENT_ATTRIBUTE            3

typedef struct _CONSOLE_MSG_HEADER
{
    ULONG ApiNumber;
    ULONG ApiDescriptorSize;
} CONSOLE_MSG_HEADER, *PCONSOLE_MSG_HEADER;

typedef struct _CONSOLE_SERVER_MSG
{
    ULONG IconId;
    ULONG HotKey;
    ULONG StartupFlags;
    USHORT FillAttribute;
    USHORT ShowWindow;
    COORD ScreenBufferSize;
    COORD WindowSize;
    COORD WindowOrigin;
    ULONG ProcessGroupId;
    BOOLEAN ConsoleApp;
    BOOLEAN WindowVisible;
    USHORT TitleLength;
    WCHAR Title[MAX_PATH + 1];
    USHORT ApplicationNameLength;
    WCHAR ApplicationName[128];
    USHORT CurrentDirectoryLength;
    WCHAR CurrentDirectory[MAX_PATH + 1];
} CONSOLE_SERVER_MSG, *PCONSOLE_SERVER_MSG;

C_ASSERT(sizeof(CONSOLE_SERVER_MSG) == 1340);

typedef struct _CONSOLE_GETCP_MSG
{
    ULONG CodePage;
    BOOLEAN Output;
} CONSOLE_GETCP_MSG;

typedef struct _CONSOLE_MODE_MSG
{
    ULONG Mode;
} CONSOLE_MODE_MSG;

typedef struct _CONSOLE_GETNUMBEROFINPUTEVENTS_MSG
{
    ULONG ReadyEvents;
} CONSOLE_GETNUMBEROFINPUTEVENTS_MSG;

typedef struct _CONSOLE_GETCONSOLEINPUT_MSG
{
    ULONG NumRecords;
    USHORT Flags;
    BOOLEAN Unicode;
} CONSOLE_GETCONSOLEINPUT_MSG;

typedef struct _CONSOLE_READCONSOLE_MSG
{
    BOOLEAN Unicode;
    BOOLEAN ProcessControlZ;
    USHORT ExeNameLength;
    ULONG InitialNumBytes;
    ULONG CtrlWakeupMask;
    ULONG ControlKeyState;
    ULONG NumBytes;
} CONSOLE_READCONSOLE_MSG;

typedef struct _CONSOLE_WRITECONSOLE_MSG
{
    ULONG NumBytes;
    BOOLEAN Unicode;
} CONSOLE_WRITECONSOLE_MSG;

typedef struct _CONSOLE_LANGID_MSG
{
    LANGID LangId;
} CONSOLE_LANGID_MSG;

typedef struct _CONSOLE_MAPBITMAP_MSG
{
    HANDLE Mutex;
    PVOID Bitmap;
} CONSOLE_MAPBITMAP_MSG;

typedef struct _CONSOLE_CREATESCREENBUFFER_MSG
{
    ULONG Flags;
    ULONG BitmapInfoLength;
    ULONG Usage;
} CONSOLE_CREATESCREENBUFFER_MSG;

typedef struct _CONSOLE_FILLCONSOLEOUTPUT_MSG
{
    COORD WriteCoord;
    ULONG ElementType;
    USHORT Element;
    ULONG Length;
} CONSOLE_FILLCONSOLEOUTPUT_MSG;

typedef struct _CONSOLE_CTRLEVENT_MSG
{
    ULONG CtrlEvent;
    ULONG ProcessGroupId;
} CONSOLE_CTRLEVENT_MSG;

typedef struct _CONSOLE_SETCP_MSG
{
    ULONG CodePage;
    BOOLEAN Output;
} CONSOLE_SETCP_MSG;

typedef struct _CONSOLE_CURSORINFO_MSG
{
    ULONG CursorSize;
    BOOLEAN Visible;
} CONSOLE_CURSORINFO_MSG;

typedef struct _CONSOLE_SCREENBUFFERINFO_MSG
{
    COORD Size;
    COORD CursorPosition;
    COORD ScrollPosition;
    USHORT Attributes;
    COORD CurrentWindowSize;
    COORD MaximumWindowSize;
    USHORT PopupAttributes;
    BOOLEAN FullscreenSupported;
    COLORREF ColorTable[16];
} CONSOLE_SCREENBUFFERINFO_MSG;

typedef struct _CONSOLE_COORD_MSG
{
    COORD Coord;
} CONSOLE_COORD_MSG;

typedef struct _CONSOLE_SCROLLSCREENBUFFER_MSG
{
    SMALL_RECT ScrollRectangle;
    SMALL_RECT ClipRectangle;
    BOOLEAN Clip;
    BOOLEAN Unicode;
    COORD DestinationOrigin;
    CHAR_INFO Fill;
} CONSOLE_SCROLLSCREENBUFFER_MSG;

typedef struct _CONSOLE_SETTEXTATTRIBUTE_MSG
{
    USHORT Attributes;
} CONSOLE_SETTEXTATTRIBUTE_MSG;

typedef struct _CONSOLE_SETWINDOWINFO_MSG
{
    BOOLEAN Absolute;
    SMALL_RECT Window;
} CONSOLE_SETWINDOWINFO_MSG;

typedef struct _CONSOLE_OUTPUTSTRING_MSG
{
    COORD Coord;
    ULONG StringType;
    ULONG NumRecords;
} CONSOLE_OUTPUTSTRING_MSG;

typedef struct _CONSOLE_WRITECONSOLEINPUT_MSG
{
    ULONG NumRecords;
    BOOLEAN Unicode;
    BOOLEAN Append;
} CONSOLE_WRITECONSOLEINPUT_MSG;

typedef struct _CONSOLE_CONSOLEOUTPUT_MSG
{
    SMALL_RECT CharRegion;
    BOOLEAN Unicode;
} CONSOLE_CONSOLEOUTPUT_MSG;

typedef struct _CONSOLE_GETTITLE_MSG
{
    ULONG TitleLength;
    BOOLEAN Unicode;
    BOOLEAN Original;
} CONSOLE_GETTITLE_MSG;

typedef struct _CONSOLE_SETTITLE_MSG
{
    BOOLEAN Unicode;
} CONSOLE_SETTITLE_MSG;

typedef struct _CONSOLE_GETMOUSEINFO_MSG
{
    ULONG NumButtons;
} CONSOLE_GETMOUSEINFO_MSG;

typedef struct _CONSOLE_GETFONTSIZE_MSG
{
    ULONG FontIndex;
    COORD FontSize;
} CONSOLE_GETFONTSIZE_MSG;

typedef struct _CONSOLE_CURRENTFONT_MSG
{
    BOOLEAN MaximumWindow;
    ULONG FontIndex;
    COORD FontSize;
    ULONG FontFamily;
    ULONG FontWeight;
    WCHAR FaceName[LF_FACESIZE];
} CONSOLE_CURRENTFONT_MSG;

typedef struct _CONSOLE_SETDISPLAYMODE_MSG
{
    ULONG dwFlags;
    COORD ScreenBufferDimensions;
} CONSOLE_SETDISPLAYMODE_MSG;

typedef struct _CONSOLE_GETDISPLAYMODE_MSG
{
    ULONG ModeFlags;
} CONSOLE_GETDISPLAYMODE_MSG;

typedef struct _CONSOLE_GETCONSOLEWINDOW_MSG
{
    HWND hwnd;
} CONSOLE_GETCONSOLEWINDOW_MSG;

typedef struct _CONSOLE_GETSELECTIONINFO_MSG
{
    CONSOLE_SELECTION_INFO SelectionInfo;
} CONSOLE_GETSELECTIONINFO_MSG;

typedef struct _CONSOLE_GETCONSOLEPROCESSLIST_MSG
{
    ULONG dwProcessCount;
} CONSOLE_GETCONSOLEPROCESSLIST_MSG;

typedef struct _CONSOLE_HISTORY_MSG
{
    ULONG HistoryBufferSize;
    ULONG NumberOfHistoryBuffers;
    ULONG dwFlags;
} CONSOLE_HISTORY_MSG;

/* One request: the header, then the body of the API it names */
typedef struct _CONDRV_API_MSG
{
    CONSOLE_MSG_HEADER Header;
    union
    {
        CONSOLE_GETCP_MSG GetCP;
        CONSOLE_MODE_MSG Mode;
        CONSOLE_GETNUMBEROFINPUTEVENTS_MSG InputCount;
        CONSOLE_GETCONSOLEINPUT_MSG GetInput;
        CONSOLE_READCONSOLE_MSG Read;
        CONSOLE_WRITECONSOLE_MSG Write;
        CONSOLE_LANGID_MSG LangId;
        CONSOLE_MAPBITMAP_MSG MapBitmap;
        CONSOLE_FILLCONSOLEOUTPUT_MSG Fill;
        CONSOLE_CTRLEVENT_MSG CtrlEvent;
        CONSOLE_SETCP_MSG SetCP;
        CONSOLE_CURSORINFO_MSG CursorInfo;
        CONSOLE_SCREENBUFFERINFO_MSG BufferInfo;
        CONSOLE_COORD_MSG Coord;
        CONSOLE_SCROLLSCREENBUFFER_MSG Scroll;
        CONSOLE_SETTEXTATTRIBUTE_MSG TextAttribute;
        CONSOLE_SETWINDOWINFO_MSG WindowInfo;
        CONSOLE_OUTPUTSTRING_MSG OutputString;
        CONSOLE_WRITECONSOLEINPUT_MSG WriteInput;
        CONSOLE_CONSOLEOUTPUT_MSG Output;
        CONSOLE_GETTITLE_MSG GetTitle;
        CONSOLE_SETTITLE_MSG SetTitle;
        CONSOLE_GETMOUSEINFO_MSG MouseInfo;
        CONSOLE_GETFONTSIZE_MSG FontSize;
        CONSOLE_CURRENTFONT_MSG CurrentFont;
        CONSOLE_SETDISPLAYMODE_MSG SetDisplayMode;
        CONSOLE_GETDISPLAYMODE_MSG GetDisplayMode;
        CONSOLE_GETCONSOLEWINDOW_MSG ConsoleWindow;
        CONSOLE_GETSELECTIONINFO_MSG SelectionInfo;
        CONSOLE_GETCONSOLEPROCESSLIST_MSG ProcessList;
        CONSOLE_HISTORY_MSG History;
    } u;
} CONDRV_API_MSG, *PCONDRV_API_MSG;

C_ASSERT(FIELD_OFFSET(CONDRV_API_MSG, u) == sizeof(CONSOLE_MSG_HEADER));
C_ASSERT(sizeof(CONSOLE_SCREENBUFFERINFO_MSG) == 92);
C_ASSERT(sizeof(CONSOLE_CURRENTFONT_MSG) == 84);
C_ASSERT(sizeof(CONSOLE_SCROLLSCREENBUFFER_MSG) == 26);
C_ASSERT(sizeof(CONSOLE_READCONSOLE_MSG) == 20);

/* CLIENT INTERFACE ***********************************************************/

/* Windows 11 allocation options, not in the PSDK yet */
typedef enum ALLOC_CONSOLE_MODE
{
    ALLOC_CONSOLE_MODE_DEFAULT = 0,
    ALLOC_CONSOLE_MODE_NEW_WINDOW = 1,
    ALLOC_CONSOLE_MODE_NO_WINDOW = 2
} ALLOC_CONSOLE_MODE;

typedef enum ALLOC_CONSOLE_RESULT
{
    ALLOC_CONSOLE_RESULT_NO_CONSOLE = 0,
    ALLOC_CONSOLE_RESULT_NEW_CONSOLE = 1,
    ALLOC_CONSOLE_RESULT_EXISTING_CONSOLE = 2
} ALLOC_CONSOLE_RESULT, *PALLOC_CONSOLE_RESULT;

typedef struct ALLOC_CONSOLE_OPTIONS
{
    ALLOC_CONSOLE_MODE mode;
    BOOL useShowWindow;
    WORD showWindow;
} ALLOC_CONSOLE_OPTIONS, *PALLOC_CONSOLE_OPTIONS;

/* TRUE once process start up connected this process through the console driver */
extern BOOLEAN ConDrvActive;

BOOLEAN
WINAPI
ConDrvIsSelected(VOID);

BOOLEAN
WINAPI
ConDrvProcessAttach(VOID);

VOID
WINAPI
ConDrvAbandonInheritedConsole(VOID);

VOID
WINAPI
ConDrvPrepareChildConsole(
    _In_ HANDLE ProcessHandle,
    _In_ PPEB RemotePeb,
    _In_ BOOLEAN ConsoleImage,
    _In_opt_ HPCON PseudoConsole);

BOOL
WINAPI
ConDrvAllocConsole(VOID);

BOOL
WINAPI
ConDrvAttachConsole(
    _In_ DWORD ProcessId);

BOOL
WINAPI
ConDrvFreeConsole(VOID);

HANDLE
WINAPI
ConDrvOpenConsole(
    _In_ LPCWSTR Name,
    _In_ DWORD DesiredAccess,
    _In_ BOOL InheritHandle,
    _In_ DWORD ShareMode);

BOOL
WINAPI
ConDrvReadConsole(
    _In_ HANDLE Input,
    _Out_writes_bytes_(Count * (Unicode ? sizeof(WCHAR) : sizeof(CHAR))) PVOID Buffer,
    _In_ DWORD Count,
    _Out_ LPDWORD Read,
    _In_opt_ PCONSOLE_READCONSOLE_CONTROL Control,
    _In_ BOOLEAN Unicode);

BOOL
WINAPI
ConDrvGetConsoleInput(
    _In_ HANDLE Input,
    _Out_writes_(Length) PINPUT_RECORD Buffer,
    _In_ DWORD Length,
    _Out_ LPDWORD Read,
    _In_ WORD Flags,
    _In_ BOOLEAN Unicode);

BOOL
WINAPI
ConDrvWriteConsole(
    _In_ HANDLE Output,
    _In_reads_bytes_(Count * (Unicode ? sizeof(WCHAR) : sizeof(CHAR))) CONST VOID *Buffer,
    _In_ DWORD Count,
    _Out_opt_ LPDWORD Written,
    _In_ BOOLEAN Unicode);

BOOL
WINAPI
ConDrvWriteConsoleInput(
    _In_ HANDLE Input,
    _In_reads_(Length) CONST INPUT_RECORD *Buffer,
    _In_ DWORD Length,
    _Out_ LPDWORD Written,
    _In_ BOOLEAN Unicode,
    _In_ BOOLEAN Append);

BOOL
WINAPI
ConDrvReadConsoleOutput(
    _In_ HANDLE Output,
    _Out_ PCHAR_INFO Buffer,
    _In_ COORD BufferSize,
    _In_ COORD BufferCoord,
    _Inout_ PSMALL_RECT Region,
    _In_ BOOLEAN Unicode);

BOOL
WINAPI
ConDrvWriteConsoleOutput(
    _In_ HANDLE Output,
    _In_ CONST CHAR_INFO *Buffer,
    _In_ COORD BufferSize,
    _In_ COORD BufferCoord,
    _Inout_ PSMALL_RECT Region,
    _In_ BOOLEAN Unicode);

BOOL
WINAPI
ConDrvReadConsoleOutputString(
    _In_ HANDLE Output,
    _In_ ULONG ElementType,
    _Out_ PVOID Buffer,
    _In_ DWORD Length,
    _In_ COORD Coord,
    _Out_ LPDWORD Read);

BOOL
WINAPI
ConDrvWriteConsoleOutputString(
    _In_ HANDLE Output,
    _In_ ULONG ElementType,
    _In_ CONST VOID *Buffer,
    _In_ DWORD Length,
    _In_ COORD Coord,
    _Out_ LPDWORD Written);

BOOL
WINAPI
ConDrvFillConsoleOutput(
    _In_ HANDLE Output,
    _In_ ULONG ElementType,
    _In_ USHORT Element,
    _In_ DWORD Length,
    _In_ COORD Coord,
    _Out_ LPDWORD Written);

BOOL
WINAPI
ConDrvGetConsoleMode(
    _In_ HANDLE Handle,
    _Out_ LPDWORD Mode);

BOOL
WINAPI
ConDrvSetConsoleMode(
    _In_ HANDLE Handle,
    _In_ DWORD Mode);

BOOL
WINAPI
ConDrvGetNumberOfConsoleInputEvents(
    _In_ HANDLE Input,
    _Out_ LPDWORD Count);

BOOL
WINAPI
ConDrvFlushConsoleInputBuffer(
    _In_ HANDLE Input);

BOOL
WINAPI
ConDrvGetConsoleScreenBufferInfoEx(
    _In_ HANDLE Output,
    _Inout_ PCONSOLE_SCREEN_BUFFER_INFOEX Info);

BOOL
WINAPI
ConDrvSetConsoleScreenBufferInfoEx(
    _In_ HANDLE Output,
    _In_ PCONSOLE_SCREEN_BUFFER_INFOEX Info);

BOOL
WINAPI
ConDrvGetConsoleScreenBufferInfo(
    _In_ HANDLE Output,
    _Out_ PCONSOLE_SCREEN_BUFFER_INFO Info);

BOOL
WINAPI
ConDrvSetConsoleScreenBufferSize(
    _In_ HANDLE Output,
    _In_ COORD Size);

BOOL
WINAPI
ConDrvSetConsoleCursorPosition(
    _In_ HANDLE Output,
    _In_ COORD Position);

BOOL
WINAPI
ConDrvGetConsoleCursorInfo(
    _In_ HANDLE Output,
    _Out_ PCONSOLE_CURSOR_INFO Info);

BOOL
WINAPI
ConDrvSetConsoleCursorInfo(
    _In_ HANDLE Output,
    _In_ CONST CONSOLE_CURSOR_INFO *Info);

BOOL
WINAPI
ConDrvSetConsoleTextAttribute(
    _In_ HANDLE Output,
    _In_ WORD Attributes);

BOOL
WINAPI
ConDrvSetConsoleWindowInfo(
    _In_ HANDLE Output,
    _In_ BOOL Absolute,
    _In_ CONST SMALL_RECT *Window);

COORD
WINAPI
ConDrvGetLargestConsoleWindowSize(
    _In_ HANDLE Output);

BOOL
WINAPI
ConDrvScrollConsoleScreenBuffer(
    _In_ HANDLE Output,
    _In_ CONST SMALL_RECT *ScrollRectangle,
    _In_opt_ CONST SMALL_RECT *ClipRectangle,
    _In_ COORD DestinationOrigin,
    _In_ CONST CHAR_INFO *Fill,
    _In_ BOOLEAN Unicode);

BOOL
WINAPI
ConDrvSetConsoleActiveScreenBuffer(
    _In_ HANDLE Output);

HANDLE
WINAPI
ConDrvCreateConsoleScreenBuffer(
    _In_ DWORD DesiredAccess,
    _In_ DWORD ShareMode,
    _In_opt_ CONST SECURITY_ATTRIBUTES *SecurityAttributes,
    _In_ DWORD Flags,
    _Inout_opt_ PVOID ScreenBufferData);

DWORD
WINAPI
ConDrvGetConsoleTitle(
    _Out_writes_bytes_(BufferSize) PVOID Buffer,
    _In_ DWORD BufferSize,
    _In_ BOOLEAN Unicode,
    _In_ BOOLEAN Original);

BOOL
WINAPI
ConDrvSetConsoleTitle(
    _In_reads_bytes_(TitleSize) CONST VOID *Title,
    _In_ DWORD TitleSize,
    _In_ BOOLEAN Unicode);

UINT
WINAPI
ConDrvGetConsoleCP(
    _In_ BOOLEAN Output);

BOOL
WINAPI
ConDrvSetConsoleCP(
    _In_ UINT CodePage,
    _In_ BOOLEAN Output);

HWND
WINAPI
ConDrvGetConsoleWindow(VOID);

DWORD
WINAPI
ConDrvGetConsoleProcessList(
    _Out_writes_(Count) LPDWORD List,
    _In_ DWORD Count);

BOOL
WINAPI
ConDrvGenerateConsoleCtrlEvent(
    _In_ DWORD CtrlEvent,
    _In_ DWORD ProcessGroupId);

BOOL
WINAPI
ConDrvGetConsoleDisplayMode(
    _Out_ LPDWORD ModeFlags);

BOOL
WINAPI
ConDrvSetConsoleDisplayMode(
    _In_ HANDLE Output,
    _In_ DWORD Flags,
    _Out_opt_ PCOORD NewDimensions);

BOOL
WINAPI
ConDrvGetNumberOfConsoleMouseButtons(
    _Out_ LPDWORD Buttons);

BOOL
WINAPI
ConDrvGetConsoleSelectionInfo(
    _Out_ PCONSOLE_SELECTION_INFO Info);

BOOL
WINAPI
ConDrvGetConsoleHistoryInfo(
    _Inout_ PCONSOLE_HISTORY_INFO Info);

BOOL
WINAPI
ConDrvSetConsoleHistoryInfo(
    _In_ PCONSOLE_HISTORY_INFO Info);

COORD
WINAPI
ConDrvGetConsoleFontSize(
    _In_ HANDLE Output,
    _In_ DWORD FontIndex);

BOOL
WINAPI
ConDrvGetCurrentConsoleFontEx(
    _In_ HANDLE Output,
    _In_ BOOL MaximumWindow,
    _Inout_ PCONSOLE_FONT_INFOEX Info);

BOOL
WINAPI
ConDrvGetCurrentConsoleFont(
    _In_ HANDLE Output,
    _In_ BOOL MaximumWindow,
    _Out_ PCONSOLE_FONT_INFO Info);

VOID
WINAPI
ConDrvSetThreadLangId(VOID);

DWORD
WINAPI
ConDrvNotifyLastClose(VOID);

/* Not in a public header */
BOOL
WINAPI
CreateProcessInternalW(
    _In_opt_ HANDLE hUserToken,
    _In_opt_ LPCWSTR lpApplicationName,
    _Inout_opt_ LPWSTR lpCommandLine,
    _In_opt_ LPSECURITY_ATTRIBUTES lpProcessAttributes,
    _In_opt_ LPSECURITY_ATTRIBUTES lpThreadAttributes,
    _In_ BOOL bInheritHandles,
    _In_ DWORD dwCreationFlags,
    _In_opt_ LPVOID lpEnvironment,
    _In_opt_ LPCWSTR lpCurrentDirectory,
    _In_ LPSTARTUPINFOW lpStartupInfo,
    _Out_ LPPROCESS_INFORMATION lpProcessInformation,
    _Out_opt_ PHANDLE hNewToken);

/* EOF */
