/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Host IRP objects the framework drives through IWudfIrp
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define HOST_IRP_DRIVER_CONTEXTS 4

/* One stack location; index 0 stands for the kernel stack below the host */
typedef struct _HOST_IRP_LOCATION
{
    IWudfDevice *Device;
    PFN_WUDF_COMPLETION_ROUTINE Routine;
    PVOID Context;
    BOOLEAN Pending;
} HOST_IRP_LOCATION, *PHOST_IRP_LOCATION;

class HostIrpCore;

/* List link that finds its IRP without offsetof on a class with a vtable */
typedef struct _HOST_IRP_LINK
{
    LIST_ENTRY Entry;
    HostIrpCore *Owner;
} HOST_IRP_LINK, *PHOST_IRP_LINK;

NTSTATUS
NTAPI
HostNtStatusFromHr(
    _In_ HRESULT Result);

/* Stack location walk, status and reply target shared by every host IRP */
class HostIrpCore
{
public:
    ULONG
    Reference(VOID);

    ULONG
    Dereference(VOID);

    virtual IWudfIrp *
    Self(VOID) = 0;

    /* WudfMsg_IRP_Completion: the kernel stack below the host finished the request */
    virtual VOID
    OnLowerCompletion(
        _In_ PHOST_LPC_REQUEST Request,
        _In_ const WUDFMESSAGE_IRP_COMPLETION *Done) = 0;

    VOID
    InsertInTable(VOID);

    VOID
    RemoveFromTable(VOID);

    PLIST_ENTRY
    QueueEntry(VOID)
    {
        return &m_QueueLink.Entry;
    }

    /* The reflector's id of the request, zero for requests made in the host */
    ULONG64
    RequestId(VOID)
    {
        return m_RequestId;
    }

    /* WudfMsg_Cancel: the reflector wants the request back */
    BOOL
    CancelFromKernel(VOID)
    {
        return CoreCancel();
    }

protected:
    HostIrpCore();
    virtual ~HostIrpCore();

    HRESULT
    InitializeCore(
        _In_ HostStackObject *Stack,
        _In_opt_ IWudfDevice *Owner,
        _In_ ULONG StackSize,
        _In_opt_ IUMDFLPCPortInterface *Port,
        _In_ ULONG MessageId,
        _In_opt_ PPORT_MESSAGE PortMessage);

    /* The IRP reached a host device */
    virtual VOID
    DispatchToDevice(
        _In_ IWudfDevice *Device) = 0;

    /* The bottom host device sent the IRP on */
    virtual VOID
    LeaveHost(VOID) = 0;

    /* The completion walk reached the top */
    virtual VOID
    ReplyCompleted(VOID) = 0;

    virtual VOID
    CopyLocationParameters(
        _In_ ULONG From,
        _In_ ULONG To)
    {
        UNREFERENCED_PARAMETER(From);
        UNREFERENCED_PARAMETER(To);
    }

    virtual VOID
    ClearLocationParameters(
        _In_ ULONG Index)
    {
        UNREFERENCED_PARAMETER(Index);
    }

    BOOLEAN
    HasCompletionRoutines(VOID);

    VOID
    SetCompletionTarget(
        _In_ IUMDFLPCPortInterface *Port,
        _In_ ULONG MessageId);

    VOID
    SendReply(
        _In_reads_bytes_(BodyCb) PVOID Body,
        _In_ ULONG BodyCb);

    VOID
    CoreForward(VOID);

    VOID
    CoreForwardEx(
        _In_opt_ IWudfDevice *Device);

    VOID
    CoreComplete(VOID);

    VOID
    CoreSetCompletionRoutine(
        _In_opt_ PFN_WUDF_COMPLETION_ROUTINE Routine,
        _In_opt_ PVOID Context);

    VOID
    CoreCopyToNext(VOID);

    VOID
    CoreSkip(VOID);

    VOID
    CoreSetNext(VOID);

    VOID
    CoreClearNext(VOID);

    VOID
    CoreMarkPending(VOID);

    PFN_WUDF_CANCEL_ROUTINE
    CoreSetCancelRoutine(
        _In_opt_ PFN_WUDF_CANCEL_ROUTINE Routine);

    BOOL
    CoreCancel(VOID);

    HRESULT
    CoreImpersonate(
        _In_ SECURITY_IMPERSONATION_LEVEL Level);

