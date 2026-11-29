/*
 * PROJECT:     ReactOS VirtIO KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Global header for kd_02_1af4
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <ntifs.h>
#include <arc/arc.h>
#include <kdnetshareddata.h>
#include <kdnetextensibility.h>

/* Virtio 1.0 PCI transport, see the OASIS virtio specification */
#define VIRTIO_PCI_VENDOR_ID            0x1AF4
#define VIRTIO_PCI_DEVICE_NET_LEGACY    0x1000
#define VIRTIO_PCI_DEVICE_NET_MODERN    0x1041
#define VIRTIO_PCI_SUBSYSTEM_NET        1

#define VIRTIO_PCI_CAP_COMMON_CFG       1
#define VIRTIO_PCI_CAP_NOTIFY_CFG       2
#define VIRTIO_PCI_CAP_ISR_CFG          3
#define VIRTIO_PCI_CAP_DEVICE_CFG       4
#define VIRTIO_PCI_CAP_PCI_CFG          5
#define VIRTIO_PCI_CAP_TYPES            5

#define VIRTIO_STATUS_ACKNOWLEDGE       0x01
#define VIRTIO_STATUS_DRIVER            0x02
#define VIRTIO_STATUS_DRIVER_OK         0x04
#define VIRTIO_STATUS_FEATURES_OK       0x08

#define VIRTIO_NET_F_MAC                (1ULL << 5)
#define VIRTIO_NET_F_STATUS             (1ULL << 16)
#define VIRTIO_F_VERSION_1              (1ULL << 32)

#define VIRTQ_DESC_F_WRITE              2
#define VIRTQ_AVAIL_F_NO_INTERRUPT      1

#define VIO_QUEUE_RX                    0
#define VIO_QUEUE_TX                    1
#define VIO_QUEUE_COUNT                 2
#define VIO_QUEUE_SIZE                  256
#define VIO_BUFFER_SIZE                 2048
#define VIO_NO_VECTOR                   0xFFFF

#include <pshpack1.h>
typedef struct _VIO_PCI_CAP
{
    UCHAR CapId;
    UCHAR Next;
    UCHAR Length;
    UCHAR CfgType;
    UCHAR Bar;
    UCHAR Padding[3];
    ULONG Offset;
    ULONG CapLength;
    ULONG NotifyOffMultiplier;
} VIO_PCI_CAP, *PVIO_PCI_CAP;
#include <poppack.h>

/* Register offsets in the common configuration structure */
#define VIO_COMMON_DEVICE_FEATURE_SELECT    0x00
#define VIO_COMMON_DEVICE_FEATURE           0x04
#define VIO_COMMON_DRIVER_FEATURE_SELECT    0x08
#define VIO_COMMON_DRIVER_FEATURE           0x0C
#define VIO_COMMON_DEVICE_STATUS            0x14
#define VIO_COMMON_QUEUE_SELECT             0x16
#define VIO_COMMON_QUEUE_SIZE               0x18
#define VIO_COMMON_QUEUE_MSIX_VECTOR        0x1A
#define VIO_COMMON_QUEUE_ENABLE             0x1C
#define VIO_COMMON_QUEUE_NOTIFY_OFF         0x1E
#define VIO_COMMON_QUEUE_DESC               0x20
#define VIO_COMMON_QUEUE_DRIVER             0x28
#define VIO_COMMON_QUEUE_DEVICE             0x30

typedef struct _VIRTQ_DESC
{
    ULONG64 Address;
    ULONG Length;
    USHORT Flags;
    USHORT Next;
} VIRTQ_DESC, *PVIRTQ_DESC;

typedef struct _VIRTQ_USED_ELEM
{
    ULONG Id;
    ULONG Length;
} VIRTQ_USED_ELEM, *PVIRTQ_USED_ELEM;

/* One split virtqueue, each part on its own page */
typedef struct _VIO_QUEUE
{
    VIRTQ_DESC Desc[VIO_QUEUE_SIZE];
    USHORT AvailFlags;
    USHORT AvailIndex;
    USHORT AvailRing[VIO_QUEUE_SIZE];
    USHORT UsedEvent;
    UCHAR AvailPad[PAGE_SIZE - 6 - (VIO_QUEUE_SIZE * sizeof(USHORT))];
    USHORT UsedFlags;
    USHORT UsedIndex;
    VIRTQ_USED_ELEM UsedRing[VIO_QUEUE_SIZE];
    USHORT AvailEvent;
    UCHAR UsedPad[PAGE_SIZE - 6 - (VIO_QUEUE_SIZE * sizeof(VIRTQ_USED_ELEM))];
} VIO_QUEUE, *PVIO_QUEUE;

/* Lives in the hardware context kdnet allocates */
typedef struct _VIO_ADAPTER
{
    VIO_QUEUE RxQueue;
    VIO_QUEUE TxQueue;
    UCHAR TxBuffer[VIO_QUEUE_SIZE][VIO_BUFFER_SIZE];
    UCHAR RxBuffer[VIO_QUEUE_SIZE][VIO_BUFFER_SIZE];
    USHORT TxFreeHead;
    USHORT HeaderLength;
    USHORT TxAvail;
    USHORT TxUsed;
    USHORT RxAvail;
    USHORT RxUsed;
    PKDNET_SHARED_DATA KdNet;
    PUSHORT Notify[VIO_QUEUE_COUNT];
    PUCHAR DeviceStatus;
} VIO_ADAPTER, *PVIO_ADAPTER;

C_ASSERT(sizeof(VIO_QUEUE) == 3 * PAGE_SIZE);

#define VIO_CONTEXT_SIZE ROUND_TO_PAGES(sizeof(VIO_ADAPTER))

NTSTATUS NTAPI VioInitializeController(_In_ PKDNET_SHARED_DATA KdNet);
VOID NTAPI VioShutdownController(_In_ PVOID Adapter);
NTSTATUS NTAPI VioGetTxPacket(_In_ PVOID Adapter, _Out_ PULONG Handle);
NTSTATUS NTAPI VioSendTxPacket(_In_ PVOID Adapter, _In_ ULONG Handle, _In_ ULONG Length);
NTSTATUS NTAPI VioGetRxPacket(_In_ PVOID Adapter, _Out_ PULONG Handle, _Out_ PVOID *Packet, _Out_ PULONG Length);
VOID NTAPI VioReleaseRxPacket(_In_ PVOID Adapter, _In_ ULONG Handle);
PVOID NTAPI VioGetPacketAddress(_In_ PVOID Adapter, _In_ ULONG Handle);
ULONG NTAPI VioGetPacketLength(_In_ PVOID Adapter, _In_ ULONG Handle);
