/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Device stack and device objects the framework drives
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "hostp.h"

#include <setupapi.h>
#include <cfgmgr32.h>

/* Methods the host does not serve yet log their name */
static
HRESULT
HostStackNotImplemented(
    _In_ PCSTR Method)
{
    HOST_TRACE("WUDFHost: device stack method %s is not implemented\n", Method);
    return E_NOTIMPL;
}

/* Configuration manager results the framework may check for by their Win32 form */
static
HRESULT
HostResultFromConfigRet(
    _In_ CONFIGRET Result,
    _In_ DWORD Default)
{
    switch (Result)
    {
        case CR_SUCCESS:
            return S_OK;
        case CR_OUT_OF_MEMORY:
            return E_OUTOFMEMORY;
        case CR_INVALID_POINTER:
        case CR_INVALID_FLAG:
        case CR_INVALID_DATA:
        case CR_INVALID_PROPERTY:
            return E_INVALIDARG;
        case CR_BUFFER_SMALL:
            return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
        case CR_NO_SUCH_VALUE:
        case CR_NO_SUCH_DEVNODE:
            return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        case CR_ACCESS_DENIED:
            return E_ACCESSDENIED;
        default:
            return HRESULT_FROM_WIN32(Default);
    }
}

/* One device object in a host device stack */
class HostDeviceObject : public IWudfDevice2
{
public:
    HostDeviceObject(
        _In_ HostStackObject *Stack,
        _In_ ULONG DriverId,
        _In_ IFxMessageDispatch *Dispatch) :
        m_References(1),
        m_Stack(Stack),
        m_DriverId(DriverId),
        m_Dispatch(Dispatch),
        m_Attached(NULL),
        m_StackSize(1),
        m_Context(NULL),
        m_Extension(NULL),
        m_RemoveEvent(NULL)
    {
        m_Dispatch->AddRef();
    }

    HRESULT
    AllocateExtension(
        _In_ ULONG ExtensionSize)
    {
        if (ExtensionSize == 0)
            return S_OK;

        m_Extension = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, ExtensionSize);
        return (m_Extension != NULL) ? S_OK : E_OUTOFMEMORY;
    }

    VOID
    SetAttached(
        _In_opt_ IWudfDevice *Lower)
    {
        m_Attached = Lower;
        if (Lower != NULL)
            m_StackSize = Lower->GetStackSize() + 1;
    }

    /* IUnknown */
    HRESULT STDMETHODCALLTYPE
    QueryInterface(
        _In_ REFIID Iid,
        _Out_ PVOID *Object) override
    {
        if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, IID_IWudfDevice) || IsEqualIID(Iid, IID_IWudfDevice2))
        {
            *Object = static_cast<IWudfDevice2 *>(this);
            AddRef();
            return S_OK;
        }

        *Object = NULL;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE
    AddRef(VOID) override
    {
        return (ULONG)InterlockedIncrement(&m_References);
    }

    ULONG STDMETHODCALLTYPE
    Release(VOID) override
    {
        LONG Count = InterlockedDecrement(&m_References);

        if (Count == 0)
            delete this;

        return (ULONG)Count;
    }

    /* IWudfDevice */
    ULONG STDMETHODCALLTYPE
    GetDriverID(VOID) override
    {
        return m_DriverId;
    }

    ULONG STDMETHODCALLTYPE
    GetStackSize(VOID) override
    {
        return m_StackSize;
    }

    IFxMessageDispatch * STDMETHODCALLTYPE
    GetMessageDispatch(VOID) override
    {
        return m_Dispatch;
    }

    IWudfDevice * STDMETHODCALLTYPE
    GetAttachedDevice(VOID) override
    {
        return m_Attached;
    }

    IWudfDeviceStack * STDMETHODCALLTYPE
    GetDeviceStackInterface(VOID) override
    {
        return m_Stack;
    }

    ULONG STDMETHODCALLTYPE
    GetDeviceObjectWdmFlags(VOID) override
    {
        /* This host only loads UMDF 2 drivers, which use buffered I/O and pageable power callbacks. */
        return DO_POWER_PAGABLE | DO_BUFFERED_IO;
    }

    /* IWudfDevice2 */
    VOID STDMETHODCALLTYPE
    SetContext(
        _In_opt_ PVOID Context) override
    {
        m_Context = Context;
    }

    PVOID STDMETHODCALLTYPE
    GetContext(VOID) override
    {
        return m_Context;
    }

    ULONG STDMETHODCALLTYPE
    GetStackSize2(VOID) override
    {
        return m_StackSize;
    }

    VOID STDMETHODCALLTYPE
    SetStackSize2(
        _In_ ULONG StackSize) override
    {
        m_StackSize = StackSize;
    }

    PVOID STDMETHODCALLTYPE
    GetDeviceExtension(VOID) override
    {
        return m_Extension;
    }

    /* The host owns the event so it can close it when the device goes */
    BOOL STDMETHODCALLTYPE
    InitializeEventForRemoveLock(
        _Out_ HANDLE *Event) override
    {
        if (m_RemoveEvent == NULL)
            m_RemoveEvent = CreateEventW(NULL, FALSE, FALSE, NULL);

        *Event = m_RemoveEvent;
        return (m_RemoveEvent != NULL);
    }

    IWudfDeviceStack2 * STDMETHODCALLTYPE
    GetDeviceStack2Interface(VOID) override
    {
        return m_Stack;
    }

    HRESULT STDMETHODCALLTYPE
    CreateDmaEnabler(
        _In_ WDF_DMA_PROFILE Profile,
        _In_ SIZE_T MaximumLength,
        _In_ ULONG AddressWidthOverride,
        _In_ ULONG Flags,
        _Out_ BOOL *IsAvailable,
        _Out_ IWudfDmaEnabler **Enabler) override
    {
        UNREFERENCED_PARAMETER(Profile);
        UNREFERENCED_PARAMETER(MaximumLength);
        UNREFERENCED_PARAMETER(AddressWidthOverride);
        UNREFERENCED_PARAMETER(Flags);

        *IsAvailable = FALSE;
        *Enabler = NULL;
        return HostStackNotImplemented("CreateDmaEnabler");
    }

private:
    ~HostDeviceObject()
    {
        if (m_RemoveEvent != NULL)
            CloseHandle(m_RemoveEvent);
        if (m_Extension != NULL)
            HeapFree(GetProcessHeap(), 0, m_Extension);
        m_Dispatch->Release();
    }

    LONG m_References;
    HostStackObject *m_Stack;
    ULONG m_DriverId;
    IFxMessageDispatch *m_Dispatch;
    IWudfDevice *m_Attached;
    ULONG m_StackSize;
    PVOID m_Context;
    PVOID m_Extension;
    HANDLE m_RemoveEvent;
};

/* Device stack */

HostStackObject::HostStackObject(
    _In_ PHOST_DEVICE_STACK Stack) :
    m_References(1),
    m_Stack(Stack),
    m_TopDevice(NULL),
    m_PPO(NULL),
    m_HaveDriverVersion(FALSE),
    m_AlignmentRequirement(0),
    m_HardwareIds(NULL),
    m_CompatibleIds(NULL),
    m_DriverKeyName(NULL)
{
    /* Until a driver binds, NtStatusFromHr sees a 2.0 stack */
    m_MinDriverVersion.MajorNumber = 2;
    m_MinDriverVersion.MinorNumber = 0;
    m_MinDriverVersion.ServiceNumber = 0;
}

HostStackObject::~HostStackObject()
{
    IWudfDevice *Device;
    IWudfDevice *Lower;

    for (Device = m_TopDevice; Device != NULL; Device = Lower)
    {
        Lower = Device->GetAttachedDevice();
        Device->Release();
    }

    delete[] m_HardwareIds;
    delete[] m_CompatibleIds;
    delete[] m_DriverKeyName;
}

/**
 * @brief Reads a string or multi string property of the stack's devnode into a new buffer.
 */
