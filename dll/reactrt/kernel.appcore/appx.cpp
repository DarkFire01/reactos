/*
 * PROJECT:     ReactOS AppModel Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     AppContainer and AppX lookups, and Store product ids
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "appcore.hpp"
#include <wchar.h>
#include <bcrypt.h>

/* The per user record of every AppContainer: Moniker, DisplayName and a Children key */
#define AC_MAPPINGS_KEY         L"Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppContainer\\Mappings"

/* Names of containers that were registered for the whole machine */
#define AC_MACHINE_MAPPINGS_KEY L"Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppModel\\Mappings"

/* The AppX mini repository, per user with a machine copy */
#define AC_REPOSITORY_KEY       L"Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppModel\\Repository\\Packages"

#define AC_CHILDREN_KEY         L"Children"

/* Longest values the lookups accept, in characters */
#define AC_MONIKER_MAX          0x40
#define AC_DISPLAY_NAME_MAX     0x1FF
#define AC_APP_DISPLAY_NAME_MAX 0x104
#define AC_REPOSITORY_TEXT_MAX  0x7FFF

/* A registry string longer than its caller allows */
#define AC_E_VALUE_TOO_LONG     HRESULT_FROM_WIN32(8227)

/* Sub authorities of an AppContainer SID and of a child container SID */
#define AC_CONTAINER_RIDS       8
#define AC_CHILD_RIDS           12

/* A product id as text: 36 characters without braces */
#define AC_PRODUCT_ID_CHARS     36

extern "C"
LONG
WINAPI
PackageSidFromFamilyName(
    _In_ PCWSTR packageFamilyName,
    _Outptr_ PSID *packageSid);

namespace
{
    HRESULT
    HresultFromStatus(
        _In_ NTSTATUS Status)
    {
        return HRESULT_FROM_WIN32(RtlNtStatusToDosError(Status));
    }

    /* The token the caller acts with: its thread token when it impersonates */
    NTSTATUS
    OpenEffectiveToken(
        _Out_ PHANDLE Token)
    {
        NTSTATUS Status = NtOpenThreadToken(NtCurrentThread(), TOKEN_QUERY, TRUE, Token);

        if (Status == STATUS_NO_TOKEN)
            Status = NtOpenProcessToken(NtCurrentProcess(), TOKEN_QUERY, Token);
        return Status;
    }

    /* The user of the effective token as text, and the AppContainer it runs in if any */
    HRESULT
    QueryCaller(
        _Out_ PUNICODE_STRING UserText,
        _Outptr_result_maybenull_ PSID *Container)
    {
        BYTE UserBuffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
        BYTE ContainerBuffer[sizeof(TOKEN_APPCONTAINER_INFORMATION) + SECURITY_MAX_SID_SIZE];
        PTOKEN_APPCONTAINER_INFORMATION ContainerInfo = (PTOKEN_APPCONTAINER_INFORMATION)ContainerBuffer;
        ULONG IsContainer = 0;
        HANDLE Token;
        ULONG Length;
        NTSTATUS Status;

        RtlZeroMemory(UserText, sizeof(*UserText));
        if (Container)
            *Container = nullptr;

        Status = OpenEffectiveToken(&Token);
        if (!NT_SUCCESS(Status))
            return HresultFromStatus(Status);
        Status = NtQueryInformationToken(Token, TokenUser, UserBuffer, sizeof(UserBuffer), &Length);
        if (NT_SUCCESS(Status))
            Status = RtlConvertSidToUnicodeString(UserText, ((PTOKEN_USER)UserBuffer)->User.Sid, TRUE);

        if (NT_SUCCESS(Status) && Container &&
            NT_SUCCESS(NtQueryInformationToken(Token, TokenIsAppContainer, &IsContainer, sizeof(IsContainer), &Length)) &&
            IsContainer &&
            NT_SUCCESS(NtQueryInformationToken(Token, TokenAppContainerSid, ContainerBuffer, sizeof(ContainerBuffer), &Length)) &&
            ContainerInfo->TokenAppContainer)
        {
            ULONG SidLength = RtlLengthSid(ContainerInfo->TokenAppContainer);

            *Container = AcAlloc(SidLength);
            if (*Container)
                RtlCopySid(SidLength, *Container, ContainerInfo->TokenAppContainer);
            else
                Status = STATUS_NO_MEMORY;
        }
        NtClose(Token);

        if (!NT_SUCCESS(Status))
        {
            RtlFreeUnicodeString(UserText);
            return HresultFromStatus(Status);
        }
        return S_OK;
    }

    BOOLEAN
    IsContainerSid(
        _In_ PSID Sid,
        _In_ UCHAR Rids)
    {
        static const SID_IDENTIFIER_AUTHORITY AppPackageAuthority = SECURITY_APP_PACKAGE_AUTHORITY;

        return RtlValidSid(Sid) &&
               *RtlSubAuthorityCountSid(Sid) == Rids &&
               RtlEqualMemory(RtlIdentifierAuthoritySid(Sid), &AppPackageAuthority, sizeof(AppPackageAuthority)) &&
               *RtlSubAuthoritySid(Sid, 0) == SECURITY_APP_PACKAGE_BASE_RID;
    }

    /* The SID of a child container's parent: its first eight sub authorities */
    HRESULT
    ParentSid(
        _In_ PSID Child,
        _Out_writes_bytes_(SECURITY_MAX_SID_SIZE) PSID Parent)
    {
        NTSTATUS Status = RtlInitializeSid(Parent, RtlIdentifierAuthoritySid(Child), AC_CONTAINER_RIDS);

        if (!NT_SUCCESS(Status))
            return HresultFromStatus(Status);
        for (ULONG Index = 0; Index < AC_CONTAINER_RIDS; Index++)
            *RtlSubAuthoritySid(Parent, Index) = *RtlSubAuthoritySid(Child, Index);
        return S_OK;
    }

