/*
 * PROJECT:     ReactOS Remote Desktop
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     rdpserverbase.dll private header: PDU codec and stack state
 */

#pragma once

#include <winsock2.h>
#include <windows.h>
#include <objbase.h>
#include <wincrypt.h>
#include <stdlib.h>
#include <rdp/rdpwd.h>
#include <rdpprotocol.h>

#ifndef RDPWD_NO_DEBUG
#include <wine/debug.h>
#endif

/* RdpSelectProtocol result when negotiation failed */
#define RDP_PROTOCOL_NONE           0xFFFFFFFF

#ifndef PIPE_REJECT_REMOTE_CLIENTS
#define PIPE_REJECT_REMOTE_CLIENTS  0x00000008
#endif

/* MS-RDPBCGR constants used by the stack */
#define RDP_TPKT_VERSION            3
#define RDP_X224_CONNECTION_REQUEST 0xE0
#define RDP_X224_CONNECTION_CONFIRM 0xD0
#define RDP_X224_DATA               0xF0
#define RDP_X224_DISCONNECT_REQUEST 0x80

#define RDP_NEG_TYPE_REQ            0x01
#define RDP_NEG_TYPE_RSP            0x02
#define RDP_NEG_TYPE_FAILURE        0x03
#define RDP_NEG_TYPE_CORRELATION    0x06
#define RDP_NEG_REQ_CORRELATION     0x08

#define RDP_NEG_FAIL_SSL_REQUIRED           1
#define RDP_NEG_FAIL_SSL_NOT_ALLOWED        2
#define RDP_NEG_FAIL_SSL_CERT_NOT_ON_SERVER 3
#define RDP_NEG_FAIL_INCONSISTENT_FLAGS     4
#define RDP_NEG_FAIL_HYBRID_REQUIRED        5

/* RDP_NEG_RSP flags the 26100 server always sets, plus the domain flag */
#define RDP_NEG_RSP_FLAGS_DEFAULT   0x0F
#define RDP_NEG_RSP_FLAG_REDIRECTED 0x10

/* MCS domain PDU choices (first byte >> 2) */
#define RDP_MCS_ERECT_DOMAIN        1
#define RDP_MCS_DISCONNECT_PROVIDER 8
#define RDP_MCS_ATTACH_USER_REQ     10
#define RDP_MCS_ATTACH_USER_CNF     11
#define RDP_MCS_CHANNEL_JOIN_REQ    14
#define RDP_MCS_CHANNEL_JOIN_CNF    15
#define RDP_MCS_SEND_DATA_REQ       25
#define RDP_MCS_SEND_DATA_IND       26

#define RDP_MCS_USERCHANNEL_BASE    1001
#define RDP_MCS_SERVER_USER         1002
#define RDP_MCS_IO_CHANNEL          1003
#define RDP_MCS_SERVER_MAX_PDU      65528

/* GCC user data block types */
#define RDP_CS_CORE                 0xC001
#define RDP_CS_SECURITY             0xC002
#define RDP_CS_NET                  0xC003
#define RDP_CS_CLUSTER              0xC004
#define RDP_CS_MONITOR              0xC005
#define RDP_CS_MCS_MSGCHANNEL       0xC006
#define RDP_CS_MONITOR_EX           0xC008
#define RDP_CS_MULTITRANSPORT       0xC00A
#define RDP_SC_CORE                 0x0C01
#define RDP_SC_SECURITY             0x0C02
#define RDP_SC_NET                  0x0C03
#define RDP_SC_MCS_MSGCHANNEL       0x0C04

#define RDP_SERVER_VERSION          0x00080011

/* Early capability flags */
#define RDP_CS_EARLY_WANT_32BPP     0x0002
#define RDP_CS_EARLY_MONITOR_LAYOUT 0x0040
#define RDP_CS_EARLY_GRAPHICS       0x0100
#define RDP_CS_EARLY_DYNAMIC_DST    0x0200
#define RDP_CS_EARLY_SKIP_CHANNELJOIN 0x0800
#define RDP_SC_EARLY_DYNAMIC_DST    0x0002
#define RDP_SC_EARLY_EDGE_ACTIONS_V2 0x0004
#define RDP_SC_EARLY_SKIP_CHANNELJOIN 0x0008

/* Basic security header flags */
#define RDP_SEC_EXCHANGE_PKT        0x0001
#define RDP_SEC_INFO_PKT            0x0040
#define RDP_SEC_LICENSE_PKT         0x0080
#define RDP_SEC_ENCRYPT             0x0008
#define RDP_SEC_LICENSE_ENCRYPT     0x0200
#define RDP_SEC_SECURE_CHECKSUM     0x0800
#define RDP_SEC_AUTODETECT_REQ      0x1000
#define RDP_SEC_AUTODETECT_RSP      0x2000

