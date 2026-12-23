/*
 * PROJECT:     ReactOS Windows System Launcher
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations of Windows.System.Launcher.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include <winuser.h>
#include <objbase.h>
#include <roapi.h>
#include <roerrorapi.h>
#include <winstring.h>

#include <windows.foundation.h>
#include <windows.foundation.collections.h>
#include <windows.storage.streams.h>
#include <windows.system.h>

#include <string>
#include <vector>

#include <rt/foundation.hpp>
#include <rt/object.hpp>
#include <rt/module.hpp>
#include <rt/async.hpp>

#include "resource.h"

namespace wf = ABI::Windows::Foundation;
namespace wfc = ABI::Windows::Foundation::Collections;
namespace ws = ABI::Windows::Storage;
namespace wsys = ABI::Windows::System;

struct __declspec(uuid("3e68d4bd-7135-4d10-8018-9fb6d9f33fa1")) __declspec(novtable) IInitializeWithWindow : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Initialize(HWND Window) = 0;
};

namespace ABI::Windows::ApplicationModel
{
    struct IAppInfo;
    class AppInfo;
}

namespace ABI::Windows::UI::Popups
{
    enum Placement : int
    {
        Placement_Default = 0,
        Placement_Above = 1,
        Placement_Below = 2,
        Placement_Left = 3,
        Placement_Right = 4
    };
}

namespace ABI::Windows::UI::ViewManagement
{
    enum ViewSizePreference : int
    {
        ViewSizePreference_Default = 0,
        ViewSizePreference_UseLess = 1,
        ViewSizePreference_UseHalf = 2,
        ViewSizePreference_UseMore = 3,
        ViewSizePreference_UseMinimum = 4,
        ViewSizePreference_UseNone = 5,
        ViewSizePreference_Custom = 6
    };
}

/* Windows.System launcher types as the ABI lays them out */
namespace ABI::Windows::System
{
    enum LaunchQuerySupportStatus : int
    {
        LaunchQuerySupportStatus_Available = 0,
        LaunchQuerySupportStatus_AppNotInstalled = 1,
        LaunchQuerySupportStatus_AppUnavailable = 2,
        LaunchQuerySupportStatus_NotSupported = 3,
        LaunchQuerySupportStatus_Unknown = 4
    };

    enum LaunchQuerySupportType : int
    {
        LaunchQuerySupportType_Uri = 0,
        LaunchQuerySupportType_UriForResults = 1
    };

    enum LaunchUriStatus : int
    {
        LaunchUriStatus_Success = 0,
        LaunchUriStatus_AppUnavailable = 1,
        LaunchUriStatus_ProtocolUnavailable = 2,
        LaunchUriStatus_Unknown = 3
    };

    struct ILaunchUriResult;
    class LaunchUriResult;
    class LauncherOptions;
    class FolderLauncherOptions;
}

/* Generic instances the launcher hands out; the IIDs are the pinterface hashes Windows uses */
namespace ABI::Windows::Foundation
{
    template <>
    struct __declspec(uuid("520aa58e-40d6-5a57-a6dc-cb5faea5cca5")) __declspec(novtable) IAsyncOperationCompletedHandler<wsys::LaunchUriStatus>
        : IAsyncOperationCompletedHandler_impl<wsys::LaunchUriStatus>
    {
    };

    template <>
    struct __declspec(uuid("ab3d721b-a4f3-5861-b034-030b15233c52")) __declspec(novtable) IAsyncOperation<wsys::LaunchUriStatus>
        : IAsyncOperation_impl<wsys::LaunchUriStatus>
    {
    };

    template <>
    struct __declspec(uuid("198cac52-abcd-5529-933f-071cc93fd635")) __declspec(novtable) IAsyncOperationCompletedHandler<wsys::LaunchQuerySupportStatus>
        : IAsyncOperationCompletedHandler_impl<wsys::LaunchQuerySupportStatus>
    {
    };

    template <>
    struct __declspec(uuid("e7539992-2220-5d2d-82c4-3d44f8750d91")) __declspec(novtable) IAsyncOperation<wsys::LaunchQuerySupportStatus>
        : IAsyncOperation_impl<wsys::LaunchQuerySupportStatus>
    {
    };