    /* Mappings relative path of a container's key: <sid>, or <parent>\Children\<sid> for a child */
    HRESULT
    MappingPath(
        _In_ PSID Sid,
        _Outptr_ PWSTR *Path,
        _Out_opt_ PBOOLEAN IsChild)
    {
        ULONG ParentBuffer[SECURITY_MAX_SID_SIZE / sizeof(ULONG)];
        UNICODE_STRING SidText;
        UNICODE_STRING ParentText;
        SIZE_T Length;
        NTSTATUS Status;
        HRESULT hr;

        *Path = nullptr;
        if (IsChild)
            *IsChild = FALSE;
        if (!RtlValidSid(Sid))
            return E_INVALIDARG;

        Status = RtlConvertSidToUnicodeString(&SidText, Sid, TRUE);
        if (!NT_SUCCESS(Status))
            return HresultFromStatus(Status);

        if (!IsContainerSid(Sid, AC_CHILD_RIDS))
        {
            *Path = AcDuplicateString(SidText.Buffer, SidText.Length / sizeof(WCHAR));
            RtlFreeUnicodeString(&SidText);
            return *Path ? S_OK : E_OUTOFMEMORY;
        }

        hr = ParentSid(Sid, (PSID)ParentBuffer);
        if (FAILED(hr))
        {
            RtlFreeUnicodeString(&SidText);
            return hr;
        }
        Status = RtlConvertSidToUnicodeString(&ParentText, (PSID)ParentBuffer, TRUE);
        if (!NT_SUCCESS(Status))
        {
            RtlFreeUnicodeString(&SidText);
            return HresultFromStatus(Status);
        }

        Length = ParentText.Length / sizeof(WCHAR) + 1 + wcslen(AC_CHILDREN_KEY) + 1 + SidText.Length / sizeof(WCHAR);
        *Path = (PWSTR)AcAlloc((Length + 1) * sizeof(WCHAR));
        if (*Path)
            _snwprintf(*Path, Length + 1, L"%ls\\%ls\\%ls", ParentText.Buffer, AC_CHILDREN_KEY, SidText.Buffer);
        RtlFreeUnicodeString(&ParentText);
        RtlFreeUnicodeString(&SidText);
        if (!*Path)
            return E_OUTOFMEMORY;
        (*Path)[Length] = UNICODE_NULL;
        if (IsChild)
            *IsChild = TRUE;
        return S_OK;
    }

    /*
     * Reads a string value the way the AppModel registry helpers do: a missing value fails with
     * 0x80070002, an empty one comes back as null, and one longer than Limit characters fails.
     */
    HRESULT
    ReadLimitedString(
        _In_ HKEY Key,
        _In_ PCWSTR Name,
        _In_ ULONG Limit,
        _Outptr_result_maybenull_ PWSTR *Text)
    {
        DWORD Size = 0;
        DWORD Chars;
        PWSTR Value;
        LONG Error;

        *Text = nullptr;
        Error = RegQueryValueExW(Key, Name, nullptr, nullptr, nullptr, &Size);
        if (Error != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Error);
        if (Size & 1)
            return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);

        Value = (PWSTR)AcAlloc(Size + sizeof(WCHAR));
        if (!Value)
            return E_OUTOFMEMORY;
        Error = RegQueryValueExW(Key, Name, nullptr, nullptr, (LPBYTE)Value, &Size);
        if (Error != ERROR_SUCCESS)
        {
            AcFree(Value);
            return HRESULT_FROM_WIN32(Error);
        }

