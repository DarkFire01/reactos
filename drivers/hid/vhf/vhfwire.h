/*
 * PROJECT:     ReactOS HID Stack
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Control codes and buffers shared by vhf.sys and the VHF client libraries
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#pragma once

/* Sent as IRP_MJ_DEVICE_CONTROL to the vhf device under the source driver */
#define VHFW_CTL(Function, Method) \
    CTL_CODE(FILE_DEVICE_KEYBOARD, (Function), (Method), FILE_ANY_ACCESS)

#define IOCTL_VHFW_RESERVED         VHFW_CTL(0xC8, METHOD_OUT_DIRECT)
#define IOCTL_VHFW_CREATE           VHFW_CTL(0xC9, METHOD_BUFFERED)
#define IOCTL_VHFW_DELETE           VHFW_CTL(0xCA, METHOD_IN_DIRECT)
#define IOCTL_VHFW_WAIT_READ_SLOT   VHFW_CTL(0xCB, METHOD_IN_DIRECT)
#define IOCTL_VHFW_SUBMIT_REPORT    VHFW_CTL(0xCC, METHOD_IN_DIRECT)
#define IOCTL_VHFW_WAIT_OPERATION   VHFW_CTL(0xCD, METHOD_OUT_DIRECT)
#define IOCTL_VHFW_FINISH_OPERATION VHFW_CTL(0xCE, METHOD_IN_DIRECT)
#define IOCTL_VHFW_RESET_DONE       VHFW_CTL(0xCF, METHOD_BUFFERED)
#define IOCTL_VHFW_QUERY_POWER      VHFW_CTL(0xD0, METHOD_BUFFERED)
#define IOCTL_VHFW_WAKE_STATUS      VHFW_CTL(0xD1, METHOD_BUFFERED)

/* Callback bits in the create request; the upper four are also operation types */
#define VHFW_CB_READ_READY          0x01
#define VHFW_OP_WRITE_REPORT        0x02
#define VHFW_OP_GET_FEATURE         0x04
#define VHFW_OP_SET_FEATURE         0x08
#define VHFW_OP_GET_INPUT_REPORT    0x10
#define VHFW_OP_ALL                 0x1E

typedef struct _VHFW_REPORT
{
    UCHAR ReportId;
    ULONG Length;
    PUCHAR Buffer;
} VHFW_REPORT, *PVHFW_REPORT;

typedef struct _VHFW_CREATE_IN
{
    USHORT VendorID;
    USHORT ProductID;
    USHORT VersionNumber;
    GUID ContainerID;
    ULONG Callbacks;
    USHORT ReportDescriptorLength;
    PUCHAR ReportDescriptor;
    USHORT InstanceIDLength;
    PWSTR InstanceID;
    USHORT HardwareIDsLength;
    PWSTR HardwareIDs;
} VHFW_CREATE_IN, *PVHFW_CREATE_IN;

/* Older clients send a shorter create request */
#define VHFW_CREATE_IN_NO_HWIDS     FIELD_OFFSET(VHFW_CREATE_IN, HardwareIDsLength)
#define VHFW_CREATE_IN_BASE         FIELD_OFFSET(VHFW_CREATE_IN, InstanceIDLength)

typedef struct _VHFW_CREATE_OUT
{
    ULONG64 Device;
    USHORT MaxReportLength;
} VHFW_CREATE_OUT, *PVHFW_CREATE_OUT;

typedef struct _VHFW_SUBMIT_IN
{
    ULONG64 Device;
    VHFW_REPORT Report;
} VHFW_SUBMIT_IN, *PVHFW_SUBMIT_IN;

/* Caller fills Report.Length and Report.Buffer, vhf fills the rest */
typedef struct _VHFW_OPERATION
{
    ULONG64 Operation;
    ULONG Type;
    VHFW_REPORT Report;
} VHFW_OPERATION, *PVHFW_OPERATION;

typedef struct _VHFW_FINISH_IN
{
    ULONG64 Device;
    ULONG64 Operation;
    VHFW_REPORT Report;
    NTSTATUS Status;
} VHFW_FINISH_IN, *PVHFW_FINISH_IN;

typedef struct _VHFW_WAKE_IN
{
    ULONG64 Device;
    NTSTATUS Status;
} VHFW_WAKE_IN, *PVHFW_WAKE_IN;

typedef struct _VHFW_POWER_OUT
{
    ULONG DeviceState;
    BOOLEAN WakeArmed;
} VHFW_POWER_OUT, *PVHFW_POWER_OUT;

#ifdef _WIN64
C_ASSERT(sizeof(VHFW_CREATE_IN) == 72);
C_ASSERT(VHFW_CREATE_IN_NO_HWIDS == 56);
C_ASSERT(VHFW_CREATE_IN_BASE == 40);
C_ASSERT(sizeof(VHFW_CREATE_OUT) == 16);
C_ASSERT(sizeof(VHFW_SUBMIT_IN) == 24);
C_ASSERT(sizeof(VHFW_OPERATION) == 32);
C_ASSERT(FIELD_OFFSET(VHFW_OPERATION, Report) == 16);
C_ASSERT(sizeof(VHFW_FINISH_IN) == 40);
C_ASSERT(FIELD_OFFSET(VHFW_FINISH_IN, Status) == 32);
C_ASSERT(sizeof(VHFW_WAKE_IN) == 16);
C_ASSERT(sizeof(VHFW_POWER_OUT) == 8);
#endif

/* Read a pointer slot written by a 32 bit process on a 64 bit kernel */
#ifdef _WIN64
#define VHFW_USER_PTR(Is32Bit, Field) \
    ((Is32Bit) ? (PVOID)(ULONG_PTR)*(PULONG)&(Field) : (PVOID)(Field))
#else
#define VHFW_USER_PTR(Is32Bit, Field) ((PVOID)(Field))
#endif
