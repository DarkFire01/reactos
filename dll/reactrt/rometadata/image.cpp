/*
 * PROJECT:     ReactOS Runtime Metadata
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Loads an ECMA-335 image: PE and CLI headers, metadata root, heaps and tables
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"

#define MD_ROOT_SIGNATURE       0x424A5342
#define MD_OLD_ROOT_SIGNATURE   0x2B4D4F43
#define MD_HEAP_EXTRA_DATA      0x40

#define COL(Type, Name) { (UCHAR)(Type), Name }
#define RID(Table) (Table)
#define CODED(Kind) (MD_TYPE_CODED + (Kind))

static const MD_COLUMN_DEF ColModule[] = { COL(MD_TYPE_USHORT, "Generation"), COL(MD_TYPE_STRING, "Name"), COL(MD_TYPE_GUID, "Mvid"), COL(MD_TYPE_GUID, "EncId"), COL(MD_TYPE_GUID, "EncBaseId") };
static const MD_COLUMN_DEF ColTypeRef[] = { COL(CODED(MdcResolutionScope), "ResolutionScope"), COL(MD_TYPE_STRING, "Name"), COL(MD_TYPE_STRING, "Namespace") };
static const MD_COLUMN_DEF ColTypeDef[] = { COL(MD_TYPE_ULONG, "Flags"), COL(MD_TYPE_STRING, "Name"), COL(MD_TYPE_STRING, "Namespace"), COL(CODED(MdcTypeDefOrRef), "Extends"), COL(RID(MdField), "FieldList"), COL(RID(MdMethod), "MethodList") };
static const MD_COLUMN_DEF ColFieldPtr[] = { COL(RID(MdField), "Field") };
static const MD_COLUMN_DEF ColField[] = { COL(MD_TYPE_USHORT, "Flags"), COL(MD_TYPE_STRING, "Name"), COL(MD_TYPE_BLOB, "Signature") };
static const MD_COLUMN_DEF ColMethodPtr[] = { COL(RID(MdMethod), "Method") };
static const MD_COLUMN_DEF ColMethod[] = { COL(MD_TYPE_ULONG, "RVA"), COL(MD_TYPE_USHORT, "ImplFlags"), COL(MD_TYPE_USHORT, "Flags"), COL(MD_TYPE_STRING, "Name"), COL(MD_TYPE_BLOB, "Signature"), COL(RID(MdParam), "ParamList") };
static const MD_COLUMN_DEF ColParamPtr[] = { COL(RID(MdParam), "Param") };
static const MD_COLUMN_DEF ColParam[] = { COL(MD_TYPE_USHORT, "Flags"), COL(MD_TYPE_USHORT, "Sequence"), COL(MD_TYPE_STRING, "Name") };
static const MD_COLUMN_DEF ColInterfaceImpl[] = { COL(RID(MdTypeDef), "Class"), COL(CODED(MdcTypeDefOrRef), "Interface") };
static const MD_COLUMN_DEF ColMemberRef[] = { COL(CODED(MdcMemberRefParent), "Class"), COL(MD_TYPE_STRING, "Name"), COL(MD_TYPE_BLOB, "Signature") };
static const MD_COLUMN_DEF ColConstant[] = { COL(MD_TYPE_BYTE, "Type"), COL(CODED(MdcHasConstant), "Parent"), COL(MD_TYPE_BLOB, "Value") };
static const MD_COLUMN_DEF ColCustomAttribute[] = { COL(CODED(MdcHasCustomAttribute), "Parent"), COL(CODED(MdcCustomAttributeType), "Type"), COL(MD_TYPE_BLOB, "Value") };
static const MD_COLUMN_DEF ColFieldMarshal[] = { COL(CODED(MdcHasFieldMarshal), "Parent"), COL(MD_TYPE_BLOB, "NativeType") };
static const MD_COLUMN_DEF ColDeclSecurity[] = { COL(MD_TYPE_SHORT, "Action"), COL(CODED(MdcHasDeclSecurity), "Parent"), COL(MD_TYPE_BLOB, "PermissionSet") };
static const MD_COLUMN_DEF ColClassLayout[] = { COL(MD_TYPE_USHORT, "PackingSize"), COL(MD_TYPE_ULONG, "ClassSize"), COL(RID(MdTypeDef), "Parent") };
static const MD_COLUMN_DEF ColFieldLayout[] = { COL(MD_TYPE_ULONG, "OffSet"), COL(RID(MdField), "Field") };
static const MD_COLUMN_DEF ColStandAloneSig[] = { COL(MD_TYPE_BLOB, "Signature") };
static const MD_COLUMN_DEF ColEventMap[] = { COL(RID(MdTypeDef), "Parent"), COL(RID(MdEvent), "EventList") };
static const MD_COLUMN_DEF ColEventPtr[] = { COL(RID(MdEvent), "Event") };
static const MD_COLUMN_DEF ColEvent[] = { COL(MD_TYPE_USHORT, "EventFlags"), COL(MD_TYPE_STRING, "Name"), COL(CODED(MdcTypeDefOrRef), "EventType") };
static const MD_COLUMN_DEF ColPropertyMap[] = { COL(RID(MdTypeDef), "Parent"), COL(RID(MdProperty), "PropertyList") };
static const MD_COLUMN_DEF ColPropertyPtr[] = { COL(RID(MdProperty), "Property") };
static const MD_COLUMN_DEF ColProperty[] = { COL(MD_TYPE_USHORT, "PropFlags"), COL(MD_TYPE_STRING, "Name"), COL(MD_TYPE_BLOB, "Type") };
static const MD_COLUMN_DEF ColMethodSemantics[] = { COL(MD_TYPE_USHORT, "Semantic"), COL(RID(MdMethod), "Method"), COL(CODED(MdcHasSemantic), "Association") };
static const MD_COLUMN_DEF ColMethodImpl[] = { COL(RID(MdTypeDef), "Class"), COL(CODED(MdcMethodDefOrRef), "MethodBody"), COL(CODED(MdcMethodDefOrRef), "MethodDeclaration") };
static const MD_COLUMN_DEF ColModuleRef[] = { COL(MD_TYPE_STRING, "Name") };
static const MD_COLUMN_DEF ColTypeSpec[] = { COL(MD_TYPE_BLOB, "Signature") };
static const MD_COLUMN_DEF ColImplMap[] = { COL(MD_TYPE_USHORT, "MappingFlags"), COL(CODED(MdcMemberForwarded), "MemberForwarded"), COL(MD_TYPE_STRING, "ImportName"), COL(RID(MdModuleRef), "ImportScope") };
static const MD_COLUMN_DEF ColFieldRva[] = { COL(MD_TYPE_ULONG, "RVA"), COL(RID(MdField), "Field") };
static const MD_COLUMN_DEF ColEncLog[] = { COL(MD_TYPE_ULONG, "Token"), COL(MD_TYPE_ULONG, "FuncCode") };
static const MD_COLUMN_DEF ColEncMap[] = { COL(MD_TYPE_ULONG, "Token") };
static const MD_COLUMN_DEF ColAssembly[] = { COL(MD_TYPE_ULONG, "HashAlgId"), COL(MD_TYPE_USHORT, "MajorVersion"), COL(MD_TYPE_USHORT, "MinorVersion"), COL(MD_TYPE_USHORT, "BuildNumber"), COL(MD_TYPE_USHORT, "RevisionNumber"), COL(MD_TYPE_ULONG, "Flags"), COL(MD_TYPE_BLOB, "PublicKey"), COL(MD_TYPE_STRING, "Name"), COL(MD_TYPE_STRING, "Locale") };
static const MD_COLUMN_DEF ColAssemblyProcessor[] = { COL(MD_TYPE_ULONG, "Processor") };
static const MD_COLUMN_DEF ColAssemblyOs[] = { COL(MD_TYPE_ULONG, "OSPlatformId"), COL(MD_TYPE_ULONG, "OSMajorVersion"), COL(MD_TYPE_ULONG, "OSMinorVersion") };
static const MD_COLUMN_DEF ColAssemblyRef[] = { COL(MD_TYPE_USHORT, "MajorVersion"), COL(MD_TYPE_USHORT, "MinorVersion"), COL(MD_TYPE_USHORT, "BuildNumber"), COL(MD_TYPE_USHORT, "RevisionNumber"), COL(MD_TYPE_ULONG, "Flags"), COL(MD_TYPE_BLOB, "PublicKeyOrToken"), COL(MD_TYPE_STRING, "Name"), COL(MD_TYPE_STRING, "Locale"), COL(MD_TYPE_BLOB, "HashValue") };
static const MD_COLUMN_DEF ColAssemblyRefProcessor[] = { COL(MD_TYPE_ULONG, "Processor"), COL(RID(MdAssemblyRef), "AssemblyRef") };
static const MD_COLUMN_DEF ColAssemblyRefOs[] = { COL(MD_TYPE_ULONG, "OSPlatformId"), COL(MD_TYPE_ULONG, "OSMajorVersion"), COL(MD_TYPE_ULONG, "OSMinorVersion"), COL(RID(MdAssemblyRef), "AssemblyRef") };
static const MD_COLUMN_DEF ColFile[] = { COL(MD_TYPE_ULONG, "Flags"), COL(MD_TYPE_STRING, "Name"), COL(MD_TYPE_BLOB, "HashValue") };
static const MD_COLUMN_DEF ColExportedType[] = { COL(MD_TYPE_ULONG, "Flags"), COL(MD_TYPE_ULONG, "TypeDefId"), COL(MD_TYPE_STRING, "TypeName"), COL(MD_TYPE_STRING, "TypeNamespace"), COL(CODED(MdcImplementation), "Implementation") };
static const MD_COLUMN_DEF ColManifestResource[] = { COL(MD_TYPE_ULONG, "Offset"), COL(MD_TYPE_ULONG, "Flags"), COL(MD_TYPE_STRING, "Name"), COL(CODED(MdcImplementation), "Implementation") };
static const MD_COLUMN_DEF ColNestedClass[] = { COL(RID(MdTypeDef), "NestedClass"), COL(RID(MdTypeDef), "EnclosingClass") };
static const MD_COLUMN_DEF ColGenericParam[] = { COL(MD_TYPE_USHORT, "Number"), COL(MD_TYPE_USHORT, "Flags"), COL(CODED(MdcTypeOrMethodDef), "Owner"), COL(MD_TYPE_STRING, "Name") };
static const MD_COLUMN_DEF ColMethodSpec[] = { COL(CODED(MdcMethodDefOrRef), "Method"), COL(MD_TYPE_BLOB, "Instantiation") };
static const MD_COLUMN_DEF ColGenericParamConstraint[] = { COL(RID(MdGenericParam), "Owner"), COL(CODED(MdcTypeDefOrRef), "Constraint") };

#define TABLE(Name, Columns, Key) { Name, (UCHAR)(sizeof(Columns) / sizeof(Columns[0])), Key, Columns }

const MD_TABLE_DEF MdTableDefs[MdTableCount] =
{
    TABLE("Module", ColModule, MD_NO_KEY),
    TABLE("TypeRef", ColTypeRef, MD_NO_KEY),
    TABLE("TypeDef", ColTypeDef, MD_NO_KEY),
    TABLE("FieldPtr", ColFieldPtr, MD_NO_KEY),
    TABLE("Field", ColField, MD_NO_KEY),
    TABLE("MethodPtr", ColMethodPtr, MD_NO_KEY),
    TABLE("Method", ColMethod, MD_NO_KEY),
    TABLE("ParamPtr", ColParamPtr, MD_NO_KEY),
    TABLE("Param", ColParam, MD_NO_KEY),
    TABLE("InterfaceImpl", ColInterfaceImpl, 0),
    TABLE("MemberRef", ColMemberRef, MD_NO_KEY),
    TABLE("Constant", ColConstant, 1),
    TABLE("CustomAttribute", ColCustomAttribute, 0),
    TABLE("FieldMarshal", ColFieldMarshal, 0),
    TABLE("DeclSecurity", ColDeclSecurity, 1),
    TABLE("ClassLayout", ColClassLayout, 2),
    TABLE("FieldLayout", ColFieldLayout, 1),
    TABLE("StandAloneSig", ColStandAloneSig, MD_NO_KEY),
    TABLE("EventMap", ColEventMap, MD_NO_KEY),
    TABLE("EventPtr", ColEventPtr, MD_NO_KEY),
    TABLE("Event", ColEvent, MD_NO_KEY),
    TABLE("PropertyMap", ColPropertyMap, MD_NO_KEY),
    TABLE("PropertyPtr", ColPropertyPtr, MD_NO_KEY),
    TABLE("Property", ColProperty, MD_NO_KEY),
    TABLE("MethodSemantics", ColMethodSemantics, 2),
    TABLE("MethodImpl", ColMethodImpl, 0),
    TABLE("ModuleRef", ColModuleRef, MD_NO_KEY),
    TABLE("TypeSpec", ColTypeSpec, MD_NO_KEY),
    TABLE("ImplMap", ColImplMap, 1),
    TABLE("FieldRVA", ColFieldRva, 1),
    TABLE("ENCLog", ColEncLog, MD_NO_KEY),
    TABLE("ENCMap", ColEncMap, MD_NO_KEY),
    TABLE("Assembly", ColAssembly, MD_NO_KEY),
    TABLE("AssemblyProcessor", ColAssemblyProcessor, MD_NO_KEY),
    TABLE("AssemblyOS", ColAssemblyOs, MD_NO_KEY),
    TABLE("AssemblyRef", ColAssemblyRef, MD_NO_KEY),
    TABLE("AssemblyRefProcessor", ColAssemblyRefProcessor, MD_NO_KEY),
    TABLE("AssemblyRefOS", ColAssemblyRefOs, MD_NO_KEY),
    TABLE("File", ColFile, MD_NO_KEY),
    TABLE("ExportedType", ColExportedType, MD_NO_KEY),
    TABLE("ManifestResource", ColManifestResource, MD_NO_KEY),
    TABLE("NestedClass", ColNestedClass, 0),
    TABLE("GenericParam", ColGenericParam, 2),
    TABLE("MethodSpec", ColMethodSpec, MD_NO_KEY),
    TABLE("GenericParamConstraint", ColGenericParamConstraint, 0),
};

#define TK(Table) ((ULONG)(Table) << 24)

static const ULONG CodedTypeDefOrRef[] = { TK(MdTypeDef), TK(MdTypeRef), TK(MdTypeSpec) };
static const ULONG CodedHasConstant[] = { TK(MdField), TK(MdParam), TK(MdProperty) };
static const ULONG CodedHasCustomAttribute[] =
{
    TK(MdMethod), TK(MdField), TK(MdTypeRef), TK(MdTypeDef), TK(MdParam), TK(MdInterfaceImpl), TK(MdMemberRef),
    TK(MdModule), TK(MdDeclSecurity), TK(MdProperty), TK(MdEvent), TK(MdStandAloneSig), TK(MdModuleRef),
    TK(MdTypeSpec), TK(MdAssembly), TK(MdAssemblyRef), TK(MdFile), TK(MdExportedType), TK(MdManifestResource),
    TK(MdGenericParam), TK(MdGenericParamConstraint), TK(MdMethodSpec), 0, 0
};
static const ULONG CodedHasFieldMarshal[] = { TK(MdField), TK(MdParam) };
static const ULONG CodedHasDeclSecurity[] = { TK(MdTypeDef), TK(MdMethod), TK(MdAssembly) };
static const ULONG CodedMemberRefParent[] = { TK(MdTypeDef), TK(MdTypeRef), TK(MdModuleRef), TK(MdMethod), TK(MdTypeSpec) };
static const ULONG CodedHasSemantic[] = { TK(MdEvent), TK(MdProperty) };
static const ULONG CodedMethodDefOrRef[] = { TK(MdMethod), TK(MdMemberRef) };
static const ULONG CodedMemberForwarded[] = { TK(MdField), TK(MdMethod) };
static const ULONG CodedImplementation[] = { TK(MdFile), TK(MdAssemblyRef), TK(MdExportedType) };
static const ULONG CodedCustomAttributeType[] = { 0, 0, TK(MdMethod), TK(MdMemberRef), 0 };
static const ULONG CodedResolutionScope[] = { TK(MdModule), TK(MdModuleRef), TK(MdAssemblyRef), TK(MdTypeRef) };
static const ULONG CodedTypeOrMethodDef[] = { TK(MdTypeDef), TK(MdMethod) };

#define CODEDDEF(Name, Tokens, Bits) { Name, sizeof(Tokens) / sizeof(Tokens[0]), Bits, Tokens }

const MD_CODED_DEF MdCodedDefs[MdcCount] =
{
    CODEDDEF("TypeDefOrRef", CodedTypeDefOrRef, 2),
    CODEDDEF("HasConstant", CodedHasConstant, 2),
    CODEDDEF("HasCustomAttribute", CodedHasCustomAttribute, 5),
    CODEDDEF("HasFieldMarshal", CodedHasFieldMarshal, 1),
    CODEDDEF("HasDeclSecurity", CodedHasDeclSecurity, 2),
    CODEDDEF("MemberRefParent", CodedMemberRefParent, 3),
    CODEDDEF("HasSemantic", CodedHasSemantic, 1),
    CODEDDEF("MethodDefOrRef", CodedMethodDefOrRef, 1),
    CODEDDEF("MemberForwarded", CodedMemberForwarded, 1),
    CODEDDEF("Implementation", CodedImplementation, 2),
    CODEDDEF("CustomAttributeType", CodedCustomAttributeType, 3),
    CODEDDEF("ResolutionScope", CodedResolutionScope, 2),
    CODEDDEF("TypeOrMethodDef", CodedTypeOrMethodDef, 1),
};

static const GUID MdZeroGuid = { 0 };
static const BYTE MdEmptyBlob[4] = { 0 };

static
ULONG
MdReadValue(
    _In_ const BYTE *Data,
    _In_ ULONG Size)
{
    if (Size == 1)
        return Data[0];
    if (Size == 2)
        return *(const USHORT *)Data;
    return *(const ULONG UNALIGNED *)Data;
}

/* Parses an ECMA-335 compressed unsigned integer; returns bytes used or 0 when malformed */
ULONG
MdSigUncompress(
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size,
    _Out_ ULONG *Value)
{
    *Value = 0;
    if (Size == 0)
        return 0;

    if ((Data[0] & 0x80) == 0)
    {
        *Value = Data[0];
        return 1;
    }

    if ((Data[0] & 0xC0) == 0x80)
    {
        if (Size < 2)
            return 0;
        *Value = ((Data[0] & 0x3F) << 8) | Data[1];
        return 2;
    }

    if ((Data[0] & 0xE0) == 0xC0)
    {
        if (Size < 4)
            return 0;
        *Value = ((Data[0] & 0x1F) << 24) | (Data[1] << 16) | (Data[2] << 8) | Data[3];
        return 4;
    }

    return 0;
}

