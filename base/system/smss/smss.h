/*
 * PROJECT:         ReactOS Windows-Compatible Session Manager
 * LICENSE:         BSD 2-Clause License
 * FILE:            base/system/smss/smss.h
 * PURPOSE:         Main SMSS Header
 * PROGRAMMERS:     Alex Ionescu
 */

#ifndef _SM_
#define _SM_

#pragma once

/* DEPENDENCIES ***************************************************************/

#include <stdio.h>
#include <stdlib.h>

/* Native Headers */
#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winreg.h>

#define NTOS_MODE_USER
#include <ndk/cmfuncs.h>
#include <ndk/exfuncs.h>
#include <ndk/iofuncs.h>
#include <ndk/kefuncs.h>
#include <ndk/lpcfuncs.h>
#include <ndk/mmfuncs.h>
#include <ndk/obfuncs.h>
#include <ndk/psfuncs.h>
#include <ndk/rtlfuncs.h>
#include <ndk/sefuncs.h>
#include <ndk/setypes.h>
#include <ndk/umfuncs.h>

#include <ntstrsafe.h>

/* PSEH for SEH Support */
#include <pseh/pseh2.h>

/* SM Protocol Header */
#include <sm/smmsg.h>

/* DEFINES ********************************************************************/

#define SMP_DEBUG_FLAG      0x01
#define SMP_ASYNC_FLAG      0x02
#define SMP_AUTOCHK_FLAG    0x04
#define SMP_SUBSYSTEM_FLAG  0x08
#define SMP_INVALID_PATH    0x10
#define SMP_DEFERRED_FLAG   0x20
#define SMP_POSIX_FLAG      0x100
#define SMP_OS2_FLAG        0x200
#define SMP_NEW_SESSION_FLAG 0x400

/* STRUCTURES *****************************************************************/

typedef struct _SMP_REGISTRY_VALUE
{
    LIST_ENTRY Entry;
    UNICODE_STRING Name;
    UNICODE_STRING Value;
    PCHAR AnsiValue;
} SMP_REGISTRY_VALUE, *PSMP_REGISTRY_VALUE;

typedef struct _SMP_SUBSYSTEM
{
    LIST_ENTRY Entry;
    HANDLE Event;
    HANDLE ProcessHandle;
    ULONG ImageType;
    HANDLE PortHandle;
    HANDLE SbApiPort;
    CLIENT_ID ClientId;
    ULONG MuSessionId;
    BOOLEAN Terminating;
    ULONG ReferenceCount;
} SMP_SUBSYSTEM, *PSMP_SUBSYSTEM;

/* Progress of a child smss, written by the child into its window */
typedef enum _SMP_WINDOW_STATE
{
    SmpWindowStarting,
    SmpWindowFailed,
    SmpWindowInitialCommand
} SMP_WINDOW_STATE;

/* Small section the master shares with the child smss of one session */
typedef struct _SMP_SESSION_WINDOW
{
    SMP_WINDOW_STATE State;
    NTSTATUS FailureStatus;
    HANDLE StartedEvent;
    HANDLE RegisteredEvent;
    HANDLE SubsystemProcessId;
} SMP_SESSION_WINDOW, *PSMP_SESSION_WINDOW;

typedef struct _SMP_SHARED_STRING
{
    ULONG Offset;
    ULONG Length;
} SMP_SHARED_STRING, *PSMP_SHARED_STRING;

/* Read only snapshot of the registry configuration every child smss uses */
typedef struct _SMP_SHARED_CONFIG
{
    ULONG Size;
    BOOLEAN Debug;
    SMP_SHARED_STRING LibPath;
    SMP_SHARED_STRING ServiceSessionCommand;
    ULONG KmodeCount;
    ULONG KmodeOffset;
    ULONG SubSystemCount;
    ULONG SubSystemOffset;
    ULONG ExecuteCount;
    ULONG ExecuteOffset;
} SMP_SHARED_CONFIG, *PSMP_SHARED_CONFIG;

/* A session being created or run by a child smss, owned by the master */
typedef struct _SMP_SESSION_CONTROL
{
    LIST_ENTRY Entry;
    LONG ReferenceCount;
    BOOLEAN Destroyed;
    BOOLEAN Completed;
    LONG Replied;
    LONG CoreIndex;
    ULONG MuSessionId;
    HANDLE SectionHandle;
    PSMP_SESSION_WINDOW Window;
    HANDLE StartedEvent;
    HANDLE RegisteredEvent;
    HANDLE ProcessHandle;
    HANDLE ProcessId;
    HANDLE ReplyPort;
    SM_API_MSG Request;
    HANDLE SubsystemProcessId;
    HANDLE InitialCommandProcessId;
} SMP_SESSION_CONTROL, *PSMP_SESSION_CONTROL;

