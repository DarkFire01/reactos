/*
 * PROJECT:     ReactOS Qualcomm KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Definitions shared by the USB device network debug transport
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define _KDNET_EXTENSION_MACROS_
#include <ntifs.h>
#include <arc/arc.h>
#include <kdnetshareddata.h>
#include <kdnetextensibility.h>

/* USB controller families an OEM data block can ask for */
#define KD5143_CONTROLLER_CHIPIDEA          1
#define KD5143_CONTROLLER_CHIPIDEA_BOUNCE   3
#define KD5143_CONTROLLER_SYNOPSYS          4
#define KD5143_CONTROLLER_SYNOPSYS_BOUNCE   5

/* Descriptor vendor value that marks a device the HAL could not set up */
#define KD5143_VENDOR_ABSENT                0xFFFD

/* Transfer buffers, the first serves the control endpoint */
#define KD5143_BUFFER_COUNT                 28
#define KD5143_BUFFER_BYTES                 0x4000
#define KD5143_TX_BUFFERS                   13
#define KD5143_RX_BUFFERS                   14

/* Most Ethernet frames packed into one transfer, and the largest frame */
#define KD5143_PACKETS_PER_BUFFER           16
#define KD5143_MAX_FRAME                    1514

/* Room an aggregated transfer must keep to take one more frame */
#define KD5143_AGGREGATE_ROOM               0x5F0

/* Physical endpoints the controller keeps a ring for */
#define KD5143_ENDPOINTS                    8
#define KD5143_RING_TRBS                    256

/* Bus speeds as the class layer counts them */
#define KD5143_SPEED_UNKNOWN                0
#define KD5143_SPEED_LOW                    1
#define KD5143_SPEED_FULL                   2
#define KD5143_SPEED_HIGH                   3
#define KD5143_SPEED_SUPER                  4

/* What the controller reports to the class layer */
typedef enum _KD5143_EVENT_TYPE
{
    Kd5143EventNone = 0,
    Kd5143EventSetup = 1,
    Kd5143EventOutDone = 2,
    Kd5143EventInDone = 3,
    Kd5143EventReset = 4,
    Kd5143EventDetach = 5,
    Kd5143EventAttach = 6,
    Kd5143EventSpeed = 9,
    Kd5143EventLinkDown = 10,
    Kd5143EventLinkUp = 11
} KD5143_EVENT_TYPE;

typedef struct _KD5143_EVENT
{
    KD5143_EVENT_TYPE Type;

    /* Bytes moved, or the bus speed of a speed event */
    ULONG Length;

    /* 1 when the transfer finished, 2 when it was taken back */
    ULONG Status;
    UCHAR Endpoint;
    BOOLEAN In;
    PUCHAR Buffer;
    UCHAR Setup[8];
} KD5143_EVENT, *PKD5143_EVENT;

/* One TRB as the controller reads it */
typedef struct _KD5143_TRB
{
    ULONG BufferLow;
    ULONG BufferHigh;
    ULONG Size;
    ULONG Control;
} KD5143_TRB, *PKD5143_TRB;

/* The block the controller does DMA into, kept in the hardware context */
typedef struct _KD5143_DMA
{
    ULONG Events[1024];
    KD5143_TRB Rings[KD5143_ENDPOINTS][KD5143_RING_TRBS];
    UCHAR Buffers[KD5143_BUFFER_COUNT][KD5143_BUFFER_BYTES];
    UCHAR Setup[PAGE_SIZE];
} KD5143_DMA, *PKD5143_DMA;

/* dwc3.c */
NTSTATUS
NTAPI
Kd5143DwcInitializeLibrary(
    _In_opt_ PCHAR LoaderOptions);

NTSTATUS
NTAPI
Kd5143DwcStart(
    _In_ struct _DEBUG_DEVICE_DESCRIPTOR *Device,
    _In_ PKD5143_DMA Dma);

NTSTATUS
NTAPI
Kd5143DwcStop(VOID);

NTSTATUS
NTAPI
Kd5143DwcPoll(
    _Out_ PKD5143_EVENT Event);

NTSTATUS
NTAPI
Kd5143DwcConfigureEndpoints(
    _In_reads_bytes_(Length) const UCHAR *Configuration,
    _In_ ULONG Length);

NTSTATUS
NTAPI
Kd5143DwcTransfer(
    _In_ UCHAR Endpoint,
    _In_ BOOLEAN In,
    _In_ PUCHAR Buffer,
    _In_ ULONG Length);

NTSTATUS
NTAPI
Kd5143DwcSetStall(
    _In_ UCHAR Endpoint,
    _In_ BOOLEAN In,
    _In_ BOOLEAN Stall);

BOOLEAN
NTAPI
Kd5143DwcIsStalled(
    _In_ UCHAR Endpoint,
    _In_ BOOLEAN In);

USHORT
NTAPI
Kd5143DwcMaxPacket(
    _In_ ULONG BusSpeed,
    _In_ UCHAR Type);

/* power.c */
NTSTATUS
NTAPI
Kd5143PowerUp(
    _In_opt_ PCHAR LoaderOptions);

/* usbfn.c */
NTSTATUS
NTAPI
Kd5143UsbFnInitializeLibrary(
    _In_opt_ PCHAR LoaderOptions,
    _Inout_ struct _DEBUG_DEVICE_DESCRIPTOR *Device);

ULONG
NTAPI
Kd5143GetHardwareContextSize(
    _In_ struct _DEBUG_DEVICE_DESCRIPTOR *Device);

NTSTATUS
NTAPI
Kd5143InitializeController(
    _In_ PKDNET_SHARED_DATA KdNet,
    _In_ BOOLEAN Bounce);

VOID
NTAPI
Kd5143ShutdownController(
    _In_ PVOID Adapter);

NTSTATUS
NTAPI
Kd5143GetTxPacket(
    _In_ PVOID Adapter,
    _Out_ PULONG Handle);

NTSTATUS
NTAPI
Kd5143SendTxPacket(
    _In_ PVOID Adapter,
    _In_ ULONG Handle,
    _In_ ULONG Length);

NTSTATUS
NTAPI
Kd5143GetRxPacket(
    _In_ PVOID Adapter,
    _Out_ PULONG Handle,
    _Out_ PVOID *Packet,
    _Out_ PULONG Length);

VOID
NTAPI
Kd5143ReleaseRxPacket(
    _In_ PVOID Adapter,
    _In_ ULONG Handle);

PVOID
NTAPI
Kd5143GetPacketAddress(
    _In_ PVOID Adapter,
    _In_ ULONG Handle);

ULONG
NTAPI
Kd5143GetPacketLength(
    _In_ PVOID Adapter,
    _In_ ULONG Handle);

/* Finds an option in the boot options and returns what follows its name */
PCSTR
NTAPI
Kd5143FindOption(
    _In_opt_ PCSTR Options,
    _In_ PCSTR Name);

/* Copies byte by byte, the DMA block is not cached */
VOID
NTAPI
Kd5143CopyMemory(
    _Out_writes_bytes_(Length) PVOID Destination,
    _In_reads_bytes_(Length) const VOID *Source,
    _In_ ULONG Length);

VOID
NTAPI
Kd5143ZeroMemory(
    _Out_writes_bytes_(Length) PVOID Destination,
    _In_ ULONG Length);

#define Kd5143Trace(...)                                                        \
    do                                                                          \
    {                                                                           \
        if (KdNetExtensibilityImports != NULL && KdNetDbgPrintf != NULL)        \
            KdNetDbgPrintf(__VA_ARGS__);                                        \
    } while (0)
