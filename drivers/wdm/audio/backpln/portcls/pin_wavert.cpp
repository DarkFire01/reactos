/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS Kernel Streaming
 * FILE:            drivers/wdm/audio/backpln/portcls/pin_wavert.cpp
 * PURPOSE:         WaveRT IRP Audio Pin
 * PROGRAMMER:      Johannes Anderwald
 */

#include "private.hpp"

#define NDEBUG
#include <debug.h>

class CPortPinWaveRT : public CUnknownImpl<IPortPinWaveRT>
{
public:
    STDMETHODIMP QueryInterface( REFIID InterfaceId, PVOID* Interface);

    IMP_IPortPinWaveRT;
    CPortPinWaveRT(IUnknown *OuterUnknown){}
    virtual ~CPortPinWaveRT(){}

protected:

    IPortWaveRT * m_Port;
    IPortFilterWaveRT * m_Filter;
    KSPIN_DESCRIPTOR * m_KsPinDescriptor;
    PMINIPORTWAVERT m_Miniport;
    PMINIPORTWAVERTSTREAM m_Stream;
    PMINIPORTWAVERTSTREAMNOTIFICATION m_StreamNotification;
    PPORTWAVERTSTREAM m_PortStream;
    KSSTATE m_State;
    PKSDATAFORMAT m_Format;
    KSPIN_CONNECT * m_ConnectDetails;
    KSAUDIO_POSITION m_Position;

    KSRTAUDIO_HWLATENCY m_Latency;
    PKPROCESS m_UserProcess;
    PVOID m_UserAddress;
    LIST_ENTRY m_NotificationEvents;
    KMUTEX m_Mutex;
    KSSTATE m_DeviceState;
    ULONG m_NotificationCount;

    ULONG m_CommonBufferSize;
    ULONG m_CommonBufferOffset;

    BOOL m_Capture;

    MEMORY_CACHING_TYPE m_CacheType;
    PMDL m_Mdl;
    PMDL m_PositionMdl;
    PVOID m_PositionAddress;
    PMDL m_ClockMdl;
    PVOID m_ClockAddress;

    PSUBDEVICE_DESCRIPTOR m_Descriptor;
    KSPIN_LOCK m_EventListLock;
    LIST_ENTRY m_EventList;

    NTSTATUS NTAPI HandleKsProperty(IN PIRP Irp);
    NTSTATUS StepDeviceState(_In_ KSSTATE Target, _In_ KSSTATE From, _In_ BOOL Force);
    NTSTATUS SetKsState(_In_ KSSTATE State);
    VOID ReleaseBuffer();
    VOID UnmapRegister(_Inout_ PMDL *Mdl, _Inout_ PVOID *Address);
    friend NTSTATUS PinWaveRTGetRegister(_In_ PIRP Irp, _Inout_ PKSRTAUDIO_HWREGISTER Register, _In_ BOOL Clock);
    friend NTSTATUS PinWaveRTMapBuffer(_In_ PIRP Irp, _In_ CPortPinWaveRT *Pin, _In_opt_ PVOID BaseAddress, _In_ ULONG Size, _In_ ULONG Offset, _In_ MEMORY_CACHING_TYPE CacheType);
    friend NTSTATUS PinWaveRTCanAllocate(_In_ CPortPinWaveRT *Pin, _In_ BOOL Notification);
    friend NTSTATUS PinWaveRTNotificationEvent(_In_ PIRP Irp, _In_ PKSIDENTIFIER Request, _In_ BOOL Register);
    friend NTSTATUS PinWaveRTRetryNotificationBuffer(_In_ CPortPinWaveRT *Pin, _In_ ULONG NotificationCount, _In_ ULONG Returned, _In_ ULONG Align, _Out_ PULONG Size, _Out_ PULONG Offset, _Out_ MEMORY_CACHING_TYPE *CacheType);
    NTSTATUS NTAPI HandleKsStream(IN PIRP Irp);
    VOID NTAPI SetStreamState(IN KSSTATE State);
    friend VOID NTAPI SetStreamWorkerRoutine(IN PDEVICE_OBJECT  DeviceObject, IN PVOID  Context);
    friend VOID NTAPI CloseStreamRoutine(IN PDEVICE_OBJECT  DeviceObject, IN PVOID Context);
    friend VOID NTAPI WorkerStreamRoutine(IN PVOID Context);
    friend NTSTATUS NTAPI PinWaveRTAudioGetAudioBuffer(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);
    friend NTSTATUS NTAPI PinWaveRTAudioGetHwLatency(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);
    friend NTSTATUS NTAPI PinWaveRTAudioGetRTAudioPosition(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);
    friend NTSTATUS NTAPI PinWaveRTAudioGetClockRegister(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);
    friend NTSTATUS NTAPI PinWaveRTAudioGetBufferWithNotification(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);
    friend NTSTATUS NTAPI PinWaveRTAudioRegisterNotificationEvent(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);
    friend NTSTATUS NTAPI PinWaveRTAudioUnregisterNotificationEvent(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);
    friend NTSTATUS NTAPI PinWaveRTAudioPosition(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);
};

typedef struct
{
    CPortPinWaveRT *Pin;
    PIO_WORKITEM WorkItem;
    KSSTATE State;
}SETSTREAM_CONTEXT, *PSETSTREAM_CONTEXT;

/* An event a client registered to hear about buffer positions */
typedef struct
{
    LIST_ENTRY Entry;
    HANDLE Handle;
    PKEVENT Event;
}RT_NOTIFICATION_ENTRY, *PRT_NOTIFICATION_ENTRY;

/* Largest cyclic buffer a client may ask for */
#define RT_MAX_BUFFER_SIZE (MAXULONG - PAGE_SIZE)

static const PCSTR PinWaveRTStateNames[] = { "STOP", "ACQUIRE", "PAUSE", "RUN" };

NTSTATUS NTAPI PinWaveRTAudioGetAudioBuffer(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);
NTSTATUS NTAPI PinWaveRTAudioGetHwLatency(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);
NTSTATUS NTAPI PinWaveRTAudioGetRTAudioPosition(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);
NTSTATUS NTAPI PinWaveRTAudioGetClockRegister(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);
NTSTATUS NTAPI PinWaveRTAudioGetBufferWithNotification(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);
NTSTATUS NTAPI PinWaveRTAudioRegisterNotificationEvent(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);
NTSTATUS NTAPI PinWaveRTAudioUnregisterNotificationEvent(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);
NTSTATUS NTAPI PinWaveRTAudioPosition(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data);

DEFINE_KSPROPERTY_AUDIOSET(PinWaveRTPositionSet, PinWaveRTAudioPosition);

DEFINE_KSPROPERTY_RTAUDIOSET(
    PinWaveRTAudioSet,
    PinWaveRTAudioGetAudioBuffer,
    PinWaveRTAudioGetHwLatency,
    PinWaveRTAudioGetRTAudioPosition,
    PinWaveRTAudioGetClockRegister,
    PinWaveRTAudioGetBufferWithNotification,
    PinWaveRTAudioRegisterNotificationEvent,
    PinWaveRTAudioUnregisterNotificationEvent);


