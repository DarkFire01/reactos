/*
 * PROJECT:     ReactOS WebAuthn API
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Web Authentication API definitions
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#ifndef _WEBAUTHN_H_
#define _WEBAUTHN_H_

#include <guiddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef WINAPI
#define WINAPI __stdcall
#endif

/* API versions reported by WebAuthNGetApiVersionNumber */
#define WEBAUTHN_API_VERSION_1                                      1
#define WEBAUTHN_API_VERSION_2                                      2
#define WEBAUTHN_API_VERSION_3                                      3
#define WEBAUTHN_API_VERSION_4                                      4
#define WEBAUTHN_API_VERSION_5                                      5
#define WEBAUTHN_API_VERSION_6                                      6
#define WEBAUTHN_API_VERSION_7                                      7
#define WEBAUTHN_API_VERSION_8                                      8
#define WEBAUTHN_API_VERSION_9                                      9
#define WEBAUTHN_API_CURRENT_VERSION                                WEBAUTHN_API_VERSION_9

/* Relying party */
#define WEBAUTHN_RP_ENTITY_INFORMATION_CURRENT_VERSION              1

typedef struct _WEBAUTHN_RP_ENTITY_INFORMATION
{
    DWORD dwVersion;
    PCWSTR pwszId;
    PCWSTR pwszName;
    PCWSTR pwszIcon;
} WEBAUTHN_RP_ENTITY_INFORMATION, *PWEBAUTHN_RP_ENTITY_INFORMATION;
typedef const WEBAUTHN_RP_ENTITY_INFORMATION *PCWEBAUTHN_RP_ENTITY_INFORMATION;

/* User */
#define WEBAUTHN_MAX_USER_ID_LENGTH                                 64
#define WEBAUTHN_USER_ENTITY_INFORMATION_CURRENT_VERSION            1

typedef struct _WEBAUTHN_USER_ENTITY_INFORMATION
{
    DWORD dwVersion;
    DWORD cbId;
    _Field_size_bytes_(cbId) PBYTE pbId;
    PCWSTR pwszName;
    PCWSTR pwszIcon;
    PCWSTR pwszDisplayName;
} WEBAUTHN_USER_ENTITY_INFORMATION, *PWEBAUTHN_USER_ENTITY_INFORMATION;
typedef const WEBAUTHN_USER_ENTITY_INFORMATION *PCWEBAUTHN_USER_ENTITY_INFORMATION;

/* Client data */
#define WEBAUTHN_HASH_ALGORITHM_SHA_256                             L"SHA-256"
#define WEBAUTHN_HASH_ALGORITHM_SHA_384                             L"SHA-384"
#define WEBAUTHN_HASH_ALGORITHM_SHA_512                             L"SHA-512"

#define WEBAUTHN_CLIENT_DATA_CURRENT_VERSION                        1

typedef struct _WEBAUTHN_CLIENT_DATA
{
    DWORD dwVersion;
    DWORD cbClientDataJSON;
    _Field_size_bytes_(cbClientDataJSON) PBYTE pbClientDataJSON;
    LPCWSTR pwszHashAlgId;
} WEBAUTHN_CLIENT_DATA, *PWEBAUTHN_CLIENT_DATA;
typedef const WEBAUTHN_CLIENT_DATA *PCWEBAUTHN_CLIENT_DATA;

/* Credential parameters */
#define WEBAUTHN_CREDENTIAL_TYPE_PUBLIC_KEY                         L"public-key"

#define WEBAUTHN_COSE_ALGORITHM_ECDSA_P256_WITH_SHA256              -7
#define WEBAUTHN_COSE_ALGORITHM_ECDSA_P384_WITH_SHA384              -35
#define WEBAUTHN_COSE_ALGORITHM_ECDSA_P521_WITH_SHA512              -36
#define WEBAUTHN_COSE_ALGORITHM_RSASSA_PKCS1_V1_5_WITH_SHA256       -257
#define WEBAUTHN_COSE_ALGORITHM_RSASSA_PKCS1_V1_5_WITH_SHA384       -258
#define WEBAUTHN_COSE_ALGORITHM_RSASSA_PKCS1_V1_5_WITH_SHA512       -259
#define WEBAUTHN_COSE_ALGORITHM_RSA_PSS_WITH_SHA256                 -37
#define WEBAUTHN_COSE_ALGORITHM_RSA_PSS_WITH_SHA384                 -38
#define WEBAUTHN_COSE_ALGORITHM_RSA_PSS_WITH_SHA512                 -39

#define WEBAUTHN_COSE_CREDENTIAL_PARAMETER_CURRENT_VERSION          1

typedef struct _WEBAUTHN_COSE_CREDENTIAL_PARAMETER
{
    DWORD dwVersion;
    LPCWSTR pwszCredentialType;
    LONG lAlg;
} WEBAUTHN_COSE_CREDENTIAL_PARAMETER, *PWEBAUTHN_COSE_CREDENTIAL_PARAMETER;
typedef const WEBAUTHN_COSE_CREDENTIAL_PARAMETER *PCWEBAUTHN_COSE_CREDENTIAL_PARAMETER;

