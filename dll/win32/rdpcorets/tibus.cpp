/*
 * PROJECT:     ReactOS Remote Desktop
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Terminal input bus: TS_INPT software devices and terminpt injection
 */

#include "rdpcorets.h"

WINE_DEFAULT_DEBUG_CHANNEL(rdpcorets);

#define TI_MAX_DEVICE_INDEX 5

static const DEVPROPKEY TiMuidKey = { { TERMINPT_MUID_FMTID }, TERMINPT_MUID_PID };
static const DEVPROPKEY TiSessionDescKey = { { TERMINPT_SESSION_DESC_FMTID }, TERMINPT_SESSION_DESC_PID };

/* Interface classes whose arrival may mean a session device came up */
static const GUID TiWatchedInterfaces[] =
{
    { 0x65A9A6CF, 0x64CD, 0x480B, { 0x84, 0x3E, 0x32, 0xC8, 0x6E, 0x1B, 0xA1, 0x9F } },
    { 0x128568F2, 0x2CA5, 0x4209, { 0x80, 0x3E, 0x45, 0x88, 0x2E, 0x05, 0x05, 0x9B } },
    { 0x884B96C3, 0x56EF, 0x11D1, { 0xBC, 0x8C, 0x00, 0xA0, 0xC9, 0x14, 0x05, 0xDD } },
    { 0x378DE44C, 0x56EF, 0x11D1, { 0xBC, 0x8C, 0x00, 0xA0, 0xC9, 0x14, 0x05, 0xDD } }
};

/* Notifier */

static SRWLOCK TiWatchLock = SRWLOCK_INIT;
static CTiDevice *TiWatchList;
static INIT_ONCE TiNotifyOnce = INIT_ONCE_STATIC_INIT;
static HANDLE TiNotifyStarted;

/* \\?\ROOT#Class#0000#{guid} names the instance ROOT\Class\0000 */
static
BOOL
TiInstanceFromInterface(
    _In_z_ PCWSTR SymbolicLink,
    _Out_writes_(Capacity) PWSTR InstanceId,
    _In_ ULONG Capacity)
{
    PCWSTR Start = SymbolicLink;
    PCWSTR End;
    ULONG Length;

    /* Device arrivals can carry either an NT or a Win32 interface path. */
    if (wcsncmp(Start, L"\\??\\", 4) == 0 ||
        wcsncmp(Start, L"\\\\?\\", 4) == 0 ||
        wcsncmp(Start, L"\\\\.\\", 4) == 0)
        Start += 4;

    End = wcsstr(Start, L"#{");
    if (!End)
        return FALSE;
    Length = (ULONG)(End - Start);
    if (Length == 0 || Length >= Capacity)
        return FALSE;

    for (ULONG i = 0; i < Length; i++)
        InstanceId[i] = (Start[i] == L'#') ? L'\\' : Start[i];
    InstanceId[Length] = UNICODE_NULL;
    return TRUE;
}

