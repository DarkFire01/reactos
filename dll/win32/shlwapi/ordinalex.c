/*
 * PROJECT:     ReactOS Shell Lightweight Utility Library
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shell key, view state and connection point ordinals used by the Windows 11 shell
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"
#include <shlobj_undoc.h>
#include <shlguid_undoc.h>
#include <strsafe.h>
#include <stdlib.h>

EXTERN_C VOID FreeViewStatePropertyBagCache(VOID);

/* Predefined handle for HKCU\Software\Classes\Local Settings */
#define SHELLKEY_LOCAL_SETTINGS ((HKEY)(ULONG_PTR)((LONG)0x80000007))

/* Legacy alias callers pass for the per machine, non roaming shell key */
#define SHELLKEY_LEGACY_NOROAM  0x21
#define SHELLKEY_NOROAM         0x1FFFF

#define BAGMRU_DEFAULT_SIZE     5000

typedef VOID (*PSHELLKEY_OPEN_ROUTINE)(_In_ HKEY Key);

typedef struct _SHELLKEY_ENTRY
{
    DWORD Flags;
    HKEY Root;
    PCWSTR Path;
    PSHELLKEY_OPEN_ROUTINE OnOpen;
    HKEY Cached;
} SHELLKEY_ENTRY, *PSHELLKEY_ENTRY;

static
VOID
ShellKeyValidateMuiCache(
    _In_ HKEY Key);

