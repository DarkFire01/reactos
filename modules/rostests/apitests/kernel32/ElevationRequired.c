/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test for CreateProcess refusing images that require elevation
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"
#include <winuser.h>

static const char RequireAdminManifest[] =
    "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
    "<assembly xmlns=\"urn:schemas-microsoft-com:asm.v1\" manifestVersion=\"1.0\">"
    "<trustInfo xmlns=\"urn:schemas-microsoft-com:asm.v3\">"
    "<security><requestedPrivileges>"
    "<requestedExecutionLevel level=\"requireAdministrator\" uiAccess=\"false\"/>"
    "</requestedPrivileges></security>"
    "</trustInfo>"
    "</assembly>";

typedef DWORD (WINAPI *PFN_CHECK_ELEVATION_ENABLED)(PBOOL);

static
BOOL
MakeRequireAdminImage(
    _Out_writes_(MAX_PATH) PWSTR ImagePath)
{
    WCHAR SelfPath[MAX_PATH];
    WCHAR TempPath[MAX_PATH];
    HANDLE Update;

    if (!GetModuleFileNameW(NULL, SelfPath, ARRAYSIZE(SelfPath)) ||
        !GetTempPathW(ARRAYSIZE(TempPath), TempPath) ||
        !GetTempFileNameW(TempPath, L"elv", 0, ImagePath))
    {
        return FALSE;
    }

    if (!CopyFileW(SelfPath, ImagePath, FALSE))
        return FALSE;

    Update = BeginUpdateResourceW(ImagePath, TRUE);
    if (!Update)
        return FALSE;

    if (!UpdateResourceW(Update,
                         MAKEINTRESOURCEW(24),
                         MAKEINTRESOURCEW(1),
                         MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL),
                         (PVOID)RequireAdminManifest,
                         sizeof(RequireAdminManifest) - 1))
    {
        EndUpdateResourceW(Update, TRUE);
        return FALSE;
    }

    return EndUpdateResourceW(Update, FALSE);
}

START_TEST(ElevationRequired)
{
    PFN_CHECK_ELEVATION_ENABLED pCheckElevationEnabled;
    STARTUPINFOW StartupInfo = { sizeof(StartupInfo) };
    PROCESS_INFORMATION ProcessInfo;
    TOKEN_ELEVATION_TYPE Type = TokenElevationTypeDefault;
    TOKEN_ELEVATION Elevation = { 0 };
    WCHAR ImagePath[MAX_PATH];
    BOOL Enabled = FALSE;
    BOOL MustElevate;
    HANDLE Token;
    DWORD Length;
    BOOL Created;

    pCheckElevationEnabled = (PFN_CHECK_ELEVATION_ENABLED)GetProcAddress(GetModuleHandleW(L"kernel32.dll"),
                                                                          "CheckElevationEnabled");
    if (!pCheckElevationEnabled)
    {
        skip("CheckElevationEnabled is missing\n");
        return;
    }

    ok_long(pCheckElevationEnabled(&Enabled), ERROR_SUCCESS);
    if (!Enabled)
    {
        skip("UAC is off\n");
        return;
    }

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
    {
        skip("OpenProcessToken failed %lu\n", GetLastError());
        return;
    }
    GetTokenInformation(Token, TokenElevationType, &Type, sizeof(Type), &Length);
    GetTokenInformation(Token, TokenElevation, &Elevation, sizeof(Elevation), &Length);
    CloseHandle(Token);

    /* Same decision as Windows: limited tokens and standard users must elevate */
    MustElevate = (Type == TokenElevationTypeLimited) ||
                  (Type == TokenElevationTypeDefault && !Elevation.TokenIsElevated);

    if (!MakeRequireAdminImage(ImagePath))
    {
        skip("Could not build the test image %lu\n", GetLastError());
        DeleteFileW(ImagePath);
        return;
    }

    SetLastError(0xdeadbeef);
    Created = CreateProcessW(ImagePath,
                             NULL,
                             NULL,
                             NULL,
                             FALSE,
                             CREATE_SUSPENDED,
                             NULL,
                             NULL,
                             &StartupInfo,
                             &ProcessInfo);
    if (MustElevate)
    {
        ok(!Created, "CreateProcessW started an image that requires elevation\n");
        ok_long(GetLastError(), ERROR_ELEVATION_REQUIRED);
    }
    else
    {
        ok(Created, "CreateProcessW failed %lu for an elevated caller\n", GetLastError());
    }

    if (Created)
    {
        TerminateProcess(ProcessInfo.hProcess, 0);
        WaitForSingleObject(ProcessInfo.hProcess, 5000);
        CloseHandle(ProcessInfo.hThread);
        CloseHandle(ProcessInfo.hProcess);
    }

    DeleteFileW(ImagePath);
}
