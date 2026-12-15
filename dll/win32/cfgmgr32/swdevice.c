/*
 * PROJECT:     ReactOS Configuration Manager Library
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Software device API, devices user mode creates and owns
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winioctl.h>
#define NTOS_MODE_USER
#include <ndk/iofuncs.h>
#include <ndk/obfuncs.h>
#include <ndk/rtlfuncs.h>
#undef WIN32_NO_STATUS
#include <ntstatus.h>
#include <swdevice.h>
#include <reactos/swdevioctl.h>

/** @brief What an HSWDEVICE points to. */
typedef struct _SW_DEVICE_OBJECT
{
    HANDLE File;
    HANDLE CreateEvent;
    HANDLE CreateWait;
    OVERLAPPED CreateOverlapped;
    SW_DEVICE_CREATE_CALLBACK Callback;
    PVOID Context;
    volatile LONG Closing;
    DWORD CallbackThread;
    WCHAR InstancePath[SWDEV_MAX_INSTANCE_PATH];
} SW_DEVICE_OBJECT, *PSW_DEVICE_OBJECT;

/* Request builder, strings and data are appended after the fixed part */
typedef struct _SW_REQUEST
{
    PUCHAR Buffer;
    ULONG Size;
    ULONG Used;
} SW_REQUEST, *PSW_REQUEST;

static
HRESULT
SwpHresultFromStatus(
    _In_ NTSTATUS Status)
{
    if (NT_SUCCESS(Status))
        return S_OK;

    return HRESULT_FROM_WIN32(RtlNtStatusToDosError(Status));
}

static
HRESULT
SwpHresultFromLastError(VOID)
{
    DWORD Error = GetLastError();

    return Error ? HRESULT_FROM_WIN32(Error) : E_FAIL;
}

/** @brief Reserves Bytes at the end of the request, 8 byte aligned. */
static
HRESULT
SwpReserve(
    _Inout_ PSW_REQUEST Request,
    _In_ SIZE_T Bytes,
    _Out_ PULONG Offset)
{
    ULONG Start = (Request->Used + 7) & ~7UL;
    ULONG NewSize;
    PUCHAR Grown;

    if (Bytes > SWDEV_MAX_REQUEST_BYTES || Start + Bytes > SWDEV_MAX_REQUEST_BYTES)
        return E_INVALIDARG;

    if (Start + Bytes > Request->Size)
    {
        NewSize = max(Request->Size * 2, (ULONG)(Start + Bytes));
        Grown = Request->Buffer ?
                HeapReAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Request->Buffer, NewSize) :
                HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, NewSize);
        if (!Grown)
            return E_OUTOFMEMORY;

        Request->Buffer = Grown;
        Request->Size = NewSize;
    }

    Request->Used = Start + (ULONG)Bytes;
    *Offset = Start;
    return S_OK;
}

static
HRESULT
SwpAppend(
    _Inout_ PSW_REQUEST Request,
    _In_reads_bytes_opt_(Bytes) const VOID *Data,
    _In_ SIZE_T Bytes,
    _Out_ PULONG Offset)
{
    HRESULT hr;

    *Offset = 0;
    if (!Data)
        return S_OK;

    hr = SwpReserve(Request, Bytes, Offset);
    if (SUCCEEDED(hr))
        CopyMemory(Request->Buffer + *Offset, Data, Bytes);

    return hr;
}

static
HRESULT
SwpAppendString(
    _Inout_ PSW_REQUEST Request,
    _In_opt_ PCWSTR String,
    _Out_ PULONG Offset)
{
    *Offset = 0;
    if (!String)
        return S_OK;

    return SwpAppend(Request, String, (wcslen(String) + 1) * sizeof(WCHAR), Offset);
}

static
HRESULT
SwpAppendStringList(
    _Inout_ PSW_REQUEST Request,
    _In_opt_ PCZZWSTR List,
    _Out_ PULONG Offset)
{
    PCWSTR Cursor;

    *Offset = 0;
    if (!List)
        return S_OK;

    for (Cursor = List; *Cursor; Cursor += wcslen(Cursor) + 1)
        ;

    return SwpAppend(Request, List, (Cursor - List + 1) * sizeof(WCHAR), Offset);
}

