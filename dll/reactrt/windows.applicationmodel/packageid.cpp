/*
 * PROJECT:     ReactOS Windows.ApplicationModel
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.ApplicationModel.PackageId
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "applicationmodel.hpp"

namespace
{
    /* Copies a required identity string; a missing one is E_POINTER */
    HRESULT
    TakeString(
        _In_opt_ PCWSTR Text,
        _Out_ rt::String *Target)
    {
        if (!Text)
            return E_POINTER;
        return Target->Set(Text);
    }

    /* The identity of a package, fixed once made */
    class PackageId final : public rt::Object<PackageId, wam::IPackageId>
    {
    public:
        static constexpr ULONG WeakReferenceSlot = 1;
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.PackageId"; }

        HRESULT
        Initialize(
            _In_ const PACKAGE_INFO &Info)
        {
            const PACKAGE_ID &Id = Info.packageId;

            HRESULT Status = TakeString(Id.name, &m_Name);
            if (FAILED(Status))
                return Status;

            m_Version.Major = Id.version.Major;
            m_Version.Minor = Id.version.Minor;
            m_Version.Build = Id.version.Build;
            m_Version.Revision = Id.version.Revision;
            m_Architecture = static_cast<wsy::ProcessorArchitecture>(Id.processorArchitecture);

            /* A package without a resource id has an empty one */
            Status = TakeString(Id.resourceId ? Id.resourceId : L"", &m_ResourceId);
            if (SUCCEEDED(Status))
                Status = TakeString(Id.publisher, &m_Publisher);
            if (SUCCEEDED(Status))
                Status = TakeString(Id.publisherId, &m_PublisherId);
            if (SUCCEEDED(Status))
                Status = TakeString(Info.packageFullName, &m_FullName);
            if (SUCCEEDED(Status))
                Status = TakeString(Info.packageFamilyName, &m_FamilyName);
            return Status;
        }

        STDMETHODIMP
        get_Name(
            HSTRING *Value) override
        {
            return Value ? m_Name.CopyTo(Value) : E_INVALIDARG;
        }

        STDMETHODIMP
        get_Version(
            wam::PackageVersion *Value) override
        {
            if (!Value)
                return E_INVALIDARG;
            *Value = m_Version;
            return S_OK;
        }

        STDMETHODIMP
        get_Architecture(
            wsy::ProcessorArchitecture *Value) override
        {
            if (!Value)
                return E_INVALIDARG;
            *Value = m_Architecture;
            return S_OK;
        }

        STDMETHODIMP
        get_ResourceId(
            HSTRING *Value) override
        {
            return Value ? m_ResourceId.CopyTo(Value) : E_INVALIDARG;
        }

        STDMETHODIMP
        get_Publisher(
            HSTRING *Value) override
        {
            return Value ? m_Publisher.CopyTo(Value) : E_INVALIDARG;
        }

        STDMETHODIMP
        get_PublisherId(
            HSTRING *Value) override
        {
            return Value ? m_PublisherId.CopyTo(Value) : E_INVALIDARG;
        }

        STDMETHODIMP
        get_FullName(
            HSTRING *Value) override
        {
            return Value ? m_FullName.CopyTo(Value) : E_INVALIDARG;
        }

        STDMETHODIMP
        get_FamilyName(
            HSTRING *Value) override
        {
            return Value ? m_FamilyName.CopyTo(Value) : E_INVALIDARG;
        }

    private:
        rt::String m_Name;
        rt::String m_ResourceId;
        rt::String m_Publisher;
        rt::String m_PublisherId;
        rt::String m_FullName;
        rt::String m_FamilyName;
        wam::PackageVersion m_Version{};
        wsy::ProcessorArchitecture m_Architecture = wsy::ProcessorArchitecture_Unknown;
    };
}

HRESULT
AmCreatePackageId(
    _In_ const PACKAGE_INFO &Info,
    _Outptr_ wam::IPackageId **Id) noexcept
{
    *Id = nullptr;
    rt::ComPtr<PackageId> Created = rt::Make<PackageId>();
    if (!Created)
        return E_OUTOFMEMORY;
    const HRESULT Status = Created->Initialize(Info);
    if (FAILED(Status))
        return Status;
    *Id = Created.Detach();
    return S_OK;
}
