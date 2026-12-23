/*
 * PROJECT:     ReactOS Thread Pool Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Activation entry points of threadpoolwinrt.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "threadpoolwinrt.hpp"

namespace
{
    const rt::ClassEntry TpwClasses[] = {
        { L"Windows.System.Threading.Core.PreallocatedWorkItem", TpwCreatePreallocatedFactory },
        { L"Windows.System.Threading.Core.SignalNotifier", TpwCreateSignalNotifierFactory },
        { L"Windows.System.Threading.ThreadPool", TpwCreateThreadPoolFactory },
        { L"Windows.System.Threading.ThreadPoolTimer", TpwCreateTimerFactory },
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
    return rt::GetActivationFactory(TpwClasses, ClassId, Factory);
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

/* Unloading also lets go of the pools, which only nothing alive could still be using */
extern "C"
HRESULT
WINAPI
DllCanUnloadNow(VOID)
{
    return TpwReleasePools() ? S_OK : S_FALSE;
}
