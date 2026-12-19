/*
 * PROJECT:     ReactOS Kerberos Security Package
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     DER codec and Kerberos message types (RFC 4120)
 */

#ifndef _KRBASN_H_
#define _KRBASN_H_

#define KRB_PVNO                5

/* Message types */
#define KRB_MSG_AS_REQ          10
#define KRB_MSG_AS_REP          11
#define KRB_MSG_TGS_REQ         12
#define KRB_MSG_TGS_REP         13
#define KRB_MSG_AP_REQ          14
#define KRB_MSG_AP_REP          15
#define KRB_MSG_CRED            22
#define KRB_MSG_ERROR           30

/* Universal tags */
#define DER_BOOLEAN             0x01
#define DER_INTEGER             0x02
#define DER_BIT_STRING          0x03
#define DER_OCTET_STRING        0x04
#define DER_OID                 0x06
#define DER_ENUMERATED          0x0A
#define DER_UTF8_STRING         0x0C
#define DER_IA5_STRING          0x16
#define DER_GENERALIZED_TIME    0x18
#define DER_GENERAL_STRING      0x1B
#define DER_SEQUENCE            0x30
#define DER_APPLICATION(n)      ((UCHAR)(0x60 | (n)))
#define DER_CONTEXT(n)          ((UCHAR)(0xA0 | (n)))

/* PA-DATA types */
#define KRB_PA_TGS_REQ          1
#define KRB_PA_ENC_TIMESTAMP    2
#define KRB_PA_PW_SALT          3
#define KRB_PA_ETYPE_INFO       11
#define KRB_PA_ETYPE_INFO2      19
#define KRB_PA_PAC_REQUEST      128
#define KRB_PA_FOR_USER         129
#define KRB_PA_S4U_X509_USER    130
#define KRB_PA_PAC_OPTIONS      167

/* Authorization data types */
#define KRB_AD_IF_RELEVANT      1
#define KRB_AD_WIN2K_PAC        128

/* Error codes */
#define KRB_ERR_C_PRINCIPAL_UNKNOWN     6
#define KRB_ERR_S_PRINCIPAL_UNKNOWN     7
#define KRB_ERR_ETYPE_NOSUPP            14
#define KRB_ERR_PREAUTH_FAILED          24
#define KRB_ERR_PREAUTH_REQUIRED        25
#define KRB_AP_ERR_SKEW                 37
#define KRB_ERR_RESPONSE_TOO_BIG        52
#define KRB_ERR_WRONG_REALM             68

#define KRB_MAX_NAME_PARTS      8
#define KRB_MAX_PA              16
#define KRB_MAX_ETYPES          8

/* DER reader, a window over encoded bytes */
typedef struct _KRB_DER
{
    const UCHAR *Ptr;
    ULONG Left;
} KRB_DER, *PKRB_DER;

/* DER writer with deferred lengths */
typedef struct _KRB_DERW
{
    PUCHAR Buffer;
    ULONG Length;
    ULONG Capacity;
    ULONG Depth;
    ULONG Open[16];
    BOOLEAN Failed;
} KRB_DERW, *PKRB_DERW;

typedef struct _KRB_NAME
{
    LONG Type;
    ULONG Count;
    BOOLEAN Owned;
    KRB_DATA Part[KRB_MAX_NAME_PARTS];
} KRB_NAME, *PKRB_NAME;

typedef struct _KRB_ENC_DATA
{
    LONG EType;
    ULONG Kvno;
    BOOLEAN HasKvno;
    KRB_DATA Cipher;
} KRB_ENC_DATA, *PKRB_ENC_DATA;

typedef struct _KRB_TICKET
{
    KRB_DATA Realm;
    KRB_NAME Name;
    KRB_ENC_DATA EncPart;
    KRB_DATA Raw;
} KRB_TICKET, *PKRB_TICKET;

typedef struct _KRB_PA_DATA
{
    LONG Type;
    KRB_DATA Value;
} KRB_PA_DATA, *PKRB_PA_DATA;

typedef struct _KRB_PA_LIST
{
    ULONG Count;
    KRB_PA_DATA Entry[KRB_MAX_PA];
} KRB_PA_LIST, *PKRB_PA_LIST;

typedef struct _KRB_KDC_REP
{
    LONG MsgType;
    KRB_PA_LIST PaData;
    KRB_DATA CRealm;
    KRB_NAME CName;
    KRB_TICKET Ticket;
    KRB_ENC_DATA EncPart;
} KRB_KDC_REP, *PKRB_KDC_REP;

