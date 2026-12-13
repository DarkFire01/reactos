/*
 * PROJECT:     ReactOS Property System
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Property store over the properties of a window
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"
#include <winreg.h>
#include <winuser.h>
#include <shlwapi.h>
#include <propvarutil.h>
#include "propdesc.h"

/* Window property value that stands for VT_NULL rather than an atom */
#define WINSTORE_NULL_VALUE         ((HANDLE)(ULONG_PTR)0xF0000000)

/* Messages the taskband handles when a window changes its identity */
#define WINSTORE_APPID_CHANGED      (WM_USER + 0x4B)
#define WINSTORE_EDGE_TOUCH_CHANGED (WM_USER + 0x61)

/* Long enough for "{fmtid} pid" */
#define WINSTORE_KEY_CCH            50

/* Values longer than this are cut, the host behaves the same */
#define WINSTORE_VALUE_CCH          MAX_PATH

typedef struct _WINSTORE_OBJECT_WITH_WINDOW WINSTORE_OBJECT_WITH_WINDOW;

typedef struct _WINSTORE_OBJECT_WITH_WINDOW_VTBL
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(WINSTORE_OBJECT_WITH_WINDOW *This, REFIID Iid, void **Object);
    ULONG (STDMETHODCALLTYPE *AddRef)(WINSTORE_OBJECT_WITH_WINDOW *This);
    ULONG (STDMETHODCALLTYPE *Release)(WINSTORE_OBJECT_WITH_WINDOW *This);
    HRESULT (STDMETHODCALLTYPE *SetWindow)(WINSTORE_OBJECT_WITH_WINDOW *This, HWND Window);
    HRESULT (STDMETHODCALLTYPE *GetWindow)(WINSTORE_OBJECT_WITH_WINDOW *This, HWND *Window);
} WINSTORE_OBJECT_WITH_WINDOW_VTBL;

struct _WINSTORE_OBJECT_WITH_WINDOW
{
    const WINSTORE_OBJECT_WITH_WINDOW_VTBL *lpVtbl;
};

typedef struct _WINSTORE
{
    IPropertyStore PropertyStore;
    WINSTORE_OBJECT_WITH_WINDOW ObjectWithWindow;
    LONG RefCount;
    HWND Window;
    IUnknown *Marshaler;
    PROPERTYKEY *Keys;
    UINT KeyCount;
    BOOL KeysValid;
    CRITICAL_SECTION Lock;
    HWND Taskband;
    BOOL NotifyTaskband;
} WINSTORE, *PWINSTORE;

/* Private interface that hands the store its window */
static const IID WinStoreIidObjectWithWindow =
    { 0xb482cd93, 0x28d0, 0x4f19, { 0xb0, 0x18, 0xd0, 0xbd, 0x02, 0x10, 0x2d, 0xcc } };

static const PROPERTYKEY WinStoreKeyAppUserModelId =
    { { 0x9f4c2855, 0x9f79, 0x4b39, { 0xa8, 0xd0, 0xe1, 0xd4, 0x2d, 0xe1, 0xd5, 0xf3 } }, 5 };

static const PROPERTYKEY WinStoreKeyEdgeTouchWhenFullscreen =
    { { 0x32ce38b2, 0x2c9a, 0x41b1, { 0x9b, 0xc5, 0xb3, 0x78, 0x43, 0x94, 0xaa, 0x44 } }, 2 };

static
BOOL
WinStoreKeyEqual(
    _In_ REFPROPERTYKEY Left,
    _In_ const PROPERTYKEY *Right)
{
    return Left->pid == Right->pid && IsEqualGUID(&Left->fmtid, &Right->fmtid);
}

static
PWINSTORE
WinStoreFromStore(
    _In_ IPropertyStore *Iface)
{
    return CONTAINING_RECORD(Iface, WINSTORE, PropertyStore);
}

static
PWINSTORE
WinStoreFromWindowIface(
    _In_ WINSTORE_OBJECT_WITH_WINDOW *Iface)
{
    return CONTAINING_RECORD(Iface, WINSTORE, ObjectWithWindow);
}

