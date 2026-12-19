/*
 * PROJECT:     ReactOS Kerberos Security Package
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Private definitions of the Kerberos package
 */

#ifndef _KERBP_H_
#define _KERBP_H_

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H
#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winnls.h>
#define NTOS_MODE_USER
#include <ndk/exfuncs.h>
#include <ndk/kefuncs.h>
#include <ndk/obfuncs.h>
#include <ndk/rtlfuncs.h>
#include <ndk/sefuncs.h>
#include <ndk/setypes.h>
#include <ntstatus.h>

#define SECURITY_WIN32
#include <sspi.h>
#include <ntsecapi.h>
#include <ntsecpkg.h>
#include <bcrypt.h>

#include "krbcrypt.h"
#include "krbasn.h"

#include <wine/debug.h>

#ifndef SEC_E_ETYPE_NOT_SUPP
#define SEC_E_ETYPE_NOT_SUPP    ((HRESULT)0x80090341L)
#endif
#ifndef SECPKG_CRED_AUTOLOGON_RESTRICTED
#define SECPKG_CRED_AUTOLOGON_RESTRICTED 0x00000010
#endif

#define KRB_PACKAGE_NAME        L"Kerberos"
#define KRB_PACKAGE_COMMENT     L"Microsoft Kerberos V1.0"
#define KRB_PACKAGE_NAME_A      "Kerberos"
#define KRB_RPC_ID              RPC_C_AUTHN_GSS_KERBEROS
#define KRB_MAX_TOKEN           48000
#define KRB_CAPABILITIES        0x028F3BBF
#define KRB_PACKAGE_VERSION     1

/* Contexts and credentials without a ticket never expire */
#define KRB_NEVER_EXPIRES       0x7FFFFFFFFFFFFFFFLL

/* Well known logon sessions that use the machine account */
#define KRB_SYSTEM_LUID         0x3E7
#define KRB_NETWORK_SERVICE_LUID 0x3E4

/* Registry parameters, see KrbReadParameters */
typedef struct _KRB_PARAMETERS
{
    ULONG SkewTime;             /* minutes */
    ULONG MaxPacketSize;
    ULONG MaxTcpPacketSize;
    ULONG StartupTime;
    ULONG KdcWaitTime;
    ULONG KdcBackoffTime;
    ULONG KdcSendRetries;
    ULONG DefaultEncryptionType;
    ULONG MaxReferralCount;
    ULONG MaximumTickets;
    ULONG TgtRenewalTime;
    ULONG RequestOptions;
    ULONG FarKdcTimeout;
    ULONG NearKdcTimeout;
    ULONG RetryPdc;
    ULONG CacheS4UTickets;
    ULONG KdcValidation;
    ULONG SupportedEncryptionTypes;
    ULONG MaxTokenSize;
    ULONG AllowTgtSessionKey;
} KRB_PARAMETERS, *PKRB_PARAMETERS;

/* Ticket flags as they appear in the KerberosFlags bit string */
#define KRB_TKT_FORWARDABLE     0x40000000
#define KRB_TKT_FORWARDED       0x20000000
#define KRB_TKT_PROXIABLE       0x10000000
#define KRB_TKT_RENEWABLE       0x00800000
#define KRB_TKT_INITIAL         0x00400000
#define KRB_TKT_PRE_AUTHENT     0x00200000
#define KRB_TKT_OK_AS_DELEGATE  0x00040000
#define KRB_TKT_NAME_CANONICALIZE 0x00010000

/* KDC options */
#define KRB_KDC_FORWARDABLE     0x40000000
#define KRB_KDC_FORWARDED       0x20000000
#define KRB_KDC_RENEWABLE       0x00800000
#define KRB_KDC_CANONICALIZE    0x00010000
#define KRB_KDC_CNAME_IN_ADDL   0x00020000
#define KRB_KDC_RENEWABLE_OK    0x00000010
#define KRB_KDC_RENEW           0x00000002
#define KRB_KDC_DEFAULT_OPTIONS 0x40810010

/* AP options */
#define KRB_AP_USE_SESSION_KEY  0x40000000
#define KRB_AP_MUTUAL_REQUIRED  0x20000000

/* Ticket cache entry flags */
#define KRB_CACHE_TGT           0x0001
#define KRB_CACHE_PRIMARY_TGT   0x0002
#define KRB_CACHE_S4U           0x0004
#define KRB_CACHE_SUBMITTED     0x0008

