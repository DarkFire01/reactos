/*
 * PROJECT:     ReactOS Runtime Metadata
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Token lists, HCORENUM enumerators, name conversion and the read-only scope cache
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"

VOID
MdFree(
    _In_opt_ PVOID Memory)
{
    if (Memory)
        HeapFree(GetProcessHeap(), 0, Memory);
}

MdTokenList::~MdTokenList()
{
    MdFree(m_Tokens);
}

HRESULT
MdTokenList::Append(
    _In_ mdToken Token)
{
    if (m_Count == m_Capacity)
    {
        ULONG Capacity = m_Capacity ? m_Capacity * 2 : 16;
        mdToken *Tokens;

        if (m_Tokens)
            Tokens = (mdToken *)HeapReAlloc(GetProcessHeap(), 0, m_Tokens, Capacity * sizeof(mdToken));
        else
            Tokens = (mdToken *)HeapAlloc(GetProcessHeap(), 0, Capacity * sizeof(mdToken));
        if (!Tokens)
            return E_OUTOFMEMORY;

        m_Tokens = Tokens;
        m_Capacity = Capacity;
    }

    m_Tokens[m_Count++] = Token;
    return S_OK;
}

mdToken *
MdTokenList::Detach()
{
    mdToken *Tokens = m_Tokens;

    m_Tokens = nullptr;
    m_Count = 0;
    m_Capacity = 0;
    return Tokens;
}

/* An empty range makes no enumerator at all */
HRESULT
MdEnumCreateRange(
    _In_ ULONG TokenType,
    _In_ ULONG Start,
    _In_ ULONG End,
    _Out_ PMD_ENUM *Enum)
{
    PMD_ENUM NewEnum;

    *Enum = NULL;
    if (Start >= End)
        return S_OK;

    NewEnum = (PMD_ENUM)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*NewEnum));
    if (!NewEnum)
        return E_OUTOFMEMORY;

    NewEnum->TokenType = TokenType;
    NewEnum->Count = End - Start;
    NewEnum->Start = Start;
    NewEnum->End = End;
    NewEnum->Current = Start;
    *Enum = NewEnum;
    return S_OK;
}

HRESULT
MdEnumCreateList(
    _In_ ULONG TokenType,
    _Inout_ MdTokenList &List,
    _Out_ PMD_ENUM *Enum)
{
    PMD_ENUM NewEnum;

    NewEnum = (PMD_ENUM)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*NewEnum));
    if (!NewEnum)
    {
        *Enum = NULL;
        return E_OUTOFMEMORY;
    }

    NewEnum->TokenType = TokenType;
    NewEnum->Count = List.Count();
    NewEnum->End = List.Count();
    NewEnum->Dynamic = TRUE;
    NewEnum->Tokens = List.Detach();
    *Enum = NewEnum;
    return S_OK;
}

HRESULT
MdEnumFetch(
    _In_opt_ PMD_ENUM Enum,
    _In_ ULONG Max,
    _Out_writes_opt_(Max) mdToken *Tokens,
    _Out_opt_ ULONG *Fetched)
{
    ULONG Count;
    ULONG Index;

    if (!Enum)
    {
        if (Fetched)
            *Fetched = 0;
        return S_FALSE;
    }

    Count = (Enum->Current < Enum->End) ? Enum->End - Enum->Current : 0;
    if (Count > Max)
        Count = Max;

    for (Index = 0; Index < Count; Index++, Enum->Current++)
    {
        if (Enum->Dynamic)
            Tokens[Index] = Enum->Tokens[Enum->Current];
        else
            Tokens[Index] = Enum->TokenType | Enum->Current;
    }

    if (Fetched)
        *Fetched = Count;
    return Count ? S_OK : S_FALSE;
}

VOID
MdEnumDestroy(
    _In_opt_ PMD_ENUM Enum)
{
    if (!Enum)
        return;

    MdFree(Enum->Tokens);
    HeapFree(GetProcessHeap(), 0, Enum);
}

