/*
 * PROJECT:     ReactOS Cisco VIC KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Global header for kd_02_1137
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <ntifs.h>
#include <arc/arc.h>
#include <kdnetshareddata.h>
#include <kdnetextensibility.h>

/* PCI identity ***************************************************************/

#define PCI_VENDOR_ID_CISCO             0x1137
#define PCI_DEVICE_ID_CISCO_VIC_ENET    0x0043
#define VIC_PCI_CLASS_NETWORK           0x02

/* Resource table at the start of BAR0 ****************************************/

#define VNIC_RES_MAGIC                  0x766E6963
#define VNIC_RES_VERSION                0

#define RES_TYPE_EOL                    0
#define RES_TYPE_WQ                     1
#define RES_TYPE_RQ                     2
#define RES_TYPE_CQ                     3
#define RES_TYPE_DEVCMD                 16

/* Each WQ, RQ and CQ control block takes this much BAR space */
#define VNIC_RES_STRIDE                 128

typedef struct _VNIC_RESOURCE_HEADER
{
    ULONG Magic;
    ULONG Version;
} VNIC_RESOURCE_HEADER, *PVNIC_RESOURCE_HEADER;

typedef struct _VNIC_RESOURCE
{
    UCHAR Type;
    UCHAR Bar;
    UCHAR Pad[2];
    ULONG BarOffset;
    ULONG Count;
} VNIC_RESOURCE, *PVNIC_RESOURCE;

/* Queue control blocks *******************************************************/

typedef struct _VNIC_WQ_CTRL
{
    ULONG64 RingBase;
    ULONG RingSize;
    ULONG Pad0;
    ULONG PostedIndex;
    ULONG Pad1;
    ULONG CqIndex;
    ULONG Pad2;
    ULONG Enable;
    ULONG Pad3;
    ULONG Running;
    ULONG Pad4;
    ULONG FetchIndex;
    ULONG Pad5;
    ULONG DcaValue;
    ULONG Pad6;
    ULONG ErrorInterruptEnable;
    ULONG Pad7;
    ULONG ErrorInterruptOffset;
    ULONG Pad8;
    ULONG ErrorStatus;
    ULONG Pad9;
} VNIC_WQ_CTRL, *PVNIC_WQ_CTRL;

typedef struct _VNIC_RQ_CTRL
{
    ULONG64 RingBase;
    ULONG RingSize;
    ULONG Pad0;
    ULONG PostedIndex;
    ULONG Pad1;
    ULONG CqIndex;
    ULONG Pad2;
    ULONG Enable;
    ULONG Pad3;
    ULONG Running;
    ULONG Pad4;
    ULONG FetchIndex;
    ULONG Pad5;
    ULONG ErrorInterruptEnable;
    ULONG Pad6;
    ULONG ErrorInterruptOffset;
    ULONG Pad7;
    ULONG ErrorStatus;
    ULONG Pad8;
    ULONG DcaSelect;
    ULONG Pad9;
} VNIC_RQ_CTRL, *PVNIC_RQ_CTRL;

typedef struct _VNIC_CQ_CTRL
{
    ULONG64 RingBase;
    ULONG RingSize;
    ULONG Pad0;
    ULONG FlowControlEnable;
    ULONG Pad1;
    ULONG ColorEnable;
    ULONG Pad2;
    ULONG CqHead;
    ULONG Pad3;
    ULONG CqTail;
    ULONG Pad4;
    ULONG CqTailColor;
    ULONG Pad5;
    ULONG InterruptEnable;
    ULONG Pad6;
    ULONG CqEntryEnable;
    ULONG Pad7;
    ULONG CqMessageEnable;
    ULONG Pad8;
    ULONG InterruptOffset;
    ULONG Pad9;
    ULONG64 CqMessageAddr;
} VNIC_CQ_CTRL, *PVNIC_CQ_CTRL;