/** @brief Copies DEVPROPERTY entries into the request, data follows the table. */
static
HRESULT
SwpAppendProperties(
    _Inout_ PSW_REQUEST Request,
    _In_ ULONG Count,
    _In_reads_opt_(Count) const DEVPROPERTY *Properties,
    _Out_ PULONG TableOffset)
{
    PSWDEV_PROPERTY_ENTRY Entry;
    ULONG Offset, i;
    HRESULT hr;

    *TableOffset = 0;
    if (Count == 0)
        return S_OK;

    if (!Properties || Count > SWDEV_MAX_REQUEST_BYTES / sizeof(*Entry))
        return E_INVALIDARG;

    hr = SwpReserve(Request, (SIZE_T)Count * sizeof(*Entry), TableOffset);
    if (FAILED(hr))
        return hr;

    for (i = 0; i < Count; i++)
    {
        if (Properties[i].BufferSize && !Properties[i].Buffer)
            return E_INVALIDARG;

        if (Properties[i].CompKey.Store != DEVPROP_STORE_SYSTEM)
            return E_INVALIDARG;

        hr = SwpAppendString(Request, Properties[i].CompKey.LocaleName, &Offset);
        if (FAILED(hr))
            return hr;
        Entry = (PSWDEV_PROPERTY_ENTRY)(Request->Buffer + *TableOffset) + i;
        Entry->LocaleOffset = Offset;

        hr = SwpAppend(Request,
                       Properties[i].BufferSize ? Properties[i].Buffer : NULL,
                       Properties[i].BufferSize,
                       &Offset);
        if (FAILED(hr))
            return hr;

        /* The buffer may have moved */
        Entry = (PSWDEV_PROPERTY_ENTRY)(Request->Buffer + *TableOffset) + i;
        Entry->Key = Properties[i].CompKey.Key;
        Entry->Store = Properties[i].CompKey.Store;
        Entry->Type = Properties[i].Type;
        Entry->DataOffset = Offset;
        Entry->DataSize = Properties[i].BufferSize;
    }

    return S_OK;
}

static
VOID
SwpFreeRequest(
    _Inout_ PSW_REQUEST Request)
{
    if (Request->Buffer)
        HeapFree(GetProcessHeap(), 0, Request->Buffer);

    ZeroMemory(Request, sizeof(*Request));
}

/** @brief Sends a request on the device handle and waits for it. */
static
HRESULT
SwpControl(
    _In_ PSW_DEVICE_OBJECT Device,
    _In_ DWORD IoControlCode,
    _In_reads_bytes_opt_(InputSize) PVOID Input,
    _In_ DWORD InputSize,
    _Out_writes_bytes_opt_(OutputSize) PVOID Output,
    _In_ DWORD OutputSize,
    _Out_opt_ PDWORD Returned)
{
    OVERLAPPED Overlapped;
    DWORD Bytes = 0;
    HRESULT hr = S_OK;

    ZeroMemory(&Overlapped, sizeof(Overlapped));
    Overlapped.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!Overlapped.hEvent)
        return SwpHresultFromLastError();

    if (!DeviceIoControl(Device->File, IoControlCode, Input, InputSize, Output, OutputSize,
                         &Bytes, &Overlapped) &&
        (GetLastError() != ERROR_IO_PENDING ||
         !GetOverlappedResult(Device->File, &Overlapped, &Bytes, TRUE)))
    {
        hr = SwpHresultFromLastError();
    }

    CloseHandle(Overlapped.hEvent);
    if (Returned)
        *Returned = Bytes;
    return hr;
}

/** @brief Runs on a pool thread once the kernel finished the create. */
static
VOID
CALLBACK
SwpCreateDone(
    _In_ PVOID Context,
    _In_ BOOLEAN TimedOut)
{
    PSW_DEVICE_OBJECT Device = Context;
    DWORD Bytes = 0;
    HRESULT hr = S_OK;

    UNREFERENCED_PARAMETER(TimedOut);

    if (Device->Closing)
        return;

    if (!GetOverlappedResult(Device->File, &Device->CreateOverlapped, &Bytes, FALSE))
        hr = SwpHresultFromLastError();

    Device->InstancePath[RTL_NUMBER_OF(Device->InstancePath) - 1] = UNICODE_NULL;
    Device->CallbackThread = GetCurrentThreadId();
    Device->Callback((HSWDEVICE)Device,
                     hr,
                     Device->Context,
                     SUCCEEDED(hr) ? Device->InstancePath : NULL);
}

