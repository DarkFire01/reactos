/*
 * PROJECT:     ReactOS Windows.Graphics
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Monitor queries behind DisplayInformation and DisplayProperties
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "graphics.hpp"

#include <dxgi1_2.h>
#include <delayimp.h>

namespace
{
    /* Mode index Windows keeps for the panel's own resolution */
    constexpr DWORD GxNativeSettings = static_cast<DWORD>(-3);

    HRESULT
    LongToResult(
        _In_ LONG Status) noexcept
    {
        return Status > 0 ? HRESULT_FROM_WIN32(Status) : static_cast<HRESULT>(Status);
    }

    UINT
    ToOrientationBits(
        _In_ wgd::DisplayOrientations Value) noexcept
    {
        return static_cast<UINT>(Value) & 0xF;
    }

    /* The active display path whose source is the GDI device Device */
    HRESULT
    FindDisplayPath(
        _In_ PCWSTR Device,
        _Out_ DISPLAYCONFIG_PATH_INFO *Found) noexcept
    {
        std::vector<DISPLAYCONFIG_PATH_INFO> Paths;
        std::vector<DISPLAYCONFIG_MODE_INFO> Modes;
        LONG Status;

        ZeroMemory(Found, sizeof(*Found));
        do
        {
            UINT32 PathCount = 0;
            UINT32 ModeCount = 0;

            if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &PathCount, &ModeCount) != ERROR_SUCCESS)
                return E_INVALIDARG;
            try
            {
                Paths.assign(PathCount, DISPLAYCONFIG_PATH_INFO{});
                Modes.assign(ModeCount, DISPLAYCONFIG_MODE_INFO{});
            }
            catch (...)
            {
                return E_INVALIDARG;
            }
            Status = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &PathCount, Paths.data(), &ModeCount, Modes.data(), nullptr);
            Paths.resize(PathCount);
        } while (Status == ERROR_INSUFFICIENT_BUFFER);

        if (Status != ERROR_SUCCESS)
            return E_INVALIDARG;

        for (const DISPLAYCONFIG_PATH_INFO &Path : Paths)
        {
            DISPLAYCONFIG_SOURCE_DEVICE_NAME Source{};
            Source.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
            Source.header.size = sizeof(Source);
            Source.header.adapterId = Path.sourceInfo.adapterId;
            Source.header.id = Path.sourceInfo.id;
            if (FAILED(LongToResult(DisplayConfigGetDeviceInfo(&Source.header))))
                continue;
            if (wcscmp(Source.viewGdiDeviceName, Device) == 0)
            {
                *Found = Path;
                return S_OK;
            }
        }
        return E_INVALIDARG;
    }

    /* Orientation from the display settings, used when the display path cannot be read */
    VOID
    OrientationFromSettings(
        _In_ PCWSTR Device,
        _Out_ ORIENTATION_PREFERENCE *Current,
        _Out_ ORIENTATION_PREFERENCE *Native) noexcept
    {
        DEVMODEW Mode{};
        DEVMODEW Registry{};
        DWORD Width;
        DWORD Height;

        *Current = ORIENTATION_PREFERENCE_NONE;
        *Native = ORIENTATION_PREFERENCE_NONE;

        Mode.dmSize = sizeof(Mode);
        if (!EnumDisplaySettingsW(Device, ENUM_CURRENT_SETTINGS, &Mode))
            return;

        Registry.dmSize = sizeof(Registry);
        if (EnumDisplaySettingsW(Device, GxNativeSettings, &Registry))
        {
            Width = Registry.dmPelsWidth;
            Height = Registry.dmPelsHeight;
        }
        else if (Mode.dmDisplayOrientation == DMDO_DEFAULT || Mode.dmDisplayOrientation == DMDO_180)
        {
            Width = Mode.dmPelsWidth;
            Height = Mode.dmPelsHeight;
        }
        else if (Mode.dmDisplayOrientation == DMDO_90 || Mode.dmDisplayOrientation == DMDO_270)
        {
            Width = Mode.dmPelsHeight;
            Height = Mode.dmPelsWidth;
        }
        else
        {
            return;
        }

        /* Turning a portrait panel by 90 degrees lands on flipped landscape, and so on around */
        static const ORIENTATION_PREFERENCE FromLandscape[] = {
            ORIENTATION_PREFERENCE_LANDSCAPE, ORIENTATION_PREFERENCE_PORTRAIT,
            ORIENTATION_PREFERENCE_LANDSCAPE_FLIPPED, ORIENTATION_PREFERENCE_PORTRAIT_FLIPPED
        };
        static const ORIENTATION_PREFERENCE FromPortrait[] = {
            ORIENTATION_PREFERENCE_PORTRAIT, ORIENTATION_PREFERENCE_LANDSCAPE_FLIPPED,
            ORIENTATION_PREFERENCE_PORTRAIT_FLIPPED, ORIENTATION_PREFERENCE_LANDSCAPE
        };
        const DWORD Turn = Mode.dmDisplayOrientation <= DMDO_270 ? Mode.dmDisplayOrientation : DMDO_DEFAULT;

        if (Width < Height)
        {
            *Native = ORIENTATION_PREFERENCE_PORTRAIT;
            *Current = FromPortrait[Turn];
        }
        else
        {
            *Native = ORIENTATION_PREFERENCE_LANDSCAPE;
            *Current = FromLandscape[Turn];
        }
    }

    /* Current and native orientation from the display path of the monitor, or the settings when there is none */
    VOID
    OrientationFromPath(
        _In_ const MONITORINFOEXW &Info,
        _Out_ ORIENTATION_PREFERENCE *Current,
        _Out_ ORIENTATION_PREFERENCE *Native) noexcept
    {
        DISPLAYCONFIG_PATH_INFO Path;

        if (FAILED(FindDisplayPath(Info.szDevice, &Path)))
        {
            OrientationFromSettings(Info.szDevice, Current, Native);
            return;
        }

        bool PortraitPanel = false;
        DISPLAYCONFIG_TARGET_PREFERRED_MODE Preferred{};
        Preferred.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_PREFERRED_MODE;
        Preferred.header.size = sizeof(Preferred);
        Preferred.header.adapterId = Path.targetInfo.adapterId;
        Preferred.header.id = Path.targetInfo.id;
        if (SUCCEEDED(LongToResult(DisplayConfigGetDeviceInfo(&Preferred.header))))
        {
            const DISPLAYCONFIG_2DREGION &Active = Preferred.targetMode.targetVideoSignalInfo.activeSize;
            PortraitPanel = Active.cy > Active.cx;
        }

        static const ORIENTATION_PREFERENCE LandscapeTurns[] = {
            ORIENTATION_PREFERENCE_LANDSCAPE, ORIENTATION_PREFERENCE_PORTRAIT,
            ORIENTATION_PREFERENCE_LANDSCAPE_FLIPPED, ORIENTATION_PREFERENCE_PORTRAIT_FLIPPED
        };
        static const ORIENTATION_PREFERENCE PortraitTurns[] = {
            ORIENTATION_PREFERENCE_PORTRAIT, ORIENTATION_PREFERENCE_LANDSCAPE_FLIPPED,
            ORIENTATION_PREFERENCE_PORTRAIT_FLIPPED, ORIENTATION_PREFERENCE_LANDSCAPE
        };
        const UINT Rotation = static_cast<UINT>(Path.targetInfo.rotation);

        *Native = PortraitPanel ? ORIENTATION_PREFERENCE_PORTRAIT : ORIENTATION_PREFERENCE_LANDSCAPE;
        if (Rotation >= DISPLAYCONFIG_ROTATION_IDENTITY && Rotation <= DISPLAYCONFIG_ROTATION_ROTATE270)
            *Current = (PortraitPanel ? PortraitTurns : LandscapeTurns)[Rotation - DISPLAYCONFIG_ROTATION_IDENTITY];
        else
            *Current = ORIENTATION_PREFERENCE_NONE;
    }

    HRESULT
    ScaleForWindow(
        _In_opt_ HWND Window,
        _Out_ DEVICE_SCALE_FACTOR *Scale) noexcept
    {
        /* shcore's GetScaleFactorForWindow is not implemented here, so ask for the window's monitor */
        if (!Window || !IsWindow(Window))
            return E_INVALIDARG;
        return GetScaleFactorForMonitor(MonitorFromWindow(Window, MONITOR_DEFAULTTONEAREST), Scale);
    }
}