MdImage::MdImage()
    : m_File(INVALID_HANDLE_VALUE),
      m_Mapping(NULL),
      m_View(NULL),
      m_Copy(NULL),
      m_IsPe(FALSE),
      m_PeKind(0),
      m_Machine(0),
      m_Root(NULL),
      m_RootSize(0),
      m_Version(NULL),
      m_StreamCount(0),
      m_StringHeap(NULL),
      m_StringSize(0),
      m_BlobHeap(NULL),
      m_BlobSize(0),
      m_GuidHeap(NULL),
      m_GuidSize(0),
      m_UserStringHeap(NULL),
      m_UserStringSize(0),
      m_SchemaMajor(0),
      m_SchemaMinor(0),
      m_HeapFlags(0),
      m_Sorted(0),
      m_TypeBuckets(NULL),
      m_TypeNext(NULL),
      m_TypeBucketCount(0)
{
    ZeroMemory(m_Streams, sizeof(m_Streams));
    ZeroMemory(m_Tables, sizeof(m_Tables));
}

MdImage::~MdImage()
{
    MdFree(m_TypeBuckets);
    MdFree(m_TypeNext);
    if (m_View)
        UnmapViewOfFile(m_View);
    if (m_Mapping)
        CloseHandle(m_Mapping);
    if (m_File != INVALID_HANDLE_VALUE)
        CloseHandle(m_File);
    MdFree(m_Copy);
}

