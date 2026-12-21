/*
 * COPYRIGHT:        See COPYING in the top level directory
 * PROJECT:          ReactOS Win32k subsystem
 * PURPOSE:          General input functions
 * FILE:             win32ss/user/ntuser/input.c
 * PROGRAMERS:       Casper S. Hornstrup (chorns@users.sourceforge.net)
 *                   Rafal Harabien (rafalh@reactos.org)
 */

#include <win32k.h>
#include <ndk/lpctypes.h>
#include <reactos/subsys/win/winstamsg.h>
DBG_DEFAULT_CHANNEL(UserInput);

/* DPRINT1 for what session bring-up needs to show in release builds too */
#define NDEBUG
#include <debug.h>

/* LastRITEventTickCount update cycle has been adjusted from 60s to 1s since NT6 */
#if (NTDDI_VERSION < NTDDI_VISTA)
#define LAST_RIT_EVENT_UPDATE_INTERVAL 60000UL
#else
#define LAST_RIT_EVENT_UPDATE_INTERVAL 1000UL
#endif

/* Digitizer device configuration collection and the input mode feature it carries */
#define DIGITIZER_USAGE_PAGE            0x0D
#define DIGITIZER_DEVICE_CONFIGURATION  0x0E
#define DIGITIZER_INPUT_MODE            0x52
#define DIGITIZER_MODE_MULTI_INPUT      2
#define DIGITIZER_MODE_TOUCHPAD         3
#define DIGITIZER_SURFACE_SWITCH        0x57
#define DIGITIZER_BUTTON_SWITCH         0x58

static
VOID NTAPI
RITReadApc(
    _In_ PVOID ApcContext,
    _In_ PIO_STATUS_BLOCK IoStatusBlock,
    _In_ ULONG Reserved);

/* GLOBALS *******************************************************************/

PTHREADINFO ptiRawInput;
PKTIMER MasterTimer = NULL;
PATTACHINFO gpai = NULL;
INT paiCount = 0;
LONG gKeyboardFlags;
PKEVENT gKeyboardUpdatesEvent;
PINPUT_DEVICE_INFO gpInputDeviceInfo = NULL;
PERESOURCE gpDeviceInfoListMutex = NULL;

static DWORD gNumberOfKeyboards = 0;
static DWORD LastInputTick = 0;
static PKEVENT gDeviceListChangedEvent;

/* Set by a connect or disconnect, the raw input thread then takes the new remote channels */
static LONG gRemoteInputChanged;

/* Remote channel file each remote device reads, by RIM_TYPEMOUSE and RIM_TYPEKEYBOARD */
static PFILE_OBJECT gRemoteInputSource[RIM_TYPEKEYBOARD + 1];

/* Set when csrss ends the session, the raw input thread then exits */
static PKEVENT gRitExitEvent;
static BOOLEAN gbRitExited;

/* HID collections are rescanned on this period, win32k cannot take PnP callbacks in session space */
#define HID_SCAN_PERIOD_MS 2000
static PKTIMER gHidScanTimer;

static const GUID HidInterfaceGuid =
    { 0x4D1E55B2, 0xF16F, 0x11CF, { 0x88, 0xCB, 0x00, 0x11, 0x11, 0x00, 0x00, 0x30 } };

/* Each keyboard and mouse has its own class device, found through these interfaces */
static const GUID KeyboardInterfaceGuid =
    { 0x884B96C3, 0x56EF, 0x11D1, { 0xBC, 0x8C, 0x00, 0xA0, 0xC9, 0x14, 0x05, 0xDD } };
static const GUID MouseInterfaceGuid =
    { 0x378DE44C, 0x56EF, 0x11D1, { 0xBC, 0x8C, 0x00, 0xA0, 0xC9, 0x14, 0x05, 0xDD } };

/* HID collections already looked at that are not touch screens */
typedef struct _HID_SKIPPED_DEVICE
{
    struct _HID_SKIPPED_DEVICE *Next;
    UNICODE_STRING Name;
} HID_SKIPPED_DEVICE, *PHID_SKIPPED_DEVICE;

static PHID_SKIPPED_DEVICE gHidSkippedDevices;

/* FUNCTIONS *****************************************************************/

/*
 * IntLastInputTick
 *
 * Updates or gets last input tick count
 */
static DWORD FASTCALL
IntLastInputTick(BOOL bUpdate)
{
    if (bUpdate)
    {
        LastInputTick = EngGetTickCount32();
        if (gpsi)
        {
            gpsi->dwLastRITEventTickCount = LastInputTick;
            if (gpsi->dwLastRITEventTickCount - gpsi->dwLastSystemRITEventTickCountUpdate >
                LAST_RIT_EVENT_UPDATE_INTERVAL)
            {
                SharedUserData->LastSystemRITEventTickCount = LastInputTick;
                gpsi->dwLastSystemRITEventTickCountUpdate = LastInputTick;
            }
        }
    }
    return LastInputTick;
}

/*
 * DoTheScreenSaver
 *
 * Check if screensaver should be started and sends message to SAS window
 */
VOID FASTCALL
DoTheScreenSaver(VOID)
{
    DWORD Test, TO;

    if (gspv.iScrSaverTimeout > 0) // Zero means Off.
    {
        Test = EngGetTickCount32();
        Test = Test - LastInputTick;
        TO = 1000 * gspv.iScrSaverTimeout;
        if (Test > TO)
        {
            TRACE("Screensaver Message Start! Tick %lu Timeout %d \n", Test, gspv.iScrSaverTimeout);

            if (ppiScrnSaver) // We are or we are not the screensaver, prevent reentry...
            {
                if (!(ppiScrnSaver->W32PF_flags & W32PF_IDLESCREENSAVER))
                {
                    ppiScrnSaver->W32PF_flags |= W32PF_IDLESCREENSAVER;
                    ERR("Screensaver is Idle\n");
                }
            }
            else
            {
                PUSER_MESSAGE_QUEUE ForegroundQueue = IntGetFocusMessageQueue();
                if (ForegroundQueue && ForegroundQueue->spwndActive)
                    UserPostMessage(hwndSAS, WM_LOGONNOTIFY, LN_START_SCREENSAVE, 1); // lParam 1 == Secure
                else
                    UserPostMessage(hwndSAS, WM_LOGONNOTIFY, LN_START_SCREENSAVE, 0);
            }
        }
    }
}

/*
 * CreateInputDevice
 *
 * Create input device structure
 *
 */
static
PINPUT_DEVICE_INFO
CreateInputDevice(
    _In_ UCHAR DeviceType,
    _In_ PUNICODE_STRING DeviceName)
{
    PINPUT_DEVICE_INFO DeviceInfo;

    DeviceInfo = ExAllocatePoolWithTag(PagedPool, sizeof(*DeviceInfo) + DeviceName->Length + sizeof(UNICODE_NULL), USERTAG_PNP);
    if (!DeviceInfo)
    {
        ERR("Failed to allocate memory for INPUT_DEVICE_INFO\n");
        return NULL;
    }

    RtlZeroMemory(DeviceInfo, sizeof(*DeviceInfo));
    DeviceInfo->DeviceType = DeviceType;
    DeviceInfo->DeviceName.Buffer = (PWCH)(DeviceInfo + 1);
    DeviceInfo->DeviceName.MaximumLength = DeviceName->Length + sizeof(UNICODE_NULL);
    RtlCopyUnicodeString(&DeviceInfo->DeviceName, DeviceName);

    AcquireDeviceInfoListMutex();
    DeviceInfo->pNextDeviceInfo = gpInputDeviceInfo;
    gpInputDeviceInfo = DeviceInfo;
    ReleaseDeviceInfoListMutex();

    KeSetEvent(gDeviceListChangedEvent, EVENT_INCREMENT, FALSE);
    return DeviceInfo;
}

/*
 * OpenInputDevice
 *
 * Opens input device for asynchronous access
 */
static
NTSTATUS NTAPI
OpenInputDevice(
    _In_ PINPUT_DEVICE_INFO DeviceInfo)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    NTSTATUS Status;
    IO_STATUS_BLOCK Iosb;

    InitializeObjectAttributes(&ObjectAttributes,
                               &DeviceInfo->DeviceName,
                               OBJ_KERNEL_HANDLE,
                               NULL,
                               NULL);

    /* Read only and shared for writing, so an app can still open the device without read access */
    Status = ZwOpenFile(&DeviceInfo->Handle,
                        FILE_READ_DATA | SYNCHRONIZE,
                        &ObjectAttributes,
                        &Iosb,
                        FILE_SHARE_WRITE,
                        0);
    if (!NT_SUCCESS(Status))
    {
        ERR("ZwOpenFile('%wZ') failed with status 0x%08x\n", &DeviceInfo->DeviceName, Status);
        return Status;
    }

    if (DeviceInfo->DeviceType == RIM_TYPEKEYBOARD)
    {
        Status = ZwDeviceIoControlFile(DeviceInfo->Handle,
                                       NULL,
                                       NULL,
                                       NULL,
                                       &DeviceInfo->Iosb,
                                       IOCTL_KEYBOARD_QUERY_ATTRIBUTES,
                                       NULL, 0,
                                       &DeviceInfo->Keyboard.Attributes,
                                       sizeof(DeviceInfo->Keyboard.Attributes));
        if (!NT_SUCCESS(Status))
        {
            ERR("ZwDeviceIoControlFile('%wZ', IOCTL_KEYBOARD_QUERY_ATTRIBUTES) failed with status 0x%08x\n", &DeviceInfo->DeviceName, Status);
        }
        UserInitKeyboard(DeviceInfo->Handle);
        InterlockedOr(&gKeyboardFlags, KBD_UPDATE_LEDS | KBD_UPDATE_TYPEMATIC);
        KeSetEvent(gKeyboardUpdatesEvent, IO_NO_INCREMENT, FALSE);
    }
    else if (DeviceInfo->DeviceType == RIM_TYPEMOUSE)
    {
        Status = ZwDeviceIoControlFile(DeviceInfo->Handle,
                                       NULL,
                                       NULL,
                                       NULL,
                                       &DeviceInfo->Iosb,
                                       IOCTL_MOUSE_QUERY_ATTRIBUTES,
                                       NULL, 0,
                                       &DeviceInfo->Mouse.Attributes,
                                       sizeof(DeviceInfo->Mouse.Attributes));
        if (!NT_SUCCESS(Status))
        {
            ERR("ZwDeviceIoControlFile('%wZ', IOCTL_MOUSE_QUERY_ATTRIBUTES) failed with status 0x%08x\n", &DeviceInfo->DeviceName, Status);
        }
    }

    return STATUS_SUCCESS;
}

