/*
 * PROJECT:     ReactOS Remote Desktop
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     One RDP connection as termsrv sees it
 */

#include "rdpcorets.h"
#include <aclapi.h>
#include <rdpidd_ioctl.h>
#include <sddl.h>
#include <strsafe.h>

/* DPRINT1 for the boot log, ERR and TRACE stay on the wine channel */
#undef UNIMPLEMENTED
#undef ERR_
#undef WARN_
#undef TRACE_
#define NDEBUG
#include <debug.h>

WINE_DEFAULT_DEBUG_CHANNEL(rdpcorets);

#define RDP_WINSTATIONS_KEY     L"System\\CurrentControlSet\\Control\\Terminal Server\\WinStations"
#define RDP_DEFAULT_LISTENER    L"RDP-Tcp"
#define RDP_IDD_HARDWARE_ID     L"RdpIdd_IndirectDisplay"
#define RDP_VIDEO_DEVICE        L"\\\\.\\GLOBALROOT\\Device\\RdpVideoMiniport0"

struct RDP_DISPLAY_SURFACE
{
    ULONGLONG Id;
    PBYTE View;
    ULONG Width;
    ULONG Height;
    ULONG Stride;
    RECT Dirty;
    ULONG Monitor;
    BOOL Move;
    POINT Source;
    BOOL Pending;
};

struct RDP_DISPLAY_LINK
{
    IRdpWdStack *Stack;
    HANDLE Worker;
    PVOID Cursor;
    RDP_DISPLAY_SURFACE Surfaces[RDP_MAX_MONITORS];
    HANDLE Device;
    HANDLE Section;
    PVOID View;
    HANDLE Ready;
    HANDLE Empty;
    HANDLE Abort;
    HANDLE Lock;
};

struct RDP_UPDATE_CHANNEL
{
    RDPIDD_CMD_HEADER Header;
    ULONG Capacity;
    WCHAR Section[260];
    WCHAR Ready[260];
    WCHAR Empty[260];
    WCHAR Abort[260];
    WCHAR Lock[260];
};

struct RDP_DISPLAY_OUTPUT
{
    RDPIDD_MONITOR_ENTRY Entry;
    RDPIDD_FIELD_PLACEMENT_DATA Placement;
    RDPIDD_FIELD_SCALE_DATA Scale;
    RDPIDD_FIELD_PHYSICAL_SIZE_DATA Physical;
    RDPIDD_FIELD_CONTAINER_DATA Container;
};

C_ASSERT(sizeof(RDP_UPDATE_CHANNEL) == 2616);
C_ASSERT(sizeof(RDP_DISPLAY_OUTPUT) == 136);

struct RDP_UPDATE_RING
{
    volatile LONG ReadOffset;
    volatile LONG Available;
    ULONG Reserved[4];
    volatile LONG Waiting;
    volatile LONG Wrap;
    ULONG Signature;
};

struct RDP_UPDATE_BLOCK
{
    ULONG Signature;
    ULONG Charge;
    ULONG Length;
    ULONG Next;
    ULONG Flags;
    ULONG Reserved;
};

C_ASSERT(sizeof(RDP_UPDATE_BLOCK) == 24);

static
PVOID
RdpMapDisplaySection(
    _In_reads_(64) const WCHAR *Name,
    _In_ ULONG Size)
{
    HANDLE Section;
    PVOID View;

    SIZE_T Length;
    if (!Size || Size > 0x40000000 || FAILED(StringCchLengthW(Name, 64, &Length)) ||
        Length <= 7 || wcsncmp(Name, L"Global\\", 7))
        return NULL;

    Section = OpenFileMappingW(FILE_MAP_READ, FALSE, Name);
    if (!Section)
        return NULL;

    View = MapViewOfFile(Section, FILE_MAP_READ, 0, 0, Size);
    CloseHandle(Section);
    return View;
}

static
VOID
RdpProcessDisplayUpdate(
    _Inout_ RDP_DISPLAY_LINK *Link,
    _In_reads_bytes_(Length) const ULONG *Data,
    _In_ ULONG Length)
{
    ULONGLONG Id;
    RDP_DISPLAY_SURFACE *Surface = NULL;
    RDP_DISPLAY_SURFACE *Free = NULL;

    if (Data[0] == 16 && Length == 36)
    {
        for (auto &Candidate : Link->Surfaces)
        {
            if (Candidate.View && Candidate.Monitor == Data[4])
                Candidate.Pending = FALSE;
        }
        return;
    }

    if (Data[0] == 20 && Length == 148)
    {
        PVOID Cursor = RdpMapDisplaySection((const WCHAR *)&Data[4], Data[36]);
        if (Link->Cursor)
            UnmapViewOfFile(Link->Cursor);
        Link->Cursor = Cursor;
        DPRINT1("rdpcorets: cursor section %lu bytes, mapped %u\n", Data[36], Cursor != NULL);
        return;
    }

    if (Data[0] == 19 && Length == 180)
        CopyMemory(&Id, &Data[40], sizeof(Id));
    else if (Data[0] == 11 && Length == 24)
        CopyMemory(&Id, &Data[4], sizeof(Id));
    else if ((Data[0] == 0 && (Length == 68 || Length == 120)) ||
             (Data[0] == 15 && Length == 28))
        CopyMemory(&Id, &Data[5], sizeof(Id));
    else
        return;

    for (auto &Candidate : Link->Surfaces)
    {
        if (!Candidate.View)
            Free = &Candidate;
        else if (Candidate.Id == Id)
            Surface = &Candidate;
    }

    if (Data[0] == 19)
    {
        ULONG Width = Data[38], Height = Data[37], Stride = Data[39];
        if (!Surface)
            Surface = Free;
        if (!Surface || !Width || !Height || Width > 32766 || Height > 32766 ||
            Stride < Width * 4 || Stride > Data[36] / Height)
        {
            return;
        }

        PBYTE View = (PBYTE)RdpMapDisplaySection((const WCHAR *)&Data[4], Data[36]);
        DPRINT1("rdpcorets: surface %I64u %lux%lu stride %lu, mapped %u\n",
                Id, Width, Height, Stride, View != NULL);
        if (Surface->View)
            UnmapViewOfFile(Surface->View);
        *Surface = {Id, View, Width, Height, Stride, {}, MAXDWORD};
    }
    else if (Surface && Data[0] == 15 && Data[4] < RDP_MAX_MONITORS)
    {
        Surface->Monitor = Data[4];
        Surface->Move = FALSE;
        Surface->Dirty = {0, 0, (LONG)Surface->Width, (LONG)Surface->Height};
        DPRINT1("rdpcorets: surface %I64u mapped to monitor %lu\n", Id, Surface->Monitor);
    }
    else if (Surface && Data[0] == 11)
    {
        UnmapViewOfFile(Surface->View);
        ZeroMemory(Surface, sizeof(*Surface));
    }
    else if (Surface)
    {
        RECT Area, Bounds = {0, 0, (LONG)Surface->Width, (LONG)Surface->Height};
        CopyMemory(&Area, &Data[9], sizeof(Area));
        RECT Clipped;
        if (!IntersectRect(&Clipped, &Area, &Bounds))
            return;

        Surface->Move = Length == 120 && Data[4] == 2 &&
                        IsRectEmpty(&Surface->Dirty) && EqualRect(&Area, &Clipped) &&
                        Data[17] <= Surface->Width - (Area.right - Area.left) &&
                        Data[18] <= Surface->Height - (Area.bottom - Area.top);
        if (Surface->Move)
        {
            Surface->Source.x = Data[17];
            Surface->Source.y = Data[18];
        }
        Surface->Pending = TRUE;
        UnionRect(&Surface->Dirty, &Surface->Dirty, &Clipped);
    }
}

