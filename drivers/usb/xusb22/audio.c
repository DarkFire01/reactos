/*
 * PROJECT:     ReactOS Game Controller Stack
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Headset interface and its emulated USB audio child
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "xusb22.h"
#include <usbioctl.h>
#include <ntstrsafe.h>

#define NDEBUG
#include <debug.h>

/* Shows up as "Xaud" and "Xdrm" in pool dumps */
#define XUSB_AUDIO_TAG  'duaX'
#define XUSB_DRM_TAG    'mrdX'

/* Periodic work of a headset: id and period in 10 ms ticks */
#define XUSB_AUDIO_WORK_STATE       1
#define XUSB_AUDIO_WORK_STREAM      2
#define XUSB_AUDIO_WORK_BIND        3
#define XUSB_AUDIO_WORK_POLL        4
#define XUSB_AUDIO_WORK_LINGER      5
#define XUSB_AUDIO_WORK_FORMAT      6
#define XUSB_AUDIO_PERIOD_STATE     20
#define XUSB_AUDIO_PERIOD_STREAM    1
#define XUSB_AUDIO_PERIOD_BIND      50
#define XUSB_AUDIO_PERIOD_POLL      250
#define XUSB_AUDIO_PERIOD_LINGER    50
#define XUSB_AUDIO_PERIOD_FORMAT    100

/* A headset that went away keeps its child this many frames */
#define XUSB_AUDIO_LINGER_FRAMES    20000

/* Endpoint kinds in the headset's vendor descriptor */
#define XUSB_AUDIO_KIND_DATA     0
#define XUSB_AUDIO_KIND_CONTROL  1

/* Pipes of the headset interface */
#define XUSB_AUDIO_MIC_REPORT      64
#define XUSB_AUDIO_HEADPHONE_WRITES 10
#define XUSB_AUDIO_CONTROL_WRITES  2

/* Pipe handles handed to the audio class driver, on top of the configuration handle */
#define XUSB_AUDIO_MIC_PIPE        0x211
#define XUSB_AUDIO_HEADPHONE_PIPE  0x111

/* Interfaces and alternate settings of the emulated device */
#define XUSB_AUDIO_HEADPHONE_INTERFACE  1
#define XUSB_AUDIO_MIC_INTERFACE        2

/* Headphone stream: 8 kHz, 8 samples a frame. Mic stream: 16 kHz, 32 bytes a frame. */
#define XUSB_AUDIO_HEADPHONE_SAMPLES  8
#define XUSB_AUDIO_FRAME_SHIFT_HP     4
#define XUSB_AUDIO_FRAME_SHIFT_MIC    5
#define XUSB_AUDIO_ENCODE_SAMPLES     64
#define XUSB_AUDIO_MIC_SAMPLES        128

/* Frames between the frame clock and a transfer's start frame */
#define XUSB_AUDIO_HEADPHONE_LEAD     10
#define XUSB_AUDIO_MIC_LAG            1000
#define XUSB_AUDIO_SILENCE_LEAD       500

/* Counts as "at or before now" in frame arithmetic that wraps */
#define XUSB_AUDIO_FRAME_WINDOW       0xFFFF0000

/* Headset type that has a call button */
#define XUSB_HEADSET_CALL_BUTTON  2

/* Decoded status report types */
#define XUSB_STATUS_PRESENCE  0
#define XUSB_STATUS_IGNORED   5
#define XUSB_STATUS_BATTERY   6
#define XUSB_STATUS_TYPE      7

/* Feature unit requests and controls */
#define XUSB_UNIT_HEADPHONE  0x21
#define XUSB_UNIT_MIC        0x22
#define XUSB_CONTROL_MUTE    1
#define XUSB_CONTROL_VOLUME  2
#define XUSB_SET_CUR         0x01
#define XUSB_GET_CUR         0x81
#define XUSB_GET_MIN         0x82
#define XUSB_GET_MAX         0x83
#define XUSB_GET_RES         0x84
#define XUSB_VOLUME_FLOOR    (-5120)
#define XUSB_VOLUME_STEP     256

/* Where the output terminal type sits in the configuration descriptor */
#define XUSB_AUDIO_TERMINAL_OFFSET  53
#define XUSB_AUDIO_DEFAULT_TERMINAL 0x0302

/* IOCTL_KS_PROPERTY and the DRM content ID property */
#define XUSB_IOCTL_KS_PROPERTY      0x2F0003
#define XUSB_KS_PROPERTY_SET        0x00000002
#define XUSB_DRM_PROPERTY_SIZE      0x58
#define XUSB_DRM_OUTPUT_MINIMUM     0x10
#define XUSB_KS_PROPERTY_SIZE       0x18

typedef
NTSTATUS
(NTAPI *PXUSB_DRM_FORWARD)(
    _In_ ULONG ContentId,
    _In_ PVOID DeviceObject,
    _In_opt_ PVOID Context);

/** KSPROPERTY followed by the DRM callbacks, as the audio stack sends it. */
typedef struct _XUSB_DRM_PROPERTY
{
    GUID Set;
    ULONG Id;
    ULONG Flags;
    PVOID Context;
    PVOID AddContentHandlers;
    PVOID CreateContentMixed;
    PVOID DestroyContent;
    PXUSB_DRM_FORWARD ForwardToDeviceObject;
    PVOID ForwardToFileObject;
    PVOID ForwardToInterface;
    PVOID GetContentRights;
} XUSB_DRM_PROPERTY, *PXUSB_DRM_PROPERTY;

C_ASSERT(sizeof(XUSB_DRM_PROPERTY) == XUSB_DRM_PROPERTY_SIZE || sizeof(PVOID) != 8);

typedef struct _XUSB_AUDIO_PDO
{
    PXUSB_AUDIO Audio;
} XUSB_AUDIO_PDO, *PXUSB_AUDIO_PDO;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(XUSB_AUDIO_PDO, XusbAudioPdoGet)

typedef struct _XUSB_AUDIO_QUEUE_OWNER
{
    PXUSB_AUDIO Audio;
    PXUSB_AUDIO_QUEUE Slot;
} XUSB_AUDIO_QUEUE_OWNER, *PXUSB_AUDIO_QUEUE_OWNER;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(XUSB_AUDIO_QUEUE_OWNER, XusbAudioQueueOwnerGet)

static EVT_WDF_USB_READER_COMPLETION_ROUTINE XusbAudioMicRead;
static EVT_WDF_USB_READER_COMPLETION_ROUTINE XusbAudioStatusRead;
static EVT_WDF_OBJECT_CONTEXT_CLEANUP XusbAudioPdoCleanup;
static EVT_WDF_OBJECT_CONTEXT_CLEANUP XusbAudioQueueCleanup;
static EVT_WDF_IO_QUEUE_IO_READ XusbAudioEvtIoRead;
static EVT_WDF_IO_QUEUE_IO_WRITE XusbAudioEvtIoWrite;
static EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL XusbAudioEvtIoDeviceControl;
static EVT_WDF_IO_QUEUE_IO_INTERNAL_DEVICE_CONTROL XusbAudioEvtIoInternal;

static XUSB_WORK_ROUTINE XusbAudioWork;

static
VOID
NTAPI
XusbAudioFinalize(
    _In_ PXUSB_AUDIO Audio);

static
VOID
NTAPI
XusbAudioDestroyPdo(
    _In_ PXUSB_AUDIO Audio);

/* {B990D443-540C-4AF8-AB43-6F893CAB5007}, namespace of the headset container IDs */
static const GUID XusbAudioNamespace =
    {0xB990D443, 0x540C, 0x4AF8, {0xAB, 0x43, 0x6F, 0x89, 0x3C, 0xAB, 0x50, 0x07}};

/* KSPROPSETID_DrmAudioStream */
static const GUID XusbDrmAudioStream =
    {0x2F2C8DDD, 0x4198, 0x4FAC, {0xBA, 0x29, 0x61, 0xBB, 0x05, 0xB7, 0xDE, 0x06}};

/* USB_BUS_INTERFACE_USBDI_GUID */
static const GUID XusbAudioUsbdi =
    {0xB1A96A13, 0x3DE0, 0x4574, {0x9B, 0x01, 0xC0, 0x8F, 0xEA, 0xB3, 0x18, 0xD6}};

/* Language list answer for string 0, US English */
static const UCHAR XusbAudioLanguages[4] = { 0x04, 0x03, 0x09, 0x04 };

/*
 * One configuration, three interfaces: audio control with a headphone and a mic
 * path, then the headphone (8 kHz, iso OUT 0x01) and mic (16 kHz, iso IN 0x81)
 * streaming interfaces with an empty alternate setting each.
 */
static const UCHAR XusbAudioConfiguration[192] =
{
    0x09, 0x02, 0xC0, 0x00, 0x03, 0x01, 0x00, 0x80, 0x0A, 0x09, 0x04, 0x00, 0x00, 0x00, 0x01, 0x01,
    0x00, 0x00, 0x0A, 0x24, 0x01, 0x00, 0x01, 0x46, 0x00, 0x02, 0x01, 0x02, 0x0C, 0x24, 0x02, 0x01,
    0x01, 0x01, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x09, 0x24, 0x06, 0x21, 0x01, 0x01, 0x03, 0x00,
    0x00, 0x09, 0x24, 0x03, 0x11, 0x00, 0x00, 0x00, 0x21, 0x00, 0x0C, 0x24, 0x02, 0x12, 0x03, 0x02,
    0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x09, 0x24, 0x06, 0x22, 0x12, 0x01, 0x03, 0x00, 0x00, 0x09,
    0x24, 0x03, 0x02, 0x01, 0x01, 0x00, 0x22, 0x00, 0x09, 0x04, 0x01, 0x00, 0x00, 0x01, 0x02, 0x00,
    0x00, 0x09, 0x04, 0x01, 0x01, 0x01, 0x01, 0x02, 0x00, 0x00, 0x07, 0x24, 0x01, 0x01, 0x01, 0x01,
    0x00, 0x0B, 0x24, 0x02, 0x01, 0x01, 0x02, 0x10, 0x01, 0x40, 0x1F, 0x00, 0x09, 0x05, 0x01, 0x01,
    0x10, 0x00, 0x01, 0x00, 0x00, 0x07, 0x25, 0x01, 0x00, 0x00, 0x00, 0x00, 0x09, 0x04, 0x02, 0x00,
    0x00, 0x01, 0x02, 0x00, 0x00, 0x09, 0x04, 0x02, 0x01, 0x01, 0x01, 0x02, 0x00, 0x00, 0x07, 0x24,
    0x01, 0x02, 0x01, 0x01, 0x00, 0x0B, 0x24, 0x02, 0x01, 0x01, 0x02, 0x10, 0x01, 0x80, 0x3E, 0x00,
    0x09, 0x05, 0x81, 0x01, 0x20, 0x00, 0x01, 0x00, 0x00, 0x07, 0x25, 0x01, 0x00, 0x00, 0x00, 0x00
};

/* Endpoints of the streaming interfaces, as described in the configuration */
#define XUSB_AUDIO_HEADPHONE_ENDPOINT  0x01
#define XUSB_AUDIO_MIC_ENDPOINT        0x81
#define XUSB_AUDIO_HEADPHONE_PACKET    0x10
#define XUSB_AUDIO_MIC_PACKET          0x20

/**
 * @brief
 * USB frame number from the bus driver, 0 when the interface is gone.
 */
static
ULONG
NTAPI
XusbAudioNow(
    _In_ PXUSB_AUDIO Audio)
{
    PXUSB_BUS Bus = Audio->Bus;
    ULONG Frame = 0;

    if (Bus->Usbdi.QueryBusTime != NULL)
        Bus->Usbdi.QueryBusTime(Bus->Usbdi.BusContext, &Frame);

    return Frame;
}

static
USBD_CONFIGURATION_HANDLE
NTAPI
XusbAudioConfigHandle(
    _In_ PXUSB_AUDIO Audio)
{
    return (USBD_CONFIGURATION_HANDLE)(((ULONG_PTR)Audio->Index + 1) << 12);
}

