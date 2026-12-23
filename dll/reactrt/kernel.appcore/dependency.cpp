/*
 * PROJECT:     ReactOS AppModel Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Dynamic package dependencies and the package graph of the calling process
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "appcore.hpp"
#include <wchar.h>
#include <aclapi.h>

extern "C"
BOOLEAN
WINAPI
SystemFunction036(
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length);

extern "C"
LONG
WINAPI
VerifyPackagePublisher(
    _In_ PCWSTR publisher,
    _Out_opt_ UINT32 *kind);

/* The package dependencies pinned with TryCreatePackageDependency, a table of the package store */
#define AC_DEPENDENCY_TABLE     L"PackageDependency"
#define AC_DEPENDENCY_BY_ID     L"PackageDependencyId"
#define AC_DEPENDENCY_BY_USER   L"User"
#define AC_DEPENDENCY_USAGE     L"Processes"

/* Access a package grants BUILTIN\Users on its files, behind the SYSAPPID condition */
#define AC_PACKAGE_FILE_ACCESS  (SYNCHRONIZE | READ_CONTROL | FILE_READ_ATTRIBUTES | FILE_EXECUTE)

#define AC_CREATE_OPTIONS       (CreatePackageDependencyOptions_DoNotVerifyDependencyResolution | \
                                 CreatePackageDependencyOptions_ScopeIsSystem)
#define AC_ALL_ARCHITECTURES    0x0000003F

/* Longest package dependency id, a GUID in braces */
#define AC_DEPENDENCY_ID_CHARS  39

namespace
{
    /* One entry of the process package graph: the static graph or one dynamic dependency */
    struct PROCESS_ENTRY
    {
        PROCESS_ENTRY *Next;
        BOOLEAN Dynamic;
        BOOLEAN FirstPathOnly;
        INT32 Rank;
        ULONG NodeLimit;
        PACKAGEDEPENDENCY_CONTEXT Context;
        PWSTR DependencyId;
        PACKAGE_INFO_REFERENCE Reference;
        const AC_PACKAGE_GRAPH *Graph;
        ULONG AliasCount;
        ULONG AliasChars;
        PWSTR Aliases;
    };

    /* A package dependency as the store keeps it */
    struct DEPENDENCY_RECORD
    {
        DEPENDENCY_RECORD *Next;
        ULONG64 Row;
        ULONG64 User;
        PWSTR Id;
        PWSTR Family;
        UINT64 MinVersion;
        UINT32 Architectures;
        UINT32 LifetimeKind;
        PWSTR Artifact;
        UINT32 Options;
        DWORD ProcessId;
        UINT64 ProcessTime;
        UINT64 Expiration;
    };

    typedef NTSTATUS (NTAPI *PLDR_UPDATE_PACKAGE_SEARCH_PATH)(_In_ PCWSTR SearchPath);

    SRWLOCK GraphLock = SRWLOCK_INIT;
    PROCESS_ENTRY *GraphHead;
    LONG GraphGeneration;
    INIT_ONCE GraphOnce = INIT_ONCE_STATIC_INIT;
    LONG NextContext;

    /* Process lifetime dependencies the store could not take, kept for this process only */
    SRWLOCK RecordLock = SRWLOCK_INIT;
    DEPENDENCY_RECORD *LocalRecords;

    ULONG
    TextLength(
        _In_opt_ PCWSTR Text)
    {
        return Text ? (ULONG)wcslen(Text) : 0;
    }

    _Ret_maybenull_
    PWSTR
    CopyText(
        _In_opt_ PCWSTR Text)
    {
        return Text ? AcDuplicateString(Text, TextLength(Text)) : nullptr;
    }

    BOOLEAN
    SameText(
        _In_opt_ PCWSTR First,
        _In_opt_ PCWSTR Second)
    {
        if (!First || !Second)
            return FALSE;
        return _wcsicmp(First, Second) == 0;
    }

    HRESULT
    HresultFromStatus(
        _In_ LONG Status)
    {
        return (Status == ERROR_SUCCESS) ? S_OK : HRESULT_FROM_WIN32(Status);
    }

    /* PACKAGE_FILTER_STATIC and PACKAGE_FILTER_DYNAMIC pick the entries; neither or both pick all */
    BOOLEAN
    EntryMatchesFilter(
        _In_ UINT32 Flags,
        _In_ const PROCESS_ENTRY *Entry)
    {
        UINT32 Kinds = Flags & (PACKAGE_FILTER_STATIC | PACKAGE_FILTER_DYNAMIC);

        if (!Kinds || Kinds == (PACKAGE_FILTER_STATIC | PACKAGE_FILTER_DYNAMIC))
            return TRUE;
        return (Kinds == PACKAGE_FILTER_DYNAMIC) == (Entry->Dynamic != FALSE);
    }

    PCWSTR
    EntryFullName(
        _In_ const PROCESS_ENTRY *Entry)
    {
        return (Entry->Graph && Entry->Graph->NodeCount) ? Entry->Graph->Nodes[0].FullName : nullptr;
    }

    VOID
    FreeEntry(
        _In_opt_ PROCESS_ENTRY *Entry)
    {
        if (!Entry)
            return;
        if (Entry->Reference)
            AcClosePackageGraph(Entry->Reference);
        AcFree(Entry->DependencyId);
        AcFree(Entry->Aliases);
        AcFree(Entry);
    }

    BOOL
    CALLBACK
    LoadStaticEntry(
        _Inout_ PINIT_ONCE InitOnce,
        _Inout_opt_ PVOID Parameter,
        _Outptr_opt_result_maybenull_ PVOID *Context)
    {
        const AC_PACKAGE_GRAPH *Graph;
        PROCESS_ENTRY *Entry;

        UNREFERENCED_PARAMETER(InitOnce);
        UNREFERENCED_PARAMETER(Parameter);
        UNREFERENCED_PARAMETER(Context);

        Graph = AcCurrentPackageGraph();
        if (!Graph)
            return TRUE;
        Entry = (PROCESS_ENTRY *)AcAlloc(sizeof(*Entry));
        if (!Entry)
            return TRUE;
        RtlZeroMemory(Entry, sizeof(*Entry));
        Entry->Graph = Graph;
        GraphHead = Entry;
        return TRUE;
    }

    /* The static graph of a packaged process is the first entry of its package graph */
    VOID
    EnsureGraph(VOID)
    {
        InitOnceExecuteOnce(&GraphOnce, LoadStaticEntry, nullptr, nullptr);
    }

    PROCESS_ENTRY *
    StaticEntry(VOID)
    {
        for (PROCESS_ENTRY *Entry = GraphHead; Entry; Entry = Entry->Next)
        {
            if (!Entry->Dynamic)
                return Entry;
        }
        return nullptr;
    }

    PROCESS_ENTRY *
    FindEntryByContext(
        _In_ PACKAGEDEPENDENCY_CONTEXT Context,
        _Out_opt_ PROCESS_ENTRY **Previous)
    {
        PROCESS_ENTRY *Before = nullptr;

        for (PROCESS_ENTRY *Entry = GraphHead; Entry; Entry = Entry->Next)
        {
            if (Entry->Dynamic && Entry->Context == Context)
            {
                if (Previous)
                    *Previous = Before;
                return Entry;
            }
            Before = Entry;
        }
        return nullptr;
    }

    /* Ranks sort the graph; a rank collision goes behind the others unless Prepend is set */
    VOID
    InsertEntry(
        _Inout_ PROCESS_ENTRY *Entry,
        _In_ BOOLEAN Prepend)
    {
        PROCESS_ENTRY *After;

        if (!GraphHead ||
            (Prepend && Entry->Rank <= GraphHead->Rank) ||
            (!Prepend && Entry->Rank < GraphHead->Rank))
        {
            Entry->Next = GraphHead;
            GraphHead = Entry;
            return;
        }

        After = GraphHead;
        while (After->Next &&
               (Prepend ? (Entry->Rank > After->Next->Rank) : (Entry->Rank >= After->Next->Rank)))
        {
            After = After->Next;
        }
        Entry->Next = After->Next;
        After->Next = Entry;
    }

    VOID
    UnlinkEntry(
        _In_ PROCESS_ENTRY *Entry,
        _In_opt_ PROCESS_ENTRY *Previous)
    {
        if (Previous)
            Previous->Next = Entry->Next;
        else
            GraphHead = Entry->Next;
        Entry->Next = nullptr;
    }

    /* Folders of the main package and frameworks of an entry the loader searches */
    BOOLEAN
    NodeIsSearched(
        _In_ const AC_GRAPH_NODE *Node)
    {
        return (Node->Class & (PACKAGE_FILTER_HEAD | PACKAGE_FILTER_DIRECT)) && Node->InstalledLocation;
    }

    ULONG
    EntrySearchNodes(
        _In_ const PROCESS_ENTRY *Entry)
    {
        if (!Entry->Graph)
            return 0;
        if (Entry->FirstPathOnly)
            return Entry->Graph->NodeCount ? 1 : 0;
        return Entry->Graph->NodeCount;
    }

    /*
     * Hands the folders of every entry, in graph order, to the loader. They are searched for DLLs
     * before the application folder, the way ntdll searches the static graph of a packaged process.
     */
    LONG
    UpdateLoaderSearchPath(VOID)
    {
        static PLDR_UPDATE_PACKAGE_SEARCH_PATH LdrUpdatePackageSearchPath;
        SIZE_T Chars = 1;
        PWSTR Path;
        PWSTR Out;
        NTSTATUS Status;

        if (!LdrUpdatePackageSearchPath)
        {
            HMODULE Ntdll = GetModuleHandleW(L"ntdll.dll");

            LdrUpdatePackageSearchPath = (PLDR_UPDATE_PACKAGE_SEARCH_PATH)GetProcAddress(Ntdll, "LdrUpdatePackageSearchPath");
            if (!LdrUpdatePackageSearchPath)
                return ERROR_SUCCESS;
        }

        for (const PROCESS_ENTRY *Entry = GraphHead; Entry; Entry = Entry->Next)
        {
            for (ULONG Index = 0; Index < EntrySearchNodes(Entry); Index++)
            {
                const AC_GRAPH_NODE *Node = &Entry->Graph->Nodes[Index];

                if (NodeIsSearched(Node))
                    Chars += TextLength(Node->InstalledLocation) + 1;
            }
        }

        Path = (PWSTR)AcAlloc(Chars * sizeof(WCHAR));
        if (!Path)
            return ERROR_OUTOFMEMORY;
        Out = Path;
        for (const PROCESS_ENTRY *Entry = GraphHead; Entry; Entry = Entry->Next)
        {
            for (ULONG Index = 0; Index < EntrySearchNodes(Entry); Index++)
            {
                const AC_GRAPH_NODE *Node = &Entry->Graph->Nodes[Index];
                ULONG Length;

                if (!NodeIsSearched(Node))
                    continue;
                if (Out != Path)
                    *Out++ = L';';
                Length = TextLength(Node->InstalledLocation);
                RtlCopyMemory(Out, Node->InstalledLocation, Length * sizeof(WCHAR));
                Out += Length;
            }
        }
        *Out = UNICODE_NULL;

        Status = LdrUpdatePackageSearchPath(Path);
        AcFree(Path);
        return NT_SUCCESS(Status) ? ERROR_SUCCESS : (LONG)RtlNtStatusToDosError(Status);
    }

    /* Multi string aliases of an entry; empty names are skipped */
    LONG
    AddAliases(
        _Inout_ PROCESS_ENTRY *Entry,
        _In_ UINT32 Count,
        _In_reads_(Count) const PCWSTR *Aliases)
    {
        ULONG Added = 0;
        ULONG Chars = 0;
        PWSTR Grown;
        PWSTR Out;

        for (UINT32 Index = 0; Index < Count; Index++)
        {
            if (Aliases[Index] && Aliases[Index][0])
            {
                Chars += TextLength(Aliases[Index]) + 1;
                Added++;
            }
        }

        Grown = (PWSTR)AcAlloc((Entry->AliasChars + Chars + 1) * sizeof(WCHAR));
        if (!Grown)
            return ERROR_OUTOFMEMORY;
        if (Entry->AliasChars)
            RtlCopyMemory(Grown, Entry->Aliases, Entry->AliasChars * sizeof(WCHAR));
        Out = Grown + Entry->AliasChars;
        for (UINT32 Index = 0; Index < Count; Index++)
        {
            ULONG Length;

            if (!Aliases[Index] || !Aliases[Index][0])
                continue;
            Length = TextLength(Aliases[Index]);
            RtlCopyMemory(Out, Aliases[Index], (Length + 1) * sizeof(WCHAR));
            Out += Length + 1;
        }
        *Out = UNICODE_NULL;

        AcFree(Entry->Aliases);
        Entry->Aliases = Grown;
        Entry->AliasChars += Chars;
        Entry->AliasCount += Added;
        return ERROR_SUCCESS;
    }

