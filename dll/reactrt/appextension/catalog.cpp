/*
 * PROJECT:     ReactOS App Extension Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.ApplicationModel.AppExtensions.AppExtensionCatalog
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "appextension.hpp"

template <>
struct rt::InterfaceName<wf::IAsyncOperation<bool>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Boolean>";
};

template <>
struct rt::InterfaceName<wf::IAsyncOperation<wfc::IVectorView<wame::AppExtension *> *>>
{
    static constexpr const wchar_t *Value =
        L"Windows.Foundation.IAsyncOperation`1<Windows.Foundation.Collections.IVectorView`1<Windows.ApplicationModel.AppExtensions.AppExtension>>";
};

/*
 * Windows answers from the AppExtension rows the deployment service keeps in the state repository.
 * Package deployment here does not record uap3:AppExtension declarations, so every catalog finds no
 * extensions and no package change is ever reported to it.
 */
namespace
{
    using ExtensionsOperation = rt::AsyncOperation<wf::IAsyncOperation<wfc::IVectorView<wame::AppExtension *> *>>;
    using RemoveOperation = rt::AsyncOperation<wf::IAsyncOperation<bool>>;

    using InstalledHandler = wf::ITypedEventHandler<wame::AppExtensionCatalog *, wame::AppExtensionPackageInstalledEventArgs *>;
    using UpdatingHandler = wf::ITypedEventHandler<wame::AppExtensionCatalog *, wame::AppExtensionPackageUpdatingEventArgs *>;
    using UpdatedHandler = wf::ITypedEventHandler<wame::AppExtensionCatalog *, wame::AppExtensionPackageUpdatedEventArgs *>;
    using UninstallingHandler = wf::ITypedEventHandler<wame::AppExtensionCatalog *, wame::AppExtensionPackageUninstallingEventArgs *>;
    using StatusChangedHandler = wf::ITypedEventHandler<wame::AppExtensionCatalog *, wame::AppExtensionPackageStatusChangedEventArgs *>;

    class ExtensionList;

    class ExtensionIterator final : public rt::Object<ExtensionIterator, wfc::IIterator<wame::AppExtension *>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.Collections.IIterator`1<Windows.ApplicationModel.AppExtensions.AppExtension>"; }

        explicit ExtensionIterator(
            _In_ ExtensionList *List) noexcept;

        STDMETHODIMP
        get_Current(
            _Out_ wame::IAppExtension **Item) override;

        STDMETHODIMP
        get_HasCurrent(
            _Out_ boolean *Value) override;

        STDMETHODIMP
        MoveNext(
            _Out_ boolean *Value) override;

        STDMETHODIMP
        GetMany(
            _In_ UINT32 Capacity,
            _Out_writes_to_(Capacity, *Actual) wame::IAppExtension **Items,
            _Out_ UINT32 *Actual) override;

    private:
        rt::ComPtr<ExtensionList> m_List;
        UINT32 m_Index = 0;
    };

    /* Snapshot of the extensions a find returned */
    class ExtensionList final
        : public rt::Object<ExtensionList, wfc::IVectorView<wame::AppExtension *>, wfc::IIterable<wame::AppExtension *>>
    {
    public:
        static constexpr ULONG WeakReferenceSlot = 2;
        static const wchar_t *ClassName() { return L"Windows.Foundation.Collections.IVectorView`1<Windows.ApplicationModel.AppExtensions.AppExtension>"; }

        std::vector<rt::ComPtr<wame::IAppExtension>> Items;