static
VOID
CloseInputDevice(
    _In_ PINPUT_DEVICE_INFO DeviceInfo)
{
    ASSERT(DeviceInfo->Handle);
    (void)ZwCancelIoFile(DeviceInfo->Handle, &DeviceInfo->Iosb);
    ObCloseHandle(DeviceInfo->Handle, KernelMode);
}

static
VOID
StartReadInputDevice(
    _In_ PINPUT_DEVICE_INFO DeviceInfo)
{
    PVOID Buffer;
    SIZE_T BufferSize;
    LARGE_INTEGER ByteOffset;

    ByteOffset.QuadPart = (LONGLONG)0;

    if (DeviceInfo->DeviceType == RIM_TYPEKEYBOARD)
    {
        Buffer = &DeviceInfo->Keyboard.Data,
        BufferSize = sizeof(DeviceInfo->Keyboard.Data);
    }
    else if (DeviceInfo->DeviceType == RIM_TYPEMOUSE)
    {
        Buffer = &DeviceInfo->Mouse.Data,
        BufferSize = sizeof(DeviceInfo->Mouse.Data);
    }
    else if (DeviceInfo->DeviceType == RIM_TYPEHID && DeviceInfo->Hid.ReportBuffer)
    {
        Buffer = DeviceInfo->Hid.ReportBuffer;
        BufferSize = DeviceInfo->Hid.ReportLength;
    }
    else
        return;

    DeviceInfo->Status = ZwReadFile(
        DeviceInfo->Handle,
        NULL,
        RITReadApc,
        DeviceInfo,
        &DeviceInfo->Iosb,
        Buffer,
        BufferSize,
        &ByteOffset,
        NULL);
}

static
VOID NTAPI
RITReadApc(
    _In_ PVOID ApcContext,
    _In_ PIO_STATUS_BLOCK IoStatusBlock,
    _In_ ULONG Reserved)
{
    PINPUT_DEVICE_INFO DeviceInfo = ApcContext;

    if (DeviceInfo->Handle && NT_SUCCESS(IoStatusBlock->Status))
    {
        if (DeviceInfo->DeviceType == RIM_TYPEKEYBOARD)
        {
            TRACE("KeyboardEvent: %s %04x\n",
                  (DeviceInfo->Keyboard.Data.Flags & KEY_BREAK) ? "up" : "down",
                  DeviceInfo->Keyboard.Data.MakeCode);

            /* Set LastInputTick */
            IntLastInputTick(TRUE);

            /* Process data */
            UserEnterExclusive();
            UserProcessKeyboardInput(DeviceInfo, &DeviceInfo->Keyboard.Data);
            UserLeave();
        }
        else if (DeviceInfo->DeviceType == RIM_TYPEMOUSE)
        {
            TRACE("MouseEvent\n");

            /* Set LastInputTick */
            IntLastInputTick(TRUE);

            /* Process data */
            UserEnterExclusive();
            UserProcessMouseInput(DeviceInfo, &DeviceInfo->Mouse.Data);
            UserLeave();
        }
        else if (DeviceInfo->DeviceType == RIM_TYPEHID)
        {
            IntLastInputTick(TRUE);

            UserEnterExclusive();
            if (DeviceInfo->Hid.Touchpad)
                UserProcessTouchpadReport(DeviceInfo, DeviceInfo->Hid.ReportBuffer, (ULONG)IoStatusBlock->Information);
            else if (DeviceInfo->Hid.InteractiveCtrl)
                UserProcessInteractiveCtrlReport(DeviceInfo, DeviceInfo->Hid.ReportBuffer, (ULONG)IoStatusBlock->Information);
            else if (UserIsTouchInputEnabled())
                UserProcessTouchReport(DeviceInfo, DeviceInfo->Hid.ReportBuffer, (ULONG)IoStatusBlock->Information);
            UserLeave();
        }
    }

    if (DeviceInfo->DeviceType == RIM_TYPEHID)
    {
        static LONG TracedReads;

        if (InterlockedIncrement(&TracedReads) <= 16)
            ERR("Touch read 0x%08lx, %Iu bytes from %wZ\n",
                IoStatusBlock->Status, IoStatusBlock->Information, &DeviceInfo->DeviceName);
    }
    else if (DeviceInfo->DeviceType == RIM_TYPEMOUSE)
    {
        static LONG TracedMouseReads;

        if (InterlockedIncrement(&TracedMouseReads) <= 16)
        {
            ERR("Mouse read 0x%08lx, %Iu bytes from %wZ, flags 0x%x, buttons 0x%x, move %ld,%ld\n",
                IoStatusBlock->Status, IoStatusBlock->Information, &DeviceInfo->DeviceName,
                DeviceInfo->Mouse.Data.Flags, DeviceInfo->Mouse.Data.ButtonFlags,
                DeviceInfo->Mouse.Data.LastX, DeviceInfo->Mouse.Data.LastY);
        }
    }

    /* A failed read means the device went away, the next scan drops it */
    if (!NT_SUCCESS(IoStatusBlock->Status))
    {
        DeviceInfo->Status = IoStatusBlock->Status;
        return;
    }

    StartReadInputDevice(DeviceInfo);
}

static
BOOLEAN
HidIsKnownDevice(
    _In_ PUNICODE_STRING Name)
{
    PINPUT_DEVICE_INFO DeviceInfo;
    PHID_SKIPPED_DEVICE Skipped;

    for (DeviceInfo = gpInputDeviceInfo; DeviceInfo; DeviceInfo = DeviceInfo->pNextDeviceInfo)
    {
        if (RtlEqualUnicodeString(&DeviceInfo->DeviceName, Name, TRUE))
            return TRUE;
    }

    for (Skipped = gHidSkippedDevices; Skipped; Skipped = Skipped->Next)
    {
        if (RtlEqualUnicodeString(&Skipped->Name, Name, TRUE))
            return TRUE;
    }

    return FALSE;
}

static
VOID
HidSkipDevice(
    _In_ PUNICODE_STRING Name)
{
    PHID_SKIPPED_DEVICE Skipped;

    Skipped = ExAllocatePoolWithTag(PagedPool, sizeof(*Skipped) + Name->Length, USERTAG_PNP);
    if (!Skipped)
        return;

    Skipped->Name.Buffer = (PWCH)(Skipped + 1);
    Skipped->Name.Length = 0;
    Skipped->Name.MaximumLength = Name->Length;
    RtlCopyUnicodeString(&Skipped->Name, Name);
    Skipped->Next = gHidSkippedDevices;
    gHidSkippedDevices = Skipped;
}

/**
 * @brief Reads the collection information and parsed descriptor of one HID collection.
 */
static
NTSTATUS
HidQueryCollection(
    _In_ PUNICODE_STRING Name,
    _Out_ PHID_DEVICE_INFO Hid)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    IO_STATUS_BLOCK Iosb;
    HANDLE Handle;
    NTSTATUS Status;

    RtlZeroMemory(Hid, sizeof(*Hid));

    /* No read access, so a keyboard or mouse mapper below does not take this handle as its reader */
    InitializeObjectAttributes(&ObjectAttributes, Name, OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwOpenFile(&Handle,
                        FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                        &ObjectAttributes,
                        &Iosb,
                        FILE_SHARE_READ | FILE_SHARE_WRITE,
                        FILE_SYNCHRONOUS_IO_NONALERT);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = ZwDeviceIoControlFile(Handle, NULL, NULL, NULL, &Iosb,
                                   IOCTL_HID_GET_COLLECTION_INFORMATION,
                                   NULL, 0,
                                   &Hid->CollectionInformation, sizeof(Hid->CollectionInformation));
    if (NT_SUCCESS(Status) && Hid->CollectionInformation.DescriptorSize == 0)
        Status = STATUS_DEVICE_DATA_ERROR;
    if (!NT_SUCCESS(Status))
        goto Exit;

    Hid->PreparsedData = ExAllocatePoolWithTag(PagedPool, Hid->CollectionInformation.DescriptorSize, USERTAG_PNP);
    if (!Hid->PreparsedData)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Exit;
    }

    Status = ZwDeviceIoControlFile(Handle, NULL, NULL, NULL, &Iosb,
                                   IOCTL_HID_GET_COLLECTION_DESCRIPTOR,
                                   NULL, 0,
                                   Hid->PreparsedData, Hid->CollectionInformation.DescriptorSize);
    if (NT_SUCCESS(Status) && HidP_GetCaps(Hid->PreparsedData, &Hid->Caps) != HIDP_STATUS_SUCCESS)
        Status = STATUS_DEVICE_DATA_ERROR;

    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Hid->PreparsedData, USERTAG_PNP);
        Hid->PreparsedData = NULL;
    }

Exit:
    ObCloseHandle(Handle, KernelMode);
    return Status;
}

static
VOID
HidFreeDevice(
    _In_ PINPUT_DEVICE_INFO DeviceInfo)
{
    if (DeviceInfo->Handle)
        ObCloseHandle(DeviceInfo->Handle, KernelMode);

    UserEnterExclusive();
    UserInteractiveCtrlDigitizerGone(DeviceInfo);
    if (DeviceInfo->Hid.Touchpad)
        UserCleanupTouchpadDevice(DeviceInfo);
    else if (DeviceInfo->Hid.InteractiveCtrl)
        UserCleanupInteractiveCtrlDevice(DeviceInfo);
    else
        UserCleanupTouchDevice(DeviceInfo);
    UserLeave();

    if (DeviceInfo->Hid.PreparsedData)
        ExFreePoolWithTag(DeviceInfo->Hid.PreparsedData, USERTAG_PNP);
    ExFreePoolWithTag(DeviceInfo, USERTAG_PNP);
}