KSPROPERTY_SET PinWaveRTPropertySet[] = {
    {
        &KSPROPSETID_RtAudio,
        sizeof(PinWaveRTAudioSet) / sizeof(KSPROPERTY_ITEM),
        (const KSPROPERTY_ITEM *)&PinWaveRTAudioSet,
        0,
        NULL
    },
    {
        &KSPROPSETID_Audio,
        sizeof(PinWaveRTPositionSet) / sizeof(KSPROPERTY_ITEM),
        (const KSPROPERTY_ITEM *)&PinWaveRTPositionSet,
        0,
        NULL
    }
};
//==================================================================================================================================
static
CPortPinWaveRT *
PinWaveRTFromIrp(
    _In_ PIRP Irp)
{
    PSUBDEVICE_DESCRIPTOR Descriptor = (PSUBDEVICE_DESCRIPTOR)KSPROPERTY_ITEM_IRP_STORAGE(Irp);

    PC_ASSERT(Descriptor);
    PC_ASSERT(Descriptor->PortPin);
    return (CPortPinWaveRT *)Descriptor->PortPin;
}

/* Bytes per frame of the pin format, 0 when it is not a wave format */
static
ULONG
PinWaveRTBlockAlign(
    _In_ PKSDATAFORMAT Format)
{
    if (!Format || Format->FormatSize < sizeof(KSDATAFORMAT_WAVEFORMATEX))
        return 0;
    return ((PKSDATAFORMAT_WAVEFORMATEX)Format)->WaveFormatEx.nBlockAlign;
}

/* PCM and float data must fill whole frames; other formats are left alone */
static
BOOL
PinWaveRTIsPcm(
    _In_ PKSDATAFORMAT Format)
{
    PWAVEFORMATEXTENSIBLE Wave;

    if (!Format || Format->FormatSize < sizeof(KSDATAFORMAT_WAVEFORMATEX))
        return FALSE;

    Wave = (PWAVEFORMATEXTENSIBLE)&((PKSDATAFORMAT_WAVEFORMATEX)Format)->WaveFormatEx;
    if (Wave->Format.wFormatTag == WAVE_FORMAT_PCM || Wave->Format.wFormatTag == WAVE_FORMAT_IEEE_FLOAT)
        return TRUE;
    if (Wave->Format.wFormatTag != WAVE_FORMAT_EXTENSIBLE ||
        Format->FormatSize < sizeof(KSDATAFORMAT) + sizeof(WAVEFORMATEXTENSIBLE))
    {
        return FALSE;
    }
    return IsEqualGUIDAligned(Wave->SubFormat, KSDATAFORMAT_SUBTYPE_PCM) ||
           IsEqualGUIDAligned(Wave->SubFormat, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT);
}

/* Some x64 miniports use pointer-sized stores for both ULONG outputs. */
union WAVERT_BUFFER_VALUE
{
    ULONG Value;
    ULONG_PTR Storage;
};

/* Whether the miniport's buffer lies in its MDL and starts in the first page */
static
BOOL
PinWaveRTBufferFits(
    _In_ PMDL Mdl,
    _In_ ULONG Size,
    _In_ ULONG Offset)
{
    if (!Mdl || !Size || Size > RT_MAX_BUFFER_SIZE || Offset >= PAGE_SIZE)
        return FALSE;
    return (ULONGLONG)Size + Offset <= MmGetMdlByteCount(Mdl);
}

/* A pin hands out one buffer, and only while it has a stream */
NTSTATUS
PinWaveRTCanAllocate(
    _In_ CPortPinWaveRT *Pin,
    _In_ BOOL Notification)
{
    if (!Pin->m_Stream)
        return STATUS_INVALID_DEVICE_REQUEST;
    if (Notification && !Pin->m_StreamNotification)
        return STATUS_NOT_SUPPORTED;
    if (Pin->m_Mdl)
        return STATUS_INVALID_DEVICE_REQUEST;
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Maps the miniport's buffer into the calling process. The client gets the address of the
 * buffer itself, which starts Offset bytes into the first mapped page.
 */
NTSTATUS
PinWaveRTMapBuffer(
    _In_ PIRP Irp,
    _In_ CPortPinWaveRT *Pin,
    _In_opt_ PVOID BaseAddress,
    _In_ ULONG Size,
    _In_ ULONG Offset,
    _In_ MEMORY_CACHING_TYPE CacheType)
{
    PKSRTAUDIO_BUFFER Buffer = (PKSRTAUDIO_BUFFER)Irp->AssociatedIrp.SystemBuffer;
    PVOID Address = NULL;

    _SEH2_TRY
    {
        Address = MmMapLockedPagesSpecifyCache(Pin->m_Mdl, UserMode, CacheType, BaseAddress, FALSE, NormalPagePriority);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Address = NULL;
    }
    _SEH2_END;

    if (!Address)
    {
        DPRINT1("Mapping the %lu byte WaveRT buffer failed\n", Size);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Pin->m_UserProcess = (PKPROCESS)PsGetCurrentProcess();
    ObReferenceObject(Pin->m_UserProcess);
    Pin->m_UserAddress = Address;
    Pin->m_CommonBufferSize = Size;
    Pin->m_CommonBufferOffset = Offset;
    Pin->m_CacheType = CacheType;

    Buffer->BufferAddress = (PUCHAR)Address + Offset;
    Buffer->ActualBufferSize = Size;
    Buffer->CallMemoryBarrier = (CacheType != MmCached);
    Irp->IoStatus.Information = sizeof(*Buffer);
    return STATUS_SUCCESS;
}

/**
 * @brief
 * KSPROPERTY_RTAUDIO_BUFFER: a buffer the client polls. The size is rounded up to whole pages
 * and then moved a page at a time until it holds whole frames.
 */
NTSTATUS
NTAPI
PinWaveRTAudioGetAudioBuffer(
    _In_ PIRP Irp,
    _In_ PKSIDENTIFIER Request,
    _Inout_ PVOID Data)
{
    PKSRTAUDIO_BUFFER_PROPERTY Property = (PKSRTAUDIO_BUFFER_PROPERTY)Request;
    CPortPinWaveRT *Pin = PinWaveRTFromIrp(Irp);
    MEMORY_CACHING_TYPE CacheType = MmCached;
    WAVERT_BUFFER_VALUE BufferSize = {}, BufferOffset = {};
    ULONG &Size = BufferSize.Value, &Offset = BufferOffset.Value;
    ULONG Requested, Align, Attempt;
    BOOL Growing = TRUE;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Data);

    Status = PinWaveRTCanAllocate(Pin, FALSE);
    if (!NT_SUCCESS(Status))
        return Status;
    if (!Property->RequestedBufferSize)
        return STATUS_INVALID_PARAMETER;

    Align = PinWaveRTBlockAlign(Pin->m_Format);
    if (!Align)
        return STATUS_INVALID_PARAMETER;

    Requested = ROUND_UP(min(Property->RequestedBufferSize, RT_MAX_BUFFER_SIZE), PAGE_SIZE);
    for (Attempt = 0; Attempt < 2; Attempt++)
    {
        while (Requested % Align)
        {
            if (Growing && Requested + PAGE_SIZE < RT_MAX_BUFFER_SIZE)
            {
                Requested += PAGE_SIZE;
            }
            else
            {
                Growing = FALSE;
                if (Requested <= PAGE_SIZE)
                    return STATUS_UNSUCCESSFUL;
                Requested -= PAGE_SIZE;
            }
        }

        Status = Pin->m_Stream->AllocateAudioBuffer(Requested, &Pin->m_Mdl, &Size, &Offset, &CacheType);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("AllocateAudioBuffer of %lu bytes failed, status %lx\n", Requested, Status);
            Pin->m_Mdl = NULL;
            return Status;
        }
        if (PinWaveRTBufferFits(Pin->m_Mdl, Size, Offset) && !(Size % PAGE_SIZE) && !(Size % Align))
            break;

        Pin->m_Stream->FreeAudioBuffer(Pin->m_Mdl, Size);
        Pin->m_Mdl = NULL;
    }
    if (!Pin->m_Mdl)
        return STATUS_UNSUCCESSFUL;

    Pin->m_NotificationCount = 0;
    Status = PinWaveRTMapBuffer(Irp, Pin, Property->BaseAddress, Size, Offset, CacheType);
    if (!NT_SUCCESS(Status))
    {
        Pin->m_Stream->FreeAudioBuffer(Pin->m_Mdl, Size);
        Pin->m_Mdl = NULL;
        return Status;
    }

    DPRINT1("WaveRT polled buffer: asked %lu, got %lu at offset %lu\n", Property->RequestedBufferSize, Size, Offset);
    return STATUS_SUCCESS;
}

