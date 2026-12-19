/*
 * PROJECT:     ReactOS Remote Desktop Services
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Remote display devices of the sessions and their indirect display driver
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "termsrv.h"

#include <initguid.h>
#include <devpropdef.h>
#include <devpkey.h>
#include <devguid.h>
#include <cfgmgr32.h>
#include <ntddvdeo.h>

#define NDEBUG
#include <debug.h>

/* Problems PnP clears up by itself, they do not fail the display */
#ifndef CM_PROB_CONSOLE_LOCKED
#define CM_PROB_CONSOLE_LOCKED      0x00000037
#endif
#ifndef CM_PROB_NEED_CLASS_CONFIG
#define CM_PROB_NEED_CLASS_CONFIG   0x00000038
#endif

/* How often the devices of the waiting displays are looked at */
#define TS_DISPLAY_POLL_INTERVAL    250

/* csrss creates the devices as software devices of this enumerator */
#define TS_DISPLAY_DEVICE_PREFIX    L"SWD\\RemoteDisplayEnum\\"

/* What came with an event */
#define TS_DISPLAY_DATA_INTERFACE   0x01
#define TS_DISPLAY_DATA_HOST_PID    0x02
#define TS_DISPLAY_DATA_PROBLEM     0x04

/* DEVPKEY_Device_TerminalLuid, binary */
static const DEVPROPKEY TsTerminalLuidKey =
{
    { 0xc50a3f10, 0xaa5c, 0x4247, { 0xb8, 0x30, 0xd6, 0xa6, 0xf8, 0xea, 0xa3, 0x10 } }, 2
};

/* DEVPKEY_Device_WudfHostProcessId, the WUDFHost that runs the driver */
static const DEVPROPKEY TsWudfHostProcessIdKey =
{
    { 0x5d274563, 0x08ec, 0x4bf0, { 0xad, 0x31, 0xd0, 0xa6, 0xf6, 0xe0, 0xb2, 0xd2 } }, 2
};

typedef enum _TS_DISPLAY_STATE
{
    TsDisplayStopped,
    TsDisplayFailed,
    TsDisplayStarted,
    TsDisplayUnloaded,
    TsDisplayDetached,
    TsDisplayAttached,
    TsDisplayAttachPending,
    TsDisplayStartedLate,
    TsDisplayDetachedFailed,
    TsDisplayNoChange,
    TsDisplayUnexpected
} TS_DISPLAY_STATE;

typedef enum _TS_DISPLAY_EVENT
{
    TsDisplayDeviceStarted,
    TsDisplayDeviceRemoved,
    TsDisplayDeviceProblem,
    TsDisplayInterfaceRemoved,
    TsDisplayInterfaceArrived
} TS_DISPLAY_EVENT;

typedef enum _TS_DISPLAY_WORK
{
    TsDisplayWorkArrival,
    TsDisplayWorkRemoval,
    TsDisplayWorkProblem,
    TsDisplayWorkTimeout
} TS_DISPLAY_WORK;

typedef struct _TS_DISPLAY_EVENT_DATA
{
    ULONG Valid;
    PCWSTR Interface;
    ULONG HostProcessId;
    ULONG ProblemCode;
} TS_DISPLAY_EVENT_DATA, *PTS_DISPLAY_EVENT_DATA;

/* The display device of one connect of a session, CRemoteDisplayDeviceContext on Windows */
class CTsDisplayDevice
{
public:
    LIST_ENTRY Entry;

    CTsDisplayDevice();
    ~CTsDisplayDevice();

    ULONG AddRef();
    ULONG Release();

    HRESULT Initialize(
        _In_ CTsConnection *Host,
        _In_ PCWSTR InstanceId,
        _In_ ULONG SessionId,
        _In_ const LUID *TerminalLuid);
    VOID Poll();
    VOID Terminate();
    VOID WaitForUnload();
    VOID RunWork(_In_ TS_DISPLAY_WORK Work, _In_ PCWSTR Interface);
    BOOL IsTerminated() const { return m_Terminated; }

    static VOID CALLBACK TimerCallback(
        _Inout_ PTP_CALLBACK_INSTANCE Instance,
        _Inout_opt_ PVOID Context,
        _Inout_ PTP_TIMER Timer);

private:
    LONG m_Ref;
    CRITICAL_SECTION m_Lock;
    CTsConnection *m_Host;
    ULONG m_SessionId;
    ULONGLONG m_TerminalLuid;
    WCHAR m_InstanceId[200];
    WCHAR m_DeviceId[MAX_DEVICE_ID_LEN];
    WCHAR m_Interface[TS_DISPLAY_INTERFACE_LENGTH];
    ULONG m_HostProcessId;
    ULONG m_ProblemCode;
    TS_DISPLAY_STATE m_State;
    TS_DISPLAY_STATE m_PreviousState;
    HANDLE m_Unloaded;
    PTP_TIMER m_Timer;
    BOOL m_Terminated;

