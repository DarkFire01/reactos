/*
 * PROJECT:     ReactOS Multimedia API
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Joystick functions on top of DirectInput
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "winemm.h"

#include <dinput.h>

WINE_DEFAULT_DEBUG_CHANNEL(winmm);

#define JOY_ID_LIMIT            16
#define JOY_CAPTURE_LIMIT       2
#define JOY_PERIOD_MIN          10
#define JOY_PERIOD_MAX          1000
#define JOY_IDLE_TICK           60000
#define JOY_RELEASE_WAIT        10
#define JOY_IDLE_CLOSE          2
#define JOY_DEADZONE            500
#define JOY_AXIS_MAX            0xFFFF
#define JOY_MAX_AXES            6
#define JOY_MAX_BUTTONS         32
#define JOY_CAPTURE_BUTTONS     4
#define JOY_DI_VERSION          0x050A
#define JOY_MODE_MASK           (JOY_RETURNRAWDATA | JOY_USEDEADZONE)
#define JOY_KEY_ACCESS          (KEY_READ | KEY_SET_VALUE | KEY_CREATE_SUB_KEY)

/* String table entry holding the product name every joystick reports */
#define JOY_DRIVER_NAME_ID      3029

/* GetConfig asks for the instance, the hardware configuration and the gain */
#define JOY_CONFIG_FLAGS        0x00000007

#define JOY_PAGE_GENERIC        0x01
#define JOY_PAGE_SIMULATION     0x02
#define JOY_USAGE_DIAL          0x37
#define JOY_USAGE_ACCELERATOR   0xC4
#define JOY_USAGE_BRAKE         0xC5

#define JOY_REGKEY_NAME         L"DINPUT.DLL"
#define JOY_WINMM_KEY           L"System\\CurrentControlSet\\Control\\MediaProperties\\PrivateProperties\\Joystick\\Winmm"

/* Where each kind of control lands before the axes are handed out */
typedef enum _JOY_SOURCE
{
    JoySourceX,
    JoySourceY,
    JoySourceZ,
    JoySourceRx,
    JoySourceRy,
    JoySourceRz,
    JoySourceThrottle,
    JoySourceSteering,
    JoySourceAccelerator,
    JoySourceSlider,
    JoySourceDial,
    JoySourceRudder,
    JoySourceBrake,
    JoySourcePov,
    JoySourceButton1,
    JoySourceCount = JoySourceButton1 + JOY_MAX_BUTTONS
} JOY_SOURCE;

/* Objects of the data format handed to DirectInput */
#define JOY_OBJ_X               0
#define JOY_OBJ_Y               1
#define JOY_OBJ_Z               2
#define JOY_OBJ_R               3
#define JOY_OBJ_U               4
#define JOY_OBJ_V               5
#define JOY_OBJ_POV             6
#define JOY_OBJ_BUTTON1         7
#define JOY_OBJ_COUNT           (JOY_OBJ_BUTTON1 + JOY_MAX_BUTTONS)

/* Device state layout of the data format */
typedef struct _JOY_STATE
{
    DWORD Axes[JOY_MAX_AXES];
    DWORD Pov;
    BYTE Buttons[JOY_MAX_BUTTONS];
} JOY_STATE;

C_ASSERT(sizeof(JOY_STATE) == 60);

typedef struct _JOY_SOURCE_ENTRY
{
    GUID Type;
    DWORD Offset;
    DWORD ObjType;
    DWORD Flags;
} JOY_SOURCE_ENTRY;

typedef struct _JOY_MAP
{
    JOY_SOURCE_ENTRY Sources[JoySourceCount];
    DIOBJECTDATAFORMAT Objects[JOY_OBJ_COUNT];
    ULONG Used;
    WORD Caps;
    UINT Axes;
    UINT Buttons;
} JOY_MAP, *PJOY_MAP;

typedef struct _JOY_DEVICE
{
    LPDIRECTINPUTDEVICE2W Device;
    DWORD DeviceButtons;
    DWORD Mode;
    HWND CaptureWindow;
    UINT Period;
    UINT Threshold;
    UINT_PTR Timer;
    BOOL Changed;
    UINT CaptureIndex;
    ULONG Idle;
    JOYCAPSW Caps;
} JOY_DEVICE, *PJOY_DEVICE;

/* The DirectInput 5 joystick configuration, as GetConfig fills it */
typedef struct _JOY_CONFIG
{
    DWORD dwSize;
    GUID guidInstance;
    JOYREGHWCONFIG hwc;
    DWORD dwGain;
    WCHAR wszType[256];
    WCHAR wszCallout[256];
} JOY_CONFIG, *PJOY_CONFIG;

C_ASSERT(sizeof(JOY_CONFIG) == 1160);

/* IDirectInputJoyConfig up to GetConfig, the only slots used here */
#undef INTERFACE
#define INTERFACE IDirectInputJoyConfig
DECLARE_INTERFACE_(IDirectInputJoyConfig, IUnknown)
{
    STDMETHOD(QueryInterface)(THIS_ REFIID Iid, PVOID* Object) PURE;
    STDMETHOD_(ULONG, AddRef)(THIS) PURE;
    STDMETHOD_(ULONG, Release)(THIS) PURE;
    STDMETHOD(Acquire)(THIS) PURE;
    STDMETHOD(Unacquire)(THIS) PURE;
    STDMETHOD(SetCooperativeLevel)(THIS_ HWND Window, DWORD Flags) PURE;
    STDMETHOD(SendNotify)(THIS) PURE;
    STDMETHOD(EnumTypes)(THIS_ PVOID Callback, PVOID Context) PURE;
    STDMETHOD(GetTypeInfo)(THIS_ LPCWSTR Type, PVOID Info, DWORD Flags) PURE;
    STDMETHOD(SetTypeInfo)(THIS_ LPCWSTR Type, PVOID Info, DWORD Flags) PURE;
    STDMETHOD(DeleteType)(THIS_ LPCWSTR Type) PURE;
    STDMETHOD(GetConfig)(THIS_ UINT Id, PJOY_CONFIG Config, DWORD Flags) PURE;
};
#undef INTERFACE

typedef HRESULT (WINAPI *PJOY_DI_CREATE)(HINSTANCE, DWORD, LPDIRECTINPUTW*, LPUNKNOWN);

typedef union _JOY_PROPERTY
{
    DIPROPHEADER Header;
    DIPROPDWORD Dword;
    DIPROPRANGE Range;
    DIPROPCAL Cal;
} JOY_PROPERTY;