typedef struct _WEBAUTHN_COSE_CREDENTIAL_PARAMETERS
{
    DWORD cCredentialParameters;
    _Field_size_(cCredentialParameters) PWEBAUTHN_COSE_CREDENTIAL_PARAMETER pCredentialParameters;
} WEBAUTHN_COSE_CREDENTIAL_PARAMETERS, *PWEBAUTHN_COSE_CREDENTIAL_PARAMETERS;
typedef const WEBAUTHN_COSE_CREDENTIAL_PARAMETERS *PCWEBAUTHN_COSE_CREDENTIAL_PARAMETERS;

/* Credentials */
#define WEBAUTHN_CREDENTIAL_CURRENT_VERSION                         1

typedef struct _WEBAUTHN_CREDENTIAL
{
    DWORD dwVersion;
    DWORD cbId;
    _Field_size_bytes_(cbId) PBYTE pbId;
    LPCWSTR pwszCredentialType;
} WEBAUTHN_CREDENTIAL, *PWEBAUTHN_CREDENTIAL;
typedef const WEBAUTHN_CREDENTIAL *PCWEBAUTHN_CREDENTIAL;

typedef struct _WEBAUTHN_CREDENTIALS
{
    DWORD cCredentials;
    _Field_size_(cCredentials) PWEBAUTHN_CREDENTIAL pCredentials;
} WEBAUTHN_CREDENTIALS, *PWEBAUTHN_CREDENTIALS;
typedef const WEBAUTHN_CREDENTIALS *PCWEBAUTHN_CREDENTIALS;

#define WEBAUTHN_CTAP_TRANSPORT_USB                                 0x00000001
#define WEBAUTHN_CTAP_TRANSPORT_NFC                                 0x00000002
#define WEBAUTHN_CTAP_TRANSPORT_BLE                                 0x00000004
#define WEBAUTHN_CTAP_TRANSPORT_TEST                                0x00000008
#define WEBAUTHN_CTAP_TRANSPORT_INTERNAL                            0x00000010
#define WEBAUTHN_CTAP_TRANSPORT_HYBRID                              0x00000020
#define WEBAUTHN_CTAP_TRANSPORT_SMART_CARD                          0x00000040
#define WEBAUTHN_CTAP_TRANSPORT_FLAGS_MASK                          0x0000007F

#define WEBAUTHN_CTAP_TRANSPORT_USB_STRING                          "usb"
#define WEBAUTHN_CTAP_TRANSPORT_NFC_STRING                          "nfc"
#define WEBAUTHN_CTAP_TRANSPORT_BLE_STRING                          "ble"
#define WEBAUTHN_CTAP_TRANSPORT_SMART_CARD_STRING                   "smart-card"
#define WEBAUTHN_CTAP_TRANSPORT_HYBRID_STRING                       "hybrid"
#define WEBAUTHN_CTAP_TRANSPORT_INTERNAL_STRING                     "internal"

#define WEBAUTHN_CREDENTIAL_EX_CURRENT_VERSION                      1

typedef struct _WEBAUTHN_CREDENTIAL_EX
{
    DWORD dwVersion;
    DWORD cbId;
    _Field_size_bytes_(cbId) PBYTE pbId;
    LPCWSTR pwszCredentialType;
    DWORD dwTransports;
} WEBAUTHN_CREDENTIAL_EX, *PWEBAUTHN_CREDENTIAL_EX;
typedef const WEBAUTHN_CREDENTIAL_EX *PCWEBAUTHN_CREDENTIAL_EX;

typedef struct _WEBAUTHN_CREDENTIAL_LIST
{
    DWORD cCredentials;
    _Field_size_(cCredentials) PWEBAUTHN_CREDENTIAL_EX *ppCredentials;
} WEBAUTHN_CREDENTIAL_LIST, *PWEBAUTHN_CREDENTIAL_LIST;
typedef const WEBAUTHN_CREDENTIAL_LIST *PCWEBAUTHN_CREDENTIAL_LIST;

/* Linked hybrid device, deprecated */
#define CTAPCBOR_HYBRID_STORAGE_LINKED_DATA_VERSION_1               1
#define CTAPCBOR_HYBRID_STORAGE_LINKED_DATA_CURRENT_VERSION         CTAPCBOR_HYBRID_STORAGE_LINKED_DATA_VERSION_1

typedef struct _CTAPCBOR_HYBRID_STORAGE_LINKED_DATA
{
    DWORD dwVersion;
    DWORD cbContactId;
    _Field_size_bytes_(cbContactId) PBYTE pbContactId;
    DWORD cbLinkId;
    _Field_size_bytes_(cbLinkId) PBYTE pbLinkId;
    DWORD cbLinkSecret;
    _Field_size_bytes_(cbLinkSecret) PBYTE pbLinkSecret;
    DWORD cbPublicKey;
    _Field_size_bytes_(cbPublicKey) PBYTE pbPublicKey;
    PCWSTR pwszAuthenticatorName;
    WORD wEncodedTunnelServerDomain;
} CTAPCBOR_HYBRID_STORAGE_LINKED_DATA, *PCTAPCBOR_HYBRID_STORAGE_LINKED_DATA;
typedef const CTAPCBOR_HYBRID_STORAGE_LINKED_DATA *PCCTAPCBOR_HYBRID_STORAGE_LINKED_DATA;

/* WebAuthNGetAuthenticatorList */
#define WEBAUTHN_AUTHENTICATOR_DETAILS_OPTIONS_VERSION_1            1
#define WEBAUTHN_AUTHENTICATOR_DETAILS_OPTIONS_CURRENT_VERSION      WEBAUTHN_AUTHENTICATOR_DETAILS_OPTIONS_VERSION_1

