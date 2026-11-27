/*
 * PROJECT:     ReactOS USB EHCI Miniport Driver
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     USBEHCI declarations
 * COPYRIGHT:   Copyright 2017-2018 Vadim Galyant <vgal@rambler.ru>
 */

#ifndef USBEHCI_H__
#define USBEHCI_H__

#include <ntddk.h>
#include <windef.h>
#include <stdio.h>
#include <hubbusif.h>
#include <usbbusif.h>
#include <usbdlib.h>
#include <drivers/usbport/usbmport.h>
#include "hardware.h"

extern USBPORT_REGISTRATION_PACKET RegPacket;

#define EHCI_MAX_CONTROL_TRANSFER_SIZE    0x10000
#define EHCI_MAX_INTERRUPT_TRANSFER_SIZE  0x1000
#define EHCI_MAX_BULK_TRANSFER_SIZE       0x400000
#define EHCI_MAX_FS_ISO_TRANSFER_SIZE     0x40000
#define EHCI_MAX_HS_ISO_TRANSFER_SIZE     0x180000

#define EHCI_MAX_FS_ISO_HEADER_BUFFER_SIZE  0x1000
#define EHCI_MAX_HS_ISO_HEADER_BUFFER_SIZE  0x40000

#define EHCI_MAX_CONTROL_TD_COUNT    6
#define EHCI_MAX_INTERRUPT_TD_COUNT  4
#define EHCI_MAX_BULK_TD_COUNT       209

#define EHCI_FRAMES       32
#define EHCI_MICROFRAMES  8

#define EHCI_MAX_HC_SYSTEM_ERRORS  256

#define ROUND_DOWN(n, align) (((ULONG)n) & ~((align) - 1l))
#define ROUND_UP(n, align) ROUND_DOWN(((ULONG)n) + (align) - 1, (align))

typedef struct _EHCI_PERIOD {
  UCHAR Period;
  UCHAR PeriodIdx;
  UCHAR ScheduleMask;
} EHCI_PERIOD, *PEHCI_PERIOD;

/* Transfer Descriptor */
#define EHCI_HCD_TD_FLAG_ALLOCATED 0x01
#define EHCI_HCD_TD_FLAG_PROCESSED 0x02
#define EHCI_HCD_TD_FLAG_DONE      0x08
#define EHCI_HCD_TD_FLAG_ACTIVE    0x10
#define EHCI_HCD_TD_FLAG_DUMMY     0x20

/* Isochronous Transfer Descriptor flags */
#define EHCI_HCD_ITD_FLAG_ALLOCATED    0x01
#define EHCI_HCD_ITD_FLAG_PROCESSED    0x02
#define EHCI_HCD_ITD_FLAG_DONE         0x08
#define EHCI_HCD_ITD_FLAG_ACTIVE       0x10

#define EHCI_HCD_SITD_FLAG_ALLOCATED   0x01
#define EHCI_HCD_SITD_FLAG_PROCESSED   0x02
#define EHCI_HCD_SITD_FLAG_DONE        0x08
#define EHCI_HCD_SITD_FLAG_ACTIVE      0x10

/* Maximum number of microframes per frame */
#define EHCI_MICROFRAMES_PER_FRAME     8
/* Maximum number of transactions per iTD */
#define EHCI_MAX_ITD_TRANSACTIONS      8

struct _EHCI_HCD_QH;
struct _EHCI_ENDPOINT;
struct _EHCI_TRANSFER;

typedef struct _EHCI_HCD_TD {
  /* Hardware*/
  EHCI_QUEUE_TD HwTD;
  /* Software */
  ULONG PhysicalAddress;
  ULONG TdFlags;
  struct _EHCI_ENDPOINT * EhciEndpoint;
  struct _EHCI_TRANSFER * EhciTransfer;
  struct _EHCI_HCD_TD * NextHcdTD;
  struct _EHCI_HCD_TD * AltNextHcdTD;
  USB_DEFAULT_PIPE_SETUP_PACKET SetupPacket;
  ULONG LengthThisTD;
  LIST_ENTRY DoneLink;
#ifdef _WIN64
  ULONG Pad[31];
#else
  ULONG Pad[40];
#endif
} EHCI_HCD_TD, *PEHCI_HCD_TD;

