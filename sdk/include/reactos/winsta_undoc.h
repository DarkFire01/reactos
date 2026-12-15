/*
 * PROJECT:     ReactOS WinStation API
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     winsta.dll session API shared by wtsapi32 and tests
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#ifndef _WINSTA_UNDOC_H_
#define _WINSTA_UNDOC_H_

#ifdef __cplusplus
extern "C" {
#endif

/* Names and layouts follow [MS-TSTS] Appendix A.5 winsta.h */

#ifndef LOGONID_CURRENT
#define LOGONID_CURRENT             ((ULONG)-1)
#endif
#define SERVERNAME_CURRENT          ((HANDLE)NULL)

#define WINSTATIONNAME_LENGTH       32
#define DOMAIN_LENGTH               17
#define USERNAME_LENGTH             20

/* NDK users do not get winternl.h, which has the one class it knows */
#if !defined(_WINTERNL_) && !defined(__WINE_WINTERNL_H)
typedef enum _WINSTATIONINFOCLASS
{
    WinStationInformation = 8
} WINSTATIONINFOCLASS;
#endif

/* WINSTATIONINFOCLASS values beyond the one winternl.h has */
#define WinStationConfiguration     1
#define WinStationClient            6
#define WinStationUserToken         14
#define WinStationRemoteAddress     29
#define WinStationInformationEx     40

#define CLIENTNAME_LENGTH           20
#define PASSWORD_LENGTH             14
#define DIRECTORY_LENGTH            256
#define INITIALPROGRAM_LENGTH       256
#define CLIENTADDRESS_LENGTH        30
#define IMEFILENAME_LENGTH          32
#define CLIENTLICENSE_LENGTH        32
#define CLIENTMODEM_LENGTH          40
#define CLIENT_PRODUCT_ID_LENGTH    32
#define AUDIODRIVERNAME_LENGTH      8

/* ProtocolType values */
#define PROTOCOL_CONSOLE            0
#define PROTOCOL_ICA                1
#define PROTOCOL_RDP                2

typedef WCHAR WINSTATIONNAME[WINSTATIONNAME_LENGTH + 1];

typedef enum _WINSTATIONSTATECLASS
{
    State_Active = 0,
    State_Connected = 1,
    State_ConnectQuery = 2,
    State_Shadow = 3,
    State_Disconnected = 4,
    State_Idle = 5,
    State_Listen = 6,
    State_Reset = 7,
    State_Down = 8,
    State_Init = 9
} WINSTATIONSTATECLASS;

typedef struct _SESSIONIDW
{
    union
    {
        ULONG SessionId;
        ULONG LogonId;
    } DUMMYUNIONNAME;
    WINSTATIONNAME WinStationName;
    WINSTATIONSTATECLASS State;
} SESSIONIDW, *PSESSIONIDW;

typedef struct _SESSIONIDA
{
    union
    {
        ULONG SessionId;
        ULONG LogonId;
    } DUMMYUNIONNAME;
    CHAR WinStationName[WINSTATIONNAME_LENGTH + 1];
    WINSTATIONSTATECLASS State;
} SESSIONIDA, *PSESSIONIDA;

typedef struct _PROTOCOLCOUNTERS
{
    ULONG WdBytes;
    ULONG WdFrames;
    ULONG WaitForOutBuf;
    ULONG Frames;
    ULONG Bytes;
    ULONG CompressedBytes;
    ULONG CompressFlushes;
    ULONG Errors;
    ULONG Timeouts;
    ULONG AsyncFramingError;
    ULONG AsyncOverrunError;
    ULONG AsyncOverflowError;
    ULONG AsyncParityError;
    ULONG TdErrors;
    USHORT ProtocolType;
    USHORT Length;
    union
    {
        ULONG Reserved[100];
    } Specific;
} PROTOCOLCOUNTERS, *PPROTOCOLCOUNTERS;

typedef struct _CACHE_STATISTICS
{
    USHORT ProtocolType;
    USHORT Length;
    union
    {
        ULONG Reserved[20];
    } Specific;
} CACHE_STATISTICS, *PCACHE_STATISTICS;

typedef struct _PROTOCOLSTATUS
{
    PROTOCOLCOUNTERS Output;
    PROTOCOLCOUNTERS Input;
    CACHE_STATISTICS Cache;
    ULONG AsyncSignal;
    ULONG AsyncSignalMask;
} PROTOCOLSTATUS, *PPROTOCOLSTATUS;

