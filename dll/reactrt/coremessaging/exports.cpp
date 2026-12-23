/*
 * PROJECT:     ReactOS Core Messaging
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Module entry point and the CoreUI session exports
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "cmcore.hpp"

#include <intrin.h>
#include <winver.h>

namespace cm
{
    HINSTANCE ModuleInstance;
    volatile LONG SessionCreated;
    bool UserIntegrationDisabled;

    void LoopProcessAttach();
    void LoopProcessDetach(_In_ bool Terminating);
    void EndpointProcessAttach();
    void FacesProcessAttach();

    namespace
    {
        Lock *LayoutGuard;
        std::map<HMODULE, Gen> *Layouts;

        /* Last build that shipped the 32-bit handle layout */
        constexpr USHORT LastLayoutV1Build = 14393;

        /* Exports only the 32-bit handle builds had */
        const char *const LayoutV1Exports[] = {
            "CoreUICreateClientWindowIDManager",
            "CoreUICreateSystemWindowIDManager",
            "CoreUICreateWindowValidator",
            "CoreUIFailFastOOM",
            "InitializeServices",
            "UninitializeServices"
        };

        bool
        NamesLayoutV1Export(
            _In_ const BYTE *Base,
            _In_ ULONG NameTable)
        {
            for (const ULONG_PTR *Thunk = reinterpret_cast<const ULONG_PTR *>(Base + NameTable); *Thunk; Thunk += 1)
            {
                if (IMAGE_SNAP_BY_ORDINAL(*Thunk))
                    continue;
                const auto *ByName = reinterpret_cast<const IMAGE_IMPORT_BY_NAME *>(Base + (*Thunk & 0xFFFFFFFF));
                for (const char *Name : LayoutV1Exports)
                {
                    if (!strcmp(reinterpret_cast<const char *>(ByName->Name), Name))
                        return true;
                }
            }
            return false;
        }

        /* Modules without a version resource still show their age in what they import from us */
        bool
        ImportsLayoutV1(
            _In_ HMODULE Module)
        {
            const BYTE *Base = reinterpret_cast<const BYTE *>(Module);
            const auto *Dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(Base);
            const auto *Nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(Base + Dos->e_lfanew);
            const IMAGE_DATA_DIRECTORY &Static = Nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
            const IMAGE_DATA_DIRECTORY &Delayed = Nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT];

            if (Static.VirtualAddress)
            {
                for (const auto *Entry = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR *>(Base + Static.VirtualAddress); Entry->Name; Entry += 1)
                {
                    if (!_stricmp(reinterpret_cast<const char *>(Base + Entry->Name), "coremessaging.dll"))
                        return NamesLayoutV1Export(Base, Entry->OriginalFirstThunk ? Entry->OriginalFirstThunk : Entry->FirstThunk);
                }
            }
            if (Delayed.VirtualAddress)
            {
                for (const auto *Entry = reinterpret_cast<const IMAGE_DELAYLOAD_DESCRIPTOR *>(Base + Delayed.VirtualAddress); Entry->DllNameRVA; Entry += 1)
                {
                    if (!_stricmp(reinterpret_cast<const char *>(Base + Entry->DllNameRVA), "coremessaging.dll"))
                        return NamesLayoutV1Export(Base, Entry->ImportNameTableRVA);
                }
            }
            return false;
        }

        Gen
        ReadModuleLayout(
            _In_ HMODULE Module)
        {
            HRSRC Info = FindResourceW(Module, MAKEINTRESOURCEW(VS_VERSION_INFO), MAKEINTRESOURCEW(16));
            if (!Info)
                return ImportsLayoutV1(Module) ? Gen::V1 : Gen::V2;
            HGLOBAL Loaded = LoadResource(Module, Info);
            const BYTE *Bytes = Loaded ? static_cast<const BYTE *>(LockResource(Loaded)) : nullptr;
            const DWORD Size = SizeofResource(Module, Info);
            if (!Bytes)
                return Gen::V2;

            /* VS_FIXEDFILEINFO starts with its signature on a DWORD boundary */
            for (DWORD Offset = 0; Offset + sizeof(VS_FIXEDFILEINFO) <= Size; Offset += sizeof(DWORD))
            {
                const VS_FIXEDFILEINFO *Fixed = reinterpret_cast<const VS_FIXEDFILEINFO *>(Bytes + Offset);
                if (Fixed->dwSignature != VS_FFI_SIGNATURE)
                    continue;
                if (HIWORD(Fixed->dwFileVersionMS) == 10 && LOWORD(Fixed->dwFileVersionMS) == 0 &&
                    HIWORD(Fixed->dwFileVersionLS) <= LastLayoutV1Build)
                {
                    return Gen::V1;
                }
                return Gen::V2;
            }
            return Gen::V2;
        }
    }

    Gen
    CallerGeneration(
        _In_ void *ReturnAddress)
    {
        HMODULE Module;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                static_cast<LPCWSTR>(ReturnAddress),
                                &Module))
        {
            return Gen::V2;
        }

        Hold Guard(*LayoutGuard);
        auto Found = Layouts->find(Module);
        if (Found != Layouts->end())
            return Found->second;
        const Gen Layout = ReadModuleLayout(Module);
        Layouts->emplace(Module, Layout);
        return Layout;
    }

    static HRESULT
    CreateSession(
        _In_ ULONG Flags,
        _In_ Gen Layout,
        _Outptr_ IUnknown **Out)
    {
        /* A thread-local dispatcher can run without a registrar connection. */
        HRESULT Status = ConnectSessionRegistrar();
        if (FAILED(Status))
            return Status;

        Context *Owner;
        Status = Context::Acquire(Flags, &Owner);
        if (FAILED(Status))
            return Status;

        {
            Hold Guard(Owner->Guard());
            Status = CreateSessionFace(Owner, Layout, Out);
        }
        Owner->Release();
        if (SUCCEEDED(Status))
            InterlockedExchange(&SessionCreated, 1);
        return Status;
    }
}

