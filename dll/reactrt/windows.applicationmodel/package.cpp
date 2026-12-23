/*
 * PROJECT:     ReactOS Windows.ApplicationModel
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.ApplicationModel.Package and Package.Current
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "applicationmodel.hpp"

namespace
{
    /* Graph queries of Package.Current: dynamic entries first, then the whole graph when there are any */
    constexpr UINT32 DynamicGraphFilter = PACKAGE_FILTER_HEAD | PACKAGE_FILTER_DIRECT | PACKAGE_FILTER_RESOURCE |
                                          PACKAGE_FILTER_BUNDLE | PACKAGE_FILTER_OPTIONAL | PACKAGE_FILTER_DYNAMIC;
    constexpr UINT32 WholeGraphFilter = DynamicGraphFilter | PACKAGE_FILTER_STATIC;

    /* PACKAGE_INFO.flags carries the package origin as one bit, starting at this one for PackageOrigin_Unknown */
    constexpr UINT32 OriginFirstBit = 0x40;
    constexpr UINT32 OriginBits = 0x1FC0;

    constexpr UINT32 ManifestFields = 4;

    enum class PackageKind
    {
        Application,
        Framework,
        Resource,
        Bundle,
        Optional
    };

    PackageKind
    KindFromFlags(
        _In_ UINT32 Flags)
    {
        switch (Flags & AmKindFlags)
        {
            case PACKAGE_PROPERTY_FRAMEWORK:
                return PackageKind::Framework;
            case PACKAGE_PROPERTY_RESOURCE:
                return PackageKind::Resource;
            case PACKAGE_PROPERTY_BUNDLE:
                return PackageKind::Bundle;
            case PACKAGE_PROPERTY_OPTIONAL:
                return PackageKind::Optional;
            default:
                return PackageKind::Application;
        }
    }

    /* Unsigned and developer unsigned packages have no signature kind */
    wam::PackageSignatureKind
    SignatureFromOrigin(
        _In_ PackageOrigin Origin)
    {
        switch (Origin)
        {
            case PackageOrigin_Unknown:
            case PackageOrigin_DeveloperSigned:
                return wam::PackageSignatureKind_Developer;
            case PackageOrigin_Inbox:
                return wam::PackageSignatureKind_System;
            case PackageOrigin_Store:
                return wam::PackageSignatureKind_Store;
            case PackageOrigin_LineOfBusiness:
                return wam::PackageSignatureKind_Enterprise;
            default:
                return wam::PackageSignatureKind_None;
        }
    }

    wam::PackageSignatureKind
    SignatureFromFlags(
        _In_ UINT32 Flags)
    {
        const UINT32 Bits = Flags & OriginBits;

        for (UINT32 Origin = PackageOrigin_Unknown; Origin <= PackageOrigin_LineOfBusiness; Origin++)
        {
            if (Bits == (OriginFirstBit << Origin))
                return SignatureFromOrigin(static_cast<PackageOrigin>(Origin));
        }
        return wam::PackageSignatureKind_None;
    }

    class Package;

    HRESULT
    PackageFromInfo(
        _In_ const PACKAGE_INFO &Info,
        _Out_ rt::ComPtr<Package> *Created);

    /* The view Package.Dependencies hands out, a snapshot of the dependencies when it was asked for */
    class PackageList final
        : public rt::Object<PackageList, wfc::IVectorView<wam::Package *>, wfc::IIterable<wam::Package *>>
    {
    public:
        static constexpr ULONG WeakReferenceSlot = 2;
        static const wchar_t *ClassName() { return L"Windows.Foundation.Collections.IVectorView`1<Windows.ApplicationModel.Package>"; }

        std::vector<rt::ComPtr<wam::IPackage>> Items;

        STDMETHODIMP
        GetAt(
            UINT32 Index,
            wam::IPackage **Item) override
        {
            if (!Item)
                return E_POINTER;
            *Item = nullptr;
            if (Index >= Items.size())
                return E_BOUNDS;
            return Items[Index].CopyTo(Item);
        }

        STDMETHODIMP
        get_Size(
            UINT32 *Size) override
        {
            if (!Size)
                return E_POINTER;
            *Size = static_cast<UINT32>(Items.size());
            return S_OK;
        }

        STDMETHODIMP
        IndexOf(
            wam::IPackage *Item,
            UINT32 *Index,
            boolean *Found) override
        {
            if (!Index || !Found)
                return E_POINTER;
            *Index = 0;
            *Found = FALSE;
            for (size_t Position = 0; Position < Items.size(); Position++)
            {
                if (Items[Position].Get() == Item)
                {
                    *Index = static_cast<UINT32>(Position);
                    *Found = TRUE;
                    break;
                }
            }
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            UINT32 Start,
            UINT32 Capacity,
            wam::IPackage **Out,
            UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Out))
                return E_POINTER;
            *Actual = 0;
            if (Start > Items.size())
                return E_BOUNDS;
            for (size_t Index = Start; Index < Items.size() && *Actual < Capacity; Index++)
                Items[Index].CopyTo(&Out[(*Actual)++]);
            return S_OK;
        }

        STDMETHODIMP
        First(
            wfc::IIterator<wam::Package *> **Iterator) override;
    };

    class PackageIterator final : public rt::Object<PackageIterator, wfc::IIterator<wam::Package *>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.Collections.IIterator`1<Windows.ApplicationModel.Package>"; }

        explicit PackageIterator(
            _In_ PackageList *List) noexcept : m_List(List)
        {
        }

        STDMETHODIMP
        get_Current(
            wam::IPackage **Item) override
        {
            return m_List->GetAt(m_Index, Item);
        }

        STDMETHODIMP
        get_HasCurrent(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Index < m_List->Items.size();
            return S_OK;
        }

        STDMETHODIMP
        MoveNext(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            if (m_Index < m_List->Items.size())
                m_Index++;
            *Value = m_Index < m_List->Items.size();
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            UINT32 Capacity,
            wam::IPackage **Out,
            UINT32 *Actual) override
        {
            const HRESULT Status = m_List->GetMany(m_Index, Capacity, Out, Actual);
            if (SUCCEEDED(Status))
                m_Index += *Actual;
            return Status;
        }

    private:
        rt::ComPtr<PackageList> m_List;
        UINT32 m_Index = 0;
    };

    STDMETHODIMP
    PackageList::First(
        wfc::IIterator<wam::Package *> **Iterator)
    {
        return rt::MakeAs<wfc::IIterator<wam::Package *>>(new (std::nothrow) PackageIterator(this), Iterator);
    }

    /**
     * @brief
     * A package of the current process or of its dependency graph. Display strings come from the
     * package manifest and are read once.
     */
    class Package final
        : public rt::Object<Package, wam::IPackage, wam::IPackage2, wam::IPackage3, wam::IPackage4, wam::IPackage7, wam::IPackage8>
    {
    public:
        static constexpr ULONG WeakReferenceSlot = 1;
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.Package"; }

        HRESULT InitializeCurrent();

        HRESULT
        InitializeFromInfo(
            _In_ const PACKAGE_INFO &Info);

        /* IPackage */
        STDMETHODIMP
        get_Id(
            wam::IPackageId **Value) override
        {
            if (!Value)
                return E_INVALIDARG;
            return m_Id.CopyTo(Value);
        }

        STDMETHODIMP
        get_InstalledLocation(
            ws::IStorageFolder **Value) override
        {
            if (!Value)
                return E_INVALIDARG;
            *Value = nullptr;
            return AmFolderFromPath(m_Installed.c_str(), m_FamilyName.c_str(), Value);
        }

        STDMETHODIMP
        get_IsFramework(
            boolean *Value) override
        {
            return ReportKind(PackageKind::Framework, Value);
        }

        STDMETHODIMP
        get_Dependencies(
            wfc::IVectorView<wam::Package *> **Value) override;

        /* IPackage2 */
        STDMETHODIMP
        get_DisplayName(
            HSTRING *Value) override
        {
            return Value ? ManifestString(AmField::DisplayName, Value) : E_INVALIDARG;
        }

        STDMETHODIMP
        get_PublisherDisplayName(
            HSTRING *Value) override
        {
            return Value ? ManifestString(AmField::PublisherDisplayName, Value) : E_INVALIDARG;
        }

        STDMETHODIMP
        get_Description(
            HSTRING *Value) override
        {
            return Value ? ManifestString(AmField::Description, Value) : E_INVALIDARG;
        }

        STDMETHODIMP
        get_Logo(
            wf::IUriRuntimeClass **Value) override;

        STDMETHODIMP
        get_IsResourcePackage(
            boolean *Value) override
        {
            return ReportKind(PackageKind::Resource, Value);
        }

        STDMETHODIMP
        get_IsBundle(
            boolean *Value) override
        {
            return ReportKind(PackageKind::Bundle, Value);
        }

        STDMETHODIMP
        get_IsDevelopmentMode(
            boolean *Value) override
        {
            if (!Value)
                return E_INVALIDARG;
            *Value = m_Development;
            return S_OK;
        }

        /* IPackage3; PackageStatus and AppListEntry are not available here */
        STDMETHODIMP
        get_Status(
            IInspectable **Value) override
        {
            return NotAvailable(Value);
        }

        STDMETHODIMP
        get_InstalledDate(
            wf::DateTime *Value) override
        {
            UINT64 Time = 0;

            if (!Value)
                return E_POINTER;
            const LONG Error = GetPackageInstallTime(m_FullName.c_str(), &Time);
            if (Error != ERROR_SUCCESS)
                return HRESULT_FROM_WIN32(Error);
            Value->UniversalTime = static_cast<INT64>(Time);
            return S_OK;
        }

        STDMETHODIMP
        GetAppListEntriesAsync(
            IInspectable **Operation) override
        {
            return NotAvailable(Operation);
        }

        /* IPackage4 */
        STDMETHODIMP
        get_SignatureKind(
            wam::PackageSignatureKind *Value) override;

        STDMETHODIMP
        get_IsOptional(
            boolean *Value) override
        {
            return ReportKind(PackageKind::Optional, Value);
        }

        STDMETHODIMP
        VerifyContentIntegrityAsync(
            IInspectable **Operation) override
        {
            return NotAvailable(Operation);
        }

        /* IPackage7 */
        STDMETHODIMP
        get_MutableLocation(
            ws::IStorageFolder **Value) override
        {
            if (!Value)
                return E_INVALIDARG;
            *Value = nullptr;
            if (m_Mutable.Empty())
                return S_OK;
            return AmFolderFromPath(m_Mutable.View().data(), m_FamilyName.c_str(), Value);
        }

        STDMETHODIMP
        get_EffectiveLocation(
            ws::IStorageFolder **Value) override
        {
            return LocationOf(PackagePathType_Effective, Value);
        }

        /* IPackage8 */
        STDMETHODIMP
        get_EffectiveExternalLocation(
            ws::IStorageFolder **Value) override
        {
            return LocationOf(PackagePathType_EffectiveExternal, Value);
        }

        STDMETHODIMP
        get_MachineExternalLocation(
            ws::IStorageFolder **Value) override
        {
            return LocationOf(PackagePathType_MachineExternal, Value);
        }

        STDMETHODIMP
        get_UserExternalLocation(
            ws::IStorageFolder **Value) override
        {
            return LocationOf(PackagePathType_UserExternal, Value);
        }

        STDMETHODIMP
        get_InstalledPath(
            HSTRING *Value) override
        {
            return Value ? m_InstalledString.CopyTo(Value) : E_INVALIDARG;
        }

        STDMETHODIMP
        get_MutablePath(
            HSTRING *Value) override
        {
            return Value ? m_Mutable.CopyTo(Value) : E_INVALIDARG;
        }

        STDMETHODIMP
        get_EffectivePath(
            HSTRING *Value) override
        {
            return PathOf(PackagePathType_Effective, Value);
        }

        STDMETHODIMP
        get_EffectiveExternalPath(
            HSTRING *Value) override
        {
            return PathOf(PackagePathType_EffectiveExternal, Value);
        }

        STDMETHODIMP
        get_MachineExternalPath(
            HSTRING *Value) override
        {
            return PathOf(PackagePathType_MachineExternal, Value);
        }

        STDMETHODIMP
        get_UserExternalPath(
            HSTRING *Value) override
        {
            return PathOf(PackagePathType_UserExternal, Value);
        }

        STDMETHODIMP
        GetLogoAsRandomAccessStreamReference(
            wf::Size Size,
            wss::IRandomAccessStreamReference **Result) override
        {
            UNREFERENCED_PARAMETER(Size);
            return NotAvailable(Result);
        }

        STDMETHODIMP
        GetAppListEntries(
            IInspectable **Result) override
        {
            return NotAvailable(Result);
        }

        /* Registration never makes stub packages */
        STDMETHODIMP
        get_IsStub(
            boolean *Value) override
        {
            if (!Value)
                return E_INVALIDARG;
            *Value = FALSE;
            return S_OK;
        }

    private:
        template <class T>
        static HRESULT
        NotAvailable(
            _Out_ T **Value)
        {
            if (!Value)
                return E_INVALIDARG;
            *Value = nullptr;
            return E_NOTIMPL;
        }

        HRESULT
        ReportKind(
            _In_ PackageKind Kind,
            _Out_ boolean *Value)
        {
            if (!Value)
                return E_INVALIDARG;
            *Value = m_Kind == Kind;
            return S_OK;
        }

        HRESULT
        SetIdentity(
            _In_ const PACKAGE_INFO &Info);

        HRESULT ReadCurrentMutablePath();

        HRESULT ReadDynamicGraph();

        HRESULT
        PopulateDependencies(
            _Inout_ PackageList *List);

        HRESULT
        ManifestString(
            _In_ AmField Field,
            _Outptr_ HSTRING *Value);

        HRESULT
        CachedManifestString(
            _In_ AmField Field,
            _Outptr_ HSTRING *Value);

        HRESULT
        PathOf(
            _In_ PackagePathType Type,
            _Outptr_ HSTRING *Value);

        HRESULT
        LocationOf(
            _In_ PackagePathType Type,
            _Outptr_result_maybenull_ ws::IStorageFolder **Value);

        rt::ComPtr<wam::IPackageId> m_Id;
        std::wstring m_FullName;
        std::wstring m_FamilyName;
        std::wstring m_Name;
        std::wstring m_Installed;
        rt::String m_InstalledString;
        rt::String m_Mutable;
        PackageKind m_Kind = PackageKind::Application;
        bool m_Development = false;
        std::atomic<LONG> m_Signature{ wam::PackageSignatureKind_None };
        AM_RESOURCES_CONTEXT m_Resources = nullptr;

        /* The process graph, only kept for a current package with dynamic dependencies */
        std::vector<BYTE> m_Graph;
        UINT32 m_GraphCount = 0;

        std::mutex m_Lock;
        bool m_ManifestRead = false;
        AmManifestText m_Manifest;
        bool m_Resolved[ManifestFields] = {};
        rt::String m_Strings[ManifestFields];
    };

    HRESULT
    Package::SetIdentity(
        _In_ const PACKAGE_INFO &Info)
    {
        HRESULT Status = AmCreatePackageId(Info, m_Id.Put());
        if (FAILED(Status))
            return Status;
        if (!Info.path)
            return E_POINTER;

        try
        {
            m_FullName = Info.packageFullName;
            m_FamilyName = Info.packageFamilyName;
            m_Name = Info.packageId.name;
            m_Installed = Info.path;
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }

        Status = m_InstalledString.Set(m_Installed);
        if (FAILED(Status))
            return Status;
        m_Kind = KindFromFlags(Info.flags);
        m_Development = (Info.flags & PACKAGE_PROPERTY_DEVELOPMENT_MODE) != 0;
        return S_OK;
    }

    /**
     * @brief
     * Builds the package of the calling process. A process without package identity gets
     * HRESULT_FROM_WIN32(APPMODEL_ERROR_NO_PACKAGE).
     */
    HRESULT
    Package::InitializeCurrent()
    {
        UINT32 Length = 0;
        UINT32 Count = 0;
        HRESULT Status;
        LONG Error;

        Error = GetCurrentPackageInfo(PACKAGE_FILTER_HEAD, &Length, nullptr, &Count);
        if (Error != ERROR_INSUFFICIENT_BUFFER)
            return HRESULT_FROM_WIN32(Error);

        std::unique_ptr<BYTE[]> Buffer(new (std::nothrow) BYTE[Length]);
        if (!Buffer)
            return E_OUTOFMEMORY;
        Error = GetCurrentPackageInfo(PACKAGE_FILTER_HEAD, &Length, Buffer.get(), &Count);
        if (Error != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Error);

        /* kernel.appcore keeps no resource sets yet; display strings then come from the manifest */
        Error = GetCurrentPackageResourcesContext(0, 0, &m_Resources);
        if (Error == ERROR_NOT_FOUND)
            m_Resources = nullptr;
        else if (Error != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Error);

        /* The head of a process graph is always an application or optional package */
        const PACKAGE_INFO *Head = reinterpret_cast<const PACKAGE_INFO *>(Buffer.get());
        if (Head->flags & (PACKAGE_PROPERTY_FRAMEWORK | PACKAGE_PROPERTY_RESOURCE | PACKAGE_PROPERTY_BUNDLE))
            return E_UNEXPECTED;

        Status = SetIdentity(*Head);
        if (FAILED(Status))
            return Status;
        m_Signature.store(SignatureFromFlags(Head->flags));
        return ReadCurrentMutablePath();
    }

    /* A package without a mutable folder is fine; an empty answer ends initialization there */
    HRESULT
    Package::ReadCurrentMutablePath()
    {
        UINT32 Length = 0;

        LONG Error = GetCurrentPackagePath2(PackagePathType_Mutable, &Length, nullptr);
        if (Error == ERROR_SUCCESS)
            return S_OK;
        if (Error == ERROR_INSUFFICIENT_BUFFER)
        {
            std::unique_ptr<WCHAR[]> Path(new (std::nothrow) WCHAR[Length]);
            if (!Path)
                return E_OUTOFMEMORY;
            Error = GetCurrentPackagePath2(PackagePathType_Mutable, &Length, Path.get());
            if (Error != ERROR_SUCCESS)
                return HRESULT_FROM_WIN32(Error);
            const HRESULT Status = m_Mutable.Set(Path.get());
            if (FAILED(Status))
                return Status;
        }
        else if (Error != APPMODEL_ERROR_NO_MUTABLE_DIRECTORY)
        {
            return HRESULT_FROM_WIN32(Error);
        }
        return ReadDynamicGraph();
    }

    /* With dynamic dependencies the process graph, not the package's own one, gives Dependencies */
    HRESULT
    Package::ReadDynamicGraph()
    {
        const HRESULT TooSmall = HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
        UINT32 Length = 0;
        UINT32 Count = 0;

        HRESULT Status = GetCurrentPackageInfo3(DynamicGraphFilter, 0, &Length, nullptr, &Count);
        if (FAILED(Status) && Status != TooSmall)
            return Status;
        if (!Count)
            return S_OK;

        Length = 0;
        Count = 0;
        Status = GetCurrentPackageInfo3(WholeGraphFilter, 0, &Length, nullptr, &Count);
        if (Status != TooSmall)
            return Status;

        try
        {
            std::vector<BYTE> Graph(Length, 0);
            Status = GetCurrentPackageInfo3(WholeGraphFilter, 0, &Length, Graph.data(), &Count);
            if (FAILED(Status))
                return Status;
            m_Graph = std::move(Graph);
            m_GraphCount = Count;
            return S_OK;
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
    }

    HRESULT
    Package::InitializeFromInfo(
        _In_ const PACKAGE_INFO &Info)
    {
        WCHAR Small[MAX_PATH];
        UINT32 Length = ARRAYSIZE(Small);
        std::unique_ptr<WCHAR[]> Large;
        PCWSTR Mutable = Small;

        HRESULT Status = SetIdentity(Info);
        if (FAILED(Status))
            return Status;

        LONG Error = GetPackagePathByFullName2(Info.packageFullName, PackagePathType_Mutable, &Length, Small);
        if (Error == ERROR_INSUFFICIENT_BUFFER)
        {
            Large.reset(new (std::nothrow) WCHAR[Length]);
            if (!Large)
                return E_OUTOFMEMORY;
            Error = GetPackagePathByFullName2(Info.packageFullName, PackagePathType_Mutable, &Length, Large.get());
            Mutable = Large.get();
        }
        if (Error == ERROR_SUCCESS)
        {
            Status = m_Mutable.Set(Mutable);
            if (FAILED(Status))
                return Status;
        }
        else if (Error != APPMODEL_ERROR_NO_MUTABLE_DIRECTORY)
        {
            return HRESULT_FROM_WIN32(Error);
        }

        m_Signature.store(SignatureFromFlags(Info.flags));
        return S_OK;
    }

    /**
     * @brief
     * Fills List with this package's dependencies: the kept process graph when there is one,
     * otherwise the packages the registered package itself depends on.
     */
    HRESULT
    Package::PopulateDependencies(
        _Inout_ PackageList *List)
    {
        const PACKAGE_INFO *Entries;
        PACKAGE_INFO_REFERENCE Reference = nullptr;
        std::unique_ptr<BYTE[]> Buffer;
        UINT32 Count;
        HRESULT Status = S_OK;

        if (!m_Graph.empty())
        {
            Entries = reinterpret_cast<const PACKAGE_INFO *>(m_Graph.data());
            Count = m_GraphCount;
        }
        else
        {
            UINT32 Length = 0;

            Count = 0;
            LONG Error = OpenPackageInfoByFullName(m_FullName.c_str(), 0, &Reference);
            if (Error != ERROR_SUCCESS)
                return HRESULT_FROM_WIN32(Error);
            Error = GetPackageInfo(Reference, PACKAGE_FILTER_DIRECT, &Length, nullptr, &Count);
            if (Error == ERROR_INSUFFICIENT_BUFFER)
            {
                Buffer.reset(new (std::nothrow) BYTE[Length]);
                Error = Buffer ? GetPackageInfo(Reference, PACKAGE_FILTER_DIRECT, &Length, Buffer.get(), &Count) : ERROR_OUTOFMEMORY;
            }
            ClosePackageInfo(Reference);
            if (Error != ERROR_SUCCESS)
                return HRESULT_FROM_WIN32(Error);
            if (!Buffer)
                Count = 0;
            Entries = reinterpret_cast<const PACKAGE_INFO *>(Buffer.get());
        }

        for (UINT32 Index = 0; Index < Count && SUCCEEDED(Status); Index++)
        {
            rt::ComPtr<Package> Dependency;
            Status = PackageFromInfo(Entries[Index], &Dependency);
            if (SUCCEEDED(Status))
            {
                try
                {
                    List->Items.emplace_back(static_cast<wam::IPackage *>(Dependency.Get()));
                }
                catch (...)
                {
                    Status = E_OUTOFMEMORY;
                }
            }
        }
        return Status;
    }

    /* A failure to read the dependencies leaves the view with whatever was found */
    STDMETHODIMP
    Package::get_Dependencies(
        wfc::IVectorView<wam::Package *> **Value)
    {
        if (!Value)
            return E_INVALIDARG;
        *Value = nullptr;

        rt::ComPtr<PackageList> List = rt::Make<PackageList>();
        if (!List)
            return E_OUTOFMEMORY;
        PopulateDependencies(List.Get());
        *Value = List.Detach();
        return S_OK;
    }

    /**
     * @brief
     * A manifest string. A resource set that lacks the string makes it empty; otherwise the
     * string comes from the package manifest.
     */
    HRESULT
    Package::ManifestString(
        _In_ AmField Field,
        _Outptr_ HSTRING *Value)
    {
        *Value = nullptr;
        if (m_Resources)
        {
            BYTE Probe[128];
            UINT32 Size = sizeof(Probe);
            UINT32 Type = 0;

            const LONG Error = GetPackageResourcesProperty(m_Resources, static_cast<UINT32>(Field), &Size, Probe, &Type);
            if (Error == ERROR_NOT_FOUND)
                return WindowsCreateString(nullptr, 0, Value);
            if (Error != ERROR_SUCCESS && Error != ERROR_INSUFFICIENT_BUFFER)
                return HRESULT_FROM_WIN32(Error);
        }
        return CachedManifestString(Field, Value);
    }

    HRESULT
    Package::CachedManifestString(
        _In_ AmField Field,
        _Outptr_ HSTRING *Value)
    {
        const UINT32 Slot = static_cast<UINT32>(Field) - 1;
        std::scoped_lock Lock(m_Lock);

        if (!m_ManifestRead)
        {
            const HRESULT Status = AmReadManifestText(m_Installed, &m_Manifest);
            if (FAILED(Status))
                return Status;
            m_ManifestRead = true;
        }

        if (!m_Resolved[Slot])
        {
            std::wstring Text;
            try
            {
                switch (Field)
                {
                    case AmField::DisplayName:
                        Text = AmResolveManifestString(m_Manifest.DisplayName, m_FullName, m_Name);
                        break;
                    case AmField::PublisherDisplayName:
                        Text = AmResolveManifestString(m_Manifest.PublisherDisplayName, m_FullName, m_Name);
                        break;
                    case AmField::Description:
                        Text = AmResolveManifestString(m_Manifest.Description, m_FullName, m_Name);
                        break;
                    case AmField::Logo:
                        Text = AmResolveLogoPath(m_Installed, m_Manifest.Logo);
                        break;
                }
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            const HRESULT Status = m_Strings[Slot].Set(Text);
            if (FAILED(Status))
                return Status;
            m_Resolved[Slot] = true;
        }
        return m_Strings[Slot].CopyTo(Value);
    }

    STDMETHODIMP
    Package::get_Logo(
        wf::IUriRuntimeClass **Value)
    {
        rt::ComPtr<wf::IUriRuntimeClassFactory> Factory;
        rt::StringReference ClassName(L"Windows.Foundation.Uri");
        rt::String Logo;

        if (!Value)
            return E_INVALIDARG;
        *Value = nullptr;

        HRESULT Status = ManifestString(AmField::Logo, Logo.Put());
        if (SUCCEEDED(Status))
            Status = RoGetActivationFactory(ClassName.Get(), __uuidof(wf::IUriRuntimeClassFactory), Factory.PutVoid());
        if (SUCCEEDED(Status))
            Status = Factory->CreateUri(Logo.Get(), Value);
        return Status;
    }

    /* Origin based kinds are looked up the first time and kept unless they come out as none */
    STDMETHODIMP
    Package::get_SignatureKind(
        wam::PackageSignatureKind *Value)
    {
        PackageOrigin Origin = PackageOrigin_Unknown;

        if (!Value)
            return E_INVALIDARG;

        const LONG Known = m_Signature.load();
        if (Known != wam::PackageSignatureKind_None)
        {
            *Value = static_cast<wam::PackageSignatureKind>(Known);
            return S_OK;
        }

        const LONG Error = GetStagedPackageOrigin(m_FullName.c_str(), &Origin);
        if (Error != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Error);
        *Value = SignatureFromOrigin(Origin);
        if (*Value != wam::PackageSignatureKind_None)
            m_Signature.store(*Value);
        return S_OK;
    }

    /* Paths the package does not have come back empty rather than as an error */
    HRESULT
    Package::PathOf(
        _In_ PackagePathType Type,
        _Outptr_ HSTRING *Value)
    {
        WCHAR Small[MAX_PATH + 1] = {};
        UINT32 Length = ARRAYSIZE(Small) - 1;

        if (!Value)
            return E_INVALIDARG;
        *Value = nullptr;

        LONG Error = GetStagedPackagePathByFullName2(m_FullName.c_str(), Type, &Length, Small);
        if (Error == ERROR_SUCCESS && Length)
            return WindowsCreateString(Small, Length - 1, Value);
        if (Error != ERROR_INSUFFICIENT_BUFFER)
            return WindowsCreateString(nullptr, 0, Value);

        std::unique_ptr<WCHAR[]> Large(new (std::nothrow) WCHAR[Length]);
        if (!Large)
            return E_OUTOFMEMORY;
        Error = GetStagedPackagePathByFullName2(m_FullName.c_str(), Type, &Length, Large.get());
        if (Error != ERROR_SUCCESS || !Length)
            return S_OK;
        return WindowsCreateString(Large.get(), Length - 1, Value);
    }

    HRESULT
    Package::LocationOf(
        _In_ PackagePathType Type,
        _Outptr_result_maybenull_ ws::IStorageFolder **Value)
    {
        rt::String Path;

        if (!Value)
            return E_INVALIDARG;
        *Value = nullptr;

        const HRESULT Status = PathOf(Type, Path.Put());
        if (FAILED(Status))
            return Status;
        return AmFolderFromPath(WindowsGetStringRawBuffer(Path.Get(), nullptr), m_FamilyName.c_str(), Value);
    }

    HRESULT
    PackageFromInfo(
        _In_ const PACKAGE_INFO &Info,
        _Out_ rt::ComPtr<Package> *Created)
    {
        rt::ComPtr<Package> Made = rt::Make<Package>();
        if (!Made)
            return E_OUTOFMEMORY;
        const HRESULT Status = Made->InitializeFromInfo(Info);
        if (FAILED(Status))
            return Status;
        *Created = std::move(Made);
        return S_OK;
    }

    class PackageStatics final : public rt::ActivationFactory<PackageStatics, wam::IPackageStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.Package"; }

        STDMETHODIMP
        get_Current(
            wam::IPackage **Value) override
        {
            if (!Value)
                return E_INVALIDARG;
            *Value = nullptr;

            rt::ComPtr<Package> Current = rt::Make<Package>();
            if (!Current)
                return E_OUTOFMEMORY;
            const HRESULT Status = Current->InitializeCurrent();
            if (FAILED(Status))
                return Status;
            *Value = Current.Detach();
            return S_OK;
        }
    };
}

HRESULT
AmCreatePackageFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<PackageStatics>(Factory);
}