const BYTE *
MdImage::RvaToPointer(
    _In_ const BYTE *Base,
    _In_ SIZE_T Size,
    _In_ ULONG Rva,
    _In_ ULONG Length) const
{
    const IMAGE_DOS_HEADER *Dos = (const IMAGE_DOS_HEADER *)Base;
    const IMAGE_NT_HEADERS32 *Nt = (const IMAGE_NT_HEADERS32 *)(Base + Dos->e_lfanew);
    const IMAGE_SECTION_HEADER *Section;
    ULONG Index;

    Section = (const IMAGE_SECTION_HEADER *)((const BYTE *)&Nt->OptionalHeader + Nt->FileHeader.SizeOfOptionalHeader);
    for (Index = 0; Index < Nt->FileHeader.NumberOfSections; Index++, Section++)
    {
        ULONG Extent = Section->Misc.VirtualSize ? Section->Misc.VirtualSize : Section->SizeOfRawData;
        ULONG Offset;

        if (Rva < Section->VirtualAddress || Rva - Section->VirtualAddress >= Extent)
            continue;

        Offset = Rva - Section->VirtualAddress;
        if (Offset > Section->SizeOfRawData || Length > Section->SizeOfRawData - Offset)
            return NULL;
        if ((SIZE_T)Section->PointerToRawData + Offset + Length > Size)
            return NULL;
        return Base + Section->PointerToRawData + Offset;
    }

    return NULL;
}

/* Finds the CLI header and metadata root in a PE laid out as on disk */
HRESULT
MdImage::ParseImage(
    _In_ const BYTE *Base,
    _In_ SIZE_T Size)
{
    const IMAGE_DOS_HEADER *Dos = (const IMAGE_DOS_HEADER *)Base;
    const IMAGE_NT_HEADERS32 *Nt;
    const IMAGE_DATA_DIRECTORY *Directory;
    const IMAGE_COR20_HEADER *Cor;
    const BYTE *Root;
    ULONG DirectoryCount;
    USHORT Magic;

    Nt = (const IMAGE_NT_HEADERS32 *)(Base + Dos->e_lfanew);
    Magic = Nt->OptionalHeader.Magic;
    if (Magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC)
    {
        DirectoryCount = Nt->OptionalHeader.NumberOfRvaAndSizes;
        Directory = Nt->OptionalHeader.DataDirectory;
    }
    else
    {
        const IMAGE_NT_HEADERS64 *Nt64 = (const IMAGE_NT_HEADERS64 *)Nt;
        DirectoryCount = Nt64->OptionalHeader.NumberOfRvaAndSizes;
        Directory = Nt64->OptionalHeader.DataDirectory;
    }

    m_IsPe = TRUE;
    m_Machine = Nt->FileHeader.Machine;
    m_PeKind = (Magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC) ? 0 : 4;

    if (DirectoryCount <= IMAGE_DIRECTORY_ENTRY_COM_DESCRIPTOR ||
        Directory[IMAGE_DIRECTORY_ENTRY_COM_DESCRIPTOR].VirtualAddress == 0)
    {
        return MD_E_BAD_IMAGE;
    }

    Cor = (const IMAGE_COR20_HEADER *)RvaToPointer(Base,
                                                   Size,
                                                   Directory[IMAGE_DIRECTORY_ENTRY_COM_DESCRIPTOR].VirtualAddress,
                                                   sizeof(*Cor));
    if (!Cor || Cor->cb < sizeof(*Cor))
        return MD_E_BAD_IMAGE;

    if (Cor->Flags & COMIMAGE_FLAGS_ILONLY)
    {
        m_PeKind |= 1;
        if (Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC && m_Machine == IMAGE_FILE_MACHINE_I386)
            m_PeKind &= ~4;
    }
    if ((Cor->Flags & (COMIMAGE_FLAGS_32BITREQUIRED | 0x20000)) == COMIMAGE_FLAGS_32BITREQUIRED)
        m_PeKind |= 2;
    else if ((Cor->Flags & (COMIMAGE_FLAGS_32BITREQUIRED | 0x20000)) == (COMIMAGE_FLAGS_32BITREQUIRED | 0x20000))
        m_PeKind |= 0x10;
    if (m_PeKind == 0)
        m_PeKind = 2;

    Root = RvaToPointer(Base, Size, Cor->MetaData.VirtualAddress, Cor->MetaData.Size);
    if (!Root)
        return MD_E_NO_DATA;

    return ParseRoot(Root, Cor->MetaData.Size);
}