typedef struct _KRB_ENC_KDC_REP
{
    KRB_KEY Key;
    ULONG Nonce;
    BOOLEAN HasKeyExpiration;
    LARGE_INTEGER KeyExpiration;
    ULONG Flags;
    LARGE_INTEGER AuthTime;
    LARGE_INTEGER StartTime;
    LARGE_INTEGER EndTime;
    LARGE_INTEGER RenewTill;
    KRB_DATA SRealm;
    KRB_NAME SName;
    KRB_PA_LIST PaData;
} KRB_ENC_KDC_REP, *PKRB_ENC_KDC_REP;

typedef struct _KRB_ERROR
{
    LONG Code;
    LARGE_INTEGER STime;
    ULONG SUsec;
    KRB_DATA Realm;
    KRB_NAME SName;
    KRB_DATA CRealm;
    KRB_NAME CName;
    KRB_DATA EText;
    KRB_DATA EData;
} KRB_ERROR, *PKRB_ERROR;

typedef struct _KRB_ETYPE_INFO
{
    ULONG Count;
    struct
    {
        LONG EType;
        BOOLEAN HasSalt;
        KRB_DATA Salt;
        KRB_DATA Params;
    } Entry[KRB_MAX_ETYPES];
} KRB_ETYPE_INFO, *PKRB_ETYPE_INFO;

typedef struct _KRB_REQ_BODY
{
    ULONG Options;
    const KRB_NAME *CName;
    const KRB_DATA *Realm;
    const KRB_NAME *SName;
    LARGE_INTEGER Till;
    BOOLEAN HasRTime;
    LARGE_INTEGER RTime;
    ULONG Nonce;
    ULONG ETypeCount;
    LONG ETypes[KRB_MAX_ETYPES];
    const KRB_DATA *AdditionalTicket;
} KRB_REQ_BODY, *PKRB_REQ_BODY;

typedef struct _KRB_AUTHENTICATOR
{
    KRB_DATA CRealm;
    KRB_NAME CName;
    BOOLEAN HasChecksum;
    LONG ChecksumType;
    KRB_DATA Checksum;
    ULONG CUsec;
    LARGE_INTEGER CTime;
    BOOLEAN HasSubkey;
    KRB_KEY Subkey;
    BOOLEAN HasSeq;
    ULONG Seq;
    KRB_DATA AuthData;
} KRB_AUTHENTICATOR, *PKRB_AUTHENTICATOR;

typedef struct _KRB_AP_REQ
{
    ULONG Options;
    KRB_TICKET Ticket;
    KRB_ENC_DATA Authenticator;
} KRB_AP_REQ, *PKRB_AP_REQ;

typedef struct _KRB_AP_REP_PART
{
    LARGE_INTEGER CTime;
    ULONG CUsec;
    BOOLEAN HasSubkey;
    KRB_KEY Subkey;
    BOOLEAN HasSeq;
    ULONG Seq;
} KRB_AP_REP_PART, *PKRB_AP_REP_PART;

typedef struct _KRB_ENC_TICKET
{
    ULONG Flags;
    KRB_KEY Key;
    KRB_DATA CRealm;
    KRB_NAME CName;
    LARGE_INTEGER AuthTime;
    LARGE_INTEGER StartTime;
    LARGE_INTEGER EndTime;
    LARGE_INTEGER RenewTill;
    KRB_DATA AuthData;
} KRB_ENC_TICKET, *PKRB_ENC_TICKET;

typedef struct _KRB_CRED_INFO
{
    const KRB_KEY *Key;
    const KRB_DATA *PRealm;
    const KRB_NAME *PName;
    ULONG Flags;
    LARGE_INTEGER AuthTime;
    LARGE_INTEGER StartTime;
    LARGE_INTEGER EndTime;
    LARGE_INTEGER RenewTill;
    const KRB_DATA *SRealm;
    const KRB_NAME *SName;
} KRB_CRED_INFO, *PKRB_CRED_INFO;

/* asn1.c */
VOID
KrbDerInit(
    _Out_ PKRB_DER Reader,
    _In_ const KRB_DATA *Data);

BOOLEAN
KrbDerRead(
    _Inout_ PKRB_DER Reader,
    _In_ UCHAR Tag,
    _Out_ PKRB_DER Content,
    _Out_opt_ PKRB_DATA Whole);

BOOLEAN
KrbDerPeek(
    _In_ const KRB_DER *Reader,
    _In_ UCHAR Tag);

BOOLEAN
KrbDerSkip(
    _Inout_ PKRB_DER Reader);

BOOLEAN
KrbDerField(
    _Inout_ PKRB_DER Reader,
    _In_ ULONG Number,
    _Out_ PKRB_DER Content);

BOOLEAN
KrbDerInt(
    _Inout_ PKRB_DER Reader,
    _Out_ PLONGLONG Value);

