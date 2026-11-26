/*
 * PROJECT:     ReactOS WebAuthn API
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Web Authentication client API without any authenticator
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include <rpc.h>
#include <webauthn.h>

/*
 * ReactOS has no platform authenticator, no CTAP transport and no WebAuthn
 * UI. Requests are checked the way Windows checks them and then fail the way
 * Windows fails when no authenticator device can be found.
 */

/*
 * Version 1 keeps Chromium on this API, so it does not start its own HID, BLE
 * or hybrid discovery, while claiming no features beyond the baseline set.
 */
#define WA_REPORTED_API_VERSION WEBAUTHN_API_VERSION_1

/* W3C DOMException codes returned by WebAuthNGetW3CExceptionDOMError */
#define WA_DOM_UNKNOWN_ERROR        ((HRESULT)0x80700000)
#define WA_DOM_NOT_SUPPORTED_ERROR  ((HRESULT)0x80700009)
#define WA_DOM_INVALID_STATE_ERROR  ((HRESULT)0x8070000B)
#define WA_DOM_CONSTRAINT_ERROR     ((HRESULT)0x8070001A)
#define WA_DOM_NOT_ALLOWED_ERROR    ((HRESULT)0x80700023)

/* Windows runs one ceremony per process and turns the next one away */
static LONG WaCeremonyActive;

static
PCWSTR
WaClassifyError(
    _In_ HRESULT Result,
    _Out_opt_ HRESULT *DomError)
{
    PCWSTR Name;
    HRESULT Dom;

    switch (Result)
    {
        case S_OK:
            Name = L"Success";
            Dom = S_OK;
            break;

        case NTE_EXISTS:
            Name = L"InvalidStateError";
            Dom = WA_DOM_INVALID_STATE_ERROR;
            break;

        case HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED):
        case NTE_NOT_SUPPORTED:
        case NTE_TOKEN_KEYSET_STORAGE_FULL:
            Name = L"ConstraintError";
            Dom = WA_DOM_CONSTRAINT_ERROR;
            break;

        case NTE_INVALID_PARAMETER:
            Name = L"NotSupportedError";
            Dom = WA_DOM_NOT_SUPPORTED_ERROR;
            break;

        case NTE_DEVICE_NOT_FOUND:
        case NTE_NOT_FOUND:
        case HRESULT_FROM_WIN32(ERROR_CANCELLED):
        case NTE_USER_CANCELLED:
        case HRESULT_FROM_WIN32(ERROR_TIMEOUT):
            Name = L"NotAllowedError";
            Dom = WA_DOM_NOT_ALLOWED_ERROR;
            break;

        default:
            Name = L"UnknownError";
            Dom = WA_DOM_UNKNOWN_ERROR;
            break;
    }

    if (DomError)
        *DomError = Dom;

    return Name;
}

static
VOID
WaFreeBlock(
    _In_opt_ PVOID Block)
{
    if (Block)
        LocalFree(Block);
}

DWORD
WINAPI
WebAuthNGetApiVersionNumber(VOID)
{
    return WA_REPORTED_API_VERSION;
}

HRESULT
WINAPI
WebAuthNIsUserVerifyingPlatformAuthenticatorAvailable(
    _Out_ BOOL *pbIsUserVerifyingPlatformAuthenticatorAvailable)
{
    if (pbIsUserVerifyingPlatformAuthenticatorAvailable)
        *pbIsUserVerifyingPlatformAuthenticatorAvailable = FALSE;

    return S_OK;
}

static
BOOL
WaIsClientDataValid(
    _In_opt_ PCWEBAUTHN_CLIENT_DATA ClientData)
{
    return ClientData &&
           ClientData->dwVersion >= WEBAUTHN_CLIENT_DATA_CURRENT_VERSION &&
           ClientData->pwszHashAlgId &&
           ClientData->pbClientDataJSON &&
           ClientData->cbClientDataJSON;
}