    /* The aliases of the entries a filter picks as pairs of full name and alias, then the strings */
    HRESULT
    WriteAliases(
        _In_ UINT32 Flags,
        _Inout_ UINT32 *BufferLength,
        _Out_writes_bytes_opt_(*BufferLength) PVOID Buffer,
        _Out_opt_ UINT32 *Count)
    {
        UINT32 Needed = 0;
        UINT32 Pairs = 0;
        BOOLEAN Fits;
        PWSTR *Slots;
        PWSTR Out;

        for (const PROCESS_ENTRY *Entry = GraphHead; Entry; Entry = Entry->Next)
        {
            ULONG FullName = TextLength(EntryFullName(Entry)) + 1;
            PCWSTR Alias = Entry->Aliases;

            if (!EntryMatchesFilter(Flags, Entry) || !Alias)
                continue;
            for (ULONG Index = 0; Index < Entry->AliasCount; Index++)
            {
                ULONG Length = TextLength(Alias) + 1;

                Needed += 2 * sizeof(PWSTR) + (FullName + Length) * sizeof(WCHAR);
                Pairs++;
                Alias += Length;
            }
        }

        Fits = (*BufferLength >= Needed);
        *BufferLength = Needed;
        if (Count)
            *Count = Pairs;
        if (!Fits)
            return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
        if (!Pairs)
            return S_OK;

        Slots = (PWSTR *)Buffer;
        Out = (PWSTR)(Slots + 2 * Pairs);
        for (const PROCESS_ENTRY *Entry = GraphHead; Entry; Entry = Entry->Next)
        {
            PCWSTR FullName = EntryFullName(Entry);
            ULONG FullNameLength = TextLength(FullName);
            PCWSTR Alias = Entry->Aliases;

            if (!EntryMatchesFilter(Flags, Entry) || !Alias)
                continue;
            for (ULONG Index = 0; Index < Entry->AliasCount; Index++)
            {
                ULONG Length = TextLength(Alias);

                *Slots++ = Out;
                if (FullNameLength)
                    RtlCopyMemory(Out, FullName, FullNameLength * sizeof(WCHAR));
                Out[FullNameLength] = UNICODE_NULL;
                Out += FullNameLength + 1;
                *Slots++ = Out;
                RtlCopyMemory(Out, Alias, (Length + 1) * sizeof(WCHAR));
                Out += Length + 1;
                Alias += Length + 1;
            }
        }
        return S_OK;
    }

    /* PackageDependencyProcessorArchitectures bit of a package architecture */
    UINT32
    ArchitectureBit(
        _In_ UINT32 Architecture)
    {
        switch (Architecture)
        {
            case PROCESSOR_ARCHITECTURE_NEUTRAL:
                return PackageDependencyProcessorArchitectures_Neutral;
            case PROCESSOR_ARCHITECTURE_INTEL:
                return PackageDependencyProcessorArchitectures_X86;
            case PROCESSOR_ARCHITECTURE_AMD64:
                return PackageDependencyProcessorArchitectures_X64;
            case PROCESSOR_ARCHITECTURE_ARM:
                return PackageDependencyProcessorArchitectures_Arm;
            case PROCESSOR_ARCHITECTURE_ARM64:
                return PackageDependencyProcessorArchitectures_Arm64;
            case PROCESSOR_ARCHITECTURE_IA32_ON_ARM64:
                return PackageDependencyProcessorArchitectures_X86A64;
            default:
                return 0;
        }
    }

    /* No architecture asked for means the ones this process can load: its own and neutral */
    UINT32
    EffectiveArchitectures(
        _In_ UINT32 Architectures)
    {
        if (Architectures)
            return Architectures;
#if defined(_M_AMD64)
        return PackageDependencyProcessorArchitectures_Neutral | PackageDependencyProcessorArchitectures_X64;
#elif defined(_M_ARM64)
        return PackageDependencyProcessorArchitectures_Neutral | PackageDependencyProcessorArchitectures_Arm64;
#elif defined(_M_ARM)
        return PackageDependencyProcessorArchitectures_Neutral | PackageDependencyProcessorArchitectures_Arm;
#else
        return PackageDependencyProcessorArchitectures_Neutral | PackageDependencyProcessorArchitectures_X86;
#endif
    }

    /*
     * The framework of a family the calling user can use with the highest version that satisfies
     * the criteria. No match is not an error: FullName comes back null.
     */
    LONG
    ResolveFramework(
        _In_ PCWSTR Family,
        _In_ UINT64 MinVersion,
        _In_ UINT32 Architectures,
        _Outptr_result_maybenull_ PWSTR *FullName)
    {
        WCHAR Key[17];
        UINT64 BestVersion = 0;
        ULONG64 FamilyId;
        ULONG64 User;
        HKEY Store;
        LONG Status;

        *FullName = nullptr;
        Architectures = EffectiveArchitectures(Architectures);
        Status = AcStoreOpen(&Store);
        if (Status != ERROR_SUCCESS || !Store)
            return Status;

        Status = AcStoreFind(Store, L"PackageFamily", L"PackageFamilyName", Family, &FamilyId);
        if (Status == ERROR_SUCCESS && FamilyId)
            Status = AcStoreFindUser(Store, nullptr, &User);
        if (Status != ERROR_SUCCESS || !FamilyId)
        {
            RegCloseKey(Store);
            return Status;
        }

        AcStoreFormatId(FamilyId, Key);
        for (DWORD Position = 0;; Position++)
        {
            AC_PACKAGE_ROW Package;
            AC_FULL_NAME Parts;
            BOOLEAN Usable = FALSE;
            ULONG64 Id;

            Status = AcStoreEnum(Store, L"Package", L"PackageFamily", Key, Position, &Id);
            if (Status == ERROR_NO_MORE_ITEMS)
            {
                Status = ERROR_SUCCESS;
                break;
            }
            if (Status != ERROR_SUCCESS)
                break;
            if (AcStoreReadPackage(Store, Id, &Package) != ERROR_SUCCESS)
                continue;

            if (Package.Type == AC_TYPE_FRAMEWORK && Package.FullName &&
                AcParseFullName(Package.FullName, &Parts) == ERROR_SUCCESS &&
                Parts.Version >= MinVersion && (ArchitectureBit(Parts.Architecture) & Architectures) &&
                (!*FullName || Parts.Version > BestVersion))
            {
                if ((Package.Flags2 & AC_FLAG2_MACHINE) || Package.Origin == PackageOrigin_Inbox)
                    Usable = TRUE;
                else if (User && AcStoreIsRegistered(Store, User, Id, &Usable) != ERROR_SUCCESS)
                    Usable = FALSE;
            }

            if (Usable)
            {
                PWSTR Copy = CopyText(Package.FullName);

                if (!Copy)
                {
                    AcStoreFreePackage(&Package);
                    Status = ERROR_OUTOFMEMORY;
                    break;
                }
                AcFree(*FullName);
                *FullName = Copy;
                BestVersion = Parts.Version;
            }
            AcStoreFreePackage(&Package);
        }
        RegCloseKey(Store);

        if (Status != ERROR_SUCCESS)
        {
            AcFree(*FullName);
            *FullName = nullptr;
        }
        return Status;
    }

    VOID
    FreeRecord(
        _Inout_ DEPENDENCY_RECORD *Record)
    {
        AcFree(Record->Id);
        AcFree(Record->Family);
        AcFree(Record->Artifact);
        RtlZeroMemory(Record, sizeof(*Record));
    }

    BOOLEAN
    CopyRecord(
        _In_ const DEPENDENCY_RECORD *Source,
        _Out_ DEPENDENCY_RECORD *Target)
    {
        *Target = *Source;
        Target->Next = nullptr;
        Target->Id = CopyText(Source->Id);
        Target->Family = CopyText(Source->Family);
        Target->Artifact = CopyText(Source->Artifact);
        if (!Target->Id || !Target->Family || (Source->Artifact && !Target->Artifact))
        {
            FreeRecord(Target);
            return FALSE;
        }
        return TRUE;
    }

