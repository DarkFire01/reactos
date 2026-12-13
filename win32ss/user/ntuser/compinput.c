/*
 * PROJECT:     ReactOS Win32k subsystem
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Composition input sinks that route visual input to windows
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <win32k.h>
DBG_DEFAULT_CHANNEL(UserMisc);

/* Delivery targets a sink carries: mouse, keyboard, touch, pen and drop */
#define CI_TARGET_COUNT 5
#define CI_DROP_TARGET (CI_TARGET_COUNT - 1)

/* How a target delivers input */
#define CI_KIND_SESSION_POINTER 0
#define CI_KIND_SESSION_OTHER   1
#define CI_KIND_WINDOW          2
#define CI_KIND_ROUTED_WINDOW   3
#define CI_KIND_DETACHED        4

/* Sizes user mode may describe a sink with */
#define CI_DESC_SIZE_SHORT 232
#define CI_DESC_SIZE_FULL  296

/* Sizes of the sink query */
#define CI_QUERY_SIZE_SHORT 20
#define CI_QUERY_SIZE_FULL  24

#define CI_FLAG_IMPLICIT 0x1

/* Rights on a sink handle */
#define CI_ACCESS_QUERY  0x0001
#define CI_ACCESS_MODIFY 0x0002
#define CI_ACCESS_ALL    (CI_ACCESS_QUERY | CI_ACCESS_MODIFY)

/* One delivery target, laid out the way user mode passes it */
typedef struct _CI_TARGET
{
    ULONG Kind;
    ULONG Reserved;
    ULONG64 Window;
    ULONG ProcessId;
    UCHAR Routing[36];
} CI_TARGET, *PCI_TARGET;

typedef struct _CI_SINK_DESC
{
    ULONG Size;
    ULONG ViewId;
    CI_TARGET Targets[CI_TARGET_COUNT];
    ULONG Flags;
    ULONG Reserved;
} CI_SINK_DESC, *PCI_SINK_DESC;

C_ASSERT(sizeof(CI_TARGET) == 56);
C_ASSERT(FIELD_OFFSET(CI_SINK_DESC, Targets) + CI_DROP_TARGET * sizeof(CI_TARGET) == CI_DESC_SIZE_SHORT);
C_ASSERT(FIELD_OFFSET(CI_SINK_DESC, Flags) == 288);
C_ASSERT(sizeof(CI_SINK_DESC) == CI_DESC_SIZE_FULL);

typedef struct _CI_SINK_QUERY
{
    ULONG Size;
    ULONG Kinds[CI_TARGET_COUNT];
} CI_SINK_QUERY, *PCI_SINK_QUERY;

C_ASSERT(sizeof(CI_SINK_QUERY) == CI_QUERY_SIZE_FULL);

/* Body of a composition object of the sink kind */
typedef struct _CI_SINK
{
    ULONG Kind;         /* COMPOSITION_KIND_INPUT_SINK */
    ULONG SessionId;
    ULONG Flags;
    LUID Id;
    ULONG ViewId;
    BOOLEAN Valid;
    PEPROCESS Creator;
    CI_TARGET Targets[CI_TARGET_COUNT];
    FLOAT Transform[16];
    ULONG64 Visual;     /* the visual the sink is set on, 0 for none */
} CI_SINK, *PCI_SINK;

static POBJECT_TYPE gCompositionObjectType;

/* The sink input over the desktop goes to */
static PCI_SINK gDesktopSink;
static LUID gDesktopSinkId;

static
BOOLEAN
CiIsDwm(VOID)
{
    return IntDwmIsProcess(PsGetCurrentProcess());
}

static
VOID
NTAPI
CiDeleteSink(
    _In_ PVOID Object)
{
    PCI_SINK Sink = Object;

    if (Sink->Kind != COMPOSITION_KIND_INPUT_SINK)
    {
        IntDcompDeleteSharedObject(Object);
        return;
    }

    Sink->Valid = FALSE;
    RtlZeroMemory(Sink->Targets, sizeof(Sink->Targets));
}

