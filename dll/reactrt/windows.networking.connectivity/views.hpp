/*
 * PROJECT:     ReactOS Windows.Networking.Connectivity
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Read only lists handed out by the connectivity classes
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include "connectivity.hpp"
#include <rt/abi.hpp>

/* Text of the element type in a list's runtime class name */
template <class T>
struct NcElementName;

#define NC_ELEMENT_NAME(Type, Text) \
    template <> \
    struct NcElementName<Type> \
    { \
        static constexpr const wchar_t *View = L"Windows.Foundation.Collections.IVectorView`1<" Text L">"; \
        static constexpr const wchar_t *Iterator = L"Windows.Foundation.Collections.IIterator`1<" Text L">"; \
    };

NC_ELEMENT_NAME(HSTRING, L"String")
NC_ELEMENT_NAME(wf::Uri *, L"Windows.Foundation.Uri")
NC_ELEMENT_NAME(wn::HostName *, L"Windows.Networking.HostName")
NC_ELEMENT_NAME(wn::EndpointPair *, L"Windows.Networking.EndpointPair")
NC_ELEMENT_NAME(wnc::ConnectionProfile *, L"Windows.Networking.Connectivity.ConnectionProfile")
NC_ELEMENT_NAME(wnc::LanIdentifier *, L"Windows.Networking.Connectivity.LanIdentifier")
NC_ELEMENT_NAME(wnc::NetworkUsage *, L"Windows.Networking.Connectivity.NetworkUsage")
NC_ELEMENT_NAME(wnc::ConnectivityInterval *, L"Windows.Networking.Connectivity.ConnectivityInterval")
NC_ELEMENT_NAME(wnc::AttributedNetworkUsage *, L"Windows.Networking.Connectivity.AttributedNetworkUsage")
NC_ELEMENT_NAME(wnc::ProviderNetworkUsage *, L"Windows.Networking.Connectivity.ProviderNetworkUsage")

#undef NC_ELEMENT_NAME

/* The ABI type a list of T hands out, and how the list keeps it */
template <class T>
using NcAbiOf = typename wf::Internal::GetAbiType<typename wfc::IVectorView<T>::T_complex>::type;

template <class T>
using NcItems = std::vector<typename rt::Abi<NcAbiOf<T>>::Storage>;

/* A position at or past the end is out of bounds even for GetMany */
template <class T>
HRESULT
NcCopyItems(
    _In_ const NcItems<T> &Items,
    _In_ UINT32 Start,
    _In_ UINT32 Capacity,
    _Out_writes_to_(Capacity, *Actual) NcAbiOf<T> *Out,
    _Out_ UINT32 *Actual) noexcept
{
    if (!Actual || (Capacity && !Out))
        return E_POINTER;
    *Actual = 0;
    if (Start >= Items.size())
        return E_BOUNDS;

    for (UINT32 Index = Start; Index < Items.size() && *Actual < Capacity; Index++)
    {
        const HRESULT Status = rt::Abi<NcAbiOf<T>>::CopyOut(Items[Index], &Out[*Actual]);
        if (FAILED(Status))
            return Status;
        (*Actual)++;
    }
    return S_OK;
}

template <class T>
class NcIterator final : public rt::Object<NcIterator<T>, wfc::IIterator<T>>
{
public:
    static const wchar_t *ClassName() { return NcElementName<T>::Iterator; }

    static std::span<const IID>
    IidList()
    {
        static const IID List[] = { __uuidof(wfc::IIterator<T>), __uuidof(IWeakReferenceSource) };
        return List;
    }

    explicit NcIterator(
        std::shared_ptr<const NcItems<T>> Items) noexcept : m_Items(std::move(Items))
    {
    }

    STDMETHODIMP
    get_Current(
        _Out_ NcAbiOf<T> *Current) override
    {
        if (!Current)
            return E_POINTER;
        if (m_Index >= m_Items->size())
        {
            *Current = {};
            return E_BOUNDS;
        }
        return rt::Abi<NcAbiOf<T>>::CopyOut((*m_Items)[m_Index], Current);
    }

