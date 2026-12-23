/*
 * PROJECT:     ReactOS Input Service
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Key event processor: owner of the text input server and of the software keyboard state
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "inputservice.hpp"

namespace
{
    /*
     * Windows keeps the keyboard request in the text input state the touch keyboard app watches. Here the
     * request goes to the keyboard host window, which is started when the first show finds none.
     */
    class IsvProcessor final : public ITisServerOwner
    {
    public:
        ~IsvProcessor()
        {
            if (m_HostProcess)
                CloseHandle(m_HostProcess);
        }

        /* IUnknown */
        STDMETHODIMP
        QueryInterface(
            _In_ REFIID Iid,
            _Outptr_ void **Object) override
        {
            if (!Object)
                return E_POINTER;
            if (IsEqualIID(Iid, __uuidof(IUnknown)) || IsEqualIID(Iid, __uuidof(ITisServerOwner)))
            {
                *Object = static_cast<ITisServerOwner *>(this);
                AddRef();
                return S_OK;
            }
            *Object = nullptr;
            return E_NOINTERFACE;
        }

        STDMETHODIMP_(ULONG)
        AddRef() override
        {
            return static_cast<ULONG>(InterlockedIncrement(&m_References));
        }

        STDMETHODIMP_(ULONG)
        Release() override
        {
            const LONG Remaining = InterlockedDecrement(&m_References);

            if (!Remaining)
                delete this;
            return static_cast<ULONG>(Remaining);
        }

        /*
         * Every request reaches the keyboard with its kind. Only the default kind moves the software
         * keyboard deployment, which is what the caller learns back.
         */
        STDMETHODIMP
        RequestSoftwareKeyboardVisibilityChange(
            _In_ BOOLEAN Show,
            _In_ ULONG Kind,
            _Out_ BOOLEAN *Deployed) override
        {
            if (!Deployed)
                return E_INVALIDARG;

            m_RequestedKind = Kind;
            if (Show)
            {
                NotifyInputPaneTryShow();
            }
            else
            {
                m_ShowPending = FALSE;
                NotifyInputPaneTryHide();
            }

            if (!Kind && m_KeyboardDeployed != Show)
                ChangeSipVisibility(Show);

            *Deployed = m_KeyboardDeployed && !m_SipDisabled;
            return S_OK;
        }

    private:
        HWND
        FindHost(VOID)
        {
            return FindWindowW(TIS_HOST_WINDOW_CLASS, nullptr);
        }

        /* A host still starting up gets a moment to create its window */
        BOOLEAN
        HostStarting(VOID)
        {
            if (!m_HostProcess)
                return FALSE;
            if (WaitForSingleObject(m_HostProcess, 0) != WAIT_TIMEOUT)
            {
                CloseHandle(m_HostProcess);
                m_HostProcess = nullptr;
                return FALSE;
            }
            WaitForInputIdle(m_HostProcess, 3000);
            return TRUE;
        }

        /* The host shows right away with the kind it is started with */
        VOID
        StartHost(
            _In_ ULONG Kind)
        {
            WCHAR Image[MAX_PATH];
            WCHAR CommandLine[MAX_PATH + 32];
            STARTUPINFOW Startup = {};
            PROCESS_INFORMATION Process = {};
            UINT Length;

            Length = GetSystemDirectoryW(Image, ARRAYSIZE(Image));
            if (!Length || Length >= ARRAYSIZE(Image))
                return;
            if (FAILED(StringCchCatW(Image, ARRAYSIZE(Image), L"\\" TIS_HOST_IMAGE_NAME)))
                return;
            if (FAILED(StringCchPrintfW(CommandLine, ARRAYSIZE(CommandLine), L"\"%s\" -ShowKind:%lu", Image, Kind)))
                return;

            Startup.cb = sizeof(Startup);
            if (!CreateProcessW(Image, CommandLine, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &Startup, &Process))
                return;
            CloseHandle(Process.hThread);
            m_HostProcess = Process.hProcess;
        }

        VOID
        NotifyHost(
            _In_ ULONG Action)
        {
            HWND Host = FindHost();

            if (!Host && HostStarting())
                Host = FindHost();
            if (Host)
            {
                PostMessageW(Host, TisHostRequestMessage, Action, m_RequestedKind);
                return;
            }
            if (Action == TisActionShow && !m_HostProcess)
                StartHost(m_RequestedKind);
        }

        VOID
        NotifyInputPaneTryShow(VOID)
        {
            m_ShowPending = TRUE;
            NotifyHost(TisActionShow);
        }

        VOID
        NotifyInputPaneTryHide(VOID)
        {
            NotifyHost(TisActionHide);
        }

        VOID
        ChangeSipVisibility(
            _In_ BOOLEAN Show)
        {
            if (Show == m_SipVisible && Show)
                return;
            m_SipVisible = Show;
            NotifySoftwareKeyboardDeployChange(Show);
        }

        VOID
        NotifySoftwareKeyboardDeployChange(
            _In_ BOOLEAN Deployed)
        {
            m_KeyboardDeployed = Deployed;
        }

        LONG m_References = 1;
        ULONG m_RequestedKind = 0;
        BOOLEAN m_ShowPending = FALSE;
        BOOLEAN m_SipVisible = FALSE;
        BOOLEAN m_KeyboardDeployed = FALSE;
        BOOLEAN m_SipDisabled = FALSE;
        HANDLE m_HostProcess = nullptr;
    };

    /* The framework comes from the system directory only, like the LOAD_LIBRARY_SEARCH_SYSTEM32 load Windows does */
    HMODULE
    IsvLoadFramework(VOID)
    {
        WCHAR Path[MAX_PATH];
        UINT Length;

        Length = GetSystemDirectoryW(Path, ARRAYSIZE(Path));
        if (!Length || Length >= ARRAYSIZE(Path))
            return nullptr;
        if (FAILED(StringCchCatW(Path, ARRAYSIZE(Path), L"\\TextInputFramework.dll")))
            return nullptr;
        return LoadLibraryW(Path);
    }
}

