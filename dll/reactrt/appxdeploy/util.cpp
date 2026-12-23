/*
 * PROJECT:     ReactOS AppModel Deployment
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Registry keys, roots and string helpers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.hpp"
#include <stdarg.h>
#include <stdio.h>
#include <wchar.h>

LONG
AxKey::Create(
    _In_ HKEY Parent,
    _In_ const std::wstring &Path,
    _In_opt_ PSECURITY_ATTRIBUTES Security)
{
    Close();
    return RegCreateKeyExW(Parent, Path.c_str(), 0, nullptr, 0, KEY_ALL_ACCESS, Security, &m_Key, nullptr);
}

LONG
AxKey::Open(
    _In_ HKEY Parent,
    _In_ const std::wstring &Path,
    _In_ REGSAM Access)
{
    Close();
    return RegOpenKeyExW(Parent, Path.c_str(), 0, Access, &m_Key);
}

VOID
AxKey::Close()
{
    if (m_Key)
        RegCloseKey(m_Key);
    m_Key = nullptr;
}

LONG
AxKey::SetString(
    _In_ PCWSTR Name,
    _In_ const std::wstring &Value,
    _In_ DWORD Type)
{
    DWORD Size = (DWORD)((Value.size() + 1) * sizeof(WCHAR));

    return RegSetValueExW(m_Key, Name, 0, Type, (const BYTE *)Value.c_str(), Size);
}

LONG
AxKey::SetDword(
    _In_ PCWSTR Name,
    _In_ DWORD Value)
{
    return RegSetValueExW(m_Key, Name, 0, REG_DWORD, (const BYTE *)&Value, sizeof(Value));
}

LONG
AxKey::SetNone(
    _In_ PCWSTR Name)
{
    return RegSetValueExW(m_Key, Name, 0, REG_NONE, nullptr, 0);
}

LONG
AxKey::SetMultiString(
    _In_ PCWSTR Name,
    _In_ const std::vector<std::wstring> &Values)
{
    std::wstring Packed;

    for (const auto &Value : Values)
    {
        Packed += Value;
        Packed.push_back(UNICODE_NULL);
    }
    Packed.push_back(UNICODE_NULL);
    return RegSetValueExW(m_Key, Name, 0, REG_MULTI_SZ, (const BYTE *)Packed.data(),
                          (DWORD)(Packed.size() * sizeof(WCHAR)));
}

LONG
AxKey::SetBinary(
    _In_ PCWSTR Name,
    _In_reads_bytes_(Size) const VOID *Data,
    _In_ DWORD Size)
{
    return RegSetValueExW(m_Key, Name, 0, REG_BINARY, (const BYTE *)Data, Size);
}

LONG
AxKey::ReadString(
    _In_ PCWSTR Name,
    _Out_ std::wstring &Value) const
{
    DWORD Type;
    DWORD Size = 0;
    LONG Status;

    Value.clear();
    Status = RegQueryValueExW(m_Key, Name, nullptr, &Type, nullptr, &Size);
    if (Status != ERROR_SUCCESS)
        return Status;
    if (Type != REG_SZ && Type != REG_EXPAND_SZ)
        return ERROR_SUCCESS;

    std::vector<WCHAR> Buffer(Size / sizeof(WCHAR) + 1);
    Status = RegQueryValueExW(m_Key, Name, nullptr, &Type, (LPBYTE)Buffer.data(), &Size);
    if (Status == ERROR_SUCCESS)
        Value.assign(Buffer.data(), wcsnlen(Buffer.data(), Size / sizeof(WCHAR)));
    return Status;
}

LONG
AxKey::ReadDword(
    _In_ PCWSTR Name,
    _Out_ PDWORD Value) const
{
    DWORD Size = sizeof(*Value);
    DWORD Type;
    LONG Status;

    *Value = 0;
    Status = RegQueryValueExW(m_Key, Name, nullptr, &Type, (LPBYTE)Value, &Size);
    if (Status == ERROR_SUCCESS && Type != REG_DWORD)
    {
        *Value = 0;
        return ERROR_INVALID_DATA;
    }
    return Status;
}

LONG
AxKey::SubKeys(
    _Out_ std::vector<std::wstring> &Names) const
{
    WCHAR Name[256];

    Names.clear();
    for (DWORD Position = 0;; Position++)
    {
        DWORD Length = RTL_NUMBER_OF(Name);
        LONG Status = RegEnumKeyExW(m_Key, Position, Name, &Length, nullptr, nullptr, nullptr, nullptr);

        if (Status == ERROR_NO_MORE_ITEMS)
            return ERROR_SUCCESS;
        if (Status != ERROR_SUCCESS)
            return Status;
        Names.emplace_back(Name, Length);
    }
}

std::wstring
AxFormat(
    _In_z_ _Printf_format_string_ PCWSTR Format,
    ...)
{
    WCHAR Buffer[1024];
    va_list Arguments;

    va_start(Arguments, Format);
    _vsnwprintf(Buffer, RTL_NUMBER_OF(Buffer), Format, Arguments);
    va_end(Arguments);
    Buffer[RTL_NUMBER_OF(Buffer) - 1] = UNICODE_NULL;
    return Buffer;
}

AxRoots::~AxRoots()
{
    if (m_Owned)
    {
        RegCloseKey(m_Machine);
        RegCloseKey(m_User);
    }
}

HRESULT
AxRoots::Open(
    _In_opt_ PCWSTR RegistryRoot,
    _In_opt_ PCWSTR FolderRoot)
{
    BYTE Buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    PTOKEN_USER Owner = (PTOKEN_USER)Buffer;
    HANDLE Token;
    DWORD Length;
    BOOL Queried;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
        return HRESULT_FROM_WIN32(GetLastError());
    Queried = GetTokenInformation(Token, TokenUser, Buffer, sizeof(Buffer), &Length);
    CloseHandle(Token);
    if (!Queried)
        return HRESULT_FROM_WIN32(GetLastError());
    m_UserSid.assign((PBYTE)Owner->User.Sid, (PBYTE)Owner->User.Sid + GetLengthSid(Owner->User.Sid));

    if (RegistryRoot)
    {
        std::wstring Path = RegistryRoot;
        HKEY Hive;
        LONG Status;

        if (!_wcsnicmp(Path.c_str(), L"HKCU\\", 5))
            Hive = HKEY_CURRENT_USER;
        else if (!_wcsnicmp(Path.c_str(), L"HKLM\\", 5))
            Hive = HKEY_LOCAL_MACHINE;
        else
            return E_INVALIDARG;
        Path.erase(0, 5);

        Status = RegCreateKeyExW(Hive, (Path + L"\\HKLM").c_str(), 0, nullptr, 0, KEY_ALL_ACCESS, nullptr,
                                 &m_Machine, nullptr);
        if (Status != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Status);
        Status = RegCreateKeyExW(Hive, (Path + L"\\HKCU").c_str(), 0, nullptr, 0, KEY_ALL_ACCESS, nullptr,
                                 &m_User, nullptr);
        if (Status != ERROR_SUCCESS)
        {
            RegCloseKey(m_Machine);
            m_Machine = HKEY_LOCAL_MACHINE;
            return HRESULT_FROM_WIN32(Status);
        }
        m_Owned = true;
    }

    if (FolderRoot)
    {
        m_LocalAppData = FolderRoot;
        m_TestFolders = true;
    }
    else
    {
        WCHAR Path[MAX_PATH];
        DWORD Used = GetEnvironmentVariableW(L"LOCALAPPDATA", Path, RTL_NUMBER_OF(Path));

        if (!Used || Used >= RTL_NUMBER_OF(Path))
            return HRESULT_FROM_WIN32(ERROR_ENVVAR_NOT_FOUND);
        m_LocalAppData.assign(Path, Used);
    }
    while (!m_LocalAppData.empty() && m_LocalAppData.back() == L'\\')
        m_LocalAppData.pop_back();

    /* Installed packages go where Appx\PackageRoot says, %ProgramFiles%\WindowsApps without it */
    if (m_TestFolders)
    {
        m_PackageRoot = m_LocalAppData + L"\\WindowsApps";
    }
    else
    {
        WCHAR Value[MAX_PATH];
        WCHAR Path[MAX_PATH];
        DWORD Size = sizeof(Value);
        DWORD Used;

        if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Appx", L"PackageRoot",
                         RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, nullptr, Value, &Size) != ERROR_SUCCESS)
        {
            wcscpy(Value, L"%ProgramFiles%\\WindowsApps");
        }
        Used = ExpandEnvironmentStringsW(Value, Path, RTL_NUMBER_OF(Path));
        if (!Used || Used > RTL_NUMBER_OF(Path))
            return HRESULT_FROM_WIN32(ERROR_ENVVAR_NOT_FOUND);
        m_PackageRoot = Path;
    }
    while (!m_PackageRoot.empty() && m_PackageRoot.back() == L'\\')
        m_PackageRoot.pop_back();
    return S_OK;
}

bool
AxIsDeveloperModeEnabled()
{
    DWORD Value = 0;
    DWORD Size = sizeof(Value);

    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\AppModelUnlock",
                     L"AllowDevelopmentWithoutDevLicense", RRF_RT_REG_DWORD, nullptr, &Value, &Size) != ERROR_SUCCESS)
    {
        return false;
    }
    return Value != 0;
}