/* Fast path input header bits of standard security */
#define RDP_FASTPATH_INPUT_SECURE_CHECKSUM 0x40
#define RDP_FASTPATH_INPUT_ENCRYPTED 0x80

/* Encryption levels and methods of SC_SECURITY */
#define RDP_ENCRYPTION_LEVEL_NONE   0
#define RDP_ENCRYPTION_LEVEL_LOW    1
#define RDP_ENCRYPTION_LEVEL_CLIENT_COMPATIBLE 2
#define RDP_ENCRYPTION_LEVEL_HIGH   3
#define RDP_ENCRYPTION_LEVEL_FIPS   4

#define RDP_ENCRYPTION_40BIT        0x00000001
#define RDP_ENCRYPTION_128BIT       0x00000002
#define RDP_ENCRYPTION_56BIT        0x00000008
#define RDP_ENCRYPTION_FIPS         0x00000010

#define RDP_RANDOM_SIZE             32

/* Client info flags */
#define RDP_INFO_MOUSE              0x00000001
#define RDP_INFO_DISABLECTRLALTDEL  0x00000002
#define RDP_INFO_AUTOLOGON          0x00000008
#define RDP_INFO_UNICODE            0x00000010
#define RDP_INFO_MAXIMIZESHELL      0x00000020
#define RDP_INFO_LOGONNOTIFY        0x00000040
#define RDP_INFO_COMPRESSION        0x00000080
#define RDP_INFO_ENABLEWINDOWSKEY   0x00000100
#define RDP_INFO_REMOTECONSOLEAUDIO 0x00002000
#define RDP_INFO_FORCE_ENCRYPTED_CS 0x00004000
#define RDP_INFO_PASSWORD_IS_SC_PIN 0x00040000
#define RDP_INFO_NOAUDIOPLAYBACK    0x00080000
#define RDP_INFO_USING_SAVED_CREDS  0x00100000

/* Share PDUs */
#define RDP_PDUTYPE_DEMANDACTIVE    0x1
#define RDP_PDUTYPE_CONFIRMACTIVE   0x3
#define RDP_PDUTYPE_DEACTIVATEALL   0x6
#define RDP_PDUTYPE_DATA            0x7
#define RDP_PROTOCOL_VERSION_FLAG   0x10

#define RDP_PDUTYPE2_CONTROL        0x14
#define RDP_PDUTYPE2_INPUT          0x1C
#define RDP_PDUTYPE2_SYNCHRONIZE    0x1F
#define RDP_PDUTYPE2_REFRESH_RECT   0x21
#define RDP_PDUTYPE2_SUPPRESS_OUTPUT 0x23
#define RDP_PDUTYPE2_SHUTDOWN_REQUEST 0x24
#define RDP_PDUTYPE2_SHUTDOWN_DENIED 0x25
#define RDP_PDUTYPE2_SAVE_SESSION_INFO 0x26
#define RDP_PDUTYPE2_FONTLIST       0x27
#define RDP_PDUTYPE2_FONTMAP        0x28
#define RDP_PDUTYPE2_SET_KEYBOARD_INDICATORS 0x29
#define RDP_PDUTYPE2_SET_ERROR_INFO 0x2F
#define RDP_PDUTYPE2_MONITOR_LAYOUT 0x37
#define RDP_PDUTYPE2_FRAME_ACKNOWLEDGE 0x38

#define RDP_CTRLACTION_REQUEST_CONTROL 1
#define RDP_CTRLACTION_GRANTED_CONTROL 2
#define RDP_CTRLACTION_DETACH       3
#define RDP_CTRLACTION_COOPERATE    4

#define RDP_STREAM_LOW              1
#define RDP_STREAM_MED              2

/* Static virtual channels */
#define RDP_CHANNEL_FLAG_FIRST      0x00000001
#define RDP_CHANNEL_FLAG_LAST       0x00000002
#define RDP_CHANNEL_FLAG_SHOW_PROTOCOL 0x00000010
#define RDP_CHANNEL_CHUNK_LENGTH    1600
#define RDP_MAX_STATIC_CHANNELS     31

/* Logon info types of the Save Session Info PDU */
#define RDP_INFOTYPE_LOGON          0
#define RDP_INFOTYPE_LOGON_LONG     1
#define RDP_INFOTYPE_PLAINNOTIFY    2
#define RDP_INFOTYPE_LOGON_EXTENDED 3