/* Logon session flags */
#define KRB_SESSION_MACHINE     0x0001
#define KRB_SESSION_PASSWORD    0x0002
#define KRB_SESSION_PRIVATE     0x0004
#define KRB_SESSION_NO_TGT      0x0008

#define KRB_MAX_SESSION_KEYS    4

/* A cached ticket */
typedef struct _KRB_TICKET_ENTRY
{
    LIST_ENTRY Link;
    LONG RefCount;
    ULONG CacheFlags;
    UNICODE_STRING ClientName;
    UNICODE_STRING ClientRealm;
    UNICODE_STRING ServerName;
    UNICODE_STRING ServerRealm;
    UNICODE_STRING TargetName;
    UNICODE_STRING TargetRealm;
    UNICODE_STRING AltTargetRealm;
    LONG ClientNameType;
    LONG ServerNameType;
    ULONG TicketFlags;
    LARGE_INTEGER AuthTime;
    LARGE_INTEGER StartTime;
    LARGE_INTEGER EndTime;
    LARGE_INTEGER RenewUntil;
    KRB_KEY SessionKey;
    LONG TicketEType;
    PUCHAR Ticket;
    ULONG TicketLength;
    ULONG KdcCalledIndex;
} KRB_TICKET_ENTRY, *PKRB_TICKET_ENTRY;

/* A Kerberos logon session, one per LUID */
typedef struct _KRB_LOGON_SESSION
{
    LIST_ENTRY Link;
    LONG RefCount;
    LUID LogonId;
    ULONG Flags;
    UNICODE_STRING UserName;
    UNICODE_STRING Realm;
    UNICODE_STRING Password;
    KRB_DATA Salt;
    ULONG KeyCount;
    KRB_KEY Keys[KRB_MAX_SESSION_KEYS];
    LIST_ENTRY Tickets;
    LIST_ENTRY Extra;
    struct _KRB_TICKET_ENTRY *Evidence;
    struct _KRB_LOGON_SESSION *ServiceSession;
} KRB_LOGON_SESSION, *PKRB_LOGON_SESSION;

/* A credential handle */
typedef struct _KRB_CREDENTIAL
{
    ULONG Use;
    LUID LogonId;
    PKRB_LOGON_SESSION Session;
    ULONG ProcessId;
} KRB_CREDENTIAL, *PKRB_CREDENTIAL;

typedef enum _KRB_CONTEXT_STATE
{
    KrbStateIdle,
    KrbStateApReqSent,
    KrbStateApRepSent,
    KrbStateMicPending,
    KrbStateDone
} KRB_CONTEXT_STATE;

/* Context flags shared with the user mode half */
#define KRB_CTX_SERVER          0x0001
#define KRB_CTX_ACCEPTOR_SUBKEY 0x0002
#define KRB_CTX_DCE             0x0004
#define KRB_CTX_GSS_FRAMING     0x0008
#define KRB_CTX_NULL_SESSION    0x0010

/* An LSA mode security context, attributes kept in ISC_RET form */
typedef struct _KRB_CONTEXT
{
    KRB_CONTEXT_STATE State;
    ULONG Flags;
    ULONG Requirements;
    ULONG Attributes;
    ULONG GssFlags;
    ULONG Retries;
    PKRB_LOGON_SESSION Session;
    PKRB_CREDENTIAL Credential;
    PKRB_TICKET_ENTRY Ticket;
    UNICODE_STRING TargetName;
    UNICODE_STRING ClientName;
    UNICODE_STRING ClientRealm;
    KRB_KEY TicketKey;
    KRB_KEY InitiatorSubkey;
    KRB_KEY AcceptorSubkey;
    BOOLEAN HasInitiatorSubkey;
    BOOLEAN HasAcceptorSubkey;
    BOOLEAN MicVerified;
    ULONG SendSeq;
    ULONG RecvSeq;
    LARGE_INTEGER CTime;
    ULONG CUsec;
    LARGE_INTEGER StartTime;
    LARGE_INTEGER EndTime;
    LARGE_INTEGER AuthTime;
    HANDLE Token;
    LUID LogonId;
} KRB_CONTEXT, *PKRB_CONTEXT;

