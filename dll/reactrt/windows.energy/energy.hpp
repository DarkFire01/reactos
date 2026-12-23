/*
 * PROJECT:     ReactOS Windows Energy Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations of Windows.Energy.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#undef WIN32_NO_STATUS
#include <ntstatus.h>
#include <winerror.h>
#include <objbase.h>
#include <roapi.h>
#include <roerrorapi.h>
#include <winstring.h>

#define NTOS_MODE_USER
extern "C"
{
#include <ndk/pofuncs.h>
}

#include <windows.foundation.h>

#include <rt/foundation.hpp>
#include <rt/object.hpp>
#include <rt/module.hpp>
#include <rt/event.hpp>

#include "resource.h"

namespace wf = ABI::Windows::Foundation;

/* EventHandler`1<Object>, the delegate of every PowerManager event */
namespace ABI::Windows::Foundation
{
    template <>
    struct __declspec(uuid("c50898f6-c536-5f47-8583-8b2c2438a13b")) __declspec(novtable) IEventHandler<IInspectable *>
        : IEventHandler_impl<IInspectable *>
    {
    };
}

using EnHandler = wf::IEventHandler<IInspectable *>;

/* Windows.System.Power as the ABI lays it out */
namespace ABI::Windows::System::Power
{
    enum BatteryStatus : int
    {
        BatteryStatus_NotPresent = 0,
        BatteryStatus_Discharging = 1,
        BatteryStatus_Idle = 2,
        BatteryStatus_Charging = 3
    };

    enum EnergySaverStatus : int
    {
        EnergySaverStatus_Disabled = 0,
        EnergySaverStatus_Off = 1,
        EnergySaverStatus_On = 2
    };

    enum EnergySaverStatus2 : int
    {
        EnergySaverStatus2_Unknown = 0,
        EnergySaverStatus2_Off = 1,
        EnergySaverStatus2_Standard = 2,
        EnergySaverStatus2_HighSavings = 3
    };

    enum PowerSupplyStatus : int
    {
        PowerSupplyStatus_NotPresent = 0,
        PowerSupplyStatus_Inadequate = 1,
        PowerSupplyStatus_Adequate = 2
    };

    struct __declspec(uuid("1394825d-62ce-4364-98d5-aa28c7fbd15b")) __declspec(novtable) IPowerManagerStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_EnergySaverStatus(EnergySaverStatus *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_EnergySaverStatusChanged(EnHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_EnergySaverStatusChanged(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_BatteryStatus(BatteryStatus *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_BatteryStatusChanged(EnHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_BatteryStatusChanged(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_PowerSupplyStatus(PowerSupplyStatus *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_PowerSupplyStatusChanged(EnHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_PowerSupplyStatusChanged(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_RemainingChargePercent(INT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_RemainingChargePercentChanged(EnHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_RemainingChargePercentChanged(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_RemainingDischargeTime(wf::TimeSpan *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_RemainingDischargeTimeChanged(EnHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_RemainingDischargeTimeChanged(EventRegistrationToken Token) = 0;
    };

    struct __declspec(uuid("67a446c3-4f2e-5d56-b2e8-7707c264745b")) __declspec(novtable) IPowerManagerStatics2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_EnergySaverStatus2(EnergySaverStatus2 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsEnergySaverStatus2Supported(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_EnergySaverStatus2Changed(EnHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_EnergySaverStatus2Changed(EventRegistrationToken Token) = 0;
    };
}

/* Windows.System.Display as the ABI lays it out */
namespace ABI::Windows::System::Display
{
    struct __declspec(uuid("e5732044-f49f-4b60-8dd4-5e7e3a632ac0")) __declspec(novtable) IDisplayRequest : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE RequestActive() = 0;
        virtual HRESULT STDMETHODCALLTYPE RequestRelease() = 0;
    };
}

/* kernel32 exports the power request calls, the SDK headers here do not declare them */
#ifndef POWER_REQUEST_CONTEXT_VERSION
#define POWER_REQUEST_CONTEXT_VERSION 0
#define POWER_REQUEST_CONTEXT_SIMPLE_STRING 0x00000001
#define POWER_REQUEST_CONTEXT_DETAILED_STRING 0x00000002

typedef enum _POWER_REQUEST_TYPE
{
    PowerRequestDisplayRequired,
    PowerRequestSystemRequired,
    PowerRequestAwayModeRequired,
    PowerRequestExecutionRequired
} POWER_REQUEST_TYPE, *PPOWER_REQUEST_TYPE;
#endif

extern "C"
{
    HANDLE
    WINAPI
    PowerCreateRequest(
        _In_ PREASON_CONTEXT Context);

    BOOL
    WINAPI
    PowerSetRequest(
        _In_ HANDLE PowerRequest,
        _In_ POWER_REQUEST_TYPE RequestType);

    BOOL
    WINAPI
    PowerClearRequest(
        _In_ HANDLE PowerRequest,
        _In_ POWER_REQUEST_TYPE RequestType);
}

HINSTANCE
EnInstance(VOID) noexcept;

HRESULT
EnCreatePowerManagerFactory(
    _Outptr_ IActivationFactory **Factory) noexcept;

HRESULT
EnCreateDisplayRequestFactory(
    _Outptr_ IActivationFactory **Factory) noexcept;

/* True while the battery poll runs, which keeps the module loaded */
bool
EnPowerPolling(VOID) noexcept;
