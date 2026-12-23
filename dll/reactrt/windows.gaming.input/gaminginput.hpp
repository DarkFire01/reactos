/*
 * PROJECT:     ReactOS Windows.Gaming.Input
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations of Windows.Gaming.Input.dll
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
#include <winstring.h>

#include <windows.foundation.h>
#include <windows.foundation.collections.h>
#include <windows.system.h>
#include <windows.devices.haptics.h>
#include <windows.devices.power.h>
#include <windows.gaming.input.forcefeedback.h>
#include <windows.gaming.input.h>
#include <windows.gaming.input.custom.h>
#include <windows.gaming.input.preview.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <vector>

#include <rt/foundation.hpp>
#include <rt/object.hpp>
#include <rt/module.hpp>
#include <rt/event.hpp>

namespace wf = ABI::Windows::Foundation;
namespace wfc = ABI::Windows::Foundation::Collections;
namespace wfn = ABI::Windows::Foundation::Numerics;
namespace wgi = ABI::Windows::Gaming::Input;
namespace wgf = ABI::Windows::Gaming::Input::ForceFeedback;
namespace wgc = ABI::Windows::Gaming::Input::Custom;
namespace wgp = ABI::Windows::Gaming::Input::Preview;
namespace wdh = ABI::Windows::Devices::Haptics;
namespace wdp = ABI::Windows::Devices::Power;
namespace ws = ABI::Windows::System;

/* What Windows returns when an effect is used before a motor loaded it */
#define GI_E_EFFECT_NOT_LOADED ((HRESULT)0x86854003L)

/* The runtime classes a device can show up as */
enum GI_KIND
{
    GiKindRaw = 0,
    GiKindGamepad,
    GiKindNavigation,
    GiKindArcadeStick,
    GiKindFlightStick,
    GiKindRacingWheel,
    GiKindCount
};

/* One reading of a device in RawGameController's terms */
struct GI_RAW_READING
{
    std::vector<boolean> Buttons;
    std::vector<wgi::GameControllerSwitchPosition> Switches;
    std::vector<DOUBLE> Axes;
    UINT64 Timestamp = 0;
};

/* Battery state as the controllers report it; Level 0 means none */
struct GI_BATTERY
{
    UINT Level = 0;
    BOOL Charging = FALSE;
};

/*
 * An input device behind one or more controller objects. Each source (XInput, HID) fills the fixed
 * description when it is made and implements the reading.
 */
class GiDevice
{
public:
    virtual ~GiDevice() = default;

    /* Matches the device between two enumerations */
    std::wstring Key;
    std::wstring DisplayName;
    std::wstring NonRoamableId;
    UINT16 VendorId = 0;
    UINT16 ProductId = 0;
    BOOL Wireless = FALSE;
    INT32 ButtonCount = 0;
    INT32 AxisCount = 0;
    INT32 SwitchCount = 0;

    /* TRUE for an XInput gamepad, which also shows up as Gamepad and UINavigationController */
    virtual BOOL
    IsGamepad() const
    {
        return FALSE;
    }

    virtual wgi::GameControllerButtonLabel
    ButtonLabel(
        _In_ INT32 Index) const
    {
        UNREFERENCED_PARAMETER(Index);
        return wgi::GameControllerButtonLabel_None;
    }

    virtual wgi::GameControllerSwitchKind
    SwitchKind(
        _In_ INT32 Index) const
    {
        UNREFERENCED_PARAMETER(Index);
        return wgi::GameControllerSwitchKind_EightWay;
    }

    virtual void
    ReadRaw(
        _Out_ GI_RAW_READING &Reading) = 0;

    virtual void
    SetVibration(
        _In_ const wgi::GamepadVibration &Vibration)
    {
        UNREFERENCED_PARAMETER(Vibration);
    }

    virtual GI_BATTERY
    Battery()
    {
        return GI_BATTERY();
    }

    /* Stops the device's I/O once it is gone; the objects keep their last reading */
    virtual void
    Close()
    {
    }
};

/* Lets an object of this module find the device behind a controller another class handed out */
struct __declspec(uuid("6b195859-886f-4596-b636-e99bc8677984")) __declspec(novtable) IGiControllerSource : IInspectable
{
    virtual GiDevice *STDMETHODCALLTYPE Device() = 0;
};

/* This module, for its resources and window class */
HINSTANCE
GiInstance(VOID) noexcept;

