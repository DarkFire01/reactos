/*
 * PROJECT:     ReactOS Application Activation Manager
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations of activationmanager.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winerror.h>
#include <objbase.h>
#include <shobjidl.h>
#include <appmodel.h>
#include <roapi.h>
#include <winstring.h>
/* roerrorapi.h has no C++ guard of its own */
extern "C" {
#include <roerrorapi.h>
}

#include <windows.foundation.h>
#include <windows.foundation.collections.h>
#include <windows.applicationmodel.activation.h>
#include <activationinterfaces.h>

#include <atomic>
#include <mutex>
#include <string>
#include <vector>

#include <rt/foundation.hpp>
#include <rt/object.hpp>
#include <rt/module.hpp>
#include <rt/collections.hpp>

namespace wf = ABI::Windows::Foundation;
namespace wfc = ABI::Windows::Foundation::Collections;
namespace waa = ABI::Windows::ApplicationModel::Activation;

/* ACTIVATEOPTIONS bits beyond the public ones */
enum : DWORD
{
    AmOptionPrelaunch = 0x02000000,
    AmOptionPrelaunchActivation = 0x01000000,
    AmOptionsAccepted = AO_DESIGNMODE | AO_NOERRORUI | AO_NOSPLASHSCREEN | AmOptionPrelaunch,
    AmOptionsDeveloperOnly = AO_DESIGNMODE | AO_NOSPLASHSCREEN,
    AmOptionsBackground = AmOptionPrelaunch | AmOptionPrelaunchActivation,
    AmOptionsNoActivationId = AO_DESIGNMODE | AmOptionPrelaunch
};

/* What Windows returns when an application has no registration for the contract asked for */
#define AM_E_NO_CONTRACT_REGISTRATION ((HRESULT)0x80270254L)

/*
 * Cloaked interfaces of the activated event args classes. The names are ours; the IIDs, method order
 * and parameters are Windows'.
 */
struct __declspec(uuid("99fc44e3-ce9a-4284-bf04-76331d1b1788")) __declspec(novtable) IActivatedArgsInitializer : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE Initialize(UINT64 UserContext, HSTRING ContractId, INT32 PreviousExecutionState, boolean Prelaunch,
                                                 boolean IsForeground, UINT64 ActivationId, GUID *ActivityId) = 0;
    virtual HRESULT STDMETHODCALLTYPE InitializeViewDependent(INT32 PreviousExecutionState, INT32 CurrentlyShownViewId, IInspectable *SplashScreen,
                                                              boolean IsHolographic) = 0;
};

