/*
 * PROJECT:     ReactOS Schannel
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Private definitions for the TLS security package
 */

#pragma once

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <malloc.h>

#define _INC_WINDOWS
#define COM_NO_WINDOWS_H

#include <ntstatus.h>
#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winnls.h>
#include <winreg.h>
#define SECURITY_WIN32
#include <sspi.h>
#include <ntsecapi.h>
#include <ntsecpkg.h>
#include <wincrypt.h>
#include <schannel.h>
#include <bcrypt.h>
#include <ncrypt.h>
#include <sslprovider.h>
#include <symcrypt.h>

#ifndef SECBUFFER_ALERT
#define SECBUFFER_ALERT 17
#endif

#ifndef SECQOP_WRAP_OOB_DATA
#define SECQOP_WRAP_OOB_DATA 0x40000000
#endif

#ifndef CERT_NCRYPT_KEY_SPEC
#define CERT_NCRYPT_KEY_SPEC 0xFFFFFFFF
#endif

#ifndef CRYPT_ACQUIRE_ALLOW_NCRYPT_KEY_FLAG
#define CRYPT_ACQUIRE_ALLOW_NCRYPT_KEY_FLAG 0x00010000
#endif

#ifndef SEC_E_APPLICATION_PROTOCOL_MISMATCH
#define SEC_E_APPLICATION_PROTOCOL_MISMATCH ((HRESULT)0x80090367L)
#endif

#ifndef CALG_ECDH_EPHEM
#define CALG_ECDH_EPHEM 0xAE06
#endif

#ifndef CALG_ECDSA
#define CALG_ECDSA 0x2203
#endif

#ifndef szOID_ECC_PUBLIC_KEY
#define szOID_ECC_PUBLIC_KEY "1.2.840.10045.2.1"
#endif

/* Sizes and limits */
#define SCHAN_RECORD_HEADER     5
#define SCHAN_MAX_PLAINTEXT     16384
#define SCHAN_MAX_RECORD_BODY   (SCHAN_MAX_PLAINTEXT + 2048)
#define SCHAN_MAX_HANDSHAKE     (64 * 1024)
#define SCHAN_RANDOM_SIZE       32
#define SCHAN_MASTER_SIZE       48
#define SCHAN_VERIFY_SIZE       12
#define SCHAN_MAX_HASH          64
#define SCHAN_MAX_SIG_SCHEMES   32
#define SCHAN_MAX_GROUPS        16
#define SCHAN_MAX_WARNINGS      5
#define SCHAN_MAX_SHARES        2
#define SCHAN_TLS13_TAG         16
#define SCHAN_TLS13_IV          12

/* Every server side and client side protocol bit */
#define SCHAN_PROT_SERVER_MASK  0x40051555
#define SCHAN_PROT_CLIENT_MASK  0x800A2AAA

#define SCHAN_PACKAGE_CAPS      0x004107B3
#define SCHAN_PACKAGE_MAX_TOKEN 0x6000
#define SCHAN_DEFAULT_EXPIRY    0x7FFFFF36D5969FFFLL

/* Wire values from RFC 5246, 4492, 5746, 7627, 8446 */
#define TLS_VERSION_1_2         0x0303
#define TLS_VERSION_1_3         0x0304

#define TLS_CONTENT_CCS         20
#define TLS_CONTENT_ALERT       21
#define TLS_CONTENT_HANDSHAKE   22
#define TLS_CONTENT_APPDATA     23

#define TLS_HS_HELLO_REQUEST    0
#define TLS_HS_CLIENT_HELLO     1
#define TLS_HS_SERVER_HELLO     2
#define TLS_HS_NEW_TICKET       4
#define TLS_HS_END_OF_EARLY     5
#define TLS_HS_ENCRYPTED_EXT    8
#define TLS_HS_CERTIFICATE      11
#define TLS_HS_SERVER_KX        12
#define TLS_HS_CERT_REQUEST     13
#define TLS_HS_SERVER_DONE      14
#define TLS_HS_CERT_VERIFY      15
#define TLS_HS_CLIENT_KX        16
#define TLS_HS_FINISHED         20
#define TLS_HS_CERT_STATUS      22
#define TLS_HS_KEY_UPDATE       24
#define TLS_HS_MESSAGE_HASH     254

#define TLS_EXT_SERVER_NAME     0x0000
#define TLS_EXT_STATUS_REQUEST  0x0005
#define TLS_EXT_GROUPS          0x000A
#define TLS_EXT_POINT_FORMATS   0x000B
#define TLS_EXT_SIG_ALGS        0x000D
#define TLS_EXT_ALPN            0x0010
#define TLS_EXT_EMS             0x0017
#define TLS_EXT_TICKET          0x0023
#define TLS_EXT_PRE_SHARED_KEY  0x0029
#define TLS_EXT_EARLY_DATA      0x002A
#define TLS_EXT_VERSIONS        0x002B
#define TLS_EXT_COOKIE          0x002C
#define TLS_EXT_PSK_MODES       0x002D
#define TLS_EXT_CERT_AUTHS      0x002F
#define TLS_EXT_POST_HS_AUTH    0x0031
#define TLS_EXT_SIG_ALGS_CERT   0x0032
#define TLS_EXT_KEY_SHARE       0x0033
#define TLS_EXT_RENEGOTIATION   0xFF01

#define TLS_SCSV_RENEGOTIATION  0x00FF