static
USBD_PIPE_HANDLE
NTAPI
XusbAudioPipeHandle(
    _In_ PXUSB_AUDIO Audio,
    _In_ ULONG Pipe)
{
    return (USBD_PIPE_HANDLE)((ULONG_PTR)XusbAudioConfigHandle(Audio) | Pipe);
}

static
BOOLEAN
NTAPI
XusbAudioPipeStart(
    _Inout_ PXUSB_AUDIO_PIPE Pipe)
{
    if (Pipe->Pipe == NULL)
        return FALSE;

    if (!Pipe->Started)
    {
        if (!NT_SUCCESS(WdfIoTargetStart(WdfUsbTargetPipeGetIoTarget(Pipe->Pipe))))
            return FALSE;

        Pipe->Started = TRUE;
    }

    return TRUE;
}

static
VOID
NTAPI
XusbAudioPipeStop(
    _Inout_ PXUSB_AUDIO_PIPE Pipe)
{
    if (Pipe->Pipe == NULL)
        return;

    WdfIoTargetStop(WdfUsbTargetPipeGetIoTarget(Pipe->Pipe), WdfIoTargetCancelSentIo);
    Pipe->Started = FALSE;
    Pipe->Suspended = FALSE;
}

static
VOID
NTAPI
XusbAudioPipeResume(
    _Inout_ PXUSB_AUDIO_PIPE Pipe)
{
    if (Pipe->Pipe == NULL || !Pipe->Started || !Pipe->Suspended)
        return;

    if (NT_SUCCESS(WdfIoTargetStart(WdfUsbTargetPipeGetIoTarget(Pipe->Pipe))))
        Pipe->Suspended = FALSE;
}

static
VOID
NTAPI
XusbAudioPipeSuspend(
    _Inout_ PXUSB_AUDIO_PIPE Pipe)
{
    if (Pipe->Pipe == NULL || !Pipe->Started || Pipe->Suspended)
        return;

    WdfIoTargetStop(WdfUsbTargetPipeGetIoTarget(Pipe->Pipe), WdfIoTargetLeaveSentIoPending);
    Pipe->Suspended = TRUE;
}

/**
 * @brief
 * The gamepad sharing the headset's index, if the bus has one.
 */
static
PXUSB_PAD
NTAPI
XusbAudioPad(
    _In_ PXUSB_AUDIO Audio)
{
    PXUSB_BUS Bus = Audio->Bus;

    if (Audio->Index >= Bus->PadCount || Audio->Index >= XUSB_MAX_PADS)
        return NULL;

    return Bus->Pads[Audio->Index];
}

static
BOOLEAN
NTAPI
XusbAudioCanSend(
    _In_ PXUSB_AUDIO Audio)
{
    PXUSB_PAD Pad;

    if (Audio->HasControl)
        return TRUE;

    Pad = XusbAudioPad(Audio);
    return (Pad != NULL && Pad->OutPipe != NULL);
}

/**
 * @brief
 * Writes a headset packet to the control pipe, or to the OUT pipe of the gamepad at
 * the same index. A format without the packet writes nothing and fails.
 */
static
BOOLEAN
NTAPI
XusbAudioSend(
    _In_ PXUSB_AUDIO Audio,
    _In_ PXUSB_PACKET Packet)
{
    PXUSB_PAD Pad;

    if (Packet->Length == 0)
        return FALSE;

    if (Audio->HasControl)
        return XusbWriterSend(&Audio->Control, Packet->Data, Packet->Length);

    Pad = XusbAudioPad(Audio);
    if (Pad == NULL || Pad->OutPipe == NULL)
        return FALSE;

    return XusbWrite(Pad, Packet, NULL);
}

static
BOOLEAN
NTAPI
XusbAudioWriteVport(
    _In_ PXUSB_AUDIO Audio,
    _In_ UCHAR Port)
{
    XUSB_PACKET Packet;

    XusbFormatVport(Audio->Bus->WirelessFormat, (UCHAR)((Port == XUSB_NO_PORT) ? 0 : Port + 1), &Packet);
    return XusbAudioSend(Audio, &Packet);
}

/**
 * @brief
 * Mutes the mic, selects the default encoding and unmutes it again.
 */
static
VOID
NTAPI
XusbAudioSetMicFormat(
    _In_ PXUSB_AUDIO Audio)
{
    BOOLEAN Wireless = Audio->Bus->WirelessFormat;
    XUSB_PACKET Packet;

    if (!XusbAudioCanSend(Audio))
        return;

    XusbFormatMute(Wireless, TRUE, &Packet);
    XusbAudioSend(Audio, &Packet);

    XusbFormatMicEncoding(Wireless, 0, &Packet);
    XusbAudioSend(Audio, &Packet);

    XusbFormatMute(Wireless, FALSE, &Packet);
    XusbAudioSend(Audio, &Packet);
}

/* Audio port table: which headset each player owns */

_Ret_maybenull_
PXUSB_AUDIO
NTAPI
XusbAudioByPort(
    _In_ UCHAR Port)
{
    PXUSB_AUDIO Audio;
    KIRQL Irql;

    if (Port >= XUSB_MAX_PORTS)
        return NULL;

    KeAcquireSpinLock(&XusbGlobals.Lock, &Irql);
    Audio = XusbGlobals.AudioPorts[Port];
    KeReleaseSpinLock(&XusbGlobals.Lock, Irql);

    return Audio;
}

/**
 * @brief
 * The port Audio holds, or the lowest free one it now claims; XUSB_NO_PORT if none.
 */
static
UCHAR
NTAPI
XusbAudioClaimPort(
    _In_ PXUSB_AUDIO Audio)
{
    UCHAR Free = XUSB_NO_PORT;
    UCHAR Port;
    KIRQL Irql;

    KeAcquireSpinLock(&XusbGlobals.Lock, &Irql);
    for (Port = 0; Port < XUSB_MAX_PORTS; Port++)
    {
        if (XusbGlobals.AudioPorts[Port] == Audio)
        {
            KeReleaseSpinLock(&XusbGlobals.Lock, Irql);
            return Port;
        }

        if (Free == XUSB_NO_PORT && XusbGlobals.AudioPorts[Port] == NULL)
            Free = Port;
    }

    if (Free != XUSB_NO_PORT)
        XusbGlobals.AudioPorts[Free] = Audio;
    KeReleaseSpinLock(&XusbGlobals.Lock, Irql);

    return Free;
}

/**
 * @brief
 * Claims the first free port after Current, going around once.
 */
static
UCHAR
NTAPI
XusbAudioClaimNextPort(
    _In_ PXUSB_AUDIO Audio,
    _In_ UCHAR Current)
{
    UCHAR Port;
    KIRQL Irql;

    if (Current == XUSB_NO_PORT)
        return XUSB_NO_PORT;

    KeAcquireSpinLock(&XusbGlobals.Lock, &Irql);
    for (Port = (Current + 1) & 3; Port != Current; Port = (Port + 1) & 3)
    {
        if (XusbGlobals.AudioPorts[Port] == NULL)
        {
            XusbGlobals.AudioPorts[Port] = Audio;
            KeReleaseSpinLock(&XusbGlobals.Lock, Irql);
            return Port;
        }
    }
    KeReleaseSpinLock(&XusbGlobals.Lock, Irql);

    return XUSB_NO_PORT;
}

/**
 * @brief
 * Audio port byte XInput reports for a pad: the slot of the headset on the pad's
 * player port, XUSB_NO_SLOT without one.
 */
UCHAR
NTAPI
XusbAudioPortByte(
    _In_ PXUSB_PAD Pad)
{
    PXUSB_AUDIO Audio;

    Audio = XusbAudioByPort(XusbGetPort(Pad));
    return (Audio != NULL) ? Audio->Slot : XUSB_NO_SLOT;
}

/**
 * @brief
 * Finds the port for a headset that is about to get a child. A known headset picks
 * a port of its own; otherwise it follows its gamepad and may push out the known
 * headset on that port.
 */
static
BOOLEAN
NTAPI
XusbAudioSetVport(
    _In_ PXUSB_AUDIO Audio)
{
    PXUSB_AUDIO Holder;
    BOOLEAN Claimed = FALSE;
    PXUSB_PAD Pad;
    UCHAR Port;
    KIRQL Irql;

    if (Audio->Known)
    {
        if (Audio->Vport == XUSB_NO_PORT)
            Audio->Vport = XusbAudioClaimPort(Audio);
        else
            Audio->Vport = XusbAudioClaimNextPort(Audio, Audio->Vport);

        return XusbAudioWriteVport(Audio, Audio->Vport);
    }

    Pad = XusbAudioPad(Audio);
    if (Pad == NULL)
        return FALSE;

    Port = XusbGetPort(Pad);
    if (Port == XUSB_NO_PORT)
        return FALSE;

    Holder = XusbAudioByPort(Port);
    if (Holder == Audio)
        return TRUE;

    if (Holder != NULL)
    {
        if (!Holder->Known)
            return FALSE;

        Holder->Vport = XusbAudioClaimPort(Holder);
        XusbAudioDestroyPdo(Holder);
    }

    KeAcquireSpinLock(&XusbGlobals.Lock, &Irql);
    if (Port >= XUSB_MAX_PORTS || XusbGlobals.AudioPorts[Port] == NULL)
    {
        Claimed = TRUE;
        if (Port < XUSB_MAX_PORTS)
            XusbGlobals.AudioPorts[Port] = Audio;
    }
    KeReleaseSpinLock(&XusbGlobals.Lock, Irql);

    return Claimed;
}

/* Microphone ring */

static
VOID
NTAPI
XusbRingClear(
    _Inout_ PXUSB_RING Ring)
{
    KIRQL Irql;

    KeAcquireSpinLock(&Ring->Lock, &Irql);
    Ring->First = 0;
    Ring->Next = 0;
    Ring->Fill = 0;
    Ring->Empty = TRUE;
    RtlZeroMemory(Ring->Data, XUSB_RING_SIZE);
    KeReleaseSpinLock(&Ring->Lock, Irql);
}

/**
 * @brief
 * Stores Length bytes for the frames starting at Frame. Frames skipped since the last
 * store read as silence; data for frames already passed is dropped.
 */
static
VOID
NTAPI
XusbRingStore(
    _Inout_ PXUSB_RING Ring,
    _In_ ULONG Frame,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    ULONG Position;
    ULONG Split;
    KIRQL Irql;

    KeAcquireSpinLock(&Ring->Lock, &Irql);

    if (Ring->Empty)
    {
        Ring->First = Frame;
        Ring->Next = Frame;
        Ring->Fill = 0;
        Ring->Empty = FALSE;
    }

    if ((ULONG)(Frame - Ring->Next) > XUSB_AUDIO_FRAME_WINDOW)
    {
        KeReleaseSpinLock(&Ring->Lock, Irql);
        return;
    }

    Position = ((Frame - Ring->First) % XUSB_RING_FRAMES) * XUSB_RING_FRAME_BYTES;

    /* Silence from the fill point up to the new data, wrapping if needed */
    if (Position < Ring->Fill)
    {
        RtlZeroMemory(Ring->Data + Ring->Fill, XUSB_RING_SIZE - Ring->Fill);
        Ring->Fill = 0;
        Ring->Next = Frame;
    }

    if (Position != 0)
    {
        RtlZeroMemory(Ring->Data + Ring->Fill, Position - Ring->Fill);
        Ring->Fill = Position;
        Ring->Next = Frame;
    }

    Split = 0;
    if (Position + Length > XUSB_RING_SIZE)
    {
        Split = XUSB_RING_SIZE - Position;
        RtlCopyMemory(Ring->Data + Position, Data, Split);
        Position = 0;
    }

    RtlCopyMemory(Ring->Data + Position, Data + Split, Length - Split);
    Ring->Next = Frame + Length / XUSB_RING_FRAME_BYTES;
    Ring->Fill = (Position + Length - Split) % XUSB_RING_SIZE;

    KeReleaseSpinLock(&Ring->Lock, Irql);
}

