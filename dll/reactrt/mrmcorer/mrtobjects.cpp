/*
 * PROJECT:     ReactOS Modern Resource Technology
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Desktop resource contexts and maps backed by a PRI catalog
 */

#include "runtime.hpp"
#include "mrtobjects.hpp"

#include <urlmon.h>
#include <shlwapi.h>
#include <atomic>
#include <algorithm>

namespace
{
    const PCWSTR Scales[] = { L"100", L"140", L"180", L"80", L"150", L"160", L"225", L"120",
                              L"125", L"200", L"220", L"240", L"250", L"300", L"400", L"500" };
    const PCWSTR Layouts[] = { L"LTR", L"RTL", L"TTBLTR", L"TTBRTL" };
    const PCWSTR Contrasts[] = { L"standard", L"high", L"black", L"white" };

    HRESULT
    CopyText(
        _In_ std::wstring_view Text,
        _Outptr_ PWSTR *Value)
    {
        if (!Value)
            return E_POINTER;
        *Value = static_cast<PWSTR>(CoTaskMemAlloc((Text.size() + 1) * sizeof(**Value)));
        if (!*Value)
            return E_OUTOFMEMORY;
        if (!Text.empty())
            std::copy(Text.begin(), Text.end(), *Value);
        (*Value)[Text.size()] = UNICODE_NULL;
        return S_OK;
    }

    template <class Derived, class Primary, class... Extra>
    class ResourceObject : public Primary, public Extra...
    {
    public:
        ResourceObject() { rt::ObjectCount.fetch_add(1); }
        ~ResourceObject() { rt::ObjectCount.fetch_sub(1); }

        STDMETHODIMP
        QueryInterface(
            _In_ REFIID Iid,
            _Outptr_ void **Object) override
        {
            if (!Object)
                return E_POINTER;
            *Object = nullptr;
            if (Iid == IID_IUnknown || Iid == __uuidof(Primary))
                *Object = static_cast<Primary *>(this);
            else if (!((Iid == __uuidof(Extra) ? (*Object = static_cast<Extra *>(this), true) : false) || ...))
                return E_NOINTERFACE;
            AddRef();
            return S_OK;
        }

        STDMETHODIMP_(ULONG)
        AddRef(VOID) override
        {
            return ++m_References;
        }

        STDMETHODIMP_(ULONG)
        Release(VOID) override
        {
            ULONG Left = m_References.fetch_sub(1) - 1;
            if (!Left)
                delete static_cast<Derived *>(this);
            return Left;
        }

    private:
        std::atomic<ULONG> m_References{ 1 };
    };

    class DesktopContext final : public ResourceObject<DesktopContext, IPriContext, IPriScale, IPriProfile>
    {
    public:
        explicit DesktopContext(
            _In_ const std::shared_ptr<MrtCatalog> &Catalog) noexcept : m_Catalog(Catalog)
        {
        }

        STDMETHODIMP
        GetLanguage(
            _Outptr_ PWSTR *Value) override
        {
            return GetQualifierValue(L"Language", Value);
        }

        STDMETHODIMP
        GetHomeRegion(
            _Outptr_ PWSTR *Value) override
        {
            return GetQualifierValue(L"HomeRegion", Value);
        }

        STDMETHODIMP
        GetLayoutDirection(
            _Out_ UINT *Value) override
        {
            return ReadEnum(MrmLayoutDirection, Layouts, Value);
        }

        STDMETHODIMP
        GetTargetSize(
            _Out_ USHORT *Value) override
        {
            if (!Value)
                return E_POINTER;
            std::scoped_lock Guard(m_Catalog->Lock);
            *Value = static_cast<USHORT>(wcstoul(m_Catalog->Defaults.Values[MrmTargetSize].c_str(), nullptr, 10));
            return S_OK;
        }

        STDMETHODIMP
        GetScale(
            _Out_ UINT *Value) override
        {
            return ReadEnum(MrmScale, Scales, Value);
        }

        STDMETHODIMP
        GetContrast(
            _Out_ UINT *Value) override
        {
            return ReadEnum(MrmContrast, Contrasts, Value);
        }

        STDMETHODIMP
        GetAlternateForm(
            _Outptr_ PWSTR *Value) override
        {
            return GetQualifierValue(L"AlternateForm", Value);
        }