/* How far a buffer looks like a PE image: not at all, headers present but broken, or usable */
enum
{
    MdNotPe,
    MdBrokenPe,
    MdValidPe
};

static
ULONG
MdCheckPe(
    _In_ const BYTE *Base,
    _In_ SIZE_T Size)
{
    const IMAGE_DOS_HEADER *Dos = (const IMAGE_DOS_HEADER *)Base;
    const IMAGE_NT_HEADERS32 *Nt;
    const IMAGE_SECTION_HEADER *Section;
    SIZE_T Offset;
    SIZE_T Sections;
    USHORT OptionalSize;
    ULONG Index;

    if (Size < sizeof(IMAGE_DOS_HEADER) || Dos->e_magic != IMAGE_DOS_SIGNATURE || Dos->e_lfanew <= 0)
        return MdNotPe;

    Offset = (SIZE_T)Dos->e_lfanew;
    if (Offset + sizeof(IMAGE_NT_HEADERS32) > Size)
        return MdNotPe;

    Nt = (const IMAGE_NT_HEADERS32 *)(Base + Offset);
    if (Nt->Signature != IMAGE_NT_SIGNATURE)
        return MdNotPe;

    OptionalSize = Nt->FileHeader.SizeOfOptionalHeader;
    if (Nt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC)
    {
        if (OptionalSize != sizeof(IMAGE_OPTIONAL_HEADER32))
            return MdBrokenPe;
    }
    else if (Nt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC)
    {
        if (OptionalSize != sizeof(IMAGE_OPTIONAL_HEADER64) || Offset + sizeof(IMAGE_NT_HEADERS64) > Size)
            return MdBrokenPe;
    }
    else
    {
        return MdBrokenPe;
    }

    Sections = Offset + FIELD_OFFSET(IMAGE_NT_HEADERS32, OptionalHeader) + OptionalSize;
    if (Sections + (SIZE_T)Nt->FileHeader.NumberOfSections * sizeof(IMAGE_SECTION_HEADER) > Size)
        return MdBrokenPe;

    /* Every section's file data has to be there */
    Section = (const IMAGE_SECTION_HEADER *)(Base + Sections);
    for (Index = 0; Index < Nt->FileHeader.NumberOfSections; Index++, Section++)
    {
        if ((SIZE_T)Section->PointerToRawData + Section->SizeOfRawData > Size)
            return MdBrokenPe;
    }

    return MdValidPe;
}

HRESULT
MdImage::LoadFile(
    _In_ PCWSTR Path,
    _In_ DWORD Flags)
{
    LARGE_INTEGER FileSize;
    const BYTE *Base;
    SIZE_T Size;
    HRESULT hr;

    m_File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (m_File == INVALID_HANDLE_VALUE)
        return HRESULT_FROM_WIN32(GetLastError());

    if (!GetFileSizeEx(m_File, &FileSize))
        return HRESULT_FROM_WIN32(GetLastError());
    if (FileSize.QuadPart == 0)
        return MD_E_NO_DATA;
    if (FileSize.HighPart != 0)
        return MD_E_BAD_EXE_FORMAT;

    Size = FileSize.LowPart;
    if (Flags & ofCopyMemory)
    {
        DWORD Read;

        m_Copy = (BYTE *)HeapAlloc(GetProcessHeap(), 0, Size);
        if (!m_Copy)
            return E_OUTOFMEMORY;
        if (!ReadFile(m_File, m_Copy, (DWORD)Size, &Read, NULL) || Read != Size)
            return HRESULT_FROM_WIN32(GetLastError());
        Base = m_Copy;
        CloseHandle(m_File);
        m_File = INVALID_HANDLE_VALUE;
    }
    else
    {
        m_Mapping = CreateFileMappingW(m_File, NULL, PAGE_READONLY, 0, 0, NULL);
        if (!m_Mapping)
            return HRESULT_FROM_WIN32(GetLastError());
        m_View = (const BYTE *)MapViewOfFile(m_Mapping, FILE_MAP_READ, 0, 0, 0);
        if (!m_View)
            return HRESULT_FROM_WIN32(GetLastError());
        Base = m_View;
    }

    /* Files are opened as executable images only, so anything else fails the way an image mapping would */
    if (MdCheckPe(Base, Size) != MdValidPe)
        return MD_E_BAD_EXE_FORMAT;

    hr = ParseImage(Base, Size);
    if (FAILED(hr))
        return hr;

    return BuildTypeIndex();
}

HRESULT
MdImage::LoadMemory(
    _In_ const void *Data,
    _In_ ULONG Size,
    _In_ DWORD Flags)
{
    const BYTE *Base = (const BYTE *)Data;
    HRESULT hr;

    if (Size == 0)
        return MD_E_NO_DATA;

    if (Flags & ofCopyMemory)
    {
        m_Copy = (BYTE *)HeapAlloc(GetProcessHeap(), 0, Size);
        if (!m_Copy)
            return E_OUTOFMEMORY;
        CopyMemory(m_Copy, Data, Size);
        Base = m_Copy;
    }

    if (Size >= sizeof(ULONG) && *(const ULONG UNALIGNED *)Base == MD_ROOT_SIGNATURE)
    {
        hr = ParseRoot(Base, Size);
    }
    else
    {
        switch (MdCheckPe(Base, Size))
        {
            case MdValidPe:
                hr = ParseImage(Base, Size);
                break;
            case MdBrokenPe:
                hr = MD_E_BAD_IMAGE;
                break;
            default:
                hr = MD_E_FILE_CORRUPT;
                break;
        }
    }
    if (FAILED(hr))
        return hr;

    return BuildTypeIndex();
}

