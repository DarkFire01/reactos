/*
 * PROJECT:     ReactOS Windows.Networking.Connectivity
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Connected interfaces, NetworkAdapter, NetworkItem and IPInformation
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "connectivity.hpp"
#include "views.hpp"

namespace
{
    /* Unicast addresses only; the gateways are asked for but this stack may leave them out */
    constexpr ULONG LinkQueryFlags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER |
                                     GAA_FLAG_INCLUDE_GATEWAYS;

    HRESULT
    ReadAdapters(
        _In_ ULONG Flags,
        _Out_ std::vector<BYTE> &Buffer,
        _Outptr_result_maybenull_ PIP_ADAPTER_ADDRESSES *First) noexcept
    {
        ULONG Size = 16 * 1024;

        *First = nullptr;
        try
        {
            for (;;)
            {
                Buffer.resize(Size);
                const ULONG Error = GetAdaptersAddresses(AF_UNSPEC, Flags, nullptr,
                                                         reinterpret_cast<PIP_ADAPTER_ADDRESSES>(Buffer.data()), &Size);
                if (Error == ERROR_BUFFER_OVERFLOW)
                    continue;
                if (Error == ERROR_NO_DATA)
                    return S_OK;
                if (Error != NO_ERROR)
                    return HRESULT_FROM_WIN32(Error);
                *First = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(Buffer.data());
                return S_OK;
            }
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
    }

    bool
    IsUsableAddress(
        _In_ const SOCKADDR *Address)
    {
        if (Address->sa_family == AF_INET)
            return reinterpret_cast<const SOCKADDR_IN *>(Address)->sin_addr.s_addr != 0;
        if (Address->sa_family == AF_INET6)
            return !IN6_IS_ADDR_UNSPECIFIED(&reinterpret_cast<const SOCKADDR_IN6 *>(Address)->sin6_addr);
        return false;
    }

    NC_MEDIA
    MediaOfType(
        _In_ ULONG IanaType)
    {
        if (IanaType == IF_TYPE_IEEE80211)
            return NcMediaWlan;
        if (IanaType == IF_TYPE_WWANPP || IanaType == IF_TYPE_WWANPP2)
            return NcMediaMobile;
        return NcMediaEthernet;
    }

    bool
    ParseAdapterGuid(
        _In_opt_ PCSTR AdapterName,
        _Out_ GUID *Guid)
    {
        WCHAR Text[40];

        *Guid = GUID_NULL;
        if (!AdapterName || !MultiByteToWideChar(CP_ACP, 0, AdapterName, -1, Text, ARRAYSIZE(Text)))
            return false;
        return SUCCEEDED(IIDFromString(Text, Guid));
    }

    /* This stack reports no gateways in the adapter list, so default routes mark them instead */
    void
    MarkDefaultRoutes(
        _Inout_ std::vector<NcLink> &Links)
    {
        std::vector<BYTE> Buffer;
        ULONG Size = 0;
        ULONG Error;

        if (GetIpForwardTable(nullptr, &Size, FALSE) != ERROR_INSUFFICIENT_BUFFER || !Size)
            return;
        try
        {
            Buffer.resize(Size);
        }
        catch (...)
        {
            return;
        }

        auto *Table = reinterpret_cast<PMIB_IPFORWARDTABLE>(Buffer.data());
        Error = GetIpForwardTable(Table, &Size, FALSE);
        if (Error != NO_ERROR)
            return;

        for (DWORD Row = 0; Row < Table->dwNumEntries; Row++)
        {
            const MIB_IPFORWARDROW &Route = Table->table[Row];

            if (Route.dwForwardDest != 0 || Route.dwForwardMask != 0)
                continue;
            for (NcLink &Link : Links)
            {
                if (Link.Index != Route.dwForwardIfIndex)
                    continue;
                Link.HasGateway = true;
                if (Route.dwForwardMetric1 < Link.Metric)
                    Link.Metric = Route.dwForwardMetric1;
            }
        }
    }

    class NcNetworkItem final : public rt::Object<NcNetworkItem, wnc::INetworkItem>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Networking.Connectivity.NetworkItem"; }

        NcNetworkItem(
            _In_ REFGUID NetworkId,
            _In_ NET_IFINDEX Index) noexcept : m_NetworkId(NetworkId), m_Index(Index)
        {
        }

        STDMETHODIMP
        get_NetworkId(
            _Out_ GUID *Value) override
        {
            if (!Value)
                return NcReportNull(L"value", E_INVALIDARG);
            *Value = m_NetworkId;
            return S_OK;
        }

        /* Reads the interface now, since reachability changes after the item is made */
        STDMETHODIMP
        GetNetworkTypes(
            _Out_ wnc::NetworkTypes *Value) override
        {
            NcLink Link;

            if (!Value)
                return NcReportNull(L"value", E_INVALIDARG);
            *Value = wnc::NetworkTypes_None;
            if (FAILED(NcFindLinkByIndex(m_Index, Link)))
                return S_OK;
            *Value = Link.HasGateway ? static_cast<wnc::NetworkTypes>(wnc::NetworkTypes_Internet | wnc::NetworkTypes_PrivateNetwork)
                                     : wnc::NetworkTypes_PrivateNetwork;
            return S_OK;
        }

    private:
        const GUID m_NetworkId;
        const NET_IFINDEX m_Index;
    };

    class NcNetworkAdapter final : public rt::Object<NcNetworkAdapter, wnc::INetworkAdapter>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Networking.Connectivity.NetworkAdapter"; }

        NcNetworkAdapter(
            _In_ const MIB_IF_ROW2 &Row,
            _In_ wnc::INetworkItem *Item) noexcept
            : m_Outbound(Row.TransmitLinkSpeed),
              m_Inbound(Row.ReceiveLinkSpeed),
              m_IanaType(Row.Type),
              m_AdapterId(Row.InterfaceGuid),
              m_Item(Item)
        {
        }

        STDMETHODIMP
        get_OutboundMaxBitsPerSecond(
            _Out_ UINT64 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Outbound;
            return S_OK;
        }

        STDMETHODIMP
        get_InboundMaxBitsPerSecond(
            _Out_ UINT64 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Inbound;
            return S_OK;
        }

        STDMETHODIMP
        get_IanaInterfaceType(
            _Out_ UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_IanaType;
            return S_OK;
        }

        STDMETHODIMP
        get_NetworkItem(
            _COM_Outptr_ wnc::INetworkItem **Value) override
        {
            if (!Value)
                return E_POINTER;
            return m_Item.CopyTo(Value);
        }

        STDMETHODIMP
        get_NetworkAdapterId(
            _Out_ GUID *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_AdapterId;
            return S_OK;
        }

        STDMETHODIMP
        GetConnectedProfileAsync(
            _COM_Outptr_ wf::IAsyncOperation<wnc::ConnectionProfile *> **Value) override
        {
            return NcConnectedProfileAsync(m_AdapterId, Value);
        }

    private:
        const UINT64 m_Outbound;
        const UINT64 m_Inbound;
        const UINT32 m_IanaType;
        const GUID m_AdapterId;
        const rt::ComPtr<wnc::INetworkItem> m_Item;
    };

    class NcIPInformation final : public rt::Object<NcIPInformation, wnc::IIPInformation>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Networking.Connectivity.IPInformation"; }

        /* 0xFF marks an unknown prefix length */
        static constexpr BYTE NoPrefix = 0xFF;

        NcIPInformation(
            _In_ NET_IFINDEX Index,
            _In_ BYTE PrefixLength) noexcept : m_Index(Index), m_PrefixLength(PrefixLength)
        {
        }

        /* The adapter is looked up on first use and kept */
        STDMETHODIMP
        get_NetworkAdapter(
            _COM_Outptr_ wnc::INetworkAdapter **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;

            std::scoped_lock Lock(m_Lock);
            if (!m_Adapter)
            {
                const HRESULT Status = NcCreateAdapter(m_Index, m_Adapter.Put());
                if (FAILED(Status))
                    return Status;
            }
            return m_Adapter.CopyTo(Value);
        }

        STDMETHODIMP
        get_PrefixLength(
            _COM_Outptr_result_maybenull_ wf::IReference<BYTE> **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (m_PrefixLength == NoPrefix)
                return S_OK;
            return NcBoxUInt8(m_PrefixLength, Value);
        }

    private:
        const NET_IFINDEX m_Index;
        const BYTE m_PrefixLength;
        std::mutex m_Lock;
        rt::ComPtr<wnc::INetworkAdapter> m_Adapter;
    };
}

