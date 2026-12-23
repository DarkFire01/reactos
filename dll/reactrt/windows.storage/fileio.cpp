/*
 * PROJECT:     ReactOS Windows Storage
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Storage.FileIO and PathIO
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "storage.hpp"

namespace
{
    using Encoding = wss::UnicodeEncoding;

    /* No encoding given: reading looks for a byte order mark and writing uses UTF-8 without one */
    constexpr int AutoEncoding = -1;

    using Bytes = std::vector<BYTE>;

    const BYTE Utf8Mark[] = { 0xEF, 0xBB, 0xBF };
    const BYTE Utf16LeMark[] = { 0xFF, 0xFE };
    const BYTE Utf16BeMark[] = { 0xFE, 0xFF };

    bool
    StartsWith(
        _In_ const Bytes &Data,
        _In_reads_(Size) const BYTE *Mark,
        _In_ size_t Size) noexcept
    {
        return Data.size() >= Size && !memcmp(Data.data(), Mark, Size);
    }

    HRESULT
    ReadAll(
        _In_ const std::wstring &Path,
        _Out_ Bytes *Data)
    {
        const HRESULT Pending = WsEnsureStreamedContent(Path);
        if (FAILED(Pending))
            return Pending;

        HANDLE File = CreateFileW(Path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (File == INVALID_HANDLE_VALUE)
            return HRESULT_FROM_WIN32(GetLastError());

        LARGE_INTEGER Size;
        HRESULT Status = GetFileSizeEx(File, &Size) ? S_OK : HRESULT_FROM_WIN32(GetLastError());
        if (SUCCEEDED(Status) && Size.QuadPart > UINT32_MAX)
            Status = E_OUTOFMEMORY;
        if (SUCCEEDED(Status))
        {
            Data->resize(static_cast<size_t>(Size.QuadPart));
            DWORD Read = 0;
            if (!Data->empty() && !ReadFile(File, Data->data(), static_cast<DWORD>(Data->size()), &Read, nullptr))
                Status = HRESULT_FROM_WIN32(GetLastError());
            else
                Data->resize(Read);
        }
        CloseHandle(File);
        return Status;
    }

    /* Replaces the content of an existing file, or adds to its end */
    HRESULT
    WriteAll(
        _In_ const std::wstring &Path,
        _In_reads_bytes_(Size) const BYTE *Data,
        _In_ size_t Size,
        _In_ bool Append,
        _Out_opt_ bool *WasEmpty)
    {
        if (Size > MAXDWORD)
            return E_INVALIDARG;

        const HRESULT Pending = WsEnsureStreamedContent(Path);
        if (FAILED(Pending))
            return Pending;

        HANDLE File = CreateFileW(Path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (File == INVALID_HANDLE_VALUE)
            return HRESULT_FROM_WIN32(GetLastError());

        HRESULT Status = S_OK;
        LARGE_INTEGER Zero = {};
        LARGE_INTEGER End = {};
        if (Append)
        {
            if (!SetFilePointerEx(File, Zero, &End, FILE_END))
                Status = HRESULT_FROM_WIN32(GetLastError());
            if (WasEmpty)
                *WasEmpty = End.QuadPart == 0;
        }

        DWORD Written = 0;
        if (SUCCEEDED(Status) && Size && !WriteFile(File, Data, static_cast<DWORD>(Size), &Written, nullptr))
            Status = HRESULT_FROM_WIN32(GetLastError());
        if (SUCCEEDED(Status) && !Append && !SetEndOfFile(File))
            Status = HRESULT_FROM_WIN32(GetLastError());
        CloseHandle(File);
        return Status;
    }

    HRESULT
    Decode(
        _In_ const Bytes &Data,
        _In_ int Requested,
        _Out_ std::wstring *Text)
    {
        int Chosen = Requested;
        size_t Skip = 0;

        if (StartsWith(Data, Utf8Mark, sizeof(Utf8Mark)) && (Chosen == AutoEncoding || Chosen == wss::UnicodeEncoding_Utf8))
        {
            Chosen = wss::UnicodeEncoding_Utf8;
            Skip = sizeof(Utf8Mark);
        }
        else if (StartsWith(Data, Utf16LeMark, sizeof(Utf16LeMark)) && (Chosen == AutoEncoding || Chosen == wss::UnicodeEncoding_Utf16LE))
        {
            Chosen = wss::UnicodeEncoding_Utf16LE;
            Skip = sizeof(Utf16LeMark);
        }
        else if (StartsWith(Data, Utf16BeMark, sizeof(Utf16BeMark)) && (Chosen == AutoEncoding || Chosen == wss::UnicodeEncoding_Utf16BE))
        {
            Chosen = wss::UnicodeEncoding_Utf16BE;
            Skip = sizeof(Utf16BeMark);
        }
        else if (Chosen == AutoEncoding)
        {
            Chosen = wss::UnicodeEncoding_Utf8;
        }

        const BYTE *Start = Data.data() + Skip;
        const size_t Length = Data.size() - Skip;
        Text->clear();
        if (!Length)
            return S_OK;

        if (Chosen == wss::UnicodeEncoding_Utf8)
        {
            if (Length > INT_MAX)
                return E_OUTOFMEMORY;
            const int Needed = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, reinterpret_cast<LPCCH>(Start), static_cast<int>(Length), nullptr, 0);
            if (!Needed)
                return HRESULT_FROM_WIN32(GetLastError());
            Text->resize(Needed);
            MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, reinterpret_cast<LPCCH>(Start), static_cast<int>(Length), Text->data(), Needed);
            return S_OK;
        }

        if (Length % sizeof(WCHAR))
            return HRESULT_FROM_WIN32(ERROR_NO_UNICODE_TRANSLATION);
        Text->resize(Length / sizeof(WCHAR));
        for (size_t Index = 0; Index < Text->size(); Index++)
        {
            const BYTE First = Start[Index * 2];
            const BYTE Second = Start[Index * 2 + 1];
            (*Text)[Index] = Chosen == wss::UnicodeEncoding_Utf16LE ? static_cast<WCHAR>(First | (Second << 8)) : static_cast<WCHAR>((First << 8) | Second);
        }
        return S_OK;
    }

    /* An encoding the caller names gets its byte order mark when Marked is set */
    HRESULT
    Encode(
        _In_ std::wstring_view Text,
        _In_ int Requested,
        _In_ bool Marked,
        _Out_ Bytes *Data)
    {
        const int Chosen = Requested == AutoEncoding ? wss::UnicodeEncoding_Utf8 : Requested;

        Data->clear();
        if (Marked && Requested != AutoEncoding)
        {
            if (Chosen == wss::UnicodeEncoding_Utf8)
                Data->assign(Utf8Mark, Utf8Mark + sizeof(Utf8Mark));
            else if (Chosen == wss::UnicodeEncoding_Utf16LE)
                Data->assign(Utf16LeMark, Utf16LeMark + sizeof(Utf16LeMark));
            else
                Data->assign(Utf16BeMark, Utf16BeMark + sizeof(Utf16BeMark));
        }
        if (Text.empty())
            return S_OK;

        if (Chosen == wss::UnicodeEncoding_Utf8)
        {
            if (Text.size() > INT_MAX)
                return E_OUTOFMEMORY;
            const int Needed = WideCharToMultiByte(CP_UTF8, 0, Text.data(), static_cast<int>(Text.size()), nullptr, 0, nullptr, nullptr);
            if (!Needed)
                return HRESULT_FROM_WIN32(GetLastError());
            const size_t Offset = Data->size();
            Data->resize(Offset + Needed);
            WideCharToMultiByte(CP_UTF8, 0, Text.data(), static_cast<int>(Text.size()), reinterpret_cast<LPSTR>(Data->data() + Offset), Needed, nullptr, nullptr);
            return S_OK;
        }

        for (WCHAR Char : Text)
        {
            const BYTE Low = static_cast<BYTE>(Char & 0xFF);
            const BYTE High = static_cast<BYTE>(Char >> 8);
            Data->push_back(Chosen == wss::UnicodeEncoding_Utf16LE ? Low : High);
            Data->push_back(Chosen == wss::UnicodeEncoding_Utf16LE ? High : Low);
        }
        return S_OK;
    }

    /* Lines end at CR LF, LF or CR; an ending on the last line does not start another */
    std::vector<std::wstring>
    SplitLines(
        _In_ const std::wstring &Text)
    {
        std::vector<std::wstring> Lines;
        size_t Start = 0;
        size_t Index = 0;
        while (Index < Text.size())
        {
            if (Text[Index] == L'\r' || Text[Index] == L'\n')
            {
                Lines.emplace_back(Text, Start, Index - Start);
                if (Text[Index] == L'\r' && Index + 1 < Text.size() && Text[Index + 1] == L'\n')
                    Index++;
                Start = Index + 1;
            }
            Index++;
        }
        if (Start < Text.size())
            Lines.emplace_back(Text, Start, Text.size() - Start);
        return Lines;
    }

    HRESULT
    JoinLines(
        _In_ wfc::IIterable<HSTRING> *Lines,
        _Out_ std::wstring *Text)
    {
        rt::ComPtr<wfc::IIterator<HSTRING>> Cursor;
        boolean HasCurrent = FALSE;

        HRESULT Status = Lines->First(Cursor.Put());
        if (SUCCEEDED(Status))
            Status = Cursor->get_HasCurrent(&HasCurrent);
        while (SUCCEEDED(Status) && HasCurrent)
        {
            rt::String Line;
            Status = Cursor->get_Current(Line.Put());
            if (FAILED(Status))
                break;
            Text->append(Line.View());
            Text->append(L"\r\n");
            Status = Cursor->MoveNext(&HasCurrent);
        }
        return Status;
    }

    HRESULT
    MakeBuffer(
        _In_ const Bytes &Data,
        _Outptr_ wss::IBuffer **Buffer)
    {
        rt::ComPtr<wss::IBufferFactory> Factory;
        rt::ComPtr<IBufferByteAccess> Access;
        rt::StringReference ClassId(L"Windows.Storage.Streams.Buffer");
        BYTE *Memory = nullptr;

        *Buffer = nullptr;
        if (Data.size() > UINT32_MAX)
            return E_OUTOFMEMORY;
        HRESULT Status = RoGetActivationFactory(ClassId.Get(), __uuidof(wss::IBufferFactory), Factory.PutVoid());
        if (SUCCEEDED(Status))
            Status = Factory->Create(static_cast<UINT32>(Data.size()), Buffer);
        if (SUCCEEDED(Status))
            Status = (*Buffer)->QueryInterface(__uuidof(IBufferByteAccess), Access.PutVoid());
        if (SUCCEEDED(Status))
            Status = Access->Buffer(&Memory);
        if (SUCCEEDED(Status))
        {
            if (!Data.empty())
                memcpy(Memory, Data.data(), Data.size());
            Status = (*Buffer)->put_Length(static_cast<UINT32>(Data.size()));
        }
        if (FAILED(Status) && *Buffer)
        {
            (*Buffer)->Release();
            *Buffer = nullptr;
        }
        return Status;
    }

    HRESULT
    CopyBuffer(
        _In_ wss::IBuffer *Buffer,
        _Out_ Bytes *Data)
    {
        rt::ComPtr<IBufferByteAccess> Access;
        BYTE *Memory = nullptr;
        UINT32 Length = 0;

        HRESULT Status = Buffer->get_Length(&Length);
        if (SUCCEEDED(Status))
            Status = Buffer->QueryInterface(__uuidof(IBufferByteAccess), Access.PutVoid());
        if (SUCCEEDED(Status))
            Status = Access->Buffer(&Memory);
        if (SUCCEEDED(Status))
            Data->assign(Memory, Memory + Length);
        return Status;
    }

    /*
     * How a target names its file: FileIO hands over a storage file, PathIO a path. The path of a
     * storage file is read when the call is made.
     */
    HRESULT
    TargetPath(
        _In_opt_ ws::IStorageFile *File,
        _Out_ std::wstring *Path) noexcept
    {
        if (!File)
            return E_POINTER;
        return WsGetItemPath(File, Path);
    }

    HRESULT
    TargetPath(
        _In_ HSTRING Absolute,
        _Out_ std::wstring *Path) noexcept
    {
        const HRESULT Status = WsCheckPath(rt::View(Absolute), 0, Path);
        return WsConvertFileError(Status);
    }

    template <class Target>
    HRESULT
    ReadText(
        _In_ Target Source,
        _In_ int Requested,
        _Outptr_ WsTextOperation **Operation) noexcept
    {
        std::wstring Path;
        rt::ComPtr<WsTextOperation> Pending;

        if (!Operation)
            return E_POINTER;
        *Operation = nullptr;
        HRESULT Status = TargetPath(Source, &Path);
        if (SUCCEEDED(Status))
            Status = WsCreateTextOperation(Pending.Put());
        if (FAILED(Status))
            return Status;

        Status = WsQueue([Pending, Path = std::move(Path), Requested]() {
            std::wstring Text;
            HRESULT Status;
            try
            {
                Bytes Data;
                Status = ReadAll(Path, &Data);
                if (SUCCEEDED(Status))
                    Status = Decode(Data, Requested, &Text);
            }
            catch (...)
            {
                Status = E_OUTOFMEMORY;
            }
            WsCompleteTextOperation(Pending.Get(), WsConvertFileError(Status), Text);
        });
        if (FAILED(Status))
            return Status;
        *Operation = Pending.Detach();
        return S_OK;
    }

    template <class Target>
    HRESULT
    ReadLines(
        _In_ Target Source,
        _In_ int Requested,
        _Outptr_ WsLinesOperation **Operation) noexcept
    {
        std::wstring Path;

        if (!Operation)
            return E_POINTER;
        *Operation = nullptr;
        const HRESULT Status = TargetPath(Source, &Path);
        if (FAILED(Status))
            return Status;
        return WsRunOperation<WsLinesOperation>([Path = std::move(Path), Requested](wfc::IVector<HSTRING> **Result) -> HRESULT {
            try
            {
                Bytes Data;
                std::wstring Text;
                HRESULT Status = ReadAll(Path, &Data);
                if (SUCCEEDED(Status))
                    Status = Decode(Data, Requested, &Text);
                if (FAILED(Status))
                    return Status;
                return WsCreateStringVector(SplitLines(Text), Result);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }, Operation);
    }

    template <class Target>
    HRESULT
    ReadBuffer(
        _In_ Target Source,
        _Outptr_ WsBufferOperation **Operation) noexcept
    {
        std::wstring Path;

        if (!Operation)
            return E_POINTER;
        *Operation = nullptr;
        const HRESULT Status = TargetPath(Source, &Path);
        if (FAILED(Status))
            return Status;
        return WsRunOperation<WsBufferOperation>([Path = std::move(Path)](wss::IBuffer **Result) -> HRESULT {
            try
            {
                Bytes Data;
                const HRESULT Status = ReadAll(Path, &Data);
                if (FAILED(Status))
                    return Status;
                return MakeBuffer(Data, Result);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }, Operation);
    }

    /* Text written with a named encoding starts with its byte order mark, unless it is added to a file that has content */
    template <class Target>
    HRESULT
    WriteText(
        _In_ Target Destination,
        _In_ std::wstring &&Text,
        _In_ int Requested,
        _In_ bool Append,
        _Outptr_ wf::IAsyncAction **Operation) noexcept
    {
        std::wstring Path;

        if (!Operation)
            return E_POINTER;
        *Operation = nullptr;
        const HRESULT Status = TargetPath(Destination, &Path);
        if (FAILED(Status))
            return Status;
        return WsRunAction([Path = std::move(Path), Text = std::move(Text), Requested, Append]() -> HRESULT {
            try
            {
                Bytes Data;
                bool Marked = !Append;
                if (Append && Requested != AutoEncoding)
                {
                    WIN32_FILE_ATTRIBUTE_DATA Info;
                    Marked = GetFileAttributesExW(Path.c_str(), GetFileExInfoStandard, &Info) && !Info.nFileSizeHigh && !Info.nFileSizeLow;
                }
                HRESULT Status = Encode(Text, Requested, Marked, &Data);
                if (FAILED(Status))
                    return Status;
                return WriteAll(Path, Data.data(), Data.size(), Append, nullptr);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }, Operation);
    }

    template <class Target>
    HRESULT
    WriteLines(
        _In_ Target Destination,
        _In_ wfc::IIterable<HSTRING> *Lines,
        _In_ int Requested,
        _In_ bool Append,
        _Outptr_ wf::IAsyncAction **Operation) noexcept
    {
        std::wstring Text;

        if (!Operation)
            return E_POINTER;
        *Operation = nullptr;
        if (!Lines)
            return E_POINTER;
        try
        {
            const HRESULT Status = JoinLines(Lines, &Text);
            if (FAILED(Status))
                return Status;
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        return WriteText(Destination, std::move(Text), Requested, Append, Operation);
    }

    template <class Target>
    HRESULT
    WriteBytes(
        _In_ Target Destination,
        _In_ Bytes &&Data,
        _Outptr_ wf::IAsyncAction **Operation) noexcept
    {
        std::wstring Path;

        if (!Operation)
            return E_POINTER;
        *Operation = nullptr;
        const HRESULT Status = TargetPath(Destination, &Path);
        if (FAILED(Status))
            return Status;
        return WsRunAction([Path = std::move(Path), Data = std::move(Data)]() -> HRESULT {
            try
            {
                return WriteAll(Path, Data.data(), Data.size(), false, nullptr);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }, Operation);
    }

    template <class Target>
    HRESULT
    WriteBuffer(
        _In_ Target Destination,
        _In_opt_ wss::IBuffer *Buffer,
        _Outptr_ wf::IAsyncAction **Operation) noexcept
    {
        Bytes Data;

        if (!Operation)
            return E_POINTER;
        *Operation = nullptr;
        if (!Buffer)
            return E_POINTER;
        try
        {
            const HRESULT Status = CopyBuffer(Buffer, &Data);
            if (FAILED(Status))
                return Status;
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        return WriteBytes(Destination, std::move(Data), Operation);
    }

    template <class Target>
    HRESULT
    WriteRaw(
        _In_ Target Destination,
        _In_ UINT32 Size,
        _In_reads_opt_(Size) BYTE *Data,
        _Outptr_ wf::IAsyncAction **Operation) noexcept
    {
        Bytes Copy;

        if (!Operation)
            return E_POINTER;
        *Operation = nullptr;
        if (Size && !Data)
            return E_POINTER;
        try
        {
            Copy.assign(Data, Data + Size);
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        return WriteBytes(Destination, std::move(Copy), Operation);
    }

    std::wstring
    TextOf(
        _In_ HSTRING Contents)
    {
        return std::wstring(rt::View(Contents));
    }

    /* Both classes take the same calls; Target is IStorageFile * for FileIO and HSTRING for PathIO */
    template <class Derived, class Statics, class Target>
    class TextStatics : public rt::ActivationFactory<Derived, Statics>
    {
    public:
        STDMETHODIMP
        ReadTextAsync(
            Target Source,
            WsTextOperation **Operation) override
        {
            return ReadText(Source, AutoEncoding, Operation);
        }

        STDMETHODIMP
        ReadTextWithEncodingAsync(
            Target Source,
            Encoding Requested,
            WsTextOperation **Operation) override
        {
            return ReadText(Source, Requested, Operation);
        }

        STDMETHODIMP
        WriteTextAsync(
            Target Destination,
            HSTRING Contents,
            wf::IAsyncAction **Operation) override
        {
            return Write(Destination, Contents, AutoEncoding, false, Operation);
        }

        STDMETHODIMP
        WriteTextWithEncodingAsync(
            Target Destination,
            HSTRING Contents,
            Encoding Requested,
            wf::IAsyncAction **Operation) override
        {
            return Write(Destination, Contents, Requested, false, Operation);
        }

        STDMETHODIMP
        AppendTextAsync(
            Target Destination,
            HSTRING Contents,
            wf::IAsyncAction **Operation) override
        {
            return Write(Destination, Contents, AutoEncoding, true, Operation);
        }

        STDMETHODIMP
        AppendTextWithEncodingAsync(
            Target Destination,
            HSTRING Contents,
            Encoding Requested,
            wf::IAsyncAction **Operation) override
        {
            return Write(Destination, Contents, Requested, true, Operation);
        }

        STDMETHODIMP
        ReadLinesAsync(
            Target Source,
            WsLinesOperation **Operation) override
        {
            return ReadLines(Source, AutoEncoding, Operation);
        }

        STDMETHODIMP
        ReadLinesWithEncodingAsync(
            Target Source,
            Encoding Requested,
            WsLinesOperation **Operation) override
        {
            return ReadLines(Source, Requested, Operation);
        }

        STDMETHODIMP
        WriteLinesAsync(
            Target Destination,
            wfc::IIterable<HSTRING> *Lines,
            wf::IAsyncAction **Operation) override
        {
            return WriteLines(Destination, Lines, AutoEncoding, false, Operation);
        }

        STDMETHODIMP
        WriteLinesWithEncodingAsync(
            Target Destination,
            wfc::IIterable<HSTRING> *Lines,
            Encoding Requested,
            wf::IAsyncAction **Operation) override
        {
            return WriteLines(Destination, Lines, Requested, false, Operation);
        }

        STDMETHODIMP
        AppendLinesAsync(
            Target Destination,
            wfc::IIterable<HSTRING> *Lines,
            wf::IAsyncAction **Operation) override
        {
            return WriteLines(Destination, Lines, AutoEncoding, true, Operation);
        }

        STDMETHODIMP
        AppendLinesWithEncodingAsync(
            Target Destination,
            wfc::IIterable<HSTRING> *Lines,
            Encoding Requested,
            wf::IAsyncAction **Operation) override
        {
            return WriteLines(Destination, Lines, Requested, true, Operation);
        }

        STDMETHODIMP
        ReadBufferAsync(
            Target Source,
            WsBufferOperation **Operation) override
        {
            return ReadBuffer(Source, Operation);
        }

        STDMETHODIMP
        WriteBufferAsync(
            Target Destination,
            wss::IBuffer *Buffer,
            wf::IAsyncAction **Operation) override
        {
            return WriteBuffer(Destination, Buffer, Operation);
        }

        STDMETHODIMP
        WriteBytesAsync(
            Target Destination,
            UINT32 Size,
            BYTE *Data,
            wf::IAsyncAction **Operation) override
        {
            return WriteRaw(Destination, Size, Data, Operation);
        }

    private:
        static HRESULT
        Write(
            _In_ Target Destination,
            _In_ HSTRING Contents,
            _In_ int Requested,
            _In_ bool Append,
            _Outptr_ wf::IAsyncAction **Operation) noexcept
        {
            try
            {
                return WriteText(Destination, TextOf(Contents), Requested, Append, Operation);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }
    };

    class FileIOStatics final : public TextStatics<FileIOStatics, ws::IFileIOStatics, ws::IStorageFile *>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.FileIO"; }
    };

    class PathIOStatics final : public TextStatics<PathIOStatics, ws::IPathIOStatics, HSTRING>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.PathIO"; }
    };
}

HRESULT
WsCreateFileIOFactory(
    IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<FileIOStatics>(Factory);
}

HRESULT
WsCreatePathIOFactory(
    IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<PathIOStatics>(Factory);
}
