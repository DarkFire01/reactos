/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     C++ runtime support and globals the Windows build gets from static libraries
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <ndis.h>
#include <wdf.h>
#include <netiodef.h>
#include <new.h>
#include <KNew.h>
#include <initguid.h>
#include <devpkey.h>

/* Global allocations come back zeroed, like ExAllocatePool2 in the Windows runtime */

namespace std
{
const nothrow_t nothrow{};
}

#define NETCX_GLOBAL_POOL_TAG 'xCdN'

void *
__cdecl
operator new(
    _In_ size_t Size,
    _In_ std::nothrow_t const &) noexcept
{
    return ExAllocatePool2(POOL_FLAG_NON_PAGED, Size, NETCX_GLOBAL_POOL_TAG);
}

void *
__cdecl
operator new[](
    _In_ size_t Size,
    _In_ std::nothrow_t const &) noexcept
{
    return ExAllocatePool2(POOL_FLAG_NON_PAGED, Size, NETCX_GLOBAL_POOL_TAG);
}

PAGED
void *
__cdecl
operator new(
    _In_ size_t Size,
    _In_ std::nothrow_t const &,
    _In_ ULONG Tag)
{
    return ExAllocatePool2(POOL_FLAG_PAGED, Size, Tag);
}

PAGED
void *
__cdecl
operator new[](
    _In_ size_t Size,
    _In_ std::nothrow_t const &,
    _In_ ULONG Tag)
{
    return ExAllocatePool2(POOL_FLAG_PAGED, Size, Tag);
}

PAGED
void
__cdecl
operator delete(
    _In_opt_ void *Pointer,
    _In_ ULONG Tag)
{
    UNREFERENCED_PARAMETER(Tag);

    if (Pointer != nullptr)
        ExFreePoolWithTag(Pointer, 0);
}

PAGED
void
__cdecl
operator delete[](
    _In_opt_ void *Pointer,
    _In_ ULONG Tag)
{
    UNREFERENCED_PARAMETER(Tag);

    if (Pointer != nullptr)
        ExFreePoolWithTag(Pointer, 0);
}

void
__cdecl
operator delete(
    _In_opt_ void *Pointer)
{
    if (Pointer != nullptr)
        ExFreePoolWithTag(Pointer, 0);
}

PAGEDX
void
__cdecl
operator delete[](
    _In_opt_ void *Pointer)
{
    if (Pointer != nullptr)
        ExFreePoolWithTag(Pointer, 0);
}

void
__cdecl
operator delete(
    _In_opt_ void *Pointer,
    _In_ size_t Size)
{
    UNREFERENCED_PARAMETER(Size);

    if (Pointer != nullptr)
        ExFreePoolWithTag(Pointer, 0);
}

void
__cdecl
operator delete[](
    _In_opt_ void *Pointer,
    _In_ size_t Size)
{
    UNREFERENCED_PARAMETER(Size);

    if (Pointer != nullptr)
        ExFreePoolWithTag(Pointer, 0);
}

/* NPI module of the NDIS translator, registered with the packet monitor client */
EXTERN_C
const NPI_MODULEID NPI_MS_NDIS_TRANSLATOR_MODULEID =
{
    sizeof(NPI_MODULEID),
    MIT_GUID,
    { 0xeb004a00 + 51, 0x9b1a, 0x11d4, { 0x91, 0x23, 0x00, 0x50, 0x04, 0x77, 0x59, 0xbc } }
};

/* The NBL translator is linked into the framework, so it shares its driver object */
PDRIVER_OBJECT
GetTranslatorDriverObject(VOID)
{
    return WdfDriverWdmGetDriverObject(WdfGetDriver());
}

/* Windows asks the DPC watchdog. ReactOS has none, so a DPC never has to yield early. */
EXTERN_C
BOOLEAN
NTAPI
NetCxKeShouldYieldProcessor(VOID)
{
    return FALSE;
}