static
VOID
TiOnInterfaceArrival(
    _In_z_ PCWSTR SymbolicLink)
{
    WCHAR InstanceId[MAX_DEVICE_ID_LEN];
    DEVPROPTYPE Type;
    DEVINST DevInst;
    ULONG Size = sizeof(GUID);
    GUID Muid;

    if (!TiInstanceFromInterface(SymbolicLink, InstanceId, _countof(InstanceId)) ||
        CM_Locate_DevNodeW(&DevInst, InstanceId, CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS ||
        CM_Get_DevNode_PropertyW(DevInst, &TiMuidKey, &Type, (PBYTE)&Muid, &Size, 0) != CR_SUCCESS ||
        Type != DEVPROP_TYPE_GUID)
    {
        return;
    }

    AcquireSRWLockShared(&TiWatchLock);
    for (CTiDevice *Device = TiWatchList; Device; Device = Device->m_NextWatch)
    {
        if (IsEqualGUID(Device->m_Muid, Muid))
            SetEvent(Device->m_Arrived);
    }
    ReleaseSRWLockShared(&TiWatchLock);
}

static
LRESULT
CALLBACK
TiNotifyWindowProc(
    _In_ HWND Window,
    _In_ UINT Message,
    _In_ WPARAM wParam,
    _In_ LPARAM lParam)
{
    PDEV_BROADCAST_DEVICEINTERFACE_W Broadcast;

    if (Message == WM_DEVICECHANGE && wParam == DBT_DEVICEARRIVAL && lParam)
    {
        Broadcast = (PDEV_BROADCAST_DEVICEINTERFACE_W)lParam;
        if (Broadcast->dbcc_devicetype == DBT_DEVTYP_DEVICEINTERFACE)
            TiOnInterfaceArrival(Broadcast->dbcc_name);
        return TRUE;
    }
    return DefWindowProcW(Window, Message, wParam, lParam);
}

/* Window thread that owns the device interface registrations */
static
DWORD
WINAPI
TiNotifyThread(
    _In_ LPVOID Context)
{
    DEV_BROADCAST_DEVICEINTERFACE_W Filter;
    WNDCLASSEXW Class;
    HMODULE Module = NULL;
    HWND Window;
    MSG Message;

    UNREFERENCED_PARAMETER(Context);

    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCWSTR)TiNotifyWindowProc,
                       &Module);

    ZeroMemory(&Class, sizeof(Class));
    Class.cbSize = sizeof(Class);
    Class.lpfnWndProc = TiNotifyWindowProc;
    Class.hInstance = Module;
    Class.lpszClassName = L"TiBusUpdate";
    RegisterClassExW(&Class);

    Window = CreateWindowExW(0, L"TiBusUpdate", L"TiBusUpdate", 0, 0, 0, 0, 0, NULL, NULL, Module, NULL);
    if (!Window)
    {
        ERR("No device notification window: %lu\n", GetLastError());
        SetEvent(TiNotifyStarted);
        return 0;
    }

    for (ULONG i = 0; i < _countof(TiWatchedInterfaces); i++)
    {
        ZeroMemory(&Filter, sizeof(Filter));
        Filter.dbcc_size = sizeof(Filter);
        Filter.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
        Filter.dbcc_classguid = TiWatchedInterfaces[i];
        if (!RegisterDeviceNotificationW(Window, &Filter, DEVICE_NOTIFY_WINDOW_HANDLE))
            WARN("Interface notification %lu failed: %lu\n", i, GetLastError());
    }
    SetEvent(TiNotifyStarted);

    while (GetMessageW(&Message, NULL, 0, 0) > 0)
    {
        TranslateMessage(&Message);
        DispatchMessageW(&Message);
    }
    return 0;
}

static
BOOL
CALLBACK
TiStartNotifier(
    _Inout_ PINIT_ONCE InitOnce,
    _Inout_opt_ PVOID Parameter,
    _Outptr_opt_result_maybenull_ PVOID *Context)
{
    HANDLE Thread;

    UNREFERENCED_PARAMETER(InitOnce);
    UNREFERENCED_PARAMETER(Parameter);
    UNREFERENCED_PARAMETER(Context);

    TiNotifyStarted = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!TiNotifyStarted)
        return FALSE;

    Thread = CreateThread(NULL, 0, TiNotifyThread, NULL, 0, NULL);
    if (!Thread)
        return FALSE;

    /* Registrations must exist before the first device is created */
    WaitForSingleObject(TiNotifyStarted, RDP_TIBUS_READY_TIMEOUT);
    CloseHandle(Thread);
    return TRUE;
}

static
VOID
TiWatch(
    _In_ CTiDevice *Device)
{
    InitOnceExecuteOnce(&TiNotifyOnce, TiStartNotifier, NULL, NULL);

    AcquireSRWLockExclusive(&TiWatchLock);
    Device->m_NextWatch = TiWatchList;
    TiWatchList = Device;
    ReleaseSRWLockExclusive(&TiWatchLock);
}

static
VOID
TiUnwatch(
    _In_ CTiDevice *Device)
{
    CTiDevice **Link;

    AcquireSRWLockExclusive(&TiWatchLock);
    for (Link = &TiWatchList; *Link; Link = &(*Link)->m_NextWatch)
    {
        if (*Link == Device)
        {
            *Link = Device->m_NextWatch;
            break;
        }
    }
    ReleaseSRWLockExclusive(&TiWatchLock);
}

