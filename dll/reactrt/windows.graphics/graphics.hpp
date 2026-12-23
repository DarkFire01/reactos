/*
 * PROJECT:     ReactOS Windows.Graphics
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations of Windows.Graphics.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include <wingdi.h>
#include <winuser.h>
#include <winreg.h>
#include <objbase.h>
#include <roapi.h>
#include <roerrorapi.h>
#include <winstring.h>
#include <shellscalingapi.h>

#include <windows.foundation.h>
#include <windows.system.h>
#include <windows.storage.streams.h>
#include <windows.ui.core.h>
#include <corewindow.h>
#include <windows.graphics.h>
#include <windows.graphics.display.h>

#include <functional>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <vector>

#include <rt/foundation.hpp>
#include <rt/object.hpp>
#include <rt/module.hpp>
#include <rt/event.hpp>
#include <rt/async.hpp>

namespace wf = ABI::Windows::Foundation;
namespace wg = ABI::Windows::Graphics;
namespace wgd = ABI::Windows::Graphics::Display;
namespace wss = ABI::Windows::Storage::Streams;
namespace ws = ABI::Windows::System;
namespace wuc = ABI::Windows::UI::Core;

using GX_HANDLER = wf::ITypedEventHandler<wgd::DisplayInformation *, IInspectable *>;
using GX_PROFILE_OPERATION = wf::IAsyncOperation<wss::IRandomAccessStream *>;

/* Property groups tracked for change events, one bit each */
enum GX_TYPES : UINT
{
    GxTypeOrientation = 0x01,
    GxTypeScale = 0x02,
    GxTypeStereo = 0x04,
    GxTypeColorProfile = 0x08,
    GxTypeContents = 0x10,
    GxTypeRawDpi = 0x20,
    GxTypeAdvancedColor = 0x40
};

/* What moving a window to another monitor or a display mode change can alter */
constexpr UINT GxTypesMonitor = GxTypeOrientation | GxTypeScale | GxTypeColorProfile | GxTypeRawDpi | GxTypeAdvancedColor;

/* DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO_2 of the Windows SDK */
struct GX_ADVANCED_COLOR_INFO2
{
    DISPLAYCONFIG_DEVICE_INFO_HEADER header;
    UINT32 Flags;
    DISPLAYCONFIG_COLOR_ENCODING colorEncoding;
    UINT32 bitsPerColorChannel;
    UINT32 activeColorMode;
};

constexpr UINT32 GxColorActive = 0x02;
constexpr UINT32 GxColorHdrSupported = 0x10;
constexpr UINT32 GxColorWideSupported = 0x40;

/* Where a DisplayInformation reads its values: a CoreWindow, a top level window or a monitor */
struct GX_SOURCE
{
    rt::ComPtr<wuc::ICoreWindow> CoreWindow;
    HWND Window = nullptr;
    HMONITOR Monitor = nullptr;
};

/* Advanced color state of a monitor; kinds are bit sets indexed by AdvancedColorKind and HdrMetadataFormat */
struct GX_COLOR_INFO
{
    wgd::AdvancedColorKind Current = wgd::AdvancedColorKind_StandardDynamicRange;
    UINT AvailableKinds = 0;
    UINT MetadataKinds = 0;
    wf::Point Red{};
    wf::Point Green{};
    wf::Point Blue{};
    wf::Point White{};
    FLOAT MaxLuminance = 0.0f;
    FLOAT MinLuminance = 0.0f;
    FLOAT MaxFrameAverage = 0.0f;
    FLOAT SdrWhiteLevel = 0.0f;

    bool
    operator==(
        _In_ const GX_COLOR_INFO &Other) const noexcept
    {
        return Current == Other.Current && AvailableKinds == Other.AvailableKinds && MetadataKinds == Other.MetadataKinds &&
               SamePoint(Red, Other.Red) && SamePoint(Green, Other.Green) && SamePoint(Blue, Other.Blue) &&
               SamePoint(White, Other.White) && MaxLuminance == Other.MaxLuminance && MinLuminance == Other.MinLuminance &&
               MaxFrameAverage == Other.MaxFrameAverage && SdrWhiteLevel == Other.SdrWhiteLevel;
    }

    static bool
    SamePoint(
        _In_ const wf::Point &Left,
        _In_ const wf::Point &Right) noexcept
    {
        return Left.X == Right.X && Left.Y == Right.Y;
    }
};

