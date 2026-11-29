/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Security identifiers from their string forms
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *******************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

/* DATA ***********************************************************************/

#define TAG_SID_STRING  'dSeS'

typedef struct _SEP_SID_ALIAS
{
    WCHAR Alias[2];
    PCWSTR Sid;
} SEP_SID_ALIAS, *PSEP_SID_ALIAS;

/* The SDDL aliases of SIDs that do not depend on a domain */
static const SEP_SID_ALIAS SepSidAliases[] =
{
    { { L'A', L'A' }, L"S-1-5-32-579" },
    { { L'A', L'C' }, L"S-1-15-2-1" },
    { { L'A', L'N' }, L"S-1-5-7" },
    { { L'A', L'O' }, L"S-1-5-32-548" },
    { { L'A', L'S' }, L"S-1-18-1" },
    { { L'A', L'U' }, L"S-1-5-11" },
    { { L'B', L'A' }, L"S-1-5-32-544" },
    { { L'B', L'G' }, L"S-1-5-32-546" },
    { { L'B', L'O' }, L"S-1-5-32-551" },
    { { L'B', L'U' }, L"S-1-5-32-545" },
    { { L'C', L'D' }, L"S-1-5-32-574" },
    { { L'C', L'G' }, L"S-1-3-1" },
    { { L'C', L'O' }, L"S-1-3-0" },
    { { L'C', L'Y' }, L"S-1-5-32-569" },
    { { L'E', L'D' }, L"S-1-5-9" },
    { { L'E', L'R' }, L"S-1-5-32-573" },
    { { L'E', L'S' }, L"S-1-5-32-576" },
    { { L'H', L'A' }, L"S-1-5-32-578" },
    { { L'H', L'I' }, L"S-1-16-12288" },
    { { L'I', L'S' }, L"S-1-5-32-568" },
    { { L'I', L'U' }, L"S-1-5-4" },
    { { L'L', L'S' }, L"S-1-5-19" },
    { { L'L', L'U' }, L"S-1-5-32-559" },
    { { L'L', L'W' }, L"S-1-16-4096" },
    { { L'M', L'E' }, L"S-1-16-8192" },
    { { L'M', L'P' }, L"S-1-16-8448" },
    { { L'M', L'S' }, L"S-1-5-32-577" },
    { { L'M', L'U' }, L"S-1-5-32-558" },
    { { L'N', L'O' }, L"S-1-5-32-556" },
    { { L'N', L'S' }, L"S-1-5-20" },
    { { L'N', L'U' }, L"S-1-5-2" },
    { { L'O', L'W' }, L"S-1-3-4" },
    { { L'P', L'O' }, L"S-1-5-32-550" },
    { { L'P', L'S' }, L"S-1-5-10" },
    { { L'P', L'U' }, L"S-1-5-32-547" },
    { { L'R', L'A' }, L"S-1-5-32-575" },
    { { L'R', L'C' }, L"S-1-5-12" },
    { { L'R', L'D' }, L"S-1-5-32-555" },
    { { L'R', L'E' }, L"S-1-5-32-552" },
    { { L'R', L'M' }, L"S-1-5-32-580" },
    { { L'R', L'U' }, L"S-1-5-32-554" },
    { { L'S', L'I' }, L"S-1-16-16384" },
    { { L'S', L'O' }, L"S-1-5-32-549" },
    { { L'S', L'S' }, L"S-1-18-2" },
    { { L'S', L'U' }, L"S-1-5-6" },
    { { L'S', L'Y' }, L"S-1-5-18" },
    { { L'U', L'D' }, L"S-1-5-84-0-0-0-0-0" },
    { { L'W', L'D' }, L"S-1-1-0" },
    { { L'W', L'R' }, L"S-1-5-33" },
};

/* PRIVATE FUNCTIONS **********************************************************/

/**
 * @brief Reads a decimal or 0x prefixed hexadecimal number.
 * @return FALSE when there is no digit or the number does not fit.
 */
