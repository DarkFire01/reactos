/*
 * PROJECT:     ReactOS DDK
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows Filtering Platform management routines for kernel callers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#ifndef _FWPMK_H_
#define _FWPMK_H_

#include <fwpmtypes.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FWPM_TXN_READ_ONLY  0x00000001

DEFINE_GUID(FWPM_SUBLAYER_UNIVERSAL,
            0xeebecc03, 0xced4, 0x4380, 0x81, 0x9a, 0x27, 0x34, 0x39, 0x7b, 0x2b, 0x74);

struct _SEC_WINNT_AUTH_IDENTITY_W;

NTSTATUS NTAPI FwpmEngineOpen0(_In_opt_ const wchar_t *serverName, _In_ UINT32 authnService, _In_opt_ struct _SEC_WINNT_AUTH_IDENTITY_W *authIdentity, _In_opt_ const FWPM_SESSION0 *session, _Out_ HANDLE *engineHandle);
NTSTATUS NTAPI FwpmEngineClose0(_Inout_ HANDLE engineHandle);
NTSTATUS NTAPI FwpmTransactionBegin0(_In_ HANDLE engineHandle, _In_ UINT32 flags);
NTSTATUS NTAPI FwpmTransactionCommit0(_In_ HANDLE engineHandle);
NTSTATUS NTAPI FwpmTransactionAbort0(_In_ HANDLE engineHandle);
VOID NTAPI FwpmFreeMemory0(_Inout_ PVOID *p);

NTSTATUS NTAPI FwpmProviderAdd0(_In_ HANDLE engineHandle, _In_ const FWPM_PROVIDER0 *provider, _In_opt_ PSECURITY_DESCRIPTOR sd);
NTSTATUS NTAPI FwpmSubLayerAdd0(_In_ HANDLE engineHandle, _In_ const FWPM_SUBLAYER0 *subLayer, _In_opt_ PSECURITY_DESCRIPTOR sd);
NTSTATUS NTAPI FwpmCalloutAdd0(_In_ HANDLE engineHandle, _In_ const FWPM_CALLOUT0 *callout, _In_opt_ PSECURITY_DESCRIPTOR sd, _Out_opt_ UINT32 *id);
NTSTATUS NTAPI FwpmFilterAdd0(_In_ HANDLE engineHandle, _In_ const FWPM_FILTER0 *filter, _In_opt_ PSECURITY_DESCRIPTOR sd, _Out_opt_ UINT64 *id);
NTSTATUS NTAPI FwpmFilterDeleteById0(_In_ HANDLE engineHandle, _In_ UINT64 id);
NTSTATUS NTAPI FwpmProviderContextAdd3(_In_ HANDLE engineHandle, _In_ const FWPM_PROVIDER_CONTEXT3 *providerContext, _In_opt_ PSECURITY_DESCRIPTOR sd, _Out_opt_ UINT64 *id);
NTSTATUS NTAPI FwpmProviderContextDeleteById0(_In_ HANDLE engineHandle, _In_ UINT64 id);

FWPM_SERVICE_STATE NTAPI FwpmBfeStateGet0(VOID);
NTSTATUS NTAPI FwpmBfeStateSubscribeChanges0(_Inout_ PVOID deviceObject, _In_ FWPM_SERVICE_STATE_CHANGE_CALLBACK0 callback, _In_opt_ PVOID context, _Out_ HANDLE *changeHandle);
NTSTATUS NTAPI FwpmBfeStateUnsubscribeChanges0(_Inout_ HANDLE changeHandle);

NTSTATUS NTAPI IPsecSaContextCreate1(_In_ HANDLE engineHandle, _In_ const IPSEC_TRAFFIC1 *outboundTraffic, _In_opt_ const IPSEC_VIRTUAL_IF_TUNNEL_INFO0 *virtualIfTunnelInfo, _Out_opt_ UINT64 *inboundFilterId, _Out_ UINT64 *id);
NTSTATUS NTAPI IPsecSaContextDeleteById0(_In_ HANDLE engineHandle, _In_ UINT64 id);
NTSTATUS NTAPI IPsecSaContextGetSpi1(_In_ HANDLE engineHandle, _In_ UINT64 id, _In_ const IPSEC_GETSPI1 *getSpi, _Out_ IPSEC_SA_SPI *inboundSpi);
NTSTATUS NTAPI IPsecSaContextSetSpi0(_In_ HANDLE engineHandle, _In_ UINT64 id, _In_ const IPSEC_GETSPI1 *getSpi, _In_ IPSEC_SA_SPI inboundSpi);
NTSTATUS NTAPI IPsecSaContextAddInbound1(_In_ HANDLE engineHandle, _In_ UINT64 id, _In_ const IPSEC_SA_BUNDLE1 *inboundBundle);
NTSTATUS NTAPI IPsecSaContextAddOutbound1(_In_ HANDLE engineHandle, _In_ UINT64 id, _In_ const IPSEC_SA_BUNDLE1 *outboundBundle);
NTSTATUS NTAPI IPsecSaContextCreateEnumHandle0(_In_ HANDLE engineHandle, _In_opt_ const IPSEC_SA_CONTEXT_ENUM_TEMPLATE0 *enumTemplate, _Out_ HANDLE *enumHandle);
NTSTATUS NTAPI IPsecSaContextEnum1(_In_ HANDLE engineHandle, _In_ HANDLE enumHandle, _In_ UINT32 numEntriesRequested, _Outptr_result_buffer_(*numEntriesReturned) IPSEC_SA_CONTEXT1 ***entries, _Out_ UINT32 *numEntriesReturned);
NTSTATUS NTAPI IPsecSaContextDestroyEnumHandle0(_In_ HANDLE engineHandle, _Inout_ HANDLE enumHandle);
NTSTATUS NTAPI IPsecSaCreateEnumHandle0(_In_ HANDLE engineHandle, _In_opt_ const IPSEC_SA_ENUM_TEMPLATE0 *enumTemplate, _Out_ HANDLE *enumHandle);
NTSTATUS NTAPI IPsecSaEnum1(_In_ HANDLE engineHandle, _In_ HANDLE enumHandle, _In_ UINT32 numEntriesRequested, _Outptr_result_buffer_(*numEntriesReturned) IPSEC_SA_DETAILS1 ***entries, _Out_ UINT32 *numEntriesReturned);
NTSTATUS NTAPI IPsecSaDestroyEnumHandle0(_In_ HANDLE engineHandle, _Inout_ HANDLE enumHandle);
NTSTATUS NTAPI IPsecGetStatistics0(_In_ HANDLE engineHandle, _Out_ IPSEC_STATISTICS0 *ipsecStatistics);

#ifdef __cplusplus
}
#endif

#endif /* _FWPMK_H_ */
