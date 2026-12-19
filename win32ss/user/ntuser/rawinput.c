/*
 * PROJECT:     ReactOS Win32k subsystem
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Functions related to Raw Input handling
 * COPYRIGHT:   Copyright 2026 Hervé Poussineau
 */

#include <win32k.h>
#define NDEBUG
#include <debug.h>

#ifndef HID_USAGE_PAGE_GENERIC
#define HID_USAGE_PAGE_GENERIC      0x01
#endif

#ifndef HID_USAGE_GENERIC_MOUSE
#define HID_USAGE_GENERIC_MOUSE     0x02
#endif

#ifndef HID_USAGE_GENERIC_KEYBOARD
#define HID_USAGE_GENERIC_KEYBOARD  0x06
#endif

typedef struct _USER_RAWINPUT
{
    LIST_ENTRY ListEntry;
    RAWINPUT RawInput;
} USER_RAWINPUT, *PUSER_RAWINPUT;

C_ASSERT(FIELD_OFFSET(RAWINPUT, data) == sizeof(RAWINPUTHEADER));
C_ASSERT(sizeof(RAWINPUTHEADER) + sizeof(RAWMOUSE) <= sizeof(RAWINPUT));
C_ASSERT(sizeof(RAWINPUTHEADER) + sizeof(RAWKEYBOARD) <= sizeof(RAWINPUT));

#define MAX_RAWINPUT_PER_QUEUE 256

static PPAGED_LOOKASIDE_LIST gpRawInputLookasideList;
static LIST_ENTRY RawInputProcesses;