/** @brief Bounds checked little endian reader. */
typedef struct _RDP_READER
{
    const BYTE *Data;
    ULONG Size;
    ULONG Position;
    BOOL Error;
} RDP_READER, *PRDP_READER;

/** @brief Growable writer; Error is set on allocation failure. */
typedef struct _RDP_WRITER
{
    PBYTE Data;
    ULONG Size;
    ULONG Capacity;
    BOOL Error;
} RDP_WRITER, *PRDP_WRITER;

VOID RdpReaderInit(_Out_ PRDP_READER Reader, _In_reads_bytes_(Size) const BYTE *Data, _In_ ULONG Size);
ULONG RdpReaderRemaining(_In_ const RDP_READER *Reader);
BOOL RdpReaderCheck(_Inout_ PRDP_READER Reader, _In_ ULONG Count);
BYTE RdpRead8(_Inout_ PRDP_READER Reader);
USHORT RdpRead16(_Inout_ PRDP_READER Reader);
USHORT RdpRead16BE(_Inout_ PRDP_READER Reader);
ULONG RdpRead32(_Inout_ PRDP_READER Reader);
VOID RdpReadBytes(_Inout_ PRDP_READER Reader, _Out_writes_bytes_(Count) PVOID Buffer, _In_ ULONG Count);
const BYTE *RdpReadPointer(_Inout_ PRDP_READER Reader, _In_ ULONG Count);
VOID RdpSkip(_Inout_ PRDP_READER Reader, _In_ ULONG Count);

VOID RdpWriterInit(_Out_ PRDP_WRITER Writer);
VOID RdpWriterFree(_Inout_ PRDP_WRITER Writer);
BOOL RdpWriterReserve(_Inout_ PRDP_WRITER Writer, _In_ ULONG Count);
VOID RdpWrite8(_Inout_ PRDP_WRITER Writer, _In_ BYTE Value);
VOID RdpWrite16(_Inout_ PRDP_WRITER Writer, _In_ USHORT Value);
VOID RdpWrite16BE(_Inout_ PRDP_WRITER Writer, _In_ USHORT Value);
VOID RdpWrite32(_Inout_ PRDP_WRITER Writer, _In_ ULONG Value);
VOID RdpWriteBytes(_Inout_ PRDP_WRITER Writer, _In_reads_bytes_(Count) const VOID *Buffer, _In_ ULONG Count);
VOID RdpWriteZero(_Inout_ PRDP_WRITER Writer, _In_ ULONG Count);
VOID RdpPatch16(_Inout_ PRDP_WRITER Writer, _In_ ULONG Offset, _In_ USHORT Value);
VOID RdpPatch16BE(_Inout_ PRDP_WRITER Writer, _In_ ULONG Offset, _In_ USHORT Value);
VOID RdpPatch32(_Inout_ PRDP_WRITER Writer, _In_ ULONG Offset, _In_ ULONG Value);

/** @brief Parsed X.224 Connection Request. */
typedef struct _RDP_X224_REQUEST
{
    USHORT SourceReference;
    BOOL HaveNegotiation;
    BYTE NegotiationFlags;
    ULONG RequestedProtocols;
    BOOL HaveCorrelation;
    GUID CorrelationId;
    CHAR Cookie[129];
} RDP_X224_REQUEST, *PRDP_X224_REQUEST;

typedef struct _RDP_DOMAIN_PARAMETERS
{
    ULONG MaxChannelIds;
    ULONG MaxUserIds;
    ULONG MaxTokenIds;
    ULONG NumPriorities;
    ULONG MinThroughput;
    ULONG MaxHeight;
    ULONG MaxMcsPduSize;
    ULONG ProtocolVersion;
} RDP_DOMAIN_PARAMETERS, *PRDP_DOMAIN_PARAMETERS;

typedef struct _RDP_CHANNEL_DEF
{
    CHAR Name[9];
    ULONG Options;
    USHORT ChannelId;
} RDP_CHANNEL_DEF;

