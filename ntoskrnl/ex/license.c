/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Product policy (license value) queries
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/*
 * The product policy is a blob of named values, the format the ProductPolicy
 * registry value uses. ReactOS loads none at boot; a driver may hand one in
 * with ExUpdateLicenseData and the queries read from it from then on.
 */

/* INCLUDES *******************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

/* DATA ***********************************************************************/

#define TAG_LICENSE                 'cLxE'
#define EXP_POLICY_END_MARKER       0x45
#define EXP_POLICY_MAXIMUM_SIZE     0x100000

typedef struct _EXP_POLICY_HEADER
{
    ULONG TotalSize;
    ULONG ValuesSize;
    ULONG EndMarkerSize;
    ULONG Reserved;
    ULONG Version;
} EXP_POLICY_HEADER, *PEXP_POLICY_HEADER;

typedef struct _EXP_POLICY_VALUE
{
    USHORT Size;
    USHORT NameSize;
    USHORT DataType;
    USHORT DataSize;
    ULONG Flags;
    ULONG Reserved;
} EXP_POLICY_VALUE, *PEXP_POLICY_VALUE;

static PEXP_POLICY_HEADER ExpPolicy;
static EX_PUSH_LOCK ExpPolicyLock;

/* PRIVATE FUNCTIONS **********************************************************/

static
VOID
ExpLockPolicy(
    _In_ BOOLEAN Exclusive)
{
    KeEnterCriticalRegion();
    if (Exclusive)
        ExAcquirePushLockExclusive(&ExpPolicyLock);
    else
        ExAcquirePushLockShared(&ExpPolicyLock);
}

static
VOID
ExpUnlockPolicy(
    _In_ BOOLEAN Exclusive)
{
    if (Exclusive)
        ExReleasePushLockExclusive(&ExpPolicyLock);
    else
        ExReleasePushLockShared(&ExpPolicyLock);
    KeLeaveCriticalRegion();
}

/**
 * @brief Checks that a policy blob is whole: its sizes agree and every value fits.
 */
static
BOOLEAN
ExpIsPolicyValid(
    _In_reads_bytes_(Size) const VOID *Policy,
    _In_ ULONG Size)
{
    const EXP_POLICY_HEADER *Header = Policy;
    const EXP_POLICY_VALUE *Value;
    ULONG Offset, End;

    if (Size < sizeof(*Header) + sizeof(ULONG))
        return FALSE;

    if (Header->TotalSize != Size || Header->EndMarkerSize != sizeof(ULONG) ||
        Header->ValuesSize != Size - sizeof(*Header) - sizeof(ULONG))
    {
        return FALSE;
    }

    End = sizeof(*Header) + Header->ValuesSize;
    if (*(const ULONG *)((const UCHAR *)Policy + End) != EXP_POLICY_END_MARKER)
        return FALSE;

    for (Offset = sizeof(*Header); Offset < End; Offset += Value->Size)
    {
        Value = (const EXP_POLICY_VALUE *)((const UCHAR *)Policy + Offset);
        if (End - Offset < sizeof(*Value) || Value->Size < sizeof(*Value) || Value->Size > End - Offset)
            return FALSE;

        if ((ULONG)sizeof(*Value) + Value->NameSize + Value->DataSize > Value->Size)
            return FALSE;
    }

    return TRUE;
}

/* Caller holds the lock */
static
const EXP_POLICY_VALUE *
ExpFindPolicyValue(
    _In_ PCUNICODE_STRING Name)
{
    const EXP_POLICY_VALUE *Value;
    UNICODE_STRING ValueName;
    ULONG Offset, End;

    if (!ExpPolicy)
        return NULL;

    End = sizeof(*ExpPolicy) + ExpPolicy->ValuesSize;
    for (Offset = sizeof(*ExpPolicy); Offset < End; Offset += Value->Size)
    {
        Value = (const EXP_POLICY_VALUE *)((PUCHAR)ExpPolicy + Offset);

        ValueName.Buffer = (PWCH)(Value + 1);
        ValueName.Length = ValueName.MaximumLength = Value->NameSize;
        if (RtlEqualUnicodeString(&ValueName, Name, TRUE))
            return Value;
    }

    return NULL;
}

/* PUBLIC FUNCTIONS ***********************************************************/

/**
 * @brief Replaces the product policy the license queries read.
 *
 * @param[in] PolicySize
 * Size of the blob, in bytes.
 *
 * @param[in] Policy
 * The policy, in the format of the ProductPolicy registry value.
 *
 * @return STATUS_INVALID_PARAMETER for a blob that is not a whole policy.
 */