#define TLS_GROUP_P256          23
#define TLS_GROUP_P384          24
#define TLS_GROUP_P521          25
#define TLS_GROUP_X25519        29

#define TLS_SIG_RSA_SHA1        0x0201
#define TLS_SIG_ECDSA_SHA1      0x0203
#define TLS_SIG_RSA_SHA256      0x0401
#define TLS_SIG_ECDSA_SHA256    0x0403
#define TLS_SIG_RSA_SHA384      0x0501
#define TLS_SIG_ECDSA_SHA384    0x0503
#define TLS_SIG_RSA_SHA512      0x0601
#define TLS_SIG_ECDSA_SHA512    0x0603
#define TLS_SIG_PSS_SHA256      0x0804
#define TLS_SIG_PSS_SHA384      0x0805
#define TLS_SIG_PSS_SHA512      0x0806

#define TLS_ALERT_LEVEL_WARNING 1
#define TLS_ALERT_LEVEL_FATAL   2
#define SCHAN_ALERT_MISSING_EXT 109

/* Hash, key and cipher selectors */
typedef enum _SCHAN_HASH
{
    SchanHashNone = 0,
    SchanHashSha1,
    SchanHashSha256,
    SchanHashSha384,
    SchanHashSha512
} SCHAN_HASH;

typedef enum _SCHAN_KX
{
    SchanKxTls13 = 0,
    SchanKxRsa = 1,
    SchanKxEcdheRsa,
    SchanKxEcdheEcdsa
} SCHAN_KX;

typedef enum _SCHAN_BULK
{
    SchanBulkAesGcm = 1,
    SchanBulkAesCbc,
    SchanBulkChaCha20
} SCHAN_BULK;

/* Suite is known but not in the default enabled list */
#define SCHAN_SUITE_OFF_BY_DEFAULT 0x01

typedef enum _SCHAN_KEYTYPE
{
    SchanKeyNone = 0,
    SchanKeyRsa,
    SchanKeyEcdsa
} SCHAN_KEYTYPE;

typedef struct _SCHAN_SUITE
{
    USHORT Id;
    UCHAR Exchange;
    UCHAR Bulk;
    UCHAR KeyBytes;
    UCHAR MacHash;
    UCHAR PrfHash;
    ALG_ID CipherAlg;
    PCWSTR Name;
    UCHAR Flags;
} SCHAN_SUITE, *PSCHAN_SUITE;
typedef const SCHAN_SUITE *PCSCHAN_SUITE;

/* Growable byte buffer */
typedef struct _SCHAN_BUF
{
    PBYTE Data;
    SIZE_T Length;
    SIZE_T Capacity;
} SCHAN_BUF, *PSCHAN_BUF;

/* Bounds checked reader */
typedef struct _SCHAN_READER
{
    PCBYTE Ptr;
    SIZE_T Left;
} SCHAN_READER, *PSCHAN_READER;

/* Private key bound to a credential certificate */
typedef struct _SCHAN_PRIVKEY
{
    SCHAN_KEYTYPE Type;
    ULONG Bits;
    BOOLEAN CanDecrypt;
    BOOLEAN CanPss;
    NCRYPT_KEY_HANDLE Handle;
} SCHAN_PRIVKEY, *PSCHAN_PRIVKEY;

/* Public key taken from a peer certificate */
typedef struct _SCHAN_PUBKEY
{
    SCHAN_KEYTYPE Type;
    ULONG Bits;
    USHORT Group;
    PSYMCRYPT_RSAKEY Rsa;
    PSYMCRYPT_ECKEY Ec;
} SCHAN_PUBKEY, *PSCHAN_PUBKEY;

/* Ephemeral ECDHE key */
typedef struct _SCHAN_EPHEMERAL
{
    USHORT Group;
    NCRYPT_KEY_HANDLE Key;
} SCHAN_EPHEMERAL, *PSCHAN_EPHEMERAL;

/* Record protection for one direction */
typedef struct _SCHAN_DIRECTION
{
    BOOLEAN Active;
    BOOLEAN Tls13;
    PCSCHAN_SUITE Suite;
    ULONGLONG Sequence;
    SIZE_T MacSize;
    NCRYPT_KEY_HANDLE Key;
    NCRYPT_KEY_HANDLE Traffic;
} SCHAN_DIRECTION, *PSCHAN_DIRECTION;

#define SCHAN_HANDLE_CRED 1
#define SCHAN_HANDLE_CTX  2

typedef struct _SCHAN_OBJECT
{
    LONG RefCount;
    ULONG Type;
} SCHAN_OBJECT, *PSCHAN_OBJECT;

typedef struct _SCHAN_CRED
{
    SCHAN_OBJECT Header;
    ULONG Use;
    DWORD Protocols;
    DWORD Flags;
    DWORD MinStrength;
    DWORD MaxStrength;
    ULONG AlgCount;
    ALG_ID *Algs;
    PCCERT_CONTEXT Cert;
    ULONG ChainCount;
    PCCERT_CONTEXT *Chain;
    SCHAN_PRIVKEY Key;
    LARGE_INTEGER Expiry;
} SCHAN_CRED, *PSCHAN_CRED;