DWORD
APIENTRY
NtUserGetRawInputDeviceInfo(
    _In_opt_ HANDLE hDevice,
    _In_ UINT uiCommand,
    _Inout_opt_ LPVOID pData,
    _Inout_ PUINT pcbSize)
{
    PINPUT_DEVICE_INFO DeviceInfo;
    UINT cbSize, cbRequiredSize;
    UINT Ret = (UINT)-1;

    _SEH2_TRY
    {
        ProbeForRead(pcbSize, sizeof(*pcbSize), sizeof(DWORD));
        cbSize = *pcbSize;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
        _SEH2_YIELD(return Ret);
    }
    _SEH2_END;

    AcquireDeviceInfoListMutex();
    for (DeviceInfo = gpInputDeviceInfo; DeviceInfo && DeviceInfo != hDevice; DeviceInfo = DeviceInfo->pNextDeviceInfo)
        ;
    if (!DeviceInfo)
    {
        ReleaseDeviceInfoListMutex();
        EngSetLastError(ERROR_INVALID_HANDLE);
        return Ret;
    }

    UserEnterShared();

    switch (uiCommand)
    {
        case RIDI_PREPARSEDDATA:
            if (DeviceInfo->DeviceType == RIM_TYPEHID)
                cbRequiredSize = DeviceInfo->Hid.CollectionInformation.DescriptorSize;
            else
                cbRequiredSize = 0;
            break;
        case RIDI_DEVICENAME:
            cbRequiredSize = DeviceInfo->DeviceName.Length / sizeof(WCHAR) + sizeof(ANSI_NULL);
            break;
        case RIDI_DEVICEINFO:
            cbRequiredSize = sizeof(RID_DEVICE_INFO);
            break;
        default:
            EngSetLastError(ERROR_INVALID_PARAMETER);
            goto cleanup;
    }

    _SEH2_TRY
    {
        if (!pData)
        {
            ProbeForWrite(pcbSize, sizeof(*pcbSize), sizeof(DWORD));
            *pcbSize = cbRequiredSize;
            Ret = 0;
            _SEH2_LEAVE;
        }

        if (cbSize < cbRequiredSize)
        {
            ProbeForWrite(pcbSize, sizeof(*pcbSize), sizeof(DWORD));
            *pcbSize = cbRequiredSize;
            EngSetLastError(ERROR_INSUFFICIENT_BUFFER);
            _SEH2_LEAVE;
        }

        ProbeForWrite(pData, cbRequiredSize, sizeof(DWORD));
        switch (uiCommand)
        {
            case RIDI_PREPARSEDDATA:
                if (DeviceInfo->DeviceType == RIM_TYPEHID)
                    RtlCopyMemory(pData, DeviceInfo->Hid.PreparsedData, cbRequiredSize);
                break;
            case RIDI_DEVICENAME:
                // As cbSize/cbRequiredSize are in chars, we didn't probe a big enough buffer
                // Do it again
                ProbeForWrite(pData, DeviceInfo->DeviceName.Length + sizeof(UNICODE_NULL), sizeof(DWORD));
                RtlCopyMemory(pData, DeviceInfo->DeviceName.Buffer, DeviceInfo->DeviceName.Length);
                ((WCHAR*)pData)[cbRequiredSize - 1] = UNICODE_NULL;
                break;
            case RIDI_DEVICEINFO:
            {
                PRID_DEVICE_INFO prdi = pData;
                ProbeForRead(&prdi->cbSize, sizeof(prdi->cbSize), sizeof(DWORD));
                if (prdi->cbSize != cbRequiredSize)
                {
                    EngSetLastError(ERROR_INVALID_PARAMETER);
                    _SEH2_YIELD(break);
                }

                ProbeForWrite(prdi, sizeof(*prdi), sizeof(DWORD));
                RtlZeroMemory(prdi, sizeof(*prdi));
                prdi->cbSize = sizeof(*prdi);
                prdi->dwType = DeviceInfo->DeviceType;

                switch (DeviceInfo->DeviceType)
                {
                    case RIM_TYPEMOUSE:
                        prdi->mouse.dwId = DeviceInfo->Mouse.Attributes.MouseIdentifier & ~HORIZONTAL_WHEEL_PRESENT;
                        prdi->mouse.dwNumberOfButtons = DeviceInfo->Mouse.Attributes.NumberOfButtons;
                        prdi->mouse.dwSampleRate = DeviceInfo->Mouse.Attributes.SampleRate;
                        prdi->mouse.fHasHorizontalWheel = !!(DeviceInfo->Mouse.Attributes.MouseIdentifier & HORIZONTAL_WHEEL_PRESENT);
                        break;

                    case RIM_TYPEKEYBOARD:
                        prdi->keyboard.dwType = DeviceInfo->Keyboard.Attributes.KeyboardIdentifier.Type;
                        prdi->keyboard.dwSubType = DeviceInfo->Keyboard.Attributes.KeyboardIdentifier.Subtype;
                        prdi->keyboard.dwKeyboardMode = DeviceInfo->Keyboard.Attributes.KeyboardMode;
                        prdi->keyboard.dwNumberOfFunctionKeys = DeviceInfo->Keyboard.Attributes.NumberOfFunctionKeys;
                        prdi->keyboard.dwNumberOfIndicators = DeviceInfo->Keyboard.Attributes.NumberOfIndicators;
                        prdi->keyboard.dwNumberOfKeysTotal = DeviceInfo->Keyboard.Attributes.NumberOfKeysTotal;
                        break;

                    case RIM_TYPEHID:
                        prdi->hid.dwVendorId = DeviceInfo->Hid.CollectionInformation.VendorID;
                        prdi->hid.dwProductId = DeviceInfo->Hid.CollectionInformation.ProductID;
                        prdi->hid.dwVersionNumber = DeviceInfo->Hid.CollectionInformation.VersionNumber;
                        prdi->hid.usUsagePage = DeviceInfo->Hid.Caps.UsagePage;
                        prdi->hid.usUsage = DeviceInfo->Hid.Caps.Usage;
                        break;

                    default:
                        break;
                }
                break;
            }
            default:
                ASSERT(FALSE);
                break;
        }
        Ret = cbRequiredSize;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
    }
    _SEH2_END;

cleanup:
    UserLeave();
    ReleaseDeviceInfoListMutex();
    return Ret;
}