NTSTATUS
NTAPI
ExUpdateLicenseData(
    _In_ ULONG PolicySize,
    _In_reads_bytes_(PolicySize) PVOID Policy)
{
    PEXP_POLICY_HEADER Copy, Previous;

    PAGED_CODE();

    if (!Policy || PolicySize > EXP_POLICY_MAXIMUM_SIZE || !ExpIsPolicyValid(Policy, PolicySize))
        return STATUS_INVALID_PARAMETER;

    Copy = ExAllocatePoolWithTag(PagedPool, PolicySize, TAG_LICENSE);
    if (!Copy)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlCopyMemory(Copy, Policy, PolicySize);

    ExpLockPolicy(TRUE);
    Previous = ExpPolicy;
    ExpPolicy = Copy;
    ExpUnlockPolicy(TRUE);

    if (Previous)
        ExFreePoolWithTag(Previous, TAG_LICENSE);

    return STATUS_SUCCESS;
}

/**
 * @brief
 * Reads a named value from the product policy.
 *
 * @param[in] ValueName
 * The name of the policy value.
 *
 * @param[out] Type
 * Optionally receives the registry type of the value.
 *
 * @param[out] Data
 * Optionally receives the value data.
 *
 * @param[in] DataSize
 * The size of @p Data, in bytes.
 *
 * @param[out] ResultDataSize
 * Receives the size of the value data.
 *
 * @return
 * STATUS_INVALID_PARAMETER for a missing name or output size,
 * STATUS_OBJECT_NAME_NOT_FOUND for a value the policy does not have and
 * STATUS_BUFFER_TOO_SMALL when the data does not fit.
 */
NTSTATUS
NTAPI
NtQueryLicenseValue(
    _In_ PUNICODE_STRING ValueName,
    _Out_opt_ PULONG Type,
    _Out_writes_bytes_to_opt_(DataSize, *ResultDataSize) PVOID Data,
    _In_ ULONG DataSize,
    _Out_ PULONG ResultDataSize)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    const EXP_POLICY_VALUE *Value;
    UNICODE_STRING CapturedName;
    PWCHAR NameBuffer = NULL;
    PUCHAR ValueData = NULL;
    ULONG ValueType = 0, ValueSize = 0;
    NTSTATUS Status;

    PAGED_CODE();

    if ((ValueName == NULL) || (ResultDataSize == NULL))
        return STATUS_INVALID_PARAMETER;

    _SEH2_TRY
    {
        if (PreviousMode != KernelMode)
        {
            CapturedName = ProbeForReadUnicodeString(ValueName);
            ProbeForWriteUlong(ResultDataSize);
            if (Type)
                ProbeForWriteUlong(Type);
            if (Data && DataSize)
                ProbeForWrite(Data, DataSize, sizeof(UCHAR));
        }
        else
        {
            CapturedName = *ValueName;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    if ((CapturedName.Buffer == NULL) || (CapturedName.Length < sizeof(WCHAR)))
        return STATUS_INVALID_PARAMETER;

    /* Work on a copy of the name, the caller's memory may change under us */
    NameBuffer = ExAllocatePoolWithTag(PagedPool, CapturedName.Length, TAG_LICENSE);
    if (!NameBuffer)
        return STATUS_INSUFFICIENT_RESOURCES;

    _SEH2_TRY
    {
        if (PreviousMode != KernelMode)
            ProbeForRead(CapturedName.Buffer, CapturedName.Length, sizeof(WCHAR));
        RtlCopyMemory(NameBuffer, CapturedName.Buffer, CapturedName.Length);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        ExFreePoolWithTag(NameBuffer, TAG_LICENSE);
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    CapturedName.Buffer = NameBuffer;
    CapturedName.MaximumLength = CapturedName.Length;

    ExpLockPolicy(FALSE);

    Value = ExpFindPolicyValue(&CapturedName);
    if (!Value)
    {
        Status = STATUS_OBJECT_NAME_NOT_FOUND;
    }
    else
    {
        ValueType = Value->DataType;
        ValueSize = Value->DataSize;
        Status = (!Data || DataSize < ValueSize) ? STATUS_BUFFER_TOO_SMALL : STATUS_SUCCESS;

        if (NT_SUCCESS(Status) && ValueSize)
        {
            ValueData = ExAllocatePoolWithTag(PagedPool, ValueSize, TAG_LICENSE);
            if (ValueData)
                RtlCopyMemory(ValueData, (PUCHAR)(Value + 1) + Value->NameSize, ValueSize);
            else
                Status = STATUS_INSUFFICIENT_RESOURCES;
        }
    }

    ExpUnlockPolicy(FALSE);
    ExFreePoolWithTag(NameBuffer, TAG_LICENSE);

    if (Status == STATUS_OBJECT_NAME_NOT_FOUND || Status == STATUS_INSUFFICIENT_RESOURCES)
        return Status;

    _SEH2_TRY
    {
        *ResultDataSize = ValueSize;
        if (Type)
            *Type = ValueType;
        if (ValueData)
            RtlCopyMemory(Data, ValueData, ValueSize);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (ValueData)
        ExFreePoolWithTag(ValueData, TAG_LICENSE);

    return Status;
}

/**
 * @brief Tells whether a developer license for the fast cache is installed.
 *
 * @return FALSE, ReactOS installs no developer license.
 */
BOOLEAN
NTAPI
ExQueryFastCacheDevLicense(VOID)
{
    return FALSE;
}

/* EOF */