static
BOOLEAN
SepReadSidNumber(
    _Inout_ PCWSTR *Cursor,
    _In_ ULONGLONG Limit,
    _Out_ PULONGLONG Number)
{
    PCWSTR Position = *Cursor;
    ULONGLONG Value = 0;
    ULONG Base = 10, Digit;
    BOOLEAN Any = FALSE;

    if (Position[0] == L'0' && (Position[1] == L'x' || Position[1] == L'X'))
    {
        Base = 16;
        Position += 2;
    }

    for (;; Position++)
    {
        if (*Position >= L'0' && *Position <= L'9')
            Digit = *Position - L'0';
        else if (Base == 16 && *Position >= L'a' && *Position <= L'f')
            Digit = *Position - L'a' + 10;
        else if (Base == 16 && *Position >= L'A' && *Position <= L'F')
            Digit = *Position - L'A' + 10;
        else
            break;

        Value = Value * Base + Digit;
        if (Value > Limit)
            return FALSE;
        Any = TRUE;
    }

    *Cursor = Position;
    *Number = Value;
    return Any;
}

/**
 * @brief Builds a SID from its S-R-I-S-S... form, the whole string has to be used.
 */
static
NTSTATUS
SepParseSidString(
    _In_ PCWSTR String,
    _Outptr_ PSID *Sid)
{
    ULONG SubAuthorities[SID_MAX_SUB_AUTHORITIES];
    SID_IDENTIFIER_AUTHORITY Authority;
    ULONGLONG Revision, Identifier, Value;
    UCHAR Count = 0, Index;
    PCWSTR Cursor = String;
    PSID NewSid;

    if ((Cursor[0] != L'S' && Cursor[0] != L's') || Cursor[1] != L'-')
        return STATUS_INVALID_SID;
    Cursor += 2;

    if (!SepReadSidNumber(&Cursor, MAXUCHAR, &Revision) || Revision != SID_REVISION || *Cursor != L'-')
        return STATUS_INVALID_SID;
    Cursor++;

    /* The identifier authority is 48 bits */
    if (!SepReadSidNumber(&Cursor, 0xFFFFFFFFFFFFULL, &Identifier))
        return STATUS_INVALID_SID;

    while (*Cursor == L'-')
    {
        Cursor++;
        if (Count == SID_MAX_SUB_AUTHORITIES || !SepReadSidNumber(&Cursor, MAXULONG, &Value))
            return STATUS_INVALID_SID;
        SubAuthorities[Count++] = (ULONG)Value;
    }

    if (*Cursor != UNICODE_NULL)
        return STATUS_INVALID_SID;

    for (Index = 0; Index < 6; Index++)
        Authority.Value[Index] = (UCHAR)(Identifier >> (8 * (5 - Index)));

    NewSid = ExAllocatePoolWithTag(PagedPool, RtlLengthRequiredSid(Count), TAG_SID_STRING);
    if (!NewSid)
        return STATUS_NO_MEMORY;

    RtlInitializeSid(NewSid, &Authority, Count);
    for (Index = 0; Index < Count; Index++)
        *RtlSubAuthoritySid(NewSid, Index) = SubAuthorities[Index];

    *Sid = NewSid;
    return STATUS_SUCCESS;
}

/* PUBLIC FUNCTIONS ***********************************************************/

/**
 * @brief Converts a string SID, or an SDDL alias of a well-known SID, to a SID.
 *
 * @param[out] Sid
 * Receives the SID, which the caller frees with ExFreePool.
 *
 * @return STATUS_INVALID_SID for a string that is neither.
 */
NTSTATUS
NTAPI
SeConvertStringSidToSid(
    _In_ PCWSTR StringSid,
    _Outptr_ PSID *Sid)
{
    ULONG Alias;

    PAGED_CODE();

    if (!StringSid || !Sid)
        return STATUS_INVALID_PARAMETER;

    *Sid = NULL;

    if (StringSid[0] != UNICODE_NULL && StringSid[1] != UNICODE_NULL && StringSid[2] == UNICODE_NULL)
    {
        for (Alias = 0; Alias < RTL_NUMBER_OF(SepSidAliases); Alias++)
        {
            if (RtlUpcaseUnicodeChar(StringSid[0]) == SepSidAliases[Alias].Alias[0] &&
                RtlUpcaseUnicodeChar(StringSid[1]) == SepSidAliases[Alias].Alias[1])
            {
                return SepParseSidString(SepSidAliases[Alias].Sid, Sid);
            }
        }

        return STATUS_INVALID_SID;
    }

    return SepParseSidString(StringSid, Sid);
}

/* EOF */