/**
 * @brief Tells a precision touchpad apart by the selective reporting features of its configuration collection.
 */
static
BOOLEAN
HidIsTouchpadConfiguration(
    _In_ PHID_DEVICE_INFO Hid)
{
    static const USAGE Switches[] = { DIGITIZER_SURFACE_SWITCH, DIGITIZER_BUTTON_SWITCH };
    HIDP_BUTTON_CAPS ButtonCaps;
    HIDP_VALUE_CAPS ValueCaps;
    USHORT CapsCount;
    ULONG Index;

    for (Index = 0; Index < RTL_NUMBER_OF(Switches); Index++)
    {
        /* A one bit switch parses as a button, a wider one as a value */
        CapsCount = 1;
        if (HidP_GetSpecificButtonCaps(HidP_Feature, DIGITIZER_USAGE_PAGE, 0, Switches[Index],
                                       &ButtonCaps, &CapsCount, Hid->PreparsedData) == HIDP_STATUS_SUCCESS &&
            CapsCount != 0)
        {
            return TRUE;
        }

        CapsCount = 1;
        if (HidP_GetSpecificValueCaps(HidP_Feature, DIGITIZER_USAGE_PAGE, 0, Switches[Index],
                                      &ValueCaps, &CapsCount, Hid->PreparsedData) == HIDP_STATUS_SUCCESS &&
            CapsCount != 0)
        {
            return TRUE;
        }
    }

    return FALSE;
}

/**
 * @brief Builds a feature report that turns on the surface and button switches of a touchpad.
 */
static
PCHAR
HidBuildSwitchReport(
    _In_ PHID_DEVICE_INFO Hid,
    _In_opt_ PCHAR ModeReport,
    _In_ UCHAR ModeReportId,
    _Out_ PULONG Length)
{
    static const USAGE Switches[] = { DIGITIZER_SURFACE_SWITCH, DIGITIZER_BUTTON_SWITCH };
    HIDP_BUTTON_CAPS ButtonCaps;
    HIDP_VALUE_CAPS ValueCaps;
    USAGE Usage;
    USHORT CapsCount;
    ULONG UsageCount;
    ULONG Index;
    PCHAR Report = NULL;
    BOOLEAN Owned = FALSE;
    NTSTATUS Status;

    *Length = Hid->Caps.FeatureReportByteLength;

    for (Index = 0; Index < RTL_NUMBER_OF(Switches); Index++)
    {
        UCHAR ReportId;
        USHORT LinkCollection;
        BOOLEAN IsButton;

        CapsCount = 1;
        if (HidP_GetSpecificButtonCaps(HidP_Feature, DIGITIZER_USAGE_PAGE, 0, Switches[Index],
                                       &ButtonCaps, &CapsCount, Hid->PreparsedData) == HIDP_STATUS_SUCCESS &&
            CapsCount != 0)
        {
            ReportId = ButtonCaps.ReportID;
            LinkCollection = ButtonCaps.LinkCollection;
            IsButton = TRUE;
        }
        else
        {
            CapsCount = 1;
            if (HidP_GetSpecificValueCaps(HidP_Feature, DIGITIZER_USAGE_PAGE, 0, Switches[Index],
                                          &ValueCaps, &CapsCount, Hid->PreparsedData) != HIDP_STATUS_SUCCESS ||
                CapsCount == 0)
            {
                continue;
            }

            ReportId = ValueCaps.ReportID;
            LinkCollection = ValueCaps.LinkCollection;
            IsButton = FALSE;
        }

        /* Switches sharing the mode report are set in it, the touchpad then needs one request */
        if (!Report)
        {
            if (ModeReport && ReportId == ModeReportId)
            {
                Report = ModeReport;
            }
            else
            {
                Report = ExAllocatePoolWithTag(PagedPool, *Length, USERTAG_PNP);
                if (!Report)
                    return NULL;

                Owned = TRUE;
                if (HidP_InitializeReportForID(HidP_Feature, ReportId, Hid->PreparsedData,
                                               Report, *Length) != HIDP_STATUS_SUCCESS)
                {
                    ExFreePoolWithTag(Report, USERTAG_PNP);
                    return NULL;
                }
            }
        }

        if (IsButton)
        {
            Usage = Switches[Index];
            UsageCount = 1;
            Status = HidP_SetUsages(HidP_Feature, DIGITIZER_USAGE_PAGE, LinkCollection, &Usage, &UsageCount,
                                    Hid->PreparsedData, Report, *Length);
        }
        else
        {
            Status = HidP_SetUsageValue(HidP_Feature, DIGITIZER_USAGE_PAGE, LinkCollection, Switches[Index], 1,
                                        Hid->PreparsedData, Report, *Length);
        }

        if (Status != HIDP_STATUS_SUCCESS)
            ERR("Touchpad switch %x not set, 0x%08lx\n", Switches[Index], Status);
    }

    return Owned ? Report : NULL;
}

/**
 * @brief Puts a digitizer into the input mode win32k reads it in, through its configuration collection.
 *
 * A touch screen is switched right away. A touchpad is only switched once its touchpad
 * collection is accepted, until then it keeps working as a mouse.
 */
static
VOID
HidSetDigitizerInputMode(
    _In_ PUNICODE_STRING Name,
    _In_ PHID_DEVICE_INFO Hid)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    HIDP_VALUE_CAPS ValueCaps;
    IO_STATUS_BLOCK Iosb;
    USHORT CapsCount = 1;
    PCHAR SwitchReport;
    PCHAR Report;
    ULONG SwitchLength;
    ULONG Length;
    HANDLE Handle;
    NTSTATUS Status;
    BOOLEAN Touchpad;

    if (HidP_GetSpecificValueCaps(HidP_Feature, DIGITIZER_USAGE_PAGE, 0, DIGITIZER_INPUT_MODE,
                                  &ValueCaps, &CapsCount, Hid->PreparsedData) != HIDP_STATUS_SUCCESS ||
        CapsCount == 0)
    {
        return;
    }

    Length = Hid->Caps.FeatureReportByteLength;
    if (Length == 0)
        return;

    Report = ExAllocatePoolWithTag(PagedPool, Length, USERTAG_PNP);
    if (!Report)
        return;

    Touchpad = HidIsTouchpadConfiguration(Hid);

    if (HidP_InitializeReportForID(HidP_Feature, ValueCaps.ReportID, Hid->PreparsedData,
                                   Report, Length) != HIDP_STATUS_SUCCESS ||
        HidP_SetUsageValue(HidP_Feature, DIGITIZER_USAGE_PAGE, ValueCaps.LinkCollection,
                           DIGITIZER_INPUT_MODE,
                           Touchpad ? DIGITIZER_MODE_TOUCHPAD : DIGITIZER_MODE_MULTI_INPUT,
                           Hid->PreparsedData, Report, Length) != HIDP_STATUS_SUCCESS)
    {
        goto Exit;
    }

    if (Touchpad)
    {
        SwitchReport = HidBuildSwitchReport(Hid, Report, ValueCaps.ReportID, &SwitchLength);
        UserTouchpadConfigArrived(Name, (PUCHAR)Report, Length, (PUCHAR)SwitchReport, SwitchLength);
        ERR("Digitizer configuration %wZ is a touchpad, mode report %u waits for the touchpad\n",
            Name, ValueCaps.ReportID);

        if (SwitchReport)
            ExFreePoolWithTag(SwitchReport, USERTAG_PNP);
        goto Exit;
    }

    InitializeObjectAttributes(&ObjectAttributes, Name, OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwOpenFile(&Handle,
                        FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                        &ObjectAttributes,
                        &Iosb,
                        FILE_SHARE_READ | FILE_SHARE_WRITE,
                        FILE_SYNCHRONOUS_IO_NONALERT);
    if (NT_SUCCESS(Status))
    {
        Status = ZwDeviceIoControlFile(Handle, NULL, NULL, NULL, &Iosb,
                                       IOCTL_HID_SET_FEATURE,
                                       Report, Length,
                                       NULL, 0);
        ObCloseHandle(Handle, KernelMode);
    }

    ERR("Digitizer configuration %wZ, input mode report %u, status 0x%08lx\n",
        Name, ValueCaps.ReportID, Status);

Exit:
    ExFreePoolWithTag(Report, USERTAG_PNP);
}

/**
 * @brief Opens a touch screen collection and starts reading it.
 */
