/*
 * PROJECT:     ReactOS AppModel Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Package paths, package graphs and package lookups from the package store
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "appcore.hpp"
#include <wchar.h>

/* The dependency kinds of DependencyGraph\Data\<id>\DependencyType */
#define AC_DEPENDENCY_FRAMEWORK 1
#define AC_DEPENDENCY_LAST      8

#define AC_GRAPH_CLASSES (PACKAGE_FILTER_HEAD | PACKAGE_FILTER_DIRECT | PACKAGE_FILTER_RESOURCE | PACKAGE_FILTER_BUNDLE | \
                          PACKAGE_FILTER_OPTIONAL | PACKAGE_FILTER_IS_IN_RELATED_SET | PACKAGE_FILTER_HOSTRUNTIME)

namespace
{
    struct DEPENDENCY
    {
        DWORD Order;
        DWORD Type;
        ULONG64 Supplier;
    };

    ULONG
    TextLength(
        _In_opt_ PCWSTR Text)
    {
        return Text ? (ULONG)wcslen(Text) : 0;
    }

    /* PACKAGE_PROPERTY_* bits of a package type */
    UINT32
    TypeProperties(
        _In_ DWORD Type)
    {
        switch (Type)
        {
            case AC_TYPE_FRAMEWORK:
                return PACKAGE_PROPERTY_FRAMEWORK;
            case AC_TYPE_RESOURCE:
                return PACKAGE_PROPERTY_RESOURCE;
            case AC_TYPE_BUNDLE:
                return PACKAGE_PROPERTY_BUNDLE;
            case AC_TYPE_OPTIONAL:
                return PACKAGE_PROPERTY_OPTIONAL;
            default:
                return 0;
        }
    }

    /* The PACKAGE_FILTER_* class that selects a node with these properties */
    UINT32
    NodeClass(
        _In_ UINT32 Flags)
    {
        if (Flags & PACKAGE_PROPERTY_FRAMEWORK)
            return PACKAGE_FILTER_DIRECT;
        if (Flags & PACKAGE_PROPERTY_RESOURCE)
            return PACKAGE_FILTER_RESOURCE;
        if (Flags & PACKAGE_PROPERTY_BUNDLE)
            return PACKAGE_FILTER_BUNDLE;
        if (Flags & PACKAGE_PROPERTY_OPTIONAL)
            return PACKAGE_FILTER_OPTIONAL;
        return PACKAGE_FILTER_HEAD;
    }

    VOID
    FreeNode(
        _Inout_ AC_GRAPH_NODE *Node)
    {
        AcFree(Node->FullName);
        AcFree(Node->Publisher);
        AcFree(Node->InstalledLocation);
        AcFree(Node->MutableLink);
        RtlZeroMemory(Node, sizeof(*Node));
    }

    VOID
    FreeGraph(
        _In_opt_ AC_PACKAGE_GRAPH *Graph)
    {
        if (!Graph)
            return;
        for (ULONG Index = 0; Index < Graph->NodeCount; Index++)
            FreeNode(&Graph->Nodes[Index]);
        for (ULONG Index = 0; Index < Graph->ApplicationCount; Index++)
            AcFree(Graph->Applications[Index]);
        AcFree(Graph->Nodes);
        AcFree(Graph->Applications);
        AcFree(Graph);
    }

    /* Looks a full name up; an unknown name is ERROR_NOT_FOUND, a malformed one ERROR_INVALID_PARAMETER */
    LONG
    FindPackage(
        _In_ HKEY Store,
        _In_ PCWSTR FullName,
        _Out_ PULONG64 Id)
    {
        LONG Status = AcStoreFind(Store, L"Package", L"PackageFullName", FullName, Id);

        if (Status != ERROR_SUCCESS || *Id)
            return Status;
        return (VerifyPackageFullName(FullName) == ERROR_SUCCESS) ? ERROR_NOT_FOUND : ERROR_INVALID_PARAMETER;
    }

    LONG
    LoadNode(
        _In_ HKEY Store,
        _In_ const AC_PACKAGE_ROW *Package,
        _In_ UINT32 Placement,
        _Out_ AC_GRAPH_NODE *Node)
    {
        LONG Status;

        RtlZeroMemory(Node, sizeof(*Node));
        if (!Package->FullName)
            return APPMODEL_ERROR_PACKAGE_IDENTITY_CORRUPT;
        Node->StoreId = Package->Id;

        Node->FullName = AcDuplicateString(Package->FullName, TextLength(Package->FullName));
        if (Package->InstalledLocation)
            Node->InstalledLocation = AcDuplicateString(Package->InstalledLocation, TextLength(Package->InstalledLocation));
        if (Package->MutableLink)
            Node->MutableLink = AcDuplicateString(Package->MutableLink, TextLength(Package->MutableLink));
        if (!Node->FullName ||
            (Package->InstalledLocation && !Node->InstalledLocation) ||
            (Package->MutableLink && !Node->MutableLink))
        {
            FreeNode(Node);
            return ERROR_OUTOFMEMORY;
        }

        if (AcParseFullName(Node->FullName, &Node->Parts) != ERROR_SUCCESS)
        {
            FreeNode(Node);
            return APPMODEL_ERROR_PACKAGE_IDENTITY_CORRUPT;
        }
        Node->Architecture = Node->Parts.Architecture;
        Node->Version = Node->Parts.Version;

        Status = AcStoreReadPublisher(Store, Package->Family, &Node->Publisher);
        if (Status != ERROR_SUCCESS)
        {
            FreeNode(Node);
            return Status;
        }

        Node->Flags = TypeProperties(Package->Type) | Placement;
        if (Package->Flags & AC_FLAG_DEVELOPMENT)
            Node->Flags |= PACKAGE_PROPERTY_DEVELOPMENT_MODE;
        Node->Class = NodeClass(Node->Flags);
        return ERROR_SUCCESS;
    }

    LONG
    LoadNodeById(
        _In_ HKEY Store,
        _In_ ULONG64 Id,
        _In_ UINT32 Placement,
        _Out_ AC_GRAPH_NODE *Node)
    {
        AC_PACKAGE_ROW Package;
        LONG Status;

        Status = AcStoreReadPackage(Store, Id, &Package);
        if (Status != ERROR_SUCCESS)
            return Status;
        Status = LoadNode(Store, &Package, Placement, Node);
        AcStoreFreePackage(&Package);
        return Status;
    }