HRESULT
WINAPI
WebAuthNAuthenticatorMakeCredential(
    _In_ HWND hWnd,
    _In_ PCWEBAUTHN_RP_ENTITY_INFORMATION pRpInformation,
    _In_ PCWEBAUTHN_USER_ENTITY_INFORMATION pUserInformation,
    _In_ PCWEBAUTHN_COSE_CREDENTIAL_PARAMETERS pPubKeyCredParams,
    _In_ PCWEBAUTHN_CLIENT_DATA pWebAuthNClientData,
    _In_opt_ PCWEBAUTHN_AUTHENTICATOR_MAKE_CREDENTIAL_OPTIONS pWebAuthNMakeCredentialOptions,
    _Outptr_result_maybenull_ PWEBAUTHN_CREDENTIAL_ATTESTATION *ppWebAuthNCredentialAttestation)
{
    PCWEBAUTHN_AUTHENTICATOR_MAKE_CREDENTIAL_OPTIONS Options = pWebAuthNMakeCredentialOptions;
    HRESULT Result;

    *ppWebAuthNCredentialAttestation = NULL;

    if (!pRpInformation ||
        pRpInformation->dwVersion < WEBAUTHN_RP_ENTITY_INFORMATION_CURRENT_VERSION ||
        !pRpInformation->pwszId)
    {
        return NTE_INVALID_PARAMETER;
    }

    if (!pUserInformation ||
        pUserInformation->dwVersion < WEBAUTHN_USER_ENTITY_INFORMATION_CURRENT_VERSION ||
        !pUserInformation->cbId ||
        !pUserInformation->pbId)
    {
        return NTE_INVALID_PARAMETER;
    }

    if (!pPubKeyCredParams ||
        !pPubKeyCredParams->cCredentialParameters ||
        !pPubKeyCredParams->pCredentialParameters)
    {
        return NTE_INVALID_PARAMETER;
    }

    if (!WaIsClientDataValid(pWebAuthNClientData) || !hWnd)
        return NTE_INVALID_PARAMETER;

    if (Options && Options->dwVersion < WEBAUTHN_AUTHENTICATOR_MAKE_CREDENTIAL_OPTIONS_VERSION_1)
        return NTE_INVALID_PARAMETER;

    if (InterlockedExchange(&WaCeremonyActive, TRUE))
        return HRESULT_FROM_WIN32(RPC_S_CALL_IN_PROGRESS);

    /* A large blob can only live in a resident credential */
    if (Options &&
        Options->dwVersion >= WEBAUTHN_AUTHENTICATOR_MAKE_CREDENTIAL_OPTIONS_VERSION_4 &&
        Options->dwLargeBlobSupport != WEBAUTHN_LARGE_BLOB_SUPPORT_NONE &&
        !Options->bRequireResidentKey)
    {
        Result = NTE_INVALID_PARAMETER;
    }
    else
    {
        Result = NTE_DEVICE_NOT_FOUND;
    }

    InterlockedExchange(&WaCeremonyActive, FALSE);
    return Result;
}

HRESULT
WINAPI
WebAuthNAuthenticatorGetAssertion(
    _In_ HWND hWnd,
    _In_ LPCWSTR pwszRpId,
    _In_ PCWEBAUTHN_CLIENT_DATA pWebAuthNClientData,
    _In_opt_ PCWEBAUTHN_AUTHENTICATOR_GET_ASSERTION_OPTIONS pWebAuthNGetAssertionOptions,
    _Outptr_result_maybenull_ PWEBAUTHN_ASSERTION *ppWebAuthNAssertion)
{
    PCWEBAUTHN_AUTHENTICATOR_GET_ASSERTION_OPTIONS Options = pWebAuthNGetAssertionOptions;

    UNREFERENCED_PARAMETER(hWnd);

    *ppWebAuthNAssertion = NULL;

    if (!pwszRpId || !WaIsClientDataValid(pWebAuthNClientData))
        return NTE_INVALID_PARAMETER;

    if (Options && Options->dwVersion < WEBAUTHN_AUTHENTICATOR_GET_ASSERTION_OPTIONS_VERSION_1)
        return NTE_INVALID_PARAMETER;

    if (InterlockedExchange(&WaCeremonyActive, TRUE))
        return HRESULT_FROM_WIN32(RPC_S_CALL_IN_PROGRESS);

    /* The U2F AppId was not used, since nothing was asked at all */
    if (Options &&
        Options->dwVersion >= WEBAUTHN_AUTHENTICATOR_GET_ASSERTION_OPTIONS_VERSION_2 &&
        Options->pbU2fAppId)
    {
        *Options->pbU2fAppId = FALSE;
    }

    InterlockedExchange(&WaCeremonyActive, FALSE);
    return NTE_DEVICE_NOT_FOUND;
}

VOID
WINAPI
WebAuthNFreeCredentialAttestation(
    _In_opt_ PWEBAUTHN_CREDENTIAL_ATTESTATION pWebAuthNCredentialAttestation)
{
    PWEBAUTHN_CREDENTIAL_ATTESTATION Attestation = pWebAuthNCredentialAttestation;

    if (!Attestation)
        return;

    /* Only these members live outside the attestation block */
    WaFreeBlock(Attestation->pvAttestationDecode);
    WaFreeBlock(Attestation->pbAttestationObject);
    WaFreeBlock(Attestation->Extensions.pExtensions);
    WaFreeBlock(Attestation->pHmacSecret);

    if (Attestation->dwVersion >= WEBAUTHN_CREDENTIAL_ATTESTATION_VERSION_8)
    {
        WaFreeBlock(Attestation->pbClientDataJSON);
        WaFreeBlock(Attestation->pbRegistrationResponseJSON);
    }

    WaFreeBlock(Attestation);
}