/* Bus */

CTiBus::CTiBus()
    : m_Device(NULL),
      m_Created(NULL),
      m_CreateResult(E_PENDING),
      m_Ready(FALSE),
      m_InterfacePath(NULL)
{
    m_InstanceId[0] = UNICODE_NULL;
}

CTiBus::~CTiBus()
{
    if (m_InterfacePath)
        SwMemFree(m_InterfacePath);
    if (m_Device)
        SwDeviceClose(m_Device);
    if (m_Created)
        CloseHandle(m_Created);
}

VOID
WINAPI
CTiBus::CreateCallback(
    _In_ HSWDEVICE Device,
    _In_ HRESULT Result,
    _In_opt_ PVOID Context,
    _In_opt_ PCWSTR InstanceId)
{
    CTiBus *This = static_cast<CTiBus *>(Context);

    UNREFERENCED_PARAMETER(Device);

    if (SUCCEEDED(Result) && InstanceId)
        lstrcpynW(This->m_InstanceId, InstanceId, _countof(This->m_InstanceId));
    This->m_CreateResult = Result;
    SetEvent(This->m_Created);
}

HRESULT
CTiBus::Initialize(
    _In_ ULONG Timeout)
{
    static const WCHAR HardwareIds[] = TERMINPT_BUS_HARDWARE_ID L"\0";
    static const WCHAR CompatibleIds[] = TERMINPT_BUS_COMPATIBLE_ID L"\0";
    SW_DEVICE_CREATE_INFO Info;
    DEVPROPERTY Property;
    GUID Muid = GUID_TERMINPT_BUS_MUID;
    HRESULT hr;

    if (m_Ready)
        return S_OK;

    m_Created = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!m_Created)
        return HRESULT_FROM_WIN32(GetLastError());

    ZeroMemory(&Info, sizeof(Info));
    Info.cbSize = sizeof(Info);
    Info.pszInstanceId = TERMINPT_BUS_INSTANCE_ID;
    Info.pszzHardwareIds = HardwareIds;
    Info.pszzCompatibleIds = CompatibleIds;
    Info.CapabilityFlags = TERMINPT_BUS_CAPABILITIES;

    Property.CompKey.Key = TiMuidKey;
    Property.CompKey.Store = DEVPROP_STORE_SYSTEM;
    Property.CompKey.LocaleName = NULL;
    Property.Type = DEVPROP_TYPE_GUID;
    Property.BufferSize = sizeof(Muid);
    Property.Buffer = &Muid;

    hr = SwDeviceCreate(TERMINPT_ENUMERATOR_NAME,
                        TERMINPT_BUS_PARENT,
                        &Info,
                        1,
                        &Property,
                        CreateCallback,
                        this,
                        &m_Device);
    if (FAILED(hr))
    {
        ERR("SwDeviceCreate for the input bus failed: 0x%lx\n", hr);
        return hr;
    }

    if (WaitForSingleObject(m_Created, Timeout) != WAIT_OBJECT_0)
        return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
    if (FAILED(m_CreateResult))
        return m_CreateResult;

    hr = SwDeviceInterfaceRegister(m_Device,
                                   &GUID_DEVINTERFACE_TERMINPT_BUS,
                                   NULL,
                                   0,
                                   NULL,
                                   TRUE,
                                   &m_InterfacePath);
    if (FAILED(hr))
    {
        ERR("Registering the input bus interface failed: 0x%lx\n", hr);
        return hr;
    }

    TRACE("Input bus %S ready\n", m_InstanceId);
    m_Ready = TRUE;
    return S_OK;
}

/* Device */

CTiDevice::CTiDevice(
    _In_ BOOL Keyboard)
    : m_NextWatch(NULL),
      m_Arrived(NULL),
      m_Keyboard(Keyboard),
      m_SessionId(0),
      m_Device(NULL),
      m_Created(NULL),
      m_CreateResult(E_PENDING),
      m_Control(INVALID_HANDLE_VALUE),
      m_Overlapped(INVALID_HANDLE_VALUE)
{
    m_InstanceId[0] = UNICODE_NULL;
    ZeroMemory(&m_Muid, sizeof(m_Muid));
}

