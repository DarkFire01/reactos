/* Windowless RichEdit text marks */

#define COBJMACROS

#include "editor.h"
#include "richole.h"
#include "tom.h"
#include "textserv.h"
#include "wine/debug.h"
#include "editstr.h"

WINE_DEFAULT_DEBUG_CHANNEL(richedit);

const IID TextMarksId = {0x6bda2cdc, 0xd9b3, 0x4310, {0x8f, 0xcb, 0x56, 0x90, 0x30, 0x8c, 0x2e, 0x7c}};

typedef struct text_marks MARKS;

typedef struct
{
    struct list Entry;
    LONG Handle;
    IUnknown *Object;
    ITextRange *Range;
} TRACKER;

typedef struct _TRACKER_ENUM TRACKER_ENUM;

struct _TRACKER_ENUM
{
    const struct tracker_methods *Methods;
    LONG References;
    ULONG Count;
    ULONG Position;
    LONG Handles[1];
};

struct tracker_methods
{
    HRESULT (WINAPI *QueryInterface)(TRACKER_ENUM *, REFIID, void **);
    ULONG (WINAPI *AddRef)(TRACKER_ENUM *);
    ULONG (WINAPI *Release)(TRACKER_ENUM *);
    HRESULT (WINAPI *Clone)(TRACKER_ENUM *, TRACKER_ENUM **);
    HRESULT (WINAPI *Next)(TRACKER_ENUM *, ULONG, LONG *, ULONG *);
    HRESULT (WINAPI *Reset)(TRACKER_ENUM *);
    HRESULT (WINAPI *Skip)(TRACKER_ENUM *, ULONG);
};

static
HRESULT
WINAPI
EnumQuery(
    _Inout_ TRACKER_ENUM *Enum,
    _In_ REFIID Id,
    _COM_Outptr_ void **Result)
{
    static const IID EnumId = {0xc78232b3, 0xa5b8, 0x4613, {0xb6, 0xc3, 0x68, 0x5e, 0x5c, 0xe2, 0xd2, 0x59}};

    if (!Result)
        return E_POINTER;
    *Result = NULL;
    if (!IsEqualIID(Id, &IID_IUnknown) && !IsEqualIID(Id, &EnumId))
        return E_NOINTERFACE;
    InterlockedIncrement(&Enum->References);
    *Result = Enum;
    return S_OK;
}

static
ULONG
WINAPI
EnumAddRef(
    _Inout_ TRACKER_ENUM *Enum)
{
    return InterlockedIncrement(&Enum->References);
}

static
ULONG
WINAPI
EnumRelease(
    _Inout_ TRACKER_ENUM *Enum)
{
    LONG Count = InterlockedDecrement(&Enum->References);

    if (!Count)
        free(Enum);
    return Count;
}

static
HRESULT
WINAPI
EnumClone(
    _In_ TRACKER_ENUM *Enum,
    _Outptr_ TRACKER_ENUM **Result)
{
    SIZE_T Size = FIELD_OFFSET(TRACKER_ENUM, Handles) + Enum->Count * sizeof(LONG);

    if (!Result)
        return E_POINTER;
    *Result = malloc(Size);
    if (!*Result)
        return E_OUTOFMEMORY;
    memcpy(*Result, Enum, Size);
    (*Result)->References = 1;
    return S_OK;
}

static
HRESULT
WINAPI
EnumNext(
    _Inout_ TRACKER_ENUM *Enum,
    _In_ ULONG Count,
    _Out_writes_(Count) LONG *Handles,
    _Out_opt_ ULONG *Fetched)
{
    ULONG Available = min(Count, Enum->Count - Enum->Position);

    if (!Handles || (!Fetched && Count != 1))
        return E_INVALIDARG;
    if (Fetched)
        *Fetched = Available;
    memcpy(Handles, Enum->Handles + Enum->Position, Available * sizeof(*Handles));
    Enum->Position += Available;
    return Available == Count ? S_OK : S_FALSE;
}

static
HRESULT
WINAPI
EnumReset(
    _Inout_ TRACKER_ENUM *Enum)
{
    Enum->Position = 0;
    return S_OK;
}

static
HRESULT
WINAPI
EnumSkip(
    _Inout_ TRACKER_ENUM *Enum,
    _In_ ULONG Count)
{
    ULONG Available = min(Count, Enum->Count - Enum->Position);

    Enum->Position += Available;
    return Available == Count ? S_OK : S_FALSE;
}

static const struct tracker_methods EnumMethods =
{
    EnumQuery, EnumAddRef, EnumRelease, EnumClone, EnumNext, EnumReset, EnumSkip
};

static
struct text_services *
MarkOwner(
    _In_ MARKS *Marks)
{
    return CONTAINING_RECORD(Marks, struct text_services, Marks);
}

