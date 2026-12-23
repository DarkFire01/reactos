/*
 * PROJECT:     ReactOS Runtime Metadata
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations for the read-only ECMA-335 metadata reader
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_NO_STATUS
#define COBJMACROS
#include <windef.h>
#include <winbase.h>
#include <winnls.h>
#include <objbase.h>
#include <oleauto.h>
#include <rometadata.h>
#include <new>

extern const IID MdIidUnknown;
extern const IID MdIidImport;
extern const IID MdIidImport2;
extern const IID MdIidAssemblyImport;
extern const IID MdIidTables;
extern const IID MdIidTables2;
extern const IID MdIidDispenser;
extern const IID MdIidDispenserEx;
extern const CLSID MdClsidDispenser;

/* HRESULTs the reader hands back, from the CLR metadata error space */
#define MD_E_BAD_IMAGE              ((HRESULT)0x8007000BL)
#define MD_E_BAD_EXE_FORMAT         ((HRESULT)0x800700C1L)
#define MD_E_STREAM_NOT_FOUND       ((HRESULT)0x80030002L)
#define MD_E_NO_DATA                ((HRESULT)0x8013110BL)
#define MD_E_FILE_CORRUPT           ((HRESULT)0x8013110EL)
#define MD_E_FILE_OLDVER            ((HRESULT)0x80131107L)
#define MD_E_INCOMPATIBLE           ((HRESULT)0x8013110DL)
#define MD_E_INDEX_NOTFOUND         ((HRESULT)0x80131124L)
#define MD_E_RECORD_NOTFOUND        ((HRESULT)0x80131130L)
#define MD_E_INTERNAL               ((HRESULT)0x80131FFFL)
#define MD_E_INVALID_TOKEN_TYPE     ((HRESULT)0x8013115FL)
#define MD_E_BAD_INPUT_PARAMETER    ((HRESULT)0x80131193L)
#define MD_E_BAD_SIGNATURE          ((HRESULT)0x8013141DL)
#define MD_S_TRUNCATION             ((HRESULT)0x00131106L)

/* Table numbers, which are also the high byte of the matching tokens */
enum
{
    MdModule = 0,
    MdTypeRef,
    MdTypeDef,
    MdFieldPtr,
    MdField,
    MdMethodPtr,
    MdMethod,
    MdParamPtr,
    MdParam,
    MdInterfaceImpl,
    MdMemberRef,
    MdConstant,
    MdCustomAttribute,
    MdFieldMarshal,
    MdDeclSecurity,
    MdClassLayout,
    MdFieldLayout,
    MdStandAloneSig,
    MdEventMap,
    MdEventPtr,
    MdEvent,
    MdPropertyMap,
    MdPropertyPtr,
    MdProperty,
    MdMethodSemantics,
    MdMethodImpl,
    MdModuleRef,
    MdTypeSpec,
    MdImplMap,
    MdFieldRva,
    MdEncLog,
    MdEncMap,
    MdAssembly,
    MdAssemblyProcessor,
    MdAssemblyOs,
    MdAssemblyRef,
    MdAssemblyRefProcessor,
    MdAssemblyRefOs,
    MdFile,
    MdExportedType,
    MdManifestResource,
    MdNestedClass,
    MdGenericParam,
    MdMethodSpec,
    MdGenericParamConstraint,
    MdTableCount
};

/* Coded index kinds */
enum
{
    MdcTypeDefOrRef = 0,
    MdcHasConstant,
    MdcHasCustomAttribute,
    MdcHasFieldMarshal,
    MdcHasDeclSecurity,
    MdcMemberRefParent,
    MdcHasSemantic,
    MdcMethodDefOrRef,
    MdcMemberForwarded,
    MdcImplementation,
    MdcCustomAttributeType,
    MdcResolutionScope,
    MdcTypeOrMethodDef,
    MdcCount
};

/* Column type codes as IMetaDataTables reports them: a table number, 64 plus a coded kind, or a fixed type */
#define MD_TYPE_CODED       64
#define MD_TYPE_SHORT       96
#define MD_TYPE_USHORT      97
#define MD_TYPE_LONG        98
#define MD_TYPE_ULONG       99
#define MD_TYPE_BYTE        100
#define MD_TYPE_STRING      101
#define MD_TYPE_GUID        102
#define MD_TYPE_BLOB        103

/* Attribute bits the reader looks at (ECMA-335 II.23.1) */
#define MD_TYPE_VISIBILITY_MASK     0x00000007
#define MD_TYPE_NESTED_PUBLIC       0x00000002
#define MD_MEMBER_ACCESS_MASK       0x0007
#define MD_METHOD_RT_SPECIAL_NAME   0x1000
#define MD_FIELD_RT_SPECIAL_NAME    0x0400
#define MD_PROPERTY_RT_SPECIAL_NAME 0x0400
#define MD_EVENT_RT_SPECIAL_NAME    0x0400
#define MD_ASSEMBLY_PUBLIC_KEY      0x0001
#define MD_ELEMENT_STRING           0x0E
#define MD_CALLCONV_VARARG          0x05

#define MD_SEMANTIC_SETTER          0x0001
#define MD_SEMANTIC_GETTER          0x0002
#define MD_SEMANTIC_OTHER           0x0004
#define MD_SEMANTIC_ADD_ON          0x0008
#define MD_SEMANTIC_REMOVE_ON       0x0010
#define MD_SEMANTIC_FIRE            0x0020

#define MD_MAX_COLUMNS      9
#define MD_NO_KEY           0xFF

typedef struct _MD_COLUMN_DEF
{
    UCHAR Type;
    PCSTR Name;
} MD_COLUMN_DEF;