typedef struct _WEBAUTHN_AUTHENTICATOR_DETAILS_OPTIONS
{
    DWORD dwVersion;
} WEBAUTHN_AUTHENTICATOR_DETAILS_OPTIONS, *PWEBAUTHN_AUTHENTICATOR_DETAILS_OPTIONS;
typedef const WEBAUTHN_AUTHENTICATOR_DETAILS_OPTIONS *PCWEBAUTHN_AUTHENTICATOR_DETAILS_OPTIONS;

#define WEBAUTHN_AUTHENTICATOR_DETAILS_VERSION_1                    1
#define WEBAUTHN_AUTHENTICATOR_DETAILS_CURRENT_VERSION              WEBAUTHN_AUTHENTICATOR_DETAILS_VERSION_1

typedef struct _WEBAUTHN_AUTHENTICATOR_DETAILS
{
    DWORD dwVersion;
    DWORD cbAuthenticatorId;
    _Field_size_bytes_(cbAuthenticatorId) PBYTE pbAuthenticatorId;
    PCWSTR pwszAuthenticatorName;
    DWORD cbAuthenticatorLogo;
    _Field_size_bytes_(cbAuthenticatorLogo) PBYTE pbAuthenticatorLogo;
    BOOL bLocked;
} WEBAUTHN_AUTHENTICATOR_DETAILS, *PWEBAUTHN_AUTHENTICATOR_DETAILS;
typedef const WEBAUTHN_AUTHENTICATOR_DETAILS *PCWEBAUTHN_AUTHENTICATOR_DETAILS;

typedef struct _WEBAUTHN_AUTHENTICATOR_DETAILS_LIST
{
    DWORD cAuthenticatorDetails;
    _Field_size_(cAuthenticatorDetails) PWEBAUTHN_AUTHENTICATOR_DETAILS *ppAuthenticatorDetails;
} WEBAUTHN_AUTHENTICATOR_DETAILS_LIST, *PWEBAUTHN_AUTHENTICATOR_DETAILS_LIST;
typedef const WEBAUTHN_AUTHENTICATOR_DETAILS_LIST *PCWEBAUTHN_AUTHENTICATOR_DETAILS_LIST;

/* WebAuthNGetPlatformCredentialList */
#define WEBAUTHN_CREDENTIAL_DETAILS_VERSION_1                       1
#define WEBAUTHN_CREDENTIAL_DETAILS_VERSION_2                       2
#define WEBAUTHN_CREDENTIAL_DETAILS_VERSION_3                       3
#define WEBAUTHN_CREDENTIAL_DETAILS_VERSION_4                       4
#define WEBAUTHN_CREDENTIAL_DETAILS_CURRENT_VERSION                 WEBAUTHN_CREDENTIAL_DETAILS_VERSION_4

typedef struct _WEBAUTHN_CREDENTIAL_DETAILS
{
    DWORD dwVersion;
    DWORD cbCredentialID;
    _Field_size_bytes_(cbCredentialID) PBYTE pbCredentialID;
    PWEBAUTHN_RP_ENTITY_INFORMATION pRpInformation;
    PWEBAUTHN_USER_ENTITY_INFORMATION pUserInformation;
    BOOL bRemovable;

    /* Version 2 */
    BOOL bBackedUp;

    /* Version 3 */
    PCWSTR pwszAuthenticatorName;
    DWORD cbAuthenticatorLogo;
    _Field_size_bytes_(cbAuthenticatorLogo) PBYTE pbAuthenticatorLogo;
    BOOL bThirdPartyPayment;

    /* Version 4 */
    DWORD dwTransports;
} WEBAUTHN_CREDENTIAL_DETAILS, *PWEBAUTHN_CREDENTIAL_DETAILS;
typedef const WEBAUTHN_CREDENTIAL_DETAILS *PCWEBAUTHN_CREDENTIAL_DETAILS;

typedef struct _WEBAUTHN_CREDENTIAL_DETAILS_LIST
{
    DWORD cCredentialDetails;
    _Field_size_(cCredentialDetails) PWEBAUTHN_CREDENTIAL_DETAILS *ppCredentialDetails;
} WEBAUTHN_CREDENTIAL_DETAILS_LIST, *PWEBAUTHN_CREDENTIAL_DETAILS_LIST;
typedef const WEBAUTHN_CREDENTIAL_DETAILS_LIST *PCWEBAUTHN_CREDENTIAL_DETAILS_LIST;

#define WEBAUTHN_GET_CREDENTIALS_OPTIONS_VERSION_1                  1
#define WEBAUTHN_GET_CREDENTIALS_OPTIONS_CURRENT_VERSION            WEBAUTHN_GET_CREDENTIALS_OPTIONS_VERSION_1

typedef struct _WEBAUTHN_GET_CREDENTIALS_OPTIONS
{
    DWORD dwVersion;
    LPCWSTR pwszRpId;
    BOOL bBrowserInPrivateMode;
} WEBAUTHN_GET_CREDENTIALS_OPTIONS, *PWEBAUTHN_GET_CREDENTIALS_OPTIONS;
typedef const WEBAUTHN_GET_CREDENTIALS_OPTIONS *PCWEBAUTHN_GET_CREDENTIALS_OPTIONS;

/* PRF and hmac-secret salts */
#define WEBAUTHN_CTAP_ONE_HMAC_SECRET_LENGTH                        32

