/*
 * PROJECT:     ReactOS Shell Core
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Per window scale factors and file backed random access streams
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <stdarg.h>

#define COBJMACROS

#include "windef.h"
#include "winbase.h"
#include "wingdi.h"
#include "winuser.h"
#include "objbase.h"
#include "shellscalingapi.h"
#include "shcore.h"
#define WINSHLWAPI
#include "shlwapi.h"

/* Declared by shellscalingapi.h only for Windows 8.1 and up */
HRESULT
WINAPI
GetScaleFactorForMonitor(
    _In_ HMONITOR Monitor,
    _Out_ DEVICE_SCALE_FACTOR *Scale);

/* Scale thresholds above which legacy modern apps snap to a fixed scale */
static const UINT ShLegacyScaleThreshold[] = { 129, 178 };
static const UINT ShLegacyScaleValue[] = { 140, 180 };

typedef struct _SH_SCALE_SINK SH_SCALE_SINK, *PSH_SCALE_SINK;

typedef struct _SH_SCALE_SINK_VTBL
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(PSH_SCALE_SINK This, REFIID Iid, void **Object);
    ULONG (STDMETHODCALLTYPE *AddRef)(PSH_SCALE_SINK This);
    ULONG (STDMETHODCALLTYPE *Release)(PSH_SCALE_SINK This);
    HRESULT (STDMETHODCALLTYPE *ScaleChanged)(PSH_SCALE_SINK This, UINT Scale);
} SH_SCALE_SINK_VTBL;

struct _SH_SCALE_SINK
{
    const SH_SCALE_SINK_VTBL *lpVtbl;
};

typedef struct _SH_SINK_ENTRY
{
    struct _SH_SINK_ENTRY *Next;
    HWND Window;
    PSH_SCALE_SINK Sink;
    HWND NotifyWindow;
    UINT Message;
    DWORD Cookie;
    DWORD ThreadId;
    UINT LastScale;
} SH_SINK_ENTRY, *PSH_SINK_ENTRY;

typedef struct _SH_HOOK_ENTRY
{
    struct _SH_HOOK_ENTRY *Next;
    DWORD ThreadId;
    HWINEVENTHOOK Hook;
} SH_HOOK_ENTRY, *PSH_HOOK_ENTRY;

static SRWLOCK ShSinkLock = SRWLOCK_INIT;
static PSH_SINK_ENTRY ShSinks;
static PSH_HOOK_ENTRY ShHooks;
static LONG ShNextCookie;

/**
 * @brief
 * Gets the scale factor of the monitor a window is on, adjusted for legacy
 * scaling and any per window override.
 */
HRESULT
WINAPI
GetScaleFactorForWindow(
    _In_opt_ HWND Window,
    _Out_ DEVICE_SCALE_FACTOR *Scale)
{
    DEVICE_SCALE_FACTOR MonitorScale = SCALE_100_PERCENT;
    HMONITOR Monitor;
    UINT Result;
    UINT Override;
    UINT Index;
    HRESULT Status;

    *Scale = SCALE_100_PERCENT;

    if (Window && !IsWindow(Window))
        return HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE);

    if (Window)
    {
        Monitor = MonitorFromWindow(Window, MONITOR_DEFAULTTONEAREST);
    }
    else
    {
        POINT Origin = { 0, 0 };
        Monitor = MonitorFromPoint(Origin, MONITOR_DEFAULTTOPRIMARY);
    }

    Status = GetScaleFactorForMonitor(Monitor, &MonitorScale);
    if (FAILED(Status))
        return Status;

    Result = (UINT)MonitorScale;
    if (Window && LOBYTE((ULONG_PTR)GetPropW(Window, L"WindowLegacyScaleFactor")))
    {
        Result = SCALE_100_PERCENT;
        for (Index = 0; Index < ARRAYSIZE(ShLegacyScaleThreshold); Index++)
        {
            if ((UINT)MonitorScale >= ShLegacyScaleThreshold[Index])
                Result = ShLegacyScaleValue[Index];
        }
    }

    Override = Window ? (UINT)(ULONG_PTR)GetPropW(Window, L"WindowOverrideScaleFactor") : 0;
    if (!Override)
        Override = 100;

    *Scale = (DEVICE_SCALE_FACTOR)(Result * Override / 100);
    return S_OK;
}

static
UINT
ShCurrentWindowScale(
    _In_ HWND Window)
{
    DEVICE_SCALE_FACTOR Scale = SCALE_100_PERCENT;

    GetScaleFactorForWindow(Window, &Scale);
    return (UINT)Scale;
}

