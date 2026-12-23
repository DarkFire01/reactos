/*
 * PROJECT:     ReactOS Windows.Networking.Connectivity
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     HostName objects and the local host name list
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "connectivity.hpp"
#include "views.hpp"
#include <strsafe.h>

namespace
{
    /* Longest name the list builds from the computer name and a suffix */
    constexpr size_t NameBufferLength = 256;

    /* Name format that checks the top level label; the SDK headers here do not list it */
    constexpr DNS_NAME_FORMAT TopLevelFormat = static_cast<DNS_NAME_FORMAT>(6);

    /* Rejections of a malformed name, all reported to the caller as E_INVALIDARG */
    bool
    IsMalformedName(
        _In_ HRESULT Status)
    {
        return Status == HRESULT_FROM_WIN32(DNS_ERROR_NON_RFC_NAME) ||
               Status == HRESULT_FROM_WIN32(ERROR_NO_UNICODE_TRANSLATION) ||
               Status == HRESULT_FROM_WIN32(ERROR_INVALID_NAME) ||
               Status == HRESULT_FROM_WIN32(DNS_ERROR_INVALID_NAME_CHAR) ||
               Status == HRESULT_FROM_WIN32(DNS_ERROR_NUMERIC_NAME);
    }

    HRESULT
    LastErrorResult(VOID)
    {
        const DWORD Error = GetLastError();
        return Error ? HRESULT_FROM_WIN32(Error) : E_FAIL;
    }

    bool
    IsMappedIpv4(
        _In_ const SOCKADDR *Address)
    {
        return Address->sa_family == AF_INET6 &&
               IN6_IS_ADDR_V4MAPPED(&reinterpret_cast<const SOCKADDR_IN6 *>(Address)->sin6_addr);
    }

    /* Text of an IPv4 or IPv6 address; a mapped IPv4 address is written in its IPv4 form */
    HRESULT
    FormatAddress(
        _In_ const SOCKADDR *Address,
        _In_ ULONG Length,
        _Out_ rt::String &Text)
    {
        WCHAR Buffer[INET6_ADDRSTRLEN + 32] = {};

        if (Length < sizeof(SOCKADDR_IN))
            return E_INVALIDARG;

        if (Address->sa_family == AF_INET)
        {
            RtlIpv4AddressToStringW(&reinterpret_cast<const SOCKADDR_IN *>(Address)->sin_addr, Buffer);
        }
        else if (Address->sa_family == AF_INET6)
        {
            const SOCKADDR_IN6 *Ipv6 = reinterpret_cast<const SOCKADDR_IN6 *>(Address);
            ULONG Size = ARRAYSIZE(Buffer);

            if (Length < sizeof(SOCKADDR_IN6))
                return E_INVALIDARG;
            if (IsMappedIpv4(Address))
            {
                IN_ADDR Embedded;
                memcpy(&Embedded, &Ipv6->sin6_addr.s6_addr[12], sizeof(Embedded));
                RtlIpv4AddressToStringW(&Embedded, Buffer);
            }
            else
            {
                RtlIpv6AddressToStringExW(&Ipv6->sin6_addr, Ipv6->sin6_scope_id, 0, Buffer, &Size);
            }
        }
        else
        {
            return E_INVALIDARG;
        }
        return Text.Set(Buffer);
    }

    /* Reads text as an address with no port; false when it is not one */
    bool
    ParseAddress(
        _In_ PCWSTR Text,
        _Out_ SOCKADDR_INET &Address)
    {
        USHORT Port = 0;
        ULONG Scope = 0;

        ZeroMemory(&Address, sizeof(Address));
        if (RtlIpv6StringToAddressExW(Text, &Address.Ipv6.sin6_addr, &Scope, &Port) == 0 && Port == 0)
        {
            Address.Ipv6.sin6_family = AF_INET6;
            Address.Ipv6.sin6_scope_id = Scope;
            return true;
        }

        ZeroMemory(&Address, sizeof(Address));
        Port = 0;
        if (RtlIpv4StringToAddressExW(Text, TRUE, &Address.Ipv4.sin_addr, &Port) == 0 && Port == 0)
        {
            Address.Ipv4.sin_family = AF_INET;
            return true;
        }
        return false;
    }

    /* Calls an IDN conversion twice, once for the size and once for the text */
    template <class Convert>
    HRESULT
    ConvertName(
        _In_ Convert &&Call,
        _Out_ std::wstring &Out)
    {
        const int Needed = Call(nullptr, 0);
        if (Needed <= 0)
            return LastErrorResult();

        try
        {
            Out.assign(static_cast<size_t>(Needed), L'\0');
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        if (Call(Out.data(), Needed) <= 0)
            return LastErrorResult();

        /* The terminator was converted along with the text */
        Out.resize(wcslen(Out.c_str()));
        return S_OK;
    }

    class NcHostName final : public rt::Object<NcHostName, wn::IHostName, wf::IStringable>
    {
    public:
        static constexpr ULONG WeakReferenceSlot = 1;
        static const wchar_t *ClassName() { return L"Windows.Networking.HostName"; }

        HRESULT
        InitializeFromAddress(
            _In_ const SOCKADDR *Address,
            _In_ ULONG Length,
            _In_ NET_IFINDEX Index)
        {
            HRESULT Status = FormatAddress(Address, Length, m_Raw);
            if (FAILED(Status))
                return Status;
            Status = m_Display.Duplicate(m_Raw.Get());
            if (FAILED(Status))
                return Status;
            Status = m_Canonical.Duplicate(m_Raw.Get());
            if (FAILED(Status))
                return Status;

            m_IpCapable = true;
            m_Index = Index;
            m_Type = (Address->sa_family == AF_INET || IsMappedIpv4(Address)) ? wn::HostNameType_Ipv4 : wn::HostNameType_Ipv6;
            return S_OK;
        }

        HRESULT
        InitializeFromString(
            _In_ HSTRING Text)
        {
            HRESULT Status = m_Raw.Duplicate(Text);
            if (FAILED(Status))
                return Status;

            Status = Canonicalize();
            if (IsMalformedName(Status))
                return NcReportNull(L"hostName", E_INVALIDARG);
            return Status;
        }

        /* IHostName */

        /* Made on first use; an address no local interface owns has none */
        STDMETHODIMP
        get_IPInformation(
            _COM_Outptr_result_maybenull_ wnc::IIPInformation **Value) override
        {
            SOCKADDR_INET Address;
            MIB_UNICASTIPADDRESS_ROW Row;
            HRESULT Status;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;

            std::scoped_lock Lock(m_Lock);
            if (!m_IpCapable)
                return S_OK;
            if (m_Information)
                return m_Information.CopyTo(Value);

            if (!ParseAddress(m_Canonical.View().data(), Address))
                return E_INVALIDARG;
            if (!m_Index)
            {
                Status = NcIndexOfAddress(Address, &m_Index);
                if (FAILED(Status))
                    return Status;
            }

            ZeroMemory(&Row, sizeof(Row));
            Row.Address = Address;
            Row.InterfaceIndex = m_Index;
            if (!m_Index || GetUnicastIpAddressEntry(&Row) != NO_ERROR)
            {
                m_IpCapable = false;
                return S_OK;
            }

            Status = NcCreateIPInformation(m_Index, Row.OnLinkPrefixLength, m_Information.Put());
            if (FAILED(Status))
                return Status;
            return m_Information.CopyTo(Value);
        }

        STDMETHODIMP
        get_RawName(
            _Out_ HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            return m_Raw.CopyTo(Value);
        }

        STDMETHODIMP
        get_DisplayName(
            _Out_ HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            return m_Display.CopyTo(Value);
        }

        STDMETHODIMP
        get_CanonicalName(
            _Out_ HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            return m_Canonical.CopyTo(Value);
        }

        STDMETHODIMP
        get_Type(
            _Out_ wn::HostNameType *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Type;
            return S_OK;
        }

        /* Two names are equal when their canonical forms match exactly */
        STDMETHODIMP
        IsEqual(
            _In_ wn::IHostName *Other,
            _Out_ boolean *Result) override
        {
            rt::String OtherName;
            INT32 Order = 1;
            HRESULT Status;

            if (!Result)
                return E_POINTER;
            *Result = FALSE;
            if (!Other)
                return NcReportNull(L"hostName", E_POINTER);

            Status = Other->get_CanonicalName(OtherName.Put());
            if (FAILED(Status))
                return Status;
            Status = WindowsCompareStringOrdinal(OtherName.Get(), m_Canonical.Get(), &Order);
            if (FAILED(Status))
                return Status;
            *Result = Order == 0;
            return S_OK;
        }

        /* IStringable */

        STDMETHODIMP
        ToString(
            _Out_ HSTRING *Value) override
        {
            return get_DisplayName(Value);
        }

    private:
        /* Address text becomes its normal form; a name goes through IDN and must pass DNS name rules */
        HRESULT
        Canonicalize()
        {
            const std::wstring_view Raw = m_Raw.View();
            std::wstring Text;
            std::wstring Ascii;
            std::wstring Unicode;
            std::wstring Lowered;
            SOCKADDR_INET Address;
            HRESULT Status;
            DNS_STATUS Check;

            try
            {
                Text.assign(Raw);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }

            if (ParseAddress(Text.c_str(), Address))
            {
                const SOCKADDR *Generic = reinterpret_cast<const SOCKADDR *>(&Address);

                m_Type = (Address.si_family == AF_INET || IsMappedIpv4(Generic)) ? wn::HostNameType_Ipv4 : wn::HostNameType_Ipv6;
                Status = FormatAddress(Generic, sizeof(Address), m_Canonical);
                if (FAILED(Status))
                    return Status;
                m_IpCapable = true;
                return m_Display.Duplicate(m_Canonical.Get());
            }

            const int TextLength = static_cast<int>(Text.size()) + 1;
            Status = ConvertName([&](PWSTR Out, int Size) { return IdnToAscii(0, Text.c_str(), TextLength, Out, Size); }, Ascii);
            if (FAILED(Status))
                return Status;
            const int AsciiLength = static_cast<int>(Ascii.size()) + 1;
            Status = ConvertName([&](PWSTR Out, int Size) { return IdnToUnicode(0, Ascii.c_str(), AsciiLength, Out, Size); }, Unicode);
            if (FAILED(Status))
                return Status;
            Status = m_Display.Set(Unicode);
            if (FAILED(Status))
                return Status;

            for (WCHAR &Character : Ascii)
                Character = towlower(Character);
            Status = ConvertName([&](PWSTR Out, int Size) { return IdnToUnicode(0, Ascii.c_str(), AsciiLength, Out, Size); }, Lowered);
            if (FAILED(Status))
                return Status;

            Check = DnsValidateName_W(Lowered.c_str(), DnsNameHostnameFull);
            if (Check != ERROR_SUCCESS && Check != DNS_ERROR_NON_RFC_NAME)
                return HRESULT_FROM_WIN32(Check);
            Check = DnsValidateName_W(Lowered.c_str(), TopLevelFormat);
            if (Check != ERROR_SUCCESS)
                return HRESULT_FROM_WIN32(Check);

            m_Type = wn::HostNameType_DomainName;
            return m_Canonical.Set(Lowered);
        }

        rt::String m_Raw;
        rt::String m_Display;
        rt::String m_Canonical;
        wn::HostNameType m_Type = wn::HostNameType_DomainName;
        std::mutex m_Lock;
        bool m_IpCapable = false;
        NET_IFINDEX m_Index = 0;
        rt::ComPtr<wnc::IIPInformation> m_Information;
    };

    /* The list being built; a name equal to one already in it is dropped */
    class NameList
    {
    public:
        HRESULT
        Add(
            _In_ wn::IHostName *Name)
        {
            for (const rt::ComPtr<wn::IHostName> &Existing : m_Names)
            {
                boolean Same = FALSE;
                const HRESULT Status = Existing->IsEqual(Name, &Same);
                if (FAILED(Status))
                    return Status;
                if (Same)
                    return S_OK;
            }
            try
            {
                m_Names.emplace_back(Name);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        HRESULT
        AddText(
            _In_ PCWSTR Text)
        {
            rt::ComPtr<wn::IHostName> Name;
            HRESULT Status;

            Status = NcCreateHostNameFromString(rt::StringReference(Text).Get(), Name.Put());
            if (FAILED(Status))
                return Status;
            return Add(Name.Get());
        }

        NcItems<wn::HostName *> &Items() { return m_Names; }

    private:
        NcItems<wn::HostName *> m_Names;
    };

    HRESULT
    ReadComputerName(
        _In_ COMPUTER_NAME_FORMAT Format,
        _Out_ std::wstring &Name)
    {
        DWORD Size = 0;

        GetComputerNameExW(Format, nullptr, &Size);
        for (;;)
        {
            try
            {
                Name.assign(Size ? Size : 1, L'\0');
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            if (GetComputerNameExW(Format, Name.data(), &Size))
            {
                Name.resize(Size);
                return S_OK;
            }
            if (GetLastError() != ERROR_MORE_DATA)
                return LastErrorResult();
        }
    }

    /* "host.suffix" for every adapter that registers its connection suffix */
    HRESULT
    AddSuffixNames(
        _In_ const std::wstring &Host,
        _Inout_ NameList &List)
    {
        std::vector<BYTE> Buffer;
        ULONG Size = 0;
        ULONG Error;
        HRESULT Status = S_OK;
        const ULONG Flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER | GAA_FLAG_SKIP_FRIENDLY_NAME;

        Error = GetAdaptersAddresses(AF_UNSPEC, Flags, nullptr, nullptr, &Size);
        if (Error != ERROR_BUFFER_OVERFLOW)
            return Error ? HRESULT_FROM_WIN32(Error) : S_OK;

        do
        {
            try
            {
                Buffer.resize(Size);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            Error = GetAdaptersAddresses(AF_UNSPEC, Flags, nullptr, reinterpret_cast<PIP_ADAPTER_ADDRESSES>(Buffer.data()), &Size);
        } while (Error == ERROR_BUFFER_OVERFLOW);
        if (Error != NO_ERROR)
            return HRESULT_FROM_WIN32(Error);

        for (auto *Adapter = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(Buffer.data()); Adapter; Adapter = Adapter->Next)
        {
            WCHAR Name[NameBufferLength];

            if (!Adapter->DnsSuffix || !Adapter->DnsSuffix[0] || !(Adapter->Flags & IP_ADAPTER_REGISTER_ADAPTER_SUFFIX))
                continue;

            /* A name too long for the buffer is cut short and still offered */
            StringCchPrintfW(Name, ARRAYSIZE(Name), L"%ls.%ls", Host.c_str(), Adapter->DnsSuffix);
            Status = List.AddText(Name);
            if (FAILED(Status))
                break;
        }
        return Status;
    }

    /* Local addresses of interfaces that are up, without loopback, scoped or temporary IPv6 ones */
    HRESULT
    AddAddressNames(
        _Inout_ NameList &List)
    {
        std::vector<BYTE> Buffer;
        ULONG Size = 0;
        ULONG Error;
        const ULONG Flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER | GAA_FLAG_SKIP_FRIENDLY_NAME;

        Error = GetAdaptersAddresses(AF_UNSPEC, Flags, nullptr, nullptr, &Size);
        if (Error != ERROR_BUFFER_OVERFLOW)
            return (Error == NO_ERROR || Error == ERROR_NO_DATA) ? S_OK : HRESULT_FROM_WIN32(Error);

        do
        {
            try
            {
                Buffer.resize(Size);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            Error = GetAdaptersAddresses(AF_UNSPEC, Flags, nullptr, reinterpret_cast<PIP_ADAPTER_ADDRESSES>(Buffer.data()), &Size);
        } while (Error == ERROR_BUFFER_OVERFLOW);
        if (Error != NO_ERROR)
            return HRESULT_FROM_WIN32(Error);

        for (auto *Adapter = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(Buffer.data()); Adapter; Adapter = Adapter->Next)
        {
            if (Adapter->OperStatus != IfOperStatusUp)
                continue;

            for (PIP_ADAPTER_UNICAST_ADDRESS Unicast = Adapter->FirstUnicastAddress; Unicast; Unicast = Unicast->Next)
            {
                const SOCKADDR *Address = Unicast->Address.lpSockaddr;
                rt::ComPtr<wn::IHostName> Name;
                NET_IFINDEX Index;
                HRESULT Status;

                if (!Address)
                    continue;
                if (Address->sa_family == AF_INET6)
                {
                    const SOCKADDR_IN6 *Ipv6 = reinterpret_cast<const SOCKADDR_IN6 *>(Address);

                    if (Ipv6->sin6_scope_id || IN6_IS_ADDR_LOOPBACK(&Ipv6->sin6_addr))
                        continue;
                    if (Unicast->SuffixOrigin == IpSuffixOriginRandom)
                        continue;
                    Index = Adapter->Ipv6IfIndex;
                }
                else if (Address->sa_family == AF_INET)
                {
                    if (reinterpret_cast<const SOCKADDR_IN *>(Address)->sin_addr.S_un.S_un_b.s_b1 == 127)
                        continue;
                    Index = Adapter->IfIndex;
                }
                else
                {
                    continue;
                }

                Status = NcCreateHostNameFromAddress(Address, Unicast->Address.iSockaddrLength, Index, Name.Put());
                if (FAILED(Status))
                    return Status;
                Status = List.Add(Name.Get());
                if (FAILED(Status))
                    return Status;
            }
        }
        return S_OK;
    }

    /* The computer's names come first, then its addresses; a computer name the rules reject skips the names */
    HRESULT
    BuildNameList(
        _Inout_ NameList &List)
    {
        std::wstring FullName;
        std::wstring Host;
        WCHAR LocalName[NameBufferLength];
        HRESULT Status;

        Status = ReadComputerName(ComputerNameDnsFullyQualified, FullName);
        if (FAILED(Status))
            return Status;
        Status = List.AddText(FullName.c_str());
        if (FAILED(Status) && Status != E_INVALIDARG)
            return Status;

        if (Status != E_INVALIDARG)
        {
            Status = ReadComputerName(ComputerNameDnsHostname, Host);
            if (FAILED(Status))
                return Status;
            Status = AddSuffixNames(Host, List);
            if (FAILED(Status))
                return Status;

            Status = StringCchPrintfW(LocalName, ARRAYSIZE(LocalName), L"%ls.local", Host.c_str());
            if (FAILED(Status))
                return Status;
            Status = List.AddText(LocalName);
            if (FAILED(Status) && Status != E_INVALIDARG)
                return Status;
        }

        return AddAddressNames(List);
    }
}

HRESULT
NcCreateHostNameFromString(
    _In_ HSTRING Text,
    _COM_Outptr_ wn::IHostName **HostName) noexcept
{
    rt::ComPtr<NcHostName> Created;
    HRESULT Status;

    if (!HostName)
        return E_POINTER;
    *HostName = nullptr;

    Created = rt::Make<NcHostName>();
    if (!Created)
        return E_OUTOFMEMORY;
    Status = Created->InitializeFromString(Text);
    if (FAILED(Status))
        return Status;
    *HostName = Created.Detach();
    return S_OK;
}

HRESULT
NcCreateHostNameFromAddress(
    _In_ const SOCKADDR *Address,
    _In_ ULONG Length,
    _In_ NET_IFINDEX Index,
    _COM_Outptr_ wn::IHostName **HostName) noexcept
{
    rt::ComPtr<NcHostName> Created;
    HRESULT Status;

    if (!HostName)
        return E_POINTER;
    *HostName = nullptr;

    Created = rt::Make<NcHostName>();
    if (!Created)
        return E_OUTOFMEMORY;
    Status = Created->InitializeFromAddress(Address, Length, Index);
    if (FAILED(Status))
        return Status;
    *HostName = Created.Detach();
    return S_OK;
}

HRESULT
NcCollectHostNames(
    _COM_Outptr_ wfc::IVectorView<wn::HostName *> **View) noexcept
{
    NameList List;
    HRESULT Status;

    if (!View)
        return E_POINTER;
    *View = nullptr;

    Status = BuildNameList(List);
    if (FAILED(Status))
        return Status;
    return NcMakeView<wn::HostName *>(std::move(List.Items()), View);
}