/* WinStationInformation */
typedef struct _WINSTATIONINFORMATION
{
    WINSTATIONSTATECLASS ConnectState;
    WINSTATIONNAME WinStationName;
    ULONG LogonId;
    LARGE_INTEGER ConnectTime;
    LARGE_INTEGER DisconnectTime;
    LARGE_INTEGER LastInputTime;
    LARGE_INTEGER LogonTime;
    PROTOCOLSTATUS Status;
    WCHAR Domain[DOMAIN_LENGTH + 1];
    WCHAR UserName[USERNAME_LENGTH + 1];
    LARGE_INTEGER CurrentTime;
} WINSTATIONINFORMATION, *PWINSTATIONINFORMATION;

/* Time zone of a client, the same layout as TIME_ZONE_INFORMATION */
typedef struct _TS_SYSTEMTIME
{
    USHORT wYear;
    USHORT wMonth;
    USHORT wDayOfWeek;
    USHORT wDay;
    USHORT wHour;
    USHORT wMinute;
    USHORT wSecond;
    USHORT wMilliseconds;
} TS_SYSTEMTIME;

typedef struct _TS_TIME_ZONE_INFORMATION
{
    LONG Bias;
    WCHAR StandardName[32];
    TS_SYSTEMTIME StandardDate;
    LONG StandardBias;
    WCHAR DaylightName[32];
    TS_SYSTEMTIME DaylightDate;
    LONG DaylightBias;
} TS_TIME_ZONE_INFORMATION;

/* WinStationClient */
typedef struct _WINSTATIONCLIENTW
{
    ULONG fTextOnly : 1;
    ULONG fDisableCtrlAltDel : 1;
    ULONG fMouse : 1;
    ULONG fDoubleClickDetect : 1;
    ULONG fINetClient : 1;
    ULONG fPromptForPassword : 1;
    ULONG fMaximizeShell : 1;
    ULONG fEnableWindowsKey : 1;
    ULONG fRemoteConsoleAudio : 1;
    ULONG fPasswordIsScPin : 1;
    ULONG fNoAudioPlayback : 1;
    ULONG fUsingSavedCreds : 1;
    ULONG fRestrictedLogon : 1;
    WCHAR ClientName[CLIENTNAME_LENGTH + 1];
    WCHAR Domain[DOMAIN_LENGTH + 1];
    WCHAR UserName[USERNAME_LENGTH + 1];
    WCHAR Password[PASSWORD_LENGTH + 1];
    WCHAR WorkDirectory[DIRECTORY_LENGTH + 1];
    WCHAR InitialProgram[INITIALPROGRAM_LENGTH + 1];
    ULONG SerialNumber;
    BYTE EncryptionLevel;
    ULONG ClientAddressFamily;
    WCHAR ClientAddress[CLIENTADDRESS_LENGTH + 1];
    USHORT HRes;
    USHORT VRes;
    USHORT ColorDepth;
    USHORT ProtocolType;
    ULONG KeyboardLayout;
    ULONG KeyboardType;
    ULONG KeyboardSubType;
    ULONG KeyboardFunctionKey;
    WCHAR ImeFileName[IMEFILENAME_LENGTH + 1];
    WCHAR ClientDirectory[DIRECTORY_LENGTH + 1];
    WCHAR ClientLicense[CLIENTLICENSE_LENGTH + 1];
    WCHAR ClientModem[CLIENTMODEM_LENGTH + 1];
    ULONG ClientBuildNumber;
    ULONG ClientHardwareId;
    USHORT ClientProductId;
    USHORT OutBufCountHost;
    USHORT OutBufCountClient;
    USHORT OutBufLength;
    WCHAR AudioDriverName[AUDIODRIVERNAME_LENGTH + 1];
    TS_TIME_ZONE_INFORMATION ClientTimeZone;
    ULONG ClientSessionId;
    WCHAR ClientDigProductId[CLIENT_PRODUCT_ID_LENGTH];
    ULONG PerformanceFlags;
    ULONG ActiveInputLocale;
} WINSTATIONCLIENTW, *PWINSTATIONCLIENTW;

/* WinStationRemoteAddress, sin_family is AF_INET or AF_INET6 */
typedef struct _WINSTATIONREMOTEADDRESS
{
    USHORT sin_family;
    union
    {
        struct
        {
            USHORT sin_port;
            ULONG in_addr;
            UCHAR sin_zero[8];
        } ipv4;
        struct
        {
            USHORT sin6_port;
            ULONG sin6_flowinfo;
            USHORT sin6_addr[8];
            ULONG sin6_scope_id;
        } ipv6;
    } DUMMYUNIONNAME;
} WINSTATIONREMOTEADDRESS, *PWINSTATIONREMOTEADDRESS;

