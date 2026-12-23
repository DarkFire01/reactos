/*
 * PROJECT:     ReactOS Application Model Core
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Windows.System.UserProfile.AdvertisingManager
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "appcore.hpp"
#include <sddl.h>
#include <windows.system.userprofile.h>

namespace wsup = ABI::Windows::System::UserProfile;

/* Advertising id store of kernel.appcore */
typedef HRESULT (WINAPI *AC_QUERY_ID_STATUS)(PCWSTR, PDWORD, PDWORD);
typedef HRESULT (WINAPI *AC_QUERY_ID)(PCWSTR, PWSTR, UINT32);
typedef HRESULT (WINAPI *AC_CREATE_ID)(PCWSTR);

typedef HRESULT (WINAPI *AC_QUERY_USER_TOKEN)(UINT64, PHANDLE);

namespace
{
    /* The id is 32 hex digits */
    constexpr UINT32 AcAdvIdChars = 33;

    /* AdvertisingIdStatus value of an id the user allows */
    constexpr DWORD AcAdvAllowed = 1;

    /* Status a fresh query starts from, which is neither allowed nor denied */
    constexpr DWORD AcAdvUnknown = 2;

    /* IID of the user manager statics, the interface its factory is asked for */
    constexpr IID AcUserManagerStaticsIid = { 0x252e7f79, 0xacfa, 0x4ea2, { 0x9a, 0x7e, 0xfa, 0x27, 0xa8, 0xa4, 0xd3, 0xd9 } };

    struct AcAdvStore
    {
        AC_QUERY_ID_STATUS QueryStatus;
        AC_QUERY_ID QueryId;
        AC_CREATE_ID CreateId;
    };

    AcAdvStore
    AcAdvResolveStore(VOID) noexcept
    {
        HMODULE Module = LoadLibraryExW(L"kernel.appcore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        AcAdvStore Store = {};

        if (Module)
        {
            Store.QueryStatus = reinterpret_cast<AC_QUERY_ID_STATUS>(GetProcAddress(Module, "QueryAdvertisingIdStatusForUser"));
            Store.QueryId = reinterpret_cast<AC_QUERY_ID>(GetProcAddress(Module, "QueryAdvertisingId"));
            Store.CreateId = reinterpret_cast<AC_CREATE_ID>(GetProcAddress(Module, "CreateNewAdvertisingId"));
        }
        return Store;
    }

    /* kernel.appcore ships with the system; a missing export fails the call instead of the process */
    const AcAdvStore *
    AcAdvGetStore(VOID) noexcept
    {
        static const AcAdvStore Store = AcAdvResolveStore();

        return (Store.QueryStatus && Store.QueryId && Store.CreateId) ? &Store : nullptr;
    }

    PCWSTR
    AcAdvSidText(
        _In_opt_ HSTRING Sid) noexcept
    {
        return Sid ? WindowsGetStringRawBuffer(Sid, nullptr) : nullptr;
    }

    /* A new id is made only while the user allows one */
    HRESULT
    AcAdvCreateId(
        _In_ const AcAdvStore *Store,
        _In_opt_ PCWSTR Sid) noexcept
    {
        DWORD State = AcAdvUnknown;
        HRESULT Status;

        Status = Store->QueryStatus(Sid, &State, nullptr);
        if (FAILED(Status))
            return Status;
        if (State != AcAdvAllowed)
            return E_UNEXPECTED;
        return Store->CreateId(Sid);
    }

    /* The id of a user, or of the caller when Sid is null; empty while the user turns ids off */
    HRESULT
    AcAdvQueryId(
        _In_opt_ HSTRING Sid,
        _Outptr_result_maybenull_ HSTRING *Value) noexcept
    {
        const AcAdvStore *Store;
        WCHAR Id[AcAdvIdChars];
        DWORD State = AcAdvUnknown;
        DWORD Reason = 0;
        PCWSTR SidText;
        HRESULT Status;

        if (!Value)
            return E_INVALIDARG;
        ZeroMemory(Id, sizeof(Id));
        Status = WindowsCreateString(nullptr, 0, Value);
        if (FAILED(Status))
            return Status;

        Store = AcAdvGetStore();
        if (!Store)
            return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
        SidText = AcAdvSidText(Sid);
        Status = Store->QueryStatus(SidText, &State, &Reason);
        if (FAILED(Status))
            return Status;
        if (State != AcAdvAllowed)
            return S_OK;

        Status = Store->QueryId(SidText, Id, AcAdvIdChars);
        if (Status == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND))
        {
            Status = AcAdvCreateId(Store, SidText);
            if (FAILED(Status))
                return Status;
            Status = Store->QueryId(SidText, Id, AcAdvIdChars);
        }
        if (FAILED(Status))
            return Status;
        return WindowsCreateString(Id, static_cast<UINT32>(wcslen(Id)), Value);
    }