/**
 * @brief
 * Copies the frames starting at Frame out of the ring. Fails while the ring does not
 * hold them yet.
 */
static
BOOLEAN
NTAPI
XusbRingFetch(
    _Inout_ PXUSB_RING Ring,
    _In_ ULONG Frame,
    _In_ ULONG Frames,
    _Out_writes_bytes_(Frames * XUSB_RING_FRAME_BYTES) PUCHAR Buffer)
{
    ULONG Length = Frames * XUSB_RING_FRAME_BYTES;
    ULONG Position;
    ULONG Split = 0;
    KIRQL Irql;

    if (Ring->Empty)
        return FALSE;

    if ((ULONG)(Ring->Next - Frames - Frame) > XUSB_AUDIO_FRAME_WINDOW)
        return FALSE;

    KeAcquireSpinLock(&Ring->Lock, &Irql);

    Position = ((Frame - Ring->First) % XUSB_RING_FRAMES) * XUSB_RING_FRAME_BYTES;
    if (Position > (Position + Length) % XUSB_RING_SIZE)
    {
        Split = XUSB_RING_SIZE - Position;
        RtlCopyMemory(Buffer, Ring->Data + Position, Split);
        Position = 0;
    }

    RtlCopyMemory(Buffer + Split, Ring->Data + Position, Length - Split);

    KeReleaseSpinLock(&Ring->Lock, Irql);
    return TRUE;
}

/**
 * @brief
 * Applies a feature unit's mute and volume to 16 bit samples in place.
 */
static
VOID
NTAPI
XusbAudioApplyFeature(
    _In_ PXUSB_AUDIO_FEATURE Feature,
    _Inout_updates_(Count) PSHORT Samples,
    _In_ ULONG Count)
{
    LONG Gain = Feature->Volume - XUSB_VOLUME_FLOOR;
    ULONG Index;

    if (Feature->Mute == 1 || Feature->Volume <= XUSB_VOLUME_FLOOR)
    {
        RtlZeroMemory(Samples, Count * sizeof(*Samples));
        return;
    }

    if (Feature->Volume >= 0)
        return;

    for (Index = 0; Index < Count; Index++)
        Samples[Index] = (SHORT)((Gain * Samples[Index]) / -XUSB_VOLUME_FLOOR);
}

/* Manual queues of the audio child */

/**
 * @brief
 * Takes a reference on a queue of the child while it is still there.
 */
static
WDFQUEUE
NTAPI
XusbAudioGrabQueue(
    _In_ PXUSB_AUDIO Audio,
    _In_ PXUSB_AUDIO_QUEUE Slot)
{
    WDFQUEUE Queue;
    KIRQL Irql;

    KeAcquireSpinLock(&Audio->Lock, &Irql);
    Queue = Slot->Queue;
    if (Queue != NULL)
        WdfObjectReference(Queue);
    KeReleaseSpinLock(&Audio->Lock, Irql);

    return Queue;
}

_Success_(return != FALSE)
static
BOOLEAN
NTAPI
XusbQueueLockHead(
    _In_ PXUSB_AUDIO_QUEUE Slot,
    _In_ WDFQUEUE Queue,
    _Out_ WDFREQUEST *Request,
    _Out_ PKIRQL Irql)
{
    KeAcquireSpinLock(&Slot->Lock, Irql);
    if (NT_SUCCESS(WdfIoQueueRetrieveNextRequest(Queue, Request)))
        return TRUE;

    KeReleaseSpinLock(&Slot->Lock, *Irql);
    return FALSE;
}

static
VOID
NTAPI
XusbQueueRequeueHead(
    _In_ PXUSB_AUDIO_QUEUE Slot,
    _In_ WDFREQUEST Request,
    _In_ KIRQL Irql)
{
    if (!NT_SUCCESS(WdfRequestRequeue(Request)))
    {
        KeReleaseSpinLock(&Slot->Lock, Irql);
        WdfRequestComplete(Request, STATUS_CANCELLED);
        return;
    }

    KeReleaseSpinLock(&Slot->Lock, Irql);
}

static
NTSTATUS
NTAPI
XusbQueueForward(
    _In_ PXUSB_AUDIO Audio,
    _In_ PXUSB_AUDIO_QUEUE Slot,
    _In_ WDFREQUEST Request)
{
    WDFQUEUE Queue;
    NTSTATUS Status;
    KIRQL Irql;

    Queue = XusbAudioGrabQueue(Audio, Slot);
    if (Queue == NULL)
        return STATUS_INVALID_DEVICE_STATE;

    KeAcquireSpinLock(&Slot->Lock, &Irql);
    Status = WdfRequestForwardToIoQueue(Request, Queue);
    KeReleaseSpinLock(&Slot->Lock, Irql);

    WdfObjectDereference(Queue);
    return Status;
}

/**
 * @brief
 * Completes everything parked on a queue with Status.
 */
static
VOID
NTAPI
XusbQueuePurge(
    _In_ PXUSB_AUDIO Audio,
    _In_ PXUSB_AUDIO_QUEUE Slot,
    _In_ NTSTATUS Status)
{
    WDFREQUEST Request;
    WDFQUEUE Queue;
    KIRQL Irql;

    Queue = XusbAudioGrabQueue(Audio, Slot);
    if (Queue == NULL)
        return;

    while (XusbQueueLockHead(Slot, Queue, &Request, &Irql))
    {
        KeReleaseSpinLock(&Slot->Lock, Irql);
        WdfRequestComplete(Request, Status);
    }

    WdfObjectDereference(Queue);
}

static
VOID
NTAPI
XusbAudioQueueCleanup(
    _In_ WDFOBJECT Object)
{
    PXUSB_AUDIO_QUEUE_OWNER Owner = XusbAudioQueueOwnerGet(Object);
    PXUSB_AUDIO Audio = Owner->Audio;
    WDFREQUEST Request;
    KIRQL Irql;

    while (XusbQueueLockHead(Owner->Slot, (WDFQUEUE)Object, &Request, &Irql))
    {
        KeReleaseSpinLock(&Owner->Slot->Lock, Irql);
        WdfRequestComplete(Request, STATUS_DEVICE_NOT_CONNECTED);
    }

    KeAcquireSpinLock(&Audio->Lock, &Irql);
    if (Owner->Slot->Queue == (WDFQUEUE)Object)
        Owner->Slot->Queue = NULL;
    KeReleaseSpinLock(&Audio->Lock, Irql);
}

static
PURB
NTAPI
XusbAudioUrb(
    _In_ WDFREQUEST Request)
{
    PIRP Irp = WdfRequestWdmGetIrp(Request);

    if (Irp == NULL)
        return NULL;

    return (PURB)IoGetCurrentIrpStackLocation(Irp)->Parameters.Others.Argument1;
}

/* Headphone path */

static
VOID
NTAPI
XusbAudioAbortHeadphone(
    _In_ PXUSB_AUDIO Audio)
{
    KIRQL Irql;

    if (!Audio->QueuesValid)
        return;

    XusbQueuePurge(Audio, &Audio->HpQueue, STATUS_CANCELLED);
    XusbQueuePurge(Audio, &Audio->HpDoneQueue, STATUS_CANCELLED);

    if (Audio->Headphone.Pipe != NULL)
        XusbAbortPipe(Audio->Headphone.Pipe);

    KeAcquireSpinLock(&Audio->Lock, &Irql);
    Audio->HpFrame = 0;
    KeReleaseSpinLock(&Audio->Lock, Irql);
}

static
NTSTATUS
NTAPI
XusbAudioHeadphoneTransfer(
    _In_ PXUSB_AUDIO Audio,
    _In_ WDFREQUEST Request,
    _Inout_ PURB Urb)
{
    struct _URB_ISOCH_TRANSFER *Iso = &Urb->UrbIsochronousTransfer;
    NTSTATUS Status;
    KIRQL Irql;

    if (Iso->NumberOfPackets > (Iso->TransferBufferLength >> XUSB_AUDIO_FRAME_SHIFT_HP))
        return (NTSTATUS)USBD_STATUS_INVALID_PARAMETER;

    KeAcquireSpinLock(&Audio->Lock, &Irql);
    if (Audio->HpFrame == 0)
        Audio->HpFrame = XusbAudioNow(Audio) + XUSB_AUDIO_HEADPHONE_LEAD;
    Iso->StartFrame = Audio->HpFrame;
    Audio->HpFrame += Iso->NumberOfPackets;
    KeReleaseSpinLock(&Audio->Lock, Irql);

    Status = XusbQueueForward(Audio, &Audio->HpQueue, Request);
    if (Status == STATUS_CANCELLED)
        return STATUS_CANCELLED;

    if (NT_ERROR(Status))
        return STATUS_INSUFFICIENT_RESOURCES;

    return STATUS_PENDING;
}

/**
 * @brief
 * Encodes up to one frame of headphone samples of the head request into the pending
 * output block. Returns FALSE when the request is done with all its packets.
 */
static
BOOLEAN
NTAPI
XusbAudioEncodeSome(
    _In_ PXUSB_AUDIO Audio,
    _Inout_ struct _URB_ISOCH_TRANSFER *Iso)
{
    ULONG Packet;
    PSHORT Samples;
    PUCHAR Output;
    UCHAR Count;
    UCHAR Pair;
    UCHAR Low;
    UCHAR High;

    if (Audio->PacketsLeft == 0)
    {
        Audio->PacketsLeft = Iso->NumberOfPackets;
        Audio->SamplesLeft = XUSB_AUDIO_HEADPHONE_SAMPLES;
    }

    Packet = Iso->NumberOfPackets - Audio->PacketsLeft;
    Samples = (PSHORT)((PUCHAR)Iso->TransferBuffer +
                       Iso->IsoPacket[Packet].Offset +
                       sizeof(SHORT) * (XUSB_AUDIO_HEADPHONE_SAMPLES - Audio->SamplesLeft));
    Output = &Audio->Encoded[(XUSB_AUDIO_ENCODE_SAMPLES - Audio->FreeSamples) / 2];
    Count = min(Audio->FreeSamples, Audio->SamplesLeft);

    XusbAudioApplyFeature(&Audio->HpFeature, Samples, Count);

    /* Two codes a byte, the first sample in the low nibble */
    if (Count != 0 && (Count & 1) == 0)
    {
        for (Pair = 0; Pair < Count / 2; Pair++)
        {
            Low = XusbG726Encode(&Audio->Encoder, (SHORT)(Samples[2 * Pair] >> 2));
            High = XusbG726Encode(&Audio->Encoder, (SHORT)(Samples[2 * Pair + 1] >> 2));
            Output[Pair] = (UCHAR)((High << 4) | (Low & 0x0F));
        }
    }

    Audio->FreeSamples -= Count;
    Audio->SamplesLeft -= Count;
    if (Audio->SamplesLeft != 0)
        return TRUE;

    Iso->IsoPacket[Packet].Status = USBD_STATUS_SUCCESS;
    Audio->PacketsLeft -= 1;
    Audio->SamplesLeft = XUSB_AUDIO_HEADPHONE_SAMPLES;
    return (Audio->PacketsLeft != 0);
}

/**
 * @brief
 * One stream tick for the headphones: completes played requests, then feeds the
 * encoder and sends every full 32 byte block.
 */
