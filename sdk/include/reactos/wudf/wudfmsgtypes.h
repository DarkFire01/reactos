/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Message ids, problem records and component ids shared by every UMDF piece
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* Needs only the base Windows types, so WUDFPlatform can use it next to the NDK */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

typedef enum _WUDFMESSAGE
{
    WudfMsg_Reserved = 0,
    WudfMsg_IRP = 1,
    WudfMsg_IRP_Completion = 2,
    WudfMsg_CREATE_DEVICE_STACK = 3,
    WudfMsg_ADD_DEVICE = 4,
    WudfMsg_CREATE = 5,
    WudfMsg_CLOSE = 6,
    WudfMsg_CLEANUP = 7,
    WudfMsg_READ = 8,
    WudfMsg_WRITE = 9,
    WudfMsg_IOCONTROL = 10,
    WudfMsg_FLUSH = 11,
    WudfMsg_QUERY_INFORMATION_FILE = 12,
    WudfMsg_SET_INFORMATION_FILE = 13,
    WudfMsg_Cancel = 14,
    WudfMsg_POWER_IRP_COMPLETE = 15,
    WudfMsg_USB_SS_EVENT = 0x10,
    WudfMsg_CLOSE_DEVICE_STACK = 0x11,
    WudfMsg_REMOTE_INTERFACE_ARRIVAL = 0x12,
    WudfMsg_REMOTE_INTERFACE_REMOVAL = 0x13,
    WudfMsg_TARGET_DEVICE_NOTIFICATION = 0x14,
    WudfMsg_TRANSPORT_QUERY_ID = 0x15,
    WudfMsg_COMPANION_ADD = 0x16,
    WudfMsg_COMPANION_REMOVE = 0x17,
    WudfMsg_COMPANION_SYNCHRONOUS_TASK = 0x18,
    WudfMsg_COMPANION_EVENT = 0x19,
    WudfMsg_FramworkMax = 0x1A,
    WudfMsg_ExitProcess = 0x1B,
    WdfProcMgmt_Message_Reserved = 0x1C,
    WdfProcMgmt_Message_ControlObjectName = 0x1D,
    WdfProcMgmt_Message_QueryProcess = 0x1E,
    WdfProcMgmt_Message_OpenProcess = 0x1F,
    WdfProcMgmt_Message_CloseProcess = 0x20,
    WudfMsg_Connect = 0x21,
    WudfMsg_WMI_POWER_DATA = 0x22,
    WudfMsg_POFX_EVENT = 0x23,
    WudfMsg_Custom_Event = 0x24,
    WudfMsg_Max = 0x25,
} WUDFMESSAGE;

typedef enum _WudfProblem
{
    WudfProblem_None = 0,
    WudfProblem_Cancelled = 1,
    WudfProblem_SendFailure = 2,
    WudfProblem_Timeout = 3,
    WudfProblem_InvalidRequest = 4,
    WudfProblem_InvalidReply = 5,
    WudfProblem_FailedCriticalOperation = 6,
    WudfProblem_FailedToExit = 7,
    WudfProblem_Disconnect = 8,
    WudfProblem_LeakingHandle = 9,
    WudfProblem_InvalidInterruptState = 10,
    WudfProblem_IsrTimedOut = 11,
    WudfProblem_PowerWatchdogTimeout = 12,
    WudfProblem_DmaFault = 13,
    WudfProblem_Max = 14,
} WudfProblem;

typedef enum WdfComponentType
{
    WdfComponentInvalid = 0,
    WdfComponentPlatform = 1,
    WdfComponentReflector = 2,
    WdfComponentDriverManager = 3,
    WdfComponentHost = 4,
    WdfComponentFramework = 5,
    WdfComponentTest = 6,
    WdfComponentMax = 7,
} WdfComponentType;

typedef enum _WDF_HOST_EXIT_CODE
{
    WdfHostExit_StillActive = 0x103,
    WdfHostExit_CodeUnknown = 0x70000000,
    WdfHostExit_InternalDriverStopReported = 0x70000001,
    WdfHostExit_InternalDriverStopReportFailed = 0x70000002,
    WdfHostExit_ExternalTermination = 0x70000003,
} WDF_HOST_EXIT_CODE;

typedef enum WudfOperationType
{
    WudfOperation_Invalid = 0,
    WudfOperation_Init = 1,
    WudfOperation_HostShutdown = 2,
    WudfOperation_Pnp = 3,
    WudfOperation_Cleanup = 4,
    WudfOperation_Close = 5,
    WudfOperation_Cancel = 6,
    WudfOperation_IO = 7,
    WudfOperation_Interrupt = 8,
    WudfOperation_PoFx = 9,
    WudfOperation_Other = 10,
    WudfOperation_Max = 11,
} WudfOperationType;

typedef enum WdfDeviceStartStateType
{
    WudfDeviceStartState_Unknown = 0,
    WudfDeviceStartState_NotStarted = 1,
    WudfDeviceStartState_Started = 2,
    WudfDeviceStartState_Removed = 3,
} WdfDeviceStartStateType;

typedef enum WUDF_LPC_CLIENT_IDENTIFIER
{
    ClientIdUmdfReflector = 0,
    ClientIdCompanionReflector = 1,
    ClientIdNotSpecified = 2,
} WUDF_LPC_CLIENT_IDENTIFIER;

typedef struct _WUDFMESSAGE_HEADER
{
    UCHAR Message;
} WUDFMESSAGE_HEADER, *PWUDFMESSAGE_HEADER;