    template <>
    struct __declspec(uuid("70a97bf8-e0a5-59bb-9174-812a131d85a0")) __declspec(novtable) IAsyncOperationCompletedHandler<wsys::LaunchUriResult *>
        : IAsyncOperationCompletedHandler_impl<Internal::AggregateType<wsys::LaunchUriResult *, wsys::ILaunchUriResult *>>
    {
    };

    template <>
    struct __declspec(uuid("7f97fc15-1cd6-54b7-a290-acb60dba81a1")) __declspec(novtable) IAsyncOperation<wsys::LaunchUriResult *>
        : IAsyncOperation_impl<Internal::AggregateType<wsys::LaunchUriResult *, wsys::ILaunchUriResult *>>
    {
    };
}

namespace ABI::Windows::Foundation::Collections
{
    template <>
    struct __declspec(uuid("69cec62c-41eb-5d69-a475-29ee22323dd8")) __declspec(novtable) IIterator<ABI::Windows::ApplicationModel::AppInfo *>
        : IIterator_impl<Internal::AggregateType<ABI::Windows::ApplicationModel::AppInfo *, ABI::Windows::ApplicationModel::IAppInfo *>>
    {
    };

    template <>
    struct __declspec(uuid("63d0bffe-0e34-55b3-83d5-314caff2b137")) __declspec(novtable) IIterable<ABI::Windows::ApplicationModel::AppInfo *>
        : IIterable_impl<Internal::AggregateType<ABI::Windows::ApplicationModel::AppInfo *, ABI::Windows::ApplicationModel::IAppInfo *>>
    {
    };

    template <>
    struct __declspec(uuid("8246ed12-33e8-52b3-a5c5-19779de9999e")) __declspec(novtable) IVectorView<ABI::Windows::ApplicationModel::AppInfo *>
        : IVectorView_impl<Internal::AggregateType<ABI::Windows::ApplicationModel::AppInfo *, ABI::Windows::ApplicationModel::IAppInfo *>>
    {
    };

    template <>
    struct __declspec(uuid("802508e2-9c2c-5b91-89a8-39bcf7223344")) __declspec(novtable) IVector<ABI::Windows::Storage::IStorageItem *>
        : IVector_impl<ABI::Windows::Storage::IStorageItem *>
    {
    };
}

namespace ABI::Windows::Foundation
{
    template <>
    struct __declspec(uuid("07f25b6f-f054-5649-a5ce-b348ddc618b6")) __declspec(novtable)
        IAsyncOperationCompletedHandler<wfc::IVectorView<ABI::Windows::ApplicationModel::AppInfo *> *>
        : IAsyncOperationCompletedHandler_impl<wfc::IVectorView<ABI::Windows::ApplicationModel::AppInfo *> *>
    {
    };

    template <>
    struct __declspec(uuid("07543d91-8610-5152-b0e4-43d6e4cdd0cb")) __declspec(novtable)
        IAsyncOperation<wfc::IVectorView<ABI::Windows::ApplicationModel::AppInfo *> *>
        : IAsyncOperation_impl<wfc::IVectorView<ABI::Windows::ApplicationModel::AppInfo *> *>
    {
    };
}

using LnAppInfoList = wfc::IVectorView<ABI::Windows::ApplicationModel::AppInfo *>;
using LnBoolOperation = wf::IAsyncOperation<bool>;
using LnStatusOperation = wf::IAsyncOperation<wsys::LaunchUriStatus>;
using LnQueryOperation = wf::IAsyncOperation<wsys::LaunchQuerySupportStatus>;
using LnResultOperation = wf::IAsyncOperation<wsys::LaunchUriResult *>;
using LnHandlersOperation = wf::IAsyncOperation<LnAppInfoList *>;
using LnItemVector = wfc::IVector<ws::IStorageItem *>;