static
DWORD
WINAPI
RdpDisplayWorker(
    _In_ PVOID Context)
{
    RDP_DISPLAY_LINK *Link = (RDP_DISPLAY_LINK *)Context;
    RDP_UPDATE_RING *Ring = (RDP_UPDATE_RING *)Link->View;
    HANDLE Events[] = {Link->Abort, Link->Ready};
    const ULONG First = 608344;
    const ULONG Limit = 0x100000;
    ULONG Seen = 0;
    ULONG Wraps = 0;

    DWORD Timeout = INFINITE;
    BOOL Presented = FALSE;

    for (;;)
    {
        DWORD Wait = WaitForMultipleObjects(ARRAYSIZE(Events), Events, FALSE, Timeout);
        if (Wait != WAIT_OBJECT_0 + 1 && Wait != WAIT_TIMEOUT)
            break;

        Timeout = INFINITE;
        while (WaitForSingleObject(Link->Abort, 0) == WAIT_TIMEOUT)
        {
            ULONG Available = InterlockedCompareExchange(&Ring->Available, 0, 0);
            ULONG Offset = Ring->ReadOffset;
            RDP_UPDATE_BLOCK Block;
            ULONG Data[165];

            if (Available == Limit - First)
                break;
            if (Ring->Signature != 0x64755453 || Available > Limit - First ||
                Offset < First || Offset > Limit)
            {
                goto Invalid;
            }

            ULONG Padding = 0;
            if ((ULONG)Ring->Wrap == Offset)
            {
                Padding = Limit - Offset;
                Offset = First;
                InterlockedExchange(&Ring->Wrap, 0);
                if (!Wraps++)
                    DPRINT1("rdpcorets: RdpAvenc update buffer wrapped\n");
            }
            if (Limit - Offset < sizeof(Block))
                goto Invalid;

            PBYTE Address = (PBYTE)Link->View + Offset;
            CopyMemory(&Block, Address, sizeof(Block));
            if (Block.Signature != 0x62755453 || !(Block.Flags & 1) ||
                Block.Length < 16 || Block.Length > Limit - Offset - sizeof(Block) ||
                Block.Next != Offset + sizeof(Block) + Block.Length ||
                Block.Charge != Padding + sizeof(Block) + Block.Length ||
                Block.Charge > Limit - First - Available)
            {
                goto Invalid;
            }

            CopyMemory(Data, Address + sizeof(Block), min(Block.Length, sizeof(Data)));
            if (Data[1] != Block.Length)
                goto Invalid;

            if (Seen < 32)
            {
                DPRINT1("rdpcorets: RdpAvenc update %lu type %lu size %lu\n", Seen, Data[0], Data[1]);
                Seen++;
            }
            RdpProcessDisplayUpdate(Link, Data, min(Block.Length, sizeof(Data)));
            ZeroMemory(Address, sizeof(Block));
            InterlockedExchange(&Ring->ReadOffset, Block.Next);
            InterlockedExchangeAdd(&Ring->Available, Block.Charge);
        }
        if (InterlockedExchange(&Ring->Waiting, 0))
            SetEvent(Link->Empty);

        for (auto &Surface : Link->Surfaces)
        {
            if (!Surface.View || Surface.Monitor == MAXDWORD || IsRectEmpty(&Surface.Dirty))
                continue;

            if (Surface.Pending && Wait != WAIT_TIMEOUT)
            {
                Timeout = 33;
                continue;
            }

            if (WaitForSingleObject(Link->Abort, 0) != WAIT_TIMEOUT)
                return ERROR_SUCCESS;

            RDP_WD_UPDATE Update = {Surface.View, Surface.Width, Surface.Height, Surface.Stride,
                                    Surface.Monitor, Surface.Dirty, Surface.Move, Surface.Source};
            HRESULT hr = Link->Stack->PresentDisplay(&Update);
            if (hr == S_FALSE)
            {
                Timeout = 33;
                continue;
            }
            if (FAILED(hr))
            {
                DPRINT1("rdpcorets: RDPGFX frame failed 0x%08lx\n", hr);
                return ERROR_WRITE_FAULT;
            }
            if (!Presented)
            {
                DPRINT1("rdpcorets: first RDPGFX frame sent for surface %I64u\n", Surface.Id);
                Presented = TRUE;
            }
            SetRectEmpty(&Surface.Dirty);
            Surface.Pending = FALSE;
            Surface.Move = FALSE;
        }
    }
    return ERROR_SUCCESS;

Invalid:
    DPRINT1("rdpcorets: invalid RdpAvenc ring signature 0x%lx offset %ld available %ld\n",
            Ring->Signature, Ring->ReadOffset, Ring->Available);
    SetEvent(Link->Abort);
    return ERROR_INVALID_DATA;
}

static
VOID
RdpCloseDisplay(
    _In_opt_ RDP_DISPLAY_LINK *Link)
{
    if (!Link)
        return;

    if (Link->Abort)
        SetEvent(Link->Abort);
    if (Link->Worker)
    {
        WaitForSingleObject(Link->Worker, INFINITE);
        CloseHandle(Link->Worker);
    }
    for (auto &Surface : Link->Surfaces)
    {
        if (Surface.View)
            UnmapViewOfFile(Surface.View);
    }
    if (Link->Cursor)
        UnmapViewOfFile(Link->Cursor);
    CloseHandle(Link->Device);
    if (Link->View)
        UnmapViewOfFile(Link->View);

    HANDLE Objects[] = {Link->Section, Link->Ready, Link->Empty, Link->Abort, Link->Lock};
    for (HANDLE Object : Objects)
    {
        if (Object)
            CloseHandle(Object);
    }
    delete Link;
}

static
HRESULT
RdpDisplayCommand(
    _In_ HANDLE Device,
    _In_ DWORD Code,
    _In_ RDPIDD_CMD_HEADER *Request,
    _Out_opt_ RDPIDD_BIND_REPLY *Reply = NULL)
{
    DWORD Returned = 0;
    DWORD Expected = Reply ? sizeof(*Reply) : 0;
    HRESULT hr = S_OK;

    DPRINT1("rdpcorets: RdpIdd ioctl 0x%lx command 0x%lx size %lu\n",
            Code, Request->Command, Request->Size);
    if (!DeviceIoControl(Device, Code, Request, Request->Size, Reply, Expected, &Returned, NULL))
        hr = HRESULT_FROM_WIN32(GetLastError());
    else if (Reply && Returned != Expected)
        hr = E_FAIL;

    DPRINT1("rdpcorets: RdpIdd command 0x%lx returned %lu bytes, 0x%08lx\n",
            Request->Command, Returned, hr);
    return hr;
}

/* The encoder queries the service's silo before opening the update channel. */
static
BOOL
CALLBACK
RdpAllowEncoderQuery(
    _Inout_ PINIT_ONCE Once,
    _Inout_opt_ PVOID Parameter,
    _Outptr_opt_result_maybenull_ PVOID *Context)
{
    BYTE Service[SECURITY_MAX_SID_SIZE];
    DWORD SidSize = sizeof(Service);
    PSECURITY_DESCRIPTOR Descriptor = NULL;
    PACL Original = NULL;
    PACL Updated = NULL;
    ACL_SIZE_INFORMATION Info;
    DWORD Size;
    DWORD Error;

    UNREFERENCED_PARAMETER(Once);
    UNREFERENCED_PARAMETER(Parameter);
    UNREFERENCED_PARAMETER(Context);

    if (!CreateWellKnownSid(WinLocalServiceSid, NULL, Service, &SidSize))
        return FALSE;

    Error = GetSecurityInfo(GetCurrentProcess(), SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION,
                            NULL, NULL, &Original, NULL, &Descriptor);
    if (Error != ERROR_SUCCESS || !Original)
        goto Cleanup;

    if (!GetAclInformation(Original, &Info, sizeof(Info), AclSizeInformation))
    {
        Error = GetLastError();
        goto Cleanup;
    }

    /* Append after all existing entries, including inherited denies. */
    Size = Info.AclBytesInUse + FIELD_OFFSET(ACCESS_ALLOWED_ACE, SidStart) + SidSize;
    if (Size > MAXWORD)
    {
        Error = ERROR_ALLOTTED_SPACE_EXCEEDED;
        goto Cleanup;
    }
    Updated = (PACL)LocalAlloc(LPTR, Size);
    if (!Updated)
    {
        Error = ERROR_OUTOFMEMORY;
        goto Cleanup;
    }
    CopyMemory(Updated, Original, Info.AclBytesInUse);
    Updated->AclSize = (WORD)Size;
    if (!AddAccessAllowedAce(Updated, Updated->AclRevision, PROCESS_QUERY_LIMITED_INFORMATION, Service))
    {
        Error = GetLastError();
        goto Cleanup;
    }

    Error = SetSecurityInfo(GetCurrentProcess(), SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION,
                            NULL, NULL, Updated, NULL);

Cleanup:
    LocalFree(Updated);
    LocalFree(Descriptor);
    if (Error != ERROR_SUCCESS)
        SetLastError(Error);
    return Error == ERROR_SUCCESS;
}

