/*
 * PROJECT:     ReactOS Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Owned and borrowed HSTRING wrappers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <string>
#include <string_view>
#include <utility>
#include <winstring.h>

namespace rt
{
    class String
    {
    public:
        String() noexcept = default;

        String(
            String &&Other) noexcept : m_String(std::exchange(Other.m_String, nullptr))
        {
        }

        /* Duplicating only adds a reference, so copies are cheap */
        String(
            const String &Other) noexcept
        {
            WindowsDuplicateString(Other.m_String, &m_String);
        }

        String &
        operator=(
            const String &Other) noexcept
        {
            if (this != &Other)
                WindowsDuplicateString(Other.m_String, Put());
            return *this;
        }

        ~String()
        {
            WindowsDeleteString(m_String);
        }

        String &
        operator=(
            String &&Other) noexcept
        {
            std::swap(m_String, Other.m_String);
            return *this;
        }

        HSTRING Get() const noexcept { return m_String; }

        HSTRING *
        Put() noexcept
        {
            WindowsDeleteString(std::exchange(m_String, nullptr));
            return &m_String;
        }

        HSTRING Detach() noexcept { return std::exchange(m_String, nullptr); }

        std::wstring_view
        View() const noexcept
        {
            UINT32 Length = 0;
            PCWSTR Buffer = WindowsGetStringRawBuffer(m_String, &Length);
            return std::wstring_view(Buffer, Length);
        }

        bool Empty() const noexcept { return WindowsIsStringEmpty(m_String) != FALSE; }

        HRESULT
        Set(
            std::wstring_view Text) noexcept
        {
            return WindowsCreateString(Text.data(), static_cast<UINT32>(Text.size()), Put());
        }

        HRESULT
        Duplicate(
            HSTRING Source) noexcept
        {
            return WindowsDuplicateString(Source, Put());
        }

        /* Hands out a new string for an [out] parameter */
        HRESULT
        CopyTo(
            HSTRING *Out) const noexcept
        {
            if (!Out)
                return E_POINTER;
            return WindowsDuplicateString(m_String, Out);
        }

    private:
        HSTRING m_String = nullptr;
    };

    /* Fast-pass string over text the caller keeps alive for the call */
    class StringReference
    {
    public:
        StringReference(
            std::wstring_view Text) noexcept
        {
            if (FAILED(WindowsCreateStringReference(Text.data(), static_cast<UINT32>(Text.size()), &m_Header, &m_String)))
                m_String = nullptr;
        }

        StringReference(const StringReference &) = delete;
        StringReference &operator=(const StringReference &) = delete;

        HSTRING Get() const noexcept { return m_String; }

    private:
        HSTRING_HEADER m_Header{};
        HSTRING m_String = nullptr;
    };

    inline std::wstring_view
    View(
        HSTRING String) noexcept
    {
        UINT32 Length = 0;
        PCWSTR Buffer = WindowsGetStringRawBuffer(String, &Length);
        return std::wstring_view(Buffer, Length);
    }

    inline HRESULT
    MakeString(
        std::wstring_view Text,
        HSTRING *Out) noexcept
    {
        if (!Out)
            return E_POINTER;
        return WindowsCreateString(Text.data(), static_cast<UINT32>(Text.size()), Out);
    }

    inline bool
    HasEmbeddedNull(
        HSTRING String) noexcept
    {
        BOOL Result = FALSE;
        WindowsStringHasEmbeddedNull(String, &Result);
        return Result != FALSE;
    }
}