typedef struct _MD_TABLE_DEF
{
    PCSTR Name;
    UCHAR ColumnCount;
    UCHAR Key;
    const MD_COLUMN_DEF *Columns;
} MD_TABLE_DEF;

typedef struct _MD_CODED_DEF
{
    PCSTR Name;
    ULONG Count;
    ULONG Bits;
    const ULONG *Tokens;
} MD_CODED_DEF;

extern const MD_TABLE_DEF MdTableDefs[MdTableCount];
extern const MD_CODED_DEF MdCodedDefs[MdcCount];

/* Column layout of one table in the opened image */
typedef struct _MD_COLUMN
{
    UCHAR Type;
    UCHAR Offset;
    UCHAR Size;
} MD_COLUMN;

typedef struct _MD_TABLE
{
    const BYTE *Data;
    ULONG Rows;
    ULONG RowSize;
    MD_COLUMN Columns[MD_MAX_COLUMNS];
} MD_TABLE;

typedef struct _MD_STREAM
{
    PCSTR Name;
    const BYTE *Data;
    ULONG Size;
} MD_STREAM;

/* Growable token list used by enumerators and lookups */
class MdTokenList
{
public:
    MdTokenList() : m_Tokens(nullptr), m_Count(0), m_Capacity(0) {}
    ~MdTokenList();
    MdTokenList(const MdTokenList &) = delete;
    MdTokenList &operator=(const MdTokenList &) = delete;

    HRESULT
    Append(
        _In_ mdToken Token);

    ULONG Count() const { return m_Count; }

    mdToken
    At(
        _In_ ULONG Index) const
    {
        return m_Tokens[Index];
    }
    mdToken *Detach();

private:
    mdToken *m_Tokens;
    ULONG m_Count;
    ULONG m_Capacity;
};

/* What an HCORENUM points at */
typedef struct _MD_ENUM
{
    ULONG TokenType;
    ULONG Count;
    ULONG Start;
    ULONG End;
    ULONG Current;
    BOOL Dynamic;
    mdToken *Tokens;
} MD_ENUM, *PMD_ENUM;

#define MD_ENUM_METHOD_IMPL 0x19000000

HRESULT
MdEnumCreateRange(
    _In_ ULONG TokenType,
    _In_ ULONG Start,
    _In_ ULONG End,
    _Out_ PMD_ENUM *Enum);

HRESULT
MdEnumCreateList(
    _In_ ULONG TokenType,
    _Inout_ MdTokenList &List,
    _Out_ PMD_ENUM *Enum);

HRESULT
MdEnumFetch(
    _In_opt_ PMD_ENUM Enum,
    _In_ ULONG Max,
    _Out_writes_opt_(Max) mdToken *Tokens,
    _Out_opt_ ULONG *Fetched);

VOID
MdEnumDestroy(
    _In_opt_ PMD_ENUM Enum);

VOID
MdEnumDestroyIfEmpty(
    _Inout_ HCORENUM *Enum);

/* The parsed file: heaps, tables and the lookups built on them; immutable once loaded */
class MdImage
{
public:
    MdImage();
    ~MdImage();

    HRESULT
    LoadFile(
        _In_ PCWSTR Path,
        _In_ DWORD Flags);

    HRESULT
    LoadMemory(
        _In_ const void *Data,
        _In_ ULONG Size,
        _In_ DWORD Flags);

    /* Heaps */
    HRESULT
    GetString(
        _In_ ULONG Index,
        _Out_ PCSTR *String) const;

    HRESULT
    GetBlob(
        _In_ ULONG Index,
        _Out_ const BYTE **Data,
        _Out_ ULONG *Size) const;

    HRESULT
    GetUserStringBlob(
        _In_ ULONG Index,
        _Out_ const BYTE **Data,
        _Out_ ULONG *Size) const;

    HRESULT
    GetGuid(
        _In_ ULONG Index,
        _Out_ const GUID **Guid) const;

    HRESULT
    UserStringEntry(
        _In_ ULONG Offset,
        _Out_ ULONG *Length,
        _Out_ ULONG *Used) const;

    HRESULT
    BlobEntry(
        _In_ ULONG Offset,
        _Out_ ULONG *Length,
        _Out_ ULONG *Used) const;

    BOOL
    IsValidStringOffset(
        _In_ ULONG Offset) const
    {
        return Offset < m_StringSize;
    }

    BOOL
    IsValidBlobOffset(
        _In_ ULONG Offset) const
    {
        return Offset < m_BlobSize;
    }

    BOOL
    IsValidUserStringOffset(
        _In_ ULONG Offset) const
    {
        return Offset < m_UserStringSize;
    }

    BOOL
    IsValidGuidIndex(
        _In_ ULONG Index) const
    {
        return Index != 0 && Index <= m_GuidSize / sizeof(GUID);
    }

    /* Tables */
    ULONG
    Rows(
        _In_ ULONG Table) const
    {
        return m_Tables[Table].Rows;
    }

    const MD_TABLE &
    Table(
        _In_ ULONG Table) const
    {
        return m_Tables[Table];
    }

    BOOL
    IsSorted(
        _In_ ULONG Table) const
    {
        return (m_Sorted >> Table) & 1;
    }

    BOOL HasDeletedNames() const { return (m_HeapFlags & 0x80) != 0; }

    HRESULT
    GetRow(
        _In_ ULONG Table,
        _In_ ULONG Rid,
        _Out_ const BYTE **Row) const;

    ULONG
    Column(
        _In_ ULONG Table,
        _In_ const BYTE *Row,
        _In_ ULONG Column) const;