/* Csrss and initial command of a session created at boot */
typedef struct _SMP_CORE_SESSION
{
    BOOLEAN Ready;
    ULONG MuSessionId;
    HANDLE SubsystemProcessId;
    HANDLE InitialCommandProcessId;
    HANDLE SubsystemProcess;
    HANDLE InitialCommandProcess;
} SMP_CORE_SESSION, *PSMP_CORE_SESSION;

typedef struct _SMP_CLIENT_CONTEXT
{
    PSMP_SUBSYSTEM Subsystem;
    HANDLE ProcessHandle;
    HANDLE PortHandle;
    PSMP_SESSION_CONTROL Control;
    BOOLEAN Trusted;
} SMP_CLIENT_CONTEXT, *PSMP_CLIENT_CONTEXT;

/* EXTERNALS ******************************************************************/

extern RTL_CRITICAL_SECTION SmpKnownSubSysLock;
extern LIST_ENTRY SmpKnownSubSysHead;
extern RTL_CRITICAL_SECTION SmpSessionListLock;
extern LIST_ENTRY SmpSessionListHead;
extern ULONG SmpNextSessionId;
extern BOOLEAN SmpNextSessionIdScanMode;
extern BOOLEAN SmpDbgSsLoaded;
extern HANDLE SmpWindowsSubSysProcess;
extern HANDLE SmpSessionsObjectDirectory;
extern HANDLE SmpWindowsSubSysProcessId;
extern BOOLEAN RegPosixSingleInstance;
extern UNICODE_STRING SmpDebugKeyword, SmpASyncKeyword, SmpAutoChkKeyword;
extern PVOID SmpHeap;
extern ULONG SmBaseTag;
extern UNICODE_STRING SmpSystemRoot;
extern PWCHAR SmpDefaultEnvironment;
extern UNICODE_STRING SmpDefaultLibPath;
extern LIST_ENTRY SmpSetupExecuteList;
extern LIST_ENTRY SmpSubSystemList;
extern LIST_ENTRY SmpSubSystemsToLoad;
extern LIST_ENTRY SmpSubSystemsToDefer;
extern LIST_ENTRY SmpExecuteList;
extern ULONG AttachedSessionId;
extern BOOLEAN SmpDebug;
extern BOOLEAN SmpPrimarySmss;
extern HANDLE SmApiPort;
extern ULONG SmpNumberInitialSessions;
extern BOOLEAN SmpServiceSessionMode;
extern PSMP_CORE_SESSION SmpCoreSessions;
extern PSMP_SESSION_WINDOW SmscpSharedWindow;
extern RTL_CRITICAL_SECTION SmpSessionControlLock;
extern LIST_ENTRY SmpSessionControlHead;
extern HANDLE SmUniqueProcessId;

/* FUNCTIONS ******************************************************************/

/* crashdmp.c */

BOOLEAN
NTAPI
SmpCheckForCrashDump(
    IN PUNICODE_STRING FileName
);

/* pagefile.c */

VOID
NTAPI
SmpPagingFileInitialize(
    VOID
);

NTSTATUS
NTAPI
SmpCreatePagingFileDescriptor(
    IN PUNICODE_STRING PageFileToken
);

NTSTATUS
NTAPI
SmpCreatePagingFiles(
    VOID
);

/* sminit.c */

VOID
NTAPI
SmpTranslateSystemPartitionInformation(
    VOID
);

NTSTATUS
NTAPI
SmpCreateSecurityDescriptors(
    IN BOOLEAN InitialCall
);

NTSTATUS
NTAPI
SmpInit(VOID);

/* smloop.c */

ULONG
NTAPI
SmpApiLoop(
    _In_ PVOID Parameter);

/* smsbapi.c */

NTSTATUS
NTAPI
SmpSbCreateSession(
    IN PVOID Reserved,
    IN PSMP_SUBSYSTEM OtherSubsystem,
    IN PRTL_USER_PROCESS_INFORMATION ProcessInformation,
    IN ULONG DbgSessionId,
    IN PCLIENT_ID DbgUiClientId
);

/* smsessn.c */

BOOLEAN
NTAPI
SmpCheckDuplicateMuSessionId(
    IN ULONG MuSessionId
);

VOID
NTAPI
SmpDeleteSession(
    IN ULONG SessionId
);

ULONG
NTAPI
SmpAllocateSessionId(
    IN PSMP_SUBSYSTEM Subsystem,
    IN PSMP_SUBSYSTEM OtherSubsystem
);

NTSTATUS
NTAPI
SmpGetProcessMuSessionId(
    IN HANDLE ProcessHandle,
    OUT PULONG SessionId
);

NTSTATUS
NTAPI
SmpSetProcessMuSessionId(
    IN HANDLE ProcessHandle,
    IN ULONG SessionId
);

/* smss.c */

NTSTATUS
NTAPI
SmpExecuteImage(
    IN PUNICODE_STRING FileName,
    IN PUNICODE_STRING Directory,
    IN PUNICODE_STRING CommandLine,
    IN ULONG MuSessionId,
    IN ULONG Flags,
    IN PRTL_USER_PROCESS_INFORMATION ProcessInformation
);