static
VOID
RawInputWarnUnimplementedFlags(
    _In_ PCRAWINPUTDEVICE Device)
{
    BOOL IsMouse = (Device->usUsagePage == HID_USAGE_PAGE_GENERIC &&
                    Device->usUsage == HID_USAGE_GENERIC_MOUSE);
    BOOL IsKeyboard = (Device->usUsagePage == HID_USAGE_PAGE_GENERIC &&
                       Device->usUsage == HID_USAGE_GENERIC_KEYBOARD);
    DWORD PageFlags = Device->dwFlags & (RIDEV_PAGEONLY | RIDEV_EXCLUDE);

    if ((PageFlags == RIDEV_NOLEGACY) && (IsMouse || IsKeyboard))
    {
        DPRINT1("RIDEV_NOLEGACY for raw %s is accepted but not implemented yet.\n",
                IsMouse ? "mouse" : "keyboard");
    }
    else
    {
        if (Device->dwFlags & RIDEV_PAGEONLY)
            DPRINT1("RIDEV_PAGEONLY is accepted but not implemented yet.\n");

        if (Device->dwFlags & RIDEV_EXCLUDE)
            DPRINT1("RIDEV_EXCLUDE is accepted but not implemented yet.\n");
    }

    if (IsMouse && (Device->dwFlags & RIDEV_CAPTUREMOUSE))
        DPRINT1("RIDEV_CAPTUREMOUSE for raw mouse is accepted but not implemented yet.\n");

    if (IsKeyboard && (Device->dwFlags & RIDEV_NOHOTKEYS))
        DPRINT1("RIDEV_NOHOTKEYS for raw keyboard is accepted but not implemented yet.\n");

    if (IsKeyboard && (Device->dwFlags & RIDEV_APPKEYS))
        DPRINT1("RIDEV_APPKEYS for raw keyboard is accepted but not implemented yet.\n");

    if (Device->dwFlags & RIDEV_EXINPUTSINK)
        DPRINT1("RIDEV_EXINPUTSINK is only partially implemented.\n");

    if (Device->dwFlags & RIDEV_DEVNOTIFY)
        DPRINT1("RIDEV_DEVNOTIFY is accepted but not implemented yet.\n");
}

static
PUSER_RAWINPUT
RawInputEntryFromHandle(
    PUSER_MESSAGE_QUEUE MessageQueue,
    HRAWINPUT hRawInput)
{
    PLIST_ENTRY Entry;

    if (!MessageQueue || !hRawInput)
        return NULL;

    for (Entry = MessageQueue->RawInputListHead.Flink;
         Entry != &MessageQueue->RawInputListHead;
         Entry = Entry->Flink)
    {
        PUSER_RAWINPUT RawEntry = CONTAINING_RECORD(Entry, USER_RAWINPUT, ListEntry);
        if ((HRAWINPUT)&RawEntry->RawInput == hRawInput)
            return RawEntry;
    }

    return NULL;
}

static
VOID
RawInputFreeEntry(
    PUSER_MESSAGE_QUEUE MessageQueue,
    PUSER_RAWINPUT RawEntry)
{
    ASSERT(MessageQueue->cRawInput > 0);
    RemoveEntryList(&RawEntry->ListEntry);
    MessageQueue->cRawInput--;
    ExFreeToPagedLookasideList(gpRawInputLookasideList, RawEntry);
}

CODE_SEG("INIT")
NTSTATUS
NTAPI
InitRawInputImpl(VOID)
{
    InitializeListHead(&RawInputProcesses);

    /* The executive walks the list headers from outside the GUI session. */
    gpRawInputLookasideList = ExAllocatePoolWithTag(NonPagedPool,
                                                   sizeof(*gpRawInputLookasideList),
                                                   'iwar');
    if (!gpRawInputLookasideList)
        return STATUS_NO_MEMORY;

    ExInitializePagedLookasideList(gpRawInputLookasideList,
                                   NULL,
                                   NULL,
                                   0,
                                   sizeof(USER_RAWINPUT),
                                   'iwar',
                                   256);
    return STATUS_SUCCESS;
}

VOID
NTAPI
CleanupRawInputImpl(VOID)
{
    ExDeletePagedLookasideList(gpRawInputLookasideList);
    ExFreePoolWithTag(gpRawInputLookasideList, 'iwar');
    gpRawInputLookasideList = NULL;
}

static
HRAWINPUT
FASTCALL
UserCreateRawInput(
    _In_ PTHREADINFO pti,
    _In_ DWORD dwType,
    _In_ HANDLE hDevice,
    _In_ WPARAM wParam,
    _In_reads_bytes_(cbData) const VOID *pData,
    _In_ UINT cbData)
{
    PUSER_RAWINPUT RawEntry;

    if (!pti || !pti->MessageQueue || !pData)
        return NULL;

    ASSERT(cbData <= sizeof(RawEntry->RawInput.data));
    if (cbData > sizeof(RawEntry->RawInput.data))
        return NULL;

    if (pti->MessageQueue->cRawInput >= MAX_RAWINPUT_PER_QUEUE)
    {
        DPRINT("Dropping raw input, queue %p is not being pumped\n", pti->MessageQueue);
        return NULL;
    }

    RawEntry = ExAllocateFromPagedLookasideList(gpRawInputLookasideList);
    if (!RawEntry)
        return NULL;

    RtlZeroMemory(RawEntry, sizeof(*RawEntry));
    RawEntry->RawInput.header.dwType = dwType;
    RawEntry->RawInput.header.dwSize = sizeof(RAWINPUTHEADER) + cbData;
    RawEntry->RawInput.header.hDevice = hDevice;
    RawEntry->RawInput.header.wParam = wParam;
    RtlCopyMemory(&RawEntry->RawInput.data, pData, cbData);

    InsertTailList(&pti->MessageQueue->RawInputListHead, &RawEntry->ListEntry);
    pti->MessageQueue->cRawInput++;
    return (HRAWINPUT)&RawEntry->RawInput;
}