static
VOID
NTAPI
XusbAudioHeadphoneSlice(
    _In_ PXUSB_AUDIO Audio,
    _In_ ULONG Now)
{
    struct _URB_ISOCH_TRANSFER *Iso;
    WDFQUEUE Pending = NULL;
    WDFQUEUE Done = NULL;
    WDFREQUEST Request;
    NTSTATUS Status;
    PURB Urb;
    KIRQL Irql;

    KeAcquireSpinLock(&Audio->Lock, &Irql);
    if (!Audio->HpBusy && Audio->HpQueue.Queue != NULL && Audio->HpDoneQueue.Queue != NULL)
    {
        Pending = Audio->HpQueue.Queue;
        Done = Audio->HpDoneQueue.Queue;
        WdfObjectReference(Pending);
        WdfObjectReference(Done);
        Audio->HpBusy = TRUE;
    }
    KeReleaseSpinLock(&Audio->Lock, Irql);

    if (Pending == NULL)
        return;

    /* Requests whose frames have gone by are done */
    while (XusbQueueLockHead(&Audio->HpDoneQueue, Done, &Request, &Irql))
    {
        Urb = XusbAudioUrb(Request);
        if ((ULONG)(Urb->UrbIsochronousTransfer.StartFrame - Now) < XUSB_AUDIO_FRAME_WINDOW)
        {
            XusbQueueRequeueHead(&Audio->HpDoneQueue, Request, Irql);
            break;
        }

        KeReleaseSpinLock(&Audio->HpDoneQueue.Lock, Irql);
        WdfRequestComplete(Request, STATUS_SUCCESS);
    }

    while (XusbQueueLockHead(&Audio->HpQueue, Pending, &Request, &Irql))
    {
        if (Audio->FreeSamples == 0)
        {
            if (Audio->Disconnecting == 0 &&
                !XusbWriterSend(&Audio->Headphone, Audio->Encoded, sizeof(Audio->Encoded)))
            {
                XusbQueueRequeueHead(&Audio->HpQueue, Request, Irql);
                break;
            }

            Audio->FreeSamples = XUSB_AUDIO_ENCODE_SAMPLES;
        }

        Urb = XusbAudioUrb(Request);
        Iso = &Urb->UrbIsochronousTransfer;
        if (XusbAudioEncodeSome(Audio, Iso))
        {
            XusbQueueRequeueHead(&Audio->HpQueue, Request, Irql);
            continue;
        }

        Iso->ErrorCount = 0;
        Urb->UrbHeader.Status = USBD_STATUS_SUCCESS;
        KeReleaseSpinLock(&Audio->HpQueue.Lock, Irql);

        Status = XusbQueueForward(Audio, &Audio->HpDoneQueue, Request);
        if (NT_ERROR(Status) && Status != STATUS_CANCELLED)
            WdfRequestComplete(Request, STATUS_SUCCESS);
    }

    WdfObjectDereference(Done);
    WdfObjectDereference(Pending);
    Audio->HpBusy = FALSE;
}

/* Microphone path */

static
VOID
NTAPI
XusbAudioMicRead(
    _In_ WDFUSBPIPE Pipe,
    _In_ WDFMEMORY Buffer,
    _In_ size_t NumBytesTransferred,
    _In_ WDFCONTEXT Context)
{
    SHORT Samples[XUSB_AUDIO_MIC_SAMPLES];
    PXUSB_AUDIO Audio = Context;
    PUCHAR Codes;
    ULONG Index;

    UNREFERENCED_PARAMETER(Pipe);

    if (Audio == NULL || NumBytesTransferred != XUSB_AUDIO_MIC_REPORT)
        return;

    Codes = WdfMemoryGetBuffer(Buffer, NULL);
    if (Codes == NULL)
        return;

    for (Index = 0; Index < XUSB_AUDIO_MIC_REPORT; Index++)
    {
        Samples[2 * Index] = (SHORT)(XusbG726Decode(&Audio->Decoder, Codes[Index] & 0x0F) * 4);
        Samples[2 * Index + 1] = (SHORT)(XusbG726Decode(&Audio->Decoder, Codes[Index] >> 4) * 4);
    }

    XusbAudioApplyFeature(&Audio->MicFeature, Samples, RTL_NUMBER_OF(Samples));
    XusbRingStore(&Audio->Ring, Audio->MicWriteFrame, (PUCHAR)Samples, sizeof(Samples));
    Audio->MicWriteFrame += sizeof(Samples) / XUSB_RING_FRAME_BYTES;
}

/**
 * @brief
 * Fills the mic ring with half a second of silence ahead of Frame, so readers keep
 * getting data while the headset is away.
 */
static
VOID
NTAPI
XusbAudioMicSilence(
    _In_ PXUSB_AUDIO Audio,
    _In_ ULONG Frame)
{
    UCHAR Silence[XUSB_RING_FRAME_BYTES] = {0};
    ULONG Target = Frame + XUSB_AUDIO_SILENCE_LEAD;

    if ((ULONG)(Target - Audio->MicWriteFrame) >= XUSB_AUDIO_FRAME_WINDOW)
        return;

    XusbRingStore(&Audio->Ring, Target, Silence, sizeof(Silence));
    Audio->MicWriteFrame = Target;
}

/**
 * @brief
 * One stream tick for the mic: fails requests that are late and answers the ones
 * the ring can serve.
 */
static
VOID
NTAPI
XusbAudioMicSlice(
    _In_ PXUSB_AUDIO Audio,
    _In_ ULONG Now)
{
    struct _URB_ISOCH_TRANSFER *Iso;
    WDFQUEUE Queue = NULL;
    WDFREQUEST Request;
    NTSTATUS Status;
    ULONG Packet;
    PURB Urb;
    KIRQL Irql;

    KeAcquireSpinLock(&Audio->Lock, &Irql);
    if (!Audio->MicBusy && Audio->MicQueue.Queue != NULL)
    {
        Queue = Audio->MicQueue.Queue;
        WdfObjectReference(Queue);
        Audio->MicBusy = TRUE;
    }
    KeReleaseSpinLock(&Audio->Lock, Irql);

    if (Queue == NULL)
        return;

    while (XusbQueueLockHead(&Audio->MicQueue, Queue, &Request, &Irql))
    {
        Urb = XusbAudioUrb(Request);
        Iso = &Urb->UrbIsochronousTransfer;

        if (Now > Iso->StartFrame)
        {
            Iso->ErrorCount = Iso->NumberOfPackets;
            Status = (NTSTATUS)USBD_STATUS_ISO_NA_LATE_USBPORT;
        }
        else if (XusbRingFetch(&Audio->Ring,
                               Iso->StartFrame - XUSB_AUDIO_MIC_LAG,
                               (USHORT)Iso->NumberOfPackets,
                               Iso->TransferBuffer))
        {
            for (Packet = 0; Packet < Iso->NumberOfPackets; Packet++)
            {
                Iso->IsoPacket[Packet].Offset = Packet * XUSB_AUDIO_MIC_PACKET;
                Iso->IsoPacket[Packet].Length = XUSB_AUDIO_MIC_PACKET;
                Iso->IsoPacket[Packet].Status = USBD_STATUS_SUCCESS;
            }

            Iso->ErrorCount = 0;
            Status = STATUS_SUCCESS;
        }
        else
        {
            XusbQueueRequeueHead(&Audio->MicQueue, Request, Irql);
            break;
        }

        Urb->UrbHeader.Status = Status;
        KeReleaseSpinLock(&Audio->MicQueue.Lock, Irql);
        WdfRequestComplete(Request, Status);
    }

    WdfObjectDereference(Queue);
    Audio->MicBusy = FALSE;
}

/* Headset state */

/**
 * @brief
 * Drops the audio child and the port. The streams stop with it.
 */
static
VOID
NTAPI
XusbAudioDestroyPdo(
    _In_ PXUSB_AUDIO Audio)
{
    UCHAR Port;
    KIRQL Irql;

    XusbWorkRemove(&Audio->Bus->Work, Audio, XUSB_AUDIO_WORK_STREAM);
    XusbAudioPipeStop(&Audio->Mic);

    if (Audio->Headphone.Pipe != NULL)
        XusbAbortPipe(Audio->Headphone.Pipe);

    XusbIndicate(Audio->Bus, Audio, XUSB_CHILD_AUDIO, FALSE);

    KeAcquireSpinLock(&XusbGlobals.Lock, &Irql);
    for (Port = 0; Port < XUSB_MAX_PORTS; Port++)
    {
        if (XusbGlobals.AudioPorts[Port] == Audio)
        {
            XusbGlobals.AudioPorts[Port] = NULL;
            break;
        }
    }
    KeReleaseSpinLock(&XusbGlobals.Lock, Irql);

    Audio->Creating = FALSE;
}

/**
 * @brief
 * Ends a pending disconnect: the child goes and the headset forgets its port.
 */
static
VOID
NTAPI
XusbAudioFinalize(
    _In_ PXUSB_AUDIO Audio)
{
    if (InterlockedExchange(&Audio->Disconnecting, 0) == 0)
        return;

    Audio->DisconnectFrame = 0;
    Audio->PendingType = 0xFF;
    XusbWorkRemove(&Audio->Bus->Work, Audio, XUSB_AUDIO_WORK_LINGER);
    Audio->Vport = XUSB_NO_PORT;
    XusbAudioDestroyPdo(Audio);
    Audio->Active = FALSE;
}

static
VOID
NTAPI
XusbAudioFinalizeOthers(
    _In_ PXUSB_AUDIO Audio)
{
    PXUSB_AUDIO Other;
    UCHAR Port;

    for (Port = 0; Port < XUSB_MAX_PORTS; Port++)
    {
        Other = XusbAudioByPort(Port);
        if (Other != NULL && Other != Audio)
            XusbAudioFinalize(Other);
    }
}

/**
 * @brief
 * Brings the audio child in line with the headset: announces it, starts a disconnect
 * or takes one back.
 */
static
VOID
NTAPI
XusbAudioUpdateState(
    _In_ PXUSB_AUDIO Audio)
{
    BOOLEAN Present = Audio->Present;
    BOOLEAN Active = Audio->Active;
    BOOLEAN Leaving = (Audio->Disconnecting == 1);
    NTSTATUS Status;

    if (!Present && Active && Leaving)
        return;

    if (Present ? (Active && !Leaving) : !Active)
        return;

    if (Audio->Creating)
        return;

    Audio->Creating = TRUE;

    if (!Present)
    {
        if (InterlockedExchange(&Audio->Disconnecting, 1) == 0)
        {
            Audio->DisconnectFrame = XusbAudioNow(Audio);
            if (XusbWorkAdd(&Audio->Bus->Work, Audio, XusbAudioWork, XUSB_AUDIO_WORK_LINGER, XUSB_AUDIO_PERIOD_LINGER))
            {
                if (Audio->MicStreaming)
                    XusbAudioMicSilence(Audio, Audio->DisconnectFrame);
                Audio->Vport = XUSB_NO_PORT;
            }
            else
            {
                XusbAudioFinalize(Audio);
            }
        }

        Audio->Creating = FALSE;
        return;
    }

    if (InterlockedExchange(&Audio->Disconnecting, 0) != 0)
    {
        XusbWorkRemove(&Audio->Bus->Work, Audio, XUSB_AUDIO_WORK_LINGER);
        Audio->DisconnectFrame = 0;
        Audio->Vport = XusbAudioClaimPort(Audio);
        XusbAudioWriteVport(Audio, Audio->Vport);
        Audio->Creating = FALSE;
        return;
    }

    XusbAudioFinalizeOthers(Audio);

    if (!XusbAudioSetVport(Audio))
    {
        Audio->Creating = FALSE;
        return;
    }

    /* On success the child create callback clears Creating */
    Status = XusbIndicate(Audio->Bus, Audio, XUSB_CHILD_AUDIO, TRUE);
    if (NT_ERROR(Status) || Status == STATUS_OBJECT_NAME_EXISTS)
        Audio->Creating = FALSE;
}

static
VOID
NTAPI
XusbAudioCheckBind(
    _In_ PXUSB_AUDIO Audio)
{
    if (Audio->Type == XUSB_HEADSET_CALL_BUTTON &&
        Audio->CallButton != NULL &&
        XusbHidButtonPressed(Audio->CallButton))
    {
        XusbHidPostButton(Audio->CallButton, FALSE);
    }

    if (!Audio->BindPressed)
        return;

    Audio->BindPressed = FALSE;
    XusbAudioFinalizeOthers(Audio);

    if (Audio->Active && Audio->Known)
    {
        Audio->Vport = XusbAudioClaimPort(Audio);
        XusbAudioDestroyPdo(Audio);
    }
}

/**
 * @brief
 * Asks for the headset's connection state and, while it has a child, its status.
 */
