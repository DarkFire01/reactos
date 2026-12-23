/*
 * PROJECT:     ReactOS Windows.Gaming.Input
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Raw game controllers from HID game controller collections
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "gaminginput.hpp"
#include "resource.h"
#include <setupapi.h>
extern "C" {
#include <hidsdi.h>
}

namespace
{
    /* A button or value of an input report, as the device describes it */
    struct CHANNEL
    {
        USAGE Page;
        USAGE Usage;
        USHORT Link;
        UCHAR ReportId;
        LONG Minimum;
        LONG Maximum;
        USHORT Bits;
    };

    /* The collections Windows takes as game controllers */
    BOOL
    IsGameCollection(
        _In_ USAGE Page,
        _In_ USAGE Usage)
    {
        switch (Page)
        {
            case HID_USAGE_PAGE_GENERIC:
                return Usage == HID_USAGE_GENERIC_JOYSTICK || Usage == HID_USAGE_GENERIC_GAMEPAD || Usage == 0x08;
            case HID_USAGE_PAGE_SIMULATION:
                return (Usage >= 0x01 && Usage <= 0x0c) || Usage == 0x20 || Usage == 0x21 || Usage == 0x24;
            case HID_USAGE_PAGE_GAME:
                return Usage >= 0x01 && Usage <= 0x03;
            default:
                return FALSE;
        }
    }

    /* Buttons on the button page, plus the start, select and pad keys of the desktop page */
    BOOL
    IsButtonUsage(
        _In_ USAGE Page,
        _In_ USAGE Usage)
    {
        if (Page == HID_USAGE_PAGE_BUTTON)
            return Usage != 0;
        if (Page == HID_USAGE_PAGE_GENERIC)
            return Usage == 0x3d || Usage == 0x3e || (Usage >= 0x90 && Usage <= 0x93);
        return FALSE;
    }

    /* Desktop axes and vectors, and every value of the simulation and game pages */
    BOOL
    IsAxisUsage(
        _In_ USAGE Page,
        _In_ USAGE Usage)
    {
        if (Page == HID_USAGE_PAGE_GENERIC)
            return (Usage >= HID_USAGE_GENERIC_X && Usage <= HID_USAGE_GENERIC_WHEEL) || (Usage >= 0x40 && Usage <= 0x48);
        return Page == HID_USAGE_PAGE_SIMULATION || Page == HID_USAGE_PAGE_GAME;
    }

    /* A hat is a switch when it has two, four or eight positions */
    BOOL
    IsSwitch(
        _In_ const CHANNEL &Channel)
    {
        const LONG Positions = Channel.Maximum - Channel.Minimum + 1;
        return Channel.Page == HID_USAGE_PAGE_GENERIC && Channel.Usage == HID_USAGE_GENERIC_HATSWITCH &&
               (Positions == 2 || Positions == 4 || Positions == 8);
    }

    /* Buttons of the button page come first, then the rest by page; values go by collection, page, usage */
    BOOL
    ButtonBefore(
        _In_ const CHANNEL &Left,
        _In_ const CHANNEL &Right)
    {
        const UINT LeftPage = Left.Page == HID_USAGE_PAGE_BUTTON ? 0 : Left.Page + 1;
        const UINT RightPage = Right.Page == HID_USAGE_PAGE_BUTTON ? 0 : Right.Page + 1;
        if (LeftPage != RightPage)
            return LeftPage < RightPage;
        return Left.Usage < Right.Usage;
    }

    BOOL
    ValueBefore(
        _In_ const CHANNEL &Left,
        _In_ const CHANNEL &Right)
    {
        if (Left.Link != Right.Link)
            return Left.Link < Right.Link;
        if (Left.Page != Right.Page)
            return Left.Page < Right.Page;
        return Left.Usage < Right.Usage;
    }

    std::wstring
    Upper(
        _In_ std::wstring Text)
    {
        CharUpperBuffW(Text.data(), static_cast<DWORD>(Text.size()));
        return Text;
    }

    /* A name given to the device under GameInput\Devices, current user first */
    std::wstring
    RegisteredName(
        _In_ UINT16 Vendor,
        _In_ UINT16 Product)
    {
        static const struct
        {
            HKEY Root;
            const wchar_t *Path;
        } Places[] = {
            { HKEY_CURRENT_USER, L"SOFTWARE\\Microsoft\\GameInput\\Devices\\" },
            { HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\GameInput\\Devices\\" },
        };
        WCHAR Id[16];
        swprintf_s(Id, ARRAYSIZE(Id), L"%04X%04X", Vendor, Product);

        for (const auto &Place : Places)
        {
            WCHAR Name[256];
            DWORD Size = sizeof(Name);
            const std::wstring Key = std::wstring(Place.Path) + Id;
            if (RegGetValueW(Place.Root, Key.c_str(), L"Description", RRF_RT_REG_SZ, nullptr, Name, &Size) == ERROR_SUCCESS && Name[0])
                return Name;
        }
        return std::wstring();
    }

    std::wstring
    DeviceProperty(
        _In_ HDEVINFO Set,
        _In_ SP_DEVINFO_DATA &Device,
        _In_ DWORD Property)
    {
        WCHAR Text[256];
        if (SetupDiGetDeviceRegistryPropertyW(Set, &Device, Property, nullptr, reinterpret_cast<BYTE *>(Text), sizeof(Text) - sizeof(WCHAR), nullptr))
        {
            Text[ARRAYSIZE(Text) - 1] = UNICODE_NULL;
            return Text;
        }
        return std::wstring();
    }

    class HidController final : public GiDevice
    {
    public:
        ~HidController() override
        {
            Close();
            if (m_Data)
                HidD_FreePreparsedData(m_Data);
            if (m_File != INVALID_HANDLE_VALUE)
                CloseHandle(m_File);
            if (m_Stop)
                CloseHandle(m_Stop);
        }

        /* Opens the collection and works out its layout; FALSE for anything that is not a game controller */
        BOOL
        Open(
            _In_ const std::wstring &Path,
            _In_ HDEVINFO Set,
            _In_ SP_DEVINFO_DATA &Device)
        {
            m_File = CreateFileW(Path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                 FILE_FLAG_OVERLAPPED, nullptr);
            if (m_File == INVALID_HANDLE_VALUE)
            {
                m_File = CreateFileW(Path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                     FILE_FLAG_OVERLAPPED, nullptr);
            }
            if (m_File == INVALID_HANDLE_VALUE)
                return FALSE;

            if (!HidD_GetPreparsedData(m_File, &m_Data) || HidP_GetCaps(m_Data, &m_Caps) != HIDP_STATUS_SUCCESS ||
                !IsGameCollection(m_Caps.UsagePage, m_Caps.Usage) || !m_Caps.InputReportByteLength)
            {
                return FALSE;
            }

            ReadLayout();

            HIDD_ATTRIBUTES Attributes = { sizeof(Attributes) };
            if (HidD_GetAttributes(m_File, &Attributes))
            {
                VendorId = Attributes.VendorID;
                ProductId = Attributes.ProductID;
            }

            NonRoamableId = Path;
            DisplayName = RegisteredName(VendorId, ProductId);
            if (DisplayName.empty())
                DisplayName = DeviceProperty(Set, Device, SPDRP_FRIENDLYNAME);
            if (DisplayName.empty())
                DisplayName = DeviceProperty(Set, Device, SPDRP_DEVICEDESC);
            if (DisplayName.empty())
            {
                WCHAR Product[128] = L"";
                if (HidD_GetProductString(m_File, Product, sizeof(Product) - sizeof(WCHAR)))
                    DisplayName = Product;
            }
            if (DisplayName.empty())
            {
                WCHAR Fallback[128];
                if (LoadStringW(GiInstance(), IDS_HID_CONTROLLER, Fallback, ARRAYSIZE(Fallback)))
                    DisplayName = Fallback;
            }

            m_Stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (!m_Stop)
                return FALSE;
            m_Reader = CreateThread(nullptr, 0, ReadThread, this, 0, nullptr);
            return m_Reader != nullptr;
        }

        wgi::GameControllerSwitchKind
        SwitchKind(
            _In_ INT32 Index) const override
        {
            const LONG Positions = m_Switches[Index].Maximum - m_Switches[Index].Minimum + 1;
            if (Positions == 2)
                return wgi::GameControllerSwitchKind_TwoWay;
            if (Positions == 4)
                return wgi::GameControllerSwitchKind_FourWay;
            return wgi::GameControllerSwitchKind_EightWay;
        }

        void
        ReadRaw(
            _Out_ GI_RAW_READING &Reading) override
        {
            std::scoped_lock Hold(m_Lock);
            Reading.Buttons = m_ButtonState;
            Reading.Switches = m_SwitchState;
            Reading.Axes = m_AxisState;
            Reading.Timestamp = m_Timestamp;
        }

        void
        Close() override
        {
            if (m_Reader)
            {
                SetEvent(m_Stop);
                WaitForSingleObject(m_Reader, INFINITE);
                CloseHandle(m_Reader);
                m_Reader = nullptr;
            }
        }

    private:
        /* Splits the input report into buttons, switches and axes in the order Windows lists them */
        void
        ReadLayout()
        {
            USHORT Count = m_Caps.NumberInputButtonCaps;
            std::vector<HIDP_BUTTON_CAPS> Buttons(Count);
            if (Count && HidP_GetButtonCaps(HidP_Input, Buttons.data(), &Count, m_Data) == HIDP_STATUS_SUCCESS)
            {
                for (USHORT Index = 0; Index < Count; Index++)
                {
                    const HIDP_BUTTON_CAPS &Cap = Buttons[Index];
                    const USAGE First = Cap.IsRange ? Cap.Range.UsageMin : Cap.NotRange.Usage;
                    const USAGE Last = Cap.IsRange ? Cap.Range.UsageMax : Cap.NotRange.Usage;
                    for (UINT Usage = First; Usage <= Last; Usage++)
                    {
                        if (IsButtonUsage(Cap.UsagePage, static_cast<USAGE>(Usage)))
                            AddUnique(m_Buttons, { Cap.UsagePage, static_cast<USAGE>(Usage), Cap.LinkCollection, Cap.ReportID, 0, 1, 1 });
                    }
                }
            }

            Count = m_Caps.NumberInputValueCaps;
            std::vector<HIDP_VALUE_CAPS> Values(Count);
            if (Count && HidP_GetValueCaps(HidP_Input, Values.data(), &Count, m_Data) == HIDP_STATUS_SUCCESS)
            {
                for (USHORT Index = 0; Index < Count; Index++)
                {
                    const HIDP_VALUE_CAPS &Cap = Values[Index];

                    /* A single usage repeated several times is an array, not an axis */
                    if (!Cap.IsRange && Cap.ReportCount > 1)
                        continue;

                    const USAGE First = Cap.IsRange ? Cap.Range.UsageMin : Cap.NotRange.Usage;
                    const USAGE Last = Cap.IsRange ? Cap.Range.UsageMax : Cap.NotRange.Usage;
                    LONG Minimum = Cap.LogicalMin;
                    LONG Maximum = Cap.LogicalMax;

                    /* A one byte maximum of 255 often comes back as -1 */
                    if (Maximum < Minimum && Minimum >= 0 && Cap.BitSize < 32)
                        Maximum = static_cast<LONG>((1UL << Cap.BitSize) - 1);

                    for (UINT Usage = First; Usage <= Last; Usage++)
                    {
                        CHANNEL Channel = { Cap.UsagePage, static_cast<USAGE>(Usage), Cap.LinkCollection, Cap.ReportID, Minimum, Maximum, Cap.BitSize };
                        if (IsSwitch(Channel))
                            AddUnique(m_Switches, Channel);
                        else if (IsAxisUsage(Channel.Page, Channel.Usage) && Maximum > Minimum)
                            AddUnique(m_Axes, Channel);
                    }
                }
            }

            std::sort(m_Buttons.begin(), m_Buttons.end(), ButtonBefore);
            std::sort(m_Switches.begin(), m_Switches.end(), ValueBefore);
            std::sort(m_Axes.begin(), m_Axes.end(), ValueBefore);

            ButtonCount = static_cast<INT32>(m_Buttons.size());
            SwitchCount = static_cast<INT32>(m_Switches.size());
            AxisCount = static_cast<INT32>(m_Axes.size());
            m_ButtonState.assign(m_Buttons.size(), FALSE);
            m_SwitchState.assign(m_Switches.size(), wgi::GameControllerSwitchPosition_Center);
            m_AxisState.assign(m_Axes.size(), 0.0);

            for (const CHANNEL &Channel : m_Buttons)
                m_ReportIds |= Channel.ReportId != 0;
            for (const CHANNEL &Channel : m_Axes)
                m_ReportIds |= Channel.ReportId != 0;
            for (const CHANNEL &Channel : m_Switches)
                m_ReportIds |= Channel.ReportId != 0;
        }

        static void
        AddUnique(
            _Inout_ std::vector<CHANNEL> &Channels,
            _In_ const CHANNEL &Channel)
        {
            for (const CHANNEL &Existing : Channels)
            {
                if (Existing.Page == Channel.Page && Existing.Usage == Channel.Usage && Existing.Link == Channel.Link)
                    return;
            }
            Channels.push_back(Channel);
        }

        BOOL
        InReport(
            _In_ const CHANNEL &Channel,
            _In_ UCHAR ReportId) const
        {
            return !m_ReportIds || Channel.ReportId == ReportId;
        }

        /* The raw value of a channel, sign extended when its range goes below zero */
        BOOL
        ReadValue(
            _In_ const CHANNEL &Channel,
            _In_ std::span<BYTE> Report,
            _Out_ LONG *Value) const
        {
            ULONG Raw = 0;
            if (HidP_GetUsageValue(HidP_Input, Channel.Page, Channel.Link, Channel.Usage, &Raw, m_Data, reinterpret_cast<PCHAR>(Report.data()),
                                   static_cast<ULONG>(Report.size())) != HIDP_STATUS_SUCCESS)
            {
                return FALSE;
            }
            if (Channel.Minimum < 0 && Channel.Bits > 0 && Channel.Bits < 32 && (Raw & (1UL << (Channel.Bits - 1))))
                Raw |= ~((1UL << Channel.Bits) - 1);
            *Value = static_cast<LONG>(Raw);
            return TRUE;
        }

        static wgi::GameControllerSwitchPosition
        HatPosition(
            _In_ const CHANNEL &Channel,
            _In_ LONG Value)
        {
            static const wgi::GameControllerSwitchPosition FourWay[] = {
                wgi::GameControllerSwitchPosition_Up, wgi::GameControllerSwitchPosition_Right,
                wgi::GameControllerSwitchPosition_Down, wgi::GameControllerSwitchPosition_Left
            };
            static const wgi::GameControllerSwitchPosition TwoWay[] = {
                wgi::GameControllerSwitchPosition_Up, wgi::GameControllerSwitchPosition_Down
            };

            if (Value < Channel.Minimum || Value > Channel.Maximum)
                return wgi::GameControllerSwitchPosition_Center;

            const LONG Step = Value - Channel.Minimum;
            switch (Channel.Maximum - Channel.Minimum + 1)
            {
                case 8:
                    return static_cast<wgi::GameControllerSwitchPosition>(wgi::GameControllerSwitchPosition_Up + Step);
                case 4:
                    return FourWay[Step];
                case 2:
                    return TwoWay[Step];
                default:
                    return wgi::GameControllerSwitchPosition_Center;
            }
        }

        void
        Parse(
            _In_ std::span<BYTE> Report)
        {
            const UCHAR ReportId = Report.empty() ? 0 : Report[0];
            const UINT64 Now = GiMicroseconds();
            std::vector<USAGE> Pressed;
            USAGE Page = 0;
            BOOL PageRead = FALSE;

            std::scoped_lock Hold(m_Lock);
            for (size_t Index = 0; Index < m_Buttons.size(); Index++)
            {
                const CHANNEL &Channel = m_Buttons[Index];
                if (!InReport(Channel, ReportId))
                    continue;

                /* Buttons are sorted by page, so each page is read once */
                if (!PageRead || Page != Channel.Page)
                {
                    ULONG Length = HidP_MaxUsageListLength(HidP_Input, Channel.Page, m_Data);
                    Pressed.assign(Length, 0);
                    Page = Channel.Page;
                    PageRead = TRUE;
                    if (HidP_GetUsages(HidP_Input, Channel.Page, 0, Pressed.data(), &Length, m_Data, reinterpret_cast<PCHAR>(Report.data()),
                                       static_cast<ULONG>(Report.size())) != HIDP_STATUS_SUCCESS)
                    {
                        Length = 0;
                    }
                    Pressed.resize(Length);
                }
                m_ButtonState[Index] = std::find(Pressed.begin(), Pressed.end(), Channel.Usage) != Pressed.end();
            }

            for (size_t Index = 0; Index < m_Switches.size(); Index++)
            {
                LONG Value;
                if (InReport(m_Switches[Index], ReportId) && ReadValue(m_Switches[Index], Report, &Value))
                    m_SwitchState[Index] = HatPosition(m_Switches[Index], Value);
            }

            for (size_t Index = 0; Index < m_Axes.size(); Index++)
            {
                const CHANNEL &Channel = m_Axes[Index];
                LONG Value;
                if (!InReport(Channel, ReportId) || !ReadValue(Channel, Report, &Value))
                    continue;
                const DOUBLE Scaled = (static_cast<DOUBLE>(Value) - Channel.Minimum) / (static_cast<DOUBLE>(Channel.Maximum) - Channel.Minimum);
                m_AxisState[Index] = std::clamp(Scaled, 0.0, 1.0);
            }
            m_Timestamp = Now;
        }

        /* Keeps one read pending until the device goes away or Close asks it to stop */
        static DWORD
        WINAPI
        ReadThread(
            _In_ LPVOID Parameter)
        {
            HidController *Self = static_cast<HidController *>(Parameter);
            OVERLAPPED Overlapped = {};
            std::vector<BYTE> Report(Self->m_Caps.InputReportByteLength);

            Overlapped.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (!Overlapped.hEvent)
                return 0;

            for (;;)
            {
                DWORD Done = 0;
                ResetEvent(Overlapped.hEvent);
                if (!ReadFile(Self->m_File, Report.data(), static_cast<DWORD>(Report.size()), nullptr, &Overlapped) &&
                    GetLastError() != ERROR_IO_PENDING)
                {
                    break;
                }

                const HANDLE Waits[] = { Self->m_Stop, Overlapped.hEvent };
                if (WaitForMultipleObjects(ARRAYSIZE(Waits), Waits, FALSE, INFINITE) != WAIT_OBJECT_0 + 1)
                {
                    CancelIo(Self->m_File);
                    GetOverlappedResult(Self->m_File, &Overlapped, &Done, TRUE);
                    break;
                }
                if (!GetOverlappedResult(Self->m_File, &Overlapped, &Done, FALSE))
                    break;
                try
                {
                    Self->Parse(std::span<BYTE>(Report.data(), Done));
                }
                catch (...)
                {
                }
            }

            CloseHandle(Overlapped.hEvent);
            return 0;
        }

        HANDLE m_File = INVALID_HANDLE_VALUE;
        PHIDP_PREPARSED_DATA m_Data = nullptr;
        HIDP_CAPS m_Caps = {};
        HANDLE m_Stop = nullptr;
        HANDLE m_Reader = nullptr;
        BOOL m_ReportIds = FALSE;
        std::vector<CHANNEL> m_Buttons;
        std::vector<CHANNEL> m_Switches;
        std::vector<CHANNEL> m_Axes;

        std::mutex m_Lock;
        std::vector<boolean> m_ButtonState;
        std::vector<wgi::GameControllerSwitchPosition> m_SwitchState;
        std::vector<DOUBLE> m_AxisState;
        UINT64 m_Timestamp = 0;
    };
}