    AC_QUERY_USER_TOKEN
    AcAdvResolveUserToken(VOID) noexcept
    {
        HMODULE Module = LoadLibraryExW(L"usermgrcli.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);

        return Module ? reinterpret_cast<AC_QUERY_USER_TOKEN>(GetProcAddress(Module, "UMgrQueryUserToken")) : nullptr;
    }

    /* Without the user manager client this fails the way its delay load stub does */
    HRESULT
    AcAdvQueryUserToken(
        _In_ UINT64 Context,
        _Out_ PHANDLE Token) noexcept
    {
        static const AC_QUERY_USER_TOKEN QueryToken = AcAdvResolveUserToken();

        *Token = nullptr;
        if (!QueryToken)
            return E_FAIL;
        return QueryToken(Context, Token);
    }

    /* TOKEN_USER of a token; a token that cannot answer ends the process */
    std::unique_ptr<BYTE[]>
    AcAdvTokenUser(
        _In_ HANDLE Token) noexcept
    {
        std::unique_ptr<BYTE[]> Buffer;
        DWORD Size = 0;

        if (!GetTokenInformation(Token, TokenUser, nullptr, 0, &Size) && GetLastError() != ERROR_INSUFFICIENT_BUFFER)
            AcFailFast(HRESULT_FROM_WIN32(GetLastError()));
        Buffer.reset(new (std::nothrow) BYTE[Size]);
        if (!Buffer)
            AcFailFast(E_OUTOFMEMORY);
        if (!GetTokenInformation(Token, TokenUser, Buffer.get(), Size, &Size))
            AcFailFast(HRESULT_FROM_WIN32(GetLastError()));
        return Buffer;
    }

    /* String SID of a Windows.System.User, found through its user manager context */
    HRESULT
    AcAdvUserSid(
        _In_ ws::IUser *User,
        _Out_ rt::String &Sid) noexcept
    {
        const rt::StringReference Name(L"Windows.System.Internal.UserManager");
        rt::ComPtr<IUserContextStatics> Users;
        rt::ComPtr<IInspectable> Factory;
        std::unique_ptr<BYTE[]> Owner;
        HANDLE Token = nullptr;
        UINT64 Context = 0;
        PWSTR Text = nullptr;
        HRESULT Status;

        Status = RoGetActivationFactory(Name.Get(), AcUserManagerStaticsIid, Factory.PutVoid());
        if (FAILED(Status))
            return Status;
        Status = Factory->QueryInterface(__uuidof(IUserContextStatics), Users.PutVoid());
        if (FAILED(Status))
            return Status;
        Status = Users->GetContextFromUser(User, &Context);
        if (FAILED(Status))
            return Status;
        Status = AcAdvQueryUserToken(Context, &Token);
        if (FAILED(Status))
        {
            if (Token)
                CloseHandle(Token);
            return Status;
        }

        Owner = AcAdvTokenUser(Token);
        if (!ConvertSidToStringSidW(reinterpret_cast<PTOKEN_USER>(Owner.get())->User.Sid, &Text))
            Status = HRESULT_FROM_WIN32(GetLastError());
        else
            Status = Sid.Set(Text);
        if (Text)
            LocalFree(Text);
        if (Token)
            CloseHandle(Token);
        return Status;
    }

    class AdvertisingManagerForUser final : public rt::Object<AdvertisingManagerForUser, wsup::IAdvertisingManagerForUser>
    {
    public:
        static PCWSTR ClassName() noexcept { return L"Windows.System.UserProfile.AdvertisingManagerForUser"; }

        AdvertisingManagerForUser(
            _In_ ws::IUser *User,
            _Inout_ rt::String &&Sid) noexcept : m_User(User), m_Sid(std::move(Sid))
        {
        }

        STDMETHODIMP
        get_AdvertisingId(
            _Outptr_result_maybenull_ HSTRING *Value) override
        {
            if (!Value)
                return E_INVALIDARG;
            return AcAdvQueryId(m_Sid.Get(), Value);
        }

        STDMETHODIMP
        get_User(
            _Outptr_result_maybenull_ ws::IUser **Value) override
        {
            if (!Value)
                return E_INVALIDARG;
            *Value = m_User.Get();
            if (*Value)
                (*Value)->AddRef();
            return S_OK;
        }

    private:
        rt::ComPtr<ws::IUser> m_User;
        rt::String m_Sid;
    };

    class AdvertisingManager final
        : public rt::ActivationFactory<AdvertisingManager, wsup::IAdvertisingManagerStatics, wsup::IAdvertisingManagerStatics2>
    {
    public:
        static PCWSTR ClassName() noexcept { return L"Windows.System.UserProfile.AdvertisingManager"; }

        STDMETHODIMP
        ActivateInstance(
            _Outptr_ IInspectable **Instance) override
        {
            *Instance = nullptr;
            RoOriginateError(E_NOTIMPL, nullptr);
            return E_NOTIMPL;
        }

        STDMETHODIMP
        get_AdvertisingId(
            _Outptr_result_maybenull_ HSTRING *Value) override
        {
            return AcAdvQueryId(nullptr, Value);
        }

        STDMETHODIMP
        GetForUser(
            _In_ ws::IUser *User,
            _Outptr_ wsup::IAdvertisingManagerForUser **Value) override
        {
            AdvertisingManagerForUser *Created;
            rt::String Sid;
            HRESULT Status;

            if (!User || !Value)
                return E_INVALIDARG;
            Status = AcAdvUserSid(User, Sid);
            if (FAILED(Status))
                return Status;

            Created = new (std::nothrow) AdvertisingManagerForUser(User, std::move(Sid));
            if (!Created)
                return E_OUTOFMEMORY;
            *Value = Created;
            return S_OK;
        }
    };
}

HRESULT
AcCreateAdvertisingManagerFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<AdvertisingManager>(Factory);
}