/* Completion queue 0 serves the WQ, completion queue 1 the RQ */
#define VIC_CQ_WQ                       0
#define VIC_CQ_RQ                       1
#define VIC_CQ_COUNT                    2

/* Device command interface ***************************************************/

#define VNIC_DEVCMD_NARGS               15

typedef struct _VNIC_DEVCMD
{
    ULONG Status;
    ULONG Command;
    ULONG64 Args[VNIC_DEVCMD_NARGS];
} VNIC_DEVCMD, *PVNIC_DEVCMD;

#define STAT_BUSY                       0x00000001
#define STAT_ERROR                      0x00000002
#define VNIC_STATUS_GONE                0xFFFFFFFF

#define _CMD_DIR_WRITE                  0x40000000
#define _CMD_DIR_READ                   0x80000000
#define _CMD_DIR_RW                     (_CMD_DIR_WRITE | _CMD_DIR_READ)
#define _CMD_FLAGS_NOWAIT               0x01000000
#define _CMD_VTYPE_ENET                 (0x1 << 14)
#define _CMD_VTYPE_FC                   (0x2 << 14)
#define _CMD_VTYPE_ALL                  (0x7 << 14)

#define CMD_DEV_SPEC                    (_CMD_DIR_RW | _CMD_VTYPE_ALL | 2)
#define CMD_PACKET_FILTER               (_CMD_DIR_WRITE | _CMD_FLAGS_NOWAIT | _CMD_VTYPE_ENET | 7)
#define CMD_GET_MAC_ADDR                (_CMD_DIR_READ | _CMD_VTYPE_ENET | _CMD_VTYPE_FC | 9)
#define CMD_ADDR_ADD                    (_CMD_DIR_WRITE | _CMD_FLAGS_NOWAIT | _CMD_VTYPE_ENET | _CMD_VTYPE_FC | 12)
#define CMD_ADDR_DEL                    (_CMD_DIR_WRITE | _CMD_FLAGS_NOWAIT | _CMD_VTYPE_ENET | _CMD_VTYPE_FC | 13)
#define CMD_NIC_CFG                     (_CMD_DIR_WRITE | _CMD_FLAGS_NOWAIT | _CMD_VTYPE_ALL | 16)
#define CMD_NOTIFY                      (_CMD_DIR_RW | _CMD_VTYPE_ALL | 21)
#define CMD_OPEN                        (_CMD_DIR_WRITE | _CMD_FLAGS_NOWAIT | _CMD_VTYPE_ALL | 23)
#define CMD_OPEN_STATUS                 (_CMD_DIR_READ | _CMD_VTYPE_ALL | 24)
#define CMD_CLOSE                       (_CMD_VTYPE_ALL | 25)
#define CMD_INIT_v1                     (_CMD_DIR_READ | _CMD_FLAGS_NOWAIT | _CMD_VTYPE_ALL | 26)
#define CMD_ENABLE                      (_CMD_DIR_WRITE | _CMD_FLAGS_NOWAIT | _CMD_VTYPE_ALL | 28)
#define CMD_DISABLE                     (_CMD_VTYPE_ALL | 29)
#define CMD_INIT                        (_CMD_DIR_WRITE | _CMD_FLAGS_NOWAIT | _CMD_VTYPE_ALL | 35)
#define CMD_CAPABILITY                  (_CMD_DIR_RW | _CMD_VTYPE_ALL | 36)
#define CMD_IG_VLAN_REWRITE_MODE        (_CMD_DIR_RW | _CMD_VTYPE_ENET | 41)

#define ERR_ECMDUNKNOWN                 5
#define CMD_INITF_DEFAULT_MAC           0x1

#define CMD_PFILTER_DIRECTED            0x01
#define CMD_PFILTER_BROADCAST           0x04

#define IG_VLAN_REWRITE_MODE_PRIORITY_TAG_DEFAULT_VLAN 2
#define NIC_CFG_IG_VLAN_STRIP_EN        (1 << 24)
#define VNIC_NOTIFY_INTR_DISABLE        0xFFFF

