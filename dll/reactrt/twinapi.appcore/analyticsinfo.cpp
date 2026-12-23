/*
 * PROJECT:     ReactOS Application Model Core
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.System.Profile.AnalyticsInfo
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "appcore.hpp"
#include <windows.system.profile.h>

namespace wsp = ABI::Windows::System::Profile;

typedef VOID (NTAPI *AC_GET_DEVICE_FAMILY_INFO)(PULONGLONG, PULONG, PULONG);
typedef LONG (NTAPI *AC_CONVERT_DEVICE_FAMILY_INFO)(PULONG, PULONG, PWSTR, PWSTR);

/* STATUS_BUFFER_TOO_SMALL, what the size query of the conversion returns */
#define AC_STATUS_BUFFER_TOO_SMALL ((LONG)0xC0000023)

namespace
{
    /* Device family names by DEVICEFAMILYINFOENUM value, as ntdll spells them */
    const PCWSTR AcFamilyNames[] = {
        L"Windows.Universal", L"Windows.Windows8x", L"Windows.WindowsPhone8x", L"Windows.Desktop",
        L"Windows.Mobile", L"Windows.Xbox", L"Windows.Team", L"Windows.IoT", L"Windows.IoTHeadless",
        L"Windows.Server", L"Windows.Holographic", L"Windows.XBoxSRA", L"Windows.XBoxERA",
        L"Windows.ServerNano", L"Windows.8828080", L"Windows.7067329", L"Windows.Core",
        L"Windows.CoreHeadless",
    };

    /* Device form names by DEVICEFAMILYDEVICEFORM value */
    const PCWSTR AcFormNames[] = {
        L"Unknown", L"Phone", L"Tablet", L"Desktop", L"Notebook", L"Convertible", L"Detachable",
        L"All in One", L"Stick PC", L"Puck", L"Large Screen", L"Head Mounted Display",
        L"Industry Handheld", L"Industry Tablet", L"Banking", L"Building Automation", L"Digital Signage",
        L"Gaming", L"Home Automation", L"Industrial Automation", L"Kiosk", L"Maker Board", L"Medical",
        L"Networking", L"Point of Service", L"Printing", L"Thin Client", L"Toy", L"Vending",
        L"Industry Other", L"Xbox One", L"Xbox One S", L"Xbox One X", L"Xbox One X DevKit",
        L"Xbox Series X", L"Xbox Series X Devkit", L"Xbox Series S",
    };

    FARPROC
    AcNtdllExport(
        _In_ PCSTR Name) noexcept
    {
        HMODULE Ntdll = GetModuleHandleW(L"ntdll.dll");

        return Ntdll ? GetProcAddress(Ntdll, Name) : nullptr;
    }

    /* Major, minor, build and revision packed 16 bits each, as a decimal number */
    HRESULT
    AcQueryDeviceFamilyVersion(
        _Out_ rt::String &Version) noexcept
    {
        AC_GET_DEVICE_FAMILY_INFO GetInfo = (AC_GET_DEVICE_FAMILY_INFO)AcNtdllExport("RtlGetDeviceFamilyInfoEnum");
        ULONGLONG Packed = 0;
        WCHAR Text[24];

        if (GetInfo)
            GetInfo(&Packed, nullptr, nullptr);
        if (_ui64tow_s(Packed, Text, _countof(Text), 10))
            return E_UNEXPECTED;
        return Version.Set(Text);
    }

    /* ntdll names the family and form when it can; otherwise the same names come from its values */
    HRESULT
    AcQueryDeviceFamilyAndForm(
        _Out_ rt::String &Family,
        _Out_ rt::String &Form) noexcept
    {
        AC_CONVERT_DEVICE_FAMILY_INFO Convert;
        AC_GET_DEVICE_FAMILY_INFO GetInfo;
        ULONG FamilySize = 0;
        ULONG FormSize = 0;
        ULONG FamilyValue = 0;
        ULONG FormValue = 0;
        LONG Status;
        HRESULT Result;

        Convert = (AC_CONVERT_DEVICE_FAMILY_INFO)AcNtdllExport("RtlConvertDeviceFamilyInfoToString");
        if (Convert)
        {
            Status = Convert(&FamilySize, &FormSize, nullptr, nullptr);
            if (Status == AC_STATUS_BUFFER_TOO_SMALL && FamilySize >= sizeof(WCHAR) && FormSize >= sizeof(WCHAR))
            {
                std::wstring FamilyText(FamilySize / sizeof(WCHAR), L'\0');
                std::wstring FormText(FormSize / sizeof(WCHAR), L'\0');

                Status = Convert(&FamilySize, &FormSize, FamilyText.data(), FormText.data());
                if (Status >= 0)
                {
                    Result = Family.Set(FamilyText.c_str());
                    return SUCCEEDED(Result) ? Form.Set(FormText.c_str()) : Result;
                }
            }
            if (Status < 0)
                return HRESULT_FROM_NT(Status);
        }

        GetInfo = (AC_GET_DEVICE_FAMILY_INFO)AcNtdllExport("RtlGetDeviceFamilyInfoEnum");
        if (!GetInfo)
            return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
        GetInfo(nullptr, &FamilyValue, &FormValue);

        Result = Family.Set(FamilyValue < _countof(AcFamilyNames) ? AcFamilyNames[FamilyValue] : L"");
        if (SUCCEEDED(Result))
            Result = Form.Set(FormValue < _countof(AcFormNames) ? AcFormNames[FormValue] : AcFormNames[0]);
        return Result;
    }