    VOID
    CoreSetStatus(
        _In_ NTSTATUS Status)
    {
        m_StatusHr = (Status == STATUS_SUCCESS) ? S_OK : (HRESULT)(Status | FACILITY_NT_BIT);
    }

    NTSTATUS
    CoreGetStatus(VOID)
    {
        return HostNtStatusFromHr(m_StatusHr);
    }

    LONG m_References;
    HOST_IRP_LINK m_TableLink;
    HOST_IRP_LINK m_QueueLink;
    BOOLEAN m_InTable;
    HostStackObject *m_Stack;
    IWudfDevice *m_Owner;
    IWudfDevice *m_CurrentDevice;
    PHOST_IRP_LOCATION m_Locations;
    ULONG m_LocationCount;
    ULONG m_Current;
    HRESULT m_StatusHr;
    ULONG_PTR m_Information;
    BOOLEAN m_PendingReturned;
    BOOLEAN m_Canceled;
    BOOLEAN m_CompletionPass;
    BOOLEAN m_CanImpersonate;
    PFN_WUDF_CANCEL_ROUTINE m_CancelRoutine;
    PVOID m_CsqContext;
    PVOID m_DriverContext[HOST_IRP_DRIVER_CONTEXTS];
    ULONG64 m_Id;
    ULONG64 m_RequestId;
    ULONG m_RequestorProcessId;
    IUMDFLPCPortInterface *m_Port;
    ULONG m_MessageId;
    IUMDFLPCPortInterface *m_CompletionPort;
    ULONG m_CompletionMessageId;
    PORT_MESSAGE m_PortMessage;
    BOOLEAN m_HavePortMessage;
};

/* IWudfIrp for any interface derived from it */
template <class Interface>
class HostIrpT : public Interface, public HostIrpCore
{
public:
    IWudfIrp *
    Self(VOID) override
    {
        return static_cast<Interface *>(this);
    }

    ULONG STDMETHODCALLTYPE
    AddRef(VOID) override
    {
        return Reference();
    }

    ULONG STDMETHODCALLTYPE
    Release(VOID) override
    {
        return Dereference();
    }

    VOID STDMETHODCALLTYPE
    CompleteRequest(VOID) override
    {
        CoreComplete();
    }

    VOID STDMETHODCALLTYPE
    Complete(
        _In_ HRESULT Status,
        _In_ ULONG_PTR Information) override
    {
        m_StatusHr = Status;
        m_Information = Information;
        CoreComplete();
    }

    VOID STDMETHODCALLTYPE
    Forward(VOID) override
    {
        CoreForward();
    }

    VOID STDMETHODCALLTYPE
    ForwardEx(
        _In_ IWudfDevice *Device) override
    {
        CoreForwardEx(Device);
    }

    VOID STDMETHODCALLTYPE
    SetCompletionRoutine(
        _In_ PFN_WUDF_COMPLETION_ROUTINE Routine,
        _In_opt_ PVOID Context) override
    {
        CoreSetCompletionRoutine(Routine, Context);
    }

    VOID STDMETHODCALLTYPE
    CopyCurrentIrpStackLocationToNext(VOID) override
    {
        CoreCopyToNext();
    }

    VOID STDMETHODCALLTYPE
    SkipCurrentIrpStackLocation(VOID) override
    {
        CoreSkip();
    }

    VOID STDMETHODCALLTYPE
    SetCsqContext(
        _In_opt_ PVOID Context) override
    {
        m_CsqContext = Context;
    }

    PVOID STDMETHODCALLTYPE
    GetCsqContext(VOID) override
    {
        return m_CsqContext;
    }

    VOID STDMETHODCALLTYPE
    SetNextIrpStackLocation(VOID) override
    {
        CoreSetNext();
    }

    VOID STDMETHODCALLTYPE
    SetStatus(
        _In_ NTSTATUS Status) override
    {
        CoreSetStatus(Status);
    }

    NTSTATUS STDMETHODCALLTYPE
    GetStatus(VOID) override
    {
        return CoreGetStatus();
    }

    VOID STDMETHODCALLTYPE
    SetStatusHr(
        _In_ HRESULT Status) override
    {
        m_StatusHr = Status;
    }

