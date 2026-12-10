/*
 * PROJECT:     ReactOS Audio Engine
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Audio endpoints built from the KS topology of the audio devices, kept in the MMDevices registry
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "engine.h"

#include <math.h>
#include <setupapi.h>

#define AE_MMDEVICES_KEY        L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\MMDevices\\Audio"
#define AE_LEGACY_NAME_VALUE    L"ReactOS.WaveName"
#define AE_VOLUME_VALUE         L"ReactOS.ChannelVolume"

/* Property value names, as "{fmtid},pid" */
#define AE_PROP_DEVICE_DESC         L"{a45c254e-df1c-4efd-8020-67d146a850e0},2"
#define AE_PROP_ENUMERATOR          L"{a45c254e-df1c-4efd-8020-67d146a850e0},24"
#define AE_PROP_DEVICE_INSTANCE     L"{b3f8fa53-0004-438e-9003-51a46e139bfc},2"
#define AE_PROP_INTERFACE_NAME      L"{b3f8fa53-0004-438e-9003-51a46e139bfc},6"
#define AE_PROP_FORM_FACTOR         L"{1da5d803-d492-4edd-8c23-e0c0ffee7f0e},0"
#define AE_PROP_ASSOCIATION         L"{1da5d803-d492-4edd-8c23-e0c0ffee7f0e},2"
#define AE_PROP_PHYSICAL_SPEAKERS   L"{1da5d803-d492-4edd-8c23-e0c0ffee7f0e},3"
#define AE_PROP_ENDPOINT_GUID       L"{1da5d803-d492-4edd-8c23-e0c0ffee7f0e},4"
#define AE_PROP_EVENT_DRIVEN        L"{1da5d803-d492-4edd-8c23-e0c0ffee7f0e},7"
#define AE_PROP_JACK_SUBTYPE        L"{1da5d803-d492-4edd-8c23-e0c0ffee7f0e},8"
#define AE_PROP_STREAM_FILTER       L"{233164c8-1b2c-4c7d-bc68-b671687a2567},1"
#define AE_PROP_TOPOLOGY_PATH       L"{9dad2fed-2266-4b18-a759-47e7816c60bf},0"
#define AE_PROP_DEVICE_FORMAT       L"{f19f064d-082c-4e27-bc73-6882a1bb8e4c},0"
#define AE_PROP_OEM_FORMAT          L"{e4870e26-3cc5-4cd2-ba46-ca0a9a70ed04},3"

/* EndpointFormFactor values */
#define AE_FORM_SPEAKERS            1
#define AE_FORM_LINE_LEVEL          2
#define AE_FORM_HEADPHONES          3
#define AE_FORM_MICROPHONE          4
#define AE_FORM_HEADSET             5
#define AE_FORM_HANDSET             6
#define AE_FORM_DIGITAL_PASSTHROUGH 7
#define AE_FORM_SPDIF               8
#define AE_FORM_DISPLAY_AUDIO       9
#define AE_FORM_UNKNOWN             10

/* Serialized VARTYPEs of REG_BINARY property values */
#define AE_VT_BLOB                  0x41

/* Most connectors an endpoint search follows out of one pin, and nodes it walks */
#define AE_MAX_EXITS                8
#define AE_MAX_WALK                 256

typedef struct _AE_SAVED_VOLUME
{
    ULONG Mute;
    ULONG Channels;
    float ChannelDb[AE_MAX_CHANNELS];
} AE_SAVED_VOLUME;

/* What a connector pin category means to an endpoint */
typedef struct _AE_CONNECTOR_KIND
{
    GUID Category;
    ULONG FormFactor;
    PCWSTR RenderName;
    PCWSTR CaptureName;
} AE_CONNECTOR_KIND;

#define AE_NODETYPE(Data1) { Data1, 0xF70F, 0x11D0, { 0xB9, 0x17, 0x00, 0xA0, 0xC9, 0x22, 0x31, 0x96 } }

static const AE_CONNECTOR_KIND AeConnectorKinds[] =
{
    { AE_NODETYPE(0xDFF21CE1), AE_FORM_SPEAKERS, L"Speakers", L"Speakers" },
    { AE_NODETYPE(0xDFF21CE2), AE_FORM_HEADPHONES, L"Headphones", L"Headphones" },
    { AE_NODETYPE(0xDFF21CE3), AE_FORM_HEADPHONES, L"Headphones", L"Headphones" },
    { AE_NODETYPE(0xDFF21CE4), AE_FORM_SPEAKERS, L"Speakers", L"Speakers" },
    { AE_NODETYPE(0xDFF21CE5), AE_FORM_SPEAKERS, L"Speakers", L"Speakers" },
    { AE_NODETYPE(0xDFF21CE6), AE_FORM_SPEAKERS, L"Speakers", L"Speakers" },
    { AE_NODETYPE(0xDFF21CE7), AE_FORM_SPEAKERS, L"Speakers", L"Speakers" },
    { AE_NODETYPE(0xDFF21BE1), AE_FORM_MICROPHONE, L"Microphone", L"Microphone" },
    { AE_NODETYPE(0xDFF21BE2), AE_FORM_MICROPHONE, L"Microphone", L"Microphone" },
    { AE_NODETYPE(0xDFF21BE3), AE_FORM_MICROPHONE, L"Microphone", L"Microphone" },
    { AE_NODETYPE(0xDFF21BE4), AE_FORM_MICROPHONE, L"Microphone", L"Microphone" },
    { AE_NODETYPE(0xDFF21BE5), AE_FORM_MICROPHONE, L"Microphone Array", L"Microphone Array" },
    { AE_NODETYPE(0xDFF21BE6), AE_FORM_MICROPHONE, L"Microphone Array", L"Microphone Array" },
    { AE_NODETYPE(0xDFF21DE1), AE_FORM_HANDSET, L"Handset", L"Handset" },
    { AE_NODETYPE(0xDFF21DE2), AE_FORM_HEADSET, L"Headset", L"Headset" },
    { AE_NODETYPE(0xDFF21DE3), AE_FORM_SPEAKERS, L"Speakerphone", L"Speakerphone" },
    { AE_NODETYPE(0xDFF21DE4), AE_FORM_SPEAKERS, L"Speakerphone", L"Speakerphone" },
    { AE_NODETYPE(0xDFF21DE5), AE_FORM_SPEAKERS, L"Speakerphone", L"Speakerphone" },
    { AE_NODETYPE(0xDFF21FE1), AE_FORM_UNKNOWN, L"Line Out", L"Line In" },
    { AE_NODETYPE(0xDFF21FE3), AE_FORM_LINE_LEVEL, L"Line Out", L"Line In" },
    { AE_NODETYPE(0xDFF21FE4), AE_FORM_DIGITAL_PASSTHROUGH, L"Digital Output", L"Digital Input" },
    { AE_NODETYPE(0xDFF21FE5), AE_FORM_SPDIF, L"Digital Output", L"Digital Input" },
    { { 0xD1B9CC2A, 0xF519, 0x417F, { 0x91, 0xC9, 0x55, 0xFA, 0x65, 0x48, 0x10, 0x01 } }, AE_FORM_DISPLAY_AUDIO,
      L"Digital Output", L"Digital Input" },
    { { 0xE47E4031, 0x3EA6, 0x418D, { 0x8F, 0x9B, 0xB7, 0x38, 0x43, 0xCC, 0xBA, 0x97 } }, AE_FORM_DISPLAY_AUDIO,
      L"Digital Output", L"Digital Input" },
};

/* Pins that carry what the device plays back to the host, not an endpoint of their own */
static const GUID AeLoopbackPinCategory = { 0x8F42C0B2, 0x91CE, 0x4BCF, { 0x9C, 0xCD, 0x0E, 0x59, 0x90, 0x37, 0xAB, 0x35 } };

static const GUID AeAudioCategory = { STATIC_KSCATEGORY_AUDIO };
static const GUID AeTopologySet = { STATIC_KSPROPSETID_Topology };
static const GUID AeJackSet = { STATIC_KSPROPSETID_Jack };
static const GUID AePinSet = { STATIC_KSPROPSETID_Pin };
static const GUID AePinCapsChangeSet = { STATIC_KSEVENTSETID_PinCapsChange };

/* One audio device interface while the endpoints are built */
typedef struct _AE_FILTER
{
    WCHAR Path[AE_PATH_LENGTH];
    WCHAR Instance[AE_PATH_LENGTH];
    WCHAR DeviceName[AE_NAME_LENGTH];
    WCHAR Enumerator[64];
} AE_FILTER, *PAE_FILTER;

/* The pin an endpoint ends at, on the topology filter or on the wave filter itself */
typedef struct _AE_CONNECTOR
{
    WCHAR FilterPath[AE_PATH_LENGTH];
    HANDLE Filter;
    ULONG Pin;
    ULONG EntryPin;
    BOOL Physical;
} AE_CONNECTOR, *PAE_CONNECTOR;