static
HRESULT
RdpCreateUpdateChannel(
    _Inout_ RDP_DISPLAY_LINK *Link,
    _In_ ULONG SessionId)
{
    static INIT_ONCE EncoderQuery = INIT_ONCE_STATIC_INIT;
    static LONG Serial;
    RDP_UPDATE_CHANNEL Channel = {{sizeof(Channel), 0, 1}, 0x100000};
    struct
    {
        PCWSTR Prefix;
        PWSTR Name;
        PHANDLE Handle;
        BOOL Manual;
        BOOL Signaled;
    } Objects[] =
    {
        {L"RdpUpdateBuffer", Channel.Section, &Link->Section, FALSE, FALSE},
        {L"RdpUpdateReadyEvent", Channel.Ready, &Link->Ready, FALSE, FALSE},
        {L"RdpUpdateBufferEmptyEvent", Channel.Empty, &Link->Empty, FALSE, FALSE},
        {L"RdpWaitAbortEvent", Channel.Abort, &Link->Abort, TRUE, FALSE},
        {L"RdpPipeLockevent", Channel.Lock, &Link->Lock, FALSE, TRUE}
    };
    SECURITY_ATTRIBUTES Attributes = {sizeof(Attributes), NULL, FALSE};
    WCHAR Name[260];
    HRESULT hr = S_OK;

    if (!InitOnceExecuteOnce(&EncoderQuery, RdpAllowEncoderQuery, NULL, NULL))
        return HRESULT_FROM_WIN32(GetLastError());

    for (auto &Object : Objects)
    {
        BOOL Mapping = Object.Handle == &Link->Section;
        PCWSTR Access = Mapping ? L"D:P(A;;GA;;;SY)(A;;0x6;;;LS)"
                                : L"D:P(A;;GA;;;SY)(A;;0x100002;;;LS)";
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(Access, SDDL_REVISION_1,
                                                                 &Attributes.lpSecurityDescriptor, NULL))
            return HRESULT_FROM_WIN32(GetLastError());

        for (ULONG Attempt = 0; Attempt < 32; Attempt++)
        {
            hr = StringCchPrintfW(Name, ARRAYSIZE(Name), L"Global\\%s-Session%lu-%ld",
                                  Object.Prefix, SessionId, InterlockedIncrement(&Serial));
            if (FAILED(hr))
                break;

            SetLastError(ERROR_SUCCESS);
            HANDLE Handle = Mapping ? CreateFileMappingW(INVALID_HANDLE_VALUE, &Attributes,
                                                         PAGE_READWRITE, 0, Channel.Capacity, Name)
                                    : CreateEventW(&Attributes, Object.Manual, Object.Signaled, Name);
            DWORD Error = GetLastError();
            if (!Handle)
            {
                hr = HRESULT_FROM_WIN32(Error);
                break;
            }
            if (Error != ERROR_ALREADY_EXISTS)
            {
                *Object.Handle = Handle;
                hr = StringCchCopyW(Object.Name, 260, Name + ARRAYSIZE(L"Global\\") - 1);
                break;
            }
            CloseHandle(Handle);
            hr = HRESULT_FROM_WIN32(Error);
        }
        LocalFree(Attributes.lpSecurityDescriptor);
        if (FAILED(hr))
            return hr;
    }

    Link->View = MapViewOfFile(Link->Section, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, Channel.Capacity);
    if (!Link->View)
        return HRESULT_FROM_WIN32(GetLastError());

    return RdpDisplayCommand(Link->Device, IOCTL_RDPIDD_ENCODER_REQUEST, &Channel.Header);
}

static
HRESULT
RdpConfigureOutputs(
    _In_ HANDLE Device,
    _In_ const RDP_WD_LAYOUT *Layout)
{
    struct
    {
        RDPIDD_SET_MONITORS_REQUEST Request;
        RDP_DISPLAY_OUTPUT Outputs[RDP_MAX_MONITORS];
    } Packet = {};
    ULONG Size = sizeof(Packet.Request) + Layout->Count * sizeof(*Packet.Outputs);

    Packet.Request.Header = {Size, 0, RDPIDD_CMD_SET_MONITORS};
    Packet.Request.LayoutKind = RDPIDD_LAYOUT_FULL;
    for (ULONG i = 0; i < Layout->Count; i++)
    {
        const RDP_MONITOR_DEF &Monitor = Layout->Monitors[i];
        RDP_DISPLAY_OUTPUT &Output = Packet.Outputs[i];
        Output.Entry.Size = sizeof(Output);
        Output.Entry.Action = RDPIDD_MONITOR_ADD;
        CopyMemory(Output.Entry.MonitorId + 12, &i, sizeof(i));
        Output.Placement.Field = {sizeof(Output.Placement), RDPIDD_FIELD_PLACEMENT};
        Output.Placement.Left = Monitor.Left;
        Output.Placement.Top = Monitor.Top;
        Output.Placement.Width = Monitor.Right - Monitor.Left + 1;
        Output.Placement.Height = Monitor.Bottom - Monitor.Top + 1;
        Output.Placement.RefreshNumerator = 32;
        Output.Placement.RefreshDenominator = 1;
        Output.Placement.VSyncDivider = 1;
        Output.Placement.ColorMode = 1;
        Output.Scale.Field = {sizeof(Output.Scale), RDPIDD_FIELD_SCALE};
        Output.Scale.ScaleFactor = 100;
        Output.Scale.Reserved = 100;
        Output.Physical.Field = {sizeof(Output.Physical), RDPIDD_FIELD_PHYSICAL_SIZE};
        Output.Container.Field = {sizeof(Output.Container), RDPIDD_FIELD_CONTAINER};
    }

    return RdpDisplayCommand(Device, IOCTL_RDPIDD_DEFERRED_COMMAND, &Packet.Request.Header);
}

static
HRESULT
RdpStartDisplay(
    _Inout_ RDP_DISPLAY_LINK *Link,
    _In_ ULONG SessionId,
    _In_ IRdpWdStack *Stack)
{
    RDPIDD_BIND_REQUEST Bind = {{sizeof(Bind), 0, RDPIDD_CMD_BIND}, RDPIDD_SESSION_DESKTOP, 0};
    RDPIDD_BIND_REPLY Reply = {};
    RDPIDD_LOAD_ENCODER_REQUEST Encoder =
    {
        {sizeof(Encoder), 0, RDPIDD_CMD_LOAD_ENCODER},
        L"RdpAvenc.dll",
        {0x6e411524, 0x8869, 0x4bd9, {0xaa, 0xfb, 0x86, 0x3b, 0x64, 0xaa, 0xd0, 0x66}}
    };
    RDPIDD_CMD_VALUE GpuMode = {{sizeof(GpuMode), 0, 2}, FALSE};
    RDP_WD_LAYOUT Layout;
    HRESULT hr;

    hr = RdpDisplayCommand(Link->Device, IOCTL_RDPIDD_COMMAND, &Bind.Header, &Reply);
    if (FAILED(hr))
        return hr;

    DPRINT1("rdpcorets: session %lu RdpIdd version 0x%lx revision %lu\n",
            SessionId, Reply.DriverVersion, Reply.DriverRevision);
    BOOL LegacyV4 = Reply.DriverVersion == 0x1501 || Reply.DriverVersion == 0x1700 ||
                    Reply.DriverVersion == 0x1800;
    if (!(Reply.DriverVersion >= 0x1900 && Reply.DriverRevision) &&
        !(LegacyV4 && Reply.DriverRevision >= 3))
        return HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);

    hr = RdpDisplayCommand(Link->Device, IOCTL_RDPIDD_COMMAND, &Encoder.Header);
    if (FAILED(hr))
        return hr;

    hr = RdpCreateUpdateChannel(Link, SessionId);
    if (FAILED(hr))
        return hr;

    hr = RdpDisplayCommand(Link->Device, IOCTL_RDPIDD_DEFERRED_ENCODER_REQUEST, &GpuMode.Header);
    if (FAILED(hr))
        return hr;

    Link->Stack = Stack;
    Link->Worker = CreateThread(NULL, 0, RdpDisplayWorker, Link, 0, NULL);
    if (!Link->Worker)
        return HRESULT_FROM_WIN32(GetLastError());

    Stack->GetDisplayLayout(&Layout);
    return RdpConfigureOutputs(Link->Device, &Layout);
}