    UINT64
    ProcessCreationTime(
        _In_ DWORD ProcessId)
    {
        FILETIME Created, Exited, Kernel, User;
        HANDLE Process;
        UINT64 Time = 0;

        Process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, ProcessId);
        if (!Process)
            return 0;
        if (WaitForSingleObject(Process, 0) == WAIT_TIMEOUT &&
            GetProcessTimes(Process, &Created, &Exited, &Kernel, &User))
        {
            Time = ((UINT64)Created.dwHighDateTime << 32) | Created.dwLowDateTime;
        }
        CloseHandle(Process);
        return Time;
    }

    /* HKLM, HKCU, HKCR or HKU, a backslash, then the subkey */
    BOOLEAN
    SplitRegistryArtifact(
        _In_ PCWSTR Artifact,
        _Out_ HKEY *Root,
        _Out_ PCWSTR *SubKey)
    {
        static const struct
        {
            PCWSTR Name;
            HKEY Root;
        } Roots[] = {
            { L"HKLM\\", HKEY_LOCAL_MACHINE },
            { L"HKCU\\", HKEY_CURRENT_USER },
            { L"HKCR\\", HKEY_CLASSES_ROOT },
            { L"HKU\\", HKEY_USERS },
        };

        for (ULONG Index = 0; Index < RTL_NUMBER_OF(Roots); Index++)
        {
            SIZE_T Length = wcslen(Roots[Index].Name);

            if (!_wcsnicmp(Artifact, Roots[Index].Name, Length) && Artifact[Length])
            {
                *Root = Roots[Index].Root;
                *SubKey = Artifact + Length;
                return TRUE;
            }
        }
        *Root = nullptr;
        *SubKey = nullptr;
        return FALSE;
    }

    /* A package dependency goes away with its lifetime artifact or when it expires */
    BOOLEAN
    RecordIsAlive(
        _In_ const DEPENDENCY_RECORD *Record)
    {
        if (Record->Expiration)
        {
            FILETIME Now;

            GetSystemTimeAsFileTime(&Now);
            if ((((UINT64)Now.dwHighDateTime << 32) | Now.dwLowDateTime) >= Record->Expiration)
                return FALSE;
        }

        switch (Record->LifetimeKind)
        {
            case PackageDependencyLifetimeKind_Process:
                return ProcessCreationTime(Record->ProcessId) == Record->ProcessTime;

            case PackageDependencyLifetimeKind_FilePath:
                return Record->Artifact && GetFileAttributesW(Record->Artifact) != INVALID_FILE_ATTRIBUTES;

            case PackageDependencyLifetimeKind_RegistryKey:
            {
                PCWSTR SubKey;
                HKEY Root;
                HKEY Key;
                LONG Status;

                if (!Record->Artifact || !SplitRegistryArtifact(Record->Artifact, &Root, &SubKey))
                    return FALSE;
                Status = RegOpenKeyExW(Root, SubKey, 0, KEY_QUERY_VALUE, &Key);
                if (Status == ERROR_SUCCESS)
                    RegCloseKey(Key);
                return Status == ERROR_SUCCESS || Status == ERROR_ACCESS_DENIED;
            }

            default:
                return FALSE;
        }
    }

    LONG
    ReadRecord(
        _In_ HKEY Store,
        _In_ ULONG64 Row,
        _Out_ DEPENDENCY_RECORD *Record)
    {
        DWORD Value = 0;
        HKEY Key;
        LONG Status;

        RtlZeroMemory(Record, sizeof(*Record));
        Status = AcStoreOpenRow(Store, AC_DEPENDENCY_TABLE, Row, &Key);
        if (Status != ERROR_SUCCESS)
            return Status;

        Record->Row = Row;
        Status = AcStoreReadString(Key, AC_DEPENDENCY_BY_ID, &Record->Id);
        if (Status == ERROR_SUCCESS)
            Status = AcStoreReadString(Key, L"PackageFamilyName", &Record->Family);
        if (Status == ERROR_SUCCESS)
            Status = AcStoreReadString(Key, L"LifetimeArtifact", &Record->Artifact);
        if (Status == ERROR_SUCCESS && AcStoreReadDword(Key, L"User", &Value) == ERROR_SUCCESS)
            Record->User = Value;
        if (Status == ERROR_SUCCESS)
        {
            (VOID)AcStoreReadQword(Key, L"MinVersion", &Record->MinVersion);
            (VOID)AcStoreReadDword(Key, L"Architectures", (PDWORD)&Record->Architectures);
            (VOID)AcStoreReadDword(Key, L"LifetimeKind", (PDWORD)&Record->LifetimeKind);
            (VOID)AcStoreReadDword(Key, L"Flags", (PDWORD)&Record->Options);
            (VOID)AcStoreReadDword(Key, L"ProcessId", &Record->ProcessId);
            (VOID)AcStoreReadQword(Key, L"ProcessCreationTime", &Record->ProcessTime);
            (VOID)AcStoreReadQword(Key, L"LifetimeExpiration", &Record->Expiration);
        }
        RegCloseKey(Key);

        if (Status == ERROR_SUCCESS && (!Record->Id || !Record->Family))
            Status = ERROR_INVALID_DATA;
        if (Status != ERROR_SUCCESS)
            FreeRecord(Record);
        return Status;
    }

    VOID
    UserKey(
        _In_ ULONG64 User,
        _Out_writes_(17) PWSTR Key)
    {
        AcStoreFormatId(User, Key);
    }

    LONG
    DeleteStoredRecord(
        _In_ HKEY Store,
        _In_ const DEPENDENCY_RECORD *Record)
    {
        WCHAR Key[17];
        LONG Status;

        UserKey(Record->User, Key);
        Status = AcStoreRemoveIndex(Store, AC_DEPENDENCY_TABLE, AC_DEPENDENCY_BY_ID, Record->Id, Record->Row);
        if (Status == ERROR_SUCCESS)
            Status = AcStoreRemoveIndex(Store, AC_DEPENDENCY_TABLE, AC_DEPENDENCY_BY_USER, Key, Record->Row);
        if (Status == ERROR_SUCCESS)
            Status = AcStoreDeleteRow(Store, AC_DEPENDENCY_TABLE, Record->Row);
        return Status;
    }

    /* Drops a record whose lifetime ended; the store may refuse a caller that cannot write it */
    VOID
    CollectRecord(
        _In_ const DEPENDENCY_RECORD *Record)
    {
        HKEY Store;

        if (AcStoreOpenForWrite(&Store) != ERROR_SUCCESS)
            return;
        (VOID)DeleteStoredRecord(Store, Record);
        RegCloseKey(Store);
    }

    /* A package dependency by id, from the store or from the ones only this process knows */
    LONG
    FindRecord(
        _In_ PCWSTR Id,
        _Out_ DEPENDENCY_RECORD *Record)
    {
        HKEY Store;
        ULONG64 Row = 0;
        LONG Status;

        RtlZeroMemory(Record, sizeof(*Record));
        Status = AcStoreOpen(&Store);
        if (Status != ERROR_SUCCESS)
            return Status;
        if (Store)
        {
            Status = AcStoreFind(Store, AC_DEPENDENCY_TABLE, AC_DEPENDENCY_BY_ID, Id, &Row);
            if (Status == ERROR_SUCCESS && Row)
                Status = ReadRecord(Store, Row, Record);
            RegCloseKey(Store);
            if (Status != ERROR_SUCCESS)
                return Status;
            if (Row)
            {
                if (RecordIsAlive(Record))
                    return ERROR_SUCCESS;
                CollectRecord(Record);
                FreeRecord(Record);
                return ERROR_NOT_FOUND;
            }
        }

        Status = ERROR_NOT_FOUND;
        AcquireSRWLockShared(&RecordLock);
        for (const DEPENDENCY_RECORD *Local = LocalRecords; Local; Local = Local->Next)
        {
            if (SameText(Local->Id, Id))
            {
                Status = CopyRecord(Local, Record) ? ERROR_SUCCESS : ERROR_OUTOFMEMORY;
                break;
            }
        }
        ReleaseSRWLockShared(&RecordLock);
        return Status;
    }

    LONG
    WriteRecord(
        _In_ HKEY Store,
        _Inout_ DEPENDENCY_RECORD *Record)
    {
        WCHAR Key[17];
        HKEY Row;
        DWORD Value;
        LONG Status;

        Status = AcStoreNewRow(Store, AC_DEPENDENCY_TABLE, &Record->Row, &Row);
        if (Status != ERROR_SUCCESS)
            return Status;

        Status = RegSetValueExW(Row, AC_DEPENDENCY_BY_ID, 0, REG_SZ, (const BYTE *)Record->Id,
                                (TextLength(Record->Id) + 1) * sizeof(WCHAR));
        Value = (DWORD)Record->User;
        if (Status == ERROR_SUCCESS)
            Status = RegSetValueExW(Row, L"User", 0, REG_DWORD, (const BYTE *)&Value, sizeof(Value));
        if (Status == ERROR_SUCCESS)
            Status = RegSetValueExW(Row, L"PackageFamilyName", 0, REG_SZ, (const BYTE *)Record->Family,
                                    (TextLength(Record->Family) + 1) * sizeof(WCHAR));
        if (Status == ERROR_SUCCESS)
            Status = RegSetValueExW(Row, L"MinVersion", 0, REG_QWORD, (const BYTE *)&Record->MinVersion,
                                    sizeof(Record->MinVersion));
        if (Status == ERROR_SUCCESS)
            Status = RegSetValueExW(Row, L"Architectures", 0, REG_DWORD, (const BYTE *)&Record->Architectures,
                                    sizeof(Record->Architectures));
        if (Status == ERROR_SUCCESS)
            Status = RegSetValueExW(Row, L"LifetimeKind", 0, REG_DWORD, (const BYTE *)&Record->LifetimeKind,
                                    sizeof(Record->LifetimeKind));
        if (Status == ERROR_SUCCESS && Record->Artifact)
            Status = RegSetValueExW(Row, L"LifetimeArtifact", 0, REG_SZ, (const BYTE *)Record->Artifact,
                                    (TextLength(Record->Artifact) + 1) * sizeof(WCHAR));
        else if (Status == ERROR_SUCCESS)
            Status = RegSetValueExW(Row, L"LifetimeArtifact", 0, REG_NONE, nullptr, 0);
        if (Status == ERROR_SUCCESS)
            Status = RegSetValueExW(Row, L"Flags", 0, REG_DWORD, (const BYTE *)&Record->Options, sizeof(Record->Options));
        if (Status == ERROR_SUCCESS)
            Status = RegSetValueExW(Row, L"ProcessId", 0, REG_DWORD, (const BYTE *)&Record->ProcessId,
                                    sizeof(Record->ProcessId));
        if (Status == ERROR_SUCCESS)
            Status = RegSetValueExW(Row, L"ProcessCreationTime", 0, REG_QWORD, (const BYTE *)&Record->ProcessTime,
                                    sizeof(Record->ProcessTime));
        if (Status == ERROR_SUCCESS)
            Status = RegSetValueExW(Row, L"LifetimeExpiration", 0, REG_QWORD, (const BYTE *)&Record->Expiration,
                                    sizeof(Record->Expiration));
        RegCloseKey(Row);

        UserKey(Record->User, Key);
        if (Status == ERROR_SUCCESS)
            Status = AcStoreAddIndex(Store, AC_DEPENDENCY_TABLE, AC_DEPENDENCY_BY_ID, Record->Id, Record->Row);
        if (Status == ERROR_SUCCESS)
            Status = AcStoreAddIndex(Store, AC_DEPENDENCY_TABLE, AC_DEPENDENCY_BY_USER, Key, Record->Row);
        if (Status != ERROR_SUCCESS)
            (VOID)DeleteStoredRecord(Store, Record);
        return Status;
    }

    /* A fresh id: a random GUID in braces */
    LONG
    NewDependencyId(
        _Out_writes_(AC_DEPENDENCY_ID_CHARS) PWSTR Id)
    {
        GUID Guid;

        if (!SystemFunction036(&Guid, sizeof(Guid)))
            return ERROR_GEN_FAILURE;
        Guid.Data3 = (USHORT)((Guid.Data3 & 0x0FFF) | 0x4000);
        Guid.Data4[0] = (UCHAR)((Guid.Data4[0] & 0x3F) | 0x80);
        _snwprintf(Id, AC_DEPENDENCY_ID_CHARS, L"{%08lX-%04hX-%04hX-%02X%02X-%02X%02X%02X%02X%02X%02X}",
                   Guid.Data1, Guid.Data2, Guid.Data3, Guid.Data4[0], Guid.Data4[1], Guid.Data4[2],
                   Guid.Data4[3], Guid.Data4[4], Guid.Data4[5], Guid.Data4[6], Guid.Data4[7]);
        Id[AC_DEPENDENCY_ID_CHARS - 1] = UNICODE_NULL;
        return ERROR_SUCCESS;
    }

    /* The process ids of a package dependency row, kept under the row as Processes\<pid> */
    VOID
    RecordUsage(
        _In_ ULONG64 Row,
        _In_ BOOLEAN Using)
    {
        WCHAR Name[17];
        WCHAR Path[96];
        UINT64 Time;
        HKEY Store;
        HKEY Key;

        if (!Row || AcStoreOpenForWrite(&Store) != ERROR_SUCCESS)
            return;
        AcStoreFormatId(Row, Name);
        _snwprintf(Path, RTL_NUMBER_OF(Path), L"%ls\\Data\\%ls\\%ls\\%lx", AC_DEPENDENCY_TABLE, Name,
                   AC_DEPENDENCY_USAGE, GetCurrentProcessId());
        Path[RTL_NUMBER_OF(Path) - 1] = UNICODE_NULL;

        if (Using)
        {
            Time = ProcessCreationTime(GetCurrentProcessId());
            if (RegCreateKeyExW(Store, Path, 0, nullptr, 0, KEY_WRITE, nullptr, &Key, nullptr) == ERROR_SUCCESS)
            {
                RegSetValueExW(Key, L"ProcessCreationTime", 0, REG_QWORD, (const BYTE *)&Time, sizeof(Time));
                RegCloseKey(Key);
            }
        }
        else
        {
            RegDeleteKeyW(Store, Path);
        }
        RegCloseKey(Store);
    }

    BOOLEAN
    ProcessUsesId(
        _In_ PCWSTR Id)
    {
        BOOLEAN Found = FALSE;

        AcquireSRWLockShared(&GraphLock);
        for (const PROCESS_ENTRY *Entry = GraphHead; Entry && !Found; Entry = Entry->Next)
            Found = Entry->Dynamic && SameText(Entry->DependencyId, Id);
        ReleaseSRWLockShared(&GraphLock);
        return Found;
    }

    /* The store user a package dependency belongs to: 0 for the system scope */
    LONG
    RecordUser(
        _In_ HKEY Store,
        _In_opt_ PSID User,
        _In_ BOOL ScopeIsSystem,
        _In_ BOOLEAN Create,
        _Out_ PULONG64 Id)
    {
        *Id = 0;
        if (ScopeIsSystem)
            return ERROR_SUCCESS;
        if (Create)
            return AcStoreAddUser(Store, User, Id);
        return AcStoreFindUser(Store, User, Id);
    }

    /* Common part of AddPackageDependency and AddDependencyToProcessPackageGraph */
    LONG
    AddResolvedPackage(
        _In_ PCWSTR FullName,
        _In_ INT32 Rank,
        _In_ BOOLEAN Prepend,
        _In_ BOOLEAN FirstFamilyOnly,
        _In_opt_ PCWSTR DependencyId,
        _In_opt_ PCWSTR Alias,
        _Out_ PACKAGEDEPENDENCY_CONTEXT *Context)
    {
        PACKAGE_INFO_REFERENCE Reference;
        const AC_PACKAGE_GRAPH *Graph;
        PROCESS_ENTRY *Entry;
        PROCESS_ENTRY *Previous;
        ULONG SameFamily = 0;
        LONG Status;

        *Context = nullptr;
        Status = AcOpenPackageGraph(nullptr, FullName, &Reference);
        if (Status != ERROR_SUCCESS)
            return Status;
        Graph = (const AC_PACKAGE_GRAPH *)Reference;
        if (!Graph->NodeCount || !SameText(Graph->Nodes[0].FullName, FullName))
        {
            AcClosePackageGraph(Reference);
            return ERROR_INTERNAL_ERROR;
        }

        /* The leading packages of the family of the resolved package */
        for (ULONG Index = 0; Index < Graph->NodeCount; Index++)
        {
            const AC_FULL_NAME *Parts = &Graph->Nodes[Index].Parts;
            const AC_FULL_NAME *Head = &Graph->Nodes[0].Parts;

            if (Parts->NameLength == Head->NameLength &&
                !_wcsnicmp(Parts->Name, Head->Name, Head->NameLength) &&
                !_wcsnicmp(Parts->PublisherId, Head->PublisherId, PACKAGE_PUBLISHERID_MAX_LENGTH))
            {
                SameFamily++;
            }
        }

        Entry = (PROCESS_ENTRY *)AcAlloc(sizeof(*Entry));
        if (!Entry)
        {
            AcClosePackageGraph(Reference);
            return ERROR_OUTOFMEMORY;
        }
        RtlZeroMemory(Entry, sizeof(*Entry));
        Entry->Dynamic = TRUE;
        Entry->Rank = Rank;
        Entry->Reference = Reference;
        Entry->Graph = Graph;
        if (FirstFamilyOnly)
        {
            Entry->NodeLimit = SameFamily;
            Entry->FirstPathOnly = TRUE;
        }
        Entry->Context = (PACKAGEDEPENDENCY_CONTEXT)(ULONG_PTR)(ULONG)InterlockedIncrement(&NextContext);
        if (DependencyId)
        {
            Entry->DependencyId = CopyText(DependencyId);
            if (!Entry->DependencyId)
            {
                FreeEntry(Entry);
                return ERROR_OUTOFMEMORY;
            }
        }
        if (Alias && Alias[0])
        {
            Status = AddAliases(Entry, 1, &Alias);
            if (Status != ERROR_SUCCESS)
            {
                FreeEntry(Entry);
                return Status;
            }
        }

        EnsureGraph();
        AcquireSRWLockExclusive(&GraphLock);
        InsertEntry(Entry, Prepend);
        InterlockedIncrement(&GraphGeneration);
        Status = UpdateLoaderSearchPath();
        if (Status != ERROR_SUCCESS)
        {
            Previous = nullptr;
            FindEntryByContext(Entry->Context, &Previous);
            UnlinkEntry(Entry, Previous);
            ReleaseSRWLockExclusive(&GraphLock);
            FreeEntry(Entry);
            return Status;
        }
        *Context = Entry->Context;
        ReleaseSRWLockExclusive(&GraphLock);
        return ERROR_SUCCESS;
    }

    HRESULT
    CheckCreateArguments(
        _In_opt_ PSID User,
        _In_opt_ PCWSTR Family,
        _In_ UINT32 Architectures,
        _In_ UINT32 LifetimeKind,
        _In_opt_ PCWSTR Artifact,
        _In_ UINT32 Options)
    {
        PCWSTR SubKey;
        HKEY Root;

        if (!Family || !Family[0] || VerifyPackageFamilyName(Family) != ERROR_SUCCESS)
            return E_INVALIDARG;
        if ((Architectures & ~AC_ALL_ARCHITECTURES) || (Options & ~AC_CREATE_OPTIONS))
            return E_INVALIDARG;
        if ((Options & CreatePackageDependencyOptions_ScopeIsSystem) && User)
            return E_INVALIDARG;
        if (User && !IsValidSid(User))
            return E_INVALIDARG;

        switch (LifetimeKind)
        {
            case PackageDependencyLifetimeKind_Process:
                return (Artifact && Artifact[0]) ? E_INVALIDARG : S_OK;
            case PackageDependencyLifetimeKind_FilePath:
                return (Artifact && Artifact[0]) ? S_OK : E_INVALIDARG;
            case PackageDependencyLifetimeKind_RegistryKey:
                if (!Artifact || !SplitRegistryArtifact(Artifact, &Root, &SubKey))
                    return E_INVALIDARG;
                return S_OK;
            default:
                return E_INVALIDARG;
        }
    }

    _Ret_maybenull_
    PSID
    StoreUserSid(
        _In_ ULONG64 User)
    {
        PWSTR Text = nullptr;
        PSID Converted;
        PSID Sid = nullptr;
        HKEY Store;
        HKEY Row;

        if (!User || AcStoreOpen(&Store) != ERROR_SUCCESS || !Store)
            return nullptr;
        if (AcStoreOpenRow(Store, L"User", User, &Row) == ERROR_SUCCESS)
        {
            (VOID)AcStoreReadString(Row, L"UserSid", &Text);
            RegCloseKey(Row);
        }
        RegCloseKey(Store);

        if (Text && ConvertStringSidToSidW(Text, &Converted))
        {
            ULONG Length = GetLengthSid(Converted);

            Sid = AcAlloc(Length);
            if (Sid)
                CopySid(Length, Sid, Converted);
            LocalFree(Converted);
        }
        AcFree(Text);
        return Sid;
    }
}

