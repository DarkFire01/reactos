/*
 * PROJECT:     ReactOS Shell Core
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Cross process shared memory blocks and global counters
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <stdarg.h>

#define COBJMACROS

#include "windef.h"
#include "winbase.h"
#include "winreg.h"
#include "objbase.h"
#include "sddl.h"
#define WINSHLWAPI
#include "shlwapi.h"
#include <strsafe.h>

#include "shellutil.h"

/* Every block starts with this header; callers only see what follows it */
typedef struct _SHC_SHARED_HEADER
{
    DWORD Size;
    DWORD Signature;
    DWORD SourceProcessId;
    DWORD TargetProcessId;
} SHC_SHARED_HEADER, *PSHC_SHARED_HEADER;

#define SHC_SHARED_SIGNATURE   0xBAFF1AFF

/* Handle description carried in the name of a global atom */
typedef struct _SHC_HANDLE_PACKET
{
    DWORD Tag;
    DWORD Reserved;
    ULONG64 Handle;
    DWORD OwnerProcessId;
    DWORD Reserved2;
} SHC_HANDLE_PACKET, *PSHC_HANDLE_PACKET;

C_ASSERT(sizeof(SHC_HANDLE_PACKET) == 24);

#define SHC_PACKET_TAG         0x4352414D

/* Global atoms created for strings always land in this range */
#define SHC_ATOM_FIRST         0xC000
#define SHC_ATOM_LAST          0xFFFF

#define SHC_SECTION_ACCESS     (FILE_MAP_READ | FILE_MAP_WRITE)
#define SHC_COUNTER_BYTES      ((SHC_COUNTER_LAST + 1) * sizeof(LONG))

HRESULT
ShcLastErrorResult(VOID)
{
    DWORD Error = GetLastError();

    if (Error == ERROR_SUCCESS)
        return E_FAIL;
    return HRESULT_FROM_WIN32(Error);
}

static
BOOL
ShcIsAtomHandle(
    _In_opt_ HANDLE Handle)
{
    ULONG_PTR Value = (ULONG_PTR)Handle;

    return Value >= SHC_ATOM_FIRST && Value <= SHC_ATOM_LAST;
}

/* Enables the debug privilege and hands back the token plus its earlier state */
static
BOOL
ShcEnableDebugPrivilege(
    _Out_ HANDLE *Token,
    _Out_ PTOKEN_PRIVILEGES Previous)
{
    TOKEN_PRIVILEGES Privileges;
    DWORD Size = sizeof(*Previous);

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, Token))
        return FALSE;

    Privileges.PrivilegeCount = 1;
    Privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (LookupPrivilegeValueW(NULL, L"SeDebugPrivilege", &Privileges.Privileges[0].Luid) &&
        AdjustTokenPrivileges(*Token, FALSE, &Privileges, sizeof(*Previous), Previous, &Size) &&
        GetLastError() == ERROR_SUCCESS)
    {
        return TRUE;
    }

    CloseHandle(*Token);
    return FALSE;
}

/* Opens a process for handle duplication, retrying with the debug privilege when denied */
static
HANDLE
ShcOpenProcessForDuplicate(
    _In_ DWORD ProcessId)
{
    HANDLE Process = OpenProcess(PROCESS_DUP_HANDLE, FALSE, ProcessId);
    TOKEN_PRIVILEGES Previous;
    HANDLE Token;

    if (Process || GetLastError() != ERROR_ACCESS_DENIED)
        return Process;

    if (ShcEnableDebugPrivilege(&Token, &Previous))
    {
        Process = OpenProcess(PROCESS_DUP_HANDLE, FALSE, ProcessId);
        AdjustTokenPrivileges(Token, FALSE, &Previous, 0, NULL, NULL);
        CloseHandle(Token);
    }
    if (!Process)
        SetLastError(ERROR_ACCESS_DENIED);
    return Process;
}