        Chars = Size / sizeof(WCHAR);
        Value[Chars] = UNICODE_NULL;
        Chars = (DWORD)wcslen(Value);
        if (Chars > Limit)
        {
            AcFree(Value);
            return AC_E_VALUE_TOO_LONG;
        }
        if (!Chars)
        {
            AcFree(Value);
            return S_OK;
        }
        *Text = Value;
        return S_OK;
    }

    /* Opens HKEY_USERS\<caller>\Path */
    HRESULT
    OpenUserKey(
        _In_ PCWSTR Path,
        _In_ REGSAM Access,
        _Out_ PHKEY Key)
    {
        UNICODE_STRING User;
        HKEY Hive;
        LONG Error;
        HRESULT hr;

        *Key = nullptr;
        hr = QueryCaller(&User, nullptr);
        if (FAILED(hr))
            return hr;
        Error = RegOpenKeyExW(HKEY_USERS, User.Buffer, 0, KEY_READ, &Hive);
        RtlFreeUnicodeString(&User);
        if (Error != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Error);
        Error = RegOpenKeyExW(Hive, Path, 0, Access, Key);
        RegCloseKey(Hive);
        return HRESULT_FROM_WIN32(Error);
    }

    /* Reads one value of a container's mapping key */
    HRESULT
    ReadMappingValue(
        _In_ PSID Sid,
        _In_ PCWSTR Name,
        _In_ ULONG Limit,
        _Outptr_result_maybenull_ PWSTR *Text)
    {
        PWSTR Relative;
        PWSTR Path;
        SIZE_T Length;
        HKEY Key;
        HRESULT hr;

        *Text = nullptr;
        hr = MappingPath(Sid, &Relative, nullptr);
        if (FAILED(hr))
            return hr;
        Length = wcslen(AC_MAPPINGS_KEY) + 1 + wcslen(Relative);
        Path = (PWSTR)AcAlloc((Length + 1) * sizeof(WCHAR));
        if (!Path)
        {
            AcFree(Relative);
            return E_OUTOFMEMORY;
        }
        _snwprintf(Path, Length + 1, L"%ls\\%ls", AC_MAPPINGS_KEY, Relative);
        Path[Length] = UNICODE_NULL;
        AcFree(Relative);

        hr = OpenUserKey(Path, KEY_READ, &Key);
        AcFree(Path);
        if (FAILED(hr))
            return hr;
        hr = ReadLimitedString(Key, Name, Limit, Text);
        RegCloseKey(Key);
        return hr;
    }

    /* Finds the package family whose SID is Sid, reading the family name too */
    LONG
    FamilyFromSid(
        _In_ HKEY Store,
        _In_ PSID Sid,
        _Out_ PULONG64 Family,
        _Outptr_result_maybenull_ PWSTR *FamilyName)
    {
        UNICODE_STRING SidText;
        HKEY Rows;
        HKEY Row;
        LONG Status;

        *Family = 0;
        *FamilyName = nullptr;
        if (!Store || !IsContainerSid(Sid, AC_CONTAINER_RIDS))
            return ERROR_SUCCESS;

        if (NT_SUCCESS(RtlConvertSidToUnicodeString(&SidText, Sid, TRUE)))
        {
            Status = AcStoreFind(Store, L"PackageFamily", L"PackageSID", SidText.Buffer, Family);
            RtlFreeUnicodeString(&SidText);
            if (Status != ERROR_SUCCESS)
                return Status;
            if (*Family)
            {
                Status = AcStoreOpenRow(Store, L"PackageFamily", *Family, &Row);
                if (Status != ERROR_SUCCESS)
                    return Status;
                Status = AcStoreReadString(Row, L"PackageFamilyName", FamilyName);
                RegCloseKey(Row);
                return Status;
            }
        }

        /* Families written without their SID are matched by deriving it from the name */
        if (RegOpenKeyExW(Store, L"PackageFamily\\Data", 0, KEY_READ, &Rows) != ERROR_SUCCESS)
            return ERROR_SUCCESS;
        for (DWORD Position = 0;; Position++)
        {
            WCHAR Name[24];
            DWORD NameLength = RTL_NUMBER_OF(Name);
            PWSTR Text = nullptr;
            PSID Derived = nullptr;
            BOOLEAN Match = FALSE;

            Status = RegEnumKeyExW(Rows, Position, Name, &NameLength, nullptr, nullptr, nullptr, nullptr);
            if (Status == ERROR_MORE_DATA)
                continue;
            if (Status != ERROR_SUCCESS)
                break;
            if (RegOpenKeyExW(Rows, Name, 0, KEY_READ, &Row) != ERROR_SUCCESS)
                continue;
            if (AcStoreReadString(Row, L"PackageFamilyName", &Text) == ERROR_SUCCESS && Text &&
                PackageSidFromFamilyName(Text, &Derived) == ERROR_SUCCESS)
            {
                Match = RtlEqualSid(Derived, Sid);
                RtlFreeSid(Derived);
            }
            RegCloseKey(Row);
            if (Match)
            {
                *Family = _wcstoui64(Name, nullptr, 16);
                *FamilyName = Text;
                break;
            }
            AcFree(Text);
        }
        RegCloseKey(Rows);
        return ERROR_SUCCESS;
    }

    /* Whether the caller has the family: through PackageFamilyUser, or any registered package */
    LONG
    UserHasFamily(
        _In_ HKEY Store,
        _In_ ULONG64 User,
        _In_ ULONG64 Family,
        _Out_ PBOOLEAN Has)
    {
        WCHAR Key[2 * 24];
        WCHAR FamilyKey[24];
        ULONG64 Id;
        LONG Status;

        *Has = FALSE;
        AcStoreFormatId(User, Key);
        wcscat(Key, L"^");
        AcStoreFormatId(Family, Key + wcslen(Key));
        Status = AcStoreFind(Store, L"PackageFamilyUser", L"UserAndPackageFamily", Key, &Id);
        if (Status != ERROR_SUCCESS)
            return Status;
        if (Id)
        {
            *Has = TRUE;
            return ERROR_SUCCESS;
        }

        AcStoreFormatId(Family, FamilyKey);
        for (DWORD Position = 0;; Position++)
        {
            Status = AcStoreEnum(Store, L"Package", L"PackageFamily", FamilyKey, Position, &Id);
            if (Status == ERROR_NO_MORE_ITEMS)
                return ERROR_SUCCESS;
            if (Status != ERROR_SUCCESS)
                return Status;
            Status = AcStoreIsRegistered(Store, User, Id, Has);
            if (Status != ERROR_SUCCESS || *Has)
                return Status;
        }
    }

    /* The display name of the family's main package the caller has registered */
    LONG
    FamilyDisplayName(
        _In_ HKEY Store,
        _In_ ULONG64 User,
        _In_ ULONG64 Family,
        _Out_ PBOOLEAN Found,
        _Outptr_result_maybenull_ PWSTR *DisplayName)
    {
        WCHAR FamilyKey[24];
        LONG Status;

        *Found = FALSE;
        *DisplayName = nullptr;
        AcStoreFormatId(Family, FamilyKey);
        for (DWORD Position = 0;; Position++)
        {
            BOOLEAN Registered = FALSE;
            DWORD Type = 0;
            ULONG64 Id;
            HKEY Row;

            Status = AcStoreEnum(Store, L"Package", L"PackageFamily", FamilyKey, Position, &Id);
            if (Status == ERROR_NO_MORE_ITEMS)
                return ERROR_SUCCESS;
            if (Status != ERROR_SUCCESS)
                return Status;
            if (AcStoreOpenRow(Store, L"Package", Id, &Row) != ERROR_SUCCESS)
                continue;
            if (AcStoreReadDword(Row, L"PackageType", &Type) != ERROR_SUCCESS || Type != AC_TYPE_MAIN ||
                AcStoreIsRegistered(Store, User, Id, &Registered) != ERROR_SUCCESS || !Registered)
            {
                RegCloseKey(Row);
                continue;
            }
            Status = AcStoreReadString(Row, L"DisplayName", DisplayName);
            RegCloseKey(Row);
            if (Status == ERROR_SUCCESS)
                *Found = TRUE;
            return Status;
        }
    }

    /* Moniker and display name of a container from the package store, for one with no mapping yet */
    HRESULT
    LookupStore(
        _In_ PSID Sid,
        _Outptr_ PWSTR *Moniker,
        _Outptr_result_maybenull_ PWSTR *DisplayName)
    {
        BOOLEAN Has = FALSE;
        BOOLEAN Found = FALSE;
        ULONG64 Family = 0;
        ULONG64 User = 0;
        HKEY Store;
        LONG Status;

        *Moniker = nullptr;
        *DisplayName = nullptr;
        Status = AcStoreOpen(&Store);
        if (Status != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Status);
        if (!Store)
            return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);

        Status = FamilyFromSid(Store, Sid, &Family, Moniker);
        if (Status == ERROR_SUCCESS && Family && *Moniker)
            Status = AcStoreFindUser(Store, nullptr, &User);
        if (Status == ERROR_SUCCESS && User)
            Status = UserHasFamily(Store, User, Family, &Has);
        if (Status == ERROR_SUCCESS && Has)
            Status = FamilyDisplayName(Store, User, Family, &Found, DisplayName);
        RegCloseKey(Store);

        if (Status == ERROR_SUCCESS && !Found)
            Status = ERROR_FILE_NOT_FOUND;
        if (Status != ERROR_SUCCESS)
        {
            AcFree(*Moniker);
            AcFree(*DisplayName);
            *Moniker = nullptr;
            *DisplayName = nullptr;
            return HRESULT_FROM_WIN32(Status);
        }

        /* The deployment does not record display names yet; the moniker stands in for one */
        if (!*DisplayName || !**DisplayName)
        {
            AcFree(*DisplayName);
            *DisplayName = AcDuplicateString(*Moniker, wcslen(*Moniker));
            if (!*DisplayName)
            {
                AcFree(*Moniker);
                *Moniker = nullptr;
                return E_OUTOFMEMORY;
            }
        }
        return S_OK;
    }

    /* Mapping keys allow SYSTEM, administrators and the user in, and let the container read */
    HRESULT
    CreateMappingKey(
        _In_ HKEY Parent,
        _In_ PCWSTR Name,
        _In_ PCUNICODE_STRING User,
        _In_opt_ PSID Container,
        _Out_ PHKEY Key)
    {
        UNICODE_STRING ContainerText = { 0 };
        SECURITY_ATTRIBUTES Attributes;
        PSECURITY_DESCRIPTOR Descriptor = nullptr;
        WCHAR Sddl[512];
        LONG Error;

        *Key = nullptr;
        if (Container && !NT_SUCCESS(RtlConvertSidToUnicodeString(&ContainerText, Container, TRUE)))
            return E_OUTOFMEMORY;
        if (Container)
            _snwprintf(Sddl, RTL_NUMBER_OF(Sddl), L"D:P(A;OICI;KA;;;SY)(A;OICI;KA;;;BA)(A;OICI;KA;;;%ls)(A;OICI;KR;;;%ls)",
                       User->Buffer, ContainerText.Buffer);
        else
            _snwprintf(Sddl, RTL_NUMBER_OF(Sddl), L"D:P(A;OICI;KA;;;SY)(A;OICI;KA;;;BA)(A;OICI;KA;;;%ls)", User->Buffer);
        Sddl[RTL_NUMBER_OF(Sddl) - 1] = UNICODE_NULL;
        RtlFreeUnicodeString(&ContainerText);

        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl, SDDL_REVISION_1, &Descriptor, nullptr))
            return HRESULT_FROM_WIN32(GetLastError());
        Attributes.nLength = sizeof(Attributes);
        Attributes.lpSecurityDescriptor = Descriptor;
        Attributes.bInheritHandle = FALSE;
        Error = RegCreateKeyExW(Parent, Name, 0, nullptr, 0, KEY_ALL_ACCESS, &Attributes, Key, nullptr);
        LocalFree(Descriptor);
        return HRESULT_FROM_WIN32(Error);
    }

    HRESULT
    WriteString(
        _In_ HKEY Key,
        _In_ PCWSTR Name,
        _In_ PCWSTR Value)
    {
        return HRESULT_FROM_WIN32(RegSetValueExW(Key, Name, 0, REG_SZ, (const BYTE *)Value,
                                                 (DWORD)((wcslen(Value) + 1) * sizeof(WCHAR))));
    }

    /* Opens the key the container's own key goes under: Mappings, or its parent's Children key */
    HRESULT
    OpenMappingParent(
        _In_ PCUNICODE_STRING User,
        _In_ PSID Sid,
        _In_ BOOLEAN IsChild,
        _In_ BOOLEAN Create,
        _Out_ PHKEY Parent)
    {
        ULONG ParentBuffer[SECURITY_MAX_SID_SIZE / sizeof(ULONG)];
        UNICODE_STRING ParentText;
        WCHAR Path[256];
        HKEY Hive;
        HKEY Mappings;
        LONG Error;
        HRESULT hr;

        *Parent = nullptr;
        Error = RegOpenKeyExW(HKEY_USERS, User->Buffer, 0, KEY_READ, &Hive);
        if (Error != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Error);

        Error = RegOpenKeyExW(Hive, AC_MAPPINGS_KEY, 0, KEY_ALL_ACCESS, &Mappings);
        if (Error == ERROR_FILE_NOT_FOUND && Create)
        {
            hr = CreateMappingKey(Hive, AC_MAPPINGS_KEY, User, nullptr, &Mappings);
            Error = SUCCEEDED(hr) ? ERROR_SUCCESS : HRESULT_CODE(hr);
        }
        RegCloseKey(Hive);
        if (Error != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Error);
        if (!IsChild)
        {
            *Parent = Mappings;
            return S_OK;
        }

        hr = ParentSid(Sid, (PSID)ParentBuffer);
        if (SUCCEEDED(hr) && !NT_SUCCESS(RtlConvertSidToUnicodeString(&ParentText, (PSID)ParentBuffer, TRUE)))
            hr = E_OUTOFMEMORY;
        if (FAILED(hr))
        {
            RegCloseKey(Mappings);
            return hr;
        }
        _snwprintf(Path, RTL_NUMBER_OF(Path), L"%ls\\%ls", ParentText.Buffer, AC_CHILDREN_KEY);
        Path[RTL_NUMBER_OF(Path) - 1] = UNICODE_NULL;
        RtlFreeUnicodeString(&ParentText);
        Error = RegOpenKeyExW(Mappings, Path, 0, KEY_ALL_ACCESS, Parent);
        RegCloseKey(Mappings);
        return HRESULT_FROM_WIN32(Error);
    }

    /* Records a container for the caller; an existing record only gets the new display name */
    HRESULT
    RegisterMapping(
        _In_ PSID Sid,
        _In_ PCWSTR Moniker,
        _In_ PCWSTR DisplayName)
    {
        ULONG ParentBuffer[SECURITY_MAX_SID_SIZE / sizeof(ULONG)];
        UNICODE_STRING User;
        UNICODE_STRING SidText;
        PSID Container;
        BOOLEAN IsChild;
        HKEY Parent;
        HKEY Key;
        LONG Error;
        HRESULT hr;

        if (!Sid || !Moniker || !DisplayName || !*Moniker || !*DisplayName || !RtlValidSid(Sid))
            return E_INVALIDARG;
        IsChild = IsContainerSid(Sid, AC_CHILD_RIDS);

        hr = QueryCaller(&User, &Container);
        if (FAILED(hr))
            return hr;

        /* A process inside a container may only record children of its own container */
        if (Container)
        {
            BOOLEAN Allowed = IsChild && SUCCEEDED(ParentSid(Sid, (PSID)ParentBuffer)) &&
                              RtlEqualSid((PSID)ParentBuffer, Container);

            AcFree(Container);
            if (!Allowed)
            {
                RtlFreeUnicodeString(&User);
                return E_INVALIDARG;
            }
        }

        hr = OpenMappingParent(&User, Sid, IsChild, TRUE, &Parent);
        if (FAILED(hr))
        {
            RtlFreeUnicodeString(&User);
            return hr;
        }
        if (!NT_SUCCESS(RtlConvertSidToUnicodeString(&SidText, Sid, TRUE)))
        {
            RegCloseKey(Parent);
            RtlFreeUnicodeString(&User);
            return E_OUTOFMEMORY;
        }

        Error = RegOpenKeyExW(Parent, SidText.Buffer, 0, KEY_SET_VALUE, &Key);
        if (Error == ERROR_SUCCESS)
        {
            hr = WriteString(Key, L"DisplayName", DisplayName);
            RegCloseKey(Key);
            if (SUCCEEDED(hr))
                hr = HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
        }
        else if (Error != ERROR_FILE_NOT_FOUND)
        {
            hr = HRESULT_FROM_WIN32(Error);
        }
        else
        {
            hr = CreateMappingKey(Parent, SidText.Buffer, &User, Sid, &Key);
            if (SUCCEEDED(hr))
                hr = WriteString(Key, L"DisplayName", DisplayName);
            if (SUCCEEDED(hr))
                hr = WriteString(Key, L"Moniker", Moniker);

            if (SUCCEEDED(hr) && !IsChild)
            {
                HKEY Children;

                hr = CreateMappingKey(Key, AC_CHILDREN_KEY, &User, Sid, &Children);
                if (SUCCEEDED(hr))
                    RegCloseKey(Children);
            }
            else if (SUCCEEDED(hr))
            {
                PWSTR ParentMoniker = nullptr;

                hr = ParentSid(Sid, (PSID)ParentBuffer);
                if (SUCCEEDED(hr))
                    hr = ReadMappingValue((PSID)ParentBuffer, L"Moniker", AC_MONIKER_MAX, &ParentMoniker);
                if (SUCCEEDED(hr) && ParentMoniker)
                    hr = WriteString(Key, L"ParentMoniker", ParentMoniker);
                AcFree(ParentMoniker);
            }

            if (Key)
                RegCloseKey(Key);
            if (FAILED(hr))
                RegDeleteTreeW(Parent, SidText.Buffer);
        }

        RtlFreeUnicodeString(&SidText);
        RegCloseKey(Parent);
        RtlFreeUnicodeString(&User);
        return hr;
    }

    /* Moniker or display name of a container, recording it from the package store when missing */
    HRESULT
    LookupMapping(
        _In_ PSID Sid,
        _In_ BOOLEAN WantMoniker,
        _Outptr_result_maybenull_ PWSTR *Text)
    {
        PWSTR Moniker;
        PWSTR DisplayName;
        HRESULT hr;

        hr = ReadMappingValue(Sid,
                              WantMoniker ? L"Moniker" : L"DisplayName",
                              WantMoniker ? AC_MONIKER_MAX : AC_DISPLAY_NAME_MAX,
                              Text);
        if (hr != HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND))
            return hr;

        hr = LookupStore(Sid, &Moniker, &DisplayName);
        if (FAILED(hr))
            return hr;
        hr = RegisterMapping(Sid, Moniker, DisplayName);
        if (FAILED(hr))
        {
            AcFree(Moniker);
            AcFree(DisplayName);
            return hr;
        }
        if (WantMoniker)
        {
            *Text = Moniker;
            AcFree(DisplayName);
        }
        else
        {
            *Text = DisplayName;
            AcFree(Moniker);
        }
        return S_OK;
    }

    /* Reads a value of the machine wide name mapping of a container */
    HRESULT
    LookupMachineValue(
        _In_ PSID Sid,
        _In_ PCWSTR Name,
        _In_ ULONG Limit,
        _Outptr_result_maybenull_ PWSTR *Text)
    {
        UNICODE_STRING SidText;
        WCHAR Path[256];
        HKEY Key;
        LONG Error;
        HRESULT hr;

        *Text = nullptr;
        if (!RtlValidSid(Sid) || !NT_SUCCESS(RtlConvertSidToUnicodeString(&SidText, Sid, TRUE)))
            return E_INVALIDARG;
        _snwprintf(Path, RTL_NUMBER_OF(Path), L"%ls\\%ls", AC_MACHINE_MAPPINGS_KEY, SidText.Buffer);
        Path[RTL_NUMBER_OF(Path) - 1] = UNICODE_NULL;
        RtlFreeUnicodeString(&SidText);

        Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_READ, &Key);
        if (Error != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Error);
        hr = ReadLimitedString(Key, Name, Limit, Text);
        RegCloseKey(Key);
        return hr;
    }

    /* Finds a package by full name; a null Row means the store does not know it */
    LONG
    OpenPackageRow(
        _In_ PCWSTR FullName,
        _Out_ PHKEY Store,
        _Out_ PHKEY Row)
    {
        ULONG64 Id = 0;
        LONG Status;

        *Row = nullptr;
        Status = AcStoreOpen(Store);
        if (Status != ERROR_SUCCESS)
            return Status;
        Status = AcStoreFind(*Store, L"Package", L"PackageFullName", FullName, &Id);
        if (Status == ERROR_SUCCESS && Id)
            Status = AcStoreOpenRow(*Store, L"Package", Id, Row);
        if (Status != ERROR_SUCCESS && *Store)
        {
            RegCloseKey(*Store);
            *Store = nullptr;
        }
        return Status;
    }

    /* Opens a package key of the AppX mini repository, the caller's copy first */
    HRESULT
    OpenRepositoryPackage(
        _In_ PCWSTR FullName,
        _Out_ PHKEY Key)
    {
        WCHAR Path[512];
        LONG Error;
        HRESULT hr;

        *Key = nullptr;
        if (_snwprintf(Path, RTL_NUMBER_OF(Path), L"%ls\\%ls", AC_REPOSITORY_KEY, FullName) < 0)
            return E_INVALIDARG;
        Path[RTL_NUMBER_OF(Path) - 1] = UNICODE_NULL;

        hr = OpenUserKey(Path, KEY_READ, Key);
        if (hr != HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND))
            return hr;
        Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_READ, Key);
        return HRESULT_FROM_WIN32(Error);
    }

    /* SHA-256 through bcrypt, loaded on first use */
    typedef NTSTATUS (WINAPI *PFN_OPEN_PROVIDER)(BCRYPT_ALG_HANDLE *, LPCWSTR, LPCWSTR, ULONG);
    typedef NTSTATUS (WINAPI *PFN_HASH)(BCRYPT_ALG_HANDLE, PUCHAR, ULONG, PUCHAR, ULONG, PUCHAR, ULONG);

    BCRYPT_ALG_HANDLE HashProvider;
    PFN_HASH HashData;
    INIT_ONCE HashOnce = INIT_ONCE_STATIC_INIT;

    BOOL
    CALLBACK
    LoadHash(
        _Inout_ PINIT_ONCE InitOnce,
        _Inout_opt_ PVOID Parameter,
        _Outptr_opt_result_maybenull_ PVOID *Context)
    {
        HMODULE Library = LoadLibraryW(L"bcrypt.dll");
        PFN_OPEN_PROVIDER Open;

        UNREFERENCED_PARAMETER(InitOnce);
        UNREFERENCED_PARAMETER(Parameter);
        UNREFERENCED_PARAMETER(Context);

        if (!Library)
            return TRUE;
        Open = (PFN_OPEN_PROVIDER)GetProcAddress(Library, "BCryptOpenAlgorithmProvider");
        HashData = (PFN_HASH)GetProcAddress(Library, "BCryptHash");
        if (!Open || !HashData || !NT_SUCCESS(Open(&HashProvider, BCRYPT_SHA256_ALGORITHM, nullptr, 0)))
            HashProvider = nullptr;
        return TRUE;
    }

    HRESULT
    Sha256(
        _In_reads_bytes_(Size) const VOID *Data,
        _In_ ULONG Size,
        _Out_writes_bytes_(32) PUCHAR Digest)
    {
        NTSTATUS Status;

        InitOnceExecuteOnce(&HashOnce, LoadHash, nullptr, nullptr);
        if (!HashProvider)
            return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
        Status = HashData(HashProvider, nullptr, 0, (PUCHAR)Data, Size, Digest, 32);
        return NT_SUCCESS(Status) ? S_OK : HresultFromStatus(Status);
    }

    /* A product id as text, lowercase and without braces */
    VOID
    FormatProductId(
        _In_ const GUID *ProductId,
        _Out_writes_(AC_PRODUCT_ID_CHARS + 1) PWSTR Text)
    {
        _snwprintf(Text, AC_PRODUCT_ID_CHARS + 1, L"%08lx-%04hx-%04hx-%02x%02x-%02x%02x%02x%02x%02x%02x",
                   ProductId->Data1, ProductId->Data2, ProductId->Data3,
                   ProductId->Data4[0], ProductId->Data4[1], ProductId->Data4[2], ProductId->Data4[3],
                   ProductId->Data4[4], ProductId->Data4[5], ProductId->Data4[6], ProductId->Data4[7]);
        Text[AC_PRODUCT_ID_CHARS] = UNICODE_NULL;
    }
}