/* Microseconds on the performance counter clock, the unit of reading timestamps */
UINT64
GiMicroseconds(VOID) noexcept;

/* Keys of each source start with these, so a scan of one source only drops its own devices */
#define GI_XINPUT_PREFIX L"xinput:"
#define GI_HID_PREFIX L"hid:"

/*
 * Device sources. Each adds the keys of the devices it sees to Present and makes a device for every
 * key that is not Known yet.
 */
void
GiScanXInput(
    _In_ std::span<const std::wstring> Known,
    _Inout_ std::vector<std::wstring> &Present,
    _Inout_ std::vector<std::shared_ptr<GiDevice>> &Found);

void
GiScanHid(
    _In_ std::span<const std::wstring> Known,
    _Inout_ std::vector<std::wstring> &Present,
    _Inout_ std::vector<std::shared_ptr<GiDevice>> &Found);

/* The HID device interface class */
GUID
GiHidInterface(VOID) noexcept;

/* Loads xinput1_4 on the watcher thread, before any device exists */
void
GiLoadXInput(VOID) noexcept;

/* TRUE once XInput was found, so the watcher polls its slots */
BOOL
GiXInputAvailable(VOID) noexcept;

/* Device manager */
void
GiStartDevices(VOID) noexcept;

BOOL
GiDevicesStarted(VOID) noexcept;

HRESULT
GiGetControllers(
    _In_ GI_KIND Kind,
    _Outptr_ IInspectable **View) noexcept;

HRESULT
GiFromGameController(
    _In_ GI_KIND Kind,
    _In_opt_ wgi::IGameController *Controller,
    _In_ REFIID Iid,
    _Outptr_result_maybenull_ void **Result) noexcept;

/* Controller objects */
HRESULT
GiCreateController(
    _In_ GI_KIND Kind,
    _In_ const std::shared_ptr<GiDevice> &Device,
    _Outptr_ IInspectable **Controller) noexcept;

/* Read only views of a fixed list */
HRESULT
GiCreateView(
    _In_ GI_KIND Kind,
    _In_ std::span<const rt::ComPtr<IInspectable>> Items,
    _Outptr_ IInspectable **View) noexcept;

HRESULT
GiCreateEmptyMotors(
    _Outptr_ wfc::IVectorView<wgf::ForceFeedbackMotor *> **View) noexcept;

HRESULT
GiCreateEmptyHaptics(
    _Outptr_ wfc::IVectorView<wdh::SimpleHapticsController *> **View) noexcept;

/* Added and Removed of every class */
template <class T>
struct GiEvents
{
    /* Never freed, so no handler is released while the process exits */
    static inline rt::EventSource<wf::IEventHandler<T *>> &Added = *new rt::EventSource<wf::IEventHandler<T *>>();
    static inline rt::EventSource<wf::IEventHandler<T *>> &Removed = *new rt::EventSource<wf::IEventHandler<T *>>();
};

void
GiRaiseChange(
    _In_ GI_KIND Kind,
    _In_ BOOL Added,
    _In_ IInspectable *Controller);

/* Activation factories, one per class */
HRESULT GiCreateRawGameControllerFactory(IActivationFactory **Factory) noexcept;
HRESULT GiCreateGamepadFactory(IActivationFactory **Factory) noexcept;
HRESULT GiCreateUINavigationControllerFactory(IActivationFactory **Factory) noexcept;
HRESULT GiCreateArcadeStickFactory(IActivationFactory **Factory) noexcept;
HRESULT GiCreateFlightStickFactory(IActivationFactory **Factory) noexcept;
HRESULT GiCreateRacingWheelFactory(IActivationFactory **Factory) noexcept;
HRESULT GiCreateConditionForceEffectFactory(IActivationFactory **Factory) noexcept;
HRESULT GiCreateConstantForceEffectFactory(IActivationFactory **Factory) noexcept;
HRESULT GiCreatePeriodicForceEffectFactory(IActivationFactory **Factory) noexcept;
HRESULT GiCreateRampForceEffectFactory(IActivationFactory **Factory) noexcept;
HRESULT GiCreateFactoryManagerFactory(IActivationFactory **Factory) noexcept;
HRESULT GiCreateProviderInfoFactory(IActivationFactory **Factory) noexcept;
HRESULT GiCreateLegacyGipFactory(IActivationFactory **Factory) noexcept;