static
PWSTR
HostReadDevnodeString(
    _In_ DEVINST DevInst,
    _In_ ULONG Property)
{
    ULONG Cb = 0;
    ULONG Type = 0;
    PWSTR Value;

    if (CM_Get_DevNode_Registry_PropertyW(DevInst, Property, &Type, NULL, &Cb, 0) != CR_BUFFER_SMALL || Cb == 0)
        return NULL;

    Value = new WCHAR[Cb / sizeof(WCHAR) + 2];
    if (Value == NULL)
        return NULL;

    ZeroMemory(Value, (Cb / sizeof(WCHAR) + 2) * sizeof(WCHAR));
    if (CM_Get_DevNode_Registry_PropertyW(DevInst, Property, &Type, Value, &Cb, 0) != CR_SUCCESS)
    {
        delete[] Value;
        return NULL;
    }

    return Value;
}

HRESULT
HostStackObject::Create(
    _In_ PHOST_DEVICE_STACK Stack,
    _Out_ HostStackObject **Object)
{
    HostStackObject *Created;
    DEVINST DevInst;

    *Object = NULL;

    Created = new HostStackObject(Stack);
    if (Created == NULL)
        return E_OUTOFMEMORY;

    if (Stack->InstanceId != NULL &&
        CM_Locate_DevNodeW(&DevInst, Stack->InstanceId, CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS)
    {
        Created->m_HardwareIds = HostReadDevnodeString(DevInst, CM_DRP_HARDWAREID);
        Created->m_CompatibleIds = HostReadDevnodeString(DevInst, CM_DRP_COMPATIBLEIDS);
        Created->m_DriverKeyName = HostReadDevnodeString(DevInst, CM_DRP_DRIVER);
    }

    *Object = Created;
    return S_OK;
}

/* The stack reports the oldest UMDF version any of its drivers bound with */
VOID
HostStackObject::SetMinDriverVersion(
    _In_ const UMDF_VERSION_DATA *Version)
{
    if (!m_HaveDriverVersion ||
        Version->MajorNumber < m_MinDriverVersion.MajorNumber ||
        (Version->MajorNumber == m_MinDriverVersion.MajorNumber && Version->MinorNumber < m_MinDriverVersion.MinorNumber))
    {
        m_MinDriverVersion = *Version;
        m_HaveDriverVersion = TRUE;
    }
}

HRESULT STDMETHODCALLTYPE
HostStackObject::QueryInterface(
    _In_ REFIID Iid,
    _Out_ PVOID *Object)
{
    if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, IID_IWudfDeviceStack) || IsEqualIID(Iid, IID_IWudfDeviceStack2))
    {
        *Object = static_cast<IWudfDeviceStack2 *>(this);
        AddRef();
        return S_OK;
    }

    *Object = NULL;
    return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE
HostStackObject::AddRef(VOID)
{
    return (ULONG)InterlockedIncrement(&m_References);
}

ULONG STDMETHODCALLTYPE
HostStackObject::Release(VOID)
{
    LONG Count = InterlockedDecrement(&m_References);

    if (Count == 0)
        delete this;

    return (ULONG)Count;
}

HRESULT STDMETHODCALLTYPE
HostStackObject::CreateDevice(
    _In_ ULONG DriverId,
    _In_ IFxMessageDispatch *Dispatch,
    _Out_ IWudfDevice **Device)
{
    IWudfDevice2 *Device2 = NULL;
    HRESULT Result;

    *Device = NULL;
    Result = CreateDevice2(DriverId, Dispatch, 0, &Device2);
    if (SUCCEEDED(Result))
        *Device = Device2;

    return Result;
}

/* New devices go on top of the stack; the stack keeps a reference to every attached device */
HRESULT STDMETHODCALLTYPE
HostStackObject::AttachDevice(
    _In_ IWudfDevice *Device,
    _Out_ IWudfDevice **AttachedTo)
{
    HostDeviceObject *Host = static_cast<HostDeviceObject *>(static_cast<IWudfDevice2 *>(Device));

    *AttachedTo = NULL;

    if (Device == NULL)
        return E_INVALIDARG;

    Host->SetAttached(m_TopDevice);
    if (m_TopDevice != NULL)
    {
        m_TopDevice->AddRef();
        *AttachedTo = m_TopDevice;
    }

    Device->AddRef();
    m_TopDevice = Device;

    HOST_TRACE("WUDFHost: device %p (driver %lu) attached to %S\n",
               Device,
               Device->GetDriverID(),
               m_Stack->InstanceId);
    return S_OK;
}

HRESULT STDMETHODCALLTYPE
HostStackObject::DetachDevice(
    _In_ IWudfDevice *Device)
{
    IWudfDevice *Above = NULL;
    IWudfDevice *Current;

    for (Current = m_TopDevice; Current != NULL; Current = Current->GetAttachedDevice())
    {
        if (Current == Device)
            break;
        Above = Current;
    }

    if (Current == NULL)
        return E_INVALIDARG;

    if (Above == NULL)
        m_TopDevice = Device->GetAttachedDevice();
    else
        static_cast<HostDeviceObject *>(static_cast<IWudfDevice2 *>(Above))->SetAttached(Device->GetAttachedDevice());

    if (m_PPO == Device)
        m_PPO = NULL;

    Device->Release();
    return S_OK;
}

/**
 * @brief Opens a file on the stack below a driver; the create goes down before this returns.
 */
HRESULT STDMETHODCALLTYPE
HostStackObject::CreateWdfFile(
    _In_ IWudfDevice *Device,
    _In_ IWudfDevice *RelatedDevice,
    _In_opt_ PCWSTR FileName,
    _Out_ IWudfFile **File)
{
    HostFile *Created = NULL;
    HostIoIrp *Irp = NULL;
    SIZE_T NameCch = 0;
    ULONG StackSize = 0;
    HRESULT Result;

    *File = NULL;

    if (RelatedDevice != NULL)
        StackSize = RelatedDevice->GetStackSize();

    if (FileName != NULL)
    {
        Result = StringCchLengthW(FileName, STRSAFE_MAX_CCH, &NameCch);
        if (FAILED(Result))
            return Result;
    }

    Result = HostFile::Create(this, StackSize, FileName, NameCch * sizeof(WCHAR), 0, NULL, NULL, TRUE, &Created);
    if (FAILED(Result))
        return Result;

    Result = HostIoIrp::CreateForDriver(this, Device, StackSize, &Irp);
    if (SUCCEEDED(Result))
    {
        Result = Irp->SendFileRequest(UMINT::WdfRequestCreate, Created, RelatedDevice);
        Irp->Release();
    }

    HOST_TRACE("WUDFHost: driver created file %p for %S: 0x%lx\n", Created, (FileName != NULL) ? FileName : L"", Result);

    if (SUCCEEDED(Result))
    {
        /* The open file keeps a reference until CloseFile */
        Created->m_Target = RelatedDevice;
        Created->m_Opened = TRUE;
        Created->AddRef();

        *File = Created;
        return S_OK;
    }

    Created->Release();
    return Result;
}

HRESULT STDMETHODCALLTYPE
HostStackObject::CreateWdfFileForOpenHandle(
    _In_ IWudfDevice *Device,
    _In_ IWudfDevice *RelatedDevice,
    _In_ HANDLE Handle,
    _Out_ IWudfFile **File)
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(RelatedDevice);
    UNREFERENCED_PARAMETER(Handle);

    *File = NULL;
    return HostStackNotImplemented("CreateWdfFileForOpenHandle");
}

/**
 * @brief Sends cleanup and close for a driver created file and drops its open reference.
 */
VOID STDMETHODCALLTYPE
HostStackObject::CloseFile(
    _In_ IWudfFile *File)
{
    HostFile *Closing = HostFile::FromInterface(File);
    UMINT::WDF_REQUEST_TYPE Type;
    HostIoIrp *Irp;
    HRESULT Result;
    ULONG Pass;

    HOST_VERIFY_INTERNAL("CloseFile called on a file the driver did not create",
                         Closing != NULL && Closing->IsDriverCreated() && Closing->m_Opened);
    if (Closing == NULL || !Closing->IsDriverCreated() || !Closing->m_Opened)
        return;

    for (Pass = 0; Pass < 2; Pass++)
    {
        Type = (Pass == 0) ? UMINT::WdfRequestCleanup : UMINT::WdfRequestClose;

        Result = HostIoIrp::CreateForDriver(this, NULL, (Closing->m_Target != NULL) ? Closing->m_Target->GetStackSize() : 0, &Irp);
        if (SUCCEEDED(Result))
        {
            Result = Irp->SendFileRequest(Type, Closing, Closing->m_Target);
            Irp->Release();
        }

        if (FAILED(Result))
            HOST_TRACE("WUDFHost: %s of driver created file %p failed 0x%lx\n", (Pass == 0) ? "cleanup" : "close", Closing, Result);
    }

    Closing->m_Opened = FALSE;
    Closing->Release();
}

