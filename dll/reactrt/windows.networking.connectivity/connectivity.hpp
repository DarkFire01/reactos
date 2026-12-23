/*
 * PROJECT:     ReactOS Windows.Networking.Connectivity
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Shared declarations of Windows.Networking.Connectivity.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winnls.h>
#include <objbase.h>
#include <roapi.h>
#include <roerrorapi.h>
#include <winstring.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <ip2string.h>
#include <windns.h>

#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <vector>

#include <windows.foundation.h>
#include <windows.foundation.collections.h>
#include <windows.networking.h>
#include <windows.networking.connectivity.h>

#include <rt/foundation.hpp>
#include <rt/object.hpp>
#include <rt/module.hpp>
#include <rt/event.hpp>
#include <rt/async.hpp>

/* Exported by iphlpapi but missing from this SDK's netioapi.h */
extern "C"
DWORD
WINAPI
GetUnicastIpAddressEntry(
    _Inout_ PMIB_UNICASTIPADDRESS_ROW Row);

namespace wf = ABI::Windows::Foundation;
namespace wfc = ABI::Windows::Foundation::Collections;
namespace wn = ABI::Windows::Networking;
namespace wnc = ABI::Windows::Networking::Connectivity;
namespace wss = ABI::Windows::Storage::Streams;

/* Media of a connection, numbered as the connection manager numbers them */
enum NC_MEDIA
{
    NcMediaUnknown = 0,
    NcMediaEthernet = 1,
    NcMediaWlan = 2,
    NcMediaMobile = 3
};

/* One connected interface as a connection profile sees it */
struct NcLink
{
    GUID InterfaceGuid = {};
    NET_IFINDEX Index = 0;
    ULONG IanaType = 0;
    NC_MEDIA Media = NcMediaUnknown;
    bool HasGateway = false;
    ULONG Metric = ULONG_MAX;
    std::wstring ProfileName;
};

/* links.cpp */
HRESULT
NcQueryLinks(
    _Out_ std::vector<NcLink> &Links) noexcept;

HRESULT
NcFindLinkByIndex(
    _In_ NET_IFINDEX Index,
    _Out_ NcLink &Link) noexcept;

HRESULT
NcFindLinkByGuid(
    _In_ REFGUID InterfaceGuid,
    _Out_ NcLink &Link) noexcept;

HRESULT
NcIndexOfAddress(
    _In_ const SOCKADDR_INET &Address,
    _Out_ NET_IFINDEX *Index) noexcept;

HRESULT
NcCreateAdapter(
    _In_ NET_IFINDEX Index,
    _COM_Outptr_ wnc::INetworkAdapter **Adapter) noexcept;

HRESULT
NcCreateIPInformation(
    _In_ NET_IFINDEX Index,
    _In_ BYTE PrefixLength,
    _COM_Outptr_ wnc::IIPInformation **Information) noexcept;

/* profile.cpp */
HRESULT
NcCreateProfile(
    _In_ const NcLink &Link,
    _COM_Outptr_ wnc::IConnectionProfile **Profile) noexcept;

HRESULT
NcCreateProfiles(
    _Out_ std::vector<rt::ComPtr<wnc::IConnectionProfile>> &Profiles) noexcept;

HRESULT
NcCreateInternetProfile(
    _COM_Outptr_result_maybenull_ wnc::IConnectionProfile **Profile) noexcept;

HRESULT
NcConnectedProfileAsync(
    _In_ REFGUID AdapterId,
    _COM_Outptr_ wf::IAsyncOperation<wnc::ConnectionProfile *> **Operation) noexcept;

/* hostnames.cpp */
HRESULT
NcCreateHostNameFromString(
    _In_ HSTRING Text,
    _COM_Outptr_ wn::IHostName **HostName) noexcept;

HRESULT
NcCreateHostNameFromAddress(
    _In_ const SOCKADDR *Address,
    _In_ ULONG Length,
    _In_ NET_IFINDEX Index,
    _COM_Outptr_ wn::IHostName **HostName) noexcept;

HRESULT
NcCollectHostNames(
    _COM_Outptr_ wfc::IVectorView<wn::HostName *> **View) noexcept;

/* support.cpp */
HRESULT
NcBoxUInt8(
    _In_ BYTE Value,
    _COM_Outptr_ wf::IReference<BYTE> **Box) noexcept;

HRESULT
NcBoxGuid(
    _In_ REFGUID Value,
    _COM_Outptr_ wf::IReference<GUID> **Box) noexcept;

HRESULT
NcBoxBoolean(
    _In_ bool Value,
    _COM_Outptr_ wf::IReference<bool> **Box) noexcept;

HRESULT
NcReportNull(
    _In_ PCWSTR Name,
    _In_ HRESULT Status) noexcept;

/* filter.cpp */
HRESULT
NcCreateFilterFactory(
    _COM_Outptr_ IActivationFactory **Factory) noexcept;

HRESULT
NcMatchFilter(
    _In_ wnc::IConnectionProfileFilter *Filter,
    _Inout_ std::vector<rt::ComPtr<wnc::IConnectionProfile>> &Profiles) noexcept;

/* statics.cpp */
HRESULT
NcCreateInformationFactory(
    _COM_Outptr_ IActivationFactory **Factory) noexcept;

bool
NcStatusWatchActive(VOID) noexcept;
