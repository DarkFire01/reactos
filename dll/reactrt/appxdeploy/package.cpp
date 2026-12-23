/*
 * PROJECT:     ReactOS AppModel Deployment
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Installing .msix and .appx package files
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.hpp"
#include <objbase.h>
#include <xmllite.h>
#include <bcrypt.h>
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <algorithm>

#include "minizip/ioapi.h"
#include "minizip/iowin32.h"
#include "minizip/unzip.h"

namespace
{
    const WCHAR BlockMapNamespace[] = L"http://schemas.microsoft.com/appx/2010/blockmap";
    const WCHAR FileHashNamespace[] = L"http://schemas.microsoft.com/appx/2021/blockmap";
    const WCHAR Sha256Method[] = L"http://www.w3.org/2001/04/xmlenc#sha256";
    const WCHAR BundleNamespace[] = L"http://schemas.microsoft.com/appx/2013/bundle";

    /* Every block map hash covers this much of the uncompressed file, the last block less */
    const ULONG BlockSize = 0x10000;

    /* Largest block map read */
    const ULONG64 MaxBlockMapSize = 0x4000000;

    const WCHAR ManifestName[] = L"AppxManifest.xml";
    const WCHAR BlockMapName[] = L"AppxBlockMap.xml";
    const WCHAR ContentTypesName[] = L"[Content_Types].xml";
    const WCHAR SignatureName[] = L"AppxSignature.p7x";
    const WCHAR CatalogName[] = L"AppxMetadata\\CodeIntegrity.cat";
    const WCHAR BundleManifestName[] = L"AppxMetadata\\AppxBundleManifest.xml";

    /* SDDL of the package root: what Windows has, except that the installer here runs as an administrator */
    const WCHAR RootSecurity[] =
        L"D:PAI"
        L"(A;OICI;FA;;;S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464)"
        L"(A;OICI;0x1200a9;;;S-1-15-3-1024-3635283841-2530182609-996808640-1887759898-3848208603-3313616867-983405619-2501854204)"
        L"(A;OICI;FA;;;S-1-5-18)"
        L"(A;OICI;FA;;;S-1-5-32-544)"
        L"(A;OICI;0x1200a9;;;S-1-5-19)"
        L"(A;OICI;0x1200a9;;;S-1-5-20)"
        L"(A;OICI;0x1200a9;;;S-1-5-12)";

    /* Users and both kinds of AppContainer read a package folder, on top of what the root passes down */
    const WCHAR PackageSecurity[] =
        L"D:AI"
        L"(A;OICI;0x1200a9;;;S-1-5-32-545)"
        L"(A;OICI;0x1200a9;;;S-1-15-2-1)"
        L"(A;OICI;0x1200a9;;;S-1-15-2-2)";

    typedef BYTE Digest[32];

    struct MapFile
    {
        std::wstring Name;
        ULONG64 Size = 0;
        ULONG LfhSize = 0;
        std::vector<BYTE> Blocks;
        bool HasFileHash = false;
        Digest FileHash = {};
        bool Seen = false;
    };

    struct Entry
    {
        std::wstring Name;
        unz64_file_pos Position = {};
        ULONG64 Size = 0;
        ULONG RawNameLength = 0;
    };

    /* An open package file */
    class Archive
    {
    public:
        Archive() = default;
        Archive(const Archive &) = delete;
        Archive &operator=(const Archive &) = delete;
        ~Archive()
        {
            if (m_Zip)
                unzClose(m_Zip);
        }

        bool
        Open(
            _In_ PCWSTR Path)
        {
            zlib_filefunc64_def Functions;

            fill_win32_filefunc64W(&Functions);
            m_Zip = unzOpen2_64(Path, &Functions);
            return m_Zip != nullptr;
        }

        unzFile Get() const { return m_Zip; }

    private:
        unzFile m_Zip = nullptr;
    };

    /* SHA-256 over data that arrives in pieces */
    class Hasher
    {
    public:
        Hasher(const Hasher &) = delete;
        Hasher &operator=(const Hasher &) = delete;
        Hasher()
        {
            if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&m_Provider, BCRYPT_SHA256_ALGORITHM, nullptr, 0)))
                m_Provider = nullptr;
        }
        ~Hasher()
        {
            if (m_Hash)
                BCryptDestroyHash(m_Hash);
            if (m_Provider)
                BCryptCloseAlgorithmProvider(m_Provider, 0);
        }

        bool
        Begin()
        {
            if (m_Hash)
                BCryptDestroyHash(m_Hash);
            m_Hash = nullptr;
            return m_Provider && BCRYPT_SUCCESS(BCryptCreateHash(m_Provider, &m_Hash, nullptr, 0, nullptr, 0, 0));
        }

        bool
        Add(
            _In_reads_bytes_(Size) const VOID *Data,
            _In_ ULONG Size)
        {
            return !Size || BCRYPT_SUCCESS(BCryptHashData(m_Hash, (PUCHAR)Data, Size, 0));
        }

        bool
        Finish(
            _Out_ Digest &Result)
        {
            NTSTATUS Status = BCryptFinishHash(m_Hash, Result, sizeof(Result), 0);

            BCryptDestroyHash(m_Hash);
            m_Hash = nullptr;
            return BCRYPT_SUCCESS(Status);
        }

    private:
        BCRYPT_ALG_HANDLE m_Provider = nullptr;
        BCRYPT_HASH_HANDLE m_Hash = nullptr;
    };

    bool
    SameName(
        _In_ const std::wstring &First,
        _In_ PCWSTR Second)
    {
        return !_wcsicmp(First.c_str(), Second);
    }

    bool
    IsFootprint(
        _In_ const std::wstring &Name)
    {
        return SameName(Name, BlockMapName) || SameName(Name, ContentTypesName) || SameName(Name, SignatureName) ||
               SameName(Name, CatalogName);
    }

    /* Standard base64 into exactly sizeof(Digest) bytes */
    bool
    DecodeDigest(
        _In_ const std::wstring &Text,
        _Out_ Digest &Result)
    {
        ULONG Bits = 0;
        ULONG Pending = 0;
        size_t Written = 0;
        size_t Padding = 0;

        for (WCHAR Char : Text)
        {
            ULONG Value;

            if (Char >= L'A' && Char <= L'Z')
                Value = Char - L'A';
            else if (Char >= L'a' && Char <= L'z')
                Value = Char - L'a' + 26;
            else if (Char >= L'0' && Char <= L'9')
                Value = Char - L'0' + 52;
            else if (Char == L'+')
                Value = 62;
            else if (Char == L'/')
                Value = 63;
            else if (Char == L'=')
            {
                Padding++;
                continue;
            }
            else
                return false;

            if (Padding)
                return false;
            Bits = (Bits << 6) | Value;
            Pending += 6;
            if (Pending >= 8)
            {
                Pending -= 8;
                if (Written == sizeof(Result))
                    return false;
                Result[Written++] = (BYTE)(Bits >> Pending);
            }
        }
        return Written == sizeof(Result) && (Text.size() % 4) == 0;
    }

    /* A zip item name: percent escapes of UTF-8, forward slashes; the block map spells it with backslashes */
    bool
    DecodeItemName(
        _In_reads_(Length) const char *Raw,
        _In_ ULONG Length,
        _Out_ std::wstring &Name)
    {
        std::string Bytes;
        int Needed;

        Name.clear();
        for (ULONG Index = 0; Index < Length; Index++)
        {
            char Char = Raw[Index];

            if (Char == '%' && Index + 2 < Length && isxdigit((UCHAR)Raw[Index + 1]) && isxdigit((UCHAR)Raw[Index + 2]))
            {
                char Hex[3] = { Raw[Index + 1], Raw[Index + 2], 0 };

                Bytes.push_back((char)strtoul(Hex, nullptr, 16));
                Index += 2;
            }
            else
            {
                Bytes.push_back(Char);
            }
        }
        if (Bytes.empty())
            return false;

        Needed = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, Bytes.data(), (int)Bytes.size(), nullptr, 0);
        if (Needed <= 0)
            return false;
        Name.resize(Needed);
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, Bytes.data(), (int)Bytes.size(), &Name[0], Needed);
        for (WCHAR &Char : Name)
        {
            if (Char == L'/')
                Char = L'\\';
        }
        return true;
    }

    /* A relative path that stays inside the package folder */
    bool
    IsSafeName(
        _In_ const std::wstring &Name)
    {
        size_t Start = 0;

        if (Name.empty() || Name.size() > MAX_PATH)
            return false;
        for (WCHAR Char : Name)
        {
            if (Char < 0x20 || wcschr(L":*?\"<>|", Char))
                return false;
        }
        for (;;)
        {
            size_t End = Name.find(L'\\', Start);
            std::wstring Part = Name.substr(Start, End - Start);

            if (Part.empty() || Part == L"." || Part == L"..")
                return false;
            if (End == std::wstring::npos)
                return true;
            Start = End + 1;
        }
    }

    HRESULT
    ListEntries(
        _In_ unzFile Zip,
        _Out_ std::vector<Entry> &Entries,
        _Out_ std::wstring &Error)
    {
        int Result;

        Entries.clear();
        for (Result = unzGoToFirstFile(Zip); Result == UNZ_OK; Result = unzGoToNextFile(Zip))
        {
            unz_file_info64 Info;
            char Raw[1024];
            Entry Item;

            if (unzGetCurrentFileInfo64(Zip, &Info, Raw, sizeof(Raw), nullptr, 0, nullptr, 0) != UNZ_OK ||
                Info.size_filename >= sizeof(Raw))
            {
                Error = L"The package has an unreadable item name.";
                return APPX_E_CORRUPT_CONTENT;
            }

            /* Packages never hold folder items; makeappx writes none */
            if (Info.size_filename && Raw[Info.size_filename - 1] == '/' && !Info.uncompressed_size)
                continue;

            if (!DecodeItemName(Raw, Info.size_filename, Item.Name) || !IsSafeName(Item.Name))
            {
                Error = AxFormat(L"The package item %hs has a name that cannot be unpacked.", Raw);
                return APPX_E_CORRUPT_CONTENT;
            }
            if ((Info.flag & 1) || (Info.compression_method != 0 && Info.compression_method != Z_DEFLATED))
            {
                Error = AxFormat(L"The package item %ls is encrypted or uses an unknown compression method.", Item.Name.c_str());
                return APPX_E_CORRUPT_CONTENT;
            }
            for (const auto &Other : Entries)
            {
                if (SameName(Other.Name, Item.Name.c_str()))
                {
                    Error = AxFormat(L"The package holds %ls twice.", Item.Name.c_str());
                    return APPX_E_CORRUPT_CONTENT;
                }
            }

            unzGetFilePos64(Zip, &Item.Position);
            Item.Size = Info.uncompressed_size;
            Item.RawNameLength = Info.size_filename;
            Entries.push_back(std::move(Item));
        }
        if (Result != UNZ_END_OF_LIST_OF_FILE)
        {
            Error = L"The package's central directory is damaged.";
            return APPX_E_CORRUPT_CONTENT;
        }
        return S_OK;
    }

    const Entry *
    FindEntry(
        _In_ const std::vector<Entry> &Entries,
        _In_ PCWSTR Name)
    {
        for (const auto &Item : Entries)
        {
            if (SameName(Item.Name, Name))
                return &Item;
        }
        return nullptr;
    }

    /* Reads a small item whole, for the manifest and the block map */
    HRESULT
    ReadEntry(
        _In_ unzFile Zip,
        _In_ const Entry &Item,
        _In_ ULONG64 Limit,
        _Out_ std::vector<BYTE> &Data)
    {
        unz64_file_pos Position = Item.Position;
        int Read;

        Data.clear();
        if (Item.Size > Limit)
            return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
        if (unzGoToFilePos64(Zip, &Position) != UNZ_OK || unzOpenCurrentFile(Zip) != UNZ_OK)
            return APPX_E_CORRUPT_CONTENT;

        Data.resize((size_t)Item.Size);
        Read = Data.empty() ? 0 : unzReadCurrentFile(Zip, Data.data(), (unsigned)Data.size());
        if (unzCloseCurrentFile(Zip) != UNZ_OK || Read != (int)Data.size())
            return APPX_E_CORRUPT_CONTENT;
        return S_OK;
    }

    /* Reads AppxBlockMap.xml into Files */
    HRESULT
    ParseBlockMap(
        _In_ const std::vector<BYTE> &Data,
        _Out_ std::vector<MapFile> &Files,
        _Out_ std::wstring &Error)
    {
        IXmlReader *Reader = nullptr;
        IStream *Stream = nullptr;
        HGLOBAL Memory;
        ULARGE_INTEGER Length;
        XmlNodeType Type;
        bool SawRoot = false;
        UINT Depth = 0;
        HRESULT Status;

        Files.clear();
        Memory = GlobalAlloc(GMEM_MOVEABLE, Data.size() + 1);
        if (!Memory)
            return E_OUTOFMEMORY;
        memcpy(GlobalLock(Memory), Data.data(), Data.size());
        GlobalUnlock(Memory);
        Status = CreateStreamOnHGlobal(Memory, TRUE, &Stream);
        if (FAILED(Status))
        {
            GlobalFree(Memory);
            return Status;
        }
        Length.QuadPart = Data.size();
        Stream->SetSize(Length);

        Status = CreateXmlReader(__uuidof(IXmlReader), (void **)&Reader, nullptr);
        if (SUCCEEDED(Status))
        {
            Reader->SetProperty(XmlReaderProperty_DtdProcessing, DtdProcessing_Prohibit);
            Status = Reader->SetInput(Stream);
        }

        while (SUCCEEDED(Status) && (Status = Reader->Read(&Type)) == S_OK)
        {
            PCWSTR Namespace;
            PCWSTR Name;
            PCWSTR Value;
            bool Empty;

            if (Type == XmlNodeType_EndElement)
            {
                Depth -= 1;
                continue;
            }
            if (Type != XmlNodeType_Element)
                continue;

            Empty = Reader->IsEmptyElement() != FALSE;
            Reader->GetNamespaceUri(&Namespace, nullptr);
            Reader->GetLocalName(&Name, nullptr);

            if (Depth == 0)
            {
                if (wcscmp(Namespace, BlockMapNamespace) || wcscmp(Name, L"BlockMap"))
                {
                    Error = L"AppxBlockMap.xml has no <BlockMap> root.";
                    Status = APPX_E_INVALID_BLOCKMAP;
                    break;
                }
                if (Reader->MoveToAttributeByName(L"HashMethod", nullptr) != S_OK ||
                    FAILED(Reader->GetValue(&Value, nullptr)) || wcscmp(Value, Sha256Method))
                {
                    Error = L"AppxBlockMap.xml does not use SHA-256 block hashes.";
                    Status = APPX_E_INVALID_BLOCKMAP;
                    break;
                }
                SawRoot = true;
            }
            else if (Depth == 1 && !wcscmp(Namespace, BlockMapNamespace) && !wcscmp(Name, L"File"))
            {
                MapFile File;
                PWSTR End;

                if (Reader->MoveToAttributeByName(L"Name", nullptr) != S_OK || FAILED(Reader->GetValue(&Value, nullptr)))
                {
                    Error = L"AppxBlockMap.xml has a <File> without a name.";
                    Status = APPX_E_INVALID_BLOCKMAP;
                    break;
                }
                File.Name = Value;
                if (Reader->MoveToAttributeByName(L"Size", nullptr) != S_OK || FAILED(Reader->GetValue(&Value, nullptr)) ||
                    !iswdigit(*Value))
                {
                    Error = AxFormat(L"AppxBlockMap.xml gives no size for %ls.", File.Name.c_str());
                    Status = APPX_E_INVALID_BLOCKMAP;
                    break;
                }
                File.Size = _wcstoui64(Value, &End, 10);
                if (Reader->MoveToAttributeByName(L"LfhSize", nullptr) == S_OK && SUCCEEDED(Reader->GetValue(&Value, nullptr)))
                    File.LfhSize = wcstoul(Value, &End, 10);
                for (const auto &Other : Files)
                {
                    if (SameName(Other.Name, File.Name.c_str()))
                    {
                        Error = AxFormat(L"AppxBlockMap.xml lists %ls twice.", File.Name.c_str());
                        Status = APPX_E_INVALID_BLOCKMAP;
                    }
                }
                if (FAILED(Status))
                    break;
                Files.push_back(std::move(File));
            }
            else if (Depth == 2 && !Files.empty())
            {
                bool Block = !wcscmp(Namespace, BlockMapNamespace) && !wcscmp(Name, L"Block");
                bool Whole = !wcscmp(Namespace, FileHashNamespace) && !wcscmp(Name, L"FileHash");
                Digest Hash;

                if (Block || Whole)
                {
                    if (Reader->MoveToAttributeByName(L"Hash", nullptr) != S_OK || FAILED(Reader->GetValue(&Value, nullptr)) ||
                        !DecodeDigest(Value, Hash))
                    {
                        Error = AxFormat(L"AppxBlockMap.xml has a bad hash for %ls.", Files.back().Name.c_str());
                        Status = APPX_E_INVALID_BLOCKMAP;
                        break;
                    }
                    if (Block)
                    {
                        Files.back().Blocks.insert(Files.back().Blocks.end(), Hash, Hash + sizeof(Hash));
                    }
                    else
                    {
                        memcpy(Files.back().FileHash, Hash, sizeof(Hash));
                        Files.back().HasFileHash = true;
                    }
                }
            }
            Reader->MoveToElement();
            if (!Empty)
                Depth++;
        }

        if (SUCCEEDED(Status) && !SawRoot)
        {
            Error = L"AppxBlockMap.xml is empty.";
            Status = APPX_E_INVALID_BLOCKMAP;
        }
        else if (FAILED(Status) && Error.empty())
        {
            Error = AxFormat(L"AppxBlockMap.xml is not well formed (0x%08lx).", Status);
            Status = APPX_E_INVALID_BLOCKMAP;
        }
        if (Reader)
            Reader->Release();
        Stream->Release();
        return FAILED(Status) ? Status : S_OK;
    }

    /* Every item but the footprint files must be in the block map with the right size, and the other way round */
    HRESULT
    MatchBlockMap(
        _In_ const std::vector<Entry> &Entries,
        _Inout_ std::vector<MapFile> &Files,
        _Out_ std::wstring &Error)
    {
        for (auto &File : Files)
        {
            const Entry *Item = FindEntry(Entries, File.Name.c_str());
            ULONG64 Blocks = (File.Size + BlockSize - 1) / BlockSize;

            if (IsFootprint(File.Name) || !Item)
            {
                Error = AxFormat(L"AppxBlockMap.xml lists %ls, which the package does not hold as a payload file.", File.Name.c_str());
                return APPX_E_INVALID_BLOCKMAP;
            }
            if (Item->Size != File.Size || File.Blocks.size() != Blocks * sizeof(Digest))
            {
                Error = AxFormat(L"The size of %ls does not match AppxBlockMap.xml.", File.Name.c_str());
                return APPX_E_INVALID_BLOCKMAP;
            }
        }
        for (const auto &Item : Entries)
        {
            bool Listed = false;

            for (const auto &File : Files)
            {
                if (SameName(File.Name, Item.Name.c_str()))
                    Listed = true;
            }
            if (!Listed && !IsFootprint(Item.Name))
            {
                Error = AxFormat(L"The package holds %ls, which AppxBlockMap.xml does not list.", Item.Name.c_str());
                return APPX_E_INVALID_BLOCKMAP;
            }
        }
        return S_OK;
    }

    HRESULT
    CreateFolderWith(
        _In_ const std::wstring &Path,
        _In_opt_ PCWSTR Sddl)
    {
        SECURITY_ATTRIBUTES Attributes = { sizeof(Attributes), nullptr, FALSE };
        PSECURITY_DESCRIPTOR Descriptor = nullptr;
        BOOL Created;
        DWORD Error;

        if (Sddl && !ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl, SDDL_REVISION_1, &Descriptor, nullptr))
            return HRESULT_FROM_WIN32(GetLastError());
        Attributes.lpSecurityDescriptor = Descriptor;
        Created = CreateDirectoryW(Path.c_str(), Descriptor ? &Attributes : nullptr);
        Error = GetLastError();
        if (Descriptor)
            LocalFree(Descriptor);
        return (Created || Error == ERROR_ALREADY_EXISTS) ? S_OK : HRESULT_FROM_WIN32(Error);
    }

    /* The package root is hidden and keeps everyone but the system out, like on Windows */
    HRESULT
    CreatePackageRoot(
        _In_ const AxRoots &Roots)
    {
        const std::wstring &Root = Roots.PackageRoot();
        DWORD Attributes = GetFileAttributesW(Root.c_str());
        HRESULT Status;

        if (Attributes != INVALID_FILE_ATTRIBUTES)
            return (Attributes & FILE_ATTRIBUTE_DIRECTORY) ? S_OK : HRESULT_FROM_WIN32(ERROR_DIRECTORY);
        if (Roots.TestFolders())
        {
            Status = CreateFolderWith(Roots.LocalAppData(), nullptr);
            return SUCCEEDED(Status) ? CreateFolderWith(Root, nullptr) : Status;
        }

        Status = CreateFolderWith(Root, RootSecurity);
        if (SUCCEEDED(Status))
            SetFileAttributesW(Root.c_str(), FILE_ATTRIBUTE_HIDDEN);
        return Status;
    }

    /* Folders between the package folder and Name */
    HRESULT
    CreateParents(
        _In_ const std::wstring &Folder,
        _In_ const std::wstring &Name)
    {
        for (size_t Slash = Name.find(L'\\'); Slash != std::wstring::npos; Slash = Name.find(L'\\', Slash + 1))
        {
            HRESULT Status = CreateFolderWith(Folder + L"\\" + Name.substr(0, Slash), nullptr);

            if (FAILED(Status))
                return Status;
        }
        return S_OK;
    }

    /* Unpacks one item, checking each 64 KiB block and the whole file against the block map */
    HRESULT
    Extract(
        _In_ unzFile Zip,
        _In_ const Entry &Item,
        _In_opt_ const MapFile *File,
        _In_ const std::wstring &Folder,
        _Inout_ Hasher &BlockHash,
        _Inout_ Hasher &FileHash,
        _Inout_ std::vector<BYTE> &Buffer,
        _Out_ std::wstring &Error)
    {
        unz64_file_pos Position = Item.Position;
        std::wstring Path = Folder + L"\\" + Item.Name;
        ULONG64 Total = 0;
        size_t Block = 0;
        HRESULT Status;
        HANDLE Output;
        int LocalExtra;

        Status = CreateParents(Folder, Item.Name);
        if (FAILED(Status))
        {
            Error = AxFormat(L"Cannot create the folder of %ls (0x%08lx).", Item.Name.c_str(), Status);
            return Status;
        }
        if (unzGoToFilePos64(Zip, &Position) != UNZ_OK || unzOpenCurrentFile(Zip) != UNZ_OK)
        {
            Error = AxFormat(L"Cannot read %ls from the package.", Item.Name.c_str());
            return APPX_E_CORRUPT_CONTENT;
        }

        /* The local header is 30 bytes, then the name and its extra field */
        LocalExtra = unzGetLocalExtrafield(Zip, nullptr, 0);
        if (File && File->LfhSize && (LocalExtra < 0 || File->LfhSize != 30 + Item.RawNameLength + (ULONG)LocalExtra))
        {
            unzCloseCurrentFile(Zip);
            Error = AxFormat(L"The local header of %ls does not match AppxBlockMap.xml.", Item.Name.c_str());
            return APPX_E_INVALID_BLOCKMAP;
        }

        Output = CreateFileW(Path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (Output == INVALID_HANDLE_VALUE)
        {
            Status = HRESULT_FROM_WIN32(GetLastError());
            unzCloseCurrentFile(Zip);
            Error = AxFormat(L"Cannot create %ls (0x%08lx).", Path.c_str(), Status);
            return Status;
        }
        if (File && File->HasFileHash && !FileHash.Begin())
            Status = E_FAIL;

        while (SUCCEEDED(Status))
        {
            ULONG Filled = 0;
            DWORD Written;
            int Read = 0;

            /* Fill a whole block so hashes line up with the block map */
            while (Filled < BlockSize)
            {
                Read = unzReadCurrentFile(Zip, Buffer.data() + Filled, BlockSize - Filled);
                if (Read <= 0)
                    break;
                Filled += Read;
            }
            if (Read < 0)
            {
                Error = AxFormat(L"%ls is damaged in the package.", Item.Name.c_str());
                Status = APPX_E_CORRUPT_CONTENT;
                break;
            }
            if (!Filled)
                break;
            Total += Filled;

            if (File)
            {
                Digest Hash;

                if ((Block + 1) * sizeof(Digest) > File->Blocks.size() || !BlockHash.Begin() ||
                    !BlockHash.Add(Buffer.data(), Filled) || !BlockHash.Finish(Hash) ||
                    memcmp(Hash, File->Blocks.data() + Block * sizeof(Digest), sizeof(Hash)))
                {
                    Error = AxFormat(L"Block %Iu of %ls does not match its hash in AppxBlockMap.xml.", Block, Item.Name.c_str());
                    Status = APPX_E_BLOCK_HASH_INVALID;
                    break;
                }
                if (File->HasFileHash && !FileHash.Add(Buffer.data(), Filled))
                    Status = E_FAIL;
            }
            Block++;

            if (SUCCEEDED(Status) && (!WriteFile(Output, Buffer.data(), Filled, &Written, nullptr) || Written != Filled))
            {
                Status = HRESULT_FROM_WIN32(GetLastError());
                Error = AxFormat(L"Cannot write %ls (0x%08lx).", Path.c_str(), Status);
            }
        }
        CloseHandle(Output);

        /* The CRC check happens when the item is closed */
        if (unzCloseCurrentFile(Zip) != UNZ_OK && SUCCEEDED(Status))
        {
            Error = AxFormat(L"%ls fails its CRC check in the package.", Item.Name.c_str());
            Status = APPX_E_CORRUPT_CONTENT;
        }
        if (SUCCEEDED(Status) && Total != Item.Size)
        {
            Error = AxFormat(L"%ls is shorter or longer than the package says.", Item.Name.c_str());
            Status = APPX_E_CORRUPT_CONTENT;
        }
        if (SUCCEEDED(Status) && File && File->HasFileHash)
        {
            Digest Hash;

            if (!FileHash.Finish(Hash) || memcmp(Hash, File->FileHash, sizeof(Hash)))
            {
                Error = AxFormat(L"%ls does not match its file hash in AppxBlockMap.xml.", Item.Name.c_str());
                Status = APPX_E_BLOCK_HASH_INVALID;
            }
        }
        return Status;
    }

    /* Unpacks every item but [Content_Types].xml into Folder */
    HRESULT
    Unpack(
        _In_ unzFile Zip,
        _In_ const std::vector<Entry> &Entries,
        _In_ const std::vector<MapFile> &Files,
        _In_ const std::wstring &Folder,
        _Out_ std::wstring &Error)
    {
        std::vector<BYTE> Buffer(BlockSize);
        Hasher BlockHash;
        Hasher FileHash;

        for (const auto &Item : Entries)
        {
            const MapFile *File = nullptr;
            HRESULT Status;

            if (SameName(Item.Name, ContentTypesName))
                continue;
            for (const auto &Candidate : Files)
            {
                if (SameName(Candidate.Name, Item.Name.c_str()))
                    File = &Candidate;
            }
            Status = Extract(Zip, Item, File, Folder, BlockHash, FileHash, Buffer, Error);
            if (FAILED(Status))
                return Status;
        }
        return S_OK;
    }

    /* How well a bundled package architecture fits this machine; zero means it cannot run */
    ULONG
    ArchitectureRank(
        _In_ PCWSTR Architecture)
    {
        SYSTEM_INFO Info;

        if (!_wcsicmp(Architecture, L"neutral"))
            return 2;
        GetNativeSystemInfo(&Info);
        switch (Info.wProcessorArchitecture)
        {
            case PROCESSOR_ARCHITECTURE_AMD64:
                if (!_wcsicmp(Architecture, L"x64"))
                    return 3;
                return !_wcsicmp(Architecture, L"x86") ? 1 : 0;
            case PROCESSOR_ARCHITECTURE_ARM64:
                if (!_wcsicmp(Architecture, L"arm64"))
                    return 3;
                return (!_wcsicmp(Architecture, L"x64") || !_wcsicmp(Architecture, L"x86")) ? 1 : 0;
            case PROCESSOR_ARCHITECTURE_INTEL:
                return !_wcsicmp(Architecture, L"x86") ? 3 : 0;
            default:
                return 0;
        }
    }

    /* Picks the application package of AppxBundleManifest.xml that best fits this machine */
    HRESULT
    ChooseBundledPackage(
        _In_ const std::vector<BYTE> &Data,
        _Out_ std::wstring &FileName,
        _Out_ std::wstring &Error)
    {
        IXmlReader *Reader = nullptr;
        IStream *Stream = nullptr;
        HGLOBAL Memory;
        ULARGE_INTEGER Length;
        XmlNodeType Type;
        ULONG BestRank = 0;
        UINT Depth = 0;
        HRESULT Status;

        FileName.clear();
        Memory = GlobalAlloc(GMEM_MOVEABLE, Data.size() + 1);
        if (!Memory)
            return E_OUTOFMEMORY;
        memcpy(GlobalLock(Memory), Data.data(), Data.size());
        GlobalUnlock(Memory);
        Status = CreateStreamOnHGlobal(Memory, TRUE, &Stream);
        if (FAILED(Status))
        {
            GlobalFree(Memory);
            return Status;
        }
        Length.QuadPart = Data.size();
        Stream->SetSize(Length);

        Status = CreateXmlReader(__uuidof(IXmlReader), (void **)&Reader, nullptr);
        if (SUCCEEDED(Status))
        {
            Reader->SetProperty(XmlReaderProperty_DtdProcessing, DtdProcessing_Prohibit);
            Status = Reader->SetInput(Stream);
        }

        while (SUCCEEDED(Status) && (Status = Reader->Read(&Type)) == S_OK)
        {
            PCWSTR Namespace;
            PCWSTR Name;
            PCWSTR Value;
            bool Empty;

            if (Type == XmlNodeType_EndElement)
            {
                Depth -= 1;
                continue;
            }
            if (Type != XmlNodeType_Element)
                continue;

            Empty = Reader->IsEmptyElement() != FALSE;
            Reader->GetNamespaceUri(&Namespace, nullptr);
            Reader->GetLocalName(&Name, nullptr);

            if (Depth == 0 && (wcscmp(Namespace, BundleNamespace) || wcscmp(Name, L"Bundle")))
            {
                Error = L"AppxBundleManifest.xml has no <Bundle> root.";
                Status = APPX_E_INVALID_MANIFEST;
                break;
            }
            if (Depth == 2 && !wcscmp(Namespace, BundleNamespace) && !wcscmp(Name, L"Package"))
            {
                std::wstring Architecture = L"neutral";
                std::wstring Kind = L"application";
                std::wstring File;
                ULONG Rank;

                if (Reader->MoveToAttributeByName(L"Type", nullptr) == S_OK && SUCCEEDED(Reader->GetValue(&Value, nullptr)))
                    Kind = Value;
                if (Reader->MoveToAttributeByName(L"Architecture", nullptr) == S_OK && SUCCEEDED(Reader->GetValue(&Value, nullptr)))
                    Architecture = Value;
                if (Reader->MoveToAttributeByName(L"FileName", nullptr) == S_OK && SUCCEEDED(Reader->GetValue(&Value, nullptr)))
                    File = Value;

                /* Resource packages only add languages and scales */
                Rank = (Kind == L"application" && !File.empty()) ? ArchitectureRank(Architecture.c_str()) : 0;
                if (Rank > BestRank)
                {
                    BestRank = Rank;
                    FileName = File;
                }
            }
            Reader->MoveToElement();
            if (!Empty)
                Depth++;
        }

        if (FAILED(Status) && Error.empty())
        {
            Error = AxFormat(L"AppxBundleManifest.xml is not well formed (0x%08lx).", Status);
            Status = APPX_E_INVALID_MANIFEST;
        }
        else if (SUCCEEDED(Status) && FileName.empty())
        {
            Error = L"The bundle has no application package for this processor.";
            Status = HRESULT_FROM_WIN32(ERROR_INSTALL_PACKAGE_NOT_FOUND);
        }
        for (WCHAR &Char : FileName)
        {
            if (Char == L'/')
                Char = L'\\';
        }
        if (Reader)
            Reader->Release();
        Stream->Release();
        return FAILED(Status) ? Status : S_OK;
    }

    /* A new private folder under the temporary folder */
    HRESULT
    CreateScratchFolder(
        _Out_ std::wstring &Folder)
    {
        WCHAR Base[MAX_PATH];
        WCHAR Name[MAX_PATH];

        Folder.clear();
        if (!GetTempPathW(_countof(Base), Base) || !GetTempFileNameW(Base, L"axb", 0, Name))
            return HRESULT_FROM_WIN32(GetLastError());

        /* GetTempFileNameW reserved the name as a file */
        DeleteFileW(Name);
        if (!CreateDirectoryW(Name, nullptr))
            return HRESULT_FROM_WIN32(GetLastError());
        Folder = Name;
        return S_OK;
    }

    /* Checks a whole item held in memory against its block map hashes */
    bool
    MatchesBlocks(
        _In_ const std::vector<BYTE> &Data,
        _In_ const MapFile &File)
    {
        Hasher BlockHash;
        size_t Offset = 0;
        size_t Block = 0;

        if (Data.size() != File.Size)
            return false;
        while (Offset < Data.size())
        {
            ULONG Size = (ULONG)std::min<size_t>(BlockSize, Data.size() - Offset);
            Digest Hash;

            if ((Block + 1) * sizeof(Digest) > File.Blocks.size() || !BlockHash.Begin() ||
                !BlockHash.Add(Data.data() + Offset, Size) || !BlockHash.Finish(Hash) ||
                memcmp(Hash, File.Blocks.data() + Block * sizeof(Digest), sizeof(Hash)))
            {
                return false;
            }
            Offset += Size;
            Block++;
        }
        return true;
    }

    /*
     * A bundle's block map covers only its manifest; every package inside carries its own block map,
     * which the install of that package checks.
     */
    HRESULT
    InstallFromBundle(
        _In_ const AxRoots &Roots,
        _In_ PCWSTR BundleFile,
        _In_ unzFile Zip,
        _In_ const std::vector<Entry> &Entries,
        _Out_ std::wstring &FullName,
        _Out_ PDWORD Result,
        _Out_ std::wstring &Error)
    {
        const Entry *BundleItem = FindEntry(Entries, BundleManifestName);
        const Entry *BlockMapItem = FindEntry(Entries, BlockMapName);
        const Entry *Inner;
        std::vector<BYTE> BundleData;
        std::vector<BYTE> BlockMapData;
        std::vector<BYTE> Buffer(BlockSize);
        std::vector<MapFile> Files;
        std::wstring InnerName;
        std::wstring Scratch;
        Hasher BlockHash;
        Hasher FileHash;
        bool Covered = false;
        HRESULT Status;

        if (!BlockMapItem || !FindEntry(Entries, ContentTypesName))
        {
            Error = AxFormat(L"%ls lacks AppxBlockMap.xml or [Content_Types].xml.", BundleFile);
            return APPX_E_MISSING_REQUIRED_FILE;
        }
        if (!AxIsDeveloperModeEnabled())
        {
            Error = AxFormat(L"The signature of %ls cannot be checked on this system; turn on developer mode to install it unchecked.",
                             BundleFile);
            return FindEntry(Entries, SignatureName) ? CERT_E_UNTRUSTEDROOT : TRUST_E_NOSIGNATURE;
        }

        Status = ReadEntry(Zip, *BlockMapItem, MaxBlockMapSize, BlockMapData);
        if (SUCCEEDED(Status))
            Status = ParseBlockMap(BlockMapData, Files, Error);
        if (SUCCEEDED(Status))
            Status = ReadEntry(Zip, *BundleItem, AX_MANIFEST_MAX_SIZE, BundleData);
        if (FAILED(Status))
        {
            if (Error.empty())
                Error = L"Cannot read the bundle manifest or its block map.";
            return Status;
        }
        for (const auto &File : Files)
        {
            if (SameName(File.Name, BundleManifestName))
                Covered = MatchesBlocks(BundleData, File);
        }
        if (!Covered)
        {
            Error = L"AppxBundleManifest.xml does not match AppxBlockMap.xml.";
            return APPX_E_BLOCK_HASH_INVALID;
        }

        Status = ChooseBundledPackage(BundleData, InnerName, Error);
        if (FAILED(Status))
            return Status;
        Inner = FindEntry(Entries, InnerName.c_str());
        if (!Inner)
        {
            Error = AxFormat(L"The bundle names %ls but does not hold it.", InnerName.c_str());
            return APPX_E_MISSING_REQUIRED_FILE;
        }

        Status = CreateScratchFolder(Scratch);
        if (FAILED(Status))
        {
            Error = AxFormat(L"Cannot create a temporary folder (0x%08lx).", Status);
            return Status;
        }
        Status = Extract(Zip, *Inner, nullptr, Scratch, BlockHash, FileHash, Buffer, Error);
        if (SUCCEEDED(Status))
            Status = AxInstallPackage(Roots, (Scratch + L"\\" + Inner->Name).c_str(), FullName, Result, Error);
        AxDeleteTree(Scratch);
        return Status;
    }
}