    VOID
    FormatKey(
        _Out_writes_(Size) PWSTR Key,
        _In_ SIZE_T Size,
        _In_ ULONG64 First,
        _In_ ULONG64 Second,
        _In_ ULONG Third)
    {
        if (Third)
            _snwprintf(Key, Size, L"%I64x^%I64x^%lx", First, Second, Third);
        else
            _snwprintf(Key, Size, L"%I64x^%I64x", First, Second);
        Key[Size - 1] = UNICODE_NULL;
    }

    /* Supplier packages of a package for one user, in the order the store ranks them */
    LONG
    ReadDependencies(
        _In_ HKEY Store,
        _In_ ULONG64 User,
        _In_ ULONG64 Package,
        _Outptr_result_buffer_maybenull_(*Count) DEPENDENCY **Dependencies,
        _Out_ PULONG Count)
    {
        DEPENDENCY *List = nullptr;
        ULONG Used = 0;
        ULONG Size = 0;

        *Dependencies = nullptr;
        *Count = 0;
        for (DWORD Type = AC_DEPENDENCY_FRAMEWORK; Type <= AC_DEPENDENCY_LAST; Type++)
        {
            WCHAR Key[64];

            FormatKey(Key, RTL_NUMBER_OF(Key), User, Package, Type);
            for (DWORD Position = 0;; Position++)
            {
                ULONG64 Id;
                HKEY Row;
                LONG Status = AcStoreEnum(Store, L"DependencyGraph", L"UserAndDependentPackageAndDependencyType", Key, Position, &Id);

                if (Status == ERROR_NO_MORE_ITEMS)
                    break;
                if (Status != ERROR_SUCCESS)
                {
                    AcFree(List);
                    return Status;
                }
                if (AcStoreOpenRow(Store, L"DependencyGraph", Id, &Row) != ERROR_SUCCESS)
                    continue;

                if (Used == Size)
                {
                    DEPENDENCY *Grown = (DEPENDENCY *)AcAlloc((Size + 8) * sizeof(*Grown));
                    if (!Grown)
                    {
                        RegCloseKey(Row);
                        AcFree(List);
                        return ERROR_OUTOFMEMORY;
                    }
                    if (List)
                        RtlCopyMemory(Grown, List, Used * sizeof(*Grown));
                    AcFree(List);
                    List = Grown;
                    Size += 8;
                }

                DWORD Supplier = 0;
                List[Used].Type = Type;
                if (AcStoreReadDword(Row, L"Index", &List[Used].Order) == ERROR_SUCCESS &&
                    AcStoreReadDword(Row, L"SupplierPackage", &Supplier) == ERROR_SUCCESS)
                {
                    List[Used].Supplier = Supplier;
                    Used++;
                }
                RegCloseKey(Row);
            }
        }

        /* Few entries, so an insertion sort on the rank is enough */
        for (ULONG Index = 1; Index < Used; Index++)
        {
            DEPENDENCY Entry = List[Index];
            ULONG Slot = Index;

            while (Slot && List[Slot - 1].Order > Entry.Order)
            {
                List[Slot] = List[Slot - 1];
                Slot -= 1;
            }
            List[Slot] = Entry;
        }

        *Dependencies = List;
        *Count = Used;
        return ERROR_SUCCESS;
    }

    /* The application user model ids of a package, by their order in the manifest */
    LONG
    ReadApplications(
        _In_ HKEY Store,
        _In_ ULONG64 Package,
        _Inout_ AC_PACKAGE_GRAPH *Graph)
    {
        WCHAR Key[24];
        DWORD *Orders = nullptr;
        ULONG Size = 0;

        _snwprintf(Key, RTL_NUMBER_OF(Key), L"%I64x", Package);
        Key[RTL_NUMBER_OF(Key) - 1] = UNICODE_NULL;
        for (DWORD Position = 0;; Position++)
        {
            ULONG64 Id;
            HKEY Row;
            PWSTR Aumid = nullptr;
            DWORD Order = 0;
            LONG Status = AcStoreEnum(Store, L"Application", L"Package", Key, Position, &Id);

            if (Status == ERROR_NO_MORE_ITEMS)
                break;
            if (Status != ERROR_SUCCESS)
            {
                AcFree(Orders);
                return Status;
            }
            if (AcStoreOpenRow(Store, L"Application", Id, &Row) != ERROR_SUCCESS)
                continue;
            Status = AcStoreReadString(Row, L"ApplicationUserModelId", &Aumid);
            if (Status == ERROR_SUCCESS)
                AcStoreReadDword(Row, L"Index", &Order);
            RegCloseKey(Row);
            if (!Aumid)
                continue;

            if (Graph->ApplicationCount == Size)
            {
                PWSTR *Grown = (PWSTR *)AcAlloc((Size + 8) * sizeof(*Grown));
                DWORD *GrownOrders = (DWORD *)AcAlloc((Size + 8) * sizeof(*GrownOrders));
                if (!Grown || !GrownOrders)
                {
                    AcFree(Grown);
                    AcFree(GrownOrders);
                    AcFree(Aumid);
                    AcFree(Orders);
                    return ERROR_OUTOFMEMORY;
                }
                if (Graph->Applications)
                {
                    RtlCopyMemory(Grown, Graph->Applications, Size * sizeof(*Grown));
                    RtlCopyMemory(GrownOrders, Orders, Size * sizeof(*GrownOrders));
                }
                AcFree(Graph->Applications);
                AcFree(Orders);
                Graph->Applications = Grown;
                Orders = GrownOrders;
                Size += 8;
            }

            ULONG Slot = Graph->ApplicationCount++;
            while (Slot && Orders[Slot - 1] > Order)
            {
                Graph->Applications[Slot] = Graph->Applications[Slot - 1];
                Orders[Slot] = Orders[Slot - 1];
                Slot -= 1;
            }
            Graph->Applications[Slot] = Aumid;
            Orders[Slot] = Order;
        }
        AcFree(Orders);
        return ERROR_SUCCESS;
    }

    LONG
    FindMachineUser(
        _In_ HKEY Store,
        _Out_ PULONG64 User)
    {
        static SID_IDENTIFIER_AUTHORITY NtAuthority = SECURITY_NT_AUTHORITY;
        BYTE Buffer[SECURITY_MAX_SID_SIZE];
        PSID System = (PSID)Buffer;

        RtlInitializeSid(System, &NtAuthority, 1);
        *RtlSubAuthoritySid(System, 0) = SECURITY_LOCAL_SYSTEM_RID;
        return AcStoreFindUser(Store, System, User);
    }

