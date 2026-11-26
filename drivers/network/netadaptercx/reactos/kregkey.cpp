/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Registry key wrapper members the framework calls
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <ntosp.h>
#include <KNew.h>
#include <KRegKey.h>

_Use_decl_annotations_
PAGED
NTSTATUS
KRegKey::Open(
    ACCESS_MASK DesiredAccess,
    PCUNICODE_STRING Name,
    HANDLE ParentKey)
{
    OBJECT_ATTRIBUTES attributes;
    HANDLE key;
    NTSTATUS status;

    PAGED_CODE();

    InitializeObjectAttributes(&attributes,
                               const_cast<PUNICODE_STRING>(Name),
                               OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE,
                               ParentKey,
                               nullptr);

    status = ZwOpenKey(&key, DesiredAccess, &attributes);
    if (!NT_SUCCESS(status))
        return status;

    reset(key);
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
PAGED
NTSTATUS
KRegKey::Open(
    ACCESS_MASK DesiredAccess,
    PCWSTR Name,
    HANDLE ParentKey)
{
    UNICODE_STRING name;
    NTSTATUS status;

    PAGED_CODE();

    status = RtlUnicodeStringInit(&name, Name);
    if (!NT_SUCCESS(status))
        return status;

    return Open(DesiredAccess, &name, ParentKey);
}

_Use_decl_annotations_
PAGED
NTSTATUS
KRegKey::QueryValueUlong(
    PCUNICODE_STRING Name,
    ULONG *Value)
{
    UCHAR buffer[FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION, Data) + sizeof(ULONG)];
    PKEY_VALUE_PARTIAL_INFORMATION information;
    ULONG resultLength;
    NTSTATUS status;

    PAGED_CODE();

    information = reinterpret_cast<PKEY_VALUE_PARTIAL_INFORMATION>(buffer);
    status = ZwQueryValueKey(get(),
                             const_cast<PUNICODE_STRING>(Name),
                             KeyValuePartialInformation,
                             information,
                             sizeof(buffer),
                             &resultLength);
    if (!NT_SUCCESS(status))
        return status;

    if (information->Type != REG_DWORD || information->DataLength != sizeof(ULONG))
        return STATUS_OBJECT_TYPE_MISMATCH;

    RtlCopyMemory(Value, information->Data, sizeof(*Value));
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
PAGED
NTSTATUS
KRegKey::QueryValueUlong(
    PCWSTR Name,
    ULONG *Value)
{
    UNICODE_STRING name;
    NTSTATUS status;

    PAGED_CODE();

    status = RtlUnicodeStringInit(&name, Name);
    if (!NT_SUCCESS(status))
        return status;

    return QueryValueUlong(&name, Value);
}
