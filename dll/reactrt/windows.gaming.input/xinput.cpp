/*
 * PROJECT:     ReactOS Windows.Gaming.Input
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Gamepads from XInput slots
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "gaminginput.hpp"
#include "resource.h"
#include <xinput.h>

#ifndef XINPUT_CAPS_WIRELESS
#define XINPUT_CAPS_WIRELESS 0x0002
#endif

namespace
{
    /* What xinput1_4 hands out by ordinal 108 besides the capabilities */
    struct GI_XINPUT_IDENTITY
    {
        XINPUT_CAPABILITIES Capabilities;
        WORD VendorId;
        WORD ProductId;
        WORD Revision;
        WORD Reserved;
        DWORD Reserved2;
    };

    typedef DWORD (WINAPI *PFN_GET_STATE)(DWORD, XINPUT_STATE *);
    typedef DWORD (WINAPI *PFN_SET_STATE)(DWORD, XINPUT_VIBRATION *);
    typedef DWORD (WINAPI *PFN_GET_CAPABILITIES)(DWORD, DWORD, XINPUT_CAPABILITIES *);
    typedef DWORD (WINAPI *PFN_GET_BATTERY)(DWORD, BYTE, XINPUT_BATTERY_INFORMATION *);
    typedef DWORD (WINAPI *PFN_GET_IDENTITY)(DWORD, DWORD, DWORD, GI_XINPUT_IDENTITY *);

    struct XINPUT_API
    {
        PFN_GET_STATE GetState;
        PFN_SET_STATE SetState;
        PFN_GET_CAPABILITIES GetCapabilities;
        PFN_GET_BATTERY GetBattery;
        PFN_GET_IDENTITY GetIdentity;
    };

    /* Filled once by GiLoadXInput; GetState stays null when there is no xinput1_4 */
    XINPUT_API Api;

    const XINPUT_API &
    XInput()
    {
        return Api;
    }

    /* The pad's buttons in RawGameController order, with the labels Windows gives an Xbox 360 pad */
    struct PAD_BUTTON_INFO
    {
        WORD Mask;
        wgi::GameControllerButtonLabel Label;
    };

    const PAD_BUTTON_INFO PadButtons[] = {
        { XINPUT_GAMEPAD_A, wgi::GameControllerButtonLabel_XboxA },
        { XINPUT_GAMEPAD_B, wgi::GameControllerButtonLabel_XboxB },
        { XINPUT_GAMEPAD_X, wgi::GameControllerButtonLabel_XboxX },
        { XINPUT_GAMEPAD_Y, wgi::GameControllerButtonLabel_XboxY },
        { XINPUT_GAMEPAD_LEFT_SHOULDER, wgi::GameControllerButtonLabel_XboxLeftBumper },
        { XINPUT_GAMEPAD_RIGHT_SHOULDER, wgi::GameControllerButtonLabel_XboxRightBumper },
        { XINPUT_GAMEPAD_BACK, wgi::GameControllerButtonLabel_XboxBack },
        { XINPUT_GAMEPAD_START, wgi::GameControllerButtonLabel_XboxStart },
        { XINPUT_GAMEPAD_LEFT_THUMB, wgi::GameControllerButtonLabel_XboxLeftStickButton },
        { XINPUT_GAMEPAD_RIGHT_THUMB, wgi::GameControllerButtonLabel_XboxRightStickButton },
        { XINPUT_GAMEPAD_DPAD_UP, wgi::GameControllerButtonLabel_XboxUp },
        { XINPUT_GAMEPAD_DPAD_RIGHT, wgi::GameControllerButtonLabel_XboxRight },
        { XINPUT_GAMEPAD_DPAD_DOWN, wgi::GameControllerButtonLabel_XboxDown },
        { XINPUT_GAMEPAD_DPAD_LEFT, wgi::GameControllerButtonLabel_XboxLeft },
    };

    /* A stick reads 0 at full negative and 1 at full positive, as the XUSB driver's report does */
    DOUBLE
    StickValue(
        _In_ SHORT Value)
    {
        return (static_cast<INT>(Value) + 32768) / 65535.0;
    }

    /* Keeps a level to one byte's worth of motor speed, treating anything outside 0 to 1 as off */
    WORD
    MotorSpeed(
        _In_ DOUBLE Level)
    {
        if (!(Level > 0.0))
            return 0;
        if (Level >= 1.0)
            return 0xffff;
        return static_cast<WORD>(Level * 65535.0);
    }

    class XInputPad final : public GiDevice
    {
    public:
        XInputPad(
            _In_ DWORD Slot,
            _In_ const XINPUT_CAPABILITIES &Capabilities) : m_Slot(Slot)
        {
            WCHAR Name[128];

            Key = GI_XINPUT_PREFIX + std::to_wstring(Slot);
            NonRoamableId = L"XInput\\" + std::to_wstring(Slot);
            if (LoadStringW(GiInstance(), IDS_XBOX360_CONTROLLER, Name, ARRAYSIZE(Name)))
                DisplayName = Name;
            Wireless = (Capabilities.Flags & XINPUT_CAPS_WIRELESS) != 0;
            m_Pad = Capabilities.SubType == XINPUT_DEVSUBTYPE_GAMEPAD;
            ButtonCount = ARRAYSIZE(PadButtons);
            AxisCount = 6;
            SwitchCount = 0;

            GI_XINPUT_IDENTITY Identity = {};
            if (XInput().GetIdentity && XInput().GetIdentity(1, Slot, 0, &Identity) == ERROR_SUCCESS)
            {
                VendorId = Identity.VendorId;
                ProductId = Identity.ProductId;
            }
        }

        BOOL
        IsGamepad() const override
        {
            return m_Pad;
        }

        wgi::GameControllerButtonLabel
        ButtonLabel(
            _In_ INT32 Index) const override
        {
            if (Index < 0 || Index >= static_cast<INT32>(ARRAYSIZE(PadButtons)))
                return wgi::GameControllerButtonLabel_None;
            return PadButtons[Index].Label;
        }

        /* Reads the slot; a new packet number moves the timestamp, a failed read keeps the last state */
        void
        ReadRaw(
            _Out_ GI_RAW_READING &Reading) override
        {
            XINPUT_STATE State;
            XINPUT_GAMEPAD Pad;
            UINT64 Timestamp;

            {
                std::scoped_lock Hold(m_Lock);
                if (XInput().GetState(m_Slot, &State) == ERROR_SUCCESS && (!m_Timestamp || State.dwPacketNumber != m_Packet))
                {
                    m_Packet = State.dwPacketNumber;
                    m_State = State.Gamepad;
                    m_Timestamp = GiMicroseconds();
                }
                Pad = m_State;
                Timestamp = m_Timestamp;
            }

            Reading.Buttons.resize(ARRAYSIZE(PadButtons));
            for (size_t Index = 0; Index < ARRAYSIZE(PadButtons); Index++)
                Reading.Buttons[Index] = (Pad.wButtons & PadButtons[Index].Mask) ? TRUE : FALSE;
            Reading.Switches.clear();
            Reading.Axes = { StickValue(Pad.sThumbLY), StickValue(Pad.sThumbLX), StickValue(Pad.sThumbRY),
                             StickValue(Pad.sThumbRX), Pad.bLeftTrigger / 255.0, Pad.bRightTrigger / 255.0 };
            Reading.Timestamp = Timestamp;
        }

        /* XInput drives the two body motors; the trigger motors have no XInput path */
        void
        SetVibration(
            _In_ const wgi::GamepadVibration &Vibration) override
        {
            XINPUT_VIBRATION Motors = { MotorSpeed(Vibration.LeftMotor), MotorSpeed(Vibration.RightMotor) };
            if (XInput().SetState)
                XInput().SetState(m_Slot, &Motors);
        }

        /* XInput's four levels become levels 1 to 4; XUSB devices never report charging */
        GI_BATTERY
        Battery() override
        {
            GI_BATTERY Result;
            XINPUT_BATTERY_INFORMATION Information = {};

            if (XInput().GetBattery && XInput().GetBattery(m_Slot, BATTERY_DEVTYPE_GAMEPAD, &Information) == ERROR_SUCCESS &&
                Information.BatteryLevel <= BATTERY_LEVEL_FULL)
            {
                Result.Level = Information.BatteryLevel + 1;
            }
            return Result;
        }

    private:
        DWORD m_Slot;
        BOOL m_Pad = FALSE;
        std::mutex m_Lock;
        DWORD m_Packet = 0;
        XINPUT_GAMEPAD m_State = {};
        UINT64 m_Timestamp = 0;
    };
}