/* Errors callers see: a few pass through, anything else becomes E_FAIL */
HRESULT
GxTransformResult(
    _In_ HRESULT Status) noexcept
{
    switch (Status)
    {
        case S_OK:
        case S_FALSE:
            return S_OK;
        case E_FAIL:
        case E_OUTOFMEMORY:
        case RPC_E_WRONG_THREAD:
        case HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND):
        case HRESULT_FROM_WIN32(ERROR_INVALID_PROFILE):
            return Status;
        default:
            return E_FAIL;
    }
}

HWND
GxSourceWindow(
    _In_ const GX_SOURCE &Source) noexcept
{
    if (Source.CoreWindow)
    {
        rt::ComPtr<ICoreWindowInterop> Interop;
        HWND Window = nullptr;
        if (SUCCEEDED(Source.CoreWindow->QueryInterface(__uuidof(ICoreWindowInterop), Interop.PutVoid())))
            Interop->get_WindowHandle(&Window);
        return Window;
    }
    return Source.Window;
}

HRESULT
GxSourceMonitor(
    _In_ const GX_SOURCE &Source,
    _Out_ HMONITOR *Monitor) noexcept
{
    const POINT Origin{};

    if (Source.Monitor)
    {
        MONITORINFO Info{};
        Info.cbSize = sizeof(Info);
        *Monitor = GetMonitorInfoW(Source.Monitor, &Info) ? Source.Monitor : MonitorFromPoint(Origin, MONITOR_DEFAULTTOPRIMARY);
        return S_OK;
    }

    *Monitor = MonitorFromWindow(GxSourceWindow(Source), MONITOR_DEFAULTTOPRIMARY);
    if (*Monitor)
        return S_OK;
    *Monitor = MonitorFromPoint(Origin, MONITOR_DEFAULTTOPRIMARY);
    return *Monitor ? S_OK : E_FAIL;
}

