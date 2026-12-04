/*
 * PROJECT:     ReactOS host tools
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Builds the API set schema of apisetschema.dll from the apisets table
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#define SCHEMA_VERSION      6
#define SCHEMA_HASH_FACTOR  31
#define SCHEMA_ENTRY_SEALED 1

#define HEADER_SIZE 28
#define ENTRY_SIZE  24
#define VALUE_SIZE  20
#define HASH_SIZE   8

typedef struct _CONTRACT
{
    char *Name;
    char *Host;
    unsigned int Hash;
    unsigned int Index;
    unsigned int NameOffset;
    unsigned int HostOffset;
} CONTRACT;

static CONTRACT *Contracts;
static unsigned int ContractCount;
static unsigned int ContractMax;

static
char *
DupRange(
    const char *Start,
    size_t Length)
{
    char *Copy = malloc(Length + 1);
    size_t i;

    if (!Copy)
    {
        fprintf(stderr, "apisetgen: out of memory\n");
        exit(1);
    }

    for (i = 0; i < Length; i++)
        Copy[i] = (char)tolower((unsigned char)Start[i]);
    Copy[Length] = '\0';
    return Copy;
}

/* Pulls the text of the next L"..." literal after Cursor */
static
const char *
NextLiteral(
    const char *Cursor,
    char **Text)
{
    const char *Start, *End;

    Start = strstr(Cursor, "L\"");
    if (!Start)
        return NULL;
    Start += 2;

    End = strchr(Start, '"');
    if (!End)
        return NULL;

    *Text = DupRange(Start, End - Start);
    return End + 1;
}

/* Hashes the name up to its last hyphen, which drops the minor revision */
static
unsigned int
HashedLength(
    const char *Name)
{
    const char *Hyphen = strrchr(Name, '-');

    return Hyphen ? (unsigned int)(Hyphen - Name) : (unsigned int)strlen(Name);
}

/* Finds a contract that differs from Name at most in its minor revision */
static
int
FindContract(
    const char *Name)
{
    unsigned int Length = HashedLength(Name);
    unsigned int i;

    for (i = 0; i < ContractCount; i++)
    {
        if (HashedLength(Contracts[i].Name) == Length &&
            strncmp(Contracts[i].Name, Name, Length) == 0)
        {
            return (int)i;
        }
    }
    return -1;
}

/* Takes every active table line that applies to Windows 10 */
static
void
ReadTable(
    const char *Path)
{
    char Line[1024];
    FILE *File;

    File = fopen(Path, "r");
    if (!File)
    {
        fprintf(stderr, "apisetgen: cannot open %s\n", Path);
        exit(1);
    }

    while (fgets(Line, sizeof(Line), File))
    {
        const char *Cursor = Line;
        char *Name, *Host;
        int Existing;

        while (*Cursor == ' ' || *Cursor == '\t')
            Cursor++;
        if (strncmp(Cursor, "{ RTL_CONSTANT_STRING(", 22) != 0)
            continue;
        if (!strstr(Cursor, "APISET_WIN10"))
            continue;

        Cursor = NextLiteral(Cursor, &Name);
        if (!Cursor)
            continue;
        Cursor = NextLiteral(Cursor, &Host);
        if (!Cursor)
        {
            free(Name);
            continue;
        }

        /* Only the highest minor revision of a contract is kept */
        Existing = FindContract(Name);
        if (Existing >= 0)
        {
            CONTRACT *Old = &Contracts[Existing];

            if (atoi(Name + HashedLength(Name) + 1) > atoi(Old->Name + HashedLength(Old->Name) + 1))
            {
                free(Old->Name);
                free(Old->Host);
                Old->Name = Name;
                Old->Host = Host;
            }
            else
            {
                free(Name);
                free(Host);
            }
            continue;
        }

        if (ContractCount == ContractMax)
        {
            ContractMax = ContractMax ? ContractMax * 2 : 1024;
            Contracts = realloc(Contracts, ContractMax * sizeof(*Contracts));
            if (!Contracts)
            {
                fprintf(stderr, "apisetgen: out of memory\n");
                exit(1);
            }
        }

        memset(&Contracts[ContractCount], 0, sizeof(*Contracts));
        Contracts[ContractCount].Name = Name;
        Contracts[ContractCount].Host = Host;
        ContractCount++;
    }

    fclose(File);
}

