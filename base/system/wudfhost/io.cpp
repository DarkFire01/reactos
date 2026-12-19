/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     File and I/O requests reflected to the host
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "hostp.h"

static
PCSTR
HostIoTypeName(
    _In_ UMINT::WDF_REQUEST_TYPE Type)
{
    switch (Type)
    {
        case UMINT::WdfRequestCreate:
            return "CREATE";
        case UMINT::WdfRequestCleanup:
            return "CLEANUP";
        case UMINT::WdfRequestClose:
            return "CLOSE";
        case UMINT::WdfRequestRead:
            return "READ";
        case UMINT::WdfRequestWrite:
            return "WRITE";
        case UMINT::WdfRequestDeviceIoControl:
            return "IOCTL";
        case UMINT::WdfRequestInternalIoctl:
            return "INTERNAL IOCTL";
        case UMINT::WdfRequestFlushBuffers:
            return "FLUSH";
        case UMINT::WdfRequestQueryInformation:
            return "QUERY INFORMATION";
        case UMINT::WdfRequestSetInformation:
            return "SET INFORMATION";
        default:
            return "I/O";
    }
}

static
UMINT::WDF_REQUEST_TYPE
HostIoTypeFromMessage(
    _In_ ULONG Message)
{
    switch (Message)
    {
        case WudfMsg_CREATE:
            return UMINT::WdfRequestCreate;
        case WudfMsg_CLEANUP:
            return UMINT::WdfRequestCleanup;
        case WudfMsg_CLOSE:
            return UMINT::WdfRequestClose;
        case WudfMsg_READ:
            return UMINT::WdfRequestRead;
        case WudfMsg_WRITE:
            return UMINT::WdfRequestWrite;
        case WudfMsg_IOCONTROL:
            return UMINT::WdfRequestDeviceIoControl;
        case WudfMsg_FLUSH:
            return UMINT::WdfRequestFlushBuffers;
        case WudfMsg_QUERY_INFORMATION_FILE:
            return UMINT::WdfRequestQueryInformation;
        case WudfMsg_SET_INFORMATION_FILE:
            return UMINT::WdfRequestSetInformation;
        default:
            return UMINT::WdfRequestUndefined;
    }
}

static
BOOLEAN
HostDriverVersionAtLeast(
    _In_ HostStackObject *Stack,
    _In_ ULONG Major,
    _In_ ULONG Minor)
{
    PUMDF_VERSION_DATA Version = Stack->GetMinDriverVersion();

    return Version->MajorNumber > Major || (Version->MajorNumber == Major && Version->MinorNumber >= Minor);
}

/* Succeeded, or an NT warning or informational status */
static
BOOLEAN
HostIsSuccessOrWarning(
    _In_ HRESULT Result)
{
    if (Result & FACILITY_NT_BIT)
        return ((ULONG)Result & 0xC0000000) != 0xC0000000;

    return SUCCEEDED(Result);
}

/**
 * @brief Copies one client buffer between the reflector and the host.
 */
static
HRESULT
HostCopyIrpBuffer(
    _In_ HostStackObject *Stack,
    _In_ ULONG MessageId,
    _In_ WUDF_IRP_COPY_DIRECTION Direction,
    _In_ WUDF_IRP_BUFFER_INDEX Index,
    _Inout_updates_bytes_(Cb) PVOID Buffer,
    _In_ ULONG Cb)
{
    WUDFMESSAGE_COPY_IRP_BUFFER_INPUT Input;
    HRESULT Result;

    ZeroMemory(&Input, sizeof(Input));
    Input.MessageId = MessageId;
    Input.Direction = (UCHAR)Direction;
    Input.BufferIndex = (UCHAR)Index;

    Result = HostSendToControl(Stack->GetHostStack()->ControlHandles[0],
                               IOCTL_WUDF_COPY_IRP_BUFFER,
                               &Input,
                               sizeof(Input),
                               Buffer,
                               Cb);

    HOST_TRACE("WUDFHost: copy %s 0x%lx bytes, buffer %u of message %lu: 0x%lx\n",
               (Direction == CopyDirectionToHost) ? "to host" : "from host",
               Cb,
               (ULONG)Index,
               MessageId,
               Result);
    return Result;
}

/**
 * @brief Maps a client buffer the reflector locked into the host.
 */
static
HRESULT
HostMapIrpBuffer(
    _In_ HostStackObject *Stack,
    _In_ ULONG MessageId,
    _In_ WUDF_IRP_BUFFER_INDEX Index,
    _Out_ PVOID *Buffer)
{
    WUDFMESSAGE_MAP_IRP_BUFFER_INPUT Input;
    WUDFMESSAGE_MAP_IRP_BUFFER_OUTPUT Output;
    HRESULT Result;

    ZeroMemory(&Input, sizeof(Input));
    ZeroMemory(&Output, sizeof(Output));
    Input.MessageId = MessageId;
    Input.BufferIndex = (UCHAR)Index;

    Result = HostSendToControl(Stack->GetHostStack()->ControlHandles[0],
                               IOCTL_WUDF_MAP_IRP_BUFFER,
                               &Input,
                               sizeof(Input),
                               &Output,
                               sizeof(Output));

    *Buffer = SUCCEEDED(Result) ? Output.Address : NULL;

    HOST_TRACE("WUDFHost: map buffer %u of message %lu at %p: 0x%lx\n", (ULONG)Index, MessageId, *Buffer, Result);
    return Result;
}

/* Files */

HostFile::HostFile() :
    m_Target(NULL),
    m_Opened(FALSE),
    m_Signature(HOST_FILE_SIGNATURE),
    m_References(1),
    m_Stack(NULL),
    m_Name(NULL),
    m_NameCch(0),
    m_InitiatorProcessId(0),
    m_Related(NULL),
    m_KernelContext(NULL),
    m_DriverCreated(FALSE),
    m_Contexts(NULL),
    m_ContextCount(0)
{
}

HostFile::~HostFile()
{
    m_Signature = 0;

    delete[] m_Name;
    delete[] m_Contexts;

    if (m_Related != NULL)
        m_Related->Release();
    if (m_Stack != NULL)
        m_Stack->Release();
}

/**
 * @brief Builds a file with one framework context slot per device of the stack.
 */
HRESULT
HostFile::Create(
    _In_ HostStackObject *Stack,
    _In_ ULONG StackSize,
    _In_reads_bytes_opt_(NameCb) PCWSTR Name,
    _In_ SIZE_T NameCb,
    _In_ ULONG InitiatorProcessId,
    _In_opt_ HostFile *Related,
    _In_opt_ RD_FILE_OBJECT_CONTEXT KernelContext,
    _In_ BOOLEAN DriverCreated,
    _Out_ HostFile **File)
{
    HostFile *Created;
    SIZE_T NameCch = NameCb / sizeof(WCHAR);

    *File = NULL;

    Created = new HostFile();
    if (Created == NULL)
        return E_OUTOFMEMORY;

    Created->m_Stack = Stack;
    Stack->AddRef();
    Created->m_InitiatorProcessId = InitiatorProcessId;
    Created->m_KernelContext = KernelContext;
    Created->m_DriverCreated = DriverCreated;

    if (StackSize != 0)
    {
        Created->m_Contexts = new IUnknown *[StackSize];
        if (Created->m_Contexts == NULL)
        {
            Created->Release();
            return E_OUTOFMEMORY;
        }

        ZeroMemory(Created->m_Contexts, StackSize * sizeof(*Created->m_Contexts));
        Created->m_ContextCount = StackSize;
    }

    if (Name != NULL && NameCch != 0)
    {
        if (NameCch + 1 > ULONG_MAX)
        {
            Created->Release();
            return HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
        }

        Created->m_Name = new WCHAR[NameCch + 1];
        if (Created->m_Name == NULL)
        {
            Created->Release();
            return E_OUTOFMEMORY;
        }

        CopyMemory(Created->m_Name, Name, NameCch * sizeof(WCHAR));
        Created->m_Name[NameCch] = UNICODE_NULL;
        Created->m_NameCch = (ULONG)(NameCch + 1);
    }

    if (Related != NULL)
    {
        Related->AddRef();
        Created->m_Related = Related;
    }

    *File = Created;
    return S_OK;
}

