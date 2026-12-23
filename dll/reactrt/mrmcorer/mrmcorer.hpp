/*
 * PROJECT:     ReactOS Modern Resource Technology
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations of MrmCoreR.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include <winnls.h>
#include <winreg.h>
#include <winuser.h>
#include <objbase.h>
#include <roapi.h>
#include <winstring.h>

#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <vector>

/* Qualifiers in the order PRI files number them */
enum MRM_QUALIFIER
{
    MrmLanguage = 0,
    MrmContrast,
    MrmScale,
    MrmHomeRegion,
    MrmTargetSize,
    MrmLayoutDirection,
    MrmTheme,
    MrmAlternateForm,
    MrmDXFeatureLevel,
    MrmConfiguration,
    MrmDeviceFamily,
    MrmCustom,
    MrmQualifierCount
};

/* The values candidates are matched against, one per qualifier */
struct MRM_CONTEXT
{
    std::wstring Values[MrmQualifierCount];
};

/* One qualifier a candidate carries */
struct MRM_CONDITION
{
    UINT Kind;
    UINT Priority;
    UINT Fallback;
    std::wstring_view Value;
};

enum MRM_VALUE_KIND
{
    MrmValueString = 0,
    MrmValuePath,
    MrmValueEmbedded
};

/* A resolved candidate value; paths are already joined with the folder of the file holding them */
struct MRM_VALUE
{
    MRM_VALUE_KIND Kind = MrmValueString;
    std::wstring Text;
    std::vector<BYTE> Bytes;
};

/* How a candidate fared against a context */
struct MRM_VERDICT
{
    bool Match = false;
    bool Default = false;
    bool MatchOrDefault = false;
};

class PriFile;

/* A candidate of a named resource, with the qualifiers of its set in stored order */
struct PRI_CANDIDATE
{
    UINT Index;
    UINT Source = 0;
    std::vector<MRM_CONDITION> Conditions;
};

/* A read-only PRI file. The descriptor, maps and tables point into its mapped view */
class PriFile
{
public:
    ~PriFile();

    PriFile(const PriFile &) = delete;
    PriFile &operator=(const PriFile &) = delete;

    static HRESULT
    Open(
        _In_ const std::wstring &Path,
        _Out_ std::shared_ptr<PriFile> &File);

    const std::wstring &Path() const noexcept { return m_Path; }
    const std::wstring &Folder() const noexcept { return m_Folder; }

    /* The descriptor asks for the file's language packs to be merged in at run time */
    bool AutoMerge() const noexcept;

    /* The map named Name, or the primary map when Name is empty */
    HRESULT
    FindMap(
        _In_ std::wstring_view Name,
        _Out_ UINT *Map) const;

    std::wstring_view
    MapName(
        _In_ UINT Map) const;

    UINT MapCount() const noexcept;

    /* Number of named resources in a map */
    UINT
    ResourceCount(
        _In_ UINT Map) const;

    /* A named resource by its path from the map root; scopes are not resources */
    HRESULT
    FindResource(
        _In_ UINT Map,
        _In_ std::span<const std::wstring> Segments,
        _Out_ UINT *Item) const;

    /* TRUE when the path names a scope, which GetSubtree accepts */
    bool
    IsScope(
        _In_ UINT Map,
        _In_ std::span<const std::wstring> Segments) const;

    /* Named resources under a scope, at any depth */
    UINT
    CountResources(
        _In_ UINT Map,
        _In_ std::span<const std::wstring> Segments) const;

    HRESULT
    ResourcePath(
        _In_ UINT Map,
        _In_ std::span<const std::wstring> Scope,
        _In_ UINT Index,
        _Out_ std::wstring &Path) const;

    HRESULT
    GetCandidates(
        _In_ UINT Map,
        _In_ UINT Item,
        _Out_ std::vector<PRI_CANDIDATE> &Candidates) const;

    HRESULT
    ReadValue(
        _In_ UINT Map,
        _In_ const PRI_CANDIDATE &Candidate,
        _Out_ MRM_VALUE &Value) const;

    struct Impl;

private:
    PriFile() = default;

    std::wstring m_Path;
    std::wstring m_Folder;
    std::unique_ptr<Impl> m_Impl;
};

/* Qualifier names as the API spells them */
int
MrmQualifierFromName(
    _In_ std::wstring_view Name);

