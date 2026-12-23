/*
 * PROJECT:     ReactOS Modern Resource Technology
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     MrtResourceManager, the classic COM resource manager XAML loads first
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "runtime.hpp"

#include <atomic>

#include "mrtobjects.hpp"

namespace
{
    class MrtResourceManager final : public IMrtResourceManager, public IMrtResourceManager2
    {
    public:
        MrtResourceManager() noexcept
        {
            rt::ObjectCount.fetch_add(1);
        }

        ~MrtResourceManager()
        {
            rt::ObjectCount.fetch_sub(1);
        }

        STDMETHODIMP
        QueryInterface(
            _In_ REFIID Iid,
            _Outptr_ void **Object) override
        {
            if (!Object)
                return E_POINTER;
            if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, __uuidof(IMrtResourceManager)))
                *Object = static_cast<IMrtResourceManager *>(this);
            else if (IsEqualIID(Iid, __uuidof(IMrtResourceManager2)))
                *Object = static_cast<IMrtResourceManager2 *>(this);
            else
            {
                *Object = nullptr;
                return E_NOINTERFACE;
            }
            AddRef();
            return S_OK;
        }

        STDMETHODIMP_(ULONG) AddRef() override { return ++m_References; }

        STDMETHODIMP_(ULONG)
        Release() override
        {
            const ULONG Remaining = --m_References;
            if (Remaining == 0)
                delete this;
            return Remaining;
        }

        /* IMrtResourceManager */
        STDMETHODIMP
        Initialize() override
        {
            return TryInitializeForCurrentApplication();
        }

        STDMETHODIMP
        InitializeForCurrentApplication() override
        {
            return TryInitializeForCurrentApplication();
        }

        STDMETHODIMP
        InitializeForPackage(
            _In_ PCWSTR PackageName) override
        {
            if (!PackageName || !*PackageName)
                return E_INVALIDARG;
            return Load(PackageName, nullptr);
        }

        STDMETHODIMP
        InitializeForFile(
            _In_ PCWSTR PriPath) override
        {
            if (!PriPath || !*PriPath)
                return E_INVALIDARG;
            return Load(nullptr, PriPath);
        }

        STDMETHODIMP
        GetMainResourceMap(
            _In_ REFIID Iid,
            _Outptr_ void **Map) override
        {
            return OpenMap({}, Iid, Map);
        }

        STDMETHODIMP
        GetResourceMap(
            _In_ PCWSTR Name,
            _In_ REFIID Iid,
            _Outptr_ void **Map) override
        {
            if (!Map)
                return E_POINTER;
            *Map = nullptr;
            if (!Name || !*Name)
                return E_INVALIDARG;
            return OpenMap(Name, Iid, Map);
        }

        STDMETHODIMP
        GetDefaultContext(
            _In_ REFIID Iid,
            _Outptr_ void **Context) override
        {
            if (!Context)
                return E_POINTER;
            *Context = nullptr;
            if (Iid != __uuidof(IPriContext) && Iid != __uuidof(IPriScale) && Iid != __uuidof(IPriProfile))
                return E_NOINTERFACE;

            auto Catalog = Snapshot();
            if (!Catalog)
                return MrmError(ERROR_NOT_READY);
            return MrtCreateContext(Catalog, Iid, Context);
        }

        STDMETHODIMP
        GetReference(
            _In_ REFIID Iid,
            _Outptr_ void **Reference) override
        {
            UNREFERENCED_PARAMETER(Iid);
            *Reference = nullptr;
            return MrmError(ERROR_NOT_READY);
        }

        STDMETHODIMP
        IsResourceReference(
            _In_ PCWSTR Text,
            _Out_ BOOL *IsReference) override
        {
            if (!IsReference)
                return E_INVALIDARG;
            *IsReference = FALSE;
            if (!Text)
                return E_INVALIDARG;

            try
            {
                MRM_URI Uri;
                *IsReference = MrmParseUri(Text, Uri);
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        /* IMrtResourceManager2 */
        STDMETHODIMP
        InitializeForPackageFile(
            _In_ PCWSTR PackageName,
            _In_ PCWSTR PriPath) override
        {
            if (!PackageName || !*PackageName)
                return E_INVALIDARG;
            return InitializeForFile(PriPath);
        }

        STDMETHODIMP
        TryInitializeForCurrentApplication() override
        {
            return Load(nullptr, nullptr);
        }

        STDMETHODIMP
        InitializeForInboxApplication(
            _In_ PCWSTR Name,
            _In_ PCWSTR PriPath) override
        {
            return InitializeForPackageFile(Name, PriPath);
        }

    private:
        std::shared_ptr<MrtCatalog>
        Snapshot(VOID)
        {
            std::scoped_lock Guard(m_Lock);
            return m_Catalog;
        }

        HRESULT
        Load(
            _In_opt_ PCWSTR PackageName,
            _In_opt_ PCWSTR PriPath)
        {
            if (Snapshot())
                return MrmError(ERROR_ALREADY_INITIALIZED);

            try
            {
                std::wstring Path;
                HRESULT Status = S_OK;
                if (PriPath)
                    Path = PriPath;
                else if (PackageName)
                    Status = MrmFindPackagePri(PackageName, Path);
                else
                    Status = MrmFindProcessPri(Path);
                if (FAILED(Status))
                    return Status;

                auto Catalog = std::make_shared<MrtCatalog>();
                Status = MrmOpenPri(Path, Catalog->File);
                if (FAILED(Status))
                    return Status;
                MrmGetDefaultContext(Catalog->Defaults);

                std::scoped_lock Guard(m_Lock);
                if (m_Catalog)
                    return MrmError(ERROR_ALREADY_INITIALIZED);
                m_Catalog = std::move(Catalog);
                return S_OK;
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }

        HRESULT
        OpenMap(
            _In_ std::wstring_view Name,
            _In_ REFIID Iid,
            _Outptr_ void **Map)
        {
            if (!Map)
                return E_POINTER;
            *Map = nullptr;
            if (Iid != __uuidof(IPriMap))
                return E_NOINTERFACE;
            auto Catalog = Snapshot();
            if (!Catalog)
                return MrmError(ERROR_NOT_READY);

            UINT Index;
            HRESULT Status = Catalog->File->FindMap(Name, &Index);
            if (FAILED(Status))
                return Status;
            return MrtCreateMap(Catalog, Index, Iid, Map);
        }

        std::mutex m_Lock;
        std::shared_ptr<MrtCatalog> m_Catalog;
        std::atomic<ULONG> m_References{ 1 };
    };

    class MrtResourceManagerFactory final : public IClassFactory
    {
    public:
        STDMETHODIMP
        QueryInterface(
            _In_ REFIID Iid,
            _Outptr_ void **Object) override
        {
            if (!Object)
                return E_POINTER;
            if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, IID_IClassFactory))
            {
                *Object = static_cast<IClassFactory *>(this);
                AddRef();
                return S_OK;
            }
            *Object = nullptr;
            return E_NOINTERFACE;
        }

        /* The factory is static and lives with the module */
        STDMETHODIMP_(ULONG) AddRef() override { return 2; }
        STDMETHODIMP_(ULONG) Release() override { return 1; }

        STDMETHODIMP
        CreateInstance(
            _In_opt_ IUnknown *Outer,
            _In_ REFIID Iid,
            _Outptr_ void **Object) override
        {
            if (!Object)
                return E_POINTER;
            *Object = nullptr;
            if (Outer)
                return CLASS_E_NOAGGREGATION;

            MrtResourceManager *Manager = new (std::nothrow) MrtResourceManager();
            if (!Manager)
                return E_OUTOFMEMORY;
            const HRESULT Status = Manager->QueryInterface(Iid, Object);
            Manager->Release();
            return Status;
        }

        STDMETHODIMP
        LockServer(
            _In_ BOOL Lock) override
        {
            if (Lock)
                rt::ObjectCount.fetch_add(1);
            else
                rt::ObjectCount.fetch_sub(1);
            return S_OK;
        }
    };

    MrtResourceManagerFactory ManagerFactory;
}

extern "C"
HRESULT
WINAPI
DllGetClassObject(
    _In_ REFCLSID ClassId,
    _In_ REFIID Iid,
    _Outptr_ LPVOID *Object)
{
    if (!Object)
        return E_POINTER;
    *Object = nullptr;
    if (!IsEqualCLSID(ClassId, ClsidMrtResourceManager))
        return CLASS_E_CLASSNOTAVAILABLE;
    return ManagerFactory.QueryInterface(Iid, Object);
}