    HRESULT
    AcQueryProductName(
        _Out_ rt::String &Name) noexcept
    {
        HKEY Key = nullptr;
        DWORD Size = 0;
        LONG Error;
        HRESULT Result;

        Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Windows NT\\CurrentVersion", 0,
                              KEY_QUERY_VALUE | KEY_WOW64_64KEY, &Key);
        if (Error != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Error);

        Error = RegGetValueW(Key, nullptr, L"ProductName", RRF_RT_REG_SZ, nullptr, nullptr, &Size);
        if (Error == ERROR_SUCCESS && Size >= sizeof(WCHAR))
        {
            std::wstring Text(Size / sizeof(WCHAR), L'\0');

            Error = RegGetValueW(Key, nullptr, L"ProductName", RRF_RT_REG_SZ, nullptr, Text.data(), &Size);
            Result = (Error == ERROR_SUCCESS) ? Name.Set(Text.c_str()) : HRESULT_FROM_WIN32(Error);
        }
        else
        {
            Result = HRESULT_FROM_WIN32(Error == ERROR_SUCCESS ? ERROR_INVALID_DATA : Error);
        }
        RegCloseKey(Key);
        return Result;
    }

    class AnalyticsVersionInfo final
        : public rt::Object<AnalyticsVersionInfo, wsp::IAnalyticsVersionInfo, wsp::IAnalyticsVersionInfo2>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.System.Profile.AnalyticsVersionInfo"; }

        AnalyticsVersionInfo(
            _In_ const rt::String &Family,
            _In_ const rt::String &Version,
            _In_ const rt::String &Product) noexcept : m_Family(Family), m_Version(Version), m_Product(Product)
        {
        }

        STDMETHODIMP
        get_DeviceFamily(
            HSTRING *Value) override
        {
            return m_Family.CopyTo(Value);
        }

        STDMETHODIMP
        get_DeviceFamilyVersion(
            HSTRING *Value) override
        {
            return m_Version.CopyTo(Value);
        }

        STDMETHODIMP
        get_ProductName(
            HSTRING *Value) override
        {
            return m_Product.CopyTo(Value);
        }

    private:
        rt::String m_Family;
        rt::String m_Version;
        rt::String m_Product;
    };

    /* What the class reports is read once, when its factory is made */
    class AnalyticsInfoStatics final : public rt::ActivationFactory<AnalyticsInfoStatics, wsp::IAnalyticsInfoStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.System.Profile.AnalyticsInfo"; }

        HRESULT
        Initialize() noexcept
        {
            HRESULT Status = AcQueryDeviceFamilyVersion(m_Version);

            if (SUCCEEDED(Status))
                Status = AcQueryDeviceFamilyAndForm(m_Family, m_Form);
            if (SUCCEEDED(Status))
                Status = AcQueryProductName(m_Product);
            return Status;
        }

        STDMETHODIMP
        get_VersionInfo(
            wsp::IAnalyticsVersionInfo **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            return rt::MakeAs<wsp::IAnalyticsVersionInfo>(new (std::nothrow) AnalyticsVersionInfo(m_Family, m_Version, m_Product),
                                                         Value);
        }

        STDMETHODIMP
        get_DeviceForm(
            HSTRING *Value) override
        {
            return m_Form.CopyTo(Value);
        }

    private:
        rt::String m_Family;
        rt::String m_Version;
        rt::String m_Product;
        rt::String m_Form;
    };
}

HRESULT
AcCreateAnalyticsInfoFactory(
    IActivationFactory **Factory) noexcept
{
    rt::ComPtr<AnalyticsInfoStatics> Statics;
    HRESULT Status;

    if (!Factory)
        return E_POINTER;
    *Factory = nullptr;
    Statics = rt::Make<AnalyticsInfoStatics>();
    if (!Statics)
        return E_OUTOFMEMORY;
    Status = Statics->Initialize();
    if (FAILED(Status))
        return Status;
    *Factory = static_cast<IActivationFactory *>(Statics.Detach());
    return S_OK;
}