static
HRESULT
WinStoreLastError(VOID)
{
    DWORD Error = GetLastError();

    return Error ? HRESULT_FROM_WIN32(Error) : E_FAIL;
}

/* Called with the lock held */
static
VOID
WinStoreForgetKeys(
    _Inout_ PWINSTORE Store)
{
    HeapFree(GetProcessHeap(), 0, Store->Keys);
    Store->Keys = NULL;
    Store->KeyCount = 0;
    Store->KeysValid = FALSE;
}

static
HWND
WinStoreTaskband(
    _Inout_ PWINSTORE Store)
{
    HWND Tray;

    if (Store->Taskband && IsWindow(Store->Taskband))
        return Store->Taskband;

    Tray = FindWindowW(L"Shell_TrayWnd", NULL);
    if (Tray)
        Store->Taskband = (HWND)GetPropW(Tray, L"TaskbandHWND");
    return Store->Taskband;
}

typedef struct _WINSTORE_KEY_LIST
{
    PROPERTYKEY *Keys;
    UINT Count;
    UINT Capacity;
    BOOL Failed;
} WINSTORE_KEY_LIST;

/* Properties named by an atom belong to someone else; the rest that parse as keys are ours */
static
BOOL
CALLBACK
WinStoreEnumProc(
    _In_ HWND Window,
    _In_ LPWSTR Name,
    _In_ HANDLE Data,
    _In_ ULONG_PTR Context)
{
    WINSTORE_KEY_LIST *List = (WINSTORE_KEY_LIST *)Context;
    PROPERTYKEY Key;

    UNREFERENCED_PARAMETER(Window);
    UNREFERENCED_PARAMETER(Data);

    if (IS_INTRESOURCE(Name) || FAILED(PSPropertyKeyFromString(Name, &Key)))
        return TRUE;

    if (List->Count == List->Capacity)
    {
        UINT Capacity = List->Capacity ? List->Capacity * 2 : 8;
        PROPERTYKEY *Grown;

        if (List->Keys)
            Grown = HeapReAlloc(GetProcessHeap(), 0, List->Keys, Capacity * sizeof(*Grown));
        else
            Grown = HeapAlloc(GetProcessHeap(), 0, Capacity * sizeof(*Grown));
        if (!Grown)
        {
            List->Failed = TRUE;
            return FALSE;
        }
        List->Keys = Grown;
        List->Capacity = Capacity;
    }

    List->Keys[List->Count++] = Key;
    return TRUE;
}

/* Splits "a; b; c" into a string vector */
static
HRESULT
WinStoreSplitList(
    _Inout_z_ PWSTR Text,
    _Out_ PROPVARIANT *Value)
{
    PCWSTR Parts[64];
    ULONG Count = 0;
    PWSTR Cursor;
    PWSTR Next;

    for (Cursor = Text; Cursor && Count < ARRAYSIZE(Parts); Cursor = Next)
    {
        Next = wcschr(Cursor, L';');
        if (Next)
            *Next++ = UNICODE_NULL;
        StrTrimW(Cursor, L" ");
        if (*Cursor)
            Parts[Count++] = Cursor;
    }

    return InitPropVariantFromStringVector(Parts, Count, Value);
}

static
BOOL
WinStoreIsMultiValue(
    _In_ REFPROPERTYKEY Key)
{
    IPropertyDescription *Description;
    PROPDESC_TYPE_FLAGS Flags = PDTF_DEFAULT;

    if (FAILED(PSGetPropertyDescription(Key, &IID_IPropertyDescription, (void **)&Description)))
        return FALSE;

    IPropertyDescription_GetTypeFlags(Description, PDTF_MULTIPLEVALUES, &Flags);
    IPropertyDescription_Release(Description);
    return (Flags & PDTF_MULTIPLEVALUES) != 0;
}

