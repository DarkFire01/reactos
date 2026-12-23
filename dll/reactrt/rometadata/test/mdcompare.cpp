/*
 * PROJECT:     ReactOS Runtime Metadata
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Compares our rometadata.dll with Windows' on every .winmd file in a folder
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#define WIN32_NO_STATUS
#define NOMINMAX
#include <windef.h>
#include <winbase.h>
#include <winnls.h>
#include <objbase.h>
#include <oleauto.h>
#include <initguid.h>
#include <rometadata.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <string>
#include <vector>
#include <map>
#include <wctype.h>

/* Dispenser options and the emit interface, as cor.h in the .NET SDK declares them */
static const GUID OptionCheckDuplicates = { 0x30fe7be8, 0xd7d9, 0x11d2, { 0x9f, 0x80, 0x00, 0xc0, 0x4f, 0x79, 0xa0, 0xa3 } };
static const GUID OptionRefToDefCheck = { 0xde3856f8, 0xd7d9, 0x11d2, { 0x9f, 0x80, 0x00, 0xc0, 0x4f, 0x79, 0xa0, 0xa3 } };
static const GUID OptionEmitOutOfOrder = { 0x1547872d, 0xdc03, 0x11d2, { 0x94, 0x20, 0x00, 0x00, 0xf8, 0x08, 0x34, 0x60 } };
static const GUID OptionThreadSafety = { 0xf7559806, 0xf266, 0x42ea, { 0x8c, 0x63, 0x0a, 0xdb, 0x45, 0xe8, 0xb2, 0x34 } };
static const GUID OptionImport = { 0x79700f36, 0x4aac, 0x11d3, { 0x84, 0xc3, 0x00, 0x90, 0x27, 0x86, 0x8c, 0xb1 } };
static const GUID OptionRuntimeVersion = { 0x47e099b7, 0xae7c, 0x4797, { 0x83, 0x17, 0xb4, 0x8a, 0xa6, 0x45, 0xb8, 0xf9 } };
static const IID IidMetaDataEmit = { 0xba3fee4c, 0xecb9, 0x4e41, { 0x83, 0xb7, 0x18, 0x3f, 0xa4, 0x1c, 0xd8, 0x59 } };

/* One implementation under test */
struct Side
{
    const char *Label;
    HMODULE Module;
    IMetaDataDispenserEx *Dispenser;
    IMetaDataImport2 *Import;
    IMetaDataAssemblyImport *Assembly;
    IMetaDataTables2 *Tables;
    const BYTE *Root;
    ULONG RootSize;
};

static Side Ours = { "ours" };
static Side Theirs = { "windows" };

static ULONG TotalChecks;
static ULONG TotalDiffs;
static ULONG FileDiffs;
static ULONG ShownLimit = 25;
static std::map<std::string, ULONG> DiffsByKind;
static const char *CurrentFile = "";

static
void
Fmt(
    _Inout_ std::string &Out,
    _In_z_ _Printf_format_string_ const char *Format,
    ...)
{
    char Buffer[512];
    va_list Args;

    va_start(Args, Format);
    _vsnprintf(Buffer, sizeof(Buffer) - 1, Format, Args);
    va_end(Args);
    Buffer[sizeof(Buffer) - 1] = 0;
    Out += Buffer;
}

static
std::string
Str(
    _In_z_ _Printf_format_string_ const char *Format,
    ...)
{
    char Buffer[512];
    va_list Args;

    va_start(Args, Format);
    _vsnprintf(Buffer, sizeof(Buffer) - 1, Format, Args);
    va_end(Args);
    Buffer[sizeof(Buffer) - 1] = 0;
    return Buffer;
}

static
void
Bytes(
    _Inout_ std::string &Out,
    _In_reads_bytes_opt_(Size) const void *Data,
    _In_ ULONG Size)
{
    static const char Digits[] = "0123456789abcdef";
    const BYTE *Byte = (const BYTE *)Data;
    ULONG Index;

    if (!Data)
    {
        Fmt(Out, "<null:%lu>", Size);
        return;
    }

    Fmt(Out, "[%lu]", Size);
    for (Index = 0; Index < Size; Index++)
    {
        Out += Digits[Byte[Index] >> 4];
        Out += Digits[Byte[Index] & 15];
    }
}

/* Pointers into the metadata are compared as offsets from the root */
static
void
Pointer(
    _Inout_ std::string &Out,
    _In_ const Side &S,
    _In_opt_ const void *Data)
{
    const BYTE *Byte = (const BYTE *)Data;

    if (!Data)
        Out += "null";
    else if (S.Root && Byte >= S.Root && Byte < S.Root + S.RootSize)
        Fmt(Out, "@%lx", (ULONG)(Byte - S.Root));
    else
        Out += "@outside";
}

static
void
Wide(
    _Inout_ std::string &Out,
    _In_reads_opt_(Count) const WCHAR *Text,
    _In_ ULONG Count)
{
    ULONG Index;

    if (!Text)
    {
        Out += "<null>";
        return;
    }

    Out += '"';
    for (Index = 0; Index < Count; Index++)
    {
        if (Text[Index] >= 0x20 && Text[Index] < 0x7F && Text[Index] != '\\')
            Out += (char)Text[Index];
        else
            Fmt(Out, "\\u%04x", Text[Index]);
    }
    Out += '"';
}

static
void
Compare(
    _In_ const std::string &What,
    _In_ const std::string &A,
    _In_ const std::string &B)
{
    TotalChecks++;
    if (A == B)
        return;

    TotalDiffs++;
    FileDiffs++;
    DiffsByKind[What.substr(0, What.find(' '))]++;
    if (FileDiffs <= ShownLimit)
    {
        printf("DIFF %s: %s\n  ours:    %.900s\n  windows: %.900s\n", CurrentFile, What.c_str(), A.c_str(), B.c_str());
    }
}

/* Runs the same probe on both implementations and compares what each recorded */
template <class Fn>
static
void
Check(
    _In_ const std::string &What,
    _In_ Fn &&Probe)
{
    std::string A;
    std::string B;

    Probe(Ours, A);
    Probe(Theirs, B);
    Compare(What, A, B);
}

/* Drives an enumerator in small chunks, counts, resets and closes it */
template <class Fn>
static
std::vector<mdToken>
Enumerate(
    _In_ Side &S,
    _Inout_ std::string &Out,
    _In_ Fn &&Call)
{
    std::vector<mdToken> Tokens;
    HCORENUM Enum = NULL;
    mdToken Buffer[3];
    ULONG Got = 0xDEADBEEF;
    ULONG Count = 0xDEADBEEF;
    HRESULT hr;
    ULONG Index;

    hr = Call(S, &Enum, Buffer, 3, &Got);
    Fmt(Out, "first %08lx got %lu open %d;", hr, Got, Enum != NULL);
    if (FAILED(hr))
    {
        if (Enum)
            S.Import->CloseEnum(Enum);
        return Tokens;
    }

    S.Import->CountEnum(Enum, &Count);
    Fmt(Out, " count %lu;", Count);

    if (Enum)
        S.Import->ResetEnum(Enum, 0);

    for (;;)
    {
        Got = 0xDEADBEEF;
        hr = Call(S, &Enum, Buffer, 3, &Got);
        if (hr != S_OK)
        {
            Fmt(Out, " end %08lx got %lu", hr, Got);
            break;
        }
        for (Index = 0; Index < Got; Index++)
            Tokens.push_back(Buffer[Index]);
        if (Tokens.size() > 1000000)
            break;
    }

    if (Enum)
    {
        S.Import->ResetEnum(Enum, 1);
        Got = 0xDEADBEEF;
        Buffer[0] = 0;
        hr = Call(S, &Enum, Buffer, 1, &Got);
        Fmt(Out, " reset1 %08lx %lu %08lx", hr, Got, Got ? Buffer[0] : 0);
        S.Import->CloseEnum(Enum);
    }

    Fmt(Out, " tokens %lu:", (ULONG)Tokens.size());
    for (Index = 0; Index < Tokens.size(); Index++)
        Fmt(Out, " %08lx", Tokens[Index]);
    return Tokens;
}

/* Compares an enumeration and returns Windows' tokens */
template <class Fn>
static
std::vector<mdToken>
CheckEnum(
    _In_ const std::string &What,
    _In_ Fn &&Call)
{
    std::string A;
    std::string B;
    std::vector<mdToken> Result;

    Enumerate(Ours, A, Call);
    Result = Enumerate(Theirs, B, Call);
    Compare(What, A, B);
    return Result;
}

/* Calls a name getter with several buffer sizes, recording every character written */
template <class Fn>
static
void
NameProbe(
    _Inout_ std::string &Out,
    _In_ Fn &&Call)
{
    static const ULONG Sizes[] = { 1024, 0, 1, 2, 5 };
    WCHAR Buffer[1024];
    ULONG Needed;
    ULONG Index;
    HRESULT hr;

    Needed = 0xDEADBEEF;
    hr = Call((LPWSTR)NULL, 0, &Needed);
    Fmt(Out, "null %08lx %lu;", hr, Needed);

    for (Index = 0; Index < sizeof(Sizes) / sizeof(Sizes[0]); Index++)
    {
        ULONG Size = Sizes[Index];

        for (ULONG Fill = 0; Fill < 1024; Fill++)
            Buffer[Fill] = 0xCCCC;
        Needed = 0xDEADBEEF;
        hr = Call(Buffer, Size, &Needed);
        Fmt(Out, " cch%lu %08lx %lu ", Size, hr, Needed);
        Wide(Out, Buffer, Size == 1024 ? (Needed < 1024 ? Needed + 1 : 1024) : Size + 1);
    }

    /* The exact fit and one short of it */
    Needed = 0;
    Call(Buffer, 1024, &Needed);
    if (Needed > 1 && Needed < 1024)
    {
        ULONG Fits[2] = { Needed, Needed - 1 };

        for (Index = 0; Index < 2; Index++)
        {
            ULONG Got = 0xDEADBEEF;

            for (ULONG Fill = 0; Fill < 1024; Fill++)
                Buffer[Fill] = 0xCCCC;
            hr = Call(Buffer, Fits[Index], &Got);
            Fmt(Out, " fit%lu %08lx %lu ", Fits[Index], hr, Got);
            Wide(Out, Buffer, Fits[Index] + 1);
        }
    }
}

static
std::wstring
NameOf(
    _In_ Side &S,
    _In_ mdToken Token)
{
    WCHAR Buffer[1024];
    ULONG Length = 0;
    HRESULT hr = E_FAIL;

    Buffer[0] = 0;
    switch (TypeFromToken(Token))
    {
        case mdtTypeDef:
            hr = S.Import->GetTypeDefProps(Token, Buffer, 1024, &Length, NULL, NULL);
            break;
        case mdtTypeRef:
            hr = S.Import->GetTypeRefProps(Token, NULL, Buffer, 1024, &Length);
            break;
        case mdtMethodDef:
            hr = S.Import->GetMethodProps(Token, NULL, Buffer, 1024, &Length, NULL, NULL, NULL, NULL, NULL);
            break;
        case mdtFieldDef:
            hr = S.Import->GetFieldProps(Token, NULL, Buffer, 1024, &Length, NULL, NULL, NULL, NULL, NULL, NULL);
            break;
        case mdtMemberRef:
            hr = S.Import->GetMemberRefProps(Token, NULL, Buffer, 1024, &Length, NULL, NULL);
            break;
    }
    if (FAILED(hr))
        Buffer[0] = 0;
    return Buffer;
}

/* Full type name of a custom attribute's constructor, from Windows */
static
std::wstring
AttributeName(
    _In_ mdCustomAttribute Attribute)
{
    mdToken Type = 0;
    mdToken Parent = 0;

    if (FAILED(Theirs.Import->GetCustomAttributeProps(Attribute, NULL, &Type, NULL, NULL)))
        return L"";

    if (TypeFromToken(Type) == mdtMemberRef)
        Theirs.Import->GetMemberRefProps(Type, &Parent, NULL, 0, NULL, NULL, NULL);
    else if (TypeFromToken(Type) == mdtMethodDef)
        Theirs.Import->GetMethodProps(Type, &Parent, NULL, 0, NULL, NULL, NULL, NULL, NULL, NULL);
    return NameOf(Theirs, Parent);
}

