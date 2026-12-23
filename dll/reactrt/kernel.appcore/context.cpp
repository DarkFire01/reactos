/*
 * PROJECT:     ReactOS AppModel Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Package and application contexts and their properties
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "appcore.hpp"
#include <wchar.h>

/*
 * A package context is a node of a package graph, an application context a slot of the graph's
 * application list. Security and target platform contexts are the head node of the graph. All of
 * them live as long as the graph they came from, and their properties are read from the package
 * store when asked for.
 */
DECLARE_HANDLE(AC_PACKAGE_CONTEXT);
DECLARE_HANDLE(AC_APPLICATION_CONTEXT);
DECLARE_HANDLE(AC_RESOURCES_CONTEXT);
DECLARE_HANDLE(AC_GLOBALIZATION_CONTEXT);
DECLARE_HANDLE(AC_SECURITY_CONTEXT);
DECLARE_HANDLE(AC_TARGET_PLATFORM_CONTEXT);

/* GetPackageProperty ids */
#define AC_PACKAGE_NAME                     1
#define AC_PACKAGE_VERSION                  2
#define AC_PACKAGE_ARCHITECTURE             3
#define AC_PACKAGE_RESOURCE_ID              4
#define AC_PACKAGE_PUBLISHER                5
#define AC_PACKAGE_PUBLISHER_ID             6
#define AC_PACKAGE_FAMILY_NAME              7
#define AC_PACKAGE_FULL_NAME                8
#define AC_PACKAGE_FLAGS                    9
#define AC_PACKAGE_INSTALLED_LOCATION       10
#define AC_PACKAGE_DISPLAY_NAME             11
#define AC_PACKAGE_PUBLISHER_DISPLAY_NAME   12
#define AC_PACKAGE_DESCRIPTION              13
#define AC_PACKAGE_LOGO                     14
#define AC_PACKAGE_ORIGIN                   15

/* Package ids GetPackagePropertyString answers, one bit per id */
#define AC_PACKAGE_STRING_IDS               0x7DF2

/* GetPackageApplicationProperty ids */
#define AC_APP_USER_MODEL_ID                1
#define AC_APP_RELATIVE_ID                  2
#define AC_APP_DISPLAY_NAME                 3
#define AC_APP_DESCRIPTION                  4
#define AC_APP_LOGO                         5
#define AC_APP_SMALL_LOGO                   6
#define AC_APP_FOREGROUND_TEXT              7
#define AC_APP_FOREGROUND_TEXT_NAME         8
#define AC_APP_BACKGROUND_COLOR             9
#define AC_APP_START_PAGE                   10
#define AC_APP_CONTENT_URI_COUNT            11
#define AC_APP_CONTENT_URI_RULES            12
#define AC_APP_STATIC_URI_COUNT             13
#define AC_APP_STATIC_URI_RULES             14
#define AC_APP_DYNAMIC_URI_COUNT            15
#define AC_APP_DYNAMIC_URI_RULES            16

/* Application ids GetPackageApplicationPropertyString answers, one bit per id */
#define AC_APP_STRING_IDS                   0x1557E

/* Package\Data\<id>\Flags bit of a package whose MRT resources are redirected */
#define AC_FLAG_MRT_REDIRECTED              0x00000800

/* Where the AppModel runtime records its version */
#define AC_APPMODEL_KEY                     L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\AppModel"

extern "C"
LONG
WINAPI
PackageSidFromFamilyName(
    _In_ PCWSTR packageFamilyName,
    _Outptr_ PSID *packageSid);

extern "C"
HRESULT
WINAPI
AppXGetPackageCapabilities(
    _In_ PCWSTR packageFullName,
    _Out_ BOOL *fullTrust,
    _Outptr_result_buffer_maybenull_(*count) PSID_AND_ATTRIBUTES *capabilities,
    _Out_ DWORD *count);

extern "C"
VOID
WINAPI
AppXFreeMemory(
    _In_opt_ PVOID memory);

namespace
{
    /* What a resources context points to; nothing in the store produces one yet */
    typedef struct _RESOURCE_ENTRY
    {
        UINT32 Id;
        UINT32 Type;
        UINT32 Size;
        const BYTE *Data;
    } RESOURCE_ENTRY;

    typedef struct _RESOURCE_SET
    {
        ULONG Count;
        const RESOURCE_ENTRY *Entries;
    } RESOURCE_SET;

    /* What a globalization context points to; nothing in the store produces one yet */
    typedef struct _GLOBALIZATION_SET
    {
        ULONG Flags;
    } GLOBALIZATION_SET;

    /* Package store columns of a package past its identity */
    typedef struct _PACKAGE_RECORD
    {
        DWORD Flags;
        DWORD Origin;
        ULONG64 MaxVersionTested;
        ULONG64 MinVersion;
        DWORD Platform;
        PWSTR Strings[4];
    } PACKAGE_RECORD;

    const PCWSTR PackageStringColumns[] =
    {
        L"DisplayName",
        L"PublisherDisplayName",
        L"Description",
        L"Logo"
    };

    /* Package store columns of an application */
    typedef struct _APPLICATION_RECORD
    {
        DWORD ForegroundText;
        DWORD BackgroundColor;
        PWSTR Strings[5];
    } APPLICATION_RECORD;

    /* In the order of the string ids 3 to 6, then id 10 */
    const PCWSTR ApplicationStringColumns[] =
    {
        L"DisplayName",
        L"Description",
        L"Square150x150Logo",
        L"Square44x44Logo",
        L"StartPage"
    };

    volatile LONG64 CachedAppModelVersion;

    /* Copies Size bytes out the way every property call does */
    LONG
    CopyOut(
        _In_reads_bytes_opt_(Needed) const VOID *Data,
        _In_ UINT32 Needed,
        _Inout_ UINT32 *Size,
        _Out_writes_bytes_opt_(*Size) PVOID Buffer)
    {
        if (*Size < Needed)
        {
            *Size = Needed;
            return ERROR_INSUFFICIENT_BUFFER;
        }
        if (Needed)
            RtlCopyMemory(Buffer, Data, Needed);
        *Size = Needed;
        return ERROR_SUCCESS;
    }

