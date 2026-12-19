/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later
 * PURPOSE:     Check ACL inheritance on files copied by SetupAPI
 */

#include <apitest.h>
#include <winuser.h>
#include <winreg.h>
#include <winsvc.h>
#include <setupapi.h>
#include <strsafe.h>

static
BOOL
HasMarkerEntry(
    _In_ PCWSTR Path,
    _In_ PSID Sid)
{
    ULONG Buffer[256];
    PSECURITY_DESCRIPTOR Descriptor = (PSECURITY_DESCRIPTOR)Buffer;
    PACCESS_ALLOWED_ACE Ace;
    PACL Acl;
    BOOL Present, Defaulted;
    DWORD Length, Index;

    if (!GetFileSecurityW(Path, DACL_SECURITY_INFORMATION, Descriptor, sizeof(Buffer), &Length) ||
        !GetSecurityDescriptorDacl(Descriptor, &Present, &Acl, &Defaulted) || !Present || !Acl)
        return FALSE;

    for (Index = 0; Index < Acl->AceCount; Index++)
    {
        if (!GetAce(Acl, Index, (PVOID *)&Ace))
            return FALSE;
        if (Ace->Header.AceType == ACCESS_ALLOWED_ACE_TYPE &&
            !(Ace->Header.AceFlags & INHERIT_ONLY_ACE) &&
            Ace->Mask == FILE_READ_ATTRIBUTES && EqualSid(&Ace->SidStart, Sid))
            return TRUE;
    }
    return FALSE;
}

START_TEST(SetupInstallFile)
{
    WCHAR Temp[MAX_PATH], Source[MAX_PATH], Directory[MAX_PATH], Target[MAX_PATH];
    ULONG_PTR UserBuffer[32];
    PTOKEN_USER User = (PTOKEN_USER)UserBuffer;
    ULONG AclBuffer[64], SidBuffer[SECURITY_MAX_SID_SIZE / sizeof(ULONG)];
    PACL Acl = (PACL)AclBuffer;
    PSID Marker = (PSID)SidBuffer;
    SECURITY_DESCRIPTOR Descriptor;
    SECURITY_ATTRIBUTES Attributes = {sizeof(Attributes), &Descriptor, FALSE};
    DWORD Length = sizeof(SidBuffer);
    HANDLE Token;
    BOOL Result;

    if (!CreateWellKnownSid(WinBuiltinGuestsSid, NULL, Marker, &Length) ||
        !OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
    {
        skip("Cannot prepare SIDs, error %lu\n", GetLastError());
        return;
    }
    Result = GetTokenInformation(Token, TokenUser, User, sizeof(UserBuffer), &Length);
    CloseHandle(Token);
    if (!Result || !InitializeAcl(Acl, sizeof(AclBuffer), ACL_REVISION) ||
        !AddAccessAllowedAceEx(Acl, ACL_REVISION, OBJECT_INHERIT_ACE, FILE_ALL_ACCESS, User->User.Sid) ||
        !AddAccessAllowedAceEx(Acl, ACL_REVISION, OBJECT_INHERIT_ACE, FILE_READ_ATTRIBUTES, Marker) ||
        !InitializeSecurityDescriptor(&Descriptor, SECURITY_DESCRIPTOR_REVISION) ||
        !SetSecurityDescriptorDacl(&Descriptor, TRUE, Acl, FALSE) ||
        !SetSecurityDescriptorControl(&Descriptor, SE_DACL_PROTECTED, SE_DACL_PROTECTED))
    {
        skip("Cannot build test descriptor, error %lu\n", GetLastError());
        return;
    }

    Length = GetTempPathW(ARRAYSIZE(Temp), Temp);
    if (!Length || Length >= ARRAYSIZE(Temp) || !GetTempFileNameW(Temp, L"api", 0, Source))
    {
        skip("Cannot create source file, error %lu\n", GetLastError());
        return;
    }
    if (FAILED(StringCchPrintfW(Directory, ARRAYSIZE(Directory), L"%s.dir", Source)) ||
        FAILED(StringCchPrintfW(Target, ARRAYSIZE(Target), L"%s\\copy.dat", Directory)) ||
        !CreateDirectoryW(Directory, &Attributes))
    {
        skip("Cannot create destination directory, error %lu\n", GetLastError());
        DeleteFileW(Source);
        return;
    }
    if (!GetTempFileNameW(Directory, L"acl", 0, Temp))
    {
        skip("Cannot create control file, error %lu\n", GetLastError());
        goto Cleanup;
    }
    Result = HasMarkerEntry(Temp, Marker);
    DeleteFileW(Temp);
    if (!Result)
    {
        skip("The volume did not inherit the test ACE on direct creation\n");
        goto Cleanup;
    }

    Result = SetupInstallFileW(NULL, NULL, Source, NULL, Target, SP_COPY_SOURCE_ABSOLUTE, NULL, NULL);
    ok(Result, "SetupInstallFileW failed, error %lu\n", GetLastError());
    if (Result)
        ok(HasMarkerEntry(Target, Marker), "Missing inherited destination ACE\n");
    DeleteFileW(Target);

Cleanup:
    RemoveDirectoryW(Directory);
    DeleteFileW(Source);
}