HRESULT
GxMonitorInfo(
    _In_opt_ HMONITOR Monitor,
    _Out_ MONITORINFOEXW *Info) noexcept
{
    MONITORINFO *Plain = reinterpret_cast<MONITORINFO *>(Info);

    ZeroMemory(Info, sizeof(*Info));
    Info->cbSize = sizeof(*Info);
    if (GetMonitorInfoW(Monitor, Plain))
        return S_OK;
    if (GetMonitorInfoW(MonitorFromWindow(nullptr, MONITOR_DEFAULTTOPRIMARY), Plain))
        return S_OK;
    return E_FAIL;
}

HRESULT
GxQueryScale(
    _In_ const GX_SOURCE &Source,
    _Out_ UINT *Scale) noexcept
{
    DEVICE_SCALE_FACTOR Factor = SCALE_100_PERCENT;
    HRESULT Status;

    if (Source.CoreWindow || Source.Window)
    {
        Status = ScaleForWindow(GxSourceWindow(Source), &Factor);
    }
    else
    {
        HMONITOR Monitor = nullptr;
        if (FAILED(GxSourceMonitor(Source, &Monitor)))
            Monitor = MonitorFromPoint(POINT{}, MONITOR_DEFAULTTOPRIMARY);
        Status = GetScaleFactorForMonitor(Monitor, &Factor);
    }

    if (SUCCEEDED(Status))
        *Scale = static_cast<UINT>(Factor);
    return Status;
}

HRESULT
GxQueryResolutionScale(
    _In_ const GX_SOURCE &Source,
    _Out_ wgd::ResolutionScale *Scale) noexcept
{
    UINT Factor = 0;
    const HRESULT Status = GxQueryScale(Source, &Factor);

    if (SUCCEEDED(Status))
        *Scale = static_cast<wgd::ResolutionScale>(Factor < 100 ? 100 : Factor);
    return Status;
}