static
HRESULT
SwpOpenApi(
    _Out_ PHANDLE File)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(SWDEV_API_DEVICE_NAME);
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK IoStatus;
    NTSTATUS Status;

    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);

    /* No synchronous option, the create completes on its own */
    Status = NtCreateFile(File,
                          GENERIC_READ | GENERIC_WRITE,
                          &Attributes,
                          &IoStatus,
                          NULL,
                          0,
                          FILE_SHARE_READ | FILE_SHARE_WRITE,
                          FILE_OPEN,
                          0,
                          NULL,
                          0);
    return SwpHresultFromStatus(Status);
}

static
HRESULT
SwpBuildCreate(
    _In_ PCWSTR pszEnumeratorName,
    _In_ PCWSTR pszParentDeviceInstance,
    _In_ const SW_DEVICE_CREATE_INFO *pCreateInfo,
    _In_ ULONG cPropertyCount,
    _In_reads_opt_(cPropertyCount) const DEVPROPERTY *pProperties,
    _Inout_ PSW_REQUEST Request)
{
    PSWDEV_CREATE_REQUEST Create;
    ULONG Offsets[7], Fixed, PropertiesOffset, SdOffset = 0, SdSize = 0;
    HRESULT hr;

    hr = SwpReserve(Request, sizeof(*Create), &Fixed);
    if (SUCCEEDED(hr))
        hr = SwpAppendString(Request, pszEnumeratorName, &Offsets[0]);
    if (SUCCEEDED(hr))
        hr = SwpAppendString(Request, pszParentDeviceInstance, &Offsets[1]);
    if (SUCCEEDED(hr))
        hr = SwpAppendString(Request, pCreateInfo->pszInstanceId, &Offsets[2]);
    if (SUCCEEDED(hr))
        hr = SwpAppendStringList(Request, pCreateInfo->pszzHardwareIds, &Offsets[3]);
    if (SUCCEEDED(hr))
        hr = SwpAppendStringList(Request, pCreateInfo->pszzCompatibleIds, &Offsets[4]);
    if (SUCCEEDED(hr))
        hr = SwpAppendString(Request, pCreateInfo->pszDeviceDescription, &Offsets[5]);
    if (SUCCEEDED(hr))
        hr = SwpAppendString(Request, pCreateInfo->pszDeviceLocation, &Offsets[6]);
    if (SUCCEEDED(hr) && pCreateInfo->pSecurityDescriptor)
    {
        SdSize = RtlLengthSecurityDescriptor((PSECURITY_DESCRIPTOR)pCreateInfo->pSecurityDescriptor);
        hr = SwpAppend(Request, pCreateInfo->pSecurityDescriptor, SdSize, &SdOffset);
    }
    if (SUCCEEDED(hr))
        hr = SwpAppendProperties(Request, cPropertyCount, pProperties, &PropertiesOffset);
    if (FAILED(hr))
        return hr;

    Create = (PSWDEV_CREATE_REQUEST)(Request->Buffer + Fixed);
    Create->Size = Request->Used;
    Create->CapabilityFlags = pCreateInfo->CapabilityFlags;
    Create->EnumeratorOffset = Offsets[0];
    Create->ParentOffset = Offsets[1];
    Create->InstanceIdOffset = Offsets[2];
    Create->HardwareIdsOffset = Offsets[3];
    Create->CompatibleIdsOffset = Offsets[4];
    Create->DescriptionOffset = Offsets[5];
    Create->LocationOffset = Offsets[6];
    if (pCreateInfo->pContainerId)
    {
        Create->HasContainerId = TRUE;
        Create->ContainerId = *pCreateInfo->pContainerId;
    }
    Create->SecurityDescriptorOffset = SdOffset;
    Create->SecurityDescriptorSize = SdSize;
    Create->PropertyCount = cPropertyCount;
    Create->PropertiesOffset = PropertiesOffset;
    return S_OK;
}

/**
 * @brief Starts creating a software device. The callback runs once PnP enumerated it, with
 *        its instance path, or with the error that stopped it.
 */
