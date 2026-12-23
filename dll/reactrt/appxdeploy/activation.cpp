/*
 * PROJECT:     ReactOS AppModel Deployment
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Activatable class and server registration of a package
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.hpp"

/*
 * HKCU\Software\Classes\ActivatableClasses\Package\<full name> holds ActivatableClassId\<class> and
 * Server\<server>, the same layout Windows keeps in the package's ActivationStore.dat.
 */
#define AX_CLASSES_ROOT L"Software\\Classes\\ActivatableClasses\\Package\\"

/* The Windows.Launch extension catalog: <full name>\ActivatableClassId\<app id> for every app CoreApplication runs */
#define AX_LAUNCH_ROOT L"Software\\Classes\\Extensions\\ContractId\\Windows.Launch\\PackageId\\"

/* advapi32 export that the ReactOS headers do not declare yet */
extern "C"
BOOL
WINAPI
AddMandatoryAce(
    _Inout_ PACL pAcl,
    _In_ DWORD dwAceRevision,
    _In_ DWORD AceFlags,
    _In_ DWORD MandatoryPolicy,
    _In_ PSID pLabelSid);

/* COM_RIGHTS_EXECUTE, COM_RIGHTS_EXECUTE_LOCAL and COM_RIGHTS_ACTIVATE_LOCAL */
#define AX_SERVER_RIGHTS 0x0000000B

namespace
{
    const WCHAR Base32Digits[] = L"0123456789abcdefghjkmnpqrstvwxyz";

    /* Every app with a CoreApplication entry point gets these two background task classes */
    const WCHAR TaskContract[] = L"windows.backgroundTasks";
    const WCHAR DefaultTaskEntryPoint[] = L"Windows.ApplicationModel.Core.DefaultInProcBackgroundTask";
    const WCHAR ServiceWorkerEntryPoint[] = L"Windows.Internal.ServiceWorker.ServiceWorkerBackgroundTask";
    const WCHAR TaskHost[] = L"backgroundTaskHost.exe";
    const WCHAR ExeServer[] = L"ExeServerRegistration";

    /* The application id Windows gives servers activated as the package itself, not as one of its apps */
    const WCHAR PackageApplicationId[] = L"ppleae38af2e007f4358a809ac99a64a67c1";

    /* Windows never hands out the first name; it uses the second in its place */
    const WCHAR SkippedName[] = L"AppXdbszz9cysstkgdz6xk17sywkqb7gjj0v";
    const WCHAR SkippedNameReplacement[] = L"AppXqj98qxeaynz6dv4459ayz6bnqxbyaqcs";

    std::wstring
    LowerAscii(
        _In_ const std::wstring &Text)
    {
        std::wstring Lower = Text;

        for (WCHAR &Char : Lower)
        {
            if (Char >= L'A' && Char <= L'Z')
                Char += L'a' - L'A';
        }
        return Lower;
    }

    /*
     * Generated class and server names: <application id>.AppX<hash>.mca, the hash being the first 160 bits
     * of SHA-256 over the family name, the application id and two more strings, as base32.
     */
    HRESULT
    GeneratedName(
        _In_ const AxManifest &Manifest,
        _In_ const std::wstring &ApplicationId,
        _In_ PCWSTR First,
        _In_ PCWSTR Second,
        _Out_ std::wstring &Name)
    {
        std::wstring Family = LowerAscii(Manifest.FamilyName);
        std::wstring FirstLower = LowerAscii(First);
        std::wstring SecondLower = LowerAscii(Second);
        std::wstring Hashed = L"AppX";
        UCHAR Digest[32];
        UINT64 Bits = 0;
        UINT Pending = 0;
        HRESULT Status;

        Status = AxSha256({ { Family.data(), (ULONG)(Family.size() * sizeof(WCHAR)) },
                            { ApplicationId.data(), (ULONG)(ApplicationId.size() * sizeof(WCHAR)) },
                            { FirstLower.data(), (ULONG)(FirstLower.size() * sizeof(WCHAR)) },
                            { SecondLower.data(), (ULONG)(SecondLower.size() * sizeof(WCHAR)) } },
                          Digest);
        if (FAILED(Status))
            return Status;

        for (UINT Index = 0; Index < 20; Index++)
        {
            Bits = (Bits << 8) | Digest[Index];
            Pending += 8;
            while (Pending >= 5)
            {
                Pending -= 5;
                Hashed.push_back(Base32Digits[(Bits >> Pending) & 0x1F]);
            }
        }
        if (Hashed == SkippedName)
            Hashed = SkippedNameReplacement;

        Name = ApplicationId + L"." + Hashed + L".mca";
        return S_OK;
    }

