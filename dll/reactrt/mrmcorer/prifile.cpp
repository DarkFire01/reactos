/*
 * PROJECT:     ReactOS Modern Resource Technology
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Reader for PRI resource index files
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "mrmcorer.hpp"

#include <cstring>

/*
 * Layout notes are in WinRTRef/pri-format.md. Every count and offset read from the file is checked
 * against the bytes that are really there before it is used.
 */

namespace
{
    constexpr UINT32 PriFileTrailerTag = 0xDEFFFADE;
    constexpr UINT32 PriSectionTrailerTag = 0xDEF5FADE;
    constexpr size_t PriHeaderSize = 32;
    constexpr size_t PriEntrySize = 32;

    constexpr char SectionDescriptor[] = "[mrm_pridescex]";
    constexpr char SectionSchema[] = "[mrm_hschema]  ";
    constexpr char SectionSchemaEx[] = "[mrm_hschemaex] ";
    constexpr char SectionChoices[] = "[mrm_decn_info]";
    constexpr char SectionMap[] = "[mrm_res_map__]";
    constexpr char SectionMap2[] = "[mrm_res_map2_]";
    constexpr char SectionData[] = "[mrm_dataitem] ";
    constexpr char SectionFiles[] = "[def_file_list]";

    /* Name entry flags of the hierarchical names block */
    constexpr BYTE NameIsScope = 0x10;
    constexpr BYTE NameIsAscii = 0x20;

    /* Value types a map's type table can hold */
    enum STORED_VALUE
    {
        StoredUtf16 = 0,
        StoredUtf16Path,
        StoredBlob,
        StoredAscii,
        StoredUtf8,
        StoredAsciiPath,
        StoredUtf8Path
    };

    /* Bounds checked cursor over a byte range */
    class Cursor
    {
    public:
        Cursor() = default;

        Cursor(
            _In_ const BYTE *Data,
            _In_ size_t Size) : m_Data(Data), m_Size(Size)
        {
        }

        bool Ok() const noexcept { return m_Ok; }
        size_t Offset() const noexcept { return m_Offset; }
        size_t Left() const noexcept { return m_Ok ? m_Size - m_Offset : 0; }

        const BYTE *
        Take(
            _In_ size_t Bytes) noexcept
        {
            if (!m_Ok || Bytes > m_Size - m_Offset)
            {
                m_Ok = false;
                return nullptr;
            }
            const BYTE *Start = m_Data + m_Offset;
            m_Offset += Bytes;
            return Start;
        }

        /* Takes Count records of Width bytes, failing on overflow */
        const BYTE *
        TakeArray(
            _In_ size_t Count,
            _In_ size_t Width) noexcept
        {
            if (Count && Width > SIZE_MAX / Count)
            {
                m_Ok = false;
                return nullptr;
            }
            return Take(Count * Width);
        }

        void
        Align4() noexcept
        {
            const size_t Pad = (4 - (m_Offset & 3)) & 3;
            if (Pad <= Left())
                m_Offset += Pad;
        }

    private:
        const BYTE *m_Data = nullptr;
        size_t m_Size = 0;
        size_t m_Offset = 0;
        bool m_Ok = true;
    };

    template <class T>
    T
    Get(
        _In_ const BYTE *Base,
        _In_ size_t Offset)
    {
        T Value;
        memcpy(&Value, Base + Offset, sizeof(Value));
        return Value;
    }

    bool
    SameTag(
        _In_ const BYTE *Bytes,
        _In_ const char *Tag)
    {
        /* Tags are 16 bytes; the shorter names end in a NUL */
        char Padded[16] = {};
        memcpy(Padded, Tag, strlen(Tag));
        return memcmp(Bytes, Padded, sizeof(Padded)) == 0;
    }

    std::wstring
    Widen(
        _In_ const BYTE *Bytes,
        _In_ size_t Length,
        _In_ UINT CodePage)
    {
        std::wstring Text;
        if (!Length)
            return Text;
        const int Chars = MultiByteToWideChar(CodePage, 0, reinterpret_cast<const char *>(Bytes), static_cast<int>(Length), nullptr, 0);
        if (Chars <= 0)
            return Text;
        Text.resize(Chars);
        MultiByteToWideChar(CodePage, 0, reinterpret_cast<const char *>(Bytes), static_cast<int>(Length), Text.data(), Chars);
        return Text;
    }

    void
    TrimNulls(
        _Inout_ std::wstring &Text)
    {
        while (!Text.empty() && Text.back() == L'\0')
            Text.pop_back();
    }

    struct SECTION
    {
        const BYTE *Tag;
        const BYTE *Body;
        size_t Size;
    };

    /* One node of a map's name tree */
    struct NAME_NODE
    {
        UINT Parent;
        UINT Index;
        UINT NameOffset;
        UINT NameLength;
        BYTE Flags;
    };

    struct NAME_SCOPE
    {
        UINT Node;
        UINT ChildCount;
        UINT FirstChild;
    };

    /* Scopes and items of a map, the hierarchical names block */
    struct NAME_TREE
    {
        std::wstring Name;
        std::wstring UniqueName;
        std::vector<NAME_NODE> Nodes;
        std::vector<NAME_SCOPE> Scopes;
        std::vector<UINT> Items;
        const WCHAR *Unicode = nullptr;
        size_t UnicodeChars = 0;
        const BYTE *Ascii = nullptr;
        size_t AsciiBytes = 0;
    };

    struct CHOICE_QUALIFIER
    {
        UINT Kind;
        UINT Priority;
        UINT Fallback;
        std::wstring_view Value;
    };

    /* The qualifiers, qualifier sets and decisions of a decision info section */
    struct CHOICE_TABLE
    {
        std::vector<CHOICE_QUALIFIER> Qualifiers;
        std::vector<std::pair<UINT, UINT>> Sets;
        std::vector<std::pair<UINT, UINT>> Decisions;
        std::vector<UINT16> Links;
    };

    /* A resource map: names, decisions and candidate records */
    struct MAP_INFO
    {
        UINT Section;
        UINT TreeSection;
        UINT ChoiceSection;
        std::vector<UINT> ValueTypes;
        std::vector<std::pair<UINT, UINT>> ItemLinks;
        std::vector<std::pair<UINT, UINT>> Groups;
        std::vector<std::pair<UINT, UINT>> Infos;
        const BYTE *Candidates = nullptr;
        size_t CandidateCount = 0;
        size_t CandidateWidth = 8;
        const BYTE *Data = nullptr;
        size_t DataBytes = 0;
    };
}