VOID
WINAPI
WebAuthNFreeAssertion(
    _In_ PWEBAUTHN_ASSERTION pWebAuthNAssertion)
{
    PWEBAUTHN_ASSERTION Assertion = pWebAuthNAssertion;

    if (!Assertion)
        return;

    if (Assertion->dwVersion >= WEBAUTHN_ASSERTION_VERSION_2)
    {
        WaFreeBlock(Assertion->Extensions.pExtensions);
        WaFreeBlock(Assertion->pbCredLargeBlob);
    }

    if (Assertion->dwVersion >= WEBAUTHN_ASSERTION_VERSION_3)
        WaFreeBlock(Assertion->pHmacSecret);

    if (Assertion->dwVersion >= WEBAUTHN_ASSERTION_VERSION_6)
    {
        WaFreeBlock(Assertion->pbClientDataJSON);
        WaFreeBlock(Assertion->pbAuthenticationResponseJSON);
    }

    WaFreeBlock(Assertion);
}

HRESULT
WINAPI
WebAuthNGetCancellationId(
    _Out_ GUID *pCancellationId)
{
    RPC_STATUS Status;

    Status = UuidCreate(pCancellationId);
    if (Status == RPC_S_OK)
        return S_OK;

    return HRESULT_FROM_WIN32(Status);
}

HRESULT
WINAPI
WebAuthNCancelCurrentOperation(
    _In_ const GUID *pCancellationId)
{
    /* Every ceremony here finishes before it returns, so none is left to cancel */
    UNREFERENCED_PARAMETER(pCancellationId);
    return S_OK;
}

HRESULT
WINAPI
WebAuthNGetPlatformCredentialList(
    _In_ PCWEBAUTHN_GET_CREDENTIALS_OPTIONS pGetCredentialsOptions,
    _Outptr_result_maybenull_ PWEBAUTHN_CREDENTIAL_DETAILS_LIST *ppCredentialDetailsList)
{
    if (!pGetCredentialsOptions ||
        pGetCredentialsOptions->dwVersion < WEBAUTHN_GET_CREDENTIALS_OPTIONS_VERSION_1 ||
        !ppCredentialDetailsList)
    {
        return NTE_INVALID_PARAMETER;
    }

    *ppCredentialDetailsList = NULL;

    /* No platform authenticator, so no credential was ever stored */
    return NTE_NOT_FOUND;
}

VOID
WINAPI
WebAuthNFreePlatformCredentialList(
    _In_ PWEBAUTHN_CREDENTIAL_DETAILS_LIST pCredentialDetailsList)
{
    WaFreeBlock(pCredentialDetailsList);
}

HRESULT
WINAPI
WebAuthNDeletePlatformCredential(
    _In_ DWORD cbCredentialId,
    _In_reads_bytes_(cbCredentialId) const BYTE *pbCredentialId)
{
    UNREFERENCED_PARAMETER(cbCredentialId);

    if (!pbCredentialId)
        return NTE_INVALID_PARAMETER;

    return NTE_NOT_FOUND;
}

HRESULT
WINAPI
WebAuthNGetAuthenticatorList(
    _In_opt_ PCWEBAUTHN_AUTHENTICATOR_DETAILS_OPTIONS pWebAuthNGetAuthenticatorListOptions,
    _Outptr_result_maybenull_ PWEBAUTHN_AUTHENTICATOR_DETAILS_LIST *ppAuthenticatorDetailsList)
{
    if (!pWebAuthNGetAuthenticatorListOptions ||
        pWebAuthNGetAuthenticatorListOptions->dwVersion < WEBAUTHN_AUTHENTICATOR_DETAILS_OPTIONS_VERSION_1 ||
        !ppAuthenticatorDetailsList)
    {
        return NTE_INVALID_PARAMETER;
    }

    *ppAuthenticatorDetailsList = NULL;
    return NTE_NOT_FOUND;
}

VOID
WINAPI
WebAuthNFreeAuthenticatorList(
    _In_ PWEBAUTHN_AUTHENTICATOR_DETAILS_LIST pAuthenticatorDetailsList)
{
    WaFreeBlock(pAuthenticatorDetailsList);
}

PCWSTR
WINAPI
WebAuthNGetErrorName(
    _In_ HRESULT hr)
{
    return WaClassifyError(hr, NULL);
}

HRESULT
WINAPI
WebAuthNGetW3CExceptionDOMError(
    _In_ HRESULT hr)
{
    HRESULT DomError;

    WaClassifyError(hr, &DomError);
    return DomError;
}

