/*
 * PROJECT:     ReactOS Audio Engine
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Kernel streaming filters and the pins endpoints stream through
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "engine.h"

static const GUID AeKsPinSet = { STATIC_KSPROPSETID_Pin };
static const GUID AeKsConnectionSet = { STATIC_KSPROPSETID_Connection };
static const GUID AeKsAudioSet = { STATIC_KSPROPSETID_Audio };
static const GUID AeKsRtAudioSet = { STATIC_KSPROPSETID_RtAudio };
static const GUID AeKsInterfaceSet = { STATIC_KSINTERFACESETID_Standard };
static const GUID AeKsMediumSet = { STATIC_KSMEDIUMSETID_Standard };
static const GUID AeKsTypeAudio = { STATIC_KSDATAFORMAT_TYPE_AUDIO };
static const GUID AeKsSubtypePcm = { STATIC_KSDATAFORMAT_SUBTYPE_PCM };
static const GUID AeKsSubtypeFloat = { STATIC_KSDATAFORMAT_SUBTYPE_IEEE_FLOAT };
static const GUID AeKsSpecifierWave = { STATIC_KSDATAFORMAT_SPECIFIER_WAVEFORMATEX };
static const GUID AeKsWildcard = { STATIC_GUID_NULL };

/**
 * @brief
 * Sends a KS request and waits for it; KS handles are opened for overlapped I/O.
 *
 * @return
 * A Win32 error code, ERROR_MORE_DATA when Out is too small for the answer.
 */
DWORD
AeKsIoctl(
    _In_ HANDLE Object,
    _In_ ULONG Code,
    _In_reads_bytes_opt_(InSize) PVOID In,
    _In_ ULONG InSize,
    _Out_writes_bytes_opt_(OutSize) PVOID Out,
    _In_ ULONG OutSize,
    _Out_opt_ PULONG Returned)
{
    OVERLAPPED Overlapped;
    DWORD Bytes = 0, Error = ERROR_SUCCESS;

    ZeroMemory(&Overlapped, sizeof(Overlapped));
    Overlapped.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!Overlapped.hEvent)
        return GetLastError();

    if (!DeviceIoControl(Object, Code, In, InSize, Out, OutSize, &Bytes, &Overlapped))
    {
        Error = GetLastError();
        if (Error == ERROR_IO_PENDING)
            Error = GetOverlappedResult(Object, &Overlapped, &Bytes, TRUE) ? ERROR_SUCCESS : GetLastError();
    }
    CloseHandle(Overlapped.hEvent);

    /* Size queries answer with the size and one of several warnings */
    if (Error == ERROR_INSUFFICIENT_BUFFER || Error == ERROR_BUFFER_OVERFLOW)
        Error = ERROR_MORE_DATA;
    if (Returned)
        *Returned = Bytes;
    return Error;
}

DWORD
AeKsOpenFilter(
    _In_ PCWSTR Path,
    _Out_ PHANDLE Filter)
{
    *Filter = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
                          FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED, NULL);
    if (*Filter == INVALID_HANDLE_VALUE)
    {
        *Filter = NULL;
        return GetLastError();
    }
    return ERROR_SUCCESS;
}

DWORD
AeKsPinProperty(
    _In_ HANDLE Filter,
    _In_ ULONG Pin,
    _In_ ULONG Id,
    _Out_writes_bytes_opt_(Size) PVOID Data,
    _In_ ULONG Size,
    _Out_opt_ PULONG Returned)
{
    KSP_PIN Property;

    ZeroMemory(&Property, sizeof(Property));
    Property.Property.Set = AeKsPinSet;
    Property.Property.Id = Id;
    Property.Property.Flags = KSPROPERTY_TYPE_GET;
    Property.PinId = Pin;
    return AeKsIoctl(Filter, IOCTL_KS_PROPERTY, &Property, sizeof(Property), Data, Size, Returned);
}