    /* Copies a string and its terminator; a missing string has size zero */
    LONG
    CopyText(
        _In_reads_opt_(Length) PCWCH Text,
        _In_ SIZE_T Length,
        _Inout_ UINT32 *Size,
        _Out_writes_bytes_opt_(*Size) PVOID Buffer)
    {
        UINT32 Needed = Text ? (UINT32)((Length + 1) * sizeof(WCHAR)) : 0;

        if (*Size < Needed)
        {
            *Size = Needed;
            return ERROR_INSUFFICIENT_BUFFER;
        }
        if (Needed)
        {
            RtlCopyMemory(Buffer, Text, Length * sizeof(WCHAR));
            ((PWCHAR)Buffer)[Length] = UNICODE_NULL;
        }
        *Size = Needed;
        return ERROR_SUCCESS;
    }

    LONG
    CopyString(
        _In_opt_ PCWSTR Text,
        _Inout_ UINT32 *Size,
        _Out_writes_bytes_opt_(*Size) PVOID Buffer)
    {
        return CopyText(Text, Text ? wcslen(Text) : 0, Size, Buffer);
    }

    LONG
    CopyDword(
        _In_ DWORD Value,
        _Inout_ UINT32 *Size,
        _Out_writes_bytes_opt_(*Size) PVOID Buffer)
    {
        return CopyOut(&Value, sizeof(Value), Size, Buffer);
    }

    /* The node security and target platform contexts stand for */
    const AC_GRAPH_NODE *
    HeadNode(
        _In_ const AC_PACKAGE_GRAPH *Graph)
    {
        for (ULONG Index = 0; Index < Graph->NodeCount; Index++)
        {
            if (Graph->Nodes[Index].Flags & AC_NODE_HEAD)
                return &Graph->Nodes[Index];
        }
        return Graph->NodeCount ? &Graph->Nodes[0] : nullptr;
    }

    VOID
    FreePackageRecord(
        _Inout_ PACKAGE_RECORD *Record)
    {
        for (ULONG Index = 0; Index < RTL_NUMBER_OF(Record->Strings); Index++)
            AcFree(Record->Strings[Index]);
        RtlZeroMemory(Record, sizeof(*Record));
    }

    /* Reads the store row of a node; ERROR_NOT_FOUND when the store does not know the package */
    LONG
    ReadPackageRecord(
        _In_ const AC_GRAPH_NODE *Node,
        _In_ BOOLEAN WithStrings,
        _Out_ PACKAGE_RECORD *Record)
    {
        HKEY Store;
        HKEY Row;
        LONG Status;

        RtlZeroMemory(Record, sizeof(*Record));
        if (!Node->StoreId)
            return ERROR_NOT_FOUND;

        Status = AcStoreOpen(&Store);
        if (Status != ERROR_SUCCESS)
            return Status;
        Status = AcStoreOpenRow(Store, L"Package", Node->StoreId, &Row);
        if (Store)
            RegCloseKey(Store);
        if (Status == ERROR_FILE_NOT_FOUND)
            return ERROR_NOT_FOUND;
        if (Status != ERROR_SUCCESS)
            return Status;

        /* Columns the deployment did not write read as zero */
        if (AcStoreReadDword(Row, L"Flags", &Record->Flags) != ERROR_SUCCESS)
            Record->Flags = 0;
        if (AcStoreReadDword(Row, L"PackageOrigin", &Record->Origin) != ERROR_SUCCESS)
            Record->Origin = 0;
        if (AcStoreReadQword(Row, L"OSMaxVersionTested", &Record->MaxVersionTested) != ERROR_SUCCESS)
            Record->MaxVersionTested = 0;
        if (AcStoreReadQword(Row, L"OSMinVersion", &Record->MinVersion) != ERROR_SUCCESS)
            Record->MinVersion = 0;
        if (AcStoreReadDword(Row, L"TargetDeviceFamilyName", &Record->Platform) != ERROR_SUCCESS)
            Record->Platform = 0;

        Status = ERROR_SUCCESS;
        for (ULONG Index = 0; WithStrings && Index < RTL_NUMBER_OF(PackageStringColumns); Index++)
        {
            Status = AcStoreReadString(Row, PackageStringColumns[Index], &Record->Strings[Index]);
            if (Status != ERROR_SUCCESS)
                break;
        }
        RegCloseKey(Row);

        if (Status != ERROR_SUCCESS)
            FreePackageRecord(Record);
        return Status;
    }

    /* The package origin as a flag bit, the way the package graph keeps it */
    DWORD
    OriginFlag(
        _In_ DWORD Origin)
    {
        return (Origin >= 1 && Origin <= 7) ? (0x40UL << Origin) : 0;
    }

    VOID
    FreeApplicationRecord(
        _Inout_ APPLICATION_RECORD *Record)
    {
        for (ULONG Index = 0; Index < RTL_NUMBER_OF(Record->Strings); Index++)
            AcFree(Record->Strings[Index]);
        RtlZeroMemory(Record, sizeof(*Record));
    }

    BOOLEAN
    RowHasAumid(
        _In_ HKEY Store,
        _In_ ULONG64 Id,
        _In_ PCWSTR Aumid,
        _Out_ PHKEY Row)
    {
        PWSTR Value = nullptr;
        BOOLEAN Match;

        *Row = nullptr;
        if (AcStoreOpenRow(Store, L"Application", Id, Row) != ERROR_SUCCESS)
            return FALSE;
        Match = (AcStoreReadString(*Row, L"ApplicationUserModelId", &Value) == ERROR_SUCCESS &&
                 Value && !_wcsicmp(Value, Aumid));
        AcFree(Value);
        if (!Match)
        {
            RegCloseKey(*Row);
            *Row = nullptr;
        }
        return Match;
    }

    /* Finds the Application row of an AUMID through the packages of its family */
    LONG
    FindApplicationRow(
        _In_ HKEY Store,
        _In_ PCWSTR Aumid,
        _Out_ PHKEY Row)
    {
        WCHAR Family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1];
        WCHAR Key[24];
        PCWSTR Bang = wcschr(Aumid, L'!');
        ULONG64 FamilyId;
        SIZE_T Length;
        LONG Status;

        *Row = nullptr;
        Length = Bang ? (SIZE_T)(Bang - Aumid) : wcslen(Aumid);
        if (!Length || Length >= RTL_NUMBER_OF(Family))
            return ERROR_NOT_FOUND;
        RtlCopyMemory(Family, Aumid, Length * sizeof(WCHAR));
        Family[Length] = UNICODE_NULL;