HRESULT
GxQueryRawDpi(
    _In_opt_ HMONITOR Monitor,
    _Out_ FLOAT *DpiX,
    _Out_ FLOAT *DpiY) noexcept
{
    UINT X = 0;
    UINT Y = 0;
    const HRESULT Status = GetDpiForMonitor(Monitor, MDT_RAW_DPI, &X, &Y);

    *DpiX = 0.0f;
    *DpiY = 0.0f;
    if (Status == HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED))
        return S_OK;
    if (FAILED(Status))
        return Status;
    *DpiX = static_cast<FLOAT>(X);
    *DpiY = static_cast<FLOAT>(Y);
    return S_OK;
}

HRESULT
GxQueryMonitorOrientation(
    _In_opt_ HMONITOR Monitor,
    _In_ BOOL ForceFallback,
    _Out_ wgd::DisplayOrientations *Current,
    _Out_ wgd::DisplayOrientations *Native) noexcept
{
    MONITORINFOEXW Info;
    ORIENTATION_PREFERENCE Now = ORIENTATION_PREFERENCE_NONE;
    ORIENTATION_PREFERENCE Panel = ORIENTATION_PREFERENCE_NONE;

    if (ForceFallback)
    {
        /* Last resort: the shape of the monitor rectangle decides both */
        Now = ORIENTATION_PREFERENCE_LANDSCAPE;
        if (SUCCEEDED(GxMonitorInfo(Monitor, &Info)) &&
            Info.rcMonitor.right - Info.rcMonitor.left < Info.rcMonitor.bottom - Info.rcMonitor.top)
        {
            Now = ORIENTATION_PREFERENCE_PORTRAIT;
        }
        Panel = Now;
    }
    else if (SUCCEEDED(GxMonitorInfo(Monitor, &Info)))
    {
        OrientationFromPath(Info, &Now, &Panel);
    }

    if (Now == ORIENTATION_PREFERENCE_NONE || Panel == ORIENTATION_PREFERENCE_NONE)
        return E_FAIL;
    *Current = static_cast<wgd::DisplayOrientations>(Now);
    *Native = static_cast<wgd::DisplayOrientations>(Panel);
    return S_OK;
}

HRESULT
GxQueryOrientation(
    _In_ const GX_SOURCE &Source,
    _Out_ wgd::DisplayOrientations *Current,
    _Out_ wgd::DisplayOrientations *Native) noexcept
{
    HRESULT Status = E_FAIL;

    /* Two tries through the display path, then one from the monitor shape */
    for (UINT Attempt = 0; Attempt < 3; Attempt++)
    {
        HMONITOR Monitor = nullptr;
        Status = GxSourceMonitor(Source, &Monitor);
        if (FAILED(Status))
            continue;
        Status = GxQueryMonitorOrientation(Monitor, Attempt == 2, Current, Native);
        if (SUCCEEDED(Status))
            break;
    }
    return Status;
}

namespace
{
    /* dxgi is delay loaded; a missing DLL or export comes back as an error instead of an exception */
    HRESULT
    CreateStereoFactory(
        _Outptr_result_maybenull_ IDXGIFactory2 **Factory)
    {
        *Factory = nullptr;
        __try
        {
            return CreateDXGIFactory(__uuidof(IDXGIFactory2), reinterpret_cast<void **>(Factory));
        }
        __except (GetExceptionCode() == VcppException(ERROR_SEVERITY_ERROR, ERROR_MOD_NOT_FOUND) ||
                          GetExceptionCode() == VcppException(ERROR_SEVERITY_ERROR, ERROR_PROC_NOT_FOUND)
                      ? EXCEPTION_EXECUTE_HANDLER
                      : EXCEPTION_CONTINUE_SEARCH)
        {
            *Factory = nullptr;
            return HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND);
        }
    }
}

HRESULT
GxQueryStereo(
    _Out_ bool *Enabled) noexcept
{
    rt::ComPtr<IDXGIFactory2> Factory;

    *Enabled = false;
    const HRESULT Status = CreateStereoFactory(Factory.Put());
    if (FAILED(Status))
        return Status;
    *Enabled = Factory->IsWindowedStereoEnabled() != FALSE;
    return S_OK;
}