C_ASSERT(sizeof(EHCI_HCD_TD) == 0x100);

/* High-Speed Isochronous Transfer Descriptor */
typedef struct _EHCI_HCD_ITD {
  /* Hardware*/
  EHCI_ISOCHRONOUS_TD HwTD;
  /* Software */
  ULONG PhysicalAddress;
  ULONG TdFlags;
  struct _EHCI_ENDPOINT * EhciEndpoint;
  struct _EHCI_TRANSFER * EhciTransfer;
  ULONG PacketLength[EHCI_MAX_ITD_TRANSACTIONS];
  LIST_ENTRY ActiveITDEntry;
  PUSBPORT_ISO_PACKET_DATA IsoPacket[EHCI_MAX_ITD_TRANSACTIONS];
  ULONG ScheduledFrame; /* Frame list index where this iTD was inserted */
  ULONG PacketsThisITD;
  struct _EHCI_HCD_ITD * NextITD;
#ifdef _WIN64
  ULONG Pad[2];
#endif
} EHCI_HCD_ITD, *PEHCI_HCD_ITD;
C_ASSERT(sizeof(EHCI_HCD_ITD) == ROUND_UP(sizeof(EHCI_HCD_ITD), 32));

/* Split Isochronous Transfer Descriptor */
typedef struct _EHCI_HCD_SITD {
  /* Hardware*/
  EHCI_SPLIT_ISOCHRONOUS_TD HwTD;
  /* Software */
  ULONG PhysicalAddress;
  ULONG TdFlags;
  struct _EHCI_ENDPOINT * EhciEndpoint;
  struct _EHCI_TRANSFER * EhciTransfer;
  struct _EHCI_HCD_SITD * NextHcdTD;
  ULONG PacketLength;
  LIST_ENTRY DoneLink;
#ifdef _WIN64
  ULONG Pad[24];
#else
  ULONG Pad[23];
#endif
} EHCI_HCD_SITD, *PEHCI_HCD_SITD;

/* siTDs sit back to back in the endpoint buffer, each on a 32 byte boundary */
C_ASSERT(sizeof(EHCI_HCD_SITD) == ROUND_UP(sizeof(EHCI_HCD_SITD), 32));


/* Queue Head */
#define EHCI_QH_FLAG_IN_SCHEDULE  0x01
#define EHCI_QH_FLAG_CLOSED       0x02
#define EHCI_QH_FLAG_STATIC       0x04
#define EHCI_QH_FLAG_STATIC_FAST  0x08
#define EHCI_QH_FLAG_UPDATING     0x10
#define EHCI_QH_FLAG_NUKED        0x20

typedef struct _EHCI_STATIC_QH {
  /* Hardware part */
  EHCI_QUEUE_HEAD HwQH;
  /* Software part */
  ULONG QhFlags;
  ULONG PhysicalAddress;
  struct _EHCI_HCD_QH * PrevHead;
#ifndef _WIN64
  ULONG Pad2;
#endif
  struct _EHCI_HCD_QH * NextHead;
#ifndef _WIN64
  ULONG Pad3;
#endif
  struct _EHCI_STATIC_QH * StaticQH;
#ifndef _WIN64
  ULONG Pad4;
#endif
  ULONG Period;
  ULONG Ordinal;
#ifdef _WIN64
  ULONG Pad[11];
#else
  ULONG Pad[13];
#endif
} EHCI_STATIC_QH, *PEHCI_STATIC_QH;

C_ASSERT(sizeof(EHCI_STATIC_QH) == 0xA0);

#define EHCI_DUMMYQH_MAX_PACKET_LENGTH  64

typedef struct _EHCI_HCD_QH {
  EHCI_STATIC_QH sqh;
#ifdef _WIN64
  ULONG Pad[23];
#else
  ULONG Pad[24];
#endif
} EHCI_HCD_QH, *PEHCI_HCD_QH;

C_ASSERT(sizeof(EHCI_HCD_QH) == 0x100);