/** @brief Client GCC data blocks. */
typedef struct _RDP_CLIENT_GCC
{
    ULONG Version;
    USHORT DesktopWidth;
    USHORT DesktopHeight;
    USHORT ColorDepth;
    USHORT SasSequence;
    ULONG KeyboardLayout;
    ULONG ClientBuild;
    WCHAR ClientName[16];
    ULONG KeyboardType;
    ULONG KeyboardSubType;
    ULONG KeyboardFunctionKey;
    WCHAR ImeFileName[32];
    USHORT PostBeta2ColorDepth;
    USHORT ClientProductId;
    ULONG SerialNumber;
    USHORT HighColorDepth;
    USHORT SupportedColorDepths;
    USHORT EarlyCapabilityFlags;
    WCHAR ClientDigProductId[32];
    BYTE ConnectionType;
    BOOL HaveExtEncryptionMethods;
    ULONG ExtEncryptionMethods;
    BOOL HaveSelectedProtocol;
    ULONG ServerSelectedProtocol;
    ULONG EncryptionMethods;
    ULONG ChannelCount;
    RDP_CHANNEL_DEF Channels[RDP_MAX_STATIC_CHANNELS];
    ULONG ClusterFlags;
    ULONG MonitorCount;
    RDP_MONITOR_DEF Monitors[RDP_MAX_MONITORS];
    BOOL HaveMessageChannel;
    ULONG MessageChannelFlags;
    BOOL HaveMultiTransport;
    ULONG MultiTransportFlags;
} RDP_CLIENT_GCC, *PRDP_CLIENT_GCC;

/** @brief Server GCC answer. */
typedef struct _RDP_SERVER_GCC
{
    ULONG RequestedProtocols;
    USHORT EarlyCapabilityFlags;
    USHORT IoChannelId;
    ULONG ChannelCount;
    USHORT ChannelIds[RDP_MAX_STATIC_CHANNELS];
    BOOL HaveMessageChannel;
    USHORT MessageChannelId;
    const BYTE *SecurityData;       /* SC_SECURITY body, method and level 0 when NULL */
    ULONG SecuritySize;
} RDP_SERVER_GCC, *PRDP_SERVER_GCC;

/** @brief TS_INFO_PACKET with the extended part. */
typedef struct _RDP_CLIENT_INFO
{
    ULONG CodePage;
    ULONG Flags;
    WCHAR Domain[256];
    WCHAR UserName[256];
    WCHAR Password[256];
    WCHAR AlternateShell[257];
    WCHAR WorkingDir[257];
    USHORT ClientAddressFamily;
    WCHAR ClientAddress[41];
    WCHAR ClientDir[257];
    BOOL HaveTimeZone;
    WTS_TIME_ZONE_INFORMATION TimeZone;
    ULONG ClientSessionId;
    ULONG PerformanceFlags;
    ULONG AutoReconnectCookieSize;
    BYTE AutoReconnectCookie[128];
    WCHAR DynamicDstTimeZoneKeyName[128];
    USHORT DynamicDaylightTimeDisabled;
} RDP_CLIENT_INFO, *PRDP_CLIENT_INFO;

/* X.224 */
BOOL
RdpParseX224Request(
    _In_reads_bytes_(Size) const BYTE *Pdu,
    _In_ ULONG Size,
    _Out_ PRDP_X224_REQUEST Request);

ULONG
RdpSelectProtocol(
    _In_ ULONG SecurityLevel,
    _In_ const RDP_X224_REQUEST *Request,
    _Out_ PULONG FailureCode);

VOID
RdpBuildX224Confirm(
    _Inout_ PRDP_WRITER Writer,
    _In_ USHORT DestinationReference,
    _In_ BOOL Negotiated,
    _In_ BYTE Type,
    _In_ BYTE Flags,
    _In_ ULONG Value);

/* MCS connect and GCC */
BOOL
RdpParseConnectInitial(
    _In_reads_bytes_(Size) const BYTE *Pdu,
    _In_ ULONG Size,
    _Out_ PRDP_DOMAIN_PARAMETERS Target,
    _Out_ PRDP_DOMAIN_PARAMETERS Minimum,
    _Out_ PRDP_DOMAIN_PARAMETERS Maximum,
    _Out_ const BYTE **UserData,
    _Out_ PULONG UserDataSize);

BOOL
RdpNegotiateDomainParameters(
    _In_ const RDP_DOMAIN_PARAMETERS *Target,
    _In_ const RDP_DOMAIN_PARAMETERS *Minimum,
    _In_ const RDP_DOMAIN_PARAMETERS *Maximum,
    _Out_ PRDP_DOMAIN_PARAMETERS Result);

BOOL
RdpParseClientGcc(
    _In_reads_bytes_(Size) const BYTE *UserData,
    _In_ ULONG Size,
    _Out_ PRDP_CLIENT_GCC Gcc);

VOID
RdpBuildServerGcc(
    _Inout_ PRDP_WRITER Writer,
    _In_ const RDP_SERVER_GCC *Gcc);