static
VOID
NTAPI
XusbAudioPoll(
    _In_ PXUSB_AUDIO Audio)
{
    BOOLEAN Wireless = Audio->Bus->WirelessFormat;
    XUSB_PACKET Packet;

    if (!XusbAudioCanSend(Audio))
        return;

    XusbFormatConnectionQuery(Wireless, &Packet);
    XusbAudioSend(Audio, &Packet);

    if (!Audio->Active || Audio->Disconnecting != 0)
        return;

    XusbFormatStatusQuery(Wireless, &Packet);
    XusbAudioSend(Audio, &Packet);
    XusbAudioWriteVport(Audio, Audio->Vport);
}

static
VOID
NTAPI
XusbAudioTypeChanged(
    _In_ PXUSB_AUDIO Audio)
{
    UCHAR Previous = Audio->Type;

    Audio->Type = Audio->PendingType;
    if (Audio->Type == Previous)
        return;

    if (Previous == XUSB_HEADSET_CALL_BUTTON)
    {
        XusbIndicate(Audio->Bus, Audio, XUSB_CHILD_CALL_BUTTON, FALSE);
    }
    else if (Audio->Type == XUSB_HEADSET_CALL_BUTTON)
    {
        XusbIndicate(Audio->Bus, Audio, XUSB_CHILD_CALL_BUTTON, TRUE);
        Audio->Known = TRUE;
        return;
    }

    Audio->Known = (Audio->Type != 0);
}

static
VOID
NTAPI
XusbAudioWork(
    _In_ PVOID Client,
    _In_ UCHAR Id)
{
    PXUSB_AUDIO Audio = Client;
    ULONG Now;

    switch (Id)
    {
        case XUSB_AUDIO_WORK_STATE:
            XusbAudioUpdateState(Audio);
            if (Audio->Disconnecting != 1)
                XusbAudioTypeChanged(Audio);
            break;

        case XUSB_AUDIO_WORK_STREAM:
            Now = XusbAudioNow(Audio);
            if (Audio->MicStreaming)
                XusbAudioMicSlice(Audio, Now);
            if (Audio->HpStreaming)
                XusbAudioHeadphoneSlice(Audio, Now);
            break;

        case XUSB_AUDIO_WORK_BIND:
            XusbAudioCheckBind(Audio);
            break;

        case XUSB_AUDIO_WORK_POLL:
            XusbAudioPoll(Audio);
            break;

        case XUSB_AUDIO_WORK_LINGER:
            if (Audio->Disconnecting == 0)
                break;

            Now = XusbAudioNow(Audio);
            if (Now - Audio->DisconnectFrame >= XUSB_AUDIO_LINGER_FRAMES)
                XusbAudioFinalize(Audio);
            else if (Audio->MicStreaming)
                XusbAudioMicSilence(Audio, Now);
            break;

        case XUSB_AUDIO_WORK_FORMAT:
            XusbWorkRemove(&Audio->Bus->Work, Audio, XUSB_AUDIO_WORK_FORMAT);
            XusbAudioSetMicFormat(Audio);
            break;
    }
}

/**
 * @brief
 * Status report from the headset, through its status pipe or the pad's IN pipe.
 */
VOID
NTAPI
XusbAudioStatusReport(
    _In_ PXUSB_AUDIO Audio,
    _In_reads_(XUSB_REPORT_MAX) const UCHAR *Report,
    _In_ SIZE_T Length)
{
    BOOLEAN Wireless = Audio->Bus->WirelessFormat;
    UCHAR Status[XUSB_AUDIO_STATUS_SIZE];
    struct _XUSB_HID *Button;
    BOOLEAN Pressed;
    BOOLEAN Headset;

    if (XusbDecodeHeadset(Wireless, Report, &Headset))
    {
        if (!Headset)
            Audio->Known = FALSE;
        Audio->Present = Headset;
        return;
    }

    if (!XusbDecodeAudioStatus(Wireless, Report, Length, Status))
        return;

    switch (Status[0])
    {
        case XUSB_STATUS_PRESENCE:
            Audio->Present = (Status[2] == 1);
            if (!Audio->Present)
                Audio->Known = FALSE;
            break;

        case XUSB_STATUS_BATTERY:
            Audio->BatteryLevel = Status[5];
            Audio->Known = TRUE;
            Audio->BatteryType = 0;

            if (Audio->Type != XUSB_HEADSET_CALL_BUTTON)
            {
                if (Status[2] != 0)
                    Audio->BindPressed = TRUE;
                break;
            }

            Button = Audio->CallButton;
            Pressed = (Status[2] != 0);
            if (Button != NULL && XusbHidButtonPressed(Button) != Pressed)
                XusbHidPostButton(Button, Pressed);
            break;

        case XUSB_STATUS_TYPE:
            Audio->PendingType = Status[2];
            break;

        case XUSB_STATUS_IGNORED:
        default:
            break;
    }
}

static
VOID
NTAPI
XusbAudioStatusRead(
    _In_ WDFUSBPIPE Pipe,
    _In_ WDFMEMORY Buffer,
    _In_ size_t NumBytesTransferred,
    _In_ WDFCONTEXT Context)
{
    UCHAR Report[XUSB_REPORT_MAX] = {0};
    PXUSB_AUDIO Audio = Context;
    size_t Size = 0;
    PVOID Data;

    UNREFERENCED_PARAMETER(Pipe);

    if (Audio == NULL)
        return;

    Data = WdfMemoryGetBuffer(Buffer, &Size);
    if (Data == NULL)
        return;

    RtlCopyMemory(Report, Data, min(min(Size, NumBytesTransferred), sizeof(Report)));
    XusbAudioStatusReport(Audio, Report, NumBytesTransferred);
}

/* URB side of the audio child */