BOOLEAN
KrbDerOctets(
    _Inout_ PKRB_DER Reader,
    _Out_ PKRB_DATA Value);

BOOLEAN
KrbDerString(
    _Inout_ PKRB_DER Reader,
    _Out_ PKRB_DATA Value);

BOOLEAN
KrbDerTime(
    _Inout_ PKRB_DER Reader,
    _Out_ PLARGE_INTEGER Time);

BOOLEAN
KrbDerBits(
    _Inout_ PKRB_DER Reader,
    _Out_ PULONG Flags);

BOOLEAN
KrbDerBool(
    _Inout_ PKRB_DER Reader,
    _Out_ PBOOLEAN Value);

BOOLEAN
KrbDerFieldInt(
    _Inout_ PKRB_DER Reader,
    _In_ ULONG Number,
    _Out_ PLONGLONG Value);

BOOLEAN
KrbDerFieldOctets(
    _Inout_ PKRB_DER Reader,
    _In_ ULONG Number,
    _Out_ PKRB_DATA Value);

BOOLEAN
KrbDerFieldString(
    _Inout_ PKRB_DER Reader,
    _In_ ULONG Number,
    _Out_ PKRB_DATA Value);

BOOLEAN
KrbDerFieldTime(
    _Inout_ PKRB_DER Reader,
    _In_ ULONG Number,
    _Out_ PLARGE_INTEGER Time);

BOOLEAN
KrbDerFieldBits(
    _Inout_ PKRB_DER Reader,
    _In_ ULONG Number,
    _Out_ PULONG Flags);

VOID
KrbDerwInit(
    _Out_ PKRB_DERW Writer);

VOID
KrbDerwOpen(
    _Inout_ PKRB_DERW Writer,
    _In_ UCHAR Tag);

VOID
KrbDerwClose(
    _Inout_ PKRB_DERW Writer);

VOID
KrbDerwRaw(
    _Inout_ PKRB_DERW Writer,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length);

VOID
KrbDerwTlv(
    _Inout_ PKRB_DERW Writer,
    _In_ UCHAR Tag,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length);

VOID
KrbDerwInt(
    _Inout_ PKRB_DERW Writer,
    _In_ LONGLONG Value);

VOID
KrbDerwString(
    _Inout_ PKRB_DERW Writer,
    _In_ const KRB_DATA *Value);

VOID
KrbDerwTime(
    _Inout_ PKRB_DERW Writer,
    _In_ const LARGE_INTEGER *Time);

VOID
KrbDerwBits(
    _Inout_ PKRB_DERW Writer,
    _In_ ULONG Flags);

VOID
KrbDerwFieldInt(
    _Inout_ PKRB_DERW Writer,
    _In_ ULONG Number,
    _In_ LONGLONG Value);

VOID
KrbDerwFieldOctets(
    _Inout_ PKRB_DERW Writer,
    _In_ ULONG Number,
    _In_reads_bytes_(Length) const VOID *Data,
    _In_ ULONG Length);

VOID
KrbDerwFieldString(
    _Inout_ PKRB_DERW Writer,
    _In_ ULONG Number,
    _In_ const KRB_DATA *Value);

VOID
KrbDerwFieldTime(
    _Inout_ PKRB_DERW Writer,
    _In_ ULONG Number,
    _In_ const LARGE_INTEGER *Time);

NTSTATUS
KrbDerwFinish(
    _Inout_ PKRB_DERW Writer,
    _Out_ PKRB_DATA Out);

VOID
KrbDerwFree(
    _Inout_ PKRB_DERW Writer);

/* messages.c */
NTSTATUS
KrbEncodeReqBody(
    _In_ const KRB_REQ_BODY *Body,
    _Out_ PKRB_DATA Out);

NTSTATUS
KrbEncodeKdcReq(
    _In_ LONG MsgType,
    _In_reads_(PaCount) const KRB_PA_DATA *PaData,
    _In_ ULONG PaCount,
    _In_ const KRB_DATA *Body,
    _Out_ PKRB_DATA Out);

NTSTATUS
KrbDecodeKdcRep(
    _In_ const KRB_DATA *Data,
    _Out_ PKRB_KDC_REP Rep);

NTSTATUS
KrbDecodeEncKdcRep(
    _In_ const KRB_DATA *Data,
    _Out_ PKRB_ENC_KDC_REP Part);

NTSTATUS
KrbDecodeError(
    _In_ const KRB_DATA *Data,
    _Out_ PKRB_ERROR Error);

NTSTATUS
KrbDecodePaList(
    _In_ const KRB_DATA *Data,
    _Out_ PKRB_PA_LIST List);