typedef enum _SCHAN_STATE
{
    SchanStateIdle = 0,
    SchanStateClientWaitServerHello,
    SchanStateClientWaitCertificate,
    SchanStateClientWaitKeyExchange,
    SchanStateClientWaitHelloDone,
    SchanStateClientWaitCcs,
    SchanStateClientWaitFinished,
    SchanStateClientWaitCreds,
    SchanStateServerWaitClientHello,
    SchanStateServerWaitCertificate,
    SchanStateServerWaitKeyExchange,
    SchanStateServerWaitCertVerify,
    SchanStateServerWaitCcs,
    SchanStateServerWaitFinished,
    SchanState13WaitExtensions,
    SchanState13WaitCertificate,
    SchanState13WaitCertVerify,
    SchanState13WaitFinished,
    SchanStateConnected,
    SchanStateClosed,
    SchanStateFailed
} SCHAN_STATE;

/* A TLS 1.2 session kept for session ID resumption */
typedef struct _SCHAN_SESSION
{
    LIST_ENTRY Link;
    LONG RefCount;
    BOOLEAN Server;
    BOOLEAN Ems;
    BYTE Id[32];
    ULONG IdSize;
    USHORT Version;
    USHORT SuiteId;
    USHORT Group;
    ULONG ExchangeBits;
    NCRYPT_KEY_HANDLE Master;
    PCCERT_CONTEXT OwnCert;
    PCCERT_CONTEXT PeerCert;
    PWSTR Target;
    ULONGLONG Expires;
} SCHAN_SESSION, *PSCHAN_SESSION;

typedef struct _SCHAN_CTX
{
    SCHAN_OBJECT Header;
    CRITICAL_SECTION Lock;
    PSCHAN_CRED Cred;
    BOOLEAN Server;
    SCHAN_STATE State;
    ULONG ReqFlags;
    ULONG RetFlags;
    DWORD PeerPolicyError;
    DWORD PeerChainStatus;
    DWORD Protocols;
    DWORD Protocol;
    USHORT Version;
    USHORT HelloVersion;
    PCSCHAN_SUITE Suite;

    BYTE ClientRandom[SCHAN_RANDOM_SIZE];
    BYTE ServerRandom[SCHAN_RANDOM_SIZE];
    BYTE SessionId[32];
    ULONG SessionIdSize;
    NCRYPT_KEY_HANDLE MasterKey;
    BYTE ClientVerify[SCHAN_VERIFY_SIZE];
    BYTE ServerVerify[SCHAN_VERIFY_SIZE];
    BOOLEAN UseEms;
    BOOLEAN SecureRenegotiation;
    BOOLEAN CertRequested;
    BOOLEAN CredsDeferred;
    SCHAN_STATE ResumeState;
    PSCHAN_SESSION Session;
    BOOLEAN Resumed;
    BOOLEAN MasterShared;
    BOOLEAN SentClientCert;
    BOOLEAN PeerSentCert;

    USHORT PeerSigSchemes[SCHAN_MAX_SIG_SCHEMES];
    ULONG PeerSigCount;
    USHORT PeerGroups[SCHAN_MAX_GROUPS];
    ULONG PeerGroupCount;
    BOOLEAN PeerSentGroups;
    USHORT SignScheme;

    SCHAN_EPHEMERAL Ephemeral;
    BYTE PeerPoint[160];
    ULONG PeerPointSize;
    NCRYPT_KEY_HANDLE PeerExchangeKey;
    NCRYPT_KEY_HANDLE PreMasterKey;
    SCHAN_BUF Exchange;
    ULONG ExchangeBits;
    USHORT Group;

    HCERTSTORE PeerStore;
    PCCERT_CONTEXT PeerCert;
    SCHAN_PUBKEY PeerKey;

    PWSTR TargetName;

    SCHAN_BUF Transcript;
    SCHAN_BUF Message;
    SCHAN_BUF Output;

    SCHAN_DIRECTION Read;
    SCHAN_DIRECTION Write;
    SCHAN_DIRECTION PendingRead;
    SCHAN_DIRECTION PendingWrite;

    UCHAR AlertLevel;
    UCHAR AlertNumber;
    BOOLEAN AlertPending;
    BOOLEAN ShutdownPending;
    ULONG Warnings;

    /* TLS 1.3 */
    SCHAN_EPHEMERAL Shares[SCHAN_MAX_SHARES];
    ULONG ShareCount;
    BOOLEAN Retried;
    USHORT HrrGroup;
    BOOLEAN CcsSent;
    BOOLEAN KeyUpdatePending;
    BOOLEAN TicketExpected;
    SCHAN_BUF Cookie;
    PBYTE AlpnList;
    USHORT AlpnListSize;
    UCHAR AlpnSelectedSize;
    BOOLEAN AlpnNegotiated;
    BYTE AlpnSelected[MAX_PROTOCOL_ID_SIZE];
    BOOLEAN StatusExpected;
    BOOLEAN ChainPending;
    SCHAN_BUF OcspResponse;
    SCHAN_BUF PostPlain;
    SIZE_T PostRecordSize;
    NCRYPT_KEY_HANDLE Secret;
    NCRYPT_KEY_HANDLE ClientHsTraffic;
    NCRYPT_KEY_HANDLE ServerHsTraffic;
    NCRYPT_KEY_HANDLE ClientApTraffic;
    NCRYPT_KEY_HANDLE ExporterSecret;
    NCRYPT_KEY_HANDLE ResumptionSecret;
    BYTE CertContext[255];
    ULONG CertContextSize;
} SCHAN_CTX, *PSCHAN_CTX;