struct PriFile::Impl
{
    HANDLE Mapping = nullptr;
    const BYTE *View = nullptr;
    size_t Size = 0;
    std::vector<SECTION> Sections;
    std::vector<MAP_INFO> Maps;
    UINT PrimaryMap = 0;
    UINT16 DescriptorFlags = 0;
    bool HasDataOnly = false;
    std::vector<std::unique_ptr<NAME_TREE>> Trees;
    std::vector<std::unique_ptr<CHOICE_TABLE>> Choices;
    std::vector<std::wstring> ReferencedFiles;
    mutable std::mutex Lock;
    mutable std::vector<std::shared_ptr<PriFile>> Referenced;

    HRESULT Load();

    HRESULT
    LoadTree(
        _In_ UINT Section);

    HRESULT
    LoadChoices(
        _In_ UINT Section);

    HRESULT
    LoadMap(
        _In_ UINT Section,
        _Inout_ MAP_INFO &Map);

    HRESULT
    LoadFileList(
        _In_ UINT Section);

    HRESULT
    ReadData(
        _In_ UINT Section,
        _In_ UINT Item,
        _Out_ const BYTE **Bytes,
        _Out_ size_t *Length) const;

    HRESULT
    NameMatches(
        _In_ const NAME_TREE &Tree,
        _In_ const NAME_NODE &Node,
        _In_ std::wstring_view Segment,
        _Out_ bool *Same) const;

    HRESULT
    FindNode(
        _In_ const MAP_INFO &Map,
        _In_ std::span<const std::wstring> Segments,
        _Out_ const NAME_NODE **Found) const;

    const NAME_TREE *
    Tree(
        _In_ UINT Section) const
    {
        return Section < Trees.size() ? Trees[Section].get() : nullptr;
    }

    const CHOICE_TABLE *
    Choice(
        _In_ UINT Section) const
    {
        return Section < Choices.size() ? Choices[Section].get() : nullptr;
    }
};

PriFile::~PriFile()
{
    if (m_Impl)
    {
        if (m_Impl->View)
            UnmapViewOfFile(m_Impl->View);
        if (m_Impl->Mapping)
            CloseHandle(m_Impl->Mapping);
    }
}