static
HRESULT
WinStoreReadWindowValue(
    _In_ PWINSTORE Store,
    _In_z_ PCWSTR Name,
    _In_ BOOL MultiValue,
    _Out_ PROPVARIANT *Value)
{
    WCHAR Text[WINSTORE_VALUE_CCH];
    HANDLE Data = GetPropW(Store->Window, Name);
    HRESULT Status;

    if (Data == WINSTORE_NULL_VALUE)
    {
        Value->vt = VT_NULL;
        return S_OK;
    }

    if (!LOWORD(Data) || !GlobalGetAtomNameW(LOWORD(Data), Text, ARRAYSIZE(Text)))
        return E_FAIL;

    if (MultiValue)
        return WinStoreSplitList(Text, Value);

    Status = SHStrDupW(Text, &Value->pwszVal);
    if (SUCCEEDED(Status))
        Value->vt = VT_LPWSTR;
    return Status;
}

static
HRESULT
STDMETHODCALLTYPE
WinStore_QueryInterface(
    _In_ IPropertyStore *Iface,
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    PWINSTORE Store = WinStoreFromStore(Iface);
    HRESULT Status;

    *Object = NULL;

    if (IsEqualIID(Iid, &IID_IUnknown) || IsEqualIID(Iid, &IID_IPropertyStore))
        *Object = &Store->PropertyStore;
    else if (IsEqualIID(Iid, &WinStoreIidObjectWithWindow))
        *Object = &Store->ObjectWithWindow;

    if (*Object)
    {
        IUnknown_AddRef((IUnknown *)*Object);
        return S_OK;
    }

    if (!IsEqualIID(Iid, &IID_IMarshal))
        return E_NOINTERFACE;

    if (!Store->Marshaler)
    {
        Status = CoCreateFreeThreadedMarshaler((IUnknown *)&Store->PropertyStore, &Store->Marshaler);
        if (FAILED(Status))
            return Status;
    }
    return IUnknown_QueryInterface(Store->Marshaler, Iid, Object);
}

static
ULONG
STDMETHODCALLTYPE
WinStore_AddRef(
    _In_ IPropertyStore *Iface)
{
    return InterlockedIncrement(&WinStoreFromStore(Iface)->RefCount);
}

static
ULONG
STDMETHODCALLTYPE
WinStore_Release(
    _In_ IPropertyStore *Iface)
{
    PWINSTORE Store = WinStoreFromStore(Iface);
    ULONG RefCount = InterlockedDecrement(&Store->RefCount);

    if (!RefCount)
    {
        DeleteCriticalSection(&Store->Lock);
        HeapFree(GetProcessHeap(), 0, Store->Keys);
        if (Store->Marshaler)
            IUnknown_Release(Store->Marshaler);
        HeapFree(GetProcessHeap(), 0, Store);
    }
    return RefCount;
}

static
HRESULT
STDMETHODCALLTYPE
WinStore_GetCount(
    _In_ IPropertyStore *Iface,
    _Out_ DWORD *Count)
{
    PWINSTORE Store = WinStoreFromStore(Iface);
    WINSTORE_KEY_LIST List = { NULL, 0, 0, FALSE };
    BOOL Valid;

    *Count = 0;

    EnterCriticalSection(&Store->Lock);
    Valid = Store->KeysValid;
    LeaveCriticalSection(&Store->Lock);

    if (!Valid)
    {
        if (EnumPropsExW(Store->Window, (PROPENUMPROCEXW)WinStoreEnumProc, (LPARAM)&List) != TRUE || List.Failed)
        {
            HeapFree(GetProcessHeap(), 0, List.Keys);
            return E_FAIL;
        }

        EnterCriticalSection(&Store->Lock);
        if (!Store->KeysValid)
        {
            Store->Keys = List.Keys;
            Store->KeyCount = List.Count;
            Store->KeysValid = TRUE;
            List.Keys = NULL;
        }
        LeaveCriticalSection(&Store->Lock);
        HeapFree(GetProcessHeap(), 0, List.Keys);
    }

    EnterCriticalSection(&Store->Lock);
    *Count = Store->KeyCount;
    LeaveCriticalSection(&Store->Lock);
    return S_OK;
}