/* The type is made on first use so boot does not depend on it */
static
NTSTATUS
CiEnsureObjectType(VOID)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"Composition");
    OBJECT_TYPE_INITIALIZER Init;
    POBJECT_TYPE Type;
    NTSTATUS Status;

    if (gCompositionObjectType)
        return STATUS_SUCCESS;

    RtlZeroMemory(&Init, sizeof(Init));
    Init.Length = sizeof(Init);
    Init.GenericMapping.GenericRead = STANDARD_RIGHTS_READ | CI_ACCESS_QUERY;
    Init.GenericMapping.GenericWrite = STANDARD_RIGHTS_WRITE | CI_ACCESS_MODIFY;
    Init.GenericMapping.GenericExecute = STANDARD_RIGHTS_EXECUTE;
    Init.GenericMapping.GenericAll = STANDARD_RIGHTS_REQUIRED | CI_ACCESS_ALL;
    Init.ValidAccessMask = STANDARD_RIGHTS_ALL | CI_ACCESS_ALL;
    Init.PoolType = NonPagedPool;
    Init.DeleteProcedure = CiDeleteSink;

    Status = ObCreateObjectType(&Name, &Init, NULL, &Type);
    if (NT_SUCCESS(Status))
        gCompositionObjectType = Type;

    return Status;
}

/* A window handle with its low dword's top bit set came from another table */
static
BOOLEAN
CiLooksForeign(
    _In_ const CI_TARGET *Target)
{
    if (Target->Kind == CI_KIND_SESSION_POINTER ||
        Target->Kind == CI_KIND_SESSION_OTHER ||
        Target->Kind == CI_KIND_DETACHED)
    {
        return FALSE;
    }

    return ((ULONG)Target->Window & 0x80000000) != 0;
}

static
NTSTATUS
CiValidateDesc(
    _In_ const CI_SINK_DESC *Desc)
{
    ULONG Count;
    ULONG i;

    if (Desc->Size == CI_DESC_SIZE_FULL)
        Count = CI_TARGET_COUNT;
    else if (Desc->Size == CI_DESC_SIZE_SHORT)
        Count = CI_DROP_TARGET;
    else
        return STATUS_INVALID_PARAMETER;

    for (i = 0; i < Count; i++)
    {
        if (Desc->Targets[i].Kind > CI_KIND_DETACHED || CiLooksForeign(&Desc->Targets[i]))
            return STATUS_INVALID_PARAMETER;
    }

    return STATUS_SUCCESS;
}

/* Checks a window target against its window; the user lock must be held */
static
NTSTATUS
CiBindTarget(
    _In_ const CI_TARGET *Source,
    _Out_ PCI_TARGET Bound)
{
    PWND Window;

    RtlZeroMemory(Bound, sizeof(*Bound));

    switch (Source->Kind)
    {
        case CI_KIND_SESSION_POINTER:
        case CI_KIND_SESSION_OTHER:
            Bound->Kind = Source->Kind;
            return STATUS_SUCCESS;

        case CI_KIND_WINDOW:
        case CI_KIND_ROUTED_WINDOW:
            Window = UserGetWindowObject((HWND)(ULONG_PTR)Source->Window);
            if (!Window || !Window->head.pti)
                return STATUS_INVALID_PARAMETER;

            /* Routed targets must name the process that owns the window */
            if (Source->Kind == CI_KIND_ROUTED_WINDOW &&
                HandleToUlong(IntGetWndProcessId(Window)) != Source->ProcessId)
            {
                return STATUS_INVALID_PARAMETER;
            }

            *Bound = *Source;
            Bound->Reserved = 0;
            return STATUS_SUCCESS;

        case CI_KIND_DETACHED:
            ERR("Composition input needs a window to deliver to\n");
            return STATUS_INVALID_PARAMETER;

        default:
            return STATUS_INVALID_PARAMETER;
    }
}