NTSTATUS
NTAPI
PinWaveRTAudioGetHwLatency(IN PIRP Irp, IN PKSIDENTIFIER Request, IN OUT PVOID Data)
{
    PKSRTAUDIO_HWLATENCY HwLatency;
    PSUBDEVICE_DESCRIPTOR Descriptor;
    CPortPinWaveRT *Pin;

    // Get sub device descriptor
    Descriptor = (PSUBDEVICE_DESCRIPTOR)KSPROPERTY_ITEM_IRP_STORAGE(Irp);

    // Sanity check
    PC_ASSERT(Descriptor);
    PC_ASSERT(Descriptor->PortPin);
    PC_ASSERT_IRQL(DISPATCH_LEVEL);

    // Cast to pin impl
    Pin = (CPortPinWaveRT *)Descriptor->PortPin;

    // Cast to output buffer
    HwLatency = (PKSRTAUDIO_HWLATENCY)Data;

    if (Request->Flags & KSPROPERTY_TYPE_GET)
    {
        RtlMoveMemory(HwLatency, &Pin->m_Latency, sizeof(KSRTAUDIO_HWLATENCY));
        Irp->IoStatus.Information = sizeof(KSRTAUDIO_HWLATENCY);
        return STATUS_SUCCESS;
    }
    // Not supported
    return STATUS_NOT_SUPPORTED;
}

/**
 * @brief
 * Hands the client a hardware register of the stream, mapped into the process that owns the
 * buffer. Each register can be handed out once per buffer.
 */
NTSTATUS
PinWaveRTGetRegister(
    _In_ PIRP Irp,
    _Inout_ PKSRTAUDIO_HWREGISTER Register,
    _In_ BOOL Clock)
{
    PSUBDEVICE_DESCRIPTOR Descriptor;
    CPortPinWaveRT *Pin;
    PMDL Mdl;
    PVOID Address = NULL;
    NTSTATUS Status;

    Descriptor = (PSUBDEVICE_DESCRIPTOR)KSPROPERTY_ITEM_IRP_STORAGE(Irp);
    Pin = (CPortPinWaveRT *)Descriptor->PortPin;

    if (!Pin->m_Stream)
        return STATUS_INVALID_DEVICE_REQUEST;

    KeWaitForSingleObject(&Pin->m_Mutex, Executive, KernelMode, FALSE, NULL);

    /* The register follows the buffer, and only the process holding the buffer may map it */
    if ((Clock ? Pin->m_ClockMdl : Pin->m_PositionMdl) != NULL ||
        !Pin->m_Mdl ||
        (Pin->m_UserProcess && (PKPROCESS)PsGetCurrentProcess() != Pin->m_UserProcess))
    {
        Status = STATUS_INVALID_DEVICE_REQUEST;
        goto Exit;
    }

    if (Clock)
        Status = Pin->m_Stream->GetClockRegister(Register);
    else
        Status = Pin->m_Stream->GetPositionRegister(Register);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("Miniport has no %s register, status %lx\n", Clock ? "clock" : "position", Status);
        Status = STATUS_NOT_SUPPORTED;
        goto Exit;
    }

    Mdl = IoAllocateMdl(Register->Register, Register->Width / 8, FALSE, FALSE, NULL);
    if (!Mdl)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Exit;
    }
    MmBuildMdlForNonPagedPool(Mdl);

    _SEH2_TRY
    {
        Address = MmMapLockedPagesSpecifyCache(Mdl, UserMode, MmNonCached, NULL, FALSE, NormalPagePriority);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Address = NULL;
    }
    _SEH2_END;

    if (!Address)
    {
        IoFreeMdl(Mdl);
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Exit;
    }

    if (Clock)
    {
        Pin->m_ClockMdl = Mdl;
        Pin->m_ClockAddress = Address;
    }
    else
    {
        Pin->m_PositionMdl = Mdl;
        Pin->m_PositionAddress = Address;
    }

    Register->Register = Address;
    Irp->IoStatus.Information = sizeof(*Register);
    Status = STATUS_SUCCESS;

Exit:
    KeReleaseMutex(&Pin->m_Mutex, FALSE);
    return Status;
}

NTSTATUS
NTAPI
PinWaveRTAudioGetRTAudioPosition(
    _In_ PIRP Irp,
    _In_ PKSIDENTIFIER Request,
    _Inout_ PVOID Data)
{
    UNREFERENCED_PARAMETER(Request);
    return PinWaveRTGetRegister(Irp, (PKSRTAUDIO_HWREGISTER)Data, FALSE);
}

NTSTATUS
NTAPI
PinWaveRTAudioGetClockRegister(
    _In_ PIRP Irp,
    _In_ PKSIDENTIFIER Request,
    _Inout_ PVOID Data)
{
    UNREFERENCED_PARAMETER(Request);
    return PinWaveRTGetRegister(Irp, (PKSRTAUDIO_HWREGISTER)Data, TRUE);
}

/* Asks again for a size whose rounding by the miniport gives whole frames */
NTSTATUS
PinWaveRTRetryNotificationBuffer(
    _In_ CPortPinWaveRT *Pin,
    _In_ ULONG NotificationCount,
    _In_ ULONG Returned,
    _In_ ULONG Align,
    _Out_ PULONG Size,
    _Out_ PULONG Offset,
    _Out_ MEMORY_CACHING_TYPE *CacheType)
{
    PMINIPORTWAVERTSTREAMNOTIFICATION Notification = Pin->m_StreamNotification;
    ULONG Probe = Returned + 2, Step, Next, Count;
    NTSTATUS Status;

    /* A request just past the last answer shows how far the miniport rounds */
    Status = Notification->AllocateBufferWithNotification(NotificationCount, Probe, &Pin->m_Mdl, Size, Offset, CacheType);
    if (!NT_SUCCESS(Status) || !(*Size % Align))
        return Status;

    Notification->FreeBufferWithNotification(Pin->m_Mdl, Probe);
    Pin->m_Mdl = NULL;

    Step = *Size - Returned;
    Next = *Size;
    for (Count = 1; Next % Align; Count++)
    {
        if (Count >= 100)
            return STATUS_UNSUCCESSFUL;
        Next += Step;
    }
    return Notification->AllocateBufferWithNotification(NotificationCount, Next, &Pin->m_Mdl, Size, Offset, CacheType);
}

