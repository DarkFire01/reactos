/*
 * PROJECT:     ReactOS Application Activation Manager
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     uwplaunch, starts a packaged application from the command line
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#define WIN32_LEAN_AND_MEAN
#include <windef.h>
#include <winbase.h>
#include <objbase.h>
#include <shobjidl.h>
#include <stdio.h>
#include <wchar.h>

namespace
{
    /* Skips one command line argument the way CommandLineToArgvW splits them */
    PCWSTR
    SkipArgument(
        _In_ PCWSTR Line)
    {
        bool Quoted = false;

        while (*Line == L' ' || *Line == L'\t')
            Line++;
        for (; *Line; Line++)
        {
            if (*Line == L'"')
                Quoted = !Quoted;
            else if (!Quoted && (*Line == L' ' || *Line == L'\t'))
                break;
        }
        while (*Line == L' ' || *Line == L'\t')
            Line++;
        return Line;
    }
}

int
wmain(
    _In_ int argc,
    _In_reads_(argc) wchar_t **argv)
{
    IApplicationActivationManager *Manager = nullptr;
    PCWSTR Arguments;
    DWORD ProcessId = 0;
    HRESULT Status;

    if (argc < 2 || !wcscmp(argv[1], L"/?") || !wcscmp(argv[1], L"-?"))
    {
        fwprintf(stderr, L"Usage: uwplaunch <AUMID> [arguments]\n"
                         L"Starts a packaged application; everything after the AUMID is passed to it as its launch arguments.\n");
        return 1;
    }

    /* The application gets the rest of the command line as typed, quotes included */
    Arguments = SkipArgument(SkipArgument(GetCommandLineW()));

    Status = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(Status))
    {
        fwprintf(stderr, L"uwplaunch: COM initialization failed with 0x%08lx\n", Status);
        return 1;
    }

    Status = CoCreateInstance(CLSID_ApplicationActivationManager, nullptr, CLSCTX_INPROC_SERVER, IID_IApplicationActivationManager,
                              reinterpret_cast<void **>(&Manager));
    if (SUCCEEDED(Status))
    {
        Status = Manager->ActivateApplication(argv[1], *Arguments ? Arguments : nullptr, AO_NONE, &ProcessId);
        Manager->Release();
    }
    CoUninitialize();

    if (FAILED(Status))
    {
        fwprintf(stderr, L"uwplaunch: %ls failed to start (0x%08lx)\n", argv[1], Status);
        return 1;
    }
    wprintf(L"%ls started, process %lu\n", argv[1], ProcessId);
    return 0;
}
