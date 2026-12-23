/*
 * PROJECT:     ReactOS Windows Storage
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     File random access streams, transacted writes and Windows.Storage.Streams.FileRandomAccessStream
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "storage.hpp"
#include <shlwapi.h>

#include <atomic>
#include <mutex>

namespace
{
    /*
     * Creates or truncates the file first when the disposition asks for it, so the stream itself
     * only ever opens a file that is there.
     */
    HRESULT
    PrepareFile(
        _In_ const std::wstring &Path,
        _In_ wss::FileOpenDisposition Disposition) noexcept
    {
        DWORD Create;

        switch (Disposition)
        {
            case wss::FileOpenDisposition_OpenExisting:
                return S_OK;
            case wss::FileOpenDisposition_OpenAlways:
                Create = OPEN_ALWAYS;
                break;
            case wss::FileOpenDisposition_CreateNew:
                Create = CREATE_NEW;
                break;
            case wss::FileOpenDisposition_CreateAlways:
                Create = CREATE_ALWAYS;
                break;
            case wss::FileOpenDisposition_TruncateExisting:
                Create = TRUNCATE_EXISTING;
                break;
            default:
                return E_INVALIDARG;
        }

        HANDLE File = CreateFileW(Path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, Create,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
        if (File == INVALID_HANDLE_VALUE)
            return HRESULT_FROM_WIN32(GetLastError());
        CloseHandle(File);
        return S_OK;
    }

    /*
     * The sharing the host's file handle manager asks for. A reader with no options shares everything,
     * where the host also holds an oplock that writers break.
     */
    DWORD
    ShareMode(
        _In_ ws::FileAccessMode Mode,
        _In_ ws::StorageOpenOptions Options) noexcept
    {
        switch (Options)
        {
            case ws::StorageOpenOptions_None:
                return Mode == ws::FileAccessMode_Read ? (FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE) : (FILE_SHARE_READ | FILE_SHARE_DELETE);
            case ws::StorageOpenOptions_AllowOnlyReaders:
                return FILE_SHARE_READ;
            case ws::StorageOpenOptions_AllowReadersAndWriters:
                return FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
            default:
                return 0;
        }
    }

    /* An IStream over an open file handle, which it owns */
    class HandleStream final : public IStream
    {
    public:
        HandleStream(
            _In_ HANDLE File,
            _In_ DWORD Mode,
            _In_ std::wstring &&Path) noexcept : m_File(File), m_Mode(Mode), m_Path(std::move(Path))
        {
            rt::ObjectCount.fetch_add(1);
        }

        ~HandleStream()
        {
            CloseHandle(m_File);
            rt::ObjectCount.fetch_sub(1);
        }

        STDMETHODIMP
        QueryInterface(
            REFIID Iid,
            void **Object) override
        {
            if (!Object)
                return E_POINTER;
            *Object = nullptr;
            if (!IsEqualIID(Iid, IID_IUnknown) && !IsEqualIID(Iid, IID_ISequentialStream) && !IsEqualIID(Iid, IID_IStream))
                return E_NOINTERFACE;
            *Object = static_cast<IStream *>(this);
            AddRef();
            return S_OK;
        }

        STDMETHODIMP_(ULONG) AddRef() override { return ++m_References; }

        STDMETHODIMP_(ULONG)
        Release() override
        {
            const ULONG Remaining = --m_References;
            if (Remaining == 0)
                delete this;
            return Remaining;
        }

        STDMETHODIMP
        Read(
            void *Data,
            ULONG Count,
            ULONG *Done) override
        {
            DWORD Got = 0;

            std::lock_guard<std::mutex> Guard(m_Lock);
            if (Done)
                *Done = 0;
            if (!ReadFile(m_File, Data, Count, &Got, nullptr))
                return HRESULT_FROM_WIN32(GetLastError());
            if (Done)
                *Done = Got;
            return Got < Count ? S_FALSE : S_OK;
        }

        STDMETHODIMP
        Write(
            const void *Data,
            ULONG Count,
            ULONG *Done) override
        {
            DWORD Put = 0;

            std::lock_guard<std::mutex> Guard(m_Lock);
            if (Done)
                *Done = 0;
            if (!WriteFile(m_File, Data, Count, &Put, nullptr))
                return HRESULT_FROM_WIN32(GetLastError());
            if (Done)
                *Done = Put;
            return S_OK;
        }

        STDMETHODIMP
        Seek(
            LARGE_INTEGER Move,
            DWORD Origin,
            ULARGE_INTEGER *Position) override
        {
            LARGE_INTEGER Now;

            if (Origin > STREAM_SEEK_END)
                return STG_E_INVALIDFUNCTION;
            std::lock_guard<std::mutex> Guard(m_Lock);
            if (!SetFilePointerEx(m_File, Move, &Now, Origin))
                return HRESULT_FROM_WIN32(GetLastError());
            if (Position)
                Position->QuadPart = static_cast<ULONGLONG>(Now.QuadPart);
            return S_OK;
        }

        STDMETHODIMP
        SetSize(
            ULARGE_INTEGER Size) override
        {
            LARGE_INTEGER Zero = {};
            LARGE_INTEGER Saved;
            LARGE_INTEGER End;

            std::lock_guard<std::mutex> Guard(m_Lock);
            End.QuadPart = static_cast<LONGLONG>(Size.QuadPart);
            if (!SetFilePointerEx(m_File, Zero, &Saved, FILE_CURRENT) || !SetFilePointerEx(m_File, End, nullptr, FILE_BEGIN))
                return HRESULT_FROM_WIN32(GetLastError());
            const BOOL Set = SetEndOfFile(m_File);
            const DWORD Error = GetLastError();
            SetFilePointerEx(m_File, Saved, nullptr, FILE_BEGIN);
            return Set ? S_OK : HRESULT_FROM_WIN32(Error);
        }

        STDMETHODIMP
        CopyTo(
            IStream *Target,
            ULARGE_INTEGER Count,
            ULARGE_INTEGER *Read,
            ULARGE_INTEGER *Written) override
        {
            BYTE Buffer[0x2000];
            ULONGLONG Left = Count.QuadPart;
            ULONGLONG In = 0;
            ULONGLONG Out = 0;
            HRESULT Status = S_OK;

            if (!Target)
                return STG_E_INVALIDPOINTER;
            while (Left)
            {
                ULONG Got = 0;
                ULONG Put = 0;
                Status = this->Read(Buffer, Left < sizeof(Buffer) ? static_cast<ULONG>(Left) : sizeof(Buffer), &Got);
                if (FAILED(Status) || !Got)
                    break;
                In += Got;
                Status = Target->Write(Buffer, Got, &Put);
                Out += Put;
                if (FAILED(Status))
                    break;
                Left -= Got;
            }
            if (Read)
                Read->QuadPart = In;
            if (Written)
                Written->QuadPart = Out;
            return FAILED(Status) ? Status : S_OK;
        }

        STDMETHODIMP
        Commit(
            DWORD Flags) override
        {
            UNREFERENCED_PARAMETER(Flags);
            return FlushFileBuffers(m_File) || !(m_Mode & (STGM_WRITE | STGM_READWRITE)) ? S_OK : HRESULT_FROM_WIN32(GetLastError());
        }

        STDMETHODIMP Revert() override { return E_NOTIMPL; }

        STDMETHODIMP
        LockRegion(
            ULARGE_INTEGER Offset,
            ULARGE_INTEGER Count,
            DWORD Type) override
        {
            UNREFERENCED_PARAMETER(Offset);
            UNREFERENCED_PARAMETER(Count);
            UNREFERENCED_PARAMETER(Type);
            return STG_E_INVALIDFUNCTION;
        }

        STDMETHODIMP
        UnlockRegion(
            ULARGE_INTEGER Offset,
            ULARGE_INTEGER Count,
            DWORD Type) override
        {
            UNREFERENCED_PARAMETER(Offset);
            UNREFERENCED_PARAMETER(Count);
            UNREFERENCED_PARAMETER(Type);
            return STG_E_INVALIDFUNCTION;
        }

        STDMETHODIMP
        Stat(
            STATSTG *Info,
            DWORD Flags) override
        {
            BY_HANDLE_FILE_INFORMATION File;

            if (!Info)
                return STG_E_INVALIDPOINTER;
            ZeroMemory(Info, sizeof(*Info));
            if (!GetFileInformationByHandle(m_File, &File))
                return HRESULT_FROM_WIN32(GetLastError());
            if (!(Flags & STATFLAG_NONAME))
            {
                const SIZE_T Bytes = (m_Path.size() + 1) * sizeof(WCHAR);
                Info->pwcsName = static_cast<LPOLESTR>(CoTaskMemAlloc(Bytes));
                if (!Info->pwcsName)
                    return E_OUTOFMEMORY;
                memcpy(Info->pwcsName, m_Path.c_str(), Bytes);
            }
            Info->type = STGTY_STREAM;
            Info->cbSize.LowPart = File.nFileSizeLow;
            Info->cbSize.HighPart = File.nFileSizeHigh;
            Info->mtime = File.ftLastWriteTime;
            Info->ctime = File.ftCreationTime;
            Info->atime = File.ftLastAccessTime;
            Info->grfMode = m_Mode;
            return S_OK;
        }

        STDMETHODIMP
        Clone(
            IStream **Copy) override
        {
            if (!Copy)
                return STG_E_INVALIDPOINTER;
            *Copy = nullptr;
            return E_NOTIMPL;
        }

    private:
        std::atomic<ULONG> m_References{ 1 };
        std::mutex m_Lock;
        HANDLE m_File;
        DWORD m_Mode;
        std::wstring m_Path;
    };

    HRESULT
    CheckOpenArguments(
        _In_ ws::FileAccessMode Mode,
        _In_ ws::StorageOpenOptions Options,
        _In_ wss::FileOpenDisposition Disposition) noexcept
    {
        if (Mode != ws::FileAccessMode_Read && Mode != ws::FileAccessMode_ReadWrite)
            return WsReportError(E_INVALIDARG, L"accessMode");
        if (static_cast<ULONG>(Options) > ws::StorageOpenOptions_AllowReadersAndWriters)
            return WsReportError(E_INVALIDARG, L"sharingOptions");
        if (static_cast<ULONG>(Disposition) > wss::FileOpenDisposition_TruncateExisting)
            return WsReportError(E_INVALIDARG, L"openDisposition");
        return S_OK;
    }

    /*
     * Writes go to a copy next to the file; committing moves the copy over the file, and closing
     * without a commit throws the copy away.
     */
    class StreamTransaction final : public rt::Object<StreamTransaction, ws::IStorageStreamTransaction, wf::IClosable>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.StorageStreamTransaction"; }

        ~StreamTransaction()
        {
            Discard();
        }

        HRESULT
        Initialize(
            _In_ const std::wstring &Target,
            _In_ wss::FileOpenDisposition Disposition) noexcept
        {
            WCHAR Folder[MAX_PATH];
            WCHAR Temporary[MAX_PATH];

            const DWORD Existing = GetFileAttributesW(Target.c_str());
            const bool Present = Existing != INVALID_FILE_ATTRIBUTES;
            if (Present && (Existing & FILE_ATTRIBUTE_DIRECTORY))
                return E_ACCESSDENIED;
            if (!Present && (Disposition == wss::FileOpenDisposition_OpenExisting || Disposition == wss::FileOpenDisposition_TruncateExisting))
                return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
            if (Present && Disposition == wss::FileOpenDisposition_CreateNew)
                return HRESULT_FROM_WIN32(ERROR_FILE_EXISTS);

            if (Target.size() >= ARRAYSIZE(Folder))
                return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
            wcscpy_s(Folder, ARRAYSIZE(Folder), Target.c_str());
            PathRemoveFileSpecW(Folder);
            if (!GetTempFileNameW(Folder, L"~ws", 0, Temporary))
                return HRESULT_FROM_WIN32(GetLastError());

            try
            {
                m_Target = Target;
                m_Temporary = Temporary;
            }
            catch (...)
            {
                DeleteFileW(Temporary);
                return E_OUTOFMEMORY;
            }

            const bool KeepContent = Present && (Disposition == wss::FileOpenDisposition_OpenExisting || Disposition == wss::FileOpenDisposition_OpenAlways);
            if (KeepContent && !CopyFileW(Target.c_str(), Temporary, FALSE))
                return HRESULT_FROM_WIN32(GetLastError());

            rt::ComPtr<IStream> File;
            HRESULT Status = SHCreateStreamOnFileEx(Temporary, STGM_READWRITE | STGM_SHARE_DENY_WRITE, FILE_ATTRIBUTE_NORMAL, FALSE, nullptr, File.Put());
            if (SUCCEEDED(Status))
                Status = WsCreateRandomAccessStreamOverStream(File.Get(), 0, __uuidof(wss::IRandomAccessStream), m_Stream.PutVoid());
            return Status;
        }

        STDMETHODIMP
        get_Stream(
            wss::IRandomAccessStream **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            std::scoped_lock Lock(m_Lock);
            if (!m_Stream)
                return RO_E_CLOSED;
            return m_Stream.CopyTo(Value);
        }

        STDMETHODIMP
        CommitAsync(
            wf::IAsyncAction **Operation) override
        {
            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            {
                std::scoped_lock Lock(m_Lock);
                if (!m_Stream)
                    return RO_E_CLOSED;
            }

            rt::ComPtr<StreamTransaction> Self(this);
            return WsRunAction([Self]() -> HRESULT {
                return Self->Commit();
            }, Operation);
        }

        STDMETHODIMP
        Close() override
        {
            Discard();
            return S_OK;
        }

    private:
        /* The stream lets go of the copy before it moves over the file */
        HRESULT
        Commit() noexcept
        {
            rt::ComPtr<wss::IRandomAccessStream> Stream;
            {
                std::scoped_lock Lock(m_Lock);
                Stream = std::move(m_Stream);
                m_Stream.Reset();
            }
            if (!Stream)
                return RO_E_CLOSED;
            WsCloseObject(Stream.Get());
            Stream.Reset();

            if (!MoveFileExW(m_Temporary.c_str(), m_Target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED | MOVEFILE_WRITE_THROUGH))
                return HRESULT_FROM_WIN32(GetLastError());
            std::scoped_lock Lock(m_Lock);
            m_Committed = true;
            return S_OK;
        }

        VOID
        Discard() noexcept
        {
            rt::ComPtr<wss::IRandomAccessStream> Stream;
            bool Remove;
            {
                std::scoped_lock Lock(m_Lock);
                Stream = std::move(m_Stream);
                m_Stream.Reset();
                Remove = !m_Committed && !m_Temporary.empty();
                m_Committed = true;
            }
            WsCloseObject(Stream.Get());
            Stream.Reset();
            if (Remove)
                DeleteFileW(m_Temporary.c_str());
        }

        std::mutex m_Lock;
        std::wstring m_Target;
        std::wstring m_Temporary;
        rt::ComPtr<wss::IRandomAccessStream> m_Stream;
        bool m_Committed = false;
    };

    /* Paths are checked when the call is made; the file is opened on the thread pool */
    class FileStreamStatics final : public rt::ActivationFactory<FileStreamStatics, wss::IFileRandomAccessStreamStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.Streams.FileRandomAccessStream"; }

        STDMETHODIMP
        OpenAsync(
            HSTRING Path,
            ws::FileAccessMode Mode,
            WsStreamOperation **Operation) override
        {
            return OpenWithOptionsAsync(Path, Mode, ws::StorageOpenOptions_None, wss::FileOpenDisposition_OpenExisting, Operation);
        }

        STDMETHODIMP
        OpenWithOptionsAsync(
            HSTRING Path,
            ws::FileAccessMode Mode,
            ws::StorageOpenOptions Options,
            wss::FileOpenDisposition Disposition,
            WsStreamOperation **Operation) override
        {
            std::wstring Checked;

            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            HRESULT Status = CheckOpenArguments(Mode, Options, Disposition);
            if (FAILED(Status))
                return Status;
            Status = WsCheckPath(rt::View(Path), 0, &Checked);
            if (FAILED(Status))
                return WsConvertFileError(Status);

            return WsRunOperation<WsStreamOperation>([Checked = std::move(Checked), Mode, Options, Disposition](wss::IRandomAccessStream **Result) {
                return WsOpenFileStream(Checked, Mode, Options, Disposition, Result);
            }, Operation);
        }

        STDMETHODIMP
        OpenTransactedWriteAsync(
            HSTRING Path,
            WsTransactionOperation **Operation) override
        {
            return OpenTransactedWriteWithOptionsAsync(Path, ws::StorageOpenOptions_None, wss::FileOpenDisposition_OpenExisting, Operation);
        }

        STDMETHODIMP
        OpenTransactedWriteWithOptionsAsync(
            HSTRING Path,
            ws::StorageOpenOptions Options,
            wss::FileOpenDisposition Disposition,
            WsTransactionOperation **Operation) override
        {
            std::wstring Checked;

            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            HRESULT Status = CheckOpenArguments(ws::FileAccessMode_ReadWrite, Options, Disposition);
            if (FAILED(Status))
                return Status;
            if (Options == ws::StorageOpenOptions_AllowReadersAndWriters)
                return WsReportError(E_INVALIDARG, L"openOptions");
            Status = WsCheckPath(rt::View(Path), 0, &Checked);
            if (FAILED(Status))
                return WsConvertFileError(Status);

            return WsRunOperation<WsTransactionOperation>([Checked = std::move(Checked), Options, Disposition](ws::IStorageStreamTransaction **Result) {
                return WsOpenTransaction(Checked, Options, Disposition, Result);
            }, Operation);
        }

        /* Only the calling user is served here */
        STDMETHODIMP
        OpenForUserAsync(
            ABI::Windows::System::IUser *User,
            HSTRING Path,
            ws::FileAccessMode Mode,
            WsStreamOperation **Operation) override
        {
            UNREFERENCED_PARAMETER(User);
            return OpenAsync(Path, Mode, Operation);
        }

        STDMETHODIMP
        OpenForUserWithOptionsAsync(
            ABI::Windows::System::IUser *User,
            HSTRING Path,
            ws::FileAccessMode Mode,
            ws::StorageOpenOptions Options,
            wss::FileOpenDisposition Disposition,
            WsStreamOperation **Operation) override
        {
            UNREFERENCED_PARAMETER(User);
            return OpenWithOptionsAsync(Path, Mode, Options, Disposition, Operation);
        }

        STDMETHODIMP
        OpenTransactedWriteForUserAsync(
            ABI::Windows::System::IUser *User,
            HSTRING Path,
            WsTransactionOperation **Operation) override
        {
            UNREFERENCED_PARAMETER(User);
            return OpenTransactedWriteAsync(Path, Operation);
        }

        STDMETHODIMP
        OpenTransactedWriteForUserWithOptionsAsync(
            ABI::Windows::System::IUser *User,
            HSTRING Path,
            ws::StorageOpenOptions Options,
            wss::FileOpenDisposition Disposition,
            WsTransactionOperation **Operation) override
        {
            UNREFERENCED_PARAMETER(User);
            return OpenTransactedWriteWithOptionsAsync(Path, Options, Disposition, Operation);
        }
    };
}

