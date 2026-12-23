/*
 * PROJECT:     ReactOS Shell Infrastructure Host
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Entry point, process security and the shell service host lifetime
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "sihost.hpp"

#include <sddl.h>
#include <aclapi.h>

extern "C"
LONG
NTAPI
NtSetInformationProcess(
    _In_ HANDLE Process,
    _In_ ULONG InformationClass,
    _In_reads_bytes_(Length) PVOID Information,
    _In_ ULONG Length);

namespace
{
    /* PROCESSINFOCLASS ProcessHandleCheckingMode */
    constexpr ULONG ProcessHandleCheckingModeClass = 54;

    /* IGlobalOptions values for COMGLB_EXCEPTION_HANDLING and COMGLB_RO_SETTINGS */
    constexpr ULONG_PTR ComExceptionsNotHandled = 2;
    constexpr ULONG_PTR ComRuntimeSettings = 0x218;

    /* COM_RIGHTS_EXECUTE | COM_RIGHTS_EXECUTE_LOCAL */
    constexpr DWORD ComExecuteLocal = 0x3;

    /* Time the components get to finish after shutdown starts, in 100 ns units */
    constexpr LONGLONG ShutdownGrace = -200000000LL;

    constexpr WCHAR ProcessSecurity[] =
        L"O:PSG:BUD:(A;;3;;;PS)(A;;3;;;SY)"
        L"(A;;0xB;;;S-1-5-80-2676549577-1911656217-2625096541-4178041876-1366760775)"
        L"(A;;0xB;;;S-1-5-80-905711443-3371636174-4061940598-1564861340-1059327237)"
        L"(A;;0xB;;;S-1-5-80-410965207-2550896871-1717734767-2321332215-3755966139)"
        L"(A;;0xB;;;S-1-5-80-2226967063-754826275-1661302337-2802353169-2369347280)"
        L"(A;;3;;;BA)(A;;3;;;AC)"
        L"(A;;3;;;S-1-15-3-1024-1502825166-1963708345-2616377461-2562897074-4192028372-3968301570-1997628692-1435953622)"
        L"(XA;;3;;;AU;(!(WIN://ISMULTISESSIONSKU)))(XA;;0x23;;;IU;(!(WIN://ISMULTISESSIONSKU)))(XA;;0x23;;;AC;(!(WIN://ISMULTISESSIONSKU)))";

    /*
     * ReactOS only: advapi32 cannot parse conditional ACEs yet. ReactOS is never a multi-session SKU, so the
     * same grants as plain ACEs give the same access.
     */
    constexpr WCHAR ProcessSecurityPlain[] =
        L"O:PSG:BUD:(A;;3;;;PS)(A;;3;;;SY)"
        L"(A;;0xB;;;S-1-5-80-2676549577-1911656217-2625096541-4178041876-1366760775)"
        L"(A;;0xB;;;S-1-5-80-905711443-3371636174-4061940598-1564861340-1059327237)"
        L"(A;;0xB;;;S-1-5-80-410965207-2550896871-1717734767-2321332215-3755966139)"
        L"(A;;0xB;;;S-1-5-80-2226967063-754826275-1661302337-2802353169-2369347280)"
        L"(A;;3;;;BA)(A;;3;;;AC)"
        L"(A;;3;;;S-1-15-3-1024-1502825166-1963708345-2616377461-2562897074-4192028372-3968301570-1997628692-1435953622)"
        L"(A;;3;;;AU)(A;;0x23;;;IU)(A;;0x23;;;AC)";

    HANDLE ShutdownEvent;
    DWORD BuiltInRegistrations[3];

    ish::ClassFactory BrokerComponentFactory([](REFIID Iid, void **Result) { return si::CreateBrokerComponent(Iid, Result); });
    ish::ClassFactory NavigationServerFactory([](REFIID Iid, void **Result) { return si::CreateNavigationServerComponent(Iid, Result); });
    ish::ClassFactory WindowManagementFactory([](REFIID Iid, void **Result) { return si::CreateWindowManagementComponent(Iid, Result); });

    /* Handle checks, heap termination on corruption, and COM that lets exceptions crash the process */
    HRESULT
    SetSafeProcessOptions()
    {
        ULONG Enable = 1;
        APTTYPE Type;
        APTTYPEQUALIFIER Qualifier;
        rt::ComPtr<IGlobalOptions> Options;

        NtSetInformationProcess(GetCurrentProcess(), ProcessHandleCheckingModeClass, &Enable, sizeof(Enable));
        if (!HeapSetInformation(nullptr, HeapEnableTerminationOnCorruption, nullptr, 0))
            return HRESULT_FROM_WIN32(GetLastError());

        if (FAILED(CoGetApartmentType(&Type, &Qualifier)))
            return S_OK;

        HRESULT Status = CoCreateInstance(CLSID_GlobalOptions, nullptr, CLSCTX_INPROC_SERVER | CLSCTX_NO_CODE_DOWNLOAD, IID_IGlobalOptions, Options.PutVoid());
        if (SUCCEEDED(Status))
            Status = Options->Set(COMGLB_EXCEPTION_HANDLING, ComExceptionsNotHandled);
        if (SUCCEEDED(Status))
            Status = Options->Set(COMGLB_RO_SETTINGS, ComRuntimeSettings);
        return Status;
    }

    /* The logon SID of this process's token, or S_FALSE without one */
    HRESULT
    WINAPI
    GetLogonSid(
        _Outptr_result_maybenull_ PSID *Sid)
    {
        HANDLE Token = nullptr;
        PTOKEN_GROUPS Groups = nullptr;
        DWORD Size = 0;
        HRESULT Status = S_FALSE;

        *Sid = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
            return HRESULT_FROM_WIN32(GetLastError());

        do
        {
            if (!GetTokenInformation(Token, TokenLogonSid, nullptr, 0, &Size) && GetLastError() != ERROR_INSUFFICIENT_BUFFER)
            {
                Status = HRESULT_FROM_WIN32(GetLastError());
                break;
            }
            Groups = static_cast<PTOKEN_GROUPS>(LocalAlloc(LPTR, Size));
            if (!Groups)
            {
                Status = E_OUTOFMEMORY;
                break;
            }
            if (!GetTokenInformation(Token, TokenLogonSid, Groups, Size, &Size))
            {
                Status = HRESULT_FROM_WIN32(GetLastError());
                break;
            }
            if (!Groups->GroupCount)
                break;

            const DWORD Length = GetLengthSid(Groups->Groups[0].Sid);
            PSID Copy = LocalAlloc(LPTR, Length);
            if (!Copy)
            {
                Status = E_OUTOFMEMORY;
                break;
            }
            if (!CopySid(Length, Copy, Groups->Groups[0].Sid))
            {
                Status = HRESULT_FROM_WIN32(GetLastError());
                LocalFree(Copy);
                break;
            }
            *Sid = Copy;
            Status = S_OK;
        } while (false);

        if (Groups)
            LocalFree(Groups);
        CloseHandle(Token);
        return Status;
    }

    HRESULT
    WINAPI
    ToAbsoluteDescriptor(
        _In_ PSECURITY_DESCRIPTOR Relative,
        _Outptr_ PSECURITY_DESCRIPTOR *Absolute)
    {
        DWORD DescriptorSize = 0;
        DWORD DaclSize = 0;
        DWORD SaclSize = 0;
        DWORD OwnerSize = 0;
        DWORD GroupSize = 0;

        *Absolute = nullptr;
        MakeAbsoluteSD(Relative, nullptr, &DescriptorSize, nullptr, &DaclSize, nullptr, &SaclSize, nullptr, &OwnerSize, nullptr, &GroupSize);
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER)
            return HRESULT_FROM_WIN32(GetLastError());

        /* One block keeps the descriptor and its parts together */
        BYTE *Block = static_cast<BYTE *>(LocalAlloc(LPTR, DescriptorSize + DaclSize + SaclSize + OwnerSize + GroupSize));
        if (!Block)
            return E_OUTOFMEMORY;

        BYTE *Dacl = Block + DescriptorSize;
        BYTE *Sacl = Dacl + DaclSize;
        BYTE *Owner = Sacl + SaclSize;
        BYTE *Group = Owner + OwnerSize;
        if (!MakeAbsoluteSD(Relative, Block, &DescriptorSize, reinterpret_cast<PACL>(Dacl), &DaclSize, reinterpret_cast<PACL>(Sacl), &SaclSize, Owner,
                            &OwnerSize, Group, &GroupSize))
        {
            const HRESULT Status = HRESULT_FROM_WIN32(GetLastError());
            LocalFree(Block);
            return Status;
        }
        *Absolute = Block;
        return S_OK;
    }

    /* Grants the logon session the same access as the process owner */
    HRESULT
    WINAPI
    GrantLogonSession(
        _In_ PSECURITY_DESCRIPTOR Descriptor,
        _In_ PSID LogonSid,
        _Outptr_ PACL *NewDacl)
    {
        EXPLICIT_ACCESSW Access = {};
        BOOL Present = FALSE;
        BOOL Defaulted = FALSE;
        PACL Dacl = nullptr;

        *NewDacl = nullptr;
        if (!GetSecurityDescriptorDacl(Descriptor, &Present, &Dacl, &Defaulted))
            return HRESULT_FROM_WIN32(GetLastError());

        Access.grfAccessPermissions = ComExecuteLocal;
        Access.grfAccessMode = GRANT_ACCESS;
        Access.grfInheritance = NO_INHERITANCE;
        BuildTrusteeWithSidW(&Access.Trustee, LogonSid);
        const DWORD Error = SetEntriesInAclW(1, &Access, Present ? Dacl : nullptr, NewDacl);
        return Error ? HRESULT_FROM_WIN32(Error) : S_OK;
    }

    /* Who may call into the process: the owner, SYSTEM, a few shell services, admins and app containers */
    HRESULT
    InitializeSecurity()
    {
        PSECURITY_DESCRIPTOR Relative = nullptr;
        PSECURITY_DESCRIPTOR Absolute = nullptr;
        PSID LogonSid = nullptr;
        PACL Dacl = nullptr;
        HRESULT Status;

        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(ProcessSecurity, SDDL_REVISION_1, &Relative, nullptr) &&
            !ConvertStringSecurityDescriptorToSecurityDescriptorW(ProcessSecurityPlain, SDDL_REVISION_1, &Relative, nullptr))
            return HRESULT_FROM_WIN32(GetLastError());

        do
        {
            Status = ToAbsoluteDescriptor(Relative, &Absolute);
            if (FAILED(Status))
                break;
            Status = GetLogonSid(&LogonSid);
            if (FAILED(Status))
                break;
            if (LogonSid)
            {
                Status = GrantLogonSession(Absolute, LogonSid, &Dacl);
                if (FAILED(Status))
                    break;
                if (!SetSecurityDescriptorDacl(Absolute, TRUE, Dacl, FALSE))
                {
                    Status = HRESULT_FROM_WIN32(GetLastError());
                    break;
                }
            }
            Status = CoInitializeSecurity(Absolute, -1, nullptr, nullptr, RPC_C_AUTHN_LEVEL_DEFAULT, RPC_C_IMP_LEVEL_IDENTIFY, nullptr, EOAC_NONE, nullptr);
        } while (false);

        if (Dacl)
            LocalFree(Dacl);
        if (LogonSid)
            LocalFree(LogonSid);
        if (Absolute)
            LocalFree(Absolute);
        LocalFree(Relative);
        return Status;
    }

    VOID
    CALLBACK
    ShutdownGraceElapsed(
        _Inout_ PTP_CALLBACK_INSTANCE Instance,
        _Inout_opt_ PVOID Context,
        _Inout_ PTP_TIMER Timer)
    {
        UNREFERENCED_PARAMETER(Instance);
        UNREFERENCED_PARAMETER(Context);
        UNREFERENCED_PARAMETER(Timer);
        SetEvent(ShutdownEvent);
    }

    /*
     * Brings the shell service host up, waits for SIHostShutdownEvent and takes it down again. The User
     * Manager starts sihost at logon and restarts it when it exits.
     */
    HRESULT
    ShellHostMain()
    {
        rt::ComPtr<IServiceHostCreationBehavior> Behavior;
        rt::ComPtr<IShellHostCreationBehavior> ShellBehavior;
        rt::ComPtr<IShellHostExtensions> Extensions;
        rt::ComPtr<IServiceHostController> Controller;
        DWORD ForwarderRegistration = 0;
        HANDLE HostShutdown;
        HRESULT Status;

        Status = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (FAILED(Status))
            return Status;

        do
        {
            Status = SetSafeProcessOptions();
            if (FAILED(Status))
                break;

            ShutdownEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (!ShutdownEvent)
            {
                Status = HRESULT_FROM_WIN32(GetLastError());
                break;
            }

            Status = InitializeSecurity();
            if (FAILED(Status))
                break;
            Status = si::RegisterBuiltInComponents();
            if (FAILED(Status))
                break;

            Status = si::CreateShellCreationBehavior(__uuidof(IServiceHostCreationBehavior), Behavior.PutVoid());
            if (SUCCEEDED(Status))
                Status = Behavior.As(ShellBehavior);
            if (FAILED(Status))
                break;

            /* ReactOS only: desktopshellext.dll is not part of ReactOS, so the extensions are optional */
            Status = CoCreateInstance(CLSID_ShellHostExtensions, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IShellHostExtensions), Extensions.PutVoid());
            if (Status == REGDB_E_CLASSNOTREG)
                Status = S_OK;
            if (SUCCEEDED(Status) && Extensions)
                Status = Extensions->PreInitialize(ShellBehavior.Get());
            if (FAILED(Status))
                break;

            Status = si::CreateServiceHostController(__uuidof(IServiceHostController), Controller.PutVoid());
            if (SUCCEEDED(Status))
                Status = Controller->SetCreationBehavior(Behavior.Get());
            if (FAILED(Status))
                break;

            Status = si::RegisterApiForwarder(&ForwarderRegistration);
            if (SUCCEEDED(Status))
                Status = Controller->Start(CLSID_ShellServiceHost, CLSID_ShellServiceHostBrokerProvider, GUID_NULL);
            if (ForwarderRegistration)
                CoRevokeClassObject(ForwarderRegistration);
            if (FAILED(Status))
                break;

            if (Extensions)
            {
                Status = Extensions->PostInitialize();
                if (FAILED(Status))
                    break;
            }

            HostShutdown = CreateEventW(nullptr, TRUE, FALSE, L"SIHostShutdownEvent");
            if (!HostShutdown)
            {
                Status = HRESULT_FROM_WIN32(GetLastError());
                break;
            }
            WaitForSingleObject(HostShutdown, INFINITE);
            CloseHandle(HostShutdown);

            PTP_TIMER Grace = CreateThreadpoolTimer(ShutdownGraceElapsed, nullptr, nullptr);
            if (Grace)
            {
                ULARGE_INTEGER Due;
                FILETIME DueTime;

                Due.QuadPart = static_cast<ULONGLONG>(ShutdownGrace);
                DueTime.dwLowDateTime = Due.LowPart;
                DueTime.dwHighDateTime = Due.HighPart;
                SetThreadpoolTimer(Grace, &DueTime, 0, 0);
            }
            else
            {
                SetEvent(ShutdownEvent);
            }

            if (Extensions)
                Status = Extensions->PreShutdown();
            if (SUCCEEDED(Status))
                Status = Controller->Stop();
            if (SUCCEEDED(Status) && Extensions)
                Status = Extensions->PostShutdown();
            if (FAILED(Status))
                break;
            SetEvent(ShutdownEvent);
        } while (false);

        si::RevokeBuiltInComponents();
        Controller.Reset();
        Extensions.Reset();
        ShellBehavior.Reset();
        Behavior.Reset();
        CoUninitialize();
        return Status;
    }
}