/* Offsets of the enet config fields read through CMD_DEV_SPEC */
#define VNIC_ENET_CONFIG_WQ_DESC_COUNT  4
#define VNIC_ENET_CONFIG_RQ_DESC_COUNT  8
#define VNIC_ENET_CONFIG_MTU            12

/* Block the firmware keeps current in host memory */
typedef struct _VNIC_DEVCMD_NOTIFY
{
    ULONG Checksum;
    ULONG LinkState;
    ULONG PortSpeed;
    ULONG Mtu;
    ULONG MessageLevel;
    ULONG Uif;
    ULONG Status;
    ULONG Error;
    ULONG LinkDownCount;
    ULONG PerbiRebuildCount;
} VNIC_DEVCMD_NOTIFY, *PVNIC_DEVCMD_NOTIFY;

/* Descriptors ****************************************************************/

typedef struct _WQ_ENET_DESC
{
    ULONG64 Address;
    USHORT Length;
    USHORT MssLoopback;
    USHORT HeaderLengthFlags;
    USHORT VlanTag;
} WQ_ENET_DESC, *PWQ_ENET_DESC;

#define WQ_ENET_FLAGS_EOP               (1 << 12)
#define WQ_ENET_FLAGS_CQ_ENTRY          (1 << 13)

typedef struct _RQ_ENET_DESC
{
    ULONG64 Address;
    USHORT LengthType;
    USHORT Reserved[3];
} RQ_ENET_DESC, *PRQ_ENET_DESC;

typedef struct _CQ_DESC
{
    USHORT CompletedIndex;
    USHORT QNumber;
    UCHAR Reserved[11];
    UCHAR TypeColor;
} CQ_DESC, *PCQ_DESC;

typedef struct _CQ_ENET_RQ_DESC
{
    USHORT CompletedIndexFlags;
    USHORT QNumberRssTypeFlags;
    ULONG RssHash;
    USHORT BytesWrittenFlags;
    USHORT Vlan;
    USHORT ChecksumFcoe;
    UCHAR Flags;
    UCHAR TypeColor;
} CQ_ENET_RQ_DESC, *PCQ_ENET_RQ_DESC;

#define CQ_DESC_COLOR_SHIFT                 7
#define CQ_DESC_COMP_NDX_MASK               0x0FFF
#define CQ_ENET_RQ_DESC_FLAGS_EOP           (1 << 14)
#define CQ_ENET_RQ_DESC_BYTES_WRITTEN_MASK  0x3FFF
#define CQ_ENET_RQ_DESC_FLAGS_TRUNCATED     (1 << 14)
#define CQ_ENET_RQ_DESC_FLAGS_FCS_OK        (1 << 7)

C_ASSERT(sizeof(WQ_ENET_DESC) == 16);
C_ASSERT(sizeof(RQ_ENET_DESC) == 16);
C_ASSERT(sizeof(CQ_DESC) == 16);
C_ASSERT(sizeof(CQ_ENET_RQ_DESC) == 16);

/* Adapter context ************************************************************/

#define VIC_MAX_DESCS                   4096
#define VIC_MIN_MTU                     1500
#define VIC_BUFFER_SIZE                 1536
#define VIC_VLAN_ETH_HLEN               18

/* Descriptor and completion rings, placed in the hardware context */
typedef struct _VIC_RINGS
{
    WQ_ENET_DESC WqDesc[VIC_MAX_DESCS];
    RQ_ENET_DESC RqDesc[VIC_MAX_DESCS];
    CQ_DESC WqCompletion[VIC_MAX_DESCS];
    CQ_ENET_RQ_DESC RqCompletion[VIC_MAX_DESCS];
} VIC_RINGS, *PVIC_RINGS;

