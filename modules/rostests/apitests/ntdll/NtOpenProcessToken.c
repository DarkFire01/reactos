/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         LGPLv2.1+ - See COPYING.LIB in the top level directory
 * PURPOSE:         Test for NtOpenProcessToken[Ex]
 * PROGRAMMER:      Thomas Faber <thomas.faber@reactos.org>
 */

#include "precomp.h"

static
VOID
CheckProcessAccess(
    _In_ ACCESS_MASK Access,
    _In_ NTSTATUS Expected)
{
    HANDLE Process, Token;
    NTSTATUS Status;

    Status = NtDuplicateObject(NtCurrentProcess(), NtCurrentProcess(), NtCurrentProcess(),
                               &Process, Access, 0, 0);
    ok(Status == STATUS_SUCCESS, "Duplicate with access %lx returned %lx\n", Access, Status);
    if (!NT_SUCCESS(Status))
        return;

    Status = NtOpenProcessToken(Process, TOKEN_QUERY, &Token);
    ok(Status == Expected, "Process access %lx returned %lx, expected %lx\n", Access, Status, Expected);
    if (NT_SUCCESS(Status))
        NtClose(Token);
    NtClose(Process);
}

START_TEST(NtOpenProcessToken)
{
    NTSTATUS Status;
    HANDLE TokenHandle;

    CheckProcessAccess(PROCESS_QUERY_INFORMATION, STATUS_SUCCESS);
    CheckProcessAccess(PROCESS_QUERY_LIMITED_INFORMATION, STATUS_SUCCESS);
    CheckProcessAccess(SYNCHRONIZE, STATUS_ACCESS_DENIED);

    Status = NtOpenProcessToken(NtCurrentProcess(),
                                TOKEN_READ,
                                &TokenHandle);
    ok(Status == STATUS_SUCCESS, "Status = %lx\n", Status);
    if (NT_SUCCESS(Status))
    {
        ok((LONG_PTR)TokenHandle > 0, "TokenHandle = %p\n", TokenHandle);
        Status = NtClose(TokenHandle);
        ok(Status == STATUS_SUCCESS, "Status = %lx\n", Status);
    }

    Status = NtOpenProcessTokenEx(NtCurrentProcess(),
                                  TOKEN_READ,
                                  0,
                                  &TokenHandle);
    ok(Status == STATUS_SUCCESS, "Status = %lx\n", Status);
    if (NT_SUCCESS(Status))
    {
        ok((LONG_PTR)TokenHandle > 0, "TokenHandle = %p\n", TokenHandle);
        Status = NtClose(TokenHandle);
        ok(Status == STATUS_SUCCESS, "Status = %lx\n", Status);
    }

    Status = NtOpenProcessTokenEx(NtCurrentProcess(),
                                  TOKEN_READ,
                                  OBJ_KERNEL_HANDLE,
                                  &TokenHandle);
    ok(Status == STATUS_SUCCESS, "Status = %lx\n", Status);
    if (NT_SUCCESS(Status))
    {
        ok((LONG_PTR)TokenHandle > 0, "TokenHandle = %p\n", TokenHandle);
        Status = NtClose(TokenHandle);
        ok(Status == STATUS_SUCCESS, "Status = %lx\n", Status);
    }
}
