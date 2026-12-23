/*
 * PROJECT:     ReactOS Modern Resource Technology
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.ApplicationModel.Resources.ResourceLoader
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "runtime.hpp"

namespace
{
    constexpr WCHAR DefaultSubtree[] = L"Resources";

    /* Errors that GetString turns into an empty string */
    bool
    IsMissing(
        _In_ HRESULT Status)
    {
        return Status == MrmError(ERROR_MRM_NAMED_RESOURCE_NOT_FOUND) || Status == MrmError(ERROR_MRM_NO_MATCH_OR_DEFAULT_CANDIDATE);
    }

    class ResourceLoader final : public rt::Object<ResourceLoader, ar::IResourceLoader, ar::IResourceLoader2>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.Resources.ResourceLoader"; }

        /* Name is a subtree of the main map, or an ms-resource URI naming a map and subtree */
        HRESULT
        Initialize(
            _In_ std::wstring_view Name)
        {
            HRESULT Status = MrmGetProcessPri(m_File);
            if (FAILED(Status))
                return Status;

            std::wstring_view MapName;
            MRM_URI Uri;
            if (MrmParseUri(Name, Uri))
            {
                MapName = Uri.Map;
                m_Subtree = std::move(Uri.Segments);
            }
            else
            {
                m_Subtree.emplace_back(Name);
            }

            Status = m_File->FindMap(MapName, &m_Map);
            if (FAILED(Status))
                return Status;
            if (!m_File->IsScope(m_Map, m_Subtree))
                return MrmError(ERROR_MRM_MAP_NOT_FOUND);
            return S_OK;
        }

        STDMETHODIMP
        GetString(
            HSTRING Resource,
            HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (WindowsIsStringEmpty(Resource))
                return E_INVALIDARG;

            try
            {
                /* A leading slash starts at the root of the map instead of the loader's subtree */
                std::vector<std::wstring> Segments;
                std::wstring_view Text = rt::View(Resource);
                if (Text.front() == L'/')
                    Text.remove_prefix(1);
                else
                    Segments = m_Subtree;
                while (true)
                {
                    const size_t End = Text.find(L'/');
                    Segments.emplace_back(Text.substr(0, End));
                    if (End == std::wstring_view::npos)
                        break;
                    Text.remove_prefix(End + 1);
                }

                MRM_CONTEXT Context;
                MRM_VALUE Result;
                MrmGetDefaultContext(Context);
                const HRESULT Status = MrmResolve(*m_File, m_Map, Segments, Context, Result);
                if (IsMissing(Status))
                    return S_OK;
                if (FAILED(Status))
                    return Status;
                if (Result.Kind == MrmValueEmbedded)
                    return S_OK;
                return rt::MakeString(Result.Text, Value);
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        GetStringForUri(
            wf::IUriRuntimeClass *Uri,
            HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            try
            {
                std::wstring Text;
                MRM_URI Parsed;
                HRESULT Status = MrmUriText(Uri, Text);
                if (FAILED(Status))
                    return Status;

                /* Only a rooted URI names a resource; anything that does not resolve reads as empty */
                UINT Map;
                if (!MrmParseUri(Text, Parsed) || !Parsed.Rooted || FAILED(m_File->FindMap(Parsed.Map, &Map)))
                    return S_OK;

                MRM_CONTEXT Context;
                MRM_VALUE Result;
                MrmGetDefaultContext(Context);
                Status = MrmResolve(*m_File, Map, Parsed.Segments, Context, Result);
                if (FAILED(Status) || Result.Kind == MrmValueEmbedded)
                    return S_OK;
                return rt::MakeString(Result.Text, Value);
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }

    private:
        std::shared_ptr<PriFile> m_File;
        UINT m_Map = 0;
        std::vector<std::wstring> m_Subtree;
    };

    HRESULT
    CreateLoader(
        _In_ std::wstring_view Name,
        _Outptr_ ar::IResourceLoader **Loader)
    {
        if (!Loader)
            return E_POINTER;
        *Loader = nullptr;
        try
        {
            rt::ComPtr<ResourceLoader> Created = rt::Make<ResourceLoader>();
            if (!Created)
                return E_OUTOFMEMORY;
            const HRESULT Status = Created->Initialize(Name);
            if (FAILED(Status))
                return Status;
            *Loader = Created.Detach();
            return S_OK;
        }
        catch (const std::bad_alloc &)
        {
            return E_OUTOFMEMORY;
        }
    }

    class LoaderFactory final : public rt::ActivationFactory<LoaderFactory, ar::IResourceLoaderFactory, ar::IResourceLoaderStatics,
                                                             ar::IResourceLoaderStatics2, ar::IResourceLoaderStatics3, ar::IResourceLoaderStatics4>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.Resources.ResourceLoader"; }

        STDMETHODIMP
        ActivateInstance(
            IInspectable **Instance) override
        {
            if (!Instance)
                return E_POINTER;
            *Instance = nullptr;
            rt::ComPtr<ar::IResourceLoader> Loader;
            const HRESULT Status = CreateLoader(DefaultSubtree, Loader.Put());
            if (FAILED(Status))
                return Status;
            *Instance = Loader.Detach();
            return S_OK;
        }

        STDMETHODIMP
        CreateResourceLoaderByName(
            HSTRING Name,
            ar::IResourceLoader **Loader) override
        {
            if (WindowsIsStringEmpty(Name))
            {
                if (Loader)
                    *Loader = nullptr;
                return E_INVALIDARG;
            }
            return CreateLoader(rt::View(Name), Loader);
        }

        STDMETHODIMP
        GetStringForReference(
            wf::IUriRuntimeClass *Uri,
            HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            rt::ComPtr<ar::IResourceLoader> Loader;
            HRESULT Status = CreateLoader(DefaultSubtree, Loader.Put());
            if (FAILED(Status))
                return Status;
            rt::ComPtr<ar::IResourceLoader2> ByUri;
            Status = Loader.As(ByUri);
            if (FAILED(Status))
                return Status;
            return ByUri->GetStringForUri(Uri, Value);
        }

        STDMETHODIMP
        GetForCurrentView(
            ar::IResourceLoader **Loader) override
        {
            return GetForCurrentViewWithName(rt::StringReference(DefaultSubtree).Get(), Loader);
        }

        STDMETHODIMP
        GetForCurrentViewWithName(
            HSTRING Name,
            ar::IResourceLoader **Loader) override
        {
            if (Loader)
                *Loader = nullptr;
            const HRESULT Status = MrmCheckCurrentView();
            if (FAILED(Status))
                return Status;
            return CreateResourceLoaderByName(Name, Loader);
        }

        STDMETHODIMP
        GetForViewIndependentUse(
            ar::IResourceLoader **Loader) override
        {
            return CreateLoader(DefaultSubtree, Loader);
        }

        STDMETHODIMP
        GetForViewIndependentUseWithName(
            HSTRING Name,
            ar::IResourceLoader **Loader) override
        {
            return CreateResourceLoaderByName(Name, Loader);
        }

        STDMETHODIMP
        GetForUIContext(
            ABI::Windows::UI::IUIContext *Context,
            ar::IResourceLoader **Loader) override
        {
            UNREFERENCED_PARAMETER(Context);
            if (Loader)
                *Loader = nullptr;
            return E_NOTIMPL;
        }

        STDMETHODIMP
        GetDefaultPriPath(
            HSTRING PackageFullName,
            HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            try
            {
                std::wstring Path;
                const HRESULT Status = MrmFindPackagePri(rt::View(PackageFullName), Path);
                if (FAILED(Status))
                    return Status;
                return rt::MakeString(Path, Value);
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }
    };
}

HRESULT
MrmCreateResourceLoaderFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<LoaderFactory>(Factory);
}