BOOL
FASTCALL
UserFreeRawInput(
    PUSER_MESSAGE_QUEUE MessageQueue,
    HRAWINPUT hRawInput)
{
    PUSER_RAWINPUT RawEntry = RawInputEntryFromHandle(MessageQueue, hRawInput);

    if (!RawEntry)
        return FALSE;

    RawInputFreeEntry(MessageQueue, RawEntry);
    return TRUE;
}

VOID
FASTCALL
UserUpdatePrevRawInput(
    PTHREADINFO pti,
    CONST MSG *pMsg)
{
    if (pti->hPrevRawInput)
    {
        UserFreeRawInput(pti->MessageQueue, pti->hPrevRawInput);
        pti->hPrevRawInput = NULL;
    }

    if (pMsg->message == WM_INPUT &&
        (pMsg->wParam == RIM_INPUT || pMsg->wParam == RIM_INPUTSINK))
    {
        pti->hPrevRawInput = (HRAWINPUT)pMsg->lParam;
    }
}

VOID
FASTCALL
UserCleanupRawInput(
    PUSER_MESSAGE_QUEUE MessageQueue)
{
    while (!IsListEmpty(&MessageQueue->RawInputListHead))
    {
        PUSER_RAWINPUT RawEntry;
        RawEntry = CONTAINING_RECORD(MessageQueue->RawInputListHead.Flink,
                                     USER_RAWINPUT,
                                     ListEntry);
        RawInputFreeEntry(MessageQueue, RawEntry);
    }
}

VOID
FASTCALL
UserRemoveRawInputProcess(
    _Inout_ PPROCESSINFO Process)
{
    if (Process->RawInputLink.Flink)
    {
        RemoveEntryList(&Process->RawInputLink);
        Process->RawInputLink.Flink = NULL;
    }
}

VOID
FASTCALL
UserPostRawInput(
    _In_ DWORD Type,
    _In_ HANDLE Device,
    _In_reads_bytes_(Size) const VOID *Data,
    _In_ UINT Size)
{
    PUSER_MESSAGE_QUEUE Queue;
    PWND Focus;
    PTHREADINFO Foreground;
    PLIST_ENTRY Link;

    if (IsListEmpty(&RawInputProcesses))
        return;

    Queue = IntGetFocusMessageQueue();
    if (!Queue)
        return;

    Focus = Queue->spwndFocus ? Queue->spwndFocus : Queue->spwndActive;
    Foreground = Focus ? Focus->head.pti : Queue->ptiKeyboard;
    if (!Foreground)
        return;

    for (Link = RawInputProcesses.Flink; Link != &RawInputProcesses; Link = Link->Flink)
    {
        PPROCESSINFO Process = CONTAINING_RECORD(Link, PROCESSINFO, RawInputLink);
        PCRAWINPUTDEVICE Registration = &Process->RawInputDevices[Type];
        PWND Target;
        PTHREADINFO Thread;
        HRAWINPUT Input;
        MSG Msg = {0};

        if (!Registration->usUsage)
            continue;

        /* The foreground process may receive input on a separate message thread. */
        if (Process == Foreground->ppi)
            Msg.wParam = RIM_INPUT;
        else if (Registration->dwFlags & RIDEV_INPUTSINK)
            Msg.wParam = RIM_INPUTSINK;
        else
            continue;

        Target = Registration->hwndTarget ? ValidateHwndNoErr(Registration->hwndTarget) : Focus;
        if (!Target)
            continue;

        Thread = Target->head.pti;
        if (!Thread || Thread->ppi != Process || Thread->rpdesk != Foreground->rpdesk)
            continue;

        Input = UserCreateRawInput(Thread, Type, Device, Msg.wParam, Data, Size);
        if (!Input)
            continue;

        Msg.hwnd = UserHMGetHandle(Target);
        Msg.message = WM_INPUT;
        Msg.lParam = (LPARAM)Input;
        Msg.time = EngGetTickCount32();
        Msg.pt = gpsi->ptCursor;
        if (!MsqPostMessage(Thread, &Msg, TRUE, QS_RAWINPUT, 0, 0))
            UserFreeRawInput(Thread->MessageQueue, Input);
    }
}