CUMRDPConnection::CUMRDPConnection(
    _In_ CUMRDPProtocolManager *Manager,
    _In_ IRdpTransport *Transport)
    : m_Refs(1),
      m_Manager(Manager),
      m_Transport(Transport),
      m_Stack(NULL),
      m_Callback(NULL),
      m_Input(NULL),
      m_HaveSslInfo(FALSE),
      m_SecurityDescriptor(NULL),
      m_SecurityDescriptorSize(0),
      m_HavePolicy(FALSE),
      m_Started(FALSE),
      m_Closed(FALSE),
      m_Broken(FALSE),
      m_SessionId(MAXDWORD),
      m_ConnectionId(0),
      m_ErrorInfo(0),
      m_WddmIdd(FALSE),
      m_DisplayGeneration(0),
      m_IddDevice(NULL)
{
    ZeroMemory(&m_SslInfo, sizeof(m_SslInfo));
    ZeroMemory(m_Key, sizeof(m_Key));
    ZeroMemory(&m_Policy, sizeof(m_Policy));
    m_Manager->AddRef();
    m_Transport->AddRef();
    InitializeCriticalSection(&m_Lock);
    InterlockedIncrement(&RdpCoreObjectCount);
}

CUMRDPConnection::~CUMRDPConnection()
{
    RdpCloseDisplay(m_IddDevice);
    delete m_Input;
    if (m_Stack)
        m_Stack->Release();
    if (m_Callback)
        m_Callback->Release();
    m_Transport->Release();
    m_Manager->Release();
    RdpCoreFree(m_SecurityDescriptor);
    SecureZeroMemory(m_Key, sizeof(m_Key));
    DeleteCriticalSection(&m_Lock);
    InterlockedDecrement(&RdpCoreObjectCount);
}

HRESULT
CUMRDPConnection::Initialize()
{
    return RdpWdCreateStack(m_Transport, this, &m_Stack);
}

VOID
CUMRDPConnection::SetCallback(
    _In_ IWRdsProtocolConnectionCallback *Callback)
{
    EnterCriticalSection(&m_Lock);
    if (!m_Callback)
    {
        m_Callback = Callback;
        m_Callback->AddRef();
        m_Callback->GetConnectionId(&m_ConnectionId);
    }
    LeaveCriticalSection(&m_Lock);
}

IWRdsProtocolConnectionCallback *
CUMRDPConnection::GetCallback()
{
    IWRdsProtocolConnectionCallback *Callback;

    EnterCriticalSection(&m_Lock);
    Callback = m_Callback;
    if (Callback)
        Callback->AddRef();
    LeaveCriticalSection(&m_Lock);
    return Callback;
}

/* IUnknown */

STDMETHODIMP
CUMRDPConnection::QueryInterface(
    _In_ REFIID Riid,
    _Outptr_ void **Object)
{
    if (!Object)
        return E_POINTER;

    if (IsEqualIID(Riid, IID_IUnknown) || IsEqualIID(Riid, IID_IWRdsProtocolConnection))
        *Object = static_cast<IWRdsProtocolConnection *>(this);
    else if (IsEqualIID(Riid, IID_IWRdsProtocolLicenseConnection))
        *Object = static_cast<IWRdsProtocolLicenseConnection *>(this);
    else if (IsEqualIID(Riid, IID_IWRdsProtocolShadowConnection))
        *Object = static_cast<IWRdsProtocolShadowConnection *>(this);
    else if (IsEqualIID(Riid, IID_IWRdsProtocolLogonErrorRedirector))
        *Object = static_cast<IWRdsProtocolLogonErrorRedirector *>(this);
    else if (IsEqualIID(Riid, IID_IWRdsConnectionRdp))
        *Object = static_cast<IWRdsConnectionRdp *>(this);
    else if (IsEqualIID(Riid, IID_IWRdsWddmIddProps))
        *Object = static_cast<IWRdsWddmIddProps *>(this);
    else if (IsEqualIID(Riid, IID_IWRdsWddmIddProps1))
        *Object = static_cast<IWRdsWddmIddProps1 *>(this);
    else
    {
        *Object = NULL;
        return E_NOINTERFACE;
    }

    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG)
CUMRDPConnection::AddRef()
{
    return InterlockedIncrement(&m_Refs);
}

STDMETHODIMP_(ULONG)
CUMRDPConnection::Release()
{
    LONG Refs = InterlockedDecrement(&m_Refs);

    if (Refs == 0)
        delete this;
    return Refs;
}

/* Stack start */

static
VOID
RdpReadSslInfoFromRegistry(
    _Out_ PRDP_SSL_INFO SslInfo)
{
    WCHAR KeyName[MAX_PATH];
    DWORD Value;
    DWORD Size;

    ZeroMemory(SslInfo, sizeof(*SslInfo));
    SslInfo->SecurityLayer = RDP_SECURITY_LAYER_SSL;
    SslInfo->AllowNegotiation = 1;
    lstrcpynW(SslInfo->StoreName, L"My", _countof(SslInfo->StoreName));

    _snwprintf(KeyName, _countof(KeyName), L"%s\\%s", RDP_WINSTATIONS_KEY, RDP_DEFAULT_LISTENER);
    KeyName[_countof(KeyName) - 1] = UNICODE_NULL;

    Size = sizeof(Value);
    if (!RegGetValueW(HKEY_LOCAL_MACHINE, KeyName, L"SecurityLayer", RRF_RT_REG_DWORD, NULL, &Value, &Size))
        SslInfo->SecurityLayer = (BYTE)Value;
    Size = sizeof(Value);
    if (!RegGetValueW(HKEY_LOCAL_MACHINE, KeyName, L"UserAuthentication", RRF_RT_REG_DWORD, NULL, &Value, &Size))
        SslInfo->UserAuthentication = (BYTE)Value;
    Size = sizeof(Value);
    if (!RegGetValueW(HKEY_LOCAL_MACHINE, KeyName, L"fAllowSecProtocolNegotiation", RRF_RT_REG_DWORD, NULL, &Value, &Size))
        SslInfo->AllowNegotiation = (BYTE)Value;

    /* Listener certificate first, then the self signed one sessenv keeps */
    Size = sizeof(SslInfo->CertificateHash);
    if (!RegGetValueW(HKEY_LOCAL_MACHINE, KeyName, L"SSLCertificateSHA1Hash", RRF_RT_REG_BINARY, NULL,
                      SslInfo->CertificateHash, &Size) && Size == sizeof(SslInfo->CertificateHash))
    {
        SslInfo->CertificateSource = RDP_CERT_SOURCE_LISTENER;
        return;
    }

    Size = sizeof(SslInfo->CertificateHash);
    if (!RegGetValueW(HKEY_LOCAL_MACHINE, RDP_WINSTATIONS_KEY, L"SelfSignedCertificate", RRF_RT_REG_BINARY, NULL,
                      SslInfo->CertificateHash, &Size) && Size == sizeof(SslInfo->CertificateHash))
    {
        SslInfo->CertificateSource = RDP_CERT_SOURCE_SELF_SIGNED;
        lstrcpynW(SslInfo->StoreName, L"Remote Desktop", _countof(SslInfo->StoreName));
        Size = sizeof(SslInfo->StoreName);
        RegGetValueW(HKEY_LOCAL_MACHINE, RDP_WINSTATIONS_KEY, L"SelfSignedCertStore", RRF_RT_REG_SZ, NULL,
                     SslInfo->StoreName, &Size);
        return;
    }

    ZeroMemory(SslInfo->CertificateHash, sizeof(SslInfo->CertificateHash));
}