    STDMETHODIMP
    get_HasCurrent(
        _Out_ boolean *Value) override
    {
        if (!Value)
            return E_POINTER;
        *Value = m_Index < m_Items->size();
        return S_OK;
    }

    STDMETHODIMP
    MoveNext(
        _Out_ boolean *Value) override
    {
        if (!Value)
            return E_POINTER;
        if (m_Index < m_Items->size())
            m_Index++;
        *Value = m_Index < m_Items->size();
        return S_OK;
    }

    STDMETHODIMP
    GetMany(
        _In_ UINT32 Capacity,
        _Out_writes_to_(Capacity, *Actual) NcAbiOf<T> *Items,
        _Out_ UINT32 *Actual) override
    {
        return NcCopyItems<T>(*m_Items, m_Index, Capacity, Items, Actual);
    }

private:
    std::shared_ptr<const NcItems<T>> m_Items;
    UINT32 m_Index = 0;
};

template <class T>
class NcView final : public rt::Object<NcView<T>, wfc::IIterable<T>, wfc::IVectorView<T>>
{
public:
    static const wchar_t *ClassName() { return NcElementName<T>::View; }

    static std::span<const IID>
    IidList()
    {
        static const IID List[] = { __uuidof(wfc::IIterable<T>), __uuidof(IWeakReferenceSource), __uuidof(wfc::IVectorView<T>) };
        return List;
    }

    explicit NcView(
        std::shared_ptr<const NcItems<T>> Items) noexcept : m_Items(std::move(Items))
    {
    }

    STDMETHODIMP
    First(
        _COM_Outptr_ wfc::IIterator<T> **Iterator) override
    {
        return rt::MakeAs<wfc::IIterator<T>>(new (std::nothrow) NcIterator<T>(m_Items), Iterator);
    }

    STDMETHODIMP
    GetAt(
        _In_ UINT32 Index,
        _Out_ NcAbiOf<T> *Item) override
    {
        if (!Item)
            return E_POINTER;
        if (Index >= m_Items->size())
        {
            *Item = {};
            return E_BOUNDS;
        }
        return rt::Abi<NcAbiOf<T>>::CopyOut((*m_Items)[Index], Item);
    }

    STDMETHODIMP
    get_Size(
        _Out_ UINT32 *Size) override
    {
        if (!Size)
            return E_POINTER;
        *Size = static_cast<UINT32>(m_Items->size());
        return S_OK;
    }

    /* Strings compare by text; objects and numbers by value */
    STDMETHODIMP
    IndexOf(
        _In_opt_ NcAbiOf<T> Value,
        _Out_ UINT32 *Index,
        _Out_ boolean *Found) override
    {
        if (!Index || !Found)
            return E_POINTER;
        *Index = 0;
        *Found = FALSE;
        for (size_t Position = 0; Position < m_Items->size(); Position++)
        {
            const auto &Slot = (*m_Items)[Position];
            bool Same;

            if constexpr (std::is_same_v<NcAbiOf<T>, HSTRING>)
            {
                INT32 Order = 1;
                Same = SUCCEEDED(WindowsCompareStringOrdinal(Slot.Get(), Value, &Order)) && Order == 0;
            }
            else
            {
                Same = rt::Abi<NcAbiOf<T>>::Borrow(Slot) == Value;
            }

            if (Same)
            {
                *Index = static_cast<UINT32>(Position);
                *Found = TRUE;
                break;
            }
        }
        return S_OK;
    }

    STDMETHODIMP
    GetMany(
        _In_ UINT32 Start,
        _In_ UINT32 Capacity,
        _Out_writes_to_(Capacity, *Actual) NcAbiOf<T> *Items,
        _Out_ UINT32 *Actual) override
    {
        return NcCopyItems<T>(*m_Items, Start, Capacity, Items, Actual);
    }

private:
    std::shared_ptr<const NcItems<T>> m_Items;
};