static
NTSTATUS
CiInitSink(
    _Inout_ PCI_SINK Sink,
    _In_ const CI_SINK_DESC *Desc)
{
    NTSTATUS Status;
    ULONG i;

    for (i = 0; i < CI_TARGET_COUNT; i++)
    {
        Status = CiBindTarget(&Desc->Targets[i], &Sink->Targets[i]);
        if (!NT_SUCCESS(Status))
        {
            RtlZeroMemory(Sink->Targets, sizeof(Sink->Targets));
            return Status;
        }
    }

    for (i = 0; i < 4; i++)
        Sink->Transform[i * 5] = 1.0f;

    Sink->Creator = PsGetCurrentProcess();
    Sink->ViewId = Desc->ViewId;
    Sink->Valid = TRUE;
    return STATUS_SUCCESS;
}

static
NTSTATUS
CiCreateSink(
    _In_ const CI_SINK_DESC *Desc,
    _Out_ PHANDLE Handle)
{
    OBJECT_ATTRIBUTES Attributes;
    ACCESS_MASK Access;
    PCI_SINK Sink = NULL;
    NTSTATUS Status;

    *Handle = INVALID_HANDLE_VALUE;

    Status = CiValidateDesc(Desc);
    if (!NT_SUCCESS(Status))
        return Status;

    Status = CiEnsureObjectType();
    if (!NT_SUCCESS(Status))
        return Status;

    Access = CiIsDwm() ? CI_ACCESS_ALL : (GENERIC_READ | GENERIC_WRITE);

    InitializeObjectAttributes(&Attributes, NULL, 0, NULL, NULL);
    Status = ObCreateObject(KernelMode,
                            gCompositionObjectType,
                            &Attributes,
                            UserMode,
                            NULL,
                            sizeof(*Sink),
                            0,
                            0,
                            (PVOID *)&Sink);
    if (!NT_SUCCESS(Status))
        return Status;

    RtlZeroMemory(Sink, sizeof(*Sink));
    Sink->Kind = COMPOSITION_KIND_INPUT_SINK;
    Sink->SessionId = PsGetCurrentProcessSessionId();
    Sink->Flags = Desc->Flags;

    Status = ZwAllocateLocallyUniqueId(&Sink->Id);
    if (NT_SUCCESS(Status))
        Status = CiInitSink(Sink, Desc);

    if (!NT_SUCCESS(Status))
    {
        ObDereferenceObject(Sink);
        return Status;
    }

    return ObInsertObject(Sink, NULL, Access, 0, NULL, Handle);
}

/**
 * @brief
 * Makes an unnamed composition object of Size bytes, zeroed but for its
 * leading kind. The caller owns the one reference returned.
 */