extern "C"
VOID
WINAPI
AppContainerFreeMemory(
    _In_opt_ PVOID memory)
{
    AcFree(memory);
}

extern "C"
HRESULT
WINAPI
AppContainerLookupMoniker(
    _In_ PSID sid,
    _Outptr_result_maybenull_ PWSTR *moniker)
{
    PWSTR Text = nullptr;
    HRESULT hr;

    if (!sid || !moniker)
        return E_INVALIDARG;
    hr = LookupMapping(sid, TRUE, &Text);
    if (FAILED(hr))
        return hr;
    *moniker = Text;
    return S_OK;
}

extern "C"
HRESULT
WINAPI
AppContainerLookupDisplayNameMrtReference(
    _In_ PSID sid,
    _Outptr_ PWSTR *displayName)
{
    PWSTR Text = nullptr;
    HRESULT hr;

    if (!sid || !displayName)
        return E_INVALIDARG;
    hr = LookupMapping(sid, FALSE, &Text);
    if (FAILED(hr))
        return hr;

    /* An empty display name still comes back as an allocated empty string */
    if (!Text)
    {
        Text = AcDuplicateString(L"", 0);
        if (!Text)
            return E_OUTOFMEMORY;
    }
    *displayName = Text;
    return S_OK;
}

extern "C"
HRESULT
WINAPI
AppContainerRegisterSid(
    _In_ PSID sid,
    _In_ PCWSTR moniker,
    _In_ PCWSTR displayName)
{
    if (!sid || !moniker || !displayName)
        return E_INVALIDARG;
    return RegisterMapping(sid, moniker, displayName);
}