        STDMETHODIMP
        GetAt(
            _In_ UINT32 Index,
            _Out_ wame::IAppExtension **Item) override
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
            _Out_ UINT32 *Size) override
        {
            if (!Size)
                return E_POINTER;
            *Size = static_cast<UINT32>(Items.size());
            return S_OK;
        }

        STDMETHODIMP
        IndexOf(
            _In_opt_ wame::IAppExtension *Item,
            _Out_ UINT32 *Index,
            _Out_ boolean *Found) override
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
            _In_ UINT32 Start,
            _In_ UINT32 Capacity,
            _Out_writes_to_(Capacity, *Actual) wame::IAppExtension **Out,
            _Out_ UINT32 *Actual) override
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
            _Out_ wfc::IIterator<wame::AppExtension *> **Iterator) override
        {
            return rt::MakeAs(new (std::nothrow) ExtensionIterator(this), Iterator);
        }
    };

    ExtensionIterator::ExtensionIterator(
        _In_ ExtensionList *List) noexcept : m_List(List)
    {
    }

    STDMETHODIMP
    ExtensionIterator::get_Current(
        _Out_ wame::IAppExtension **Item)
    {
        return m_List->GetAt(m_Index, Item);
    }

    STDMETHODIMP
    ExtensionIterator::get_HasCurrent(
        _Out_ boolean *Value)
    {
        if (!Value)
            return E_POINTER;
        *Value = m_Index < m_List->Items.size();
        return S_OK;
    }

    STDMETHODIMP
    ExtensionIterator::MoveNext(
        _Out_ boolean *Value)
    {
        if (!Value)
            return E_POINTER;
        if (m_Index < m_List->Items.size())
            m_Index++;
        *Value = m_Index < m_List->Items.size();
        return S_OK;
    }

    STDMETHODIMP
    ExtensionIterator::GetMany(
        _In_ UINT32 Capacity,
        _Out_writes_to_(Capacity, *Actual) wame::IAppExtension **Items,
        _Out_ UINT32 *Actual)
    {
        const HRESULT Status = m_List->GetMany(m_Index, Capacity, Items, Actual);
        if (SUCCEEDED(Status))
            m_Index += *Actual;
        return Status;
    }

    /* Callers outside an app container pass the packageQuery capability check Windows makes */
    HRESULT
    CheckHostPermission(VOID)
    {
        HANDLE Token;
        DWORD IsContainer = 0;
        DWORD Length;
        BOOL Queried;

        if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &Token))
        {
            if (GetLastError() != ERROR_NO_TOKEN)
                return HRESULT_FROM_WIN32(GetLastError());
            if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
                return HRESULT_FROM_WIN32(GetLastError());
        }
        Queried = GetTokenInformation(Token, TokenIsAppContainer, &IsContainer, sizeof(IsContainer), &Length);
        CloseHandle(Token);
        if (!Queried)
            return HRESULT_FROM_WIN32(GetLastError());

        /* No host declarations are recorded, so an app container can never be shown to be a host */
        return IsContainer ? E_ACCESSDENIED : S_OK;
    }

    /* The removal prompt is owned by the CoreWindow of the calling thread */
    HRESULT
    CheckCallerWindow(VOID)
    {
        rt::ComPtr<wuc::ICoreWindowStatic> Statics;
        rt::ComPtr<wuc::ICoreWindow> Window;
        HRESULT Status;

        Status = RoGetActivationFactory(rt::StringReference(L"Windows.UI.Core.CoreWindow").Get(),
                                        __uuidof(wuc::ICoreWindowStatic),
                                        Statics.PutVoid());
        if (FAILED(Status))
            return Status;
        Status = Statics->GetForCurrentThread(Window.Put());
        if (FAILED(Status))
            return Status;
        return Window ? S_OK : HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    }

    class AppExtensionCatalog final
        : public rt::Object<AppExtensionCatalog, wame::IAppExtensionCatalog, wame::IAppExtensionCatalog2>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.AppExtensions.AppExtensionCatalog"; }

        HRESULT
        Initialize(
            _In_opt_ HSTRING Name)
        {
            return WindowsDuplicateString(Name, m_Name.Put());
        }

        STDMETHODIMP
        GetTrustLevel(
            _Out_ TrustLevel *Level) override
        {
            if (!Level)
                return E_POINTER;
            *Level = PartialTrust;
            return S_OK;
        }

        STDMETHODIMP
        FindAllAsync(
            _Out_ wf::IAsyncOperation<wfc::IVectorView<wame::AppExtension *> *> **Operation) override
        {
            rt::ComPtr<wfc::IVectorView<wame::AppExtension *>> Found;
            HRESULT Status;

            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            Status = FindAll(Found.Put());
            if (FAILED(Status))
                return Status;

            rt::ComPtr<ExtensionsOperation> Created = rt::Make<ExtensionsOperation>();
            if (!Created)
                return E_OUTOFMEMORY;
            Created->Complete(Found.Get());
            *Operation = Created.Detach();
            return S_OK;
        }

        STDMETHODIMP
        RequestRemovePackageAsync(
            _In_opt_ HSTRING PackageFullName,
            _Out_ IInspectable **Operation) override
        {
            HRESULT Status;

            UNREFERENCED_PARAMETER(PackageFullName);

            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            Status = CheckHostPermission();
            if (FAILED(Status))
                return Status;
            Status = CheckCallerWindow();
            if (FAILED(Status))
                return Status;

            /* A package outside the catalog is never offered for removal */
            rt::ComPtr<RemoveOperation> Created = rt::Make<RemoveOperation>();
            if (!Created)
                return E_OUTOFMEMORY;
            Created->Complete(false);
            *Operation = static_cast<IInspectable *>(static_cast<wf::IAsyncOperation<bool> *>(Created.Detach()));
            return S_OK;
        }

        STDMETHODIMP
        add_PackageInstalled(
            _In_ InstalledHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return m_Installed.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_PackageInstalled(
            _In_ EventRegistrationToken Token) override
        {
            return m_Installed.Remove(Token);
        }

        STDMETHODIMP
        add_PackageUpdating(
            _In_ UpdatingHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return m_Updating.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_PackageUpdating(
            _In_ EventRegistrationToken Token) override
        {
            return m_Updating.Remove(Token);
        }

        STDMETHODIMP
        add_PackageUpdated(
            _In_ UpdatedHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return m_Updated.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_PackageUpdated(
            _In_ EventRegistrationToken Token) override
        {
            return m_Updated.Remove(Token);
        }

        STDMETHODIMP
        add_PackageUninstalling(
            _In_ UninstallingHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return m_Uninstalling.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_PackageUninstalling(
            _In_ EventRegistrationToken Token) override
        {
            return m_Uninstalling.Remove(Token);
        }

        STDMETHODIMP
        add_PackageStatusChanged(
            _In_ StatusChangedHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return m_StatusChanged.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_PackageStatusChanged(
            _In_ EventRegistrationToken Token) override
        {
            return m_StatusChanged.Remove(Token);
        }

        STDMETHODIMP
        FindAll(
            _Out_ wfc::IVectorView<wame::AppExtension *> **Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            return rt::MakeAs(new (std::nothrow) ExtensionList(), Result);
        }

    private:
        rt::String m_Name;
        rt::EventSource<InstalledHandler> m_Installed;
        rt::EventSource<UpdatingHandler> m_Updating;
        rt::EventSource<UpdatedHandler> m_Updated;
        rt::EventSource<UninstallingHandler> m_Uninstalling;
        rt::EventSource<StatusChangedHandler> m_StatusChanged;
    };

    class AppExtensionCatalogFactory final
        : public rt::ActivationFactory<AppExtensionCatalogFactory, wame::IAppExtensionCatalogStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.AppExtensions.AppExtensionCatalog"; }

        STDMETHODIMP
        GetTrustLevel(
            _Out_ TrustLevel *Level) override
        {
            if (!Level)
                return E_POINTER;
            *Level = PartialTrust;
            return S_OK;
        }

        /* Any name opens a catalog, an empty one included */
        STDMETHODIMP
        Open(
            _In_opt_ HSTRING AppExtensionName,
            _Out_ wame::IAppExtensionCatalog **Value) override
        {
            HRESULT Status;

            if (!Value)
                return E_INVALIDARG;
            *Value = nullptr;

            rt::ComPtr<AppExtensionCatalog> Catalog = rt::Make<AppExtensionCatalog>();
            if (!Catalog)
                return E_OUTOFMEMORY;
            Status = Catalog->Initialize(AppExtensionName);
            if (FAILED(Status))
                return Status;
            *Value = static_cast<wame::IAppExtensionCatalog *>(Catalog.Detach());
            return S_OK;
        }
    };
}

HRESULT
AeCreateCatalogFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<AppExtensionCatalogFactory>(Factory);
}