AE_ENDPOINT AeEndpoints[AE_MAX_ENDPOINTS];
ULONG AeEndpointCount;

static const PCWSTR AeFlowKeys[2] = { L"Render", L"Capture" };

/*
 * The scalar a volume slider shows maps onto the dB range through a taper, a power curve of
 * the linear amplitude below unity and its mirror image above it.
 */
static
double
AeTaperFromAmplitude(
    _In_ double Amplitude)
{
    return (Amplitude <= 1.0) ? pow(Amplitude, 1.0 / AE_VOLUME_TAPER) : 2.0 - pow(Amplitude, -1.0 / AE_VOLUME_TAPER);
}

static
double
AeAmplitudeFromTaper(
    _In_ double Taper)
{
    return (Taper <= 1.0) ? pow(Taper, (double)AE_VOLUME_TAPER) : pow(2.0 - Taper, -(double)AE_VOLUME_TAPER);
}

float
AeScalarToDb(
    _In_ float Scalar)
{
    double Low = AeTaperFromAmplitude(pow(10.0, AE_VOLUME_MIN_DB / 20.0));
    double High = AeTaperFromAmplitude(pow(10.0, AE_VOLUME_MAX_DB / 20.0));
    double Amplitude = AeAmplitudeFromTaper(Low + Scalar * (High - Low));

    if (Amplitude < pow(10.0, -9.6))
        return AE_VOLUME_MIN_DB;
    return (float)min(max(20.0 * log10(Amplitude), (double)AE_VOLUME_MIN_DB), (double)AE_VOLUME_MAX_DB);
}

float
AeDbToScalar(
    _In_ float Db)
{
    double Low = AeTaperFromAmplitude(pow(10.0, AE_VOLUME_MIN_DB / 20.0));
    double High = AeTaperFromAmplitude(pow(10.0, AE_VOLUME_MAX_DB / 20.0));
    double Scalar;

    if (High == Low)
        return 1.0f;
    Scalar = (AeTaperFromAmplitude(pow(10.0, Db / 20.0)) - Low) / (High - Low);
    return (float)min(max(Scalar, 0.0), 1.0);
}

/*
 * There is no master level of its own: the master is the loudest channel, the first of them
 * on a tie. Refreshes it and the gain the mixer applies after a channel changed.
 */
VOID
AeUpdateEndpointGain(
    _In_ ULONG Endpoint)
{
    PAE_ENDPOINT_STATE State = &AeState->Endpoints[Endpoint];
    PAE_ENDPOINT Device = &AeEndpoints[Endpoint];
    ULONG Channel, Channels = max(min(State->Channels, (ULONG)AE_MAX_CHANNELS), 1UL);
    float Master = State->ChannelLevelDb[0];

    for (Channel = 0; Channel < AE_MAX_CHANNELS; Channel++)
    {
        State->ChannelScalar[Channel] = AeDbToScalar(State->ChannelLevelDb[Channel]);
        Device->ChannelGain[Channel] = State->Mute ? 0.0f : powf(10.0f, State->ChannelLevelDb[Channel] / 20.0f);
        if (Channel < Channels && State->ChannelLevelDb[Channel] > Master)
            Master = State->ChannelLevelDb[Channel];
    }
    State->MasterLevelDb = Master;
    State->MasterScalar = AeDbToScalar(Master);
}

static
VOID
AeFormatEndpointId(
    _In_ ULONG Flow,
    _In_ const GUID *Guid,
    _Out_writes_(AE_ID_LENGTH) PWSTR Id)
{
    StringCchPrintfW(Id, AE_ID_LENGTH,
                     L"{0.0.%lu.00000000}.{%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}",
                     Flow, Guid->Data1, Guid->Data2, Guid->Data3,
                     Guid->Data4[0], Guid->Data4[1], Guid->Data4[2], Guid->Data4[3],
                     Guid->Data4[4], Guid->Data4[5], Guid->Data4[6], Guid->Data4[7]);
}

static
VOID
AeGuidKeyName(
    _In_ const GUID *Guid,
    _Out_writes_(40) PWSTR Name)
{
    StringCchPrintfW(Name, 40, L"{%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}",
                     Guid->Data1, Guid->Data2, Guid->Data3,
                     Guid->Data4[0], Guid->Data4[1], Guid->Data4[2], Guid->Data4[3],
                     Guid->Data4[4], Guid->Data4[5], Guid->Data4[6], Guid->Data4[7]);
}

static
HKEY
AeOpenEndpointKey(
    _In_ ULONG Flow,
    _In_ const GUID *Guid,
    _In_ BOOL Create)
{
    WCHAR Path[160];
    WCHAR Name[40];
    HKEY Key = NULL;

    AeGuidKeyName(Guid, Name);
    StringCchPrintfW(Path, ARRAYSIZE(Path), L"%s\\%s\\%s", AE_MMDEVICES_KEY, AeFlowKeys[Flow], Name);
    if (Create)
        RegCreateKeyExW(HKEY_LOCAL_MACHINE, Path, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &Key, NULL);
    else
        RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_ALL_ACCESS, &Key);
    return Key;
}

static
VOID
AeWriteString(
    _In_ HKEY Key,
    _In_ PCWSTR Name,
    _In_ PCWSTR Value)
{
    RegSetValueExW(Key, Name, 0, REG_SZ, (const BYTE *)Value, (DWORD)((wcslen(Value) + 1) * sizeof(WCHAR)));
}

static
VOID
AeWriteDword(
    _In_ HKEY Key,
    _In_ PCWSTR Name,
    _In_ DWORD Value)
{
    RegSetValueExW(Key, Name, 0, REG_DWORD, (const BYTE *)&Value, sizeof(Value));
}

/* A blob is stored behind its VARTYPE and a version word, as the property store reads it back */
static
VOID
AeWriteBlob(
    _In_ HKEY Key,
    _In_ PCWSTR Name,
    _In_reads_bytes_(Size) const VOID *Data,
    _In_ ULONG Size)
{
    BYTE Buffer[8 + AE_FORMAT_BYTES];

    if (Size > AE_FORMAT_BYTES)
        return;
    ((DWORD *)Buffer)[0] = AE_VT_BLOB;
    ((DWORD *)Buffer)[1] = 1;
    CopyMemory(Buffer + 8, Data, Size);
    RegSetValueExW(Key, Name, 0, REG_BINARY, Buffer, 8 + Size);
}

/* The connector kind of a pin category, or NULL for one with no meaning of its own */
static
const AE_CONNECTOR_KIND *
AeFindConnectorKind(
    _In_ const GUID *Category)
{
    ULONG Index;

    for (Index = 0; Index < ARRAYSIZE(AeConnectorKinds); Index++)
    {
        if (IsEqualGUID(AeConnectorKinds[Index].Category, *Category))
            return &AeConnectorKinds[Index];
    }
    return NULL;
}

/* Kernel symbolic links name the device the way user mode does, after the first four characters */
static
VOID
AeUserPathFromLink(
    _In_ PCWSTR Link,
    _Out_writes_(AE_PATH_LENGTH) PWSTR Path)
{
    if (!_wcsnicmp(Link, L"\\??\\", 4))
        StringCchPrintfW(Path, AE_PATH_LENGTH, L"\\\\?\\%s", Link + 4);
    else
        StringCchCopyW(Path, AE_PATH_LENGTH, Link);
}

static
ULONG
AePinCommunication(
    _In_ HANDLE Filter,
    _In_ ULONG Pin)
{
    KSPIN_COMMUNICATION Communication = KSPIN_COMMUNICATION_NONE;

    AeKsPinProperty(Filter, Pin, KSPROPERTY_PIN_COMMUNICATION, &Communication, sizeof(Communication), NULL);
    return Communication;
}

static
BOOL
AePinIsBridge(
    _In_ HANDLE Filter,
    _In_ ULONG Pin)
{
    ULONG Communication = AePinCommunication(Filter, Pin);

    return Communication == KSPIN_COMMUNICATION_NONE || Communication == KSPIN_COMMUNICATION_BRIDGE;
}

/**
 * @brief
 * Follows a filter's internal connections from one of its pins, downstream for render and
 * upstream for capture, and collects the filter pins the data reaches.
 */