    VOID
    WellKnownSid(
        _Out_ std::vector<BYTE> &Sid,
        _In_ SID_IDENTIFIER_AUTHORITY Authority,
        _In_ std::initializer_list<DWORD> SubAuthorities)
    {
        BYTE Count = (BYTE)SubAuthorities.size();
        BYTE Index = 0;

        Sid.assign(GetSidLengthRequired(Count), 0);
        InitializeSid((PSID)Sid.data(), &Authority, Count);
        for (DWORD SubAuthority : SubAuthorities)
            *GetSidSubAuthority((PSID)Sid.data(), Index++) = SubAuthority;
    }

    DWORD
    AceSize(
        _In_ const std::vector<BYTE> &Sid)
    {
        return (DWORD)(sizeof(ACCESS_ALLOWED_ACE) - sizeof(DWORD) + Sid.size());
    }

    /*
     * Launch and access permissions of a server, self relative with the SACL first, then the DACL, the owner
     * and the group. A server running as the package admits the system, administrators, users and the package
     * and carries a no execute up low label; a server running as its activator admits users and any package.
     */
    std::vector<BYTE>
    ServerPermissions(
        _In_opt_ PSID PackageSid)
    {
        static SID_IDENTIFIER_AUTHORITY NtAuthority = SECURITY_NT_AUTHORITY;
        static SID_IDENTIFIER_AUTHORITY PackageAuthority = SECURITY_APP_PACKAGE_AUTHORITY;
        static SID_IDENTIFIER_AUTHORITY LabelAuthority = SECURITY_MANDATORY_LABEL_AUTHORITY;
        std::vector<BYTE> System, Administrators, Users, AnyPackage, Self, Low, Package;
        std::vector<const std::vector<BYTE> *> Allowed;
        SECURITY_DESCRIPTOR_RELATIVE *Header;
        std::vector<BYTE> Buffer;
        DWORD SaclSize = 0;
        DWORD DaclSize = sizeof(ACL);
        DWORD Offset;

        WellKnownSid(System, NtAuthority, { SECURITY_LOCAL_SYSTEM_RID });
        WellKnownSid(Administrators, NtAuthority, { SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS });
        WellKnownSid(Users, NtAuthority, { SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_USERS });
        WellKnownSid(AnyPackage, PackageAuthority, { SECURITY_APP_PACKAGE_BASE_RID, SECURITY_BUILTIN_PACKAGE_ANY_PACKAGE });
        WellKnownSid(Self, NtAuthority, { SECURITY_PRINCIPAL_SELF_RID });
        WellKnownSid(Low, LabelAuthority, { SECURITY_MANDATORY_LOW_RID });

        if (PackageSid)
        {
            Package.assign((PBYTE)PackageSid, (PBYTE)PackageSid + GetLengthSid(PackageSid));
            Allowed = { &System, &Administrators, &Users, &Package };
            SaclSize = sizeof(ACL) + AceSize(Low);
        }
        else
        {
            Allowed = { &Users, &AnyPackage };
        }
        for (const auto *Sid : Allowed)
            DaclSize += AceSize(*Sid);

        Buffer.assign(sizeof(*Header) + SaclSize + DaclSize + Self.size() + Administrators.size(), 0);
        Header = (SECURITY_DESCRIPTOR_RELATIVE *)Buffer.data();
        Header->Revision = SECURITY_DESCRIPTOR_REVISION;
        Header->Control = SE_SELF_RELATIVE | SE_DACL_PRESENT;
        Offset = sizeof(*Header);

        if (SaclSize)
        {
            PACL Sacl = (PACL)(Buffer.data() + Offset);

            InitializeAcl(Sacl, SaclSize, ACL_REVISION);
            AddMandatoryAce(Sacl, ACL_REVISION, 0, SYSTEM_MANDATORY_LABEL_NO_EXECUTE_UP, (PSID)Low.data());
            Header->Control |= SE_SACL_PRESENT;
            Header->Sacl = Offset;
            Offset += SaclSize;
        }

        PACL Dacl = (PACL)(Buffer.data() + Offset);
        InitializeAcl(Dacl, DaclSize, ACL_REVISION);
        for (const auto *Sid : Allowed)
            AddAccessAllowedAce(Dacl, ACL_REVISION, AX_SERVER_RIGHTS, (PSID)Sid->data());
        Header->Dacl = Offset;
        Offset += DaclSize;

        RtlCopyMemory(Buffer.data() + Offset, Self.data(), Self.size());
        Header->Owner = Offset;
        Offset += (DWORD)Self.size();
        RtlCopyMemory(Buffer.data() + Offset, Administrators.data(), Administrators.size());
        Header->Group = Offset;
        return Buffer;
    }

