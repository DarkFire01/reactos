/*
 * PROJECT:     ReactOS Win32k subsystem
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     DirectComposition connections, channels and compositor batches
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <win32k.h>
#include <reactos/dcompprotocol.h>
#include <reactos/dwmport.h>
#include "../../gdi/ntgdi/dxgkfwd.h"

DBG_DEFAULT_CHANNEL(UserMisc);

#define TAG_DCOMP 'pmcD'

/* Handles a client may use for resources in one channel */
#define DCOMP_MAX_RESOURCES 65536

/* Largest shared section an animation's segments may live in */
#define DCOMP_MAX_SHARED_SECTION (16 * 1024 * 1024)

/* The compositor connection's handle; client connections get their process id */
#define DCOMP_COMPOSITOR_CONNECTION ((HANDLE)(ULONG_PTR)1)

/* Access to shared resource objects: reading lets a channel use one, all lets it change it */
#define DCOMP_SHARED_ACCESS_READ    0x0001
#define DCOMP_SHARED_ACCESS_ALL     0x0003

#ifndef DWM_TNP_RECTDESTINATION
#define DWM_TNP_RECTDESTINATION     0x00000001
#define DWM_TNP_RECTSOURCE          0x00000002
#define DWM_TNP_VISIBLE             0x00000008
#endif

/* Where a visual sits in its channel's tree, and what input hit testing reads of it */
typedef struct _DCOMP_NODE
{
    ULONG Parent;
    ULONG Bottom;           /* lowest child */
    ULONG Top;              /* highest child */
    ULONG Below;            /* sibling right under it */
    ULONG Above;            /* sibling right over it */
    BOOLEAN Hidden;
    BOOLEAN Transformed;
    DCOMP_MATRIX Transform;
    PVOID InputSink;        /* referenced composition input sink */
} DCOMP_NODE, *PDCOMP_NODE;

/* What a resource keeps so its commands to the compositor carry whole values */
typedef struct _DCOMP_RESOURCE
{
    ULONG Type;
    BOOLEAN ReadOnly;       /* opened from a shared handle without write access */
    PVOID SharedObject;     /* referenced shared resource object it stands for */
    DCOMP_NODE Node;
    union
    {
        struct
        {
            FLOAT Offset[3];
            FLOAT Size[2];
            FLOAT RelativeOffset[3];    /* parts of the parent's size added to the offset */
            FLOAT RelativeSize[2];      /* parts of the parent's size added to the size */
            DCOMP_RECT ClipRect;
            BOOLEAN ClipRectSet;
            ULONG Clip;                 /* clip resource */
        } Visual;
        struct
        {
            FLOAT Inset[4];             /* left, top, right, bottom */
            BOOLEAN Absolute;           /* the four are a rectangle instead of insets */
        } Clip;
        struct
        {
            ULONG Section;
            ULONG Offset;
            ULONG Size;
            LONGLONG Begin;
            LONGLONG End;
        } Animation;
        struct
        {
            PVOID Section;
            ULONG Size;
        } Shared;
        DCOMP_CACHED_IMAGE_UPDATE CachedImage;
        struct
        {
            ULONG64 Window;
            ULONG Root;
            BOOLEAN Topmost;
        } Target;
    };
} DCOMP_RESOURCE, *PDCOMP_RESOURCE;

/* A property an animation drives */
typedef struct _DCOMP_BINDING
{
    ULONG Target;
    ULONG Property;
    ULONG Animation;
} DCOMP_BINDING, *PDCOMP_BINDING;

typedef struct _DCOMP_PENDING_SHARE
{
    struct _DCOMP_PENDING_SHARE* Next;
    PVOID Object;
} DCOMP_PENDING_SHARE, *PDCOMP_PENDING_SHARE;

typedef struct _DCOMP_CHANNEL
{
    LIST_ENTRY Link;
    ULONG Id;
    PEPROCESS Process;
    PVOID UserBuffer;
    SIZE_T BufferSize;
    PDCOMP_RESOURCE Resources;
    ULONG ResourceCount;
    PDCOMP_BINDING Bindings;
    ULONG BindingCount;
    ULONG BindingCapacity;
    PDCOMP_PENDING_SHARE PendingShares;
    PUCHAR Pending;
    ULONG PendingSize;
    ULONG PendingCapacity;
    ULONG BatchId;
    ULONG64 ConnectionId[2];
    ULONG SinkCount;
} DCOMP_CHANNEL, *PDCOMP_CHANNEL;

/* A node waiting for the compositor; Data holds a channel's commands */
typedef struct _DCOMP_QUEUED
{
    LIST_ENTRY Link;
    ULONG Type;
    ULONG Channel;
    ULONG Value;
    ULONG Size;
    UCHAR Data[ANYSIZE_ARRAY];
} DCOMP_QUEUED, *PDCOMP_QUEUED;

/* Body of a composition object of the shared resource kind */
typedef struct _DCOMP_SHARED_OBJECT
{
    ULONG Kind;             /* COMPOSITION_KIND_SHARED_RESOURCE */
    ULONG SessionId;
    LUID Id;
    ULONG Type;
    ULONG SystemHandle;     /* its resource in the system channel, 0 once gone */
    ULONG Generation;       /* the compositor connection it was made under */
} DCOMP_SHARED_OBJECT, *PDCOMP_SHARED_OBJECT;

static LIST_ENTRY gDcompChannels = { &gDcompChannels, &gDcompChannels };
static LIST_ENTRY gDcompQueue = { &gDcompQueue, &gDcompQueue };
static PEPROCESS gDcompCompositor = NULL;
static PKEVENT gDcompWorkEvent = NULL;
static PVOID gDcompUserList = NULL;

/* Visuals with an input sink, over all channels; none means hit testing has nothing to find */
static ULONG gDcompSinkCount = 0;

/* The compositor's system channel, where resources shared by NT handle live */
static DCOMP_CHANNEL gDcompSystem;

/* Moves on when the compositor goes and takes the system channel with it */
static ULONG gDcompGeneration = 1;

/* Where the batch being parsed came from, so commands with results can write them back */
static const UCHAR* gDcompParseCopy;
static PUCHAR gDcompParseUser;

static
BOOLEAN
DcompIsVisualType(
    _In_ ULONG Type)
{
    return Type == DCOMP_RESOURCE_VISUAL ||
           Type == DCOMP_RESOURCE_SPRITE_VISUAL ||
           Type == DCOMP_RESOURCE_LAYER_VISUAL ||
           Type == DCOMP_RESOURCE_REDIRECT_VISUAL ||
           Type == DCOMP_RESOURCE_SHAPE_VISUAL ||
           Type == DCOMP_RESOURCE_WINDOW_NODE;
}

/* The concrete types this kernel accepts; the rest of Windows' enum is not composed yet */
static
BOOLEAN
DcompIsKnownType(
    _In_ ULONG Type)
{
    switch (Type)
    {
        case DCOMP_RESOURCE_ANIMATION:
        case DCOMP_RESOURCE_BACKDROP_BRUSH:
        case DCOMP_RESOURCE_BITMAP_RESOURCE:
        case DCOMP_RESOURCE_CACHED_VISUAL_IMAGE:
        case DCOMP_RESOURCE_COLOR_BRUSH:
        case DCOMP_RESOURCE_COMPILED_EFFECT_TEMPLATE:
        case DCOMP_RESOURCE_VISUAL_CAPTURE:
        case DCOMP_RESOURCE_CAPTURE_STREAM:
        case DCOMP_RESOURCE_COMPOSITION_AMBIENT_LIGHT:
        case DCOMP_RESOURCE_COMPOSITION_DISTANT_LIGHT:
        case DCOMP_RESOURCE_COMPOSITION_POINT_LIGHT:
        case DCOMP_RESOURCE_COMPOSITION_SPOT_LIGHT:
        case DCOMP_RESOURCE_COMPOSITION_SURFACE_BITMAP:
        case DCOMP_RESOURCE_EFFECT_BRUSH:
        case DCOMP_RESOURCE_EFFECT_GROUP:
        case DCOMP_RESOURCE_GDI_SPRITE_BITMAP:
        case DCOMP_RESOURCE_MATRIX_TRANSFORM:
        case DCOMP_RESOURCE_MATRIX_TRANSFORM_3D:
        case DCOMP_RESOURCE_RECTANGLE_CLIP:
        case DCOMP_RESOURCE_ROTATE_TRANSFORM:
        case DCOMP_RESOURCE_ROTATE_TRANSFORM_3D:
        case DCOMP_RESOURCE_SCALE_TRANSFORM:
        case DCOMP_RESOURCE_SCALE_TRANSFORM_3D:
        case DCOMP_RESOURCE_SHARED_SECTION:
        case DCOMP_RESOURCE_SKEW_TRANSFORM:
        case DCOMP_RESOURCE_SPRITE_VISUAL:
        case DCOMP_RESOURCE_SURFACE_BRUSH:
        case DCOMP_RESOURCE_TRANSFORM_GROUP:
        case DCOMP_RESOURCE_TRANSFORM_3D_GROUP:
        case DCOMP_RESOURCE_TRANSLATE_TRANSFORM:
        case DCOMP_RESOURCE_TRANSLATE_TRANSFORM_3D:
        case DCOMP_RESOURCE_VISUAL:
        case DCOMP_RESOURCE_WINDOW_NODE:
        case DCOMP_RESOURCE_HWND_TARGET:
        case DCOMP_RESOURCE_PROPERTY_SET:
        case DCOMP_RESOURCE_INSET_CLIP:
        case DCOMP_RESOURCE_COMPOSITION_ANIMATION:
        case DCOMP_RESOURCE_ANIMATION_CONTROLLER:
        case DCOMP_RESOURCE_DROP_SHADOW:
        case DCOMP_RESOURCE_LAYER_VISUAL:
        case DCOMP_RESOURCE_REDIRECT_VISUAL:
        case DCOMP_RESOURCE_VISUAL_SURFACE:
        case DCOMP_RESOURCE_PROJECTED_SHADOW_CASTER:
        case DCOMP_RESOURCE_PROJECTED_SHADOW_RECEIVER:
        case DCOMP_RESOURCE_PROJECTED_SHADOW:
        case DCOMP_RESOURCE_DELEGATED_INK_CANVAS:
        case DCOMP_RESOURCE_INTERACTION_TRACKER:
        case DCOMP_RESOURCE_BLURRED_WALLPAPER_BRUSH:
        case DCOMP_RESOURCE_COLOR_GRADIENT_STOP:
        case DCOMP_RESOURCE_LINEAR_GRADIENT_BRUSH:
        case DCOMP_RESOURCE_MASK_BRUSH:
        case DCOMP_RESOURCE_NINE_GRID_BRUSH:
        case DCOMP_RESOURCE_RADIAL_GRADIENT_BRUSH:
        case DCOMP_RESOURCE_WINDOW_BACKDROP_BRUSH:
        case DCOMP_RESOURCE_CONTAINER_SHAPE:
        case DCOMP_RESOURCE_ELLIPSE_GEOMETRY:
        case DCOMP_RESOURCE_LINE_GEOMETRY:
        case DCOMP_RESOURCE_PATH_GEOMETRY:
        case DCOMP_RESOURCE_SHAPE_VISUAL:
        case DCOMP_RESOURCE_SPRITE_SHAPE:
        case DCOMP_RESOURCE_VIEW_BOX:
        case DCOMP_RESOURCE_GEOMETRIC_CLIP:
            return TRUE;
    }
    return FALSE;
}

/* Windows and their surfaces are only composed by the DWM */
static
BOOLEAN
DcompIsDwmOnlyType(
    _In_ ULONG Type)
{
    return Type == DCOMP_RESOURCE_WINDOW_NODE ||
           Type == DCOMP_RESOURCE_GDI_SPRITE_BITMAP ||
           Type == DCOMP_RESOURCE_BITMAP_RESOURCE ||
           Type == DCOMP_RESOURCE_CACHED_VISUAL_IMAGE ||
           Type == DCOMP_RESOURCE_CAPTURE_STREAM;
}

static
PDCOMP_CHANNEL
DcompLookupChannel(
    _In_ HANDLE Handle)
{
    PLIST_ENTRY Entry;
    ULONG Id = HandleToUlong(Handle);

    for (Entry = gDcompChannels.Flink; Entry != &gDcompChannels; Entry = Entry->Flink)
    {
        PDCOMP_CHANNEL Channel = CONTAINING_RECORD(Entry, DCOMP_CHANNEL, Link);
        if (Channel->Id == Id && Channel->Process == PsGetCurrentProcess())
            return Channel;
    }
    return NULL;
}

/* The compositor indexes channels by id, so ids are kept small and reused */
static
ULONG
DcompAllocateChannelId(VOID)
{
    PLIST_ENTRY Entry;
    ULONG Id;

    for (Id = 1; Id < DCOMP_MAX_CHANNELS; Id++)
    {
        BOOLEAN Used = FALSE;
        for (Entry = gDcompChannels.Flink; Entry != &gDcompChannels; Entry = Entry->Flink)
        {
            if (CONTAINING_RECORD(Entry, DCOMP_CHANNEL, Link)->Id == Id)
            {
                Used = TRUE;
                break;
            }
        }
        if (!Used)
            return Id;
    }
    return 0;
}

static
PDCOMP_RESOURCE
DcompLookupResource(
    _In_ PDCOMP_CHANNEL Channel,
    _In_ ULONG Handle)
{
    if (Handle == 0 || Handle > Channel->ResourceCount)
        return NULL;
    if (!Channel->Resources[Handle - 1].Type)
        return NULL;
    return &Channel->Resources[Handle - 1];
}

static
VOID
DcompSignalCompositor(VOID)
{
    if (gDcompWorkEvent)
        KeSetEvent(gDcompWorkEvent, IO_NO_INCREMENT, FALSE);
}