VOID
RdpBuildConnectResponse(
    _Inout_ PRDP_WRITER Writer,
    _In_ BYTE Result,
    _In_ const RDP_DOMAIN_PARAMETERS *Parameters,
    _In_reads_bytes_(UserDataSize) const BYTE *UserData,
    _In_ ULONG UserDataSize);

/* Client info */
BOOL
RdpParseClientInfo(
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size,
    _Out_ PRDP_CLIENT_INFO Info);

/* Share layer */
typedef struct _RDP_DEMAND_ACTIVE
{
    ULONG ShareId;
    ULONG SessionId;
    USHORT Width;
    USHORT Height;
    USHORT Bpp;
    ULONG MultiFragmentMaxSize;
    BOOL HorizontalWheel;
    BOOL RelativeMouse;
} RDP_DEMAND_ACTIVE, *PRDP_DEMAND_ACTIVE;

VOID
RdpBuildDemandActive(
    _Inout_ PRDP_WRITER Writer,
    _In_ const RDP_DEMAND_ACTIVE *Demand);

typedef struct _RDP_CONFIRM_ACTIVE
{
    ULONG ShareId;
    USHORT OriginatorId;
    ULONG MultiFragmentMaxSize;
    ULONG VcChunkSize;
    ULONG InputFlags;
    USHORT GeneralExtraFlags;
} RDP_CONFIRM_ACTIVE, *PRDP_CONFIRM_ACTIVE;

BOOL
RdpParseConfirmActive(
    _In_reads_bytes_(Size) const BYTE *Pdu,
    _In_ ULONG Size,
    _Out_ PRDP_CONFIRM_ACTIVE Confirm);

/* Starts a share data PDU; finish with RdpEndShareData */
ULONG
RdpBeginShareData(
    _Inout_ PRDP_WRITER Writer,
    _In_ ULONG ShareId,
    _In_ BYTE StreamId,
    _In_ BYTE PduType2,
    _In_ USHORT PduSource);

VOID
RdpEndShareData(
    _Inout_ PRDP_WRITER Writer,
    _In_ ULONG Start);

/* Standard RDP security */
typedef struct _RDP_RC4
{
    BYTE S[256];
    BYTE I;
    BYTE J;
} RDP_RC4, *PRDP_RC4;

/** @brief One direction of the session keys. */
typedef struct _RDP_SEC_KEY
{
    BYTE Initial[16];
    BYTE Current[16];
    RDP_RC4 Rc4;
    ULONG UseCount;
    ULONG PacketCount;
    HCRYPTKEY Des;
} RDP_SEC_KEY, *PRDP_SEC_KEY;

VOID
RdpSecProcessAttach();

VOID
RdpSecProcessDetach();

/** @brief Proprietary certificate, client random exchange, RC4 and FIPS wrapping. */
class CRdpStdSecurity
{
public:
    CRdpStdSecurity();
    ~CRdpStdSecurity();

    VOID Configure(_In_ ULONG Level, _In_ BOOL EnhancedSecurity);
    BOOL SelectMethod(_In_ ULONG ClientMethods, _In_ ULONG ClientExtMethods, _In_ BOOL HaveExtMethods);
    HRESULT WriteServerData(_Inout_ PRDP_WRITER Writer);
    HRESULT ProcessExchange(_In_ USHORT Flags, _In_reads_bytes_(Size) const BYTE *Data, _In_ ULONG Size);

    /* Strips the security header in place; PlainSize bytes start at Data + *Offset */
    BOOL Unwrap(_Inout_updates_bytes_(Size) PBYTE Data, _In_ ULONG Size, _Out_ PUSHORT Flags, _Out_ PULONG Offset, _Out_ PULONG PlainSize);
    BOOL UnwrapFastPath(_In_ BYTE Header, _Inout_updates_bytes_(Size) PBYTE Data, _In_ ULONG Size, _Out_ PULONG Offset, _Out_ PULONG PlainSize);
    HRESULT Wrap(_Inout_ PRDP_WRITER Writer, _In_ USHORT Flags, _In_ BOOL Encrypt, _In_ BOOL Salted, _In_reads_bytes_(Size) const BYTE *Data, _In_ ULONG Size);