struct __declspec(uuid("eb97821f-f2b3-4129-a736-1cbadda865e8")) __declspec(novtable) IActivatedArgsInternal : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_UserContext(UINT64 *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_UserContext(UINT64 Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsHolographic(boolean *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsForegroundActivation(boolean *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ActivationValueSetReference(IInspectable **Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_ActivationValueSetReference(IInspectable *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ActivationManagerId(UINT64 *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ActivationManagerActivityId(GUID *Value) = 0;
};

struct MultiviewProperties
{
    UINT64 ActivationId;
    boolean PolicyEnabled;
};

struct __declspec(uuid("7ca84d06-f54c-4ba8-bd6f-9abaf9380d51")) __declspec(novtable) IActivatedArgsMultiview : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_ActivationViewSwitcher(IInspectable **Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_ActivationViewSwitcher(IInspectable *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Properties(MultiviewProperties *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_Properties(const MultiviewProperties *Value) = 0;
};

/* combase marshals an object with this interface by value: the object writes itself to a PropertySet */
struct __declspec(uuid("2132b005-c604-4354-85bd-8f2e24181b0c")) __declspec(novtable) IPropertySetMarshal : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE MarshalObjectToPropertySet(wfc::IPropertySet *Set) = 0;
};

/* combase's standard proxy answers this with the process its server runs in */
struct __declspec(uuid("5524fe34-8da7-40a8-8165-e8b37a8b4a4b")) __declspec(novtable) IServerProcessQuery : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetServerProcessId(DWORD *ProcessId) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetServerProcessHandle(DWORD Access, BOOL Inherit, HANDLE *Process) = 0;
    virtual HRESULT STDMETHODCALLTYPE IsAppSilo(BOOL *AppSilo) = 0;
};

/* combase's view of an activatable class registration; only the attribute map is read */
struct __declspec(uuid("9bbcae23-3dd6-49c3-b63c-1c587e7a6a67")) __declspec(novtable) IClassRegistration : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_ActivatableClassId(HSTRING *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ActivationType(INT32 *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_RegistrationScope(INT32 *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_RegisteredTrustLevel(TrustLevel *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Attributes(wfc::IMapView<HSTRING, IInspectable *> **Value) = 0;
};

/* One registration of a contract in combase's extension catalog */
struct __declspec(uuid("905754d7-1cc5-404e-a9d4-c517bc35e88d")) __declspec(novtable) IExtensionEntry : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_ActivatableClassId(HSTRING *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ContractId(HSTRING *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_PackageId(HSTRING *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ExtensionId(HSTRING *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ActivatableClassRegistration(IClassRegistration **Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Vendor(HSTRING *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Icon(HSTRING *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_DisplayName(HSTRING *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Description(HSTRING *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_RegistrationScope(INT32 *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Attributes(wfc::IMapView<HSTRING, IInspectable *> **Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_OutOfProcActivationFlags(UINT32 *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_OutOfProcActivationFlags(UINT32 Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE Activate(IInspectable **Instance) = 0;
};

/* What an activation through an extension entry carries to the server launcher */
struct __declspec(uuid("533148e2-ee0a-4b06-8500-7fda28f92ae2")) __declspec(novtable) IExtensionLaunchContext : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE get_HostId(UINT64 *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_HostId(UINT64 Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_UserContext(UINT64 *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_UserContext(UINT64 Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ComponentProcessId(GUID *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_ComponentProcessId(GUID *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_RacActivationTokenId(UINT64 *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_RacActivationTokenId(UINT64 Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_LpacAttributes(BLOB **Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_LpacAttributes(BLOB *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ConsoleHandlesId(UINT64 *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_ConsoleHandlesId(UINT64 Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ActivationId(UINT64 *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_ActivationId(UINT64 Value) = 0;
};

/* An application of a registered package, resolved from its AUMID */
struct AmApplication
{
    std::wstring PackageFullName;
    std::wstring Praid;
    std::wstring TileId;
};

/* combase.65, exported by ordinal only on Windows */
typedef HRESULT (WINAPI *PFN_GET_EXTENSION_REGISTRATION)(HSTRING ContractId, HSTRING PackageId, HSTRING ClassId, IExtensionEntry **Registration);

#define AM_GET_EXTENSION_REGISTRATION_ORDINAL 65

/* The host id the system keeps for a single instance application, where it has a host activity store */
bool
AmApplicationHostId(
    _In_ const AmApplication &Application,
    _Out_ UINT64 *HostId);

/* How a lookup reports an AUMID it cannot use, which differs between the Launch and the other contracts */
enum class AmLookup
{
    Launch,
    File,
    Protocol
};

HRESULT
AmFindApplication(
    _In_ PCWSTR AppUserModelId,
    _In_ AmLookup Kind,
    _Out_ AmApplication &Application);

/* The text after the last '!' of an AUMID, or the whole AUMID when it has none */
std::wstring
AmTileIdFromAumid(
    _In_ PCWSTR AppUserModelId);

bool
AmIsDeveloperModeEnabled();

HRESULT
AmCreateLaunchArgs(
    _In_ HSTRING Arguments,
    _In_ HSTRING TileId,
    _Outptr_ IActivatedArgsInitializer **Args) noexcept;

IClassFactory *
AmManagerClassFactory() noexcept;

/* The service host component sihost starts as the activation broker manager */
inline constexpr CLSID CLSID_ActivationBrokerManager = { 0x3b17fd9c, 0xf7cf, 0x4736, { 0xaf, 0x6b, 0x61, 0x6c, 0x2d, 0x1e, 0xd8, 0x54 } };

IClassFactory *
AmBrokerManagerClassFactory() noexcept;