using namespace cm;

void DqProcessAttach(_In_ HINSTANCE Instance);

extern "C"
BOOL
WINAPI
DllMain(
    _In_ HINSTANCE Instance,
    _In_ DWORD Reason,
    _In_opt_ LPVOID Reserved)
{
    switch (Reason)
    {
        case DLL_PROCESS_ATTACH:
            ModuleInstance = Instance;
            LayoutGuard = new Lock();
            Layouts = new std::map<HMODULE, Gen>();
            LoopProcessAttach();
            EndpointProcessAttach();
            FacesProcessAttach();
            DqProcessAttach(Instance);
            break;

        case DLL_THREAD_DETACH:
            Context::ThreadDetach();
            break;

        case DLL_PROCESS_DETACH:
            LoopProcessDetach(Reserved != nullptr);
            break;
    }
    return TRUE;
}

extern "C"
HRESULT
WINAPI
CoreUICreateEx(
    _In_ ULONG Flags,
    _Outptr_ IUnknown **Session)
{
    if (!Session)
        return E_POINTER;
    *Session = nullptr;
    if ((Flags & ~0x7u) || (Flags & 0x6) == 0x6)
        return E_INVALIDARG;
    return CreateSession(Flags, Gen::V2, Session);
}

extern "C"
HRESULT
WINAPI
CoreUICreate(
    _Outptr_ IUnknown **Session)
{
    if (!Session)
        return E_POINTER;
    *Session = nullptr;
    return CreateSession(0, CallerGeneration(_ReturnAddress()), Session);
}

extern "C"
HRESULT
WINAPI
CoreUIOpenExisting(
    _Outptr_result_maybenull_ IUnknown **Session)
{
    if (!Session)
        return E_POINTER;
    *Session = nullptr;
    if (!Context::Current())
        return S_OK;
    return CreateSession(0, CallerGeneration(_ReturnAddress()), Session);
}

extern "C"
HRESULT
WINAPI
CoreUIConfigureTestHost(VOID)
{
    return S_OK;
}

extern "C"
HRESULT
WINAPI
CoreUIConfigureUserIntegration(
    _In_ BOOLEAN Enable)
{
    if (!Enable && SessionCreated)
        FailFast(E_CM_INVALIDOP_V2);
    UserIntegrationDisabled = !Enable;
    return S_OK;
}

extern "C"
VOID
WINAPI
CoreUIFailFastOOM(VOID)
{
    FailFast(E_OUTOFMEMORY);
}

extern "C"
HRESULT
WINAPI
DllGetClassObject(
    _In_ REFCLSID Class,
    _In_ REFIID Iid,
    _Outptr_ LPVOID *Object)
{
    UNREFERENCED_PARAMETER(Class);
    UNREFERENCED_PARAMETER(Iid);
    if (Object)
        *Object = nullptr;
    return CLASS_E_CLASSNOTAVAILABLE;
}