/* main.c */
extern SecurityFunctionTableA SchanTableA;
extern SecurityFunctionTableW SchanTableW;

PVOID
SchanAlloc(
    _In_ SIZE_T Size);

VOID
SchanFree(
    _In_opt_ PVOID Ptr);

PVOID
SchanAllocAligned(
    _In_ SIZE_T Size);

VOID
SchanFreeAligned(
    _In_opt_ PVOID Ptr);

BOOLEAN
SchanRandom(
    _Out_writes_bytes_(Size) PVOID Buffer,
    _In_ SIZE_T Size);

/* buffer.c */
BOOLEAN
SchanBufReserve(
    _Inout_ PSCHAN_BUF Buf,
    _In_ SIZE_T Extra);

BOOLEAN
SchanBufAppend(
    _Inout_ PSCHAN_BUF Buf,
    _In_reads_bytes_opt_(Size) const VOID *Data,
    _In_ SIZE_T Size);

BOOLEAN
SchanBufPut8(
    _Inout_ PSCHAN_BUF Buf,
    _In_ ULONG Value);

BOOLEAN
SchanBufPut16(
    _Inout_ PSCHAN_BUF Buf,
    _In_ ULONG Value);

BOOLEAN
SchanBufPut24(
    _Inout_ PSCHAN_BUF Buf,
    _In_ ULONG Value);

VOID
SchanBufPatch16(
    _Inout_ PSCHAN_BUF Buf,
    _In_ SIZE_T Offset,
    _In_ ULONG Value);

VOID
SchanBufPatch24(
    _Inout_ PSCHAN_BUF Buf,
    _In_ SIZE_T Offset,
    _In_ ULONG Value);

VOID
SchanBufConsume(
    _Inout_ PSCHAN_BUF Buf,
    _In_ SIZE_T Size);

VOID
SchanBufFree(
    _Inout_ PSCHAN_BUF Buf);

VOID
SchanReaderInit(
    _Out_ PSCHAN_READER Reader,
    _In_reads_bytes_(Size) PCBYTE Data,
    _In_ SIZE_T Size);

BOOLEAN
SchanRead8(
    _Inout_ PSCHAN_READER Reader,
    _Out_ PULONG Value);

BOOLEAN
SchanRead16(
    _Inout_ PSCHAN_READER Reader,
    _Out_ PULONG Value);

BOOLEAN
SchanRead24(
    _Inout_ PSCHAN_READER Reader,
    _Out_ PULONG Value);

BOOLEAN
SchanReadBytes(
    _Inout_ PSCHAN_READER Reader,
    _In_ SIZE_T Size,
    _Out_ PCBYTE *Data);

BOOLEAN
SchanReadVector(
    _Inout_ PSCHAN_READER Reader,
    _In_ ULONG LengthBytes,
    _Out_ PSCHAN_READER Inner);

/* suites.c */
PCSCHAN_SUITE
SchanFindSuite(
    _In_ ULONG Id);

ULONG
SchanSuiteCount(VOID);

PCSCHAN_SUITE
SchanSuiteAt(
    _In_ ULONG Index);

BOOLEAN
SchanSuiteAllowed(
    _In_ PSCHAN_CRED Cred,
    _In_ PCSCHAN_SUITE Suite);

BOOLEAN
SchanSuiteIsTls13(
    _In_ PCSCHAN_SUITE Suite);

PCSYMCRYPT_HASH
SchanHashAlgorithm(
    _In_ SCHAN_HASH Hash);

ULONG
SchanHashSize(
    _In_ SCHAN_HASH Hash);

SCHAN_HASH
SchanSchemeHash(
    _In_ USHORT Scheme);

SCHAN_KEYTYPE
SchanSchemeKeyType(
    _In_ USHORT Scheme);

BOOLEAN
SchanSchemeIsPss(
    _In_ USHORT Scheme);

ULONG
SchanGroupBits(
    _In_ USHORT Group);

ALG_ID
SchanHashAlgId(
    _In_ SCHAN_HASH Hash);

PCWSTR
SchanHashName(
    _In_ SCHAN_HASH Hash);

/* keys.c */
BOOLEAN
SchanCryptoInit(VOID);

VOID
SchanCryptoTerm(VOID);

BOOLEAN
SchanGroupSupported(
    _In_ USHORT Group);

SECURITY_STATUS
SchanPubKeyFromCert(
    _In_ PCCERT_CONTEXT Cert,
    _Out_ PSCHAN_PUBKEY Key);

VOID
SchanPubKeyFree(
    _Inout_ PSCHAN_PUBKEY Key);

SECURITY_STATUS
SchanPubKeyVerify(
    _In_ PSCHAN_PUBKEY Key,
    _In_ USHORT Scheme,
    _In_reads_bytes_(DataSize) PCBYTE Data,
    _In_ SIZE_T DataSize,
    _In_reads_bytes_(SigSize) PCBYTE Sig,
    _In_ SIZE_T SigSize);

SECURITY_STATUS
SchanPrivKeyOpen(
    _In_ PCCERT_CONTEXT Cert,
    _Out_ PSCHAN_PRIVKEY Key);

VOID
SchanPrivKeyClose(
    _Inout_ PSCHAN_PRIVKEY Key);

BOOLEAN
SchanPrivKeyCanSign(
    _In_ PSCHAN_PRIVKEY Key,
    _In_ USHORT Scheme);