/**
 * @brief Builds an I/O request a driver sends to the devices below it.
 */
HRESULT STDMETHODCALLTYPE
HostStackObject::AllocateIoIrp(
    _In_ IWudfDevice *Device,
    _In_ ULONG StackSize,
    _Out_ IWudfIoIrp **Irp)
{
    HostIoIrp *Created;
    HRESULT Result;

    *Irp = NULL;

    Result = HostIoIrp::CreateForDriver(this, Device, StackSize, &Created);
    if (FAILED(Result))
        return Result;

    /* The table holds the request until Deallocate */
    Created->InsertInTable();
    *Irp = static_cast<IWudfIoIrp2 *>(Created);
    return S_OK;
}

/**
 * @brief Sends one request over the stack's control handle and waits for the reflector to finish it.
 */
HRESULT
NTAPI
HostSendToControl(
    _In_ HANDLE Control,
    _In_ ULONG IoControlCode,
    _In_reads_bytes_opt_(InputCb) PVOID Input,
    _In_ ULONG InputCb,
    _Out_writes_bytes_opt_(OutputCb) PVOID Output,
    _In_ ULONG OutputCb)
{
    OVERLAPPED Overlapped;
    DWORD Transferred = 0;
    DWORD Error;
    HRESULT Result = S_OK;

    HOST_VERIFY_INTERNAL("Couldn't open kernel device object", Control != INVALID_HANDLE_VALUE);
    if (Control == INVALID_HANDLE_VALUE)
        return HRESULT_FROM_WIN32(ERROR_INVALID_HANDLE);

    ZeroMemory(&Overlapped, sizeof(Overlapped));
    Overlapped.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (Overlapped.hEvent == NULL)
        return HRESULT_FROM_WIN32(GetLastError());

    if (!DeviceIoControl(Control, IoControlCode, Input, InputCb, Output, OutputCb, NULL, &Overlapped))
    {
        Error = GetLastError();
        if (Error == ERROR_IO_PENDING && GetOverlappedResult(Control, &Overlapped, &Transferred, TRUE))
            Error = ERROR_SUCCESS;
        else if (Error == ERROR_IO_PENDING)
            Error = GetLastError();

        if (Error != ERROR_SUCCESS)
            Result = HRESULT_FROM_WIN32(Error);
    }

    CloseHandle(Overlapped.hEvent);
    return Result;
}

/**
 * @brief Builds a state or size field, the interface GUID and the NUL terminated reference string.
 * Registration sends the same buffer without the leading field.
 */
static
HRESULT
HostBuildInterfaceMessage(
    _In_opt_ LPCGUID InterfaceGuid,
    _In_opt_ PCWSTR ReferenceString,
    _Out_ PUCHAR *Message,
    _Out_ PULONG MessageCb)
{
    const ULONG HeaderCb = FIELD_OFFSET(WUDFMESSAGE_SET_DEVICE_INTERFACE_STATE2, InterfaceInfo.InterfaceReferenceString);
    PWUDFMESSAGE_REGISTER_DEVICE_INTERFACE2 Info;
    SIZE_T ReferenceCb = 0;
    PUCHAR Buffer;
    HRESULT Result;

    *Message = NULL;
    *MessageCb = 0;

    if (InterfaceGuid == NULL)
        return E_POINTER;

    if (ReferenceString != NULL)
    {
        Result = StringCbLengthW(ReferenceString, 0x3FFFFFFF, &ReferenceCb);
        if (FAILED(Result))
            return Result;
        ReferenceCb += sizeof(WCHAR);
    }

    Buffer = new UCHAR[HeaderCb + ReferenceCb];
    if (Buffer == NULL)
        return E_OUTOFMEMORY;

    ZeroMemory(Buffer, HeaderCb);
    Info = &((PWUDFMESSAGE_SET_DEVICE_INTERFACE_STATE2)Buffer)->InterfaceInfo;
    Info->InterfaceGuid = *InterfaceGuid;
    if (ReferenceCb != 0)
        CopyMemory(Info->InterfaceReferenceString, ReferenceString, ReferenceCb);

    *Message = Buffer;
    *MessageCb = (ULONG)(HeaderCb + ReferenceCb);
    return S_OK;
}

HRESULT STDMETHODCALLTYPE
HostStackObject::CreateDeviceInterface(
    _In_ LPCGUID InterfaceGuid,
    _In_opt_ PCWSTR ReferenceString)
{
    const ULONG Skip = FIELD_OFFSET(WUDFMESSAGE_SET_DEVICE_INTERFACE_STATE2, InterfaceInfo);
    PUCHAR Message;
    ULONG MessageCb;
    HRESULT Result;

    Result = HostBuildInterfaceMessage(InterfaceGuid, ReferenceString, &Message, &MessageCb);
    if (FAILED(Result))
        return Result;

    Result = HostSendToControl(m_Stack->ControlHandles[0],
                               IOCTL_WUDF_REGISTER_DEVICE_INTERFACE,
                               Message + Skip,
                               MessageCb - Skip,
                               NULL,
                               0);
    delete[] Message;

    HOST_TRACE("WUDFHost: register interface {%08lx-...} ref %S for %S: 0x%lx\n",
               InterfaceGuid->Data1,
               (ReferenceString != NULL) ? ReferenceString : L"",
               m_Stack->InstanceId,
               Result);
    return Result;
}

HRESULT STDMETHODCALLTYPE
HostStackObject::SetDeviceInterfaceState(
    _In_ LPCGUID InterfaceGuid,
    _In_opt_ PCWSTR ReferenceString,
    _In_ BOOL Enable)
{
    PUCHAR Message;
    ULONG MessageCb;
    HRESULT Result;

    Result = HostBuildInterfaceMessage(InterfaceGuid, ReferenceString, &Message, &MessageCb);
    if (FAILED(Result))
        return Result;

    ((PWUDFMESSAGE_SET_DEVICE_INTERFACE_STATE2)Message)->Enable = Enable ? TRUE : FALSE;

    Result = HostSendToControl(m_Stack->ControlHandles[0],
                               IOCTL_WUDF_SET_DEVICE_INTERFACE_STATE,
                               Message,
                               MessageCb,
                               NULL,
                               0);
    delete[] Message;

    HOST_TRACE("WUDFHost: interface {%08lx-...} of %S %s: 0x%lx\n",
               InterfaceGuid->Data1,
               m_Stack->InstanceId,
               Enable ? "enabled" : "disabled",
               Result);
    return Result;
}

HRESULT STDMETHODCALLTYPE
HostStackObject::CreateSymbolicLink(
    _In_ PCWSTR SymbolicLink,
    _In_opt_ PCWSTR ReferenceString)
{
    UNREFERENCED_PARAMETER(SymbolicLink);
    UNREFERENCED_PARAMETER(ReferenceString);
    return HostStackNotImplemented("CreateSymbolicLink");
}

VOID STDMETHODCALLTYPE
HostStackObject::RegisterMultiTransportDispatcher(
    _In_ IFxMessageDispatch *Dispatch)
{
    UNREFERENCED_PARAMETER(Dispatch);
}

HRESULT STDMETHODCALLTYPE
HostStackObject::RegisterRemoteInterfaceNotification(
    _In_ IFxMessageDispatch *Dispatch,
    _In_ LPCGUID InterfaceGuid,
    _In_ BOOL IncludeExisting)
{
    UNREFERENCED_PARAMETER(Dispatch);
    UNREFERENCED_PARAMETER(InterfaceGuid);
    UNREFERENCED_PARAMETER(IncludeExisting);
    return HostStackNotImplemented("RegisterRemoteInterfaceNotification");
}