VOID
GxDefaultAdvancedColor(
    _Out_ GX_COLOR_INFO *Info) noexcept
{
    *Info = GX_COLOR_INFO{};
    Info->AvailableKinds = 1u << wgd::AdvancedColorKind_StandardDynamicRange;
    Info->SdrWhiteLevel = 80.0f;

    /* sRGB primaries and D65 white as 10 bit chromaticity steps */
    Info->Red = wf::Point{ 655.0f / 1024.0f, 338.0f / 1024.0f };
    Info->Green = wf::Point{ 307.0f / 1024.0f, 614.0f / 1024.0f };
    Info->Blue = wf::Point{ 154.0f / 1024.0f, 61.0f / 1024.0f };
    Info->White = wf::Point{ 320.0f / 1024.0f, 337.0f / 1024.0f };
}

HRESULT
GxQueryAdvancedColor(
    _In_opt_ HMONITOR Monitor,
    _Out_ GX_COLOR_INFO *Info) noexcept
{
    MONITORINFOEXW View;
    DISPLAYCONFIG_PATH_INFO Path;

    GxDefaultAdvancedColor(Info);
    if (FAILED(GxMonitorInfo(Monitor, &View)) || FAILED(FindDisplayPath(View.szDevice, &Path)))
        return S_OK;

    GX_ADVANCED_COLOR_INFO2 Color{};
    Color.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO_2;
    Color.header.size = sizeof(Color);
    Color.header.adapterId = Path.targetInfo.adapterId;
    Color.header.id = Path.targetInfo.id;
    HRESULT Status = LongToResult(DisplayConfigGetDeviceInfo(&Color.header));
    if (FAILED(Status))
        return Status;

    if (Color.Flags & GxColorWideSupported)
        Info->AvailableKinds |= 1u << wgd::AdvancedColorKind_WideColorGamut;
    if (Color.Flags & GxColorHdrSupported)
    {
        Info->AvailableKinds |= 1u << wgd::AdvancedColorKind_HighDynamicRange;
        Info->MetadataKinds |= 1u << wgd::HdrMetadataFormat_Hdr10;
    }
    if (Color.activeColorMode == 2)
        Info->Current = wgd::AdvancedColorKind_HighDynamicRange;
    else if (Color.activeColorMode == 1)
        Info->Current = wgd::AdvancedColorKind_WideColorGamut;

    DISPLAYCONFIG_SDR_WHITE_LEVEL White{};
    White.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL;
    White.header.size = sizeof(White);
    White.header.adapterId = Path.targetInfo.adapterId;
    White.header.id = Path.targetInfo.id;
    Status = LongToResult(DisplayConfigGetDeviceInfo(&White.header));
    if (FAILED(Status))
        return Status;

    /* The level is in thousandths of the 80 nit reference */
    Info->SdrWhiteLevel = static_cast<FLOAT>(White.SDRWhiteLevel) / 1000.0f * 80.0f;
    return S_OK;
}

BOOL
GxIsAdvancedColorActive(
    _In_ PCWSTR Device) noexcept
{
    DISPLAYCONFIG_PATH_INFO Path;
    GX_ADVANCED_COLOR_INFO2 Color{};

    if (FAILED(FindDisplayPath(Device, &Path)))
        return FALSE;
    Color.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO_2;
    Color.header.size = sizeof(Color);
    Color.header.adapterId = Path.targetInfo.adapterId;
    Color.header.id = Path.targetInfo.id;
    if (FAILED(LongToResult(DisplayConfigGetDeviceInfo(&Color.header))))
        return FALSE;
    return (Color.Flags & GxColorActive) != 0;
}

HRESULT
GxGetAutoRotation(
    _Out_ wgd::DisplayOrientations *Value) noexcept
{
    ORIENTATION_PREFERENCE Preference = ORIENTATION_PREFERENCE_NONE;

    *Value = wgd::DisplayOrientations_None;
    if (!GetDisplayAutoRotationPreferences(&Preference))
    {
        const DWORD Error = GetLastError();
        return Error ? HRESULT_FROM_WIN32(Error) : S_OK;
    }
    *Value = static_cast<wgd::DisplayOrientations>(static_cast<UINT>(Preference) & 0xF);
    return S_OK;
}

