/*
 * PROJECT:     ReactOS Application Model Core
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Windows.Security.ExchangeActiveSyncProvisioning.EasClientDeviceInformation
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "appcore.hpp"
#include <appmodel.h>
#include <ntsecapi.h>
#include <bcrypt.h>
#include <windows.security.exchangeactivesyncprovisioning.h>

namespace weas = ABI::Windows::Security::ExchangeActiveSyncProvisioning;

#ifndef NT_SUCCESS
#define NT_SUCCESS(Status) (((NTSTATUS)(Status)) >= 0)
#endif

extern "C"
ULONG
NTAPI
RtlNtStatusToDosError(
    _In_ NTSTATUS Status);

namespace
{
    /* COM call context that opens the process on the other side of the current call */
    struct __declspec(uuid("68c6a1b9-de39-42c3-8d28-bf40a5126541")) __declspec(novtable) IAcCallerProcess : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE OpenCallerProcessHandle(DWORD Access, HANDLE *Process) = 0;
    };

    /* Text getters fill a buffer of this many characters */
    constexpr ULONG AcEasTextChars = 1024;

    /* Bytes the BIOS strings may take, which is half the buffer */
    constexpr DWORD AcEasBiosBytes = 1024;

    HRESULT
    AcEasLastError(VOID) noexcept
    {
        return HRESULT_FROM_WIN32(GetLastError());
    }

    HRESULT
    AcEasNtError(
        _In_ NTSTATUS Status) noexcept
    {
        return HRESULT_FROM_WIN32(RtlNtStatusToDosError(Status));
    }

    /* A missing or oversized value reads as an empty string */
    VOID
    AcEasReadBios(
        _In_ PCWSTR Name,
        _Out_writes_(AcEasTextChars) PWSTR Text) noexcept
    {
        DWORD Size = AcEasBiosBytes;

        ZeroMemory(Text, AcEasTextChars * sizeof(*Text));
        if (RegGetValueW(HKEY_LOCAL_MACHINE, L"Hardware\\Description\\System\\BIOS", Name, RRF_RT_REG_SZ, nullptr, Text, &Size) !=
            ERROR_SUCCESS)
        {
            Text[0] = UNICODE_NULL;
        }
    }

    HRESULT
    AcEasMakeString(
        _In_ PCWSTR Text,
        _Outptr_result_maybenull_ HSTRING *Value) noexcept
    {
        return WindowsCreateString(Text, static_cast<UINT32>(wcslen(Text)), Value);
    }

    /* The process behind the current COM call, or this process when there is no call */
    HRESULT
    AcEasOpenCaller(
        _Out_ PHANDLE Process) noexcept
    {
        rt::ComPtr<IAcCallerProcess> Caller;
        HRESULT Status;

        *Process = nullptr;
        Status = CoGetCallContext(__uuidof(IAcCallerProcess), Caller.PutVoid());
        if (Status == RPC_E_CALL_COMPLETE)
        {
            *Process = GetCurrentProcess();
            return S_OK;
        }
        if (FAILED(Status))
            return Status;
        return Caller->OpenCallerProcessHandle(PROCESS_QUERY_LIMITED_INFORMATION, Process);
    }

    HRESULT
    AcEasCallerFamilyName(
        _Outptr_ PWSTR *FamilyName) noexcept
    {
        HANDLE Process = nullptr;
        UINT32 Length = 0;
        PWSTR Name;
        HRESULT Status;

        *FamilyName = nullptr;
        Status = AcEasOpenCaller(&Process);
        if (SUCCEEDED(Status))
        {
            Status = HRESULT_FROM_WIN32(GetPackageFamilyName(Process, &Length, nullptr));
            if (Status == HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER) && Length)
            {
                Name = static_cast<PWSTR>(CoTaskMemAlloc((static_cast<SIZE_T>(Length) + 1) * sizeof(*Name)));
                if (!Name)
                {
                    Status = E_OUTOFMEMORY;
                }
                else
                {
                    Name[0] = UNICODE_NULL;
                    Status = HRESULT_FROM_WIN32(GetPackageFamilyName(Process, &Length, Name));
                    if (SUCCEEDED(Status))
                        *FamilyName = Name;
                    else
                        CoTaskMemFree(Name);
                }
            }
        }
        if (Process && Process != INVALID_HANDLE_VALUE)
            CloseHandle(Process);
        return Status;
    }

    /* The impersonated user when there is one, otherwise the process user */
    HRESULT
    AcEasQueryUser(
        _Outptr_ PTOKEN_USER *User) noexcept
    {
        HANDLE Token = nullptr;
        DWORD Size = 0;
        PTOKEN_USER Buffer;
        HRESULT Status = S_OK;
        DWORD Error;

        *User = nullptr;
        if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &Token))
        {
            Error = GetLastError();
            if (Error != ERROR_NO_TOKEN || !OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
                return AcEasLastError();
        }

        if (GetTokenInformation(Token, TokenUser, nullptr, 0, &Size))
        {
            Status = E_OUTOFMEMORY;
        }
        else if (GetLastError() != ERROR_INSUFFICIENT_BUFFER)
        {
            Status = AcEasLastError();
        }
        else
        {
            Buffer = static_cast<PTOKEN_USER>(CoTaskMemAlloc(Size));
            if (!Buffer)
            {
                Status = E_OUTOFMEMORY;
            }
            else if (GetTokenInformation(Token, TokenUser, Buffer, Size, &Size))
            {
                *User = Buffer;
            }
            else
            {
                Status = AcEasLastError();
                CoTaskMemFree(Buffer);
            }
        }
        if (Token)
            CloseHandle(Token);
        return Status;
    }

    /*
     * SHA-256 over the machine account domain SID, the user SID and the family name. The first eight
     * bytes are read big endian into the GUID's leading fields.
     */
    HRESULT
    AcEasHashId(
        _In_ PCWSTR FamilyName,
        _Out_ GUID *Id) noexcept
    {
        PPOLICY_ACCOUNT_DOMAIN_INFO Domain = nullptr;
        LSA_OBJECT_ATTRIBUTES Attributes;
        BCRYPT_ALG_HANDLE Algorithm = nullptr;
        BCRYPT_HASH_HANDLE Hash = nullptr;
        LSA_HANDLE Policy = nullptr;
        PTOKEN_USER User;
        UCHAR Digest[32];
        NTSTATUS NtStatus;
        HRESULT Status;

        ZeroMemory(Id, sizeof(*Id));
        ZeroMemory(&Attributes, sizeof(Attributes));
        Status = AcEasQueryUser(&User);
        if (FAILED(Status))
            return Status;

        NtStatus = LsaOpenPolicy(nullptr, &Attributes, POLICY_VIEW_LOCAL_INFORMATION, &Policy);
        if (NT_SUCCESS(NtStatus))
            NtStatus = LsaQueryInformationPolicy(Policy, PolicyAccountDomainInformation, reinterpret_cast<PVOID *>(&Domain));
        if (NT_SUCCESS(NtStatus))
            NtStatus = BCryptOpenAlgorithmProvider(&Algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
        if (NT_SUCCESS(NtStatus))
            NtStatus = BCryptCreateHash(Algorithm, &Hash, nullptr, 0, nullptr, 0, 0);
        if (NT_SUCCESS(NtStatus))
            NtStatus = BCryptHashData(Hash, static_cast<PUCHAR>(Domain->DomainSid), GetLengthSid(Domain->DomainSid), 0);
        if (NT_SUCCESS(NtStatus))
            NtStatus = BCryptHashData(Hash, static_cast<PUCHAR>(User->User.Sid), GetLengthSid(User->User.Sid), 0);
        if (NT_SUCCESS(NtStatus))
        {
            NtStatus = BCryptHashData(Hash,
                                      reinterpret_cast<PUCHAR>(const_cast<PWSTR>(FamilyName)),
                                      static_cast<ULONG>(wcslen(FamilyName) * sizeof(*FamilyName)),
                                      0);
        }
        if (NT_SUCCESS(NtStatus))
            NtStatus = BCryptFinishHash(Hash, Digest, sizeof(Digest), 0);

        if (NT_SUCCESS(NtStatus))
        {
            Id->Data1 = (static_cast<ULONG>(Digest[0]) << 24) | (static_cast<ULONG>(Digest[1]) << 16) |
                        (static_cast<ULONG>(Digest[2]) << 8) | Digest[3];
            Id->Data2 = static_cast<USHORT>((Digest[4] << 8) | Digest[5]);
            Id->Data3 = static_cast<USHORT>((Digest[6] << 8) | Digest[7]);
            CopyMemory(Id->Data4, &Digest[8], sizeof(Id->Data4));
        }
        else
        {
            Status = AcEasNtError(NtStatus);
        }

        if (Hash)
            BCryptDestroyHash(Hash);
        if (Algorithm)
            BCryptCloseAlgorithmProvider(Algorithm, 0);
        if (Domain)
            LsaFreeMemory(Domain);
        if (Policy)
            LsaClose(Policy);
        CoTaskMemFree(User);
        return Status;
    }

    /* Bound to the apartment that made it, like the factory */
    class EasClientDeviceInformation final
        : public rt::Object<EasClientDeviceInformation, weas::IEasClientDeviceInformation, weas::IEasClientDeviceInformation2>
    {
    public:
        static PCWSTR ClassName() noexcept { return L"Windows.Security.ExchangeActiveSyncProvisioning.EasClientDeviceInformation"; }

        static std::span<const IID>
        IidList() noexcept
        {
            static const IID List[] = { __uuidof(weas::IEasClientDeviceInformation), __uuidof(IWeakReferenceSource),
                                        __uuidof(weas::IEasClientDeviceInformation2), __uuidof(IInspectable) };
            return List;
        }

        bool Agile() noexcept { return false; }

        /* Unique to the user, the machine and the calling package; unpackaged callers have no id */
        STDMETHODIMP
        get_Id(
            _Out_ GUID *Value) override
        {
            PWSTR FamilyName;
            HRESULT Status;

            ZeroMemory(Value, sizeof(*Value));
            Status = AcEasCallerFamilyName(&FamilyName);
            if (SUCCEEDED(Status))
                Status = AcEasHashId(FamilyName, Value);
            CoTaskMemFree(FamilyName);
            return Status;
        }

        STDMETHODIMP
        get_OperatingSystem(
            _Outptr_result_maybenull_ HSTRING *Value) override
        {
            *Value = nullptr;
            return AcEasMakeString(L"WINDOWS", Value);
        }

        STDMETHODIMP
        get_FriendlyName(
            _Outptr_result_maybenull_ HSTRING *Value) override
        {
            WCHAR Text[AcEasTextChars];
            DWORD Size = AcEasTextChars;

            *Value = nullptr;
            ZeroMemory(Text, sizeof(Text));
            if (!GetComputerNameW(Text, &Size))
                return AcEasLastError();
            return AcEasMakeString(Text, Value);
        }

        STDMETHODIMP
        get_SystemManufacturer(
            _Outptr_result_maybenull_ HSTRING *Value) override
        {
            return QueryBios(L"SystemManufacturer", Value);
        }

        STDMETHODIMP
        get_SystemProductName(
            _Outptr_result_maybenull_ HSTRING *Value) override
        {
            return QueryBios(L"SystemProductName", Value);
        }

        STDMETHODIMP
        get_SystemSku(
            _Outptr_result_maybenull_ HSTRING *Value) override
        {
            return QueryBios(L"SystemSKU", Value);
        }

        /* Neither version is reported */
        STDMETHODIMP
        get_SystemHardwareVersion(
            _Outptr_result_maybenull_ HSTRING *Value) override
        {
            *Value = nullptr;
            return S_OK;
        }

        STDMETHODIMP
        get_SystemFirmwareVersion(
            _Outptr_result_maybenull_ HSTRING *Value) override
        {
            *Value = nullptr;
            return S_OK;
        }

    private:
        HRESULT
        QueryBios(
            _In_ PCWSTR Name,
            _Outptr_result_maybenull_ HSTRING *Value) noexcept
        {
            WCHAR Text[AcEasTextChars];

            *Value = nullptr;
            AcEasReadBios(Name, Text);
            return AcEasMakeString(Text, Value);
        }
    };

    class EasClientDeviceInformationFactory final : public rt::ActivationFactory<EasClientDeviceInformationFactory>
    {
    public:
        static PCWSTR ClassName() noexcept { return L"Windows.Security.ExchangeActiveSyncProvisioning.EasClientDeviceInformation"; }

        static std::span<const IID>
        IidList() noexcept
        {
            static const IID List[] = { __uuidof(IActivationFactory) };
            return List;
        }

        bool Agile() noexcept { return false; }

        STDMETHODIMP
        GetRuntimeClassName(
            _Outptr_result_maybenull_ HSTRING *ClassName) override
        {
            *ClassName = nullptr;
            RoOriginateError(E_ILLEGAL_METHOD_CALL, nullptr);
            return E_ILLEGAL_METHOD_CALL;
        }

        STDMETHODIMP
        ActivateInstance(
            _Outptr_ IInspectable **Instance) override
        {
            return rt::MakeAs<IInspectable>(new (std::nothrow) EasClientDeviceInformation(), Instance);
        }
    };
}

HRESULT
AcCreateEasClientDeviceInformationFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<EasClientDeviceInformationFactory>(Factory);
}