static
VOID
CALLBACK
ShWindowEventProc(
    _In_ HWINEVENTHOOK Hook,
    _In_ DWORD Event,
    _In_ HWND Window,
    _In_ LONG ObjectId,
    _In_ LONG ChildId,
    _In_ DWORD EventThread,
    _In_ DWORD EventTime)
{
    PSH_SCALE_SINK Notify[16];
    UINT NotifyScale[16];
    PSH_SINK_ENTRY *Link;
    PSH_SINK_ENTRY Entry;
    DWORD ThreadId = GetCurrentThreadId();
    ULONG Count = 0;
    ULONG Index;
    UINT Scale = 0;
    BOOL ScaleRead = FALSE;

    UNREFERENCED_PARAMETER(Hook);
    UNREFERENCED_PARAMETER(EventThread);
    UNREFERENCED_PARAMETER(EventTime);

    if (!Window || ObjectId != OBJID_WINDOW || ChildId != CHILDID_SELF)
        return;

    AcquireSRWLockExclusive(&ShSinkLock);
    Link = &ShSinks;
    while ((Entry = *Link) != NULL)
    {
        if (Entry->Window != Window || Entry->ThreadId != ThreadId)
        {
            Link = &Entry->Next;
            continue;
        }

        /* A destroyed window takes its registrations with it */
        if (Event == EVENT_OBJECT_DESTROY)
        {
            *Link = Entry->Next;
            if (Entry->Sink && Count < ARRAYSIZE(Notify))
            {
                Notify[Count] = Entry->Sink;
                NotifyScale[Count++] = 0;
            }
            else if (Entry->Sink)
            {
                Entry->Sink->lpVtbl->Release(Entry->Sink);
            }
            HeapFree(GetProcessHeap(), 0, Entry);
            continue;
        }

        if (!ScaleRead)
        {
            Scale = ShCurrentWindowScale(Window);
            ScaleRead = TRUE;
        }

        /* wParam carries the change flags, bit 0 is the scale factor */
        if (Scale != Entry->LastScale && !Entry->Sink)
        {
            Entry->LastScale = Scale;
            PostMessageW(Entry->NotifyWindow, Entry->Message, 1, 0);
        }
        else if (Scale != Entry->LastScale && Count < ARRAYSIZE(Notify))
        {
            Entry->LastScale = Scale;
            Entry->Sink->lpVtbl->AddRef(Entry->Sink);
            Notify[Count] = Entry->Sink;
            NotifyScale[Count++] = Scale;
        }
        Link = &Entry->Next;
    }
    ReleaseSRWLockExclusive(&ShSinkLock);

    for (Index = 0; Index < Count; Index++)
    {
        if (NotifyScale[Index])
            Notify[Index]->lpVtbl->ScaleChanged(Notify[Index], NotifyScale[Index]);
        Notify[Index]->lpVtbl->Release(Notify[Index]);
    }
}

/* Called with the lock held. Sinks are called back on the thread that registered them */
static
BOOL
ShEnsureThreadHook(VOID)
{
    DWORD ThreadId = GetCurrentThreadId();
    PSH_HOOK_ENTRY Entry;

    for (Entry = ShHooks; Entry; Entry = Entry->Next)
    {
        if (Entry->ThreadId == ThreadId)
            return TRUE;
    }

    Entry = HeapAlloc(GetProcessHeap(), 0, sizeof(*Entry));
    if (!Entry)
        return FALSE;

    Entry->Hook = SetWinEventHook(EVENT_OBJECT_DESTROY,
                                  EVENT_OBJECT_LOCATIONCHANGE,
                                  NULL,
                                  ShWindowEventProc,
                                  GetCurrentProcessId(),
                                  0,
                                  WINEVENT_OUTOFCONTEXT);
    if (!Entry->Hook)
    {
        HeapFree(GetProcessHeap(), 0, Entry);
        return FALSE;
    }

    Entry->ThreadId = ThreadId;
    Entry->Next = ShHooks;
    ShHooks = Entry;
    return TRUE;
}

