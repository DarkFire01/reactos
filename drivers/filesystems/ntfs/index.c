/*
 * PROJECT:     ReactOS NTFS driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Changing a directory's $I30 index and writing it back
 * COPYRIGHT:   Copyright 2026 ReactOS Team
 */

/* INCLUDES *****************************************************************/

#include "ntfs.h"

#define NDEBUG
#include <debug.h>

/* GLOBALS ******************************************************************/

/* Deepest tree a lookup follows before calling the index damaged */
#define NTFS_INDEX_MAX_DEPTH 64

/* Where an index buffer's first entry starts, from its index header */
#define NTFS_INDEX_ENTRY_START 0x28

/* Allocation stays when fewer than this many buffers sit unused past the last one */
#define NTFS_INDEX_TRIM_SLACK 4

/* One level of a walk down the tree */
typedef struct _NTFS_INDEX_STEP
{
    PB_TREE_FILENAME_NODE Node;
    PB_TREE_KEY Pointer;        /* Key in the level above whose child is Node */
} NTFS_INDEX_STEP, *PNTFS_INDEX_STEP;

/* One change to a tree */
typedef struct _NTFS_INDEX_EDIT
{
    PB_TREE Tree;
    ULONG BufferSize;
    BOOLEAN CaseSensitive;
    PB_TREE_KEY *Requeue;       /* Keys taken out that go back in from the top */
    ULONG RequeueCount;
    ULONG RequeueCapacity;
} NTFS_INDEX_EDIT, *PNTFS_INDEX_EDIT;

/* A buffer the commit writes, and where it sits in the tree */
typedef struct _NTFS_INDEX_WRITE
{
    PB_TREE_FILENAME_NODE Node;
    ULONG Depth;
    BOOLEAN New;
    BOOLEAN Done;
} NTFS_INDEX_WRITE, *PNTFS_INDEX_WRITE;

/* FUNCTIONS ****************************************************************/

static
BOOLEAN
NtfsIsEnd(
    _In_ PB_TREE_KEY Key)
{
    return BooleanFlagOn(Key->IndexEntry->Flags, NTFS_INDEX_ENTRY_END);
}

/* A node with nothing but an end marker that has no child */
static
BOOLEAN
NtfsIsEmptyLeaf(
    _In_ PB_TREE_FILENAME_NODE Node)
{
    return Node->FirstKey != NULL && NtfsIsEnd(Node->FirstKey) && Node->FirstKey->LesserChild == NULL;
}

static
PB_TREE_KEY
NtfsLastKey(
    _In_ PB_TREE_FILENAME_NODE Node)
{
    PB_TREE_KEY Key = Node->FirstKey;

    while (Key != NULL && Key->NextKey != NULL)
        Key = Key->NextKey;

    return Key;
}

static
PB_TREE_KEY
NtfsPreviousKey(
    _In_ PB_TREE_FILENAME_NODE Node,
    _In_ PB_TREE_KEY Key)
{
    PB_TREE_KEY Current;

    for (Current = Node->FirstKey; Current != NULL; Current = Current->NextKey)
    {
        if (Current->NextKey == Key)
            return Current;
    }

    return NULL;
}

static
VOID
NtfsUnlinkKey(
    _Inout_ PB_TREE_FILENAME_NODE Node,
    _Inout_ PB_TREE_KEY Key)
{
    PB_TREE_KEY Previous = NtfsPreviousKey(Node, Key);

    if (Previous != NULL)
        Previous->NextKey = Key->NextKey;
    else
        Node->FirstKey = Key->NextKey;

    Key->NextKey = NULL;
    Node->KeyCount -= 1;
    Node->DiskNeedsUpdating = TRUE;
}

/* Puts Key in Node just before Next */
static
VOID
NtfsLinkKeyBefore(
    _Inout_ PB_TREE_FILENAME_NODE Node,
    _In_ PB_TREE_KEY Next,
    _Inout_ PB_TREE_KEY Key)
{
    PB_TREE_KEY Previous = NtfsPreviousKey(Node, Next);

    Key->NextKey = Next;
    if (Previous != NULL)
        Previous->NextKey = Key;
    else
        Node->FirstKey = Key;

    Node->KeyCount++;
    Node->DiskNeedsUpdating = TRUE;
}

/* Length an entry has once its down pointer matches HasChild */
static
ULONG
NtfsEntryLength(
    _In_ PB_TREE_KEY Key,
    _In_ BOOLEAN HasChild)
{
    ULONG Length = Key->IndexEntry->Length;

    if (HasChild && !BooleanFlagOn(Key->IndexEntry->Flags, NTFS_INDEX_ENTRY_NODE))
        Length += sizeof(ULONGLONG);
    else if (!HasChild && BooleanFlagOn(Key->IndexEntry->Flags, NTFS_INDEX_ENTRY_NODE))
        Length -= sizeof(ULONGLONG);

    return Length;
}

/* Bytes of entries a node will take on disk */
static
ULONG
NtfsNodeBytes(
    _In_ PB_TREE_FILENAME_NODE Node)
{
    PB_TREE_KEY Key;
    ULONG Bytes = 0;

    for (Key = Node->FirstKey; Key != NULL; Key = Key->NextKey)
        Bytes += NtfsEntryLength(Key, Key->LesserChild != NULL);

    return Bytes;
}

static
ULONG
NtfsBufferCapacity(
    _In_ PNTFS_INDEX_EDIT Edit)
{
    return Edit->BufferSize - FIELD_OFFSET(INDEX_BUFFER, Header) - NTFS_INDEX_ENTRY_START;
}