/* Reads a variable sized property into a heap block the caller frees */
static
DWORD
AeKsReadItems(
    _In_ HANDLE Object,
    _In_reads_bytes_(PropertySize) PVOID Property,
    _In_ ULONG PropertySize,
    _Outptr_ PKSMULTIPLE_ITEM *Items)
{
    ULONG Size = 0, Returned;
    DWORD Error;
    PVOID Data;

    *Items = NULL;
    Error = AeKsIoctl(Object, IOCTL_KS_PROPERTY, Property, PropertySize, NULL, 0, &Size);
    if (Error != ERROR_SUCCESS && Error != ERROR_MORE_DATA)
        return Error;

    /* Drivers that do not say how much they have get a growing buffer */
    if (Size < sizeof(KSMULTIPLE_ITEM))
        Size = 4096;

    for (;;)
    {
        Data = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
        if (!Data)
            return ERROR_NOT_ENOUGH_MEMORY;

        Returned = 0;
        Error = AeKsIoctl(Object, IOCTL_KS_PROPERTY, Property, PropertySize, Data, Size, &Returned);
        if (Error == ERROR_SUCCESS && Returned >= sizeof(KSMULTIPLE_ITEM) && ((PKSMULTIPLE_ITEM)Data)->Size <= Returned)
        {
            *Items = (PKSMULTIPLE_ITEM)Data;
            return ERROR_SUCCESS;
        }
        HeapFree(GetProcessHeap(), 0, Data);

        if (Error != ERROR_MORE_DATA || Size >= AE_KS_MAX_ITEMS_BYTES)
            return (Error == ERROR_SUCCESS) ? ERROR_INVALID_DATA : Error;
        Size = max(Size * 2, Returned);
    }
}

DWORD
AeKsPinItems(
    _In_ HANDLE Filter,
    _In_ ULONG Pin,
    _In_ ULONG Id,
    _Outptr_ PKSMULTIPLE_ITEM *Items)
{
    KSP_PIN Property;

    ZeroMemory(&Property, sizeof(Property));
    Property.Property.Set = AeKsPinSet;
    Property.Property.Id = Id;
    Property.Property.Flags = KSPROPERTY_TYPE_GET;
    Property.PinId = Pin;
    return AeKsReadItems(Filter, &Property, sizeof(Property), Items);
}

DWORD
AeKsFilterItems(
    _In_ HANDLE Filter,
    _In_ const GUID *Set,
    _In_ ULONG Id,
    _Outptr_ PKSMULTIPLE_ITEM *Items)
{
    KSPROPERTY Property;

    Property.Set = *Set;
    Property.Id = Id;
    Property.Flags = KSPROPERTY_TYPE_GET;
    return AeKsReadItems(Filter, &Property, sizeof(Property), Items);
}

/* Whether one data range is audio a host can stream, PCM or float in a WAVEFORMATEX */
static
BOOL
AeKsRangeIsWave(
    _In_ const KSDATARANGE *Range)
{
    if (!IsEqualGUID(Range->MajorFormat, AeKsTypeAudio) && !IsEqualGUID(Range->MajorFormat, AeKsWildcard))
        return FALSE;
    if (!IsEqualGUID(Range->Specifier, AeKsSpecifierWave) && !IsEqualGUID(Range->Specifier, AeKsWildcard))
        return FALSE;
    return IsEqualGUID(Range->SubFormat, AeKsSubtypePcm) || IsEqualGUID(Range->SubFormat, AeKsSubtypeFloat) ||
           IsEqualGUID(Range->SubFormat, AeKsWildcard);
}

/* Walks the ranges of a KSMULTIPLE_ITEM; each range is 8 byte aligned */
static
const KSDATARANGE *
AeKsNextRange(
    _In_ const KSMULTIPLE_ITEM *Ranges,
    _In_opt_ const KSDATARANGE *Range)
{
    const BYTE *End = (const BYTE *)Ranges + Ranges->Size;
    const BYTE *Next;

    if (!Range)
        Next = (const BYTE *)(Ranges + 1);
    else
        Next = (const BYTE *)Range + ((Range->FormatSize + 7) & ~7UL);

    if (Next + sizeof(KSDATARANGE) > End)
        return NULL;
    Range = (const KSDATARANGE *)Next;
    if (Range->FormatSize < sizeof(KSDATARANGE) || Next + Range->FormatSize > End)
        return NULL;
    return Range;
}

