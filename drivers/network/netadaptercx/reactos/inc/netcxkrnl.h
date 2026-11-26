/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Kernel declarations missing from the tree's public DDK headers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

/* SAL annotations the tree's driverspecs.h lacks */
#ifndef _IRQL_always_function_max_
#define _IRQL_always_function_max_(Irql)
#endif

#ifndef _IRQL_always_function_min_
#define _IRQL_always_function_min_(Irql)
#endif

#ifndef _Kernel_clear_do_init_
#define _Kernel_clear_do_init_(Yes)
#endif

#ifndef WIN_ASSERT
#define WIN_ASSERT(Expression) NT_ASSERT(Expression)
#endif

#ifndef WIN_VERIFY
#define WIN_VERIFY(Expression) NT_VERIFY(Expression)
#endif

#ifndef RTL_IS_POWER_OF_TWO
#define RTL_IS_POWER_OF_TWO(Value) (((Value) != 0) && (((Value) & ((Value) - 1)) == 0))
#endif

#ifndef RTL_NUM_ALIGN_UP
#define RTL_NUM_ALIGN_DOWN(Number, Alignment) ((Number) - ((Number) & ((Alignment) - 1)))
#define RTL_NUM_ALIGN_UP(Number, Alignment) RTL_NUM_ALIGN_DOWN((Number) + (Alignment) - 1, (Alignment))
#endif

#ifndef ALL_PROCESSOR_GROUPS
#define ALL_PROCESSOR_GROUPS 0xffff
#endif

/* Device reset interface from the Windows 10 wdm.h */
#ifndef DEVICE_RESET_INTERFACE_VERSION

#define DEVICE_RESET_INTERFACE_VERSION_1 1
#define DEVICE_RESET_INTERFACE_VERSION_2 2
#define DEVICE_RESET_INTERFACE_VERSION_3 3
#define DEVICE_RESET_INTERFACE_VERSION DEVICE_RESET_INTERFACE_VERSION_1

typedef enum _DEVICE_RESET_TYPE
{
    FunctionLevelDeviceReset,
    PlatformLevelDeviceReset
} DEVICE_RESET_TYPE;

typedef union _DEVICE_BUS_SPECIFIC_RESET_TYPE
{
    struct
    {
        ULONGLONG FunctionLevelDeviceReset : 1;
        ULONGLONG PlatformLevelDeviceReset : 1;
        ULONGLONG SecondaryBusReset : 1;
        ULONGLONG PowerControllerReset : 1;
        ULONGLONG NoOpReset : 1;
        ULONGLONG FunctionLevelDeviceResetInPlace : 1;
        ULONGLONG SecondaryBusResetInPlace : 1;
        ULONGLONG PowerControllerResetInPlace : 1;
        ULONGLONG Reserved : 56;
    } Pci;
    struct
    {
        ULONGLONG FunctionLevelDeviceReset : 1;
        ULONGLONG PlatformLevelDeviceReset : 1;
        ULONGLONG Reserved : 62;
    } Acpi;
    ULONGLONG AsULONGLONG;
} DEVICE_BUS_SPECIFIC_RESET_TYPE, *PDEVICE_BUS_SPECIFIC_RESET_TYPE;

typedef
VOID
DEVICE_RESET_COMPLETION(
    _In_ NTSTATUS Status,
    _Inout_opt_ PVOID Context);
typedef DEVICE_RESET_COMPLETION *PDEVICE_RESET_COMPLETION;

typedef struct _FUNCTION_LEVEL_DEVICE_RESET_PARAMETERS
{
    ULONG Size;
    PDEVICE_RESET_COMPLETION DeviceResetCompletion;
    PVOID CompletionContext;
} FUNCTION_LEVEL_DEVICE_RESET_PARAMETERS, *PFUNCTION_LEVEL_DEVICE_RESET_PARAMETERS;

typedef
_IRQL_requires_same_
_IRQL_requires_max_(PASSIVE_LEVEL)
_Function_class_(DEVICE_RESET_HANDLER)
NTSTATUS
DEVICE_RESET_HANDLER(
    _In_ PVOID InterfaceContext,
    _In_ DEVICE_RESET_TYPE ResetType,
    _In_ ULONG Flags,
    _In_opt_ PVOID ResetParameters);
typedef DEVICE_RESET_HANDLER *PDEVICE_RESET_HANDLER;

typedef struct _DEVICE_BUS_SPECIFIC_RESET_INFO
{
    GUID BusTypeGuid;
    DEVICE_BUS_SPECIFIC_RESET_TYPE ResetTypeSupported;
} DEVICE_BUS_SPECIFIC_RESET_INFO, *PDEVICE_BUS_SPECIFIC_RESET_INFO;

typedef
_IRQL_requires_same_
_IRQL_requires_max_(PASSIVE_LEVEL)
_Function_class_(DEVICE_QUERY_BUS_SPECIFIC_RESET_HANDLER)
NTSTATUS
DEVICE_QUERY_BUS_SPECIFIC_RESET_HANDLER(
    _In_ PVOID InterfaceContext,
    _Out_ PULONG ResetInfoCount,
    _Out_ PDEVICE_BUS_SPECIFIC_RESET_INFO ResetInfoSupported);
typedef DEVICE_QUERY_BUS_SPECIFIC_RESET_HANDLER *PDEVICE_QUERY_BUS_SPECIFIC_RESET_HANDLER;