/* The reflector hands back the file pointer the create reply gave it */
HostFile *
HostFile::FromCreateContext(
    _In_opt_ WUDF_CREATE_CONTEXT Context)
{
    HostFile *File = (HostFile *)Context;

    if (File == NULL || File->m_Signature != HOST_FILE_SIGNATURE)
        return NULL;

    return File;
}

HostFile *
HostFile::FromInterface(
    _In_opt_ IWudfFile *File)
{
    HostFile *Found;

    if (File == NULL)
        return NULL;

    Found = static_cast<HostFile *>(static_cast<IWudfFile2 *>(File));
    return (Found->m_Signature == HOST_FILE_SIGNATURE) ? Found : NULL;
}

/* Each device of the stack keeps its own framework file object */
VOID
HostFile::SetFrameworkContext(
    _In_ IWudfDevice *Device,
    _In_opt_ IUnknown *Context)
{
    ULONG Index = Device->GetStackSize() - 1;

    HOST_VERIFY_INTERNAL("File has no context slot for this device", Index < m_ContextCount);
    if (Index >= m_ContextCount)
        return;

    HOST_VERIFY_INTERNAL("File Object for the stack location must not already be set",
                         m_Contexts[Index] == NULL || Context == NULL);
    m_Contexts[Index] = Context;
}

IUnknown *
HostFile::GetFrameworkContext(
    _In_ IWudfDevice *Device)
{
    ULONG Index = Device->GetStackSize() - 1;

    if (Index >= m_ContextCount)
        return NULL;

    return m_Contexts[Index];
}

HRESULT STDMETHODCALLTYPE
HostFile::QueryInterface(
    _In_ REFIID Iid,
    _Out_ PVOID *Object)
{
    if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, IID_IWudfFile) || IsEqualIID(Iid, IID_IWudfFile2))
    {
        *Object = static_cast<IWudfFile2 *>(this);
        AddRef();
        return S_OK;
    }

    *Object = NULL;
    return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE
HostFile::AddRef(VOID)
{
    return (ULONG)InterlockedIncrement(&m_References);
}

ULONG STDMETHODCALLTYPE
HostFile::Release(VOID)
{
    LONG Count = InterlockedDecrement(&m_References);

    if (Count == 0)
        delete this;

    return (ULONG)Count;
}

PCWSTR STDMETHODCALLTYPE
HostFile::GetName(VOID)
{
    return m_Name;
}

/* Only handle based dispatchers attach a create context */
PVOID STDMETHODCALLTYPE
HostFile::GetCreateContext(VOID)
{
    return NULL;
}

BOOL STDMETHODCALLTYPE
HostFile::IsDriverCreated(VOID)
{
    return m_DriverCreated;
}

ULONG STDMETHODCALLTYPE
HostFile::GetInitiatorProcessId(VOID)
{
    return m_InitiatorProcessId;
}

PCWSTR STDMETHODCALLTYPE
HostFile::GetCountedName(
    _Out_ PULONG NameCch)
{
    *NameCch = m_NameCch;
    return m_Name;
}

/* Files opened through the reflector have no handle of their own */
PVOID STDMETHODCALLTYPE
HostFile::GetWeakRefHandle(VOID)
{
    return INVALID_HANDLE_VALUE;
}

/* I/O requests */

HostIoIrp::HostIoIrp() :
    m_IoLocations(NULL),
    m_OriginalType(UMINT::WdfRequestUndefined),
    m_OriginalFile(NULL),
    m_TransferMode(UMINT::WdfDeviceIoUndefined),
    m_XferFlags(0),
    m_RequestorMode(UserMode),
    m_Is32Bit(FALSE),
    m_DriverCreated(FALSE),
    m_DriverInitiated(FALSE),
    m_ActivityIdSet(FALSE),
    m_DoneEvent(NULL)
{
    ZeroMemory(&m_ActivityId, sizeof(m_ActivityId));
    ZeroMemory(&m_CreateSecurity, sizeof(m_CreateSecurity));
    ZeroMemory(&m_ClientBuffer, sizeof(m_ClientBuffer));
    ZeroMemory(&m_CurrentBuffer, sizeof(m_CurrentBuffer));
    InitializeCriticalSection(&m_BufferLock);
}

HostIoIrp::~HostIoIrp()
{
    FreeClientBuffers();

    delete[] m_IoLocations;
    DeleteCriticalSection(&m_BufferLock);

    if (m_DoneEvent != NULL)
        CloseHandle(m_DoneEvent);
    if (m_OriginalFile != NULL)
        m_OriginalFile->Release();
}

HRESULT
HostIoIrp::Setup(
    _In_ HostStackObject *Stack,
    _In_opt_ IWudfDevice *Owner,
    _In_ ULONG StackSize,
    _In_opt_ PHOST_LPC_REQUEST Request)
{
    HRESULT Result;

    if (Request != NULL)
        Result = InitializeCore(Stack, Owner, StackSize, Request->Port, Request->MessageId, Request->PortMessage);
    else
        Result = InitializeCore(Stack, Owner, StackSize, NULL, 0, NULL);

    if (FAILED(Result))
        return Result;

    m_IoLocations = new HOST_IO_LOCATION[m_LocationCount];
    if (m_IoLocations == NULL)
        return E_OUTOFMEMORY;

    ZeroMemory(m_IoLocations, m_LocationCount * sizeof(*m_IoLocations));
    return S_OK;
}

/**
 * @brief Fills the top location and the transfer plan from a reflected message.
 */
VOID
HostIoIrp::ReadMessage(
    _In_ const WUDFMESSAGE_HEADER *Body,
    _In_opt_ HostFile *File,
    _In_ ULONG InputCb,
    _In_ ULONG OutputCb,
    _In_ UMINT::WDF_DEVICE_IO_TYPE TransferMode)
{
    const WUDFMESSAGE_IO_HEADER *Header = (const WUDFMESSAGE_IO_HEADER *)Body;
    PHOST_IO_LOCATION Top = &m_IoLocations[m_LocationCount - 1];
    const WUDFMESSAGE_CREATE *Create;
    const WUDFMESSAGE_IO *Io = (const WUDFMESSAGE_IO *)Body;
    ULONG Method;

    m_TransferMode = TransferMode;
    m_ClientBuffer.Input.LengthCb = InputCb;
    m_ClientBuffer.Output.LengthCb = OutputCb;
    m_RequestId = Header->RequestId;
    m_RequestorProcessId = Header->ProcessId;
    m_Is32Bit = (Header->Is32bitProcess != 0);
    m_RequestorMode = (KPROCESSOR_MODE)Header->RequestorMode;

    if (Header->IsActivityIdSet)
    {
        m_ActivityIdSet = TRUE;
        m_ActivityId = Header->ActivityId;
    }

    m_OriginalType = HostIoTypeFromMessage(Body->Message);
    Top->Type = m_OriginalType;
    Top->File = File;

    switch (Body->Message)
    {
        case WudfMsg_CREATE:
            Create = (const WUDFMESSAGE_CREATE *)Body;
            m_CreateSecurity.DesiredAccess = Create->DesiredAccess;
            Top->Parameters.Create.Options = Create->Options;
            Top->Parameters.Create.FileAttributes = Create->FileAttributes;
            Top->Parameters.Create.ShareAccess = Create->ShareAccess;
            if (HostDriverVersionAtLeast(m_Stack, 2, 33))
                Top->Parameters.Create.SecurityContext = &m_CreateSecurity;
            break;

        case WudfMsg_READ:
        case WudfMsg_WRITE:
            Top->Parameters.ReadWrite.Length = Io->BufferCb[IrpBufferIndexPrimary];
            Top->Parameters.ReadWrite.Key = Io->ReadWrite.Key;
            Top->Parameters.ReadWrite.ByteOffset = Io->ReadWrite.ByteOffset.QuadPart;

            /* Mapped transfers go straight to the locked client pages */
            if (TransferMode == UMINT::WdfDeviceIoBuffered && Io->BufferCb[IrpBufferIndexPrimary] != 0)
                m_XferFlags |= (Body->Message == WudfMsg_READ) ? HOST_XFER_OUTPUT_HEAP : HOST_XFER_INPUT_COPY;
            break;

        case WudfMsg_IOCONTROL:
            Top->Parameters.Ioctl.IoControlCode = Io->Ioctl.IoControlCode;
            Top->Parameters.Ioctl.InputBufferLength = Io->BufferCb[IrpBufferIndexPrimary];
            Top->Parameters.Ioctl.OutputBufferLength = Io->BufferCb[IrpBufferIndexSecondary];

            if (Io->BufferCb[IrpBufferIndexPrimary] != 0)
                m_XferFlags |= HOST_XFER_INPUT_COPY;

            if (Io->BufferCb[IrpBufferIndexSecondary] != 0)
            {
                Method = Io->Ioctl.IoControlCode & 3;
                if (Method == METHOD_BUFFERED || Method == METHOD_NEITHER || TransferMode == UMINT::WdfDeviceIoBuffered)
                    m_XferFlags |= HOST_XFER_OUTPUT_HEAP;

                /* IN_DIRECT output carries data to the device, never back */
                m_XferFlags |= (Method == METHOD_IN_DIRECT) ? HOST_XFER_OUTPUT_FETCH : HOST_XFER_OUTPUT_SECONDARY;
            }
            break;

        case WudfMsg_QUERY_INFORMATION_FILE:
        case WudfMsg_SET_INFORMATION_FILE:
            Top->Parameters.QuerySet.InformationClass = Io->QuerySetInformation.FileInformationClass;
            Top->Parameters.QuerySet.Length = Io->BufferCb[IrpBufferIndexPrimary];
            m_XferFlags |= (Body->Message == WudfMsg_QUERY_INFORMATION_FILE) ? HOST_XFER_OUTPUT_HEAP : HOST_XFER_INPUT_COPY;
            break;

        default:
            break;
    }
}

