/*
 * PROJECT:     ReactOS Shell Infrastructure Host
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations of sihost.exe
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <immersiveshell.hpp>

/*
 * The service host interfaces. IIDs, method order and parameters follow Windows 11 26100, where
 * Windows.Shell.ServiceHostBuilder.dll implements the host and the components live in their own DLLs.
 */

struct __declspec(uuid("df3315e4-a477-4cba-8512-78d9a61f95e8")) __declspec(novtable) IServiceHostCreationBehavior : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetMaximumServiceComponentCount(UINT *Count) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateServiceComponent(UINT Index, REFIID Iid, void **Component) = 0;
    virtual HRESULT STDMETHODCALLTYPE ShouldCreateServiceComponent(UINT Index, BOOL *Create) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetComponentName(UINT Index, PWSTR *Name) = 0;
};

struct __declspec(uuid("d0e26c73-b752-45bd-9ff0-bb1575abbd0b")) __declspec(novtable) IShellHostCreationBehavior : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE AddServiceComponents(UINT Count, const GUID *ClassIds) = 0;
    virtual HRESULT STDMETHODCALLTYPE RemoveServiceComponents(UINT Count, const GUID *ClassIds) = 0;
};

struct __declspec(uuid("f46a5dae-b6be-4b6c-b2c5-16010775457c")) __declspec(novtable) IServiceHostController : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Start(REFCLSID HostClass, REFCLSID BrokerClass, REFCLSID LpacBrokerClass) = 0;
    virtual HRESULT STDMETHODCALLTYPE Stop() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetCreationBehavior(IServiceHostCreationBehavior *Behavior) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetCOMServerRegistrationType(UINT Type) = 0;
};

struct __declspec(uuid("0f4accb1-d8f9-4011-ba37-2557925a78cf")) __declspec(novtable) IServiceHostBrokerProvider : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetBroker(REFGUID Service, REFIID Iid, void **Broker) = 0;
};

struct __declspec(uuid("086149f2-06af-4e35-8641-e89f2d6fcb56")) __declspec(novtable) IServiceHostLPACBrokerProvider : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetLPACBroker(REFGUID Service, REFIID Iid, void **Broker) = 0;
};

struct __declspec(uuid("7b1387ab-7be4-4e84-b334-6c0da1ae7476")) __declspec(novtable) IServiceHostBrokerRegistrar : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE RegisterBrokerProvider(IServiceHostBrokerProvider *Provider) = 0;
    virtual HRESULT STDMETHODCALLTYPE UnregisterBrokerProvider(IServiceHostBrokerProvider *Provider) = 0;
};

struct __declspec(uuid("6869ea47-a2fd-44cc-b869-373a92b644db")) __declspec(novtable) IServiceHostPrivate : IUnknown
{
    virtual GUID STDMETHODCALLTYPE GetServiceHostBrokerClsId() = 0;
    virtual GUID STDMETHODCALLTYPE GetServiceHostLPACBrokerClsId() = 0;
    virtual DWORD STDMETHODCALLTYPE GetDesiredCLSCTXForServiceHostBrokerComponent() = 0;
};

struct __declspec(uuid("a4b478cf-3ccf-4df0-a436-4b3b1474998b")) __declspec(novtable) IServiceHostComponent : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE PublishServices(IServiceProvider *Host, IProfferService *Proffer) = 0;
    virtual HRESULT STDMETHODCALLTYPE SubscribeToServices(IServiceProvider *Host, IServiceHostBrokerRegistrar *Registrar) = 0;
    virtual HRESULT STDMETHODCALLTYPE PerformDelayedInitialization() = 0;
    virtual HRESULT STDMETHODCALLTYPE UnsubscribeFromServices(IServiceProvider *Host, IServiceHostBrokerRegistrar *Registrar) = 0;
    virtual HRESULT STDMETHODCALLTYPE ShutdownServices(IProfferService *Proffer) = 0;
};

/* What desktopshellext.dll's CLSID_ShellHostExtensions hands out */
struct __declspec(uuid("dcd3f904-d1c3-4ed9-ad94-4b654c31d79a")) __declspec(novtable) IShellHostExtensions : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE PreInitialize(IShellHostCreationBehavior *Behavior) = 0;
    virtual HRESULT STDMETHODCALLTYPE PostInitialize() = 0;
    virtual HRESULT STDMETHODCALLTYPE PreShutdown() = 0;
    virtual HRESULT STDMETHODCALLTYPE PostShutdown() = 0;
};

