/*
 * PROJECT:     ReactOS Windows System Launcher
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     LauncherOptions, LauncherUIOptions and FolderLauncherOptions
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "launcher.hpp"

#include <memory>
#include <mutex>
#include <shared_mutex>

namespace wvm = ABI::Windows::UI::ViewManagement;
namespace wpu = ABI::Windows::UI::Popups;

template <>
struct rt::InterfaceName<LnItemVector>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IVector`1<Windows.Storage.IStorageItem>";
};

template <>
struct rt::InterfaceName<wfc::IVectorView<ws::IStorageItem *>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IVectorView`1<Windows.Storage.IStorageItem>";
};

template <>
struct rt::InterfaceName<wfc::IIterator<ws::IStorageItem *>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IIterator`1<Windows.Storage.IStorageItem>";
};

namespace
{
    using ItemList = std::vector<rt::ComPtr<ws::IStorageItem>>;
    using SharedItems = std::shared_ptr<const ItemList>;

    /* Longest values Windows accepts for the string options */
    constexpr UINT32 ContentTypeLimit = 256;
    constexpr UINT32 PackageFamilyNameLimit = 64;
    constexpr UINT32 DisplayNameLimit = 256;

    HRESULT
    CopyItems(
        _In_ const ItemList &Items,
        _In_ size_t Start,
        _In_ UINT32 Capacity,
        _Out_writes_to_(Capacity, *Actual) ws::IStorageItem **Out,
        _Out_ UINT32 *Actual)
    {
        *Actual = 0;
        if (Start > Items.size())
            return E_BOUNDS;
        for (size_t Index = Start; Index < Items.size() && *Actual < Capacity; Index++)
            Items[Index].CopyTo(&Out[(*Actual)++]);
        return S_OK;
    }

    class ItemIterator final : public rt::Object<ItemIterator, wfc::IIterator<ws::IStorageItem *>>
    {
    public:
        static PCWSTR ClassName() noexcept { return rt::InterfaceName<wfc::IIterator<ws::IStorageItem *>>::Value; }

        explicit ItemIterator(
            _In_ SharedItems Items) noexcept : m_Items(std::move(Items))
        {
        }

        STDMETHODIMP
        get_Current(
            ws::IStorageItem **Current) override
        {
            if (!Current)
                return E_POINTER;
            *Current = nullptr;
            std::scoped_lock Lock(m_Lock);
            if (m_Index >= m_Items->size())
                return E_BOUNDS;
            return (*m_Items)[m_Index].CopyTo(Current);
        }

        STDMETHODIMP
        get_HasCurrent(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            *Value = m_Index < m_Items->size();
            return S_OK;
        }

        STDMETHODIMP
        MoveNext(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            if (m_Index < m_Items->size())
                m_Index++;
            *Value = m_Index < m_Items->size();
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            UINT32 Capacity,
            ws::IStorageItem **Items,
            UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            const HRESULT Status = CopyItems(*m_Items, m_Index, Capacity, Items, Actual);
            m_Index += *Actual;
            return Status;
        }

    private:
        std::mutex m_Lock;
        SharedItems m_Items;
        size_t m_Index = 0;
    };

    class ItemView final : public rt::Object<ItemView, wfc::IVectorView<ws::IStorageItem *>, wfc::IIterable<ws::IStorageItem *>>
    {
    public:
        static PCWSTR ClassName() noexcept { return rt::InterfaceName<wfc::IVectorView<ws::IStorageItem *>>::Value; }

        explicit ItemView(
            _In_ SharedItems Items) noexcept : m_Items(std::move(Items))
        {
        }

        STDMETHODIMP
        GetAt(
            UINT32 Index,
            ws::IStorageItem **Item) override
        {
            if (!Item)
                return E_POINTER;
            *Item = nullptr;
            if (Index >= m_Items->size())
                return E_BOUNDS;
            return (*m_Items)[Index].CopyTo(Item);
        }

        STDMETHODIMP
        get_Size(
            UINT32 *Size) override
        {
            if (!Size)
                return E_POINTER;
            *Size = (UINT32)m_Items->size();
            return S_OK;
        }

        STDMETHODIMP
        IndexOf(
            ws::IStorageItem *Value,
            UINT32 *Index,
            boolean *Found) override
        {
            if (!Index || !Found)
                return E_POINTER;
            *Index = 0;
            *Found = FALSE;
            for (size_t Position = 0; Position < m_Items->size(); Position++)
            {
                if ((*m_Items)[Position].Get() == Value)
                {
                    *Index = (UINT32)Position;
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
            ws::IStorageItem **Items,
            UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            return CopyItems(*m_Items, Start, Capacity, Items, Actual);
        }

        STDMETHODIMP
        First(
            wfc::IIterator<ws::IStorageItem *> **Iterator) override
        {
            return rt::MakeAs<wfc::IIterator<ws::IStorageItem *>>(new (std::nothrow) ItemIterator(m_Items), Iterator);
        }

    private:
        SharedItems m_Items;
    };

    /* ItemsToSelect; agile, so every access takes the lock */
    class ItemVector final : public rt::Object<ItemVector, LnItemVector, wfc::IIterable<ws::IStorageItem *>>
    {
    public:
        static PCWSTR ClassName() noexcept { return rt::InterfaceName<LnItemVector>::Value; }

        STDMETHODIMP
        GetAt(
            UINT32 Index,
            ws::IStorageItem **Item) override
        {
            if (!Item)
                return E_POINTER;
            *Item = nullptr;
            std::scoped_lock Lock(m_Lock);
            if (Index >= m_Items.size())
                return E_BOUNDS;
            return m_Items[Index].CopyTo(Item);
        }

        STDMETHODIMP
        get_Size(
            UINT32 *Size) override
        {
            if (!Size)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            *Size = (UINT32)m_Items.size();
            return S_OK;
        }

        STDMETHODIMP
        GetView(
            wfc::IVectorView<ws::IStorageItem *> **View) override
        {
            SharedItems Items;
            const HRESULT Status = Snapshot(Items);
            if (FAILED(Status))
                return Status;
            return rt::MakeAs<wfc::IVectorView<ws::IStorageItem *>>(new (std::nothrow) ItemView(std::move(Items)), View);
        }

        STDMETHODIMP
        IndexOf(
            ws::IStorageItem *Value,
            UINT32 *Index,
            boolean *Found) override
        {
            if (!Index || !Found)
                return E_POINTER;
            *Index = 0;
            *Found = FALSE;
            std::scoped_lock Lock(m_Lock);
            for (size_t Position = 0; Position < m_Items.size(); Position++)
            {
                if (m_Items[Position].Get() == Value)
                {
                    *Index = (UINT32)Position;
                    *Found = TRUE;
                    break;
                }
            }
            return S_OK;
        }

        STDMETHODIMP
        SetAt(
            UINT32 Index,
            ws::IStorageItem *Item) override
        {
            std::scoped_lock Lock(m_Lock);
            if (Index >= m_Items.size())
                return E_BOUNDS;
            m_Items[Index] = Item;
            return S_OK;
        }

        STDMETHODIMP
        InsertAt(
            UINT32 Index,
            ws::IStorageItem *Item) override
        {
            std::scoped_lock Lock(m_Lock);
            if (Index > m_Items.size())
                return E_BOUNDS;
            try
            {
                m_Items.insert(m_Items.begin() + Index, rt::ComPtr<ws::IStorageItem>(Item));
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        STDMETHODIMP
        RemoveAt(
            UINT32 Index) override
        {
            std::scoped_lock Lock(m_Lock);
            if (Index >= m_Items.size())
                return E_BOUNDS;
            m_Items.erase(m_Items.begin() + Index);
            return S_OK;
        }

        STDMETHODIMP
        Append(
            ws::IStorageItem *Item) override
        {
            std::scoped_lock Lock(m_Lock);
            try
            {
                m_Items.emplace_back(Item);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        STDMETHODIMP
        RemoveAtEnd() override
        {
            std::scoped_lock Lock(m_Lock);
            if (m_Items.empty())
                return E_BOUNDS;
            m_Items.pop_back();
            return S_OK;
        }

        STDMETHODIMP
        Clear() override
        {
            std::scoped_lock Lock(m_Lock);
            m_Items.clear();
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            UINT32 Start,
            UINT32 Capacity,
            ws::IStorageItem **Items,
            UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            return CopyItems(m_Items, Start, Capacity, Items, Actual);
        }

        STDMETHODIMP
        ReplaceAll(
            UINT32 Count,
            ws::IStorageItem **Items) override
        {
            if (Count && !Items)
                return E_POINTER;
            try
            {
                ItemList Replacement(Items, Items + Count);
                std::scoped_lock Lock(m_Lock);
                m_Items = std::move(Replacement);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        STDMETHODIMP
        First(
            wfc::IIterator<ws::IStorageItem *> **Iterator) override
        {
            SharedItems Items;
            const HRESULT Status = Snapshot(Items);
            if (FAILED(Status))
                return Status;
            return rt::MakeAs<wfc::IIterator<ws::IStorageItem *>>(new (std::nothrow) ItemIterator(std::move(Items)), Iterator);
        }

    private:
        HRESULT
        Snapshot(
            _Out_ SharedItems &Items)
        {
            try
            {
                std::scoped_lock Lock(m_Lock);
                Items = std::make_shared<const ItemList>(m_Items);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        std::mutex m_Lock;
        ItemList m_Items;
    };

    /* Checks a string option the way Windows does before keeping it */
    HRESULT
    CheckOptionString(
        _In_opt_ HSTRING Value,
        _In_ UINT32 Limit)
    {
        if (WindowsIsStringEmpty(Value))
            return LnOriginateArgumentError(E_INVALIDARG, L"Empty string is not allowed.");
        if (WindowsGetStringLen(Value) > Limit)
            return LnOriginateArgumentError(E_INVALIDARG, L"The string is too long.");
        if (rt::HasEmbeddedNull(Value))
            return LnOriginateArgumentError(E_INVALIDARG, L"The string contains an embedded null which is not allowed.");
        return S_OK;
    }

    std::wstring
    ToText(
        _In_ const rt::String &Value)
    {
        return std::wstring(Value.View());
    }

    class LauncherUIOptions final : public rt::Object<LauncherUIOptions, wsys::ILauncherUIOptions>
    {
    public:
        static PCWSTR ClassName() noexcept { return L"Windows.System.LauncherUIOptions"; }

        STDMETHODIMP
        get_InvocationPoint(
            wf::IReference<wf::Point> **Value) override
        {
            if (!Value)
                return E_POINTER;
            std::shared_lock Lock(m_Lock);
            return m_InvocationPoint.CopyTo(Value);
        }

        STDMETHODIMP
        put_InvocationPoint(
            wf::IReference<wf::Point> *Value) override
        {
            std::unique_lock Lock(m_Lock);
            m_InvocationPoint = Value;
            return S_OK;
        }

        STDMETHODIMP
        get_SelectionRect(
            wf::IReference<wf::Rect> **Value) override
        {
            if (!Value)
                return E_POINTER;
            std::shared_lock Lock(m_Lock);
            return m_SelectionRect.CopyTo(Value);
        }

        STDMETHODIMP
        put_SelectionRect(
            wf::IReference<wf::Rect> *Value) override
        {
            std::unique_lock Lock(m_Lock);
            m_SelectionRect = Value;
            return S_OK;
        }

        STDMETHODIMP
        get_PreferredPlacement(
            wpu::Placement *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Placement.load();
            return S_OK;
        }

        STDMETHODIMP
        put_PreferredPlacement(
            wpu::Placement Value) override
        {
            m_Placement.store(Value);
            return S_OK;
        }

    private:
        std::shared_mutex m_Lock;
        rt::ComPtr<wf::IReference<wf::Point>> m_InvocationPoint;
        rt::ComPtr<wf::IReference<wf::Rect>> m_SelectionRect;
        std::atomic<wpu::Placement> m_Placement{ wpu::Placement_Default };
    };

    /* DesiredRemainingView, shared by both option classes */
    class ViewOptions : public wsys::ILauncherViewOptions
    {
    public:
        using RtInterface = wsys::ILauncherViewOptions;

        STDMETHODIMP
        get_DesiredRemainingView(
            wvm::ViewSizePreference *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_View.load();
            return S_OK;
        }

        STDMETHODIMP
        put_DesiredRemainingView(
            wvm::ViewSizePreference Value) override
        {
            m_View.store(Value);
            return S_OK;
        }

    private:
        std::atomic<wvm::ViewSizePreference> m_View{ wvm::ViewSizePreference_Default };
    };

    /* The window an option object was given through IInitializeWithWindow */
    class OwnerWindow : public IInitializeWithWindow
    {
    public:
        using RtInterface = IInitializeWithWindow;
        static constexpr bool RtCloaked = true;

        STDMETHODIMP
        Initialize(
            HWND Window) override
        {
            m_Owner.store(Window);
            return S_OK;
        }

    protected:
        std::atomic<HWND> m_Owner{ nullptr };
    };

    class LauncherOptions final : public rt::Object<LauncherOptions,
                                                    wsys::ILauncherOptions,
                                                    ViewOptions,
                                                    wsys::ILauncherOptions2,
                                                    wsys::ILauncherOptions3,
                                                    wsys::ILauncherOptions4,
                                                    OwnerWindow,
                                                    rt::Cloaked<ILnSettingsSource>>
    {
    public:
        static PCWSTR ClassName() noexcept { return L"Windows.System.LauncherOptions"; }

        HRESULT
        Setup(VOID)
        {
            m_UI = rt::Make<LauncherUIOptions>();
            return m_UI ? S_OK : E_OUTOFMEMORY;
        }

        STDMETHODIMP
        get_TreatAsUntrusted(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_TreatAsUntrusted.load();
            return S_OK;
        }

        STDMETHODIMP
        put_TreatAsUntrusted(
            boolean Value) override
        {
            m_TreatAsUntrusted.store(Value != FALSE);
            return S_OK;
        }

        STDMETHODIMP
        get_DisplayApplicationPicker(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_DisplayApplicationPicker.load();
            return S_OK;
        }

        STDMETHODIMP
        put_DisplayApplicationPicker(
            boolean Value) override
        {
            m_DisplayApplicationPicker.store(Value != FALSE);
            return S_OK;
        }

        STDMETHODIMP
        get_UI(
            wsys::ILauncherUIOptions **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            return m_UI->QueryInterface(__uuidof(wsys::ILauncherUIOptions), reinterpret_cast<void **>(Value));
        }

        STDMETHODIMP
        get_PreferredApplicationPackageFamilyName(
            HSTRING *Value) override
        {
            return GetString(m_PreferredPackage, Value);
        }

        STDMETHODIMP
        put_PreferredApplicationPackageFamilyName(
            HSTRING Value) override
        {
            return SetString(m_PreferredPackage, Value, PackageFamilyNameLimit);
        }

        STDMETHODIMP
        get_PreferredApplicationDisplayName(
            HSTRING *Value) override
        {
            return GetString(m_PreferredName, Value);
        }

        STDMETHODIMP
        put_PreferredApplicationDisplayName(
            HSTRING Value) override
        {
            return SetString(m_PreferredName, Value, DisplayNameLimit);
        }

        STDMETHODIMP
        get_FallbackUri(
            wf::IUriRuntimeClass **Value) override
        {
            if (!Value)
                return E_POINTER;
            std::shared_lock Lock(m_Lock);
            return m_FallbackUri.CopyTo(Value);
        }

        /* Only web and Store addresses may be a fallback; null clears it */
        STDMETHODIMP
        put_FallbackUri(
            wf::IUriRuntimeClass *Value) override
        {
            if (Value)
            {
                rt::String Scheme;
                const HRESULT Status = Value->get_SchemeName(Scheme.Put());
                if (FAILED(Status))
                    return Status;
                if (!IsFallbackScheme(Scheme.View()))
                {
                    return LnOriginateArgumentError(E_INVALIDARG,
                                                    L"Only HTTP, HTTPS, and MS-WINDOWS-STORE URIs may be used as fallback URI.");
                }
            }

            std::unique_lock Lock(m_Lock);
            m_FallbackUri = Value;
            return S_OK;
        }

        STDMETHODIMP
        get_ContentType(
            HSTRING *Value) override
        {
            return GetString(m_ContentType, Value);
        }

        STDMETHODIMP
        put_ContentType(
            HSTRING Value) override
        {
            return SetString(m_ContentType, Value, ContentTypeLimit);
        }

        STDMETHODIMP
        get_TargetApplicationPackageFamilyName(
            HSTRING *Value) override
        {
            return GetString(m_TargetPackage, Value);
        }

        STDMETHODIMP
        put_TargetApplicationPackageFamilyName(
            HSTRING Value) override
        {
            return SetString(m_TargetPackage, Value, PackageFamilyNameLimit);
        }

        STDMETHODIMP
        get_NeighboringFilesQuery(
            IInspectable **Value) override
        {
            if (!Value)
                return E_POINTER;
            std::shared_lock Lock(m_Lock);
            return m_NeighboringFiles.CopyTo(Value);
        }

        STDMETHODIMP
        put_NeighboringFilesQuery(
            IInspectable *Value) override
        {
            std::unique_lock Lock(m_Lock);
            m_NeighboringFiles = Value;
            return S_OK;
        }

        STDMETHODIMP
        get_IgnoreAppUriHandlers(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_IgnoreAppUriHandlers.load();
            return S_OK;
        }

        STDMETHODIMP
        put_IgnoreAppUriHandlers(
            boolean Value) override
        {
            m_IgnoreAppUriHandlers.store(Value != FALSE);
            return S_OK;
        }

        STDMETHODIMP
        get_LimitPickerToCurrentAppAndAppUriHandlers(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_LimitPicker.load();
            return S_OK;
        }

        STDMETHODIMP
        put_LimitPickerToCurrentAppAndAppUriHandlers(
            boolean Value) override
        {
            m_LimitPicker.store(Value != FALSE);
            return S_OK;
        }

        STDMETHODIMP
        ReadSettings(
            LnLaunchSettings *Settings) override
        {
            try
            {
                std::shared_lock Lock(m_Lock);
                Settings->Owner = m_Owner.load();
                Settings->TreatAsUntrusted = m_TreatAsUntrusted.load();
                Settings->DisplayApplicationPicker = m_DisplayApplicationPicker.load();
                Settings->ContentType = ToText(m_ContentType);
                Settings->TargetPackage = ToText(m_TargetPackage);
                if (m_FallbackUri)
                {
                    rt::String Raw;
                    const HRESULT Status = m_FallbackUri->get_RawUri(Raw.Put());
                    if (FAILED(Status))
                        return Status;
                    Settings->FallbackUri = ToText(Raw);
                }
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

    private:
        static bool
        IsFallbackScheme(
            _In_ std::wstring_view Scheme)
        {
            static const PCWSTR Allowed[] = { L"http", L"https", L"ms-windows-store" };

            for (PCWSTR Name : Allowed)
            {
                if (CompareStringOrdinal(Scheme.data(), (int)Scheme.size(), Name, -1, TRUE) == CSTR_EQUAL)
                    return true;
            }
            return false;
        }

        HRESULT
        GetString(
            _In_ const rt::String &Source,
            _Out_ HSTRING *Value)
        {
            if (!Value)
                return E_POINTER;
            std::shared_lock Lock(m_Lock);
            return Source.CopyTo(Value);
        }

        HRESULT
        SetString(
            _Inout_ rt::String &Target,
            _In_opt_ HSTRING Value,
            _In_ UINT32 Limit)
        {
            const HRESULT Status = CheckOptionString(Value, Limit);
            if (FAILED(Status))
                return Status;
            std::unique_lock Lock(m_Lock);
            return Target.Duplicate(Value);
        }

        std::shared_mutex m_Lock;
        rt::ComPtr<LauncherUIOptions> m_UI;
        rt::String m_PreferredPackage;
        rt::String m_PreferredName;
        rt::String m_ContentType;
        rt::String m_TargetPackage;
        rt::ComPtr<wf::IUriRuntimeClass> m_FallbackUri;
        rt::ComPtr<IInspectable> m_NeighboringFiles;
        std::atomic<bool> m_TreatAsUntrusted{ false };
        std::atomic<bool> m_DisplayApplicationPicker{ false };
        std::atomic<bool> m_IgnoreAppUriHandlers{ false };
        std::atomic<bool> m_LimitPicker{ false };
    };

    class FolderLauncherOptions final : public rt::Object<FolderLauncherOptions,
                                                          wsys::IFolderLauncherOptions,
                                                          ViewOptions,
                                                          OwnerWindow,
                                                          rt::Cloaked<ILnSettingsSource>>
    {
    public:
        static PCWSTR ClassName() noexcept { return L"Windows.System.FolderLauncherOptions"; }

        HRESULT
        Setup(VOID)
        {
            m_Items = rt::Make<ItemVector>();
            return m_Items ? S_OK : E_OUTOFMEMORY;
        }

        STDMETHODIMP
        get_ItemsToSelect(
            LnItemVector **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            return m_Items->QueryInterface(__uuidof(LnItemVector), reinterpret_cast<void **>(Value));
        }

        STDMETHODIMP
        ReadSettings(
            LnLaunchSettings *Settings) override
        {
            Settings->Owner = m_Owner.load();
            return S_OK;
        }

    private:
        rt::ComPtr<ItemVector> m_Items;
    };

    template <class T>
    class OptionsFactory final : public rt::ActivationFactory<OptionsFactory<T>>
    {
    public:
        static PCWSTR ClassName() noexcept { return T::ClassName(); }

        STDMETHODIMP
        ActivateInstance(
            IInspectable **Instance) override
        {
            if (!Instance)
                return E_POINTER;
            *Instance = nullptr;

            rt::ComPtr<T> Created = rt::Make<T>();
            if (!Created)
                return E_OUTOFMEMORY;
            const HRESULT Status = Created->Setup();
            if (FAILED(Status))
                return Status;
            *Instance = Created->Identity();
            (*Instance)->AddRef();
            return S_OK;
        }
    };
}

HRESULT
LnCreateLauncherOptionsFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<OptionsFactory<LauncherOptions>>(Factory);
}

HRESULT
LnCreateFolderLauncherOptionsFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<OptionsFactory<FolderLauncherOptions>>(Factory);
}