/**
* @name NtfsShapeEntry
*
* Gives a key's entry the down pointer room and flag its child calls for. The
* VCN itself is filled in when the node is written.
*/
static
NTSTATUS
NtfsShapeEntry(
    _Inout_ PB_TREE_KEY Key,
    _Out_ PBOOLEAN Changed)
{
    BOOLEAN HasChild = (Key->LesserChild != NULL);
    ULONG NewLength = NtfsEntryLength(Key, HasChild);
    PINDEX_ENTRY_ATTRIBUTE NewEntry;

    *Changed = FALSE;

    if (NewLength == Key->IndexEntry->Length)
        return STATUS_SUCCESS;

    NewEntry = ExAllocatePoolWithTag(NonPagedPool, NewLength, TAG_NTFS);
    if (NewEntry == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(NewEntry, NewLength);
    RtlCopyMemory(NewEntry, Key->IndexEntry, min(NewLength, (ULONG)Key->IndexEntry->Length));
    NewEntry->Length = (USHORT)NewLength;

    if (HasChild)
        NewEntry->Flags |= NTFS_INDEX_ENTRY_NODE;
    else
        NewEntry->Flags &= ~NTFS_INDEX_ENTRY_NODE;

    ExFreePoolWithTag(Key->IndexEntry, TAG_NTFS);
    Key->IndexEntry = NewEntry;
    *Changed = TRUE;

    return STATUS_SUCCESS;
}

/* Shapes every entry of a subtree and recounts its nodes */
static
NTSTATUS
NtfsFinishShapes(
    _Inout_ PB_TREE_FILENAME_NODE Node,
    _In_ ULONG Depth)
{
    PB_TREE_KEY Key;
    ULONG Count = 0;
    NTSTATUS Status;

    if (Depth > NTFS_INDEX_MAX_DEPTH)
        return STATUS_FILE_CORRUPT_ERROR;

    for (Key = Node->FirstKey; Key != NULL; Key = Key->NextKey)
    {
        BOOLEAN Changed;

        Status = NtfsShapeEntry(Key, &Changed);
        if (!NT_SUCCESS(Status))
            return Status;

        if (Changed)
            Node->DiskNeedsUpdating = TRUE;

        if (Key->LesserChild != NULL)
        {
            Status = NtfsFinishShapes(Key->LesserChild, Depth + 1);
            if (!NT_SUCCESS(Status))
                return Status;
        }

        Count++;
    }

    Node->KeyCount = Count;
    return STATUS_SUCCESS;
}

static
NTSTATUS
NtfsRequeueKey(
    _Inout_ PNTFS_INDEX_EDIT Edit,
    _Inout_ PB_TREE_KEY Key)
{
    BOOLEAN Changed;
    NTSTATUS Status;

    ASSERT(Key->LesserChild == NULL);

    Status = NtfsShapeEntry(Key, &Changed);
    if (!NT_SUCCESS(Status))
        return Status;

    if (Edit->RequeueCount == Edit->RequeueCapacity)
    {
        ULONG Capacity = Edit->RequeueCapacity ? Edit->RequeueCapacity * 2 : 8;
        PB_TREE_KEY *Keys;

        Keys = ExAllocatePoolWithTag(NonPagedPool, Capacity * sizeof(*Keys), TAG_NTFS);
        if (Keys == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;

        if (Edit->Requeue != NULL)
        {
            RtlCopyMemory(Keys, Edit->Requeue, Edit->RequeueCount * sizeof(*Keys));
            ExFreePoolWithTag(Edit->Requeue, TAG_NTFS);
        }

        Edit->Requeue = Keys;
        Edit->RequeueCapacity = Capacity;
    }

    Edit->Requeue[Edit->RequeueCount] = Key;
    Edit->RequeueCount++;
    return STATUS_SUCCESS;
}

/* Takes a node out of the tree. Its buffer is released once the tree is written. */
static
NTSTATUS
NtfsBuryNode(
    _Inout_ PB_TREE Tree,
    _Inout_ PB_TREE_FILENAME_NODE Node,
    _In_ PB_TREE_FILENAME_NODE Parent)
{
    /* Names that left Node stay reachable on disk until Parent drops its pointer */
    Node->BuriedUnder = Parent;

    if (Node->HasValidVCN)
    {
        if (Tree->FreedVcnCount == Tree->FreedVcnCapacity)
        {
            ULONG Capacity = max(Tree->FreedVcnCapacity * 2, 16);
            PULONGLONG List;

            List = ExAllocatePoolWithTag(NonPagedPool, Capacity * sizeof(*List), TAG_NTFS);
            if (List == NULL)
                return STATUS_INSUFFICIENT_RESOURCES;

            if (Tree->FreedVcns != NULL)
            {
                RtlCopyMemory(List, Tree->FreedVcns, Tree->FreedVcnCount * sizeof(*List));
                ExFreePoolWithTag(Tree->FreedVcns, TAG_NTFS);
            }

            Tree->FreedVcns = List;
            Tree->FreedVcnCapacity = Capacity;
        }

        Tree->FreedVcns[Tree->FreedVcnCount] = Node->VCN;
        Tree->FreedVcnCount++;
    }

    /* Kept until the tree goes, so keys that came from it can still name it */
    Node->NextBuried = Tree->Graveyard;
    Tree->Graveyard = Node;

    return STATUS_SUCCESS;
}

/**
* @name NtfsSplitNode
*
* Splits a full index buffer the way ntfs.sys does. The median is the first
* entry whose end reaches half of the buffer, or the one before it when only
* the end marker follows. Pending, the key that just arrived, never counts.
* Node keeps the lower half; the upper half goes to a new node.
*/
static
NTSTATUS
NtfsSplitNode(
    _Inout_ PNTFS_INDEX_EDIT Edit,
    _Inout_ PB_TREE_FILENAME_NODE Node,
    _In_opt_ PB_TREE_KEY Pending,
    _Out_ PB_TREE_KEY *Median,
    _Out_ PB_TREE_FILENAME_NODE *Right)
{
    ULONG Half = (Edit->BufferSize - FIELD_OFFSET(INDEX_BUFFER, Header)) / 2;
    ULONG End = NTFS_INDEX_ENTRY_START;
    PB_TREE_KEY Key;
    PB_TREE_KEY Previous = NULL;
    PB_TREE_KEY Candidate = NULL;
    PB_TREE_KEY LeftEnd;
    PB_TREE_FILENAME_NODE NewNode;

    *Median = NULL;
    *Right = NULL;

    for (Key = Node->FirstKey; Key != NULL && !NtfsIsEnd(Key); Key = Key->NextKey)
    {
        if (Key == Pending)
            continue;

        End += NtfsEntryLength(Key, Key->LesserChild != NULL);
        if (End >= Half)
        {
            Candidate = Key;
            break;
        }

        Previous = Key;
    }

    if (Candidate != NULL)
    {
        PB_TREE_KEY Next = Candidate->NextKey;

        if (Next == Pending && Next != NULL)
            Next = Next->NextKey;

        if (Next == NULL || NtfsIsEnd(Next))
            Candidate = Previous;
    }

    if (Candidate == NULL || Candidate == Node->FirstKey)
    {
        DPRINT1("Index buffer VCN %I64u has no key to split at\n", Node->VCN);
        return STATUS_FILE_CORRUPT_ERROR;
    }

    NewNode = ExAllocatePoolWithTag(NonPagedPool, sizeof(*NewNode), TAG_NTFS);
    if (NewNode == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(NewNode, sizeof(*NewNode));
    NewNode->DiskNeedsUpdating = TRUE;

    LeftEnd = CreateDummyKey(Candidate->LesserChild != NULL);
    if (LeftEnd == NULL)
    {
        ExFreePoolWithTag(NewNode, TAG_NTFS);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    /* The median's subtree now holds the largest keys of the left node */
    LeftEnd->LesserChild = Candidate->LesserChild;

    NewNode->FirstKey = Candidate->NextKey;
    NtfsPreviousKey(Node, Candidate)->NextKey = LeftEnd;

    Candidate->NextKey = NULL;
    Candidate->LesserChild = Node;

    Node->KeyCount = CountBTreeKeys(Node->FirstKey);
    Node->DiskNeedsUpdating = TRUE;
    NewNode->KeyCount = CountBTreeKeys(NewNode->FirstKey);

    *Median = Candidate;
    *Right = NewNode;

    return STATUS_SUCCESS;
}

/**
* @name NtfsInsertBelow
*
* Puts Key into the leaf where it sorts under Node, splitting full buffers on
* the way back up. A split of Node itself is handed to the caller through
* Median and Right; the root is never split here.
*/
static
NTSTATUS
NtfsInsertBelow(
    _Inout_ PNTFS_INDEX_EDIT Edit,
    _Inout_ PB_TREE_FILENAME_NODE Node,
    _Inout_ PB_TREE_KEY Key,
    _In_ ULONG Depth,
    _Out_ PB_TREE_KEY *Median,
    _Out_ PB_TREE_FILENAME_NODE *Right)
{
    PB_TREE_KEY Current;
    PB_TREE_KEY Pending;
    NTSTATUS Status;

    *Median = NULL;
    *Right = NULL;

    if (Depth > NTFS_INDEX_MAX_DEPTH)
        return STATUS_FILE_CORRUPT_ERROR;

    for (Current = Node->FirstKey; Current != NULL; Current = Current->NextKey)
    {
        LONG Order;

        if (NtfsIsEnd(Current))
            break;

        Order = CompareTreeKeys(Key, Current, Edit->CaseSensitive, Edit->Tree->UpCaseTable);
        if (Order == 0)
        {
            DPRINT1("'%.*S' is already in the index (file reference 0x%I64x)\n",
                    Key->IndexEntry->FileName.NameLength,
                    Key->IndexEntry->FileName.Name,
                    Current->IndexEntry->Data.Directory.IndexedFile);
            return STATUS_OBJECT_NAME_COLLISION;
        }

        if (Order < 0)
            break;
    }

    if (Current == NULL)
        return STATUS_FILE_CORRUPT_ERROR;

    if (Current->LesserChild != NULL)
    {
        PB_TREE_KEY ChildMedian;
        PB_TREE_FILENAME_NODE ChildRight;

        Status = NtfsInsertBelow(Edit, Current->LesserChild, Key, Depth + 1, &ChildMedian, &ChildRight);
        if (!NT_SUCCESS(Status) || ChildMedian == NULL)
            return Status;

        /* The promoted key goes before the entry that pointed at the split buffer */
        NtfsLinkKeyBefore(Node, Current, ChildMedian);
        Current->LesserChild = ChildRight;
        Pending = ChildMedian;
    }
    else
    {
        NtfsLinkKeyBefore(Node, Current, Key);
        Pending = Key;
    }

    if (Node != Edit->Tree->RootNode && NtfsNodeBytes(Node) > NtfsBufferCapacity(Edit))
        return NtfsSplitNode(Edit, Node, Pending, Median, Right);

    return STATUS_SUCCESS;
}

/* Splits any buffer a removal left too full, bottom up */
static
NTSTATUS
NtfsSplitOverfull(
    _Inout_ PNTFS_INDEX_EDIT Edit,
    _Inout_ PB_TREE_FILENAME_NODE Node,
    _In_ ULONG Depth,
    _Out_ PB_TREE_KEY *Median,
    _Out_ PB_TREE_FILENAME_NODE *Right)
{
    PB_TREE_KEY Current;
    PB_TREE_KEY Next;
    NTSTATUS Status;

    *Median = NULL;
    *Right = NULL;

    if (Depth > NTFS_INDEX_MAX_DEPTH)
        return STATUS_FILE_CORRUPT_ERROR;

    for (Current = Node->FirstKey; Current != NULL; Current = Next)
    {
        Next = Current->NextKey;

        if (Current->LesserChild != NULL)
        {
            PB_TREE_KEY ChildMedian;
            PB_TREE_FILENAME_NODE ChildRight;

            Status = NtfsSplitOverfull(Edit, Current->LesserChild, Depth + 1, &ChildMedian, &ChildRight);
            if (!NT_SUCCESS(Status))
                return Status;

            if (ChildMedian != NULL)
            {
                NtfsLinkKeyBefore(Node, Current, ChildMedian);
                Current->LesserChild = ChildRight;
            }
        }
    }

    if (Node != Edit->Tree->RootNode && NtfsNodeBytes(Node) > NtfsBufferCapacity(Edit))
        return NtfsSplitNode(Edit, Node, NULL, Median, Right);

    return STATUS_SUCCESS;
}

static
NTSTATUS
NtfsInsertFromTop(
    _Inout_ PNTFS_INDEX_EDIT Edit,
    _Inout_ PB_TREE_KEY Key)
{
    PB_TREE_KEY Median;
    PB_TREE_FILENAME_NODE Right;

    return NtfsInsertBelow(Edit, Edit->Tree->RootNode, Key, 0, &Median, &Right);
}

/* Puts back the keys a prune took out */
static
NTSTATUS
NtfsReinsertRequeued(
    _Inout_ PNTFS_INDEX_EDIT Edit)
{
    NTSTATUS Status = STATUS_SUCCESS;
    ULONG Index;

    for (Index = 0; Index < Edit->RequeueCount; Index++)
    {
        PB_TREE_KEY Key = Edit->Requeue[Index];

        if (Key == NULL)
            continue;

        Status = NtfsInsertFromTop(Edit, Key);
        if (!NT_SUCCESS(Status))
        {
            DPRINT1("Can't put '%.*S' back into the index (Status %lx)\n",
                    Key->IndexEntry->FileName.NameLength,
                    Key->IndexEntry->FileName.Name,
                    Status);
            break;
        }

        Edit->Requeue[Index] = NULL;
    }

    return Status;
}

/**
* @name NtfsPrune
*
* Path[Depth] is a buffer left with nothing in it. As ntfs.sys does, the
* buffer goes, and the entry above that pointed at it is taken out to be put
* back from the top. An end marker that pointed at it inherits the subtree of
* the entry before it, which is taken out instead. A parent left with nothing
* is pruned the same way; a root left with nothing becomes an empty leaf.
*/
static
NTSTATUS
NtfsPrune(
    _Inout_ PNTFS_INDEX_EDIT Edit,
    _In_reads_(Depth + 1) PNTFS_INDEX_STEP Path,
    _In_ ULONG Depth)
{
    NTSTATUS Status;

    while (Depth > 0)
    {
        PB_TREE_FILENAME_NODE Empty = Path[Depth].Node;
        PB_TREE_KEY Pointer = Path[Depth].Pointer;
        PB_TREE_FILENAME_NODE Parent = Path[Depth - 1].Node;
        PB_TREE_KEY Before;

        Pointer->LesserChild = NULL;
        Parent->DiskNeedsUpdating = TRUE;

        Status = NtfsBuryNode(Edit->Tree, Empty, Parent);
        if (!NT_SUCCESS(Status))
            return Status;

        if (!NtfsIsEnd(Pointer))
        {
            NtfsUnlinkKey(Parent, Pointer);
            return NtfsRequeueKey(Edit, Pointer);
        }

        Before = NtfsPreviousKey(Parent, Pointer);
        if (Before != NULL)
        {
            Pointer->LesserChild = Before->LesserChild;
            Before->LesserChild = NULL;
            NtfsUnlinkKey(Parent, Before);
            return NtfsRequeueKey(Edit, Before);
        }

        /* The parent had nothing but this pointer */
        Depth -= 1;
    }

    return STATUS_SUCCESS;
}

/* Finds a buffer below the root holding nothing at all */
static
BOOLEAN
NtfsFindEmptyLeaf(
    _In_ PB_TREE_FILENAME_NODE Node,
    _Inout_updates_(NTFS_INDEX_MAX_DEPTH + 1) PNTFS_INDEX_STEP Path,
    _In_ ULONG Depth,
    _Out_ PULONG FoundDepth)
{
    PB_TREE_KEY Key;

    if (Depth > 0 && NtfsIsEmptyLeaf(Node))
    {
        *FoundDepth = Depth;
        return TRUE;
    }

    if (Depth == NTFS_INDEX_MAX_DEPTH)
        return FALSE;

    for (Key = Node->FirstKey; Key != NULL; Key = Key->NextKey)
    {
        if (Key->LesserChild == NULL)
            continue;

        Path[Depth + 1].Node = Key->LesserChild;
        Path[Depth + 1].Pointer = Key;

        if (NtfsFindEmptyLeaf(Key->LesserChild, Path, Depth + 1, FoundDepth))
            return TRUE;
    }

    return FALSE;
}

/* Prunes empty buffers an older driver left in the tree; ntfs.sys never has them */
static
NTSTATUS
NtfsPruneEmptyLeaves(
    _Inout_ PNTFS_INDEX_EDIT Edit)
{
    NTFS_INDEX_STEP Path[NTFS_INDEX_MAX_DEPTH + 1];
    ULONG Round;
    NTSTATUS Status;

    for (Round = 0; Round < 1024; Round++)
    {
        ULONG Depth;

        Path[0].Node = Edit->Tree->RootNode;
        Path[0].Pointer = NULL;

        if (!NtfsFindEmptyLeaf(Edit->Tree->RootNode, Path, 0, &Depth))
            return NtfsReinsertRequeued(Edit);

        DPRINT1("Pruning empty index buffer VCN %I64u\n", Path[Depth].Node->VCN);

        Status = NtfsPrune(Edit, Path, Depth);
        if (!NT_SUCCESS(Status))
            return Status;

        Status = NtfsReinsertRequeued(Edit);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    return STATUS_FILE_CORRUPT_ERROR;
}

static
VOID
NtfsEndEdit(
    _Inout_ PNTFS_INDEX_EDIT Edit)
{
    ULONG Index;

    /* Keys still waiting were never put back; they are lost from this copy only */
    for (Index = 0; Index < Edit->RequeueCount; Index++)
    {
        if (Edit->Requeue[Index] != NULL)
            DestroyBTreeKey(Edit->Requeue[Index]);
    }

    if (Edit->Requeue != NULL)
        ExFreePoolWithTag(Edit->Requeue, TAG_NTFS);
}

/**
* @name NtfsInsertIndexKey
*
* Adds a name to an index tree in memory, splitting buffers as ntfs.sys does.
* Nothing is written; see NtfsWriteIndexTree().
*/
NTSTATUS
NtfsInsertIndexKey(
    _Inout_ PB_TREE Tree,
    _In_ ULONGLONG FileReference,
    _In_ PFILENAME_ATTRIBUTE FileNameAttribute,
    _In_ BOOLEAN CaseSensitive,
    _In_ ULONG BufferSize)
{
    NTFS_INDEX_EDIT Edit;
    PB_TREE_KEY Key;
    NTSTATUS Status;

    RtlZeroMemory(&Edit, sizeof(Edit));
    Edit.Tree = Tree;
    Edit.BufferSize = BufferSize;
    Edit.CaseSensitive = CaseSensitive;

    Status = NtfsPruneEmptyLeaves(&Edit);
    if (!NT_SUCCESS(Status))
    {
        NtfsEndEdit(&Edit);
        return Status;
    }

    Key = CreateBTreeKeyFromFilename(FileReference, FileNameAttribute);
    if (Key == NULL)
    {
        NtfsEndEdit(&Edit);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Status = NtfsInsertFromTop(&Edit, Key);
    if (!NT_SUCCESS(Status))
        DestroyBTreeKey(Key);

    NtfsEndEdit(&Edit);
    return Status;
}

/**
* @name NtfsRemoveIndexKey
*
* Takes a name out of an index tree in memory, as ntfs.sys does: an entry in
* a leaf just goes; an entry with a subtree is replaced by the largest name
* of that subtree. Buffers left empty are pruned. Nothing is merged.
*/
NTSTATUS
NtfsRemoveIndexKey(
    _Inout_ PB_TREE Tree,
    _In_ PFILENAME_ATTRIBUTE FileNameAttribute,
    _In_ BOOLEAN CaseSensitive,
    _In_ ULONG BufferSize)
{
    NTFS_INDEX_STEP Path[NTFS_INDEX_MAX_DEPTH + 1];
    NTFS_INDEX_EDIT Edit;
    PB_TREE_KEY SearchKey;
    PB_TREE_KEY Found = NULL;
    PB_TREE_FILENAME_NODE Node;
    PB_TREE_KEY Median;
    PB_TREE_FILENAME_NODE Right;
    ULONG Depth = 0;
    NTSTATUS Status;

    RtlZeroMemory(&Edit, sizeof(Edit));
    Edit.Tree = Tree;
    Edit.BufferSize = BufferSize;
    Edit.CaseSensitive = CaseSensitive;

    Status = NtfsPruneEmptyLeaves(&Edit);
    if (!NT_SUCCESS(Status))
        goto Quit;

    /* Only the name is compared, the reference is a placeholder */
    SearchKey = CreateBTreeKeyFromFilename(0, FileNameAttribute);
    if (SearchKey == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Quit;
    }

    Node = Tree->RootNode;
    Path[0].Node = Node;
    Path[0].Pointer = NULL;

    while (Found == NULL)
    {
        PB_TREE_KEY Current;

        for (Current = Node->FirstKey; Current != NULL; Current = Current->NextKey)
        {
            LONG Order;

            if (NtfsIsEnd(Current))
                break;

            Order = CompareTreeKeys(SearchKey, Current, CaseSensitive, Tree->UpCaseTable);
            if (Order == 0)
                Found = Current;

            if (Order <= 0)
                break;
        }

        if (Found != NULL)
            break;

        if (Current == NULL || Current->LesserChild == NULL || Depth == NTFS_INDEX_MAX_DEPTH)
        {
            Status = (Current == NULL || Depth == NTFS_INDEX_MAX_DEPTH) ? STATUS_FILE_CORRUPT_ERROR : STATUS_OBJECT_NAME_NOT_FOUND;
            break;
        }

        Depth++;
        Path[Depth].Node = Current->LesserChild;
        Path[Depth].Pointer = Current;
        Node = Current->LesserChild;
    }

    DestroyBTreeKey(SearchKey);

    if (Found == NULL)
        goto Quit;

    if (Found->LesserChild == NULL)
    {
        NtfsUnlinkKey(Node, Found);
        DestroyBTreeKey(Found);

        if (Depth > 0 && NtfsIsEmptyLeaf(Node))
            Status = NtfsPrune(&Edit, Path, Depth);
    }
    else
    {
        ULONG FoundDepth = Depth;
        PB_TREE_FILENAME_NODE Leaf = Found->LesserChild;
        PB_TREE_KEY Last;
        PB_TREE_KEY Replacement;

        Depth++;
        Path[Depth].Node = Leaf;
        Path[Depth].Pointer = Found;

        /* The largest name below Found sits at the far right of its subtree */
        for (Last = NtfsLastKey(Leaf); Last != NULL && Last->LesserChild != NULL; Last = NtfsLastKey(Leaf))
        {
            if (Depth == NTFS_INDEX_MAX_DEPTH)
            {
                Status = STATUS_FILE_CORRUPT_ERROR;
                goto Quit;
            }

            Depth++;
            Path[Depth].Node = Last->LesserChild;
            Path[Depth].Pointer = Last;
            Leaf = Last->LesserChild;
        }

        Replacement = (Last != NULL) ? NtfsPreviousKey(Leaf, Last) : NULL;
        if (Replacement == NULL || Replacement->LesserChild != NULL)
        {
            DPRINT1("Subtree under '%.*S' holds no names\n", Found->IndexEntry->FileName.NameLength, Found->IndexEntry->FileName.Name);
            Status = STATUS_FILE_CORRUPT_ERROR;
            goto Quit;
        }

        NtfsUnlinkKey(Leaf, Replacement);

        /* The replacement takes Found's place and its subtree */
        Replacement->LesserChild = Found->LesserChild;
        Found->LesserChild = NULL;
        NtfsLinkKeyBefore(Node, Found, Replacement);
        NtfsUnlinkKey(Node, Found);
        Path[FoundDepth + 1].Pointer = Replacement;
        DestroyBTreeKey(Found);

        if (NtfsIsEmptyLeaf(Leaf))
            Status = NtfsPrune(&Edit, Path, Depth);
    }

    /* A longer replacement can overfill its buffer */
    if (NT_SUCCESS(Status))
        Status = NtfsSplitOverfull(&Edit, Tree->RootNode, 0, &Median, &Right);

    if (NT_SUCCESS(Status))
        Status = NtfsReinsertRequeued(&Edit);

Quit:
    NtfsEndEdit(&Edit);
    return Status;
}

/* Pushes the root's entries down into a new buffer, leaving the root an end marker */
static
NTSTATUS
NtfsPushRoot(
    _Inout_ PNTFS_INDEX_EDIT Edit)
{
    PB_TREE_KEY Median;
    PB_TREE_FILENAME_NODE Right;
    NTSTATUS Status;

    Status = DemoteBTreeRoot(Edit->Tree);
    if (!NT_SUCCESS(Status))
        return Status;

    /* A root bigger than a buffer can't move down whole */
    return NtfsSplitOverfull(Edit, Edit->Tree->RootNode, 0, &Median, &Right);
}

/* DISK *********************************************************************/

/* Reads or writes Length bytes at Offset of a stream through its map */
static
NTSTATUS
NtfsTransferThroughMap(
    _In_ PDEVICE_EXTENSION Vcb,
    _In_ PLARGE_MCB Mcb,
    _In_ ULONGLONG Offset,
    _Inout_updates_bytes_(Length) PUCHAR Buffer,
    _In_ ULONG Length,
    _In_ BOOLEAN Write)
{
    ULONG ClusterSize = Vcb->NtfsInfo.BytesPerCluster;
    NTSTATUS Status = STATUS_SUCCESS;

    while (Length != 0)
    {
        LONGLONG Lcn;
        LONGLONG Count;
        ULONG Within = (ULONG)(Offset % ClusterSize);
        ULONG Chunk;

        if (!FsRtlLookupLargeMcbEntry(Mcb, Offset / ClusterSize, &Lcn, &Count, NULL, NULL, NULL) || Lcn == -1)
            return STATUS_FILE_CORRUPT_ERROR;

        Chunk = (ULONG)min((ULONGLONG)Length, (ULONGLONG)Count * ClusterSize - Within);

        if (Write)
            Status = NtfsWriteDisk(Vcb->StorageDevice, Lcn * ClusterSize + Within, Chunk, Vcb->NtfsInfo.BytesPerSector, Buffer);
        else
            Status = NtfsReadDisk(Vcb->StorageDevice, Lcn * ClusterSize + Within, Chunk, Vcb->NtfsInfo.BytesPerSector, Buffer, FALSE);

        if (!NT_SUCCESS(Status))
            return Status;

        Offset += Chunk;
        Buffer += Chunk;
        Length -= Chunk;
    }

    return Status;
}

/* VCNs of index buffers count clusters, or sectors when a buffer is smaller than a cluster */
static
ULONG
NtfsVcnsPerBuffer(
    _In_ PDEVICE_EXTENSION Vcb,
    _In_ ULONG BufferSize)
{
    if (BufferSize < Vcb->NtfsInfo.BytesPerCluster)
        return BufferSize / Vcb->NtfsInfo.BytesPerSector;

    return BufferSize / Vcb->NtfsInfo.BytesPerCluster;
}

static
NTSTATUS
NtfsWriteNode(
    _In_ PDEVICE_EXTENSION Vcb,
    _In_ PLARGE_MCB AllocationMap,
    _In_ PB_TREE_FILENAME_NODE Node,
    _In_ ULONG BufferSize)
{
    PB_TREE_KEY Key;
    PINDEX_BUFFER Buffer;
    BOOLEAN HasChildren = FALSE;
    NTSTATUS Status;

    for (Key = Node->FirstKey; Key != NULL; Key = Key->NextKey)
    {
        if (Key->LesserChild != NULL)
        {
            SetIndexEntryVCN(Key->IndexEntry, Key->LesserChild->VCN);
            HasChildren = TRUE;
        }
    }

    Buffer = ExAllocatePoolWithTag(NonPagedPool, BufferSize, TAG_NTFS);
    if (Buffer == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = CreateIndexBufferFromBTreeNode(Vcb, Node, BufferSize, HasChildren, Buffer);
    if (NT_SUCCESS(Status))
    {
        Status = NtfsTransferThroughMap(Vcb,
                                        AllocationMap,
                                        GetAllocationOffsetFromVCN(Vcb, BufferSize, Node->VCN),
                                        (PUCHAR)Buffer,
                                        BufferSize,
                                        TRUE);
    }

    ExFreePoolWithTag(Buffer, TAG_NTFS);

    if (NT_SUCCESS(Status))
        Node->DiskNeedsUpdating = FALSE;
    else
        DPRINT1("Index buffer VCN %I64u didn't reach the disk (Status %lx)\n", Node->VCN, Status);

    return Status;
}

/* Builds the $INDEX_ROOT value for the tree, keeping the old root's header */
static
NTSTATUS
NtfsBuildRootValue(
    _In_ PB_TREE Tree,
    _In_ PINDEX_ROOT_ATTRIBUTE OldRoot,
    _Outptr_ PINDEX_ROOT_ATTRIBUTE *NewRoot,
    _Out_ PULONG Length)
{
    PINDEX_ROOT_ATTRIBUTE Root;
    PB_TREE_KEY Key;
    PUCHAR Entry;
    ULONG Bytes = NtfsNodeBytes(Tree->RootNode);
    BOOLEAN Large = FALSE;

    *Length = FIELD_OFFSET(INDEX_ROOT_ATTRIBUTE, Header) + sizeof(INDEX_HEADER_ATTRIBUTE) + Bytes;

    Root = ExAllocatePoolWithTag(NonPagedPool, *Length, TAG_NTFS);
    if (Root == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(Root, *Length);
    RtlCopyMemory(Root, OldRoot, FIELD_OFFSET(INDEX_ROOT_ATTRIBUTE, Header));

    Entry = (PUCHAR)&Root->Header + sizeof(INDEX_HEADER_ATTRIBUTE);
    for (Key = Tree->RootNode->FirstKey; Key != NULL; Key = Key->NextKey)
    {
        if (Key->LesserChild != NULL)
        {
            SetIndexEntryVCN(Key->IndexEntry, Key->LesserChild->VCN);
            Large = TRUE;
        }

        RtlCopyMemory(Entry, Key->IndexEntry, Key->IndexEntry->Length);
        Entry += Key->IndexEntry->Length;
    }

    Root->Header.FirstEntryOffset = sizeof(INDEX_HEADER_ATTRIBUTE);
    Root->Header.TotalSizeOfEntries = sizeof(INDEX_HEADER_ATTRIBUTE) + Bytes;
    Root->Header.AllocatedSize = Root->Header.TotalSizeOfEntries;
    Root->Header.Flags = Large ? INDEX_ROOT_LARGE : INDEX_ROOT_SMALL;

    *NewRoot = Root;
    return STATUS_SUCCESS;
}

/* Collects every buffer of the tree with its depth */
static
NTSTATUS
NtfsListNodes(
    _In_ PB_TREE_FILENAME_NODE Node,
    _In_ ULONG Depth,
    _Inout_ PNTFS_INDEX_WRITE *Table,
    _Inout_ PULONG Count,
    _Inout_ PULONG Capacity)
{
    PB_TREE_KEY Key;
    NTSTATUS Status;

    if (Depth > NTFS_INDEX_MAX_DEPTH)
        return STATUS_FILE_CORRUPT_ERROR;

    if (*Count == *Capacity)
    {
        ULONG NewCapacity = *Capacity ? *Capacity * 2 : 16;
        PNTFS_INDEX_WRITE NewTable;

        NewTable = ExAllocatePoolWithTag(NonPagedPool, NewCapacity * sizeof(*NewTable), TAG_NTFS);
        if (NewTable == NULL)
            return STATUS_INSUFFICIENT_RESOURCES;

        if (*Table != NULL)
        {
            RtlCopyMemory(NewTable, *Table, *Count * sizeof(*NewTable));
            ExFreePoolWithTag(*Table, TAG_NTFS);
        }

        *Table = NewTable;
        *Capacity = NewCapacity;
    }

    RtlZeroMemory(&(*Table)[*Count], sizeof(**Table));
    (*Table)[*Count].Node = Node;
    (*Table)[*Count].Depth = Depth;
    (*Table)[*Count].New = (Depth > 0 && !Node->HasValidVCN);
    (*Count)++;

    for (Key = Node->FirstKey; Key != NULL; Key = Key->NextKey)
    {
        if (Key->LesserChild != NULL)
        {
            Status = NtfsListNodes(Key->LesserChild, Depth + 1, Table, Count, Capacity);
            if (!NT_SUCCESS(Status))
                return Status;
        }
    }

    return STATUS_SUCCESS;
}

/* TRUE when Holder carries a key that came from Source */
static
BOOLEAN
NtfsHoldsKeyFrom(
    _In_ PB_TREE_FILENAME_NODE Holder,
    _In_ PB_TREE_FILENAME_NODE Source)
{
    PB_TREE_KEY Key;

    for (Key = Holder->FirstKey; Key != NULL; Key = Key->NextKey)
    {
        PB_TREE_FILENAME_NODE Home = Key->Home;
        ULONG Hops = 0;

        if (NtfsIsEnd(Key))
            continue;

        /* A buried home lives on through the buffer that pointed at it */
        while (Home != NULL && Home->BuriedUnder != NULL && Hops < NTFS_INDEX_MAX_DEPTH)
        {
            Home = Home->BuriedUnder;
            Hops++;
        }

        if (Home == Source)
            return TRUE;
    }

    return FALSE;
}

/**
* @name NtfsNextWrite
*
* Picks the next changed buffer to write. A buffer that gives keys away waits
* until every changed buffer that took one of them is written, so a crash
* between writes leaves a name twice rather than not at all. Ties, and the
* rare cycle, go to the buffer nearest the root.
*/
static
LONG
NtfsNextWrite(
    _In_reads_(Count) PNTFS_INDEX_WRITE Table,
    _In_ ULONG Count)
{
    LONG Best = -1;
    LONG Fallback = -1;
    ULONG Index;

    for (Index = 0; Index < Count; Index++)
    {
        ULONG Other;
        BOOLEAN Ready = TRUE;

        if (Table[Index].Done || Table[Index].New || !Table[Index].Node->DiskNeedsUpdating)
            continue;

        if (Fallback < 0 || Table[Index].Depth < Table[Fallback].Depth)
            Fallback = Index;

        for (Other = 0; Other < Count && Ready; Other++)
        {
            if (Other == Index || Table[Other].Done || Table[Other].New || !Table[Other].Node->DiskNeedsUpdating)
                continue;

            if (NtfsHoldsKeyFrom(Table[Other].Node, Table[Index].Node))
                Ready = FALSE;
        }

        if (Ready && (Best < 0 || Table[Index].Depth < Table[Best].Depth))
            Best = Index;
    }

    return (Best >= 0) ? Best : Fallback;
}

/* Reads the $I30 bitmap into a ULONG aligned buffer one ULONG longer than asked */
static
NTSTATUS
NtfsLoadIndexBitmap(
    _In_ PNTFS_RECORD_SET Set,
    _In_ PNTFS_ATTR_ID BitmapId,
    _In_ ULONG Bytes,
    _Outptr_result_bytebuffer_(Bytes) PUCHAR *Bitmap)
{
    PDEVICE_EXTENSION Vcb = Set->Vcb;
    PNTFS_ATTR_RECORD Attribute;
    ULONG SlotIndex;
    ULONG Offset;
    PUCHAR Buffer;
    NTSTATUS Status = STATUS_SUCCESS;

    if (!NtfsRecordSetLocate(Set, BitmapId, TRUE, &SlotIndex, &Offset))
        return STATUS_FILE_CORRUPT_ERROR;

    Attribute = NtfsRecordSetAttribute(Set, SlotIndex, Offset);

    Buffer = ExAllocatePoolWithTag(NonPagedPool, ROUND_UP(Bytes, Vcb->NtfsInfo.BytesPerCluster) + sizeof(ULONG), TAG_NTFS);
    if (Buffer == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(Buffer, ROUND_UP(Bytes, Vcb->NtfsInfo.BytesPerCluster) + sizeof(ULONG));

    if (!Attribute->IsNonResident)
    {
        RtlCopyMemory(Buffer,
                      (PUCHAR)Attribute + Attribute->Resident.ValueOffset,
                      min(Bytes, Attribute->Resident.ValueLength));
    }
    else
    {
        LARGE_MCB Mcb;
        ULONG Existing = (ULONG)min((ULONGLONG)Bytes, (ULONGLONG)Attribute->NonResident.DataSize);

        Status = NtfsRecordSetMapStream(Set, BitmapId, &Mcb);
        if (NT_SUCCESS(Status))
        {
            if (Existing != 0)
            {
                Status = NtfsTransferThroughMap(Vcb,
                                                &Mcb,
                                                0,
                                                Buffer,
                                                ROUND_UP(Existing, Vcb->NtfsInfo.BytesPerSector),
                                                FALSE);
                RtlZeroMemory(Buffer + Existing, ROUND_UP(Bytes, Vcb->NtfsInfo.BytesPerCluster) - Existing);
            }

            FsRtlUninitializeLargeMcb(&Mcb);
        }
    }

    if (!NT_SUCCESS(Status))
    {
        ExFreePoolWithTag(Buffer, TAG_NTFS);
        return Status;
    }

    *Bitmap = Buffer;
    return STATUS_SUCCESS;
}

/* Puts the bitmap into the set: in the record if resident, on disk if not */
static
NTSTATUS
NtfsStoreIndexBitmap(
    _Inout_ PNTFS_RECORD_SET Set,
    _In_ PNTFS_ATTR_ID BitmapId,
    _In_reads_bytes_(Bytes) PUCHAR Bitmap,
    _In_ ULONG Bytes)
{
    PDEVICE_EXTENSION Vcb = Set->Vcb;
    PNTFS_ATTR_RECORD Attribute;
    ULONG SlotIndex;
    ULONG Offset;
    NTSTATUS Status;

    if (!NtfsRecordSetLocate(Set, BitmapId, TRUE, &SlotIndex, &Offset))
        return STATUS_FILE_CORRUPT_ERROR;

    Attribute = NtfsRecordSetAttribute(Set, SlotIndex, Offset);

    if (!Attribute->IsNonResident)
    {
        RtlCopyMemory((PUCHAR)Attribute + Attribute->Resident.ValueOffset,
                      Bitmap,
                      min(Bytes, Attribute->Resident.ValueLength));
        Set->Slots[SlotIndex].Dirty = TRUE;
        return STATUS_SUCCESS;
    }
    else
    {
        LARGE_MCB Mcb;

        Status = NtfsRecordSetMapStream(Set, BitmapId, &Mcb);
        if (!NT_SUCCESS(Status))
            return Status;

        Status = NtfsTransferThroughMap(Vcb, &Mcb, 0, Bitmap, ROUND_UP(Bytes, Vcb->NtfsInfo.BytesPerSector), TRUE);
        FsRtlUninitializeLargeMcb(&Mcb);
        return Status;
    }
}

/* Adds an empty $INDEX_ALLOCATION and an 8 byte $BITMAP, as ntfs.sys does on the first push */
static
NTSTATUS
NtfsAddIndexStreams(
    _Inout_ PNTFS_RECORD_SET Set,
    _In_ PNTFS_ATTR_ID AllocationId,
    _In_ PNTFS_ATTR_ID BitmapId)
{
    UCHAR Buffer[0x60];
    PNTFS_ATTR_RECORD Attribute = (PNTFS_ATTR_RECORD)Buffer;
    ULONG NameBytes = AllocationId->NameLength * sizeof(WCHAR);
    ULONG SlotIndex;
    ULONG Offset;
    NTSTATUS Status;

    if (!NtfsRecordSetLocate(Set, AllocationId, TRUE, &SlotIndex, &Offset))
    {
        ULONG PairsOffset = ALIGN_UP_BY(FIELD_OFFSET(NTFS_ATTR_RECORD, NonResident.CompressedSize) + NameBytes, ATTR_RECORD_ALIGNMENT);

        RtlZeroMemory(Buffer, sizeof(Buffer));
        Attribute->Type = AttributeIndexAllocation;
        Attribute->Length = ALIGN_UP_BY(PairsOffset + 1, ATTR_RECORD_ALIGNMENT);
        Attribute->IsNonResident = TRUE;
        Attribute->NameLength = AllocationId->NameLength;
        Attribute->NameOffset = FIELD_OFFSET(NTFS_ATTR_RECORD, NonResident.CompressedSize);
        Attribute->NonResident.HighestVCN = (ULONGLONG)-1;
        Attribute->NonResident.MappingPairsOffset = (USHORT)PairsOffset;
        RtlCopyMemory(Buffer + Attribute->NameOffset, AllocationId->Name, NameBytes);

        Status = NtfsRecordSetInsertAttribute(Set, Attribute);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    if (!NtfsRecordSetLocate(Set, BitmapId, TRUE, &SlotIndex, &Offset))
    {
        ULONG NameOffset = FIELD_OFFSET(NTFS_ATTR_RECORD, Resident.Reserved) + sizeof(UCHAR);
        ULONG ValueOffset = ALIGN_UP_BY(NameOffset + NameBytes, ATTR_RECORD_ALIGNMENT);

        RtlZeroMemory(Buffer, sizeof(Buffer));
        Attribute->Type = AttributeBitmap;
        Attribute->Length = ALIGN_UP_BY(ValueOffset + sizeof(ULONGLONG), ATTR_RECORD_ALIGNMENT);
        Attribute->NameLength = BitmapId->NameLength;
        Attribute->NameOffset = (USHORT)NameOffset;
        Attribute->Resident.ValueLength = sizeof(ULONGLONG);
        Attribute->Resident.ValueOffset = (USHORT)ValueOffset;
        RtlCopyMemory(Buffer + NameOffset, BitmapId->Name, NameBytes);

        Status = NtfsRecordSetInsertAttribute(Set, Attribute);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    return STATUS_SUCCESS;
}

/**
* @name NtfsIndexGrowth
*
* Buffers $INDEX_ALLOCATION grows by: a quarter of what it holds, as a power
* of two from 1 to 64, and never less than a cluster's worth.
*/
static
ULONG
NtfsIndexGrowth(
    _In_ PDEVICE_EXTENSION Vcb,
    _In_ ULONGLONG AllocationBytes,
    _In_ ULONG BufferSize)
{
    ULONGLONG Quarter = (AllocationBytes / 4) / BufferSize;
    ULONG Growth = 1;

    if (AllocationBytes >= 0x100000000ULL)
        return 64;

    while (Growth < Quarter && Growth < 64)
        Growth <<= 1;

    if (BufferSize < Vcb->NtfsInfo.BytesPerCluster)
        Growth = max(Growth, Vcb->NtfsInfo.BytesPerCluster / BufferSize);

    return Growth;
}

/**
* @name NtfsWriteIndexTree
*
* Writes a changed $I30 tree. New buffers take the lowest clear bit of the
* index bitmap, growing $INDEX_ALLOCATION and $BITMAP when none is left. The
* root moves down into a buffer when it no longer fits and is at least 5/16 of
* a record. Without a log, writes go in an order where a crash can repeat a
* name but not lose one: new buffers, the bitmap and allocation, then changed
* buffers and the root with takers before givers, then freed bits last.
*
* @param Set
* Record set of the directory. Committed here.
*/
NTSTATUS
NtfsWriteIndexTree(
    _Inout_ PNTFS_RECORD_SET Set,
    _Inout_ PB_TREE Tree,
    _In_ ULONG BufferSize)
{
    PDEVICE_EXTENSION Vcb = Set->Vcb;
    NTFS_INDEX_EDIT Edit;
    NTFS_ATTR_ID RootId;
    NTFS_ATTR_ID AllocationId;
    NTFS_ATTR_ID BitmapId;
    PNTFS_INDEX_WRITE Table = NULL;
    ULONG Count = 0;
    ULONG Capacity = 0;
    PINDEX_ROOT_ATTRIBUTE OldRoot = NULL;
    PINDEX_ROOT_ATTRIBUTE NewRoot = NULL;
    ULONG NewRootLength;
    PUCHAR Bitmap = NULL;
    ULONG BitmapBytes = 0;
    RTL_BITMAP Bits;
    LARGE_MCB AllocationMap;
    BOOLEAN MapLoaded = FALSE;
    BOOLEAN HasAllocation;
    BOOLEAN RootWritten = FALSE;
    ULONG VcnsPerBuffer = NtfsVcnsPerBuffer(Vcb, BufferSize);
    ULONG SlotIndex;
    ULONG Offset;
    ULONG Index;
    PNTFS_ATTR_RECORD Attribute;
    NTSTATUS Status;

    RtlZeroMemory(&Edit, sizeof(Edit));
    Edit.Tree = Tree;
    Edit.BufferSize = BufferSize;

    NtfsAttrIdInit(&RootId, AttributeIndexRoot, L"$I30", 4);
    NtfsAttrIdInit(&AllocationId, AttributeIndexAllocation, L"$I30", 4);
    NtfsAttrIdInit(&BitmapId, AttributeBitmap, L"$I30", 4);

    Status = NtfsFinishShapes(Tree->RootNode, 0);
    if (!NT_SUCCESS(Status))
        return Status;

    if (!NtfsRecordSetLocate(Set, &RootId, TRUE, &SlotIndex, &Offset))
        return STATUS_FILE_CORRUPT_ERROR;

    Attribute = NtfsRecordSetAttribute(Set, SlotIndex, Offset);
    OldRoot = ExAllocatePoolWithTag(NonPagedPool, Attribute->Resident.ValueLength, TAG_NTFS);
    if (OldRoot == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlCopyMemory(OldRoot, (PUCHAR)Attribute + Attribute->Resident.ValueOffset, Attribute->Resident.ValueLength);

    /* Push the root down if it won't fit and is big; otherwise room is made for it */
    {
        ULONG NewValue = FIELD_OFFSET(INDEX_ROOT_ATTRIBUTE, Header) + sizeof(INDEX_HEADER_ATTRIBUTE) + NtfsNodeBytes(Tree->RootNode);
        ULONG NewAttributeLength = ALIGN_UP_BY(Attribute->Resident.ValueOffset + NewValue, ATTR_RECORD_ALIGNMENT);
        ULONG Free = Vcb->NtfsInfo.BytesPerFileRecord - Set->Slots[SlotIndex].Record->BytesInUse;

        if (NewAttributeLength > Attribute->Length + Free && NewAttributeLength >= NtfsMoveThreshold(Vcb))
        {
            DPRINT("Pushing the index root of record %I64u into a buffer\n", Set->BaseIndex);

            Status = NtfsPushRoot(&Edit);
            if (NT_SUCCESS(Status))
                Status = NtfsFinishShapes(Tree->RootNode, 0);
            if (!NT_SUCCESS(Status))
                goto Quit;
        }
    }

    Status = NtfsListNodes(Tree->RootNode, 0, &Table, &Count, &Capacity);
    if (!NT_SUCCESS(Status))
        goto Quit;

    HasAllocation = NtfsRecordSetLocate(Set, &AllocationId, TRUE, &SlotIndex, &Offset);

    /* Buffers need $INDEX_ALLOCATION and its bitmap */
    if (Count > 1 && !HasAllocation)
    {
        Status = NtfsAddIndexStreams(Set, &AllocationId, &BitmapId);
        if (!NT_SUCCESS(Status))
            goto Quit;

        HasAllocation = TRUE;
    }

    if (HasAllocation)
    {
        ULONGLONG AllocationBytes;
        ULONGLONG NewAllocationBytes;
        ULONG NeededBitmapBytes;

        if (!NtfsRecordSetLocate(Set, &AllocationId, TRUE, &SlotIndex, &Offset) ||
            !NtfsRecordSetLocate(Set, &BitmapId, TRUE, &SlotIndex, &Offset))
        {
            DPRINT1("Directory %I64u has $INDEX_ALLOCATION without its $BITMAP\n", Set->BaseIndex);
            Status = STATUS_FILE_CORRUPT_ERROR;
            goto Quit;
        }

        Attribute = NtfsRecordSetAttribute(Set, SlotIndex, Offset);
        BitmapBytes = (ULONG)AttributeDataLength(Attribute);

        NtfsRecordSetLocate(Set, &AllocationId, TRUE, &SlotIndex, &Offset);
        AllocationBytes = NtfsRecordSetAttribute(Set, SlotIndex, Offset)->NonResident.AllocatedSize;
        NewAllocationBytes = AllocationBytes;

        /* Room for every bit the new buffers might take */
        NeededBitmapBytes = BitmapBytes + (ULONG)ALIGN_UP_BY((Count + 63) / 8, sizeof(ULONGLONG));

        Status = NtfsLoadIndexBitmap(Set, &BitmapId, NeededBitmapBytes, &Bitmap);
        if (!NT_SUCCESS(Status))
            goto Quit;

        RtlInitializeBitMap(&Bits, (PULONG)Bitmap, BitmapBytes * 8);

        for (Index = 0; Index < Count; Index++)
        {
            ULONG Bit;

            if (!Table[Index].New)
                continue;

            Bit = RtlFindClearBits(&Bits, 1, 0);
            if (Bit == MAXULONG)
            {
                ULONG Growth = NtfsIndexGrowth(Vcb, NewAllocationBytes, BufferSize);
                ULONG More = (ULONG)ALIGN_UP_BY(Growth, 64) / 8;

                if (BitmapBytes + More > NeededBitmapBytes)
                {
                    Status = STATUS_FILE_CORRUPT_ERROR;
                    goto Quit;
                }

                Bit = BitmapBytes * 8;
                BitmapBytes += More;
                RtlInitializeBitMap(&Bits, (PULONG)Bitmap, BitmapBytes * 8);
            }

            if ((ULONGLONG)(Bit + 1) * BufferSize > NewAllocationBytes)
            {
                ULONG Growth = NtfsIndexGrowth(Vcb, NewAllocationBytes, BufferSize);

                NewAllocationBytes = (ULONGLONG)BufferSize * (((Bit + Growth) / Growth) * Growth);
                NewAllocationBytes = ROUND_UP(NewAllocationBytes, Vcb->NtfsInfo.BytesPerCluster);
            }

            RtlSetBit(&Bits, Bit);
            Table[Index].Node->VCN = (ULONGLONG)Bit * VcnsPerBuffer;
            Table[Index].Node->HasValidVCN = TRUE;
        }

        if (NewAllocationBytes != AllocationBytes)
        {
            Status = NtfsRecordSetResizeStream(Set, &AllocationId, NewAllocationBytes, NewAllocationBytes);
            if (!NT_SUCCESS(Status))
                goto Quit;
        }

        Status = NtfsRecordSetResizeStream(Set, &BitmapId, BitmapBytes, NTFS_KEEP_SIZE);
        if (NT_SUCCESS(Status))
            Status = NtfsStoreIndexBitmap(Set, &BitmapId, Bitmap, BitmapBytes);
        if (!NT_SUCCESS(Status))
            goto Quit;

        Status = NtfsRecordSetMapStream(Set, &AllocationId, &AllocationMap);
        if (!NT_SUCCESS(Status))
            goto Quit;

        MapLoaded = TRUE;

        /* New buffers first; nothing on disk points at them yet */
        for (Index = 0; Index < Count; Index++)
        {
            if (!Table[Index].New)
                continue;

            Status = NtfsWriteNode(Vcb, &AllocationMap, Table[Index].Node, BufferSize);
            if (!NT_SUCCESS(Status))
                goto Quit;

            Table[Index].Done = TRUE;
        }
    }

    /* Allocation, bitmap bits and anything moved to make room, root unchanged */
    Status = NtfsRecordSetCommit(Set);
    if (!NT_SUCCESS(Status))
        goto Quit;

    Status = NtfsBuildRootValue(Tree, OldRoot, &NewRoot, &NewRootLength);
    if (!NT_SUCCESS(Status))
        goto Quit;

    /* The root always counts as changed */
    Table[0].Node->DiskNeedsUpdating = TRUE;

    for (;;)
    {
        LONG Next = NtfsNextWrite(Table, Count);

        if (Next < 0)
            break;

        if (Next == 0)
        {
            Status = NtfsRecordSetResizeValue(Set, &RootId, NewRootLength);
            if (NT_SUCCESS(Status) && NtfsRecordSetLocate(Set, &RootId, TRUE, &SlotIndex, &Offset))
            {
                Attribute = NtfsRecordSetAttribute(Set, SlotIndex, Offset);
                RtlCopyMemory((PUCHAR)Attribute + Attribute->Resident.ValueOffset, NewRoot, NewRootLength);
                Set->Slots[SlotIndex].Dirty = TRUE;
                Status = NtfsRecordSetCommit(Set);
            }

            if (!NT_SUCCESS(Status))
            {
                DPRINT1("Index root of directory %I64u didn't reach the disk (Status %lx)\n", Set->BaseIndex, Status);
                goto Quit;
            }

            Tree->RootNode->DiskNeedsUpdating = FALSE;
            RootWritten = TRUE;
        }
        else
        {
            if (!MapLoaded)
            {
                Status = STATUS_FILE_CORRUPT_ERROR;
                goto Quit;
            }

            Status = NtfsWriteNode(Vcb, &AllocationMap, Table[Next].Node, BufferSize);
            if (!NT_SUCCESS(Status))
            {
                DPRINT1("Directory %I64u is half written, run chkdsk\n", Set->BaseIndex);
                goto Quit;
            }
        }

        Table[Next].Done = TRUE;
    }

    ASSERT(RootWritten);

    /* Buffers that left the tree are free once nothing points at them */
    if (Tree->FreedVcnCount != 0 && Bitmap != NULL)
    {
        ULONG HighestBefore = MAXULONG;
        ULONG HighestAfter = MAXULONG;
        BOOLEAN FreedLast = FALSE;
        ULONG Bit;

        for (Bit = 0; Bit < BitmapBytes * 8; Bit++)
        {
            if (RtlCheckBit(&Bits, Bit))
                HighestBefore = Bit;
        }

        for (Index = 0; Index < Tree->FreedVcnCount; Index++)
        {
            Bit = (ULONG)(Tree->FreedVcns[Index] / VcnsPerBuffer);
            if (Bit < BitmapBytes * 8)
            {
                RtlClearBit(&Bits, Bit);
                if (Bit == HighestBefore)
                    FreedLast = TRUE;
            }
        }

        for (Bit = 0; Bit < BitmapBytes * 8; Bit++)
        {
            if (RtlCheckBit(&Bits, Bit))
                HighestAfter = Bit;
        }

        Status = NtfsStoreIndexBitmap(Set, &BitmapId, Bitmap, BitmapBytes);

        /* Allocation shrinks only when its last buffer went and enough slack follows */
        if (NT_SUCCESS(Status) && FreedLast && NtfsRecordSetLocate(Set, &AllocationId, TRUE, &SlotIndex, &Offset))
        {
            ULONGLONG Keep = (ULONGLONG)((HighestAfter == MAXULONG) ? 0 : HighestAfter + 1) * BufferSize;
            ULONGLONG Have = NtfsRecordSetAttribute(Set, SlotIndex, Offset)->NonResident.AllocatedSize;

            Keep = ROUND_UP(Keep, Vcb->NtfsInfo.BytesPerCluster);
            if (Have > Keep + (ULONGLONG)NTFS_INDEX_TRIM_SLACK * BufferSize)
                Status = NtfsRecordSetResizeStream(Set, &AllocationId, Keep, Keep);
        }

        if (NT_SUCCESS(Status))
            Status = NtfsRecordSetCommit(Set);

        if (!NT_SUCCESS(Status))
            DPRINT1("Freed index buffers of directory %I64u stay marked in use (Status %lx)\n", Set->BaseIndex, Status);

        /* The index itself is complete; a leak here is for chkdsk */
        Status = STATUS_SUCCESS;
    }

Quit:
    if (MapLoaded)
        FsRtlUninitializeLargeMcb(&AllocationMap);
    if (Bitmap != NULL)
        ExFreePoolWithTag(Bitmap, TAG_NTFS);
    if (Table != NULL)
        ExFreePoolWithTag(Table, TAG_NTFS);
    if (NewRoot != NULL)
        ExFreePoolWithTag(NewRoot, TAG_NTFS);
    if (OldRoot != NULL)
        ExFreePoolWithTag(OldRoot, TAG_NTFS);

    NtfsEndEdit(&Edit);
    return Status;
}
