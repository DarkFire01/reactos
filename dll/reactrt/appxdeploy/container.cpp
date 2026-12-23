/*
 * PROJECT:     ReactOS AppModel Deployment
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     AppContainer mapping and data folders of a package
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.hpp"
#include <wchar.h>

#define AX_MAPPINGS_ROOT L"Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppContainer\\Mappings\\"

#ifndef CRITICAL_ACE_FLAG
#define CRITICAL_ACE_FLAG 0x20
#endif

namespace
{
    /* Folders the package's state lives in, readable and writable through the package capability */
    const PCWSTR StateFolders[] = { L"LocalCache", L"LocalState", L"RoamingState", L"Settings", L"TempState" };

    /* Folders that only inherit from the package folder */
    const PCWSTR PlainFolders[] = { L"AppData", L"SystemAppData" };

    struct AceEntry
    {
        PSID Sid;
        ACCESS_MASK Access;
        BYTE Flags;
    };

    /* Builds an ACL from Entries; flags the runtime library may refuse are set on the finished ACE */
    bool
    BuildAcl(
        _In_ std::initializer_list<AceEntry> Entries,
        _Out_ std::vector<BYTE> &Buffer)
    {
        DWORD Size = sizeof(ACL);
        DWORD Index = 0;

        for (const auto &Entry : Entries)
            Size += sizeof(ACCESS_ALLOWED_ACE) - sizeof(DWORD) + GetLengthSid(Entry.Sid);
        Buffer.assign(Size, 0);
        if (!InitializeAcl((PACL)Buffer.data(), Size, ACL_REVISION))
            return false;

        for (const auto &Entry : Entries)
        {
            PACE_HEADER Ace;

            if (!AddAccessAllowedAceEx((PACL)Buffer.data(), ACL_REVISION, Entry.Flags & VALID_INHERIT_FLAGS,
                                       Entry.Access, Entry.Sid) ||
                !GetAce((PACL)Buffer.data(), Index++, (PVOID *)&Ace))
                return false;
            Ace->AceFlags = Entry.Flags;
        }
        return true;
    }

    HRESULT
    CreateFolder(
        _In_ const std::wstring &Path)
    {
        if (CreateDirectoryW(Path.c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS)
            return S_OK;
        return HRESULT_FROM_WIN32(GetLastError());
    }

    /* Puts Acl in front of what the folder inherits */
    HRESULT
    ProtectFolder(
        _In_ const std::wstring &Path,
        _In_ std::vector<BYTE> &Acl)
    {
        DWORD Status = SetNamedSecurityInfoW((PWSTR)Path.c_str(), SE_FILE_OBJECT,
                                             DACL_SECURITY_INFORMATION | UNPROTECTED_DACL_SECURITY_INFORMATION,
                                             nullptr, nullptr, (PACL)Acl.data(), nullptr);
        return HRESULT_FROM_WIN32(Status);
    }

    /* Owner and group are the user; the DACL is protected */
    HRESULT
    ProtectKey(
        _In_ HKEY Key,
        _In_ PSID User,
        _In_ std::vector<BYTE> &Acl)
    {
        SECURITY_DESCRIPTOR Descriptor;
        LONG Status;

        if (!InitializeSecurityDescriptor(&Descriptor, SECURITY_DESCRIPTOR_REVISION) ||
            !SetSecurityDescriptorOwner(&Descriptor, User, FALSE) ||
            !SetSecurityDescriptorGroup(&Descriptor, User, FALSE) ||
            !SetSecurityDescriptorDacl(&Descriptor, TRUE, (PACL)Acl.data(), FALSE) ||
            !SetSecurityDescriptorControl(&Descriptor, SE_DACL_PROTECTED, SE_DACL_PROTECTED))
            return HRESULT_FROM_WIN32(GetLastError());
        Status = RegSetKeySecurity(Key, OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                                   &Descriptor);
        return HRESULT_FROM_WIN32(Status);
    }

    /* Mappings\<package SID>, the moniker kernel32 finds the AppContainer folder by */
    HRESULT
    WriteMapping(
        _In_ const AxRoots &Roots,
        _In_ const AxManifest &Manifest,
        _In_ PSID PackageSid)
    {
        static SID_IDENTIFIER_AUTHORITY CreatorAuthority = SECURITY_CREATOR_SID_AUTHORITY;
        static SID_IDENTIFIER_AUTHORITY NtAuthority = SECURITY_NT_AUTHORITY;
        BYTE CreatorOwner[SECURITY_MAX_SID_SIZE];
        BYTE System[SECURITY_MAX_SID_SIZE];
        BYTE Administrators[SECURITY_MAX_SID_SIZE];
        std::vector<BYTE> MappingAcl, ChildrenAcl;
        std::wstring Moniker = Manifest.FamilyName;
        PSID User = Roots.UserSid();
        AxKey Mapping;
        AxKey Children;
        HRESULT Result;
        LONG Status;

        InitializeSid(CreatorOwner, &CreatorAuthority, 1);
        *GetSidSubAuthority(CreatorOwner, 0) = SECURITY_CREATOR_OWNER_RID;
        InitializeSid(System, &NtAuthority, 1);
        *GetSidSubAuthority(System, 0) = SECURITY_LOCAL_SYSTEM_RID;
        InitializeSid(Administrators, &NtAuthority, 2);
        *GetSidSubAuthority(Administrators, 0) = SECURITY_BUILTIN_DOMAIN_RID;
        *GetSidSubAuthority(Administrators, 1) = DOMAIN_ALIAS_RID_ADMINS;

        /* The container may read its own mapping; the children key is its to manage */
        if (!BuildAcl({ { CreatorOwner, KEY_READ, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE },
                        { System, KEY_ALL_ACCESS, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE },
                        { Administrators, KEY_ALL_ACCESS, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE },
                        { User, KEY_ALL_ACCESS, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE },
                        { PackageSid, KEY_READ, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE } }, MappingAcl) ||
            !BuildAcl({ { CreatorOwner, KEY_READ, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE },
                        { System, KEY_ALL_ACCESS, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE },
                        { Administrators, KEY_ALL_ACCESS, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE },
                        { User, KEY_ALL_ACCESS, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE },
                        { PackageSid, KEY_ALL_ACCESS, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE } }, ChildrenAcl))
            return HRESULT_FROM_WIN32(GetLastError());

        for (WCHAR &Char : Moniker)
            Char = towlower(Char);

        Status = Mapping.Create(Roots.User(), AX_MAPPINGS_ROOT + AxSidString(PackageSid));
        if (Status == ERROR_SUCCESS)
            Status = Mapping.SetString(L"DisplayName", Manifest.DisplayName);
        if (Status == ERROR_SUCCESS)
            Status = Mapping.SetString(L"Moniker", Moniker);
        if (Status == ERROR_SUCCESS)
            Status = Children.Create(Mapping.Get(), L"Children");
        if (Status != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Status);

        Result = ProtectKey(Children.Get(), User, ChildrenAcl);
        if (SUCCEEDED(Result))
            Result = ProtectKey(Mapping.Get(), User, MappingAcl);
        return Result;
    }

    /* %LOCALAPPDATA%\Packages\<family name> and the folders in it */
    HRESULT
    WriteFolders(
        _In_ const AxRoots &Roots,
        _In_ const AxManifest &Manifest,
        _In_ PSID PackageSid)
    {
        std::wstring Packages = Roots.LocalAppData() + L"\\Packages";
        std::wstring Root = Packages + L"\\" + Manifest.FamilyName;
        std::vector<BYTE> CapabilitySid;
        std::vector<BYTE> ContainerAcl, StateAcl;
        HRESULT Status;

        AxCapabilitySid(PackageSid, CapabilitySid);
        if (!BuildAcl({ { PackageSid, FILE_ALL_ACCESS, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE | CRITICAL_ACE_FLAG } },
                      ContainerAcl) ||
            !BuildAcl({ { (PSID)CapabilitySid.data(), GENERIC_ALL, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE },
                        { Roots.UserSid(), FILE_ALL_ACCESS, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE } }, StateAcl))
            return HRESULT_FROM_WIN32(GetLastError());

        Status = CreateFolder(Packages);
        if (SUCCEEDED(Status))
            Status = CreateFolder(Root);

        /*
         * AC is the AppContainer's own folder; Temp below it is what TEMP and TMP point at. Temp is made
         * before AC stops being indexed, so it does not take that attribute over.
         */
        if (SUCCEEDED(Status))
            Status = CreateFolder(Root + L"\\AC");
        if (SUCCEEDED(Status))
            Status = ProtectFolder(Root + L"\\AC", ContainerAcl);
        if (SUCCEEDED(Status))
            Status = CreateFolder(Root + L"\\AC\\Temp");
        if (SUCCEEDED(Status) && !SetFileAttributesW((Root + L"\\AC").c_str(), FILE_ATTRIBUTE_NOT_CONTENT_INDEXED))
            Status = HRESULT_FROM_WIN32(GetLastError());

        /* A framework never runs on its own, so it keeps no state */
        if (Manifest.Type == AX_TYPE_FRAMEWORK)
            return Status;

        for (PCWSTR Folder : PlainFolders)
        {
            if (SUCCEEDED(Status))
                Status = CreateFolder(Root + L"\\" + Folder);
        }
        for (PCWSTR Folder : StateFolders)
        {
            if (SUCCEEDED(Status))
                Status = CreateFolder(Root + L"\\" + Folder);
            if (SUCCEEDED(Status))
                Status = ProtectFolder(Root + L"\\" + Folder, StateAcl);
        }
        return Status;
    }

    /* Removes a folder tree; the package's data goes with its last registration */
    HRESULT
    DeleteTree(
        _In_ const std::wstring &Path)
    {
        WIN32_FIND_DATAW Found;
        HANDLE Search;
        HRESULT Status = S_OK;

        Search = FindFirstFileW((Path + L"\\*").c_str(), &Found);
        if (Search == INVALID_HANDLE_VALUE)
        {
            DWORD Error = GetLastError();
            return (Error == ERROR_PATH_NOT_FOUND || Error == ERROR_FILE_NOT_FOUND) ? S_OK : HRESULT_FROM_WIN32(Error);
        }
        do
        {
            std::wstring Child = Path + L"\\" + Found.cFileName;

            if (!wcscmp(Found.cFileName, L".") || !wcscmp(Found.cFileName, L".."))
                continue;
            if (Found.dwFileAttributes & FILE_ATTRIBUTE_READONLY)
                SetFileAttributesW(Child.c_str(), Found.dwFileAttributes & ~FILE_ATTRIBUTE_READONLY);
            if ((Found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(Found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                Status = DeleteTree(Child);
            else if (Found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                Status = RemoveDirectoryW(Child.c_str()) ? S_OK : HRESULT_FROM_WIN32(GetLastError());
            else
                Status = DeleteFileW(Child.c_str()) ? S_OK : HRESULT_FROM_WIN32(GetLastError());
        } while (SUCCEEDED(Status) && FindNextFileW(Search, &Found));
        FindClose(Search);

        if (SUCCEEDED(Status) && !RemoveDirectoryW(Path.c_str()))
            Status = HRESULT_FROM_WIN32(GetLastError());
        return Status;
    }
}

HRESULT
AxDeleteTree(
    _In_ const std::wstring &Path)
{
    return DeleteTree(Path);
}

HRESULT
AxWriteContainer(
    _In_ const AxRoots &Roots,
    _In_ const AxManifest &Manifest,
    _In_ PSID PackageSid)
{
    HRESULT Status = WriteMapping(Roots, Manifest, PackageSid);

    if (SUCCEEDED(Status))
        Status = WriteFolders(Roots, Manifest, PackageSid);
    return Status;
}

HRESULT
AxDeleteContainer(
    _In_ const AxRoots &Roots,
    _In_ const std::wstring &FamilyName,
    _In_ PSID PackageSid)
{
    LONG Status = RegDeleteTreeW(Roots.User(), (AX_MAPPINGS_ROOT + AxSidString(PackageSid)).c_str());

    if (Status != ERROR_SUCCESS && Status != ERROR_FILE_NOT_FOUND)
        return HRESULT_FROM_WIN32(Status);
    return DeleteTree(Roots.LocalAppData() + L"\\Packages\\" + FamilyName);
}