BOOL
AeKsRangesHaveWave(
    _In_ const KSMULTIPLE_ITEM *Ranges)
{
    const KSDATARANGE *Range = NULL;

    while ((Range = AeKsNextRange(Ranges, Range)) != NULL)
    {
        if (AeKsRangeIsWave(Range))
            return TRUE;
    }
    return FALSE;
}

/**
 * @brief
 * Whether a pin's data ranges take a format; a range without audio limits takes any wave format.
 */
BOOL
AeKsRangesTake(
    _In_ const KSMULTIPLE_ITEM *Ranges,
    _In_ const WAVEFORMATEXTENSIBLE *Format)
{
    const KSDATARANGE *Range = NULL;
    const KSDATARANGE_AUDIO *Audio;
    const GUID *SubFormat = &Format->SubFormat;

    if (Format->Format.wFormatTag == WAVE_FORMAT_PCM)
        SubFormat = &AeKsSubtypePcm;
    else if (Format->Format.wFormatTag == WAVE_FORMAT_IEEE_FLOAT)
        SubFormat = &AeKsSubtypeFloat;

    while ((Range = AeKsNextRange(Ranges, Range)) != NULL)
    {
        if (!AeKsRangeIsWave(Range))
            continue;
        if (!IsEqualGUID(Range->SubFormat, *SubFormat) && !IsEqualGUID(Range->SubFormat, AeKsWildcard))
            continue;
        if (Range->FormatSize < sizeof(KSDATARANGE_AUDIO))
            return TRUE;

        Audio = (const KSDATARANGE_AUDIO *)Range;
        if (Audio->MaximumChannels != (ULONG)-1 && Format->Format.nChannels > Audio->MaximumChannels)
            continue;
        if (Format->Format.wBitsPerSample < Audio->MinimumBitsPerSample ||
            Format->Format.wBitsPerSample > Audio->MaximumBitsPerSample)
        {
            continue;
        }
        if (Format->Format.nSamplesPerSec < Audio->MinimumSampleFrequency ||
            Format->Format.nSamplesPerSec > Audio->MaximumSampleFrequency)
        {
            continue;
        }
        return TRUE;
    }
    return FALSE;
}

static
DWORD
AeKsSetState(
    _In_ HANDLE Pin,
    _In_ KSSTATE State)
{
    KSPROPERTY Property;

    Property.Set = AeKsConnectionSet;
    Property.Id = KSPROPERTY_CONNECTION_STATE;
    Property.Flags = KSPROPERTY_TYPE_SET;
    return AeKsIoctl(Pin, IOCTL_KS_PROPERTY, &Property, sizeof(Property), &State, sizeof(State), NULL);
}

