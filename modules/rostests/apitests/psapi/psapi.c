/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPLv2+ - See COPYING in the top level directory
 * PURPOSE:         Process and driver image name tests
 * PROGRAMMER:      Pierre Schweitzer
 */

#include <apitest.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <stdio.h>

static
VOID
CheckImageName(
    _In_ HANDLE Process,
    _In_z_ PCWSTR Path)
{
    WCHAR Buffer[MAX_PATH];
    DWORD Length = lstrlenW(Path);
    DWORD Sizes[] = { 1, 6, Length, ARRAYSIZE(Buffer) };
    DWORD Index, Count, Expected;

    for (Index = 0; Index < ARRAYSIZE(Sizes); Index++)
    {
        Expected = min(Length, Sizes[Index] - 1);
        FillMemory(Buffer, sizeof(Buffer), 0xCC);
        Count = GetModuleFileNameExW(Process, NULL, Buffer, Sizes[Index]);
        ok(Count == Expected, "Size %lu returned %lu, expected %lu\n", Sizes[Index], Count, Expected);
        ok(Buffer[Expected] == 0, "Missing terminator for size %lu\n", Sizes[Index]);
        ok(!wcsncmp(Buffer, Path, Expected), "Wrong path for size %lu\n", Sizes[Index]);
    }
}

START_TEST(GetModuleFileNameEx)
{
    WCHAR Path[MAX_PATH];
    WCHAR Command[] = L"cmd.exe /d /c exit 0";
    STARTUPINFOW Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Child;
    HANDLE Limited;
    DWORD Length;

    Length = GetSystemDirectoryW(Path, ARRAYSIZE(Path));
    if (!Length || Length + ARRAYSIZE(L"\\cmd.exe") > ARRAYSIZE(Path))
    {
        skip("Cannot construct the path to cmd.exe\n");
        return;
    }

    lstrcatW(Path, L"\\cmd.exe");
    if (!CreateProcessW(Path, Command, NULL, NULL, FALSE, CREATE_SUSPENDED | CREATE_NO_WINDOW,
                        NULL, NULL, &Startup, &Child))
    {
        skip("Cannot create a suspended process, error %lu\n", GetLastError());
        return;
    }

    CheckImageName(Child.hProcess, Path);
    if (DuplicateHandle(GetCurrentProcess(), Child.hProcess, GetCurrentProcess(), &Limited,
                        PROCESS_QUERY_LIMITED_INFORMATION, FALSE, 0))
    {
        CheckImageName(Limited, Path);
        CloseHandle(Limited);
    }
    else
    {
        ok(0, "DuplicateHandle failed, error %lu\n", GetLastError());
    }

    ResumeThread(Child.hThread);
    CloseHandle(Child.hThread);
    CloseHandle(Child.hProcess);
}

typedef struct
{
    LPVOID ImageBase;
    CHAR Path[255];
    DWORD Len;
} TEST_MODULE_INFO;

static LPVOID IntGetImageBase(LPCSTR Image)
{
    HANDLE Snap;
    MODULEENTRY32 Module;

    Snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, 0);
    if (Snap == INVALID_HANDLE_VALUE)
    {
        return NULL;
    }

    Module.dwSize = sizeof(MODULEENTRY32);
    if(!Module32First(Snap, &Module))
    {
        CloseHandle(Snap);
        return NULL;
    }

    do
    {
        if (lstrcmpiA(Module.szExePath, Image) == 0)
        {
            CloseHandle(Snap);
            return (LPVOID)Module.modBaseAddr;
        }
    } while(Module32Next(Snap, &Module));

    CloseHandle(Snap);
    return NULL;
}

static BOOLEAN IntGetModuleInformation(LPCSTR Module, BOOLEAN IsDriver, BOOLEAN IsProcMod, BOOLEAN BaseName, TEST_MODULE_INFO * Info)
{
    CHAR System[255];
    UINT Len;

    memset(Info, 0, sizeof(TEST_MODULE_INFO));

    /* Get system path */
    Len = GetSystemWindowsDirectory(System, 255);
    if (Len > 255 || Len == 0)
    {
        printf("GetSystemWindowsDirectory failed\n");
        return FALSE;
    }

    /* Make path to module */
    strcat(System, "\\system32\\");
    if (IsDriver) strcat(System, "drivers\\");
    strcat(System, Module);

    /* Get base address */
    if (IsProcMod)
    {
        Info->ImageBase = IntGetImageBase(System);
        if (!Info->ImageBase)
        {
            printf("IntGetImageBase failed\n");
            return FALSE;
        }
    }
    else
    {
        /* FIXME */
        printf("Not supported yet!\n");
        return FALSE;
    }

    if (BaseName)
    {
        strcpy(Info->Path, Module);
        Info->Len = lstrlenA(Info->Path);
    }
    else
    {
        /* Skip disk */
        strcpy(Info->Path, System + 2);
        Info->Len = lstrlenA(Info->Path);
    }

    return TRUE;
}