typedef struct _WEBAUTHN_HMAC_SECRET_SALT
{
    DWORD cbFirst;
    _Field_size_bytes_(cbFirst) PBYTE pbFirst;
    DWORD cbSecond;
    _Field_size_bytes_(cbSecond) PBYTE pbSecond;
} WEBAUTHN_HMAC_SECRET_SALT, *PWEBAUTHN_HMAC_SECRET_SALT;
typedef const WEBAUTHN_HMAC_SECRET_SALT *PCWEBAUTHN_HMAC_SECRET_SALT;

typedef struct _WEBAUTHN_CRED_WITH_HMAC_SECRET_SALT
{
    DWORD cbCredID;
    _Field_size_bytes_(cbCredID) PBYTE pbCredID;
    PWEBAUTHN_HMAC_SECRET_SALT pHmacSecretSalt;
} WEBAUTHN_CRED_WITH_HMAC_SECRET_SALT, *PWEBAUTHN_CRED_WITH_HMAC_SECRET_SALT;
typedef const WEBAUTHN_CRED_WITH_HMAC_SECRET_SALT *PCWEBAUTHN_CRED_WITH_HMAC_SECRET_SALT;

typedef struct _WEBAUTHN_HMAC_SECRET_SALT_VALUES
{
    PWEBAUTHN_HMAC_SECRET_SALT pGlobalHmacSalt;
    DWORD cCredWithHmacSecretSaltList;
    _Field_size_(cCredWithHmacSecretSaltList) PWEBAUTHN_CRED_WITH_HMAC_SECRET_SALT pCredWithHmacSecretSaltList;
} WEBAUTHN_HMAC_SECRET_SALT_VALUES, *PWEBAUTHN_HMAC_SECRET_SALT_VALUES;
typedef const WEBAUTHN_HMAC_SECRET_SALT_VALUES *PCWEBAUTHN_HMAC_SECRET_SALT_VALUES;

/* Extensions */
#define WEBAUTHN_EXTENSIONS_IDENTIFIER_HMAC_SECRET                  L"hmac-secret"
#define WEBAUTHN_EXTENSIONS_IDENTIFIER_CRED_PROTECT                 L"credProtect"
#define WEBAUTHN_EXTENSIONS_IDENTIFIER_CRED_BLOB                    L"credBlob"
#define WEBAUTHN_EXTENSIONS_IDENTIFIER_MIN_PIN_LENGTH               L"minPinLength"

#define WEBAUTHN_USER_VERIFICATION_ANY                              0
#define WEBAUTHN_USER_VERIFICATION_OPTIONAL                         1
#define WEBAUTHN_USER_VERIFICATION_OPTIONAL_WITH_CREDENTIAL_ID_LIST 2
#define WEBAUTHN_USER_VERIFICATION_REQUIRED                         3

typedef struct _WEBAUTHN_CRED_PROTECT_EXTENSION_IN
{
    DWORD dwCredProtect;
    BOOL bRequireCredProtect;
} WEBAUTHN_CRED_PROTECT_EXTENSION_IN, *PWEBAUTHN_CRED_PROTECT_EXTENSION_IN;
typedef const WEBAUTHN_CRED_PROTECT_EXTENSION_IN *PCWEBAUTHN_CRED_PROTECT_EXTENSION_IN;

typedef struct _WEBAUTHN_CRED_BLOB_EXTENSION
{
    DWORD cbCredBlob;
    _Field_size_bytes_(cbCredBlob) PBYTE pbCredBlob;
} WEBAUTHN_CRED_BLOB_EXTENSION, *PWEBAUTHN_CRED_BLOB_EXTENSION;
typedef const WEBAUTHN_CRED_BLOB_EXTENSION *PCWEBAUTHN_CRED_BLOB_EXTENSION;

typedef struct _WEBAUTHN_EXTENSION
{
    LPCWSTR pwszExtensionIdentifier;
    DWORD cbExtension;
    PVOID pvExtension;
} WEBAUTHN_EXTENSION, *PWEBAUTHN_EXTENSION;
typedef const WEBAUTHN_EXTENSION *PCWEBAUTHN_EXTENSION;

typedef struct _WEBAUTHN_EXTENSIONS
{
    DWORD cExtensions;
    _Field_size_(cExtensions) PWEBAUTHN_EXTENSION pExtensions;
} WEBAUTHN_EXTENSIONS, *PWEBAUTHN_EXTENSIONS;
typedef const WEBAUTHN_EXTENSIONS *PCWEBAUTHN_EXTENSIONS;

/* Options */
#define WEBAUTHN_AUTHENTICATOR_ATTACHMENT_ANY                       0
#define WEBAUTHN_AUTHENTICATOR_ATTACHMENT_PLATFORM                  1
#define WEBAUTHN_AUTHENTICATOR_ATTACHMENT_CROSS_PLATFORM            2
#define WEBAUTHN_AUTHENTICATOR_ATTACHMENT_CROSS_PLATFORM_U2F_V2     3

#define WEBAUTHN_USER_VERIFICATION_REQUIREMENT_ANY                  0
#define WEBAUTHN_USER_VERIFICATION_REQUIREMENT_REQUIRED             1
#define WEBAUTHN_USER_VERIFICATION_REQUIREMENT_PREFERRED            2
#define WEBAUTHN_USER_VERIFICATION_REQUIREMENT_DISCOURAGED          3