/* Racing pedals reported apart and folded into Y */
typedef struct _JOY_PEDALS
{
    BOOL Active;
    DWORD LastAccel;
    DWORD LastBrake;
    DWORD MaxAccel;
    DWORD MaxBrake;
    DWORD RangeMin;
    DWORD RangeCenter;
    DWORD RangeMax;
} JOY_PEDALS;

static const GUID JoyIidConfig = { 0x1DE12AB1, 0xC9F5, 0x11CF, { 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00 } };

static CRITICAL_SECTION JoyLock;
static BOOLEAN JoyLockReady;
static BOOLEAN JoyReady;
static PJOY_DEVICE JoyDevices[JOY_ID_LIMIT];
static HMODULE JoyDinput;
static PJOY_DI_CREATE JoyCreateInput;
static LPDIRECTINPUTW JoyInput;
static IDirectInputJoyConfig* JoyConfig;
static HANDLE JoyEvent;
static UINT JoyChangedMessage;
static UINT JoyCaptureCount;
static DWORD JoyWheel;
static volatile BOOL JoyMonitorRunning;
static JOYINFO JoyCaptureLast[JOY_CAPTURE_LIMIT];
static JOY_PEDALS JoyPedals = { FALSE, 0xFFFF, 0xFFFF, 0, 0, 0, 0x7FFF, 0xFFFF };

static
VOID
JoyClose(
    _In_ UINT Id);

/**
 * @brief One time setup of the joystick state, the wheel setting and the DINPUTWINMM event.
 */
static
VOID
JoyEnsureInit(VOID)
{
    DWORD Size;
    DWORD Value;
    HKEY Key;
    LONG Error;

    EnterCriticalSection(&JoyLock);
    if (!JoyReady)
    {
        ZeroMemory(JoyDevices, sizeof(JoyDevices));
        JoyChangedMessage = RegisterWindowMessageW(L"MSJSTICK_VJOYD_MSGSTR");
        JoyCaptureCount = 0;
        JoyPedals.Active = FALSE;
        JoyWheel = 1;

        Error = RegOpenKeyExW(HKEY_CURRENT_USER, JOY_WINMM_KEY, 0, JOY_KEY_ACCESS, &Key);
        if (Error != ERROR_SUCCESS)
            Error = RegCreateKeyExW(HKEY_CURRENT_USER, JOY_WINMM_KEY, 0, NULL, 0, JOY_KEY_ACCESS, NULL, &Key, NULL);
        if (Error == ERROR_SUCCESS)
        {
            Size = sizeof(JoyWheel);
            if (RegQueryValueExW(Key, L"wheel", NULL, NULL, (PBYTE)&JoyWheel, &Size) != ERROR_SUCCESS)
            {
                Value = 1;
                RegSetValueExW(Key, L"wheel", 0, REG_DWORD, (const BYTE*)&Value, sizeof(Value));
            }
            RegCloseKey(Key);
        }

        /* DirectInput signals this when it goes away while still in use */
        if (JoyEvent == NULL)
        {
            JoyEvent = OpenEventW(SYNCHRONIZE, FALSE, L"DINPUTWINMM");
            if (JoyEvent == NULL)
                JoyEvent = CreateEventW(NULL, TRUE, FALSE, L"DINPUTWINMM");
        }

        JoyReady = TRUE;
    }
    LeaveCriticalSection(&JoyLock);
}

/**
 * @brief TRUE once DirectInput has said it is unloading.
 */
static
BOOLEAN
JoyInputGone(VOID)
{
    if (JoyEvent == NULL)
        return TRUE;
    return WaitForSingleObject(JoyEvent, JOY_RELEASE_WAIT) == WAIT_OBJECT_0;
}

static
VOID
JoyCloseAll(VOID)
{
    UINT Id;

    for (Id = 0; Id < JOY_ID_LIMIT; Id++)
        JoyClose(Id);
}

/**
 * @brief Closes devices nobody has read for a while and ends once none are left.
 */
static
DWORD
WINAPI
JoyMonitorThread(
    _In_opt_ PVOID Parameter)
{
    PJOY_DEVICE Joy;
    BOOLEAN Alive;
    DWORD Wait;
    UINT Id;

    UNREFERENCED_PARAMETER(Parameter);

    for (;;)
    {
        if (JoyEvent != NULL)
        {
            Wait = WaitForSingleObject(JoyEvent, JOY_IDLE_TICK);
            if (Wait == WAIT_OBJECT_0)
                break;
            if (Wait != WAIT_TIMEOUT)
                Sleep(JOY_IDLE_TICK);
        }
        else
        {
            Sleep(JOY_IDLE_TICK);
        }

        Alive = FALSE;
        for (Id = 0; Id < JOY_ID_LIMIT; Id++)
        {
            if (JoyDevices[Id] == NULL)
                continue;

            EnterCriticalSection(&JoyLock);
            Joy = JoyDevices[Id];
            if (Joy != NULL)
            {
                if (Joy->Idle < JOY_IDLE_CLOSE)
                {
                    Joy->Idle += 1;
                    Alive = TRUE;
                }
                else
                {
                    JoyClose(Id);
                }
            }
            LeaveCriticalSection(&JoyLock);
        }

        if (!Alive)
        {
            EnterCriticalSection(&JoyLock);
            JoyCloseAll();
            LeaveCriticalSection(&JoyLock);
            break;
        }
    }

    JoyMonitorRunning = FALSE;
    return 0;
}

/**
 * @brief Loads DINPUT.DLL from System32 and creates the shared IDirectInputW.
 */