    /* What the monitor saw last, only the monitor thread touches these */
    BOOL m_Seen;
    ULONG m_SeenStatus;
    ULONG m_SeenProblem;
    WCHAR m_SeenInterface[TS_DISPLAY_INTERFACE_LENGTH];

    VOID InsertEvent(_In_ TS_DISPLAY_EVENT Event, _In_opt_ PTS_DISPLAY_EVENT_DATA Data);
    TS_DISPLAY_STATE Enter(_In_ TS_DISPLAY_STATE State, _In_opt_ PTS_DISPLAY_EVENT_DATA Data);
    HRESULT Dispatch(_In_ TS_DISPLAY_WORK Work);
    VOID Detach(_Out_ CTsConnection **Host, _Out_ PTP_TIMER *Timer);
    VOID EvaluateDevice(_In_ ULONG Status, _In_ ULONG Problem, _In_ DEVINST Instance);
};

typedef struct _TS_DISPLAY_WORK_ITEM
{
    CTsDisplayDevice *Device;
    TS_DISPLAY_WORK Work;
    WCHAR Interface[TS_DISPLAY_INTERFACE_LENGTH];
} TS_DISPLAY_WORK_ITEM, *PTS_DISPLAY_WORK_ITEM;

/* The monitor: one thread that watches every registered display device */
static CRITICAL_SECTION TsDisplayLock;
static LIST_ENTRY TsDisplayDevices;
static HANDLE TsDisplayThread;
static HANDLE TsDisplayWake;
static HANDLE TsDisplayQuit;
static BOOL TsDisplayReady;

/* FUNCTIONS ****************************************************************/

/* How the device of a display moves on an event, the transient states take none */
static
TS_DISPLAY_STATE
TsDisplayNextState(
    _In_ TS_DISPLAY_STATE State,
    _In_ TS_DISPLAY_EVENT Event)
{
    switch (State)
    {
        case TsDisplayStopped:
            if (Event == TsDisplayDeviceStarted)
                return TsDisplayStarted;
            if (Event == TsDisplayDeviceProblem)
                return TsDisplayFailed;
            if (Event == TsDisplayInterfaceArrived)
                return TsDisplayAttachPending;
            return TsDisplayNoChange;

        case TsDisplayStarted:
            if (Event == TsDisplayDeviceRemoved)
                return TsDisplayUnloaded;
            if (Event == TsDisplayDeviceProblem)
                return TsDisplayFailed;
            if (Event == TsDisplayInterfaceArrived)
                return TsDisplayAttached;
            return TsDisplayNoChange;

        case TsDisplayAttachPending:
            if (Event == TsDisplayDeviceStarted)
                return TsDisplayStartedLate;
            if (Event == TsDisplayDeviceRemoved)
                return TsDisplayUnloaded;
            if (Event == TsDisplayDeviceProblem)
                return TsDisplayFailed;
            return TsDisplayNoChange;

        case TsDisplayAttached:
            if (Event == TsDisplayDeviceRemoved || Event == TsDisplayInterfaceRemoved)
                return TsDisplayDetached;
            if (Event == TsDisplayDeviceProblem)
                return TsDisplayDetachedFailed;
            return TsDisplayNoChange;

        case TsDisplayDetached:
            if (Event == TsDisplayDeviceRemoved || Event == TsDisplayInterfaceRemoved)
                return TsDisplayUnloaded;
            if (Event == TsDisplayDeviceProblem)
                return TsDisplayFailed;
            return TsDisplayNoChange;

        case TsDisplayUnloaded:
            return TsDisplayNoChange;

        default:
            return TsDisplayUnexpected;
    }
}

/* PnP retries these on its own, so they are no reason to give up on the display */
static
BOOL
TsDisplayProblemIsTransient(
    _In_ ULONG Problem)
{
    switch (Problem)
    {
        case CM_PROB_NOT_CONFIGURED:
        case CM_PROB_WAITING_ON_DEPENDENCY:
        case CM_PROB_CONSOLE_LOCKED:
        case CM_PROB_NEED_CLASS_CONFIG:
            return TRUE;

        default:
            return FALSE;
    }
}