HRESULT STDMETHODCALLTYPE
HostStackObject::PostEvent(
    _In_ REFGUID EventGuid,
    _In_ WDF_EVENT_TYPE EventType,
    _In_reads_bytes_opt_(DataCb) PUCHAR Data,
    _In_ ULONG DataCb)
{
    UNREFERENCED_PARAMETER(EventGuid);
    UNREFERENCED_PARAMETER(EventType);
    UNREFERENCED_PARAMETER(Data);
    UNREFERENCED_PARAMETER(DataCb);
    return HostStackNotImplemented("PostEvent");
}

VOID STDMETHODCALLTYPE
HostStackObject::InvalidateDeviceState(VOID)
{
    HostStackNotImplemented("InvalidateDeviceState");
}

VOID STDMETHODCALLTYPE
HostStackObject::SetPowerState(
    _In_ ULONG PowerStateType,
    _In_ ULONG PowerState,
    _Out_opt_ PULONG PreviousState)
{
    UNREFERENCED_PARAMETER(PowerStateType);
    UNREFERENCED_PARAMETER(PowerState);

    if (PreviousState != NULL)
        *PreviousState = 0;
}

HRESULT STDMETHODCALLTYPE
HostStackObject::RequestPowerIrp(
    _In_ UCHAR MinorFunction,
    _In_ POWER_STATE PowerState,
    _In_ PFN_WUDF_POWER_COMPLETION Completion,
    _In_opt_ PVOID Context)
{
    UNREFERENCED_PARAMETER(MinorFunction);
    UNREFERENCED_PARAMETER(PowerState);
    UNREFERENCED_PARAMETER(Completion);
    UNREFERENCED_PARAMETER(Context);
    return HostStackNotImplemented("RequestPowerIrp");
}

WUDF_DISPATCHER_TYPE STDMETHODCALLTYPE
HostStackObject::GetDispatcherType(VOID)
{
    return WUDF_DISPATCHER_DEFAULT;
}

HRESULT STDMETHODCALLTYPE
HostStackObject::SaveIdleState(
    _In_ BOOL Enabled)
{
    UNREFERENCED_PARAMETER(Enabled);
    return HostStackNotImplemented("SaveIdleState");
}

HRESULT STDMETHODCALLTYPE
HostStackObject::RetrieveIdleState(
    _Out_ BOOL *Enabled)
{
    *Enabled = FALSE;
    return HostStackNotImplemented("RetrieveIdleState");
}

/* Access the reflector refuses on any key: create subkey, write DAC, generic write */
#define HOST_REG_FORBIDDEN_ACCESS (KEY_CREATE_SUB_KEY | WRITE_DAC | GENERIC_WRITE)

/**
 * @brief Interface GUID and reference string the reflector looks the registered interface up by.
 */
static
HRESULT
HostBuildInterfaceStoreParameters(
    _In_ UMINT::PWDF_PROPERTY_STORE_ROOT Root,
    _Out_ PWUDF_INTERFACE_STORE_PARAMETERS *Parameters,
    _Out_ ULONG *ParametersCb)
{
    PWUDF_INTERFACE_STORE_PARAMETERS Buffer;
    PCWSTR Reference = Root->Qualifier.DeviceInterfaceKey.ReferenceString;
    size_t ReferenceCch = 0;
    SIZE_T TotalCb;

    *Parameters = NULL;
    *ParametersCb = 0;

    if (Root->Qualifier.DeviceInterfaceKey.InterfaceGUID == NULL)
        return E_INVALIDARG;

    if (Reference != NULL)
    {
        if (FAILED(StringCchLengthW(Reference, STRSAFE_MAX_CCH, &ReferenceCch)))
            return E_INVALIDARG;
        ReferenceCch++;
    }

    TotalCb = sizeof(*Buffer) + ReferenceCch * sizeof(WCHAR);
    if (TotalCb > ULONG_MAX)
        return E_INVALIDARG;

    Buffer = (PWUDF_INTERFACE_STORE_PARAMETERS)new UCHAR[TotalCb];
    if (Buffer == NULL)
        return E_OUTOFMEMORY;

    ZeroMemory(Buffer, TotalCb);
    Buffer->InterfaceGuid = *Root->Qualifier.DeviceInterfaceKey.InterfaceGUID;
    Buffer->ReferenceCch = (ULONG)ReferenceCch;
    if (ReferenceCch != 0)
        CopyMemory(Buffer->Reference, Reference, ReferenceCch * sizeof(WCHAR));

    *Parameters = Buffer;
    *ParametersCb = (ULONG)TotalCb;
    return S_OK;
}

/**
 * @brief Has the reflector open a key the framework asks for. The host account
 * can't write driver and devnode keys, so the key comes back as a handle in this process.
 */
HRESULT STDMETHODCALLTYPE
HostStackObject::CreateRegistryEntry(
    _In_ UMINT::PWDF_PROPERTY_STORE_ROOT Root,
    _In_ UMINT::WDF_PROPERTY_STORE_RETRIEVE_FLAGS Flags,
    _In_ REGSAM DesiredAccess,
    _In_opt_ PCWSTR SubkeyPath,
    _Out_ HKEY *Key,
    _Out_opt_ UMINT::WDF_PROPERTY_STORE_DISPOSITION *Disposition)
{
    PWUDF_OPEN_REGISTRY_KEY_REQUEST Request = NULL;
    PWUDF_INTERFACE_STORE_PARAMETERS Interface = NULL;
    WUDF_OPEN_REGISTRY_KEY_REPLY Reply;
    PCWSTR Name = NULL;
    PCWSTR SubPath = NULL;
    size_t NameCch = 1;
    size_t SubPathCch = 1;
    SIZE_T RequestCb;
    ULONG InterfaceCb = 0;
    UMINT::WDF_PROPERTY_STORE_ROOT_CLASS MaxRoot;
    HRESULT Result;

    *Key = NULL;

    if (Root == NULL || (DesiredAccess & HOST_REG_FORBIDDEN_ACCESS) != 0)
        return E_INVALIDARG;

    MaxRoot = m_Stack->IsLegacyStack ? UMINT::WdfPropertyStoreRootClassLegacyHardwareKey
                                     : UMINT::WdfPropertyStoreRootDriverPersistentStateKey;
    if ((ULONG)Root->RootClass > (ULONG)MaxRoot)
        return E_INVALIDARG;

    switch (Root->RootClass)
    {
        case UMINT::WdfPropertyStoreRootClassHardwareKey:
            Name = Root->Qualifier.HardwareKey.ServiceName;
            SubPath = SubkeyPath;
            break;

        case UMINT::WdfPropertyStoreRootClassLegacyHardwareKey:
            Name = Root->Qualifier.LegacyHardwareKey.LegacyMapName;
            SubPath = SubkeyPath;
            break;

        case UMINT::WdfPropertyStoreRootClassSoftwareKey:
        case UMINT::WdfPropertyStoreRootClassDeviceInterfaceKey:
            Name = SubkeyPath;
            break;

        default:
            Name = Root->Qualifier.ParametersKey.ServiceName;
            break;
    }

    /* Only an interface key may name no path */
    if (Name == NULL && Root->RootClass != UMINT::WdfPropertyStoreRootClassDeviceInterfaceKey)
        return E_INVALIDARG;

    if (Name != NULL)
    {
        if (FAILED(StringCchLengthW(Name, STRSAFE_MAX_CCH, &NameCch)))
            return E_INVALIDARG;
        NameCch++;
    }

    if (SubPath != NULL)
    {
        if (FAILED(StringCchLengthW(SubPath, STRSAFE_MAX_CCH, &SubPathCch)))
            return E_INVALIDARG;
        SubPathCch++;
    }

    RequestCb = FIELD_OFFSET(WUDF_OPEN_REGISTRY_KEY_REQUEST, Strings) + (NameCch + SubPathCch) * sizeof(WCHAR);
    if (RequestCb > ULONG_MAX)
        return E_INVALIDARG;

    if (Root->RootClass == UMINT::WdfPropertyStoreRootClassDeviceInterfaceKey)
    {
        Result = HostBuildInterfaceStoreParameters(Root, &Interface, &InterfaceCb);
        if (FAILED(Result))
            return Result;
    }

    Request = (PWUDF_OPEN_REGISTRY_KEY_REQUEST)new UCHAR[RequestCb];
    if (Request == NULL)
    {
        delete[] (PUCHAR)Interface;
        return E_OUTOFMEMORY;
    }

    ZeroMemory(Request, RequestCb);
    Request->RootClass = (ULONG)Root->RootClass;
    Request->DesiredAccess = DesiredAccess;
    Request->InterfaceParameters = Interface;
    Request->InterfaceParametersCb = InterfaceCb;
    Request->NameCch = (ULONG)NameCch;
    Request->SubPathCch = (ULONG)SubPathCch;

    switch (Flags)
    {
        case UMINT::WdfPropertyStoreNormal:
            break;

        case UMINT::WdfPropertyStoreCreateIfMissing:
            Request->CreateIfMissing = TRUE;
            break;

        case UMINT::WdfPropertyStoreCreateVolatile:
            Request->CreateIfMissing = TRUE;
            Request->CreateVolatile = TRUE;
            break;

        default:
            Result = E_INVALIDARG;
            goto Exit;
    }

    if (Name != NULL)
        CopyMemory(Request->Strings, Name, NameCch * sizeof(WCHAR));
    if (SubPath != NULL)
        CopyMemory(Request->Strings + NameCch, SubPath, SubPathCch * sizeof(WCHAR));

    ZeroMemory(&Reply, sizeof(Reply));
    Result = HostSendToControl(m_Stack->ControlHandles[0],
                               IOCTL_WUDF_OPEN_REGISTRY_KEY,
                               Request,
                               (ULONG)RequestCb,
                               &Reply,
                               sizeof(Reply));
    if (SUCCEEDED(Result))
    {
        *Key = (HKEY)Reply.Key;
        if (Disposition != NULL)
            *Disposition = (UMINT::WDF_PROPERTY_STORE_DISPOSITION)Reply.Disposition;
    }
    else
    {
        HOST_TRACE("WUDFHost: registry root %d %S for %S: 0x%lx\n",
                   Root->RootClass,
                   (Name != NULL) ? Name : L"",
                   m_Stack->InstanceId,
                   Result);
    }

Exit:
    delete[] (PUCHAR)Request;
    delete[] (PUCHAR)Interface;
    return Result;
}

