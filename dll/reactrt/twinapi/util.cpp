/*
 * PROJECT:     ReactOS Shell Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Window services, caller window lookup and the shell broker
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "twinapi.hpp"

/* {958e2b85-b035-4590-9bc5-ef01779b45dc} */
const GUID TwInputPaneService = { 0x958e2b85, 0xb035, 0x4590, { 0x9b, 0xc5, 0xef, 0x01, 0x77, 0x9b, 0x45, 0xdc } };

/* {7665c60a-c9a7-4306-ae31-bf520214fa71} */
const GUID TwSettingsService = { 0x7665c60a, 0xc9a7, 0x4306, { 0xae, 0x31, 0xbf, 0x52, 0x02, 0x14, 0xfa, 0x71 } };

/* {d5120aa3-46ba-44c5-822d-ca8092c1fc72} */
const CLSID TwFrameworkInputPaneClass = { 0xd5120aa3, 0x46ba, 0x44c5, { 0x82, 0x2d, 0xca, 0x80, 0x92, 0xc1, 0xfc, 0x72 } };

/* {958a6fb5-dcb2-4faf-aafd-7fb054ad1a3b} */
const CLSID TwDesignModeSettingsClass = { 0x958a6fb5, 0xdcb2, 0x4faf, { 0xaa, 0xfd, 0x7f, 0xb0, 0x54, 0xad, 0x1a, 0x3b } };

namespace
{
    /* {228826af-02e1-4226-a9e0-99a855e455a6} */
    const CLSID ShellBrokerClass = { 0x228826af, 0x02e1, 0x4226, { 0xa9, 0xe0, 0x99, 0xa8, 0x55, 0xe4, 0x55, 0xa6 } };

    using RegisterServiceFn = HRESULT(WINAPI *)(HWND, REFGUID, IUnknown *);
    using QueryServiceFn = HRESULT(WINAPI *)(HWND, REFGUID, REFIID, void **);
    using UnregisterServiceFn = HRESULT(WINAPI *)(HWND, REFGUID);

    using DesignModeFn = HRESULT(WINAPI *)(ULONG *);

    /* combase exports the design mode queries by ordinal only */
    constexpr USHORT DesignModeOrdinal = 90;
    constexpr USHORT DesignModeV2Ordinal = 157;

    HRESULT
    MissingEntry() noexcept
    {
        return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
    }

    /* An export that has no name; a named export at that ordinal is some other function */
    FARPROC
    NonameExport(
        _In_ HMODULE Module,
        _In_ USHORT Ordinal) noexcept
    {
        ULONG Size;
        const auto Exports = static_cast<PIMAGE_EXPORT_DIRECTORY>(
            RtlImageDirectoryEntryToData(Module, TRUE, IMAGE_DIRECTORY_ENTRY_EXPORT, &Size));

        if (!Exports || Ordinal < Exports->Base)
            return nullptr;

        const ULONG Index = Ordinal - Exports->Base;
        const auto NameIndexes = reinterpret_cast<const USHORT *>(reinterpret_cast<const BYTE *>(Module) + Exports->AddressOfNameOrdinals);
        for (ULONG Name = 0; Name < Exports->NumberOfNames; Name++)
        {
            if (NameIndexes[Name] == Index)
                return nullptr;
        }
        return GetProcAddress(Module, MAKEINTRESOURCEA(Ordinal));
    }

    DesignModeFn
    DesignModeEntry(
        _In_ USHORT Ordinal) noexcept
    {
        static std::atomic<FARPROC> Entries[2];
        static std::atomic<bool> Resolved[2];
        const UINT Slot = (Ordinal == DesignModeOrdinal) ? 0 : 1;

        if (!Resolved[Slot].load())
        {
            HMODULE Combase = GetModuleHandleW(L"combase.dll");
            Entries[Slot].store(Combase ? NonameExport(Combase, Ordinal) : nullptr);
            Resolved[Slot].store(true);
        }
        return reinterpret_cast<DesignModeFn>(Entries[Slot].load());
    }

    /* Either query leaves its flag zero when combase does not have it */
    VOID
    QueryDesignMode(
        _In_ USHORT Ordinal,
        _Out_ ULONG *Value,
        _Out_ HRESULT *Status) noexcept
    {
        const DesignModeFn Query = DesignModeEntry(Ordinal);

        *Value = 0;
        *Status = Query ? Query(Value) : MissingEntry();
    }
}

HRESULT
TwVerifyDesignMode() noexcept
{
    ULONG Enabled;
    ULONG Version;
    HRESULT Status;

    QueryDesignMode(DesignModeOrdinal, &Enabled, &Status);
    if (FAILED(Status) || !Enabled)
        return E_ACCESSDENIED;

    QueryDesignMode(DesignModeV2Ordinal, &Version, &Status);
    if (FAILED(Status) || Version)
        return E_ACCESSDENIED;
    return S_OK;
}