/**
 * @brief Builds the host request for a create, cleanup, close or data message.
 */
HRESULT
HostIoIrp::CreateReflected(
    _In_ HostStackObject *Stack,
    _In_ IWudfDevice *Top,
    _In_ PHOST_LPC_REQUEST Request,
    _In_opt_ HostFile *File,
    _In_ ULONG InputCb,
    _In_ ULONG OutputCb,
    _In_ UMINT::WDF_DEVICE_IO_TYPE TransferMode,
    _Out_ HostIoIrp **Irp)
{
    HostIoIrp *Created;
    HRESULT Result;

    *Irp = NULL;

    Created = new HostIoIrp();
    if (Created == NULL)
        return E_OUTOFMEMORY;

    Result = Created->Setup(Stack, Top, Top->GetStackSize(), Request);
    if (FAILED(Result))
    {
        Created->Release();
        return Result;
    }

    Created->ReadMessage(Request->Body, File, InputCb, OutputCb, TransferMode);

    if (File != NULL)
    {
        File->AddRef();
        Created->m_OriginalFile = File;
    }

    switch (Request->Body->Message)
    {
        case WudfMsg_CREATE:
            if (File != NULL)
                Created->UseNameAsInput(File);
            Created->m_CanImpersonate = TRUE;
            break;

        case WudfMsg_CLEANUP:
        case WudfMsg_READ:
        case WudfMsg_WRITE:
        case WudfMsg_IOCONTROL:
            Created->m_CanImpersonate = TRUE;
            break;

        default:
            break;
    }

    *Irp = Created;
    return S_OK;
}

/**
 * @brief Builds a request a driver sends itself; it has no reply and no client buffers.
 */
HRESULT
HostIoIrp::CreateForDriver(
    _In_ HostStackObject *Stack,
    _In_opt_ IWudfDevice *Device,
    _In_ ULONG StackSize,
    _Out_ HostIoIrp **Irp)
{
    HostIoIrp *Created;
    HRESULT Result;

    *Irp = NULL;

    Created = new HostIoIrp();
    if (Created == NULL)
        return E_OUTOFMEMORY;

    Result = Created->Setup(Stack, Device, StackSize, NULL);
    if (FAILED(Result))
    {
        Created->Release();
        return Result;
    }

    Created->m_DriverCreated = TRUE;
    Created->m_DriverInitiated = TRUE;
    Created->m_RequestorMode = UserMode;
    Created->m_RequestorProcessId = GetCurrentProcessId();
    Created->m_CurrentDevice = Device;

    *Irp = Created;
    return S_OK;
}

/**
 * @brief Sends a create, cleanup or close for a driver created file and waits for it.
 */
HRESULT
HostIoIrp::SendFileRequest(
    _In_ UMINT::WDF_REQUEST_TYPE Type,
    _In_ HostFile *File,
    _In_opt_ IWudfDevice *Target)
{
    PHOST_IO_LOCATION Top = &m_IoLocations[m_LocationCount - 1];

    m_DoneEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (m_DoneEvent == NULL)
        return HRESULT_FROM_WIN32(GetLastError());

    m_OriginalType = Type;
    m_OriginalFile = File;
    File->AddRef();

    Top->Type = Type;
    Top->File = File;

    if (Type == UMINT::WdfRequestCreate)
    {
        m_CreateSecurity.DesiredAccess = GENERIC_READ | GENERIC_WRITE;
        Top->Parameters.Create.Options = 0;
        Top->Parameters.Create.FileAttributes = FILE_ATTRIBUTE_NORMAL;
        Top->Parameters.Create.ShareAccess = FILE_SHARE_READ | FILE_SHARE_WRITE;
        if (HostDriverVersionAtLeast(m_Stack, 2, 33))
            Top->Parameters.Create.SecurityContext = &m_CreateSecurity;

        UseNameAsInput(File);
    }

    InsertInTable();
    CoreForwardEx(Target);
    WaitForSingleObject(m_DoneEvent, INFINITE);

    return m_StatusHr;
}

/* A create shows the driver the file name as its input buffer */
VOID
HostIoIrp::UseNameAsInput(
    _In_ HostFile *File)
{
    ULONG NameCch = 0;
    PCWSTR Name = File->GetCountedName(&NameCch);

    m_CurrentBuffer.Valid = TRUE;
    m_CurrentBuffer.Input.Address = (PVOID)Name;
    m_CurrentBuffer.Input.LengthCb = (Name != NULL && NameCch != 0) ? (NameCch - 1) * sizeof(WCHAR) : 0;
}

PHOST_IO_LOCATION
HostIoIrp::CurrentLocation(VOID)
{
    if (m_Current < m_LocationCount)
        return &m_IoLocations[m_Current];

    HOST_TRACE("WUDFHost: request %I64u has no current stack location\n", m_Id);
    return &m_IoLocations[m_LocationCount - 1];
}

PHOST_IO_LOCATION
HostIoIrp::NextLocation(VOID)
{
    if (m_Current > 0 && m_Current <= m_LocationCount)
        return &m_IoLocations[m_Current - 1];

    HOST_TRACE("WUDFHost: request %I64u has no next stack location\n", m_Id);
    return &m_IoLocations[0];
}

HRESULT
HostIoIrp::FetchInput(
    _Out_ PVOID *Buffer)
{
    ULONG Cb = (ULONG)m_ClientBuffer.Input.LengthCb;
    PVOID Copy;
    HRESULT Result;

    *Buffer = NULL;

    if (!(m_XferFlags & HOST_XFER_INPUT_COPY))
        return HostMapIrpBuffer(m_Stack, m_MessageId, IrpBufferIndexPrimary, Buffer);

    Copy = HeapAlloc(GetProcessHeap(), 0, Cb);
    if (Copy == NULL)
        return E_OUTOFMEMORY;

    Result = HostCopyIrpBuffer(m_Stack, m_MessageId, CopyDirectionToHost, IrpBufferIndexPrimary, Copy, Cb);
    if (FAILED(Result))
    {
        HeapFree(GetProcessHeap(), 0, Copy);
        return Result;
    }

    *Buffer = Copy;
    return S_OK;
}

