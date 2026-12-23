/*
 * PROJECT:     ReactOS Immersive Shell Service Provider
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     The immersive shell object and its class object
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "serviceprovider.hpp"

STDMETHODIMP
ImmersiveShell::QueryService(
    REFGUID Service,
    REFIID Iid,
    void **Result)
{
    rt::ComPtr<IAgileReference> Reference;
    rt::ComPtr<IServiceProvider> Provider;
    HRESULT Status;

    if (!Result)
        return E_POINTER;
    *Result = nullptr;

    if (IsEqualGUID(Service, IID_IProfferService))
        return QueryInterface(Iid, Result);

    if (IsEqualGUID(Service, __uuidof(IImmersiveShellCreationBehavior)))
    {
        std::shared_lock Lock(m_Lock);
        if (m_Behavior)
            return m_Behavior->QueryInterface(Iid, Result);
    }

    {
        std::shared_lock Lock(m_Lock);
        for (Offer &Item : m_Offers)
        {
            if (!IsEqualGUID(Item.Service, Service))
                continue;
            Reference = Item.Provider;
            InterlockedIncrement(reinterpret_cast<volatile LONG *>(&Item.Lookups));
            break;
        }
    }
    if (!Reference)
        return E_NOTIMPL;

    Status = Reference->Resolve(IID_IServiceProvider, Provider.PutVoid());
    if (FAILED(Status))
        return Status;
    return Provider->QueryService(Service, Iid, Result);
}

STDMETHODIMP
ImmersiveShell::ProfferService(
    REFGUID Service,
    IServiceProvider *Provider,
    DWORD *Cookie)
{
    rt::ComPtr<IAgileReference> Reference;
    HRESULT Status;

    if (!Cookie)
        return E_POINTER;
    *Cookie = 0;
    if (!Provider)
        return E_INVALIDARG;

    Status = RoGetAgileReference(AGILEREFERENCE_DEFAULT, IID_IServiceProvider, Provider, Reference.Put());
    if (FAILED(Status))
        return Status;

    std::unique_lock Lock(m_Lock);
    try
    {
        m_Offers.push_back({ Service, m_NextCookie, std::move(Reference), 0 });
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
    *Cookie = m_NextCookie++;
    return S_OK;
}

STDMETHODIMP
ImmersiveShell::RevokeService(
    DWORD Cookie)
{
    rt::ComPtr<IAgileReference> Removed;

    {
        std::unique_lock Lock(m_Lock);
        auto Found = std::find_if(m_Offers.begin(), m_Offers.end(), [Cookie](const Offer &Item) { return Item.Cookie == Cookie; });
        if (Found == m_Offers.end())
            return E_INVALIDARG;
        Removed = std::move(Found->Provider);
        m_Offers.erase(Found);
    }
    return S_OK;
}

STDMETHODIMP
ImmersiveShell::GetServiceIds(
    ULONG *Count,
    GUID **Services)
{
    if (!Count || !Services)
        return E_POINTER;
    *Count = 0;
    *Services = nullptr;

    std::shared_lock Lock(m_Lock);
    GUID *List = static_cast<GUID *>(CoTaskMemAlloc((m_Offers.empty() ? 1 : m_Offers.size()) * sizeof(*List)));
    if (!List)
        return E_OUTOFMEMORY;
    for (size_t Index = 0; Index < m_Offers.size(); Index++)
        List[Index] = m_Offers[Index].Service;
    *Services = List;
    *Count = static_cast<ULONG>(m_Offers.size());
    return S_OK;
}

void
ImmersiveShell::SetBehavior(
    _In_opt_ IImmersiveShellCreationBehavior *Behavior) noexcept
{
    std::unique_lock Lock(m_Lock);
    m_Behavior = Behavior;
}

ShellClassObject::ShellClassObject(
    _In_ ImmersiveShell *Shell) noexcept : m_Shell(Shell)
{
}

STDMETHODIMP
ShellClassObject::CreateInstance(
    IUnknown *Outer,
    REFIID Iid,
    void **Result)
{
    if (!Result)
        return E_POINTER;
    *Result = nullptr;
    if (Outer)
        return CLASS_E_NOAGGREGATION;
    return m_Shell->QueryInterface(Iid, Result);
}

STDMETHODIMP
ShellClassObject::LockServer(
    BOOL Lock)
{
    UNREFERENCED_PARAMETER(Lock);
    return S_OK;
}

QueueServiceProvider::QueueServiceProvider(
    _In_ IUnknown *Queue) noexcept : m_Queue(Queue)
{
}

STDMETHODIMP
QueueServiceProvider::QueryService(
    REFGUID Service,
    REFIID Iid,
    void **Result)
{
    if (!Result)
        return E_POINTER;
    *Result = nullptr;
    if (!IsEqualGUID(Service, SID_ShellDispatcherQueue))
        return E_NOINTERFACE;
    return QueryInterface(Iid, Result);
}

STDMETHODIMP
QueueServiceProvider::GetDispatcherQueue(
    IUnknown **Queue)
{
    if (!Queue)
        return E_POINTER;
    return m_Queue.CopyTo(Queue);
}
