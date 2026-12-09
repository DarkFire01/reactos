/*
 * PROJECT:     ReactOS Runtime Library
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     ALPC message attribute buffer helpers shared by ntdll and the kernel
 */

#include <rtl.h>
#define NDEBUG
#include <debug.h>

/* Attribute bodies follow the header from the highest flag bit down */
static const struct
{
    ULONG Flag;
    ULONG Size;
} RtlpAlpcAttributeSizes[] =
{
    { ALPC_MESSAGE_SECURITY_ATTRIBUTE, sizeof(ALPC_SECURITY_ATTR) },
    { ALPC_MESSAGE_VIEW_ATTRIBUTE, sizeof(ALPC_DATA_VIEW_ATTR) },
    { ALPC_MESSAGE_CONTEXT_ATTRIBUTE, sizeof(ALPC_CONTEXT_ATTR) },
    { ALPC_MESSAGE_HANDLE_ATTRIBUTE, sizeof(ALPC_HANDLE_ATTR) },
    { ALPC_MESSAGE_TOKEN_ATTRIBUTE, sizeof(ALPC_TOKEN_ATTR) },
    { ALPC_MESSAGE_DIRECT_ATTRIBUTE, sizeof(ALPC_DIRECT_ATTR) },
    { ALPC_MESSAGE_WORK_ON_BEHALF_ATTRIBUTE, sizeof(ALPC_WORK_ON_BEHALF_ATTR) },
};

#ifdef _WIN64
C_ASSERT(sizeof(ALPC_SECURITY_ATTR) == 0x18);
C_ASSERT(sizeof(ALPC_DATA_VIEW_ATTR) == 0x20);
C_ASSERT(sizeof(ALPC_CONTEXT_ATTR) == 0x20);
C_ASSERT(sizeof(ALPC_HANDLE_ATTR) == 0x18);
C_ASSERT(sizeof(ALPC_TOKEN_ATTR) == 0x18);
C_ASSERT(sizeof(ALPC_DIRECT_ATTR) == 0x08);
C_ASSERT(sizeof(ALPC_WORK_ON_BEHALF_ATTR) == 0x08);
#endif

ULONG
NTAPI
AlpcGetHeaderSize(
    _In_ ULONG Flags)
{
    ULONG Size = sizeof(ALPC_MESSAGE_ATTRIBUTES);
    ULONG i;

    for (i = 0; i < RTL_NUMBER_OF(RtlpAlpcAttributeSizes); i++)
    {
        if (Flags & RtlpAlpcAttributeSizes[i].Flag)
            Size += RtlpAlpcAttributeSizes[i].Size;
    }

    return Size;
}

NTSTATUS
NTAPI
AlpcInitializeMessageAttribute(
    _In_ ULONG AttributeFlags,
    _Out_opt_ PALPC_MESSAGE_ATTRIBUTES Buffer,
    _In_ SIZE_T BufferSize,
    _Out_ PSIZE_T RequiredBufferSize)
{
    SIZE_T Required = AlpcGetHeaderSize(AttributeFlags);

    *RequiredBufferSize = Required;
    if (BufferSize < Required)
        return STATUS_BUFFER_TOO_SMALL;

    if (Buffer)
    {
        Buffer->AllocatedAttributes = AttributeFlags;
        Buffer->ValidAttributes = 0;
    }

    return STATUS_SUCCESS;
}

PVOID
NTAPI
AlpcGetMessageAttribute(
    _In_ PALPC_MESSAGE_ATTRIBUTES Buffer,
    _In_ ULONG AttributeFlag)
{
    ULONG Allocated = Buffer->AllocatedAttributes;
    ULONG Higher;

    /* Exactly one attribute, and it has to be allocated in this buffer */
    if (!(Allocated & AttributeFlag) || (AttributeFlag & (AttributeFlag - 1)))
        return NULL;

    /* Everything above the requested bit sits in front of it */
    Higher = Allocated & ~((AttributeFlag << 1) - 1);
    return (PUCHAR)Buffer + AlpcGetHeaderSize(Higher);
}