static
ULONG
RowsOf(
    _In_ ULONG Table)
{
    ULONG Rows = 0;

    Theirs.Tables->GetTableInfo(Table, NULL, &Rows, NULL, NULL, NULL);
    return Rows;
}

/* Tokens worth probing for a table: the real rows plus nil, one past the end and a huge rid */
static
std::vector<mdToken>
EdgeTokens(
    _In_ mdToken Type,
    _In_ ULONG Rows)
{
    std::vector<mdToken> Tokens;

    Tokens.push_back(Type);
    Tokens.push_back(Type | (Rows + 1));
    Tokens.push_back(Type | 0x00FFFFFF);
    return Tokens;
}

static
void
CheckTables()
{
    ULONG Tables = 0;
    ULONG Table;

    Check("GetNumTables", [&](Side &S, std::string &Out)
    {
        ULONG Size;

        S.Tables->GetNumTables(&Tables);
        Fmt(Out, "%lu", Tables);
        S.Tables->GetStringHeapSize(&Size);
        Fmt(Out, " strings %lu", Size);
        S.Tables->GetBlobHeapSize(&Size);
        Fmt(Out, " blobs %lu", Size);
        S.Tables->GetGuidHeapSize(&Size);
        Fmt(Out, " guids %lu", Size);
        S.Tables->GetUserStringHeapSize(&Size);
        Fmt(Out, " userstrings %lu", Size);
    });

    Check("GetMetaDataStorage", [&](Side &S, std::string &Out)
    {
        const void *Data = NULL;
        ULONG Size = 0;
        ULONG Index;

        S.Tables->GetMetaDataStorage(&Data, &Size);
        Fmt(Out, "%lu", Size);
        for (Index = 0; Index < 8; Index++)
        {
            const char *Name = NULL;
            const void *Stream = NULL;
            ULONG StreamSize = 0;
            HRESULT hr = S.Tables->GetMetaDataStreamInfo(Index, &Name, &Stream, &StreamSize);

            Fmt(Out, " [%lu %08lx", Index, hr);
            if (hr == S_OK)
            {
                Fmt(Out, " %s %lu ", Name, StreamSize);
                Pointer(Out, S, Stream);
            }
            Out += "]";
        }
    });

    Check("GetCodedTokenInfo", [&](Side &S, std::string &Out)
    {
        ULONG Index;

        for (Index = 0; Index < 15; Index++)
        {
            ULONG Count = 0;
            ULONG *Tokens = NULL;
            const char *Name = NULL;
            HRESULT hr = S.Tables->GetCodedTokenInfo(Index, &Count, &Tokens, &Name);

            Fmt(Out, "[%08lx", hr);
            if (SUCCEEDED(hr))
            {
                Fmt(Out, " %s", Name);
                for (ULONG Token = 0; Token < Count; Token++)
                    Fmt(Out, " %08lx", Tokens[Token]);
            }
            Out += "]";
        }
    });

    Check("GetTableIndex", [&](Side &S, std::string &Out)
    {
        static const ULONG Tokens[] = { 0, 0x02000005, 0x2c000001, 0x6f000000, 0x70000001, 0x72000000, 0xff000000 };

        for (ULONG Index = 0; Index < sizeof(Tokens) / sizeof(Tokens[0]); Index++)
        {
            ULONG Result = 0xDEADBEEF;
            HRESULT hr = S.Tables->GetTableIndex(Tokens[Index], &Result);

            Fmt(Out, " %08lx:%08lx", hr, Result);
        }
    });

    for (Table = 0; Table < Tables + 2; Table++)
    {
        ULONG Columns = 0;
        ULONG Rows = 0;
        ULONG RowSize = 0;

        Check(Str("GetTableInfo %lu", Table), [&](Side &S, std::string &Out)
        {
            ULONG Key = 0xDEADBEEF;
            const char *Name = NULL;
            HRESULT hr = S.Tables->GetTableInfo(Table, &RowSize, &Rows, &Columns, &Key, &Name);

            Fmt(Out, "%08lx", hr);
            if (SUCCEEDED(hr))
                Fmt(Out, " %s row %lu rows %lu cols %lu key %ld", Name, RowSize, Rows, Columns, (LONG)Key);
            for (ULONG Column = 0; SUCCEEDED(hr) && Column <= Columns; Column++)
            {
                ULONG Offset = 0xDEADBEEF;
                ULONG Size = 0xDEADBEEF;
                ULONG Type = 0xDEADBEEF;
                const char *ColumnName = NULL;
                HRESULT Step = S.Tables->GetColumnInfo(Table, Column, &Offset, &Size, &Type, &ColumnName);

                Fmt(Out, " (%08lx", Step);
                if (SUCCEEDED(Step))
                    Fmt(Out, " %s o%lu s%lu t%lu", ColumnName, Offset, Size, Type);
                Out += ")";
            }
        });

        if (Table >= Tables)
            continue;

        Check(Str("GetRow %lu", Table), [&](Side &S, std::string &Out)
        {
            ULONG Rid;

            for (Rid = 0; Rid <= Rows + 1; Rid++)
            {
                void *Row = NULL;
                HRESULT hr = S.Tables->GetRow(Table, Rid, &Row);

                if (FAILED(hr) || Rid == 0 || Rid > Rows)
                {
                    Fmt(Out, " %lu:%08lx", Rid, hr);
                    continue;
                }
                Out += ' ';
                Pointer(Out, S, Row);
                Bytes(Out, Row, RowSize);
            }
        });

        Check(Str("GetColumn %lu", Table), [&](Side &S, std::string &Out)
        {
            ULONG Rid;

            for (Rid = 0; Rid <= Rows + 1; Rid++)
            {
                for (ULONG Column = 0; Column <= Columns; Column++)
                {
                    ULONG Value = 0xDEADBEEF;
                    HRESULT hr = S.Tables->GetColumn(Table, Column, Rid, &Value);

                    if (hr == S_OK)
                        Fmt(Out, " %lx", Value);
                    else
                        Fmt(Out, " !%08lx", hr);
                }
                Out += ';';
            }
        });
    }

    Check("GetString walk", [&](Side &S, std::string &Out)
    {
        ULONG Index = 0;
        ULONG Steps = 0;

        for (;;)
        {
            const char *Text = NULL;
            ULONG Next = 0xDEADBEEF;
            HRESULT hr = S.Tables->GetString(Index, &Text);

            Fmt(Out, " %lx:%08lx:", Index, hr);
            if (SUCCEEDED(hr))
                Out += Text;
            hr = S.Tables->GetNextString(Index, &Next);
            if (hr != S_OK || ++Steps > 200000)
            {
                Fmt(Out, " next %08lx %lu", hr, Next);
                break;
            }
            Index = Next;
        }

        ULONG Size = 0;
        S.Tables->GetStringHeapSize(&Size);
        for (ULONG Probe = Size - 1; Probe <= Size + 1; Probe++)
        {
            const char *Text = (const char *)1;
            HRESULT hr = S.Tables->GetString(Probe, &Text);

            Fmt(Out, " probe %lu %08lx %d", Probe, hr, Text != NULL);
        }
    });

    Check("GetBlob walk", [&](Side &S, std::string &Out)
    {
        ULONG Index = 0;
        ULONG Steps = 0;

        for (;;)
        {
            const void *Data = NULL;
            ULONG Size = 0xDEADBEEF;
            ULONG Next = 0xDEADBEEF;
            HRESULT hr = S.Tables->GetBlob(Index, &Size, &Data);

            Fmt(Out, " %lx:%08lx:", Index, hr);
            if (SUCCEEDED(hr))
            {
                Pointer(Out, S, Data);
                Bytes(Out, Data, Data ? Size : 0);
            }
            hr = S.Tables->GetNextBlob(Index, &Next);
            if (hr != S_OK || ++Steps > 200000)
            {
                Fmt(Out, " next %08lx %lu", hr, Next);
                break;
            }
            Index = Next;
        }

        ULONG HeapSize = 0;
        S.Tables->GetBlobHeapSize(&HeapSize);
        for (ULONG Probe = HeapSize - 1; Probe <= HeapSize + 1; Probe++)
        {
            const void *Data = (const void *)1;
            ULONG Size = 0xDEADBEEF;
            HRESULT hr = S.Tables->GetBlob(Probe, &Size, &Data);

            Fmt(Out, " probe %lu %08lx %lu %d", Probe, hr, Size, Data != NULL);
        }
    });

    Check("GetUserString walk", [&](Side &S, std::string &Out)
    {
        ULONG Index = 0;
        ULONG Steps = 0;

        for (;;)
        {
            const void *Data = NULL;
            ULONG Size = 0xDEADBEEF;
            ULONG Next = 0xDEADBEEF;
            HRESULT hr = S.Tables->GetUserString(Index, &Size, &Data);

            Fmt(Out, " %lx:%08lx:", Index, hr);
            if (SUCCEEDED(hr))
                Bytes(Out, Data, Data ? Size : 0);
            hr = S.Tables->GetNextUserString(Index, &Next);
            if (hr != S_OK || ++Steps > 200000)
            {
                Fmt(Out, " next %08lx %lu", hr, Next);
                break;
            }
            Index = Next;
        }
    });

    Check("GetGuid walk", [&](Side &S, std::string &Out)
    {
        ULONG Index;

        for (Index = 0; Index < 6; Index++)
        {
            const GUID *Guid = NULL;
            ULONG Next = 0xDEADBEEF;
            HRESULT hr = S.Tables->GetGuid(Index, &Guid);

            Fmt(Out, " %lu:%08lx:", Index, hr);
            if (Guid)
                Bytes(Out, Guid, sizeof(GUID));
            hr = S.Tables->GetNextGuid(Index, &Next);
            Fmt(Out, " next %08lx %lu", hr, Next);
        }
    });
}

static
void
CheckScope()
{
    Check("GetScopeProps", [&](Side &S, std::string &Out)
    {
        GUID Mvid;
        mdModule Module = 0;

        ZeroMemory(&Mvid, sizeof(Mvid));
        Fmt(Out, "%08lx ", S.Import->GetScopeProps(NULL, 0, NULL, &Mvid));
        Bytes(Out, &Mvid, sizeof(Mvid));
        NameProbe(Out, [&](LPWSTR Buffer, ULONG Size, ULONG *Needed) { return S.Import->GetScopeProps(Buffer, Size, Needed, NULL); });
        S.Import->GetModuleFromScope(&Module);
        Fmt(Out, " module %08lx", Module);
    });

    Check("GetVersionString", [&](Side &S, std::string &Out)
    {
        WCHAR Buffer[64];
        DWORD Needed = 0xDEADBEEF;
        HRESULT hr;

        hr = S.Import->GetVersionString(NULL, 0, &Needed);
        Fmt(Out, "%08lx %lu", hr, Needed);
        for (DWORD Size = 1; Size < 40; Size += 3)
        {
            for (ULONG Fill = 0; Fill < 64; Fill++)
                Buffer[Fill] = 0xCCCC;
            Needed = 0xDEADBEEF;
            hr = S.Import->GetVersionString(Buffer, Size, &Needed);
            Fmt(Out, " %lu:%08lx %lu ", Size, hr, Needed);
            Wide(Out, Buffer, Size + 1);
        }
    });

    Check("GetPEKind", [&](Side &S, std::string &Out)
    {
        DWORD Kind = 0xDEADBEEF;
        DWORD Machine = 0xDEADBEEF;
        HRESULT hr = S.Import->GetPEKind(&Kind, &Machine);

        Fmt(Out, "%08lx %lx %lx", hr, Kind, Machine);
    });
}

static
void
CheckConstant(
    _Inout_ std::string &Out,
    _In_ const Side &S,
    _In_ HRESULT hr,
    _In_ DWORD Type,
    _In_ UVCP_CONSTANT Value,
    _In_ ULONG Chars)
{
    Fmt(Out, " const %08lx type %lx chars %lu ", hr, Type, Chars);
    Pointer(Out, S, Value);
}