DWORD
WINAPI
IsvProcessorThread(
    _In_ PVOID Parameter)
{
    ISV_PROCESSOR_START *Start = static_cast<ISV_PROCESSOR_START *>(Parameter);
    PFN_TEXT_INPUT_SERVER_CREATE ServerCreate;
    ITisServer *Server = nullptr;
    IsvProcessor *Processor;
    HMODULE Framework;
    MSG Message;
    HRESULT Status;

    /* The server window and the stop request both need the queue */
    PeekMessageW(&Message, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
    const HRESULT ComStatus = CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    Processor = new (std::nothrow) IsvProcessor();
    Framework = IsvLoadFramework();
    ServerCreate = Framework ? reinterpret_cast<PFN_TEXT_INPUT_SERVER_CREATE>(GetProcAddress(Framework, "TextInputServerCreate")) : nullptr;
    if (!Processor)
        Status = E_OUTOFMEMORY;
    else if (!ServerCreate)
        Status = HRESULT_FROM_WIN32(GetLastError() ? GetLastError() : ERROR_PROC_NOT_FOUND);
    else
        Status = ServerCreate(nullptr, Processor, nullptr, FALSE, &Server);

    /* The start block lives on the stack of InitializeService, which returns once Ready is set */
    Start->Status = Status;
    SetEvent(Start->Ready);

    if (SUCCEEDED(Status))
    {
        while (GetMessageW(&Message, nullptr, 0, 0) > 0)
        {
            TranslateMessage(&Message);
            DispatchMessageW(&Message);
        }
        Server->Disconnect();
        Server->Release();
    }

    if (Processor)
        Processor->Release();
    if (Framework)
        FreeLibrary(Framework);
    if (SUCCEEDED(ComStatus))
        CoUninitialize();
    return 0;
}

BOOLEAN
IsvStopProcessor(
    _In_ DWORD ThreadId)
{
    return ThreadId && PostThreadMessageW(ThreadId, WM_QUIT, 0, 0);
}
