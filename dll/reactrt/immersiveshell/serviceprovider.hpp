/*
 * PROJECT:     ReactOS Immersive Shell Service Provider
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations of windows.immersiveshell.serviceprovider.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <immersiveshell.hpp>
#include <windows.system.h>

namespace wsys = ABI::Windows::System;

/* What CreateDispatcherQueueController takes, as the Windows SDK declares it */
enum DISPATCHERQUEUE_THREAD_APARTMENTTYPE
{
    DQTAT_COM_NONE = 0,
    DQTAT_COM_ASTA = 1,
    DQTAT_COM_STA = 2
};

enum DISPATCHERQUEUE_THREAD_TYPE
{
    DQTYPE_THREAD_DEDICATED = 1,
    DQTYPE_THREAD_CURRENT = 2
};

struct DispatcherQueueOptions
{
    DWORD dwSize;
    DISPATCHERQUEUE_THREAD_TYPE threadType;
    DISPATCHERQUEUE_THREAD_APARTMENTTYPE apartmentType;
};

extern "C"
HRESULT
WINAPI
CreateDispatcherQueueController(
    _In_ DispatcherQueueOptions Options,
    _Outptr_ wsys::IDispatcherQueueController **Controller);

/* The object CLSID_ImmersiveShell hands out: the proffer table every shell service lives in */
class ImmersiveShell final : public ish::Object<ImmersiveShell, IServiceProvider, IProfferService, IGetServiceIds>
{
public:
    STDMETHODIMP
    QueryService(
        REFGUID Service,
        REFIID Iid,
        void **Result) override;

    STDMETHODIMP
    ProfferService(
        REFGUID Service,
        IServiceProvider *Provider,
        DWORD *Cookie) override;

    STDMETHODIMP
    RevokeService(
        DWORD Cookie) override;

    STDMETHODIMP
    GetServiceIds(
        ULONG *Count,
        GUID **Services) override;

    void
    SetBehavior(
        _In_opt_ IImmersiveShellCreationBehavior *Behavior) noexcept;

private:
    struct Offer
    {
        GUID Service;
        DWORD Cookie;
        rt::ComPtr<IAgileReference> Provider;
        ULONG Lookups;
    };

    std::shared_mutex m_Lock;
    std::vector<Offer> m_Offers;
    DWORD m_NextCookie = 0;
    rt::ComPtr<IImmersiveShellCreationBehavior> m_Behavior;
};

/* The class object registered for CLSID_ImmersiveShell while the shell runs */
class ShellClassObject final : public ish::Object<ShellClassObject, IClassFactory>
{
public:
    explicit ShellClassObject(
        _In_ ImmersiveShell *Shell) noexcept;

    STDMETHODIMP
    CreateInstance(
        IUnknown *Outer,
        REFIID Iid,
        void **Result) override;

    STDMETHODIMP
    LockServer(
        BOOL Lock) override;

private:
    rt::ComPtr<ImmersiveShell> m_Shell;
};

/* Offers the shell thread's DispatcherQueue as a service */
class QueueServiceProvider final : public ish::Object<QueueServiceProvider, IServiceProvider, IImmersiveShellDispatcherQueue>
{
public:
    explicit QueueServiceProvider(
        _In_ IUnknown *Queue) noexcept;

    STDMETHODIMP
    QueryService(
        REFGUID Service,
        REFIID Iid,
        void **Result) override;

    STDMETHODIMP
    GetDispatcherQueue(
        IUnknown **Queue) override;

private:
    rt::ComPtr<IUnknown> m_Queue;
};

HRESULT
CreateShellController(
    _In_ REFIID Iid,
    _Outptr_ void **Result) noexcept;