typedef struct _WUDF_PROBLEM
{
    WudfProblem ProblemCode;
    WdfComponentType Detector;
    WDF_HOST_EXIT_CODE ExitCode;
    WudfOperationType Operation;
    UCHAR Message;
    USHORT IrpInfo;
    NTSTATUS Status;
    WdfDeviceStartStateType DeviceStarted;
} WUDF_PROBLEM, *PWUDF_PROBLEM;

typedef struct _WUDFMESSAGE_REPLY_HEADER
{
    NTSTATUS NtStatus;
} WUDFMESSAGE_REPLY_HEADER, *PWUDFMESSAGE_REPLY_HEADER;

typedef struct _WUDFMESSAGE_CONNECT
{
    WUDFMESSAGE_HEADER Header;
    WUDF_LPC_CLIENT_IDENTIFIER ClientIdentifier;
} WUDFMESSAGE_CONNECT, *PWUDFMESSAGE_CONNECT;

typedef struct _WUDFMESSAGE_SIZE
{
    ULONG64 MinInputMessageSize;
    ULONG64 MaxInputMessageSize;
    ULONG64 MinOutputMessageSize;
    ULONG64 MaxOutputMessageSize;
} WUDFMESSAGE_SIZE, *PWUDFMESSAGE_SIZE;

/* Process management messages between the reflector and the driver manager */

typedef enum _WUDF_SERVICE_TYPE
{
    WudfServiceTypeDriver = 0,
    WudfServiceTypeCompanion = 1,
    WudfServiceTypeCompanionSecure = 2,
    WudfServiceTypeCompanionNonSecure = 3,
    WudfServiceTypeInvalid = 4,
} WUDF_SERVICE_TYPE;

typedef struct _WDFPROCMGMT_MESSAGE_CLOSE_PROCESS
{
    WUDFMESSAGE_HEADER Header;
    BOOLEAN HasProblem;
    WUDF_PROBLEM HostProblem;
    PVOID ProcessHandle;
} WDFPROCMGMT_MESSAGE_CLOSE_PROCESS, *PWDFPROCMGMT_MESSAGE_CLOSE_PROCESS;

typedef struct _WDFPROCMGMT_MESSAGE_CLOSE_PROCESS_REPLY
{
    WUDFMESSAGE_REPLY_HEADER Header;
} WDFPROCMGMT_MESSAGE_CLOSE_PROCESS_REPLY, *PWDFPROCMGMT_MESSAGE_CLOSE_PROCESS_REPLY;

typedef struct _WDFPROCMGMT_MESSAGE_CONTROL_OBJECT_NAME
{
    WUDFMESSAGE_HEADER Header;
    WUDF_SERVICE_TYPE ServiceType;
    ULONG ControlObjectNameOffset;
} WDFPROCMGMT_MESSAGE_CONTROL_OBJECT_NAME, *PWDFPROCMGMT_MESSAGE_CONTROL_OBJECT_NAME;

typedef struct _WDFPROCMGMT_MESSAGE_CONTROL_OBJECT_NAME_REPLY
{
    WUDFMESSAGE_REPLY_HEADER Header;
} WDFPROCMGMT_MESSAGE_CONTROL_OBJECT_NAME_REPLY, *PWDFPROCMGMT_MESSAGE_CONTROL_OBJECT_NAME_REPLY;

typedef struct _WDFPROCMGMT_MESSAGE_OPEN_PROCESS
{
    WUDFMESSAGE_HEADER Header;
    ULONG PdoNameOffset;
    WUDF_SERVICE_TYPE ServiceType;
    ULONG KernelSvcNameOffset;
} WDFPROCMGMT_MESSAGE_OPEN_PROCESS, *PWDFPROCMGMT_MESSAGE_OPEN_PROCESS;

typedef struct _WDFPROCMGMT_MESSAGE_OPEN_PROCESS_REPLY
{
    WUDFMESSAGE_REPLY_HEADER Header;
    PVOID ProcessHandle;
} WDFPROCMGMT_MESSAGE_OPEN_PROCESS_REPLY, *PWDFPROCMGMT_MESSAGE_OPEN_PROCESS_REPLY;

typedef struct _WDFPROCMGMT_MESSAGE_QUERY_PROCESS
{
    WUDFMESSAGE_HEADER Header;
    ULONG PdoNameOffset;
    WUDF_SERVICE_TYPE ServiceType;
    ULONG KernelSvcNameOffset;
} WDFPROCMGMT_MESSAGE_QUERY_PROCESS, *PWDFPROCMGMT_MESSAGE_QUERY_PROCESS;

typedef struct _WDFPROCMGMT_MESSAGE_QUERY_PROCESS_REPLY
{
    WUDFMESSAGE_REPLY_HEADER Header;
    ULONG ProcessTimeout;
    ULONG DebugModeFlags;
} WDFPROCMGMT_MESSAGE_QUERY_PROCESS_REPLY, *PWDFPROCMGMT_MESSAGE_QUERY_PROCESS_REPLY;

/* Buffer of the control request that hands a host process to the reflector */

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable:4200)
#endif

typedef struct _WDFPROCMGMT_IOCTL_SET_PROCESS_ID
{
    WUDFMESSAGE_HEADER Header;
    PVOID ProcessHandle;
    ULONG ProcessTimeout;
    ULONG DebugModeFlags;
    WCHAR IoEventPortName[128];
    WCHAR IoCancelPortName[128];
    WCHAR SystemEventPortName[128];
    WCHAR NonStateChangingEventPortName[128];
    WCHAR LifetimeId[39];
    WUDF_SERVICE_TYPE ServiceType;
    WCHAR PdoName[];
} WDFPROCMGMT_IOCTL_SET_PROCESS_ID, *PWDFPROCMGMT_IOCTL_SET_PROCESS_ID;

#ifdef _MSC_VER
#pragma warning(pop)
#endif

#ifdef __cplusplus
}
#endif