    ULONG
    ColumnToken(
        _In_ ULONG Table,
        _In_ const BYTE *Row,
        _In_ ULONG Column) const;

    mdToken
    Decode(
        _In_ ULONG Kind,
        _In_ ULONG Value,
        _In_ mdToken Fallback) const;

    ULONG
    Encode(
        _In_ ULONG Kind,
        _In_ mdToken Token) const;

    HRESULT
    RowString(
        _In_ ULONG Table,
        _In_ const BYTE *Row,
        _In_ ULONG Column,
        _Out_ PCSTR *String) const;

    HRESULT
    RowBlob(
        _In_ ULONG Table,
        _In_ const BYTE *Row,
        _In_ ULONG Column,
        _Out_ const BYTE **Data,
        _Out_ ULONG *Size) const;

    /* Child lists and owners */
    HRESULT
    ListRange(
        _In_ ULONG OwnerTable,
        _In_ ULONG ListColumn,
        _In_ ULONG ChildTable,
        _In_ ULONG Rid,
        _Out_ ULONG *Start,
        _Out_ ULONG *End) const;

    HRESULT
    ListItem(
        _In_ ULONG ChildTable,
        _In_ ULONG Position,
        _Out_ ULONG *Rid) const;

    BOOL
    HasPointerTable(
        _In_ ULONG ChildTable) const;

    HRESULT
    FindOwner(
        _In_ ULONG OwnerTable,
        _In_ ULONG ListColumn,
        _In_ ULONG ChildTable,
        _In_ ULONG ChildRid,
        _Out_ ULONG *OwnerRid) const;

    HRESULT
    FindMethodParent(
        _In_ mdMethodDef Method,
        _Out_ mdTypeDef *Parent) const;

    HRESULT
    FindFieldParent(
        _In_ mdFieldDef Field,
        _Out_ mdTypeDef *Parent) const;

    HRESULT
    FindParamParent(
        _In_ mdParamDef Param,
        _Out_ mdMethodDef *Parent) const;

    HRESULT
    FindPropertyParent(
        _In_ mdProperty Property,
        _Out_ mdTypeDef *Parent) const;

    HRESULT
    FindEventParent(
        _In_ mdEvent Event,
        _Out_ mdTypeDef *Parent) const;

    /* Keyed searches; Rows lists matches in table order */
    HRESULT
    FindRows(
        _In_ ULONG Table,
        _In_ ULONG Column,
        _In_ ULONG Value,
        _Inout_ MdTokenList &Rows) const;

    HRESULT
    FindRange(
        _In_ ULONG Table,
        _In_ ULONG Column,
        _In_ ULONG Value,
        _Out_ ULONG *First,
        _Out_ ULONG *Last) const;

    HRESULT
    FindFirstRow(
        _In_ ULONG Table,
        _In_ ULONG Column,
        _In_ ULONG Value,
        _Out_ ULONG *Rid) const;

    HRESULT
    FindMapFor(
        _In_ ULONG MapTable,
        _In_ ULONG TypeRid,
        _Out_ ULONG *MapRid) const;

    HRESULT
    FindConstant(
        _In_ mdToken Parent,
        _Out_ ULONG *Rid) const;

    HRESULT
    FindSemantics(
        _In_ mdToken Association,
        _Inout_ MdTokenList &Rows) const;

    HRESULT
    FindEnclosingClass(
        _In_ ULONG NestedRid,
        _Out_ ULONG *RowRid) const;

    HRESULT
    FindTypeDef(
        _In_ PCSTR Namespace,
        _In_ PCSTR Name,
        _In_ mdToken Enclosing,
        _Out_ mdTypeDef *TypeDef) const;

    BOOL
    IsValidToken(
        _In_ mdToken Token) const;

    /* Raw storage */
    const BYTE *MetadataRoot() const { return m_Root; }
    ULONG MetadataSize() const { return m_RootSize; }
    PCSTR VersionString() const { return m_Version; }
    ULONG StreamCount() const { return m_StreamCount; }
    const MD_STREAM &
    Stream(
        _In_ ULONG Index) const
    {
        return m_Streams[Index];
    }

    ULONG StringHeapSize() const { return m_StringSize; }
    ULONG BlobHeapSize() const { return m_BlobSize; }
    ULONG GuidHeapSize() const { return m_GuidSize; }
    ULONG UserStringHeapSize() const { return m_UserStringSize; }
    UCHAR SchemaMajor() const { return m_SchemaMajor; }
    UCHAR SchemaMinor() const { return m_SchemaMinor; }

    HRESULT
    GetPeKind(
        _Out_ DWORD *PeKind,
        _Out_ DWORD *Machine) const;

private:
    HRESULT
    ParseImage(
        _In_ const BYTE *Base,
        _In_ SIZE_T Size);

    HRESULT
    ParseRoot(
        _In_ const BYTE *Root,
        _In_ ULONG Size);

    HRESULT
    ParseTables(
        _In_ const BYTE *Data,
        _In_ ULONG Size);

    HRESULT
    BuildTypeIndex();

    ULONG
    CodedSize(
        _In_ ULONG Kind) const;

    const BYTE *
    RvaToPointer(
        _In_ const BYTE *Base,
        _In_ SIZE_T Size,
        _In_ ULONG Rva,
        _In_ ULONG Length) const;

    HANDLE m_File;
    HANDLE m_Mapping;
    const BYTE *m_View;
    BYTE *m_Copy;
    BOOL m_IsPe;
    DWORD m_PeKind;
    DWORD m_Machine;

    const BYTE *m_Root;
    ULONG m_RootSize;
    PCSTR m_Version;
    MD_STREAM m_Streams[16];
    ULONG m_StreamCount;

