/*
 * PROJECT:         ReactOS kernel-mode tests
 * LICENSE:         GPLv2+ - See COPYING in the top level directory
 * PURPOSE:         Kernel-Mode Test Suite Reparse points test user-mode part
 * PROGRAMMER:      Pierre Schweitzer <pierre@reactos.org>
 */

#include <kmt_test.h>
#include "IoCreateFile.h"

static CHAR MountedPointFileName[] = "\\Device\\Kmtest-IoCreateFile\\MountedPoint";
static CHAR SymlinkedFileName[] = "\\Device\\Kmtest-IoCreateFile\\Symlinked";
static CHAR NonSymlinkedFileName[] = "\\Device\\Kmtest-IoCreateFile\\NonSymlinked";

static
VOID
TestCreateFileQos(VOID)
{
    static const struct
    {
        DWORD Flags;
        SECURITY_IMPERSONATION_LEVEL Level;
        BOOLEAN Dynamic;
        BOOLEAN EffectiveOnly;
    } Cases[] =
    {
        {0, SecurityImpersonation, TRUE, TRUE},
        {SECURITY_IDENTIFICATION, SecurityImpersonation, TRUE, TRUE},
        {SECURITY_SQOS_PRESENT, SecurityAnonymous, FALSE, FALSE},
        {SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, SecurityIdentification, FALSE, FALSE},
        {SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION | SECURITY_CONTEXT_TRACKING,
         SecurityIdentification, TRUE, FALSE},
        {SECURITY_SQOS_PRESENT | SECURITY_IMPERSONATION | SECURITY_EFFECTIVE_ONLY,
         SecurityImpersonation, FALSE, TRUE},
        {SECURITY_SQOS_PRESENT | SECURITY_DELEGATION | SECURITY_CONTEXT_TRACKING | SECURITY_EFFECTIVE_ONLY,
         SecurityDelegation, TRUE, TRUE}
    };
    DWORD Index;

    for (Index = 0; Index < ARRAYSIZE(Cases); Index++)
    {
        SECURITY_QUALITY_OF_SERVICE Qos;
        DWORD Size = sizeof(Qos);
        DWORD Error;
        HANDLE File;

        File = CreateFileW(L"\\\\.\\Global\\GLOBALROOT\\Device\\Kmtest-IoCreateFile\\Qos",
                           GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | Cases[Index].Flags, NULL);
        ok(File != INVALID_HANDLE_VALUE, "Flags %#lx, error %lu\n", Cases[Index].Flags, GetLastError());
        if (File == INVALID_HANDLE_VALUE)
            continue;

        Error = KmtSendBufferToDriver(IOCTL_QUERY_CREATE_QOS, &Qos, 0, &Size);
        CloseHandle(File);
        ok_eq_int(Error, ERROR_SUCCESS);
        ok_eq_ulong(Size, sizeof(Qos));
        if (Error || Size != sizeof(Qos))
            continue;

        ok_eq_ulong(Qos.Length, sizeof(Qos));
        ok_eq_int(Qos.ImpersonationLevel, Cases[Index].Level);
        ok_eq_int(Qos.ContextTrackingMode, Cases[Index].Dynamic);
        ok_eq_int(Qos.EffectiveOnly, Cases[Index].EffectiveOnly);
    }
}

START_TEST(IoCreateFile)
{
    DWORD Error;

    KmtRunKernelTest("IoCreateFile");

    Error = KmtLoadAndOpenDriver(L"IoCreateFile", FALSE);
    ok_eq_int(Error, ERROR_SUCCESS);
    if (Error)
        return;

    TestCreateFileQos();

    Error = KmtSendStringToDriver(IOCTL_CALL_CREATE, NonSymlinkedFileName);
    ok(Error == ERROR_SUCCESS, "Expected ERROR_SUCCESS, got %lx\n", Error);
    Error = KmtSendStringToDriver(IOCTL_CALL_CREATE, SymlinkedFileName);
    ok(Error == ERROR_CANT_ACCESS_FILE, "Expected ERROR_CANT_ACCESS_FILE, got %lx\n", Error); /* FIXME */
    Error = KmtSendStringToDriver(IOCTL_CALL_CREATE, MountedPointFileName);
    ok(Error == ERROR_SUCCESS, "Expected ERROR_SUCCESS, got %lx\n", Error);

    Error = KmtSendToDriver(IOCTL_DISABLE_SYMLINK);
    ok(Error == ERROR_SUCCESS, "Expected ERROR_SUCCESS, got %lx\n", Error);

    Error = KmtSendStringToDriver(IOCTL_CALL_CREATE, NonSymlinkedFileName);
    ok(Error == ERROR_SUCCESS, "Expected ERROR_SUCCESS, got %lx\n", Error);
    Error = KmtSendStringToDriver(IOCTL_CALL_CREATE, SymlinkedFileName);
    ok(Error == ERROR_MR_MID_NOT_FOUND, "Expected ERROR_MR_MID_NOT_FOUND, got %lx\n", Error);
    Error = KmtSendStringToDriver(IOCTL_CALL_CREATE, MountedPointFileName);
    ok(Error == ERROR_SUCCESS, "Expected ERROR_SUCCESS, got %lx\n", Error);

    KmtCloseDriver();
    KmtUnloadDriver();
}