static
void
CheckCustomAttributes(
    _In_ mdToken Owner)
{
    std::vector<mdToken> Attributes;
    std::vector<std::wstring> Names;

    Attributes = CheckEnum(Str("EnumCustomAttributes %08lx", Owner), [&](Side &S, HCORENUM *Enum, mdToken *Tokens, ULONG Max, ULONG *Got)
    {
        return S.Import->EnumCustomAttributes(Enum, Owner, 0, Tokens, Max, Got);
    });

    for (mdToken Attribute : Attributes)
    {
        mdToken Type = 0;

        Check(Str("GetCustomAttributeProps %08lx", Attribute), [&](Side &S, std::string &Out)
        {
            mdToken Object = 0xDEADBEEF;
            mdToken AttributeType = 0xDEADBEEF;
            const void *Blob = NULL;
            ULONG Size = 0xDEADBEEF;
            HRESULT hr = S.Import->GetCustomAttributeProps(Attribute, &Object, &AttributeType, &Blob, &Size);

            Fmt(Out, "%08lx obj %08lx type %08lx ", hr, Object, AttributeType);
            Pointer(Out, S, Blob);
            Bytes(Out, Blob, Blob ? Size : 0);
            Type = AttributeType;
        });

        CheckEnum(Str("EnumCustomAttributes %08lx type %08lx", Owner, Type), [&](Side &S, HCORENUM *Enum, mdToken *Tokens, ULONG Max, ULONG *Got)
        {
            return S.Import->EnumCustomAttributes(Enum, Owner, Type, Tokens, Max, Got);
        });

        Names.push_back(AttributeName(Attribute));
    }

    Names.push_back(L"Windows.Foundation.Metadata.ContractVersionAttribute");
    Names.push_back(L"Windows.Foundation.Metadata.Nope");
    Names.push_back(L"GuidAttribute");
    Names.push_back(L"");

    for (const std::wstring &Name : Names)
    {
        Check(Str("GetCustomAttributeByName %08lx %ls", Owner, Name.c_str()), [&](Side &S, std::string &Out)
        {
            const void *Data = (const void *)1;
            ULONG Size = 0xDEADBEEF;
            HRESULT hr = S.Import->GetCustomAttributeByName(Owner, Name.c_str(), &Data, &Size);

            Fmt(Out, "%08lx ", hr);
            if (Data == (const void *)1)
                Out += "untouched";
            else
                Pointer(Out, S, Data);
            Fmt(Out, " %lu", Size);
        });
    }
}

static
void
CheckSemantics(
    _In_ mdMethodDef Method)
{
    std::vector<mdToken> Owners;

    Owners = CheckEnum(Str("EnumMethodSemantics %08lx", Method), [&](Side &S, HCORENUM *Enum, mdToken *Tokens, ULONG Max, ULONG *Got)
    {
        return S.Import->EnumMethodSemantics(Enum, Method, Tokens, Max, Got);
    });

    Owners.push_back(0x17000001);
    Owners.push_back(0x14000001);
    for (mdToken Owner : Owners)
    {
        Check(Str("GetMethodSemantics %08lx %08lx", Method, Owner), [&](Side &S, std::string &Out)
        {
            DWORD Flags = 0xDEADBEEF;
            HRESULT hr = S.Import->GetMethodSemantics(Method, Owner, &Flags);

            Fmt(Out, "%08lx %lx", hr, Flags);
        });
    }
}

static
void
CheckMethod(
    _In_ mdMethodDef Method)
{
    std::vector<mdToken> Params;
    std::wstring Name = NameOf(Theirs, Method);
    PCCOR_SIGNATURE Signature = NULL;
    ULONG SignatureSize = 0;
    std::vector<BYTE> SignatureCopy;

    Check(Str("GetMethodProps %08lx", Method), [&](Side &S, std::string &Out)
    {
        mdTypeDef Class = 0xDEADBEEF;
        DWORD Attributes = 0xDEADBEEF;
        PCCOR_SIGNATURE Sig = NULL;
        ULONG SigSize = 0xDEADBEEF;
        ULONG Rva = 0xDEADBEEF;
        DWORD ImplFlags = 0xDEADBEEF;
        HRESULT hr = S.Import->GetMethodProps(Method, &Class, NULL, 0, NULL, &Attributes, &Sig, &SigSize, &Rva, &ImplFlags);

        Fmt(Out, "%08lx class %08lx attr %lx rva %lx impl %lx sig ", hr, Class, Attributes, Rva, ImplFlags);
        Pointer(Out, S, Sig);
        Bytes(Out, Sig, Sig ? SigSize : 0);
        NameProbe(Out, [&](LPWSTR Buffer, ULONG Size, ULONG *Needed)
        {
            return S.Import->GetMethodProps(Method, NULL, Buffer, Size, Needed, NULL, NULL, NULL, NULL, NULL);
        });
        if (&S == &Theirs && Sig)
        {
            SignatureCopy.assign(Sig, Sig + SigSize);
            Signature = SignatureCopy.data();
            SignatureSize = SigSize;
        }
    });

    Check(Str("GetMemberProps %08lx", Method), [&](Side &S, std::string &Out)
    {
        mdTypeDef Class = 0xDEADBEEF;
        WCHAR Buffer[256];
        ULONG Needed = 0xDEADBEEF;
        DWORD Type = 0xDEADBEEF;
        UVCP_CONSTANT Value = (UVCP_CONSTANT)1;
        ULONG Chars = 0xDEADBEEF;
        HRESULT hr = S.Import->GetMemberProps(Method, &Class, Buffer, 256, &Needed, NULL, NULL, NULL, NULL, NULL, &Type, &Value, &Chars);

        Fmt(Out, "%08lx %08lx %lu type %lx chars %lx value %d", hr, Class, Needed, Type, Chars, Value == (UVCP_CONSTANT)1);
    });

    Check(Str("GetRVA %08lx", Method), [&](Side &S, std::string &Out)
    {
        ULONG Rva = 0xDEADBEEF;
        DWORD Flags = 0xDEADBEEF;
        HRESULT hr = S.Import->GetRVA(Method, &Rva, &Flags);

        Fmt(Out, "%08lx %lx %lx", hr, Rva, Flags);
    });

    Check(Str("GetNameFromToken %08lx", Method), [&](Side &S, std::string &Out)
    {
        MDUTF8CSTR Text = NULL;
        HRESULT hr = S.Import->GetNameFromToken(Method, &Text);

        Fmt(Out, "%08lx ", hr);
        Pointer(Out, S, Text);
    });

    Check(Str("IsGlobal %08lx", Method), [&](Side &S, std::string &Out)
    {
        int Global = 7;
        HRESULT hr = S.Import->IsGlobal(Method, &Global);

        Fmt(Out, "%08lx %d", hr, Global);
    });

    Check(Str("GetPinvokeMap %08lx", Method), [&](Side &S, std::string &Out)
    {
        DWORD Flags = 0xDEADBEEF;
        mdModuleRef Dll = 0xDEADBEEF;
        WCHAR Buffer[64];
        ULONG Needed = 0xDEADBEEF;
        HRESULT hr = S.Import->GetPinvokeMap(Method, &Flags, Buffer, 64, &Needed, &Dll);

        Fmt(Out, "%08lx %lx %08lx %lu", hr, Flags, Dll, Needed);
    });

    Params = CheckEnum(Str("EnumParams %08lx", Method), [&](Side &S, HCORENUM *Enum, mdToken *Tokens, ULONG Max, ULONG *Got)
    {
        return S.Import->EnumParams(Enum, Method, Tokens, Max, Got);
    });

    for (mdToken Param : Params)
    {
        Check(Str("GetParamProps %08lx", Param), [&](Side &S, std::string &Out)
        {
            mdMethodDef Owner = 0xDEADBEEF;
            ULONG Sequence = 0xDEADBEEF;
            DWORD Attributes = 0xDEADBEEF;
            DWORD Type = 0xDEADBEEF;
            UVCP_CONSTANT Value = (UVCP_CONSTANT)1;
            ULONG Chars = 0xDEADBEEF;
            HRESULT hr = S.Import->GetParamProps(Param, &Owner, &Sequence, NULL, 0, NULL, &Attributes, &Type, &Value, &Chars);

            Fmt(Out, "%08lx owner %08lx seq %lu attr %lx", hr, Owner, Sequence, Attributes);
            CheckConstant(Out, S, hr, Type, Value, Chars);
            NameProbe(Out, [&](LPWSTR Buffer, ULONG Size, ULONG *Needed)
            {
                return S.Import->GetParamProps(Param, NULL, NULL, Buffer, Size, Needed, NULL, NULL, NULL, NULL);
            });
        });
        CheckCustomAttributes(Param);
    }

    Check(Str("GetParamForMethodIndex %08lx", Method), [&](Side &S, std::string &Out)
    {
        for (ULONG Sequence = 0; Sequence <= Params.size() + 1; Sequence++)
        {
            mdParamDef Param = 0xDEADBEEF;
            HRESULT hr = S.Import->GetParamForMethodIndex(Method, Sequence, &Param);

            Fmt(Out, " %lu:%08lx:%08lx", Sequence, hr, Param);
        }
    });

    CheckEnum(Str("EnumGenericParams %08lx", Method), [&](Side &S, HCORENUM *Enum, mdToken *Tokens, ULONG Max, ULONG *Got)
    {
        return S.Import->EnumGenericParams(Enum, Method, Tokens, Max, Got);
    });

    CheckEnum(Str("EnumMethodSpecs %08lx", Method), [&](Side &S, HCORENUM *Enum, mdToken *Tokens, ULONG Max, ULONG *Got)
    {
        return S.Import->EnumMethodSpecs(Enum, Method, Tokens, Max, Got);
    });

    CheckSemantics(Method);
    CheckCustomAttributes(Method);

    /* Lookups by name and signature against the owning type */
    mdTypeDef Owner = 0;
    Theirs.Import->GetMethodProps(Method, &Owner, NULL, 0, NULL, NULL, NULL, NULL, NULL, NULL);
    Check(Str("FindMethod %08lx %ls", Method, Name.c_str()), [&](Side &S, std::string &Out)
    {
        mdMethodDef Found = 0xDEADBEEF;
        HRESULT hr;

        hr = S.Import->FindMethod(Owner, Name.c_str(), Signature, SignatureSize, &Found);
        Fmt(Out, "sig %08lx %08lx", hr, Found);
        Found = 0xDEADBEEF;
        hr = S.Import->FindMethod(Owner, Name.c_str(), NULL, 0, &Found);
        Fmt(Out, " nosig %08lx %08lx", hr, Found);
        Found = 0xDEADBEEF;
        hr = S.Import->FindMember(Owner, Name.c_str(), Signature, SignatureSize, &Found);
        Fmt(Out, " member %08lx %08lx", hr, Found);
        if (SignatureSize > 1)
        {
            Found = 0xDEADBEEF;
            hr = S.Import->FindMethod(Owner, Name.c_str(), Signature, SignatureSize - 1, &Found);
            Fmt(Out, " short %08lx %08lx", hr, Found);
        }
    });

    CheckEnum(Str("EnumMethodsWithName %08lx %ls", Owner, Name.c_str()), [&](Side &S, HCORENUM *Enum, mdToken *Tokens, ULONG Max, ULONG *Got)
    {
        return S.Import->EnumMethodsWithName(Enum, Owner, Name.c_str(), Tokens, Max, Got);
    });

    CheckEnum(Str("EnumMembersWithName %08lx %ls", Owner, Name.c_str()), [&](Side &S, HCORENUM *Enum, mdToken *Tokens, ULONG Max, ULONG *Got)
    {
        return S.Import->EnumMembersWithName(Enum, Owner, Name.c_str(), Tokens, Max, Got);
    });
}