        STDMETHODIMP
        GetQualifierValue(
            _In_ PCWSTR Name,
            _Outptr_ PWSTR *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (!Name || !*Name)
                return E_INVALIDARG;
            int Kind = MrmQualifierFromName(Name);
            if (Kind < 0)
                return CopyText({}, Value);

            std::scoped_lock Guard(m_Catalog->Lock);
            return CopyText(m_Catalog->Defaults.Values[Kind], Value);
        }

        STDMETHODIMP
        SetLanguage(
            _In_ PCWSTR Value) override
        {
            return SetQualifierValue(L"Language", Value);
        }

        STDMETHODIMP
        SetHomeRegion(
            _In_ PCWSTR Value) override
        {
            return SetQualifierValue(L"HomeRegion", Value);
        }

        STDMETHODIMP
        SetLayoutDirection(
            _In_ UINT Value) override
        {
            if (Value >= ARRAYSIZE(Layouts))
                return E_INVALIDARG;
            return SetQualifierValue(L"LayoutDirection", Layouts[Value]);
        }

        STDMETHODIMP
        SetTargetSize(
            _In_ USHORT Value) override
        {
            if (!Value)
                return E_INVALIDARG;
            return SetNumber(MrmTargetSize, Value);
        }

        STDMETHODIMP
        SetScale(
            _In_ UINT Value) override
        {
            if (Value >= ARRAYSIZE(Scales))
                return E_INVALIDARG;
            return SetQualifierValue(L"Scale", Scales[Value]);
        }

        STDMETHODIMP
        SetContrast(
            _In_ UINT Value) override
        {
            if (Value >= ARRAYSIZE(Contrasts))
                return E_INVALIDARG;
            return SetQualifierValue(L"Contrast", Contrasts[Value]);
        }

        STDMETHODIMP
        SetAlternateForm(
            _In_ PCWSTR Value) override
        {
            return SetQualifierValue(L"AlternateForm", Value);
        }