HRESULT
HostIoIrp::FetchOutput(
    _Out_ PVOID *Buffer)
{
    ULONG Cb = (ULONG)m_ClientBuffer.Output.LengthCb;
    WUDF_IRP_BUFFER_INDEX Index;
    BOOLEAN Fetch = (m_XferFlags & HOST_XFER_OUTPUT_FETCH) != 0;
    PVOID Copy;
    HRESULT Result;

    *Buffer = NULL;

    Index = (m_XferFlags & (HOST_XFER_OUTPUT_SECONDARY | HOST_XFER_OUTPUT_FETCH)) ? IrpBufferIndexSecondary :
                                                                                  IrpBufferIndexPrimary;

    if (!(m_XferFlags & HOST_XFER_OUTPUT_HEAP))
        return HostMapIrpBuffer(m_Stack, m_MessageId, Index, Buffer);

    Copy = HeapAlloc(GetProcessHeap(), Fetch ? 0 : HEAP_ZERO_MEMORY, Cb);
    if (Copy == NULL)
        return E_OUTOFMEMORY;

    if (Fetch)
    {
        Result = HostCopyIrpBuffer(m_Stack, m_MessageId, CopyDirectionToHost, Index, Copy, Cb);
        if (FAILED(Result))
        {
            HeapFree(GetProcessHeap(), 0, Copy);
            return Result;
        }
    }

    *Buffer = Copy;
    return S_OK;
}

/**
 * @brief Pulls the client buffers into the host the first time a driver asks for them.
 */
HRESULT
HostIoIrp::FetchClientBuffers(VOID)
{
    HRESULT Result = S_OK;

    if (m_ClientBuffer.Valid || (m_ClientBuffer.Input.LengthCb == 0 && m_ClientBuffer.Output.LengthCb == 0))
        return S_OK;

    EnterCriticalSection(&m_BufferLock);

    if (!m_ClientBuffer.Valid)
    {
        if (m_ClientBuffer.Input.LengthCb != 0)
            Result = FetchInput(&m_ClientBuffer.Input.Address);

        if (SUCCEEDED(Result) && m_ClientBuffer.Output.LengthCb != 0)
            Result = FetchOutput(&m_ClientBuffer.Output.Address);

        if (SUCCEEDED(Result))
            m_ClientBuffer.Valid = TRUE;
        else
            FreeClientBuffers();
    }

    LeaveCriticalSection(&m_BufferLock);
    return Result;
}

/* Mapped buffers belong to the reflector, which unmaps them when the request ends */
VOID
HostIoIrp::FreeClientBuffers(VOID)
{
    if ((m_XferFlags & HOST_XFER_INPUT_COPY) && m_ClientBuffer.Input.Address != NULL)
        HeapFree(GetProcessHeap(), 0, m_ClientBuffer.Input.Address);

    if ((m_XferFlags & HOST_XFER_OUTPUT_HEAP) && m_ClientBuffer.Output.Address != NULL)
        HeapFree(GetProcessHeap(), 0, m_ClientBuffer.Output.Address);

    m_ClientBuffer.Input.Address = NULL;
    m_ClientBuffer.Output.Address = NULL;
    m_ClientBuffer.Valid = FALSE;
}

/**
 * @brief Copies the data a driver returned in a host side output buffer back to the client.
 */
VOID
HostIoIrp::ReturnOutput(VOID)
{
    WUDF_IRP_BUFFER_INDEX Index;
    HRESULT Result;

    if (!HostIsSuccessOrWarning(m_StatusHr) || m_Port == NULL || m_Information == 0)
        return;

    if (!(m_XferFlags & HOST_XFER_OUTPUT_HEAP) || (m_XferFlags & HOST_XFER_OUTPUT_FETCH))
        return;

    if (m_CurrentBuffer.Valid &&
        (m_CurrentBuffer.Input.Address != m_ClientBuffer.Input.Address ||
         m_CurrentBuffer.Output.Address != m_ClientBuffer.Output.Address))
    {
        HOST_TRACE("WUDFHost: request %I64u completed with swapped buffers that were not restored\n", m_RequestId);
    }

    if (!m_ClientBuffer.Valid)
    {
        HOST_TRACE("WUDFHost: request %I64u returns 0x%Ix bytes but its buffer was never retrieved\n", m_RequestId, m_Information);
        return;
    }

    Index = (m_XferFlags & HOST_XFER_OUTPUT_SECONDARY) ? IrpBufferIndexSecondary : IrpBufferIndexPrimary;

    Result = HostCopyIrpBuffer(m_Stack,
                               m_MessageId,
                               CopyDirectionFromHost,
                               Index,
                               m_CurrentBuffer.Output.Address,
                               (ULONG)m_Information);
    if (FAILED(Result))
        m_StatusHr = Result;
}

/* Query information keeps the NT codes older reflectors expect for Win32 failures */
NTSTATUS
HostIoIrp::ReplyStatus(VOID)
{
    NTSTATUS Status = CoreGetStatus();

    if (m_OriginalType != UMINT::WdfRequestQueryInformation || Status == STATUS_SUCCESS)
        return Status;

    if (HRESULT_FACILITY(m_StatusHr) != FACILITY_WIN32 || !HostDriverVersionAtLeast(m_Stack, 1, 11))
        return Status;

    switch (m_StatusHr)
    {
        case HRESULT_FROM_WIN32(ERROR_INVALID_FUNCTION):
            return STATUS_INVALID_DEVICE_REQUEST;
        case HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED):
            return STATUS_NOT_SUPPORTED;
        case HRESULT_FROM_WIN32(ERROR_MORE_DATA):
            return STATUS_BUFFER_OVERFLOW;
        case HRESULT_FROM_WIN32(ERROR_INVALID_PARAMETER):
            return STATUS_INVALID_PARAMETER;
        case HRESULT_FROM_WIN32(ERROR_DELETE_PENDING):
            return STATUS_DELETE_PENDING;
        default:
            return STATUS_UNSUCCESSFUL;
    }
}

VOID
HostIoIrp::DispatchToDevice(
    _In_ IWudfDevice *Device)
{
    PHOST_IO_LOCATION Location = &m_IoLocations[m_Current];
    IFxMessageDispatch *Dispatch = Device->GetMessageDispatch();
    IWudfIoIrp *Irp = static_cast<IWudfIoIrp2 *>(this);
    IUnknown *Context = NULL;

    if (Location->Type != UMINT::WdfRequestCreate && Location->File != NULL)
    {
        Context = Location->File->GetFrameworkContext(Device);
        if (Context == NULL)
            HOST_TRACE("WUDFHost: file %p has no framework object for this layer, create was not forwarded\n", Location->File);
    }

    switch (Location->Type)
    {
        case UMINT::WdfRequestCreate:
            Dispatch->CreateFile(Irp);
            break;
        case UMINT::WdfRequestCleanup:
            Dispatch->CleanupFile(Irp, Context);
            break;
        case UMINT::WdfRequestClose:
            Dispatch->CloseFile(Irp, Context);
            break;
        case UMINT::WdfRequestRead:
            Dispatch->ReadFile(Irp, Context);
            break;
        case UMINT::WdfRequestWrite:
            Dispatch->WriteFile(Irp, Context);
            break;
        case UMINT::WdfRequestDeviceIoControl:
        case UMINT::WdfRequestInternalIoctl:
            Dispatch->DeviceControl(Irp, Context);
            break;
        case UMINT::WdfRequestFlushBuffers:
            Dispatch->FlushBuffers(Irp, Context);
            break;
        case UMINT::WdfRequestQueryInformation:
            Dispatch->QueryInformationFile(Irp, Context);
            break;
        case UMINT::WdfRequestSetInformation:
            Dispatch->SetInformationFile(Irp, Context);
            break;
        default:
            HOST_VERIFY_INTERNAL("unexpected type in host I/O request", FALSE);
            CoreSetStatus(STATUS_INVALID_DEVICE_REQUEST);
            m_Information = 0;
            CoreComplete();
            break;
    }
}

/**
 * @brief The bottom host device sent the request on. Without the default dispatcher (D6)
 * file requests end here as if the kernel stack accepted them.
 */