HRESULT
WINAPI
SwDeviceCreate(
    _In_ PCWSTR pszEnumeratorName,
    _In_ PCWSTR pszParentDeviceInstance,
    _In_ const SW_DEVICE_CREATE_INFO *pCreateInfo,
    _In_ ULONG cPropertyCount,
    _In_reads_opt_(cPropertyCount) const DEVPROPERTY *pProperties,
    _In_ SW_DEVICE_CREATE_CALLBACK pCallback,
    _In_opt_ PVOID pContext,
    _Out_ PHSWDEVICE phSwDevice)
{
    PSW_DEVICE_OBJECT Device;
    SW_REQUEST Request = { 0 };
    DWORD Bytes;
    HRESULT hr;

    if (!phSwDevice)
        return E_INVALIDARG;
    *phSwDevice = NULL;

    if (!pszEnumeratorName || !pszParentDeviceInstance || !pCreateInfo || !pCallback ||
        pCreateInfo->cbSize != sizeof(*pCreateInfo) || !pCreateInfo->pszInstanceId ||
        wcslen(pCreateInfo->pszInstanceId) > SW_DEVICE_MAX_INSTANCE_ID_LENGTH ||
        (cPropertyCount && !pProperties))
    {
        return E_INVALIDARG;
    }

    Device = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Device));
    if (!Device)
        return E_OUTOFMEMORY;

    Device->File = INVALID_HANDLE_VALUE;
    Device->Callback = pCallback;
    Device->Context = pContext;

    hr = SwpBuildCreate(pszEnumeratorName, pszParentDeviceInstance, pCreateInfo,
                        cPropertyCount, pProperties, &Request);
    if (FAILED(hr))
        goto Fail;

    hr = SwpOpenApi(&Device->File);
    if (FAILED(hr))
        goto Fail;

    Device->CreateEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!Device->CreateEvent)
    {
        hr = SwpHresultFromLastError();
        goto Fail;
    }
    Device->CreateOverlapped.hEvent = Device->CreateEvent;

    if (!DeviceIoControl(Device->File,
                         IOCTL_SWDEV_CREATE,
                         Request.Buffer,
                         Request.Used,
                         Device->InstancePath,
                         sizeof(Device->InstancePath),
                         &Bytes,
                         &Device->CreateOverlapped) &&
        GetLastError() != ERROR_IO_PENDING)
    {
        hr = SwpHresultFromLastError();
        goto Fail;
    }
    SwpFreeRequest(&Request);

    if (!RegisterWaitForSingleObject(&Device->CreateWait,
                                     Device->CreateEvent,
                                     SwpCreateDone,
                                     Device,
                                     INFINITE,
                                     WT_EXECUTEONLYONCE))
    {
        hr = SwpHresultFromLastError();
        CancelIoEx(Device->File, &Device->CreateOverlapped);
        GetOverlappedResult(Device->File, &Device->CreateOverlapped, &Bytes, TRUE);
        goto Fail;
    }

    *phSwDevice = (HSWDEVICE)Device;
    return S_OK;

Fail:
    SwpFreeRequest(&Request);
    if (Device->File != INVALID_HANDLE_VALUE)
        CloseHandle(Device->File);
    if (Device->CreateEvent)
        CloseHandle(Device->CreateEvent);
    HeapFree(GetProcessHeap(), 0, Device);
    return hr;
}

/**
 * @brief Closes a software device handle. A device whose lifetime is the handle goes away.
 *        A create still running is canceled and its callback is not called.
 */
VOID
WINAPI
SwDeviceClose(
    _In_ HSWDEVICE hSwDevice)
{
    PSW_DEVICE_OBJECT Device = (PSW_DEVICE_OBJECT)hSwDevice;

    if (!Device)
        return;

    InterlockedExchange(&Device->Closing, TRUE);
    CancelIoEx(Device->File, &Device->CreateOverlapped);

    /* The callback may close its own device, it must not wait on itself then */
    if (Device->CreateWait)
    {
        if (Device->CallbackThread == GetCurrentThreadId())
            UnregisterWait(Device->CreateWait);
        else
            UnregisterWaitEx(Device->CreateWait, INVALID_HANDLE_VALUE);
    }

    CloseHandle(Device->File);
    CloseHandle(Device->CreateEvent);
    HeapFree(GetProcessHeap(), 0, Device);
}

