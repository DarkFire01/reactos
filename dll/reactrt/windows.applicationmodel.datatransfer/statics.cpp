/*
 * PROJECT:     ReactOS Windows.ApplicationModel.DataTransfer
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     StandardDataFormats and HtmlFormatHelper
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "datatransfer.hpp"

#include <cstdio>

namespace
{
    const char DtHtmlHeader[] = "Version:1.0\r\nStartHTML:%08d\r\nEndHTML:%08d\r\nStartFragment:%08d\r\nEndFragment:%08d\r\n";
    const char DtHtmlPrefix[] = "<!DOCTYPE><HTML><HEAD></HEAD><BODY><!--StartFragment -->";
    const char DtHtmlSuffix[] = "<!--EndFragment --></BODY></HTML>";

    /* Length of the header once its four numbers are written */
    const size_t DtHtmlHeaderLength = 97;

    HRESULT
    DtGiveName(
        _In_ std::wstring_view Name,
        _Out_ HSTRING *Value)
    {
        if (!Value)
            return E_POINTER;
        return WindowsCreateString(Name.data(), static_cast<UINT32>(Name.size()), Value);
    }

    class DtStandardFormatsFactory final
        : public rt::ActivationFactory<DtStandardFormatsFactory,
                                       wadt::IStandardDataFormatsStatics,
                                       wadt::IStandardDataFormatsStatics2,
                                       wadt::IStandardDataFormatsStatics3>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.DataTransfer.StandardDataFormats"; }

        STDMETHODIMP get_Text(_Out_ HSTRING *Value) override { return DtGiveName(DT_NAME_TEXT, Value); }
        STDMETHODIMP get_Uri(_Out_ HSTRING *Value) override { return DtGiveName(DT_NAME_WEBLINK, Value); }
        STDMETHODIMP get_Html(_Out_ HSTRING *Value) override { return DtGiveName(DT_NAME_HTML, Value); }
        STDMETHODIMP get_Rtf(_Out_ HSTRING *Value) override { return DtGiveName(DT_NAME_RTF, Value); }
        STDMETHODIMP get_Bitmap(_Out_ HSTRING *Value) override { return DtGiveName(DT_NAME_BITMAP, Value); }
        STDMETHODIMP get_StorageItems(_Out_ HSTRING *Value) override { return DtGiveName(DT_NAME_STORAGEITEMS, Value); }
        STDMETHODIMP get_WebLink(_Out_ HSTRING *Value) override { return DtGiveName(DT_NAME_WEBLINK, Value); }
        STDMETHODIMP get_ApplicationLink(_Out_ HSTRING *Value) override { return DtGiveName(DT_NAME_APPLINK, Value); }
        STDMETHODIMP get_UserActivityJsonArray(_Out_ HSTRING *Value) override { return DtGiveName(DT_NAME_ACTIVITY, Value); }
    };

    /* Offsets an HTML Format header gives, in bytes of the UTF-8 text */
    struct DtHtmlOffsets
    {
        long StartHtml = 0;
        long EndHtml = 0;
        long StartFragment = 0;
        long EndFragment = 0;
    };

    /* Finds "Key:" from Cursor on and hands back the text up to the end of that line */
    bool
    DtHeaderValue(
        _In_ const std::string &Text,
        _Inout_ size_t &Cursor,
        _In_ const char *Key,
        _Out_ std::string &Value)
    {
        std::string Label(Key);
        size_t Found;
        size_t End;

        Label += ':';
        Found = Text.find(Label, Cursor);
        if (Found == std::string::npos)
            return false;
        Found += Label.size();
        End = Text.find_first_of("\r\n", Found);
        if (End == std::string::npos)
            End = Text.size();
        Value.assign(Text, Found, End - Found);
        Cursor = End;
        return true;
    }

    bool
    DtHeaderNumber(
        _In_ const std::string &Text,
        _Inout_ size_t &Cursor,
        _In_ const char *Key,
        _Out_ long &Number)
    {
        std::string Value;
        size_t Position = 0;
        bool Negative = false;
        long long Total = 0;

        Number = 0;
        if (!DtHeaderValue(Text, Cursor, Key, Value))
            return false;
        while (Position < Value.size() && Value[Position] == ' ')
            Position++;
        if (Position < Value.size() && (Value[Position] == '-' || Value[Position] == '+'))
            Negative = Value[Position++] == '-';
        if (Position >= Value.size() || Value[Position] < '0' || Value[Position] > '9')
            return false;
        while (Position < Value.size() && Value[Position] >= '0' && Value[Position] <= '9')
        {
            Total = Total * 10 + (Value[Position++] - '0');
            if (Total > 0x7FFFFFFF)
                return false;
        }
        Number = static_cast<long>(Negative ? -Total : Total);
        return true;
    }

    /* Reads the header and checks the fragment lies inside the text */
    HRESULT
    DtParseHtmlHeader(
        _In_ const std::string &Text,
        _Out_ DtHtmlOffsets &Offsets)
    {
        size_t Cursor = 0;
        long Selection;
        std::string Ignored;

        if (!DtHeaderValue(Text, Cursor, "Version", Ignored) ||
            !DtHeaderNumber(Text, Cursor, "StartHTML", Offsets.StartHtml) ||
            !DtHeaderNumber(Text, Cursor, "EndHTML", Offsets.EndHtml) ||
            !DtHeaderNumber(Text, Cursor, "StartFragment", Offsets.StartFragment) ||
            !DtHeaderNumber(Text, Cursor, "EndFragment", Offsets.EndFragment))
        {
            return E_INVALIDARG;
        }
        if (DtHeaderNumber(Text, Cursor, "StartSelection", Selection))
            DtHeaderNumber(Text, Cursor, "EndSelection", Selection);
        DtHeaderValue(Text, Cursor, "SourceURL", Ignored);

        if (Offsets.StartFragment <= 0 || Offsets.StartFragment >= Offsets.EndFragment)
            return E_INVALIDARG;
        if (static_cast<size_t>(Offsets.EndFragment) > Text.size())
            return E_BOUNDS;

        /* Both HTML offsets may be left out as -1 */
        if (Offsets.StartHtml < 0)
        {
            if (Offsets.EndHtml >= 0)
                return E_INVALIDARG;
            Offsets.StartHtml = Offsets.StartFragment;
            Offsets.EndHtml = Offsets.EndFragment;
            return S_OK;
        }
        if (Offsets.EndHtml < 0 || Offsets.StartHtml >= Offsets.EndHtml)
            return E_INVALIDARG;
        if (static_cast<size_t>(Offsets.EndHtml) > Text.size())
            return E_BOUNDS;
        return S_OK;
    }

    class DtHtmlHelperFactory final : public rt::ActivationFactory<DtHtmlHelperFactory, wadt::IHtmlFormatHelperStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.DataTransfer.HtmlFormatHelper"; }

        /* Failures are reported through the error info only; the call itself succeeds with no result */
        STDMETHODIMP
        GetStaticFragment(
            _In_opt_ HSTRING HtmlFormat,
            _Out_ HSTRING *HtmlFragment) override
        {
            DtHtmlOffsets Offsets;
            std::string Text;
            UINT32 Length = 0;
            PCWSTR Buffer;
            HRESULT Status;

            if (!HtmlFragment)
                return E_POINTER;
            *HtmlFragment = nullptr;
            if (!HtmlFormat)
            {
                RoOriginateError(E_POINTER, nullptr);
                return S_OK;
            }
            Buffer = WindowsGetStringRawBuffer(HtmlFormat, &Length);
            Status = DtUtf8FromUtf16(Buffer, Length, Text);
            if (SUCCEEDED(Status))
            {
                Status = DtParseHtmlHeader(Text, Offsets);
                if (FAILED(Status))
                    RoOriginateError(Status, nullptr);
            }
            if (SUCCEEDED(Status))
            {
                DtUtf16FromUtf8(Text.data() + Offsets.StartFragment,
                                static_cast<SIZE_T>(Offsets.EndFragment - Offsets.StartFragment),
                                HtmlFragment);
            }
            return S_OK;
        }

        STDMETHODIMP
        CreateHtmlFormat(
            _In_opt_ HSTRING HtmlFragment,
            _Out_ HSTRING *HtmlFormat) override
        {
            std::string Fragment;
            std::string Result;
            UINT32 Length = 0;
            PCWSTR Buffer;
            char Header[DtHtmlHeaderLength + 1];
            size_t StartFragment;
            size_t EndFragment;

            if (!HtmlFormat)
                return E_POINTER;
            *HtmlFormat = nullptr;
            if (!HtmlFragment)
            {
                RoOriginateError(E_POINTER, nullptr);
                return S_OK;
            }
            Buffer = WindowsGetStringRawBuffer(HtmlFragment, &Length);
            if (FAILED(DtUtf8FromUtf16(Buffer, Length, Fragment)))
                return S_OK;

            StartFragment = DtHtmlHeaderLength + sizeof(DtHtmlPrefix) - 1;
            EndFragment = StartFragment + Fragment.size();
            if (EndFragment + sizeof(DtHtmlSuffix) - 1 > 99999999)
                return S_OK;
            _snprintf(Header,
                      sizeof(Header),
                      DtHtmlHeader,
                      static_cast<int>(DtHtmlHeaderLength),
                      static_cast<int>(EndFragment + sizeof(DtHtmlSuffix) - 1),
                      static_cast<int>(StartFragment),
                      static_cast<int>(EndFragment));
            Header[DtHtmlHeaderLength] = '\0';
            try
            {
                Result = Header;
                Result += DtHtmlPrefix;
                Result += Fragment;
                Result += DtHtmlSuffix;
            }
            catch (...)
            {
                return S_OK;
            }
            DtUtf16FromUtf8(Result.data(), Result.size(), HtmlFormat);
            return S_OK;
        }
    };
}

HRESULT
DtCreateStandardFormatsFactory(
    _COM_Outptr_ IActivationFactory **Factory)
{
    return rt::CreateFactory<DtStandardFormatsFactory>(Factory);
}

HRESULT
DtCreateHtmlHelperFactory(
    _COM_Outptr_ IActivationFactory **Factory)
{
    return rt::CreateFactory<DtHtmlHelperFactory>(Factory);
}
