/*
 * PROJECT:     ReactOS Remote Desktop
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     rdpbase.dll private header
 */

#pragma once

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <ntstatus.h>
#define SECURITY_WIN32
#include <rdp/rdpbase.h>
#include <sspi.h>
#include <schannel.h>
#include <credssp.h>
#include <mstcpip.h>
#include <stdio.h>
#include <stdlib.h>

#include <wine/debug.h>

/* Heap helpers shared by this DLL */
_Ret_maybenull_
PVOID
RdpBaseAlloc(
    _In_ SIZE_T Size);

VOID
RdpBaseFree(
    _In_opt_ PVOID Buffer);

class CRdpSecFilter;

/** @brief TLS or CredSSP context over SSPI, see secfilter.cpp. */
class CRdpSecFilter
{
public:
    CRdpSecFilter();
    ~CRdpSecFilter();

    HRESULT
    Initialize(
        _In_ const RDP_SECFILTER_SETTINGS *Settings);

    /* One handshake pass; Output must be freed with FreeOutput */
    HRESULT
    Accept(
        _In_reads_bytes_(InputSize) PBYTE Input,
        _In_ ULONG InputSize,
        _Out_ PULONG Consumed,
        _Outptr_result_bytebuffer_maybenull_(*OutputSize) PBYTE *Output,
        _Out_ PULONG OutputSize,
        _Out_ PBOOL Complete);

    VOID
    FreeOutput(
        _In_opt_ PBYTE Output);

    HRESULT
    BuildAlert(
        _In_ HRESULT Error,
        _Outptr_result_bytebuffer_maybenull_(*OutputSize) PBYTE *Output,
        _Out_ PULONG OutputSize);

    ULONG HeaderSize() const { return m_Sizes.cbHeader; }
    ULONG TrailerSize() const { return m_Sizes.cbTrailer; }
    ULONG MaxMessage() const { return m_Sizes.cbMaximumMessage; }

    /* Record is laid out as [header][Size bytes][trailer space] */
    HRESULT
    Encrypt(
        _Inout_updates_bytes_(Size + m_Sizes.cbHeader + m_Sizes.cbTrailer) PBYTE Record,
        _In_ ULONG Size,
        _Out_ PULONG RecordSize);

    /* Decrypts whole records in place; Plain points into Buffer */
    HRESULT
    Decrypt(
        _Inout_updates_bytes_(Size) PBYTE Buffer,
        _In_ ULONG Size,
        _Out_ PBYTE *Plain,
        _Out_ PULONG PlainSize,
        _Out_ PULONG Consumed);

    HRESULT
    GetToken(
        _In_ ULONG Attribute,
        _Out_ PHANDLE Token);

    HRESULT
    GetCredentials(
        _Outptr_result_bytebuffer_(*Size) PBYTE *Creds,
        _Out_ PULONG Size);

    ULONG Protocol() const { return m_Protocol; }

private:
    HRESULT
    LoadCertificate(
        _In_ const RDP_SECFILTER_SETTINGS *Settings);

    ULONG m_Protocol;
    PCCERT_CONTEXT m_Certificate;
    CredHandle m_Cred;
    CtxtHandle m_Context;
    BOOL m_HaveCred;
    BOOL m_HaveContext;
    ULONG m_ContextReq;
    SecPkgContext_StreamSizes m_Sizes;
};