HANDLE
WINAPI
SHMapHandle(
    _In_ HANDLE Source,
    _In_ DWORD SourceProcessId,
    _In_ DWORD TargetProcessId,
    _In_ DWORD Access,
    _In_ DWORD Options)
{
    DWORD Self;
    HANDLE SourceProcess;
    HANDLE TargetProcess;
    HANDLE Result = NULL;

    if (!Source)
        return NULL;

    Self = GetCurrentProcessId();
    SourceProcess = (SourceProcessId == Self) ? GetCurrentProcess() : ShcOpenProcessForDuplicate(SourceProcessId);
    if (!SourceProcess)
        return NULL;

    TargetProcess = (TargetProcessId == Self) ? GetCurrentProcess() : ShcOpenProcessForDuplicate(TargetProcessId);
    if (TargetProcess)
    {
        if (!DuplicateHandle(SourceProcess, Source, TargetProcess, &Result, Access, FALSE,
                             Options | DUPLICATE_SAME_ACCESS))
        {
            Result = NULL;
        }
        if (TargetProcessId != Self)
            CloseHandle(TargetProcess);
    }

    if (SourceProcessId != Self)
        CloseHandle(SourceProcess);
    return Result;
}

/* Packs bytes six bits per character, low bits first, using '`' for zero */
static
VOID
ShcPacketToText(
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size,
    _Out_writes_z_(((Size * 8) + 5) / 6 + 1) PWSTR Text)
{
    ULONG Bits = 0;
    ULONG Count = 0;
    ULONG Index;

    for (Index = 0; Index < Size; Index++)
    {
        Bits |= (ULONG)Data[Index] << Count;
        Count += 8;
        while (Count >= 6)
        {
            *Text++ = (Bits & 0x3F) ? (WCHAR)((Bits & 0x3F) + 0x20) : L'`';
            Bits >>= 6;
            Count -= 6;
        }
    }
    if (Count)
        *Text++ = (Bits & 0x3F) ? (WCHAR)((Bits & 0x3F) + 0x20) : L'`';
    *Text = UNICODE_NULL;
}

/* Reverses ShcPacketToText and returns how many whole bytes came out */
static
ULONG
ShcTextToPacket(
    _In_z_ PCWSTR Text,
    _Out_writes_bytes_to_(Size, return) BYTE *Data,
    _In_ ULONG Size)
{
    ULONG Bits = 0;
    ULONG Count = 0;
    ULONG Written = 0;

    for (; *Text; Text++)
    {
        ULONG Value = (*Text == L'`') ? 0 : ((ULONG)(*Text - 0x20) & 0x3F);

        Bits |= Value << Count;
        Count += 6;
        if (Count >= 8)
        {
            if (Written == Size)
                return Written + 1;
            Data[Written++] = (BYTE)Bits;
            Bits >>= 8;
            Count -= 8;
        }
    }
    return Written;
}

static
HRESULT
ShcCreateTransferAtom(
    _In_ HANDLE Section,
    _In_ DWORD TargetProcessId,
    _Out_ ATOM *Atom)
{
    SHC_HANDLE_PACKET Packet;
    WCHAR Text[64];
    DWORD Self = GetCurrentProcessId();
    DWORD Owner = Self;
    HANDLE Copy;

    *Atom = 0;

    /* Park the handle in the target when we may, otherwise keep it here */
    if (TargetProcessId && TargetProcessId != Self)
    {
        HANDLE Target = ShcOpenProcessForDuplicate(TargetProcessId);

        if (Target)
        {
            Owner = TargetProcessId;
            CloseHandle(Target);
        }
        else if (GetLastError() != ERROR_ACCESS_DENIED)
        {
            return ShcLastErrorResult();
        }
    }

    Copy = SHMapHandle(Section, Self, Owner, FILE_MAP_ALL_ACCESS, 0);
    if (!Copy)
        return ShcLastErrorResult();

    ZeroMemory(&Packet, sizeof(Packet));
    Packet.Tag = SHC_PACKET_TAG;
    Packet.Handle = (ULONG64)(ULONG_PTR)Copy;
    Packet.OwnerProcessId = Owner;
    ShcPacketToText((const BYTE *)&Packet, sizeof(Packet), Text);

    *Atom = GlobalAddAtomW(Text);
    if (*Atom)
        return S_OK;

    /* Take the parked copy back so it can be closed */
    CloseHandle(SHMapHandle(Copy, Owner, Self, FILE_MAP_ALL_ACCESS, DUPLICATE_CLOSE_SOURCE));
    return ShcLastErrorResult();
}

