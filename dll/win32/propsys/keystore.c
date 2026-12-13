/*
 * PROJECT:     ReactOS Property System
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Ordered list of property keys
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"

/* Initial room; the host grows its list in steps of this size */
#define KEYSTORE_MIN_GROW   64

typedef struct _KEYSTORE KEYSTORE, *PKEYSTORE;

/* IInitializeWithPropertyKeys, which extends IPropertyKeyStore */
typedef struct _KEYSTORE_VTBL
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(PKEYSTORE This, REFIID Iid, void **Object);
    ULONG (STDMETHODCALLTYPE *AddRef)(PKEYSTORE This);
    ULONG (STDMETHODCALLTYPE *Release)(PKEYSTORE This);
    HRESULT (STDMETHODCALLTYPE *GetKeyCount)(PKEYSTORE This, INT *Count);
    HRESULT (STDMETHODCALLTYPE *GetKeyAt)(PKEYSTORE This, INT Index, PROPERTYKEY *Key);
    HRESULT (STDMETHODCALLTYPE *AppendKey)(PKEYSTORE This, REFPROPERTYKEY Key);
    HRESULT (STDMETHODCALLTYPE *DeleteKey)(PKEYSTORE This, INT Index);
    HRESULT (STDMETHODCALLTYPE *IsKeyInStore)(PKEYSTORE This, REFPROPERTYKEY Key);
    HRESULT (STDMETHODCALLTYPE *RemoveKey)(PKEYSTORE This, REFPROPERTYKEY Key);
    HRESULT (STDMETHODCALLTYPE *InitializeWithPropertyKeys)(PKEYSTORE This, const PROPERTYKEY *Keys, INT Count);
} KEYSTORE_VTBL;

struct _KEYSTORE
{
    const KEYSTORE_VTBL *lpVtbl;
    LONG RefCount;
    IUnknown *Marshaler;
    PROPERTYKEY *Keys;
    INT Count;
    INT Capacity;
    BOOL Ready;
    CRITICAL_SECTION Lock;
};

static const IID KeyStoreIidInitialize =
    { 0x3bd82d8d, 0xfb97, 0x462a, { 0xb9, 0x42, 0x4b, 0xdf, 0xe8, 0x81, 0x1a, 0x0c } };

static const IID KeyStoreIidStore =
    { 0x75bd59aa, 0xf23b, 0x4963, { 0xab, 0xa4, 0x0b, 0x35, 0x57, 0x52, 0xa9, 0x1b } };

/* Index of the key, or -1. Called with the lock held */
static
INT
KeyStoreFind(
    _In_ PKEYSTORE Store,
    _In_ REFPROPERTYKEY Key)
{
    INT Index;

    for (Index = 0; Index < Store->Count; Index++)
    {
        if (Store->Keys[Index].pid == Key->pid && IsEqualGUID(&Store->Keys[Index].fmtid, &Key->fmtid))
            return Index;
    }
    return -1;
}

/* Called with the lock held */
static
BOOL
KeyStoreAppend(
    _Inout_ PKEYSTORE Store,
    _In_ REFPROPERTYKEY Key)
{
    if (!Store->Ready)
        return FALSE;

    if (Store->Count == Store->Capacity)
    {
        INT Capacity = Store->Capacity + KEYSTORE_MIN_GROW;
        PROPERTYKEY *Grown;

        if (Store->Keys)
            Grown = HeapReAlloc(GetProcessHeap(), 0, Store->Keys, Capacity * sizeof(*Grown));
        else
            Grown = HeapAlloc(GetProcessHeap(), 0, Capacity * sizeof(*Grown));
        if (!Grown)
            return FALSE;
        Store->Keys = Grown;
        Store->Capacity = Capacity;
    }

    Store->Keys[Store->Count++] = *Key;
    return TRUE;
}

/* Called with the lock held */
static
VOID
KeyStoreDeleteAt(
    _Inout_ PKEYSTORE Store,
    _In_ INT Index)
{
    MoveMemory(&Store->Keys[Index], &Store->Keys[Index + 1], (Store->Count - Index - 1) * sizeof(*Store->Keys));
    Store->Count--;
}

static
HRESULT
STDMETHODCALLTYPE
KeyStore_QueryInterface(
    _In_ PKEYSTORE Store,
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    HRESULT Status;

    *Object = NULL;

    if (IsEqualIID(Iid, &IID_IUnknown) || IsEqualIID(Iid, &KeyStoreIidInitialize) || IsEqualIID(Iid, &KeyStoreIidStore))
    {
        *Object = Store;
        Store->lpVtbl->AddRef(Store);
        return S_OK;
    }

    if (!IsEqualIID(Iid, &IID_IMarshal))
        return E_NOINTERFACE;

    if (!Store->Marshaler)
    {
        Status = CoCreateFreeThreadedMarshaler((IUnknown *)Store, &Store->Marshaler);
        if (FAILED(Status))
            return Status;
    }
    return IUnknown_QueryInterface(Store->Marshaler, Iid, Object);
}

static
ULONG
STDMETHODCALLTYPE
KeyStore_AddRef(
    _In_ PKEYSTORE Store)
{
    return InterlockedIncrement(&Store->RefCount);
}

