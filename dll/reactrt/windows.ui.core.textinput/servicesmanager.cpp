/*
 * PROJECT:     ReactOS Text Input Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.UI.Text.Core.CoreTextServicesManager and CoreTextServicesConstants
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "textinput.hpp"

namespace
{
    /* Character apps draw in place of hidden text */
    constexpr WCHAR CtiHiddenCharacter = 0xF8FD;

    /* One manager per thread, kept for the life of the process */
    std::mutex CtiManagerLock;
    std::map<DWORD, rt::ComPtr<CtiServicesManager>> *CtiManagers;

    /* BCP 47 tag of a language id, without the sort suffix */
    HRESULT
    CtiTagFromLanguage(
        _In_ LANGID Language,
        _Out_writes_(Capacity) PWSTR Tag,
        _In_ INT Capacity,
        _Out_ size_t *Length)
    {
        *Length = 0;
        if (LCIDToLocaleName(MAKELCID(Language, SORT_DEFAULT), Tag, Capacity, 0) <= 0)
            return HRESULT_FROM_WIN32(GetLastError());

        for (INT Index = 0; Index < Capacity && Tag[Index]; Index++)
        {
            if (Tag[Index] == L'_')
            {
                Tag[Index] = UNICODE_NULL;
                break;
            }
        }
        *Length = wcslen(Tag);
        return S_OK;
    }

    class CtiServicesManagerFactory final : public rt::ActivationFactory<CtiServicesManagerFactory, wutc::ICoreTextServicesManagerStatics>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.Text.Core.CoreTextServicesManager"; }

        STDMETHODIMP
        GetForCurrentView(
            _Outptr_ wutc::ICoreTextServicesManager **Value) override
        {
            rt::ComPtr<CtiServicesManager> Manager;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;

            const HRESULT Status = CtiGetThreadManager(Manager);
            if (FAILED(Status))
                return Status;
            *Value = Manager.Detach();
            return S_OK;
        }
    };

    class CtiServicesConstantsFactory final : public rt::ActivationFactory<CtiServicesConstantsFactory, wutc::ICoreTextServicesStatics>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.Text.Core.CoreTextServicesConstants"; }

        STDMETHODIMP
        get_HiddenCharacter(
            _Out_ WCHAR *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = CtiHiddenCharacter;
            return S_OK;
        }
    };
}