extern "C"
HRESULT
WINAPI
AppContainerUnregisterSid(
    _In_ PSID sid)
{
    UNICODE_STRING User;
    UNICODE_STRING SidText;
    BOOLEAN IsChild;
    HKEY Parent;
    LONG Error;
    HRESULT hr;

    if (!sid || !RtlValidSid(sid))
        return E_INVALIDARG;
    IsChild = IsContainerSid(sid, AC_CHILD_RIDS);

    hr = QueryCaller(&User, nullptr);
    if (FAILED(hr))
        return hr;
    hr = OpenMappingParent(&User, sid, IsChild, FALSE, &Parent);
    RtlFreeUnicodeString(&User);
    if (FAILED(hr))
        return hr;
    if (!NT_SUCCESS(RtlConvertSidToUnicodeString(&SidText, sid, TRUE)))
    {
        RegCloseKey(Parent);
        return E_OUTOFMEMORY;
    }
    Error = RegDeleteTreeW(Parent, SidText.Buffer);
    RtlFreeUnicodeString(&SidText);
    RegCloseKey(Parent);
    return HRESULT_FROM_WIN32(Error);
}

extern "C"
HRESULT
WINAPI
AppXLookupMoniker(
    _In_ PSID sid,
    _Outptr_result_maybenull_ PWSTR *moniker)
{
    HRESULT hr;

    if (!sid || !moniker)
        return E_INVALIDARG;
    hr = AppContainerLookupMoniker(sid, moniker);
    if (hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND))
        hr = LookupMachineValue(sid, L"Moniker", AC_MONIKER_MAX, moniker);
    return FAILED(hr) ? hr : S_OK;
}

