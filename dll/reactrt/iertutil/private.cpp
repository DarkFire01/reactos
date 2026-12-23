/*
 * PROJECT:     ReactOS Internet Runtime Utilities
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Private exports of iertutil.dll used by other system components
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "iertutil.hpp"
#include <shlwapi.h>

/* Creates the permanent security manager a web platform host registers; the manager interface is private */
typedef HRESULT (WINAPI *IU_SECURITY_MANAGER_FACTORY)(_Outptr_ IUnknown **Manager);

namespace
{
    IU_SECURITY_MANAGER_FACTORY volatile SecurityManagerFactory;

    /* Result buffer of a pluggable protocol combine, in characters */
    const DWORD CombineBufferLength = 2084 + 1;

    /* Combine options */
    const DWORD CombineMhtmlKeepsKnownSchemes = 0x1;

    /* What a URI made from a protocol handler's combined text is parsed with */
    const DWORD HandlerResultFlags = Uri_CREATE_ALLOW_RELATIVE | Uri_CREATE_ALLOW_IMPLICIT_FILE_SCHEME |
                                     Uri_CREATE_NO_CANONICALIZE | Uri_CREATE_FILE_USE_DOS_PATH |
                                     Uri_CREATE_NO_DECODE_EXTRA_INFO | Uri_CREATE_CRACK_UNKNOWN_SCHEMES |
                                     Uri_CREATE_PRE_PROCESS_HTML_URI | Uri_CREATE_IE_SETTINGS;

    /* Schemes the internal combine handles itself, so a protocol handler is never asked */
    BOOLEAN
    IsBuiltInScheme(
        _In_ DWORD Scheme)
    {
        switch (Scheme)
        {
            case URL_SCHEME_FTP:
            case URL_SCHEME_HTTP:
            case URL_SCHEME_FILE:
            case URL_SCHEME_HTTPS:
            case URL_SCHEME_LOCAL:
                return TRUE;
            default:
                return FALSE;
        }
    }

    /* True when Text starts with Prefix, ignoring case */
    BOOLEAN
    HasPrefix(
        _In_ const wchar_t *Text,
        _In_ const wchar_t *Prefix)
    {
        return _wcsnicmp(Text, Prefix, wcslen(Prefix)) == 0;
    }

    /* Whether a scheme other than mk: has a protocol handler of its own in the browser */
    BOOLEAN
    IsHandledProtocol(
        _In_ const wchar_t *Text)
    {
        static const wchar_t *const Owned[] = { L"http", L"file", L"ftp", L"https", L"local" };

        for (const wchar_t *Name : Owned)
        {
            const size_t Length = wcslen(Name);
            if (_wcsnicmp(Text, Name, Length) == 0 && (Text[Length] == L':' || Text[Length] == L'\0'))
                return TRUE;
        }
        return FALSE;
    }

    /* The absolute form of a URI when it has one, otherwise its raw text */
    HRESULT
    UriText(
        _In_ IUri *Uri,
        _In_ DWORD Properties,
        _Outptr_result_maybenull_ BSTR *Text)
    {
        *Text = nullptr;
        if (Properties & Uri_HAS_ABSOLUTE_URI)
            return Uri->GetAbsoluteUri(Text);
        return Uri->GetRawUri(Text);
    }

    /*
     * Decides whether the base URI's pluggable protocol handler combines this pair instead of the
     * built in rules. Only schemes the browser does not own are offered, with a few legacy forms kept away.
     */
    HRESULT
    WantsProtocolHandler(
        _In_ IUri *Base,
        _In_ IUri *Relative,
        _In_ DWORD Options,
        _In_ BOOLEAN HaveHandler,
        _Out_ BOOLEAN *Wanted,
        _Outptr_result_maybenull_ BSTR *BaseText,
        _Outptr_result_maybenull_ BSTR *RelativeText)
    {
        DWORD BaseProperties = 0, RelativeProperties = 0, BaseScheme = URL_SCHEME_UNKNOWN;

        *Wanted = FALSE;
        *BaseText = nullptr;
        *RelativeText = nullptr;

        HRESULT Status = Base->GetScheme(&BaseScheme);
        if (SUCCEEDED(Status))
            Status = Base->GetProperties(&BaseProperties);
        if (SUCCEEDED(Status))
            Status = Relative->GetProperties(&RelativeProperties);
        if (FAILED(Status))
            return Status;

        const DWORD Reachable = Uri_HAS_ABSOLUTE_URI | Uri_HAS_QUERY;
        if (!(BaseProperties & Uri_HAS_RAW_URI) || IsBuiltInScheme(BaseScheme) ||
            !(BaseProperties & Reachable) || !(RelativeProperties & Reachable))
        {
            return S_OK;
        }

        Status = UriText(Base, BaseProperties, BaseText);
        if (FAILED(Status))
            return Status;
        if (SysStringLen(*BaseText) == 0 || IsHandledProtocol(*BaseText))
            return S_OK;
        if (!HaveHandler)
            return S_OK;

        Status = UriText(Relative, RelativeProperties, RelativeText);
        if (FAILED(Status))
            return Status;

        const wchar_t *Reference = *RelativeText ? *RelativeText : L"";
        const UINT ReferenceLength = SysStringLen(*RelativeText);

        if (ReferenceLength < 3)
        {
            /* ms-help: keeps its own base for an empty or current directory reference */
            if (HasPrefix(*BaseText, L"ms-help:") &&
                (ReferenceLength == 0 || wcscmp(Reference, L".") == 0 || wcscmp(Reference, L"./") == 0))
            {
                return S_OK;
            }
        }
        else if (!(Options & CombineMhtmlKeepsKnownSchemes))
        {
            if (HasPrefix(*BaseText, L"mk:"))
                return S_OK;
        }
        else
        {
            DWORD ReferenceScheme = URL_SCHEME_UNKNOWN;
            if (SUCCEEDED(Relative->GetScheme(&ReferenceScheme)) && IsBuiltInScheme(ReferenceScheme) &&
                HasPrefix(*BaseText, L"mhtml:"))
            {
                return S_OK;
            }
        }

        *Wanted = TRUE;
        return S_OK;
    }