    const BYTE *m_StringHeap;
    ULONG m_StringSize;
    const BYTE *m_BlobHeap;
    ULONG m_BlobSize;
    const BYTE *m_GuidHeap;
    ULONG m_GuidSize;
    const BYTE *m_UserStringHeap;
    ULONG m_UserStringSize;

    UCHAR m_SchemaMajor;
    UCHAR m_SchemaMinor;
    UCHAR m_HeapFlags;
    ULONGLONG m_Sorted;
    MD_TABLE m_Tables[MdTableCount];

    /* Typedef rids chained by name hash, for FindTypeDefByName */
    ULONG *m_TypeBuckets;
    ULONG *m_TypeNext;
    ULONG m_TypeBucketCount;
};

/* Converts a UTF-8 heap string into a caller buffer the way every name getter does */
HRESULT
MdCopyName(
    _In_ PCSTR Source,
    _Out_writes_opt_(Cch) LPWSTR Buffer,
    _In_ ULONG Cch,
    _Out_opt_ ULONG *Needed);

/* Builds "Namespace.Name" into a caller buffer */
HRESULT
MdCopyFullName(
    _In_ PCSTR Namespace,
    _In_ PCSTR Name,
    _Out_writes_opt_(Cch) LPWSTR Buffer,
    _In_ ULONG Cch,
    _Out_opt_ ULONG *Needed);

/* UTF-16 to UTF-8 for names passed in; the result is freed with MdFree */
PSTR
MdToUtf8(
    _In_ PCWSTR Source);

VOID
MdFree(
    _In_opt_ PVOID Memory);

/* Splits "A.B.C" into "A.B" and "C" in place */
VOID
MdSplitName(
    _Inout_ PSTR FullName,
    _Out_ PCSTR *Namespace,
    _Out_ PCSTR *Name);

/* The scope object: one opened metadata file */
class MdScope : public IMetaDataImport2, public IMetaDataAssemblyImport, public IMetaDataTables2
{
public:
    MdScope();
    virtual ~MdScope();

    HRESULT
    Open(
        _In_opt_ PCWSTR Path,
        _In_opt_ const void *Data,
        _In_ ULONG Size,
        _In_ DWORD Flags);

    PCWSTR Path() const { return m_Path; }
    DWORD OpenFlags() const { return m_Flags; }

    /* IUnknown */
    STDMETHODIMP
    QueryInterface(
        REFIID riid,
        void **ppv) override;

    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    /* IMetaDataImport */
    STDMETHODIMP_(void)
    CloseEnum(
        HCORENUM hEnum) override;

    STDMETHODIMP
    CountEnum(
        HCORENUM hEnum,
        ULONG *pulCount) override;

    STDMETHODIMP
    ResetEnum(
        HCORENUM hEnum,
        ULONG ulPos) override;

    STDMETHODIMP
    EnumTypeDefs(
        HCORENUM *phEnum,
        mdTypeDef *rTypeDefs,
        ULONG cMax,
        ULONG *pcTypeDefs) override;

    STDMETHODIMP
    EnumInterfaceImpls(
        HCORENUM *phEnum,
        mdTypeDef td,
        mdInterfaceImpl *rImpls,
        ULONG cMax,
        ULONG *pcImpls) override;

    STDMETHODIMP
    EnumTypeRefs(
        HCORENUM *phEnum,
        mdTypeRef *rTypeRefs,
        ULONG cMax,
        ULONG *pcTypeRefs) override;

    STDMETHODIMP
    FindTypeDefByName(
        LPCWSTR szTypeDef,
        mdToken tkEnclosingClass,
        mdTypeDef *ptd) override;

    STDMETHODIMP
    GetScopeProps(
        LPWSTR szName,
        ULONG cchName,
        ULONG *pchName,
        GUID *pmvid) override;

    STDMETHODIMP
    GetModuleFromScope(
        mdModule *pmd) override;

    STDMETHODIMP
    GetTypeDefProps(
        mdTypeDef td,
        LPWSTR szTypeDef,
        ULONG cchTypeDef,
        ULONG *pchTypeDef,
        DWORD *pdwTypeDefFlags,
        mdToken *ptkExtends) override;

    STDMETHODIMP
    GetInterfaceImplProps(
        mdInterfaceImpl iiImpl,
        mdTypeDef *pClass,
        mdToken *ptkIface) override;

    STDMETHODIMP
    GetTypeRefProps(
        mdTypeRef tr,
        mdToken *ptkResolutionScope,
        LPWSTR szName,
        ULONG cchName,
        ULONG *pchName) override;

    STDMETHODIMP
    ResolveTypeRef(
        mdTypeRef tr,
        REFIID riid,
        IUnknown **ppIScope,
        mdTypeDef *ptd) override;

    STDMETHODIMP
    EnumMembers(
        HCORENUM *phEnum,
        mdTypeDef cl,
        mdToken *rMembers,
        ULONG cMax,
        ULONG *pcTokens) override;

    STDMETHODIMP
    EnumMembersWithName(
        HCORENUM *phEnum,
        mdTypeDef cl,
        LPCWSTR szName,
        mdToken *rMembers,
        ULONG cMax,
        ULONG *pcTokens) override;

    STDMETHODIMP
    EnumMethods(
        HCORENUM *phEnum,
        mdTypeDef cl,
        mdMethodDef *rMethods,
        ULONG cMax,
        ULONG *pcTokens) override;

    STDMETHODIMP
    EnumMethodsWithName(
        HCORENUM *phEnum,
        mdTypeDef cl,
        LPCWSTR szName,
        mdMethodDef *rMethods,
        ULONG cMax,
        ULONG *pcTokens) override;