        Status = AcStoreFind(Store, L"PackageFamily", L"PackageFamilyName", Family, &FamilyId);
        if (Status != ERROR_SUCCESS)
            return Status;
        if (!FamilyId)
            return ERROR_NOT_FOUND;

        AcStoreFormatId(FamilyId, Key);
        for (DWORD Position = 0;; Position++)
        {
            WCHAR PackageKey[24];
            ULONG64 Package;

            Status = AcStoreEnum(Store, L"Package", L"PackageFamily", Key, Position, &Package);
            if (Status == ERROR_NO_MORE_ITEMS)
                return ERROR_NOT_FOUND;
            if (Status != ERROR_SUCCESS)
                return Status;

            AcStoreFormatId(Package, PackageKey);
            for (DWORD Slot = 0;; Slot++)
            {
                ULONG64 Application;

                Status = AcStoreEnum(Store, L"Application", L"Package", PackageKey, Slot, &Application);
                if (Status == ERROR_NO_MORE_ITEMS)
                    break;
                if (Status != ERROR_SUCCESS)
                    return Status;
                if (RowHasAumid(Store, Application, Aumid, Row))
                    return ERROR_SUCCESS;
            }
        }
    }

    /* Reads the store row of an application; one the store does not know reads as empty */
    LONG
    ReadApplicationRecord(
        _In_ PCWSTR Aumid,
        _Out_ APPLICATION_RECORD *Record)
    {
        HKEY Store;
        HKEY Row;
        LONG Status;

        RtlZeroMemory(Record, sizeof(*Record));
        Status = AcStoreOpen(&Store);
        if (Status != ERROR_SUCCESS)
            return Status;
        if (!Store)
            return ERROR_SUCCESS;
        Status = FindApplicationRow(Store, Aumid, &Row);
        RegCloseKey(Store);
        if (Status == ERROR_NOT_FOUND)
            return ERROR_SUCCESS;
        if (Status != ERROR_SUCCESS)
            return Status;

        if (AcStoreReadDword(Row, L"ForegroundText", &Record->ForegroundText) != ERROR_SUCCESS)
            Record->ForegroundText = 0;
        if (AcStoreReadDword(Row, L"BackgroundColor", &Record->BackgroundColor) != ERROR_SUCCESS)
            Record->BackgroundColor = 0;
        for (ULONG Index = 0; Index < RTL_NUMBER_OF(ApplicationStringColumns); Index++)
        {
            Status = AcStoreReadString(Row, ApplicationStringColumns[Index], &Record->Strings[Index]);
            if (Status != ERROR_SUCCESS)
                break;
        }
        RegCloseKey(Row);

        if (Status != ERROR_SUCCESS)
            FreeApplicationRecord(Record);
        return Status;
    }

    /* The slot of the calling process's application in its graph, or -1 */
    ULONG
    CurrentApplicationIndex(
        _In_ const AC_PACKAGE_GRAPH *Graph)
    {
        WCHAR Aumid[APPLICATION_USER_MODEL_ID_MAX_LENGTH + 1];
        UINT32 Length = RTL_NUMBER_OF(Aumid);

        if (GetCurrentApplicationUserModelId(&Length, Aumid) != ERROR_SUCCESS)
            return (ULONG)-1;
        for (ULONG Index = 0; Index < Graph->ApplicationCount; Index++)
        {
            if (Graph->Applications[Index] && !_wcsicmp(Graph->Applications[Index], Aumid))
                return Index;
        }
        return (ULONG)-1;
    }

    LONG
    ApplicationContextOf(
        _In_ const AC_PACKAGE_GRAPH *Graph,
        _In_ ULONG Index,
        _Out_ AC_APPLICATION_CONTEXT *Context)
    {
        if (!Graph->ApplicationCount || !Graph->Applications)
            return ERROR_NOT_FOUND;
        if (Index >= Graph->ApplicationCount)
            return ERROR_INVALID_INDEX;
        *Context = (AC_APPLICATION_CONTEXT)&Graph->Applications[Index];
        return ERROR_SUCCESS;
    }

    /* The content URI rules a package declares; the store keeps none yet */
    VOID
    StaticContentUriRules(
        _In_ const AC_APPLICATION_CONTEXT Context,
        _Out_ PUINT32 Count,
        _Out_ PCWSTR *Rules,
        _Out_ PUINT32 RulesSize)
    {
        UNREFERENCED_PARAMETER(Context);
        *Count = 0;
        *Rules = nullptr;
        *RulesSize = 0;
    }

    /* Rules added at run time; none can be added yet, which reads as an empty list */
    LONG
    DynamicContentUriRules(
        _In_ const AC_APPLICATION_CONTEXT Context,
        _Inout_ UINT32 *Size,
        _Out_opt_ UINT32 *Count,
        _Out_writes_bytes_opt_(*Size) PVOID Buffer)
    {
        UNREFERENCED_PARAMETER(Context);
        UNREFERENCED_PARAMETER(Buffer);
        *Size = 0;
        if (Count)
            *Count = 0;
        return ERROR_SUCCESS;
    }

    /* The security blob of a package: its capability SIDs one after another */
    LONG
    CapabilityBlob(
        _In_ const AC_GRAPH_NODE *Node,
        _Out_ PUINT32 Count,
        _Outptr_result_maybenull_ PBYTE *Blob,
        _Out_ PUINT32 BlobSize)
    {
        PSID_AND_ATTRIBUTES Capabilities = nullptr;
        BOOL FullTrust;
        DWORD Found = 0;
        UINT32 Size = 0;
        PBYTE Out;

        *Count = 0;
        *Blob = nullptr;
        *BlobSize = 0;
        if (!Node->FullName || FAILED(AppXGetPackageCapabilities(Node->FullName, &FullTrust, &Capabilities, &Found)))
            return ERROR_SUCCESS;

        for (DWORD Index = 0; Index < Found; Index++)
            Size += RtlLengthSid(Capabilities[Index].Sid);
        if (Size)
        {
            *Blob = (PBYTE)AcAlloc(Size);
            if (!*Blob)
            {
                AppXFreeMemory(Capabilities);
                return ERROR_OUTOFMEMORY;
            }
        }

        Out = *Blob;
        for (DWORD Index = 0; Index < Found; Index++)
        {
            ULONG Length = RtlLengthSid(Capabilities[Index].Sid);

            RtlCopyMemory(Out, Capabilities[Index].Sid, Length);
            Out += Length;
        }
        AppXFreeMemory(Capabilities);
        *Count = Found;
        *BlobSize = Size;
        return ERROR_SUCCESS;
    }

    /* Builds the family name of a node: its name, '_' and its publisher id */
    BOOLEAN
    NodeFamilyName(
        _In_ const AC_GRAPH_NODE *Node,
        _Out_writes_(PACKAGE_FAMILY_NAME_MAX_LENGTH + 1) PWSTR Family)
    {
        ULONG Length = Node->Parts.NameLength;

        if (!Node->Parts.Name || !Node->Parts.PublisherId || Length > PACKAGE_NAME_MAX_LENGTH)
            return FALSE;
        RtlCopyMemory(Family, Node->Parts.Name, Length * sizeof(WCHAR));
        Family[Length] = L'_';
        RtlCopyMemory(Family + Length + 1, Node->Parts.PublisherId, PACKAGE_PUBLISHERID_MAX_LENGTH * sizeof(WCHAR));
        Family[Length + 1 + PACKAGE_PUBLISHERID_MAX_LENGTH] = UNICODE_NULL;
        return TRUE;
    }

    /* Replaces the cached AppModel version, which only ever goes from zero to a value and back */
    VOID
    StoreAppModelVersion(
        _In_ LONG64 Value)
    {
        LONG64 Old;

        do
        {
            Old = CachedAppModelVersion;
        } while (InterlockedCompareExchange64(&CachedAppModelVersion, Value, Old) != Old);
    }
}