static
ULONG
AeWalkTopology(
    _In_ const KSMULTIPLE_ITEM *Connections,
    _In_ ULONG StartPin,
    _In_ BOOL Downstream,
    _Out_writes_(AE_MAX_EXITS) PULONG Exits)
{
    const KSTOPOLOGY_CONNECTION *Connection = (const KSTOPOLOGY_CONNECTION *)(Connections + 1);
    ULONG Count = Connections->Count;
    ULONG Queue[AE_MAX_WALK];
    ULONG Queued = 0, Next = 0, ExitCount = 0;
    ULONG Index, Seen, Node, FromNode, FromPin, ToNode, ToPin;
    BOOL Start;

    if (Connections->Size < sizeof(*Connections) + (ULONGLONG)Count * sizeof(*Connection))
        return 0;

    /* The walk starts at the filter pin itself and then goes through each node once */
    for (Start = TRUE; Start || Next < Queued; Start = FALSE)
    {
        Node = Start ? KSFILTER_NODE : Queue[Next++];
        for (Index = 0; Index < Count; Index++)
        {
            FromNode = Downstream ? Connection[Index].FromNode : Connection[Index].ToNode;
            FromPin = Downstream ? Connection[Index].FromNodePin : Connection[Index].ToNodePin;
            ToNode = Downstream ? Connection[Index].ToNode : Connection[Index].FromNode;
            ToPin = Downstream ? Connection[Index].ToNodePin : Connection[Index].FromNodePin;

            if (FromNode != Node || (Start && FromPin != StartPin))
                continue;

            if (ToNode == KSFILTER_NODE)
            {
                for (Seen = 0; Seen < ExitCount && Exits[Seen] != ToPin; Seen++);
                if (Seen == ExitCount && ExitCount < AE_MAX_EXITS && ToPin != StartPin)
                    Exits[ExitCount++] = ToPin;
                continue;
            }

            for (Seen = 0; Seen < Queued && Queue[Seen] != ToNode; Seen++);
            if (Seen == Queued && Queued < AE_MAX_WALK)
                Queue[Queued++] = ToNode;
        }
    }
    return ExitCount;
}

/* The bridge pins a filter's data reaches from a pin */
static
ULONG
AeFindBridgeExits(
    _In_ HANDLE Filter,
    _In_ ULONG StartPin,
    _In_ BOOL Downstream,
    _Out_writes_(AE_MAX_EXITS) PULONG Exits)
{
    PKSMULTIPLE_ITEM Connections;
    ULONG Count, Index, Kept = 0;

    if (AeKsFilterItems(Filter, &AeTopologySet, KSPROPERTY_TOPOLOGY_CONNECTIONS, &Connections) != ERROR_SUCCESS)
        return 0;
    Count = AeWalkTopology(Connections, StartPin, Downstream, Exits);
    HeapFree(GetProcessHeap(), 0, Connections);

    for (Index = 0; Index < Count; Index++)
    {
        if (AePinIsBridge(Filter, Exits[Index]))
            Exits[Kept++] = Exits[Index];
    }
    return Kept;
}

/**
 * @brief
 * Finds the connectors a bridge pin of a wave filter leads to: through its physical
 * connection to the topology filter's own bridge pins, or the pin itself when it has none.
 */
static
ULONG
AeFindConnectors(
    _In_ PAE_FILTER Wave,
    _In_ HANDLE WaveFilter,
    _In_ ULONG BridgePin,
    _In_ BOOL Downstream,
    _Out_writes_(AE_MAX_EXITS) PAE_CONNECTOR Connectors)
{
    union
    {
        KSPIN_PHYSICALCONNECTION Connection;
        BYTE Buffer[sizeof(KSPIN_PHYSICALCONNECTION) + AE_PATH_LENGTH * sizeof(WCHAR)];
    } Physical;
    WCHAR TopologyPath[AE_PATH_LENGTH];
    ULONG Exits[AE_MAX_EXITS];
    ULONG Count, Index;
    HANDLE Topology;

    ZeroMemory(&Physical, sizeof(Physical));
    if (AeKsPinProperty(WaveFilter, BridgePin, KSPROPERTY_PIN_PHYSICALCONNECTION, &Physical, sizeof(Physical) - sizeof(WCHAR),
                        NULL) == ERROR_SUCCESS &&
        Physical.Connection.SymbolicLinkName[0])
    {
        AeUserPathFromLink(Physical.Connection.SymbolicLinkName, TopologyPath);
        if (AeKsOpenFilter(TopologyPath, &Topology) == ERROR_SUCCESS)
        {
            Count = AeFindBridgeExits(Topology, Physical.Connection.Pin, Downstream, Exits);
            for (Index = 0; Index < Count; Index++)
            {
                StringCchCopyW(Connectors[Index].FilterPath, AE_PATH_LENGTH, TopologyPath);
                Connectors[Index].Pin = Exits[Index];
                Connectors[Index].EntryPin = Physical.Connection.Pin;
                Connectors[Index].Physical = TRUE;
            }
            CloseHandle(Topology);
            if (Count)
                return Count;
        }
    }

    StringCchCopyW(Connectors[0].FilterPath, AE_PATH_LENGTH, Wave->Path);
    Connectors[0].Pin = BridgePin;
    Connectors[0].EntryPin = BridgePin;
    Connectors[0].Physical = FALSE;
    return 1;
}

/* The device a filter belongs to: instance, name and enumerator */
static
VOID
AeReadFilterDevice(
    _In_ HDEVINFO DeviceInfo,
    _In_ PSP_DEVINFO_DATA Device,
    _Inout_ PAE_FILTER Filter)
{
    if (!SetupDiGetDeviceInstanceIdW(DeviceInfo, Device, Filter->Instance, ARRAYSIZE(Filter->Instance), NULL))
        Filter->Instance[0] = UNICODE_NULL;
    if (!SetupDiGetDeviceRegistryPropertyW(DeviceInfo, Device, SPDRP_FRIENDLYNAME, NULL, (PBYTE)Filter->DeviceName,
                                           sizeof(Filter->DeviceName), NULL) &&
        !SetupDiGetDeviceRegistryPropertyW(DeviceInfo, Device, SPDRP_DEVICEDESC, NULL, (PBYTE)Filter->DeviceName,
                                           sizeof(Filter->DeviceName), NULL))
    {
        StringCchCopyW(Filter->DeviceName, ARRAYSIZE(Filter->DeviceName), L"Audio Device");
    }
    if (!SetupDiGetDeviceRegistryPropertyW(DeviceInfo, Device, SPDRP_ENUMERATOR_NAME, NULL, (PBYTE)Filter->Enumerator,
                                           sizeof(Filter->Enumerator), NULL))
    {
        Filter->Enumerator[0] = UNICODE_NULL;
    }
}

/* Appends "<path>/<kind>/<pin>" to a topology path the way the endpoint keys spell it */
static
VOID
AeAppendTopologyStep(
    _Inout_updates_(AE_TOPOLOGY_LENGTH) PWSTR TopologyPath,
    _In_ PCWSTR FilterPath,
    _In_ PCWSTR Kind,
    _In_ ULONG Pin)
{
    WCHAR Step[AE_PATH_LENGTH + 40];

    StringCchPrintfW(Step, ARRAYSIZE(Step), L"%s{2}.%s/%s/%lu", TopologyPath[0] ? L" " : L"", FilterPath, Kind, Pin);
    CharLowerBuffW(Step, (DWORD)wcslen(Step));
    StringCchCatW(TopologyPath, AE_TOPOLOGY_LENGTH, Step);
}

/**
 * @brief
 * Whether a connector has a jack, and whether anything is plugged into it. The first jack of
 * the connector decides; connectors whose driver does not describe its jacks count as connected.
 */
static
BOOL
AeReadJack(
    _In_ HANDLE Filter,
    _In_ ULONG Pin,
    _Out_ PBOOL Connected,
    _Out_ PBOOL Internal)
{
    KSP_PIN Property;
    PKSMULTIPLE_ITEM Items = NULL;
    PKSJACK_DESCRIPTION Jack;
    BYTE Buffer[sizeof(KSMULTIPLE_ITEM) + 8 * sizeof(KSJACK_DESCRIPTION)];
    ULONG Returned = 0;

    *Connected = TRUE;
    *Internal = FALSE;

    ZeroMemory(&Property, sizeof(Property));
    Property.Property.Set = AeJackSet;
    Property.Property.Id = KSPROPERTY_JACK_DESCRIPTION;
    Property.Property.Flags = KSPROPERTY_TYPE_GET;
    Property.PinId = Pin;
    ZeroMemory(Buffer, sizeof(Buffer));
    if (AeKsIoctl(Filter, IOCTL_KS_PROPERTY, &Property, sizeof(Property), Buffer, sizeof(Buffer), &Returned) != ERROR_SUCCESS ||
        Returned < sizeof(KSMULTIPLE_ITEM))
    {
        return FALSE;
    }

    Items = (PKSMULTIPLE_ITEM)Buffer;
    Jack = (PKSJACK_DESCRIPTION)(Items + 1);
    if (!Items->Count || Returned < sizeof(KSMULTIPLE_ITEM) + Items->Count * sizeof(KSJACK_DESCRIPTION))
        return FALSE;

    *Connected = Jack[0].IsConnected != FALSE;
    *Internal = Jack[0].GenLocation == eGenLocInternal || Jack[0].PortConnection == ePortConnIntegratedDevice;
    return TRUE;
}

