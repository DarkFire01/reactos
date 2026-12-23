/*
 * PROJECT:     ReactOS Windows Storage
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Streamed files and Windows.Storage.StreamedFileDataRequest
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "storage.hpp"
#include <urlmon.h>

#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>

namespace
{
    /*
     * Where the content of one streamed file is gathered and the path the file is known by. The
     * content is produced once, by the first caller that needs it, and the others wait for it.
     */
    class StreamedJob : public std::enable_shared_from_this<StreamedJob>
    {
    public:
        StreamedJob(
            _In_opt_ ws::IStreamedFileDataRequestedHandler *Handler,
            _In_opt_ wf::IUriRuntimeClass *Uri,
            _In_ std::wstring &&Content,
            _In_ std::wstring &&Target) :
            m_Handler(Handler),
            m_Uri(Uri),
            m_Content(std::move(Content)),
            m_Target(std::move(Target))
        {
        }

        const std::wstring &
        ContentPath() const noexcept
        {
            return m_Content;
        }

        /* The path the storage file stands for */
        const std::wstring &
        ItemPath() const noexcept
        {
            return m_Target.empty() ? m_Content : m_Target;
        }

        HRESULT
        Ensure() noexcept;

        /* Records how producing the content ended and wakes the callers waiting on it */
        VOID
        Finish(
            _In_ HRESULT Status) noexcept;

    private:
        HRESULT
        Start() noexcept;

        enum class Stage
        {
            Idle,
            Running,
            Done
        };

        std::mutex m_Lock;
        std::condition_variable m_Finished;
        Stage m_Stage = Stage::Idle;
        HRESULT m_Result = S_OK;
        DWORD m_Runner = 0;
        rt::ComPtr<ws::IStreamedFileDataRequestedHandler> m_Handler;
        rt::ComPtr<wf::IUriRuntimeClass> m_Uri;
        std::wstring m_Content;
        std::wstring m_Target;
    };

    struct PathLess
    {
        bool
        operator()(
            _In_ const std::wstring &Left,
            _In_ const std::wstring &Right) const noexcept
        {
            return _wcsicmp(Left.c_str(), Right.c_str()) < 0;
        }
    };

    /* Streamed files whose content has not been produced yet, by item path */
    std::mutex PendingLock;
    std::map<std::wstring, std::shared_ptr<StreamedJob>, PathLess> PendingJobs;

    VOID
    StreamedJob::Finish(
        _In_ HRESULT Status) noexcept
    {
        if (SUCCEEDED(Status) && !m_Target.empty())
        {
            if (!MoveFileExW(m_Content.c_str(), m_Target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED))
                Status = HRESULT_FROM_WIN32(GetLastError());
        }
        if (FAILED(Status) && !m_Target.empty())
            DeleteFileW(m_Content.c_str());

        /* A failure stays, so every later use of the file sees it */
        if (SUCCEEDED(Status))
        {
            std::lock_guard<std::mutex> Guard(PendingLock);
            auto Found = PendingJobs.find(ItemPath());
            if (Found != PendingJobs.end() && Found->second.get() == this)
                PendingJobs.erase(Found);
        }

        {
            std::lock_guard<std::mutex> Guard(m_Lock);
            m_Result = SUCCEEDED(Status) ? S_OK : WsConvertFileError(Status);
            m_Stage = Stage::Done;
            m_Handler.Reset();
            m_Uri.Reset();
        }
        m_Finished.notify_all();
    }

    /* The stream a streamed file's handler writes to; closing it, or letting it go, hands the content over */
    class StreamedRequest final : public rt::Object<StreamedRequest, wss::IOutputStream, wf::IClosable, ws::IStreamedFileDataRequest>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.StreamedFileDataRequest"; }

        ~StreamedRequest()
        {
            Done(S_OK);
        }

        HRESULT
        Initialize(
            _In_ wss::IOutputStream *Inner,
            _In_ std::shared_ptr<StreamedJob> Job) noexcept
        {
            m_Inner = Inner;
            m_Job = std::move(Job);
            return S_OK;
        }

        STDMETHODIMP
        WriteAsync(
            wss::IBuffer *Buffer,
            WsWriteOperation **Operation) override
        {
            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            rt::ComPtr<wss::IOutputStream> Inner = Current();
            if (!Inner)
                return RO_E_CLOSED;
            return Inner->WriteAsync(Buffer, Operation);
        }

        STDMETHODIMP
        FlushAsync(
            IInspectable **Operation) override
        {
            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            rt::ComPtr<wss::IOutputStream> Inner = Current();
            if (!Inner)
                return RO_E_CLOSED;
            return Inner->FlushAsync(Operation);
        }

        STDMETHODIMP
        Close() override
        {
            return Done(S_OK);
        }

        STDMETHODIMP
        FailAndClose(
            ws::StreamedFileFailureMode Mode) override
        {
            HRESULT Status = S_OK;

            switch (Mode)
            {
                case ws::StreamedFileFailureMode_Failed:
                    Status = HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
                    break;
                case ws::StreamedFileFailureMode_CurrentlyUnavailable:
                    Status = E_PENDING;
                    break;
                case ws::StreamedFileFailureMode_Incomplete:
                    Status = E_ABORT;
                    break;
                default:
                    break;
            }
            return Done(Status);
        }

    private:
        rt::ComPtr<wss::IOutputStream>
        Current()
        {
            std::lock_guard<std::mutex> Guard(m_Lock);
            return m_Inner;
        }

        /* Only the first close counts */
        HRESULT
        Done(
            _In_ HRESULT Status) noexcept
        {
            rt::ComPtr<wss::IOutputStream> Inner;
            std::shared_ptr<StreamedJob> Job;

            {
                std::lock_guard<std::mutex> Guard(m_Lock);
                Inner = std::move(m_Inner);
                Job = std::move(m_Job);
            }
            if (!Inner)
                return S_OK;

            WsCloseObject(Inner.Get());
            Inner.Reset();
            if (Job)
            {
                const HRESULT Queued = WsQueue([Job, Status]() {
                    Job->Finish(Status);
                });
                if (FAILED(Queued))
                    Job->Finish(Queued);
            }
            return S_OK;
        }

        std::mutex m_Lock;
        rt::ComPtr<wss::IOutputStream> m_Inner;
        std::shared_ptr<StreamedJob> m_Job;
    };

    /* A new, empty folder under the temporary folder for one streamed file */
    HRESULT
    MakeContentPath(
        _In_ const std::wstring &Name,
        _Out_ std::wstring *Path)
    {
        WCHAR Base[MAX_PATH + 1];
        WCHAR Unique[40];
        GUID Id;

        const DWORD Length = GetTempPathW(ARRAYSIZE(Base), Base);
        if (!Length || Length >= ARRAYSIZE(Base))
            return HRESULT_FROM_WIN32(GetLastError() ? GetLastError() : ERROR_BUFFER_OVERFLOW);

        HRESULT Status = CoCreateGuid(&Id);
        if (FAILED(Status))
            return Status;
        if (!StringFromGUID2(Id, Unique, ARRAYSIZE(Unique)))
            return E_UNEXPECTED;

        std::wstring Folder(Base);
        Folder.append(L"StreamedFiles");
        if (!CreateDirectoryW(Folder.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
            return HRESULT_FROM_WIN32(GetLastError());
        Folder.push_back(L'\\');
        Folder.append(Unique);
        if (!CreateDirectoryW(Folder.c_str(), nullptr))
            return HRESULT_FROM_WIN32(GetLastError());

        Folder.push_back(L'\\');
        Folder.append(Name);
        *Path = std::move(Folder);
        return S_OK;
    }

    /* Hands the handler a request over an empty file at the job's content path */
    HRESULT
    RunHandler(
        _In_ ws::IStreamedFileDataRequestedHandler *Handler,
        _In_ std::shared_ptr<StreamedJob> Job) noexcept
    {
        rt::ComPtr<wss::IRandomAccessStream> Stream;
        rt::ComPtr<wss::IOutputStream> Output;

        HRESULT Status = WsOpenFileStream(Job->ContentPath(), ws::FileAccessMode_ReadWrite, ws::StorageOpenOptions_None, wss::FileOpenDisposition_CreateAlways,
                                          Stream.Put());
        if (SUCCEEDED(Status))
            Status = Stream->GetOutputStreamAt(0, Output.Put());
        if (FAILED(Status))
            return Status;

        rt::ComPtr<StreamedRequest> Request = rt::Make<StreamedRequest>();
        if (!Request)
            return E_OUTOFMEMORY;
        Request->Initialize(Output.Get(), Job);
        Stream.Reset();
        Output.Reset();

        Status = Handler->Invoke(static_cast<wss::IOutputStream *>(Request.Get()));
        if (FAILED(Status))
            Request->FailAndClose(ws::StreamedFileFailureMode_Failed);
        return S_OK;
    }

    HRESULT
    Download(
        _In_ wf::IUriRuntimeClass *Uri,
        _In_ const std::wstring &Path) noexcept
    {
        rt::String Address;

        const HRESULT Status = Uri->get_AbsoluteUri(Address.Put());
        if (FAILED(Status))
            return Status;
        return URLDownloadToFileW(nullptr, rt::View(Address.Get()).data(), Path.c_str(), 0, nullptr);
    }

    HRESULT
    StreamedJob::Start() noexcept
    {
        rt::ComPtr<ws::IStreamedFileDataRequestedHandler> Handler;
        rt::ComPtr<wf::IUriRuntimeClass> Uri;

        {
            std::lock_guard<std::mutex> Guard(m_Lock);
            Handler = m_Handler;
            Uri = m_Uri;
        }
        if (Uri)
        {
            Finish(Download(Uri.Get(), m_Content));
            return S_OK;
        }
        return RunHandler(Handler.Get(), shared_from_this());
    }

    HRESULT
    StreamedJob::Ensure() noexcept
    {
        std::unique_lock<std::mutex> Guard(m_Lock);
        if (m_Stage == Stage::Idle)
        {
            m_Stage = Stage::Running;
            m_Runner = GetCurrentThreadId();
            Guard.unlock();
            const HRESULT Status = Start();
            if (FAILED(Status))
                Finish(Status);
            Guard.lock();
        }
        else if (m_Stage == Stage::Running && m_Runner == GetCurrentThreadId())
        {
            /* The producer itself opening the content */
            return S_OK;
        }
        m_Finished.wait(Guard, [this]() { return m_Stage == Stage::Done; });
        return m_Result;
    }
}

/* Produces the content of a streamed file the first time its path is used */
HRESULT
WsEnsureStreamedContent(
    _In_ const std::wstring &Path) noexcept
{
    std::shared_ptr<StreamedJob> Job;

    {
        std::lock_guard<std::mutex> Guard(PendingLock);
        auto Found = PendingJobs.find(Path);
        if (Found == PendingJobs.end())
            return S_OK;
        Job = Found->second;
    }
    return Job->Ensure();
}

/*
 * The file is handed out at once. Its handler runs, or its address is downloaded, when the content
 * is first needed, so a failure shows up there and not on this operation.
 */
HRESULT
WsCreateStreamedFile(
    _In_opt_ HSTRING Name,
    _In_opt_ ws::IStorageFile *Replaced,
    _In_opt_ ws::IStreamedFileDataRequestedHandler *Handler,
    _In_opt_ wf::IUriRuntimeClass *Uri,
    _Outptr_ WsFileOperation **Operation) noexcept
{
    std::wstring Checked;
    std::wstring Target;
    std::wstring Content;

    if (!Operation)
        return E_POINTER;
    *Operation = nullptr;
    if (!Handler && !Uri)
        return E_POINTER;

    try
    {
        HRESULT Status;
        if (Replaced)
        {
            Status = WsGetItemPath(Replaced, &Target);
            if (FAILED(Status))
                return Status;
            const size_t Slash = Target.find_last_of(L'\\');
            Checked = Slash == std::wstring::npos ? Target : Target.substr(Slash + 1);
        }
        else
        {
            Status = WsCheckName(Name, &Checked);
            if (FAILED(Status))
                return Status;
        }

        Status = MakeContentPath(Checked, &Content);
        if (FAILED(Status))
            return WsConvertFileError(Status);

        /* A new streamed file starts out empty */
        if (Target.empty())
        {
            HANDLE Placeholder = CreateFileW(Content.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, CREATE_NEW,
                                             FILE_ATTRIBUTE_NORMAL, nullptr);
            if (Placeholder == INVALID_HANDLE_VALUE)
                return WsConvertFileError(HRESULT_FROM_WIN32(GetLastError()));
            CloseHandle(Placeholder);
        }

        auto Job = std::make_shared<StreamedJob>(Handler, Uri, std::move(Content), std::move(Target));
        std::wstring Item = Job->ItemPath();
        {
            std::lock_guard<std::mutex> Guard(PendingLock);
            PendingJobs[Item] = Job;
        }

        return WsRunOperation<WsFileOperation>(
            [Item = std::move(Item)](ws::IStorageFile **Result) -> HRESULT {
                return WsOpenStorageFile(Item, Result);
            },
            Operation);
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
}