static
DWORD
RawInputCopyData(
    _In_ PRAWINPUT RawInput,
    _In_ UINT uiCommand,
    _Out_opt_ LPVOID pData,
    _Inout_ PUINT pcbSize)
{
    UINT OutputDataSize;

    switch (uiCommand)
    {
        case RID_INPUT:
            OutputDataSize = RawInput->header.dwSize;
            break;

        case RID_HEADER:
            OutputDataSize = sizeof(RAWINPUTHEADER);
            break;

        default:
            EngSetLastError(ERROR_INVALID_PARAMETER);
            return ~0u;
    }

    if (!pData)
    {
        *pcbSize = OutputDataSize;
        EngSetLastError(ERROR_SUCCESS);
        return 0;
    }

    if (*pcbSize < OutputDataSize)
    {
        *pcbSize = OutputDataSize;
        EngSetLastError(ERROR_INSUFFICIENT_BUFFER);
        return ~0u;
    }

    ProbeForWrite(pData, OutputDataSize, sizeof(DWORD));
    if (uiCommand == RID_HEADER)
        RtlCopyMemory(pData, &RawInput->header, OutputDataSize);
    else
        RtlCopyMemory(pData, RawInput, OutputDataSize);

    return OutputDataSize;
}

static
UINT
RawInputReadBuffer(
    _In_ PTHREADINFO Thread,
    _Out_opt_ PRAWINPUT Data,
    _Inout_ PUINT Size)
{
    PUSER_MESSAGE_QUEUE Queue = Thread->MessageQueue;
    PLIST_ENTRY Entry;
    UINT Capacity, Used = 0, Count = 0;

    ProbeForWrite(Size, sizeof(*Size), sizeof(DWORD));
    Capacity = Data ? *Size : 0;
    Entry = Queue->HardwareMessagesListHead.Flink;
    while (Entry != &Queue->HardwareMessagesListHead)
    {
        PUSER_MESSAGE Message = CONTAINING_RECORD(Entry, USER_MESSAGE, ListEntry);
        PUSER_RAWINPUT Packet;
        UINT Length;

        Entry = Entry->Flink;
        if (Message->pti != Thread || Message->Msg.message != WM_INPUT)
            continue;

        /* A hook can read the buffer while a peek still owns this message. */
        if ((ULONG_PTR)Message == Queue->idSysPeek)
            continue;

        Packet = RawInputEntryFromHandle(Queue, (HRAWINPUT)Message->Msg.lParam);
        if (!Packet)
            continue;

        Length = Packet->RawInput.header.dwSize;
        if (!Data)
        {
            *Size = Length;
            return 0;
        }

        if (Length > Capacity - Used)
        {
            if (Count)
                break;
            *Size = Length;
            EngSetLastError(ERROR_INSUFFICIENT_BUFFER);
            return (UINT)-1;
        }

        ProbeForWrite((PBYTE)Data + Used, Length, sizeof(DWORD));
        RtlCopyMemory((PBYTE)Data + Used, &Packet->RawInput, Length);
        Used += Length;
        Count++;

        ClearMsgBitsMask(Thread, Message->QS_Flags);
        MsqDestroyMessage(Message);
        RawInputFreeEntry(Queue, Packet);
    }

    if (!Data)
        *Size = 0;
    return Count;
}

DWORD
APIENTRY
NtUserGetRawInputBuffer(
    _Out_opt_ PRAWINPUT pData,
    _Inout_ PUINT pcbSize,
    _In_ UINT cbSizeHeader)
{
    UINT Count = (UINT)-1;

    if (cbSizeHeader != sizeof(RAWINPUTHEADER) || !pcbSize)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return Count;
    }

    UserEnterExclusive();
    _SEH2_TRY
    {
        Count = RawInputReadBuffer(PsGetCurrentThreadWin32Thread(), pData, pcbSize);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
    }
    _SEH2_END;
    UserLeave();
    return Count;
}