    /*
     * The user a package graph is read for. Machine wide packages carry the graph of the local
     * system account; any other package must be registered to the user.
     */
    LONG
    GraphUser(
        _In_ HKEY Store,
        _In_opt_ PSID User,
        _In_ const AC_PACKAGE_ROW *Package,
        _Out_ PULONG64 GraphUserId)
    {
        BOOLEAN Registered;
        LONG Status;

        if (Package->Flags2 & AC_FLAG2_MACHINE)
            return FindMachineUser(Store, GraphUserId);

        Status = AcStoreFindUser(Store, User, GraphUserId);
        if (Status != ERROR_SUCCESS)
            return Status;
        if (!*GraphUserId)
            return ERROR_NOT_FOUND;
        Status = AcStoreIsRegistered(Store, *GraphUserId, Package->Id, &Registered);
        if (Status != ERROR_SUCCESS)
            return Status;
        return Registered ? ERROR_SUCCESS : ERROR_NOT_FOUND;
    }

    LONG
    BuildGraph(
        _In_ HKEY Store,
        _In_opt_ PSID User,
        _In_ PCWSTR FullName,
        _In_ BOOLEAN HeadOnly,
        _Outptr_ AC_PACKAGE_GRAPH **Result)
    {
        DEPENDENCY *Dependencies = nullptr;
        AC_PACKAGE_ROW Package;
        AC_PACKAGE_GRAPH *Graph;
        ULONG DependencyCount = 0;
        ULONG64 GraphUserId;
        ULONG64 Id;
        LONG Status;

        *Result = nullptr;
        Status = FindPackage(Store, FullName, &Id);
        if (Status != ERROR_SUCCESS)
            return Status;
        Status = AcStoreReadPackage(Store, Id, &Package);
        if (Status != ERROR_SUCCESS)
            return Status;

        /* A bundle is only a container of other packages and has no graph of its own */
        if (Package.Type == AC_TYPE_BUNDLE)
        {
            AcStoreFreePackage(&Package);
            return ERROR_NOT_FOUND;
        }

        Status = GraphUser(Store, User, &Package, &GraphUserId);
        if (Status == ERROR_SUCCESS && !HeadOnly)
            Status = ReadDependencies(Store, GraphUserId, Id, &Dependencies, &DependencyCount);
        if (Status != ERROR_SUCCESS)
        {
            AcStoreFreePackage(&Package);
            return Status;
        }

        Graph = (AC_PACKAGE_GRAPH *)AcAlloc(sizeof(*Graph));
        if (Graph)
        {
            RtlZeroMemory(Graph, sizeof(*Graph));
            Graph->Nodes = (AC_GRAPH_NODE *)AcAlloc((1 + DependencyCount) * sizeof(*Graph->Nodes));
        }
        if (!Graph || !Graph->Nodes)
        {
            AcFree(Graph);
            AcFree(Dependencies);
            AcStoreFreePackage(&Package);
            return ERROR_OUTOFMEMORY;
        }

        Status = LoadNode(Store, &Package, AC_NODE_HEAD, &Graph->Nodes[0]);
        AcStoreFreePackage(&Package);
        if (Status == ERROR_SUCCESS)
        {
            Graph->NodeCount = 1;
            for (ULONG Index = 0; Index < DependencyCount && Status == ERROR_SUCCESS; Index++)
            {
                UINT32 Placement = (Dependencies[Index].Type == AC_DEPENDENCY_FRAMEWORK) ? AC_NODE_DIRECT : 0;

                Status = LoadNodeById(Store, Dependencies[Index].Supplier, Placement, &Graph->Nodes[Graph->NodeCount]);
                if (Status == ERROR_SUCCESS)
                    Graph->NodeCount++;
            }
        }
        if (Status == ERROR_SUCCESS && !HeadOnly)
            Status = ReadApplications(Store, Id, Graph);
        AcFree(Dependencies);

        if (Status != ERROR_SUCCESS)
        {
            FreeGraph(Graph);
            return Status;
        }
        *Result = Graph;
        return ERROR_SUCCESS;
    }

    PWSTR
    NodePath(
        _In_ const AC_GRAPH_NODE *Node,
        _In_ PackagePathType PathType)
    {
        switch (PathType)
        {
            case PackagePathType_Install:
                return Node->InstalledLocation;
            case PackagePathType_Mutable:
                return Node->MutableLink;
            case PackagePathType_Effective:
                return Node->MutableLink ? Node->MutableLink : Node->InstalledLocation;
            default:
                return nullptr;
        }
    }

    BYTE *
    PutString(
        _Out_ PWSTR *Field,
        _In_ BYTE *Out,
        _In_reads_(Length) PCWCH Text,
        _In_ ULONG Length)
    {
        *Field = (PWSTR)Out;
        RtlCopyMemory(Out, Text, Length * sizeof(WCHAR));
        ((PWSTR)Out)[Length] = UNICODE_NULL;
        return Out + (Length + 1) * sizeof(WCHAR);
    }

    /* Bytes the strings of a node take after its PACKAGE_INFO entry */
    UINT32
    NodeStringBytes(
        _In_ const AC_GRAPH_NODE *Node,
        _In_opt_ PCWSTR Path)
    {
        UINT32 Chars = 0;

        if (Path)
            Chars += TextLength(Path) + 1;
        Chars += Node->Parts.NameLength + 1;
        Chars += PACKAGE_PUBLISHERID_MAX_LENGTH + 1;
        Chars += TextLength(Node->Publisher) + 1;
        if (Node->Parts.ResourceIdLength)
            Chars += Node->Parts.ResourceIdLength + 1;
        Chars += TextLength(Node->FullName) + 1;
        Chars += Node->Parts.NameLength + 1 + PACKAGE_PUBLISHERID_MAX_LENGTH + 1;
        return Chars * sizeof(WCHAR);
    }