/* Interfaces that are up and hold an address, named the way the network list names unnamed networks */
HRESULT
NcQueryLinks(
    _Out_ std::vector<NcLink> &Links) noexcept
{
    std::vector<BYTE> Buffer;
    PIP_ADAPTER_ADDRESSES First;
    HRESULT Status;

    Links.clear();
    Status = ReadAdapters(LinkQueryFlags, Buffer, &First);
    if (FAILED(Status))
        return Status;

    try
    {
        for (PIP_ADAPTER_ADDRESSES Adapter = First; Adapter; Adapter = Adapter->Next)
        {
            bool HasAddress = false;
            NcLink Link;

            if (Adapter->OperStatus != IfOperStatusUp)
                continue;
            if (Adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK || Adapter->IfType == IF_TYPE_TUNNEL)
                continue;
            for (PIP_ADAPTER_UNICAST_ADDRESS Unicast = Adapter->FirstUnicastAddress; Unicast; Unicast = Unicast->Next)
            {
                if (Unicast->Address.lpSockaddr && IsUsableAddress(Unicast->Address.lpSockaddr))
                {
                    HasAddress = true;
                    break;
                }
            }
            if (!HasAddress)
                continue;

            Link.Index = Adapter->IfIndex ? Adapter->IfIndex : Adapter->Ipv6IfIndex;
            Link.IanaType = Adapter->IfType;
            Link.Media = MediaOfType(Adapter->IfType);
            Link.HasGateway = Adapter->FirstGatewayAddress != nullptr;
            if (Link.HasGateway)
                Link.Metric = Adapter->Ipv4Metric;
            ParseAdapterGuid(Adapter->AdapterName, &Link.InterfaceGuid);
            Links.push_back(std::move(Link));
        }

        MarkDefaultRoutes(Links);

        for (size_t Position = 0; Position < Links.size(); Position++)
        {
            Links[Position].ProfileName = L"Network";
            if (Position)
                Links[Position].ProfileName += L" " + std::to_wstring(Position + 1);
        }
    }
    catch (...)
    {
        Links.clear();
        return E_OUTOFMEMORY;
    }
    return S_OK;
}