HRESULT
MdImage::ParseRoot(
    _In_ const BYTE *Root,
    _In_ ULONG Size)
{
    const MD_STREAM *Tables = NULL;
    ULONG VersionLength;
    ULONG Offset;
    ULONG Index;
    USHORT Streams;

    if (Size < 16)
        return E_INVALIDARG;
    if (*(const ULONG UNALIGNED *)Root == MD_OLD_ROOT_SIGNATURE)
        return MD_E_FILE_OLDVER;
    if (*(const ULONG UNALIGNED *)Root != MD_ROOT_SIGNATURE)
        return MD_E_FILE_CORRUPT;

    VersionLength = *(const ULONG UNALIGNED *)(Root + 12);
    if (VersionLength >= 0xFFFFFFF0 || VersionLength + 16 > Size)
        return MD_E_FILE_CORRUPT;
    if (!memchr(Root + 16, 0, VersionLength + 1 <= Size - 16 ? VersionLength + 1 : VersionLength))
        return MD_E_FILE_CORRUPT;
    if (*(const USHORT UNALIGNED *)(Root + 4) != 1 || *(const USHORT UNALIGNED *)(Root + 6) != 1)
        return MD_E_FILE_OLDVER;

    m_Root = Root;
    m_RootSize = Size;
    m_Version = (PCSTR)(Root + 16);

    Offset = 16 + VersionLength;
    if (Offset + 4 > Size)
        return E_INVALIDARG;
    Streams = *(const USHORT UNALIGNED *)(Root + Offset + 2);
    Offset += 4;

    for (Index = 0; Index < Streams; Index++)
    {
        MD_STREAM Stream;
        ULONG StreamOffset;
        ULONG StreamSize;
        SIZE_T NameLength;

        if (Offset + 8 >= Size)
            return E_INVALIDARG;
        StreamOffset = *(const ULONG UNALIGNED *)(Root + Offset);
        StreamSize = *(const ULONG UNALIGNED *)(Root + Offset + 4);
        Stream.Name = (PCSTR)(Root + Offset + 8);
        NameLength = strnlen(Stream.Name, Size - Offset - 8);
        if (NameLength == Size - Offset - 8 || NameLength > 32)
            return E_INVALIDARG;
        if (StreamOffset > Size || StreamSize > Size - StreamOffset)
            return E_INVALIDARG;
        Stream.Data = Root + StreamOffset;
        Stream.Size = StreamSize;
        Offset += 8 + (ULONG)((NameLength + 4) & ~3);

        if (m_StreamCount < sizeof(m_Streams) / sizeof(m_Streams[0]))
            m_Streams[m_StreamCount++] = Stream;
    }

    for (Index = 0; Index < m_StreamCount; Index++)
    {
        const MD_STREAM &Stream = m_Streams[Index];

        if (!strcmp(Stream.Name, "#Strings") && !m_StringHeap)
        {
            ULONG Length = Stream.Size;

            /* The heap ends at its last terminator, and runs of trailing terminators count once */
            while (Length && Stream.Data[Length - 1] != 0)
                Length--;
            while (Length > 1 && Stream.Data[Length - 1] == 0 && Stream.Data[Length - 2] == 0)
                Length--;
            m_StringHeap = Stream.Data;
            m_StringSize = Length;
        }
        else if (!strcmp(Stream.Name, "#US") && !m_UserStringHeap)
        {
            m_UserStringHeap = Stream.Data;
            m_UserStringSize = Stream.Size;
        }
        else if (!strcmp(Stream.Name, "#GUID") && !m_GuidHeap)
        {
            m_GuidHeap = Stream.Data;
            m_GuidSize = Stream.Size;
        }
        else if (!strcmp(Stream.Name, "#Blob") && !m_BlobHeap)
        {
            m_BlobHeap = Stream.Data;
            m_BlobSize = Stream.Size;
        }
        else if (!strcmp(Stream.Name, "#~") && !Tables)
        {
            Tables = &Stream;
        }
    }

    if (!Tables)
    {
        for (Index = 0; Index < m_StreamCount; Index++)
        {
            if (!strcmp(m_Streams[Index].Name, "#-"))
            {
                Tables = &m_Streams[Index];
                break;
            }
        }
    }
    if (!Tables)
        return MD_E_STREAM_NOT_FOUND;

    return ParseTables(Tables->Data, Tables->Size);
}

ULONG
MdImage::CodedSize(
    _In_ ULONG Kind) const
{
    const MD_CODED_DEF &Def = MdCodedDefs[Kind];
    ULONG MaxRows = 0;
    ULONG Index;

    for (Index = 0; Index < Def.Count; Index++)
    {
        ULONG Table = Def.Tokens[Index] >> 24;

        if (Table < MdTableCount && m_Tables[Table].Rows > MaxRows)
            MaxRows = m_Tables[Table].Rows;
    }

    return (MaxRows < (1UL << (16 - Def.Bits))) ? 2 : 4;
}

HRESULT
MdImage::ParseTables(
    _In_ const BYTE *Data,
    _In_ ULONG Size)
{
    ULONGLONG Valid;
    ULONG Offset;
    ULONG Bit;
    ULONG Table;

    if (Size < 24)
        return MD_E_FILE_CORRUPT;

    m_SchemaMajor = Data[4];
    m_SchemaMinor = Data[5];
    m_HeapFlags = Data[6];
    Valid = *(const ULONGLONG UNALIGNED *)(Data + 8);
    m_Sorted = *(const ULONGLONG UNALIGNED *)(Data + 16);

    Offset = 24;
    for (Bit = 0; Bit < 64; Bit++)
    {
        if (!((Valid >> Bit) & 1))
            continue;
        if (Offset + 4 > Size)
            return MD_E_FILE_CORRUPT;
        if (Bit < MdTableCount)
            m_Tables[Bit].Rows = *(const ULONG UNALIGNED *)(Data + Offset);
        Offset += 4;
    }

    if (m_HeapFlags & MD_HEAP_EXTRA_DATA)
    {
        if (Offset + 4 > Size)
            return MD_E_FILE_CORRUPT;
        Offset += 4;
    }

    if (m_SchemaMajor != 2 || m_SchemaMinor != 0)
        return MD_E_FILE_OLDVER;

    /* Column sizes depend on every row count, so lay out all tables before placing data */
    for (Table = 0; Table < MdTableCount; Table++)
    {
        const MD_TABLE_DEF &Def = MdTableDefs[Table];
        MD_TABLE &Layout = m_Tables[Table];
        ULONG RowSize = 0;
        ULONG Column;

        for (Column = 0; Column < Def.ColumnCount; Column++)
        {
            UCHAR Type = Def.Columns[Column].Type;
            UCHAR ColumnSize;
            UCHAR Span;

            if (Type < MD_TYPE_CODED)
                ColumnSize = (m_Tables[Type].Rows < 0x10000) ? 2 : 4;
            else if (Type < MD_TYPE_SHORT)
                ColumnSize = (UCHAR)CodedSize(Type - MD_TYPE_CODED);
            else if (Type == MD_TYPE_BYTE)
                ColumnSize = 1;
            else if (Type == MD_TYPE_SHORT || Type == MD_TYPE_USHORT)
                ColumnSize = 2;
            else if (Type == MD_TYPE_LONG || Type == MD_TYPE_ULONG)
                ColumnSize = 4;
            else if (Type == MD_TYPE_STRING)
                ColumnSize = (m_HeapFlags & 0x01) ? 4 : 2;
            else if (Type == MD_TYPE_GUID)
                ColumnSize = (m_HeapFlags & 0x02) ? 4 : 2;
            else
                ColumnSize = (m_HeapFlags & 0x04) ? 4 : 2;

            /* A one byte column is followed by a pad byte */
            Span = (Type == MD_TYPE_BYTE) ? 2 : ColumnSize;

            Layout.Columns[Column].Type = Type;
            Layout.Columns[Column].Offset = (UCHAR)RowSize;
            Layout.Columns[Column].Size = ColumnSize;
            RowSize += Span;
        }

        Layout.RowSize = RowSize;
    }

    for (Table = 0; Table < MdTableCount; Table++)
    {
        MD_TABLE &Layout = m_Tables[Table];
        ULONGLONG Bytes = (ULONGLONG)Layout.RowSize * Layout.Rows;

        if (Layout.Rows == 0)
            continue;
        if (Bytes > Size - Offset)
            return MD_E_FILE_CORRUPT;
        Layout.Data = Data + Offset;
        Offset += (ULONG)Bytes;
    }

    return S_OK;
}