BOOLEAN
SchanPrivKeyCanDecrypt(
    _In_ PSCHAN_PRIVKEY Key);

SECURITY_STATUS
SchanPrivKeySign(
    _In_ PSCHAN_PRIVKEY Key,
    _In_ USHORT Scheme,
    _In_reads_bytes_(DataSize) PCBYTE Data,
    _In_ SIZE_T DataSize,
    _Inout_ PSCHAN_BUF Out);

/* sslprov.c */
BOOLEAN
SchanSslReady(VOID);

NCRYPT_PROV_HANDLE
SchanSslProvider(VOID);

VOID
SchanSslTerm(VOID);

SECURITY_STATUS
SchanSslSuiteInfo(
    _In_ ULONG Version,
    _In_ ULONG SuiteId,
    _In_ ULONG KeyType,
    _Out_ NCRYPT_SSL_CIPHER_SUITE *Info);

VOID
SchanSslFreeKey(
    _Inout_ NCRYPT_KEY_HANDLE *Key);

SECURITY_STATUS
SchanSslOpenPrivateKey(
    _In_ PCCERT_CONTEXT Cert,
    _Out_ NCRYPT_KEY_HANDLE *Key);

SECURITY_STATUS
SchanSslSign(
    _In_ NCRYPT_KEY_HANDLE Key,
    _In_reads_bytes_(InputSize) PBYTE Input,
    _In_ ULONG InputSize,
    _Out_writes_bytes_to_(SigMax, *SigSize) PBYTE Sig,
    _In_ ULONG SigMax,
    _Out_ PULONG SigSize,
    _In_ ULONG Flags);

VOID
SchanHashData(
    _In_ SCHAN_HASH Hash,
    _In_reads_bytes_(Size) PCBYTE Data,
    _In_ SIZE_T Size,
    _Out_writes_bytes_(SCHAN_MAX_HASH) PBYTE Result);

SECURITY_STATUS
SchanEphemeralCreate(
    _Out_ PSCHAN_EPHEMERAL Ephemeral,
    _In_ USHORT Group,
    _In_ USHORT Version,
    _In_ USHORT SuiteId);

ULONG
SchanEphemeralPublic(
    _In_ PSCHAN_EPHEMERAL Ephemeral,
    _Out_writes_bytes_(Size) PBYTE Buffer,
    _In_ ULONG Size);

SECURITY_STATUS
SchanEphemeralImportPeer(
    _In_ PSCHAN_EPHEMERAL Ephemeral,
    _In_reads_bytes_(PeerSize) PCBYTE PeerPoint,
    _In_ ULONG PeerSize,
    _Out_ NCRYPT_KEY_HANDLE *Peer);

VOID
SchanEphemeralFree(
    _Inout_ PSCHAN_EPHEMERAL Ephemeral);

SECURITY_STATUS
SchanClientExchange(
    _Inout_ PSCHAN_CTX Ctx,
    _Inout_ PSCHAN_BUF Msg);

SECURITY_STATUS
SchanServerExchange(
    _Inout_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(Size) PCBYTE Data,
    _In_ SIZE_T Size);

SECURITY_STATUS
SchanGenerateMaster(
    _Inout_ PSCHAN_CTX Ctx);

SECURITY_STATUS
SchanGenerateSessionKeys(
    _Inout_ PSCHAN_CTX Ctx);

SECURITY_STATUS
SchanComputeFinished(
    _In_ PSCHAN_CTX Ctx,
    _In_ BOOLEAN FromClient,
    _Out_writes_bytes_(SCHAN_VERIFY_SIZE) PBYTE Verify);

VOID
SchanKeyScheduleFree(
    _Inout_ PSCHAN_CTX Ctx);

VOID
SchanDirectionClear(
    _Inout_ PSCHAN_DIRECTION Dir);

SIZE_T
SchanRecordOverhead(
    _In_ PSCHAN_DIRECTION Dir,
    _In_ SIZE_T PlainSize);

SIZE_T
SchanRecordHeaderSize(
    _In_ PCSCHAN_SUITE Suite);

SIZE_T
SchanRecordTrailerSize(
    _In_ PCSCHAN_SUITE Suite);

SECURITY_STATUS
SchanSealRecord(
    _Inout_ PSCHAN_DIRECTION Dir,
    _In_ UCHAR Type,
    _In_ USHORT Version,
    _In_reads_bytes_(Size) PCBYTE Data,
    _In_ SIZE_T Size,
    _Inout_ PSCHAN_BUF Out);

SECURITY_STATUS
SchanOpenRecord(
    _Inout_ PSCHAN_DIRECTION Dir,
    _Inout_updates_bytes_(RecordSize) PBYTE Record,
    _In_ SIZE_T RecordSize,
    _Out_ PUCHAR Type,
    _Out_ PBYTE *Plain,
    _Out_ PSIZE_T PlainSize,
    _Out_ PUCHAR Alert);

SECURITY_STATUS
SchanTls13HandshakeSecrets(
    _Inout_ PSCHAN_CTX Ctx,
    _In_ PSCHAN_EPHEMERAL Own,
    _In_ NCRYPT_KEY_HANDLE Peer);

SECURITY_STATUS
SchanTls13AppSecrets(
    _Inout_ PSCHAN_CTX Ctx,
    _Out_ NCRYPT_KEY_HANDLE *ClientTraffic,
    _Out_ NCRYPT_KEY_HANDLE *ServerTraffic);