/* Creates the pin in the given format, extensible first and then as plain PCM or float */
static
DWORD
AeKsCreatePin(
    _In_ HANDLE Filter,
    _In_ ULONG PinId,
    _In_ ULONG Flow,
    _In_ const WAVEFORMATEXTENSIBLE *Format,
    _Out_ PHANDLE Pin)
{
    struct
    {
        KSPIN_CONNECT Connect;
        KSDATAFORMAT_WAVEFORMATEX DataFormat;
        BYTE Extra[sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX)];
    } Request;
    ULONG Attempt, Extra;
    DWORD Error = ERROR_NOT_SUPPORTED;

    for (Attempt = 0; Attempt < 2; Attempt++)
    {
        ZeroMemory(&Request, sizeof(Request));
        Request.Connect.Interface.Set = AeKsInterfaceSet;
        Request.Connect.Interface.Id = KSINTERFACE_STANDARD_STREAMING;
        Request.Connect.Medium.Set = AeKsMediumSet;
        Request.Connect.Medium.Id = KSMEDIUM_TYPE_ANYINSTANCE;
        Request.Connect.PinId = PinId;
        Request.Connect.Priority.PriorityClass = KSPRIORITY_NORMAL;
        Request.Connect.Priority.PrioritySubClass = KSPRIORITY_NORMAL;

        Request.DataFormat.DataFormat.MajorFormat = AeKsTypeAudio;
        Request.DataFormat.DataFormat.Specifier = AeKsSpecifierWave;
        Request.DataFormat.DataFormat.SampleSize = Format->Format.nBlockAlign;
        Request.DataFormat.WaveFormatEx = Format->Format;

        if (Attempt == 0)
        {
            Extra = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
            Request.DataFormat.DataFormat.SubFormat = Format->SubFormat;
            CopyMemory(Request.Extra, (const BYTE *)Format + sizeof(WAVEFORMATEX), Extra);
        }
        else
        {
            /* Older drivers know only the plain tags */
            Extra = 0;
            Request.DataFormat.DataFormat.SubFormat = Format->SubFormat;
            Request.DataFormat.WaveFormatEx.wFormatTag = IsEqualGUID(Format->SubFormat, AeKsSubtypeFloat) ?
                                                         WAVE_FORMAT_IEEE_FLOAT : WAVE_FORMAT_PCM;
            Request.DataFormat.WaveFormatEx.cbSize = 0;
        }
        Request.DataFormat.DataFormat.FormatSize = sizeof(KSDATAFORMAT_WAVEFORMATEX) + Extra;

        Error = KsCreatePin(Filter, &Request.Connect, Flow == AE_FLOW_RENDER ? GENERIC_WRITE : GENERIC_READ, Pin);
        if (Error == ERROR_SUCCESS)
            return ERROR_SUCCESS;
        *Pin = NULL;
    }
    return Error;
}

/* Asks a WaveRT pin for its cyclic buffer; fails on pins that stream packets */
static
DWORD
AeKsGetRtBuffer(
    _Inout_ PAE_KS_STREAM Stream,
    _In_ ULONG RequestedBytes)
{
    KSRTAUDIO_BUFFER_PROPERTY_WITH_NOTIFICATION Property;
    KSRTAUDIO_NOTIFICATION_EVENT_PROPERTY Event;
    KSRTAUDIO_BUFFER Buffer;
    DWORD Error;

    ZeroMemory(&Property, sizeof(Property));
    Property.Property.Set = AeKsRtAudioSet;
    Property.Property.Id = KSPROPERTY_RTAUDIO_BUFFER_WITH_NOTIFICATION;
    Property.Property.Flags = KSPROPERTY_TYPE_GET;
    Property.RequestedBufferSize = RequestedBytes;
    Property.NotificationCount = 2;

    ZeroMemory(&Buffer, sizeof(Buffer));
    Error = AeKsIoctl(Stream->Pin, IOCTL_KS_PROPERTY, &Property, sizeof(Property), &Buffer, sizeof(Buffer), NULL);
    if (Error != ERROR_SUCCESS)
        return Error;
    if (!Buffer.BufferAddress || Buffer.ActualBufferSize < 2 * Stream->FrameBytes)
        return ERROR_INVALID_DATA;

    Stream->RtEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!Stream->RtEvent)
        return GetLastError();

    ZeroMemory(&Event, sizeof(Event));
    Event.Property.Set = AeKsRtAudioSet;
    Event.Property.Id = KSPROPERTY_RTAUDIO_REGISTER_NOTIFICATION_EVENT;
    Event.Property.Flags = KSPROPERTY_TYPE_GET;
    Event.NotificationEvent = Stream->RtEvent;
    Error = AeKsIoctl(Stream->Pin, IOCTL_KS_PROPERTY, &Event, sizeof(Event), NULL, 0, NULL);
    if (Error != ERROR_SUCCESS)
        return Error;

    Stream->RtRegistered = TRUE;
    Stream->RtBuffer = (BYTE *)Buffer.BufferAddress;
    Stream->RtHalfBytes = (Buffer.ActualBufferSize / 2) / Stream->FrameBytes * Stream->FrameBytes;
    ZeroMemory(Stream->RtBuffer, Buffer.ActualBufferSize);
    return ERROR_SUCCESS;
}