VOID
MdEnumDestroyIfEmpty(
    _Inout_ HCORENUM *Enum)
{
    PMD_ENUM Current = (PMD_ENUM)*Enum;

    if (Current && Current->Count == 0)
    {
        MdEnumDestroy(Current);
        *Enum = NULL;
    }
}

/* Empty strings report zero characters; anything that does not fit is a truncation */
HRESULT
MdCopyName(
    _In_ PCSTR Source,
    _Out_writes_opt_(Cch) LPWSTR Buffer,
    _In_ ULONG Cch,
    _Out_opt_ ULONG *Needed)
{
    int Written;

    if (!*Source)
    {
        if (Buffer && Cch)
            *Buffer = 0;
        if (Needed)
            *Needed = 0;
        return S_OK;
    }

    Written = MultiByteToWideChar(CP_UTF8, 0, Source, -1, Buffer, Cch);
    if (Written)
    {
        if (Needed)
            *Needed = Written;
        return S_OK;
    }

    if (Needed)
        *Needed = MultiByteToWideChar(CP_UTF8, 0, Source, -1, NULL, 0);
    if (Buffer && Cch)
        Buffer[Cch - 1] = 0;
    return MD_S_TRUNCATION;
}

static
PWSTR
MdToUtf16(
    _In_ PCSTR Source)
{
    int Length = MultiByteToWideChar(CP_UTF8, 0, Source, -1, NULL, 0);
    PWSTR Result;

    if (Length <= 0)
        return NULL;

    Result = (PWSTR)HeapAlloc(GetProcessHeap(), 0, (Length + 1) * sizeof(WCHAR));
    if (!Result)
        return NULL;

    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, Source, -1, Result, Length))
    {
        MdFree(Result);
        return NULL;
    }

    Result[Length] = 0;
    return Result;
}

/* "Namespace.Name", or just one part when the other is empty; the size includes the terminator */
HRESULT
MdCopyFullName(
    _In_ PCSTR Namespace,
    _In_ PCSTR Name,
    _Out_writes_opt_(Cch) LPWSTR Buffer,
    _In_ ULONG Cch,
    _Out_opt_ ULONG *Needed)
{
    PWSTR WideNamespace;
    PWSTR WideName;
    SIZE_T NamespaceLength;
    SIZE_T NameLength;
    SIZE_T Total;
    BOOL Truncated = FALSE;

    WideNamespace = MdToUtf16(Namespace);
    WideName = MdToUtf16(Name);
    if (!WideNamespace || !WideName)
    {
        MdFree(WideNamespace);
        MdFree(WideName);
        return E_OUTOFMEMORY;
    }

    NamespaceLength = wcslen(WideNamespace);
    NameLength = wcslen(WideName);
    Total = NamespaceLength + NameLength + ((NamespaceLength && NameLength) ? 1 : 0);

    if (Buffer)
    {
        if (Cch < 1)
        {
            Truncated = TRUE;
        }
        else
        {
            SIZE_T Copied = 0;
            SIZE_T Index;

            for (Index = 0; Index < NamespaceLength && Copied < Cch - 1; Index++)
                Buffer[Copied++] = WideNamespace[Index];
            if (NamespaceLength && NameLength && Copied < Cch - 1)
                Buffer[Copied++] = L'.';
            for (Index = 0; Index < NameLength && Copied < Cch - 1; Index++)
                Buffer[Copied++] = WideName[Index];
            Buffer[Copied] = 0;
            Truncated = Total > Cch - 1;
        }
    }

    if (Needed)
        *Needed = (ULONG)Total + 1;

    MdFree(WideNamespace);
    MdFree(WideName);
    return Truncated ? MD_S_TRUNCATION : S_OK;
}