static
VOID
CALLBACK
TsDisplayWorkCallback(
    _Inout_ PTP_CALLBACK_INSTANCE Instance,
    _Inout_opt_ PVOID Context)
{
    PTS_DISPLAY_WORK_ITEM Item = (PTS_DISPLAY_WORK_ITEM)Context;
    BOOL Uninitialize;

    UNREFERENCED_PARAMETER(Instance);

    if (!Item)
        return;

    Uninitialize = SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED));

    Item->Device->RunWork(Item->Work, Item->Interface);
    Item->Device->Release();
    HeapFree(GetProcessHeap(), 0, Item);

    if (Uninitialize)
        CoUninitialize();
}

CTsDisplayDevice::CTsDisplayDevice()
{
    InitializeListHead(&Entry);
    m_Ref = 1;
    InitializeCriticalSection(&m_Lock);
    m_Host = NULL;
    m_SessionId = 0;
    m_TerminalLuid = 0;
    m_InstanceId[0] = UNICODE_NULL;
    m_DeviceId[0] = UNICODE_NULL;
    m_Interface[0] = UNICODE_NULL;
    m_HostProcessId = 0;
    m_ProblemCode = 0;
    m_State = TsDisplayStopped;
    m_PreviousState = TsDisplayStopped;
    m_Unloaded = NULL;
    m_Timer = NULL;
    m_Terminated = FALSE;
    m_Seen = FALSE;
    m_SeenStatus = 0;
    m_SeenProblem = 0;
    m_SeenInterface[0] = UNICODE_NULL;
}

CTsDisplayDevice::~CTsDisplayDevice()
{
    Terminate();

    if (m_Unloaded)
        CloseHandle(m_Unloaded);
    DeleteCriticalSection(&m_Lock);
}

ULONG
CTsDisplayDevice::AddRef()
{
    return InterlockedIncrement(&m_Ref);
}

ULONG
CTsDisplayDevice::Release()
{
    ULONG Ref = InterlockedDecrement(&m_Ref);

    if (!Ref)
        delete this;
    return Ref;
}

/**
 * @brief Arms the display of a connect: the driver gets TS_DISPLAY_START_TIMEOUT to come up.
 *
 * @param[in] Host The connection the session display belongs to.
 * @param[in] InstanceId Instance id csrss creates the device with.
 * @param[in] SessionId The session taking the connection.
 * @param[in] TerminalLuid The LUID csrss puts on the device.
 */
HRESULT
CTsDisplayDevice::Initialize(
    _In_ CTsConnection *Host,
    _In_ PCWSTR InstanceId,
    _In_ ULONG SessionId,
    _In_ const LUID *TerminalLuid)
{
    FILETIME Due;
    LARGE_INTEGER Relative;
    HRESULT Result;

    /* Signaled while no driver is loaded */
    m_Unloaded = CreateEventW(NULL, TRUE, TRUE, NULL);
    if (!m_Unloaded)
        return HRESULT_FROM_WIN32(GetLastError());

    m_SessionId = SessionId;
    m_TerminalLuid = ((ULONGLONG)(ULONG)TerminalLuid->HighPart << 32) | TerminalLuid->LowPart;

    Result = StringCchCopyW(m_InstanceId, ARRAYSIZE(m_InstanceId), InstanceId);
    if (FAILED(Result))
        return Result;

    Result = StringCchPrintfW(m_DeviceId, ARRAYSIZE(m_DeviceId), L"%s%s", TS_DISPLAY_DEVICE_PREFIX, InstanceId);
    if (FAILED(Result))
        return Result;

    m_Timer = CreateThreadpoolTimer(TimerCallback, this, NULL);
    if (!m_Timer)
        return HRESULT_FROM_WIN32(GetLastError());

    Host->AddRef();
    m_Host = Host;

    Relative.QuadPart = -(LONGLONG)TS_DISPLAY_START_TIMEOUT * 10000;
    Due.dwLowDateTime = Relative.LowPart;
    Due.dwHighDateTime = (DWORD)Relative.HighPart;
    SetThreadpoolTimer(m_Timer, &Due, 0, 0);

    return S_OK;
}

/* Takes the host and the timer away, the caller lets go of them outside the lock */
VOID
CTsDisplayDevice::Detach(
    _Out_ CTsConnection **Host,
    _Out_ PTP_TIMER *Timer)
{
    m_Terminated = TRUE;
    *Host = m_Host;
    *Timer = m_Timer;
    m_Host = NULL;
    m_Timer = NULL;
}

static
VOID
TsDisplayCloseTimer(
    _In_opt_ PTP_TIMER Timer)
{
    if (!Timer)
        return;

    SetThreadpoolTimer(Timer, NULL, 0, 0);
    WaitForThreadpoolTimerCallbacks(Timer, TRUE);
    CloseThreadpoolTimer(Timer);
}