extern "C"
HRESULT
WINAPI
GetCurrentPackageInfo3(
    _In_ UINT32 flags,
    _In_ UINT32 packageInfoType,
    _Inout_ UINT32 *bufferLength,
    _Out_writes_bytes_opt_(*bufferLength) PVOID buffer,
    _Out_opt_ UINT32 *count)
{
    AC_GRAPH_SLICE *Slices;
    BOOLEAN Skipped = FALSE;
    ULONG SliceCount = 0;
    ULONG Entries = 0;
    UINT32 Needed = 0;
    UINT32 Selected = 0;
    HRESULT Result;
    LONG Status;

    if (!bufferLength || (*bufferLength && !buffer) || (!count && buffer && packageInfoType != AC_INFO_GENERATION))
        return E_INVALIDARG;

    EnsureGraph();
    AcquireSRWLockShared(&GraphLock);

    /* The generation is there with or without package identity */
    if (packageInfoType == AC_INFO_GENERATION)
    {
        if (count)
            *count = 0;
        Result = HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
        if (*bufferLength >= sizeof(UINT32))
        {
            *(UINT32 *)buffer = (UINT32)GraphGeneration;
            *bufferLength = sizeof(UINT32);
            Result = S_OK;
        }
        ReleaseSRWLockShared(&GraphLock);
        return Result;
    }

    if (!GraphHead)
    {
        ReleaseSRWLockShared(&GraphLock);
        return HRESULT_FROM_WIN32(APPMODEL_ERROR_NO_PACKAGE);
    }

    if (packageInfoType == AC_INFO_ALIASES)
    {
        Result = WriteAliases(flags, bufferLength, buffer, count);
        ReleaseSRWLockShared(&GraphLock);
        return Result;
    }
    if (packageInfoType > PackagePathType_Effective)
    {
        ReleaseSRWLockShared(&GraphLock);
        return E_INVALIDARG;
    }

    for (const PROCESS_ENTRY *Entry = GraphHead; Entry; Entry = Entry->Next)
        Entries++;
    Slices = (AC_GRAPH_SLICE *)AcAlloc(Entries * sizeof(*Slices));
    if (!Slices)
    {
        ReleaseSRWLockShared(&GraphLock);
        return E_OUTOFMEMORY;
    }
    for (const PROCESS_ENTRY *Entry = GraphHead; Entry; Entry = Entry->Next)
    {
        if (!EntryMatchesFilter(flags, Entry) || !Entry->Graph)
        {
            Skipped = TRUE;
            continue;
        }
        Slices[SliceCount].Graph = Entry->Graph;
        Slices[SliceCount].NodeLimit = Entry->NodeLimit;
        SliceCount++;
    }

    /* Size first: a filter that leaves nothing of the graph is no package at all */
    Status = AcWriteGraphSlices(Slices, SliceCount, flags, packageInfoType, &Needed, nullptr, &Selected);
    if (Status == ERROR_INSUFFICIENT_BUFFER || (Status == ERROR_SUCCESS && Needed))
        Status = AcWriteGraphSlices(Slices, SliceCount, flags, packageInfoType, bufferLength, (BYTE *)buffer, count);
    else if (Status == ERROR_SUCCESS && Skipped)
        Status = APPMODEL_ERROR_NO_PACKAGE;
    else if (Status == ERROR_SUCCESS)
    {
        *bufferLength = 0;
        if (count)
            *count = 0;
    }
    AcFree(Slices);
    ReleaseSRWLockShared(&GraphLock);
    return HresultFromStatus(Status);
}

extern "C"
HRESULT
WINAPI
GetCurrentPackageInfo_PackageNameAliases(
    _In_ UINT32 flags,
    _Inout_ UINT32 *bufferLength,
    _Out_writes_bytes_opt_(*bufferLength) PVOID buffer,
    _Out_opt_ UINT32 *count)
{
    HRESULT Result;

    if (!bufferLength || (*bufferLength && !buffer) || (!count && buffer))
        return E_INVALIDARG;

    EnsureGraph();
    AcquireSRWLockShared(&GraphLock);
    Result = WriteAliases(flags, bufferLength, buffer, count);
    ReleaseSRWLockShared(&GraphLock);
    return Result;
}

extern "C"
UINT32
WINAPI
GetPackageGraphRevisionId(VOID)
{
    UINT32 Generation;

    AcquireSRWLockShared(&GraphLock);
    Generation = (UINT32)GraphGeneration;
    ReleaseSRWLockShared(&GraphLock);
    return Generation;
}

extern "C"
HRESULT
WINAPI
RefreshPackageInfo(
    _In_opt_ PCWSTR packageFullName)
{
    WCHAR FullName[PACKAGE_FULL_NAME_MAX_LENGTH + 1];
    UINT32 Length = RTL_NUMBER_OF(FullName);
    PACKAGE_INFO_REFERENCE Reference;
    const AC_PACKAGE_GRAPH *Graph;
    PROCESS_ENTRY *Entry;
    BOOLEAN Found = FALSE;
    LONG Status;

    EnsureGraph();
    if (GetCurrentPackageFullName(&Length, FullName) != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(APPMODEL_ERROR_NO_PACKAGE);

    /* Nothing to do when the package is already part of the static graph */
    if (packageFullName)
    {
        AcquireSRWLockShared(&GraphLock);
        Entry = StaticEntry();
        for (ULONG Index = 0; Entry && Index < Entry->Graph->NodeCount && !Found; Index++)
            Found = SameText(Entry->Graph->Nodes[Index].FullName, packageFullName);
        ReleaseSRWLockShared(&GraphLock);
        if (Found)
            return S_OK;
    }

    AcquireSRWLockExclusive(&GraphLock);
    Entry = StaticEntry();
    if (!Entry || GraphHead->Next)
    {
        ReleaseSRWLockExclusive(&GraphLock);
        return Entry ? ERROR_NOT_SUPPORTED : HRESULT_FROM_WIN32(APPMODEL_ERROR_NO_PACKAGE);
    }

    Status = AcOpenPackageGraph(nullptr, FullName, &Reference);
    if (Status != ERROR_SUCCESS)
    {
        ReleaseSRWLockExclusive(&GraphLock);
        return HRESULT_FROM_WIN32(Status);
    }
    Graph = (const AC_PACKAGE_GRAPH *)Reference;
    for (ULONG Index = 0; Index < Graph->NodeCount && !Found; Index++)
        Found = SameText(Graph->Nodes[Index].FullName, packageFullName);
    if (!Found)
    {
        ReleaseSRWLockExclusive(&GraphLock);
        AcClosePackageGraph(Reference);
        return HRESULT_FROM_WIN32(APPMODEL_ERROR_NO_PACKAGE);
    }

    AcReplaceCurrentPackageGraph(Reference);
    Entry->Graph = Graph;
    InterlockedIncrement(&GraphGeneration);
    Status = UpdateLoaderSearchPath();
    ReleaseSRWLockExclusive(&GraphLock);
    return HresultFromStatus(Status);
}

extern "C"
HRESULT
WINAPI
TryCreatePackageDependency2(
    _In_opt_ PSID user,
    _In_ PCWSTR packageFamilyName,
    _In_ PACKAGE_VERSION minVersion,
    _In_ PackageDependencyProcessorArchitectures packageDependencyProcessorArchitectures,
    _In_ PackageDependencyLifetimeKind lifetimeKind,
    _In_opt_ PCWSTR lifetimeArtifact,
    _In_ CreatePackageDependencyOptions options,
    _In_opt_ const FILETIME *lifetimeExpiration,
    _Outptr_result_maybenull_ PWSTR *packageDependencyId)
{
    WCHAR Id[AC_DEPENDENCY_ID_CHARS];
    DEPENDENCY_RECORD Record;
    DEPENDENCY_RECORD *Local;
    PWSTR Resolved = nullptr;
    HKEY Store;
    HRESULT Result;
    LONG Status;

    if (!packageDependencyId)
        return E_INVALIDARG;
    *packageDependencyId = nullptr;

    Result = CheckCreateArguments(user, packageFamilyName, (UINT32)packageDependencyProcessorArchitectures,
                                  (UINT32)lifetimeKind, lifetimeArtifact, (UINT32)options);
    if (FAILED(Result))
        return Result;

    if (!(options & CreatePackageDependencyOptions_DoNotVerifyDependencyResolution))
    {
        Status = ResolveFramework(packageFamilyName, minVersion.Version,
                                  (UINT32)packageDependencyProcessorArchitectures, &Resolved);
        if (Status != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Status);
        if (!Resolved)
            return STATEREPOSITORY_E_DEPENDENCY_NOT_RESOLVED;
        AcFree(Resolved);
    }

    Status = NewDependencyId(Id);
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);

    RtlZeroMemory(&Record, sizeof(Record));
    Record.MinVersion = minVersion.Version;
    Record.Architectures = (UINT32)packageDependencyProcessorArchitectures;
    Record.LifetimeKind = (UINT32)lifetimeKind;
    Record.Options = (UINT32)options;
    if (lifetimeExpiration)
        Record.Expiration = ((UINT64)lifetimeExpiration->dwHighDateTime << 32) | lifetimeExpiration->dwLowDateTime;
    if (lifetimeKind == PackageDependencyLifetimeKind_Process)
    {
        Record.ProcessId = GetCurrentProcessId();
        Record.ProcessTime = ProcessCreationTime(Record.ProcessId);
    }
    Record.Id = CopyText(Id);
    Record.Family = CopyText(packageFamilyName);
    if (lifetimeKind != PackageDependencyLifetimeKind_Process)
        Record.Artifact = CopyText(lifetimeArtifact);
    if (!Record.Id || !Record.Family || (lifetimeKind != PackageDependencyLifetimeKind_Process && !Record.Artifact))
    {
        FreeRecord(&Record);
        return E_OUTOFMEMORY;
    }

    Status = AcStoreOpenForWrite(&Store);
    if (Status == ERROR_SUCCESS)
    {
        Status = RecordUser(Store, user, (options & CreatePackageDependencyOptions_ScopeIsSystem) != 0, TRUE, &Record.User);
        if (Status == ERROR_SUCCESS)
            Status = WriteRecord(Store, &Record);
        RegCloseKey(Store);
    }

    /* A process lifetime dependency still works for this process when the store refuses it */
    if (Status == ERROR_ACCESS_DENIED && lifetimeKind == PackageDependencyLifetimeKind_Process)
    {
        Local = (DEPENDENCY_RECORD *)AcAlloc(sizeof(*Local));
        if (!Local || !CopyRecord(&Record, Local))
        {
            AcFree(Local);
            FreeRecord(&Record);
            return E_OUTOFMEMORY;
        }
        Local->Row = 0;
        AcquireSRWLockExclusive(&RecordLock);
        Local->Next = LocalRecords;
        LocalRecords = Local;
        ReleaseSRWLockExclusive(&RecordLock);
        Status = ERROR_SUCCESS;
    }

    if (Status != ERROR_SUCCESS)
    {
        FreeRecord(&Record);
        return HRESULT_FROM_WIN32(Status);
    }
    *packageDependencyId = Record.Id;
    Record.Id = nullptr;
    FreeRecord(&Record);
    return S_OK;
}