/**
 * @brief
 * KSPROPERTY_RTAUDIO_BUFFER_WITH_NOTIFICATION: the cyclic buffer of an event driven client. The
 * miniport gets the size as asked and the result must hold whole frames.
 */
NTSTATUS
NTAPI
PinWaveRTAudioGetBufferWithNotification(
    _In_ PIRP Irp,
    _In_ PKSIDENTIFIER Request,
    _Inout_ PVOID Data)
{
    PKSRTAUDIO_BUFFER_PROPERTY_WITH_NOTIFICATION Property = (PKSRTAUDIO_BUFFER_PROPERTY_WITH_NOTIFICATION)Request;
    CPortPinWaveRT *Pin = PinWaveRTFromIrp(Irp);
    MEMORY_CACHING_TYPE CacheType = MmCached;
    WAVERT_BUFFER_VALUE BufferSize = {}, BufferOffset = {};
    ULONG &Size = BufferSize.Value, &Offset = BufferOffset.Value;
    ULONG Requested, Align;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Data);

    Status = PinWaveRTCanAllocate(Pin, TRUE);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("WaveRT buffer refused, status %lx\n", Status);
        return Status;
    }

    Requested = min(Property->RequestedBufferSize, RT_MAX_BUFFER_SIZE);
    Align = PinWaveRTBlockAlign(Pin->m_Format);
    if (!Requested || Property->NotificationCount < 1 || Property->NotificationCount > 2 || !Align || Requested % Align)
    {
        DPRINT1("WaveRT buffer of %lu bytes with %lu notifications is invalid for %lu byte frames\n",
                Property->RequestedBufferSize, Property->NotificationCount, Align);
        return STATUS_INVALID_PARAMETER;
    }

    Status = Pin->m_StreamNotification->AllocateBufferWithNotification(Property->NotificationCount, Requested,
                                                                         &Pin->m_Mdl, &Size, &Offset, &CacheType);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("AllocateBufferWithNotification of %lu bytes failed, status %lx\n", Requested, Status);
        Pin->m_Mdl = NULL;
        return Status;
    }

    if (PinWaveRTIsPcm(Pin->m_Format) && (Size % Align))
    {
        Pin->m_StreamNotification->FreeBufferWithNotification(Pin->m_Mdl, Size);
        Pin->m_Mdl = NULL;
        Status = PinWaveRTRetryNotificationBuffer(Pin, Property->NotificationCount, Size, Align, &Size, &Offset, &CacheType);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("No WaveRT buffer of whole %lu byte frames, status %lx\n", Align, Status);
            Pin->m_Mdl = NULL;
            return STATUS_UNSUCCESSFUL;
        }
    }

    if (!PinWaveRTBufferFits(Pin->m_Mdl, Size, Offset) || (Size % Align))
    {
        DPRINT1("Miniport returned a bad WaveRT buffer: %lu bytes at offset %lu\n", Size, Offset);
        Pin->m_StreamNotification->FreeBufferWithNotification(Pin->m_Mdl, Size);
        Pin->m_Mdl = NULL;
        return STATUS_UNSUCCESSFUL;
    }

    Pin->m_NotificationCount = Property->NotificationCount;
    Status = PinWaveRTMapBuffer(Irp, Pin, Property->BaseAddress, Size, Offset, CacheType);
    if (!NT_SUCCESS(Status))
    {
        Pin->m_StreamNotification->FreeBufferWithNotification(Pin->m_Mdl, Size);
        Pin->m_Mdl = NULL;
        Pin->m_NotificationCount = 0;
        return Status;
    }

    DPRINT1("WaveRT buffer: asked %lu, got %lu at offset %lu, %lu notifications, cache type %d\n",
            Property->RequestedBufferSize, Size, Offset, Property->NotificationCount, CacheType);
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Registers or unregisters a client event the miniport signals at each notification point.
 * A pin keeps any number of them, known by the handle the client passed.
 */
NTSTATUS
PinWaveRTNotificationEvent(
    _In_ PIRP Irp,
    _In_ PKSIDENTIFIER Request,
    _In_ BOOL Register)
{
    PKSRTAUDIO_NOTIFICATION_EVENT_PROPERTY Property = (PKSRTAUDIO_NOTIFICATION_EVENT_PROPERTY)Request;
    CPortPinWaveRT *Pin = PinWaveRTFromIrp(Irp);
    PRT_NOTIFICATION_ENTRY Entry = NULL;
    PLIST_ENTRY Link;
    NTSTATUS Status;

    if (!Pin->m_Stream)
        return STATUS_INVALID_DEVICE_REQUEST;
    if (!Pin->m_StreamNotification)
        return STATUS_NOT_SUPPORTED;
    if (!Property->NotificationEvent)
        return STATUS_INVALID_PARAMETER;

    if (Register)
    {
        Entry = (PRT_NOTIFICATION_ENTRY)AllocateItem(NonPagedPool, sizeof(*Entry), TAG_PORTCLASS);
        if (!Entry)
            return STATUS_INSUFFICIENT_RESOURCES;

        Entry->Handle = Property->NotificationEvent;
        Status = ObReferenceObjectByHandle(Entry->Handle, EVENT_MODIFY_STATE, *ExEventObjectType, Irp->RequestorMode,
                                           (PVOID *)&Entry->Event, NULL);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("WaveRT notification event handle %p is not an event, status %lx\n", Entry->Handle, Status);
            FreeItem(Entry, TAG_PORTCLASS);
            return Status;
        }

        Status = Pin->m_StreamNotification->RegisterNotificationEvent(Entry->Event);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("RegisterNotificationEvent failed, status %lx\n", Status);
            ObDereferenceObject(Entry->Event);
            FreeItem(Entry, TAG_PORTCLASS);
            return Status;
        }

        KeWaitForSingleObject(&Pin->m_Mutex, Executive, KernelMode, FALSE, NULL);
        InsertTailList(&Pin->m_NotificationEvents, &Entry->Entry);
        KeReleaseMutex(&Pin->m_Mutex, FALSE);
        return STATUS_SUCCESS;
    }

    KeWaitForSingleObject(&Pin->m_Mutex, Executive, KernelMode, FALSE, NULL);
    for (Link = Pin->m_NotificationEvents.Flink; Link != &Pin->m_NotificationEvents; Link = Link->Flink)
    {
        if (CONTAINING_RECORD(Link, RT_NOTIFICATION_ENTRY, Entry)->Handle == Property->NotificationEvent)
        {
            Entry = CONTAINING_RECORD(Link, RT_NOTIFICATION_ENTRY, Entry);
            RemoveEntryList(&Entry->Entry);
            break;
        }
    }
    KeReleaseMutex(&Pin->m_Mutex, FALSE);

    if (!Entry)
        return STATUS_NOT_FOUND;

    Status = Pin->m_StreamNotification->UnregisterNotificationEvent(Entry->Event);
    if (!NT_SUCCESS(Status))
        DPRINT1("UnregisterNotificationEvent failed, status %lx\n", Status);
    ObDereferenceObject(Entry->Event);
    FreeItem(Entry, TAG_PORTCLASS);
    return Status;
}

NTSTATUS
NTAPI
PinWaveRTAudioRegisterNotificationEvent(
    _In_ PIRP Irp,
    _In_ PKSIDENTIFIER Request,
    _Inout_ PVOID Data)
{
    UNREFERENCED_PARAMETER(Data);
    return PinWaveRTNotificationEvent(Irp, Request, TRUE);
}