static
VOID
HidAddTouchDevice(
    _In_ PUNICODE_STRING Name)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    PINPUT_DEVICE_INFO DeviceInfo;
    PINPUT_DEVICE_INFO *Link;
    IO_STATUS_BLOCK Iosb;
    HID_DEVICE_INFO Hid;
    BOOLEAN IsTouch;
    BOOLEAN IsTouchpad = FALSE;
    NTSTATUS Status;

    /* Collections kbdhid or mouhid hold exclusively fail here and are skipped */
    Status = HidQueryCollection(Name, &Hid);
    if (!NT_SUCCESS(Status))
    {
        ERR("HID collection %wZ not queried, 0x%08lx\n", Name, Status);
        HidSkipDevice(Name);
        return;
    }

    /* The configuration collection never reports, it only takes the mode the digitizer works in */
    if (Hid.Caps.UsagePage == DIGITIZER_USAGE_PAGE && Hid.Caps.Usage == DIGITIZER_DEVICE_CONFIGURATION)
    {
        HidSetDigitizerInputMode(Name, &Hid);
        ExFreePoolWithTag(Hid.PreparsedData, USERTAG_PNP);
        HidSkipDevice(Name);
        return;
    }

    DeviceInfo = CreateInputDevice(RIM_TYPEHID, Name);
    if (!DeviceInfo)
    {
        ExFreePoolWithTag(Hid.PreparsedData, USERTAG_PNP);
        return;
    }

    DeviceInfo->Hid = Hid;

    UserEnterExclusive();
    IsTouch = UserInitTouchDevice(DeviceInfo);
    if (!IsTouch)
        IsTouch = IsTouchpad = UserInitTouchpadDevice(DeviceInfo);
    if (!IsTouch)
        IsTouch = UserInitInteractiveCtrlDevice(DeviceInfo);
    UserLeave();

    ERR("HID collection %wZ, usage %x:%x, input report %u bytes, touch %d, touchpad %d\n",
        Name, Hid.Caps.UsagePage, Hid.Caps.Usage, Hid.Caps.InputReportByteLength, IsTouch, IsTouchpad);

    if (IsTouch)
    {
        InitializeObjectAttributes(&ObjectAttributes, Name, OBJ_KERNEL_HANDLE, NULL, NULL);
        Status = ZwOpenFile(&DeviceInfo->Handle,
                            GENERIC_READ,
                            &ObjectAttributes,
                            &Iosb,
                            FILE_SHARE_READ | FILE_SHARE_WRITE,
                            0);
        ERR("Touch device open 0x%08lx\n", Status);
        if (NT_SUCCESS(Status))
        {
            StartReadInputDevice(DeviceInfo);

            /* Contacts only arrive once the touchpad leaves mouse mode */
            if (IsTouchpad)
                UserTouchpadArrived(Name);
            return;
        }

        DeviceInfo->Handle = NULL;
    }

    /* Not a usable touch screen: drop the entry, remember the name */
    AcquireDeviceInfoListMutex();
    for (Link = &gpInputDeviceInfo; *Link; Link = &(*Link)->pNextDeviceInfo)
    {
        if (*Link == DeviceInfo)
        {
            *Link = DeviceInfo->pNextDeviceInfo;
            break;
        }
    }
    ReleaseDeviceInfoListMutex();

    HidFreeDevice(DeviceInfo);
    HidSkipDevice(Name);
}

/**
 * @brief Starts reading a remote keyboard or mouse through its own kernel handle to the
 *        channel file. The connect block only lends the handle of csrss.
 */
static
VOID
AddRemoteInputDevice(
    _In_ UCHAR DeviceType,
    _In_ PFILE_OBJECT FileObject,
    _In_ ACCESS_MASK GrantedAccess)
{
    static UNICODE_STRING KeyboardName = RTL_CONSTANT_STRING(L"\\RemoteKeyboard");
    static UNICODE_STRING MouseName = RTL_CONSTANT_STRING(L"\\RemoteMouse");
    PINPUT_DEVICE_INFO DeviceInfo;
    PUNICODE_STRING Name;
    HANDLE Handle;
    NTSTATUS Status;

    Status = ObOpenObjectByPointer(FileObject,
                                   OBJ_KERNEL_HANDLE,
                                   NULL,
                                   GrantedAccess,
                                   *IoFileObjectType,
                                   KernelMode,
                                   &Handle);
    if (!NT_SUCCESS(Status))
    {
        ERR("Remote input channel could not be opened, 0x%08lx\n", Status);
        return;
    }

    Name = (DeviceType == RIM_TYPEKEYBOARD) ? &KeyboardName : &MouseName;
    DeviceInfo = ExAllocatePoolWithTag(PagedPool,
                                       sizeof(*DeviceInfo) + Name->Length + sizeof(UNICODE_NULL),
                                       USERTAG_PNP);
    if (!DeviceInfo)
    {
        ObCloseHandle(Handle, KernelMode);
        return;
    }

    RtlZeroMemory(DeviceInfo, sizeof(*DeviceInfo));
    DeviceInfo->DeviceType = DeviceType;
    DeviceInfo->Remote = TRUE;
    DeviceInfo->Handle = Handle;
    DeviceInfo->DeviceName.Buffer = (PWCH)(DeviceInfo + 1);
    DeviceInfo->DeviceName.MaximumLength = Name->Length + sizeof(UNICODE_NULL);
    RtlCopyUnicodeString(&DeviceInfo->DeviceName, Name);

    if (DeviceType == RIM_TYPEKEYBOARD)
    {
        Status = ZwDeviceIoControlFile(Handle,
                                       NULL,
                                       NULL,
                                       NULL,
                                       &DeviceInfo->Iosb,
                                       IOCTL_KEYBOARD_QUERY_ATTRIBUTES,
                                       NULL, 0,
                                       &DeviceInfo->Keyboard.Attributes,
                                       sizeof(DeviceInfo->Keyboard.Attributes));
        if (!NT_SUCCESS(Status))
            ERR("Remote keyboard attributes failed, 0x%08lx\n", Status);

        UserInitKeyboard(Handle);
        InterlockedOr(&gKeyboardFlags, KBD_UPDATE_LEDS | KBD_UPDATE_TYPEMATIC);
        KeSetEvent(gKeyboardUpdatesEvent, IO_NO_INCREMENT, FALSE);
    }
    else
    {
        Status = ZwDeviceIoControlFile(Handle,
                                       NULL,
                                       NULL,
                                       NULL,
                                       &DeviceInfo->Iosb,
                                       IOCTL_MOUSE_QUERY_ATTRIBUTES,
                                       NULL, 0,
                                       &DeviceInfo->Mouse.Attributes,
                                       sizeof(DeviceInfo->Mouse.Attributes));
        if (!NT_SUCCESS(Status))
            ERR("Remote mouse attributes failed, 0x%08lx\n", Status);
    }

    AcquireDeviceInfoListMutex();
    DeviceInfo->pNextDeviceInfo = gpInputDeviceInfo;
    gpInputDeviceInfo = DeviceInfo;
    ReleaseDeviceInfoListMutex();

    StartReadInputDevice(DeviceInfo);
}

/**
 * @brief Stops the remote devices of one type. A cancelled read fails and the next scan
 *        drops the device.
 */
static
VOID
RemoveRemoteInputDevices(
    _In_ UCHAR DeviceType)
{
    PINPUT_DEVICE_INFO DeviceInfo;
    IO_STATUS_BLOCK Iosb;

    AcquireDeviceInfoListMutex();
    for (DeviceInfo = gpInputDeviceInfo; DeviceInfo; DeviceInfo = DeviceInfo->pNextDeviceInfo)
    {
        if (!DeviceInfo->Remote || DeviceInfo->DeviceType != DeviceType)
            continue;

        if (NT_SUCCESS(DeviceInfo->Status) && DeviceInfo->Handle)
            (void)ZwCancelIoFile(DeviceInfo->Handle, &Iosb);
    }
    ReleaseDeviceInfoListMutex();
}

/**
 * @brief Follows the remote channels of the session: a connect opens its keyboard and mouse,
 *        a disconnect or reconnect drops the ones of the terminal that went away.
 */
static
VOID
SyncRemoteInputDevices(VOID)
{
    static const UCHAR Types[] = { RIM_TYPEKEYBOARD, RIM_TYPEMOUSE };
    OBJECT_HANDLE_INFORMATION HandleInfo;
    PFILE_OBJECT FileObject;
    HANDLE Channel;
    ULONG i;
    NTSTATUS Status;

    for (i = 0; i < RTL_NUMBER_OF(Types); i++)
    {
        FileObject = NULL;
        HandleInfo.GrantedAccess = 0;

        UserEnterShared();
        Channel = UserGetRemoteInputChannel(Types[i]);
        if (Channel)
        {
            Status = ObReferenceObjectByHandle(Channel,
                                               0,
                                               *IoFileObjectType,
                                               KernelMode,
                                               (PVOID *)&FileObject,
                                               &HandleInfo);
            if (!NT_SUCCESS(Status))
                FileObject = NULL;
        }
        UserLeave();

        if (FileObject == gRemoteInputSource[Types[i]])
        {
            if (FileObject)
                ObDereferenceObject(FileObject);
            continue;
        }

        if (gRemoteInputSource[Types[i]])
        {
            RemoveRemoteInputDevices(Types[i]);
            ObDereferenceObject(gRemoteInputSource[Types[i]]);
            gRemoteInputSource[Types[i]] = NULL;
        }

        if (FileObject)
        {
            AddRemoteInputDevice(Types[i], FileObject, HandleInfo.GrantedAccess);
            gRemoteInputSource[Types[i]] = FileObject;
        }
    }
}

/**
 * @brief Tells the raw input thread that the remote channels of the session changed.
 */
VOID
NTAPI
UserRemoteInputChanged(VOID)
{
    InterlockedExchange(&gRemoteInputChanged, 1);
    if (gDeviceListChangedEvent)
        KeSetEvent(gDeviceListChangedEvent, EVENT_INCREMENT, FALSE);
}

/**
 * @brief Adds every keyboard or mouse class device not read yet.
 */
static
VOID
ScanClassDevices(
    _In_ const GUID *InterfaceGuid,
    _In_ UCHAR DeviceType)
{
    UNICODE_STRING Name;
    PWSTR List;
    PWSTR Entry;
    BOOLEAN Known;

    if (!NT_SUCCESS(IoGetDeviceInterfaces(InterfaceGuid, NULL, 0, &List)))
        return;

    for (Entry = List; *Entry; Entry += wcslen(Entry) + 1)
    {
        RtlInitUnicodeString(&Name, Entry);

        AcquireDeviceInfoListMutex();
        Known = HidIsKnownDevice(&Name);
        ReleaseDeviceInfoListMutex();

        if (!Known)
            CreateInputDevice(DeviceType, &Name);
    }

    ExFreePool(List);
}

/**
 * @brief Stops reading the physical devices in a session that does not own the console. A
 *        cancelled read fails and the next scan drops its device, one never opened goes at once.
 */
static
VOID
CancelPhysicalInput(VOID)
{
    PINPUT_DEVICE_INFO DeviceInfo;
    IO_STATUS_BLOCK Iosb;

    AcquireDeviceInfoListMutex();
    for (DeviceInfo = gpInputDeviceInfo; DeviceInfo; DeviceInfo = DeviceInfo->pNextDeviceInfo)
    {
        if (!NT_SUCCESS(DeviceInfo->Status) || DeviceInfo->Remote)
            continue;

        if (DeviceInfo->Handle == NULL)
            DeviceInfo->Status = STATUS_DEVICE_NOT_CONNECTED;
        else
            (void)ZwCancelIoFile(DeviceInfo->Handle, &Iosb);
    }
    ReleaseDeviceInfoListMutex();
}