extern "C"
LONG
WINAPI
GetAppModelVersion(
    _Out_ UINT64 *version)
{
    WCHAR Text[64];
    DWORD Size = sizeof(Text);
    UINT64 Number = 0;
    LONG64 Cached;
    LONG Error;

    if (!version)
        return ERROR_INVALID_PARAMETER;

    Cached = InterlockedCompareExchange64(&CachedAppModelVersion, 0, 0);
    if (Cached)
    {
        *version = (UINT64)Cached;
        return ERROR_SUCCESS;
    }

    Error = RegGetValueW(HKEY_LOCAL_MACHINE, AC_APPMODEL_KEY, L"Version", RRF_RT_REG_SZ, nullptr, Text, &Size);
    if (Error != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Error);

    /* A plain decimal revision of at most 16 bits */
    for (PCWSTR Digit = Text; *Digit; Digit++)
    {
        if (*Digit < L'0' || *Digit > L'9')
            return ERROR_INTERNAL_DB_CORRUPTION;
        Number = Number * 10 + (*Digit - L'0');
        if (Number > 0xFFFF)
            return ERROR_INTERNAL_DB_CORRUPTION;
    }

    /* Major 6, minor 3, the registry revision as the build, revision 0 */
    *version = (6ULL << 48) | (3ULL << 32) | (Number << 16);
    StoreAppModelVersion((LONG64)*version);
    return ERROR_SUCCESS;
}

extern "C"
LONG
WINAPI
InvalidateAppModelVersionCache(VOID)
{
    StoreAppModelVersion(0);
    return ERROR_SUCCESS;
}

extern "C"
LONG
WINAPI
GetCurrentPackageContext(
    _In_ UINT32 index,
    _In_ UINT32 reserved,
    _Out_ AC_PACKAGE_CONTEXT *context)
{
    const AC_PACKAGE_GRAPH *Graph;

    UNREFERENCED_PARAMETER(reserved);
    if (!context)
        return ERROR_INVALID_PARAMETER;
    Graph = AcCurrentPackageGraph();
    if (!Graph)
        return APPMODEL_ERROR_NO_PACKAGE;
    if (index >= Graph->NodeCount)
        return ERROR_INVALID_INDEX;
    *context = (AC_PACKAGE_CONTEXT)&Graph->Nodes[index];
    return ERROR_SUCCESS;
}

extern "C"
LONG
WINAPI
GetPackageContext(
    _In_ PACKAGE_INFO_REFERENCE packageInfoReference,
    _In_ UINT32 index,
    _In_ UINT32 reserved,
    _Out_ AC_PACKAGE_CONTEXT *context)
{
    const AC_PACKAGE_GRAPH *Graph = (const AC_PACKAGE_GRAPH *)packageInfoReference;

    UNREFERENCED_PARAMETER(reserved);
    if (!Graph || !context)
        return ERROR_INVALID_PARAMETER;
    if (index >= Graph->NodeCount)
        return ERROR_INVALID_INDEX;
    *context = (AC_PACKAGE_CONTEXT)&Graph->Nodes[index];
    return ERROR_SUCCESS;
}

extern "C"
LONG
WINAPI
GetCurrentPackageApplicationContext(
    _In_ UINT32 index,
    _In_ UINT32 reserved,
    _Out_ AC_APPLICATION_CONTEXT *context)
{
    const AC_PACKAGE_GRAPH *Graph;

    UNREFERENCED_PARAMETER(reserved);
    if (!context)
        return ERROR_INVALID_PARAMETER;
    Graph = AcCurrentPackageGraph();
    if (!Graph)
        return APPMODEL_ERROR_NO_PACKAGE;

    /* Index 0 names the application the process runs as */
    if (!index)
        index = CurrentApplicationIndex(Graph);
    return ApplicationContextOf(Graph, index, context);
}

extern "C"
LONG
WINAPI
GetPackageApplicationContext(
    _In_ PACKAGE_INFO_REFERENCE packageInfoReference,
    _In_ UINT32 index,
    _In_ UINT32 reserved,
    _Out_ AC_APPLICATION_CONTEXT *context)
{
    const AC_PACKAGE_GRAPH *Graph = (const AC_PACKAGE_GRAPH *)packageInfoReference;

    UNREFERENCED_PARAMETER(reserved);
    if (!Graph || !context)
        return ERROR_INVALID_PARAMETER;
    return ApplicationContextOf(Graph, index, context);
}