static
HRESULT
ShcUnpackTransferAtom(
    _In_ ATOM Atom,
    _In_ BOOL CloseSource,
    _Out_ HANDLE *Section)
{
    SHC_HANDLE_PACKET Packet;
    WCHAR Text[MAX_PATH];

    *Section = NULL;
    if (!GlobalGetAtomNameW(Atom, Text, ARRAYSIZE(Text)))
        return ShcLastErrorResult();

    ZeroMemory(&Packet, sizeof(Packet));
    if (ShcTextToPacket(Text, (BYTE *)&Packet, sizeof(Packet)) != sizeof(Packet) ||
        Packet.Tag != SHC_PACKET_TAG)
    {
        return E_FAIL;
    }

    *Section = SHMapHandle((HANDLE)(ULONG_PTR)Packet.Handle,
                           Packet.OwnerProcessId,
                           GetCurrentProcessId(),
                           FILE_MAP_ALL_ACCESS,
                           CloseSource ? DUPLICATE_CLOSE_SOURCE : 0);
    return *Section ? S_OK : ShcLastErrorResult();
}

static
HANDLE
ShcAllocateAcrossProcesses(
    _In_opt_ const void *Data,
    _In_ DWORD Size,
    _In_ DWORD TargetProcessId)
{
    PSHC_SHARED_HEADER Header;
    HANDLE Section;
    ATOM Atom = 0;

    if (Size + sizeof(*Header) < Size)
    {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return NULL;
    }

    Section = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0,
                                 Size + sizeof(*Header), NULL);
    if (!Section)
        return NULL;

    Header = MapViewOfFile(Section, SHC_SECTION_ACCESS, 0, 0, 0);
    if (Header)
    {
        Header->Size = Size;
        Header->Signature = SHC_SHARED_SIGNATURE;
        Header->SourceProcessId = GetCurrentProcessId();
        Header->TargetProcessId = TargetProcessId;
        if (Data)
            CopyMemory(Header + 1, Data, Size);

        if (FAILED(ShcCreateTransferAtom(Section, TargetProcessId, &Atom)))
            Atom = 0;
        UnmapViewOfFile(Header);
    }

    CloseHandle(Section);
    return (HANDLE)(ULONG_PTR)Atom;
}

HANDLE
WINAPI
SHAllocShared(
    _In_opt_ const void *Data,
    _In_ DWORD Size,
    _In_ DWORD ProcessId)
{
    PSHC_SHARED_HEADER Header;
    SIZE_T Total;

    if (ProcessId != GetCurrentProcessId())
        return ShcAllocateAcrossProcesses(Data, Size, ProcessId);

    /* Same process blocks never leave the task allocator */
    if (Size + sizeof(*Header) < Size)
        return NULL;

    Total = Size + sizeof(*Header);
    Header = CoTaskMemAlloc(Total);
    if (!Header)
        return NULL;

    ZeroMemory(Header, Total);
    Header->Size = Size;
    Header->Signature = SHC_SHARED_SIGNATURE;
    Header->SourceProcessId = ProcessId;
    Header->TargetProcessId = ProcessId;
    if (Data)
        CopyMemory(Header + 1, Data, Size);
    return Header;
}