    BYTE *
    WriteNodeStrings(
        _In_ const AC_GRAPH_NODE *Node,
        _In_opt_ PCWSTR Path,
        _Inout_ PACKAGE_INFO *Info,
        _In_ BYTE *Out)
    {
        PCWSTR Publisher = Node->Publisher ? Node->Publisher : L"";

        Info->reserved = 0;
        Info->flags = Node->Flags;
        Info->path = nullptr;
        if (Path)
            Out = PutString(&Info->path, Out, Path, TextLength(Path));

        Info->packageId.reserved = 0;
        Info->packageId.processorArchitecture = Node->Architecture;
        Info->packageId.version.Version = Node->Version;
        Out = PutString(&Info->packageId.name, Out, Node->Parts.Name, Node->Parts.NameLength);
        Out = PutString(&Info->packageId.publisherId, Out, Node->Parts.PublisherId, PACKAGE_PUBLISHERID_MAX_LENGTH);
        Out = PutString(&Info->packageId.publisher, Out, Publisher, TextLength(Publisher));
        Info->packageId.resourceId = nullptr;
        if (Node->Parts.ResourceIdLength)
            Out = PutString(&Info->packageId.resourceId, Out, Node->Parts.ResourceId, Node->Parts.ResourceIdLength);
        Out = PutString(&Info->packageFullName, Out, Node->FullName, TextLength(Node->FullName));

        Info->packageFamilyName = (PWSTR)Out;
        RtlCopyMemory(Out, Node->Parts.Name, Node->Parts.NameLength * sizeof(WCHAR));
        Out += Node->Parts.NameLength * sizeof(WCHAR);
        *(PWSTR)Out = L'_';
        Out += sizeof(WCHAR);
        RtlCopyMemory(Out, Node->Parts.PublisherId, PACKAGE_PUBLISHERID_MAX_LENGTH * sizeof(WCHAR));
        Out += PACKAGE_PUBLISHERID_MAX_LENGTH * sizeof(WCHAR);
        *(PWSTR)Out = UNICODE_NULL;
        return Out + sizeof(WCHAR);
    }

    /* The PACKAGE_FILTER_* classes a node answers to, related set and host runtime included */
    BOOLEAN
    NodeMatches(
        _In_ const AC_GRAPH_NODE *Node,
        _In_ UINT32 Classes)
    {
        UINT32 Answers = NodeClass(Node->Flags);

        Answers |= Node->Flags & (PACKAGE_PROPERTY_IS_IN_RELATED_SET | PACKAGE_PROPERTY_HOSTRUNTIME);
        return (Answers & Classes) != 0;
    }

    ULONG
    SliceNodeCount(
        _In_ const AC_GRAPH_SLICE *Slice)
    {
        if (Slice->NodeLimit && Slice->NodeLimit < Slice->Graph->NodeCount)
            return Slice->NodeLimit;
        return Slice->Graph->NodeCount;
    }

    /* PACKAGE_FILTER_STATIC alone selects nothing of a dynamic graph, PACKAGE_FILTER_DYNAMIC alone nothing of a static one */
    BOOLEAN
    SkipsStaticGraph(
        _In_ UINT32 Flags)
    {
        return (Flags & (PACKAGE_FILTER_STATIC | PACKAGE_FILTER_DYNAMIC)) == PACKAGE_FILTER_DYNAMIC;
    }

    LONG
    ExternalLocation(
        _In_ HKEY Store,
        _In_ ULONG64 User,
        _In_ ULONG64 Package,
        _Outptr_result_maybenull_ PWSTR *Path)
    {
        WCHAR Key[64];
        ULONG64 Id;
        HKEY Row;
        LONG Status;

        *Path = nullptr;
        FormatKey(Key, RTL_NUMBER_OF(Key), User, Package, 0);
        Status = AcStoreFind(Store, L"PackageExternalLocation", L"UserAndPackage", Key, &Id);
        if (Status != ERROR_SUCCESS || !Id)
            return Status;
        Status = AcStoreOpenRow(Store, L"PackageExternalLocation", Id, &Row);
        if (Status != ERROR_SUCCESS)
            return (Status == ERROR_FILE_NOT_FOUND) ? ERROR_SUCCESS : Status;
        Status = AcStoreReadString(Row, L"Path", Path);
        RegCloseKey(Row);
        return Status;
    }

    LONG
    CopyPath(
        _In_ PCWSTR Source,
        _Inout_ UINT32 *PathLength,
        _Out_writes_opt_(*PathLength) PWSTR Path)
    {
        UINT32 Needed = TextLength(Source) + 1;
        UINT32 Available = *PathLength;

        *PathLength = Needed;
        if (Available < Needed)
            return ERROR_INSUFFICIENT_BUFFER;
        RtlCopyMemory(Path, Source, Needed * sizeof(WCHAR));
        return ERROR_SUCCESS;
    }

    LONG
    PackagePath(
        _In_ HKEY Store,
        _In_ PCWSTR FullName,
        _In_ BOOLEAN ForUser,
        _In_ PackagePathType PathType,
        _Inout_ UINT32 *PathLength,
        _Out_writes_opt_(*PathLength) PWSTR Path)
    {
        AC_PACKAGE_ROW Package;
        PWSTR External = nullptr;
        PCWSTR Source = nullptr;
        ULONG64 User = 0;
        BOOLEAN Registered;
        ULONG64 Id;
        LONG Status;

        Status = FindPackage(Store, FullName, &Id);
        if (Status != ERROR_SUCCESS)
            return Status;
        if ((UINT32)PathType > PackagePathType_EffectiveExternal)
            return ERROR_INVALID_PARAMETER;
        Status = AcStoreReadPackage(Store, Id, &Package);
        if (Status != ERROR_SUCCESS)
            return Status;

        /* Inbox packages belong to every user; anything else must be registered to the caller */
        if (ForUser && Package.Origin != PackageOrigin_Inbox)
        {
            Status = AcStoreFindUser(Store, nullptr, &User);
            if (Status == ERROR_SUCCESS && !User)
                Status = ERROR_NOT_FOUND;
            if (Status == ERROR_SUCCESS)
                Status = AcStoreIsRegistered(Store, User, Id, &Registered);
            if (Status == ERROR_SUCCESS && !Registered)
                Status = ERROR_NOT_FOUND;
        }
        else if (PathType >= PackagePathType_Effective)
            Status = AcStoreFindUser(Store, nullptr, &User);
        if (Status != ERROR_SUCCESS)
        {
            AcStoreFreePackage(&Package);
            return Status;
        }

        switch (PathType)
        {
            case PackagePathType_Install:
                Source = Package.InstalledLocation;
                break;

            case PackagePathType_Mutable:
                Source = Package.MutableLink;
                if (!Source)
                    Status = APPMODEL_ERROR_NO_MUTABLE_DIRECTORY;
                break;

            case PackagePathType_UserExternal:
                if (!User)
                {
                    Status = ERROR_NOT_FOUND;
                    break;
                }
                Status = ExternalLocation(Store, User, Id, &External);
                break;

            default:
                if (User && PathType != PackagePathType_MachineExternal)
                    Status = ExternalLocation(Store, User, Id, &External);
                if (Status == ERROR_SUCCESS && !External)
                    Status = ExternalLocation(Store, 0, Id, &External);
                if (Status == ERROR_SUCCESS && !External && PathType == PackagePathType_Effective)
                    Source = Package.MutableLink ? Package.MutableLink : Package.InstalledLocation;
                break;
        }
        if (External)
            Source = External;

        if (Status == ERROR_SUCCESS)
            Status = Source ? CopyPath(Source, PathLength, Path) : ERROR_NOT_FOUND;
        AcFree(External);
        AcStoreFreePackage(&Package);
        return Status;
    }