extern "C"
LONG
WINAPI
GetCurrentPackageResourcesContext(
    _In_ UINT32 index,
    _In_ UINT32 reserved,
    _Out_ AC_RESOURCES_CONTEXT *context)
{
    UNREFERENCED_PARAMETER(index);
    UNREFERENCED_PARAMETER(reserved);
    if (!context)
        return ERROR_INVALID_PARAMETER;
    if (!AcCurrentPackageGraph())
        return APPMODEL_ERROR_NO_PACKAGE;

    /* The package graph carries no resource sets */
    return ERROR_NOT_FOUND;
}

extern "C"
LONG
WINAPI
GetCurrentPackageApplicationResourcesContext(
    _In_ UINT32 index,
    _In_ UINT32 reserved,
    _Out_ AC_RESOURCES_CONTEXT *context)
{
    UNREFERENCED_PARAMETER(index);
    UNREFERENCED_PARAMETER(reserved);
    if (!context)
        return ERROR_INVALID_PARAMETER;
    if (!AcCurrentPackageGraph())
        return APPMODEL_ERROR_NO_PACKAGE;
    return ERROR_NOT_FOUND;
}

extern "C"
LONG
WINAPI
GetPackageResourcesContext(
    _In_ PACKAGE_INFO_REFERENCE packageInfoReference,
    _In_ UINT32 index,
    _In_ UINT32 reserved,
    _Out_ AC_RESOURCES_CONTEXT *context)
{
    UNREFERENCED_PARAMETER(index);
    UNREFERENCED_PARAMETER(reserved);
    if (!packageInfoReference || !context)
        return ERROR_INVALID_PARAMETER;
    return ERROR_NOT_FOUND;
}

extern "C"
LONG
WINAPI
GetPackageApplicationResourcesContext(
    _In_ PACKAGE_INFO_REFERENCE packageInfoReference,
    _In_ UINT32 index,
    _In_ UINT32 reserved,
    _Out_ AC_RESOURCES_CONTEXT *context)
{
    UNREFERENCED_PARAMETER(index);
    UNREFERENCED_PARAMETER(reserved);
    if (!packageInfoReference || !context)
        return ERROR_INVALID_PARAMETER;
    return ERROR_NOT_FOUND;
}

extern "C"
LONG
WINAPI
GetPackageResourcesProperty(
    _In_ AC_RESOURCES_CONTEXT context,
    _In_ UINT32 id,
    _Inout_ UINT32 *bufferSize,
    _Out_writes_bytes_opt_(*bufferSize) PVOID buffer,
    _Out_opt_ UINT32 *type)
{
    const RESOURCE_SET *Set = (const RESOURCE_SET *)context;

    if (!Set || !bufferSize || (*bufferSize && !buffer))
        return ERROR_INVALID_PARAMETER;

    for (ULONG Index = 0; Index < Set->Count; Index++)
    {
        const RESOURCE_ENTRY *Entry = &Set->Entries[Index];

        if (Entry->Id != id)
            continue;
        if (type)
            *type = Entry->Type;
        return CopyOut(Entry->Data, Entry->Size, bufferSize, buffer);
    }

    /* Ids 1 to 6 are known resource kinds the set does not have */
    return (id >= 1 && id <= 6) ? ERROR_NOT_FOUND : ERROR_INVALID_PARAMETER;
}

extern "C"
LONG
WINAPI
GetCurrentPackageGlobalizationContext(
    _In_ UINT32 index,
    _In_ UINT32 reserved,
    _Out_ AC_GLOBALIZATION_CONTEXT *context)
{
    UNREFERENCED_PARAMETER(index);
    UNREFERENCED_PARAMETER(reserved);
    if (!context)
        return ERROR_INVALID_PARAMETER;
    if (!AcCurrentPackageGraph())
        return APPMODEL_ERROR_NO_PACKAGE;

    /* The package graph carries no globalization sets */
    return ERROR_NOT_FOUND;
}

extern "C"
LONG
WINAPI
GetPackageGlobalizationContext(
    _In_ PACKAGE_INFO_REFERENCE packageInfoReference,
    _In_ UINT32 index,
    _In_ UINT32 reserved,
    _Out_ AC_GLOBALIZATION_CONTEXT *context)
{
    UNREFERENCED_PARAMETER(index);
    UNREFERENCED_PARAMETER(reserved);
    if (!packageInfoReference || !context)
        return ERROR_INVALID_PARAMETER;
    return ERROR_NOT_FOUND;
}

extern "C"
LONG
WINAPI
GetPackageGlobalizationProperty(
    _In_ AC_GLOBALIZATION_CONTEXT context,
    _In_ UINT32 id,
    _Inout_ UINT32 *bufferSize,
    _Out_writes_bytes_opt_(*bufferSize) PVOID buffer)
{
    const GLOBALIZATION_SET *Set = (const GLOBALIZATION_SET *)context;
    DWORD Value;

    if (!Set || !bufferSize || (*bufferSize && !buffer))
        return ERROR_INVALID_PARAMETER;
    if (id == 1)
        Value = Set->Flags & 1;
    else if (id == 2)
        Value = (Set->Flags >> 1) & 1;
    else
        return ERROR_INVALID_PARAMETER;

    if (*bufferSize < sizeof(Value))
    {
        *bufferSize = sizeof(Value);
        return ERROR_INSUFFICIENT_BUFFER;
    }

    /* The whole buffer is cleared before the flag goes in */
    RtlZeroMemory(buffer, *bufferSize);
    *(UNALIGNED DWORD *)buffer = Value;
    *bufferSize = sizeof(Value);
    return ERROR_SUCCESS;
}

extern "C"
LONG
WINAPI
GetCurrentPackageSecurityContext(
    _In_ UINT32 reserved,
    _Out_ AC_SECURITY_CONTEXT *context)
{
    const AC_PACKAGE_GRAPH *Graph;
    const AC_GRAPH_NODE *Head;

    UNREFERENCED_PARAMETER(reserved);
    if (!context)
        return ERROR_INVALID_PARAMETER;
    Graph = AcCurrentPackageGraph();
    if (!Graph)
        return APPMODEL_ERROR_NO_PACKAGE;
    Head = HeadNode(Graph);
    if (!Head)
        return ERROR_NOT_FOUND;
    *context = (AC_SECURITY_CONTEXT)Head;
    return ERROR_SUCCESS;
}