const wchar_t *
MrmQualifierName(
    _In_ UINT Kind);

/* The process context: system settings plus the global overrides */
void
MrmGetDefaultContext(
    _Out_ MRM_CONTEXT &Context);

/* Sets one qualifier of a context, checking the value as Windows does */
HRESULT
MrmSetContextValue(
    _Inout_ MRM_CONTEXT &Context,
    _In_ std::wstring_view Name,
    _In_ std::wstring_view Value);

/* Process wide qualifier values set through ResourceContext statics */
HRESULT
MrmSetGlobalValue(
    _In_ std::wstring_view Name,
    _In_ std::wstring_view Value);

void
MrmResetGlobalValue(
    _In_opt_ const std::wstring_view *Name);

/* Picks the best candidate; ERROR_MRM_NO_MATCH_OR_DEFAULT_CANDIDATE when none qualifies */
HRESULT
MrmChooseCandidate(
    _In_ const MRM_CONTEXT &Context,
    _In_ std::span<const PRI_CANDIDATE> Candidates,
    _Out_ size_t *Best);

MRM_VERDICT
MrmJudgeCandidate(
    _In_ const MRM_CONTEXT &Context,
    _In_ const PRI_CANDIDATE &Candidate);

/* Candidate positions, best first */
std::vector<size_t>
MrmRankCandidates(
    _In_ const MRM_CONTEXT &Context,
    _In_ std::span<const PRI_CANDIDATE> Candidates);

/* Score of one qualifier in thousandths; negative when the value cannot be matched at all */
int
MrmScoreQualifier(
    _In_ const MRM_CONDITION &Condition,
    _In_ const MRM_CONTEXT &Context);

/* An ms-resource URI split into map name and path segments */
struct MRM_URI
{
    std::wstring Map;
    std::vector<std::wstring> Segments;
    bool Rooted = false;
};

/* FALSE when Text is not an ms-resource URI with a path */
bool
MrmParseUri(
    _In_ std::wstring_view Text,
    _Out_ MRM_URI &Uri);

/* The PRI file of a package, as Windows picks it for that package's resources */
HRESULT
MrmFindPackagePri(
    _In_ std::wstring_view PackageFullName,
    _Out_ std::wstring &Path);

/* The PRI file of the calling process: its package's, else resources.pri beside the executable */
HRESULT
MrmFindProcessPri(
    _Out_ std::wstring &Path);

/* The calling process's PRI, opened once */
HRESULT
MrmGetProcessPri(
    _Out_ std::shared_ptr<PriFile> &File);

/* ERROR_MRM_NO_CURRENT_VIEW_ON_THREAD unless the calling thread has a CoreWindow */
HRESULT
MrmCheckCurrentView(VOID);

/* Opens a PRI file through a small per process cache */
HRESULT
MrmOpenPri(
    _In_ const std::wstring &Path,
    _Out_ std::shared_ptr<PriFile> &File);

/* Resolves a path over files sharing one set of names, such as a PRI and its language packs */
HRESULT
MrmResolveAcross(
    _In_ std::span<const std::shared_ptr<PriFile>> Files,
    _In_ std::wstring_view MapName,
    _In_ std::span<const std::wstring> Segments,
    _In_ const MRM_CONTEXT &Context,
    _Out_ MRM_VALUE &Value);

/* Resolves a path inside a map against a context */
HRESULT
MrmResolve(
    _In_ const PriFile &File,
    _In_ UINT Map,
    _In_ std::span<const std::wstring> Segments,
    _In_ const MRM_CONTEXT &Context,
    _Out_ MRM_VALUE &Value);

inline HRESULT
MrmError(
    _In_ DWORD Code)
{
    return HRESULT_FROM_WIN32(Code);
}

/* Case-insensitive ordinal compare */
bool
MrmEqual(
    _In_ std::wstring_view Left,
    _In_ std::wstring_view Right);

/* Activation factories */
HRESULT
MrmCreateResourceLoaderFactory(
    _Outptr_ IActivationFactory **Factory) noexcept;

HRESULT
MrmCreateResourceManagerFactory(
    _Outptr_ IActivationFactory **Factory) noexcept;

HRESULT
MrmCreateResourceContextFactory(
    _Outptr_ IActivationFactory **Factory) noexcept;