NTSTATUS
KrbDecodeETypeInfo2(
    _In_ const KRB_DATA *Data,
    _Out_ PKRB_ETYPE_INFO Info);

const KRB_PA_DATA *
KrbFindPa(
    _In_ const KRB_PA_LIST *List,
    _In_ LONG Type);

NTSTATUS
KrbEncodeEncData(
    _In_ const KRB_ENC_DATA *EncData,
    _Out_ PKRB_DATA Out);

NTSTATUS
KrbDecodeEncData(
    _In_ const KRB_DATA *Data,
    _Out_ PKRB_ENC_DATA EncData);

NTSTATUS
KrbEncodePaEncTs(
    _In_ const LARGE_INTEGER *Time,
    _In_ ULONG Usec,
    _Out_ PKRB_DATA Out);

NTSTATUS
KrbEncodePacRequest(
    _In_ BOOLEAN IncludePac,
    _Out_ PKRB_DATA Out);

NTSTATUS
KrbEncodePacOptions(
    _In_ ULONG Flags,
    _Out_ PKRB_DATA Out);

NTSTATUS
KrbEncodeAuthenticator(
    _In_ const KRB_AUTHENTICATOR *Auth,
    _Out_ PKRB_DATA Out);

NTSTATUS
KrbDecodeAuthenticator(
    _In_ const KRB_DATA *Data,
    _Out_ PKRB_AUTHENTICATOR Auth);

NTSTATUS
KrbEncodeApReq(
    _In_ ULONG Options,
    _In_ const KRB_DATA *Ticket,
    _In_ const KRB_ENC_DATA *Authenticator,
    _Out_ PKRB_DATA Out);

NTSTATUS
KrbDecodeApReq(
    _In_ const KRB_DATA *Data,
    _Out_ PKRB_AP_REQ ApReq);

NTSTATUS
KrbDecodeTicket(
    _In_ const KRB_DATA *Data,
    _Out_ PKRB_TICKET Ticket);

NTSTATUS
KrbDecodeEncTicket(
    _In_ const KRB_DATA *Data,
    _Out_ PKRB_ENC_TICKET Part);

NTSTATUS
KrbEncodeApRepPart(
    _In_ const KRB_AP_REP_PART *Part,
    _Out_ PKRB_DATA Out);

NTSTATUS
KrbDecodeApRepPart(
    _In_ const KRB_DATA *Data,
    _Out_ PKRB_AP_REP_PART Part);

NTSTATUS
KrbEncodeApRep(
    _In_ const KRB_ENC_DATA *EncPart,
    _Out_ PKRB_DATA Out);

NTSTATUS
KrbDecodeApRep(
    _In_ const KRB_DATA *Data,
    _Out_ PKRB_ENC_DATA EncPart);

NTSTATUS
KrbEncodeError(
    _In_ LONG Code,
    _In_ const KRB_DATA *Realm,
    _In_ const KRB_NAME *SName,
    _Out_ PKRB_DATA Out);

NTSTATUS
KrbEncodePaForUser(
    _In_ const KRB_NAME *UserName,
    _In_ const KRB_DATA *UserRealm,
    _In_reads_bytes_(ChecksumLength) const UCHAR *Checksum,
    _In_ ULONG ChecksumLength,
    _Out_ PKRB_DATA Out);

NTSTATUS
KrbEncodeEncCredPart(
    _In_ const KRB_CRED_INFO *Info,
    _Out_ PKRB_DATA Out);

NTSTATUS
KrbEncodeKrbCred(
    _In_ const KRB_DATA *Ticket,
    _In_ const KRB_ENC_DATA *EncPart,
    _Out_ PKRB_DATA Out);

NTSTATUS
KrbDecodeKrbCred(
    _In_ const KRB_DATA *Data,
    _Out_ PKRB_TICKET Ticket,
    _Out_ PKRB_ENC_DATA EncPart);

NTSTATUS
KrbDecodeEncCredPart(
    _In_ const KRB_DATA *Data,
    _Out_ PKRB_ENC_KDC_REP Info,
    _Out_ PKRB_DATA PRealm,
    _Out_ PKRB_NAME PName);

NTSTATUS
KrbWrapGss(
    _In_ USHORT TokenId,
    _In_ const KRB_DATA *Inner,
    _Out_ PKRB_DATA Out);

NTSTATUS
KrbUnwrapGss(
    _In_ const KRB_DATA *Token,
    _Out_ PUSHORT TokenId,
    _Out_ PKRB_DATA Inner);

ULONG
KrbGssHeaderLength(
    _In_ ULONG InnerLength);

#endif /* _KRBASN_H_ */