    /* Filters of FindPackagesByPackageFamily against StateRepository package types */
    UINT32
    FamilyFilterTypes(
        _In_ UINT32 Filters)
    {
        UINT32 Types = (Filters >> 4) & (AC_TYPE_MAIN | AC_TYPE_FRAMEWORK | AC_TYPE_RESOURCE | AC_TYPE_BUNDLE);

        if (Filters & PACKAGE_FILTER_OPTIONAL)
            Types |= AC_TYPE_OPTIONAL;
        return Types;
    }

    UINT32
    TypeToProperties(
        _In_ DWORD Type)
    {
        return (Type == AC_TYPE_OPTIONAL) ? PACKAGE_PROPERTY_OPTIONAL : (Type >> 1);
    }

    LONG
    FindInFamily(
        _In_ HKEY Store,
        _In_ PCWSTR FamilyName,
        _In_ UINT32 Filters,
        _Inout_ UINT32 *Count,
        _Out_writes_opt_(*Count) PWSTR *FullNames,
        _Inout_ UINT32 *BufferLength,
        _Out_writes_opt_(*BufferLength) WCHAR *Buffer,
        _Out_writes_opt_(*Count) UINT32 *Properties)
    {
        UINT32 Types = FamilyFilterTypes(Filters);
        BOOLEAN Writing = (FullNames && Buffer);
        UINT32 Available = *BufferLength;
        UINT32 Found = 0;
        UINT32 Used = 0;
        ULONG64 Family;
        ULONG64 User;
        WCHAR Key[24];
        LONG Status;

        Status = AcStoreFind(Store, L"PackageFamily", L"PackageFamilyName", FamilyName, &Family);
        if (Status != ERROR_SUCCESS)
            return Status;
        if (!Family)
        {
            if (VerifyPackageFamilyName(FamilyName) != ERROR_SUCCESS)
                return ERROR_INVALID_PARAMETER;
            *Count = 0;
            *BufferLength = 0;
            return ERROR_SUCCESS;
        }

        Status = AcStoreFindUser(Store, nullptr, &User);
        if (Status != ERROR_SUCCESS)
            return Status;
        if (!User)
            return ERROR_NOT_FOUND;

        _snwprintf(Key, RTL_NUMBER_OF(Key), L"%I64x", Family);
        Key[RTL_NUMBER_OF(Key) - 1] = UNICODE_NULL;
        for (DWORD Position = 0;; Position++)
        {
            BOOLEAN Registered;
            PWSTR FullName = nullptr;
            DWORD Type = 0;
            ULONG64 Id;
            HKEY Row;
            UINT32 Length;

            Status = AcStoreEnum(Store, L"Package", L"PackageFamily", Key, Position, &Id);
            if (Status == ERROR_NO_MORE_ITEMS)
                break;
            if (Status != ERROR_SUCCESS)
                return Status;

            Status = AcStoreOpenRow(Store, L"Package", Id, &Row);
            if (Status != ERROR_SUCCESS)
                continue;
            Status = AcStoreReadString(Row, L"PackageFullName", &FullName);
            if (Status == ERROR_SUCCESS)
                Status = AcStoreReadDword(Row, L"PackageType", &Type);
            RegCloseKey(Row);
            if (Status != ERROR_SUCCESS || !FullName || !(Type & Types))
            {
                AcFree(FullName);
                if (Status != ERROR_SUCCESS)
                    return Status;
                continue;
            }

            Status = AcStoreIsRegistered(Store, User, Id, &Registered);
            if (Status != ERROR_SUCCESS || !Registered)
            {
                AcFree(FullName);
                if (Status != ERROR_SUCCESS)
                    return Status;
                continue;
            }

            /* Names are copied while both arrays have room; the rest is only counted */
            Length = TextLength(FullName);
            if (Writing && (Found >= *Count || Used + Length + 1 > Available))
                Writing = FALSE;
            if (Writing)
            {
                RtlCopyMemory(Buffer + Used, FullName, (Length + 1) * sizeof(WCHAR));
                FullNames[Found] = Buffer + Used;
                if (Properties)
                    Properties[Found] = TypeToProperties(Type);
            }
            Used += Length + 1;
            Found++;
            AcFree(FullName);
        }

        *Count = Found;
        *BufferLength = Used;
        return (Used > Available) ? ERROR_INSUFFICIENT_BUFFER : ERROR_SUCCESS;
    }
}

LONG
AcOpenPackageGraph(
    _In_opt_ PSID User,
    _In_ PCWSTR FullName,
    _Out_ PACKAGE_INFO_REFERENCE *Reference)
{
    AC_PACKAGE_GRAPH *Graph;
    HKEY Store;
    LONG Status;

    *Reference = nullptr;
    Status = AcStoreOpen(&Store);
    if (Status != ERROR_SUCCESS)
        return Status;
    Status = BuildGraph(Store, User, FullName, FALSE, &Graph);
    if (Store)
        RegCloseKey(Store);
    if (Status != ERROR_SUCCESS)
        return Status;
    *Reference = (PACKAGE_INFO_REFERENCE)Graph;
    return ERROR_SUCCESS;
}

VOID
AcClosePackageGraph(
    _In_ PACKAGE_INFO_REFERENCE Reference)
{
    FreeGraph((AC_PACKAGE_GRAPH *)Reference);
}