CTiDevice::~CTiDevice()
{
    if (m_Arrived)
    {
        TiUnwatch(this);
        CloseHandle(m_Arrived);
    }
    if (m_Overlapped != INVALID_HANDLE_VALUE)
        CloseHandle(m_Overlapped);
    if (m_Control != INVALID_HANDLE_VALUE)
        CloseHandle(m_Control);
    if (m_Device)
        SwDeviceClose(m_Device);
    if (m_Created)
        CloseHandle(m_Created);
}

VOID
WINAPI
CTiDevice::CreateCallback(
    _In_ HSWDEVICE Device,
    _In_ HRESULT Result,
    _In_opt_ PVOID Context,
    _In_opt_ PCWSTR InstanceId)
{
    CTiDevice *This = static_cast<CTiDevice *>(Context);

    UNREFERENCED_PARAMETER(Device);

    if (SUCCEEDED(Result) && InstanceId)
        lstrcpynW(This->m_InstanceId, InstanceId, _countof(This->m_InstanceId));
    This->m_CreateResult = Result;
    SetEvent(This->m_Created);
}

HRESULT
CTiDevice::Create(
    _In_ CTiBus *Bus,
    _In_ ULONG SessionId)
{
    static const WCHAR KeyboardIds[] = TERMINPT_KEYBOARD_HARDWARE_ID L"\0";
    static const WCHAR MouseIds[] = TERMINPT_MOUSE_HARDWARE_ID L"\0";
    static const WCHAR CompatibleIds[] = TERMINPT_DEVICE_COMPATIBLE_ID L"\0";
    SW_DEVICE_CREATE_INFO Info;
    DEVPROPERTY Properties[3];
    WCHAR Instance[64];
    WCHAR Description[66];
    FILETIME Now;
    HRESULT hr = E_FAIL;

    m_SessionId = SessionId;
    m_Created = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!m_Created)
        return HRESULT_FROM_WIN32(GetLastError());
    m_Arrived = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!m_Arrived)
        return HRESULT_FROM_WIN32(GetLastError());

    /* A unique id per device: creation time and this object */
    GetSystemTimeAsFileTime(&Now);
    CopyMemory(&m_Muid, &Now, sizeof(Now));
    *(ULONG_PTR *)m_Muid.Data4 = (ULONG_PTR)this;
    TiWatch(this);

    for (ULONG Index = 0; Index < TI_MAX_DEVICE_INDEX; Index++)
    {
        _snwprintf(Instance, _countof(Instance), m_Keyboard ? L"Session%dKeyboard%d" : L"Session%dMouse%d",
                   SessionId, Index);
        Instance[_countof(Instance) - 1] = UNICODE_NULL;

        /* String list: the instance name and an empty string */
        ZeroMemory(Description, sizeof(Description));
        lstrcpynW(Description, Instance, _countof(Description) - 1);

        ZeroMemory(&Info, sizeof(Info));
        Info.cbSize = sizeof(Info);
        Info.pszInstanceId = Instance;
        Info.pszzHardwareIds = m_Keyboard ? KeyboardIds : MouseIds;
        Info.pszzCompatibleIds = CompatibleIds;
        Info.CapabilityFlags = TERMINPT_DEVICE_CAPABILITIES;

        ZeroMemory(Properties, sizeof(Properties));
        Properties[0].CompKey.Key = DEVPKEY_Device_SessionId;
        Properties[0].CompKey.Store = DEVPROP_STORE_SYSTEM;
        Properties[0].Type = DEVPROP_TYPE_UINT32;
        Properties[0].BufferSize = sizeof(SessionId);
        Properties[0].Buffer = &SessionId;
        Properties[1].CompKey.Key = TiSessionDescKey;
        Properties[1].CompKey.Store = DEVPROP_STORE_SYSTEM;
        Properties[1].Type = DEVPROP_TYPE_STRING_LIST;
        Properties[1].BufferSize = (lstrlenW(Description) + 2) * sizeof(WCHAR);
        Properties[1].Buffer = Description;
        Properties[2].CompKey.Key = TiMuidKey;
        Properties[2].CompKey.Store = DEVPROP_STORE_SYSTEM;
        Properties[2].Type = DEVPROP_TYPE_GUID;
        Properties[2].BufferSize = sizeof(m_Muid);
        Properties[2].Buffer = &m_Muid;

        ResetEvent(m_Created);
        m_CreateResult = E_PENDING;
        hr = SwDeviceCreate(TERMINPT_ENUMERATOR_NAME,
                            Bus->InstanceId(),
                            &Info,
                            _countof(Properties),
                            Properties,
                            CreateCallback,
                            this,
                            &m_Device);
        if (SUCCEEDED(hr))
        {
            if (WaitForSingleObject(m_Created, RDP_TIBUS_READY_TIMEOUT) != WAIT_OBJECT_0)
                return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
            hr = m_CreateResult;
            if (SUCCEEDED(hr))
            {
                TRACE("Created %S\n", m_InstanceId);
                return S_OK;
            }
            SwDeviceClose(m_Device);
            m_Device = NULL;
        }

        /* A device left from an earlier connection of this session holds the name */
        if (hr != HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS))
            break;
    }

    ERR("Creating %s device for session %lu failed: 0x%lx\n", m_Keyboard ? "keyboard" : "mouse", SessionId, hr);
    return hr;
}