static
ULONG
STDMETHODCALLTYPE
KeyStore_Release(
    _In_ PKEYSTORE Store)
{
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
KeyStore_GetKeyCount(
    _In_ PKEYSTORE Store,
    _Out_ INT *Count)
{
    EnterCriticalSection(&Store->Lock);
    *Count = Store->Count;
    LeaveCriticalSection(&Store->Lock);
    return S_OK;
}

static
HRESULT
STDMETHODCALLTYPE
KeyStore_GetKeyAt(
    _In_ PKEYSTORE Store,
    _In_ INT Index,
    _Out_ PROPERTYKEY *Key)
{
    HRESULT Status = E_FAIL;

    EnterCriticalSection(&Store->Lock);
    if (Index >= 0 && Index < Store->Count)
    {
        *Key = Store->Keys[Index];
        Status = S_OK;
    }
    LeaveCriticalSection(&Store->Lock);
    return Status;
}

static
HRESULT
STDMETHODCALLTYPE
KeyStore_AppendKey(
    _In_ PKEYSTORE Store,
    _In_ REFPROPERTYKEY Key)
{
    BOOL Added;

    EnterCriticalSection(&Store->Lock);
    Added = KeyStoreAppend(Store, Key);
    LeaveCriticalSection(&Store->Lock);
    return Added ? S_OK : E_OUTOFMEMORY;
}

static
HRESULT
STDMETHODCALLTYPE
KeyStore_DeleteKey(
    _In_ PKEYSTORE Store,
    _In_ INT Index)
{
    HRESULT Status = E_INVALIDARG;

    EnterCriticalSection(&Store->Lock);
    if (Index >= 0 && Index < Store->Count)
    {
        KeyStoreDeleteAt(Store, Index);
        Status = S_OK;
    }
    LeaveCriticalSection(&Store->Lock);
    return Status;
}

/* S_OK when present, S_FALSE when not */
static
HRESULT
STDMETHODCALLTYPE
KeyStore_IsKeyInStore(
    _In_ PKEYSTORE Store,
    _In_ REFPROPERTYKEY Key)
{
    INT Index;

    EnterCriticalSection(&Store->Lock);
    Index = KeyStoreFind(Store, Key);
    LeaveCriticalSection(&Store->Lock);
    return (Index < 0) ? S_FALSE : S_OK;
}

/* Removing a key that is not there succeeds */
static
HRESULT
STDMETHODCALLTYPE
KeyStore_RemoveKey(
    _In_ PKEYSTORE Store,
    _In_ REFPROPERTYKEY Key)
{
    INT Index;

    EnterCriticalSection(&Store->Lock);
    Index = KeyStoreFind(Store, Key);
    if (Index >= 0)
        KeyStoreDeleteAt(Store, Index);
    LeaveCriticalSection(&Store->Lock);
    return S_OK;
}

static
HRESULT
STDMETHODCALLTYPE
KeyStore_InitializeWithPropertyKeys(
    _In_ PKEYSTORE Store,
    _In_reads_opt_(Count) const PROPERTYKEY *Keys,
    _In_ INT Count)
{
    HRESULT Status = S_OK;
    INT Room = (Count <= 16) ? KEYSTORE_MIN_GROW : Count;
    INT Index;

    EnterCriticalSection(&Store->Lock);

    HeapFree(GetProcessHeap(), 0, Store->Keys);
    Store->Count = 0;
    Store->Capacity = 0;
    Store->Keys = HeapAlloc(GetProcessHeap(), 0, Room * sizeof(*Store->Keys));
    Store->Ready = (Store->Keys != NULL);
    if (!Store->Ready)
    {
        Status = E_OUTOFMEMORY;
    }
    else
    {
        Store->Capacity = Room;
        for (Index = 0; Index < Count; Index++)
        {
            if (!KeyStoreAppend(Store, &Keys[Index]))
            {
                Status = E_OUTOFMEMORY;
                break;
            }
        }
    }

    LeaveCriticalSection(&Store->Lock);
    return Status;
}

static const KEYSTORE_VTBL KeyStoreVtbl =
{
    KeyStore_QueryInterface,
    KeyStore_AddRef,
    KeyStore_Release,
    KeyStore_GetKeyCount,
    KeyStore_GetKeyAt,
    KeyStore_AppendKey,
    KeyStore_DeleteKey,
    KeyStore_IsKeyInStore,
    KeyStore_RemoveKey,
    KeyStore_InitializeWithPropertyKeys
};

/***********************************************************************
 *           PSCreatePropertyKeyStore    (PROPSYS.408)
 */
HRESULT
WINAPI
PSCreatePropertyKeyStore(
    _In_reads_opt_(Count) const PROPERTYKEY *Keys,
    _In_ INT Count,
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    PKEYSTORE Store;
    HRESULT Status;

    *Object = NULL;

    Store = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Store));
    if (!Store)
        return E_OUTOFMEMORY;

    Store->lpVtbl = &KeyStoreVtbl;
    Store->RefCount = 1;
    InitializeCriticalSection(&Store->Lock);

    Status = KeyStore_InitializeWithPropertyKeys(Store, Keys, Count);
    if (SUCCEEDED(Status))
        Status = KeyStore_QueryInterface(Store, Iid, Object);

    KeyStore_Release(Store);
    return Status;
}