extern "C"
LONG
WINAPI
GetPackageSecurityContext(
    _In_ PACKAGE_INFO_REFERENCE packageInfoReference,
    _In_ UINT32 reserved,
    _Out_ AC_SECURITY_CONTEXT *context)
{
    const AC_PACKAGE_GRAPH *Graph = (const AC_PACKAGE_GRAPH *)packageInfoReference;
    const AC_GRAPH_NODE *Head;

    UNREFERENCED_PARAMETER(reserved);
    if (!Graph || !context)
        return ERROR_INVALID_PARAMETER;
    Head = HeadNode(Graph);
    if (!Head)
        return ERROR_NOT_FOUND;
    *context = (AC_SECURITY_CONTEXT)Head;
    return ERROR_SUCCESS;
}

extern "C"
LONG
WINAPI
GetPackageSecurityProperty(
    _In_ AC_SECURITY_CONTEXT context,
    _In_ UINT32 id,
    _Inout_ UINT32 *bufferSize,
    _Out_writes_bytes_opt_(*bufferSize) PVOID buffer)
{
    const AC_GRAPH_NODE *Node = (const AC_GRAPH_NODE *)context;
    WCHAR Family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1];
    PBYTE Blob;
    UINT32 BlobSize;
    UINT32 Count;
    PSID Sid = nullptr;
    LONG Status;

    if (!Node || !bufferSize || (*bufferSize && !buffer))
        return ERROR_INVALID_PARAMETER;

    switch (id)
    {
        case 1:
            /* Security flags the package graph keeps; none are set */
            return CopyDword(0, bufferSize, buffer);

        case 2:
            if (!NodeFamilyName(Node, Family))
                return CopyOut(nullptr, 0, bufferSize, buffer);
            Status = PackageSidFromFamilyName(Family, &Sid);
            if (Status != ERROR_SUCCESS)
                return Status;
            Status = CopyOut(Sid, RtlLengthSid(Sid), bufferSize, buffer);
            RtlFreeSid(Sid);
            return Status;

        case 3:
        case 4:
            Status = CapabilityBlob(Node, &Count, &Blob, &BlobSize);
            if (Status != ERROR_SUCCESS)
                return Status;
            if (id == 3)
                Status = CopyDword(Count, bufferSize, buffer);
            else
                Status = CopyOut(Blob, BlobSize, bufferSize, buffer);
            AcFree(Blob);
            return Status;

        default:
            return ERROR_INVALID_PARAMETER;
    }
}

extern "C"
LONG
WINAPI
GetCurrentTargetPlatformContext(
    _In_ UINT32 reserved,
    _Out_ AC_TARGET_PLATFORM_CONTEXT *context)
{
    const AC_PACKAGE_GRAPH *Graph;
    const AC_GRAPH_NODE *Head;
    PACKAGE_RECORD Record;

    UNREFERENCED_PARAMETER(reserved);
    if (!context)
        return ERROR_INVALID_PARAMETER;
    Graph = AcCurrentPackageGraph();
    if (!Graph)
        return APPMODEL_ERROR_NO_PACKAGE;

    /* The target platform comes from the store row of the head package */
    Head = HeadNode(Graph);
    if (!Head || ReadPackageRecord(Head, FALSE, &Record) != ERROR_SUCCESS)
        return ERROR_NOT_FOUND;
    *context = (AC_TARGET_PLATFORM_CONTEXT)Head;
    return ERROR_SUCCESS;
}

extern "C"
LONG
WINAPI
GetTargetPlatformContext(
    _In_ PACKAGE_INFO_REFERENCE packageInfoReference,
    _In_ UINT32 reserved,
    _Out_ AC_TARGET_PLATFORM_CONTEXT *context)
{
    const AC_PACKAGE_GRAPH *Graph = (const AC_PACKAGE_GRAPH *)packageInfoReference;
    const AC_GRAPH_NODE *Head;
    PACKAGE_RECORD Record;

    UNREFERENCED_PARAMETER(reserved);
    if (!Graph || !context)
        return ERROR_INVALID_PARAMETER;
    Head = HeadNode(Graph);
    if (!Head || ReadPackageRecord(Head, FALSE, &Record) != ERROR_SUCCESS)
        return ERROR_NOT_FOUND;
    *context = (AC_TARGET_PLATFORM_CONTEXT)Head;
    return ERROR_SUCCESS;
}

extern "C"
LONG
WINAPI
GetPackageTargetPlatformProperty(
    _In_ AC_TARGET_PLATFORM_CONTEXT context,
    _In_ UINT32 id,
    _Inout_ UINT32 *bufferSize,
    _Out_writes_bytes_opt_(*bufferSize) PVOID buffer)
{
    const AC_GRAPH_NODE *Node = (const AC_GRAPH_NODE *)context;
    PACKAGE_RECORD Record;
    LONG Status;

    if (!Node || !bufferSize || (*bufferSize && !buffer))
        return ERROR_INVALID_PARAMETER;
    if (id < 1 || id > 3)
        return ERROR_INVALID_PARAMETER;

    Status = ReadPackageRecord(Node, FALSE, &Record);
    if (Status != ERROR_SUCCESS)
        return Status;

    if (id == 1)
        return CopyDword(Record.Platform, bufferSize, buffer);
    if (id == 2)
        return CopyOut(&Record.MinVersion, sizeof(Record.MinVersion), bufferSize, buffer);
    return CopyOut(&Record.MaxVersionTested, sizeof(Record.MaxVersionTested), bufferSize, buffer);
}

extern "C"
LONG
WINAPI
GetPackageOSMaxVersionTested(
    _In_ AC_PACKAGE_CONTEXT packageContext,
    _Out_ UINT64 *osMaxVersionTested)
{
    PACKAGE_RECORD Record;
    LONG Status;

    if (!packageContext || !osMaxVersionTested)
        return ERROR_INVALID_PARAMETER;
    Status = ReadPackageRecord((const AC_GRAPH_NODE *)packageContext, FALSE, &Record);
    if (Status != ERROR_SUCCESS)
        return ERROR_NOT_FOUND;
    *osMaxVersionTested = Record.MaxVersionTested;
    return ERROR_SUCCESS;
}