extern "C"
HRESULT
WINAPI
TryCreatePackageDependency(
    _In_opt_ PSID user,
    _In_ PCWSTR packageFamilyName,
    _In_ PACKAGE_VERSION minVersion,
    _In_ PackageDependencyProcessorArchitectures packageDependencyProcessorArchitectures,
    _In_ PackageDependencyLifetimeKind lifetimeKind,
    _In_opt_ PCWSTR lifetimeArtifact,
    _In_ CreatePackageDependencyOptions options,
    _Outptr_result_maybenull_ PWSTR *packageDependencyId)
{
    return TryCreatePackageDependency2(user, packageFamilyName, minVersion, packageDependencyProcessorArchitectures,
                                       lifetimeKind, lifetimeArtifact, options, nullptr, packageDependencyId);
}

extern "C"
HRESULT
WINAPI
DeletePackageDependency(
    _In_ PCWSTR packageDependencyId)
{
    DEPENDENCY_RECORD Record;
    DEPENDENCY_RECORD *Local = nullptr;
    DEPENDENCY_RECORD **Link;
    HKEY Store;
    ULONG64 Row = 0;
    LONG Status;

    if (!packageDependencyId)
        return E_INVALIDARG;

    AcquireSRWLockExclusive(&RecordLock);
    for (Link = &LocalRecords; *Link; Link = &(*Link)->Next)
    {
        if (SameText((*Link)->Id, packageDependencyId))
        {
            Local = *Link;
            *Link = Local->Next;
            break;
        }
    }
    ReleaseSRWLockExclusive(&RecordLock);
    if (Local)
    {
        FreeRecord(Local);
        AcFree(Local);
        return S_OK;
    }

    /* Deleting a package dependency that is already gone is not an error */
    Status = AcStoreOpen(&Store);
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);
    if (!Store)
        return S_OK;
    Status = AcStoreFind(Store, AC_DEPENDENCY_TABLE, AC_DEPENDENCY_BY_ID, packageDependencyId, &Row);
    if (Status == ERROR_SUCCESS && Row)
        Status = ReadRecord(Store, Row, &Record);
    RegCloseKey(Store);
    if (Status != ERROR_SUCCESS || !Row)
        return HresultFromStatus(Status);

    Status = AcStoreOpenForWrite(&Store);
    if (Status == ERROR_SUCCESS)
    {
        Status = DeleteStoredRecord(Store, &Record);
        RegCloseKey(Store);
    }
    FreeRecord(&Record);
    return HresultFromStatus(Status);
}

extern "C"
HRESULT
WINAPI
AddPackageDependency2(
    _In_ PCWSTR packageDependencyId,
    _In_ INT32 rank,
    _In_ AddPackageDependencyOptions2 options,
    _Out_ PACKAGEDEPENDENCY_CONTEXT *packageDependencyContext,
    _Outptr_opt_result_maybenull_ PWSTR *packageFullName)
{
    DEPENDENCY_RECORD Record;
    PWSTR Resolved = nullptr;
    LONG Status;

    if (!packageDependencyId || !packageDependencyId[0] || !packageDependencyContext)
        return E_INVALIDARG;
    *packageDependencyContext = nullptr;
    if (packageFullName)
        *packageFullName = nullptr;

    Status = FindRecord(packageDependencyId, &Record);
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);
    Status = ResolveFramework(Record.Family, Record.MinVersion, Record.Architectures, &Resolved);
    if (Status != ERROR_SUCCESS || !Resolved)
    {
        FreeRecord(&Record);
        return Resolved ? HRESULT_FROM_WIN32(Status) :
               (Status == ERROR_SUCCESS ? STATEREPOSITORY_E_DEPENDENCY_NOT_RESOLVED : HRESULT_FROM_WIN32(Status));
    }

    Status = AddResolvedPackage(Resolved, rank, (options & AddPackageDependencyOptions2_PrependIfRankCollision) != 0,
                                (options & AddPackageDependencyOptions2_SpecifiedPackageFamilyOnly) != 0,
                                packageDependencyId, nullptr, packageDependencyContext);
    if (Status == ERROR_SUCCESS)
        RecordUsage(Record.Row, TRUE);
    FreeRecord(&Record);
    if (Status != ERROR_SUCCESS)
    {
        AcFree(Resolved);
        return HRESULT_FROM_WIN32(Status);
    }

    if (packageFullName)
        *packageFullName = Resolved;
    else
        AcFree(Resolved);
    return S_OK;
}

extern "C"
HRESULT
WINAPI
AddPackageDependency(
    _In_ PCWSTR packageDependencyId,
    _In_ INT32 rank,
    _In_ AddPackageDependencyOptions options,
    _Out_ PACKAGEDEPENDENCY_CONTEXT *packageDependencyContext,
    _Outptr_opt_result_maybenull_ PWSTR *packageFullName)
{
    return AddPackageDependency2(packageDependencyId, rank, (AddPackageDependencyOptions2)options,
                                 packageDependencyContext, packageFullName);
}

extern "C"
HRESULT
WINAPI
RemovePackageDependency(
    _In_ PACKAGEDEPENDENCY_CONTEXT packageDependencyContext)
{
    DEPENDENCY_RECORD Record;
    PROCESS_ENTRY *Previous = nullptr;
    PROCESS_ENTRY *Entry;
    PWSTR Id = nullptr;
    BOOLEAN StillUsed;
    LONG Status;

    if (!packageDependencyContext)
        return E_INVALIDARG;

    EnsureGraph();
    AcquireSRWLockExclusive(&GraphLock);
    Entry = FindEntryByContext(packageDependencyContext, &Previous);
    if (!Entry)
    {
        ReleaseSRWLockExclusive(&GraphLock);
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    }
    UnlinkEntry(Entry, Previous);
    InterlockedIncrement(&GraphGeneration);
    Status = UpdateLoaderSearchPath();
    ReleaseSRWLockExclusive(&GraphLock);

    /* The process stops using the package dependency once its last context is gone */
    if (Entry->DependencyId)
        Id = CopyText(Entry->DependencyId);
    FreeEntry(Entry);
    if (Id)
    {
        StillUsed = ProcessUsesId(Id);
        if (!StillUsed && FindRecord(Id, &Record) == ERROR_SUCCESS)
        {
            RecordUsage(Record.Row, FALSE);
            FreeRecord(&Record);
        }
        AcFree(Id);
    }
    return HresultFromStatus(Status);
}

extern "C"
HRESULT
WINAPI
GetIdForPackageDependencyContext(
    _In_ PACKAGEDEPENDENCY_CONTEXT packageDependencyContext,
    _Outptr_result_maybenull_ PWSTR *packageDependencyId)
{
    PROCESS_ENTRY *Entry;
    HRESULT Result = S_OK;

    if (!packageDependencyContext || !packageDependencyId)
        return E_INVALIDARG;
    *packageDependencyId = nullptr;

    EnsureGraph();
    AcquireSRWLockShared(&GraphLock);
    Entry = FindEntryByContext(packageDependencyContext, nullptr);
    if (!Entry)
        Result = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    else if (Entry->DependencyId)
    {
        *packageDependencyId = CopyText(Entry->DependencyId);
        if (!*packageDependencyId)
            Result = E_OUTOFMEMORY;
    }
    ReleaseSRWLockShared(&GraphLock);
    return Result;
}

namespace
{
    /* The full name this process resolved a package dependency to, or the one it would resolve to */
    HRESULT
    ResolvedFullName(
        _In_ PCWSTR Id,
        _In_ BOOLEAN ResolveNow,
        _Outptr_result_maybenull_ PWSTR *FullName)
    {
        DEPENDENCY_RECORD Record;
        LONG Status;

        if (!Id || !FullName)
            return E_INVALIDARG;
        *FullName = nullptr;

        Status = FindRecord(Id, &Record);
        if (Status != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Status);

        EnsureGraph();
        AcquireSRWLockShared(&GraphLock);
        for (const PROCESS_ENTRY *Entry = GraphHead; Entry; Entry = Entry->Next)
        {
            if (Entry->Dynamic && SameText(Entry->DependencyId, Id))
            {
                *FullName = CopyText(EntryFullName(Entry));
                Status = *FullName ? ERROR_SUCCESS : ERROR_OUTOFMEMORY;
                break;
            }
        }
        ReleaseSRWLockShared(&GraphLock);

        if (Status == ERROR_SUCCESS && !*FullName && ResolveNow)
            Status = ResolveFramework(Record.Family, Record.MinVersion, Record.Architectures, FullName);
        FreeRecord(&Record);
        return HresultFromStatus(Status);
    }
}

extern "C"
HRESULT
WINAPI
GetResolvedPackageFullNameForPackageDependency(
    _In_ PCWSTR packageDependencyId,
    _Outptr_result_maybenull_ PWSTR *packageFullName)
{
    return ResolvedFullName(packageDependencyId, FALSE, packageFullName);
}

extern "C"
HRESULT
WINAPI
GetResolvedPackageFullNameForPackageDependency2(
    _In_ PCWSTR packageDependencyId,
    _Outptr_result_maybenull_ PWSTR *packageFullName)
{
    return ResolvedFullName(packageDependencyId, TRUE, packageFullName);
}

