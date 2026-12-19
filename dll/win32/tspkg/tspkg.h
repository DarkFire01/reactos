/*
 * PROJECT:     ReactOS TS Service Security Package
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Shared definitions of the TSSSP package
 */

#ifndef _TSPKG_H_
#define _TSPKG_H_

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H
#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winnls.h>
#define NTOS_MODE_USER
#include <ndk/obfuncs.h>
#include <ndk/rtlfuncs.h>
#include <ndk/sefuncs.h>
#include <ndk/setypes.h>
#include <ntstatus.h>

#define SECURITY_WIN32
#include <sspi.h>
#include <secext.h>
#include <ntsecapi.h>
#include <ntsecpkg.h>
#include <wincrypt.h>
#include <bcrypt.h>
#include <credssp.h>

#include <wine/debug.h>

#ifndef NEGOSSP_NAME_W
#define NEGOSSP_NAME_W          L"Negotiate"
#endif

#define TSP_PACKAGE_NAME        L"TSSSP"
#define TSP_PACKAGE_COMMENT     L"TS Service Security Package"
#define TSP_RPC_ID              22
#define TSP_MAX_TOKEN           13000
#define TSP_CAPABILITIES        (SECPKG_FLAG_CONNECTION | SECPKG_FLAG_MULTI_REQUIRED | \
                                 SECPKG_FLAG_ACCEPT_WIN32_NAME | SECPKG_FLAG_MUTUAL_AUTH | \
                                 SECPKG_FLAG_APPCONTAINER_CHECKS)

/* Contexts never expire */
#define TSP_NEVER_EXPIRES       0x7FFFFF36D5969FFFLL

/* Version the server writes into every TSRequest */
#define TSP_PROTOCOL_VERSION    6

#define TSP_NONCE_SIZE          32
#define TSP_HASH_SIZE           32

/* TSCredentials credType values */
#define TSP_CRED_PASSWORD       1
#define TSP_CRED_SMARTCARD      2
#define TSP_CRED_LOOPBACK       4
#define TSP_CRED_REMOTE_GUARD   6

/* Context flags reported through SECPKG_ATTR_SERVER_AUTH_FLAGS */
#define TSP_FLAG_LOOPBACK       CREDSSP_SERVER_AUTH_LOOPBACK

/* Where the delegated credentials come from; also the policy table index */
#define TSP_SOURCE_DEFAULT      0
#define TSP_SOURCE_SAVED        1
#define TSP_SOURCE_FRESH        2

/* The one target name that counts as a loopback connection */
#define TSP_LOOPBACK_TARGET     L"vs-debug/localhost"

/* Certificate blob formats handed in by credssp.dll */
#define TSP_CERT_BLOB_HASH          1
#define TSP_CERT_BLOB_HASH_STORE    2
#define TSP_CERT_BLOB_ENCODED       3

#ifndef SCH_MACHINE_CERT_HASH
#define SCH_MACHINE_CERT_HASH 0x00000001

typedef struct _SCHANNEL_CERT_HASH
{
    DWORD dwLength;
    DWORD dwFlags;
    HCRYPTPROV hProv;
    BYTE ShaHash[20];
} SCHANNEL_CERT_HASH, *PSCHANNEL_CERT_HASH;

typedef struct _SCHANNEL_CERT_HASH_STORE
{
    DWORD dwLength;
    DWORD dwFlags;
    HCRYPTPROV hProv;
    BYTE ShaHash[20];
    WCHAR pwszStoreName[128];
} SCHANNEL_CERT_HASH_STORE, *PSCHANNEL_CERT_HASH_STORE;
#endif

#ifndef KerbNoElevationLogon
#define TSP_KERB_NO_ELEVATION_LOGON 83
#else
#define TSP_KERB_NO_ELEVATION_LOGON KerbNoElevationLogon
#endif

typedef struct _TSP_KERB_UNLOCK_LOGON
{
    KERB_INTERACTIVE_LOGON Logon;
    LUID LogonId;
} TSP_KERB_UNLOCK_LOGON, *PTSP_KERB_UNLOCK_LOGON;

/* DER *********************************************************************/

typedef struct _TSP_BLOB
{
    PUCHAR Data;
    ULONG Length;
} TSP_BLOB, *PTSP_BLOB;

typedef struct _TSP_DER_WRITER
{
    PUCHAR Data;
    ULONG Length;
    ULONG Capacity;
    BOOLEAN Failed;
} TSP_DER_WRITER, *PTSP_DER_WRITER;

#define TSP_FIELD_NEGO_TOKENS   0x80
#define TSP_FIELD_AUTH_INFO     0x40
#define TSP_FIELD_PUB_KEY_AUTH  0x20
#define TSP_FIELD_ERROR_CODE    0x10
#define TSP_FIELD_CLIENT_NONCE  0x08