bool
si::IsBuiltInComponent(
    _In_ REFCLSID ClassId) noexcept
{
    return IsEqualCLSID(ClassId, CLSID_ServiceHostBrokerComponent) || IsEqualCLSID(ClassId, CLSID_NavigationServerComponent) ||
           IsEqualCLSID(ClassId, CLSID_WindowManagementComponent);
}

/*
 * The navigation server is registered in-process as Windows does. The broker and window management
 * components come from their own DLLs on Windows; ReactOS builds them in and registers them the same way.
 */
HRESULT
si::RegisterBuiltInComponents() noexcept
{
    const struct
    {
        const GUID *ClassId;
        IClassFactory *Factory;
    } Classes[] =
    {
        { &CLSID_NavigationServerComponent, &NavigationServerFactory },
        { &CLSID_ServiceHostBrokerComponent, &BrokerComponentFactory },
        { &CLSID_WindowManagementComponent, &WindowManagementFactory },
    };

    for (size_t Index = 0; Index < ARRAYSIZE(Classes); Index++)
    {
        const HRESULT Status = CoRegisterClassObject(*Classes[Index].ClassId, Classes[Index].Factory, CLSCTX_INPROC_SERVER, REGCLS_MULTIPLEUSE,
                                                     &BuiltInRegistrations[Index]);
        if (FAILED(Status))
            return Status;
    }
    return S_OK;
}

VOID
si::RevokeBuiltInComponents() noexcept
{
    for (DWORD &Registration : BuiltInRegistrations)
    {
        if (Registration)
            CoRevokeClassObject(std::exchange(Registration, 0));
    }
}

int
WINAPI
wWinMain(
    _In_ HINSTANCE Instance,
    _In_opt_ HINSTANCE PreviousInstance,
    _In_ LPWSTR CommandLine,
    _In_ int ShowCommand)
{
    UNREFERENCED_PARAMETER(Instance);
    UNREFERENCED_PARAMETER(PreviousInstance);
    UNREFERENCED_PARAMETER(CommandLine);
    UNREFERENCED_PARAMETER(ShowCommand);

    SetProcessShutdownParameters(2, 0);
    ShellHostMain();
    return 0;
}