extern "C"
HRESULT
WINAPI
FindPackageDependency(
    _In_ const FindPackageDependencyCriteria *findPackageDependencyCriteria,
    _Out_ UINT32 *packageDependencyIdsCount,
    _Outptr_result_buffer_maybenull_(*packageDependencyIdsCount) PWSTR **packageDependencyIds)
{
    const FindPackageDependencyCriteria *Criteria = findPackageDependencyCriteria;
    PCWSTR Family;
    PWSTR *Ids = nullptr;
    UINT32 Found = 0;
    UINT32 Size = 0;
    WCHAR Key[17];
    ULONG64 User = 0;
    HKEY Store;
    LONG Status;

    if (!Criteria || !packageDependencyIdsCount || !packageDependencyIds)
        return E_INVALIDARG;
    *packageDependencyIdsCount = 0;
    *packageDependencyIds = nullptr;
    if (Criteria->ScopeIsSystem && Criteria->User)
        return E_INVALIDARG;
    Family = (Criteria->PackageFamilyName && Criteria->PackageFamilyName[0]) ? Criteria->PackageFamilyName : nullptr;

    Status = AcStoreOpen(&Store);
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);
    if (Store)
        Status = RecordUser(Store, Criteria->User, Criteria->ScopeIsSystem, FALSE, &User);

    /* A user the store never saw has no package dependencies there */
    UserKey(User, Key);
    for (DWORD Position = 0; Store && Status == ERROR_SUCCESS && (User || Criteria->ScopeIsSystem); Position++)
    {
        DEPENDENCY_RECORD Record;
        ULONG64 Row;

        Status = AcStoreEnum(Store, AC_DEPENDENCY_TABLE, AC_DEPENDENCY_BY_USER, Key, Position, &Row);
        if (Status == ERROR_NO_MORE_ITEMS)
        {
            Status = ERROR_SUCCESS;
            break;
        }
        if (Status != ERROR_SUCCESS || ReadRecord(Store, Row, &Record) != ERROR_SUCCESS)
            continue;

        if ((!Family || SameText(Record.Family, Family)) && RecordIsAlive(&Record))
        {
            if (Found == Size)
            {
                PWSTR *Grown = (PWSTR *)AcAlloc((Size + 8) * sizeof(*Grown));

                if (!Grown)
                {
                    FreeRecord(&Record);
                    Status = ERROR_OUTOFMEMORY;
                    break;
                }
                if (Ids)
                    RtlCopyMemory(Grown, Ids, Found * sizeof(*Grown));
                AcFree(Ids);
                Ids = Grown;
                Size += 8;
            }
            Ids[Found++] = Record.Id;
            Record.Id = nullptr;
        }
        FreeRecord(&Record);
    }
    if (Store)
        RegCloseKey(Store);

    /* Process lifetime dependencies only this process knows about */
    if (Status == ERROR_SUCCESS && !Criteria->ScopeIsSystem && !Criteria->User)
    {
        AcquireSRWLockShared(&RecordLock);
        for (const DEPENDENCY_RECORD *Local = LocalRecords; Local && Status == ERROR_SUCCESS; Local = Local->Next)
        {
            if (Family && !SameText(Local->Family, Family))
                continue;
            if (Local->Options & CreatePackageDependencyOptions_ScopeIsSystem)
                continue;
            if (Found == Size)
            {
                PWSTR *Grown = (PWSTR *)AcAlloc((Size + 8) * sizeof(*Grown));

                if (!Grown)
                {
                    Status = ERROR_OUTOFMEMORY;
                    break;
                }
                if (Ids)
                    RtlCopyMemory(Grown, Ids, Found * sizeof(*Grown));
                AcFree(Ids);
                Ids = Grown;
                Size += 8;
            }
            Ids[Found] = CopyText(Local->Id);
            if (!Ids[Found])
                Status = ERROR_OUTOFMEMORY;
            else
                Found++;
        }
        ReleaseSRWLockShared(&RecordLock);
    }

    if (Status != ERROR_SUCCESS)
    {
        for (UINT32 Index = 0; Index < Found; Index++)
            AcFree(Ids[Index]);
        AcFree(Ids);
        return HRESULT_FROM_WIN32(Status);
    }
    if (!Found)
    {
        AcFree(Ids);
        Ids = nullptr;
    }
    *packageDependencyIdsCount = Found;
    *packageDependencyIds = Ids;
    return S_OK;
}

extern "C"
HRESULT
WINAPI
GetPackageDependencyInformation(
    _In_ PCWSTR packageDependencyId,
    _Outptr_opt_result_maybenull_ PSID *user,
    _Outptr_opt_result_maybenull_ PWSTR *packageFamilyName,
    _Out_opt_ PACKAGE_VERSION *minVersion,
    _Out_opt_ PackageDependencyProcessorArchitectures *packageDependencyProcessorArchitectures,
    _Out_opt_ PackageDependencyLifetimeKind *lifetimeKind,
    _Outptr_opt_result_maybenull_ PWSTR *lifetimeArtifact,
    _Out_opt_ CreatePackageDependencyOptions *options,
    _Out_opt_ FILETIME *lifetimeExpiration)
{
    DEPENDENCY_RECORD Record;
    PSID Sid = nullptr;
    LONG Status;

    if (!packageDependencyId)
        return E_INVALIDARG;
    if (user)
        *user = nullptr;
    if (packageFamilyName)
        *packageFamilyName = nullptr;
    if (lifetimeArtifact)
        *lifetimeArtifact = nullptr;

    Status = FindRecord(packageDependencyId, &Record);
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);

    if (user && Record.User)
    {
        Sid = StoreUserSid(Record.User);
        if (!Sid)
            Status = ERROR_OUTOFMEMORY;
    }
    else if (user && !Record.Row && !(Record.Options & CreatePackageDependencyOptions_ScopeIsSystem))
    {
        /* A dependency only this process knows belongs to its user */
        BYTE Buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
        HANDLE Token;
        DWORD Length;

        if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
        {
            if (GetTokenInformation(Token, TokenUser, Buffer, sizeof(Buffer), &Length))
            {
                PSID Source = ((PTOKEN_USER)Buffer)->User.Sid;

                Sid = AcAlloc(GetLengthSid(Source));
                if (Sid)
                    CopySid(GetLengthSid(Source), Sid, Source);
            }
            CloseHandle(Token);
        }
    }

    if (Status == ERROR_SUCCESS && packageFamilyName)
    {
        *packageFamilyName = Record.Family;
        Record.Family = nullptr;
    }
    if (Status == ERROR_SUCCESS && lifetimeArtifact)
    {
        *lifetimeArtifact = Record.Artifact;
        Record.Artifact = nullptr;
    }
    if (Status != ERROR_SUCCESS)
    {
        AcFree(Sid);
        FreeRecord(&Record);
        return HRESULT_FROM_WIN32(Status);
    }

    if (user)
        *user = Sid;
    if (minVersion)
        minVersion->Version = Record.MinVersion;
    if (packageDependencyProcessorArchitectures)
        *packageDependencyProcessorArchitectures = (PackageDependencyProcessorArchitectures)Record.Architectures;
    if (lifetimeKind)
        *lifetimeKind = (PackageDependencyLifetimeKind)Record.LifetimeKind;
    if (lifetimeExpiration)
    {
        lifetimeExpiration->dwLowDateTime = (DWORD)Record.Expiration;
        lifetimeExpiration->dwHighDateTime = (DWORD)(Record.Expiration >> 32);
    }

    /* Windows hands back no creation options here */
    if (options)
        *options = CreatePackageDependencyOptions_None;
    FreeRecord(&Record);
    return S_OK;
}

extern "C"
HRESULT
WINAPI
GetProcessesUsingPackageDependency(
    _In_ PCWSTR packageDependencyId,
    _In_opt_ PSID user,
    _In_ BOOL scopeIsSystem,
    _Out_ UINT32 *processIdsCount,
    _Outptr_result_buffer_maybenull_(*processIdsCount) DWORD **processIds)
{
    DEPENDENCY_RECORD Record;
    WCHAR Name[17];
    WCHAR Path[64];
    DWORD *Ids = nullptr;
    UINT32 Found = 0;
    DWORD Entries = 0;
    ULONG64 User = 0;
    HKEY Store;
    HKEY Usage;
    LONG Status;

    if (!packageDependencyId || !processIdsCount || !processIds)
        return E_INVALIDARG;
    *processIdsCount = 0;
    *processIds = nullptr;
    if (scopeIsSystem && user)
        return E_INVALIDARG;

    Status = FindRecord(packageDependencyId, &Record);
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);

    /* The criteria must name the owner of the package dependency */
    if (Record.Row)
    {
        Status = AcStoreOpen(&Store);
        if (Status == ERROR_SUCCESS && Store)
        {
            Status = RecordUser(Store, user, scopeIsSystem, FALSE, &User);
            if (Status == ERROR_SUCCESS && User != Record.User)
                Status = ERROR_NOT_FOUND;

            AcStoreFormatId(Record.Row, Name);
            _snwprintf(Path, RTL_NUMBER_OF(Path), L"%ls\\Data\\%ls\\%ls", AC_DEPENDENCY_TABLE, Name, AC_DEPENDENCY_USAGE);
            Path[RTL_NUMBER_OF(Path) - 1] = UNICODE_NULL;
            if (Status == ERROR_SUCCESS && RegOpenKeyExW(Store, Path, 0, KEY_READ, &Usage) == ERROR_SUCCESS)
            {
                if (RegQueryInfoKeyW(Usage, nullptr, nullptr, nullptr, &Entries, nullptr, nullptr, nullptr, nullptr,
                                     nullptr, nullptr, nullptr) == ERROR_SUCCESS && Entries)
                {
                    Ids = (DWORD *)AcAlloc(Entries * sizeof(*Ids));
                    if (!Ids)
                        Status = ERROR_OUTOFMEMORY;
                }
                for (DWORD Position = 0; Ids && Position < Entries; Position++)
                {
                    WCHAR Pid[17];
                    DWORD Length = RTL_NUMBER_OF(Pid);
                    UINT64 Time = 0;
                    HKEY Process;
                    DWORD ProcessId;

                    if (RegEnumKeyExW(Usage, Position, Pid, &Length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
                        break;
                    ProcessId = wcstoul(Pid, nullptr, 16);
                    if (RegOpenKeyExW(Usage, Pid, 0, KEY_READ, &Process) == ERROR_SUCCESS)
                    {
                        (VOID)AcStoreReadQword(Process, L"ProcessCreationTime", &Time);
                        RegCloseKey(Process);
                    }
                    if (Time && ProcessCreationTime(ProcessId) == Time)
                        Ids[Found++] = ProcessId;
                }
                RegCloseKey(Usage);
            }
        }
        if (Store)
            RegCloseKey(Store);
    }
    else if (ProcessUsesId(packageDependencyId))
    {
        Ids = (DWORD *)AcAlloc(sizeof(*Ids));
        if (!Ids)
            Status = ERROR_OUTOFMEMORY;
        else
            Ids[Found++] = GetCurrentProcessId();
    }
    FreeRecord(&Record);

    if (Status != ERROR_SUCCESS || !Found)
    {
        AcFree(Ids);
        return HresultFromStatus(Status);
    }
    *processIdsCount = Found;
    *processIds = Ids;
    return S_OK;
}

extern "C"
HRESULT
WINAPI
AddPackageNameAliasesByPackageDependency(
    _In_ PACKAGEDEPENDENCY_CONTEXT packageDependencyContext,
    _In_ UINT32 count,
    _In_reads_(count) PCWSTR *packageNameAliases)
{
    PROCESS_ENTRY *Entry;
    LONG Status;

    if (!packageDependencyContext || !count || !packageNameAliases)
        return E_INVALIDARG;

    EnsureGraph();
    AcquireSRWLockExclusive(&GraphLock);
    Entry = FindEntryByContext(packageDependencyContext, nullptr);
    Status = Entry ? AddAliases(Entry, count, packageNameAliases) : ERROR_NOT_FOUND;
    ReleaseSRWLockExclusive(&GraphLock);
    return HresultFromStatus(Status);
}

extern "C"
HRESULT
WINAPI
AddPackageNameAliasesByPackageFullName(
    _In_ PCWSTR packageFullName,
    _In_ UINT32 count,
    _In_reads_(count) PCWSTR *packageNameAliases)
{
    LONG Status = ERROR_NOT_FOUND;

    if (!packageFullName || !packageFullName[0] || !count || !packageNameAliases)
        return E_INVALIDARG;

    EnsureGraph();
    AcquireSRWLockExclusive(&GraphLock);
    for (PROCESS_ENTRY *Entry = GraphHead; Entry; Entry = Entry->Next)
    {
        if (SameText(EntryFullName(Entry), packageFullName))
        {
            Status = AddAliases(Entry, count, packageNameAliases);
            break;
        }
    }
    ReleaseSRWLockExclusive(&GraphLock);
    return HresultFromStatus(Status);
}

extern "C"
HRESULT
WINAPI
GetPackageNameAliasesByPackageFullName(
    _In_ PCWSTR packageFullName,
    _Outptr_result_maybenull_ PWSTR *packageNameAliases,
    _Out_opt_ UINT32 *count)
{
    HRESULT Result = S_OK;

    if (!packageFullName || !packageNameAliases)
        return E_INVALIDARG;
    *packageNameAliases = nullptr;
    if (count)
        *count = 0;

    /* The aliases come back as one multi string, a missing package is no aliases */
    EnsureGraph();
    AcquireSRWLockShared(&GraphLock);
    for (const PROCESS_ENTRY *Entry = GraphHead; Entry; Entry = Entry->Next)
    {
        if (!SameText(EntryFullName(Entry), packageFullName))
            continue;
        if (Entry->AliasChars)
        {
            PWSTR Copy = (PWSTR)AcAlloc((Entry->AliasChars + 1) * sizeof(WCHAR));

            if (Copy)
            {
                RtlCopyMemory(Copy, Entry->Aliases, (Entry->AliasChars + 1) * sizeof(WCHAR));
                *packageNameAliases = Copy;
                if (count)
                    *count = Entry->AliasCount;
            }
            else
            {
                Result = E_OUTOFMEMORY;
            }
        }
        break;
    }
    ReleaseSRWLockShared(&GraphLock);
    return Result;
}

extern "C"
HRESULT
WINAPI
AddDependencyToProcessPackageGraph(
    _In_ PCWSTR packageFamilyName,
    _In_opt_ PCWSTR packageNameAlias,
    _In_ INT32 rank,
    _In_ UINT32 options)
{
    PACKAGEDEPENDENCY_CONTEXT Context;
    PWSTR Resolved = nullptr;
    ULONG64 FamilyId = 0;
    HKEY Store;
    LONG Status;

    if (!packageFamilyName)
        return E_INVALIDARG;

    /* An unknown family is not found, a family without a usable framework is no package */
    Status = AcStoreOpen(&Store);
    if (Status == ERROR_SUCCESS && Store)
    {
        Status = AcStoreFind(Store, L"PackageFamily", L"PackageFamilyName", packageFamilyName, &FamilyId);
        RegCloseKey(Store);
    }
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);
    if (!FamilyId)
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);

    Status = ResolveFramework(packageFamilyName, 0, ArchitectureBit(
#if defined(_M_AMD64)
                              PROCESSOR_ARCHITECTURE_AMD64
#elif defined(_M_ARM64)
                              PROCESSOR_ARCHITECTURE_ARM64
#elif defined(_M_ARM)
                              PROCESSOR_ARCHITECTURE_ARM
#else
                              PROCESSOR_ARCHITECTURE_INTEL
#endif
                              ), &Resolved);
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);
    if (!Resolved)
        return HRESULT_FROM_WIN32(APPMODEL_ERROR_NO_PACKAGE);

    Status = AddResolvedPackage(Resolved, rank, options != 0, (options & 1) != 0, nullptr, packageNameAlias, &Context);
    AcFree(Resolved);
    return HresultFromStatus(Status);
}