/**
 * @brief
 * Opens Path as a random access stream over a file IStream. Read access never creates the file
 * unless the disposition asks for it.
 */
HRESULT
WsOpenFileStream(
    _In_ const std::wstring &Path,
    _In_ ws::FileAccessMode Mode,
    _In_ ws::StorageOpenOptions Options,
    _In_ wss::FileOpenDisposition Disposition,
    _Outptr_ wss::IRandomAccessStream **Stream) noexcept
{
    rt::ComPtr<IStream> File;

    *Stream = nullptr;
    const DWORD Attributes = GetFileAttributesW(Path.c_str());
    if (Attributes != INVALID_FILE_ATTRIBUTES && (Attributes & FILE_ATTRIBUTE_DIRECTORY))
        return E_ACCESSDENIED;

    HRESULT Status = PrepareFile(Path, Disposition);
    if (FAILED(Status))
        return Status;

    Status = WsEnsureStreamedContent(Path);
    if (FAILED(Status))
        return Status;

    const bool Writes = Mode == ws::FileAccessMode_ReadWrite;
    HANDLE Handle = CreateFileW(Path.c_str(), Writes ? (GENERIC_READ | GENERIC_WRITE) : GENERIC_READ, ShareMode(Mode, Options), nullptr, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    if (Handle == INVALID_HANDLE_VALUE)
        return HRESULT_FROM_WIN32(GetLastError());

    try
    {
        File.Attach(new HandleStream(Handle, Writes ? STGM_READWRITE : STGM_READ, std::wstring(Path)));
    }
    catch (...)
    {
        CloseHandle(Handle);
        return E_OUTOFMEMORY;
    }
    return WsCreateRandomAccessStreamOverStream(File.Get(), 0, __uuidof(wss::IRandomAccessStream), reinterpret_cast<void **>(Stream));
}

HRESULT
WsOpenTransaction(
    _In_ const std::wstring &Path,
    _In_ ws::StorageOpenOptions Options,
    _In_ wss::FileOpenDisposition Disposition,
    _Outptr_ ws::IStorageStreamTransaction **Transaction) noexcept
{
    UNREFERENCED_PARAMETER(Options);

    *Transaction = nullptr;
    HRESULT Status = WsEnsureStreamedContent(Path);
    if (FAILED(Status))
        return Status;
    rt::ComPtr<StreamTransaction> Created = rt::Make<StreamTransaction>();
    if (!Created)
        return E_OUTOFMEMORY;
    Status = Created->Initialize(Path, Disposition);
    if (FAILED(Status))
        return Status;
    *Transaction = Created.Detach();
    return S_OK;
}

HRESULT
WsCreateFileStreamFactory(
    IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<FileStreamStatics>(Factory);
}