extern "C"
HRESULT
WINAPI
AppXLookupDisplayName(
    _In_ PSID sid,
    _Outptr_result_maybenull_ PWSTR *displayName)
{
    HRESULT hr;

    if (!sid || !displayName)
        return E_INVALIDARG;
    hr = AppContainerLookupDisplayNameMrtReference(sid, displayName);
    if (hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND))
        hr = LookupMachineValue(sid, L"DisplayName", AC_DISPLAY_NAME_MAX, displayName);
    return FAILED(hr) ? hr : S_OK;
}

extern "C"
HRESULT
WINAPI
AppXGetApplicationData(
    _In_ PCWSTR packageFullName,
    _In_ PCWSTR applicationId,
    _Outptr_result_maybenull_ PWSTR *packageRootFolder,
    _Outptr_result_maybenull_ PWSTR *displayName,
    _Outptr_result_maybenull_ PWSTR *logo,
    _Outptr_result_maybenull_ PWSTR *startPage,
    _Outptr_result_maybenull_ PWSTR *extraData,
    _Out_ ULONG *extraDataLength)
{
    PWSTR Root = nullptr;
    PWSTR Name = nullptr;
    PWSTR Logo = nullptr;
    PWSTR Start = nullptr;
    PWSTR Folder;
    SIZE_T Length;
    HKEY Package;
    HKEY Applications;
    HKEY Application;
    LONG Error;
    HRESULT hr;

    if (!packageFullName || !applicationId || !packageRootFolder || !displayName || !logo || !startPage ||
        !extraData || !extraDataLength)
    {
        return E_INVALIDARG;
    }

    hr = OpenRepositoryPackage(packageFullName, &Package);
    if (FAILED(hr))
        return hr;

    hr = ReadLimitedString(Package, L"PackageRootFolder", AC_REPOSITORY_TEXT_MAX, &Root);
    if (SUCCEEDED(hr))
    {
        Error = RegOpenKeyExW(Package, L"Applications", 0, KEY_READ, &Applications);
        if (Error == ERROR_SUCCESS)
        {
            Error = RegOpenKeyExW(Applications, applicationId, 0, KEY_READ, &Application);
            RegCloseKey(Applications);
        }
        hr = HRESULT_FROM_WIN32(Error);
    }
    RegCloseKey(Package);

    if (SUCCEEDED(hr))
    {
        hr = ReadLimitedString(Application, L"DisplayName", AC_APP_DISPLAY_NAME_MAX, &Name);
        if (SUCCEEDED(hr))
            hr = ReadLimitedString(Application, L"DefaultStartPage", AC_REPOSITORY_TEXT_MAX, &Start);
        if (SUCCEEDED(hr))
            hr = ReadLimitedString(Application, L"ApplicationLogo", AC_REPOSITORY_TEXT_MAX, &Logo);
        RegCloseKey(Application);
    }

    /* The root folder always ends in a backslash */
    if (SUCCEEDED(hr))
    {
        Length = Root ? wcslen(Root) : 0;
        Folder = (PWSTR)AcAlloc((Length + 2) * sizeof(WCHAR));
        if (Folder)
        {
            if (Length)
                RtlCopyMemory(Folder, Root, Length * sizeof(WCHAR));
            Folder[Length] = L'\\';
            Folder[Length + 1] = UNICODE_NULL;
            AcFree(Root);
            Root = Folder;
        }
        else
        {
            hr = E_OUTOFMEMORY;
        }
    }

    if (FAILED(hr))
    {
        AcFree(Root);
        AcFree(Name);
        AcFree(Logo);
        AcFree(Start);
        return hr;
    }

    *packageRootFolder = Root;
    *displayName = Name;
    *logo = Logo;
    *startPage = Start;

    /* The repository keeps no extra application list the runtime can name */
    *extraData = nullptr;
    *extraDataLength = 0;
    return S_OK;
}