/* Until a driver answers GetPreferredTransferMode the stack keeps deferred buffered I/O */
VOID STDMETHODCALLTYPE
HostStackObject::GetDeviceStackPreferredTransferMode(
    _Out_ UMINT::WDF_DEVICE_IO_BUFFER_RETRIEVAL *RetrievalMode,
    _Out_ UMINT::WDF_DEVICE_IO_TYPE *ReadWritePreference,
    _Out_ UMINT::WDF_DEVICE_IO_TYPE *IoctlPreference)
{
    *RetrievalMode = UMINT::WdfDeviceIoBufferRetrievalDeferred;
    *ReadWritePreference = UMINT::WdfDeviceIoBuffered;
    *IoctlPreference = UMINT::WdfDeviceIoBuffered;
}

HRESULT STDMETHODCALLTYPE
HostStackObject::GetStackCapabilities(
    _Out_ PSTACK_DEVICE_CAPABILITIES Capabilities)
{
    WUDFMESSAGE_GET_STACK_CAPS_REPLY Reply = {};
    HRESULT Result;

    if (!Capabilities)
        return E_POINTER;

    Result = HostSendToControl(m_Stack->ControlHandles[0],
                               IOCTL_WUDF_GET_STACK_CAPABILITIES,
                               NULL,
                               0,
                               &Reply,
                               sizeof(Reply));
    if (SUCCEEDED(Result))
        *Capabilities = Reply.caps;
    return Result;
}

VOID STDMETHODCALLTYPE
HostStackObject::SetD3ColdSupport(
    _In_ BOOLEAN Enable)
{
    UNREFERENCED_PARAMETER(Enable);
}

BOOL STDMETHODCALLTYPE
HostStackObject::InitializeUsbSS(VOID)
{
    return FALSE;
}

VOID STDMETHODCALLTYPE
HostStackObject::SubmitUsbIdleNotification(
    _In_ PUSB_IDLE_CALLBACK_INFO CallbackInfo,
    _In_ PFN_WUDF_COMPLETION_ROUTINE Completion,
    _In_opt_ PVOID Context)
{
    UNREFERENCED_PARAMETER(CallbackInfo);
    UNREFERENCED_PARAMETER(Completion);
    UNREFERENCED_PARAMETER(Context);
    HostStackNotImplemented("SubmitUsbIdleNotification");
}

VOID STDMETHODCALLTYPE
HostStackObject::CancelUsbSS(VOID)
{
}

VOID STDMETHODCALLTYPE
HostStackObject::SignalUsbSSCallbackProcessingComplete(VOID)
{
}

BOOL STDMETHODCALLTYPE
HostStackObject::UpdateIdleWakeWmiInstance(
    _In_ WmiIdleWakeInstanceUpdate Update)
{
    UNREFERENCED_PARAMETER(Update);
    return FALSE;
}

HKEY STDMETHODCALLTYPE
HostStackObject::GetDeviceRegistryKey(VOID)
{
    return m_Stack->PdoKey;
}

IWudfDevice * STDMETHODCALLTYPE
HostStackObject::GetPPO(VOID)
{
    return m_PPO;
}

VOID STDMETHODCALLTYPE
HostStackObject::SetPPO(
    _In_opt_ IWudfDevice *Device)
{
    m_PPO = Device;
}

HRESULT STDMETHODCALLTYPE
HostStackObject::RegisterTargetDeviceNotification(
    _In_ IWudfTargetCallbackDeviceChange *Callback,
    _In_ HANDLE Target,
    _Out_ PULONG64 Context)
{
    UNREFERENCED_PARAMETER(Callback);
    UNREFERENCED_PARAMETER(Target);

    *Context = 0;
    return HostStackNotImplemented("RegisterTargetDeviceNotification");
}

HRESULT STDMETHODCALLTYPE
HostStackObject::UnregisterTargetDeviceNotification(
    _In_ ULONG64 Context)
{
    UNREFERENCED_PARAMETER(Context);
    return S_OK;
}

ULONG64 STDMETHODCALLTYPE
HostStackObject::GetNextRemoteInterfaceID(VOID)
{
    static LONG64 NextId;

    return (ULONG64)InterlockedIncrement64(&NextId);
}

HRESULT STDMETHODCALLTYPE
HostStackObject::CreateRemoteDispatcher(
    _Out_ IWudfIoDispatcher **IoDispatcher,
    _Out_ IWudfRemoteDispatcher **RemoteDispatcher)
{
    *IoDispatcher = NULL;
    *RemoteDispatcher = NULL;
    return HostStackNotImplemented("CreateRemoteDispatcher");
}

PUMDF_VERSION_DATA STDMETHODCALLTYPE
HostStackObject::GetMinDriverVersion(VOID)
{
    return &m_MinDriverVersion;
}

BOOL STDMETHODCALLTYPE
HostStackObject::ShouldPreserveIrpCompletionStatusCompatibility(VOID)
{
    return FALSE;
}

BOOL STDMETHODCALLTYPE
HostStackObject::IsNullFileObjectSupportEnabled(VOID)
{
    return FALSE;
}

HRESULT STDMETHODCALLTYPE
HostStackObject::MapIoSpace(
    _In_ PHYSICAL_ADDRESS PhysicalAddress,
    _In_ SIZE_T NumberOfBytes,
    _In_ MEMORY_CACHING_TYPE CacheType,
    _Out_ PVOID *PseudoBaseAddress,
    _Out_ PVOID *UsermodeBaseAddress)
{
    UNREFERENCED_PARAMETER(PhysicalAddress);
    UNREFERENCED_PARAMETER(NumberOfBytes);
    UNREFERENCED_PARAMETER(CacheType);

    *PseudoBaseAddress = NULL;
    *UsermodeBaseAddress = NULL;
    return HostStackNotImplemented("MapIoSpace");
}

VOID STDMETHODCALLTYPE
HostStackObject::UnmapIoSpace(
    _In_ PVOID PseudoBaseAddress,
    _In_ SIZE_T NumberOfBytes)
{
    UNREFERENCED_PARAMETER(PseudoBaseAddress);
    UNREFERENCED_PARAMETER(NumberOfBytes);
}