static
NTSTATUS
DcompQueueNode(
    _In_ ULONG Type,
    _In_ ULONG ChannelId,
    _In_ ULONG Value,
    _In_reads_bytes_opt_(Size) const VOID* Data,
    _In_ ULONG Size)
{
    PDCOMP_QUEUED Node;

    if (!gDcompCompositor)
        return STATUS_SUCCESS;

    Node = ExAllocatePoolWithTag(PagedPool, FIELD_OFFSET(DCOMP_QUEUED, Data[Size]), TAG_DCOMP);
    if (!Node)
        return STATUS_NO_MEMORY;

    Node->Type = Type;
    Node->Channel = ChannelId;
    Node->Value = Value;
    Node->Size = Size;
    if (Size)
        RtlCopyMemory(Node->Data, Data, Size);
    InsertTailList(&gDcompQueue, &Node->Link);
    DcompSignalCompositor();
    return STATUS_SUCCESS;
}

/* Appends [size][command][resource][payload][extra] to the channel's batch */
static
NTSTATUS
DcompEmit(
    _In_ PDCOMP_CHANNEL Channel,
    _In_ ULONG Command,
    _In_ ULONG Resource,
    _In_reads_bytes_opt_(PayloadSize) const VOID* Payload,
    _In_ ULONG PayloadSize,
    _In_reads_bytes_opt_(ExtraSize) const VOID* Extra,
    _In_ ULONG ExtraSize)
{
    ULONG RecordSize = ALIGN_UP_BY(3 * sizeof(ULONG) + PayloadSize + ExtraSize, sizeof(ULONG));
    ULONG Needed = Channel->PendingSize + RecordSize;
    PULONG Record;

    if (Needed > Channel->PendingCapacity)
    {
        ULONG Capacity = max(max(Needed, Channel->PendingCapacity * 2), PAGE_SIZE);
        PUCHAR Grown = ExAllocatePoolWithTag(PagedPool, Capacity, TAG_DCOMP);
        if (!Grown)
            return STATUS_NO_MEMORY;
        if (Channel->Pending)
        {
            RtlCopyMemory(Grown, Channel->Pending, Channel->PendingSize);
            ExFreePoolWithTag(Channel->Pending, TAG_DCOMP);
        }
        Channel->Pending = Grown;
        Channel->PendingCapacity = Capacity;
    }

    Record = (PULONG)(Channel->Pending + Channel->PendingSize);
    RtlZeroMemory(Record, RecordSize);
    Record[0] = RecordSize;
    Record[1] = Command;
    Record[2] = Resource;
    if (PayloadSize)
        RtlCopyMemory(&Record[3], Payload, PayloadSize);
    if (ExtraSize)
        RtlCopyMemory((PUCHAR)&Record[3] + PayloadSize, Extra, ExtraSize);

    Channel->PendingSize += RecordSize;
    return STATUS_SUCCESS;
}

/* Drops the binding of Target's Property; the compositor stops animating it */
static
NTSTATUS
DcompUnbind(
    _In_ PDCOMP_CHANNEL Channel,
    _In_ ULONG Target,
    _In_ ULONG Property)
{
    ULONG Index;

    for (Index = 0; Index < Channel->BindingCount; Index++)
    {
        ULONG Animation = Channel->Bindings[Index].Animation;
        ULONG Payload[2];

        if (Channel->Bindings[Index].Target != Target || Channel->Bindings[Index].Property != Property)
            continue;

        Payload[0] = Target;
        Payload[1] = Property;
        Channel->Bindings[Index] = Channel->Bindings[--Channel->BindingCount];
        return DcompEmit(Channel, DCOMP_MILCMD_BASE_ANIMATION_REMOVE_BINDING, Animation,
                         Payload, sizeof(Payload), NULL, 0);
    }
    return STATUS_SUCCESS;
}

static
NTSTATUS
DcompBind(
    _In_ PDCOMP_CHANNEL Channel,
    _In_ const DCOMP_CMD_SET_ANIMATION* Command)
{
    PDCOMP_RESOURCE Animation = DcompLookupResource(Channel, Command->Animation);
    ULONG Payload[2];
    NTSTATUS Status;

    if (!DcompLookupResource(Channel, Command->Resource) || !Animation ||
        Animation->Type != DCOMP_RESOURCE_ANIMATION)
        return STATUS_INVALID_PARAMETER;

    Status = DcompUnbind(Channel, Command->Resource, Command->Property);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Channel->BindingCount == Channel->BindingCapacity)
    {
        ULONG Capacity = max(Channel->BindingCapacity * 2, 16);
        PDCOMP_BINDING Grown = ExAllocatePoolWithTag(PagedPool, Capacity * sizeof(*Grown), TAG_DCOMP);
        if (!Grown)
            return STATUS_NO_MEMORY;
        if (Channel->Bindings)
        {
            RtlCopyMemory(Grown, Channel->Bindings, Channel->BindingCount * sizeof(*Grown));
            ExFreePoolWithTag(Channel->Bindings, TAG_DCOMP);
        }
        Channel->Bindings = Grown;
        Channel->BindingCapacity = Capacity;
    }

    Channel->Bindings[Channel->BindingCount].Target = Command->Resource;
    Channel->Bindings[Channel->BindingCount].Property = Command->Property;
    Channel->Bindings[Channel->BindingCount].Animation = Command->Animation;
    Channel->BindingCount++;

    Payload[0] = Command->Resource;
    Payload[1] = Command->Property;
    return DcompEmit(Channel, DCOMP_MILCMD_BASE_ANIMATION_ADD_BINDING, Command->Animation,
                     Payload, sizeof(Payload), NULL, 0);
}

/* A released resource takes the bindings it is part of with it */
static
VOID
DcompForgetBindings(
    _In_ PDCOMP_CHANNEL Channel,
    _In_ ULONG Handle)
{
    ULONG Index = 0;

    while (Index < Channel->BindingCount)
    {
        if (Channel->Bindings[Index].Target == Handle || Channel->Bindings[Index].Animation == Handle)
            Channel->Bindings[Index] = Channel->Bindings[--Channel->BindingCount];
        else
            Index++;
    }
}

static
NTSTATUS
DcompEmitOffset(
    _In_ PDCOMP_CHANNEL Channel,
    _In_ ULONG Handle,
    _In_ PDCOMP_RESOURCE Resource)
{
    return DcompEmit(Channel, DCOMP_MILCMD_VISUAL_SET_OFFSET, Handle, Resource->Visual.Offset,
                     sizeof(Resource->Visual.Offset), NULL, 0);
}

static
NTSTATUS
DcompEmitSize(
    _In_ PDCOMP_CHANNEL Channel,
    _In_ ULONG Handle,
    _In_ PDCOMP_RESOURCE Resource)
{
    return DcompEmit(Channel, DCOMP_MILCMD_VISUAL_SET_SIZE, Handle, Resource->Visual.Size,
                     sizeof(Resource->Visual.Size), NULL, 0);
}

/* An animation reads its segments once it knows where they are */
static
NTSTATUS
DcompEmitPrimitives(
    _In_ PDCOMP_CHANNEL Channel,
    _In_ ULONG Handle,
    _In_ PDCOMP_RESOURCE Resource)
{
    ULONG Payload[3];

    if (!Resource->Animation.Section)
        return STATUS_SUCCESS;

    Payload[0] = Resource->Animation.Section;
    Payload[1] = Resource->Animation.Offset;
    Payload[2] = Resource->Animation.Size;
    return DcompEmit(Channel, DCOMP_MILCMD_ANIMATION_SET_PRIMITIVES, Handle, Payload, sizeof(Payload), NULL, 0);
}

static
NTSTATUS
DcompEmitBeginTime(
    _In_ PDCOMP_CHANNEL Channel,
    _In_ ULONG Handle,
    _In_ PDCOMP_RESOURCE Resource)
{
    LONGLONG Payload[2];

    Payload[0] = Resource->Animation.Begin;
    Payload[1] = Resource->Animation.End;
    return DcompEmit(Channel, DCOMP_MILCMD_ANIMATION_UPDATE_BEGIN_TIME, Handle, Payload, sizeof(Payload), NULL, 0);
}

static
NTSTATUS
DcompEmitCachedImage(
    _In_ PDCOMP_CHANNEL Channel,
    _In_ ULONG Handle,
    _In_ PDCOMP_RESOURCE Resource)
{
    return DcompEmit(Channel, DCOMP_MILCMD_CACHED_VISUAL_IMAGE_UPDATE, Handle, &Resource->CachedImage,
                     sizeof(Resource->CachedImage), NULL, 0);
}

/* Drops the input sink a visual holds */
static
VOID
DcompDropSink(
    _In_ PDCOMP_CHANNEL Channel,
    _Inout_ PDCOMP_RESOURCE Resource)
{
    if (!Resource->Node.InputSink)
        return;

    IntCompInputDetachVisual(&Resource->Node.InputSink);
    Channel->SinkCount--;
    gDcompSinkCount--;
}

static
VOID
DcompReleaseResourceState(
    _In_ PDCOMP_CHANNEL Channel,
    _Inout_ PDCOMP_RESOURCE Resource)
{
    PVOID SharedObject = Resource->SharedObject;

    DcompDropSink(Channel, Resource);
    if (Resource->Type == DCOMP_RESOURCE_SHARED_SECTION && Resource->Shared.Section)
        ObDereferenceObject(Resource->Shared.Section);
    RtlZeroMemory(Resource, sizeof(*Resource));

    /* Last, as letting go of the object may release its system resource */
    if (SharedObject)
        ObDereferenceObject(SharedObject);
}

/* Takes a visual out of its parent's children */
static
VOID
DcompUnlinkNode(
    _In_ PDCOMP_CHANNEL Channel,
    _In_ ULONG Handle)
{
    PDCOMP_NODE Node = &Channel->Resources[Handle - 1].Node;
    PDCOMP_NODE Parent;

    if (!Node->Parent)
        return;

    Parent = &Channel->Resources[Node->Parent - 1].Node;
    if (Node->Below)
        Channel->Resources[Node->Below - 1].Node.Above = Node->Above;
    else
        Parent->Bottom = Node->Above;

    if (Node->Above)
        Channel->Resources[Node->Above - 1].Node.Below = Node->Below;
    else
        Parent->Top = Node->Below;

    Node->Parent = 0;
    Node->Below = 0;
    Node->Above = 0;
}

/* Puts a visual with no parent between two neighboring children of Parent, either may be 0 */
static
VOID
DcompLinkNode(
    _In_ PDCOMP_CHANNEL Channel,
    _In_ ULONG ParentHandle,
    _In_ ULONG Handle,
    _In_ ULONG Below,
    _In_ ULONG Above)
{
    PDCOMP_NODE Parent = &Channel->Resources[ParentHandle - 1].Node;
    PDCOMP_NODE Node = &Channel->Resources[Handle - 1].Node;

    Node->Parent = ParentHandle;
    Node->Below = Below;
    Node->Above = Above;

    if (Below)
        Channel->Resources[Below - 1].Node.Above = Handle;
    else
        Parent->Bottom = Handle;

    if (Above)
        Channel->Resources[Above - 1].Node.Below = Handle;
    else
        Parent->Top = Handle;
}

/* Mirrors the compositor's insert, so the kernel knows the order visuals are stacked in */
static
VOID
DcompInsertNode(
    _In_ PDCOMP_CHANNEL Channel,
    _In_ const DCOMP_CMD_ADD_CHILD* Command)
{
    ULONG Ancestor;
    ULONG Steps = 0;
    ULONG Reference = Command->Reference;
    PDCOMP_NODE Parent = &Channel->Resources[Command->Parent - 1].Node;

    /* The compositor refuses a visual under its own descendant; so does the tree here */
    for (Ancestor = Parent->Parent; Ancestor; Ancestor = Channel->Resources[Ancestor - 1].Node.Parent)
    {
        if (Ancestor == Command->Child || ++Steps > Channel->ResourceCount)
            return;
    }

    if (Reference && (Reference == Command->Child ||
                      Channel->Resources[Reference - 1].Node.Parent != Command->Parent))
    {
        return;
    }

    DcompUnlinkNode(Channel, Command->Child);

    /* With no reference, inserting above puts the child at the bottom, as AddVisual does */
    if (Reference)
    {
        PDCOMP_NODE Sibling = &Channel->Resources[Reference - 1].Node;

        if (Command->InsertAbove)
            DcompLinkNode(Channel, Command->Parent, Command->Child, Reference, Sibling->Above);
        else
            DcompLinkNode(Channel, Command->Parent, Command->Child, Sibling->Below, Reference);
    }
    else if (Command->InsertAbove)
    {
        DcompLinkNode(Channel, Command->Parent, Command->Child, 0, Parent->Bottom);
    }
    else
    {
        DcompLinkNode(Channel, Command->Parent, Command->Child, Parent->Top, 0);
    }
}

/* A released visual leaves its parent and its children lose theirs; targets stop showing it */
static
VOID
DcompForgetNode(
    _In_ PDCOMP_CHANNEL Channel,
    _In_ ULONG Handle)
{
    PDCOMP_NODE Node = &Channel->Resources[Handle - 1].Node;
    ULONG Index;

    if (!DcompIsVisualType(Channel->Resources[Handle - 1].Type))
        return;

    DcompUnlinkNode(Channel, Handle);
    while (Node->Bottom)
        DcompUnlinkNode(Channel, Node->Bottom);

    for (Index = 0; Index < Channel->ResourceCount; Index++)
    {
        if (Channel->Resources[Index].Type == DCOMP_RESOURCE_HWND_TARGET &&
            Channel->Resources[Index].Target.Root == Handle)
        {
            Channel->Resources[Index].Target.Root = 0;
        }
    }
}

/* Composition command 22: the visual delivers input over it to a composition input sink */
static
NTSTATUS
DcompSetVisualSink(
    _In_ PDCOMP_CHANNEL Channel,
    _In_ const DCOMP_CMD_SET_INPUT_SINK* Command)
{
    PDCOMP_RESOURCE Resource = DcompLookupResource(Channel, Command->Visual);
    BOOLEAN Had;
    NTSTATUS Status;

    if (!Resource || Resource->ReadOnly)
        return STATUS_ACCESS_DENIED;
    if (!DcompIsVisualType(Resource->Type))
        return STATUS_INVALID_PARAMETER;

    Had = (Resource->Node.InputSink != NULL);
    Status = IntCompInputAttachVisual((HANDLE)(ULONG_PTR)Command->Sink,
                                      ((ULONG64)Channel->Id << 32) | Command->Visual,
                                      &Resource->Node.InputSink);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Had && !Resource->Node.InputSink)
    {
        Channel->SinkCount--;
        gDcompSinkCount--;
    }
    else if (!Had && Resource->Node.InputSink)
    {
        Channel->SinkCount++;
        gDcompSinkCount++;
    }
    return STATUS_SUCCESS;
}