/* Logs every jack the driver describes for a connector it calls unplugged */
static
VOID
AeLogJacks(
    _In_ HANDLE Filter,
    _In_ ULONG Pin,
    _In_ PCWSTR Name)
{
    KSP_PIN Property;
    PKSMULTIPLE_ITEM Items;
    PKSJACK_DESCRIPTION Jack;
    BYTE Buffer[sizeof(KSMULTIPLE_ITEM) + 8 * sizeof(KSJACK_DESCRIPTION)];
    ULONG Returned = 0, Index;

    ZeroMemory(&Property, sizeof(Property));
    Property.Property.Set = AeJackSet;
    Property.Property.Id = KSPROPERTY_JACK_DESCRIPTION;
    Property.Property.Flags = KSPROPERTY_TYPE_GET;
    Property.PinId = Pin;
    ZeroMemory(Buffer, sizeof(Buffer));
    if (AeKsIoctl(Filter, IOCTL_KS_PROPERTY, &Property, sizeof(Property), Buffer, sizeof(Buffer), &Returned) != ERROR_SUCCESS ||
        Returned < sizeof(KSMULTIPLE_ITEM))
    {
        return;
    }

    Items = (PKSMULTIPLE_ITEM)Buffer;
    Jack = (PKSJACK_DESCRIPTION)(Items + 1);
    for (Index = 0; Index < Items->Count && Returned >= sizeof(KSMULTIPLE_ITEM) + (Index + 1) * sizeof(KSJACK_DESCRIPTION); Index++)
    {
        DPRINT1("'%S' pin %lu jack %lu of %lu: color %06lx, location %u/%u, connection %u, %s\n", Name, Pin, Index,
                Items->Count, Jack[Index].Color, Jack[Index].GeoLocation, Jack[Index].GenLocation,
                Jack[Index].PortConnection, Jack[Index].IsConnected ? "connected" : "unplugged");
    }
}

/* A pin's name from KS, which looks up its name or category in the media categories */
static
BOOL
AeReadPinName(
    _In_ HANDLE Filter,
    _In_ ULONG Pin,
    _Out_writes_(AE_NAME_LENGTH) PWSTR Name)
{
    WCHAR Buffer[AE_NAME_LENGTH];
    ULONG Returned = 0;

    ZeroMemory(Buffer, sizeof(Buffer));
    if (AeKsPinProperty(Filter, Pin, KSPROPERTY_PIN_NAME, Buffer, sizeof(Buffer) - sizeof(WCHAR), &Returned) != ERROR_SUCCESS ||
        !Buffer[0])
    {
        return FALSE;
    }
    StringCchCopyW(Name, AE_NAME_LENGTH, Buffer);
    return TRUE;
}

/*
 * The format the device runs in: the one saved for the endpoint if the pin still takes it, the
 * one its driver proposes, or else the best of 48 kHz before 44.1 kHz, stereo before mono and the
 * smallest sample that works, as some USB devices offer only 24 or 32 bit.
 */
static
VOID
AeChooseDeviceFormat(
    _In_ HANDLE Filter,
    _In_ ULONG Pin,
    _In_ const KSMULTIPLE_ITEM *Ranges,
    _In_opt_ HKEY Properties,
    _Out_ WAVEFORMATEXTENSIBLE *Format,
    _Out_ PCSTR *Source)
{
    static const DWORD Rates[] = { 48000, 44100 };
    static const WORD Channels[] = { 2, 1 };
    static const WORD Bits[] = { 16, 24, 32 };
    struct
    {
        KSDATAFORMAT DataFormat;
        WAVEFORMATEXTENSIBLE Wave;
    } Proposed;
    BYTE Saved[8 + sizeof(WAVEFORMATEXTENSIBLE)];
    DWORD Size = sizeof(Saved);
    AE_FORMAT Decoded;
    ULONG RateIndex, ChannelIndex, BitsIndex, Returned = 0;

    if (Properties &&
        RegQueryValueExW(Properties, AE_PROP_DEVICE_FORMAT, NULL, NULL, Saved, &Size) == ERROR_SUCCESS &&
        Size == sizeof(Saved) && ((DWORD *)Saved)[0] == AE_VT_BLOB)
    {
        CopyMemory(Format, Saved + 8, sizeof(*Format));
        if (Format->Format.wFormatTag == WAVE_FORMAT_EXTENSIBLE && AeDecodeFormat(&Format->Format, &Decoded) &&
            AeKsRangesTake(Ranges, Format))
        {
            *Source = "saved";
            return;
        }
    }

    ZeroMemory(&Proposed, sizeof(Proposed));
    if (AeKsPinProperty(Filter, Pin, KSPROPERTY_PIN_PROPOSEDATAFORMAT, &Proposed, sizeof(Proposed), &Returned) == ERROR_SUCCESS &&
        Returned >= sizeof(KSDATAFORMAT_WAVEFORMATEX) && AeDecodeFormat(&Proposed.Wave.Format, &Decoded) &&
        Decoded.Channels <= AE_MAX_CHANNELS)
    {
        ZeroMemory(Format, sizeof(*Format));
        Format->Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
        Format->Format.nChannels = (WORD)Decoded.Channels;
        Format->Format.nSamplesPerSec = Decoded.SamplesPerSec;
        Format->Format.wBitsPerSample = (WORD)Decoded.ContainerBits;
        Format->Format.nBlockAlign = (WORD)Decoded.BlockAlign;
        Format->Format.nAvgBytesPerSec = Decoded.SamplesPerSec * Decoded.BlockAlign;
        Format->Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
        Format->Samples.wValidBitsPerSample = (WORD)Decoded.ValidBits;
        Format->dwChannelMask = Decoded.ChannelMask;
        Format->SubFormat = (Decoded.SampleType == AeSampleFloat) ? KSDATAFORMAT_SUBTYPE_IEEE_FLOAT : KSDATAFORMAT_SUBTYPE_PCM;

        /* A proposal outside the pin's own ranges is not trusted */
        if (AeKsRangesTake(Ranges, Format))
        {
            *Source = "proposed by the driver";
            return;
        }
        DPRINT1("Pin %lu proposed %lu Hz %u ch %u bit, outside its data ranges\n", Pin, Format->Format.nSamplesPerSec,
                Format->Format.nChannels, Format->Format.wBitsPerSample);
    }

    for (ChannelIndex = 0; ChannelIndex < ARRAYSIZE(Channels); ChannelIndex++)
    {
        for (RateIndex = 0; RateIndex < ARRAYSIZE(Rates); RateIndex++)
        {
            for (BitsIndex = 0; BitsIndex < ARRAYSIZE(Bits); BitsIndex++)
            {
                ZeroMemory(Format, sizeof(*Format));
                Format->Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
                Format->Format.nChannels = Channels[ChannelIndex];
                Format->Format.nSamplesPerSec = Rates[RateIndex];
                Format->Format.wBitsPerSample = Bits[BitsIndex];
                Format->Format.nBlockAlign = Format->Format.nChannels * Format->Format.wBitsPerSample / 8;
                Format->Format.nAvgBytesPerSec = Format->Format.nSamplesPerSec * Format->Format.nBlockAlign;
                Format->Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
                Format->Samples.wValidBitsPerSample = Bits[BitsIndex];
                Format->dwChannelMask = AeDefaultChannelMask(Channels[ChannelIndex]);
                Format->SubFormat = KSDATAFORMAT_SUBTYPE_PCM;
                if (AeKsRangesTake(Ranges, Format))
                {
                    *Source = "from the data ranges";
                    return;
                }
            }
        }
    }

    /* Nothing matched; the device thread plays silence if the pin refuses this too */
    DPRINT1("Pin %lu has no data range the engine can use; trying 48000 Hz 2 ch 16 bit\n", Pin);
    *Source = "fallback";
    ZeroMemory(Format, sizeof(*Format));
    Format->Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    Format->Format.nChannels = 2;
    Format->Format.nSamplesPerSec = 48000;
    Format->Format.wBitsPerSample = 16;
    Format->Format.nBlockAlign = 4;
    Format->Format.nAvgBytesPerSec = 48000 * 4;
    Format->Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
    Format->Samples.wValidBitsPerSample = 16;
    Format->dwChannelMask = AeDefaultChannelMask(2);
    Format->SubFormat = KSDATAFORMAT_SUBTYPE_PCM;
}