namespace
{
    /* Conditional ACE tokens, MS-DTYP 2.4.4.17.4 */
    const BYTE CondUnicodeString = 0x10;
    const BYTE CondLocalAttribute = 0xF8;
    const BYTE CondContains = 0x86;

    BOOLEAN
    ReadCondString(
        _In_reads_bytes_(Size) const BYTE *Data,
        _In_ ULONG Size,
        _Inout_ PULONG Offset,
        _Out_ PCWCH *Text,
        _Out_ PULONG Length)
    {
        ULONG Bytes;

        if (Size - *Offset < sizeof(ULONG))
            return FALSE;
        RtlCopyMemory(&Bytes, Data + *Offset, sizeof(Bytes));
        *Offset += sizeof(ULONG);
        if ((Bytes & 1) || Bytes > Size - *Offset)
            return FALSE;
        *Text = (PCWCH)(Data + *Offset);
        *Length = Bytes / sizeof(WCHAR);
        *Offset += Bytes;
        return TRUE;
    }

    /* Skips one token of a conditional expression; FALSE when it is malformed */
    BOOLEAN
    SkipCondToken(
        _In_reads_bytes_(Size) const BYTE *Data,
        _In_ ULONG Size,
        _Inout_ PULONG Offset)
    {
        BYTE Token = Data[(*Offset)++];
        ULONG Bytes;

        if (Token >= 0x01 && Token <= 0x04)
        {
            /* Eight byte value, sign and base */
            if (Size - *Offset < 10)
                return FALSE;
            *Offset += 10;
            return TRUE;
        }
        if (Token == 0x10 || Token == 0x18 || Token == 0x50 || Token == 0x51 || Token >= 0xF8)
        {
            if (Size - *Offset < sizeof(ULONG))
                return FALSE;
            RtlCopyMemory(&Bytes, Data + *Offset, sizeof(Bytes));
            *Offset += sizeof(ULONG);
            if (Bytes > Size - *Offset)
                return FALSE;
            *Offset += Bytes;
        }
        return TRUE;
    }

    /*
     * The family named by the first WIN://SYSAPPID Contains "<family>" clause of a callback ACE
     * condition, null when it has none.
     */
    HRESULT
    FamilyFromCondition(
        _In_reads_bytes_(Size) const BYTE *Data,
        _In_ ULONG Size,
        _Outptr_result_maybenull_ PWSTR *Family)
    {
        static const WCHAR Attribute[] = L"WIN://SYSAPPID";
        ULONG Offset = 4;

        *Family = nullptr;
        if (Size < 4 || RtlCompareMemory(Data, "artx", 4) != 4)
            return S_OK;

        while (Offset < Size)
        {
            ULONG Start = Offset;
            PCWCH Name;
            PCWCH Value;
            ULONG NameLength;
            ULONG ValueLength;

            if (Data[Offset] == CondLocalAttribute)
            {
                Offset++;
                if (!ReadCondString(Data, Size, &Offset, &Name, &NameLength))
                    return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
                if (NameLength == RTL_NUMBER_OF(Attribute) - 1 &&
                    !_wcsnicmp(Name, Attribute, NameLength) &&
                    Offset < Size && Data[Offset] == CondUnicodeString)
                {
                    ULONG Next = Offset + 1;

                    if (ReadCondString(Data, Size, &Next, &Value, &ValueLength) &&
                        Next < Size && Data[Next] == CondContains)
                    {
                        *Family = (PWSTR)LocalAlloc(LMEM_FIXED, (ValueLength + 1) * sizeof(WCHAR));
                        if (!*Family)
                            return E_OUTOFMEMORY;
                        RtlCopyMemory(*Family, Value, ValueLength * sizeof(WCHAR));
                        (*Family)[ValueLength] = UNICODE_NULL;
                        return S_OK;
                    }
                }
                continue;
            }

            Offset = Start;
            if (!SkipCondToken(Data, Size, &Offset))
                return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
        }
        return S_OK;
    }

    /* The parent folder of a path the way PathCchRemoveFileSpec cuts it, keeping the root */
    VOID
    RemoveLastElement(
        _Inout_ PWSTR Path)
    {
        PWSTR Root = Path;
        PWSTR Last;

        if (!wcsncmp(Root, L"\\\\?\\", 4))
            Root += 4;
        if (!_wcsnicmp(Root, L"UNC\\", 4))
        {
            Root = wcschr(Root + 4, L'\\');
            Root = Root ? wcschr(Root + 1, L'\\') : nullptr;
            if (!Root)
                return;
        }
        else
        {
            Root = wcschr(Root, L'\\');
            if (!Root)
                return;
        }

        Last = wcsrchr(Path, L'\\');
        if (!Last || Last <= Root)
            Root[1] = UNICODE_NULL;
        else
            *Last = UNICODE_NULL;
    }

    HRESULT
    FamilyFromPath(
        _In_ PCWSTR Path,
        _In_ UINT32 Length,
        _Out_writes_(Length) PWSTR Family,
        _In_ BOOLEAN IsFolder)
    {
        PSECURITY_DESCRIPTOR Descriptor = nullptr;
        PWSTR *Found = nullptr;
        PWSTR Target;
        ULONG Matches = 0;
        PACL Dacl = nullptr;
        HRESULT Result = S_OK;
        DWORD Status;

        if (IsFolder)
        {
            Target = (PWSTR)LocalAlloc(LMEM_FIXED, (TextLength(Path) + 1) * sizeof(WCHAR));
            if (!Target)
                return E_OUTOFMEMORY;
            RtlCopyMemory(Target, Path, (TextLength(Path) + 1) * sizeof(WCHAR));
        }
        else
        {
            HANDLE File;
            DWORD Chars;

            File = CreateFileW(Path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (File == INVALID_HANDLE_VALUE)
                return HRESULT_FROM_WIN32(GetLastError());

            /* The final path with its volume GUID, like Windows asks for it */
            Target = nullptr;
            Chars = MAX_PATH;
            for (;;)
            {
                DWORD Used;

                Target = (PWSTR)LocalAlloc(LMEM_FIXED, Chars * sizeof(WCHAR));
                if (!Target)
                {
                    Result = E_OUTOFMEMORY;
                    break;
                }
                Used = GetFinalPathNameByHandleW(File, Target, Chars, FILE_NAME_NORMALIZED | VOLUME_NAME_GUID);
                if (!Used)
                    Used = GetFinalPathNameByHandleW(File, Target, Chars, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
                if (!Used)
                {
                    Result = HRESULT_FROM_WIN32(GetLastError());
                    break;
                }
                if (Used < Chars)
                    break;
                LocalFree(Target);
                Target = nullptr;
                Chars = Used + 1;
            }
            CloseHandle(File);
            if (FAILED(Result))
            {
                if (Target)
                    LocalFree(Target);
                return Result;
            }
        }

        Status = GetNamedSecurityInfoW(Target, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &Dacl,
                                       nullptr, &Descriptor);
        if (Status != ERROR_SUCCESS)
        {
            LocalFree(Target);
            return HRESULT_FROM_WIN32(Status);
        }
        if (!Dacl)
        {
            LocalFree(Descriptor);
            LocalFree(Target);
            return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        }

        /* Packaged files grant BUILTIN\Users read and execute when the caller runs as that family */
        if (Dacl->AceCount)
        {
            Found = (PWSTR *)LocalAlloc(LPTR, Dacl->AceCount * sizeof(*Found));
            if (!Found)
                Result = E_OUTOFMEMORY;
        }
        for (DWORD Index = 0; SUCCEEDED(Result) && Index < Dacl->AceCount; Index++)
        {
            const ACCESS_ALLOWED_CALLBACK_ACE *Ace;
            PVOID Entry;
            PSID Sid;
            ULONG SidLength;
            PWSTR Name;

            if (!GetAce(Dacl, Index, &Entry))
            {
                Result = HRESULT_FROM_WIN32(GetLastError());
                break;
            }
            Ace = (const ACCESS_ALLOWED_CALLBACK_ACE *)Entry;
            if (Ace->Header.AceType != ACCESS_ALLOWED_CALLBACK_ACE_TYPE)
                continue;
            Sid = (PSID)&Ace->SidStart;
            if (!IsWellKnownSid(Sid, WinBuiltinUsersSid) || (Ace->Mask & AC_PACKAGE_FILE_ACCESS) != AC_PACKAGE_FILE_ACCESS)
                continue;

            SidLength = GetLengthSid(Sid);
            if (Ace->Header.AceSize < FIELD_OFFSET(ACCESS_ALLOWED_CALLBACK_ACE, SidStart) + SidLength)
                continue;
            Result = FamilyFromCondition((const BYTE *)Sid + SidLength,
                                         Ace->Header.AceSize - FIELD_OFFSET(ACCESS_ALLOWED_CALLBACK_ACE, SidStart) - SidLength,
                                         &Name);
            if (SUCCEEDED(Result) && Name)
                Found[Matches++] = Name;
        }
        LocalFree(Descriptor);

        if (SUCCEEDED(Result))
        {
            if (!Matches)
            {
                Result = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            }
            else if (Matches == 1)
            {
                Result = (Length && Length <= 0x7FFFFFFF) ? S_OK : E_INVALIDARG;
                if (SUCCEEDED(Result))
                {
                    UINT32 Copied = 0;

                    while (Copied + 1 < Length && Found[0][Copied])
                    {
                        Family[Copied] = Found[0][Copied];
                        Copied++;
                    }
                    if (Found[0][Copied])
                        Result = HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
                    Family[Copied] = UNICODE_NULL;
                }
                else if (Length)
                {
                    Family[0] = UNICODE_NULL;
                }
            }
            else if (IsFolder)
            {
                /* A folder shared by several families names none of them */
                Result = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            }
            else
            {
                /* A file listing several families defers to its folder */
                RemoveLastElement(Target);
                Result = FamilyFromPath(Target, Length, Family, TRUE);
            }
        }

        for (ULONG Index = 0; Index < Matches; Index++)
            LocalFree(Found[Index]);
        if (Found)
            LocalFree(Found);
        LocalFree(Target);
        return Result;
    }
}

extern "C"
HRESULT
WINAPI
GetPackageFamilyNameFromFilePath(
    _In_ PCWSTR filePath,
    _In_ UINT32 packageFamilyNameLength,
    _Out_writes_(packageFamilyNameLength) PWSTR packageFamilyName)
{
    if (!filePath)
        return E_INVALIDARG;
    return FamilyFromPath(filePath, packageFamilyNameLength, packageFamilyName, FALSE);
}

extern "C"
HRESULT
WINAPI
GetStagedPackageOrigin2(
    _In_ PCWSTR packageFullName,
    _Out_ PackageOrigin2 *origin)
{
    AC_PACKAGE_ROW Package;
    ULONG64 Id = 0;
    HKEY Store;
    LONG Status;

    if (!packageFullName || !origin)
        return E_INVALIDARG;

    Status = AcStoreOpen(&Store);
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);
    if (Store)
        Status = AcStoreFind(Store, L"Package", L"PackageFullName", packageFullName, &Id);
    if (Status == ERROR_SUCCESS && !Id)
        Status = ERROR_APP_DATA_NOT_FOUND;
    if (Status == ERROR_SUCCESS)
        Status = AcStoreReadPackage(Store, Id, &Package);
    if (Store)
        RegCloseKey(Store);
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);

