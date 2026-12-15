/*
 * PROJECT:     Authentication Package DLL
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     NTLM message layouts and flags from MS-NLMP
 */

#pragma once

#define NTLM_NEGOTIATE_UNICODE                  0x00000001
#define NTLM_NEGOTIATE_OEM                      0x00000002
#define NTLM_REQUEST_TARGET                     0x00000004
#define NTLM_NEGOTIATE_SIGN                     0x00000010
#define NTLM_NEGOTIATE_SEAL                     0x00000020
#define NTLM_NEGOTIATE_DATAGRAM                 0x00000040
#define NTLM_NEGOTIATE_LM_KEY                   0x00000080
#define NTLM_NEGOTIATE_NTLM                     0x00000200
#define NTLM_NEGOTIATE_ANONYMOUS                0x00000800
#define NTLM_NEGOTIATE_OEM_DOMAIN_SUPPLIED      0x00001000
#define NTLM_NEGOTIATE_OEM_WORKSTATION_SUPPLIED 0x00002000
#define NTLM_NEGOTIATE_LOCAL_CALL               0x00004000
#define NTLM_NEGOTIATE_ALWAYS_SIGN              0x00008000
#define NTLM_TARGET_TYPE_DOMAIN                 0x00010000
#define NTLM_TARGET_TYPE_SERVER                 0x00020000
#define NTLM_NEGOTIATE_EXTENDED_SESSIONSECURITY 0x00080000
#define NTLM_NEGOTIATE_IDENTIFY                 0x00100000
#define NTLM_REQUEST_NON_NT_SESSION_KEY         0x00400000
#define NTLM_NEGOTIATE_TARGET_INFO              0x00800000
#define NTLM_NEGOTIATE_VERSION                  0x02000000
#define NTLM_NEGOTIATE_128                      0x20000000
#define NTLM_NEGOTIATE_KEY_EXCH                 0x40000000
#define NTLM_NEGOTIATE_56                       0x80000000

/* AV_PAIR ids */
#define NTLM_AV_EOL                 0
#define NTLM_AV_NB_COMPUTER_NAME    1
#define NTLM_AV_NB_DOMAIN_NAME      2
#define NTLM_AV_DNS_COMPUTER_NAME   3
#define NTLM_AV_DNS_DOMAIN_NAME     4
#define NTLM_AV_DNS_TREE_NAME       5
#define NTLM_AV_FLAGS               6
#define NTLM_AV_TIMESTAMP           7
#define NTLM_AV_SINGLE_HOST         8
#define NTLM_AV_TARGET_NAME         9
#define NTLM_AV_CHANNEL_BINDINGS    10

/* MsvAvFlags bits */
#define NTLM_AV_FLAG_CONSTRAINED    0x00000001
#define NTLM_AV_FLAG_MIC_PRESENT    0x00000002
#define NTLM_AV_FLAG_UNTRUSTED_SPN  0x00000004

#define NTLM_NEGOTIATE_MESSAGE      1
#define NTLM_CHALLENGE_MESSAGE      2
#define NTLM_AUTHENTICATE_MESSAGE   3

#define NTLM_SIGNATURE_VERSION      1
#define NTLM_MESSAGE_SIGNATURE_SIZE 16

#include <pshpack1.h>

typedef struct _NTLM_FIELD
{
    USHORT Length;
    USHORT MaximumLength;
    ULONG Offset;
} NTLM_FIELD, *PNTLM_FIELD;

typedef struct _NTLM_VERSION
{
    UCHAR ProductMajorVersion;
    UCHAR ProductMinorVersion;
    USHORT ProductBuild;
    UCHAR Reserved[3];
    UCHAR NtlmRevisionCurrent;
} NTLM_VERSION, *PNTLM_VERSION;

typedef struct _NTLM_NEGOTIATE
{
    UCHAR Signature[8];
    ULONG MessageType;
    ULONG NegotiateFlags;
    NTLM_FIELD DomainName;
    NTLM_FIELD Workstation;
    NTLM_VERSION Version;
} NTLM_NEGOTIATE, *PNTLM_NEGOTIATE;

typedef struct _NTLM_CHALLENGE
{
    UCHAR Signature[8];
    ULONG MessageType;
    NTLM_FIELD TargetName;
    ULONG NegotiateFlags;
    UCHAR ServerChallenge[8];
    UCHAR Reserved[8];
    NTLM_FIELD TargetInfo;
    NTLM_VERSION Version;
} NTLM_CHALLENGE, *PNTLM_CHALLENGE;

typedef struct _NTLM_AUTHENTICATE
{
    UCHAR Signature[8];
    ULONG MessageType;
    NTLM_FIELD LmChallengeResponse;
    NTLM_FIELD NtChallengeResponse;
    NTLM_FIELD DomainName;
    NTLM_FIELD UserName;
    NTLM_FIELD Workstation;
    NTLM_FIELD EncryptedRandomSessionKey;
    ULONG NegotiateFlags;
    NTLM_VERSION Version;
    UCHAR Mic[16];
} NTLM_AUTHENTICATE, *PNTLM_AUTHENTICATE;

/* Start of the NTLMv2 client blob that follows NTProofStr */
typedef struct _NTLM_CLIENT_BLOB
{
    UCHAR RespType;
    UCHAR HiRespType;
    USHORT Reserved1;
    ULONG Reserved2;
    ULONGLONG TimeStamp;
    UCHAR ClientChallenge[8];
    ULONG Reserved3;
} NTLM_CLIENT_BLOB, *PNTLM_CLIENT_BLOB;

typedef struct _NTLM_AV_PAIR
{
    USHORT AvId;
    USHORT AvLen;
} NTLM_AV_PAIR, *PNTLM_AV_PAIR;

typedef struct _NTLM_MESSAGE_SIGNATURE
{
    ULONG Version;
    UCHAR Checksum[8];
    ULONG SeqNum;
} NTLM_MESSAGE_SIGNATURE, *PNTLM_MESSAGE_SIGNATURE;

#include <poppack.h>

C_ASSERT(sizeof(NTLM_CHALLENGE) == 56);
C_ASSERT(sizeof(NTLM_AUTHENTICATE) == 88);
C_ASSERT(sizeof(NTLM_CLIENT_BLOB) == 28);
C_ASSERT(sizeof(NTLM_MESSAGE_SIGNATURE) == 16);