    STDMETHODIMP
    EnumFields(
        HCORENUM *phEnum,
        mdTypeDef cl,
        mdFieldDef *rFields,
        ULONG cMax,
        ULONG *pcTokens) override;

    STDMETHODIMP
    EnumFieldsWithName(
        HCORENUM *phEnum,
        mdTypeDef cl,
        LPCWSTR szName,
        mdFieldDef *rFields,
        ULONG cMax,
        ULONG *pcTokens) override;

    STDMETHODIMP
    EnumParams(
        HCORENUM *phEnum,
        mdMethodDef mb,
        mdParamDef *rParams,
        ULONG cMax,
        ULONG *pcTokens) override;

    STDMETHODIMP
    EnumMemberRefs(
        HCORENUM *phEnum,
        mdToken tkParent,
        mdMemberRef *rMemberRefs,
        ULONG cMax,
        ULONG *pcTokens) override;

    STDMETHODIMP
    EnumMethodImpls(
        HCORENUM *phEnum,
        mdTypeDef td,
        mdToken *rMethodBody,
        mdToken *rMethodDecl,
        ULONG cMax,
        ULONG *pcTokens) override;

    STDMETHODIMP
    EnumPermissionSets(
        HCORENUM *phEnum,
        mdToken tk,
        DWORD dwActions,
        mdPermission *rPermission,
        ULONG cMax,
        ULONG *pcTokens) override;

    STDMETHODIMP
    FindMember(
        mdTypeDef td,
        LPCWSTR szName,
        PCCOR_SIGNATURE pvSigBlob,
        ULONG cbSigBlob,
        mdToken *pmb) override;

    STDMETHODIMP
    FindMethod(
        mdTypeDef td,
        LPCWSTR szName,
        PCCOR_SIGNATURE pvSigBlob,
        ULONG cbSigBlob,
        mdMethodDef *pmb) override;

    STDMETHODIMP
    FindField(
        mdTypeDef td,
        LPCWSTR szName,
        PCCOR_SIGNATURE pvSigBlob,
        ULONG cbSigBlob,
        mdFieldDef *pmb) override;

    STDMETHODIMP
    FindMemberRef(
        mdTypeRef td,
        LPCWSTR szName,
        PCCOR_SIGNATURE pvSigBlob,
        ULONG cbSigBlob,
        mdMemberRef *pmr) override;

    STDMETHODIMP
    GetMethodProps(
        mdMethodDef mb,
        mdTypeDef *pClass,
        LPWSTR szMethod,
        ULONG cchMethod,
        ULONG *pchMethod,
        DWORD *pdwAttr,
        PCCOR_SIGNATURE *ppvSigBlob,
        ULONG *pcbSigBlob,
        ULONG *pulCodeRVA,
        DWORD *pdwImplFlags) override;

    STDMETHODIMP
    GetMemberRefProps(
        mdMemberRef mr,
        mdToken *ptk,
        LPWSTR szMember,
        ULONG cchMember,
        ULONG *pchMember,
        PCCOR_SIGNATURE *ppvSigBlob,
        ULONG *pbSig) override;

    STDMETHODIMP
    EnumProperties(
        HCORENUM *phEnum,
        mdTypeDef td,
        mdProperty *rProperties,
        ULONG cMax,
        ULONG *pcProperties) override;

    STDMETHODIMP
    EnumEvents(
        HCORENUM *phEnum,
        mdTypeDef td,
        mdEvent *rEvents,
        ULONG cMax,
        ULONG *pcEvents) override;

    STDMETHODIMP
    GetEventProps(
        mdEvent ev,
        mdTypeDef *pClass,
        LPWSTR szEvent,
        ULONG cchEvent,
        ULONG *pchEvent,
        DWORD *pdwEventFlags,
        mdToken *ptkEventType,
        mdMethodDef *pmdAddOn,
        mdMethodDef *pmdRemoveOn,
        mdMethodDef *pmdFire,
        mdMethodDef *rmdOtherMethod,
        ULONG cMax,
        ULONG *pcOtherMethod) override;

    STDMETHODIMP
    EnumMethodSemantics(
        HCORENUM *phEnum,
        mdMethodDef mb,
        mdToken *rEventProp,
        ULONG cMax,
        ULONG *pcEventProp) override;

    STDMETHODIMP
    GetMethodSemantics(
        mdMethodDef mb,
        mdToken tkEventProp,
        DWORD *pdwSemanticsFlags) override;

    STDMETHODIMP
    GetClassLayout(
        mdTypeDef td,
        DWORD *pdwPackSize,
        COR_FIELD_OFFSET *rFieldOffset,
        ULONG cMax,
        ULONG *pcFieldOffset,
        ULONG *pulClassSize) override;

    STDMETHODIMP
    GetFieldMarshal(
        mdToken tk,
        PCCOR_SIGNATURE *ppvNativeType,
        ULONG *pcbNativeType) override;

    STDMETHODIMP
    GetRVA(
        mdToken tk,
        ULONG *pulCodeRVA,
        DWORD *pdwImplFlags) override;

    STDMETHODIMP
    GetPermissionSetProps(
        mdPermission pm,
        DWORD *pdwAction,
        const void **ppvPermission,
        ULONG *pcbPermission) override;

    STDMETHODIMP
    GetSigFromToken(
        mdSignature mdSig,
        PCCOR_SIGNATURE *ppvSig,
        ULONG *pcbSig) override;

    STDMETHODIMP
    GetModuleRefProps(
        mdModuleRef mur,
        LPWSTR szName,
        ULONG cchName,
        ULONG *pchName) override;