    *origin = (PackageOrigin2)Package.Origin;
    AcStoreFreePackage(&Package);
    return S_OK;
}

extern "C"
LONG
WINAPI
GetStagedPackageOrigin(
    _In_ PCWSTR packageFullName,
    _Out_ PackageOrigin *origin)
{
    PackageOrigin2 Origin = PackageOrigin2_Unknown;
    HRESULT Result;

    Result = GetStagedPackageOrigin2(packageFullName, &Origin);
    if (FAILED(Result))
        return AC_WIN32_FROM_HRESULT(Result);

    /* The older enumeration has no signed SBOM origin */
    *origin = (Origin == PackageOrigin2_SignedSBOM) ? PackageOrigin_Unknown : (PackageOrigin)Origin;
    return ERROR_SUCCESS;
}

extern "C"
BOOL
WINAPI
IsPackageFeatureSupported(
    _In_ AppModelPackageFeature feature)
{
    return feature == AppModelPackageFeature_SignedSBOM;
}

extern "C"
HRESULT
WINAPI
CheckIsMSIXPackage(
    _In_ PCWSTR packageFullName,
    _Out_ BOOL *isMSIXPackage)
{
    AC_PACKAGE_ROW Package;
    ULONG64 Id = 0;
    HKEY Store;
    LONG Status;

    if (!packageFullName || !isMSIXPackage)
        return E_INVALIDARG;

    Status = AcStoreOpen(&Store);
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);
    if (Store)
        Status = AcStoreFind(Store, L"Package", L"PackageFullName", packageFullName, &Id);

    /* An unknown package is simply not an MSIX one */
    *isMSIXPackage = FALSE;
    if (Status == ERROR_SUCCESS && Id)
    {
        Status = AcStoreReadPackage(Store, Id, &Package);
        if (Status == ERROR_SUCCESS)
        {
            *isMSIXPackage = (Package.Flags2 & AC_FLAG2_MSIX) != 0;
            AcStoreFreePackage(&Package);
        }
    }
    if (Store)
        RegCloseKey(Store);
    return HresultFromStatus(Status);
}

extern "C"
HRESULT
WINAPI
CouldMultiUserAppsBehaviorBePossibleForPackage(
    _In_ PCWSTR packageFullName,
    _Out_ BOOL *possible)
{
    if (!packageFullName || !possible)
        return E_INVALIDARG;

    /* Multi user applications need a multi session SKU, which this system is not */
    *possible = FALSE;
    return S_OK;
}

extern "C"
HRESULT
WINAPI
PackageIsEffectiveSupportedUsersMultiple(
    _In_ PCWSTR packageFullName,
    _Out_ BOOL *isMultiple)
{
    BOOL Possible = FALSE;
    HRESULT Result;

    if (!packageFullName || !isMultiple)
        return E_INVALIDARG;
    Result = CouldMultiUserAppsBehaviorBePossibleForPackage(packageFullName, &Possible);
    if (FAILED(Result))
        return Result;
    *isMultiple = FALSE;
    return S_OK;
}

extern "C"
HRESULT
WINAPI
PublisherFromPackageFullName(
    _In_ PCWSTR packageFullName,
    _Inout_ UINT32 *publisherLength,
    _Out_writes_opt_(*publisherLength) PWSTR publisher)
{
    AC_PACKAGE_ROW Package;
    PWSTR Publisher = nullptr;
    ULONG64 Id = 0;
    UINT32 Needed;
    HKEY Store;
    LONG Status;

    if (!packageFullName || !publisherLength)
        return E_INVALIDARG;

    Status = AcStoreOpen(&Store);
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);
    if (Store)
        Status = AcStoreFind(Store, L"Package", L"PackageFullName", packageFullName, &Id);
    if (Status == ERROR_SUCCESS && !Id)
        Status = ERROR_NOT_FOUND;
    if (Status == ERROR_SUCCESS)
    {
        Status = AcStoreReadPackage(Store, Id, &Package);
        if (Status == ERROR_SUCCESS)
        {
            Status = AcStoreReadPublisher(Store, Package.Family, &Publisher);
            AcStoreFreePackage(&Package);
        }
        if (Status == ERROR_FILE_NOT_FOUND || (Status == ERROR_SUCCESS && !Publisher))
            Status = ERROR_NOT_FOUND;
    }
    if (Store)
        RegCloseKey(Store);
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);

    Needed = TextLength(Publisher) + 1;
    if (*publisherLength < Needed)
    {
        *publisherLength = Needed;
        AcFree(Publisher);
        return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
    }
    if (!publisher)
    {
        AcFree(Publisher);
        return E_INVALIDARG;
    }
    RtlCopyMemory(publisher, Publisher, Needed * sizeof(WCHAR));
    *publisherLength = Needed;
    AcFree(Publisher);
    return S_OK;
}

extern "C"
HRESULT
WINAPI
MsixIsSystemPackageByAppUserModelId(
    _In_opt_ HANDLE token,
    _In_ PCWSTR applicationUserModelId,
    _Out_ BOOL *isSystem)
{
    UNREFERENCED_PARAMETER(token);
    UNREFERENCED_PARAMETER(applicationUserModelId);
    UNREFERENCED_PARAMETER(isSystem);

    /* Windows answers this one with E_NOTIMPL and leaves the output alone */
    return E_NOTIMPL;
}

extern "C"
HRESULT
WINAPI
MsixIsSystemPackageByPackageFullName(
    _In_ PCWSTR packageFullName,
    _Out_ BOOL *isSystem)
{
    /* Families that are inbox but not system, and the other way around */
    static const PCWSTR SystemFamilies[] = { L"Microsoft.GetHelp_8wekyb3d8bbwe" };
    static const PCWSTR NotSystemFamilies[] = { L"Microsoft.WindowsCamera_8wekyb3d8bbwe" };
    WCHAR Family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1];
    UINT32 Length = RTL_NUMBER_OF(Family);
    AC_PACKAGE_ROW Package;
    ULONG64 Id = 0;
    HKEY Store;
    LONG Status;

    if (!isSystem)
        return E_INVALIDARG;
    *isSystem = FALSE;
    if (!packageFullName)
        return E_INVALIDARG;

    Status = PackageFamilyNameFromFullName(packageFullName, &Length, Family);
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);
    for (ULONG Index = 0; Index < RTL_NUMBER_OF(SystemFamilies); Index++)
    {
        if (SameText(Family, SystemFamilies[Index]))
        {
            *isSystem = TRUE;
            return S_OK;
        }
    }
    for (ULONG Index = 0; Index < RTL_NUMBER_OF(NotSystemFamilies); Index++)
    {
        if (SameText(Family, NotSystemFamilies[Index]))
            return S_OK;
    }

    /* Anything else is a system package when it came with the system */
    Status = AcStoreOpen(&Store);
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);
    if (Store)
        Status = AcStoreFind(Store, L"Package", L"PackageFullName", packageFullName, &Id);
    if (Status == ERROR_SUCCESS && !Id)
        Status = ERROR_APP_DATA_NOT_FOUND;
    if (Status == ERROR_SUCCESS)
        Status = AcStoreReadPackage(Store, Id, &Package);
    if (Store)
        RegCloseKey(Store);
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);

    *isSystem = (Package.Origin == PackageOrigin_Inbox);
    AcStoreFreePackage(&Package);
    return S_OK;
}

extern "C"
HRESULT
WINAPI
PackagePublisherAddUserIfNecessary(
    _In_ PCWSTR publisher,
    _In_opt_ PSID userSid,
    _Outptr_result_maybenull_ PWSTR *publisherWithUser)
{
    static const WCHAR UserOid[] = L"OID.0.9.2342.19200300.100.1.1";
    static const WCHAR UnsignedOid[] = L"OID.2.25.311729368913984317654407730594956997722=1";
    BYTE Buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    WCHAR Prefix[MAX_PATH] = { 0 };
    PWSTR SidText = nullptr;
    PCWSTR Marker;
    UINT32 Kind = 0;
    HRESULT Result = S_OK;
    SIZE_T Chars;
    LONG Status;

    *publisherWithUser = nullptr;
    Status = VerifyPackagePublisher(publisher, &Kind);
    if (Status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Status);

    /* Only publishers of unsigned packages carry the user they were registered for */
    if (Kind != 2)
        return S_OK;

    if (!userSid)
    {
        HANDLE Token;
        DWORD Length;

        if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &Token) &&
            !OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
        {
            return HRESULT_FROM_WIN32(GetLastError());
        }
        if (!GetTokenInformation(Token, TokenUser, Buffer, sizeof(Buffer), &Length))
            Result = HRESULT_FROM_WIN32(GetLastError());
        CloseHandle(Token);
        if (FAILED(Result))
            return Result;
        userSid = ((PTOKEN_USER)Buffer)->User.Sid;
    }
    if (!ConvertSidToStringSidW(userSid, &SidText))
        return HRESULT_FROM_WIN32(GetLastError());

    /* A publisher that already names a user must name this one */
    Marker = wcsstr(publisher, UserOid);
    if (Marker)
    {
        Marker += RTL_NUMBER_OF(UserOid);
        if (_wcsnicmp(Marker, SidText, wcslen(SidText)))
            Result = E_ACCESSDENIED;
        LocalFree(SidText);
        return Result;
    }

    Marker = wcsstr(publisher, UnsignedOid);
    Chars = (SIZE_T)(Marker - publisher);
    if (Chars >= RTL_NUMBER_OF(Prefix))
    {
        RtlCopyMemory(Prefix, publisher, (RTL_NUMBER_OF(Prefix) - 1) * sizeof(WCHAR));
        LocalFree(SidText);
        return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
    }
    RtlCopyMemory(Prefix, publisher, Chars * sizeof(WCHAR));
    Prefix[Chars] = UNICODE_NULL;

    Chars = wcslen(Prefix) + RTL_NUMBER_OF(UserOid) + wcslen(SidText) + 2 + wcslen(Marker) + 1;
    *publisherWithUser = (PWSTR)LocalAlloc(LMEM_FIXED, Chars * sizeof(WCHAR));
    if (!*publisherWithUser)
    {
        LocalFree(SidText);
        return E_OUTOFMEMORY;
    }
    _snwprintf(*publisherWithUser, Chars, L"%ls%ls=%ls, %ls", Prefix, UserOid, SidText, Marker);
    (*publisherWithUser)[Chars - 1] = UNICODE_NULL;
    LocalFree(SidText);
    return S_OK;
}

extern "C"
LONG
WINAPI
GetPackageInstallTime(
    _In_ PCWSTR packageFullName,
    _Out_ UINT64 *installTime)
{
    WCHAR Family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1];
    UINT32 Length = RTL_NUMBER_OF(Family);
    WCHAR Path[320];
    UINT64 Time;
    DWORD Size = sizeof(Time);
    DWORD Type;
    HKEY User;
    HKEY Key;
    LONG Status;

    if (!packageFullName || !installTime)
        return ERROR_INVALID_PARAMETER;
    Status = PackageFamilyNameFromFullName(packageFullName, &Length, Family);
    if (Status != ERROR_SUCCESS)
        return Status;

    /* The per user repository of Windows 10 1607 keeps the install time of every package */
    _snwprintf(Path, RTL_NUMBER_OF(Path),
               L"Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppModel\\Repository\\Families\\%ls\\%ls",
               Family, packageFullName);
    Path[RTL_NUMBER_OF(Path) - 1] = UNICODE_NULL;

    Status = RegOpenCurrentUser(KEY_READ, &User);
    if (Status != ERROR_SUCCESS)
        return Status;
    Status = RegOpenKeyExW(User, Path, 0, KEY_READ, &Key);
    RegCloseKey(User);
    if (Status != ERROR_SUCCESS)
        return Status;
    Status = RegQueryValueExW(Key, L"InstallTime", nullptr, &Type, (LPBYTE)&Time, &Size);
    RegCloseKey(Key);
    if (Status != ERROR_SUCCESS)
        return Status;
    if (Type != REG_QWORD)
        return APPMODEL_ERROR_PACKAGE_RUNTIME_CORRUPT;
    *installTime = Time;
    return ERROR_SUCCESS;
}