template <class T>
HRESULT
NcMakeView(
    _In_ NcItems<T> Items,
    _COM_Outptr_ wfc::IVectorView<T> **View) noexcept
{
    if (!View)
        return E_POINTER;
    *View = nullptr;
    try
    {
        auto Shared = std::make_shared<const NcItems<T>>(std::move(Items));
        return rt::MakeAs<wfc::IVectorView<T>>(new (std::nothrow) NcView<T>(std::move(Shared)), View);
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
}

/* Builds an operation that is already complete with Value */
template <class Interface, class Result>
HRESULT
NcCompletedOperation(
    _In_ Result Value,
    _COM_Outptr_ Interface **Operation) noexcept
{
    using Request = rt::AsyncOperation<Interface>;

    if (!Operation)
        return E_POINTER;
    *Operation = nullptr;

    rt::ComPtr<Request> Created = rt::Make<Request>();
    if (!Created)
        return E_OUTOFMEMORY;
    Created->Complete(Value);
    *Operation = Created.Detach();
    return S_OK;
}

/* Builds an operation that has already failed with Error */
template <class Interface>
HRESULT
NcFailedOperation(
    _In_ HRESULT Error,
    _COM_Outptr_ Interface **Operation) noexcept
{
    using Request = rt::AsyncOperation<Interface>;

    if (!Operation)
        return E_POINTER;
    *Operation = nullptr;

    rt::ComPtr<Request> Created = rt::Make<Request>();
    if (!Created)
        return E_OUTOFMEMORY;
    Created->Fail(Error);
    *Operation = Created.Detach();
    return S_OK;
}

/* An operation already complete with an empty list of T */
template <class T>
HRESULT
NcCompletedEmptyList(
    _COM_Outptr_ wf::IAsyncOperation<wfc::IVectorView<T> *> **Operation) noexcept
{
    rt::ComPtr<wfc::IVectorView<T>> Empty;
    HRESULT Status;

    if (!Operation)
        return E_POINTER;
    *Operation = nullptr;
    Status = NcMakeView<T>({}, Empty.Put());
    if (FAILED(Status))
        return Status;
    return NcCompletedOperation(Empty.Get(), Operation);
}

/* Runtime class names of the operations this module hands out */
#define NC_OPERATION_NAME(Type, Text) \
    template <> \
    struct rt::InterfaceName<wf::IAsyncOperation<Type>> \
    { \
        static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<" Text L">"; \
    };

#define NC_LIST_PREFIX L"Windows.Foundation.Collections.IVectorView`1<Windows.Networking.Connectivity."

NC_OPERATION_NAME(wnc::ConnectionProfile *, L"Windows.Networking.Connectivity.ConnectionProfile")
NC_OPERATION_NAME(wnc::ConnectionProfileDeleteStatus, L"Windows.Networking.Connectivity.ConnectionProfileDeleteStatus")
NC_OPERATION_NAME(wnc::ProxyConfiguration *, L"Windows.Networking.Connectivity.ProxyConfiguration")
NC_OPERATION_NAME(wfc::IVectorView<wnc::ConnectionProfile *> *, NC_LIST_PREFIX L"ConnectionProfile>")
NC_OPERATION_NAME(wfc::IVectorView<wnc::NetworkUsage *> *, NC_LIST_PREFIX L"NetworkUsage>")
NC_OPERATION_NAME(wfc::IVectorView<wnc::ConnectivityInterval *> *, NC_LIST_PREFIX L"ConnectivityInterval>")
NC_OPERATION_NAME(wfc::IVectorView<wnc::AttributedNetworkUsage *> *, NC_LIST_PREFIX L"AttributedNetworkUsage>")
NC_OPERATION_NAME(wfc::IVectorView<wnc::ProviderNetworkUsage *> *, NC_LIST_PREFIX L"ProviderNetworkUsage>")

#undef NC_LIST_PREFIX
#undef NC_OPERATION_NAME