HRESULT
CTiDevice::TryOpen()
{
    WCHAR PdoName[MAX_PATH];
    WCHAR Path[MAX_PATH + 32];
    DEVPROPTYPE Type;
    ULONG Size = sizeof(PdoName);
    DEVINST DevInst;
    CONFIGRET Cr;

    Cr = CM_Locate_DevNodeW(&DevInst, m_InstanceId, CM_LOCATE_DEVNODE_NORMAL);
    if (Cr != CR_SUCCESS)
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);

    Cr = CM_Get_DevNode_PropertyW(DevInst, &DEVPKEY_Device_PDOName, &Type, (PBYTE)PdoName, &Size, 0);
    if (Cr != CR_SUCCESS || Type != DEVPROP_TYPE_STRING)
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);

    _snwprintf(Path, _countof(Path), TERMINPT_CONTROL_PATH_FORMAT, m_SessionId, PdoName);
    Path[_countof(Path) - 1] = UNICODE_NULL;

    m_Control = CreateFileW(Path,
                            GENERIC_WRITE,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            NULL,
                            OPEN_EXISTING,
                            0,
                            NULL);
    if (m_Control == INVALID_HANDLE_VALUE)
        return HRESULT_FROM_WIN32(GetLastError());

    m_Overlapped = CreateFileW(Path,
                               GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               NULL,
                               OPEN_EXISTING,
                               FILE_FLAG_OVERLAPPED,
                               NULL);
    if (m_Overlapped == INVALID_HANDLE_VALUE)
    {
        HRESULT hr = HRESULT_FROM_WIN32(GetLastError());

        CloseHandle(m_Control);
        m_Control = INVALID_HANDLE_VALUE;
        return hr;
    }

    TRACE("Opened %S\n", Path);
    return S_OK;
}

HRESULT
CTiDevice::WaitForWin32kHandle(
    _In_ ULONG Timeout,
    _Out_ PHANDLE Handle)
{
    ULONG64 Deadline = GetTickCount64() + Timeout;
    ULONG64 Now;
    DWORD Interval;
    HRESULT hr;

    *Handle = NULL;
    if (!m_Device)
        return HRESULT_FROM_WIN32(ERROR_DEVICE_NOT_AVAILABLE);

    for (;;)
    {
        hr = IsOpen() ? S_OK : TryOpen();
        if (SUCCEEDED(hr))
        {
            /* TermInpt binds before the keyboard or mouse class finishes starting. */
            hr = GetWin32kHandle(Handle);
            if (hr != HRESULT_FROM_WIN32(ERROR_GEN_FAILURE) &&
                hr != HRESULT_FROM_WIN32(ERROR_NOT_READY))
            {
                return hr;
            }
        }
        else if (hr == E_ACCESSDENIED)
        {
            return hr;
        }

        Now = GetTickCount64();
        if (Now >= Deadline)
            return hr;

        Interval = (DWORD)min(Deadline - Now, 250);
        if (WaitForSingleObject(m_Arrived, Interval) == WAIT_FAILED)
            return HRESULT_FROM_WIN32(GetLastError());
    }
}