HRESULT
CUMRDPConnection::StartStack()
{
    RDP_WD_CONFIG Config;
    RDP_SSL_INFO SslInfo;
    HRESULT hr;

    EnterCriticalSection(&m_Lock);
    if (m_Started || m_Closed)
    {
        LeaveCriticalSection(&m_Lock);
        return S_OK;
    }
    m_Started = TRUE;
    if (m_HaveSslInfo)
        SslInfo = m_SslInfo;
    LeaveCriticalSection(&m_Lock);

    if (!m_HaveSslInfo)
        RdpReadSslInfoFromRegistry(&SslInfo);

    ZeroMemory(&Config, sizeof(Config));
    if (SslInfo.UserAuthentication)
        Config.SecurityLevel = RDP_WD_SECURITY_SSL_NLA;
    else if (SslInfo.SecurityLayer == RDP_SECURITY_LAYER_RDP)
        Config.SecurityLevel = RDP_WD_SECURITY_RDP;
    else if (SslInfo.SecurityLayer == RDP_SECURITY_LAYER_NEGOTIATE)
        Config.SecurityLevel = RDP_WD_SECURITY_NEGOTIATE;
    else
        Config.SecurityLevel = RDP_WD_SECURITY_SSL;

    if (SslInfo.CertificateSource != RDP_CERT_SOURCE_NONE)
    {
        CopyMemory(Config.Security.CertificateHash, SslInfo.CertificateHash, sizeof(SslInfo.CertificateHash));
        Config.Security.CertificateHashSize = sizeof(SslInfo.CertificateHash);
        lstrcpynW(Config.Security.StoreName, SslInfo.StoreName, _countof(Config.Security.StoreName));
    }

    Config.HorizontalWheel = TRUE;
    Config.RelativeMouse = FALSE;
    Config.EncryptionLevel = m_Policy.MinEncryptionLevel;

    TRACE("Starting stack: level %lu, certificate source %lu\n", Config.SecurityLevel, SslInfo.CertificateSource);

    /* The stack calls back until OnDisconnected; it keeps us alive until then */
    AddRef();
    hr = m_Stack->Start(&Config);
    if (FAILED(hr))
    {
        ERR("Starting the stack failed: 0x%lx\n", hr);
        Release();
    }
    return hr;
}

/* IWRdsProtocolConnection */

STDMETHODIMP
CUMRDPConnection::GetLogonErrorRedirector(
    _Out_ IWRdsProtocolLogonErrorRedirector **Redirector)
{
    if (!Redirector)
        return E_POINTER;
    *Redirector = static_cast<IWRdsProtocolLogonErrorRedirector *>(this);
    AddRef();
    return S_OK;
}

STDMETHODIMP
CUMRDPConnection::AcceptConnection()
{
    TRACE("AcceptConnection\n");
    return StartStack();
}

STDMETHODIMP
CUMRDPConnection::GetClientData(
    _Out_ WRDS_CLIENT_DATA *ClientData)
{
    SOCKADDR_STORAGE Peer;
    HRESULT hr;

    if (!ClientData)
        return E_POINTER;

    hr = m_Stack->GetClientData(ClientData);
    if (FAILED(hr))
    {
        SecureZeroMemory(ClientData->Password, sizeof(ClientData->Password));
        return hr;
    }

    lstrcpynW(ClientData->DisplayDriverName, L"RDPUDD", _countof(ClientData->DisplayDriverName));
    lstrcpynW(ClientData->DisplayDeviceName, L"RdpVideoMiniport", _countof(ClientData->DisplayDeviceName));

    if (SUCCEEDED(m_Transport->GetPeerAddress(&Peer)))
    {
        WTS_SOCKADDR *Address = &ClientData->ClientSockAddress;

        Address->sin_family = Peer.ss_family;
        if (Peer.ss_family == AF_INET)
        {
            const SOCKADDR_IN *In = (const SOCKADDR_IN *)&Peer;

            Address->u.ipv4.sin_port = In->sin_port;
            Address->u.ipv4.in_addr = In->sin_addr.s_addr;
        }
        else if (Peer.ss_family == AF_INET6)
        {
            const SOCKADDR_IN6 *In6 = (const SOCKADDR_IN6 *)&Peer;

            Address->u.ipv6.sin6_port = In6->sin6_port;
            Address->u.ipv6.sin6_flowinfo = In6->sin6_flowinfo;
            CopyMemory(Address->u.ipv6.sin6_addr, &In6->sin6_addr, sizeof(Address->u.ipv6.sin6_addr));
            Address->u.ipv6.sin6_scope_id = In6->sin6_scope_id;
        }
    }

    return S_OK;
}

STDMETHODIMP
CUMRDPConnection::GetClientMonitorData(
    _Out_ UINT *NumMonitors,
    _Out_ UINT *PrimaryMonitor)
{
    if (!NumMonitors || !PrimaryMonitor)
        return E_POINTER;
    return m_Stack->GetClientMonitorData(NumMonitors, PrimaryMonitor);
}

STDMETHODIMP
CUMRDPConnection::GetUserCredentials(
    _Out_ WRDS_USER_CREDENTIAL *Credentials)
{
    if (!Credentials)
        return E_POINTER;
    return m_Stack->GetUserCredentials(Credentials);
}

STDMETHODIMP
CUMRDPConnection::GetLicenseConnection(
    _Out_ IWRdsProtocolLicenseConnection **LicenseConnection)
{
    if (!LicenseConnection)
        return E_POINTER;
    *LicenseConnection = static_cast<IWRdsProtocolLicenseConnection *>(this);
    AddRef();
    return S_OK;
}

/* No auto reconnect cookies yet, so there is never a session to go back to */
STDMETHODIMP
CUMRDPConnection::AuthenticateClientToSession(
    _Out_ WRDS_SESSION_ID *SessionId)
{
    if (SessionId)
        ZeroMemory(SessionId, sizeof(*SessionId));
    return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
}

STDMETHODIMP
CUMRDPConnection::NotifySessionId(
    _In_ WRDS_SESSION_ID *SessionId,
    _In_ HANDLE_PTR SessionHandle)
{
    CTiSessionInput *Input;
    CTiBus *Bus;
    HRESULT hr;

    UNREFERENCED_PARAMETER(SessionHandle);

    if (!SessionId)
        return E_POINTER;

    EnterCriticalSection(&m_Lock);
    m_SessionId = SessionId->SessionId;
    Input = m_Input;
    LeaveCriticalSection(&m_Lock);
    if (Input)
        return S_OK;

    Bus = m_Manager->Bus();
    if (!Bus)
        return RDP_E_NO_INPUT_MANAGER;

    Input = new CTiSessionInput();
    if (!Input)
        return E_OUTOFMEMORY;

    hr = Input->Create(Bus, SessionId->SessionId, m_Stack);
    if (FAILED(hr))
    {
        delete Input;
        return hr;
    }

    EnterCriticalSection(&m_Lock);
    if (m_Input || m_Closed)
    {
        LeaveCriticalSection(&m_Lock);
        delete Input;
        return S_OK;
    }
    m_Input = Input;
    LeaveCriticalSection(&m_Lock);
    return S_OK;
}

STDMETHODIMP
CUMRDPConnection::GetInputHandles(
    _Out_ HANDLE_PTR *Keyboard,
    _Out_ HANDLE_PTR *Mouse,
    _Out_ HANDLE_PTR *Beep)
{
    CTiSessionInput *Input;

    if (!Keyboard || !Mouse || !Beep)
        return E_POINTER;
    *Keyboard = 0;
    *Mouse = 0;
    *Beep = 0;

    EnterCriticalSection(&m_Lock);
    Input = m_Input;
    LeaveCriticalSection(&m_Lock);
    if (!Input)
        return RDP_E_NO_INPUT_MANAGER;

    return Input->GetHandles(Keyboard, Mouse);
}

STDMETHODIMP
CUMRDPConnection::GetVideoHandle(
    _Out_ HANDLE_PTR *Video)
{
    HANDLE Handle;

    if (!Video)
        return E_POINTER;
    *Video = 0;

    Handle = CreateFileW(RDP_VIDEO_DEVICE,
                         GENERIC_READ | GENERIC_WRITE,
                         FILE_SHARE_READ | FILE_SHARE_WRITE,
                         NULL,
                         OPEN_EXISTING,
                         0,
                         NULL);
    if (Handle == INVALID_HANDLE_VALUE)
        return HRESULT_FROM_WIN32(GetLastError());

    *Video = (HANDLE_PTR)Handle;
    return S_OK;
}

STDMETHODIMP
CUMRDPConnection::ConnectNotify(
    _In_ ULONG SessionId)
{
    BOOL WddmIdd;

    EnterCriticalSection(&m_Lock);
    m_SessionId = SessionId;
    WddmIdd = m_WddmIdd;
    LeaveCriticalSection(&m_Lock);

    /* An indirect display starts the graphics from OnDriverLoad */
    if (WddmIdd)
    {
        DPRINT1("rdpcorets: session %lu connected, Demand Active waits for the display driver\n", SessionId);
        return S_OK;
    }

    return m_Stack->ConnectShare(SessionId);
}

