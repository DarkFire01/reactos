/*
 * PROJECT:     ReactOS Modern Resource Technology
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     ResourceManager, ResourceMap, NamedResource and ResourceCandidate
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "runtime.hpp"

using MrmNamedPair = wfc::IKeyValuePair<HSTRING, arc::NamedResource *>;

namespace
{
    std::mutex ProcessLock;
    std::shared_ptr<PriFile> ProcessPri;

    /* A read only list of interface pointers */
    template <class Public, class Abi>
    class InterfaceIterator final : public rt::Object<InterfaceIterator<Public, Abi>, wfc::IIterator<Public>>
    {
        using Items = std::vector<rt::ComPtr<std::remove_pointer_t<Abi>>>;

    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.Collections.IIterator`1"; }

        explicit InterfaceIterator(
            std::shared_ptr<const Items> List) noexcept : m_List(std::move(List))
        {
        }

        STDMETHODIMP
        get_Current(
            Abi *Current) override
        {
            if (!Current)
                return E_POINTER;
            *Current = nullptr;
            if (m_Index >= m_List->size())
                return E_BOUNDS;
            return (*m_List)[m_Index].CopyTo(Current);
        }

        STDMETHODIMP
        get_HasCurrent(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Index < m_List->size();
            return S_OK;
        }

        STDMETHODIMP
        MoveNext(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            if (m_Index < m_List->size())
                m_Index++;
            *Value = m_Index < m_List->size();
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            UINT32 Capacity,
            Abi *Out,
            UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Out))
                return E_POINTER;
            *Actual = 0;
            while (*Actual < Capacity && m_Index < m_List->size())
            {
                (*m_List)[m_Index++].CopyTo(&Out[*Actual]);
                *Actual += 1;
            }
            return S_OK;
        }

    private:
        std::shared_ptr<const Items> m_List;
        size_t m_Index = 0;
    };

    template <class Public, class Abi, class Naming>
    class InterfaceList final : public rt::Object<InterfaceList<Public, Abi, Naming>, wfc::IVectorView<Public>, wfc::IIterable<Public>>
    {
        using Items = std::vector<rt::ComPtr<std::remove_pointer_t<Abi>>>;

    public:
        static const wchar_t *ClassName() { return Naming::Value; }

        explicit InterfaceList(
            std::shared_ptr<const Items> List) noexcept : m_List(std::move(List))
        {
        }

        STDMETHODIMP
        GetAt(
            UINT32 Index,
            Abi *Item) override
        {
            if (!Item)
                return E_POINTER;
            *Item = nullptr;
            if (Index >= m_List->size())
                return E_BOUNDS;
            return (*m_List)[Index].CopyTo(Item);
        }

        STDMETHODIMP
        get_Size(
            UINT32 *Size) override
        {
            if (!Size)
                return E_POINTER;
            *Size = static_cast<UINT32>(m_List->size());
            return S_OK;
        }

        STDMETHODIMP
        IndexOf(
            Abi Value,
            UINT32 *Index,
            boolean *Found) override
        {
            if (!Index || !Found)
                return E_POINTER;
            *Index = 0;
            *Found = FALSE;
            for (size_t Position = 0; Position < m_List->size(); Position++)
            {
                if ((*m_List)[Position].Get() == Value)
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
            Abi *Out,
            UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Out))
                return E_POINTER;
            *Actual = 0;
            if (Start > m_List->size())
                return E_BOUNDS;
            for (size_t Position = Start; Position < m_List->size() && *Actual < Capacity; Position++)
            {
                (*m_List)[Position].CopyTo(&Out[*Actual]);
                *Actual += 1;
            }
            return S_OK;
        }

        STDMETHODIMP
        First(
            wfc::IIterator<Public> **Iterator) override
        {
            return rt::MakeAs<wfc::IIterator<Public>>(new (std::nothrow) InterfaceIterator<Public, Abi>(m_List), Iterator);
        }

    private:
        std::shared_ptr<const Items> m_List;
    };

    struct QualifierListName
    {
        static constexpr const wchar_t *Value = L"Windows.ApplicationModel.Resources.Core.ResourceQualifierVectorView";
    };

    struct CandidateListName
    {
        static constexpr const wchar_t *Value = L"Windows.ApplicationModel.Resources.Core.ResourceCandidateVectorView";
    };

    using QualifierList = InterfaceList<arc::ResourceQualifier *, arc::IResourceQualifier *, QualifierListName>;
    using CandidateList = InterfaceList<arc::ResourceCandidate *, arc::IResourceCandidate *, CandidateListName>;

    struct QUALIFIER_STATE
    {
        UINT Kind;
        std::wstring Value;
        int Score;
        UINT Fallback;
    };

    class ResourceQualifier final : public rt::Object<ResourceQualifier, arc::IResourceQualifier>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.Resources.Core.ResourceQualifier"; }

        explicit ResourceQualifier(
            QUALIFIER_STATE State) : m_State(std::move(State))
        {
        }

        STDMETHODIMP
        get_QualifierName(
            HSTRING *Value) override
        {
            return rt::MakeString(MrmQualifierName(m_State.Kind), Value);
        }

        STDMETHODIMP
        get_QualifierValue(
            HSTRING *Value) override
        {
            return rt::MakeString(m_State.Value, Value);
        }

        STDMETHODIMP
        get_IsDefault(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_State.Fallback > 0;
            return S_OK;
        }

        STDMETHODIMP
        get_IsMatch(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_State.Score > 0 || m_State.Fallback > 0;
            return S_OK;
        }

        STDMETHODIMP
        get_Score(
            DOUBLE *Value) override
        {
            if (!Value)
                return E_POINTER;
            /* A qualifier that only stands in as a default reports its fallback score */
            if (m_State.Score > 0)
                *Value = m_State.Score / 1000.0;
            else
                *Value = m_State.Fallback / 1000.0;
            return S_OK;
        }

    private:
        QUALIFIER_STATE m_State;
    };

    class ResourceCandidate final : public rt::Object<ResourceCandidate, arc::IResourceCandidate, arc::IResourceCandidate2, arc::IResourceCandidate3>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.Resources.Core.ResourceCandidate"; }

        /* Snapshots the candidate, its value and how it fared against Context */
        HRESULT
        Initialize(
            _In_ const PriFile &File,
            _In_ UINT Map,
            _In_ const PRI_CANDIDATE &Candidate,
            _In_ const MRM_CONTEXT &Context)
        {
            m_Verdict = MrmJudgeCandidate(Context, Candidate);
            for (const MRM_CONDITION &Condition : Candidate.Conditions)
                m_Qualifiers.push_back({ Condition.Kind, std::wstring(Condition.Value), MrmScoreQualifier(Condition, Context), Condition.Fallback });
            return File.ReadValue(Map, Candidate, m_Value);
        }

        STDMETHODIMP
        get_Qualifiers(
            wfc::IVectorView<arc::ResourceQualifier *> **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            try
            {
                auto List = std::make_shared<std::vector<rt::ComPtr<arc::IResourceQualifier>>>();
                for (const QUALIFIER_STATE &State : m_Qualifiers)
                {
                    rt::ComPtr<arc::IResourceQualifier> Item;
                    Item.Attach(new (std::nothrow) ResourceQualifier(State));
                    if (!Item)
                        return E_OUTOFMEMORY;
                    List->push_back(std::move(Item));
                }
                return rt::MakeAs<wfc::IVectorView<arc::ResourceQualifier *>>(new (std::nothrow) QualifierList(std::move(List)), Value);
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        get_IsMatch(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            /* A default that stands in for a missing match counts as a match here */
            *Value = m_Verdict.Match || m_Verdict.MatchOrDefault;
            return S_OK;
        }

        STDMETHODIMP
        get_IsMatchAsDefault(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = !m_Verdict.Match && m_Verdict.MatchOrDefault;
            return S_OK;
        }

        STDMETHODIMP
        get_IsDefault(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Verdict.Default;
            return S_OK;
        }

        STDMETHODIMP
        get_ValueAsString(
            HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (m_Value.Kind == MrmValueEmbedded)
                return MrmError(ERROR_MRM_RESOURCE_TYPE_MISMATCH);
            return rt::MakeString(m_Value.Text, Value);
        }

        /* Storage files are not available yet */
        STDMETHODIMP
        GetValueAsFileAsync(
            IInspectable **Operation) override
        {
            if (Operation)
                *Operation = nullptr;
            return E_NOTIMPL;
        }

        STDMETHODIMP
        GetQualifierValue(
            HSTRING Name,
            HSTRING *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            const int Kind = MrmQualifierFromName(rt::View(Name));
            if (Kind < 0)
                return MrmError(ERROR_MRM_UNKNOWN_QUALIFIER);
            for (const QUALIFIER_STATE &State : m_Qualifiers)
            {
                if (State.Kind == static_cast<UINT>(Kind))
                    return rt::MakeString(State.Value, Value);
            }
            return MrmError(ERROR_NO_MATCH);
        }

        STDMETHODIMP
        GetValueAsStreamAsync(
            IInspectable **Operation) override
        {
            if (Operation)
                *Operation = nullptr;
            return E_NOTIMPL;
        }

        STDMETHODIMP
        get_Kind(
            arc::ResourceCandidateKind *Value) override
        {
            if (!Value)
                return E_POINTER;
            switch (m_Value.Kind)
            {
                case MrmValuePath:
                    *Value = arc::ResourceCandidateKind_File;
                    break;
                case MrmValueEmbedded:
                    *Value = arc::ResourceCandidateKind_EmbeddedData;
                    break;
                default:
                    *Value = arc::ResourceCandidateKind_String;
                    break;
            }
            return S_OK;
        }

    private:
        MRM_VERDICT m_Verdict;
        std::vector<QUALIFIER_STATE> m_Qualifiers;
        MRM_VALUE m_Value;
    };

    HRESULT
    MakeCandidate(
        _In_ const PriFile &File,
        _In_ UINT Map,
        _In_ const PRI_CANDIDATE &Candidate,
        _In_ const MRM_CONTEXT &Context,
        _Outptr_ arc::IResourceCandidate **Out)
    {
        *Out = nullptr;
        rt::ComPtr<ResourceCandidate> Created = rt::Make<ResourceCandidate>();
        if (!Created)
            return E_OUTOFMEMORY;
        const HRESULT Status = Created->Initialize(File, Map, Candidate, Context);
        if (FAILED(Status))
            return Status;
        *Out = Created.Detach();
        return S_OK;
    }

    /* Scopes end in a slash, named resources do not */
    std::wstring
    JoinSegments(
        _In_ std::wstring_view Map,
        _In_ std::span<const std::wstring> Segments,
        _In_ bool Scope)
    {
        std::wstring Text = L"ms-resource://";
        Text += Map;
        Text += L'/';
        for (size_t Index = 0; Index < Segments.size(); Index++)
        {
            if (Index)
                Text += L'/';
            Text += Segments[Index];
        }
        if (Scope && !Segments.empty())
            Text += L'/';
        return Text;
    }

    class NamedResource final : public rt::Object<NamedResource, arc::INamedResource>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.Resources.Core.NamedResource"; }

        NamedResource(
            std::shared_ptr<PriFile> File,
            UINT Map,
            std::vector<std::wstring> Segments) : m_File(std::move(File)), m_Map(Map), m_Segments(std::move(Segments))
        {
        }

        STDMETHODIMP
        get_Uri(
            wf::IUriRuntimeClass **Uri) override
        {
            if (!Uri)
                return E_POINTER;
            try
            {
                return MrmCreateUri(JoinSegments(m_File->MapName(m_Map), m_Segments, false), Uri);
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        get_Candidates(
            wfc::IVectorView<arc::ResourceCandidate *> **Value) override
        {
            return List(nullptr, false, Value);
        }

        STDMETHODIMP
        Resolve(
            arc::IResourceCandidate **Result) override
        {
            return ResolveForContext(nullptr, Result);
        }

        STDMETHODIMP
        ResolveForContext(
            arc::IResourceContext *Context,
            arc::IResourceCandidate **Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            try
            {
                MRM_CONTEXT Values;
                std::vector<PRI_CANDIDATE> Candidates;
                HRESULT Status = MrmReadContext(Context, Values);
                if (SUCCEEDED(Status))
                    Status = LoadCandidates(Candidates);
                size_t Best = 0;
                if (SUCCEEDED(Status))
                    Status = MrmChooseCandidate(Values, Candidates, &Best);
                if (FAILED(Status))
                    return Status;
                return MakeCandidate(*m_File, m_Map, Candidates[Best], Values, Result);
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        ResolveAll(
            wfc::IVectorView<arc::ResourceCandidate *> **Result) override
        {
            return List(nullptr, true, Result);
        }

        STDMETHODIMP
        ResolveAllForContext(
            arc::IResourceContext *Context,
            wfc::IVectorView<arc::ResourceCandidate *> **Result) override
        {
            return List(Context, true, Result);
        }

    private:
        HRESULT
        LoadCandidates(
            _Out_ std::vector<PRI_CANDIDATE> &Candidates)
        {
            UINT Item;
            HRESULT Status = m_File->FindResource(m_Map, m_Segments, &Item);
            if (SUCCEEDED(Status))
                Status = m_File->GetCandidates(m_Map, Item, Candidates);
            return Status;
        }

        /* All candidates, either as stored or best first */
        HRESULT
        List(
            _In_opt_ arc::IResourceContext *Context,
            _In_ bool Ranked,
            _Outptr_ wfc::IVectorView<arc::ResourceCandidate *> **Result)
        {
            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            try
            {
                MRM_CONTEXT Values;
                std::vector<PRI_CANDIDATE> Candidates;
                HRESULT Status = MrmReadContext(Context, Values);
                if (SUCCEEDED(Status))
                    Status = LoadCandidates(Candidates);
                if (FAILED(Status))
                    return Status;

                std::vector<size_t> Order;
                if (Ranked)
                {
                    Order = MrmRankCandidates(Values, Candidates);
                }
                else
                {
                    for (size_t Slot = 0; Slot < Candidates.size(); Slot++)
                        Order.push_back(Slot);
                }

                auto Items = std::make_shared<std::vector<rt::ComPtr<arc::IResourceCandidate>>>();
                for (size_t Slot : Order)
                {
                    rt::ComPtr<arc::IResourceCandidate> Item;
                    Status = MakeCandidate(*m_File, m_Map, Candidates[Slot], Values, Item.Put());
                    if (FAILED(Status))
                        return Status;
                    Items->push_back(std::move(Item));
                }
                return rt::MakeAs<wfc::IVectorView<arc::ResourceCandidate *>>(new (std::nothrow) CandidateList(std::move(Items)), Result);
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }

        std::shared_ptr<PriFile> m_File;
        UINT m_Map;
        std::vector<std::wstring> m_Segments;
    };

    void
    SplitPath(
        _In_ std::wstring_view Text,
        _Inout_ std::vector<std::wstring> &Segments)
    {
        while (true)
        {
            const size_t End = Text.find(L'/');
            Segments.emplace_back(Text.substr(0, End));
            if (End == std::wstring_view::npos)
                return;
            Text.remove_prefix(End + 1);
        }
    }

    class ResourceMap final : public rt::Object<ResourceMap, arc::IResourceMap, wfc::IMapView<HSTRING, arc::NamedResource *>,
                                                wfc::IIterable<MrmNamedPair *>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.Resources.Core.ResourceMap"; }

        ResourceMap(
            std::shared_ptr<PriFile> File,
            UINT Map,
            std::vector<std::wstring> Prefix) : m_File(std::move(File)), m_Map(Map), m_Prefix(std::move(Prefix))
        {
        }

        STDMETHODIMP
        get_Uri(
            wf::IUriRuntimeClass **Uri) override
        {
            if (!Uri)
                return E_POINTER;
            try
            {
                return MrmCreateUri(JoinSegments(m_File->MapName(m_Map), m_Prefix, true), Uri);
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        GetValue(
            HSTRING Resource,
            arc::IResourceCandidate **Value) override
        {
            return GetValueForContext(Resource, nullptr, Value);
        }

        STDMETHODIMP
        GetValueForContext(
            HSTRING Resource,
            arc::IResourceContext *Context,
            arc::IResourceCandidate **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            try
            {
                std::vector<std::wstring> Segments;
                UINT Item;
                HRESULT Status = Locate(rt::View(Resource), Segments);
                if (FAILED(Status))
                    return Status;

                /* A name that is not there gives no candidate rather than an error */
                Status = m_File->FindResource(m_Map, Segments, &Item);
                if (Status == MrmError(ERROR_MRM_NAMED_RESOURCE_NOT_FOUND))
                    return S_OK;
                if (FAILED(Status))
                    return Status;
                rt::ComPtr<arc::INamedResource> Named;
                Named.Attach(new (std::nothrow) NamedResource(m_File, m_Map, std::move(Segments)));
                if (!Named)
                    return E_OUTOFMEMORY;
                return Named->ResolveForContext(Context, Value);
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        GetSubtree(
            HSTRING Reference,
            arc::IResourceMap **Map) override
        {
            if (!Map)
                return E_POINTER;
            *Map = nullptr;
            try
            {
                std::vector<std::wstring> Segments;
                HRESULT Status = Locate(rt::View(Reference), Segments);
                if (FAILED(Status))
                    return Status;
                /* Anything but a scope gives no map rather than an error */
                if (!m_File->IsScope(m_Map, Segments))
                    return S_OK;
                return rt::MakeAs<arc::IResourceMap>(new (std::nothrow) ResourceMap(m_File, m_Map, std::move(Segments)), Map);
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        Lookup(
            HSTRING Key,
            arc::INamedResource **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            try
            {
                std::vector<std::wstring> Segments;
                UINT Item;
                HRESULT Status = Locate(rt::View(Key), Segments);
                if (SUCCEEDED(Status))
                    Status = m_File->FindResource(m_Map, Segments, &Item);
                if (FAILED(Status))
                    return Status;
                return rt::MakeAs<arc::INamedResource>(new (std::nothrow) NamedResource(m_File, m_Map, std::move(Segments)), Value);
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        get_Size(
            UINT32 *Size) override
        {
            if (!Size)
                return E_POINTER;
            *Size = m_File->CountResources(m_Map, m_Prefix);
            return S_OK;
        }

        STDMETHODIMP
        HasKey(
            HSTRING Key,
            boolean *Found) override
        {
            if (!Found)
                return E_POINTER;
            *Found = FALSE;
            try
            {
                std::vector<std::wstring> Segments;
                UINT Item;
                *Found = SUCCEEDED(Locate(rt::View(Key), Segments)) && SUCCEEDED(m_File->FindResource(m_Map, Segments, &Item));
                return S_OK;
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }

        /* The map is not split; both halves come back empty */
        STDMETHODIMP
        Split(
            wfc::IMapView<HSTRING, arc::NamedResource *> **First,
            wfc::IMapView<HSTRING, arc::NamedResource *> **Second) override
        {
            if (!First || !Second)
                return E_POINTER;
            *First = nullptr;
            *Second = nullptr;
            return S_OK;
        }

        /* Enumerating every named resource is not supported yet */
        STDMETHODIMP
        First(
            wfc::IIterator<MrmNamedPair *> **Iterator) override
        {
            if (Iterator)
                *Iterator = nullptr;
            return E_NOTIMPL;
        }

    private:
        /* A name relative to this map, or an ms-resource URI naming the whole path */
        HRESULT
        Locate(
            _In_ std::wstring_view Name,
            _Out_ std::vector<std::wstring> &Segments)
        {
            Segments.clear();
            if (Name.empty())
                return E_INVALIDARG;

            MRM_URI Uri;
            if (MrmParseUri(Name, Uri))
            {
                if (!Uri.Map.empty() && !MrmEqual(Uri.Map, m_File->MapName(m_Map)))
                    return MrmError(ERROR_MRM_MAP_NOT_FOUND);
                Segments = std::move(Uri.Segments);
                return S_OK;
            }

            Segments = m_Prefix;
            if (Name.front() == L'/')
                Name.remove_prefix(1);
            SplitPath(Name, Segments);
            return S_OK;
        }

        std::shared_ptr<PriFile> m_File;
        UINT m_Map;
        std::vector<std::wstring> m_Prefix;
    };

    class ResourceManager final : public rt::Object<ResourceManager, arc::IResourceManager>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.Resources.Core.ResourceManager"; }

        explicit ResourceManager(
            std::shared_ptr<PriFile> File) : m_File(std::move(File))
        {
        }

        STDMETHODIMP
        get_MainResourceMap(
            arc::IResourceMap **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            try
            {
                UINT Map;
                const HRESULT Status = m_File->FindMap(std::wstring_view(), &Map);
                if (FAILED(Status))
                    return Status;
                return rt::MakeAs<arc::IResourceMap>(new (std::nothrow) ResourceMap(m_File, Map, {}), Value);
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        get_AllResourceMaps(
            wfc::IMapView<HSTRING, arc::ResourceMap *> **Maps) override
        {
            if (Maps)
                *Maps = nullptr;
            return E_NOTIMPL;
        }

        STDMETHODIMP
        get_DefaultContext(
            arc::IResourceContext **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            std::scoped_lock Lock(m_Lock);
            if (!m_Context)
            {
                try
                {
                    MRM_CONTEXT Defaults;
                    MrmGetDefaultContext(Defaults);
                    const HRESULT Status = MrmCreateContext(Defaults, m_Context.Put());
                    if (FAILED(Status))
                        return Status;
                }
                catch (const std::bad_alloc &)
                {
                    return E_OUTOFMEMORY;
                }
            }
            return m_Context.CopyTo(Value);
        }

        /* Loading more PRI files takes storage files, which are not available yet */
        STDMETHODIMP
        LoadPriFiles(
            IInspectable *Files) override
        {
            UNREFERENCED_PARAMETER(Files);
            return E_NOTIMPL;
        }

        STDMETHODIMP
        UnloadPriFiles(
            IInspectable *Files) override
        {
            UNREFERENCED_PARAMETER(Files);
            return E_NOTIMPL;
        }

    private:
        std::shared_ptr<PriFile> m_File;
        std::mutex m_Lock;
        rt::ComPtr<arc::IResourceContext> m_Context;
    };

    std::mutex ManagerLock;
    rt::ComPtr<arc::IResourceManager> CurrentManager;

    class ManagerFactory final : public rt::ActivationFactory<ManagerFactory, arc::IResourceManagerStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.Resources.Core.ResourceManager"; }

        STDMETHODIMP
        get_Current(
            arc::IResourceManager **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;

            std::scoped_lock Lock(ManagerLock);
            if (!CurrentManager)
            {
                std::shared_ptr<PriFile> File;
                const HRESULT Status = MrmGetProcessPri(File);
                if (FAILED(Status))
                    return Status;
                try
                {
                    CurrentManager.Attach(new (std::nothrow) ResourceManager(std::move(File)));
                }
                catch (const std::bad_alloc &)
                {
                    return E_OUTOFMEMORY;
                }
                if (!CurrentManager)
                    return E_OUTOFMEMORY;
            }
            return CurrentManager.CopyTo(Value);
        }

        STDMETHODIMP
        IsResourceReference(
            HSTRING Reference,
            boolean *Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = FALSE;
            try
            {
                MRM_URI Uri;
                *Result = MrmParseUri(rt::View(Reference), Uri);
                return S_OK;
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }
    };
}

HRESULT
MrmGetProcessPri(
    _Out_ std::shared_ptr<PriFile> &File)
{
    File.reset();
    std::scoped_lock Lock(ProcessLock);
    if (!ProcessPri)
    {
        try
        {
            std::wstring Path;
            HRESULT Status = MrmFindProcessPri(Path);
            if (SUCCEEDED(Status))
                Status = MrmOpenPri(Path, ProcessPri);
            if (FAILED(Status))
                return Status;
        }
        catch (const std::bad_alloc &)
        {
            return E_OUTOFMEMORY;
        }
    }
    File = ProcessPri;
    return S_OK;
}

HRESULT
MrmCheckCurrentView(VOID)
{
    rt::ComPtr<wuc::ICoreWindowStatic> Statics;
    rt::ComPtr<wuc::ICoreWindow> Window;
    if (SUCCEEDED(RoGetActivationFactory(rt::StringReference(L"Windows.UI.Core.CoreWindow").Get(), __uuidof(wuc::ICoreWindowStatic), Statics.PutVoid())) &&
        SUCCEEDED(Statics->GetForCurrentThread(Window.Put())) && Window)
    {
        return S_OK;
    }
    return MrmError(ERROR_MRM_NO_CURRENT_VIEW_ON_THREAD);
}

HRESULT
MrmCreateUri(
    _In_ std::wstring_view Text,
    _Outptr_ wf::IUriRuntimeClass **Uri)
{
    *Uri = nullptr;
    rt::ComPtr<wf::IUriRuntimeClassFactory> Factory;
    HRESULT Status = RoGetActivationFactory(rt::StringReference(L"Windows.Foundation.Uri").Get(), __uuidof(wf::IUriRuntimeClassFactory), Factory.PutVoid());
    if (FAILED(Status))
        return Status;
    return Factory->CreateUri(rt::StringReference(Text).Get(), Uri);
}

HRESULT
MrmUriText(
    _In_ wf::IUriRuntimeClass *Uri,
    _Out_ std::wstring &Text)
{
    Text.clear();
    if (!Uri)
        return E_INVALIDARG;
    rt::String Raw;
    const HRESULT Status = Uri->get_RawUri(Raw.Put());
    if (FAILED(Status))
        return Status;
    Text = Raw.View();
    return S_OK;
}

HRESULT
MrmCreateResourceManagerFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<ManagerFactory>(Factory);
}