NTSTATUS
NTAPI
PinWaveRTAudioUnregisterNotificationEvent(
    _In_ PIRP Irp,
    _In_ PKSIDENTIFIER Request,
    _Inout_ PVOID Data)
{
    UNREFERENCED_PARAMETER(Data);
    return PinWaveRTNotificationEvent(Irp, Request, FALSE);
}

/**
 * @brief
 * Reports where the stream is in the cyclic buffer, in whole frames: render rounds down and
 * capture rounds up, so neither side touches a frame the hardware is still on.
 */
NTSTATUS
NTAPI
PinWaveRTAudioPosition(
    _In_ PIRP Irp,
    _In_ PKSIDENTIFIER Request,
    _Inout_ PVOID Data)
{
    PSUBDEVICE_DESCRIPTOR Descriptor;
    PKSAUDIO_POSITION Position;
    CPortPinWaveRT *Pin;
    ULONGLONG Play, Write;
    ULONG Frame;

    if (!(Request->Flags & KSPROPERTY_TYPE_GET))
        return STATUS_NOT_SUPPORTED;

    Descriptor = (PSUBDEVICE_DESCRIPTOR)KSPROPERTY_ITEM_IRP_STORAGE(Irp);
    Pin = (CPortPinWaveRT *)Descriptor->PortPin;
    Position = (PKSAUDIO_POSITION)Data;

    /* There is no position until the client has its buffer */
    if (!Pin->m_Stream || !Pin->m_CommonBufferSize)
        return STATUS_INVALID_DEVICE_REQUEST;

    Pin->m_Stream->GetPosition(Position);

    Frame = 1;
    if (Pin->m_Format->FormatSize >= sizeof(KSDATAFORMAT_WAVEFORMATEX))
        Frame = max(((PKSDATAFORMAT_WAVEFORMATEX)Pin->m_Format)->WaveFormatEx.nBlockAlign, 1);
    Play = Position->PlayOffset / Frame * Frame;
    Write = Position->WriteOffset / Frame * Frame;
    if (Pin->m_Capture)
    {
        if (Play != Position->PlayOffset)
            Play += Frame;
        if (Write != Position->WriteOffset)
            Write += Frame;
    }

    Position->PlayOffset = Play % Pin->m_CommonBufferSize;
    Position->WriteOffset = Write % Pin->m_CommonBufferSize;
    Irp->IoStatus.Information = sizeof(*Position);
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Moves the miniport stream from one state to another a step at a time. A failed step up returns
 * the stream to where it started; with Force a failed step is passed over.
 */
NTSTATUS
CPortPinWaveRT::StepDeviceState(
    _In_ KSSTATE Target,
    _In_ KSSTATE From,
    _In_ BOOL Force)
{
    KSSTATE Current = From, Next;
    NTSTATUS Status = STATUS_SUCCESS;

    while (Current != Target)
    {
        Next = (Current < Target) ? (KSSTATE)(Current + 1) : (KSSTATE)(Current - 1);
        Status = m_Stream->SetState(Next);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("WaveRT stream %s to %s failed, status %lx%s\n", PinWaveRTStateNames[Current],
                    PinWaveRTStateNames[Next], Status, Force ? ", going on" : "");
            if (!Force)
            {
                if (From < Current)
                    StepDeviceState(From, m_DeviceState, TRUE);
                return Status;
            }
            Status = STATUS_SUCCESS;
        }
        m_DeviceState = Next;
        Current = Next;
    }
    return Status;
}

/* KSPROPERTY_CONNECTION_STATE set: any state but STOP needs the buffer first */
NTSTATUS
CPortPinWaveRT::SetKsState(
    _In_ KSSTATE State)
{
    KSSTATE Old;
    NTSTATUS Status;

    if (State > KSSTATE_RUN)
        return STATUS_INVALID_PARAMETER;
    if (!m_Stream)
        return STATUS_UNSUCCESSFUL;

    KeWaitForSingleObject(&m_Mutex, Executive, KernelMode, FALSE, NULL);
    Old = m_State;
    if (State != KSSTATE_STOP && !m_Mdl)
    {
        DPRINT1("WaveRT pin asked for %s before it has a buffer\n", PinWaveRTStateNames[State]);
        Status = STATUS_INVALID_DEVICE_STATE;
    }
    else if (State >= Old)
    {
        Status = StepDeviceState(State, Old, FALSE);
        if (NT_SUCCESS(Status))
            m_State = State;
    }
    else
    {
        m_State = State;
        Status = StepDeviceState(State, Old, FALSE);
        if (!NT_SUCCESS(Status))
            m_State = Old;
    }
    KeReleaseMutex(&m_Mutex, FALSE);
    return Status;
}

/* Drops one register mapping; the caller is attached to the owning process */
VOID
CPortPinWaveRT::UnmapRegister(
    _Inout_ PMDL *Mdl,
    _Inout_ PVOID *Address)
{
    if (!*Mdl)
        return;

    if (*Address)
        MmUnmapLockedPages(*Address, *Mdl);
    IoFreeMdl(*Mdl);
    *Mdl = NULL;
    *Address = NULL;
}

/* Unmaps the client buffer from the process it was mapped in and gives it back to the miniport */
VOID
CPortPinWaveRT::ReleaseBuffer()
{
    KAPC_STATE ApcState;
    BOOL Attach;

    if (m_UserAddress || m_PositionMdl || m_ClockMdl)
    {
        Attach = m_UserProcess && (PKPROCESS)PsGetCurrentProcess() != m_UserProcess;
        if (Attach)
            KeStackAttachProcess(m_UserProcess, &ApcState);
        if (m_UserAddress)
            MmUnmapLockedPages(m_UserAddress, m_Mdl);
        UnmapRegister(&m_PositionMdl, &m_PositionAddress);
        UnmapRegister(&m_ClockMdl, &m_ClockAddress);
        if (Attach)
            KeUnstackDetachProcess(&ApcState);
        m_UserAddress = NULL;
    }
    if (m_UserProcess)
    {
        ObDereferenceObject(m_UserProcess);
        m_UserProcess = NULL;
    }

    if (m_Mdl)
    {
        if (m_NotificationCount)
            m_StreamNotification->FreeBufferWithNotification(m_Mdl, m_CommonBufferSize);
        else
            m_Stream->FreeAudioBuffer(m_Mdl, m_CommonBufferSize);
        m_Mdl = NULL;
    }
    m_CommonBufferSize = 0;
    m_CommonBufferOffset = 0;
    m_NotificationCount = 0;
}

//==================================================================================================================================

NTSTATUS
NTAPI
CPortPinWaveRT::QueryInterface(
    IN  REFIID refiid,
    OUT PVOID* Output)
{
    UNICODE_STRING GuidString;

    DPRINT("IServiceSink_fnQueryInterface entered\n");

    if (IsEqualGUIDAligned(refiid, IID_IIrpTarget) ||
        IsEqualGUIDAligned(refiid, IID_IUnknown))
    {
        *Output = PVOID(PUNKNOWN((IIrpTarget*)this));
        PUNKNOWN(*Output)->AddRef();
        return STATUS_SUCCESS;
    }
    if (RtlStringFromGUID(refiid, &GuidString) == STATUS_SUCCESS)
    {
        DPRINT1("IPinWaveRT_fnQueryInterface no interface!!! iface %S\n", GuidString.Buffer);
        ASSERT(FALSE);
        RtlFreeUnicodeString(&GuidString);
    }
    return STATUS_UNSUCCESSFUL;
}