/* twinapi.appcore.dll is loaded on first use and stays loaded, like a delay import */
FARPROC
TwAppCoreEntry(
    _In_ UINT Ordinal) noexcept
{
    static std::atomic<HMODULE> Module{ nullptr };
    static std::atomic<FARPROC> Entries[TwAppCoreOrdinals + 1];

    if (Ordinal == 0 || Ordinal > TwAppCoreOrdinals)
        return nullptr;

    FARPROC Entry = Entries[Ordinal].load();
    if (Entry)
        return Entry;

    HMODULE Loaded = Module.load();
    if (!Loaded)
    {
        Loaded = LoadLibraryW(L"twinapi.appcore.dll");
        if (!Loaded)
            return nullptr;
        HMODULE Expected = nullptr;
        if (!Module.compare_exchange_strong(Expected, Loaded))
        {
            FreeLibrary(Loaded);
            Loaded = Expected;
        }
    }
    Entry = GetProcAddress(Loaded, MAKEINTRESOURCEA(Ordinal));
    Entries[Ordinal].store(Entry);
    return Entry;
}

HRESULT
TwRegisterWindowService(
    _In_ HWND Window,
    _In_ REFGUID Service,
    _In_ IUnknown *Object) noexcept
{
    const auto Register = reinterpret_cast<RegisterServiceFn>(TwAppCoreEntry(6));
    return Register ? Register(Window, Service, Object) : MissingEntry();
}

HRESULT
TwQueryWindowService(
    _In_ HWND Window,
    _In_ REFGUID Service,
    _In_ REFIID Iid,
    _Outptr_ void **Object) noexcept
{
    const auto Query = reinterpret_cast<QueryServiceFn>(TwAppCoreEntry(7));

    if (!Query)
    {
        *Object = nullptr;
        return MissingEntry();
    }
    return Query(Window, Service, Iid, Object);
}

HRESULT
TwUnregisterWindowService(
    _In_ HWND Window,
    _In_ REFGUID Service) noexcept
{
    const auto Unregister = reinterpret_cast<UnregisterServiceFn>(TwAppCoreEntry(9));
    return Unregister ? Unregister(Window, Service) : MissingEntry();
}

/* A designer thread has no CoreWindow; its proxy window comes from the design mode settings class */
HRESULT
TwCurrentCoreWindow(
    _Out_ HWND *Window) noexcept
{
    rt::ComPtr<wuc::ICoreWindowStatic> Statics;
    rt::ComPtr<wuc::ICoreWindow> Current;
    rt::ComPtr<ICoreWindowInterop> Interop;
    ULONG Enabled;
    ULONG Version = 1;
    HRESULT Status;

    *Window = nullptr;
    QueryDesignMode(DesignModeOrdinal, &Enabled, &Status);
    if (Enabled)
        QueryDesignMode(DesignModeV2Ordinal, &Version, &Status);
    if (Enabled && !Version)
    {
        rt::ComPtr<IDesignModeSettingsInternal> Settings;

        Status = CoCreateInstance(TwDesignModeSettingsClass, nullptr, CLSCTX_INPROC_SERVER | CLSCTX_INPROC_HANDLER,
                                  __uuidof(IDesignModeSettingsInternal), Settings.PutVoid());
        if (SUCCEEDED(Status))
            Status = Settings->GetProxyWindow(Window);
        return Status;
    }

    Status = RoGetActivationFactory(rt::StringReference(L"Windows.UI.Core.CoreWindow").Get(), __uuidof(wuc::ICoreWindowStatic),
                                    Statics.PutVoid());
    if (FAILED(Status))
        return Status;

    Statics->GetForCurrentThread(Current.Put());
    if (!Current)
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);

    Status = Current.As(Interop);
    if (SUCCEEDED(Status))
        Status = Interop->get_WindowHandle(Window);
    return Status;
}

HRESULT
TwWindowFromUIContext(
    _In_ IUnknown *Context,
    _Out_ HWND *Window) noexcept
{
    rt::ComPtr<IUIContextLink> Link;
    rt::ComPtr<IInspectable> Root;
    rt::ComPtr<IUIContextWindowLink> WindowLink;
    rt::ComPtr<IInspectable> Target;

    *Window = nullptr;
    HRESULT Status = Context->QueryInterface(__uuidof(IUIContextLink), Link.PutVoid());
    if (FAILED(Status))
        return Status;

    Status = Link->GetNext(Root.Put());
    if (FAILED(Status))
        return Status;
    if (!Root)
        return E_INVALIDARG;

    Status = Root.As(WindowLink);
    if (FAILED(Status))
        return Status;

    Status = WindowLink->GetNext(Target.Put());
    if (FAILED(Status))
        return Status;
    if (!Target)
        return E_INVALIDARG;

    return reinterpret_cast<IUIContextWindow *>(Target.Get())->GetWindow(Window);
}

HRESULT
TwShellBroker(
    _Outptr_ IShellBroker **Broker) noexcept
{
    *Broker = nullptr;
    return CoCreateInstance(ShellBrokerClass, nullptr, CLSCTX_LOCAL_SERVER | CLSCTX_NO_CODE_DOWNLOAD, __uuidof(IShellBroker),
                            reinterpret_cast<void **>(Broker));
}

extern "C" IMAGE_DOS_HEADER __ImageBase;

HRESULT
TwOriginateError(
    _In_ HRESULT Status,
    _In_ UINT MessageId) noexcept
{
    WCHAR Message[256];

    if (LoadStringW(reinterpret_cast<HINSTANCE>(&__ImageBase), MessageId, Message, ARRAYSIZE(Message)) > 0)
        RoOriginateErrorW(Status, 0, Message);
    else
        RoOriginateError(Status, nullptr);
    return Status;
}
