/*
 * PROJECT:     ReactOS Shell Infrastructure Host
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     The component list sihost hands to the service host controller
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "sihost.hpp"

namespace
{
    /* The components every shell service host starts with, in the order Windows 11 26100 starts them */
    constexpr GUID BaseComponents[] =
    {
        { 0xaed5b1aa, 0xcb76, 0x41a7, { 0xb5, 0x34, 0xf9, 0x9d, 0x4d, 0x69, 0x76, 0xf2 } }, /* Broker component */
        { 0xb3fe7f3f, 0xb175, 0x4159, { 0xa2, 0xdc, 0x0f, 0x7f, 0x66, 0x06, 0xa8, 0x78 } }, /* Clipboard server */
        { 0x6d88dda9, 0x359a, 0x46d7, { 0x93, 0xd5, 0xf1, 0xea, 0x89, 0x95, 0xab, 0x61 } }, /* Application instance manager */
        { 0x3b17fd9c, 0xf7cf, 0x4736, { 0xaf, 0x6b, 0x61, 0x6c, 0x2d, 0x1e, 0xd8, 0x54 } }, /* Activation broker manager */
        { 0x3d0db8b7, 0x7484, 0x42be, { 0xbf, 0x61, 0x34, 0x27, 0xa2, 0x45, 0x9a, 0x2b } }, /* Background access manager */
        { 0xef7f04a5, 0x461b, 0x4e32, { 0x84, 0x0d, 0x58, 0x41, 0xab, 0x00, 0x71, 0x3c } }, /* Lifetime manager */
        { 0x836932dd, 0xfd20, 0x4155, { 0xb7, 0x81, 0xdc, 0x34, 0x94, 0xd0, 0x6c, 0x5a } }, /* Foreground manager */
        { 0xf249c9ea, 0x8db4, 0x43dc, { 0xb2, 0xbc, 0x14, 0x6a, 0x61, 0xd2, 0x3d, 0x99 } }, /* Foreground manager multiplexer */
        { 0xe21530ba, 0xf4d7, 0x4470, { 0x9d, 0x78, 0x44, 0x94, 0x89, 0xda, 0x3a, 0x96 } }, /* Navigation server */
        { 0xf557fea8, 0x0f82, 0x4db5, { 0x8d, 0x73, 0x88, 0x02, 0x89, 0x25, 0xf0, 0xa1 } }, /* Window management */
        { 0x368d4a96, 0x945d, 0x4d76, { 0xa3, 0xf8, 0xb2, 0x96, 0x36, 0xeb, 0x97, 0x58 } }, /* Notification platform */
        { 0x6329947b, 0x0b98, 0x4bce, { 0x91, 0xe1, 0xf9, 0x0e, 0x7a, 0x84, 0xcd, 0x16 } }, /* App services */
        { 0xae4bbad2, 0xf56a, 0x4dfd, { 0xaf, 0x17, 0x79, 0xc0, 0x3a, 0xf4, 0x51, 0xd0 } }, /* Launcher */
        { 0x280ecf1b, 0xb8f6, 0x41b6, { 0xbc, 0x14, 0x0e, 0x58, 0x03, 0x5c, 0x4d, 0xcc } }, /* Package state change handler */
        { 0x9dcf998b, 0x4a06, 0x4e97, { 0xab, 0xc4, 0x57, 0x6e, 0x80, 0xd2, 0x26, 0x78 } }, /* UI Automation manager */
        { 0xd1e460dc, 0xa564, 0x4b5f, { 0x8b, 0x7d, 0xca, 0x3c, 0x1a, 0xc0, 0xc2, 0x7c } }, /* Phone share host */
        { 0x7153ac3a, 0xd502, 0x4a96, { 0x83, 0xac, 0x32, 0xc8, 0x0f, 0xa6, 0x84, 0x4a } }, /* Share platform core */
        { 0xa1fc5c0f, 0x6a66, 0x4858, { 0x8b, 0xa5, 0x1e, 0x46, 0x7d, 0x09, 0x69, 0x5d } }, /* Running share manager */
        { 0x8d9945c3, 0xa621, 0x4f52, { 0x86, 0x41, 0x6d, 0x8b, 0x75, 0x5f, 0x42, 0xe2 } }, /* Audio session */
    };

    typedef bool (*ComponentPredicate)();

    /*
     * ReactOS only: Windows ships every base component, so a missing one is fatal there. Here a component
     * is created only when sihost builds it in or its class is registered.
     */
    bool
    WINAPI
    IsComponentPresent(
        _In_ REFCLSID ClassId)
    {
        WCHAR Key[80] = L"SOFTWARE\\Classes\\CLSID\\";
        const size_t Prefix = wcslen(Key);
        HKEY Handle;

        if (si::IsBuiltInComponent(ClassId))
        {
            if (IsEqualCLSID(ClassId, CLSID_NavigationServerComponent))
                return si::NavigationServerAvailable();
            return true;
        }

        if (!StringFromGUID2(ClassId, Key + Prefix, static_cast<int>(ARRAYSIZE(Key) - Prefix)))
            return false;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Key, 0, KEY_QUERY_VALUE, &Handle) != ERROR_SUCCESS)
            return false;
        RegCloseKey(Handle);
        return true;
    }

    class ShellCreationBehavior final : public ish::Object<ShellCreationBehavior, IServiceHostCreationBehavior, IShellHostCreationBehavior>
    {
    public:
        HRESULT
        Initialize() noexcept
        {
            try
            {
                for (const GUID &ClassId : BaseComponents)
                    m_Components.push_back({ ClassId, nullptr });
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        STDMETHODIMP
        GetMaximumServiceComponentCount(
            UINT *Count) override
        {
            if (!Count)
                return E_POINTER;

            std::shared_lock Lock(m_Lock);
            *Count = static_cast<UINT>(m_Components.size());
            return S_OK;
        }

        STDMETHODIMP
        CreateServiceComponent(
            UINT Index,
            REFIID Iid,
            void **Component) override
        {
            GUID ClassId;

            if (!Component)
                return E_POINTER;
            *Component = nullptr;
            if (!ClassAt(Index, &ClassId, nullptr))
                return E_BOUNDS;
            return CoCreateInstance(ClassId, nullptr, CLSCTX_INPROC_SERVER, Iid, Component);
        }

        STDMETHODIMP
        ShouldCreateServiceComponent(
            UINT Index,
            BOOL *Create) override
        {
            ComponentPredicate Predicate;
            GUID ClassId;

            if (!Create)
                return E_POINTER;
            *Create = FALSE;
            if (!ClassAt(Index, &ClassId, &Predicate))
                return E_BOUNDS;
            *Create = (!Predicate || Predicate()) && IsComponentPresent(ClassId);
            return S_OK;
        }

        STDMETHODIMP
        GetComponentName(
            UINT Index,
            PWSTR *Name) override
        {
            GUID ClassId;

            if (!Name)
                return E_POINTER;
            *Name = nullptr;
            if (!ClassAt(Index, &ClassId, nullptr))
                return E_BOUNDS;

            PWSTR Text = static_cast<PWSTR>(CoTaskMemAlloc(39 * sizeof(*Text)));
            if (!Text)
                return E_OUTOFMEMORY;
            StringFromGUID2(ClassId, Text, 39);
            *Name = Text;
            return S_OK;
        }

        STDMETHODIMP
        AddServiceComponents(
            UINT Count,
            const GUID *ClassIds) override
        {
            if (Count && !ClassIds)
                return E_INVALIDARG;

            std::unique_lock Lock(m_Lock);
            try
            {
                for (UINT Index = 0; Index < Count; Index++)
                    m_Components.push_back({ ClassIds[Index], nullptr });
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        STDMETHODIMP
        RemoveServiceComponents(
            UINT Count,
            const GUID *ClassIds) override
        {
            if (Count && !ClassIds)
                return E_INVALIDARG;

            std::unique_lock Lock(m_Lock);
            for (UINT Index = 0; Index < Count; Index++)
            {
                const GUID Target = ClassIds[Index];
                std::erase_if(m_Components, [&](const Entry &Item) { return IsEqualGUID(Item.ClassId, Target); });
            }
            return S_OK;
        }

    private:
        struct Entry
        {
            GUID ClassId;
            ComponentPredicate Predicate;
        };

        bool
        ClassAt(
            _In_ UINT Index,
            _Out_ GUID *ClassId,
            _Out_opt_ ComponentPredicate *Predicate)
        {
            std::shared_lock Lock(m_Lock);
            if (Index >= m_Components.size())
                return false;
            *ClassId = m_Components[Index].ClassId;
            if (Predicate)
                *Predicate = m_Components[Index].Predicate;
            return true;
        }

        std::shared_mutex m_Lock;
        std::vector<Entry> m_Components;
    };
}

HRESULT
WINAPI
si::CreateShellCreationBehavior(
    _In_ REFIID Iid,
    _Outptr_ void **Behavior)
{
    return ish::CreateInstanceOf<ShellCreationBehavior>(Iid, Behavior);
}