GUID
GiHidInterface(VOID) noexcept
{
    GUID Interface;
    HidD_GetHidGuid(&Interface);
    return Interface;
}

/* Lists HID interfaces; XInput devices also have one, named with IG_, and are left to XInput */
void
GiScanHid(
    _In_ std::span<const std::wstring> Known,
    _Inout_ std::vector<std::wstring> &Present,
    _Inout_ std::vector<std::shared_ptr<GiDevice>> &Found)
{
    const GUID Hid = GiHidInterface();
    HDEVINFO Set = SetupDiGetClassDevsW(&Hid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (Set == INVALID_HANDLE_VALUE)
        return;

    SP_DEVICE_INTERFACE_DATA Interface = { sizeof(Interface) };
    for (DWORD Index = 0; SetupDiEnumDeviceInterfaces(Set, nullptr, &Hid, Index, &Interface); Index++)
    {
        DWORD Size = 0;
        SetupDiGetDeviceInterfaceDetailW(Set, &Interface, nullptr, 0, &Size, nullptr);
        if (Size < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W))
            continue;

        std::vector<BYTE> Buffer(Size);
        auto *Detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W *>(Buffer.data());
        SP_DEVINFO_DATA Device = { sizeof(Device) };
        Detail->cbSize = sizeof(*Detail);
        if (!SetupDiGetDeviceInterfaceDetailW(Set, &Interface, Detail, Size, nullptr, &Device))
            continue;

        const std::wstring Path = Detail->DevicePath;
        const std::wstring Key = GI_HID_PREFIX + Upper(Path);
        if (Key.find(L"IG_") != std::wstring::npos)
            continue;

        if (std::find(Known.begin(), Known.end(), Key) != Known.end())
        {
            Present.push_back(Key);
            continue;
        }

        auto Controller = std::make_shared<HidController>();
        if (!Controller->Open(Path, Set, Device))
            continue;
        Controller->Key = Key;
        Present.push_back(Key);
        Found.push_back(std::move(Controller));
    }

    SetupDiDestroyDeviceInfoList(Set);
}