//==================================================================================================================================

NTSTATUS
NTAPI
CPortPinWaveRT::NewIrpTarget(
    OUT struct IIrpTarget **OutTarget,
    IN PCWSTR Name,
    IN PUNKNOWN Unknown,
    IN POOL_TYPE PoolType,
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp,
    IN KSOBJECT_CREATE *CreateObject)
{
    UNIMPLEMENTED;
    return STATUS_UNSUCCESSFUL;
}

NTSTATUS
NTAPI
CPortPinWaveRT::HandleKsProperty(
    IN PIRP Irp)
{
    PKSPROPERTY Property;
    NTSTATUS Status;
    PIO_STACK_LOCATION IoStack;

    IoStack = IoGetCurrentIrpStackLocation(Irp);

    DPRINT("IPortPinWave_HandleKsProperty entered\n");

    if (IoStack->Parameters.DeviceIoControl.InputBufferLength < sizeof(KSPROPERTY))
    {
        Irp->IoStatus.Information = 0;
        Irp->IoStatus.Status = STATUS_INVALID_PARAMETER;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_INVALID_PARAMETER;
    }

    Property = (PKSPROPERTY)IoStack->Parameters.DeviceIoControl.Type3InputBuffer;

    if (IsEqualGUIDAligned(Property->Set, KSPROPSETID_Connection))
    {
        if (Property->Id == KSPROPERTY_CONNECTION_STATE)
        {
            PKSSTATE State = (PKSSTATE)Irp->UserBuffer;

            if (IoStack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(KSSTATE))
            {
                Irp->IoStatus.Information = sizeof(KSSTATE);
                Irp->IoStatus.Status = STATUS_BUFFER_TOO_SMALL;
                IoCompleteRequest(Irp, IO_NO_INCREMENT);
                return STATUS_BUFFER_TOO_SMALL;
            }

            if (Property->Flags & KSPROPERTY_TYPE_SET)
            {
                Irp->IoStatus.Information = 0;
                Status = SetKsState(*State);
                Irp->IoStatus.Status = Status;
                IoCompleteRequest(Irp, IO_NO_INCREMENT);
                return Status;
            }
            else if (Property->Flags & KSPROPERTY_TYPE_GET)
            {
                *State = m_State;
                Irp->IoStatus.Information = sizeof(KSSTATE);
                Irp->IoStatus.Status = STATUS_SUCCESS;
                IoCompleteRequest(Irp, IO_NO_INCREMENT);
                return STATUS_SUCCESS;
            }
        }
        else if (Property->Id == KSPROPERTY_CONNECTION_DATAFORMAT)
        {
            PKSDATAFORMAT DataFormat = (PKSDATAFORMAT)Irp->UserBuffer;
            if (Property->Flags & KSPROPERTY_TYPE_SET)
            {
                PKSDATAFORMAT NewDataFormat;
                if (!RtlCompareMemory(DataFormat, m_Format, DataFormat->FormatSize))
                {
                    Irp->IoStatus.Information = DataFormat->FormatSize;
                    Irp->IoStatus.Status = STATUS_SUCCESS;
                    IoCompleteRequest(Irp, IO_NO_INCREMENT);
                    return STATUS_SUCCESS;
                }

                NewDataFormat = (PKSDATAFORMAT)AllocateItem(NonPagedPool, DataFormat->FormatSize, TAG_PORTCLASS);
                if (!NewDataFormat)
                {
                    Irp->IoStatus.Information = 0;
                    Irp->IoStatus.Status = STATUS_NO_MEMORY;
                    IoCompleteRequest(Irp, IO_NO_INCREMENT);
                    return STATUS_NO_MEMORY;
                }
                RtlMoveMemory(NewDataFormat, DataFormat, DataFormat->FormatSize);

                if (m_Stream)
                {
#if 0
                    ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL);
                    ASSERT(NewDataFormat->FormatSize == sizeof(KSDATAFORMAT_WAVEFORMATEX));
                    ASSERT(IsEqualGUIDAligned(&((PKSDATAFORMAT_WAVEFORMATEX)NewDataFormat)->DataFormat.MajorFormat, &KSDATAFORMAT_TYPE_AUDIO));
                    ASSERT(IsEqualGUIDAligned(&((PKSDATAFORMAT_WAVEFORMATEX)NewDataFormat)->DataFormat.SubFormat, &KSDATAFORMAT_SUBTYPE_PCM));
                    ASSERT(IsEqualGUIDAligned(&((PKSDATAFORMAT_WAVEFORMATEX)NewDataFormat)->DataFormat.Specifier, &KSDATAFORMAT_SPECIFIER_WAVEFORMATEX));

                    ASSERT(m_State == KSSTATE_STOP);
#endif
                    DPRINT("NewDataFormat: Channels %u Bits %u Samples %u\n", ((PKSDATAFORMAT_WAVEFORMATEX)NewDataFormat)->WaveFormatEx.nChannels,
                                                                                 ((PKSDATAFORMAT_WAVEFORMATEX)NewDataFormat)->WaveFormatEx.wBitsPerSample,
                                                                                 ((PKSDATAFORMAT_WAVEFORMATEX)NewDataFormat)->WaveFormatEx.nSamplesPerSec);

                    Status = m_Stream->SetFormat(NewDataFormat);
                    if (NT_SUCCESS(Status))
                    {
                        if (m_Format)
                            FreeItem(m_Format, TAG_PORTCLASS);

                        m_Format = NewDataFormat;
                        Irp->IoStatus.Information = DataFormat->FormatSize;
                        Irp->IoStatus.Status = STATUS_SUCCESS;
                        IoCompleteRequest(Irp, IO_NO_INCREMENT);
                        return STATUS_SUCCESS;
                    }
                }
                DPRINT("Failed to set format\n");
                Irp->IoStatus.Information = 0;
                Irp->IoStatus.Status = STATUS_UNSUCCESSFUL;
                IoCompleteRequest(Irp, IO_NO_INCREMENT);
                return STATUS_UNSUCCESSFUL;
            }
            else if (Property->Flags & KSPROPERTY_TYPE_GET)
            {
                if (!m_Format)
                {
                    DPRINT("No format\n");
                    Irp->IoStatus.Information = 0;
                    Irp->IoStatus.Status = STATUS_UNSUCCESSFUL;
                    IoCompleteRequest(Irp, IO_NO_INCREMENT);
                    return STATUS_UNSUCCESSFUL;
                }
                if (m_Format->FormatSize > IoStack->Parameters.DeviceIoControl.OutputBufferLength)
                {
                    Irp->IoStatus.Information = m_Format->FormatSize;
                    Irp->IoStatus.Status = STATUS_BUFFER_TOO_SMALL;
                    IoCompleteRequest(Irp, IO_NO_INCREMENT);
                    return STATUS_BUFFER_TOO_SMALL;
                }

                RtlMoveMemory(DataFormat, m_Format, m_Format->FormatSize);
                Irp->IoStatus.Information = DataFormat->FormatSize;
                Irp->IoStatus.Status = STATUS_SUCCESS;
                IoCompleteRequest(Irp, IO_NO_INCREMENT);
                return STATUS_SUCCESS;
            }
        }

    }
    /* handle property with subdevice descriptor */
    Status = PcHandlePropertyWithTable(
        Irp, m_Descriptor->FilterPropertySetCount, m_Descriptor->FilterPropertySet,
        m_Descriptor);
    if (Status != STATUS_PENDING)
    {
        Irp->IoStatus.Status = Status;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
    }
    return Status;
}