/* Context data handed to the user mode half, strings follow */
typedef struct _KRB_PACKED_CONTEXT
{
    ULONG Size;
    ULONG Flags;
    ULONG Attributes;
    LONG KeyType;
    ULONG KeyLength;
    UCHAR Key[KRB_MAX_KEY_SIZE];
    ULONG SendSeq;
    ULONG RecvSeq;
    ULONG64 Token;
    LARGE_INTEGER StartTime;
    LARGE_INTEGER EndTime;
    LUID LogonId;
    USHORT ClientNameLength;
    USHORT ClientRealmLength;
    USHORT TargetNameLength;
    USHORT Reserved;
} KRB_PACKED_CONTEXT, *PKRB_PACKED_CONTEXT;

/* A replay cache entry */
typedef struct _KRB_REPLAY_ENTRY
{
    LIST_ENTRY Link;
    LARGE_INTEGER Expires;
    UCHAR Digest[16];
} KRB_REPLAY_ENTRY, *PKRB_REPLAY_ENTRY;

/* globals.c */
extern PLSA_SECPKG_FUNCTION_TABLE KrbLsa;
extern PSECPKG_DLL_FUNCTIONS KrbUser;
extern ULONG_PTR KrbPackageId;
extern KRB_PARAMETERS KrbParams;
extern RTL_CRITICAL_SECTION KrbLock;
extern BOOLEAN KrbInLsa;
extern UNICODE_STRING KrbMachineName;
extern UNICODE_STRING KrbDnsDomain;
extern UNICODE_STRING KrbNetbiosDomain;
extern UNICODE_STRING KrbMachineRealm;
extern PSID KrbDomainSid;
extern LARGE_INTEGER KrbSkew;
extern LONGLONG KrbClockOffset;

/* kerberos.c */
PVOID
KrbAlloc(
    _In_ SIZE_T Size);

VOID
KrbFree(
    _In_opt_ PVOID Buffer);

NTSTATUS
KrbDupString(
    _Out_ PUNICODE_STRING Target,
    _In_opt_ PCUNICODE_STRING Source);

NTSTATUS
KrbDupWide(
    _Out_ PUNICODE_STRING Target,
    _In_reads_(Chars) PCWSTR Source,
    _In_ ULONG Chars);

VOID
KrbFreeString(
    _Inout_ PUNICODE_STRING String);

VOID
KrbUpcaseString(
    _Inout_ PUNICODE_STRING String);

NTSTATUS
KrbUtf8ToUnicode(
    _In_ const KRB_DATA *Utf8,
    _Out_ PUNICODE_STRING String);

NTSTATUS
KrbUnicodeToUtf8(
    _In_ PCUNICODE_STRING String,
    _Out_ PKRB_DATA Utf8);

VOID
KrbGetTime(
    _Out_ PLARGE_INTEGER Now,
    _Out_opt_ PULONG Usec);

VOID
KrbReadParameters(VOID);

NTSTATUS
KrbLoadMachineIdentity(VOID);

PCUNICODE_STRING
KrbGetMachinePassword(
    _In_ ULONG Which);

NTSTATUS
KrbMapKdcError(
    _In_ LONG ErrorCode);

/* kdc.c */
NTSTATUS
KrbKdcInitialize(VOID);

NTSTATUS
KrbCallKdc(
    _In_ PCUNICODE_STRING Realm,
    _In_ const KRB_DATA *Request,
    _Out_ PKRB_DATA Reply,
    _In_ BOOLEAN ForceTcp);

NTSTATUS
KrbAddBindingCacheEntry(
    _In_ PCUNICODE_STRING Realm,
    _In_ PCUNICODE_STRING KdcAddress,
    _In_ ULONG AddressType,
    _In_ ULONG Flags,
    _In_ ULONG DcFlags,
    _In_ ULONG CacheFlags);

NTSTATUS
KrbQueryBindingCache(
    _Out_ PKERB_QUERY_BINDING_CACHE_RESPONSE *Response,
    _Out_ PULONG ResponseSize,
    _In_ PLSA_CLIENT_REQUEST ClientRequest);

VOID
KrbPurgeBindingCache(
    _In_ BOOLEAN PinnedToo);

NTSTATUS
KrbPinKdc(
    _In_ PCUNICODE_STRING Realm,
    _In_ PCUNICODE_STRING KdcAddress,
    _In_ ULONG DcFlags);

/* cache.c */
NTSTATUS
KrbCreateSession(
    _In_ PLUID LogonId,
    _In_ PCUNICODE_STRING UserName,
    _In_ PCUNICODE_STRING Realm,
    _In_opt_ PCUNICODE_STRING Password,
    _In_ ULONG Flags,
    _Out_ PKRB_LOGON_SESSION *Session);