#define WEBAUTHN_ATTESTATION_CONVEYANCE_PREFERENCE_ANY              0
#define WEBAUTHN_ATTESTATION_CONVEYANCE_PREFERENCE_NONE             1
#define WEBAUTHN_ATTESTATION_CONVEYANCE_PREFERENCE_INDIRECT         2
#define WEBAUTHN_ATTESTATION_CONVEYANCE_PREFERENCE_DIRECT           3

#define WEBAUTHN_ENTERPRISE_ATTESTATION_NONE                        0
#define WEBAUTHN_ENTERPRISE_ATTESTATION_VENDOR_FACILITATED          1
#define WEBAUTHN_ENTERPRISE_ATTESTATION_PLATFORM_MANAGED            2

#define WEBAUTHN_LARGE_BLOB_SUPPORT_NONE                            0
#define WEBAUTHN_LARGE_BLOB_SUPPORT_REQUIRED                        1
#define WEBAUTHN_LARGE_BLOB_SUPPORT_PREFERRED                       2

#define WEBAUTHN_CREDENTIAL_HINT_SECURITY_KEY                       L"security-key"
#define WEBAUTHN_CREDENTIAL_HINT_CLIENT_DEVICE                      L"client-device"
#define WEBAUTHN_CREDENTIAL_HINT_HYBRID                             L"hybrid"

#define WEBAUTHN_AUTHENTICATOR_HMAC_SECRET_VALUES_FLAG              0x00100000

#define WEBAUTHN_AUTHENTICATOR_MAKE_CREDENTIAL_OPTIONS_VERSION_1    1
#define WEBAUTHN_AUTHENTICATOR_MAKE_CREDENTIAL_OPTIONS_VERSION_2    2
#define WEBAUTHN_AUTHENTICATOR_MAKE_CREDENTIAL_OPTIONS_VERSION_3    3
#define WEBAUTHN_AUTHENTICATOR_MAKE_CREDENTIAL_OPTIONS_VERSION_4    4
#define WEBAUTHN_AUTHENTICATOR_MAKE_CREDENTIAL_OPTIONS_VERSION_5    5
#define WEBAUTHN_AUTHENTICATOR_MAKE_CREDENTIAL_OPTIONS_VERSION_6    6
#define WEBAUTHN_AUTHENTICATOR_MAKE_CREDENTIAL_OPTIONS_VERSION_7    7
#define WEBAUTHN_AUTHENTICATOR_MAKE_CREDENTIAL_OPTIONS_VERSION_8    8
#define WEBAUTHN_AUTHENTICATOR_MAKE_CREDENTIAL_OPTIONS_VERSION_9    9
#define WEBAUTHN_AUTHENTICATOR_MAKE_CREDENTIAL_OPTIONS_CURRENT_VERSION WEBAUTHN_AUTHENTICATOR_MAKE_CREDENTIAL_OPTIONS_VERSION_9

typedef struct _WEBAUTHN_AUTHENTICATOR_MAKE_CREDENTIAL_OPTIONS
{
    DWORD dwVersion;
    DWORD dwTimeoutMilliseconds;
    WEBAUTHN_CREDENTIALS CredentialList;
    WEBAUTHN_EXTENSIONS Extensions;
    DWORD dwAuthenticatorAttachment;
    BOOL bRequireResidentKey;
    DWORD dwUserVerificationRequirement;
    DWORD dwAttestationConveyancePreference;
    DWORD dwFlags;

    /* Version 2 */
    GUID *pCancellationId;

    /* Version 3 */
    PWEBAUTHN_CREDENTIAL_LIST pExcludeCredentialList;

    /* Version 4 */
    DWORD dwEnterpriseAttestation;
    DWORD dwLargeBlobSupport;
    BOOL bPreferResidentKey;

    /* Version 5 */
    BOOL bBrowserInPrivateMode;

    /* Version 6 */
    BOOL bEnablePrf;

    /* Version 7 */
    PCTAPCBOR_HYBRID_STORAGE_LINKED_DATA pLinkedDevice;
    DWORD cbJsonExt;
    _Field_size_bytes_(cbJsonExt) PBYTE pbJsonExt;

    /* Version 8 */
    PWEBAUTHN_HMAC_SECRET_SALT pPRFGlobalEval;
    DWORD cCredentialHints;
    _Field_size_(cCredentialHints) LPCWSTR *ppwszCredentialHints;
    BOOL bThirdPartyPayment;

    /* Version 9 */
    PCWSTR pwszRemoteWebOrigin;
    DWORD cbPublicKeyCredentialCreationOptionsJSON;
    _Field_size_bytes_(cbPublicKeyCredentialCreationOptionsJSON) PBYTE pbPublicKeyCredentialCreationOptionsJSON;
    DWORD cbAuthenticatorId;
    _Field_size_bytes_(cbAuthenticatorId) PBYTE pbAuthenticatorId;
} WEBAUTHN_AUTHENTICATOR_MAKE_CREDENTIAL_OPTIONS, *PWEBAUTHN_AUTHENTICATOR_MAKE_CREDENTIAL_OPTIONS;
typedef const WEBAUTHN_AUTHENTICATOR_MAKE_CREDENTIAL_OPTIONS *PCWEBAUTHN_AUTHENTICATOR_MAKE_CREDENTIAL_OPTIONS;