HRESULT
CtiGetThreadManager(
    _Out_ rt::ComPtr<CtiServicesManager> &Manager)
{
    const DWORD Thread = GetCurrentThreadId();

    std::scoped_lock Lock(CtiManagerLock);
    if (!CtiManagers)
    {
        CtiManagers = new (std::nothrow) std::map<DWORD, rt::ComPtr<CtiServicesManager>>();
        if (!CtiManagers)
            return E_OUTOFMEMORY;
    }

    auto Where = CtiManagers->find(Thread);
    if (Where != CtiManagers->end())
    {
        Manager = Where->second;
        return S_OK;
    }

    rt::ComPtr<CtiServicesManager> Created = rt::Make<CtiServicesManager>();
    if (!Created)
        return E_OUTOFMEMORY;

    try
    {
        CtiManagers->emplace(Thread, Created);
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
    Manager = std::move(Created);
    return S_OK;
}

HRESULT
CtiLanguageForTag(
    _In_ HSTRING Tag,
    _Outptr_ wg::ILanguage **Language)
{
    rt::ComPtr<wg::ILanguageFactory> Factory;
    const rt::StringReference Name(L"Windows.Globalization.Language");

    *Language = nullptr;
    const HRESULT Status = RoGetActivationFactory(Name.Get(), __uuidof(wg::ILanguageFactory), Factory.PutVoid());
    if (FAILED(Status))
        return Status;
    return Factory->CreateLanguage(Tag, Language);
}

HRESULT
CtiCreateDeferral(
    _In_ std::function<void()> Completed,
    _Outptr_ wf::IDeferral **Deferral)
{
    rt::ComPtr<wf::IDeferralFactory> Factory;
    const rt::StringReference Name(L"Windows.Foundation.Deferral");

    *Deferral = nullptr;
    const HRESULT Status = RoGetActivationFactory(Name.Get(), __uuidof(wf::IDeferralFactory), Factory.PutVoid());
    if (FAILED(Status))
        return Status;

    rt::ComPtr<wf::IDeferralCompletedHandler> Handler = rt::MakeDelegate<wf::IDeferralCompletedHandler>([Completed = std::move(Completed)]() {
        if (Completed)
            Completed();
        return S_OK;
    });
    if (!Handler)
        return E_OUTOFMEMORY;
    return Factory->Create(Handler.Get(), Deferral);
}

HWND
CtiThreadCoreWindow(VOID)
{
    rt::ComPtr<wuc::ICoreWindowStatic> Statics;
    rt::ComPtr<wuc::ICoreWindow> Window;
    rt::ComPtr<ICoreWindowInterop> Interop;
    const rt::StringReference Name(L"Windows.UI.Core.CoreWindow");
    HWND Handle = nullptr;

    if (FAILED(RoGetActivationFactory(Name.Get(), __uuidof(wuc::ICoreWindowStatic), Statics.PutVoid())))
        return nullptr;
    if (FAILED(Statics->GetForCurrentThread(Window.Put())) || !Window)
        return nullptr;
    if (FAILED(Window.As(Interop)) || FAILED(Interop->get_WindowHandle(&Handle)))
        return nullptr;
    return Handle;
}

/* The language set by the last layout change, or the thread's current layout before any */
STDMETHODIMP
CtiServicesManager::get_InputLanguage(
    _Outptr_ wg::ILanguage **Value)
{
    rt::String Tag;

    if (!Value)
        return E_POINTER;
    *Value = nullptr;

    CopyInputLanguageTag(Tag);
    if (Tag.Empty())
    {
        WCHAR Name[LOCALE_NAME_MAX_LENGTH];
        size_t Length;

        if (FAILED(CtiTagFromLanguage(LOWORD(HandleToUlong(GetKeyboardLayout(0))), Name, ARRAYSIZE(Name), &Length)))
            return S_OK;
        if (FAILED(Tag.Set(std::wstring_view(Name, Length))))
            return S_OK;
    }

    CtiLanguageForTag(Tag.Get(), Value);
    return S_OK;
}

STDMETHODIMP
CtiServicesManager::add_InputLanguageChanged(
    _In_ wutc::ServicesManagerHandler *Handler,
    _Out_ EventRegistrationToken *Cookie)
{
    return m_InputLanguageChanged.Add(Handler, Cookie);
}

STDMETHODIMP
CtiServicesManager::remove_InputLanguageChanged(
    _In_ EventRegistrationToken Cookie)
{
    return m_InputLanguageChanged.Remove(Cookie);
}

STDMETHODIMP
CtiServicesManager::CreateEditContext(
    _Outptr_ wutc::ICoreTextEditContext **Value)
{
    return rt::MakeAs<wutc::ICoreTextEditContext>(new (std::nothrow) CtiEditContext(this), Value);
}

HRESULT
CtiServicesManager::UpdateInputLanguage(
    _In_ LANGID Language)
{
    WCHAR Name[LOCALE_NAME_MAX_LENGTH];
    size_t Length;

    const HRESULT Status = CtiTagFromLanguage(Language, Name, ARRAYSIZE(Name), &Length);
    if (FAILED(Status))
        return Status;
    return SetCurrentInputLanguage(std::wstring_view(Name, Length));
}

HRESULT
CtiServicesManager::CopyInputLanguageTag(
    _Out_ rt::String &Tag)
{
    std::scoped_lock Lock(m_Lock);
    Tag = m_InputLanguage;
    return S_OK;
}

HRESULT
CtiServicesManager::SetCurrentInputLanguage(
    _In_ std::wstring_view Tag)
{
    {
        std::scoped_lock Lock(m_Lock);
        if (m_InputLanguage.View() == Tag)
            return S_OK;

        const HRESULT Status = m_InputLanguage.Set(Tag);
        if (FAILED(Status))
            return Status;
    }

    if (!m_InputLanguageChanged.Empty())
        m_InputLanguageChanged.Invoke(static_cast<wutc::ICoreTextServicesManager *>(this), static_cast<IInspectable *>(nullptr));
    return S_OK;
}

HRESULT
CtiCreateServicesManagerFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<CtiServicesManagerFactory>(Factory);
}

HRESULT
CtiCreateServicesConstantsFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<CtiServicesConstantsFactory>(Factory);
}