HRESULT
GxPutAutoRotation(
    _In_ wgd::DisplayOrientations Value) noexcept
{
    if (!SetDisplayAutoRotationPreferences(static_cast<ORIENTATION_PREFERENCE>(ToOrientationBits(Value))))
    {
        const DWORD Error = GetLastError();
        return Error ? HRESULT_FROM_WIN32(Error) : S_OK;
    }
    return S_OK;
}

HRESULT
GxThreadCoreWindow(
    _Outptr_result_maybenull_ wuc::ICoreWindow **Window) noexcept
{
    rt::ComPtr<wuc::ICoreWindowStatic> Statics;
    HSTRING_HEADER Header;
    HSTRING Name;

    *Window = nullptr;
    HRESULT Status = WindowsCreateStringReference(RuntimeClass_Windows_UI_Core_CoreWindow,
                                                  ARRAYSIZE(RuntimeClass_Windows_UI_Core_CoreWindow) - 1, &Header, &Name);
    if (SUCCEEDED(Status))
        Status = RoGetActivationFactory(Name, __uuidof(wuc::ICoreWindowStatic), Statics.PutVoid());
    if (SUCCEEDED(Status))
        Status = Statics->GetForCurrentThread(Window);
    return Status;
}

HRESULT
GxThreadDispatcherQueue(
    _Outptr_result_maybenull_ ws::IDispatcherQueue **Queue) noexcept
{
    rt::ComPtr<ws::IDispatcherQueueStatics> Statics;
    HSTRING_HEADER Header;
    HSTRING Name;

    *Queue = nullptr;
    HRESULT Status = WindowsCreateStringReference(RuntimeClass_Windows_System_DispatcherQueue,
                                                  ARRAYSIZE(RuntimeClass_Windows_System_DispatcherQueue) - 1, &Header, &Name);
    if (SUCCEEDED(Status))
        Status = RoGetActivationFactory(Name, __uuidof(ws::IDispatcherQueueStatics), Statics.PutVoid());
    if (SUCCEEDED(Status))
        Status = Statics->GetForCurrentThread(Queue);
    if (SUCCEEDED(Status) && !*Queue)
        Status = E_NOTIMPL;
    return Status;
}

namespace
{
    VOID
    CALLBACK
    PoolWork(
        _Inout_ PTP_CALLBACK_INSTANCE Instance,
        _In_ PVOID Context)
    {
        UNREFERENCED_PARAMETER(Instance);
        std::unique_ptr<std::function<VOID()>> Work(static_cast<std::function<VOID()> *>(Context));
        (*Work)();
    }
}

/* Runs Work later on the queue, else on the CoreWindow's dispatcher, else on the thread pool */
HRESULT
GxPost(
    _In_opt_ ws::IDispatcherQueue *Queue,
    _In_opt_ wuc::ICoreWindow *Window,
    _In_ std::function<VOID()> Work) noexcept
{
    auto Run = [Work]() -> HRESULT
    {
        Work();
        return S_OK;
    };

    if (Queue)
    {
        rt::ComPtr<ws::IDispatcherQueueHandler> Handler = rt::MakeDelegate<ws::IDispatcherQueueHandler>(Run);
        boolean Queued = FALSE;
        if (!Handler)
            return E_OUTOFMEMORY;
        return Queue->TryEnqueue(Handler.Get(), &Queued);
    }

    if (Window)
    {
        rt::ComPtr<wuc::ICoreDispatcher> Dispatcher;
        rt::ComPtr<wf::IAsyncAction> Action;
        HRESULT Status = Window->get_Dispatcher(Dispatcher.Put());
        if (FAILED(Status))
            return Status;
        rt::ComPtr<wuc::IDispatchedHandler> Handler = rt::MakeDelegate<wuc::IDispatchedHandler>(Run);
        if (!Handler)
            return E_OUTOFMEMORY;
        return Dispatcher->RunAsync(wuc::CoreDispatcherPriority_Normal, Handler.Get(), Action.Put());
    }

    std::function<VOID()> *Pending = new (std::nothrow) std::function<VOID()>(std::move(Work));
    if (!Pending)
        return E_OUTOFMEMORY;
    if (!TrySubmitThreadpoolCallback(PoolWork, Pending, nullptr))
    {
        delete Pending;
        return HRESULT_FROM_WIN32(GetLastError());
    }
    return S_OK;
}