/* Class ids */
inline constexpr GUID CLSID_ShellServiceHost = { 0x6b3b8d23, 0xfa8d, 0x40b9, { 0x8d, 0xbd, 0xb9, 0x50, 0x33, 0x3e, 0x2c, 0x52 } };
inline constexpr GUID CLSID_ShellServiceHostBrokerProvider = { 0x3480a401, 0xbde9, 0x4407, { 0xbc, 0x02, 0x79, 0x8a, 0x86, 0x6a, 0xc0, 0x51 } };
inline constexpr GUID CLSID_ServiceHostController = { 0x5fafd868, 0xe3a3, 0x42ac, { 0x96, 0x9d, 0xb6, 0x9b, 0xbe, 0x9a, 0x40, 0x0c } };
inline constexpr GUID CLSID_ShellHostExtensions = { 0x8580ca99, 0x925d, 0x4537, { 0x95, 0x9b, 0xb7, 0xc9, 0xea, 0x45, 0xfc, 0x01 } };
inline constexpr GUID CLSID_ServiceHostBrokerComponent = { 0xaed5b1aa, 0xcb76, 0x41a7, { 0xb5, 0x34, 0xf9, 0x9d, 0x4d, 0x69, 0x76, 0xf2 } };
inline constexpr GUID CLSID_NavigationServerComponent = { 0xe21530ba, 0xf4d7, 0x4470, { 0x9d, 0x78, 0x44, 0x94, 0x89, 0xda, 0x3a, 0x96 } };
inline constexpr GUID CLSID_WindowManagementComponent = { 0xf557fea8, 0x0f82, 0x4db5, { 0x8d, 0x73, 0x88, 0x02, 0x89, 0x25, 0xf0, 0xa1 } };
inline constexpr GUID CLSID_ImmersiveShellApiForwarder = { 0x50df0709, 0x2d0c, 0x4363, { 0x9e, 0xea, 0x75, 0x02, 0x2d, 0xc9, 0x0d, 0xee } };
inline constexpr GUID CLSID_ImmersiveShellBroker = { 0x228826af, 0x02e1, 0x4226, { 0xa9, 0xe0, 0x99, 0xa8, 0x55, 0xe4, 0x55, 0xa6 } };
inline constexpr GUID CLSID_AgileImmersiveShellBroker = { 0x59614133, 0xbfb4, 0x4906, { 0x90, 0xaf, 0xc4, 0x4f, 0x15, 0x16, 0x7f, 0x1a } };

/* Service ids */
inline constexpr GUID SID_NavigationMessageSession = { 0xf0bf63d6, 0x4d83, 0x40b3, { 0x97, 0x64, 0x31, 0xc1, 0xe0, 0x97, 0x7a, 0x64 } };
inline constexpr GUID SID_ComponentUIBroker = { 0x75756d53, 0x1833, 0x49f4, { 0x8d, 0x3d, 0x36, 0x67, 0xe7, 0xcd, 0x88, 0xdc } };

/* What the host returns once a component failed the same way twice */
inline constexpr HRESULT SihStartupStopped = static_cast<HRESULT>(0x8027FFFFL);

/* SetCOMServerRegistrationType values */
inline constexpr UINT SihRegisterLocalServer = 0;
inline constexpr UINT SihRegisterInProcServer = 1;

/* REGCLS_AGILE, which the ReactOS headers do not have yet */
inline constexpr DWORD SihRegisterAgile = 0x10;

namespace si
{
    /* Runs work in the process MTA and waits for it */
    HRESULT
    WINAPI
    RunInMta(
        _In_ const std::function<HRESULT()> &Work);

    /* The process that made the current COM call, or this process outside of one */
    HRESULT
    WINAPI
    GetCallingProcessId(
        _Out_ DWORD *ProcessId);

    HRESULT
    WINAPI
    CreateServiceHostController(
        _In_ REFIID Iid,
        _Outptr_ void **Controller);

    HRESULT
    WINAPI
    CreateShellCreationBehavior(
        _In_ REFIID Iid,
        _Outptr_ void **Behavior);

    HRESULT
    WINAPI
    CreateBrokerComponent(
        _In_ REFIID Iid,
        _Outptr_ void **Component);

    HRESULT
    WINAPI
    CreateNavigationServerComponent(
        _In_ REFIID Iid,
        _Outptr_ void **Component);

    HRESULT
    WINAPI
    CreateWindowManagementComponent(
        _In_ REFIID Iid,
        _Outptr_ void **Component);

    HRESULT
    WINAPI
    CreateApiForwarder(
        _In_ REFIID Iid,
        _Outptr_ void **Component);

    /* Whether the CoreUI server the navigation server runs is present */
    bool
    NavigationServerAvailable() noexcept;

    /* In-process class registrations for the components built into sihost */
    HRESULT
    RegisterBuiltInComponents() noexcept;

    VOID
    RevokeBuiltInComponents() noexcept;

    /* Whether a class is built into sihost */
    bool
    IsBuiltInComponent(
        _In_ REFCLSID ClassId) noexcept;

    HRESULT
    WINAPI
    RegisterApiForwarder(
        _Out_ DWORD *Cookie);
}