#define WEBAUTHN_CRED_LARGE_BLOB_OPERATION_NONE                     0
#define WEBAUTHN_CRED_LARGE_BLOB_OPERATION_GET                      1
#define WEBAUTHN_CRED_LARGE_BLOB_OPERATION_SET                      2
#define WEBAUTHN_CRED_LARGE_BLOB_OPERATION_DELETE                   3

#define WEBAUTHN_AUTHENTICATOR_GET_ASSERTION_OPTIONS_VERSION_1      1
#define WEBAUTHN_AUTHENTICATOR_GET_ASSERTION_OPTIONS_VERSION_2      2
#define WEBAUTHN_AUTHENTICATOR_GET_ASSERTION_OPTIONS_VERSION_3      3
#define WEBAUTHN_AUTHENTICATOR_GET_ASSERTION_OPTIONS_VERSION_4      4
#define WEBAUTHN_AUTHENTICATOR_GET_ASSERTION_OPTIONS_VERSION_5      5
#define WEBAUTHN_AUTHENTICATOR_GET_ASSERTION_OPTIONS_VERSION_6      6
#define WEBAUTHN_AUTHENTICATOR_GET_ASSERTION_OPTIONS_VERSION_7      7
#define WEBAUTHN_AUTHENTICATOR_GET_ASSERTION_OPTIONS_VERSION_8      8
#define WEBAUTHN_AUTHENTICATOR_GET_ASSERTION_OPTIONS_VERSION_9      9
#define WEBAUTHN_AUTHENTICATOR_GET_ASSERTION_OPTIONS_CURRENT_VERSION WEBAUTHN_AUTHENTICATOR_GET_ASSERTION_OPTIONS_VERSION_9

typedef struct _WEBAUTHN_AUTHENTICATOR_GET_ASSERTION_OPTIONS
{
    DWORD dwVersion;
    DWORD dwTimeoutMilliseconds;
    WEBAUTHN_CREDENTIALS CredentialList;
    WEBAUTHN_EXTENSIONS Extensions;
    DWORD dwAuthenticatorAttachment;
    DWORD dwUserVerificationRequirement;
    DWORD dwFlags;

    /* Version 2 */
    PCWSTR pwszU2fAppId;
    BOOL *pbU2fAppId;

    /* Version 3 */
    GUID *pCancellationId;

    /* Version 4 */
    PWEBAUTHN_CREDENTIAL_LIST pAllowCredentialList;

    /* Version 5 */
    DWORD dwCredLargeBlobOperation;
    DWORD cbCredLargeBlob;
    _Field_size_bytes_(cbCredLargeBlob) PBYTE pbCredLargeBlob;

    /* Version 6 */
    PWEBAUTHN_HMAC_SECRET_SALT_VALUES pHmacSecretSaltValues;
    BOOL bBrowserInPrivateMode;

    /* Version 7 */
    PCTAPCBOR_HYBRID_STORAGE_LINKED_DATA pLinkedDevice;
    BOOL bAutoFill;
    DWORD cbJsonExt;
    _Field_size_bytes_(cbJsonExt) PBYTE pbJsonExt;

    /* Version 8 */
    DWORD cCredentialHints;
    _Field_size_(cCredentialHints) LPCWSTR *ppwszCredentialHints;

    /* Version 9 */
    PCWSTR pwszRemoteWebOrigin;
    DWORD cbPublicKeyCredentialRequestOptionsJSON;
    _Field_size_bytes_(cbPublicKeyCredentialRequestOptionsJSON) PBYTE pbPublicKeyCredentialRequestOptionsJSON;
    DWORD cbAuthenticatorId;
    _Field_size_bytes_(cbAuthenticatorId) PBYTE pbAuthenticatorId;
} WEBAUTHN_AUTHENTICATOR_GET_ASSERTION_OPTIONS, *PWEBAUTHN_AUTHENTICATOR_GET_ASSERTION_OPTIONS;
typedef const WEBAUTHN_AUTHENTICATOR_GET_ASSERTION_OPTIONS *PCWEBAUTHN_AUTHENTICATOR_GET_ASSERTION_OPTIONS;

/* Attestation */
#define WEBAUTHN_ATTESTATION_DECODE_NONE                            0
#define WEBAUTHN_ATTESTATION_DECODE_COMMON                          1

#define WEBAUTHN_ATTESTATION_VER_TPM_2_0                            L"2.0"

typedef struct _WEBAUTHN_X5C
{
    DWORD cbData;
    _Field_size_bytes_(cbData) PBYTE pbData;
} WEBAUTHN_X5C, *PWEBAUTHN_X5C;

#define WEBAUTHN_COMMON_ATTESTATION_CURRENT_VERSION                 1

typedef struct _WEBAUTHN_COMMON_ATTESTATION
{
    DWORD dwVersion;
    PCWSTR pwszAlg;
    LONG lAlg;
    DWORD cbSignature;
    _Field_size_bytes_(cbSignature) PBYTE pbSignature;
    DWORD cX5c;
    _Field_size_(cX5c) PWEBAUTHN_X5C pX5c;
    PCWSTR pwszVer;
    DWORD cbCertInfo;
    _Field_size_bytes_(cbCertInfo) PBYTE pbCertInfo;
    DWORD cbPubArea;
    _Field_size_bytes_(cbPubArea) PBYTE pbPubArea;
} WEBAUTHN_COMMON_ATTESTATION, *PWEBAUTHN_COMMON_ATTESTATION;
typedef const WEBAUTHN_COMMON_ATTESTATION *PCWEBAUTHN_COMMON_ATTESTATION;