/**
 * @brief Drops devices whose reads failed, then picks up new keyboards, mice and HID collections.
 */
static
VOID
ScanHidDevices(
    VOID)
{
    PINPUT_DEVICE_INFO *Link;
    PINPUT_DEVICE_INFO DeviceInfo;
    PINPUT_DEVICE_INFO Dead = NULL;
    UNICODE_STRING Name;
    PWSTR List;
    PWSTR Entry;
    BOOLEAN Known;
    NTSTATUS Status;

    AcquireDeviceInfoListMutex();
    Link = &gpInputDeviceInfo;
    while ((DeviceInfo = *Link) != NULL)
    {
        if (NT_SUCCESS(DeviceInfo->Status))
        {
            Link = &DeviceInfo->pNextDeviceInfo;
            continue;
        }

        *Link = DeviceInfo->pNextDeviceInfo;
        DeviceInfo->pNextDeviceInfo = Dead;
        Dead = DeviceInfo;
    }
    ReleaseDeviceInfoListMutex();

    while (Dead)
    {
        DeviceInfo = Dead;
        Dead = DeviceInfo->pNextDeviceInfo;
        if (DeviceInfo->DeviceType == RIM_TYPEHID)
        {
            HidFreeDevice(DeviceInfo);
            continue;
        }

        if (DeviceInfo->Handle)
            CloseInputDevice(DeviceInfo);
        ExFreePoolWithTag(DeviceInfo, USERTAG_PNP);
        KeSetEvent(gDeviceListChangedEvent, EVENT_INCREMENT, FALSE);
    }

    /*
     * Only the console session reads the keyboards, mice and digitizers of the machine. A
     * disconnected session has no input, a remote one reads the mouse and keyboard channels
     * its connect handed in (UserGetRemoteInputChannel) instead.
     */
    if (!UserIsConsoleConnection())
    {
        CancelPhysicalInput();
        return;
    }

    ScanClassDevices(&KeyboardInterfaceGuid, RIM_TYPEKEYBOARD);
    ScanClassDevices(&MouseInterfaceGuid, RIM_TYPEMOUSE);

    Status = IoGetDeviceInterfaces(&HidInterfaceGuid, NULL, 0, &List);
    if (!NT_SUCCESS(Status))
        return;

    for (Entry = List; *Entry; Entry += wcslen(Entry) + 1)
    {
        RtlInitUnicodeString(&Name, Entry);

        AcquireDeviceInfoListMutex();
        Known = HidIsKnownDevice(&Name);
        ReleaseDeviceInfoListMutex();

        if (!Known)
            HidAddTouchDevice(&Name);
    }

    ExFreePool(List);
}

static
VOID
ProcessDeviceChanges(
    VOID)
{
    PINPUT_DEVICE_INFO DeviceInfo;
    NTSTATUS Status;
    DWORD PreviousNumberOfKeyboards = gNumberOfKeyboards;
    DWORD NumberOfKeyboards = 0;
    DWORD NumberOfMice = 0;
    DWORD MaxNumberOfButtons = 0;
    BOOL HasMouseWheel = FALSE;
#if (_WIN32_WINNT >= 0x0600)
    BOOL HasHorizontalMouseWheel = FALSE;
#endif
    DWORD MaxFunctionKeys = 0;

    AcquireDeviceInfoListMutex();
    for (DeviceInfo = gpInputDeviceInfo; DeviceInfo; DeviceInfo = DeviceInfo->pNextDeviceInfo)
    {
        if (!DeviceInfo->Handle && UserIsConsoleConnection())
        {
            Status = OpenInputDevice(DeviceInfo);
            if (NT_SUCCESS(Status))
            {
                if (DeviceInfo->DeviceType == RIM_TYPEKEYBOARD)
                {
                    TRACE("Keyboard connected!\n");
                }
                else if (DeviceInfo->DeviceType == RIM_TYPEMOUSE)
                {
                    TRACE("Mouse connected!\n");
                }
                StartReadInputDevice(DeviceInfo);
            }
        }

        if (DeviceInfo->DeviceType == RIM_TYPEKEYBOARD)
        {
            NumberOfKeyboards++;

            if (DeviceInfo->Keyboard.Attributes.KeyboardIdentifier.Type == 4 /* Enhanced 101- or 102-key keyboard */ ||
                DeviceInfo->Keyboard.Attributes.KeyboardIdentifier.Type == 7 /* Japanese keyboard */ ||
                DeviceInfo->Keyboard.Attributes.KeyboardIdentifier.Type == 8 /* Korean keyboard */)
            {
                DWORD FunctionKeys = DeviceInfo->Keyboard.Attributes.NumberOfFunctionKeys;
                /* Keep current keyboard description */
                gKeyboardInfo = DeviceInfo->Keyboard.Attributes;
                if (FunctionKeys > MaxFunctionKeys)
                    MaxFunctionKeys = FunctionKeys;
            }
        }
        else if (DeviceInfo->DeviceType == RIM_TYPEMOUSE)
        {
            DWORD MouseIdentifier = DeviceInfo->Mouse.Attributes.MouseIdentifier & ~HORIZONTAL_WHEEL_PRESENT;
            DWORD NumberOfButtons = DeviceInfo->Mouse.Attributes.NumberOfButtons;

            NumberOfMice++;
            if (NumberOfButtons > MaxNumberOfButtons)
                MaxNumberOfButtons = NumberOfButtons;
            HasMouseWheel |= MouseIdentifier == WHEELMOUSE_I8042_HARDWARE
                          || MouseIdentifier == WHEELMOUSE_SERIAL_HARDWARE
                          || MouseIdentifier == WHEELMOUSE_HID_HARDWARE;
#if (_WIN32_WINNT >= 0x0600)
            HasHorizontalMouseWheel |= DeviceInfo->Mouse.Attributes.MouseIdentifier & HORIZONTAL_WHEEL_PRESENT;
#endif
        }
    }
    ReleaseDeviceInfoListMutex();

    /* Update metrics */
    gpsi->aiSysMet[SM_MOUSEPRESENT] = NumberOfMice > 0 ? 1 : 0;
    gpsi->aiSysMet[SM_CMOUSEBUTTONS] = MaxNumberOfButtons;
    gpsi->aiSysMet[SM_MOUSEWHEELPRESENT] = HasMouseWheel ? 1 : 0;
#if (_WIN32_WINNT >= 0x0600)
    gpsi->aiSysMet[SM_MOUSEHORIZONTALWHEELPRESENT] = HasHorizontalMouseWheel ? 1 : 0;
#endif
    /* FIXME: show/hide cursor depending of mouse presence */
    TRACE("Mouse present %u, buttons %u, wheel %u\n",
          gpsi->aiSysMet[SM_MOUSEPRESENT],
          gpsi->aiSysMet[SM_CMOUSEBUTTONS],
          gpsi->aiSysMet[SM_MOUSEWHEELPRESENT]);

    if (PreviousNumberOfKeyboards == 0 && NumberOfKeyboards > 0)
    {
        UserEnterExclusive();
        // Register the Window hotkey.
        UserRegisterHotKey(PWND_BOTTOM, IDHK_WINKEY, MOD_WIN, 0);
        // Register the Window Snap hotkey.
        UserRegisterHotKey(PWND_BOTTOM, IDHK_SNAP_LEFT, MOD_WIN, VK_LEFT);
        UserRegisterHotKey(PWND_BOTTOM, IDHK_SNAP_RIGHT, MOD_WIN, VK_RIGHT);
        UserRegisterHotKey(PWND_BOTTOM, IDHK_SNAP_UP, MOD_WIN, VK_UP);
        UserRegisterHotKey(PWND_BOTTOM, IDHK_SNAP_DOWN, MOD_WIN, VK_DOWN);
        // Register the debug hotkeys.
        SetDebugHotKeys();
        UserLeave();
    }
    else if (PreviousNumberOfKeyboards > 0 && NumberOfKeyboards == 0)
    {
        UserEnterExclusive();
        // Unregister the Window hotkey.
        UserUnregisterHotKey(PWND_BOTTOM, IDHK_WINKEY);
        // Unregister the Window Snap hotkey.
        UserUnregisterHotKey(PWND_BOTTOM, IDHK_SNAP_LEFT);
        UserUnregisterHotKey(PWND_BOTTOM, IDHK_SNAP_RIGHT);
        UserUnregisterHotKey(PWND_BOTTOM, IDHK_SNAP_UP);
        UserUnregisterHotKey(PWND_BOTTOM, IDHK_SNAP_DOWN);
        // Unregister the debug hotkeys.
        UserUnregisterHotKey(PWND_BOTTOM, IDHK_F12);
        UserUnregisterHotKey(PWND_BOTTOM, IDHK_SHIFTF12);
        UserLeave();
    }
    gNumberOfKeyboards = NumberOfKeyboards;
    gKeyboardInfo.NumberOfFunctionKeys = MaxFunctionKeys;
    TRACE("Keyboard type %u, subtype %u and number of func keys %u\n",
          gKeyboardInfo.KeyboardIdentifier.Type,
          gKeyboardInfo.KeyboardIdentifier.Subtype,
          gKeyboardInfo.NumberOfFunctionKeys);
}