NTSTATUS
FASTCALL
IntCompositionCreateObject(
    _In_ ULONG Kind,
    _In_ ULONG Size,
    _Out_ PVOID *Object)
{
    OBJECT_ATTRIBUTES Attributes;
    PVOID Body;
    PVOID Inserted;
    HANDLE Handle;
    NTSTATUS Status;

    *Object = NULL;
    if (Size < sizeof(ULONG))
        return STATUS_INVALID_PARAMETER;

    Status = CiEnsureObjectType();
    if (!NT_SUCCESS(Status))
        return Status;

    InitializeObjectAttributes(&Attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ObCreateObject(KernelMode, gCompositionObjectType, &Attributes, KernelMode, NULL, Size, 0, 0, &Body);
    if (!NT_SUCCESS(Status))
        return Status;

    RtlZeroMemory(Body, Size);
    *(PULONG)Body = Kind;

    /* Inserted so handles can be opened to it later; the kernel handle only bridges that */
    Status = ObInsertObject(Body, NULL, CI_ACCESS_ALL, 1, &Inserted, &Handle);
    if (!NT_SUCCESS(Status))
        return Status;

    ObCloseHandle(Handle, KernelMode);
    *Object = Inserted;
    return STATUS_SUCCESS;
}

/** @brief The composition object type, NULL until the first object is made. */
POBJECT_TYPE
FASTCALL
IntCompositionObjectType(VOID)
{
    return gCompositionObjectType;
}

/* Takes a reference on a live sink; only its creator and the DWM may use it */
static
NTSTATUS
CiReferenceSink(
    _In_ HANDLE Handle,
    _In_ ACCESS_MASK Access,
    _In_ KPROCESSOR_MODE Mode,
    _Out_ PCI_SINK *Sink)
{
    PCI_SINK Object = NULL;
    NTSTATUS Status;

    *Sink = NULL;

    if (!gCompositionObjectType)
        return STATUS_INVALID_HANDLE;

    Status = ObReferenceObjectByHandle(Handle, Access, gCompositionObjectType, Mode, (PVOID *)&Object, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Object->Kind != COMPOSITION_KIND_INPUT_SINK || !Object->Valid)
        Status = STATUS_INVALID_HANDLE;
    else if (Object->SessionId != PsGetCurrentProcessSessionId())
        Status = STATUS_ACCESS_DENIED;
    else if (Mode == UserMode && Object->Creator != PsGetCurrentProcess() && !CiIsDwm())
        Status = STATUS_NOT_SUPPORTED;

    if (!NT_SUCCESS(Status))
    {
        ObDereferenceObject(Object);
        return Status;
    }

    *Sink = Object;
    return STATUS_SUCCESS;
}

static
NTSTATUS
CiCreateFromUser(
    _In_opt_ PVOID UserDesc,
    _In_ BOOLEAN Implicit,
    _Out_opt_ PHANDLE UserHandle)
{
    CI_SINK_DESC Desc;
    HANDLE Handle = INVALID_HANDLE_VALUE;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Size = 0;

    RtlZeroMemory(&Desc, sizeof(Desc));

    if (!UserDesc)
        Status = STATUS_INVALID_PARAMETER;

    if (NT_SUCCESS(Status))
    {
        _SEH2_TRY
        {
            ProbeForRead(UserDesc, sizeof(ULONG), 1);
            Size = *(volatile ULONG *)UserDesc;

            /* Older callers leave out the drop target and the flags */
            if (Size < CI_DESC_SIZE_FULL)
            {
                ProbeForRead(UserDesc, CI_DESC_SIZE_SHORT, 1);
                RtlCopyMemory(&Desc, UserDesc, CI_DESC_SIZE_SHORT);
                Desc.Targets[CI_DROP_TARGET].Kind = CI_KIND_SESSION_POINTER;
                Desc.Flags = Implicit ? CI_FLAG_IMPLICIT : 0;
            }
            else
            {
                ProbeForRead(UserDesc, sizeof(Desc), 1);
                RtlCopyMemory(&Desc, UserDesc, sizeof(Desc));
                if (Implicit)
                    Desc.Flags |= CI_FLAG_IMPLICIT;
            }
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;

        Desc.Size = CI_DESC_SIZE_FULL;
    }

    if (NT_SUCCESS(Status))
    {
        UserEnterExclusive();
        Status = CiCreateSink(&Desc, &Handle);
        UserLeave();
    }

    if (UserHandle)
    {
        _SEH2_TRY
        {
            ProbeForWrite(UserHandle, sizeof(*UserHandle), 1);
            *UserHandle = Handle;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }
    else
    {
        Status = STATUS_INVALID_PARAMETER;
    }

    if (!NT_SUCCESS(Status) && Handle != INVALID_HANDLE_VALUE)
        NtClose(Handle);

    return Status;
}

/**
 * @brief
 * Creates a composition input sink from a 232 or 296 byte description.
 */
NTSTATUS
APIENTRY
NtCreateCompositionInputSink(
    _In_opt_ PVOID Description,
    _Out_opt_ PHANDLE SinkHandle)
{
    return CiCreateFromUser(Description, FALSE, SinkHandle);
}

/**
 * @brief
 * Creates a composition input sink marked as implicit.
 */
NTSTATUS
APIENTRY
NtCreateImplicitCompositionInputSink(
    _In_opt_ PVOID Description,
    _Out_opt_ PHANDLE SinkHandle)
{
    return CiCreateFromUser(Description, TRUE, SinkHandle);
}

NTSTATUS
APIENTRY
NtCloseCompositionInputSink(
    _In_ HANDLE SinkHandle)
{
    return NtClose(SinkHandle);
}

/**
 * @brief
 * Retired; callers duplicate the handle instead.
 */
NTSTATUS
APIENTRY
NtDuplicateCompositionInputSink(
    _In_ HANDLE SinkHandle,
    _In_ HANDLE TargetProcess,
    _Out_opt_ PHANDLE NewSinkHandle)
{
    UNREFERENCED_PARAMETER(SinkHandle);
    UNREFERENCED_PARAMETER(TargetProcess);
    UNREFERENCED_PARAMETER(NewSinkHandle);

    return STATUS_NOT_SUPPORTED;
}

/**
 * @brief
 * Replaces the drop target of a sink and returns the sink's identifier.
 */
NTSTATUS
APIENTRY
NtCompositionSetDropTarget(
    _In_ HANDLE SinkHandle,
    _In_opt_ PVOID Target,
    _Out_opt_ PLUID SinkId)
{
    CI_TARGET Source;
    CI_TARGET Bound;
    PCI_SINK Sink;
    NTSTATUS Status = STATUS_SUCCESS;
    LUID Id;

    if (!Target)
        return STATUS_INVALID_PARAMETER;

    _SEH2_TRY
    {
        ProbeForRead(Target, sizeof(Source), 1);
        RtlCopyMemory(&Source, Target, sizeof(Source));
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    UserEnterExclusive();

    Status = CiReferenceSink(SinkHandle, CI_ACCESS_MODIFY, UserMode, &Sink);
    if (NT_SUCCESS(Status))
    {
        Id = Sink->Id;

        /* The old target goes away even when the new one is refused */
        RtlZeroMemory(&Sink->Targets[CI_DROP_TARGET], sizeof(Sink->Targets[CI_DROP_TARGET]));
        Status = CiBindTarget(&Source, &Bound);
        if (NT_SUCCESS(Status))
            Sink->Targets[CI_DROP_TARGET] = Bound;

        ObDereferenceObject(Sink);
    }

    UserLeave();

    if (NT_SUCCESS(Status) && SinkId)
    {
        _SEH2_TRY
        {
            ProbeForWrite(SinkId, sizeof(*SinkId), 1);
            *SinkId = Id;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
    }

    return Status;
}

NTSTATUS
APIENTRY
NtQueryCompositionInputSinkLuid(
    _In_ HANDLE SinkHandle,
    _Out_ PLUID SinkId)
{
    PCI_SINK Sink;
    NTSTATUS Status;
    LUID Id;

    Status = CiReferenceSink(SinkHandle, CI_ACCESS_QUERY, UserMode, &Sink);
    if (!NT_SUCCESS(Status))
        return Status;

    Id = Sink->Id;
    ObDereferenceObject(Sink);

    _SEH2_TRY
    {
        ProbeForWrite(SinkId, sizeof(*SinkId), 1);
        *SinkId = Id;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    return Status;
}

NTSTATUS
APIENTRY
NtQueryCompositionInputSinkViewId(
    _In_ HANDLE SinkHandle,
    _Out_ PULONG ViewId)
{
    PCI_SINK Sink;
    NTSTATUS Status;
    ULONG Value;

    Status = CiReferenceSink(SinkHandle, CI_ACCESS_QUERY, UserMode, &Sink);
    if (!NT_SUCCESS(Status))
        return Status;

    Value = Sink->ViewId;
    ObDereferenceObject(Sink);

    _SEH2_TRY
    {
        ProbeForWrite(ViewId, sizeof(*ViewId), 1);
        *ViewId = Value;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    return Status;
}

NTSTATUS
APIENTRY
NtQueryCompositionInputIsImplicit(
    _In_ HANDLE SinkHandle,
    _Out_ PBOOL Implicit)
{
    PCI_SINK Sink;
    NTSTATUS Status;
    BOOL Value;

    Status = CiReferenceSink(SinkHandle, CI_ACCESS_QUERY, UserMode, &Sink);
    if (!NT_SUCCESS(Status))
        return Status;

    Value = (Sink->Flags & CI_FLAG_IMPLICIT) != 0;
    ObDereferenceObject(Sink);

    _SEH2_TRY
    {
        ProbeForWrite(Implicit, sizeof(*Implicit), 1);
        *Implicit = Value;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    return Status;
}

/**
 * @brief
 * Reports how each target of a sink delivers input. DWM only.
 */
NTSTATUS
APIENTRY
NtQueryCompositionInputSink(
    _In_ HANDLE SinkHandle,
    _Inout_ PVOID Query)
{
    CI_SINK_QUERY Result;
    PCI_SINK Sink;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Size = 0;
    ULONG i;

    if (!CiIsDwm())
        return STATUS_ACCESS_DENIED;

    _SEH2_TRY
    {
        ProbeForRead(Query, sizeof(ULONG), 1);
        Size = *(volatile ULONG *)Query;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        _SEH2_YIELD(return _SEH2_GetExceptionCode());
    }
    _SEH2_END;

    if (Size != CI_QUERY_SIZE_SHORT && Size != CI_QUERY_SIZE_FULL)
        return STATUS_INVALID_PARAMETER;

    Status = CiReferenceSink(SinkHandle, CI_ACCESS_QUERY, UserMode, &Sink);
    if (!NT_SUCCESS(Status))
        return Status;

    Result.Size = CI_QUERY_SIZE_SHORT;
    for (i = 0; i < CI_TARGET_COUNT; i++)
        Result.Kinds[i] = Sink->Targets[i].Kind;

    ObDereferenceObject(Sink);

    _SEH2_TRY
    {
        ProbeForWrite(Query, Size, 1);
        RtlCopyMemory(Query, &Result, Size);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    return Status;
}

/**
 * @brief
 * Returns the target used for an input type (1 to 5) and the sink transform. DWM only.
 */
NTSTATUS
APIENTRY
NtQueryCompositionInputQueueAndTransform(
    _In_ HANDLE SinkHandle,
    _In_ ULONG InputType,
    _Out_ PVOID Target,
    _Out_ PVOID Transform)
{
    CI_TARGET Args;
    FLOAT Matrix[16];
    PCI_SINK Sink;
    NTSTATUS Status = STATUS_SUCCESS;

    if (!CiIsDwm())
        return STATUS_ACCESS_DENIED;

    Status = CiReferenceSink(SinkHandle, CI_ACCESS_QUERY, UserMode, &Sink);
    if (!NT_SUCCESS(Status))
        return Status;

    RtlZeroMemory(&Args, sizeof(Args));
    if (InputType >= 1 && InputType <= CI_TARGET_COUNT)
        Args = Sink->Targets[InputType - 1];

    RtlCopyMemory(Matrix, Sink->Transform, sizeof(Matrix));
    ObDereferenceObject(Sink);

    _SEH2_TRY
    {
        ProbeForWrite(Target, sizeof(Args), 1);
        RtlCopyMemory(Target, &Args, sizeof(Args));
        ProbeForWrite(Transform, sizeof(Matrix), 1);
        RtlCopyMemory(Transform, Matrix, sizeof(Matrix));
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    return Status;
}

/**
 * @brief
 * Finds the window an input type (1 to 5) of a sink goes to. Routed is TRUE
 * when the target also carries routing information. The user lock must be held.
 */
NTSTATUS
FASTCALL
IntCompInputWindowForType(
    _In_ PVOID SinkObject,
    _In_ ULONG InputType,
    _Out_ HWND *Window,
    _Out_opt_ PBOOLEAN Routed)
{
    PCI_SINK Sink = SinkObject;
    PCI_TARGET Target;

    *Window = NULL;
    if (Routed)
        *Routed = FALSE;

    if (InputType < 1 || InputType > CI_TARGET_COUNT)
        return STATUS_INVALID_PARAMETER;

    if (!Sink || !Sink->Valid)
        return STATUS_INVALID_HANDLE;

    Target = &Sink->Targets[InputType - 1];
    if (Target->Kind != CI_KIND_WINDOW && Target->Kind != CI_KIND_ROUTED_WINDOW)
        return STATUS_SUCCESS;

    if (!UserGetWindowObject((HWND)(ULONG_PTR)Target->Window))
        return STATUS_INVALID_HANDLE;

    *Window = (HWND)(ULONG_PTR)Target->Window;
    if (Routed)
        *Routed = (Target->Kind == CI_KIND_ROUTED_WINDOW);

    return STATUS_SUCCESS;
}

/**
 * @brief
 * Window that desktop input of a type (1 to 5) goes to, or NULL when no
 * desktop sink is set. The user lock must be held.
 */
HWND
FASTCALL
IntCompInputDesktopWindow(
    _In_ ULONG InputType)
{
    HWND Window = NULL;

    if (gDesktopSink)
        IntCompInputWindowForType(gDesktopSink, InputType, &Window, NULL);

    return Window;
}

/**
 * @brief
 * Makes a sink the target of desktop input, or clears it when SinkHandle is
 * NULL. The previous sink is always dropped.
 */
BOOL
FASTCALL
IntCompInputSetDesktopSink(
    _In_opt_ HANDLE SinkHandle,
    _In_ PLUID SinkId)
{
    PCI_SINK Sink = NULL;
    BOOL Result = TRUE;

    UserEnterExclusive();

    if (gDesktopSink)
    {
        ObDereferenceObject(gDesktopSink);
        gDesktopSink = NULL;
        gDesktopSinkId.LowPart = 0;
        gDesktopSinkId.HighPart = 0;
    }

    if (SinkHandle)
    {
        if (NT_SUCCESS(CiReferenceSink(SinkHandle, CI_ACCESS_QUERY, UserMode, &Sink)))
        {
            gDesktopSink = Sink;
            gDesktopSinkId = *SinkId;
        }
        else
        {
            TRACE("Desktop input sink %p refused\n", SinkHandle);
            Result = FALSE;
        }
    }

    UserLeave();
    return Result;
}

/**
 * @brief
 * Sets the sink a visual delivers input to. Current holds the visual's sink
 * reference and is replaced; a sink already set on another visual is refused.
 * The user lock must be held.
 */
NTSTATUS
FASTCALL
IntCompInputAttachVisual(
    _In_opt_ HANDLE SinkHandle,
    _In_ ULONG64 Visual,
    _Inout_ PVOID *Current)
{
    PCI_SINK Sink = NULL;
    NTSTATUS Status;

    if (SinkHandle)
    {
        Status = CiReferenceSink(SinkHandle, CI_ACCESS_QUERY, UserMode, &Sink);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    if (Sink && Sink == *Current)
    {
        ObDereferenceObject(Sink);
        return STATUS_SUCCESS;
    }

    if (Sink)
    {
        if (Sink->Visual && Sink->Visual != Visual)
        {
            ObDereferenceObject(Sink);
            return STATUS_UNSUCCESSFUL;
        }
        Sink->Visual = Visual;
    }

    IntCompInputDetachVisual(Current);
    *Current = Sink;
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Lets go of the sink a visual held. The user lock must be held.
 */
VOID
FASTCALL
IntCompInputDetachVisual(
    _Inout_ PVOID *Current)
{
    PCI_SINK Sink = *Current;

    if (!Sink)
        return;

    *Current = NULL;
    Sink->Visual = 0;
    ObDereferenceObject(Sink);
}

/* The sink over a point of the window hit testing found, or the desktop sink over the desktop */
static
PCI_SINK
CiSinkFromPoint(
    _In_ PWND Hit,
    _In_ POINT Point)
{
    PCI_SINK Sink = IntDcompSinkFromPoint(Hit, Point);

    if (!Sink && Hit == UserGetDesktopWindow())
        Sink = gDesktopSink;
    return Sink;
}

/* Where a sink sends input of a type, or Hit when it sends it nowhere */
static
PWND
CiRouteFromSink(
    _In_opt_ PCI_SINK Sink,
    _In_ PWND Hit,
    _In_ ULONG InputType)
{
    HWND Window = NULL;
    PWND Found;

    if (Sink)
        IntCompInputWindowForType(Sink, InputType, &Window, NULL);
    if (!Window)
        return Hit;

    Found = ValidateHwndNoErr(Window);
    return Found ? Found : Hit;
}

/**
 * @brief
 * The window input of a type (1 to 5) at a screen point goes to. The window
 * found by hit testing loses the input to a sink set on a composition visual
 * over the point, or on the desktop when the point is over it. The user lock
 * must be held.
 */
PWND
FASTCALL
IntCompInputWindowFromPoint(
    _In_ PWND Hit,
    _In_ POINT Point,
    _In_ ULONG InputType)
{
    return CiRouteFromSink(CiSinkFromPoint(Hit, Point), Hit, InputType);
}

/**
 * @brief
 * The window whose queue gets mouse input at a screen point when nothing has
 * capture. The input goes to the top level window under the point unless a
 * sink over the client area of the deepest window there sends it to a window,
 * which may belong to another thread. No window is asked for its hit test,
 * as that is left to the thread that takes the input.
 *
 * @param[out] ViewId
 * Receives the view of the sink that took the input, 0 for none.
 */
PWND
FASTCALL
IntCompInputQueueWindowFromPoint(
    _In_ PWND TopLevel,
    _In_ POINT Point,
    _Out_opt_ PULONG ViewId)
{
    PWND Hit = TopLevel;
    PWND Child;
    PCI_SINK Sink;

    if (ViewId)
        *ViewId = 0;

    while (!(Hit->style & WS_MINIMIZE) && RECTL_bPointInRect(&Hit->rcClient, Point.x, Point.y))
    {
        for (Child = Hit->spwndChild; Child; Child = Child->spwndNext)
        {
            POINT Local = UserDpiScreenPointToWindow(Child, Point);

            if ((Child->style & (WS_VISIBLE | WS_DISABLED)) != WS_VISIBLE)
                continue;
            if ((Child->ExStyle & (WS_EX_LAYERED | WS_EX_TRANSPARENT)) == (WS_EX_LAYERED | WS_EX_TRANSPARENT))
                continue;
            if (IntPtInWindow(Child, Local.x, Local.y))
                break;
        }
        if (!Child)
            break;
        Hit = Child;
    }

    /* Sinks take client area input only */
    if (Hit != UserGetDesktopWindow() && !RECTL_bPointInRect(&Hit->rcClient, Point.x, Point.y))
        return TopLevel;

    Sink = CiSinkFromPoint(Hit, Point);
    if (Sink && ViewId)
        *ViewId = Sink->ViewId;
    return CiRouteFromSink(Sink, TopLevel, 1);
}

/**
 * @brief
 * Tells the InputAttempted listeners of a view that input was aimed at it,
 * through the named event inputhost waits on for the view.
 */
VOID
FASTCALL
IntCompInputSignalAttempt(
    _In_ ULONG ViewId)
{
    WCHAR Buffer[96];
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;
    HANDLE Event;
    ULONG SessionId;
    NTSTATUS Status;

    if (!ViewId)
        return;

    SessionId = PsGetCurrentProcessSessionId();
    if (SessionId)
    {
        Status = RtlStringCbPrintfW(Buffer, sizeof(Buffer),
                                    L"\\Sessions\\%lu\\BaseNamedObjects\\InputHost.InputAttempted.%lu",
                                    SessionId, ViewId);
    }
    else
    {
        Status = RtlStringCbPrintfW(Buffer, sizeof(Buffer),
                                    L"\\BaseNamedObjects\\InputHost.InputAttempted.%lu", ViewId);
    }
    if (!NT_SUCCESS(Status))
        return;

    RtlInitUnicodeString(&Name, Buffer);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    Status = ZwOpenEvent(&Event, EVENT_MODIFY_STATE, &Attributes);
    if (!NT_SUCCESS(Status))
        return;

    ZwSetEvent(Event, NULL);
    ZwClose(Event);
}

/* EOF */