    /** @brief Standard security is in use: every slow path PDU has a security header. */
    BOOL IsActive() const { return m_Level != RDP_ENCRYPTION_LEVEL_NONE; }
    BOOL HaveKeys() const { return m_HaveKeys; }
    /** @brief Server to client data is encrypted from CLIENT_COMPATIBLE up. */
    BOOL EncryptsOutput() const { return m_HaveKeys && m_Level >= RDP_ENCRYPTION_LEVEL_CLIENT_COMPATIBLE; }
    BOOL EncryptedLicensing() const { return m_EncryptedLicensing; }
    ULONG Level() const { return m_Level; }
    ULONG ConfiguredLevel() const { return m_ConfiguredLevel; }
    ULONG Method() const { return m_Method; }

private:
    HRESULT MakeRc4Keys(_In_reads_bytes_(RDP_RANDOM_SIZE) const BYTE *ClientRandom);
    HRESULT MakeFipsKeys(_In_reads_bytes_(RDP_RANDOM_SIZE) const BYTE *ClientRandom);
    VOID UpdateKey(_Inout_ PRDP_SEC_KEY Key);
    BOOL ComputeMac(_In_reads_bytes_(Size) const BYTE *Data, _In_ ULONG Size, _In_ BOOL Salted, _In_ ULONG Count, _Out_writes_bytes_(8) PBYTE Mac);
    BOOL ComputeFipsMac(_In_reads_bytes_(Size) const BYTE *Data, _In_ ULONG Size, _In_ ULONG Count, _Out_writes_bytes_(8) PBYTE Mac);
    BOOL DecryptBody(_Inout_updates_bytes_(Size) PBYTE Data, _In_ ULONG Size, _In_reads_bytes_(8) const BYTE *Mac, _In_ BOOL Salted, _In_ ULONG Padding, _Out_ PULONG PlainSize);

    ULONG m_Level;
    ULONG m_ConfiguredLevel;
    ULONG m_ServerMethods;
    ULONG m_Method;
    ULONG m_KeyLength;
    BOOL m_HaveKeys;
    BOOL m_EncryptedLicensing;
    BYTE m_ServerRandom[RDP_RANDOM_SIZE];
    BYTE m_MacKey[16];
    BYTE m_HmacKey[20];
    RDP_SEC_KEY m_Encrypt;
    RDP_SEC_KEY m_Decrypt;
};

/* Bulk decompression */
#define RDP_MPPC_HISTORY_8K         8192
#define RDP_MPPC_COMPRESSED         0x20
#define RDP_MPPC_AT_FRONT           0x40
#define RDP_MPPC_FLUSHED            0x80

typedef struct _RDP_MPPC_CONTEXT
{
    BYTE History[RDP_MPPC_HISTORY_8K];
    ULONG Offset;
} RDP_MPPC_CONTEXT, *PRDP_MPPC_CONTEXT;

/** @brief RDP 8.0 history; allocated by the first segment. */
typedef struct _RDP8_CONTEXT
{
    PBYTE History;
    ULONG HistorySize;
    ULONG Index;
    ULONG MaxOutput;
    BYTE Type;
} RDP8_CONTEXT, *PRDP8_CONTEXT;

VOID
RdpMppcReset(
    _Out_ PRDP_MPPC_CONTEXT Context);

/* Flags are the RDP_MPPC_* packet bits; Output points into the history or Data */
BOOL
RdpMppcDecompress(
    _Inout_ PRDP_MPPC_CONTEXT Context,
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size,
    _In_ ULONG Flags,
    _Outptr_result_bytebuffer_(*OutputSize) const BYTE **Output,
    _Out_ PULONG OutputSize);

VOID
RdpRdp8Free(
    _Inout_ PRDP8_CONTEXT Context);

/* Takes an RDP_SEGMENTED_DATA block and appends the plain bytes to Output */
BOOL
RdpRdp8Decompress(
    _Inout_ PRDP8_CONTEXT Context,
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size,
    _Inout_ PRDP_WRITER Output);

/* Input conversion */
#define RDP_INPUT_BATCH 10

typedef struct _RDP_INPUT_STATE
{
    ULONG Width;
    ULONG Height;
    BOOL Normalize;
    BOOL RelativeMouse;
    BYTE KeysDown[64];          /* bit per make code, E0 keys in the upper half */
    BOOL ButtonDown[5];
    ULONG64 LastInputTime;
} RDP_INPUT_STATE, *PRDP_INPUT_STATE;

struct IRdpInputSink
{
    virtual VOID Keyboard(_In_reads_(Count) const KEYBOARD_INPUT_DATA *Data, _In_ ULONG Count) = 0;
    virtual VOID Mouse(_In_reads_(Count) const MOUSE_INPUT_DATA *Data, _In_ ULONG Count) = 0;
};

/* Returns FALSE when the client sent something that ends the connection */
BOOL
RdpDecodeFastPathInput(
    _Inout_ PRDP_INPUT_STATE State,
    _In_reads_bytes_(Size) const BYTE *Pdu,
    _In_ ULONG Size,
    _In_ IRdpInputSink *Sink);

