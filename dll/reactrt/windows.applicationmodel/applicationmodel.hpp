/*
 * PROJECT:     ReactOS Windows.ApplicationModel
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations of windows.applicationmodel.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include <objbase.h>
#include <shobjidl.h>
#include <roapi.h>
#include <winstring.h>
#include <appmodel.h>

#include <windows.foundation.h>
#include <windows.foundation.collections.h>
#include <windows.storage.streams.h>
#include <windows.applicationmodel.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <rt/foundation.hpp>
#include <rt/object.hpp>
#include <rt/module.hpp>
#include <rt/async.hpp>

namespace wf = ABI::Windows::Foundation;
namespace wfc = ABI::Windows::Foundation::Collections;
namespace wam = ABI::Windows::ApplicationModel;
namespace ws = ABI::Windows::Storage;
namespace wss = ABI::Windows::Storage::Streams;
namespace wsy = ABI::Windows::System;

/* Resource set of a package as kernel.appcore hands it out */
typedef PVOID AM_RESOURCES_CONTEXT;

/* kernel.appcore exports the SDK headers here do not declare */
extern "C"
{
HRESULT
WINAPI
GetCurrentPackageInfo3(
    _In_ UINT32 flags,
    _In_ UINT32 packageInfoType,
    _Inout_ UINT32 *bufferLength,
    _Out_writes_bytes_opt_(*bufferLength) PVOID buffer,
    _Out_opt_ UINT32 *count);

LONG
WINAPI
GetCurrentPackageResourcesContext(
    _In_ UINT32 index,
    _In_ UINT32 reserved,
    _Out_ AM_RESOURCES_CONTEXT *context);

LONG
WINAPI
GetPackageResourcesProperty(
    _In_ AM_RESOURCES_CONTEXT context,
    _In_ UINT32 id,
    _Inout_ UINT32 *bufferSize,
    _Out_writes_bytes_opt_(*bufferSize) PVOID buffer,
    _Out_opt_ UINT32 *type);

LONG
WINAPI
GetStagedPackageOrigin(
    _In_ PCWSTR packageFullName,
    _Out_ PackageOrigin *origin);

LONG
WINAPI
GetPackageInstallTime(
    _In_ PCWSTR packageFullName,
    _Out_ UINT64 *installTime);
}

/* PACKAGE_INFO.flags bits naming the kind of a package */
constexpr UINT32 AmKindFlags = PACKAGE_PROPERTY_FRAMEWORK | PACKAGE_PROPERTY_RESOURCE | PACKAGE_PROPERTY_BUNDLE |
                               PACKAGE_PROPERTY_OPTIONAL;

/* Manifest strings, numbered as the package resource set numbers them */
enum class AmField : UINT32
{
    DisplayName = 1,
    PublisherDisplayName = 2,
    Description = 3,
    Logo = 4
};

/* The Properties element of AppxManifest.xml, as written */
struct AmManifestText
{
    std::wstring DisplayName;
    std::wstring PublisherDisplayName;
    std::wstring Description;
    std::wstring Logo;
};

/* Factories, one per activatable class */
HRESULT
AmCreateDesignModeFactory(
    _Outptr_ IActivationFactory **Factory) noexcept;

HRESULT
AmCreatePackageFactory(
    _Outptr_ IActivationFactory **Factory) noexcept;

/* A PackageId over the identity fields of Info */
HRESULT
AmCreatePackageId(
    _In_ const PACKAGE_INFO &Info,
    _Outptr_ wam::IPackageId **Id) noexcept;

/* Reads the Properties element of <Folder>\AppxManifest.xml */
HRESULT
AmReadManifestText(
    _In_ const std::wstring &Folder,
    _Out_ AmManifestText *Text) noexcept;

/* Turns an ms-resource reference of the package into its string; other text comes back as is */
std::wstring
AmResolveManifestString(
    _In_ const std::wstring &Value,
    _In_ std::wstring_view FullName,
    _In_ std::wstring_view Name);

/* The file a package relative logo path names, scale qualified when only such a file exists */
std::wstring
AmResolveLogoPath(
    _In_ const std::wstring &Folder,
    _In_ const std::wstring &Logo);

/* A StorageFolder over Path, made for the package FamilyName */
HRESULT
AmFolderFromPath(
    _In_ PCWSTR Path,
    _In_ PCWSTR FamilyName,
    _Outptr_result_maybenull_ ws::IStorageFolder **Folder) noexcept;