void
GiLoadXInput(VOID) noexcept
{
    HMODULE Module = LoadLibraryW(L"xinput1_4.dll");
    if (!Module)
        return;

    XINPUT_API Loaded = {};
    Loaded.GetState = reinterpret_cast<PFN_GET_STATE>(GetProcAddress(Module, "XInputGetState"));
    Loaded.SetState = reinterpret_cast<PFN_SET_STATE>(GetProcAddress(Module, "XInputSetState"));
    Loaded.GetCapabilities = reinterpret_cast<PFN_GET_CAPABILITIES>(GetProcAddress(Module, "XInputGetCapabilities"));
    Loaded.GetBattery = reinterpret_cast<PFN_GET_BATTERY>(GetProcAddress(Module, "XInputGetBatteryInformation"));
    Loaded.GetIdentity = reinterpret_cast<PFN_GET_IDENTITY>(GetProcAddress(Module, MAKEINTRESOURCEA(108)));
    if (Loaded.GetState && Loaded.GetCapabilities)
        Api = Loaded;
}

BOOL
GiXInputAvailable(VOID) noexcept
{
    return XInput().GetState != nullptr;
}

void
GiScanXInput(
    _In_ std::span<const std::wstring> Known,
    _Inout_ std::vector<std::wstring> &Present,
    _Inout_ std::vector<std::shared_ptr<GiDevice>> &Found)
{
    if (!GiXInputAvailable())
        return;

    for (DWORD Slot = 0; Slot < XUSER_MAX_COUNT; Slot++)
    {
        XINPUT_CAPABILITIES Capabilities = {};
        if (XInput().GetCapabilities(Slot, 0, &Capabilities) != ERROR_SUCCESS)
            continue;

        const std::wstring Key = GI_XINPUT_PREFIX + std::to_wstring(Slot);
        Present.push_back(Key);
        if (std::find(Known.begin(), Known.end(), Key) == Known.end())
            Found.push_back(std::make_shared<XInputPad>(Slot, Capabilities));
    }
}
