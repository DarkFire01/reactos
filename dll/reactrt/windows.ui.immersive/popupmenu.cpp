/*
 * PROJECT:     ReactOS Windows.UI.Popups
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     PopupMenu, shown as a Win32 context menu on the app's UI thread
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "popups.hpp"

#include <appdark.h>

namespace
{
    constexpr UINT32 MaxMenuCommands = 6;

    constexpr UINT RunMenuMessage = WM_APP;
    constexpr UINT EndMenuMessage = WM_APP + 1;
    constexpr WCHAR HostClassName[] = L"ReactOSPopupMenuHost";

    class PopupMenu;

    struct MenuRun
    {
        rt::ComPtr<PopupMenu> Menu;
        rt::ComPtr<PopCommandOperation> Operation;
        rt::ComPtr<wfc::IVector<wup::IUICommand *>> Commands;
        HWND Owner = nullptr;
        HWND Host = nullptr;
        wf::Rect Selection = {};
        wup::Placement Placement = wup::Placement_Default;
    };

    /*
     * One menu shows at a time in the process; a menu whose operation was canceled no longer
     * counts, so a new one may open while it closes.
     */
    std::mutex MenuLock;
    ULONG VisibleMenus;
    ULONG CanceledMenus;

    /* The key that closed a menu; its key up is kept from the app */
    HHOOK KeyHook;
    WPARAM PendingKeyUp;

    LRESULT
    CALLBACK
    KeyUpHookProc(
        _In_ int Code,
        _In_ WPARAM wParam,
        _In_ LPARAM lParam)
    {
        MSG *Message = reinterpret_cast<MSG *>(lParam);

        if (Code >= 0 && wParam == PM_REMOVE && (Message->message == WM_KEYUP || Message->message == WM_SYSKEYUP) &&
            Message->wParam == PendingKeyUp)
        {
            Message->message = WM_NULL;
            PendingKeyUp = 0;
            UnhookWindowsHookEx(KeyHook);
            KeyHook = nullptr;
            rt::ObjectCount.fetch_sub(1);
            return 0;
        }
        return CallNextHookEx(nullptr, Code, wParam, lParam);
    }

    void
    SwallowClosingKeyUp(VOID)
    {
        static const WPARAM Keys[] = { VK_RETURN, VK_ESCAPE, VK_SPACE };

        for (const WPARAM Key : Keys)
        {
            if (GetKeyState((int)Key) >= 0)
                continue;
            PendingKeyUp = Key;
            if (!KeyHook)
            {
                KeyHook = SetWindowsHookExW(WH_GETMESSAGE, KeyUpHookProc, nullptr, GetCurrentThreadId());
                if (KeyHook)
                    rt::ObjectCount.fetch_add(1);
            }
            return;
        }
    }

    /* Mnemonic markers are dropped as Windows does; what is left shows literally */
    std::wstring
    MenuText(
        _In_ std::wstring_view Label)
    {
        std::wstring Plain;
        bool Stripped = false;

        for (size_t Index = 0; Index < Label.size(); Index++)
        {
            if (Label[Index] == L'&' && Index + 1 < Label.size() && Label[Index + 1] == L'&')
            {
                Plain += L'&';
                Index++;
            }
            else if (Label[Index] == L'&' && !Stripped)
            {
                Stripped = true;
            }
            else
            {
                Plain += Label[Index];
            }
        }

        std::wstring Text;
        for (const wchar_t Character : Plain)
        {
            if (Character == L'&')
                Text += L'&';
            Text += Character;
        }
        return Text;
    }

    class PopupMenu final : public rt::Object<PopupMenu, wup::IPopupMenu, rt::Cloaked<IInitializeWithWindow>, wuc::IInitializeWithCoreWindow>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Popups.PopupMenu"; }
        static bool Agile() noexcept { return false; }

        HRESULT
        Initialize()
        {
            return PopCreateCommandVector(MaxMenuCommands, IDS_POP_MENU_FULL, m_Commands.Put());
        }

        STDMETHODIMP
        get_Commands(
            _COM_Outptr_ wfc::IVector<wup::IUICommand *> **Value) override
        {
            if (!Value)
                return E_POINTER;
            return m_Commands.CopyTo(Value);
        }

        /* A point is an empty selection; both forms prefer to open above it */
        STDMETHODIMP
        ShowAsync(
            _In_ wf::Point Point,
            _COM_Outptr_ wf::IAsyncOperation<wup::IUICommand *> **Operation) override
        {
            const wf::Rect Selection = { Point.X, Point.Y, 0.0f, 0.0f };
            return ShowAsyncWithRectAndPlacement(Selection, wup::Placement_Above, Operation);
        }

        STDMETHODIMP
        ShowAsyncWithRect(
            _In_ wf::Rect Selection,
            _COM_Outptr_ wf::IAsyncOperation<wup::IUICommand *> **Operation) override
        {
            return ShowAsyncWithRectAndPlacement(Selection, wup::Placement_Above, Operation);
        }

        STDMETHODIMP
        ShowAsyncWithRectAndPlacement(
            _In_ wf::Rect Selection,
            _In_ wup::Placement Placement,
            _COM_Outptr_ wf::IAsyncOperation<wup::IUICommand *> **Operation) override;

        STDMETHODIMP
        Initialize(
            _In_ HWND Window) override
        {
            m_Owner = Window;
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
                m_Owner = Handle;
            return Status;
        }

        HRESULT
        BeginShow()
        {
            std::scoped_lock Lock(MenuLock);
            if (VisibleMenus > CanceledMenus || m_Showing)
                return PopOriginate(E_ILLEGAL_METHOD_CALL, IDS_POP_MENU_BUSY);
            VisibleMenus++;
            m_Showing = true;
            return S_OK;
        }

        void
        EndShow()
        {
            std::scoped_lock Lock(MenuLock);
            VisibleMenus--;
            m_Showing = false;
            if (m_Canceled)
            {
                CanceledMenus--;
                m_Canceled = false;
            }
        }

        bool
        Canceled()
        {
            std::scoped_lock Lock(MenuLock);
            return m_Canceled;
        }

        void
        OnCancel(
            _In_ HWND Host)
        {
            std::scoped_lock Lock(MenuLock);
            if (!m_Showing || m_Canceled)
                return;
            CanceledMenus++;
            m_Canceled = true;
            PostMessageW(Host, EndMenuMessage, 0, 0);
        }

    private:
        rt::ComPtr<wfc::IVector<wup::IUICommand *>> m_Commands;
        HWND m_Owner = nullptr;
        bool m_Showing = false;
        bool m_Canceled = false;
    };

    void
    CancelMenu(
        _Inout_ MenuRun &Run)
    {
        Run.Menu->OnCancel(Run.Host);
    }

    /* Track flags and anchor for a placement around the selection, in screen pixels */
    UINT
    PlaceMenu(
        _In_ const MenuRun &Run,
        _Out_ RECT &Exclude,
        _Out_ POINT &Anchor)
    {
        UINT Dpi = GetDpiForWindow(Run.Owner);
        if (!Dpi)
            Dpi = USER_DEFAULT_SCREEN_DPI;
        const float Scale = (float)Dpi / USER_DEFAULT_SCREEN_DPI;

        POINT Corners[2] = {
            { (LONG)(Run.Selection.X * Scale), (LONG)(Run.Selection.Y * Scale) },
            { (LONG)((Run.Selection.X + Run.Selection.Width) * Scale), (LONG)((Run.Selection.Y + Run.Selection.Height) * Scale) },
        };
        ClientToScreen(Run.Owner, &Corners[0]);
        ClientToScreen(Run.Owner, &Corners[1]);
        SetRect(&Exclude, Corners[0].x, Corners[0].y, Corners[1].x, Corners[1].y);

        const LONG CenterX = (Exclude.left + Exclude.right) / 2;
        const LONG CenterY = (Exclude.top + Exclude.bottom) / 2;
        switch (Run.Placement)
        {
            case wup::Placement_Below:
                Anchor = { CenterX, Exclude.bottom };
                return TPM_CENTERALIGN | TPM_TOPALIGN | TPM_VERTICAL;
            case wup::Placement_Left:
                Anchor = { Exclude.left, CenterY };
                return TPM_RIGHTALIGN | TPM_VCENTERALIGN | TPM_HORIZONTAL;
            case wup::Placement_Right:
                Anchor = { Exclude.right, CenterY };
                return TPM_LEFTALIGN | TPM_VCENTERALIGN | TPM_HORIZONTAL;
            case wup::Placement_Default:
            case wup::Placement_Above:
            default:
                Anchor = { CenterX, Exclude.top };
                return TPM_CENTERALIGN | TPM_BOTTOMALIGN | TPM_VERTICAL;
        }
    }

    /* Runs the menu loop; gives back the picked command, or none when the menu was dismissed */
    HRESULT
    TrackMenu(
        _In_ const MenuRun &Run,
        _Out_ rt::ComPtr<wup::IUICommand> &Chosen)
    {
        PopCommandList List;
        TPMPARAMS Params = { sizeof(Params) };
        POINT Anchor;

        HRESULT Status = PopSnapshotCommands(Run.Commands.Get(), List);
        if (FAILED(Status) || List.empty())
            return Status;

        HMENU Menu = CreatePopupMenu();
        if (!Menu)
            return HRESULT_FROM_WIN32(GetLastError());
        try
        {
            for (size_t Index = 0; Index < List.size(); Index++)
            {
                if (PopIsSeparator(List[Index].Get()))
                {
                    AppendMenuW(Menu, MF_SEPARATOR, 0, nullptr);
                    continue;
                }
                rt::String Label;
                if (List[Index])
                    List[Index]->get_Label(Label.Put());
                AppendMenuW(Menu, MF_STRING, Index + 1, MenuText(Label.View()).c_str());
            }
        }
        catch (...)
        {
            DestroyMenu(Menu);
            return E_OUTOFMEMORY;
        }

        const UINT Flags = PlaceMenu(Run, Params.rcExclude, Anchor) | TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON;
        const LONG PreviousMode = AppDarkAllowForModal();
        const UINT Picked = (UINT)TrackPopupMenuEx(Menu, Flags, Anchor.x, Anchor.y, Run.Owner, &Params);
        AppDarkRestoreAppMode(PreviousMode);
        DestroyMenu(Menu);
        SwallowClosingKeyUp();

        if (Picked && Picked <= List.size())
            Chosen = List[Picked - 1];
        return S_OK;
    }

    /* The picked command's handler runs before the operation completes, as in Windows */
    void
    RunMenu(
        _Inout_ MenuRun &Run)
    {
        rt::ComPtr<wup::IUICommand> Chosen;
        HRESULT Status = S_OK;

        if (!Run.Menu->Canceled())
            Status = TrackMenu(Run, Chosen);
        if (FAILED(Status))
            PopOriginate(Status, IDS_POP_MENU_FAILED);

        const bool Canceled = Run.Menu->Canceled();
        Run.Menu->EndShow();
        if (Canceled)
        {
            Run.Operation->ReportCanceled();
        }
        else if (FAILED(Status))
        {
            Run.Operation->Fail(Status);
        }
        else
        {
            if (Chosen)
                PopInvokeCommand(Chosen.Get());
            Run.Operation->Complete(Chosen.Get());
        }
    }

    LRESULT
    CALLBACK
    HostWindowProc(
        _In_ HWND Window,
        _In_ UINT Message,
        _In_ WPARAM wParam,
        _In_ LPARAM lParam)
    {
        switch (Message)
        {
            case RunMenuMessage:
            {
                std::shared_ptr<MenuRun> *Handed = reinterpret_cast<std::shared_ptr<MenuRun> *>(lParam);
                std::shared_ptr<MenuRun> Run = std::move(*Handed);
                delete Handed;
                RunMenu(*Run);
                DestroyWindow(Window);
                return 0;
            }
            case EndMenuMessage:
                EndMenu();
                return 0;
        }
        return DefWindowProcW(Window, Message, wParam, lParam);
    }

    INIT_ONCE RegisterOnce = INIT_ONCE_STATIC_INIT;
    ATOM HostClass;

    BOOL
    CALLBACK
    RegisterHostClass(
        _Inout_ PINIT_ONCE Once,
        _Inout_opt_ PVOID Parameter,
        _Outptr_opt_result_maybenull_ PVOID *Context)
    {
        WNDCLASSEXW Class = {};

        UNREFERENCED_PARAMETER(Once);
        UNREFERENCED_PARAMETER(Parameter);
        UNREFERENCED_PARAMETER(Context);

        Class.cbSize = sizeof(Class);
        Class.lpfnWndProc = HostWindowProc;
        Class.hInstance = PopInstance;
        Class.lpszClassName = HostClassName;
        HostClass = RegisterClassExW(&Class);
        return TRUE;
    }

    /* A message only window on the caller's thread that runs the menu and takes the cancel request */
    HWND
    CreateHostWindow(VOID)
    {
        InitOnceExecuteOnce(&RegisterOnce, RegisterHostClass, nullptr, nullptr);
        if (!HostClass)
            return nullptr;
        return CreateWindowExW(0, HostClassName, nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, PopInstance, nullptr);
    }

    /*
     * The menu belongs to the window of the calling thread, and its loop runs on that thread once
     * the caller returns to its message loop, so ShowAsync itself never blocks.
     */
    STDMETHODIMP
    PopupMenu::ShowAsyncWithRectAndPlacement(
        _In_ wf::Rect Selection,
        _In_ wup::Placement Placement,
        _COM_Outptr_ wf::IAsyncOperation<wup::IUICommand *> **Operation)
    {
        std::shared_ptr<MenuRun> Run;

        if (!Operation)
            return E_POINTER;
        *Operation = nullptr;

        HWND Owner = m_Owner ? m_Owner : PopCoreWindowForThread();
        if (!Owner || !IsWindow(Owner) || GetWindowThreadProcessId(Owner, nullptr) != GetCurrentThreadId())
            return PopOriginate(HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE), IDS_POP_MENU_NO_WINDOW);

        try
        {
            Run = std::make_shared<MenuRun>();
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        Run->Menu = this;
        Run->Commands = m_Commands;
        Run->Owner = Owner;
        Run->Selection = Selection;
        Run->Placement = Placement;

        HRESULT Status = BeginShow();
        if (FAILED(Status))
            return Status;

        Run->Host = CreateHostWindow();
        Run->Operation = rt::Make<PopCommandOperation>();
        rt::ComPtr<PopCancelHook<MenuRun>> Hook = rt::Make<PopCancelHook<MenuRun>>(CancelMenu, Run);
        std::shared_ptr<MenuRun> *Handed = new (std::nothrow) std::shared_ptr<MenuRun>(Run);
        if (!Run->Host || !Run->Operation || !Hook || !Handed)
        {
            Status = Run->Host ? E_OUTOFMEMORY : HRESULT_FROM_WIN32(GetLastError());
            if (Run->Host)
                DestroyWindow(Run->Host);
            delete Handed;
            EndShow();
            return FAILED(Status) ? Status : E_FAIL;
        }
        Run->Operation->SetInner(Hook->Identity());

        if (!PostMessageW(Run->Host, RunMenuMessage, 0, reinterpret_cast<LPARAM>(Handed)))
        {
            Status = HRESULT_FROM_WIN32(GetLastError());
            DestroyWindow(Run->Host);
            delete Handed;
            EndShow();
            return Status;
        }
        *Operation = Run->Operation.Get();
        (*Operation)->AddRef();
        return S_OK;
    }

    class PopupMenuFactory final : public rt::ActivationFactory<PopupMenuFactory>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Popups.PopupMenu"; }

        STDMETHODIMP
        ActivateInstance(
            _COM_Outptr_ IInspectable **Instance) override
        {
            if (!Instance)
                return E_POINTER;
            *Instance = nullptr;

            rt::ComPtr<PopupMenu> Created = rt::Make<PopupMenu>();
            if (!Created)
                return E_OUTOFMEMORY;
            const HRESULT Status = Created->Initialize();
            if (FAILED(Status))
                return Status;
            *Instance = Created->Identity();
            Created.Detach();
            return S_OK;
        }
    };
}

HRESULT
PopCreatePopupMenuFactory(
    _COM_Outptr_ IActivationFactory **Factory)
{
    return rt::CreateFactory<PopupMenuFactory>(Factory);
}