static SHELLKEY_ENTRY ShellKeyTable[] =
{
    { 0x00001, HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer", NULL, NULL },
    { 0x00002, HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer", NULL, NULL },
    { 0x00011, HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\Shell", NULL, NULL },
    { 0x00012, HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Windows\\Shell", NULL, NULL },
    { 0x06001, HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts", NULL, NULL },
    { SHELLKEY_NOROAM, SHELLKEY_LOCAL_SETTINGS, L"Software\\Microsoft\\Windows\\Shell", NULL, NULL },
    { 0x05021, SHELLKEY_LOCAL_SETTINGS, L"Software\\Microsoft\\Windows\\Shell\\MuiCache", ShellKeyValidateMuiCache, NULL },
};

/* 0 means not probed yet, 1 usable, 2 not supported by the registry */
static LONG ShellKeyLocalSettingsState;

/* Drops the cached MUI strings when the user UI language changed */
static
VOID
ShellKeyValidateMuiCache(
    _In_ HKEY Key)
{
    HKEY Self = NULL;
    LANGID Stored = 0;
    LANGID Current;
    DWORD Size = sizeof(Stored);

    if (RegOpenKeyExW(Key, NULL, 0, KEY_READ | KEY_SET_VALUE | KEY_CREATE_SUB_KEY, &Self) != ERROR_SUCCESS)
        return;

    Current = GetUserDefaultUILanguage();
    SHGetValueW(Self, NULL, L"LangID", NULL, &Stored, &Size);
    if (Stored != Current)
    {
        SHDeleteKeyW(Self, NULL);
        SHSetValueW(Self, NULL, L"LangID", REG_BINARY, &Current, sizeof(Current));
    }
    RegCloseKey(Self);
}

static
BOOL
ShellKeyCanUseLocalSettings(VOID)
{
    HKEY Probe = NULL;
    LONG Status;

    switch (ShellKeyLocalSettingsState)
    {
        case 1:
            return TRUE;
        case 2:
            return FALSE;
    }

    Status = RegOpenKeyExW(SHELLKEY_LOCAL_SETTINGS, NULL, 0, KEY_READ, &Probe);
    if (Status == ERROR_SUCCESS)
    {
        ShellKeyLocalSettingsState = 1;
        RegCloseKey(Probe);
        return TRUE;
    }

    /* Only a registry without the predefined key falls back to HKCU */
    if (Status == ERROR_INVALID_HANDLE)
    {
        ShellKeyLocalSettingsState = 2;
        return FALSE;
    }
    return TRUE;
}

/* Returns the hive of the impersonated user, or HKEY_CURRENT_USER otherwise */
static
HKEY
ShellKeyUserRoot(
    _In_ REGSAM Access)
{
    HKEY Root = HKEY_CURRENT_USER;
    HANDLE Token = NULL;

    if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY | TOKEN_IMPERSONATE, TRUE, &Token))
    {
        RegOpenCurrentUser(Access, &Root);
        CloseHandle(Token);
    }
    return Root;
}

static
HKEY
ShellKeyOpenChild(
    _In_ HKEY Parent,
    _In_opt_ PCWSTR Name,
    _In_ BOOL Create,
    _In_ REGSAM Access)
{
    HKEY Child = NULL;
    DWORD Disposition = 0;
    LONG Status;

    if (Create && Name)
        Status = RegCreateKeyExW(Parent, Name, 0, NULL, 0, Access, NULL, &Child, &Disposition);
    else
        Status = RegOpenKeyExW(Parent, Name, 0, Access, &Child);

    if (!Child)
        SetLastError(Status);
    return Child;
}

/**
 * @brief Opens a well known shell registry key, optionally below a subkey.
 */
HKEY
WINAPI
SHGetShellKeyEx(
    _In_ DWORD Flags,
    _In_opt_ PCWSTR SubKey,
    _In_ BOOL Create,
    _In_ REGSAM Access)
{
    PSHELLKEY_ENTRY Entry = NULL;
    HKEY Root;
    HKEY Base;
    HKEY Owned = NULL;
    HKEY Result = NULL;
    BOOL CloseRoot = FALSE;
    ULONG Index;

    if (Flags == SHELLKEY_LEGACY_NOROAM)
        Flags = SHELLKEY_NOROAM;

    for (Index = 0; Index < ARRAYSIZE(ShellKeyTable); Index++)
    {
        if (ShellKeyTable[Index].Flags == Flags)
        {
            Entry = &ShellKeyTable[Index];
            break;
        }
    }
    if (!Entry)
        return NULL;

    Root = Entry->Root;
    if (Root == SHELLKEY_LOCAL_SETTINGS && !ShellKeyCanUseLocalSettings())
        Root = HKEY_CURRENT_USER;

    if (Root == HKEY_CURRENT_USER)
    {
        Root = ShellKeyUserRoot(Create ? (KEY_READ | KEY_CREATE_SUB_KEY) : KEY_READ);
        CloseRoot = (Root != HKEY_CURRENT_USER);
    }

    if (!Root)
    {
        SetLastError(ERROR_ACCESS_DENIED);
        return NULL;
    }

    /* The per entry key is cached unless it belongs to an impersonated hive */
    Base = Entry->Cached;
    if (!Base || CloseRoot)
    {
        Base = ShellKeyOpenChild(Root, Entry->Path, Create, Access);
        if (Base)
        {
            if (Entry->OnOpen)
                Entry->OnOpen(Base);

            Owned = Base;
            if (!CloseRoot &&
                !InterlockedCompareExchangePointer((PVOID *)&Entry->Cached, Base, NULL))
            {
                Owned = NULL;
            }
        }
    }

    if (Base)
    {
        Result = ShellKeyOpenChild(Base, SubKey, Create, Access);
        if (Owned)
            RegCloseKey(Owned);
    }

    if (CloseRoot)
        RegCloseKey(Root);
    return Result;
}

/**
 * @brief Fits a rectangle into a target size while keeping its aspect ratio.
 */
LONG
WINAPI
CalculateAspectRatio(
    _In_ const SIZE *Target,
    _In_ BOOL Center,
    _Inout_ RECT *Rect)
{
    LONG Width = abs(Rect->right - Rect->left);
    LONG Height = abs(Rect->bottom - Rect->top);
    LONG ScaleX;
    LONG ScaleY;
    LONG Fitted;
    LONG Offset = 0;

    SetRect(Rect, 0, 0, Width, Height);

    ScaleX = MulDiv(Width, 1000, Target->cx);
    ScaleY = MulDiv(Height, 1000, Target->cy);

    if (ScaleY < ScaleX)
    {
        /* Width is the limiting edge */
        Fitted = MulDiv(Height, 1000, ScaleX);
        if (Fitted == 0)
            Fitted = 1;
        if (Center)
            Offset = (Target->cy - Fitted) / 2;

        Rect->right = Target->cx;
        Rect->top = Offset;
        Rect->bottom = Offset + Fitted;
        return Rect->bottom;
    }

    Fitted = MulDiv(Width, 1000, ScaleY);
    if (Fitted == 0)
        Fitted = 1;
    if (Center)
        Offset = (Target->cx - Fitted) / 2;

    Rect->bottom = Target->cy;
    Rect->left = Offset;
    Rect->right = Offset + Fitted;
    return Rect->right;
}

static const IID IID_GlobalAcceleratorSink =
    { 0x6915c085, 0x510b, 0x44cd, { 0x94, 0xaf, 0x28, 0xdf, 0xa5, 0x6c, 0xf9, 0x2b } };

typedef struct _GLOBAL_ACCEL_SINK GLOBAL_ACCEL_SINK;

typedef struct _GLOBAL_ACCEL_SINK_VTBL
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(GLOBAL_ACCEL_SINK *This, REFIID Iid, void **Object);
    ULONG (STDMETHODCALLTYPE *AddRef)(GLOBAL_ACCEL_SINK *This);
    ULONG (STDMETHODCALLTYPE *Release)(GLOBAL_ACCEL_SINK *This);
    PVOID Reserved[3];
    HRESULT (STDMETHODCALLTYPE *TranslateAcceleratorGlobal)(GLOBAL_ACCEL_SINK *This, MSG *Msg);
} GLOBAL_ACCEL_SINK_VTBL;

struct _GLOBAL_ACCEL_SINK
{
    const GLOBAL_ACCEL_SINK_VTBL *lpVtbl;
};

/**
 * @brief Offers a message to an object that handles global accelerators.
 */
HRESULT
WINAPI
IUnknown_TranslateAcceleratorGlobal(
    _In_opt_ IUnknown *Object,
    _In_ MSG *Msg)
{
    GLOBAL_ACCEL_SINK *Sink = NULL;
    HRESULT hr;

    if (!Object)
        return E_FAIL;

    hr = IUnknown_QueryInterface(Object, &IID_GlobalAcceleratorSink, (void **)&Sink);
    if (FAILED(hr))
        return hr;

    hr = Sink->lpVtbl->TranslateAcceleratorGlobal(Sink, Msg);
    Sink->lpVtbl->Release(Sink);
    return hr;
}

typedef struct _CP_INVOKE_REQUEST CP_INVOKE_REQUEST, *PCP_INVOKE_REQUEST;

typedef HRESULT (CALLBACK *PCP_INVOKE_FILTER)(_In_ IDispatch *Sink, _In_ PCP_INVOKE_REQUEST Request);

/* Request flags */
#define CP_INVOKE_USE_FILTER    0x1
#define CP_INVOKE_DEFAULTS      0x2

#include <pshpack1.h>
struct _CP_INVOKE_REQUEST
{
    DWORD Flags;
    DISPID DispId;
    const IID *Iid;
    LCID Lcid;
    WORD DispatchFlags;
    DISPPARAMS *Params;
    VARIANT *Result;
    EXCEPINFO *ExcepInfo;
    UINT *ArgErr;
    PCP_INVOKE_FILTER Filter;
};
#include <poppack.h>

static
HRESULT
CpInvokeSink(
    _In_ IDispatch *Sink,
    _In_ PCP_INVOKE_REQUEST Request)
{
    HRESULT hr;

    if (Request->Filter)
    {
        hr = Request->Filter(Sink, Request);
        if (hr != S_OK)
            return hr;
    }

    IDispatch_Invoke(Sink,
                     Request->DispId,
                     Request->Iid,
                     Request->Lcid,
                     Request->DispatchFlags,
                     Request->Params,
                     Request->Result,
                     Request->ExcepInfo,
                     Request->ArgErr);
    return S_OK;
}

/**
 * @brief Invokes every sink of a connection point using a caller built request.
 */
HRESULT
WINAPI
IUnknown_CPContainerInvokeIndirect(
    _In_opt_ IUnknown *Object,
    _In_ REFIID Iid,
    _Inout_ PCP_INVOKE_REQUEST Request)
{
    IConnectionPointContainer *Container = NULL;
    IConnectionPoint *Point = NULL;
    IEnumConnections *Connections = NULL;
    DISPPARAMS NoParams = { NULL, NULL, 0, 0 };
    CONNECTDATA Data;
    IID SinkIid = { 0 };
    const IID *Preferred;
    ULONG Fetched;
    HRESULT hr;

    if (!Object)
        return E_NOINTERFACE;

    hr = IUnknown_QueryInterface(Object, &IID_IConnectionPointContainer, (void **)&Container);
    if (SUCCEEDED(hr))
    {
        hr = IConnectionPointContainer_FindConnectionPoint(Container, Iid, &Point);
        IConnectionPointContainer_Release(Container);
    }
    if (FAILED(hr))
        return hr;

    if (!Request->Params)
        Request->Params = &NoParams;
    if (!(Request->Flags & CP_INVOKE_USE_FILTER))
        Request->Filter = NULL;
    if (Request->Flags & CP_INVOKE_DEFAULTS)
    {
        Request->Lcid = 0;
        Request->Iid = &GUID_NULL;
        Request->DispatchFlags = DISPATCH_METHOD;
        Request->Result = NULL;
        Request->ExcepInfo = NULL;
        Request->ArgErr = NULL;
    }

    Preferred = (IConnectionPoint_GetConnectionInterface(Point, &SinkIid) == S_OK) ? &SinkIid : NULL;

    hr = IConnectionPoint_EnumConnections(Point, &Connections);
    if (SUCCEEDED(hr))
    {
        Data.pUnk = NULL;
        Data.dwCookie = 0;
        while (IEnumConnections_Next(Connections, 1, &Data, &Fetched) == S_OK)
        {
            IDispatch *Sink = NULL;
            HRESULT SinkHr = S_OK;

            if (Preferred &&
                SUCCEEDED(IUnknown_QueryInterface(Data.pUnk, Preferred, (void **)&Sink)) &&
                Sink)
            {
                SinkHr = CpInvokeSink(Sink, Request);
                IDispatch_Release(Sink);
            }
            else
            {
                Sink = NULL;
                if (SUCCEEDED(IUnknown_QueryInterface(Data.pUnk, &IID_IDispatch, (void **)&Sink)) && Sink)
                {
                    SinkHr = CpInvokeSink(Sink, Request);
                    IDispatch_Release(Sink);
                }
            }

            IUnknown_Release(Data.pUnk);
            if (FAILED(SinkHr))
                break;
        }
        IEnumConnections_Release(Connections);
        hr = S_OK;
    }

    if (Request->Params == &NoParams)
        Request->Params = NULL;
    IConnectionPoint_Release(Point);
    return hr;
}

static
UINT
BagMruSize(
    _In_ HKEY Key)
{
    DWORD Size = 0;
    DWORD Length = sizeof(Size);

    if (SHGetValueW(Key, NULL, L"BagMRU Size", NULL, &Size, &Length) != ERROR_SUCCESS)
        return BAGMRU_DEFAULT_SIZE;
    return Size;
}

static
VOID
ClearFolderBag(
    _In_ HKEY Key,
    _In_ PCIDLIST_ABSOLUTE Pidl,
    _In_ PCWSTR BagName,
    _In_ BOOL PruneChildren)
{
    IMruPidlList *Mru = NULL;
    WCHAR Path[MAX_PATH];
    UINT Slot = 0;
    UINT Found = 0;

    if (FAILED(CoCreateInstance(&CLSID_MruPidlList, NULL, CLSCTX_INPROC_SERVER, &IID_IMruPidlList, (void **)&Mru)))
        return;

    if (SUCCEEDED(IMruPidlList_InitList(Mru, BagMruSize(Key), Key, L"BagMRU")))
    {
        if (PruneChildren)
            IMruPidlList_PruneKids(Mru, Pidl);

        /* Only a folder that already owns a slot has a bag to remove */
        if (IMruPidlList_QueryPidl(Mru, Pidl, 1, &Slot, &Found) == S_OK &&
            SUCCEEDED(StringCchPrintfW(Path, ARRAYSIZE(Path), L"Bags\\%u\\%s", Slot, BagName)))
        {
            SHDeleteKeyW(Key, Path);
        }
    }
    IMruPidlList_Release(Mru);
}

static
VOID
ClearBagEverywhere(
    _In_ HKEY Key,
    _In_ PCWSTR BagName)
{
    HKEY Bags = NULL;
    WCHAR Slot[16];
    WCHAR Path[MAX_PATH];
    DWORD Index;

    if (RegOpenKeyExW(Key, L"Bags", 0, KEY_READ | KEY_SET_VALUE | KEY_CREATE_SUB_KEY | DELETE, &Bags) != ERROR_SUCCESS)
        return;

    for (Index = 0; RegEnumKeyW(Bags, Index, Slot, ARRAYSIZE(Slot) - 1) == ERROR_SUCCESS; Index++)
    {
        if (SUCCEEDED(StringCchPrintfW(Path, ARRAYSIZE(Path), L"%s\\%s", Slot, BagName)))
            SHDeleteKeyW(Bags, Path);
    }
    RegCloseKey(Bags);
}

/**
 * @brief Deletes a named view state bag for one folder or for all folders.
 */
HRESULT
WINAPI
SHClearViewStatePropertyBag(
    _In_opt_ PCIDLIST_ABSOLUTE Pidl,
    _In_ PCWSTR BagName,
    _In_ DWORD Flags)
{
    static const DWORD Hives[] = { SHELLKEY_LEGACY_NOROAM, 0x11 };
    ULONG Index;

    for (Index = 0; Index < ARRAYSIZE(Hives); Index++)
    {
        HKEY Key = SHGetShellKeyEx(Hives[Index], NULL, TRUE, KEY_READ);

        if (!Key)
            continue;

        if (Pidl)
            ClearFolderBag(Key, Pidl, BagName, Flags != 0);
        else
            ClearBagEverywhere(Key, BagName);

        RegCloseKey(Key);
    }

    FreeViewStatePropertyBagCache();
    return S_OK;
}