PVOID
WINAPI
SHLockSharedEx(
    _In_ HANDLE Shared,
    _In_ DWORD ProcessId,
    _In_ BOOL ForWrite)
{
    PSHC_SHARED_HEADER Header;
    HANDLE Section;
    DWORD Access;
    DWORD Size;
    PVOID View;

    if (!Shared)
        return NULL;

    if (!ShcIsAtomHandle(Shared))
    {
        Header = (PSHC_SHARED_HEADER)Shared;
        if (ProcessId == GetCurrentProcessId() && Header->Signature == SHC_SHARED_SIGNATURE)
            return Header + 1;
        return NULL;
    }

    if (FAILED(ShcUnpackTransferAtom((ATOM)(ULONG_PTR)Shared, FALSE, &Section)))
        return NULL;

    /* Peek at the size first so the final view covers exactly the block */
    View = NULL;
    Access = ForWrite ? (FILE_MAP_READ | FILE_MAP_WRITE) : FILE_MAP_READ;
    Header = MapViewOfFile(Section, Access, 0, 0, sizeof(DWORD));
    if (Header)
    {
        Size = Header->Size;
        UnmapViewOfFile(Header);
        if (Size + sizeof(*Header) >= Size)
        {
            Header = MapViewOfFile(Section, Access, 0, 0, Size + sizeof(*Header));
            if (Header)
                View = Header + 1;
        }
    }

    CloseHandle(Section);
    return View;
}

PVOID
WINAPI
SHLockShared(
    _In_ HANDLE Shared,
    _In_ DWORD ProcessId)
{
    return SHLockSharedEx(Shared, ProcessId, TRUE);
}

DWORD
WINAPI
SHGetSizeShared(
    _In_ PVOID Data)
{
    return ((PSHC_SHARED_HEADER)Data - 1)->Size;
}

BOOL
WINAPI
SHUnlockShared(
    _In_ PVOID Data)
{
    PSHC_SHARED_HEADER Header = (PSHC_SHARED_HEADER)Data - 1;

    /* Task allocator blocks carry the same process id twice */
    if (Header->SourceProcessId == Header->TargetProcessId)
        return TRUE;
    return UnmapViewOfFile(Header);
}

BOOL
WINAPI
SHFreeShared(
    _In_ HANDLE Shared,
    _In_ DWORD ProcessId)
{
    HANDLE Section;
    BOOL Result = TRUE;

    if (!Shared)
        return TRUE;

    if (ShcIsAtomHandle(Shared))
    {
        if (SUCCEEDED(ShcUnpackTransferAtom((ATOM)(ULONG_PTR)Shared, TRUE, &Section)))
            Result = CloseHandle(Section);
        GlobalDeleteAtom((ATOM)(ULONG_PTR)Shared);
    }
    else if (ProcessId == GetCurrentProcessId())
    {
        CoTaskMemFree(Shared);
    }
    return Result;
}

/* Global counters */

static HANDLE CounterSections[2];
static volatile LONG *CounterViews[2];
static volatile LONG UniqueCounterValue;
static LONG SetupState;

/* Counters that live in the session wide section */
static const INT SessionWideCounters[] = { 0x33, 0x39, 0x08 };

static const PCWSTR CounterSectionNames[2] =
{
    L"windows_shell_global_counters",
    L"Global\\windows_shell_global_counters"
};

static
BOOL
ShcIsSetupRunning(VOID)
{
    LONG State = SetupState;
    DWORD Value;
    DWORD Size;
    HKEY Key;

    if (!State)
    {
        State = 2;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\Setup", 0, KEY_READ, &Key) == ERROR_SUCCESS)
        {
            Value = 0;
            Size = sizeof(Value);
            if (RegQueryValueExW(Key, L"SystemSetupInProgress", NULL, NULL, (PBYTE)&Value, &Size) == ERROR_SUCCESS &&
                Value)
            {
                Size = sizeof(Value);
                if (RegQueryValueExW(Key, L"OOBEInProgress", NULL, NULL, (PBYTE)&Value, &Size) != ERROR_SUCCESS ||
                    !Value)
                {
                    State = 1;
                }
            }
            RegCloseKey(Key);
        }
        SetupState = State;
    }
    return State == 1;
}

