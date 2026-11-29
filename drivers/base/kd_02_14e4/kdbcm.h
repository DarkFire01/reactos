/*
 * PROJECT:     ReactOS Broadcom KDNET Extension
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Global header for kd_02_14e4
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <ntifs.h>
#include <arc/arc.h>
#include <kdnetshareddata.h>
#include <kdnetextensibility.h>

#define BCM_PCI_VENDOR_ID           0x14E4

/* Hardware context layout */
#define BCM_FRAME_SIZE              0x800
#define BCM_DRIVER_MEMORY_OFFSET    0x2000
#define BCM_CONTEXT_HEADER_SIZE     0x1018

/* Contexts the front end asks for, before rounding */
#define BCM_CONTEXT_SMALL           0x82800
#define BCM_CONTEXT_LARGE           0x882800

/* Ring sizes the front end asks a family for */
#define BCM_FRONT_TX_BUFFERS        8
#define BCM_FRONT_RX_BUFFERS        128

#define BCM_TX_HANDLE               0x40000000
#define BCM_TX_ASYNC                0x80000000
#define BCM_HANDLE_INDEX_MASK       0x1FFFFFFF

#define BCM_TX_POLL_COUNT           100000
#define BCM_TX_POLL_US              1

typedef struct _BCM_CONTEXT
{
    UCHAR TxFrame[BCM_FRAME_SIZE];
    UCHAR RxFrame[BCM_FRAME_SIZE];
    ULONG TxLength;
    ULONG RxLength;
    PKDNET_SHARED_DATA KdNet;
    ULONG TxPending;
} BCM_CONTEXT, *PBCM_CONTEXT;

C_ASSERT(FIELD_OFFSET(BCM_CONTEXT, TxLength) == 0x1000);
C_ASSERT(FIELD_OFFSET(BCM_CONTEXT, KdNet) == 0x1008);
C_ASSERT(FIELD_OFFSET(BCM_CONTEXT, TxPending) == 0x1010);

/* What a family reports before it is brought up */
typedef struct _BCM_INIT_INFO
{
    ULONG MemoryRequired;
    USHORT TxBufferSize;
    USHORT RxBufferSize;
} BCM_INIT_INFO, *PBCM_INIT_INFO;

/* What the front end hands a family to bring it up */
typedef struct _BCM_INIT_PARAMS
{
    PVOID Memory;
    ULONG MemoryLength;
    USHORT TxBufferCount;
    USHORT TxBufferSize;
    USHORT RxBufferCount;
    USHORT RxBufferSize;
} BCM_INIT_PARAMS, *PBCM_INIT_PARAMS;

typedef enum _BCM_INIT_RESULT
{
    BcmInitSuccess,
    BcmInitFailed,
    BcmInitAlreadyDone,
    BcmInitNoMedia
} BCM_INIT_RESULT;

/**
 * @brief One driver family, called in the order the front end needs.
 *
 * Every BOOLEAN routine returns FALSE when the command did not complete.
 */
typedef struct _BCM_FAMILY
{
    VOID (NTAPI *ResetState)(VOID);
    BOOLEAN (NTAPI *IsSupported)(VOID);
    BOOLEAN (NTAPI *Probe)(VOID);
    BOOLEAN (NTAPI *IsStopped)(VOID);
    BOOLEAN (NTAPI *Start)(VOID);
    BOOLEAN (NTAPI *GetInitInfo)(_Out_ PBCM_INIT_INFO Info);
    BCM_INIT_RESULT (NTAPI *Initialize)(_In_ PBCM_INIT_PARAMS Params, _Out_ PULONG LinkSpeed, _Out_ PULONG LinkDuplex);
    BOOLEAN (NTAPI *DisableInterrupts)(VOID);
    BOOLEAN (NTAPI *GetStationAddress)(_Out_writes_(6) PUCHAR Address);
    BOOLEAN (NTAPI *EnableReceive)(VOID);
    BOOLEAN (NTAPI *PollReceive)(_Out_ PULONG Length);
    BOOLEAN (NTAPI *Receive)(_Out_writes_bytes_(Size) PVOID Buffer, _In_ ULONG Size);
    BOOLEAN (NTAPI *Transmit)(_In_reads_bytes_(Length) PVOID Frame, _In_ ULONG Length);
    BOOLEAN (NTAPI *PollTransmit)(_Out_ PBOOLEAN Done);
    VOID (NTAPI *Shutdown)(VOID);
    VOID (NTAPI *Stop)(VOID);
} BCM_FAMILY, *PBCM_FAMILY;

extern PKDNET_SHARED_DATA BcmKdNet;

extern const BCM_FAMILY Tg3Family;
extern const BCM_FAMILY Bnx2Family;
extern const BCM_FAMILY Bnx2xFamily;
extern const BCM_FAMILY BnxtFamily;

BOOLEAN NTAPI Bnx2xIsDeviceId(_In_ USHORT DeviceId);
BOOLEAN NTAPI BnxtIsDeviceId(_In_ USHORT DeviceId);

/* Device access shared by the families */
ULONG NTAPI BcmReadConfig32(_In_ ULONG Offset);
VOID NTAPI BcmWriteConfig32(_In_ ULONG Offset, _In_ ULONG Value);
ULONG NTAPI BcmReadBar32(_In_ ULONG Offset);
VOID NTAPI BcmWriteBar32(_In_ ULONG Offset, _In_ ULONG Value);
PHYSICAL_ADDRESS NTAPI BcmPhysical(_In_ PVOID Address);