static
NTSTATUS
NTAPI
XusbAudioSelectInterface(
    _In_ PXUSB_AUDIO Audio,
    _Inout_ PURB Urb)
{
    PUSBD_INTERFACE_INFORMATION Interface = &Urb->UrbSelectInterface.Interface;
    PXUSB_WORK Work = &Audio->Bus->Work;
    ULONG Now;

    if (Urb->UrbSelectInterface.ConfigurationHandle != XusbAudioConfigHandle(Audio))
        return STATUS_INVALID_HANDLE;

    Interface->NumberOfPipes = 0;

    if (Interface->InterfaceNumber == XUSB_AUDIO_MIC_INTERFACE)
    {
        if (Interface->AlternateSetting == 0)
        {
            if (!Audio->MicStreaming)
                return STATUS_SUCCESS;

            Audio->MicStreaming = FALSE;
            XusbAudioPipeStop(&Audio->Mic);
            Now = XusbAudioNow(Audio);
            Audio->MicFrame = Now;
            Audio->MicWriteFrame = Now;
            XusbQueuePurge(Audio, &Audio->MicQueue, STATUS_CANCELLED);
            XusbRingClear(&Audio->Ring);

            if (!Audio->HpStreaming)
                XusbWorkRemove(Work, Audio, XUSB_AUDIO_WORK_STREAM);
            return STATUS_SUCCESS;
        }

        if (Interface->AlternateSetting != 1)
            return STATUS_INVALID_PARAMETER;

        /* The class drivers on ReactOS read the endpoint from here too */
        Interface->NumberOfPipes = 1;
        Interface->Pipes[0].PipeHandle = XusbAudioPipeHandle(Audio, XUSB_AUDIO_MIC_PIPE);
        Interface->Pipes[0].EndpointAddress = XUSB_AUDIO_MIC_ENDPOINT;
        Interface->Pipes[0].MaximumPacketSize = XUSB_AUDIO_MIC_PACKET;
        Interface->Pipes[0].PipeType = UsbdPipeTypeIsochronous;
        Interface->Pipes[0].Interval = 1;

        if (Audio->MicStreaming)
            return STATUS_SUCCESS;

        XusbRingClear(&Audio->Ring);
        Now = XusbAudioNow(Audio);
        Audio->MicFrame = Now;
        Audio->MicWriteFrame = Now;

        if (!XusbAudioPipeStart(&Audio->Mic))
            return STATUS_DEVICE_NOT_READY;

        if (!Audio->HpStreaming &&
            !XusbWorkAdd(Work, Audio, XusbAudioWork, XUSB_AUDIO_WORK_STREAM, XUSB_AUDIO_PERIOD_STREAM))
        {
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        Audio->MicStreaming = TRUE;
        return STATUS_SUCCESS;
    }

    if (Interface->InterfaceNumber != XUSB_AUDIO_HEADPHONE_INTERFACE)
        return STATUS_INVALID_PARAMETER;

    if (Interface->AlternateSetting == 0)
    {
        if (!Audio->HpStreaming)
            return STATUS_SUCCESS;

        Audio->HpStreaming = FALSE;
        XusbAudioAbortHeadphone(Audio);

        if (!Audio->MicStreaming)
            XusbWorkRemove(Work, Audio, XUSB_AUDIO_WORK_STREAM);
        return STATUS_SUCCESS;
    }

    if (Interface->AlternateSetting != 1)
        return STATUS_INVALID_PARAMETER;

    Interface->NumberOfPipes = 1;
    Interface->Pipes[0].PipeHandle = XusbAudioPipeHandle(Audio, XUSB_AUDIO_HEADPHONE_PIPE);
    Interface->Pipes[0].EndpointAddress = XUSB_AUDIO_HEADPHONE_ENDPOINT;
    Interface->Pipes[0].MaximumPacketSize = XUSB_AUDIO_HEADPHONE_PACKET;
    Interface->Pipes[0].PipeType = UsbdPipeTypeIsochronous;
    Interface->Pipes[0].Interval = 1;

    if (Audio->HpStreaming)
        return STATUS_SUCCESS;

    Audio->HpFrame = 0;

    if (!Audio->MicStreaming &&
        !XusbWorkAdd(Work, Audio, XusbAudioWork, XUSB_AUDIO_WORK_STREAM, XUSB_AUDIO_PERIOD_STREAM))
    {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Audio->HpStreaming = TRUE;
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
XusbAudioAbort(
    _In_ PXUSB_AUDIO Audio,
    _Inout_ PURB Urb)
{
    USBD_PIPE_HANDLE Pipe = Urb->UrbPipeRequest.PipeHandle;
    ULONG Now;

    Urb->UrbHeader.Status = USBD_STATUS_SUCCESS;

    if (Pipe == XusbAudioPipeHandle(Audio, XUSB_AUDIO_MIC_PIPE))
    {
        Now = XusbAudioNow(Audio);
        Audio->MicFrame = Now;
        Audio->MicWriteFrame = Now;
        XusbQueuePurge(Audio, &Audio->MicQueue, STATUS_CANCELLED);
        XusbRingClear(&Audio->Ring);
        return STATUS_SUCCESS;
    }

    if (Pipe == XusbAudioPipeHandle(Audio, XUSB_AUDIO_HEADPHONE_PIPE))
    {
        XusbAudioAbortHeadphone(Audio);
        return STATUS_SUCCESS;
    }

    return STATUS_INVALID_PARAMETER;
}

static
NTSTATUS
NTAPI
XusbAudioIsoch(
    _In_ PXUSB_AUDIO Audio,
    _In_ WDFREQUEST Request,
    _Inout_ PURB Urb)
{
    struct _URB_ISOCH_TRANSFER *Iso = &Urb->UrbIsochronousTransfer;
    NTSTATUS Status;

    Urb->UrbHeader.Status = USBD_STATUS_INVALID_PARAMETER;
    if (Iso->TransferBuffer == NULL)
        return (NTSTATUS)USBD_STATUS_INVALID_PARAMETER;

    if (Iso->PipeHandle == XusbAudioPipeHandle(Audio, XUSB_AUDIO_HEADPHONE_PIPE))
        return XusbAudioHeadphoneTransfer(Audio, Request, Urb);

    if (Iso->PipeHandle != XusbAudioPipeHandle(Audio, XUSB_AUDIO_MIC_PIPE))
        return (NTSTATUS)USBD_STATUS_INVALID_PARAMETER;

    if (Iso->NumberOfPackets > (Iso->TransferBufferLength >> XUSB_AUDIO_FRAME_SHIFT_MIC))
        return (NTSTATUS)USBD_STATUS_INVALID_PARAMETER;

    if (!Audio->MicStreaming)
        return (NTSTATUS)USBD_STATUS_ISOCH_REQUEST_FAILED;

    Iso->StartFrame = Audio->MicFrame + XUSB_AUDIO_MIC_LAG;
    Audio->MicFrame += Iso->NumberOfPackets;

    Status = XusbQueueForward(Audio, &Audio->MicQueue, Request);
    if (Status == STATUS_CANCELLED)
        return STATUS_CANCELLED;

    if (NT_ERROR(Status))
        return STATUS_INSUFFICIENT_RESOURCES;

    return STATUS_PENDING;
}

static
NTSTATUS
NTAPI
XusbAudioGetDescriptor(
    _In_ PXUSB_AUDIO Audio,
    _Inout_ PURB Urb)
{
    struct _URB_CONTROL_DESCRIPTOR_REQUEST *Request = &Urb->UrbControlDescriptorRequest;
    PUCHAR Buffer = Request->TransferBuffer;
    ULONG Terminal;
    ULONG Copied;

    switch (Request->DescriptorType)
    {
        case USB_DEVICE_DESCRIPTOR_TYPE:
            if (Request->TransferBufferLength < sizeof(Audio->Descriptor))
                return STATUS_INVALID_PARAMETER;

            RtlCopyMemory(Buffer, &Audio->Descriptor, sizeof(Audio->Descriptor));
            return STATUS_SUCCESS;

        case USB_CONFIGURATION_DESCRIPTOR_TYPE:
            Copied = min(Request->TransferBufferLength, sizeof(XusbAudioConfiguration));
            Request->TransferBufferLength = Copied;
            RtlCopyMemory(Buffer, XusbAudioConfiguration, Copied);

            Terminal = Audio->Bus->Settings.AudioOutTerminalType;
            if (Terminal == 0)
                Terminal = XUSB_AUDIO_DEFAULT_TERMINAL;

            if (Copied > XUSB_AUDIO_TERMINAL_OFFSET)
                Buffer[XUSB_AUDIO_TERMINAL_OFFSET] = (UCHAR)Terminal;
            if (Copied > XUSB_AUDIO_TERMINAL_OFFSET + 1)
                Buffer[XUSB_AUDIO_TERMINAL_OFFSET + 1] = (UCHAR)(Terminal >> 8);
            return STATUS_SUCCESS;

        case USB_STRING_DESCRIPTOR_TYPE:
            if (Request->Index == 0)
            {
                if (Request->LanguageId != 0)
                    return STATUS_INVALID_PARAMETER;

                if (Request->TransferBufferLength >= sizeof(XusbAudioLanguages))
                    RtlCopyMemory(Buffer, XusbAudioLanguages, sizeof(XusbAudioLanguages));
                Request->TransferBufferLength = sizeof(XusbAudioLanguages);
                return STATUS_SUCCESS;
            }

            if (Request->Index != 1 || Request->TransferBufferLength < 2)
                return STATUS_INVALID_PARAMETER;

            Copied = min(Audio->NameBytes, Request->TransferBufferLength - 2);
            Buffer[0] = (UCHAR)(Audio->NameBytes + 2);
            Buffer[1] = USB_STRING_DESCRIPTOR_TYPE;
            if (Copied != 0)
                RtlCopyMemory(&Buffer[2], Audio->Name, Copied);
            Request->TransferBufferLength = Copied + 2;
            return STATUS_SUCCESS;

        default:
            return STATUS_INVALID_PARAMETER;
    }
}

/**
 * @brief
 * Feature unit requests for mute and volume of the headphone and mic paths.
 */
static
NTSTATUS
NTAPI
XusbAudioClassRequest(
    _In_ PXUSB_AUDIO Audio,
    _Inout_ PURB Urb)
{
    struct _URB_CONTROL_VENDOR_OR_CLASS_REQUEST *Request = &Urb->UrbControlVendorClassRequest;
    PXUSB_AUDIO_FEATURE Feature;
    PUCHAR Buffer = Request->TransferBuffer;
    UCHAR Control = (UCHAR)(Request->Value >> 8);
    UCHAR Unit = (UCHAR)(Request->Index >> 8);
    SHORT Volume;

    if (Buffer == NULL)
        return STATUS_INVALID_PARAMETER;

    if (Unit == XUSB_UNIT_HEADPHONE)
        Feature = &Audio->HpFeature;
    else if (Unit == XUSB_UNIT_MIC)
        Feature = &Audio->MicFeature;
    else
        return STATUS_INVALID_PARAMETER;

    if (Control == XUSB_CONTROL_MUTE && Request->TransferBufferLength == sizeof(Feature->Mute))
    {
        if (Request->Request == XUSB_SET_CUR)
            Feature->Mute = Buffer[0];
        else if (Request->Request == XUSB_GET_CUR)
            Buffer[0] = Feature->Mute;
        else
            return STATUS_INVALID_PARAMETER;

        return STATUS_SUCCESS;
    }

    if (Control != XUSB_CONTROL_VOLUME || Request->TransferBufferLength != sizeof(Feature->Volume))
        return STATUS_INVALID_PARAMETER;

    switch (Request->Request)
    {
        case XUSB_SET_CUR:
            Feature->Volume = (SHORT)(Buffer[0] | (Buffer[1] << 8));
            return STATUS_SUCCESS;

        case XUSB_GET_CUR:
            Volume = Feature->Volume;
            break;

        case XUSB_GET_MIN:
            Volume = XUSB_VOLUME_FLOOR;
            break;

        case XUSB_GET_MAX:
            Volume = 0;
            break;

        case XUSB_GET_RES:
            Volume = XUSB_VOLUME_STEP;
            break;

        default:
            return STATUS_INVALID_PARAMETER;
    }

    Buffer[0] = (UCHAR)Volume;
    Buffer[1] = (UCHAR)((USHORT)Volume >> 8);
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
XusbAudioDispatchUrb(
    _In_ PXUSB_AUDIO Audio,
    _In_ WDFREQUEST Request,
    _Inout_ PURB Urb)
{
    switch (Urb->UrbHeader.Function)
    {
        case URB_FUNCTION_SELECT_CONFIGURATION:
            Urb->UrbSelectConfiguration.ConfigurationHandle = XusbAudioConfigHandle(Audio);
            return STATUS_SUCCESS;

        case URB_FUNCTION_SELECT_INTERFACE:
            return XusbAudioSelectInterface(Audio, Urb);

        case URB_FUNCTION_ABORT_PIPE:
            return XusbAudioAbort(Audio, Urb);

        case URB_FUNCTION_ISOCH_TRANSFER:
            return XusbAudioIsoch(Audio, Request, Urb);

        case URB_FUNCTION_GET_DESCRIPTOR_FROM_DEVICE:
            return XusbAudioGetDescriptor(Audio, Urb);

        case URB_FUNCTION_CLASS_INTERFACE:
            return XusbAudioClassRequest(Audio, Urb);

        case URB_FUNCTION_SYNC_RESET_PIPE_AND_CLEAR_STALL:
            Urb->UrbHeader.Status = USBD_STATUS_SUCCESS;
            return STATUS_SUCCESS;

        default:
            return STATUS_INVALID_PARAMETER;
    }
}

static
PXUSB_AUDIO
NTAPI
XusbAudioFromQueue(
    _In_ WDFQUEUE Queue)
{
    WDFDEVICE Device = WdfIoQueueGetDevice(Queue);

    if (Device == NULL)
        return NULL;

    return XusbAudioPdoGet(Device)->Audio;
}

static
VOID
NTAPI
XusbAudioEvtIoInternal(
    _In_ WDFQUEUE Queue,
    _In_ WDFREQUEST Request,
    _In_ size_t OutputBufferLength,
    _In_ size_t InputBufferLength,
    _In_ ULONG IoControlCode)
{
    PXUSB_AUDIO Audio;
    NTSTATUS Status = STATUS_INVALID_PARAMETER;
    PURB Urb;

    UNREFERENCED_PARAMETER(OutputBufferLength);
    UNREFERENCED_PARAMETER(InputBufferLength);

    if (IoControlCode == IOCTL_INTERNAL_USB_SUBMIT_URB)
    {
        Audio = XusbAudioFromQueue(Queue);
        Urb = XusbAudioUrb(Request);
        if (Audio != NULL && Urb != NULL)
        {
            Status = XusbAudioDispatchUrb(Audio, Request, Urb);
            if (Status == STATUS_PENDING)
                return;
        }
    }

    WdfRequestComplete(Request, Status);
}

/**
 * @brief
 * Copies a METHOD_NEITHER KS property request into a system buffer laid out like a
 * buffered one: output first, the property after it at an 8 byte boundary.
 */
static
NTSTATUS
NTAPI
XusbAudioBufferProperty(
    _Inout_ PIRP Irp,
    _In_ PIO_STACK_LOCATION Stack,
    _In_ ULONG InputLength,
    _In_ ULONG OutputLength,
    _In_ ULONG Aligned)
{
    PUCHAR Buffer;
    ULONG Flags;

    if (Irp->AssociatedIrp.SystemBuffer != NULL)
        return STATUS_SUCCESS;

    if (InputLength < XUSB_KS_PROPERTY_SIZE || Aligned < OutputLength || InputLength + Aligned < Aligned)
        return STATUS_INVALID_BUFFER_SIZE;

    Flags = ((PXUSB_DRM_PROPERTY)Stack->Parameters.DeviceIoControl.Type3InputBuffer)->Flags;

    Buffer = ExAllocatePoolWithQuotaTag((POOL_TYPE)(NonPagedPoolNx | POOL_QUOTA_FAIL_INSTEAD_OF_RAISE),
                                        InputLength + Aligned,
                                        XUSB_DRM_TAG);
    Irp->AssociatedIrp.SystemBuffer = Buffer;
    if (Buffer == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Irp->Flags |= IRP_BUFFERED_IO | IRP_DEALLOCATE_BUFFER;
    RtlCopyMemory(Buffer + Aligned, Stack->Parameters.DeviceIoControl.Type3InputBuffer, InputLength);
    ((PXUSB_DRM_PROPERTY)(Buffer + Aligned))->Flags = Flags;

    if (Flags != XUSB_KS_PROPERTY_SET)
        return STATUS_NOT_IMPLEMENTED;

    if (OutputLength != 0)
        RtlCopyMemory(Buffer, Irp->UserBuffer, OutputLength);

    return STATUS_SUCCESS;
}

/**
 * @brief
 * Passes the DRM content ID of a stream on to the USB stack below the bus device.
 */
static
NTSTATUS
NTAPI
XusbAudioSetContentId(
    _In_ PXUSB_AUDIO Audio,
    _In_ WDFREQUEST Request)
{
    PXUSB_DRM_PROPERTY Property;
    PIO_STACK_LOCATION Stack;
    PDEVICE_OBJECT Below;
    ULONG InputLength;
    ULONG OutputLength;
    ULONG Aligned;
    NTSTATUS Status;
    PIRP Irp;

    Below = WdfDeviceWdmGetAttachedDevice(Audio->Bus->Device);
    if (Below == NULL)
        return STATUS_INVALID_PARAMETER;

    Irp = WdfRequestWdmGetIrp(Request);
    if (Irp == NULL)
        return STATUS_INVALID_PARAMETER;

    if (Irp->RequestorMode != KernelMode)
        return STATUS_INVALID_DEVICE_REQUEST;

    Stack = IoGetCurrentIrpStackLocation(Irp);
    OutputLength = Stack->Parameters.DeviceIoControl.OutputBufferLength;
    InputLength = Stack->Parameters.DeviceIoControl.InputBufferLength;
    Aligned = (OutputLength + 7) & ~7UL;

    if (InputLength < XUSB_DRM_PROPERTY_SIZE || OutputLength < XUSB_DRM_OUTPUT_MINIMUM)
        return STATUS_BUFFER_TOO_SMALL;

    Status = XusbAudioBufferProperty(Irp, Stack, InputLength, OutputLength, Aligned);
    if (NT_ERROR(Status))
        return Status;

    Property = (PXUSB_DRM_PROPERTY)((PUCHAR)Irp->AssociatedIrp.SystemBuffer + Aligned);
    if (!IsEqualGUID(&Property->Set, &XusbDrmAudioStream))
        return STATUS_PROPSET_NOT_FOUND;

    if (Property->Id != 0)
        return STATUS_NOT_FOUND;

    return Property->ForwardToDeviceObject(*(PULONG)Irp->AssociatedIrp.SystemBuffer, Below, Property->Context);
}

static
VOID
NTAPI
XusbAudioEvtIoDeviceControl(
    _In_ WDFQUEUE Queue,
    _In_ WDFREQUEST Request,
    _In_ size_t OutputBufferLength,
    _In_ size_t InputBufferLength,
    _In_ ULONG IoControlCode)
{
    PXUSB_AUDIO Audio = XusbAudioFromQueue(Queue);
    NTSTATUS Status = STATUS_INVALID_PARAMETER;

    UNREFERENCED_PARAMETER(OutputBufferLength);
    UNREFERENCED_PARAMETER(InputBufferLength);

    if (IoControlCode == XUSB_IOCTL_KS_PROPERTY && Audio != NULL)
        Status = XusbAudioSetContentId(Audio, Request);

    WdfRequestComplete(Request, Status);
}

static
VOID
NTAPI
XusbAudioEvtIoRead(
    _In_ WDFQUEUE Queue,
    _In_ WDFREQUEST Request,
    _In_ size_t Length)
{
    UNREFERENCED_PARAMETER(Queue);
    UNREFERENCED_PARAMETER(Length);
    WdfRequestComplete(Request, STATUS_INVALID_PARAMETER);
}

static
VOID
NTAPI
XusbAudioEvtIoWrite(
    _In_ WDFQUEUE Queue,
    _In_ WDFREQUEST Request,
    _In_ size_t Length)
{
    UNREFERENCED_PARAMETER(Queue);
    UNREFERENCED_PARAMETER(Length);
    WdfRequestComplete(Request, STATUS_INVALID_PARAMETER);
}

/* The audio child */

NTSTATUS
NTAPI
XusbAudioContainer(
    _In_ PXUSB_AUDIO Audio,
    _Out_ GUID *Container)
{
    UCHAR Blob[2];

    Blob[0] = Audio->Slot;
    Blob[1] = Audio->Type;
    XusbNameGuid(&XusbAudioNamespace, Blob, sizeof(Blob), Container);
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Keeps "Headset (product)" as string descriptor 1. The first name sticks.
 */
static
NTSTATUS
NTAPI
XusbAudioSetName(
    _In_ PXUSB_AUDIO Audio,
    _In_ PCUNICODE_STRING Name)
{
    if (Audio->Name != NULL)
        return STATUS_SUCCESS;

    Audio->Name = ExAllocatePoolZero(NonPagedPoolNx, Name->Length + sizeof(WCHAR), XUSB_AUDIO_TAG);
    if (Audio->Name == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlCopyMemory(Audio->Name, Name->Buffer, Name->Length);
    Audio->NameBytes = Name->Length;
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
XusbAudioAddId(
    _In_ PWDFDEVICE_INIT ChildInit,
    _In_ PCWSTR Text,
    _In_ BOOLEAN Compatible)
{
    UNICODE_STRING Id;

    RtlInitUnicodeString(&Id, Text);
    if (Compatible)
        return WdfPdoInitAddCompatibleID(ChildInit, &Id);

    return WdfPdoInitAddHardwareID(ChildInit, &Id);
}

static
NTSTATUS
NTAPI
XusbAudioCreateQueue(
    _In_ PXUSB_AUDIO Audio,
    _In_ WDFDEVICE Device,
    _In_ PXUSB_AUDIO_QUEUE Slot)
{
    WDF_OBJECT_ATTRIBUTES Attributes;
    WDF_IO_QUEUE_CONFIG Config;
    PXUSB_AUDIO_QUEUE_OWNER Owner;
    WDFQUEUE Queue;
    NTSTATUS Status;

    WDF_IO_QUEUE_CONFIG_INIT(&Config, WdfIoQueueDispatchManual);
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, XUSB_AUDIO_QUEUE_OWNER);
    Attributes.EvtCleanupCallback = XusbAudioQueueCleanup;

    Status = WdfIoQueueCreate(Device, &Config, &Attributes, &Queue);
    if (NT_ERROR(Status))
        return Status;

    Owner = XusbAudioQueueOwnerGet(Queue);
    Owner->Audio = Audio;
    Owner->Slot = Slot;
    Slot->Queue = Queue;
    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
XusbAudioFinishPdo(
    _In_ PXUSB_AUDIO Audio,
    _In_ WDFDEVICE Device)
{
    WDF_QUERY_INTERFACE_CONFIG Query;
    WDF_IO_QUEUE_CONFIG Config;
    NTSTATUS Status;
    KIRQL Irql;

    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&Config, WdfIoQueueDispatchParallel);
    Config.EvtIoRead = XusbAudioEvtIoRead;
    Config.EvtIoWrite = XusbAudioEvtIoWrite;
    Config.EvtIoDeviceControl = XusbAudioEvtIoDeviceControl;
    Config.EvtIoInternalDeviceControl = XusbAudioEvtIoInternal;

    Status = WdfIoQueueCreate(Device, &Config, WDF_NO_OBJECT_ATTRIBUTES, WDF_NO_HANDLE);
    if (NT_ERROR(Status))
        return Status;

    /* The audio class driver asks for the bus interface; the real one answers */
    WDF_QUERY_INTERFACE_CONFIG_INIT(&Query, NULL, &XusbAudioUsbdi, NULL);
    Query.SendQueryToParentStack = TRUE;
    Status = WdfDeviceAddQueryInterface(Device, &Query);
    if (NT_ERROR(Status))
        return Status;

    if (NT_ERROR(XusbAudioCreateQueue(Audio, Device, &Audio->MicQueue)) ||
        NT_ERROR(XusbAudioCreateQueue(Audio, Device, &Audio->HpQueue)) ||
        NT_ERROR(XusbAudioCreateQueue(Audio, Device, &Audio->HpDoneQueue)))
    {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    KeAcquireSpinLock(&Audio->Lock, &Irql);
    Audio->Device = Device;
    Audio->Active = TRUE;
    Audio->QueuesValid = TRUE;
    KeReleaseSpinLock(&Audio->Lock, Irql);

    return STATUS_SUCCESS;
}

static
VOID
NTAPI
XusbAudioPdoCleanup(
    _In_ WDFOBJECT Object)
{
    PXUSB_AUDIO_PDO Context = XusbAudioPdoGet((WDFDEVICE)Object);
    PXUSB_AUDIO Audio = Context->Audio;
    KIRQL Irql;

    if (Audio == NULL)
        return;

    KeAcquireSpinLock(&Audio->Lock, &Irql);
    Audio->QueuesValid = FALSE;
    Audio->Active = FALSE;
    Audio->MicQueue.Queue = NULL;
    Audio->HpQueue.Queue = NULL;
    Audio->HpDoneQueue.Queue = NULL;
    KeReleaseSpinLock(&Audio->Lock, Irql);

    /* Stopping pipes needs PASSIVE_LEVEL, so this runs outside the lock */
    XusbAudioFinalize(Audio);

    Audio->Device = NULL;
    Audio->Creating = FALSE;
    Context->Audio = NULL;
}

/**
 * @brief
 * Builds the emulated USB audio device of a headset. The in box audio class driver
 * binds to it through the USB\Class_01 compatible IDs.
 */
static
NTSTATUS
NTAPI
XusbAudioBuildPdo(
    _In_ PXUSB_AUDIO Audio,
    _Inout_ PWDFDEVICE_INIT ChildInit,
    _In_ const GUID *Container)
{
    PXUSB_BUS Bus = Audio->Bus;
    WDF_OBJECT_ATTRIBUTES Attributes;
    UNICODE_STRING Location;
    UNICODE_STRING Text;
    WCHAR Buffer[256];
    WCHAR Where[32];
    WDFDEVICE Device;
    NTSTATUS Status;

    if (Audio->Device != NULL)
        return STATUS_INTERNAL_ERROR;

    WdfDeviceInitSetDeviceType(ChildInit, FILE_DEVICE_UNKNOWN);
    WdfDeviceInitSetCharacteristics(ChildInit, FILE_AUTOGENERATED_DEVICE_NAME | FILE_DEVICE_SECURE_OPEN, FALSE);
    WdfDeviceInitSetExclusive(ChildInit, FALSE);

    Status = RtlStringCchPrintfW(Buffer, 32, L"USB\\VID_%04X&PID_%04X&%s_%02X",
                                 Bus->Descriptor.idVendor, Bus->Descriptor.idProduct, L"IA", Audio->Slot);
    if (NT_ERROR(Status))
        return Status;

    RtlInitUnicodeString(&Text, Buffer);
    Status = WdfPdoInitAssignDeviceID(ChildInit, &Text);
    if (NT_ERROR(Status))
        return Status;

    Status = WdfPdoInitAddHardwareID(ChildInit, &Text);
    if (NT_ERROR(Status))
        return Status;

    Status = RtlStringCchPrintfW(Buffer, 32, L"XUSB\\Audio\\Type_%02X",
                                 (Audio->Type == 0xFF) ? 0 : Audio->Type);
    if (NT_ERROR(Status))
        return Status;

    Status = XusbAudioAddId(ChildInit, Buffer, FALSE);
    if (NT_ERROR(Status))
        return Status;

    Status = XusbAudioAddId(ChildInit, L"XUSB\\Audio", FALSE);
    if (NT_ERROR(Status))
        return Status;

    Status = XusbAudioAddId(ChildInit, L"XUSB", FALSE);
    if (NT_ERROR(Status))
        return Status;

    Status = XusbAudioAddId(ChildInit, L"USB\\XUSB_AUDIO_DEVICE", TRUE);
    if (NT_ERROR(Status))
        return Status;

    Status = XusbAudioAddId(ChildInit, L"USB\\Class_01&Subclass_01&Prot_00", TRUE);
    if (NT_ERROR(Status))
        return Status;

    Status = XusbAudioAddId(ChildInit, L"USB\\Class_01&Subclass_01", TRUE);
    if (NT_ERROR(Status))
        return Status;

    Status = XusbAudioAddId(ChildInit, L"USB\\Class_01", TRUE);
    if (NT_ERROR(Status))
        return Status;

    Status = RtlStringCchPrintfW(Buffer, 8, L"%02X", Audio->Slot);
    if (NT_ERROR(Status))
        return Status;

    RtlInitUnicodeString(&Text, Buffer);
    Status = WdfPdoInitAssignInstanceID(ChildInit, &Text);
    if (NT_ERROR(Status))
        return Status;

    if (NT_ERROR(XusbFormatGuid(Container, Buffer, RTL_NUMBER_OF(Buffer))))
        return STATUS_INTERNAL_ERROR;

    RtlInitUnicodeString(&Text, Buffer);
    Status = WdfPdoInitAssignContainerID(ChildInit, &Text);
    if (NT_ERROR(Status))
        return Status;

    Status = RtlStringCchPrintfW(Buffer, RTL_NUMBER_OF(Buffer), L"%s (%s)", L"Headset", XusbBaseName(Bus));
    if (NT_ERROR(Status))
        return Status;

    RtlInitUnicodeString(&Text, Buffer);
    Status = XusbAudioSetName(Audio, &Text);
    if (NT_ERROR(Status))
        return Status;

    Status = RtlStringCchPrintfW(Where, RTL_NUMBER_OF(Where), L"XBOX_360_DEVICE_%02X:%02X",
                                 XusbBusIndex(Bus), Audio->Slot);
    if (NT_ERROR(Status))
        return Status;

    RtlInitUnicodeString(&Location, Where);
    Status = WdfPdoInitAddDeviceText(ChildInit, &Text, &Location, 0x409);
    if (NT_ERROR(Status))
        return Status;

    WdfPdoInitSetDefaultLocale(ChildInit, 0x409);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attributes, XUSB_AUDIO_PDO);
    Attributes.EvtCleanupCallback = XusbAudioPdoCleanup;

    Status = WdfDeviceCreate(&ChildInit, &Attributes, &Device);
    if (NT_ERROR(Status))
        return Status;

    XusbAudioPdoGet(Device)->Audio = Audio;
    return XusbAudioFinishPdo(Audio, Device);
}

/**
 * @brief
 * Child list callback for the audio child. The headset may announce again afterwards,
 * whatever the outcome.
 */
NTSTATUS
NTAPI
XusbAudioCreatePdo(
    _In_ PXUSB_AUDIO Audio,
    _Inout_ PWDFDEVICE_INIT ChildInit)
{
    GUID Container;
    NTSTATUS Status;

    Status = XusbAudioContainer(Audio, &Container);
    if (!NT_ERROR(Status))
        Status = XusbAudioBuildPdo(Audio, ChildInit, &Container);

    Audio->Creating = FALSE;
    return Status;
}

/* Lifetime */

static
NTSTATUS
NTAPI
XusbAudioOpenPipes(
    _In_ PXUSB_AUDIO Audio,
    _In_ USHORT Descriptor)
{
    PXUSB_BUS Bus = Audio->Bus;
    WDF_USB_CONTINUOUS_READER_CONFIG Reader;
    WDF_USB_PIPE_INFORMATION MicInfo;
    WDF_USB_PIPE_INFORMATION StatusInfo;
    WDF_USB_PIPE_INFORMATION Info;
    WDFUSBPIPE Headphone;
    WDFUSBPIPE Control;
    NTSTATUS Status;
    UCHAR Number = Audio->InterfaceNumber;

    Audio->Mic.Pipe = XusbOpenPipe(Bus, Number, XusbFindEndpoint(Bus, Descriptor, TRUE, XUSB_AUDIO_KIND_DATA), &MicInfo);
    Headphone = XusbOpenPipe(Bus, Number, XusbFindEndpoint(Bus, Descriptor, FALSE, XUSB_AUDIO_KIND_DATA), &Info);
    Audio->Status.Pipe = XusbOpenPipe(Bus, Number, XusbFindEndpoint(Bus, Descriptor, TRUE, XUSB_AUDIO_KIND_CONTROL), &StatusInfo);
    Control = XusbOpenPipe(Bus, Number, XusbFindEndpoint(Bus, Descriptor, FALSE, XUSB_AUDIO_KIND_CONTROL), &Info);

    if (Audio->Mic.Pipe == NULL || Headphone == NULL)
        return STATUS_DEVICE_CONFIGURATION_ERROR;

    if (Audio->Status.Pipe != NULL)
    {
        WDF_USB_CONTINUOUS_READER_CONFIG_INIT(&Reader, XusbAudioStatusRead, Audio, StatusInfo.MaximumPacketSize);
        Status = WdfUsbTargetPipeConfigContinuousReader(Audio->Status.Pipe, &Reader);
        if (NT_ERROR(Status))
            return Status;
    }

    WDF_USB_CONTINUOUS_READER_CONFIG_INIT(&Reader, XusbAudioMicRead, Audio, XUSB_AUDIO_MIC_REPORT);
    Status = WdfUsbTargetPipeConfigContinuousReader(Audio->Mic.Pipe, &Reader);
    if (NT_ERROR(Status))
        return Status;

    Status = XusbWriterCreate(&Audio->Headphone, Headphone, XUSB_AUDIO_HEADPHONE_WRITES);
    if (NT_ERROR(Status))
        return Status;

    if (Control != NULL)
    {
        Status = XusbWriterCreate(&Audio->Control, Control, XUSB_AUDIO_CONTROL_WRITES);
        if (NT_ERROR(Status))
            return Status;

        Audio->HasControl = TRUE;
    }

    return STATUS_SUCCESS;
}

/**
 * @brief
 * Creates the object of one headset interface. Up to four per bus, one per pad index.
 */
NTSTATUS
NTAPI
XusbCreateAudio(
    _In_ PXUSB_BUS Bus,
    _In_ USHORT InterfaceOffset)
{
    PUCHAR Config = (PUCHAR)Bus->Config;
    PXUSB_AUDIO Audio;
    PXUSB_PAD Pad;
    USHORT Descriptor;
    NTSTATUS Status;

    PAGED_CODE();

    if (Bus->AudioCount >= XUSB_MAX_PADS)
        return STATUS_INSUFFICIENT_RESOURCES;

    if (InterfaceOffset + sizeof(USB_INTERFACE_DESCRIPTOR) > Bus->ConfigLength)
        return STATUS_DEVICE_CONFIGURATION_ERROR;

    Audio = ExAllocatePoolZero(NonPagedPoolNx, sizeof(*Audio), XUSB_AUDIO_TAG);
    if (Audio == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Audio->Slot = XusbAllocateSlot();
    if (Audio->Slot == XUSB_NO_SLOT)
    {
        ExFreePoolWithTag(Audio, XUSB_AUDIO_TAG);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Audio->Bus = Bus;
    Audio->Index = Bus->AudioCount;
    Audio->InterfaceNumber = ((PUSB_INTERFACE_DESCRIPTOR)&Config[InterfaceOffset])->bInterfaceNumber;
    KeInitializeSpinLock(&Audio->Lock);
    KeInitializeSpinLock(&Audio->MicQueue.Lock);
    KeInitializeSpinLock(&Audio->HpQueue.Lock);
    KeInitializeSpinLock(&Audio->HpDoneQueue.Lock);
    KeInitializeSpinLock(&Audio->Ring.Lock);

    if (Bus->Kind == XUSB_BUS_WIRED)
    {
        Pad = XusbAudioPad(Audio);
        if (Pad != NULL && Pad->Controller.Exists)
            Pad->Controller.Voice = TRUE;
    }

    Audio->Type = 0xFF;
    Audio->PendingType = 0xFF;
    Audio->BatteryType = 3;
    Audio->BatteryLevel = 3;
    Audio->Vport = XUSB_NO_PORT;
    Audio->FreeSamples = XUSB_AUDIO_ENCODE_SAMPLES;
    XusbG726Reset(&Audio->Decoder);
    XusbG726Reset(&Audio->Encoder);

    Audio->Descriptor = Bus->Descriptor;
    Audio->Descriptor.iManufacturer = 0;
    Audio->Descriptor.iProduct = 1;
    Audio->Descriptor.iSerialNumber = 0;
    Audio->Descriptor.bNumConfigurations = 1;

    Audio->Ring.Data = ExAllocatePoolZero(NonPagedPoolNx, XUSB_RING_SIZE, XUSB_AUDIO_TAG);
    if (Audio->Ring.Data == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Fail;
    }
    Audio->Ring.Empty = TRUE;

    Descriptor = XusbFindXusbDescriptor(Bus, InterfaceOffset);
    if (Descriptor == 0)
    {
        Status = STATUS_DEVICE_CONFIGURATION_ERROR;
        goto Fail;
    }

    Status = XusbAudioOpenPipes(Audio, Descriptor);
    if (NT_ERROR(Status))
        goto Fail;

    Audio->CallButton = XusbHidCreateCallButton(Audio);
    if (Audio->CallButton == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Fail;
    }

    Bus->Audio[Bus->AudioCount++] = Audio;
    return STATUS_SUCCESS;

Fail:
    DPRINT1("xusb22: headset on interface %u failed 0x%08lx\n", Audio->InterfaceNumber, Status);
    if (Audio->Ring.Data != NULL)
        ExFreePoolWithTag(Audio->Ring.Data, XUSB_AUDIO_TAG);
    XusbFreeSlot(Audio->Slot);
    ExFreePoolWithTag(Audio, XUSB_AUDIO_TAG);
    return Status;
}

/**
 * @brief
 * Frees a headset once the bus and its children are gone.
 */
VOID
NTAPI
XusbDestroyAudio(
    _In_ PXUSB_AUDIO Audio)
{
    UCHAR Port;
    KIRQL Irql;

    KeAcquireSpinLock(&XusbGlobals.Lock, &Irql);
    for (Port = 0; Port < XUSB_MAX_PORTS; Port++)
    {
        if (XusbGlobals.AudioPorts[Port] == Audio)
            XusbGlobals.AudioPorts[Port] = NULL;
    }
    KeReleaseSpinLock(&XusbGlobals.Lock, Irql);

    if (Audio->CallButton != NULL)
        XusbHidRelease(Audio->CallButton);

    if (Audio->Name != NULL)
        ExFreePoolWithTag(Audio->Name, XUSB_AUDIO_TAG);

    if (Audio->Ring.Data != NULL)
        ExFreePoolWithTag(Audio->Ring.Data, XUSB_AUDIO_TAG);

    XusbFreeSlot(Audio->Slot);
    ExFreePoolWithTag(Audio, XUSB_AUDIO_TAG);
}

/**
 * @brief
 * Starts the headset's state, bind and connection work and its status pipe once the
 * bus has all its children.
 */
VOID
NTAPI
XusbAudioStart(
    _In_ PXUSB_AUDIO Audio)
{
    PXUSB_WORK Work = &Audio->Bus->Work;

    XusbWorkAdd(Work, Audio, XusbAudioWork, XUSB_AUDIO_WORK_STATE, XUSB_AUDIO_PERIOD_STATE);
    XusbWorkAdd(Work, Audio, XusbAudioWork, XUSB_AUDIO_WORK_BIND, XUSB_AUDIO_PERIOD_BIND);
    XusbWorkAdd(Work, Audio, XusbAudioWork, XUSB_AUDIO_WORK_POLL, XUSB_AUDIO_PERIOD_POLL);

    if (Audio->Status.Pipe != NULL)
        XusbAudioPipeStart(&Audio->Status);
}

VOID
NTAPI
XusbAudioD0Entry(
    _In_ PXUSB_AUDIO Audio)
{
    PXUSB_BUS Bus = Audio->Bus;

    XusbAudioPipeResume(&Audio->Mic);
    XusbAudioPipeResume(&Audio->Status);

    /* A wired headset gets its format a second after power up */
    if (Bus->Kind != XUSB_BUS_WIRED ||
        !XusbWorkAdd(&Bus->Work, Audio, XusbAudioWork, XUSB_AUDIO_WORK_FORMAT, XUSB_AUDIO_PERIOD_FORMAT))
    {
        XusbAudioSetMicFormat(Audio);
    }
}

VOID
NTAPI
XusbAudioD0Exit(
    _In_ PXUSB_AUDIO Audio)
{
    XusbWorkRemove(&Audio->Bus->Work, Audio, XUSB_AUDIO_WORK_FORMAT);
    XusbAudioPipeSuspend(&Audio->Mic);
    XusbAudioPipeSuspend(&Audio->Status);
}

VOID
NTAPI
XusbAudioSurpriseRemoval(
    _In_ PXUSB_AUDIO Audio)
{
    PXUSB_WORK Work = &Audio->Bus->Work;

    InterlockedExchange(&Audio->Disconnecting, 1);
    XusbAudioFinalize(Audio);

    XusbAudioPipeStop(&Audio->Mic);
    XusbAudioPipeStop(&Audio->Status);

    XusbWorkRemove(Work, Audio, XUSB_AUDIO_WORK_STREAM);
    XusbWorkRemove(Work, Audio, XUSB_AUDIO_WORK_STATE);
    XusbWorkRemove(Work, Audio, XUSB_AUDIO_WORK_BIND);
    XusbWorkRemove(Work, Audio, XUSB_AUDIO_WORK_POLL);
    XusbWorkRemove(Work, Audio, XUSB_AUDIO_WORK_FORMAT);

    XusbIndicate(Audio->Bus, Audio, XUSB_CHILD_CALL_BUTTON, FALSE);
}