STDMETHODIMP
CUMRDPConnection::IsUserAllowedToLogon(
    _In_ ULONG SessionId,
    _In_ HANDLE_PTR UserToken,
    _In_ WCHAR *DomainName,
    _In_ WCHAR *UserName)
{
    UNREFERENCED_PARAMETER(SessionId);
    UNREFERENCED_PARAMETER(UserToken);
    UNREFERENCED_PARAMETER(DomainName);
    UNREFERENCED_PARAMETER(UserName);
    return S_OK;
}

STDMETHODIMP
CUMRDPConnection::SessionArbitrationEnumeration(
    _In_ HANDLE_PTR UserToken,
    _In_ BOOL SingleSessionPerUser,
    _Out_ ULONG *SessionIds,
    _Inout_ ULONG *Count)
{
    UNREFERENCED_PARAMETER(UserToken);
    UNREFERENCED_PARAMETER(SingleSessionPerUser);
    UNREFERENCED_PARAMETER(SessionIds);
    UNREFERENCED_PARAMETER(Count);
    return E_NOTIMPL;
}

STDMETHODIMP
CUMRDPConnection::LogonNotify(
    _In_ HANDLE_PTR ClientToken,
    _In_ WCHAR *UserName,
    _In_ WCHAR *DomainName,
    _In_ WRDS_SESSION_ID *SessionId,
    _Inout_ PWRDS_CONNECTION_SETTINGS Settings)
{
    UNREFERENCED_PARAMETER(ClientToken);
    UNREFERENCED_PARAMETER(Settings);

    if (!SessionId)
        return E_POINTER;
    m_Stack->NotifyLogon(SessionId->SessionId, UserName, DomainName);
    return S_OK;
}

STDMETHODIMP
CUMRDPConnection::PreDisconnect(
    _In_ ULONG DisconnectReason)
{
    TRACE("PreDisconnect %lu\n", DisconnectReason);
    return S_OK;
}

STDMETHODIMP
CUMRDPConnection::DisconnectNotify()
{
    return S_OK;
}

STDMETHODIMP
CUMRDPConnection::Close()
{
    CTiSessionInput *Input;
    IWRdsProtocolConnectionCallback *Callback;
    ULONG ErrorInfo;

    EnterCriticalSection(&m_Lock);
    if (m_Closed)
    {
        LeaveCriticalSection(&m_Lock);
        return S_OK;
    }
    m_Closed = TRUE;
    RDP_DISPLAY_LINK *Display = m_IddDevice;
    m_IddDevice = NULL;
    Input = m_Input;
    Callback = m_Callback;
    ErrorInfo = m_ErrorInfo;
    m_Input = NULL;
    m_Callback = NULL;
    LeaveCriticalSection(&m_Lock);

    m_Stack->Disconnect(ErrorInfo);
    RdpCloseDisplay(Display);
    delete Input;
    if (Callback)
        Callback->Release();
    return S_OK;
}

STDMETHODIMP
CUMRDPConnection::GetProtocolStatus(
    _Out_ WRDS_PROTOCOL_STATUS *Status)
{
    if (!Status)
        return E_POINTER;
    ZeroMemory(Status, sizeof(*Status));
    return S_OK;
}

STDMETHODIMP
CUMRDPConnection::GetLastInputTime(
    _Out_ ULONG64 *LastInputTime)
{
    if (!LastInputTime)
        return E_POINTER;
    *LastInputTime = m_Stack->GetLastInputTime();
    return S_OK;
}

STDMETHODIMP
CUMRDPConnection::SetErrorInfo(
    _In_ ULONG Error)
{
    EnterCriticalSection(&m_Lock);
    m_ErrorInfo = Error;
    LeaveCriticalSection(&m_Lock);
    return S_OK;
}

STDMETHODIMP
CUMRDPConnection::CreateVirtualChannel(
    _In_ CHAR *EndpointName,
    _In_ BOOL Static,
    _In_ ULONG Priority,
    _Out_ ULONG_PTR *Channel)
{
    HANDLE Pipe = NULL;
    HRESULT hr;

    if (!Channel)
        return E_POINTER;
    *Channel = 0;

    hr = m_Stack->CreateVirtualChannel(EndpointName, Static, Priority, &Pipe);
    if (SUCCEEDED(hr))
        *Channel = (ULONG_PTR)Pipe;
    return hr;
}

STDMETHODIMP
CUMRDPConnection::QueryProperty(
    _In_ GUID QueryType,
    _In_ ULONG EntriesIn,
    _In_ ULONG EntriesOut,
    _In_ PWRDS_PROPERTY_VALUE In,
    _Out_ PWRDS_PROPERTY_VALUE Out)
{
    UNREFERENCED_PARAMETER(QueryType);
    UNREFERENCED_PARAMETER(EntriesIn);
    UNREFERENCED_PARAMETER(EntriesOut);
    UNREFERENCED_PARAMETER(In);
    UNREFERENCED_PARAMETER(Out);
    return E_NOTIMPL;
}

STDMETHODIMP
CUMRDPConnection::GetShadowConnection(
    _Out_ IWRdsProtocolShadowConnection **ShadowConnection)
{
    if (!ShadowConnection)
        return E_POINTER;
    *ShadowConnection = static_cast<IWRdsProtocolShadowConnection *>(this);
    AddRef();
    return S_OK;
}

STDMETHODIMP
CUMRDPConnection::NotifyCommandProcessCreated(
    _In_ ULONG SessionId)
{
    UNREFERENCED_PARAMETER(SessionId);
    return S_OK;
}

/* IWRdsProtocolLicenseConnection */

STDMETHODIMP
CUMRDPConnection::RequestLicensingCapabilities(
    _Out_ PWRDS_LICENSE_CAPABILITIES Caps,
    _Inout_ ULONG *Size)
{
    HRESULT hr;

    if (!Caps || !Size)
        return E_INVALIDARG;
    if (*Size < sizeof(*Caps))
    {
        *Size = 0;
        return RDP_E_BUFFER_TOO_SMALL;
    }

    hr = m_Stack->GetLicensingCapabilities(Caps);
    *Size = SUCCEEDED(hr) ? sizeof(*Caps) : 0;
    return hr;
}

STDMETHODIMP
CUMRDPConnection::SendClientLicense(
    _In_ BYTE *License,
    _In_ ULONG Size)
{
    return m_Stack->SendLicensePdu(License, Size);
}

/* Reserve1 and Reserve2 carry the licensing PDU that asks for the reply */
STDMETHODIMP
CUMRDPConnection::RequestClientLicense(
    _In_ BYTE *Reserve1,
    _In_ ULONG Reserve2,
    _Out_ BYTE *License,
    _Inout_ ULONG *Size)
{
    if (!Reserve1 || !Size)
        return E_INVALIDARG;
    return m_Stack->RequestClientLicense(Reserve1, Reserve2, License, Size);
}

STDMETHODIMP
CUMRDPConnection::ProtocolComplete(
    _In_ ULONG Complete)
{
    return m_Stack->LicensingComplete(Complete);
}

/* IWRdsProtocolShadowConnection */

STDMETHODIMP
CUMRDPConnection::Start(
    _In_ WCHAR *TargetServerName,
    _In_ DWORD TargetSessionId,
    _In_ BYTE HotKeyVk,
    _In_ USHORT HotkeyModifiers,
    _In_ IWRdsProtocolShadowCallback *ShadowCallback)
{
    UNREFERENCED_PARAMETER(TargetServerName);
    UNREFERENCED_PARAMETER(TargetSessionId);
    UNREFERENCED_PARAMETER(HotKeyVk);
    UNREFERENCED_PARAMETER(HotkeyModifiers);
    UNREFERENCED_PARAMETER(ShadowCallback);
    return E_NOTIMPL;
}

STDMETHODIMP
CUMRDPConnection::Stop()
{
    return S_OK;
}

STDMETHODIMP
CUMRDPConnection::DoTarget(
    _In_ BYTE *Param1,
    _In_ DWORD Param1Size,
    _In_ BYTE *Param2,
    _In_ DWORD Param2Size,
    _In_ BYTE *Param3,
    _In_ DWORD Param3Size,
    _In_ BYTE *Param4,
    _In_ DWORD Param4Size,
    _In_ WCHAR *ClientName)
{
    UNREFERENCED_PARAMETER(Param1);
    UNREFERENCED_PARAMETER(Param1Size);
    UNREFERENCED_PARAMETER(Param2);
    UNREFERENCED_PARAMETER(Param2Size);
    UNREFERENCED_PARAMETER(Param3);
    UNREFERENCED_PARAMETER(Param3Size);
    UNREFERENCED_PARAMETER(Param4);
    UNREFERENCED_PARAMETER(Param4Size);
    UNREFERENCED_PARAMETER(ClientName);
    return E_NOTIMPL;
}