VOID STDMETHODCALLTYPE
HostStackObject::ReadFromHardware(
    _In_ UMINT::WDF_DEVICE_HWACCESS_TARGET_TYPE Type,
    _In_ UMINT::WDF_DEVICE_HWACCESS_TARGET_SIZE Size,
    _In_ PVOID Register,
    _Out_opt_ PULONG64 Value,
    _Out_opt_ PVOID Buffer,
    _In_ ULONG Count)
{
    UNREFERENCED_PARAMETER(Type);
    UNREFERENCED_PARAMETER(Size);
    UNREFERENCED_PARAMETER(Register);
    UNREFERENCED_PARAMETER(Buffer);
    UNREFERENCED_PARAMETER(Count);

    if (Value != NULL)
        *Value = 0;
    HostStackNotImplemented("ReadFromHardware");
}

VOID STDMETHODCALLTYPE
HostStackObject::WriteToHardware(
    _In_ UMINT::WDF_DEVICE_HWACCESS_TARGET_TYPE Type,
    _In_ UMINT::WDF_DEVICE_HWACCESS_TARGET_SIZE Size,
    _In_ PVOID Register,
    _In_ ULONG64 Value,
    _In_opt_ PVOID Buffer,
    _In_ ULONG Count)
{
    UNREFERENCED_PARAMETER(Type);
    UNREFERENCED_PARAMETER(Size);
    UNREFERENCED_PARAMETER(Register);
    UNREFERENCED_PARAMETER(Value);
    UNREFERENCED_PARAMETER(Buffer);
    UNREFERENCED_PARAMETER(Count);
    HostStackNotImplemented("WriteToHardware");
}

HRESULT STDMETHODCALLTYPE
HostStackObject::InitializeInterrupt(
    _In_ WUDF_INTERRUPT_CONTEXT InterruptContext,
    _In_ HANDLE Event,
    _In_ CM_SHARE_DISPOSITION ShareVector,
    _Out_ RD_INTERRUPT_CONTEXT *RdInterruptContext)
{
    UNREFERENCED_PARAMETER(InterruptContext);
    UNREFERENCED_PARAMETER(Event);
    UNREFERENCED_PARAMETER(ShareVector);

    ZeroMemory(RdInterruptContext, sizeof(*RdInterruptContext));
    return HostStackNotImplemented("InitializeInterrupt");
}

HRESULT STDMETHODCALLTYPE
HostStackObject::ControlInterrupt(
    _In_ RD_INTERRUPT_CONTEXT RdInterruptContext,
    _In_ InterruptControlType ControlType)
{
    UNREFERENCED_PARAMETER(RdInterruptContext);
    UNREFERENCED_PARAMETER(ControlType);
    return HostStackNotImplemented("ControlInterrupt");
}

HRESULT STDMETHODCALLTYPE
HostStackObject::AssignInterruptResources(
    _In_ RD_INTERRUPT_CONTEXT RdInterruptContext,
    _In_ PCM_PARTIAL_RESOURCE_DESCRIPTOR Raw,
    _In_ PCM_PARTIAL_RESOURCE_DESCRIPTOR Translated,
    _In_ PWDF_INTERRUPT_INFO InterruptInfo,
    _In_ BOOLEAN PassiveHandling)
{
    UNREFERENCED_PARAMETER(RdInterruptContext);
    UNREFERENCED_PARAMETER(Raw);
    UNREFERENCED_PARAMETER(Translated);
    UNREFERENCED_PARAMETER(InterruptInfo);
    UNREFERENCED_PARAMETER(PassiveHandling);
    return HostStackNotImplemented("AssignInterruptResources");
}

HRESULT STDMETHODCALLTYPE
HostStackObject::AcknowledgeInterrupt(
    _In_ RD_INTERRUPT_CONTEXT RdInterruptContext,
    _In_ BOOLEAN Claimed)
{
    UNREFERENCED_PARAMETER(RdInterruptContext);
    UNREFERENCED_PARAMETER(Claimed);
    return HostStackNotImplemented("AcknowledgeInterrupt");
}

HRESULT STDMETHODCALLTYPE
HostStackObject::SetInterruptPolicy(
    _In_ RD_INTERRUPT_CONTEXT RdInterruptContext,
    _In_ WDF_INTERRUPT_POLICY Policy,
    _In_ WDF_INTERRUPT_PRIORITY Priority,
    _In_ PGROUP_AFFINITY TargetProcessorSet)
{
    UNREFERENCED_PARAMETER(RdInterruptContext);
    UNREFERENCED_PARAMETER(Policy);
    UNREFERENCED_PARAMETER(Priority);
    UNREFERENCED_PARAMETER(TargetProcessorSet);
    return HostStackNotImplemented("SetInterruptPolicy");
}

/**
 * @brief Fills the parts of a unified property request every call shares.
 */
static
HRESULT
HostPrepareUnifiedProperty(
    _In_ UMINT::PWDF_PROPERTY_STORE_ROOT Root,
    _In_ const DEVPROPKEY *PropertyKey,
    _In_ LCID Lcid,
    _In_ ULONG Flags,
    _Out_ PWUDF_UNIFIED_PROPERTY_REQUEST Request)
{
    ZeroMemory(Request, sizeof(*Request));

    if (Root == NULL)
        return E_INVALIDARG;

    Request->RootClass = (ULONG)Root->RootClass;
    Request->PropertySet = PropertyKey->fmtid;
    Request->PropertyId = PropertyKey->pid;
    Request->Lcid = Lcid;
    Request->Flags = Flags;

    if (Root->RootClass != UMINT::WdfPropertyStoreRootClassDeviceInterfaceKey)
        return S_OK;

    return HostBuildInterfaceStoreParameters(Root, &Request->InterfaceParameters, &Request->InterfaceParametersCb);
}

/**
 * @brief Writes a property of the device or one of its interfaces through the reflector;
 * the host account can't write devnode properties itself.
 */
HRESULT STDMETHODCALLTYPE
HostStackObject::SetUnifiedPropertyData(
    _In_ UMINT::PWDF_PROPERTY_STORE_ROOT Root,
    _In_ const DEVPROPKEY *PropertyKey,
    _In_ LCID Lcid,
    _In_ ULONG Flags,
    _In_ DEVPROPTYPE Type,
    _In_ ULONG BufferCb,
    _In_opt_ PVOID Buffer)
{
    PWUDF_SET_UNIFIED_PROPERTY_REQUEST Request;
    ULONG RequestCb;
    HRESULT Result;

    if (BufferCb > ULONG_MAX - FIELD_OFFSET(WUDF_SET_UNIFIED_PROPERTY_REQUEST, Data))
        return HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);

    RequestCb = FIELD_OFFSET(WUDF_SET_UNIFIED_PROPERTY_REQUEST, Data) + BufferCb;
    Request = (PWUDF_SET_UNIFIED_PROPERTY_REQUEST)new UCHAR[RequestCb];
    if (Request == NULL)
        return E_OUTOFMEMORY;

    ZeroMemory(Request, RequestCb);
    Result = HostPrepareUnifiedProperty(Root, PropertyKey, Lcid, Flags, &Request->Header);
    if (SUCCEEDED(Result))
    {
        Request->Header.PropertyType = Type;
        Request->DataCb = BufferCb;
        if (BufferCb != 0 && Buffer != NULL)
            CopyMemory(Request->Data, Buffer, BufferCb);

        Result = HostSendToControl(m_Stack->ControlHandles[0], IOCTL_WUDF_UNIFIED_PROPERTY_SET, Request, RequestCb, NULL, 0);
        if (FAILED(Result))
            HOST_TRACE("WUDFHost: setting a property of %S failed (0x%lx)\n", m_Stack->InstanceId, Result);
    }

    delete[] (PUCHAR)Request->Header.InterfaceParameters;
    delete[] (PUCHAR)Request;
    return Result;
}

/**
 * @brief Reads a property of the device or one of its interfaces through the reflector.
 * A buffer too small returns ERROR_INSUFFICIENT_BUFFER with the size it needs.
 */