    HRESULT STDMETHODCALLTYPE
    GetStatusHr(VOID) override
    {
        return m_StatusHr;
    }

    VOID STDMETHODCALLTYPE
    SetInformation(
        _In_ ULONG_PTR Information) override
    {
        m_Information = Information;
    }

    ULONG_PTR STDMETHODCALLTYPE
    GetInformation(VOID) override
    {
        return m_Information;
    }

    VOID STDMETHODCALLTYPE
    MarkIrpPending(VOID) override
    {
        CoreMarkPending();
    }

    BOOLEAN STDMETHODCALLTYPE
    PendingReturned(VOID) override
    {
        return m_PendingReturned;
    }

    VOID STDMETHODCALLTYPE
    PropagatePendingReturned(VOID) override
    {
        if (m_PendingReturned)
            CoreMarkPending();
    }

    ULONG STDMETHODCALLTYPE
    GetRequestorProcessId(VOID) override
    {
        return m_RequestorProcessId;
    }

    PFN_WUDF_CANCEL_ROUTINE STDMETHODCALLTYPE
    SetCancelRoutine(
        _In_opt_ PFN_WUDF_CANCEL_ROUTINE Routine) override
    {
        return CoreSetCancelRoutine(Routine);
    }

    ULONG64 STDMETHODCALLTYPE
    GetId(VOID) override
    {
        return m_Id;
    }

    BOOL STDMETHODCALLTYPE
    IsCanceled(VOID) override
    {
        return m_Canceled;
    }

    HRESULT STDMETHODCALLTYPE
    ImpersonateRequestorProcess(
        _In_ SECURITY_IMPERSONATION_LEVEL Level) override
    {
        return CoreImpersonate(Level);
    }

    VOID STDMETHODCALLTYPE
    RevertImpersonation(VOID) override
    {
        RevertToSelf();
    }

    BOOL STDMETHODCALLTYPE
    Cancel(VOID) override
    {
        return CoreCancel();
    }

    PVOID STDMETHODCALLTYPE
    GetContext(
        _In_ ULONG Index) override
    {
        HOST_VERIFY_INTERNAL("Invalid index for GetContext", Index < HOST_IRP_DRIVER_CONTEXTS);
        return (Index < HOST_IRP_DRIVER_CONTEXTS) ? m_DriverContext[Index] : NULL;
    }

    VOID STDMETHODCALLTYPE
    SetContext(
        _In_ ULONG Index,
        _In_opt_ PVOID Context) override
    {
        HOST_VERIFY_INTERNAL("Invalid index for SetContext", Index < HOST_IRP_DRIVER_CONTEXTS);
        if (Index < HOST_IRP_DRIVER_CONTEXTS)
            m_DriverContext[Index] = Context;
    }

    PLIST_ENTRY STDMETHODCALLTYPE
    GetListEntry(VOID) override
    {
        return QueueEntry();
    }

    VOID STDMETHODCALLTYPE
    ClearNextStackLocation(VOID) override
    {
        CoreClearNext();
    }
};

HostIrpCore *
NTAPI
HostReferenceIrp(
    _In_opt_ IRP_COMPLETION_CONTEXT Context);

IWudfIrp *
NTAPI
HostIrpFromQueueEntry(
    _In_ PLIST_ENTRY Entry);

HostIrpCore *
NTAPI
HostReferenceIrpByRequest(
    _In_ ULONG64 RequestId);

/* io.cpp */

#define HOST_FILE_SIGNATURE 'eFoH'

/* A file the reflector opened on the stack, or one a driver opened through CreateWdfFile */
class HostFile : public IWudfFile2
{
public:
    static HRESULT
    Create(
        _In_ HostStackObject *Stack,
        _In_ ULONG StackSize,
        _In_reads_bytes_opt_(NameCb) PCWSTR Name,
        _In_ SIZE_T NameCb,
        _In_ ULONG InitiatorProcessId,
        _In_opt_ HostFile *Related,
        _In_opt_ RD_FILE_OBJECT_CONTEXT KernelContext,
        _In_ BOOLEAN DriverCreated,
        _Out_ HostFile **File);

    static HostFile *
    FromCreateContext(
        _In_opt_ WUDF_CREATE_CONTEXT Context);

    static HostFile *
    FromInterface(
        _In_opt_ IWudfFile *File);