namespace ABI::Windows::System
{
    struct __declspec(uuid("1b25da6e-8aa6-41e9-8251-4165f5985f49")) __declspec(novtable) ILauncherUIOptions : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_InvocationPoint(wf::IReference<wf::Point> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_InvocationPoint(wf::IReference<wf::Point> *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_SelectionRect(wf::IReference<wf::Rect> **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_SelectionRect(wf::IReference<wf::Rect> *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_PreferredPlacement(ABI::Windows::UI::Popups::Placement *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_PreferredPlacement(ABI::Windows::UI::Popups::Placement Value) = 0;
    };

    struct __declspec(uuid("8a9b29f1-7ca7-49de-9bd3-3c5b7184f616")) __declspec(novtable) ILauncherViewOptions : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_DesiredRemainingView(ABI::Windows::UI::ViewManagement::ViewSizePreference *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_DesiredRemainingView(ABI::Windows::UI::ViewManagement::ViewSizePreference Value) = 0;
    };

    struct __declspec(uuid("bafa21d8-b071-4cd8-853e-341203e557d3")) __declspec(novtable) ILauncherOptions : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_TreatAsUntrusted(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_TreatAsUntrusted(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_DisplayApplicationPicker(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_DisplayApplicationPicker(boolean Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_UI(ILauncherUIOptions **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_PreferredApplicationPackageFamilyName(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_PreferredApplicationPackageFamilyName(HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_PreferredApplicationDisplayName(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_PreferredApplicationDisplayName(HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_FallbackUri(wf::IUriRuntimeClass **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_FallbackUri(wf::IUriRuntimeClass *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_ContentType(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_ContentType(HSTRING Value) = 0;
    };

    /* NeighboringFilesQuery is a StorageFileQueryResult; its slot is typed as IInspectable here */
    struct __declspec(uuid("3ba08eb4-6e40-4dce-a1a3-2f53950afb49")) __declspec(novtable) ILauncherOptions2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_TargetApplicationPackageFamilyName(HSTRING *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_TargetApplicationPackageFamilyName(HSTRING Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_NeighboringFilesQuery(IInspectable **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_NeighboringFilesQuery(IInspectable *Value) = 0;
    };

    struct __declspec(uuid("f0770655-4b63-4e3a-9107-4e687841923a")) __declspec(novtable) ILauncherOptions3 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_IgnoreAppUriHandlers(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_IgnoreAppUriHandlers(boolean Value) = 0;
    };

    struct __declspec(uuid("ef6fd10e-e6fb-4814-a44e-57e8b9d9a01b")) __declspec(novtable) ILauncherOptions4 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_LimitPickerToCurrentAppAndAppUriHandlers(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_LimitPickerToCurrentAppAndAppUriHandlers(boolean Value) = 0;
    };

    struct __declspec(uuid("bb91c27d-6b87-432a-bd04-776c6f5fb2ab")) __declspec(novtable) IFolderLauncherOptions : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ItemsToSelect(LnItemVector **Value) = 0;
    };

    struct __declspec(uuid("ec27a8df-f6d5-45ca-913a-70a40c5c8221")) __declspec(novtable) ILaunchUriResult : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Status(LaunchUriStatus *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Result(wfc::IPropertySet **Value) = 0;
    };

    struct __declspec(uuid("277151c3-9e3e-42f6-91a4-5dfdeb232451")) __declspec(novtable) ILauncherStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE LaunchFileAsync(ws::IStorageFile *File, LnBoolOperation **Operation) = 0;
        virtual HRESULT STDMETHODCALLTYPE LaunchFileWithOptionsAsync(ws::IStorageFile *File, ILauncherOptions *Options,
                                                                     LnBoolOperation **Operation) = 0;
        virtual HRESULT STDMETHODCALLTYPE LaunchUriAsync(wf::IUriRuntimeClass *Uri, LnBoolOperation **Operation) = 0;
        virtual HRESULT STDMETHODCALLTYPE LaunchUriWithOptionsAsync(wf::IUriRuntimeClass *Uri, ILauncherOptions *Options,
                                                                    LnBoolOperation **Operation) = 0;
    };

    struct __declspec(uuid("59ba2fbb-24cb-4c02-a4c4-8294569d54f1")) __declspec(novtable) ILauncherStatics2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE LaunchUriForResultsAsync(wf::IUriRuntimeClass *Uri, ILauncherOptions *Options,
                                                                   LnResultOperation **Operation) = 0;
        virtual HRESULT STDMETHODCALLTYPE LaunchUriForResultsWithDataAsync(wf::IUriRuntimeClass *Uri, ILauncherOptions *Options,
                                                                           wfc::IPropertySet *InputData,
                                                                           LnResultOperation **Operation) = 0;
        virtual HRESULT STDMETHODCALLTYPE LaunchUriWithDataAsync(wf::IUriRuntimeClass *Uri, ILauncherOptions *Options,
                                                                 wfc::IPropertySet *InputData, LnBoolOperation **Operation) = 0;
        virtual HRESULT STDMETHODCALLTYPE QueryUriSupportAsync(wf::IUriRuntimeClass *Uri, LaunchQuerySupportType Type,
                                                               LnQueryOperation **Operation) = 0;
        virtual HRESULT STDMETHODCALLTYPE QueryUriSupportWithPackageFamilyNameAsync(wf::IUriRuntimeClass *Uri,
                                                                                    LaunchQuerySupportType Type,
                                                                                    HSTRING PackageFamilyName,
                                                                                    LnQueryOperation **Operation) = 0;
        virtual HRESULT STDMETHODCALLTYPE QueryFileSupportAsync(ws::IStorageFile *File, LnQueryOperation **Operation) = 0;
        virtual HRESULT STDMETHODCALLTYPE QueryFileSupportWithPackageFamilyNameAsync(ws::IStorageFile *File,
                                                                                     HSTRING PackageFamilyName,
                                                                                     LnQueryOperation **Operation) = 0;
        virtual HRESULT STDMETHODCALLTYPE FindUriSchemeHandlersAsync(HSTRING Scheme, LnHandlersOperation **Operation) = 0;
        virtual HRESULT STDMETHODCALLTYPE FindUriSchemeHandlersWithLaunchUriTypeAsync(HSTRING Scheme, LaunchQuerySupportType Type,
                                                                                      LnHandlersOperation **Operation) = 0;
        virtual HRESULT STDMETHODCALLTYPE FindFileHandlersAsync(HSTRING Extension, LnHandlersOperation **Operation) = 0;
    };

    struct __declspec(uuid("234261a8-9db3-4683-aa42-dc6f51d33847")) __declspec(novtable) ILauncherStatics3 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE LaunchFolderAsync(ws::IStorageFolder *Folder, LnBoolOperation **Operation) = 0;
        virtual HRESULT STDMETHODCALLTYPE LaunchFolderWithOptionsAsync(ws::IStorageFolder *Folder, IFolderLauncherOptions *Options,
                                                                       LnBoolOperation **Operation) = 0;
    };

    struct __declspec(uuid("b9ec819f-b5a5-41c6-b3b3-dd1b3178bcf2")) __declspec(novtable) ILauncherStatics4 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE QueryAppUriSupportAsync(wf::IUriRuntimeClass *Uri, LnQueryOperation **Operation) = 0;
        virtual HRESULT STDMETHODCALLTYPE QueryAppUriSupportWithPackageFamilyNameAsync(wf::IUriRuntimeClass *Uri,
                                                                                       HSTRING PackageFamilyName,
                                                                                       LnQueryOperation **Operation) = 0;
        virtual HRESULT STDMETHODCALLTYPE FindAppUriHandlersAsync(wf::IUriRuntimeClass *Uri, LnHandlersOperation **Operation) = 0;
        virtual HRESULT STDMETHODCALLTYPE LaunchUriForUserAsync(IUser *User, wf::IUriRuntimeClass *Uri,
                                                                LnStatusOperation **Operation) = 0;
        virtual HRESULT STDMETHODCALLTYPE LaunchUriWithOptionsForUserAsync(IUser *User, wf::IUriRuntimeClass *Uri,
                                                                           ILauncherOptions *Options,
                                                                           LnStatusOperation **Operation) = 0;
        virtual HRESULT STDMETHODCALLTYPE LaunchUriWithDataForUserAsync(IUser *User, wf::IUriRuntimeClass *Uri,
                                                                        ILauncherOptions *Options, wfc::IPropertySet *InputData,
                                                                        LnStatusOperation **Operation) = 0;
        virtual HRESULT STDMETHODCALLTYPE LaunchUriForResultsForUserAsync(IUser *User, wf::IUriRuntimeClass *Uri,
                                                                          ILauncherOptions *Options,
                                                                          LnResultOperation **Operation) = 0;
        virtual HRESULT STDMETHODCALLTYPE LaunchUriForResultsWithDataForUserAsync(IUser *User, wf::IUriRuntimeClass *Uri,
                                                                                  ILauncherOptions *Options,
                                                                                  wfc::IPropertySet *InputData,
                                                                                  LnResultOperation **Operation) = 0;
    };

    struct __declspec(uuid("5b24ef84-d895-5fea-9153-1ac49aed9ba9")) __declspec(novtable) ILauncherStatics5 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE LaunchFolderPathAsync(HSTRING Path, LnBoolOperation **Operation) = 0;
        virtual HRESULT STDMETHODCALLTYPE LaunchFolderPathWithOptionsAsync(HSTRING Path, IFolderLauncherOptions *Options,
                                                                           LnBoolOperation **Operation) = 0;
        virtual HRESULT STDMETHODCALLTYPE LaunchFolderPathForUserAsync(IUser *User, HSTRING Path, LnBoolOperation **Operation) = 0;
        virtual HRESULT STDMETHODCALLTYPE LaunchFolderPathWithOptionsForUserAsync(IUser *User, HSTRING Path,
                                                                                  IFolderLauncherOptions *Options,
                                                                                  LnBoolOperation **Operation) = 0;
    };
}

template <>
struct rt::InterfaceName<LnBoolOperation>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Boolean>";
};

template <>
struct rt::InterfaceName<LnStatusOperation>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Windows.System.LaunchUriStatus>";
};

template <>
struct rt::InterfaceName<LnQueryOperation>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Windows.System.LaunchQuerySupportStatus>";
};

template <>
struct rt::InterfaceName<LnResultOperation>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Windows.System.LaunchUriResult>";
};

template <>
struct rt::InterfaceName<LnHandlersOperation>
{
    static constexpr const wchar_t *Value =
        L"Windows.Foundation.IAsyncOperation`1<Windows.Foundation.Collections.IVectorView`1<Windows.ApplicationModel.AppInfo>>";
};

/* What a launch needs from LauncherOptions, read on the calling thread */
struct LnLaunchSettings
{
    HWND Owner = nullptr;
    bool TreatAsUntrusted = false;
    bool DisplayApplicationPicker = false;
    std::wstring ContentType;
    std::wstring TargetPackage;
    std::wstring FallbackUri;
};

/* Lets the launcher read its own option objects; the interface is private to this module */
struct __declspec(uuid("c2ebc02d-7c58-4df7-ba93-d1006eb29921")) __declspec(novtable) ILnSettingsSource : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE ReadSettings(LnLaunchSettings *Settings) = 0;
};

HINSTANCE
LnInstance(VOID) noexcept;

/* Raises a restricted error whose message is one of this module's strings */
HRESULT
LnOriginateResourceError(
    _In_ HRESULT Status,
    _In_ UINT StringId) noexcept;

/* Raises a restricted error naming the argument at fault */
HRESULT
LnOriginateArgumentError(
    _In_ HRESULT Status,
    _In_ PCWSTR Name) noexcept;

HRESULT
LnCreateLauncherFactory(
    _Outptr_ IActivationFactory **Factory) noexcept;

HRESULT
LnCreateLauncherOptionsFactory(
    _Outptr_ IActivationFactory **Factory) noexcept;

HRESULT
LnCreateFolderLauncherOptionsFactory(
    _Outptr_ IActivationFactory **Factory) noexcept;

/* Shell side of the launcher; each runs on a worker thread and fails with ERROR_NO_ASSOCIATION when nothing handles the target */
HRESULT
LnShellLaunchUri(
    _In_ const std::wstring &Uri,
    _In_ const LnLaunchSettings &Settings) noexcept;

HRESULT
LnShellLaunchFile(
    _In_ const std::wstring &Path,
    _In_ const LnLaunchSettings &Settings) noexcept;

HRESULT
LnShellOpenFolder(
    _In_ const std::wstring &Path,
    _In_ const std::vector<std::wstring> &Select,
    _In_opt_ HWND Owner) noexcept;

bool
LnSchemeHasHandler(
    _In_ const std::wstring &Scheme) noexcept;

bool
LnExtensionHasHandler(
    _In_ const std::wstring &Extension) noexcept;