SECURITY_STATUS
SchanTls13ResumptionSecret(
    _Inout_ PSCHAN_CTX Ctx);

SECURITY_STATUS
SchanTls13Finished(
    _In_ PSCHAN_CTX Ctx,
    _In_ NCRYPT_KEY_HANDLE Traffic,
    _Out_writes_bytes_(SCHAN_MAX_HASH) PBYTE Verify);

SECURITY_STATUS
SchanTrafficKeys(
    _Inout_ PSCHAN_DIRECTION Dir,
    _In_ PCSCHAN_SUITE Suite,
    _Inout_ NCRYPT_KEY_HANDLE *Traffic,
    _In_ BOOLEAN Take);

SECURITY_STATUS
SchanTrafficUpdate(
    _Inout_ PSCHAN_DIRECTION Dir);

/* record.c */
SECURITY_STATUS
SchanQueueRecord(
    _Inout_ PSCHAN_CTX Ctx,
    _In_ UCHAR Type,
    _In_reads_bytes_(Size) PCBYTE Data,
    _In_ SIZE_T Size);

SECURITY_STATUS
SchanQueueAlert(
    _Inout_ PSCHAN_CTX Ctx,
    _In_ UCHAR Level,
    _In_ UCHAR Number);

SECURITY_STATUS
SchanAlertToStatus(
    _In_ UCHAR Level,
    _In_ UCHAR Number);

UCHAR
SchanStatusToAlert(
    _In_ SECURITY_STATUS Status);

SECURITY_STATUS
SchanScanRecord(
    _In_reads_bytes_(Size) PCBYTE Data,
    _In_ SIZE_T Size,
    _Out_ PSIZE_T Needed);

/* handshake.c */
SECURITY_STATUS
SchanHandshakeStart(
    _Inout_ PSCHAN_CTX Ctx);

SECURITY_STATUS
SchanHandshakeInput(
    _Inout_ PSCHAN_CTX Ctx,
    _Inout_updates_bytes_(Size) PBYTE Data,
    _In_ SIZE_T Size,
    _Out_ PSIZE_T Consumed,
    _Out_ PSIZE_T Needed);

VOID
SchanHandshakeCleanup(
    _Inout_ PSCHAN_CTX Ctx);

SECURITY_STATUS
SchanFail(
    _Inout_ PSCHAN_CTX Ctx,
    _In_ UCHAR Alert,
    _In_ SECURITY_STATUS Status);

BOOLEAN
SchanBeginMessage(
    _Out_ PSCHAN_BUF Msg,
    _In_ UCHAR Type);

SECURITY_STATUS
SchanSendMessage(
    _Inout_ PSCHAN_CTX Ctx,
    _Inout_ PSCHAN_BUF Msg);

SECURITY_STATUS
SchanStorePeerCertificates(
    _Inout_ PSCHAN_CTX Ctx,
    _Inout_ PSCHAN_READER List);

/* ext.c */
SECURITY_STATUS
SchanSetAppProtocols(
    _Inout_ PSCHAN_CTX Ctx,
    _In_ PSecBuffer Buffer);

BOOLEAN
SchanPutAlpnOffer(
    _In_ PSCHAN_CTX Ctx,
    _Inout_ PSCHAN_BUF Msg);

SECURITY_STATUS
SchanClientTakeAlpn(
    _Inout_ PSCHAN_CTX Ctx,
    _In_ PSCHAN_READER Ext);

SECURITY_STATUS
SchanServerPickAlpn(
    _Inout_ PSCHAN_CTX Ctx,
    _In_ PSCHAN_READER Ext);

BOOLEAN
SchanPutAlpnChoice(
    _In_ PSCHAN_CTX Ctx,
    _Inout_ PSCHAN_BUF Msg);

VOID
SchanQueryAppProtocol(
    _In_ PSCHAN_CTX Ctx,
    _Out_ PSecPkgContext_ApplicationProtocol Info);

BOOLEAN
SchanWantsStatus(
    _In_ PSCHAN_CTX Ctx);

BOOLEAN
SchanPutStatusRequest(
    _In_ PSCHAN_CTX Ctx,
    _Inout_ PSCHAN_BUF Msg);

SECURITY_STATUS
SchanTakeOcspResponse(
    _Inout_ PSCHAN_CTX Ctx,
    _In_ PSCHAN_READER Reader);

/* cache.c */
BOOLEAN
SchanCacheInit(VOID);

VOID
SchanCacheTerm(VOID);

VOID
SchanCacheRelease(
    _In_opt_ PSCHAN_SESSION Session);

PSCHAN_SESSION
SchanCacheFindServer(
    _In_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(IdSize) PCBYTE Id,
    _In_ ULONG IdSize);

PSCHAN_SESSION
SchanCacheFindClient(
    _In_ PSCHAN_CTX Ctx);

VOID
SchanCacheStore(
    _Inout_ PSCHAN_CTX Ctx);

VOID
SchanCacheResume(
    _Inout_ PSCHAN_CTX Ctx);

SECURITY_STATUS
SchanVerifyServerChain(
    _Inout_ PSCHAN_CTX Ctx);

BOOLEAN
SchanClientCredsDeferred(
    _Inout_ PSCHAN_CTX Ctx);

SECURITY_STATUS
SchanClientResume(
    _Inout_ PSCHAN_CTX Ctx);

SECURITY_STATUS
SchanTls13ClientFlight(
    _Inout_ PSCHAN_CTX Ctx);