/* IWRdsProtocolLogonErrorRedirector: the logon UI shows everything itself */

STDMETHODIMP
CUMRDPConnection::OnBeginPainting()
{
    return S_OK;
}

STDMETHODIMP
CUMRDPConnection::RedirectStatus(
    _In_ LPCWSTR Message,
    _Out_ WRDS_LOGON_ERROR_REDIRECTOR_RESPONSE *Response)
{
    UNREFERENCED_PARAMETER(Message);
    if (!Response)
        return E_POINTER;
    *Response = WTS_LOGON_ERR_NOT_HANDLED;
    return S_OK;
}

STDMETHODIMP
CUMRDPConnection::RedirectMessage(
    _In_ LPCWSTR Caption,
    _In_ LPCWSTR Message,
    _In_ UINT Type,
    _Out_ WRDS_LOGON_ERROR_REDIRECTOR_RESPONSE *Response)
{
    UNREFERENCED_PARAMETER(Caption);
    UNREFERENCED_PARAMETER(Message);
    UNREFERENCED_PARAMETER(Type);
    if (!Response)
        return E_POINTER;
    *Response = WTS_LOGON_ERR_NOT_HANDLED;
    return S_OK;
}

STDMETHODIMP
CUMRDPConnection::RedirectLogonError(
    _In_ LONG Status,
    _In_ LONG SubStatus,
    _In_ LPCWSTR Caption,
    _In_ LPCWSTR Message,
    _In_ UINT Type,
    _Out_ WRDS_LOGON_ERROR_REDIRECTOR_RESPONSE *Response)
{
    UNREFERENCED_PARAMETER(Status);
    UNREFERENCED_PARAMETER(SubStatus);
    UNREFERENCED_PARAMETER(Caption);
    UNREFERENCED_PARAMETER(Message);
    UNREFERENCED_PARAMETER(Type);
    if (!Response)
        return E_POINTER;
    *Response = WTS_LOGON_ERR_NOT_HANDLED;
    return S_OK;
}

/* IWRdsConnectionRdp */

STDMETHODIMP
CUMRDPConnection::PrepareForAccept(
    _In_ BYTE *SslInfo,
    _In_ ULONG SslInfoSize,
    _In_ BYTE *Key,
    _In_ ULONG KeySize,
    _In_opt_ BYTE *SecurityDescriptor,
    _In_ ULONG SecurityDescriptorSize)
{
    PBYTE Copy = NULL;

    if (!SslInfo || !Key || SslInfoSize != sizeof(RDP_SSL_INFO) || KeySize != RDP_CONNECTION_KEY_SIZE)
        return E_INVALIDARG;

    if (SecurityDescriptor && SecurityDescriptorSize)
    {
        Copy = (PBYTE)RdpCoreAlloc(SecurityDescriptorSize);
        if (!Copy)
            return E_OUTOFMEMORY;
        CopyMemory(Copy, SecurityDescriptor, SecurityDescriptorSize);
    }

    EnterCriticalSection(&m_Lock);
    CopyMemory(&m_SslInfo, SslInfo, sizeof(m_SslInfo));
    CopyMemory(m_Key, Key, sizeof(m_Key));
    m_HaveSslInfo = TRUE;
    RdpCoreFree(m_SecurityDescriptor);
    m_SecurityDescriptor = Copy;
    m_SecurityDescriptorSize = Copy ? SecurityDescriptorSize : 0;
    LeaveCriticalSection(&m_Lock);
    return S_OK;
}

STDMETHODIMP
CUMRDPConnection::GetSecurityFilterCreds(
    _Out_ BYTE **Creds,
    _Out_ ULONG *CredsSize,
    _Out_ ULONG *CredsType)
{
    PBYTE Local = NULL;
    ULONG Size = 0;
    HRESULT hr;

    if (!Creds || !CredsSize || !CredsType)
        return E_POINTER;
    *Creds = NULL;
    *CredsSize = 0;
    *CredsType = 0;

    hr = m_Transport->GetUserCredentials(&Local, &Size);
    if (FAILED(hr))
        return hr;

    /* Hand out task memory; the transport buffer is wiped */
    *Creds = (BYTE *)CoTaskMemAlloc(Size);
    if (*Creds)
    {
        CopyMemory(*Creds, Local, Size);
        *CredsSize = Size;
        *CredsType = RDP_SECFILTER_CREDS_SSPI;
    }
    else
    {
        hr = E_OUTOFMEMORY;
    }

    SecureZeroMemory(Local, Size);
    LocalFree(Local);
    return hr;
}

STDMETHODIMP
CUMRDPConnection::GetSecurityFilterClientCerts(
    _Out_ BYTE **Certs,
    _Out_ ULONG *CertsSize)
{
    if (!Certs || !CertsSize)
        return E_POINTER;
    *Certs = NULL;
    *CertsSize = 0;
    return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
}

STDMETHODIMP
CUMRDPConnection::GetSecurityFilterClientToken(
    _Out_ HANDLE_PTR *Token)
{
    HANDLE Handle = NULL;
    HRESULT hr;

    if (!Token)
        return E_POINTER;
    hr = m_Transport->GetUserToken(&Handle);
    *Token = (HANDLE_PTR)Handle;
    return hr;
}

STDMETHODIMP
CUMRDPConnection::GetSecurityFilterIdentificationClientToken(
    _Out_ HANDLE_PTR *Token)
{
    HANDLE Handle = NULL;
    HRESULT hr;

    if (!Token)
        return E_POINTER;
    hr = m_Transport->GetIdentificationToken(&Handle);
    *Token = (HANDLE_PTR)Handle;
    return hr;
}

STDMETHODIMP
CUMRDPConnection::QueryLoadBalancingInfo(
    _Out_opt_ BYTE *Info,
    _Inout_ ULONG *InfoSize)
{
    UNREFERENCED_PARAMETER(Info);
    if (!InfoSize)
        return E_POINTER;
    *InfoSize = 0;
    return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
}

STDMETHODIMP
CUMRDPConnection::RedirectClient(
    _In_ BYTE *Info,
    _In_ ULONG InfoSize)
{
    UNREFERENCED_PARAMETER(Info);
    UNREFERENCED_PARAMETER(InfoSize);
    return E_NOTIMPL;
}

STDMETHODIMP
CUMRDPConnection::SendLogonErrorInfoToClient(
    _In_ ULONG ErrorNotificationType,
    _In_ ULONG ErrorNotificationData)
{
    return m_Stack->SendLogonError(ErrorNotificationType, ErrorNotificationData);
}

STDMETHODIMP
CUMRDPConnection::PreCreate()
{
    return S_OK;
}

/* termsrv sends the policy after PrepareForAccept; this starts the connection sequence */
STDMETHODIMP
CUMRDPConnection::SendPolicyData(
    _In_ WTS_POLICY_DATA *PolicyData)
{
    if (!PolicyData)
        return E_POINTER;

    EnterCriticalSection(&m_Lock);
    m_Policy = *PolicyData;
    m_HavePolicy = TRUE;
    LeaveCriticalSection(&m_Lock);
    return StartStack();
}

STDMETHODIMP
CUMRDPConnection::SetConnectionProperty(
    _In_ REFGUID PropertyId,
    _In_ PWTS_PROPERTY_VALUE Value)
{
    UNREFERENCED_PARAMETER(PropertyId);
    UNREFERENCED_PARAMETER(Value);
    return S_OK;
}

/* IWRdsWddmIddProps and IWRdsWddmIddProps1 */

STDMETHODIMP
CUMRDPConnection::GetHardwareId(
    _Out_writes_(Count) WCHAR *HardwareId,
    _In_ DWORD Count)
{
    if (!HardwareId || Count < _countof(RDP_IDD_HARDWARE_ID))
        return E_INVALIDARG;
    lstrcpynW(HardwareId, RDP_IDD_HARDWARE_ID, Count);
    return S_OK;
}

/**
 * @brief The indirect display driver of the session is up: the connection keeps
 *        the opened driver and starts the graphics, Demand Active goes out now.
 *
 * @param[in] SessionId Session of the driver, another session than ours is dropped.
 * @param[in] DriverHandle Opened indirect display interface, the connection owns it.
 */