#define WEBAUTHN_ATTESTATION_TYPE_PACKED                            L"packed"
#define WEBAUTHN_ATTESTATION_TYPE_U2F                               L"fido-u2f"
#define WEBAUTHN_ATTESTATION_TYPE_TPM                               L"tpm"
#define WEBAUTHN_ATTESTATION_TYPE_NONE                              L"none"

#define WEBAUTHN_CREDENTIAL_ATTESTATION_VERSION_1                   1
#define WEBAUTHN_CREDENTIAL_ATTESTATION_VERSION_2                   2
#define WEBAUTHN_CREDENTIAL_ATTESTATION_VERSION_3                   3
#define WEBAUTHN_CREDENTIAL_ATTESTATION_VERSION_4                   4
#define WEBAUTHN_CREDENTIAL_ATTESTATION_VERSION_5                   5
#define WEBAUTHN_CREDENTIAL_ATTESTATION_VERSION_6                   6
#define WEBAUTHN_CREDENTIAL_ATTESTATION_VERSION_7                   7
#define WEBAUTHN_CREDENTIAL_ATTESTATION_VERSION_8                   8
#define WEBAUTHN_CREDENTIAL_ATTESTATION_CURRENT_VERSION             WEBAUTHN_CREDENTIAL_ATTESTATION_VERSION_8

typedef struct _WEBAUTHN_CREDENTIAL_ATTESTATION
{
    DWORD dwVersion;
    PCWSTR pwszFormatType;
    DWORD cbAuthenticatorData;
    _Field_size_bytes_(cbAuthenticatorData) PBYTE pbAuthenticatorData;
    DWORD cbAttestation;
    _Field_size_bytes_(cbAttestation) PBYTE pbAttestation;
    DWORD dwAttestationDecodeType;
    PVOID pvAttestationDecode;
    DWORD cbAttestationObject;
    _Field_size_bytes_(cbAttestationObject) PBYTE pbAttestationObject;
    DWORD cbCredentialId;
    _Field_size_bytes_(cbCredentialId) PBYTE pbCredentialId;

    /* Version 2 */
    WEBAUTHN_EXTENSIONS Extensions;

    /* Version 3 */
    DWORD dwUsedTransport;

    /* Version 4 */
    BOOL bEpAtt;
    BOOL bLargeBlobSupported;
    BOOL bResidentKey;

    /* Version 5 */
    BOOL bPrfEnabled;

    /* Version 6 */
    DWORD cbUnsignedExtensionOutputs;
    _Field_size_bytes_(cbUnsignedExtensionOutputs) PBYTE pbUnsignedExtensionOutputs;

    /* Version 7 */
    PWEBAUTHN_HMAC_SECRET_SALT pHmacSecret;
    BOOL bThirdPartyPayment;

    /* Version 8 */
    DWORD dwTransports;
    DWORD cbClientDataJSON;
    _Field_size_bytes_(cbClientDataJSON) PBYTE pbClientDataJSON;
    DWORD cbRegistrationResponseJSON;
    _Field_size_bytes_(cbRegistrationResponseJSON) PBYTE pbRegistrationResponseJSON;
} WEBAUTHN_CREDENTIAL_ATTESTATION, *PWEBAUTHN_CREDENTIAL_ATTESTATION;
typedef const WEBAUTHN_CREDENTIAL_ATTESTATION *PCWEBAUTHN_CREDENTIAL_ATTESTATION;

/* Assertion */
#define WEBAUTHN_CRED_LARGE_BLOB_STATUS_NONE                        0
#define WEBAUTHN_CRED_LARGE_BLOB_STATUS_SUCCESS                     1
#define WEBAUTHN_CRED_LARGE_BLOB_STATUS_NOT_SUPPORTED               2
#define WEBAUTHN_CRED_LARGE_BLOB_STATUS_INVALID_DATA                3
#define WEBAUTHN_CRED_LARGE_BLOB_STATUS_INVALID_PARAMETER           4
#define WEBAUTHN_CRED_LARGE_BLOB_STATUS_NOT_FOUND                   5
#define WEBAUTHN_CRED_LARGE_BLOB_STATUS_MULTIPLE_CREDENTIALS        6
#define WEBAUTHN_CRED_LARGE_BLOB_STATUS_LACK_OF_SPACE               7
#define WEBAUTHN_CRED_LARGE_BLOB_STATUS_PLATFORM_ERROR              8
#define WEBAUTHN_CRED_LARGE_BLOB_STATUS_AUTHENTICATOR_ERROR         9

#define WEBAUTHN_ASSERTION_VERSION_1                                1
#define WEBAUTHN_ASSERTION_VERSION_2                                2
#define WEBAUTHN_ASSERTION_VERSION_3                                3
#define WEBAUTHN_ASSERTION_VERSION_4                                4
#define WEBAUTHN_ASSERTION_VERSION_5                                5
#define WEBAUTHN_ASSERTION_VERSION_6                                6
#define WEBAUTHN_ASSERTION_CURRENT_VERSION                          WEBAUTHN_ASSERTION_VERSION_6