HRESULT STDMETHODCALLTYPE
HostStackObject::GetUnifiedPropertyData(
    _In_ UMINT::PWDF_PROPERTY_STORE_ROOT Root,
    _In_ const DEVPROPKEY *PropertyKey,
    _In_ LCID Lcid,
    _In_ ULONG Flags,
    _In_ ULONG BufferCb,
    _Out_ DEVPROPTYPE *Type,
    _Out_ PULONG RequiredCb,
    _Out_opt_ PVOID Buffer)
{
    WUDF_UNIFIED_PROPERTY_REQUEST Request;
    PWUDF_GET_UNIFIED_PROPERTY_REPLY Reply = NULL;
    ULONG ReplyCb;
    HRESULT Result;

    Result = HostPrepareUnifiedProperty(Root, PropertyKey, Lcid, Flags, &Request);
    if (FAILED(Result))
        goto Exit;

    if (BufferCb > ULONG_MAX - FIELD_OFFSET(WUDF_GET_UNIFIED_PROPERTY_REPLY, Data))
    {
        Result = HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
        goto Exit;
    }

    Request.BufferCb = BufferCb;
    ReplyCb = FIELD_OFFSET(WUDF_GET_UNIFIED_PROPERTY_REPLY, Data) + BufferCb;
    Reply = (PWUDF_GET_UNIFIED_PROPERTY_REPLY)new UCHAR[ReplyCb];
    if (Reply == NULL)
    {
        Result = E_OUTOFMEMORY;
        goto Exit;
    }

    ZeroMemory(Reply, ReplyCb);
    Result = HostSendToControl(m_Stack->ControlHandles[0], IOCTL_WUDF_UNIFIED_PROPERTY_GET, &Request, sizeof(Request), Reply, ReplyCb);
    if (SUCCEEDED(Result))
    {
        *Type = Reply->PropertyType;
        *RequiredCb = Reply->RequiredCb;
        if (Reply->RequiredCb != 0 && Buffer != NULL)
            CopyMemory(Buffer, Reply->Data, Reply->RequiredCb);
    }
    else if (Result == HRESULT_FROM_WIN32(ERROR_MORE_DATA))
    {
        *RequiredCb = Reply->RequiredCb;
        Result = HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
    }

Exit:
    delete[] (PUCHAR)Request.InterfaceParameters;
    delete[] (PUCHAR)Reply;
    return Result;
}

VOID STDMETHODCALLTYPE
HostStackObject::SetHidInterfaceSupport(VOID)
{
    HostStackNotImplemented("SetHidInterfaceSupport");
}

HRESULT STDMETHODCALLTYPE
HostStackObject::HidNotifyPresence(
    _In_ BOOLEAN IsPresent)
{
    UNREFERENCED_PARAMETER(IsPresent);
    return HostStackNotImplemented("HidNotifyPresence");
}

VOID STDMETHODCALLTYPE
HostStackObject::GetPdoProperties(
    _Out_opt_ PCWSTR *DeviceInstanceId,
    _Out_opt_ PCWSTR *HardwareIds,
    _Out_opt_ PCWSTR *CompatibleIds,
    _Out_opt_ PCWSTR *DriverKeyName)
{
    if (DeviceInstanceId != NULL)
        *DeviceInstanceId = m_Stack->InstanceId;
    if (HardwareIds != NULL)
        *HardwareIds = m_HardwareIds;
    if (CompatibleIds != NULL)
        *CompatibleIds = m_CompatibleIds;
    if (DriverKeyName != NULL)
        *DriverKeyName = m_DriverKeyName;
}

HRESULT STDMETHODCALLTYPE
HostStackObject::GetInterfaceSymbolicLink(
    _In_ LPCGUID InterfaceGuid,
    _In_opt_ PCWSTR ReferenceString,
    _Out_ PCWSTR *SymbolicLink)
{
    PUCHAR Message;
    ULONG MessageCb;
    PUCHAR Reply = NULL;
    ULONG NeededCb = 0;
    PWSTR Link;
    HRESULT Result;

    *SymbolicLink = NULL;

    Result = HostBuildInterfaceMessage(InterfaceGuid, ReferenceString, &Message, &MessageCb);
    if (FAILED(Result))
        return Result;

    /* The first round only learns the size of the name */
    Result = HostSendToControl(m_Stack->ControlHandles[0],
                               IOCTL_WUDF_GET_DEVICE_INTERFACE_SYMBOLIC_LINK,
                               Message,
                               MessageCb,
                               &NeededCb,
                               sizeof(NeededCb));
    if (HRESULT_CODE(Result) != ERROR_MORE_DATA)
    {
        if (SUCCEEDED(Result))
            Result = E_UNEXPECTED;
        goto Exit;
    }

    ((PWUDFMESSAGE_GET_DEVICE_INTERFACE_SYMBOLIC_LINK2)Message)->SymbolicLinkSizeCb = NeededCb;

    Reply = new UCHAR[sizeof(ULONG) + NeededCb];
    if (Reply == NULL)
    {
        Result = E_OUTOFMEMORY;
        goto Exit;
    }

    Result = HostSendToControl(m_Stack->ControlHandles[0],
                               IOCTL_WUDF_GET_DEVICE_INTERFACE_SYMBOLIC_LINK,
                               Message,
                               MessageCb,
                               Reply,
                               sizeof(ULONG) + NeededCb);
    if (FAILED(Result))
        goto Exit;

    /* The framework keeps the name and frees it from the process heap */
    NeededCb = *(PULONG)Reply;
    Link = (PWSTR)HeapAlloc(GetProcessHeap(), 0, NeededCb);
    if (Link == NULL)
    {
        Result = E_OUTOFMEMORY;
        goto Exit;
    }

    CopyMemory(Link, Reply + sizeof(ULONG), NeededCb);
    *SymbolicLink = Link;

    HOST_TRACE("WUDFHost: interface of %S is %S\n", m_Stack->InstanceId, Link);

Exit:
    delete[] Reply;
    delete[] Message;
    return Result;
}

/* Power framework requests have no reflector path yet; the device stays powered */
HRESULT STDMETHODCALLTYPE
HostStackObject::PoFxRegisterDevice(
    _In_ ULONG64 DeviceFlags,
    _In_ BOOLEAN DirectedPowerTransitionEnabled)
{
    UNREFERENCED_PARAMETER(DeviceFlags);
    UNREFERENCED_PARAMETER(DirectedPowerTransitionEnabled);
    return HostStackNotImplemented("PoFxRegisterDevice");
}

VOID STDMETHODCALLTYPE
HostStackObject::PoFxUnregisterDevice(VOID)
{
}

VOID STDMETHODCALLTYPE
HostStackObject::PoFxStartDevicePowerManagement(VOID)
{
}

VOID STDMETHODCALLTYPE
HostStackObject::PoFxIdleComponent(VOID)
{
}

VOID STDMETHODCALLTYPE
HostStackObject::PoFxActivateComponent(VOID)
{
}

VOID STDMETHODCALLTYPE
HostStackObject::PoFxCompleteDevicePowerNotRequired(VOID)
{
}

VOID STDMETHODCALLTYPE
HostStackObject::PoFxReportDevicePoweredOn(VOID)
{
}

VOID STDMETHODCALLTYPE
HostStackObject::PoFxSetDeviceIdleTimeout(
    _In_ ULONG64 IdleTimeout)
{
    UNREFERENCED_PARAMETER(IdleTimeout);
}

VOID STDMETHODCALLTYPE
HostStackObject::PoFxSimulateDevicePowerRequiredInReflector(VOID)
{
}

/* No in flight recorder memory; the framework then runs without its log */
HRESULT STDMETHODCALLTYPE
HostStackObject::AllocateIfrMemory(
    _In_ PCWSTR ServiceName,
    _In_ ULONG BufferSizeInPages,
    _In_ BOOL IsDriverIfr,
    _In_ BOOL ReuseExisting,
    _Out_ PVOID *Buffer,
    _Out_ PULONG BufferCb)
{
    UNREFERENCED_PARAMETER(ServiceName);
    UNREFERENCED_PARAMETER(BufferSizeInPages);
    UNREFERENCED_PARAMETER(IsDriverIfr);
    UNREFERENCED_PARAMETER(ReuseExisting);

    *Buffer = NULL;
    *BufferCb = 0;
    return E_NOTIMPL;
}

