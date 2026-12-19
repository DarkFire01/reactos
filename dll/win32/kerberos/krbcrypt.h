/*
 * PROJECT:     ReactOS Kerberos Security Package
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Kerberos cryptosystems (RFC 3961, 3962, 4757 and 8009)
 */

#ifndef _KRBCRYPT_H_
#define _KRBCRYPT_H_

#ifndef NT_SUCCESS
#define NT_SUCCESS(Status) (((NTSTATUS)(Status)) >= 0)
#endif

#define KRB_MAX_KEY_SIZE        32
#define KRB_MAX_CHECKSUM_SIZE   24

/* Encryption types */
#define KRB_ETYPE_NULL                  0
#define KRB_ETYPE_AES128_SHA1           17
#define KRB_ETYPE_AES256_SHA1           18
#define KRB_ETYPE_AES128_SHA256         19
#define KRB_ETYPE_AES256_SHA384         20
#define KRB_ETYPE_RC4_HMAC              23

/* Checksum types */
#define KRB_CKSUM_HMAC_SHA1_AES128      15
#define KRB_CKSUM_HMAC_SHA1_AES256      16
#define KRB_CKSUM_HMAC_SHA256_AES128    19
#define KRB_CKSUM_HMAC_SHA384_AES256    20
#define KRB_CKSUM_HMAC_MD5              (-138)
#define KRB_CKSUM_GSSAPI                0x8003

/* Key usage numbers, RFC 4120 section 7.5.1 and RFC 4121 */
#define KRB_USAGE_AS_REQ_PA_ENC_TS      1
#define KRB_USAGE_TICKET                2
#define KRB_USAGE_AS_REP                3
#define KRB_USAGE_TGS_REQ_AD_SESSION    4
#define KRB_USAGE_TGS_REQ_AD_SUBKEY     5
#define KRB_USAGE_TGS_REQ_CKSUM         6
#define KRB_USAGE_TGS_REQ_AUTH          7
#define KRB_USAGE_TGS_REP_SESSION       8
#define KRB_USAGE_TGS_REP_SUBKEY        9
#define KRB_USAGE_AP_REQ_CKSUM          10
#define KRB_USAGE_AP_REQ_AUTH           11
#define KRB_USAGE_AP_REP                12
#define KRB_USAGE_KRB_CRED              14
#define KRB_USAGE_PAC_SIGNATURE         17
#define KRB_USAGE_ACCEPTOR_SEAL         22
#define KRB_USAGE_ACCEPTOR_SIGN         23
#define KRB_USAGE_INITIATOR_SEAL        24
#define KRB_USAGE_INITIATOR_SIGN        25

/* A protocol key */
typedef struct _KRB_KEY
{
    LONG EType;
    ULONG Length;
    UCHAR Value[KRB_MAX_KEY_SIZE];
} KRB_KEY, *PKRB_KEY;

/* A counted byte range, usually a view into a larger buffer */
typedef struct _KRB_DATA
{
    ULONG Length;
    PUCHAR Data;
} KRB_DATA, *PKRB_DATA;

NTSTATUS
KrbCryptoInitialize(VOID);

VOID
KrbCryptoShutdown(VOID);

BOOLEAN
KrbIsKnownEType(
    _In_ LONG EType);

ULONG
KrbKeyLength(
    _In_ LONG EType);

LONG
KrbChecksumForEType(
    _In_ LONG EType);

ULONG
KrbChecksumLength(
    _In_ LONG ChecksumType);

ULONG
KrbEncryptedLength(
    _In_ LONG EType,
    _In_ ULONG PlainLength);

ULONG
KrbDefaultIterations(
    _In_ LONG EType);

NTSTATUS
KrbStringToKey(
    _In_ LONG EType,
    _In_ const UNICODE_STRING *Password,
    _In_opt_ const KRB_DATA *Salt,
    _In_opt_ const KRB_DATA *Params,
    _Out_ PKRB_KEY Key);

NTSTATUS
KrbRandomKey(
    _In_ LONG EType,
    _Out_ PKRB_KEY Key);

NTSTATUS
KrbRandomBytes(
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length);

NTSTATUS
KrbEncrypt(
    _In_ const KRB_KEY *Key,
    _In_ ULONG Usage,
    _In_reads_bytes_(Length) const VOID *Plain,
    _In_ ULONG Length,
    _Out_ PKRB_DATA Cipher);

NTSTATUS
KrbDecrypt(
    _In_ const KRB_KEY *Key,
    _In_ ULONG Usage,
    _In_reads_bytes_(Length) const VOID *Cipher,
    _In_ ULONG Length,
    _Out_ PKRB_DATA Plain);

NTSTATUS
KrbChecksum(
    _In_ const KRB_KEY *Key,
    _In_ LONG ChecksumType,
    _In_ ULONG Usage,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length,
    _Out_writes_bytes_(KRB_MAX_CHECKSUM_SIZE) PUCHAR Checksum,
    _Out_ PULONG ChecksumLength);

NTSTATUS
KrbVerifyChecksum(
    _In_ const KRB_KEY *Key,
    _In_ LONG ChecksumType,
    _In_ ULONG Usage,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length,
    _In_reads_bytes_(ChecksumLength) const UCHAR *Checksum,
    _In_ ULONG ChecksumLength);

/* Building blocks used by the GSS layer and the tests */
NTSTATUS
KrbDeriveKey(
    _In_ const KRB_KEY *Key,
    _In_ ULONG Usage,
    _In_ UCHAR Kind,
    _Out_writes_bytes_(OutLength) PUCHAR Out,
    _In_ ULONG OutLength);

NTSTATUS
KrbAesCts(
    _In_reads_bytes_(KeyLength) const UCHAR *KeyValue,
    _In_ ULONG KeyLength,
    _In_ BOOLEAN Encrypt,
    _Inout_updates_bytes_(Length) PUCHAR Data,
    _In_ ULONG Length);

NTSTATUS
KrbHmacMd5(
    _In_reads_bytes_(KeyLength) const UCHAR *KeyValue,
    _In_ ULONG KeyLength,
    _In_reads_bytes_(Length1) const VOID *Data1,
    _In_ ULONG Length1,
    _In_reads_bytes_opt_(Length2) const VOID *Data2,
    _In_ ULONG Length2,
    _Out_writes_bytes_(16) PUCHAR Out);

NTSTATUS
KrbMd5(
    _In_reads_bytes_(Length1) const VOID *Data1,
    _In_ ULONG Length1,
    _In_reads_bytes_opt_(Length2) const VOID *Data2,
    _In_ ULONG Length2,
    _Out_writes_bytes_(16) PUCHAR Out);

NTSTATUS
KrbRc4(
    _In_reads_bytes_(KeyLength) const UCHAR *KeyValue,
    _In_ ULONG KeyLength,
    _Inout_updates_bytes_(Length) PUCHAR Data,
    _In_ ULONG Length);

VOID
KrbNFold(
    _In_reads_bytes_(InLength) const UCHAR *In,
    _In_ ULONG InLength,
    _Out_writes_bytes_(OutLength) PUCHAR Out,
    _In_ ULONG OutLength);

BOOLEAN
KrbConstantTimeEqual(
    _In_reads_bytes_(Length) const UCHAR *A,
    _In_reads_bytes_(Length) const UCHAR *B,
    _In_ ULONG Length);

VOID
KrbFreeData(
    _Inout_ PKRB_DATA Data);

#endif /* _KRBCRYPT_H_ */