PKRB_LOGON_SESSION
KrbReferenceSession(
    _In_ PLUID LogonId);

VOID
KrbReleaseSession(
    _In_ PKRB_LOGON_SESSION Session);

VOID
KrbRemoveSession(
    _In_ PLUID LogonId);

PKRB_LOGON_SESSION
KrbGetMachineSession(VOID);

NTSTATUS
KrbSessionKeyForEType(
    _In_ PKRB_LOGON_SESSION Session,
    _In_ LONG EType,
    _In_opt_ const KRB_DATA *Salt,
    _In_opt_ const KRB_DATA *Params,
    _Out_ PKRB_KEY Key);

PKRB_TICKET_ENTRY
KrbAllocTicket(VOID);

VOID
KrbReleaseTicket(
    _In_opt_ PKRB_TICKET_ENTRY Ticket);

VOID
KrbCacheTicket(
    _In_ PKRB_LOGON_SESSION Session,
    _In_ PKRB_TICKET_ENTRY Ticket);

PKRB_TICKET_ENTRY
KrbFindTicket(
    _In_ PKRB_LOGON_SESSION Session,
    _In_opt_ PCUNICODE_STRING ServerName,
    _In_opt_ PCUNICODE_STRING Realm,
    _In_ ULONG RequiredFlags);

ULONG
KrbPurgeTickets(
    _In_ PKRB_LOGON_SESSION Session,
    _In_opt_ PCUNICODE_STRING ServerName,
    _In_opt_ PCUNICODE_STRING Realm);

NTSTATUS
KrbCheckReplay(
    _In_ const KRB_DATA *Authenticator,
    _In_ PLARGE_INTEGER CTime);

NTSTATUS
KrbTicketFromKrbCred(
    _In_ const KRB_DATA *Cred,
    _In_opt_ const KRB_KEY *Key,
    _In_opt_ const KRB_KEY *AltKey,
    _Out_ PKRB_TICKET_ENTRY *Result);

NTSTATUS
KrbTicketToKrbCred(
    _In_ PKRB_TICKET_ENTRY Entry,
    _In_opt_ const KRB_KEY *Key,
    _Out_ PKRB_DATA Cred);

/* client.c */
NTSTATUS
KrbGetTgt(
    _In_ PKRB_LOGON_SESSION Session,
    _Out_ PKRB_TICKET_ENTRY *Tgt);

NTSTATUS
KrbAsExchange(
    _In_ PKRB_LOGON_SESSION Session,
    _In_opt_ const KRB_NAME *Service,
    _Out_ PKRB_TICKET_ENTRY *Ticket);

NTSTATUS
KrbGetServiceTicket(
    _In_ PKRB_LOGON_SESSION Session,
    _In_ PCUNICODE_STRING Target,
    _In_ ULONG KdcOptions,
    _Out_ PKRB_TICKET_ENTRY *Ticket);

NTSTATUS
KrbS4USelf(
    _In_ PKRB_LOGON_SESSION Service,
    _In_ PCUNICODE_STRING ClientName,
    _In_ PCUNICODE_STRING ClientRealm,
    _Out_ PKRB_TICKET_ENTRY *Ticket);

NTSTATUS
KrbS4UProxy(
    _In_ PKRB_LOGON_SESSION Service,
    _In_ PKRB_TICKET_ENTRY Evidence,
    _In_ PCUNICODE_STRING Target,
    _Out_ PKRB_TICKET_ENTRY *Ticket);

NTSTATUS
KrbParsePrincipal(
    _In_ PCUNICODE_STRING Text,
    _In_ LONG DefaultType,
    _Out_ PKRB_NAME Name,
    _Out_ PUNICODE_STRING Realm);

VOID
KrbFreeName(
    _Inout_ PKRB_NAME Name);

NTSTATUS
KrbNameToString(
    _In_ const KRB_NAME *Name,
    _Out_ PUNICODE_STRING String);

NTSTATUS
KrbBuildDefaultSalt(
    _In_ PCUNICODE_STRING Realm,
    _In_ const KRB_NAME *Name,
    _Out_ PKRB_DATA Salt);

NTSTATUS
KrbBuildMachineSalt(
    _Out_ PKRB_DATA Salt);

NTSTATUS
KrbSplitName(
    _In_ PCUNICODE_STRING Text,
    _In_ LONG Type,
    _Out_ PKRB_NAME Name);