/* Chains typedef rids by a hash of namespace and name, lowest rid first */
static
ULONG
MdHashName(
    _In_ PCSTR Namespace,
    _In_ PCSTR Name)
{
    ULONG Hash = 5381;

    while (*Namespace)
        Hash = (Hash * 33) ^ (UCHAR)*Namespace++;
    Hash = (Hash * 33) ^ '.';
    while (*Name)
        Hash = (Hash * 33) ^ (UCHAR)*Name++;
    return Hash;
}

HRESULT
MdImage::BuildTypeIndex()
{
    ULONG Count = m_Tables[MdTypeDef].Rows;
    ULONG Rid;

    m_TypeBucketCount = 16;
    while (m_TypeBucketCount < Count)
        m_TypeBucketCount <<= 1;

    m_TypeBuckets = (ULONG *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, m_TypeBucketCount * sizeof(ULONG));
    m_TypeNext = (ULONG *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (Count + 1) * sizeof(ULONG));
    if (!m_TypeBuckets || !m_TypeNext)
        return E_OUTOFMEMORY;

    for (Rid = Count; Rid >= 1; Rid--)
    {
        const BYTE *Row = m_Tables[MdTypeDef].Data + (Rid - 1) * m_Tables[MdTypeDef].RowSize;
        PCSTR Name;
        PCSTR Namespace;
        ULONG Bucket;

        if (FAILED(RowString(MdTypeDef, Row, 1, &Name)) || FAILED(RowString(MdTypeDef, Row, 2, &Namespace)))
            continue;

        Bucket = MdHashName(Namespace, Name) & (m_TypeBucketCount - 1);
        m_TypeNext[Rid] = m_TypeBuckets[Bucket];
        m_TypeBuckets[Bucket] = Rid;
    }

    return S_OK;
}

HRESULT
MdImage::GetString(
    _In_ ULONG Index,
    _Out_ PCSTR *String) const
{
    if (Index >= m_StringSize)
    {
        *String = NULL;
        return MD_E_INDEX_NOTFOUND;
    }

    *String = (PCSTR)(m_StringHeap + Index);
    return S_OK;
}

static
HRESULT
MdReadBlob(
    _In_ const BYTE *Heap,
    _In_ ULONG HeapSize,
    _In_ ULONG Index,
    _Out_ const BYTE **Data,
    _Out_ ULONG *Size)
{
    ULONG Length;
    ULONG Used;

    *Size = 0;
    if (Index == 0)
    {
        *Data = MdEmptyBlob;
        return S_OK;
    }

    if (Index >= HeapSize)
    {
        *Data = NULL;
        return MD_E_INDEX_NOTFOUND;
    }

    Used = MdSigUncompress(Heap + Index, HeapSize - Index, &Length);
    if (Used == 0 || Length > HeapSize - Index - Used)
    {
        *Data = NULL;
        return MD_E_BAD_IMAGE;
    }

    *Data = Heap + Index + Used;
    *Size = Length;
    return S_OK;
}

HRESULT
MdImage::GetBlob(
    _In_ ULONG Index,
    _Out_ const BYTE **Data,
    _Out_ ULONG *Size) const
{
    return MdReadBlob(m_BlobHeap, m_BlobSize, Index, Data, Size);
}

HRESULT
MdImage::GetUserStringBlob(
    _In_ ULONG Index,
    _Out_ const BYTE **Data,
    _Out_ ULONG *Size) const
{
    return MdReadBlob(m_UserStringHeap, m_UserStringSize, Index, Data, Size);
}

/* Length prefix of a heap entry; Used is the size of the prefix */
static
HRESULT
MdReadEntry(
    _In_ const BYTE *Heap,
    _In_ ULONG HeapSize,
    _In_ ULONG Offset,
    _Out_ ULONG *Length,
    _Out_ ULONG *Used)
{
    *Length = 0;
    *Used = 0;
    if (Offset >= HeapSize)
        return MD_E_INDEX_NOTFOUND;

    *Used = MdSigUncompress(Heap + Offset, HeapSize - Offset, Length);
    if (*Used == 0 || *Length > HeapSize - Offset - *Used)
    {
        *Length = 0;
        *Used = 0;
        return MD_E_BAD_IMAGE;
    }

    return S_OK;
}

HRESULT
MdImage::UserStringEntry(
    _In_ ULONG Offset,
    _Out_ ULONG *Length,
    _Out_ ULONG *Used) const
{
    return MdReadEntry(m_UserStringHeap, m_UserStringSize, Offset, Length, Used);
}

HRESULT
MdImage::BlobEntry(
    _In_ ULONG Offset,
    _Out_ ULONG *Length,
    _Out_ ULONG *Used) const
{
    return MdReadEntry(m_BlobHeap, m_BlobSize, Offset, Length, Used);
}

HRESULT
MdImage::GetGuid(
    _In_ ULONG Index,
    _Out_ const GUID **Guid) const
{
    *Guid = &MdZeroGuid;
    if (Index == 0)
        return S_OK;
    if (!IsValidGuidIndex(Index))
        return MD_E_INDEX_NOTFOUND;

    *Guid = (const GUID *)(m_GuidHeap + (Index - 1) * sizeof(GUID));
    return S_OK;
}

HRESULT
MdImage::GetRow(
    _In_ ULONG Table,
    _In_ ULONG Rid,
    _Out_ const BYTE **Row) const
{
    const MD_TABLE &Layout = m_Tables[Table];

    if (Rid == 0 || Rid > Layout.Rows)
    {
        *Row = NULL;
        return MD_E_INDEX_NOTFOUND;
    }

    *Row = Layout.Data + (SIZE_T)(Rid - 1) * Layout.RowSize;
    return S_OK;
}

ULONG
MdImage::Column(
    _In_ ULONG Table,
    _In_ const BYTE *Row,
    _In_ ULONG Column) const
{
    const MD_COLUMN &Def = m_Tables[Table].Columns[Column];

    return MdReadValue(Row + Def.Offset, Def.Size);
}

/* The column as IMetaDataTables::GetColumn reports it: tokens for references, raw values otherwise */
ULONG
MdImage::ColumnToken(
    _In_ ULONG Table,
    _In_ const BYTE *Row,
    _In_ ULONG Column) const
{
    const MD_COLUMN &Def = m_Tables[Table].Columns[Column];
    ULONG Value = MdReadValue(Row + Def.Offset, Def.Size);

    if (Def.Type < MD_TYPE_CODED)
        return ((ULONG)Def.Type << 24) | Value;

    if (Def.Type < MD_TYPE_CODED + MdcCount)
    {
        const MD_CODED_DEF &Coded = MdCodedDefs[Def.Type - MD_TYPE_CODED];
        ULONG Tag = Value & ((1UL << Coded.Bits) - 1);

        if (Tag < Coded.Count)
            return Coded.Tokens[Tag] | (Value >> Coded.Bits);
        return Coded.Tokens[0];
    }

    if (Def.Type == MD_TYPE_SHORT)
        return (ULONG)(LONG)(SHORT)Value;
    return Value;
}

mdToken
MdImage::Decode(
    _In_ ULONG Kind,
    _In_ ULONG Value,
    _In_ mdToken Fallback) const
{
    const MD_CODED_DEF &Coded = MdCodedDefs[Kind];
    ULONG Tag = Value & ((1UL << Coded.Bits) - 1);

    if (Tag >= Coded.Count)
        return Fallback;
    return Coded.Tokens[Tag] | (Value >> Coded.Bits);
}

ULONG
MdImage::Encode(
    _In_ ULONG Kind,
    _In_ mdToken Token) const
{
    const MD_CODED_DEF &Coded = MdCodedDefs[Kind];
    ULONG Tag;

    for (Tag = 0; Tag < Coded.Count; Tag++)
    {
        if (Coded.Tokens[Tag] == TypeFromToken(Token))
            return (RidFromToken(Token) << Coded.Bits) | Tag;
    }

    return 0;
}