LONG
AcWriteGraphSlices(
    _In_reads_(SliceCount) const AC_GRAPH_SLICE *Slices,
    _In_ ULONG SliceCount,
    _In_ UINT32 Flags,
    _In_ UINT32 PathType,
    _Inout_ UINT32 *BufferLength,
    _Out_writes_bytes_opt_(*BufferLength) BYTE *Buffer,
    _Out_opt_ UINT32 *Count)
{
    UINT32 Classes = Flags & AC_GRAPH_CLASSES;
    PCWSTR *Paths = nullptr;
    PWSTR *External = nullptr;
    UINT32 Selected = 0;
    UINT32 Needed = 0;
    ULONG64 User = 0;
    HKEY Store = nullptr;
    PACKAGE_INFO *Info;
    UINT32 Slot;
    BYTE *Out;
    LONG Status = ERROR_SUCCESS;

    if (!Classes)
        Classes = PACKAGE_FILTER_HEAD | PACKAGE_FILTER_DIRECT;

    for (ULONG Index = 0; Index < SliceCount; Index++)
    {
        for (ULONG Node = 0; Node < SliceNodeCount(&Slices[Index]); Node++)
        {
            if (NodeMatches(&Slices[Index].Graph->Nodes[Node], Classes))
                Selected++;
        }
    }

    if (Selected)
    {
        Paths = (PCWSTR *)AcAlloc(Selected * sizeof(*Paths));
        External = (PWSTR *)AcAlloc(Selected * sizeof(*External));
        if (!Paths || !External)
        {
            AcFree(Paths);
            AcFree(External);
            return ERROR_OUTOFMEMORY;
        }
        RtlZeroMemory(External, Selected * sizeof(*External));
    }

    /* The external location wins for the external path types and the effective one */
    if (PathType >= PackagePathType_Effective && Selected)
    {
        Status = AcStoreOpen(&Store);
        if (Status == ERROR_SUCCESS)
            Status = AcStoreFindUser(Store, nullptr, &User);
    }

    Slot = 0;
    for (ULONG Index = 0; Index < SliceCount && Status == ERROR_SUCCESS; Index++)
    {
        for (ULONG Node = 0; Node < SliceNodeCount(&Slices[Index]) && Status == ERROR_SUCCESS; Node++)
        {
            const AC_GRAPH_NODE *Entry = &Slices[Index].Graph->Nodes[Node];

            if (!NodeMatches(Entry, Classes))
                continue;
            if (PathType >= PackagePathType_Effective)
            {
                if (User)
                    Status = ExternalLocation(Store, User, Entry->StoreId, &External[Slot]);
                if (Status == ERROR_SUCCESS && !External[Slot])
                    Status = ExternalLocation(Store, 0, Entry->StoreId, &External[Slot]);
                if (Status != ERROR_SUCCESS)
                    break;
            }
            Paths[Slot] = External[Slot] ? External[Slot] : NodePath(Entry, (PackagePathType)PathType);
            if (PathType == PackagePathType_Mutable && !Paths[Slot])
            {
                Status = APPMODEL_ERROR_NO_MUTABLE_DIRECTORY;
                break;
            }
            Needed += sizeof(*Info) + NodeStringBytes(Entry, Paths[Slot]);
            Slot++;
        }
    }
    if (Store)
        RegCloseKey(Store);

    if (Status == ERROR_SUCCESS)
    {
        Status = (*BufferLength < Needed) ? ERROR_INSUFFICIENT_BUFFER : ERROR_SUCCESS;
        *BufferLength = Needed;
        if (Count)
            *Count = Selected;
    }

    /* The records first, then the strings of every record in the same order */
    if (Status == ERROR_SUCCESS && Selected)
    {
        Info = (PACKAGE_INFO *)Buffer;
        Out = (BYTE *)(Info + Selected);
        Slot = 0;
        for (ULONG Index = 0; Index < SliceCount; Index++)
        {
            for (ULONG Node = 0; Node < SliceNodeCount(&Slices[Index]); Node++)
            {
                const AC_GRAPH_NODE *Entry = &Slices[Index].Graph->Nodes[Node];

                if (!NodeMatches(Entry, Classes))
                    continue;
                Out = WriteNodeStrings(Entry, Paths[Slot], Info++, Out);
                Slot++;
            }
        }
    }

    for (UINT32 Index = 0; Index < Selected; Index++)
        AcFree(External[Index]);
    AcFree(External);
    AcFree(Paths);
    return Status;
}

LONG
AcWritePackageGraph(
    _In_ PACKAGE_INFO_REFERENCE Reference,
    _In_ UINT32 Flags,
    _In_ PackagePathType PathType,
    _Inout_ UINT32 *BufferLength,
    _Out_writes_bytes_opt_(*BufferLength) BYTE *Buffer,
    _Out_opt_ UINT32 *Count,
    _Out_ PBOOLEAN Skipped)
{
    AC_GRAPH_SLICE Slice;

    /* A graph opened by name is a static one */
    *Skipped = SkipsStaticGraph(Flags);
    if (*Skipped)
    {
        *BufferLength = 0;
        return ERROR_SUCCESS;
    }
    Slice.Graph = (const AC_PACKAGE_GRAPH *)Reference;
    Slice.NodeLimit = 0;
    return AcWriteGraphSlices(&Slice, 1, Flags, PathType, BufferLength, Buffer, Count);
}

LONG
AcOpenMachinePackageGraph(
    _In_ PCWSTR FullName,
    _Out_ PACKAGE_INFO_REFERENCE *Reference)
{
    static SID_IDENTIFIER_AUTHORITY NtAuthority = SECURITY_NT_AUTHORITY;
    BYTE Buffer[SECURITY_MAX_SID_SIZE];
    PSID System = (PSID)Buffer;

    /* Machine registrations are kept for the local system account */
    RtlInitializeSid(System, &NtAuthority, 1);
    *RtlSubAuthoritySid(System, 0) = SECURITY_LOCAL_SYSTEM_RID;
    return AcOpenPackageGraph(System, FullName, Reference);
}