VOID
HostIoIrp::LeaveHost(VOID)
{
    UMINT::WDF_REQUEST_TYPE Type = m_IoLocations[m_Current].Type;
    NTSTATUS Status;

    switch (Type)
    {
        case UMINT::WdfRequestCreate:
            Status = m_DriverCreated ? STATUS_NOT_SUPPORTED : STATUS_SUCCESS;
            break;
        case UMINT::WdfRequestCleanup:
        case UMINT::WdfRequestClose:
            Status = STATUS_SUCCESS;
            break;
        default:
            Status = STATUS_INVALID_DEVICE_REQUEST;
            break;
    }

    HOST_TRACE("WUDFHost: %s request %I64u left the host stack, no default dispatcher: 0x%lx\n",
               HostIoTypeName(Type),
               m_RequestId,
               Status);

    CoreSetStatus(Status);
    m_Information = 0;
    CoreComplete();
}

/**
 * @brief Answers the reflector once the completion walk reached the top.
 */
VOID
HostIoIrp::ReplyCompleted(VOID)
{
    WUDFMESSAGE_CREATE_REPLY CreateReply;
    WUDFMESSAGE_REPLY_HEADER StatusReply;
    WUDFMESSAGE_IO_REPLY IoReply;
    NTSTATUS Status;

    if (m_Port == NULL)
    {
        HOST_TRACE("WUDFHost: driver %s request %I64u completed: 0x%lx\n", HostIoTypeName(m_OriginalType), m_Id, CoreGetStatus());
        if (m_DoneEvent != NULL)
            SetEvent(m_DoneEvent);
        return;
    }

    ReturnOutput();
    Status = ReplyStatus();

    HOST_TRACE("WUDFHost: %s request %I64u done: 0x%lx, info 0x%Ix\n",
               HostIoTypeName(m_OriginalType),
               m_RequestId,
               Status,
               m_Information);

    switch (m_OriginalType)
    {
        case UMINT::WdfRequestCreate:
            ZeroMemory(&CreateReply, sizeof(CreateReply));
            CreateReply.Header.NtStatus = Status;
            if (NT_SUCCESS(Status) && m_OriginalFile != NULL)
            {
                /* The reflector keeps the file until it sends CLOSE */
                if (!m_OriginalFile->IsDriverCreated())
                    m_OriginalFile->AddRef();
                CreateReply.CreateContext = (WUDF_CREATE_CONTEXT)m_OriginalFile;
            }
            SendReply(&CreateReply, sizeof(CreateReply));
            break;

        case UMINT::WdfRequestCleanup:
        case UMINT::WdfRequestClose:
        case UMINT::WdfRequestFlushBuffers:
            ZeroMemory(&StatusReply, sizeof(StatusReply));
            StatusReply.NtStatus = Status;
            SendReply(&StatusReply, sizeof(StatusReply));
            break;

        default:
            ZeroMemory(&IoReply, sizeof(IoReply));
            IoReply.Header.NtStatus = Status;
            IoReply.Information = (ULONG64)m_Information;
            SendReply(&IoReply, sizeof(IoReply));
            break;
    }

    EnterCriticalSection(&m_BufferLock);
    FreeClientBuffers();
    LeaveCriticalSection(&m_BufferLock);

    if (m_OriginalType == UMINT::WdfRequestClose && m_OriginalFile != NULL && !m_OriginalFile->IsDriverCreated())
        m_OriginalFile->Release();
}

/* I/O requests never ask for the lower stack, so a completion message has nothing to resume */
VOID
HostIoIrp::OnLowerCompletion(
    _In_ PHOST_LPC_REQUEST Request,
    _In_ const WUDFMESSAGE_IRP_COMPLETION *Done)
{
    WUDFMESSAGE_IRP_COMPLETION_REPLY Reply;

    HOST_TRACE("WUDFHost: unexpected lower completion for %s request %I64u\n", HostIoTypeName(m_OriginalType), m_RequestId);

    ZeroMemory(&Reply, sizeof(Reply));
    Reply.Header.NtStatus = Done->IoStatus.Status;
    Reply.Information = (ULONG64)Done->IoStatus.Information;
    Reply.Parameters = Done->Parameters;
    Request->Port->FastReply(Request->MessageId, &Reply, sizeof(Reply));
}

VOID
HostIoIrp::CopyLocationParameters(
    _In_ ULONG From,
    _In_ ULONG To)
{
    m_IoLocations[To] = m_IoLocations[From];
}

/* The request type and parameters stay, like a cleared WDM location keeps its major code */
VOID
HostIoIrp::ClearLocationParameters(
    _In_ ULONG Index)
{
    m_IoLocations[Index].File = NULL;
    m_IoLocations[Index].Flags = WUDFX_IRP_STACK_FLAGS_NONE;
}

HRESULT STDMETHODCALLTYPE
HostIoIrp::QueryInterface(
    _In_ REFIID Iid,
    _Out_ PVOID *Object)
{
    if (IsEqualIID(Iid, IID_IUnknown) ||
        IsEqualIID(Iid, IID_IWudfIrp) ||
        IsEqualIID(Iid, IID_IWudfIoIrp) ||
        IsEqualIID(Iid, IID_IWudfIoIrp2))
    {
        *Object = static_cast<IWudfIoIrp2 *>(this);
        AddRef();
        return S_OK;
    }

    *Object = NULL;
    return E_NOINTERFACE;
}

VOID STDMETHODCALLTYPE
HostIoIrp::Deallocate(VOID)
{
    HOST_VERIFY_INTERNAL("Only driver created IRPs can be deallocated", m_DriverCreated);

    RemoveFromTable();
    Release();
}

VOID STDMETHODCALLTYPE
HostIoIrp::SetFileForNextIrpStackLocation(
    _In_opt_ IWudfFile *File)
{
    NextLocation()->File = HostFile::FromInterface(File);
}

VOID STDMETHODCALLTYPE
HostIoIrp::SetFrameworkFileObjectContext(
    _In_ IWudfDevice *Device,
    _In_opt_ IUnknown *Context)
{
    PHOST_IO_LOCATION Location = CurrentLocation();

    HOST_VERIFY_INTERNAL("SetFrameworkFileObjectContext can only be called for Create Irp",
                         Location->Type == UMINT::WdfRequestCreate && Location->File != NULL);
    if (Location->Type != UMINT::WdfRequestCreate || Location->File == NULL)
        return;

    Location->File->SetFrameworkContext(Device, Context);
}

UMINT::WDF_REQUEST_TYPE STDMETHODCALLTYPE
HostIoIrp::GetType(VOID)
{
    return CurrentLocation()->Type;
}

VOID STDMETHODCALLTYPE
HostIoIrp::SetTypeForNextStackLocation(
    _In_ UMINT::WDF_REQUEST_TYPE Type)
{
    NextLocation()->Type = Type;
}

IWudfFile * STDMETHODCALLTYPE
HostIoIrp::GetFile(VOID)
{
    HostFile *File = CurrentLocation()->File;

    return (File != NULL) ? static_cast<IWudfFile *>(File) : NULL;
}

VOID STDMETHODCALLTYPE
HostIoIrp::GetCreateParameters(
    _Out_opt_ PULONG Options,
    _Out_opt_ PUSHORT FileAttributes,
    _Out_opt_ PUSHORT ShareAccess,
    _Out_opt_ PULONG DesiredAccess)
{
    GetCreateParameters2(Options, FileAttributes, ShareAccess, NULL);

    if (DesiredAccess != NULL)
        *DesiredAccess = m_CreateSecurity.DesiredAccess;
}

VOID STDMETHODCALLTYPE
HostIoIrp::GetCreateParameters2(
    _Out_opt_ PULONG Options,
    _Out_opt_ PUSHORT FileAttributes,
    _Out_opt_ PUSHORT ShareAccess,
    _Out_opt_ PIO_SECURITY_CONTEXT *SecurityContext)
{
    PHOST_IO_LOCATION Location = CurrentLocation();

    if (Options != NULL)
        *Options = Location->Parameters.Create.Options;
    if (FileAttributes != NULL)
        *FileAttributes = Location->Parameters.Create.FileAttributes;
    if (ShareAccess != NULL)
        *ShareAccess = Location->Parameters.Create.ShareAccess;
    if (SecurityContext != NULL)
        *SecurityContext = Location->Parameters.Create.SecurityContext;
}