static
HRESULT
WINAPI
MarkQuery(
    _In_ MARKS *Marks,
    _In_ REFIID Id,
    _COM_Outptr_ void **Result)
{
    return IUnknown_QueryInterface(MarkOwner(Marks)->outer_unk, Id, Result);
}

static
ULONG
WINAPI
MarkAddRef(
    _In_ MARKS *Marks)
{
    return IUnknown_AddRef(MarkOwner(Marks)->outer_unk);
}

static
ULONG
WINAPI
MarkRelease(
    _In_ MARKS *Marks)
{
    return IUnknown_Release(MarkOwner(Marks)->outer_unk);
}

static
TRACKER *
FindTracker(
    _In_ MARKS *Marks,
    _In_ LONG Handle)
{
    TRACKER *Item;

    LIST_FOR_EACH_ENTRY(Item, &Marks->Trackers, TRACKER, Entry)
    {
        if (Item->Handle == Handle)
            return Item;
    }
    return NULL;
}

static
HRESULT
WINAPI
InsertTracker(
    _Inout_ MARKS *Marks,
    _In_ LONG Start,
    _In_ LONG End,
    _In_ IUnknown *Object,
    _Out_ LONG *Handle)
{
    TRACKER *Item, *Next;
    struct list *Before = &Marks->Trackers;
    LONG Id = 0;
    HRESULT Status;

    if (!Object || !Handle || Start < 0 || End < Start)
        return E_INVALIDARG;

    LIST_FOR_EACH_ENTRY(Next, &Marks->Trackers, TRACKER, Entry)
    {
        if (Next->Handle != Id)
        {
            Before = &Next->Entry;
            break;
        }
        ++Id;
    }

    Item = malloc(sizeof(*Item));
    if (!Item)
        return E_OUTOFMEMORY;
    Status = ITextDocument2Old_Range(&MarkOwner(Marks)->ITextDocument2Old_iface, Start, End, &Item->Range);
    if (FAILED(Status))
    {
        free(Item);
        return Status;
    }
    Item->Handle = Id;
    Item->Object = Object;
    IUnknown_AddRef(Object);
    list_add_before(Before, &Item->Entry);
    Marks->HasTrackers = TRUE;
    *Handle = Id;
    return S_OK;
}

static
HRESULT
WINAPI
GetTrackerRange(
    _In_ MARKS *Marks,
    _In_ LONG Handle,
    _Out_ LONG *Start,
    _Out_ LONG *End)
{
    TRACKER *Item = FindTracker(Marks, Handle);
    HRESULT Status;

    if (!Item || !Start || !End)
        return E_INVALIDARG;
    Status = ITextRange_GetStart(Item->Range, Start);
    if (FAILED(Status))
        return Status;
    return ITextRange_GetEnd(Item->Range, End);
}

static
HRESULT
WINAPI
SetTrackerRange(
    _Inout_ MARKS *Marks,
    _In_ LONG Handle,
    _In_ LONG Start,
    _In_ LONG End)
{
    TRACKER *Item = FindTracker(Marks, Handle);
    HRESULT Status;

    if (!Item || Start < 0 || End < Start)
        return E_INVALIDARG;
    Status = ITextRange_SetRange(Item->Range, Start, End);
    return FAILED(Status) ? Status : S_OK;
}

static
HRESULT
WINAPI
GetTracker(
    _In_ MARKS *Marks,
    _In_ LONG Handle,
    _COM_Outptr_ IUnknown **Object)
{
    TRACKER *Item = FindTracker(Marks, Handle);

    if (!Object)
        return E_INVALIDARG;
    *Object = NULL;
    if (!Item)
        return E_INVALIDARG;
    IUnknown_AddRef(Item->Object);
    *Object = Item->Object;
    return S_OK;
}

static
HRESULT
WINAPI
RemoveTracker(
    _Inout_ MARKS *Marks,
    _In_ LONG Handle)
{
    TRACKER *Item = FindTracker(Marks, Handle);

    if (!Item)
        return E_INVALIDARG;
    list_remove(&Item->Entry);
    ITextRange_Release(Item->Range);
    IUnknown_Release(Item->Object);
    free(Item);
    return S_OK;
}