PSTR
MdToUtf8(
    _In_ PCWSTR Source)
{
    SIZE_T Length = wcslen(Source);
    SIZE_T Size = Length * 3 + 1;
    PSTR Result;

    Result = (PSTR)HeapAlloc(GetProcessHeap(), 0, Size);
    if (!Result)
        return NULL;

    if (!WideCharToMultiByte(CP_UTF8, 0, Source, (int)Length + 1, Result, (int)Size, NULL, NULL))
        *Result = 0;
    return Result;
}

/* Splits at the last dot, keeping a dot that starts the simple name, as in "A..ctor" */
VOID
MdSplitName(
    _Inout_ PSTR FullName,
    _Out_ PCSTR *Namespace,
    _Out_ PCSTR *Name)
{
    PSTR Dot = strrchr(FullName, '.');

    if (!Dot || Dot == FullName)
    {
        *Namespace = NULL;
        *Name = FullName;
        return;
    }

    if (Dot[-1] == '.')
        Dot--;

    *Dot = 0;
    *Namespace = FullName;
    *Name = Dot + 1;
}

/* Scopes opened with ofReadOnly are shared by path */
static SRWLOCK MdCacheLock = SRWLOCK_INIT;
static MdScope **MdCacheEntries;
static ULONG MdCacheCount;
static ULONG MdCacheCapacity;

VOID
MdCacheInitialize()
{
    InitializeSRWLock(&MdCacheLock);
}

VOID
MdCacheShutdown()
{
    MdFree(MdCacheEntries);
    MdCacheEntries = NULL;
    MdCacheCount = 0;
    MdCacheCapacity = 0;
}

HRESULT
MdCacheFind(
    _In_ PCWSTR Path,
    _Out_ MdScope **Scope)
{
    ULONG Index;

    *Scope = NULL;
    AcquireSRWLockExclusive(&MdCacheLock);
    for (Index = 0; Index < MdCacheCount; Index++)
    {
        MdScope *Entry = MdCacheEntries[Index];

        if ((Entry->OpenFlags() & ofReadOnly) && Entry->Path() && !_wcsicmp(Entry->Path(), Path))
        {
            Entry->AddRef();
            *Scope = Entry;
            break;
        }
    }
    ReleaseSRWLockExclusive(&MdCacheLock);
    return S_OK;
}

VOID
MdCacheAdd(
    _In_ MdScope *Scope)
{
    AcquireSRWLockExclusive(&MdCacheLock);
    if (MdCacheCount == MdCacheCapacity)
    {
        ULONG Capacity = MdCacheCapacity ? MdCacheCapacity * 2 : 16;
        MdScope **Entries;

        if (MdCacheEntries)
            Entries = (MdScope **)HeapReAlloc(GetProcessHeap(), 0, MdCacheEntries, Capacity * sizeof(*Entries));
        else
            Entries = (MdScope **)HeapAlloc(GetProcessHeap(), 0, Capacity * sizeof(*Entries));
        if (!Entries)
        {
            ReleaseSRWLockExclusive(&MdCacheLock);
            return;
        }
        MdCacheEntries = Entries;
        MdCacheCapacity = Capacity;
    }
    MdCacheEntries[MdCacheCount++] = Scope;
    ReleaseSRWLockExclusive(&MdCacheLock);
}

/* Drops a reference under the cache lock so a lookup cannot revive a scope being freed */
BOOL
MdCacheRemove(
    _In_ MdScope *Scope)
{
    ULONG Index;

    for (Index = 0; Index < MdCacheCount; Index++)
    {
        if (MdCacheEntries[Index] == Scope)
        {
            MdCacheEntries[Index] = MdCacheEntries[--MdCacheCount];
            return TRUE;
        }
    }
    return FALSE;
}

VOID
MdCacheLockExclusive()
{
    AcquireSRWLockExclusive(&MdCacheLock);
}

VOID
MdCacheUnlockExclusive()
{
    ReleaseSRWLockExclusive(&MdCacheLock);
}