/* Returns the logon session SID of the process as a string */
static
HRESULT
ShcGetLogonSid(
    _Outptr_ PWSTR *SidText)
{
    PTOKEN_GROUPS Groups = NULL;
    HANDLE Token;
    DWORD Size = 0;
    DWORD Index;
    HRESULT hr;

    *SidText = NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
        return ShcLastErrorResult();

    GetTokenInformation(Token, TokenGroups, NULL, 0, &Size);
    if (Size)
        Groups = LocalAlloc(LMEM_FIXED, Size);
    if (!Groups || !GetTokenInformation(Token, TokenGroups, Groups, Size, &Size))
    {
        hr = Groups ? ShcLastErrorResult() : E_OUTOFMEMORY;
        LocalFree(Groups);
        CloseHandle(Token);
        return hr;
    }
    CloseHandle(Token);

    hr = E_FAIL;
    for (Index = 0; Index < Groups->GroupCount; Index++)
    {
        if (!(Groups->Groups[Index].Attributes & SE_GROUP_LOGON_ID))
            continue;
        hr = ConvertSidToStringSidW(Groups->Groups[Index].Sid, SidText) ? S_OK : ShcLastErrorResult();
        break;
    }

    LocalFree(Groups);
    return hr;
}

static
HRESULT
ShcFormatSectionSd(
    _In_z_ PCWSTR Trustee,
    _Outptr_ PSECURITY_DESCRIPTOR *Sd)
{
    WCHAR Text[MAX_PATH];
    PCWSTR Format;
    HRESULT hr;

    /* Low integrity readers may map it but never write through it */
    if (IsOS(37))
        Format = L"D:(A;;GA;;;SY)(A;;0x%x;;;%s)S:(ML;;1;;;LW)";
    else
        Format = L"D:(A;;GA;;;SY)(A;;0x%x;;;%s)";

    hr = StringCchPrintfW(Text, ARRAYSIZE(Text), Format, SHC_SECTION_ACCESS, Trustee);
    if (SUCCEEDED(hr) &&
        !ConvertStringSecurityDescriptorToSecurityDescriptorW(Text, SDDL_REVISION_1, Sd, NULL))
    {
        hr = ShcLastErrorResult();
    }
    return hr;
}

static
HRESULT
ShcBuildSectionSd(
    _In_ BOOL SessionWide,
    _Outptr_ PSECURITY_DESCRIPTOR *Sd)
{
    SID_IDENTIFIER_AUTHORITY NtAuthority = { SECURITY_NT_AUTHORITY };
    PSID SystemSid;
    PWSTR LogonSid;
    DWORD Session = 0;
    BOOL IsSystem = FALSE;
    HRESULT hr = E_FAIL;

    *Sd = NULL;
    ProcessIdToSessionId(GetCurrentProcessId(), &Session);
    if (SessionWide || Session == 0)
        return ShcFormatSectionSd(L"AU", Sd);

    if (AllocateAndInitializeSid(&NtAuthority, 1, SECURITY_LOCAL_SYSTEM_RID, 0, 0, 0, 0, 0, 0, 0, &SystemSid))
    {
        if (CheckTokenMembership(NULL, SystemSid, &IsSystem) && !IsSystem)
        {
            hr = ShcGetLogonSid(&LogonSid);
            if (SUCCEEDED(hr))
            {
                hr = ShcFormatSectionSd(LogonSid, Sd);
                LocalFree(LogonSid);
                FreeSid(SystemSid);
                return hr;
            }
        }
        FreeSid(SystemSid);
    }

    if (ShcIsSetupRunning())
        return ShcFormatSectionSd(L"SY", Sd);
    return hr;
}