DWORD
APIENTRY
NtUserGetRawInputDeviceList(
    _Out_opt_ PRAWINPUTDEVICELIST pRawInputDeviceList,
    _Inout_ PUINT puiNumDevices,
    _In_ UINT cbSize)
{
    PINPUT_DEVICE_INFO DeviceInfo;
    UINT cDevices = 0, i, Ret = (UINT)-1;

    if (cbSize != sizeof(RAWINPUTDEVICELIST))
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return Ret;
    }

    AcquireDeviceInfoListMutex();
    for (DeviceInfo = gpInputDeviceInfo; DeviceInfo; DeviceInfo = DeviceInfo->pNextDeviceInfo)
        cDevices++;

    UserEnterShared();

    _SEH2_TRY
    {
        if (!pRawInputDeviceList)
        {
            ProbeForWrite(puiNumDevices, sizeof(*puiNumDevices), sizeof(DWORD));
            *puiNumDevices = cDevices;
            Ret = 0;
            _SEH2_LEAVE;
        }

        ProbeForRead(puiNumDevices, sizeof(*puiNumDevices), sizeof(DWORD));
        if (*puiNumDevices < cDevices)
        {
            ProbeForWrite(puiNumDevices, sizeof(*puiNumDevices), sizeof(DWORD));
            *puiNumDevices = cDevices;
            EngSetLastError(ERROR_INSUFFICIENT_BUFFER);
            _SEH2_LEAVE;
        }

        ProbeForWrite(pRawInputDeviceList, cDevices * sizeof(*pRawInputDeviceList), sizeof(PVOID));
        for (DeviceInfo = gpInputDeviceInfo, i = 0; DeviceInfo && i < cDevices; DeviceInfo = DeviceInfo->pNextDeviceInfo, i++)
        {
            pRawInputDeviceList[i].hDevice = DeviceInfo;
            pRawInputDeviceList[i].dwType = DeviceInfo->DeviceType;
        }
        Ret = cDevices;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
    }
    _SEH2_END;

    UserLeave();
    ReleaseDeviceInfoListMutex();
    return Ret;
}

DWORD
NTAPI
NtUserGetRawInputData(
    _In_ HRAWINPUT hRawInput,
    _In_ UINT uiCommand,
    _Out_opt_ LPVOID pData,
    _Inout_ PUINT pcbSize,
    _In_ UINT cbSizeHeader)
{
    PTHREADINFO Thread = PsGetCurrentThreadWin32Thread();
    PUSER_RAWINPUT Packet;
    DWORD Result = (UINT)-1;

    if (cbSizeHeader != sizeof(RAWINPUTHEADER) || !pcbSize)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return Result;
    }

    UserEnterShared();
    Packet = RawInputEntryFromHandle(Thread->MessageQueue, hRawInput);
    if (Packet)
    {
        _SEH2_TRY
        {
            ProbeForWrite(pcbSize, sizeof(*pcbSize), sizeof(DWORD));
            Result = RawInputCopyData(&Packet->RawInput, uiCommand, pData, pcbSize);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            SetLastNtError(_SEH2_GetExceptionCode());
        }
        _SEH2_END;
    }
    else
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
    }
    UserLeave();
    return Result;
}