static
HRESULT
STDMETHODCALLTYPE
WinStore_GetAt(
    _In_ IPropertyStore *Iface,
    _In_ DWORD Index,
    _Out_ PROPERTYKEY *Key)
{
    PWINSTORE Store = WinStoreFromStore(Iface);
    DWORD Count = 0;
    HRESULT Status;

    Status = WinStore_GetCount(Iface, &Count);
    if (FAILED(Status))
        return Status;
    if (Index >= Count)
        return E_INVALIDARG;

    EnterCriticalSection(&Store->Lock);
    if (Index < Store->KeyCount)
        *Key = Store->Keys[Index];
    else
        Status = E_INVALIDARG;
    LeaveCriticalSection(&Store->Lock);
    return Status;
}

/* A property the window lacks reads as VT_EMPTY */
static
HRESULT
STDMETHODCALLTYPE
WinStore_GetValue(
    _In_ IPropertyStore *Iface,
    _In_ REFPROPERTYKEY Key,
    _Out_ PROPVARIANT *Value)
{
    PWINSTORE Store = WinStoreFromStore(Iface);
    WCHAR Name[WINSTORE_KEY_CCH];
    HRESULT Status;

    if (!Value)
        return E_POINTER;
    PropVariantInit(Value);

    Status = PSStringFromPropertyKey(Key, Name, ARRAYSIZE(Name));
    if (FAILED(Status))
        return Status;

    if (FAILED(WinStoreReadWindowValue(Store, Name, WinStoreIsMultiValue(Key), Value)) || Value->vt == VT_NULL)
        return S_OK;

    return PSCoerceToCanonicalValue(Key, Value);
}

static
HRESULT
STDMETHODCALLTYPE
WinStore_SetValue(
    _In_ IPropertyStore *Iface,
    _In_ REFPROPERTYKEY Key,
    _In_ REFPROPVARIANT Value)
{
    PWINSTORE Store = WinStoreFromStore(Iface);
    WCHAR Name[WINSTORE_KEY_CCH];
    WCHAR Text[WINSTORE_VALUE_CCH];
    HANDLE Previous;
    HANDLE Data;
    BOOL HadValue = FALSE;
    BOOL IsAppId;
    HRESULT Status;

    EnterCriticalSection(&Store->Lock);
    WinStoreForgetKeys(Store);
    LeaveCriticalSection(&Store->Lock);

    Status = PSStringFromPropertyKey(Key, Name, ARRAYSIZE(Name));
    if (FAILED(Status))
        return Status;

    Status = PropVariantToString(Value, Text, ARRAYSIZE(Text));
    if (FAILED(Status))
        return Status;

    Previous = RemovePropW(Store->Window, Name);
    if (Previous != WINSTORE_NULL_VALUE && LOWORD(Previous))
    {
        GlobalDeleteAtom(LOWORD(Previous));
        HadValue = TRUE;
    }

    IsAppId = WinStoreKeyEqual(Key, &WinStoreKeyAppUserModelId);

    /* VT_EMPTY only takes the property away */
    if (Value->vt == VT_EMPTY)
    {
        if (Store->NotifyTaskband && IsAppId && HadValue)
            PostMessageW(WinStoreTaskband(Store), WINSTORE_APPID_CHANGED, (WPARAM)Store->Window, 0);
        return S_OK;
    }

    if (Value->vt == VT_NULL)
    {
        Data = WINSTORE_NULL_VALUE;
    }
    else
    {
        ATOM Atom = GlobalAddAtomW(Text);

        if (!Atom)
            return WinStoreLastError();
        Data = (HANDLE)(ULONG_PTR)Atom;
    }

    if (!SetPropW(Store->Window, Name, Data))
    {
        Status = WinStoreLastError();
        if (Data != WINSTORE_NULL_VALUE)
            GlobalDeleteAtom(LOWORD(Data));
        return Status;
    }

    if (Value->vt == VT_NULL)
        return S_OK;

    if (Store->NotifyTaskband && IsAppId)
        PostMessageW(WinStoreTaskband(Store), WINSTORE_APPID_CHANGED, (WPARAM)Store->Window, 0);
    else if (WinStoreKeyEqual(Key, &WinStoreKeyEdgeTouchWhenFullscreen))
        PostMessageW(WinStoreTaskband(Store), WINSTORE_EDGE_TOUCH_CHANGED, (WPARAM)Store->Window, 0);
    return S_OK;
}