typedef struct _WEBAUTHN_ASSERTION
{
    DWORD dwVersion;
    DWORD cbAuthenticatorData;
    _Field_size_bytes_(cbAuthenticatorData) PBYTE pbAuthenticatorData;
    DWORD cbSignature;
    _Field_size_bytes_(cbSignature) PBYTE pbSignature;
    WEBAUTHN_CREDENTIAL Credential;
    DWORD cbUserId;
    _Field_size_bytes_(cbUserId) PBYTE pbUserId;

    /* Version 2 */
    WEBAUTHN_EXTENSIONS Extensions;
    DWORD cbCredLargeBlob;
    _Field_size_bytes_(cbCredLargeBlob) PBYTE pbCredLargeBlob;
    DWORD dwCredLargeBlobStatus;

    /* Version 3 */
    PWEBAUTHN_HMAC_SECRET_SALT pHmacSecret;

    /* Version 4 */
    DWORD dwUsedTransport;

    /* Version 5 */
    DWORD cbUnsignedExtensionOutputs;
    _Field_size_bytes_(cbUnsignedExtensionOutputs) PBYTE pbUnsignedExtensionOutputs;

    /* Version 6 */
    DWORD cbClientDataJSON;
    _Field_size_bytes_(cbClientDataJSON) PBYTE pbClientDataJSON;
    DWORD cbAuthenticationResponseJSON;
    _Field_size_bytes_(cbAuthenticationResponseJSON) PBYTE pbAuthenticationResponseJSON;
} WEBAUTHN_ASSERTION, *PWEBAUTHN_ASSERTION;
typedef const WEBAUTHN_ASSERTION *PCWEBAUTHN_ASSERTION;

DWORD
WINAPI
WebAuthNGetApiVersionNumber(VOID);

HRESULT
WINAPI
WebAuthNIsUserVerifyingPlatformAuthenticatorAvailable(
    _Out_ BOOL *pbIsUserVerifyingPlatformAuthenticatorAvailable);

HRESULT
WINAPI
WebAuthNAuthenticatorMakeCredential(
    _In_ HWND hWnd,
    _In_ PCWEBAUTHN_RP_ENTITY_INFORMATION pRpInformation,
    _In_ PCWEBAUTHN_USER_ENTITY_INFORMATION pUserInformation,
    _In_ PCWEBAUTHN_COSE_CREDENTIAL_PARAMETERS pPubKeyCredParams,
    _In_ PCWEBAUTHN_CLIENT_DATA pWebAuthNClientData,
    _In_opt_ PCWEBAUTHN_AUTHENTICATOR_MAKE_CREDENTIAL_OPTIONS pWebAuthNMakeCredentialOptions,
    _Outptr_result_maybenull_ PWEBAUTHN_CREDENTIAL_ATTESTATION *ppWebAuthNCredentialAttestation);

HRESULT
WINAPI
WebAuthNAuthenticatorGetAssertion(
    _In_ HWND hWnd,
    _In_ LPCWSTR pwszRpId,
    _In_ PCWEBAUTHN_CLIENT_DATA pWebAuthNClientData,
    _In_opt_ PCWEBAUTHN_AUTHENTICATOR_GET_ASSERTION_OPTIONS pWebAuthNGetAssertionOptions,
    _Outptr_result_maybenull_ PWEBAUTHN_ASSERTION *ppWebAuthNAssertion);

VOID
WINAPI
WebAuthNFreeCredentialAttestation(
    _In_opt_ PWEBAUTHN_CREDENTIAL_ATTESTATION pWebAuthNCredentialAttestation);

VOID
WINAPI
WebAuthNFreeAssertion(
    _In_ PWEBAUTHN_ASSERTION pWebAuthNAssertion);

HRESULT
WINAPI
WebAuthNGetCancellationId(
    _Out_ GUID *pCancellationId);

HRESULT
WINAPI
WebAuthNCancelCurrentOperation(
    _In_ const GUID *pCancellationId);

HRESULT
WINAPI
WebAuthNGetPlatformCredentialList(
    _In_ PCWEBAUTHN_GET_CREDENTIALS_OPTIONS pGetCredentialsOptions,
    _Outptr_result_maybenull_ PWEBAUTHN_CREDENTIAL_DETAILS_LIST *ppCredentialDetailsList);

VOID
WINAPI
WebAuthNFreePlatformCredentialList(
    _In_ PWEBAUTHN_CREDENTIAL_DETAILS_LIST pCredentialDetailsList);

HRESULT
WINAPI
WebAuthNDeletePlatformCredential(
    _In_ DWORD cbCredentialId,
    _In_reads_bytes_(cbCredentialId) const BYTE *pbCredentialId);

HRESULT
WINAPI
WebAuthNGetAuthenticatorList(
    _In_opt_ PCWEBAUTHN_AUTHENTICATOR_DETAILS_OPTIONS pWebAuthNGetAuthenticatorListOptions,
    _Outptr_result_maybenull_ PWEBAUTHN_AUTHENTICATOR_DETAILS_LIST *ppAuthenticatorDetailsList);

VOID
WINAPI
WebAuthNFreeAuthenticatorList(
    _In_ PWEBAUTHN_AUTHENTICATOR_DETAILS_LIST pAuthenticatorDetailsList);

PCWSTR
WINAPI
WebAuthNGetErrorName(
    _In_ HRESULT hr);

HRESULT
WINAPI
WebAuthNGetW3CExceptionDOMError(
    _In_ HRESULT hr);

#ifdef __cplusplus
}
#endif

#endif /* _WEBAUTHN_H_ */