VOID STDMETHODCALLTYPE
HostIoIrp::GetOtherParameters(
    _Out_opt_ PVOID *Argument1,
    _Out_opt_ PVOID *Argument2,
    _Out_opt_ PVOID *Argument3,
    _Out_opt_ PVOID *Argument4)
{
    PHOST_IO_LOCATION Location = CurrentLocation();

    if (Argument1 != NULL)
        *Argument1 = Location->Other[0];
    if (Argument2 != NULL)
        *Argument2 = Location->Other[1];
    if (Argument3 != NULL)
        *Argument3 = Location->Other[2];
    if (Argument4 != NULL)
        *Argument4 = Location->Other[3];
}

VOID STDMETHODCALLTYPE
HostIoIrp::SetOtherParametersForNextStackLocation(
    _In_opt_ PVOID *Argument1,
    _In_opt_ PVOID *Argument2,
    _In_opt_ PVOID *Argument3,
    _In_opt_ PVOID *Argument4)
{
    PHOST_IO_LOCATION Location = NextLocation();

    if (Location->Type == UMINT::WdfRequestUndefined)
        Location->Type = UMINT::WdfRequestOther;

    if (Argument1 != NULL)
        Location->Other[0] = *Argument1;
    if (Argument2 != NULL)
        Location->Other[1] = *Argument2;
    if (Argument3 != NULL)
        Location->Other[2] = *Argument3;
    if (Argument4 != NULL)
        Location->Other[3] = *Argument4;
}

VOID STDMETHODCALLTYPE
HostIoIrp::GetDeviceIoControlParameters(
    _Out_opt_ PULONG IoControlCode,
    _Out_opt_ PULONG InputBufferLength,
    _Out_opt_ PULONG OutputBufferLength)
{
    PHOST_IO_LOCATION Location = CurrentLocation();

    if (IoControlCode != NULL)
        *IoControlCode = Location->Parameters.Ioctl.IoControlCode;
    if (InputBufferLength != NULL)
        *InputBufferLength = Location->Parameters.Ioctl.InputBufferLength;
    if (OutputBufferLength != NULL)
        *OutputBufferLength = Location->Parameters.Ioctl.OutputBufferLength;
}

VOID STDMETHODCALLTYPE
HostIoIrp::SetDeviceIoControlParametersForNextStackLocation(
    _In_ ULONG IoControlCode,
    _In_ ULONG InputBufferLength,
    _In_ ULONG OutputBufferLength)
{
    PHOST_IO_LOCATION Location = NextLocation();

    Location->Parameters.Ioctl.IoControlCode = IoControlCode;
    Location->Parameters.Ioctl.InputBufferLength = InputBufferLength;
    Location->Parameters.Ioctl.OutputBufferLength = OutputBufferLength;
}

VOID STDMETHODCALLTYPE
HostIoIrp::GetReadParameters(
    _Out_opt_ PULONG Length,
    _Out_opt_ PLONGLONG ByteOffset,
    _Out_opt_ PULONG Key)
{
    PHOST_IO_LOCATION Location = CurrentLocation();

    if (Length != NULL)
        *Length = Location->Parameters.ReadWrite.Length;
    if (ByteOffset != NULL)
        *ByteOffset = Location->Parameters.ReadWrite.ByteOffset;
    if (Key != NULL)
        *Key = Location->Parameters.ReadWrite.Key;
}

VOID STDMETHODCALLTYPE
HostIoIrp::SetReadParametersForNextStackLocation(
    _In_ ULONG Length,
    _In_opt_ PLONGLONG ByteOffset,
    _In_ ULONG Key)
{
    PHOST_IO_LOCATION Location = NextLocation();

    Location->Parameters.ReadWrite.Length = Length;
    Location->Parameters.ReadWrite.ByteOffset = (ByteOffset != NULL) ? *ByteOffset : 0;
    Location->Parameters.ReadWrite.Key = Key;
}

VOID STDMETHODCALLTYPE
HostIoIrp::GetWriteParameters(
    _Out_opt_ PULONG Length,
    _Out_opt_ PLONGLONG ByteOffset,
    _Out_opt_ PULONG Key)
{
    GetReadParameters(Length, ByteOffset, Key);
}

VOID STDMETHODCALLTYPE
HostIoIrp::SetWriteParametersForNextStackLocation(
    _In_ ULONG Length,
    _In_opt_ PLONGLONG ByteOffset,
    _In_ ULONG Key)
{
    SetReadParametersForNextStackLocation(Length, ByteOffset, Key);
}

/**
 * @brief Returns the buffers in use, fetching the client buffers on first use.
 */
HRESULT STDMETHODCALLTYPE
HostIoIrp::RetrieveBuffers(
    _Out_opt_ SIZE_T *InputBufferCb,
    _Out_opt_ PVOID *InputBuffer,
    _Out_opt_ SIZE_T *OutputBufferCb,
    _Out_opt_ PVOID *OutputBuffer)
{
    HRESULT Result;

    if (!m_CurrentBuffer.Valid)
    {
        Result = FetchClientBuffers();
        if (FAILED(Result))
        {
            HOST_TRACE("WUDFHost: buffers of request %I64u unavailable: 0x%lx\n", m_RequestId, Result);
            return Result;
        }

        m_CurrentBuffer = m_ClientBuffer;
    }

    if (InputBufferCb != NULL)
        *InputBufferCb = m_CurrentBuffer.Input.LengthCb;
    if (InputBuffer != NULL)
        *InputBuffer = m_CurrentBuffer.Input.Address;
    if (OutputBufferCb != NULL)
        *OutputBufferCb = m_CurrentBuffer.Output.LengthCb;
    if (OutputBuffer != NULL)
        *OutputBuffer = m_CurrentBuffer.Output.Address;

    return S_OK;
}

VOID STDMETHODCALLTYPE
HostIoIrp::SwapCurrentBuffer(
    _In_ BOOL IsInputBuffer,
    _In_ ULONG NewInputBufferCb,
    _In_opt_ PVOID NewInputBuffer,
    _In_ ULONG NewOutputBufferCb,
    _In_opt_ PVOID NewOutputBuffer,
    _Out_ PWUDFX_IRP_BUFFER_INFO OriginalBufferInfo)
{
    *OriginalBufferInfo = m_CurrentBuffer;

    m_CurrentBuffer.Valid = (IsInputBuffer != FALSE);
    m_CurrentBuffer.Input.Address = NewInputBuffer;
    m_CurrentBuffer.Input.LengthCb = NewInputBufferCb;
    m_CurrentBuffer.Output.Address = NewOutputBuffer;
    m_CurrentBuffer.Output.LengthCb = NewOutputBufferCb;
}

VOID STDMETHODCALLTYPE
HostIoIrp::RestoreCurrentBuffer(
    _In_ PWUDFX_IRP_BUFFER_INFO OriginalBufferInfo)
{
    m_CurrentBuffer = *OriginalBufferInfo;
    m_CurrentBuffer.Valid = (OriginalBufferInfo->Valid != FALSE);
}

BOOL STDMETHODCALLTYPE
HostIoIrp::IsFrom32BitProcess(VOID)
{
    return m_Is32Bit;
}

/**
 * @brief Puts a driver created request back to its fresh state for another send.
 */
VOID STDMETHODCALLTYPE
HostIoIrp::Reuse(
    _In_ HRESULT Status)
{
    ZeroMemory(&m_CurrentBuffer, sizeof(m_CurrentBuffer));
    ZeroMemory(m_Locations, m_LocationCount * sizeof(*m_Locations));
    ZeroMemory(m_IoLocations, m_LocationCount * sizeof(*m_IoLocations));

    m_Current = m_LocationCount;
    m_CurrentDevice = m_Owner;
    m_StatusHr = Status;
    m_Information = 0;
    m_PendingReturned = FALSE;
    m_Canceled = FALSE;
    m_CancelRoutine = NULL;
}