HRESULT
WINAPI
SwDeviceSetLifetime(
    _In_ HSWDEVICE hSwDevice,
    _In_ SW_DEVICE_LIFETIME Lifetime)
{
    ULONG Value = Lifetime;

    if (!hSwDevice || Lifetime >= SWDeviceLifetimeMax)
        return E_INVALIDARG;

    return SwpControl((PSW_DEVICE_OBJECT)hSwDevice, IOCTL_SWDEV_SET_LIFETIME,
                      &Value, sizeof(Value), NULL, 0, NULL);
}

HRESULT
WINAPI
SwDeviceGetLifetime(
    _In_ HSWDEVICE hSwDevice,
    _Out_ PSW_DEVICE_LIFETIME pLifetime)
{
    ULONG Value = 0;
    HRESULT hr;

    if (!hSwDevice || !pLifetime)
        return E_INVALIDARG;

    hr = SwpControl((PSW_DEVICE_OBJECT)hSwDevice, IOCTL_SWDEV_GET_LIFETIME,
                    NULL, 0, &Value, sizeof(Value), NULL);
    if (SUCCEEDED(hr))
        *pLifetime = (SW_DEVICE_LIFETIME)Value;

    return hr;
}

HRESULT
WINAPI
SwDevicePropertySet(
    _In_ HSWDEVICE hSwDevice,
    _In_ ULONG cPropertyCount,
    _In_reads_(cPropertyCount) const DEVPROPERTY *pProperties)
{
    PSWDEV_PROPERTY_REQUEST Set;
    SW_REQUEST Request = { 0 };
    ULONG Fixed, Table;
    HRESULT hr;

    if (!hSwDevice || !cPropertyCount || !pProperties)
        return E_INVALIDARG;

    hr = SwpReserve(&Request, sizeof(*Set), &Fixed);
    if (SUCCEEDED(hr))
        hr = SwpAppendProperties(&Request, cPropertyCount, pProperties, &Table);
    if (SUCCEEDED(hr))
    {
        Set = (PSWDEV_PROPERTY_REQUEST)(Request.Buffer + Fixed);
        Set->Size = Request.Used;
        Set->PropertyCount = cPropertyCount;
        Set->PropertiesOffset = Table;
        hr = SwpControl((PSW_DEVICE_OBJECT)hSwDevice, IOCTL_SWDEV_PROPERTY_SET,
                        Request.Buffer, Request.Used, NULL, 0, NULL);
    }

    SwpFreeRequest(&Request);
    return hr;
}

/** @brief Turns a user mode interface path, "\\?\...", into the one the kernel keeps. */
static
HRESULT
SwpAppendInterfaceLink(
    _Inout_ PSW_REQUEST Request,
    _In_ PCWSTR Link,
    _Out_ PULONG Offset)
{
    HRESULT hr;
    PWSTR Kernel;

    hr = SwpAppendString(Request, Link, Offset);
    if (FAILED(hr))
        return hr;

    Kernel = (PWSTR)(Request->Buffer + *Offset);
    if (Kernel[0] == L'\\' && Kernel[1] == L'\\' && Kernel[2] == L'?' && Kernel[3] == L'\\')
        Kernel[1] = L'?';

    return S_OK;
}

static
HRESULT
SwpInterfaceRequest(
    _In_ HSWDEVICE hSwDevice,
    _In_ DWORD IoControlCode,
    _In_opt_ const GUID *InterfaceClass,
    _In_opt_ PCWSTR Reference,
    _In_opt_ PCWSTR Link,
    _In_ BOOL Enabled,
    _In_ ULONG cPropertyCount,
    _In_reads_opt_(cPropertyCount) const DEVPROPERTY *pProperties,
    _Out_writes_bytes_opt_(OutputSize) PVOID Output,
    _In_ DWORD OutputSize)
{
    PSWDEV_INTERFACE_REQUEST Interface;
    SW_REQUEST Request = { 0 };
    ULONG Fixed, ReferenceOffset = 0, LinkOffset = 0, Table = 0;
    HRESULT hr;

    hr = SwpReserve(&Request, sizeof(*Interface), &Fixed);
    if (SUCCEEDED(hr))
        hr = SwpAppendString(&Request, Reference, &ReferenceOffset);
    if (SUCCEEDED(hr) && Link)
        hr = SwpAppendInterfaceLink(&Request, Link, &LinkOffset);
    if (SUCCEEDED(hr))
        hr = SwpAppendProperties(&Request, cPropertyCount, pProperties, &Table);
    if (SUCCEEDED(hr))
    {
        Interface = (PSWDEV_INTERFACE_REQUEST)(Request.Buffer + Fixed);
        Interface->Size = Request.Used;
        if (InterfaceClass)
            Interface->InterfaceClass = *InterfaceClass;
        Interface->Enabled = !!Enabled;
        Interface->ReferenceOffset = ReferenceOffset;
        Interface->LinkOffset = LinkOffset;
        Interface->PropertyCount = cPropertyCount;
        Interface->PropertiesOffset = Table;
        hr = SwpControl((PSW_DEVICE_OBJECT)hSwDevice, IoControlCode,
                        Request.Buffer, Request.Used, Output, OutputSize, NULL);
    }

    SwpFreeRequest(&Request);
    return hr;
}