/* No more events for this display, the monitor drops it on its next pass */
VOID
CTsDisplayDevice::Terminate()
{
    CTsConnection *Host;
    PTP_TIMER Timer;

    EnterCriticalSection(&m_Lock);
    Detach(&Host, &Timer);
    LeaveCriticalSection(&m_Lock);

    /* Nothing reports the unload any more, nobody may wait for it */
    if (m_Unloaded)
        SetEvent(m_Unloaded);

    TsDisplayCloseTimer(Timer);
    if (Host)
        Host->Release();
}

/* A closing terminal gives the driver time to unload before the protocol goes */
VOID
CTsDisplayDevice::WaitForUnload()
{
    DWORD Wait;

    Wait = WaitForSingleObject(m_Unloaded, TS_DISPLAY_UNLOAD_TIMEOUT);
    if (Wait != WAIT_OBJECT_0)
        DPRINT1("termsrv: display driver of session %lu did not unload, %lu\n", m_SessionId, Wait);
}

/* Hands an outcome of the state machine to a worker, the protocol is never called with the lock held */
HRESULT
CTsDisplayDevice::Dispatch(
    _In_ TS_DISPLAY_WORK Work)
{
    PTS_DISPLAY_WORK_ITEM Item;
    HRESULT Result;

    Item = (PTS_DISPLAY_WORK_ITEM)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Item));
    if (!Item)
        return E_OUTOFMEMORY;

    AddRef();
    Item->Device = this;
    Item->Work = Work;
    if (Work == TsDisplayWorkArrival)
        StringCchCopyW(Item->Interface, ARRAYSIZE(Item->Interface), m_Interface);

    if (TrySubmitThreadpoolCallback(TsDisplayWorkCallback, Item, NULL))
        return S_OK;

    Result = HRESULT_FROM_WIN32(GetLastError());
    Release();
    HeapFree(GetProcessHeap(), 0, Item);
    return Result;
}

VOID
CALLBACK
CTsDisplayDevice::TimerCallback(
    _Inout_ PTP_CALLBACK_INSTANCE Instance,
    _Inout_opt_ PVOID Context,
    _Inout_ PTP_TIMER Timer)
{
    CTsDisplayDevice *This = static_cast<CTsDisplayDevice *>(Context);

    UNREFERENCED_PARAMETER(Instance);
    UNREFERENCED_PARAMETER(Timer);

    if (This)
        This->Dispatch(TsDisplayWorkTimeout);
}

/* Runs on a worker: the connection learns what happened, a failure takes the session down */
VOID
CTsDisplayDevice::RunWork(
    _In_ TS_DISPLAY_WORK Work,
    _In_ PCWSTR Interface)
{
    CTsConnection *Host;
    HRESULT Result;

    EnterCriticalSection(&m_Lock);
    Host = m_Host;
    if (Host)
        Host->AddRef();
    LeaveCriticalSection(&m_Lock);

    if (!Host)
        return;

    switch (Work)
    {
        case TsDisplayWorkArrival:
            Result = Host->OnDisplayDeviceArrival(Interface, m_SessionId);
            if (FAILED(Result))
            {
                DPRINT1("termsrv: driver load of session %lu failed, 0x%08lx\n", m_SessionId, Result);
                Host->DisconnectSession(TS_DISCONNECT_DISPLAY_OPEN_FAILED);
            }
            break;

        case TsDisplayWorkRemoval:
            Host->OnDisplayDeviceRemoval(m_SessionId);
            break;

        case TsDisplayWorkProblem:
            DPRINT1("termsrv: display of session %lu failed with problem %lu\n", m_SessionId, m_ProblemCode);
            Host->DisconnectSession(TS_DISCONNECT_DISPLAY_PROBLEM);
            break;

        case TsDisplayWorkTimeout:
            DPRINT1("termsrv: display driver of session %lu did not start in time\n", m_SessionId);
            Host->DisconnectSession(TS_DISCONNECT_DISPLAY_START_TIMEOUT);
            break;
    }

    Host->Release();
}