/* WinStationUserToken */
typedef struct _WINSTATIONUSERTOKEN
{
    HANDLE ProcessId;
    HANDLE ThreadId;
    HANDLE UserToken;
} WINSTATIONUSERTOKEN, *PWINSTATIONUSERTOKEN;

C_ASSERT(sizeof(PROTOCOLSTATUS) == 0x3F4);
C_ASSERT(FIELD_OFFSET(WINSTATIONINFORMATION, Status) == 0x70);
C_ASSERT(FIELD_OFFSET(WINSTATIONINFORMATION, UserName) == 0x488);
C_ASSERT(sizeof(WINSTATIONINFORMATION) == 0x4C0);
C_ASSERT(sizeof(SESSIONIDW) == 76);
C_ASSERT(sizeof(WINSTATIONREMOTEADDRESS) == 32);
C_ASSERT(FIELD_OFFSET(WINSTATIONCLIENTW, ClientName) == 4);
C_ASSERT(FIELD_OFFSET(WINSTATIONCLIENTW, ClientAddressFamily) == 1192);
C_ASSERT(FIELD_OFFSET(WINSTATIONCLIENTW, HRes) == 1258);
C_ASSERT(FIELD_OFFSET(WINSTATIONCLIENTW, ProtocolType) == 1264);
C_ASSERT(FIELD_OFFSET(WINSTATIONCLIENTW, ClientDirectory) == 1350);
C_ASSERT(FIELD_OFFSET(WINSTATIONCLIENTW, ClientBuildNumber) == 2012);
C_ASSERT(FIELD_OFFSET(WINSTATIONCLIENTW, ClientProductId) == 2020);
C_ASSERT(sizeof(WINSTATIONCLIENTW) == 2296);
C_ASSERT(sizeof(SESSIONIDA) == 44);

HANDLE
WINAPI
WinStationOpenServerW(
    _In_opt_ PWSTR ServerName);

BOOLEAN
WINAPI
WinStationCloseServer(
    _In_opt_ HANDLE hServer);

BOOLEAN
WINAPI
WinStationFreeMemory(
    _In_opt_ PVOID Buffer);

BOOLEAN
WINAPI
WinStationEnumerateW(
    _In_opt_ HANDLE hServer,
    _Out_ PSESSIONIDW *SessionIds,
    _Out_ PULONG Count);

BOOLEAN
WINAPI
WinStationEnumerateA(
    _In_opt_ HANDLE hServer,
    _Out_ PSESSIONIDA *SessionIds,
    _Out_ PULONG Count);

BOOLEAN
WINAPI
WinStationQueryInformationW(
    _In_opt_ HANDLE hServer,
    _In_ ULONG SessionId,
    _In_ WINSTATIONINFOCLASS WinStationInformationClass,
    _Out_writes_bytes_(InformationLength) PVOID Information,
    _In_ ULONG InformationLength,
    _Out_ PULONG ReturnLength);

BOOLEAN
WINAPI
WinStationDisconnect(
    _In_opt_ HANDLE hServer,
    _In_ ULONG SessionId,
    _In_ BOOLEAN bWait);

BOOLEAN
WINAPI
WinStationReset(
    _In_opt_ HANDLE hServer,
    _In_ ULONG SessionId,
    _In_ BOOLEAN bWait);

BOOLEAN
WINAPI
WinStationGetSessionIds(
    _In_ ULONG Filter,
    _Out_writes_(*Count) PULONG SessionIds,
    _Inout_ PULONG Count);

BOOLEAN
WINAPI
WinStationPreCreateGlassReplacementSession(
    _In_opt_ PCWSTR InitialCommand,
    _In_ ULONG Timeout,
    _Out_ PULONG SessionId);

BOOLEAN
WINAPI
WinStationPreCreateGlassReplacementSessionEx(
    _In_opt_ PCWSTR InitialCommand,
    _In_ LONG ReconnectTargetId,
    _In_ ULONG Timeout,
    _Out_ PULONG SessionId);

BOOLEAN
WINAPI
WinStationTerminateGlassReplacementSession(
    _In_ ULONG SessionId);

BOOLEAN
WINAPI
WinStationReportLoggedOnCompleted(VOID);

#ifdef __cplusplus
}
#endif

#endif /* _WINSTA_UNDOC_H_ */