    STDMETHODIMP
    EnumModuleRefs(
        HCORENUM *phEnum,
        mdModuleRef *rModuleRefs,
        ULONG cmax,
        ULONG *pcModuleRefs) override;

    STDMETHODIMP
    GetTypeSpecFromToken(
        mdTypeSpec typespec,
        PCCOR_SIGNATURE *ppvSig,
        ULONG *pcbSig) override;

    STDMETHODIMP
    GetNameFromToken(
        mdToken tk,
        MDUTF8CSTR *pszUtf8NamePtr) override;

    STDMETHODIMP
    EnumUnresolvedMethods(
        HCORENUM *phEnum,
        mdToken *rMethods,
        ULONG cMax,
        ULONG *pcTokens) override;

    STDMETHODIMP
    GetUserString(
        mdString stk,
        LPWSTR szString,
        ULONG cchString,
        ULONG *pchString) override;

    STDMETHODIMP
    GetPinvokeMap(
        mdToken tk,
        DWORD *pdwMappingFlags,
        LPWSTR szImportName,
        ULONG cchImportName,
        ULONG *pchImportName,
        mdModuleRef *pmrImportDLL) override;

    STDMETHODIMP
    EnumSignatures(
        HCORENUM *phEnum,
        mdSignature *rSignatures,
        ULONG cmax,
        ULONG *pcSignatures) override;

    STDMETHODIMP
    EnumTypeSpecs(
        HCORENUM *phEnum,
        mdTypeSpec *rTypeSpecs,
        ULONG cmax,
        ULONG *pcTypeSpecs) override;

    STDMETHODIMP
    EnumUserStrings(
        HCORENUM *phEnum,
        mdString *rStrings,
        ULONG cmax,
        ULONG *pcStrings) override;

    STDMETHODIMP
    GetParamForMethodIndex(
        mdMethodDef md,
        ULONG ulParamSeq,
        mdParamDef *ppd) override;

    STDMETHODIMP
    EnumCustomAttributes(
        HCORENUM *phEnum,
        mdToken tk,
        mdToken tkType,
        mdCustomAttribute *rCustomAttributes,
        ULONG cMax,
        ULONG *pcCustomAttributes) override;

    STDMETHODIMP
    GetCustomAttributeProps(
        mdCustomAttribute cv,
        mdToken *ptkObj,
        mdToken *ptkType,
        const void **ppBlob,
        ULONG *pcbSize) override;

    STDMETHODIMP
    FindTypeRef(
        mdToken tkResolutionScope,
        LPCWSTR szName,
        mdTypeRef *ptr) override;

    STDMETHODIMP
    GetMemberProps(
        mdToken mb,
        mdTypeDef *pClass,
        LPWSTR szMember,
        ULONG cchMember,
        ULONG *pchMember,
        DWORD *pdwAttr,
        PCCOR_SIGNATURE *ppvSigBlob,
        ULONG *pcbSigBlob,
        ULONG *pulCodeRVA,
        DWORD *pdwImplFlags,
        DWORD *pdwCPlusTypeFlag,
        UVCP_CONSTANT *ppValue,
        ULONG *pcchValue) override;

    STDMETHODIMP
    GetFieldProps(
        mdFieldDef mb,
        mdTypeDef *pClass,
        LPWSTR szField,
        ULONG cchField,
        ULONG *pchField,
        DWORD *pdwAttr,
        PCCOR_SIGNATURE *ppvSigBlob,
        ULONG *pcbSigBlob,
        DWORD *pdwCPlusTypeFlag,
        UVCP_CONSTANT *ppValue,
        ULONG *pcchValue) override;

    STDMETHODIMP
    GetPropertyProps(
        mdProperty prop,
        mdTypeDef *pClass,
        LPWSTR szProperty,
        ULONG cchProperty,
        ULONG *pchProperty,
        DWORD *pdwPropFlags,
        PCCOR_SIGNATURE *ppvSig,
        ULONG *pbSig,
        DWORD *pdwCPlusTypeFlag,
        UVCP_CONSTANT *ppDefaultValue,
        ULONG *pcchDefaultValue,
        mdMethodDef *pmdSetter,
        mdMethodDef *pmdGetter,
        mdMethodDef *rmdOtherMethod,
        ULONG cMax,
        ULONG *pcOtherMethod) override;

    STDMETHODIMP
    GetParamProps(
        mdParamDef tk,
        mdMethodDef *pmd,
        ULONG *pulSequence,
        LPWSTR szName,
        ULONG cchName,
        ULONG *pchName,
        DWORD *pdwAttr,
        DWORD *pdwCPlusTypeFlag,
        UVCP_CONSTANT *ppValue,
        ULONG *pcchValue) override;

    STDMETHODIMP
    GetCustomAttributeByName(
        mdToken tkObj,
        LPCWSTR szName,
        const void **ppData,
        ULONG *pcbData) override;

    STDMETHODIMP_(BOOL)
    IsValidToken(
        mdToken tk) override;

    STDMETHODIMP
    GetNestedClassProps(
        mdTypeDef tdNestedClass,
        mdTypeDef *ptdEnclosingClass) override;

    STDMETHODIMP
    GetNativeCallConvFromSig(
        const void *pvSig,
        ULONG cbSig,
        ULONG *pCallConv) override;

    STDMETHODIMP
    IsGlobal(
        mdToken pd,
        int *pbGlobal) override;

    /* IMetaDataImport2 */
    STDMETHODIMP
    EnumGenericParams(
        HCORENUM *phEnum,
        mdToken tk,
        mdGenericParam *rGenericParams,
        ULONG cMax,
        ULONG *pcGenericParams) override;