BOOL
RdpDecodeSlowPathInput(
    _Inout_ PRDP_INPUT_STATE State,
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size,
    _In_ IRdpInputSink *Sink);

/* DVC */
#define RDP_DVC_CMD_CREATE          0x01
#define RDP_DVC_CMD_DATA_FIRST      0x02
#define RDP_DVC_CMD_DATA            0x03
#define RDP_DVC_CMD_CLOSE           0x04
#define RDP_DVC_CMD_CAPS            0x05
#define RDP_DVC_CMD_DATA_FIRST_COMPRESSED 0x06
#define RDP_DVC_CMD_DATA_COMPRESSED 0x07

VOID
RdpBuildDvcCapsRequest(
    _Inout_ PRDP_WRITER Writer);

VOID
RdpBuildDvcCreateRequest(
    _Inout_ PRDP_WRITER Writer,
    _In_ ULONG ChannelId,
    _In_ ULONG Priority,
    _In_z_ PCSTR Name);

/* Writes one DVC PDU carrying Data[Offset..]; returns the bytes carried */
ULONG
RdpBuildDvcData(
    _Inout_ PRDP_WRITER Writer,
    _In_ ULONG ChannelId,
    _In_reads_bytes_(TotalSize) const BYTE *Data,
    _In_ ULONG TotalSize,
    _In_ ULONG Offset,
    _In_ ULONG MaxPdu);

VOID
RdpBuildDvcClose(
    _Inout_ PRDP_WRITER Writer,
    _In_ ULONG ChannelId);

/* Virtual channels */
#define RDP_CHANNEL_OPTION_SHOW_PROTOCOL 0x00200000
#define RDP_CHANNEL_OPTION_COMPRESS_RDP 0x00800000

/* Chunk flags 16 to 23 carry the MPPC packet bits and the compression type */
#define RDP_CHANNEL_FLAG_COMPRESSED 0x00200000
#define RDP_CHANNEL_FLAG_AT_FRONT   0x00400000
#define RDP_CHANNEL_FLAG_FLUSHED    0x00800000
#define RDP_CHANNEL_COMPRESSION_TYPE 0x000F0000
#define RDP_DVC_MAX_PDU             1600
#define RDP_DVC_MAX_CHANNELS        64

/** @brief Header the session side sees in front of dynamic channel data. */
typedef struct _RDP_CHANNEL_PDU_HEADER
{
    ULONG Length;
    ULONG Flags;
} RDP_CHANNEL_PDU_HEADER;

/** @brief Sends one MCS Send Data Indication on a channel. */
struct IRdpChannelSender
{
    virtual HRESULT SendChannelPdu(_In_ USHORT ChannelId, _In_reads_bytes_(Size) const BYTE *Data, _In_ ULONG Size) = 0;
};

class CRdpPipe;

/** @brief Pipe endpoint events, called on the pipe thread. */
struct IRdpPipeOwner
{
    virtual VOID OnPipeMessage(_In_ CRdpPipe *Pipe, _In_reads_bytes_(Size) const BYTE *Data, _In_ ULONG Size) = 0;
    virtual VOID OnPipeClosed(_In_ CRdpPipe *Pipe) = 0;
};

/** @brief Message mode pipe: the stack keeps the server end, the session gets the client end. */
class CRdpPipe
{
public:
    CRdpPipe(_In_ IRdpPipeOwner *Owner, _In_ ULONG Cookie);
    ~CRdpPipe();

    HRESULT Create(_Out_ PHANDLE ClientEnd);
    HRESULT Write(_In_reads_bytes_(Size) const VOID *Data, _In_ ULONG Size);
    HRESULT Write2(_In_reads_bytes_(Size1) const VOID *Data1, _In_ ULONG Size1, _In_reads_bytes_(Size2) const VOID *Data2, _In_ ULONG Size2);
    VOID Close();
    ULONG Cookie() const { return m_Cookie; }
    BOOL IsBroken() const { return m_Broken; }

private:
    static DWORD WINAPI ThreadProc(_In_ LPVOID Context);
    VOID ReadLoop();

    IRdpPipeOwner *m_Owner;
    ULONG m_Cookie;
    HANDLE m_Server;
    HANDLE m_Thread;
    HANDLE m_Stop;
    HANDLE m_WriteEvent;
    volatile BOOL m_Broken;
    CRITICAL_SECTION m_WriteLock;
};

typedef struct _RDP_CHANNEL_BUFFER
{
    PBYTE Data;
    ULONG Total;
    ULONG Size;
} RDP_CHANNEL_BUFFER;