HRESULT
MdImage::RowString(
    _In_ ULONG Table,
    _In_ const BYTE *Row,
    _In_ ULONG Column,
    _Out_ PCSTR *String) const
{
    return GetString(this->Column(Table, Row, Column), String);
}

HRESULT
MdImage::RowBlob(
    _In_ ULONG Table,
    _In_ const BYTE *Row,
    _In_ ULONG Column,
    _Out_ const BYTE **Data,
    _Out_ ULONG *Size) const
{
    return GetBlob(this->Column(Table, Row, Column), Data, Size);
}

static
ULONG
MdPointerTableFor(
    _In_ ULONG ChildTable)
{
    switch (ChildTable)
    {
        case MdField: return MdFieldPtr;
        case MdMethod: return MdMethodPtr;
        case MdParam: return MdParamPtr;
        case MdEvent: return MdEventPtr;
        case MdProperty: return MdPropertyPtr;
    }
    return MdTableCount;
}

BOOL
MdImage::HasPointerTable(
    _In_ ULONG ChildTable) const
{
    ULONG Pointer = MdPointerTableFor(ChildTable);

    return Pointer < MdTableCount && m_Tables[Pointer].Rows != 0;
}

/* The [Start, End) positions of an owner's child list; End comes from the next owner row */
HRESULT
MdImage::ListRange(
    _In_ ULONG OwnerTable,
    _In_ ULONG ListColumn,
    _In_ ULONG ChildTable,
    _In_ ULONG Rid,
    _Out_ ULONG *Start,
    _Out_ ULONG *End) const
{
    const BYTE *Row;
    HRESULT hr;
    ULONG First;

    hr = GetRow(OwnerTable, Rid, &Row);
    if (FAILED(hr))
        return hr;

    First = Column(OwnerTable, Row, ListColumn);
    *Start = First;

    if (Rid < m_Tables[OwnerTable].Rows)
    {
        const BYTE *Next = Row + m_Tables[OwnerTable].RowSize;
        ULONG Value = Column(OwnerTable, Next, ListColumn);

        if (Value)
        {
            *End = Value;
            return S_OK;
        }
    }

    *End = First ? m_Tables[ChildTable].Rows + 1 : 0;
    return S_OK;
}

HRESULT
MdImage::ListItem(
    _In_ ULONG ChildTable,
    _In_ ULONG Position,
    _Out_ ULONG *Rid) const
{
    ULONG Pointer = MdPointerTableFor(ChildTable);
    const BYTE *Row;
    HRESULT hr;

    if (Pointer >= MdTableCount || m_Tables[Pointer].Rows == 0)
    {
        *Rid = Position;
        return S_OK;
    }

    hr = GetRow(Pointer, Position, &Row);
    if (FAILED(hr))
        return hr;

    *Rid = Column(Pointer, Row, 0);
    return S_OK;
}

/* The owner whose list holds ChildRid: the last owner row whose list start is not past it */
HRESULT
MdImage::FindOwner(
    _In_ ULONG OwnerTable,
    _In_ ULONG ListColumn,
    _In_ ULONG ChildTable,
    _In_ ULONG ChildRid,
    _Out_ ULONG *OwnerRid) const
{
    const MD_TABLE &Owners = m_Tables[OwnerTable];
    ULONG Position = ChildRid;
    ULONG Low;
    ULONG High;

    *OwnerRid = 0;

    if (HasPointerTable(ChildTable))
    {
        ULONG Pointer = MdPointerTableFor(ChildTable);
        ULONG Index;

        /* Through a pointer table the list order differs from rid order, so walk every owner */
        Position = 0;
        for (Index = 1; Index <= m_Tables[Pointer].Rows; Index++)
        {
            const BYTE *Row = m_Tables[Pointer].Data + (SIZE_T)(Index - 1) * m_Tables[Pointer].RowSize;

            if (Column(Pointer, Row, 0) == ChildRid)
            {
                Position = Index;
                break;
            }
        }
        if (Position == 0)
            return S_OK;

        for (Index = 1; Index <= Owners.Rows; Index++)
        {
            ULONG Start;
            ULONG End;
            HRESULT hr = ListRange(OwnerTable, ListColumn, ChildTable, Index, &Start, &End);

            if (FAILED(hr))
                return hr;
            if (Position >= Start && Position < End)
            {
                *OwnerRid = Index;
                return S_OK;
            }
        }
        return S_OK;
    }

    Low = 1;
    High = Owners.Rows;
    while (Low <= High)
    {
        ULONG Middle = Low + (High - Low) / 2;
        const BYTE *Row = Owners.Data + (SIZE_T)(Middle - 1) * Owners.RowSize;

        if (Column(OwnerTable, Row, ListColumn) <= Position)
        {
            *OwnerRid = Middle;
            Low = Middle + 1;
        }
        else
        {
            High = Middle - 1;
        }
    }

    return S_OK;
}

HRESULT
MdImage::FindMethodParent(
    _In_ mdMethodDef Method,
    _Out_ mdTypeDef *Parent) const
{
    ULONG Rid;
    HRESULT hr = FindOwner(MdTypeDef, 5, MdMethod, RidFromToken(Method), &Rid);

    *Parent = TokenFromRid(Rid, mdtTypeDef);
    return hr;
}

HRESULT
MdImage::FindFieldParent(
    _In_ mdFieldDef Field,
    _Out_ mdTypeDef *Parent) const
{
    ULONG Rid;
    HRESULT hr = FindOwner(MdTypeDef, 4, MdField, RidFromToken(Field), &Rid);

    *Parent = TokenFromRid(Rid, mdtTypeDef);
    return hr;
}

HRESULT
MdImage::FindParamParent(
    _In_ mdParamDef Param,
    _Out_ mdMethodDef *Parent) const
{
    ULONG Rid;
    HRESULT hr = FindOwner(MdMethod, 5, MdParam, RidFromToken(Param), &Rid);

    *Parent = TokenFromRid(Rid, mdtMethodDef);
    return hr;
}

HRESULT
MdImage::FindPropertyParent(
    _In_ mdProperty Property,
    _Out_ mdTypeDef *Parent) const
{
    const BYTE *Row;
    ULONG Map;
    HRESULT hr;

    *Parent = mdtTypeDef;
    hr = FindOwner(MdPropertyMap, 1, MdProperty, RidFromToken(Property), &Map);
    if (FAILED(hr) || Map == 0)
        return hr;

    hr = GetRow(MdPropertyMap, Map, &Row);
    if (SUCCEEDED(hr))
        *Parent = TokenFromRid(Column(MdPropertyMap, Row, 0), mdtTypeDef);
    return hr;
}

HRESULT
MdImage::FindEventParent(
    _In_ mdEvent Event,
    _Out_ mdTypeDef *Parent) const
{
    const BYTE *Row;
    ULONG Map;
    HRESULT hr;

    *Parent = mdtTypeDef;
    hr = FindOwner(MdEventMap, 1, MdEvent, RidFromToken(Event), &Map);
    if (FAILED(hr) || Map == 0)
        return hr;

    hr = GetRow(MdEventMap, Map, &Row);
    if (SUCCEEDED(hr))
        *Parent = TokenFromRid(Column(MdEventMap, Row, 0), mdtTypeDef);
    return hr;
}