static
VOID
ProcessKeyboardUpdates(
    VOID)
{
    PINPUT_DEVICE_INFO DeviceInfo;
    KEYBOARD_TYPEMATIC_PARAMETERS GlobalTypematic, LocalTypematic;
    KEYBOARD_INDICATOR_PARAMETERS Indicators;
    IO_STATUS_BLOCK Iosb;
    DWORD Updates;

    Updates = InterlockedExchange(&gKeyboardFlags, 0);
    if (!Updates)
        return;

    Indicators = gIndicators;
    if (Updates & KBD_UPDATE_LEDS_INJECTED)
        Indicators.LedFlags |= KEYBOARD_LED_INJECTED;

    RtlZeroMemory(&LocalTypematic, sizeof(LocalTypematic));
    RtlZeroMemory(&GlobalTypematic, sizeof(GlobalTypematic));
    GlobalTypematic.Rate = gspv.dwKbdSpeed;
    GlobalTypematic.Delay = gspv.iKbdDelay;

    AcquireDeviceInfoListMutex();
    for (DeviceInfo = gpInputDeviceInfo; DeviceInfo; DeviceInfo = DeviceInfo->pNextDeviceInfo)
    {
        if (!DeviceInfo->Handle || DeviceInfo->DeviceType != RIM_TYPEKEYBOARD)
            continue;

        if (Updates & KBD_UPDATE_LEDS)
        {
            /* Update the lights on the hardware */
            ZwDeviceIoControlFile(DeviceInfo->Handle,
                                  NULL,
                                  NULL,
                                  NULL,
                                  &Iosb,
                                  IOCTL_KEYBOARD_SET_INDICATORS,
                                  &Indicators, sizeof(Indicators),
                                  NULL, 0);
        }

        if (Updates & KBD_UPDATE_TYPEMATIC)
        {
            /* Update typematic */
#define CLAMP(v, lo, hi) ((v) < (lo) ? (lo) : (v) > (hi) ? (hi) : (v))
            LocalTypematic.Rate = CLAMP(GlobalTypematic.Rate,
                                        DeviceInfo->Keyboard.Attributes.KeyRepeatMinimum.Rate,
                                        DeviceInfo->Keyboard.Attributes.KeyRepeatMaximum.Rate);
            LocalTypematic.Delay = CLAMP(GlobalTypematic.Delay,
                                         DeviceInfo->Keyboard.Attributes.KeyRepeatMinimum.Delay,
                                         DeviceInfo->Keyboard.Attributes.KeyRepeatMaximum.Delay);
            ZwDeviceIoControlFile(DeviceInfo->Handle,
                                  NULL,
                                  NULL,
                                  NULL,
                                  &Iosb,
                                  IOCTL_KEYBOARD_SET_TYPEMATIC,
                                  &LocalTypematic, sizeof(LocalTypematic),
                                  NULL, 0);
        }
    }
    ReleaseDeviceInfoListMutex();
}

/**
 * @brief
 * Tells csrss of a session other than 0 that the raw input thread is gone.
 * csrss created the event in the session's named objects and waits on it
 * when the session ends.
 */
static
VOID
UserSignalRitExited(VOID)
{
    WCHAR NameBuffer[96];
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES ObjectAttributes;
    HANDLE Event;
    NTSTATUS Status;

    Status = RtlStringCbPrintfW(NameBuffer,
                                sizeof(NameBuffer),
                                L"\\Sessions\\%lu\\BaseNamedObjects\\%ws",
                                PsGetCurrentProcessSessionId(),
                                USER_RIT_EXITED_EVENT_NAME);
    if (!NT_SUCCESS(Status))
        return;

    RtlInitUnicodeString(&Name, NameBuffer);
    InitializeObjectAttributes(&ObjectAttributes,
                               &Name,
                               OBJ_OPENIF | OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL,
                               NULL);
    Status = ZwCreateEvent(&Event, EVENT_ALL_ACCESS, &ObjectAttributes, SynchronizationEvent, FALSE);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("win32k: %wZ could not be opened, 0x%08lx\n", &Name, Status);
        return;
    }

    ZwSetEvent(Event, NULL);
    ZwClose(Event);
}

/*
 * RawInputThreadMain
 *
 * Reads data from input devices and supports win32 timers
 */
VOID NTAPI
RawInputThreadMain(VOID)
{
    PINPUT_DEVICE_INFO DeviceInfo;
    NTSTATUS Status;
    //LARGE_INTEGER WaitTimeout;
    PVOID WaitObjects[8], pSignaledObject = NULL;
    ULONG WaitCount;
    LARGE_INTEGER DueTime;
    KWAIT_BLOCK WaitBlockArray[RTL_NUMBER_OF(WaitObjects)];
    PVOID ShutdownEvent;
    PKEVENT RitExitEvent;
    HWINSTA hWinSta;
    ULONG i;

    gDeviceListChangedEvent = ExAllocatePoolWithTag(NonPagedPool, sizeof(*gDeviceListChangedEvent), USERTAG_PNP);
    ASSERT(gDeviceListChangedEvent);
    KeInitializeEvent(gDeviceListChangedEvent, SynchronizationEvent, FALSE);

    gKeyboardUpdatesEvent = ExAllocatePoolWithTag(NonPagedPool, sizeof(*gKeyboardUpdatesEvent), USERTAG_PNP);
    ASSERT(gKeyboardUpdatesEvent);
    KeInitializeEvent(gKeyboardUpdatesEvent, SynchronizationEvent, FALSE);

    /* Waited on from here, so it has to live in nonpaged pool rather than in this image */
    RitExitEvent = ExAllocatePoolWithTag(NonPagedPool, sizeof(*RitExitEvent), USERTAG_PNP);
    if (RitExitEvent)
        KeInitializeEvent(RitExitEvent, NotificationEvent, FALSE);
    UserEnterExclusive();
    gRitExitEvent = RitExitEvent;
    UserLeave();

    //WaitTimeout.QuadPart = (LONGLONG)(-10000000);

    ptiRawInput = GetW32ThreadInfo();
    ptiRawInput->TIF_flags |= TIF_SYSTEMTHREAD;
    ptiRawInput->pClientInfo->dwTIFlags = ptiRawInput->TIF_flags;

    TRACE("Raw Input Thread %p\n", ptiRawInput);

    KeSetPriorityThread(&PsGetCurrentThread()->Tcb,
                        LOW_REALTIME_PRIORITY + 3);

    Status = ObOpenObjectByPointer(InputWindowStation,
                                   0,
                                   NULL,
                                   MAXIMUM_ALLOWED,
                                   ExWindowStationObjectType,
                                   UserMode,
                                   (PHANDLE)&hWinSta);
    if (NT_SUCCESS(Status))
    {
        UserSetProcessWindowStation(hWinSta);
    }
    else
    {
        ASSERT(FALSE);
        /* Failed to open the interactive winsta! What now? */
    }

    gpDeviceInfoListMutex = ExAllocatePoolWithTag(NonPagedPool, sizeof(*gpDeviceInfoListMutex), USERTAG_SYSTEM);
    ASSERT(gpDeviceInfoListMutex);
    Status = ExInitializeResourceLite(gpDeviceInfoListMutex);
    ASSERT(NT_SUCCESS(Status));


    UserEnterExclusive();
    StartTheTimers();
    UserLeave();

    if (!UserInitTouchpadSupport())
        ERR("Touchpad timer not allocated, touchpads stay in mouse mode\n");
    if (!UserInitInteractiveCtrlSupport())
        ERR("Interactive control timer not allocated, press and hold is off\n");

    /* Pick up the keyboards and mice already present, the timer catches later ones */
    ScanHidDevices();
    InterlockedExchange(&gRemoteInputChanged, 0);
    SyncRemoteInputDevices();

    gHidScanTimer = ExAllocatePoolWithTag(NonPagedPool, sizeof(*gHidScanTimer), USERTAG_PNP);
    ASSERT(gHidScanTimer);
    KeInitializeTimerEx(gHidScanTimer, SynchronizationTimer);
    DueTime.QuadPart = -10000LL * HID_SCAN_PERIOD_MS;
    KeSetTimerEx(gHidScanTimer, DueTime, HID_SCAN_PERIOD_MS, NULL);

    PoRequestShutdownEvent(&ShutdownEvent);
    for (;;)
    {
        /* Reset WaitHandles array */
        WaitObjects[0] = ShutdownEvent;
        WaitObjects[1] = MasterTimer;
        WaitObjects[2] = gDeviceListChangedEvent;
        WaitObjects[3] = gKeyboardUpdatesEvent;
        WaitObjects[4] = gHidScanTimer;
        WaitCount = 5;
        if (RitExitEvent)
            WaitObjects[WaitCount++] = RitExitEvent;
        if (gTouchpadTimer)
            WaitObjects[WaitCount++] = gTouchpadTimer;
        if (gInteractiveCtrlTimer)
            WaitObjects[WaitCount++] = gInteractiveCtrlTimer;

        Status = KeWaitForMultipleObjects(WaitCount,
                                          WaitObjects,
                                          WaitAny,
                                          UserRequest,
                                          KernelMode,
                                          TRUE,
                                          NULL,//&WaitTimeout,
                                          WaitBlockArray);

        if ((Status >= STATUS_WAIT_0) &&
            (Status < (STATUS_WAIT_0 + WaitCount)))
        {
            /* Some device has finished reading */
            pSignaledObject = WaitObjects[Status - STATUS_WAIT_0];

            if (pSignaledObject == gDeviceListChangedEvent)
            {
                if (InterlockedExchange(&gRemoteInputChanged, 0))
                    SyncRemoteInputDevices();
                ProcessDeviceChanges();
            }
            else if (pSignaledObject == gKeyboardUpdatesEvent)
            {
                ProcessKeyboardUpdates();
            }
            else if (pSignaledObject == MasterTimer)
            {
                ProcessTimers();
            }
            else if (pSignaledObject == gHidScanTimer)
            {
                ScanHidDevices();
            }
            else if (pSignaledObject == gTouchpadTimer)
            {
                UserEnterExclusive();
                UserTouchpadTimer();
                UserLeave();
            }
            else if (pSignaledObject == gInteractiveCtrlTimer)
            {
                UserEnterExclusive();
                UserInteractiveCtrlTimer();
                UserLeave();
            }
            else if ((pSignaledObject == ShutdownEvent) || (pSignaledObject == RitExitEvent))
            {
                break;
            }
            else ASSERT(FALSE);
        }
    }

    AcquireDeviceInfoListMutex();
    while (gpInputDeviceInfo)
    {
        DeviceInfo = gpInputDeviceInfo;
        gpInputDeviceInfo = DeviceInfo->pNextDeviceInfo;
        CloseInputDevice(DeviceInfo);
        ExFreePoolWithTag(DeviceInfo, USERTAG_PNP);
    }
    gpInputDeviceInfo = NULL;
    ReleaseDeviceInfoListMutex();

    for (i = 0; i < RTL_NUMBER_OF(gRemoteInputSource); i++)
    {
        if (gRemoteInputSource[i])
        {
            ObDereferenceObject(gRemoteInputSource[i]);
            gRemoteInputSource[i] = NULL;
        }
    }

    ExDeleteResourceLite(gpDeviceInfoListMutex);
    ExFreePoolWithTag(gpDeviceInfoListMutex, USERTAG_SYSTEM);
    ExFreePoolWithTag(gDeviceListChangedEvent, USERTAG_PNP);
    ExFreePoolWithTag(gKeyboardUpdatesEvent, USERTAG_PNP);

    KeCancelTimer(gHidScanTimer);
    ExFreePoolWithTag(gHidScanTimer, USERTAG_PNP);

    UserEnterExclusive();
    gRitExitEvent = NULL;
    gbRitExited = TRUE;
    UserLeave();
    if (RitExitEvent)
        ExFreePoolWithTag(RitExitEvent, USERTAG_PNP);

    if (PsGetCurrentProcessSessionId() != 0)
        UserSignalRitExited();

    ERR("Raw Input Thread Exit!\n");
}

