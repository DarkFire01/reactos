/*
 * PROJECT:     ReactOS Windows.ApplicationModel.DataTransfer
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Activation entry points and shared helpers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "datatransfer.hpp"

HINSTANCE DtInstance;

namespace
{
    const rt::ClassEntry DtClasses[] = {
        { L"Windows.ApplicationModel.DataTransfer.Clipboard", DtCreateClipboardFactory },
        { L"Windows.ApplicationModel.DataTransfer.DragDrop.Core.CoreDragDropManager", DtCreateDragDropFactory },
        { L"Windows.ApplicationModel.DataTransfer.DataPackage", DtCreatePackageFactory },
        { L"Windows.ApplicationModel.DataTransfer.HtmlFormatHelper", DtCreateHtmlHelperFactory },
        { L"Windows.ApplicationModel.DataTransfer.StandardDataFormats", DtCreateStandardFormatsFactory },
    };

    /* Marks a thread that already holds the OLE reference the clipboard needs */
    DWORD DtOleSlot = TLS_OUT_OF_INDEXES;

    struct DtWork
    {
        std::function<void()> Run;
    };

    VOID
    CALLBACK
    DtWorkCallback(
        _Inout_ PTP_CALLBACK_INSTANCE Instance,
        _In_ PVOID Context)
    {
        std::unique_ptr<DtWork> Work(static_cast<DtWork *>(Context));
        const HRESULT Init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);

        UNREFERENCED_PARAMETER(Instance);
        Work->Run();
        Work.reset();
        if (SUCCEEDED(Init))
            CoUninitialize();
        rt::ObjectCount.fetch_sub(1);
    }
}

DtEntry::~DtEntry()
{
    Clear();
}

bool
DtEntry::HasData() const
{
    return Memory != nullptr || Value;
}

void
DtEntry::Clear()
{
    if (Memory)
        GlobalFree(Memory);
    Memory = nullptr;
    Value.Reset();
}

HRESULT
DtLoadString(
    _In_ UINT Id,
    _Out_ rt::String &Text)
{
    PCWSTR Buffer = nullptr;
    const int Length = LoadStringW(DtInstance, Id, reinterpret_cast<LPWSTR>(&Buffer), 0);

    if (Length <= 0)
        return Text.Set(std::wstring_view());
    return Text.Set(std::wstring_view(Buffer, Length));
}

/* Attaches the message the host gives for this failure and hands the error back */
HRESULT
DtOriginate(
    _In_ HRESULT Status,
    _In_ UINT MessageId)
{
    rt::String Message;

    if (SUCCEEDED(DtLoadString(MessageId, Message)))
        RoOriginateError(Status, Message.Get());
    return Status;
}

/*
 * The OLE clipboard only works on a thread that called OleInitialize, and it drops the data when the
 * last reference goes. The first clipboard call on a thread takes one reference and keeps it.
 */
HRESULT
DtEnsureOle(VOID)
{
    HRESULT Status;

    if (DtOleSlot == TLS_OUT_OF_INDEXES)
        return S_OK;
    if (TlsGetValue(DtOleSlot))
        return S_OK;
    Status = OleInitialize(nullptr);
    if (SUCCEEDED(Status))
        TlsSetValue(DtOleSlot, reinterpret_cast<LPVOID>(1));
    return Status;
}

/* Runs work on the thread pool in the multithreaded apartment, keeping the module loaded meanwhile */
HRESULT
DtQueue(
    _In_ std::function<void()> Work)
{
    DtWork *Item = new (std::nothrow) DtWork;

    if (!Item)
        return E_OUTOFMEMORY;
    Item->Run = std::move(Work);
    rt::ObjectCount.fetch_add(1);
    if (!TrySubmitThreadpoolCallback(DtWorkCallback, Item, nullptr))
    {
        const DWORD Error = GetLastError();
        rt::ObjectCount.fetch_sub(1);
        delete Item;
        return HRESULT_FROM_WIN32(Error);
    }
    return S_OK;
}

HRESULT
DtAgile(
    _In_ IUnknown *Object,
    _Out_ rt::ComPtr<IAgileReference> &Reference)
{
    Reference.Reset();
    if (!Object)
        return S_OK;
    return RoGetAgileReference(AGILEREFERENCE_DEFAULT, IID_IUnknown, Object, Reference.Put());
}

extern "C"
BOOL
WINAPI
DllMain(
    _In_ HINSTANCE Instance,
    _In_ DWORD Reason,
    _In_opt_ LPVOID Reserved)
{
    UNREFERENCED_PARAMETER(Reserved);

    if (Reason == DLL_PROCESS_ATTACH)
    {
        DtInstance = Instance;
        DtOleSlot = TlsAlloc();
        return TRUE;
    }
    if (Reason == DLL_PROCESS_DETACH && DtOleSlot != TLS_OUT_OF_INDEXES)
        TlsFree(DtOleSlot);
    return TRUE;
}

extern "C"
HRESULT
WINAPI
DllGetActivationFactory(
    _In_ HSTRING ClassId,
    _Outptr_ IActivationFactory **Factory)
{
    return rt::GetActivationFactory(DtClasses, ClassId, Factory);
}

/* The module has no classic COM classes */
extern "C"
HRESULT
WINAPI
DllGetClassObject(
    _In_ REFCLSID ClassId,
    _In_ REFIID Iid,
    _Outptr_ LPVOID *Object)
{
    UNREFERENCED_PARAMETER(ClassId);
    UNREFERENCED_PARAMETER(Iid);

    if (!Object)
        return E_POINTER;
    *Object = nullptr;
    return CLASS_E_CLASSNOTAVAILABLE;
}

extern "C"
HRESULT
WINAPI
DllCanUnloadNow(VOID)
{
    return rt::CanUnloadNow();
}