/* A then B, for points as rows */
static
DCOMP_MATRIX
DcompMultiply(
    _In_ const DCOMP_MATRIX* A,
    _In_ const DCOMP_MATRIX* B)
{
    DCOMP_MATRIX Result;

    Result.M11 = A->M11 * B->M11 + A->M12 * B->M21;
    Result.M12 = A->M11 * B->M12 + A->M12 * B->M22;
    Result.M21 = A->M21 * B->M11 + A->M22 * B->M21;
    Result.M22 = A->M21 * B->M12 + A->M22 * B->M22;
    Result.Dx = A->Dx * B->M11 + A->Dy * B->M21 + B->Dx;
    Result.Dy = A->Dx * B->M12 + A->Dy * B->M22 + B->Dy;
    return Result;
}

/*
 * A visual's size: its own plus the part of its parent's that its relative size takes, up to Root,
 * whose parent is Space.
 */
static
VOID
DcompNodeSize(
    _In_ PDCOMP_CHANNEL Channel,
    _In_ ULONG Handle,
    _In_ ULONG Root,
    _In_reads_(2) const FLOAT* Space,
    _Out_writes_(2) PFLOAT Size)
{
    FLOAT Share[2] = { 1.0f, 1.0f };
    ULONG Steps = 0;
    ULONG Each;
    ULONG Axis;

    Size[0] = 0.0f;
    Size[1] = 0.0f;
    for (Each = Handle; Each && ++Steps <= Channel->ResourceCount; Each = Channel->Resources[Each - 1].Node.Parent)
    {
        PDCOMP_RESOURCE Resource = &Channel->Resources[Each - 1];

        for (Axis = 0; Axis < 2; Axis++)
        {
            Size[Axis] += Share[Axis] * Resource->Visual.Size[Axis];
            Share[Axis] *= Resource->Visual.RelativeSize[Axis];
        }
        if (Each == Root)
            break;
    }

    for (Axis = 0; Axis < 2; Axis++)
        Size[Axis] += Share[Axis] * Space[Axis];
}

/*
 * The transform from a visual's space to the space of Root, the transform then the offset of each
 * visual on the way. FALSE when the visual is not under Root or something on the way is hidden.
 */
static
BOOLEAN
DcompNodeToRoot(
    _In_ PDCOMP_CHANNEL Channel,
    _In_ ULONG Handle,
    _In_ ULONG Root,
    _In_reads_(2) const FLOAT* Space,
    _Out_ PDCOMP_MATRIX ToRoot)
{
    static const DCOMP_MATRIX Identity = { 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f };
    ULONG Steps = 0;
    ULONG Each;

    *ToRoot = Identity;
    for (Each = Handle; Each; Each = Channel->Resources[Each - 1].Node.Parent)
    {
        PDCOMP_RESOURCE Resource = &Channel->Resources[Each - 1];
        DCOMP_MATRIX Local = Resource->Node.Transformed ? Resource->Node.Transform : Identity;

        if (Resource->Node.Hidden || ++Steps > Channel->ResourceCount)
            return FALSE;

        Local.Dx += Resource->Visual.Offset[0];
        Local.Dy += Resource->Visual.Offset[1];
        if (Resource->Visual.RelativeOffset[0] != 0.0f || Resource->Visual.RelativeOffset[1] != 0.0f)
        {
            FLOAT Parent[2] = { Space[0], Space[1] };

            if (Each != Root && Resource->Node.Parent)
                DcompNodeSize(Channel, Resource->Node.Parent, Root, Space, Parent);
            Local.Dx += Resource->Visual.RelativeOffset[0] * Parent[0];
            Local.Dy += Resource->Visual.RelativeOffset[1] * Parent[1];
        }
        *ToRoot = DcompMultiply(ToRoot, &Local);

        if (Each == Root)
            return TRUE;
    }
    return FALSE;
}

/* A point of Root's space in the space of a visual under it */
static
BOOLEAN
DcompNodeLocal(
    _In_ PDCOMP_CHANNEL Channel,
    _In_ ULONG Handle,
    _In_ ULONG Root,
    _In_reads_(2) const FLOAT* Space,
    _In_ FLOAT X,
    _In_ FLOAT Y,
    _Out_ PFLOAT LocalX,
    _Out_ PFLOAT LocalY)
{
    DCOMP_MATRIX ToRoot;
    FLOAT Determinant;

    *LocalX = 0.0f;
    *LocalY = 0.0f;
    if (!DcompNodeToRoot(Channel, Handle, Root, Space, &ToRoot))
        return FALSE;

    Determinant = ToRoot.M11 * ToRoot.M22 - ToRoot.M12 * ToRoot.M21;
    if (Determinant == 0.0f)
        return FALSE;

    X -= ToRoot.Dx;
    Y -= ToRoot.Dy;
    *LocalX = (X * ToRoot.M22 - Y * ToRoot.M21) / Determinant;
    *LocalY = (Y * ToRoot.M11 - X * ToRoot.M12) / Determinant;
    return TRUE;
}

static
BOOLEAN
DcompInRect(
    _In_ const DCOMP_RECT* Rect,
    _In_ FLOAT X,
    _In_ FLOAT Y)
{
    return X >= Rect->Left && Y >= Rect->Top && X < Rect->Right && Y < Rect->Bottom;
}

/* Whether the clip rectangle and the inset clip of a visual let a point of Root's space through */
static
BOOLEAN
DcompClipHolds(
    _In_ PDCOMP_CHANNEL Channel,
    _In_ ULONG Handle,
    _In_ ULONG Root,
    _In_reads_(2) const FLOAT* Space,
    _In_ FLOAT X,
    _In_ FLOAT Y)
{
    PDCOMP_RESOURCE Resource = &Channel->Resources[Handle - 1];
    PDCOMP_RESOURCE Clip = NULL;
    DCOMP_RECT Bounds;
    FLOAT Size[2];
    FLOAT LocalX;
    FLOAT LocalY;

    if (Resource->Visual.Clip)
    {
        Clip = DcompLookupResource(Channel, Resource->Visual.Clip);
        if (Clip && Clip->Type != DCOMP_RESOURCE_INSET_CLIP)
            Clip = NULL;
    }
    if (!Clip && !Resource->Visual.ClipRectSet)
        return TRUE;

    if (!DcompNodeLocal(Channel, Handle, Root, Space, X, Y, &LocalX, &LocalY))
        return FALSE;
    if (Resource->Visual.ClipRectSet && !DcompInRect(&Resource->Visual.ClipRect, LocalX, LocalY))
        return FALSE;
    if (!Clip)
        return TRUE;

    Bounds.Left = Clip->Clip.Inset[0];
    Bounds.Top = Clip->Clip.Inset[1];
    Bounds.Right = Clip->Clip.Inset[2];
    Bounds.Bottom = Clip->Clip.Inset[3];
    if (!Clip->Clip.Absolute)
    {
        DcompNodeSize(Channel, Handle, Root, Space, Size);
        Bounds.Right = Size[0] - Clip->Clip.Inset[2];
        Bounds.Bottom = Size[1] - Clip->Clip.Inset[3];
    }
    return DcompInRect(&Bounds, LocalX, LocalY);
}

/* Whether a point of Root's space is on a visual, within its size and the clips on the way */
static
BOOLEAN
DcompNodeHit(
    _In_ PDCOMP_CHANNEL Channel,
    _In_ ULONG Handle,
    _In_ ULONG Root,
    _In_reads_(2) const FLOAT* Space,
    _In_ FLOAT X,
    _In_ FLOAT Y)
{
    FLOAT Size[2];
    FLOAT LocalX;
    FLOAT LocalY;
    ULONG Steps = 0;
    ULONG Each;

    if (!DcompNodeLocal(Channel, Handle, Root, Space, X, Y, &LocalX, &LocalY))
        return FALSE;

    DcompNodeSize(Channel, Handle, Root, Space, Size);
    if (LocalX < 0.0f || LocalY < 0.0f || LocalX >= Size[0] || LocalY >= Size[1])
        return FALSE;

    for (Each = Handle; Each && ++Steps <= Channel->ResourceCount; Each = Channel->Resources[Each - 1].Node.Parent)
    {
        if (!DcompClipHolds(Channel, Each, Root, Space, X, Y))
            return FALSE;
        if (Each == Root)
            break;
    }
    return TRUE;
}

/* The sink of the highest visual under Root with one over the point, walking the tree bottom up */
static
PVOID
DcompTreeSinkAt(
    _In_ PDCOMP_CHANNEL Channel,
    _In_ ULONG Root,
    _In_reads_(2) const FLOAT* Space,
    _In_ FLOAT X,
    _In_ FLOAT Y)
{
    PVOID Found = NULL;
    ULONG Steps = 0;
    ULONG Each = Root;

    while (Each && ++Steps <= Channel->ResourceCount)
    {
        PDCOMP_NODE Node = &Channel->Resources[Each - 1].Node;

        if (Node->InputSink && DcompNodeHit(Channel, Each, Root, Space, X, Y))
            Found = Node->InputSink;

        if (Node->Bottom)
        {
            Each = Node->Bottom;
            continue;
        }

        while (Each && Each != Root && !Channel->Resources[Each - 1].Node.Above)
            Each = Channel->Resources[Each - 1].Node.Parent;

        Each = (!Each || Each == Root) ? 0 : Channel->Resources[Each - 1].Node.Above;
    }
    return Found;
}

/* The sink a target of Window's has over a point of the window's client area */
static
PVOID
DcompWindowSinkAt(
    _In_ PWND Window,
    _In_ POINT Point,
    _In_ BOOLEAN TopmostOnly)
{
    ULONG64 Handle = (ULONG64)(ULONG_PTR)UserHMGetHandle(Window);
    FLOAT Space[2];
    PLIST_ENTRY Entry;
    ULONG Pass;

    /* A root's relative size and offset take parts of the client area */
    Space[0] = (FLOAT)(Window->rcClient.right - Window->rcClient.left);
    Space[1] = (FLOAT)(Window->rcClient.bottom - Window->rcClient.top);

    /* Topmost targets are composed over the others */
    for (Pass = 0; Pass < 2; Pass++)
    {
        BOOLEAN Topmost = (Pass == 0);

        if (!Topmost && TopmostOnly)
            break;

        for (Entry = gDcompChannels.Flink; Entry != &gDcompChannels; Entry = Entry->Flink)
        {
            PDCOMP_CHANNEL Channel = CONTAINING_RECORD(Entry, DCOMP_CHANNEL, Link);
            ULONG Index;

            if (!Channel->SinkCount)
                continue;

            for (Index = 0; Index < Channel->ResourceCount; Index++)
            {
                PDCOMP_RESOURCE Target = &Channel->Resources[Index];
                PDCOMP_RESOURCE Root;
                PVOID Sink;

                if (Target->Type != DCOMP_RESOURCE_HWND_TARGET || Target->Target.Window != Handle ||
                    Target->Target.Topmost != Topmost)
                {
                    continue;
                }

                Root = DcompLookupResource(Channel, Target->Target.Root);
                if (!Root || !DcompIsVisualType(Root->Type))
                    continue;

                Sink = DcompTreeSinkAt(Channel, Target->Target.Root, Space, (FLOAT)Point.x, (FLOAT)Point.y);
                if (Sink)
                    return Sink;
            }
        }
    }
    return NULL;
}

/**
 * @brief
 * The composition input sink over a screen point of the window hit testing
 * found. Content of the window's own targets counts, and topmost content of
 * the targets of its parents. The sink is not referenced; the user lock must
 * be held for as long as it is used.
 */
PVOID
FASTCALL
IntDcompSinkFromPoint(
    _In_ PWND Window,
    _In_ POINT Point)
{
    PWND Desktop = UserGetDesktopWindow();
    BOOLEAN TopmostOnly = FALSE;
    PWND Each;

    if (!gDcompSinkCount || !Window)
        return NULL;

    for (Each = Window; Each && Each != Desktop; Each = Each->spwndParent)
    {
        POINT Client = UserDpiScreenPointToWindow(Each, Point);
        PVOID Sink;

        Client.x -= Each->rcClient.left;
        Client.y -= Each->rcClient.top;

        Sink = DcompWindowSinkAt(Each, Client, TopmostOnly);
        if (Sink)
            return Sink;

        if (!(Each->style & WS_CHILD))
            break;
        TopmostOnly = TRUE;
    }
    return NULL;
}

/* Takes the slot of Handle in the channel for a resource of Type */
static
NTSTATUS
DcompClaimResource(
    _In_ PDCOMP_CHANNEL Channel,
    _In_ ULONG Handle,
    _In_ ULONG Type,
    _Out_ PDCOMP_RESOURCE *Claimed)
{
    PDCOMP_RESOURCE Resource;

    *Claimed = NULL;
    if (Handle == 0 || Handle > DCOMP_MAX_RESOURCES)
        return STATUS_INVALID_PARAMETER;

    if (Handle > Channel->ResourceCount)
    {
        ULONG Count = max(Handle, Channel->ResourceCount * 2);
        PDCOMP_RESOURCE Grown = ExAllocatePoolWithTag(PagedPool, Count * sizeof(DCOMP_RESOURCE), TAG_DCOMP);
        if (!Grown)
            return STATUS_NO_MEMORY;
        RtlZeroMemory(Grown, Count * sizeof(DCOMP_RESOURCE));
        if (Channel->Resources)
        {
            RtlCopyMemory(Grown, Channel->Resources, Channel->ResourceCount * sizeof(DCOMP_RESOURCE));
            ExFreePoolWithTag(Channel->Resources, TAG_DCOMP);
        }
        Channel->Resources = Grown;
        Channel->ResourceCount = Count;
    }

    Resource = &Channel->Resources[Handle - 1];
    if (Resource->Type)
        return STATUS_OBJECT_NAME_COLLISION;

    Resource->Type = Type;
    *Claimed = Resource;
    return STATUS_SUCCESS;
}

