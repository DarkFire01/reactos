/*
 * PROJECT:     ReactOS Windows.ApplicationModel.DataTransfer
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     CoreDragDropManager, one per window, for core windows and core inputs
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "datatransfer.hpp"

#include <corewindow.h>
#include <windows.ui.core.h>

namespace
{

namespace wuc = ABI::Windows::UI::Core;

/* TypedEventHandler<CoreDragDropManager, CoreDropOperationTargetRequestedEventArgs> */
struct __declspec(uuid("a4c3b1c1-b8ad-58cb-acc0-8ef37eae4ed4")) __declspec(novtable) ITargetRequestedHandler : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Invoke(_In_ IInspectable *Sender, _In_ IInspectable *Args) = 0;
};

struct __declspec(uuid("7d56d344-8464-4faf-aa49-37ea6e2d7bd1")) __declspec(novtable) ICoreDragDropManager : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE add_TargetRequested(_In_ ITargetRequestedHandler *Handler, _Out_ EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_TargetRequested(_In_ EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_AreConcurrentOperationsEnabled(_Out_ boolean *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_AreConcurrentOperationsEnabled(_In_ boolean Value) = 0;
};

struct __declspec(uuid("9542fdca-da12-4c1c-8d06-041db29733c3")) __declspec(novtable) ICoreDragDropManagerStatics : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE GetForCurrentView(_Outptr_ ICoreDragDropManager **Result) = 0;
};

/* IDragDropManagerInterop of dragdropinterop.h */
struct __declspec(uuid("5ad8cba7-4c01-4dac-9074-827894292d63")) __declspec(novtable) IDragDropWindowInterop : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE GetForWindow(_In_ HWND Window, _In_ REFIID Iid, _COM_Outptr_ void **Result) = 0;
};

/* The manager of the window a core input is on; XAML islands find theirs through their drop target */
struct __declspec(uuid("acbedab7-e1fa-4fd6-a99e-88bf0b0be7fa")) __declspec(novtable) ICoreInputDragDropStatics : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE GetForCoreInput(_In_ IInspectable *CoreInput, _Outptr_ ICoreDragDropManager **Result) = 0;
};

/* What a core input gives for the window it is on */
struct __declspec(uuid("b8a2acd7-a0f0-40ee-8ee7-c82f59cc5cd4")) __declspec(novtable) ICoreInputWindowSource : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_WindowHandle(_Out_ HWND *Value) = 0;
};

template <class Derived>
class ManagerClosablePart : public wf::IClosable
{
public:
    using RtInterface = wf::IClosable;

    /* Managers live as long as their window does; closing one is not supported on the desktop */
    STDMETHODIMP Close() override { return E_NOTIMPL; }
};

class DragDropManager final : public rt::Object<DragDropManager, ICoreDragDropManager, ManagerClosablePart<DragDropManager>>
{
public:
    static const wchar_t *ClassName() noexcept { return L"Windows.ApplicationModel.DataTransfer.DragDrop.Core.CoreDragDropManager"; }

    explicit DragDropManager(
        _In_ HWND Window) noexcept : m_Window(Window)
    {
    }

    HWND Window() const noexcept { return m_Window; }

    STDMETHODIMP
    add_TargetRequested(
        _In_ ITargetRequestedHandler *Handler,
        _Out_ EventRegistrationToken *Token) override
    {
        if (!Token)
            return E_POINTER;
        Token->value = 0;
        return m_Requested.Add(Handler, Token);
    }

    STDMETHODIMP remove_TargetRequested(_In_ EventRegistrationToken Token) override { return m_Requested.Remove(Token); }

    STDMETHODIMP
    get_AreConcurrentOperationsEnabled(
        _Out_ boolean *Value) override
    {
        if (!Value)
            return E_POINTER;
        *Value = m_Concurrent.load();
        return S_OK;
    }

    STDMETHODIMP
    put_AreConcurrentOperationsEnabled(
        _In_ boolean Value) override
    {
        m_Concurrent = Value != FALSE;
        return S_OK;
    }

private:
    const HWND m_Window;
    /* Held as given, the manager belongs to its window's thread */
    rt::EventSource<ITargetRequestedHandler> m_Requested{ rt::EventWrap::Direct };
    std::atomic<bool> m_Concurrent{ false };
};

/*
 * The managers of the windows of the process. The list is never freed: at process exit the handlers
 * a manager holds may belong to modules that are already gone.
 */
std::mutex ManagersLock;
std::vector<rt::ComPtr<DragDropManager>> *Managers;