NTSTATUS
NTAPI
SmpExecuteCommand(
    IN PUNICODE_STRING CommandLine,
    IN ULONG MuSessionId,
    OUT PHANDLE ProcessId,
    IN ULONG Flags
);

NTSTATUS
NTAPI
SmpExecuteInitialCommand(
    _In_ ULONG MuSessionId,
    _In_ PUNICODE_STRING InitialCommand,
    _Out_opt_ PHANDLE ReturnPid);

NTSTATUS
NTAPI
SmpTerminate(
    _In_reads_(ParameterCount) PULONG_PTR Parameters,
    _In_ ULONG ParameterMask,
    _In_ ULONG ParameterCount);

LONG
NTAPI
SmpUnhandledExceptionFilter(
    _In_ PEXCEPTION_POINTERS ExceptionInfo);

/* smsubsys.c */

VOID
NTAPI
SmpDereferenceSubsystem(
    IN PSMP_SUBSYSTEM SubSystem
);

PSMP_SUBSYSTEM
NTAPI
SmpLocateKnownSubSysByCid(
    IN PCLIENT_ID ClientId
);

PSMP_SUBSYSTEM
NTAPI
SmpLocateKnownSubSysByType(
    IN ULONG MuSessionId,
    IN ULONG ImageType
);

NTSTATUS
NTAPI
SmpLoadSubSystem(
    IN PUNICODE_STRING FileName,
    IN PUNICODE_STRING Directory,
    IN PUNICODE_STRING CommandLine,
    IN ULONG MuSessionId,
    OUT PHANDLE ProcessId,
    IN ULONG Flags
);

NTSTATUS
NTAPI
SmpTerminateCsr(
    _In_ ULONG MuSessionId);

PSMP_SUBSYSTEM
NTAPI
SmpCreateSessionSubsystem(
    _In_ PCLIENT_ID ClientId,
    _In_ ULONG MuSessionId);

/* smsessn.c, session control */

VOID
NTAPI
SmpReadInitialSessionConfig(VOID);

NTSTATUS
NTAPI
SmpCreateSharedConfig(VOID);

NTSTATUS
NTAPI
SmpStartSession(
    _In_opt_ PUNICODE_STRING InitialCommand,
    _In_ PSM_API_MSG Request,
    _In_opt_ HANDLE ReplyPort,
    _In_ LONG CoreIndex,
    _Out_opt_ PSMP_SESSION_CONTROL *ReturnControl);

PSMP_SESSION_CONTROL
NTAPI
SmpLookupSessionControl(
    _In_ ULONG MuSessionId);

PSMP_SESSION_CONTROL
NTAPI
SmpLookupSessionControlByProcess(
    _In_ HANDLE ProcessId);

VOID
NTAPI
SmpReleaseSessionControl(
    _In_ PSMP_SESSION_CONTROL Control);

NTSTATUS
NTAPI
SmpDestroySessionControl(
    _In_ PSMP_SESSION_CONTROL Control,
    _In_ NTSTATUS Reason);

VOID
NTAPI
SmpCompleteSessionControl(
    _In_ PSMP_SESSION_CONTROL Control,
    _In_ HANDLE InitialCommandProcess,
    _In_ HANDLE InitialCommandProcessId);

NTSTATUS
NTAPI
SmpCreateInitialSessions(VOID);

PSMP_CORE_SESSION
NTAPI
SmpFindCoreSession(
    _In_ ULONG MuSessionId);

/* smchild.c */

NTSTATUS
NTAPI
SmscMain(
    _In_ INT argc,
    _In_ PCHAR argv[]);

NTSTATUS
NTAPI
SmscpLoadSubSystem(
    _In_ PUNICODE_STRING FileName,
    _In_ PUNICODE_STRING Directory,
    _In_ PUNICODE_STRING CommandLine,
    _In_ ULONG MuSessionId,
    _In_ ULONG Flags);

/* smutil.c */

NTSTATUS
NTAPI
SmpAcquirePrivilege(
    IN ULONG Privilege,
    OUT PVOID *PrivilegeStat
);

VOID
NTAPI
SmpReleasePrivilege(
    IN PVOID State
);

NTSTATUS
NTAPI
SmpParseCommandLine(
    IN PUNICODE_STRING CommandLine,
    OUT PULONG Flags,
    OUT PUNICODE_STRING FileName,
    OUT PUNICODE_STRING Directory,
    OUT PUNICODE_STRING Arguments
);

BOOLEAN
NTAPI
SmpSaveAndClearBootStatusData(
    OUT PBOOLEAN BootOkay,
    OUT PBOOLEAN ShutdownOkay
);

VOID
NTAPI
SmpRestoreBootStatusData(
    IN BOOLEAN BootOkay,
    IN BOOLEAN ShutdownOkay
);

#endif /* _SM_ */