VOID STDMETHODCALLTYPE
HostIoIrp::GetFrameworkRelatedFileObjectContext(
    _In_ IWudfDevice *Device,
    _Out_ IUnknown **Context)
{
    PHOST_IO_LOCATION Location = CurrentLocation();

    *Context = NULL;

    HOST_VERIFY_INTERNAL("GetFrameworkRelatedFileObjectContext can only be called for Create Irp",
                         Location->Type == UMINT::WdfRequestCreate);

    if (Location->File != NULL && Location->File->GetRelated() != NULL)
        *Context = Location->File->GetRelated()->GetFrameworkContext(Device);
}

KPROCESSOR_MODE STDMETHODCALLTYPE
HostIoIrp::GetRequestorMode(VOID)
{
    return m_RequestorMode;
}

BOOL STDMETHODCALLTYPE
HostIoIrp::IsDriverCreated(VOID)
{
    return m_DriverCreated;
}

UMINT::WDF_DEVICE_IO_TYPE STDMETHODCALLTYPE
HostIoIrp::GetTransferMode(VOID)
{
    return m_TransferMode;
}

VOID STDMETHODCALLTYPE
HostIoIrp::SetFlagsForNextStackLocation(
    _In_ WUDFX_IRP_STACK_FLAGS Flags)
{
    NextLocation()->Flags = Flags;
}

VOID STDMETHODCALLTYPE
HostIoIrp::GetQuerySetInformationParameters(
    _Out_opt_ WDF_FILE_INFORMATION_CLASS *InformationClass,
    _Out_opt_ PULONG Length)
{
    PHOST_IO_LOCATION Location = CurrentLocation();

    if (InformationClass != NULL)
        *InformationClass = (WDF_FILE_INFORMATION_CLASS)Location->Parameters.QuerySet.InformationClass;
    if (Length != NULL)
        *Length = Location->Parameters.QuerySet.Length;
}

VOID STDMETHODCALLTYPE
HostIoIrp::SetQuerySetInformationParametersForNextStackLocation(
    _In_ WDF_FILE_INFORMATION_CLASS InformationClass,
    _In_ ULONG Length)
{
    PHOST_IO_LOCATION Location = NextLocation();

    Location->Parameters.QuerySet.InformationClass = (ULONG)InformationClass;
    Location->Parameters.QuerySet.Length = Length;
}

BOOL STDMETHODCALLTYPE
HostIoIrp::GetUserModeDriverInitiatedIo(VOID)
{
    return m_DriverInitiated;
}

VOID STDMETHODCALLTYPE
HostIoIrp::SetUserModeDriverInitiatedIo(
    _In_ BOOL IsUserModeDriverInitiated)
{
    m_DriverInitiated = (IsUserModeDriverInitiated != FALSE);
}

BOOL STDMETHODCALLTYPE
HostIoIrp::IsActivityIdSet(VOID)
{
    return m_ActivityIdSet;
}

LPCGUID STDMETHODCALLTYPE
HostIoIrp::GetActivityId(VOID)
{
    return &m_ActivityId;
}

VOID STDMETHODCALLTYPE
HostIoIrp::SetActivityId(
    _In_ LPCGUID ActivityId)
{
    m_ActivityId = *ActivityId;
    m_ActivityIdSet = TRUE;
}

/* The self target hands the request back to the device that holds it */
VOID STDMETHODCALLTYPE
HostIoIrp::PrepareToForwardToSelf(VOID)
{
    UMINT::WDF_REQUEST_TYPE Type;

    HOST_VERIFY_INTERNAL("m_CurrentDevice should not be NULL", m_CurrentDevice != NULL);

    CoreSetNext();
    m_Locations[m_Current].Device = m_CurrentDevice;

    Type = m_IoLocations[m_Current].Type;
    HOST_VERIFY_INTERNAL("Only Read/Write/IoControl may be forwarded to Self Target",
                         Type == UMINT::WdfRequestRead ||
                         Type == UMINT::WdfRequestWrite ||
                         Type == UMINT::WdfRequestDeviceIoControl);
}

/* Message handlers */

static
VOID
HostReplyCreate(
    _In_ PHOST_LPC_REQUEST Request,
    _In_ NTSTATUS Status)
{
    WUDFMESSAGE_CREATE_REPLY Reply;

    ZeroMemory(&Reply, sizeof(Reply));
    Reply.Header.NtStatus = Status;
    Request->Port->FastReply(Request->MessageId, &Reply, sizeof(Reply));
}

static
VOID
HostReplyIo(
    _In_ PHOST_LPC_REQUEST Request,
    _In_ NTSTATUS Status)
{
    WUDFMESSAGE_IO_REPLY Reply;

    ZeroMemory(&Reply, sizeof(Reply));
    Reply.Header.NtStatus = Status;
    Request->Port->FastReply(Request->MessageId, &Reply, sizeof(Reply));
}

/**
 * @brief WudfMsg_CREATE: builds the file and sends the create down from the top device.
 */
VOID
HostPortServer::OnCreate(
    _In_ PHOST_LPC_REQUEST Request)
{
    PWUDFMESSAGE_CREATE Message = (PWUDFMESSAGE_CREATE)Request->Body;
    HostStackObject *Stack = NULL;
    IWudfDevice *Top = NULL;
    HostFile *File = NULL;
    HostIoIrp *Irp = NULL;
    PCWSTR Name = NULL;
    HRESULT Result;

    if (Request->BodyCb < sizeof(*Message))
    {
        HostReplyCreate(Request, STATUS_INVALID_PARAMETER);
        return;
    }

    Stack = HostReferenceStackObject(Message->DevnodeContext);
    if (Stack != NULL)
        Top = Stack->GetTopDevice();

    if (Top == NULL)
    {
        HOST_TRACE("WUDFHost: CREATE request %I64u for stack %p without devices\n", Message->IoHeader.RequestId, Message->DevnodeContext);
        HostReplyCreate(Request, STATUS_INVALID_DEVICE_STATE);
        if (Stack != NULL)
            Stack->Release();
        return;
    }

    Top->AddRef();

    /* The name travels in the message view */
    if (Message->FileNameByteLength != 0)
    {
        if (Request->ViewBase == NULL || Message->FileNameByteLength > Request->ViewSize)
        {
            Result = HRESULT_FROM_NT(STATUS_INSUFFICIENT_RESOURCES);
            goto Fail;
        }

        Name = (PCWSTR)Request->ViewBase;
    }

    Result = HostFile::Create(Stack,
                              Top->GetStackSize(),
                              Name,
                              (SIZE_T)Message->FileNameByteLength,
                              Message->InitiatorProcessId,
                              HostFile::FromCreateContext(Message->RelatedCreateContext),
                              Message->RdFileObjectContext,
                              FALSE,
                              &File);
    if (FAILED(Result))
        goto Fail;

    Result = HostIoIrp::CreateReflected(Stack, Top, Request, File, 0, 0, UMINT::WdfDeviceIoBuffered, &Irp);
    if (FAILED(Result))
        goto Fail;

    HOST_TRACE("WUDFHost: CREATE request %I64u for %S to the framework, file %p, mode %d, pid %lu\n",
               Message->IoHeader.RequestId,
               (File->GetName() != NULL) ? File->GetName() : L"",
               File,
               Message->IoHeader.RequestorMode,
               Message->IoHeader.ProcessId);

    Irp->InsertInTable();
    Irp->ForwardEx(Top);
    Irp->Release();
    File->Release();
    Top->Release();
    Stack->Release();
    return;

Fail:
    HOST_TRACE("WUDFHost: CREATE request %I64u failed in the host: 0x%lx\n", Message->IoHeader.RequestId, Result);
    HostReplyCreate(Request, HostNtStatusFromHr(Result));

    if (File != NULL)
        File->Release();
    Top->Release();
    Stack->Release();
}

/**
 * @brief WudfMsg_CLEANUP and WudfMsg_CLOSE for a file the host created.
 */