    bool
    IsRelativePath(
        _In_ const std::wstring &Path)
    {
        if (Path.size() >= 2 && Path[1] == L':')
            return false;
        return Path.empty() || (Path[0] != L'\\' && Path[0] != L'%');
    }

    LONG
    WriteClass(
        _In_ HKEY Classes,
        _In_ const std::wstring &Id,
        _In_ const std::wstring &Server,
        _In_opt_ PCWSTR EntryPoint)
    {
        AxKey Class;
        AxKey Attributes;
        LONG Status;

        Status = Class.Create(Classes, Id);
        if (Status == ERROR_SUCCESS)
            Status = Class.SetDword(L"ActivationType", AX_ACTIVATION_OUT_OF_PROCESS);
        if (Status == ERROR_SUCCESS)
            Status = Class.SetString(L"Server", Server);
        if (Status != ERROR_SUCCESS)
            return Status;

        /* Classes of an extension are only for the package itself; app classes carry their entry point */
        if (!EntryPoint)
            return Class.SetDword(L"Private", 1);
        Status = Attributes.Create(Class.Get(), L"CustomAttributes");
        if (Status == ERROR_SUCCESS)
            Status = Attributes.SetDword(L"AppObject.Aliased", 1);
        if (Status == ERROR_SUCCESS)
            Status = Attributes.SetString(L"AppObject.EntryPoint", EntryPoint);
        return Status;
    }

    struct ServerValues
    {
        std::wstring ExePath;
        std::wstring ApplicationUserModelId;
        DWORD Instancing = 0;
        DWORD IdentityType = AX_IDENTITY_PACKAGE;
        std::vector<std::wstring> Classes;
        bool ExecutionProperties = false;
    };

    LONG
    WriteServer(
        _In_ HKEY Servers,
        _In_ const std::wstring &Name,
        _In_ const ServerValues &Values,
        _In_ PSID PackageSid)
    {
        std::vector<BYTE> Permissions = ServerPermissions(Values.IdentityType == AX_IDENTITY_PACKAGE ? PackageSid : nullptr);
        AxKey Server;
        LONG Status;

        Status = Server.Create(Servers, Name);
        if (Status == ERROR_SUCCESS)
            Status = Server.SetString(L"ExePath", Values.ExePath, REG_EXPAND_SZ);
        if (Status == ERROR_SUCCESS && IsRelativePath(Values.ExePath))
            Status = Server.SetDword(L"IsPackageRelativePath", 1);
        if (Status == ERROR_SUCCESS && !Values.ApplicationUserModelId.empty())
            Status = Server.SetString(L"AppUserModelId", Values.ApplicationUserModelId);
        if (Status == ERROR_SUCCESS)
            Status = Server.SetDword(L"Instancing", Values.Instancing);
        if (Status == ERROR_SUCCESS)
            Status = Server.SetDword(L"IdentityType", Values.IdentityType);
        if (Status == ERROR_SUCCESS)
            Status = Server.SetBinary(L"Permissions", Permissions.data(), (DWORD)Permissions.size());
        if (Status == ERROR_SUCCESS)
            Status = Server.SetMultiString(L"ActivatableClasses", Values.Classes);
        if (Status != ERROR_SUCCESS || !Values.ExecutionProperties)
            return Status;

        Status = Server.SetDword(L"RuntimeBehavior", 0);
        if (Status == ERROR_SUCCESS)
            Status = Server.SetDword(L"TrustLevel", 0);
        if (Status == ERROR_SUCCESS)
            Status = Server.SetDword(L"BnoIsolation", 0);
        return Status;
    }