/* EHCI Endpoint follows USBPORT Endpoint */
typedef struct _EHCI_ENDPOINT {
  ULONG Reserved;
  ULONG EndpointStatus;
  ULONG EndpointState;
  USBPORT_ENDPOINT_PROPERTIES EndpointProperties;
  PVOID DmaBufferVA;
  ULONG DmaBufferPA;
  PEHCI_HCD_TD FirstTD;
  ULONG MaxTDs;
  ULONG PendingTDs;
  ULONG RemainTDs;
  PEHCI_HCD_QH QH;
  PEHCI_HCD_TD HcdHeadP;
  PEHCI_HCD_TD HcdTailP;
  LIST_ENTRY ListTDs;
  LIST_ENTRY ListTransfers;
  const EHCI_PERIOD * PeriodTable;
  PEHCI_STATIC_QH StaticQH;
  /* Isochronous endpoint fields */
  PEHCI_HCD_ITD FirstITD;
  PEHCI_HCD_SITD FirstSITD;
  ULONG MaxITDs;
  ULONG MaxSITDs;
  ULONG RemainITDs;
  ULONG RemainSITDs;
  ULONG StartingFrame;
  ULONG FrameCount;
} EHCI_ENDPOINT, *PEHCI_ENDPOINT;

/* EHCI Transfer follows USBPORT Transfer */
typedef struct _EHCI_TRANSFER {
  ULONG Reserved;
  PUSBPORT_TRANSFER_PARAMETERS TransferParameters;
  ULONG USBDStatus;
  ULONG TransferLen;
  PEHCI_ENDPOINT EhciEndpoint;
  LIST_ENTRY ActiveITDs;
  LIST_ENTRY EndpointEntry;
  ULONG PendingTDs;
  ULONG TransferOnAsyncList;
} EHCI_TRANSFER, *PEHCI_TRANSFER;

typedef struct _EHCI_HC_RESOURCES {
  ULONG PeriodicFrameList[EHCI_FRAME_LIST_MAX_ENTRIES]; // 4K-page aligned array
  EHCI_STATIC_QH AsyncHead;
  EHCI_STATIC_QH PeriodicHead[64];
  UCHAR Padded[0x160];
  EHCI_HCD_QH IsoDummyQH[EHCI_FRAME_LIST_MAX_ENTRIES];
  UCHAR Padded1[0x160];
} EHCI_HC_RESOURCES, *PEHCI_HC_RESOURCES;

#define EHCI_FLAGS_CONTROLLER_SUSPEND 0x01
#define EHCI_FLAGS_IDLE_SUPPORT       0x20

/* EHCI Extension follows USBPORT Extension */
typedef struct _EHCI_EXTENSION {
  ULONG Reserved;
  ULONG Flags;
  PEHCI_HC_CAPABILITY_REGISTERS CapabilityRegisters;
  PEHCI_HW_REGISTERS OperationalRegs;
  UCHAR FrameLengthAdjustment;
  BOOLEAN IsStarted;
  USHORT HcSystemErrors;
  ULONG PortRoutingControl;
  USHORT NumberOfPorts;
  USHORT PortPowerControl;
  EHCI_INTERRUPT_ENABLE InterruptMask;
  EHCI_INTERRUPT_ENABLE InterruptStatus;
  /* Schedule */
  PEHCI_HC_RESOURCES HcResourcesVA;
  ULONG HcResourcesPA;
  PEHCI_STATIC_QH AsyncHead;
  PEHCI_STATIC_QH PeriodicHead[64];
  PEHCI_HCD_QH IsoDummyQHListVA;
  ULONG IsoDummyQHListPA;
  ULONG FrameIndex;
  ULONG FrameHighPart;
  /* Root Hub Bits */
  ULONG ConnectPortBits;
  ULONG SuspendPortBits;
  ULONG ResetPortBits;
  ULONG FinishResetPortBits;
  /* Transfers */
  ULONG PendingTransfers;
  /* Lock Queue */
  PEHCI_HCD_QH PrevQH;
  PEHCI_HCD_QH LockQH;
  PEHCI_HCD_QH NextQH;
  /* Registers Copy Backup */
  ULONG BackupPeriodiclistbase;
  ULONG BackupAsynclistaddr;
  ULONG BackupCtrlDSSegment;
  ULONG BackupUSBCmd;
  RTL_BITMAP IsoBitmap;
  PULONG IsoBitmapBuffer;
} EHCI_EXTENSION, *PEHCI_EXTENSION;

/* debug.c */
VOID
NTAPI
EHCI_DumpHwTD(
  IN PEHCI_HCD_TD TD);

