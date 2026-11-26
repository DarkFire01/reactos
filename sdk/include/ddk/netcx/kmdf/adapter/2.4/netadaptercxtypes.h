/*
 * PROJECT:     ReactOS DDK
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     NetAdapterCx handle and address types
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

DECLARE_HANDLE(NETADAPTER);
DECLARE_HANDLE(NETCONFIGURATION);
DECLARE_HANDLE(NETOFFLOAD);
DECLARE_HANDLE(NETPACKETQUEUE);
DECLARE_HANDLE(NETWAKESOURCE);
DECLARE_HANDLE(NETPOWEROFFLOAD);
DECLARE_HANDLE(NETEXECUTIONCONTEXT);
DECLARE_HANDLE(NETEXECUTIONCONTEXTTASK);
DECLARE_HANDLE(NETBUFFERQUEUE);
#if NET_VERSION_MINOR >= 6
DECLARE_HANDLE(NETMEMORYCOLLECTION);
#endif

struct _NETADAPTER_INIT;
typedef struct _NETADAPTER_INIT NETADAPTER_INIT;

typedef struct _NET_DRIVER_GLOBALS
{
    ULONG Unused;
} NET_DRIVER_GLOBALS, *PNET_DRIVER_GLOBALS;

typedef VOID (*NETFUNC)(VOID);

extern NETFUNC NetFunctions[];

typedef union _NET_IPV4_ADDRESS
{
    UINT32 Address;
    UINT8 Value[4];
} NET_IPV4_ADDRESS;

C_ASSERT(sizeof(NET_IPV4_ADDRESS) == 4);

typedef union _NET_IPV6_ADDRESS
{
    struct
    {
        UINT64 NetworkPrefix;
        UINT64 InterfaceIdentifier;
    } Unicast;
    UINT8 Value[16];
} NET_IPV6_ADDRESS;

C_ASSERT(sizeof(NET_IPV6_ADDRESS) == 16);

typedef union _NET_EUI48_ADDRESS
{
    UINT8 Value[6];
} NET_EUI48_ADDRESS;

#ifdef __cplusplus
}
#endif