/* main.cpp */
HINSTANCE
GxInstance(VOID) noexcept;

HRESULT
GxCreateDisplayInformationFactory(
    _Outptr_ IActivationFactory **Factory);

HRESULT
GxCreateDisplayPropertiesFactory(
    _Outptr_ IActivationFactory **Factory);

HRESULT
GxCreateDisplayServicesFactory(
    _Outptr_ IActivationFactory **Factory);

/* monitor.cpp */
HRESULT
GxTransformResult(
    _In_ HRESULT Status) noexcept;

HWND
GxSourceWindow(
    _In_ const GX_SOURCE &Source) noexcept;

HRESULT
GxSourceMonitor(
    _In_ const GX_SOURCE &Source,
    _Out_ HMONITOR *Monitor) noexcept;

HRESULT
GxMonitorInfo(
    _In_opt_ HMONITOR Monitor,
    _Out_ MONITORINFOEXW *Info) noexcept;

HRESULT
GxQueryScale(
    _In_ const GX_SOURCE &Source,
    _Out_ UINT *Scale) noexcept;

HRESULT
GxQueryResolutionScale(
    _In_ const GX_SOURCE &Source,
    _Out_ wgd::ResolutionScale *Scale) noexcept;

HRESULT
GxQueryRawDpi(
    _In_opt_ HMONITOR Monitor,
    _Out_ FLOAT *DpiX,
    _Out_ FLOAT *DpiY) noexcept;

HRESULT
GxQueryMonitorOrientation(
    _In_opt_ HMONITOR Monitor,
    _In_ BOOL ForceFallback,
    _Out_ wgd::DisplayOrientations *Current,
    _Out_ wgd::DisplayOrientations *Native) noexcept;

HRESULT
GxQueryOrientation(
    _In_ const GX_SOURCE &Source,
    _Out_ wgd::DisplayOrientations *Current,
    _Out_ wgd::DisplayOrientations *Native) noexcept;

HRESULT
GxQueryStereo(
    _Out_ bool *Enabled) noexcept;

HRESULT
GxQueryAdvancedColor(
    _In_opt_ HMONITOR Monitor,
    _Out_ GX_COLOR_INFO *Info) noexcept;

VOID
GxDefaultAdvancedColor(
    _Out_ GX_COLOR_INFO *Info) noexcept;

BOOL
GxIsAdvancedColorActive(
    _In_ PCWSTR Device) noexcept;

HRESULT
GxGetAutoRotation(
    _Out_ wgd::DisplayOrientations *Value) noexcept;

HRESULT
GxPutAutoRotation(
    _In_ wgd::DisplayOrientations Value) noexcept;

HRESULT
GxThreadCoreWindow(
    _Outptr_result_maybenull_ wuc::ICoreWindow **Window) noexcept;

HRESULT
GxThreadDispatcherQueue(
    _Outptr_result_maybenull_ ws::IDispatcherQueue **Queue) noexcept;

HRESULT
GxPost(
    _In_opt_ ws::IDispatcherQueue *Queue,
    _In_opt_ wuc::ICoreWindow *Window,
    _In_ std::function<VOID()> Work) noexcept;

/* colorprofile.cpp */
HRESULT
GxQueryColorProfile(
    _In_opt_ HMONITOR Monitor,
    _Out_writes_(Count) PWSTR Path,
    _In_ SIZE_T Count) noexcept;

HRESULT
GxGetColorProfileAsync(
    _In_opt_ HMONITOR Monitor,
    _Outptr_ GX_PROFILE_OPERATION **Operation) noexcept;

/* advancedcolor.cpp */
HRESULT
GxCreateAdvancedColorInfo(
    _In_ const GX_COLOR_INFO &Info,
    _Outptr_ wgd::IAdvancedColorInfo **Value) noexcept;

/* watcher.cpp: calls Routine on ThreadId for the window messages that change display state */
typedef VOID (*GX_WATCH_ROUTINE)(_In_ PVOID Context, _In_ HWND Window, _In_ UINT Message);

HRESULT
GxWatchThread(
    _In_ DWORD ThreadId,
    _In_opt_ IWeakReference *Owner,
    _In_ GX_WATCH_ROUTINE Routine,
    _In_opt_ PVOID Context,
    _Out_ ULONG *Cookie) noexcept;

VOID
GxUnwatchThread(
    _In_ ULONG Cookie) noexcept;