static
VOID
AeKsFreePackets(
    _Inout_ PAE_KS_STREAM Stream)
{
    ULONG Index;

    for (Index = 0; Index < AE_KS_PACKETS; Index++)
    {
        if (Stream->Overlapped[Index].hEvent)
            CloseHandle(Stream->Overlapped[Index].hEvent);
        Stream->Overlapped[Index].hEvent = NULL;
    }
    if (Stream->Packets)
        HeapFree(GetProcessHeap(), 0, Stream->Packets);
    Stream->Packets = NULL;
}

/**
 * @brief
 * Opens a streaming pin of a filter in a format. WaveRT pins share a cyclic buffer that the
 * hardware reports each half of; other pins take packets of PeriodFrames.
 */
DWORD
AeKsStreamOpen(
    _In_ PCWSTR FilterPath,
    _In_ ULONG PinId,
    _In_ ULONG Flow,
    _In_ const WAVEFORMATEXTENSIBLE *Format,
    _In_ ULONG PeriodFrames,
    _Out_ PAE_KS_STREAM Stream)
{
    ULONG Index;
    DWORD Error;

    ZeroMemory(Stream, sizeof(*Stream));
    Stream->Flow = Flow;
    Stream->FrameBytes = Format->Format.nBlockAlign;
    if (!Stream->FrameBytes || !PeriodFrames)
        return ERROR_INVALID_PARAMETER;

    Error = AeKsOpenFilter(FilterPath, &Stream->Filter);
    if (Error != ERROR_SUCCESS)
        return Error;

    Error = AeKsCreatePin(Stream->Filter, PinId, Flow, Format, &Stream->Pin);
    if (Error != ERROR_SUCCESS)
        goto Fail;

    if (AeKsGetRtBuffer(Stream, 2 * PeriodFrames * Stream->FrameBytes) == ERROR_SUCCESS)
    {
        Stream->RealTime = TRUE;
        Stream->RtLast = 1;
        Stream->RtFree = (Flow == AE_FLOW_RENDER) ? 2 : 0;
    }
    else
    {
        /* A pin without the RT properties may still have taken some of them */
        if (Stream->RtEvent)
            CloseHandle(Stream->RtEvent);
        Stream->RtEvent = NULL;
        Stream->RtRegistered = FALSE;

        Stream->PacketBytes = PeriodFrames * Stream->FrameBytes;
        Stream->Packets = (BYTE *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Stream->PacketBytes * AE_KS_PACKETS);
        if (!Stream->Packets)
        {
            Error = ERROR_NOT_ENOUGH_MEMORY;
            goto Fail;
        }
        for (Index = 0; Index < AE_KS_PACKETS; Index++)
        {
            Stream->Overlapped[Index].hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
            if (!Stream->Overlapped[Index].hEvent)
            {
                Error = GetLastError();
                goto Fail;
            }
        }
    }

    Error = AeKsSetState(Stream->Pin, KSSTATE_ACQUIRE);
    if (Error == ERROR_SUCCESS)
        Error = AeKsSetState(Stream->Pin, KSSTATE_PAUSE);
    if (Error != ERROR_SUCCESS)
        goto Fail;
    Stream->State = KSSTATE_PAUSE;

    /* Capture records from the start; render fills its buffers first */
    if (Flow == AE_FLOW_CAPTURE)
    {
        for (Index = 0; Index < AE_KS_PACKETS && !Stream->RealTime; Index++)
        {
            Error = AeKsSubmit(Stream, Index);
            if (Error != ERROR_SUCCESS)
                goto Fail;
        }
        Error = AeKsSetState(Stream->Pin, KSSTATE_RUN);
        if (Error != ERROR_SUCCESS)
            goto Fail;
        Stream->State = KSSTATE_RUN;
    }
    else
    {
        Stream->PacketFree = AE_KS_PACKETS;
    }
    return ERROR_SUCCESS;

Fail:
    AeKsStreamClose(Stream);
    return Error;
}

