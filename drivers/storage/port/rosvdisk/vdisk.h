#pragma once

#include <ntifs.h>
#include <storport.h>
#include <ntddstor.h>
#include <ntstrsafe.h>
#include <rosvdisk.h>

#define VDISK_TAG 'dsVR'
#define VDISK_MAX_IO (256 * 1024)

typedef struct _VDISK_SLOT
{
    ROSVDISK_INFO Info;
    HANDLE File;
    ULONG Count;
    PROSVDISK_EXTENT Map;
    volatile LONG Retiring;
} VDISK_SLOT, *PVDISK_SLOT;

typedef struct _VDISK_COMMAND
{
    LIST_ENTRY Entry;
    PSCSI_REQUEST_BLOCK Srb;
} VDISK_COMMAND, *PVDISK_COMMAND;

typedef struct _VDISK_ADAPTER
{
    PDEVICE_OBJECT PhysicalDevice;
    UNICODE_STRING Link;
    KSPIN_LOCK QueueLock;
    LIST_ENTRY Queue;
    KEVENT Ready;
    KMUTEX Lock;
    HANDLE Worker;
    BOOLEAN Stopping;
    ULONG NextId;
    VDISK_SLOT Slots[ROSVDISK_SLOTS];
} VDISK_ADAPTER, *PVDISK_ADAPTER;

UCHAR
NTAPI
VdiskExecute(
    _In_ PVDISK_ADAPTER Adapter,
    _Inout_ PSCSI_REQUEST_BLOCK Srb);
