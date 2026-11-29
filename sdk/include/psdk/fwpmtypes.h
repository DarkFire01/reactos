/*
 * PROJECT:     ReactOS SDK
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows Filtering Platform management types
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#ifndef _FWPMTYPES_H_
#define _FWPMTYPES_H_

#include <fwptypes.h>
#include <ipsectypes.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum FWPM_SERVICE_STATE_
{
    FWPM_SERVICE_STOPPED,
    FWPM_SERVICE_START_PENDING,
    FWPM_SERVICE_STOP_PENDING,
    FWPM_SERVICE_RUNNING,
    FWPM_SERVICE_STATE_MAX
} FWPM_SERVICE_STATE;

typedef struct FWPM_DISPLAY_DATA0_
{
    wchar_t *name;
    wchar_t *description;
} FWPM_DISPLAY_DATA0;

#define FWPM_SESSION_FLAG_DYNAMIC           0x00000001
#define FWPM_SESSION_FLAG_RESERVED          0x10000000

typedef struct FWPM_SESSION0_
{
    GUID sessionKey;
    FWPM_DISPLAY_DATA0 displayData;
    UINT32 flags;
    UINT32 txnWaitTimeoutInMSec;
    UINT32 processId;
    SID *sid;
    wchar_t *username;
    INT kernelMode;
} FWPM_SESSION0;

#define FWPM_PROVIDER_FLAG_PERSISTENT       0x00000001
#define FWPM_PROVIDER_FLAG_DISABLED         0x00000010

typedef struct FWPM_PROVIDER0_
{
    GUID providerKey;
    FWPM_DISPLAY_DATA0 displayData;
    UINT32 flags;
    FWP_BYTE_BLOB providerData;
    wchar_t *serviceName;
} FWPM_PROVIDER0;

typedef enum FWPM_PROVIDER_CONTEXT_TYPE_
{
    FWPM_IPSEC_KEYING_CONTEXT,
    FWPM_IPSEC_IKE_QM_TRANSPORT_CONTEXT,
    FWPM_IPSEC_IKE_QM_TUNNEL_CONTEXT,
    FWPM_IPSEC_AUTHIP_QM_TRANSPORT_CONTEXT,
    FWPM_IPSEC_AUTHIP_QM_TUNNEL_CONTEXT,
    FWPM_IPSEC_IKE_MM_CONTEXT,
    FWPM_IPSEC_AUTHIP_MM_CONTEXT,
    FWPM_CLASSIFY_OPTIONS_CONTEXT,
    FWPM_GENERAL_CONTEXT,
    FWPM_IPSEC_IKEV2_QM_TUNNEL_CONTEXT,
    FWPM_IPSEC_IKEV2_MM_CONTEXT,
    FWPM_IPSEC_DOSP_CONTEXT,
    FWPM_IPSEC_IKEV2_QM_TRANSPORT_CONTEXT,
    FWPM_NETWORK_CONNECTION_POLICY_CONTEXT,
    FWPM_PROVIDER_CONTEXT_TYPE_MAX
} FWPM_PROVIDER_CONTEXT_TYPE;

typedef struct FWPM_PROVIDER_CONTEXT3_
{
    GUID providerContextKey;
    FWPM_DISPLAY_DATA0 displayData;
    UINT32 flags;
    GUID *providerKey;
    FWP_BYTE_BLOB providerData;
    FWPM_PROVIDER_CONTEXT_TYPE type;
    union
    {
        PVOID keyingPolicy;
        PVOID ikeQmTransportPolicy;
        PVOID ikeQmTunnelPolicy;
        PVOID authipQmTransportPolicy;
        PVOID authipQmTunnelPolicy;
        PVOID ikeMmPolicy;
        PVOID authIpMmPolicy;
        FWP_BYTE_BLOB *dataBuffer;
        PVOID classifyOptions;
        PVOID ikeV2QmTunnelPolicy;
        PVOID ikeV2QmTransportPolicy;
        PVOID ikeV2MmPolicy;
        PVOID idpOptions;
        PVOID networkConnectionPolicy;
    };
    UINT64 providerContextId;
} FWPM_PROVIDER_CONTEXT3;

typedef struct FWPM_SUBLAYER0_
{
    GUID subLayerKey;
    FWPM_DISPLAY_DATA0 displayData;
    UINT32 flags;
    GUID *providerKey;
    FWP_BYTE_BLOB providerData;
    UINT16 weight;
} FWPM_SUBLAYER0;

typedef struct FWPM_CALLOUT0_
{
    GUID calloutKey;
    FWPM_DISPLAY_DATA0 displayData;
    UINT32 flags;
    GUID *providerKey;
    FWP_BYTE_BLOB providerData;
    GUID applicableLayer;
    UINT32 calloutId;
} FWPM_CALLOUT0;

typedef struct FWPM_ACTION0_
{
    FWP_ACTION_TYPE type;
    union
    {
        GUID filterType;
        GUID calloutKey;
    };
} FWPM_ACTION0;

typedef struct FWPM_FILTER_CONDITION0_
{
    GUID fieldKey;
    FWP_MATCH_TYPE matchType;
    FWP_CONDITION_VALUE0 conditionValue;
} FWPM_FILTER_CONDITION0;

#define FWPM_FILTER_FLAG_NONE                       0x00000000
#define FWPM_FILTER_FLAG_PERSISTENT                 0x00000001
#define FWPM_FILTER_FLAG_BOOTTIME                   0x00000002
#define FWPM_FILTER_FLAG_HAS_PROVIDER_CONTEXT       0x00000004
#define FWPM_FILTER_FLAG_CLEAR_ACTION_RIGHT         0x00000008
#define FWPM_FILTER_FLAG_PERMIT_IF_CALLOUT_UNREGISTERED 0x00000010
#define FWPM_FILTER_FLAG_DISABLED                   0x00000020
#define FWPM_FILTER_FLAG_INDEXED                    0x00000040

typedef struct FWPM_FILTER0_
{
    GUID filterKey;
    FWPM_DISPLAY_DATA0 displayData;
    UINT32 flags;
    GUID *providerKey;
    FWP_BYTE_BLOB providerData;
    GUID layerKey;
    GUID subLayerKey;
    FWP_VALUE0 weight;
    UINT32 numFilterConditions;
    FWPM_FILTER_CONDITION0 *filterCondition;
    FWPM_ACTION0 action;
    union
    {
        UINT64 rawContext;
        GUID providerContextKey;
    };
    GUID *reserved;
    UINT64 filterId;
    FWP_VALUE0 effectiveWeight;
} FWPM_FILTER0;

typedef VOID
(NTAPI *FWPM_SERVICE_STATE_CHANGE_CALLBACK0)(
    _Inout_ PVOID context,
    _In_ FWPM_SERVICE_STATE newState);

#ifdef __cplusplus
}
#endif

#endif /* _FWPMTYPES_H_ */
