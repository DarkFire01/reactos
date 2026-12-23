/*
 * PROJECT:     ReactOS Cryptography Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Activation entry points of cryptowinrt.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "cryptowinrt.hpp"

namespace
{
    const rt::ClassEntry CwClasses[] = {
        { L"Windows.Security.Cryptography.Core.CryptographicEngine", CwCreateEngineFactory },
        { L"Windows.Security.Cryptography.Core.HashAlgorithmNames", CwCreateHashNamesFactory },
        { L"Windows.Security.Cryptography.Core.HashAlgorithmProvider", CwCreateHashProviderFactory },
        { L"Windows.Security.Cryptography.Core.KeyDerivationAlgorithmNames", CwCreateKdfNamesFactory },
        { L"Windows.Security.Cryptography.Core.KeyDerivationAlgorithmProvider", CwCreateKdfProviderFactory },
        { L"Windows.Security.Cryptography.Core.KeyDerivationParameters", CwCreateKdfParametersFactory },
        { L"Windows.Security.Cryptography.Core.MacAlgorithmNames", CwCreateMacNamesFactory },
        { L"Windows.Security.Cryptography.Core.MacAlgorithmProvider", CwCreateMacProviderFactory },
        { L"Windows.Security.Cryptography.Core.SymmetricAlgorithmNames", CwCreateSymmetricNamesFactory },
        { L"Windows.Security.Cryptography.Core.SymmetricKeyAlgorithmProvider", CwCreateSymmetricProviderFactory },
        { L"Windows.Security.Cryptography.CryptographicBuffer", CwCreateBufferFactory },
    };
}

extern "C"
BOOL
WINAPI
DllMain(
    _In_ HINSTANCE Instance,
    _In_ DWORD Reason,
    _In_opt_ LPVOID Reserved)
{
    UNREFERENCED_PARAMETER(Instance);
    UNREFERENCED_PARAMETER(Reason);
    UNREFERENCED_PARAMETER(Reserved);

    return TRUE;
}

extern "C"
HRESULT
WINAPI
DllGetActivationFactory(
    _In_ HSTRING ClassId,
    _Outptr_ IActivationFactory **Factory)
{
    return rt::GetActivationFactory(CwClasses, ClassId, Factory);
}

/* The module has no classic COM classes */
extern "C"
HRESULT
WINAPI
DllGetClassObject(
    _In_ REFCLSID ClassId,
    _In_ REFIID Iid,
    _Outptr_ LPVOID *Object)
{
    UNREFERENCED_PARAMETER(ClassId);
    UNREFERENCED_PARAMETER(Iid);

    if (!Object)
        return E_POINTER;
    *Object = nullptr;
    return CLASS_E_CLASSNOTAVAILABLE;
}

extern "C"
HRESULT
WINAPI
DllCanUnloadNow(VOID)
{
    return rt::CanUnloadNow();
}