    STDMETHODIMP
    GetGenericParamProps(
        mdGenericParam gp,
        ULONG *pulParamSeq,
        DWORD *pdwParamFlags,
        mdToken *ptOwner,
        DWORD *reserved,
        LPWSTR wzname,
        ULONG cchName,
        ULONG *pchName) override;

    STDMETHODIMP
    GetMethodSpecProps(
        mdMethodSpec mi,
        mdToken *tkParent,
        PCCOR_SIGNATURE *ppvSigBlob,
        ULONG *pcbSigBlob) override;

    STDMETHODIMP
    EnumGenericParamConstraints(
        HCORENUM *phEnum,
        mdGenericParam tk,
        mdGenericParamConstraint *rGenericParamConstraints,
        ULONG cMax,
        ULONG *pcGenericParamConstraints) override;

    STDMETHODIMP
    GetGenericParamConstraintProps(
        mdGenericParamConstraint gpc,
        mdGenericParam *ptGenericParam,
        mdToken *ptkConstraintType) override;

    STDMETHODIMP
    GetPEKind(
        DWORD *pdwPEKind,
        DWORD *pdwMachine) override;

    STDMETHODIMP
    GetVersionString(
        LPWSTR pwzBuf,
        DWORD ccBufSize,
        DWORD *pccBufSize) override;

    STDMETHODIMP
    EnumMethodSpecs(
        HCORENUM *phEnum,
        mdToken tk,
        mdMethodSpec *rMethodSpecs,
        ULONG cMax,
        ULONG *pcMethodSpecs) override;

    /* IMetaDataAssemblyImport */
    STDMETHODIMP
    GetAssemblyProps(
        mdAssembly mda,
        const void **ppbPublicKey,
        ULONG *pcbPublicKey,
        ULONG *pulHashAlgId,
        LPWSTR szName,
        ULONG cchName,
        ULONG *pchName,
        ASSEMBLYMETADATA *pMetaData,
        DWORD *pdwAssemblyFlags) override;

    STDMETHODIMP
    GetAssemblyRefProps(
        mdAssemblyRef mdar,
        const void **ppbPublicKeyOrToken,
        ULONG *pcbPublicKeyOrToken,
        LPWSTR szName,
        ULONG cchName,
        ULONG *pchName,
        ASSEMBLYMETADATA *pMetaData,
        const void **ppbHashValue,
        ULONG *pcbHashValue,
        DWORD *pdwAssemblyRefFlags) override;

    STDMETHODIMP
    GetFileProps(
        mdFile mdf,
        LPWSTR szName,
        ULONG cchName,
        ULONG *pchName,
        const void **ppbHashValue,
        ULONG *pcbHashValue,
        DWORD *pdwFileFlags) override;

    STDMETHODIMP
    GetExportedTypeProps(
        mdExportedType mdct,
        LPWSTR szName,
        ULONG cchName,
        ULONG *pchName,
        mdToken *ptkImplementation,
        mdTypeDef *ptkTypeDef,
        DWORD *pdwExportedTypeFlags) override;

    STDMETHODIMP
    GetManifestResourceProps(
        mdManifestResource mdmr,
        LPWSTR szName,
        ULONG cchName,
        ULONG *pchName,
        mdToken *ptkImplementation,
        DWORD *pdwOffset,
        DWORD *pdwResourceFlags) override;

    STDMETHODIMP
    EnumAssemblyRefs(
        HCORENUM *phEnum,
        mdAssemblyRef *rAssemblyRefs,
        ULONG cMax,
        ULONG *pcTokens) override;

    STDMETHODIMP
    EnumFiles(
        HCORENUM *phEnum,
        mdFile *rFiles,
        ULONG cMax,
        ULONG *pcTokens) override;

    STDMETHODIMP
    EnumExportedTypes(
        HCORENUM *phEnum,
        mdExportedType *rExportedTypes,
        ULONG cMax,
        ULONG *pcTokens) override;

    STDMETHODIMP
    EnumManifestResources(
        HCORENUM *phEnum,
        mdManifestResource *rManifestResources,
        ULONG cMax,
        ULONG *pcTokens) override;

    STDMETHODIMP
    GetAssemblyFromScope(
        mdAssembly *ptkAssembly) override;

    STDMETHODIMP
    FindExportedTypeByName(
        LPCWSTR szName,
        mdToken mdtExportedType,
        mdExportedType *ptkExportedType) override;

    STDMETHODIMP
    FindManifestResourceByName(
        LPCWSTR szName,
        mdManifestResource *ptkManifestResource) override;

    STDMETHODIMP
    FindAssembliesByName(
        LPCWSTR szAppBase,
        LPCWSTR szPrivateBin,
        LPCWSTR szAssemblyName,
        IUnknown **ppIUnk,
        ULONG cMax,
        ULONG *pcAssemblies) override;

    /* IMetaDataTables */
    STDMETHODIMP
    GetStringHeapSize(
        ULONG *pcbStrings) override;

    STDMETHODIMP
    GetBlobHeapSize(
        ULONG *pcbBlobs) override;

    STDMETHODIMP
    GetGuidHeapSize(
        ULONG *pcbGuids) override;

    STDMETHODIMP
    GetUserStringHeapSize(
        ULONG *pcbBlobs) override;

    STDMETHODIMP
    GetNumTables(
        ULONG *pcTables) override;

    STDMETHODIMP
    GetTableIndex(
        ULONG token,
        ULONG *pixTbl) override;

    STDMETHODIMP
    GetTableInfo(
        ULONG ixTbl,
        ULONG *pcbRow,
        ULONG *pcRows,
        ULONG *pcCols,
        ULONG *piKey,
        const char **ppName) override;