/* Hands packet Index to the pin, with Bytes of audio for render */
DWORD
AeKsSubmit(
    _Inout_ PAE_KS_STREAM Stream,
    _In_ ULONG Index)
{
    PKSSTREAM_HEADER Header = &Stream->Headers[Index];
    DWORD Error;

    ZeroMemory(Header, sizeof(*Header));
    Header->Size = sizeof(*Header);
    Header->PresentationTime.Numerator = 1;
    Header->PresentationTime.Denominator = 1;
    Header->Data = Stream->Packets + Index * Stream->PacketBytes;
    Header->FrameExtent = Stream->PacketBytes;
    Header->DataUsed = (Stream->Flow == AE_FLOW_RENDER) ? Stream->PacketBytes : 0;

    ResetEvent(Stream->Overlapped[Index].hEvent);
    if (!DeviceIoControl(Stream->Pin, Stream->Flow == AE_FLOW_RENDER ? IOCTL_KS_WRITE_STREAM : IOCTL_KS_READ_STREAM,
                         NULL, 0, Header, sizeof(*Header), NULL, &Stream->Overlapped[Index]))
    {
        Error = GetLastError();
        if (Error != ERROR_IO_PENDING)
            return Error;
    }
    Stream->Pending[Index] = TRUE;
    return ERROR_SUCCESS;
}

/* The half of an RT buffer the hardware is in, from its position */
static
BOOL
AeKsRtHardwareHalf(
    _In_ PAE_KS_STREAM Stream,
    _Out_ PULONG Half)
{
    KSPROPERTY Property;
    KSAUDIO_POSITION Position;

    Property.Set = AeKsAudioSet;
    Property.Id = KSPROPERTY_AUDIO_POSITION;
    Property.Flags = KSPROPERTY_TYPE_GET;
    if (AeKsIoctl(Stream->Pin, IOCTL_KS_PROPERTY, &Property, sizeof(Property), &Position, sizeof(Position), NULL) != ERROR_SUCCESS)
        return FALSE;

    *Half = (Position.PlayOffset >= Stream->RtHalfBytes) ? 1 : 0;
    return TRUE;
}

/**
 * @brief
 * Waits until the pin has a region for the caller: one to fill for render, one recorded for
 * capture. Render starts the pin once every region is filled.
 *
 * @return
 * ERROR_SUCCESS with the region, WAIT_TIMEOUT, or the error the pin failed with.
 */
