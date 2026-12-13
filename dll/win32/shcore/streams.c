/*
 * PROJECT:     ReactOS Shell Core
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows Runtime stream entry points, carried out by windows.storage.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <stdarg.h>

#define COBJMACROS

#include "windef.h"
#include "winbase.h"
#include "objbase.h"
#include "hstring.h"
#include "shcore.h"

typedef HRESULT (WINAPI *PFN_CREATE_RAS_OVER_STREAM)(IStream *, BSOS_OPTIONS, REFIID, void **);
typedef HRESULT (WINAPI *PFN_CREATE_STREAM_OVER_RAS)(IUnknown *, REFIID, void **);
typedef HRESULT (WINAPI *PFN_GET_ACTIVATION_FACTORY)(HSTRING, void **);

static HMODULE StorageModule;

/* Loads windows.storage.dll once and keeps it for the life of the process */
static
FARPROC
StorageProc(
    _In_z_ LPCSTR Name)
{
    HMODULE Module = InterlockedCompareExchangePointer((PVOID *)&StorageModule, NULL, NULL);

    if (!Module)
    {
        HMODULE Loaded = LoadLibraryW(L"windows.storage.dll");
        if (!Loaded)
            return NULL;
        Module = InterlockedCompareExchangePointer((PVOID *)&StorageModule, Loaded, NULL);
        if (Module)
            FreeLibrary(Loaded);
        else
            Module = Loaded;
    }
    return GetProcAddress(Module, Name);
}

HRESULT
WINAPI
CreateRandomAccessStreamOverStream(
    _In_ IStream *Stream,
    _In_ BSOS_OPTIONS Options,
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    PFN_CREATE_RAS_OVER_STREAM Create = (PFN_CREATE_RAS_OVER_STREAM)StorageProc("CreateRandomAccessStreamOverStream");

    if (!Object)
        return E_POINTER;
    *Object = NULL;
    if (!Create)
        return HRESULT_FROM_WIN32(GetLastError());
    return Create(Stream, Options, Iid, Object);
}

HRESULT
WINAPI
CreateStreamOverRandomAccessStream(
    _In_ IUnknown *RandomAccessStream,
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    PFN_CREATE_STREAM_OVER_RAS Create = (PFN_CREATE_STREAM_OVER_RAS)StorageProc("CreateStreamOverRandomAccessStream");

    if (!Object)
        return E_POINTER;
    *Object = NULL;
    if (!Create)
        return HRESULT_FROM_WIN32(GetLastError());
    return Create(RandomAccessStream, Iid, Object);
}

/* InMemoryRandomAccessStream and RandomAccessStream are registered to this DLL, as in Windows */
HRESULT
WINAPI
DllGetActivationFactory(
    _In_ HSTRING ClassId,
    _Outptr_ void **Factory)
{
    PFN_GET_ACTIVATION_FACTORY Get = (PFN_GET_ACTIVATION_FACTORY)StorageProc("DllGetActivationFactory");

    if (!Factory)
        return E_POINTER;
    *Factory = NULL;
    if (!Get)
        return CLASS_E_CLASSNOTAVAILABLE;
    return Get(ClassId, Factory);
}
