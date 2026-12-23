/*
 * PROJECT:     ReactOS Internet Runtime Utilities
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations of iertutil.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include <winnls.h>
#include <objbase.h>
#include <oleauto.h>
#include <urlmon.h>
#include <roapi.h>
#include <winstring.h>

#include <windows.foundation.h>
#include <windows.foundation.collections.h>

#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include <rt/foundation.hpp>
#include <rt/object.hpp>
#include <rt/module.hpp>

namespace wf = ABI::Windows::Foundation;
namespace wfc = ABI::Windows::Foundation::Collections;

/* Factories, one per activatable class */
HRESULT IuCreateUriFactory(IActivationFactory **Factory) noexcept;
HRESULT IuCreateDecoderFactory(IActivationFactory **Factory) noexcept;

/* A WwwFormUrlDecoder over a query that starts with '?'; anything else decodes to no entries */
HRESULT
IuCreateDecoder(
    _In_opt_ HSTRING Query,
    _Outptr_ wf::IWwwFormUrlDecoderRuntimeClass **Decoder) noexcept;

/* Percent encodes everything outside the RFC 3986 unreserved set, as UTF-8 */
HRESULT
IuEscapeComponent(
    _In_ std::wstring_view Text,
    _Out_ std::wstring &Escaped);

/* Decodes %XX sequences as UTF-8, putting U+FFFD in place of bytes that do not form characters */
HRESULT
IuUnescapeComponent(
    _In_ std::wstring_view Text,
    _Out_ std::wstring &Unescaped);

/*
 * Decodes one name or value of a form query: '+' is a space and %XX a byte, and the bytes must be
 * strict UTF-8. Fails with E_INVALIDARG or HRESULT_FROM_WIN32(ERROR_NO_UNICODE_TRANSLATION).
 */
HRESULT
IuDecodeFormField(
    _In_ std::wstring_view Text,
    _Out_ std::wstring &Decoded);