static
void
CheckField(
    _In_ mdFieldDef Field)
{
    std::wstring Name = NameOf(Theirs, Field);
    std::vector<BYTE> Signature;
    mdTypeDef Owner = 0;

    Check(Str("GetFieldProps %08lx", Field), [&](Side &S, std::string &Out)
    {
        mdTypeDef Class = 0xDEADBEEF;
        DWORD Attributes = 0xDEADBEEF;
        PCCOR_SIGNATURE Sig = NULL;
        ULONG SigSize = 0xDEADBEEF;
        DWORD Type = 0xDEADBEEF;
        UVCP_CONSTANT Value = (UVCP_CONSTANT)1;
        ULONG Chars = 0xDEADBEEF;
        HRESULT hr = S.Import->GetFieldProps(Field, &Class, NULL, 0, NULL, &Attributes, &Sig, &SigSize, &Type, &Value, &Chars);

        Fmt(Out, "%08lx class %08lx attr %lx sig ", hr, Class, Attributes);
        Pointer(Out, S, Sig);
        Bytes(Out, Sig, Sig ? SigSize : 0);
        CheckConstant(Out, S, hr, Type, Value, Chars);
        NameProbe(Out, [&](LPWSTR Buffer, ULONG Size, ULONG *Needed)
        {
            return S.Import->GetFieldProps(Field, NULL, Buffer, Size, Needed, NULL, NULL, NULL, NULL, NULL, NULL);
        });
        if (&S == &Theirs)
        {
            Owner = Class;
            if (Sig)
                Signature.assign(Sig, Sig + SigSize);
        }
    });

    Check(Str("GetMemberProps %08lx", Field), [&](Side &S, std::string &Out)
    {
        mdTypeDef Class = 0xDEADBEEF;
        ULONG Rva = 0xDEADBEEF;
        DWORD Type = 0xDEADBEEF;
        UVCP_CONSTANT Value = (UVCP_CONSTANT)1;
        ULONG Chars = 0xDEADBEEF;
        HRESULT hr = S.Import->GetMemberProps(Field, &Class, NULL, 0, NULL, NULL, NULL, NULL, &Rva, NULL, &Type, &Value, &Chars);

        Fmt(Out, "%08lx %08lx rva %lx", hr, Class, Rva);
        CheckConstant(Out, S, hr, Type, Value, Chars);
    });

    Check(Str("GetFieldMarshal %08lx", Field), [&](Side &S, std::string &Out)
    {
        PCCOR_SIGNATURE Native = (PCCOR_SIGNATURE)1;
        ULONG Size = 0xDEADBEEF;
        HRESULT hr = S.Import->GetFieldMarshal(Field, &Native, &Size);

        Fmt(Out, "%08lx %lu %d", hr, Size, Native == (PCCOR_SIGNATURE)1);
    });

    Check(Str("GetRVA %08lx", Field), [&](Side &S, std::string &Out)
    {
        ULONG Rva = 0xDEADBEEF;
        DWORD Flags = 0xDEADBEEF;
        HRESULT hr = S.Import->GetRVA(Field, &Rva, &Flags);

        Fmt(Out, "%08lx %lx %lx", hr, Rva, Flags);
    });

    Check(Str("GetNameFromToken %08lx", Field), [&](Side &S, std::string &Out)
    {
        MDUTF8CSTR Text = NULL;
        HRESULT hr = S.Import->GetNameFromToken(Field, &Text);

        Fmt(Out, "%08lx ", hr);
        Pointer(Out, S, Text);
    });

    Check(Str("FindField %08lx %ls", Field, Name.c_str()), [&](Side &S, std::string &Out)
    {
        mdFieldDef Found = 0xDEADBEEF;
        HRESULT hr;

        hr = S.Import->FindField(Owner, Name.c_str(), Signature.data(), (ULONG)Signature.size(), &Found);
        Fmt(Out, "sig %08lx %08lx", hr, Found);
        Found = 0xDEADBEEF;
        hr = S.Import->FindField(Owner, Name.c_str(), NULL, 0, &Found);
        Fmt(Out, " nosig %08lx %08lx", hr, Found);
        Found = 0xDEADBEEF;
        hr = S.Import->FindMember(Owner, Name.c_str(), NULL, 0, &Found);
        Fmt(Out, " member %08lx %08lx", hr, Found);
    });

    CheckEnum(Str("EnumFieldsWithName %08lx %ls", Owner, Name.c_str()), [&](Side &S, HCORENUM *Enum, mdToken *Tokens, ULONG Max, ULONG *Got)
    {
        return S.Import->EnumFieldsWithName(Enum, Owner, Name.c_str(), Tokens, Max, Got);
    });

    CheckCustomAttributes(Field);
}

static
void
CheckProperty(
    _In_ mdProperty Property)
{
    Check(Str("GetPropertyProps %08lx", Property), [&](Side &S, std::string &Out)
    {
        mdTypeDef Class = 0xDEADBEEF;
        DWORD Flags = 0xDEADBEEF;
        PCCOR_SIGNATURE Sig = NULL;
        ULONG SigSize = 0xDEADBEEF;
        DWORD Type = 0xDEADBEEF;
        UVCP_CONSTANT Value = (UVCP_CONSTANT)1;
        ULONG Chars = 0xDEADBEEF;
        mdMethodDef Setter = 0xDEADBEEF;
        mdMethodDef Getter = 0xDEADBEEF;
        mdMethodDef Others[4] = { 0xDEADBEEF, 0xDEADBEEF, 0xDEADBEEF, 0xDEADBEEF };
        ULONG OtherCount = 0xDEADBEEF;
        HRESULT hr = S.Import->GetPropertyProps(Property, &Class, NULL, 0, NULL, &Flags, &Sig, &SigSize, &Type, &Value, &Chars, &Setter, &Getter, Others, 1, &OtherCount);

        Fmt(Out, "%08lx class %08lx flags %lx set %08lx get %08lx others %lu %08lx %08lx sig ", hr, Class, Flags, Setter, Getter, OtherCount, Others[0], Others[1]);
        Pointer(Out, S, Sig);
        Bytes(Out, Sig, Sig ? SigSize : 0);
        CheckConstant(Out, S, hr, Type, Value, Chars);
        NameProbe(Out, [&](LPWSTR Buffer, ULONG Size, ULONG *Needed)
        {
            return S.Import->GetPropertyProps(Property, NULL, Buffer, Size, Needed, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0, NULL);
        });
    });

    Check(Str("GetNameFromToken %08lx", Property), [&](Side &S, std::string &Out)
    {
        MDUTF8CSTR Text = NULL;
        HRESULT hr = S.Import->GetNameFromToken(Property, &Text);

        Fmt(Out, "%08lx ", hr);
        Pointer(Out, S, Text);
    });

    CheckCustomAttributes(Property);
}

static
void
CheckEvent(
    _In_ mdEvent Event)
{
    Check(Str("GetEventProps %08lx", Event), [&](Side &S, std::string &Out)
    {
        mdTypeDef Class = 0xDEADBEEF;
        DWORD Flags = 0xDEADBEEF;
        mdToken Type = 0xDEADBEEF;
        mdMethodDef Add = 0xDEADBEEF;
        mdMethodDef Remove = 0xDEADBEEF;
        mdMethodDef Fire = 0xDEADBEEF;
        mdMethodDef Others[4] = { 0xDEADBEEF, 0xDEADBEEF, 0xDEADBEEF, 0xDEADBEEF };
        ULONG OtherCount = 0xDEADBEEF;
        HRESULT hr = S.Import->GetEventProps(Event, &Class, NULL, 0, NULL, &Flags, &Type, &Add, &Remove, &Fire, Others, 1, &OtherCount);

        Fmt(Out, "%08lx class %08lx flags %lx type %08lx add %08lx remove %08lx fire %08lx others %lu %08lx %08lx", hr, Class, Flags, Type, Add, Remove, Fire, OtherCount, Others[0], Others[1]);
        NameProbe(Out, [&](LPWSTR Buffer, ULONG Size, ULONG *Needed)
        {
            return S.Import->GetEventProps(Event, NULL, Buffer, Size, Needed, NULL, NULL, NULL, NULL, NULL, NULL, 0, NULL);
        });
    });

    CheckCustomAttributes(Event);
}

static
void
CheckTypeDef(
    _In_ mdTypeDef Type)
{
    std::vector<mdToken> Tokens;
    std::wstring FullName = NameOf(Theirs, Type);
    mdTypeDef Enclosing = 0;

    Check(Str("GetTypeDefProps %08lx", Type), [&](Side &S, std::string &Out)
    {
        DWORD Flags = 0xDEADBEEF;
        mdToken Extends = 0xDEADBEEF;
        HRESULT hr = S.Import->GetTypeDefProps(Type, NULL, 0, NULL, &Flags, &Extends);

        Fmt(Out, "%08lx flags %lx extends %08lx", hr, Flags, Extends);
        NameProbe(Out, [&](LPWSTR Buffer, ULONG Size, ULONG *Needed) { return S.Import->GetTypeDefProps(Type, Buffer, Size, Needed, NULL, NULL); });
    });

    Check(Str("GetNestedClassProps %08lx", Type), [&](Side &S, std::string &Out)
    {
        mdTypeDef Outer = 0xDEADBEEF;
        HRESULT hr = S.Import->GetNestedClassProps(Type, &Outer);

        Fmt(Out, "%08lx %08lx", hr, Outer);
        if (&S == &Theirs && SUCCEEDED(hr))
            Enclosing = Outer;
    });

    Check(Str("FindTypeDefByName %ls %08lx", FullName.c_str(), Enclosing), [&](Side &S, std::string &Out)
    {
        mdTypeDef Found = 0xDEADBEEF;
        HRESULT hr;

        hr = S.Import->FindTypeDefByName(FullName.c_str(), Enclosing, &Found);
        Fmt(Out, "%08lx %08lx", hr, Found);
        Found = 0xDEADBEEF;
        hr = S.Import->FindTypeDefByName(FullName.c_str(), Enclosing ? 0 : 0x02000001, &Found);
        Fmt(Out, " other %08lx %08lx", hr, Found);
        Found = 0xDEADBEEF;
        hr = S.Import->FindTypeDefByName(FullName.c_str(), 1, &Found);
        Fmt(Out, " one %08lx %08lx", hr, Found);
    });

    Check(Str("GetNameFromToken %08lx", Type), [&](Side &S, std::string &Out)
    {
        MDUTF8CSTR Text = NULL;
        HRESULT hr = S.Import->GetNameFromToken(Type, &Text);

        Fmt(Out, "%08lx ", hr);
        Pointer(Out, S, Text);
    });

    Check(Str("GetClassLayout %08lx", Type), [&](Side &S, std::string &Out)
    {
        DWORD Pack = 0xDEADBEEF;
        COR_FIELD_OFFSET Offsets[4];
        ULONG Count = 0xDEADBEEF;
        ULONG Size = 0xDEADBEEF;
        HRESULT hr;

        hr = S.Import->GetClassLayout(Type, &Pack, NULL, 0, NULL, &Size);
        Fmt(Out, "%08lx %lx %lx", hr, Pack, Size);
        hr = S.Import->GetClassLayout(Type, &Pack, Offsets, 4, &Count, &Size);
        Fmt(Out, " %08lx %lx %lx %lu", hr, Pack, Size, Count);
    });

    Check(Str("IsGlobal %08lx", Type), [&](Side &S, std::string &Out)
    {
        int Global = 7;
        HRESULT hr = S.Import->IsGlobal(Type, &Global);

        Fmt(Out, "%08lx %d", hr, Global);
    });

    Tokens = CheckEnum(Str("EnumInterfaceImpls %08lx", Type), [&](Side &S, HCORENUM *Enum, mdToken *Out, ULONG Max, ULONG *Got)
    {
        return S.Import->EnumInterfaceImpls(Enum, Type, Out, Max, Got);
    });
    for (mdToken Impl : Tokens)
    {
        Check(Str("GetInterfaceImplProps %08lx", Impl), [&](Side &S, std::string &Out)
        {
            mdTypeDef Class = 0xDEADBEEF;
            mdToken Interface = 0xDEADBEEF;
            HRESULT hr = S.Import->GetInterfaceImplProps(Impl, &Class, &Interface);

            Fmt(Out, "%08lx %08lx %08lx", hr, Class, Interface);
        });
        CheckCustomAttributes(Impl);
    }

    CheckEnum(Str("EnumMembers %08lx", Type), [&](Side &S, HCORENUM *Enum, mdToken *Out, ULONG Max, ULONG *Got)
    {
        return S.Import->EnumMembers(Enum, Type, Out, Max, Got);
    });

    CheckEnum(Str("EnumMethodsWithName %08lx null", Type), [&](Side &S, HCORENUM *Enum, mdToken *Out, ULONG Max, ULONG *Got)
    {
        return S.Import->EnumMethodsWithName(Enum, Type, NULL, Out, Max, Got);
    });

    CheckEnum(Str("EnumMethodImpls %08lx", Type), [&](Side &S, HCORENUM *Enum, mdToken *Out, ULONG Max, ULONG *Got)
    {
        mdToken Decls[3];
        HRESULT hr = S.Import->EnumMethodImpls(Enum, Type, Out, Decls, Max, Got);

        /* Fold the declarations into the bodies so both halves get compared */
        if (hr == S_OK)
        {
            for (ULONG Index = 0; Index < *Got; Index++)
                Out[Index] ^= Decls[Index] * 31;
        }
        return hr;
    });

    CheckEnum(Str("EnumMemberRefs %08lx", Type), [&](Side &S, HCORENUM *Enum, mdToken *Out, ULONG Max, ULONG *Got)
    {
        return S.Import->EnumMemberRefs(Enum, Type, Out, Max, Got);
    });

    Tokens = CheckEnum(Str("EnumMethods %08lx", Type), [&](Side &S, HCORENUM *Enum, mdToken *Out, ULONG Max, ULONG *Got)
    {
        return S.Import->EnumMethods(Enum, Type, Out, Max, Got);
    });
    for (mdToken Method : Tokens)
        CheckMethod(Method);

    Tokens = CheckEnum(Str("EnumFields %08lx", Type), [&](Side &S, HCORENUM *Enum, mdToken *Out, ULONG Max, ULONG *Got)
    {
        return S.Import->EnumFields(Enum, Type, Out, Max, Got);
    });
    for (mdToken Field : Tokens)
        CheckField(Field);

    Tokens = CheckEnum(Str("EnumProperties %08lx", Type), [&](Side &S, HCORENUM *Enum, mdToken *Out, ULONG Max, ULONG *Got)
    {
        return S.Import->EnumProperties(Enum, Type, Out, Max, Got);
    });
    for (mdToken Property : Tokens)
        CheckProperty(Property);

    Tokens = CheckEnum(Str("EnumEvents %08lx", Type), [&](Side &S, HCORENUM *Enum, mdToken *Out, ULONG Max, ULONG *Got)
    {
        return S.Import->EnumEvents(Enum, Type, Out, Max, Got);
    });
    for (mdToken Event : Tokens)
        CheckEvent(Event);

    Tokens = CheckEnum(Str("EnumGenericParams %08lx", Type), [&](Side &S, HCORENUM *Enum, mdToken *Out, ULONG Max, ULONG *Got)
    {
        return S.Import->EnumGenericParams(Enum, Type, Out, Max, Got);
    });
    for (mdToken Param : Tokens)
    {
        std::vector<mdToken> Constraints;

        Check(Str("GetGenericParamProps %08lx", Param), [&](Side &S, std::string &Out)
        {
            ULONG Sequence = 0xDEADBEEF;
            DWORD Flags = 0xDEADBEEF;
            mdToken Owner = 0xDEADBEEF;
            DWORD Reserved = 0xDEADBEEF;
            HRESULT hr = S.Import->GetGenericParamProps(Param, &Sequence, &Flags, &Owner, &Reserved, NULL, 0, NULL);

            Fmt(Out, "%08lx seq %lu flags %lx owner %08lx reserved %lx", hr, Sequence, Flags, Owner, Reserved);
            NameProbe(Out, [&](LPWSTR Buffer, ULONG Size, ULONG *Needed)
            {
                return S.Import->GetGenericParamProps(Param, NULL, NULL, NULL, NULL, Buffer, Size, Needed);
            });
        });

        Constraints = CheckEnum(Str("EnumGenericParamConstraints %08lx", Param), [&](Side &S, HCORENUM *Enum, mdToken *Out, ULONG Max, ULONG *Got)
        {
            return S.Import->EnumGenericParamConstraints(Enum, Param, Out, Max, Got);
        });
        for (mdToken Constraint : Constraints)
        {
            Check(Str("GetGenericParamConstraintProps %08lx", Constraint), [&](Side &S, std::string &Out)
            {
                mdGenericParam Owner = 0xDEADBEEF;
                mdToken ConstraintType = 0xDEADBEEF;
                HRESULT hr = S.Import->GetGenericParamConstraintProps(Constraint, &Owner, &ConstraintType);

                Fmt(Out, "%08lx %08lx %08lx", hr, Owner, ConstraintType);
            });
        }
        CheckCustomAttributes(Param);
    }

    CheckCustomAttributes(Type);
}