USHORT
SchanTls13PickScheme(
    _In_ PSCHAN_CTX Ctx);

SECURITY_STATUS
SchanClientHello(
    _Inout_ PSCHAN_CTX Ctx,
    _In_ BOOLEAN Retry);

BOOLEAN
SchanGroupOffered(
    _In_ USHORT Group);

USHORT
SchanPreferredGroup(
    _In_ ULONG Index);

BOOLEAN
SchanListHas(
    _In_reads_(Count) const USHORT *List,
    _In_ ULONG Count,
    _In_ USHORT Value);

SIZE_T
SchanBeginExtension(
    _Inout_ PSCHAN_BUF Msg,
    _In_ ULONG Type);

VOID
SchanEndExtension(
    _Inout_ PSCHAN_BUF Msg,
    _In_ SIZE_T Offset);

BOOLEAN
SchanVerifySchemeKnown(
    _In_ USHORT Scheme);

USHORT
SchanPickSignScheme(
    _In_ PSCHAN_CTX Ctx);

BOOLEAN
SchanTimingSafeEqual(
    _In_reads_bytes_(Size) PCBYTE A,
    _In_reads_bytes_(Size) PCBYTE B,
    _In_ SIZE_T Size);

/* tls13.c */
SECURITY_STATUS
SchanTls13ClientServerHello(
    _Inout_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(Size) PCBYTE Message,
    _In_ SIZE_T Size);

SECURITY_STATUS
SchanTls13ServerClientHello(
    _Inout_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(Size) PCBYTE Message,
    _In_ SIZE_T Size,
    _In_reads_(SuiteCount) const USHORT *Suites,
    _In_ ULONG SuiteCount,
    _In_opt_ PSCHAN_READER Shares,
    _Out_ PBOOLEAN Handled);

SECURITY_STATUS
SchanTls13MakeShares(
    _Inout_ PSCHAN_CTX Ctx);

BOOLEAN
SchanTls13PutKeyShare(
    _In_ PSCHAN_CTX Ctx,
    _Inout_ PSCHAN_BUF Msg);

BOOLEAN
SchanTls13KeyUpdateDue(
    _In_ PSCHAN_CTX Ctx);

SIZE_T
SchanTls13KeyUpdateSize(VOID);

SECURITY_STATUS
SchanTls13Message(
    _Inout_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(Size) PCBYTE Message,
    _In_ SIZE_T Size);

SECURITY_STATUS
SchanTls13PostHandshake(
    _Inout_ PSCHAN_CTX Ctx,
    _In_reads_bytes_(Size) PCBYTE Message,
    _In_ SIZE_T Size);

SECURITY_STATUS
SchanTls13SealKeyUpdate(
    _Inout_ PSCHAN_CTX Ctx,
    _Inout_ PSCHAN_BUF Out);

VOID
SchanTls13Cleanup(
    _Inout_ PSCHAN_CTX Ctx);

/* cred.c */
SECURITY_STATUS
SchanAcquireCredentials(
    _In_ ULONG CredUse,
    _In_opt_ PVOID AuthData,
    _Out_ PSCHAN_CRED *Cred,
    _Out_opt_ PTimeStamp Expiry);

VOID
SchanCredRelease(
    _In_ PSCHAN_CRED Cred);

DWORD
SchanDefaultProtocols(
    _In_ BOOLEAN Server);

/* handle.c */
BOOLEAN
SchanHandleInit(VOID);

VOID
SchanHandleTerm(VOID);

BOOLEAN
SchanHandleInsert(
    _In_ PSCHAN_OBJECT Object,
    _Out_ PSecHandle Handle);

PSCHAN_OBJECT
SchanHandleReference(
    _In_opt_ PSecHandle Handle,
    _In_ ULONG Type);

PSCHAN_OBJECT
SchanHandleRemove(
    _In_ PSecHandle Handle,
    _In_ ULONG Type);

VOID
SchanObjectRelease(
    _In_ PSCHAN_OBJECT Object);

/* context.c */
VOID
SchanCtxDestroy(
    _In_ PSCHAN_CTX Ctx);

/* attrs.c */
VOID
SchanStreamOverhead(
    _In_ PCSCHAN_SUITE Suite,
    _Out_ PULONG Header,
    _Out_ PULONG Trailer);

SECURITY_STATUS
SchanQueryContext(
    _In_ PSCHAN_CTX Ctx,
    _In_ ULONG Attribute,
    _Out_ PVOID Buffer,
    _In_ BOOLEAN Unicode);

/* SSPI entry points */
SECURITY_STATUS
SEC_ENTRY
SchanAcquireCredentialsHandleW(
    _In_opt_ SEC_WCHAR *Principal,
    _In_opt_ SEC_WCHAR *Package,
    _In_ ULONG CredentialUse,
    _In_opt_ PVOID LogonId,
    _In_opt_ PVOID AuthData,
    _In_opt_ SEC_GET_KEY_FN GetKeyFn,
    _In_opt_ PVOID GetKeyArgument,
    _Out_ PCredHandle Credential,
    _Out_opt_ PTimeStamp Expiry);