    /* Lets a protocol handler combine the texts; S_FALSE means it asked for the default rules */
    HRESULT
    CombineWithHandler(
        _In_ IInternetProtocolInfo *ProtocolInfo,
        _In_ BSTR BaseText,
        _In_ BSTR RelativeText,
        _In_ DWORD CombineFlags,
        _In_ BOOLEAN GrowBuffer,
        _Outptr_ IUri **Combined)
    {
        std::vector<wchar_t> Result;
        DWORD Needed = 0;

        try
        {
            Result.resize(CombineBufferLength);
        }
        catch (const std::bad_alloc &)
        {
            return E_OUTOFMEMORY;
        }

        const wchar_t *BaseUrl = BaseText ? BaseText : L"";
        const wchar_t *RelativeUrl = RelativeText ? RelativeText : L"";
        HRESULT Status = ProtocolInfo->CombineUrl(BaseUrl, RelativeUrl, CombineFlags, Result.data(),
                                                  CombineBufferLength, &Needed, 0);
        if (Status == E_POINTER && GrowBuffer)
        {
            try
            {
                Result.assign(Needed ? Needed : 1, L'\0');
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
            Status = ProtocolInfo->CombineUrl(BaseUrl, RelativeUrl, CombineFlags, Result.data(),
                                              static_cast<DWORD>(Result.size()), &Needed, 0);
        }

        if (Status == INET_E_USE_DEFAULT_PROTOCOLHANDLER)
            return S_FALSE;
        if (Status != S_OK)
            return FAILED(Status) ? Status : E_FAIL;
        return CreateUri(Result.data(), HandlerResultFlags, 0, Combined);
    }
}

/**
 * @brief
 * Combines a base and a relative URI the way CoInternetCombineIUri does, with the caller choosing
 * whether a pluggable protocol handler gets the first say.
 *
 * @param[in] ProtocolInfo
 * Handler for the base URI's scheme, or NULL.
 *
 * @param[in] NoHandlerLookup
 * TRUE when the caller did not look for a handler, so a missing one is not an error.
 */
extern "C"
HRESULT
WINAPI
PrivateCoInternetCombineIUri(
    _In_opt_ IUri *Base,
    _In_opt_ IUri *Relative,
    _In_ DWORD CombineFlags,
    _Outptr_ IUri **Combined,
    _In_ DWORD Options,
    _In_opt_ IInternetProtocolInfo *ProtocolInfo,
    _In_ BOOL NoHandlerLookup,
    _In_ DWORD Retry)
{
    BSTR BaseText = nullptr, RelativeText = nullptr;
    BOOLEAN Wanted = FALSE;
    HRESULT Status;

    if (!Combined)
        return E_INVALIDARG;
    *Combined = nullptr;
    if (!Base || !Relative)
        return E_INVALIDARG;

    Status = WantsProtocolHandler(Base, Relative, Options, ProtocolInfo || !NoHandlerLookup, &Wanted, &BaseText,
                                  &RelativeText);
    if (SUCCEEDED(Status) && Wanted)
    {
        if (!ProtocolInfo)
            Status = E_OUTOFMEMORY;
        else
            Status = CombineWithHandler(ProtocolInfo, BaseText, RelativeText, CombineFlags, (Retry & 1) != 0, Combined);
        Wanted = Status != S_FALSE;
    }
    SysFreeString(BaseText);
    SysFreeString(RelativeText);

    if (SUCCEEDED(Status) && !Wanted)
        Status = CoInternetCombineIUri(Base, Relative, CombineFlags, Combined, 0);
    if (SUCCEEDED(Status) && !*Combined)
        Status = E_FAIL;
    return Status;
}

/**
 * @brief
 * The factory registered with SetWebPlatformSecurityManagerFactoryCallback, or NULL.
 */
extern "C"
IU_SECURITY_MANAGER_FACTORY
WINAPI
GetWebPlatformSecurityManagerFactoryCallback(VOID)
{
    return SecurityManagerFactory;
}

/**
 * @brief
 * Registers the factory a web platform host uses for its permanent security manager; NULL removes it.
 *
 * @return
 * S_OK, or S_FALSE when another thread changed the factory at the same moment and won.
 */
extern "C"
HRESULT
WINAPI
SetWebPlatformSecurityManagerFactoryCallback(
    _In_opt_ IU_SECURITY_MANAGER_FACTORY Factory)
{
    IU_SECURITY_MANAGER_FACTORY Seen = SecurityManagerFactory;
    PVOID Before = InterlockedCompareExchangePointer(reinterpret_cast<PVOID volatile *>(&SecurityManagerFactory),
                                                     reinterpret_cast<PVOID>(Factory), reinterpret_cast<PVOID>(Seen));
    return Before == reinterpret_cast<PVOID>(Seen) ? S_OK : S_FALSE;
}