/* Either Sink or NotifyWindow receives the scale changes of Window */
static
HRESULT
ShAddScaleRegistration(
    _In_opt_ HWND Window,
    _In_opt_ PSH_SCALE_SINK Sink,
    _In_opt_ HWND NotifyWindow,
    _In_ UINT Message,
    _Out_ DWORD *Cookie)
{
    PSH_SINK_ENTRY Entry;

    Entry = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Entry));
    if (!Entry)
        return E_OUTOFMEMORY;

    Entry->Window = Window;
    Entry->Sink = Sink;
    Entry->NotifyWindow = NotifyWindow;
    Entry->Message = Message;
    Entry->ThreadId = GetCurrentThreadId();
    Entry->LastScale = ShCurrentWindowScale(Window);

    AcquireSRWLockExclusive(&ShSinkLock);
    if (!ShEnsureThreadHook())
    {
        ReleaseSRWLockExclusive(&ShSinkLock);
        HeapFree(GetProcessHeap(), 0, Entry);
        return E_OUTOFMEMORY;
    }

    Entry->Cookie = (DWORD)InterlockedIncrement(&ShNextCookie);
    if (Sink)
        Sink->lpVtbl->AddRef(Sink);
    Entry->Next = ShSinks;
    ShSinks = Entry;
    ReleaseSRWLockExclusive(&ShSinkLock);

    *Cookie = Entry->Cookie;
    return S_OK;
}

/**
 * @brief
 * Registers a sink that is told when the scale factor of a window changes.
 */
HRESULT
WINAPI
RegisterScaleChangeSinkForWindow(
    _In_ HWND Window,
    _In_ PSH_SCALE_SINK Sink,
    _Out_ DWORD *Cookie)
{
    *Cookie = 0;

    if (!Sink || (Window && !IsWindow(Window)))
        return E_INVALIDARG;

    return ShAddScaleRegistration(Window, Sink, NULL, 0, Cookie);
}

/**
 * @brief
 * Posts Message to NotifyWindow whenever the scale factor of Window changes.
 */
HRESULT
WINAPI
RegisterScaleChangeNotificationsForWindow(
    _In_opt_ HWND Window,
    _In_ HWND NotifyWindow,
    _In_ UINT Message,
    _Out_ DWORD *Cookie)
{
    *Cookie = 0;

    if (!IsWindow(NotifyWindow) || (Window && !IsWindow(Window)))
        return E_INVALIDARG;

    return ShAddScaleRegistration(Window, NULL, NotifyWindow, Message, Cookie);
}

/**
 * @brief
 * Removes a registration added by RegisterScaleChangeSinkForWindow or
 * RegisterScaleChangeNotificationsForWindow. A window with no registrations
 * left is not an error.
 */
HRESULT
WINAPI
RevokeScaleChangeNotificationsForWindow(
    _In_ HWND Window,
    _In_ DWORD Cookie)
{
    PSH_SCALE_SINK Sink = NULL;
    PSH_SINK_ENTRY *Link;
    PSH_SINK_ENTRY Entry;
    BOOL WindowKnown = FALSE;
    BOOL Found = FALSE;

    AcquireSRWLockExclusive(&ShSinkLock);
    for (Link = &ShSinks; (Entry = *Link) != NULL; Link = &Entry->Next)
    {
        if (Entry->Window != Window)
            continue;

        WindowKnown = TRUE;
        if (Entry->Cookie == Cookie)
        {
            *Link = Entry->Next;
            Sink = Entry->Sink;
            Found = TRUE;
            HeapFree(GetProcessHeap(), 0, Entry);
            break;
        }
    }
    ReleaseSRWLockExclusive(&ShSinkLock);

    if (Sink)
        Sink->lpVtbl->Release(Sink);

    if (Found || !WindowKnown)
        return S_OK;

    return E_INVALIDARG;
}

/**
 * @brief
 * Opens a file as a Windows.Storage.Streams random access stream. Read access
 * needs an existing file, read and write access creates it when missing.
 */
HRESULT
WINAPI
CreateRandomAccessStreamOnFile(
    _In_ PCWSTR FilePath,
    _In_ DWORD AccessMode,
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    IStream *Stream = NULL;
    DWORD Mode;
    HRESULT Status;

    if (!Object)
        return E_POINTER;
    *Object = NULL;

    if (!FilePath)
        return E_INVALIDARG;

    if (AccessMode == 0)
        Mode = STGM_READ | STGM_SHARE_DENY_NONE;
    else if (AccessMode == 1)
        Mode = STGM_READWRITE | STGM_SHARE_DENY_NONE;
    else
        return E_INVALIDARG;

    Status = SHCreateStreamOnFileEx(FilePath, Mode, FILE_ATTRIBUTE_NORMAL, AccessMode == 1, NULL, &Stream);
    if (FAILED(Status))
        return Status;

    Status = CreateRandomAccessStreamOverStream(Stream, BSOS_DEFAULT, Iid, Object);
    IStream_Release(Stream);
    return Status;
}

/* EOF */