VOID
KrbSkewedTime(
    _Out_ PLARGE_INTEGER Now,
    _Out_ PULONG Usec);

NTSTATUS
KrbGetForwardedTgt(
    _In_ PKRB_LOGON_SESSION Session,
    _In_ PCUNICODE_STRING Realm,
    _Out_ PKRB_TICKET_ENTRY *Ticket);

/* pac.c */
typedef struct _KRB_PAC_INFO
{
    PSID UserSid;
    PSID PrimaryGroupSid;
    PTOKEN_GROUPS Groups;
    UNICODE_STRING EffectiveName;
    UNICODE_STRING FullName;
    UNICODE_STRING LogonScript;
    UNICODE_STRING ProfilePath;
    UNICODE_STRING HomeDirectory;
    UNICODE_STRING HomeDirectoryDrive;
    UNICODE_STRING LogonServer;
    UNICODE_STRING LogonDomainName;
    UNICODE_STRING Upn;
    UNICODE_STRING DnsDomainName;
    LARGE_INTEGER LogonTime;
    LARGE_INTEGER LogoffTime;
    LARGE_INTEGER KickOffTime;
    LARGE_INTEGER PasswordLastSet;
    LARGE_INTEGER PasswordCanChange;
    LARGE_INTEGER PasswordMustChange;
    USHORT LogonCount;
    USHORT BadPasswordCount;
    ULONG UserFlags;
    ULONG UserAccountControl;
} KRB_PAC_INFO, *PKRB_PAC_INFO;

NTSTATUS
KrbFindPac(
    _In_ const KRB_DATA *AuthData,
    _Out_ PKRB_DATA Pac);

NTSTATUS
KrbVerifyPac(
    _In_ const KRB_DATA *Pac,
    _In_ const KRB_KEY *ServerKey,
    _In_ PLARGE_INTEGER AuthTime,
    _In_ PCUNICODE_STRING ClientName);

NTSTATUS
KrbParsePac(
    _In_ const KRB_DATA *Pac,
    _Out_ PKRB_PAC_INFO Info);

VOID
KrbFreePacInfo(
    _Inout_ PKRB_PAC_INFO Info);

NTSTATUS
KrbBuildTokenInfo(
    _In_ PKRB_PAC_INFO Info,
    _In_ PLARGE_INTEGER Expiration,
    _Out_ PLSA_TOKEN_INFORMATION_V1 *TokenInfo);

VOID
KrbFreeTokenInfo(
    _In_opt_ PLSA_TOKEN_INFORMATION_V1 TokenInfo);

/* server.c */
NTSTATUS
KrbGetServerKey(
    _In_ PKRB_CREDENTIAL Credential,
    _In_ LONG EType,
    _In_ ULONG Kvno,
    _In_ ULONG Attempt,
    _Out_ PKRB_KEY Key);

NTSTATUS
KrbDecryptTicket(
    _In_ PKRB_CREDENTIAL Credential,
    _In_ const KRB_TICKET *Ticket,
    _Out_ PKRB_ENC_TICKET Part,
    _Out_ PKRB_DATA Plain,
    _Out_ PKRB_KEY ServerKey,
    _Out_ PLONG KrbError);

NTSTATUS
KrbPacFromTicket(
    _In_ PKRB_ENC_TICKET Part,
    _In_ const KRB_KEY *ServerKey,
    _Out_ PKRB_PAC_INFO Info);

NTSTATUS
KrbTokenFromTicket(
    _In_ PKRB_ENC_TICKET Part,
    _In_ const KRB_KEY *ServerKey,
    _In_ SECURITY_LOGON_TYPE LogonType,
    _In_ SECURITY_IMPERSONATION_LEVEL Level,
    _Out_ PLUID LogonId,
    _Out_ PHANDLE Token,
    _Out_opt_ PKRB_PAC_INFO PacInfo);

NTSTATUS
KrbCreateNetworkSession(
    _In_ PLUID LogonId,
    _In_ PKRB_PAC_INFO PacInfo,
    _In_ const KRB_DATA *ClientRealm,
    _In_ const KRB_ENC_TICKET *Part,
    _In_ const KRB_TICKET *Ticket,
    _In_opt_ PKRB_LOGON_SESSION ServiceSession,
    _Out_ PKRB_LOGON_SESSION *Session);