#define TSP_MAX_NEGO_TOKENS     8

typedef struct _TSP_REQUEST
{
    ULONG Present;
    ULONG Version;
    ULONG TokenCount;
    TSP_BLOB Tokens[TSP_MAX_NEGO_TOKENS];
    TSP_BLOB AuthInfo;
    TSP_BLOB PubKeyAuth;
    LONG ErrorCode;
    TSP_BLOB ClientNonce;
} TSP_REQUEST, *PTSP_REQUEST;

typedef struct _TSP_PASSWORD_CREDS
{
    TSP_BLOB DomainName;
    TSP_BLOB UserName;
    TSP_BLOB Password;
} TSP_PASSWORD_CREDS, *PTSP_PASSWORD_CREDS;

BOOLEAN
TspDecodeRequest(
    _In_reads_bytes_(Length) PUCHAR Data,
    _In_ ULONG Length,
    _Out_ PTSP_REQUEST Request);

BOOLEAN
TspDecodeCredentials(
    _In_reads_bytes_(Length) PUCHAR Data,
    _In_ ULONG Length,
    _Out_ PLONG CredType,
    _Out_ PTSP_BLOB Credentials);

BOOLEAN
TspDecodePasswordCreds(
    _In_reads_bytes_(Length) PUCHAR Data,
    _In_ ULONG Length,
    _Out_ PTSP_PASSWORD_CREDS Creds);

BOOLEAN
TspEncodeRequest(
    _In_ PTSP_REQUEST Request,
    _Out_ PTSP_DER_WRITER Writer);

BOOLEAN
TspEncodeCredentials(
    _In_ LONG CredType,
    _In_ PTSP_BLOB Credentials,
    _Out_ PTSP_DER_WRITER Writer);

BOOLEAN
TspEncodePasswordCreds(
    _In_ PTSP_PASSWORD_CREDS Creds,
    _Out_ PTSP_DER_WRITER Writer);

VOID
TspFreeWriter(
    _Inout_ PTSP_DER_WRITER Writer);

/* Packed context passed from LSA to the client process ********************/

typedef struct _TSP_PACKED_STRING
{
    ULONG Length;
    ULONG Offset;
} TSP_PACKED_STRING, *PTSP_PACKED_STRING;

typedef struct _TSP_PACKED_CONTEXT
{
    ULONG64 Token;
    ULONG64 FullToken;
    ULONG64 IdentifyToken;
    ULONG Flags;
    ULONG HasCredentials;
    TSP_PACKED_STRING UserName;
    TSP_PACKED_STRING DomainName;
    TSP_PACKED_STRING Password;
    ULONG PackageCapabilities;
    USHORT PackageVersion;
    USHORT PackageRpcId;
    ULONG PackageMaxToken;
    TSP_PACKED_STRING PackageName;
    TSP_PACKED_STRING PackageComment;
    ULONG TrustErrorStatus;
    ULONG TrustInfoStatus;
} TSP_PACKED_CONTEXT, *PTSP_PACKED_CONTEXT;

/* LSA mode objects ********************************************************/

/* Password credentials; the password is padded to 8 bytes and kept protected */
typedef struct _TSP_PRIMARY_CREDS
{
    ULONG CredType;
    UNICODE_STRING DomainName;
    UNICODE_STRING UserName;
    UNICODE_STRING Password;
} TSP_PRIMARY_CREDS, *PTSP_PRIMARY_CREDS;

typedef struct _TSP_CREDENTIAL
{
    LONG References;
    ULONG CredentialUse;
    CredHandle Inner;
    LUID LogonId;
    ULONG ProcessId;
    ULONG SuppliedFlags;
    PTSP_PRIMARY_CREDS Supplied;
    PTSP_PRIMARY_CREDS Default;
} TSP_CREDENTIAL, *PTSP_CREDENTIAL;

typedef struct _TSP_CONTEXT
{
    ULONG ProcessId;
    PTSP_CREDENTIAL Credential;
    CtxtHandle Inner;
    BOOLEAN HasInner;
    BOOLEAN Done;
    BOOLEAN Loopback;
    BOOLEAN CertVerified;
    ULONG Version;
    ULONG Flags;
    ULONG ContextRequirements;
    ULONG Source;
    UNICODE_STRING Target;
    PTSP_PRIMARY_CREDS Saved;
    CERT_TRUST_STATUS Trust;
    PUCHAR PublicKey;
    ULONG PublicKeyLength;
    UCHAR Nonce[TSP_NONCE_SIZE];
    UCHAR ClientHash[TSP_HASH_SIZE];
    UCHAR ServerHash[TSP_HASH_SIZE];
} TSP_CONTEXT, *PTSP_CONTEXT;