/* The endpoint known by a topology path, from the registry, so its id stays the same across boots */
static
BOOL
AeFindSavedGuid(
    _In_ ULONG Flow,
    _In_ PCWSTR TopologyPath,
    _Out_ GUID *Guid)
{
    WCHAR Path[128];
    WCHAR SubKey[40];
    PWSTR Saved;
    DWORD Index, Size;
    HKEY FlowKey, Properties;
    BOOL Found = FALSE;

    Saved = (PWSTR)HeapAlloc(GetProcessHeap(), 0, AE_TOPOLOGY_LENGTH * sizeof(WCHAR));
    if (!Saved)
        return FALSE;

    StringCchPrintfW(Path, ARRAYSIZE(Path), L"%s\\%s", AE_MMDEVICES_KEY, AeFlowKeys[Flow]);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_READ, &FlowKey) != ERROR_SUCCESS)
    {
        HeapFree(GetProcessHeap(), 0, Saved);
        return FALSE;
    }

    for (Index = 0; !Found; Index++)
    {
        Size = ARRAYSIZE(SubKey);
        if (RegEnumKeyExW(FlowKey, Index, SubKey, &Size, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;
        if (RegOpenKeyExW(FlowKey, SubKey, 0, KEY_READ, &Properties) != ERROR_SUCCESS)
            continue;

        Size = (AE_TOPOLOGY_LENGTH - 1) * sizeof(WCHAR);
        ZeroMemory(Saved, AE_TOPOLOGY_LENGTH * sizeof(WCHAR));
        if (RegGetValueW(Properties, L"Properties", AE_PROP_TOPOLOGY_PATH, RRF_RT_REG_SZ, NULL, Saved, &Size) == ERROR_SUCCESS &&
            !_wcsicmp(Saved, TopologyPath))
        {
            Found = SUCCEEDED(CLSIDFromString(SubKey, Guid));
        }
        RegCloseKey(Properties);
    }

    RegCloseKey(FlowKey);
    HeapFree(GetProcessHeap(), 0, Saved);
    return Found;
}

static
VOID
AeLoadEndpointVolume(
    _In_ ULONG Endpoint)
{
    PAE_ENDPOINT Device = &AeEndpoints[Endpoint];
    PAE_ENDPOINT_STATE State = &AeState->Endpoints[Endpoint];
    AE_SAVED_VOLUME Saved;
    DWORD Size = sizeof(Saved);
    ULONG Channel;
    HKEY Key;

    State->Mute = FALSE;
    for (Channel = 0; Channel < AE_MAX_CHANNELS; Channel++)
        State->ChannelLevelDb[Channel] = AE_VOLUME_MAX_DB;

    Key = AeOpenEndpointKey(Device->Flow, &Device->Guid, FALSE);
    if (Key)
    {
        if (RegQueryValueExW(Key, AE_VOLUME_VALUE, NULL, NULL, (BYTE *)&Saved, &Size) == ERROR_SUCCESS &&
            Size == sizeof(Saved))
        {
            State->Mute = Saved.Mute != 0;
            for (Channel = 0; Channel < AE_MAX_CHANNELS && Channel < Saved.Channels; Channel++)
                State->ChannelLevelDb[Channel] = min(max(Saved.ChannelDb[Channel], AE_VOLUME_MIN_DB), AE_VOLUME_MAX_DB);
        }
        RegCloseKey(Key);
    }

    AeUpdateEndpointGain(Endpoint);
}

VOID
AeSaveEndpointVolume(
    _In_ ULONG Endpoint)
{
    PAE_ENDPOINT Device = &AeEndpoints[Endpoint];
    PAE_ENDPOINT_STATE State = &AeState->Endpoints[Endpoint];
    AE_SAVED_VOLUME Saved;
    ULONG Channel;
    HKEY Key;

    Saved.Mute = State->Mute;
    Saved.Channels = AE_MAX_CHANNELS;
    for (Channel = 0; Channel < AE_MAX_CHANNELS; Channel++)
        Saved.ChannelDb[Channel] = State->ChannelLevelDb[Channel];

    Key = AeOpenEndpointKey(Device->Flow, &Device->Guid, FALSE);
    if (!Key)
        return;
    RegSetValueExW(Key, AE_VOLUME_VALUE, 0, REG_BINARY, (const BYTE *)&Saved, sizeof(Saved));
    RegCloseKey(Key);
}

/* Everything the endpoint learned from its device, in the property store MMDevAPI reads */
static
VOID
AeWriteEndpointProperties(
    _In_ PAE_ENDPOINT Device,
    _In_ PAE_FILTER Wave,
    _In_ ULONG FormFactor,
    _In_ const GUID *JackType)
{
    WCHAR Value[AE_PATH_LENGTH + 8];
    HKEY Key, Properties;

    Key = AeOpenEndpointKey(Device->Flow, &Device->Guid, TRUE);
    if (!Key)
        return;

    AeWriteDword(Key, L"DeviceState", Device->DeviceState);

    if (RegCreateKeyExW(Key, L"Properties", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &Properties, NULL) == ERROR_SUCCESS)
    {
        AeWriteString(Properties, AE_PROP_DEVICE_DESC, Device->Description);
        AeWriteString(Properties, AE_PROP_INTERFACE_NAME, Device->DeviceName);
        AeWriteString(Properties, AE_PROP_ENUMERATOR, Wave->Enumerator);
        StringCchPrintfW(Value, ARRAYSIZE(Value), L"{1}.%s", Wave->Instance);
        AeWriteString(Properties, AE_PROP_DEVICE_INSTANCE, Value);
        StringCchPrintfW(Value, ARRAYSIZE(Value), L"{2}.%s", Wave->Path);
        CharLowerBuffW(Value, (DWORD)wcslen(Value));
        AeWriteString(Properties, AE_PROP_STREAM_FILTER, Value);
        AeWriteString(Properties, AE_PROP_TOPOLOGY_PATH, Device->TopologyPath);

        AeWriteDword(Properties, AE_PROP_FORM_FACTOR, FormFactor);
        AeWriteString(Properties, AE_PROP_ASSOCIATION, L"{00000000-0000-0000-0000-000000000000}");
        AeGuidKeyName(&Device->Guid, Value);
        AeWriteString(Properties, AE_PROP_ENDPOINT_GUID, Value);
        AeWriteDword(Properties, AE_PROP_EVENT_DRIVEN, 1);
        AeGuidKeyName(JackType, Value);
        CharUpperBuffW(Value, (DWORD)wcslen(Value));
        AeWriteString(Properties, AE_PROP_JACK_SUBTYPE, Value);
        if (Device->Flow == AE_FLOW_RENDER)
            AeWriteDword(Properties, AE_PROP_PHYSICAL_SPEAKERS, Device->DeviceFormatEx.dwChannelMask);
        AeWriteBlob(Properties, AE_PROP_DEVICE_FORMAT, &Device->DeviceFormatEx, sizeof(Device->DeviceFormatEx));
        AeWriteBlob(Properties, AE_PROP_OEM_FORMAT, &Device->DeviceFormatEx, sizeof(Device->DeviceFormatEx));
        RegCloseKey(Properties);
    }

    RegCloseKey(Key);
}

PAE_ENDPOINT
AeFindEndpoint(
    _In_ PCWSTR Id)
{
    ULONG Index;

    for (Index = 0; Index < AeEndpointCount; Index++)
    {
        if (!_wcsicmp(AeEndpoints[Index].Id, Id))
            return &AeEndpoints[Index];
    }
    return NULL;
}

/**
 * @brief
 * Puts the endpoint of one connector in the slot it had, or the next free one, and publishes it.
 */
static
VOID
AeAddEndpoint(
    _In_ ULONG Flow,
    _In_ PAE_FILTER Wave,
    _In_ HANDLE WaveFilter,
    _In_ ULONG StreamPin,
    _In_ ULONG BridgePin,
    _In_ const KSMULTIPLE_ITEM *Ranges,
    _In_ PAE_CONNECTOR Connector,
    _Inout_updates_(AE_TOPOLOGY_LENGTH) PWSTR TopologyPath)
{
    const AE_CONNECTOR_KIND *Kind;
    PAE_ENDPOINT Device = NULL;
    PAE_ENDPOINT_STATE State;
    PCSTR FormatSource = "kept while busy";
    WCHAR Name[AE_NAME_LENGTH];
    GUID Guid, Category;
    ULONG Index, FormFactor;
    BOOL Connected = TRUE, Internal = FALSE;
    HANDLE Filter;
    HKEY Key, Properties = NULL;

    /* What the connector is, from its category, its name and its jack */
    Filter = WaveFilter;
    if (Connector->Physical && AeKsOpenFilter(Connector->FilterPath, &Filter) != ERROR_SUCCESS)
        Filter = NULL;

    ZeroMemory(&Category, sizeof(Category));
    if (Filter)
        AeKsPinProperty(Filter, Connector->Pin, KSPROPERTY_PIN_CATEGORY, &Category, sizeof(Category), NULL);
    Kind = AeFindConnectorKind(&Category);
    FormFactor = Kind ? Kind->FormFactor : AE_FORM_UNKNOWN;

    if (!Filter || !AeReadPinName(Filter, Connector->Pin, Name))
    {
        if (Kind)
            StringCchCopyW(Name, ARRAYSIZE(Name), Flow == AE_FLOW_RENDER ? Kind->RenderName : Kind->CaptureName);
        else
            StringCchCopyW(Name, ARRAYSIZE(Name), Flow == AE_FLOW_RENDER ? L"Speakers" : L"Microphone");
    }
    if (Filter)
        AeReadJack(Filter, Connector->Pin, &Connected, &Internal);
    if (Filter && !Connected)
        AeLogJacks(Filter, Connector->Pin, Name);
    if (Filter && Filter != WaveFilter)
        CloseHandle(Filter);

    /* The path from the host's pin to the connector is what the endpoint is known by */
    TopologyPath[0] = UNICODE_NULL;
    AeAppendTopologyStep(TopologyPath, Wave->Path, L"Software_IO", StreamPin);
    if (Connector->Physical)
    {
        AeAppendTopologyStep(TopologyPath, Wave->Path, L"Software_Fixed", BridgePin);
        AeAppendTopologyStep(TopologyPath, Connector->FilterPath, L"Software_Fixed", Connector->EntryPin);
    }
    if (Connector->Pin != StreamPin || Connector->Physical)
    {
        AeAppendTopologyStep(TopologyPath, Connector->FilterPath, Internal ? L"Physical_Internal" : L"Physical_External",
                             Connector->Pin);
    }

    /* An endpoint already made this run keeps its slot even if the registry could not hold it */
    for (Index = 0; Index < AeEndpointCount; Index++)
    {
        if (AeEndpoints[Index].Flow == Flow && !_wcsicmp(AeEndpoints[Index].TopologyPath, TopologyPath))
        {
            Device = &AeEndpoints[Index];
            Guid = Device->Guid;
            break;
        }
    }

    if (!Device && !AeFindSavedGuid(Flow, TopologyPath, &Guid) && FAILED(CoCreateGuid(&Guid)))
    {
        DPRINT1("No id for endpoint '%S' of pin %lu\n", Name, StreamPin);
        return;
    }

    for (Index = 0; !Device && Index < AeEndpointCount; Index++)
    {
        if (AeEndpoints[Index].Flow == Flow && IsEqualGUID(AeEndpoints[Index].Guid, Guid))
            Device = &AeEndpoints[Index];
    }
    if (Device)
        Index = Device->Index;

    if (!Device)
    {
        if (AeEndpointCount == AE_MAX_ENDPOINTS)
        {
            DPRINT1("No room for endpoint '%S' of pin %lu, %u endpoints already\n", Name, StreamPin, AE_MAX_ENDPOINTS);
            return;
        }
        Index = AeEndpointCount++;
        Device = &AeEndpoints[Index];
        ZeroMemory(Device, sizeof(*Device));
        Device->Index = Index;
        Device->Flow = Flow;
        Device->Guid = Guid;
        AeFormatEndpointId(Flow, &Guid, Device->Id);
    }

    StringCchCopyW(Device->FilterPath, ARRAYSIZE(Device->FilterPath), Wave->Path);
    Device->StreamPin = StreamPin;
    StringCchCopyW(Device->TopologyPath, ARRAYSIZE(Device->TopologyPath), TopologyPath);
    StringCchCopyW(Device->Description, ARRAYSIZE(Device->Description), Name);
    StringCchCopyW(Device->DeviceName, ARRAYSIZE(Device->DeviceName), Wave->DeviceName);
    StringCchCopyW(Device->ConnectorPath, ARRAYSIZE(Device->ConnectorPath), Connector->FilterPath);
    Device->ConnectorPin = Connector->Pin;
    Device->DeviceState = Connected ? DEVICE_STATE_ACTIVE : DEVICE_STATE_UNPLUGGED;
    Device->Present = Connected;

    /* A device thread and its streams were sized for the format it has, so a busy one keeps it */
    if (!Device->Thread && !Device->StreamCount)
    {
        Key = AeOpenEndpointKey(Flow, &Guid, FALSE);
        if (Key && RegOpenKeyExW(Key, L"Properties", 0, KEY_READ, &Properties) != ERROR_SUCCESS)
            Properties = NULL;
        AeChooseDeviceFormat(WaveFilter, StreamPin, Ranges, Properties, &Device->DeviceFormatEx, &FormatSource);
        if (Properties)
            RegCloseKey(Properties);
        if (Key)
            RegCloseKey(Key);

        AeDecodeFormat(&Device->DeviceFormatEx.Format, &Device->DeviceFormat);
        Device->MixFormat = Device->DeviceFormat;
        Device->MixFormat.SampleType = AeSampleFloat;
        Device->MixFormat.ContainerBits = Device->MixFormat.ValidBits = 32;
        Device->MixFormat.BlockAlign = Device->MixFormat.Channels * 4;
        Device->PeriodFrames = (ULONG)((ULONGLONG)Device->DeviceFormat.SamplesPerSec * AE_PERIOD_100NS / 10000000);
    }

    State = &AeState->Endpoints[Index];
    StringCchCopyW(State->Id, ARRAYSIZE(State->Id), Device->Id);
    StringCchPrintfW(State->FriendlyName, ARRAYSIZE(State->FriendlyName), L"%s (%s)", Device->Description, Device->DeviceName);
    State->Flow = Flow;
    State->DeviceState = Device->DeviceState;
    State->Channels = Device->MixFormat.Channels;
    State->ChannelMask = Device->MixFormat.ChannelMask;
    AeMakeFloatFormat(Device->MixFormat.SamplesPerSec, Device->MixFormat.Channels, Device->MixFormat.ChannelMask,
                      (WAVEFORMATEXTENSIBLE *)State->MixFormat);

    AeWriteEndpointProperties(Device, Wave, FormFactor, &Category);
    AeLoadEndpointVolume(Index);

    DPRINT1("Endpoint %lu '%S' (%S): %s, stream pin %lu, connector pin %lu%s, jack %s%s, %lu Hz %lu ch %lu bit (%s)\n",
            Index, Name, Wave->DeviceName, Flow == AE_FLOW_RENDER ? "render" : "capture", StreamPin, Connector->Pin,
            Connector->Physical ? " of the topology filter" : "", Connected ? "connected" : "unplugged",
            Internal ? ", internal" : "", Device->DeviceFormat.SamplesPerSec, Device->DeviceFormat.Channels,
            Device->DeviceFormat.ValidBits, FormatSource);
}

/**
 * @brief
 * Makes the endpoints of one wave filter: each pin the host streams through, followed to every
 * connector its data reaches. A pin whose filter describes no path out is its own connector.
 */
static
VOID
AeAddFilter(
    _In_ PAE_FILTER Wave)
{
    AE_CONNECTOR Connectors[AE_MAX_EXITS];
    ULONG Bridges[AE_MAX_EXITS];
    PKSMULTIPLE_ITEM Ranges;
    PWSTR TopologyPath;
    KSPIN_DATAFLOW DataFlow;
    ULONG Communication, PinCount = 0, Pin, Flow, BridgeCount, Bridge, Count, Index;
    GUID Category;
    HANDLE Filter;

    if (AeKsOpenFilter(Wave->Path, &Filter) != ERROR_SUCCESS)
    {
        DPRINT1("Opening audio filter %S failed, error %lu\n", Wave->Path, GetLastError());
        return;
    }
    TopologyPath = (PWSTR)HeapAlloc(GetProcessHeap(), 0, AE_TOPOLOGY_LENGTH * sizeof(WCHAR));
    if (!TopologyPath ||
        AeKsPinProperty(Filter, 0, KSPROPERTY_PIN_CTYPES, &PinCount, sizeof(PinCount), NULL) != ERROR_SUCCESS)
    {
        PinCount = 0;
    }

    for (Pin = 0; Pin < PinCount; Pin++)
    {
        Communication = AePinCommunication(Filter, Pin);
        if (Communication != KSPIN_COMMUNICATION_SINK && Communication != KSPIN_COMMUNICATION_BOTH)
            continue;
        if (AeKsPinProperty(Filter, Pin, KSPROPERTY_PIN_DATAFLOW, &DataFlow, sizeof(DataFlow), NULL) != ERROR_SUCCESS)
            continue;
        Flow = (DataFlow == KSPIN_DATAFLOW_IN) ? AE_FLOW_RENDER : AE_FLOW_CAPTURE;

        ZeroMemory(&Category, sizeof(Category));
        AeKsPinProperty(Filter, Pin, KSPROPERTY_PIN_CATEGORY, &Category, sizeof(Category), NULL);
        if (IsEqualGUID(Category, AeLoopbackPinCategory))
            continue;

        if (AeKsPinItems(Filter, Pin, KSPROPERTY_PIN_DATARANGES, &Ranges) != ERROR_SUCCESS)
            continue;
        if (!AeKsRangesHaveWave(Ranges))
        {
            HeapFree(GetProcessHeap(), 0, Ranges);
            continue;
        }

        BridgeCount = AeFindBridgeExits(Filter, Pin, Flow == AE_FLOW_RENDER, Bridges);
        if (!BridgeCount)
        {
            StringCchCopyW(Connectors[0].FilterPath, AE_PATH_LENGTH, Wave->Path);
            Connectors[0].Pin = Pin;
            Connectors[0].EntryPin = Pin;
            Connectors[0].Physical = FALSE;
            AeAddEndpoint(Flow, Wave, Filter, Pin, Pin, Ranges, &Connectors[0], TopologyPath);
        }

        for (Bridge = 0; Bridge < BridgeCount; Bridge++)
        {
            Count = AeFindConnectors(Wave, Filter, Bridges[Bridge], Flow == AE_FLOW_RENDER, Connectors);
            for (Index = 0; Index < Count; Index++)
                AeAddEndpoint(Flow, Wave, Filter, Pin, Bridges[Bridge], Ranges, &Connectors[Index], TopologyPath);
        }
        HeapFree(GetProcessHeap(), 0, Ranges);
    }

    if (TopologyPath)
        HeapFree(GetProcessHeap(), 0, TopologyPath);
    CloseHandle(Filter);
}

/* Endpoints in the registry that no device made this time are left not present */
static
VOID
AeMarkMissingEndpoints(
    _In_ ULONG Flow)
{
    WCHAR Path[128];
    WCHAR SubKey[40];
    DWORD Index, Size, NotPresent = DEVICE_STATE_NOTPRESENT;
    HKEY FlowKey, Endpoint, Properties;
    GUID Guid;
    ULONG Slot;
    BOOL Known, Ours;

    StringCchPrintfW(Path, ARRAYSIZE(Path), L"%s\\%s", AE_MMDEVICES_KEY, AeFlowKeys[Flow]);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_READ, &FlowKey) != ERROR_SUCCESS)
        return;

    for (Index = 0; ; Index++)
    {
        Size = ARRAYSIZE(SubKey);
        if (RegEnumKeyExW(FlowKey, Index, SubKey, &Size, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;
        if (FAILED(CLSIDFromString(SubKey, &Guid)))
            continue;

        Known = FALSE;
        for (Slot = 0; Slot < AeEndpointCount; Slot++)
        {
            if (AeEndpoints[Slot].Flow == Flow && AeEndpoints[Slot].DeviceState != DEVICE_STATE_NOTPRESENT &&
                IsEqualGUID(AeEndpoints[Slot].Guid, Guid))
            {
                Known = TRUE;
            }
        }
        if (Known || RegOpenKeyExW(FlowKey, SubKey, 0, KEY_SET_VALUE | KEY_QUERY_VALUE, &Endpoint) != ERROR_SUCCESS)
            continue;

        /* Only endpoints this engine made, now or by wave device before, not ones another system left behind */
        Ours = RegQueryValueExW(Endpoint, AE_LEGACY_NAME_VALUE, NULL, NULL, NULL, NULL) == ERROR_SUCCESS;
        if (!Ours && RegOpenKeyExW(Endpoint, L"Properties", 0, KEY_QUERY_VALUE, &Properties) == ERROR_SUCCESS)
        {
            Ours = RegQueryValueExW(Properties, AE_PROP_TOPOLOGY_PATH, NULL, NULL, NULL, NULL) == ERROR_SUCCESS;
            RegCloseKey(Properties);
        }
        if (Ours)
            RegSetValueExW(Endpoint, L"DeviceState", 0, REG_DWORD, (const BYTE *)&NotPresent, sizeof(NotPresent));
        RegCloseKey(Endpoint);
    }

    RegCloseKey(FlowKey);
}

/* Every present audio filter interface; the wave filters among them make the endpoints */
static
VOID
AeAddFilters(VOID)
{
    PSP_DEVICE_INTERFACE_DETAIL_DATA_W Detail;
    SP_DEVICE_INTERFACE_DATA Interface;
    SP_DEVINFO_DATA Device;
    HDEVINFO DeviceInfo;
    AE_FILTER Wave;
    DWORD Index, Size;

    DeviceInfo = SetupDiGetClassDevsW(&AeAudioCategory, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (DeviceInfo == INVALID_HANDLE_VALUE)
    {
        DPRINT1("Listing audio filters failed, error %lu\n", GetLastError());
        return;
    }

    Size = FIELD_OFFSET(SP_DEVICE_INTERFACE_DETAIL_DATA_W, DevicePath) + AE_PATH_LENGTH * sizeof(WCHAR);
    Detail = (PSP_DEVICE_INTERFACE_DETAIL_DATA_W)HeapAlloc(GetProcessHeap(), 0, Size);
    if (!Detail)
    {
        SetupDiDestroyDeviceInfoList(DeviceInfo);
        return;
    }

    for (Index = 0; ; Index++)
    {
        Interface.cbSize = sizeof(Interface);
        if (!SetupDiEnumDeviceInterfaces(DeviceInfo, NULL, &AeAudioCategory, Index, &Interface))
            break;

        /* The list also holds interfaces of subdevices the driver never registered this boot */
        if (!(Interface.Flags & SPINT_ACTIVE))
            continue;

        ZeroMemory(Detail, Size);
        Detail->cbSize = sizeof(*Detail);
        Device.cbSize = sizeof(Device);
        if (!SetupDiGetDeviceInterfaceDetailW(DeviceInfo, &Interface, Detail, Size, NULL, &Device))
            continue;

        ZeroMemory(&Wave, sizeof(Wave));
        StringCchCopyW(Wave.Path, ARRAYSIZE(Wave.Path), Detail->DevicePath);
        AeReadFilterDevice(DeviceInfo, &Device, &Wave);
        AeAddFilter(&Wave);
    }

    HeapFree(GetProcessHeap(), 0, Detail);
    SetupDiDestroyDeviceInfoList(DeviceInfo);
}

/* Turns off the jack event of an endpoint and closes the filter it was enabled on */
static
VOID
AeDisableJackEvent(
    _Inout_ PAE_ENDPOINT Device)
{
    if (!Device->JackFilter)
        return;

    AeKsIoctl(Device->JackFilter, IOCTL_KS_DISABLE_EVENT, &Device->JackEventData, sizeof(Device->JackEventData),
              NULL, 0, NULL);
    CloseHandle(Device->JackFilter);
    Device->JackFilter = NULL;
}

/* Stops watching the jack of an endpoint for good, PnP watch included */
static
VOID
AeCloseJack(
    _Inout_ PAE_ENDPOINT Device)
{
    HDEVNOTIFY Notify = Device->JackNotify;

    AeDisableJackEvent(Device);
    Device->JackNotify = NULL;
    Device->JackNotifyHandle = NULL;
    if (Notify)
        AeUnregisterHandleNotification(Notify);
}

/**
 * @brief
 * Opens the filter of an endpoint's connector and has its driver signal the endpoint's jack
 * event when something is plugged into the connector or pulled out of it.
 */
static
VOID
AeOpenJack(
    _Inout_ PAE_ENDPOINT Device)
{
    KSE_PIN Request;
    DWORD Error;

    StringCchCopyW(Device->JackPath, ARRAYSIZE(Device->JackPath), Device->ConnectorPath);
    Device->JackPin = Device->ConnectorPin;

    if (!Device->JackEvent)
        Device->JackEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!Device->JackEvent)
        return;

    Error = AeKsOpenFilter(Device->JackPath, &Device->JackFilter);
    if (Error == ERROR_SUCCESS)
    {
        ZeroMemory(&Request, sizeof(Request));
        Request.Event.Set = AePinCapsChangeSet;
        Request.Event.Id = KSEVENT_PINCAPS_JACKINFOCHANGE;
        Request.Event.Flags = KSEVENT_TYPE_ENABLE;
        Request.PinId = Device->JackPin;

        /* KS knows the event by the address of this data, so it lives in the endpoint */
        ZeroMemory(&Device->JackEventData, sizeof(Device->JackEventData));
        Device->JackEventData.NotificationType = KSEVENTF_EVENT_HANDLE;
        Device->JackEventData.EventHandle.Event = Device->JackEvent;

        Error = AeKsIoctl(Device->JackFilter, IOCTL_KS_ENABLE_EVENT, &Request, sizeof(Request), &Device->JackEventData,
                          sizeof(Device->JackEventData), NULL);
        if (Error != ERROR_SUCCESS)
        {
            CloseHandle(Device->JackFilter);
            Device->JackFilter = NULL;
        }
    }

    if (Error != ERROR_SUCCESS)
    {
        if (Error != Device->JackError)
            DPRINT1("Endpoint %lu '%S': no jack change events, error %lu\n", Device->Index, Device->Description, Error);
        Device->JackError = Error;
        return;
    }

    Device->JackError = ERROR_SUCCESS;
    Device->JackNotifyHandle = Device->JackFilter;
    Device->JackNotify = AeRegisterHandleNotification(Device->JackFilter);
}

/* Watches the jack of every endpoint there is a device for, and of none other */
static
VOID
AeWatchJacks(VOID)
{
    PAE_ENDPOINT Device;
    ULONG Index;

    for (Index = 0; Index < AeEndpointCount; Index++)
    {
        Device = &AeEndpoints[Index];
        if (Device->DeviceState == DEVICE_STATE_NOTPRESENT)
        {
            AeCloseJack(Device);
            continue;
        }

        /* A filter PnP asked for stays closed until the removal ends */
        if (!Device->JackFilter && Device->JackNotify)
            continue;
        if (Device->JackFilter && Device->JackPin == Device->ConnectorPin &&
            !_wcsicmp(Device->JackPath, Device->ConnectorPath))
        {
            continue;
        }

        AeCloseJack(Device);
        AeOpenJack(Device);
    }
}

/**
 * @brief
 * The jack events the housekeeping thread waits on, and their endpoints. The engine lock must
 * be held.
 */
ULONG
AeGetJackEvents(
    _Out_writes_(AE_MAX_ENDPOINTS) PHANDLE Events,
    _Out_writes_(AE_MAX_ENDPOINTS) PULONG Endpoints)
{
    ULONG Index, Count = 0;

    for (Index = 0; Index < AeEndpointCount; Index++)
    {
        if (!AeEndpoints[Index].JackFilter)
            continue;
        Events[Count] = AeEndpoints[Index].JackEvent;
        Endpoints[Count] = Index;
        Count++;
    }
    return Count;
}

/**
 * @brief
 * Reads the jack of an endpoint again after its driver signaled a change, and publishes the
 * state it puts the endpoint in. The engine lock must be held.
 *
 * @return
 * TRUE if the endpoint went from active to unplugged or back.
 */
BOOL
AeUpdateJack(
    _In_ ULONG Endpoint)
{
    PAE_ENDPOINT Device;
    BOOL Connected, Internal;
    ULONG State;
    HKEY Key;

    if (Endpoint >= AeEndpointCount)
        return FALSE;
    Device = &AeEndpoints[Endpoint];
    if (!Device->JackFilter || Device->DeviceState == DEVICE_STATE_NOTPRESENT)
        return FALSE;

    AeReadJack(Device->JackFilter, Device->JackPin, &Connected, &Internal);
    State = Connected ? DEVICE_STATE_ACTIVE : DEVICE_STATE_UNPLUGGED;
    if (State == Device->DeviceState)
        return FALSE;

    Device->DeviceState = State;
    Device->Present = Connected;
    AeState->Endpoints[Endpoint].DeviceState = State;

    Key = AeOpenEndpointKey(Device->Flow, &Device->Guid, FALSE);
    if (Key)
    {
        AeWriteDword(Key, L"DeviceState", State);
        RegCloseKey(Key);
    }

    DPRINT1("Endpoint %lu '%S': jack %s, state %lu\n", Endpoint, Device->Description,
            Connected ? "plugged in" : "unplugged", State);
    return TRUE;
}

/**
 * @brief
 * PnP news about a filter a jack event is enabled on: the filter is let go of when its device
 * is asked to go, and watched again if it stays. The engine lock must be held.
 *
 * @return
 * TRUE if the handle was a jack filter.
 */
BOOL
AeHandleJackDeviceEvent(
    _In_ DWORD EventType,
    _In_ HANDLE Handle)
{
    PAE_ENDPOINT Device = NULL;
    ULONG Index;

    for (Index = 0; Index < AeEndpointCount && !Device; Index++)
    {
        if (AeEndpoints[Index].JackNotify && AeEndpoints[Index].JackNotifyHandle == Handle)
            Device = &AeEndpoints[Index];
    }
    if (!Device)
        return FALSE;

    if (EventType == DBT_DEVICEQUERYREMOVE)
    {
        AeDisableJackEvent(Device);
    }
    else if (EventType == DBT_DEVICEQUERYREMOVEFAILED)
    {
        AeCloseJack(Device);
        if (Device->DeviceState != DEVICE_STATE_NOTPRESENT)
            AeOpenJack(Device);
    }
    else if (EventType == DBT_DEVICEREMOVECOMPLETE)
    {
        AeCloseJack(Device);
    }
    return TRUE;
}

/**
 * @brief
 * Makes an endpoint for every connector of every audio device, keeping each one's id across
 * boots by its KS topology path, and marks the ones whose device went away. The engine lock
 * must be held.
 */
VOID
AeBuildEndpoints(VOID)
{
    BOOL WasPresent[AE_MAX_ENDPOINTS];
    HDEVNOTIFY Notify;
    ULONG Index;

    for (Index = 0; Index < AeEndpointCount; Index++)
    {
        WasPresent[Index] = AeEndpoints[Index].DeviceState != DEVICE_STATE_NOTPRESENT;
        AeEndpoints[Index].Present = FALSE;
        AeEndpoints[Index].DeviceState = DEVICE_STATE_NOTPRESENT;
    }
    for (; Index < AE_MAX_ENDPOINTS; Index++)
        WasPresent[Index] = FALSE;

    AeAddFilters();
    AeMarkMissingEndpoints(AE_FLOW_RENDER);
    AeMarkMissingEndpoints(AE_FLOW_CAPTURE);

    for (Index = 0; Index < AeEndpointCount; Index++)
    {
        if (AeEndpoints[Index].DeviceState == DEVICE_STATE_NOTPRESENT)
        {
            AeState->Endpoints[Index].DeviceState = DEVICE_STATE_NOTPRESENT;
            continue;
        }

        /* A device PnP took away and gave back may be opened again */
        if (!WasPresent[Index] && AeEndpoints[Index].ReleaseRequested && !AeEndpoints[Index].StreamOpen)
        {
            Notify = AeEndpoints[Index].FilterNotify;
            AeEndpoints[Index].FilterNotify = NULL;
            AeEndpoints[Index].OpenFilter = NULL;
            InterlockedExchange(&AeEndpoints[Index].ReleaseRequested, FALSE);
            if (Notify)
                AeUnregisterHandleNotification(Notify);
        }
    }
    AeWatchJacks();
    AeState->EndpointCount = AeEndpointCount;
    AeLoadDefaults();
}

static
BOOL
AeReadRoleTime(
    _In_ PAE_ENDPOINT Device,
    _In_ ULONG Role,
    _Out_ ULONGLONG *Time)
{
    WCHAR Name[16];
    SYSTEMTIME Saved;
    FILETIME File;
    DWORD Size = sizeof(Saved);
    BOOL Found = FALSE;
    HKEY Key;

    Key = AeOpenEndpointKey(Device->Flow, &Device->Guid, FALSE);
    if (!Key)
        return FALSE;

    StringCchPrintfW(Name, ARRAYSIZE(Name), L"Role:%lu", Role);
    if (RegQueryValueExW(Key, Name, NULL, NULL, (BYTE *)&Saved, &Size) == ERROR_SUCCESS &&
        Size == sizeof(Saved) && SystemTimeToFileTime(&Saved, &File))
    {
        *Time = ((ULONGLONG)File.dwHighDateTime << 32) | File.dwLowDateTime;
        Found = TRUE;
    }
    RegCloseKey(Key);
    return Found;
}

/**
 * @brief
 * Picks the default endpoint of each flow and role: the one most recently made default, or else
 * the first present one. The engine lock must be held.
 */
VOID
AeLoadDefaults(VOID)
{
    ULONG Flow, Role, Index, Best;
    ULONGLONG Time, BestTime;

    for (Flow = 0; Flow < 2; Flow++)
    {
        for (Role = 0; Role < AE_ROLE_COUNT; Role++)
        {
            Best = AE_NO_ENDPOINT;
            BestTime = 0;
            for (Index = 0; Index < AeEndpointCount; Index++)
            {
                if (AeEndpoints[Index].Flow != Flow || !AeEndpoints[Index].Present)
                    continue;
                if (Best == AE_NO_ENDPOINT)
                    Best = Index;
                if (AeReadRoleTime(&AeEndpoints[Index], Role, &Time) && Time > BestTime)
                {
                    Best = Index;
                    BestTime = Time;
                }
            }
            if (AeState->DefaultEndpoint[Flow][Role] != Best)
            {
                DPRINT1("Default %s endpoint for role %lu is now %lu '%S'\n", Flow == AE_FLOW_RENDER ? "render" : "capture",
                        Role, Best, (Best == AE_NO_ENDPOINT) ? L"none" : AeEndpoints[Best].Description);
            }
            AeState->DefaultEndpoint[Flow][Role] = Best;
        }
    }
}

VOID
AeSaveDefault(
    _In_ ULONG Endpoint,
    _In_ ULONG Role)
{
    PAE_ENDPOINT Device = &AeEndpoints[Endpoint];
    WCHAR Name[16];
    SYSTEMTIME Now;
    HKEY Key;

    Key = AeOpenEndpointKey(Device->Flow, &Device->Guid, FALSE);
    if (!Key)
        return;

    GetSystemTime(&Now);
    StringCchPrintfW(Name, ARRAYSIZE(Name), L"Role:%lu", Role);
    RegSetValueExW(Key, Name, 0, REG_BINARY, (const BYTE *)&Now, sizeof(Now));
    RegCloseKey(Key);
}