extern "C"
LONG
WINAPI
GetPackageProperty(
    _In_ AC_PACKAGE_CONTEXT packageContext,
    _In_ UINT32 id,
    _Inout_ UINT32 *bufferSize,
    _Out_writes_bytes_opt_(*bufferSize) PVOID buffer)
{
    const AC_GRAPH_NODE *Node = (const AC_GRAPH_NODE *)packageContext;
    PACKAGE_RECORD Record;
    UINT32 Needed;
    LONG Status;

    if (!Node || !bufferSize || (*bufferSize && !buffer))
        return ERROR_INVALID_PARAMETER;

    switch (id)
    {
        case AC_PACKAGE_NAME:
            return CopyText(Node->Parts.Name, Node->Parts.NameLength, bufferSize, buffer);

        case AC_PACKAGE_VERSION:
            return CopyOut(&Node->Version, sizeof(Node->Version), bufferSize, buffer);

        case AC_PACKAGE_ARCHITECTURE:
            return CopyDword(Node->Architecture, bufferSize, buffer);

        case AC_PACKAGE_RESOURCE_ID:
            if (!Node->Parts.ResourceIdLength)
                return CopyOut(nullptr, 0, bufferSize, buffer);
            return CopyText(Node->Parts.ResourceId, Node->Parts.ResourceIdLength, bufferSize, buffer);

        case AC_PACKAGE_PUBLISHER:
            return CopyString(Node->Publisher, bufferSize, buffer);

        case AC_PACKAGE_PUBLISHER_ID:
            return CopyText(Node->Parts.PublisherId, PACKAGE_PUBLISHERID_MAX_LENGTH, bufferSize, buffer);

        case AC_PACKAGE_FAMILY_NAME:
            /* Name, '_' and the publisher id with one terminator */
            Needed = (Node->Parts.NameLength + 1 + PACKAGE_PUBLISHERID_MAX_LENGTH + 1) * sizeof(WCHAR);
            if (*bufferSize < Needed)
            {
                *bufferSize = Needed;
                return ERROR_INSUFFICIENT_BUFFER;
            }
            if (!NodeFamilyName(Node, (PWSTR)buffer))
                return ERROR_INVALID_PARAMETER;
            *bufferSize = Needed;
            return ERROR_SUCCESS;

        case AC_PACKAGE_FULL_NAME:
            return CopyString(Node->FullName, bufferSize, buffer);

        case AC_PACKAGE_FLAGS:
            if (ReadPackageRecord(Node, FALSE, &Record) != ERROR_SUCCESS)
                Record.Origin = 0;
            return CopyDword(Node->Flags | OriginFlag(Record.Origin), bufferSize, buffer);

        case AC_PACKAGE_INSTALLED_LOCATION:
            return CopyString(Node->InstalledLocation, bufferSize, buffer);

        case AC_PACKAGE_DISPLAY_NAME:
        case AC_PACKAGE_PUBLISHER_DISPLAY_NAME:
        case AC_PACKAGE_DESCRIPTION:
        case AC_PACKAGE_LOGO:
            Status = ReadPackageRecord(Node, TRUE, &Record);
            if (Status != ERROR_SUCCESS)
                return ERROR_NOT_FOUND;
            Status = CopyString(Record.Strings[id - AC_PACKAGE_DISPLAY_NAME], bufferSize, buffer);
            FreePackageRecord(&Record);
            return Status;

        case AC_PACKAGE_ORIGIN:
            if (ReadPackageRecord(Node, FALSE, &Record) != ERROR_SUCCESS || Record.Origin > 7)
                Record.Origin = 0;
            return CopyDword(Record.Origin, bufferSize, buffer);

        default:
            return ERROR_INVALID_PARAMETER;
    }
}

extern "C"
LONG
WINAPI
GetPackagePropertyString(
    _In_ AC_PACKAGE_CONTEXT packageContext,
    _In_ UINT32 id,
    _Inout_ UINT32 *bufferLength,
    _Out_writes_opt_(*bufferLength) PWSTR buffer)
{
    UINT32 Size;
    LONG Status;

    if (!packageContext || !bufferLength || (*bufferLength && !buffer))
        return ERROR_INVALID_PARAMETER;
    if (*bufferLength > 0x7FFFFFFF || id > 14 || !((AC_PACKAGE_STRING_IDS >> id) & 1))
        return ERROR_INVALID_PARAMETER;

    Size = *bufferLength * sizeof(WCHAR);
    Status = GetPackageProperty(packageContext, id, &Size, buffer);
    *bufferLength = Size / sizeof(WCHAR);
    return Status;
}

