/*
 * PROJECT:     ReactOS Windows.ApplicationModel.DataTransfer
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Clipboard statics over the OLE clipboard
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "datatransfer.hpp"

#ifndef WM_CLIPBOARDUPDATE
#define WM_CLIPBOARDUPDATE 0x031D
#endif

namespace
{
    using DtChangedHandler = wf::IEventHandler<IInspectable *>;
    using DtListenerFunction = BOOL(WINAPI *)(HWND Window);

    const WCHAR DtListenerClass[] = L"ReactOSDataTransferClipboardListener";

    /* ContentChanged handlers of one thread and the hidden window that hears clipboard changes for them */
    struct DtListener
    {
        DWORD Thread = 0;
        HWND Window = nullptr;
        DWORD Sequence = 0;
        rt::EventSource<DtChangedHandler> Handlers{ rt::EventWrap::Direct };
    };

    std::mutex DtListenersLock;
    std::vector<std::shared_ptr<DtListener>> DtListeners;

    std::shared_ptr<DtListener>
    DtFindListener(
        _In_ DWORD Thread)
    {
        std::scoped_lock Lock(DtListenersLock);
        for (const std::shared_ptr<DtListener> &Listener : DtListeners)
        {
            if (Listener->Thread == Thread)
                return Listener;
        }
        return nullptr;
    }

    FARPROC
    DtUserProc(
        _In_ PCSTR Name)
    {
        HMODULE User = GetModuleHandleW(L"user32.dll");

        return User ? GetProcAddress(User, Name) : nullptr;
    }

    LRESULT
    CALLBACK
    DtListenerProc(
        _In_ HWND Window,
        _In_ UINT Message,
        _In_ WPARAM WParam,
        _In_ LPARAM LParam)
    {
        if (Message == WM_CLIPBOARDUPDATE)
        {
            std::shared_ptr<DtListener> Listener = DtFindListener(GetCurrentThreadId());
            const DWORD Sequence = GetClipboardSequenceNumber();

            /* A change with the same sequence number was already reported */
            if (Listener && Listener->Sequence != Sequence)
            {
                Listener->Sequence = Sequence;
                Listener->Handlers.Invoke(static_cast<IInspectable *>(nullptr), static_cast<IInspectable *>(nullptr));
            }
            return 0;
        }
        if (Message == WM_DESTROY)
        {
            auto Remove = reinterpret_cast<DtListenerFunction>(DtUserProc("RemoveClipboardFormatListener"));
            if (Remove)
                Remove(Window);
            return 0;
        }
        return DefWindowProcW(Window, Message, WParam, LParam);
    }

    HRESULT
    DtCreateListenerWindow(
        _Out_ HWND *Window)
    {
        auto Add = reinterpret_cast<DtListenerFunction>(DtUserProc("AddClipboardFormatListener"));
        WNDCLASSEXW Class = {};
        HWND Created;

        *Window = nullptr;
        Class.cbSize = sizeof(Class);
        Class.lpfnWndProc = DtListenerProc;
        Class.hInstance = DtInstance;
        Class.lpszClassName = DtListenerClass;
        if (!RegisterClassExW(&Class) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
            return HRESULT_FROM_WIN32(GetLastError());
        Created = CreateWindowExW(0, DtListenerClass, nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, DtInstance, nullptr);
        if (!Created)
            return HRESULT_FROM_WIN32(GetLastError());
        if (!Add || !Add(Created))
        {
            const DWORD Error = Add ? GetLastError() : ERROR_PROC_NOT_FOUND;
            DestroyWindow(Created);
            return HRESULT_FROM_WIN32(Error);
        }
        /* The window procedure lives in this module, so the module stays loaded while the window exists */
        rt::ObjectCount.fetch_add(1);
        *Window = Created;
        return S_OK;
    }

    class DtClipboardFactory final : public rt::ActivationFactory<DtClipboardFactory, wadt::IClipboardStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.DataTransfer.Clipboard"; }

        /* A data object that is not a package view gets wrapped in a new package */
        STDMETHODIMP
        GetContent(
            _Out_ wadt::IDataPackageView **Result) override
        {
            rt::ComPtr<IDataObject> Source;
            rt::ComPtr<wadt::IDataPackage> Package;
            HRESULT Status;

            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            Status = DtEnsureOle();
            if (FAILED(Status))
                return Status;
            Status = OleGetClipboard(Source.Put());
            if (Status == E_ACCESSDENIED || Status == E_OUTOFMEMORY)
                return Status;
            if (FAILED(Status))
                Source.Reset();
            if (Source && SUCCEEDED(Source->QueryInterface(__uuidof(wadt::IDataPackageView), reinterpret_cast<void **>(Result))))
                return S_OK;

            Status = DtCreatePackage(Package.Put());
            if (SUCCEEDED(Status) && Source)
                Status = DtWrapDataObject(Package.Get(), Source.Get());
            if (SUCCEEDED(Status))
                Status = Package->GetView(Result);
            return Status;
        }

        STDMETHODIMP
        SetContent(
            _In_opt_ wadt::IDataPackage *Content) override
        {
            rt::ComPtr<wadt::IDataPackageView> View;
            rt::ComPtr<IDataObject> Data;
            HRESULT Status;

            Status = DtEnsureOle();
            if (FAILED(Status))
                return Status;
            if (Content)
            {
                Status = Content->GetView(View.Put());
                if (SUCCEEDED(Status))
                    Status = View.As(Data);
                if (FAILED(Status))
                    return Status;
            }
            Status = OleSetClipboard(Data.Get());
            if (Status == E_ACCESSDENIED)
                RoOriginateError(Status, nullptr);
            return Status;
        }

        STDMETHODIMP
        Flush() override
        {
            const HRESULT Status = DtEnsureOle();

            return FAILED(Status) ? Status : OleFlushClipboard();
        }

        STDMETHODIMP
        Clear() override
        {
            const HRESULT Status = DtEnsureOle();

            return FAILED(Status) ? Status : OleSetClipboard(nullptr);
        }

        STDMETHODIMP
        add_ContentChanged(
            _In_opt_ DtChangedHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            const DWORD Thread = GetCurrentThreadId();
            std::shared_ptr<DtListener> Listener;
            HRESULT Status;

            if (!Handler || !Token)
                return E_INVALIDARG;
            Listener = DtFindListener(Thread);
            if (!Listener)
            {
                try
                {
                    Listener = std::make_shared<DtListener>();
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
                Listener->Thread = Thread;
                Listener->Sequence = GetClipboardSequenceNumber();
                Status = DtCreateListenerWindow(&Listener->Window);
                if (FAILED(Status))
                    return Status;
                try
                {
                    std::scoped_lock Lock(DtListenersLock);
                    DtListeners.push_back(Listener);
                }
                catch (...)
                {
                    DestroyWindow(Listener->Window);
                    rt::ObjectCount.fetch_sub(1);
                    return E_OUTOFMEMORY;
                }
            }
            return Listener->Handlers.Add(Handler, Token);
        }

        /* The window goes away with the thread's last handler */
        STDMETHODIMP
        remove_ContentChanged(
            _In_ EventRegistrationToken Token) override
        {
            std::shared_ptr<DtListener> Listener = DtFindListener(GetCurrentThreadId());

            if (!Listener)
                return S_OK;
            Listener->Handlers.Remove(Token);
            if (!Listener->Handlers.Empty())
                return S_OK;
            {
                std::scoped_lock Lock(DtListenersLock);
                for (auto Item = DtListeners.begin(); Item != DtListeners.end(); ++Item)
                {
                    if (*Item == Listener)
                    {
                        DtListeners.erase(Item);
                        break;
                    }
                }
            }
            DestroyWindow(Listener->Window);
            rt::ObjectCount.fetch_sub(1);
            return S_OK;
        }
    };
}

HRESULT
DtCreateClipboardFactory(
    _COM_Outptr_ IActivationFactory **Factory)
{
    return rt::CreateFactory<DtClipboardFactory>(Factory);
}