/* Globals *****************************************************************/

extern PLSA_SECPKG_FUNCTION_TABLE TspLsaFunctions;
extern PSECPKG_DLL_FUNCTIONS TspDllFunctions;
extern SECPKG_USER_FUNCTION_TABLE TspUserFunctionTable;

/* CredSSP parameters, refreshed when their keys change */
extern ULONG TspEncryptionOracle;
extern ULONG TspCacheCrlIgnoreUnknown;
extern ULONG TspIgnoreServerAuthEku;
extern ULONG TspDisableLoopback;

extern const CHAR TspClientToServer[];
extern const CHAR TspServerToClient[];

PVOID
TspAlloc(
    _In_ SIZE_T Size);

VOID
TspFree(
    _In_opt_ PVOID Buffer);

VOID
TspFreeSecret(
    _In_opt_ PVOID Buffer,
    _In_ SIZE_T Size);

PSecBuffer
TspFindToken(
    _In_ PSecBufferDesc Desc,
    _In_ ULONG Skip);

VOID
TspDereferenceCredential(
    _In_ PTSP_CREDENTIAL Credential);

VOID
TspFreeContext(
    _In_ PTSP_CONTEXT Context);

NTSTATUS
TspDecrypt(
    _In_ PCtxtHandle Inner,
    _In_ PTSP_BLOB Input,
    _Out_ PUCHAR *Output,
    _Out_ PULONG OutputLength);

NTSTATUS
TspEncrypt(
    _In_ PCtxtHandle Inner,
    _In_reads_bytes_(Length) PUCHAR Data,
    _In_ ULONG Length,
    _Out_ PTSP_BLOB Output);

NTSTATUS
TspSha256(
    _In_ PCSTR Label,
    _In_reads_(TSP_NONCE_SIZE) PUCHAR Nonce,
    _In_reads_bytes_(KeyLength) PUCHAR Key,
    _In_ ULONG KeyLength,
    _Out_writes_(TSP_HASH_SIZE) PUCHAR Hash);

NTSTATUS
TspMapClientContext(
    _In_ PTSP_CONTEXT Context,
    _Out_ PSecBuffer ContextData);

/* client.c */

NTSTATUS
TspAcquireOutbound(
    _In_ PTSP_CREDENTIAL Credential,
    _In_opt_ PVOID AuthorizationData,
    _Out_ PSEC_WINNT_AUTH_IDENTITY_EXW *Identity);

VOID
TspFreeIdentity(
    _In_opt_ PSEC_WINNT_AUTH_IDENTITY_EXW Identity);

VOID
TspFreePrimaryCreds(
    _In_opt_ PTSP_PRIMARY_CREDS Creds);

NTSTATUS
NTAPI
TspSpInitLsaModeContext(
    _In_opt_ LSA_SEC_HANDLE CredentialHandle,
    _In_opt_ LSA_SEC_HANDLE ContextHandle,
    _In_opt_ PUNICODE_STRING TargetName,
    _In_ ULONG ContextRequirements,
    _In_ ULONG TargetDataRep,
    _In_opt_ PSecBufferDesc InputBuffers,
    _Out_ PLSA_SEC_HANDLE NewContextHandle,
    _Inout_ PSecBufferDesc OutputBuffers,
    _Out_ PULONG ContextAttributes,
    _Out_ PTimeStamp ExpirationTime,
    _Out_ PBOOLEAN MappedContext,
    _Out_ PSecBuffer ContextData);

NTSTATUS
NTAPI
TspSpAcceptCredentials(
    _In_ SECURITY_LOGON_TYPE LogonType,
    _In_ PUNICODE_STRING AccountName,
    _In_ PSECPKG_PRIMARY_CRED PrimaryCredentials,
    _In_opt_ PSECPKG_SUPPLEMENTAL_CRED SupplementalCredentials);

VOID
TspForgetDefaultCreds(
    _In_ PLUID LogonId);

/* policy.c */

NTSTATUS
TspIsDelegationAllowed(
    _In_opt_ PCWSTR Target,
    _In_ ULONG Source,
    _Out_ PBOOLEAN Allowed);

NTSTATUS
TspIsNtlmServerAuthAllowed(
    _In_opt_ PCWSTR Target,
    _In_ ULONG Source,
    _Out_ PBOOLEAN Allowed);

NTSTATUS
TspDefaultCredsAllowed(
    _Out_ PBOOLEAN Allowed);

#endif /* _TSPKG_H_ */