static
HANDLE
ShcOpenCounterSection(
    _In_ UINT Which)
{
    SECURITY_ATTRIBUTES Attributes;
    PSECURITY_DESCRIPTOR Sd;
    HANDLE Section;
    HANDLE Reduced = NULL;

    Section = OpenFileMappingW(SHC_SECTION_ACCESS, FALSE, CounterSectionNames[Which]);
    if (Section)
        return Section;

    Section = NULL;
    if (SUCCEEDED(ShcBuildSectionSd(Which == 1, &Sd)))
    {
        Attributes.nLength = sizeof(Attributes);
        Attributes.lpSecurityDescriptor = Sd;
        Attributes.bInheritHandle = FALSE;
        Section = CreateFileMappingW(INVALID_HANDLE_VALUE, &Attributes, PAGE_READWRITE, 0,
                                     SHC_COUNTER_BYTES, CounterSectionNames[Which]);
        LocalFree(Sd);
    }

    if (Section)
    {
        /* Keep only the access that the counters need */
        DuplicateHandle(GetCurrentProcess(), Section, GetCurrentProcess(), &Reduced,
                        SHC_SECTION_ACCESS, FALSE, DUPLICATE_CLOSE_SOURCE);
        return Reduced;
    }

    if (GetLastError() == ERROR_ACCESS_DENIED)
        return OpenFileMappingW(SHC_SECTION_ACCESS, FALSE, CounterSectionNames[Which]);
    return NULL;
}

volatile LONG *
ShcCounterSlot(
    _In_ INT Counter)
{
    volatile LONG *View;
    HANDLE Section;
    UINT Which = 0;
    UINT Index;

    if ((UINT)Counter > SHC_COUNTER_LAST)
        return NULL;

    for (Index = 0; Index < ARRAYSIZE(SessionWideCounters); Index++)
    {
        if (SessionWideCounters[Index] == Counter)
        {
            Which = 1;
            break;
        }
    }

    View = InterlockedCompareExchangePointer((PVOID *)&CounterViews[Which], NULL, NULL);
    if (View)
        return View + Counter;

    Section = InterlockedCompareExchangePointer(&CounterSections[Which], NULL, NULL);
    if (!Section)
    {
        HANDLE Opened = ShcOpenCounterSection(Which);

        if (Opened && InterlockedCompareExchangePointer(&CounterSections[Which], Opened, NULL))
            CloseHandle(Opened);
        Section = CounterSections[Which];
        if (!Section)
            return NULL;
    }

    View = MapViewOfFile(Section, SHC_SECTION_ACCESS, 0, 0, 0);
    if (View && InterlockedCompareExchangePointer((PVOID *)&CounterViews[Which], (PVOID)View, NULL))
        UnmapViewOfFile((PVOID)View);

    View = CounterViews[Which];
    return View ? View + Counter : NULL;
}

LONG
WINAPI
SHGlobalCounterGetValue(
    _In_ INT Counter)
{
    volatile LONG *Slot = ShcCounterSlot(Counter);

    if (!Slot)
        return InterlockedIncrement(&UniqueCounterValue);
    return *Slot;
}

LONG
WINAPI
SHGlobalCounterIncrement(
    _In_ INT Counter)
{
    volatile LONG *Slot = ShcCounterSlot(Counter);

    return InterlockedIncrement(Slot ? Slot : &UniqueCounterValue);
}

LONG
WINAPI
SHGlobalCounterDecrement(
    _In_ INT Counter)
{
    volatile LONG *Slot = ShcCounterSlot(Counter);

    if (!Slot)
        return InterlockedIncrement(&UniqueCounterValue);
    return InterlockedDecrement(Slot);
}

VOID
WINAPI
SHGlobalCounterSetValue(
    _In_ INT Counter,
    _In_ LONG Value)
{
    volatile LONG *Slot = ShcCounterSlot(Counter);

    if (Slot)
        InterlockedExchange(Slot, Value);
    else
        InterlockedIncrement(&UniqueCounterValue);
}