DWORD
AeKsStreamNext(
    _Inout_ PAE_KS_STREAM Stream,
    _In_ DWORD Timeout,
    _Outptr_result_bytebuffer_(*Bytes) BYTE **Data,
    _Out_ PULONG Bytes)
{
    ULONG Index, Half;
    DWORD Error, Done;

    *Data = NULL;
    *Bytes = 0;

    if (Stream->Flow == AE_FLOW_RENDER && Stream->State != KSSTATE_RUN && !Stream->RtFree && !Stream->PacketFree)
    {
        Error = AeKsSetState(Stream->Pin, KSSTATE_RUN);
        if (Error != ERROR_SUCCESS)
            return Error;
        Stream->State = KSSTATE_RUN;
    }

    if (Stream->RealTime)
    {
        if (!Stream->RtFree)
        {
            if (WaitForSingleObject(Stream->RtEvent, Timeout) != WAIT_OBJECT_0)
                return WAIT_TIMEOUT;

            /* The half the hardware just left; a late wake for a half already done waits again */
            Half = Stream->RtLast;
            if (AeKsRtHardwareHalf(Stream, &Half))
                Half ^= 1;
            else
                Half = Stream->RtLast ^ 1;
            if (Half == Stream->RtLast)
                return WAIT_TIMEOUT;
            Stream->RtNext = Half;
            Stream->RtFree = 1;
        }
        *Data = Stream->RtBuffer + Stream->RtNext * Stream->RtHalfBytes;
        *Bytes = Stream->RtHalfBytes;
        return ERROR_SUCCESS;
    }

    if (Stream->PacketFree)
    {
        Stream->Current = AE_KS_PACKETS - Stream->PacketFree;
        *Data = Stream->Packets + Stream->Current * Stream->PacketBytes;
        *Bytes = Stream->PacketBytes;
        return ERROR_SUCCESS;
    }

    /* Packets complete in the order they went in */
    Index = Stream->Oldest;
    if (WaitForSingleObject(Stream->Overlapped[Index].hEvent, Timeout) != WAIT_OBJECT_0)
        return WAIT_TIMEOUT;

    Stream->Pending[Index] = FALSE;
    if (!GetOverlappedResult(Stream->Pin, &Stream->Overlapped[Index], &Done, FALSE))
        return GetLastError();

    Stream->Current = Index;
    Stream->Oldest = (Index + 1) % AE_KS_PACKETS;
    *Data = Stream->Packets + Index * Stream->PacketBytes;
    *Bytes = (Stream->Flow == AE_FLOW_RENDER) ? Stream->PacketBytes :
             min(Stream->Headers[Index].DataUsed, Stream->PacketBytes) / Stream->FrameBytes * Stream->FrameBytes;
    return ERROR_SUCCESS;
}

/* Gives the region AeKsStreamNext returned back to the pin */
DWORD
AeKsStreamCommit(
    _Inout_ PAE_KS_STREAM Stream)
{
    if (Stream->RealTime)
    {
        /* The buffer may be write combined */
        MemoryBarrier();
        Stream->RtLast = Stream->RtNext;
        Stream->RtNext ^= 1;
        Stream->RtFree--;
        return ERROR_SUCCESS;
    }

    if (Stream->PacketFree)
        Stream->PacketFree--;
    return AeKsSubmit(Stream, Stream->Current);
}

/**
 * @brief
 * Stops the pin, waits for its packets to come back and closes it and its filter.
 */
VOID
AeKsStreamClose(
    _Inout_ PAE_KS_STREAM Stream)
{
    KSRTAUDIO_NOTIFICATION_EVENT_PROPERTY Event;
    ULONG Index;
    DWORD Done;

    if (Stream->Pin)
    {
        if (Stream->State == KSSTATE_RUN)
            AeKsSetState(Stream->Pin, KSSTATE_PAUSE);
        if (Stream->State >= KSSTATE_PAUSE)
            AeKsSetState(Stream->Pin, KSSTATE_ACQUIRE);
        AeKsSetState(Stream->Pin, KSSTATE_STOP);

        /* Stopping returns queued packets; anything left is cancelled */
        CancelIo(Stream->Pin);
        for (Index = 0; Index < AE_KS_PACKETS; Index++)
        {
            if (Stream->Pending[Index])
                GetOverlappedResult(Stream->Pin, &Stream->Overlapped[Index], &Done, TRUE);
            Stream->Pending[Index] = FALSE;
        }

        if (Stream->RtRegistered)
        {
            ZeroMemory(&Event, sizeof(Event));
            Event.Property.Set = AeKsRtAudioSet;
            Event.Property.Id = KSPROPERTY_RTAUDIO_UNREGISTER_NOTIFICATION_EVENT;
            Event.Property.Flags = KSPROPERTY_TYPE_GET;
            Event.NotificationEvent = Stream->RtEvent;
            AeKsIoctl(Stream->Pin, IOCTL_KS_PROPERTY, &Event, sizeof(Event), NULL, 0, NULL);
        }
        CloseHandle(Stream->Pin);
    }

    if (Stream->RtEvent)
        CloseHandle(Stream->RtEvent);
    AeKsFreePackets(Stream);
    if (Stream->Filter)
        CloseHandle(Stream->Filter);
    ZeroMemory(Stream, sizeof(*Stream));
}