HRESULT
CTiDevice::Inject(
    _In_reads_bytes_(Size) const VOID *Data,
    _In_ ULONG Size)
{
    DWORD Returned;

    if (!IsOpen())
        return HRESULT_FROM_WIN32(ERROR_NOT_READY);

    if (!DeviceIoControl(m_Control,
                         m_Keyboard ? IOCTL_TERMINPT_KEYBOARD_INPUT : IOCTL_TERMINPT_MOUSE_INPUT,
                         (PVOID)Data,
                         Size,
                         NULL,
                         0,
                         &Returned,
                         NULL))
    {
        return HRESULT_FROM_WIN32(GetLastError());
    }
    return S_OK;
}

HRESULT
CTiDevice::GetWin32kHandle(
    _Out_ PHANDLE Handle)
{
    DWORD Returned = 0;

    *Handle = NULL;
    if (!IsOpen())
        return HRESULT_FROM_WIN32(ERROR_NOT_READY);

    if (!DeviceIoControl(m_Control,
                         IOCTL_TERMINPT_GET_WIN32K_HANDLE,
                         NULL,
                         0,
                         Handle,
                         sizeof(*Handle),
                         &Returned,
                         NULL))
    {
        return HRESULT_FROM_WIN32(GetLastError());
    }
    return (Returned == sizeof(*Handle)) ? S_OK : E_UNEXPECTED;
}

/* Session input */

CTiSessionInput::CTiSessionInput()
    : m_KeyboardDevice(TRUE),
      m_MouseDevice(FALSE),
      m_Stack(NULL),
      m_Ready(FALSE),
      m_HaveSync(FALSE),
      m_Stop(NULL),
      m_Thread(NULL)
{
    ZeroMemory(&m_Sync, sizeof(m_Sync));
    InitializeCriticalSection(&m_Lock);
}

CTiSessionInput::~CTiSessionInput()
{
    Close();
    DeleteCriticalSection(&m_Lock);
}

HRESULT
CTiSessionInput::Create(
    _In_ CTiBus *Bus,
    _In_ ULONG SessionId,
    _In_ IRdpWdStack *Stack)
{
    HRESULT hr;

    m_Stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!m_Stop)
        return HRESULT_FROM_WIN32(GetLastError());

    m_Stack = Stack;
    m_Stack->AddRef();

    hr = m_KeyboardDevice.Create(Bus, SessionId);
    if (SUCCEEDED(hr))
        hr = m_MouseDevice.Create(Bus, SessionId);
    return hr;
}

HRESULT
CTiSessionInput::GetHandles(
    _Out_ HANDLE_PTR *Keyboard,
    _Out_ HANDLE_PTR *Mouse)
{
    HANDLE KeyboardHandle = NULL;
    HANDLE MouseHandle = NULL;
    HRESULT hr;

    *Keyboard = 0;
    *Mouse = 0;

    hr = m_KeyboardDevice.WaitForWin32kHandle(RDP_INPUT_READY_TIMEOUT, &KeyboardHandle);
    if (FAILED(hr))
    {
        ERR("No keyboard for the session: 0x%lx\n", hr);
        return hr;
    }

    /* Lock states the client sent before the device was open */
    EnterCriticalSection(&m_Lock);
    if (m_HaveSync)
        m_KeyboardDevice.Inject(&m_Sync, sizeof(m_Sync));
    LeaveCriticalSection(&m_Lock);

    hr = m_MouseDevice.WaitForWin32kHandle(RDP_INPUT_READY_TIMEOUT, &MouseHandle);
    if (FAILED(hr))
    {
        ERR("No mouse for the session: 0x%lx\n", hr);
        CloseHandle(KeyboardHandle);
        return hr;
    }

    EnterCriticalSection(&m_Lock);
    m_Ready = TRUE;
    if (!m_Thread)
        m_Thread = CreateThread(NULL, 0, IndicatorThread, this, 0, NULL);
    LeaveCriticalSection(&m_Lock);

    *Keyboard = (HANDLE_PTR)KeyboardHandle;
    *Mouse = (HANDLE_PTR)MouseHandle;
    return S_OK;
}