static
void
CheckTypeRefs()
{
    std::vector<mdToken> Refs;

    Refs = CheckEnum("EnumTypeRefs", [&](Side &S, HCORENUM *Enum, mdToken *Out, ULONG Max, ULONG *Got)
    {
        return S.Import->EnumTypeRefs(Enum, Out, Max, Got);
    });

    for (mdToken Ref : Refs)
    {
        mdToken Scope = 0;
        std::wstring Name = NameOf(Theirs, Ref);
        std::vector<mdToken> Members;

        Check(Str("GetTypeRefProps %08lx", Ref), [&](Side &S, std::string &Out)
        {
            mdToken ResolutionScope = 0xDEADBEEF;
            HRESULT hr = S.Import->GetTypeRefProps(Ref, &ResolutionScope, NULL, 0, NULL);

            Fmt(Out, "%08lx scope %08lx", hr, ResolutionScope);
            NameProbe(Out, [&](LPWSTR Buffer, ULONG Size, ULONG *Needed) { return S.Import->GetTypeRefProps(Ref, NULL, Buffer, Size, Needed); });
            if (&S == &Theirs)
                Scope = ResolutionScope;
        });

        Check(Str("FindTypeRef %08lx %ls", Scope, Name.c_str()), [&](Side &S, std::string &Out)
        {
            mdTypeRef Found = 0xDEADBEEF;
            HRESULT hr = S.Import->FindTypeRef(Scope, Name.c_str(), &Found);

            Fmt(Out, "%08lx %08lx", hr, Found);
            Found = 0xDEADBEEF;
            hr = S.Import->FindTypeRef(0, Name.c_str(), &Found);
            Fmt(Out, " nil %08lx %08lx", hr, Found);
        });

        Check(Str("GetNameFromToken %08lx", Ref), [&](Side &S, std::string &Out)
        {
            MDUTF8CSTR Text = NULL;
            HRESULT hr = S.Import->GetNameFromToken(Ref, &Text);

            Fmt(Out, "%08lx ", hr);
            Pointer(Out, S, Text);
        });

        Members = CheckEnum(Str("EnumMemberRefs %08lx", Ref), [&](Side &S, HCORENUM *Enum, mdToken *Out, ULONG Max, ULONG *Got)
        {
            return S.Import->EnumMemberRefs(Enum, Ref, Out, Max, Got);
        });

        CheckCustomAttributes(Ref);
    }
}

static
void
CheckMemberRefs()
{
    ULONG Rows = RowsOf(10);

    for (ULONG Rid = 1; Rid <= Rows; Rid++)
    {
        mdMemberRef Ref = TokenFromRid(Rid, mdtMemberRef);
        std::wstring Name = NameOf(Theirs, Ref);
        mdToken Parent = 0;
        std::vector<BYTE> Signature;

        Check(Str("GetMemberRefProps %08lx", Ref), [&](Side &S, std::string &Out)
        {
            mdToken Class = 0xDEADBEEF;
            PCCOR_SIGNATURE Sig = NULL;
            ULONG SigSize = 0xDEADBEEF;
            HRESULT hr = S.Import->GetMemberRefProps(Ref, &Class, NULL, 0, NULL, &Sig, &SigSize);

            Fmt(Out, "%08lx class %08lx sig ", hr, Class);
            Pointer(Out, S, Sig);
            Bytes(Out, Sig, Sig ? SigSize : 0);
            NameProbe(Out, [&](LPWSTR Buffer, ULONG Size, ULONG *Needed) { return S.Import->GetMemberRefProps(Ref, NULL, Buffer, Size, Needed, NULL, NULL); });
            if (&S == &Theirs)
            {
                Parent = Class;
                if (Sig)
                    Signature.assign(Sig, Sig + SigSize);
            }
        });

        Check(Str("FindMemberRef %08lx %ls", Parent, Name.c_str()), [&](Side &S, std::string &Out)
        {
            mdMemberRef Found = 0xDEADBEEF;
            HRESULT hr = S.Import->FindMemberRef(Parent, Name.c_str(), Signature.data(), (ULONG)Signature.size(), &Found);

            Fmt(Out, "%08lx %08lx", hr, Found);
            Found = 0xDEADBEEF;
            hr = S.Import->FindMemberRef(Parent, Name.c_str(), NULL, 0, &Found);
            Fmt(Out, " nosig %08lx %08lx", hr, Found);
            Found = 0xDEADBEEF;
            hr = S.Import->FindMemberRef(Parent, L"", NULL, 0, &Found);
            Fmt(Out, " noname %08lx %08lx", hr, Found);
        });

        CheckEnum(Str("EnumMethodSpecs %08lx", Ref), [&](Side &S, HCORENUM *Enum, mdToken *Out, ULONG Max, ULONG *Got)
        {
            return S.Import->EnumMethodSpecs(Enum, Ref, Out, Max, Got);
        });
    }
}

