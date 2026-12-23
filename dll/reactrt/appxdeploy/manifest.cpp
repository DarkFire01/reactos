/*
 * PROJECT:     ReactOS AppModel Deployment
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Reading and checking AppxManifest.xml
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.hpp"
#include <objbase.h>
#include <xmllite.h>
#include <wchar.h>
#include <memory>

/* kernel.appcore export without a public declaration */
extern "C"
LONG
WINAPI
VerifyPackagePublisher(
    _In_ PCWSTR publisher,
    _Out_opt_ UINT32 *kind);

namespace
{
    const WCHAR FoundationNamespace[] = L"http://schemas.microsoft.com/appx/manifest/foundation/windows10";
    const WCHAR XmlnsNamespace[] = L"http://www.w3.org/2000/xmlns/";

    /* At most this many applications per package */
    const size_t MaxApplications = 100;

    struct XmlAttribute
    {
        std::wstring Namespace;
        std::wstring Name;
        std::wstring Value;
    };

    /* The manifest as a tree; it is small, so reading it whole keeps the checks simple */
    struct XmlNode
    {
        std::wstring Namespace;
        std::wstring Name;
        std::wstring Text;
        UINT Line = 0;
        std::vector<XmlAttribute> Attributes;
        std::vector<std::unique_ptr<XmlNode>> Children;

        const XmlNode *
        Child(
            _In_ PCWSTR LocalName) const
        {
            for (const auto &Node : Children)
            {
                if (Node->Name == LocalName)
                    return Node.get();
            }
            return nullptr;
        }

        std::vector<const XmlNode *>
        All(
            _In_ PCWSTR LocalName) const
        {
            std::vector<const XmlNode *> Found;

            for (const auto &Node : Children)
            {
                if (Node->Name == LocalName)
                    Found.push_back(Node.get());
            }
            return Found;
        }

        /* An attribute by local name; Qualified also accepts one from a namespace */
        const std::wstring *
        Attribute(
            _In_ PCWSTR LocalName,
            _In_ bool Qualified = false) const
        {
            for (const auto &Item : Attributes)
            {
                if (Item.Name == LocalName && (Qualified || Item.Namespace.empty()))
                    return &Item.Value;
            }
            return nullptr;
        }
    };

    class ManifestReader
    {
    public:
        ManifestReader(
            _Inout_ AxManifest &Manifest,
            _Inout_ std::wstring &Error) : m_Manifest(Manifest), m_Error(Error)
        {
        }

        HRESULT
        Load(
            _In_ const std::wstring &Path);

        HRESULT
        Parse(
            _In_reads_bytes_(Size) const VOID *Data,
            _In_ SIZE_T Size);

        HRESULT Check();

    private:
        HRESULT
        Fail(
            _In_ const XmlNode *Node,
            _In_z_ _Printf_format_string_ PCWSTR Format,
            ...);

        HRESULT
        Required(
            _In_ const XmlNode *Node,
            _In_ PCWSTR Name,
            _Out_ std::wstring &Value);

        HRESULT
        Version(
            _In_ const XmlNode *Node,
            _In_ PCWSTR Name,
            _In_ bool Needed,
            _Out_ UINT64 *Value);

        HRESULT
        Boolean(
            _In_ const XmlNode *Node,
            _Out_ bool *Value);

        HRESULT CheckIdentity();
        HRESULT CheckProperties();
        HRESULT CheckDependencies();
        HRESULT CheckApplications();
        HRESULT CheckCapabilities();

        HRESULT
        CheckExtensions(
            _In_opt_ const XmlNode *Extensions,
            _Out_ std::vector<AxServer> &Servers);

        HRESULT
        CheckServer(
            _In_ const XmlNode *Node,
            _In_ bool OutOfProcess,
            _Out_ AxServer &Server);

        HRESULT
        CheckAliases(
            _In_opt_ const XmlNode *Extensions,
            _Inout_ AxApplication &Application);

        AxManifest &m_Manifest;
        std::wstring &m_Error;
        std::unique_ptr<XmlNode> m_Root;
        std::vector<std::wstring> m_ClassIds;
        std::vector<std::wstring> m_ServerNames;
        std::vector<std::wstring> m_AliasNames;
    };

