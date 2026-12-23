/*
 * PROJECT:     ReactOS AppModel Deployment
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Registration of loose package layouts, shared by appxreg and the package manager
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <appmodel.h>

#include <string>
#include <vector>

/* Package types as the StateRepository cache stores them */
#define AX_TYPE_MAIN            0x01
#define AX_TYPE_FRAMEWORK       0x02
#define AX_TYPE_RESOURCE        0x04

/* ActivatableClassId\<class>\ActivationType */
#define AX_ACTIVATION_IN_PROCESS        0
#define AX_ACTIVATION_OUT_OF_PROCESS    1

/* Server\<server>\IdentityType */
#define AX_IDENTITY_ACTIVATOR   0
#define AX_IDENTITY_PACKAGE     2

/* One ActivatableClass of an inProcessServer or outOfProcessServer extension */
struct AxClass
{
    std::wstring Id;
    DWORD Threading = 0;
};

/* An inProcessServer or outOfProcessServer extension */
struct AxServer
{
    bool OutOfProcess = false;
    std::wstring Name;
    std::wstring Path;
    DWORD Instancing = 0;
    DWORD IdentityType = AX_IDENTITY_ACTIVATOR;
    std::vector<AxClass> Classes;
};

/* One alias of a windows.appExecutionAlias extension; Executable is the extension's override */
struct AxAlias
{
    std::wstring Name;
    std::wstring Executable;
};

struct AxApplication
{
    std::wstring Id;
    std::wstring Executable;
    std::wstring EntryPoint;
    std::wstring StartPage;
    std::wstring DisplayName;
    std::wstring Description;
    std::wstring Square150x150Logo;
    std::wstring RuntimeBehavior;
    bool SupportsMultipleInstances = false;
    std::vector<AxServer> Servers;
    std::vector<AxAlias> Aliases;
};

struct AxDependency
{
    std::wstring Name;
    std::wstring Publisher;
    UINT64 MinVersion = 0;
};

struct AxDeviceFamily
{
    std::wstring Name;
    UINT64 MinVersion = 0;
    UINT64 MaxVersionTested = 0;
};

/* Capability kinds; the first four are the APPX_CAPABILITY_CLASS_TYPE bits of the manifest schema */
#define AX_CAPABILITY_GENERAL       0x01
#define AX_CAPABILITY_RESTRICTED    0x02
#define AX_CAPABILITY_WINDOWS       0x04
#define AX_CAPABILITY_CUSTOM        0x08
#define AX_CAPABILITY_DEVICE        0x10

struct AxCapability
{
    std::wstring Name;
    DWORD Kind = AX_CAPABILITY_GENERAL;
};

/* AxRegisterPackage options */
#define AX_REGISTER_NO_DEVELOPMENT_MODE 0x00000001
#define AX_REGISTER_INSTALLED           0x00000002

/* AxInstallPackage results */
#define AX_INSTALL_SIGNATURE_UNCHECKED  0x00000001

/* What registration needs from AppxManifest.xml */
struct AxManifest
{
    std::wstring Folder;
    std::wstring Name;
    std::wstring Publisher;
    std::wstring ResourceId;
    UINT64 Version = 0;
    UINT32 Architecture = PROCESSOR_ARCHITECTURE_NEUTRAL;
    DWORD Type = AX_TYPE_MAIN;
    std::wstring DisplayName;
    std::wstring PublisherDisplayName;
    std::wstring Logo;
    std::vector<AxDeviceFamily> DeviceFamilies;
    std::vector<AxDependency> Dependencies;
    std::vector<AxApplication> Applications;
    std::vector<AxServer> Servers;
    std::vector<AxCapability> Capabilities;

    /* Derived from the identity */
    std::wstring FullName;
    std::wstring FamilyName;
};

/*
 * Where registration writes. By default the real locations; a test root puts the HKLM part under
 * <root>\HKLM, the HKCU part under <root>\HKCU and the package data folders under a folder of choice,
 * with installed packages in its WindowsApps subfolder.
 */
class AxRoots
{
public:
    AxRoots() = default;
    AxRoots(const AxRoots &) = delete;
    AxRoots &operator=(const AxRoots &) = delete;
    ~AxRoots();

    HRESULT
    Open(
        _In_opt_ PCWSTR RegistryRoot,
        _In_opt_ PCWSTR FolderRoot);

    HKEY Machine() const { return m_Machine; }
    HKEY User() const { return m_User; }
    const std::wstring &LocalAppData() const { return m_LocalAppData; }
    const std::wstring &PackageRoot() const { return m_PackageRoot; }
    bool TestFolders() const { return m_TestFolders; }
    PSID UserSid() const { return (PSID)m_UserSid.data(); }

private:
    HKEY m_Machine = HKEY_LOCAL_MACHINE;
    HKEY m_User = HKEY_CURRENT_USER;
    bool m_Owned = false;
    bool m_TestFolders = false;
    std::wstring m_LocalAppData;
    std::wstring m_PackageRoot;
    std::vector<BYTE> m_UserSid;
};

/* Developer mode as the Settings app turns it on */
bool
AxIsDeveloperModeEnabled();

/* Reads and validates <Folder>\AppxManifest.xml; Error explains a failure */
HRESULT
AxLoadManifest(
    _In_ PCWSTR Folder,
    _Out_ AxManifest &Manifest,
    _Out_ std::wstring &Error);

/*
 * Registers the loose layout in Folder for the current user, in development mode unless
 * AX_REGISTER_NO_DEVELOPMENT_MODE is given (Add-AppxPackage -DisableDevelopmentMode).
 * AX_REGISTER_INSTALLED registers a folder AxInstallPackage unpacked, never in development mode.
 */
HRESULT
AxRegisterPackage(
    _In_ const AxRoots &Roots,
    _In_ PCWSTR Folder,
    _In_opt_ PCWSTR ExternalLocation,
    _In_ DWORD Options,
    _Out_ std::wstring &FullName,
    _Out_ std::wstring &Error);

/*
 * Installs a .msix or .appx file for the current user: unpacks it into the package root, checks every
 * file against AppxBlockMap.xml and registers the result as an installed package. A bundle installs
 * the application package that best fits this machine.
 */
HRESULT
AxInstallPackage(
    _In_ const AxRoots &Roots,
    _In_ PCWSTR PackageFile,
    _Out_ std::wstring &FullName,
    _Out_ PDWORD Result,
    _Out_ std::wstring &Error);

/* Removes the registration of FullName for the current user, and its files once no one has it */
HRESULT
AxUnregisterPackage(
    _In_ const AxRoots &Roots,
    _In_ PCWSTR FullName,
    _Out_ std::wstring &Error);

/* Full names of the packages registered for the current user */
HRESULT
AxListPackages(
    _In_ const AxRoots &Roots,
    _Out_ std::vector<std::wstring> &FullNames);