static
void
CheckMisc()
{
    std::vector<mdToken> Tokens;

    Tokens = CheckEnum("EnumTypeSpecs", [&](Side &S, HCORENUM *Enum, mdToken *Out, ULONG Max, ULONG *Got)
    {
        return S.Import->EnumTypeSpecs(Enum, Out, Max, Got);
    });
    for (mdToken Spec : Tokens)
    {
        Check(Str("GetTypeSpecFromToken %08lx", Spec), [&](Side &S, std::string &Out)
        {
            PCCOR_SIGNATURE Sig = NULL;
            ULONG Size = 0xDEADBEEF;
            HRESULT hr = S.Import->GetTypeSpecFromToken(Spec, &Sig, &Size);

            Fmt(Out, "%08lx ", hr);
            Pointer(Out, S, Sig);
            Bytes(Out, Sig, Sig ? Size : 0);
        });
        CheckEnum(Str("EnumMemberRefs %08lx", Spec), [&](Side &S, HCORENUM *Enum, mdToken *Out, ULONG Max, ULONG *Got)
        {
            return S.Import->EnumMemberRefs(Enum, Spec, Out, Max, Got);
        });
        CheckCustomAttributes(Spec);
    }

    Tokens = CheckEnum("EnumModuleRefs", [&](Side &S, HCORENUM *Enum, mdToken *Out, ULONG Max, ULONG *Got)
    {
        return S.Import->EnumModuleRefs(Enum, Out, Max, Got);
    });
    for (mdToken Ref : Tokens)
    {
        Check(Str("GetModuleRefProps %08lx", Ref), [&](Side &S, std::string &Out)
        {
            NameProbe(Out, [&](LPWSTR Buffer, ULONG Size, ULONG *Needed) { return S.Import->GetModuleRefProps(Ref, Buffer, Size, Needed); });
        });
    }

    Tokens = CheckEnum("EnumSignatures", [&](Side &S, HCORENUM *Enum, mdToken *Out, ULONG Max, ULONG *Got)
    {
        return S.Import->EnumSignatures(Enum, Out, Max, Got);
    });
    for (mdToken Signature : Tokens)
    {
        Check(Str("GetSigFromToken %08lx", Signature), [&](Side &S, std::string &Out)
        {
            PCCOR_SIGNATURE Sig = NULL;
            ULONG Size = 0xDEADBEEF;
            HRESULT hr = S.Import->GetSigFromToken(Signature, &Sig, &Size);

            Fmt(Out, "%08lx ", hr);
            Bytes(Out, Sig, Sig ? Size : 0);
        });
    }

    Tokens = CheckEnum("EnumUserStrings", [&](Side &S, HCORENUM *Enum, mdToken *Out, ULONG Max, ULONG *Got)
    {
        return S.Import->EnumUserStrings(Enum, Out, Max, Got);
    });
    for (mdToken String : Tokens)
    {
        Check(Str("GetUserString %08lx", String), [&](Side &S, std::string &Out)
        {
            NameProbe(Out, [&](LPWSTR Buffer, ULONG Size, ULONG *Needed) { return S.Import->GetUserString(String, Buffer, Size, Needed); });
        });
    }

    CheckEnum("EnumMethodSpecs 0", [&](Side &S, HCORENUM *Enum, mdToken *Out, ULONG Max, ULONG *Got)
    {
        return S.Import->EnumMethodSpecs(Enum, 0, Out, Max, Got);
    });

    CheckEnum("EnumPermissionSets 0", [&](Side &S, HCORENUM *Enum, mdToken *Out, ULONG Max, ULONG *Got)
    {
        return S.Import->EnumPermissionSets(Enum, 0, 0, Out, Max, Got);
    });

    CheckEnum("EnumCustomAttributes all", [&](Side &S, HCORENUM *Enum, mdToken *Out, ULONG Max, ULONG *Got)
    {
        return S.Import->EnumCustomAttributes(Enum, 0, 0, Out, Max, Got);
    });

    CheckEnum("EnumMembers nil", [&](Side &S, HCORENUM *Enum, mdToken *Out, ULONG Max, ULONG *Got)
    {
        return S.Import->EnumMembers(Enum, 0, Out, Max, Got);
    });

    CheckEnum("EnumMethods nil", [&](Side &S, HCORENUM *Enum, mdToken *Out, ULONG Max, ULONG *Got)
    {
        return S.Import->EnumMethods(Enum, 0x02000000, Out, Max, Got);
    });

    CheckEnum("EnumProperties nil", [&](Side &S, HCORENUM *Enum, mdToken *Out, ULONG Max, ULONG *Got)
    {
        return S.Import->EnumProperties(Enum, 0x02000000, Out, Max, Got);
    });

    CheckEnum("EnumMemberRefs nil", [&](Side &S, HCORENUM *Enum, mdToken *Out, ULONG Max, ULONG *Got)
    {
        return S.Import->EnumMemberRefs(Enum, 0, Out, Max, Got);
    });

    CheckEnum("EnumGenericParamConstraints wrong", [&](Side &S, HCORENUM *Enum, mdToken *Out, ULONG Max, ULONG *Got)
    {
        return S.Import->EnumGenericParamConstraints(Enum, 0x02000002, Out, Max, Got);
    });

    CheckCustomAttributes(TokenFromRid(1, mdtModule));
    CheckCustomAttributes(TokenFromRid(1, mdtAssembly));

    /* Validity and names for every token kind at its edges */
    Check("IsValidToken", [&](Side &S, std::string &Out)
    {
        static const ULONG Tables[] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23,
                                        24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 0x70, 0x71, 0x72, 0xff };

        for (ULONG Index = 0; Index < sizeof(Tables) / sizeof(Tables[0]); Index++)
        {
            ULONG Rows = (Tables[Index] < 45) ? RowsOf(Tables[Index]) : 0;
            mdToken Type = Tables[Index] << 24;
            ULONG Rids[] = { 0, 1, Rows, Rows + 1, 0xFFFFFF };

            if (Tables[Index] == 0x70)
            {
                ULONG HeapSize = 0;

                Theirs.Tables->GetUserStringHeapSize(&HeapSize);
                Rids[2] = HeapSize - 1;
                Rids[3] = HeapSize;
            }
            for (ULONG Rid = 0; Rid < 5; Rid++)
                Fmt(Out, "%d", S.Import->IsValidToken(Type | Rids[Rid]));
            Out += ' ';
        }
    });

    Check("GetNameFromToken edges", [&](Side &S, std::string &Out)
    {
        static const ULONG Tables[] = { 0, 1, 2, 4, 6, 8, 9, 10, 12, 20, 23, 26, 27, 32, 35, 42, 0x70 };

        for (ULONG Index = 0; Index < sizeof(Tables) / sizeof(Tables[0]); Index++)
        {
            ULONG Rows = (Tables[Index] < 45) ? RowsOf(Tables[Index]) : 0;
            ULONG Rids[] = { 0, 1, Rows + 1 };

            for (ULONG Rid = 0; Rid < 3; Rid++)
            {
                MDUTF8CSTR Text = (MDUTF8CSTR)1;
                HRESULT hr = S.Import->GetNameFromToken((Tables[Index] << 24) | Rids[Rid], &Text);

                Fmt(Out, " %08lx:", hr);
                if (Text == (MDUTF8CSTR)1)
                    Out += "untouched";
                else
                    Pointer(Out, S, Text);
            }
        }
    });

    /* Every getter on tokens that do not exist */
    struct EDGE
    {
        mdToken Type;
        ULONG Table;
    };
    static const EDGE Edges[] =
    {
        { mdtTypeDef, 2 }, { mdtTypeRef, 1 }, { mdtMethodDef, 6 }, { mdtFieldDef, 4 }, { mdtParamDef, 8 },
        { mdtInterfaceImpl, 9 }, { mdtMemberRef, 10 }, { mdtCustomAttribute, 12 }, { mdtEvent, 20 },
        { mdtProperty, 23 }, { mdtModuleRef, 26 }, { mdtTypeSpec, 27 }, { mdtGenericParam, 42 },
        { mdtGenericParamConstraint, 44 }, { mdtAssemblyRef, 35 }, { mdtSignature, 17 }, { mdtMethodSpec, 43 },
    };

    for (const EDGE &Edge : Edges)
    {
        for (mdToken Token : EdgeTokens(Edge.Type, RowsOf(Edge.Table)))
        {
            Check(Str("Edge %08lx", Token), [&](Side &S, std::string &Out)
            {
                WCHAR Buffer[64];
                ULONG Needed = 0xDEADBEEF;
                mdToken A = 0xDEADBEEF;
                mdToken B = 0xDEADBEEF;
                DWORD Flags = 0xDEADBEEF;
                PCCOR_SIGNATURE Sig = (PCCOR_SIGNATURE)1;
                ULONG Size = 0xDEADBEEF;
                HRESULT hr;

                switch (Edge.Type)
                {
                    case mdtTypeDef:
                        hr = S.Import->GetTypeDefProps(Token, Buffer, 64, &Needed, &Flags, &A);
                        Fmt(Out, "%08lx %lu %lx %08lx", hr, Needed, Flags, A);
                        hr = S.Import->GetNestedClassProps(Token, &B);
                        Fmt(Out, " nested %08lx", hr);
                        break;
                    case mdtTypeRef:
                        hr = S.Import->GetTypeRefProps(Token, &A, Buffer, 64, &Needed);
                        Fmt(Out, "%08lx %lu %08lx", hr, Needed, A);
                        break;
                    case mdtMethodDef:
                        hr = S.Import->GetMethodProps(Token, &A, Buffer, 64, &Needed, &Flags, &Sig, &Size, NULL, NULL);
                        Fmt(Out, "%08lx %lu %08lx %lx", hr, Needed, A, Flags);
                        break;
                    case mdtFieldDef:
                        hr = S.Import->GetFieldProps(Token, &A, Buffer, 64, &Needed, &Flags, &Sig, &Size, NULL, NULL, NULL);
                        Fmt(Out, "%08lx %lu %08lx %lx", hr, Needed, A, Flags);
                        break;
                    case mdtParamDef:
                        hr = S.Import->GetParamProps(Token, &A, (ULONG *)&B, Buffer, 64, &Needed, &Flags, NULL, NULL, NULL);
                        Fmt(Out, "%08lx %lu %08lx", hr, Needed, A);
                        break;
                    case mdtInterfaceImpl:
                        hr = S.Import->GetInterfaceImplProps(Token, &A, &B);
                        Fmt(Out, "%08lx %08lx %08lx", hr, A, B);
                        break;
                    case mdtMemberRef:
                        hr = S.Import->GetMemberRefProps(Token, &A, Buffer, 64, &Needed, &Sig, &Size);
                        Fmt(Out, "%08lx %lu %08lx", hr, Needed, A);
                        break;
                    case mdtCustomAttribute:
                        hr = S.Import->GetCustomAttributeProps(Token, &A, &B, NULL, NULL);
                        Fmt(Out, "%08lx %08lx %08lx", hr, A, B);
                        break;
                    case mdtEvent:
                        hr = S.Import->GetEventProps(Token, &A, Buffer, 64, &Needed, &Flags, &B, NULL, NULL, NULL, NULL, 0, NULL);
                        Fmt(Out, "%08lx %lu %08lx", hr, Needed, A);
                        break;
                    case mdtProperty:
                        hr = S.Import->GetPropertyProps(Token, &A, Buffer, 64, &Needed, &Flags, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0, NULL);
                        Fmt(Out, "%08lx %lu %08lx", hr, Needed, A);
                        break;
                    case mdtModuleRef:
                        hr = S.Import->GetModuleRefProps(Token, Buffer, 64, &Needed);
                        Fmt(Out, "%08lx %lu", hr, Needed);
                        break;
                    case mdtTypeSpec:
                        hr = S.Import->GetTypeSpecFromToken(Token, &Sig, &Size);
                        Fmt(Out, "%08lx", hr);
                        break;
                    case mdtGenericParam:
                        hr = S.Import->GetGenericParamProps(Token, (ULONG *)&A, &Flags, &B, NULL, Buffer, 64, &Needed);
                        Fmt(Out, "%08lx %lu %08lx", hr, Needed, B);
                        break;
                    case mdtGenericParamConstraint:
                        hr = S.Import->GetGenericParamConstraintProps(Token, &A, &B);
                        Fmt(Out, "%08lx %08lx %08lx", hr, A, B);
                        break;
                    case mdtAssemblyRef:
                        hr = S.Assembly->GetAssemblyRefProps(Token, NULL, NULL, Buffer, 64, &Needed, NULL, NULL, NULL, &Flags);
                        Fmt(Out, "%08lx %lu", hr, Needed);
                        break;
                    case mdtSignature:
                        hr = S.Import->GetSigFromToken(Token, &Sig, &Size);
                        Fmt(Out, "%08lx", hr);
                        break;
                    case mdtMethodSpec:
                        hr = S.Import->GetMethodSpecProps(Token, &A, &Sig, &Size);
                        Fmt(Out, "%08lx", hr);
                        break;
                }
            });
        }
    }

    Check("FindTypeDefByName misc", [&](Side &S, std::string &Out)
    {
        static const WCHAR *Names[] = { L"", L"Nope", L"Windows.Nope", L".Nope", L"Windows..Nope", L"Windows.Foundation.IClosable", L"IClosable", L"<Module>" };

        for (ULONG Index = 0; Index < sizeof(Names) / sizeof(Names[0]); Index++)
        {
            mdTypeDef Found = 0xDEADBEEF;
            HRESULT hr = S.Import->FindTypeDefByName(Names[Index], 0, &Found);

            Fmt(Out, " %08lx:%08lx", hr, Found);
        }
        Fmt(Out, " null %08lx", S.Import->FindTypeDefByName(NULL, 0, NULL));
    });

    Check("FindMethod misc", [&](Side &S, std::string &Out)
    {
        mdMethodDef Found = 0xDEADBEEF;
        HRESULT hr = S.Import->FindMethod(0x02000002, NULL, NULL, 0, &Found);

        Fmt(Out, "%08lx %08lx", hr, Found);
        Found = 0xDEADBEEF;
        hr = S.Import->FindMethod(0x02FFFFFF, L"x", NULL, 0, &Found);
        Fmt(Out, " %08lx %08lx", hr, Found);
        Found = 0xDEADBEEF;
        hr = S.Import->FindField(0x02FFFFFF, L"x", NULL, 0, &Found);
        Fmt(Out, " %08lx %08lx", hr, Found);
    });
}