    bool
    ParseVersion(
        _In_ const std::wstring &Text,
        _Out_ UINT64 *Version)
    {
        PCWSTR Cursor = Text.c_str();

        *Version = 0;
        for (UINT Field = 0; Field < 4; Field++)
        {
            ULONG Value = 0;
            UINT Digits = 0;

            while (*Cursor >= L'0' && *Cursor <= L'9' && Digits < 6)
            {
                Value = Value * 10 + (*Cursor++ - L'0');
                Digits++;
            }
            if (!Digits || Value > 0xFFFF)
                return false;
            *Version = (*Version << 16) | Value;
            if (Field < 3 && *Cursor++ != L'.')
                return false;
        }
        return *Cursor == UNICODE_NULL;
    }

    /* 3 to 50 letters, digits, dots and dashes, not ending in a dot and not a device name */
    bool
    IsPackageName(
        _In_ const std::wstring &Name)
    {
        static const PCWSTR Devices[] = { L"CON", L"PRN", L"AUX", L"NUL", L"COM1", L"COM2", L"COM3", L"COM4",
                                          L"COM5", L"COM6", L"COM7", L"COM8", L"COM9", L"LPT1", L"LPT2", L"LPT3",
                                          L"LPT4", L"LPT5", L"LPT6", L"LPT7", L"LPT8", L"LPT9" };
        std::wstring Stem = Name.substr(0, Name.find(L'.'));

        if (Name.size() < 3 || Name.size() > 50 || Name.back() == L'.')
            return false;
        for (WCHAR Char : Name)
        {
            if (!iswascii(Char) || (!iswalnum(Char) && Char != L'.' && Char != L'-'))
                return false;
        }
        for (PCWSTR Device : Devices)
        {
            if (!_wcsicmp(Stem.c_str(), Device))
                return false;
        }
        return true;
    }

    /* A distinguished name such as CN=Contoso, O=Contoso */
    bool
    IsPublisher(
        _In_ const std::wstring &Publisher)
    {
        size_t Equals = Publisher.find(L'=');

        if (!Equals || Equals == std::wstring::npos || VerifyPackagePublisher(Publisher.c_str(), nullptr) != ERROR_SUCCESS)
            return false;
        for (size_t Index = 0; Index < Equals; Index++)
        {
            if (!iswascii(Publisher[Index]) || (!iswalnum(Publisher[Index]) && Publisher[Index] != L'.'))
                return false;
        }
        return true;
    }

    bool
    SameText(
        _In_ const std::wstring &First,
        _In_ const std::wstring &Second)
    {
        return !_wcsicmp(First.c_str(), Second.c_str());
    }

    bool
    Contains(
        _In_ const std::vector<std::wstring> &List,
        _In_ const std::wstring &Text)
    {
        for (const auto &Item : List)
        {
            if (SameText(Item, Text))
                return true;
        }
        return false;
    }

    /* The class of a <Capability> follows its namespace: rescap is restricted, wincap is Windows */
    DWORD
    CapabilityClass(
        _In_ const std::wstring &Namespace)
    {
        static const WCHAR Restricted[] = L"/restrictedcapabilities";
        size_t Length = RTL_NUMBER_OF(Restricted) - 1;

        if (Namespace.size() >= Length && !Namespace.compare(Namespace.size() - Length, Length, Restricted))
            return AX_CAPABILITY_RESTRICTED;
        if (Namespace.find(L"/windowscapabilities") != std::wstring::npos)
            return AX_CAPABILITY_WINDOWS;
        return AX_CAPABILITY_GENERAL;
    }
}

HRESULT
ManifestReader::Fail(
    _In_ const XmlNode *Node,
    _In_z_ _Printf_format_string_ PCWSTR Format,
    ...)
{
    WCHAR Message[768];
    va_list Arguments;

    va_start(Arguments, Format);
    _vsnwprintf(Message, RTL_NUMBER_OF(Message), Format, Arguments);
    va_end(Arguments);
    Message[RTL_NUMBER_OF(Message) - 1] = UNICODE_NULL;

    if (Node)
        m_Error = AxFormat(L"AppxManifest.xml line %u: %ls", Node->Line, Message);
    else
        m_Error = AxFormat(L"AppxManifest.xml: %ls", Message);
    return APPX_E_INVALID_MANIFEST;
}