typedef struct _VIC_ADAPTER
{
    ULONG WqDescCount;
    ULONG RqDescCount;
    USHORT Mtu;
    UCHAR TxColor;
    UCHAR RxColor;
    ULONG TxIndex;
    ULONG RxIndex;
    PKDNET_SHARED_DATA KdNet;
    PUCHAR Bar;
    ULONG BarLength;
    ULONG WqCount;
    PVNIC_WQ_CTRL WqCtrl;
    ULONG RqCount;
    PVNIC_RQ_CTRL RqCtrl;
    ULONG CqCount;
    PVNIC_CQ_CTRL CqCtrl;
    PVNIC_DEVCMD DevCmd;
    VNIC_DEVCMD_NOTIFY Notify;
    ULONG64 Args[VNIC_DEVCMD_NARGS];
    PVIC_RINGS Rings;
    PUCHAR TxBuffers;
    PUCHAR RxBuffers;
} VIC_ADAPTER, *PVIC_ADAPTER;

/* Space reserved for VIC_ADAPTER ahead of the 512 byte aligned rings */
#define VIC_ADAPTER_AREA                312
#define VIC_RING_ALIGNMENT              512
#define VIC_CONTEXT_FIXED_SIZE          (VIC_ADAPTER_AREA + VIC_RING_ALIGNMENT + sizeof(VIC_RINGS))

C_ASSERT(sizeof(VIC_ADAPTER) <= VIC_ADAPTER_AREA);
C_ASSERT(sizeof(VIC_RINGS) == 0x40000);

/* Transmit handles carry the expected completion color in this bit */
#define VIC_TX_HANDLE_COLOR_SHIFT       13
#define VIC_TX_HANDLE_INDEX_MASK        (~(HANDLE_FLAGS | (1 << VIC_TX_HANDLE_COLOR_SHIFT)))

/* vnicdev.c */
NTSTATUS
NTAPI
VnicDevCommand(
    _Inout_ PVIC_ADAPTER Adapter,
    _In_ ULONG Command,
    _Inout_ PULONG64 Arg0,
    _Inout_ PULONG64 Arg1);

NTSTATUS
NTAPI
VnicReadEnetConfig(
    _Inout_ PVIC_ADAPTER Adapter);

NTSTATUS
NTAPI
VnicDevInit(
    _Inout_ PVIC_ADAPTER Adapter);

NTSTATUS
NTAPI
VnicAddressCommand(
    _Inout_ PVIC_ADAPTER Adapter,
    _In_ ULONG Command,
    _In_reads_(MAC_ADDRESS_SIZE) PUCHAR Address);

NTSTATUS
NTAPI
VnicSetNotify(
    _Inout_ PVIC_ADAPTER Adapter,
    _In_ ULONG64 NotifyAddress);

NTSTATUS
NTAPI
VnicSimpleCommand(
    _Inout_ PVIC_ADAPTER Adapter,
    _In_ ULONG Command,
    _In_ ULONG64 Arg0);

/* vicnic.c */
ULONG
NTAPI
VicQueryContextSize(
    _In_ struct _DEBUG_DEVICE_DESCRIPTOR *Device);

NTSTATUS NTAPI VicStartController(_In_ PKDNET_SHARED_DATA KdNet);
VOID NTAPI VicStopController(_In_ PVOID Adapter);
NTSTATUS NTAPI VicGetTxPacket(_In_ PVOID Adapter, _Out_ PULONG Handle);
NTSTATUS NTAPI VicSendTxPacket(_In_ PVOID Adapter, _In_ ULONG Handle, _In_ ULONG Length);
NTSTATUS NTAPI VicGetRxPacket(_In_ PVOID Adapter, _Out_ PULONG Handle, _Out_ PVOID *Packet, _Out_ PULONG Length);
VOID NTAPI VicReleaseRxPacket(_In_ PVOID Adapter, _In_ ULONG Handle);
PVOID NTAPI VicGetPacketAddress(_In_ PVOID Adapter, _In_ ULONG Handle);
ULONG NTAPI VicGetPacketLength(_In_ PVOID Adapter, _In_ ULONG Handle);