START_TEST(GetDeviceDriverFileName)
{
    DWORD Len;
    CHAR FileName[255];
    TEST_MODULE_INFO ModInfo;

    SetLastError(0xDEADBEEF);
    Len = GetDeviceDriverFileNameA(0, FileName, 255);
    ok(Len == 0, "Len: %lu\n", Len);
    ok(GetLastError() == ERROR_INVALID_HANDLE, "Error: %lx\n", GetLastError());

    if (IntGetModuleInformation("ntdll.dll", FALSE, TRUE, FALSE, &ModInfo))
    {
        SetLastError(0xDEADBEEF);
        Len = GetDeviceDriverFileNameA(ModInfo.ImageBase, FileName, 255);
        ok(Len == ModInfo.Len, "Len: %lu\n", Len);
        ok(GetLastError() == 0xDEADBEEF, "Error: %lx\n", GetLastError());
        ok(lstrcmpiA(ModInfo.Path, FileName) == 0, "File name: %s\n", FileName);

        /* Test with too small buffer */
        SetLastError(0xDEADBEEF);
        ModInfo.Len--;
        ModInfo.Path[ModInfo.Len] = 0;
        FileName[ModInfo.Len] = 0;
        Len = GetDeviceDriverFileNameA(ModInfo.ImageBase, FileName, ModInfo.Len);
        ok(Len == ModInfo.Len, "Len: %lu\n", Len);
        ok(GetLastError() == 0xDEADBEEF, "Error: %lx\n", GetLastError());
        ok(lstrcmpiA(ModInfo.Path, FileName) == 0, "File name: %s\n", FileName);
    }
    else
    {
        skip("Couldn't find info about ntdll.dll\n");
    }

    if (IntGetModuleInformation("msvcrt.dll", FALSE, TRUE, FALSE, &ModInfo))
    {
        SetLastError(0xDEADBEEF);
        Len = GetDeviceDriverFileNameA(ModInfo.ImageBase, FileName, 255);
        ok(Len == 0, "Len: %lu\n", Len);
        ok(GetLastError() == ERROR_INVALID_HANDLE, "Error: %lx\n", GetLastError());
    }
    else
    {
        skip("Couldn't find info about msvcrt.dll\n");
    }

    if (IntGetModuleInformation("psapi.dll", FALSE, TRUE, FALSE, &ModInfo))
    {
        SetLastError(0xDEADBEEF);
        Len = GetDeviceDriverFileNameA(ModInfo.ImageBase, FileName, 255);
        ok(Len == 0, "Len: %lu\n", Len);
        ok(GetLastError() == ERROR_INVALID_HANDLE, "Error: %lx\n", GetLastError());
    }
    else
    {
        skip("Couldn't find info about psapi.dll\n");
    }
}

START_TEST(GetDeviceDriverBaseName)
{
    DWORD Len;
    CHAR FileName[255];
    TEST_MODULE_INFO ModInfo;

    SetLastError(0xDEADBEEF);
    Len = GetDeviceDriverBaseNameA(0, FileName, 255);
    ok(Len == 0, "Len: %lu\n", Len);
    ok(GetLastError() == ERROR_INVALID_HANDLE, "Error: %lx\n", GetLastError());

    if (IntGetModuleInformation("ntdll.dll", FALSE, TRUE, TRUE, &ModInfo))
    {
        SetLastError(0xDEADBEEF);
        Len = GetDeviceDriverBaseNameA(ModInfo.ImageBase, FileName, 255);
        ok(Len == ModInfo.Len, "Len: %lu\n", Len);
        ok(GetLastError() == 0xDEADBEEF, "Error: %lx\n", GetLastError());
        ok(lstrcmpiA(ModInfo.Path, FileName) == 0, "File name: %s\n", FileName);

        /* Test with too small buffer */
        SetLastError(0xDEADBEEF);
        ModInfo.Len--;
        ModInfo.Path[ModInfo.Len] = 0;
        FileName[ModInfo.Len] = 0;
        Len = GetDeviceDriverBaseNameA(ModInfo.ImageBase, FileName, ModInfo.Len);
        ok(Len == ModInfo.Len, "Len: %lu\n", Len);
        ok(GetLastError() == 0xDEADBEEF, "Error: %lx\n", GetLastError());
        ok(lstrcmpiA(ModInfo.Path, FileName) == 0, "File name: %s\n", FileName);
    }
    else
    {
        skip("Couldn't find info about ntdll.dll\n");
    }

    if (IntGetModuleInformation("msvcrt.dll", FALSE, TRUE, TRUE, &ModInfo))
    {
        SetLastError(0xDEADBEEF);
        Len = GetDeviceDriverBaseNameA(ModInfo.ImageBase, FileName, 255);
        ok(Len == 0, "Len: %lu\n", Len);
        ok(GetLastError() == ERROR_INVALID_HANDLE, "Error: %lx\n", GetLastError());
    }
    else
    {
        skip("Couldn't find info about msvcrt.dll\n");
    }

    if (IntGetModuleInformation("psapi.dll", FALSE, TRUE, TRUE, &ModInfo))
    {
        SetLastError(0xDEADBEEF);
        Len = GetDeviceDriverBaseNameA(ModInfo.ImageBase, FileName, 255);
        ok(Len == 0, "Len: %lu\n", Len);
        ok(GetLastError() == ERROR_INVALID_HANDLE, "Error: %lx\n", GetLastError());
    }
    else
    {
        skip("Couldn't find info about psapi.dll\n");
    }
}