HRESULT
ManifestReader::Load(
    _In_ const std::wstring &Path)
{
    std::vector<BYTE> Data;
    LARGE_INTEGER Size;
    HANDLE File;
    DWORD Read = 0;
    HRESULT Status;

    File = CreateFileW(Path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (File == INVALID_HANDLE_VALUE)
    {
        Status = HRESULT_FROM_WIN32(GetLastError());
        m_Error = AxFormat(L"Cannot open %ls.", Path.c_str());
        return Status;
    }

    if (!GetFileSizeEx(File, &Size) || Size.QuadPart > AX_MANIFEST_MAX_SIZE)
    {
        Status = HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
    }
    else
    {
        Data.resize((size_t)Size.QuadPart);
        Status = ReadFile(File, Data.data(), (DWORD)Data.size(), &Read, nullptr) ? S_OK : HRESULT_FROM_WIN32(GetLastError());
    }
    CloseHandle(File);
    if (FAILED(Status))
    {
        m_Error = AxFormat(L"Cannot read %ls.", Path.c_str());
        return Status;
    }
    return Parse(Data.data(), Read);
}

HRESULT
ManifestReader::Parse(
    _In_reads_bytes_(Size) const VOID *Data,
    _In_ SIZE_T Size)
{
    std::vector<XmlNode *> Open;
    IXmlReader *Reader = nullptr;
    IStream *Stream = nullptr;
    HGLOBAL Memory;
    ULARGE_INTEGER Length;
    XmlNodeType Type;
    HRESULT Status;

    /* The reader works on a stream ole32 provides */
    Memory = GlobalAlloc(GMEM_MOVEABLE, Size + 1);
    if (!Memory)
        return E_OUTOFMEMORY;
    memcpy(GlobalLock(Memory), Data, Size);
    GlobalUnlock(Memory);
    Status = CreateStreamOnHGlobal(Memory, TRUE, &Stream);
    if (FAILED(Status))
    {
        GlobalFree(Memory);
        m_Error = L"Cannot read AppxManifest.xml.";
        return Status;
    }
    Length.QuadPart = Size;
    Stream->SetSize(Length);

    Status = CreateXmlReader(__uuidof(IXmlReader), (void **)&Reader, nullptr);
    if (SUCCEEDED(Status))
    {
        /* Manifests may not carry a DTD */
        Reader->SetProperty(XmlReaderProperty_DtdProcessing, DtdProcessing_Prohibit);
        Status = Reader->SetInput(Stream);
    }

    while (SUCCEEDED(Status) && (Status = Reader->Read(&Type)) == S_OK)
    {
        PCWSTR Text;
        UINT Length;

        if (Type == XmlNodeType_Element)
        {
            auto Node = std::make_unique<XmlNode>();
            XmlNode *Added = Node.get();
            BOOL Empty = Reader->IsEmptyElement();

            Reader->GetLineNumber(&Node->Line);
            Status = Reader->GetNamespaceUri(&Text, &Length);
            if (SUCCEEDED(Status))
                Node->Namespace.assign(Text, Length);
            if (SUCCEEDED(Status))
                Status = Reader->GetLocalName(&Text, &Length);
            if (SUCCEEDED(Status))
                Node->Name.assign(Text, Length);

            for (HRESULT More = Reader->MoveToFirstAttribute(); SUCCEEDED(Status) && More == S_OK;
                 More = Reader->MoveToNextAttribute())
            {
                XmlAttribute Item;

                Status = Reader->GetNamespaceUri(&Text, &Length);
                if (SUCCEEDED(Status))
                    Item.Namespace.assign(Text, Length);
                if (SUCCEEDED(Status))
                    Status = Reader->GetLocalName(&Text, &Length);
                if (SUCCEEDED(Status))
                    Item.Name.assign(Text, Length);
                if (SUCCEEDED(Status))
                    Status = Reader->GetValue(&Text, &Length);
                if (SUCCEEDED(Status))
                    Item.Value.assign(Text, Length);
                if (SUCCEEDED(Status) && Item.Namespace != XmlnsNamespace && Item.Name != L"xmlns")
                    Node->Attributes.push_back(std::move(Item));
            }
            Reader->MoveToElement();

            if (Open.empty())
            {
                if (m_Root)
                    Status = WC_E_SYNTAX;
                m_Root = std::move(Node);
            }
            else
            {
                Open.back()->Children.push_back(std::move(Node));
            }
            if (!Empty)
                Open.push_back(Added);
        }
        else if (Type == XmlNodeType_EndElement)
        {
            if (!Open.empty())
                Open.pop_back();
        }
        else if ((Type == XmlNodeType_Text || Type == XmlNodeType_CDATA) && !Open.empty())
        {
            Status = Reader->GetValue(&Text, &Length);
            if (SUCCEEDED(Status))
                Open.back()->Text.append(Text, Length);
        }
    }

    if (FAILED(Status))
    {
        UINT Line = 0;
        UINT Column = 0;

        if (Reader)
        {
            Reader->GetLineNumber(&Line);
            Reader->GetLinePosition(&Column);
        }
        m_Error = AxFormat(L"AppxManifest.xml line %u, column %u: the XML is not well formed (0x%08lx).", Line, Column, Status);
        Status = APPX_E_INVALID_MANIFEST;
    }
    else if (!m_Root)
    {
        Status = Fail(nullptr, L"the file has no root element.");
    }
    else
    {
        Status = S_OK;
    }

    if (Reader)
        Reader->Release();
    Stream->Release();
    return Status;
}

HRESULT
ManifestReader::Required(
    _In_ const XmlNode *Node,
    _In_ PCWSTR Name,
    _Out_ std::wstring &Value)
{
    const std::wstring *Found = Node->Attribute(Name);

    if (!Found || Found->empty())
        return Fail(Node, L"<%ls> needs the %ls attribute.", Node->Name.c_str(), Name);
    Value = *Found;
    return S_OK;
}

HRESULT
ManifestReader::Version(
    _In_ const XmlNode *Node,
    _In_ PCWSTR Name,
    _In_ bool Needed,
    _Out_ UINT64 *Value)
{
    const std::wstring *Found = Node->Attribute(Name);

    *Value = 0;
    if (!Found)
        return Needed ? Fail(Node, L"<%ls> needs the %ls attribute.", Node->Name.c_str(), Name) : S_OK;
    if (!ParseVersion(*Found, Value))
        return Fail(Node, L"%ls=\"%ls\" is not a version of four numbers from 0 to 65535.", Name, Found->c_str());
    return S_OK;
}

HRESULT
ManifestReader::Boolean(
    _In_ const XmlNode *Node,
    _Out_ bool *Value)
{
    std::wstring Text = Node->Text;

    while (!Text.empty() && iswspace(Text.back()))
        Text.pop_back();
    while (!Text.empty() && iswspace(Text.front()))
        Text.erase(0, 1);
    if (Text == L"true" || Text == L"1")
        *Value = true;
    else if (Text == L"false" || Text == L"0")
        *Value = false;
    else
        return Fail(Node, L"<%ls> must be true or false.", Node->Name.c_str());
    return S_OK;
}

HRESULT
ManifestReader::CheckIdentity()
{
    static const struct { PCWSTR Text; UINT32 Value; } Architectures[] = {
        { L"x86", PROCESSOR_ARCHITECTURE_INTEL },
        { L"x64", PROCESSOR_ARCHITECTURE_AMD64 },
        { L"arm", PROCESSOR_ARCHITECTURE_ARM },
        { L"arm64", PROCESSOR_ARCHITECTURE_ARM64 },
        { L"neutral", PROCESSOR_ARCHITECTURE_NEUTRAL },
        { L"x86a64", PROCESSOR_ARCHITECTURE_IA32_ON_ARM64 },
    };
    const XmlNode *Identity = m_Root->Child(L"Identity");
    const std::wstring *Text;
    HRESULT Status;

    if (!Identity)
        return Fail(m_Root.get(), L"<Package> has no <Identity>.");

    Status = Required(Identity, L"Name", m_Manifest.Name);
    if (SUCCEEDED(Status) && !IsPackageName(m_Manifest.Name))
        Status = Fail(Identity, L"Name=\"%ls\" is not a valid package name: 3 to 50 letters, digits, dots and dashes.",
                      m_Manifest.Name.c_str());
    if (SUCCEEDED(Status))
        Status = Required(Identity, L"Publisher", m_Manifest.Publisher);
    if (SUCCEEDED(Status) && !IsPublisher(m_Manifest.Publisher))
        Status = Fail(Identity, L"Publisher=\"%ls\" is not a distinguished name such as CN=Contoso.", m_Manifest.Publisher.c_str());
    if (SUCCEEDED(Status))
        Status = Version(Identity, L"Version", true, &m_Manifest.Version);
    if (FAILED(Status))
        return Status;

    Text = Identity->Attribute(L"ProcessorArchitecture");
    if (Text)
    {
        bool Known = false;

        for (const auto &Architecture : Architectures)
        {
            if (*Text == Architecture.Text)
            {
                m_Manifest.Architecture = Architecture.Value;
                Known = true;
            }
        }
        if (!Known)
            return Fail(Identity, L"ProcessorArchitecture=\"%ls\" is not one of x86, x64, arm, arm64, x86a64 or neutral.",
                        Text->c_str());
    }

    Text = Identity->Attribute(L"ResourceId");
    if (Text)
        m_Manifest.ResourceId = *Text;

    Status = AxDeriveNames(m_Manifest);
    if (FAILED(Status))
        return Fail(Identity, L"the identity does not form a valid package full name (0x%08lx).", Status);
    return S_OK;
}

HRESULT
ManifestReader::CheckProperties()
{
    const XmlNode *Properties = m_Root->Child(L"Properties");
    const XmlNode *Node;
    bool Flag;
    HRESULT Status;

    if (!Properties)
        return Fail(m_Root.get(), L"<Package> has no <Properties>.");

    static const PCWSTR Needed[] = { L"DisplayName", L"PublisherDisplayName", L"Logo" };
    std::wstring *Targets[] = { &m_Manifest.DisplayName, &m_Manifest.PublisherDisplayName, &m_Manifest.Logo };
    for (size_t Index = 0; Index < RTL_NUMBER_OF(Needed); Index++)
    {
        Node = Properties->Child(Needed[Index]);
        if (!Node || Node->Text.empty())
            return Fail(Properties, L"<Properties> needs a <%ls>.", Needed[Index]);
        *Targets[Index] = Node->Text;
    }

    Node = Properties->Child(L"Framework");
    if (Node)
    {
        Status = Boolean(Node, &Flag);
        if (FAILED(Status))
            return Status;
        if (Flag)
            m_Manifest.Type = AX_TYPE_FRAMEWORK;
    }
    Node = Properties->Child(L"ResourcePackage");
    if (Node)
    {
        Status = Boolean(Node, &Flag);
        if (FAILED(Status))
            return Status;
        if (Flag && m_Manifest.Type == AX_TYPE_FRAMEWORK)
            return Fail(Node, L"a package cannot be both a framework and a resource package.");
        if (Flag)
            m_Manifest.Type = AX_TYPE_RESOURCE;
    }
    return S_OK;
}

HRESULT
ManifestReader::CheckDependencies()
{
    const XmlNode *Dependencies = m_Root->Child(L"Dependencies");
    HRESULT Status;

    if (!Dependencies)
        return Fail(m_Root.get(), L"<Package> has no <Dependencies>.");

    for (const XmlNode *Node : Dependencies->All(L"TargetDeviceFamily"))
    {
        AxDeviceFamily Family;

        Status = Required(Node, L"Name", Family.Name);
        if (SUCCEEDED(Status))
            Status = Version(Node, L"MinVersion", true, &Family.MinVersion);
        if (SUCCEEDED(Status))
            Status = Version(Node, L"MaxVersionTested", true, &Family.MaxVersionTested);
        if (FAILED(Status))
            return Status;
        m_Manifest.DeviceFamilies.push_back(std::move(Family));
    }
    if (m_Manifest.DeviceFamilies.empty())
        return Fail(Dependencies, L"<Dependencies> needs at least one <TargetDeviceFamily>.");

    for (const XmlNode *Node : Dependencies->All(L"PackageDependency"))
    {
        AxDependency Dependency;

        Status = Required(Node, L"Name", Dependency.Name);
        if (SUCCEEDED(Status) && !IsPackageName(Dependency.Name))
            Status = Fail(Node, L"Name=\"%ls\" is not a valid package name.", Dependency.Name.c_str());
        if (SUCCEEDED(Status))
            Status = Required(Node, L"Publisher", Dependency.Publisher);
        if (SUCCEEDED(Status) && !IsPublisher(Dependency.Publisher))
            Status = Fail(Node, L"Publisher=\"%ls\" is not a distinguished name.", Dependency.Publisher.c_str());
        if (SUCCEEDED(Status))
            Status = Version(Node, L"MinVersion", false, &Dependency.MinVersion);
        if (FAILED(Status))
            return Status;
        for (const auto &Other : m_Manifest.Dependencies)
        {
            if (SameText(Other.Name, Dependency.Name) && Other.Publisher == Dependency.Publisher)
                return Fail(Node, L"the dependency on %ls is declared twice.", Dependency.Name.c_str());
        }
        m_Manifest.Dependencies.push_back(std::move(Dependency));
    }
    return S_OK;
}

HRESULT
ManifestReader::CheckServer(
    _In_ const XmlNode *Node,
    _In_ bool OutOfProcess,
    _Out_ AxServer &Server)
{
    static const struct { PCWSTR Text; DWORD Value; } Threading[] = {
        { L"both", 0 }, { L"STA", 1 }, { L"MTA", 2 },
    };
    const XmlNode *Path = Node->Child(L"Path");
    const XmlNode *Instancing = Node->Child(L"Instancing");
    const std::wstring *Identity = Node->Attribute(L"IdentityType", true);
    HRESULT Status;

    Server = AxServer();
    Server.OutOfProcess = OutOfProcess;
    if (!Path || Path->Text.empty())
        return Fail(Node, L"<%ls> needs a <Path>.", Node->Name.c_str());
    Server.Path = Path->Text;

    if (OutOfProcess)
    {
        Status = Required(Node, L"ServerName", Server.Name);
        if (FAILED(Status))
            return Status;
        if (Contains(m_ServerNames, Server.Name))
            return Fail(Node, L"the server %ls is declared twice.", Server.Name.c_str());
        m_ServerNames.push_back(Server.Name);

        if (Instancing && Instancing->Text == L"multipleInstances")
            Server.Instancing = 1;
        else if (Instancing && Instancing->Text != L"singleInstance")
            return Fail(Instancing, L"<Instancing> must be singleInstance or multipleInstances.");

        if (Identity && *Identity == L"activateAsPackage")
            Server.IdentityType = AX_IDENTITY_PACKAGE;
        else if (Identity && *Identity != L"activateAsActivator")
            return Fail(Node, L"IdentityType must be activateAsActivator or activateAsPackage.");
    }

    for (const XmlNode *Class : Node->All(L"ActivatableClass"))
    {
        AxClass Entry;

        Status = Required(Class, L"ActivatableClassId", Entry.Id);
        if (FAILED(Status))
            return Status;
        if (Contains(m_ClassIds, Entry.Id))
            return Fail(Class, L"the activatable class %ls is declared twice.", Entry.Id.c_str());
        m_ClassIds.push_back(Entry.Id);

        if (!OutOfProcess)
        {
            std::wstring Model;
            bool Known = false;

            Status = Required(Class, L"ThreadingModel", Model);
            if (FAILED(Status))
                return Status;
            for (const auto &Choice : Threading)
            {
                if (Model == Choice.Text)
                {
                    Entry.Threading = Choice.Value;
                    Known = true;
                }
            }
            if (!Known)
                return Fail(Class, L"ThreadingModel must be both, STA or MTA.");
        }
        Server.Classes.push_back(std::move(Entry));
    }
    if (Server.Classes.empty())
        return Fail(Node, L"<%ls> needs at least one <ActivatableClass>.", Node->Name.c_str());
    return S_OK;
}

HRESULT
ManifestReader::CheckExtensions(
    _In_opt_ const XmlNode *Extensions,
    _Out_ std::vector<AxServer> &Servers)
{
    HRESULT Status;

    Servers.clear();
    if (!Extensions)
        return S_OK;

    for (const XmlNode *Extension : Extensions->All(L"Extension"))
    {
        const std::wstring *Category = Extension->Attribute(L"Category");
        bool OutOfProcess;

        if (!Category)
            return Fail(Extension, L"<Extension> needs the Category attribute.");
        if (*Category == L"windows.activatableClass.inProcessServer")
            OutOfProcess = false;
        else if (*Category == L"windows.activatableClass.outOfProcessServer")
            OutOfProcess = true;
        else
            continue;

        for (const XmlNode *Node : Extension->All(OutOfProcess ? L"OutOfProcessServer" : L"InProcessServer"))
        {
            AxServer Server;

            Status = CheckServer(Node, OutOfProcess, Server);
            if (FAILED(Status))
                return Status;
            Servers.push_back(std::move(Server));
        }
    }
    return S_OK;
}

/* uap3:, uap5: and later declare the extension; desktop:, uap5: and uap8: the alias names */
HRESULT
ManifestReader::CheckAliases(
    _In_opt_ const XmlNode *Extensions,
    _Inout_ AxApplication &Application)
{
    if (!Extensions)
        return S_OK;

    for (const XmlNode *Extension : Extensions->All(L"Extension"))
    {
        const std::wstring *Category = Extension->Attribute(L"Category");
        const std::wstring *Override = Extension->Attribute(L"Executable");
        const XmlNode *Group;

        if (!Category || *Category != L"windows.appExecutionAlias")
            continue;
        Group = Extension->Child(L"AppExecutionAlias");
        if (!Group)
            return Fail(Extension, L"the appExecutionAlias extension needs an <AppExecutionAlias>.");

        for (const XmlNode *Node : Group->All(L"ExecutionAlias"))
        {
            AxAlias Alias;
            HRESULT Status;
            size_t Dot;

            Status = Required(Node, L"Alias", Alias.Name);
            if (FAILED(Status))
                return Status;
            Dot = Alias.Name.rfind(L'.');
            if (Dot == std::wstring::npos || _wcsicmp(Alias.Name.c_str() + Dot, L".exe") ||
                Alias.Name.find_first_of(L"\\/:*?\"<>|") != std::wstring::npos)
            {
                return Fail(Node, L"Alias=\"%ls\" must be a file name ending in .exe.", Alias.Name.c_str());
            }
            if (Contains(m_AliasNames, Alias.Name))
                return Fail(Node, L"the alias %ls is declared twice.", Alias.Name.c_str());
            m_AliasNames.push_back(Alias.Name);

            if (Override)
                Alias.Executable = *Override;
            Application.Aliases.push_back(std::move(Alias));
        }
    }
    return S_OK;
}

HRESULT
ManifestReader::CheckApplications()
{
    const XmlNode *Applications = m_Root->Child(L"Applications");
    std::vector<std::wstring> Ids;
    HRESULT Status;

    if (!Applications)
        return S_OK;
    if (m_Manifest.Type != AX_TYPE_MAIN)
        return Fail(Applications, L"only a main package can declare applications.");

    for (const XmlNode *Node : Applications->All(L"Application"))
    {
        const XmlNode *Visual = Node->Child(L"VisualElements");
        const std::wstring *Text;
        AxApplication Application;

        if (m_Manifest.Applications.size() == MaxApplications)
            return Fail(Node, L"a package can declare at most %u applications.", (UINT)MaxApplications);

        Status = Required(Node, L"Id", Application.Id);
        if (FAILED(Status))
            return Status;
        if (VerifyPackageRelativeApplicationId(Application.Id.c_str()) != ERROR_SUCCESS)
            return Fail(Node, L"Id=\"%ls\" is not a valid application id: it must start with a letter and hold only letters, digits and dots.",
                        Application.Id.c_str());
        if (Contains(Ids, Application.Id))
            return Fail(Node, L"the application %ls is declared twice.", Application.Id.c_str());
        Ids.push_back(Application.Id);

        Text = Node->Attribute(L"Executable");
        if (Text)
            Application.Executable = *Text;
        Text = Node->Attribute(L"EntryPoint");
        if (Text)
            Application.EntryPoint = *Text;
        Text = Node->Attribute(L"StartPage");
        if (Text)
            Application.StartPage = *Text;
        Text = Node->Attribute(L"RuntimeBehavior", true);
        if (Text)
            Application.RuntimeBehavior = *Text;
        if (Application.Executable.empty() == Application.StartPage.empty())
            return Fail(Node, L"application %ls needs either Executable or StartPage.", Application.Id.c_str());

        /* A manifest read out of a package file has no folder yet */
        if (!Application.Executable.empty() && !m_Manifest.Folder.empty())
        {
            DWORD Attributes = GetFileAttributesW((m_Manifest.Folder + L"\\" + Application.Executable).c_str());

            if (Attributes == INVALID_FILE_ATTRIBUTES || (Attributes & FILE_ATTRIBUTE_DIRECTORY))
            {
                m_Error = AxFormat(L"AppxManifest.xml line %u: the executable %ls of application %ls is not in %ls.",
                                   Node->Line, Application.Executable.c_str(), Application.Id.c_str(), m_Manifest.Folder.c_str());
                return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
            }
        }

        if (!Visual)
            return Fail(Node, L"application %ls has no <VisualElements>.", Application.Id.c_str());
        Status = Required(Visual, L"DisplayName", Application.DisplayName);
        if (FAILED(Status))
            return Status;
        Text = Visual->Attribute(L"Description");
        if (Text)
            Application.Description = *Text;
        Text = Visual->Attribute(L"Square150x150Logo");
        if (Text)
            Application.Square150x150Logo = *Text;

        /* desktop4: and iot2: both declare it */
        Text = Node->Attribute(L"SupportsMultipleInstances", true);
        Application.SupportsMultipleInstances = Text && (*Text == L"true" || *Text == L"1");

        Status = CheckExtensions(Node->Child(L"Extensions"), Application.Servers);
        if (SUCCEEDED(Status))
            Status = CheckAliases(Node->Child(L"Extensions"), Application);
        if (FAILED(Status))
            return Status;
        m_Manifest.Applications.push_back(std::move(Application));
    }
    return S_OK;
}

HRESULT
ManifestReader::CheckCapabilities()
{
    const XmlNode *Capabilities = m_Root->Child(L"Capabilities");

    if (!Capabilities)
        return S_OK;
    for (const auto &Node : Capabilities->Children)
    {
        AxCapability Capability;
        HRESULT Status;

        if (Node->Name == L"DeviceCapability")
            Capability.Kind = AX_CAPABILITY_DEVICE;
        else if (Node->Name == L"CustomCapability")
            Capability.Kind = AX_CAPABILITY_CUSTOM;
        else if (Node->Name == L"Capability")
            Capability.Kind = CapabilityClass(Node->Namespace);
        else
            continue;

        Status = Required(Node.get(), L"Name", Capability.Name);
        if (FAILED(Status))
            return Status;
        m_Manifest.Capabilities.push_back(std::move(Capability));
    }
    return S_OK;
}

HRESULT
ManifestReader::Check()
{
    HRESULT Status;

    if (m_Root->Name != L"Package" || m_Root->Namespace != FoundationNamespace)
        return Fail(m_Root.get(), L"the root element must be <Package> in %ls.", FoundationNamespace);

    Status = CheckIdentity();
    if (SUCCEEDED(Status))
        Status = CheckProperties();
    if (SUCCEEDED(Status))
        Status = CheckDependencies();
    if (SUCCEEDED(Status))
        Status = CheckApplications();
    if (SUCCEEDED(Status))
        Status = CheckExtensions(m_Root->Child(L"Extensions"), m_Manifest.Servers);
    if (SUCCEEDED(Status))
        Status = CheckCapabilities();
    return Status;
}

HRESULT
AxLoadManifest(
    _In_ PCWSTR Folder,
    _Out_ AxManifest &Manifest,
    _Out_ std::wstring &Error)
{
    WCHAR Full[MAX_PATH];
    DWORD Length;
    HRESULT Status;

    Manifest = AxManifest();
    Error.clear();

    Length = GetFullPathNameW(Folder, RTL_NUMBER_OF(Full), Full, nullptr);
    if (!Length || Length >= RTL_NUMBER_OF(Full))
    {
        Error = AxFormat(L"%ls is not a usable folder path.", Folder);
        return HRESULT_FROM_WIN32(ERROR_BAD_PATHNAME);
    }
    Manifest.Folder.assign(Full, Length);
    while (Manifest.Folder.size() > 3 && Manifest.Folder.back() == L'\\')
        Manifest.Folder.pop_back();

    ManifestReader Reader(Manifest, Error);
    Status = Reader.Load(Manifest.Folder + L"\\AppxManifest.xml");
    if (SUCCEEDED(Status))
        Status = Reader.Check();
    return Status;
}

HRESULT
AxReadManifest(
    _In_reads_bytes_(Size) const VOID *Data,
    _In_ SIZE_T Size,
    _Out_ AxManifest &Manifest,
    _Out_ std::wstring &Error)
{
    HRESULT Status;

    Manifest = AxManifest();
    Error.clear();
    if (Size > AX_MANIFEST_MAX_SIZE)
        return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);

    ManifestReader Reader(Manifest, Error);
    Status = Reader.Parse(Data, Size);
    if (SUCCEEDED(Status))
        Status = Reader.Check();
    return Status;
}
