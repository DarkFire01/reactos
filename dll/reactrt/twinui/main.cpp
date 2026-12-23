/*
 * PROJECT:     ReactOS Immersive Shell
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     COM and WinRT entry points of twinui.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "twinui.hpp"

namespace
{
    struct ClassObject
    {
        const GUID *ClassId;
        ish::ClassFactory *Factory;
    };

    ish::ClassFactory CreatorFactory(CreateComponentCreator);
    ish::ClassFactory WindowMessageFactory(CreateWindowMessageService);
    ish::ClassFactory ShellHookFactory(CreateShellHookService);
    ish::ClassFactory MonitorFactory(CreateMonitorManager);
    ish::ClassFactory ExperienceFactory(CreateExperienceManagerFactory);
    ish::ClassFactory MonitorProxyFactory(CreateMonitorNotificationProxy);
    ish::ClassFactory DispatcherFactory(CreateShellExperienceDispatcher);

    const ClassObject ClassObjects[] = {
        { &CLSID_ShellComponentCreator, &CreatorFactory },
        { &CLSID_WindowMessageService, &WindowMessageFactory },
        { &CLSID_ShellHookService, &ShellHookFactory },
        { &CLSID_MonitorManager, &MonitorFactory },
        { &CLSID_ExperienceManagerFactory, &ExperienceFactory },
        { &CLSID_MonitorNotificationProxy, &MonitorProxyFactory },
        { &CLSID_ShellExperienceDispatcher, &DispatcherFactory },
    };
}

extern "C"
HRESULT
WINAPI
DllCanUnloadNow(VOID)
{
    return rt::CanUnloadNow();
}

/* None of twinui's runtime classes are implemented yet */
extern "C"
HRESULT
WINAPI
DllGetActivationFactory(
    _In_ HSTRING ClassId,
    _Outptr_ IActivationFactory **Factory)
{
    return rt::GetActivationFactory({}, ClassId, Factory);
}

extern "C"
HRESULT
WINAPI
DllGetClassObject(
    _In_ REFCLSID Clsid,
    _In_ REFIID Iid,
    _Outptr_ LPVOID *Object)
{
    if (!Object)
        return E_POINTER;
    *Object = nullptr;
    for (const ClassObject &Entry : ClassObjects)
    {
        if (IsEqualCLSID(Clsid, *Entry.ClassId))
            return Entry.Factory->QueryInterface(Iid, Object);
    }
    return CLASS_E_CLASSNOTAVAILABLE;
}