HRESULT STDMETHODCALLTYPE
HostStackObject::OpenUSBCommunicationChannel(
    _In_ IWudfDevice *Device,
    _In_ IWudfDevice *RelatedDevice,
    _Out_ IWudfFile **File)
{
    UNREFERENCED_PARAMETER(Device);
    UNREFERENCED_PARAMETER(RelatedDevice);

    *File = NULL;
    return HostStackNotImplemented("OpenUSBCommunicationChannel");
}

HRESULT STDMETHODCALLTYPE
HostStackObject::UpdateProcessKeepAliveCount(
    _In_ IWudfFile *File,
    _In_ BOOL Increment)
{
    UNREFERENCED_PARAMETER(File);
    UNREFERENCED_PARAMETER(Increment);
    return HostStackNotImplemented("UpdateProcessKeepAliveCount");
}

HRESULT STDMETHODCALLTYPE
HostStackObject::ReenumerateSelf(VOID)
{
    return HostStackNotImplemented("ReenumerateSelf");
}

HRESULT STDMETHODCALLTYPE
HostStackObject::CreateDevice2(
    _In_ ULONG DriverId,
    _In_ IFxMessageDispatch *Dispatch,
    _In_ ULONG DeviceExtensionSize,
    _Out_ IWudfDevice2 **Device)
{
    HostDeviceObject *Created;
    HRESULT Result;

    *Device = NULL;

    if (Dispatch == NULL)
        return E_INVALIDARG;

    Created = new HostDeviceObject(this, DriverId, Dispatch);
    if (Created == NULL)
        return E_OUTOFMEMORY;

    Result = Created->AllocateExtension(DeviceExtensionSize);
    if (FAILED(Result))
    {
        Created->Release();
        return Result;
    }

    *Device = Created;
    return S_OK;
}

HRESULT STDMETHODCALLTYPE
HostStackObject::ConnectInterrupt(
    _In_ RD_INTERRUPT_CONTEXT RdInterruptContext,
    _Out_ PBOOLEAN IsConnectingOrConnected)
{
    UNREFERENCED_PARAMETER(RdInterruptContext);

    *IsConnectingOrConnected = FALSE;
    return HostStackNotImplemented("ConnectInterrupt");
}

/**
 * @brief Asks the reflector for a state directory; it creates the directory and returns its DOS path.
 * The caller frees the path with HeapFree on the process heap.
 */
static
HRESULT
HostQueryDirectory(
    _In_ HANDLE Control,
    _In_reads_bytes_(RequestCb) PWUDFMESSAGE_GET_DIRECTORY_PATH Request,
    _In_ ULONG RequestCb,
    _Out_ PCWSTR *Directory)
{
    PWUDFMESSAGE_GET_DIRECTORY_PATH_REPLY Reply = NULL;
    ULONG NeededCb = 0;
    ULONG ReplyCb;
    PWSTR Path;
    HRESULT Result;

    *Directory = NULL;

    /* The first round only learns the size; anything but a short buffer is unexpected */
    Result = HostSendToControl(Control, IOCTL_WUDF_GET_DIRECTORY_PATH, Request, RequestCb, &NeededCb, sizeof(NeededCb));
    if (Result != HRESULT_FROM_WIN32(ERROR_MORE_DATA) || NeededCb == 0)
    {
        HOST_TRACE("WUDFHost: directory type %u size query returned 0x%lx\n", Request->Type, Result);
        return E_UNEXPECTED;
    }

    ReplyCb = NeededCb + FIELD_OFFSET(WUDFMESSAGE_GET_DIRECTORY_PATH_REPLY, DirectoryPath);
    Reply = (PWUDFMESSAGE_GET_DIRECTORY_PATH_REPLY)new UCHAR[ReplyCb];
    if (Reply == NULL)
        return E_OUTOFMEMORY;

    Result = HostSendToControl(Control, IOCTL_WUDF_GET_DIRECTORY_PATH, Request, RequestCb, Reply, ReplyCb);
    if (SUCCEEDED(Result))
    {
        Path = (PWSTR)HeapAlloc(GetProcessHeap(), 0, Reply->DirectoryPathSizeRequiredCb);
        if (Path != NULL)
        {
            CopyMemory(Path, Reply->DirectoryPath, Reply->DirectoryPathSizeRequiredCb);
            *Directory = Path;
        }
        else
        {
            Result = E_OUTOFMEMORY;
        }
    }

    delete[] (PUCHAR)Reply;
    return Result;
}

HRESULT STDMETHODCALLTYPE
HostStackObject::GetDeviceDirectory(
    _Out_ PCWSTR *Directory)
{
    UCHAR Request[sizeof(WUDFMESSAGE_GET_DIRECTORY_PATH)];

    ZeroMemory(Request, sizeof(Request));
    ((PWUDFMESSAGE_GET_DIRECTORY_PATH)Request)->Type = WudfGetDirectoryTypeDeviceData;
    return HostQueryDirectory(m_Stack->ControlHandles[0],
                              (PWUDFMESSAGE_GET_DIRECTORY_PATH)Request,
                              sizeof(Request),
                              Directory);
}

HRESULT STDMETHODCALLTYPE
HostStackObject::GetDriverDataDirectory(
    _In_ PCWSTR ServiceName,
    _Out_ PCWSTR *Directory)
{
    PWUDFMESSAGE_GET_DIRECTORY_PATH Request;
    size_t NameCch;
    ULONG RequestCb;
    HRESULT Result;

    *Directory = NULL;

    if (FAILED(StringCchLengthW(ServiceName, STRSAFE_MAX_CCH, &NameCch)))
        return E_INVALIDARG;
    NameCch++;

    RequestCb = (ULONG)(FIELD_OFFSET(WUDFMESSAGE_GET_DIRECTORY_PATH, DriverData.ServiceName) + NameCch * sizeof(WCHAR));
    Request = (PWUDFMESSAGE_GET_DIRECTORY_PATH)new UCHAR[RequestCb];
    if (Request == NULL)
        return E_OUTOFMEMORY;

    ZeroMemory(Request, RequestCb);
    Request->Type = WudfGetDirectoryTypeDriverData;
    Request->DriverData.ServiceNameLengthCch = (ULONG)NameCch;
    CopyMemory(Request->DriverData.ServiceName, ServiceName, NameCch * sizeof(WCHAR));

    Result = HostQueryDirectory(m_Stack->ControlHandles[0], Request, RequestCb, Directory);
    if (FAILED(Result))
        HOST_TRACE("WUDFHost: data directory of %S: 0x%lx\n", ServiceName, Result);

    delete[] (PUCHAR)Request;
    return Result;
}

VOID STDMETHODCALLTYPE
HostStackObject::PoFxCompleteDirectedPowerDown(VOID)
{
}

HRESULT STDMETHODCALLTYPE
HostStackObject::DmaAction(
    _In_ PDMA_INPUT_PARAMS Input,
    _Out_ PDMA_OUTPUT_PARAMS Output)
{
    UNREFERENCED_PARAMETER(Input);
    UNREFERENCED_PARAMETER(Output);
    return HostStackNotImplemented("DmaAction");
}

VOID STDMETHODCALLTYPE
HostStackObject::SetAlignmentRequirement(
    _In_ ULONG AlignmentRequirement)
{
    m_AlignmentRequirement = AlignmentRequirement;
}

ULONG STDMETHODCALLTYPE
HostStackObject::GetAlignmentRequirement(VOID)
{
    return m_AlignmentRequirement;
}

HRESULT STDMETHODCALLTYPE
HostStackObject::QueryForInterface(
    _In_ ULONG InterfaceType,
    _In_opt_ PVOID InterfaceSpecificData,
    _In_ ULONG InterfaceSize,
    _Inout_ struct _INTERFACE *Interface)
{
    UNREFERENCED_PARAMETER(InterfaceType);
    UNREFERENCED_PARAMETER(InterfaceSpecificData);
    UNREFERENCED_PARAMETER(InterfaceSize);
    UNREFERENCED_PARAMETER(Interface);
    return HostStackNotImplemented("QueryForInterface");
}