    /* Apps CoreApplication runs; desktop, partial trust and web apps are activated differently */
    bool
    IsCoreApplication(
        _In_ const AxApplication &Application)
    {
        return !Application.Executable.empty() && !Application.EntryPoint.empty() &&
               _wcsicmp(Application.EntryPoint.c_str(), L"Windows.FullTrustApplication") &&
               _wcsicmp(Application.EntryPoint.c_str(), L"Windows.PartialTrustApplication");
    }

    /* A manifest string as the catalog keeps it: an ms-resource reference becomes an indirect string of the package */
    std::wstring
    IndirectString(
        _In_ const AxManifest &Manifest,
        _In_ const std::wstring &Value)
    {
        static const WCHAR Scheme[] = L"ms-resource:";
        const size_t SchemeLength = sizeof(Scheme) / sizeof(*Scheme) - 1;
        std::wstring Reference;

        if (Value.size() < SchemeLength || _wcsnicmp(Value.c_str(), Scheme, SchemeLength))
            return Value;

        Reference = Value.substr(SchemeLength);
        if (Reference.compare(0, 2, L"//") == 0)
            Reference = Scheme + Reference;
        else if (!Reference.empty() && Reference[0] == L'/')
            Reference = std::wstring(Scheme) + L"//" + Manifest.Name + Reference;
        else
            /* Windows looks the name up in resources.pri first; without MRT the Resources map is assumed */
            Reference = std::wstring(Scheme) + L"//" + Manifest.Name + L"/Resources/" + Reference;
        return L"@{" + Manifest.FullName + L"?" + Reference + L"}";
    }

    /* The tile logo: a file of the package, or a resource of it once the package has resources.pri */
    std::wstring
    LaunchIcon(
        _In_ const AxManifest &Manifest,
        _In_ const AxApplication &Application,
        _In_ bool HasResources)
    {
        std::wstring Path = Application.Square150x150Logo;

        if (!HasResources)
            return Manifest.Folder + L"\\" + Path;

        for (WCHAR &Char : Path)
        {
            if (Char == L'\\')
                Char = L'/';
        }
        return L"@{" + Manifest.FullName + L"?ms-resource://" + Manifest.Name + L"/Files/" + Path + L"}";
    }

    HRESULT
    WriteLaunchEntries(
        _In_ const AxRoots &Roots,
        _In_ const AxManifest &Manifest)
    {
        bool HasResources = GetFileAttributesW((Manifest.Folder + L"\\resources.pri").c_str()) != INVALID_FILE_ATTRIBUTES;
        std::wstring Root = AX_LAUNCH_ROOT + Manifest.FullName + L"\\ActivatableClassId\\";

        for (const auto &Application : Manifest.Applications)
        {
            AxKey Entry;
            AxKey Properties;
            LONG Status;

            if (!IsCoreApplication(Application))
                continue;

            Status = Entry.Create(Roots.User(), Root + Application.Id);
            if (Status == ERROR_SUCCESS)
                Status = Entry.SetString(L"Vendor", IndirectString(Manifest, Manifest.PublisherDisplayName));
            if (Status == ERROR_SUCCESS)
                Status = Entry.SetString(L"Icon", LaunchIcon(Manifest, Application, HasResources));
            if (Status == ERROR_SUCCESS)
                Status = Entry.SetString(L"DisplayName", IndirectString(Manifest, Application.DisplayName));
            if (Status == ERROR_SUCCESS)
                Status = Entry.SetString(L"Description", IndirectString(Manifest, Application.Description));
            if (Status == ERROR_SUCCESS && Application.SupportsMultipleInstances)
            {
                Status = Properties.Create(Entry.Get(), L"CustomProperties");
                if (Status == ERROR_SUCCESS)
                    Status = Properties.SetDword(L"SupportsMultipleInstances", 1);
            }
            if (Status != ERROR_SUCCESS)
                return HRESULT_FROM_WIN32(Status);
        }
        return S_OK;
    }