static
HRESULT
WINAPI
TrackersAt(
    _In_ MARKS *Marks,
    _In_ LONG Position,
    _Outptr_result_maybenull_ TRACKER_ENUM **Result)
{
    TRACKER_ENUM *Enum;
    TRACKER *Item;
    SIZE_T Count;
    LONG Start, End;

    if (!Result)
        return E_INVALIDARG;
    *Result = NULL;
    if (!Marks->HasTrackers)
        return E_INVALIDARG;
    Count = list_count(&Marks->Trackers);
    if (!Count)
        return S_FALSE;
    if (Count > ((SIZE_T)-1 - sizeof(*Enum)) / sizeof(LONG))
        return E_OUTOFMEMORY;
    Enum = malloc(sizeof(*Enum) + (Count - 1) * sizeof(LONG));
    if (!Enum)
        return E_OUTOFMEMORY;
    Enum->Methods = &EnumMethods;
    Enum->References = 1;
    Enum->Position = 0;
    Enum->Count = 0;
    LIST_FOR_EACH_ENTRY(Item, &Marks->Trackers, TRACKER, Entry)
    {
        if (Position >= 0)
        {
            ITextRange_GetStart(Item->Range, &Start);
            ITextRange_GetEnd(Item->Range, &End);
            if (Position < Start || Position > End)
                continue;
        }
        Enum->Handles[Enum->Count++] = Item->Handle;
    }
    if (!Enum->Count)
    {
        free(Enum);
        return S_FALSE;
    }
    *Result = Enum;
    return S_OK;
}

static
HRESULT
WINAPI
AllTrackers(
    _In_ MARKS *Marks,
    _Outptr_result_maybenull_ TRACKER_ENUM **Result)
{
    return TrackersAt(Marks, -1, Result);
}

static
HRESULT
WINAPI
SetFactory(
    _Inout_ MARKS *Marks,
    _In_opt_ void *Factory,
    _In_opt_ void *Context)
{
    Marks->BlobFactory = Factory;
    Marks->FactoryContext = Context;
    return S_OK;
}

static
HRESULT
WINAPI
SetDataFactory(
    _Inout_ MARKS *Marks,
    _In_opt_ void *Factory)
{
    Marks->DataFactory = Factory;
    return S_OK;
}

static
HRESULT
WINAPI
InsertInline(
    _In_ MARKS *Marks,
    _In_ LONG Position,
    _In_ IUnknown *Object,
    _In_ ULONG Flags,
    _In_ BYTE Format,
    _Out_ LONG *Handle)
{
    if (!Object || !Handle || Position < 0)
        return E_INVALIDARG;
    return E_NOTIMPL;
}

static
HRESULT
WINAPI
InsertBlock(
    _In_ MARKS *Marks,
    _In_ LONG Position,
    _In_ IUnknown *Object,
    _In_ ULONG Flags,
    _In_ const void *Options,
    _Out_ LONG *Handle)
{
    if (!Options || !Object || !Handle || Position < 0)
        return E_INVALIDARG;
    return E_NOTIMPL;
}

static
HRESULT
WINAPI
PinObject(
    _In_ MARKS *Marks,
    _In_ POINT *Point,
    _In_ LONG Handle)
{
    return E_INVALIDARG;
}

static
HRESULT
WINAPI
ObjectById(
    _In_ MARKS *Marks,
    _In_ LONG Handle,
    _Outptr_ IUnknown **Result)
{
    if (Result)
        *Result = NULL;
    return E_INVALIDARG;
}

static
HRESULT
WINAPI
FindObject(
    _In_ MARKS *Marks,
    _In_ LONG Position,
    _In_ LONG Direction,
    _Out_ LONG *Offset,
    _Out_ LONG *Handle)
{
    return S_FALSE;
}

static
HRESULT
WINAPI
ObjectPosition(
    _In_ MARKS *Marks,
    _In_ LONG Handle,
    _Out_ LONG *Position)
{
    return E_INVALIDARG;
}

static
HRESULT
WINAPI
AllObjects(
    _In_ MARKS *Marks,
    _Outptr_result_maybenull_ IUnknown **Result)
{
    if (!Result)
        return E_INVALIDARG;
    *Result = NULL;
    return S_FALSE;
}

static
HRESULT
WINAPI
ObjectsAt(
    _In_ MARKS *Marks,
    _In_ POINT Point,
    _Outptr_result_maybenull_ IUnknown **Result)
{
    return AllObjects(Marks, Result);
}

static
HRESULT
WINAPI
ObjectsInRect(
    _In_ MARKS *Marks,
    _In_ RECT Rect,
    _Outptr_result_maybenull_ IUnknown **Result)
{
    return AllObjects(Marks, Result);
}

static
HRESULT
WINAPI
ObjectRect(
    _In_ MARKS *Marks,
    _In_ LONG Handle,
    _In_ LONG Edge,
    _Out_ RECT *Rect)
{
    return E_INVALIDARG;
}

static
HRESULT
WINAPI
MissingObject(
    _In_ MARKS *Marks,
    _In_ LONG Handle)
{
    return E_INVALIDARG;
}

static
HRESULT
WINAPI
TextRect(
    _In_ MARKS *Marks,
    _In_ LONG Position,
    _In_ ULONG Type,
    _In_ ULONG Flags,
    _Out_ RECT *Rect)
{
    if (!Rect || Position < 0 || Type != 0x10 || (Flags & ~0x400u))
        return E_INVALIDARG;
    return S_FALSE;
}

