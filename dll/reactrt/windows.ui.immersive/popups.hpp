/*
 * PROJECT:     ReactOS Windows.UI.Popups
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations of Windows.UI.Immersive.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include <winuser.h>
#include <objbase.h>
#include <roapi.h>
#include <roerrorapi.h>
#include <winstring.h>

#include <windows.foundation.h>
#include <windows.foundation.collections.h>
#include <windows.ui.core.h>
#include <windows.ui.popups.h>
#include <corewindow.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <vector>

#include <rt/async.hpp>
#include <rt/foundation.hpp>
#include <rt/global.hpp>
#include <rt/module.hpp>
#include <rt/object.hpp>
#include <rt/string.hpp>

#include "resource.h"

namespace wf = ABI::Windows::Foundation;
namespace wfc = ABI::Windows::Foundation::Collections;
namespace wuc = ABI::Windows::UI::Core;
namespace wup = ABI::Windows::UI::Popups;

/* shobjidl_core.h interface that hands a desktop owner window to a picker or dialog */
struct __declspec(uuid("3e68d4bd-7135-4d10-8018-9fb6d9f33fa1")) __declspec(novtable) IInitializeWithWindow : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Initialize(HWND Window) = 0;
};

template <>
struct rt::InterfaceName<wf::IAsyncOperation<wup::IUICommand *>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Windows.UI.Popups.IUICommand>";
};

using PopCommandOperation = rt::AsyncOperation<wf::IAsyncOperation<wup::IUICommand *>>;
using PopCommandList = std::vector<rt::ComPtr<wup::IUICommand>>;

extern HINSTANCE PopInstance;

/* Set as the inner of an operation, so canceling the operation reaches the code showing the popup */
template <class Context>
class PopCancelHook final : public rt::Object<PopCancelHook<Context>, wf::IAsyncInfo>
{
public:
    static const wchar_t *ClassName() { return L"Windows.Foundation.IAsyncInfo"; }

    PopCancelHook(
        _In_ void (*Callback)(_Inout_ Context &Run),
        _In_ std::shared_ptr<Context> Run) noexcept : m_Callback(Callback), m_Run(std::move(Run))
    {
    }

    STDMETHODIMP get_Id(_Out_ UINT32 *Id) override { *Id = 1; return S_OK; }
    STDMETHODIMP get_Status(_Out_ wf::AsyncStatus *Status) override { *Status = wf::AsyncStatus_Started; return S_OK; }
    STDMETHODIMP get_ErrorCode(_Out_ HRESULT *Error) override { *Error = S_OK; return S_OK; }
    STDMETHODIMP Close() override { return S_OK; }

    STDMETHODIMP
    Cancel() override
    {
        m_Callback(*m_Run);
        return S_OK;
    }

private:
    void (*m_Callback)(Context &Run);
    std::shared_ptr<Context> m_Run;
};

HRESULT
PopOriginate(
    _In_ HRESULT Status,
    _In_ UINT MessageId);

HRESULT
PopLoadString(
    _In_ UINT Id,
    _Out_ rt::String &Text);

HWND
PopCoreWindowForThread(VOID);

HRESULT
PopCreateCommand(
    _In_opt_ HSTRING Label,
    _COM_Outptr_ wup::IUICommand **Command);

bool
PopIsSeparator(
    _In_ wup::IUICommand *Command);

HRESULT
PopCreateCommandVector(
    _In_ UINT32 Limit,
    _In_ UINT MessageId,
    _COM_Outptr_ wfc::IVector<wup::IUICommand *> **Vector);

HRESULT
PopSnapshotCommands(
    _In_ wfc::IVector<wup::IUICommand *> *Vector,
    _Out_ PopCommandList &List);

HRESULT
PopInvokeCommand(
    _In_ wup::IUICommand *Command);

HRESULT
PopCreateCommandFactory(
    _COM_Outptr_ IActivationFactory **Factory);

HRESULT
PopCreateSeparatorFactory(
    _COM_Outptr_ IActivationFactory **Factory);

HRESULT
PopCreateMessageDialogFactory(
    _COM_Outptr_ IActivationFactory **Factory);

HRESULT
PopCreatePopupMenuFactory(
    _COM_Outptr_ IActivationFactory **Factory);