/* The system channel's commands go to the compositor as soon as they are made */
static
NTSTATUS
DcompFlushSystem(VOID)
{
    NTSTATUS Status;

    if (!gDcompSystem.PendingSize)
        return STATUS_SUCCESS;

    Status = DcompQueueNode(DCOMP_BATCH_RESOURCE_COMMANDS, DCOMP_SYSTEM_CHANNEL, gDcompSystem.PendingSize,
                            gDcompSystem.Pending, gDcompSystem.PendingSize);
    gDcompSystem.PendingSize = 0;
    return Status;
}

/* A new shared resource object with its resource in the system channel; the caller owns the reference */
static
NTSTATUS
DcompCreateSharedObject(
    _In_ ULONG Type,
    _Out_ PDCOMP_SHARED_OBJECT *Created)
{
    PDCOMP_SHARED_OBJECT Shared;
    PDCOMP_RESOURCE Resource;
    ULONG Handle;
    NTSTATUS Status;

    *Created = NULL;
    if (!gDcompCompositor)
        return STATUS_ACCESS_DENIED;

    Status = IntCompositionCreateObject(COMPOSITION_KIND_SHARED_RESOURCE, sizeof(*Shared), (PVOID *)&Shared);
    if (!NT_SUCCESS(Status))
        return Status;

    Shared->SessionId = PsGetCurrentProcessSessionId();
    Shared->Type = Type;
    Status = ZwAllocateLocallyUniqueId(&Shared->Id);

    for (Handle = 1; Handle <= gDcompSystem.ResourceCount; Handle++)
    {
        if (!gDcompSystem.Resources[Handle - 1].Type)
            break;
    }
    if (NT_SUCCESS(Status))
        Status = DcompClaimResource(&gDcompSystem, Handle, Type, &Resource);
    if (NT_SUCCESS(Status))
    {
        Shared->SystemHandle = Handle;
        Shared->Generation = gDcompGeneration;
        Status = DcompEmit(&gDcompSystem, DCOMP_MILCMD_CHANNEL_CREATE_RESOURCE, Handle, &Type, sizeof(Type), NULL, 0);
        if (NT_SUCCESS(Status))
            Status = DcompFlushSystem();
    }

    if (!NT_SUCCESS(Status))
    {
        ObDereferenceObject(Shared);
        return Status;
    }

    *Created = Shared;
    return STATUS_SUCCESS;
}

/**
 * @brief
 * Delete procedure of shared resource objects; their system resource goes
 * with them. Runs with or without the user lock held.
 */
VOID
FASTCALL
IntDcompDeleteSharedObject(
    _In_ PVOID Object)
{
    PDCOMP_SHARED_OBJECT Shared = Object;
    PDCOMP_RESOURCE Resource;
    BOOLEAN Enter;

    if (Shared->Kind != COMPOSITION_KIND_SHARED_RESOURCE || !Shared->SystemHandle)
        return;

    Enter = !UserIsEnteredExclusive();
    if (Enter)
        UserEnterExclusive();

    Resource = NULL;
    if (Shared->Generation == gDcompGeneration)
        Resource = DcompLookupResource(&gDcompSystem, Shared->SystemHandle);
    if (Resource)
    {
        DcompReleaseResourceState(&gDcompSystem, Resource);
        if (NT_SUCCESS(DcompEmit(&gDcompSystem, DCOMP_MILCMD_CHANNEL_RELEASE_RESOURCE, Shared->SystemHandle,
                                 NULL, 0, NULL, 0)))
        {
            DcompFlushSystem();
        }
    }
    Shared->SystemHandle = 0;

    if (Enter)
        UserLeave();
}

/* A referenced live shared resource object of the caller's session */
static
NTSTATUS
DcompReferenceShared(
    _In_ HANDLE Handle,
    _In_ ACCESS_MASK Access,
    _Out_ PDCOMP_SHARED_OBJECT *Referenced)
{
    POBJECT_TYPE Type = IntCompositionObjectType();
    PDCOMP_SHARED_OBJECT Shared;
    NTSTATUS Status;

    *Referenced = NULL;
    if (!Type)
        return STATUS_INVALID_HANDLE;

    Status = ObReferenceObjectByHandle(Handle, Access, Type, UserMode, (PVOID *)&Shared, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Shared->Kind != COMPOSITION_KIND_SHARED_RESOURCE || !Shared->SystemHandle ||
        Shared->Generation != gDcompGeneration)
    {
        Status = STATUS_INVALID_HANDLE;
    }
    else if (Shared->SessionId != PsGetCurrentProcessSessionId())
    {
        Status = STATUS_ACCESS_DENIED;
    }

    if (!NT_SUCCESS(Status))
    {
        ObDereferenceObject(Shared);
        return Status;
    }

    *Referenced = Shared;
    return STATUS_SUCCESS;
}

static
VOID
DcompReleasePendingShares(
    _Inout_ PDCOMP_CHANNEL Channel)
{
    PDCOMP_PENDING_SHARE Share;

    while (Channel->PendingShares)
    {
        Share = Channel->PendingShares;
        Channel->PendingShares = Share->Next;
        ObDereferenceObject(Share->Object);
        ExFreePoolWithTag(Share, TAG_DCOMP);
    }
}

/* Puts the shared object's resource under Handle in the channel, which takes over the reference */
static
NTSTATUS
DcompBindShared(
    _In_ PDCOMP_CHANNEL Channel,
    _In_ ULONG Handle,
    _In_ PDCOMP_SHARED_OBJECT Shared,
    _In_ BOOLEAN Write)
{
    PDCOMP_RESOURCE Resource;
    ULONG Payload[2];
    NTSTATUS Status;
    PDCOMP_PENDING_SHARE Share;

    Status = DcompClaimResource(Channel, Handle, Shared->Type, &Resource);
    if (!NT_SUCCESS(Status))
    {
        ObDereferenceObject(Shared);
        return Status;
    }

    Resource->SharedObject = Shared;
    Resource->ReadOnly = !Write;

    /* A release in this batch must not retire the system handle before the duplicate is queued. */
    Share = ExAllocatePoolWithTag(PagedPool, sizeof(*Share), TAG_DCOMP);
    if (!Share)
    {
        DcompReleaseResourceState(Channel, Resource);
        return STATUS_NO_MEMORY;
    }

    Payload[0] = DCOMP_SYSTEM_CHANNEL;
    Payload[1] = Shared->SystemHandle;
    Status = DcompEmit(Channel, DCOMP_MILCMD_CHANNEL_DUPLICATE_HANDLE, Handle, Payload, sizeof(Payload), NULL, 0);
    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Share, TAG_DCOMP);
        DcompReleaseResourceState(Channel, Resource);
        return Status;
    }

    ObReferenceObject(Shared);
    Share->Object = Shared;
    Share->Next = Channel->PendingShares;
    Channel->PendingShares = Share;
    return STATUS_SUCCESS;
}

/* The system channel's resources went with the compositor; objects made under it stay dead */
static
VOID
DcompResetSystemChannel(VOID)
{
    ULONG Index;

    if (gDcompSystem.Resources)
    {
        for (Index = 0; Index < gDcompSystem.ResourceCount; Index++)
            DcompReleaseResourceState(&gDcompSystem, &gDcompSystem.Resources[Index]);
        ExFreePoolWithTag(gDcompSystem.Resources, TAG_DCOMP);
    }
    if (gDcompSystem.Pending)
        ExFreePoolWithTag(gDcompSystem.Pending, TAG_DCOMP);
    RtlZeroMemory(&gDcompSystem, sizeof(gDcompSystem));
    gDcompGeneration++;
}

static
NTSTATUS
DcompCreateResource(
    _In_ PDCOMP_CHANNEL Channel,
    _In_ const DCOMP_CMD_CREATE* Command)
{
    PDCOMP_SHARED_OBJECT Shared;
    PDCOMP_RESOURCE Resource;
    NTSTATUS Status;

    if (!DcompIsKnownType(Command->Type))
        return STATUS_NOT_SUPPORTED;
    if (DcompIsDwmOnlyType(Command->Type) && !IntDwmIsCurrentProcess())
        return STATUS_ACCESS_DENIED;

    /* An external resource is shareable from the start: the channel holds a shared one */
    if (Command->External)
    {
        if (Command->Resource == 0 || Command->Resource > DCOMP_MAX_RESOURCES)
            return STATUS_INVALID_PARAMETER;
        Status = DcompCreateSharedObject(Command->Type, &Shared);
        if (!NT_SUCCESS(Status))
            return Status;
        return DcompBindShared(Channel, Command->Resource, Shared, TRUE);
    }

    Status = DcompClaimResource(Channel, Command->Resource, Command->Type, &Resource);
    if (!NT_SUCCESS(Status))
        return Status;

    return DcompEmit(Channel, DCOMP_MILCMD_CHANNEL_CREATE_RESOURCE, Command->Resource,
                     &Command->Type, sizeof(Command->Type), NULL, 0);
}

/* Opens a resource shared by NT handle into the channel */
static
NTSTATUS
DcompOpenShared(
    _In_ PDCOMP_CHANNEL Channel,
    _In_ const DCOMP_CMD_OPEN_SHARED* Command)
{
    PDCOMP_SHARED_OBJECT Shared;
    NTSTATUS Status;

    Status = DcompReferenceShared((HANDLE)(ULONG_PTR)Command->Handle,
                                  Command->Write ? DCOMP_SHARED_ACCESS_ALL : DCOMP_SHARED_ACCESS_READ,
                                  &Shared);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Shared->Type != Command->Type)
    {
        ObDereferenceObject(Shared);
        return STATUS_OBJECT_TYPE_MISMATCH;
    }

    return DcompBindShared(Channel, Command->Resource, Shared, Command->Write != 0);
}