/**
 * @brief Asks the raw input thread to leave its loop and clean up, for a session that ends.
 *
 * @return STATUS_UNSUCCESSFUL when the session has no raw input thread.
 */
_Requires_exclusive_lock_held_(UserLock)
NTSTATUS
NTAPI
UserWakeRITForShutdown(VOID)
{
    if ((ptiRawInput == NULL) || (gRitExitEvent == NULL))
        return STATUS_UNSUCCESSFUL;

    DPRINT1("win32k: session %lu stops its raw input thread\n", PsGetCurrentProcessSessionId());
    KeSetEvent(gRitExitEvent, IO_NO_INCREMENT, FALSE);
    return STATUS_SUCCESS;
}

/**
 * @brief Frees what the raw input thread left when the session goes away. A thread that died
 *        with csrss never ran its own cleanup.
 */
VOID
NTAPI
UserCleanupInput(VOID)
{
    PINPUT_DEVICE_INFO DeviceInfo;

    if (MasterTimer)
    {
        KeCancelTimer(MasterTimer);
        ExFreePoolWithTag(MasterTimer, USERTAG_SYSTEM);
        MasterTimer = NULL;
    }

    if ((ptiRawInput == NULL) || gbRitExited)
        return;

    while (gpInputDeviceInfo)
    {
        DeviceInfo = gpInputDeviceInfo;
        gpInputDeviceInfo = DeviceInfo->pNextDeviceInfo;
        if (DeviceInfo->Handle)
            ObCloseHandle(DeviceInfo->Handle, KernelMode);
        ExFreePoolWithTag(DeviceInfo, USERTAG_PNP);
    }

    if (gpDeviceInfoListMutex)
    {
        ExDeleteResourceLite(gpDeviceInfoListMutex);
        ExFreePoolWithTag(gpDeviceInfoListMutex, USERTAG_SYSTEM);
        gpDeviceInfoListMutex = NULL;
    }

    if (gHidScanTimer)
    {
        KeCancelTimer(gHidScanTimer);
        ExFreePoolWithTag(gHidScanTimer, USERTAG_PNP);
        gHidScanTimer = NULL;
    }

    if (gDeviceListChangedEvent)
    {
        ExFreePoolWithTag(gDeviceListChangedEvent, USERTAG_PNP);
        gDeviceListChangedEvent = NULL;
    }

    if (gKeyboardUpdatesEvent)
    {
        ExFreePoolWithTag(gKeyboardUpdatesEvent, USERTAG_PNP);
        gKeyboardUpdatesEvent = NULL;
    }

    if (gRitExitEvent)
    {
        ExFreePoolWithTag(gRitExitEvent, USERTAG_PNP);
        gRitExitEvent = NULL;
    }
}

/*
 * InitInputImpl
 *
 * Inits input implementation
 */
CODE_SEG("INIT")
NTSTATUS
NTAPI
InitInputImpl(VOID)
{
    MasterTimer = ExAllocatePoolWithTag(NonPagedPool, sizeof(KTIMER), USERTAG_SYSTEM);
    if (!MasterTimer)
    {
        ERR("Failed to allocate memory\n");
        ASSERT(FALSE);
        return STATUS_UNSUCCESSFUL;
    }
    KeInitializeTimerEx(MasterTimer, SynchronizationTimer);

    return STATUS_SUCCESS;
}

BOOL FASTCALL
IntBlockInput(PTHREADINFO pti, BOOL BlockIt)
{
    PTHREADINFO OldBlock;
    ASSERT(pti);

    if(!pti->rpdesk || ((pti->TIF_flags & TIF_INCLEANUP) && BlockIt))
    {
        /*
         * Fail blocking if exiting the thread
         */

        return FALSE;
    }

    /*
     * FIXME: Check access rights of the window station
     *        e.g. services running in the service window station cannot block input
     */
    if(!ThreadHasInputAccess(pti) ||
       !IntIsActiveDesktop(pti->rpdesk))
    {
        EngSetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }

    ASSERT(pti->rpdesk);
    OldBlock = pti->rpdesk->BlockInputThread;
    if(OldBlock)
    {
        if(OldBlock != pti)
        {
            EngSetLastError(ERROR_ACCESS_DENIED);
            return FALSE;
        }
        pti->rpdesk->BlockInputThread = (BlockIt ? pti : NULL);
        return OldBlock == NULL;
    }

    pti->rpdesk->BlockInputThread = (BlockIt ? pti : NULL);
    return OldBlock == NULL;
}

BOOL
APIENTRY
NtUserBlockInput(
    BOOL BlockIt)
{
    BOOL ret;

    TRACE("Enter NtUserBlockInput\n");
    UserEnterExclusive();

    ret = IntBlockInput(PsGetCurrentThreadWin32Thread(), BlockIt);

    UserLeave();
    TRACE("Leave NtUserBlockInput, ret=%i\n", ret);

    return ret;
}

BOOL
FASTCALL
IsRemoveAttachThread(PTHREADINFO pti)
{
    NTSTATUS Status;
    PATTACHINFO pai;
    BOOL Ret = TRUE;
    PTHREADINFO ptiFrom = NULL, ptiTo = NULL;

    do
    {
       if (!gpai) return TRUE;

       pai = gpai; // Bottom of the list.

       do
       {
          if (pai->pti2 == pti)
          {
             ptiFrom = pai->pti1;
             ptiTo = pti;
             break;
          }
          if (pai->pti1 == pti)
          {
             ptiFrom = pti;
             ptiTo = pai->pti2;
             break;
          }
          pai = pai->paiNext;

       } while (pai);

       if (!pai && !ptiFrom && !ptiTo) break;

       Status = UserAttachThreadInput(ptiFrom, ptiTo, FALSE);
       if (!NT_SUCCESS(Status)) Ret = FALSE;

    } while (Ret);

    return Ret;
}