VOID
CTiSessionInput::Keyboard(
    _In_reads_(Count) const KEYBOARD_INPUT_DATA *Data,
    _In_ ULONG Count)
{
    EnterCriticalSection(&m_Lock);

    /* The newest lock state record is replayed when the device opens */
    for (ULONG i = 0; i < Count; i++)
    {
        if (Data[i].MakeCode == 0xFF && (Data[i].Flags & KEY_TERMSRV_SET_LED))
        {
            m_Sync = Data[i];
            m_HaveSync = TRUE;
        }
    }

    if (m_Ready)
        m_KeyboardDevice.Inject(Data, Count * sizeof(*Data));
    LeaveCriticalSection(&m_Lock);
}

VOID
CTiSessionInput::Mouse(
    _In_reads_(Count) const MOUSE_INPUT_DATA *Data,
    _In_ ULONG Count)
{
    EnterCriticalSection(&m_Lock);
    if (m_Ready)
        m_MouseDevice.Inject(Data, Count * sizeof(*Data));
    LeaveCriticalSection(&m_Lock);
}

DWORD
WINAPI
CTiSessionInput::IndicatorThread(
    _In_ LPVOID Context)
{
    static_cast<CTiSessionInput *>(Context)->WatchIndicators();
    return 0;
}

/* Lights set inside the session go back to the client */
VOID
CTiSessionInput::WatchIndicators()
{
    TERMINPT_INDICATORS Indicators;
    OVERLAPPED Overlapped;
    HANDLE Waits[2];
    DWORD Returned;

    ZeroMemory(&Overlapped, sizeof(Overlapped));
    Overlapped.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!Overlapped.hEvent)
        return;

    Waits[0] = m_Stop;
    Waits[1] = Overlapped.hEvent;

    for (;;)
    {
        ResetEvent(Overlapped.hEvent);
        ZeroMemory(&Indicators, sizeof(Indicators));
        if (!DeviceIoControl(m_KeyboardDevice.OverlappedHandle(),
                             IOCTL_TERMINPT_WAIT_INDICATORS,
                             NULL,
                             0,
                             &Indicators,
                             sizeof(Indicators),
                             NULL,
                             &Overlapped) &&
            GetLastError() != ERROR_IO_PENDING)
        {
            WARN("Indicator wait failed: %lu\n", GetLastError());
            break;
        }

        if (WaitForMultipleObjects(2, Waits, FALSE, INFINITE) != WAIT_OBJECT_0 + 1)
        {
            CancelIo(m_KeyboardDevice.OverlappedHandle());
            GetOverlappedResult(m_KeyboardDevice.OverlappedHandle(), &Overlapped, &Returned, TRUE);
            break;
        }

        if (!GetOverlappedResult(m_KeyboardDevice.OverlappedHandle(), &Overlapped, &Returned, FALSE))
            break;
        if (Returned >= sizeof(Indicators))
            m_Stack->SetKeyboardIndicators(Indicators.LedFlags);
    }

    CloseHandle(Overlapped.hEvent);
}

VOID
CTiSessionInput::Close()
{
    if (m_Stop)
        SetEvent(m_Stop);
    if (m_Thread)
    {
        WaitForSingleObject(m_Thread, INFINITE);
        CloseHandle(m_Thread);
        m_Thread = NULL;
    }
    if (m_Stop)
    {
        CloseHandle(m_Stop);
        m_Stop = NULL;
    }

    EnterCriticalSection(&m_Lock);
    m_Ready = FALSE;
    LeaveCriticalSection(&m_Lock);

    if (m_Stack)
    {
        m_Stack->Release();
        m_Stack = NULL;
    }
}
