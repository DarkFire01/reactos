/*
 * PROJECT:     ReactOS Windows.Graphics
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     The ICC profile associated with a monitor and GetColorProfileAsync
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "graphics.hpp"

#include <string>

/* shcore exports this; no header here declares it */
extern "C"
HRESULT
WINAPI
CreateRandomAccessStreamOnFile(
    _In_ PCWSTR FilePath,
    _In_ DWORD AccessMode,
    _In_ REFIID Iid,
    _COM_Outptr_ void **Stream);

template <>
struct rt::InterfaceName<GX_PROFILE_OPERATION>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Windows.Storage.Streams.IRandomAccessStream>";
};

namespace
{
    using ProfileOperation = rt::AsyncOperation<GX_PROFILE_OPERATION>;

    constexpr WCHAR MonitorClassKey[] = L"SYSTEM\\CurrentControlSet\\Control\\Class\\{4D36E96E-E325-11CE-BFC1-08002BE10318}";
    constexpr WCHAR UserAssociationKey[] =
        L"Software\\Microsoft\\Windows NT\\CurrentVersion\\ICM\\ProfileAssociations\\Display\\{4d36e96e-e325-11ce-bfc1-08002be10318}";

    /* FileAccessMode.Read */
    constexpr DWORD ProfileAccessRead = 0;

    /* What a stub export raises when called */
    constexpr DWORD StubException = 0x80000100;

    /* The ICC header carries 'acsp' at byte 36 */
    constexpr DWORD IccSignature = 0x70736361;
    constexpr LONG IccSignatureOffset = 36;

    HRESULT
    LastErrorResult(VOID) noexcept
    {
        const DWORD Error = GetLastError();
        return Error ? HRESULT_FROM_WIN32(Error) : E_FAIL;
    }

    HRESULT
    ColorDirectory(
        _Out_ std::wstring &Directory)
    {
        WCHAR System[MAX_PATH];
        const UINT Length = GetSystemDirectoryW(System, ARRAYSIZE(System));

        if (!Length || Length >= ARRAYSIZE(System))
            return LastErrorResult();
        Directory.assign(System, Length);
        Directory += L"\\spool\\drivers\\color\\";
        return S_OK;
    }

    /* The last ICMProfile entry under Key whose file exists in the color directory */
    HRESULT
    ProfileFromRegistry(
        _In_ HKEY Key,
        _In_opt_ PCWSTR SubKey,
        _Out_ std::wstring &Path)
    {
        constexpr DWORD Types = RRF_RT_REG_SZ | RRF_RT_REG_MULTI_SZ;
        DWORD Size = 0;

        LSTATUS Error = RegGetValueW(Key, SubKey, L"ICMProfile", Types, nullptr, nullptr, &Size);
        if (Error != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Error);

        std::vector<WCHAR> Names(Size / sizeof(WCHAR) + 2, L'\0');
        Error = RegGetValueW(Key, SubKey, L"ICMProfile", Types, nullptr, Names.data(), &Size);
        if (Error != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Error);

        std::wstring Directory;
        HRESULT Status = ColorDirectory(Directory);
        if (FAILED(Status))
            return Status;

        std::vector<PCWSTR> Entries;
        for (PCWSTR Entry = Names.data(); *Entry; Entry += wcslen(Entry) + 1)
            Entries.push_back(Entry);

        for (auto Entry = Entries.rbegin(); Entry != Entries.rend(); ++Entry)
        {
            PCWSTR Slash = wcsrchr(*Entry, L'\\');
            std::wstring Candidate = Directory + (Slash ? Slash + 1 : *Entry);
            const DWORD Attributes = GetFileAttributesW(Candidate.c_str());

            if (Attributes != INVALID_FILE_ATTRIBUTES && !(Attributes & FILE_ATTRIBUTE_DIRECTORY))
            {
                Path = std::move(Candidate);
                return S_OK;
            }
        }
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    }

    /* Per user association first when the user turned it on, else the monitor's device key */
    HRESULT
    ProfileFromDevice(
        _In_ PCWSTR DeviceId,
        _Out_ std::wstring &Path)
    {
        PCWSTR Instance = wcsrchr(DeviceId, L'\\');
        HKEY Device = nullptr;
        DWORD PerUser = 0;
        DWORD Size = sizeof(PerUser);
        HRESULT Status;

        if (!Instance)
            Instance = L"\\0000";

        const std::wstring ClassKey = std::wstring(MonitorClassKey) + Instance;
        LSTATUS Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, ClassKey.c_str(), 0, KEY_QUERY_VALUE, &Device);
        if (Error != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Error);

        const std::wstring UserKey = std::wstring(UserAssociationKey) + Instance;
        Error = RegGetValueW(HKEY_CURRENT_USER, UserKey.c_str(), L"UsePerUserProfiles", RRF_RT_REG_DWORD | RRF_RT_REG_BINARY, nullptr,
                             &PerUser, &Size);