LONG
AcFullPackageId(
    _In_ PCWSTR FullName,
    _Inout_ UINT32 *BufferLength,
    _Out_writes_bytes_opt_(*BufferLength) BYTE *Buffer)
{
    PACKAGE_ID *Id = (PACKAGE_ID *)Buffer;
    AC_PACKAGE_GRAPH *Graph;
    const AC_GRAPH_NODE *Node;
    PCWSTR Publisher;
    UINT32 Needed;
    HKEY Store;
    BYTE *Out;
    LONG Status;

    Status = AcStoreOpen(&Store);
    if (Status != ERROR_SUCCESS)
        return Status;
    Status = BuildGraph(Store, nullptr, FullName, TRUE, &Graph);
    if (Store)
        RegCloseKey(Store);
    if (Status != ERROR_SUCCESS)
        return Status;

    /* The record, then name, publisher id, publisher and a resource id when there is one */
    Node = &Graph->Nodes[0];
    Publisher = Node->Publisher ? Node->Publisher : L"";
    Needed = sizeof(*Id) + (Node->Parts.NameLength + 1 + PACKAGE_PUBLISHERID_MAX_LENGTH + 1 + TextLength(Publisher) + 1) * sizeof(WCHAR);
    if (Node->Parts.ResourceIdLength)
        Needed += (Node->Parts.ResourceIdLength + 1) * sizeof(WCHAR);
    if (*BufferLength < Needed)
    {
        *BufferLength = Needed;
        FreeGraph(Graph);
        return ERROR_INSUFFICIENT_BUFFER;
    }

    Id->reserved = 0;
    Id->processorArchitecture = Node->Architecture;
    Id->version.Version = Node->Version;
    Out = (BYTE *)(Id + 1);
    Out = PutString(&Id->name, Out, Node->Parts.Name, Node->Parts.NameLength);
    Out = PutString(&Id->publisherId, Out, Node->Parts.PublisherId, PACKAGE_PUBLISHERID_MAX_LENGTH);
    Out = PutString(&Id->publisher, Out, Publisher, TextLength(Publisher));
    Id->resourceId = nullptr;
    if (Node->Parts.ResourceIdLength)
        PutString(&Id->resourceId, Out, Node->Parts.ResourceId, Node->Parts.ResourceIdLength);

    *BufferLength = Needed;
    FreeGraph(Graph);
    return ERROR_SUCCESS;
}

LONG
AcStagedPackagePath(
    _In_ PCWSTR FullName,
    _In_ BOOLEAN ForUser,
    _In_ PackagePathType PathType,
    _Inout_ UINT32 *PathLength,
    _Out_writes_opt_(*PathLength) PWSTR Path)
{
    HKEY Store;
    LONG Status;

    Status = AcStoreOpen(&Store);
    if (Status != ERROR_SUCCESS)
        return Status;
    Status = PackagePath(Store, FullName, ForUser, PathType, PathLength, Path);
    if (Store)
        RegCloseKey(Store);
    return Status;
}

extern "C"
LONG
WINAPI
GetPackagePathByFullName(
    _In_ PCWSTR packageFullName,
    _Inout_ UINT32 *pathLength,
    _Out_writes_opt_(*pathLength) PWSTR path)
{
    if (!packageFullName || !pathLength || (*pathLength && !path))
        return ERROR_INVALID_PARAMETER;
    return AcStagedPackagePath(packageFullName, TRUE, PackagePathType_Install, pathLength, path);
}

extern "C"
LONG
WINAPI
GetPackagePathByFullName2(
    _In_ PCWSTR packageFullName,
    _In_ PackagePathType packagePathType,
    _Inout_ UINT32 *pathLength,
    _Out_writes_opt_(*pathLength) PWSTR path)
{
    if (!packageFullName || !pathLength || (*pathLength && !path))
        return ERROR_INVALID_PARAMETER;
    return AcStagedPackagePath(packageFullName, TRUE, packagePathType, pathLength, path);
}

extern "C"
LONG
WINAPI
GetStagedPackagePathByFullName(
    _In_ PCWSTR packageFullName,
    _Inout_ UINT32 *pathLength,
    _Out_writes_opt_(*pathLength) PWSTR path)
{
    if (!packageFullName || !pathLength || (*pathLength && !path))
        return ERROR_INVALID_PARAMETER;
    return AcStagedPackagePath(packageFullName, FALSE, PackagePathType_Install, pathLength, path);
}

extern "C"
LONG
WINAPI
GetStagedPackagePathByFullName2(
    _In_ PCWSTR packageFullName,
    _In_ PackagePathType packagePathType,
    _Inout_ UINT32 *pathLength,
    _Out_writes_opt_(*pathLength) PWSTR path)
{
    if (!packageFullName || !pathLength || (*pathLength && !path))
        return ERROR_INVALID_PARAMETER;
    return AcStagedPackagePath(packageFullName, FALSE, packagePathType, pathLength, path);
}

extern "C"
LONG
WINAPI
GetPackagePath(
    _In_ const PACKAGE_ID *packageId,
    _Reserved_ const UINT32 reserved,
    _Inout_ UINT32 *pathLength,
    _Out_writes_opt_(*pathLength) PWSTR path)
{
    WCHAR FullName[PACKAGE_FULL_NAME_MAX_LENGTH + 1];
    UINT32 Length = RTL_NUMBER_OF(FullName);
    LONG Status;

    UNREFERENCED_PARAMETER(reserved);

    if (!packageId || !pathLength || (*pathLength && !path))
        return ERROR_INVALID_PARAMETER;
    Status = PackageFullNameFromId(packageId, &Length, FullName);
    if (Status != ERROR_SUCCESS)
        return Status;
    return AcStagedPackagePath(FullName, TRUE, PackagePathType_Install, pathLength, path);
}

extern "C"
LONG
WINAPI
FindPackagesByPackageFamily(
    _In_ PCWSTR packageFamilyName,
    _In_ UINT32 packageFilters,
    _Inout_ UINT32 *count,
    _Out_writes_opt_(*count) PWSTR *packageFullNames,
    _Inout_ UINT32 *bufferLength,
    _Out_writes_opt_(*bufferLength) WCHAR *buffer,
    _Out_writes_opt_(*count) UINT32 *packageProperties)
{
    HKEY Store;
    LONG Status;

    if (!packageFamilyName || !packageFilters || !count || (*count && !packageFullNames) ||
        (packageFullNames && !buffer) || !bufferLength || (*bufferLength && !buffer))
        return ERROR_INVALID_PARAMETER;

    Status = AcStoreOpen(&Store);
    if (Status != ERROR_SUCCESS)
        return Status;
    Status = FindInFamily(Store, packageFamilyName, packageFilters, count, packageFullNames, bufferLength, buffer, packageProperties);
    if (Store)
        RegCloseKey(Store);
    return Status;
}