extern "C"
HRESULT
WINAPI
AppXGetDevelopmentMode(
    _In_ PCWSTR packageFullName,
    _Out_ BOOL *developmentMode)
{
    DWORD Flags = 0;
    HKEY Store;
    HKEY Row;
    LONG Status;

    if (!developmentMode || !packageFullName)
        return E_INVALIDARG;
    Status = OpenPackageRow(packageFullName, &Store, &Row);
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);

    /* A package the store does not know is not in development mode */
    if (Row)
    {
        Status = AcStoreReadDword(Row, L"Flags", &Flags);
        RegCloseKey(Row);
    }
    if (Store)
        RegCloseKey(Store);
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);
    *developmentMode = (Flags & AC_FLAG_DEVELOPMENT) != 0;
    return S_OK;
}

extern "C"
HRESULT
WINAPI
AppXGetOSMaxVersionTested(
    _In_ PCWSTR packageFullName,
    _Out_ UINT64 *osMaxVersionTested)
{
    ULONG64 Version = 0;
    HKEY Store;
    HKEY Row;
    LONG Status;

    if (!osMaxVersionTested || !packageFullName)
        return E_INVALIDARG;
    Status = OpenPackageRow(packageFullName, &Store, &Row);
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);
    if (Store)
        RegCloseKey(Store);
    if (!Row)
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);

    /* Packages deployed without the column read as untested */
    if (AcStoreReadQword(Row, L"OSMaxVersionTested", &Version) != ERROR_SUCCESS)
        Version = 0;
    RegCloseKey(Row);
    *osMaxVersionTested = Version;
    return S_OK;
}

extern "C"
HRESULT
WINAPI
AppXGetOSMinVersion(
    _In_ PCWSTR packageFullName,
    _Out_ UINT64 *osMinVersion)
{
    UNREFERENCED_PARAMETER(packageFullName);
    UNREFERENCED_PARAMETER(osMinVersion);
    return E_NOTIMPL;
}

extern "C"
HRESULT
WINAPI
AppXGetPackageSid(
    _In_ PCWSTR packageFullName,
    _Outptr_ PSID *packageSid)
{
    PWSTR FamilyName = nullptr;
    PSID Found = nullptr;
    PSID Derived = nullptr;
    DWORD Family = 0;
    DWORD Type = 0;
    DWORD Size = 0;
    ULONG Length;
    HKEY Store;
    HKEY Row;
    LONG Status;

    if (!packageSid || !packageFullName)
        return E_INVALIDARG;
    Status = OpenPackageRow(packageFullName, &Store, &Row);
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);
    if (!Row)
    {
        if (Store)
            RegCloseKey(Store);
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    }
    Status = AcStoreReadDword(Row, L"PackageFamily", &Family);
    RegCloseKey(Row);
    if (Status != ERROR_SUCCESS || !Family)
    {
        RegCloseKey(Store);
        return E_INVALIDARG;
    }

    Status = AcStoreOpenRow(Store, L"PackageFamily", Family, &Row);
    RegCloseKey(Store);
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);

    /* The family SID is text in the cache; a raw SID is taken as well */
    if (RegQueryValueExW(Row, L"PackageSID", nullptr, &Type, nullptr, &Size) == ERROR_SUCCESS && Size)
    {
        PBYTE Data = (PBYTE)AcAlloc(Size + sizeof(WCHAR));

        if (Data && RegQueryValueExW(Row, L"PackageSID", nullptr, &Type, Data, &Size) == ERROR_SUCCESS)
        {
            if (Type == REG_SZ || Type == REG_EXPAND_SZ)
            {
                ((PWCHAR)Data)[Size / sizeof(WCHAR)] = UNICODE_NULL;
                if (ConvertStringSidToSidW((PCWSTR)Data, &Derived))
                {
                    Found = Derived;
                }
            }
            else if (Type == REG_BINARY && RtlValidSid(Data))
            {
                Found = Data;
            }
        }
        if (Found)
        {
            Length = RtlLengthSid(Found);
            *packageSid = AcAlloc(Length);
            if (*packageSid)
                RtlCopySid(Length, *packageSid, Found);
        }
        if (Derived)
            LocalFree(Derived);
        AcFree(Data);
        if (Found)
        {
            RegCloseKey(Row);
            return *packageSid ? S_OK : E_OUTOFMEMORY;
        }
    }

    /* The deployment does not store the SID yet; it is the one the family name derives */
    Status = AcStoreReadString(Row, L"PackageFamilyName", &FamilyName);
    RegCloseKey(Row);
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);
    if (!FamilyName)
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    Status = PackageSidFromFamilyName(FamilyName, &Derived);
    AcFree(FamilyName);
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);

    Length = RtlLengthSid(Derived);
    *packageSid = AcAlloc(Length);
    if (*packageSid)
        RtlCopySid(Length, *packageSid, Derived);
    RtlFreeSid(Derived);
    return *packageSid ? S_OK : E_OUTOFMEMORY;
}