/**
 * @brief
 * Tells whether an error should end a CTAP command loop.
 */
BOOL
WINAPI
WebAuthNCtapIsStopSendCommandError(
    _In_ HRESULT hr)
{
    HRESULT DomError;

    switch (hr)
    {
        case NTE_DEVICE_NOT_FOUND:
        case HRESULT_FROM_WIN32(ERROR_TIMEOUT):
            return FALSE;

        case RPC_E_ACCESS_DENIED:
        case RPC_E_TIMEOUT:
        case RPC_E_CONNECTION_TERMINATED:
        case SCARD_E_NO_READERS_AVAILABLE:
        case HRESULT_FROM_WIN32(RPC_S_CALL_IN_PROGRESS):
            return TRUE;

        default:
            WaClassifyError(hr, &DomError);
            return DomError != WA_DOM_UNKNOWN_ERROR;
    }
}

/*
 * Entry points Windows ships without an implementation. The spec routes each
 * one here by argument count, so stdcall callers get their stack back.
 */
HRESULT
WINAPI
WaNotImplemented1(
    _In_opt_ PVOID Argument1)
{
    UNREFERENCED_PARAMETER(Argument1);
    return E_NOTIMPL;
}

HRESULT
WINAPI
WaNotImplemented2(
    _In_opt_ PVOID Argument1,
    _In_opt_ PVOID Argument2)
{
    UNREFERENCED_PARAMETER(Argument1);
    UNREFERENCED_PARAMETER(Argument2);
    return E_NOTIMPL;
}

HRESULT
WINAPI
WaNotImplemented3(
    _In_opt_ PVOID Argument1,
    _In_opt_ PVOID Argument2,
    _In_opt_ PVOID Argument3)
{
    UNREFERENCED_PARAMETER(Argument1);
    UNREFERENCED_PARAMETER(Argument2);
    UNREFERENCED_PARAMETER(Argument3);
    return E_NOTIMPL;
}

HRESULT
WINAPI
WaNotImplemented4(
    _In_opt_ PVOID Argument1,
    _In_opt_ PVOID Argument2,
    _In_opt_ PVOID Argument3,
    _In_opt_ PVOID Argument4)
{
    UNREFERENCED_PARAMETER(Argument1);
    UNREFERENCED_PARAMETER(Argument2);
    UNREFERENCED_PARAMETER(Argument3);
    UNREFERENCED_PARAMETER(Argument4);
    return E_NOTIMPL;
}

HRESULT
WINAPI
WebAuthNAuthenticatorGetAssertionWithNgcContext(
    _In_opt_ PVOID Argument1,
    _In_opt_ PVOID Argument2,
    _In_opt_ PVOID Argument3,
    _In_opt_ PVOID Argument4,
    _In_opt_ PVOID Argument5,
    _In_opt_ PVOID Argument6)
{
    UNREFERENCED_PARAMETER(Argument1);
    UNREFERENCED_PARAMETER(Argument2);
    UNREFERENCED_PARAMETER(Argument3);
    UNREFERENCED_PARAMETER(Argument4);
    UNREFERENCED_PARAMETER(Argument5);
    UNREFERENCED_PARAMETER(Argument6);
    return E_NOTIMPL;
}

HRESULT
WINAPI
WebAuthNAuthenticatorMakeCredentialWithNgcContext(
    _In_opt_ PVOID Argument1,
    _In_opt_ PVOID Argument2,
    _In_opt_ PVOID Argument3,
    _In_opt_ PVOID Argument4,
    _In_opt_ PVOID Argument5,
    _In_opt_ PVOID Argument6,
    _In_opt_ PVOID Argument7,
    _In_opt_ PVOID Argument8)
{
    UNREFERENCED_PARAMETER(Argument1);
    UNREFERENCED_PARAMETER(Argument2);
    UNREFERENCED_PARAMETER(Argument3);
    UNREFERENCED_PARAMETER(Argument4);
    UNREFERENCED_PARAMETER(Argument5);
    UNREFERENCED_PARAMETER(Argument6);
    UNREFERENCED_PARAMETER(Argument7);
    UNREFERENCED_PARAMETER(Argument8);
    return E_NOTIMPL;
}

/* Frees for responses that Windows hands back as a single LocalAlloc block */
VOID
WINAPI
WaFreeResponse(
    _In_opt_ PVOID Response)
{
    WaFreeBlock(Response);
}

/* Frees Windows leaves empty, for responses it never produces */
VOID
WINAPI
WaIgnoreResponse(
    _In_opt_ PVOID Response)
{
    UNREFERENCED_PARAMETER(Response);
}

/* EOF */