/* gss.c */
typedef struct _KRB_GSS_STATE
{
    KRB_KEY Key;
    ULONG Flags;
    ULONG Attributes;
    ULONG SendSeq;
    ULONG RecvSeq;
} KRB_GSS_STATE, *PKRB_GSS_STATE;

NTSTATUS
KrbGssMakeSignature(
    _Inout_ PKRB_GSS_STATE State,
    _Inout_ PSecBufferDesc Message);

NTSTATUS
KrbGssVerifySignature(
    _Inout_ PKRB_GSS_STATE State,
    _Inout_ PSecBufferDesc Message,
    _Out_ PULONG Qop);

NTSTATUS
KrbGssSeal(
    _Inout_ PKRB_GSS_STATE State,
    _In_ ULONG Qop,
    _Inout_ PSecBufferDesc Message);

NTSTATUS
KrbGssUnseal(
    _Inout_ PKRB_GSS_STATE State,
    _Inout_ PSecBufferDesc Message,
    _Out_ PULONG Qop);

VOID
KrbGssSizes(
    _In_ const KRB_GSS_STATE *State,
    _Out_ PSecPkgContext_Sizes Sizes);

/* context.c */
extern SECPKG_FUNCTION_TABLE KrbLsaTable;

NTSTATUS
KrbMapSecStatus(
    _In_ NTSTATUS Status);

/* usermode.c */
extern SECPKG_USER_FUNCTION_TABLE KrbUserTable;

NTSTATUS
NTAPI
SpInstanceInit(
    _In_ ULONG Version,
    _In_ PSECPKG_DLL_FUNCTIONS FunctionTable,
    _Inout_ PVOID *UserFunctions);

/* callpkg.c */
NTSTATUS
NTAPI
KrbCallPackage(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_reads_bytes_(SubmitBufferLength) PVOID ProtocolSubmitBuffer,
    _In_ PVOID ClientBufferBase,
    _In_ ULONG SubmitBufferLength,
    _Outptr_result_bytebuffer_(*ReturnBufferLength) PVOID *ProtocolReturnBuffer,
    _Out_ PULONG ReturnBufferLength,
    _Out_ PNTSTATUS ProtocolStatus);

NTSTATUS
NTAPI
KrbCallPackageUntrusted(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_reads_bytes_(SubmitBufferLength) PVOID ProtocolSubmitBuffer,
    _In_ PVOID ClientBufferBase,
    _In_ ULONG SubmitBufferLength,
    _Outptr_result_bytebuffer_(*ReturnBufferLength) PVOID *ProtocolReturnBuffer,
    _Out_ PULONG ReturnBufferLength,
    _Out_ PNTSTATUS ProtocolStatus);

NTSTATUS
NTAPI
KrbCallPackagePassthrough(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_reads_bytes_(SubmitBufferLength) PVOID ProtocolSubmitBuffer,
    _In_ PVOID ClientBufferBase,
    _In_ ULONG SubmitBufferLength,
    _Outptr_result_bytebuffer_(*ReturnBufferLength) PVOID *ProtocolReturnBuffer,
    _Out_ PULONG ReturnBufferLength,
    _Out_ PNTSTATUS ProtocolStatus);

/* logon.c */
NTSTATUS
NTAPI
KrbLogonUserEx2(
    _In_ PLSA_CLIENT_REQUEST ClientRequest,
    _In_ SECURITY_LOGON_TYPE LogonType,
    _In_reads_bytes_(SubmitBufferSize) PVOID ProtocolSubmitBuffer,
    _In_ PVOID ClientBufferBase,
    _In_ ULONG SubmitBufferSize,
    _Outptr_result_bytebuffer_(*ProfileBufferSize) PVOID *ProfileBuffer,
    _Out_ PULONG ProfileBufferSize,
    _Out_ PLUID LogonId,
    _Out_ PNTSTATUS SubStatus,
    _Out_ PLSA_TOKEN_INFORMATION_TYPE TokenInformationType,
    _Outptr_ PVOID *TokenInformation,
    _Out_ PUNICODE_STRING *AccountName,
    _Out_ PUNICODE_STRING *AuthenticatingAuthority,
    _Out_ PUNICODE_STRING *MachineName,
    _Out_ PSECPKG_PRIMARY_CRED PrimaryCredentials,
    _Outptr_ PSECPKG_SUPPLEMENTAL_CRED_ARRAY *SupplementalCredentials);

VOID
NTAPI
KrbLogonTerminated(
    _In_ PLUID LogonId);

#endif /* _KERBP_H_ */