static
HRESULT
STDMETHODCALLTYPE
WinStore_Commit(
    _In_ IPropertyStore *Iface)
{
    UNREFERENCED_PARAMETER(Iface);
    return S_OK;
}

static const IPropertyStoreVtbl WinStoreVtbl =
{
    WinStore_QueryInterface,
    WinStore_AddRef,
    WinStore_Release,
    WinStore_GetCount,
    WinStore_GetAt,
    WinStore_GetValue,
    WinStore_SetValue,
    WinStore_Commit
};

static
HRESULT
STDMETHODCALLTYPE
WinStoreWindow_QueryInterface(
    _In_ WINSTORE_OBJECT_WITH_WINDOW *Iface,
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    return WinStore_QueryInterface(&WinStoreFromWindowIface(Iface)->PropertyStore, Iid, Object);
}

static
ULONG
STDMETHODCALLTYPE
WinStoreWindow_AddRef(
    _In_ WINSTORE_OBJECT_WITH_WINDOW *Iface)
{
    return WinStore_AddRef(&WinStoreFromWindowIface(Iface)->PropertyStore);
}

static
ULONG
STDMETHODCALLTYPE
WinStoreWindow_Release(
    _In_ WINSTORE_OBJECT_WITH_WINDOW *Iface)
{
    return WinStore_Release(&WinStoreFromWindowIface(Iface)->PropertyStore);
}

static
HRESULT
STDMETHODCALLTYPE
WinStoreWindow_SetWindow(
    _In_ WINSTORE_OBJECT_WITH_WINDOW *Iface,
    _In_opt_ HWND Window)
{
    PWINSTORE Store = WinStoreFromWindowIface(Iface);

    if (Store->Window)
        return E_UNEXPECTED;
    if (!Window)
        return E_INVALIDARG;

    Store->Window = Window;
    return S_OK;
}

static
HRESULT
STDMETHODCALLTYPE
WinStoreWindow_GetWindow(
    _In_ WINSTORE_OBJECT_WITH_WINDOW *Iface,
    _Out_ HWND *Window)
{
    *Window = WinStoreFromWindowIface(Iface)->Window;
    return S_OK;
}

static const WINSTORE_OBJECT_WITH_WINDOW_VTBL WinStoreWindowVtbl =
{
    WinStoreWindow_QueryInterface,
    WinStoreWindow_AddRef,
    WinStoreWindow_Release,
    WinStoreWindow_SetWindow,
    WinStoreWindow_GetWindow
};

/***********************************************************************
 *           SHGetPropertyStoreForWindow    (PROPSYS.4)
 */
HRESULT
WINAPI
SHGetPropertyStoreForWindow(
    _In_ HWND Window,
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    PWINSTORE Store;
    HRESULT Status;

    if (!Object)
        return E_INVALIDARG;
    *Object = NULL;

    Store = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Store));
    if (!Store)
        return E_OUTOFMEMORY;

    Store->PropertyStore.lpVtbl = &WinStoreVtbl;
    Store->ObjectWithWindow.lpVtbl = &WinStoreWindowVtbl;
    Store->RefCount = 1;
    Store->NotifyTaskband = TRUE;
    InitializeCriticalSection(&Store->Lock);

    Status = Store->ObjectWithWindow.lpVtbl->SetWindow(&Store->ObjectWithWindow, Window);
    if (SUCCEEDED(Status))
        Status = WinStore_QueryInterface(&Store->PropertyStore, Iid, Object);

    WinStore_Release(&Store->PropertyStore);
    return Status;
}