    VOID
    SetFrameworkContext(
        _In_ IWudfDevice *Device,
        _In_opt_ IUnknown *Context);

    IUnknown *
    GetFrameworkContext(
        _In_ IWudfDevice *Device);

    HostFile *
    GetRelated(VOID)
    {
        return m_Related;
    }

    HostStackObject *
    GetStack(VOID)
    {
        return m_Stack;
    }

    /* Device a driver created file sends its cleanup and close to */
    IWudfDevice *m_Target;
    BOOLEAN m_Opened;

    /* IUnknown */
    HRESULT STDMETHODCALLTYPE QueryInterface(_In_ REFIID Iid, _Out_ PVOID *Object) override;
    ULONG STDMETHODCALLTYPE AddRef(VOID) override;
    ULONG STDMETHODCALLTYPE Release(VOID) override;

    /* IWudfFile */
    PCWSTR STDMETHODCALLTYPE GetName(VOID) override;
    PVOID STDMETHODCALLTYPE GetCreateContext(VOID) override;
    BOOL STDMETHODCALLTYPE IsDriverCreated(VOID) override;
    ULONG STDMETHODCALLTYPE GetInitiatorProcessId(VOID) override;
    PCWSTR STDMETHODCALLTYPE GetCountedName(_Out_ PULONG NameCch) override;

    /* IWudfFile2 */
    PVOID STDMETHODCALLTYPE GetWeakRefHandle(VOID) override;

private:
    HostFile();
    ~HostFile();

    ULONG m_Signature;
    LONG m_References;
    HostStackObject *m_Stack;
    PWSTR m_Name;
    ULONG m_NameCch;
    ULONG m_InitiatorProcessId;
    HostFile *m_Related;
    RD_FILE_OBJECT_CONTEXT m_KernelContext;
    BOOLEAN m_DriverCreated;
    IUnknown **m_Contexts;
    ULONG m_ContextCount;
};

/* Parameters of one I/O stack location, kept next to the core location */
typedef struct _HOST_IO_LOCATION
{
    UMINT::WDF_REQUEST_TYPE Type;
    HostFile *File;
    WUDFX_IRP_STACK_FLAGS Flags;
    union
    {
        struct
        {
            ULONG Options;
            USHORT FileAttributes;
            USHORT ShareAccess;
            PIO_SECURITY_CONTEXT SecurityContext;
        } Create;
        struct
        {
            ULONG Length;
            ULONG Key;
            LONGLONG ByteOffset;
        } ReadWrite;
        struct
        {
            ULONG IoControlCode;
            ULONG InputBufferLength;
            ULONG OutputBufferLength;
        } Ioctl;
        struct
        {
            ULONG InformationClass;
            ULONG Length;
        } QuerySet;
    } Parameters;
    PVOID Other[4];
} HOST_IO_LOCATION, *PHOST_IO_LOCATION;

/* How the client buffers of a reflected request reach the host */
#define HOST_XFER_INPUT_COPY        0x01
#define HOST_XFER_OUTPUT_HEAP       0x02
#define HOST_XFER_OUTPUT_SECONDARY  0x04
#define HOST_XFER_OUTPUT_FETCH      0x08

/* A create, cleanup, close or data request, reflected or built by a driver */
class HostIoIrp : public HostIrpT<IWudfIoIrp2>
{
public:
    static HRESULT
    CreateReflected(
        _In_ HostStackObject *Stack,
        _In_ IWudfDevice *Top,
        _In_ PHOST_LPC_REQUEST Request,
        _In_opt_ HostFile *File,
        _In_ ULONG InputCb,
        _In_ ULONG OutputCb,
        _In_ UMINT::WDF_DEVICE_IO_TYPE TransferMode,
        _Out_ HostIoIrp **Irp);

    static HRESULT
    CreateForDriver(
        _In_ HostStackObject *Stack,
        _In_opt_ IWudfDevice *Device,
        _In_ ULONG StackSize,
        _Out_ HostIoIrp **Irp);

    /* Create, cleanup or close of a driver created file, finished before it returns */
    HRESULT
    SendFileRequest(
        _In_ UMINT::WDF_REQUEST_TYPE Type,
        _In_ HostFile *File,
        _In_opt_ IWudfDevice *Target);

    VOID
    OnLowerCompletion(
        _In_ PHOST_LPC_REQUEST Request,
        _In_ const WUDFMESSAGE_IRP_COMPLETION *Done) override;