static
HRESULT
JoyLoadInput(VOID)
{
    if (JoyDinput == NULL)
    {
        JoyDinput = LoadLibraryExW(L"DINPUT.DLL", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (JoyDinput == NULL)
        {
            WARN("DINPUT.DLL could not be loaded, error %lu\n", GetLastError());
            return E_FAIL;
        }

        JoyCreateInput = (PJOY_DI_CREATE)GetProcAddress(JoyDinput, "DirectInputCreateW");
        if (JoyCreateInput == NULL)
        {
            FreeLibrary(JoyDinput);
            JoyDinput = NULL;
            return E_FAIL;
        }
    }

    if (JoyInput != NULL)
        return S_OK;
    return JoyCreateInput(hWinMM32Instance, JOY_DI_VERSION, &JoyInput, NULL);
}

static
VOID
JoyStartMonitor(VOID)
{
    HANDLE Thread;

    if (JoyMonitorRunning)
        return;

    Thread = CreateThread(NULL, 0, JoyMonitorThread, NULL, 0, NULL);
    if (Thread != NULL)
    {
        SetThreadPriority(Thread, THREAD_PRIORITY_LOWEST);
        JoyMonitorRunning = TRUE;
        CloseHandle(Thread);
    }
}

/**
 * @brief Picks the source slot a device object fills, or -1 when it is not used.
 */
static
LONG
JoyClassifyObject(
    _In_ LPCDIDEVICEOBJECTINSTANCEW Object)
{
    static const struct
    {
        WORD Usage;
        UCHAR Source;
    } SimulationUsages[] =
    {
        { 0xBA, JoySourceRudder },
        { 0xBB, JoySourceThrottle },
        { JOY_USAGE_ACCELERATOR, JoySourceAccelerator },
        { JOY_USAGE_BRAKE, JoySourceBrake },
        { 0xC8, JoySourceSteering },
    };
    static const struct
    {
        const GUID* Type;
        UCHAR Source;
    } TypeSources[] =
    {
        { &GUID_XAxis, JoySourceX },
        { &GUID_YAxis, JoySourceY },
        { &GUID_ZAxis, JoySourceZ },
        { &GUID_RxAxis, JoySourceRx },
        { &GUID_RyAxis, JoySourceRy },
        { &GUID_RzAxis, JoySourceRz },
        { &GUID_Slider, JoySourceSlider },
        { &GUID_POV, JoySourcePov },
    };
    ULONG Index;

    if (Object->wUsagePage == JOY_PAGE_SIMULATION)
    {
        for (Index = 0; Index < ARRAYSIZE(SimulationUsages); Index++)
        {
            if (SimulationUsages[Index].Usage == Object->wUsage)
                return SimulationUsages[Index].Source;
        }
        return -1;
    }

    if (Object->wUsagePage == JOY_PAGE_GENERIC && Object->wUsage == JOY_USAGE_DIAL)
        return JoySourceDial;

    /* Buttons go by usage, so button usage n lands n slots past the hat */
    if (IsEqualGUID(&Object->guidType, &GUID_Button))
    {
        if (Object->wUsage > JOY_MAX_BUTTONS)
            return -1;
        return JoySourcePov + Object->wUsage;
    }

    for (Index = 0; Index < ARRAYSIZE(TypeSources); Index++)
    {
        if (IsEqualGUID(&Object->guidType, TypeSources[Index].Type))
            return TypeSources[Index].Source;
    }
    return -1;
}

/**
 * @brief EnumObjects callback filling the source slots.
 */
static
BOOL
CALLBACK
JoyEnumObject(
    _In_ LPCDIDEVICEOBJECTINSTANCEW Object,
    _In_opt_ PVOID Context)
{
    PJOY_MAP Map = Context;
    JOY_SOURCE_ENTRY* Entry;
    LONG Source;

    if (Map == NULL)
        return DIENUM_STOP;
    if (Object->dwSize < FIELD_OFFSET(DIDEVICEOBJECTINSTANCEW, dwFlags))
        return DIENUM_CONTINUE;

    Source = JoyClassifyObject(Object);
    if (Source < 0)
        return DIENUM_CONTINUE;

    /* The six plain axis slots only take axes, and only the first one seen */
    if (Source < JoySourceThrottle && (Object->dwType & DIDFT_AXIS) == 0)
        return DIENUM_CONTINUE;

    Entry = &Map->Sources[Source];
    if (Source < JoySourceButton1 && Entry->ObjType != 0)
        return DIENUM_CONTINUE;

    Entry->Type = Object->guidType;
    Entry->Offset = Object->dwOfs;
    Entry->ObjType = Object->dwType;
    Entry->Flags = Object->dwFlags;
    return DIENUM_CONTINUE;
}

/**
 * @brief Points format object Target at the first free source of Order that the device has.
 */
static
BOOLEAN
JoyTakeFirst(
    _Inout_ PJOY_MAP Map,
    _In_reads_(Count) const UCHAR* Order,
    _In_ ULONG Count,
    _In_ ULONG Target)
{
    JOY_SOURCE_ENTRY* Entry;
    ULONG Index;
    ULONG Source;

    for (Index = 0; Index < Count; Index++)
    {
        Source = Order[Index];
        Entry = &Map->Sources[Source];
        if (Entry->ObjType == 0 || (Map->Used & (1UL << Source)) != 0)
            continue;

        Map->Objects[Target].pguid = &Entry->Type;
        Map->Objects[Target].dwType = Entry->ObjType;
        Map->Objects[Target].dwFlags = Entry->Flags;
        Map->Used |= 1UL << Source;
        return TRUE;
    }
    return FALSE;
}

/**
 * @brief Builds the data format from the source slots and counts axes, buttons and caps.
 */
static
VOID
JoyMapObjects(
    _Inout_ PJOY_MAP Map)
{
    static const UCHAR XOrder[] = { JoySourceX, JoySourceSteering, JoySourceRy };
    static const UCHAR YOrder[] = { JoySourceY, JoySourceAccelerator, JoySourceRx };
    static const UCHAR ZOrder[] = { JoySourceZ, JoySourceThrottle, JoySourceSlider, JoySourceDial };
    static const UCHAR ROrder[] = { JoySourceRudder, JoySourceRz, JoySourceBrake };
    static const UCHAR SpareOrder[] = { JoySourceThrottle, JoySourceSlider, JoySourceDial, JoySourceRy, JoySourceRx };
    static const WORD SpareCaps[] = { JOYCAPS_HASR, JOYCAPS_HASU, JOYCAPS_HASV };
    DIOBJECTDATAFORMAT* Object;
    BOOLEAN Found;
    ULONG Target;
    ULONG Index;

    for (Index = 0; Index < JOY_OBJ_COUNT; Index++)
    {
        Object = &Map->Objects[Index];
        Object->pguid = NULL;
        Object->dwFlags = 0;
        if (Index < JOY_OBJ_POV)
            Object->dwOfs = FIELD_OFFSET(JOY_STATE, Axes[Index]);
        else if (Index == JOY_OBJ_POV)
            Object->dwOfs = FIELD_OFFSET(JOY_STATE, Pov);
        else
            Object->dwOfs = FIELD_OFFSET(JOY_STATE, Buttons[Index - JOY_OBJ_BUTTON1]);

        /* Button 1 only ever takes button usage 1, the others take any spare button */
        if (Index <= JOY_OBJ_BUTTON1)
            Object->dwType = DIDFT_OPTIONAL;
        else
            Object->dwType = DIDFT_OPTIONAL | DIDFT_ANYINSTANCE | DIDFT_BUTTON;
    }

    if (JoyTakeFirst(Map, XOrder, ARRAYSIZE(XOrder), JOY_OBJ_X))
        Map->Axes += 1;
    if (JoyTakeFirst(Map, YOrder, ARRAYSIZE(YOrder), JOY_OBJ_Y))
        Map->Axes += 1;
    if (JoyTakeFirst(Map, ZOrder, ARRAYSIZE(ZOrder), JOY_OBJ_Z))
    {
        Map->Caps |= JOYCAPS_HASZ;
        Map->Axes += 1;
    }

    Target = JOY_OBJ_R;
    if (JoyTakeFirst(Map, ROrder, ARRAYSIZE(ROrder), JOY_OBJ_R))
    {
        Map->Caps |= JOYCAPS_HASR;
        Map->Axes += 1;
        Target = JOY_OBJ_U;
    }

    /* Whatever is left fills R and U, and V can only be a spare Rx */
    for (; Target <= JOY_OBJ_V; Target++)
    {
        if (Target == JOY_OBJ_V)
            Found = JoyTakeFirst(Map, &SpareOrder[ARRAYSIZE(SpareOrder) - 1], 1, Target);
        else
            Found = JoyTakeFirst(Map, SpareOrder, ARRAYSIZE(SpareOrder), Target);

        if (Found)
        {
            Map->Caps |= SpareCaps[Target - JOY_OBJ_R];
            Map->Axes += 1;
        }
    }

    if (Map->Sources[JoySourcePov].ObjType != 0)
    {
        Map->Objects[JOY_OBJ_POV].pguid = &Map->Sources[JoySourcePov].Type;
        Map->Objects[JOY_OBJ_POV].dwType = Map->Sources[JoySourcePov].ObjType;
        Map->Objects[JOY_OBJ_POV].dwFlags = Map->Sources[JoySourcePov].Flags;
        Map->Caps |= JOYCAPS_HASPOV;
    }

    for (Index = 0; Index < JOY_MAX_BUTTONS; Index++)
    {
        JOY_SOURCE_ENTRY* Entry = &Map->Sources[JoySourceButton1 + Index];

        if (Entry->ObjType == 0)
            continue;

        Object = &Map->Objects[JOY_OBJ_BUTTON1 + Index];
        Object->pguid = &Entry->Type;
        Object->dwType = Entry->ObjType;
        Object->dwFlags = Entry->Flags;
        Map->Buttons += 1;
    }
}

/**
 * @brief TRUE when the object at Offset of the data format has the given simulation usage.
 */
static
BOOLEAN
JoyIsSimulationObject(
    _In_ LPDIRECTINPUTDEVICE2W Device,
    _In_ DWORD Offset,
    _In_ WORD Usage)
{
    DIDEVICEOBJECTINSTANCEW Object;

    ZeroMemory(&Object, sizeof(Object));
    Object.dwSize = sizeof(Object);
    if (FAILED(IDirectInputDevice2_GetObjectInfo(Device, &Object, Offset, DIPH_BYOFFSET)))
        return FALSE;
    return Object.wUsagePage == JOY_PAGE_SIMULATION && Object.wUsage == Usage;
}

/**
 * @brief Fills the capabilities every winmm joystick reports.
 */
static
VOID
JoyFillCaps(
    _Inout_ PJOY_DEVICE Joy,
    _In_ const JOY_MAP* Map,
    _In_ const DIDEVICEINSTANCEW* Info)
{
    LPJOYCAPSW Caps = &Joy->Caps;
    DIPROPDWORD Granularity;
    WORD CapFlags = Map->Caps;

    ZeroMemory(Caps, sizeof(*Caps));

    /* A hat DirectInput can report a step for counts as a four way hat */
    ZeroMemory(&Granularity, sizeof(Granularity));
    Granularity.diph.dwSize = sizeof(Granularity);
    Granularity.diph.dwHeaderSize = sizeof(Granularity.diph);
    Granularity.diph.dwObj = Map->Objects[JOY_OBJ_POV].dwOfs;
    Granularity.diph.dwHow = DIPH_BYOFFSET;
    if (SUCCEEDED(IDirectInputDevice2_GetProperty(Joy->Device, DIPROP_GRANULARITY, &Granularity.diph)))
        CapFlags |= JOYCAPS_POV4DIR;

    Caps->wMid = LOWORD(Info->guidProduct.Data1);
    Caps->wPid = HIWORD(Info->guidProduct.Data1);
    LoadStringW(hWinMM32Instance, JOY_DRIVER_NAME_ID, Caps->szPname, ARRAYSIZE(Caps->szPname));
    Caps->wXmax = JOY_AXIS_MAX;
    Caps->wYmax = JOY_AXIS_MAX;
    Caps->wZmax = JOY_AXIS_MAX;
    Caps->wRmax = JOY_AXIS_MAX;
    Caps->wUmax = JOY_AXIS_MAX;
    Caps->wVmax = JOY_AXIS_MAX;
    Caps->wNumButtons = Map->Buttons;
    Caps->wPeriodMin = JOY_PERIOD_MIN;
    Caps->wPeriodMax = JOY_PERIOD_MAX;
    Caps->wCaps = CapFlags;
    Caps->wMaxAxes = JOY_MAX_AXES;
    Caps->wNumAxes = Map->Axes;
    Caps->wMaxButtons = JOY_MAX_BUTTONS;
    lstrcpynW(Caps->szRegKey, JOY_REGKEY_NAME, ARRAYSIZE(Caps->szRegKey));
}

/**
 * @brief Makes joystick Id ready to read, creating its DirectInput device the first time.
 *
 * Called with JoyLock held. Copies the joystick capabilities to Caps when given.
 */
static
HRESULT
JoyOpen(
    _In_ UINT Id,
    _Out_opt_ LPJOYCAPSW Caps)
{
    LPDIRECTINPUTDEVICEW First = NULL;
    LPDIRECTINPUTDEVICE2W Device = NULL;
    DIDEVICEINSTANCEW Info;
    DIDATAFORMAT Format;
    DIDEVCAPS DevCaps;
    JOY_CONFIG Config;
    PJOY_DEVICE Joy;
    HRESULT EnumResult;
    HRESULT hr;
    JOY_MAP Map;

    if (Id >= JOY_ID_LIMIT)
        return E_FAIL;

    JoyEnsureInit();

    Joy = JoyDevices[Id];
    if (Joy != NULL)
    {
        Joy->Idle = 0;
        if (Caps != NULL)
            CopyMemory(Caps, &Joy->Caps, sizeof(*Caps));
        return S_OK;
    }

    hr = JoyLoadInput();
    if (FAILED(hr))
        return hr;

    JoyStartMonitor();

    if (JoyConfig == NULL)
    {
        hr = IDirectInput_QueryInterface(JoyInput, &JoyIidConfig, (PVOID*)&JoyConfig);
        if (FAILED(hr))
            return hr;
    }

    ZeroMemory(&Config, sizeof(Config));
    Config.dwSize = sizeof(Config);
    JoyConfig->lpVtbl->SendNotify(JoyConfig);
    hr = JoyConfig->lpVtbl->GetConfig(JoyConfig, Id, &Config, JOY_CONFIG_FLAGS);
    if (FAILED(hr))
        return hr;

    hr = IDirectInput_CreateDevice(JoyInput, &Config.guidInstance, &First, NULL);
    if (FAILED(hr))
        return hr;

    hr = IDirectInputDevice_QueryInterface(First, &IID_IDirectInputDevice2W, (PVOID*)&Device);
    IDirectInputDevice_Release(First);
    if (FAILED(hr))
        return hr;

    ZeroMemory(&Map, sizeof(Map));
    EnumResult = IDirectInputDevice2_EnumObjects(Device, JoyEnumObject, &Map, DIDFT_ALL);
    JoyMapObjects(&Map);

    hr = EnumResult;
    if (SUCCEEDED(hr))
    {
        ZeroMemory(&DevCaps, sizeof(DevCaps));
        DevCaps.dwSize = sizeof(DIDEVCAPS_DX3);
        hr = IDirectInputDevice2_GetCapabilities(Device, &DevCaps);
    }
    if (SUCCEEDED(hr))
        hr = IDirectInputDevice2_SetCooperativeLevel(Device, NULL, DISCL_NONEXCLUSIVE | DISCL_BACKGROUND);
    if (SUCCEEDED(hr))
    {
        Format.dwSize = sizeof(Format);
        Format.dwObjSize = sizeof(DIOBJECTDATAFORMAT);
        Format.dwFlags = DIDF_ABSAXIS;
        Format.dwDataSize = sizeof(JOY_STATE);
        Format.dwNumObjs = JOY_OBJ_COUNT;
        Format.rgodf = Map.Objects;
        hr = IDirectInputDevice2_SetDataFormat(Device, &Format);
    }
    if (FAILED(hr))
    {
        IDirectInputDevice2_Release(Device);
        return hr;
    }

    Joy = LocalAlloc(LPTR, sizeof(*Joy));
    if (Joy == NULL)
    {
        IDirectInputDevice2_Release(Device);
        return E_OUTOFMEMORY;
    }

    Joy->Device = Device;
    Joy->DeviceButtons = DevCaps.dwButtons;

    ZeroMemory(&Info, sizeof(Info));
    Info.dwSize = sizeof(Info);
    IDirectInputDevice2_Acquire(Device);
    hr = IDirectInputDevice2_GetDeviceInfo(Device, &Info);
    if (SUCCEEDED(hr))
    {
        /* Split accelerator and brake pedals on Y and V are folded together on read */
        if (JoyWheel != 0 &&
            JoyIsSimulationObject(Device, Map.Objects[JOY_OBJ_Y].dwOfs, JOY_USAGE_ACCELERATOR) &&
            (Config.hwc.hws.dwFlags & JOY_HWS_HASR) != 0 &&
            JoyIsSimulationObject(Device, Map.Objects[JOY_OBJ_V].dwOfs, JOY_USAGE_BRAKE))
        {
            JoyPedals.Active = TRUE;
        }

        JoyFillCaps(Joy, &Map, &Info);
        hr = S_OK;
    }

    if (Caps != NULL)
        CopyMemory(Caps, &Joy->Caps, sizeof(*Caps));

    if (FAILED(hr))
    {
        LocalFree(Joy);
        IDirectInputDevice2_Release(Device);
        return hr;
    }

    JoyDevices[Id] = Joy;
    return S_OK;
}

/**
 * @brief Drops joystick Id, releasing its device unless DirectInput already went away.
 */
static
VOID
JoyClose(
    _In_ UINT Id)
{
    PJOY_DEVICE Joy;

    if (!JoyReady)
        JoyEnsureInit();
    if (Id >= JOY_ID_LIMIT || JoyDevices[Id] == NULL)
        return;

    Joy = JoyDevices[Id];
    if (JoyEvent != NULL && !JoyInputGone())
    {
        IDirectInputDevice2_Unacquire(Joy->Device);
        IDirectInputDevice2_Release(Joy->Device);
    }

    LocalFree(Joy);
    JoyDevices[Id] = NULL;
}

/**
 * @brief Reads the Y axis range the pedal folding scales the brake against.
 */
static
HRESULT
JoyReadPedalRange(
    _In_ PJOY_DEVICE Joy,
    _Inout_ JOY_PROPERTY* Property,
    _In_ BOOLEAN Raw)
{
    HRESULT hr;

    Property->Header.dwObj = FIELD_OFFSET(JOY_STATE, Axes[JOY_OBJ_Y]);
    Property->Header.dwHow = DIPH_BYOFFSET;

    if (Raw)
    {
        Property->Header.dwSize = sizeof(DIPROPCAL);
        hr = IDirectInputDevice2_GetProperty(Joy->Device, DIPROP_CALIBRATION, &Property->Header);
        if (SUCCEEDED(hr))
        {
            JoyPedals.RangeMin = Property->Cal.lMin;
            JoyPedals.RangeCenter = Property->Cal.lCenter;
            JoyPedals.RangeMax = Property->Cal.lMax;
        }
        return hr;
    }

    Property->Header.dwSize = sizeof(DIPROPRANGE);
    hr = IDirectInputDevice2_GetProperty(Joy->Device, DIPROP_RANGE, &Property->Header);
    if (SUCCEEDED(hr))
    {
        JoyPedals.RangeMin = Property->Range.lMin;
        JoyPedals.RangeCenter = ((DWORD)Property->Range.lMin + (DWORD)Property->Range.lMax) >> 1;
        JoyPedals.RangeMax = Property->Range.lMax;
    }
    return hr;
}

/**
 * @brief Moves the device to the raw data and dead zone settings Flags asks for.
 *
 * The property buffer is shared by every step, so a dead zone change after a raw
 * data change in the same call goes out with the Y range header and fails.
 */
static
HRESULT
JoyApplyMode(
    _Inout_ PJOY_DEVICE Joy,
    _In_ DWORD Flags)
{
    JOY_PROPERTY Property;
    DWORD Mode = Joy->Mode;
    BOOLEAN Enable;
    HRESULT hr = S_OK;

    ZeroMemory(&Property, sizeof(Property));
    Property.Header.dwSize = sizeof(DIPROPDWORD);
    Property.Header.dwHeaderSize = sizeof(DIPROPHEADER);
    Property.Header.dwHow = DIPH_DEVICE;

    while (((Flags ^ Mode) & JOY_MODE_MASK) != 0)
    {
        hr = IDirectInputDevice2_Unacquire(Joy->Device);
        if (FAILED(hr))
            break;

        if (((Flags ^ Mode) & JOY_RETURNRAWDATA) != 0)
        {
            Enable = (Flags & JOY_RETURNRAWDATA) != 0;
            Property.Dword.dwData = Enable ? DIPROPCALIBRATIONMODE_RAW : DIPROPCALIBRATIONMODE_COOKED;
            Mode = Enable ? (Mode | JOY_RETURNRAWDATA) : 0;
            hr = IDirectInputDevice2_SetProperty(Joy->Device, DIPROP_CALIBRATIONMODE, &Property.Header);
            if (FAILED(hr))
                break;

            hr = JoyReadPedalRange(Joy, &Property, Enable);
        }
        else
        {
            Enable = (Flags & JOY_USEDEADZONE) != 0;
            Property.Dword.dwData = Enable ? JOY_DEADZONE : 0;
            Mode = Enable ? (Mode | JOY_USEDEADZONE) : 0;
            hr = IDirectInputDevice2_SetProperty(Joy->Device, DIPROP_DEADZONE, &Property.Header);
            if (FAILED(hr))
                break;
        }
    }

    Joy->Mode = Mode;
    return hr;
}

/**
 * @brief Folds the accelerator on Y and the brake on R into a single Y reading.
 */
static
VOID
JoyFoldPedals(
    _Inout_ LPJOYINFOEX Info)
{
    DWORD Accel = Info->dwYpos;
    DWORD Brake = Info->dwRpos;
    BOOLEAN UseAccel;

    if (JoyPedals.MaxAccel < Accel)
        JoyPedals.MaxAccel = Accel;
    if (JoyPedals.MaxBrake < Brake)
        JoyPedals.MaxBrake = Brake;

    if (JoyPedals.LastAccel != Accel)
    {
        JoyPedals.LastAccel = Accel;
        UseAccel = TRUE;
    }
    else if (JoyPedals.LastBrake != Brake)
    {
        JoyPedals.LastBrake = Brake;
        UseAccel = FALSE;
    }
    else if (Accel == JoyPedals.MaxAccel && Brake == JoyPedals.MaxBrake)
    {
        Info->dwYpos = JoyPedals.RangeCenter;
        Info->dwRpos = 0;
        return;
    }
    else
    {
        UseAccel = (JoyPedals.MaxAccel - Accel) > (JoyPedals.MaxBrake - Brake);
    }

    if (UseAccel)
        Info->dwYpos = Accel >> 1;
    else
        Info->dwYpos = JoyPedals.RangeMax - (Brake >> 1);
    Info->dwRpos = 0;
}

/**
 * @brief joyGetPosEx body, called with JoyLock held.
 */
static
MMRESULT
JoyReadPosition(
    _In_ UINT Id,
    _Inout_ LPJOYINFOEX Info)
{
    PJOY_DEVICE Joy;
    JOY_STATE State;
    UINT Count;
    UINT Index;
    HRESULT hr;

    if (Id >= JOY_ID_LIMIT || FAILED(JoyOpen(Id, NULL)))
        return JOYERR_PARMS;

    Joy = JoyDevices[Id];
    if (FAILED(JoyApplyMode(Joy, Info->dwFlags)))
        return JOYERR_UNPLUGGED;

    ZeroMemory(&State, sizeof(State));
    IDirectInputDevice2_Poll(Joy->Device);
    hr = IDirectInputDevice2_GetDeviceState(Joy->Device, sizeof(State), &State);
    if (FAILED(hr))
    {
        if (FAILED(IDirectInputDevice2_Acquire(Joy->Device)))
            return JOYERR_UNPLUGGED;

        IDirectInputDevice2_Poll(Joy->Device);
        hr = IDirectInputDevice2_GetDeviceState(Joy->Device, sizeof(State), &State);
        if (FAILED(hr))
            return JOYERR_UNPLUGGED;
    }

    Info->dwButtons = 0;
    Info->dwButtonNumber = 0;
    if (Info->dwFlags & JOY_RETURNBUTTONS)
    {
        Count = min(Joy->DeviceButtons, JOY_MAX_BUTTONS);
        for (Index = 0; Index < Count; Index++)
        {
            if (State.Buttons[Index] & 0x80)
            {
                Info->dwButtons |= 1UL << Index;
                Info->dwButtonNumber += 1;
            }
        }
    }

    /* Every axis is filled whatever the flags ask for */
    Info->dwXpos = State.Axes[JOY_OBJ_X];
    Info->dwYpos = State.Axes[JOY_OBJ_Y];
    Info->dwZpos = State.Axes[JOY_OBJ_Z];
    Info->dwRpos = State.Axes[JOY_OBJ_R];
    Info->dwUpos = State.Axes[JOY_OBJ_U];
    Info->dwVpos = State.Axes[JOY_OBJ_V];
    Info->dwPOV = LOWORD(State.Pov);

    if (JoyPedals.Active)
        JoyFoldPedals(Info);
    return JOYERR_NOERROR;
}

static
UINT
JoyDistance(
    _In_ UINT First,
    _In_ UINT Second)
{
    return (First > Second) ? (First - Second) : (Second - First);
}

/**
 * @brief Capture timer, posting MM_JOY* messages to the capturing window.
 *
 * The capture index, not the joystick id, picks the stick that is read.
 */
static
VOID
CALLBACK
JoyPollTimer(
    _In_ HWND Window,
    _In_ UINT Message,
    _In_ UINT_PTR TimerId,
    _In_ DWORD Time)
{
    PJOY_DEVICE Joy = NULL;
    JOYINFO* Last;
    JOYINFO Info;
    LPARAM Position;
    UINT Index;
    UINT Bit;
    UINT Id;

    UNREFERENCED_PARAMETER(Window);
    UNREFERENCED_PARAMETER(Message);
    UNREFERENCED_PARAMETER(Time);

    for (Id = 0; Id < JOY_ID_LIMIT; Id++)
    {
        if (JoyDevices[Id] != NULL && JoyDevices[Id]->Timer == TimerId)
        {
            Joy = JoyDevices[Id];
            break;
        }
    }
    if (Joy == NULL)
        return;

    Index = Joy->CaptureIndex;
    if (Joy->CaptureWindow == NULL || !IsWindow(Joy->CaptureWindow))
        joyReleaseCapture(Index);

    ZeroMemory(&Info, sizeof(Info));
    if (joyGetPos(Index, &Info) != JOYERR_NOERROR)
        return;

    Last = &JoyCaptureLast[Index];
    Position = MAKELPARAM(LOWORD(Info.wXpos), LOWORD(Info.wYpos));

    for (Bit = 1; Bit < (1U << JOY_CAPTURE_BUTTONS); Bit <<= 1)
    {
        if (((Last->wButtons ^ Info.wButtons) & Bit) == 0)
            continue;

        PostMessageW(Joy->CaptureWindow,
                     ((Info.wButtons & Bit) ? MM_JOY1BUTTONDOWN : MM_JOY1BUTTONUP) + Index,
                     Info.wButtons | (Bit << 8),
                     Position);
    }

    if (!Joy->Changed ||
        JoyDistance(Last->wXpos, Info.wXpos) > Joy->Threshold ||
        JoyDistance(Last->wYpos, Info.wYpos) > Joy->Threshold)
    {
        PostMessageW(Joy->CaptureWindow, MM_JOY1MOVE + Index, Info.wButtons, Position);
    }

    if (!Joy->Changed || JoyDistance(Last->wZpos, Info.wZpos) > Joy->Threshold)
        PostMessageW(Joy->CaptureWindow, MM_JOY1ZMOVE + Index, Info.wButtons, LOWORD(Info.wZpos));

    *Last = Info;
}

VOID
JOY_Init(VOID)
{
    InitializeCriticalSection(&JoyLock);
    JoyLockReady = TRUE;
}

/**
 * @brief Process detach: closes the sticks and lets go of DirectInput.
 */
VOID
JOY_Cleanup(VOID)
{
    if (!JoyLockReady)
        return;

    if (JoyEvent != NULL)
    {
        JoyCloseAll();
        if (!JoyInputGone())
        {
            if (JoyConfig != NULL)
                JoyConfig->lpVtbl->Release(JoyConfig);
            if (JoyInput != NULL)
                IDirectInput_Release(JoyInput);
            JoyConfig = NULL;
            JoyInput = NULL;
        }
    }

    if (JoyDinput != NULL)
        FreeLibrary(JoyDinput);
    if (JoyEvent != NULL)
    {
        CloseHandle(JoyEvent);
        JoyEvent = NULL;
    }

    DeleteCriticalSection(&JoyLock);
    JoyLockReady = FALSE;
}

/**
 * @brief Drops every open joystick and tells the system the configuration changed.
 */
MMRESULT
WINAPI
joyConfigChanged(
    _In_ DWORD dwFlags)
{
    if (dwFlags != 0)
        return JOYERR_PARMS;

    EnterCriticalSection(&JoyLock);
    JoyCloseAll();
    LeaveCriticalSection(&JoyLock);

    PostMessageW(HWND_BROADCAST, JoyChangedMessage, 0, 0);
    return JOYERR_NOERROR;
}

/**
 * @brief Number of joystick ids, which is fixed.
 */
UINT
WINAPI
joyGetNumDevs(VOID)
{
    return JOY_ID_LIMIT;
}

MMRESULT
WINAPI
joyGetDevCapsW(
    _In_ UINT_PTR uJoyID,
    _Out_writes_bytes_(cbjc) LPJOYCAPSW pjc,
    _In_ UINT cbjc)
{
    HRESULT hr;

    if (pjc == NULL)
        return MMSYSERR_INVALPARAM;
    if (cbjc != sizeof(JOYCAPSW) && cbjc != sizeof(JOYCAPS2W))
        return JOYERR_PARMS;

    JoyEnsureInit();
    ZeroMemory(pjc, cbjc);

    /* Id -1 only asks for the registry key name */
    if (uJoyID == (UINT_PTR)-1)
    {
        lstrcpynW(pjc->szRegKey, JOY_REGKEY_NAME, ARRAYSIZE(pjc->szRegKey));
        return JOYERR_NOERROR;
    }
    if (uJoyID >= JOY_ID_LIMIT)
        return MMSYSERR_NODRIVER;

    EnterCriticalSection(&JoyLock);
    hr = JoyOpen((UINT)uJoyID, pjc);
    LeaveCriticalSection(&JoyLock);
    return FAILED(hr) ? JOYERR_PARMS : JOYERR_NOERROR;
}

MMRESULT
WINAPI
joyGetDevCapsA(
    _In_ UINT_PTR uJoyID,
    _Out_writes_bytes_(cbjc) LPJOYCAPSA pjc,
    _In_ UINT cbjc)
{
    JOYCAPS2W Wide;
    JOYCAPS2A Narrow;
    MMRESULT Result;

    if (pjc == NULL)
        return MMSYSERR_INVALPARAM;
    if (cbjc != sizeof(JOYCAPSA) && cbjc != sizeof(JOYCAPS2A))
        return JOYERR_PARMS;

    if (uJoyID == (UINT_PTR)-1)
    {
        lstrcpynA(pjc->szRegKey, "DINPUT.DLL", sizeof(pjc->szRegKey));
        return JOYERR_NOERROR;
    }
    if (uJoyID >= JOY_ID_LIMIT)
        return MMSYSERR_NODRIVER;

    ZeroMemory(pjc, cbjc);
    ZeroMemory(&Wide, sizeof(Wide));
    Result = joyGetDevCapsW(uJoyID, (LPJOYCAPSW)&Wide, sizeof(Wide));
    if (Result != JOYERR_NOERROR)
        return Result;

    ZeroMemory(&Narrow, sizeof(Narrow));
    Narrow.wMid = Wide.wMid;
    Narrow.wPid = Wide.wPid;
    WideCharToMultiByte(CP_ACP, WC_COMPOSITECHECK, Wide.szPname, -1, Narrow.szPname, sizeof(Narrow.szPname), NULL, NULL);
    Narrow.wXmin = Wide.wXmin;
    Narrow.wXmax = Wide.wXmax;
    Narrow.wYmin = Wide.wYmin;
    Narrow.wYmax = Wide.wYmax;
    Narrow.wZmin = Wide.wZmin;
    Narrow.wZmax = Wide.wZmax;
    Narrow.wNumButtons = Wide.wNumButtons;
    Narrow.wPeriodMin = Wide.wPeriodMin;
    Narrow.wPeriodMax = Wide.wPeriodMax;
    Narrow.wRmin = Wide.wRmin;
    Narrow.wRmax = Wide.wRmax;
    Narrow.wUmin = Wide.wUmin;
    Narrow.wUmax = Wide.wUmax;
    Narrow.wVmin = Wide.wVmin;
    Narrow.wVmax = Wide.wVmax;
    Narrow.wCaps = Wide.wCaps;
    Narrow.wMaxAxes = Wide.wMaxAxes;
    Narrow.wNumAxes = Wide.wNumAxes;
    Narrow.wMaxButtons = Wide.wMaxButtons;
    WideCharToMultiByte(CP_ACP, WC_COMPOSITECHECK, Wide.szRegKey, -1, Narrow.szRegKey, sizeof(Narrow.szRegKey), NULL, NULL);
    WideCharToMultiByte(CP_ACP, WC_COMPOSITECHECK, Wide.szOEMVxD, -1, Narrow.szOEMVxD, sizeof(Narrow.szOEMVxD), NULL, NULL);
    Narrow.ManufacturerGuid = Wide.ManufacturerGuid;
    Narrow.ProductGuid = Wide.ProductGuid;
    Narrow.NameGuid = Wide.NameGuid;

    CopyMemory(pjc, &Narrow, cbjc);
    return JOYERR_NOERROR;
}

MMRESULT
WINAPI
joyGetPosEx(
    _In_ UINT uJoyID,
    _Inout_ LPJOYINFOEX pji)
{
    MMRESULT Result;

    if (pji == NULL || pji->dwSize < sizeof(JOYINFOEX))
        return JOYERR_PARMS;

    JoyEnsureInit();
    EnterCriticalSection(&JoyLock);
    Result = JoyReadPosition(uJoyID, pji);
    LeaveCriticalSection(&JoyLock);
    return Result;
}

MMRESULT
WINAPI
joyGetPos(
    _In_ UINT uJoyID,
    _Out_ LPJOYINFO pji)
{
    JOYINFOEX Info;
    MMRESULT Result;

    if (pji == NULL)
        return MMSYSERR_INVALPARAM;

    ZeroMemory(&Info, sizeof(Info));
    Info.dwSize = sizeof(Info);
    Info.dwFlags = JOY_RETURNX | JOY_RETURNY | JOY_RETURNZ | JOY_RETURNBUTTONS;
    Result = joyGetPosEx(uJoyID, &Info);
    if (Result != JOYERR_NOERROR)
        return Result;

    pji->wXpos = Info.dwXpos;
    pji->wYpos = Info.dwYpos;
    pji->wZpos = Info.dwZpos;
    pji->wButtons = Info.dwButtons;
    return JOYERR_NOERROR;
}

MMRESULT
WINAPI
joyGetThreshold(
    _In_ UINT uJoyID,
    _Out_ LPUINT puThreshold)
{
    MMRESULT Result = MMSYSERR_INVALPARAM;

    if (puThreshold == NULL || uJoyID >= JOY_ID_LIMIT)
        return MMSYSERR_INVALPARAM;

    EnterCriticalSection(&JoyLock);
    if (SUCCEEDED(JoyOpen(uJoyID, NULL)))
    {
        *puThreshold = JoyDevices[uJoyID]->Threshold;
        Result = JOYERR_NOERROR;
    }
    LeaveCriticalSection(&JoyLock);
    return Result;
}

MMRESULT
WINAPI
joySetThreshold(
    _In_ UINT uJoyID,
    _In_ UINT uThreshold)
{
    MMRESULT Result = MMSYSERR_INVALPARAM;

    if (uJoyID >= JOY_ID_LIMIT || uThreshold > 0xFFFF)
        return MMSYSERR_INVALPARAM;

    EnterCriticalSection(&JoyLock);
    if (SUCCEEDED(JoyOpen(uJoyID, NULL)))
    {
        JoyDevices[uJoyID]->Threshold = uThreshold;
        Result = JOYERR_NOERROR;
    }
    LeaveCriticalSection(&JoyLock);
    return Result;
}

/**
 * @brief Stops the capture timer. The capture window stays recorded on the stick.
 */
MMRESULT
WINAPI
joyReleaseCapture(
    _In_ UINT uJoyID)
{
    PJOY_DEVICE Joy;

    if (uJoyID >= JOY_ID_LIMIT)
        return JOYERR_PARMS;

    JoyEnsureInit();
    if (JoyDevices[uJoyID] == NULL)
        return MMSYSERR_INVALPARAM;

    EnterCriticalSection(&JoyLock);
    Joy = JoyDevices[uJoyID];
    if (Joy != NULL && Joy->Timer != 0)
        KillTimer(NULL, Joy->Timer);
    LeaveCriticalSection(&JoyLock);
    return JOYERR_NOERROR;
}

/**
 * @brief Starts posting MM_JOY* messages for joystick uJoyID to hwnd.
 *
 * Only two captures are ever handed out per process.
 */
MMRESULT
WINAPI
joySetCapture(
    _In_ HWND hwnd,
    _In_ UINT uJoyID,
    _In_ UINT uPeriod,
    _In_ BOOL fChanged)
{
    PJOY_DEVICE Joy;
    JOYCAPSW Caps;
    JOYINFO Info;
    MMRESULT Result;
    UINT Period;

    if (hwnd == NULL || !IsWindow(hwnd) || uJoyID >= JOY_ID_LIMIT)
        return JOYERR_PARMS;
    if (JoyCaptureCount >= JOY_CAPTURE_LIMIT)
        return MMSYSERR_NODRIVER;

    JoyEnsureInit();

    Period = min(max(uPeriod, JOY_PERIOD_MIN), JOY_PERIOD_MAX);

    Joy = JoyDevices[uJoyID];
    if (Joy != NULL)
    {
        if (Joy->CaptureWindow == hwnd)
        {
            if (Joy->Period == Period && Joy->Changed == fChanged)
                return JOYERR_NOCANDO;

            Joy->Period = Period;
            Joy->Changed = fChanged;
            return JOYERR_NOERROR;
        }
        if (IsWindow(Joy->CaptureWindow))
            return JOYERR_NOCANDO;
    }

    ZeroMemory(&Caps, sizeof(Caps));
    if (joyGetDevCapsW(uJoyID, &Caps, sizeof(Caps)) != JOYERR_NOERROR)
        return MMSYSERR_NODRIVER;
    Period = min(max(Period, Caps.wPeriodMin), Caps.wPeriodMax);

    Result = joyGetPos(uJoyID, &Info);
    if (Result != JOYERR_NOERROR)
        return Result;

    EnterCriticalSection(&JoyLock);
    if (FAILED(JoyOpen(uJoyID, NULL)))
    {
        Result = MMSYSERR_NODRIVER;
    }
    else
    {
        Joy = JoyDevices[uJoyID];
        Joy->Timer = SetTimer(NULL, 0, Period, JoyPollTimer);
        if (Joy->Timer != 0)
        {
            Joy->CaptureWindow = hwnd;
            Joy->CaptureIndex = JoyCaptureCount;
            JoyCaptureCount += 1;
            Joy->Period = Period;
            Joy->Changed = fChanged;
            Joy->Threshold = 0;
        }
        else
        {
            JoyClose(uJoyID);
            Result = JOYERR_NOCANDO;
        }
    }
    LeaveCriticalSection(&JoyLock);
    return Result;
}