VOID
HostPortServer::OnCloseOrCleanup(
    _In_ PHOST_LPC_REQUEST Request)
{
    PWUDFMESSAGE_CLEANUP Message = (PWUDFMESSAGE_CLEANUP)Request->Body;
    BOOLEAN IsClose = (Request->Body->Message == WudfMsg_CLOSE);
    HostStackObject *Stack;
    IWudfDevice *Top;
    HostFile *File;
    HostIoIrp *Irp = NULL;
    HRESULT Result;

    C_ASSERT(sizeof(WUDFMESSAGE_CLEANUP) == sizeof(WUDFMESSAGE_CLOSE));

    if (Request->BodyCb < sizeof(*Message))
    {
        HostReplyStatus(Request, STATUS_INVALID_PARAMETER);
        return;
    }

    File = HostFile::FromCreateContext(Message->CreateContext);
    if (File == NULL)
    {
        HOST_TRACE("WUDFHost: %s request %I64u names no host file (%p)\n",
                   IsClose ? "CLOSE" : "CLEANUP",
                   Message->IoHeader.RequestId,
                   Message->CreateContext);
        HostReplyStatus(Request, STATUS_INVALID_PARAMETER);
        return;
    }

    Stack = File->GetStack();
    Top = Stack->GetTopDevice();
    if (Top == NULL)
    {
        /* The devices are gone; nothing above the kernel can still hold the file */
        HostReplyStatus(Request, STATUS_SUCCESS);
        if (IsClose)
            File->Release();
        return;
    }

    Top->AddRef();

    Result = HostIoIrp::CreateReflected(Stack, Top, Request, File, 0, 0, UMINT::WdfDeviceIoBuffered, &Irp);
    if (FAILED(Result))
    {
        HOST_TRACE("WUDFHost: %s request %I64u failed in the host: 0x%lx\n",
                   IsClose ? "CLOSE" : "CLEANUP",
                   Message->IoHeader.RequestId,
                   Result);
        HostReplyStatus(Request, HostNtStatusFromHr(Result));
        if (IsClose)
            File->Release();
        Top->Release();
        return;
    }

    HOST_TRACE("WUDFHost: %s request %I64u for file %p to the framework\n",
               IsClose ? "CLOSE" : "CLEANUP",
               Message->IoHeader.RequestId,
               File);

    Irp->InsertInTable();
    Irp->ForwardEx(Top);
    Irp->Release();
    Top->Release();
}

/**
 * @brief READ, WRITE, IOCONTROL, FLUSH and the file information requests.
 */
VOID
HostPortServer::OnIo(
    _In_ PHOST_LPC_REQUEST Request)
{
    PWUDFMESSAGE_IO Message = (PWUDFMESSAGE_IO)Request->Body;
    ULONG Type = Request->Body->Message;
    UMINT::WDF_DEVICE_IO_TYPE TransferMode = UMINT::WdfDeviceIoBuffered;
    HostStackObject *Stack = NULL;
    IWudfDevice *Top = NULL;
    HostFile *File = NULL;
    HostIoIrp *Irp = NULL;
    ULONG InputCb = 0;
    ULONG OutputCb = 0;
    HRESULT Result;

    /* FLUSH carries only the prefix every I/O message shares */
    if (Request->BodyCb < ((Type == WudfMsg_FLUSH) ? sizeof(WUDFMESSAGE_FLUSH) : sizeof(WUDFMESSAGE_IO)))
    {
        HostReplyIo(Request, STATUS_INVALID_PARAMETER);
        return;
    }

    if (Message->ContextType == WudfIoMessageContextFile)
    {
        File = HostFile::FromCreateContext(Message->Context.CreateContext);
        if (File != NULL)
        {
            Stack = File->GetStack();
            Stack->AddRef();
        }
    }
    else
    {
        Stack = HostReferenceStackObject(Message->Context.DevnodeContext);
    }

    if (Stack != NULL)
        Top = Stack->GetTopDevice();

    if (Top == NULL)
    {
        HOST_TRACE("WUDFHost: %s request %I64u has no device stack (context %p, type %u)\n",
                   HostIoTypeName(HostIoTypeFromMessage(Type)),
                   Message->IoHeader.RequestId,
                   Message->Context.CreateContext,
                   (ULONG)Message->ContextType);
        HostReplyIo(Request, (File == NULL && Message->ContextType == WudfIoMessageContextFile) ?
                             STATUS_INVALID_PARAMETER : STATUS_INVALID_DEVICE_STATE);
        if (Stack != NULL)
            Stack->Release();
        return;
    }

    Top->AddRef();

    switch (Type)
    {
        case WudfMsg_READ:
        case WudfMsg_QUERY_INFORMATION_FILE:
            OutputCb = Message->BufferCb[IrpBufferIndexPrimary];
            break;
        case WudfMsg_WRITE:
        case WudfMsg_SET_INFORMATION_FILE:
            InputCb = Message->BufferCb[IrpBufferIndexPrimary];
            break;
        case WudfMsg_IOCONTROL:
            InputCb = Message->BufferCb[IrpBufferIndexPrimary];
            OutputCb = Message->BufferCb[IrpBufferIndexSecondary];
            break;
        default:
            break;
    }

    /* Only data requests can use buffers the reflector mapped */
    if (Message->IoHeader.DirectMappedTransfer &&
        (Type == WudfMsg_READ || Type == WudfMsg_WRITE || Type == WudfMsg_IOCONTROL))
    {
        TransferMode = UMINT::WdfDeviceIoDirect;
    }

    Result = HostIoIrp::CreateReflected(Stack, Top, Request, File, InputCb, OutputCb, TransferMode, &Irp);
    if (FAILED(Result))
    {
        HOST_TRACE("WUDFHost: %s request %I64u failed in the host: 0x%lx\n",
                   HostIoTypeName(HostIoTypeFromMessage(Type)),
                   Message->IoHeader.RequestId,
                   Result);
        HostReplyIo(Request, HostNtStatusFromHr(Result));
        Top->Release();
        Stack->Release();
        return;
    }

    if (Type == WudfMsg_IOCONTROL)
    {
        HOST_TRACE("WUDFHost: IOCTL 0x%lx request %I64u to the framework, file %p, mode %d, pid %lu, in 0x%lx out 0x%lx%s\n",
                   Message->Ioctl.IoControlCode,
                   Message->IoHeader.RequestId,
                   File,
                   Message->IoHeader.RequestorMode,
                   Message->IoHeader.ProcessId,
                   InputCb,
                   OutputCb,
                   (TransferMode == UMINT::WdfDeviceIoDirect) ? ", mapped" : "");
    }
    else
    {
        HOST_TRACE("WUDFHost: %s request %I64u to the framework, file %p, mode %d, pid %lu, in 0x%lx out 0x%lx\n",
                   HostIoTypeName(HostIoTypeFromMessage(Type)),
                   Message->IoHeader.RequestId,
                   File,
                   Message->IoHeader.RequestorMode,
                   Message->IoHeader.ProcessId,
                   InputCb,
                   OutputCb);
    }

    Irp->InsertInTable();
    Irp->ForwardEx(Top);
    Irp->Release();
    Top->Release();
    Stack->Release();
}

/**
 * @brief WudfMsg_Cancel: answers at once, then runs the cancel routine of the request.
 * A request the host does not hold yet makes the reflector try again.
 */
VOID
HostPortServer::OnCancel(
    _In_ PHOST_LPC_REQUEST Request)
{
    PWUDFMESSAGE_CANCEL Message = (PWUDFMESSAGE_CANCEL)Request->Body;
    WUDFMESSAGE_CANCEL_REPLY Reply;
    HostIrpCore *Irp = NULL;
    BOOL Canceled;

    if (Request->BodyCb >= sizeof(*Message))
        Irp = HostReferenceIrpByRequest(Message->RequestIdToCancel);

    ZeroMemory(&Reply, sizeof(Reply));
    Reply.Header.NtStatus = (Irp != NULL) ? STATUS_SUCCESS : STATUS_RETRY;
    Request->Port->FastReply(Request->MessageId, &Reply, sizeof(Reply));

    if (Irp == NULL)
    {
        HOST_TRACE("WUDFHost: cancel of unknown request %I64u, retry\n",
                   (Request->BodyCb >= sizeof(*Message)) ? Message->RequestIdToCancel : 0);
        return;
    }

    Canceled = Irp->CancelFromKernel();
    HOST_TRACE("WUDFHost: cancel of request %I64u: %s\n",
               Message->RequestIdToCancel,
               Canceled ? "cancel routine ran" : "no cancel routine");

    Irp->Dereference();
}