NTSTATUS
NTAPI
CPortPinWaveRT::DeviceIoControl(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    PIO_STACK_LOCATION IoStack;

    IoStack = IoGetCurrentIrpStackLocation(Irp);

    switch (IoStack->Parameters.DeviceIoControl.IoControlCode)
    {
        case IOCTL_KS_PROPERTY:
            return HandleKsProperty(Irp);

        case IOCTL_KS_ENABLE_EVENT:
        case IOCTL_KS_DISABLE_EVENT:
        {
            NTSTATUS Status = PcHandleEventIoctl(Irp, m_Descriptor);

            if (Status != STATUS_PENDING)
            {
                Irp->IoStatus.Status = Status;
                IoCompleteRequest(Irp, IO_NO_INCREMENT);
            }
            return Status;
        }

        case IOCTL_KS_HANDSHAKE:
            /* FIXME UNIMPLEMENTED */
            UNIMPLEMENTED_ONCE;
            break;

        case IOCTL_KS_METHOD:
            /* FIXME UNIMPLEMENTED */
            UNIMPLEMENTED_ONCE;
            return KsDefaultDeviceIoCompletion(DeviceObject, Irp);

        default:
            return KsDefaultDeviceIoCompletion(DeviceObject, Irp);
    }

    Irp->IoStatus.Information = 0;
    Irp->IoStatus.Status = STATUS_UNSUCCESSFUL;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);

    return STATUS_UNSUCCESSFUL;
}

NTSTATUS
NTAPI
CPortPinWaveRT::Read(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    return KsDispatchInvalidDeviceRequest(DeviceObject, Irp);
}

NTSTATUS
NTAPI
CPortPinWaveRT::Write(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    return KsDispatchInvalidDeviceRequest(DeviceObject, Irp);
}

NTSTATUS
NTAPI
CPortPinWaveRT::Flush(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    return KsDispatchInvalidDeviceRequest(DeviceObject, Irp);
}

VOID
NTAPI
CloseStreamRoutine(
    IN PDEVICE_OBJECT  DeviceObject,
    IN PVOID Context)
{
    PMINIPORTWAVERTSTREAM Stream;
    NTSTATUS Status;
    ISubdevice *ISubDevice;
    PSUBDEVICE_DESCRIPTOR Descriptor;
    CPortPinWaveRT * This;
    PCLOSESTREAM_CONTEXT Ctx = (PCLOSESTREAM_CONTEXT)Context;

    This = (CPortPinWaveRT*)Ctx->Pin;

    DPRINT("CloseStreamRoutine entered Irql %u\n", KeGetCurrentIrql());

    if (This->m_Stream)
    {
        /* Closing stops the stream whatever the miniport says on the way */
        This->StepDeviceState(KSSTATE_STOP, This->m_DeviceState, TRUE);
        This->m_State = KSSTATE_STOP;
    }

    if (This->m_StreamNotification)
    {
        while (!IsListEmpty(&This->m_NotificationEvents))
        {
            PRT_NOTIFICATION_ENTRY Entry = CONTAINING_RECORD(RemoveHeadList(&This->m_NotificationEvents),
                                                             RT_NOTIFICATION_ENTRY, Entry);

            This->m_StreamNotification->UnregisterNotificationEvent(Entry->Event);
            ObDereferenceObject(Entry->Event);
            FreeItem(Entry, TAG_PORTCLASS);
        }
    }

    if (This->m_Stream)
        This->ReleaseBuffer();

    if (This->m_StreamNotification)
    {
        This->m_StreamNotification->Release();
        This->m_StreamNotification = NULL;
    }

    Status = This->m_Port->QueryInterface(IID_ISubdevice, (PVOID*)&ISubDevice);
    if (NT_SUCCESS(Status))
    {
        Status = ISubDevice->GetDescriptor(&Descriptor);
        if (NT_SUCCESS(Status))
        {
            Descriptor->Factory.Instances[This->m_ConnectDetails->PinId].CurrentPinInstanceCount--;
        }
        ISubDevice->Release();
    }

    if (This->m_Format)
    {
        FreeItem(This->m_Format, TAG_PORTCLASS);
        This->m_Format = NULL;
    }

    // Complete the irp
    Ctx->Irp->IoStatus.Information = 0;
    Ctx->Irp->IoStatus.Status = STATUS_SUCCESS;
    IoCompleteRequest(Ctx->Irp, IO_NO_INCREMENT);

    // Free the work item
    IoFreeWorkItem(Ctx->WorkItem);

    // Free work item ctx
    FreeItem(Ctx, TAG_PORTCLASS);

    if (This->m_Stream)
    {
        Stream = This->m_Stream;
        This->m_Stream = NULL;
        DPRINT("Closing stream at Irql %u\n", KeGetCurrentIrql());
        Stream->Release();
    }

    DPRINT("Freeing Pin %p\n", This);
    This->Release();
}

NTSTATUS
NTAPI
CPortPinWaveRT::Close(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    PCLOSESTREAM_CONTEXT Ctx = NULL;

    /* Events enabled on the pin end with it */
    if (m_Descriptor)
        PcFreeFileEvents(m_Descriptor, IoGetCurrentIrpStackLocation(Irp)->FileObject);

    if (m_Stream)
    {
        Ctx = (PCLOSESTREAM_CONTEXT)AllocateItem(NonPagedPool, sizeof(CLOSESTREAM_CONTEXT), TAG_PORTCLASS);
        if (!Ctx)
        {
            DPRINT("Failed to allocate stream context\n");
            goto cleanup;
        }

        Ctx->WorkItem = IoAllocateWorkItem(DeviceObject);
        if (!Ctx->WorkItem)
        {
            DPRINT("Failed to allocate work item\n");
            goto cleanup;
        }

        Ctx->Irp = Irp;
        Ctx->Pin = this;

        IoMarkIrpPending(Irp);
        Irp->IoStatus.Information = 0;
        Irp->IoStatus.Status = STATUS_PENDING;

        // Defer work item
        IoQueueWorkItem(Ctx->WorkItem, CloseStreamRoutine, DelayedWorkQueue, (PVOID)Ctx);
        // Return result
        return STATUS_PENDING;
    }
    Irp->IoStatus.Information = 0;
    Irp->IoStatus.Status = STATUS_SUCCESS;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);

    return STATUS_SUCCESS;

cleanup:

    if (Ctx)
        FreeItem(Ctx, TAG_PORTCLASS);

    Irp->IoStatus.Information = 0;
    Irp->IoStatus.Status = STATUS_UNSUCCESSFUL;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_UNSUCCESSFUL;

}

NTSTATUS
NTAPI
CPortPinWaveRT::QuerySecurity(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    return KsDispatchInvalidDeviceRequest(DeviceObject, Irp);
}

NTSTATUS
NTAPI
CPortPinWaveRT::SetSecurity(
    IN PDEVICE_OBJECT DeviceObject,
    IN PIRP Irp)
{
    return KsDispatchInvalidDeviceRequest(DeviceObject, Irp);
}