/* An NT handle to the shared resource a channel resource stands for, written back into the caller's command */
static
NTSTATUS
DcompOpenSharedHandle(
    _In_ PDCOMP_CHANNEL Channel,
    _In_ const DCOMP_CMD_OPEN_SHARED_HANDLE* Command)
{
    PDCOMP_RESOURCE Resource = DcompLookupResource(Channel, Command->Resource);
    HANDLE Handle = NULL;
    PULONG64 Result;
    NTSTATUS Status;

    if (!Resource)
        return STATUS_INVALID_HANDLE;
    if (!Resource->SharedObject)
        return STATUS_NOT_SUPPORTED;
    if (!gDcompParseUser)
        return STATUS_INVALID_PARAMETER;

    Status = ObOpenObjectByPointer(Resource->SharedObject, 0, NULL,
                                   Resource->ReadOnly ? DCOMP_SHARED_ACCESS_READ : DCOMP_SHARED_ACCESS_ALL,
                                   IntCompositionObjectType(), KernelMode, &Handle);
    if (!NT_SUCCESS(Status))
        return Status;

    Result = (PULONG64)(gDcompParseUser + ((const UCHAR*)Command - gDcompParseCopy) +
                        FIELD_OFFSET(DCOMP_CMD_OPEN_SHARED_HANDLE, Handle));
    _SEH2_TRY
    {
        ProbeForWrite(Result, sizeof(*Result), sizeof(ULONG));
        *Result = (ULONG64)(ULONG_PTR)Handle;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (!NT_SUCCESS(Status))
        ObCloseHandle(Handle, UserMode);
    return Status;
}

static
NTSTATUS
DcompSetFloat(
    _In_ PDCOMP_CHANNEL Channel,
    _In_ const DCOMP_CMD_SET_FLOAT* Command,
    _In_ PDCOMP_RESOURCE Resource)
{
    FLOAT Value = Command->Value;
    ULONG Payload[2];
    NTSTATUS Status = DcompUnbind(Channel, Command->Resource, Command->Property);

    if (!NT_SUCCESS(Status))
        return Status;

    if (DcompIsVisualType(Resource->Type))
    {
        switch (Command->Property)
        {
            case DCOMP_VISUAL_OFFSET_X:
            case DCOMP_VISUAL_OFFSET_Y:
            case DCOMP_VISUAL_OFFSET_Z:
                Resource->Visual.Offset[Command->Property - DCOMP_VISUAL_OFFSET_X] = Value;
                return DcompEmitOffset(Channel, Command->Resource, Resource);

            case DCOMP_VISUAL_WIDTH:
            case DCOMP_VISUAL_HEIGHT:
                Resource->Visual.Size[Command->Property - DCOMP_VISUAL_WIDTH] = Value;
                return DcompEmitSize(Channel, Command->Resource, Resource);

            case DCOMP_VISUAL_OPACITY:
                Value = min(max(Value, 0.0f), 1.0f);
                return DcompEmit(Channel, DCOMP_MILCMD_VISUAL_SET_OPACITY, Command->Resource,
                                 &Value, sizeof(Value), NULL, 0);
        }
    }

    /* Input hit testing honors inset clips */
    if (Resource->Type == DCOMP_RESOURCE_INSET_CLIP &&
        Command->Property >= DCOMP_INSET_CLIP_LEFT && Command->Property <= DCOMP_INSET_CLIP_BOTTOM)
    {
        Resource->Clip.Inset[Command->Property - DCOMP_INSET_CLIP_LEFT] = Value;
    }

    Payload[0] = Command->Property;
    RtlCopyMemory(&Payload[1], &Value, sizeof(Value));
    return DcompEmit(Channel, DCOMP_MILCMD_RESOURCE_SET_FLOAT, Command->Resource, Payload, sizeof(Payload), NULL, 0);
}

static
NTSTATUS
DcompSetInteger(
    _In_ PDCOMP_CHANNEL Channel,
    _In_ const DCOMP_CMD_SET_INTEGER* Command,
    _In_ PDCOMP_RESOURCE Resource)
{
    ULONG Payload[4];
    NTSTATUS Status = DcompUnbind(Channel, Command->Resource, Command->Property);

    if (!NT_SUCCESS(Status))
        return Status;

    switch (Resource->Type)
    {
        case DCOMP_RESOURCE_ANIMATION:
            if (Command->Property == DCOMP_ANIMATION_SECTION_OFFSET)
            {
                Resource->Animation.Offset = (ULONG)Command->Value;
                return DcompEmitPrimitives(Channel, Command->Resource, Resource);
            }
            if (Command->Property == DCOMP_ANIMATION_SECTION_SIZE)
            {
                Resource->Animation.Size = (ULONG)Command->Value;
                return DcompEmitPrimitives(Channel, Command->Resource, Resource);
            }
            break;

        case DCOMP_RESOURCE_GDI_SPRITE_BITMAP:
            if (Command->Property == DCOMP_SPRITE_BITMAP_FORMAT)
            {
                Payload[0] = (ULONG)Command->Value;
                return DcompEmit(Channel, DCOMP_MILCMD_GDI_SPRITE_BITMAP_SET_FORMAT, Command->Resource,
                                 Payload, sizeof(ULONG), NULL, 0);
            }
            if (Command->Property == DCOMP_SPRITE_BITMAP_SURFACE)
                return DcompEmit(Channel, DCOMP_MILCMD_GDI_SPRITE_BITMAP_SET_SURFACE, Command->Resource,
                                 &Command->Value, sizeof(Command->Value), NULL, 0);
            break;

        case DCOMP_RESOURCE_WINDOW_NODE:
            if (Command->Property == DCOMP_WINDOW_NODE_WINDOW)
                return DcompEmit(Channel, DCOMP_MILCMD_WINDOW_NODE_SET_WINDOW_HANDLE, Command->Resource,
                                 &Command->Value, sizeof(Command->Value), NULL, 0);
            break;

        case DCOMP_RESOURCE_CACHED_VISUAL_IMAGE:
            if (Command->Property == DCOMP_CACHED_IMAGE_FREEZE)
                return DcompEmit(Channel, DCOMP_MILCMD_CACHED_VISUAL_IMAGE_FREEZE, Command->Resource, NULL, 0, NULL, 0);
            break;

        case DCOMP_RESOURCE_INSET_CLIP:
            if (Command->Property == DCOMP_INSET_CLIP_ABSOLUTE)
                Resource->Clip.Absolute = (Command->Value != 0);
            break;

        /* Input hit testing needs the window a target shows its root in */
        case DCOMP_RESOURCE_HWND_TARGET:
            if (Command->Property == DCOMP_TARGET_WINDOW)
                Resource->Target.Window = Command->Value;
            else if (Command->Property == DCOMP_TARGET_TOPMOST)
                Resource->Target.Topmost = (Command->Value != 0);
            break;
    }

    if (DcompIsVisualType(Resource->Type) && Command->Property == DCOMP_VISUAL_VISIBLE)
    {
        Resource->Node.Hidden = (Command->Value == 0);
        Payload[0] = Command->Value ? TRUE : FALSE;
        return DcompEmit(Channel, DCOMP_MILCMD_VISUAL_SET_VISIBLE, Command->Resource, Payload, sizeof(ULONG), NULL, 0);
    }

    Payload[0] = Command->Property;
    Payload[1] = 0;
    RtlCopyMemory(&Payload[2], &Command->Value, sizeof(Command->Value));
    return DcompEmit(Channel, DCOMP_MILCMD_RESOURCE_SET_INTEGER, Command->Resource, Payload, sizeof(Payload), NULL, 0);
}

/* Opens the object an NT handle of the calling process names into the compositor, which owns and closes what it gets */
static
NTSTATUS
DcompOpenForCompositor(
    _In_ HANDLE Handle,
    _Out_ PHANDLE CompositorHandle)
{
    KAPC_STATE ApcState;
    PVOID Object;
    NTSTATUS Status;

    *CompositorHandle = NULL;
    if (!gDcompCompositor)
        return STATUS_INVALID_PARAMETER;

    Status = ObReferenceObjectByHandle(Handle, 0, NULL, UserMode, &Object, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    KeStackAttachProcess((PKPROCESS)gDcompCompositor, &ApcState);
    Status = ObOpenObjectByPointer(Object, 0, NULL, GENERIC_ALL, NULL, KernelMode, CompositorHandle);
    KeUnstackDetachProcess(&ApcState);
    ObDereferenceObject(Object);
    return Status;
}

static
NTSTATUS
DcompSetHandle(
    _In_ PDCOMP_CHANNEL Channel,
    _In_ const DCOMP_CMD_SET_HANDLE* Command,
    _In_ PDCOMP_RESOURCE Resource)
{
    ULONG Payload[4];
    HANDLE DwmHandle = NULL;
    ULONG64 Value;
    NTSTATUS Status;

    /* The surface is opened into the compositor, which closes what it is given */
    if (Resource->Type == DCOMP_RESOURCE_COMPOSITION_SURFACE_BITMAP &&
        Command->Property == DCOMP_COMPOSITION_SURFACE_HANDLE)
    {
        if (Command->Handle)
        {
            Status = DlOpenCompositionSurfaceForDwm((HANDLE)(ULONG_PTR)Command->Handle, &DwmHandle);
            if (!NT_SUCCESS(Status))
                return Status;
        }

        Value = (ULONG64)(ULONG_PTR)DwmHandle;
        RtlZeroMemory(Payload, sizeof(Payload));
        RtlCopyMemory(Payload, &Value, sizeof(Value));
        return DcompEmit(Channel, DCOMP_MILCMD_COMPOSITION_SURFACE_UPDATE, Command->Resource,
                         Payload, sizeof(Payload), NULL, 0);
    }

    /* A texture shared by NT handle is sampled by the compositor itself */
    if (Resource->Type == DCOMP_RESOURCE_COMPOSITION_SURFACE_BITMAP &&
        Command->Property == DCOMP_COMPOSITION_SURFACE_NT_SHARED)
    {
        if (Command->Handle)
        {
            Status = DcompOpenForCompositor((HANDLE)(ULONG_PTR)Command->Handle, &DwmHandle);
            if (!NT_SUCCESS(Status))
                return Status;
        }

        Value = (ULONG64)(ULONG_PTR)DwmHandle;
        Payload[0] = Command->Property;
        Payload[1] = 0;
        RtlCopyMemory(&Payload[2], &Value, sizeof(Value));
        return DcompEmit(Channel, DCOMP_MILCMD_RESOURCE_SET_HANDLE, Command->Resource, Payload, sizeof(Payload), NULL, 0);
    }

    Payload[0] = Command->Property;
    Payload[1] = 0;
    RtlCopyMemory(&Payload[2], &Command->Handle, sizeof(Command->Handle));
    return DcompEmit(Channel, DCOMP_MILCMD_RESOURCE_SET_HANDLE, Command->Resource, Payload, sizeof(Payload), NULL, 0);
}

static
NTSTATUS
DcompSetReference(
    _In_ PDCOMP_CHANNEL Channel,
    _In_ const DCOMP_CMD_SET_REFERENCE* Command,
    _In_ PDCOMP_RESOURCE Resource)
{
    ULONG Payload[2];
    ULONG MilCommand = 0;

    if (Command->Value && !DcompLookupResource(Channel, Command->Value))
        return STATUS_INVALID_PARAMETER;

    if (DcompIsVisualType(Resource->Type))
    {
        switch (Command->Property)
        {
            case DCOMP_VISUAL_TRANSFORM:
                MilCommand = DCOMP_MILCMD_VISUAL_SET_TRANSFORM;
                break;
            case DCOMP_VISUAL_CLIP:
                Resource->Visual.Clip = Command->Value;
                MilCommand = DCOMP_MILCMD_VISUAL_SET_CLIP;
                break;
            case DCOMP_VISUAL_CONTENT:
                MilCommand = DCOMP_MILCMD_VISUAL_SET_CONTENT;
                break;
            case DCOMP_VISUAL_EFFECT:
                MilCommand = DCOMP_MILCMD_VISUAL_SET_EFFECT;
                break;
            case DCOMP_SPRITE_VISUAL_BRUSH:
                if (Resource->Type == DCOMP_RESOURCE_SPRITE_VISUAL)
                    MilCommand = DCOMP_MILCMD_SPRITE_VISUAL_SET_BRUSH;
                break;
            case DCOMP_WINDOW_NODE_SPRITE_BITMAP:
                if (Resource->Type == DCOMP_RESOURCE_WINDOW_NODE)
                    MilCommand = DCOMP_MILCMD_WINDOW_NODE_SET_SPRITE_BITMAP;
                break;
        }
    }
    else if (Resource->Type == DCOMP_RESOURCE_SURFACE_BRUSH && Command->Property == DCOMP_SURFACE_BRUSH_SURFACE)
    {
        MilCommand = DCOMP_MILCMD_SURFACE_BRUSH_SET_SURFACE;
    }
    else if (Resource->Type == DCOMP_RESOURCE_HWND_TARGET && Command->Property == DCOMP_TARGET_ROOT)
    {
        Resource->Target.Root = Command->Value;
    }
    else if (Resource->Type == DCOMP_RESOURCE_ANIMATION && Command->Property == DCOMP_ANIMATION_SECTION)
    {
        Resource->Animation.Section = Command->Value;
        return DcompEmitPrimitives(Channel, Command->Resource, Resource);
    }
    else if (Resource->Type == DCOMP_RESOURCE_CACHED_VISUAL_IMAGE && Command->Property == DCOMP_CACHED_IMAGE_VISUAL)
    {
        if (Command->Value && !DcompIsVisualType(DcompLookupResource(Channel, Command->Value)->Type))
            return STATUS_INVALID_PARAMETER;
        Resource->CachedImage.Visual = Command->Value;
        return DcompEmitCachedImage(Channel, Command->Resource, Resource);
    }

    if (MilCommand)
        return DcompEmit(Channel, MilCommand, Command->Resource, &Command->Value, sizeof(ULONG), NULL, 0);

    Payload[0] = Command->Property;
    Payload[1] = Command->Value;
    return DcompEmit(Channel, DCOMP_MILCMD_RESOURCE_SET_REFERENCE, Command->Resource, Payload, sizeof(Payload), NULL, 0);
}

static
NTSTATUS
DcompSetBuffer(
    _In_ PDCOMP_CHANNEL Channel,
    _In_ const DCOMP_CMD_SET_BUFFER* Command,
    _In_ PDCOMP_RESOURCE Resource)
{
    const VOID* Data = Command + 1;
    ULONG Payload[2];
    NTSTATUS Status = DcompUnbind(Channel, Command->Resource, Command->Property);

    if (!NT_SUCCESS(Status))
        return Status;

    if (DcompIsVisualType(Resource->Type))
    {
        if (Command->Property == DCOMP_VISUAL_OFFSET_VECTOR && Command->Size == sizeof(Resource->Visual.Offset))
        {
            RtlCopyMemory(Resource->Visual.Offset, Data, sizeof(Resource->Visual.Offset));
            return DcompEmitOffset(Channel, Command->Resource, Resource);
        }
        if (Command->Property == DCOMP_VISUAL_SIZE_VECTOR && Command->Size == sizeof(Resource->Visual.Size))
        {
            RtlCopyMemory(Resource->Visual.Size, Data, sizeof(Resource->Visual.Size));
            return DcompEmitSize(Channel, Command->Resource, Resource);
        }

        /* Hit testing keeps the 2D part of the matrix */
        if (Command->Property == DCOMP_VISUAL_TRANSFORM_MATRIX && Command->Size == sizeof(DCOMP_MATRIX4X4))
        {
            const DCOMP_MATRIX4X4* Matrix = Data;

            Resource->Node.Transform.M11 = Matrix->M[0][0];
            Resource->Node.Transform.M12 = Matrix->M[0][1];
            Resource->Node.Transform.M21 = Matrix->M[1][0];
            Resource->Node.Transform.M22 = Matrix->M[1][1];
            Resource->Node.Transform.Dx = Matrix->M[3][0];
            Resource->Node.Transform.Dy = Matrix->M[3][1];
            Resource->Node.Transformed = TRUE;
        }
        else if (Command->Property == DCOMP_VISUAL_RELATIVE_OFFSET && Command->Size == sizeof(Resource->Visual.RelativeOffset))
        {
            RtlCopyMemory(Resource->Visual.RelativeOffset, Data, sizeof(Resource->Visual.RelativeOffset));
        }
        else if (Command->Property == DCOMP_VISUAL_RELATIVE_SIZE && Command->Size == sizeof(Resource->Visual.RelativeSize))
        {
            RtlCopyMemory(Resource->Visual.RelativeSize, Data, sizeof(Resource->Visual.RelativeSize));
        }
        else if (Command->Property == DCOMP_VISUAL_CLIP_RECT && Command->Size == sizeof(Resource->Visual.ClipRect))
        {
            /* Right below left is no clip */
            RtlCopyMemory(&Resource->Visual.ClipRect, Data, sizeof(Resource->Visual.ClipRect));
            Resource->Visual.ClipRectSet = (Resource->Visual.ClipRect.Right >= Resource->Visual.ClipRect.Left);
        }
    }

    switch (Resource->Type)
    {
        case DCOMP_RESOURCE_COLOR_BRUSH:
            if (Command->Property == DCOMP_COLOR_BRUSH_COLOR && Command->Size == 4 * sizeof(FLOAT))
                return DcompEmit(Channel, DCOMP_MILCMD_COLOR_BRUSH_SET_COLOR, Command->Resource,
                                 Data, Command->Size, NULL, 0);
            break;

        case DCOMP_RESOURCE_GDI_SPRITE_BITMAP:
            if (Command->Property == DCOMP_SPRITE_BITMAP_DIRTY_RECTS && !(Command->Size % sizeof(RECT)))
                return DcompEmit(Channel, DCOMP_MILCMD_GDI_SPRITE_BITMAP_SET_DIRTY, Command->Resource,
                                 Data, Command->Size, NULL, 0);
            if (Command->Property == DCOMP_SPRITE_BITMAP_MARGINS && Command->Size == 4 * sizeof(LONG))
                return DcompEmit(Channel, DCOMP_MILCMD_GDI_SPRITE_BITMAP_SET_MARGINS, Command->Resource,
                                 Data, Command->Size, NULL, 0);
            break;

        case DCOMP_RESOURCE_CACHED_VISUAL_IMAGE:
            if (Command->Property == DCOMP_CACHED_IMAGE_RECT && Command->Size == sizeof(Resource->CachedImage.Rect))
            {
                RtlCopyMemory(&Resource->CachedImage.Rect, Data, sizeof(Resource->CachedImage.Rect));
                return DcompEmitCachedImage(Channel, Command->Resource, Resource);
            }
            if (Command->Property == DCOMP_CACHED_IMAGE_SNAPSHOT && Command->Size == sizeof(RECT))
                return DcompEmit(Channel, DCOMP_MILCMD_CACHED_VISUAL_IMAGE_SNAPSHOT, Command->Resource,
                                 Data, Command->Size, NULL, 0);
            break;

        case DCOMP_RESOURCE_ANIMATION:
            if ((Command->Property == DCOMP_ANIMATION_BEGIN_TIME || Command->Property == DCOMP_ANIMATION_END_TIME) &&
                Command->Size == sizeof(LONGLONG))
            {
                if (Command->Property == DCOMP_ANIMATION_BEGIN_TIME)
                    RtlCopyMemory(&Resource->Animation.Begin, Data, sizeof(LONGLONG));
                else
                    RtlCopyMemory(&Resource->Animation.End, Data, sizeof(LONGLONG));
                return DcompEmitBeginTime(Channel, Command->Resource, Resource);
            }
            break;
    }

    Payload[0] = Command->Property;
    Payload[1] = Command->Size;
    return DcompEmit(Channel, DCOMP_MILCMD_RESOURCE_SET_BUFFER, Command->Resource,
                     Payload, sizeof(Payload), Data, Command->Size);
}

static
NTSTATUS
DcompSetReferenceArray(
    _In_ PDCOMP_CHANNEL Channel,
    _In_ const DCOMP_CMD_SET_REFERENCE_ARRAY* Command)
{
    const ULONG* Members = (const ULONG*)(Command + 1);
    ULONG Payload[2];
    ULONG Index;

    for (Index = 0; Index < Command->Count; Index++)
    {
        if (Members[Index] && !DcompLookupResource(Channel, Members[Index]))
            return STATUS_INVALID_PARAMETER;
    }

    Payload[0] = Command->Property;
    Payload[1] = Command->Count;
    return DcompEmit(Channel, DCOMP_MILCMD_RESOURCE_SET_REFERENCE_ARRAY, Command->Resource,
                     Payload, sizeof(Payload), Members, Command->Count * sizeof(ULONG));
}

static
NTSTATUS
DcompAddChild(
    _In_ PDCOMP_CHANNEL Channel,
    _In_ const DCOMP_CMD_ADD_CHILD* Command)
{
    PDCOMP_RESOURCE Parent = DcompLookupResource(Channel, Command->Parent);
    PDCOMP_RESOURCE Child = DcompLookupResource(Channel, Command->Child);
    PDCOMP_RESOURCE Reference = Command->Reference ? DcompLookupResource(Channel, Command->Reference) : NULL;
    ULONG Payload[3];

    if (!Parent || !Child || !DcompIsVisualType(Parent->Type) || !DcompIsVisualType(Child->Type) ||
        Command->Parent == Command->Child || (Command->Reference && (!Reference || !DcompIsVisualType(Reference->Type))))
        return STATUS_INVALID_PARAMETER;

    if (Parent->ReadOnly)
        return STATUS_ACCESS_DENIED;

    Payload[0] = Command->Child;
    Payload[1] = Command->Reference;
    Payload[2] = Command->InsertAbove ? TRUE : FALSE;
    DcompInsertNode(Channel, Command);
    return DcompEmit(Channel, DCOMP_MILCMD_VISUAL_INSERT_CHILD, Command->Parent, Payload, sizeof(Payload), NULL, 0);
}

static
NTSTATUS
DcompRemoveChild(
    _In_ PDCOMP_CHANNEL Channel,
    _In_ const DCOMP_CMD_REMOVE_CHILD* Command)
{
    PDCOMP_RESOURCE Parent = DcompLookupResource(Channel, Command->Parent);

    if (!Parent || !DcompIsVisualType(Parent->Type))
        return STATUS_INVALID_PARAMETER;
    if (Parent->ReadOnly)
        return STATUS_ACCESS_DENIED;
    if (!Command->Child)
    {
        while (Parent->Node.Bottom)
            DcompUnlinkNode(Channel, Parent->Node.Bottom);
        return DcompEmit(Channel, DCOMP_MILCMD_VISUAL_REMOVE_ALL_CHILDREN, Command->Parent, NULL, 0, NULL, 0);
    }
    if (!DcompLookupResource(Channel, Command->Child))
        return STATUS_INVALID_PARAMETER;
    if (Channel->Resources[Command->Child - 1].Node.Parent == Command->Parent)
        DcompUnlinkNode(Channel, Command->Child);
    return DcompEmit(Channel, DCOMP_MILCMD_VISUAL_REMOVE_CHILD, Command->Parent,
                     &Command->Child, sizeof(ULONG), NULL, 0);
}

static
NTSTATUS
DcompProcessBuffer(
    _In_ PDCOMP_CHANNEL Channel,
    _In_reads_bytes_(Length) const UCHAR* Buffer,
    _In_ ULONG Length,
    _In_ BOOLEAN TopLevel,
    _Inout_ PULONG Count);

/* The size of the command at Record, or 0 when it does not fit in Remaining */
static
ULONG
DcompCommandSize(
    _In_reads_bytes_(Remaining) const UCHAR* Record,
    _In_ ULONG Remaining)
{
    ULONG Tag = *(const ULONG*)Record;
    ULONG Size;

    switch (Tag)
    {
        case DCOMP_CMD_OUT_OF_LINE:
            Size = sizeof(DCOMP_CMD_OUT_OF_LINE_BUFFER);
            break;
        case DCOMP_CMD_ACTIVATE_CHANNEL_TRIGGER:
        case DCOMP_CMD_RELEASE_RESOURCE:
            Size = 2 * sizeof(ULONG);
            break;
        case DCOMP_CMD_CREATE_RESOURCE:
            Size = sizeof(DCOMP_CMD_CREATE);
            break;
        case DCOMP_CMD_OPEN_SHARED_RESOURCE:
            Size = sizeof(DCOMP_CMD_OPEN_SHARED);
            break;
        case DCOMP_CMD_SET_CHANNEL_INTEGER_PROPERTY:
            Size = sizeof(DCOMP_CMD_SET_CHANNEL_INTEGER);
            break;
        case DCOMP_CMD_GET_ANIMATION_TIME:
        case DCOMP_CMD_CAPTURE_POINTER:
            Size = sizeof(DCOMP_CMD_ANIMATION_TIME);
            break;
        case DCOMP_CMD_ACTIVATE_RESOURCE_TRIGGER:
        case DCOMP_CMD_SET_RESOURCE_CALLBACK_ID:
            Size = sizeof(DCOMP_CMD_RESOURCE_VALUE);
            break;
        case DCOMP_CMD_OPEN_SHARED_RESOURCE_HANDLE:
            Size = sizeof(DCOMP_CMD_OPEN_SHARED_HANDLE);
            break;
        case DCOMP_CMD_SET_INTEGER_PROPERTY:
            Size = sizeof(DCOMP_CMD_SET_INTEGER);
            break;
        case DCOMP_CMD_SET_FLOAT_PROPERTY:
            Size = sizeof(DCOMP_CMD_SET_FLOAT);
            break;
        case DCOMP_CMD_SET_HANDLE_PROPERTY:
            Size = sizeof(DCOMP_CMD_SET_HANDLE);
            break;
        case DCOMP_CMD_SET_REFERENCE_PROPERTY:
            Size = sizeof(DCOMP_CMD_SET_REFERENCE);
            break;
        case DCOMP_CMD_SET_ANIMATION_PROPERTY:
            Size = sizeof(DCOMP_CMD_SET_ANIMATION);
            break;
        case DCOMP_CMD_SET_DELETED_NOTIFICATION_TAG:
            Size = sizeof(DCOMP_CMD_SET_DELETED_TAG);
            break;
        case DCOMP_CMD_ADD_VISUAL_CHILD:
            Size = sizeof(DCOMP_CMD_ADD_CHILD);
            break;
        case DCOMP_CMD_REDIRECT_MOUSE_TO_HWND:
            Size = DCOMP_REDIRECT_MOUSE_COMMAND_SIZE;
            break;
        case DCOMP_CMD_SET_VISUAL_INPUT_SINK:
            Size = sizeof(DCOMP_CMD_SET_INPUT_SINK);
            break;
        case DCOMP_CMD_REMOVE_VISUAL_CHILD:
            Size = sizeof(DCOMP_CMD_REMOVE_CHILD);
            break;

        case DCOMP_CMD_SET_HANDLE_ARRAY_PROPERTY:
        case DCOMP_CMD_SET_BUFFER_PROPERTY:
        case DCOMP_CMD_SET_REFERENCE_ARRAY_PROPERTY:
        {
            /* The three variable commands share the header layout; the fourth dword sizes the tail */
            const DCOMP_CMD_SET_BUFFER* Header = (const DCOMP_CMD_SET_BUFFER*)Record;
            ULONG Element = (Tag == DCOMP_CMD_SET_BUFFER_PROPERTY) ? 1 :
                            (Tag == DCOMP_CMD_SET_HANDLE_ARRAY_PROPERTY) ? sizeof(ULONG64) : sizeof(ULONG);
            if (Remaining < sizeof(*Header) || Header->Size > (Remaining - sizeof(*Header)) / Element)
                return 0;
            Size = sizeof(*Header) + ALIGN_UP_BY(Header->Size * Element, sizeof(ULONG));
            break;
        }

        default:
            return 0;
    }

    return (Size <= Remaining) ? Size : 0;
}

/* Validates one client command and turns it into compositor commands */
static
NTSTATUS
DcompProcessCommand(
    _In_ PDCOMP_CHANNEL Channel,
    _In_reads_bytes_(Size) const UCHAR* Record,
    _In_ ULONG Size,
    _In_ BOOLEAN TopLevel,
    _Inout_ PULONG Count)
{
    ULONG Tag = *(const ULONG*)Record;
    PDCOMP_RESOURCE Resource = NULL;
    NTSTATUS Status = STATUS_SUCCESS;

    /* Every property command starts { tag, resource, property } */
    if (Tag >= DCOMP_CMD_SET_INTEGER_PROPERTY && Tag <= DCOMP_CMD_SET_REFERENCE_ARRAY_PROPERTY)
    {
        Resource = DcompLookupResource(Channel, ((const ULONG*)Record)[1]);
        if (!Resource)
            return STATUS_INVALID_HANDLE;
        if (Resource->ReadOnly)
            return STATUS_ACCESS_DENIED;
    }

    switch (Tag)
    {
        case DCOMP_CMD_OUT_OF_LINE:
        {
            const DCOMP_CMD_OUT_OF_LINE_BUFFER* Command = (const DCOMP_CMD_OUT_OF_LINE_BUFFER*)Record;
            PUCHAR Copy;

            if (!TopLevel || !Command->Size || Command->Size > 16 * DCOMP_CHANNEL_BUFFER_SIZE)
                return STATUS_INVALID_PARAMETER;
            Copy = ExAllocatePoolWithTag(PagedPool, Command->Size, TAG_DCOMP);
            if (!Copy)
                return STATUS_NO_MEMORY;
            _SEH2_TRY
            {
                ProbeForRead((PVOID)(ULONG_PTR)Command->Buffer, Command->Size, sizeof(ULONG));
                RtlCopyMemory(Copy, (PVOID)(ULONG_PTR)Command->Buffer, Command->Size);
            }
            _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
            {
                Status = _SEH2_GetExceptionCode();
            }
            _SEH2_END;
            if (NT_SUCCESS(Status))
            {
                const UCHAR* OuterCopy = gDcompParseCopy;
                PUCHAR OuterUser = gDcompParseUser;

                gDcompParseCopy = Copy;
                gDcompParseUser = (PUCHAR)(ULONG_PTR)Command->Buffer;
                Status = DcompProcessBuffer(Channel, Copy, Command->Size, FALSE, Count);
                gDcompParseCopy = OuterCopy;
                gDcompParseUser = OuterUser;
            }
            ExFreePoolWithTag(Copy, TAG_DCOMP);
            return Status;
        }

        case DCOMP_CMD_CREATE_RESOURCE:
            Status = DcompCreateResource(Channel, (const DCOMP_CMD_CREATE*)Record);
            break;

        case DCOMP_CMD_OPEN_SHARED_RESOURCE:
            Status = DcompOpenShared(Channel, (const DCOMP_CMD_OPEN_SHARED*)Record);
            break;

        case DCOMP_CMD_OPEN_SHARED_RESOURCE_HANDLE:
            Status = DcompOpenSharedHandle(Channel, (const DCOMP_CMD_OPEN_SHARED_HANDLE*)Record);
            break;

        case DCOMP_CMD_RELEASE_RESOURCE:
        {
            ULONG Handle = ((const DCOMP_CMD_RELEASE*)Record)->Resource;
            Resource = DcompLookupResource(Channel, Handle);
            if (!Resource)
                return STATUS_INVALID_HANDLE;
            Status = DcompEmit(Channel, DCOMP_MILCMD_CHANNEL_RELEASE_RESOURCE, Handle, NULL, 0, NULL, 0);
            DcompForgetBindings(Channel, Handle);
            DcompForgetNode(Channel, Handle);
            DcompReleaseResourceState(Channel, Resource);
            break;
        }

        case DCOMP_CMD_SET_INTEGER_PROPERTY:
            Status = DcompSetInteger(Channel, (const DCOMP_CMD_SET_INTEGER*)Record, Resource);
            break;

        case DCOMP_CMD_SET_FLOAT_PROPERTY:
            Status = DcompSetFloat(Channel, (const DCOMP_CMD_SET_FLOAT*)Record, Resource);
            break;

        case DCOMP_CMD_SET_HANDLE_PROPERTY:
            Status = DcompSetHandle(Channel, (const DCOMP_CMD_SET_HANDLE*)Record, Resource);
            break;

        case DCOMP_CMD_SET_BUFFER_PROPERTY:
            Status = DcompSetBuffer(Channel, (const DCOMP_CMD_SET_BUFFER*)Record, Resource);
            break;

        case DCOMP_CMD_SET_REFERENCE_PROPERTY:
            Status = DcompSetReference(Channel, (const DCOMP_CMD_SET_REFERENCE*)Record, Resource);
            break;

        case DCOMP_CMD_SET_REFERENCE_ARRAY_PROPERTY:
            Status = DcompSetReferenceArray(Channel, (const DCOMP_CMD_SET_REFERENCE_ARRAY*)Record);
            break;

        case DCOMP_CMD_SET_ANIMATION_PROPERTY:
            Status = DcompBind(Channel, (const DCOMP_CMD_SET_ANIMATION*)Record);
            break;

        case DCOMP_CMD_ADD_VISUAL_CHILD:
            Status = DcompAddChild(Channel, (const DCOMP_CMD_ADD_CHILD*)Record);
            break;

        case DCOMP_CMD_REMOVE_VISUAL_CHILD:
            Status = DcompRemoveChild(Channel, (const DCOMP_CMD_REMOVE_CHILD*)Record);
            break;

        case DCOMP_CMD_SET_VISUAL_INPUT_SINK:
            Status = DcompSetVisualSink(Channel, (const DCOMP_CMD_SET_INPUT_SINK*)Record);
            break;

        /* Accepted so Windows clients carry on; nothing acts on these yet */
        case DCOMP_CMD_ACTIVATE_CHANNEL_TRIGGER:
        case DCOMP_CMD_SET_CHANNEL_INTEGER_PROPERTY:
        case DCOMP_CMD_ACTIVATE_RESOURCE_TRIGGER:
        case DCOMP_CMD_SET_RESOURCE_CALLBACK_ID:
        case DCOMP_CMD_SET_DELETED_NOTIFICATION_TAG:
            break;

        /* Animation time queries, pointer capture and handle arrays come later */
        default:
            Status = STATUS_NOT_SUPPORTED;
            break;
    }

    if (NT_SUCCESS(Status))
        (*Count)++;
    return Status;
}

static
NTSTATUS
DcompProcessBuffer(
    _In_ PDCOMP_CHANNEL Channel,
    _In_reads_bytes_(Length) const UCHAR* Buffer,
    _In_ ULONG Length,
    _In_ BOOLEAN TopLevel,
    _Inout_ PULONG Count)
{
    ULONG Offset = 0;
    NTSTATUS Status = STATUS_SUCCESS;

    while (Length - Offset >= sizeof(ULONG) && NT_SUCCESS(Status))
    {
        ULONG Size = DcompCommandSize(Buffer + Offset, Length - Offset);
        if (!Size)
        {
            Status = STATUS_INVALID_PARAMETER;
            break;
        }
        Status = DcompProcessCommand(Channel, Buffer + Offset, Size, TopLevel, Count);
        if (!NT_SUCCESS(Status))
            ERR("DComp channel %lu: command %lu at offset %lu failed 0x%08lx\n",
                Channel->Id, *(const ULONG*)(Buffer + Offset), Offset, Status);
        Offset += Size;
    }
    return Status;
}

static
VOID
DcompDestroyChannel(
    _In_ PDCOMP_CHANNEL Channel,
    _In_ BOOLEAN FreeUserBuffer)
{
    SIZE_T Size = 0;
    ULONG Index;

    RemoveEntryList(&Channel->Link);
    if (gDcompCompositor)
        DcompQueueNode(DCOMP_BATCH_CLOSE_CHANNEL, Channel->Id, 0, NULL, 0);

    if (FreeUserBuffer && Channel->UserBuffer)
        ZwFreeVirtualMemory(NtCurrentProcess(), &Channel->UserBuffer, &Size, MEM_RELEASE);
    if (Channel->Resources)
    {
        for (Index = 0; Index < Channel->ResourceCount; Index++)
            DcompReleaseResourceState(Channel, &Channel->Resources[Index]);
        ExFreePoolWithTag(Channel->Resources, TAG_DCOMP);
    }
    DcompReleasePendingShares(Channel);
    if (Channel->Bindings)
        ExFreePoolWithTag(Channel->Bindings, TAG_DCOMP);
    if (Channel->Pending)
        ExFreePoolWithTag(Channel->Pending, TAG_DCOMP);
    ExFreePoolWithTag(Channel, TAG_DCOMP);
}

static
VOID
DcompResetCompositor(VOID)
{
    while (!IsListEmpty(&gDcompQueue))
    {
        PDCOMP_QUEUED Node = CONTAINING_RECORD(RemoveHeadList(&gDcompQueue), DCOMP_QUEUED, Link);
        ExFreePoolWithTag(Node, TAG_DCOMP);
    }
    if (gDcompWorkEvent)
        ObDereferenceObject(gDcompWorkEvent);
    gDcompWorkEvent = NULL;
    gDcompCompositor = NULL;
    gDcompUserList = NULL;
    DcompResetSystemChannel();

    IntDcompFrameCompositorGone();
}

/* The compositor's own connection, used from the compositor */
BOOLEAN
FASTCALL
IntDcompIsCompositor(
    _In_ HANDLE Connection)
{
    return Connection == DCOMP_COMPOSITOR_CONNECTION && gDcompCompositor &&
           PsGetCurrentProcess() == gDcompCompositor;
}

BOOLEAN
FASTCALL
IntDcompHasCompositor(VOID)
{
    return gDcompCompositor != NULL;
}

/* Process teardown: channels go away with their owner, and so does the compositor connection */
VOID
FASTCALL
IntDcompProcessCleanup(
    _In_ PEPROCESS Process)
{
    PLIST_ENTRY Entry = gDcompChannels.Flink;

    while (Entry != &gDcompChannels)
    {
        PDCOMP_CHANNEL Channel = CONTAINING_RECORD(Entry, DCOMP_CHANNEL, Link);
        Entry = Entry->Flink;
        if (Channel->Process == Process)
            DcompDestroyChannel(Channel, FALSE);
    }

    if (gDcompCompositor == Process)
        DcompResetCompositor();
}

NTSTATUS
APIENTRY
NtDCompositionCreateConnection(
    _In_ ULONG Compositor,
    _In_opt_ PVOID ClientInfo,
    _Out_ PHANDLE Connection)
{
    DCOMP_COMPOSITOR_INFO Info;
    PKEVENT Event;
    HANDLE Result;
    NTSTATUS Status = STATUS_SUCCESS;

    UserEnterExclusive();

    if (!Compositor)
    {
        Result = PsGetCurrentProcessId();
    }
    else
    {
        if (!IntDwmIsCurrentProcess())
        {
            Status = STATUS_ACCESS_DENIED;
            goto Exit;
        }
        if (gDcompCompositor)
        {
            Status = STATUS_OBJECT_NAME_COLLISION;
            goto Exit;
        }

        _SEH2_TRY
        {
            ProbeForRead(ClientInfo, sizeof(Info), sizeof(ULONG));
            Info = *(PDCOMP_COMPOSITOR_INFO)ClientInfo;
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
        if (!NT_SUCCESS(Status))
            goto Exit;

        Status = ObReferenceObjectByHandle(Info.WorkEvent,
                                           EVENT_MODIFY_STATE,
                                           *ExEventObjectType,
                                           UserMode,
                                           (PVOID*)&Event,
                                           NULL);
        if (!NT_SUCCESS(Status))
            goto Exit;

        gDcompCompositor = PsGetCurrentProcess();
        gDcompWorkEvent = Event;
        Result = DCOMP_COMPOSITOR_CONNECTION;

        /* No process owns the system channel, so nothing in it passes for the compositor's own */
        DcompQueueNode(DCOMP_BATCH_OPEN_CHANNEL, DCOMP_SYSTEM_CHANNEL, 0, NULL, 0);
    }

    _SEH2_TRY
    {
        ProbeForWrite(Connection, sizeof(*Connection), sizeof(ULONG));
        *Connection = Result;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

Exit:
    UserLeave();
    return Status;
}

NTSTATUS
APIENTRY
NtDCompositionCreateChannel(
    _Out_ PHANDLE ChannelHandle,
    _Inout_ PULONG SectionSize,
    _Out_ PVOID* SharedSection)
{
    PDCOMP_CHANNEL Channel = NULL;
    SIZE_T Size;
    ULONG Requested = 0;
    NTSTATUS Status = STATUS_SUCCESS;

    UserEnterExclusive();

    if (!gDcompCompositor)
    {
        Status = STATUS_DEVICE_NOT_READY;
        goto Exit;
    }

    _SEH2_TRY
    {
        ProbeForWrite(SectionSize, sizeof(*SectionSize), sizeof(ULONG));
        Requested = *SectionSize;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    if (!NT_SUCCESS(Status))
        goto Exit;

    Channel = ExAllocatePoolWithTag(PagedPool, sizeof(*Channel), TAG_DCOMP);
    if (!Channel)
    {
        Status = STATUS_NO_MEMORY;
        goto Exit;
    }
    RtlZeroMemory(Channel, sizeof(*Channel));

    Channel->Id = DcompAllocateChannelId();
    if (!Channel->Id)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Exit;
    }

    Size = ALIGN_UP_BY(min(max(Requested, PAGE_SIZE), DCOMP_CHANNEL_BUFFER_SIZE), PAGE_SIZE);
    Status = ZwAllocateVirtualMemory(NtCurrentProcess(), &Channel->UserBuffer, 0, &Size, MEM_COMMIT, PAGE_READWRITE);
    if (!NT_SUCCESS(Status))
        goto Exit;

    Channel->BufferSize = Size;
    Channel->Process = PsGetCurrentProcess();

    _SEH2_TRY
    {
        ProbeForWrite(ChannelHandle, sizeof(*ChannelHandle), sizeof(ULONG));
        ProbeForWrite(SharedSection, sizeof(*SharedSection), sizeof(ULONG));
        *ChannelHandle = UlongToHandle(Channel->Id);
        *SectionSize = (ULONG)Size;
        *SharedSection = Channel->UserBuffer;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    if (!NT_SUCCESS(Status))
        goto Exit;

    InsertTailList(&gDcompChannels, &Channel->Link);
    DcompQueueNode(DCOMP_BATCH_OPEN_CHANNEL, Channel->Id, HandleToUlong(PsGetCurrentProcessId()), NULL, 0);
    Channel = NULL;

Exit:
    if (Channel)
    {
        Size = 0;
        if (Channel->UserBuffer)
            ZwFreeVirtualMemory(NtCurrentProcess(), &Channel->UserBuffer, &Size, MEM_RELEASE);
        ExFreePoolWithTag(Channel, TAG_DCOMP);
    }
    UserLeave();
    return Status;
}

NTSTATUS
APIENTRY
NtDCompositionDestroyChannel(
    _In_ HANDLE ChannelHandle)
{
    PDCOMP_CHANNEL Channel;
    NTSTATUS Status = STATUS_SUCCESS;

    UserEnterExclusive();
    Channel = DcompLookupChannel(ChannelHandle);
    if (Channel)
        DcompDestroyChannel(Channel, TRUE);
    else
        Status = STATUS_INVALID_HANDLE;
    UserLeave();
    return Status;
}

NTSTATUS
APIENTRY
NtDCompositionProcessChannelBatchBuffer(
    _In_ HANDLE ChannelHandle,
    _In_ ULONG Length,
    _Out_ PULONG Consumed,
    _Out_ PBOOLEAN MoreWork)
{
    PDCOMP_CHANNEL Channel;
    PUCHAR Copy = NULL;
    ULONG Count = 0;
    NTSTATUS Status = STATUS_SUCCESS;

    UserEnterExclusive();

    Channel = DcompLookupChannel(ChannelHandle);
    if (!Channel)
    {
        Status = STATUS_INVALID_HANDLE;
        goto Exit;
    }
    if (Length > Channel->BufferSize)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Exit;
    }

    /* Parse a private copy so the client cannot change records under validation */
    if (Length)
    {
        Copy = ExAllocatePoolWithTag(PagedPool, Length, TAG_DCOMP);
        if (!Copy)
        {
            Status = STATUS_NO_MEMORY;
            goto Exit;
        }
        _SEH2_TRY
        {
            RtlCopyMemory(Copy, Channel->UserBuffer, Length);
        }
        _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
        {
            Status = _SEH2_GetExceptionCode();
        }
        _SEH2_END;
        if (!NT_SUCCESS(Status))
            goto Exit;

        gDcompParseCopy = Copy;
        gDcompParseUser = Channel->UserBuffer;
        Status = DcompProcessBuffer(Channel, Copy, Length, TRUE, &Count);
        gDcompParseCopy = NULL;
        gDcompParseUser = NULL;
    }

    /* The count is what was processed, which Windows' dcomp checks against what it wrote */
    _SEH2_TRY
    {
        ProbeForWrite(Consumed, sizeof(*Consumed), sizeof(ULONG));
        ProbeForWrite(MoreWork, sizeof(*MoreWork), sizeof(BOOLEAN));
        *Consumed = Count;
        *MoreWork = FALSE;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

Exit:
    if (Copy)
        ExFreePoolWithTag(Copy, TAG_DCOMP);
    UserLeave();
    return Status;
}

/*
 * Gives a shared section resource its section: the caller gets a handle to map and write it,
 * the compositor its own handle to read it.
 */
NTSTATUS
APIENTRY
NtDCompositionCreateAndBindSharedSection(
    _In_ HANDLE ChannelHandle,
    _In_ ULONG ResourceHandle,
    _In_ ULONG Size,
    _Out_ PHANDLE SectionHandle)
{
    PDCOMP_CHANNEL Channel;
    PDCOMP_RESOURCE Resource;
    OBJECT_ATTRIBUTES Attributes;
    LARGE_INTEGER MaximumSize;
    HANDLE KernelHandle = NULL;
    HANDLE ClientHandle = NULL;
    HANDLE CompositorHandle = NULL;
    PVOID Section = NULL;
    KAPC_STATE ApcState;
    ULONG64 Payload[2];
    NTSTATUS Status;

    UserEnterExclusive();

    Channel = DcompLookupChannel(ChannelHandle);
    Resource = Channel ? DcompLookupResource(Channel, ResourceHandle) : NULL;
    if (!Resource || Resource->Type != DCOMP_RESOURCE_SHARED_SECTION || Resource->Shared.Section)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Exit;
    }
    if (!Size || Size > DCOMP_MAX_SHARED_SECTION || !gDcompCompositor)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Exit;
    }

    InitializeObjectAttributes(&Attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    MaximumSize.QuadPart = ALIGN_UP_BY(Size, PAGE_SIZE);
    Status = ZwCreateSection(&KernelHandle, SECTION_ALL_ACCESS, &Attributes, &MaximumSize,
                             PAGE_READWRITE, SEC_COMMIT, NULL);
    if (!NT_SUCCESS(Status))
        goto Exit;
    Status = ObReferenceObjectByHandle(KernelHandle, SECTION_ALL_ACCESS, NULL, KernelMode, &Section, NULL);
    ZwClose(KernelHandle);
    if (!NT_SUCCESS(Status))
        goto Exit;

    Status = ObOpenObjectByPointer(Section, 0, NULL, SECTION_MAP_READ | SECTION_MAP_WRITE | SECTION_QUERY,
                                   MmSectionObjectType, UserMode, &ClientHandle);
    if (!NT_SUCCESS(Status))
        goto Exit;

    /* The compositor writes back into some sections, such as the one a visual capture finishes in */
    KeStackAttachProcess((PKPROCESS)gDcompCompositor, &ApcState);
    Status = ObOpenObjectByPointer(Section, 0, NULL, SECTION_MAP_READ | SECTION_MAP_WRITE | SECTION_QUERY,
                                   MmSectionObjectType, UserMode, &CompositorHandle);
    KeUnstackDetachProcess(&ApcState);
    if (!NT_SUCCESS(Status))
        goto Exit;

    Payload[0] = (ULONG64)(ULONG_PTR)CompositorHandle;
    Payload[1] = Size;
    Status = DcompEmit(Channel, DCOMP_MILCMD_SHARED_SECTION_UPDATE, ResourceHandle, Payload,
                       sizeof(ULONG64) + sizeof(ULONG), NULL, 0);
    if (!NT_SUCCESS(Status))
        goto Exit;
    CompositorHandle = NULL;

    _SEH2_TRY
    {
        ProbeForWrite(SectionHandle, sizeof(*SectionHandle), sizeof(ULONG));
        *SectionHandle = ClientHandle;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    if (!NT_SUCCESS(Status))
        goto Exit;

    Resource->Shared.Section = Section;
    Resource->Shared.Size = Size;
    Section = NULL;
    ClientHandle = NULL;

Exit:
    if (ClientHandle)
        ZwClose(ClientHandle);
    if (CompositorHandle)
    {
        KeStackAttachProcess((PKPROCESS)gDcompCompositor, &ApcState);
        ZwClose(CompositorHandle);
        KeUnstackDetachProcess(&ApcState);
    }
    if (Section)
        ObDereferenceObject(Section);
    UserLeave();
    return Status;
}

NTSTATUS
APIENTRY
NtDCompositionCommitChannel(
    _In_ HANDLE ChannelHandle,
    _Out_opt_ PULONG BatchId,
    _Out_opt_ PBOOLEAN Pending,
    _In_ ULONG Flags,
    _In_opt_ HANDLE SyncObject,
    _In_opt_ PVOID Reserved1,
    _In_opt_ PVOID Reserved2,
    _In_ ULONG Reserved3)
{
    PDCOMP_CHANNEL Channel;
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Id = 0;

    UserEnterExclusive();

    Channel = DcompLookupChannel(ChannelHandle);
    if (!Channel)
    {
        Status = STATUS_INVALID_HANDLE;
        goto Exit;
    }

    if (Channel->PendingSize)
    {
        Status = DcompQueueNode(DCOMP_BATCH_RESOURCE_COMMANDS, Channel->Id, Channel->PendingSize,
                                Channel->Pending, Channel->PendingSize);
        if (!NT_SUCCESS(Status))
            goto Exit;
        Channel->PendingSize = 0;
        DcompReleasePendingShares(Channel);
    }
    Id = ++Channel->BatchId;

    _SEH2_TRY
    {
        if (BatchId)
        {
            ProbeForWrite(BatchId, sizeof(*BatchId), sizeof(ULONG));
            *BatchId = Id;
        }
        if (Pending)
        {
            ProbeForWrite(Pending, sizeof(*Pending), sizeof(BOOLEAN));
            *Pending = FALSE;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

Exit:
    UserLeave();
    return Status;
}

NTSTATUS
APIENTRY
NtDCompositionWaitForChannel(
    _In_ HANDLE ChannelHandle,
    _In_ BOOL WaitAll)
{
    NTSTATUS Status;

    UserEnterShared();
    Status = DcompLookupChannel(ChannelHandle) ? STATUS_SUCCESS : STATUS_INVALID_HANDLE;
    UserLeave();
    return Status;
}

NTSTATUS
APIENTRY
NtDCompositionSetChannelConnectionId(
    _In_ HANDLE ChannelHandle,
    _In_ ULONG Slot,
    _In_ ULONG64 ConnectionId)
{
    PDCOMP_CHANNEL Channel;
    NTSTATUS Status = STATUS_SUCCESS;

    UserEnterExclusive();
    Channel = DcompLookupChannel(ChannelHandle);
    if (Channel)
        Channel->ConnectionId[Slot ? 1 : 0] = ConnectionId;
    else
        Status = STATUS_INVALID_HANDLE;
    UserLeave();
    return Status;
}

/* Hands the compositor everything queued since its last call, laid out in its own address space */
NTSTATUS
APIENTRY
NtDCompositionGetConnectionBatch(
    _In_ HANDLE Connection,
    _In_opt_ PVOID Context,
    _Out_ PVOID* ListHead)
{
    PLIST_ENTRY Entry;
    SIZE_T Total = 0;
    SIZE_T Size = 0;
    PUCHAR Base = NULL;
    PDCOMP_BATCH_NODE Previous = NULL;
    NTSTATUS Status = STATUS_SUCCESS;

    UserEnterExclusive();

    if (Connection != DCOMP_COMPOSITOR_CONNECTION || PsGetCurrentProcess() != gDcompCompositor)
    {
        Status = STATUS_ACCESS_DENIED;
        goto Exit;
    }

    if (gDcompUserList)
    {
        ZwFreeVirtualMemory(NtCurrentProcess(), &gDcompUserList, &Size, MEM_RELEASE);
        gDcompUserList = NULL;
    }

    for (Entry = gDcompQueue.Flink; Entry != &gDcompQueue; Entry = Entry->Flink)
        Total += sizeof(DCOMP_BATCH_NODE) + CONTAINING_RECORD(Entry, DCOMP_QUEUED, Link)->Size;

    if (Total)
    {
        Size = Total;
        Status = ZwAllocateVirtualMemory(NtCurrentProcess(), (PVOID*)&Base, 0, &Size, MEM_COMMIT, PAGE_READWRITE);
        if (!NT_SUCCESS(Status))
            goto Exit;
        gDcompUserList = Base;
    }

    _SEH2_TRY
    {
        PUCHAR Cursor = Base;

        while (!IsListEmpty(&gDcompQueue))
        {
            PDCOMP_QUEUED Node = CONTAINING_RECORD(RemoveHeadList(&gDcompQueue), DCOMP_QUEUED, Link);
            PDCOMP_BATCH_NODE Out = (PDCOMP_BATCH_NODE)Cursor;

            RtlZeroMemory(Out, sizeof(*Out));
            Out->Type = Node->Type;
            Out->Channel = Node->Channel;
            Out->Value = Node->Value;
            Cursor += sizeof(*Out);

            if (Node->Size)
            {
                Out->Commands = (ULONG64)(ULONG_PTR)Cursor;
                RtlCopyMemory(Cursor, Node->Data, Node->Size);
                Cursor += Node->Size;
            }

            if (Previous)
                Previous->Next = (ULONG64)(ULONG_PTR)Out;
            Previous = Out;
            ExFreePoolWithTag(Node, TAG_DCOMP);
        }

        ProbeForWrite(ListHead, sizeof(*ListHead), sizeof(ULONG));
        *ListHead = Base;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

Exit:
    UserLeave();
    return Status;
}

/* The types Windows makes shareable by handle: capture controllers, region geometries, visuals and visual groups */
static
BOOLEAN
DcompIsShareableType(
    _In_ ULONG Type)
{
    return Type == 19 || Type == 128 || Type == DCOMP_RESOURCE_VISUAL || Type == 183;
}

/**
 * @brief
 * Makes a resource the compositor keeps in its system channel and returns an
 * NT handle to it, which channels open with DCOMP_CMD_OPEN_SHARED_RESOURCE.
 */
NTSTATUS
APIENTRY
NtDCompositionCreateSharedResourceHandle(
    _In_ ULONG Type,
    _Out_ PHANDLE SharedHandle)
{
    PDCOMP_SHARED_OBJECT Shared;
    HANDLE Handle = NULL;
    NTSTATUS Status;

    if (!DcompIsShareableType(Type))
        return STATUS_INVALID_PARAMETER;

    UserEnterExclusive();
    Status = DcompCreateSharedObject(Type, &Shared);
    if (NT_SUCCESS(Status))
    {
        Status = ObOpenObjectByPointer(Shared, 0, NULL, DCOMP_SHARED_ACCESS_ALL,
                                       IntCompositionObjectType(), KernelMode, &Handle);
        ObDereferenceObject(Shared);
    }
    UserLeave();
    if (!NT_SUCCESS(Status))
        return Status;

    _SEH2_TRY
    {
        ProbeForWrite(SharedHandle, sizeof(*SharedHandle), sizeof(ULONG));
        *SharedHandle = Handle;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    if (!NT_SUCCESS(Status))
        ObCloseHandle(Handle, UserMode);
    return Status;
}

static
BOOLEAN
DcompIsOrderedRect(
    _In_ const RECT* Rect)
{
    return Rect->right >= Rect->left && Rect->bottom >= Rect->top;
}

/**
 * @brief
 * Asks the DWM to draw a thumbnail of Source into a shared visual of the
 * caller's. The DWM gets its own handle to the visual and closes it.
 */
NTSTATUS
APIENTRY
NtDCompositionRegisterThumbnailVisual(
    _In_ HWND Destination,
    _In_opt_ HWND Source,
    _In_ ULONG Flags,
    _In_ ULONG PropertyFlags,
    _In_ const RECT* DestinationRect,
    _In_ const RECT* SourceRect,
    _In_ UCHAR Opacity,
    _In_ const ULONG64* ThumbnailId,
    _In_ HANDLE Visual)
{
    DWM_REGISTER_SHARED_THUMBNAIL Message;
    PDWM_SHARED_THUMBNAIL_PROPERTIES Properties = &Message.Properties;
    PDCOMP_SHARED_OBJECT Shared = NULL;
    PEPROCESS Dwm = NULL;
    KAPC_STATE ApcState;
    HANDLE DwmHandle = NULL;
    NTSTATUS Status = STATUS_SUCCESS;

    RtlZeroMemory(&Message, sizeof(Message));
    _SEH2_TRY
    {
        ProbeForRead(ThumbnailId, sizeof(*ThumbnailId), 1);
        ProbeForRead(DestinationRect, sizeof(*DestinationRect), 1);
        ProbeForRead(SourceRect, sizeof(*SourceRect), 1);
        Message.ThumbnailId = *ThumbnailId;
        Properties->Destination = *DestinationRect;
        Properties->Source = *SourceRect;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;
    if (!NT_SUCCESS(Status))
        return Status;

    Properties->Flags = PropertyFlags;
    Properties->Opacity = Opacity;
    Properties->Visible = (Flags >> 2) & 1;
    Properties->SourceClientAreaOnly = (Flags >> 3) & 1;

    /* The thumbnail is placed from the visual's origin and needs a destination and visibility */
    if ((PropertyFlags & (DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE)) != (DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE))
        return STATUS_INVALID_PARAMETER;
    if ((PropertyFlags & DWM_TNP_RECTSOURCE) && !DcompIsOrderedRect(&Properties->Source))
        return STATUS_INVALID_PARAMETER;
    if (!DcompIsOrderedRect(&Properties->Destination) || Properties->Destination.left || Properties->Destination.top)
        return STATUS_INVALID_PARAMETER;
    if (LOWORD(HandleToUlong(Destination)) == LOWORD(HandleToUlong(Source)))
        return STATUS_INVALID_PARAMETER;

    UserEnterExclusive();

    Status = DcompReferenceShared(Visual, DCOMP_SHARED_ACCESS_READ, &Shared);
    if (NT_SUCCESS(Status) && Shared->Type != DCOMP_RESOURCE_VISUAL)
        Status = STATUS_INVALID_PARAMETER;
    if (NT_SUCCESS(Status))
    {
        Dwm = IntDwmReferenceProcess();
        if (!Dwm)
            Status = STATUS_DEVICE_NOT_READY;
    }
    if (NT_SUCCESS(Status))
    {
        KeStackAttachProcess((PKPROCESS)Dwm, &ApcState);
        Status = ObOpenObjectByPointer(Shared, 0, NULL, DCOMP_SHARED_ACCESS_ALL,
                                       IntCompositionObjectType(), KernelMode, &DwmHandle);
        KeUnstackDetachProcess(&ApcState);
    }
    if (NT_SUCCESS(Status))
    {
        Message.Command = DWM_PORT_REGISTER_SHARED_THUMBNAIL;
        Message.Destination = (ULONG64)(ULONG_PTR)Destination;
        Message.Source = (ULONG64)(ULONG_PTR)Source;
        Message.SourceIsDesktop = Flags & 1;
        Message.Mode = (Flags >> 1) & 1;
        Message.Visual = (ULONG64)(ULONG_PTR)DwmHandle;
        Status = IntDwmSendMessage(&Message.Header, sizeof(Message));
        if (!NT_SUCCESS(Status))
        {
            KeStackAttachProcess((PKPROCESS)Dwm, &ApcState);
            ObCloseHandle(DwmHandle, KernelMode);
            KeUnstackDetachProcess(&ApcState);
        }
    }

    if (Dwm)
        ObDereferenceObject(Dwm);
    if (Shared)
        ObDereferenceObject(Shared);
    UserLeave();
    return Status;
}