typedef union _BUS_SPECIFIC_RESET_FLAGS
{
    struct
    {
        ULONGLONG KeepStackReset : 1;
        ULONGLONG EnablePciHotPlugThroughPcr : 1;
        ULONGLONG EnablePciDllsceThroughPcr : 1;
        ULONGLONG DisablePciLinkThroughPcr : 1;
        ULONGLONG Reserved : 60;
    } u;
    ULONGLONG AsUlonglong;
} BUS_SPECIFIC_RESET_FLAGS, *PBUS_SPECIFIC_RESET_FLAGS;

typedef
_IRQL_requires_same_
_IRQL_requires_max_(PASSIVE_LEVEL)
_Function_class_(DEVICE_BUS_SPECIFIC_RESET_HANDLER)
NTSTATUS
DEVICE_BUS_SPECIFIC_RESET_HANDLER(
    _In_ PVOID InterfaceContext,
    _In_ CONST GUID *BusType,
    _In_ DEVICE_BUS_SPECIFIC_RESET_TYPE ResetTypeSelected,
    _In_ PBUS_SPECIFIC_RESET_FLAGS Flags,
    _In_ PVOID ResetParameters);
typedef DEVICE_BUS_SPECIFIC_RESET_HANDLER *PDEVICE_BUS_SPECIFIC_RESET_HANDLER;

typedef union _DEVICE_RESET_STATUS_FLAGS
{
    struct
    {
        ULONGLONG KeepStackReset : 1;
        ULONGLONG RecoveringFromBusError : 1;
        ULONGLONG Reserved : 62;
    } u;
    ULONGLONG AsUlonglong;
} DEVICE_RESET_STATUS_FLAGS, *PDEVICE_RESET_STATUS_FLAGS;

typedef
_IRQL_requires_same_
_IRQL_requires_max_(PASSIVE_LEVEL)
_Function_class_(GET_DEVICE_RESET_STATUS)
NTSTATUS
GET_DEVICE_RESET_STATUS(
    _In_ PVOID InterfaceContext,
    _Out_ PBOOLEAN IsResetting,
    _Out_ PDEVICE_BUS_SPECIFIC_RESET_TYPE ResetTypeSelected,
    _Out_ PDEVICE_RESET_STATUS_FLAGS Flags);
typedef GET_DEVICE_RESET_STATUS *PGET_DEVICE_RESET_STATUS;

typedef struct _DEVICE_RESET_INTERFACE_STANDARD
{
    USHORT Size;
    USHORT Version;
    PVOID Context;
    PINTERFACE_REFERENCE InterfaceReference;
    PINTERFACE_DEREFERENCE InterfaceDereference;
    PDEVICE_RESET_HANDLER DeviceReset;
    ULONG SupportedResetTypes;
    PVOID Reserved;
    PDEVICE_QUERY_BUS_SPECIFIC_RESET_HANDLER QueryBusSpecificResetInfo;
    PDEVICE_BUS_SPECIFIC_RESET_HANDLER DeviceBusSpecificReset;
    PGET_DEVICE_RESET_STATUS GetDeviceResetStatus;
} DEVICE_RESET_INTERFACE_STANDARD, *PDEVICE_RESET_INTERFACE_STANDARD;

#endif /* DEVICE_RESET_INTERFACE_VERSION */

/* Defined here in every unit since this header is seen before initguid.h */
#define NETCX_SELECTANY_GUID(Name, L, W1, W2, B1, B2, B3, B4, B5, B6, B7, B8)     EXTERN_C const GUID DECLSPEC_SELECTANY Name = { L, W1, W2, { B1, B2, B3, B4, B5, B6, B7, B8 } }

NETCX_SELECTANY_GUID(GUID_DEVICE_RESET_INTERFACE_STANDARD,
    0x649fdf26, 0x3bc0, 0x4813, 0xad, 0x24, 0x7e, 0x0c, 0x1e, 0xda, 0x3f, 0xa3);

#ifndef __FUNCTIONW__
#define NETCX_WIDEN2(Text) L##Text
#define NETCX_WIDEN(Text) NETCX_WIDEN2(Text)
#define __FUNCTIONW__ NETCX_WIDEN(__FUNCTION__)
#endif

/* Live kernel dumps taken around a platform level reset */
EXTERN_C_START
#include <dbgkfuncs.h>
EXTERN_C_END

/* Not exported by the ReactOS kernel, see netcxrt.cpp */
EXTERN_C
BOOLEAN
NTAPI
NetCxKeShouldYieldProcessor(VOID);

#define KeShouldYieldProcessor NetCxKeShouldYieldProcessor

#include <wmistr.h>

#ifndef WMIREGGUID_DEFINED
#define WMIREGGUID_DEFINED
typedef WMIREGGUIDW WMIREGGUID;
typedef PWMIREGGUIDW PWMIREGGUID;
#endif

#ifndef BUGCODE_NETADAPTER_DRIVER
#define BUGCODE_NETADAPTER_DRIVER ((ULONG)0x0000019EL)
#endif

#ifdef __cplusplus
#include <ntstrsafe.h>

/* Array form of wcscpy_s the kernel CRT headers lack */
template<size_t Count>
FORCEINLINE
int
wcscpy_s(
    _Out_writes_z_(Count) wchar_t (&Destination)[Count],
    _In_z_ wchar_t const *Source)
{
    return NT_SUCCESS(RtlStringCchCopyW(Destination, Count, Source)) ? 0 : 22;
}
#endif