HRESULT
PriFile::Open(
    _In_ const std::wstring &Path,
    _Out_ std::shared_ptr<PriFile> &File)
{
    File.reset();

    HANDLE Handle = CreateFileW(Path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (Handle == INVALID_HANDLE_VALUE)
        return MrmError(GetLastError());

    LARGE_INTEGER Size;
    if (!GetFileSizeEx(Handle, &Size))
    {
        const DWORD Error = GetLastError();
        CloseHandle(Handle);
        return MrmError(Error);
    }
    if (Size.QuadPart < static_cast<LONGLONG>(PriHeaderSize) || Size.QuadPart > 0x7FFFFFFF)
    {
        CloseHandle(Handle);
        return MrmError(ERROR_MRM_INVALID_PRI_FILE);
    }

    HANDLE Mapping = CreateFileMappingW(Handle, nullptr, PAGE_READONLY, 0, 0, nullptr);
    const DWORD MapError = GetLastError();
    CloseHandle(Handle);
    if (!Mapping)
        return MrmError(MapError);

    std::shared_ptr<PriFile> Created(new (std::nothrow) PriFile());
    if (!Created)
    {
        CloseHandle(Mapping);
        return E_OUTOFMEMORY;
    }
    Created->m_Impl.reset(new (std::nothrow) Impl());
    if (!Created->m_Impl)
    {
        CloseHandle(Mapping);
        return E_OUTOFMEMORY;
    }
    Created->m_Impl->Mapping = Mapping;
    Created->m_Impl->View = static_cast<const BYTE *>(MapViewOfFile(Mapping, FILE_MAP_READ, 0, 0, 0));
    if (!Created->m_Impl->View)
        return MrmError(GetLastError());
    Created->m_Impl->Size = static_cast<size_t>(Size.QuadPart);

    Created->m_Path = Path;
    const size_t Slash = Path.find_last_of(L"\\/");
    Created->m_Folder = Slash == std::wstring::npos ? std::wstring() : Path.substr(0, Slash);

    HRESULT Status;
    try
    {
        Status = Created->m_Impl->Load();
    }
    catch (const std::bad_alloc &)
    {
        Status = E_OUTOFMEMORY;
    }
    if (FAILED(Status))
        return Status;

    File = std::move(Created);
    return S_OK;
}

HRESULT
PriFile::Impl::Load()
{
    static const char *const Magics[] = { "mrm_pri0", "mrm_pri1", "mrm_pri2", "mrm_pri3", "mrm_prif" };
    bool Known = false;

    for (const char *Magic : Magics)
        Known = Known || memcmp(View, Magic, 8) == 0;
    if (!Known)
        return MrmError(ERROR_MRM_INVALID_PRI_FILE);

    const UINT32 Total = Get<UINT32>(View, 12);
    const UINT32 TableOffset = Get<UINT32>(View, 16);
    const UINT32 SectionStart = Get<UINT32>(View, 20);
    const UINT16 Count = Get<UINT16>(View, 24);
    if (Total > Size || Total < PriHeaderSize + 16)
        return MrmError(ERROR_MRM_INVALID_PRI_FILE);
    if (Get<UINT32>(View, Total - 16) != PriFileTrailerTag || memcmp(View + Total - 8, View, 8) != 0)
        return MrmError(ERROR_MRM_INVALID_PRI_FILE);
    if (TableOffset > Total || static_cast<size_t>(Count) * PriEntrySize > Total - TableOffset)
        return MrmError(ERROR_MRM_INVALID_PRI_FILE);

    Sections.resize(Count);
    for (UINT Index = 0; Index < Count; Index++)
    {
        const BYTE *Entry = View + TableOffset + Index * PriEntrySize;
        const UINT32 Offset = Get<UINT32>(Entry, 24);
        const UINT32 Length = Get<UINT32>(Entry, 28);
        const size_t Start = static_cast<size_t>(SectionStart) + Offset;

        if (Start > Total || Length > Total - Start || Length < PriHeaderSize + 8)
            return MrmError(ERROR_MRM_INVALID_PRI_FILE);
        const BYTE *Section = View + Start;
        if (memcmp(Section, Entry, 16) != 0 || Get<UINT32>(Section, 24) != Length)
            return MrmError(ERROR_MRM_INVALID_PRI_FILE);
        if (Get<UINT32>(Section, Length - 8) != PriSectionTrailerTag || Get<UINT32>(Section, Length - 4) != Length)
            return MrmError(ERROR_MRM_INVALID_PRI_FILE);
        Sections[Index] = { Section, Section + PriHeaderSize, Length - PriHeaderSize - 8 };
    }

    Trees.resize(Count);
    Choices.resize(Count);

    /* The descriptor names the primary map; without one the first map is used */
    UINT PrimarySection = MAXUINT;
    for (UINT Index = 0; Index < Count; Index++)
    {
        const SECTION &Section = Sections[Index];
        if (SameTag(Section.Tag, SectionDescriptor) && Section.Size >= 20)
        {
            DescriptorFlags = Get<UINT16>(Section.Body, 0);
            const UINT16 Primary = Get<UINT16>(Section.Body, 12);
            if (Primary != 0xFFFF)
                PrimarySection = Primary;
        }
        else if (SameTag(Section.Tag, SectionFiles))
        {
            const HRESULT Status = LoadFileList(Index);
            if (FAILED(Status))
                return Status;
        }
    }

    for (UINT Index = 0; Index < Count; Index++)
    {
        const SECTION &Section = Sections[Index];
        if (!SameTag(Section.Tag, SectionMap) && !SameTag(Section.Tag, SectionMap2))
            continue;

        /* Resource packs name their schema by reference only; such a file is still read for its data items */
        MAP_INFO Map{};
        Map.Section = Index;
        if (FAILED(LoadMap(Index, Map)))
        {
            HasDataOnly = true;
            continue;
        }
        if (Index == PrimarySection)
            PrimaryMap = static_cast<UINT>(Maps.size());
        Maps.push_back(std::move(Map));
    }
    if (Maps.empty() && !HasDataOnly)
        return MrmError(ERROR_MRM_INVALID_PRI_FILE);
    return S_OK;
}

HRESULT
PriFile::Impl::LoadTree(
    _In_ UINT Index)
{
    if (Trees[Index])
        return S_OK;

    const SECTION &Section = Sections[Index];
    const bool Extended = SameTag(Section.Tag, SectionSchemaEx);
    if (!Extended && !SameTag(Section.Tag, SectionSchema))
        return MrmError(ERROR_MRM_INVALID_PRI_FILE);

    auto Tree = std::make_unique<NAME_TREE>();
    Cursor Read(Section.Body, Section.Size);
    const BYTE *Header = Read.Take(8);
    if (!Header)
        return MrmError(ERROR_MRM_INVALID_PRI_FILE);
    const UINT16 Versions = Get<UINT16>(Header, 0);
    const UINT16 UniqueChars = Get<UINT16>(Header, 2);
    const UINT16 NameChars = Get<UINT16>(Header, 4);
    if (Versions < 1 || UniqueChars < 2 || NameChars < 2)
        return MrmError(ERROR_MRM_INVALID_PRI_FILE);
    if (Extended)
        Read.Take(16);
    Read.TakeArray(Versions, 20);
    const BYTE *Unique = Read.TakeArray(UniqueChars, 2);
    const BYTE *Name = Read.TakeArray(NameChars, 2);
    if (!Read.Ok())
        return MrmError(ERROR_MRM_INVALID_PRI_FILE);
    Tree->UniqueName.assign(reinterpret_cast<const WCHAR *>(Unique), UniqueChars);
    Tree->Name.assign(reinterpret_cast<const WCHAR *>(Name), NameChars);
    TrimNulls(Tree->UniqueName);
    TrimNulls(Tree->Name);
    Read.Align4();

    /* The names block; the extended form adds the size of its ASCII name pool */
    const BYTE *Names = Read.Take(Extended ? 28 : 24);
    if (!Names)
        return MrmError(ERROR_MRM_INVALID_PRI_FILE);
    const bool Large = (Names[2] & 1) != 0;
    const UINT32 NodeCount = Get<UINT32>(Names, 4);
    const UINT32 ScopeCount = Get<UINT32>(Names, 8);
    const UINT32 ItemCount = Get<UINT32>(Names, 12);
    const UINT32 UnicodeChars = Get<UINT32>(Names, 16);
    const UINT32 AsciiBytes = Extended ? Get<UINT32>(Names, 24) : 0;
    if (static_cast<UINT64>(ScopeCount) + ItemCount > NodeCount || ScopeCount == 0)
        return MrmError(ERROR_MRM_INVALID_PRI_FILE);

    const BYTE *Nodes = Read.TakeArray(NodeCount, Large ? 20 : 12);
    const BYTE *Scopes = Read.TakeArray(ScopeCount, Large ? 16 : 8);
    const BYTE *Items = Read.TakeArray(ItemCount, Large ? 4 : 2);
    const BYTE *Unicode = Read.TakeArray(UnicodeChars, 2);
    const BYTE *Ascii = Read.Take(AsciiBytes);
    if (!Read.Ok())
        return MrmError(ERROR_MRM_INVALID_PRI_FILE);

    /* Name offsets past 16 bits keep their high part in the low nibble of the flags, or in a word of its own when large */
    Tree->Nodes.resize(NodeCount);
    for (UINT32 Node = 0; Node < NodeCount; Node++)
    {
        NAME_NODE &Out = Tree->Nodes[Node];
        if (Large)
        {
            const BYTE *Entry = Nodes + Node * 20;
            const UINT Offset = Get<UINT16>(Entry, 12) | (static_cast<UINT>(Get<UINT16>(Entry, 10)) << 16);
            Out = { Get<UINT32>(Entry, 0), Get<UINT32>(Entry, 16), Offset, Entry[8], Entry[9] };
        }
        else
        {
            const BYTE *Entry = Nodes + Node * 12;
            const UINT Offset = Get<UINT16>(Entry, 8) | (static_cast<UINT>(Entry[7] & 0x0F) << 16);
            Out = { Get<UINT16>(Entry, 0), Get<UINT16>(Entry, 10), Offset, Entry[6], static_cast<BYTE>(Entry[7] & 0xF0) };
        }
    }
    Tree->Scopes.resize(ScopeCount);
    for (UINT32 Scope = 0; Scope < ScopeCount; Scope++)
    {
        NAME_SCOPE &Out = Tree->Scopes[Scope];
        if (Large)
        {
            const BYTE *Entry = Scopes + Scope * 16;
            Out = { Get<UINT32>(Entry, 0), Get<UINT32>(Entry, 4), Get<UINT32>(Entry, 8) };
        }
        else
        {
            const BYTE *Entry = Scopes + Scope * 8;
            Out = { Get<UINT16>(Entry, 0), Get<UINT16>(Entry, 2), Get<UINT16>(Entry, 4) };
        }
        if (Out.Node >= NodeCount || Out.FirstChild > NodeCount || Out.ChildCount > NodeCount - Out.FirstChild)
            return MrmError(ERROR_MRM_INVALID_PRI_FILE);
    }
    Tree->Items.resize(ItemCount);
    for (UINT32 Item = 0; Item < ItemCount; Item++)
        Tree->Items[Item] = Large ? Get<UINT32>(Items, Item * 4) : Get<UINT16>(Items, Item * 2);

    Tree->Unicode = reinterpret_cast<const WCHAR *>(Unicode);
    Tree->UnicodeChars = UnicodeChars;
    Tree->Ascii = Ascii;
    Tree->AsciiBytes = AsciiBytes;
    Trees[Index] = std::move(Tree);
    return S_OK;
}

HRESULT
PriFile::Impl::LoadChoices(
    _In_ UINT Index)
{
    if (Choices[Index])
        return S_OK;

    const SECTION &Section = Sections[Index];
    if (!SameTag(Section.Tag, SectionChoices))
        return MrmError(ERROR_MRM_INVALID_PRI_FILE);

    Cursor Read(Section.Body, Section.Size);
    const BYTE *Header = Read.Take(12);
    if (!Header)
        return MrmError(ERROR_MRM_INVALID_PRI_FILE);
    const UINT16 BaseCount = Get<UINT16>(Header, 0);
    const UINT16 QualifierCount = Get<UINT16>(Header, 2);
    const UINT16 SetCount = Get<UINT16>(Header, 4);
    const UINT16 DecisionCount = Get<UINT16>(Header, 6);
    const UINT16 LinkCount = Get<UINT16>(Header, 8);
    const UINT16 LiteralChars = Get<UINT16>(Header, 10);

    const BYTE *Decisions = Read.TakeArray(DecisionCount, 4);
    const BYTE *Sets = Read.TakeArray(SetCount, 4);
    const BYTE *Qualifiers = Read.TakeArray(QualifierCount, 8);
    const BYTE *Bases = Read.TakeArray(BaseCount, 12);
    const BYTE *Links = Read.TakeArray(LinkCount, 2);
    const BYTE *Literals = Read.TakeArray(LiteralChars, 2);
    if (!Read.Ok())
        return MrmError(ERROR_MRM_INVALID_PRI_FILE);

    auto Table = std::make_unique<CHOICE_TABLE>();
    const WCHAR *Pool = reinterpret_cast<const WCHAR *>(Literals);

    Table->Qualifiers.resize(QualifierCount);
    for (UINT Qualifier = 0; Qualifier < QualifierCount; Qualifier++)
    {
        const BYTE *Entry = Qualifiers + Qualifier * 8;
        const UINT16 Base = Get<UINT16>(Entry, 0);
        if (Base >= BaseCount)
            return MrmError(ERROR_MRM_INVALID_PRI_FILE);

        const BYTE *BaseEntry = Bases + Base * 12;
        const UINT32 ValueOffset = Get<UINT32>(BaseEntry, 8);
        if (ValueOffset > LiteralChars)
            return MrmError(ERROR_MRM_INVALID_PRI_FILE);
        size_t ValueLength = 0;
        while (ValueOffset + ValueLength < LiteralChars && Pool[ValueOffset + ValueLength])
            ValueLength++;

        Table->Qualifiers[Qualifier] = { Get<UINT16>(BaseEntry, 2), Get<UINT16>(Entry, 2), Get<UINT16>(Entry, 4),
                                         std::wstring_view(Pool + ValueOffset, ValueLength) };
    }

    Table->Links.resize(LinkCount);
    for (UINT Link = 0; Link < LinkCount; Link++)
        Table->Links[Link] = Get<UINT16>(Links, Link * 2);

    Table->Sets.resize(SetCount);
    for (UINT Set = 0; Set < SetCount; Set++)
    {
        const UINT First = Get<UINT16>(Sets, Set * 4);
        const UINT Count = Get<UINT16>(Sets, Set * 4 + 2);
        if (First + Count > LinkCount)
            return MrmError(ERROR_MRM_INVALID_PRI_FILE);
        Table->Sets[Set] = { First, Count };
    }

    Table->Decisions.resize(DecisionCount);
    for (UINT Decision = 0; Decision < DecisionCount; Decision++)
    {
        const UINT First = Get<UINT16>(Decisions, Decision * 4);
        const UINT Count = Get<UINT16>(Decisions, Decision * 4 + 2);
        if (First + Count > LinkCount)
            return MrmError(ERROR_MRM_INVALID_PRI_FILE);
        Table->Decisions[Decision] = { First, Count };
    }

    Choices[Index] = std::move(Table);
    return S_OK;
}

HRESULT
PriFile::Impl::LoadMap(
    _In_ UINT Index,
    _Inout_ MAP_INFO &Map)
{
    const SECTION &Section = Sections[Index];
    Cursor Read(Section.Body, Section.Size);
    const BYTE *Header = Read.Take(32);
    if (!Header)
        return MrmError(ERROR_MRM_INVALID_PRI_FILE);

    const UINT16 EnvironmentBytes = Get<UINT16>(Header, 0);
    const UINT16 TreeSection = Get<UINT16>(Header, 4);
    const UINT16 TreeReferenceBytes = Get<UINT16>(Header, 6);
    const UINT16 ChoiceSection = Get<UINT16>(Header, 8);
    const UINT16 TypeCount = Get<UINT16>(Header, 10);
    const UINT16 LinkCount = Get<UINT16>(Header, 12);
    const UINT16 GroupCount = Get<UINT16>(Header, 14);
    const UINT16 InfoCount = Get<UINT16>(Header, 16);
    const UINT16 Flags = Get<UINT16>(Header, 18);
    const UINT32 CandidateCount = Get<UINT32>(Header, 20);
    const UINT32 DataBytes = Get<UINT32>(Header, 24);
    const UINT32 LargeBytes = Get<UINT32>(Header, 28);

    if (TreeSection >= Sections.size() || ChoiceSection >= Sections.size())
        return MrmError(ERROR_MRM_INVALID_PRI_FILE);
    Map.TreeSection = TreeSection;
    Map.ChoiceSection = ChoiceSection;

    Read.Take(EnvironmentBytes);
    Read.Take(TreeReferenceBytes);
    const BYTE *Types = Read.TakeArray(TypeCount, 8);
    const BYTE *Links = Read.TakeArray(LinkCount, 4);
    const BYTE *Groups = Read.TakeArray(GroupCount, 4);
    const BYTE *Infos = Read.TakeArray(InfoCount, 4);
    const BYTE *Large = Read.Take(LargeBytes);
    if (!Read.Ok())
        return MrmError(ERROR_MRM_INVALID_PRI_FILE);

    for (UINT Type = 0; Type < TypeCount; Type++)
        Map.ValueTypes.push_back(Get<UINT32>(Types, Type * 8 + 4));
    for (UINT Link = 0; Link < LinkCount; Link++)
        Map.ItemLinks.emplace_back(Get<UINT16>(Links, Link * 4), Get<UINT16>(Links, Link * 4 + 2));
    for (UINT Group = 0; Group < GroupCount; Group++)
        Map.Groups.emplace_back(Get<UINT16>(Groups, Group * 4), Get<UINT16>(Groups, Group * 4 + 2));
    for (UINT Info = 0; Info < InfoCount; Info++)
        Map.Infos.emplace_back(Get<UINT16>(Infos, Info * 4), Get<UINT16>(Infos, Info * 4 + 2));

    /* Entries that do not fit 16 bits follow in a table of 32 bit pairs */
    if (LargeBytes)
    {
        Cursor Wide(Large, LargeBytes);
        const BYTE *Counts = Wide.Take(12);
        if (!Counts)
            return MrmError(ERROR_MRM_INVALID_PRI_FILE);
        const UINT32 WideLinks = Get<UINT32>(Counts, 0);
        const UINT32 WideGroups = Get<UINT32>(Counts, 4);
        const UINT32 WideInfos = Get<UINT32>(Counts, 8);
        const BYTE *LinkPairs = Wide.TakeArray(WideLinks, 8);
        const BYTE *GroupPairs = Wide.TakeArray(WideGroups, 8);
        const BYTE *InfoPairs = Wide.TakeArray(WideInfos, 8);
        if (!Wide.Ok())
            return MrmError(ERROR_MRM_INVALID_PRI_FILE);
        for (UINT32 Link = 0; Link < WideLinks; Link++)
            Map.ItemLinks.emplace_back(Get<UINT32>(LinkPairs, Link * 8), Get<UINT32>(LinkPairs, Link * 8 + 4));
        for (UINT32 Group = 0; Group < WideGroups; Group++)
            Map.Groups.emplace_back(Get<UINT32>(GroupPairs, Group * 8), Get<UINT32>(GroupPairs, Group * 8 + 4));
        for (UINT32 Info = 0; Info < WideInfos; Info++)
            Map.Infos.emplace_back(Get<UINT32>(InfoPairs, Info * 8), Get<UINT32>(InfoPairs, Info * 8 + 4));
    }

    Map.CandidateWidth = (Flags & 1) ? 10 : 8;
    Map.CandidateCount = CandidateCount;
    Map.Candidates = Read.TakeArray(CandidateCount, Map.CandidateWidth);
    Map.Data = Read.Take(DataBytes);
    Map.DataBytes = DataBytes;
    if (!Read.Ok())
        return MrmError(ERROR_MRM_INVALID_PRI_FILE);

    HRESULT Status = LoadTree(TreeSection);
    if (SUCCEEDED(Status))
        Status = LoadChoices(ChoiceSection);
    return Status;
}

HRESULT
PriFile::Impl::LoadFileList(
    _In_ UINT Index)
{
    const SECTION &Section = Sections[Index];
    Cursor Read(Section.Body, Section.Size);
    const BYTE *Header = Read.Take(12);
    if (!Header)
        return MrmError(ERROR_MRM_INVALID_PRI_FILE);
    const UINT16 FolderCount = Get<UINT16>(Header, 2);
    const UINT16 FileCount = Get<UINT16>(Header, 4);
    const UINT32 Chars = Get<UINT32>(Header, 8);
    const BYTE *Folders = Read.TakeArray(FolderCount, 20);
    const BYTE *Files = Read.TakeArray(FileCount, 12);
    const BYTE *Pool = Read.TakeArray(Chars, 2);
    if (!Read.Ok())
        return MrmError(ERROR_MRM_INVALID_PRI_FILE);

    const WCHAR *Text = reinterpret_cast<const WCHAR *>(Pool);
    auto Piece = [&](UINT32 Offset, UINT16 Length) -> std::wstring
    {
        if (Offset > Chars || Length > Chars - Offset)
            return std::wstring();
        return std::wstring(Text + Offset, Length);
    };

    for (UINT File = 0; File < FileCount; File++)
    {
        const BYTE *Entry = Files + File * 12;
        std::wstring Full = Piece(Get<UINT32>(Entry, 8), Get<UINT16>(Entry, 6));
        UINT Folder = Get<UINT16>(Entry, 2);

        /* Walk up the folders, which hold only their own names */
        for (UINT Depth = 0; Folder < FolderCount && Depth < FolderCount; Depth++)
        {
            const BYTE *Node = Folders + Folder * 20;
            Full = Piece(Get<UINT32>(Node, 16), Get<UINT16>(Node, 12)) + L"\\" + Full;
            Folder = Get<UINT16>(Node, 2);
        }
        ReferencedFiles.push_back(std::move(Full));
    }
    return S_OK;
}

HRESULT
PriFile::Impl::ReadData(
    _In_ UINT SectionIndex,
    _In_ UINT Item,
    _Out_ const BYTE **Bytes,
    _Out_ size_t *Length) const
{
    if (SectionIndex >= Sections.size() || !SameTag(Sections[SectionIndex].Tag, SectionData))
        return MrmError(ERROR_MRM_INVALID_PRI_FILE);

    const SECTION &Section = Sections[SectionIndex];
    Cursor Read(Section.Body, Section.Size);
    const BYTE *Header = Read.Take(12);
    if (!Header)
        return MrmError(ERROR_MRM_INVALID_PRI_FILE);

    /* The blob count borrows bits 16 to 23 of the flags word once it passes 16 bits */
    const UINT32 Flags = Get<UINT32>(Header, 0);
    const UINT StringCount = Get<UINT16>(Header, 4);
    UINT BlobCount = Get<UINT16>(Header, 6);
    if (Flags & 1)
        BlobCount |= Flags & 0xFF0000;
    const UINT32 DataBytes = Get<UINT32>(Header, 8);

    const BYTE *Strings = Read.TakeArray(StringCount, 4);
    const BYTE *Blobs = Read.TakeArray(BlobCount, 8);
    const BYTE *Data = Read.Take(DataBytes);
    if (!Read.Ok())
        return MrmError(ERROR_MRM_INVALID_PRI_FILE);

    UINT32 Offset;
    UINT32 Size;
    if (Item < StringCount)
    {
        Offset = Get<UINT16>(Strings, Item * 4);
        Size = Get<UINT16>(Strings, Item * 4 + 2);
    }
    else if (Item - StringCount < BlobCount)
    {
        Offset = Get<UINT32>(Blobs, (Item - StringCount) * 8);
        Size = Get<UINT32>(Blobs, (Item - StringCount) * 8 + 4);
    }
    else
    {
        return MrmError(ERROR_MRM_INVALID_PRI_FILE);
    }
    if (Offset > DataBytes || Size > DataBytes - Offset)
        return MrmError(ERROR_MRM_INVALID_PRI_FILE);

    *Bytes = Data + Offset;
    *Length = Size;
    return S_OK;
}

/* Compares a node's own name with one path segment, ignoring case */
HRESULT
PriFile::Impl::NameMatches(
    _In_ const NAME_TREE &Tree,
    _In_ const NAME_NODE &Node,
    _In_ std::wstring_view Segment,
    _Out_ bool *Same) const
{
    *Same = false;
    if (Node.Flags & NameIsAscii)
    {
        if (Node.NameOffset > Tree.AsciiBytes || Node.NameLength > Tree.AsciiBytes - Node.NameOffset)
            return MrmError(ERROR_MRM_INVALID_PRI_FILE);
        if (Node.NameLength != Segment.size())
            return S_OK;
        WCHAR Wide[256];
        for (UINT Char = 0; Char < Node.NameLength; Char++)
            Wide[Char] = Tree.Ascii[Node.NameOffset + Char];
        *Same = MrmEqual(std::wstring_view(Wide, Node.NameLength), Segment);
        return S_OK;
    }
    if (Node.NameOffset > Tree.UnicodeChars || Node.NameLength > Tree.UnicodeChars - Node.NameOffset)
        return MrmError(ERROR_MRM_INVALID_PRI_FILE);
    *Same = MrmEqual(std::wstring_view(Tree.Unicode + Node.NameOffset, Node.NameLength), Segment);
    return S_OK;
}

HRESULT
PriFile::Impl::FindNode(
    _In_ const MAP_INFO &Map,
    _In_ std::span<const std::wstring> Segments,
    _Out_ const NAME_NODE **Found) const
{
    const NAME_TREE *Names = Tree(Map.TreeSection);
    *Found = nullptr;
    if (!Names)
        return MrmError(ERROR_MRM_INVALID_PRI_FILE);

    const NAME_NODE *Node = &Names->Nodes[Names->Scopes[0].Node];
    for (const std::wstring &Segment : Segments)
    {
        if (!(Node->Flags & NameIsScope) || Node->Index >= Names->Scopes.size())
            return MrmError(ERROR_MRM_NAMED_RESOURCE_NOT_FOUND);

        const NAME_SCOPE &Scope = Names->Scopes[Node->Index];
        const NAME_NODE *Next = nullptr;
        for (UINT Child = 0; Child < Scope.ChildCount && !Next; Child++)
        {
            const NAME_NODE &Candidate = Names->Nodes[Scope.FirstChild + Child];
            bool Same;
            const HRESULT Status = NameMatches(*Names, Candidate, Segment, &Same);
            if (FAILED(Status))
                return Status;
            if (Same)
                Next = &Candidate;
        }
        if (!Next)
            return MrmError(ERROR_MRM_NAMED_RESOURCE_NOT_FOUND);
        Node = Next;
    }
    *Found = Node;
    return S_OK;
}

HRESULT
PriFile::FindMap(
    _In_ std::wstring_view Name,
    _Out_ UINT *Map) const
{
    *Map = 0;
    if (m_Impl->Maps.empty())
        return MrmError(ERROR_MRM_MAP_NOT_FOUND);
    if (Name.empty())
    {
        *Map = m_Impl->PrimaryMap;
        return S_OK;
    }
    for (UINT Index = 0; Index < m_Impl->Maps.size(); Index++)
    {
        if (MrmEqual(MapName(Index), Name))
        {
            *Map = Index;
            return S_OK;
        }
    }
    return MrmError(ERROR_MRM_MAP_NOT_FOUND);
}

std::wstring_view
PriFile::MapName(
    _In_ UINT Map) const
{
    if (Map >= m_Impl->Maps.size())
        return std::wstring_view();
    const NAME_TREE *Names = m_Impl->Tree(m_Impl->Maps[Map].TreeSection);
    return Names ? std::wstring_view(Names->Name) : std::wstring_view();
}

bool
PriFile::AutoMerge() const noexcept
{
    return (m_Impl->DescriptorFlags & 1) != 0;
}

UINT
PriFile::MapCount() const noexcept
{
    return static_cast<UINT>(m_Impl->Maps.size());
}

UINT
PriFile::ResourceCount(
    _In_ UINT Map) const
{
    if (Map >= m_Impl->Maps.size())
        return 0;
    const NAME_TREE *Names = m_Impl->Tree(m_Impl->Maps[Map].TreeSection);
    return Names ? static_cast<UINT>(Names->Items.size()) : 0;
}

HRESULT
PriFile::FindResource(
    _In_ UINT Map,
    _In_ std::span<const std::wstring> Segments,
    _Out_ UINT *Item) const
{
    *Item = 0;
    if (Map >= m_Impl->Maps.size())
        return MrmError(ERROR_MRM_MAP_NOT_FOUND);

    const NAME_NODE *Node;
    const HRESULT Status = m_Impl->FindNode(m_Impl->Maps[Map], Segments, &Node);
    if (FAILED(Status))
        return Status;
    if (Node->Flags & NameIsScope)
        return MrmError(ERROR_MRM_NAMED_RESOURCE_NOT_FOUND);
    *Item = Node->Index;
    return S_OK;
}

bool
PriFile::IsScope(
    _In_ UINT Map,
    _In_ std::span<const std::wstring> Segments) const
{
    if (Map >= m_Impl->Maps.size())
        return false;
    const NAME_NODE *Node;
    return SUCCEEDED(m_Impl->FindNode(m_Impl->Maps[Map], Segments, &Node)) && (Node->Flags & NameIsScope);
}

UINT
PriFile::CountResources(
    _In_ UINT Map,
    _In_ std::span<const std::wstring> Segments) const
{
    if (Map >= m_Impl->Maps.size())
        return 0;
    const NAME_TREE *Names = m_Impl->Tree(m_Impl->Maps[Map].TreeSection);
    const NAME_NODE *Start;
    if (!Names || FAILED(m_Impl->FindNode(m_Impl->Maps[Map], Segments, &Start)) || !(Start->Flags & NameIsScope))
        return 0;

    /* Scopes never nest deeper than there are scopes, so a work list of scope numbers terminates */
    std::vector<UINT> Pending{ Start->Index };
    UINT Count = 0;
    for (size_t Visited = 0; !Pending.empty() && Visited <= Names->Scopes.size(); Visited++)
    {
        const UINT Scope = Pending.back();
        Pending.pop_back();
        if (Scope >= Names->Scopes.size())
            continue;
        const NAME_SCOPE &Entry = Names->Scopes[Scope];
        for (UINT Child = 0; Child < Entry.ChildCount; Child++)
        {
            const NAME_NODE &Node = Names->Nodes[Entry.FirstChild + Child];
            if (Node.Flags & NameIsScope)
                Pending.push_back(Node.Index);
            else
                Count++;
        }
    }
    return Count;
}

HRESULT
PriFile::ResourcePath(
    _In_ UINT Map,
    _In_ std::span<const std::wstring> Scope,
    _In_ UINT Index,
    _Out_ std::wstring &Path) const
{
    Path.clear();
    if (Map >= m_Impl->Maps.size())
        return MrmError(ERROR_MRM_MAP_NOT_FOUND);
    const MAP_INFO &Info = m_Impl->Maps[Map];
    const NAME_TREE *Tree = m_Impl->Tree(Info.TreeSection);
    const NAME_NODE *Root;
    if (!Tree || FAILED(m_Impl->FindNode(Info, Scope, &Root)) || !(Root->Flags & NameIsScope))
        return MrmError(ERROR_MRM_MAP_NOT_FOUND);

    /* Enumerate a subtree in name order without recursing through file data. */
    struct Cursor
    {
        UINT Scope;
        UINT Next;
        size_t Prefix;
    };
    std::vector<Cursor> Stack{ { Root->Index, 0, 0 } };
    size_t Remaining = Tree->Nodes.size();
    while (!Stack.empty())
    {
        Cursor &Current = Stack.back();
        if (Current.Scope >= Tree->Scopes.size())
            return MrmError(ERROR_MRM_INVALID_PRI_FILE);
        const NAME_SCOPE &Entry = Tree->Scopes[Current.Scope];
        if (Current.Next == Entry.ChildCount)
        {
            Stack.pop_back();
            continue;
        }
        if (!Remaining)
            return MrmError(ERROR_MRM_INVALID_PRI_FILE);
        Remaining -= 1;
        const NAME_NODE &Node = Tree->Nodes[Entry.FirstChild + Current.Next++];
        if (!(Node.Flags & NameIsScope) && Index)
        {
            Index -= 1;
            continue;
        }

        Path.resize(Current.Prefix);
        if (Node.Flags & NameIsAscii)
        {
            if (Node.NameOffset > Tree->AsciiBytes || Node.NameLength > Tree->AsciiBytes - Node.NameOffset)
                return MrmError(ERROR_MRM_INVALID_PRI_FILE);
            for (UINT Char = 0; Char < Node.NameLength; ++Char)
                Path.push_back(Tree->Ascii[Node.NameOffset + Char]);
        }
        else
        {
            if (Node.NameOffset > Tree->UnicodeChars || Node.NameLength > Tree->UnicodeChars - Node.NameOffset)
                return MrmError(ERROR_MRM_INVALID_PRI_FILE);
            Path.append(Tree->Unicode + Node.NameOffset, Node.NameLength);
        }
        if (!(Node.Flags & NameIsScope))
            return S_OK;
        Path.push_back(L'/');
        Stack.push_back({ Node.Index, 0, Path.size() });
    }
    return MrmError(ERROR_RANGE_NOT_FOUND);
}

HRESULT
PriFile::GetCandidates(
    _In_ UINT MapIndex,
    _In_ UINT Item,
    _Out_ std::vector<PRI_CANDIDATE> &Candidates) const
{
    Candidates.clear();
    if (MapIndex >= m_Impl->Maps.size())
        return MrmError(ERROR_MRM_MAP_NOT_FOUND);

    const MAP_INFO &Map = m_Impl->Maps[MapIndex];
    const CHOICE_TABLE *Table = m_Impl->Choice(Map.ChoiceSection);
    if (!Table)
        return MrmError(ERROR_MRM_INVALID_PRI_FILE);

    /*
     * Items map to item infos through groups of consecutive items. A link whose group number is
     * past the last group points straight at one item info instead.
     */
    UINT InfoIndex = MAXUINT;
    for (const auto &[FirstItem, Group] : Map.ItemLinks)
    {
        if (FirstItem > Item)
            break;
        if (Group >= Map.Groups.size())
        {
            if (FirstItem == Item)
            {
                InfoIndex = Group - static_cast<UINT>(Map.Groups.size());
                break;
            }
            continue;
        }
        const auto &[GroupSize, FirstInfo] = Map.Groups[Group];
        if (Item - FirstItem < GroupSize)
        {
            InfoIndex = FirstInfo + (Item - FirstItem);
            break;
        }
    }
    /* A name with no values in this file has no candidates here */
    if (InfoIndex >= Map.Infos.size())
        return S_OK;

    const auto &[Decision, FirstCandidate] = Map.Infos[InfoIndex];
    if (Decision >= Table->Decisions.size())
        return MrmError(ERROR_MRM_INVALID_PRI_FILE);

    const auto &[FirstSetLink, SetCount] = Table->Decisions[Decision];
    if (FirstCandidate > Map.CandidateCount || SetCount > Map.CandidateCount - FirstCandidate)
        return MrmError(ERROR_MRM_INVALID_PRI_FILE);

    Candidates.resize(SetCount);
    for (UINT Slot = 0; Slot < SetCount; Slot++)
    {
        const UINT Set = Table->Links[FirstSetLink + Slot];
        if (Set >= Table->Sets.size())
            return MrmError(ERROR_MRM_INVALID_PRI_FILE);

        PRI_CANDIDATE &Candidate = Candidates[Slot];
        Candidate.Index = FirstCandidate + Slot;
        const auto &[FirstLink, Count] = Table->Sets[Set];
        for (UINT Entry = 0; Entry < Count; Entry++)
        {
            const UINT Qualifier = Table->Links[FirstLink + Entry];
            if (Qualifier >= Table->Qualifiers.size())
                return MrmError(ERROR_MRM_INVALID_PRI_FILE);
            const CHOICE_QUALIFIER &Source = Table->Qualifiers[Qualifier];
            Candidate.Conditions.push_back({ Source.Kind, Source.Priority, Source.Fallback, Source.Value });
        }
    }
    return S_OK;
}

HRESULT
PriFile::ReadValue(
    _In_ UINT MapIndex,
    _In_ const PRI_CANDIDATE &Candidate,
    _Out_ MRM_VALUE &Value) const
{
    Value = MRM_VALUE();
    if (MapIndex >= m_Impl->Maps.size())
        return MrmError(ERROR_MRM_MAP_NOT_FOUND);

    const MAP_INFO &Map = m_Impl->Maps[MapIndex];
    if (Candidate.Index >= Map.CandidateCount)
        return MrmError(ERROR_MRM_INVALID_PRI_FILE);

    const BYTE *Record = Map.Candidates + Candidate.Index * Map.CandidateWidth;
    const BYTE Kind = Record[0];
    const BYTE TypeIndex = Record[1];
    const UINT16 Source = Get<UINT16>(Record, 2);
    const UINT32 Location = Get<UINT32>(Record, 4);
    if (TypeIndex >= Map.ValueTypes.size())
        return MrmError(ERROR_MRM_INVALID_PRI_FILE);
    const UINT StoredType = Map.ValueTypes[TypeIndex];

    const BYTE *Bytes = nullptr;
    size_t Length = 0;
    const std::wstring *Folder = &m_Folder;
    std::shared_ptr<PriFile> Holder;

    if (Kind == 0)
    {
        /* Inline in the map's own data: offset, then the length in the source field */
        if (Location > Map.DataBytes || Source > Map.DataBytes - Location)
            return MrmError(ERROR_MRM_INVALID_PRI_FILE);
        Bytes = Map.Data + Location;
        Length = Source;
    }
    else if (Kind == 1)
    {
        /* A data item: section in the high word, item split across the low word and the wide field */
        UINT Item = LOWORD(Location);
        if (Map.CandidateWidth == 10)
            Item |= static_cast<UINT>(Get<UINT16>(Record, 8)) << 16;
        const UINT Section = HIWORD(Location);

        const PriFile *Owner = this;
        if (Source != 0)
        {
            /* Merged files keep the data in the files their list names, counted from one */
            if (Source > m_Impl->ReferencedFiles.size())
                return MrmError(ERROR_MRM_INVALID_PRI_FILE);
            {
                std::scoped_lock Lock(m_Impl->Lock);
                if (m_Impl->Referenced.size() < m_Impl->ReferencedFiles.size())
                    m_Impl->Referenced.resize(m_Impl->ReferencedFiles.size());
                Holder = m_Impl->Referenced[Source - 1];
            }
            if (!Holder)
            {
                const HRESULT Status = PriFile::Open(m_Impl->ReferencedFiles[Source - 1], Holder);
                if (FAILED(Status))
                    return Status;
                std::scoped_lock Lock(m_Impl->Lock);
                m_Impl->Referenced[Source - 1] = Holder;
            }
            Owner = Holder.get();
            Folder = &Holder->m_Folder;
        }
        const HRESULT Status = Owner->m_Impl->ReadData(Section, Item, &Bytes, &Length);
        if (FAILED(Status))
            return Status;
    }
    else
    {
        return MrmError(ERROR_MRM_INVALID_PRI_FILE);
    }

    switch (StoredType)
    {
        case StoredUtf16:
        case StoredUtf16Path:
            Value.Text.assign(reinterpret_cast<const WCHAR *>(Bytes), Length / sizeof(WCHAR));
            break;
        case StoredAscii:
        case StoredAsciiPath:
            Value.Text.assign(Bytes, Bytes + Length);
            break;
        case StoredUtf8:
        case StoredUtf8Path:
            Value.Text = Widen(Bytes, Length, CP_UTF8);
            break;
        case StoredBlob:
            Value.Kind = MrmValueEmbedded;
            Value.Bytes.assign(Bytes, Bytes + Length);
            return S_OK;
        default:
            return MrmError(ERROR_MRM_INVALID_PRI_FILE);
    }
    TrimNulls(Value.Text);

    if (StoredType == StoredUtf16Path || StoredType == StoredAsciiPath || StoredType == StoredUtf8Path)
    {
        Value.Kind = MrmValuePath;
        Value.Text = *Folder + L"\\" + Value.Text;
    }
    return S_OK;
}