HRESULT
AxInstallPackage(
    _In_ const AxRoots &Roots,
    _In_ PCWSTR PackageFile,
    _Out_ std::wstring &FullName,
    _Out_ PDWORD Result,
    _Out_ std::wstring &Error)
{
    std::vector<BYTE> ManifestData;
    std::vector<BYTE> BlockMapData;
    std::vector<MapFile> Files;
    std::vector<Entry> Entries;
    const Entry *ManifestItem;
    const Entry *BlockMapItem;
    std::wstring Folder;
    std::wstring Registered;
    AxPackageRow Row;
    AxManifest Manifest;
    Archive Package;
    AxStore Store;
    ULONG64 Existing = 0;
    bool Unpacked = false;
    HRESULT Status;

    FullName.clear();
    Error.clear();
    *Result = 0;

    if (!Package.Open(PackageFile))
    {
        Error = AxFormat(L"Cannot open %ls as a package file.", PackageFile);
        return HRESULT_FROM_WIN32(ERROR_INSTALL_OPEN_PACKAGE_FAILED);
    }
    Status = ListEntries(Package.Get(), Entries, Error);
    if (FAILED(Status))
        return Status;

    if (FindEntry(Entries, BundleManifestName))
        return InstallFromBundle(Roots, PackageFile, Package.Get(), Entries, FullName, Result, Error);
    ManifestItem = FindEntry(Entries, ManifestName);
    BlockMapItem = FindEntry(Entries, BlockMapName);
    if (!ManifestItem || !BlockMapItem || !FindEntry(Entries, ContentTypesName))
    {
        Error = AxFormat(L"%ls lacks AppxManifest.xml, AppxBlockMap.xml or [Content_Types].xml.", PackageFile);
        return APPX_E_MISSING_REQUIRED_FILE;
    }

    /*
     * Windows only installs packages whose signature chains to a trusted root. The p7x signature
     * cannot be checked here yet, so the package is taken unchecked in developer mode only.
     */
    if (!AxIsDeveloperModeEnabled())
    {
        Error = AxFormat(L"The signature of %ls cannot be checked on this system; turn on developer mode to install it unchecked.",
                         PackageFile);
        return FindEntry(Entries, SignatureName) ? CERT_E_UNTRUSTEDROOT : TRUST_E_NOSIGNATURE;
    }
    *Result |= AX_INSTALL_SIGNATURE_UNCHECKED;

    Status = ReadEntry(Package.Get(), *BlockMapItem, MaxBlockMapSize, BlockMapData);
    if (SUCCEEDED(Status))
        Status = ParseBlockMap(BlockMapData, Files, Error);
    if (SUCCEEDED(Status))
        Status = MatchBlockMap(Entries, Files, Error);
    if (FAILED(Status))
    {
        if (Error.empty())
            Error = L"Cannot read AppxBlockMap.xml.";
        return Status;
    }

    Status = ReadEntry(Package.Get(), *ManifestItem, AX_MANIFEST_MAX_SIZE, ManifestData);
    if (FAILED(Status))
    {
        Error = L"Cannot read AppxManifest.xml from the package.";
        return Status;
    }
    Status = AxReadManifest(ManifestData.data(), ManifestData.size(), Manifest, Error);
    if (FAILED(Status))
        return Status;
    FullName = Manifest.FullName;
    Folder = Roots.PackageRoot() + L"\\" + FullName;

    /* One full name has one location for every user */
    Status = Store.Open(Roots.Machine());
    if (SUCCEEDED(Status))
        Status = HRESULT_FROM_WIN32(Store.Find(L"Package", L"PackageFullName", FullName, &Existing));
    if (SUCCEEDED(Status) && Existing)
        Status = HRESULT_FROM_WIN32(AxReadPackage(Store, Existing, Row));
    if (FAILED(Status))
    {
        Error = AxFormat(L"Cannot read the package store (0x%08lx).", Status);
        return Status;
    }
    if (Existing && _wcsicmp(Row.InstalledLocation.c_str(), Folder.c_str()))
    {
        Error = AxFormat(L"%ls is already registered from %ls; unregister it first.", FullName.c_str(),
                         Row.InstalledLocation.c_str());
        return HRESULT_FROM_WIN32(ERROR_PACKAGE_ALREADY_EXISTS);
    }

    /* Like Windows, dependencies are resolved before anything is staged */
    if (!Manifest.Dependencies.empty())
    {
        std::vector<AxResolved> Suppliers;
        ULONG64 User;

        Status = HRESULT_FROM_WIN32(AxFindUser(Store, Roots.UserSid(), true, &User));
        if (FAILED(Status))
        {
            Error = AxFormat(L"Cannot read the package store (0x%08lx).", Status);
            return Status;
        }
        Status = AxResolveDependencies(Store, User, Manifest, Suppliers, Error);
        if (FAILED(Status))
            return Status;
    }

    /* Installed already for someone, so this user only needs the registration */
    if (!Existing || GetFileAttributesW((Folder + L"\\" + ManifestName).c_str()) == INVALID_FILE_ATTRIBUTES)
    {
        Status = CreatePackageRoot(Roots);
        if (FAILED(Status))
        {
            Error = AxFormat(L"Cannot create the package root %ls (0x%08lx).", Roots.PackageRoot().c_str(), Status);
            return Status;
        }

        /* Left over from an install that did not finish */
        Status = AxDeleteTree(Folder);
        if (SUCCEEDED(Status))
            Status = CreateFolderWith(Folder, Roots.TestFolders() ? nullptr : PackageSecurity);
        if (FAILED(Status))
        {
            Error = AxFormat(L"Cannot create %ls (0x%08lx).", Folder.c_str(), Status);
            return Status;
        }
        Unpacked = true;

        Status = Unpack(Package.Get(), Entries, Files, Folder, Error);
        if (FAILED(Status))
        {
            AxDeleteTree(Folder);
            return Status;
        }
    }

    Status = AxRegisterPackage(Roots, Folder.c_str(), nullptr, AX_REGISTER_INSTALLED, Registered, Error);
    if (FAILED(Status) && Unpacked && !Existing)
        AxDeleteTree(Folder);
    if (SUCCEEDED(Status))
    {
        OutputDebugStringW(AxFormat(L"appxdeploy: installed %ls without checking its signature (developer mode)\n",
                                    FullName.c_str()).c_str());
    }
    return Status;
}

HRESULT
AxDeleteInstalledFiles(
    _In_ const AxRoots &Roots,
    _In_ const std::wstring &FullName,
    _In_ const std::wstring &InstalledLocation)
{
    std::wstring Folder = Roots.PackageRoot() + L"\\" + FullName;
    HRESULT Status;

    /* A loose layout belongs to its developer */
    if (_wcsicmp(InstalledLocation.c_str(), Folder.c_str()))
        return S_OK;

    /* The registration is gone either way; files still in use stay behind like on Windows */
    Status = AxDeleteTree(Folder);
    if (FAILED(Status))
        OutputDebugStringW(AxFormat(L"appxdeploy: cannot delete %ls (0x%08lx)\n", Folder.c_str(), Status).c_str());
    return S_OK;
}