/* Rows whose key column equals Value; a binary search when the table is marked sorted */
HRESULT
MdImage::FindRange(
    _In_ ULONG Table,
    _In_ ULONG Column,
    _In_ ULONG Value,
    _Out_ ULONG *First,
    _Out_ ULONG *Last) const
{
    const MD_TABLE &Layout = m_Tables[Table];
    ULONG Low = 1;
    ULONG High = Layout.Rows;
    ULONG Found = 0;

    *First = 0;
    *Last = 0;

    while (Low <= High)
    {
        ULONG Middle = Low + (High - Low) / 2;
        ULONG Key = this->Column(Table, Layout.Data + (SIZE_T)(Middle - 1) * Layout.RowSize, Column);

        if (Key == Value)
        {
            Found = Middle;
            break;
        }
        if (Key < Value)
            Low = Middle + 1;
        else
            High = Middle - 1;
    }

    if (!Found)
        return S_OK;

    *First = Found;
    while (*First > 1 && this->Column(Table, Layout.Data + (SIZE_T)(*First - 2) * Layout.RowSize, Column) == Value)
        (*First)--;

    *Last = Found + 1;
    while (*Last <= Layout.Rows && this->Column(Table, Layout.Data + (SIZE_T)(*Last - 1) * Layout.RowSize, Column) == Value)
        (*Last)++;

    return S_OK;
}

HRESULT
MdImage::FindRows(
    _In_ ULONG Table,
    _In_ ULONG Column,
    _In_ ULONG Value,
    _Inout_ MdTokenList &Rows) const
{
    const MD_TABLE &Layout = m_Tables[Table];
    HRESULT hr;
    ULONG Rid;

    if (IsSorted(Table))
    {
        ULONG First;
        ULONG Last;

        FindRange(Table, Column, Value, &First, &Last);
        for (Rid = First; Rid < Last; Rid++)
        {
            hr = Rows.Append(Rid);
            if (FAILED(hr))
                return hr;
        }
        return S_OK;
    }

    for (Rid = 1; Rid <= Layout.Rows; Rid++)
    {
        if (this->Column(Table, Layout.Data + (SIZE_T)(Rid - 1) * Layout.RowSize, Column) != Value)
            continue;
        hr = Rows.Append(Rid);
        if (FAILED(hr))
            return hr;
    }

    return S_OK;
}

HRESULT
MdImage::FindFirstRow(
    _In_ ULONG Table,
    _In_ ULONG Column,
    _In_ ULONG Value,
    _Out_ ULONG *Rid) const
{
    const MD_TABLE &Layout = m_Tables[Table];
    ULONG Index;

    *Rid = 0;
    if (IsSorted(Table))
    {
        ULONG Last;

        return FindRange(Table, Column, Value, Rid, &Last);
    }

    for (Index = 1; Index <= Layout.Rows; Index++)
    {
        if (this->Column(Table, Layout.Data + (SIZE_T)(Index - 1) * Layout.RowSize, Column) == Value)
        {
            *Rid = Index;
            break;
        }
    }

    return S_OK;
}

HRESULT
MdImage::FindMapFor(
    _In_ ULONG MapTable,
    _In_ ULONG TypeRid,
    _Out_ ULONG *MapRid) const
{
    return FindFirstRow(MapTable, 0, TypeRid, MapRid);
}

HRESULT
MdImage::FindConstant(
    _In_ mdToken Parent,
    _Out_ ULONG *Rid) const
{
    return FindFirstRow(MdConstant, 1, Encode(MdcHasConstant, Parent), Rid);
}

HRESULT
MdImage::FindSemantics(
    _In_ mdToken Association,
    _Inout_ MdTokenList &Rows) const
{
    return FindRows(MdMethodSemantics, 2, Encode(MdcHasSemantic, Association), Rows);
}

HRESULT
MdImage::FindEnclosingClass(
    _In_ ULONG NestedRid,
    _Out_ ULONG *RowRid) const
{
    return FindFirstRow(MdNestedClass, 0, NestedRid, RowRid);
}

/* Name lookup with the nesting rules of FindTypeDefByName; Enclosing may be a TypeRef */
HRESULT
MdImage::FindTypeDef(
    _In_ PCSTR Namespace,
    _In_ PCSTR Name,
    _In_ mdToken Enclosing,
    _Out_ mdTypeDef *TypeDef) const
{
    ULONG Rid;
    HRESULT hr;

    *TypeDef = mdtTypeDef;
    if (!Namespace)
        Namespace = "";
    if (Enclosing == 1)
        Enclosing = 0;

    if (TypeFromToken(Enclosing) == mdtTypeRef)
    {
        const BYTE *Row;
        PCSTR RefName;
        PCSTR RefNamespace;
        mdToken Scope;

        hr = GetRow(MdTypeRef, RidFromToken(Enclosing), &Row);
        if (FAILED(hr))
            return hr;

        Scope = Decode(MdcResolutionScope, Column(MdTypeRef, Row, 0), 0);
        hr = RowString(MdTypeRef, Row, 1, &RefName);
        if (FAILED(hr))
            return hr;
        hr = RowString(MdTypeRef, Row, 2, &RefNamespace);
        if (FAILED(hr))
            return hr;

        /* A reference that encloses itself would recurse forever */
        if (Enclosing == Scope && !strcmp(Name, RefName) && !strcmp(Namespace, RefNamespace))
            return MD_E_FILE_CORRUPT;

        hr = FindTypeDef(RefNamespace, RefName, (TypeFromToken(Scope) == mdtTypeRef) ? Scope : 0, &Enclosing);
        if (FAILED(hr))
            return hr;
    }

    for (Rid = m_TypeBuckets[MdHashName(Namespace, Name) & (m_TypeBucketCount - 1)]; Rid; Rid = m_TypeNext[Rid])
    {
        const BYTE *Row = m_Tables[MdTypeDef].Data + (SIZE_T)(Rid - 1) * m_Tables[MdTypeDef].RowSize;
        PCSTR RowName;
        PCSTR RowNamespace;
        BOOL Nested = (Column(MdTypeDef, Row, 0) & MD_TYPE_VISIBILITY_MASK) >= MD_TYPE_NESTED_PUBLIC;

        if (Nested != (RidFromToken(Enclosing) != 0))
            continue;

        if (FAILED(RowString(MdTypeDef, Row, 1, &RowName)) || strcmp(RowName, Name))
            continue;
        if (FAILED(RowString(MdTypeDef, Row, 2, &RowNamespace)) || strcmp(RowNamespace, Namespace))
            continue;

        if (Nested)
        {
            const BYTE *NestRow;
            ULONG NestRid;

            hr = FindEnclosingClass(Rid, &NestRid);
            if (FAILED(hr))
                return hr;
            if (!NestRid || FAILED(GetRow(MdNestedClass, NestRid, &NestRow)))
                continue;
            if (TokenFromRid(Column(MdNestedClass, NestRow, 1), mdtTypeDef) != Enclosing)
                continue;
        }

        *TypeDef = TokenFromRid(Rid, mdtTypeDef);
        return S_OK;
    }

    return MD_E_RECORD_NOTFOUND;
}

BOOL
MdImage::IsValidToken(
    _In_ mdToken Token) const
{
    ULONG Type = TypeFromToken(Token) >> 24;
    ULONG Rid = RidFromToken(Token);

    if (Rid == 0)
        return FALSE;

    switch (Type)
    {
        case MdModule:
        case MdTypeRef:
        case MdTypeDef:
        case MdField:
        case MdMethod:
        case MdParam:
        case MdInterfaceImpl:
        case MdMemberRef:
        case MdCustomAttribute:
        case MdDeclSecurity:
        case MdStandAloneSig:
        case MdEvent:
        case MdProperty:
        case MdModuleRef:
        case MdTypeSpec:
        case MdAssembly:
        case MdAssemblyRef:
        case MdFile:
        case MdExportedType:
        case MdManifestResource:
        case MdGenericParam:
        case MdMethodSpec:
        case MdGenericParamConstraint:
            return Rid <= m_Tables[Type].Rows;
    }

    return FALSE;
}

HRESULT
MdImage::GetPeKind(
    _Out_ DWORD *PeKind,
    _Out_ DWORD *Machine) const
{
    if (!m_IsPe)
    {
        *PeKind = 0;
        *Machine = 0;
        return S_FALSE;
    }

    *PeKind = m_PeKind;
    *Machine = m_Machine;
    return S_OK;
}