NTSTATUS FASTCALL
UserAttachThreadInput(PTHREADINFO ptiFrom, PTHREADINFO ptiTo, BOOL fAttach)
{
    MSG msg;
    PATTACHINFO pai;
    PCURICON_OBJECT CurIcon;

    /* Can not be the same thread. */
    if (ptiFrom == ptiTo) return STATUS_INVALID_PARAMETER;

    /* Do not attach to system threads or between different desktops. */
    if (ptiFrom->TIF_flags & TIF_DONTATTACHQUEUE ||
        ptiTo->TIF_flags & TIF_DONTATTACHQUEUE ||
        ptiFrom->rpdesk != ptiTo->rpdesk)
        return STATUS_ACCESS_DENIED;

    /* MSDN Note:
       Keyboard and mouse events received by both threads are processed by the thread specified by the idAttachTo.
     */

    /* If Attach set, allocate and link. */
    if (fAttach)
    {
        pai = ExAllocatePoolWithTag(PagedPool, sizeof(ATTACHINFO), USERTAG_ATTACHINFO);
        if (!pai) return STATUS_NO_MEMORY;

        pai->paiNext = gpai;
        pai->pti1 = ptiFrom;
        pai->pti2 = ptiTo;
        gpai = pai;
        paiCount++;
        ERR("Attach Allocated! ptiFrom 0x%p  ptiTo 0x%p paiCount %d\n",ptiFrom,ptiTo,paiCount);

        if (ptiTo->MessageQueue != ptiFrom->MessageQueue)
        {

           ptiTo->MessageQueue->iCursorLevel -= ptiFrom->iCursorLevel;

           if (ptiFrom->MessageQueue == gpqForeground)
           {
              ERR("ptiFrom is Foreground\n");
              ptiTo->MessageQueue->spwndActive  = ptiFrom->MessageQueue->spwndActive;
              ptiTo->MessageQueue->spwndFocus   = ptiFrom->MessageQueue->spwndFocus;
              ptiTo->MessageQueue->spwndCapture = ptiFrom->MessageQueue->spwndCapture;
              ptiTo->MessageQueue->QF_flags    ^= ((ptiTo->MessageQueue->QF_flags ^ ptiFrom->MessageQueue->QF_flags) & QF_CAPTURELOCKED);
              RtlCopyMemory(&ptiTo->MessageQueue->CaretInfo,
                            &ptiFrom->MessageQueue->CaretInfo,
                            sizeof(ptiTo->MessageQueue->CaretInfo));
              IntSetFocusMessageQueue(NULL);
              IntSetFocusMessageQueue(ptiTo->MessageQueue);
              gptiForeground = ptiTo;
           }
           else
           {
              ERR("ptiFrom NOT Foreground\n");
              if ( ptiTo->MessageQueue->spwndActive == 0 )
                  ptiTo->MessageQueue->spwndActive = ptiFrom->MessageQueue->spwndActive;
              if ( ptiTo->MessageQueue->spwndFocus == 0 )
                  ptiTo->MessageQueue->spwndFocus  = ptiFrom->MessageQueue->spwndFocus;
           }

           CurIcon = ptiFrom->MessageQueue->CursorObject;

           MsqDestroyMessageQueue(ptiFrom);

           if (CurIcon)
           {
              // Could be global. Keep it above the water line!
              UserReferenceObject(CurIcon);
           }

           if (CurIcon && UserObjectInDestroy(UserHMGetHandle(CurIcon)))
           {
              UserDereferenceObject(CurIcon);
              CurIcon = NULL;
           }

           ptiFrom->MessageQueue = ptiTo->MessageQueue;

           // Pass cursor From if To is null. Pass test_SetCursor parent_id == current pti ID.
           if (CurIcon && ptiTo->MessageQueue->CursorObject == NULL)
           {
              ERR("ptiTo receiving ptiFrom Cursor\n");
              ptiTo->MessageQueue->CursorObject = CurIcon;
           }

           ptiFrom->MessageQueue->cThreads++;
           ERR("ptiTo S Share count %u\n", ptiFrom->MessageQueue->cThreads);

           IntReferenceMessageQueue(ptiTo->MessageQueue);
        }
        else
        {
           ERR("Attach Threads are already associated!\n");
        }
    }
    else /* If clear, unlink and free it. */
    {
        BOOL Hit = FALSE;
        PATTACHINFO *ppai;

        if (!gpai) return STATUS_INVALID_PARAMETER;

        /* Search list and free if found or return false. */
        ppai = &gpai;
        while (*ppai != NULL)
        {
           if ( (*ppai)->pti2 == ptiTo && (*ppai)->pti1 == ptiFrom )
           {
              pai = *ppai;
              /* Remove it from the list */
              *ppai = (*ppai)->paiNext;
              ExFreePoolWithTag(pai, USERTAG_ATTACHINFO);
              paiCount--;
              Hit = TRUE;
              break;
           }
           ppai = &((*ppai)->paiNext);
        }

        if (!Hit) return STATUS_INVALID_PARAMETER;

        ERR("Attach Free! ptiFrom 0x%p  ptiTo 0x%p paiCount %d\n",ptiFrom,ptiTo,paiCount);

        if (ptiTo->MessageQueue == ptiFrom->MessageQueue)
        {
           PWND spwndActive = ptiTo->MessageQueue->spwndActive;
           PWND spwndFocus  = ptiTo->MessageQueue->spwndFocus;

           if (gptiForeground == ptiFrom)
           {
              ERR("ptiTo is now pti FG.\n");
              // MessageQueue foreground is set so switch threads.
              gptiForeground = ptiTo;
           }
           ptiTo->MessageQueue->cThreads--;
           ERR("ptiTo E Share count %u\n", ptiTo->MessageQueue->cThreads);
           ASSERT(ptiTo->MessageQueue->cThreads >= 1);

           IntDereferenceMessageQueue(ptiTo->MessageQueue);

           ptiFrom->MessageQueue = MsqCreateMessageQueue(ptiFrom);

           if (spwndActive)
           {
              if (spwndActive->head.pti == ptiFrom)
              {
                 ptiFrom->MessageQueue->spwndActive = spwndActive;
                 ptiTo->MessageQueue->spwndActive = 0;
              }
           }
           if (spwndFocus)
           {
              if (spwndFocus->head.pti == ptiFrom)
              {
                 ptiFrom->MessageQueue->spwndFocus = spwndFocus;
                 ptiTo->MessageQueue->spwndFocus = 0;
              }
           }
           ptiTo->MessageQueue->iCursorLevel -= ptiFrom->iCursorLevel;
        }
        else
        {
           ERR("Detaching Threads are not associated!\n");
        }
    }
    /* Note that key state, which can be ascertained by calls to the GetKeyState
       or GetKeyboardState function, is reset after a call to AttachThreadInput.
       ATM which one?
     */
    RtlCopyMemory(ptiTo->MessageQueue->afKeyState, gafAsyncKeyState, sizeof(gafAsyncKeyState));

    ptiTo->MessageQueue->msgDblClk.message = 0;

    /* Generate mouse move message */
    msg.message = WM_MOUSEMOVE;
    msg.wParam = UserGetMouseButtonsState();
    msg.lParam = MAKELPARAM(gpsi->ptCursor.x, gpsi->ptCursor.y);
    msg.pt = gpsi->ptCursor;
    co_MsqInsertMouseMessage(&msg, 0, 0, TRUE);

    return STATUS_SUCCESS;
}

BOOL
APIENTRY
NtUserAttachThreadInput(
    IN DWORD idAttach,
    IN DWORD idAttachTo,
    IN BOOL fAttach)
{
  NTSTATUS Status;
  PTHREADINFO pti, ptiTo;
  BOOL Ret = FALSE;

  UserEnterExclusive();
  TRACE("Enter NtUserAttachThreadInput %s\n",(fAttach ? "TRUE" : "FALSE" ));

  pti = IntTID2PTI(UlongToHandle(idAttach));
  ptiTo = IntTID2PTI(UlongToHandle(idAttachTo));

  if ( !pti || !ptiTo )
  {
     TRACE("AttachThreadInput pti or ptiTo NULL.\n");
     EngSetLastError(ERROR_INVALID_PARAMETER);
     goto Exit;
  }

  Status = UserAttachThreadInput( pti, ptiTo, fAttach);
  if (!NT_SUCCESS(Status))
  {
     TRACE("AttachThreadInput Error Status 0x%x. \n",Status);
     EngSetLastError(RtlNtStatusToDosError(Status));
  }
  else Ret = TRUE;

Exit:
  TRACE("Leave NtUserAttachThreadInput, ret=%d\n",Ret);
  UserLeave();
  return Ret;
}

/*
 * NtUserSendInput
 *
 * Generates input events from software
 */
UINT
APIENTRY
NtUserSendInput(
    UINT nInputs,
    LPINPUT pInput,
    INT cbSize)
{
    PTHREADINFO pti;
    UINT uRet = 0;

    TRACE("Enter NtUserSendInput\n");
    UserEnterExclusive();

    pti = PsGetCurrentThreadWin32Thread();
    ASSERT(pti);

    if (!pti->rpdesk)
    {
        goto cleanup;
    }

    if (!nInputs || !pInput || cbSize != sizeof(INPUT))
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto cleanup;
    }

    /*
     * FIXME: Check access rights of the window station
     *        e.g. services running in the service window station cannot block input
     */
    if (!ThreadHasInputAccess(pti) ||
        !IntIsActiveDesktop(pti->rpdesk))
    {
        EngSetLastError(ERROR_ACCESS_DENIED);
        goto cleanup;
    }

    while (nInputs--)
    {
        INPUT SafeInput;
        NTSTATUS Status;

        Status = MmCopyFromCaller(&SafeInput, pInput++, sizeof(INPUT));
        if (!NT_SUCCESS(Status))
        {
            SetLastNtError(Status);
            goto cleanup;
        }

        switch (SafeInput.type)
        {
            case INPUT_MOUSE:
                if (UserSendMouseInput(&SafeInput.mi, TRUE))
                    uRet++;
                break;
            case INPUT_KEYBOARD:
                if (UserSendKeyboardInput(&SafeInput.ki, TRUE))
                    uRet++;
                break;
            case INPUT_HARDWARE:
                FIXME("INPUT_HARDWARE not supported!\n");
                break;
            default:
                ERR("SendInput(): Invalid input type: 0x%x\n", SafeInput.type);
                break;
        }
    }

cleanup:
    TRACE("Leave NtUserSendInput, ret=%u\n", uRet);
    UserLeave();
    return uRet;
}

/* Input message sources, IMDT_ and IMO_ values */
#define INPUT_DEVICE_UNAVAILABLE    0x00
#define INPUT_DEVICE_KEYBOARD       0x01
#define INPUT_DEVICE_MOUSE          0x02
#define INPUT_ORIGIN_UNAVAILABLE    0x00
#define INPUT_ORIGIN_HARDWARE       0x01

/**
 * @brief
 * Remembers where the message the thread just took came from.
 *
 * @param[in] pMsg
 * The input message taken from the hardware queue, NULL for any other message.
 */
VOID
FASTCALL
IntSetInputMessageSource(
    _In_ PTHREADINFO pti,
    _In_opt_ CONST MSG *pMsg)
{
    ULONG Device = INPUT_DEVICE_UNAVAILABLE;

    if (pMsg)
    {
        if (pMsg->message >= WM_KEYFIRST && pMsg->message <= WM_KEYLAST)
            Device = INPUT_DEVICE_KEYBOARD;
        else if ((pMsg->message >= WM_MOUSEFIRST && pMsg->message <= WM_MOUSELAST) ||
                 (pMsg->message >= WM_NCMOUSEMOVE && pMsg->message <= WM_NCXBUTTONDBLCLK))
            Device = INPUT_DEVICE_MOUSE;
    }

    pti->InputSourceDevice = Device;
    pti->InputSourceOrigin = (Device != INPUT_DEVICE_UNAVAILABLE) ? INPUT_ORIGIN_HARDWARE : INPUT_ORIGIN_UNAVAILABLE;

    if (pMsg)
    {
        pti->LatestInputMessage = *pMsg;
        pti->LatestInputDevice = pti->InputSourceDevice;
        pti->LatestInputOrigin = pti->InputSourceOrigin;
    }
}

/**
 * @brief
 * Tells where the input message the thread is processing came from.
 */
BOOL
APIENTRY
NtUserGetCurrentInputMessageSource(
    _Out_ struct tagINPUT_MESSAGE_SOURCE *pSource)
{
    PTHREADINFO pti;
    ULONG Source[2];
    BOOL Ret = FALSE;

    if (!pSource)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    UserEnterShared();
    pti = PsGetCurrentThreadWin32Thread();
    Source[0] = pti->InputSourceDevice;
    Source[1] = pti->InputSourceOrigin;
    UserLeave();

    _SEH2_TRY
    {
        ProbeForWrite(pSource, sizeof(Source), sizeof(ULONG));
        RtlCopyMemory(pSource, Source, sizeof(Source));
        Ret = TRUE;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
    }
    _SEH2_END;

    return Ret;
}

/* EOF */