        Status = HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
        if (Error == ERROR_SUCCESS && PerUser == 1)
            Status = ProfileFromRegistry(HKEY_CURRENT_USER, UserKey.c_str(), Path);
        if (Status == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND))
            Status = ProfileFromRegistry(Device, nullptr, Path);

        RegCloseKey(Device);
        return Status;
    }

    HRESULT
    CheckIccSignature(
        _In_ PCWSTR Path) noexcept
    {
        DWORD Signature = 0;
        DWORD Read = 0;
        HRESULT Status = S_OK;

        HANDLE File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (File == INVALID_HANDLE_VALUE)
            return LastErrorResult();

        if (SetFilePointer(File, IccSignatureOffset, nullptr, FILE_BEGIN) == INVALID_SET_FILE_POINTER ||
            !ReadFile(File, &Signature, sizeof(Signature), &Read, nullptr))
        {
            Status = LastErrorResult();
        }
        else if (Read != sizeof(Signature) || Signature != IccSignature)
        {
            Status = HRESULT_FROM_WIN32(ERROR_INVALID_PROFILE);
        }
        CloseHandle(File);
        return Status;
    }

    /* shcore's export may still be a stub here; a stub call fails instead of ending the process */
    HRESULT
    OpenProfileStream(
        _In_ PCWSTR Path,
        _Outptr_result_maybenull_ wss::IRandomAccessStream **Stream)
    {
        *Stream = nullptr;
        __try
        {
            return CreateRandomAccessStreamOnFile(Path, ProfileAccessRead, __uuidof(wss::IRandomAccessStream),
                                                  reinterpret_cast<void **>(Stream));
        }
        __except (GetExceptionCode() == StubException ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH)
        {
            *Stream = nullptr;
            return E_NOTIMPL;
        }
    }

    HRESULT
    LoadProfile(
        _In_opt_ HMONITOR Monitor,
        _Outptr_ wss::IRandomAccessStream **Stream) noexcept
    {
        WCHAR Path[MAX_PATH];

        *Stream = nullptr;
        GxQueryColorProfile(Monitor, Path, ARRAYSIZE(Path));
        if (!Path[0])
            return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);

        const HRESULT Status = CheckIccSignature(Path);
        if (FAILED(Status))
            return Status;
        return OpenProfileStream(Path, Stream);
    }

    struct PROFILE_WORK
    {
        rt::ComPtr<ProfileOperation> Operation;
        HMONITOR Monitor;
    };

    VOID
    CALLBACK
    ProfileWork(
        _Inout_ PTP_CALLBACK_INSTANCE Instance,
        _In_ PVOID Context)
    {
        std::unique_ptr<PROFILE_WORK> Work(static_cast<PROFILE_WORK *>(Context));
        rt::ComPtr<wss::IRandomAccessStream> Stream;

        UNREFERENCED_PARAMETER(Instance);
        const HRESULT Status = LoadProfile(Work->Monitor, Stream.Put());
        if (SUCCEEDED(Status))
            Work->Operation->Complete(Stream.Get());
        else
            Work->Operation->Fail(Status);
    }
}

HRESULT
GxQueryColorProfile(
    _In_opt_ HMONITOR Monitor,
    _Out_writes_(Count) PWSTR Path,
    _In_ SIZE_T Count) noexcept
{
    MONITORINFOEXW View;

    if (Count)
        Path[0] = L'\0';

    HRESULT Status = GxMonitorInfo(Monitor, &View);
    if (FAILED(Status))
        return Status;

    /* With advanced color on, the system color pipeline replaces the ICC profile */
    if (GxIsAdvancedColorActive(View.szDevice))
        return S_OK;

    DISPLAY_DEVICEW Device{};
    Device.cb = sizeof(Device);
    DWORD Index = 0;
    while (EnumDisplayDevicesW(View.szDevice, Index, &Device, 0) && !(Device.StateFlags & DISPLAY_DEVICE_ACTIVE))
        Index++;
    if (!(Device.StateFlags & DISPLAY_DEVICE_ACTIVE))
        return GetSystemMetrics(SM_REMOTESESSION) ? E_FAIL : S_OK;

    try
    {
        std::wstring Found;
        Status = ProfileFromDevice(Device.DeviceID, Found);
        if (Status == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND))
            return S_OK;
        if (FAILED(Status))
            return Status;
        if (Found.size() >= Count)
            return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
        wcscpy_s(Path, Count, Found.c_str());
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
    return S_OK;
}

/* The profile is found and opened on the thread pool; the operation fails when there is none */
HRESULT
GxGetColorProfileAsync(
    _In_opt_ HMONITOR Monitor,
    _Outptr_ GX_PROFILE_OPERATION **Operation) noexcept
{
    *Operation = nullptr;

    rt::ComPtr<ProfileOperation> Created = rt::Make<ProfileOperation>();
    if (!Created)
        return E_OUTOFMEMORY;

    PROFILE_WORK *Work = new (std::nothrow) PROFILE_WORK{ Created, Monitor };
    if (!Work)
        return E_OUTOFMEMORY;
    if (!TrySubmitThreadpoolCallback(ProfileWork, Work, nullptr))
    {
        delete Work;
        return LastErrorResult();
    }

    *Operation = Created.Detach();
    return S_OK;
}