/** @brief Static channel table and the drdynvc manager. */
class CRdpChannelManager : public IRdpPipeOwner
{
public:
    CRdpChannelManager();
    ~CRdpChannelManager();

    VOID Initialize(_In_ IRdpChannelSender *Sender, _In_ const RDP_CLIENT_GCC *Gcc, _In_ const RDP_SERVER_GCC *Server);
    BOOL IsStaticChannel(_In_ USHORT ChannelId);
    /* FALSE when the client sent compressed data the connection cannot take */
    BOOL OnChannelPdu(_In_ USHORT ChannelId, _In_reads_bytes_(Size) const BYTE *Data, _In_ ULONG Size);
    VOID EnableCompression();
    VOID OnShareActive(_In_ const RDP_WD_LAYOUT *Layout, _In_ USHORT Width, _In_ USHORT Height);
    HRESULT PresentDisplay(_In_ const RDP_WD_UPDATE *Update);
    HRESULT Open(_In_z_ PCSTR Name, _In_ BOOL Static, _In_ ULONG Priority, _Out_ PHANDLE ClientEnd);
    VOID Shutdown();

    VOID OnPipeMessage(_In_ CRdpPipe *Pipe, _In_reads_bytes_(Size) const BYTE *Data, _In_ ULONG Size) override;
    VOID OnPipeClosed(_In_ CRdpPipe *Pipe) override;

private:
    typedef struct _STATIC_CHANNEL
    {
        CHAR Name[9];
        ULONG Options;
        USHORT Id;
        RDP_CHANNEL_BUFFER In;
        CRdpPipe *Pipe;
    } STATIC_CHANNEL;

    typedef struct _DYNAMIC_CHANNEL
    {
        ULONG Id;
        ULONG Priority;
        CHAR Name[64];
        BOOL Requested;
        BOOL Open;
        RDP_CHANNEL_BUFFER In;
        RDP8_CONTEXT Rdp8;
        CRdpPipe *Pipe;
    } DYNAMIC_CHANNEL;

    HRESULT SendStatic(_In_ STATIC_CHANNEL *Channel, _In_reads_bytes_(Size) const BYTE *Data, _In_ ULONG Size);
    VOID OnStaticMessage(_In_ STATIC_CHANNEL *Channel, _In_reads_bytes_(Size) const BYTE *Data, _In_ ULONG Size);
    VOID OnDvcPdu(_In_reads_bytes_(Size) const BYTE *Data, _In_ ULONG Size);
    VOID OnDvcData(_In_ DYNAMIC_CHANNEL *Channel, _In_ BOOL First, _In_ ULONG Total, _In_reads_bytes_(Size) const BYTE *Data, _In_ ULONG Size);
    VOID SendDvcCreate(_In_ DYNAMIC_CHANNEL *Channel);
    VOID SendDvcClose(_In_ ULONG ChannelId);
    DYNAMIC_CHANNEL *FindDynamic(_In_ ULONG ChannelId);
    VOID DropDynamic(_In_ DYNAMIC_CHANNEL *Channel);
    VOID ReclaimClosed();

    CRITICAL_SECTION m_Lock;
    IRdpChannelSender *m_Sender;
    ULONG m_StaticCount;
    STATIC_CHANNEL m_Static[RDP_MAX_STATIC_CHANNELS];
    STATIC_CHANNEL *m_DrDynVc;
    BOOL m_DvcReady;
    BOOL m_CapsSent;
    USHORT m_DvcVersion;
    ULONG m_NextDvcId;
    ULONG m_NextCookie;
    DYNAMIC_CHANNEL m_Dynamic[RDP_DVC_MAX_CHANNELS];

    struct
    {
        DYNAMIC_CHANNEL Channel;
        RDP_WD_LAYOUT Layout;
        ULONG Version;
        ULONG Frame;
        ULONG Ack;
        USHORT Width;
        USHORT Height;
        BOOL SuspendAck;
    } m_Graphics;

    VOID OnGraphicsData(_In_reads_bytes_(Size) const BYTE *Data, _In_ ULONG Size);
    HRESULT SendGraphics(_Inout_ RDP_WRITER *Writer);
    HRESULT StartGraphics(_In_ ULONG Version);
    HRESULT SendFrame(_In_ const RDP_WD_UPDATE *Update, _In_ LONG X, _In_ LONG Y);
    PRDP_MPPC_CONTEXT m_Mppc;
};

PVOID RdpWdAlloc(_In_ SIZE_T Size);
VOID RdpWdFree(_In_opt_ PVOID Block);