VOID
NTAPI
EHCI_DumpHwQH(
  IN PEHCI_HCD_QH QH);

/* roothub.c */
MPSTATUS
NTAPI
EHCI_RH_ChirpRootPort(
  IN PVOID ehciExtension,
  IN USHORT Port);

VOID
NTAPI
EHCI_RH_GetRootHubData(
  IN PVOID ohciExtension,
  IN PVOID rootHubData);

MPSTATUS
NTAPI
EHCI_RH_GetStatus(
  IN PVOID ohciExtension,
  IN PUSHORT Status);

MPSTATUS
NTAPI
EHCI_RH_GetPortStatus(
  IN PVOID ohciExtension,
  IN USHORT Port,
  IN PUSB_PORT_STATUS_AND_CHANGE PortStatus);

MPSTATUS
NTAPI
EHCI_RH_GetHubStatus(
  IN PVOID ohciExtension,
  IN PUSB_HUB_STATUS_AND_CHANGE HubStatus);

MPSTATUS
NTAPI
EHCI_RH_SetFeaturePortReset(
  IN PVOID ohciExtension,
  IN USHORT Port);

MPSTATUS
NTAPI
EHCI_RH_SetFeaturePortPower(
  IN PVOID ohciExtension,
  IN USHORT Port);

MPSTATUS
NTAPI
EHCI_RH_SetFeaturePortEnable(
  IN PVOID ohciExtension,
  IN USHORT Port);

MPSTATUS
NTAPI
EHCI_RH_SetFeaturePortSuspend(
  IN PVOID ohciExtension,
  IN USHORT Port);

MPSTATUS
NTAPI
EHCI_RH_ClearFeaturePortEnable(
  IN PVOID ohciExtension,
  IN USHORT Port);

MPSTATUS
NTAPI
EHCI_RH_ClearFeaturePortPower(
  IN PVOID ohciExtension,
  IN USHORT Port);

MPSTATUS
NTAPI
EHCI_RH_ClearFeaturePortSuspend(
  IN PVOID ohciExtension,
  IN USHORT Port);

MPSTATUS
NTAPI
EHCI_RH_ClearFeaturePortEnableChange(
  IN PVOID ohciExtension,
  IN USHORT Port);

MPSTATUS
NTAPI
EHCI_RH_ClearFeaturePortConnectChange(
  IN PVOID ohciExtension,
  IN USHORT Port);

MPSTATUS
NTAPI
EHCI_RH_ClearFeaturePortResetChange(
  IN PVOID ohciExtension,
  IN USHORT Port);

MPSTATUS
NTAPI
EHCI_RH_ClearFeaturePortSuspendChange(
  IN PVOID ohciExtension,
  IN USHORT Port);

MPSTATUS
NTAPI
EHCI_RH_ClearFeaturePortOvercurrentChange(
  IN PVOID ohciExtension,
  IN USHORT Port);

VOID
NTAPI
EHCI_RH_DisableIrq(
  IN PVOID ohciExtension);

VOID
NTAPI
EHCI_RH_EnableIrq(
  IN PVOID ohciExtension);

BOOLEAN
NTAPI
EHCI_CheckIsoBandwidth(IN PEHCI_EXTENSION EhciExtension,
                       IN PEHCI_ENDPOINT EhciEndpoint,
                       IN ULONG TransferLength);

VOID
NTAPI
EHCI_UnlinkITDFromFrameList(IN PEHCI_EXTENSION EhciExtension,
                            IN PEHCI_HCD_ITD ITD,
                            IN ULONG Frame,
                            IN PEHCI_TRANSFER EhciTransfer);

VOID
NTAPI
EHCI_InitializeITD(IN PEHCI_EXTENSION EhciExtension,
                   IN PEHCI_ENDPOINT EhciEndpoint,
                   IN PEHCI_HCD_ITD ITD,
                   IN PEHCI_TRANSFER EhciTransfer,
                   IN ULONG TransactionIndex,
                   IN ULONG BufferPhysicalAddress,
                   IN ULONG TransferLength,
                   IN ULONG MicroframeNumber);
ULONG
NTAPI
EHCI_Get32BitFrameNumber(IN PVOID ehciExtension);

#endif /* USBEHCI_H__ */