HRESULT
NcFindLinkByIndex(
    _In_ NET_IFINDEX Index,
    _Out_ NcLink &Link) noexcept
{
    std::vector<NcLink> Links;
    const HRESULT Status = NcQueryLinks(Links);

    if (FAILED(Status))
        return Status;
    for (NcLink &Candidate : Links)
    {
        if (Candidate.Index == Index)
        {
            Link = std::move(Candidate);
            return S_OK;
        }
    }
    return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
}

HRESULT
NcFindLinkByGuid(
    _In_ REFGUID InterfaceGuid,
    _Out_ NcLink &Link) noexcept
{
    std::vector<NcLink> Links;
    const HRESULT Status = NcQueryLinks(Links);

    if (FAILED(Status))
        return Status;
    for (NcLink &Candidate : Links)
    {
        if (IsEqualGUID(Candidate.InterfaceGuid, InterfaceGuid))
        {
            Link = std::move(Candidate);
            return S_OK;
        }
    }
    return HRESULT_FROM_WIN32(ERROR_NOT_CONNECTED);
}

/* Finds the interface that owns a local address; zero when none does */
HRESULT
NcIndexOfAddress(
    _In_ const SOCKADDR_INET &Address,
    _Out_ NET_IFINDEX *Index) noexcept
{
    std::vector<BYTE> Buffer;
    PIP_ADAPTER_ADDRESSES First;
    HRESULT Status;

    *Index = 0;
    Status = ReadAdapters(GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER |
                              GAA_FLAG_SKIP_FRIENDLY_NAME,
                          Buffer, &First);
    if (FAILED(Status))
        return Status;

    for (PIP_ADAPTER_ADDRESSES Adapter = First; Adapter; Adapter = Adapter->Next)
    {
        for (PIP_ADAPTER_UNICAST_ADDRESS Unicast = Adapter->FirstUnicastAddress; Unicast; Unicast = Unicast->Next)
        {
            const SOCKADDR *Local = Unicast->Address.lpSockaddr;

            if (!Local || Local->sa_family != Address.si_family)
                continue;
            if (Local->sa_family == AF_INET &&
                reinterpret_cast<const SOCKADDR_IN *>(Local)->sin_addr.s_addr == Address.Ipv4.sin_addr.s_addr)
            {
                *Index = Adapter->IfIndex;
                return S_OK;
            }
            if (Local->sa_family == AF_INET6 &&
                !memcmp(&reinterpret_cast<const SOCKADDR_IN6 *>(Local)->sin6_addr, &Address.Ipv6.sin6_addr, sizeof(IN6_ADDR)))
            {
                *Index = Adapter->Ipv6IfIndex;
                return S_OK;
            }
        }
    }
    return S_OK;
}

/* The adapter as the interface table describes it now, with its network item */
HRESULT
NcCreateAdapter(
    _In_ NET_IFINDEX Index,
    _COM_Outptr_ wnc::INetworkAdapter **Adapter) noexcept
{
    MIB_IF_ROW2 Row = {};
    rt::ComPtr<wnc::INetworkItem> Item;
    ULONG Error;
    HRESULT Status;

    if (!Adapter)
        return E_POINTER;
    *Adapter = nullptr;

    Row.InterfaceIndex = Index;
    Error = GetIfEntry2(&Row);
    if (Error != NO_ERROR)
        return HRESULT_FROM_WIN32(Error);

    Status = rt::MakeAs<wnc::INetworkItem>(new (std::nothrow) NcNetworkItem(Row.NetworkGuid, Index), Item.Put());
    if (FAILED(Status))
        return Status;
    return rt::MakeAs<wnc::INetworkAdapter>(new (std::nothrow) NcNetworkAdapter(Row, Item.Get()), Adapter);
}

HRESULT
NcCreateIPInformation(
    _In_ NET_IFINDEX Index,
    _In_ BYTE PrefixLength,
    _COM_Outptr_ wnc::IIPInformation **Information) noexcept
{
    return rt::MakeAs<wnc::IIPInformation>(new (std::nothrow) NcIPInformation(Index, PrefixLength), Information);
}