/* What entering a state does, returns the state that follows right away */
TS_DISPLAY_STATE
CTsDisplayDevice::Enter(
    _In_ TS_DISPLAY_STATE State,
    _In_opt_ PTS_DISPLAY_EVENT_DATA Data)
{
    CTsConnection *Host;
    PTP_TIMER Timer;

    switch (State)
    {
        case TsDisplayFailed:
            if (Data && (Data->Valid & TS_DISPLAY_DATA_PROBLEM))
                m_ProblemCode = Data->ProblemCode;
            Dispatch(TsDisplayWorkProblem);
            return TsDisplayUnloaded;

        case TsDisplayStarted:
        case TsDisplayStartedLate:
            if (Data && (Data->Valid & TS_DISPLAY_DATA_HOST_PID))
                m_HostProcessId = Data->HostProcessId;
            DPRINT1("termsrv: display %S of session %lu started, WUDFHost %lu\n",
                    m_InstanceId,
                    m_SessionId,
                    m_HostProcessId);
            if (State == TsDisplayStartedLate)
                return TsDisplayAttached;
            ResetEvent(m_Unloaded);
            return TsDisplayNoChange;

        case TsDisplayUnloaded:
            DPRINT1("termsrv: display %S of session %lu is gone\n", m_InstanceId, m_SessionId);
            SetEvent(m_Unloaded);

            /* The host is let go of by InsertEvent once the lock is dropped */
            Detach(&Host, &Timer);
            TsDisplayCloseTimer(Timer);
            m_Host = Host;
            return TsDisplayNoChange;

        case TsDisplayDetached:
        case TsDisplayDetachedFailed:
            DPRINT1("termsrv: display interface of session %lu removed\n", m_SessionId);
            Dispatch(TsDisplayWorkRemoval);
            if (State == TsDisplayDetachedFailed)
                return TsDisplayFailed;
            return TsDisplayNoChange;

        case TsDisplayAttached:
        case TsDisplayAttachPending:
            if (Data && (Data->Valid & TS_DISPLAY_DATA_INTERFACE))
            {
                if (FAILED(StringCchCopyW(m_Interface, ARRAYSIZE(m_Interface), Data->Interface)))
                    return TsDisplayNoChange;
            }

            if (State == TsDisplayAttachPending)
            {
                ResetEvent(m_Unloaded);
                return TsDisplayNoChange;
            }

            DPRINT1("termsrv: display driver of session %lu loaded, %S\n", m_SessionId, m_Interface);
            if (SUCCEEDED(Dispatch(TsDisplayWorkArrival)))
            {
                Timer = m_Timer;
                m_Timer = NULL;
                TsDisplayCloseTimer(Timer);
            }
            return TsDisplayNoChange;

        default:
            return TsDisplayNoChange;
    }
}

VOID
CTsDisplayDevice::InsertEvent(
    _In_ TS_DISPLAY_EVENT Event,
    _In_opt_ PTS_DISPLAY_EVENT_DATA Data)
{
    CTsConnection *Host = NULL;
    TS_DISPLAY_STATE Next;

    EnterCriticalSection(&m_Lock);
    if (m_Terminated)
    {
        LeaveCriticalSection(&m_Lock);
        return;
    }

    Next = TsDisplayNextState(m_State, Event);
    if (Next == TsDisplayUnexpected)
        DPRINT1("termsrv: display event %d in state %d\n", Event, m_State);

    while (Next < TsDisplayNoChange)
    {
        DPRINT("termsrv: display of session %lu goes from %d to %d on %d\n", m_SessionId, m_State, Next, Event);
        m_PreviousState = m_State;
        m_State = Next;
        Next = Enter(Next, Data);
    }

    /* The unloaded state parks the host here when it detaches */
    if (m_Terminated)
    {
        Host = m_Host;
        m_Host = NULL;
    }
    LeaveCriticalSection(&m_Lock);

    if (Host)
        Host->Release();
}

/* Device side of the PnP update, what the device query of Windows makes of one */
VOID
CTsDisplayDevice::EvaluateDevice(
    _In_ ULONG Status,
    _In_ ULONG Problem,
    _In_ DEVINST Instance)
{
    TS_DISPLAY_EVENT_DATA Data;
    DEVPROPTYPE Type;
    ULONG HostProcessId = 0;
    ULONG Size = sizeof(HostProcessId);

    ZeroMemory(&Data, sizeof(Data));

    if (Status & DN_HAS_PROBLEM)
    {
        if (TsDisplayProblemIsTransient(Problem))
        {
            DPRINT("termsrv: display %S has transient problem %lu\n", m_InstanceId, Problem);
            return;
        }

        DPRINT1("termsrv: display %S of session %lu has problem %lu\n", m_InstanceId, m_SessionId, Problem);
        Data.Valid = TS_DISPLAY_DATA_PROBLEM;
        Data.ProblemCode = Problem;
        InsertEvent(TsDisplayDeviceProblem, &Data);
        return;
    }

    if (!(Status & DN_STARTED))
        return;

    if (CM_Get_DevNode_PropertyW(Instance,
                                 &TsWudfHostProcessIdKey,
                                 &Type,
                                 (PBYTE)&HostProcessId,
                                 &Size,
                                 0) == CR_SUCCESS &&
        Type == DEVPROP_TYPE_UINT32 &&
        Size == sizeof(HostProcessId))
    {
        Data.Valid = TS_DISPLAY_DATA_HOST_PID;
        Data.HostProcessId = HostProcessId;
    }

    InsertEvent(TsDisplayDeviceStarted, &Data);
}