/**
 * @brief Registers an interface of a software device.
 *
 * @param[out] ppszDeviceInterfaceId The interface path, freed with SwMemFree.
 */
HRESULT
WINAPI
SwDeviceInterfaceRegister(
    _In_ HSWDEVICE hSwDevice,
    _In_ const GUID *pInterfaceClassGuid,
    _In_opt_ PCWSTR pszReferenceString,
    _In_ ULONG cPropertyCount,
    _In_reads_opt_(cPropertyCount) const DEVPROPERTY *pProperties,
    _In_ BOOL fEnabled,
    _Outptr_opt_ PWSTR *ppszDeviceInterfaceId)
{
    WCHAR Link[MAX_PATH * 2];
    PWSTR Copy;
    SIZE_T Bytes;
    HRESULT hr;

    if (ppszDeviceInterfaceId)
        *ppszDeviceInterfaceId = NULL;

    if (!hSwDevice || !pInterfaceClassGuid || (cPropertyCount && !pProperties))
        return E_INVALIDARG;

    ZeroMemory(Link, sizeof(Link));
    hr = SwpInterfaceRequest(hSwDevice, IOCTL_SWDEV_INTERFACE_REGISTER, pInterfaceClassGuid,
                             pszReferenceString, NULL, fEnabled, cPropertyCount, pProperties,
                             Link, sizeof(Link) - sizeof(WCHAR));
    if (FAILED(hr) || !ppszDeviceInterfaceId)
        return hr;

    /* User mode opens interfaces as \\?\... */
    if (Link[0] == L'\\' && Link[1] == L'?' && Link[2] == L'?' && Link[3] == L'\\')
        Link[1] = L'\\';

    Bytes = (wcslen(Link) + 1) * sizeof(WCHAR);
    Copy = HeapAlloc(GetProcessHeap(), 0, Bytes);
    if (!Copy)
        return E_OUTOFMEMORY;

    CopyMemory(Copy, Link, Bytes);
    *ppszDeviceInterfaceId = Copy;
    return S_OK;
}

VOID
WINAPI
SwMemFree(
    _In_ PVOID pMem)
{
    if (pMem)
        HeapFree(GetProcessHeap(), 0, pMem);
}

HRESULT
WINAPI
SwDeviceInterfaceSetState(
    _In_ HSWDEVICE hSwDevice,
    _In_ PCWSTR pszDeviceInterfaceId,
    _In_ BOOL fEnabled)
{
    if (!hSwDevice || !pszDeviceInterfaceId)
        return E_INVALIDARG;

    return SwpInterfaceRequest(hSwDevice, IOCTL_SWDEV_INTERFACE_SET_STATE, NULL, NULL,
                               pszDeviceInterfaceId, fEnabled, 0, NULL, NULL, 0);
}

HRESULT
WINAPI
SwDeviceInterfacePropertySet(
    _In_ HSWDEVICE hSwDevice,
    _In_ PCWSTR pszDeviceInterfaceId,
    _In_ ULONG cPropertyCount,
    _In_reads_(cPropertyCount) const DEVPROPERTY *pProperties)
{
    if (!hSwDevice || !pszDeviceInterfaceId || !cPropertyCount || !pProperties)
        return E_INVALIDARG;

    return SwpInterfaceRequest(hSwDevice, IOCTL_SWDEV_INTERFACE_PROPERTY_SET, NULL, NULL,
                               pszDeviceInterfaceId, FALSE, cPropertyCount, pProperties,
                               NULL, 0);
}