    HRESULT STDMETHODCALLTYPE QueryInterface(_In_ REFIID Iid, _Out_ PVOID *Object) override;

    /* IWudfIoIrp */
    VOID STDMETHODCALLTYPE Deallocate(VOID) override;
    VOID STDMETHODCALLTYPE SetFileForNextIrpStackLocation(_In_opt_ IWudfFile *File) override;
    VOID STDMETHODCALLTYPE SetFrameworkFileObjectContext(_In_ IWudfDevice *Device, _In_opt_ IUnknown *Context) override;
    UMINT::WDF_REQUEST_TYPE STDMETHODCALLTYPE GetType(VOID) override;
    VOID STDMETHODCALLTYPE SetTypeForNextStackLocation(_In_ UMINT::WDF_REQUEST_TYPE Type) override;
    IWudfFile * STDMETHODCALLTYPE GetFile(VOID) override;
    VOID STDMETHODCALLTYPE GetCreateParameters(_Out_opt_ PULONG Options, _Out_opt_ PUSHORT FileAttributes, _Out_opt_ PUSHORT ShareAccess, _Out_opt_ PULONG DesiredAccess) override;
    VOID STDMETHODCALLTYPE GetOtherParameters(_Out_opt_ PVOID *Argument1, _Out_opt_ PVOID *Argument2, _Out_opt_ PVOID *Argument3, _Out_opt_ PVOID *Argument4) override;
    VOID STDMETHODCALLTYPE SetOtherParametersForNextStackLocation(_In_opt_ PVOID *Argument1, _In_opt_ PVOID *Argument2, _In_opt_ PVOID *Argument3, _In_opt_ PVOID *Argument4) override;
    VOID STDMETHODCALLTYPE GetDeviceIoControlParameters(_Out_opt_ PULONG IoControlCode, _Out_opt_ PULONG InputBufferLength, _Out_opt_ PULONG OutputBufferLength) override;
    VOID STDMETHODCALLTYPE SetDeviceIoControlParametersForNextStackLocation(_In_ ULONG IoControlCode, _In_ ULONG InputBufferLength, _In_ ULONG OutputBufferLength) override;
    VOID STDMETHODCALLTYPE GetReadParameters(_Out_opt_ PULONG Length, _Out_opt_ PLONGLONG ByteOffset, _Out_opt_ PULONG Key) override;
    VOID STDMETHODCALLTYPE SetReadParametersForNextStackLocation(_In_ ULONG Length, _In_opt_ PLONGLONG ByteOffset, _In_ ULONG Key) override;
    VOID STDMETHODCALLTYPE GetWriteParameters(_Out_opt_ PULONG Length, _Out_opt_ PLONGLONG ByteOffset, _Out_opt_ PULONG Key) override;
    VOID STDMETHODCALLTYPE SetWriteParametersForNextStackLocation(_In_ ULONG Length, _In_opt_ PLONGLONG ByteOffset, _In_ ULONG Key) override;
    HRESULT STDMETHODCALLTYPE RetrieveBuffers(_Out_opt_ SIZE_T *InputBufferCb, _Out_opt_ PVOID *InputBuffer, _Out_opt_ SIZE_T *OutputBufferCb, _Out_opt_ PVOID *OutputBuffer) override;
    VOID STDMETHODCALLTYPE SwapCurrentBuffer(_In_ BOOL IsInputBuffer, _In_ ULONG NewInputBufferCb, _In_opt_ PVOID NewInputBuffer, _In_ ULONG NewOutputBufferCb, _In_opt_ PVOID NewOutputBuffer, _Out_ PWUDFX_IRP_BUFFER_INFO OriginalBufferInfo) override;
    VOID STDMETHODCALLTYPE RestoreCurrentBuffer(_In_ PWUDFX_IRP_BUFFER_INFO OriginalBufferInfo) override;
    BOOL STDMETHODCALLTYPE IsFrom32BitProcess(VOID) override;
    VOID STDMETHODCALLTYPE Reuse(_In_ HRESULT Status) override;
    VOID STDMETHODCALLTYPE GetFrameworkRelatedFileObjectContext(_In_ IWudfDevice *Device, _Out_ IUnknown **Context) override;
    KPROCESSOR_MODE STDMETHODCALLTYPE GetRequestorMode(VOID) override;
    BOOL STDMETHODCALLTYPE IsDriverCreated(VOID) override;
    UMINT::WDF_DEVICE_IO_TYPE STDMETHODCALLTYPE GetTransferMode(VOID) override;
    VOID STDMETHODCALLTYPE SetFlagsForNextStackLocation(_In_ WUDFX_IRP_STACK_FLAGS Flags) override;
    VOID STDMETHODCALLTYPE GetQuerySetInformationParameters(_Out_opt_ WDF_FILE_INFORMATION_CLASS *InformationClass, _Out_opt_ PULONG Length) override;
    VOID STDMETHODCALLTYPE SetQuerySetInformationParametersForNextStackLocation(_In_ WDF_FILE_INFORMATION_CLASS InformationClass, _In_ ULONG Length) override;
    BOOL STDMETHODCALLTYPE GetUserModeDriverInitiatedIo(VOID) override;
    VOID STDMETHODCALLTYPE SetUserModeDriverInitiatedIo(_In_ BOOL IsUserModeDriverInitiated) override;
    BOOL STDMETHODCALLTYPE IsActivityIdSet(VOID) override;
    LPCGUID STDMETHODCALLTYPE GetActivityId(VOID) override;
    VOID STDMETHODCALLTYPE SetActivityId(_In_ LPCGUID ActivityId) override;