    /* The Launch class of an app and its default background task classes, with their two servers */
    HRESULT
    WriteApplication(
        _In_ HKEY Classes,
        _In_ HKEY Servers,
        _In_ const AxManifest &Manifest,
        _In_ const AxApplication &Application,
        _In_ PSID PackageSid)
    {
        std::wstring AppServer, TaskServer, DefaultTask, ServiceWorker;
        ServerValues App, Tasks;
        WCHAR HostPath[MAX_PATH];
        DWORD Used;
        HRESULT Status;
        LONG Error;

        Status = GeneratedName(Manifest, Application.Id, Application.Executable.c_str(), ExeServer, AppServer);
        if (SUCCEEDED(Status))
            Status = GeneratedName(Manifest, Application.Id, TaskHost, ExeServer, TaskServer);
        if (SUCCEEDED(Status))
            Status = GeneratedName(Manifest, Application.Id, TaskContract, DefaultTaskEntryPoint, DefaultTask);
        if (SUCCEEDED(Status))
            Status = GeneratedName(Manifest, Application.Id, TaskContract, ServiceWorkerEntryPoint, ServiceWorker);
        if (FAILED(Status))
            return Status;

        Used = ExpandEnvironmentStringsW(L"%SystemRoot%\\system32\\backgroundTaskHost.exe", HostPath, RTL_NUMBER_OF(HostPath));
        if (!Used || Used > RTL_NUMBER_OF(HostPath))
            return HRESULT_FROM_WIN32(ERROR_ENVVAR_NOT_FOUND);

        App.ExePath = Application.Executable;
        App.ApplicationUserModelId = Manifest.FamilyName + L"!" + Application.Id;
        App.Classes = { DefaultTask, Application.Id };
        App.ExecutionProperties = true;
        Tasks.ExePath = HostPath;
        Tasks.ApplicationUserModelId = App.ApplicationUserModelId;
        Tasks.Classes = { ServiceWorker };
        Tasks.ExecutionProperties = true;

        Error = WriteClass(Classes, Application.Id, AppServer, Application.EntryPoint.c_str());
        if (Error == ERROR_SUCCESS)
            Error = WriteClass(Classes, DefaultTask, AppServer, DefaultTaskEntryPoint);
        if (Error == ERROR_SUCCESS)
            Error = WriteClass(Classes, ServiceWorker, TaskServer, ServiceWorkerEntryPoint);
        if (Error == ERROR_SUCCESS)
            Error = WriteServer(Servers, AppServer, App, PackageSid);
        if (Error == ERROR_SUCCESS)
            Error = WriteServer(Servers, TaskServer, Tasks, PackageSid);
        return HRESULT_FROM_WIN32(Error);
    }

