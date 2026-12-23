/*
 * PROJECT:     ReactOS Immersive Shell
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     COM and WinRT entry points of twinui.pcshell.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "pcshell.hpp"

namespace
{
    struct ClassObject
    {
        const GUID *ClassId;
        ish::ClassFactory *Factory;
    };

    ish::ClassFactory BuilderFactory(CreateShellBuilder);
    ish::ClassFactory CreatorFactory(CreatePCShellComponentCreator);
    ish::ClassFactory LauncherFactory(CreateLauncher);
    ish::ClassFactory StartFactory(CreateStartExperienceFactory);
    ish::ClassFactory SearchFactory(CreateSearchExperienceFactory);

    const ClassObject ClassObjects[] = {
        { &CLSID_ImmersiveShellBuilderObject, &BuilderFactory },
        { &CLSID_PCShellComponentCreator, &CreatorFactory },
        { &CLSID_Launcher, &LauncherFactory },
        { &CLSID_StartExperienceFactory, &StartFactory },
        { &CLSID_SearchExperienceFactory, &SearchFactory },
    };
}

extern "C"
HRESULT
WINAPI
DllCanUnloadNow(VOID)
{
    return rt::CanUnloadNow();
}

/* None of the PC shell's runtime classes are implemented yet */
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