extern "C"
LONG
WINAPI
GetPackageApplicationProperty(
    _In_ AC_APPLICATION_CONTEXT applicationContext,
    _In_ UINT32 id,
    _Inout_ UINT32 *bufferSize,
    _Out_writes_bytes_opt_(*bufferSize) PVOID buffer)
{
    const PCWSTR *Slot = (const PCWSTR *)applicationContext;
    APPLICATION_RECORD Record;
    PCWSTR Aumid;
    PCWSTR Bang;
    PCWSTR Rules;
    UINT32 StaticCount;
    UINT32 StaticSize;
    UINT32 DynamicCount;
    UINT32 DynamicSize;
    UINT32 Needed;
    LONG Status;

    if (!Slot || !bufferSize || (*bufferSize && !buffer))
        return ERROR_INVALID_PARAMETER;
    Aumid = *Slot;

    switch (id)
    {
        case AC_APP_USER_MODEL_ID:
            return CopyString(Aumid, bufferSize, buffer);

        case AC_APP_RELATIVE_ID:
            Bang = Aumid ? wcschr(Aumid, L'!') : nullptr;
            return CopyString(Bang ? Bang + 1 : L"", bufferSize, buffer);

        case AC_APP_DISPLAY_NAME:
        case AC_APP_DESCRIPTION:
        case AC_APP_LOGO:
        case AC_APP_SMALL_LOGO:
        case AC_APP_START_PAGE:
        case AC_APP_FOREGROUND_TEXT:
        case AC_APP_FOREGROUND_TEXT_NAME:
        case AC_APP_BACKGROUND_COLOR:
            break;

        case AC_APP_CONTENT_URI_COUNT:
            if (*bufferSize < sizeof(DWORD))
            {
                *bufferSize = sizeof(DWORD);
                return ERROR_INSUFFICIENT_BUFFER;
            }
            StaticContentUriRules(applicationContext, &StaticCount, &Rules, &StaticSize);
            DynamicSize = 0;
            Status = DynamicContentUriRules(applicationContext, &DynamicSize, &DynamicCount, nullptr);
            if (Status != ERROR_SUCCESS && Status != ERROR_INSUFFICIENT_BUFFER)
                return Status;
            *(UNALIGNED DWORD *)buffer = StaticCount + DynamicCount;
            *bufferSize = sizeof(DWORD);
            return ERROR_SUCCESS;

        case AC_APP_CONTENT_URI_RULES:
            /* The static and dynamic lists joined into one multi string */
            StaticContentUriRules(applicationContext, &StaticCount, &Rules, &StaticSize);
            if (StaticCount)
            {
                if (StaticSize < 3 * sizeof(WCHAR))
                    return APPMODEL_ERROR_PACKAGE_RUNTIME_CORRUPT;
                StaticSize -= sizeof(WCHAR);
                if (buffer && *bufferSize >= StaticSize)
                    RtlCopyMemory(buffer, Rules, StaticSize);
            }
            DynamicSize = (*bufferSize > StaticSize) ? *bufferSize - StaticSize : 0;
            Status = DynamicContentUriRules(applicationContext, &DynamicSize, nullptr,
                                            DynamicSize ? (PBYTE)buffer + StaticSize : nullptr);
            if (Status != ERROR_SUCCESS && Status != ERROR_INSUFFICIENT_BUFFER)
                return Status;
            if (DynamicSize >= sizeof(WCHAR))
                DynamicSize -= sizeof(WCHAR);
            Needed = StaticSize + DynamicSize;
            if (Needed)
                Needed += sizeof(WCHAR);
            if (*bufferSize < Needed)
            {
                *bufferSize = Needed;
                return ERROR_INSUFFICIENT_BUFFER;
            }
            if (Needed)
                *(UNALIGNED WCHAR *)((PBYTE)buffer + StaticSize + DynamicSize) = UNICODE_NULL;
            *bufferSize = Needed;
            return ERROR_SUCCESS;

        case AC_APP_STATIC_URI_COUNT:
            StaticContentUriRules(applicationContext, &StaticCount, &Rules, &StaticSize);
            return CopyDword(StaticCount, bufferSize, buffer);

        case AC_APP_STATIC_URI_RULES:
            StaticContentUriRules(applicationContext, &StaticCount, &Rules, &StaticSize);
            return CopyOut(Rules, StaticSize, bufferSize, buffer);

        case AC_APP_DYNAMIC_URI_COUNT:
            DynamicSize = 0;
            Status = DynamicContentUriRules(applicationContext, &DynamicSize, &DynamicCount, nullptr);
            if (Status != ERROR_SUCCESS && Status != ERROR_INSUFFICIENT_BUFFER)
                return Status;
            return CopyDword(DynamicCount, bufferSize, buffer);

        case AC_APP_DYNAMIC_URI_RULES:
            return DynamicContentUriRules(applicationContext, bufferSize, nullptr, buffer);

        default:
            return ERROR_INVALID_PARAMETER;
    }

    /* The rest comes from the application's store row */
    Status = Aumid ? ReadApplicationRecord(Aumid, &Record) : ERROR_NOT_FOUND;
    if (Status == ERROR_NOT_FOUND)
    {
        RtlZeroMemory(&Record, sizeof(Record));
        Status = ERROR_SUCCESS;
    }
    if (Status != ERROR_SUCCESS)
        return Status;

    switch (id)
    {
        case AC_APP_FOREGROUND_TEXT:
            Status = CopyDword(Record.ForegroundText, bufferSize, buffer);
            break;

        case AC_APP_FOREGROUND_TEXT_NAME:
            if (Record.ForegroundText == 0)
                Status = CopyString(L"", bufferSize, buffer);
            else if (Record.ForegroundText == 1)
                Status = CopyString(L"light", bufferSize, buffer);
            else if (Record.ForegroundText == 2)
                Status = CopyString(L"dark", bufferSize, buffer);
            else
                Status = APPMODEL_ERROR_PACKAGE_RUNTIME_CORRUPT;
            break;

        case AC_APP_BACKGROUND_COLOR:
            Status = CopyDword(Record.BackgroundColor, bufferSize, buffer);
            break;

        case AC_APP_START_PAGE:
            Status = CopyString(Record.Strings[4], bufferSize, buffer);
            break;

        default:
            Status = CopyString(Record.Strings[id - AC_APP_DISPLAY_NAME], bufferSize, buffer);
            break;
    }
    FreeApplicationRecord(&Record);
    return Status;
}

extern "C"
LONG
WINAPI
GetPackageApplicationPropertyString(
    _In_ AC_APPLICATION_CONTEXT applicationContext,
    _In_ UINT32 id,
    _Inout_ UINT32 *bufferLength,
    _Out_writes_opt_(*bufferLength) PWSTR buffer)
{
    UINT32 Size;
    LONG Status;

    if (!applicationContext || !bufferLength || (*bufferLength && !buffer))
        return ERROR_INVALID_PARAMETER;
    if (*bufferLength > 0x7FFFFFFF || id > 16 || !((AC_APP_STRING_IDS >> id) & 1))
        return ERROR_INVALID_PARAMETER;

    Size = *bufferLength * sizeof(WCHAR);
    Status = GetPackageApplicationProperty(applicationContext, id, &Size, buffer);
    *bufferLength = Size / sizeof(WCHAR);
    return Status;
}

extern "C"
HRESULT
WINAPI
IsMrtResourceRedirectionEnabled(
    _In_ PCWSTR packageFullName,
    _Out_ BOOL *isEnabled)
{
    AC_PACKAGE_ROW Package;
    ULONG64 Id;
    HKEY Store;
    LONG Status;

    if (!packageFullName)
        return E_INVALIDARG;

    Status = AcStoreOpen(&Store);
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);
    Status = AcStoreFind(Store, L"Package", L"PackageFullName", packageFullName, &Id);
    if (Status == ERROR_SUCCESS && Id)
        Status = AcStoreReadPackage(Store, Id, &Package);
    if (Store)
        RegCloseKey(Store);
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);

    /* A package the store does not know has no redirection */
    if (!Id)
    {
        *isEnabled = FALSE;
        return S_OK;
    }
    *isEnabled = (Package.Flags & AC_FLAG_MRT_REDIRECTED) != 0;
    AcStoreFreePackage(&Package);
    return S_OK;
}