static
int
CompareName(
    const void *Left,
    const void *Right)
{
    return strcmp(((const CONTRACT *)Left)->Name, ((const CONTRACT *)Right)->Name);
}

static
unsigned int
HashName(
    const char *Name)
{
    unsigned int Length = HashedLength(Name);
    unsigned int Hash = 0;
    unsigned int i;

    for (i = 0; i < Length; i++)
        Hash = Hash * SCHEMA_HASH_FACTOR + (unsigned char)Name[i];
    return Hash;
}

static
int
CompareHash(
    const void *Left,
    const void *Right)
{
    const CONTRACT *A = *(const CONTRACT * const *)Left;
    const CONTRACT *B = *(const CONTRACT * const *)Right;

    if (A->Hash != B->Hash)
        return (A->Hash < B->Hash) ? -1 : 1;
    return (A->Index < B->Index) ? -1 : 1;
}

static
void
Put32(
    unsigned char *Buffer,
    unsigned int Offset,
    unsigned int Value)
{
    Buffer[Offset] = (unsigned char)Value;
    Buffer[Offset + 1] = (unsigned char)(Value >> 8);
    Buffer[Offset + 2] = (unsigned char)(Value >> 16);
    Buffer[Offset + 3] = (unsigned char)(Value >> 24);
}

/* Writes an ASCII string as UTF-16LE and returns its byte length */
static
unsigned int
PutString(
    unsigned char *Buffer,
    unsigned int Offset,
    const char *Text)
{
    unsigned int i;

    for (i = 0; Text[i]; i++)
    {
        Buffer[Offset + i * 2] = (unsigned char)Text[i];
        Buffer[Offset + i * 2 + 1] = 0;
    }
    return i * 2;
}

static
unsigned char *
BuildSchema(
    unsigned int *Size)
{
    unsigned int EntryOffset, ValueOffset, HashOffset, StringOffset, Total;
    CONTRACT **ByHash;
    unsigned char *Schema;
    unsigned int i, j;

    EntryOffset = HEADER_SIZE;
    ValueOffset = EntryOffset + ContractCount * ENTRY_SIZE;
    HashOffset = ValueOffset + ContractCount * VALUE_SIZE;
    StringOffset = HashOffset + ContractCount * HASH_SIZE;

    /* Each name is followed by its host unless an earlier entry already stored it */
    Total = StringOffset;
    for (i = 0; i < ContractCount; i++)
    {
        Contracts[i].Index = i;
        Contracts[i].Hash = HashName(Contracts[i].Name);

        Contracts[i].NameOffset = Total;
        Total += (unsigned int)strlen(Contracts[i].Name) * 2;

        Contracts[i].HostOffset = 0;
        if (!Contracts[i].Host[0])
            continue;

        for (j = 0; j < i; j++)
        {
            if (strcmp(Contracts[j].Host, Contracts[i].Host) == 0)
            {
                Contracts[i].HostOffset = Contracts[j].HostOffset;
                break;
            }
        }
        if (j == i)
        {
            Contracts[i].HostOffset = Total;
            Total += (unsigned int)strlen(Contracts[i].Host) * 2;
        }
    }

    Total = (Total + 3) & ~3u;
    Schema = calloc(1, Total);
    ByHash = malloc(ContractCount * sizeof(*ByHash));
    if (!Schema || !ByHash)
    {
        fprintf(stderr, "apisetgen: out of memory\n");
        exit(1);
    }

    Put32(Schema, 0, SCHEMA_VERSION);
    Put32(Schema, 4, Total);
    Put32(Schema, 8, 0);
    Put32(Schema, 12, ContractCount);
    Put32(Schema, 16, EntryOffset);
    Put32(Schema, 20, HashOffset);
    Put32(Schema, 24, SCHEMA_HASH_FACTOR);

    for (i = 0; i < ContractCount; i++)
    {
        unsigned int Entry = EntryOffset + i * ENTRY_SIZE;
        unsigned int Value = ValueOffset + i * VALUE_SIZE;
        unsigned int HostLength;

        Put32(Schema, Entry, SCHEMA_ENTRY_SEALED);
        Put32(Schema, Entry + 4, Contracts[i].NameOffset);
        Put32(Schema, Entry + 8, PutString(Schema, Contracts[i].NameOffset, Contracts[i].Name));
        Put32(Schema, Entry + 12, HashedLength(Contracts[i].Name) * 2);
        Put32(Schema, Entry + 16, Value);
        Put32(Schema, Entry + 20, 1);

        /* A single default value: no importing module, just the host */
        HostLength = Contracts[i].Host[0] ? PutString(Schema, Contracts[i].HostOffset, Contracts[i].Host) : 0;
        Put32(Schema, Value + 12, HostLength ? Contracts[i].HostOffset : 0);
        Put32(Schema, Value + 16, HostLength);

        ByHash[i] = &Contracts[i];
    }

    qsort(ByHash, ContractCount, sizeof(*ByHash), CompareHash);
    for (i = 0; i < ContractCount; i++)
    {
        Put32(Schema, HashOffset + i * HASH_SIZE, ByHash[i]->Hash);
        Put32(Schema, HashOffset + i * HASH_SIZE + 4, ByHash[i]->Index);
    }

    free(ByHash);
    *Size = Total;
    return Schema;
}