static
void
CheckAssembly()
{
    std::vector<mdToken> Tokens;

    Check("GetAssemblyProps", [&](Side &S, std::string &Out)
    {
        mdAssembly Assembly = 0xDEADBEEF;
        HRESULT hr = S.Assembly->GetAssemblyFromScope(&Assembly);
        const void *Key = NULL;
        ULONG KeySize = 0xDEADBEEF;
        ULONG Hash = 0xDEADBEEF;
        DWORD Flags = 0xDEADBEEF;
        ASSEMBLYMETADATA Metadata;
        WCHAR Locale[16];

        Fmt(Out, "%08lx %08lx", hr, Assembly);
        if (FAILED(hr))
            return;

        ZeroMemory(&Metadata, sizeof(Metadata));
        Metadata.szLocale = Locale;
        Metadata.cbLocale = 16;
        Metadata.ulProcessor = 7;
        Metadata.ulOS = 7;
        hr = S.Assembly->GetAssemblyProps(Assembly, &Key, &KeySize, &Hash, NULL, 0, NULL, &Metadata, &Flags);
        Fmt(Out, " %08lx hash %lx flags %lx ver %u.%u.%u.%u locale %lu proc %lu os %lu key ", hr, Hash, Flags,
            Metadata.usMajorVersion, Metadata.usMinorVersion, Metadata.usBuildNumber, Metadata.usRevisionNumber,
            Metadata.cbLocale, Metadata.ulProcessor, Metadata.ulOS);
        Bytes(Out, Key, Key ? KeySize : 0);
        NameProbe(Out, [&](LPWSTR Buffer, ULONG Size, ULONG *Needed)
        {
            return S.Assembly->GetAssemblyProps(Assembly, NULL, NULL, NULL, Buffer, Size, Needed, NULL, NULL);
        });
    });

    Tokens = CheckEnum("EnumAssemblyRefs", [&](Side &S, HCORENUM *Enum, mdToken *Out, ULONG Max, ULONG *Got)
    {
        return S.Assembly->EnumAssemblyRefs(Enum, Out, Max, Got);
    });
    for (mdToken Ref : Tokens)
    {
        Check(Str("GetAssemblyRefProps %08lx", Ref), [&](Side &S, std::string &Out)
        {
            const void *Key = NULL;
            ULONG KeySize = 0xDEADBEEF;
            const void *Hash = NULL;
            ULONG HashSize = 0xDEADBEEF;
            DWORD Flags = 0xDEADBEEF;
            ASSEMBLYMETADATA Metadata;
            WCHAR Locale[16];
            HRESULT hr;

            ZeroMemory(&Metadata, sizeof(Metadata));
            Metadata.szLocale = Locale;
            Metadata.cbLocale = 16;
            hr = S.Assembly->GetAssemblyRefProps(Ref, &Key, &KeySize, NULL, 0, NULL, &Metadata, &Hash, &HashSize, &Flags);
            Fmt(Out, "%08lx flags %lx ver %u.%u.%u.%u locale %lu key ", hr, Flags,
                Metadata.usMajorVersion, Metadata.usMinorVersion, Metadata.usBuildNumber, Metadata.usRevisionNumber, Metadata.cbLocale);
            Bytes(Out, Key, Key ? KeySize : 0);
            Out += " hash ";
            Bytes(Out, Hash, Hash ? HashSize : 0);
            NameProbe(Out, [&](LPWSTR Buffer, ULONG Size, ULONG *Needed)
            {
                return S.Assembly->GetAssemblyRefProps(Ref, NULL, NULL, Buffer, Size, Needed, NULL, NULL, NULL, NULL);
            });
        });
        CheckCustomAttributes(Ref);
    }

    CheckEnum("EnumFiles", [&](Side &S, HCORENUM *Enum, mdToken *Out, ULONG Max, ULONG *Got)
    {
        return S.Assembly->EnumFiles(Enum, Out, Max, Got);
    });

    CheckEnum("EnumExportedTypes", [&](Side &S, HCORENUM *Enum, mdToken *Out, ULONG Max, ULONG *Got)
    {
        return S.Assembly->EnumExportedTypes(Enum, Out, Max, Got);
    });

    CheckEnum("EnumManifestResources", [&](Side &S, HCORENUM *Enum, mdToken *Out, ULONG Max, ULONG *Got)
    {
        return S.Assembly->EnumManifestResources(Enum, Out, Max, Got);
    });

    Check("FindAssemblyMisc", [&](Side &S, std::string &Out)
    {
        mdToken Found = 0xDEADBEEF;
        HRESULT hr = S.Assembly->FindManifestResourceByName(L"x", &Found);

        Fmt(Out, "%08lx %08lx", hr, Found);
        Found = 0xDEADBEEF;
        hr = S.Assembly->FindExportedTypeByName(L"A.B", 0, &Found);
        Fmt(Out, " %08lx %08lx", hr, Found);
        Fmt(Out, " %08lx", S.Assembly->FindAssembliesByName(NULL, NULL, L"x", NULL, 0, NULL));
    });
}

/* How CheckFile opens its scopes: from the path, or from memory when OpenData is set */
static const void *OpenData;
static ULONG OpenSize;
static DWORD OpenFlags = ofRead;

static
BOOL
OpenSide(
    _Inout_ Side &S,
    _In_ PCWSTR Path)
{
    IUnknown *Unknown = NULL;
    HRESULT hr;

    if (OpenData)
        hr = S.Dispenser->OpenScopeOnMemory(OpenData, OpenSize, OpenFlags, IID_IMetaDataImport2, &Unknown);
    else
        hr = S.Dispenser->OpenScope(Path, OpenFlags, IID_IMetaDataImport2, &Unknown);
    if (FAILED(hr))
    {
        printf("%s: OpenScope failed %08lx\n", S.Label, hr);
        return FALSE;
    }

    S.Import = (IMetaDataImport2 *)Unknown;
    S.Import->QueryInterface(IID_IMetaDataAssemblyImport, (void **)&S.Assembly);
    S.Import->QueryInterface(IID_IMetaDataTables2, (void **)&S.Tables);
    S.Tables->GetMetaDataStorage((const void **)&S.Root, &S.RootSize);
    return S.Assembly && S.Tables;
}

static
void
CloseSide(
    _Inout_ Side &S)
{
    if (S.Tables)
        S.Tables->Release();
    if (S.Assembly)
        S.Assembly->Release();
    if (S.Import)
        S.Import->Release();
    S.Tables = NULL;
    S.Assembly = NULL;
    S.Import = NULL;
}

static
void
CheckFile(
    _In_ PCWSTR Path)
{
    std::vector<mdToken> Types;
    static char Name[MAX_PATH];

    WideCharToMultiByte(CP_UTF8, 0, wcsrchr(Path, L'\\') + 1, -1, Name, sizeof(Name), NULL, NULL);
    if (OpenData)
        strcat(Name, *(const ULONG *)OpenData == 0x424A5342 ? " (raw memory)" : " (image memory)");
    else if (OpenFlags & ofCopyMemory)
        strcat(Name, " (copied)");
    CurrentFile = Name;
    FileDiffs = 0;

    if (!OpenSide(Ours, Path) || !OpenSide(Theirs, Path))
    {
        CloseSide(Ours);
        CloseSide(Theirs);
        TotalDiffs++;
        return;
    }

    CheckTables();
    CheckScope();

    Types = CheckEnum("EnumTypeDefs", [&](Side &S, HCORENUM *Enum, mdToken *Out, ULONG Max, ULONG *Got)
    {
        return S.Import->EnumTypeDefs(Enum, Out, Max, Got);
    });

    CheckTypeDef(TokenFromRid(1, mdtTypeDef));
    for (mdToken Type : Types)
        CheckTypeDef(Type);

    CheckTypeRefs();
    CheckMemberRefs();
    CheckMisc();
    CheckAssembly();

    printf("%s: %lu differences\n", Name, FileDiffs);
    CloseSide(Ours);
    CloseSide(Theirs);
}

