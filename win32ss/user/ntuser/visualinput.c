/*
 * PROJECT:     ReactOS Win32k subsystem
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Composition visual input routing
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <win32k.h>
DBG_DEFAULT_CHANNEL(UserMisc);

NTSYSAPI
NTSTATUS
NTAPI
RtlCapabilityCheck(
    _In_opt_ HANDLE Token,
    _In_ PCUNICODE_STRING CapabilityName,
    _Out_ PBOOLEAN HasCapability);

#define TAG_VISUAL_POINTS 'vnCU'

typedef struct _VISUAL_POINT
{
    FLOAT X;
    FLOAT Y;
} VISUAL_POINT, *PVISUAL_POINT;

/**
 * @brief
 * Tells whether the calling process switched to OneCore coordinate transforms.
 */
BOOL
APIENTRY
NtIsOneCoreTransformMode(VOID)
{
    PPROCESSINFO ppi = PsGetCurrentProcessWin32Process();

    return ppi ? ppi->OneCoreTransformMode : FALSE;
}

/**
 * @brief
 * Switches the calling process to OneCore coordinate transforms for good.
 */
BOOL
APIENTRY
NtEnableOneCoreTransformMode(VOID)
{
    PPROCESSINFO ppi = PsGetCurrentProcessWin32Process();

    if (ppi)
        ppi->OneCoreTransformMode = TRUE;

    return TRUE;
}

/**
 * @brief
 * Points input at the desktop to a composition visual, or stops doing so
 * when CompositionObject is NULL.
 */
BOOL
APIENTRY
NtUserSetDesktopVisualInputSink(
    _In_opt_ HANDLE CompositionObject,
    _In_opt_ PLUID VisualId)
{
    UNICODE_STRING Capability = RTL_CONSTANT_STRING(L"shellExperienceComposer");
    PPROCESSINFO ppi;
    BOOLEAN Allowed = FALSE;
    NTSTATUS Status;
    LUID Id = {0};

    Status = RtlCapabilityCheck(NULL, &Capability, &Allowed);
    if (NT_SUCCESS(Status) && !Allowed)
        Status = STATUS_ACCESS_DENIED;
    if (!NT_SUCCESS(Status))
    {
        SetLastNtError(Status);
        return FALSE;
    }

    ppi = PsGetCurrentProcessWin32Process();
    if (!ppi || ppi->ImmersiveType != IMMERSIVE_PROCESS_APP)
    {
        EngSetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }

    if (!CompositionObject)
        return IntCompInputSetDesktopSink(NULL, &Id);

    _SEH2_TRY
    {
        ProbeForRead(VisualId, sizeof(*VisualId), sizeof(ULONG));
        Id = *VisualId;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
        _SEH2_YIELD(return FALSE);
    }
    _SEH2_END;

    return IntCompInputSetDesktopSink(CompositionObject, &Id);
}

/**
 * @brief
 * Maps points from the space of one composition visual to another. A NULL
 * identifier stands for screen space.
 */
BOOL
APIENTRY
NtUserMapPointsByVisualIdentifier(
    _In_opt_ PLUID FromVisual,
    _In_opt_ PLUID ToVisual,
    _In_ ULONG Count,
    _In_reads_(Count) PVOID Points,
    _Out_writes_(Count) PVOID MappedPoints)
{
    ULONGLONG Bytes = (ULONGLONG)Count * sizeof(VISUAL_POINT);
    PVISUAL_POINT Buffer = NULL;
    BOOLEAN HasFrom = FALSE;
    BOOLEAN HasTo = FALSE;
    NTSTATUS Status = STATUS_SUCCESS;
    LUID From;
    LUID To;

    if (Bytes > MAXULONG)
    {
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }

    if (!Bytes)
        return TRUE;

    Buffer = ExAllocatePoolWithQuotaTag(PagedPool | POOL_QUOTA_FAIL_INSTEAD_OF_RAISE, (SIZE_T)Bytes, TAG_VISUAL_POINTS);
    if (!Buffer)
    {
        EngSetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }

    _SEH2_TRY
    {
        if (FromVisual)
        {
            ProbeForRead(FromVisual, sizeof(*FromVisual), 1);
            From = *FromVisual;
            HasFrom = TRUE;
        }

        if (ToVisual)
        {
            ProbeForRead(ToVisual, sizeof(*ToVisual), 1);
            To = *ToVisual;
            HasTo = TRUE;
        }

        ProbeForRead(Points, (SIZE_T)Bytes, sizeof(ULONG));
        RtlCopyMemory(Buffer, Points, (SIZE_T)Bytes);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    /* No visual registers a transform, so only screen to screen maps */
    if (NT_SUCCESS(Status) && (HasFrom || HasTo))
    {
        TRACE("No transform for %lx:%lx or %lx:%lx\n",
              HasFrom ? From.LowPart : 0, HasFrom ? From.HighPart : 0,
              HasTo ? To.LowPart : 0, HasTo ? To.HighPart : 0);
        Status = STATUS_NOT_FOUND;
    }

    if (NT_SUCCESS(Status))
    {
        _SEH2_TRY
        {
            ProbeForWrite(MappedPoints, (SIZE_T)Bytes, sizeof(ULONG));
            RtlCopyMemory(MappedPoints, Buffer, (SIZE_T)Bytes);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }

    ExFreePoolWithTag(Buffer, TAG_VISUAL_POINTS);

    if (!NT_SUCCESS(Status))
    {
        SetLastNtError(Status);
        return FALSE;
    }

    return TRUE;
}

/* EOF */