DWORD
APIENTRY
NtUserGetRegisteredRawInputDevices(
    _Out_opt_ PRAWINPUTDEVICE pRawInputDevices,
    _Inout_ PUINT puiNumDevices,
    _In_ UINT cbSize)
{
    PPROCESSINFO Process = PsGetCurrentProcessWin32Process();
    RAWINPUTDEVICE Registrations[RTL_NUMBER_OF(Process->RawInputDevices)];
    UINT cDevices = 0, uiNumDevices, Ret = (UINT)-1;

    if (cbSize != sizeof(*pRawInputDevices))
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return Ret;
    }

    UserEnterShared();

    /* Snapshot the registrations, ordered by usage like Windows does */
    if (Process->RawInputDevices[RIM_TYPEMOUSE].usUsage)
        Registrations[cDevices++] = Process->RawInputDevices[RIM_TYPEMOUSE];
    if (Process->RawInputDevices[RIM_TYPEKEYBOARD].usUsage)
        Registrations[cDevices++] = Process->RawInputDevices[RIM_TYPEKEYBOARD];

    _SEH2_TRY
    {
        if (!pRawInputDevices)
        {
            ProbeForWrite(puiNumDevices, sizeof(*puiNumDevices), sizeof(DWORD));
            *puiNumDevices = cDevices;
            Ret = 0;
            _SEH2_LEAVE;
        }

        ProbeForRead(puiNumDevices, sizeof(*puiNumDevices), sizeof(DWORD));
        uiNumDevices = *puiNumDevices;
        if (uiNumDevices == 0)
        {
            EngSetLastError(ERROR_INVALID_PARAMETER);
            _SEH2_LEAVE;
        }

        /* Windows raises an access violation for counts it cannot probe */
        if (uiNumDevices > MAXULONG / sizeof(*pRawInputDevices))
        {
            EngSetLastError(ERROR_NOACCESS);
            _SEH2_LEAVE;
        }

        ProbeForWrite(pRawInputDevices, uiNumDevices * sizeof(*pRawInputDevices), sizeof(PVOID));
        if (uiNumDevices < cDevices)
        {
            ProbeForWrite(puiNumDevices, sizeof(*puiNumDevices), sizeof(DWORD));
            *puiNumDevices = cDevices;
            EngSetLastError(ERROR_INSUFFICIENT_BUFFER);
            _SEH2_LEAVE;
        }

        RtlCopyMemory(pRawInputDevices, Registrations, cDevices * sizeof(*pRawInputDevices));
        Ret = cDevices;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
    }
    _SEH2_END;

    UserLeave();
    return Ret;
}

BOOL
APIENTRY
NtUserRegisterRawInputDevices(
    _In_reads_(uiNumDevices) PCRAWINPUTDEVICE pRawInputDevices,
    _In_ UINT uiNumDevices,
    _In_ UINT cbSize)
{
    PPROCESSINFO Process = PsGetCurrentProcessWin32Process();
    RAWINPUTDEVICE Devices[RTL_NUMBER_OF(Process->RawInputDevices)];
    UINT i;
    BOOL Success = FALSE;

    if (!pRawInputDevices || !uiNumDevices || cbSize != sizeof(*pRawInputDevices))
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    if (uiNumDevices > MAXULONG / sizeof(*pRawInputDevices))
    {
        EngSetLastError(ERROR_NOACCESS);
        return FALSE;
    }

    UserEnterExclusive();
    RtlCopyMemory(Devices, Process->RawInputDevices, sizeof(Devices));
    _SEH2_TRY
    {
        ProbeForRead(pRawInputDevices, uiNumDevices * sizeof(*pRawInputDevices), sizeof(DWORD));
        for (i = 0; i < uiNumDevices; i++)
        {
            RAWINPUTDEVICE Device = pRawInputDevices[i];
            UINT Type;

            if (((Device.dwFlags & RIDEV_INPUTSINK) && !Device.hwndTarget) ||
                ((Device.dwFlags & RIDEV_REMOVE) && Device.hwndTarget))
            {
                EngSetLastError(ERROR_INVALID_PARAMETER);
                _SEH2_LEAVE;
            }

            RawInputWarnUnimplementedFlags(&Device);
            if (Device.usUsagePage != HID_USAGE_PAGE_GENERIC)
                continue;

            if (Device.usUsage == HID_USAGE_GENERIC_MOUSE)
                Type = RIM_TYPEMOUSE;
            else if (Device.usUsage == HID_USAGE_GENERIC_KEYBOARD)
                Type = RIM_TYPEKEYBOARD;
            else
                continue;

            if (Device.hwndTarget)
            {
                PWND Target = ValidateHwndNoErr(Device.hwndTarget);
                if (!Target || !Target->head.pti || Target->head.pti->ppi != Process)
                {
                    EngSetLastError(ERROR_INVALID_WINDOW_HANDLE);
                    _SEH2_LEAVE;
                }
                Device.hwndTarget = UserHMGetHandle(Target);
            }

            if (Device.dwFlags & RIDEV_REMOVE)
                RtlZeroMemory(&Devices[Type], sizeof(Devices[Type]));
            else
                Devices[Type] = Device;
        }

        RtlCopyMemory(Process->RawInputDevices, Devices, sizeof(Devices));
        if (!Devices[RIM_TYPEMOUSE].usUsage && !Devices[RIM_TYPEKEYBOARD].usUsage)
            UserRemoveRawInputProcess(Process);
        else if (!Process->RawInputLink.Flink)
            InsertTailList(&RawInputProcesses, &Process->RawInputLink);

        Success = TRUE;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
    }
    _SEH2_END;

    UserLeave();
    return Success;
}
