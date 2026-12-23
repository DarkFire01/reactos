/*
 * PROJECT:     ReactOS Windows.ApplicationModel
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.ApplicationModel.DesignMode
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#define WIN32_NO_STATUS
#include "applicationmodel.hpp"
#undef WIN32_NO_STATUS
#include <ntstatus.h>

#define NTOS_MODE_USER
extern "C"
{
#include <ndk/rtlfuncs.h>
#include <ndk/sefuncs.h>
#include <ndk/setypes.h>
}

namespace
{
    /* Token security attributes a designer host puts on the process it starts */
    const WCHAR DesignModeAttribute[] = L"WIN://DESIGN_MODE";
    const WCHAR DesignMode2Attribute[] = L"WIN://DESIGN_MODE_V2";

    /* What the process token says, worked out on first use; Unknown is never kept */
    enum class TokenDesign : LONG
    {
        Unknown = 0,
        Classic = 1,
        Version2 = 2,
        Off = 3
    };

    std::atomic<LONG> ProcessDesign{ static_cast<LONG>(TokenDesign::Unknown) };

    /**
     * @brief
     * Tells whether Token carries the security attribute Name with at least one value.
     * A token without the attribute is not an error.
     */
    HRESULT
    HasTokenAttribute(
        _In_ HANDLE Token,
        _In_ PCWSTR Name,
        _Out_ bool *Present)
    {
        UNICODE_STRING Attribute;
        ULONG Needed = 0;
        NTSTATUS Status;

        *Present = false;
        RtlInitUnicodeString(&Attribute, Name);
        Status = NtQuerySecurityAttributesToken(Token, &Attribute, 1, nullptr, 0, &Needed);
        if (Status == STATUS_NOT_FOUND)
            return S_OK;

        std::unique_ptr<BYTE[]> Buffer(new (std::nothrow) BYTE[Needed ? Needed : 1]);
        if (!Buffer)
            return E_OUTOFMEMORY;
        Status = NtQuerySecurityAttributesToken(Token, &Attribute, 1, Buffer.get(), Needed, &Needed);
        if (!NT_SUCCESS(Status))
            return HRESULT_FROM_WIN32(RtlNtStatusToDosError(Status));

        *Present = reinterpret_cast<PTOKEN_SECURITY_ATTRIBUTES_INFORMATION>(Buffer.get())->AttributeCount != 0;
        return S_OK;
    }

    /* Reads the process token once it answers; a failed read is tried again next time */
    HRESULT
    ProcessDesignState(
        _Out_ TokenDesign *State)
    {
        bool Present;
        HRESULT Status;

        *State = static_cast<TokenDesign>(ProcessDesign.load());
        if (*State != TokenDesign::Unknown)
            return S_OK;

        Status = HasTokenAttribute(NtCurrentProcessToken(), DesignMode2Attribute, &Present);
        if (FAILED(Status))
            return Status;
        if (!Present)
        {
            Status = HasTokenAttribute(NtCurrentProcessToken(), DesignModeAttribute, &Present);
            if (FAILED(Status))
                return Status;
            *State = Present ? TokenDesign::Classic : TokenDesign::Off;
        }
        else
        {
            *State = TokenDesign::Version2;
        }

        ProcessDesign.store(static_cast<LONG>(*State));
        return S_OK;
    }

    /* A thread impersonating a designer client counts as in design mode too */
    bool
    IsImpersonating()
    {
        return NtCurrentTeb()->IsImpersonating != 0;
    }

    /* Either design mode, from the process token or else the impersonation token */
    HRESULT
    QueryDesignMode(
        _Out_ bool *Enabled)
    {
        TokenDesign State;
        HRESULT Status;

        *Enabled = false;
        Status = ProcessDesignState(&State);
        if (FAILED(Status))
            return Status;
        if (State == TokenDesign::Version2 || State == TokenDesign::Classic)
        {
            *Enabled = true;
            return S_OK;
        }
        if (!IsImpersonating())
            return S_OK;

        Status = HasTokenAttribute(NtCurrentThreadToken(), DesignMode2Attribute, Enabled);
        if (FAILED(Status) || *Enabled)
            return Status;
        return HasTokenAttribute(NtCurrentThreadToken(), DesignModeAttribute, Enabled);
    }

    /* Only the second design mode */
    HRESULT
    QueryDesignMode2(
        _Out_ bool *Enabled)
    {
        TokenDesign State;
        HRESULT Status;

        *Enabled = false;
        Status = ProcessDesignState(&State);
        if (FAILED(Status))
            return Status;
        if (State == TokenDesign::Version2)
        {
            *Enabled = true;
            return S_OK;
        }
        if (!IsImpersonating())
            return S_OK;
        return HasTokenAttribute(NtCurrentThreadToken(), DesignMode2Attribute, Enabled);
    }

    class DesignModeStatics final
        : public rt::ActivationFactory<DesignModeStatics, wam::IDesignModeStatics, wam::IDesignModeStatics2>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.DesignMode"; }

        STDMETHODIMP
        ActivateInstance(
            IInspectable **Instance) override
        {
            if (!Instance)
                return E_INVALIDARG;
            *Instance = nullptr;
            return E_NOTIMPL;
        }

        STDMETHODIMP
        get_DesignModeEnabled(
            boolean *Value) override
        {
            bool Enabled;

            if (!Value)
                return E_INVALIDARG;
            *Value = FALSE;
            const HRESULT Status = QueryDesignMode(&Enabled);
            if (FAILED(Status))
                return Status;
            *Value = Enabled;
            return S_OK;
        }

        STDMETHODIMP
        get_DesignMode2Enabled(
            boolean *Value) override
        {
            bool Enabled;

            if (!Value)
                return E_INVALIDARG;
            *Value = FALSE;
            const HRESULT Status = QueryDesignMode2(&Enabled);
            if (FAILED(Status))
                return Status;
            *Value = Enabled;
            return S_OK;
        }
    };
}

HRESULT
AmCreateDesignModeFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<DesignModeStatics>(Factory);
}