static
HRESULT
WINAPI
PositionFromPoint(
    _In_ MARKS *Marks,
    _In_ POINT Point,
    _In_ ULONG Type,
    _In_ ULONG Flags,
    _Out_ LONG *Position,
    _Out_opt_ void *Details)
{
    ME_TextEditor *Editor = MarkOwner(Marks)->editor;
    ME_Cursor Cursor;

    if (!Position)
        return E_INVALIDARG;
    if (Details)
        return E_NOTIMPL;
    ME_WrapMarkedParagraphs(Editor);
    cursor_from_coords(Editor, Point.x, Point.y, &Cursor);
    *Position = ME_GetCursorOfs(&Cursor);
    return S_OK;
}

static
HRESULT
WINAPI
GetDiagnostics(
    _In_ MARKS *Marks,
    _Outptr_ IUnknown **Result)
{
    if (!Result)
        return E_INVALIDARG;
    *Result = NULL;
    return E_NOTIMPL;
}

struct mark_methods
{
    HRESULT (WINAPI *QueryInterface)(MARKS *, REFIID, void **);
    ULONG (WINAPI *AddRef)(MARKS *);
    ULONG (WINAPI *Release)(MARKS *);
    HRESULT (WINAPI *SetFactory)(MARKS *, void *, void *);
    HRESULT (WINAPI *InsertInline)(MARKS *, LONG, IUnknown *, ULONG, BYTE, LONG *);
    HRESULT (WINAPI *InsertBlock)(MARKS *, LONG, IUnknown *, ULONG, const void *, LONG *);
    HRESULT (WINAPI *Pin)(MARKS *, POINT *, LONG);
    HRESULT (WINAPI *Object)(MARKS *, LONG, IUnknown **);
    HRESULT (WINAPI *Find)(MARKS *, LONG, LONG, LONG *, LONG *);
    HRESULT (WINAPI *Position)(MARKS *, LONG, LONG *);
    HRESULT (WINAPI *AtPoint)(MARKS *, POINT, IUnknown **);
    HRESULT (WINAPI *All)(MARKS *, IUnknown **);
    HRESULT (WINAPI *Rect)(MARKS *, LONG, LONG, RECT *);
    HRESULT (WINAPI *Changed)(MARKS *, LONG);
    HRESULT (WINAPI *Remove)(MARKS *, LONG);
    HRESULT (WINAPI *InsertTracker)(MARKS *, LONG, LONG, IUnknown *, LONG *);
    HRESULT (WINAPI *GetRange)(MARKS *, LONG, LONG *, LONG *);
    HRESULT (WINAPI *SetRange)(MARKS *, LONG, LONG, LONG);
    HRESULT (WINAPI *TrackersAt)(MARKS *, LONG, TRACKER_ENUM **);
    HRESULT (WINAPI *AllTrackers)(MARKS *, TRACKER_ENUM **);
    HRESULT (WINAPI *Tracker)(MARKS *, LONG, IUnknown **);
    HRESULT (WINAPI *RemoveTracker)(MARKS *, LONG);
    HRESULT (WINAPI *TextRect)(MARKS *, LONG, ULONG, ULONG, RECT *);
    HRESULT (WINAPI *HitTest)(MARKS *, POINT, ULONG, ULONG, LONG *, void *);
    HRESULT (WINAPI *SetDataFactory)(MARKS *, void *);
    HRESULT (WINAPI *InRect)(MARKS *, RECT, IUnknown **);
    HRESULT (WINAPI *Diagnostics)(MARKS *, IUnknown **);
};

static const struct mark_methods MarkMethods =
{
    MarkQuery, MarkAddRef, MarkRelease, SetFactory, InsertInline, InsertBlock,
    PinObject, ObjectById, FindObject, ObjectPosition, ObjectsAt, AllObjects,
    ObjectRect, MissingObject, MissingObject, InsertTracker, GetTrackerRange,
    SetTrackerRange, TrackersAt, AllTrackers, GetTracker, RemoveTracker,
    TextRect, PositionFromPoint, SetDataFactory, ObjectsInRect, GetDiagnostics
};

void
InitializeTextMarks(
    _Out_ MARKS *Marks)
{
    memset(Marks, 0, sizeof(*Marks));
    Marks->Methods = &MarkMethods;
    list_init(&Marks->Trackers);
}

void
DestroyTextMarks(
    _Inout_ MARKS *Marks)
{
    while (!list_empty(&Marks->Trackers))
    {
        TRACKER *Item = LIST_ENTRY(list_head(&Marks->Trackers), TRACKER, Entry);
        RemoveTracker(Marks, Item->Handle);
    }
}