extern "C"
HRESULT
WINAPI
AppXUpdatePackageCapabilities(
    _In_ PSID user,
    _In_ PCWSTR packageFullName,
    _In_reads_opt_(count) PSID_AND_ATTRIBUTES capabilities,
    _In_ DWORD count)
{
    UNREFERENCED_PARAMETER(user);
    UNREFERENCED_PARAMETER(packageFullName);
    UNREFERENCED_PARAMETER(capabilities);
    UNREFERENCED_PARAMETER(count);
    return E_NOTIMPL;
}

extern "C"
LONG
WINAPI
PackageFamilyNameFromProductId(
    _In_ const GUID *productId,
    _Inout_ UINT32 *packageFamilyNameLength,
    _Out_writes_opt_(*packageFamilyNameLength) PWSTR packageFamilyName)
{
    WCHAR Name[AC_PRODUCT_ID_CHARS + 1];
    WCHAR Publisher[3 + AC_PRODUCT_ID_CHARS + 1];
    PACKAGE_ID Id;

    if (!productId || !packageFamilyNameLength || (*packageFamilyNameLength && !packageFamilyName))
        return ERROR_INVALID_PARAMETER;

    /* A Store product is the package named after its id, published by CN=<id> */
    FormatProductId(productId, Name);
    _snwprintf(Publisher, RTL_NUMBER_OF(Publisher), L"CN=%ls", Name);
    Publisher[RTL_NUMBER_OF(Publisher) - 1] = UNICODE_NULL;

    RtlZeroMemory(&Id, sizeof(Id));
    Id.name = Name;
    Id.publisher = Publisher;
    return PackageFamilyNameFromId(&Id, packageFamilyNameLength, packageFamilyName);
}

extern "C"
LONG
WINAPI
PackageSidFromProductId(
    _In_ const GUID *productId,
    _Outptr_ PSID *packageSid)
{
    static SID_IDENTIFIER_AUTHORITY AppPackageAuthority = SECURITY_APP_PACKAGE_AUTHORITY;
    WCHAR Text[AC_PRODUCT_ID_CHARS + 1];
    ULONG SubAuthority[7];
    UCHAR Digest[32];
    NTSTATUS Status;
    HRESULT hr;

    if (!productId || !packageSid)
        return ERROR_INVALID_PARAMETER;

    /* The hash covers the uppercase id without its terminator */
    FormatProductId(productId, Text);
    _wcsupr(Text);
    hr = Sha256(Text, AC_PRODUCT_ID_CHARS * sizeof(WCHAR), Digest);
    if (FAILED(hr))
        return hr;

    RtlCopyMemory(SubAuthority, Digest, sizeof(SubAuthority));
    Status = RtlAllocateAndInitializeSid(&AppPackageAuthority, AC_CONTAINER_RIDS, SECURITY_APP_PACKAGE_BASE_RID,
                                         SubAuthority[0], SubAuthority[1], SubAuthority[2], SubAuthority[3],
                                         SubAuthority[4], SubAuthority[5], SubAuthority[6], packageSid);
    return NT_SUCCESS(Status) ? ERROR_SUCCESS : (LONG)Status;
}

/* The Store product id conversions below are not supported by Windows either */
extern "C"
LONG
WINAPI
ApplicationUserModelIdFromProductId(
    _In_ const GUID *productId,
    _Inout_ UINT32 *applicationUserModelIdLength,
    _Out_writes_opt_(*applicationUserModelIdLength) PWSTR applicationUserModelId)
{
    UNREFERENCED_PARAMETER(productId);
    UNREFERENCED_PARAMETER(applicationUserModelIdLength);
    UNREFERENCED_PARAMETER(applicationUserModelId);
    return ERROR_NOT_SUPPORTED;
}

extern "C"
LONG
WINAPI
PackageFullNameFromProductId(
    _In_ const GUID *productId,
    _In_ UINT64 version,
    _Inout_ UINT32 *packageFullNameLength,
    _Out_writes_opt_(*packageFullNameLength) PWSTR packageFullName)
{
    UNREFERENCED_PARAMETER(productId);
    UNREFERENCED_PARAMETER(version);
    UNREFERENCED_PARAMETER(packageFullNameLength);
    UNREFERENCED_PARAMETER(packageFullName);
    return ERROR_NOT_SUPPORTED;
}

extern "C"
LONG
WINAPI
PackageIdFromProductId(
    _In_ const GUID *productId,
    _In_ UINT64 version,
    _In_ UINT32 flags,
    _Inout_ UINT32 *bufferLength,
    _Out_writes_bytes_opt_(*bufferLength) BYTE *buffer)
{
    UNREFERENCED_PARAMETER(productId);
    UNREFERENCED_PARAMETER(version);
    UNREFERENCED_PARAMETER(flags);
    UNREFERENCED_PARAMETER(bufferLength);
    UNREFERENCED_PARAMETER(buffer);
    return ERROR_NOT_SUPPORTED;
}

extern "C"
LONG
WINAPI
PackageRelativeApplicationIdFromProductId(
    _In_ const GUID *productId,
    _Inout_ UINT32 *packageRelativeApplicationIdLength,
    _Out_writes_opt_(*packageRelativeApplicationIdLength) PWSTR packageRelativeApplicationId)
{
    UNREFERENCED_PARAMETER(productId);
    UNREFERENCED_PARAMETER(packageRelativeApplicationIdLength);
    UNREFERENCED_PARAMETER(packageRelativeApplicationId);
    return ERROR_NOT_SUPPORTED;
}

extern "C"
LONG
WINAPI
ProductIdFromPackageFamilyName(
    _In_ PCWSTR packageFamilyName,
    _Out_ GUID *productId)
{
    UNREFERENCED_PARAMETER(packageFamilyName);
    UNREFERENCED_PARAMETER(productId);
    return ERROR_NOT_SUPPORTED;
}
