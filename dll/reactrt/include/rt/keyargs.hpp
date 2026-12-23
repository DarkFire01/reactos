/*
 * PROJECT:     ReactOS ReactRT
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Window and keyboard event arguments shared by Windows.UI and InputHost
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <windows.system.h>
#include <windows.ui.core.h>
#include <rt/object.hpp>

#include <span>

namespace rt::input
{
    namespace ws = ABI::Windows::System;
    namespace wuc = ABI::Windows::UI::Core;

    struct HandledArgs : wuc::ICoreWindowEventArgs
    {
        using RtInterface = wuc::ICoreWindowEventArgs;

        STDMETHODIMP
        get_Handled(
            _Out_ boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Handled;
            return S_OK;
        }

        STDMETHODIMP
        put_Handled(
            _In_ boolean Value) override
        {
            m_Handled = Value != FALSE;
            return S_OK;
        }

        bool m_Handled = false;
    };

    /* Window arguments belong to the window thread. */
    template <class Derived, class Interface>
    class WindowArgs : public rt::Object<Derived, Interface, HandledArgs>
    {
    public:
        static bool Agile() noexcept { return false; }

        static std::span<const IID>
        IidList() noexcept
        {
            static constexpr IID List[] = { __uuidof(Interface), __uuidof(IWeakReferenceSource), __uuidof(wuc::ICoreWindowEventArgs) };
            return List;
        }
    };

    inline wuc::CorePhysicalKeyStatus
    StatusFromKeyData(
        _In_ LPARAM KeyData)
    {
        wuc::CorePhysicalKeyStatus Status = {};
        Status.RepeatCount = LOWORD(KeyData);
        Status.ScanCode = (KeyData >> 16) & 0xFF;
        Status.IsExtendedKey = (KeyData >> 24) & 1;
        Status.IsMenuKeyDown = (KeyData >> 29) & 1;
        Status.WasKeyDown = (KeyData >> 30) & 1;
        Status.IsKeyReleased = (KeyData >> 31) & 1;
        return Status;
    }

    class KeyEventArgs final : public WindowArgs<KeyEventArgs, wuc::IKeyEventArgs>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Core.KeyEventArgs"; }

        KeyEventArgs(
            _In_ UINT32 VirtualKey,
            _In_ LPARAM KeyData,
            _In_ BOOL System) noexcept : m_Key(VirtualKey), m_Status(StatusFromKeyData(KeyData))
        {
            if (!System)
                m_Status.IsMenuKeyDown = FALSE;
            if (m_Status.IsKeyReleased)
            {
                m_Status.RepeatCount = 1;
                m_Status.WasKeyDown = TRUE;
            }
            m_Handled = true;
        }

        STDMETHODIMP
        get_VirtualKey(
            _Out_ ws::VirtualKey *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = (ws::VirtualKey)m_Key;
            return S_OK;
        }

        STDMETHODIMP
        get_KeyStatus(
            _Out_ wuc::CorePhysicalKeyStatus *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Status;
            return S_OK;
        }

    private:
        const UINT32 m_Key;
        wuc::CorePhysicalKeyStatus m_Status;
    };

    class CharacterReceivedEventArgs final : public WindowArgs<CharacterReceivedEventArgs, wuc::ICharacterReceivedEventArgs>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Core.CharacterReceivedEventArgs"; }

        CharacterReceivedEventArgs(
            _In_ UINT32 KeyCode,
            _In_ LPARAM KeyData) noexcept : m_Code(KeyCode), m_Status(StatusFromKeyData(KeyData))
        {
            m_Handled = true;
        }

        STDMETHODIMP
        get_KeyCode(
            _Out_ UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Code;
            return S_OK;
        }

        STDMETHODIMP
        get_KeyStatus(
            _Out_ wuc::CorePhysicalKeyStatus *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Status;
            return S_OK;
        }

    private:
        const UINT32 m_Code;
        const wuc::CorePhysicalKeyStatus m_Status;
    };

    /* The dispatcher also exposes the original key message. */
    struct __declspec(uuid("6e7dd78c-1107-4193-8168-4be44e97778c")) __declspec(novtable) ICwPrivateAcceleratorArgs : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE get_WindowHandle(_Out_ HWND *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_Message(_Out_ MSG *Value) = 0;
    };

    class AcceleratorKeyEventArgs final
        : public rt::Object<AcceleratorKeyEventArgs, wuc::IAcceleratorKeyEventArgs, HandledArgs, rt::Cloaked<ICwPrivateAcceleratorArgs>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Core.AcceleratorKeyEventArgs"; }

        static std::span<const IID>
        IidList() noexcept
        {
            static constexpr IID List[] = { __uuidof(wuc::IAcceleratorKeyEventArgs), __uuidof(IWeakReferenceSource),
                                            __uuidof(wuc::ICoreWindowEventArgs) };
            return List;
        }

        explicit AcceleratorKeyEventArgs(
            _In_ const MSG &Message) noexcept
            : m_Type((wuc::CoreAcceleratorKeyEventType)(Message.message - WM_KEYFIRST)), m_Key((UINT32)Message.wParam),
              m_Status(StatusFromKeyData(Message.lParam)), m_Message(Message)
        {
        }

        /* IPrivateAcceleratorArgs */
        STDMETHODIMP
        get_WindowHandle(
            _Out_ HWND *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Message.hwnd;
            return S_OK;
        }

        STDMETHODIMP
        get_Message(
            _Out_ MSG *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Message;
            return S_OK;
        }

        STDMETHODIMP
        get_EventType(
            _Out_ wuc::CoreAcceleratorKeyEventType *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Type;
            return S_OK;
        }

        STDMETHODIMP
        get_VirtualKey(
            _Out_ ws::VirtualKey *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = (ws::VirtualKey)m_Key;
            return S_OK;
        }

        STDMETHODIMP
        get_KeyStatus(
            _Out_ wuc::CorePhysicalKeyStatus *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Status;
            return S_OK;
        }

    private:
        const wuc::CoreAcceleratorKeyEventType m_Type;
        const UINT32 m_Key;
        const wuc::CorePhysicalKeyStatus m_Status;
        const MSG m_Message;
    };
}