BOOLEAN
NTAPI
CPortPinWaveRT::FastDeviceIoControl(
    IN PFILE_OBJECT FileObject,
    IN BOOLEAN Wait,
    IN PVOID InputBuffer,
    IN ULONG InputBufferLength,
    OUT PVOID OutputBuffer,
    IN ULONG OutputBufferLength,
    IN ULONG IoControlCode,
    OUT PIO_STATUS_BLOCK StatusBlock,
    IN PDEVICE_OBJECT DeviceObject)
{
    return FALSE;
}

BOOLEAN
NTAPI
CPortPinWaveRT::FastRead(
    IN PFILE_OBJECT FileObject,
    IN PLARGE_INTEGER FileOffset,
    IN ULONG Length,
    IN BOOLEAN Wait,
    IN ULONG LockKey,
    IN PVOID Buffer,
    OUT PIO_STATUS_BLOCK StatusBlock,
    IN PDEVICE_OBJECT DeviceObject)
{
    return FALSE;
}

BOOLEAN
NTAPI
CPortPinWaveRT::FastWrite(
    IN PFILE_OBJECT FileObject,
    IN PLARGE_INTEGER FileOffset,
    IN ULONG Length,
    IN BOOLEAN Wait,
    IN ULONG LockKey,
    IN PVOID Buffer,
    OUT PIO_STATUS_BLOCK StatusBlock,
    IN PDEVICE_OBJECT DeviceObject)
{
    return FALSE;
}

NTSTATUS
NTAPI
CPortPinWaveRT::Init(
    IN PPORTWAVERT Port,
    IN PPORTFILTERWAVERT Filter,
    IN KSPIN_CONNECT * ConnectDetails,
    IN KSPIN_DESCRIPTOR * KsPinDescriptor,
    IN PDEVICE_OBJECT DeviceObject)
{
    NTSTATUS Status;
    PKSDATAFORMAT DataFormat;
    ISubdevice *Subdevice = NULL;
    PSUBDEVICE_DESCRIPTOR SubDeviceDescriptor = NULL;

    Port->AddRef();
    Filter->AddRef();

    m_Port = Port;
    m_Filter = Filter;
    m_KsPinDescriptor = KsPinDescriptor;
    m_ConnectDetails = ConnectDetails;
    m_Miniport = GetWaveRTMiniport(Port);
    m_State = KSSTATE_STOP;
    m_DeviceState = KSSTATE_STOP;
    InitializeListHead(&m_NotificationEvents);
    KeInitializeMutex(&m_Mutex, 0);

    DataFormat = (PKSDATAFORMAT)(ConnectDetails + 1);

    DPRINT("CPortPinWaveRT::Init entered\n");

    m_Format = (PKSDATAFORMAT)AllocateItem(NonPagedPool, DataFormat->FormatSize, TAG_PORTCLASS);
    if (!m_Format)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlMoveMemory(m_Format, DataFormat, DataFormat->FormatSize);

    Status = NewPortWaveRTStream(&m_PortStream);
    if (!NT_SUCCESS(Status))
    {
        goto cleanup;
    }
    if (KsPinDescriptor->Communication == KSPIN_COMMUNICATION_SINK && KsPinDescriptor->DataFlow == KSPIN_DATAFLOW_IN)
    {
        m_Capture = FALSE;
    }
    else if (KsPinDescriptor->Communication == KSPIN_COMMUNICATION_SINK && KsPinDescriptor->DataFlow == KSPIN_DATAFLOW_OUT)
    {
        m_Capture = TRUE;
    }
    else
    {
        DPRINT("Unexpected Communication %u DataFlow %u\n", KsPinDescriptor->Communication, KsPinDescriptor->DataFlow);
        KeBugCheck(0);
        while(TRUE);
    }
    Status = m_Miniport->NewStream(&m_Stream, m_PortStream, ConnectDetails->PinId, m_Capture, m_Format);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("WaveRT NewStream on pin %lu failed, status %lx\n", ConnectDetails->PinId, Status);
        goto cleanup;
    }

    // Get subdevice interface
    Status = Port->QueryInterface(IID_ISubdevice, (PVOID *)&Subdevice);

    if (!NT_SUCCESS(Status))
        goto cleanup;

    Status = Subdevice->GetDescriptor(&SubDeviceDescriptor);
    if (!NT_SUCCESS(Status))
    {
        // Failed to get descriptor
        Subdevice->Release();
        goto cleanup;
    }

    // Initialize event management
    InitializeListHead(&m_EventList);
    KeInitializeSpinLock(&m_EventListLock);

    Status = PcCreateSubdeviceDescriptor(
        &m_Descriptor, SubDeviceDescriptor->InterfaceCount, SubDeviceDescriptor->Interfaces,
        0, /* FIXME KSINTERFACE_STANDARD with KSINTERFACE_STANDARD_STREAMING / KSINTERFACE_STANDARD_LOOPED_STREAMING */
        NULL,
        sizeof(PinWaveRTPropertySet) / sizeof(KSPROPERTY_SET),
        PinWaveRTPropertySet,
        0,
        0,
        0,
        NULL,
        0,
        NULL,
        SubDeviceDescriptor->DeviceDescriptor);
    if (!NT_SUCCESS(Status))
    {
        DPRINT1("WaveRT pin %lu descriptor failed, status %lx\n", ConnectDetails->PinId, Status);
        Subdevice->Release();
        goto cleanup;
    }

    m_Descriptor->UnknownStream = (PUNKNOWN)m_Stream;
    m_Descriptor->UnknownMiniport = SubDeviceDescriptor->UnknownMiniport;
    m_Descriptor->PortPin = (PVOID)this;
    m_Descriptor->EventList = &m_EventList;
    m_Descriptor->EventListLock = &m_EventListLock;
    m_Descriptor->PortEvents = SubDeviceDescriptor->PortEvents;
    m_Descriptor->PinId = ConnectDetails->PinId;

    // Release subdevice descriptor
    Subdevice->Release();

    m_Stream->GetHWLatency(&m_Latency);
    DPRINT("Latency FifoSize %u ChipsetDelay %u CodecDelay %u\n", m_Latency.FifoSize, m_Latency.ChipsetDelay, m_Latency.CodecDelay);

    /* Without notifications the pin still serves a polled buffer */
    if (!NT_SUCCESS(m_Stream->QueryInterface(IID_IMiniportWaveRTStreamNotification, (PVOID*)&m_StreamNotification)))
    {
        DPRINT1("WaveRT pin %lu stream has no notification interface\n", ConnectDetails->PinId);
        m_StreamNotification = NULL;
    }
    return STATUS_SUCCESS;

cleanup:
    if (m_Format)
    {
        FreeItem(m_Format, TAG_PORTCLASS);
        m_Format = NULL;
    }

    if (m_StreamNotification)
    {
        m_StreamNotification->Release();
        m_StreamNotification = NULL;
    }

    if (m_Stream)
    {
        m_Stream->Release();
        m_Stream = NULL;
    }
    else
    {
        if (m_PortStream)
        {
            m_PortStream->Release();
            m_PortStream = NULL;
        }

    }
    return Status;
}

NTSTATUS
NewPortPinWaveRT(
    OUT IPortPinWaveRT ** OutPin)
{
    CPortPinWaveRT * This;

    This = new(NonPagedPool, TAG_PORTCLASS) CPortPinWaveRT(NULL);
    if (!This)
        return STATUS_INSUFFICIENT_RESOURCES;

    This->AddRef();

    // Store result
    *OutPin = (PPORTPINWAVERT)This;

    return STATUS_SUCCESS;
}
