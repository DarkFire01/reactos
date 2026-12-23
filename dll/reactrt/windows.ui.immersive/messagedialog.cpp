/*
 * PROJECT:     ReactOS Windows.UI.Popups
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     MessageDialog, shown as a task dialog owned by the app window
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "popups.hpp"

#include <commctrl.h>
#include <appdark.h>

namespace
{
    /* A dialog shows the first five commands at most; its Commands list stops at three */
    constexpr UINT32 MaxDialogCommands = 3;
    constexpr size_t MaxButtons = 5;
    constexpr UINT32 NoCommand = 0xFFFFFFFF;

    /* Button ids: commands count up from here; the cancel command takes IDCANCEL so Escape reaches it */
    constexpr int FirstButtonId = 100;
    constexpr int CanceledButtonId = 0x7FFF;

    /* How long AcceptUserInputAfterDelay keeps the buttons disabled */
    constexpr UINT InputDelayMs = 500;

    using TaskDialogIndirectProc = HRESULT(WINAPI *)(const TASKDIALOGCONFIG *Config, int *Button, int *Radio, BOOL *Checked);

    class MessageDialog;

    /* What one ShowAsync hands to the thread that shows the dialog */
    struct DialogRun
    {
        rt::ComPtr<MessageDialog> Dialog;
        rt::ComPtr<PopCommandOperation> Operation;
        rt::String Title;
        rt::String Content;
        rt::ComPtr<wfc::IVector<wup::IUICommand *>> Commands;
        UINT32 DefaultIndex = NoCommand;
        UINT32 CancelIndex = NoCommand;
        UINT32 Options = 0;
        HWND Owner = nullptr;
        HMODULE Module = nullptr;

        PopCommandList List;
        std::vector<rt::String> Labels;
        std::vector<TASKDIALOG_BUTTON> Buttons;
        std::atomic<HWND> Window{ nullptr };
        std::atomic<bool> Canceled{ false };
        bool Delaying = false;
    };

    INIT_ONCE ActivationOnce = INIT_ONCE_STATIC_INIT;
    HANDLE ActivationContext = INVALID_HANDLE_VALUE;

    /* Our manifest asks for common controls 6, which has the task dialog */
    BOOL
    CALLBACK
    CreateActivationContext(
        _Inout_ PINIT_ONCE Once,
        _Inout_opt_ PVOID Parameter,
        _Outptr_opt_result_maybenull_ PVOID *Context)
    {
        ACTCTXW Request = {};

        UNREFERENCED_PARAMETER(Once);
        UNREFERENCED_PARAMETER(Parameter);
        UNREFERENCED_PARAMETER(Context);

        Request.cbSize = sizeof(Request);
        Request.dwFlags = ACTCTX_FLAG_HMODULE_VALID | ACTCTX_FLAG_RESOURCE_NAME_VALID;
        Request.hModule = PopInstance;
        Request.lpResourceName = ISOLATIONAWARE_MANIFEST_RESOURCE_ID;
        ActivationContext = CreateActCtxW(&Request);
        return TRUE;
    }

    class MessageDialog final : public rt::Object<MessageDialog, wup::IMessageDialog, rt::Cloaked<IInitializeWithWindow>,
                                                  wuc::IInitializeWithCoreWindow>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Popups.MessageDialog"; }
        static bool Agile() noexcept { return false; }

        HRESULT
        Initialize(
            _In_opt_ HSTRING Content,
            _In_opt_ HSTRING Title)
        {
            HRESULT Status = m_Content.Duplicate(Content);
            if (SUCCEEDED(Status))
                Status = m_Title.Duplicate(Title);
            return Status;
        }

        STDMETHODIMP
        get_Title(
            _Out_ HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            return m_Title.CopyTo(Value);
        }

        STDMETHODIMP
        put_Title(
            _In_opt_ HSTRING Value) override
        {
            std::scoped_lock Lock(m_Lock);
            return m_Title.Duplicate(Value);
        }

        STDMETHODIMP
        get_Content(
            _Out_ HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            return m_Content.CopyTo(Value);
        }

        STDMETHODIMP
        put_Content(
            _In_opt_ HSTRING Value) override
        {
            std::scoped_lock Lock(m_Lock);
            return m_Content.Duplicate(Value);
        }

        /* Made on first use */
        STDMETHODIMP
        get_Commands(
            _COM_Outptr_ wfc::IVector<wup::IUICommand *> **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            std::scoped_lock Lock(m_Lock);
            if (!m_Commands)
            {
                const HRESULT Status = PopCreateCommandVector(MaxDialogCommands, 0, m_Commands.Put());
                if (FAILED(Status))
                    return Status;
            }
            return m_Commands.CopyTo(Value);
        }

        STDMETHODIMP
        get_DefaultCommandIndex(
            _Out_ UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_DefaultIndex.load();
            return S_OK;
        }

        STDMETHODIMP
        put_DefaultCommandIndex(
            _In_ UINT32 Value) override
        {
            m_DefaultIndex.store(Value);
            return S_OK;
        }

        STDMETHODIMP
        get_CancelCommandIndex(
            _Out_ UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_CancelIndex.load();
            return S_OK;
        }

        STDMETHODIMP
        put_CancelCommandIndex(
            _In_ UINT32 Value) override
        {
            m_CancelIndex.store(Value);
            return S_OK;
        }

        /* Checked when the dialog is shown, not here */
        STDMETHODIMP
        get_Options(
            _Out_ wup::MessageDialogOptions *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = static_cast<wup::MessageDialogOptions>(m_Options.load());
            return S_OK;
        }

        STDMETHODIMP
        put_Options(
            _In_ wup::MessageDialogOptions Value) override
        {
            m_Options.store(static_cast<UINT32>(Value));
            return S_OK;
        }

        STDMETHODIMP
        ShowAsync(
            _COM_Outptr_ wf::IAsyncOperation<wup::IUICommand *> **Operation) override;

        /* A desktop app names the window the dialog is modal to */
        STDMETHODIMP
        Initialize(
            _In_ HWND Window) override
        {
            m_Owner.store(Window);
            return S_OK;
        }

        STDMETHODIMP
        Initialize(
            _In_opt_ wuc::ICoreWindow *Window) override
        {
            rt::ComPtr<ICoreWindowInterop> Interop;
            HWND Handle = nullptr;

            if (!Window)
                return E_INVALIDARG;
            HRESULT Status = Window->QueryInterface(__uuidof(ICoreWindowInterop), Interop.PutVoid());
            if (SUCCEEDED(Status))
                Status = Interop->get_WindowHandle(&Handle);
            if (SUCCEEDED(Status))
                m_Owner.store(Handle);
            return Status;
        }

        void EndShow() noexcept { m_Showing.fetch_sub(1); }

    private:
        std::mutex m_Lock;
        rt::String m_Title;
        rt::String m_Content;
        rt::ComPtr<wfc::IVector<wup::IUICommand *>> m_Commands;
        std::atomic<UINT32> m_DefaultIndex{ NoCommand };
        std::atomic<UINT32> m_CancelIndex{ NoCommand };
        std::atomic<UINT32> m_Options{ 0 };
        std::atomic<HWND> m_Owner{ nullptr };
        std::atomic<LONG> m_Showing{ 0 };
    };

    void
    CancelDialog(
        _Inout_ DialogRun &Run)
    {
        Run.Canceled.store(true);
        if (HWND Window = Run.Window.load())
            PostMessageW(Window, TDM_CLICK_BUTTON, CanceledButtonId, 0);
    }

    /* The command a button stands for, or NoCommand */
    UINT32
    IndexForButton(
        _In_ const DialogRun &Run,
        _In_ int Button)
    {
        if (Button == IDCANCEL)
            return Run.List.empty() ? 0 : Run.CancelIndex;
        if (Button >= FirstButtonId && Button < FirstButtonId + (int)Run.Buttons.size())
            return (UINT32)(Button - FirstButtonId);
        return NoCommand;
    }

    void
    EnableButtons(
        _In_ const DialogRun &Run,
        _In_ HWND Window,
        _In_ BOOL Enable)
    {
        for (const TASKDIALOG_BUTTON &Button : Run.Buttons)
            SendMessageW(Window, TDM_ENABLE_BUTTON, Button.nButtonID, Enable);
    }

    HRESULT
    CALLBACK
    DialogCallback(
        _In_ HWND Window,
        _In_ UINT Notification,
        _In_ WPARAM wParam,
        _In_ LPARAM lParam,
        _In_ LONG_PTR Data)
    {
        DialogRun *Run = reinterpret_cast<DialogRun *>(Data);

        UNREFERENCED_PARAMETER(lParam);

        switch (Notification)
        {
            case TDN_CREATED:
                Run->Window.store(Window);
                if (Run->Canceled.load())
                    PostMessageW(Window, TDM_CLICK_BUTTON, CanceledButtonId, 0);
                if (Run->Delaying)
                    EnableButtons(*Run, Window, FALSE);
                break;

            case TDN_TIMER:
                if (Run->Delaying && wParam >= InputDelayMs)
                {
                    Run->Delaying = false;
                    EnableButtons(*Run, Window, TRUE);
                }
                break;

            case TDN_BUTTON_CLICKED:
            {
                /* As in Windows the command's handler runs before the dialog goes away */
                const UINT32 Index = IndexForButton(*Run, (int)wParam);
                if (Index < Run->List.size())
                    PopInvokeCommand(Run->List[Index].Get());
                break;
            }

            case TDN_DESTROYED:
                Run->Window.store(nullptr);
                break;
        }
        return S_OK;
    }

    /* Shows the dialog on this thread and gives back the command that ended it */
    HRESULT
    ShowDialog(
        _Inout_ DialogRun &Run,
        _Out_ rt::ComPtr<wup::IUICommand> &Result)
    {
        TASKDIALOGCONFIG Config = {};
        WCHAR Caption[256] = L"";
        ULONG_PTR Cookie = 0;
        int Button = 0;

        HRESULT Status = PopSnapshotCommands(Run.Commands.Get(), Run.List);
        if (FAILED(Status))
            return Status;
        if (Run.List.size() > MaxButtons)
            Run.List.resize(MaxButtons);

        try
        {
            Run.Labels.resize(Run.List.empty() ? 1 : Run.List.size());
            if (Run.List.empty())
            {
                Status = PopLoadString(IDS_POP_CLOSE, Run.Labels[0]);
                if (FAILED(Status))
                    return Status;
                Run.Buttons.push_back({ IDCANCEL, Run.Labels[0].View().data() });
            }
            for (size_t Index = 0; Index < Run.List.size(); Index++)
            {
                if (Run.List[Index])
                    Run.List[Index]->get_Label(Run.Labels[Index].Put());
                const int Id = (Index == Run.CancelIndex) ? IDCANCEL : FirstButtonId + (int)Index;
                Run.Buttons.push_back({ Id, Run.Labels[Index].Empty() ? L"" : Run.Labels[Index].View().data() });
            }
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }

        InternalGetWindowText(Run.Owner, Caption, ARRAYSIZE(Caption));
        Run.Delaying = (Run.Options & wup::MessageDialogOptions_AcceptUserInputAfterDelay) != 0;

        Config.cbSize = sizeof(Config);
        Config.hwndParent = Run.Owner;
        Config.hInstance = PopInstance;
        Config.dwFlags = TDF_POSITION_RELATIVE_TO_WINDOW;
        if (Run.List.empty() || Run.CancelIndex < Run.List.size())
            Config.dwFlags |= TDF_ALLOW_DIALOG_CANCELLATION;
        if (Run.Delaying)
            Config.dwFlags |= TDF_CALLBACK_TIMER;
        Config.pszWindowTitle = Caption;
        if (!Run.Title.Empty())
            Config.pszMainInstruction = Run.Title.View().data();
        if (!Run.Content.Empty())
            Config.pszContent = Run.Content.View().data();
        Config.cButtons = (UINT)Run.Buttons.size();
        Config.pButtons = Run.Buttons.data();
        if (Run.DefaultIndex < Run.List.size())
            Config.nDefaultButton = Run.Buttons[Run.DefaultIndex].nButtonID;
        Config.pfCallback = DialogCallback;
        Config.lpCallbackData = reinterpret_cast<LONG_PTR>(&Run);

        InitOnceExecuteOnce(&ActivationOnce, CreateActivationContext, nullptr, nullptr);
        const BOOL Activated = ActivationContext != INVALID_HANDLE_VALUE && ActivateActCtx(ActivationContext, &Cookie);
        HMODULE Controls = LoadLibraryW(L"comctl32.dll");
        TaskDialogIndirectProc Show = Controls ? reinterpret_cast<TaskDialogIndirectProc>(GetProcAddress(Controls, "TaskDialogIndirect")) : nullptr;

        if (Show)
        {
            /* The dialog follows the user's light or dark choice */
            const LONG PreviousMode = AppDarkAllowForModal();
            Status = Show(&Config, &Button, nullptr, nullptr);
            AppDarkRestoreAppMode(PreviousMode);
        }
        else
        {
            Status = HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
        }
        if (Controls)
            FreeLibrary(Controls);
        if (Activated)
            DeactivateActCtx(0, Cookie);
        if (FAILED(Status))
            return Status;

        /* No commands: the close button gives a new "Close" command; no choice at all gives an empty one */
        const UINT32 Index = IndexForButton(Run, Button);
        if (Index < Run.List.size() && Run.List[Index])
        {
            Result = Run.List[Index];
            return S_OK;
        }
        if (Index == 0 && Run.List.empty())
            return PopCreateCommand(Run.Labels[0].Get(), Result.Put());
        return PopCreateCommand(nullptr, Result.Put());
    }

    void
    RunDialog(
        _Inout_ DialogRun &Run)
    {
        rt::ComPtr<wup::IUICommand> Result;
        HRESULT Status;

        if (!IsWindow(Run.Owner))
            Status = PopOriginate(HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE), IDS_POP_NO_WINDOW);
        else if (Run.Options & ~(UINT32)wup::MessageDialogOptions_AcceptUserInputAfterDelay)
            Status = PopOriginate(E_INVALIDARG, IDS_POP_BAD_OPTIONS);
        else
            Status = ShowDialog(Run, Result);

        Run.Dialog->EndShow();
        if (Run.Canceled.load())
            Run.Operation->ReportCanceled();
        else if (FAILED(Status))
            Run.Operation->Fail(Status);
        else
            Run.Operation->Complete(Result.Get());
    }

    DWORD
    WINAPI
    DialogThread(
        _In_ LPVOID Parameter)
    {
        std::shared_ptr<DialogRun> *Handed = static_cast<std::shared_ptr<DialogRun> *>(Parameter);
        std::shared_ptr<DialogRun> Run = std::move(*Handed);
        const HMODULE Module = Run->Module;

        delete Handed;
        const HRESULT Initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        RunDialog(*Run);
        Run.reset();
        if (SUCCEEDED(Initialized))
            CoUninitialize();
        FreeLibraryAndExitThread(Module, 0);
    }

    /*
     * Title, content and options are taken now; the dialog itself runs on a thread of its own
     * so the caller's thread keeps running. One dialog object shows once at a time.
     */
    STDMETHODIMP
    MessageDialog::ShowAsync(
        _COM_Outptr_ wf::IAsyncOperation<wup::IUICommand *> **Operation)
    {
        std::shared_ptr<DialogRun> Run;

        if (!Operation)
            return E_POINTER;
        *Operation = nullptr;

        try
        {
            Run = std::make_shared<DialogRun>();
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        {
            std::scoped_lock Lock(m_Lock);
            HRESULT Status = Run->Title.Duplicate(m_Title.Get());
            if (SUCCEEDED(Status))
                Status = Run->Content.Duplicate(m_Content.Get());
            if (FAILED(Status))
                return Status;
        }
        HRESULT Status = get_Commands(Run->Commands.Put());
        if (FAILED(Status))
            return Status;
        Run->DefaultIndex = m_DefaultIndex.load();
        Run->CancelIndex = m_CancelIndex.load();
        Run->Options = m_Options.load();
        Run->Owner = m_Owner.load();
        if (!Run->Owner)
            Run->Owner = PopCoreWindowForThread();

        if (m_Showing.fetch_add(1) != 0)
        {
            m_Showing.fetch_sub(1);
            return PopOriginate(E_ILLEGAL_METHOD_CALL, IDS_POP_ONE_DIALOG);
        }
        Run->Dialog = this;

        Run->Operation = rt::Make<PopCommandOperation>();
        rt::ComPtr<PopCancelHook<DialogRun>> Hook = rt::Make<PopCancelHook<DialogRun>>(CancelDialog, Run);
        std::shared_ptr<DialogRun> *Handed = new (std::nothrow) std::shared_ptr<DialogRun>(Run);
        if (!Run->Operation || !Hook || !Handed)
        {
            delete Handed;
            EndShow();
            return E_OUTOFMEMORY;
        }
        Run->Operation->SetInner(Hook->Identity());

        /* The thread holds the module until it is done */
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(&PopInstance), &Run->Module))
        {
            Status = HRESULT_FROM_WIN32(GetLastError());
            delete Handed;
            EndShow();
            return Status;
        }
        HANDLE Thread = CreateThread(nullptr, 0, DialogThread, Handed, 0, nullptr);
        if (!Thread)
        {
            Status = HRESULT_FROM_WIN32(GetLastError());
            FreeLibrary(Run->Module);
            delete Handed;
            EndShow();
            return Status;
        }
        CloseHandle(Thread);
        *Operation = Run->Operation.Get();
        (*Operation)->AddRef();
        return S_OK;
    }

    class MessageDialogFactory final : public rt::ActivationFactory<MessageDialogFactory, wup::IMessageDialogFactory>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Popups.MessageDialog"; }

        STDMETHODIMP
        Create(
            _In_opt_ HSTRING Content,
            _COM_Outptr_ wup::IMessageDialog **Dialog) override
        {
            return CreateWithTitle(Content, nullptr, Dialog);
        }

        STDMETHODIMP
        CreateWithTitle(
            _In_opt_ HSTRING Content,
            _In_opt_ HSTRING Title,
            _COM_Outptr_ wup::IMessageDialog **Dialog) override
        {
            if (!Dialog)
                return E_POINTER;
            *Dialog = nullptr;

            rt::ComPtr<MessageDialog> Created = rt::Make<MessageDialog>();
            if (!Created)
                return E_OUTOFMEMORY;
            const HRESULT Status = Created->Initialize(Content, Title);
            if (FAILED(Status))
                return Status;
            *Dialog = Created.Detach();
            return S_OK;
        }
    };
}

HRESULT
PopCreateMessageDialogFactory(
    _COM_Outptr_ IActivationFactory **Factory)
{
    return rt::CreateFactory<MessageDialogFactory>(Factory);
}