    /* IWudfIoIrp2 */
    VOID STDMETHODCALLTYPE PrepareToForwardToSelf(VOID) override;
    VOID STDMETHODCALLTYPE GetCreateParameters2(_Out_opt_ PULONG Options, _Out_opt_ PUSHORT FileAttributes, _Out_opt_ PUSHORT ShareAccess, _Out_opt_ PIO_SECURITY_CONTEXT *SecurityContext) override;

protected:
    VOID
    DispatchToDevice(
        _In_ IWudfDevice *Device) override;

    VOID
    LeaveHost(VOID) override;

    VOID
    ReplyCompleted(VOID) override;

    VOID
    CopyLocationParameters(
        _In_ ULONG From,
        _In_ ULONG To) override;

    VOID
    ClearLocationParameters(
        _In_ ULONG Index) override;

private:
    HostIoIrp();
    ~HostIoIrp();

    HRESULT
    Setup(
        _In_ HostStackObject *Stack,
        _In_opt_ IWudfDevice *Owner,
        _In_ ULONG StackSize,
        _In_opt_ PHOST_LPC_REQUEST Request);

    VOID
    UseNameAsInput(
        _In_ HostFile *File);

    PHOST_IO_LOCATION
    CurrentLocation(VOID);

    PHOST_IO_LOCATION
    NextLocation(VOID);

    VOID
    ReadMessage(
        _In_ const WUDFMESSAGE_HEADER *Body,
        _In_opt_ HostFile *File,
        _In_ ULONG InputCb,
        _In_ ULONG OutputCb,
        _In_ UMINT::WDF_DEVICE_IO_TYPE TransferMode);

    HRESULT
    FetchClientBuffers(VOID);

    HRESULT
    FetchInput(
        _Out_ PVOID *Buffer);

    HRESULT
    FetchOutput(
        _Out_ PVOID *Buffer);

    VOID
    FreeClientBuffers(VOID);

    VOID
    ReturnOutput(VOID);

    NTSTATUS
    ReplyStatus(VOID);

    PHOST_IO_LOCATION m_IoLocations;
    UMINT::WDF_REQUEST_TYPE m_OriginalType;
    HostFile *m_OriginalFile;
    UMINT::WDF_DEVICE_IO_TYPE m_TransferMode;
    ULONG m_XferFlags;
    KPROCESSOR_MODE m_RequestorMode;
    BOOLEAN m_Is32Bit;
    BOOLEAN m_DriverCreated;
    BOOLEAN m_DriverInitiated;
    BOOLEAN m_ActivityIdSet;
    GUID m_ActivityId;
    IO_SECURITY_CONTEXT m_CreateSecurity;
    WUDFX_IRP_BUFFER_INFO m_ClientBuffer;
    WUDFX_IRP_BUFFER_INFO m_CurrentBuffer;
    CRITICAL_SECTION m_BufferLock;
    HANDLE m_DoneEvent;
};