/* Dispenser behavior and malformed input, once */
static
void
CheckDispensers(
    _In_ PCWSTR SamplePath)
{
    CurrentFile = "dispenser";
    FileDiffs = 0;

    Check("Dispenser stubs", [&](Side &S, std::string &Out)
    {
        IUnknown *Unknown = NULL;
        WCHAR Buffer[MAX_PATH];
        DWORD Size = 0;
        ULONG Count = 0;
        VARIANT Value;

        Fmt(Out, "%08lx", S.Dispenser->DefineScope(CLSID_CorMetaDataDispenser, 0, IID_IMetaDataImport, &Unknown));
        Fmt(Out, " %08lx", S.Dispenser->OpenScopeOnITypeInfo(NULL, 0, IID_IMetaDataImport, &Unknown));
        Fmt(Out, " %08lx", S.Dispenser->GetCORSystemDirectory(Buffer, MAX_PATH, &Size));
        Fmt(Out, " %08lx", S.Dispenser->FindAssembly(NULL, NULL, NULL, L"x", Buffer, MAX_PATH, &Count));
        Fmt(Out, " %08lx", S.Dispenser->FindAssemblyModule(NULL, NULL, NULL, L"x", L"y", Buffer, MAX_PATH, &Count));

        VariantInit(&Value);
        Fmt(Out, " get %08lx %u %lu", S.Dispenser->GetOption(OptionCheckDuplicates, &Value), V_VT(&Value), V_UI4(&Value));
        Fmt(Out, " %08lx %u %lu", S.Dispenser->GetOption(OptionRefToDefCheck, &Value), V_VT(&Value), V_UI4(&Value));
        Fmt(Out, " %08lx %u %lu", S.Dispenser->GetOption(OptionEmitOutOfOrder, &Value), V_VT(&Value), V_UI4(&Value));
        Fmt(Out, " %08lx", S.Dispenser->GetOption(OptionThreadSafety, &Value));
        V_VT(&Value) = VT_UI4;
        V_UI4(&Value) = 5;
        Fmt(Out, " set %08lx", S.Dispenser->SetOption(OptionRefToDefCheck, &Value));
        Fmt(Out, " %08lx %lu", S.Dispenser->GetOption(OptionRefToDefCheck, &Value), V_UI4(&Value));
        Fmt(Out, " %08lx", S.Dispenser->SetOption(OptionImport, &Value));
        V_VT(&Value) = VT_I4;
        Fmt(Out, " %08lx", S.Dispenser->SetOption(OptionThreadSafety, &Value));
        V_VT(&Value) = VT_EMPTY;
        Fmt(Out, " %08lx", S.Dispenser->SetOption(OptionRuntimeVersion, &Value));
    });

    Check("Dispenser opens", [&](Side &S, std::string &Out)
    {
        IUnknown *First = NULL;
        IUnknown *Second = NULL;
        IUnknown *Other = NULL;
        std::wstring Upper = SamplePath;

        for (WCHAR &Char : Upper)
            Char = towupper(Char);

        Fmt(Out, "ro %08lx", S.Dispenser->OpenScope(SamplePath, ofReadOnly, IID_IMetaDataImport, &First));
        Fmt(Out, " again %08lx", S.Dispenser->OpenScope(SamplePath, ofReadOnly, IID_IMetaDataImport, &Second));
        Fmt(Out, " same %d", First == Second);
        if (Second)
            Second->Release();
        Second = NULL;
        Fmt(Out, " upper %08lx", S.Dispenser->OpenScope(Upper.c_str(), ofReadOnly, IID_IMetaDataImport2, &Second));
        Fmt(Out, " same %d", First == Second);
        if (Second)
            Second->Release();
        Second = NULL;
        Fmt(Out, " plain %08lx", S.Dispenser->OpenScope(SamplePath, ofRead, IID_IMetaDataImport, &Second));
        Fmt(Out, " same %d", First == Second);
        if (Second)
            Second->Release();
        Second = NULL;
        Fmt(Out, " file %08lx", S.Dispenser->OpenScope((L"file:" + std::wstring(SamplePath)).c_str(), ofReadOnly, IID_IMetaDataImport, &Second));
        if (Second)
            Second->Release();
        Second = NULL;
        if (First)
        {
            Fmt(Out, " qi emit %08lx", First->QueryInterface(IidMetaDataEmit, (void **)&Other));
            Fmt(Out, " qi tables %08lx", First->QueryInterface(IID_IMetaDataTables, (void **)&Other));
            if (Other)
                Other->Release();
            Other = NULL;
            Fmt(Out, " qi unknown %08lx same %d", First->QueryInterface(IID_IUnknown, (void **)&Other), Other == First);
            if (Other)
                Other->Release();
            First->Release();
        }

        static const DWORD Flags[] = { ofWrite, ofReadOnly | ofWrite, ofTakeOwnership, ofCopyMemory, ofNoTransform, ofCheckIntegrity };
        for (ULONG Index = 0; Index < sizeof(Flags) / sizeof(Flags[0]); Index++)
        {
            Fmt(Out, " flags%lx %08lx", Flags[Index], S.Dispenser->OpenScope(SamplePath, Flags[Index], IID_IMetaDataImport, &Second));
            if (Second)
                Second->Release();
            Second = NULL;
        }

        Fmt(Out, " empty %08lx", S.Dispenser->OpenScope(L"", 0, IID_IMetaDataImport, &Second));
        Fmt(Out, " null %08lx", S.Dispenser->OpenScope(NULL, 0, IID_IMetaDataImport, &Second));
        Fmt(Out, " out %08lx", S.Dispenser->OpenScope(SamplePath, 0, IID_IMetaDataImport, NULL));
        Fmt(Out, " missing %08lx", S.Dispenser->OpenScope(L"C:\\nope\\x.winmd", 0, IID_IMetaDataImport, &Second));
        Fmt(Out, " native %08lx", S.Dispenser->OpenScope(L"C:\\Windows\\System32\\kernel32.dll", 0, IID_IMetaDataImport, &Second));
        Fmt(Out, " ini %08lx", S.Dispenser->OpenScope(L"C:\\Windows\\win.ini", 0, IID_IMetaDataImport, &Second));
        Fmt(Out, " memnull %08lx", S.Dispenser->OpenScopeOnMemory(NULL, 0, 0, IID_IMetaDataImport, &Second));
    });

    /* Malformed images, both as files and as memory */
    HANDLE File = CreateFileW(SamplePath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    DWORD FileSize = GetFileSize(File, NULL);
    std::vector<BYTE> Image(FileSize);
    DWORD Read = 0;
    const void *Root = NULL;
    ULONG RootSize = 0;
    std::vector<BYTE> Raw;

    ReadFile(File, Image.data(), FileSize, &Read, NULL);
    CloseHandle(File);
    if (OpenSide(Theirs, SamplePath))
    {
        Theirs.Tables->GetMetaDataStorage(&Root, &RootSize);
        Raw.assign((const BYTE *)Root, (const BYTE *)Root + RootSize);
        CloseSide(Theirs);
    }

    WCHAR TempDir[MAX_PATH];
    GetTempPathW(MAX_PATH, TempDir);

    struct CASE
    {
        const char *Name;
        std::vector<BYTE> Data;
    };
    std::vector<CASE> Cases;
    std::vector<BYTE> Junk(256);

    for (ULONG Index = 0; Index < Junk.size(); Index++)
        Junk[Index] = (BYTE)(Index * 7 + 3);
    Cases.push_back({ "junk", Junk });
    Cases.push_back({ "empty", std::vector<BYTE>() });
    Cases.push_back({ "one", std::vector<BYTE>(1, 1) });
    Cases.push_back({ "pe", Image });
    Cases.push_back({ "raw", Raw });
    Cases.push_back({ "rawhalf", std::vector<BYTE>(Raw.begin(), Raw.begin() + Raw.size() / 2) });
    Cases.push_back({ "rawheader", std::vector<BYTE>(Raw.begin(), Raw.begin() + 40) });
    std::vector<BYTE> OldVersion = Raw;
    OldVersion[4] = 2;
    Cases.push_back({ "rawversion", OldVersion });
    std::vector<BYTE> BadSig = Raw;
    BadSig[0] = 'X';
    Cases.push_back({ "rawsig", BadSig });
    std::vector<BYTE> Mz(256, 0);
    Mz[0] = 'M';
    Mz[1] = 'Z';
    Cases.push_back({ "mz", Mz });
    std::vector<BYTE> PeHalf(Image.begin(), Image.begin() + Image.size() / 2);
    Cases.push_back({ "pehalf", PeHalf });

    for (const CASE &Case : Cases)
    {
        std::wstring Path = std::wstring(TempDir) + L"mdcompare_case.winmd";
        HANDLE Out = CreateFileW(Path.c_str(), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        DWORD Written = 0;

        if (!Case.Data.empty())
            WriteFile(Out, Case.Data.data(), (DWORD)Case.Data.size(), &Written, NULL);
        CloseHandle(Out);

        Check(Str("Malformed %s", Case.Name), [&](Side &S, std::string &Text)
        {
            IUnknown *Unknown = NULL;
            HRESULT hr;

            hr = S.Dispenser->OpenScope(Path.c_str(), 0, IID_IMetaDataImport, &Unknown);
            Fmt(Text, "file %08lx", hr);
            if (Unknown)
                Unknown->Release();
            Unknown = NULL;
            hr = S.Dispenser->OpenScopeOnMemory(Case.Data.empty() ? (const void *)&Written : Case.Data.data(), (ULONG)Case.Data.size(), 0, IID_IMetaDataImport2, &Unknown);
            Fmt(Text, " memory %08lx", hr);
            if (Unknown)
            {
                DWORD Kind = 0xDEADBEEF;
                DWORD Machine = 0xDEADBEEF;

                hr = ((IMetaDataImport2 *)Unknown)->GetPEKind(&Kind, &Machine);
                Fmt(Text, " pekind %08lx %lx %lx", hr, Kind, Machine);
                Unknown->Release();
            }
        });
        DeleteFileW(Path.c_str());
    }

    printf("dispenser: %lu differences\n", FileDiffs);
}

/* Readers on several threads at once must agree with a single-threaded pass */
struct THREAD_WORK
{
    IMetaDataImport2 *Import;
    const std::vector<std::wstring> *Names;
    const std::vector<mdToken> *Expected;
    LONG Mismatches;
};

static
DWORD
WINAPI
ReaderThread(
    _In_ LPVOID Parameter)
{
    THREAD_WORK *Work = (THREAD_WORK *)Parameter;

    for (ULONG Round = 0; Round < 4; Round++)
    {
        for (ULONG Index = 0; Index < Work->Names->size(); Index++)
        {
            mdTypeDef Found = 0;
            HCORENUM Enum = NULL;
            mdToken Methods[16];
            ULONG Got = 0;

            Work->Import->FindTypeDefByName((*Work->Names)[Index].c_str(), 0, &Found);
            if (Found != (*Work->Expected)[Index])
                InterlockedIncrement(&Work->Mismatches);
            Work->Import->EnumMethods(&Enum, Found, Methods, 16, &Got);
            Work->Import->CloseEnum(Enum);
        }
    }
    return 0;
}

static
void
CheckThreads(
    _In_ PCWSTR Path)
{
    std::vector<std::wstring> Names;
    std::vector<mdToken> Expected;
    THREAD_WORK Work;
    HANDLE Threads[8];
    IUnknown *Unknown = NULL;
    HCORENUM Enum = NULL;
    mdToken Types[64];
    ULONG Got;

    if (FAILED(Ours.Dispenser->OpenScope(Path, ofReadOnly, IID_IMetaDataImport2, &Unknown)))
        return;
    Work.Import = (IMetaDataImport2 *)Unknown;

    while (SUCCEEDED(Work.Import->EnumTypeDefs(&Enum, Types, 64, &Got)) && Got)
    {
        for (ULONG Index = 0; Index < Got; Index++)
        {
            mdTypeDef Nested;

            if (SUCCEEDED(Work.Import->GetNestedClassProps(Types[Index], &Nested)))
                continue;
            Side Shared = Ours;

            Shared.Import = Work.Import;
            Names.push_back(NameOf(Shared, Types[Index]));
            Expected.push_back(Types[Index]);
        }
    }
    Work.Import->CloseEnum(Enum);

    Work.Names = &Names;
    Work.Expected = &Expected;
    Work.Mismatches = 0;
    for (ULONG Index = 0; Index < 8; Index++)
        Threads[Index] = CreateThread(NULL, 0, ReaderThread, &Work, 0, NULL);
    WaitForMultipleObjects(8, Threads, TRUE, INFINITE);
    for (ULONG Index = 0; Index < 8; Index++)
        CloseHandle(Threads[Index]);

    TotalChecks++;
    if (Work.Mismatches)
    {
        TotalDiffs++;
        printf("DIFF threads: %ld mismatches\n", Work.Mismatches);
    }
    printf("threads: %lu names x 8 threads, %ld mismatches\n", (ULONG)Names.size(), Work.Mismatches);
    Work.Import->Release();
}

static
BOOL
LoadSide(
    _Inout_ Side &S,
    _In_ PCWSTR Path)
{
    PFN_METADATA_GET_DISPENSER GetDispenser;
    HRESULT hr;

    S.Module = LoadLibraryW(Path);
    if (!S.Module)
    {
        printf("%s: cannot load %ls (%lu)\n", S.Label, Path, GetLastError());
        return FALSE;
    }

    GetDispenser = (PFN_METADATA_GET_DISPENSER)GetProcAddress(S.Module, "MetaDataGetDispenser");
    if (!GetDispenser)
    {
        printf("%s: no MetaDataGetDispenser\n", S.Label);
        return FALSE;
    }

    hr = GetDispenser(CLSID_CorMetaDataDispenser, IID_IMetaDataDispenserEx, (void **)&S.Dispenser);
    if (FAILED(hr))
    {
        printf("%s: MetaDataGetDispenser failed %08lx\n", S.Label, hr);
        return FALSE;
    }
    return TRUE;
}

int
wmain(
    _In_ int argc,
    _In_reads_(argc) WCHAR **argv)
{
    WCHAR OursPath[MAX_PATH];
    PCWSTR Folder = L"C:\\DevEnv\\PRs\\WinRTRef\\WinMetadata";
    PCWSTR Only = NULL;
    WIN32_FIND_DATAW Find;
    HANDLE Search;
    WCHAR Pattern[MAX_PATH];
    WCHAR *Slash;
    std::wstring Sample;
    int Arg;

    setvbuf(stdout, NULL, _IONBF, 0);

    /* By default our DLL is the one built next to this test's folder */
    GetModuleFileNameW(NULL, OursPath, MAX_PATH);
    Slash = wcsrchr(OursPath, L'\\');
    *Slash = 0;
    Slash = wcsrchr(OursPath, L'\\');
    wcscpy(Slash + 1, L"rometadata.dll");

    for (Arg = 1; Arg < argc; Arg++)
    {
        if (!wcscmp(argv[Arg], L"-dll") && Arg + 1 < argc)
            wcscpy(OursPath, argv[++Arg]);
        else if (!wcscmp(argv[Arg], L"-dir") && Arg + 1 < argc)
            Folder = argv[++Arg];
        else if (!wcscmp(argv[Arg], L"-only") && Arg + 1 < argc)
            Only = argv[++Arg];
        else if (!wcscmp(argv[Arg], L"-show") && Arg + 1 < argc)
            ShownLimit = _wtoi(argv[++Arg]);
    }

    if (!LoadSide(Ours, OursPath) || !LoadSide(Theirs, L"C:\\Windows\\System32\\rometadata.dll"))
        return 2;
    if (Ours.Module == Theirs.Module)
    {
        printf("both sides loaded the same module\n");
        return 2;
    }
    printf("ours: %ls\n", OursPath);

    _snwprintf(Pattern, MAX_PATH, L"%s\\*.winmd", Folder);
    Search = FindFirstFileW(Pattern, &Find);
    if (Search == INVALID_HANDLE_VALUE)
    {
        printf("no .winmd files in %ls\n", Folder);
        return 2;
    }

    do
    {
        std::wstring Path = std::wstring(Folder) + L"\\" + Find.cFileName;

        if (Only && !wcsstr(Find.cFileName, Only))
            continue;
        if (Sample.empty() || wcsstr(Find.cFileName, L"Foundation"))
            Sample = Path;
        CheckFile(Path.c_str());
    } while (FindNextFileW(Search, &Find));
    FindClose(Search);

    /* The same comparison on scopes opened from memory and from a private copy */
    if (!Sample.empty())
    {
        HANDLE File = CreateFileW(Sample.c_str(), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        DWORD Size = GetFileSize(File, NULL);
        std::vector<BYTE> Image(Size);
        std::vector<BYTE> Raw;
        DWORD Read = 0;

        ReadFile(File, Image.data(), Size, &Read, NULL);
        CloseHandle(File);

        OpenFlags = ofCopyMemory;
        CheckFile(Sample.c_str());
        OpenFlags = ofRead;

        OpenData = Image.data();
        OpenSize = Size;
        CheckFile(Sample.c_str());

        if (OpenSide(Theirs, Sample.c_str()))
        {
            const void *Root = NULL;
            ULONG RootSize = 0;

            Theirs.Tables->GetMetaDataStorage(&Root, &RootSize);
            Raw.assign((const BYTE *)Root, (const BYTE *)Root + RootSize);
            CloseSide(Theirs);
        }
        OpenData = Raw.data();
        OpenSize = (ULONG)Raw.size();
        CheckFile(Sample.c_str());
        OpenData = NULL;
    }

    if (!Sample.empty())
    {
        CheckDispensers(Sample.c_str());
        CheckThreads(Sample.c_str());
    }

    printf("\n%lu checks, %lu differences\n", TotalChecks, TotalDiffs);
    for (const auto &Kind : DiffsByKind)
        printf("  %-40s %lu\n", Kind.first.c_str(), Kind.second);
    return TotalDiffs ? 1 : 0;
}