/* One manager per window; managers of windows that were destroyed are let go of outside the lock */
HRESULT
ManagerForWindow(
    _In_ HWND Window,
    _In_ REFIID Iid,
    _COM_Outptr_ void **Result) noexcept
{
    std::vector<rt::ComPtr<DragDropManager>> Gone;
    rt::ComPtr<DragDropManager> Found;

    if (!Result)
        return E_POINTER;
    *Result = nullptr;
    if (!Window || !IsWindow(Window))
        return E_INVALIDARG;

    {
        std::scoped_lock Guard(ManagersLock);
        try
        {
            if (!Managers)
                Managers = new std::vector<rt::ComPtr<DragDropManager>>();
            for (size_t Index = 0; Index < Managers->size();)
            {
                rt::ComPtr<DragDropManager> &Item = (*Managers)[Index];
                if (!IsWindow(Item->Window()))
                {
                    Gone.push_back(std::move(Item));
                    Managers->erase(Managers->begin() + Index);
                    continue;
                }
                if (Item->Window() == Window)
                    Found = Item;
                Index++;
            }

            if (!Found)
            {
                Found = rt::Make<DragDropManager>(Window);
                if (!Found)
                    return E_OUTOFMEMORY;
                Managers->push_back(Found);
            }
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
    }
    return Found->QueryInterface(Iid, Result);
}

template <class Derived>
class WindowInteropPart : public IDragDropWindowInterop
{
public:
    using RtInterface = IDragDropWindowInterop;

    STDMETHODIMP
    GetForWindow(
        _In_ HWND Window,
        _In_ REFIID Iid,
        _COM_Outptr_ void **Result) override
    {
        return ManagerForWindow(Window, Iid, Result);
    }
};

template <class Derived>
class CoreInputPart : public ICoreInputDragDropStatics
{
public:
    using RtInterface = ICoreInputDragDropStatics;
    static constexpr bool RtCloaked = true;

    STDMETHODIMP
    GetForCoreInput(
        _In_ IInspectable *CoreInput,
        _Outptr_ ICoreDragDropManager **Result) override
    {
        rt::ComPtr<ICoreInputWindowSource> Source;
        HWND Window = nullptr;

        if (!Result)
            return E_POINTER;
        *Result = nullptr;
        if (!CoreInput)
            return E_INVALIDARG;

        HRESULT Status = CoreInput->QueryInterface(__uuidof(ICoreInputWindowSource), Source.PutVoid());
        if (SUCCEEDED(Status))
            Status = Source->get_WindowHandle(&Window);
        if (FAILED(Status))
            return Status;
        return ManagerForWindow(Window, __uuidof(ICoreDragDropManager), reinterpret_cast<void **>(Result));
    }
};

class DragDropStatics final : public rt::ActivationFactory<DragDropStatics, ICoreDragDropManagerStatics, WindowInteropPart<DragDropStatics>,
                                                           CoreInputPart<DragDropStatics>>
{
public:
    static const wchar_t *ClassName() noexcept { return L"Windows.ApplicationModel.DataTransfer.DragDrop.Core.CoreDragDropManager"; }

    /* The manager of the core window of the calling thread */
    STDMETHODIMP
    GetForCurrentView(
        _Outptr_ ICoreDragDropManager **Result) override
    {
        rt::ComPtr<wuc::ICoreWindowStatic> Statics;
        rt::ComPtr<wuc::ICoreWindow> CoreWindow;
        rt::ComPtr<ICoreWindowInterop> Interop;
        HWND Window = nullptr;

        if (!Result)
            return E_POINTER;
        *Result = nullptr;

        HRESULT Status = RoGetActivationFactory(rt::StringReference(L"Windows.UI.Core.CoreWindow").Get(), __uuidof(wuc::ICoreWindowStatic),
                                                Statics.PutVoid());
        if (SUCCEEDED(Status))
            Status = Statics->GetForCurrentThread(CoreWindow.Put());
        if (SUCCEEDED(Status) && !CoreWindow)
            Status = E_UNEXPECTED;
        if (SUCCEEDED(Status))
            Status = CoreWindow->QueryInterface(__uuidof(ICoreWindowInterop), Interop.PutVoid());
        if (SUCCEEDED(Status))
            Status = Interop->get_WindowHandle(&Window);
        if (FAILED(Status))
            return Status;
        return ManagerForWindow(Window, __uuidof(ICoreDragDropManager), reinterpret_cast<void **>(Result));
    }
};

}

HRESULT
DtCreateDragDropFactory(
    _COM_Outptr_ IActivationFactory **Factory)
{
    return rt::CreateFactory<DragDropStatics>(Factory);
}