        STDMETHODIMP
        SetQualifierValue(
            _In_ PCWSTR Name,
            _In_ PCWSTR Value) override
        {
            if (!Name || !Value)
                return E_INVALIDARG;
            try
            {
                std::scoped_lock Guard(m_Catalog->Lock);
                return MrmSetContextValue(m_Catalog->Defaults, Name, Value);
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        TrySetQualifierValue(
            _In_ PCWSTR Name,
            _In_ PCWSTR Value,
            _Out_ UINT *Set) override
        {
            if (!Set)
                return E_POINTER;
            *Set = SetQualifierValue(Name, Value);
            return S_OK;
        }

        STDMETHODIMP
        Reset(VOID) override
        {
            return Restore(MrmQualifierCount);
        }

        STDMETHODIMP
        ResetQualifierValue(
            _In_ PCWSTR Name) override
        {
            if (!Name || !*Name)
                return E_INVALIDARG;
            int Kind = MrmQualifierFromName(Name);
            if (Kind < 0)
                return MrmError(ERROR_NOT_FOUND);
            return Restore(Kind);
        }

        STDMETHODIMP
        Clone(
            _Outptr_ IPriContext **Context) override
        {
            if (!Context)
                return E_POINTER;
            *Context = nullptr;
            try
            {
                auto Copy = std::make_shared<MrtCatalog>();
                Copy->File = m_Catalog->File;
                {
                    std::scoped_lock Guard(m_Catalog->Lock);
                    Copy->Defaults = m_Catalog->Defaults;
                }
                return MrtCreateContext(Copy, IID_PPV_ARGS(Context));
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        OverrideToMatch(
            _In_ IPriValue *Candidate) override
        {
            if (!Candidate)
                return E_INVALIDARG;
            UINT Count;
            HRESULT Status = Candidate->GetQualifierCount(&Count);
            if (FAILED(Status))
                return Status;
            for (UINT Index = 0; Index < Count; ++Index)
            {
                PriAttribute Attribute{};
                Status = Candidate->GetQualifier(Index, &Attribute);
                if (SUCCEEDED(Status))
                    Status = SetQualifierValue(Attribute.Name, Attribute.Value);
                CoTaskMemFree(Attribute.Name);
                CoTaskMemFree(Attribute.Value);
                if (FAILED(Status))
                    return Status;
            }
            return S_OK;
        }

        STDMETHODIMP
        GetIntegerScale(
            _Out_ UINT *Scale) override
        {
            if (!Scale)
                return E_POINTER;
            std::scoped_lock Guard(m_Catalog->Lock);
            *Scale = wcstoul(m_Catalog->Defaults.Values[MrmScale].c_str(), nullptr, 10);
            return S_OK;
        }

        STDMETHODIMP
        SetIntegerScale(
            _In_ UINT Scale) override
        {
            return SetNumber(MrmScale, Scale);
        }

        STDMETHODIMP
        IsSystemComponentProfile(
            _Out_ BOOL *System) override
        {
            if (!System)
                return E_POINTER;
            *System = FALSE;
            return S_OK;
        }

    private:
        HRESULT
        ReadEnum(
            _In_ UINT Kind,
            _In_ std::span<const PCWSTR> Choices,
            _Out_ UINT *Value)
        {
            if (!Value)
                return E_POINTER;
            *Value = 0;
            std::scoped_lock Guard(m_Catalog->Lock);
            for (UINT Index = 0; Index < Choices.size(); ++Index)
            {
                if (MrmEqual(m_Catalog->Defaults.Values[Kind], Choices[Index]))
                {
                    *Value = Index;
                    break;
                }
            }
            return S_OK;
        }

        HRESULT
        SetNumber(
            _In_ UINT Kind,
            _In_ UINT Value)
        {
            WCHAR Text[12];
            _ultow(Value, Text, 10);
            return SetQualifierValue(MrmQualifierName(Kind), Text);
        }

        HRESULT
        Restore(
            _In_ UINT Kind)
        {
            try
            {
                MRM_CONTEXT Defaults;
                MrmGetDefaultContext(Defaults);
                std::scoped_lock Guard(m_Catalog->Lock);
                if (Kind == MrmQualifierCount)
                    m_Catalog->Defaults = std::move(Defaults);
                else
                    m_Catalog->Defaults.Values[Kind] = std::move(Defaults.Values[Kind]);
                return S_OK;
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }

        std::shared_ptr<MrtCatalog> m_Catalog;
    };

    using PathParts = std::vector<std::wstring>;

    HRESULT
    ReadQualifiers(
        _In_ MrtCatalog &Catalog,
        _In_opt_ IPriContext *Context,
        _Out_ MRM_CONTEXT &Values)
    {
        if (!Context)
        {
            std::scoped_lock Guard(Catalog.Lock);
            Values = Catalog.Defaults;
            return S_OK;
        }

        for (UINT Index = 0; Index < MrmQualifierCount; ++Index)
        {
            PWSTR Raw = nullptr;
            HRESULT Status = Context->GetQualifierValue(MrmQualifierName(Index), &Raw);
            std::unique_ptr<WCHAR, decltype(&CoTaskMemFree)> Hold(Raw, CoTaskMemFree);
            if (FAILED(Status))
                return Status;
            if (Raw)
                Values.Values[Index] = Raw;
        }
        return S_OK;
    }

    class DesktopValue final : public ResourceObject<DesktopValue, IPriValue, IPriData>
    {
    public:
        DesktopValue(
            _In_ const std::shared_ptr<PriFile> &File,
            _In_ const PRI_CANDIDATE &Candidate,
            _In_ UINT Index,
            _In_ const MRM_CONTEXT &Values,
            _In_ MRM_VALUE &&Value) :
            m_File(File), m_Candidate(Candidate), m_Index(Index),
            m_Value(std::move(Value)), m_Verdict(MrmJudgeCandidate(Values, Candidate))
        {
            m_Values = Values;
        }

        STDMETHODIMP
        ToString(
            _Outptr_ PWSTR *Value) override
        {
            return ReadText(MrmValueString, Value);
        }

        STDMETHODIMP
        ToFilePath(
            _Outptr_ PWSTR *Path) override
        {
            return ReadText(MrmValuePath, Path);
        }

        STDMETHODIMP
        GetType(
            _Outptr_ PWSTR *Type) override
        {
            const PCWSTR Types[] = { L"String", L"Path", L"EmbeddedData" };
            return CopyText(Types[m_Value.Kind], Type);
        }

        STDMETHODIMP
        GetQualifierCount(
            _Out_ UINT *Count) override
        {
            if (!Count)
                return E_POINTER;
            *Count = static_cast<UINT>(m_Candidate.Conditions.size());
            return S_OK;
        }

        STDMETHODIMP
        GetQualifier(
            _In_ UINT Index,
            _Out_ PriAttribute *Qualifier) override
        {
            if (!Qualifier)
                return E_POINTER;
            *Qualifier = {};
            if (Index >= m_Candidate.Conditions.size())
                return MrmError(ERROR_RANGE_NOT_FOUND);

            const auto &Condition = m_Candidate.Conditions[Index];
            HRESULT Status = CopyText(MrmQualifierName(Condition.Kind), &Qualifier->Name);
            if (FAILED(Status))
                return Status;
            Status = CopyText(Condition.Value, &Qualifier->Value);
            if (FAILED(Status))
            {
                CoTaskMemFree(Qualifier->Name);
                Qualifier->Name = nullptr;
                return Status;
            }
            Qualifier->Priority = Condition.Priority;
            Qualifier->Default = Condition.Fallback != 0;
            Qualifier->Score = std::max(0, MrmScoreQualifier(Condition, m_Values)) / 1000.0;
            return S_OK;
        }

        STDMETHODIMP
        GetQualifierValue(
            _In_ PCWSTR Name,
            _Outptr_ PWSTR *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (!Name)
                return E_INVALIDARG;
            for (const auto &Condition : m_Candidate.Conditions)
            {
                if (MrmEqual(MrmQualifierName(Condition.Kind), Name))
                    return CopyText(Condition.Value, Value);
            }
            return MrmError(ERROR_NO_MATCH);
        }

        STDMETHODIMP
        IsDefault(
            _Out_ BOOL *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Verdict.Default;
            return S_OK;
        }

        STDMETHODIMP
        IsMatchAsDefault(
            _Out_ BOOL *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = !m_Verdict.Match && m_Verdict.MatchOrDefault;
            return S_OK;
        }

        STDMETHODIMP
        IsMatch(
            _Out_ BOOL *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Verdict.Match;
            return S_OK;
        }

        STDMETHODIMP
        ToStream(
            _Outptr_ IStream **Stream) override
        {
            if (!Stream)
                return E_POINTER;
            *Stream = nullptr;
            if (m_Value.Kind == MrmValuePath)
                return SHCreateStreamOnFileEx(m_Value.Text.c_str(), STGM_READ | STGM_SHARE_DENY_NONE,
                                              FILE_ATTRIBUTE_NORMAL, FALSE, nullptr, Stream);
            if (m_Value.Kind != MrmValueEmbedded)
                return MrmError(ERROR_MRM_RESOURCE_TYPE_MISMATCH);
            if (m_Value.Bytes.size() > MAXUINT)
                return E_OUTOFMEMORY;
            *Stream = SHCreateMemStream(m_Value.Bytes.data(), static_cast<UINT>(m_Value.Bytes.size()));
            return *Stream ? S_OK : E_OUTOFMEMORY;
        }

        STDMETHODIMP
        GetOrigin(
            _Outptr_ PWSTR *Origin) override
        {
            return CopyText(m_File->Path(), Origin);
        }

        STDMETHODIMP
        GetQuery(
            _Outptr_ PWSTR *Query) override
        {
            WCHAR Text[32] = L"?candidateIndex=";
            _ultow(m_Index, Text + wcslen(Text), 10);
            return CopyText(Text, Query);
        }

    private:
        HRESULT
        ReadText(
            _In_ MRM_VALUE_KIND Kind,
            _Outptr_ PWSTR *Text)
        {
            if (!Text)
                return E_POINTER;
            *Text = nullptr;
            if (m_Value.Kind != Kind)
                return MrmError(ERROR_MRM_RESOURCE_TYPE_MISMATCH);
            return CopyText(m_Value.Text, Text);
        }

        /* Condition strings are views into the mapped PRI. */
        std::shared_ptr<PriFile> m_File;
        PRI_CANDIDATE m_Candidate;
        UINT m_Index;
        MRM_CONTEXT m_Values;
        MRM_VALUE m_Value;
        MRM_VERDICT m_Verdict;
    };

    struct ResourceEntry
    {
        std::shared_ptr<MrtCatalog> Catalog;
        UINT Map;
        std::wstring Uri;
        std::vector<PRI_CANDIDATE> Candidates;

        HRESULT
        Read(
            _In_ size_t Index,
            _In_ const MRM_CONTEXT &Values,
            _Outptr_ IPriValue **Result) const
        {
            if (Index >= Candidates.size())
                return MrmError(ERROR_RANGE_NOT_FOUND);

            MRM_VALUE Value;
            HRESULT Status = Catalog->File->ReadValue(Map, Candidates[Index], Value);
            if (FAILED(Status))
                return Status;
            *Result = new (std::nothrow) DesktopValue(Catalog->File, Candidates[Index],
                                                     static_cast<UINT>(Index), Values, std::move(Value));
            return *Result ? S_OK : E_OUTOFMEMORY;
        }
    };

    class DesktopResults final : public ResourceObject<DesktopResults, IPriResults>
    {
    public:
        DesktopResults(
            _In_ const std::shared_ptr<ResourceEntry> &Entry,
            _In_ MRM_CONTEXT &&Values) :
            m_Entry(Entry), m_Order(MrmRankCandidates(Values, Entry->Candidates))
        {
            m_Values = std::move(Values);
        }

        STDMETHODIMP
        GetCount(
            _Out_ UINT *Count) override
        {
            if (!Count)
                return E_POINTER;
            *Count = static_cast<UINT>(m_Order.size());
            return S_OK;
        }

        STDMETHODIMP
        GetCandidate(
            _In_ UINT Index,
            _Outptr_ IPriValue **Candidate) override
        {
            if (!Candidate)
                return E_POINTER;
            *Candidate = nullptr;
            if (Index >= m_Order.size())
                return MrmError(ERROR_RANGE_NOT_FOUND);
            try
            {
                return m_Entry->Read(m_Order[Index], m_Values, Candidate);
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }

    private:
        std::shared_ptr<ResourceEntry> m_Entry;
        MRM_CONTEXT m_Values;
        std::vector<size_t> m_Order;
    };

    class DesktopName final : public ResourceObject<DesktopName, IPriName>
    {
    public:
        explicit DesktopName(
            _In_ std::shared_ptr<ResourceEntry> Entry) noexcept : m_Entry(std::move(Entry))
        {
        }

        STDMETHODIMP
        GetUri(
            _Outptr_ PWSTR *Uri) override
        {
            return CopyText(m_Entry->Uri, Uri);
        }

        STDMETHODIMP
        GetCandidateCount(
            _Out_ UINT *Count) override
        {
            if (!Count)
                return E_POINTER;
            *Count = static_cast<UINT>(m_Entry->Candidates.size());
            return S_OK;
        }

        STDMETHODIMP
        GetCandidate(
            _In_ UINT Index,
            _Outptr_ IPriValue **Candidate) override
        {
            if (!Candidate)
                return E_POINTER;
            *Candidate = nullptr;
            try
            {
                MRM_CONTEXT Values;
                ReadQualifiers(*m_Entry->Catalog, nullptr, Values);
                return m_Entry->Read(Index, Values, Candidate);
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        Resolve(
            _Outptr_ IPriValue **Result) override
        {
            return ResolveForContext(nullptr, Result);
        }

        STDMETHODIMP
        ResolveForContext(
            _In_opt_ IPriContext *Context,
            _Outptr_ IPriValue **Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            try
            {
                MRM_CONTEXT Values;
                HRESULT Status = ReadQualifiers(*m_Entry->Catalog, Context, Values);
                if (FAILED(Status))
                    return Status;
                size_t Index;
                Status = MrmChooseCandidate(Values, m_Entry->Candidates, &Index);
                if (FAILED(Status))
                    return Status;
                return m_Entry->Read(Index, Values, Result);
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        ResolveAll(
            _Outptr_ IPriResults **Results) override
        {
            return ResolveAllForContext(nullptr, Results);
        }

        STDMETHODIMP
        ResolveAllForContext(
            _In_opt_ IPriContext *Context,
            _Outptr_ IPriResults **Results) override
        {
            if (!Results)
                return E_POINTER;
            *Results = nullptr;
            try
            {
                MRM_CONTEXT Values;
                HRESULT Status = ReadQualifiers(*m_Entry->Catalog, Context, Values);
                if (FAILED(Status))
                    return Status;
                *Results = new (std::nothrow) DesktopResults(m_Entry, std::move(Values));
                return *Results ? S_OK : E_OUTOFMEMORY;
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }

    private:
        std::shared_ptr<ResourceEntry> m_Entry;
    };

    class DesktopMap final : public ResourceObject<DesktopMap, IPriMap, IPriStreams>
    {
    public:
        DesktopMap(
            _In_ const std::shared_ptr<MrtCatalog> &Catalog,
            _In_ UINT Index,
            _In_ PathParts Prefix) noexcept :
            m_Catalog(Catalog), m_Index(Index), m_Prefix(std::move(Prefix))
        {
        }

        STDMETHODIMP
        GetUri(
            _Outptr_ PWSTR *Uri) override
        {
            return MakeUri(nullptr, Uri);
        }

        STDMETHODIMP
        GetSubtree(
            _In_ PCWSTR Path,
            _Outptr_ IPriMap **Map) override
        {
            if (!Map)
                return E_POINTER;
            *Map = nullptr;
            try
            {
                PathParts Parts;
                HRESULT Status = Locate(Path, nullptr, Parts);
                if (FAILED(Status))
                    return Status;
                if (!m_Catalog->File->IsScope(m_Index, Parts))
                    return MrmError(ERROR_MRM_MAP_NOT_FOUND);
                *Map = new (std::nothrow) DesktopMap(m_Catalog, m_Index, std::move(Parts));
                return *Map ? S_OK : E_OUTOFMEMORY;
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        GetString(
            _In_ PCWSTR Name,
            _Outptr_ PWSTR *Value) override
        {
            return Resolve(nullptr, Name, MrmValueString, Value);
        }

        STDMETHODIMP
        GetStringForContext(
            _In_ IPriContext *Context,
            _In_ PCWSTR Name,
            _Outptr_ PWSTR *Value) override
        {
            return Resolve(Context, Name, MrmValueString, Value);
        }

        STDMETHODIMP
        GetFilePath(
            _In_ PCWSTR Name,
            _Outptr_ PWSTR *Path) override
        {
            return Resolve(nullptr, Name, MrmValuePath, Path);
        }

        STDMETHODIMP
        GetFilePathForContext(
            _In_ IPriContext *Context,
            _In_ PCWSTR Name,
            _Outptr_ PWSTR *Path) override
        {
            return Resolve(Context, Name, MrmValuePath, Path);
        }

        STDMETHODIMP
        GetNamedResourceCount(
            _Out_ UINT *Count) override
        {
            if (!Count)
                return E_POINTER;
            *Count = 0;
            try
            {
                *Count = m_Prefix.empty() ? m_Catalog->File->ResourceCount(m_Index) :
                                            m_Catalog->File->CountResources(m_Index, m_Prefix);
                return S_OK;
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        GetNamedResourceUri(
            _In_ UINT Index,
            _Outptr_ PWSTR *Uri) override
        {
            return MakeUri(&Index, Uri);
        }

        STDMETHODIMP
        GetNamedResource(
            _In_ PCWSTR Name,
            _In_ REFIID Iid,
            _Outptr_ void **Object) override
        {
            if (!Object)
                return E_POINTER;
            *Object = nullptr;
            if (Iid != __uuidof(IPriName) && Iid != IID_IUnknown)
                return E_NOINTERFACE;
            try
            {
                PathParts Parts;
                HRESULT Status = Locate(Name, nullptr, Parts);
                if (FAILED(Status))
                    return Status;
                UINT Item;
                Status = m_Catalog->File->FindResource(m_Index, Parts, &Item);
                if (FAILED(Status))
                    return Status;

                auto Entry = std::make_shared<ResourceEntry>();
                Entry->Catalog = m_Catalog;
                Entry->Map = m_Index;
                Entry->Uri = UriFor(Parts);
                Status = m_Catalog->File->GetCandidates(m_Index, Item, Entry->Candidates);
                if (FAILED(Status))
                    return Status;

                *Object = static_cast<IPriName *>(new (std::nothrow) DesktopName(std::move(Entry)));
                return *Object ? S_OK : E_OUTOFMEMORY;
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        GetStream(
            _In_ PCWSTR Name,
            _Outptr_ IStream **Stream) override
        {
            return GetStreamForContext(nullptr, Name, Stream);
        }

        STDMETHODIMP
        GetStreamForContext(
            _In_opt_ IPriContext *Context,
            _In_ PCWSTR Name,
            _Outptr_ IStream **Stream) override
        {
            if (!Stream)
                return E_POINTER;
            *Stream = nullptr;
            rt::ComPtr<IPriData> Data;
            HRESULT Status = GetCandidateForContext(Context, Name, Data.Put());
            if (FAILED(Status))
                return Status;
            return Data->ToStream(Stream);
        }

        STDMETHODIMP
        GetCandidateWithQuery(
            _In_ PCWSTR Name,
            _Outptr_ IPriData **Data) override
        {
            if (!Data)
                return E_POINTER;
            *Data = nullptr;
            PCWSTR Query = Name ? wcschr(Name, L'?') : nullptr;
            if (!Query)
                return GetCandidateForContext(nullptr, Name, Data);

            try
            {
                std::wstring Path(Name, Query);
                static constexpr std::wstring_view Key = L"?candidateIndex=";
                if (std::wstring_view(Query).substr(0, Key.size()) != Key)
                    return GetCandidateForContext(nullptr, Path.c_str(), Data);

                PCWSTR Number = wcsrchr(Query, L'=') + 1;
                if (*Number < L'0' || *Number > L'9')
                    return MrmError(ERROR_MRM_INVALID_RESOURCE_IDENTIFIER);

                rt::ComPtr<IPriName> Resource;
                HRESULT Status = GetNamedResource(Path.c_str(), __uuidof(IPriName), Resource.PutVoid());
                if (FAILED(Status))
                    return Status;
                rt::ComPtr<IPriValue> Candidate;
                Status = Resource->GetCandidate(wcstoul(Number, nullptr, 10), Candidate.Put());
                if (FAILED(Status))
                    return Status;
                return Candidate->QueryInterface(IID_PPV_ARGS(Data));
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        GetCandidateForContext(
            _In_opt_ IPriContext *Context,
            _In_ PCWSTR Name,
            _Outptr_ IPriData **Data) override
        {
            if (!Data)
                return E_POINTER;
            *Data = nullptr;
            rt::ComPtr<IPriName> Resource;
            HRESULT Status = GetNamedResource(Name, __uuidof(IPriName), Resource.PutVoid());
            if (FAILED(Status))
                return Status;
            rt::ComPtr<IPriValue> Candidate;
            Status = Resource->ResolveForContext(Context, Candidate.Put());
            if (FAILED(Status))
                return Status;
            return Candidate->QueryInterface(IID_PPV_ARGS(Data));
        }

        STDMETHODIMP
        GetFullyQualifiedReference(
            _In_ PCWSTR Name,
            _In_opt_ PCWSTR Value,
            _Outptr_ PWSTR *Reference) override
        {
            if (!Reference)
                return E_POINTER;
            *Reference = nullptr;
            try
            {
                PathParts Parts;
                HRESULT Status = Locate(Name, nullptr, Parts);
                if (FAILED(Status))
                    return Status;
                UINT Item;
                Status = m_Catalog->File->FindResource(m_Index, Parts, &Item);
                if (FAILED(Status))
                    return Status;
                std::wstring Text(L"@{");
                if (Value)
                    Text += Value;
                Text += L"?";
                Text += UriFor(Parts);
                Text += L"}";
                return CopyText(Text, Reference);
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        GetFilePathByUri(
            _In_ IUri *Uri,
            _Outptr_ PWSTR *Path) override
        {
            return GetFilePathForContextByUri(nullptr, Uri, Path);
        }

        STDMETHODIMP
        GetFilePathForContextByUri(
            _In_opt_ IPriContext *Context,
            _In_ IUri *Uri,
            _Outptr_ PWSTR *Path) override
        {
            if (!Path)
                return E_POINTER;
            *Path = nullptr;
            if (!Uri)
                return E_INVALIDARG;
            BSTR Text = nullptr;
            HRESULT Status = Uri->GetAbsoluteUri(&Text);
            if (SUCCEEDED(Status))
                Status = Resolve(Context, Text, MrmValuePath, Path);
            SysFreeString(Text);
            return Status;
        }

    private:
        std::wstring
        UriFor(
            _In_ const PathParts &Parts) const
        {
            std::wstring Uri(L"ms-resource://");
            Uri += m_Catalog->File->MapName(m_Index);
            for (const auto &Part : Parts)
            {
                Uri.push_back(L'/');
                Uri += Part;
            }
            return Uri;
        }

        HRESULT
        MakeUri(
            _In_opt_ const UINT *Index,
            _Outptr_ PWSTR *Uri) const
        {
            if (!Uri)
                return E_POINTER;
            *Uri = nullptr;
            try
            {
                std::wstring Text = UriFor(m_Prefix);
                Text.push_back(L'/');
                if (Index)
                {
                    std::wstring Tail;
                    HRESULT Status = m_Catalog->File->ResourcePath(m_Index, m_Prefix, *Index, Tail);
                    if (FAILED(Status))
                        return Status;
                    Text += Tail;
                }
                return CopyText(Text, Uri);
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }

        HRESULT
        Locate(
            _In_ PCWSTR Name,
            _In_opt_ PCWSTR DefaultScope,
            _Out_ PathParts &Parts) const
        {
            if (!Name || !*Name)
                return E_INVALIDARG;
            MRM_URI Uri;
            if (MrmParseUri(Name, Uri))
            {
                if (!Uri.Map.empty() && !MrmEqual(Uri.Map, m_Catalog->File->MapName(m_Index)))
                    return MrmError(ERROR_MRM_MAP_NOT_FOUND);
                Parts = std::move(Uri.Segments);
                return S_OK;
            }

            std::wstring_view Path(Name);
            Parts = m_Prefix;
            if (Path.front() == L'/')
                Path.remove_prefix(1);
            else if (DefaultScope && Parts.empty())
                Parts.emplace_back(DefaultScope);
            while (!Path.empty())
            {
                size_t End = Path.find_first_of(L"/\\");
                Parts.emplace_back(Path.substr(0, End));
                if (End == std::wstring_view::npos)
                    break;
                Path.remove_prefix(End + 1);
            }
            return S_OK;
        }

        HRESULT
        Resolve(
            _In_opt_ IPriContext *Context,
            _In_ PCWSTR Name,
            _In_ MRM_VALUE_KIND Kind,
            _Outptr_ PWSTR *Text) const
        {
            if (!Text)
                return E_POINTER;
            *Text = nullptr;
            try
            {
                PathParts Parts;
                HRESULT Status = Locate(Name, Kind == MrmValuePath ? L"Files" : L"Resources", Parts);
                if (FAILED(Status))
                    return Status;

                MRM_CONTEXT Values;
                Status = ReadQualifiers(*m_Catalog, Context, Values);
                if (FAILED(Status))
                    return Status;

                MRM_VALUE Result;
                Status = MrmResolve(*m_Catalog->File, m_Index, Parts, Values, Result);
                if (FAILED(Status))
                    return Status;
                if (Result.Kind != Kind)
                    return MrmError(ERROR_MRM_RESOURCE_TYPE_MISMATCH);
                return CopyText(Result.Text, Text);
            }
            catch (const std::bad_alloc &)
            {
                return E_OUTOFMEMORY;
            }
        }

        std::shared_ptr<MrtCatalog> m_Catalog;
        UINT m_Index;
        PathParts m_Prefix;
    };
}

HRESULT
MrtCreateContext(
    _In_ const std::shared_ptr<MrtCatalog> &Catalog,
    _In_ REFIID Iid,
    _Outptr_ void **Context)
{
    auto Object = rt::Make<DesktopContext>(Catalog);
    if (!Object)
        return E_OUTOFMEMORY;
    return Object->QueryInterface(Iid, Context);
}

HRESULT
MrtCreateMap(
    _In_ const std::shared_ptr<MrtCatalog> &Catalog,
    _In_ UINT Index,
    _In_ REFIID Iid,
    _Outptr_ void **Map)
{
    auto Object = rt::Make<DesktopMap>(Catalog, Index, PathParts{});
    if (!Object)
        return E_OUTOFMEMORY;
    return Object->QueryInterface(Iid, Map);
}