    STDMETHODIMP
    GetColumnInfo(
        ULONG ixTbl,
        ULONG ixCol,
        ULONG *poCol,
        ULONG *pcbCol,
        ULONG *pType,
        const char **ppName) override;

    STDMETHODIMP
    GetCodedTokenInfo(
        ULONG ixCdTkn,
        ULONG *pcTokens,
        ULONG **ppTokens,
        const char **ppName) override;

    STDMETHODIMP
    GetRow(
        ULONG ixTbl,
        ULONG rid,
        void **ppRow) override;

    STDMETHODIMP
    GetColumn(
        ULONG ixTbl,
        ULONG ixCol,
        ULONG rid,
        ULONG *pVal) override;

    STDMETHODIMP
    GetString(
        ULONG ixString,
        const char **ppString) override;

    STDMETHODIMP
    GetBlob(
        ULONG ixBlob,
        ULONG *pcbData,
        const void **ppData) override;

    STDMETHODIMP
    GetGuid(
        ULONG ixGuid,
        const GUID **ppGUID) override;

    STDMETHODIMP
    GetUserString(
        ULONG ixUserString,
        ULONG *pcbData,
        const void **ppData) override;

    STDMETHODIMP
    GetNextString(
        ULONG ixString,
        ULONG *pNext) override;

    STDMETHODIMP
    GetNextBlob(
        ULONG ixBlob,
        ULONG *pNext) override;

    STDMETHODIMP
    GetNextGuid(
        ULONG ixGuid,
        ULONG *pNext) override;

    STDMETHODIMP
    GetNextUserString(
        ULONG ixUserString,
        ULONG *pNext) override;

    /* IMetaDataTables2 */
    STDMETHODIMP
    GetMetaDataStorage(
        const void **ppvMd,
        ULONG *pcbMd) override;

    STDMETHODIMP
    GetMetaDataStreamInfo(
        ULONG ix,
        const char **ppchName,
        const void **ppv,
        ULONG *pcb) override;

private:
    HRESULT
    EnumChildren(
        _Inout_ HCORENUM *Enum,
        _In_ mdTypeDef Type,
        _In_ ULONG ListColumn,
        _In_ ULONG ChildTable,
        _In_ BOOL ByName,
        _In_opt_ PCSTR Name,
        _In_ ULONG NameColumn,
        _In_ USHORT DeletedFlag,
        _Out_writes_opt_(Max) mdToken *Tokens,
        _In_ ULONG Max,
        _Out_opt_ ULONG *Fetched);

    HRESULT
    EnumKeyed(
        _Inout_ HCORENUM *Enum,
        _In_ ULONG TokenType,
        _In_ ULONG Table,
        _In_ ULONG Column,
        _In_ ULONG Value,
        _Out_writes_opt_(Max) mdToken *Tokens,
        _In_ ULONG Max,
        _Out_opt_ ULONG *Fetched);

    HRESULT
    EnumAll(
        _Inout_ HCORENUM *Enum,
        _In_ ULONG Table,
        _Out_writes_opt_(Max) mdToken *Tokens,
        _In_ ULONG Max,
        _Out_opt_ ULONG *Fetched);

    HRESULT
    EnumMapped(
        _Inout_ HCORENUM *Enum,
        _In_ mdTypeDef Type,
        _In_ ULONG MapTable,
        _In_ ULONG ChildTable,
        _Out_writes_opt_(Max) mdToken *Tokens,
        _In_ ULONG Max,
        _Out_opt_ ULONG *Fetched);

    HRESULT
    FindMethodUtf8(
        _In_ mdTypeDef Type,
        _In_ PCSTR Name,
        _In_reads_bytes_opt_(SigSize) PCCOR_SIGNATURE Sig,
        _In_ ULONG SigSize,
        _Out_ mdMethodDef *Method);

    BOOL UsesMemberIndex() const;

    HRESULT
    FindMemberIndexed(
        _In_ mdTypeDef Type,
        _In_ PCSTR Name,
        _In_reads_bytes_opt_(SigSize) PCCOR_SIGNATURE Sig,
        _In_ ULONG SigSize,
        _Out_ mdToken *Member);

    HRESULT
    FindFieldUtf8(
        _In_ mdTypeDef Type,
        _In_ PCSTR Name,
        _In_reads_bytes_opt_(SigSize) PCCOR_SIGNATURE Sig,
        _In_ ULONG SigSize,
        _Out_ mdFieldDef *Field);

    HRESULT
    GetConstant(
        _In_ mdToken Parent,
        _Out_opt_ DWORD *Type,
        _Out_opt_ UVCP_CONSTANT *Value,
        _Out_opt_ ULONG *Chars);

    HRESULT
    GetAttributeTypeName(
        _In_ mdToken Type,
        _Out_ PCSTR *Namespace,
        _Out_ PCSTR *Name);

    BOOL HasGenerics() const;

    LONG m_Refs;
    DWORD m_Flags;
    PWSTR m_Path;
    BOOL m_Cached;
    MdImage m_Image;
};

/* Read-only open cache shared by every dispenser */
HRESULT
MdCacheFind(
    _In_ PCWSTR Path,
    _Out_ MdScope **Scope);

VOID
MdCacheAdd(
    _In_ MdScope *Scope);

BOOL
MdCacheRemove(
    _In_ MdScope *Scope);

VOID
MdCacheLockExclusive();

VOID
MdCacheUnlockExclusive();

VOID
MdCacheInitialize();

VOID
MdCacheShutdown();

/* Signature helpers */
ULONG
MdSigUncompress(
    _In_reads_bytes_(Size) const BYTE *Data,
    _In_ ULONG Size,
    _Out_ ULONG *Value);