    /* An inProcessServer or outOfProcessServer extension; Application is null for package extensions */
    HRESULT
    WriteExtension(
        _In_ HKEY Classes,
        _In_ HKEY Servers,
        _In_ const AxManifest &Manifest,
        _In_opt_ const AxApplication *Application,
        _In_ const AxServer &Extension,
        _In_ PSID PackageSid)
    {
        ServerValues Values;
        LONG Status = ERROR_SUCCESS;

        if (!Extension.OutOfProcess)
        {
            for (const auto &Class : Extension.Classes)
            {
                AxKey Key;

                Status = Key.Create(Classes, Class.Id);
                if (Status == ERROR_SUCCESS)
                    Status = Key.SetDword(L"ActivationType", AX_ACTIVATION_IN_PROCESS);
                if (Status == ERROR_SUCCESS)
                    Status = Key.SetString(L"DllPath", Extension.Path, REG_EXPAND_SZ);
                if (Status == ERROR_SUCCESS && IsRelativePath(Extension.Path))
                    Status = Key.SetDword(L"IsPackageRelativePath", 1);
                if (Status == ERROR_SUCCESS)
                    Status = Key.SetDword(L"Threading", Class.Threading);
                if (Status == ERROR_SUCCESS)
                    Status = Key.SetDword(L"Private", 1);
                if (Status != ERROR_SUCCESS)
                    break;
            }
            return HRESULT_FROM_WIN32(Status);
        }

        /* A server inside an app always runs as that app; a package server only when it asks to */
        Values.ExePath = Extension.Path;
        Values.Instancing = Extension.Instancing;
        Values.IdentityType = Application ? AX_IDENTITY_PACKAGE : Extension.IdentityType;
        if (Application)
            Values.ApplicationUserModelId = Manifest.FamilyName + L"!" + Application->Id;
        else if (Values.IdentityType == AX_IDENTITY_PACKAGE)
            Values.ApplicationUserModelId = Manifest.FamilyName + L"!" + PackageApplicationId;

        for (const auto &Class : Extension.Classes)
        {
            Values.Classes.push_back(Class.Id);
            Status = WriteClass(Classes, Class.Id, Extension.Name, nullptr);
            if (Status != ERROR_SUCCESS)
                return HRESULT_FROM_WIN32(Status);
        }
        return HRESULT_FROM_WIN32(WriteServer(Servers, Extension.Name, Values, PackageSid));
    }
}

HRESULT
AxWriteClasses(
    _In_ const AxRoots &Roots,
    _In_ const AxManifest &Manifest,
    _In_ PSID PackageSid)
{
    AxKey Package;
    AxKey Classes;
    AxKey Servers;
    HRESULT Status;
    LONG Error;

    /* Frameworks and resource packages have nothing to activate */
    Status = AxDeleteClasses(Roots, Manifest.FullName);
    if (FAILED(Status) || (Manifest.Applications.empty() && Manifest.Servers.empty()))
        return Status;

    Error = Package.Create(Roots.User(), AX_CLASSES_ROOT + Manifest.FullName);
    if (Error == ERROR_SUCCESS)
        Error = Classes.Create(Package.Get(), L"ActivatableClassId");
    if (Error == ERROR_SUCCESS)
        Error = Servers.Create(Package.Get(), L"Server");
    if (Error != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Error);

    for (const auto &Application : Manifest.Applications)
    {
        /* Only apps CoreApplication runs get the mca server */
        if (IsCoreApplication(Application))
        {
            Status = WriteApplication(Classes.Get(), Servers.Get(), Manifest, Application, PackageSid);
            if (FAILED(Status))
                return Status;
        }
        for (const auto &Extension : Application.Servers)
        {
            Status = WriteExtension(Classes.Get(), Servers.Get(), Manifest, &Application, Extension, PackageSid);
            if (FAILED(Status))
                return Status;
        }
    }

    for (const auto &Extension : Manifest.Servers)
    {
        Status = WriteExtension(Classes.Get(), Servers.Get(), Manifest, nullptr, Extension, PackageSid);
        if (FAILED(Status))
            return Status;
    }
    return WriteLaunchEntries(Roots, Manifest);
}

HRESULT
AxDeleteClasses(
    _In_ const AxRoots &Roots,
    _In_ const std::wstring &FullName)
{
    LONG Status = RegDeleteTreeW(Roots.User(), (AX_CLASSES_ROOT + FullName).c_str());

    if (Status == ERROR_SUCCESS || Status == ERROR_FILE_NOT_FOUND)
        Status = RegDeleteTreeW(Roots.User(), (AX_LAUNCH_ROOT + FullName).c_str());
    return (Status == ERROR_FILE_NOT_FOUND) ? S_OK : HRESULT_FROM_WIN32(Status);
}