STDMETHODIMP
CUMRDPConnection::OnDriverLoad(
    _In_ ULONG SessionId,
    _In_ HANDLE_PTR DriverHandle)
{
    HANDLE Driver = (HANDLE)DriverHandle;
    RDP_DISPLAY_LINK *Previous;
    RDP_DISPLAY_LINK *Link;
    HRESULT hr;

    if (!Driver || Driver == INVALID_HANDLE_VALUE)
        return E_HANDLE;

    EnterCriticalSection(&m_Lock);
    if (SessionId != m_SessionId || m_Closed)
    {
        LeaveCriticalSection(&m_Lock);
        CloseHandle(Driver);
        return S_OK;
    }
    ULONG Generation = ++m_DisplayGeneration;
    Previous = m_IddDevice;
    m_IddDevice = NULL;
    LeaveCriticalSection(&m_Lock);
    RdpCloseDisplay(Previous);

    Link = new RDP_DISPLAY_LINK();
    if (!Link)
    {
        CloseHandle(Driver);
        return E_OUTOFMEMORY;
    }

    Link->Device = Driver;
    hr = RdpStartDisplay(Link, SessionId, m_Stack);
    if (FAILED(hr))
    {
        DPRINT1("rdpcorets: session %lu RdpIdd startup failed 0x%08lx\n", SessionId, hr);
        RdpCloseDisplay(Link);
        return hr;
    }

    EnterCriticalSection(&m_Lock);
    if (SessionId != m_SessionId || m_Closed || Generation != m_DisplayGeneration)
    {
        LeaveCriticalSection(&m_Lock);
        RdpCloseDisplay(Link);
        return S_OK;
    }
    m_IddDevice = Link;
    LeaveCriticalSection(&m_Lock);

    DPRINT1("rdpcorets: display driver of session %lu loaded, sending Demand Active\n", SessionId);
    hr = m_Stack->ConnectShare(SessionId);
    if (FAILED(hr))
    {
        DPRINT1("rdpcorets: graphics of session %lu did not start, 0x%08lx\n", SessionId, hr);
        EnterCriticalSection(&m_Lock);
        if (Generation == m_DisplayGeneration)
            m_IddDevice = NULL;
        else
            Link = NULL;
        LeaveCriticalSection(&m_Lock);
        RdpCloseDisplay(Link);
    }

    return hr;
}

/**
 * @brief IWRdsWddmIddProps1 form: termsrv passes the interface path, the
 *        connection opens it and goes on as with a handle.
 */
STDMETHODIMP
CUMRDPConnection::OnDriverLoad(
    _In_ ULONG SessionId,
    _In_ LPCWSTR DeviceInstance)
{
    HANDLE Driver;
    HRESULT hr;

    if (!DeviceInstance)
        return E_POINTER;

    DPRINT1("rdpcorets: OnDriverLoad for session %lu, %S\n", SessionId, DeviceInstance);

    Driver = CreateFileW(DeviceInstance,
                         GENERIC_ALL,
                         FILE_SHARE_READ | FILE_SHARE_WRITE,
                         NULL,
                         OPEN_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SESSION_AWARE,
                         NULL);
    if (Driver == INVALID_HANDLE_VALUE)
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
        DPRINT1("rdpcorets: indirect display %S cannot be opened, 0x%08lx\n", DeviceInstance, hr);
        return hr;
    }

    return OnDriverLoad(SessionId, (HANDLE_PTR)Driver);
}

/* The driver went away: no more frames come from it, the session stays connected */
STDMETHODIMP
CUMRDPConnection::OnDriverUnload(
    _In_ ULONG SessionId)
{
    RDP_DISPLAY_LINK *Driver = NULL;
    BOOL Ours;

    EnterCriticalSection(&m_Lock);
    Ours = (SessionId == m_SessionId);
    if (Ours)
    {
        m_DisplayGeneration++;
        Driver = m_IddDevice;
        m_IddDevice = NULL;
    }
    LeaveCriticalSection(&m_Lock);

    if (!Ours)
    {
        DPRINT1("rdpcorets: OnDriverUnload for session %lu dropped\n", SessionId);
        return S_OK;
    }

    DPRINT1("rdpcorets: display driver of session %lu unloaded\n", SessionId);
    RdpCloseDisplay(Driver);

    return S_OK;
}

/* termsrv says once per connection whether the session display is an indirect display */
STDMETHODIMP
CUMRDPConnection::EnableWddmIdd(
    _In_ BOOL Enabled)
{
    EnterCriticalSection(&m_Lock);
    m_WddmIdd = Enabled;
    LeaveCriticalSection(&m_Lock);
    return S_OK;
}

/* IRdpWdCallback, called on the stack thread */

/* Same check termsrv does for console logons, against the listener descriptor */
HRESULT
STDMETHODCALLTYPE
CUMRDPConnection::AuthorizeClient(
    _In_ HANDLE IdentificationToken)
{
    GENERIC_MAPPING Mapping = { 0x00020001, 0x00020002, 0x00020000, 0x000F03BF };
    ACCESS_MASK Granted = 0;
    BOOL Allowed = FALSE;
    BOOL OnClose = FALSE;
    BOOL Checked;
    HRESULT hr = S_OK;

    EnterCriticalSection(&m_Lock);
    if (!m_SecurityDescriptor)
        goto Done;

    if (!IdentificationToken)
    {
        ERR("No identification token\n");
        hr = E_ACCESSDENIED;
        goto Done;
    }

    if (!ImpersonateLoggedOnUser(IdentificationToken))
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
        goto Done;
    }

    Checked = AccessCheckAndAuditAlarmW(L"Termsrv",
                                        NULL,
                                        (LPWSTR)L"Termsrv Session",
                                        (LPWSTR)L"Termsrv Session",
                                        (PSECURITY_DESCRIPTOR)m_SecurityDescriptor,
                                        RDP_ACCESS_LOGON,
                                        &Mapping,
                                        FALSE,
                                        &Granted,
                                        &Allowed,
                                        &OnClose);
    if (!Checked)
    {
        hr = HRESULT_FROM_WIN32(GetLastError());
        ERR("Listener access check failed: 0x%lx\n", hr);
    }
    RevertToSelf();

    if (Checked && !Allowed)
    {
        ERR("Listener security denies the client, granted 0x%lx\n", Granted);
        hr = E_ACCESSDENIED;
    }

Done:
    LeaveCriticalSection(&m_Lock);
    return hr;
}

VOID
STDMETHODCALLTYPE
CUMRDPConnection::OnStartLicensing()
{
    IWRdsProtocolConnectionCallback *Callback = GetCallback();

    if (Callback)
    {
        Callback->OnReady();
        Callback->Release();
    }
}

VOID
STDMETHODCALLTYPE
CUMRDPConnection::OnShareActive()
{
    TRACE("Share active for session %lu\n", m_SessionId);
}

VOID
STDMETHODCALLTYPE
CUMRDPConnection::OnKeyboardInput(
    _In_reads_(Count) const KEYBOARD_INPUT_DATA *Data,
    _In_ ULONG Count)
{
    EnterCriticalSection(&m_Lock);
    if (m_Input)
        m_Input->Keyboard(Data, Count);
    LeaveCriticalSection(&m_Lock);
}

VOID
STDMETHODCALLTYPE
CUMRDPConnection::OnMouseInput(
    _In_reads_(Count) const MOUSE_INPUT_DATA *Data,
    _In_ ULONG Count)
{
    EnterCriticalSection(&m_Lock);
    if (m_Input)
        m_Input->Mouse(Data, Count);
    LeaveCriticalSection(&m_Lock);
}

VOID
STDMETHODCALLTYPE
CUMRDPConnection::OnDisconnected(
    _In_ ULONG Reason,
    _In_ HRESULT Status)
{
    IWRdsProtocolConnectionCallback *Callback = NULL;

    TRACE("Disconnected: reason %lu status 0x%lx\n", Reason, Status);

    EnterCriticalSection(&m_Lock);
    if (!m_Broken && !m_Closed)
    {
        m_Broken = TRUE;
        Callback = m_Callback;
        if (Callback)
            Callback->AddRef();
    }
    LeaveCriticalSection(&m_Lock);

    if (Callback)
    {
        Callback->BrokenConnection((ULONG)Status, 0);
        Callback->Release();
    }

    /* Matches the reference StartStack took */
    Release();
}