SECURITY_STATUS
SEC_ENTRY
SchanAcquireCredentialsHandleA(
    _In_opt_ SEC_CHAR *Principal,
    _In_opt_ SEC_CHAR *Package,
    _In_ ULONG CredentialUse,
    _In_opt_ PVOID LogonId,
    _In_opt_ PVOID AuthData,
    _In_opt_ SEC_GET_KEY_FN GetKeyFn,
    _In_opt_ PVOID GetKeyArgument,
    _Out_ PCredHandle Credential,
    _Out_opt_ PTimeStamp Expiry);

SECURITY_STATUS
SEC_ENTRY
SchanFreeCredentialsHandle(
    _In_ PCredHandle Credential);

SECURITY_STATUS
SEC_ENTRY
SchanQueryCredentialsAttributesW(
    _In_ PCredHandle Credential,
    _In_ ULONG Attribute,
    _Out_ PVOID Buffer);

SECURITY_STATUS
SEC_ENTRY
SchanQueryCredentialsAttributesA(
    _In_ PCredHandle Credential,
    _In_ ULONG Attribute,
    _Out_ PVOID Buffer);

SECURITY_STATUS
SEC_ENTRY
SchanInitializeSecurityContextW(
    _In_opt_ PCredHandle Credential,
    _In_opt_ PCtxtHandle Context,
    _In_opt_ SEC_WCHAR *TargetName,
    _In_ ULONG ContextReq,
    _In_ ULONG Reserved1,
    _In_ ULONG TargetDataRep,
    _In_opt_ PSecBufferDesc Input,
    _In_ ULONG Reserved2,
    _Inout_opt_ PCtxtHandle NewContext,
    _Inout_opt_ PSecBufferDesc Output,
    _Out_ PULONG ContextAttr,
    _Out_opt_ PTimeStamp Expiry);

SECURITY_STATUS
SEC_ENTRY
SchanInitializeSecurityContextA(
    _In_opt_ PCredHandle Credential,
    _In_opt_ PCtxtHandle Context,
    _In_opt_ SEC_CHAR *TargetName,
    _In_ ULONG ContextReq,
    _In_ ULONG Reserved1,
    _In_ ULONG TargetDataRep,
    _In_opt_ PSecBufferDesc Input,
    _In_ ULONG Reserved2,
    _Inout_opt_ PCtxtHandle NewContext,
    _Inout_opt_ PSecBufferDesc Output,
    _Out_ PULONG ContextAttr,
    _Out_opt_ PTimeStamp Expiry);

SECURITY_STATUS
SEC_ENTRY
SchanAcceptSecurityContext(
    _In_opt_ PCredHandle Credential,
    _In_opt_ PCtxtHandle Context,
    _In_opt_ PSecBufferDesc Input,
    _In_ ULONG ContextReq,
    _In_ ULONG TargetDataRep,
    _Inout_opt_ PCtxtHandle NewContext,
    _Inout_opt_ PSecBufferDesc Output,
    _Out_ PULONG ContextAttr,
    _Out_opt_ PTimeStamp Expiry);

SECURITY_STATUS
SEC_ENTRY
SchanDeleteSecurityContext(
    _In_ PCtxtHandle Context);

SECURITY_STATUS
SEC_ENTRY
SchanApplyControlToken(
    _In_ PCtxtHandle Context,
    _In_ PSecBufferDesc Input);

SECURITY_STATUS
SEC_ENTRY
SchanQueryContextAttributesW(
    _In_ PCtxtHandle Context,
    _In_ ULONG Attribute,
    _Out_ PVOID Buffer);

SECURITY_STATUS
SEC_ENTRY
SchanQueryContextAttributesA(
    _In_ PCtxtHandle Context,
    _In_ ULONG Attribute,
    _Out_ PVOID Buffer);

SECURITY_STATUS
SEC_ENTRY
SchanEncryptMessage(
    _In_ PCtxtHandle Context,
    _In_ ULONG Qop,
    _Inout_ PSecBufferDesc Message,
    _In_ ULONG SequenceNumber);

SECURITY_STATUS
SEC_ENTRY
SchanDecryptMessage(
    _In_ PCtxtHandle Context,
    _Inout_ PSecBufferDesc Message,
    _In_ ULONG SequenceNumber,
    _Out_opt_ PULONG Qop);

SECURITY_STATUS
SEC_ENTRY
SchanEnumerateSecurityPackagesW(
    _Out_ PULONG Count,
    _Out_ PSecPkgInfoW *Info);

SECURITY_STATUS
SEC_ENTRY
SchanEnumerateSecurityPackagesA(
    _Out_ PULONG Count,
    _Out_ PSecPkgInfoA *Info);

SECURITY_STATUS
SEC_ENTRY
SchanQuerySecurityPackageInfoW(
    _In_ SEC_WCHAR *PackageName,
    _Out_ PSecPkgInfoW *Info);

SECURITY_STATUS
SEC_ENTRY
SchanQuerySecurityPackageInfoA(
    _In_ SEC_CHAR *PackageName,
    _Out_ PSecPkgInfoA *Info);

SECURITY_STATUS
SEC_ENTRY
SchanFreeContextBuffer(
    _In_opt_ PVOID Buffer);

SECURITY_STATUS
SEC_ENTRY
SchanCompleteAuthToken(
    _In_ PCtxtHandle Context,
    _In_ PSecBufferDesc Token);

SECURITY_STATUS
SEC_ENTRY
SchanImpersonateSecurityContext(
    _In_ PCtxtHandle Context);

SECURITY_STATUS
SEC_ENTRY
SchanRevertSecurityContext(
    _In_ PCtxtHandle Context);