extern "C"
LONG
WINAPI
GetPackagesByPackageFamily(
    _In_ PCWSTR packageFamilyName,
    _Inout_ UINT32 *count,
    _Out_writes_opt_(*count) PWSTR *packageFullNames,
    _Inout_ UINT32 *bufferLength,
    _Out_writes_opt_(*bufferLength) WCHAR *buffer)
{
    return FindPackagesByPackageFamily(packageFamilyName, PACKAGE_FILTER_HEAD | PACKAGE_FILTER_DIRECT, count,
                                       packageFullNames, bufferLength, buffer, nullptr);
}

extern "C"
LONG
WINAPI
OpenPackageInfoByFullNameForUser(
    _In_opt_ PSID userSid,
    _In_ PCWSTR packageFullName,
    _Reserved_ const UINT32 reserved,
    _Out_ PACKAGE_INFO_REFERENCE *packageInfoReference)
{
    UNREFERENCED_PARAMETER(reserved);

    if (!packageFullName || !packageInfoReference)
        return ERROR_INVALID_PARAMETER;
    return AcOpenPackageGraph(userSid, packageFullName, packageInfoReference);
}

extern "C"
LONG
WINAPI
OpenPackageInfoByFullName(
    _In_ PCWSTR packageFullName,
    _Reserved_ const UINT32 reserved,
    _Out_ PACKAGE_INFO_REFERENCE *packageInfoReference)
{
    return OpenPackageInfoByFullNameForUser(nullptr, packageFullName, reserved, packageInfoReference);
}

extern "C"
LONG
WINAPI
ClosePackageInfo(
    _In_ PACKAGE_INFO_REFERENCE packageInfoReference)
{
    if (!packageInfoReference)
        return ERROR_INVALID_PARAMETER;
    AcClosePackageGraph(packageInfoReference);
    return ERROR_SUCCESS;
}

extern "C"
LONG
WINAPI
GetPackageInfo(
    _In_ PACKAGE_INFO_REFERENCE packageInfoReference,
    _In_ const UINT32 flags,
    _Inout_ UINT32 *bufferLength,
    _Out_writes_bytes_opt_(*bufferLength) BYTE *buffer,
    _Out_opt_ UINT32 *count)
{
    BOOLEAN Skipped;

    if (!packageInfoReference || !bufferLength || (*bufferLength && !buffer) || (!count && buffer))
        return ERROR_INVALID_PARAMETER;
    return AcWritePackageGraph(packageInfoReference, flags, PackagePathType_Install, bufferLength, buffer, count, &Skipped);
}

extern "C"
HRESULT
WINAPI
GetPackageInfo3(
    _In_ PACKAGE_INFO_REFERENCE packageInfoReference,
    _In_ UINT32 flags,
    _In_ UINT32 packageInfoType,
    _Inout_ UINT32 *bufferLength,
    _Out_writes_bytes_opt_(*bufferLength) PVOID buffer,
    _Out_opt_ UINT32 *count)
{
    BOOLEAN Skipped;
    LONG Status;

    /* The graph generation and the package aliases only exist for the calling process */
    if (packageInfoType == AC_INFO_GENERATION || packageInfoType == AC_INFO_ALIASES)
        return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    if (packageInfoType > PackagePathType_EffectiveExternal)
        return E_INVALIDARG;
    if (!packageInfoReference || !bufferLength || (*bufferLength && !buffer) || (!count && buffer))
        return E_INVALIDARG;

    Status = AcWritePackageGraph(packageInfoReference, flags, (PackagePathType)packageInfoType, bufferLength,
                                 (BYTE *)buffer, count, &Skipped);
    return (Status == ERROR_SUCCESS) ? S_OK : HRESULT_FROM_WIN32(Status);
}

extern "C"
LONG
WINAPI
GetPackageInfo2(
    _In_ PACKAGE_INFO_REFERENCE packageInfoReference,
    _In_ const UINT32 flags,
    _In_ PackagePathType packagePathType,
    _Inout_ UINT32 *bufferLength,
    _Out_writes_bytes_opt_(*bufferLength) BYTE *buffer,
    _Out_opt_ UINT32 *count)
{
    HRESULT Result = GetPackageInfo3(packageInfoReference, flags, (UINT32)packagePathType, bufferLength, buffer, count);

    return AC_WIN32_FROM_HRESULT(Result);
}

extern "C"
LONG
WINAPI
OpenPackageInfoByFullNameForMachine(
    _In_ PCWSTR packageFullName,
    _Reserved_ const UINT32 reserved,
    _Out_ PACKAGE_INFO_REFERENCE *packageInfoReference)
{
    UNREFERENCED_PARAMETER(reserved);

    if (!packageFullName || !packageInfoReference)
        return ERROR_INVALID_PARAMETER;
    return AcOpenMachinePackageGraph(packageFullName, packageInfoReference);
}

extern "C"
LONG
WINAPI
GetPackageApplicationIds(
    _In_ PACKAGE_INFO_REFERENCE packageInfoReference,
    _Inout_ UINT32 *bufferLength,
    _Out_writes_bytes_opt_(*bufferLength) BYTE *buffer,
    _Out_opt_ UINT32 *count)
{
    const AC_PACKAGE_GRAPH *Graph = (const AC_PACKAGE_GRAPH *)packageInfoReference;
    PWSTR *Slots;
    UINT32 Needed;
    BYTE *Out;

    if (!packageInfoReference || !bufferLength || (*bufferLength && !buffer) || (!count && buffer))
        return ERROR_INVALID_PARAMETER;
    if (!Graph->ApplicationCount)
        return APPMODEL_ERROR_NO_APPLICATION;

    Needed = Graph->ApplicationCount * sizeof(*Slots);
    for (ULONG Index = 0; Index < Graph->ApplicationCount; Index++)
        Needed += (TextLength(Graph->Applications[Index]) + 1) * sizeof(WCHAR);
    if (*bufferLength < Needed)
    {
        *bufferLength = Needed;
        if (count)
            *count = Graph->ApplicationCount;
        return ERROR_INSUFFICIENT_BUFFER;
    }

    /* The pointer array, then the strings it points to */
    Slots = (PWSTR *)buffer;
    Out = (BYTE *)(Slots + Graph->ApplicationCount);
    for (ULONG Index = 0; Index < Graph->ApplicationCount; Index++)
        Out = PutString(&Slots[Index], Out, Graph->Applications[Index], TextLength(Graph->Applications[Index]));

    *bufferLength = Needed;
    if (count)
        *count = Graph->ApplicationCount;
    return ERROR_SUCCESS;
}