/* The devnode csrss made for this connect, present and still carrying our terminal LUID */
static
BOOL
TsDisplayFindDevice(
    _In_ PCWSTR DeviceId,
    _In_ ULONGLONG TerminalLuid,
    _Out_ PDEVINST Instance,
    _Out_ PULONG Status,
    _Out_ PULONG Problem)
{
    ULONGLONG Luid = 0;
    ULONG SessionId = 0;
    DEVPROPTYPE Type;
    ULONG Size;

    *Status = 0;
    *Problem = 0;

    if (CM_Locate_DevNodeW(Instance, (DEVINSTID_W)DeviceId, CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS)
        return FALSE;

    /* Only a device the kernel has a node for is present */
    if (CM_Get_DevNode_Status(Status, Problem, *Instance, 0) != CR_SUCCESS)
        return FALSE;

    Size = sizeof(Luid);
    if (CM_Get_DevNode_PropertyW(*Instance, &TsTerminalLuidKey, &Type, (PBYTE)&Luid, &Size, 0) != CR_SUCCESS ||
        Type != DEVPROP_TYPE_BINARY ||
        Size != sizeof(Luid) ||
        Luid != TerminalLuid)
    {
        return FALSE;
    }

    Size = sizeof(SessionId);
    if (CM_Get_DevNode_PropertyW(*Instance, &DEVPKEY_Device_SessionId, &Type, (PBYTE)&SessionId, &Size, 0) != CR_SUCCESS ||
        Type != DEVPROP_TYPE_UINT32)
    {
        return FALSE;
    }

    return TRUE;
}

/* The device is only a display once its driver put it in the display class */
static
BOOL
TsDisplayIsDisplayClass(
    _In_ DEVINST Instance)
{
    WCHAR Text[40];
    ULONG Size = sizeof(Text);
    ULONG Type;
    GUID Class;

    if (CM_Get_DevNode_Registry_PropertyW(Instance, CM_DRP_CLASSGUID, &Type, Text, &Size, 0) != CR_SUCCESS ||
        Type != REG_SZ)
    {
        return FALSE;
    }

    Text[ARRAYSIZE(Text) - 1] = UNICODE_NULL;
    if (FAILED(IIDFromString(Text, &Class)))
        return FALSE;

    return IsEqualGUID(Class, GUID_DEVCLASS_DISPLAY);
}

/* IndirectKmd publishes the terminal LUID on each display interface. */
static
VOID
TsDisplayFindInterface(
    _In_ PCWSTR DeviceId,
    _In_ ULONGLONG TerminalLuid,
    _Out_writes_(Count) PWSTR Interface,
    _In_ ULONG Count)
{
    PWSTR List;
    ULONG Length = 0;

    Interface[0] = UNICODE_NULL;

    if (CM_Get_Device_Interface_List_SizeW(&Length,
                                           (LPGUID)&GUID_INDIRECT_DISPLAY_DEVICE_ARRIVAL,
                                           (DEVINSTID_W)DeviceId,
                                           CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS ||
        Length <= 1)
    {
        return;
    }

    List = (PWSTR)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Length * sizeof(WCHAR));
    if (!List)
        return;

    if (CM_Get_Device_Interface_ListW((LPGUID)&GUID_INDIRECT_DISPLAY_DEVICE_ARRIVAL,
                                      (DEVINSTID_W)DeviceId,
                                      List,
                                      Length,
                                      CM_GET_DEVICE_INTERFACE_LIST_PRESENT) == CR_SUCCESS)
    {
        for (PCWSTR Path = List; Path < List + Length && *Path; )
        {
            ULONGLONG Luid;
            ULONG Size = sizeof(Luid);
            DEVPROPTYPE Type;
            SIZE_T Chars;

            if (FAILED(StringCchLengthW(Path, List + Length - Path, &Chars)))
                break;

            if (CM_Get_Device_Interface_PropertyW(Path, &TsTerminalLuidKey, &Type,
                                                  (PBYTE)&Luid, &Size, 0) == CR_SUCCESS &&
                Type == DEVPROP_TYPE_BINARY && Size == sizeof(Luid) && Luid == TerminalLuid &&
                Chars < Count)
            {
                StringCchCopyW(Interface, Count, Path);
                break;
            }
            Path += Chars + 1;
        }
    }

    HeapFree(GetProcessHeap(), 0, List);
}

/**
 * @brief
 * One look at the device and its interface. Changes turn into the events the
 * device and interface queries of CDisplayDevicePnpMonitor would report.
 */
VOID
CTsDisplayDevice::Poll()
{
    WCHAR Interface[TS_DISPLAY_INTERFACE_LENGTH];
    TS_DISPLAY_EVENT_DATA Data;
    DEVINST Instance = 0;
    ULONG Status, Problem;
    BOOL Present;

    Interface[0] = UNICODE_NULL;

    Present = TsDisplayFindDevice(m_DeviceId, m_TerminalLuid, &Instance, &Status, &Problem);
    if (Present)
    {
        TsDisplayFindInterface(m_DeviceId, m_TerminalLuid, Interface, ARRAYSIZE(Interface));
        Present = TsDisplayIsDisplayClass(Instance);
    }

    /* The interfaces of a device go away with it */
    if (!Interface[0] && m_SeenInterface[0])
    {
        m_SeenInterface[0] = UNICODE_NULL;
        InsertEvent(TsDisplayInterfaceRemoved, NULL);
    }

    if (!Present)
    {
        if (m_Seen)
        {
            m_Seen = FALSE;
            InsertEvent(TsDisplayDeviceRemoved, NULL);
        }
        return;
    }

    if (!m_Seen || Status != m_SeenStatus || Problem != m_SeenProblem)
    {
        if (!m_Seen)
        {
            DPRINT1("termsrv: display %S of session %lu seen, status 0x%lx problem %lu\n",
                    m_InstanceId,
                    m_SessionId,
                    Status,
                    Problem);
        }

        m_Seen = TRUE;
        m_SeenStatus = Status;
        m_SeenProblem = Problem;
        EvaluateDevice(Status, Problem, Instance);
    }

    if (Interface[0] && wcscmp(Interface, m_SeenInterface) != 0)
    {
        DPRINT1("termsrv: display interface %S enabled\n", Interface);
        StringCchCopyW(m_SeenInterface, ARRAYSIZE(m_SeenInterface), Interface);

        ZeroMemory(&Data, sizeof(Data));
        Data.Valid = TS_DISPLAY_DATA_INTERFACE;
        Data.Interface = m_SeenInterface;
        InsertEvent(TsDisplayInterfaceArrived, &Data);
    }
}

/* The monitor thread: looks at the registered displays until none is left waiting */
static
DWORD
WINAPI
TsDisplayMonitorThread(
    _In_ PVOID Parameter)
{
    HANDLE Handles[2];
    CTsDisplayDevice **Devices;
    CTsDisplayDevice *Device;
    PLIST_ENTRY Entry, Next;
    ULONG Count, Index, Waiting;
    DWORD Wait;

    UNREFERENCED_PARAMETER(Parameter);

    Handles[0] = TsDisplayQuit;
    Handles[1] = TsDisplayWake;
    Waiting = 0;

    for (;;)
    {
        Wait = WaitForMultipleObjects(ARRAYSIZE(Handles),
                                      Handles,
                                      FALSE,
                                      Waiting ? TS_DISPLAY_POLL_INTERVAL : INFINITE);
        if (Wait == WAIT_OBJECT_0 || Wait == WAIT_FAILED)
            break;

        /* Take a referenced copy, the PnP queries run without the monitor lock */
        EnterCriticalSection(&TsDisplayLock);
        Count = 0;
        for (Entry = TsDisplayDevices.Flink; Entry != &TsDisplayDevices; Entry = Next)
        {
            Next = Entry->Flink;
            Device = CONTAINING_RECORD(Entry, CTsDisplayDevice, Entry);
            if (Device->IsTerminated())
            {
                RemoveEntryList(Entry);
                InitializeListHead(Entry);
                Device->Release();
                continue;
            }
            Count++;
        }

        Devices = NULL;
        if (Count)
            Devices = (CTsDisplayDevice **)HeapAlloc(GetProcessHeap(), 0, Count * sizeof(*Devices));

        Index = 0;
        if (Devices)
        {
            for (Entry = TsDisplayDevices.Flink; Entry != &TsDisplayDevices; Entry = Entry->Flink)
            {
                Device = CONTAINING_RECORD(Entry, CTsDisplayDevice, Entry);
                Device->AddRef();
                Devices[Index++] = Device;
            }
        }
        LeaveCriticalSection(&TsDisplayLock);

        /* Without a copy the list is looked at again on the next interval */
        Waiting = Count;

        for (Count = 0; Count < Index; Count++)
        {
            if (!Devices[Count]->IsTerminated())
                Devices[Count]->Poll();
            Devices[Count]->Release();
        }

        if (Devices)
            HeapFree(GetProcessHeap(), 0, Devices);
    }

    return 0;
}

VOID
TsDisplayMonitorInitialize(VOID)
{
    InitializeCriticalSection(&TsDisplayLock);
    InitializeListHead(&TsDisplayDevices);
    TsDisplayThread = NULL;
    TsDisplayWake = CreateEventW(NULL, FALSE, FALSE, NULL);
    TsDisplayQuit = CreateEventW(NULL, TRUE, FALSE, NULL);
    TsDisplayReady = (TsDisplayWake && TsDisplayQuit);
}

VOID
TsDisplayMonitorShutdown(VOID)
{
    CTsDisplayDevice *Device;
    PLIST_ENTRY Entry;

    if (TsDisplayThread)
    {
        SetEvent(TsDisplayQuit);
        WaitForSingleObject(TsDisplayThread, INFINITE);
        CloseHandle(TsDisplayThread);
        TsDisplayThread = NULL;
    }

    EnterCriticalSection(&TsDisplayLock);
    while (!IsListEmpty(&TsDisplayDevices))
    {
        Entry = RemoveHeadList(&TsDisplayDevices);
        InitializeListHead(Entry);
        Device = CONTAINING_RECORD(Entry, CTsDisplayDevice, Entry);
        LeaveCriticalSection(&TsDisplayLock);

        Device->Terminate();
        Device->Release();

        EnterCriticalSection(&TsDisplayLock);
    }
    TsDisplayReady = FALSE;
    LeaveCriticalSection(&TsDisplayLock);

    if (TsDisplayWake)
        CloseHandle(TsDisplayWake);
    if (TsDisplayQuit)
        CloseHandle(TsDisplayQuit);
    TsDisplayWake = NULL;
    TsDisplayQuit = NULL;
    DeleteCriticalSection(&TsDisplayLock);
}

/* Like CDisplayDevicePnpMonitor::RegisterPnpEventCallback, the thread starts with the first display */
static
HRESULT
TsDisplayMonitorRegister(
    _In_ CTsDisplayDevice *Device)
{
    HRESULT Result = S_OK;

    EnterCriticalSection(&TsDisplayLock);
    if (!TsDisplayReady)
    {
        Result = E_UNEXPECTED;
    }
    else if (!TsDisplayThread)
    {
        TsDisplayThread = CreateThread(NULL, 0, TsDisplayMonitorThread, NULL, 0, NULL);
        if (!TsDisplayThread)
            Result = HRESULT_FROM_WIN32(GetLastError());
    }

    if (SUCCEEDED(Result))
    {
        Device->AddRef();
        InsertTailList(&TsDisplayDevices, &Device->Entry);
        SetEvent(TsDisplayWake);
    }
    LeaveCriticalSection(&TsDisplayLock);

    return Result;
}

/**
 * @brief Like CRemoteTerminal::StartRemoteDisplayDevice: a display context for the
 *        device csrss is about to create, watched until its driver comes and goes.
 *
 * @param[in] Host The connection that gets OnDisplayDeviceArrival and OnDisplayDeviceRemoval.
 * @param[in] InstanceId "<hardware id>&SessionId_NNNN".
 * @param[in] SessionId The session the device is created in.
 * @param[in] TerminalLuid The LUID csrss puts on the device.
 * @param[out] Device The display, released with TsDisplayDeviceRelease.
 */
HRESULT
TsDisplayDeviceStart(
    _In_ CTsConnection *Host,
    _In_ PCWSTR InstanceId,
    _In_ ULONG SessionId,
    _In_ const LUID *TerminalLuid,
    _Outptr_ CTsDisplayDevice **Device)
{
    CTsDisplayDevice *Display;
    HRESULT Result;

    *Device = NULL;

    Display = new CTsDisplayDevice();
    if (!Display)
        return E_OUTOFMEMORY;

    Result = Display->Initialize(Host, InstanceId, SessionId, TerminalLuid);
    if (SUCCEEDED(Result))
        Result = TsDisplayMonitorRegister(Display);

    if (FAILED(Result))
    {
        DPRINT1("termsrv: display %S of session %lu cannot be watched, 0x%08lx\n", InstanceId, SessionId, Result);
        Display->Terminate();
        Display->Release();
        return Result;
    }

    DPRINT1("termsrv: display %S of session %lu waits for its driver\n", InstanceId, SessionId);
    *Device = Display;
    return S_OK;
}

VOID
TsDisplayDeviceWaitForUnload(
    _In_ CTsDisplayDevice *Device)
{
    Device->WaitForUnload();
}

VOID
TsDisplayDeviceTerminate(
    _In_ CTsDisplayDevice *Device)
{
    Device->Terminate();
}

VOID
TsDisplayDeviceRelease(
    _In_ CTsDisplayDevice *Device)
{
    Device->Release();
}