static
void
WriteSource(
    const char *Path,
    const unsigned char *Schema,
    unsigned int Size)
{
    FILE *File;
    unsigned int i;

    File = fopen(Path, "w");
    if (!File)
    {
        fprintf(stderr, "apisetgen: cannot create %s\n", Path);
        exit(1);
    }

    fprintf(File, "/* Generated by apisetgen, do not edit */\n\n");
    fprintf(File, "#ifdef _MSC_VER\n");
    fprintf(File, "#pragma section(\".apiset\", read)\n");
    fprintf(File, "__declspec(allocate(\".apiset\"))\n");
    fprintf(File, "#else\n");
    fprintf(File, "__attribute__((section(\".apiset\"), used))\n");
    fprintf(File, "#endif\n");
    fprintf(File, "const unsigned char ApiSetSchemaData[%u] =\n{", Size);

    for (i = 0; i < Size; i++)
    {
        if (i % 16 == 0)
            fprintf(File, "\n   ");
        fprintf(File, " 0x%02x,", Schema[i]);
    }

    fprintf(File, "\n};\n\n");
    fprintf(File, "#ifdef _MSC_VER\n");
    fprintf(File, "#ifdef _M_IX86\n");
    fprintf(File, "#pragma comment(linker, \"/include:_ApiSetSchemaData\")\n");
    fprintf(File, "#else\n");
    fprintf(File, "#pragma comment(linker, \"/include:ApiSetSchemaData\")\n");
    fprintf(File, "#endif\n");
    fprintf(File, "#endif\n");
    fclose(File);
}

int
main(
    int argc,
    char **argv)
{
    unsigned char *Schema;
    unsigned int Size;

    if (argc != 3)
    {
        fprintf(stderr, "usage: apisetgen <apisets.table.c> <output.c>\n");
        return 1;
    }

    ReadTable(argv[1]);
    if (!ContractCount)
    {
        fprintf(stderr, "apisetgen: no contracts found in %s\n", argv[1]);
        return 1;
    }

    qsort(Contracts, ContractCount, sizeof(*Contracts), CompareName);
    Schema = BuildSchema(&Size);
    WriteSource(argv[2], Schema, Size);
    free(Schema);
    return 0;
}
